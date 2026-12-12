#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "AI/DinoAITypes.h"
#include "AI/DinoMoveRules.h"
#include "DinoCombatTypes.h"
#include "DinoAIControllerBase.generated.h"

class ADinoBush;
class ADinoCharacter;
class UAIPerceptionComponent;
class UDinoAttackComponent;
class UDinoIdleComponent;
class UDinoNavRecoveryComponent;
class UAISenseConfig_Sight;
class UAISenseConfig_Hearing;
class UStateTreeAIComponent;
class UEnvQuery;
struct FEnvQueryResult;

/**
 * Shared perception and target tracking for every creature.
 *
 * Holds no species behaviour — no patrol, no flee. It answers one question and answers it
 * the same way for every dinosaur: what do I currently know about, and where do I think it
 * is? Species behaviour consumes that from a StateTree.
 *
 * Attacks split the same way. This decides *when* - it owns awareness and targets - and the
 * species' UDinoAttackComponent decides *how*. Only the component base class is visible from
 * here, so a new attack style needs no changes in this class.
 *
 * AI controllers exist only on the server and never replicate, so nothing here is
 * visible to clients. Anything a client needs must go through the pawn — see
 * ADinoCreature::SetAwareness.
 *
 * Deliberately not Abstract, although it is only ever used through a per-species Blueprint.
 * Editor class pickers hide abstract classes, and a StateTree's schema has to name this class
 * as its AI Controller Class - naming a species' Blueprint instead means the tree refuses to
 * start on every other species, including a duplicated controller Blueprint, which is a
 * sibling rather than a child.
 */
UCLASS()
class DINOGAME_API ADinoAIControllerBase : public AAIController
{
	GENERATED_BODY()

public:
	ADinoAIControllerBase();

	/** The actor currently perceived, or last perceived and not yet given up on. */
	UFUNCTION(BlueprintPure, Category = "Dino|AI")
	AActor* GetCurrentTarget() const { return CurrentTarget; }

	/** IsValidTarget, for the self-check, so it judges targets by the very rule the AI uses. */
	bool IsAcceptableTarget(const AActor* Actor) const { return IsValidTarget(Actor); }

	/**
	 * The nearest valid player this creature can see right now, other than Exclude. The one
	 * answer to "who is closest" - used to acquire, to switch while hunting, by the vision test
	 * and by the self-check.
	 */
	AActor* FindNearestVisibleTarget(const AActor* Exclude = nullptr, float* OutDistance = nullptr) const;

	/** Whether sight currently reports Actor - live contact, not memory. */
	bool IsInSight(const AActor* Actor) const;

	/** Seconds since CurrentTarget last changed to a different actor. */
	double GetSecondsSinceTargetChange() const;

	/** See TargetSwitchCooldown. */
	float GetTargetSwitchCooldown() const { return TargetSwitchCooldown; }

	/**
	 * Server only. Something worth a look at Location - a voice, a flare hit, a player felt up
	 * close - with Source the player responsible. Unless the creature is already hunting or
	 * attacking (DinoTargetRules::ShouldInvestigate), it searches there: from idle it starts
	 * searching, mid-search it turns to the new spot at once.
	 *
	 * Searching, not hunting: it knows where to look, not where you are. Its sight decides the rest.
	 *
	 * Hunting a target that is out of sight, a noise from that same target updates where it
	 * thinks they are - talking while hiding gives you away - but never switches the hunt.
	 *
	 * bForce (a flare hit): investigates even out of a hunt, and if mid-attack or staggered,
	 * waits for that to end and then does it. Otherwise a raptor shot off a pinned player would
	 * see its victim again the moment its stagger ended and go straight back.
	 *
	 * Returns whether it is now investigating (or will, once its attack ends).
	 */
	bool Investigate(const FVector& Location, AActor* Source, const TCHAR* Reason, bool bForce = false);

	/** For UDinoNoiseSubsystem: true at most once per Interval, so a long sentence or a walk is one reaction a second. */
	bool CanReactToNoise(double Now, double Interval);

	/**
	 * How far this creature sees right now: SightRadius for something new, the wider
	 * LoseSightRadius for something already seen (a vision test closes the gap). What
	 * ADinoCharacter::CanBeSeenFrom shortens for a crouched player.
	 */
	float GetSightRange(bool bAlreadySeen) const;

	/** Where the target was last perceived. Meaningless while there has never been one. */
	UFUNCTION(BlueprintPure, Category = "Dino|AI")
	FVector GetLastKnownLocation() const { return LastKnownLocation; }

	/** True while the target is actually being perceived right now, not merely remembered. */
	UFUNCTION(BlueprintPure, Category = "Dino|AI")
	bool HasLiveContact() const { return bHasLiveContact; }

	/**
	 * Whether the hunt it last started was on the player it was already hunting, never out of its
	 * sight in between - shot, it went to look where the flare came from and turned straight back.
	 * Not a new sighting, so no Alert. For UDinoCreatureSoundComponent.
	 */
	bool DidHuntResumeInSight() const { return bHuntResumedInSight; }

