#include "AI/DinoCreatureSoundComponent.h"
#include "AI/DinoCreatureSoundRules.h"
#include "Misc/AutomationTest.h"
#include "Sound/SoundWave.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags DinoTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoCreatureSoundAwarenessTest, "DinoGame.CreatureSound.Rules.Calls", DinoTestFlags)
bool FDinoCreatureSoundAwarenessTest::RunTest(const FString& Parameters)
{
	using namespace DinoCreatureSoundRules;
	using A = EDinoAwareness;
	using S = EDinoCreatureSound;

	TestTrue(TEXT("calm, then spots someone: alert"), ForAwarenessChange(A::Unaware, A::Hunting, false, false) == S::Alert);
	TestTrue(TEXT("searching, then spots them: alert"), ForAwarenessChange(A::Searching, A::Hunting, false, false) == S::Alert);
	TestTrue(TEXT("back to the chase after an attack: no second roar"), ForAwarenessChange(A::Attacking, A::Hunting, false, false) == S::None);
	TestTrue(TEXT("Alerted then Hunting: one alert, not two"), ForAwarenessChange(A::Alerted, A::Hunting, false, false) == S::None);

	TestTrue(TEXT("loses sight while hunting: lost target"), ForAwarenessChange(A::Hunting, A::Searching, false, false) == S::LostTarget);
	TestTrue(TEXT("hears something while calm: curious"), ForAwarenessChange(A::Unaware, A::Searching, false, false) == S::Curious);
	TestTrue(TEXT("searching after an attack: silent"), ForAwarenessChange(A::Attacking, A::Searching, false, false) == S::None);
	TestTrue(TEXT("gives up and goes back to idling: silent"), ForAwarenessChange(A::Searching, A::Unaware, false, false) == S::None);

	// The bug: shot, a raptor went to look where the flare came from (Searching) and turned
	// straight back to the player still in front of it (Hunting) - and roared as if it had just
	// found them.
	TestTrue(TEXT("shot, looks round, back on the player it never lost: no roar"), ForAwarenessChange(A::Searching, A::Hunting, true, false) == S::None);
	TestTrue(TEXT("...but found again after they got out of sight: roar"), ForAwarenessChange(A::Searching, A::Hunting, false, false) == S::Alert);
	TestTrue(TEXT("a T-Rex shot mid-hunt goes to look, the player still in view: not \"lost them\""), ForAwarenessChange(A::Hunting, A::Searching, true, false) == S::None);
	TestTrue(TEXT("hearing something while calm is curious whatever the hunt flag says"), ForAwarenessChange(A::Unaware, A::Searching, true, false) == S::Curious);

	// One alarm per encounter: line of sight breaks and returns all through a chase.
	TestTrue(TEXT("lost them, found them again, already roared this encounter: silent"), ForAwarenessChange(A::Searching, A::Hunting, false, true) == S::None);
	TestTrue(TEXT("...from calm too, if somehow never reset: silent"), ForAwarenessChange(A::Unaware, A::Hunting, false, true) == S::None);
	TestTrue(TEXT("losing them still says so after the one alarm"), ForAwarenessChange(A::Hunting, A::Searching, false, true) == S::LostTarget);
	TestTrue(TEXT("hearing something is still curious after the alarm"), ForAwarenessChange(A::Unaware, A::Searching, false, true) == S::Curious);

	TestTrue(TEXT("idle calls while calm"), MakesIdleCalls(A::Unaware));
	TestFalse(TEXT("no idle calls while searching"), MakesIdleCalls(A::Searching));
	TestFalse(TEXT("no idle calls while hunting"), MakesIdleCalls(A::Hunting));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoCreatureSoundAttackTest, "DinoGame.CreatureSound.Rules.Attack", DinoTestFlags)
bool FDinoCreatureSoundAttackTest::RunTest(const FString& Parameters)
{
	using namespace DinoCreatureSoundRules;
	using P = EDinoAttackPhase;
	using S = EDinoCreatureSound;

	TestTrue(TEXT("raptor telegraphs: windup"), ForAttackPhaseChange(P::None, P::Windup) == S::Windup);
	TestTrue(TEXT("raptor leaps: pounce"), ForAttackPhaseChange(P::Windup, P::Lunge) == S::Pounce);
	TestTrue(TEXT("raptor lands on someone: catch"), ForAttackPhaseChange(P::Lunge, P::Holding) == S::Catch);
	TestTrue(TEXT("T-Rex grabs straight away: catch"), ForAttackPhaseChange(P::None, P::Holding) == S::Catch);
	TestTrue(TEXT("a miss: silent recovery"), ForAttackPhaseChange(P::Lunge, P::Recovery) == S::None);
	TestTrue(TEXT("staggered: no phase sound (the hit itself plays Hurt)"), ForAttackPhaseChange(P::Holding, P::Staggered) == S::None);
	TestTrue(TEXT("no change: nothing"), ForAttackPhaseChange(P::Windup, P::Windup) == S::None);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoCreatureSoundFootstepTest, "DinoGame.CreatureSound.Rules.Footsteps", DinoTestFlags)
