#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "AI/DinoNavRecoveryRules.h"
#include "AI/DinoPounce.h"
#include "DinoNavRecoveryComponent.generated.h"

class ADinoAIControllerBase;
class ACharacter;

/**
 * Gets a creature back onto its navmesh when it has ended up off it.
 *
 * Off the navmesh, pathfinding cannot start: every chase, search leg and wander fails before it
 * moves. A raptor that pounced onto a slope too steep for the navmesh stood there hunting, and
 * only another pounce at someone in reach ever moved it again.
 *
 * Checked by the controller every combat tick. After a moment off it on the ground, and not in an
 * attack, it finds points on its navmesh around it (rings of samples, plus the nearest), works out
 * how to reach each - walking straight there if the ground allows (DinoNavRecoveryRules::
 * WhyNotWalkable), otherwise leaping with the pounce's own aimed arc if it can leap - and tries
 * them cheapest first. Back on the navmesh, it stops at once and whatever it was doing carries on.
 *
 * While it is at this, the chase, search steps and idle wander hold still rather than issuing
 * moves that cannot work (ADinoAIControllerBase::MoveTo refuses any other move), so a stranded
 * search does not burn through its legs and give up. Attacks are still allowed: a raptor in reach
 * of someone pounces from where it stands, and the check starts over when the attack ends.
 *
 * Every way back failing is logged as an Error once per stranding, so the log checker fails the
 * session; it then tries again every RetrySeconds. There is no teleport.
 *
 * Server only, like all AI. On the controller, created in C++, tuned per species in the
 * controller Blueprint.
 */
UCLASS(ClassGroup = (Dino), meta = (DisplayName = "Dino Nav Recovery"))
class DINOGAME_API UDinoNavRecoveryComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UDinoNavRecoveryComponent();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/**
	 * Every combat tick, from the controller: notices being off the navmesh, and starts getting
	 * back. bMayAct false (attacking, staggered, in a vision test, stood down) stops anything under
	 * way and forgets it.
	 */
	void Update(bool bMayAct);

	/** Stops whatever it is doing and forgets it. Why is for the log; nothing is logged when idle. */
	void Cancel(const TCHAR* Why);

	/** True from the moment it starts getting back until it is back (or cancelled) - stranded included. */
	bool IsRecovering() const { return State != EState::Inactive; }

	/** In the air on a leap back: no attack may start. */
	bool IsLeaping() const { return State == EState::Leaping; }

	/** Whether the move being issued right now is its own, for ADinoAIControllerBase::MoveTo. */
	bool IsIssuingMove() const { return bIssuingMove; }

	/** Whether the creature is on its navmesh right now, by the same test pathfinding starts with. */
	bool IsOnNavmesh() const;

	/** One line for debug labels and DinoAIStatus. Empty when not recovering. */
	FString Describe() const;

	/**
	 * Where it stands, for the log: its position, whether pathfinding can start there and how far the
	 * navmesh it would start from is, and the slope underfoot. "On" can still mean a sliver beside it.
	 */
	FString DescribeFooting() const;

	/** See SearchRadius. */
	float GetSearchRadius() const { return SearchRadius; }

	/** For the self-check: whether this creature is where it can path from, and why not. */
	bool CheckOnNavmesh(FString& OutDetail) const;

	/** The ways back it found, coloured by how, and the one it is trying. Host only. */
	void DrawDebug(const UWorld* World, float Lifetime) const;

