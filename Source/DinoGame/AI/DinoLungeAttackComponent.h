#pragma once

#include "CoreMinimal.h"
#include "AI/DinoAttackComponent.h"
#include "AI/DinoPounce.h"
#include "DinoLungeAttackComponent.generated.h"

/**
 * Raptor attack: telegraph, pounce, bite, pin.
 *
 * Windup - stops and turns to face the target. The dodge window.
 * Lunge  - pounces along its facing, as far as the target and onto whatever ground is there -
 *          up a rise or down a slope (dino.Pounce.MaxClimb / MaxDrop) - biting the first valid
 *          player it reaches. The arc is swept for obstacles first and raised if blocked; with no
 *          clear arc it does not pounce (DinoPounce::Plan). Still in the air when the arc ends, it
 *          carries on with the arc's momentum until it lands.
 * Hit    - the victim is pinned and takes damage over time until an ally staggers the raptor.
 * Miss   - a recovery pause, then a cooldown. The punish window.
 *
 * Dodgeable because the lunge commits to the raptor's *facing* at the end of the windup, not
 * to the target: sidestep during the windup and it lunges where you were. That makes the
 * creature's turn rate the difficulty dial - TurnRateDegreesPerSecond on the creature. The target
 * only sets how far along that facing it aims (its distance projected onto it).
 *
 * The windup, the lunge and the pin can all be interrupted by a stagger, if the creature's
 * vulnerability settings allow staggering at all.
 */
UCLASS(ClassGroup = (Dino), meta = (BlueprintSpawnableComponent, DisplayName = "Dino Lunge Attack"))
class DINOGAME_API UDinoLungeAttackComponent : public UDinoAttackComponent
{
	GENERATED_BODY()

public:
	virtual void DrawDebug(const UWorld* World, float Lifetime) const override;
	virtual void AppendSetupCheck(TArray<FString>& OutLines) const override;

	/**
	 * Furthest the bite can land past the front of the capsule: the dash plus the bite sphere.
	 * The trigger range has to sit inside this, or the raptor lunges from too far and always
	 * falls short.
	 */
	UFUNCTION(BlueprintPure, Category = "Dino|Attack")
	float GetMaxReach() const { return LungeDistance + BiteForwardOffset + BiteRadius; }

	/** The pounce's arc, to leap back onto its navmesh (UDinoNavRecoveryComponent). */
	virtual bool GetLeapAbility(FDinoLeapAbility& Out) const override;

protected:
	/** How close the target must be, capsule surface to capsule surface, before it lunges. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.0"))
	float AttackTriggerRange = 700.0f;

	/** The telegraph. Longer is fairer; shorter is scarier. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.0"))
	float WindupDuration = 0.45f;

	/** The longest pounce, along the ground. A target further off is pounced at from here and fallen short of. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.0"))
	float LungeDistance = 600.0f;

	/**
	 * Seconds in the air for a full-length pounce. With LungeDistance it sets the pounce's speed;
	 * shorter and longer arcs take their length at that speed (DinoPounceRules::Duration).
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.05"))
	float LungeDuration = 0.45f;

	/**
	 * How far the pounce peaks above the higher of where it took off and where it lands, when
	 * nothing is in the way. Blocked, it tries higher in dino.Pounce.ArcStep steps up to
	 * dino.Pounce.MaxArcHeight. Too high and it sails over a crouching or short target - the bite
	 * sphere rises with the raptor.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.0"))
	float LungeArcHeight = 90.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "1.0"))
	float BiteRadius = 150.0f;

	/**
	 * Distance from the front surface of the capsule to the centre of the bite sphere.
	 *
	 * Measured from the capsule surface rather than the actor's centre so it scales with the
	 * creature: the same value suits a raptor and a T-Rex-sized stand-in.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.0"))
	float BiteForwardOffset = 100.0f;

	/** Damage from the bite that lands the pin. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.0"))
	float LungeHitDamage = 15.0f;

	/** Damage each pin tick. With the defaults, a full-health player lasts about five seconds. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.0"))
	float PinDamagePerTick = 8.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.05"))
	float PinDamageInterval = 0.5f;

	/** Pause after a miss before it can act again. The window to get away. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.0"))
	float RecoveryDuration = 0.8f;

	/**
	 * Seconds to climb from where the bite landed onto the pinned victim. 0 snaps straight there.
	 * Where it stands is the victim's call - PinnedCaptorOffset on the player.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack", meta = (ClampMin = "0.0"))
	float PinSettleDuration = 0.2f;

	/**
	 * Where a dragged victim rides, relative to the raptor's capsule: ahead of it, in its jaws. The
	 * height is worked out from the two capsules so the body is on the ground.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|Attack|Nest")
	float DragForwardOffset = 110.0f;

	virtual bool CanTriggerFromAwareness(EDinoAwareness Awareness) const override;

	/** Both the bite that lands the pin and the damage while pinned. */
	virtual TSubclassOf<UDamageType> GetDamageType() const override;
	virtual ADinoCharacter* SelectVictim(bool bForced) const override;

