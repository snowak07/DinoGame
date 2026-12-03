#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "DinoUseComponent.generated.h"

class ADinoBoatPart;
class ADinoCharacter;

/**
 * A player's hands: what they are looking at that can be used (IDinoUsable), holding the use key on
 * it, and what they are carrying. On every ADinoCharacter ("Use").
 *
 * - Looking at: traced on the player's own machine only, for the prompt. The host checks again
 *   before anything happens.
 * - Using: the host runs every hold, re-checking each tick (reach, standing, still usable) and
 *   logging why one stops, as reviving does. Let go and the progress is lost.
 * - Carrying: the host decides; the carried thing replicates to everyone. Carrying slows the
 *   player (dino.Objective.CarrySpeed) on the host and on the player's own machine alike, or
 *   movement correction would drag them back.
 */
UCLASS(ClassGroup = (Dino))
class DINOGAME_API UDinoUseComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UDinoUseComponent();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Use key pressed, on the player's own machine: drops what is carried, or starts using what is looked at. */
	void PressUse();

	/** Use key released: stops a hold. */
	void ReleaseUse();

	/** What the player is looking at that can be used, on their own machine. Null when nothing. */
	AActor* GetFocus() const { return Focus.Get(); }

	/** The prompt for what is looked at or carried, for the screen. Empty when there is none. */
	FString GetPrompt() const;

	/** 0-1 through a hold, 0 when not holding. Replicated to the player's own machine for the bar. */
	float GetUseProgress() const { return UseProgress; }

	ADinoBoatPart* GetCarried() const { return Carried; }
	bool IsCarrying() const { return Carried != nullptr; }

	/** Host only, from the boat part as it is picked up or put down. */
	void SetCarried(ADinoBoatPart* Part);

	/** Host only: puts down whatever is carried, at the player's feet. Why is for the log. */
	void DropCarried(const TCHAR* Why);

	/** Host only: stops a hold in progress, with the reason. */
	void StopUse(const TCHAR* Why);

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	UFUNCTION(Server, Reliable)
	void ServerBeginUse(AActor* Target);

	UFUNCTION(Server, Reliable)
	void ServerStopUse();

	UFUNCTION(Server, Reliable)
	void ServerDrop();

	UFUNCTION()
	void OnRep_Carried();

	/** Host: one step of a hold, a few times a second. */
	void UseTick();

	/** Applies the carrying speed to the movement component, from Carried. */
	void ApplyCarrySpeed();

	/** The trace for Focus: from the eyes, along the view, within dino.Interact.Range. */
	AActor* TraceForUsable() const;

	/** Whether User can reach Target now: eyes to the nearest point of its bounds. */
	static bool CanReach(const ADinoCharacter& User, const AActor& Target, bool bHostCheck);

	ADinoCharacter* GetCharacter() const;

	UPROPERTY(ReplicatedUsing = OnRep_Carried)
	TObjectPtr<ADinoBoatPart> Carried;

	UPROPERTY(Replicated)
	float UseProgress = 0.0f;

	TWeakObjectPtr<AActor> Focus;
	TWeakObjectPtr<AActor> UseTarget;
	float UseSeconds = 0.0f;
	FTimerHandle UseTimer;

	float BaseWalkSpeed = 0.0f;
	float BaseCrouchSpeed = 0.0f;
	double NextFocusTrace = 0.0;
};
