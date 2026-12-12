#pragma once

#include "CoreMinimal.h"

/**
 * Getting a creature that has ended up off its navmesh - a pounce onto ground too steep for the
 * navmesh, a slide down a slope - back onto it. Plain functions with no engine state: what the
 * ground along a walk allows, what each way back costs, and when an attempt has stopped getting
 * anywhere. Applied by UDinoNavRecoveryComponent; pinned by the unit tests.
 *
 * Off the navmesh, pathfinding cannot start, so every chase, search leg and wander fails before
 * it moves - the creature stood still while hunting, and only a pounce ever moved it again. A way
 * back is a point on the navmesh nearby and how to get there: walking straight to it (character
 * movement is not tied to the navmesh) or, for a creature that can leap, jumping with the pounce's
 * own aimed arc. Ranked by how hard, not how near: a point up a slope loses to a slightly further
 * one it can walk down to.
 */
namespace DinoNavRecoveryRules
{
	enum class EWay : uint8
	{
		Walk,
		Jump,
		None
	};

	inline const TCHAR* WayName(EWay Way)
	{
		switch (Way)
		{
		case EWay::Walk: return TEXT("walk");
		case EWay::Jump: return TEXT("jump");
		default:         return TEXT("none");
		}
	}

	/** A ground sample with nothing found under it. */
	constexpr float NoGround = -1.0e9f;

	/** What the creature's movement can walk over, from its movement component. */
	struct FWalkLimits
	{
		/** A step up this high is walked whatever its slope (CharacterMovement MaxStepHeight). */
		float MaxStepUp = 45.0f;

		/** Steepest walkable climb, rise over run: tan of the walkable floor angle. */
		float MaxSlope = 1.0f;

		/** Biggest single drop it will walk off - more is a fall off a cliff, not a way back. */
		float MaxDrop = 600.0f;
	};

	/**
	 * Why walking straight along this ground would not get there, or empty if it would.
	 *
	 * Profile is the ground under the straight line, in order from the start: X the horizontal
	 * distance from the start, Y the ground's height (NoGround where nothing was found). A climb
	 * between two samples steeper than the creature can walk - and higher than a step - blocks it,
	 * as character movement treats such a slope as a wall. Going down is fine however steep (it
	 * slides or drops), unless it is a drop bigger than MaxDrop, or there is no ground at all.
	 */
	inline FString WhyNotWalkable(const TArray<FVector2f>& Profile, const FWalkLimits& Limits)
	{
		if (Profile.IsEmpty() || Profile[0].Y <= NoGround)
		{
			return TEXT("no ground under it");
		}
		for (int32 Index = 1; Index < Profile.Num(); ++Index)
		{
			const FVector2f& From = Profile[Index - 1];
			const FVector2f& To = Profile[Index];
			if (To.Y <= NoGround)
			{
				return FString::Printf(TEXT("no ground %.1f m along"), To.X / 100.0f);
			}
			const float Rise = To.Y - From.Y;
			const float Run = FMath::Max(To.X - From.X, 1.0f);
			if (Rise > Limits.MaxStepUp && Rise > Run * Limits.MaxSlope)
			{
				return FString::Printf(TEXT("too steep to climb %.1f m along (up %.2f m in %.2f m)"), To.X / 100.0f, Rise / 100.0f, Run / 100.0f);
			}
			if (-Rise > Limits.MaxDrop)
			{
				return FString::Printf(TEXT("a %.1f m drop %.1f m along"), -Rise / 100.0f, To.X / 100.0f);
			}
		}
		return FString();
	}

	/**
	 * How hard a way back is, in centimetres of level walking. Climbing counts UphillWeight times
	 * over (so down beats up), and a jump costs JumpPenalty more than walking the same line (so it
	 * jumps only where it cannot walk). None is never chosen.
	 */
	inline float Cost(EWay Way, float Distance2D, float Rise, float UphillWeight = 3.0f, float JumpPenalty = 400.0f)
	{
		if (Way == EWay::None)
		{
			return TNumericLimits<float>::Max();
		}
		return Distance2D + FMath::Max(Rise, 0.0f) * UphillWeight + (Way == EWay::Jump ? JumpPenalty : 0.0f);
	}

