#include "DinoGameMode.h"

#include "DinoCharacter.h"
#include "DinoDamageTypes.h"
#include "DinoGame.h"
#include "DinoGameState.h"
#include "DinoPlayerController.h"
#include "DinoDowned.h"
#include "DinoHealthRules.h"
#include "DinoPlayerState.h"
#include "DinoSpectatorPawn.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "AI/DinoAIControllerBase.h"
#include "AI/DinoRaptorNest.h"
#include "Objectives/DinoBoatPart.h"
#include "Objectives/DinoCamp.h"
#include "Objectives/DinoObjectiveRules.h"
#include "Objectives/DinoObjectiveSite.h"
#include "Sound/SoundBase.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Online/DinoSessionSubsystem.h"
#include "Online/DinoVoiceRules.h"
#include "Online/DinoVoiceSubsystem.h"
#include "TimerManager.h"

namespace
{
	/**
	 * URL option carried across a restart. Its value is the number of players to wait for; 0
	 * means "go to the lobby".
	 *
	 * Always written explicitly, including as 0, because restarts are relative travels and a
	 * relative URL inherits the previous one's options. Leave it off a return-to-lobby and the
	 * option from the last restart carries over, so the "lobby" starts a round by itself.
	 */
	const TCHAR* AutoStartOption = TEXT("DinoAutoStart");

	TAutoConsoleVariable<float> CVarRunDayMinutes(TEXT("dino.Run.DayMinutes"), 5.0f,
		TEXT("Minutes of daylight from the round's start to sunset. Read when a round starts. Default 5. Host."));

	TAutoConsoleVariable<float> CVarRunNightMinutes(TEXT("dino.Run.NightMinutes"), 5.0f,
		TEXT("Minutes from sunset until the night overwhelms anyone still out and the run is lost. Read when a round starts. Default 5. Host."));

	TAutoConsoleVariable<float> CVarRunTimeScale(TEXT("dino.Run.TimeScale"), 1.0f,
		TEXT("How fast the run's time passes: 2 is twice as fast, 0 stops the clock. Live. Default 1. Host."));

	/** How often the host looks at the run clock. Lighting follows it every frame on every machine. */
	constexpr float RunClockInterval = 0.25f;
}

ADinoGameMode::ADinoGameMode()
{
	GameStateClass = ADinoGameState::StaticClass();
	PlayerStateClass = ADinoPlayerState::StaticClass();
	PlayerControllerClass = ADinoPlayerController::StaticClass();
	SpectatorClass = ADinoSpectatorPawn::StaticClass();

	// Keeps PlayerStates and their replicated data alive across level changes, so a co-op run
	// can move between maps without every player being torn down and rebuilt.
	bUseSeamlessTravel = true;

	// Every match waits in the lobby until the host starts it. Without this AGameMode starts
	// the moment one player is present.
	bDelayedStart = true;
}

void ADinoGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);

	AutoStartPlayerCount = UGameplayStatics::GetIntOption(Options, AutoStartOption, 0);
	if (AutoStartPlayerCount > 0)
	{
		UE_LOG(LogDinoNet, Log, TEXT("Round will start once %d player(s) have arrived."), AutoStartPlayerCount);
	}
}

void ADinoGameMode::InitGameState()
{
	Super::InitGameState();

	// The session subsystem lives on the game instance and survives travel, so the code is still
	// there after every map load. Read here, at the start of each map, rather than pushed from
	// the moment of hosting - a restart builds a fresh game state that would otherwise be blank.
	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	const UGameInstance* GameInstance = GetGameInstance();
	const UDinoSessionSubsystem* Sessions = GameInstance ? GameInstance->GetSubsystem<UDinoSessionSubsystem>() : nullptr;
	if (DinoState && Sessions)
	{
		DinoState->SetJoinCode(Sessions->GetCurrentJoinCode());
	}

	// The game state is new on every map, so these are bound again on every map.
	if (DinoState)
	{
		DinoState->OnPlayerStatusChanged.AddUniqueDynamic(this, &ADinoGameMode::HandlePlayerStatusChanged);
		DinoState->OnPlayerListChanged.AddUniqueDynamic(this, &ADinoGameMode::HandlePlayerListChanged);
	}
}

// --- Voice rules -----------------------------------------------------------------------------

void ADinoGameMode::OnMatchStateSet()
{
	Super::OnMatchStateSet();
	RefreshVoiceRules();
}

