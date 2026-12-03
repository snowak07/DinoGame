#include "DinoDamageTypes.h"
#include "DinoGameState.h"
#include "DinoTestCharacter.h"
#include "DinoTestWorld.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/AutomationTest.h"
#include "Objectives/DinoBoatPart.h"
#include "Objectives/DinoCamp.h"
#include "Objectives/DinoObjectiveRules.h"
#include "Objectives/DinoObjectiveSite.h"
#include "Objectives/DinoObjectiveTuning.h"
#include "Objectives/DinoUseComponent.h"
#include "Weapons/DinoFlareGunComponent.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags DinoTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoObjectiveStageTest, "DinoGame.Objective.Rules.Stage", DinoTestFlags)
bool FDinoObjectiveStageTest::RunTest(const FString& Parameters)
{
	using namespace DinoObjectiveRules;
	using S = EDinoObjectiveStage;

	// Has site, generator running, part locked, part carried, part delivered.
	TestTrue(TEXT("no site in the map: nothing to do"), StageFor(false, false, true, false, false) == S::None);
	TestTrue(TEXT("round start: start the generator"), StageFor(true, false, true, false, false) == S::StartGenerator);
	TestTrue(TEXT("running, alarm sounding, part still locked: hold out"), StageFor(true, true, true, false, false) == S::HoldOut);
	TestTrue(TEXT("alarm over, part released: take the part"), StageFor(true, true, false, false, false) == S::TakePart);
	TestTrue(TEXT("someone has it: get it to camp"), StageFor(true, true, false, true, false) == S::DeliverPart);
	TestTrue(TEXT("dropped again: take the part"), StageFor(true, true, false, false, false) == S::TakePart);
	TestTrue(TEXT("at camp: secured"), StageFor(true, true, false, true, true) == S::Secured);
	TestEqual(TEXT("holding out says why"), ObjectiveText(S::HoldOut, false, TEXT("")),
		FString(TEXT("Hold out until the alarm stops and the boat part is released")));

	TestEqual(TEXT("the carrier is told where to go"), ObjectiveText(S::DeliverPart, true, TEXT("Sam")), FString(TEXT("Carry the boat part back to camp")));
	TestEqual(TEXT("everyone else is told who has it"), ObjectiveText(S::DeliverPart, false, TEXT("Sam")), FString(TEXT("Get the boat part back to camp - Sam has it")));
	TestEqual(TEXT("the lobby says nothing"), ObjectiveText(S::None, false, TEXT("")), FString());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoObjectiveSmallRulesTest, "DinoGame.Objective.Rules.UseAndCarry", DinoTestFlags)
