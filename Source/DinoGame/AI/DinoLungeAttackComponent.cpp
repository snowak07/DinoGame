#include "AI/DinoLungeAttackComponent.h"

#include "AI/DinoNestRules.h"
#include "AI/DinoNestTuning.h"
#include "AI/DinoPounceRules.h"
#include "AI/DinoPounceTuning.h"
#include "AI/DinoRaptorNest.h"
#include "Navigation/PathFollowingComponent.h"
#include "AI/DinoAIControllerBase.h"
#include "AI/DinoCreature.h"
#include "Components/CapsuleComponent.h"
#include "DinoCharacter.h"
#include "DinoDamageTypes.h"
#include "DinoGame.h"
#include "DrawDebugHelpers.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/RootMotionSource.h"
#include "TimerManager.h"

namespace
{
	/**
	 * Sustained movement during a windup. Some velocity is expected for a moment after the
	 * attack stops path following, while the creature brakes; this ignores that settling time.
	 */
	constexpr float WindupSettleSeconds = 0.2f;
	constexpr float WindupMovementSpeed = 20.0f;

	/** Longest it carries on falling past the end of its arc before the attack moves on regardless. */
	constexpr float MaxCarrySeconds = 2.0f;

	/** How long a plan stays in the debug draw. */
	constexpr double PlanDrawSeconds = 3.0;
}

bool UDinoLungeAttackComponent::CanTriggerFromAwareness(EDinoAwareness Awareness) const
{
	// The windup aims at a target, so there has to be one it is actively hunting.
	return Awareness == EDinoAwareness::Hunting;
}

ADinoCharacter* UDinoLungeAttackComponent::SelectVictim(bool bForced) const
{
	const ADinoAIControllerBase* AI = GetAIController();
	ADinoCharacter* Target = AI ? Cast<ADinoCharacter>(AI->GetCurrentTarget()) : nullptr;
	if (!Target || !IsValidVictim(Target))
	{
		return nullptr;
	}

	// Live sight, not memory. Without this it could lunge during hunt persistence, when it is
	// allowed to track a target's position through cover - an attack aimed through a wall.
	if (!bForced && !AI->HasLiveContact())
	{
		return nullptr;
	}

	if (EdgeDistance2D(Target) > AttackTriggerRange)
	{
		return nullptr;
	}

	// Never wind up for a jump it cannot make: up a rise too high, over something it cannot clear.
	// Forced attacks skip this; the plan at the end of the windup still decides.
	return bForced || CanPounceAt(Target) ? Target : nullptr;
}

float UDinoLungeAttackComponent::GetJawReach() const
{
	return GetCapsuleRadius() + BiteForwardOffset;
}

float UDinoLungeAttackComponent::GetPounceSpeed() const
{
	return LungeDistance / FMath::Max(LungeDuration, 0.05f);
}

bool UDinoLungeAttackComponent::GetLeapAbility(FDinoLeapAbility& Out) const
{
	Out.MaxDistance = LungeDistance;
	Out.Speed = GetPounceSpeed();
	Out.ArcHeight = LungeArcHeight;
	return LungeDistance > 0.0f;
}

FDinoPounceRequest UDinoLungeAttackComponent::MakePounceRequest(const FVector& Direction, float TargetAlong) const
{
	FDinoPounceRequest Request;
	const ADinoCreature* Creature = GetCreature();
	const UCapsuleComponent* Capsule = Creature ? Creature->GetCapsuleComponent() : nullptr;
	if (!Capsule)
	{
		return Request;
	}
	Request.Start = Creature->GetActorLocation();
	Request.Direction = Direction.GetSafeNormal2D();
	Request.Distance = DinoPounceRules::LandingDistance(TargetAlong, GetJawReach(), DinoPounceTuning::MinDistance(), LungeDistance);
	Request.CapsuleRadius = Capsule->GetScaledCapsuleRadius();
	Request.CapsuleHalfHeight = Capsule->GetScaledCapsuleHalfHeight();
	Request.MaxClimb = DinoPounceTuning::MaxClimb();
	Request.MaxDrop = DinoPounceTuning::MaxDrop();
	if (const UCharacterMovementComponent* Movement = Creature->GetCharacterMovement())
	{
		Request.WalkableFloorZ = Movement->GetWalkableFloorZ();
	}
	Request.Clearances = DinoPounceRules::ClearancesToTry(LungeArcHeight, DinoPounceTuning::ArcStep(),
		FMath::Max(LungeArcHeight, DinoPounceTuning::MaxArcHeight()));
	DinoPounce::InitCollision(Capsule, Request);
	return Request;
}

