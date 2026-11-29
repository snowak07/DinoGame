#pragma once

#include "CoreMinimal.h"
#include "AI/DinoAITypes.h"
#include "Components/ActorComponent.h"
#include "DinoCombatTypes.h"
#include "DinoCreatureSoundComponent.generated.h"

class UAudioComponent;
class USoundAttenuation;
class USoundBase;

/**
 * Every sound a creature makes. Each species fills these slots in its Blueprint (BP_Raptor,
 * BP_TRex, on the "Sounds" component); an empty slot is silent and says so in the log.
 *
 * Calls and attack sounds are decided on the server - the only place the AI runs - and sent to
 * every machine with one RPC, so every player hears the same call at the same moment. Sent
 * rather than worked out on each machine from replicated awareness, because a creature coming
 * into a client's range mid-hunt would replicate as "just started hunting" and roar at a player
 * who had only just arrived.
 *
 * Footsteps are not sent: each machine plays them from the movement it already sees.
 *
 * Use a Sound Cue with a Random node (and a Modulator) for variety - each slot plays whatever
 * sound asset it is given, so variation belongs in the asset.
 */
UCLASS(ClassGroup = (Dino), meta = (BlueprintSpawnableComponent))
class DINOGAME_API UDinoCreatureSoundComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UDinoCreatureSoundComponent();

	/** Server only: plays Sound on every machine that has this creature. Why is for the log. */
	void PlayEverywhere(EDinoCreatureSound Sound, const TCHAR* Why);

	/** The asset in Sound's slot, or null when it is empty. */
	USoundBase* GetSound(EDinoCreatureSound Sound) const;

	/** e.g. "set: Alert, Pounce; empty: Idle Call, ..." - for the log and DinoCreatureSound. */
	FString DescribeSlots() const;

	/** Parses a sound name typed at the console, case-insensitive and partial ("pou" is Pounce). */
	static bool SoundFromString(const FString& Text, EDinoCreatureSound& OutSound);

	// --- Calls --------------------------------------------------------------------------------

	/** Now and then while Unaware, every IdleCallMinSeconds to IdleCallMaxSeconds. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Calls")
	TObjectPtr<USoundBase> IdleCall;

	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Calls", meta = (ClampMin = "1.0"))
	float IdleCallMinSeconds = 20.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Calls", meta = (ClampMin = "1.0"))
	float IdleCallMaxSeconds = 45.0f;

	/** Heard or felt something and is going to look. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Calls")
	TObjectPtr<USoundBase> Curious;

	/** Spotted someone and starts hunting. Not repeated when it goes back to the chase after an attack. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Calls")
	TObjectPtr<USoundBase> Alert;

	/** Lost sight of who it was hunting and starts searching. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Calls")
	TObjectPtr<USoundBase> LostTarget;

	/** Checking a bush for someone hiding in it. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Calls")
	TObjectPtr<USoundBase> Sniff;

	// --- Attack -------------------------------------------------------------------------------

	/** Telegraphing an attack. For a raptor this is the warning to dodge, so make it readable. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Attack")
	TObjectPtr<USoundBase> Windup;

	/** The leap. Raptor only; the T-Rex goes straight to Catch. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Attack")
	TObjectPtr<USoundBase> Pounce;

	/** Got someone: pinned under a raptor, or in a T-Rex's jaws. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Attack")
	TObjectPtr<USoundBase> Catch;

	/** Hit by anything, including hits this species shrugs off. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Attack")
	TObjectPtr<USoundBase> Hurt;

	/** Killed, for a species that can be. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Attack")
	TObjectPtr<USoundBase> Death;

	// --- Footsteps ----------------------------------------------------------------------------

	/** One footfall, played at its feet every StrideLength walked. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Footsteps")
	TObjectPtr<USoundBase> Footstep;

	/** Distance between footfalls, in cm. Longer for a bigger animal: fewer, heavier steps. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Footsteps", meta = (ClampMin = "10.0"))
	float StrideLength = 150.0f;

	// --- How far it carries -------------------------------------------------------------------

	/**
	 * Optional. When set, used for every sound here and the settings below are ignored. Left
	 * empty, an attenuation is built from them - so a species needs no attenuation asset at all.
	 */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Range")
	TObjectPtr<USoundAttenuation> Attenuation;

	/** Full volume within this distance, in cm. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Range", meta = (ClampMin = "0.0"))
	float FullVolumeRadius = 500.0f;

	/** Fades to silence over this distance beyond FullVolumeRadius, in cm. A T-Rex wants far more. */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Range", meta = (ClampMin = "100.0"))
	float FalloffDistance = 4000.0f;

	/**
	 * Muffled through anything that blocks sight (the Visibility channel), as player voices are -
	 * so bushes muffle it too.
	 */
	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Range")
	bool bMuffledByWalls = true;

	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Range", meta = (ClampMin = "0.0", ClampMax = "1.0", EditCondition = "bMuffledByWalls"))
	float MuffledVolume = 0.5f;

	UPROPERTY(EditDefaultsOnly, Category = "Dino|Sound|Range", meta = (ClampMin = "100.0", EditCondition = "bMuffledByWalls"))
	float MuffledLowPassHz = 1500.0f;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	UFUNCTION(NetMulticast, Reliable)
	void MulticastPlay(EDinoCreatureSound Sound);

	/** Plays it on this machine only. */
	void PlayHere(EDinoCreatureSound Sound);

	USoundAttenuation* GetAttenuation();

	// Server-side reactions. The events fire on every machine; only the server's copy sends.
	UFUNCTION()
	void HandleAwarenessChanged(EDinoAwareness NewAwareness, EDinoAwareness OldAwareness);

	UFUNCTION()
	void HandleAttackPhaseChanged(EDinoAttackPhase NewPhase, EDinoAttackPhase OldPhase);

	UFUNCTION()
	void HandleDamaged(float Damage, AActor* DamageCauser);

	UFUNCTION()
	void HandleDied();

	void ScheduleIdleCall();
	void MakeIdleCall();

	/** Voices share one mouth: a new call cuts off the last (a windup into its pounce). */
	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> Voice;

	UPROPERTY(Transient)
	TObjectPtr<USoundAttenuation> RuntimeAttenuation;

	/** Server: Alert has played since it was last Unaware, so it does not play again until then. */
	bool bAlertedSinceCalm = false;

	/** Distance walked since the last footfall. */
	float StepCarried = 0.0f;

	FTimerHandle IdleCallTimer;
};
