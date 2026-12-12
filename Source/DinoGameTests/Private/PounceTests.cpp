#include "AI/DinoPounce.h"
#include "AI/DinoPounceRules.h"
#include "Components/StaticMeshComponent.h"
#include "DinoTestWorld.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Misc/AutomationTest.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags DinoTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;

	/** The arc's highest point, sampled finely. */
	float PeakOf(const FVector& Start, const FVector& End, float Bump, float* OutFraction = nullptr)
	{
		float Peak = -TNumericLimits<float>::Max();
		for (int32 Index = 0; Index <= 1000; ++Index)
		{
			const float Fraction = Index / 1000.0f;
			const float Z = DinoPounceRules::PointAt(Start, End, Bump, Fraction).Z;
			if (Z > Peak)
			{
				Peak = Z;
				if (OutFraction)
				{
					*OutFraction = Fraction;
				}
			}
		}
		return Peak;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoPounceArcTest, "DinoGame.Pounce.Arc", DinoTestFlags)
bool FDinoPounceArcTest::RunTest(const FString& Parameters)
{
	using namespace DinoPounceRules;
	const FVector Start(0.0f, 0.0f, 100.0f);

	// Rise (landing minus take-off), clearance: the peak lands Clearance above the higher end,
	// somewhere between the two, and the arc always leaves the ground going up.
	struct FCase { float Rise; float Clearance; const TCHAR* Why; };
	const FCase Cases[] = {
		{ 0.0f, 90.0f, TEXT("level") },
		{ 250.0f, 90.0f, TEXT("up onto a ledge at the climb limit") },
		{ -500.0f, 90.0f, TEXT("down a slope") },
		{ -600.0f, 290.0f, TEXT("down, at the highest clearance") },
		{ 100.0f, 1.0f, TEXT("barely any clearance") },
	};
	for (const FCase& Case : Cases)
	{
		const FVector End = Start + FVector(500.0f, 0.0f, Case.Rise);
		const float Bump = BumpFor(Case.Rise, Case.Clearance);
		TestTrue(FString::Printf(TEXT("%s: starts where it took off"), Case.Why), PointAt(Start, End, Bump, 0.0f).Equals(Start, 0.01f));
		TestTrue(FString::Printf(TEXT("%s: ends where it lands"), Case.Why), PointAt(Start, End, Bump, 1.0f).Equals(End, 0.01f));

		float PeakFraction = 0.0f;
		const float Peak = PeakOf(Start, End, Bump, &PeakFraction);
		TestEqual(FString::Printf(TEXT("%s: peaks the clearance above the higher end"), Case.Why),
			Peak, static_cast<float>(FMath::Max(Start.Z, End.Z)) + Case.Clearance, 1.0f);
		TestTrue(FString::Printf(TEXT("%s: the peak is between the ends (%.2f)"), Case.Why, PeakFraction), PeakFraction > 0.0f && PeakFraction < 1.0f);
		TestTrue(FString::Printf(TEXT("%s: leaves the ground going up"), Case.Why), PointAt(Start, End, Bump, 0.01f).Z > Start.Z);
	}
	TestEqual(TEXT("a level pounce's bump is its clearance"), BumpFor(0.0f, 90.0f), 90.0f, 0.01f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoPounceAimTest, "DinoGame.Pounce.Aim", DinoTestFlags)
bool FDinoPounceAimTest::RunTest(const FString& Parameters)
{
	using namespace DinoPounceRules;

	// Target's distance along the facing, jaw reach, shortest, longest.
	TestEqual(TEXT("the body lands short of the target by the jaws' reach"), LandingDistance(560.0f, 160.0f, 150.0f, 600.0f), 400.0f);
	TestEqual(TEXT("a target further than a pounce: full length, and it falls short"), LandingDistance(2000.0f, 160.0f, 150.0f, 600.0f), 600.0f);
	TestEqual(TEXT("a target right in front: still a hop"), LandingDistance(200.0f, 160.0f, 150.0f, 600.0f), 150.0f);
	TestEqual(TEXT("sidestepped behind its facing: a hop forward, where they were"), LandingDistance(-300.0f, 160.0f, 150.0f, 600.0f), 150.0f);
	TestEqual(TEXT("a longest pounce shorter than a hop: the hop"), LandingDistance(2000.0f, 160.0f, 150.0f, 100.0f), 150.0f);

	TestTrue(TEXT("clearances 0.9, 1.9, 2.9 m"), ClearancesToTry(90.0f, 100.0f, 300.0f) == TArray<float>({ 90.0f, 190.0f, 290.0f }));
	TestTrue(TEXT("no step: only the base"), ClearancesToTry(90.0f, 0.0f, 300.0f) == TArray<float>({ 90.0f }));
	TestTrue(TEXT("max below the base: only the base"), ClearancesToTry(90.0f, 100.0f, 50.0f) == TArray<float>({ 90.0f }));

	// A full pounce (6 m in 0.45 s) keeps its timing; others take their length at that speed.
	const float Speed = 600.0f / 0.45f;
	TestEqual(TEXT("full length: as before"), Duration(600.0f, Speed, 0.2f, 1.5f), 0.45f, 0.001f);
	TestEqual(TEXT("a hop: never instant"), Duration(100.0f, Speed, 0.2f, 1.5f), 0.2f, 0.001f);
	TestEqual(TEXT("a long drop: capped"), Duration(5000.0f, Speed, 0.2f, 1.5f), 1.5f, 0.001f);

	// Where along the arc, how much the surface faces up.
	TestTrue(TEXT("floor under the take-off: ignored"), IsTakeoffOrLandingGround(0.05f, 1.0f));
	TestTrue(TEXT("slope it lands on: ignored"), IsTakeoffOrLandingGround(0.9f, 0.6f));
	TestFalse(TEXT("ground in the middle of the arc (a hump): in the way"), IsTakeoffOrLandingGround(0.5f, 1.0f));
	TestFalse(TEXT("a wall at the take-off: in the way"), IsTakeoffOrLandingGround(0.05f, 0.0f));
	TestFalse(TEXT("an overhang near the landing: in the way"), IsTakeoffOrLandingGround(0.9f, -1.0f));

	// Now, checked at, target moved, self moved.
	TestFalse(TEXT("refused a moment ago, nothing moved: not yet"), ShouldRecheck(10.2, 10.0, 0.0f, 0.0f));
	TestTrue(TEXT("half a second on: again"), ShouldRecheck(10.5, 10.0, 0.0f, 0.0f));
	TestTrue(TEXT("the target moved a metre: again at once"), ShouldRecheck(10.1, 10.0, 150.0f, 0.0f));
	TestTrue(TEXT("it moved itself: again at once"), ShouldRecheck(10.1, 10.0, 0.0f, 150.0f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoPounceFlightTest, "DinoGame.Pounce.FlightAndMomentum", DinoTestFlags)
bool FDinoPounceFlightTest::RunTest(const FString& Parameters)
{
	FDinoRootMotionSource_Arc Arc;
	Arc.Duration = 0.5f;
	Arc.StartLocation = FVector(0.0f, 0.0f, 100.0f);
	Arc.EndLocation = FVector(600.0f, 0.0f, -100.0f);
	Arc.Bump = DinoPounceRules::BumpFor(-200.0f, 90.0f);

	// Flown tick by tick, it arrives exactly where it was aimed.
	constexpr float Tick = 1.0f / 60.0f;
	FVector Position = Arc.StartLocation;
	float Time = 0.0f;
	for (; Time + Tick <= Arc.Duration + 0.0001f; Time += Tick)
	{
		Position += Arc.VelocityBetween(Time, Time + Tick, Tick) * Tick;
	}
	TestTrue(FString::Printf(TEXT("lands where aimed (%s)"), *Position.ToCompactString()), Position.Equals(Arc.EndLocation, 1.0f));

	// Momentum: what it gives past its end is the arc's last stretch - ahead and downward - not zero.
	const FVector Last = Arc.VelocityBetween(Arc.Duration - Tick, Arc.Duration, Tick);
	const FVector After = Arc.VelocityBetween(Arc.Duration + Tick, Arc.Duration + 2.0f * Tick, Tick);
	TestTrue(TEXT("past its end it keeps the last velocity"), After.Equals(Last, 0.1f));
	TestTrue(TEXT("...still going forward"), After.X > 500.0f);
	TestTrue(TEXT("...and coming down"), After.Z < 0.0f);

	// Replication: the three values a client rebuilds the arc from survive the trip.
	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes);
	bool bOk = false;
	Arc.NetSerialize(Writer, nullptr, bOk);
	TestTrue(TEXT("serialized"), bOk);
	FDinoRootMotionSource_Arc Received;
	FMemoryReader Reader(Bytes);
	Received.NetSerialize(Reader, nullptr, bOk);
	TestTrue(TEXT("deserialized"), bOk);
	TestTrue(TEXT("the client flies the same arc"), Received.Matches(&Arc) && Received.StartLocation == Arc.StartLocation
		&& Received.EndLocation == Arc.EndLocation && Received.Bump == Arc.Bump && Received.Duration == Arc.Duration);
	return true;
}

namespace
{
	/** A box of solid world at Centre, Size across (cm), like level geometry. */
	AStaticMeshActor* SpawnBox(UWorld* World, const FVector& Centre, const FVector& Size)
	{
		UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		AStaticMeshActor* Box = World->SpawnActor<AStaticMeshActor>(Centre, FRotator::ZeroRotator);
		if (Box && Cube)
		{
			UStaticMeshComponent* Mesh = Box->GetStaticMeshComponent();
			Mesh->SetMobility(EComponentMobility::Movable);
			Mesh->SetStaticMesh(Cube);
			Mesh->SetWorldScale3D(Size / 100.0f);	// the engine cube is 1 m across, centred
			Mesh->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		}
		return Box;
	}

	/** A raptor-sized pounce from just above a floor whose top is at Z 0, along +X. */
	FDinoPounceRequest RaptorPounce(float Distance)
	{
		FDinoPounceRequest Request;
		Request.Start = FVector(0.0f, 0.0f, 102.0f);
		Request.Direction = FVector::ForwardVector;
		Request.Distance = Distance;
		Request.CapsuleRadius = 60.0f;
		Request.CapsuleHalfHeight = 100.0f;
		Request.MaxClimb = 250.0f;
		Request.MaxDrop = 600.0f;
		Request.Clearances = DinoPounceRules::ClearancesToTry(90.0f, 100.0f, 300.0f);
		Request.Channel = ECC_Pawn;
		Request.ResponseParams.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
		return Request;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoPouncePlanTest, "DinoGame.Pounce.PlanAgainstTheWorld", DinoTestFlags)
bool FDinoPouncePlanTest::RunTest(const FString& Parameters)
{
	const FVector Floor(4000.0f, 4000.0f, 100.0f);

	{
		FDinoTestWorld World;
		SpawnBox(World.Get(), FVector(0.0f, 0.0f, -50.0f), Floor);
		const FDinoPouncePlan Plan = DinoPounce::Plan(World.Get(), RaptorPounce(500.0f));
		TestTrue(FString::Printf(TEXT("open ground: pounces (%s)"), *Plan.Reason), Plan.bOk);
		TestEqual(TEXT("...at the lowest arc"), Plan.Tries.Num(), 1);
		TestEqual(TEXT("...landing on the floor, level"), static_cast<float>(Plan.Landing.Z), 102.0f, 5.0f);
		TestEqual(TEXT("...5 m ahead"), static_cast<float>(Plan.Landing.X), 500.0f, 1.0f);
		AddInfo(FString::Printf(TEXT("open ground costs %s"), *Plan.DescribeCost()));
	}
	{
		// Waist-high wall halfway: the lowest arc clips it, the next clears it.
		FDinoTestWorld World;
		SpawnBox(World.Get(), FVector(0.0f, 0.0f, -50.0f), Floor);
		SpawnBox(World.Get(), FVector(250.0f, 0.0f, 75.0f), FVector(40.0f, 1000.0f, 150.0f));
		const FDinoPouncePlan Plan = DinoPounce::Plan(World.Get(), RaptorPounce(500.0f));
		TestTrue(FString::Printf(TEXT("a low wall: pounces over it (%s)"), *Plan.Reason), Plan.bOk);
		TestTrue(FString::Printf(TEXT("...on a higher arc (%d tried)"), Plan.Tries.Num()), Plan.Tries.Num() >= 2);
		TestTrue(TEXT("...the lowest was blocked partway"), Plan.Tries.Num() > 0 && Plan.Tries[0].BlockedAt > 0.2f && Plan.Tries[0].BlockedAt < 0.8f);
		AddInfo(FString::Printf(TEXT("a low wall costs %s"), *Plan.DescribeCost()));
	}
	{
		// A wall too tall to clear at any height.
		FDinoTestWorld World;
		SpawnBox(World.Get(), FVector(0.0f, 0.0f, -50.0f), Floor);
		SpawnBox(World.Get(), FVector(250.0f, 0.0f, 400.0f), FVector(40.0f, 1000.0f, 800.0f));
		const FDinoPouncePlan Plan = DinoPounce::Plan(World.Get(), RaptorPounce(500.0f));
		TestFalse(TEXT("a tall wall: no pounce"), Plan.bOk);
		TestEqual(TEXT("...because it is blocked"), Plan.ReasonKey, FString(TEXT("blocked")));
		TestEqual(TEXT("...at every height"), Plan.Tries.Num(), 3);
		AddInfo(FString::Printf(TEXT("a tall wall costs %s: %s"), *Plan.DescribeCost(), *Plan.Reason));
	}
	{
		// A ledge 2 m up where it lands: up onto it.
		FDinoTestWorld World;
		SpawnBox(World.Get(), FVector(0.0f, 0.0f, -50.0f), Floor);
		SpawnBox(World.Get(), FVector(600.0f, 0.0f, 100.0f), FVector(400.0f, 1000.0f, 200.0f));
		const FDinoPouncePlan Plan = DinoPounce::Plan(World.Get(), RaptorPounce(500.0f));
		TestTrue(FString::Printf(TEXT("a 2 m ledge: pounces up onto it (%s)"), *Plan.Reason), Plan.bOk);
		TestEqual(TEXT("...landing on top"), static_cast<float>(Plan.Landing.Z), 302.0f, 5.0f);
	}
	{
		// A ledge 4 m up: past the climb limit.
		FDinoTestWorld World;
		SpawnBox(World.Get(), FVector(0.0f, 0.0f, -50.0f), Floor);
		SpawnBox(World.Get(), FVector(600.0f, 0.0f, 200.0f), FVector(400.0f, 1000.0f, 400.0f));
		const FDinoPouncePlan Plan = DinoPounce::Plan(World.Get(), RaptorPounce(500.0f));
		TestFalse(TEXT("a 4 m ledge: no pounce"), Plan.bOk);
		TestEqual(TEXT("...no room to land within its climb"), Plan.ReasonKey, FString(TEXT("no room")));
	}
	{
		// A drop of 4 m: down it, within MaxDrop.
		FDinoTestWorld World;
		SpawnBox(World.Get(), FVector(0.0f, 0.0f, -50.0f), FVector(600.0f, 1000.0f, 100.0f));
		SpawnBox(World.Get(), FVector(0.0f, 0.0f, -450.0f), Floor);
		const FDinoPouncePlan Plan = DinoPounce::Plan(World.Get(), RaptorPounce(500.0f));
		TestTrue(FString::Printf(TEXT("a 4 m drop: pounces down it (%s)"), *Plan.Reason), Plan.bOk);
		TestEqual(TEXT("...landing at the bottom"), static_cast<float>(Plan.Landing.Z), -298.0f, 5.0f);
	}
	{
		// Over a cliff: nothing within MaxDrop.
		FDinoTestWorld World;
		SpawnBox(World.Get(), FVector(0.0f, 0.0f, -50.0f), FVector(600.0f, 1000.0f, 100.0f));
		const FDinoPouncePlan Plan = DinoPounce::Plan(World.Get(), RaptorPounce(500.0f));
		TestFalse(TEXT("over a cliff: no pounce"), Plan.bOk);
		TestEqual(TEXT("...no ground"), Plan.ReasonKey, FString(TEXT("no ground")));
	}
	return true;
}

#endif