	/** Whether the player it was last hunting is still in its sight, so leaving the hunt is not "lost them". */
	bool HasHuntedInSight() const { return HuntedTarget.IsValid() && !bLostSightOfHunted; }

	UFUNCTION(BlueprintPure, Category = "Dino|AI")
	EDinoAwareness GetAwareness() const;

	// --- Searching ------------------------------------------------------------------------

	/**
	 * Where the target probably went: last known location projected along its heading when
	 * contact was lost. Exposed for the EQS context of the same name.
	 */
	UFUNCTION(BlueprintPure, Category = "Dino|AI")
	FVector GetPredictedTargetLocation() const;

	/**
	 * The point the creature is walking to right now.
	 *
	 * Distinct from the prefetched candidate below, and the one worth drawing: the prefetch is
	 * overwritten the instant a leg begins, so showing it puts the marker one destination ahead
	 * of where the creature is actually going.
	 */
	UFUNCTION(BlueprintPure, Category = "Dino|AI")
	FVector GetActiveSearchDestination() const { return ActiveSearchDestination; }

	/** Current effective search radius, for debug draw. */
	UFUNCTION(BlueprintPure, Category = "Dino|AI")
	float GetSearchRadiusForDebug() const { return CurrentSearchRadius(); }

	/**
	 * Whether the creature moves at the speed its awareness calls for (DinoMoveRules::SpeedFactor),
	 * for the self-check. OutDetail names the speed and the share of its full speed.
	 */
	bool CheckMoveSpeed(FString& OutDetail) const;

	/**
	 * Whether the creature can walk the slopes its navmesh covers (DinoMoveRules::CanWalkItsNavmesh),
	 * for DinoAICheck and the self-check. True with no navmesh to judge by.
	 */
	bool CheckSlopes(FString& OutDetail) const;

	/** The Unaware behaviour - milling about. Driven by the Dino Idle StateTree task. */
	UDinoIdleComponent* GetIdleComponent() const { return Idle; }

	/** Gets it back onto its navmesh when it ends up off it. */
	UDinoNavRecoveryComponent* GetNavRecovery() const { return NavRecovery; }

	/**
	 * True while it is getting back onto its navmesh (or stranded off it). The chase, the search
	 * step and the idle wander hold still meanwhile: off the navmesh their moves cannot work.
	 */
	bool IsRecoveringNavmesh() const;

	/**
	 * Every move goes through here. While it gets back onto its navmesh, any move but recovery's own
	 * is refused - something issuing a pathfinding move from off the navmesh fails anyway, and would
	 * cancel the walk back.
	 */
	virtual FPathFollowingRequestResult MoveTo(const FAIMoveRequest& MoveRequest, FNavPathSharedPtr* OutPath = nullptr) override;

	/**
	 * The navmesh this creature was matched to, by its capsule size - see SupportedAgents in
	 * DefaultEngine.ini. Pass it to every navigation query made here: one that names no navmesh
	 * is answered from the first agent's, so a raptor would pick points only a T-Rex can reach.
	 */
	class ANavigationData* GetCreatureNavData() const;

	/** Recorded by the search task when it issues a move, so debug draw follows reality. */
	void SetActiveSearchDestination(const FVector& Destination);

	/**
	 * The closest point to Wanted this creature can actually walk to, on its own navmesh: Wanted
	 * itself when reachable, otherwise the end of the longest partial path toward it. False only
	 * when there is no path at all (the creature is off its navmesh).
	 *
	 * Every search leg goes through this. A spot off the creature's navmesh - a player in a gap
	 * between bushes narrower than a raptor - used to fail every move instantly, and the search
	 * retried that same spot thousands of times instead of coming as close as it could.
	 */
	bool ResolveReachablePoint(const FVector& Wanted, FVector& OutPoint) const;

	// --- Bushes ---------------------------------------------------------------------------------
	// A bush (ADinoBush) hides a player from sight and the close sense. This creature finds them
	// anyway by bumping into them, walking into their bush, or checking it as a search step
	// (DinoTargetRules::FindsHiddenPlayer). Found, the bush stops hiding them from this creature.

	/**
	 * The bush this creature found Player in, while they are still in it - that bush no longer
	 * hides them from it (ADinoCharacter::CanBeSeenFrom). Null otherwise.
	 */
	const ADinoBush* GetBushRevealedIn(const AActor* Player) const;

	/** Found Player in Bush: the bush stops hiding them from this creature, and it turns to look. */
	void RevealPlayer(ADinoCharacter* Player, ADinoBush* Bush, const TCHAR* How);

	/**
	 * Makes a trace from this creature to Player pass through the bush it found them in. Every
	 * trace that decides what it can see or reach goes through here: the attacks' line check
	 * once missed it, and a raptor that had found a player stood next to them, never pouncing.
	 */
	void IgnoreBushFoundIn(FCollisionQueryParams& Params, const AActor* Player) const;

