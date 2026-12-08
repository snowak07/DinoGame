#include "AI/DinoRaptorNest.h"

#include "AI/DinoNestRules.h"
#include "Components/SphereComponent.h"
#include "DinoCharacter.h"
#include "DinoGame.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "UObject/ConstructorHelpers.h"

ADinoRaptorNest::ADinoRaptorNest()
{
	// Replicated only for MulticastRescued; it never moves, so it is always relevant and cheap.
	bReplicates = true;
	bAlwaysRelevant = true;
	SetReplicatingMovement(false);

	GuardArea = CreateDefaultSubobject<USphereComponent>(TEXT("GuardArea"));
	RootComponent = GuardArea;
	GuardArea->SetSphereRadius(GuardRadius);
	GuardArea->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	GuardArea->SetCanEverAffectNavigation(false);
	GuardArea->SetHiddenInGame(true);
	GuardArea->ShapeColor = FColor(220, 120, 60);

	// Placeholder: a disc 3 m across and a hand high, sitting on the ground at the nest's middle.
	NestMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("NestMesh"));
	NestMesh->SetupAttachment(GuardArea);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	if (Cylinder.Succeeded())
	{
		NestMesh->SetStaticMesh(Cylinder.Object);
		NestMesh->SetRelativeScale3D(FVector(3.0f, 3.0f, 0.15f));
		NestMesh->SetRelativeLocation(FVector(0.0f, 0.0f, 5.0f));
	}
	NestMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	NestMesh->SetCanEverAffectNavigation(false);
}

void ADinoRaptorNest::BeginPlay()
{
	Super::BeginPlay();
	GuardArea->SetSphereRadius(GuardRadius);	// follows the property after edits

	// Whatever mesh a Blueprint gives it: never a wall, never a hole in the navmesh.
	NestMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	NestMesh->SetCanEverAffectNavigation(false);
	UE_LOG(LogDinoGame, Log, TEXT("Raptor nest %s at %s: drop within %.0f m, guarded to %.0f m, seen into from %.0f m."), *GetName(),
		*GetActorLocation().ToCompactString(), DropRadius / 100.0f, GuardRadius / 100.0f, SeeInRadius / 100.0f);
}

void ADinoRaptorNest::AddFood(ADinoCharacter* Victim)
{
	if (Victim && HasAuthority())
	{
		Food.AddUnique(Victim);
		UE_LOG(LogDinoGame, Log, TEXT("Raptor nest %s: %s left here, down (%s)."), *GetName(), *Victim->GetName(), *DescribeState());
	}
}

bool ADinoRaptorNest::IsFood(const ADinoCharacter* Player) const
{
	if (!Player)
	{
		return false;
	}
	const bool bLeftHere = Food.ContainsByPredicate([Player](const TWeakObjectPtr<ADinoCharacter>& Each) { return Each.Get() == Player; });
	return bLeftHere && DinoNestRules::IsFood(Player->IsDowned(), Player->IsRestrained(),
		FVector::Dist2D(Player->GetActorLocation(), GetDropPoint()), DropRadius * 2.0f);
}

bool ADinoRaptorNest::HasFood() const
{
	for (const TWeakObjectPtr<ADinoCharacter>& Each : Food)
	{
		if (IsFood(Each.Get()))
		{
			return true;
		}
	}
	return false;
}

bool ADinoRaptorNest::IsFoodInAnyNest(const UWorld* World, const ADinoCharacter* Player)
{
	for (TActorIterator<ADinoRaptorNest> It(const_cast<UWorld*>(World)); World && It; ++It)
	{
		if (It->IsFood(Player))
		{
			return true;
		}
	}
	return false;
}

ADinoRaptorNest* ADinoRaptorNest::FindNestHolding(const UWorld* World, const ADinoCharacter* Player)
{
	for (TActorIterator<ADinoRaptorNest> It(const_cast<UWorld*>(World)); World && It; ++It)
	{
		if (It->IsFood(Player))
		{
			return *It;
		}
	}
	return nullptr;
}

void ADinoRaptorNest::OnRescued(ADinoCharacter* Rescued, AController* Rescuer)
{
	if (!HasAuthority())
	{
		return;
	}
	Food.RemoveAll([Rescued](const TWeakObjectPtr<ADinoCharacter>& Each) { return !Each.IsValid() || Each.Get() == Rescued; });
	UE_LOG(LogDinoGame, Log, TEXT("Raptor nest %s: %s rescued by %s (%s)."), *GetName(), *GetNameSafe(Rescued), *GetNameSafe(Rescuer),
		RescueSound ? *RescueSound->GetName() : TEXT("no rescue sound set"));
	MulticastRescued();
}

void ADinoRaptorNest::MulticastRescued_Implementation()
{
	if (!RescueSound || GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	USoundAttenuation* Attenuation = NewObject<USoundAttenuation>(this);
	FSoundAttenuationSettings& Settings = Attenuation->Attenuation;
	Settings.bAttenuate = true;
	Settings.bSpatialize = true;
	Settings.AttenuationShape = EAttenuationShape::Sphere;
	Settings.AttenuationShapeExtents = FVector(300.0f, 0.0f, 0.0f);
	Settings.FalloffDistance = FMath::Max(100.0f, RescueHearingDistance - 300.0f);
	Settings.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
	Settings.dBAttenuationAtMax = -36.0f;
	Settings.bEnableOcclusion = true;
	Settings.OcclusionTraceChannel = ECC_Visibility;
	Settings.OcclusionLowPassFilterFrequency = 1500.0f;
	Settings.OcclusionVolumeAttenuation = 0.5f;
	UGameplayStatics::PlaySoundAtLocation(this, RescueSound, GetDropPoint(), FRotator::ZeroRotator, 1.0f, 1.0f, 0.0f, Attenuation);
	UE_LOG(LogDinoGame, Log, TEXT("Raptor nest %s plays its rescue sound (%s)."), *GetName(), *RescueSound->GetName());
}

ADinoRaptorNest* ADinoRaptorNest::FindNearest(const UWorld* World, const FVector& Location, float& OutDistance)
{
	ADinoRaptorNest* Nearest = nullptr;
	OutDistance = TNumericLimits<float>::Max();
	for (TActorIterator<ADinoRaptorNest> It(const_cast<UWorld*>(World)); World && It; ++It)
	{
		const float Distance = FVector::Dist(Location, It->GetDropPoint());
		if (Distance < OutDistance)
		{
			OutDistance = Distance;
			Nearest = *It;
		}
	}
	return Nearest;
}

FString ADinoRaptorNest::DescribeState() const
{
	TArray<FString> Names;
	for (const TWeakObjectPtr<ADinoCharacter>& Each : Food)
	{
		if (IsFood(Each.Get()))
		{
			Names.Add(Each->GetName());
		}
	}
	return Names.IsEmpty() ? FString::Printf(TEXT("%s empty"), *GetName())
		: FString::Printf(TEXT("%s holding %s"), *GetName(), *FString::Join(Names, TEXT(", ")));
}