bool UDinoLungeAttackComponent::CanPounceAt(const ADinoCharacter* Target) const
{
	const ADinoCreature* Creature = GetCreature();
	if (!Creature || !Target)
	{
		return false;
	}
	const FVector From = Creature->GetActorLocation();
	const FVector TargetAt = Target->GetActorLocation();
	const double Now = GetTimeSeconds();
	if (CheckedTarget.Get() == Target && !DinoPounceRules::ShouldRecheck(Now, CheckedAt,
		FVector::Dist(TargetAt, CheckedTargetAt), FVector::Dist(From, CheckedFrom)))
	{
		return bCheckedOk;
	}

	// As if already turned to face them: the windup turns it, and the plan at its end uses the
	// facing it actually reached.
	const FDinoPouncePlan Plan = DinoPounce::Plan(GetWorld(), MakePounceRequest(TargetAt - From, FVector::Dist2D(TargetAt, From)));
	RememberPlan(Plan);
	CheckedTarget = Target;
	CheckedAt = Now;
	CheckedTargetAt = TargetAt;
	CheckedFrom = From;
	bCheckedOk = Plan.bOk;

	if (!Plan.bOk && Plan.ReasonKey != LoggedRefusal)
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s holds back from pouncing at %s: %s %s."), *Creature->GetName(), *Target->GetName(),
			*Plan.Reason, *Plan.DescribeCost());
		LoggedRefusal = Plan.ReasonKey;
	}
	else if (Plan.bOk && !LoggedRefusal.IsEmpty())
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s can pounce at %s again: %s %s."), *Creature->GetName(), *Target->GetName(),
			*Plan.DescribeArc(), *Plan.DescribeCost());
		LoggedRefusal.Empty();
	}
	return Plan.bOk;
}

void UDinoLungeAttackComponent::RememberPlan(const FDinoPouncePlan& Plan) const
{
	LastPlan = Plan;
	LastPlanAt = GetTimeSeconds();
}

void UDinoLungeAttackComponent::BeginAttack(ADinoCharacter* /*Victim*/)
{
	SetPhase(EDinoAttackPhase::Windup, WindupDuration, true);
}

