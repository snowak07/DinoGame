#pragma once

#include "CoreMinimal.h"

/**
 * The objective's tuning (dino.Objective.*, dino.Interact.*), read live so it can be changed mid
 * session. Host-side values are read by the host; the use range is read by both sides.
 * docs/CONSOLE.md lists them.
 */
namespace DinoObjectiveTuning
{
	/** Seconds the use key must be held to start the generator. */
	DINOGAME_API float GeneratorSeconds();

	/** Seconds the alarm sounds once the generator starts. */
	DINOGAME_API float AlarmSeconds();

	/** How far (cm) the alarm carries to creatures in the open, every pulse. */
	DINOGAME_API float AlarmRange();

	/** Seconds between the alarm's pulses of noise. */
	DINOGAME_API float AlarmPulseSeconds();

	/** Carrier's speed, as a share of normal. */
	DINOGAME_API float CarrySpeed();

	/** How far (cm) a player can reach to use something. */
	DINOGAME_API float UseRange();
}