	/** Nothing blocks Visibility between From and Player, but Player and the bush this creature found them in. */
	bool HasClearLineTo(const FVector& From, const AActor* Player) const;

	/** The bush this creature is walking to check or checking now, for debug draw. */
	const ADinoBush* GetBushBeingChecked() const { return BushToCheck.Get(); }
	bool IsCheckingBush() const { return bCheckingBush; }

	/**
	 * Search step, before a leg: when DinoTargetRules::ShouldCheckBushNext says so, the leg goes
	 * to the edge of a bush instead - replacing InOutDestination - and the next step checks it.
	 */
	void ChooseBushToCheck(FVector& InOutDestination);

	/**
	 * Search step, at its start: true when the last leg walked to a bush and is close enough to
	 * check it. The check then runs instead of a leg. False otherwise, including when the walk
	 * ended out of reach (the bush is skipped).
	 */
	bool BeginBushCheckIfArrived();

	/** Search step, each tick of a check: true while it goes on, false once it has finished. */
	bool TickBushCheck();

	/** Stops a check in progress - the search step was left for something else. */
	void CancelBushCheck(const TCHAR* Reason);

	/** The candidate chosen for the *next* leg. Seeded to LastKnownLocation on contact loss. */
	UFUNCTION(BlueprintPure, Category = "Dino|AI")
	FVector GetNextSearchPoint() const { return NextSearchPoint; }

	/**
	 * Kicks off an async EQS query for the next place to look.
	 *
	 * Async, so the result is not ready when this returns - by design. It is called on
	 * *arrival* at the current point, so the next one is already chosen by the time the
	 * creature needs it, and the query never stalls movement.
	 *
	 * Falls back to a random reachable navmesh point when no query is assigned or the query
	 * fails, so Searching degrades to wandering rather than to standing still.
	 */
	void RequestNextSearchPoint();

	/** Convenience: sets awareness on the possessed creature. Server only. */
	UFUNCTION(BlueprintCallable, Category = "Dino|AI")
	void SetAwareness(EDinoAwareness NewAwareness);

	/** One-line summary for the DinoAIStatus console command. */
	FString DescribeState() const;

	// --- Diagnostics ----------------------------------------------------------------------
	// Counters rather than logs, because the questions that matter here are "is this happening
	// at all" and "how often", which a scrolling log answers badly and an on-screen number
	// answers instantly.

	/** Called by the search task each time a leg begins. */
	void NotifySearchLegStarted();

	/** Called by the search task every tick. If this stops rising, the task is not ticking. */
	void NotifySearchTick();

	/** Compact live readout: leg number, time in leg, tick count, last query outcome. */
	FString DescribeSearchDiagnostics() const;

	/**
	 * The last few legs, newest first.
	 *
	 * A live readout is unreadable when legs turn over in under a second, and the interesting
	 * leg is always the one that just scrolled away. This keeps them.
	 */
	void DescribeSearchHistory(TArray<FString>& OutLines) const;

	/** Validates the pieces a working creature needs, reporting each one pass or fail. */
	void RunSetupCheck(TArray<FString>& OutLines) const;

	// --- Debug state control ------------------------------------------------------------
	// Lets a state be tested on its own, before the triggers that reach it are trusted.

	/**
	 * Forces awareness and locks it, so perception cannot overwrite it.
	 *
	 * The lock is the point. Without it, forcing Searching while the creature can see you
	 * is undone on the next perception update a frame later, and the command looks broken.
	 */
	void DebugForceAwareness(EDinoAwareness NewAwareness);

	/** Releases the lock and hands control back to perception. */
	void DebugReleaseAwareness();

	bool IsAwarenessLocked() const { return bAwarenessLocked; }

	// --- Vision test ---------------------------------------------------------------------------
	// Answers one question: from where it stands and the way it faces, can this creature see a
	// player *right now*? The StateTree is paused, so it never moves, turns or attacks, and
	// awareness is rebuilt from what sight currently reports every time it is checked: Hunting if
	// a player is in sight this instant, Unaware if not. Nothing carries over between checks - no
	// hunt persistence, no search, no memory, no eyes left tracking a target, and no wider
	// lose-sight radius for something already seen.

	/** Server only. Turning it off resumes normal AI from whatever it can see at that moment. */
	void SetVisionTest(bool bEnable);

	/**
	 * Server only: the run is over - stop for good. Drops any attack (letting go of anyone pinned),
	 * forgets its target, stops moving, pauses its StateTree, and ignores everything it senses from
	 * then on. Until the map reloads; there is no way back. Why is for the log.
	 */
	void StandDown(const TCHAR* Why);

	bool HasStoodDown() const { return bStoodDown; }

	/** The nest it keeps to while it has prey there, or null when it hunts anywhere. */
	class ADinoRaptorNest* GetGuardedNest() const { return GuardedNest.Get(); }

	bool IsInVisionTest() const { return bVisionTest; }