void ADinoGameMode::HandlePlayerStatusChanged(ADinoPlayerState* /*ChangedPlayer*/, EDinoPlayerStatus /*OldStatus*/, EDinoPlayerStatus /*NewStatus*/)
{
	RefreshVoiceRules();
}

void ADinoGameMode::HandlePlayerListChanged()
{
	RefreshVoiceRules();
}

void ADinoGameMode::RefreshVoiceRules()
{
	UWorld* World = GetWorld();
	if (!World || !GameState)
	{
		return;
	}

	// The rule itself is DinoVoiceRules::ShouldMute, shared with the self-check and the tests.
	const bool bRoundRunning = IsMatchInProgress();
	const UGameInstance* GameInstance = GetGameInstance();
	const UDinoVoiceSubsystem* VoiceSettings = GameInstance ? GameInstance->GetSubsystem<UDinoVoiceSubsystem>() : nullptr;

	FString Muted;
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* Listener = It->Get();
		const ADinoPlayerState* ListenerState = Listener ? Listener->GetPlayerState<ADinoPlayerState>() : nullptr;
		if (!ListenerState)
		{
			continue;
		}

		const ADinoPlayerController* DinoListener = Cast<ADinoPlayerController>(Listener);
		const bool bListenerAlive = ListenerState->IsAlive();
		const bool bSpectatorHearsLiving = !DinoListener || DinoListener->HearsLivingWhileSpectating();

		for (APlayerState* Other : GameState->PlayerArray)
		{
			const ADinoPlayerState* Speaker = Cast<ADinoPlayerState>(Other);
			if (!Speaker || Speaker == ListenerState || !Speaker->GetUniqueId().IsValid())
			{
				continue;
			}

			const bool bMute = DinoVoiceRules::ShouldMute(bRoundRunning, bListenerAlive, Speaker->IsAlive(), bSpectatorHearsLiving);

			if (bMute)
			{
				Listener->GameplayMutePlayer(Speaker->GetUniqueId());
				Muted += FString::Printf(TEXT(" %s-x->%s"), *Speaker->GetPlayerName(), *ListenerState->GetPlayerName());
			}
			else
			{
				// Only the host's own Tab-menu mutes are visible here; see UnmuteForGameplay.
				const bool bHostMutedThem = Listener->IsLocalController() && VoiceSettings && VoiceSettings->IsPlayerMuted(Speaker->GetUniqueId());
				UnmuteForGameplay(Listener, Speaker->GetUniqueId(), Listener->IsLocalController(), bHostMutedThem);
			}
		}
	}

	if (Muted != LastVoiceRules)
	{
		LastVoiceRules = Muted;
		UE_LOG(LogDinoNet, Log, TEXT("Voice rules: %s"),
			Muted.IsEmpty() ? TEXT("everyone hears everyone") : *FString::Printf(TEXT("muted (speaker -x-> listener):%s"), *Muted));
	}
}

void ADinoGameMode::UnmuteForGameplay(APlayerController* Listener, const FUniqueNetIdRepl& SpeakerId, bool bListenerIsHost, bool bListenerMutedThem)
{
	const FUniqueNetIdPtr Id = SpeakerId.GetUniqueNetId();
	const EVoiceBlockReasons* Reasons = Id.IsValid() ? Listener->MuteList.VoicePacketFilterMap.Find(Id.ToSharedRef()) : nullptr;
	const bool bWasGameplayMuted = Reasons && EnumHasAnyFlags(*Reasons, EVoiceBlockReasons::Gameplay);

	Listener->GameplayUnmutePlayer(SpeakerId);

	// The host's own controller is both the server's and the client's copy, and they share one
	// mute list. The gameplay mute's ClientMutePlayer then adds a second, "Muted" reason to that
	// same list, so the gameplay unmute above still sees a reason left and never unmutes: the
	// host would stop hearing that player for the rest of the session. Remote clients keep the
	// two halves on different machines and are unaffected. Skipped when the host muted that
	// player themselves in the Tab menu, which is the same "Muted" reason, meant to stay.
	if (bWasGameplayMuted && bListenerIsHost && !bListenerMutedThem)
	{
		UE_LOG(LogDinoNet, Log, TEXT("Voice: host unmute workaround applied for %s."), *SpeakerId.ToString());
		Listener->ClientUnmutePlayer(SpeakerId);
	}
}

void ADinoGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);

	UE_LOG(LogDinoNet, Log, TEXT("Player joined. Total players: %d"), GetNumPlayers());
	OnPlayerCountChanged(GetNumPlayers());
}

void ADinoGameMode::Logout(AController* Exiting)
{
	Super::Logout(Exiting);

	UE_LOG(LogDinoNet, Log, TEXT("Player left. Total players: %d"), GetNumPlayers());
	OnPlayerCountChanged(GetNumPlayers());

	// No explicit round-over check needed: ReadyToEndMatch is polled every tick and counts the
	// living, so the last survivor disconnecting ends the round the same way dying does.
}

// --- Players ---------------------------------------------------------------------------------

void ADinoGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	// Here rather than in PostLogin: after a seamless restart the engine skips PostLogin and calls
	// HandleSeamlessTravelPlayer, which also ends up here. Setting these in PostLogin lost the
	// host marker on every restart, and could carry a player's alive flag over from the last round.
	if (ADinoPlayerState* DinoState = NewPlayer ? NewPlayer->GetPlayerState<ADinoPlayerState>() : nullptr)
	{
		// On a listen server the host's controller is the only one that is local to the server.
		DinoState->SetIsHost(NewPlayer->IsLocalController());
		DinoState->SetStatus(EDinoPlayerStatus::Lobby);
	}

	// Spawns nobody here, thanks to PlayerCanRestart; may start the match if ReadyToStartMatch,
	// in which case RestartPlayer marks this player alive again.
	Super::HandleStartingNewPlayer_Implementation(NewPlayer);

	// Lobby players and late joiners watch until a round hands them a character. Done
	// explicitly: after a fresh join the engine leaves a pawnless player in no particular
	// state, with a camera stuck wherever the controller happened to spawn.
	if (NewPlayer && !NewPlayer->GetPawn())
	{
		BeginSpectating(NewPlayer);
	}
}

bool ADinoGameMode::PlayerCanRestart_Implementation(APlayerController* Player)
{
	return bStartingRound && Super::PlayerCanRestart_Implementation(Player);
}

void ADinoGameMode::RestartPlayer(AController* NewPlayer)
{
	Super::RestartPlayer(NewPlayer);

	if (NewPlayer && NewPlayer->GetPawn())
	{
		if (ADinoPlayerState* DinoState = NewPlayer->GetPlayerState<ADinoPlayerState>())
		{
			DinoState->SetStatus(EDinoPlayerStatus::Alive);
		}
	}
}

void ADinoGameMode::BeginSpectating(APlayerController* Player)
{
	if (!Player)
	{
		return;
	}

	// The engine's spectating state unpossesses the body on the server and spawns SpectatorClass
	// on the owning client only. Both halves are needed: ChangeState alone leaves the client
	// believing it is still playing, with no camera.
	//
	// The dead body is deliberately left in the world - hidden, with no collision, since death -
	// until the map reloads. Deleting it here froze joining players' spectator cameras: on their
	// machine the deletion could arrive while the controller still held the body, and Unreal's
	// answer to "my pawn was destroyed" (AController::PawnPendingDestroy) is to switch the
	// controller to Inactive, which destroys the spectator camera just created. It also keeps the
	// way open for a visible death marker.
	Player->ChangeState(NAME_Spectating);
	Player->ClientGotoState(NAME_Spectating);
}

void ADinoGameMode::DownPlayer(AController* Victim, TSubclassOf<UDamageType> Cause)
{
	ADinoPlayerState* VictimState = Victim ? Victim->GetPlayerState<ADinoPlayerState>() : nullptr;
	if (!VictimState || VictimState->GetStatus() != EDinoPlayerStatus::Alive)
	{
		return;
	}

	VictimState->SetStatus(EDinoPlayerStatus::Downed);
	UE_LOG(LogDinoNet, Log, TEXT("%s is down (%s)."), *VictimState->GetPlayerName(), *UDinoDamageType::NameOf(Cause));

	BleedOutEveryoneIfNoOneStanding();
}

