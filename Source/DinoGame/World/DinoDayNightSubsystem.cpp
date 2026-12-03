#include "World/DinoDayNightSubsystem.h"

#include "Components/DirectionalLightComponent.h"
#include "DinoGame.h"
#include "DinoGameState.h"
#include "Engine/DirectionalLight.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"

namespace
{
	TAutoConsoleVariable<float> CVarStartSunHeight(TEXT("dino.DayNight.StartSunHeight"), 40.0f,
		TEXT("The sun's height (degrees above the horizon) when a run starts, and in the lobby. It sets at the end of the day. Default 40. This machine."));

	TAutoConsoleVariable<float> CVarEndSunHeight(TEXT("dino.DayNight.EndSunHeight"), -20.0f,
		TEXT("How far below the horizon (degrees, negative) the sun has gone when the night runs out. Default -20. This machine."));

	TAutoConsoleVariable<float> CVarFullDarkHeight(TEXT("dino.DayNight.FullDarkHeight"), -10.0f,
		TEXT("Sun height (degrees, negative) at which it is fully dark: the moonlight is at full strength and the eye stops adjusting. Default -10. This machine."));

	TAutoConsoleVariable<float> CVarMoonLux(TEXT("dino.DayNight.MoonLux"), 0.5f,
		TEXT("Strength (lux) of the moonlight at full dark. Raise it if night is too dark to play, lower it for more dread. Default 0.5. This machine."));

	TAutoConsoleVariable<float> CVarNightMinEV100(TEXT("dino.DayNight.NightMinEV100"), -1.0f,
		TEXT("At full dark, the darkest scene the eye adjusts to (EV100). Higher keeps night darker; the engine's default is -10, which adjusts the night away. Default -1. This machine."));

	/** The eye's lower limit by day: the engine's own default with the extended luminance range on. */
	constexpr float DayMinEV100 = -10.0f;

	/** Below the horizon the sun fades out over this many degrees, so it never lights the world from underneath. */
	constexpr float SunFadeDegrees = 3.0f;

	const FLinearColor MoonColour(0.55f, 0.65f, 1.0f);
}

bool UDinoDayNightSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	// Game and PIE worlds only: never the editor's own level view. And never where nothing renders.
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE)
		&& !IsRunningDedicatedServer() && Super::ShouldCreateSubsystem(Outer);
}

TStatId UDinoDayNightSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UDinoDayNightSubsystem, STATGROUP_Tickables);
}

void UDinoDayNightSubsystem::FindSun()
{
	bLookedForSun = true;
	UWorld* World = GetWorld();
	for (TActorIterator<ADirectionalLight> It(World); World && It; ++It)
	{
		const UDirectionalLightComponent* Light = Cast<UDirectionalLightComponent>(It->GetLightComponent());
		if (!Light || Light->Mobility != EComponentMobility::Movable)
		{
			continue;
		}
		// The sky's own sun if there is one; otherwise any movable directional light.
		if (!Sun.IsValid() || Light->IsUsedAsAtmosphereSunLight())
		{
			Sun = *It;
			SunIntensity = Light->Intensity;
			SunYaw = It->GetActorRotation().Yaw;
		}
	}

	if (Sun.IsValid())
	{
		UE_LOG(LogDinoGame, Log, TEXT("Day/night: the sun is %s (%.1f lux, facing %.0f deg)."), *Sun->GetName(), SunIntensity, SunYaw);
	}
	else
	{
		UE_LOG(LogDinoGame, Warning, TEXT("Day/night: this map has no movable directional light, so the time of day cannot be shown. The run clock still runs."));
	}
}

void UDinoDayNightSubsystem::Tick(float DeltaTime)
{
	UWorld* World = GetWorld();
	const ADinoGameState* GameState = World ? World->GetGameState<ADinoGameState>() : nullptr;
	if (!GameState)
	{
		return;	// the main menu, or still loading
	}

	if (!bLookedForSun)
	{
		FindSun();
	}

	const FDinoRunClock& Clock = GameState->GetRunClock();
	const double Now = GameState->GetServerWorldTimeSeconds();
	const double Elapsed = Clock.ElapsedAt(Now);

	ExpectedSunHeight = DinoDayNightRules::SunHeight(Clock.bRunning, Elapsed, Clock.DaySeconds, Clock.NightSeconds,
		CVarStartSunHeight.GetValueOnGameThread(), CVarEndSunHeight.GetValueOnGameThread());
	ApplyLight(ExpectedSunHeight);

	const DinoDayNightRules::EPhase Phase = Clock.PhaseAt(Now);
	if (Phase != LastPhase)
	{
		Announce(Phase, Clock.SecondsLeftInPhase(Now));
		LastPhase = Phase;
	}
}

