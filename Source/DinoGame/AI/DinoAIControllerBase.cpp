#include "AI/DinoAIControllerBase.h"

#include "AI/DinoStealth.h"
#include "DinoDowned.h"
#include "AI/DinoTargetRules.h"

#include "AI/DinoAttackComponent.h"
#include "AI/DinoCreature.h"
#include "AI/DinoCreatureSoundComponent.h"
#include "AI/DinoNestRules.h"
#include "AI/DinoRaptorNest.h"
#include "AI/DinoIdleComponent.h"
#include "AI/DinoNavRecoveryComponent.h"
#include "Components/CapsuleComponent.h"
#include "DinoCharacter.h"
#include "DinoGame.h"
#include "World/DinoBush.h"
#include "Perception/AISense_Sight.h"
#include "DrawDebugHelpers.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerState.h"
#include "Perception/AIPerceptionComponent.h"
#include "Perception/AISenseConfig_Hearing.h"
#include "Perception/AISenseConfig_Sight.h"
#include "Components/StateTreeAIComponent.h"
#include "EnvironmentQuery/EnvQuery.h"
#include "EnvironmentQuery/EnvQueryManager.h"
#include "EnvironmentQuery/EnvQueryTypes.h"
#include "NavigationSystem.h"
#include "NavigationData.h"
#include "NavMesh/RecastNavMesh.h"
#include "NavFilters/NavigationQueryFilter.h"
#include "Navigation/PathFollowingComponent.h"
#include "Components/StateTreeAIComponent.h"

namespace
{
	/**
	 * Shortest gap between chase moves when the last one keeps ending immediately - a target on
	 * a ledge it cannot path to, say. Short enough that a real stall is never visible, long
	 * enough that an unreachable target costs a few queries a second rather than one a frame.
	 */
	constexpr double ChaseRestartInterval = 0.25;

	/** Hunting without moving this far (cm) for this long (s) is worth a line in the log. */
	constexpr float StalledChaseMoveDistance = 100.0f;
	constexpr float StalledChaseSeconds = 3.0f;

	/** This close (cm, flat) to where its path ends, a creature is there. */
	constexpr float AtPathEndDistance = 100.0f;

	/**
	 * Rejects sentinel and garbage positions.
	 *
	 * AI perception reports FAISystem::InvalidLocation - FVector(FLT_MAX) - on some sight
	 * failure paths. Fed into a move request it is not an error anyone notices: with partial
	 * paths enabled the creature simply walks toward the edge of the world, which reads as
	 * "it turned the wrong way" rather than "the destination is 3.4e38".
	 *
	 * The threshold is far outside any real level but far below FLT_MAX.
	 */
	bool IsUsableWorldLocation(const FVector& Location)
	{
		return !Location.ContainsNaN() && Location.GetAbsMax() < 1.0e9f;
	}
}

ADinoAIControllerBase::ADinoAIControllerBase()
{
	// Must stay true, even though nothing here overrides Tick.
	//
	// AAIController::Tick is not idle work - it is the only caller of UpdateControlRotation,
	// which is what aims the controller's control rotation at the focus target, or copies the
	// pawn's facing when there is none. APawn::GetViewRotation returns that control rotation,
	// and AI perception takes its sight direction from it.
	//
	// So disabling this does not save a tick, it freezes the creature's vision at whatever
	// direction the controller spawned facing. The pawn still moves, still turns, still paths
	// correctly - component ticks are registered separately from the actor's - while its sight
	// cone stays pinned to its spawn orientation. It fails to see things in front of it and
	// spots things behind it, and nothing in the movement or perception setup looks wrong.
	PrimaryActorTick.bCanEverTick = true;

	Perception = CreateDefaultSubobject<UAIPerceptionComponent>(TEXT("Perception"));
	SetPerceptionComponent(*Perception);

	SightConfig = CreateDefaultSubobject<UAISenseConfig_Sight>(TEXT("SightConfig"));
	HearingConfig = CreateDefaultSubobject<UAISenseConfig_Hearing>(TEXT("HearingConfig"));

	// Affiliation is the classic silent failure here. It defaults to enemies only, and
	// with no team set up every player counts as neutral - so perception fires never,
	// with no warning and nothing in the log. Detect everything and filter ourselves in
	// IsValidTarget, where the rule is visible.
	SightConfig->DetectionByAffiliation.bDetectEnemies = true;
	SightConfig->DetectionByAffiliation.bDetectNeutrals = true;
	SightConfig->DetectionByAffiliation.bDetectFriendlies = true;

	HearingConfig->DetectionByAffiliation.bDetectEnemies = true;
	HearingConfig->DetectionByAffiliation.bDetectNeutrals = true;
	HearingConfig->DetectionByAffiliation.bDetectFriendlies = true;

	Perception->ConfigureSense(*SightConfig);
	Perception->ConfigureSense(*HearingConfig);
	Perception->SetDominantSense(SightConfig->GetSenseImplementation());

	StateTreeAI = CreateDefaultSubobject<UStateTreeAIComponent>(TEXT("StateTreeAI"));
	Idle = CreateDefaultSubobject<UDinoIdleComponent>(TEXT("Idle"));
	NavRecovery = CreateDefaultSubobject<UDinoNavRecoveryComponent>(TEXT("NavRecovery"));

	// Started explicitly in OnPossess instead, so it runs only on the server and only once
	// there is actually a pawn to act on. Automatic start would fire on clients too, where
	// there is no AI to run.
	StateTreeAI->SetStartLogicAutomatically(false);
}

void ADinoAIControllerBase::BeginPlay()
{
	Super::BeginPlay();

	// Applied here rather than in the constructor so EditDefaultsOnly overrides set on a
	// Blueprint child are picked up; constructor values would be the C++ defaults only.
	ApplySightConfig();

	if (HearingConfig)
	{
		HearingConfig->HearingRange = HearingRange;
		HearingConfig->SetMaxAge(MemoryDuration);
		Perception->ConfigureSense(*HearingConfig);
	}

	Perception->OnTargetPerceptionUpdated.AddDynamic(this, &ADinoAIControllerBase::HandlePerceptionUpdated);
}

void ADinoAIControllerBase::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);

	// AI runs on the server only. A controller existing anywhere else is a bug, but log
	// it rather than assert - a playtest surviving is worth more than a clean crash.
	if (!HasAuthority())
	{
		UE_LOG(LogDinoGame, Warning, TEXT("%s possessed a pawn without authority; AI will not run."), *GetName());
		return;
	}

	// Read before the StateTree starts, and before anything has slowed it.
	if (const ACharacter* Body = Cast<ACharacter>(InPawn); Body && Body->GetCharacterMovement())
	{
		FullMoveSpeed = Body->GetCharacterMovement()->MaxWalkSpeed;
		RefreshMoveSpeed();
	}

	if (StateTreeAI)
	{
		// An unassigned StateTree logs its own warning from the component. That warning is
		// worth leaving audible: it is the difference between "the creature has no brain"
		// and "the creature's brain is broken", which look identical in game.
		StateTreeAI->StartLogic();

		// StartLogic fails with one LogStateTree error and nothing else - when no tree is
		// assigned, or when the tree's schema names an AI Controller Class this controller does
		// not inherit from (a duplicated controller Blueprint is a sibling, not a child). The
		// creature then looks half-alive rather than broken: perception and attacks run from
		// C++ without the tree, so it notices you and lunges, but never walks or searches.
		if (!StateTreeAI->IsRunning())
		{
			DinoScreenError(FString::Printf(
				TEXT("%s: StateTree did not start. Either none is assigned, or the tree's schema ")
				TEXT("AI Controller Class is one this controller does not inherit from - set it to ")
				TEXT("DinoAIControllerBase. It will perceive and attack but never move."),
				*GetName()));
		}
	}

	// Found rather than required: a creature with no attack component simply never attacks,
	// which is the right answer for a herbivore.
	AttackComponent = InPawn ? InPawn->FindComponentByClass<UDinoAttackComponent>() : nullptr;
	if (AttackComponent)
	{
		AttackBeganHandle = AttackComponent->OnAttackBegan.AddUObject(this, &ADinoAIControllerBase::HandleAttackBegan);
		AttackFinishedHandle = AttackComponent->OnAttackFinished.AddUObject(this, &ADinoAIControllerBase::HandleAttackFinished);
	}

	GetWorldTimerManager().SetTimer(CombatTimer, this, &ADinoAIControllerBase::TickCombat, 0.1f, true);

	// A creature placed in the level as a vision test target stands where it was put from the
	// first frame, rather than starting to wander and having to be stopped.
	if (const ADinoCreature* Creature = Cast<ADinoCreature>(InPawn); Creature && Creature->bVisionTestOnStart)
	{
		SetVisionTest(true);
	}
}

void ADinoAIControllerBase::OnUnPossess()
{
	if (AttackComponent)
	{
		// Unbound before cancelling, so the cancel releases any victim without the finish
		// handler making awareness decisions for a creature that is losing its controller.
		AttackComponent->OnAttackBegan.Remove(AttackBeganHandle);
		AttackComponent->OnAttackFinished.Remove(AttackFinishedHandle);
		AttackComponent->CancelAttack();
		AttackComponent = nullptr;
	}

	GetWorldTimerManager().ClearTimer(CombatTimer);
	if (NavRecovery)
	{
		NavRecovery->Cancel(TEXT("its controller let go of it"));
	}

	// Handed back at full speed: the next controller reads it as the creature's own.
	if (const ACharacter* Body = Cast<ACharacter>(GetPawn()); Body && Body->GetCharacterMovement() && FullMoveSpeed > 0.0f)
	{
		Body->GetCharacterMovement()->MaxWalkSpeed = FullMoveSpeed;
	}
	FullMoveSpeed = -1.0f;

	Super::OnUnPossess();
}

bool ADinoAIControllerBase::IsValidTarget(const AActor* Actor) const
{
	if (!Actor)
	{
		return false;
	}

	// Players only for now. Creature-versus-creature perception (a raptor noticing a
	// herbivore, birds scattering from a predator) is a later slice, and wants a faction
	// concept rather than this check.
	//
	// A player *character*, not any pawn with a player behind it. AI sight registers every pawn
	// in the world as visible by default (UAISense_Sight::bAutoRegisterAllPawnsAsSources), and
	// a spectator camera is a pawn possessed by a player - so the looser rule had creatures
	// hunting the host's spectator camera around the lobby.
	const ADinoCharacter* Player = Cast<ADinoCharacter>(Actor);
	if (!Player || Player->GetPlayerState() == nullptr || !Player->IsAlive())
	{
		return false;
	}

	// Held by someone else. Held by this creature is still a valid target - it is the one being
	// attacked.
	if (Player->IsRestrained() && Player->GetRestrainingCreature() != GetPawn())
	{
		return false;
	}

	// Prey lying in a nest is left for the nest - not hunted again where it lies, by anyone.
	if (ADinoRaptorNest::IsFoodInAnyNest(GetWorld(), Player))
	{
		return false;
	}

	// The player a flare just shot it off - left alone for a while, so a revive is possible.
	if (Player == FlaredOffVictim.Get() && GetWorld() && GetWorld()->GetTimeSeconds() < FlaredOffVictimUntil)
	{
		return false;
	}

	return true;
}

