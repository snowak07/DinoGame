#pragma once

#include "CoreMinimal.h"

/**
 * Raptor nests, as plain functions with no engine state. Applied by the lunge attack, the AI
 * controller and ADinoRaptorNest; pinned by the unit tests.
 *
 * GDD: a raptor downs a player and drags them off to its nest, where teammates have a window to
 * rescue them before they bleed out. With prey in its nest a raptor keeps to the area around it -
 * it can still be drawn out by a player it sees, but heads home when it loses them - and once it
 * finds the nest empty it goes back to hunting anywhere.
 */
namespace DinoNestRules
{
	/**
	 * Whether a raptor holding a victim starts dragging them home: only once they are down (a
	 * standing victim is still being pinned), and only to a nest within reach - without one it
	 * pins and bites, as before nests.
	 */
	inline bool ShouldDrag(bool bVictimDowned, bool bHasNest, float DistanceToNest, float MaxDragDistance)
	{
		return bVictimDowned && bHasNest && DistanceToNest <= MaxDragDistance;
	}

	/** Home: close enough to the nest's middle to drop what it carries. */
	inline bool HasArrived(float DistanceToNest, float DropRadius)
	{
		return DistanceToNest <= DropRadius;
	}

	/**
	 * Whether a player is food in a nest: down, lying within the nest, and nobody else's. Revived
	 * (standing) or dead, they are not; carried off by another creature, not this nest's either.
	 */
	inline bool IsFood(bool bDowned, bool bRestrained, float DistanceToNest, float NestRadius)
	{
		return bDowned && !bRestrained && DistanceToNest <= NestRadius;
	}

	/**
	 * Whether a guarding raptor gives up its nest: it has come close enough to see into it, and
	 * there is nothing there any more. Until it looks, it assumes its catch is still there.
	 */
	inline bool ShouldStopGuarding(float DistanceToNest, float SeeIntoNestDistance, bool bNestHasFood)
	{
		return DistanceToNest <= SeeIntoNestDistance && !bNestHasFood;
	}
}
