#include "AI/DinoNavRecoveryComponent.h"

#include "AI/DinoAIControllerBase.h"
#include "AI/DinoAttackComponent.h"
#include "AI/DinoPounceRules.h"
#include "AI/DinoPounceTuning.h"
#include "Components/CapsuleComponent.h"
#include "DinoGame.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/PlatformTime.h"
#include "NavigationSystem.h"
#include "NavigationData.h"
#include "Navigation/PathFollowingComponent.h"

namespace
{
	/** Directions looked in at each search radius. */
	constexpr int32 SearchDirections = 12;

	/** Two navmesh points closer than this are one way back. */
	constexpr float SamePointDistance = 75.0f;

	/** How finely the ground along a walk is sampled. */
	constexpr float GroundSpacing = 50.0f;

	/** How far above the last ground each ground sample starts: anything taller in the way reads as a climb. */
	constexpr float StepProbe = 250.0f;

	/** Close enough to the point it walks to. It is usually back on the navmesh well before. */
	constexpr float WalkAcceptance = 25.0f;

	/** A walk counts as getting closer only by this much at a time. */
	constexpr float WalkProgressStep = 50.0f;

	/** A leap still not down this long after its arc should have ended is over regardless. */
	constexpr float LeapOverrunSeconds = 2.0f;

	/** Longer than this getting back, and the self-check calls it a problem. */
	constexpr double SlowRecoverySeconds = 10.0;
}

// --- Ground sampling -----------------------------------------------------------------------------

TArray<FVector2f> DinoNavRecovery::SampleGround(const UWorld* World, const FVector& From, const FVector& To, float Spacing,
	float InStepProbe, float DropProbe, float KneeHeight, ECollisionChannel Channel, const FCollisionQueryParams& QueryParams,
	const FCollisionResponseParams& ResponseParams)
{
	TArray<FVector2f> Profile;
	if (!World)
	{
		return Profile;
	}

	const float Length = FVector::Dist2D(From, To);
	const int32 Steps = FMath::Max(1, FMath::CeilToInt(Length / FMath::Max(Spacing, 1.0f)));
	float LastGround = From.Z;
	for (int32 Index = 0; Index <= Steps; ++Index)
	{
		const float Alpha = static_cast<float>(Index) / Steps;
		const FVector At = FMath::Lerp(From, To, Alpha);
		const FVector Top(At.X, At.Y, LastGround + InStepProbe);
		const FVector Bottom(At.X, At.Y, LastGround - DropProbe);

		FHitResult Hit;
		if (Index > 0)
		{
			// Anything in the way at knee height since the last sample: as good as a wall.
			const FVector Previous = FMath::Lerp(From, To, static_cast<float>(Index - 1) / Steps);
			if (World->LineTraceSingleByChannel(Hit, FVector(Previous.X, Previous.Y, LastGround + KneeHeight),
				FVector(At.X, At.Y, LastGround + KneeHeight), Channel, QueryParams, ResponseParams))
			{
				Profile.Add(FVector2f(Length * Alpha, LastGround + InStepProbe));
				break;
			}
		}

		if (!World->LineTraceSingleByChannel(Hit, Top, Bottom, Channel, QueryParams, ResponseParams))
		{
			Profile.Add(FVector2f(Length * Alpha, DinoNavRecoveryRules::NoGround));
			break;
		}

		// Starting inside something: it is at least as tall as the probe.
		LastGround = static_cast<float>(Hit.bStartPenetrating ? Top.Z : Hit.ImpactPoint.Z);
		Profile.Add(FVector2f(Length * Alpha, LastGround));
	}
	return Profile;
}

// --- The component -------------------------------------------------------------------------------

UDinoNavRecoveryComponent::UDinoNavRecoveryComponent()
{
	// Ticks only while getting back (SetState): every frame then, to stop the moment it is on the
	// navmesh and to end a leap on landing rather than skidding on.
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
}

ADinoAIControllerBase* UDinoNavRecoveryComponent::GetController() const
{
	return Cast<ADinoAIControllerBase>(GetOwner());
}

ACharacter* UDinoNavRecoveryComponent::GetCharacter() const
{
	const ADinoAIControllerBase* AI = GetController();
	return AI ? Cast<ACharacter>(AI->GetPawn()) : nullptr;
}

