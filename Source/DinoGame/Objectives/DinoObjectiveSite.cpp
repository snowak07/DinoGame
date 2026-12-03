#include "Objectives/DinoObjectiveSite.h"

#include "AI/DinoNoiseSubsystem.h"
#include "Components/AudioComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DinoCharacter.h"
#include "DinoGame.h"
#include "DinoGameMode.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Net/UnrealNetwork.h"
#include "Objectives/DinoBoatPart.h"
#include "Objectives/DinoObjectiveTuning.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"

ADinoObjectiveSite::ADinoObjectiveSite()
{
	bReplicates = true;
	bAlwaysRelevant = true;	// the alarm and the objective are everyone's business, at any range

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;

	Generator = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Generator"));
	Generator->SetupAttachment(Root);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (Cube.Succeeded())
	{
		Generator->SetStaticMesh(Cube.Object);
		Generator->SetRelativeScale3D(FVector(1.0f, 0.7f, 0.8f));
		Generator->SetRelativeLocation(FVector(0.0f, 0.0f, 40.0f));
	}

	PartSpawn = CreateDefaultSubobject<USceneComponent>(TEXT("PartSpawn"));
	PartSpawn->SetupAttachment(Root);
	PartSpawn->SetRelativeLocation(FVector(150.0f, 0.0f, 25.0f));

	PartClass = ADinoBoatPart::StaticClass();
}

void ADinoObjectiveSite::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(ADinoObjectiveSite, bActive);
	DOREPLIFETIME(ADinoObjectiveSite, bRunning);
	DOREPLIFETIME(ADinoObjectiveSite, bAlarmOn);
	DOREPLIFETIME(ADinoObjectiveSite, bCranking);
	DOREPLIFETIME(ADinoObjectiveSite, Part);
}

void ADinoObjectiveSite::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(AlarmTimer);
	}
	Super::EndPlay(EndPlayReason);
}

// --- The generator ---------------------------------------------------------------------------

FString ADinoObjectiveSite::GetUsePrompt(const ADinoCharacter& User) const
{
	return bActive && !bRunning ? FString(TEXT("Hold E to start the generator")) : FString();
}

bool ADinoObjectiveSite::CanBeUsedBy(const ADinoCharacter& User, FString& OutWhyNot) const
{
	if (!bActive)
	{
		OutWhyNot = TEXT("this site is not in use this round");
	}
	else if (bRunning)
	{
		OutWhyNot = TEXT("the generator is already running");
	}
	else if (User.IsRestrained())
	{
		OutWhyNot = TEXT("they are pinned");
	}
	return OutWhyNot.IsEmpty();
}

float ADinoObjectiveSite::GetUseSeconds(const ADinoCharacter& User) const
{
	return DinoObjectiveTuning::GeneratorSeconds();
}

void ADinoObjectiveSite::CompleteUse(ADinoCharacter& User)
{
	StartGenerator(&User);
}

void ADinoObjectiveSite::OnUseBegan(ADinoCharacter& User)
{
	++Crankers;
	if (!bCranking)
	{
		bCranking = true;
		ApplyCranking();
		ForceNetUpdate();
	}
}

void ADinoObjectiveSite::OnUseEnded(ADinoCharacter* User, bool bFinished)
{
	Crankers = FMath::Max(0, Crankers - 1);
	// Started: the crank gives way to the start sound, whoever else was still holding.
	if (bCranking && (Crankers == 0 || bFinished))
	{
		bCranking = false;
		Crankers = 0;
		ApplyCranking();
		ForceNetUpdate();
	}
}

void ADinoObjectiveSite::OnRep_Cranking()
{
	ApplyCranking();
}

void ADinoObjectiveSite::ApplyCranking()
{
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	if (bCranking && CrankSound && !CrankAudio)
	{
		CrankAudio = UGameplayStatics::SpawnSoundAttached(CrankSound, Generator, NAME_None, FVector::ZeroVector,
			EAttachLocation::KeepRelativeOffset, true, 1.0f, 1.0f, 0.0f, MakeAttenuation(AlarmHearingDistance / 3.0f));
	}
	else if (!bCranking && CrankAudio)
	{
		CrankAudio->Stop();
		CrankAudio = nullptr;
	}
	UE_LOG(LogDinoGame, Log, TEXT("Objective: %s cranking %s (%s)."), *GetName(), bCranking ? TEXT("started") : TEXT("stopped"),
		CrankSound ? *CrankSound->GetName() : TEXT("no crank sound set"));
}

