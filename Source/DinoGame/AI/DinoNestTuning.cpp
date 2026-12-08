#include "AI/DinoNestTuning.h"

#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<float> CVarMaxDragDistance(TEXT("dino.Nest.MaxDragDistance"), 10000.0f,
		TEXT("How far (cm) a raptor will drag a downed player to reach its nest. With no nest that close it pins and bites instead. Default 10000. Host."));
}

float DinoNestTuning::MaxDragDistance() { return FMath::Max(0.0f, CVarMaxDragDistance.GetValueOnGameThread()); }
