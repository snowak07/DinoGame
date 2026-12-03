#include "Objectives/DinoUseComponent.h"

#include "DinoCharacter.h"
#include "DinoGame.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Net/UnrealNetwork.h"
#include "Objectives/DinoBoatPart.h"
#include "Objectives/DinoObjectiveRules.h"
#include "Objectives/DinoObjectiveTuning.h"
#include "Objectives/DinoUsable.h"
#include "TimerManager.h"

namespace
{
	/** How often the host steps a hold, and the player's machine re-traces what it looks at. */
	constexpr float UseTickSeconds = 0.1f;
	constexpr double FocusTraceSeconds = 0.1;
}

UDinoUseComponent::UDinoUseComponent()
{
	SetIsReplicatedByDefault(true);
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

void UDinoUseComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(UDinoUseComponent, Carried);
	DOREPLIFETIME_CONDITION(UDinoUseComponent, UseProgress, COND_OwnerOnly);
}

ADinoCharacter* UDinoUseComponent::GetCharacter() const
{
	return Cast<ADinoCharacter>(GetOwner());
}

void UDinoUseComponent::BeginPlay()
{
	Super::BeginPlay();

	if (const ADinoCharacter* Character = GetCharacter())
	{
		if (const UCharacterMovementComponent* Movement = Character->GetCharacterMovement())
		{
			BaseWalkSpeed = Movement->MaxWalkSpeed;
			BaseCrouchSpeed = Movement->MaxWalkSpeedCrouched;
		}
	}
	// What it carries may have replicated in before it began play.
	if (IsCarrying())
	{
		ApplyCarrySpeed();
	}
}

void UDinoUseComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	// Only the player looking needs to know what they are looking at.
	const ADinoCharacter* Character = GetCharacter();
	const UWorld* World = GetWorld();
	if (!Character || !World || !Character->IsLocallyControlled())
	{
		return;
	}
	const double Now = World->GetRealTimeSeconds();
	if (Now >= NextFocusTrace)
	{
		NextFocusTrace = Now + FocusTraceSeconds;
		Focus = (Character->IsStanding() && !IsCarrying()) ? TraceForUsable() : nullptr;
	}
}

AActor* UDinoUseComponent::TraceForUsable() const
{
	const ADinoCharacter* Character = GetCharacter();
	const UWorld* World = GetWorld();
	if (!Character || !World)
	{
		return nullptr;
	}

	FVector Eyes;
	FRotator View;
	Character->GetActorEyesViewPoint(Eyes, View);

	FCollisionQueryParams Params(SCENE_QUERY_STAT(DinoUseTrace), false, Character);
	if (Carried)
	{
		Params.AddIgnoredActor(Carried);
	}
	FHitResult Hit;
	const FVector End = Eyes + View.Vector() * DinoObjectiveTuning::UseRange();
	if (!World->LineTraceSingleByChannel(Hit, Eyes, End, ECC_Visibility, Params))
	{
		return nullptr;
	}
	AActor* HitActor = Hit.GetActor();
	return HitActor && HitActor->Implements<UDinoUsable>() ? HitActor : nullptr;
}

bool UDinoUseComponent::CanReach(const ADinoCharacter& User, const AActor& Target, bool bHostCheck)
{
	const FVector Eyes = User.GetPawnViewLocation();
	const FBox Bounds = Target.GetComponentsBoundingBox(true);
	const float Distance = Bounds.IsValid ? FMath::Sqrt(Bounds.ComputeSquaredDistanceToPoint(Eyes)) : FVector::Dist(Eyes, Target.GetActorLocation());
	return DinoObjectiveRules::InUseReach(Distance, DinoObjectiveTuning::UseRange(), bHostCheck);
}

FString UDinoUseComponent::GetPrompt() const
{
	if (IsCarrying())
	{
		return TEXT("Press E to drop the boat part");
	}
	const ADinoCharacter* Character = GetCharacter();
	const IDinoUsable* Usable = Cast<IDinoUsable>(Focus.Get());
	return Character && Usable ? Usable->GetUsePrompt(*Character) : FString();
}

void UDinoUseComponent::PressUse()
{
	if (IsCarrying())
	{
		ServerDrop();
		return;
	}
	if (AActor* Target = Focus.Get())
	{
		ServerBeginUse(Target);
	}
}

void UDinoUseComponent::ReleaseUse()
{
	ServerStopUse();
}

void UDinoUseComponent::ServerDrop_Implementation()
{
	DropCarried(TEXT("they put it down"));
}

void UDinoUseComponent::ServerStopUse_Implementation()
{
	StopUse(TEXT("let go of the key"));
}

