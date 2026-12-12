#include "DinoSelfCheck.h"

#include "AI/DinoAIControllerBase.h"
#include "AI/DinoAttackComponent.h"
#include "AI/DinoCreature.h"
#include "AI/DinoNavAreas.h"
#include "AI/DinoNavRecoveryComponent.h"
#include "Components/AudioComponent.h"
#include "DinoCharacter.h"
#include "EngineUtils.h"
#include "UObject/UObjectIterator.h"
#include "VoipListenerSynthComponent.h"
#include "DinoGame.h"
#include "DinoGameState.h"
#include "DinoHealthRules.h"
#include "DinoPlayerController.h"
#include "DinoPlayerState.h"
#include "Engine/GameInstance.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "NavigationSystem.h"
#include "NavMesh/RecastNavMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/GameSession.h"
#include "GameFramework/PlayerMuteList.h"
#include "Online/DinoVoiceRules.h"
#include "Online/DinoVoiceSubsystem.h"
#include "Online/DinoVoiceTalker.h"
#include "World/DinoBush.h"
#include "GameFramework/GameMode.h"
#include "UI/DinoNameplates.h"
#include "World/DinoDayNightSubsystem.h"
#include "AI/DinoNestRules.h"
#include "AI/DinoRaptorNest.h"
#include "Objectives/DinoBoatPart.h"
#include "Objectives/DinoCamp.h"
#include "Objectives/DinoObjectiveRules.h"
#include "Objectives/DinoObjectiveSite.h"
#include "UI/DinoObjectiveOverlay.h"

namespace
{
	using FResult = DinoSelfCheck::FResult;
	using EOutcome = DinoSelfCheck::FResult::EOutcome;

	void Add(TArray<FResult>& Out, bool bPassed, const FString& Name, const FString& Detail)
	{
		Out.Add({ bPassed ? EOutcome::Pass : EOutcome::Fail, Name, Detail });
	}

	void Skip(TArray<FResult>& Out, const FString& Name, const FString& Detail)
	{
		Out.Add({ EOutcome::Skip, Name, Detail });
	}

	const TCHAR* StatusName(const ADinoPlayerState* Player)
	{
		switch (Player->GetStatus())
		{
		case EDinoPlayerStatus::Lobby:  return TEXT("Lobby");
		case EDinoPlayerStatus::Alive:  return TEXT("Alive");
		case EDinoPlayerStatus::Downed: return TEXT("Downed");
		case EDinoPlayerStatus::Dead:   return TEXT("Dead");
		default:                        return TEXT("?");
		}
	}

	/** The engine's block reasons for a speaker in a controller's mute list, as text. */
	FString DescribeReasons(const APlayerController* Listener, const FUniqueNetIdRepl& SpeakerId, EVoiceBlockReasons& OutReasons)
	{
		OutReasons = EVoiceBlockReasons::None;
		const FUniqueNetIdPtr Id = SpeakerId.GetUniqueNetId();
		if (const EVoiceBlockReasons* Reasons = Id.IsValid() ? Listener->MuteList.VoicePacketFilterMap.Find(Id.ToSharedRef()) : nullptr)
		{
			OutReasons = *Reasons;
		}

		TArray<FString> Names;
		if (EnumHasAnyFlags(OutReasons, EVoiceBlockReasons::Muted))    { Names.Add(TEXT("Muted")); }
		if (EnumHasAnyFlags(OutReasons, EVoiceBlockReasons::Gameplay)) { Names.Add(TEXT("Gameplay")); }
		if (EnumHasAnyFlags(OutReasons, EVoiceBlockReasons::Blocked))  { Names.Add(TEXT("Blocked")); }
		return Names.IsEmpty() ? TEXT("none") : FString::Join(Names, TEXT("|"));
	}

	bool HasLivingBody(const ADinoPlayerState* Player)
	{
		const ADinoCharacter* Body = Player->GetVoiceBody();
		return IsValid(Body) && Body->IsAlive();
	}

	/** Whether a controller hears the living while spectating: the server's copy on the host, the sent copy on a client. */
	bool HearsLiving(const APlayerController* Controller)
	{
		const ADinoPlayerController* DinoController = Cast<ADinoPlayerController>(Controller);
		if (!DinoController)
		{
			return true;
		}
		return Controller->HasAuthority() ? DinoController->HearsLivingWhileSpectating() : DinoController->LocalHearsLivingWhileSpectating();
	}

	void CheckVoiceOfOthers(TArray<FResult>& Out, const ADinoGameState& GameState, const APlayerController& Local, bool bPIE)
	{
		for (const APlayerState* State : GameState.PlayerArray)
		{
			const ADinoPlayerState* Speaker = Cast<ADinoPlayerState>(State);
			if (!Speaker || Speaker == Local.PlayerState)
			{
				continue;
			}

			const FString Who = Speaker->GetPlayerName();
			const UDinoVoiceTalker* Talker = Speaker->GetVoiceTalker();
			if (!Speaker->GetUniqueId().IsValid() || !Talker)
			{
				Skip(Out, FString::Printf(TEXT("Voice of %s"), *Who), TEXT("no net ID yet"));
				continue;
			}

			// The engine's talker lookup is one map for the whole process, so PIE windows overwrite
			// each other's entries and this would fail for reasons that never happen packaged.
			if (bPIE)
			{
				Skip(Out, FString::Printf(TEXT("Voice registered: %s"), *Who), TEXT("not meaningful in PIE: the talker lookup is shared by every PIE window"));
			}
			else
			{
				Add(Out, Talker->IsEngineTalker(), FString::Printf(TEXT("Voice registered: %s"), *Who),
					Talker->IsEngineTalker() ? TEXT("engine plays their voice through our talker")
						: TEXT("engine has no talker for them - their voice plays at full volume from anywhere"));
			}

			const bool bExpected = DinoVoiceRules::ShouldBePositioned(Speaker->IsAlive(), HasLivingBody(Speaker));
			const bool bActual = Talker->IsPositioned();
			Add(Out, bExpected == bActual, FString::Printf(TEXT("Voice placement: %s"), *Who),
				FString::Printf(TEXT("status %s, living body %s; expected %s, talker %s"), StatusName(Speaker),
					HasLivingBody(Speaker) ? TEXT("yes") : TEXT("no"),
					bExpected ? TEXT("from body") : TEXT("unpositioned"),
					bActual ? TEXT("from body") : TEXT("unpositioned")));
		}
	}