void ADinoGameMode::RevivePlayer(AController* Reviver, AController* Revived)
{
	ADinoPlayerState* RevivedState = Revived ? Revived->GetPlayerState<ADinoPlayerState>() : nullptr;
	ADinoCharacter* Body = Revived ? Cast<ADinoCharacter>(Revived->GetPawn()) : nullptr;
	if (!RevivedState || RevivedState->GetStatus() != EDinoPlayerStatus::Downed || !Body)
	{
		return;
	}

	// Asked before the revive: once standing they are no longer food anywhere.
	ADinoRaptorNest* Nest = ADinoRaptorNest::FindNestHolding(GetWorld(), Body);

	// Body first: its own transition logs and restores movement, then the status says so.
	Body->Revive(DinoDowned::ReviveHealthFraction());
	RevivedState->SetStatus(EDinoPlayerStatus::Alive);

	if (Nest)
	{
		Nest->OnRescued(Body, Reviver);
	}

	const APlayerState* ReviverState = Reviver ? Reviver->PlayerState : nullptr;
	UE_LOG(LogDinoNet, Log, TEXT("%s was revived by %s."), *RevivedState->GetPlayerName(),
		ReviverState ? *ReviverState->GetPlayerName() : TEXT("?"));
}

void ADinoGameMode::BleedOutEveryoneIfNoOneStanding()
{
	if (!IsMatchInProgress() || !GameState)
	{
		return;
	}

	int32 Standing = 0;
	TArray<AController*> Downed;
	for (APlayerState* State : GameState->PlayerArray)
	{
		const ADinoPlayerState* Player = Cast<ADinoPlayerState>(State);
		if (!Player)
		{
			continue;
		}
		if (Player->GetStatus() == EDinoPlayerStatus::Alive)
		{
			++Standing;
		}
		else if (Player->GetStatus() == EDinoPlayerStatus::Downed && Player->GetOwningController())
		{
			Downed.Add(Player->GetOwningController());
		}
	}

	if (!DinoHealthRules::ShouldBleedOutEveryone(Standing, Downed.Num()))
	{
		return;
	}

	UE_LOG(LogDinoNet, Log, TEXT("Nobody is left standing to revive %d downed player(s); they bleed out."), Downed.Num());
	for (AController* Player : Downed)
	{
		KillPlayer(Player, UDinoDamageType_BleedOut::StaticClass());
	}
}

void ADinoGameMode::KillPlayer(AController* Victim, TSubclassOf<UDamageType> Cause)
{
	ADinoPlayerState* VictimState = Victim ? Victim->GetPlayerState<ADinoPlayerState>() : nullptr;

	// Once only. The body's own death calls back in here (step 2 below, and lethal damage), and a
	// player in the lobby or already dead has nothing left to lose.
	if (!VictimState || !VictimState->IsAlive())
	{
		return;
	}

	// 1. Status first, so the round-end check and every listener already see them as dead.
	VictimState->SetStatus(EDinoPlayerStatus::Dead, Cause);

	// 2. The body. A no-op when lethal damage got here first; the only route for a fall.
	if (ADinoCharacter* Body = Cast<ADinoCharacter>(Victim->GetPawn()))
	{
		Body->Die(Cause);
	}

	// 3. Round over waits SpectateDelay from this moment (ReadyToEndMatch); spectating starts
	// after the same delay, on the timer at the end.
	LastDeathTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;

	// 4. One line per death, on the host, with what did it.
	UE_LOG(LogDinoNet, Log, TEXT("%s %s (%s)."), *VictimState->GetPlayerName(),
		*UDinoDamageType::DescribeDeath(Cause), *UDinoDamageType::NameOf(Cause));

	// The last one standing dying leaves anyone still down with nobody to revive them.
	BleedOutEveryoneIfNoOneStanding();

	APlayerController* Player = Cast<APlayerController>(Victim);
	if (!Player)
	{
		return;
	}

	const TWeakObjectPtr<APlayerController> WeakPlayer(Player);
	FTimerHandle Unused;
	GetWorldTimerManager().SetTimer(Unused, FTimerDelegate::CreateWeakLambda(this, [this, WeakPlayer]()
	{
		// Skipped if the map is already reloading - a restart can land inside the delay.
		APlayerController* Dead = WeakPlayer.Get();
		if (Dead && (IsMatchInProgress() || GetMatchState() == MatchState::WaitingPostMatch))
		{
			BeginSpectating(Dead);
		}
	}), FMath::Max(SpectateDelay, 0.01f), false);
}

// --- Match flow ------------------------------------------------------------------------------