void UDinoUseComponent::ServerBeginUse_Implementation(AActor* Target)
{
	ADinoCharacter* Character = GetCharacter();
	IDinoUsable* Usable = Cast<IDinoUsable>(Target);
	if (!Character || !Usable)
	{
		return;
	}

	StopUse(TEXT("started something else"));

	FString WhyNot;
	if (!Character->IsStanding())
	{
		WhyNot = TEXT("not on their feet");
	}
	else if (IsCarrying())
	{
		WhyNot = TEXT("their hands are full");
	}
	else if (!CanReach(*Character, *Target, true))
	{
		WhyNot = TEXT("out of reach");
	}
	if (!WhyNot.IsEmpty() || !Usable->CanBeUsedBy(*Character, WhyNot))
	{
		UE_LOG(LogDinoGame, Log, TEXT("Use: %s can't use %s - %s."), *Character->GetName(), *Target->GetName(), *WhyNot);
		return;
	}

	UseSeconds = Usable->GetUseSeconds(*Character);
	if (UseSeconds <= 0.0f)
	{
		UE_LOG(LogDinoGame, Log, TEXT("Use: %s uses %s."), *Character->GetName(), *Target->GetName());
		Usable->CompleteUse(*Character);
		return;
	}

	UseTarget = Target;
	UseProgress = 0.0f;
	GetWorld()->GetTimerManager().SetTimer(UseTimer, this, &UDinoUseComponent::UseTick, UseTickSeconds, true);
	Usable->OnUseBegan(*Character);
	UE_LOG(LogDinoGame, Log, TEXT("Use: %s starts on %s (%.1f s hold)."), *Character->GetName(), *Target->GetName(), UseSeconds);
}

void UDinoUseComponent::UseTick()
{
	ADinoCharacter* Character = GetCharacter();
	AActor* Target = UseTarget.Get();
	IDinoUsable* Usable = Cast<IDinoUsable>(Target);
	if (!Character || !Usable)
	{
		StopUse(TEXT("it is gone"));
		return;
	}

	// Everything again, every step, as a revive is checked: a hold is only as good as its last tick.
	FString WhyNot;
	if (!Character->IsStanding())
	{
		StopUse(TEXT("they went down"));
		return;
	}
	if (!CanReach(*Character, *Target, true))
	{
		StopUse(TEXT("they moved out of reach"));
		return;
	}
	if (!Usable->CanBeUsedBy(*Character, WhyNot))
	{
		StopUse(*WhyNot);
		return;
	}

	UseProgress = DinoObjectiveRules::AdvanceHold(UseProgress, UseTickSeconds, UseSeconds);
	if (UseProgress >= 1.0f)
	{
		GetWorld()->GetTimerManager().ClearTimer(UseTimer);
		UseTarget.Reset();
		UseProgress = 0.0f;
		UE_LOG(LogDinoGame, Log, TEXT("Use: %s finished on %s."), *Character->GetName(), *Target->GetName());
		Usable->OnUseEnded(Character, true);
		Usable->CompleteUse(*Character);
	}
}

void UDinoUseComponent::StopUse(const TCHAR* Why)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(UseTimer);
	}
	if (AActor* Target = UseTarget.Get())
	{
		UE_LOG(LogDinoGame, Log, TEXT("Use: %s stopped on %s at %.0f%% - %s."), *GetNameSafe(GetOwner()), *Target->GetName(),
			UseProgress * 100.0f, Why);
		if (IDinoUsable* Usable = Cast<IDinoUsable>(Target))
		{
			Usable->OnUseEnded(GetCharacter(), false);
		}
	}
	UseTarget.Reset();
	UseProgress = 0.0f;
}

void UDinoUseComponent::SetCarried(ADinoBoatPart* Part)
{
	if (GetOwnerRole() != ROLE_Authority)
	{
		return;
	}
	Carried = Part;
	ApplyCarrySpeed();
	if (Part)
	{
		StopUse(TEXT("picked something up"));
	}
	if (AActor* Owner = GetOwner())
	{
		Owner->ForceNetUpdate();
	}
}

void UDinoUseComponent::DropCarried(const TCHAR* Why)
{
	if (GetOwnerRole() == ROLE_Authority && Carried)
	{
		Carried->Drop(Why);	// calls SetCarried(nullptr) back
	}
}

void UDinoUseComponent::OnRep_Carried()
{
	ApplyCarrySpeed();
}

void UDinoUseComponent::ApplyCarrySpeed()
{
	ADinoCharacter* Character = GetCharacter();
	UCharacterMovementComponent* Movement = Character ? Character->GetCharacterMovement() : nullptr;
	if (!Movement)
	{
		return;
	}
	// Normally recorded at BeginPlay; recorded here if this comes first (only this changes them,
	// so the first time through they are still the normal speeds).
	if (BaseWalkSpeed <= 0.0f)
	{
		BaseWalkSpeed = Movement->MaxWalkSpeed;
		BaseCrouchSpeed = Movement->MaxWalkSpeedCrouched;
	}
	const float Factor = DinoObjectiveTuning::CarrySpeed();
	Movement->MaxWalkSpeed = DinoObjectiveRules::CarryingSpeed(BaseWalkSpeed, IsCarrying(), Factor);
	Movement->MaxWalkSpeedCrouched = DinoObjectiveRules::CarryingSpeed(BaseCrouchSpeed, IsCarrying(), Factor);
	UE_LOG(LogDinoGame, Log, TEXT("%s %s: walking %.0f, crouched %.0f."), *Character->GetName(),
		IsCarrying() ? TEXT("carries the boat part") : TEXT("has free hands"), Movement->MaxWalkSpeed, Movement->MaxWalkSpeedCrouched);
}