void UDinoDayNightSubsystem::ApplyLight(float SunHeight)
{
	UWorld* World = GetWorld();
	const float Darkness = DinoDayNightRules::Darkness(SunHeight, CVarFullDarkHeight.GetValueOnGameThread());

	if (ADirectionalLight* SunActor = Sun.Get())
	{
		// Pitch points the light down at the ground; the level's own compass direction is kept.
		SunActor->SetActorRotation(FRotator(-SunHeight, SunYaw, 0.0f));
		if (UDirectionalLightComponent* Light = Cast<UDirectionalLightComponent>(SunActor->GetLightComponent()))
		{
			const float Fade = SunHeight >= 0.0f ? 1.0f : FMath::Clamp(1.0f + SunHeight / SunFadeDegrees, 0.0f, 1.0f);
			Light->SetIntensity(SunIntensity * Fade);
		}
	}

	if (!World || (FMath::IsNearlyEqual(Darkness, LastDarkness, 0.001f) && (Darkness == 0.0f || Moon)))
	{
		return;
	}
	LastDarkness = Darkness;

	// The moon: its own light rather than the sun turned round, so the sky stays dark - it does not
	// light the atmosphere - while the ground gets a little blue light to play by.
	if (!Moon && Darkness > 0.0f)
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags = RF_Transient;
		AActor* Holder = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		Moon = NewObject<UDirectionalLightComponent>(Holder, TEXT("Moonlight"));
		Moon->SetMobility(EComponentMobility::Movable);
		Moon->SetLightColor(MoonColour);
		Moon->SetAtmosphereSunLight(false);
		Moon->SetCastShadows(true);
		Holder->SetRootComponent(Moon);
		Moon->RegisterComponent();
		Holder->SetActorRotation(FRotator(-35.0f, SunYaw + 150.0f, 0.0f));

		NightEye = World->SpawnActor<APostProcessVolume>(APostProcessVolume::StaticClass(), FTransform::Identity, Params);
		if (NightEye)
		{
			NightEye->bUnbound = true;
			NightEye->Priority = 100.0f;
		}
		UE_LOG(LogDinoGame, Log, TEXT("Day/night: dusk - moonlight and night exposure added."));
	}

	if (Moon)
	{
		Moon->SetIntensity(CVarMoonLux.GetValueOnGameThread() * Darkness);
	}
	if (NightEye)
	{
		// Without a limit the eye adjusts until the night looks like an overcast day.
		NightEye->Settings.bOverride_AutoExposureMinBrightness = Darkness > 0.0f;
		NightEye->Settings.AutoExposureMinBrightness = FMath::Lerp(DayMinEV100, CVarNightMinEV100.GetValueOnGameThread(), Darkness);
	}
}

void UDinoDayNightSubsystem::Announce(DinoDayNightRules::EPhase Phase, double SecondsLeft)
{
	using namespace DinoDayNightRules;
	switch (Phase)
	{
	case EPhase::Day:
		DinoScreenLog(FString::Printf(TEXT("Sunset in %s. Get back before nightfall."), *Clock(SecondsLeft)), FColor(255, 210, 120), 8.0f);
		break;
	case EPhase::Night:
		DinoScreenLog(FString::Printf(TEXT("The sun has set. %s until the night takes you."), *Clock(SecondsLeft)), FColor(255, 140, 80), 8.0f);
		break;
	case EPhase::Over:
		DinoScreenLog(TEXT("Night has fallen."), FColor(255, 80, 60), 8.0f);
		break;
	default:
		break;
	}
	UE_LOG(LogDinoGame, Log, TEXT("Day/night: %s -> %s, %s left in it; %s."), Describe(LastPhase), Describe(Phase), *Clock(SecondsLeft), *DescribeLight());
}

float UDinoDayNightSubsystem::GetActualSunHeight() const
{
	return Sun.IsValid() ? -Sun->GetActorRotation().Pitch : 0.0f;
}

FString UDinoDayNightSubsystem::DescribeLight() const
{
	if (!Sun.IsValid())
	{
		return TEXT("no movable sun in this map");
	}
	return FString::Printf(TEXT("sun %.1f deg (rule %.1f), darkness %.2f, moon %.2f lux"), GetActualSunHeight(), ExpectedSunHeight,
		FMath::Max(LastDarkness, 0.0f), Moon ? Moon->Intensity : 0.0f);
}