	/**
	 * The sound actually playing for each voice, against its talker's settings - and any voice
	 * the engine is playing with no talker of ours behind it, which plays at full volume from
	 * anywhere whatever our settings say. Only voices playing at the moment can be checked.
	 */
	void CheckVoicePlayback(TArray<FResult>& Out, const UWorld& World, const ADinoGameState& GameState, const APlayerController& Local)
	{
		TSet<const UAudioComponent*> OurSounds;
		for (const APlayerState* State : GameState.PlayerArray)
		{
			const ADinoPlayerState* Speaker = Cast<ADinoPlayerState>(State);
			const UDinoVoiceTalker* Talker = Speaker && Speaker != Local.PlayerState ? Speaker->GetVoiceTalker() : nullptr;
			if (!Talker || !Talker->GetCurrentAudio())
			{
				continue;
			}

			OurSounds.Add(Talker->GetCurrentAudio());
			FString Detail;
			Add(Out, Talker->CheckPlayback(Detail), FString::Printf(TEXT("Voice playing: %s"), *Speaker->GetPlayerName()), Detail);
		}

		for (TObjectIterator<UVoipListenerSynthComponent> It; It; ++It)
		{
			UVoipListenerSynthComponent* Voice = *It;
			const UAudioComponent* Sound = IsValid(Voice) && Voice->GetWorld() == &World ? Voice->GetAudioComponent() : nullptr;
			if (Sound && Sound->IsPlaying() && !OurSounds.Contains(Sound))
			{
				Add(Out, false, TEXT("Voice playing without a talker"),
					FString::Printf(TEXT("%s is playing a voice the engine found no talker for: full volume, from anywhere"), *Voice->GetName()));
			}
		}
	}

	/**
	 * Host only. Every creature's target passes the AI's own target rule: a living player
	 * character not held by another creature. Mid-attack targets are judged when the attack
	 * ends (the AI does the same), so they count as fine here.
	 */
	void CheckCreatureTargets(TArray<FResult>& Out, UWorld& World)
	{
		for (TActorIterator<ADinoCreature> It(&World); It; ++It)
		{
			const ADinoCreature* Creature = *It;
			const ADinoAIControllerBase* Brain = Cast<ADinoAIControllerBase>(Creature->GetController());
			const AActor* Target = Brain ? Brain->GetCurrentTarget() : nullptr;
			if (!Target)
			{
				continue;
			}

			const FString Name = FString::Printf(TEXT("Creature target: %s"), *Creature->GetName());
			if (Brain->IsInVisionTest())
			{
				Skip(Out, Name, TEXT("in vision test mode"));
				continue;
			}

			const ADinoCharacter* Player = Cast<ADinoCharacter>(Target);
			const APlayerState* TargetState = Player ? Player->GetPlayerState() : nullptr;
			const FString TargetText = FString::Printf(TEXT("%s (%s%s%s)"), *Target->GetName(),
				Player ? (Player->IsAlive() ? TEXT("alive") : TEXT("DEAD")) : TEXT("NOT a player character"),
				TargetState ? *FString::Printf(TEXT(", %s"), *TargetState->GetPlayerName()) : TEXT(""),
				Player && Player->IsRestrained() ? *FString::Printf(TEXT(", held by %s"),
					Player->GetRestrainingCreature() ? *Player->GetRestrainingCreature()->GetName() : TEXT("?")) : TEXT(""));

			if (Brain->IsEngagedInAttack())
			{
				Add(Out, true, Name, FString::Printf(TEXT("mid-attack on %s; judged when the attack ends"), *TargetText));
				continue;
			}

			Add(Out, Brain->IsAcceptableTarget(Target), Name, FString::Printf(TEXT("targeting %s"), *TargetText));

			// Closest visible wins, once the commitment after its last switch has run out (with
			// half a second for the combat tick to act). Only reported when someone else is in
			// sight - otherwise there was no choice to get wrong.
			if (Creature->GetAwareness() == EDinoAwareness::Hunting
				&& Brain->GetSecondsSinceTargetChange() > Brain->GetTargetSwitchCooldown() + 0.5)
			{
				float NearestDistance = 0.0f;
				const AActor* Nearest = Brain->FindNearestVisibleTarget(Target, &NearestDistance);
				if (Nearest)
				{
					const bool bTargetInSight = Brain->IsInSight(Target);
					const float TargetDistance = FVector::Dist(Creature->GetActorLocation(), Target->GetActorLocation());
					const bool bChoseClosest = bTargetInSight && TargetDistance <= NearestDistance;
					Add(Out, bChoseClosest, FString::Printf(TEXT("Creature hunts the closest: %s"), *Creature->GetName()),
						FString::Printf(TEXT("hunting %s (%s), while %s is in sight at %.1f m; %.1f s since its last switch"),
							*Target->GetName(),
							bTargetInSight ? *FString::Printf(TEXT("%.1f m"), TargetDistance / 100.0f) : TEXT("out of sight"),
							*Nearest->GetName(), NearestDistance / 100.0f, Brain->GetSecondsSinceTargetChange()));
				}
			}
		}
	}

