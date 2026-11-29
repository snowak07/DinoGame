#pragma once

#include "CoreMinimal.h"

/**
 * When a teammate's nameplate shows and what it says, as plain functions with no engine state.
 * Applied by UDinoNameplates, reported by DinoSelfCheck, pinned by the unit tests.
 */
namespace DinoNameplateRules
{
	/** Why a nameplate is or is not on screen. */
	enum class EPlateVisibility : uint8
	{
		Shown,
		NoBody,			// dead, or no living character
		IsViewer,		// your own body, or the teammate you are watching through
		OutOfRange,
		OutOfSight,		// something blocks the view: a wall, a tree, a bush
		OffScreen,		// behind the camera
	};

	/**
	 * A nameplate shows only for a teammate you could see right now: alive (standing or down),
	 * not the one you are looking out of, within range, and with nothing in the way. Being down
	 * changes what it says, not when it shows: a downed teammate behind a wall is found by voice,
	 * not through the wall.
	 */
	inline EPlateVisibility Decide(bool bHasLivingBody, bool bIsViewer, float Distance, float Range, bool bInSight, bool bOnScreen)
	{
		if (!bHasLivingBody)
		{
			return EPlateVisibility::NoBody;
		}
		if (bIsViewer)
		{
			return EPlateVisibility::IsViewer;
		}
		if (Distance > Range)
		{
			return EPlateVisibility::OutOfRange;
		}
		if (!bInSight)
		{
			return EPlateVisibility::OutOfSight;
		}
		return bOnScreen ? EPlateVisibility::Shown : EPlateVisibility::OffScreen;
	}

	inline const TCHAR* Describe(EPlateVisibility Visibility)
	{
		switch (Visibility)
		{
		case EPlateVisibility::Shown:		return TEXT("shown");
		case EPlateVisibility::NoBody:		return TEXT("no living body");
		case EPlateVisibility::IsViewer:		return TEXT("the one you are looking out of");
		case EPlateVisibility::OutOfRange:	return TEXT("out of range");
		case EPlateVisibility::OutOfSight:	return TEXT("out of sight");
		case EPlateVisibility::OffScreen:	return TEXT("behind you");
		default:						return TEXT("?");
		}
	}

	/** Fully opaque until FadeLength short of Range, then fading to nothing at it. */
	inline float Opacity(float Distance, float Range, float FadeLength)
	{
		if (Distance >= Range)
		{
			return 0.0f;
		}
		const float FadeStart = Range - FMath::Max(FadeLength, 0.0f);
		if (Distance <= FadeStart || FadeLength <= 0.0f)
		{
			return 1.0f;
		}
		return FMath::Clamp((Range - Distance) / FadeLength, 0.0f, 1.0f);
	}

	/**
	 * Whether to show them as speaking: their voice is playing on this machine and was loud within
	 * the last HoldSeconds. The engine keeps a voice playing through pauses between sentences, so
	 * "playing" alone would stay on; the hold stops it flickering off between words.
	 */
	inline bool IsSpeaking(bool bVoicePlaying, double SecondsSinceLoud, double HoldSeconds)
	{
		return bVoicePlaying && SecondsSinceLoud >= 0.0 && SecondsSinceLoud <= HoldSeconds;
	}

	/**
	 * The line under a downed teammate's name: "DOWNED  23 s". Seconds left if nothing else hurts
	 * them, rounded up so it reads 1 s, not 0 s, in its last second.
	 */
	inline FString DownedLine(float BleedOut, float BleedOutFull, float FullSeconds)
	{
		const float Fraction = BleedOutFull > 0.0f ? FMath::Clamp(BleedOut / BleedOutFull, 0.0f, 1.0f) : 0.0f;
		return FString::Printf(TEXT("DOWNED  %d s"), FMath::CeilToInt(Fraction * FMath::Max(FullSeconds, 0.0f)));
	}
}