	/**
	 * Draws the sight fan, and a line to every living player: green if seen, red if not, labelled
	 * with the reason. Host only - the perception data lives with the controller.
	 */
	void DrawVisionTest(const UWorld* World, float Lifetime) const;

	// --- Combat ------------------------------------------------------------------------------

	/** This creature's attack, or null for one that never attacks. */
	UDinoAttackComponent* GetAttackComponent() const { return AttackComponent; }

	/**
	 * True while the attack component is doing anything - winding up, lunging, holding a
	 * victim, recovering, or staggered.
	 *
	 * While engaged, perception keeps updating what the creature knows but may not change its
	 * awareness. Otherwise losing sight mid-devour would drop it to Searching, the StateTree
	 * would leave the Attacking state, and the "unstoppable" devour would be stopped by the
	 * victim's own head blocking the sight trace.
	 */
	bool IsEngagedInAttack() const;

	/** Called by the attack StateTree task while awareness is debug-locked. */
	bool TryStartForcedAttack();

	/** Called by the attack StateTree task when its state is left mid-attack. */
	void CancelAttackFromStateTree();

	/** Called by the creature when it dies. Stops every decision this controller makes. */
	void HandleCreatureDied();

	// --- Chasing -------------------------------------------------------------------------------

	/**
	 * Keeps a move toward Request's goal actor going. Called every tick by the Hunting task.
	 *
	 * Issues a new move only when needed: the last one ended (reached the target, got blocked,
	 * lost its path), the goal actor changed, or bForceNewMove. Throttled so a target that
	 * cannot be reached costs one pathfinding query every quarter second rather than one per
	 * frame.
	 */
	void MaintainChase(const FAIMoveRequest& Request, bool bForceNewMove);

	/** Ends the chase and stops the current move. Called when the Hunting state is left. */
	void StopChase();

	/**
	 * Readout for debug draw and DinoAIStatus: moves issued, how many were restarts after a move
	 * ended, how the last move ended, and whether the current path is partial.
	 *
	 * The restart count is the evidence that the chase is recovering from moves that end on
	 * their own. Before the chase existed, each of those was a silent stall.
	 */
	FString DescribeChase() const;

protected:
	virtual void BeginPlay() override;
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;

	/** Records how every move ended, for DescribeChase. */
	virtual void OnMoveCompleted(FAIRequestID RequestID, const FPathFollowingResult& Result) override;

