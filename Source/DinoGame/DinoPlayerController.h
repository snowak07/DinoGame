#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "DinoPlayerState.h"
#include "DinoPlayerController.generated.h"

UCLASS()
class DINOGAME_API ADinoPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	/** Called on the owning client once the pawn exists and is possessed. */
	UFUNCTION(BlueprintImplementableEvent, Category = "Dino|Multiplayer")
	void OnLocalPawnReady(APawn* NewPawn);

	/**
	 * Blueprint widget used for the host/join menu. Must derive from UDinoJoinMenu. Set this on
	 * BP_FirstPersonPlayerController - left empty, the menu simply reports that it is unset
	 * rather than silently doing nothing.
	 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Dino|UI")
	TSubclassOf<class UDinoJoinMenu> JoinMenuClass;

	/**
	 * The menu key (Tab, bound in Blueprint). Opens the in-session menu during a match - lobby,
	 * round, round over - and the host/join menu anywhere else. Does nothing on the main menu,
	 * where the host/join menu is always up.
	 */
	UFUNCTION(BlueprintCallable, Category = "Dino|UI")
	void ToggleJoinMenu();

	/** Sent by ADinoMenuGameMode: this player is on the main menu. */
	UFUNCTION(Client, Reliable)
	void ClientShowMainMenu();

	// --- Rounds ------------------------------------------------------------------------------
	// Host requests. Server RPCs so the session menu can call them the same way on every machine,
	// and each one re-checks on the server that the caller really is the host - a client whose
	// UI was tampered with, or simply out of date, must not be able to restart the round.

	UFUNCTION(Server, Reliable)
	void ServerStartRound();

	/**
	 * Whether this player, while spectating, hears the living: true while their camera follows a
	 * teammate or in the free camera, false in the overhead camera. Server copy, read by
	 * ADinoGameMode::RefreshVoiceRules. Set from the spectator camera, which only exists on the
	 * player's own machine.
	 */
	bool HearsLivingWhileSpectating() const { return bSpectatorHearsLiving; }

	/** Local copy: what this player's spectator camera last told the server. True until it has. */
	bool LocalHearsLivingWhileSpectating() const { return SentSpectatorHearsLiving.Get(true); }

	/** Local. Called by ADinoSpectatorPawn every frame; only sends when the answer changes. */
	void SetSpectatorHearsLiving(bool bHearsLiving);

	UFUNCTION(Server, Reliable)
	void ServerSetSpectatorHearsLiving(bool bHearsLiving);

	UFUNCTION(Server, Reliable)
	void ServerRestartRound();

	UFUNCTION(Server, Reliable)
	void ServerReturnToLobby();

	// --- Console scaffolding ---------------------------------------------------------------
	// TODO(join-ui): delete this whole block, its implementations, and UDinoSessionSubsystem's
	// Console* functions once a real join UI exists. Temporary until the join model is decided.
	// These forward straight to UDinoSessionSubsystem, which holds the actual logic.
	//
	// They live on the PlayerController rather than the subsystem because ULocalPlayer routes
	// console exec commands to the PlayerController first; GameInstance subsystems are not
	// reached by the in-game console in a packaged build. The console is compiled out of
	// Shipping, so these require a Development build.

	// Note on defaults: the console's argument parser rejects an omitted parameter unless the
	// function carries non-empty CPP_Default_<name> metadata. Numeric defaults survive that
	// ("4"), but an empty-string default for a map name does not — it is indistinguishable from
	// having no default. Hence the parameterless DinoHost rather than one function with both
	// arguments optional.

	/** Hosts the current map with 4 slots. The usual case. */
	UFUNCTION(Exec)
	void DinoHost();

	/** Hosts an explicit map, e.g. "DinoHostMap Lvl_FirstPerson 4". */
	UFUNCTION(Exec)
	void DinoHostMap(const FString& MapName, int32 MaxPlayers = 4);

	UFUNCTION(Exec)
	void DinoFind();

	/** Index comes from the list DinoFind prints to the log. */
	UFUNCTION(Exec)
	void DinoJoin(int32 SessionIndex = 0);

	UFUNCTION(Exec)
	void DinoLeave();

	/** Opens the host/join menu. Same thing ToggleJoinMenu does, reachable from the console. */
	UFUNCTION(Exec)
	void DinoMenu();

	/** Prints the join code for the session this player is hosting. */
	UFUNCTION(Exec)
	void DinoCode();

	/** Joins by code, e.g. "DinoJoinCode K7M2PQ". Case and separators are ignored. */
	UFUNCTION(Exec)
	void DinoJoinCode(const FString& JoinCode);

	/** Prints backend, net mode, and — the point of it — which net driver actually got used. */
	UFUNCTION(Exec)
	void DinoNetStatus();

	/**
	 * Prints voice state: your mic (device, peak level over the last few seconds against the
	 * level speech must reach to be sent, capture state), and for every other player whether
	 * they are talking, muted by you, and heard from their body or unpositioned.
	 */
	UFUNCTION(Exec)
	void DinoVoiceStatus();

	/** Re-reads the mic list and reopens the right mic now. Same as Reconnect mic in the Tab menu. */
	UFUNCTION(Exec)
	void DinoMicRefresh();

	/**
	 * Checks this machine's voice, spectating and round state against the game's rules and
	 * prints any failures (every result goes to the log). Also runs by itself after every phase
	 * change, status change and join. See DinoSelfCheck.
	 */
	UFUNCTION(Exec)
	void DinoSelfCheck();

	/**
	 * Makes a voice-like noise where you stand, as if you spoke at Loudness (0 whisper - 1 shout),
	 * for testing creature hearing without a mic - Play In Editor has no voice. Goes through the
	 * same report to the host that real speech does.
	 */
	UFUNCTION(Exec)
	void DinoNoise(float Loudness = 0.5f);

	/**
	 * Unreliable, up to 4 times a second while this player is sending voice: how loud, 0-255
	 * (DinoNoiseRules::VoiceLoudness x 255). The host turns it into a noise creatures can hear.
	 */
	UFUNCTION(Server, Unreliable)
	void ServerReportSpeech(uint8 Loudness);

	/** Lists every AI creature with its awareness, target, and last known location. */
	UFUNCTION(Exec)
	void DinoAIStatus();

	/** Validates every piece a working creature needs, reporting each pass or fail. */
	UFUNCTION(Exec)
	void DinoAICheck();

	/** Prints the last dozen search legs, so a fast-scrolling readout can be read after the fact. */
	UFUNCTION(Exec)
	void DinoAIHistory();

	/** Toggles the state-coloured debug capsules over every creature. */
	UFUNCTION(Exec)
	void DinoAIDebug();

	/**
	 * Forces every creature into a state and locks it there, so one state can be tested
	 * without perception overwriting it. Partial names work: "hunt", "search", "sus".
	 * Pass "auto" or "release" to hand control back to perception.
	 */
	UFUNCTION(Exec)
	void DinoSetState(const FString& DesiredState);

	/**
	 * Hits the nearest living creature for Damage, e.g. "DinoHitDino 25".
	 *
	 * A test tool, kept now that the flare gun exists: it hits without aiming, which makes it the
	 * quick way to probe a creature's stagger threshold or health. Goes through
	 * UGameplayStatics::ApplyDamage, the same path a flare takes, so it behaves exactly like one.
	 */
	UFUNCTION(Exec)
	void DinoHitDino(float Damage = 25.0f);

	/**
	 * Host: the nearest creature makes one of its sounds, on every machine, e.g.
	 * "DinoCreatureSound alert". Partial names work. For hearing a new sound in game without
	 * provoking the creature; an unknown name lists its slots and which are filled.
	 */
	UFUNCTION(Exec)
	void DinoCreatureSound(const FString& Sound);

	/**
	 * Host: jumps the run clock to Minutes into the run, e.g. "DinoTime 4.9" for just before
	 * sunset with the default 5-minute day. For seeing the light change, and nightfall, without
	 * waiting.
	 */
	UFUNCTION(Exec)
	void DinoTime(float Minutes);

	/**
	 * Host: the run's objective, for testing. "status" says where it is; "power" starts the
	 * generator as if you held E on it; "part" puts the boat part in your hands (once the generator
	 * runs); "win" delivers it to camp.
	 */
	UFUNCTION(Exec)
	void DinoObjective(const FString& Action);

	/**
	 * Host: puts you down, as a raptor's bite would - through the same damage path - so going
	 * down, bleeding out and the screens can be tested solo.
	 */
	UFUNCTION(Exec)
	void DinoDown();

	/** Host: stands you back up from down, through the same revive path a teammate's revive uses. */
	UFUNCTION(Exec)
	void DinoRevive();

	/**
	 * Vision test on every creature: "DinoVisionTest on", "DinoVisionTest off", or no argument to
	 * toggle. Creatures freeze where they stand and show, moment to moment, whether they can see
	 * you - see ADinoAIControllerBase::SetVisionTest.
	 */
	UFUNCTION(Exec)
	void DinoVisionTest(const FString& Mode = TEXT("toggle"));

	/** Re-shows the build version on screen. Not scaffolding — playtesters need this. */
	UFUNCTION(Exec)
	void DinoBuildVersion();

	/** Host: starts the round from the lobby. Same as the Start Round button. */
	UFUNCTION(Exec)
	void DinoStartRound();

	/** Host: reloads the map straight into a new round. */
	UFUNCTION(Exec)
	void DinoRestartRound();

	/** Host: reloads the map into the lobby. */
	UFUNCTION(Exec)
	void DinoLobby();

	/**
	 * Local only. Turns the view to Centre and keeps it within the leeway either side - the
	 * pinned player's view, held on the raptor.
	 *
	 * Done with the camera manager's view limits, which the engine applies to every look input
	 * before it reaches the control rotation, so the clamp is exact and costs nothing per frame.
	 * The view is only snapped to Centre the first time; calling again while constrained just
	 * moves the window, so re-applying a pose does not yank the camera.
	 */
	void ConstrainView(const FRotator& Centre, float YawLeeway, float PitchLeeway);

	/** Puts back the view limits ConstrainView replaced. Safe to call when not constrained. */
	void ReleaseViewConstraint();


	/**
	 * After Delay seconds - when the ending's fade reaches black - puts up the end screen with
	 * Message in Colour ("The Dinosaurs have overwhelmed you", "The boat part is secured"). It stays
	 * until the round-over menu opens, or a new lobby or round begins. Local; called on every
	 * machine by ADinoGameState's ending multicasts.
	 */
	void ShowEndScreen(float Delay, const FString& Message, const FLinearColor& Colour);

	/** This player's objective line and use prompt, or null before the first round. For DinoSelfCheck. */
	const class UDinoObjectiveOverlay* GetObjectiveOverlay() const { return ObjectiveOverlay; }

	/** This player's nameplates widget, or null before the first round. For DinoSelfCheck. */
	const class UDinoNameplates* GetNameplates() const { return Nameplates; }

