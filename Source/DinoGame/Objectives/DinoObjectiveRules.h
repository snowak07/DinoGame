#pragma once

#include "CoreMinimal.h"
#include "Objectives/DinoObjectiveTypes.h"

/**
 * The run's objective as plain functions with no engine state: what stage the party is at, what
 * the screen tells them, and the small rules of using and carrying things. Applied by the
 * objective actors and ADinoGameMode, reported by DinoSelfCheck, pinned by the unit tests.
 *
 * The first objective (GDD "retrieval steps"): a boat part locked behind a generator. Starting the
 * generator sounds an alarm that draws the dinosaurs, and the part is released only when the alarm
 * stops - so the alarm is a cost the party has to sit through. The part, carried to camp, wins.
 */
namespace DinoObjectiveRules
{
	/** The stage, from the facts the host knows. Delivered wins over everything. */
	inline EDinoObjectiveStage StageFor(bool bHasSite, bool bGeneratorRunning, bool bPartLocked, bool bPartCarried, bool bPartDelivered)
	{
		if (bPartDelivered)
		{
			return EDinoObjectiveStage::Secured;
		}
		if (!bHasSite)
		{
			return EDinoObjectiveStage::None;
		}
		if (!bGeneratorRunning)
		{
			return EDinoObjectiveStage::StartGenerator;
		}
		if (bPartLocked)
		{
			return EDinoObjectiveStage::HoldOut;
		}
		return bPartCarried ? EDinoObjectiveStage::DeliverPart : EDinoObjectiveStage::TakePart;
	}

	/**
	 * The objective line on screen. No markers: finding the site is part of exploring (GDD). While
	 * carried, the carrier is told where to go and everyone else who has it.
	 */
	inline FString ObjectiveText(EDinoObjectiveStage Stage, bool bICarryIt, const FString& CarrierName)
	{
		switch (Stage)
		{
		case EDinoObjectiveStage::StartGenerator:	return TEXT("Find the generator and start it");
		case EDinoObjectiveStage::HoldOut:			return TEXT("Hold out until the alarm stops and the boat part is released");
		case EDinoObjectiveStage::TakePart:			return TEXT("Take the boat part");
		case EDinoObjectiveStage::DeliverPart:
			return bICarryIt ? FString(TEXT("Carry the boat part back to camp"))
				: FString::Printf(TEXT("Get the boat part back to camp - %s has it"), *CarrierName);
		case EDinoObjectiveStage::Secured:			return TEXT("The boat part is secured");
		default:									return FString();
		}
	}

	/**
	 * Holding the use key: progress after DeltaSeconds more, out of Seconds. Let go and it is lost
	 * (the caller starts again from 0), so a hold is a commitment: standing still, in the open.
	 */
	inline float AdvanceHold(float Progress, float DeltaSeconds, float Seconds)
	{
		return Seconds <= 0.0f ? 1.0f : FMath::Clamp(Progress + DeltaSeconds / Seconds, 0.0f, 1.0f);
	}

	/** Carrying slows you: walking speed times CarrySpeed, never faster and never to a standstill. */
	inline float CarryingSpeed(float BaseSpeed, bool bCarrying, float CarrySpeed)
	{
		return bCarrying ? BaseSpeed * FMath::Clamp(CarrySpeed, 0.1f, 1.0f) : BaseSpeed;
	}

	/**
	 * Close enough to use: from the user's eyes to the nearest point of the thing. The host allows
	 * a little more than the client's own trace, so a use the client started is not refused for a
	 * few centimetres of movement in between.
	 */
	inline bool InUseReach(float DistanceToNearestPoint, float Range, bool bHostCheck)
	{
		return DistanceToNearestPoint <= Range + (bHostCheck ? 100.0f : 0.0f);
	}

	/**
	 * Whether players can still be hurt. Not once the run is decided: a win is a win, and a lost run
	 * ends by nightfall, not by whatever was still on its way.
	 */
	inline bool TakesDamage(EDinoRunResult Result)
	{
		return Result == EDinoRunResult::None;
	}

	/** One of N objective sites, from a random draw in [0, N). -1 when there are none. */
	inline int32 PickSite(int32 SiteCount, int32 RandomDraw)
	{
		return SiteCount <= 0 ? -1 : FMath::Clamp(RandomDraw, 0, SiteCount - 1);
	}
}
