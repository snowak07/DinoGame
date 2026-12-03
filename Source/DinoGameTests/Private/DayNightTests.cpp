#include "DinoDamageTypes.h"
#include "Misc/AutomationTest.h"
#include "World/DinoDayNightRules.h"
#include "World/DinoRunClock.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags DinoTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;

	/** A 5 + 5 minute run, started at server time 1000 - never 0, as after a seamless restart. */
	FDinoRunClock TestClock()
	{
		FDinoRunClock Clock;
		Clock.bRunning = true;
		Clock.DaySeconds = 300.0f;
		Clock.NightSeconds = 300.0f;
		Clock.AnchorServerTime = 1000.0;
		return Clock;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoRunClockTest, "DinoGame.DayNight.Clock", DinoTestFlags)
bool FDinoRunClockTest::RunTest(const FString& Parameters)
{
	using DinoDayNightRules::EPhase;
	FDinoRunClock Clock = TestClock();

	TestEqual(TEXT("at the start: nothing elapsed"), Clock.ElapsedAt(1000.0), 0.0);
	TestEqual(TEXT("before the start (a client's clock a little behind): still nothing, not negative"), Clock.ElapsedAt(990.0), 0.0);
	TestTrue(TEXT("4 minutes in: day"), Clock.PhaseAt(1240.0) == EPhase::Day);
	TestEqual(TEXT("...with a minute to sunset"), Clock.SecondsLeftInPhase(1240.0), 60.0, 0.01);
	TestTrue(TEXT("5 minutes in: the sun has set"), Clock.PhaseAt(1300.0) == EPhase::Night);
	TestEqual(TEXT("...and the full night is left"), Clock.SecondsLeftInPhase(1300.0), 300.0, 0.01);
	TestTrue(TEXT("10 minutes in: out of time"), Clock.PhaseAt(1600.0) == EPhase::Over);

	// Speeding up re-anchors: the time of day carries on from where it was, faster.
	Clock.SetRate(2.0f, 1100.0);
	TestEqual(TEXT("doubled at 100 s in: still 100 s in at that moment"), Clock.ElapsedAt(1100.0), 100.0, 0.01);
	TestEqual(TEXT("...and 10 real seconds later, 120 s in"), Clock.ElapsedAt(1110.0), 120.0, 0.01);
	Clock.SetRate(0.0f, 1110.0);
	TestEqual(TEXT("stopped: time stands still"), Clock.ElapsedAt(2000.0), 120.0, 0.01);

	Clock.JumpTo(294.0, 2000.0);
	TestEqual(TEXT("jumped to just before sunset"), Clock.SecondsLeftInPhase(2000.0), 6.0, 0.01);

	FDinoRunClock Lobby;
	TestTrue(TEXT("the lobby: not started, whatever the time"), Lobby.PhaseAt(5000.0) == EPhase::NotStarted);
	TestEqual(TEXT("...and nothing elapsed"), Lobby.ElapsedAt(5000.0), 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoSunTest, "DinoGame.DayNight.Sun", DinoTestFlags)
bool FDinoSunTest::RunTest(const FString& Parameters)
{
	using namespace DinoDayNightRules;

	// Running, elapsed, day, night, start height, end height.
	TestEqual(TEXT("lobby: the start height"), SunHeight(false, 0.0, 300.0, 300.0, 40.0f, -20.0f), 40.0f);
	TestEqual(TEXT("start of the run: the start height"), SunHeight(true, 0.0, 300.0, 300.0, 40.0f, -20.0f), 40.0f);
	TestEqual(TEXT("half the day gone: half way down"), SunHeight(true, 150.0, 300.0, 300.0, 40.0f, -20.0f), 20.0f, 0.01f);
	TestEqual(TEXT("sunset: on the horizon"), SunHeight(true, 300.0, 300.0, 300.0, 40.0f, -20.0f), 0.0f, 0.01f);
	TestEqual(TEXT("half the night gone: half way to the end height"), SunHeight(true, 450.0, 300.0, 300.0, 40.0f, -20.0f), -10.0f, 0.01f);
	TestEqual(TEXT("out of time and after: no lower than the end height"), SunHeight(true, 900.0, 300.0, 300.0, 40.0f, -20.0f), -20.0f, 0.01f);

	TestEqual(TEXT("sun up: no darkness"), Darkness(5.0f, -10.0f), 0.0f);
	TestEqual(TEXT("on the horizon: none yet"), Darkness(0.0f, -10.0f), 0.0f);
	TestEqual(TEXT("half way to full dark"), Darkness(-5.0f, -10.0f), 0.5f, 0.001f);
	TestEqual(TEXT("past full dark: fully dark"), Darkness(-15.0f, -10.0f), 1.0f);

	TestEqual(TEXT("clock text"), Clock(299.2), FString(TEXT("5:00")));
	TestEqual(TEXT("clock text, seconds padded"), Clock(65.0), FString(TEXT("1:05")));
	TestEqual(TEXT("clock text never negative"), Clock(-3.0), FString(TEXT("0:00")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNightfallDeathTest, "DinoGame.DayNight.NightfallKills", DinoTestFlags)
bool FDinoNightfallDeathTest::RunTest(const FString& Parameters)
{
	// Nightfall is the end of the run: it kills outright, down or not, rather than downing.
	TestFalse(TEXT("nightfall does not down"), UDinoDamageType::Downs(UDinoDamageType_Nightfall::StaticClass()));
	TestEqual(TEXT("named in the log"), UDinoDamageType::NameOf(UDinoDamageType_Nightfall::StaticClass()), FString(TEXT("Nightfall")));

	// The roar, the fade to black and the deaths end together: the roar's length when it has one.
	using DinoDayNightRules::NightfallSeconds;
	TestEqual(TEXT("a 4.2 s roar: 4.2 s to black"), NightfallSeconds(4.2f, 4.0f), 4.2f, 0.001f);
	TestEqual(TEXT("no roar set: the fallback"), NightfallSeconds(0.0f, 4.0f), 4.0f);
	TestEqual(TEXT("a looping or open-ended cue (huge length): the fallback"), NightfallSeconds(10000.0f, 4.0f), 4.0f);
	TestEqual(TEXT("never shorter than a second"), NightfallSeconds(0.2f, 4.0f), 1.0f);

	// The end screen holds longer than an ordinary death's beat before the round-over menu.
	using DinoDayNightRules::RoundOverDelay;
	TestEqual(TEXT("lost to nightfall: the end screen's hold"), RoundOverDelay(true, 3.0f, 5.0f), 5.0f);
	TestEqual(TEXT("any other last death: the usual beat"), RoundOverDelay(false, 3.0f, 5.0f), 3.0f);
	return true;
}

#endif