bool FDinoObjectiveSmallRulesTest::RunTest(const FString& Parameters)
{
	using namespace DinoObjectiveRules;

	TestEqual(TEXT("a sixth of a 6 s hold after 1 s"), AdvanceHold(0.0f, 1.0f, 6.0f), 1.0f / 6.0f, 0.001f);
	TestEqual(TEXT("never past full"), AdvanceHold(0.95f, 1.0f, 6.0f), 1.0f);
	TestEqual(TEXT("a press (0 s) is done at once"), AdvanceHold(0.0f, 0.1f, 0.0f), 1.0f);

	TestEqual(TEXT("carrying at 0.7: 70% speed"), CarryingSpeed(600.0f, true, 0.7f), 420.0f, 0.01f);
	TestEqual(TEXT("not carrying: full speed"), CarryingSpeed(600.0f, false, 0.7f), 600.0f);
	TestEqual(TEXT("a mistyped setting never stops them dead"), CarryingSpeed(600.0f, true, 0.0f), 60.0f, 0.01f);
	TestEqual(TEXT("...or speeds them up"), CarryingSpeed(600.0f, true, 3.0f), 600.0f);

	TestTrue(TEXT("within reach"), InUseReach(200.0f, 250.0f, false));
	TestFalse(TEXT("out of the client's reach"), InUseReach(300.0f, 250.0f, false));
	TestTrue(TEXT("...but the host allows for movement in between"), InUseReach(300.0f, 250.0f, true));

	TestEqual(TEXT("no sites: none"), PickSite(0, 0), -1);
	TestEqual(TEXT("a draw in range is kept"), PickSite(4, 2), 2);
	TestEqual(TEXT("a draw out of range is clamped"), PickSite(4, 9), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoBoatPartCarryTest, "DinoGame.Objective.CarryingThePart", DinoTestFlags)
bool FDinoBoatPartCarryTest::RunTest(const FString& Parameters)
{
	FDinoTestWorld World;
	ADinoCharacter* Player = World.Spawn<ADinoTestCharacter>();
	ADinoBoatPart* Part = World.Spawn<ADinoBoatPart>();
	if (!TestNotNull(TEXT("player"), Player) || !TestNotNull(TEXT("part"), Part) || !TestNotNull(TEXT("hands"), Player->GetUse()))
	{
		return false;
	}
	const float FullSpeed = Player->GetCharacterMovement()->MaxWalkSpeed;

	// Locked until the generator runs.
	Part->PickUp(*Player);
	TestFalse(TEXT("locked: can't be picked up"), Player->IsCarrying());

	Part->Unlock();
	Part->PickUp(*Player);
	TestTrue(TEXT("unlocked: picked up"), Player->IsCarrying());
	TestTrue(TEXT("the part knows who has it"), Part->GetCarrier() == Player);
	TestTrue(TEXT("it goes with them"), Part->GetAttachParentActor() == Player);
	TestEqual(TEXT("carrying slows them"), Player->GetCharacterMovement()->MaxWalkSpeed,
		DinoObjectiveRules::CarryingSpeed(FullSpeed, true, DinoObjectiveTuning::CarrySpeed()), 0.01f);
	TestFalse(TEXT("hands full: no flare gun"), Player->GetFlareGun() && Player->GetFlareGun()->CanFire());

	Part->Drop(TEXT("a test"));
	TestFalse(TEXT("dropped: hands free"), Player->IsCarrying());
	TestNull(TEXT("...on the ground, not on them"), Part->GetAttachParentActor());
	TestEqual(TEXT("...and back to full speed"), Player->GetCharacterMovement()->MaxWalkSpeed, FullSpeed, 0.01f);

	// Going down drops it: someone else has to carry it on.
	Part->PickUp(*Player);
	UGameplayStatics::ApplyDamage(Player, 1000.0f, nullptr, nullptr, UDinoDamageType_Bite::StaticClass());
	TestTrue(TEXT("bitten down"), Player->IsDowned());
	TestFalse(TEXT("down: the part is dropped"), Player->IsCarrying());
	TestNull(TEXT("...and nobody carries it"), Part->GetCarrier());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoObjectiveSiteTest, "DinoGame.Objective.GeneratorFreesThePart", DinoTestFlags)
bool FDinoObjectiveSiteTest::RunTest(const FString& Parameters)
{
	FDinoTestWorld World;
	ADinoObjectiveSite* Site = World.Spawn<ADinoObjectiveSite>();
	ADinoObjectiveSite* Unused = World.Spawn<ADinoObjectiveSite>();
	if (!TestNotNull(TEXT("site"), Site) || !TestNotNull(TEXT("second site"), Unused))
	{
		return false;
	}

	Unused->SetActive(false);
	TestTrue(TEXT("a site not chosen is hidden"), Unused->IsHidden());
	TestNull(TEXT("...and has no part"), Unused->GetPart());

	Site->SetActive(true);
	ADinoBoatPart* Part = Site->GetPart();
	TestFalse(TEXT("the chosen site is shown"), Site->IsHidden());
	if (!TestNotNull(TEXT("...with its part"), Part))
	{
		return false;
	}
	TestTrue(TEXT("the part waits locked"), Part->IsLocked());

	// Holding E on it cranks (the crank sound plays on every machine); letting go stops it.
	ADinoCharacter* Cranker = World.Spawn<ADinoTestCharacter>();
	if (!TestNotNull(TEXT("someone to crank it"), Cranker))
	{
		return false;
	}
	Site->OnUseBegan(*Cranker);
	TestTrue(TEXT("held: cranking"), Site->IsCranking());
	Site->OnUseEnded(Cranker, false);
	TestFalse(TEXT("let go: not cranking"), Site->IsCranking());

	// Two at once: one letting go leaves the other still cranking.
	ADinoCharacter* Second = World.Spawn<ADinoTestCharacter>();
	Site->OnUseBegan(*Cranker);
	Site->OnUseBegan(*Second);
	Site->OnUseEnded(Second, false);
	TestTrue(TEXT("one of two lets go: still cranking"), Site->IsCranking());
	Site->OnUseEnded(Cranker, true);
	TestFalse(TEXT("finished: the crank stops"), Site->IsCranking());

	Site->StartGenerator(nullptr);
	TestTrue(TEXT("started: running"), Site->IsRunning());
	TestTrue(TEXT("...the alarm sounding"), Site->IsAlarmOn());
	TestTrue(TEXT("...and the part still locked while it sounds"), Part->IsLocked());

	Site->EndAlarm(TEXT("a test"));
	TestFalse(TEXT("the alarm stops"), Site->IsAlarmOn());
	TestFalse(TEXT("...and the part is released"), Part->IsLocked());
	TestTrue(TEXT("...the generator still running"), Site->IsRunning());

	FString WhyNot;
	ADinoCharacter* Player = World.Spawn<ADinoTestCharacter>();
	TestFalse(TEXT("a running generator can't be started again"), Player && Site->CanBeUsedBy(*Player, WhyNot));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoDecidedRunTest, "DinoGame.Objective.NoHarmOnceTheRunIsDecided", DinoTestFlags)
bool FDinoDecidedRunTest::RunTest(const FString& Parameters)
{
	// The bug: a raptor already winding up as the part reached camp pounced, pinned and downed the
	// winner behind the victory screen, then killed them during round over.
	FDinoTestWorld World;
	ADinoGameState* GameState = World.Spawn<ADinoGameState>();
	ADinoCharacter* During = World.Spawn<ADinoTestCharacter>();
	ADinoCharacter* After = World.Spawn<ADinoTestCharacter>();
	if (!TestNotNull(TEXT("game state"), GameState) || !TestNotNull(TEXT("players"), During) || !TestNotNull(TEXT("players"), After))
	{
		return false;
	}
	World.Get()->SetGameState(GameState);

	UGameplayStatics::ApplyDamage(During, 1000.0f, nullptr, nullptr, UDinoDamageType_Bite::StaticClass());
	TestTrue(TEXT("mid-run, a bite downs"), During->IsDowned());

	GameState->SetRunResult(EDinoRunResult::Won);
	UGameplayStatics::ApplyDamage(After, 1000.0f, nullptr, nullptr, UDinoDamageType_Bite::StaticClass());
	TestFalse(TEXT("after the win, the same bite does nothing"), After->IsDowned());
	TestTrue(TEXT("...they are still standing"), After->IsStanding());

	using DinoObjectiveRules::TakesDamage;
	TestTrue(TEXT("rule: undecided run, damage counts"), TakesDamage(EDinoRunResult::None));
	TestFalse(TEXT("rule: won, no damage"), TakesDamage(EDinoRunResult::Won));
	TestFalse(TEXT("rule: lost (nightfall), no damage - the ending kills, not the raptor"), TakesDamage(EDinoRunResult::Lost));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoCampTest, "DinoGame.Objective.CampArea", DinoTestFlags)
bool FDinoCampTest::RunTest(const FString& Parameters)
{
	FDinoTestWorld World;
	ADinoCamp* Camp = World.Spawn<ADinoCamp>();
	if (!TestNotNull(TEXT("camp"), Camp))
	{
		return false;
	}
	// 10 x 10 m, 5 m tall, centred on the origin.
	TestTrue(TEXT("its middle is in camp"), Camp->Contains(FVector::ZeroVector));
	TestTrue(TEXT("4 m out is in camp"), Camp->Contains(FVector(400.0f, -400.0f, 0.0f)));
	TestFalse(TEXT("6 m out is not"), Camp->Contains(FVector(600.0f, 0.0f, 0.0f)));
	TestFalse(TEXT("high above it is not"), Camp->Contains(FVector(0.0f, 0.0f, 1000.0f)));

	Camp->SetActorScale3D(FVector(2.0f, 1.0f, 1.0f));
	TestTrue(TEXT("scaled up in the level, it covers more"), Camp->Contains(FVector(800.0f, 0.0f, 0.0f)));
	return true;
}

#endif
