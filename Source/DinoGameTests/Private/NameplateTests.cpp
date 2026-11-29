#include "Misc/AutomationTest.h"
#include "UI/DinoNameplateRules.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags DinoTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNameplateVisibilityTest, "DinoGame.Nameplate.Rules.WhenShown", DinoTestFlags)
bool FDinoNameplateVisibilityTest::RunTest(const FString& Parameters)
{
	using namespace DinoNameplateRules;

	// Living body, is the viewer, distance, range, in sight, on screen.
	TestTrue(TEXT("a teammate in view, 10 m off: shown"), Decide(true, false, 1000.0f, 2500.0f, true, true) == EPlateVisibility::Shown);
	TestTrue(TEXT("dead: no plate"), Decide(false, false, 1000.0f, 2500.0f, true, true) == EPlateVisibility::NoBody);
	TestTrue(TEXT("yourself, or the teammate you spectate through: no plate"), Decide(true, true, 0.0f, 2500.0f, true, true) == EPlateVisibility::IsViewer);
	TestTrue(TEXT("30 m off with a 25 m range: no plate"), Decide(true, false, 3000.0f, 2500.0f, true, true) == EPlateVisibility::OutOfRange);
	TestTrue(TEXT("behind a wall or in a bush: no plate"), Decide(true, false, 1000.0f, 2500.0f, false, true) == EPlateVisibility::OutOfSight);
	TestTrue(TEXT("behind the camera: no plate"), Decide(true, false, 1000.0f, 2500.0f, true, false) == EPlateVisibility::OffScreen);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNameplateFadeTest, "DinoGame.Nameplate.Rules.Fade", DinoTestFlags)
bool FDinoNameplateFadeTest::RunTest(const FString& Parameters)
{
	using namespace DinoNameplateRules;

	TestEqual(TEXT("close: solid"), Opacity(500.0f, 2500.0f, 500.0f), 1.0f);
	TestEqual(TEXT("where the fade starts: still solid"), Opacity(2000.0f, 2500.0f, 500.0f), 1.0f);
	TestEqual(TEXT("halfway through the fade: half"), Opacity(2250.0f, 2500.0f, 500.0f), 0.5f, 0.001f);
	TestEqual(TEXT("at the range: gone"), Opacity(2500.0f, 2500.0f, 500.0f), 0.0f);
	TestEqual(TEXT("no fade set: solid right up to the range"), Opacity(2499.0f, 2500.0f, 0.0f), 1.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDinoNameplateContentTest, "DinoGame.Nameplate.Rules.DownedAndSpeaking", DinoTestFlags)
bool FDinoNameplateContentTest::RunTest(const FString& Parameters)
{
	using namespace DinoNameplateRules;

	TestEqual(TEXT("full bleed-out of 45 s"), DownedLine(100.0f, 100.0f, 45.0f), FString(TEXT("DOWNED  45 s")));
	TestEqual(TEXT("half left"), DownedLine(50.0f, 100.0f, 45.0f), FString(TEXT("DOWNED  23 s")));
	TestEqual(TEXT("in the last second it reads 1, not 0"), DownedLine(0.5f, 100.0f, 45.0f), FString(TEXT("DOWNED  1 s")));

	// Voice playing, seconds since it was last loud, hold.
	TestTrue(TEXT("talking now: speaking"), IsSpeaking(true, 0.0, 0.4));
	TestTrue(TEXT("a breath between words: still speaking"), IsSpeaking(true, 0.3, 0.4));
	TestFalse(TEXT("a pause between sentences, voice still playing: not speaking"), IsSpeaking(true, 1.0, 0.4));
	TestFalse(TEXT("never loud yet: not speaking"), IsSpeaking(true, -1.0, 0.4));
	TestFalse(TEXT("not heard here (muted, or no voice): not speaking"), IsSpeaking(false, 0.0, 0.4));
	return true;
}

#endif