void ADinoAIControllerBase::HandlePerceptionUpdated(AActor* Actor, FAIStimulus Stimulus)
{
	if (!HasAuthority() || IsCreatureDead() || bStoodDown)
	{
		return;
	}

	// Any change at all, for anyone: rebuild from scratch rather than reacting to this one event.
	if (bVisionTest)
	{
		RefreshVisionTest();
		return;
	}

	const bool bBySight = Stimulus.Type == UAISense::GetSenseID<UAISense_Sight>();

	// Before any of the filters below, which drop a loss that arrives mid-attack or while it is
	// investigating someone else: any break in sight of who it was hunting counts.
	if (bBySight && !Stimulus.WasSuccessfullySensed() && Actor && Actor == HuntedTarget.Get() && !bLostSightOfHunted)
	{
		bLostSightOfHunted = true;
		UE_LOG(LogDinoGame, Log, TEXT("%s: %s, whom it was hunting, is out of its sight."), *GetName(), *Actor->GetName());
	}

	if (!IsValidTarget(Actor))
	{
		return;
	}

	if (Stimulus.WasSuccessfullySensed())
	{
		// A hunt or an attack in progress is never redirected from here. A sound never redirects
		// it at all; a sighting of someone else is ReconsiderTarget's call, which applies "closest
		// wins" and the switch cooldown. Acquiring here took whoever was noticed last, however far
		// away - and mid-attack swapped the target out from under a raptor still pinning someone.
		const EDinoAwareness Awareness = GetAwareness();
		const bool bCommitted = Awareness == EDinoAwareness::Hunting || IsEngagedInAttack();
		if (bCommitted && (!bBySight || Actor != CurrentTarget))
		{
			UE_LOG(LogDinoGame, Verbose, TEXT("%s noticed %s by %s while %s; not redirecting."), *GetName(),
				*Actor->GetName(), bBySight ? TEXT("sight") : TEXT("sound"), *DinoAwarenessName(Awareness));
			return;
		}

		if (!bBySight)
		{
			// A noise is a direction, not an identification. Suspicious had no StateTree state, so
			// a heard player used to leave the creature standing; searching is the behaviour.
			Investigate(IsUsableWorldLocation(Stimulus.StimulusLocation) ? Stimulus.StimulusLocation : Actor->GetActorLocation(),
				Actor, TEXT("heard"));
			return;
		}

		if (GetWorld()->GetTimeSeconds() < ForcedInvestigationUntil && Actor != ForcedInvestigationSource.Get())
		{
			return; // just shot: see ForcedInvestigationCommitSeconds
		}

		AcquireTarget(Actor, Stimulus.StimulusLocation, bBySight);
		return;
	}

	// Stimulus expired. Only sight loss matters: hearing stimuli always expire, and
	// treating that as "lost the target" would cancel a hunt every time a noise aged out.
	if (!bBySight || Actor != CurrentTarget)
	{
		return;
	}

	bHasLiveContact = false;

	// The actor's own location is the correct answer anyway: at the instant sight breaks,
	// where the target is *is* where it was last seen.
	LastKnownLocation = IsUsableWorldLocation(Stimulus.StimulusLocation)
		? Stimulus.StimulusLocation
		: Actor->GetActorLocation();

	// Captured at the moment of loss, not continuously: what matters is which way you were
	// going when you disappeared, which is the only clue the creature actually has.
	const FVector Velocity = Actor->GetVelocity();
	if (!Velocity.IsNearlyZero())
	{
		LastKnownDirection = Velocity.GetSafeNormal();
	}
	else if (const APawn* Self = GetPawn())
	{
		// A target that was standing still when it vanished gives no heading at all, and a zero
		// direction collapses the predicted location onto the last known one - which removes
		// the entire forward bias and leaves the creature searching uniformly, including
		// behind itself. "Further along the line from me to where you were" is a poor guess
		// but a much better one than none.
		LastKnownDirection = (LastKnownLocation - Self->GetActorLocation()).GetSafeNormal2D();
	}
	else
	{
		LastKnownDirection = FVector::ZeroVector;
	}

	// Seed the search at the last known location so the first leg always goes there, whatever
	// the query later decides.
	NextSearchPoint = LastKnownLocation;

	UE_LOG(LogDinoGame, Log, TEXT("%s lost sight of %s at %s"),
		*GetName(), *Actor->GetName(), *LastKnownLocation.ToCompactString());

	// Mid-attack, record the loss and stop there. HandleAttackFinished reads bHasLiveContact
	// and starts the search itself; doing it here would pull the creature out of its attack.
	if (IsEngagedInAttack())
	{
		return;
	}

	// Hold the hunt briefly. Only from Hunting: a Suspicious creature investigating a noise has
	// nothing to persist with, and giving it a grace period would let a sound alone keep it
	// locked on.
	if (HuntPersistenceAfterLosingSight > 0.0f && GetAwareness() == EDinoAwareness::Hunting)
	{
		GetWorldTimerManager().SetTimer(
			LostSightTimer, this, &ADinoAIControllerBase::BeginSearching,
			HuntPersistenceAfterLosingSight, false);
		return;
	}

	BeginSearching();
}

void ADinoAIControllerBase::AcquireTarget(AActor* Actor, const FVector& SensedLocation, bool bBySight)
{
	const bool bIsNewEncounter = CurrentTarget != Actor;
	if (bIsNewEncounter)
	{
		LastTargetChangeTime = GetWorld()->GetTimeSeconds();
	}

	CurrentTarget = Actor;
	LastKnownLocation = IsUsableWorldLocation(SensedLocation)
		? SensedLocation
		: Actor->GetActorLocation();
	bHasLiveContact = bBySight;

	GetWorldTimerManager().ClearTimer(MemoryTimer);

	// Regaining sight inside the persistence window cancels the pending drop, so a chase
	// through broken cover stays one continuous hunt rather than a string of short ones.
	GetWorldTimerManager().ClearTimer(LostSightTimer);

	// Keep the eyes on the target while the body follows the path. See bTrackTargetWithEyes:
	// without this the sight cone points along the route, not at the thing being hunted.
	if (bBySight && bTrackTargetWithEyes)
	{
		SetFocus(Actor);
	}

	// Only sight acquires a target. A noise is a direction, not an identification, and goes
	// through Investigate instead; Suspicious, which this used to set for one, has no StateTree
	// state and left the creature standing.
	if (!bBySight)
	{
		UE_LOG(LogDinoGame, Warning, TEXT("%s: AcquireTarget called for something not seen (%s) - use Investigate. Searching instead."),
			*GetName(), *GetNameSafe(Actor));
		Investigate(LastKnownLocation, Actor, TEXT("a non-sight acquisition"));
		return;
	}

	// Decided before the awareness change, which is what the creature's sounds react to.
	bHuntResumedInSight = Actor == HuntedTarget.Get() && !bLostSightOfHunted;
	if (Actor != HuntedTarget.Get() || bLostSightOfHunted)
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s now hunting %s (%s)."), *GetName(), *Actor->GetName(),
			Actor == HuntedTarget.Get() ? TEXT("found again after losing sight") : TEXT("a new sighting"));
	}
	else if (GetAwareness() != EDinoAwareness::Hunting)
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s back on %s, never out of its sight: the same hunt."), *GetName(), *Actor->GetName());
	}
	HuntedTarget = Actor;
	bLostSightOfHunted = false;

	SetAwareness(EDinoAwareness::Hunting);

	if (bIsNewEncounter)
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s acquired %s by %s"),
			*GetName(), *Actor->GetName(), bBySight ? TEXT("sight") : TEXT("sound"));
		BP_OnTargetAcquired(Actor, bBySight);
	}
}

void ADinoAIControllerBase::BeginSearching()
{
	// Contact may have returned and gone again between the timer being set and it firing;
	// the acquire path clears this timer, but a target destroyed mid-window would not.
	if (!CurrentTarget || bVisionTest)
	{
		return;
	}

	// The eyes stop tracking here. Past this point the creature genuinely does not know where
	// the target is, and leaving focus set would keep its sight cone pinned to a position it
	// has no right to know - the search would then be theatre over perfect information.
	ClearFocus(EAIFocusPriority::Gameplay);

	SetAwareness(EDinoAwareness::Searching);

	UE_LOG(LogDinoGame, Log, TEXT("%s giving up the chase, searching near %s"),
		*GetName(), *LastKnownLocation.ToCompactString());

	BP_OnContactLost(CurrentTarget, LastKnownLocation);

	// Started here rather than at the moment of loss so the persistence window does not come
	// out of the player's escape window.
	GetWorldTimerManager().SetTimer(
		MemoryTimer, this, &ADinoAIControllerBase::ForgetTarget, MemoryDuration, false);
}

void ADinoAIControllerBase::ForgetHunted()
{
	HuntedTarget.Reset();
	bLostSightOfHunted = true;
	bHuntResumedInSight = false;
}

void ADinoAIControllerBase::ForgetTarget()
{
	if (bHasLiveContact)
	{
		return;
	}

	UE_LOG(LogDinoGame, Log, TEXT("%s gave up searching."), *GetName());

	ClearFocus(EAIFocusPriority::Gameplay);
	CurrentTarget = nullptr;
	ForgetHunted();
	ResetBushChecks();
	SetAwareness(EDinoAwareness::Unaware);
	BP_OnTargetForgotten();
}

EDinoAwareness ADinoAIControllerBase::GetAwareness() const
{
	const ADinoCreature* Creature = Cast<ADinoCreature>(GetPawn());
	return Creature ? Creature->GetAwareness() : EDinoAwareness::Unaware;
}

void ADinoAIControllerBase::SetAwareness(EDinoAwareness NewAwareness)
{
	// Perception keeps running while locked - the creature still tracks targets, it just
	// does not get to change state. That way releasing the lock resumes from reality
	// rather than from whatever was true when the lock was applied.
	if (bAwarenessLocked)
	{
		return;
	}

	// The same idea for attacks: see IsEngagedInAttack. HandleAttackFinished runs after the
	// component is free again, so it is never blocked by this.
	if (IsEngagedInAttack() && NewAwareness != EDinoAwareness::Attacking)
	{
		return;
	}

	ApplyAwareness(NewAwareness);
}

void ADinoAIControllerBase::DebugForceAwareness(EDinoAwareness NewAwareness)
{
	bAwarenessLocked = true;
	ApplyAwareness(NewAwareness);

	DinoScreenLog(FString::Printf(TEXT("%s forced to %s (locked)"),
		*GetName(), *DinoAwarenessName(NewAwareness)),
		DinoAwarenessColor(NewAwareness), 8.0f);
}

void ADinoAIControllerBase::DebugReleaseAwareness()
{
	if (!bAwarenessLocked)
	{
		return;
	}

	bAwarenessLocked = false;

	// Re-derive from what perception currently knows, rather than leaving the forced state
	// sitting there until the next stimulus happens to arrive. Mid-attack, stay in Attacking and
	// let the attack's own finish decide - leaving now would cancel it.
	ApplyAwareness(IsEngagedInAttack()
		? EDinoAwareness::Attacking
		: (bHasLiveContact
			? EDinoAwareness::Hunting
			: (CurrentTarget ? EDinoAwareness::Searching : EDinoAwareness::Unaware)));

	DinoScreenLog(FString::Printf(TEXT("%s released to perception"), *GetName()), FColor::White, 8.0f);
}

void ADinoAIControllerBase::ApplyAwareness(EDinoAwareness NewAwareness)
{
	ADinoCreature* Creature = Cast<ADinoCreature>(GetPawn());
	if (!Creature || Creature->GetAwareness() == NewAwareness)
	{
		return;
	}

	// A fresh search starts narrow again; without this the radius stays wide from the last one.
	if (NewAwareness == EDinoAwareness::Searching && Creature->GetAwareness() != EDinoAwareness::Searching)
	{
		LegsThisSearch = 0;
		ResetBushChecks();
	}

	Creature->SetAwareness(NewAwareness);
	RefreshMoveSpeed();

	// The StateTree drives off this event rather than reading the enum every tick. Sent
	// after the pawn is updated, so anything the tree reads on entry sees the new value.
	//
	// Only to a running tree: a stopped one - a dead creature, a vision test - logs a warning
	// for every event it is sent.
	if (StateTreeAI && StateTreeAI->IsRunning())
	{
		const FGameplayTag Tag = DinoAwarenessTags::FromAwareness(NewAwareness);
		if (Tag.IsValid())
		{
			StateTreeAI->SendStateTreeEvent(Tag);
		}
	}
}

void ADinoAIControllerBase::RefreshMoveSpeed()
{
	const ACharacter* Body = Cast<ACharacter>(GetPawn());
	UCharacterMovementComponent* Movement = Body ? Body->GetCharacterMovement() : nullptr;
	if (!Movement || FullMoveSpeed <= 0.0f)
	{
		return;
	}

	const float Factor = DinoMoveRules::SpeedFactor(GetAwareness(), Idle ? Idle->GetWalkSpeedMultiplier() : 1.0f, SearchSpeedMultiplier);
	const float Speed = FullMoveSpeed * Factor;
	if (FMath::IsNearlyEqual(Movement->MaxWalkSpeed, Speed, 0.1f))
	{
		return;
	}

	Movement->MaxWalkSpeed = Speed;
	UE_LOG(LogDinoGame, Log, TEXT("%s moves at %.0f cm/s while %s (%.0f%% of its full %.0f)."), *GetNameSafe(Body), Speed,
		*DinoAwarenessName(GetAwareness()), Factor * 100.0f, FullMoveSpeed);
}

void ADinoAIControllerBase::LogTuning()
{
	FString Slopes;
	const bool bSlopesOk = CheckSlopes(Slopes);
	UE_LOG(LogDinoGame, Log, TEXT("%s tuning: hunts at %.0f cm/s, searches at %.0f%%, strolls at %.0f%%; tracks for %.1f s after losing sight, then searches for %.0f s; %s%s; looks %.0f m for a way back onto its navmesh."),
		*GetNameSafe(GetPawn()), FullMoveSpeed, SearchSpeedMultiplier * 100.0f, (Idle ? Idle->GetWalkSpeedMultiplier() : 1.0f) * 100.0f,
		HuntPersistenceAfterLosingSight, MemoryDuration, *Slopes, bSlopesOk ? TEXT("") : TEXT(" - WRONG WAY ROUND"),
		NavRecovery ? NavRecovery->GetSearchRadius() / 100.0f : 0.0f);
}

bool ADinoAIControllerBase::CheckSlopes(FString& OutDetail) const
{
	const ACharacter* Body = Cast<ACharacter>(GetPawn());
	const UCharacterMovementComponent* Movement = Body ? Body->GetCharacterMovement() : nullptr;
	const ARecastNavMesh* NavMesh = Cast<ARecastNavMesh>(GetCreatureNavData());
	if (!Movement || !NavMesh)
	{
		OutDetail = TEXT("no navmesh to compare its walkable slope with");
		return true;
	}

	const float Walkable = Movement->GetWalkableFloorAngle();
	const bool bOk = DinoMoveRules::CanWalkItsNavmesh(Walkable, NavMesh->AgentMaxSlope);
	OutDetail = FString::Printf(TEXT("walks slopes up to %.1f deg, its navmesh (%s) covers up to %.1f%s"), Walkable, *NavMesh->GetName(),
		NavMesh->AgentMaxSlope, bOk ? TEXT("") : TEXT(": raise Walkable Floor Angle on its Character Movement above that, or lower the navmesh's Agent Max Slope and Build Paths"));
	return bOk;
}