	/**
	 * Host only. Both halves of every pin or devour agree: a held player names the creature, the
	 * creature's attack holds that player, and the player is alive (a death ends the hold).
	 */
	void CheckRestraints(TArray<FResult>& Out, UWorld& World)
	{
		for (TActorIterator<ADinoCharacter> It(&World); It; ++It)
		{
			const ADinoCharacter* Player = *It;
			if (!Player->IsRestrained())
			{
				continue;
			}

			const ADinoCreature* Captor = Player->GetRestrainingCreature();
			const UDinoAttackComponent* Attack = Captor ? Captor->GetAttackComponent() : nullptr;
			const bool bCaptorHolds = Attack && Attack->GetHeldVictim() == Player;
			const APlayerState* State = Player->GetPlayerState();
			const FString Who = State ? State->GetPlayerName() : Player->GetName();

			Add(Out, Captor && bCaptorHolds && Player->IsAlive(), FString::Printf(TEXT("Restraint: %s"), *Who),
				FString::Printf(TEXT("held by %s, which %s; player %s"),
					Captor ? *Captor->GetName() : TEXT("NOBODY"),
					!Captor ? TEXT("-") : (bCaptorHolds ? TEXT("holds them") : TEXT("does NOT hold them")),
					Player->IsAlive() ? TEXT("alive") : TEXT("DEAD but still held")));
		}

		for (TActorIterator<ADinoCreature> It(&World); It; ++It)
		{
			const ADinoCreature* Creature = *It;
			const UDinoAttackComponent* Attack = Creature->GetAttackComponent();
			const ADinoCharacter* Victim = Attack ? Attack->GetHeldVictim() : nullptr;
			if (!Victim)
			{
				continue;
			}

			Add(Out, Victim->IsRestrained() && Victim->GetRestrainingCreature() == Creature,
				FString::Printf(TEXT("Hold: %s"), *Creature->GetName()),
				FString::Printf(TEXT("holds %s, who is %s"), *Victim->GetName(),
					!Victim->IsRestrained() ? TEXT("NOT restrained")
						: (Victim->GetRestrainingCreature() == Creature ? TEXT("held by it") : TEXT("held by ANOTHER creature"))));
		}
	}

	/** What this machine's own player receives, from its controller's mute list. */
	void CheckWhatIHear(TArray<FResult>& Out, const ADinoGameState& GameState, const APlayerController& Local, const UDinoVoiceSubsystem* VoiceSettings)
	{
		const ADinoPlayerState* Me = Local.GetPlayerState<ADinoPlayerState>();
		if (!Me)
		{
			return;
		}

		const bool bRound = GameState.IsRoundInProgress();
		for (const APlayerState* State : GameState.PlayerArray)
		{
			const ADinoPlayerState* Speaker = Cast<ADinoPlayerState>(State);
			if (!Speaker || Speaker == Me || !Speaker->GetUniqueId().IsValid())
			{
				continue;
			}

			const bool bGameplayMute = DinoVoiceRules::ShouldMute(bRound, Me->IsAlive(), Speaker->IsAlive(), HearsLiving(&Local));
			const bool bUserMute = VoiceSettings && VoiceSettings->IsPlayerMuted(Speaker->GetUniqueId());

			// Both kinds of mute reach this side as the "Muted" reason (ClientMutePlayer), and the
			// host also holds its own "Gameplay" reasons. Either one means silence here.
			EVoiceBlockReasons Reasons;
			const FString ReasonText = DescribeReasons(&Local, Speaker->GetUniqueId(), Reasons);
			const bool bActuallyMuted = EnumHasAnyFlags(Reasons, EVoiceBlockReasons::Muted | EVoiceBlockReasons::Gameplay);
			const bool bExpectMuted = bGameplayMute || bUserMute;

			Add(Out, bExpectMuted == bActuallyMuted, FString::Printf(TEXT("I hear %s"), *Speaker->GetPlayerName()),
				FString::Printf(TEXT("me %s, them %s, hears living %s, my Tab mute %s; expected %s, engine reasons %s"),
					StatusName(Me), StatusName(Speaker), HearsLiving(&Local) ? TEXT("yes") : TEXT("no"),
					bUserMute ? TEXT("yes") : TEXT("no"), bExpectMuted ? TEXT("silent") : TEXT("heard"), *ReasonText));
		}
	}

	/** Host only: what the server sends every remote player. */
	void CheckServerSends(TArray<FResult>& Out, const UWorld& World, const ADinoGameState& GameState, const APlayerController& Local)
	{
		const bool bRound = GameState.IsRoundInProgress();
		for (FConstPlayerControllerIterator It = World.GetPlayerControllerIterator(); It; ++It)
		{
			const APlayerController* Listener = It->Get();
			const ADinoPlayerState* ListenerState = Listener ? Listener->GetPlayerState<ADinoPlayerState>() : nullptr;
			if (!ListenerState || Listener == &Local)
			{
				continue;
			}

			for (const APlayerState* State : GameState.PlayerArray)
			{
				const ADinoPlayerState* Speaker = Cast<ADinoPlayerState>(State);
				if (!Speaker || Speaker == ListenerState || !Speaker->GetUniqueId().IsValid())
				{
					continue;
				}

				// Only the gameplay reason is ours; a "Muted" reason is that player's own Tab mute.
				const bool bExpected = DinoVoiceRules::ShouldMute(bRound, ListenerState->IsAlive(), Speaker->IsAlive(), HearsLiving(Listener));
				EVoiceBlockReasons Reasons;
				const FString ReasonText = DescribeReasons(Listener, Speaker->GetUniqueId(), Reasons);
				const bool bActual = EnumHasAnyFlags(Reasons, EVoiceBlockReasons::Gameplay);

				Add(Out, bExpected == bActual,
					FString::Printf(TEXT("Server sends %s to %s"), *Speaker->GetPlayerName(), *ListenerState->GetPlayerName()),
					FString::Printf(TEXT("listener %s, speaker %s, hears living %s; expected %s, reasons %s"),
						StatusName(ListenerState), StatusName(Speaker), HearsLiving(Listener) ? TEXT("yes") : TEXT("no"),
						bExpected ? TEXT("withheld") : TEXT("sent"), *ReasonText));
			}
		}
	}