protected:
	virtual void BeginPlay() override;

	/**
	 * Runs on whichever machine the state changed on - the server for everyone, and also the
	 * owning client after ClientGotoState. Only the local half does anything here.
	 */
	virtual void BeginSpectatingState() override;

	/**
	 * Keeps a spectator spectating when their old body is destroyed. The engine's default
	 * (AController::PawnPendingDestroy) switches the controller to Inactive, which destroys the
	 * spectator camera - and on a joining player's machine the body's destruction could arrive
	 * while the controller still held it, freezing their view on the dead body.
	 */
	virtual void PawnPendingDestroy(APawn* InPawn) override;
	virtual void AcknowledgePossession(APawn* NewPawn) override;
	virtual void ClientVoiceHandshakeComplete() override;

private:
	class UDinoSessionSubsystem* GetSessionSubsystem() const;

	/** Created on first use and kept, so a reopened menu is not rebuilt from scratch. */
	UPROPERTY(Transient)
	TObjectPtr<class UDinoJoinMenu> JoinMenu;

	UPROPERTY(Transient)
	TObjectPtr<class UDinoSessionMenu> SessionMenu;

	UPROPERTY(Transient)
	TObjectPtr<class UDinoSpectatorOverlay> SpectatorOverlay;

	UPROPERTY(Transient)
	TObjectPtr<class UDinoDownedOverlay> DownedOverlay;

	/** Teammates' names over their heads. Added each round, like the downed overlay. */
	UPROPERTY(Transient)
	TObjectPtr<class UDinoNameplates> Nameplates;

	UPROPERTY(Transient)
	TObjectPtr<class UDinoEndScreen> EndScreen;

	FTimerHandle EndScreenTimer;

	/** Takes the end screen down, if it is up or still to come. Why is for the log. */
	void HideEndScreen(const TCHAR* Why);

	/** The objective line and the use prompt. Added each round, like the nameplates. */
	UPROPERTY(Transient)
	TObjectPtr<class UDinoObjectiveOverlay> ObjectiveOverlay;

	void ShowMainMenu();
	void OpenSessionMenu();
	void CloseSessionMenu();

	/**
	 * Keeps this player's screens in step with the match, a few times a second.
	 *
	 * Polled rather than driven by replication callbacks. On a client the game state can arrive
	 * after this controller begins play, and a match-state change can land before or after a
	 * travel finishes; a callback subscribed at the wrong moment simply never fires. Reading the
	 * state on a timer cannot miss a phase.
	 *
	 * Opens the session menu on entering the lobby or round over, closes it when a round starts,
	 * and shows the spectator overlay whenever spectating a round.
	 */
	void PollSessionUI();

	/**
	 * "<name> was eaten" when another player dies. Bound to each new game state as the session
	 * UI poll finds it; local controllers only. Your own death says "You died" from the
	 * character instead.
	 */
	UFUNCTION()
	void HandlePlayerStatusChanged(ADinoPlayerState* ChangedPlayer, EDinoPlayerStatus OldStatus, EDinoPlayerStatus NewStatus);

	/** Re-sends this player's Tab-menu mutes whenever someone joins - see UDinoVoiceSubsystem::ReapplyMutes. */
	UFUNCTION()
	void HandlePlayerListChanged();

	/** Server copy - see HearsLivingWhileSpectating. */
	bool bSpectatorHearsLiving = true;

	/**
	 * Local, 4 times a second: if this player is sending voice, reports how loud to the host.
	 * Measured here because only this machine knows - the host does not hear players it has
	 * muted, and could not judge loudness against this player's own mic threshold.
	 */
	void SampleOwnSpeech();
	FTimerHandle SpeechTimer;

	/** So the log says when reporting starts and stops, rather than four lines a second. */
	bool bWasReportingSpeech = false;

	/** Client side of the noise debug's throttle - see DinoNoiseRules::ShouldDrawNoise. */
	void DrawOwnVoiceRings(float Loudness);
	double LastOwnRingTime = -1.0e9;
	float LastOwnRingRange = 0.0f;

	/** Server: the last accepted speech report, so a misbehaving client cannot flood noises. */
	double LastSpeechReportTime = -1.0e9;

	/**
	 * Runs the self-check a few seconds after something changed: long enough for replication
	 * to settle and for a death beat to end, so it judges the state the game meant to reach.
	 * Each new trigger restarts the wait, so a burst of changes is checked once.
	 */
	void ScheduleSelfCheck(const FString& Trigger);
	void RunScheduledSelfCheck();

	FTimerHandle SelfCheckTimer;
	FString PendingSelfCheckTrigger;

	/** Local copy of the last value sent. */
	TOptional<bool> SentSpectatorHearsLiving;

	FTimerHandle SessionUITimer;
	FName LastSeenMatchState;
	bool bOnMainMenu = false;

	/**
	 * The game state the last poll read. A different one means a new map, so the poll starts
	 * afresh rather than comparing against the old map's match state. A restart mid-round goes
	 * straight from one round to the next - InProgress to InProgress - and would otherwise never
	 * register as a change at all.
	 */
	TWeakObjectPtr<const class AGameStateBase> LastSeenGameState;

	/**
	 * The camera manager's own limits, from before ConstrainView. Saved rather than reset to the
	 * engine's defaults, because BP_FirstPersonCameraManager sets its own pitch range.
	 *
	 * Released by the pin ending, and also on spectating and on possessing a new character: a
	 * player who dies pinned keeps the constrained view through the death beat - it stays on what
	 * killed them - and the camera manager belongs to this controller, which outlives the body.
	 */
	bool bViewConstrained = false;
	float SavedViewPitchMin = 0.0f;
	float SavedViewPitchMax = 0.0f;
	float SavedViewYawMin = 0.0f;
	float SavedViewYawMax = 0.0f;

	/**
	 * Starts transmitting for the local player. Open mic: the engine gates transmission on input
	 * level (voice.SilenceDetectionThreshold), so there is no key to hold — this just opens the
	 * channel once and leaves it open. Safe to call more than once.
	 */
	void EnableOpenMic();

	/**
	 * Puts the build version on screen and leaves it there, so a tester can read or
	 * screenshot it at any point without being told how.
	 *
	 * Called from BeginPlay rather than once at startup because the engine clears on-screen
	 * messages on level load — and hosting or joining both travel, which is exactly when
	 * knowing the build matters most.
	 */
	void ShowBuildVersionOnScreen();
};