bool ADinoAIControllerBase::CheckMoveSpeed(FString& OutDetail) const
{
	const ACharacter* Body = Cast<ACharacter>(GetPawn());
	const UCharacterMovementComponent* Movement = Body ? Body->GetCharacterMovement() : nullptr;
	if (!Movement || FullMoveSpeed <= 0.0f)
	{
		OutDetail = TEXT("no movement component, or its speed was never read");
		return false;
	}

	const float Factor = DinoMoveRules::SpeedFactor(GetAwareness(), Idle ? Idle->GetWalkSpeedMultiplier() : 1.0f, SearchSpeedMultiplier);
	OutDetail = FString::Printf(TEXT("%.0f cm/s while %s, expected %.0f (%.0f%% of its full %.0f)"), Movement->MaxWalkSpeed,
		*DinoAwarenessName(GetAwareness()), FullMoveSpeed * Factor, Factor * 100.0f, FullMoveSpeed);
	return FMath::IsNearlyEqual(Movement->MaxWalkSpeed, FullMoveSpeed * Factor, 1.0f);
}

FString ADinoAIControllerBase::DescribeState() const
{
	const ADinoCreature* Creature = Cast<ADinoCreature>(GetPawn());
	const FName Species = Creature && !Creature->SpeciesName.IsNone()
		? Creature->SpeciesName
		: FName(Creature ? *Creature->GetClass()->GetName() : TEXT("<no pawn>"));

	FString AttackText = AttackComponent ? AttackComponent->DescribeAttack() : FString();
	if (bChasing)
	{
		AttackText = AttackText.IsEmpty() ? DescribeChase() : AttackText + TEXT(" | ") + DescribeChase();
	}
	if (IsRecoveringNavmesh())
	{
		AttackText = AttackText.IsEmpty() ? NavRecovery->Describe() : AttackText + TEXT(" | ") + NavRecovery->Describe();
	}

	return FString::Printf(TEXT("%s: %s%s | target=%s | contact=%s | lastKnown=%s | goal=%s%s%s"),
		*Species.ToString(),
		*DinoAwarenessName(GetAwareness()),
		bVisionTest ? TEXT(" [VISION TEST]") : (bAwarenessLocked ? TEXT(" [LOCKED]") : TEXT("")),
		CurrentTarget ? *CurrentTarget->GetName() : TEXT("none"),
		bHasLiveContact ? TEXT("live") : TEXT("memory"),
		CurrentTarget ? *LastKnownLocation.ToCompactString() : TEXT("-"),
		*ActiveSearchDestination.ToCompactString(),
		AttackText.IsEmpty() ? TEXT("") : TEXT(" | "),
		*AttackText);
}

// --- Combat ----------------------------------------------------------------------------------

bool ADinoAIControllerBase::IsEngagedInAttack() const
{
	return AttackComponent && AttackComponent->IsBusy();
}

bool ADinoAIControllerBase::IsCreatureDead() const
{
	const ADinoCreature* Creature = Cast<ADinoCreature>(GetPawn());
	return Creature && Creature->IsDead();
}

void ADinoAIControllerBase::TickCombat()
{
	if (IsCreatureDead() || bStoodDown)
	{
		return;
	}

	// Here rather than on possession: the navmesh may not be registered yet then.
	if (!bTuningLogged)
	{
		bTuningLogged = true;
		LogTuning();
	}

	// Perception only reports changes, and a player dying in plain sight is not one. Re-checked
	// here so the readout never shows a creature still "seeing" someone who is no longer there.
	if (bVisionTest)
	{
		RefreshVisionTest();
		return;
	}

	// Off its navmesh nothing else can move it, so this comes before anything that decides where to
	// go. Not while attacking or staggered: the attack moves it, and it is checked when that ends.
	if (NavRecovery)
	{
		NavRecovery->Update(!IsEngagedInAttack());
	}

	// A target that died or was grabbed by another creature mid-hunt. Mid-attack, leave it to
	// HandleAttackFinished instead, so the attack plays out rather than snapping to idle.
	if (CurrentTarget && !IsEngagedInAttack() && !IsValidTarget(CurrentTarget))
	{
		DropCurrentTarget(TEXT("target is no longer valid"));
	}

	// Under a debug lock the StateTree task drives attacks instead, so a forced state is not
	// fought by the normal triggers.
	if (bAwarenessLocked)
	{
		return;
	}

	CheckGuardedNest();

	// Before the attack check, so an attack this tick goes for whoever is now closest.
	AcquireVisibleWhileNotHunting();
	ReconsiderTarget();
	CheckCloseSense();
	CheckHiddenPlayers();

	// Mid-leap back onto its navmesh: in the air, nothing to attack from.
	if (!AttackComponent || (NavRecovery && NavRecovery->IsLeaping()))
	{
		return;
	}

	AttackComponent->TryStartAttack(false);
}

bool ADinoAIControllerBase::IsRecoveringNavmesh() const
{
	return NavRecovery && NavRecovery->IsRecovering();
}

FPathFollowingRequestResult ADinoAIControllerBase::MoveTo(const FAIMoveRequest& MoveRequest, FNavPathSharedPtr* OutPath)
{
	if (IsRecoveringNavmesh() && !NavRecovery->IsIssuingMove())
	{
		FPathFollowingRequestResult Refused;
		Refused.Code = EPathFollowingRequestResult::Failed;
		return Refused;
	}
	return Super::MoveTo(MoveRequest, OutPath);
}

void ADinoAIControllerBase::ReconsiderTarget()
{
	if (GetAwareness() != EDinoAwareness::Hunting || !CurrentTarget || IsEngagedInAttack())
	{
		return;
	}

	float CandidateDistance = 0.0f;
	AActor* Candidate = FindNearestVisibleTarget(CurrentTarget, &CandidateDistance);
	if (!Candidate)
	{
		return;
	}

	const APawn* Self = GetPawn();
	const bool bCurrentInSight = IsInSight(CurrentTarget);
	const float CurrentDistance = bCurrentInSight && Self
		? FVector::Dist(Self->GetActorLocation(), CurrentTarget->GetActorLocation())
		: DinoTargetRules::NotInSight;

	if (!DinoTargetRules::ShouldSwitchTarget(CurrentDistance, CandidateDistance,
		GetSecondsSinceTargetChange(), TargetSwitchCooldown, IsEngagedInAttack()))
	{
		return;
	}

	UE_LOG(LogDinoGame, Log, TEXT("%s switching target %s (%s) -> %s (%.1f m): %s."), *GetName(),
		*GetNameSafe(CurrentTarget),
		bCurrentInSight ? *FString::Printf(TEXT("%.1f m"), CurrentDistance / 100.0f) : TEXT("out of sight"),
		*Candidate->GetName(), CandidateDistance / 100.0f,
		bCurrentInSight ? TEXT("closer") : TEXT("current target out of sight"));

	AcquireTarget(Candidate, Candidate->GetActorLocation(), true);
}

void ADinoAIControllerBase::AcquireVisibleWhileNotHunting()
{
	const EDinoAwareness Awareness = GetAwareness();
	if (IsEngagedInAttack() || (Awareness != EDinoAwareness::Unaware && Awareness != EDinoAwareness::Searching))
	{
		return;
	}

	AActor* Nearest = nullptr;
	const UWorld* World = GetWorld();
	if (World && World->GetTimeSeconds() < ForcedInvestigationUntil)
	{
		// Just shot: only the shooter can pull it out of the investigation.
		AActor* Shooter = ForcedInvestigationSource.Get();
		Nearest = IsValidTarget(Shooter) && IsInSight(Shooter) ? Shooter : nullptr;
	}
	else
	{
		Nearest = FindNearestVisibleTarget();
	}

	if (Nearest)
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s spotted %s while %s."), *GetName(), *Nearest->GetName(), *DinoAwarenessName(Awareness));
		AcquireTarget(Nearest, Nearest->GetActorLocation(), true);
	}
}

bool ADinoAIControllerBase::CanReactToNoise(double Now, double Interval)
{
	if (Now - LastVoiceReactionTime < Interval)
	{
		return false;
	}
	LastVoiceReactionTime = Now;
	return true;
}

float ADinoAIControllerBase::GetSightRange(bool bAlreadySeen) const
{
	// Mirrors ApplySightConfig: the "lose sight" band is closed in a vision test.
	return bAlreadySeen && !bVisionTest ? FMath::Max(LoseSightRadius, SightRadius) : SightRadius;
}

bool ADinoAIControllerBase::Investigate(const FVector& Location, AActor* Source, const TCHAR* Reason, bool bForce)
{
	const APawn* Self = GetPawn();
	UWorld* World = GetWorld();
	if (!HasAuthority() || !Self || !World || bVisionTest || bAwarenessLocked || bStoodDown || IsCreatureDead())
	{
		return false;
	}

	// The search machinery is built around a target - who it is looking for, and when to give up.
	if (!IsValidTarget(Source))
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s ignored %s near %s: %s is not a valid target."), *GetName(), Reason,
			*Location.ToCompactString(), *GetNameSafe(Source));
		return false;
	}

	const EDinoAwareness Awareness = GetAwareness();

	if (bForce && IsEngagedInAttack())
	{
		// Shot off someone it was holding: leave them be for a while.
		if (ADinoCharacter* Victim = AttackComponent ? AttackComponent->GetHeldVictim() : nullptr)
		{
			FlaredOffVictim = Victim;
			FlaredOffVictimUntil = World->GetTimeSeconds() + DinoDowned::FlaredVictimIgnoreSeconds();
			UE_LOG(LogDinoGame, Log, TEXT("%s was shot off %s; leaving them alone for %.0f s."), *GetName(),
				*Victim->GetName(), DinoDowned::FlaredVictimIgnoreSeconds());
		}

		bHasPendingForcedInvestigation = true;
		PendingInvestigationLocation = Location;
		PendingInvestigationSource = Source;
		PendingInvestigationReason = Reason;
		UE_LOG(LogDinoGame, Log, TEXT("%s will investigate %s near %s (%s) once its attack ends."), *GetName(), Reason,
			*Location.ToCompactString(), *GetNameSafe(Source));
		return true;
	}

	if (!bForce && !DinoTargetRules::ShouldInvestigate(Awareness == EDinoAwareness::Hunting, IsEngagedInAttack()))
	{
		// Its target, out of sight, giving themselves away: where to look, not a new hunt.
		if (Awareness == EDinoAwareness::Hunting && Source == CurrentTarget && !bHasLiveContact)
		{
			LastKnownLocation = Location;
			UE_LOG(LogDinoGame, Log, TEXT("%s heard its target %s (%s) out of sight; last known now %s."),
				*GetName(), *GetNameSafe(Source), Reason, *Location.ToCompactString());
			return false;
		}

		if (World->GetTimeSeconds() - LastIgnoredLogTime >= 5.0)
		{
			LastIgnoredLogTime = World->GetTimeSeconds();
			UE_LOG(LogDinoGame, Log, TEXT("%s ignored %s near %s (%s): already %s (logged at most every 5 s)."), *GetName(), Reason,
				*Location.ToCompactString(), *GetNameSafe(Source), *DinoAwarenessName(Awareness));
		}
		return false;
	}

	// A noise from the bush it is checking, or walking to check, is where it is already looking:
	// it carries on. Redirected, a player talking in their bush cancelled the check that would
	// have found them.
	ADinoBush* BusyWith = BushToCheck.Get();
	const bool bFromThatBush = BusyWith
		&& (BusyWith->CoversFlat(Location) || (Source && BusyWith->Contains(Source->GetActorLocation())));
	if (DinoTargetRules::NoiseKeepsBushCheck(BusyWith && (bCheckingBush || bWalkingToBush), bForce, bFromThatBush))
	{
		if (CurrentTarget != Source)
		{
			LastTargetChangeTime = World->GetTimeSeconds();
		}
		CurrentTarget = Source;
		LastKnownLocation = Location;
		GetWorldTimerManager().SetTimer(MemoryTimer, this, &ADinoAIControllerBase::ForgetTarget, MemoryDuration, false);
		UE_LOG(LogDinoGame, Log, TEXT("%s keeps %s %s: %s (%s) came from it."), *GetName(),
			bCheckingBush ? TEXT("checking") : TEXT("going to check"), *BusyWith->GetName(), Reason, *GetNameSafe(Source));
		return true;
	}

	// A noise from a bush it already checked and found empty: someone may have crept in since.
	if (ADinoBush* NoiseBush = ADinoBush::FindCovering(World, Location))
	{
		if (DinoTargetRules::NoiseReopensBush(HasCheckedBush(NoiseBush), GetBushRevealedIn(Source) == NoiseBush))
		{
			CheckedBushes.RemoveAll([NoiseBush](const TWeakObjectPtr<ADinoBush>& Checked) { return Checked.Get() == NoiseBush; });
			UE_LOG(LogDinoGame, Log, TEXT("%s heard %s from %s, which it had checked: worth another look."), *GetName(),
				Reason, *NoiseBush->GetName());
		}
	}

	if (CurrentTarget != Source)
	{
		LastTargetChangeTime = GetWorld()->GetTimeSeconds();
	}
	CurrentTarget = Source;
	bHasLiveContact = false;
	LastKnownLocation = Location;

	// "Further along the line from me to the sound" - the same guess BeginSearching makes for a
	// target that vanished standing still. A sound has no heading of its own.
	LastKnownDirection = (Location - Self->GetActorLocation()).GetSafeNormal2D();

	NextSearchPoint = Location;
	NextPointSource = TEXT("investigate");
	bInvestigatePointPending = true;

	GetWorldTimerManager().ClearTimer(LostSightTimer);
	CancelBushCheck(TEXT("investigating something else"));
	ClearFocus(EAIFocusPriority::Gameplay);

	const bool bWasSearching = Awareness == EDinoAwareness::Searching;
	LegsThisSearch = 0;
	bHasPendingForcedInvestigation = false;
	if (bForce)
	{
		ForcedInvestigationUntil = World->GetTimeSeconds() + ForcedInvestigationCommitSeconds;
		ForcedInvestigationSource = Source;
	}
	SetAwareness(EDinoAwareness::Searching);

	// Already searching: the current leg is walking somewhere that no longer matters. Stopping it
	// ends the leg, and the loop starts the next one - to NextSearchPoint - straight away.
	if (bWasSearching)
	{
		StopMovement();
	}

	GetWorldTimerManager().SetTimer(MemoryTimer, this, &ADinoAIControllerBase::ForgetTarget, MemoryDuration, false);

	UE_LOG(LogDinoGame, Log, TEXT("%s investigating %s near %s (%s, %.1f m away)%s%s."), *GetName(), Reason,
		*Location.ToCompactString(), *GetNameSafe(Source), FVector::Dist(Self->GetActorLocation(), Location) / 100.0f,
		bWasSearching ? TEXT(", redirecting its search") : TEXT(""),
		bForce && Awareness == EDinoAwareness::Hunting ? TEXT(", breaking off its hunt") : TEXT(""));
	return true;
}