bool ADinoGameMode::ReadyToStartMatch_Implementation()
{
	// Manual start otherwise - bDelayedStart is what makes Super return false.
	if (AutoStartPlayerCount <= 0 || GetMatchState() != MatchState::WaitingToStart || GetNumPlayers() == 0)
	{
		return false;
	}

	// Never before the world has begun play. When everyone is already present as the map starts
	// - always, in solo - AGameMode asks this from StartPlay, and a "yes" there makes it skip
	// NotifyBeginPlay in HandleMatchIsWaitingToStart and start the round first: characters are
	// spawned and possessed before the world they are in has begun play, and the player could
	// neither move nor look. Waiting one tick puts a restart through the same order as the
	// lobby's Start button - world begins play, then the round starts - which is the path known
	// to work. AGameMode::Tick asks again every frame, so the delay is a single tick.
	if (!GetWorld() || !GetWorld()->HasBegunPlay())
	{
		return false;
	}

	// Seamless travel tracks players still loading in NumTravellingPlayers. A full reconnect -
	// which is what PIE always does - has no such count, so also wait for the head count the
	// restart recorded, with a timeout so one player who never comes back cannot block it.
	//
	// NumTravellingPlayers matters twice over: AGameMode::GetNumPlayers() counts players still
	// loading as well as those who have arrived, so the head count alone would be met before
	// anyone but the host had loaded - and a player who has not loaded cannot be spawned.
	const bool bEveryoneHere = NumTravellingPlayers == 0 && GetNumPlayers() >= AutoStartPlayerCount;

	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	if (AutoStartDeadline < 0.0)
	{
		AutoStartDeadline = Now + AutoStartTimeout;
	}
	const bool bTimedOut = Now >= AutoStartDeadline;

	if (bTimedOut && !bEveryoneHere)
	{
		UE_LOG(LogDinoNet, Warning, TEXT("Auto-start timed out after %.0fs with %d travelling - starting without them."),
			AutoStartTimeout, NumTravellingPlayers);
	}

	return bEveryoneHere || bTimedOut;
}

bool ADinoGameMode::ReadyToEndMatch_Implementation()
{
	if (!IsMatchInProgress())
	{
		return false;
	}

	// A won run ends with everyone alive, once its ending has been seen.
	if (WonTime >= 0.0)
	{
		const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		return Now - WonTime >= WinFadeSeconds + WinScreenSeconds;
	}

	const ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	if (!DinoState || DinoState->GetAlivePlayerCount() > 0)
	{
		return false;
	}

	// Hold round over for the same beat as spectating, so the last player to die sees it happen
	// before the menu covers it - or, for a run lost to nightfall, long enough to read its end screen.
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	const float Delay = DinoDayNightRules::RoundOverDelay(bNightfallDone, SpectateDelay, NightfallScreenSeconds);
	return LastDeathTime < 0.0 || Now - LastDeathTime >= Delay;
}

void ADinoGameMode::HandleMatchHasStarted()
{
	UE_LOG(LogDinoNet, Log, TEXT("Round starting with %d player(s)."), GetNumPlayers());

	// Spawning happens inside Super - see bStartingRound.
	bStartingRound = true;
	Super::HandleMatchHasStarted();
	bStartingRound = false;

	// One-shot: the next lobby on this map should wait for the host again.
	AutoStartPlayerCount = 0;
	LastDeathTime = -1.0;

	StartRunClock();
	SetUpObjective();
}

// --- Objective -------------------------------------------------------------------------------

void ADinoGameMode::SetUpObjective()
{
	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	if (!DinoState)
	{
		return;
	}
	WonTime = -1.0;
	DinoState->SetRunResult(EDinoRunResult::None);

	TArray<ADinoObjectiveSite*> Sites;
	for (TActorIterator<ADinoObjectiveSite> It(GetWorld()); It; ++It)
	{
		Sites.Add(*It);
	}
	const int32 Chosen = DinoObjectiveRules::PickSite(Sites.Num(), FMath::RandRange(0, FMath::Max(0, Sites.Num() - 1)));
	for (int32 Index = 0; Index < Sites.Num(); ++Index)
	{
		Sites[Index]->SetActive(Index == Chosen);
	}

	ADinoObjectiveSite* Site = Sites.IsValidIndex(Chosen) ? Sites[Chosen] : nullptr;
	DinoState->SetObjective(Site, Site ? Site->GetPart() : nullptr);
	if (Site)
	{
		UE_LOG(LogDinoNet, Log, TEXT("Objective: this round's site is %s (%d of %d), at %s."), *Site->GetName(), Chosen + 1, Sites.Num(),
			*Site->GetActorLocation().ToCompactString());
	}
	else
	{
		UE_LOG(LogDinoNet, Warning, TEXT("Objective: this map has no objective site (ADinoObjectiveSite), so the run cannot be won."));
	}
	RefreshObjectiveStage(TEXT("round start"));
}