void ADinoObjectiveSite::SetActive(bool bInActive)
{
	if (!HasAuthority())
	{
		return;
	}
	bActive = bInActive;
	ApplyActive();

	if (bActive && !Part && PartClass)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Params.Owner = this;
		Part = GetWorld()->SpawnActor<ADinoBoatPart>(PartClass, PartSpawn->GetComponentTransform(), Params);
	}
	ForceNetUpdate();
	UE_LOG(LogDinoGame, Log, TEXT("Objective: site %s %s."), *GetName(),
		bActive ? *FString::Printf(TEXT("chosen this round, part %s waiting locked"), *GetNameSafe(Part)) : TEXT("not used this round - hidden"));
}

void ADinoObjectiveSite::StartGenerator(ADinoCharacter* Starter)
{
	if (!HasAuthority() || !bActive || bRunning)
	{
		return;
	}
	bRunning = true;
	bAlarmOn = DinoObjectiveTuning::AlarmSeconds() > 0.0f;
	StartedBy = Starter;
	AlarmEndsAt = GetWorld()->GetTimeSeconds() + DinoObjectiveTuning::AlarmSeconds();
	ApplySounds(true);
	ForceNetUpdate();

	UE_LOG(LogDinoGame, Log, TEXT("Objective: %s started the generator at %s. Alarm for %.0f s, carrying %.0f m every %.1f s; the part is released when it stops."),
		*GetNameSafe(Starter), *GetName(), DinoObjectiveTuning::AlarmSeconds(), DinoObjectiveTuning::AlarmRange() / 100.0f,
		DinoObjectiveTuning::AlarmPulseSeconds());

	NotifyObjectiveChanged(TEXT("the generator started"));
	if (bAlarmOn)
	{
		AlarmPulse();
		GetWorld()->GetTimerManager().SetTimer(AlarmTimer, this, &ADinoObjectiveSite::AlarmPulse, DinoObjectiveTuning::AlarmPulseSeconds(), true);
	}
	else
	{
		EndAlarm(TEXT("the alarm is set to 0 s"));	// no alarm to sit out
	}
}

void ADinoObjectiveSite::AlarmPulse()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	if (World->GetTimeSeconds() >= AlarmEndsAt)
	{
		EndAlarm(TEXT("it ran its time"));
		return;
	}

	// A noise needs a player behind it: creatures search for someone. Whoever started it, while
	// they live; otherwise the living player nearest the generator.
	ADinoCharacter* Blamed = StartedBy.Get();
	if (!Blamed || !Blamed->IsAlive())
	{
		Blamed = nullptr;
		float Nearest = TNumericLimits<float>::Max();
		for (TActorIterator<ADinoCharacter> It(World); It; ++It)
		{
			const float Distance = FVector::Dist(It->GetActorLocation(), GetActorLocation());
			if (It->IsAlive() && It->GetController() && Distance < Nearest)
			{
				Nearest = Distance;
				Blamed = *It;
			}
		}
	}
	if (!Blamed)
	{
		return;
	}
	if (UDinoNoiseSubsystem* Noise = World->GetSubsystem<UDinoNoiseSubsystem>())
	{
		Noise->ReportNoise(Generator->GetComponentLocation(), DinoObjectiveTuning::AlarmRange(), Blamed, TEXT("alarm"),
			TEXT("generator alarm"), TEXT("the generator's alarm"));
	}
}

void ADinoObjectiveSite::EndAlarm(const TCHAR* Why)
{
	if (!HasAuthority() || !bRunning)
	{
		return;
	}
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(AlarmTimer);
	}
	if (bAlarmOn)
	{
		bAlarmOn = false;
		ApplySounds(false);
		ForceNetUpdate();
	}
	UE_LOG(LogDinoGame, Log, TEXT("Objective: the alarm at %s has stopped (%s); the part is released."), *GetName(), Why);
	if (Part)
	{
		Part->Unlock();	// tells the game mode, which moves the stage on to "take the part"
	}
}