void UDinoLungeAttackComponent::TickPhase(float DeltaTime)
{
	if (Phase == EDinoAttackPhase::Dragging)
	{
		TickDrag();
		return;
	}

	ADinoCreature* Creature = GetCreature();
	if (!Creature)
	{
		return;
	}

	if (Phase == EDinoAttackPhase::Windup)
	{
		// Turned explicitly because nothing else will: bOrientRotationToMovement only rotates a
		// creature that is accelerating, and a stationary one in windup never would. The turn
		// rate is the creature's own, so a player who circles faster than it turns is safe.
		if (const ADinoCharacter* Target = AttackTarget.Get())
		{
			const FVector ToTarget = (Target->GetActorLocation() - Creature->GetActorLocation()).GetSafeNormal2D();
			if (!ToTarget.IsNearlyZero())
			{
				const FRotator Current = Creature->GetActorRotation();
				const FRotator Wanted(0.0f, ToTarget.Rotation().Yaw, 0.0f);
				Creature->SetActorRotation(FMath::RInterpConstantTo(
					Current, Wanted, DeltaTime, Creature->TurnRateDegreesPerSecond));
			}
		}

		if (GetTimeSeconds() - PhaseStartedAt > WindupSettleSeconds
			&& Creature->GetVelocity().Size2D() > WindupMovementSpeed)
		{
			++WindupMovementFrames;
		}
	}
	else if (Phase == EDinoAttackPhase::Lunge)
	{
		TryBite();

		// Landed - short, on a rise or a ledge, or at the end of a carry past its arc - and caught
		// nobody: the jump is over. Without this it would skid along the ground for the rest of the
		// jump's time. Only from halfway on, because for the first frame or two of a jump it is
		// still standing on the floor it left.
		const UCharacterMovementComponent* Movement = Creature->GetCharacterMovement();
		if (Phase == EDinoAttackPhase::Lunge && Movement && Movement->IsMovingOnGround()
			&& (bCarrying || GetTimeSeconds() - PhaseStartedAt > PounceDuration * 0.5f))
		{
			if (bCarrying)
			{
				UE_LOG(LogDinoGame, Log, TEXT("%s landed %.1f m on from where its pounce's arc ended, at %s."), *Creature->GetName(),
					FVector::Dist(CarryFrom, Creature->GetActorLocation()) / 100.0f, *Creature->GetActorLocation().ToCompactString());
			}
			StopTimedMove();
			SetPhase(EDinoAttackPhase::Recovery, RecoveryDuration);
		}
	}
}

void UDinoLungeAttackComponent::OnPhaseTimerElapsed()
{
	switch (Phase)
	{
	case EDinoAttackPhase::Windup:
		BeginLunge();
		break;

	case EDinoAttackPhase::Lunge:
	{
		// The arc ran its full length without catching anyone. Still in the air - it landed lower than
		// aimed, the ground fell away, its target jumped - it carries on with the arc's momentum, still
		// biting, until it lands (TickPhase). The root motion keeps its last velocity as it ends.
		const ADinoCreature* Creature = GetCreature();
		const UCharacterMovementComponent* Movement = Creature ? Creature->GetCharacterMovement() : nullptr;
		if (!bCarrying && Movement && Movement->IsFalling())
		{
			bCarrying = true;
			CarryFrom = Creature->GetActorLocation();
			const FVector Velocity = Movement->Velocity;
			UE_LOG(LogDinoGame, Log, TEXT("%s's pounce ended in the air at %s: carrying on at %.1f m/s ahead, %.1f m/s %s."),
				*Creature->GetName(), *CarryFrom.ToCompactString(), Velocity.Size2D() / 100.0f, FMath::Abs(Velocity.Z) / 100.0f,
				Velocity.Z <= 0.0f ? TEXT("down") : TEXT("up"));
			SetPhase(EDinoAttackPhase::Lunge, MaxCarrySeconds, true);	// same phase: no new cue
			break;
		}
		if (bCarrying)
		{
			UE_LOG(LogDinoGame, Warning, TEXT("%s was still falling %.0f s after its pounce's arc ended (from %s, now %s); moving on."),
				*GetNameSafe(Creature), MaxCarrySeconds, *CarryFrom.ToCompactString(),
				Creature ? *Creature->GetActorLocation().ToCompactString() : TEXT("?"));
		}
		StopTimedMove();
		SetPhase(EDinoAttackPhase::Recovery, RecoveryDuration);
		break;
	}

	case EDinoAttackPhase::Recovery:
		FinishAttack(EDinoAttackOutcome::Missed);
		break;

	default:
		Super::OnPhaseTimerElapsed();
		break;
	}
}