	/** Host only: every player's status against the match phase, and their body or camera. */
	void CheckRoundState(TArray<FResult>& Out, const UWorld& World, const ADinoGameState& GameState)
	{
		const bool bLobby = GameState.IsInLobby();
		const bool bRound = GameState.IsRoundInProgress();
		const bool bOver = GameState.IsRoundOver();

		for (const APlayerState* State : GameState.PlayerArray)
		{
			const ADinoPlayerState* Player = Cast<ADinoPlayerState>(State);
			if (!Player)
			{
				continue;
			}

			const FString Who = Player->GetPlayerName();
			const AController* Controller = Player->GetOwningController();
			const ADinoCharacter* Body = Controller ? Cast<ADinoCharacter>(Controller->GetPawn()) : nullptr;

			if (bLobby)
			{
				Add(Out, Player->GetStatus() == EDinoPlayerStatus::Lobby, FString::Printf(TEXT("Lobby status: %s"), *Who),
					FString::Printf(TEXT("status %s; everyone should be Lobby before a round"), StatusName(Player)));
			}
			else if (bOver)
			{
				Add(Out, !Player->IsAlive(), FString::Printf(TEXT("Round-over status: %s"), *Who),
					FString::Printf(TEXT("status %s; nobody is alive once the round is over"), StatusName(Player)));
			}
			else if (bRound)
			{
				if (Player->IsAlive())
				{
					Add(Out, IsValid(Body) && Body->IsAlive(), FString::Printf(TEXT("Alive player has a body: %s"), *Who),
						Body ? (Body->IsAlive() ? TEXT("possessing a living character") : TEXT("possessing a DEAD character"))
							: TEXT("status Alive but possessing no character"));

					// Status and body agree about being down: Downed status with a body on its feet, or
					// Alive with a body that is down, means one side missed a transition.
					if (IsValid(Body))
					{
						const bool bStatusDowned = Player->GetStatus() == EDinoPlayerStatus::Downed;
						Add(Out, bStatusDowned == Body->IsDowned(), FString::Printf(TEXT("Down state matches: %s"), *Who),
							FString::Printf(TEXT("status %s, body %s%s"), StatusName(Player),
								Body->IsDowned() ? TEXT("down") : TEXT("standing"),
								Body->IsDowned() ? *FString::Printf(TEXT(", %.0f%% bleed-out left"), Body->GetBleedOut()) : TEXT("")));

						// Down means on the ground and going nowhere, pinned or not. A pin ending while
						// down used to stand the body up and hand movement back.
						if (Body->IsDowned())
						{
							const UCharacterMovementComponent* Movement = Body->GetCharacterMovement();
							const bool bStill = Movement && Movement->MovementMode == MOVE_None;
							Add(Out, bStill && Body->IsLyingDown(), FString::Printf(TEXT("Downed lies still: %s"), *Who),
								FString::Printf(TEXT("%s, movement %s%s"), Body->IsLyingDown() ? TEXT("lying") : TEXT("STANDING"),
									bStill ? TEXT("off") : TEXT("ON"), Body->IsRestrained() ? TEXT(", pinned") : TEXT("")));
						}
					}
				}
				else
				{
					// A player who just died is still in the death beat (ADinoGameMode's spectate delay);
					// the automatic runs wait it out.
					const bool bSpectating = Controller && Controller->IsInState(NAME_Spectating);
					Add(Out, bSpectating, FString::Printf(TEXT("Non-living player spectates: %s"), *Who),
						FString::Printf(TEXT("status %s, controller %s"), StatusName(Player),
							bSpectating ? TEXT("spectating") : TEXT("NOT spectating (fine only within a few seconds of dying)")));
				}
			}
		}

		// Nobody is ever left down with nobody standing to revive them (ADinoGameMode::
		// BleedOutEveryoneIfNoOneStanding) - the round would otherwise wait out their bleed-out.
		if (bRound)
		{
			int32 Standing = 0;
			int32 Downed = 0;
			for (const APlayerState* State : GameState.PlayerArray)
			{
				if (const ADinoPlayerState* Player = Cast<ADinoPlayerState>(State))
				{
					Standing += Player->GetStatus() == EDinoPlayerStatus::Alive ? 1 : 0;
					Downed += Player->GetStatus() == EDinoPlayerStatus::Downed ? 1 : 0;
				}
			}
			if (Downed > 0)
			{
				Add(Out, !DinoHealthRules::ShouldBleedOutEveryone(Standing, Downed), TEXT("Someone left to revive the downed"),
					FString::Printf(TEXT("%d standing, %d down"), Standing, Downed));
			}
		}

		// Push-to-talk on silently switches every mic off at each restart (CLAUDE.md, Voice chat).
		const AGameModeBase* GameMode = World.GetAuthGameMode();
		if (const AGameSession* Session = GameMode ? GameMode->GameSession.Get() : nullptr)
		{
			Add(Out, !Session->bRequiresPushToTalk, TEXT("Push-to-talk off"),
				Session->bRequiresPushToTalk ? TEXT("bRequiresPushToTalk is on: every mic will switch off at the next restart")
					: TEXT("bRequiresPushToTalk is off"));
		}
	}