	/** Sight cone. Beyond LoseSightRadius a live contact becomes a memory. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float SightRadius = 4000.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float LoseSightRadius = 5000.0f;

	/**
	 * Half-angle. 90 gives a 180-degree field of view; 30 a 60-degree cone. Narrow on purpose
	 * (it was 70): sight is the confirmation, not the first warning. A creature is meant to
	 * find you through voices, flares and getting too close (CloseSenseRadius), then see you.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "1.0", ClampMax = "180.0"))
	float PeripheralVisionAngle = 30.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float HearingRange = 6000.0f;

	/**
	 * Moves the apex of the sight cone backward for the cone test only.
	 *
	 * Without this a tall creature cannot see something at its own feet: the direction from
	 * its eyes down to an adjacent target approaches 90 degrees below forward, well outside
	 * the cone, so it loses sight of a player the moment it catches them. Pulling the apex
	 * back makes that angle shallow enough to fall inside the cone.
	 *
	 * Scale it with the creature. Small animals need little or none.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float PointOfViewBackwardOffset = 500.0f;

	/** Ignores anything closer than this to the moved-back apex, so the offset does not grant vision behind. Keep below PointOfViewBackwardOffset. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float NearClippingRadius = 300.0f;

	/**
	 * Distance within which an already-seen target is seen *automatically*.
	 *
	 * Disabled by default (-1), and it should stay that way for anything the player is meant
	 * to hide from. UAISense_Sight::ShouldAutomaticallySeeTarget bypasses both the vision cone
	 * and the line-of-sight trace, so a positive value here means the creature sees through
	 * walls and behind itself anywhere inside that radius. It was added to paper over a
	 * creature losing a target at its own feet - a problem PointOfViewBackwardOffset solves
	 * properly, without breaking cover.
	 *
	 * Raise it only for creatures that are supposed to be hard to escape once noticed.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception")
	float AutoSuccessRangeFromLastSeen = -1.0f;

	/**
	 * How long the creature keeps hunting after losing sight, before it drops to searching.
	 *
	 * Without this, one frame of broken line of sight ends a chase: a pillar clipped at speed,
	 * or a body that turned to follow its path and swung the target out of the sight cone.
	 * A predator that gives up the instant it cannot see you is trivially escaped by circling.
	 *
	 * Note what this buys the creature: during the window it still homes on the target's live
	 * position, not its last known one, so it is briefly allowed to track through cover. Kept
	 * short for that reason - it should read as momentum, not as x-ray vision. Set to 0 to
	 * restore the old behaviour of dropping to Searching immediately.
	 *
	 * In distance, it is this many seconds at the player's 600 cm/s: 1.5 s follows them about 9 m
	 * past the corner they went behind, 3 s about 18 m.
	 *
	 * Why it was 3 until December 2026: it went in (September 2026) because a player could out-turn
	 * the creature and drop it to searching far too easily, above all while it rounded terrain. The
	 * main cause was found just after: the controller's tick was off, so the sight cone had never
	 * turned from the direction it spawned in. With that fixed and the eyes tracking the target
	 * (bTrackTargetWithEyes), 3 s was mostly an advantage over a player who really had broken line
	 * of sight. If hunts start
	 * ending on brief cover again (the log's "lost sight of" then "giving up the chase" with the
	 * player still close and in the open), raise this before widening the sight cone.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float HuntPersistenceAfterLosingSight = 1.5f;

	/**
	 * While hunting, the creature goes after whichever valid player it can see is closest - and
	 * after any change of target, commits to the new one for this long. Without the commitment
	 * two players at similar distances would have it flicking between them every tick.
	 * See DinoTargetRules::ShouldSwitchTarget.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float TargetSwitchCooldown = 2.0f;

	/**
	 * Within this distance of its body - in any direction, but not through walls - a creature
	 * notices a player and investigates. With a narrow sight cone, the space right behind a
	 * creature would otherwise be perfectly safe. 0 turns it off.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float CloseSenseRadius = 300.0f;

	/**
	 * After a flare hit sends it toward the shooter, how long sight can only lock on to the
	 * shooter. Without it, a raptor shot off a pinned player would see its victim the moment its
	 * stagger ended and go straight back - the shot would buy nothing.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float ForcedInvestigationCommitSeconds = 3.0f;

	/** How often a player still within close range re-draws the creature's search onto them. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.1"))
	float CloseSenseInterval = 2.0f;

	/**
	 * Whether the creature keeps its eyes on the target while chasing.
	 *
	 * The sight cone is centred on the controller's control rotation, not on the body:
	 * APawn::GetViewRotation returns the controller's rotation, and AAIController::UpdateControlRotation
	 * aims that at the focus when one is set and copies the pawn's own facing when none is.
	 * With no focus, a creature that orients to its movement looks along its path - so while
	 * it rounds terrain to reach you, it is not looking at you, and loses sight of a target
	 * standing in the open.
	 *
	 * Setting focus decouples the two: the body still turns to follow its path (bUseControllerRotationYaw
	 * is false, so the focus never rotates the body) while the eyes track the target.
	 *
	 * Consequence worth knowing: while focused, the target cannot leave the sight cone, so
	 * breaking line of sight or outrunning LoseSightRadius become the only ways to escape.
	 * That is the intent for a predator, but it is why this is a switch rather than a given.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception")
	bool bTrackTargetWithEyes = true;

	/**
	 * How long a lost target stays worth searching for before the creature gives up and
	 * returns to idle. This is the length of the player's escape window, so it is a
	 * tuning dial for tension rather than a technical constant.
	 *
	 * Timed from when searching actually begins, so HuntPersistenceAfterLosingSight does not
	 * eat into it.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Perception", meta = (ClampMin = "0.0"))
	float MemoryDuration = 20.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Dino|AI|Perception")
	TObjectPtr<UAIPerceptionComponent> Perception;

	/**
	 * Query run to choose the next search point. Leave unset and searching falls back to
	 * random reachable points, which works but does not reason about cover or your heading.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Searching")
	TObjectPtr<UEnvQuery> SearchQuery;

	/**
	 * Longest a single search leg may take before it is abandoned and a new point chosen.
	 *
	 * Without this a creature that cannot reach its destination - a point across a gap, or
	 * one it keeps sliding off - stands there until the whole search times out. The search
	 * then looks broken when it is merely stuck on one bad point.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Searching", meta = (ClampMin = "0.5"))
	float SearchLegTimeout = 5.0f;

	/**
	 * How much the search area grows with each leg, as a fraction of the base radius.
	 *
	 * A fixed radius makes a creature orbit the spot you vanished from for the whole search,
	 * which reads as "it keeps going back to the same place". Widening models the fact that
	 * you have had more time to get further away.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Searching", meta = (ClampMin = "0.0"))
	float SearchRadiusGrowthPerLeg = 0.35f;

	/** Ceiling on that growth, as a multiple of the base radius. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Searching", meta = (ClampMin = "1.0"))
	float SearchRadiusMaxMultiplier = 4.0f;

	/**
	 * Speed while searching or going to look at a noise or where a flare came from, as a share of
	 * its full hunting speed (Max Walk Speed on the creature's Character Movement).
	 *
	 * The player's escape dial once line of sight is broken. 0.6 of a 690 cm/s raptor is 414 cm/s:
	 * slower than a running player (600), faster than a crouched, silent one (300). So running
	 * gains ground but is heard within 6 m, and sneaking is quiet but has to use the head start. At
	 * 1 it searches at a full run, as it did until December 2026, and there was no time to slip away.
	 * Seeing the player again puts it straight back to full speed.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Searching", meta = (ClampMin = "0.05", ClampMax = "1.0"))
	float SearchSpeedMultiplier = 0.6f;

	/** Radius for the fallback wander when no EQS query is assigned. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Searching", meta = (ClampMin = "100.0"))
	float FallbackSearchRadius = 1500.0f;

	/**
	 * How far ahead of the last known location to project the target's heading.
	 *
	 * Effectively how far the creature assumes you kept running. Too short and it searches
	 * where you were; too long and it overshoots past you entirely.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|AI|Searching", meta = (ClampMin = "0.0"))
	float HeadingPredictionDistance = 1000.0f;

	/**
	 * Runs this creature's behaviour tree asset. Assign the StateTree on the Blueprint
	 * child under Dino | AI; with none assigned the creature perceives normally but never
	 * acts on it.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Dino|AI")
	TObjectPtr<UStateTreeAIComponent> StateTreeAI;

	/**
	 * What the creature does with nothing to hunt. Created here so every controller Blueprint
	 * has one; select it in the Components panel to tune wandering per species.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Dino|AI")
	TObjectPtr<UDinoIdleComponent> Idle;

	/**
	 * Gets it back onto its navmesh after a pounce or a slide leaves it off it. Created here so every
	 * controller Blueprint has it; select it in the Components panel to tune it per species.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Dino|AI")
	TObjectPtr<UDinoNavRecoveryComponent> NavRecovery;

	// --- Perception output ------------------------------------------------------------
	// Exposed as properties rather than only through the getters above, because StateTree
	// bindings read properties. These are what the behaviour tree actually consumes.

	/** The actor currently perceived, or last perceived and not yet forgotten. */
	UPROPERTY(BlueprintReadOnly, Category = "Dino|AI")
	TObjectPtr<AActor> CurrentTarget;

