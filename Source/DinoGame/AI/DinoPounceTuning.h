#pragma once

#include "CoreMinimal.h"

/** Raptor pounce tuning (dino.Pounce.*), read live. Host. docs/CONSOLE.md lists them. */
namespace DinoPounceTuning
{
	/** How far above where it takes off (cm) a pounce can land. */
	DINOGAME_API float MaxClimb();

	/** How far below where it takes off (cm) a pounce can land. */
	DINOGAME_API float MaxDrop();

	/** Shortest pounce (cm): a target nearer than this still gets a hop. */
	DINOGAME_API float MinDistance();

	/** How much higher (cm) each retry of a blocked arc peaks. */
	DINOGAME_API float ArcStep();

	/** The highest an arc may peak (cm) above its higher end; a pounce blocked at every height up to it is not made. */
	DINOGAME_API float MaxArcHeight();
}