double UDinoNavRecoveryComponent::Now() const
{
	const UWorld* World = GetWorld();
	return World ? World->GetTimeSeconds() : 0.0;
}

bool UDinoNavRecoveryComponent::IsOnNavmesh() const
{
	const ADinoAIControllerBase* AI = GetController();
	const UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	const ANavigationData* NavData = AI ? AI->GetCreatureNavData() : nullptr;
	if (!Nav || !NavData || !AI->GetPawn())
	{
		// Nothing to judge by - no navigation at all - is never "stranded".
		return true;
	}

	// The test pathfinding starts with: the feet, within the navmesh's default query extent. Off by
	// this, every path from here fails, which is what "off the navmesh" has to mean.
	FNavLocation Projected;
	return Nav->ProjectPointToNavigation(AI->GetNavAgentLocation(), Projected, INVALID_NAVEXTENT, NavData);
}

void UDinoNavRecoveryComponent::Update(bool bMayAct)
{
	const ACharacter* Character = GetCharacter();
	if (!Character)
	{
		return;
	}

	if (!bMayAct)
	{
		Cancel(TEXT("it is attacking or staggered; checked again when that ends"));
		return;
	}

	// Under way, the tick looks after it.
	if (IsRecovering())
	{
		return;
	}

	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	const bool bOnGround = Movement && Movement->IsMovingOnGround();
	if (!bOnGround)
	{
		return;	// in the air - judged where it lands
	}

	if (IsOnNavmesh())
	{
		OffSince = -1.0;
		return;
	}

	if (OffSince < 0.0)
	{
		OffSince = Now();
	}
	if (DinoNavRecoveryRules::ShouldStart(bOnGround, false, OffSince, Now(), GraceSeconds))
	{
		EpisodeStartedAt = Now();
		EpisodeStartedFrom = Character->GetActorLocation();
		Attempts = 0;
		bReportedStranded = false;

		const ADinoAIControllerBase* AI = GetController();
		UE_LOG(LogDinoGame, Log, TEXT("%s is off its navmesh while %s, %s: finding a way back."), *Character->GetName(),
			AI ? *DinoAwarenessName(AI->GetAwareness()) : TEXT("?"), *DescribeFooting());

		FindWaysBack();
		StartNextAttempt();
	}
}

void UDinoNavRecoveryComponent::Cancel(const TCHAR* Why)
{
	OffSince = -1.0;
	if (!IsRecovering())
	{
		return;
	}

	if (State == EState::Leaping)
	{
		StopLeapMotion();
	}
	else if (State == EState::Walking)
	{
		if (ADinoAIControllerBase* AI = GetController())
		{
			AI->StopMovement();
		}
	}

	UE_LOG(LogDinoGame, Log, TEXT("%s stops getting back onto its navmesh after %.1f s: %s."),
		*GetNameSafe(GetCharacter()), Now() - EpisodeStartedAt, Why);
	SetState(EState::Inactive);
}

