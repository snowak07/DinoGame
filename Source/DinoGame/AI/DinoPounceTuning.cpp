#include "AI/DinoPounceTuning.h"

#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<float> CVarMaxClimb(TEXT("dino.Pounce.MaxClimb"), 250.0f,
		TEXT("How far above its take-off (cm) a raptor's pounce can land. Default 250. Host."));
	TAutoConsoleVariable<float> CVarMaxDrop(TEXT("dino.Pounce.MaxDrop"), 600.0f,
		TEXT("How far below its take-off (cm) a raptor's pounce can land. Default 600. Host."));
	TAutoConsoleVariable<float> CVarMinDistance(TEXT("dino.Pounce.MinDistance"), 150.0f,
		TEXT("Shortest pounce (cm); a target closer than this still gets a hop of this length. Default 150. Host."));
	TAutoConsoleVariable<float> CVarArcStep(TEXT("dino.Pounce.ArcStep"), 100.0f,
		TEXT("How much higher (cm) each retry of a blocked pounce arc peaks. Default 100. Host."));
	TAutoConsoleVariable<float> CVarMaxArcHeight(TEXT("dino.Pounce.MaxArcHeight"), 300.0f,
		TEXT("Highest (cm) a pounce arc may peak above its higher end; blocked at every height up to this, it does not pounce. Default 300. Host."));
}

float DinoPounceTuning::MaxClimb() { return FMath::Max(0.0f, CVarMaxClimb.GetValueOnGameThread()); }
float DinoPounceTuning::MaxDrop() { return FMath::Max(0.0f, CVarMaxDrop.GetValueOnGameThread()); }
float DinoPounceTuning::MinDistance() { return FMath::Max(0.0f, CVarMinDistance.GetValueOnGameThread()); }
float DinoPounceTuning::ArcStep() { return FMath::Max(0.0f, CVarArcStep.GetValueOnGameThread()); }
float DinoPounceTuning::MaxArcHeight() { return FMath::Max(0.0f, CVarMaxArcHeight.GetValueOnGameThread()); }