bool FDinoCreatureSoundFootstepTest::RunTest(const FString& Parameters)
{
	using namespace DinoCreatureSoundRules;

	float Carried = 0.0f;
	TestEqual(TEXT("under a stride: no step yet"), StepsTaken(Carried, 100.0f, 150.0f), 0);
	TestEqual(TEXT("...the distance is kept"), Carried, 100.0f);
	TestEqual(TEXT("past a stride: one step"), StepsTaken(Carried, 60.0f, 150.0f), 1);
	TestEqual(TEXT("...and the rest carried to the next"), Carried, 10.0f, 0.01f);

	Carried = 0.0f;
	int32 Steps = 0;
	for (int32 Frame = 0; Frame < 60; ++Frame)
	{
		Steps += StepsTaken(Carried, 600.0f / 60.0f, 150.0f);
	}
	TestEqual(TEXT("6 m walked in 60 frames at 1.5 m a stride: 4 steps"), Steps, 4);

	TestEqual(TEXT("standing still: none"), StepsTaken(Carried, 0.0f, 150.0f), 0);
	TestEqual(TEXT("no stride set: never, rather than every frame"), StepsTaken(Carried, 500.0f, 0.0f), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoCreatureSoundNamesTest, "DinoGame.CreatureSound.ConsoleNames", DinoTestFlags)
bool FDinoCreatureSoundNamesTest::RunTest(const FString& Parameters)
{
	EDinoCreatureSound Sound = EDinoCreatureSound::None;
	TestTrue(TEXT("\"pou\" parses"), UDinoCreatureSoundComponent::SoundFromString(TEXT("pou"), Sound) && Sound == EDinoCreatureSound::Pounce);
	TestTrue(TEXT("\"idlecall\" parses, spaces or not"), UDinoCreatureSoundComponent::SoundFromString(TEXT("idlecall"), Sound) && Sound == EDinoCreatureSound::IdleCall);
	TestTrue(TEXT("\"Lost Target\" parses"), UDinoCreatureSoundComponent::SoundFromString(TEXT("Lost Target"), Sound) && Sound == EDinoCreatureSound::LostTarget);
	TestFalse(TEXT("\"none\" is not a sound to play"), UDinoCreatureSoundComponent::SoundFromString(TEXT("none"), Sound));
	TestFalse(TEXT("nonsense does not parse"), UDinoCreatureSoundComponent::SoundFromString(TEXT("quack"), Sound));
	TestFalse(TEXT("empty does not parse"), UDinoCreatureSoundComponent::SoundFromString(TEXT(""), Sound));

	UDinoCreatureSoundComponent* Sounds = NewObject<UDinoCreatureSoundComponent>();
	TestTrue(TEXT("a fresh component has every slot empty"), Sounds->DescribeSlots().StartsWith(TEXT("set: none")));

	// Every sound has a slot: fill every sound property, and each value must then find one. A new
	// value without a case in GetSound would otherwise be silently unplayable.
	USoundWave* Placeholder = NewObject<USoundWave>();
	for (TFieldIterator<FObjectProperty> It(UDinoCreatureSoundComponent::StaticClass()); It; ++It)
	{
		if (It->PropertyClass->IsChildOf(USoundBase::StaticClass()))
		{
			It->SetObjectPropertyValue_InContainer(Sounds, Placeholder);
		}
	}
	const UEnum* Enum = StaticEnum<EDinoCreatureSound>();
	for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
	{
		const EDinoCreatureSound Each = static_cast<EDinoCreatureSound>(Enum->GetValueByIndex(Index));
		if (Each != EDinoCreatureSound::None)
		{
			TestNotNull(*FString::Printf(TEXT("%s has a slot"), *Enum->GetDisplayNameTextByIndex(Index).ToString()), Sounds->GetSound(Each));
		}
	}
	TestTrue(TEXT("all filled: nothing listed empty"), Sounds->DescribeSlots().EndsWith(TEXT("empty: none")));
	return true;
}

#endif