void UDinoNavRecoveryComponent::FindWaysBack()
{
	Ways.Reset();
	SearchTraces = 0;
	SearchSeconds = 0.0;

	ADinoAIControllerBase* AI = GetController();
	const ACharacter* Character = GetCharacter();
	const UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	const ANavigationData* NavData = AI ? AI->GetCreatureNavData() : nullptr;
	if (!AI || !Character || !Nav || !NavData)
	{
		return;
	}

	const double StartedAt = FPlatformTime::Seconds();
	const FVector Feet = AI->GetNavAgentLocation();
	SearchedFrom = Feet;

	// Points on its navmesh all around: the nearest, then rings of samples projected onto it, so
	// there is a choice of directions - downhill as well as the closest.
	auto AddPoint = [this, &Feet](const FVector& Point)
	{
		for (const FWayBack& Existing : Ways)
		{
			if (FVector::DistSquared(Existing.Point, Point) < SamePointDistance * SamePointDistance)
			{
				return;
			}
		}
		FWayBack& Way = Ways.AddDefaulted_GetRef();
		Way.Point = Point;
		Way.Distance2D = FVector::Dist2D(Feet, Point);
		Way.Rise = Point.Z - Feet.Z;
		// The least it could cost, until it is checked.
		Way.Cost = DinoNavRecoveryRules::Cost(DinoNavRecoveryRules::EWay::Walk, Way.Distance2D, Way.Rise, UphillWeight, LeapPenalty);
	};

	const float LeastVertical = DinoPounceTuning::MaxDrop() + 100.0f;

	FNavLocation Found;
	if (Nav->ProjectPointToNavigation(Feet, Found,
		FVector(SearchRadius, SearchRadius, DinoNavRecoveryRules::VerticalSearch(SearchRadius, LeastVertical)), NavData))
	{
		AddPoint(Found.Location);
	}
	for (const float Radius : DinoNavRecoveryRules::SearchRings(SearchRadius))
	{
		const FVector Extent(100.0f, 100.0f, DinoNavRecoveryRules::VerticalSearch(Radius, LeastVertical));
		for (int32 Index = 0; Index < SearchDirections; ++Index)
		{
			const float Angle = 2.0f * UE_PI * Index / SearchDirections;
			const FVector Sample = Feet + FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.0f) * Radius;
			if (Nav->ProjectPointToNavigation(Sample, Found, Extent, NavData))
			{
				AddPoint(Found.Location);
			}
		}
	}

	SearchSeconds = FPlatformTime::Seconds() - StartedAt;
	UE_LOG(LogDinoGame, Log, TEXT("%s found %d navmesh points within %.0f m of %s (%.2f ms)."), *Character->GetName(), Ways.Num(),
		SearchRadius / 100.0f, *Feet.ToCompactString(), SearchSeconds * 1000.0);
}

bool UDinoNavRecoveryComponent::TakeNextWay(FWayBack& OutWay)
{
	const ADinoAIControllerBase* AI = GetController();
	const ACharacter* Character = GetCharacter();
	const UCharacterMovementComponent* Movement = Character ? Character->GetCharacterMovement() : nullptr;
	const UCapsuleComponent* Capsule = Character ? Character->GetCapsuleComponent() : nullptr;
	if (!AI || !Movement || !Capsule)
	{
		return false;
	}

	const double StartedAt = FPlatformTime::Seconds();

	DinoNavRecoveryRules::FWalkLimits Limits;
	Limits.MaxStepUp = Movement->MaxStepHeight;
	Limits.MaxSlope = FMath::Tan(FMath::Acos(FMath::Clamp(Movement->GetWalkableFloorZ(), 0.01f, 1.0f)));
	Limits.MaxDrop = DinoPounceTuning::MaxDrop();

	FDinoLeapAbility Leap;
	const UDinoAttackComponent* Attack = AI->GetAttackComponent();
	const bool bCanLeap = Attack && Attack->GetLeapAbility(Leap);

	// Traced as the creature's own movement collides, minus every pawn (they move).
	FDinoPounceRequest Collision;
	DinoPounce::InitCollision(Capsule, Collision);

	const int32 Taken = DinoNavRecoveryRules::TakeCheapest(Ways, [&](FWayBack& Way)
	{
		const TArray<FVector2f> Ground = DinoNavRecovery::SampleGround(GetWorld(), SearchedFrom, Way.Point, GroundSpacing, StepProbe,
			Limits.MaxDrop + 100.0f, DinoNavRecoveryRules::KneeHeight(Limits, GroundSpacing), Collision.Channel, Collision.QueryParams,
			Collision.ResponseParams);
		SearchTraces += Ground.Num() * 2;
		Way.WhyNotWalk = DinoNavRecoveryRules::WhyNotWalkable(Ground, Limits);
		if (Way.WhyNotWalk.IsEmpty())
		{
			Way.WhyNotWalk = DinoNavRecoveryRules::WhyNotArriving(Ground, static_cast<float>(Way.Point.Z));
		}

		if (Way.WhyNotWalk.IsEmpty())
		{
			Way.Way = DinoNavRecoveryRules::EWay::Walk;
		}
		else if (bCanLeap && DinoNavRecoveryRules::CanJump(Way.Distance2D, Way.Rise, DinoPounceTuning::MinDistance(),
			Leap.MaxDistance, DinoPounceTuning::MaxClimb(), DinoPounceTuning::MaxDrop()))
		{
			Way.Way = DinoNavRecoveryRules::EWay::Jump;
		}
		Way.Cost = DinoNavRecoveryRules::Cost(Way.Way, Way.Distance2D, Way.Rise, UphillWeight, LeapPenalty);
	});

	SearchSeconds += FPlatformTime::Seconds() - StartedAt;
	if (Taken == INDEX_NONE)
	{
		return false;
	}
	OutWay = Ways[Taken];
	return true;
}