void ADinoGameMode::OnObjectiveChanged(const TCHAR* Why)
{
	RefreshObjectiveStage(Why);
}

void ADinoGameMode::RefreshObjectiveStage(const TCHAR* Why)
{
	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	if (!DinoState)
	{
		return;
	}
	const ADinoObjectiveSite* Site = DinoState->GetObjectiveSite();
	const ADinoBoatPart* Part = DinoState->GetObjectivePart();
	const EDinoObjectiveStage Stage = DinoObjectiveRules::StageFor(Site != nullptr, Site && Site->IsRunning(),
		!Part || Part->IsLocked(), Part && Part->GetCarrier() != nullptr, Part && Part->IsDelivered());
	if (Stage != DinoState->GetObjectiveStage())
	{
		UE_LOG(LogDinoNet, Log, TEXT("Objective: %s -> %s (%s)."), *UEnum::GetDisplayValueAsText(DinoState->GetObjectiveStage()).ToString(),
			*UEnum::GetDisplayValueAsText(Stage).ToString(), Why);
		DinoState->SetObjectiveStage(Stage);
	}
}

void ADinoGameMode::DeliverPart(ADinoBoatPart* Part, ADinoCamp* Camp)
{
	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	if (!Part || !DinoState || !IsMatchInProgress() || DinoState->GetRunResult() != EDinoRunResult::None)
	{
		return;
	}
	const FString By = Part->GetCarrier() ? Part->GetCarrier()->GetName() : FString(TEXT("nobody - it was dropped there"));
	Part->MarkDelivered();
	RefreshObjectiveStage(TEXT("the part reached camp"));
	RunWon(FString::Printf(TEXT("the boat part reached %s, carried by %s"), *GetNameSafe(Camp), *By));
}

void ADinoGameMode::RunWon(const FString& How)
{
	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	if (!DinoState)
	{
		return;
	}
	DinoState->SetRunResult(EDinoRunResult::Won);
	WonTime = GetWorld()->GetTimeSeconds();

	// The day stops where it is: no nightfall after a win.
	SetObjectiveTimeScale(0.0f, TEXT("the run is won"));

	// And the dinosaurs stop where they are. A raptor mid-pounce at the moment of winning once
	// pinned, downed and killed the winner behind the victory screen.
	for (TActorIterator<ADinoAIControllerBase> It(GetWorld()); It; ++It)
	{
		It->StandDown(TEXT("the run is won"));
	}
	DinoState->MulticastRunWon(VictorySound, WinFadeSeconds);
	UE_LOG(LogDinoNet, Log, TEXT("Run won: %s. Round over in %.1f s."), *How, WinFadeSeconds + WinScreenSeconds);
}

bool ADinoGameMode::DebugObjective(const FString& Action, ADinoCharacter* Player, FString& Result)
{
	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	ADinoObjectiveSite* Site = DinoState ? DinoState->GetObjectiveSite() : nullptr;
	ADinoBoatPart* Part = DinoState ? DinoState->GetObjectivePart() : nullptr;
	if (!IsMatchInProgress())
	{
		Result = TEXT("Only during a round.");
		return false;
	}
	if (!Site || !Part)
	{
		Result = TEXT("This map has no objective site.");
		return false;
	}

	if (Action.Equals(TEXT("power"), ESearchCase::IgnoreCase))
	{
		Site->StartGenerator(Player);
	}
	else if (Action.Equals(TEXT("part"), ESearchCase::IgnoreCase))
	{
		if (!Player || !Site->IsRunning())
		{
			Result = TEXT("Start the generator first (DinoObjective power), and be in a body.");
			return false;
		}
		Site->EndAlarm(TEXT("DinoObjective part"));	// skips the wait
		if (Part->GetCarrier())
		{
			Part->Drop(TEXT("DinoObjective part"));
		}
		Part->PickUp(*Player);
	}
	else if (Action.Equals(TEXT("win"), ESearchCase::IgnoreCase))
	{
		DeliverPart(Part, nullptr);
	}
	else if (!Action.Equals(TEXT("status"), ESearchCase::IgnoreCase))
	{
		Result = FString::Printf(TEXT("Unknown \"%s\". Try: status, power, part, win."), *Action);
		return false;
	}

	Result = FString::Printf(TEXT("Objective: %s. %s; part %s."), *UEnum::GetDisplayValueAsText(DinoState->GetObjectiveStage()).ToString(),
		*Site->DescribeState(), *Part->DescribeState());
	return true;
}

