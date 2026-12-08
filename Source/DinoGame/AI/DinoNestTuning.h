#pragma once

#include "CoreMinimal.h"

/** Raptor nest tuning (dino.Nest.*), read live. Host. docs/CONSOLE.md lists them. */
namespace DinoNestTuning
{
	/** How far (cm) a raptor will drag a downed player to reach a nest; past it, it pins and bites as before. */
	DINOGAME_API float MaxDragDistance();
}
