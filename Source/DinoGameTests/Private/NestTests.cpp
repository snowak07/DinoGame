#include "AI/DinoIdleComponent.h"
#include "AI/DinoNestRules.h"
#include "AI/DinoRaptorNest.h"
#include "DinoDamageTypes.h"
#include "DinoTestCharacter.h"
#include "DinoTestWorld.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags DinoTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNestRulesTest, "DinoGame.Nest.Rules", DinoTestFlags)
bool FDinoNestRulesTest::RunTest(const FString& Parameters)
{
	using namespace DinoNestRules;

	// Victim down, has a nest, distance, max drag distance.
	TestTrue(TEXT("down, nest 40 m away: drag them home"), ShouldDrag(true, true, 4000.0f, 10000.0f));
	TestFalse(TEXT("still standing: keep pinning"), ShouldDrag(false, true, 4000.0f, 10000.0f));
	TestFalse(TEXT("no nest in the map: pin and bite, as before nests"), ShouldDrag(true, false, 0.0f, 10000.0f));
	TestFalse(TEXT("nest too far: pin and bite"), ShouldDrag(true, true, 20000.0f, 10000.0f));

	TestTrue(TEXT("within the drop radius: home"), HasArrived(150.0f, 200.0f));
	TestFalse(TEXT("not yet"), HasArrived(500.0f, 200.0f));

	// Down, restrained, distance to the nest, nest radius.
	TestTrue(TEXT("down in the nest: food"), IsFood(true, false, 100.0f, 400.0f));
	TestFalse(TEXT("revived and standing: not food"), IsFood(false, false, 100.0f, 400.0f));
	TestFalse(TEXT("carried out by someone: not food here"), IsFood(true, false, 900.0f, 400.0f));
	TestFalse(TEXT("in another creature's jaws: not this nest's"), IsFood(true, true, 100.0f, 400.0f));

	// Distance to its nest, how close it must be to see in, nest has food.
	TestTrue(TEXT("back at an empty nest: gives it up"), ShouldStopGuarding(300.0f, 800.0f, false));
	TestFalse(TEXT("food still there: keeps guarding"), ShouldStopGuarding(300.0f, 800.0f, true));
	TestFalse(TEXT("away from the nest, it cannot know it is empty: keeps to it"), ShouldStopGuarding(3000.0f, 800.0f, false));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoDraggedBodyTest, "DinoGame.Nest.DraggedBodyHasNoMovement", DinoTestFlags)
bool FDinoDraggedBodyTest::RunTest(const FString& Parameters)
{
	// Dragged, the body rides attached to the raptor; its movement component must be off on every
	// machine, or the player's own client keeps sending moves and the body jitters to the nest.
	FDinoTestWorld World;
	ADinoCharacter* Player = World.Spawn<ADinoTestCharacter>();
	if (!TestNotNull(TEXT("player"), Player))
	{
		return false;
	}
	UCharacterMovementComponent* Movement = Player->GetCharacterMovement();
	Movement->SetComponentTickEnabled(true);

	Player->BeginRestraint(nullptr, EDinoRestraint::Pinned);
	TestTrue(TEXT("pinned: movement component still ticks"), Movement->IsComponentTickEnabled());

	// A pin turning into a drag is a change of kind, not of "restrained" - and must still count.
	Player->BeginRestraint(nullptr, EDinoRestraint::Dragged);
	TestFalse(TEXT("dragged: movement component off"), Movement->IsComponentTickEnabled());
	TestTrue(TEXT("...lying down"), Player->ShouldLieDown());

	Player->EndRestraint();
	TestTrue(TEXT("let go: movement component back on"), Movement->IsComponentTickEnabled());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNestFoodTest, "DinoGame.Nest.FoodInTheNest", DinoTestFlags)
bool FDinoNestFoodTest::RunTest(const FString& Parameters)
{
	FDinoTestWorld World;
	ADinoRaptorNest* Nest = World.Spawn<ADinoRaptorNest>();
	ADinoCharacter* Prey = World.Spawn<ADinoTestCharacter>();
	ADinoCharacter* Passer = World.Spawn<ADinoTestCharacter>();
	if (!TestNotNull(TEXT("nest"), Nest) || !TestNotNull(TEXT("prey"), Prey) || !TestNotNull(TEXT("passer"), Passer))
	{
		return false;
	}
	TestFalse(TEXT("a new nest is empty"), Nest->HasFood());

	UGameplayStatics::ApplyDamage(Prey, 1000.0f, nullptr, nullptr, UDinoDamageType_Bite::StaticClass());
	TestTrue(TEXT("prey bitten down"), Prey->IsDowned());
	Nest->AddFood(Prey);
	TestTrue(TEXT("left in the nest: food"), Nest->HasFood());
	TestTrue(TEXT("...and creatures leave them be"), ADinoRaptorNest::IsFoodInAnyNest(World.Get(), Prey));
	TestFalse(TEXT("someone else standing there is not food"), ADinoRaptorNest::IsFoodInAnyNest(World.Get(), Passer));

	TestTrue(TEXT("the nest holding them is found, for the rescue sound"), ADinoRaptorNest::FindNestHolding(World.Get(), Prey) == Nest);
	TestNull(TEXT("...and none for someone not in a nest"), ADinoRaptorNest::FindNestHolding(World.Get(), Passer));

	Prey->SetActorLocation(FVector(3000.0f, 0.0f, 0.0f));
	TestFalse(TEXT("carried out of the nest: the nest is empty"), Nest->HasFood());
	TestNull(TEXT("...and holds nobody"), ADinoRaptorNest::FindNestHolding(World.Get(), Prey));

	Prey->SetActorLocation(FVector::ZeroVector);
	TestTrue(TEXT("put back: food again"), Nest->HasFood());
	for (int32 Bite = 0; Bite < 20 && Prey->IsAlive(); ++Bite)
	{
		UGameplayStatics::ApplyDamage(Prey, 1000.0f, nullptr, nullptr, UDinoDamageType_Bite::StaticClass());
	}
	TestFalse(TEXT("prey dead"), Prey->IsAlive());
	TestFalse(TEXT("dead: the nest is empty"), Nest->HasFood());

	float Distance = 0.0f;
	TestTrue(TEXT("the nearest nest is found"), ADinoRaptorNest::FindNearest(World.Get(), FVector(500.0f, 0.0f, 0.0f), Distance) == Nest);
	TestEqual(TEXT("...with its distance"), Distance, 500.0f, 1.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoIdleTerritoryTest, "DinoGame.Nest.Territory", DinoTestFlags)
bool FDinoIdleTerritoryTest::RunTest(const FString& Parameters)
{
	UDinoIdleComponent* Idle = NewObject<UDinoIdleComponent>();
	TestFalse(TEXT("no territory to begin with"), Idle->HasTerritory());
	Idle->SetTerritory(FVector(100.0f, 200.0f, 0.0f), 2000.0f);
	TestTrue(TEXT("keeping to the nest"), Idle->HasTerritory());
	Idle->ClearTerritory();
	TestFalse(TEXT("nest given up: wandering as usual"), Idle->HasTerritory());
	return true;
}

#endif
