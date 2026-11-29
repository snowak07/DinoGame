#include "AI/DinoCreatureSoundComponent.h"

#include "AI/DinoAIControllerBase.h"
#include "AI/DinoAttackComponent.h"
#include "AI/DinoCreature.h"
#include "AI/DinoCreatureSoundRules.h"
#include "Components/AudioComponent.h"
#include "Components/CapsuleComponent.h"
#include "DinoGame.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "TimerManager.h"

namespace
{
	FString SoundName(EDinoCreatureSound Sound)
	{
		return UEnum::GetDisplayValueAsText(Sound).ToString();
	}
}

UDinoCreatureSoundComponent::UDinoCreatureSoundComponent()
{
	// Replicated only to carry MulticastPlay; it has no replicated properties.
	SetIsReplicatedByDefault(true);

	// Footsteps only, and only switched on in BeginPlay when there is a footstep to play.
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
}

void UDinoCreatureSoundComponent::BeginPlay()
{
	Super::BeginPlay();

	ADinoCreature* Creature = Cast<ADinoCreature>(GetOwner());
	const bool bServer = GetOwnerRole() == ROLE_Authority;

	if (Creature && bServer)
	{
		Creature->OnAwarenessChanged.AddDynamic(this, &UDinoCreatureSoundComponent::HandleAwarenessChanged);
		Creature->OnCreatureDamaged.AddDynamic(this, &UDinoCreatureSoundComponent::HandleDamaged);
		Creature->OnCreatureDied.AddDynamic(this, &UDinoCreatureSoundComponent::HandleDied);

		// Looked up here rather than through the creature, which caches it after its components
		// have begun play.
		if (UDinoAttackComponent* Attack = Creature->FindComponentByClass<UDinoAttackComponent>())
		{
			Attack->OnAttackPhaseChanged.AddDynamic(this, &UDinoCreatureSoundComponent::HandleAttackPhaseChanged);
		}

		if (DinoCreatureSoundRules::MakesIdleCalls(Creature->GetAwareness()))
		{
			ScheduleIdleCall();
		}
	}

	const bool bHasAudio = GetNetMode() != NM_DedicatedServer;
	SetComponentTickEnabled(bHasAudio && Footstep != nullptr);

	UE_LOG(LogDinoGame, Log, TEXT("%s sounds: %s. Footsteps %s; heard to %.0f m%s%s."), *GetNameSafe(GetOwner()), *DescribeSlots(),
		Footstep ? *FString::Printf(TEXT("every %.1f m"), StrideLength / 100.0f) : TEXT("off (no sound)"),
		(FullVolumeRadius + FalloffDistance) / 100.0f,
		Attenuation ? *FString::Printf(TEXT(" (from %s)"), *Attenuation->GetName()) : TEXT(""),
		!Attenuation && bMuffledByWalls ? TEXT(", muffled through walls and bushes") : TEXT(""));
}

void UDinoCreatureSoundComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(IdleCallTimer);
	}
	Super::EndPlay(EndPlayReason);
}

void UDinoCreatureSoundComponent::PlayEverywhere(EDinoCreatureSound Sound, const TCHAR* Why)
{
	if (GetOwnerRole() != ROLE_Authority || Sound == EDinoCreatureSound::None)
	{
		return;
	}

	// A dead creature makes no more noise than its death.
	const ADinoCreature* Creature = Cast<ADinoCreature>(GetOwner());
	if (Creature && Creature->IsDead() && Sound != EDinoCreatureSound::Death)
	{
		return;
	}

	UE_LOG(LogDinoGame, Log, TEXT("%s makes its %s sound: %s."), *GetNameSafe(GetOwner()), *SoundName(Sound), Why);

	// Sent even when the slot is empty, so the log on every machine shows the moment arriving.
	MulticastPlay(Sound);
}

void UDinoCreatureSoundComponent::MulticastPlay_Implementation(EDinoCreatureSound Sound)
{
	PlayHere(Sound);
}

void UDinoCreatureSoundComponent::PlayHere(EDinoCreatureSound Sound)
{
	AActor* Owner = GetOwner();
	if (!Owner || GetNetMode() == NM_DedicatedServer)
	{
		return;
	}

	USoundBase* Asset = GetSound(Sound);
	if (!Asset)
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s: %s sound arrived, but its slot is empty - silent."), *Owner->GetName(), *SoundName(Sound));
		return;
	}

	const UCapsuleComponent* Capsule = Owner->FindComponentByClass<UCapsuleComponent>();
	const float HalfHeight = Capsule ? Capsule->GetScaledCapsuleHalfHeight() : 0.0f;

	if (Sound == EDinoCreatureSound::Footstep)
	{
		UGameplayStatics::PlaySoundAtLocation(this, Asset, Owner->GetActorLocation() - FVector(0.0f, 0.0f, HalfHeight),
			FRotator::ZeroRotator, 1.0f, 1.0f, 0.0f, GetAttenuation());
		return;
	}

	if (Voice && Voice->IsPlaying())
	{
		Voice->Stop();
	}

	// From the head, not the middle of the body: on a T-Rex that is metres apart.
	const APawn* Pawn = Cast<APawn>(Owner);
	const FVector Mouth = Pawn ? Pawn->GetPawnViewLocation() - Owner->GetActorLocation() : FVector::ZeroVector;
	Voice = UGameplayStatics::SpawnSoundAttached(Asset, Owner->GetRootComponent(), NAME_None, Mouth,
		EAttachLocation::KeepRelativeOffset, true, 1.0f, 1.0f, 0.0f, GetAttenuation());

	UE_LOG(LogDinoGame, Log, TEXT("%s plays %s (%s)%s."), *Owner->GetName(), *SoundName(Sound), *Asset->GetName(),
		Voice ? TEXT("") : TEXT(" - no audio device, nothing heard"));
}

void UDinoCreatureSoundComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	const ACharacter* Character = Cast<ACharacter>(GetOwner());
	const UCharacterMovementComponent* Movement = Character ? Character->GetCharacterMovement() : nullptr;
	if (!Movement || !Movement->IsMovingOnGround())
	{
		// Airborne (a raptor's leap) is silent; landing starts the count again.
		StepCarried = 0.0f;
		return;
	}

	// Velocity rather than how far the actor moved, so a teleport is not a hundred footsteps. It
	// replicates to every machine with the movement, so each one keeps its own count.
	if (DinoCreatureSoundRules::StepsTaken(StepCarried, Character->GetVelocity().Size2D() * DeltaTime, StrideLength) > 0)
	{
		PlayHere(EDinoCreatureSound::Footstep);
	}
}

USoundAttenuation* UDinoCreatureSoundComponent::GetAttenuation()
{
	if (Attenuation)
	{
		return Attenuation;
	}
	if (RuntimeAttenuation)
	{
		return RuntimeAttenuation;
	}

	// Built the way player voices are (ADinoCharacter::GetVoiceAttenuation), so the two carry and
	// muffle alike.
	RuntimeAttenuation = NewObject<USoundAttenuation>(this, TEXT("RuntimeCreatureAttenuation"));
	FSoundAttenuationSettings& Settings = RuntimeAttenuation->Attenuation;
	Settings.bAttenuate = true;
	Settings.bSpatialize = true;
	Settings.AttenuationShape = EAttenuationShape::Sphere;
	Settings.AttenuationShapeExtents = FVector(FullVolumeRadius, 0.0f, 0.0f);
	Settings.FalloffDistance = FalloffDistance;
	Settings.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
	Settings.dBAttenuationAtMax = -36.0f;
	Settings.bEnableOcclusion = bMuffledByWalls;
	Settings.OcclusionTraceChannel = ECC_Visibility;
	Settings.OcclusionLowPassFilterFrequency = MuffledLowPassHz;
	Settings.OcclusionVolumeAttenuation = MuffledVolume;
	Settings.OcclusionInterpolationTime = 0.15f;
	return RuntimeAttenuation;
}

void UDinoCreatureSoundComponent::HandleAwarenessChanged(EDinoAwareness NewAwareness, EDinoAwareness OldAwareness)
{
	// Only the AI knows whether its player ever left its sight. Asked here, on the server, where
	// both it and this handler's sending half run.
	const APawn* Pawn = Cast<APawn>(GetOwner());
	const ADinoAIControllerBase* Brain = Pawn ? Cast<ADinoAIControllerBase>(Pawn->GetController()) : nullptr;
	const bool bNeverLostThem = Brain && (NewAwareness == EDinoAwareness::Hunting || NewAwareness == EDinoAwareness::Alerted
		? Brain->DidHuntResumeInSight()
		: Brain->HasHuntedInSight());

	const FString Why = FString::Printf(TEXT("%s -> %s"), *UEnum::GetDisplayValueAsText(OldAwareness).ToString(),
		*UEnum::GetDisplayValueAsText(NewAwareness).ToString());
	const EDinoCreatureSound Sound = DinoCreatureSoundRules::ForAwarenessChange(OldAwareness, NewAwareness, bNeverLostThem, bAlertedSinceCalm);
	if (Sound != EDinoCreatureSound::None)
	{
		PlayEverywhere(Sound, *Why);
	}
	else if (const EDinoCreatureSound Held = DinoCreatureSoundRules::ForAwarenessChange(OldAwareness, NewAwareness, false, false);
		Held != EDinoCreatureSound::None)
	{
		UE_LOG(LogDinoGame, Log, TEXT("%s holds its %s sound (%s): %s."), *GetNameSafe(GetOwner()), *SoundName(Held), *Why,
			bNeverLostThem ? TEXT("its player never left its sight") : TEXT("it already raised the alarm and has not calmed down since"));
	}

	if (Sound == EDinoCreatureSound::Alert)
	{
		bAlertedSinceCalm = true;
	}
	else if (NewAwareness == EDinoAwareness::Unaware && bAlertedSinceCalm)
	{
		bAlertedSinceCalm = false;
		UE_LOG(LogDinoGame, Log, TEXT("%s has calmed down (%s): its next sighting raises the alarm again."), *GetNameSafe(GetOwner()), *Why);
	}

	if (DinoCreatureSoundRules::MakesIdleCalls(NewAwareness))
	{
		ScheduleIdleCall();
	}
	else if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(IdleCallTimer);
	}
}