void ADinoAIControllerBase::CheckCloseSense()
{
	const ACharacter* Self = Cast<ACharacter>(GetPawn());
	const UWorld* World = GetWorld();
	if (!Self || !World || CloseSenseRadius <= 0.0f || IsEngagedInAttack()
		|| GetAwareness() == EDinoAwareness::Hunting
		|| World->GetTimeSeconds() - LastCloseSenseTime < CloseSenseInterval)
	{
		return;
	}

	const float SelfRadius = Self->GetCapsuleComponent() ? Self->GetCapsuleComponent()->GetScaledCapsuleRadius() : 0.0f;
	FVector EyeLocation;
	FRotator EyeRotation;
	Self->GetActorEyesViewPoint(EyeLocation, EyeRotation);

	for (TActorIterator<ADinoCharacter> It(World); It; ++It)
	{
		ADinoCharacter* Player = *It;
		if (!IsValidTarget(Player))
		{
			continue;
		}

		// A crouched player has to get closer before they are felt.
		const float Radius = DinoTargetRules::StealthRange(CloseSenseRadius, Player->bIsCrouched, DinoStealth::CrouchCloseSenseFactor());
		const float PlayerRadius = Player->GetCapsuleComponent() ? Player->GetCapsuleComponent()->GetScaledCapsuleRadius() : 0.0f;
		const float EdgeDistance = FVector::Dist2D(Self->GetActorLocation(), Player->GetActorLocation()) - SelfRadius - PlayerRadius;
		if (EdgeDistance > Radius)
		{
			continue;
		}

		FCollisionQueryParams Params(SCENE_QUERY_STAT(DinoCloseSense), false, Self);
		Params.AddIgnoredActor(Player);
		const bool bBlocked = World->LineTraceTestByChannel(EyeLocation, Player->GetActorLocation(), ECC_Visibility, Params);

		if (DinoTargetRules::IsWithinCloseSense(EdgeDistance, Radius, bBlocked))
		{
			LastCloseSenseTime = World->GetTimeSeconds();
			UE_LOG(LogDinoGame, Log, TEXT("%s sensed %s up close (%.1f m, within %.1f m%s)."), *GetName(), *Player->GetName(),
				EdgeDistance / 100.0f, Radius / 100.0f, Player->bIsCrouched ? TEXT(" - crouched") : TEXT(""));
			Investigate(Player->GetActorLocation(), Player, TEXT("a player up close"));
			return;
		}
	}
}

// --- Bushes ------------------------------------------------------------------------------------

void ADinoAIControllerBase::CheckHiddenPlayers()
{
	const ACharacter* Self = Cast<ACharacter>(GetPawn());
	UWorld* World = GetWorld();
	if (!Self || !World || IsEngagedInAttack())
	{
		return;
	}

	const UCapsuleComponent* SelfCapsule = Self->GetCapsuleComponent();
	const float SelfRadius = SelfCapsule ? SelfCapsule->GetScaledCapsuleRadius() : 0.0f;
	const float SelfHalfHeight = SelfCapsule ? SelfCapsule->GetScaledCapsuleHalfHeight() : 0.0f;
	const ADinoBush* MyBush = ADinoBush::FindContaining(World, Self->GetActorLocation());

	for (TActorIterator<ADinoCharacter> It(World); It; ++It)
	{
		ADinoCharacter* Player = *It;
		if (!IsValidTarget(Player))
		{
			continue;
		}

		ADinoBush* TheirBush = ADinoBush::FindContaining(World, Player->GetActorLocation());

		// Out of the bush it was found in: hidden again by the next one, or in the open where
		// sight sees to them.
		if (const TWeakObjectPtr<ADinoBush>* Revealed = RevealedIn.Find(Player))
		{
			if (Revealed->Get() != TheirBush)
			{
				UE_LOG(LogDinoGame, Log, TEXT("%s: %s left the bush it found them in (%s)."), *GetName(), *Player->GetName(),
					TheirBush ? TEXT("now in another one") : TEXT("now in the open"));
				RevealedIn.Remove(Player);
			}
		}

		// In the open, sight and the close sense are the whole story.
		if (!TheirBush || GetBushRevealedIn(Player) == TheirBush)
		{
			continue;
		}

		const UCapsuleComponent* Capsule = Player->GetCapsuleComponent();
		const float Radius = Capsule ? Capsule->GetScaledCapsuleRadius() : 0.0f;
		const float HalfHeight = Capsule ? Capsule->GetScaledCapsuleHalfHeight() : 0.0f;
		const float EdgeDistance = FVector::Dist2D(Self->GetActorLocation(), Player->GetActorLocation()) - SelfRadius - Radius;
		const bool bLevel = FMath::Abs(Self->GetActorLocation().Z - Player->GetActorLocation().Z) <= SelfHalfHeight + HalfHeight;
		const bool bTouching = bLevel && DinoTargetRules::IsTouching(EdgeDistance, DinoStealth::TouchDistance());
		const bool bSameBush = MyBush == TheirBush;

		if (DinoTargetRules::FindsHiddenPlayer(bTouching, bSameBush, false))
		{
			RevealPlayer(Player, TheirBush, bSameBush ? TEXT("walked into the bush they hide in") : TEXT("bumped into them"));
		}
	}
}

void ADinoAIControllerBase::RevealPlayer(ADinoCharacter* Player, ADinoBush* Bush, const TCHAR* How)
{
	if (!Player || !Bush)
	{
		return;
	}

	RevealedIn.Add(Player, Bush);

	const EDinoAwareness Awareness = GetAwareness();
	UE_LOG(LogDinoGame, Log, TEXT("%s found %s hiding in %s: %s (%s)."), *GetName(), *Player->GetName(), *Bush->GetName(), How,
		*DinoAwarenessName(Awareness));

	// Hunting, sight decides: the bush no longer hides them, so ReconsiderTarget weighs them like
	// anyone else in view. Otherwise go to them, and turn to look - sight is a narrow cone, and
	// it is what turns this into a hunt (AcquireVisibleWhileNotHunting).
	if (Awareness != EDinoAwareness::Hunting)
	{
		Investigate(Player->GetActorLocation(), Player, TEXT("a player found in a bush"));
		SetFocus(Player);
	}

	// Already found there; nothing left to check. After Investigate, which may start a new
	// search and clear the list.
	if (!HasCheckedBush(Bush))
	{
		CheckedBushes.Add(Bush);
	}
}

const ADinoBush* ADinoAIControllerBase::GetBushRevealedIn(const AActor* Player) const
{
	const TWeakObjectPtr<ADinoBush>* Revealed = Player ? RevealedIn.Find(Player) : nullptr;
	const ADinoBush* Bush = Revealed ? Revealed->Get() : nullptr;
	return Bush && Bush->Contains(Player->GetActorLocation()) ? Bush : nullptr;
}

void ADinoAIControllerBase::IgnoreBushFoundIn(FCollisionQueryParams& Params, const AActor* Player) const
{
	if (const ADinoBush* FoundIn = GetBushRevealedIn(Player))
	{
		Params.AddIgnoredActor(FoundIn);
	}
}

bool ADinoAIControllerBase::HasClearLineTo(const FVector& From, const AActor* Player) const
{
	const UWorld* World = GetWorld();
	if (!World || !Player)
	{
		return false;
	}

	FCollisionQueryParams Params(SCENE_QUERY_STAT(DinoClearLine), false, GetPawn());
	Params.AddIgnoredActor(Player);
	IgnoreBushFoundIn(Params, Player);
	return !World->LineTraceTestByChannel(From, Player->GetActorLocation(), ECC_Visibility, Params);
}

bool ADinoAIControllerBase::HasCheckedBush(const ADinoBush* Bush) const
{
	return CheckedBushes.ContainsByPredicate([Bush](const TWeakObjectPtr<ADinoBush>& Checked) { return Checked.Get() == Bush; });
}

void ADinoAIControllerBase::ResetBushChecks()
{
	if (bCheckingBush || bWalkingToBush)
	{
		CancelBushCheck(TEXT("a new search"));
	}
	CheckedBushes.Reset();
	bLastLegCheckedBush = false;
}

void ADinoAIControllerBase::ChooseBushToCheck(FVector& InOutDestination)
{
	const ACharacter* Self = Cast<ACharacter>(GetPawn());
	const UWorld* World = GetWorld();
	if (!Self || !World)
	{
		return;
	}

	ADinoBush* InDestination = ADinoBush::FindCovering(World, InOutDestination);
	if (InDestination && HasCheckedBush(InDestination))
	{
		InDestination = nullptr;
	}

	// The nearest unchecked bush within the search area, measured from where it is searching.
	ADinoBush* Nearest = nullptr;
	float NearestDistance = TNumericLimits<float>::Max();
	const FVector SearchCentre = IsUsableWorldLocation(LastKnownLocation) ? LastKnownLocation : Self->GetActorLocation();
	for (TActorIterator<ADinoBush> It(const_cast<UWorld*>(World)); It; ++It)
	{
		ADinoBush* Bush = *It;
		if (HasCheckedBush(Bush) || FVector::Dist2D(Bush->GetCentre(), SearchCentre) > CurrentSearchRadius())
		{
			continue;
		}
		const float Distance = FVector::Dist2D(Bush->GetCentre(), Self->GetActorLocation());
		if (Distance < NearestDistance)
		{
			NearestDistance = Distance;
			Nearest = Bush;
		}
	}

	if (!DinoTargetRules::ShouldCheckBushNext(InDestination != nullptr, bInvestigatePointPending, Nearest != nullptr, bLastLegCheckedBush))
	{
		bLastLegCheckedBush = false;
		return;
	}

	ADinoBush* Bush = InDestination ? InDestination : Nearest;
	const float SelfRadius = Self->GetCapsuleComponent() ? Self->GetCapsuleComponent()->GetScaledCapsuleRadius() : 0.0f;
	BushToCheck = Bush;
	bWalkingToBush = true;
	InOutDestination = Bush->GetCheckSpot(Self->GetActorLocation(), SelfRadius);
	NextPointSource = TEXT("bush");

	UE_LOG(LogDinoGame, Log, TEXT("%s will check %s (%.1f m across, %.1f m away): %s."), *GetName(), *Bush->GetName(),
		Bush->GetRadius() * 2.0f / 100.0f, FVector::Dist2D(Bush->GetCentre(), Self->GetActorLocation()) / 100.0f,
		InDestination ? TEXT("the spot it was going to search is in it") : TEXT("the nearest unchecked bush in the search area"));
}