FString UDinoNavRecoveryComponent::DescribeSearch() const
{
	int32 Checked = 0;
	const FWayBack* Refused = nullptr;
	for (const FWayBack& Way : Ways)
	{
		Checked += Way.bChecked ? 1 : 0;
		if (Way.bChecked && Way.Way == DinoNavRecoveryRules::EWay::None && (!Refused || Way.Distance2D < Refused->Distance2D))
		{
			Refused = &Way;
		}
	}
	return FString::Printf(TEXT("checked %d of %d points, %d traces, %.2f ms%s"), Checked, Ways.Num(), SearchTraces, SearchSeconds * 1000.0,
		Refused ? *FString::Printf(TEXT("; nearest it cannot reach %.1f m away: %s"), Refused->Distance2D / 100.0f, *Refused->WhyNotWalk) : TEXT(""));
}

FString UDinoNavRecoveryComponent::DescribeWay(const FWayBack& Way) const
{
	return FString::Printf(TEXT("%s %.1f m %s %.1f m to %s"), DinoNavRecoveryRules::WayName(Way.Way), Way.Distance2D / 100.0f,
		Way.Rise >= 0.0f ? TEXT("up") : TEXT("down"), FMath::Abs(Way.Rise) / 100.0f, *Way.Point.ToCompactString());
}