void UDinoCreatureSoundComponent::HandleAttackPhaseChanged(EDinoAttackPhase NewPhase, EDinoAttackPhase OldPhase)
{
	const EDinoCreatureSound Sound = DinoCreatureSoundRules::ForAttackPhaseChange(OldPhase, NewPhase);
	if (Sound != EDinoCreatureSound::None)
	{
		const FString Why = FString::Printf(TEXT("attack %s -> %s"), *UEnum::GetDisplayValueAsText(OldPhase).ToString(),
			*UEnum::GetDisplayValueAsText(NewPhase).ToString());
		PlayEverywhere(Sound, *Why);
	}
}

void UDinoCreatureSoundComponent::HandleDamaged(float Damage, AActor* DamageCauser)
{
	const FString Why = FString::Printf(TEXT("hit for %.0f by %s"), Damage, *GetNameSafe(DamageCauser));
	PlayEverywhere(EDinoCreatureSound::Hurt, *Why);
}

void UDinoCreatureSoundComponent::HandleDied()
{
	PlayEverywhere(EDinoCreatureSound::Death, TEXT("killed"));
}

void UDinoCreatureSoundComponent::ScheduleIdleCall()
{
	UWorld* World = GetWorld();
	if (!World || !IdleCall || World->GetTimerManager().IsTimerActive(IdleCallTimer))
	{
		return;
	}
	const float Delay = FMath::FRandRange(IdleCallMinSeconds, FMath::Max(IdleCallMinSeconds, IdleCallMaxSeconds));
	World->GetTimerManager().SetTimer(IdleCallTimer, this, &UDinoCreatureSoundComponent::MakeIdleCall, Delay, false);
}

void UDinoCreatureSoundComponent::MakeIdleCall()
{
	const ADinoCreature* Creature = Cast<ADinoCreature>(GetOwner());
	if (Creature && DinoCreatureSoundRules::MakesIdleCalls(Creature->GetAwareness()))
	{
		PlayEverywhere(EDinoCreatureSound::IdleCall, TEXT("idle"));
		ScheduleIdleCall();
	}
}

USoundBase* UDinoCreatureSoundComponent::GetSound(EDinoCreatureSound Sound) const
{
	switch (Sound)
	{
	case EDinoCreatureSound::IdleCall:		return IdleCall;
	case EDinoCreatureSound::Curious:		return Curious;
	case EDinoCreatureSound::Alert:			return Alert;
	case EDinoCreatureSound::LostTarget:	return LostTarget;
	case EDinoCreatureSound::Sniff:			return Sniff;
	case EDinoCreatureSound::Windup:		return Windup;
	case EDinoCreatureSound::Pounce:		return Pounce;
	case EDinoCreatureSound::Catch:			return Catch;
	case EDinoCreatureSound::Hurt:			return Hurt;
	case EDinoCreatureSound::Death:			return Death;
	case EDinoCreatureSound::Footstep:		return Footstep;
	default:								return nullptr;
	}
}

FString UDinoCreatureSoundComponent::DescribeSlots() const
{
	TArray<FString> Set, Empty;
	const UEnum* Enum = StaticEnum<EDinoCreatureSound>();
	for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
	{
		const EDinoCreatureSound Sound = static_cast<EDinoCreatureSound>(Enum->GetValueByIndex(Index));
		if (Sound != EDinoCreatureSound::None)
		{
			(GetSound(Sound) ? Set : Empty).Add(SoundName(Sound));
		}
	}
	return FString::Printf(TEXT("set: %s; empty: %s"), Set.IsEmpty() ? TEXT("none") : *FString::Join(Set, TEXT(", ")),
		Empty.IsEmpty() ? TEXT("none") : *FString::Join(Empty, TEXT(", ")));
}

bool UDinoCreatureSoundComponent::SoundFromString(const FString& Text, EDinoCreatureSound& OutSound)
{
	const FString Wanted = Text.Replace(TEXT(" "), TEXT(""));
	if (Wanted.IsEmpty())
	{
		return false;
	}
	const UEnum* Enum = StaticEnum<EDinoCreatureSound>();
	for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
	{
		const EDinoCreatureSound Sound = static_cast<EDinoCreatureSound>(Enum->GetValueByIndex(Index));
		const FString Name = SoundName(Sound).Replace(TEXT(" "), TEXT(""));
		if (Sound != EDinoCreatureSound::None && Name.StartsWith(Wanted, ESearchCase::IgnoreCase))
		{
			OutSound = Sound;
			return true;
		}
	}
	return false;
}