	/** Forced only: lets DinoSetState loop lunges with nobody to aim at, straight ahead. */
	virtual bool CanAttackWithoutVictim(bool bForced) const override { return bForced; }

	virtual void BeginAttack(ADinoCharacter* Victim) override;
	virtual void OnPhaseTimerElapsed() override;
	virtual void TickPhase(float DeltaTime) override;
	virtual void CleanUpAttack() override;

private:
	void BeginLunge();
	void TryBite();
	void LandBite(ADinoCharacter* Victim);
	void ApplyPinDamage();

	/**
	 * Once the pinned victim is down: start dragging them to the nearest nest, if there is one in
	 * reach (DinoNestRules::ShouldDrag). Returns false, and the pin carries on, if not.
	 */
	bool TryBeginDrag();

	/** Each tick of the drag: home yet, victim still there, still walking. */
	void TickDrag();

	/** Takes the dragged body out of the jaws and lays it on the ground where it is. */
	void LetGoOfDraggedVictim(const TCHAR* Why);

	/** Asks the controller to walk to the nest (again). */
	void RequestDragMove();

	TWeakObjectPtr<class ADinoRaptorNest> DragNest;
	bool bDragging = false;
	double NextDragMoveRequest = 0.0;
	FVector GetBiteCentre() const;

	/** Stands over the pinned victim, facing their head. */
	void SettleOverVictim(ADinoCharacter* Victim);

	/** Lets the capsules overlap again. Safe to call when not settled. */
	void StopIgnoringVictim();

	/** A timed, swept move in a straight line to Target. Replaces any current one. */
	void ApplyTimedMove(const FVector& Target, float Duration, FName InstanceName);

	/** Applies a root motion source with the settings every move here shares, replacing any current one. */
	void ApplyRootMotion(const TSharedPtr<struct FRootMotionSource>& Move);

	/** The capsule centre's distance from the jaws' bite centre: where the body lands short of its target. */
	float GetJawReach() const;

	/** Along the arc, cm/s: a full-length pounce's distance over its duration. */
	float GetPounceSpeed() const;

	/** A pounce from here along Direction, aimed TargetAlong ahead (the target's distance along it). */
	FDinoPounceRequest MakePounceRequest(const FVector& Direction, float TargetAlong) const;

	/**
	 * Whether it could pounce at Target from here, turned to face them: the check before a windup,
	 * so it never winds up for a jump it cannot make. A refusal is remembered for a moment
	 * (DinoPounceRules::ShouldRecheck) and logged when its kind changes.
	 */
	bool CanPounceAt(const ADinoCharacter* Target) const;

	/** Keeps a plan for the debug draw. */
	void RememberPlan(const FDinoPouncePlan& Plan) const;

	mutable TWeakObjectPtr<const ADinoCharacter> CheckedTarget;
	mutable double CheckedAt = -1.0e9;
	mutable FVector CheckedTargetAt = FVector::ZeroVector;
	mutable FVector CheckedFrom = FVector::ZeroVector;
	mutable bool bCheckedOk = false;

	/** The last refusal's kind, so each change is logged once; empty while it can pounce. */
	mutable FString LoggedRefusal;

	mutable FDinoPouncePlan LastPlan;
	mutable double LastPlanAt = -1.0e9;

	/** This pounce's time in the air, from its plan. */
	float PounceDuration = 0.0f;

	/** Past the end of its arc and still in the air, carrying on. Where the arc ended. */
	bool bCarrying = false;
	FVector CarryFrom = FVector::ZeroVector;
	void StopTimedMove();

	/**
	 * The current timed move's root motion source - the dash, or the climb onto the victim - so a
	 * stagger can remove it mid-flight. 0 = none.
	 */
	uint16 TimedMoveRootMotionId = 0;

	/**
	 * The victim this raptor's capsule is passing through. Ignored by this raptor's movement only:
	 * every other player still collides with it, and flares, which are not pawns, still hit it.
	 */
	TWeakObjectPtr<AActor> IgnoredVictim;

	FVector LungeDirection = FVector::ForwardVector;
	FTimerHandle PinTimer;

	/**
	 * Frames in which the creature moved during a windup.
	 *
	 * The windup should be stationary. Movement here almost always means the StateTree has no
	 * Attacking state, so the Hunting MoveTo is still driving the pawn - which reads in game as
	 * "the telegraph slides toward me". Reported by DinoAICheck.
	 */
	int32 WindupMovementFrames = 0;
};