void UDinoLungeAttackComponent::BeginLunge()
{
	ADinoCreature* Creature = GetCreature();
	if (!Creature || !Creature->GetCharacterMovement())
	{
		FinishAttack(EDinoAttackOutcome::Cancelled);
		return;
	}

	// Locked now, at the end of the windup - this is what makes a sidestep work. The target only
	// decides how far along this facing it aims; with nobody to aim at (a forced lunge), full length.
	LungeDirection = Creature->GetActorForwardVector().GetSafeNormal2D();
	const ADinoCharacter* Target = AttackTarget.Get();
	const float TargetAlong = Target
		? FVector::DotProduct(Target->GetActorLocation() - Creature->GetActorLocation(), LungeDirection)
		: LungeDistance + GetJawReach();

	const FDinoPouncePlan Plan = DinoPounce::Plan(GetWorld(), MakePounceRequest(LungeDirection, TargetAlong));
	RememberPlan(Plan);
	if (!Plan.bOk)
	{
		// The target moved somewhere it cannot follow during the windup, or it turned to face a
		// wall. It winds up and does not go - the dodge worked.
		UE_LOG(LogDinoGame, Log, TEXT("%s balks at pouncing at %s: %s %s."), *Creature->GetName(), *GetNameSafe(Target),
			*Plan.Reason, *Plan.DescribeCost());
		SetPhase(EDinoAttackPhase::Recovery, RecoveryDuration);
		return;
	}

	// The arc's own root motion, keeping its momentum past the end (DinoPounce::Launch).
	PounceDuration = DinoPounceRules::Duration(Plan.ArcLength, GetPounceSpeed(),
		DinoPounceRules::MinAirSeconds, DinoPounceRules::MaxAirSeconds);
	StopTimedMove();
	TimedMoveRootMotionId = DinoPounce::Launch(*Creature, Plan, PounceDuration, TEXT("DinoPounce"), /*bKeepMomentum*/ true);
	bCarrying = false;

	UE_LOG(LogDinoGame, Log, TEXT("%s pounces at %s: %s, %.2f s in the air %s."), *Creature->GetName(), *GetNameSafe(Target),
		*Plan.DescribeArc(), PounceDuration, *Plan.DescribeCost());
	SetPhase(EDinoAttackPhase::Lunge, PounceDuration, true);
}

void UDinoLungeAttackComponent::ApplyTimedMove(const FVector& Target, float Duration, FName InstanceName)
{
	const ADinoCreature* Creature = GetCreature();
	if (!Creature)
	{
		return;
	}

	TSharedPtr<FRootMotionSource_MoveToForce> Move = MakeShared<FRootMotionSource_MoveToForce>();
	Move->InstanceName = InstanceName;
	Move->Duration = Duration;
	Move->StartLocation = Creature->GetActorLocation();
	Move->TargetLocation = Target;
	Move->bRestrictSpeedToExpected = false;
	ApplyRootMotion(Move);
}

void UDinoLungeAttackComponent::ApplyRootMotion(const TSharedPtr<FRootMotionSource>& Move)
{
	const ADinoCreature* Creature = GetCreature();
	UCharacterMovementComponent* Movement = Creature ? Creature->GetCharacterMovement() : nullptr;
	if (!Movement || !Move.IsValid())
	{
		return;
	}

	StopTimedMove();

	// Root motion rather than launching or setting velocity: an exact distance over an exact
	// time, swept through collision by the movement component so it cannot tunnel through a
	// wall, and replicated as ordinary movement.
	Move->AccumulateMode = ERootMotionAccumulateMode::Override;
	Move->Priority = 500;

	// The default, MaintainLastRootMotionVelocity, keeps full speed once the source ends, and the
	// creature slides on past the end of its move. Stop dead instead - in the air, that means it
	// simply drops the rest of the way under gravity. (The pounce keeps its momentum; it goes
	// through DinoPounce::Launch instead.)
	Move->FinishVelocityParams.Mode = ERootMotionFinishVelocityMode::SetVelocity;
	Move->FinishVelocityParams.SetVelocity = FVector::ZeroVector;

	TimedMoveRootMotionId = Movement->ApplyRootMotionSource(Move);
}

