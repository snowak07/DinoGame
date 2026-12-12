#pragma once

#include "CoreMinimal.h"
#include "CollisionQueryParams.h"
#include "Engine/EngineTypes.h"
#include "GameFramework/RootMotionSource.h"
#include "DinoPounce.generated.h"

/**
 * The pounce's flight: from StartLocation to EndLocation along DinoPounceRules::PointAt, over
 * Duration. A root motion source of our own rather than the engine's because none of the engine's
 * can do it: FRootMotionSource_JumpForce always lands at the height it left, and MoveToForce only
 * bends its path with a curve *asset* - one built at runtime would not reach clients.
 *
 * Root motion sources replicate to every machine (ACharacter::RepRootMotion) and are simulated
 * there, so the arc is three plain values every machine can rebuild.
 *
 * Moves by the change along the path each frame, as the engine's jump does, never by "where it
 * should be now": something in the way blocks it and it does not drag itself back onto the path.
 * Past its end it carries on along the same curve, so its last velocity - kept when it finishes,
 * if the creature is still in the air - is the arc's own direction.
 */
USTRUCT()
struct DINOGAME_API FDinoRootMotionSource_Arc : public FRootMotionSource
{
	GENERATED_BODY()

	FDinoRootMotionSource_Arc();
	virtual ~FDinoRootMotionSource_Arc() = default;

	UPROPERTY()
	FVector StartLocation = FVector::ZeroVector;

	UPROPERTY()
	FVector EndLocation = FVector::ZeroVector;

	/** DinoPounceRules::BumpFor. */
	UPROPERTY()
	float Bump = 0.0f;

	virtual FRootMotionSource* Clone() const override;
	virtual bool Matches(const FRootMotionSource* Other) const override;
	virtual bool MatchesAndHasSameState(const FRootMotionSource* Other) const override;
	virtual bool UpdateStateFrom(const FRootMotionSource* SourceToTakeStateFrom, bool bMarkForSimulatedCatchup = false) override;
	virtual void PrepareRootMotion(float SimulationTime, float MovementTickTime, const ACharacter& Character,
		const UCharacterMovementComponent& MoveComponent) override;
	virtual bool NetSerialize(FArchive& Ar, UPackageMap* Map, bool& bOutSuccess) override;
	virtual UScriptStruct* GetScriptStruct() const override;
	virtual FString ToSimpleString() const override;

	/** The velocity this source gives between two times - what PrepareRootMotion applies. */
	FVector VelocityBetween(float FromSeconds, float ToSeconds, float TickSeconds) const;
};

template<>
struct TStructOpsTypeTraits<FDinoRootMotionSource_Arc> : public TStructOpsTypeTraitsBase2<FDinoRootMotionSource_Arc>
{
	enum
	{
		WithNetSerializer = true,
		WithCopy = true
	};
};

/** One arc the planner tried, for the log and the debug draw. */
struct FDinoPounceArcTry
{
	float Clearance = 0.0f;
	float Bump = 0.0f;

	/** Where along the arc (0-1) it was blocked; 1 when clear. */
	float BlockedAt = 1.0f;
	FString BlockedBy;
};

/** What the planner decided. */
struct DINOGAME_API FDinoPouncePlan
{
	bool bOk = false;

	/** Why not, when not. */
	FString Reason;

	/** The kind of refusal ("blocked", "no ground", "no room"), for logging a change once rather than every check. */
	FString ReasonKey;

	FVector Start = FVector::ZeroVector;
	FVector Landing = FVector::ZeroVector;
	float Bump = 0.0f;
	float Clearance = 0.0f;
	float ArcLength = 0.0f;

	/** Every arc tried, lowest first. The last is the one used when bOk. */
	TArray<FDinoPounceArcTry> Tries;

	/** How many clearances it could have tried. */
	int32 HeightsAvailable = 0;

	int32 Sweeps = 0;
	double Milliseconds = 0.0;

	/** The slope of the ground it lands on, degrees, and whether the creature could stand there. */
	float LandingSlopeDegrees = 0.0f;
	bool bLandingWalkable = true;

	/** "4.8 m ahead, up 1.3 m, peaking 1.9 m above the higher end (height 2 of 3), onto ground sloping 12 deg". */
	FString DescribeArc() const;

	/** "(34 sweeps, 0.11 ms)". */
	FString DescribeCost() const;
};

/** The shape and collision of the creature making the pounce, and the limits it pounces within. */
struct FDinoPounceRequest
{
	/** The creature's capsule centre now. */
	FVector Start = FVector::ZeroVector;

	/** Flat unit direction of the pounce. */
	FVector Direction = FVector::ForwardVector;

	/** Horizontal distance to land at (DinoPounceRules::LandingDistance). */
	float Distance = 0.0f;

	float CapsuleRadius = 60.0f;
	float CapsuleHalfHeight = 100.0f;

	float MaxClimb = 250.0f;
	float MaxDrop = 600.0f;

	/**
	 * The creature's walkable floor (CharacterMovement GetWalkableFloorZ), only to say whether it
	 * lands on ground it can stand on: steeper, it slides on down after landing.
	 */
	float WalkableFloorZ = 0.71f;

	/** Peak clearances to try, lowest first (DinoPounceRules::ClearancesToTry). */
	TArray<float> Clearances;

	/** The channel and responses the creature's movement collides with. */
	ECollisionChannel Channel = ECC_Pawn;
	FCollisionQueryParams QueryParams;
	FCollisionResponseParams ResponseParams;
};

/**
 * A creature that can leap, and how: the pounce's own arc used to get somewhere rather than to
 * attack (getting back onto its navmesh). From UDinoAttackComponent::GetLeapAbility.
 */
struct FDinoLeapAbility
{
	/** Longest leap, along the ground. */
	float MaxDistance = 0.0f;

	/** Along the arc, cm/s. */
	float Speed = 0.0f;

	/** Lowest peak above the higher end; raised in dino.Pounce.ArcStep steps when blocked. */
	float ArcHeight = 90.0f;
};

namespace DinoPounce
{
	/**
	 * Plans a pounce: finds the ground to land on at Distance along Direction, within the height
	 * limits and with room for the capsule, then sweeps the capsule along the arc to it at each
	 * clearance in turn and takes the lowest clear one. Players and creatures are never in the way
	 * (they move; the sweep during the flight handles them) - set that up in ResponseParams.
	 */
	DINOGAME_API FDinoPouncePlan Plan(const UWorld* World, const FDinoPounceRequest& Request);

	/**
	 * Fills in the channel, responses and ignored actors a creature's capsule moves with, the way
	 * the movement component sweeps it, minus every pawn.
	 */
	DINOGAME_API void InitCollision(const class UPrimitiveComponent* Capsule, FDinoPounceRequest& Request);

	/**
	 * Flies Character along Plan for Duration: our arc as a root motion source, replacing nothing
	 * else. With bKeepMomentum, still in the air when the arc ends, it carries on at the arc's last
	 * velocity until it lands; otherwise it stops dead and drops. Returns the source's ID, to remove
	 * it early (on landing short); 0 if it could not be applied.
	 */
	DINOGAME_API uint16 Launch(class ACharacter& Character, const FDinoPouncePlan& Plan, float Duration, FName InstanceName, bool bKeepMomentum);

	/** Draws a plan: each try green where clear, red from where it was blocked, and the landing. */
	DINOGAME_API void DrawPlan(const UWorld* World, const FDinoPouncePlan& Plan, float Lifetime);
}
