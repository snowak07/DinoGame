#include "Objectives/DinoCamp.h"

#include "Components/BoxComponent.h"
#include "DinoGame.h"
#include "DinoGameMode.h"
#include "DinoGameState.h"
#include "Engine/World.h"
#include "Objectives/DinoBoatPart.h"
#include "TimerManager.h"

ADinoCamp::ADinoCamp()
{
	Area = CreateDefaultSubobject<UBoxComponent>(TEXT("Area"));
	RootComponent = Area;
	Area->SetBoxExtent(FVector(500.0f, 500.0f, 250.0f));
	Area->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Area->SetCanEverAffectNavigation(false);
	Area->SetHiddenInGame(true);
	Area->ShapeColor = FColor(80, 220, 120);
}

void ADinoCamp::BeginPlay()
{
	Super::BeginPlay();
	if (HasAuthority())
	{
		GetWorldTimerManager().SetTimer(CheckTimer, this, &ADinoCamp::CheckForPart, 0.25f, true);
	}
	UE_LOG(LogDinoGame, Log, TEXT("Objective: camp %s, %.0f x %.0f m, at %s."), *GetName(),
		Area->GetScaledBoxExtent().X * 2.0f / 100.0f, Area->GetScaledBoxExtent().Y * 2.0f / 100.0f, *GetActorLocation().ToCompactString());
}

void ADinoCamp::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	GetWorldTimerManager().ClearTimer(CheckTimer);
	Super::EndPlay(EndPlayReason);
}

bool ADinoCamp::Contains(const FVector& Point) const
{
	const FVector Local = Area->GetComponentTransform().InverseTransformPosition(Point);
	const FVector Extent = Area->GetUnscaledBoxExtent();
	return FMath::Abs(Local.X) <= Extent.X && FMath::Abs(Local.Y) <= Extent.Y && FMath::Abs(Local.Z) <= Extent.Z;
}

void ADinoCamp::CheckForPart()
{
	const ADinoGameState* GameState = GetWorld() ? GetWorld()->GetGameState<ADinoGameState>() : nullptr;
	ADinoBoatPart* Part = GameState ? GameState->GetObjectivePart() : nullptr;
	if (!Part || Part->IsDelivered() || Part->IsLocked() || !Contains(Part->GetActorLocation()))
	{
		return;
	}
	if (ADinoGameMode* GameMode = GetWorld()->GetAuthGameMode<ADinoGameMode>())
	{
		GameMode->DeliverPart(Part, this);
	}
}