bool ADinoAIControllerBase::BeginBushCheckIfArrived()
{
	if (!bWalkingToBush)
	{
		return false;
	}
	bWalkingToBush = false;

	const ACharacter* Self = Cast<ACharacter>(GetPawn());
	ADinoBush* Bush = BushToCheck.Get();
	UWorld* World = GetWorld();
	if (!Self || !Bush || !World)
	{
		BushToCheck.Reset();
		return false;
	}

	// Close enough to reach in: the check spot, give or take where the path ended.
	const float SelfRadius = Self->GetCapsuleComponent() ? Self->GetCapsuleComponent()->GetScaledCapsuleRadius() : 0.0f;
	const float Reach = Bush->GetRadius() + SelfRadius + 150.0f;
	const float Distance = FVector::Dist2D(Self->GetActorLocation(), Bush->GetCentre());
	if (Distance > Reach)
	{
		if (DinoTargetRules::CountsAsChecked(false, true))
		{
			CheckedBushes.Add(Bush);
		}
		UE_LOG(LogDinoGame, Log, TEXT("%s could not get to %s (stopped %.1f m from its middle, needs %.1f m); moving on."),
			*GetName(), *Bush->GetName(), Distance / 100.0f, Reach / 100.0f);
		BushToCheck.Reset();
		bLastLegCheckedBush = true;
		return false;
	}

	bCheckingBush = true;
	BushCheckEndTime = World->GetTimeSeconds() + DinoStealth::BushCheckSeconds();

	// No leg is running, so its watchdog has nothing to abandon.
	GetWorldTimerManager().ClearTimer(SearchLegTimer);
	StopMovement();
	SetFocalPoint(Bush->GetCentre());

	TArray<FString> Inside;
	for (TActorIterator<ADinoCharacter> It(World); It; ++It)
	{
		if (IsValidTarget(*It) && Bush->Contains(It->GetActorLocation()))
		{
			Inside.Add(It->GetName());
		}
	}
	UE_LOG(LogDinoGame, Log, TEXT("%s checking %s for %.1f s (inside now: %s)."), *GetName(), *Bush->GetName(),
		DinoStealth::BushCheckSeconds(), Inside.IsEmpty() ? TEXT("nobody") : *FString::Join(Inside, TEXT(", ")));

	if (const ADinoCreature* Creature = GetPawn<ADinoCreature>())
	{
		if (UDinoCreatureSoundComponent* Sounds = Creature->GetSounds())
		{
			Sounds->PlayEverywhere(EDinoCreatureSound::Sniff, *FString::Printf(TEXT("checking %s"), *Bush->GetName()));
		}
	}
	return true;
}

bool ADinoAIControllerBase::TickBushCheck()
{
	if (!bCheckingBush)
	{
		return false;
	}

	const UWorld* World = GetWorld();
	if (World && World->GetTimeSeconds() < BushCheckEndTime)
	{
		return true;
	}

	FinishBushCheck();
	return false;
}

void ADinoAIControllerBase::FinishBushCheck()
{
	bCheckingBush = false;
	bLastLegCheckedBush = true;
	ClearFocus(EAIFocusPriority::Gameplay);

	ADinoBush* Bush = BushToCheck.Get();
	BushToCheck.Reset();
	UWorld* World = GetWorld();
	if (!Bush || !World)
	{
		return;
	}

	// Counted only now, at the end. Counted at the start, a check cut short by a noise left the
	// bush "checked" with whoever was in it never found, and every later noise from it ignored.
	if (DinoTargetRules::CountsAsChecked(true, false) && !HasCheckedBush(Bush))
	{
		CheckedBushes.Add(Bush);
	}

	// Gathered first: revealing starts an investigation, which must not change who counts.
	TArray<ADinoCharacter*> Found;
	for (TActorIterator<ADinoCharacter> It(World); It; ++It)
	{
		if (IsValidTarget(*It) && Bush->Contains(It->GetActorLocation())
			&& DinoTargetRules::FindsHiddenPlayer(false, false, true))
		{
			Found.Add(*It);
		}
	}

	if (Found.IsEmpty())
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s checked %s: nobody inside."), *GetName(), *Bush->GetName());
		return;
	}
	for (ADinoCharacter* Player : Found)
	{
		RevealPlayer(Player, Bush, TEXT("checked the bush"));
	}
}

void ADinoAIControllerBase::CancelBushCheck(const TCHAR* Reason)
{
	if (!bCheckingBush && !bWalkingToBush)
	{
		return;
	}

	UE_LOG(LogDinoGame, Log, TEXT("%s stopped %s %s: %s."), *GetName(), bCheckingBush ? TEXT("checking") : TEXT("going to check"),
		*GetNameSafe(BushToCheck.Get()), Reason);

	if (bCheckingBush)
	{
		ClearFocus(EAIFocusPriority::Gameplay);
	}
	bCheckingBush = false;
	bWalkingToBush = false;
	BushToCheck.Reset();
}

AActor* ADinoAIControllerBase::FindNearestVisibleTarget(const AActor* Exclude, float* OutDistance) const
{
	const APawn* Self = GetPawn();
	if (!Perception || !Self)
	{
		return nullptr;
	}

	TArray<AActor*> InSight;
	Perception->GetCurrentlyPerceivedActors(UAISense_Sight::StaticClass(), InSight);

	AActor* Nearest = nullptr;
	float NearestDistance = TNumericLimits<float>::Max();
	for (AActor* Candidate : InSight)
	{
		if (Candidate == Exclude || !IsValidTarget(Candidate))
		{
			continue;
		}

		const float Distance = FVector::Dist(Self->GetActorLocation(), Candidate->GetActorLocation());
		if (Distance < NearestDistance)
		{
			NearestDistance = Distance;
			Nearest = Candidate;
		}
	}

	if (OutDistance)
	{
		*OutDistance = Nearest ? NearestDistance : 0.0f;
	}
	return Nearest;
}

bool ADinoAIControllerBase::IsInSight(const AActor* Actor) const
{
	if (!Perception || !Actor)
	{
		return false;
	}

	TArray<AActor*> InSight;
	Perception->GetCurrentlyPerceivedActors(UAISense_Sight::StaticClass(), InSight);
	return InSight.Contains(Actor);
}

double ADinoAIControllerBase::GetSecondsSinceTargetChange() const
{
	return GetWorld() ? GetWorld()->GetTimeSeconds() - LastTargetChangeTime : 0.0;
}

void ADinoAIControllerBase::HandleAttackBegan(ADinoCharacter* Victim)
{
	// Null for a stagger. For a real attack the victim becomes the target, whoever the
	// creature was chasing before - a devour can catch someone it had not even noticed.
	if (Victim)
	{
		if (CurrentTarget != Victim)
		{
			LastTargetChangeTime = GetWorld()->GetTimeSeconds();
		}
		CurrentTarget = Victim;
		LastKnownLocation = Victim->GetActorLocation();

		// Whatever was counting down toward giving up no longer applies: it has someone.
		GetWorldTimerManager().ClearTimer(MemoryTimer);
		GetWorldTimerManager().ClearTimer(LostSightTimer);

		if (bTrackTargetWithEyes)
		{
			SetFocus(Victim);
		}
	}

	SetAwareness(EDinoAwareness::Attacking);
}

void ADinoAIControllerBase::HandleAttackFinished(EDinoAttackOutcome Outcome)
{
	UE_LOG(LogDinoGame, Log, TEXT("%s attack over (%s), target %s, contact %s."), *GetName(),
		*UEnum::GetDisplayValueAsText(Outcome).ToString(), *GetNameSafe(CurrentTarget),
		bHasLiveContact ? TEXT("live") : TEXT("lost"));

	// A locked state stays where the debug command put it; the task will attack again. A vision
	// test cancels any attack on entry, and owns awareness from then on. Stood down, it is done.
	if (IsCreatureDead() || bAwarenessLocked || bVisionTest || bStoodDown)
	{
		return;
	}

	// Took its prey home: it keeps to the nest now, and lets the prey lie (IsValidTarget).
	if (Outcome == EDinoAttackOutcome::Delivered)
	{
		float Distance = 0.0f;
		StartGuarding(ADinoRaptorNest::FindNearest(GetWorld(), GetPawn() ? GetPawn()->GetActorLocation() : FVector::ZeroVector, Distance));
		DropCurrentTarget(TEXT("left it in its nest"));
		return;
	}

	// Shot mid-attack: carry the shot out now, ahead of going back to whoever it was attacking.
	if (bHasPendingForcedInvestigation)
	{
		bHasPendingForcedInvestigation = false;
		if (Investigate(PendingInvestigationLocation, PendingInvestigationSource.Get(), *PendingInvestigationReason, true))
		{
			return;
		}
	}

	if (CurrentTarget && !IsValidTarget(CurrentTarget))
	{
		DropCurrentTarget(Outcome == EDinoAttackOutcome::Killed ? TEXT("killed it") : TEXT("target no longer valid"));
		return;
	}

	if (!CurrentTarget)
	{
		DropCurrentTarget(TEXT("no target after attack"));
		return;
	}

	if (bHasLiveContact)
	{
		SetAwareness(EDinoAwareness::Hunting);
		if (bTrackTargetWithEyes)
		{
			SetFocus(CurrentTarget);
		}
		return;
	}

	// Sight was lost during the attack - the loss was recorded but deliberately not acted on.
	BeginSearching();
}

void ADinoAIControllerBase::DropCurrentTarget(const TCHAR* Reason)
{
	UE_LOG(LogDinoGame, Log, TEXT("%s dropping %s: %s."), *GetName(), *GetNameSafe(CurrentTarget), Reason);
	ForgetHunted();

	GetWorldTimerManager().ClearTimer(MemoryTimer);
	GetWorldTimerManager().ClearTimer(LostSightTimer);
	ClearFocus(EAIFocusPriority::Gameplay);

	CurrentTarget = nullptr;
	bHasLiveContact = false;

	// In co-op the next player is usually standing right there. Without this the creature
	// would go idle and stare at them until they happened to leave its sight and come back,
	// because perception only reports changes.
	if (TryAcquireVisibleTarget())
	{
		return;
	}

	SetAwareness(EDinoAwareness::Unaware);
	BP_OnTargetForgotten();
}

bool ADinoAIControllerBase::TryAcquireVisibleTarget()
{
	AActor* Nearest = FindNearestVisibleTarget();
	if (!Nearest)
	{
		return false;
	}

	AcquireTarget(Nearest, Nearest->GetActorLocation(), true);
	return true;
}

// --- Vision test -----------------------------------------------------------------------------

void ADinoAIControllerBase::ApplySightConfig()
{
	if (!SightConfig || !Perception)
	{
		return;
	}

	SightConfig->SightRadius = SightRadius;

	// The engine checks a target it can already see against LoseSightRadius rather than
	// SightRadius - a band where something stays seen once noticed, but would not be noticed
	// fresh. That is memory too, so a vision test closes the band.
	SightConfig->LoseSightRadius = bVisionTest ? SightRadius : FMath::Max(LoseSightRadius, SightRadius);

	SightConfig->PeripheralVisionAngleDegrees = PeripheralVisionAngle;
	SightConfig->PointOfViewBackwardOffset = PointOfViewBackwardOffset;
	SightConfig->NearClippingRadius = NearClippingRadius;
	SightConfig->AutoSuccessRangeFromLastSeenLocation = AutoSuccessRangeFromLastSeen;
	SightConfig->SetMaxAge(MemoryDuration);
	Perception->ConfigureSense(*SightConfig);
}

void ADinoAIControllerBase::StartGuarding(ADinoRaptorNest* Nest)
{
	if (!Nest)
	{
		return;
	}
	GuardedNest = Nest;
	if (Idle)
	{
		Idle->SetTerritory(Nest->GetDropPoint(), Nest->GetGuardRadius());
	}
	UE_LOG(LogDinoGame, Log, TEXT("%s guards its nest %s now (%s): keeps within %.0f m, hunts anyone it sees."), *GetName(),
		*Nest->GetName(), *Nest->DescribeState(), Nest->GetGuardRadius() / 100.0f);
}

void ADinoAIControllerBase::StopGuarding(const TCHAR* Why)
{
	if (!GuardedNest.IsValid() && !(Idle && Idle->HasTerritory()))
	{
		return;
	}
	UE_LOG(LogDinoGame, Log, TEXT("%s stops guarding %s: %s. Hunting anywhere again."), *GetName(), *GetNameSafe(GuardedNest.Get()), Why);
	GuardedNest.Reset();
	if (Idle)
	{
		Idle->ClearTerritory();
	}
}

void ADinoAIControllerBase::CheckGuardedNest()
{
	if (!GuardedNest.IsValid())
	{
		if (Idle && Idle->HasTerritory())
		{
			StopGuarding(TEXT("its nest is gone"));
		}
		return;
	}
	const APawn* Self = GetPawn();
	const ADinoRaptorNest* Nest = GuardedNest.Get();
	if (Self && DinoNestRules::ShouldStopGuarding(FVector::Dist2D(Self->GetActorLocation(), Nest->GetDropPoint()), Nest->GetSeeInRadius(), Nest->HasFood()))
	{
		StopGuarding(TEXT("it came back and found the nest empty"));
	}
}