void UDinoLungeAttackComponent::StopTimedMove()
{
	if (TimedMoveRootMotionId == static_cast<uint16>(ERootMotionSourceID::Invalid))
	{
		return;
	}

	if (const ADinoCreature* Creature = GetCreature())
	{
		if (UCharacterMovementComponent* Movement = Creature->GetCharacterMovement())
		{
			Movement->RemoveRootMotionSourceByID(TimedMoveRootMotionId);
			Movement->StopMovementImmediately();
		}
	}

	TimedMoveRootMotionId = static_cast<uint16>(ERootMotionSourceID::Invalid);
}

FVector UDinoLungeAttackComponent::GetBiteCentre() const
{
	const AActor* Owner = GetOwner();
	if (!Owner)
	{
		return FVector::ZeroVector;
	}

	return Owner->GetActorLocation()
		+ Owner->GetActorForwardVector().GetSafeNormal2D() * (GetCapsuleRadius() + BiteForwardOffset);
}

void UDinoLungeAttackComponent::TryBite()
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// Anyone in the path, not just the target: a second player standing between the raptor and
	// its victim gets bitten instead. That is the honest outcome of a committed lunge.
	FCollisionQueryParams Params(SCENE_QUERY_STAT(DinoBite), false, GetOwner());
	TArray<FOverlapResult> Overlaps;
	World->OverlapMultiByObjectType(Overlaps, GetBiteCentre(), FQuat::Identity,
		FCollisionObjectQueryParams(ECC_Pawn), FCollisionShape::MakeSphere(BiteRadius), Params);

	ADinoCharacter* Nearest = nullptr;
	float NearestDistance = TNumericLimits<float>::Max();

	for (const FOverlapResult& Overlap : Overlaps)
	{
		ADinoCharacter* Candidate = Cast<ADinoCharacter>(Overlap.GetActor());
		if (!Candidate || !IsValidVictim(Candidate))
		{
			continue;
		}

		const float Distance = FVector::DistSquared(GetBiteCentre(), Candidate->GetActorLocation());
		if (Distance < NearestDistance)
		{
			NearestDistance = Distance;
			Nearest = Candidate;
		}
	}

	if (Nearest)
	{
		LandBite(Nearest);
	}
}

void UDinoLungeAttackComponent::LandBite(ADinoCharacter* Victim)
{
	StopTimedMove();
	DealDamage(Victim, LungeHitDamage, LungeDirection);

	if (!Victim->IsAlive())
	{
		FinishAttack(EDinoAttackOutcome::Killed);
		return;
	}

	HoldVictim(Victim, EDinoRestraint::Pinned);
	SettleOverVictim(Victim);

	// No phase duration: the pin lasts until the victim dies or the raptor is staggered off.
	SetPhase(EDinoAttackPhase::Holding);

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().SetTimer(PinTimer, this, &UDinoLungeAttackComponent::ApplyPinDamage,
			PinDamageInterval, true);
	}

	// Already down when it landed on them (a player left lying somewhere): straight to the drag.
	if (Victim->IsDowned())
	{
		TryBeginDrag();
	}
}

void UDinoLungeAttackComponent::SettleOverVictim(ADinoCharacter* Victim)
{
	ADinoCreature* Creature = GetCreature();
	UCapsuleComponent* Capsule = Creature ? Creature->GetCapsuleComponent() : nullptr;
	if (!Capsule || !Victim)
	{
		return;
	}

	// The two capsules have to overlap for the raptor to stand on the body. Only this raptor's
	// own movement ignores the victim, and only for the pin; the victim stays solid to everyone
	// else. If the victim is freed, the movement component pushes them apart again.
	Capsule->IgnoreActorWhenMoving(Victim, true);
	IgnoredVictim = Victim;

	// Facing the head - down the length of the body, the way it landed on them. The victim's feet
	// point back along the pin direction, toward where the raptor came from.
	const FVector TowardHead = -FVector(Victim->GetPinDirection()).GetSafeNormal2D();
	if (!TowardHead.IsNearlyZero())
	{
		Creature->SetActorRotation(FRotator(0.0f, TowardHead.Rotation().Yaw, 0.0f));
	}

	// The victim's spot is on the ground; the raptor's capsule centre goes its own half height
	// above that. Not its current height, which mid-pounce may be well off the floor.
	const FVector Target = Victim->GetPinnedCaptorSpot() + FVector(0.0f, 0.0f, Capsule->GetScaledCapsuleHalfHeight());

	if (PinSettleDuration > 0.0f)
	{
		ApplyTimedMove(Target, PinSettleDuration, TEXT("DinoPinSettle"));
	}
	else
	{
		// Swept, so a wall between the bite and the body stops it rather than being passed through.
		Creature->SetActorLocation(Target, true);
	}
}

