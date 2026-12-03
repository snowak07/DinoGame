#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Objectives/DinoUsable.h"
#include "DinoBoatPart.generated.h"

class ADinoCharacter;
class UStaticMeshComponent;

/**
 * The run's prize: spawned by the chosen ADinoObjectiveSite, locked until its generator runs, then
 * carried (E) back to an ADinoCamp. Carrying slows the carrier and keeps their hands off the flare
 * gun; going down, dying or leaving drops it where they are, for anyone to pick up again.
 *
 * Host decides everything; who carries it and whether it is locked replicate, and the engine's
 * attachment replication moves it with its carrier on every machine.
 *
 * Works as it is, with the engine's cube as a placeholder. A Blueprint child can give it a real
 * mesh - give that mesh simple collision, which is what the use trace hits.
 */
UCLASS()
class DINOGAME_API ADinoBoatPart : public AActor, public IDinoUsable
{
	GENERATED_BODY()

public:
	ADinoBoatPart();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// IDinoUsable
	virtual FString GetUsePrompt(const ADinoCharacter& User) const override;
	virtual bool CanBeUsedBy(const ADinoCharacter& User, FString& OutWhyNot) const override;
	virtual void CompleteUse(ADinoCharacter& User) override;

	bool IsLocked() const { return bLocked; }
	bool IsDelivered() const { return bDelivered; }
	ADinoCharacter* GetCarrier() const { return Carrier; }

	/** Host: the generator is running; it can be taken. */
	void Unlock();

	/** Host: User picks it up. */
	void PickUp(ADinoCharacter& User);

	/** Host: put down at the carrier's feet. Why is for the log. */
	void Drop(const TCHAR* Why);

	/** Host: it reached camp. The run is won (ADinoGameMode). */
	void MarkDelivered();

	/** One line for the log and DinoSelfCheck: "carried by Sam", "locked at the site", "on the ground at (x, y)". */
	FString DescribeState() const;

protected:
	/** Where it sits on its carrier, relative to their capsule: in front, at the hands. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Objective")
	FVector CarryOffset = FVector(55.0f, 0.0f, -10.0f);

	UPROPERTY(VisibleAnywhere, Category = "Dino|Objective")
	TObjectPtr<UStaticMeshComponent> Mesh;

private:
	UFUNCTION()
	void OnRep_State();

	/** Collision from the state, on every machine: none while carried, so it never pushes its carrier. */
	void ApplyState();

	/** Tells the game mode the objective moved on, if there is one (there is none in unit tests). */
	void NotifyObjectiveChanged(const TCHAR* Why) const;

	UPROPERTY(ReplicatedUsing = OnRep_State)
	TObjectPtr<ADinoCharacter> Carrier;

	UPROPERTY(ReplicatedUsing = OnRep_State)
	bool bLocked = true;

	UPROPERTY(ReplicatedUsing = OnRep_State)
	bool bDelivered = false;
};
