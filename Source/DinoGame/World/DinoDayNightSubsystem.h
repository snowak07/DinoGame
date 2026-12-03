#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "World/DinoDayNightRules.h"
#include "DinoDayNightSubsystem.generated.h"

class ADirectionalLight;
class APostProcessVolume;
class UDirectionalLightComponent;

/**
 * Lights this machine's world from the run clock (ADinoGameState::GetRunClock): the sun goes down
 * through the day and below the horizon through the night, a dim moonlight comes up as it gets
 * dark, and the eye is kept from adjusting the night away. Also announces sunset and nightfall.
 *
 * On every machine, from the replicated clock, so nothing about the light itself replicates and
 * every player sees the same time of day. Purely visual: the host's game mode decides when the
 * run is lost, not this.
 *
 * Works on the level's own sky setup: it moves the first movable directional light that lights the
 * sky atmosphere, and the sky, its sunset colours and the real-time sky light follow. The moon and
 * the exposure limit are added at runtime, so the level needs no changes. Tuning is
 * dino.DayNight.* (docs/CONSOLE.md).
 */
UCLASS()
class DINOGAME_API UDinoDayNightSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** For DinoSelfCheck: whether there is a sun to move, and where the rule says it should be. */
	bool HasSun() const { return Sun.IsValid(); }
	float GetExpectedSunHeight() const { return ExpectedSunHeight; }

	/** The sun's actual height above the horizon, read back from the light, in degrees. */
	float GetActualSunHeight() const;

	FString DescribeLight() const;

private:
	void FindSun();
	void ApplyLight(float SunHeight);
	void Announce(DinoDayNightRules::EPhase Phase, double SecondsLeft);

	TWeakObjectPtr<ADirectionalLight> Sun;
	float SunIntensity = 0.0f;
	float SunYaw = 0.0f;
	bool bLookedForSun = false;

	UPROPERTY(Transient)
	TObjectPtr<UDirectionalLightComponent> Moon;

	UPROPERTY(Transient)
	TObjectPtr<APostProcessVolume> NightEye;

	float ExpectedSunHeight = 0.0f;
	float LastDarkness = -1.0f;
	DinoDayNightRules::EPhase LastPhase = DinoDayNightRules::EPhase::NotStarted;
};
