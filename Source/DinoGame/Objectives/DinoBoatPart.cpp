#include "Objectives/DinoBoatPart.h"

#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DinoCharacter.h"
#include "DinoGame.h"
#include "DinoGameMode.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"
#include "Objectives/DinoObjectiveSite.h"
#include "Objectives/DinoUseComponent.h"
#include "UObject/ConstructorHelpers.h"

ADinoBoatPart::ADinoBoatPart()
{
	bReplicates = true;
	SetReplicatingMovement(true);	// the drop position, and attachment to the carrier
	bAlwaysRelevant = true;			// the objective: every player's screen talks about it

	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;

	// A placeholder until a Blueprint child gives it a real mesh: half a metre of engine cube.
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (Cube.Succeeded())
	{
		Mesh->SetStaticMesh(Cube.Object);
		Mesh->SetWorldScale3D(FVector(0.5f));
	}

	// Seen by the use trace (Visibility) and nothing else: players and creatures walk through it,
	// flares pass it, and it never moves the navmesh.
	Mesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Mesh->SetCollisionResponseToAllChannels(ECR_Ignore);
	Mesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->SetGenerateOverlapEvents(false);
}

void ADinoBoatPart::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(ADinoBoatPart, Carrier);
	DOREPLIFETIME(ADinoBoatPart, bLocked);
	DOREPLIFETIME(ADinoBoatPart, bDelivered);
}

FString ADinoBoatPart::GetUsePrompt(const ADinoCharacter& User) const
{
	if (bDelivered || Carrier)
	{
		return FString();
	}
	if (!bLocked)
	{
		return TEXT("Press E to pick up the boat part");
	}
	// The site that spawned it owns it; the owner replicates, so this reads right on every machine.
	const ADinoObjectiveSite* Site = Cast<ADinoObjectiveSite>(GetOwner());
	return Site && Site->IsRunning() ? FString(TEXT("Released when the alarm stops"))
		: FString(TEXT("Locked away - start the generator"));
}

bool ADinoBoatPart::CanBeUsedBy(const ADinoCharacter& User, FString& OutWhyNot) const
{
	if (bDelivered)
	{
		OutWhyNot = TEXT("it is already at camp");
	}
	else if (bLocked)
	{
		OutWhyNot = TEXT("it is locked until the generator's alarm stops");
	}
	else if (Carrier)
	{
		OutWhyNot = FString::Printf(TEXT("%s is carrying it"), *Carrier->GetName());
	}
	else if (User.IsRestrained())
	{
		OutWhyNot = TEXT("they are pinned");
	}
	return OutWhyNot.IsEmpty();
}

void ADinoBoatPart::CompleteUse(ADinoCharacter& User)
{
	PickUp(User);
}

void ADinoBoatPart::Unlock()
{
	if (!HasAuthority() || !bLocked)
	{
		return;
	}
	bLocked = false;
	ApplyState();
	ForceNetUpdate();
	UE_LOG(LogDinoGame, Log, TEXT("Objective: %s unlocked - it can be taken."), *GetName());
	NotifyObjectiveChanged(TEXT("the boat part unlocked"));
}

void ADinoBoatPart::PickUp(ADinoCharacter& User)
{
	FString WhyNot;
	UDinoUseComponent* Hands = User.GetUse();
	if (!HasAuthority() || !Hands || Hands->IsCarrying() || !CanBeUsedBy(User, WhyNot))
	{
		return;
	}

	Carrier = &User;
	AttachToComponent(User.GetCapsuleComponent(), FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	SetActorRelativeLocation(CarryOffset);
	Hands->SetCarried(this);
	ApplyState();
	ForceNetUpdate();

	UE_LOG(LogDinoGame, Log, TEXT("Objective: %s picked up the boat part."), *User.GetName());
	NotifyObjectiveChanged(TEXT("the boat part was picked up"));
}

void ADinoBoatPart::Drop(const TCHAR* Why)
{
	ADinoCharacter* From = Carrier;
	if (!HasAuthority() || !From)
	{
		return;
	}

	DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);

	// On the ground at their feet, a little in front, so it is in view to pick up again. Traced
	// for the ground, ignoring them, and the half-height of the part added so it sits on it.
	const UCapsuleComponent* Capsule = From->GetCapsuleComponent();
	const float HalfHeight = Capsule ? Capsule->GetScaledCapsuleHalfHeight() : 90.0f;
	const FVector Start = From->GetActorLocation() + From->GetActorForwardVector() * 50.0f;
	FHitResult Ground;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(DinoBoatPartDrop), false, From);
	Params.AddIgnoredActor(this);
	const bool bHit = GetWorld()->LineTraceSingleByChannel(Ground, Start, Start - FVector(0.0f, 0.0f, HalfHeight + 300.0f), ECC_Visibility, Params);
	const float PartHalfHeight = GetComponentsBoundingBox(true).GetExtent().Z;
	SetActorLocation((bHit ? Ground.ImpactPoint : Start - FVector(0.0f, 0.0f, HalfHeight)) + FVector(0.0f, 0.0f, PartHalfHeight));
	SetActorRotation(FRotator(0.0f, From->GetActorRotation().Yaw, 0.0f));

	Carrier = nullptr;
	if (UDinoUseComponent* Hands = From->GetUse())
	{
		Hands->SetCarried(nullptr);
	}
	ApplyState();
	ForceNetUpdate();

	UE_LOG(LogDinoGame, Log, TEXT("Objective: %s dropped the boat part (%s), at %s."), *From->GetName(), Why, *GetActorLocation().ToCompactString());
	NotifyObjectiveChanged(TEXT("the boat part was dropped"));
}

void ADinoBoatPart::MarkDelivered()
{
	if (!HasAuthority() || bDelivered)
	{
		return;
	}
	bDelivered = true;
	ApplyState();
	ForceNetUpdate();
	UE_LOG(LogDinoGame, Log, TEXT("Objective: the boat part reached camp (%s)."), Carrier ? *FString::Printf(TEXT("carried by %s"), *Carrier->GetName()) : TEXT("on the ground"));
}

void ADinoBoatPart::OnRep_State()
{
	ApplyState();
}

void ADinoBoatPart::ApplyState()
{
	// Nothing to trace while carried; on the ground, the use trace finds it.
	Mesh->SetCollisionEnabled(Carrier ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryOnly);
}

void ADinoBoatPart::NotifyObjectiveChanged(const TCHAR* Why) const
{
	if (ADinoGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<ADinoGameMode>() : nullptr)
	{
		GameMode->OnObjectiveChanged(Why);
	}
}

FString ADinoBoatPart::DescribeState() const
{
	if (bDelivered)
	{
		return TEXT("delivered to camp");
	}
	if (Carrier)
	{
		return FString::Printf(TEXT("carried by %s"), *Carrier->GetName());
	}
	return FString::Printf(TEXT("%s at (%.0f, %.0f)"), bLocked ? TEXT("locked") : TEXT("on the ground"),
		GetActorLocation().X, GetActorLocation().Y);
}