// --- Run clock -------------------------------------------------------------------------------

float ADinoGameMode::CurrentRunRate() const
{
	return FMath::Max(0.0f, CVarRunTimeScale.GetValueOnGameThread()) * ObjectiveTimeScale;
}

void ADinoGameMode::StartRunClock()
{
	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	if (!DinoState)
	{
		return;
	}

	ObjectiveTimeScale = 1.0f;

	FDinoRunClock Clock;
	Clock.bRunning = true;
	Clock.DaySeconds = FMath::Max(1.0f, CVarRunDayMinutes.GetValueOnGameThread() * 60.0f);
	Clock.NightSeconds = FMath::Max(1.0f, CVarRunNightMinutes.GetValueOnGameThread() * 60.0f);
	Clock.ElapsedAtAnchor = 0.0;
	// The server's own time, which is what clients' GetServerWorldTimeSeconds tracks. Recorded
	// rather than assumed 0: seamless travel carries the world clock over.
	Clock.AnchorServerTime = DinoState->GetServerWorldTimeSeconds();
	Clock.Rate = CurrentRunRate();
	DinoState->SetRunClock(Clock);

	LastRunPhase = DinoDayNightRules::EPhase::Day;
	bNightfallDone = false;
	GetWorldTimerManager().SetTimer(RunClockTimer, this, &ADinoGameMode::UpdateRunClock, RunClockInterval, true);

	UE_LOG(LogDinoNet, Log, TEXT("Run clock started: %s of day, %s of night, at %.2fx (server time %.1f)."),
		*DinoDayNightRules::Clock(Clock.DaySeconds), *DinoDayNightRules::Clock(Clock.NightSeconds), Clock.Rate, Clock.AnchorServerTime);
}

void ADinoGameMode::UpdateRunClock()
{
	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	if (!DinoState || !DinoState->GetRunClock().bRunning)
	{
		return;
	}
	const double Now = DinoState->GetServerWorldTimeSeconds();

	// The console's scale is read live; a change re-anchors so the time of day carries on smoothly.
	const float Rate = CurrentRunRate();
	if (!FMath::IsNearlyEqual(Rate, DinoState->GetRunClock().Rate))
	{
		FDinoRunClock Changed = DinoState->GetRunClock();
		const float OldRate = Changed.Rate;
		Changed.SetRate(Rate, Now);
		DinoState->SetRunClock(Changed);
		UE_LOG(LogDinoNet, Log, TEXT("Run clock rate %.2fx -> %.2fx at %s elapsed."), OldRate, Rate,
			*DinoDayNightRules::Clock(Changed.ElapsedAt(Now)));
	}

	const FDinoRunClock& Clock = DinoState->GetRunClock();
	const DinoDayNightRules::EPhase Phase = Clock.PhaseAt(Now);
	if (Phase != LastRunPhase)
	{
		UE_LOG(LogDinoNet, Log, TEXT("Run clock: %s -> %s at %s elapsed."), DinoDayNightRules::Describe(LastRunPhase),
			DinoDayNightRules::Describe(Phase), *DinoDayNightRules::Clock(Clock.ElapsedAt(Now)));
		LastRunPhase = Phase;
	}

	// A won run is over; the night no longer matters.
	const bool bStillOut = DinoState->GetRunResult() == EDinoRunResult::None;
	if (Phase == DinoDayNightRules::EPhase::Over && IsMatchInProgress() && !bNightfallDone && bStillOut)
	{
		Nightfall();
	}
}