void UDinoNavRecoveryComponent::StartNextAttempt()
{
	ADinoAIControllerBase* AI = GetController();
	ACharacter* Character = GetCharacter();
	const UCharacterMovementComponent* Movement = Character ? Character->GetCharacterMovement() : nullptr;
	if (!AI || !Character || !Movement)
	{
		SetState(EState::Inactive);
		return;
	}

	FWayBack Way;
	while (Attempts < MaxAttempts && TakeNextWay(Way))
	{
		++Attempts;
		const FVector From = Character->GetActorLocation();

		if (Way.Way == DinoNavRecoveryRules::EWay::Walk)
		{
			// Straight there, no pathfinding: it is off the navmesh, so there is none to use. Character
			// movement walks it over the real ground; the ground check above said it can.
			bIssuingMove = true;
			const EPathFollowingRequestResult::Type Result = AI->MoveToLocation(Way.Point, WalkAcceptance, /*bStopOnOverlap*/ false,
				/*bUsePathfinding*/ false, /*bProjectDestinationToNavigation*/ false, /*bCanStrafe*/ false, nullptr, /*bAllowPartialPath*/ true);
			bIssuingMove = false;
			if (Result == EPathFollowingRequestResult::Failed)
			{
				UE_LOG(LogDinoGame, Log, TEXT("%s could not start walking back to %s; trying the next way."), *Character->GetName(),
					*Way.Point.ToCompactString());
				continue;
			}

			Current = Way;
			AttemptStartedAt = LastProgressAt = Now();
			BestRemaining = FVector::Dist2D(From, Way.Point);
			WalkAllowance = DinoNavRecoveryRules::WalkAllowance(BestRemaining, Movement->GetMaxSpeed());
			SetState(EState::Walking);
			UE_LOG(LogDinoGame, Log, TEXT("%s walks back toward its navmesh: %s, from %s (attempt %d; %s)."), *Character->GetName(),
				*DescribeWay(Way), *From.ToCompactString(), Attempts, *DescribeSearch());
			return;
		}

		// A leap: the pounce's own planner and arc, aimed at the point instead of a player.
		FDinoLeapAbility Leap;
		const UDinoAttackComponent* Attack = AI->GetAttackComponent();
		const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
		if (!Attack || !Attack->GetLeapAbility(Leap) || !Capsule)
		{
			continue;
		}
		FDinoPounceRequest Request;
		Request.Start = From;
		Request.Direction = (Way.Point - From).GetSafeNormal2D();
		Request.Distance = FVector::Dist2D(From, Way.Point);
		Request.CapsuleRadius = Capsule->GetScaledCapsuleRadius();
		Request.CapsuleHalfHeight = Capsule->GetScaledCapsuleHalfHeight();
		Request.MaxClimb = DinoPounceTuning::MaxClimb();
		Request.MaxDrop = DinoPounceTuning::MaxDrop();
		Request.WalkableFloorZ = Movement->GetWalkableFloorZ();
		Request.Clearances = DinoPounceRules::ClearancesToTry(Leap.ArcHeight, DinoPounceTuning::ArcStep(),
			FMath::Max(Leap.ArcHeight, DinoPounceTuning::MaxArcHeight()));
		DinoPounce::InitCollision(Capsule, Request);

		const FDinoPouncePlan Plan = DinoPounce::Plan(GetWorld(), Request);
		LastLeapPlan = Plan;
		if (!Plan.bOk || Request.Direction.IsNearlyZero())
		{
			UE_LOG(LogDinoGame, Log, TEXT("%s cannot leap back to %s: %s %s; trying the next way."), *Character->GetName(),
				*Way.Point.ToCompactString(), *Plan.Reason, *Plan.DescribeCost());
			continue;
		}

		// Turned to face it first: a leap sideways would read as being thrown.
		AI->StopMovement();
		Character->SetActorRotation(FRotator(0.0f, Request.Direction.Rotation().Yaw, 0.0f));
		LeapDuration = DinoPounceRules::Duration(Plan.ArcLength, Leap.Speed, DinoPounceRules::MinAirSeconds, DinoPounceRules::MaxAirSeconds);
		LeapMotionId = DinoPounce::Launch(*Character, Plan, LeapDuration, TEXT("DinoLeapBack"), /*bKeepMomentum*/ true);
		if (LeapMotionId == 0)
		{
			continue;
		}

		Current = Way;
		AttemptStartedAt = Now();
		SetState(EState::Leaping);
		UE_LOG(LogDinoGame, Log, TEXT("%s leaps back toward its navmesh: %s, from %s, %.2f s in the air %s (attempt %d; %s)."),
			*Character->GetName(), *Plan.DescribeArc(), *From.ToCompactString(), LeapDuration, *Plan.DescribeCost(), Attempts, *DescribeSearch());
		return;
	}

	// Nothing left to try. An Error once per stranding - the log checker then fails the session,
	// since a creature that cannot get back is a level or recovery problem - and quiet retries.
	SetState(EState::Stranded);
	RetryAt = Now() + RetrySeconds;
	const FString Summary = FString::Printf(TEXT("%d attempt(s); it is %s; %s"), Attempts, *DescribeFooting(), *DescribeSearch());
	if (!bReportedStranded)
	{
		bReportedStranded = true;
		UE_LOG(LogDinoGame, Error, TEXT("%s is stranded off its navmesh, %.1f s after leaving it at %s: %s. It looks again every %.0f s; until then only an attack moves it."),
			*Character->GetName(), Now() - EpisodeStartedAt, *EpisodeStartedFrom.ToCompactString(), *Summary, RetrySeconds);
	}
	else
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s is still stranded: %s."), *Character->GetName(), *Summary);
	}
}

void UDinoNavRecoveryComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!IsRecovering())
	{
		SetComponentTickEnabled(false);
		return;
	}
	if (!GetCharacter())
	{
		Cancel(TEXT("it has no body"));
		return;
	}

	// An attack started this frame (a raptor in reach pounces from where it stands) stopped the walk.
	// Yield now, or the walk would see its move over and start the next one under the windup.
	const ADinoAIControllerBase* AI = GetController();
	if (AI && AI->IsEngagedInAttack())
	{
		Cancel(TEXT("an attack began; checked again when it ends"));
		return;
	}

	switch (State)
	{
	case EState::Walking:
		TickWalk();
		break;

	case EState::Leaping:
		TickLeap();
		break;

	case EState::Stranded:
	{
		const UCharacterMovementComponent* Movement = GetCharacter()->GetCharacterMovement();
		if (Movement && Movement->IsMovingOnGround() && IsOnNavmesh())
		{
			Finish();	// slid, was pushed, or pounced back on
		}
		else if (Now() >= RetryAt && Movement && Movement->IsMovingOnGround())
		{
			// A fresh look, from wherever it is now; the attempt count starts over for it.
			Attempts = 0;
			FindWaysBack();
			StartNextAttempt();
		}
		break;
	}

	default:
		break;
	}
}

