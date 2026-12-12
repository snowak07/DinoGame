#pragma once

#include "CoreMinimal.h"
#include "AI/DinoAITypes.h"

/**
 * How fast a creature moves for what it is doing, and when a chase has stopped getting anywhere.
 * Plain functions with no engine state, applied by ADinoAIControllerBase and pinned by the unit tests.
 *
 * One speed is set per species: Max Walk Speed on the creature Blueprint's Character Movement, its
 * full hunting speed in cm/s. Everything else is a share of it, so retuning that one number keeps
 * the whole creature in proportion:
 *
 *   Unaware              x Walk Speed Multiplier   (controller Blueprint, Idle component)
 *   Searching, noises    x Search Speed Multiplier (controller Blueprint, Dino | AI | Searching)
 *   Hunting, attacking   x 1
 *
 * What to weigh the hunting speed against: the player moves at 600 cm/s (420 carrying the boat
 * part) and has no sprint. At the same 600 neither could gain on the other: no escape, and no catch
 * after a missed pounce. See "Creature speeds" in CLAUDE.md.
 */
namespace DinoMoveRules
{
	/** The share of its full speed a creature moves at in this state. Multipliers are kept within 5%-100%. */
	inline float SpeedFactor(EDinoAwareness Awareness, float IdleMultiplier, float SearchMultiplier)
	{
		switch (Awareness)
		{
		case EDinoAwareness::Unaware:
			return FMath::Clamp(IdleMultiplier, 0.05f, 1.0f);

		// It knows where to look, not where you are.
		case EDinoAwareness::Suspicious:
		case EDinoAwareness::Searching:
			return FMath::Clamp(SearchMultiplier, 0.05f, 1.0f);

		default:
			return 1.0f;
		}
	}

	/**
	 * Whether the steepest ground a creature can walk covers the steepest its navmesh sends it over.
	 * Two settings, in two places: Walkable Floor Angle on the creature Blueprint's Character Movement,
	 * and Agent Max Slope on its navmesh actor in the level (then Build Paths). With the navmesh's the
	 * higher, it is given paths up slopes it cannot walk and stands pressed against the hill. Aim for
	 * the walkable angle about 3 degrees higher: the real ground is bumpier than the navmesh's copy.
	 */
	inline bool CanWalkItsNavmesh(float WalkableFloorAngle, float NavmeshMaxSlope)
	{
		return WalkableFloorAngle >= NavmeshMaxSlope;
	}

	/**
	 * Notices a creature that should be moving and is not. Fed its position regularly; says so once
	 * when it has stayed within MinMove of one spot for Patience seconds, and not again until it has
	 * moved on from there.
	 */
	struct FStallWatch
	{
		void Reset() { Since = -1.0; bReported = false; }

		/** True the one time it becomes stalled. */
		bool Update(const FVector& Location, double Now, float MinMove, float Patience)
		{
			if (Since < 0.0 || FVector::DistSquared(Location, Anchor) > FMath::Square(MinMove))
			{
				Anchor = Location;
				Since = Now;
				bReported = false;
				return false;
			}
			if (bReported || Now - Since < Patience)
			{
				return false;
			}
			bReported = true;
			return true;
		}

	private:
		FVector Anchor = FVector::ZeroVector;
		double Since = -1.0;
		bool bReported = false;
	};
}