	/**
	 * Takes the cheapest way back still untaken and returns its index, or INDEX_NONE when none of what
	 * is left can be reached.
	 *
	 * Checking a way means tracing the ground under it, so only those that could still be the cheapest
	 * are checked. Each starts with the least it could cost, walking straight there, which Evaluate can
	 * only raise (a leap adds its penalty; no way at all is the maximum). So once a checked way is the
	 * cheapest on the list, nothing unchecked can beat it. Same answer as checking them all and sorting.
	 *
	 * TWay has float Cost, bool bChecked and bool bTaken. Evaluate(TWay&) sets the real Cost.
	 */
	template <typename TWay, typename TEvaluate>
	int32 TakeCheapest(TArray<TWay>& Ways, TEvaluate Evaluate)
	{
		while (true)
		{
			int32 Best = INDEX_NONE;
			for (int32 Index = 0; Index < Ways.Num(); ++Index)
			{
				if (!Ways[Index].bTaken && (Best == INDEX_NONE || Ways[Index].Cost < Ways[Best].Cost))
				{
					Best = Index;
				}
			}
			if (Best == INDEX_NONE || Ways[Best].Cost >= TNumericLimits<float>::Max())
			{
				return INDEX_NONE;
			}
			if (Ways[Best].bChecked)
			{
				Ways[Best].bTaken = true;
				return Best;
			}
			Ways[Best].bChecked = true;
			Evaluate(Ways[Best]);
		}
	}

	/**
	 * How far above the last ground the check for something in the way runs: over a step it can walk up,
	 * and over the steepest slope it can climb in one sample. At a fixed height just above a step, a
	 * creature allowed to walk up more than about 48 degrees had its own slope read as a wall.
	 */
	inline float KneeHeight(const FWalkLimits& Limits, float Spacing, float Margin = 10.0f)
	{
		return FMath::Max(Limits.MaxStepUp, Spacing * Limits.MaxSlope) + Margin;
	}

	/** The distances looked at on the way out to MaxRadius: close together near by, then every few metres, ending on MaxRadius. */
	inline TArray<float> SearchRings(float MaxRadius)
	{
		TArray<float> Rings;
		for (const float Ring : { 150.0f, 300.0f, 500.0f, 800.0f, 1200.0f, 1600.0f, 2000.0f, 2500.0f, 3000.0f })
		{
			if (Ring < MaxRadius)
			{
				Rings.Add(Ring);
			}
		}
		Rings.Add(MaxRadius);
		return Rings;
	}

	/**
	 * How far above and below itself to look for navmesh this far out: on steep ground it is as far
	 * down as it is across. Never less than Least, the drop it would walk off.
	 */
	inline float VerticalSearch(float Radius, float Least)
	{
		constexpr float SteepestGround = 1.75f;	// rise over run, about 60 degrees
		return FMath::Max(Least, Radius * SteepestGround);
	}

	/**
	 * Why ground walked in a straight line does not end at the point, or empty if it does. Looking well
	 * above and below finds navmesh on ledges and under overhangs: level ground all the way there, but
	 * ending beneath it. The navmesh's own surface is only roughly the ground, hence the tolerance.
	 */
	inline FString WhyNotArriving(const TArray<FVector2f>& Profile, float PointHeight, float Tolerance = 150.0f)
	{
		const float Off = Profile.IsEmpty() ? 0.0f : PointHeight - Profile.Last().Y;
		return FMath::Abs(Off) <= Tolerance ? FString()
			: FString::Printf(TEXT("the ground there is %.1f m %s it"), FMath::Abs(Off) / 100.0f, Off > 0.0f ? TEXT("below") : TEXT("above"));
	}

	/** Whether a jump could be made at all: far enough to be a jump, within its reach, its climb and its drop. */
	inline bool CanJump(float Distance2D, float Rise, float MinDistance, float MaxDistance, float MaxClimb, float MaxDrop)
	{
		return Distance2D >= MinDistance && Distance2D <= MaxDistance && Rise <= MaxClimb && Rise >= -MaxDrop;
	}

	/**
	 * Whether a walk back has stopped getting anywhere: no closer by a useful amount for Patience
	 * seconds (stuck against something the ground check did not see, sliding back down), or over
	 * its time allowance. Either way, the next way back is tried.
	 */
	inline bool WalkHasStalled(double Now, double StartedAt, double LastProgressAt, float Patience, float Allowance)
	{
		return Now - LastProgressAt > Patience || Now - StartedAt > Allowance;
	}

	/** Time allowed for a walk of Distance at Speed: twice the time it should take, plus a little. */
	inline float WalkAllowance(float Distance, float Speed)
	{
		return Distance / FMath::Max(Speed, 50.0f) * 2.0f + 2.0f;
	}

	/**
	 * Whether being off the navmesh is worth acting on yet: on the ground, not in an attack, and
	 * for Grace seconds - a creature crossing a navmesh seam, or standing at the very edge of it
	 * for a frame, is not stranded.
	 */
	inline bool ShouldStart(bool bOnGround, bool bBusy, double OffSince, double Now, float Grace)
	{
		return bOnGround && !bBusy && OffSince >= 0.0 && Now - OffSince >= Grace;
	}
}