void UDinoNavRecoveryComponent::TickWalk()
{
	ADinoAIControllerBase* AI = GetController();
	const ACharacter* Character = GetCharacter();
	if (!AI || !Character)
	{
		return;
	}

	// Back on: done the moment pathfinding can start, wherever along the walk that is.
	if (IsOnNavmesh())
	{
		Finish();
		return;
	}

	const float Remaining = FVector::Dist2D(Character->GetActorLocation(), Current.Point);
	if (Remaining < BestRemaining - WalkProgressStep)
	{
		BestRemaining = Remaining;
		LastProgressAt = Now();
	}

	const bool bMoveOver = AI->GetMoveStatus() == EPathFollowingStatus::Idle;
	if (bMoveOver || DinoNavRecoveryRules::WalkHasStalled(Now(), AttemptStartedAt, LastProgressAt, WalkPatienceSeconds, WalkAllowance))
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s's walk back to %s %s %.1f m short, %s; trying the next way."),
			*Character->GetName(), *Current.Point.ToCompactString(),
			bMoveOver ? TEXT("ended") : TEXT("stopped getting closer"), Remaining / 100.0f, *DescribeFooting());
		AI->StopMovement();
		StartNextAttempt();
	}
}

void UDinoNavRecoveryComponent::TickLeap()
{
	const ACharacter* Character = GetCharacter();
	const UCharacterMovementComponent* Movement = Character ? Character->GetCharacterMovement() : nullptr;
	if (!Movement)
	{
		return;
	}

	// Down - the first frames of a leap are still on the ground it left, hence the half - or overdue.
	const double InAir = Now() - AttemptStartedAt;
	const bool bLanded = Movement->IsMovingOnGround() && InAir > LeapDuration * 0.5f;
	if (!bLanded && InAir < LeapDuration + LeapOverrunSeconds)
	{
		return;
	}

	StopLeapMotion();
	if (IsOnNavmesh())
	{
		Finish();
		return;
	}

	// Somewhere new, so the ways back found before no longer apply: look again from here.
	UE_LOG(LogDinoGame, Log, TEXT("%s's leap back %s at %s, still off its navmesh; looking again from there."),
		*Character->GetName(), bLanded ? TEXT("landed") : TEXT("was still in the air"), *Character->GetActorLocation().ToCompactString());
	FindWaysBack();
	StartNextAttempt();
}

void UDinoNavRecoveryComponent::Finish()
{
	const ACharacter* Character = GetCharacter();
	if (State == EState::Leaping)
	{
		StopLeapMotion();
	}
	else if (State == EState::Walking)
	{
		// Hands back a stopped creature: the chase, search or wander issues its own move next.
		if (ADinoAIControllerBase* AI = GetController())
		{
			AI->StopMovement();
		}
	}

	UE_LOG(LogDinoGame, Log, TEXT("%s is back on its navmesh at %s, %.1f s after leaving it at %s (%d attempt(s); last: %s)%s."),
		*GetNameSafe(Character), Character ? *Character->GetActorLocation().ToCompactString() : TEXT("?"),
		Now() - EpisodeStartedAt, *EpisodeStartedFrom.ToCompactString(), Attempts,
		Attempts > 0 ? *DescribeWay(Current) : TEXT("none - it got there by itself"),
		bReportedStranded ? TEXT(", no longer stranded") : TEXT(""));

	SetState(EState::Inactive);
	OffSince = -1.0;
}

void UDinoNavRecoveryComponent::StopLeapMotion()
{
	ACharacter* Character = GetCharacter();
	UCharacterMovementComponent* Movement = Character ? Character->GetCharacterMovement() : nullptr;
	if (Movement && LeapMotionId != 0)
	{
		// Landed: without this the arc's remaining time pushes it along the ground.
		Movement->RemoveRootMotionSourceByID(LeapMotionId);
		if (Movement->IsMovingOnGround())
		{
			Movement->StopMovementImmediately();
		}
	}
	LeapMotionId = 0;
}

void UDinoNavRecoveryComponent::SetState(EState NewState)
{
	State = NewState;
	SetComponentTickEnabled(NewState != EState::Inactive);
}