void ADinoAIControllerBase::StandDown(const TCHAR* Why)
{
	if (!HasAuthority() || bStoodDown)
	{
		return;
	}

	// Set first, as the vision test does, so the attack cancelled below finishes into a controller
	// that already ignores the finish rather than one that starts a search on its way out.
	bStoodDown = true;
	bAwarenessLocked = false;
	const FString Was = CurrentTarget ? FString::Printf(TEXT(", was after %s"), *CurrentTarget->GetName()) : FString();

	if (AttackComponent)
	{
		AttackComponent->CancelAttack();	// releases a pinned or held victim
	}
	GetWorldTimerManager().ClearTimer(MemoryTimer);
	GetWorldTimerManager().ClearTimer(LostSightTimer);
	GetWorldTimerManager().ClearTimer(SearchLegTimer);
	ClearFocus(EAIFocusPriority::Gameplay);
	if (NavRecovery)
	{
		NavRecovery->Cancel(TEXT("it stood down"));
	}
	StopChase();
	if (Idle)
	{
		Idle->EndIdle();
	}
	StopMovement();
	CurrentTarget = nullptr;
	bHasLiveContact = false;
	if (StateTreeAI)
	{
		StateTreeAI->StopLogic(TEXT("Stood down"));
	}
	ApplyAwareness(EDinoAwareness::Unaware);

	UE_LOG(LogDinoGame, Log, TEXT("%s stands down: %s%s."), *GetName(), Why, *Was);
}

void ADinoAIControllerBase::SetVisionTest(bool bEnable)
{
	if (!HasAuthority() || bEnable == bVisionTest || IsCreatureDead())
	{
		return;
	}

	// Set first, so the attack cancelled below finishes into a controller that already ignores
	// the finish, rather than one that starts a search on its way out.
	bVisionTest = bEnable;
	bAwarenessLocked = false;

	// Whatever it was doing, from either direction, is dropped: entering, so nothing it knew
	// leaks into the test; leaving, so normal AI starts from what it can see now.
	if (AttackComponent)
	{
		AttackComponent->CancelAttack();
	}
	GetWorldTimerManager().ClearTimer(MemoryTimer);
	GetWorldTimerManager().ClearTimer(LostSightTimer);
	GetWorldTimerManager().ClearTimer(SearchLegTimer);
	ClearFocus(EAIFocusPriority::Gameplay);
	if (NavRecovery)
	{
		NavRecovery->Cancel(TEXT("a vision test began or ended"));
	}
	StopChase();
	if (Idle)
	{
		Idle->EndIdle();
	}
	StopMovement();
	CurrentTarget = nullptr;
	bHasLiveContact = false;

	ApplySightConfig();

	if (bEnable)
	{
		// Paused, not just ignored: a stopped tree runs no tasks, so nothing moves the creature.
		// With no focus and no movement, its eyes face exactly the way its body was placed.
		if (StateTreeAI)
		{
			StateTreeAI->StopLogic(TEXT("Vision test"));
		}
		RefreshVisionTest();
	}
	else
	{
		ApplyAwareness(EDinoAwareness::Unaware);
		if (StateTreeAI)
		{
			StateTreeAI->StartLogic();
		}

		// Perception only reports changes, so a player standing in plain view would otherwise go
		// unnoticed until they stepped out of sight and back in.
		TryAcquireVisibleTarget();
	}
}

void ADinoAIControllerBase::RefreshVisionTest()
{
	AActor* Nearest = FindNearestVisibleTarget();

	CurrentTarget = Nearest;
	bHasLiveContact = Nearest != nullptr;
	if (Nearest)
	{
		LastKnownLocation = Nearest->GetActorLocation();
	}

	// Straight to the state, past the attack and lock guards - nothing else gets a say in a test.
	ApplyAwareness(Nearest ? EDinoAwareness::Hunting : EDinoAwareness::Unaware);
}

FString ADinoAIControllerBase::ExplainSight(const AActor* Target) const
{
	const APawn* Self = GetPawn();
	const UWorld* World = GetWorld();
	if (!Self || !Target || !World)
	{
		return TEXT("?");
	}

	// The same geometry UAISense_Sight uses: eyes and view direction from the controller's
	// eyes viewpoint, the cone's apex pulled back behind the eyes, and the target's actor
	// location - its capsule centre - as the single point that has to be seen.
	FVector Eyes;
	FRotator ViewRotation;
	GetActorEyesViewPoint(Eyes, ViewRotation);
	const FVector Forward = ViewRotation.Vector();
	const FVector TargetLocation = Target->GetActorLocation();

	const FVector Apex = Eyes - Forward * PointOfViewBackwardOffset;
	const FVector FromApex = TargetLocation - Apex;
	const float Range = SightRadius + PointOfViewBackwardOffset;

	if (FromApex.SizeSquared() > FMath::Square(Range))
	{
		return FString::Printf(TEXT("too far (%.0fm, sees %.0fm)"),
			FVector::Dist(Eyes, TargetLocation) / 100.0f, SightRadius / 100.0f);
	}

	// ADinoCharacter::CanBeSeenFrom's crouch rule, measured from the eyes as it is.
	if (const ADinoCharacter* Player = Cast<ADinoCharacter>(Target); Player && Player->bIsCrouched)
	{
		const float CrouchedRange = DinoTargetRules::StealthRange(GetSightRange(false), true, DinoStealth::CrouchSightFactor());
		if (FVector::Dist(Eyes, TargetLocation) > CrouchedRange)
		{
			return FString::Printf(TEXT("too far while you crouch (%.0fm, sees crouched players %.0fm)"),
				FVector::Dist(Eyes, TargetLocation) / 100.0f, CrouchedRange / 100.0f);
		}
	}

	if (FromApex.SizeSquared() < FMath::Square(NearClippingRadius))
	{
		return TEXT("inside near clip (behind its eyes)");
	}

	const float Angle = FMath::RadiansToDegrees(FMath::Acos(FVector::DotProduct(FromApex.GetSafeNormal(), Forward)));
	if (Angle > PeripheralVisionAngle)
	{
		return FString::Printf(TEXT("outside view cone (%.0f deg, sees %.0f)"), Angle, PeripheralVisionAngle);
	}

	FCollisionQueryParams Params(SCENE_QUERY_STAT(DinoVisionTest), true, Self);
	IgnoreBushFoundIn(Params, Target);
	FHitResult Hit;
	if (World->LineTraceSingleByChannel(Hit, Eyes, TargetLocation, ECC_Visibility, Params)
		&& Hit.GetActor() != Target && !(Hit.GetActor() && Hit.GetActor()->IsOwnedBy(Target)))
	{
		return FString::Printf(TEXT("blocked by %s"), *GetNameSafe(Hit.GetActor()));
	}

	return FString::Printf(TEXT("clear line (%.0fm, %.0f deg)"), FVector::Dist(Eyes, TargetLocation) / 100.0f, Angle);
}

void ADinoAIControllerBase::DrawVisionTest(const UWorld* World, float Lifetime) const
{
	const APawn* Self = GetPawn();
	if (!bVisionTest || !World || !Self)
	{
		return;
	}

	FVector Eyes;
	FRotator ViewRotation;
	GetActorEyesViewPoint(Eyes, ViewRotation);
	const FVector Forward = ViewRotation.Vector();
	const FVector Apex = Eyes - Forward * PointOfViewBackwardOffset;
	const float Range = SightRadius + PointOfViewBackwardOffset;
	const float HalfAngle = FMath::DegreesToRadians(PeripheralVisionAngle);
	const FColor FanColour(255, 220, 60);

	// The fan at eye height: its edges and the arc where range runs out. The real cone is
	// three-dimensional - the same angle applies up and down - but a flat fan is what can be
	// read from a player's eye level.
	const FVector FlatForward = Forward.GetSafeNormal2D().IsNearlyZero() ? Self->GetActorForwardVector() : Forward.GetSafeNormal2D();
	const FVector LeftEdge = FlatForward.RotateAngleAxis(-PeripheralVisionAngle, FVector::UpVector);
	const FVector RightEdge = FlatForward.RotateAngleAxis(PeripheralVisionAngle, FVector::UpVector);
	DrawDebugLine(World, Apex, Apex + LeftEdge * Range, FanColour, false, Lifetime, 0, 2.0f);
	DrawDebugLine(World, Apex, Apex + RightEdge * Range, FanColour, false, Lifetime, 0, 2.0f);
	DrawDebugCircleArc(World, Apex, Range, FlatForward, HalfAngle, 32, FanColour, false, Lifetime, 0, 2.0f);
	if (NearClippingRadius > 0.0f)
	{
		DrawDebugCircleArc(World, Apex, NearClippingRadius, FlatForward, HalfAngle, 12, FanColour, false, Lifetime, 0, 1.0f);
	}

	TArray<AActor*> InSight;
	if (Perception)
	{
		Perception->GetCurrentlyPerceivedActors(UAISense_Sight::StaticClass(), InSight);
	}

	for (TActorIterator<ADinoCharacter> It(World); It; ++It)
	{
		const ADinoCharacter* Player = *It;
		if (!IsValidTarget(Player))
		{
			continue;
		}

		// The verdict is perception's; the reason is worked out here alongside it. If they ever
		// disagree for more than a moment, that disagreement is the bug.
		const bool bSeen = InSight.Contains(Player);
		const FColor Colour = bSeen ? FColor(60, 230, 90) : FColor(230, 60, 60);
		const FVector Target = Player->GetActorLocation();

		DrawDebugLine(World, Eyes, Target, Colour, false, Lifetime, 0, bSeen ? 3.0f : 1.5f);
		DrawDebugSphere(World, Target, 20.0f, 8, Colour, false, Lifetime, 0, 2.0f);
		DrawDebugString(World, (Eyes + Target) * 0.5f,
			FString::Printf(TEXT("%s: %s"), bSeen ? TEXT("SEES") : TEXT("can't see"), *ExplainSight(Player)),
			nullptr, Colour, Lifetime, true);
	}
}

// --- Chasing ----------------------------------------------------------------------------------

void ADinoAIControllerBase::MaintainChase(const FAIMoveRequest& Request, bool bForceNewMove)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	const bool bGoalChanged = Request.GetGoalActor() != ChaseGoal.Get();
	const bool bMoveEnded = GetMoveStatus() == EPathFollowingStatus::Idle;

	bChasing = true;

	// Off its navmesh there is no path to find. It holds the chase while it gets back on, and the
	// first call after that finds the last move over and issues a new one.
	if (IsRecoveringNavmesh())
	{
		ChaseStall.Reset();
		return;
	}

	// Hunting and not moving, whatever the reason: a path it cannot physically walk looks the same in
	// the log as a chase going well, because nothing about the chase's situation changes.
	if (GetPawn() && ChaseStall.Update(GetPawn()->GetActorLocation(), Now, StalledChaseMoveDistance, StalledChaseSeconds))
	{
		ReportStalledChase();
	}

	if (!bForceNewMove && !bGoalChanged)
	{
		if (!bMoveEnded || Now - LastChaseMoveTime < ChaseRestartInterval)
		{
			return;
		}

		// A move ended on its own and the creature is still hunting - exactly the case that
		// used to stall. Counted, because a rising number is the proof this is being hit.
		++ChaseRestarts;
	}

	FPathFollowingRequestResult Result = MoveTo(Request);

	ChaseGoal = Request.GetGoalActor();
	LastChaseMoveTime = Now;
	++ChaseMovesIssued;

	// Backstop: should the engine still find no path to the target itself, walk to the closest
	// point that can be reached by our own query. Standing still is never the answer.
	bool bToClosestPoint = false;
	FVector ClosestPoint = FVector::ZeroVector;
	if (Result.Code == EPathFollowingRequestResult::Failed && Request.GetGoalActor()
		&& ResolveReachablePoint(Request.GetGoalActor()->GetActorLocation(), ClosestPoint))
	{
		Result.Code = MoveToLocation(ClosestPoint, Request.GetAcceptanceRadius(), /*bStopOnOverlap*/ true,
			/*bUsePathfinding*/ true, /*bProjectDestinationToNavigation*/ false, /*bCanStrafe*/ Request.CanStrafe());
		bToClosestPoint = Result.Code != EPathFollowingRequestResult::Failed;
	}

	switch (Result.Code)
	{
	case EPathFollowingRequestResult::Failed:            LastChaseRequest = TEXT("no path"); break;
	case EPathFollowingRequestResult::AlreadyAtGoal:     LastChaseRequest = TEXT("already there"); break;
	case EPathFollowingRequestResult::RequestSuccessful: LastChaseRequest = TEXT("moving"); break;
	default:                                              LastChaseRequest = TEXT("?"); break;
	}

	// Partial means the target is somewhere this creature cannot actually reach, so it is
	// heading for the nearest point it can. Surfaced because it looks identical to a creature
	// that is simply bad at pathing.
	const UPathFollowingComponent* PathFollowing = GetPathFollowingComponent();
	const FNavPathSharedPtr Path = PathFollowing ? PathFollowing->GetPath() : nullptr;
	bChasePathPartial = bToClosestPoint || (Result.Code == EPathFollowingRequestResult::RequestSuccessful
		&& Path.IsValid() && Path->IsPartial());

	const AActor* Goal = Request.GetGoalActor();
	const FVector PathEnd = bToClosestPoint ? ClosestPoint
		: (Path.IsValid() && !Path->GetPathPoints().IsEmpty() ? Path->GetPathPoints().Last().Location : FVector::ZeroVector);
	LastChasePathEnd = bChasePathPartial ? PathEnd : FVector::ZeroVector;
	const bool bAtPathEnd = bChasePathPartial && FVector::Dist2D(GetNavAgentLocation(), PathEnd) <= AtPathEndDistance;

	// Logged when the chase's situation changes, not every re-issue: the overlay alone showed
	// "no path" while a raptor stood ten metres away, and nothing in the log said so.
	const FString Situation = Result.Code == EPathFollowingRequestResult::Failed ? TEXT("NO PATH, not even partial - the creature is off its navmesh")
		: bAtPathEnd ? TEXT("target out of reach; already at the closest reachable point")
		: bChasePathPartial ? TEXT("target out of reach; heading for the closest reachable point")
		: TEXT("target reachable");
	if (Situation != LastChaseSituation || bGoalChanged)
	{
		const float Short = Goal && !PathEnd.IsZero() ? FVector::Dist2D(PathEnd, Goal->GetActorLocation()) / 100.0f : 0.0f;
		UE_LOG(LogDinoGame, Log, TEXT("%s chase of %s: %s%s. It is %s."), *GetName(), *GetNameSafe(Goal), *Situation,
			bChasePathPartial ? *FString::Printf(TEXT(" (stops %.1f m short, at %s)"), Short, *PathEnd.ToCompactString()) : TEXT(""),
			NavRecovery ? *NavRecovery->DescribeFooting() : TEXT("?"));
		LastChaseSituation = Situation;
	}
}