void UDinoLungeAttackComponent::StopIgnoringVictim()
{
	if (const ADinoCreature* Creature = GetCreature())
	{
		if (UCapsuleComponent* Capsule = Creature->GetCapsuleComponent())
		{
			// Also clears entries for a victim that has since been destroyed.
			Capsule->IgnoreActorWhenMoving(IgnoredVictim.Get(), false);
		}
	}
	IgnoredVictim.Reset();
}

void UDinoLungeAttackComponent::ApplyPinDamage()
{
	ADinoCharacter* Victim = HeldVictim;

	// Gone (disconnected) or already dead from something else.
	if (!IsValid(Victim) || !Victim->IsAlive())
	{
		FinishAttack(IsValid(Victim) ? EDinoAttackOutcome::Killed : EDinoAttackOutcome::Cancelled);
		return;
	}

	DealDamage(Victim, PinDamagePerTick, LungeDirection);

	if (!Victim->IsAlive())
	{
		FinishAttack(EDinoAttackOutcome::Killed);
		return;
	}

	// Down: no more biting - it takes them home, if it has one to take them to.
	if (Victim->IsDowned())
	{
		TryBeginDrag();
	}
}

bool UDinoLungeAttackComponent::TryBeginDrag()
{
	ADinoCreature* Creature = GetCreature();
	ADinoCharacter* Victim = HeldVictim;
	UWorld* World = GetWorld();
	if (bDragging || !Creature || !Victim || !World)
	{
		return bDragging;
	}

	float Distance = 0.0f;
	ADinoRaptorNest* Nest = ADinoRaptorNest::FindNearest(World, Creature->GetActorLocation(), Distance);
	if (!DinoNestRules::ShouldDrag(Victim->IsDowned(), Nest != nullptr, Distance, DinoNestTuning::MaxDragDistance()))
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s keeps %s pinned: %s."), *Creature->GetName(), *Victim->GetName(),
			Nest ? *FString::Printf(TEXT("its nearest nest is %.0f m away, past %.0f m"), Distance / 100.0f, DinoNestTuning::MaxDragDistance() / 100.0f)
				: TEXT("there is no nest in this map"));
		return false;
	}

	World->GetTimerManager().ClearTimer(PinTimer);
	StopTimedMove();
	DragNest = Nest;
	bDragging = true;

	// The same hold, now a drag: the body lies in its jaws and goes where it goes.
	Victim->BeginRestraint(Creature, EDinoRestraint::Dragged);
	UCapsuleComponent* Capsule = Creature->GetCapsuleComponent();
	const UCapsuleComponent* VictimCapsule = Victim->GetCapsuleComponent();
	if (Capsule && VictimCapsule)
	{
		// Its own movement already ignores the victim (SettleOverVictim); keep it so while carrying.
		Capsule->IgnoreActorWhenMoving(Victim, true);
		IgnoredVictim = Victim;

		Victim->AttachToComponent(Capsule, FAttachmentTransformRules::KeepWorldTransform);
		const float Height = VictimCapsule->GetScaledCapsuleHalfHeight() - Capsule->GetScaledCapsuleHalfHeight();
		Victim->SetActorRelativeLocation(FVector(DragForwardOffset + Capsule->GetScaledCapsuleRadius(), 0.0f, Height));
		Victim->SetActorRelativeRotation(FRotator(0.0f, 180.0f, 0.0f));
	}

	SetPhase(EDinoAttackPhase::Dragging, 0.0f, true);
	NextDragMoveRequest = 0.0;
	RequestDragMove();

	UE_LOG(LogDinoGame, Log, TEXT("%s drags %s to its nest %s, %.0f m away."), *Creature->GetName(), *Victim->GetName(),
		*Nest->GetName(), Distance / 100.0f);
	return true;
}