	/** Where the target was last perceived. Only meaningful once CurrentTarget is set. */
	UPROPERTY(BlueprintReadOnly, Category = "Dino|AI")
	FVector LastKnownLocation = FVector::ZeroVector;

	/** True while the target is perceived right now, as opposed to merely remembered. */
	UPROPERTY(BlueprintReadOnly, Category = "Dino|AI")
	bool bHasLiveContact = false;

	/**
	 * The player it was last hunting, kept through an interruption (a flare, an attack, a forced
	 * investigation) until it forgets them. bHasLiveContact cannot answer "did it ever lose sight
	 * of them": investigating clears it even with the player in plain view.
	 */
	TWeakObjectPtr<AActor> HuntedTarget;

	/** Set by any loss of sight of HuntedTarget, whatever the creature was doing at the time. */
	bool bLostSightOfHunted = true;

	/** See DidHuntResumeInSight. Decided as each hunt starts. */
	bool bHuntResumedInSight = false;

	void ForgetHunted();

	/** Target's normalised heading when contact was lost. Zero if it was stationary. */
	UPROPERTY(BlueprintReadOnly, Category = "Dino|AI")
	FVector LastKnownDirection = FVector::ZeroVector;

	/** Candidate for the next leg, chosen while the current one is still being walked. */
	UPROPERTY(BlueprintReadOnly, Category = "Dino|AI")
	FVector NextSearchPoint = FVector::ZeroVector;

	/** Where the creature is actually moving right now. */
	UPROPERTY(BlueprintReadOnly, Category = "Dino|AI")
	FVector ActiveSearchDestination = FVector::ZeroVector;

	/** Called when a target is seen or heard for the first time in this encounter. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Dino|AI", meta = (DisplayName = "On Target Acquired"))
	void BP_OnTargetAcquired(AActor* Target, bool bBySight);

	/** Called when live contact is lost. LastKnownLocation is already updated. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Dino|AI", meta = (DisplayName = "On Contact Lost"))
	void BP_OnContactLost(AActor* Target, FVector LastKnown);

	/** Called when memory expires and the creature stops caring. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Dino|AI", meta = (DisplayName = "On Target Forgotten"))
	void BP_OnTargetForgotten();

private:
	UFUNCTION()
	void HandlePerceptionUpdated(AActor* Actor, FAIStimulus Stimulus);

	/**
	 * Takes Actor as the current target. The success half of HandlePerceptionUpdated, split
	 * out so the post-kill re-scan acquires a new target through exactly the same path.
	 */
	void AcquireTarget(AActor* Actor, const FVector& SensedLocation, bool bBySight);

	// --- Combat ------------------------------------------------------------------------------

	/**
	 * Every 0.1s, server only: drops targets that stopped being valid, and asks the attack
	 * component whether it can attack. A timer rather than Tick because a tenth of a second is
	 * well inside human reaction time, and this is cheap to skip on idle creatures.
	 */
	void TickCombat();

