#include "AI/DinoPounce.h"

#include "AI/DinoPounceRules.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"

// --- The flight --------------------------------------------------------------------------------

FDinoRootMotionSource_Arc::FDinoRootMotionSource_Arc()
{
	// As the engine's jump: no shortened last tick (it would cut the speed it ends with), and
	// any upward push lifts it off the ground into falling rather than being held on the floor.
	Settings.SetFlag(ERootMotionSourceSettingsFlags::DisablePartialEndTick);
	Settings.SetFlag(ERootMotionSourceSettingsFlags::UseSensitiveLiftoffCheck);
}

FRootMotionSource* FDinoRootMotionSource_Arc::Clone() const
{
	return new FDinoRootMotionSource_Arc(*this);
}

bool FDinoRootMotionSource_Arc::Matches(const FRootMotionSource* Other) const
{
	if (!FRootMotionSource::Matches(Other))
	{
		return false;
	}
	// Same script struct, checked above.
	const FDinoRootMotionSource_Arc* OtherArc = static_cast<const FDinoRootMotionSource_Arc*>(Other);
	return FVector::PointsAreNear(StartLocation, OtherArc->StartLocation, 0.1f)
		&& FVector::PointsAreNear(EndLocation, OtherArc->EndLocation, 0.1f)
		&& FMath::IsNearlyEqual(Bump, OtherArc->Bump, 0.1f);
}

bool FDinoRootMotionSource_Arc::MatchesAndHasSameState(const FRootMotionSource* Other) const
{
	// No state beyond the time, which the base compares.
	return FRootMotionSource::MatchesAndHasSameState(Other);
}

bool FDinoRootMotionSource_Arc::UpdateStateFrom(const FRootMotionSource* SourceToTakeStateFrom, bool bMarkForSimulatedCatchup)
{
	return FRootMotionSource::UpdateStateFrom(SourceToTakeStateFrom, bMarkForSimulatedCatchup);
}

FVector FDinoRootMotionSource_Arc::VelocityBetween(float FromSeconds, float ToSeconds, float TickSeconds) const
{
	if (Duration <= UE_SMALL_NUMBER || TickSeconds <= UE_SMALL_NUMBER)
	{
		return FVector::ZeroVector;
	}
	float From = FromSeconds / Duration;
	float To = ToSeconds / Duration;

	// Past the end, keep giving the last stretch's velocity - the engine's jump does the same - so
	// what it carries on with is the arc's direction at landing, not something extrapolated.
	if (To > 1.0f)
	{
		const float Over = To - 1.0f;
		To -= Over;
		From -= Over;
	}
	return (DinoPounceRules::PointAt(StartLocation, EndLocation, Bump, To)
		- DinoPounceRules::PointAt(StartLocation, EndLocation, Bump, From)) / TickSeconds;
}

void FDinoRootMotionSource_Arc::PrepareRootMotion(float SimulationTime, float MovementTickTime,
	const ACharacter& /*Character*/, const UCharacterMovementComponent& /*MoveComponent*/)
{
	RootMotionParams.Clear();
	if (SimulationTime > UE_SMALL_NUMBER)
	{
		RootMotionParams.Set(FTransform(VelocityBetween(GetTime(), GetTime() + SimulationTime, MovementTickTime)));
	}
	SetTime(GetTime() + SimulationTime);
}

bool FDinoRootMotionSource_Arc::NetSerialize(FArchive& Ar, UPackageMap* Map, bool& bOutSuccess)
{
	if (!FRootMotionSource::NetSerialize(Ar, Map, bOutSuccess))
	{
		return false;
	}
	Ar << StartLocation;
	Ar << EndLocation;
	Ar << Bump;
	bOutSuccess = true;
	return true;
}

UScriptStruct* FDinoRootMotionSource_Arc::GetScriptStruct() const
{
	return FDinoRootMotionSource_Arc::StaticStruct();
}

FString FDinoRootMotionSource_Arc::ToSimpleString() const
{
	return FString::Printf(TEXT("[ID:%u]FDinoRootMotionSource_Arc %s"), LocalID, *InstanceName.GetPlainNameString());
}

// --- The plan ----------------------------------------------------------------------------------

namespace
{
	/** The capsule swept is this much smaller all round, so grazing a surface is not a collision. */
	constexpr float SweepShrink = 5.0f;

	/** Roughly how far apart (cm) the arc is sampled. */
	constexpr float SampleSpacing = 50.0f;
	constexpr int32 MinSamples = 6;
	constexpr int32 MaxSamples = 32;

	FString DescribeHit(const FHitResult& Hit)
	{
		const AActor* Actor = Hit.GetActor();
		const UPrimitiveComponent* Component = Hit.GetComponent();
		return FString::Printf(TEXT("%s (%s)"), Actor ? *Actor->GetName() : TEXT("?"), Component ? *Component->GetName() : TEXT("?"));
	}
}