void UDinoLungeAttackComponent::RequestDragMove()
{
	ADinoAIControllerBase* AI = GetAIController();
	const ADinoRaptorNest* Nest = DragNest.Get();
	if (!AI || !Nest)
	{
		return;
	}
	NextDragMoveRequest = GetTimeSeconds() + 1.0;

	// A partial path ending off the navmesh if it must, as every move here does: a nest in a spot
	// it cannot quite stand on still gets as close as it can (ADinoAIControllerBase::ResolveReachablePoint).
	FAIMoveRequest Request(Nest->GetDropPoint());
	Request.SetAcceptanceRadius(Nest->GetDropRadius() * 0.5f);
	Request.SetAllowPartialPath(true);
	Request.SetRequireNavigableEndLocation(false);
	Request.SetProjectGoalLocation(true);
	AI->MoveTo(Request);
}

void UDinoLungeAttackComponent::TickDrag()
{
	const ADinoCreature* Creature = GetCreature();
	ADinoCharacter* Victim = HeldVictim;
	ADinoRaptorNest* Nest = DragNest.Get();

	if (!IsValid(Victim) || !Victim->IsAlive())
	{
		LetGoOfDraggedVictim(TEXT("they died on the way"));
		FinishAttack(IsValid(Victim) ? EDinoAttackOutcome::Killed : EDinoAttackOutcome::Cancelled);
		return;
	}
	if (!Creature || !Nest)
	{
		LetGoOfDraggedVictim(TEXT("its nest is gone"));
		FinishAttack(EDinoAttackOutcome::Cancelled);
		return;
	}

	const float Distance = FVector::Dist2D(Creature->GetActorLocation(), Nest->GetDropPoint());
	if (DinoNestRules::HasArrived(Distance, Nest->GetDropRadius()))
	{
		if (ADinoAIControllerBase* AI = GetAIController())
		{
			AI->StopMovement();
		}
		LetGoOfDraggedVictim(TEXT("home"));
		Nest->AddFood(Victim);
		FinishAttack(EDinoAttackOutcome::Delivered);
		return;
	}

	// Still on its way. A move that ended short (blocked, or a partial path run out) is asked for
	// again, once a second, rather than standing there with the body.
	const ADinoAIControllerBase* AI = GetAIController();
	if (AI && AI->GetMoveStatus() != EPathFollowingStatus::Moving && GetTimeSeconds() >= NextDragMoveRequest)
	{
		RequestDragMove();
	}
}