	/**
	 * Hunting only, never mid-attack: switches to the nearest visible player when
	 * DinoTargetRules::ShouldSwitchTarget says so. Every combat tick, because perception only
	 * reports changes - a second player walking closer while staying in sight is not one.
	 */
	void ReconsiderTarget();

	/** World time CurrentTarget last changed to a different actor, for TargetSwitchCooldown. */
	double LastTargetChangeTime = -1.0e9;

	/** Close-range sense, from the combat tick. See CloseSenseRadius. */
	void CheckCloseSense();
	double LastCloseSenseTime = -1.0e9;

	/** From the combat tick: finds players hiding in a bush it bumped into them in, or walked into. */
	void CheckHiddenPlayers();

	/** The check's time is up: everyone still inside is found. */
	void FinishBushCheck();

	/** A new search: no bush checked yet. */
	void ResetBushChecks();

	bool HasCheckedBush(const ADinoBush* Bush) const;

	/** Players this creature found in a bush, and which bush. Holds only while they stay in it. */
	TMap<TWeakObjectPtr<const AActor>, TWeakObjectPtr<ADinoBush>> RevealedIn;

	/** Bushes checked this search, so it moves on to others. */
	TArray<TWeakObjectPtr<ADinoBush>> CheckedBushes;

	TWeakObjectPtr<ADinoBush> BushToCheck;
	bool bWalkingToBush = false;
	bool bCheckingBush = false;
	double BushCheckEndTime = 0.0;

	/** The last leg was a bush check, so the next one covers open ground. */
	bool bLastLegCheckedBush = false;

	double LastVoiceReactionTime = -1.0e9;

	/**
	 * Idle or searching, takes the nearest player in sight. Perception only reports changes, so a
	 * player already standing in view when the creature started searching would otherwise never
	 * be noticed - until they stepped out of sight and back in.
	 */
	void AcquireVisibleWhileNotHunting();

	/** World time until which only ForcedInvestigationSource can be acquired by sight. */
	double ForcedInvestigationUntil = -1.0e9;
	TWeakObjectPtr<AActor> ForcedInvestigationSource;

	/** "Ignored, already hunting" is logged at most this often, or a talking target would flood the log. */
	double LastIgnoredLogTime = -1.0e9;

	/**
	 * The victim a flare shot this creature off, and until when it leaves them alone
	 * (dino.AI.FlaredVictimIgnoreSeconds) - long enough for a teammate to revive them. Without it
	 * the raptor came straight back to finish them as soon as the shooter was out of sight.
	 */
	TWeakObjectPtr<AActor> FlaredOffVictim;
	double FlaredOffVictimUntil = -1.0e9;

	/** A forced investigation (flare hit) received mid-attack, carried out when the attack ends. */
	bool bHasPendingForcedInvestigation = false;
	FVector PendingInvestigationLocation = FVector::ZeroVector;
	TWeakObjectPtr<AActor> PendingInvestigationSource;
	FString PendingInvestigationReason;

	/**
	 * Set by Investigate, cleared when a search leg starts walking to it. While set, the search
	 * query's late answers do not overwrite the investigated spot - the query was asked before
	 * the noise, about a search that no longer matters.
	 */
	bool bInvestigatePointPending = false;

	/** Adopts the attack's victim as the target and switches awareness to Attacking. */
	void HandleAttackBegan(ADinoCharacter* Victim);

	/** Chooses what comes after an attack: hunt on, search, re-target, or go idle. */
	void HandleAttackFinished(EDinoAttackOutcome Outcome);

	/**
	 * Forgets the current target immediately and looks for another visible one.
	 *
	 * Not ForgetTarget, which bails while there is live contact - and a corpse is still "seen".
	 * Perception tracks stimulus sources, so a dead player keeps being perceived; it is only
	 * IsValidTarget that says to stop caring about it.
	 */
	void DropCurrentTarget(const TCHAR* Reason);

	/** Adopts the nearest valid player currently in sight, if any. */
	bool TryAcquireVisibleTarget();

	bool IsCreatureDead() const;

	UPROPERTY(Transient)
	TObjectPtr<UDinoAttackComponent> AttackComponent;

	FDelegateHandle AttackBeganHandle;
	FDelegateHandle AttackFinishedHandle;
	FTimerHandle CombatTimer;

	// --- Chase state and diagnostics ----------------------------------------------------------

	bool bChasing = false;
	TWeakObjectPtr<AActor> ChaseGoal;
	double LastChaseMoveTime = -1.0;
	int32 ChaseMovesIssued = 0;
	int32 ChaseRestarts = 0;
	bool bChasePathPartial = false;
	FString LastChaseRequest = TEXT("none");
	FString LastMoveEnd = TEXT("none");

	/** The last chase situation logged (reachable / out of reach / no path), so it logs on change. */
	FString LastChaseSituation;

	/** Where the last chase path ended, when it stopped short of the target. For the log. */
	FVector LastChasePathEnd = FVector::ZeroVector;