FString FDinoPouncePlan::DescribeArc() const
{
	const FVector Flat = Landing - Start;
	return FString::Printf(TEXT("%.1f m ahead, %s %.1f m, peaking %.1f m above the higher end (height %d of %d), onto ground sloping %.0f deg%s"),
		Flat.Size2D() / 100.0f, Flat.Z >= 0.0f ? TEXT("up") : TEXT("down"), FMath::Abs(Flat.Z) / 100.0f,
		Clearance / 100.0f, Tries.Num(), HeightsAvailable, LandingSlopeDegrees,
		bLandingWalkable ? TEXT("") : TEXT(" - too steep to stand on, it will slide"));
}

FString FDinoPouncePlan::DescribeCost() const
{
	return FString::Printf(TEXT("(%d sweeps, %.2f ms)"), Sweeps, Milliseconds);
}

void DinoPounce::InitCollision(const UPrimitiveComponent* Capsule, FDinoPounceRequest& Request)
{
	if (!Capsule)
	{
		return;
	}
	Request.Channel = Capsule->GetCollisionObjectType();
	Request.QueryParams = FCollisionQueryParams(SCENE_QUERY_STAT(DinoPounce), false, Capsule->GetOwner());
	Capsule->InitSweepCollisionParams(Request.QueryParams, Request.ResponseParams);

	// Players and creatures move: where they stand now says nothing about where they will be. The
	// flight's own sweep stops at whoever is actually in the way.
	Request.ResponseParams.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
}

FDinoPouncePlan DinoPounce::Plan(const UWorld* World, const FDinoPounceRequest& Request)
{
	FDinoPouncePlan Plan;
	Plan.Start = Request.Start;
	Plan.HeightsAvailable = Request.Clearances.Num();
	const double StartedAt = FPlatformTime::Seconds();
	ON_SCOPE_EXIT { Plan.Milliseconds = (FPlatformTime::Seconds() - StartedAt) * 1000.0; };

	if (!World)
	{
		Plan.Reason = Plan.ReasonKey = TEXT("no world");
		return Plan;
	}

	const float Radius = FMath::Max(Request.CapsuleRadius - SweepShrink, 1.0f);
	const float HalfHeight = FMath::Max(Request.CapsuleHalfHeight - SweepShrink, Radius);
	const FCollisionShape Shape = FCollisionShape::MakeCapsule(Radius, HalfHeight);
	const FVector Direction = Request.Direction.GetSafeNormal2D();

	// Ground first: straight down through the landing spot, from as high as it may climb to as low
	// as it may drop. The first thing the capsule rests on is where it lands.
	const FVector Above = Request.Start + Direction * Request.Distance;
	const FVector Top(Above.X, Above.Y, Request.Start.Z + Request.MaxClimb);
	const FVector Bottom(Above.X, Above.Y, Request.Start.Z - Request.MaxDrop);
	FHitResult Ground;
	++Plan.Sweeps;
	const bool bGround = World->SweepSingleByChannel(Ground, Top, Bottom, FQuat::Identity, Request.Channel, Shape,
		Request.QueryParams, Request.ResponseParams);
	if (bGround && Ground.bStartPenetrating)
	{
		Plan.ReasonKey = TEXT("no room");
		Plan.Reason = FString::Printf(TEXT("no room to land %.1f m ahead: %s is there even %.1f m up"),
			Request.Distance / 100.0f, *DescribeHit(Ground), Request.MaxClimb / 100.0f);
		return Plan;
	}
	if (!bGround)
	{
		Plan.ReasonKey = TEXT("no ground");
		Plan.Reason = FString::Printf(TEXT("no ground to land on %.1f m ahead, from %.1f m up to %.1f m down"),
			Request.Distance / 100.0f, Request.MaxClimb / 100.0f, Request.MaxDrop / 100.0f);
		return Plan;
	}
	// The swept capsule is smaller; the real one stands that much higher, just off the ground.
	Plan.Landing = Ground.Location + FVector(0.0f, 0.0f, Request.CapsuleHalfHeight - HalfHeight + 2.0f);

	// Not a reason to refuse - the slide is part of the jump - but logged: a pounce onto ground too
	// steep for the creature is also ground too steep for the navmesh, and where strandings start.
	Plan.LandingSlopeDegrees = DinoPounceRules::SlopeDegrees(Ground.ImpactNormal);
	Plan.bLandingWalkable = Ground.ImpactNormal.Z >= Request.WalkableFloorZ;
	const float Rise = Plan.Landing.Z - Request.Start.Z;

	// Then the flight, at each clearance in turn: the capsule swept from sample to sample.
	for (const float Clearance : Request.Clearances)
	{
		FDinoPounceArcTry& Try = Plan.Tries.AddDefaulted_GetRef();
		Try.Clearance = Clearance;
		Try.Bump = DinoPounceRules::BumpFor(Rise, Clearance);

		const float RoughLength = FVector::Dist(Request.Start, Plan.Landing) + 2.0f * Try.Bump;
		const int32 Samples = FMath::Clamp(FMath::CeilToInt(RoughLength / SampleSpacing), MinSamples, MaxSamples);

		float Length = 0.0f;
		FVector Previous = Request.Start;
		for (int32 Index = 1; Index <= Samples; ++Index)
		{
			const FVector Next = DinoPounceRules::PointAt(Request.Start, Plan.Landing, Try.Bump, static_cast<float>(Index) / Samples);
			Length += FVector::Dist(Previous, Next);

			FHitResult Hit;
			++Plan.Sweeps;
			if (World->SweepSingleByChannel(Hit, Previous, Next, FQuat::Identity, Request.Channel, Shape,
				Request.QueryParams, Request.ResponseParams))
			{
				const float Fraction = (Index - 1 + (Hit.bStartPenetrating ? 0.0f : Hit.Time)) / Samples;
				if (!DinoPounceRules::IsTakeoffOrLandingGround(Fraction, Hit.ImpactNormal.Z))
				{
					Try.BlockedAt = Fraction;
					Try.BlockedBy = DescribeHit(Hit);
					break;
				}
			}
			Previous = Next;
		}

		if (Try.BlockedAt >= 1.0f)
		{
			Plan.bOk = true;
			Plan.Bump = Try.Bump;
			Plan.Clearance = Clearance;
			Plan.ArcLength = Length;
			return Plan;
		}
	}

	const FDinoPounceArcTry* Lowest = Plan.Tries.Num() > 0 ? &Plan.Tries[0] : nullptr;
	const FDinoPounceArcTry* Highest = Plan.Tries.Num() > 0 ? &Plan.Tries.Last() : nullptr;
	Plan.ReasonKey = TEXT("blocked");
	Plan.Reason = Lowest && Highest
		? FString::Printf(TEXT("arc blocked at every height up to %.1f m: by %s %.0f%% of the way at the lowest, %s %.0f%% at the highest"),
			Highest->Clearance / 100.0f, *Lowest->BlockedBy, Lowest->BlockedAt * 100.0f, *Highest->BlockedBy, Highest->BlockedAt * 100.0f)
		: TEXT("no arc heights to try");
	return Plan;
}