void UDinoLungeAttackComponent::LetGoOfDraggedVictim(const TCHAR* Why)
{
	if (!bDragging)
	{
		return;
	}
	bDragging = false;
	DragNest.Reset();

	ADinoCharacter* Victim = HeldVictim;
	if (!IsValid(Victim))
	{
		return;
	}
	Victim->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);

	// On the ground where they are, upright capsule standing on it, so they lie there rather than
	// hanging at jaw height. Traced for the ground, ignoring both bodies.
	if (UWorld* World = GetWorld())
	{
		const UCapsuleComponent* VictimCapsule = Victim->GetCapsuleComponent();
		const float HalfHeight = VictimCapsule ? VictimCapsule->GetScaledCapsuleHalfHeight() : 90.0f;
		const FVector Start = Victim->GetActorLocation() + FVector(0.0f, 0.0f, HalfHeight);
		FCollisionQueryParams Params(SCENE_QUERY_STAT(DinoDragDrop), false, Victim);
		Params.AddIgnoredActor(GetOwner());
		FHitResult Ground;
		if (World->LineTraceSingleByChannel(Ground, Start, Start - FVector(0.0f, 0.0f, HalfHeight * 2.0f + 300.0f), ECC_Visibility, Params))
		{
			Victim->SetActorLocation(Ground.ImpactPoint + FVector(0.0f, 0.0f, HalfHeight));
		}
		Victim->SetActorRotation(FRotator(0.0f, Victim->GetActorRotation().Yaw, 0.0f));
	}
	UE_LOG(LogDinoGame, Log, TEXT("%s lets go of %s (%s), at %s."), *GetNameSafe(GetOwner()), *Victim->GetName(), Why,
		*Victim->GetActorLocation().ToCompactString());
}

void UDinoLungeAttackComponent::CleanUpAttack()
{
	// Shot off, cancelled or stood down mid-drag: the body drops where it is.
	LetGoOfDraggedVictim(TEXT("the drag was cut short"));
	StopTimedMove();
	StopIgnoringVictim();
	bCarrying = false;

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(PinTimer);
	}
}

void UDinoLungeAttackComponent::DrawDebug(const UWorld* World, float Lifetime) const
{
	Super::DrawDebug(World, Lifetime);

	const AActor* Owner = GetOwner();
	if (!World || !Owner)
	{
		return;
	}

	// The last pounce planned or refused: each arc tried, green where clear, red from where it
	// was blocked. Host only - plans are made there.
	if (GetTimeSeconds() - LastPlanAt < PlanDrawSeconds)
	{
		DinoPounce::DrawPlan(World, LastPlan, Lifetime);
	}

	if (Phase == EDinoAttackPhase::Windup)
	{
		// Which way the lunge will go if it launched this instant. Watching this swing during the
		// windup is watching the dodge window.
		const FVector Forward = Owner->GetActorForwardVector().GetSafeNormal2D();
		const ADinoCharacter* Target = AttackTarget.Get();
		const float Along = Target ? FVector::DotProduct(Target->GetActorLocation() - Owner->GetActorLocation(), Forward) : LungeDistance;
		const FVector Landing = Owner->GetActorLocation()
			+ Forward * DinoPounceRules::LandingDistance(Along, GetJawReach(), DinoPounceTuning::MinDistance(), LungeDistance);
		DrawDebugLine(World, Owner->GetActorLocation(), Landing, FColor::Yellow, false, Lifetime, 0, 3.0f);
		DrawDebugSphere(World, Landing + Forward * GetJawReach(), BiteRadius, 12, FColor::Yellow, false, Lifetime, 0, 1.5f);
	}
	else if (Phase == EDinoAttackPhase::Lunge)
	{
		DrawDebugSphere(World, GetBiteCentre(), BiteRadius, 12, FColor::Red, false, Lifetime, 0, 3.0f);
	}
}

void UDinoLungeAttackComponent::AppendSetupCheck(TArray<FString>& OutLines) const
{
	Super::AppendSetupCheck(OutLines);

	OutLines.Add(CheckLine(AttackTriggerRange <= GetMaxReach(), TEXT("lunge trigger range within reach"),
		FString::Printf(TEXT("trigger %.0f, reach %.0f"), AttackTriggerRange, GetMaxReach())));

	OutLines.Add(CheckLine(WindupMovementFrames == 0, TEXT("holds still during windup"),
		WindupMovementFrames == 0
			? FString()
			: FString::Printf(TEXT("moved in %d frames - does the StateTree have an Attacking state?"),
				WindupMovementFrames)));
}

TSubclassOf<UDamageType> UDinoLungeAttackComponent::GetDamageType() const
{
	return UDinoDamageType_Bite::StaticClass();
}