// --- Every machine ---------------------------------------------------------------------------

void ADinoObjectiveSite::OnRep_Active()
{
	ApplyActive();
}

void ADinoObjectiveSite::OnRep_Running()
{
	ApplySounds(true);
}

void ADinoObjectiveSite::OnRep_AlarmOn()
{
	ApplySounds(false);
}

void ADinoObjectiveSite::ApplyActive()
{
	SetActorHiddenInGame(!bActive);
	SetActorEnableCollision(bActive);
}

USoundAttenuation* ADinoObjectiveSite::MakeAttenuation(float Distance)
{
	USoundAttenuation* Attenuation = NewObject<USoundAttenuation>(this);
	FSoundAttenuationSettings& Settings = Attenuation->Attenuation;
	Settings.bAttenuate = true;
	Settings.bSpatialize = true;
	Settings.AttenuationShape = EAttenuationShape::Sphere;
	Settings.AttenuationShapeExtents = FVector(400.0f, 0.0f, 0.0f);
	Settings.FalloffDistance = FMath::Max(100.0f, Distance - 400.0f);
	Settings.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
	Settings.dBAttenuationAtMax = -36.0f;
	// Muffled through walls, as voices and creatures are.
	Settings.bEnableOcclusion = true;
	Settings.OcclusionTraceChannel = ECC_Visibility;
	Settings.OcclusionLowPassFilterFrequency = 1500.0f;
	Settings.OcclusionVolumeAttenuation = 0.5f;
	Settings.OcclusionInterpolationTime = 0.15f;
	return Attenuation;
}

void ADinoObjectiveSite::ApplySounds(bool bJustStarted)
{
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	const FVector At = Generator->GetComponentLocation();

	if (bRunning && bJustStarted && StartSound)
	{
		UGameplayStatics::PlaySoundAtLocation(this, StartSound, At, FRotator::ZeroRotator, 1.0f, 1.0f, 0.0f, MakeAttenuation(AlarmHearingDistance / 3.0f));
	}
	if (bRunning && HumSound && !HumAudio)
	{
		HumAudio = UGameplayStatics::SpawnSoundAttached(HumSound, Generator, NAME_None, FVector::ZeroVector,
			EAttachLocation::KeepRelativeOffset, true, 1.0f, 1.0f, 0.0f, MakeAttenuation(AlarmHearingDistance / 3.0f));
	}
	if (bAlarmOn && AlarmSound && !AlarmAudio)
	{
		AlarmAudio = UGameplayStatics::SpawnSoundAttached(AlarmSound, Generator, NAME_None, FVector::ZeroVector,
			EAttachLocation::KeepRelativeOffset, true, 1.0f, 1.0f, 0.0f, MakeAttenuation(AlarmHearingDistance));
	}
	if (!bAlarmOn && AlarmAudio)
	{
		AlarmAudio->Stop();
		AlarmAudio = nullptr;
	}

	UE_LOG(LogDinoGame, Log, TEXT("Objective: %s sounds - running %s, alarm %s (start %s, hum %s, alarm %s)."), *GetName(),
		bRunning ? TEXT("yes") : TEXT("no"), bAlarmOn ? TEXT("on") : TEXT("off"),
		StartSound ? *StartSound->GetName() : TEXT("empty"), HumSound ? *HumSound->GetName() : TEXT("empty"),
		AlarmSound ? *AlarmSound->GetName() : TEXT("empty"));
}

void ADinoObjectiveSite::NotifyObjectiveChanged(const TCHAR* Why) const
{
	if (ADinoGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<ADinoGameMode>() : nullptr)
	{
		GameMode->OnObjectiveChanged(Why);
	}
}

FString ADinoObjectiveSite::DescribeState() const
{
	if (!bActive)
	{
		return FString::Printf(TEXT("%s not in use"), *GetName());
	}
	return FString::Printf(TEXT("%s: generator %s%s"), *GetName(), bRunning ? TEXT("running") : TEXT("off"),
		bAlarmOn ? TEXT(", alarm sounding") : TEXT(""));
}