	/** Says once, with everything needed to see why, that a hunting creature is not moving. */
	void ReportStalledChase();
	DinoMoveRules::FStallWatch ChaseStall;

	// --- Speed --------------------------------------------------------------------------------

	/**
	 * Sets the creature's speed for its awareness. The only thing that changes a creature's Max Walk
	 * Speed: two owners saving and restoring it around each other would compound the slowdowns.
	 */
	void RefreshMoveSpeed();

	/**
	 * Logs the values this creature is running with - speeds, tracking, slopes, recovery - once, so
	 * a log shows what it was tuned to and that an edit in the Blueprint or the level took.
	 */
	void LogTuning();
	bool bTuningLogged = false;

	/** Max Walk Speed as the creature Blueprint sets it, read on possession. Negative before that. */
	float FullMoveSpeed = -1.0f;

	/** Fires once MemoryDuration elapses without regaining contact. */
	void ForgetTarget();

	/**
	 * Drops from hunting to searching. Deferred by HuntPersistenceAfterLosingSight rather than
	 * run straight from the perception callback, so a brief loss of sight does not end a chase.
	 */
	void BeginSearching();

	FTimerHandle LostSightTimer;

	/** The actual state change, bypassing the debug lock. */
	void ApplyAwareness(EDinoAwareness NewAwareness);

	/** While true, only the debug path may change awareness. */
	bool bAwarenessLocked = false;

	/** Pushes the sight properties into the sense. LoseSightRadius collapses to SightRadius in a vision test. */
	void ApplySightConfig();

	/** Vision test: rebuilds target and awareness from what sight reports this instant. */
	void RefreshVisionTest();

	/**
	 * Why sight does or does not reach Target, worked out the way UAISense_Sight does it: range
	 * and cone from the pulled-back apex, then one Visibility trace from the eyes to the target's
	 * actor location. A readout for DrawVisionTest; the verdict itself comes from perception.
	 */
	FString ExplainSight(const AActor* Target) const;

	bool bVisionTest = false;

	/** The run is over (StandDown): it does nothing more this map. */
	bool bStoodDown = false;

	/**
	 * With prey in a nest it keeps to the area around it (the idle wander's territory): it still
	 * hunts anyone it sees, beyond it too, and wanders home when it loses them. Coming close enough
	 * to see into the nest and finding it empty, it gives the nest up (DinoNestRules).
	 */
	TWeakObjectPtr<class ADinoRaptorNest> GuardedNest;

	void StartGuarding(class ADinoRaptorNest* Nest);
	void StopGuarding(const TCHAR* Why);

	/** Each combat tick while guarding: has it seen its nest is empty? */
	void CheckGuardedNest();

	void OnSearchQueryFinished(TSharedPtr<FEnvQueryResult> Result);

	/** Random reachable point near the last known location, when EQS is unavailable. */
	bool PickFallbackSearchPoint(FVector& OutPoint) const;

	/** Stops the current move so the Search Step task completes and the next leg begins. */
	void AbandonSearchLeg();

	FTimerHandle SearchLegTimer;

	/** Legs taken since this search began. Drives the widening; reset on entering Searching. */
	int32 LegsThisSearch = 0;

	/** Current effective radius, exposed for the debug readout. */
	float CurrentSearchRadius() const;


	/**
	 * Which selector produced the point actually being walked to.
	 *
	 * Both run every leg - the fallback synchronously, EQS asynchronously afterwards - so a
	 * query that returns too late loses to the fallback without any error. Counting them is
	 * the only way to tell which one is really steering the search.
	 */
	FString NextPointSource = TEXT("none");
	FString ActivePointSource = TEXT("none");
	int32 LegsFromQuery = 0;
	int32 LegsFromFallback = 0;

	/** One committed leg, recorded when the move is actually issued. */
	struct FSearchLegRecord
	{
		int32 Leg = 0;
		FString Source;
		FString QueryOutcome;
		float DistanceFromCentre = 0.0f;
		float LegLength = 0.0f;
		float SearchRadius = 0.0f;
	};

	static constexpr int32 MaxLegHistory = 12;
	TArray<FSearchLegRecord> LegHistory;

	void RecordLeg(const FVector& Destination);

	int32 SearchLegCount = 0;
	int32 ConsecutiveFastLegs = 0;
	int32 SearchTickCount = 0;
	double LastLegStartTime = 0.0;
	FString LastQueryOutcome = TEXT("none yet");

	/**
	 * Living players only, and not ones another creature is already holding.
	 *
	 * The held-by-another rule is what makes a pack spread out: a second raptor goes for the
	 * players trying to rescue its packmate's victim instead of stacking on the same one.
	 */
	bool IsValidTarget(const AActor* Actor) const;

	UPROPERTY(Transient)
	TObjectPtr<UAISenseConfig_Sight> SightConfig;

	UPROPERTY(Transient)
	TObjectPtr<UAISenseConfig_Hearing> HearingConfig;

	FTimerHandle MemoryTimer;
};
