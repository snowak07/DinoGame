#include "AI/DinoAIControllerBase.h"
#include "AI/DinoIdleComponent.h"
#include "AI/DinoMoveRules.h"
#include "AI/DinoNavRecoveryComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags MoveTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoMoveSpeedTest, "DinoGame.Move.SpeedForAwareness", MoveTestFlags)
bool FDinoMoveSpeedTest::RunTest(const FString& Parameters)
{
	using namespace DinoMoveRules;
	TestEqual(TEXT("Strolls while unaware"), SpeedFactor(EDinoAwareness::Unaware, 0.35f, 0.6f), 0.35f);
	TestEqual(TEXT("Searches slower than it hunts"), SpeedFactor(EDinoAwareness::Searching, 0.35f, 0.6f), 0.6f);
	TestEqual(TEXT("Hunts at full speed"), SpeedFactor(EDinoAwareness::Hunting, 0.35f, 0.6f), 1.0f);
	TestEqual(TEXT("Attacks, and drags, at full speed"), SpeedFactor(EDinoAwareness::Attacking, 0.35f, 0.6f), 1.0f);
	TestEqual(TEXT("Never faster than full"), SpeedFactor(EDinoAwareness::Searching, 0.35f, 2.0f), 1.0f);
	TestTrue(TEXT("Never to a standstill"), SpeedFactor(EDinoAwareness::Searching, 0.35f, 0.0f) > 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoMoveSlopeTest, "DinoGame.Move.SlopesAgree", MoveTestFlags)
bool FDinoMoveSlopeTest::RunTest(const FString& Parameters)
{
	using namespace DinoMoveRules;
	TestTrue(TEXT("The engine's default walks our 44 degree navmesh"), CanWalkItsNavmesh(44.765f, 44.0f));
	TestTrue(TEXT("58 walks a 55 degree navmesh"), CanWalkItsNavmesh(58.0f, 55.0f));
	TestFalse(TEXT("Only the navmesh raised: paths it cannot walk"), CanWalkItsNavmesh(44.765f, 55.0f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoMoveTunableTest, "DinoGame.Move.TunableInTheEditor", MoveTestFlags)
bool FDinoMoveTunableTest::RunTest(const FString& Parameters)
{
	// What the Details panel of a Blueprint shows: editable, and not hidden on Blueprint defaults.
	auto TestTunable = [this](const UClass* Class, const TCHAR* Name)
	{
		const FProperty* Property = Class->FindPropertyByName(Name);
		TestTrue(FString::Printf(TEXT("%s.%s can be edited in a Blueprint"), *Class->GetName(), Name),
			Property && Property->HasAnyPropertyFlags(CPF_Edit) && !Property->HasAnyPropertyFlags(CPF_DisableEditOnTemplate | CPF_EditConst));
	};
	TestTunable(ADinoAIControllerBase::StaticClass(), TEXT("HuntPersistenceAfterLosingSight"));
	TestTunable(ADinoAIControllerBase::StaticClass(), TEXT("SearchSpeedMultiplier"));
	TestTunable(ADinoAIControllerBase::StaticClass(), TEXT("MemoryDuration"));
	TestTunable(UDinoIdleComponent::StaticClass(), TEXT("WalkSpeedMultiplier"));
	TestTunable(UDinoNavRecoveryComponent::StaticClass(), TEXT("SearchRadius"));
	TestTunable(UCharacterMovementComponent::StaticClass(), TEXT("MaxWalkSpeed"));
	TestTunable(UCharacterMovementComponent::StaticClass(), TEXT("WalkableFloorAngle"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoMoveStallTest, "DinoGame.Move.StallIsReportedOnce", MoveTestFlags)
bool FDinoMoveStallTest::RunTest(const FString& Parameters)
{
	DinoMoveRules::FStallWatch Watch;
	const FVector Here = FVector::ZeroVector;
	const FVector Shuffled(60.0f, 0.0f, 0.0f);
	const FVector Moved(500.0f, 0.0f, 0.0f);

	TestFalse(TEXT("Not at once"), Watch.Update(Here, 10.0, 100.0f, 3.0f));
	TestFalse(TEXT("Not before its patience"), Watch.Update(Shuffled, 12.9, 100.0f, 3.0f));
	TestTrue(TEXT("Shuffling on the spot for 3 s is stalled"), Watch.Update(Here, 13.1, 100.0f, 3.0f));
	TestFalse(TEXT("Said once"), Watch.Update(Here, 20.0, 100.0f, 3.0f));
	TestFalse(TEXT("Moving on clears it"), Watch.Update(Moved, 21.0, 100.0f, 3.0f));
	TestTrue(TEXT("Stalled again somewhere else is said again"), Watch.Update(Moved, 24.5, 100.0f, 3.0f));

	Watch.Reset();
	TestFalse(TEXT("A new chase starts the clock over"), Watch.Update(Moved, 30.0, 100.0f, 3.0f));
	return true;
}

#endif