protected:
	/** Seconds on the ground off the navmesh before it acts: crossing a seam or an edge is not being stranded. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Recovery", meta = (ClampMin = "0.0"))
	float GraceSeconds = 0.3f;

	/**
	 * How far (cm) it looks for navmesh to get back to: roughly, how far from the edge of a patch
	 * without navmesh it can be and still get out. Looked at in 12 directions at several distances on
	 * the way out (DinoNavRecoveryRules::SearchRings). Further costs little when there is a way back,
	 * as only points that could be the best one have their ground checked (TakeCheapest); it costs
	 * most when there is none. Raise it if the log says `is stranded off its navmesh`.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Recovery", meta = (ClampMin = "150.0", ClampMax = "3000.0", ForceUnits = "cm"))
	float SearchRadius = 1500.0f;

	/** Climbing counts this many times over in a way back's cost, so down beats up. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Recovery", meta = (ClampMin = "1.0"))
	float UphillWeight = 3.0f;

	/** What a leap costs over walking the same line, in cm: it leaps only where it cannot walk. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Recovery", meta = (ClampMin = "0.0"))
	float LeapPenalty = 400.0f;

	/** No closer by half a metre for this long and a walk back is given up for the next way. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Recovery", meta = (ClampMin = "0.2"))
	float WalkPatienceSeconds = 1.5f;

	/** Most ways back tried before it counts as stranded. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Recovery", meta = (ClampMin = "1"))
	int32 MaxAttempts = 8;

	/** Stranded, it looks again this often - something may have moved, or it may have slid. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Recovery", meta = (ClampMin = "0.5"))
	float RetrySeconds = 3.0f;

private:
	enum class EState : uint8
	{
		Inactive,
		Walking,
		Leaping,
		Stranded
	};

	struct FWayBack
	{
		FVector Point = FVector::ZeroVector;
		float Distance2D = 0.0f;
		float Rise = 0.0f;
		DinoNavRecoveryRules::EWay Way = DinoNavRecoveryRules::EWay::None;
		/** The least it could cost until bChecked, then what it does. See TakeCheapest. */
		float Cost = 0.0f;
		bool bChecked = false;
		bool bTaken = false;
		FString WhyNotWalk;
	};

	ADinoAIControllerBase* GetController() const;
	ACharacter* GetCharacter() const;
	double Now() const;

	/** Looks around for ways back and starts the cheapest. */
	void Begin(const TCHAR* Why);

	/** Finds the navmesh points around where it stands. Whether each can be reached is checked as needed. */
	void FindWaysBack();

	/** Checks points, cheapest first, until the best untried way back is certain. False when none is left. */
	bool TakeNextWay(FWayBack& OutWay);

	/** Points checked, traces and time so far for the last search, for the log. */
	FString DescribeSearch() const;

	/** Starts the next way back in the list, skipping leaps that cannot be planned; stranded when none are left. */
	void StartNextAttempt();

	void TickWalk();
	void TickLeap();

	/** Back on the navmesh: stop, log, hand back. */
	void Finish();

	/** Removes the leap's root motion, if it is still going. */
	void StopLeapMotion();

	void SetState(EState NewState);

	FString DescribeWay(const FWayBack& Way) const;

	EState State = EState::Inactive;

	/** When it was first seen off the navmesh on the ground; negative while on it. */
	double OffSince = -1.0;

	/** This stranding: when it started, where, and attempts made. */
	double EpisodeStartedAt = 0.0;
	FVector EpisodeStartedFrom = FVector::ZeroVector;
	int32 Attempts = 0;
	bool bReportedStranded = false;
	double RetryAt = 0.0;

	TArray<FWayBack> Ways;
	FVector SearchedFrom = FVector::ZeroVector;
	int32 SearchTraces = 0;
	double SearchSeconds = 0.0;
	FWayBack Current;

	double AttemptStartedAt = 0.0;
	double LastProgressAt = 0.0;
	float BestRemaining = 0.0f;
	float WalkAllowance = 0.0f;

	float LeapDuration = 0.0f;
	uint16 LeapMotionId = 0;
	FDinoPouncePlan LastLeapPlan;

	bool bIssuingMove = false;
};

namespace DinoNavRecovery
{
	/**
	 * The ground under the straight line From -> To (both at the feet), every Spacing cm, as
	 * DinoNavRecoveryRules::WhyNotWalkable reads it: X the distance along, Y the ground's height.
	 *
	 * Each sample traces down from StepProbe above the last ground found to DropProbe below it, so
	 * a cliff reads as a drop or as no ground. Between samples a line at KneeHeight above the last
	 * ground looks for anything in the way - a wall taller than the probe, whose top a downward trace
	 * would start inside, or a trunk thinner than the spacing - and ends the profile with a climb of
	 * StepProbe there.
	 */
	DINOGAME_API TArray<FVector2f> SampleGround(const UWorld* World, const FVector& From, const FVector& To, float Spacing,
		float StepProbe, float DropProbe, float KneeHeight, ECollisionChannel Channel, const FCollisionQueryParams& QueryParams,
		const FCollisionResponseParams& ResponseParams);
}
