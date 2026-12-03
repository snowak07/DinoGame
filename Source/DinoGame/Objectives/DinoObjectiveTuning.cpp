#include "Objectives/DinoObjectiveTuning.h"

#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<float> CVarGeneratorSeconds(TEXT("dino.Objective.GeneratorSeconds"), 6.0f,
		TEXT("Seconds the use key (E) must be held to start the generator. Let go and it starts over. Default 6. Host."));

	TAutoConsoleVariable<float> CVarAlarmSeconds(TEXT("dino.Objective.AlarmSeconds"), 45.0f,
		TEXT("Seconds the generator's alarm sounds once it starts. Default 45. Host."));

	TAutoConsoleVariable<float> CVarAlarmRange(TEXT("dino.Objective.AlarmRange"), 4000.0f,
		TEXT("How far (cm) the alarm carries to creatures in the open, each pulse. Less through walls, as any noise. Default 4000. Host."));

	TAutoConsoleVariable<float> CVarAlarmPulseSeconds(TEXT("dino.Objective.AlarmPulseSeconds"), 2.0f,
		TEXT("Seconds between the alarm's pulses of noise to creatures. Default 2. Host."));

	TAutoConsoleVariable<float> CVarCarrySpeed(TEXT("dino.Objective.CarrySpeed"), 0.7f,
		TEXT("Speed of a player carrying the boat part, as a share of normal. Default 0.7. Host and each player alike (set it on both, or the carrier stutters)."));

	TAutoConsoleVariable<float> CVarUseRange(TEXT("dino.Interact.Range"), 250.0f,
		TEXT("How far (cm) a player can reach to use something (E). Default 250."));
}

float DinoObjectiveTuning::GeneratorSeconds()	{ return FMath::Max(0.0f, CVarGeneratorSeconds.GetValueOnGameThread()); }
float DinoObjectiveTuning::AlarmSeconds()		{ return FMath::Max(0.0f, CVarAlarmSeconds.GetValueOnGameThread()); }
float DinoObjectiveTuning::AlarmRange()			{ return FMath::Max(0.0f, CVarAlarmRange.GetValueOnGameThread()); }
float DinoObjectiveTuning::AlarmPulseSeconds()	{ return FMath::Max(0.25f, CVarAlarmPulseSeconds.GetValueOnGameThread()); }
float DinoObjectiveTuning::CarrySpeed()			{ return CVarCarrySpeed.GetValueOnGameThread(); }
float DinoObjectiveTuning::UseRange()			{ return FMath::Max(50.0f, CVarUseRange.GetValueOnGameThread()); }