	/**
	 * Every pinned or downed body is flat on the ground on this machine, measured from the mesh
	 * itself. Run on every machine, because the failure is per machine: network smoothing stood
	 * a client's body back up on the host while it stayed down everywhere else.
	 */
	void CheckBodyPoses(TArray<FResult>& Out, UWorld& World)
	{
		for (TActorIterator<ADinoCharacter> It(&World); It; ++It)
		{
			const ADinoCharacter* Body = *It;
			if (!IsValid(Body) || !Body->ShouldLieDown())
			{
				continue;
			}

			const APlayerState* Owner = Body->GetPlayerState();
			const FString Who = Owner ? Owner->GetPlayerName() : Body->GetName();
			Add(Out, Body->IsBodyLaidFlat(), FString::Printf(TEXT("Body lying down: %s"), *Who),
				FString::Printf(TEXT("%s, mesh %s, pose %s, %s"), Body->IsDowned() ? TEXT("down") : TEXT("pinned"),
					Body->IsBodyLaidFlat() ? TEXT("flat") : TEXT("UPRIGHT"),
					Body->IsLyingDown() ? TEXT("applied") : TEXT("NOT applied"),
					Body->IsLocallyControlled() ? TEXT("my own body") : TEXT("another player's")));
		}
	}

	/**
	 * Every bush hides players and lets everyone through (ADinoBush::DescribeSetupProblem). Bushes
	 * are set up in the editor, one Blueprint for all of them, so one wrong setting breaks them all
	 * at once - and a bush that hides nobody looks exactly like one that does.
	 */
	void CheckNavmeshUnderBushes(TArray<FResult>& Out, UWorld& World);

	void CheckBushes(TArray<FResult>& Out, UWorld& World)
	{
		int32 Count = 0;
		TArray<FString> Problems;
		for (TActorIterator<ADinoBush> It(&World); It; ++It)
		{
			++Count;
			const FString Problem = It->DescribeSetupProblem();
			if (!Problem.IsEmpty() && Problems.Num() < 5)
			{
				Problems.Add(FString::Printf(TEXT("%s: %s"), *It->GetName(), *Problem));
			}
		}

		if (Count == 0)
		{
			Skip(Out, TEXT("Bushes set up"), TEXT("no bushes (ADinoBush) in this map - is BP_Bush's parent class DinoBush?"));
			return;
		}
		Add(Out, Problems.IsEmpty(), TEXT("Bushes set up"), Problems.IsEmpty()
			? FString::Printf(TEXT("%d bushes; all hide players and let creatures through"), Count)
			: FString::Join(Problems, TEXT("; ")));

		CheckNavmeshUnderBushes(Out, World);
	}

