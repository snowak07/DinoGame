#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Objectives/DinoUsable.h"
#include "DinoObjectiveSite.generated.h"

class ADinoBoatPart;
class ADinoCharacter;
class UAudioComponent;
class USceneComponent;
class USoundAttenuation;
class USoundBase;
class UStaticMeshComponent;

/**
 * One place the run's boat part can be: a generator, and where the part waits behind it. Place 3-4
 * in a map (GDD: each objective has 3-4 possible locations); each round the host picks one at
 * random (ADinoGameMode) and the rest are hidden, collision and all.
 *
 * The chosen one spawns its part, locked. Holding E on the generator for dino.Objective.
 * GeneratorSeconds starts it, and an alarm sounds for dino.Objective.AlarmSeconds: a noise every few
 * seconds that draws creatures from dino.Objective.AlarmRange. Only when the alarm stops is the part
 * released - the retrieval step's cost is sitting out the alarm while the dinosaurs converge. The alarm needs a player to blame, as every noise does (creatures search
 * for someone): whoever started it, or the nearest living player once they are gone.
 *
 * Works placed as it is, with engine shapes as placeholders. A Blueprint child gives it the real
 * generator mesh (with simple collision: the use trace hits it), moves Part Spawn, and fills the
 * sounds. The alarm and hum sounds must loop.
 */
UCLASS()
class DINOGAME_API ADinoObjectiveSite : public AActor, public IDinoUsable
{
	GENERATED_BODY()

public:
	ADinoObjectiveSite();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// IDinoUsable: the generator.
	virtual FString GetUsePrompt(const ADinoCharacter& User) const override;
	virtual bool CanBeUsedBy(const ADinoCharacter& User, FString& OutWhyNot) const override;
	virtual float GetUseSeconds(const ADinoCharacter& User) const override;
	virtual void CompleteUse(ADinoCharacter& User) override;
	virtual void OnUseBegan(ADinoCharacter& User) override;
	virtual void OnUseEnded(ADinoCharacter* User, bool bFinished) override;

	/** Someone is holding E on the generator right now. */
	bool IsCranking() const { return bCranking; }

	/** Host: this site is (or is not) this round's. Active, it spawns its part; inactive, it disappears. */
	void SetActive(bool bInActive);

	/** Host: starts the generator, as if Starter had held E on it. */
	void StartGenerator(ADinoCharacter* Starter);

	/** Host: the alarm stops, now if it has not already, and the part is released. */
	void EndAlarm(const TCHAR* Why);

	bool IsActive() const { return bActive; }
	bool IsRunning() const { return bRunning; }
	bool IsAlarmOn() const { return bAlarmOn; }
	ADinoBoatPart* GetPart() const { return Part; }

	/** One line for the log and DinoSelfCheck. */
	FString DescribeState() const;

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UPROPERTY(VisibleAnywhere, Category = "Dino|Objective")
	TObjectPtr<USceneComponent> Root;

	/** The generator. Replace the placeholder mesh in a Blueprint child; keep simple collision on it. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Dino|Objective")
	TObjectPtr<UStaticMeshComponent> Generator;

	/** Where the boat part waits. Move it in the Blueprint or the level. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Dino|Objective")
	TObjectPtr<USceneComponent> PartSpawn;

	/** The part this site gives. A Blueprint child of ADinoBoatPart with the real mesh, once there is one. */
	UPROPERTY(EditAnywhere, Category = "Dino|Objective")
	TSubclassOf<ADinoBoatPart> PartClass;

	/**
	 * Plays while someone holds E to start the generator (cranking, a pull cord), and stops the moment
	 * they let go or it starts. Make it loop, so it lasts however long the hold is set to
	 * (dino.Objective.GeneratorSeconds). Heard as far as the hum.
	 */
	UPROPERTY(EditAnywhere, Category = "Dino|Objective|Sound")
	TObjectPtr<USoundBase> CrankSound;

	/** Played once as the generator starts. */
	UPROPERTY(EditAnywhere, Category = "Dino|Objective|Sound")
	TObjectPtr<USoundBase> StartSound;

	/** Loops while the generator runs. Must be a looping sound. */
	UPROPERTY(EditAnywhere, Category = "Dino|Objective|Sound")
	TObjectPtr<USoundBase> HumSound;

	/** Loops while the alarm sounds. Must be a looping sound. */
	UPROPERTY(EditAnywhere, Category = "Dino|Objective|Sound")
	TObjectPtr<USoundBase> AlarmSound;

	/** How far (cm) players hear the alarm, and the generator's other sounds at a third of it. */
	UPROPERTY(EditAnywhere, Category = "Dino|Objective|Sound", meta = (ClampMin = "100.0"))
	float AlarmHearingDistance = 8000.0f;

private:
	UFUNCTION()
	void OnRep_Active();

	UFUNCTION()
	void OnRep_Running();

	UFUNCTION()
	void OnRep_AlarmOn();

	UFUNCTION()
	void OnRep_Cranking();

	/** The crank sound on or off, on every machine, from bCranking. */
	void ApplyCranking();

	/** Host: one pulse of alarm noise to the creatures, or the end of the alarm. */
	void AlarmPulse();

	/** Shown or hidden, collision and all, on every machine. */
	void ApplyActive();

	/** The hum and the alarm, on every machine, from the replicated state. */
	void ApplySounds(bool bJustStarted);

	USoundAttenuation* MakeAttenuation(float Distance);

	void NotifyObjectiveChanged(const TCHAR* Why) const;

	UPROPERTY(ReplicatedUsing = OnRep_Active)
	bool bActive = false;

	UPROPERTY(ReplicatedUsing = OnRep_Running)
	bool bRunning = false;

	UPROPERTY(ReplicatedUsing = OnRep_AlarmOn)
	bool bAlarmOn = false;

	UPROPERTY(ReplicatedUsing = OnRep_Cranking)
	bool bCranking = false;

	/** Host: how many players are holding E on it (two can, each with their own progress). */
	int32 Crankers = 0;

	UPROPERTY(Replicated)
	TObjectPtr<ADinoBoatPart> Part;

	TWeakObjectPtr<ADinoCharacter> StartedBy;
	double AlarmEndsAt = 0.0;
	FTimerHandle AlarmTimer;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> HumAudio;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> AlarmAudio;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> CrankAudio;
};
