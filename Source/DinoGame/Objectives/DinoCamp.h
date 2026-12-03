#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "DinoCamp.generated.h"

class UBoxComponent;

/**
 * Where the boat part goes: a box placed over the camp. When the part is inside it - carried in or
 * dropped in - it is delivered and the run is won (ADinoGameMode::DeliverPart).
 *
 * Checked by the host a few times a second against the part's position, rather than by overlap
 * events, so a part dropped inside counts as surely as one carried in, and a box placed over a
 * part already there catches it too. Invisible in game; the box shows in the editor.
 */
UCLASS()
class DINOGAME_API ADinoCamp : public AActor
{
	GENERATED_BODY()

public:
	ADinoCamp();

	/** Whether Point is inside the camp's box. */
	bool Contains(const FVector& Point) const;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** The camp's area. Scale or resize it in the level to cover the camp. */
	UPROPERTY(VisibleAnywhere, Category = "Dino|Objective")
	TObjectPtr<UBoxComponent> Area;

private:
	void CheckForPart();

	FTimerHandle CheckTimer;
};
