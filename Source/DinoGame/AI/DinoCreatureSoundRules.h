#pragma once

#include "CoreMinimal.h"
#include "AI/DinoAITypes.h"
#include "DinoCombatTypes.h"

/**
 * When a creature makes which sound, as plain functions with no engine state. Applied by
 * UDinoCreatureSoundComponent, pinned by the unit tests (DinoGameTests).
 */
namespace DinoCreatureSoundRules
{
	/** On to someone: has seen them, or is chasing or attacking them. */
	inline bool IsOnToSomeone(EDinoAwareness Awareness)
	{
		return Awareness == EDinoAwareness::Alerted || Awareness == EDinoAwareness::Hunting
			|| Awareness == EDinoAwareness::Attacking;
	}

	/**
	 * The sound for a change of awareness, or None.
	 *
	 * Alert only on spotting someone, not on going back to the chase after an attack (Attacking
	 * to Hunting): a raptor that roared after every missed pounce would sound like a new threat
	 * each time.
	 *
	 * bNeverLostThem: the player it was hunting has not left its sight - not as it starts this
	 * hunt (it is the same one, resumed) nor as it leaves one (it went off to look at something,
	 * not because they got away). Shot, a creature goes to look where the flare came from and
	 * turns straight back to the player in front of it; that is neither a new sighting nor a lost
	 * one, so neither Alert nor Lost Target.
	 *
	 * bAlertedSinceCalm: it has already raised the alarm since it was last Unaware. One Alert per
	 * encounter: with a narrow sight cone, line of sight breaks and returns constantly in a chase,
	 * and a roar at every re-sighting stopped meaning "it has found you". It calls again only after
	 * giving up and going back to Unaware.
	 */
	inline EDinoCreatureSound ForAwarenessChange(EDinoAwareness Old, EDinoAwareness New, bool bNeverLostThem, bool bAlertedSinceCalm)
	{
		const bool bNowOnToSomeone = New == EDinoAwareness::Alerted || New == EDinoAwareness::Hunting;
		if (bNowOnToSomeone && !IsOnToSomeone(Old))
		{
			return bNeverLostThem || bAlertedSinceCalm ? EDinoCreatureSound::None : EDinoCreatureSound::Alert;
		}
		if (New == EDinoAwareness::Searching)
		{
			if (Old == EDinoAwareness::Hunting || Old == EDinoAwareness::Alerted)
			{
				return bNeverLostThem ? EDinoCreatureSound::None : EDinoCreatureSound::LostTarget;
			}
			if (Old == EDinoAwareness::Unaware || Old == EDinoAwareness::Suspicious)
			{
				return EDinoCreatureSound::Curious;
			}
		}
		return EDinoCreatureSound::None;
	}

	/**
	 * The sound for a change of attack phase, or None. Being hit is not a phase: a T-Rex is never
	 * staggered but still reacts to a flare, so Hurt comes from the damage itself.
	 */
	inline EDinoCreatureSound ForAttackPhaseChange(EDinoAttackPhase Old, EDinoAttackPhase New)
	{
		if (Old == New)
		{
			return EDinoCreatureSound::None;
		}
		switch (New)
		{
		case EDinoAttackPhase::Windup:	return EDinoCreatureSound::Windup;
		case EDinoAttackPhase::Lunge:	return EDinoCreatureSound::Pounce;
		case EDinoAttackPhase::Holding:	return EDinoCreatureSound::Catch;
		default:						return EDinoCreatureSound::None;
		}
	}

	/** Idle calls only while it has nothing on its mind. */
	inline bool MakesIdleCalls(EDinoAwareness Awareness)
	{
		return Awareness == EDinoAwareness::Unaware;
	}

	/**
	 * Footsteps from distance walked: one per stride. Carried holds the distance since the last
	 * step, between calls. Returns how many steps fell in this stretch (a caller plays at most one).
	 * Distance rather than a timer, so the steps speed up as it runs and stop when it stops.
	 */
	inline int32 StepsTaken(float& Carried, float Moved, float Stride)
	{
		if (Stride <= 0.0f)
		{
			Carried = 0.0f;
			return 0;
		}
		Carried += FMath::Max(0.0f, Moved);
		const int32 Steps = FMath::FloorToInt(Carried / Stride);
		Carried -= Steps * Stride;
		return Steps;
	}
}
