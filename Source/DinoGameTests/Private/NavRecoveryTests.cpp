#include "AI/DinoNavRecoveryComponent.h"
#include "AI/DinoNavRecoveryRules.h"
#include "Components/StaticMeshComponent.h"
#include "DinoTestWorld.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags RecoveryTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;

	/** A raptor's limits: a 45 cm step, a 44 degree slope, a 6 m drop. */
	DinoNavRecoveryRules::FWalkLimits RaptorLimits()
	{
		DinoNavRecoveryRules::FWalkLimits Limits;
		Limits.MaxStepUp = 45.0f;
		Limits.MaxSlope = FMath::Tan(FMath::DegreesToRadians(44.0f));
		Limits.MaxDrop = 600.0f;
		return Limits;
	}

	/** Ground every 50 cm at these heights. */
	TArray<FVector2f> GroundEvery50(std::initializer_list<float> Heights)
	{
		TArray<FVector2f> Out;
		float Along = 0.0f;
		for (const float Height : Heights)
		{
			Out.Add(FVector2f(Along, Height));
			Along += 50.0f;
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNavRecoveryWalkTest, "DinoGame.NavRecovery.Walkable", RecoveryTestFlags)
bool FDinoNavRecoveryWalkTest::RunTest(const FString& Parameters)
{
	using namespace DinoNavRecoveryRules;
	const FWalkLimits Limits = RaptorLimits();

	TestTrue(TEXT("Level ground is walkable"), WhyNotWalkable(GroundEvery50({ 0, 0, 0, 0 }), Limits).IsEmpty());
	TestTrue(TEXT("A 40 cm step up is walkable"), WhyNotWalkable(GroundEvery50({ 0, 0, 40, 40 }), Limits).IsEmpty());
	TestTrue(TEXT("A 30 degree climb is walkable"), WhyNotWalkable(GroundEvery50({ 0, 29, 58, 87 }), Limits).IsEmpty());
	TestFalse(TEXT("A 60 degree climb is not"), WhyNotWalkable(GroundEvery50({ 0, 87, 174 }), Limits).IsEmpty());
	TestFalse(TEXT("A 1.5 m wall is not"), WhyNotWalkable(GroundEvery50({ 0, 0, 150, 150 }), Limits).IsEmpty());

	// Down is fine however steep - it slides or drops - but not off a cliff, nor into nothing.
	TestTrue(TEXT("A 60 degree slope down is walkable"), WhyNotWalkable(GroundEvery50({ 174, 87, 0 }), Limits).IsEmpty());
	TestTrue(TEXT("A 3 m drop is walkable"), WhyNotWalkable(GroundEvery50({ 0, 0, -300, -300 }), Limits).IsEmpty());
	TestFalse(TEXT("An 8 m drop is not"), WhyNotWalkable(GroundEvery50({ 0, 0, -800 }), Limits).IsEmpty());
	TestFalse(TEXT("No ground part of the way is not"), WhyNotWalkable(GroundEvery50({ 0, 0, NoGround }), Limits).IsEmpty());
	TestFalse(TEXT("No ground underfoot is not"), WhyNotWalkable(GroundEvery50({ NoGround }), Limits).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNavRecoveryChoiceTest, "DinoGame.NavRecovery.Choice", RecoveryTestFlags)
bool FDinoNavRecoveryChoiceTest::RunTest(const FString& Parameters)
{
	using namespace DinoNavRecoveryRules;

	// The question that started it: the nearest navmesh is up the slope. A slightly further point
	// it can walk down to wins; so does walking up a gentle rise over leaping up a steep one.
	const float NearUphillLeap = Cost(EWay::Jump, 200.0f, 150.0f);
	const float FurtherDownhillWalk = Cost(EWay::Walk, 500.0f, -200.0f);
	TestTrue(TEXT("Walking 5 m down beats leaping 2 m across and 1.5 m up"), FurtherDownhillWalk < NearUphillLeap);
	TestTrue(TEXT("Walking 3 m up 1 m beats leaping the same"), Cost(EWay::Walk, 300.0f, 100.0f) < Cost(EWay::Jump, 300.0f, 100.0f));
	TestTrue(TEXT("Down beats up over the same distance"), Cost(EWay::Walk, 300.0f, -100.0f) < Cost(EWay::Walk, 300.0f, 100.0f));
	TestTrue(TEXT("Nearer beats further on the level"), Cost(EWay::Walk, 200.0f, 0.0f) < Cost(EWay::Walk, 400.0f, 0.0f));
	TestTrue(TEXT("Anything beats no way"), Cost(EWay::Jump, 600.0f, 250.0f) < Cost(EWay::None, 10.0f, 0.0f));

	TestTrue(TEXT("A 3 m leap up 2 m is possible"), CanJump(300.0f, 200.0f, 150.0f, 600.0f, 250.0f, 600.0f));
	TestFalse(TEXT("Up 3 m is beyond its climb"), CanJump(300.0f, 300.0f, 150.0f, 600.0f, 250.0f, 600.0f));
	TestFalse(TEXT("8 m is beyond its reach"), CanJump(800.0f, 0.0f, 150.0f, 600.0f, 250.0f, 600.0f));
	TestFalse(TEXT("1 m is not a leap"), CanJump(100.0f, 50.0f, 150.0f, 600.0f, 250.0f, 600.0f));
	TestFalse(TEXT("Down 7 m is beyond its drop"), CanJump(400.0f, -700.0f, 150.0f, 600.0f, 250.0f, 600.0f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNavRecoverySearchTest, "DinoGame.NavRecovery.CheapestFirst", RecoveryTestFlags)
bool FDinoNavRecoverySearchTest::RunTest(const FString& Parameters)
{
	using namespace DinoNavRecoveryRules;
	struct FTestWay
	{
		float Cost = 0.0f;
		float RealCost = 0.0f;
		bool bChecked = false;
		bool bTaken = false;
	};

	// Checking only what could still win must give the same ways, in the same order, as checking
	// everything and sorting - over many random layouts of walks, leaps and dead ends.
	FRandomStream Random(1207);
	int32 Checked = 0, Total = 0;
	for (int32 Layout = 0; Layout < 200; ++Layout)
	{
		TArray<FTestWay> Ways;
		TArray<float> Expected;
		for (int32 Index = 0; Index < 60; ++Index)
		{
			FTestWay& Way = Ways.AddDefaulted_GetRef();
			const float Distance = Random.FRandRange(100.0f, 1500.0f);
			const float Rise = Random.FRandRange(-600.0f, 600.0f);
			const int32 Kind = Random.RandRange(0, 2);
			Way.Cost = Cost(EWay::Walk, Distance, Rise);
			Way.RealCost = Cost(Kind == 0 ? EWay::Walk : Kind == 1 ? EWay::Jump : EWay::None, Distance, Rise);
			if (Kind != 2)
			{
				Expected.Add(Way.RealCost);
			}
		}
		Expected.Sort();

		auto Evaluate = [&Checked](FTestWay& Way) { ++Checked; Way.Cost = Way.RealCost; };
		const int32 First = TakeCheapest(Ways, Evaluate);
		Total += Ways.Num();
		if (!TestTrue(TEXT("Finds the cheapest way"), First != INDEX_NONE && Ways[First].Cost == Expected[0]))
		{
			return false;
		}

		// And every one after it, as attempts fail; counted separately from the first pick.
		const int32 CheckedForFirst = Checked;
		for (int32 Index = 1; Index < Expected.Num(); ++Index)
		{
			const int32 Next = TakeCheapest(Ways, Evaluate);
			if (!TestTrue(TEXT("Then the next cheapest"), Next != INDEX_NONE && Ways[Next].Cost == Expected[Index]))
			{
				return false;
			}
		}
		TestEqual(TEXT("Then nothing: dead ends are never offered"), TakeCheapest(Ways, Evaluate), static_cast<int32>(INDEX_NONE));
		Checked = CheckedForFirst;
	}
	TestTrue(FString::Printf(TEXT("The first pick checks few of them (%d of %d)"), Checked, Total), Checked * 4 < Total);

	TArray<FTestWay> Nothing;
	TestEqual(TEXT("No points, no way"), TakeCheapest(Nothing, [](FTestWay&) {}), static_cast<int32>(INDEX_NONE));

	// One distance to tune: near rings kept, nothing past it, and always looked at itself.
	TestTrue(TEXT("15 m: six rings out to 15 m"), SearchRings(1500.0f) == TArray<float>({ 150.0f, 300.0f, 500.0f, 800.0f, 1200.0f, 1500.0f }));
	TestTrue(TEXT("On a ring exactly: not looked at twice"), SearchRings(800.0f) == TArray<float>({ 150.0f, 300.0f, 500.0f, 800.0f }));
	TestTrue(TEXT("Shorter than every ring: just itself"), SearchRings(100.0f) == TArray<float>({ 100.0f }));

	// Steep ground: navmesh 15 m out can be more than 15 m down.
	TestTrue(TEXT("Looks far enough down for a 55 degree slope at 15 m"),
		VerticalSearch(1500.0f, 700.0f) > 1500.0f * FMath::Tan(FMath::DegreesToRadians(55.0f)));
	TestEqual(TEXT("Close in, never less than its drop"), VerticalSearch(150.0f, 700.0f), 700.0f);

	// Having looked that far up, a ledge overhead is not somewhere a level walk gets to.
	TestTrue(TEXT("Ground that ends at the point arrives"), WhyNotArriving(GroundEvery50({ 0, 0, 30 }), 60.0f).IsEmpty());
	TestFalse(TEXT("Ground that ends 5 m under it does not"), WhyNotArriving(GroundEvery50({ 0, 0, 0 }), 500.0f).IsEmpty());
	TestFalse(TEXT("Nor 5 m over it"), WhyNotArriving(GroundEvery50({ 0, 0, 0 }), -500.0f).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNavRecoveryTimingTest, "DinoGame.NavRecovery.Timing", RecoveryTestFlags)
bool FDinoNavRecoveryTimingTest::RunTest(const FString& Parameters)
{
	using namespace DinoNavRecoveryRules;

	TestFalse(TEXT("Not before its grace"), ShouldStart(true, false, 10.0, 10.2, 0.3f));
	TestTrue(TEXT("After its grace"), ShouldStart(true, false, 10.0, 10.4, 0.3f));
	TestFalse(TEXT("Not in the air"), ShouldStart(false, false, 10.0, 11.0, 0.3f));
	TestFalse(TEXT("Not while attacking"), ShouldStart(true, true, 10.0, 11.0, 0.3f));
	TestFalse(TEXT("Not while on the navmesh"), ShouldStart(true, false, -1.0, 11.0, 0.3f));

	TestFalse(TEXT("Getting closer is not stalled"), WalkHasStalled(12.0, 10.0, 11.5, 1.5f, 6.0f));
	TestTrue(TEXT("No closer for 1.5 s is stalled"), WalkHasStalled(12.0, 10.0, 10.4, 1.5f, 6.0f));
	TestTrue(TEXT("Over its allowance is stalled"), WalkHasStalled(16.5, 10.0, 16.4, 1.5f, 6.0f));
	TestEqual(TEXT("Allowance: twice the walk, plus 2 s"), WalkAllowance(600.0f, 600.0f), 4.0f);
	return true;
}

namespace
{
	/** A slab of solid world at Centre, Size across (cm), turned by Rotation, like level geometry. */
	AStaticMeshActor* SpawnSlab(UWorld* World, const FVector& Centre, const FVector& Size, const FRotator& Rotation = FRotator::ZeroRotator)
	{
		UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		AStaticMeshActor* Slab = World->SpawnActor<AStaticMeshActor>(Centre, Rotation);
		if (Slab && Cube)
		{
			UStaticMeshComponent* Mesh = Slab->GetStaticMeshComponent();
			Mesh->SetMobility(EComponentMobility::Movable);
			Mesh->SetStaticMesh(Cube);
			Mesh->SetWorldScale3D(Size / 100.0f);	// the engine cube is 1 m across, centred
			Mesh->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		}
		return Slab;
	}

	/** A 24 m ramp, 20 cm thick, centred on the origin, rising along +X at Degrees, its top surface at height 0 at X = 0. */
	void SpawnRamp(UWorld* World, float Degrees)
	{
		const float Thickness = 20.0f;
		const float CentreZ = -(Thickness * 0.5f) / FMath::Cos(FMath::DegreesToRadians(Degrees));
		SpawnSlab(World, FVector(0.0f, 0.0f, CentreZ), FVector(2400.0f, 1000.0f, Thickness), FRotator(Degrees, 0.0f, 0.0f));
	}

	/** Whether a raptor could walk straight From -> To in this world, by the game's own sampling and rule. */
	FString WhyNotWalk(UWorld* World, const FVector& From, const FVector& To, float WalkableDegrees = 44.0f)
	{
		DinoNavRecoveryRules::FWalkLimits Limits = RaptorLimits();
		Limits.MaxSlope = FMath::Tan(FMath::DegreesToRadians(WalkableDegrees));
		FCollisionResponseParams Responses;
		Responses.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
		const TArray<FVector2f> Ground = DinoNavRecovery::SampleGround(World, From, To, 50.0f, 250.0f, 700.0f,
			DinoNavRecoveryRules::KneeHeight(Limits, 50.0f), ECC_Pawn, FCollisionQueryParams(), Responses);
		return DinoNavRecoveryRules::WhyNotWalkable(Ground, Limits);
	}

	const FVector RecoveryFloorSize(3000.0f, 3000.0f, 100.0f);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNavRecoveryGroundTest, "DinoGame.NavRecovery.GroundAgainstTheWorld", RecoveryTestFlags)
bool FDinoNavRecoveryGroundTest::RunTest(const FString& Parameters)
{
	const FVector Here(0.0f, 0.0f, 0.0f);
	const FVector There(800.0f, 0.0f, 0.0f);
	{
		FDinoTestWorld World;
		SpawnSlab(World.Get(), FVector(0.0f, 0.0f, -50.0f), RecoveryFloorSize);
		TestEqual(TEXT("Open ground: walkable"), WhyNotWalk(World.Get(), Here, There), FString());
	}
	{
		FDinoTestWorld World;
		SpawnSlab(World.Get(), FVector(0.0f, 0.0f, -50.0f), RecoveryFloorSize);
		SpawnSlab(World.Get(), FVector(400.0f, 0.0f, 75.0f), FVector(40.0f, 1000.0f, 150.0f));
		const FString Why = WhyNotWalk(World.Get(), Here, There);
		TestTrue(FString::Printf(TEXT("A 1.5 m wall: not walkable (%s)"), *Why), Why.Contains(TEXT("too steep")));
	}
	{
		// Taller than the downward probe: its top is never seen from above. The knee check finds it.
		FDinoTestWorld World;
		SpawnSlab(World.Get(), FVector(0.0f, 0.0f, -50.0f), RecoveryFloorSize);
		SpawnSlab(World.Get(), FVector(400.0f, 0.0f, 200.0f), FVector(40.0f, 1000.0f, 400.0f));
		const FString Why = WhyNotWalk(World.Get(), Here, There);
		TestTrue(FString::Printf(TEXT("A 4 m wall: not walkable (%s)"), *Why), Why.Contains(TEXT("too steep")));
	}
	{
		// Thinner than the spacing between ground samples, which step right past it.
		FDinoTestWorld World;
		SpawnSlab(World.Get(), FVector(0.0f, 0.0f, -50.0f), RecoveryFloorSize);
		SpawnSlab(World.Get(), FVector(425.0f, 0.0f, 300.0f), FVector(20.0f, 20.0f, 600.0f));
		const FString Why = WhyNotWalk(World.Get(), Here, There);
		TestTrue(FString::Printf(TEXT("A thin trunk in the way: not walkable (%s)"), *Why), Why.Contains(TEXT("too steep")));
	}
	{
		FDinoTestWorld World;
		SpawnSlab(World.Get(), FVector(0.0f, 0.0f, -50.0f), FVector(800.0f, 1000.0f, 100.0f));	// to X 400
		SpawnSlab(World.Get(), FVector(0.0f, 0.0f, -350.0f), RecoveryFloorSize);	// 3 m lower
		TestEqual(TEXT("Off a 3 m ledge: walkable"), WhyNotWalk(World.Get(), Here, There), FString());
	}
	{
		FDinoTestWorld World;
		SpawnSlab(World.Get(), FVector(0.0f, 0.0f, -50.0f), FVector(800.0f, 1000.0f, 100.0f));	// to X 400
		SpawnSlab(World.Get(), FVector(0.0f, 0.0f, -850.0f), RecoveryFloorSize);	// 8 m lower
		TestFalse(TEXT("Off an 8 m cliff: not walkable"), WhyNotWalk(World.Get(), Here, There).IsEmpty());
	}
	{
		FDinoTestWorld World;
		SpawnRamp(World.Get(), 30.0f);
		const FVector Up(400.0f, 0.0f, 400.0f * FMath::Tan(FMath::DegreesToRadians(30.0f)));
		TestEqual(TEXT("Up a 30 degree slope: walkable"), WhyNotWalk(World.Get(), Here, Up), FString());
	}
	{
		FDinoTestWorld World;
		SpawnRamp(World.Get(), 60.0f);
		const FVector Up(300.0f, 0.0f, 300.0f * FMath::Tan(FMath::DegreesToRadians(60.0f)));
		const FString Why = WhyNotWalk(World.Get(), Here, Up);
		TestTrue(FString::Printf(TEXT("Up a 60 degree slope: not walkable (%s)"), *Why), Why.Contains(TEXT("too steep")));
		TestEqual(TEXT("Down the same slope: walkable"), WhyNotWalk(World.Get(), Up, Here), FString());
	}
	{
		// A raptor allowed up steeper ground: the slope itself must not read as something in the way.
		FDinoTestWorld World;
		SpawnRamp(World.Get(), 54.0f);
		const FVector Up(400.0f, 0.0f, 400.0f * FMath::Tan(FMath::DegreesToRadians(54.0f)));
		TestEqual(TEXT("Up 54 degrees when 58 is walkable: walkable"), WhyNotWalk(World.Get(), Here, Up, 58.0f), FString());
		TestFalse(TEXT("Up 54 degrees when 44 is walkable: not"), WhyNotWalk(World.Get(), Here, Up, 44.0f).IsEmpty());
	}
	return true;
}

#endif