FString UDinoNavRecoveryComponent::Describe() const
{
	const double Elapsed = Now() - EpisodeStartedAt;
	switch (State)
	{
	case EState::Walking:
	{
		const ACharacter* Character = GetCharacter();
		return FString::Printf(TEXT("off navmesh %.1fs: walking back, %.1f m to go (attempt %d)"), Elapsed,
			Character ? FVector::Dist2D(Character->GetActorLocation(), Current.Point) / 100.0f : 0.0f, Attempts);
	}
	case EState::Leaping:
		return FString::Printf(TEXT("off navmesh %.1fs: leaping back (attempt %d)"), Elapsed, Attempts);
	case EState::Stranded:
		return FString::Printf(TEXT("off navmesh %.1fs: STRANDED, looks again in %.1fs"), Elapsed, FMath::Max(0.0, RetryAt - Now()));
	default:
		return FString();
	}
}

FString UDinoNavRecoveryComponent::DescribeFooting() const
{
	const ADinoAIControllerBase* AI = GetController();
	const ACharacter* Character = GetCharacter();
	if (!AI || !Character)
	{
		return TEXT("without a body");
	}

	const FVector Feet = AI->GetNavAgentLocation();
	const UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
	const ANavigationData* NavData = AI->GetCreatureNavData();
	FString Navmesh = TEXT("with no navmesh to judge by");
	FNavLocation Projected;
	if (Nav && NavData)
	{
		Navmesh = Nav->ProjectPointToNavigation(Feet, Projected, INVALID_NAVEXTENT, NavData)
			? FString::Printf(TEXT("on its navmesh (%.2f m across, %+.2f m up from its feet)"), FVector::Dist2D(Feet, Projected.Location) / 100.0f,
				(Projected.Location.Z - Feet.Z) / 100.0f)
			: FString(TEXT("off its navmesh"));
	}

	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	const bool bOnGround = Movement && Movement->IsMovingOnGround();
	return FString::Printf(TEXT("at %s, %s, %s"), *Character->GetActorLocation().ToCompactString(), *Navmesh,
		bOnGround ? *FString::Printf(TEXT("on ground sloping %.0f deg"), DinoPounceRules::SlopeDegrees(Movement->CurrentFloor.HitResult.ImpactNormal))
		: TEXT("in the air"));
}

bool UDinoNavRecoveryComponent::CheckOnNavmesh(FString& OutDetail) const
{
	if (State == EState::Stranded)
	{
		OutDetail = FString::Printf(TEXT("STRANDED off its navmesh at %s for %.0f s (left it at %s)"),
			GetCharacter() ? *GetCharacter()->GetActorLocation().ToCompactString() : TEXT("?"), Now() - EpisodeStartedAt,
			*EpisodeStartedFrom.ToCompactString());
		return false;
	}
	if (IsRecovering())
	{
		OutDetail = Describe();
		return Now() - EpisodeStartedAt <= SlowRecoverySeconds;
	}
	if (IsOnNavmesh())
	{
		OutDetail = TEXT("on its navmesh");
		return true;
	}
	OutDetail = OffSince >= 0.0
		? FString::Printf(TEXT("off its navmesh for %.1f s; acts after %.1f s on the ground"), Now() - OffSince, GraceSeconds)
		: FString(TEXT("off its navmesh, in the air or mid-attack; checked when that ends"));
	return true;
}

void UDinoNavRecoveryComponent::DrawDebug(const UWorld* World, float Lifetime) const
{
	const ACharacter* Character = GetCharacter();
	if (!World || !Character || !IsRecovering())
	{
		return;
	}

	for (const FWayBack& Way : Ways)
	{
		const FColor Colour = !Way.bChecked ? FColor(130, 130, 130)	// not needed: something cheaper was found
			: Way.Way == DinoNavRecoveryRules::EWay::Walk ? FColor::Green
			: Way.Way == DinoNavRecoveryRules::EWay::Jump ? FColor::Yellow : FColor(200, 60, 60);
		DrawDebugSphere(World, Way.Point, 15.0f, 6, Colour, false, Lifetime, 0, 1.0f);
	}
	if (State == EState::Walking || State == EState::Leaping)
	{
		DrawDebugLine(World, Character->GetActorLocation(), Current.Point, FColor::Cyan, false, Lifetime, 0, 3.0f);
		DrawDebugSphere(World, Current.Point, 40.0f, 10, FColor::Cyan, false, Lifetime, 0, 2.0f);
	}
	if (State == EState::Leaping)
	{
		DinoPounce::DrawPlan(World, LastLeapPlan, Lifetime);
	}
}