void ADinoAIControllerBase::ReportStalledChase()
{
	const AActor* Goal = ChaseGoal.Get();
	const APawn* Self = GetPawn();
	if (!Goal || !Self)
	{
		return;
	}

	UE_LOG(LogDinoGame, Log, TEXT("%s has not moved for %.0f s while hunting %s, %.1f m away at %s (%+.1f m). It is %s. %s%s."),
		*GetName(), StalledChaseSeconds, *Goal->GetName(), FVector::Dist2D(Self->GetActorLocation(), Goal->GetActorLocation()) / 100.0f,
		*Goal->GetActorLocation().ToCompactString(), (Goal->GetActorLocation().Z - Self->GetActorLocation().Z) / 100.0f,
		NavRecovery ? *NavRecovery->DescribeFooting() : TEXT("?"), *DescribeChase(),
		LastChasePathEnd.IsZero() ? TEXT("") : *FString::Printf(TEXT("; its path ends %.1f m from it, at %s"),
			FVector::Dist2D(GetNavAgentLocation(), LastChasePathEnd) / 100.0f, *LastChasePathEnd.ToCompactString()));
}

void ADinoAIControllerBase::StopChase()
{
	if (!bChasing)
	{
		return;
	}

	bChasing = false;
	ChaseGoal.Reset();
	ChaseStall.Reset();
	StopMovement();
}

FString ADinoAIControllerBase::DescribeChase() const
{
	return FString::Printf(TEXT("chase: %d moves (%d restarts)  %s%s  last end: %s"),
		ChaseMovesIssued, ChaseRestarts, *LastChaseRequest,
		bChasePathPartial ? TEXT(" PARTIAL") : TEXT(""),
		*LastMoveEnd);
}

void ADinoAIControllerBase::OnMoveCompleted(FAIRequestID RequestID, const FPathFollowingResult& Result)
{
	Super::OnMoveCompleted(RequestID, Result);

	LastMoveEnd = Result.ToString();
}

bool ADinoAIControllerBase::TryStartForcedAttack()
{
	return AttackComponent && AttackComponent->TryStartAttack(true);
}

void ADinoAIControllerBase::CancelAttackFromStateTree()
{
	if (AttackComponent)
	{
		AttackComponent->CancelAttack();
	}
}

void ADinoAIControllerBase::HandleCreatureDied()
{
	GetWorldTimerManager().ClearTimer(CombatTimer);
	GetWorldTimerManager().ClearTimer(MemoryTimer);
	GetWorldTimerManager().ClearTimer(LostSightTimer);
	GetWorldTimerManager().ClearTimer(SearchLegTimer);

	if (NavRecovery)
	{
		NavRecovery->Cancel(TEXT("it died"));
	}

	// Before stopping movement, so the walking speed it restores is not left at a stroll.
	if (Idle)
	{
		Idle->EndIdle();
	}

	StopMovement();
	ClearFocus(EAIFocusPriority::Gameplay);

	CurrentTarget = nullptr;
	bHasLiveContact = false;

	if (StateTreeAI)
	{
		StateTreeAI->StopLogic(TEXT("Creature died"));
	}

	// Past the lock and the engaged guard: nothing a dead creature was doing should survive.
	ApplyAwareness(EDinoAwareness::Unaware);
}

// --- Searching -------------------------------------------------------------------------------

FVector ADinoAIControllerBase::GetPredictedTargetLocation() const
{
	// With no heading this collapses to the last known location, which is the right answer:
	// a target that was standing still gives no directional clue at all.
	return LastKnownLocation + LastKnownDirection * HeadingPredictionDistance;
}

void ADinoAIControllerBase::RequestNextSearchPoint()
{
	if (!HasAuthority())
	{
		return;
	}

	// Called at the start of each leg, so this doubles as the leg's watchdog.
	GetWorldTimerManager().SetTimer(
		SearchLegTimer, this, &ADinoAIControllerBase::AbandonSearchLeg, SearchLegTimeout, false);

	// Pick synchronously first, every time. EQS is asynchronous and may never return - an
	// unassigned query, a query that fails, or one whose callback is simply late - and the
	// previous design left NextSearchPoint unchanged in all of those cases. The creature
	// then re-targeted the spot it was already standing on, completed the move instantly, and
	// span. Progress must not depend on a callback arriving.
	FVector Immediate;
	if (PickFallbackSearchPoint(Immediate))
	{
		NextSearchPoint = Immediate;
		NextPointSource = TEXT("fallback");
	}

	if (!SearchQuery)
	{
		// Distinct from a query that ran and returned nothing. Without separating these, an
		// unassigned asset and a broken query look identical in the readout.
		LastQueryOutcome = TEXT("no query assigned");
		return;
	}

	// The querier must be the pawn, not this controller.
	//
	// A controller is spawned at its pawn's location and then never moves: AController sets
	// bAttachToPawn = false, so its transform is frozen at the spawn point for the whole game.
	// Any test using the built-in Querier context therefore measured from where the creature
	// first appeared rather than where it is - which made the Trace test's line of sight a
	// permanent no-op and silently biased every search back toward the spawn area.
	//
	// The engine converts controller owners to pawns for exactly this reason, but only on the
	// Blueprint RunEQSQuery path; FEnvQueryRequest takes the owner verbatim. It warns through
	// the Visual Logger only, so nothing appears in the log.
	APawn* Querier = GetPawn();
	if (!Querier)
	{
		LastQueryOutcome = TEXT("no pawn to query from");
		return;
	}

	FEnvQueryRequest Request(SearchQuery, Querier);

	// RandomBest25Pct rather than SingleResult on purpose: the single best point is
	// deterministic, so a player who learns one hiding spot beats the creature forever.
	const int32 RequestId = Request.Execute(
		EEnvQueryRunMode::RandomBest25Pct, this, &ADinoAIControllerBase::OnSearchQueryFinished);

	if (RequestId == INDEX_NONE)
	{
		// The manager refused to start it - usually a query with no generator, or one whose
		// schema does not match how it is being run.
		LastQueryOutcome = TEXT("Execute() refused the query");
		return;
	}

	// Overwritten by OnSearchQueryFinished. If the readout stays on this line, the query
	// started but its callback never came back.
	LastQueryOutcome = FString::Printf(TEXT("running #%d..."), RequestId);
}

void ADinoAIControllerBase::OnSearchQueryFinished(TSharedPtr<FEnvQueryResult> Result)
{
	if (Result.IsValid() && Result->IsSuccessful() && Result->Items.Num() > 0)
	{
		const FVector Point = Result->GetItemAsLocation(0);
		if (IsUsableWorldLocation(Point))
		{
			// Count survivors rather than reporting Items.Num().
			//
			// Items.Num() is not the number of points that passed the filters. For the
			// RandomBest modes the engine picks one item and then, when USE_EQS_DEBUGGER is
			// set, deliberately leaves every other item in the array so the debugger can
			// still draw them - failed ones included. That macro is on for everything except
			// Shipping and Test, so the raw count reads as the generator total in the editor
			// and in Development packages alike, and collapses to 1 only in a Shipping build.
			// It is never the answer to "how many points passed the filters".
			//
			// Discarded items keep their slot with bIsDiscarded set, so IsValid() is the
			// real test. Reported as kept/total because a filter that removes nothing and a
			// filter that removes everything are both bugs, and one number cannot tell them apart.
			int32 KeptItems = 0;
			for (const FEnvQueryItem& Item : Result->Items)
			{
				if (Item.IsValid())
				{
					++KeptItems;
				}
			}

			LastQueryOutcome = FString::Printf(TEXT("ok (%d/%d kept)"), KeptItems, Result->Items.Num());
			if (bInvestigatePointPending)
			{
				// Asked before the noise; the investigated spot comes first.
				LastQueryOutcome += TEXT(", ignored for a pending investigation");
				return;
			}
			NextSearchPoint = Point;
			NextPointSource = TEXT("eqs");
			return;
		}

		LastQueryOutcome = TEXT("bad location");
	}
	else if (!Result.IsValid())
	{
		LastQueryOutcome = TEXT("no result");
	}
	else if (!Result->IsSuccessful())
	{
		// Split out, because "failed" covers four unrelated situations and only the first is
		// something to tune.
		//
		// Failed is the one that matters: FinalizeQuery marks the query Failed and empties
		// Items when NumValidItems reaches zero, so "every candidate was filtered out"
		// arrives here rather than as a successful result holding no items. Usually the Trace
		// or Pathfinding test being too strict. (World teardown also marks queries Failed, but
		// nobody is reading a debug readout at that point.)
		//
		// Aborted and OwnerLost are lifecycle, not tuning: the querier was torn down or the
		// pawn died while the query was still in flight. Treating those as a filtering problem
		// would send the next tuning pass chasing nothing.
		switch (Result->GetRawStatus())
		{
		case EEnvQueryStatus::Failed:
			LastQueryOutcome = TEXT("no candidate survived the filters");
			break;
		case EEnvQueryStatus::Aborted:
			LastQueryOutcome = TEXT("aborted");
			break;
		case EEnvQueryStatus::OwnerLost:
			LastQueryOutcome = TEXT("owner lost");
			break;
		default:
			LastQueryOutcome = FString::Printf(TEXT("failed, status %d"),
				static_cast<int32>(Result->GetRawStatus()));
			break;
		}
	}
	else
	{
		// Not reachable in practice - a query with no surviving items is marked Failed above
		// rather than succeeding with an empty list. Kept so the chain stays total.
		LastQueryOutcome = TEXT("0 items");
	}

	// A query that returns nothing is normal, not an error: every candidate may have been
	// filtered out. Wander instead of freezing - unless an investigated spot is waiting.
	FVector Fallback;
	if (!bInvestigatePointPending && PickFallbackSearchPoint(Fallback))
	{
		NextSearchPoint = Fallback;
	}
}

ANavigationData* ADinoAIControllerBase::GetCreatureNavData() const
{
	const UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	if (!Nav || !GetPawn())
	{
		return nullptr;
	}

	// The same choice path following makes: the agent properties come from the pawn's movement
	// component, which sizes them from the capsule.
	return Nav->GetNavDataForProps(GetNavAgentPropertiesRef(), GetNavAgentLocation());
}

bool ADinoAIControllerBase::ResolveReachablePoint(const FVector& Wanted, FVector& OutPoint) const
{
	UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	const ANavigationData* NavData = GetCreatureNavData();
	const APawn* Self = GetPawn();
	if (!Nav || !NavData || !Self || !IsUsableWorldLocation(Wanted))
	{
		return false;
	}

	// Partial paths allowed and the end allowed off the navmesh: the path then runs to the
	// reachable point nearest the wanted one, which is where the creature should stop.
	FPathFindingQuery Query(this, *NavData, Self->GetNavAgentLocation(), Wanted,
		UNavigationQueryFilter::GetQueryFilter(*NavData, this, nullptr));
	Query.SetAllowPartialPaths(true);
	Query.SetRequireNavigableEndLocation(false);

	const FPathFindingResult Result = Nav->FindPathSync(Query);
	if (!Result.IsSuccessful() || !Result.Path.IsValid() || Result.Path->GetPathPoints().IsEmpty())
	{
		return false;
	}

	OutPoint = Result.Path->GetPathPoints().Last().Location;
	return true;
}

