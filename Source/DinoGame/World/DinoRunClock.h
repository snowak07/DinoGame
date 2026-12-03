#pragma once

#include "CoreMinimal.h"
#include "World/DinoDayNightRules.h"
#include "DinoRunClock.generated.h"

/**
 * The run's clock, replicated on ADinoGameState as one struct so a client never sees a new rate
 * with an old anchor. Only the host writes it (ADinoGameMode); everything else reads it through
 * these helpers, at the server's time (AGameStateBase::GetServerWorldTimeSeconds), so every
 * machine agrees on what time of day it is without any per-second traffic.
 */
USTRUCT(BlueprintType)
struct DINOGAME_API FDinoRunClock
{
	GENERATED_BODY()

	/** False in the lobby. */
	UPROPERTY()
	bool bRunning = false;

	UPROPERTY()
	float DaySeconds = 300.0f;

	UPROPERTY()
	float NightSeconds = 300.0f;

	/** Run seconds elapsed at AnchorServerTime. */
	UPROPERTY()
	double ElapsedAtAnchor = 0.0;

	/** Server world time the anchor was taken at. Seamless travel carries the world clock over, so this is never 0 at a round start. */
	UPROPERTY()
	double AnchorServerTime = 0.0;

	/** Run seconds per real second. 1 is normal; objectives or the console can change it. */
	UPROPERTY()
	float Rate = 1.0f;

	double ElapsedAt(double ServerNow) const
	{
		return DinoDayNightRules::Elapsed(bRunning, ElapsedAtAnchor, AnchorServerTime, Rate, ServerNow);
	}

	DinoDayNightRules::EPhase PhaseAt(double ServerNow) const
	{
		return DinoDayNightRules::PhaseAt(bRunning, ElapsedAt(ServerNow), DaySeconds, NightSeconds);
	}

	/** Seconds of run time left until sunset (Day) or until the run is lost (Night). */
	double SecondsLeftInPhase(double ServerNow) const
	{
		const double Elapsed = ElapsedAt(ServerNow);
		return Elapsed < DaySeconds ? DaySeconds - Elapsed : FMath::Max(0.0, DaySeconds + NightSeconds - Elapsed);
	}

	/** Re-anchors at ServerNow, so the elapsed time carries on from where it is at the new rate. */
	void SetRate(float NewRate, double ServerNow)
	{
		ElapsedAtAnchor = ElapsedAt(ServerNow);
		AnchorServerTime = ServerNow;
		Rate = FMath::Max(0.0f, NewRate);
	}

	/** Jumps the clock to Elapsed run seconds (the DinoTime command). */
	void JumpTo(double Elapsed, double ServerNow)
	{
		ElapsedAtAnchor = FMath::Max(0.0, Elapsed);
		AnchorServerTime = ServerNow;
	}
};
