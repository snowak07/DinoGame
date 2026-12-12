#pragma once

#include "CoreMinimal.h"

/**
 * The raptor's pounce, as plain functions with no engine state: the shape of the arc, how far it
 * aims, how long it takes, and when a refused pounce is looked at again. Applied by
 * UDinoLungeAttackComponent and DinoPounce (the sweeps and the root motion); pinned by the unit
 * tests.
 *
 * The arc runs from the take-off spot to a landing spot at any height (within dino.Pounce.MaxClimb
 * and MaxDrop): a straight line between the two, plus a parabolic bump that lifts its highest point
 * Clearance above the higher end. So an uphill pounce clears the lip it lands on, and a downhill
 * one still leaves the ground going up.
 */
namespace DinoPounceRules
{
	/**
	 * The bump that puts the arc's highest point Clearance above the higher of its two ends.
	 *
	 * The arc's height over the straight line is 4 * Bump * f * (1 - f) at fraction f. With the
	 * ends Rise apart (end minus start), its peak above the start is (Rise + 4 Bump)^2 / (16 Bump),
	 * and setting that to max(Rise, 0) + Clearance gives this (the larger root, whose peak lies
	 * between the ends). For a level pounce it is simply Clearance.
	 */
	inline float BumpFor(float Rise, float Clearance)
	{
		const float Peak = FMath::Max(Rise, 0.0f) + FMath::Max(Clearance, 1.0f);
		return (2.0f * Peak - Rise + 2.0f * FMath::Sqrt(Peak * (Peak - Rise))) / 4.0f;
	}

	/** Where the arc is at Fraction (0 take-off, 1 landing). Past 1 it carries on along the same curve. */
	inline FVector PointAt(const FVector& Start, const FVector& End, float Bump, float Fraction)
	{
		return FMath::Lerp(Start, End, Fraction) + FVector(0.0f, 0.0f, 4.0f * Bump * Fraction * (1.0f - Fraction));
	}

	/**
	 * How far ahead the body lands: short of the target by JawReach (capsule radius plus the bite's
	 * offset), so the jaws arrive where the target is rather than the body landing inside it.
	 * Never less than a hop, never past the pounce's full length - aimed short, it falls short.
	 */
	inline float LandingDistance(float TargetAlong, float JawReach, float MinDistance, float MaxDistance)
	{
		return FMath::Clamp(TargetAlong - JawReach, MinDistance, FMath::Max(MinDistance, MaxDistance));
	}

	/** The clearances to try, lowest first: Base, then Step higher each time, up to Max. Always at least Base. */
	inline TArray<float> ClearancesToTry(float Base, float Step, float Max)
	{
		TArray<float> Out;
		Out.Add(Base);
		for (float Each = Base + Step; Step > 0.0f && Each <= Max + 0.5f && Out.Num() < 8; Each += Step)
		{
			Out.Add(Each);
		}
		return Out;
	}

	/** Shortest and longest a pounce or leap may take in the air, whatever its length. */
	constexpr float MinAirSeconds = 0.2f;
	constexpr float MaxAirSeconds = 1.5f;

	/**
	 * Seconds in the air: the arc's length at the creature's pounce speed (a full-length pounce's
	 * distance over its duration), so a short hop is quick and a long drop takes its time.
	 */
	inline float Duration(float ArcLength, float Speed, float MinSeconds, float MaxSeconds)
	{
		return Speed > 0.0f ? FMath::Clamp(ArcLength / Speed, MinSeconds, MaxSeconds) : MaxSeconds;
	}

	/**
	 * Whether a contact found by the arc's sweep is only the ground at take-off or landing - which
	 * every arc touches, and the movement code walks off or lands on - rather than something in the
	 * way. Ground-like (facing up more than a wall does) and near either end.
	 */
	inline bool IsTakeoffOrLandingGround(float Fraction, float ImpactNormalZ, float EndsFraction = 0.2f, float GroundNormalZ = 0.3f)
	{
		return ImpactNormalZ >= GroundNormalZ && (Fraction <= EndsFraction || Fraction >= 1.0f - EndsFraction);
	}

	/**
	 * Whether a pounce refused a moment ago is worth checking again: after Hold seconds, or sooner
	 * if the target or the creature has moved more than MoveTolerance. A blocked raptor would
	 * otherwise re-run every sweep ten times a second.
	 */
	/** The slope of ground with this surface normal, in degrees from level. */
	inline float SlopeDegrees(const FVector& Normal)
	{
		return static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Normal.GetSafeNormal().Z, -1.0, 1.0))));
	}

	inline bool ShouldRecheck(double Now, double CheckedAt, float TargetMoved, float SelfMoved, float Hold = 0.5f, float MoveTolerance = 100.0f)
	{
		return Now - CheckedAt >= Hold || TargetMoved > MoveTolerance || SelfMoved > MoveTolerance;
	}
}