	/**
	 * Something solid, other than the bush itself, close enough to its middle that the navmesh
	 * would keep a creature of this navmesh's size out of it anyway - or empty if nothing is. Looks
	 * for what the navmesh is built from: navigation-relevant collision above step height.
	 */
	FString FindObstacleAtBushMiddle(UWorld& World, const ADinoBush& Bush, const ARecastNavMesh& NavMesh)
	{
		const FBox Leaves = Bush.GetLeavesBox();
		const FVector Centre = Bush.GetCentre();

		// The ground under the middle: the leaves' bottom may be sunk into it or float above it.
		FCollisionQueryParams Params(SCENE_QUERY_STAT(DinoSelfCheckBushGround), false, &Bush);
		FHitResult Ground;
		const bool bGround = World.LineTraceSingleByObjectType(Ground, Centre, FVector(Centre.X, Centre.Y, Leaves.Min.Z - 300.0f),
			FCollisionObjectQueryParams(ECC_WorldStatic), Params);
		const float GroundZ = bGround ? Ground.ImpactPoint.Z : Leaves.Min.Z;
		if (bGround && Ground.GetActor())
		{
			Params.AddIgnoredActor(Ground.GetActor());
		}

		// A creature-sized body standing there, its feet lifted over what it could step onto. A
		// little wider than the creature, for the navmesh's cell rounding.
		const float Radius = NavMesh.AgentRadius + 15.0f;
		const float HalfHeight = FMath::Max(NavMesh.AgentHeight * 0.5f, Radius);
		const float Step = NavMesh.GetAgentMaxStepHeight(ENavigationDataResolution::Default);
		const FVector Body(Centre.X, Centre.Y, GroundZ + Step + HalfHeight + 5.0f);

		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_WorldStatic);
		Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
		TArray<FOverlapResult> Overlaps;
		World.OverlapMultiByObjectType(Overlaps, Body, FQuat::Identity, Objects, FCollisionShape::MakeCapsule(Radius, HalfHeight), Params);
		for (const FOverlapResult& Overlap : Overlaps)
		{
			const UPrimitiveComponent* Component = Overlap.GetComponent();
			const AActor* Owner = Overlap.GetActor();
			if (!Component || !Owner || Owner->IsA<ADinoBush>() || Owner->IsA<APawn>()
				|| !Component->CanEverAffectNavigation() || !Component->IsNavigationRelevant())
			{
				continue;
			}
			return FString::Printf(TEXT("%s (%s)"), *Owner->GetActorNameOrLabel(), *Component->GetName());
		}
		return FString();
	}

	/**
	 * The navmesh itself, measured, rather than the leaves' settings: a creature must be able to
	 * walk into a bush (to chase through it, or to find who is in it by walking in). A bush with
	 * navmesh all around it and none under its middle has cut a hole. Searches once stopped ~1.8 m
	 * from every player in a bush, which is a bush's radius plus a raptor's.
	 *
	 * Not every such bush is at fault: the navmesh keeps a creature's radius clear of anything solid
	 * (60 cm for a raptor, 140 for the T-Rex), so a bush whose middle is that close to a tree trunk
	 * has no navmesh there however it is set up. Those are named with what is in the way, and pass.
	 */
	void CheckNavmeshUnderBushes(TArray<FResult>& Out, UWorld& World)
	{
		UNavigationSystemV1* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&World);
		if (!Nav)
		{
			return;
		}
		if (Nav->IsNavigationBuildInProgress())
		{
			Skip(Out, TEXT("Navmesh under bushes"), TEXT("the navmesh is still building - measured at the next check"));
			return;
		}

		for (const ANavigationData* Data : Nav->NavDataSet)
		{
			const ARecastNavMesh* NavMesh = Cast<ARecastNavMesh>(Data);
			if (!NavMesh)
			{
				continue;
			}

			int32 Bushes = 0, Covered = 0, Foliage = 0, HoleCount = 0, CrowdedCount = 0;
			TArray<FString> Holes, Crowded;
			for (TActorIterator<ADinoBush> It(&World); It; ++It)
			{
				++Bushes;

				// Straight down from the middle, a little either side; the leaves' height plus
				// room for the ground below them.
				const FVector Extent(20.0f, 20.0f, It->GetRadius() + 300.0f);
				FNavLocation Under;
				if (NavMesh->ProjectPoint(It->GetCentre(), Under, Extent))
				{
					++Covered;
					const UClass* Area = NavMesh->GetAreaClass(NavMesh->GetPolyAreaID(Under.NodeRef));
					if (Area && Area->IsChildOf(UDinoNavArea_Foliage::StaticClass()))
					{
						++Foliage;
					}
					continue;
				}

				// None under the middle. Navmesh just outside the bush on any side means the bush
				// is the gap; none anywhere means the ground there is simply not walkable.
				const float Ring = It->GetRadius() + NavMesh->AgentRadius + 50.0f;
				bool bAround = false;
				for (int32 Side = 0; Side < 4 && !bAround; ++Side)
				{
					const FVector Offset = FRotator(0.0f, Side * 90.0f, 0.0f).RotateVector(FVector(Ring, 0.0f, 0.0f));
					FNavLocation Outside;
					bAround = NavMesh->ProjectPoint(It->GetCentre() + Offset, Outside, Extent);
				}
				if (!bAround)
				{
					continue;
				}
				const FString Obstacle = FindObstacleAtBushMiddle(World, **It, *NavMesh);
				const FString Where = FString::Printf(TEXT("%s at (%.0f, %.0f)"), *It->GetName(), It->GetCentre().X, It->GetCentre().Y);
				if (!Obstacle.IsEmpty())
				{
					++CrowdedCount;
					if (Crowded.Num() < 5)
					{
						Crowded.Add(FString::Printf(TEXT("%s, next to %s"), *Where, *Obstacle));
					}
					continue;
				}
				++HoleCount;
				if (Holes.Num() < 5)
				{
					Holes.Add(Where);
				}
			}

			if (Bushes == 0)
			{
				return;
			}
			const FString Name = FString::Printf(TEXT("Navmesh under bushes: %s"), *NavMesh->GetConfig().Name.ToString());
			FString Measured = FString::Printf(TEXT("navmesh under %d of %d bushes' middles, %d of those marked as foliage"),
				Covered, Bushes, Foliage);
			if (CrowdedCount > 0)
			{
				Measured += FString::Printf(TEXT("; %d too close to something solid for a %s to stand in the middle (the navmesh keeps %.0f cm clear of obstacles - not the bush's doing; move the bush if it matters): %s"),
					CrowdedCount, *NavMesh->GetConfig().Name.ToString(), NavMesh->AgentRadius, *FString::Join(Crowded, TEXT("; ")));
			}
			Add(Out, Holes.IsEmpty(), Name, Holes.IsEmpty()
				? Measured
				: FString::Printf(TEXT("%s; %d bush(es) cut a hole, e.g. %s (navmesh all around, none in the middle - creatures cannot walk in). The navmesh saved with the map is stale: in the editor, Build > Build Paths, then Save All"),
					*Measured, HoleCount, *FString::Join(Holes, TEXT(", "))));
		}
	}

	/**
	 * Nameplates are up during a round, and what each teammate's shows and why - the rule's own
	 * reasons (DinoNameplateRules::Describe), so a missing name can be told from a hidden one.
	 */
	void CheckNameplates(TArray<FResult>& Out, const ADinoGameState& GameState, const APlayerController& Local)
	{
		if (GameState.GetMatchState() != MatchState::InProgress)
		{
			return;
		}
		const ADinoPlayerController* Dino = Cast<ADinoPlayerController>(&Local);
		const UDinoNameplates* Plates = Dino ? Dino->GetNameplates() : nullptr;
		Add(Out, Plates && Plates->IsInViewport(), TEXT("Nameplates"),
			Plates && Plates->IsInViewport() ? Plates->DescribePlates() : FString(TEXT("not on screen during a round")));
	}

	/**
	 * The run clock is running in a round, and this machine's sun is where the clock says - the
	 * rule (DinoDayNightRules::SunHeight) against the light itself, read back from the level.
	 */
	void CheckDayNight(TArray<FResult>& Out, UWorld& World, const ADinoGameState& GameState)
	{
		if (GameState.GetMatchState() != MatchState::InProgress)
		{
			return;
		}
		const FDinoRunClock& Clock = GameState.GetRunClock();
		const double Now = GameState.GetServerWorldTimeSeconds();
		const FString Time = FString::Printf(TEXT("%s, %s left in it, %.2fx"), DinoDayNightRules::Describe(Clock.PhaseAt(Now)),
			*DinoDayNightRules::Clock(Clock.SecondsLeftInPhase(Now)), Clock.Rate);
		if (!Clock.bRunning)
		{
			Add(Out, false, TEXT("Day/night"), TEXT("a round is on but the run clock never started"));
			return;
		}
		const UDinoDayNightSubsystem* DayNight = World.GetSubsystem<UDinoDayNightSubsystem>();
		if (!DayNight || !DayNight->HasSun())
		{
			Add(Out, false, TEXT("Day/night"), FString::Printf(TEXT("%s; but no movable sun in this map, so nothing shows it"), *Time));
			return;
		}
		const bool bSunRight = FMath::Abs(DayNight->GetActualSunHeight() - DayNight->GetExpectedSunHeight()) <= 1.0f;
		Add(Out, bSunRight, TEXT("Day/night"), FString::Printf(TEXT("%s; %s"), *Time, *DayNight->DescribeLight()));
	}

	/**
	 * The run's objective: the map has sites and a camp to win with, the stage this machine has
	 * agrees with the facts it can see (DinoObjectiveRules::StageFor), and where the part is.
	 */
	void CheckObjective(TArray<FResult>& Out, UWorld& World, const ADinoGameState& GameState, const APlayerController& Local)
	{
		if (GameState.GetMatchState() != MatchState::InProgress)
		{
			return;
		}
		int32 Sites = 0, Camps = 0;
		for (TActorIterator<ADinoObjectiveSite> It(&World); It; ++It)
		{
			++Sites;
		}
		for (TActorIterator<ADinoCamp> It(&World); It; ++It)
		{
			++Camps;
		}
		if (Sites == 0 || Camps == 0)
		{
			Add(Out, false, TEXT("Objective"), FString::Printf(TEXT("this map has %d objective site(s) and %d camp(s) - it needs at least one of each to be won"), Sites, Camps));
			return;
		}

		const ADinoObjectiveSite* Site = GameState.GetObjectiveSite();
		const ADinoBoatPart* Part = GameState.GetObjectivePart();
		if (!Site || !Part)
		{
			// The site and part replicate in on their own schedule; a client can be a moment behind.
			Skip(Out, TEXT("Objective"), TEXT("this round's site or part has not arrived on this machine yet"));
			return;
		}
		const EDinoObjectiveStage Expected = DinoObjectiveRules::StageFor(true, Site->IsRunning(), Part->IsLocked(), Part->GetCarrier() != nullptr, Part->IsDelivered());
		const EDinoObjectiveStage Shown = GameState.GetObjectiveStage();
		const ADinoPlayerController* Dino = Cast<ADinoPlayerController>(&Local);
		const UDinoObjectiveOverlay* Overlay = Dino ? Dino->GetObjectiveOverlay() : nullptr;
		Add(Out, Expected == Shown, TEXT("Objective"), FString::Printf(TEXT("stage %s%s; %s of %d; part %s; %d camp(s); on screen \"%s\""),
			*UEnum::GetDisplayValueAsText(Shown).ToString(),
			Expected == Shown ? TEXT("") : *FString::Printf(TEXT(" but the facts say %s"), *UEnum::GetDisplayValueAsText(Expected).ToString()),
			*Site->DescribeState(), Sites, *Part->DescribeState(), Camps,
			Overlay ? *Overlay->GetObjectiveText() : TEXT("(no overlay)")));
	}

	/**
	 * Host: every living creature can path from where it stands - on its navmesh, or getting back
	 * onto it for no longer than it should take (UDinoNavRecoveryComponent). Stranded, or still
	 * trying after 10 s, fails: off the navmesh a creature cannot chase, search or wander.
	 */
	void CheckCreaturesOnNavmesh(TArray<FResult>& Out, UWorld& World)
	{
		for (TActorIterator<ADinoAIControllerBase> It(&World); It; ++It)
		{
			const APawn* Self = It->GetPawn();
			const UDinoNavRecoveryComponent* Recovery = It->GetNavRecovery();
			const ADinoCreature* Creature = Cast<ADinoCreature>(Self);
			if (!Creature || !Recovery || Creature->IsDead() || It->HasStoodDown())
			{
				continue;
			}
			FString Detail;
			const bool bOk = Recovery->CheckOnNavmesh(Detail);
			Add(Out, bOk, FString::Printf(TEXT("Creature on navmesh: %s"), *Self->GetName()),
				FString::Printf(TEXT("%s, at %s"), *Detail, *Self->GetActorLocation().ToCompactString()));

			// Its awareness decides its speed. A mismatch means something else is changing it too.
			FString SpeedDetail;
			const bool bSpeedOk = It->CheckMoveSpeed(SpeedDetail);
			Add(Out, bSpeedOk, FString::Printf(TEXT("Creature speed: %s"), *Self->GetName()), SpeedDetail);

			FString SlopeDetail;
			const bool bSlopesOk = It->CheckSlopes(SlopeDetail);
			Add(Out, bSlopesOk, FString::Printf(TEXT("Creature slopes: %s"), *Self->GetName()), SlopeDetail);
		}
	}

	/**
	 * Host: each raptor nest and who guards it. A raptor guarding a nest it is close enough to see
	 * is empty should already have given it up (DinoNestRules::ShouldStopGuarding).
	 */
	void CheckRaptorNests(TArray<FResult>& Out, UWorld& World)
	{
		TArray<FString> Lines;
		bool bAllRight = true;
		for (TActorIterator<ADinoRaptorNest> It(&World); It; ++It)
		{
			Lines.Add(It->DescribeState());
		}
		if (Lines.IsEmpty())
		{
			return;	// nests are optional: without one, raptors pin and bite as before
		}
		for (TActorIterator<ADinoAIControllerBase> It(&World); It; ++It)
		{
			const ADinoRaptorNest* Nest = It->GetGuardedNest();
			const APawn* Self = It->GetPawn();
			if (!Nest || !Self)
			{
				continue;
			}
			const bool bShouldHaveLeft = DinoNestRules::ShouldStopGuarding(FVector::Dist2D(Self->GetActorLocation(), Nest->GetDropPoint()),
				Nest->GetSeeInRadius(), Nest->HasFood());
			bAllRight &= !bShouldHaveLeft;
			Lines.Add(FString::Printf(TEXT("%s guards %s%s"), *Self->GetName(), *Nest->GetName(), bShouldHaveLeft ? TEXT(" BUT it is empty and in view") : TEXT("")));
		}
		Add(Out, bAllRight, TEXT("Raptor nests"), FString::Join(Lines, TEXT("; ")));
	}

	/** This player is either in a living body or watching through a spectator camera. */
	void CheckMyView(TArray<FResult>& Out, const ADinoGameState& GameState, const APlayerController& Local)
	{
		const ADinoPlayerState* Me = Local.GetPlayerState<ADinoPlayerState>();
		if (!Me || !(GameState.IsInLobby() || GameState.IsRoundInProgress() || GameState.IsRoundOver()))
		{
			return;
		}

		if (Me->IsAlive() && GameState.IsRoundInProgress())
		{
			const ADinoCharacter* Body = Cast<ADinoCharacter>(Local.GetPawn());
			Add(Out, IsValid(Body) && Body->IsAlive(), TEXT("My view: in my body"),
				Body ? TEXT("possessing my living character") : TEXT("alive but possessing no character"));
		}
		else
		{
			const bool bSpectating = Local.IsInState(NAME_Spectating);
			const bool bHasCamera = Local.GetSpectatorPawn() != nullptr;
			Add(Out, bSpectating && bHasCamera, TEXT("My view: spectator camera"),
				FString::Printf(TEXT("status %s, controller %s, camera %s"), StatusName(Me),
					bSpectating ? TEXT("spectating") : TEXT("NOT spectating"),
					bHasCamera ? TEXT("exists") : TEXT("MISSING (frozen view)")));
		}
	}
}

