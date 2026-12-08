#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "DinoRaptorNest.generated.h"

class ADinoCharacter;
class USphereComponent;

/**
 * Where raptors take what they catch. Place one or more in the level; a raptor that downs a player
 * drags them to the nearest nest within dino.Nest.MaxDragDistance and leaves them there, down.
 * Their teammates then have until they bleed out to come and get them.
 *
 * With prey in it, the nest is its raptor's territory: it wanders within GuardRadius, goes after
 * anyone it sees (even beyond it), and comes back when it loses them. When it comes near enough to
 * see in (SeeInRadius) and finds nothing - the prey revived and gone, or dead - it gives the nest
 * up and hunts anywhere again (ADinoAIControllerBase).
 *
 * The host keeps the bookkeeping; the nest replicates only to play its rescue sound everywhere.
 * Works as placed, with a flattened engine cylinder as a placeholder nest (no collision, no effect
 * on the navmesh); a Blueprint child swaps in the real mesh and fills the sound. The radii show in
 * the editor only.
 */
UCLASS()
class DINOGAME_API ADinoRaptorNest : public AActor
{
	GENERATED_BODY()

public:
	ADinoRaptorNest();

	/** Where a dragged victim is left: the nest's middle. */
	FVector GetDropPoint() const { return GetActorLocation(); }

	float GetDropRadius() const { return DropRadius; }
	float GetGuardRadius() const { return GuardRadius; }
	float GetSeeInRadius() const { return SeeInRadius; }

	/** Host: a raptor left Victim here. */
	void AddFood(ADinoCharacter* Victim);

	/** Whether anyone left here is still food (down, lying in the nest, nobody else's). */
	bool HasFood() const;

	/** Whether Player is food in any nest - creatures leave them be (ADinoAIControllerBase::IsValidTarget). */
	static bool IsFoodInAnyNest(const UWorld* World, const ADinoCharacter* Player);

	/** The nest Player lies in as food, or null. */
	static ADinoRaptorNest* FindNestHolding(const UWorld* World, const ADinoCharacter* Player);

	/** Host: Rescued was revived out of this nest by Rescuer. Plays the rescue sound for everyone. */
	void OnRescued(ADinoCharacter* Rescued, AController* Rescuer);

	/** The nest nearest Location, or null. With its distance. */
	static ADinoRaptorNest* FindNearest(const UWorld* World, const FVector& Location, float& OutDistance);

	/** One line for the log and DinoSelfCheck. */
	FString DescribeState() const;

protected:
	virtual void BeginPlay() override;

	/** Shows the guard radius in the editor. Collides with nothing. */
	UPROPERTY(VisibleAnywhere, Category = "Dino|Nest")
	TObjectPtr<USphereComponent> GuardArea;

	/**
	 * The nest you see. A placeholder (a flat disc) until a Blueprint child swaps the mesh; whatever
	 * mesh it gets, it collides with nothing and leaves the navmesh alone, so prey lies on the ground
	 * under it and creatures walk straight in.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Dino|Nest")
	TObjectPtr<class UStaticMeshComponent> NestMesh;

	/** Played at the nest, for everyone in earshot, when a player is revived out of it. */
	UPROPERTY(EditAnywhere, Category = "Dino|Nest|Sound")
	TObjectPtr<class USoundBase> RescueSound;

	/** How far (cm) the rescue sound carries. */
	UPROPERTY(EditAnywhere, Category = "Dino|Nest|Sound", meta = (ClampMin = "100.0"))
	float RescueHearingDistance = 3000.0f;

	/** How close to the middle a dragged victim is dropped, and counts as being in the nest. */
	UPROPERTY(EditAnywhere, Category = "Dino|Nest", meta = (ClampMin = "50.0"))
	float DropRadius = 200.0f;

	/** How far a raptor guarding this nest wanders from it. "A decent sized area." */
	UPROPERTY(EditAnywhere, Category = "Dino|Nest", meta = (ClampMin = "500.0"))
	float GuardRadius = 2000.0f;

	/** How close a guarding raptor has to come to see the nest is empty and give it up. */
	UPROPERTY(EditAnywhere, Category = "Dino|Nest", meta = (ClampMin = "100.0"))
	float SeeInRadius = 800.0f;

	/** Whether Player is food in this nest. */
	bool IsFood(const ADinoCharacter* Player) const;

private:
	UFUNCTION(NetMulticast, Reliable)
	void MulticastRescued();

	TArray<TWeakObjectPtr<ADinoCharacter>> Food;
};
