#pragma once

#include "CoreMinimal.h"

/**
 * The run clock and what it means for the light, as plain functions with no engine state. The
 * host runs the clock (ADinoGameMode), every machine lights its own world from it
 * (UDinoDayNightSubsystem), DinoSelfCheck compares the sun against it, the unit tests pin it.
 *
 * A run is a day, then a night. Sunset is the boundary: the sun touches the horizon. When the
 * night has run out the run is over and the party is lost (GDD: "the party got jumped and
 * overwhelmed").
 */
namespace DinoDayNightRules
{
	enum class EPhase : uint8
	{
		NotStarted,		// the lobby: the clock has not been started
		Day,
		Night,			// from sunset on
		Over,			// out of time
	};

	inline const TCHAR* Describe(EPhase Phase)
	{
		switch (Phase)
		{
		case EPhase::NotStarted:	return TEXT("not started");
		case EPhase::Day:			return TEXT("day");
		case EPhase::Night:			return TEXT("night");
		case EPhase::Over:			return TEXT("over");
		default:					return TEXT("?");
		}
	}

	/**
	 * Run seconds elapsed at ServerNow. The clock is stored as an anchor - so much elapsed at such a
	 * server time - plus a rate, so a change of rate (objectives, the console) only re-anchors it
	 * and every machine still agrees on where it is. Never before the anchor, never backwards.
	 */
	inline double Elapsed(bool bRunning, double ElapsedAtAnchor, double AnchorServerTime, double Rate, double ServerNow)
	{
		if (!bRunning)
		{
			return 0.0;
		}
		return ElapsedAtAnchor + FMath::Max(0.0, ServerNow - AnchorServerTime) * FMath::Max(0.0, Rate);
	}

	inline EPhase PhaseAt(bool bRunning, double Elapsed, double DaySeconds, double NightSeconds)
	{
		if (!bRunning)
		{
			return EPhase::NotStarted;
		}
		if (Elapsed < DaySeconds)
		{
			return EPhase::Day;
		}
		return Elapsed < DaySeconds + NightSeconds ? EPhase::Night : EPhase::Over;
	}

	/**
	 * The sun's height above the horizon, in degrees. Falls steadily from StartHeight to 0 at sunset,
	 * then on below the horizon to EndHeight as the night runs out, so it keeps getting darker:
	 * the GDD's "racing the dark". The lobby holds it at StartHeight.
	 */
	inline float SunHeight(bool bRunning, double Elapsed, double DaySeconds, double NightSeconds, float StartHeight, float EndHeight)
	{
		if (!bRunning || Elapsed <= 0.0)
		{
			return StartHeight;
		}
		if (Elapsed < DaySeconds)
		{
			return FMath::Lerp(StartHeight, 0.0f, float(Elapsed / FMath::Max(DaySeconds, 1.0)));
		}
		const float IntoNight = float(FMath::Clamp((Elapsed - DaySeconds) / FMath::Max(NightSeconds, 1.0), 0.0, 1.0));
		return FMath::Lerp(0.0f, EndHeight, IntoNight);
	}

	/**
	 * How dark it is, 0 (sun at or above the horizon) to 1 (sun at or below FullDarkHeight). Drives
	 * the moonlight and the eye's adjustment; sunset itself is left to the sky atmosphere.
	 */
	inline float Darkness(float SunHeightDegrees, float FullDarkHeight)
	{
		if (SunHeightDegrees >= 0.0f)
		{
			return 0.0f;
		}
		if (FullDarkHeight >= 0.0f)
		{
			return 1.0f;
		}
		return FMath::Clamp(SunHeightDegrees / FullDarkHeight, 0.0f, 1.0f);
	}

	/**
	 * How long the end of the run takes: the roar plays, the screen fades to black over the same
	 * time, and at its end everyone still out dies. The roar's own length when it has a sensible
	 * one; Fallback for no roar, or one that loops or has no fixed length (a Sound Cue choosing
	 * between takes can report none). Never under a second, so it reads as an ending, not a cut.
	 */
	inline float NightfallSeconds(float RoarDuration, float Fallback)
	{
		const bool bUsable = RoarDuration > 0.0f && RoarDuration < 60.0f;
		return FMath::Max(1.0f, bUsable ? RoarDuration : Fallback);
	}

	/**
	 * How long round over waits after the last death. A lost run holds its end screen ("The
	 * Dinosaurs have overwhelmed you") for NightfallHold; any other last death the usual beat.
	 */
	inline float RoundOverDelay(bool bLostToNightfall, float SpectateDelay, float NightfallHold)
	{
		return FMath::Max(0.0f, bLostToNightfall ? NightfallHold : SpectateDelay);
	}

	/** "4:12" - minutes and seconds left of Seconds, rounded up, for announcements and logs. */
	inline FString Clock(double Seconds)
	{
		const int32 Whole = FMath::Max(0, FMath::CeilToInt(Seconds));
		return FString::Printf(TEXT("%d:%02d"), Whole / 60, Whole % 60);
	}
}