TArray<DinoSelfCheck::FResult> DinoSelfCheck::Run(APlayerController* LocalController, const FString& Trigger)
{
	TArray<FResult> Results;
	UWorld* World = LocalController ? LocalController->GetWorld() : nullptr;
	const ADinoGameState* GameState = World ? World->GetGameState<ADinoGameState>() : nullptr;
	if (!World || !GameState)
	{
		UE_LOG(LogDinoGame, Log, TEXT("DinoSelfCheck[%s]: skipped - not in a match (main menu, or still loading)."), *Trigger);
		return Results;
	}

	const bool bHost = LocalController->HasAuthority();
	const bool bPIE = World->WorldType == EWorldType::PIE;
	const UGameInstance* GameInstance = World->GetGameInstance();
	const UDinoVoiceSubsystem* VoiceSettings = GameInstance ? GameInstance->GetSubsystem<UDinoVoiceSubsystem>() : nullptr;

	CheckVoiceOfOthers(Results, *GameState, *LocalController, bPIE);
	CheckVoicePlayback(Results, *World, *GameState, *LocalController);
	CheckWhatIHear(Results, *GameState, *LocalController, VoiceSettings);
	CheckMyView(Results, *GameState, *LocalController);
	CheckNameplates(Results, *GameState, *LocalController);
	CheckDayNight(Results, *World, *GameState);
	CheckObjective(Results, *World, *GameState, *LocalController);
	CheckBodyPoses(Results, *World);
	if (bHost)
	{
		CheckServerSends(Results, *World, *GameState, *LocalController);
		CheckRoundState(Results, *World, *GameState);
		CheckCreatureTargets(Results, *World);
		CheckCreaturesOnNavmesh(Results, *World);
		CheckRestraints(Results, *World);
		CheckRaptorNests(Results, *World);
		CheckBushes(Results, *World);
	}

	// A missing or lost mic is the machine, not the code - noted, not failed.
	if (VoiceSettings && !VoiceSettings->GetMicNotice().IsEmpty())
	{
		Skip(Results, TEXT("Microphone"), VoiceSettings->GetMicNotice());
	}

	int32 Passed = 0, Failed = 0, Skipped = 0;
	for (const FResult& Result : Results)
	{
		switch (Result.Outcome)
		{
		case FResult::EOutcome::Pass:
			++Passed;
			UE_LOG(LogDinoGame, Log, TEXT("DinoSelfCheck[%s]: PASS %s | %s"), *Trigger, *Result.Name, *Result.Detail);
			break;
		case FResult::EOutcome::Fail:
			++Failed;
			UE_LOG(LogDinoGame, Warning, TEXT("DinoSelfCheck[%s]: FAIL %s | %s"), *Trigger, *Result.Name, *Result.Detail);
			break;
		case FResult::EOutcome::Skip:
			++Skipped;
			UE_LOG(LogDinoGame, Log, TEXT("DinoSelfCheck[%s]: SKIP %s | %s"), *Trigger, *Result.Name, *Result.Detail);
			break;
		}
	}

	const ADinoPlayerState* Me = LocalController->GetPlayerState<ADinoPlayerState>();
	UE_LOG(LogDinoGame, Log, TEXT("DinoSelfCheck[%s]: %d passed, %d failed, %d skipped - %s as %s, match %s."),
		*Trigger, Passed, Failed, Skipped, bHost ? TEXT("host") : TEXT("client"),
		Me ? *Me->GetPlayerName() : TEXT("?"), *GameState->GetMatchState().ToString());

	return Results;
}

int32 DinoSelfCheck::CountFailures(const TArray<FResult>& Results)
{
	int32 Failed = 0;
	for (const FResult& Result : Results)
	{
		Failed += Result.Outcome == FResult::EOutcome::Fail ? 1 : 0;
	}
	return Failed;
}