uint16 DinoPounce::Launch(ACharacter& Character, const FDinoPouncePlan& Plan, float Duration, FName InstanceName, bool bKeepMomentum)
{
	UCharacterMovementComponent* Movement = Character.GetCharacterMovement();
	if (!Movement || !Plan.bOk)
	{
		return 0;
	}

	// The arc's own root motion: it starts going up, so it lifts into falling by itself and lands
	// through the ordinary falling code, swept through collision all the way.
	TSharedPtr<FDinoRootMotionSource_Arc> Arc = MakeShared<FDinoRootMotionSource_Arc>();
	Arc->InstanceName = InstanceName;
	Arc->Duration = Duration;
	Arc->StartLocation = Plan.Start;
	Arc->EndLocation = Plan.Landing;
	Arc->Bump = Plan.Bump;
	Arc->AccumulateMode = ERootMotionAccumulateMode::Override;
	Arc->Priority = 500;

	// The engine's default, MaintainLastRootMotionVelocity, is the momentum: still in the air when the
	// arc ends, it carries on. Without it, it stops dead and drops the rest of the way.
	if (bKeepMomentum)
	{
		Arc->FinishVelocityParams.Mode = ERootMotionFinishVelocityMode::MaintainLastRootMotionVelocity;
	}
	else
	{
		Arc->FinishVelocityParams.Mode = ERootMotionFinishVelocityMode::SetVelocity;
		Arc->FinishVelocityParams.SetVelocity = FVector::ZeroVector;
	}
	return Movement->ApplyRootMotionSource(Arc);
}

void DinoPounce::DrawPlan(const UWorld* World, const FDinoPouncePlan& Plan, float Lifetime)
{
	if (!World || Plan.Tries.IsEmpty())
	{
		return;
	}
	const float Rise = Plan.Landing.Z - Plan.Start.Z;
	for (const FDinoPounceArcTry& Try : Plan.Tries)
	{
		constexpr int32 Segments = 16;
		FVector Previous = Plan.Start;
		for (int32 Index = 1; Index <= Segments; ++Index)
		{
			const float Fraction = static_cast<float>(Index) / Segments;
			const FVector Next = DinoPounceRules::PointAt(Plan.Start, Plan.Landing, DinoPounceRules::BumpFor(Rise, Try.Clearance), Fraction);
			const FColor Colour = Fraction <= Try.BlockedAt + 0.5f / Segments ? FColor::Green : FColor::Red;
			DrawDebugLine(World, Previous, Next, Colour, false, Lifetime, 0, 2.0f);
			Previous = Next;
		}
	}
	DrawDebugSphere(World, Plan.Landing, 30.0f, 8, Plan.bOk ? FColor::Green : FColor::Red, false, Lifetime, 0, 2.0f);
}