void ADinoGameMode::Nightfall()
{
	bNightfallDone = true;

	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	if (DinoState)
	{
		DinoState->SetRunResult(EDinoRunResult::Lost);
	}
	const float RoarDuration = NightfallRoar ? NightfallRoar->GetDuration() : 0.0f;
	const float Seconds = DinoDayNightRules::NightfallSeconds(RoarDuration, NightfallFallbackSeconds);

	// The roar and the fade start together on every machine; the deaths come when both end.
	if (DinoState)
	{
		DinoState->MulticastNightfall(NightfallRoar, Seconds);
	}
	GetWorldTimerManager().SetTimer(NightfallTimer, this, &ADinoGameMode::KillEveryoneStillOut, Seconds, false);

	UE_LOG(LogDinoNet, Log, TEXT("Night has fallen: the run is lost. Roar %s (%.1f s), fade to black, deaths in %.1f s%s."),
		NightfallRoar ? *NightfallRoar->GetName() : TEXT("not set"), RoarDuration, Seconds,
		NightfallRoar && FMath::IsNearlyEqual(Seconds, RoarDuration) ? TEXT(", timed to the roar") : TEXT(" (fallback length)"));
}

void ADinoGameMode::KillEveryoneStillOut()
{
	if (!IsMatchInProgress())
	{
		return;	// everyone died some other way in the meantime, and the round is already over
	}

	// Everyone still out - standing or down - is lost. Through KillPlayer like any death, so the
	// round ends the usual way, after the usual beat.
	TArray<AController*> StillOut;
	if (const ADinoGameState* DinoState = GetGameState<ADinoGameState>())
	{
		for (APlayerState* State : DinoState->PlayerArray)
		{
			const ADinoPlayerState* DinoPlayer = Cast<ADinoPlayerState>(State);
			if (DinoPlayer && DinoPlayer->IsAlive())
			{
				StillOut.Add(Cast<AController>(DinoPlayer->GetOwner()));
			}
		}
	}
	UE_LOG(LogDinoNet, Log, TEXT("Nightfall over: %d player(s) still out are overwhelmed."), StillOut.Num());
	for (AController* Player : StillOut)
	{
		KillPlayer(Player, UDinoDamageType_Nightfall::StaticClass());
	}
}

bool ADinoGameMode::JumpRunClock(double Elapsed)
{
	ADinoGameState* DinoState = GetGameState<ADinoGameState>();
	if (!DinoState || !IsMatchInProgress() || !DinoState->GetRunClock().bRunning)
	{
		return false;
	}
	FDinoRunClock Clock = DinoState->GetRunClock();
	Clock.JumpTo(Elapsed, DinoState->GetServerWorldTimeSeconds());
	DinoState->SetRunClock(Clock);
	UE_LOG(LogDinoNet, Log, TEXT("Run clock jumped to %s elapsed."), *DinoDayNightRules::Clock(Elapsed));
	return true;
}

void ADinoGameMode::SetObjectiveTimeScale(float Scale, const FString& Why)
{
	const float Clamped = FMath::Max(0.0f, Scale);
	if (FMath::IsNearlyEqual(Clamped, ObjectiveTimeScale))
	{
		return;
	}
	UE_LOG(LogDinoNet, Log, TEXT("Run time scale from objectives %.2f -> %.2f: %s."), ObjectiveTimeScale, Clamped, *Why);
	ObjectiveTimeScale = Clamped;
	UpdateRunClock();	// applies it now rather than at the next tick
}

bool ADinoGameMode::StartRound()
{
	if (GetMatchState() != MatchState::WaitingToStart)
	{
		return false;
	}

	StartMatch();
	return true;
}

void ADinoGameMode::RestartRound()
{
	ReloadMap(true);
}

void ADinoGameMode::ReturnToLobby()
{
	ReloadMap(false);
}

void ADinoGameMode::ReloadMap(bool bAutoStartRound)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// The map's package path, without the PIE prefix the editor adds to it.
	const FString MapPath = UWorld::RemovePIEPrefix(World->GetOutermost()->GetName());
	const FString URL = FString::Printf(TEXT("%s?%s=%d"), *MapPath, AutoStartOption,
		bAutoStartRound ? GetNumPlayers() : 0);

	UE_LOG(LogDinoNet, Log, TEXT("%s: travelling to %s"),
		bAutoStartRound ? TEXT("Restarting round") : TEXT("Returning to lobby"), *URL);

	// Relative, not absolute: a relative travel keeps the current URL's options, and one of
	// them is ?listen. Dropping it would leave the host standalone and every client stranded.
	World->ServerTravel(URL, /*bAbsolute*/ false);
}