bool ADinoAIControllerBase::PickFallbackSearchPoint(FVector& OutPoint) const
{
	const UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	if (!Nav)
	{
		return false;
	}

	FNavLocation Found;
	const APawn* Self = GetPawn();
	if (!Self)
	{
		return false;
	}

	// Centred on reachable ground: the random pick needs an origin on this creature's navmesh,
	// and the last known location is often exactly where the creature cannot go - which made
	// every pick fail and left the search re-trying one unreachable spot.
	FVector Origin = Self->GetActorLocation();
	if (IsUsableWorldLocation(LastKnownLocation))
	{
		FVector Reachable;
		Origin = ResolveReachablePoint(LastKnownLocation, Reachable) ? Reachable : Self->GetActorLocation();
	}

	// A few attempts, because a point too close to where we already are produces a zero-length
	// leg that completes instantly - which is exactly the spin this is here to stop.
	const float MinLegDistance = 400.0f;
	for (int32 Attempt = 0; Attempt < 8; ++Attempt)
	{
		if (Nav->GetRandomReachablePointInRadius(Origin, CurrentSearchRadius(), Found, GetCreatureNavData()))
		{
			if (FVector::Dist2D(Found.Location, Self->GetActorLocation()) >= MinLegDistance)
			{
				OutPoint = Found.Location;
				return true;
			}
		}
	}

	return false;
}

void ADinoAIControllerBase::AbandonSearchLeg()
{
	// The move under way is the walk back onto its navmesh, not a search leg.
	if (GetAwareness() != EDinoAwareness::Searching || IsRecoveringNavmesh())
	{
		return;
	}

	// Stopping the move makes the Search Step task finish, which completes the state and fires
	// the loop transition - so the next leg starts through the normal path rather than through
	// a special case.
	UE_LOG(LogDinoGame, Log, TEXT("%s abandoned a search leg after %.1fs, picking another."),
		*GetName(), SearchLegTimeout);

	StopMovement();
}

// --- Diagnostics -----------------------------------------------------------------------------

void ADinoAIControllerBase::NotifySearchLegStarted()
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	const double SinceLast = Now - LastLegStartTime;

	// A search leg should take seconds. Legs arriving in milliseconds mean the destination is
	// already reached on arrival and the state is looping on itself - which is invisible in
	// game, since the creature simply stands still. Say so loudly rather than let it hide.
	if (LastLegStartTime > 0.0 && SinceLast < 0.05)
	{
		++ConsecutiveFastLegs;

		// A safety net, should a destination ever still fail every move: first look somewhere
		// around itself instead, and if even that keeps failing, end the search. Spinning
		// in place for its whole memory - 13,000 instant legs in one playtest - helps nobody.
		if (ConsecutiveFastLegs == 3)
		{
			const FVector Stuck = ActiveSearchDestination;
			const FVector Saved = LastKnownLocation;
			LastKnownLocation = GetPawn() ? GetPawn()->GetActorLocation() : LastKnownLocation;
			FVector Elsewhere;
			const bool bFound = PickFallbackSearchPoint(Elsewhere);
			LastKnownLocation = Saved;
			if (bFound)
			{
				NextSearchPoint = Elsewhere;
				NextPointSource = TEXT("unstick");
			}
			UE_LOG(LogDinoGame, Warning, TEXT("%s: 3 search legs to %s failed instantly (last move: %s); %s."),
				*GetName(), *Stuck.ToCompactString(), *LastMoveEnd,
				bFound ? *FString::Printf(TEXT("trying %s around itself instead"), *Elsewhere.ToCompactString())
					: TEXT("found nowhere else to try"));
		}
		else if (ConsecutiveFastLegs == 10)
		{
			UE_LOG(LogDinoGame, Error, TEXT("%s: search legs are still failing instantly (%d in a row, last move: %s); ending the search."),
				*GetName(), ConsecutiveFastLegs, *LastMoveEnd);

			// Not from inside the search step's own start, which is where this is called.
			GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this]()
			{
				bHasLiveContact = false;
				ForgetTarget();
			}));
		}
	}
	else
	{
		ConsecutiveFastLegs = 0;
	}

	++SearchLegCount;
	++LegsThisSearch;
	LastLegStartTime = Now;
}

void ADinoAIControllerBase::NotifySearchTick()
{
	++SearchTickCount;
}

FString ADinoAIControllerBase::DescribeSearchDiagnostics() const
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	const double InLeg = LastLegStartTime > 0.0 ? Now - LastLegStartTime : 0.0;

	if (ConsecutiveFastLegs >= 20)
	{
		return FString::Printf(TEXT("leg %d  SPINNING (%d instant legs)  ticks=%d"),
			SearchLegCount, ConsecutiveFastLegs, SearchTickCount);
	}

	return FString::Printf(TEXT("leg %d (%d this search, r=%.0f)  t=%.1fs  ticks=%d\nq: %s\nsrc=%s  eqs=%d fallback=%d"),
		SearchLegCount, LegsThisSearch, CurrentSearchRadius(), InLeg, SearchTickCount, *LastQueryOutcome,
		*ActivePointSource, LegsFromQuery, LegsFromFallback);
}

void ADinoAIControllerBase::RunSetupCheck(TArray<FString>& OutLines) const
{
	auto Report = [&OutLines](bool bPass, const FString& Label, const FString& Detail)
	{
		OutLines.Add(FString::Printf(TEXT("%s %s%s"),
			bPass ? TEXT("[PASS]") : TEXT("[FAIL]"),
			*Label,
			Detail.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" - %s"), *Detail)));
	};

	const APawn* MyPawn = GetPawn();
	Report(MyPawn != nullptr, TEXT("possessing a pawn"),
		MyPawn ? MyPawn->GetName() : FString(TEXT("Auto Possess AI not set?")));

	const ADinoCreature* Creature = Cast<ADinoCreature>(MyPawn);
	Report(Creature != nullptr, TEXT("pawn is a DinoCreature"), TEXT(""));

	// A tree that is not Running means every state is inert, whatever the states contain.
	const EStateTreeRunStatus TreeStatus = StateTreeAI ? StateTreeAI->GetStateTreeRunStatus() : EStateTreeRunStatus::Unset;
	Report(TreeStatus == EStateTreeRunStatus::Running, TEXT("StateTree running"),
		!StateTreeAI
			? FString(TEXT("no component"))
			: TreeStatus == EStateTreeRunStatus::Running
				? FString(TEXT("Running"))
				: FString::Printf(TEXT("%s - no tree assigned, or its schema AI Controller Class does not match this controller"),
					*UEnum::GetDisplayValueAsText(TreeStatus).ToString()));

	Report(SearchQuery != nullptr, TEXT("search EQS query assigned"),
		SearchQuery ? SearchQuery->GetName() : FString(TEXT("using random-wander fallback")));

	// Printed rather than validated: the matching value lives in a binary EQS asset that
	// nothing here can read, so the most this can do is state the number the asset should
	// carry. Reported as a pass whenever an eye height is configured at all.
	if (Creature)
	{
		const float ContextOffset = Creature->GetEQSContextHeightOffset();
		Report(Creature->EyeHeightAboveFeet > 0.0f, TEXT("eye height configured"),
			FString::Printf(TEXT("eyes %.0f above feet; set the Trace test Context Height Offset to %.0f"),
				Creature->GetEyeHeightAboveFeet(), ContextOffset));
	}

	const UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	Report(Nav != nullptr, TEXT("navigation system present"), TEXT(""));

	// Standing on navmesh is the difference between "cannot path" and "will not path".
	if (Nav && MyPawn)
	{
		const ANavigationData* NavData = GetCreatureNavData();

		FNavLocation Projected;
		const bool bOnNav = NavData && Nav->ProjectPointToNavigation(MyPawn->GetActorLocation(), Projected, FVector(300.0f), NavData);
		Report(bOnNav, TEXT("creature is on navmesh"),
			bOnNav ? TEXT("") : TEXT("no NavMeshBoundsVolume here, its navmesh is not built yet, or agent size excludes it"));

		// Which navmesh it was matched to, and whether it actually fits that agent. A capsule
		// wider than its agent is routed through gaps it cannot pass, and scrapes walls and
		// corners; one much narrower is kept out of gaps it could use.
		const FNavAgentProperties& Props = GetNavAgentPropertiesRef();
		const UCapsuleComponent* Capsule = MyPawn->FindComponentByClass<UCapsuleComponent>();
		const float CapsuleRadius = Capsule ? Capsule->GetScaledCapsuleRadius() : Props.AgentRadius;
		const float CapsuleHeight = Capsule ? Capsule->GetScaledCapsuleHalfHeight() * 2.0f : Props.AgentHeight;

		if (NavData)
		{
			const FNavDataConfig& Agent = NavData->GetConfig();
			const bool bFits = CapsuleRadius <= Agent.AgentRadius + 1.0f && CapsuleHeight <= Agent.AgentHeight + 1.0f;
			Report(bFits, TEXT("navmesh agent fits the capsule"),
				FString::Printf(TEXT("using %s (agent r%.0f h%.0f), capsule r%.0f h%.0f%s"),
					*Agent.Name.ToString(), Agent.AgentRadius, Agent.AgentHeight, CapsuleRadius, CapsuleHeight,
					bFits ? TEXT("") : TEXT(" - bigger than every agent; add one to SupportedAgents in DefaultEngine.ini")));
		}
		else
		{
			Report(false, TEXT("navmesh agent fits the capsule"), TEXT("no navmesh matched this creature's size"));
		}
	}

	FString SlopeDetail;
	const bool bSlopesOk = CheckSlopes(SlopeDetail);
	Report(bSlopesOk, TEXT("can walk the slopes its navmesh covers"), SlopeDetail);

	Report(!bAwarenessLocked, TEXT("awareness not debug-locked"),
		bAwarenessLocked ? TEXT("DinoSetState auto to release") : TEXT(""));

	Report(Perception != nullptr, TEXT("perception component"), TEXT(""));

	// A FAIL rather than a note, because every creature this check exists for is a predator.
	// A herbivore will fail it by design - read it as "will never attack", not as broken.
	Report(AttackComponent != nullptr, TEXT("attack component"),
		AttackComponent
			? AttackComponent->GetClass()->GetName()
			: FString(TEXT("none on the pawn - this creature will never attack")));
	if (AttackComponent)
	{
		AttackComponent->AppendSetupCheck(OutLines);
	}
	if (Idle)
	{
		Idle->AppendSetupCheck(OutLines);
	}
	if (Creature)
	{
		OutLines.Add(FString::Printf(TEXT("vulnerability: %s"), *Creature->DescribeVulnerability()));
	}

	// Checked explicitly because its failure is silent and total: with the controller not
	// ticking, UpdateControlRotation never runs and the sight cone stays frozen at the spawn
	// direction while everything else - movement, pathing, the perception component itself -
	// carries on working normally.
	Report(PrimaryActorTick.IsTickFunctionEnabled(), TEXT("controller ticking"),
		PrimaryActorTick.IsTickFunctionEnabled()
			? FString::Printf(TEXT("view yaw %.0f, pawn yaw %.0f"),
				GetControlRotation().Yaw, MyPawn ? MyPawn->GetActorRotation().Yaw : 0.0f)
			: FString(TEXT("sight direction is frozen at spawn")));

	OutLines.Add(FString::Printf(TEXT("state: %s"), *DescribeState()));
	OutLines.Add(DescribeSearchDiagnostics().Replace(TEXT("\n"), TEXT("  ")));
}

float ADinoAIControllerBase::CurrentSearchRadius() const
{
	const float Multiplier = FMath::Min(
		1.0f + LegsThisSearch * SearchRadiusGrowthPerLeg,
		SearchRadiusMaxMultiplier);

	return FallbackSearchRadius * Multiplier;
}

void ADinoAIControllerBase::SetActiveSearchDestination(const FVector& Destination)
{
	ActiveSearchDestination = Destination;
	ActivePointSource = NextPointSource;

	// The leg now walking to the investigated spot has taken it; the next pick is ordinary again.
	bInvestigatePointPending = false;

	if (ActivePointSource == TEXT("eqs"))
	{
		++LegsFromQuery;
	}
	else
	{
		++LegsFromFallback;
	}

	RecordLeg(Destination);
}

void ADinoAIControllerBase::RecordLeg(const FVector& Destination)
{
	FSearchLegRecord Record;
	Record.Leg = SearchLegCount;
	Record.Source = ActivePointSource;
	Record.QueryOutcome = LastQueryOutcome;
	Record.SearchRadius = CurrentSearchRadius();
	Record.DistanceFromCentre = FVector::Dist2D(Destination, LastKnownLocation);
	Record.LegLength = GetPawn() ? FVector::Dist2D(Destination, GetPawn()->GetActorLocation()) : -1.0f;

	LegHistory.Insert(Record, 0);
	if (LegHistory.Num() > MaxLegHistory)
	{
		LegHistory.SetNum(MaxLegHistory);
	}
}

void ADinoAIControllerBase::DescribeSearchHistory(TArray<FString>& OutLines) const
{
	if (LegHistory.Num() == 0)
	{
		OutLines.Add(TEXT("  no search legs recorded yet"));
		return;
	}

	OutLines.Add(TEXT("  leg   src       len    fromCentre  radius   query"));
	for (const FSearchLegRecord& Record : LegHistory)
	{
		OutLines.Add(FString::Printf(TEXT("  %-5d %-9s %-6.0f %-11.0f %-8.0f %s"),
			Record.Leg,
			*Record.Source,
			Record.LegLength,
			Record.DistanceFromCentre,
			Record.SearchRadius,
			*Record.QueryOutcome));
	}
}
