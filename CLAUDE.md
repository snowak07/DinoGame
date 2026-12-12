# DinoGame

Multiplayer dinosaur survival horror. **Unreal Engine 5.8.4.** Started from the UE first-person
template and converted to C++; multiplayer went in before any gameplay, deliberately, to avoid
retrofitting replication later.

Team process (version control, art, playtests, distribution) lives in `docs/PIPELINE.md`. Live
tasks and bugs live in Notion. This file is about working in the codebase.

---

## What tooling can and cannot edit

- **C++ under `Source/DinoGame/` is directly editable.**
- **`.uasset` and `.umap` are binary.** Blueprints, widgets, levels, and attenuation assets can
  only be changed by a human in the editor. Anything Blueprint-side has to be handed over as
  click-through steps.

This shapes the architecture: logic belongs in C++, with the Blueprint reduced to layout and
asset references. `UDinoJoinMenu` is the pattern — all behaviour in C++, `BindWidget` members
naming what the Blueprint must contain, so a renamed widget fails to compile rather than
silently doing nothing.

---

## Build and package

```
.\package.bat            build + cook + package
.\package.bat publish    ...and upload to itch
.\package.bat deploy     ...and copy to the test PC over the LAN (deploy.bat)
```

From PowerShell (the default terminal here) the `.\` is required: PowerShell does not run a
script from the current folder by bare name, and says `not recognized` instead.

Single target, for a compile check:

```
"H:\Unreal\UE_5.8\Engine\Build\BatchFiles\Build.bat" DinoGame Win64 Development -Project="H:\Unreal\Projects\DinoGame\DinoGame.uproject" -WaitMutex
```

`package.bat` hardcodes engine and project paths, so it only works on the original machine.
Parameterise it before a second programmer joins.

### Rules that are not obvious, and have each cost hours

**The editor target must be rebuilt before cooking.** Cooking runs through
`UnrealEditor-DinoGame.dll`. A stale editor module cooks Blueprints against an out-of-date C++
layout; the build *succeeds*, and the package then crashes on launch with
`ObjectSerializationError: ... Bad export index` before a window ever appears. `package.bat`
builds `DinoGameEditor` first for exactly this reason. Any change to a C++ class a Blueprint
inherits from — a new `UPROPERTY`, a new component — requires it.

**Live Coding only blocks the *editor* target.** The game target compiles fine with the editor
open. What actually blocks a game-target build is a running packaged `DinoGame.exe` holding
`Binaries/Win64/DinoGame.exe` open. Check for `DinoGame` processes, not the editor.

**And it blocks the editor target only when something needs compiling** (UBT's
`CheckForLiveCodingSessionActive` runs only for outdated actions). So `package.bat` and
`run_tests.py` run with the editor open once the editor has been restarted on the current C++;
after a C++ change they stop with "close the editor". Unsaved editor changes are not packaged.
This holds only because the version stamp stays out of the editor target (below).

**A map reached only by travel is not packaged unless it is listed.** The cooker includes the
default map and what it references; a map you `ServerTravel` to by path is referenced by
nothing. List every playable map under `MapsToCook` in `Config/DefaultGame.ini`. Missing, the
package builds cleanly and then hosting logs `TickWorldTravel failed ... Failed to load` and
drops back to the default map — which looks like a broken menu, not a missing map.

**Config is baked into the `.pak`.** A packaged build contains no loose `.ini` files, so any
`Config/*.ini` change needs a full repackage. Copying just the exe ships new code with old
config, and fails silently.

| Change | Needs |
|---|---|
| C++ logic only, no layout change | Game target build; copy `DinoGame.exe` |
| New/changed `UPROPERTY`, component, class layout | Full package |
| Any `Config/*.ini` change | Full package |
| Blueprint or asset edits | Full package |

Builds are stamped with the git short SHA (`-dirty` when the tree is uncommitted) via
`Build/DinoBuildVersion.txt`, compiled in as `DINO_BUILD_VERSION` — game targets only. The define
is module-wide, so stamping the editor target made every commit recompile the editor DLL, which
cannot happen with the editor open; the editor shows `unknown`. The version shows on screen in
game and in `DinoNetStatus`. When two players disagree about behaviour, different builds is the
first thing to rule out.

---

## PIE and packaged builds must behave the same

Development happens in Play In Editor (PIE); playtests run the packaged build from itch, over
Steam, on separate machines. Several playtest bugs only existed in the packaged build. Known
differences:

| | PIE | Packaged |
|---|---|---|
| Round restart | Full reconnect (seamless travel is off in PIE) | Seamless travel |
| Steam, lobbies, join codes | Not used | Used |
| Voice chat | Effectively untested | Live, between real machines |
| Network timing | One process; replication arrives almost instantly and in order | Real latency; things arrive late and out of order |
| Start | `Lvl_FirstPerson` lobby | Main menu, then host or join |
| Config | Read live | Baked in at package time |

**Rule:** any change touching travel, sessions, voice, spawning or possession, death, spectating,
or what replicates when must state how it behaves in *both*. Prefer code that does not depend on
which one it is, for example waiting for data to arrive instead of assuming it already has.
Where something can only be proven packaged, say so plainly and test it on two machines before
the next playtest, rather than calling it done because PIE worked. **Add it to
`docs/TEST_QUEUE.md` in the same change**, with what to do and what to look for. Turning on
`net.AllowPIESeamlessTravel 1` brings PIE restarts closer to packaged ones.

---

## Multiplayer

Player-hosted **listen server** over **Steam Sockets / Steam Datagram Relay**. Peers are
addressed by SteamID rather than IP, so Steam handles NAT traversal and the host needs no port
forwarding. `UDinoSessionSubsystem` wraps `IOnlineSession` rather than Steam APIs, so the backend
can be swapped by changing `DefaultPlatformService`.

**Steam must be running and signed in** on every machine *before the game starts*, with a
different account per machine. Without it the engine silently falls back to the Null subsystem
(local network only), and Steam cannot be picked up later without a restart. In a packaged build
`UDinoSessionSubsystem::IsOnlineBackendMissing` catches this: the main menu says so and Host and
Join stay disabled, as do the `DinoHost` / `DinoJoinCode` / `DinoFind` commands. The editor is
exempt, because PIE never loads Steam. `DinoNetStatus` shows `backend`, `LAN fallback`, and a
red `PROBLEM` line in this state. The log line to look for is
`SteamAPI failed to initialize: Cannot create IPC pipe to Steam client process`.

`SteamDevAppId=480` is Valve's shared Spacewar test ID, so a plain session search returns other
developers' lobbies. That is why joining is by **join code** rather than a server browser.

### Traps here

- **Seamless travel cannot promote a Standalone game to a listen server.** It reuses the existing
  network context and silently drops `?listen`, leaving the game standalone with no net driver.
  `ADinoGameMode` sets `bUseSeamlessTravel = true` for in-session map changes, so the *first*
  host transition clears that flag to force a hard travel. See `HandleCreateComplete`.
- **Steam lobby search is region-limited.** `AddRequestLobbyListDistanceFilter` is hardcoded in
  the engine with no config hook, so a distant tester may not find a lobby even with a correct
  code.

---

## Rounds

**Main menu → lobby → round → spectate → round over → restart.** The game boots into
`Lvl_MainMenu` (`GameDefaultMap`); the editor still opens `Lvl_FirstPerson`, so Play in the
editor goes straight to the lobby.

`ADinoGameMode` is an **`AGameMode`**, for its replicated match state machine: `WaitingToStart`
is the lobby (held there by `bDelayedStart` until the host starts), `InProgress` a round,
`WaitingPostMatch` round over. Restarting reloads the map with `ServerTravel` rather than
resetting actors by hand.

### Traps here

- **`AGameMode` needs an `AGameState`.** Pairing it with an `AGameStateBase` logs an error and
  the match state never reaches clients. `ADinoGameState` derives from `AGameState` for this.
- **AI sight registers every pawn**, spectator cameras included
  (`UAISense_Sight::bAutoRegisterAllPawnsAsSources`), and a spectator pawn has a player behind
  it. Targeting must check for a living `ADinoCharacter`, not "a pawn with a player" — the
  looser rule had dinos hunting the host's spectator camera.
- **"Alive" means "has a living character this round"** (player status Alive or Downed), and a
  player starts as Lobby. Any looser meaning counts lobby players and late joiners as alive, and
  the round can never end.
- **PlayerCanRestart is the only spawn gate**, and the engine also asks it for late joiners and
  for a dead client clicking. It returns true only inside `HandleMatchHasStarted`.
- **Seamless travel is off in PIE** (`net.AllowPIESeamlessTravel`), so an editor restart is a
  full reconnect. Auto-starting the next round therefore waits for a head count carried in the
  travel URL, not just `NumTravellingPlayers`.
- **Restarts are relative travels, which inherit the previous URL's options** — that is what
  keeps `?listen`. Any option meant to be one-shot has to be written explicitly every time,
  even as `=0`, or the last restart's value carries over.
- **After a seamless restart `PostLogin` is skipped**; per-player setup belongs in
  `HandleStartingNewPlayer`, which both paths reach.
- **Seamless travel carries the world clock over** (`LoadedWorld->TimeSeconds` is copied from the
  old world). Never time "since this map started" by comparing `GetTimeSeconds()` to a constant:
  minutes into a session it is already past. Record a start time and compare to that.
- **Destroying a spectator's old body can destroy their spectator camera.** The engine's
  `AController::PawnPendingDestroy` sends the controller to Inactive, which removes the camera,
  and on a client the destruction can arrive while the controller still holds the body. That
  froze joining players' views on their corpse. Dead bodies now stay until the map reloads, and
  `ADinoPlayerController::PawnPendingDestroy` keeps a spectator spectating regardless.
- **A seamless restart keeps each PlayerController, including its input mode**, while removing
  its widgets. Anything that set UI-only input must be undone explicitly on round start, not
  only when its widget is found still on screen.
- **`ReadyToStartMatch` must not say yes before the world has begun play.** AGameMode asks it
  from `StartPlay`, and a yes there skips `NotifyBeginPlay` and starts the round first —
  characters are possessed before their world begins play, and the player cannot move or look.
  Solo restarts hit this every time, because everyone is already present when the map starts.

### Player status

Each `ADinoPlayerState` has a status (Lobby, Alive, Downed, Dead) and, when Dead, a cause. They
replicate together as one struct. It is the single answer to "where is this player in the round";
spectating, the round end, the Tab menu and, next, voice all read it.

- **Only the server changes it** (`SetStatus`), and every change is pushed at once with
  `ForceNetUpdate`. A PlayerState otherwise sends updates once a second.
- **Every death goes through `ADinoGameMode::KillPlayer(Controller, DamageType)`.** Lethal
  damage reaches it from the character; falling below Kill Z reaches it from
  `ADinoCharacter::FellOutOfWorld`, which replaces Unreal's default of silently deleting the
  character. A new way to die calls `KillPlayer`, not `SetStatus`.
- **The cause is the damage type class** (`UDinoDamageType_Bite`, `_Devour`, `_Fall`), carried
  through `ApplyDamage` as Unreal intends. Each attack component reports its own through
  `GetDamageType`.
- **Listen on `ADinoGameState::OnPlayerStatusChanged` and `OnPlayerListChanged`**, and rebuild
  from everyone's current status in the handler rather than applying the one change. A late
  joiner or a late binder never sees the changes before it. On a client a PlayerState can also
  arrive before the game state, and its relayed change is then skipped.
- **Server reactions vs local reactions.** Round end, spectating and voice muting are decided on
  the server. UI, camera and listening position are local. The event fires on every machine, so
  check which side you are on.
- **Anything that must happen in order stays a step inside `KillPlayer`**, not a separate
  listener. Unreal does not guarantee listener order.

### Downed and revive

The rules are `DinoHealthRules` (plain functions, unit tested); tuning is `dino.Downed.*`.
Damage that downs (`UDinoDamageType::bDownsInsteadOfKilling`, the raptor's Bite) takes health
to zero and the player goes **down**: a second meter, bleed-out, drains on its own and from
further damage, and at zero they die (`UDinoDamageType_BleedOut` if it ran out on its own).
Damage that does not down kills outright, down or not.

- **Health, downed and bleed-out replicate as one struct** (`FDinoVitalsState`), and every
  transition runs from `ADinoCharacter::ApplyVitalsChange` on every machine, comparing before and
  after. As separate properties, a client could see health hit zero a frame before "downed" and
  play a death that never happened.
- **`IsAlive()` means not dead**: standing *or* down. `IsStanding()` is "on their feet". Anything
  a downed player cannot do (move, crouch, shoot, revive others) checks `IsStanding`. Testing
  `IsAlive` where `IsStanding` was meant let a downed player run off once a pin on them ended.
- **Down is the pinned pose** (`ApplyPinnedPose`): on their back, movement off, the view held.
  It stays until `HandleRevived`, whatever happens to a pin, so a pin ending while down
  (`ApplyRestraintChange`) leaves them lying where they are.
- **Network smoothing is off while a body lies posed.** On every machine but the player's own,
  `UCharacterMovementComponent` smooths position by rewriting the mesh to its standing offset on
  each position update, and the host gets one from a client every frame. With it on, a pinned or
  downed client stood upright on the host while lying everywhere else. `ApplyPinnedPose` turns
  it off and `ClearPinnedPose` restores it. Anything else that poses the body mesh has the same
  problem. The self-check `Body lying down` measures the mesh itself on every machine; the
  pose-applied flag alone never noticed.
- **The body leads, the status follows.** `HandleDowned` calls `ADinoGameMode::DownPlayer`, as
  `HandleDeath` calls `KillPlayer`; `RevivePlayer` revives the body, then sets the status.
- **Nobody standing means nobody can revive**: `BleedOutEveryoneIfNoOneStanding` kills everyone
  still down at once, so the round ends instead of waiting out their bleed-out. It runs after
  every down and every death.
- **Reviving is checked by the server every tick** (`ReviveTick`, `DinoHealthRules::
  WhyCannotRevive`) and every stop is logged with its reason. The key only starts and stops it.
- **A raptor shot off its victim ignores that victim for a while** (`FlaredOffVictim`), or it
  came straight back to finish them before a revive could happen.
- The bare unit-test world has no game mode, and the engine refuses all damage to a pawn without
  one (`APawn::ShouldTakeDamage`). Character tests spawn `ADinoTestCharacter`, which opens only that gate.

The new screens (`UDinoSessionMenu`, `UDinoSpectatorOverlay`) are laid out in C++ with
`WidgetTree->ConstructWidget` — no Blueprint to keep in step. Spectator controls are input
actions created at runtime in `ADinoSpectatorPawn`, so no input assets either.

---

## Creature senses

Sight is a narrow cone (30° half-angle) and the *confirmation*, not the first warning. Creatures
mostly find players through what they hear and feel. Every one of those routes ends in
**`ADinoAIControllerBase::Investigate`**: Searching at a spot, with the player as its target.

| | Where | Notes |
|---|---|---|
| Voice | `ADinoPlayerController::SampleOwnSpeech` → `ServerReportSpeech` → `UDinoNoiseSubsystem::ReportVoice` | Measured on the speaker's own machine; the host can't, as it doesn't hear players it muted |
| Close range | `CheckCloseSense` in the combat tick | 3 m from the body's edge, any direction, blocked by walls; halved crouched |
| Footsteps, landings | `ADinoCharacter::ReportFootsteps` / `Landed` → `UDinoNoiseSubsystem::ReportNoise` | Judged on the host from real movement; crouch-walking is silent |
| Flare hit | `ADinoFlareProjectile::HandleOverlap` | Forced: waits out the stagger, overrides a hunt |

- **Never use `IOnlineVoice::IsLocalPlayerTalking`: as of 5.8.4 it always says no.**
  `FVoiceEngineImpl` tests the bit `LocalUserNum << 1`, which for player 0 is no bit at all. Use
  `UDinoVoiceSubsystem::IsLocallyTalking`, fed by the voice system's talking-state event (the one
  behind the `Trigger Local 0 TALKING` log line). Relying on it was why real voices never alerted
  a creature while `DinoNoise` did. The test `Voice.Talking.EngineQuirkStillPresent` fails if Epic fixes it.
- **Crouching shortens sight through `ADinoCharacter::CanBeSeenFrom`** (`IAISightTargetInterface`).
  Implementing that hook replaces the engine's line-of-sight test for players entirely: returning
  "undefined" is not handed back to the default. So the hook repeats the engine's own trace (the
  AI system's sight channel, read from its config; visible if clear or blocked only by the
  player's own parts). Change one and check the other.
- **The crouched camera is the first-person arms eased down** (`UpdateCrouchView`). On a crouch
  the engine keeps the arms, and the camera on them, at standing height. The drop is measured
  at each crouch rather than fixed, and the pinned pose owns the arms while it is applied.
- **Noise is not the engine's hearing sense.** `UAISense_Hearing` ignores walls, so
  `UDinoNoiseSubsystem` traces to each creature and shortens the range itself (`DinoNoiseRules`).
- **The rules are plain functions** (`DinoTargetRules`, `DinoNoiseRules`), shared by the AI,
  `DinoSelfCheck` and the unit tests, like `DinoVoiceRules`.
- **Perception only reports changes.** A player already in view when a creature starts
  searching sends no new "seen" event, so `AcquireVisibleWhileNotHunting` re-checks every combat
  tick, and `ReconsiderTarget` re-picks the closest while hunting. Anything that changes what a
  creature should be looking at can't rely on a perception event arriving.
- **Every search leg walks to the closest point it can reach** (`ResolveReachablePoint`, a
  partial path allowed to end off the navmesh). A spot a creature cannot stand on (a player in a
  gap between bushes narrower than a raptor) used to fail every move instantly, and the search
  retried it 13,000 times in 20 s. Behind that, a safety net: 3 instant legs and it looks around
  itself instead, 10 and it ends the search.
- **The chase does the same** (`MakeChaseRequest`: partial path, end allowed off the navmesh,
  whatever the StateTree node says). The engine's defaults require the end to be on the navmesh,
  so a player in such a spot got no path at all and a hunting raptor stood still ten metres away.
  The log says `chase of X: target out of reach ... (stops N m short, at ...). It is at ...` on each
  change, and `already at the closest reachable point` once it is there.
- **Investigate needs a valid target.** The search machinery is built around one: who it's looking
  for, and when it gives up. A noise with no player behind it is ignored.
- **A hunt is never redirected from `HandlePerceptionUpdated`.** That used to take whoever was
  noticed last, however far away, and mid-attack it swapped the target out from under a raptor
  still pinning someone. Switching belongs to `ReconsiderTarget` alone.
- **`Suspicious` has no StateTree state** (`ST_TRex` has Idle, Hunting, Searching, Attacking), so
  nothing should set it. Noises go to Searching.

### Bushes

`ADinoBush` (`World/`) is the parent of `BP_Bush`; the Blueprint supplies only the leaves (static
mesh components). The leaves use the `Foliage` collision preset (`Config/DefaultEngine.ini`):
Visibility blocked, Pawn, Camera and Projectile ignored. They must not affect navigation.

- **One channel hides you from everything.** Sight, the close sense and the noise system all
  trace Visibility, so a bush blocks sight and the close sense and halves noise, as a wall does.
- **Creatures go around, but chase through.** The ground under a bush is `UDinoNavArea_Foliage`
  (cost 5), marked by a runtime `UDinoBushNavShape`, which is a dynamic-obstacle shape and so an
  area rather than a hole. Wandering and searching pay that cost. The chase uses
  `UDinoNavFilter_Chase`, where bushes cost 1, whatever the StateTree node's filter.
  - The shape is added in `BeginPlay`, not as a default component: a native root would replace
    `BP_Bush`'s own and move every placed bush.
  - Because it is added at runtime, the editor's navmesh view (P) never shows the area.
- **How a hidden player is found** (`DinoTargetRules::FindsHiddenPlayer`, always, never a chance):
  - bumping into them (`CheckHiddenPlayers`);
  - walking into their bush;
  - checking it as a search step. `ChooseBushToCheck` sends the leg to the bush's edge, and the
    next `FDinoSearchStepTask` runs the check instead of a leg (`BeginBushCheckIfArrived`).
- **"In a bush" means the body's centre is inside the leaves' collision** (`ADinoBush::Contains`).
  Grazing a bush is not being in it.
- **Found means revealed, not hunted.** `RevealedIn` makes `ADinoCharacter::CanBeSeenFrom`
  ignore that bush for that creature only, and the creature turns to look. Sight then starts the
  hunt, so the hunt keeps its normal lost-sight handling: a hunt started without sight would never
  receive a lost-sight event to end it. Leaving the bush ends the reveal.
- **Every creature-to-player line check goes through `IgnoreBushFoundIn`**: sight, the attacks'
  `HasClearLineTo`, the vision-test readout. The attack check once traced on its own, and a
  raptor that had found a player stood beside them and never pounced. A new trace of that kind
  uses it too.
- **A bush check counts only when it finishes, and a noise from that bush does not interrupt it**
  (`DinoTargetRules::NoiseKeepsBushCheck`, `CountsAsChecked`). A player talking in their bush once
  cancelled the check that would have found them, and the bush stayed "checked", so later voices
  from it were walked past. A noise from a bush checked empty earlier reopens it (`NoiseReopensBush`).
- **The self-check `Navmesh under bushes` measures the navmesh**, not the leaves' settings: navmesh
  all around a bush and none under its middle means the bush cut a hole, and creatures cannot walk
  in. Searches stopping ~1.8 m from a player in a bush (bush radius plus raptor radius) is the sign.
  It found exactly that: the navmesh saved with the map (last saved Oct 7) was built while the
  leaves still cut it, and the foliage area only re-marks saved tiles (a modifier rebuild reuses the
  saved layers), so it cannot fill a hole. **The fix is the data, not code: Build > Build Paths in
  the editor, then Save All** (the navmesh is one external actor, not World Partitioned). Do it
  after moving or adding bushes or other geometry; the self-check says so when it is needed.
  A bush whose middle is within a creature's radius of something solid (a tree trunk: 60 cm for a
  raptor, 140 for the T-Rex) has no navmesh there however it is set up. The check names what is in
  the way and passes those; only an unexplained gap fails.
- **The engine cannot be trusted with a trace that starts inside the same bush.** Being in the
  same bush is decided explicitly instead.

### Raptor pounce

The pounce aims: along the raptor's facing at the end of the windup, as far as its target (the
target's distance projected onto that facing, the body landing short by the jaws' reach), onto
whatever ground is there, up to `dino.Pounce.MaxClimb` above or `MaxDrop` below. The rules are
`DinoPounceRules` (unit tested); the sweeps and the flight are `DinoPounce` (`AI/`).

- **The facing is still the dodge.** The target sets only the distance, never the direction, so
  sidestepping during the windup still works and the turn rate is still the difficulty dial.
- **Checked before it is made** (`DinoPounce::Plan`): a capsule sweep down for ground with room to
  land, then the capsule swept along the arc in ~0.5 m pieces, at `LungeArcHeight` and then higher in
  `ArcStep`s; the lowest clear arc wins. Players and creatures are ignored (they will have moved) and
  bushes do not count (their profile ignores pawns). Contact with the ground near either end is
  take-off or landing, not an obstacle. Before the windup (`CanPounceAt`, a refusal remembered for
  half a second) and again when it ends: a plan that fails then is a **balk**, the windup with no jump.
- **Landing needs ground, not navmesh.** Getting back onto the navmesh afterwards is recovery's job
  (below). The plan logs the landing's slope, and says when it is too steep to stand on.
- **The flight is our own root motion source**, `FDinoRootMotionSource_Arc`, not the engine's.
  `FRootMotionSource_JumpForce` always lands at the height it left, and `MoveToForce` only bends its
  path with a curve *asset*: root motion sources replicate to every machine and are simulated there
  (`ACharacter::RepRootMotion`), and a curve built at runtime would not reach clients. Ours is three
  plain values. It moves by the change along the path each frame, as the engine's jump does, so
  something in the way blocks it instead of it dragging itself back onto the path.
- **Momentum:** still in the air when the arc ends, it keeps the arc's last velocity and carries on
  falling, still able to bite, until it lands (logged with the distance carried). On the ground it
  stops dead as before. Only the pounce keeps momentum; the pin settle and other moves still stop.
- `LungeDuration` is now the time for a *full-length* pounce, i.e. the speed; other arcs take their
  length at that speed (0.2-1.5 s).
- Each decision is logged with its cost, e.g. `pounces at X: 4.8 m ahead, up 1.3 m, ... (34 sweeps,
  0.11 ms)`, `holds back from pouncing at X: ...` (once per change of reason), `balks at pouncing`.
  The AI debug draw shows the last plan's arcs, green where clear, red from where blocked.

### Creature speeds

A creature's **Max Walk Speed** (Character Movement, in its Blueprint) is its full hunting speed, and
every other speed is a share of it (`DinoMoveRules::SpeedFactor`, unit tested). The player moves at
600 cm/s, 420 carrying the part, 300 crouched, with no sprint.

| | Where | Value | What it does |
|---|---|---|---|
| Hunting, attacking, dragging | Creature Blueprint, `Max Walk Speed` | Engine default 600; 690 intended for the raptor, 550 for the T-Rex | At the player's own speed nobody gains: no escape, and no catch after a missed pounce |
| Searching, noises, flares | Controller, `SearchSpeedMultiplier` | 0.6 | Slower than a running player, faster than a crouched one: time to slip away |
| Unaware | Controller's Idle component, `WalkSpeedMultiplier` | 0.35 | A stroll |
| Tracking after losing sight | Controller, `HuntPersistenceAfterLosingSight` | 1.5 s | Follows the player's *real* position this long, ~9 m past the corner they went behind |
| Giving up the search | Controller, `MemoryDuration` | 20 s | Length of the search |
| Steepest slope it walks | Creature Blueprint, `Walkable Floor Angle` | Engine default 44.77 | Must be at least the navmesh's, ideally ~3 degrees more |
| Steepest slope it is sent up | Its `RecastNavMesh-...` actor in each level, `Agent Max Slope`, then Build Paths | 44 (`DefaultEngine.ini`, for new navmeshes) | Per species and per level |
| Getting unstuck | Controller's NavRecovery component, `SearchRadius` | 1500 cm | How far it looks for navmesh to get back to |

- **Only `ADinoAIControllerBase::RefreshMoveSpeed` sets a creature's Max Walk Speed**, from its
  awareness, starting from the value read on possession. The idle wander used to save and restore it
  itself; two owners doing that would compound the slowdowns. The self-check `Creature speed` fails
  when the speed is not what the awareness calls for. Host only, as all AI; clients see the movement.
- **Cornering is Ground Friction and Max Acceleration, not the turn rate.** Path following turns the
  velocity through `ApplyRequestedMove`, which uses those two; `TurnRateDegreesPerSecond` only turns
  the body (and aims the pounce). Wider cornering also carries a creature off the edge of its navmesh.
- The tracking was 3 s because players could out-turn creatures; the real cause was a sight cone
  frozen in its spawn direction (the controller's tick was off). The property's comment has the story.
- **The two slopes must agree** (`DinoMoveRules::CanWalkItsNavmesh`): with only the navmesh's raised,
  a creature gets paths it cannot walk and stands against the hill. The self-check `Creature slopes`
  and `DinoAICheck` fail on it.
- Logged: every value above once per creature as a round begins (`BP_Raptor_C_0 tuning: ...`), and
  `moves at 414 cm/s while Searching (60% of its full 690)` on each change.

### Getting back onto the navmesh

Off its navmesh, pathfinding cannot start: every chase, search leg and wander fails before it
moves. A raptor that pounced onto a slope too steep for the navmesh stood there hunting (`NO PATH,
not even partial`), and only another pounce ever moved it. `UDinoNavRecoveryComponent` ("NavRecovery"
on every controller) gets it back; the rules are `DinoNavRecoveryRules` (unit tested).

- **"Off" is the test pathfinding starts with**: the feet projected onto the creature's own navmesh
  within its default query extent. Checked every combat tick; it acts after `GraceSeconds` on the
  ground, never in the air or during an attack (the attack moves it; it is checked when that ends).
- **Ways back, cheapest first, not nearest.** Navmesh points around it (the nearest, plus 12
  directions at several distances out to `SearchRadius`, looking further up and down the further out it
  looks). Each is a **walk** if the ground along the straight line allows and ends at the point
  (`SampleGround`: a downward trace every 50 cm plus a knee-height trace between them, read
  by `WhyNotWalkable` against the movement component's step height and walkable slope: any climb
  too steep blocks, any descent is fine short of a `dino.Pounce.MaxDrop` cliff), else a **leap** if
  the creature can leap and it is in reach, else nothing. Cost is distance, climbing counted
  `UphillWeight` times over, plus `LeapPenalty` for a leap: a point up the slope loses to a
  slightly further one it can walk down to. Only points that could still be the cheapest have their
  ground traced (`TakeCheapest`), so a wide search costs little unless nothing can be reached.
- **A walk is a straight move without pathfinding** (`MoveToLocation(..., bUsePathfinding false)`);
  character movement is not tied to the navmesh. Done the moment it is back on, wherever along the
  way. No closer for `WalkPatienceSeconds`, or over its allowance, and the next way is tried.
- **A leap is the pounce's planner and arc** (`DinoPounce::Plan` / `Launch`), aimed at the point.
  Whether a creature can leap, and how far and fast, is its attack component's answer
  (`GetLeapAbility`; the raptor's lunge says yes, the T-Rex walks only). Landing still off, it looks
  again from there.
- **Everything else holds meanwhile.** `ADinoAIControllerBase::MoveTo` refuses every move but
  recovery's own; the chase, the search step (held without counting as an instant leg) and the idle
  wander wait. Attacks are still allowed, except mid-leap: a raptor in reach pounces from where it
  stands.
- **Stranded** (`MaxAttempts` ways tried, or none found) is an **Error, once per stranding**, so the
  log checker fails the session; it looks again every `RetrySeconds`. No teleport: held for the
  director discussion. The host self-check `Creature on navmesh` fails a stranded creature, or one
  still getting back after 10 s.
- Logged: `is off its navmesh while Hunting, at ..., on ground sloping N deg`, `found N navmesh points
  within 15 m`, `walks back` / `leaps back` with `checked K of N points, T traces, X ms`, `is back on
  its navmesh ... after N s`. The AI debug label says what it is doing; the draw shows each point
  (green walk, yellow leap, red unreachable, grey not needed) and the one being tried in cyan.
- **Not covered yet: on the navmesh by that test, but on a scrap of it** that does not connect to the
  rest, or with a path it cannot physically walk. Recovery never starts. A raptor stood 37 s after
  landing on a 40 degree slope, which looks like one of these. The chase now logs `has not moved for
  3 s while hunting`, with where it stands, how far the navmesh it is using is, the slope, and where
  its path ends.

### Raptor nests

GDD: a raptor downs a player and drags them off to its nest; teammates have until they bleed out
to get them back. `ADinoRaptorNest` is placeable (`AI/`); the rules are `DinoNestRules` (unit
tested). Without a nest in reach (`dino.Nest.MaxDragDistance`) a raptor pins and bites as before.

- **The drag is the pin, carried on** (`UDinoLungeAttackComponent::TryBeginDrag`): once the pinned
  victim is down, the restraint becomes `Dragged` and the attack phase `Dragging`; the raptor walks
  to the nearest nest at its normal speed with the body attached in its jaws, and drops it there
  (`EDinoAttackOutcome::Delivered`). A flare (stagger) during the drag drops the body where it is,
  as it ends a pin.
- **The dragged body's movement component is off, on every machine.** It rides by attachment, which
  replicates to every machine including the victim's own; with movement on, their client keeps
  sending moves from where it thinks they lie, the host corrects, and the body jitters all the way.
  A pin becoming a drag changes the kind, not "restrained", so `ApplyRestraintChange` decides the
  drag on the kinds alone.
- **Prey in a nest is left alone** by every creature (`IsValidTarget`), and its raptor **keeps to
  the nest**: the idle wander's territory (`UDinoIdleComponent::SetTerritory`) becomes the nest's
  `GuardRadius`. It still hunts anyone it sees, beyond the radius too, and wanders back when it
  loses them. Coming within `SeeInRadius` of an empty nest (prey revived and gone, or dead), it
  gives it up and hunts anywhere (`CheckGuardedNest`). Until it looks, it assumes its prey is there.
- **A revive out of a nest is a rescue** (`ADinoGameMode::RevivePlayer` asks `FindNestHolding`
  before the revive, since standing they are no longer food): the nest plays its `RescueSound` for
  everyone in earshot (`MulticastRescued`; the nest replicates for this alone).
- The nest's placeholder is a flat engine cylinder (`NestMesh`). Whatever mesh a Blueprint gives
  it, `BeginPlay` keeps it collision-free and off the navmesh.
- Deferred to the director work (managing several dinos and how they act with and against each
  other): chasing other players off before dragging, and leaving them to another raptor if one is
  near. Chicks eating the prey are on hold: the bleed-out is already the clock.

### Creature sounds

`UDinoCreatureSoundComponent` ("Sounds" on every `ADinoCreature`) holds one slot per sound, filled
in each species' Blueprint; an empty slot is silent and logged. When each plays is
`DinoCreatureSoundRules` (unit tested). Without an attenuation asset, one is built from the
component's range settings the way player voices' is, so they carry and muffle alike.

- **Calls and attack sounds are sent, not derived.** The server decides and sends one reliable
  multicast (`PlayEverywhere`). Worked out on each machine from replicated awareness, a creature
  coming into a client's range mid-hunt replicates as "just started hunting" and roars at them.
- **Footsteps are not sent.** Each machine counts distance from the creature's replicated velocity
  (`StepsTaken`), one step per `StrideLength`. Velocity, not position change, so a teleport is not
  a hundred steps. The creatures have no walk animations, so no anim notifies.
- **Alert is only for first spotting someone**: going back to the chase after an attack is silent.
  So is going back to a player who never left its sight: shot, a creature goes to look where the
  flare came from (Searching) and turns straight back (Hunting), which once roared every time.
  Lost Target likewise needs them actually out of sight. The AI tracks it (`HuntedTarget`,
  `bLostSightOfHunted`, set by any sight loss before perception's other filters), because
  `bHasLiveContact` cannot say: investigating clears it even with the player in plain view.
- **And only once per encounter** (`bAlertedSinceCalm`): not again until it has been Unaware.
  The sight cone is narrow, so line of sight breaks and returns all through a chase, and a roar
  at every re-sighting stopped meaning "it has found you". Lost Target still plays each time.
- **Hurt comes from the damage, not the stagger**, so a T-Rex (never staggered) still reacts.
- Multi-client PIE runs every world in one process, so each sound is heard once per client there.
  The new sound itself is tested with `DinoCreatureSound`, packaged or PIE.

### Nameplates

`UDinoNameplates` (`UI/`), laid out in C++, added by the player controller each round like the
downed overlay. Entirely local: each machine decides from what it already has, nothing new
replicates. When a plate shows is `DinoNameplateRules::Decide` (unit tested), and the self-check
`Nameplates` reports each teammate's plate with the rule's reason.

- **Only for a teammate you could see**: alive, not the one you are looking out of, within
  `dino.Nameplate.Range`, and a clear Visibility line from the camera to their head or middle. So
  walls, trees and bushes hide names, as they hide players from creatures. **Down changes what it
  says, not when it shows**: red, `DOWNED  23 s`, never through walls (a design decision).
- **The microphone lights when they are heard here**: their talker's voice is playing on this
  machine and its level was above a threshold in the last 0.4 s. The icon (`UDinoMicIcon`) is
  drawn in `NativePaint`: the default font has no microphone glyph, and a drawing needs no texture
  to cook. Not just "playing": the engine keeps a voice playing
  through pauses. Read from the talker, so a muted player's stays dim. Like voice placement, it
  can only be proven on two machines: multi-client PIE shares one talker map.
- Each first (shown, downed, speaking) is logged once per teammate per round.

### Day and night

A run is a day, then a night, then it is lost (GDD: "get back before nightfall"; for now 5 + 5
minutes, `dino.Run.*`). The rules are `DinoDayNightRules` (unit tested).

- **The host keeps the clock, every machine lights its own world from it.** `FDinoRunClock` on
  `ADinoGameState` is an anchor (so much elapsed at such a server time) plus a rate, replicated as
  one struct and read at `GetServerWorldTimeSeconds`, so every machine agrees with no per-second
  traffic. Started in `HandleMatchHasStarted` from the server's current time: seamless travel
  carries the world clock over, so never assume 0. A rate change (`dino.Run.TimeScale`, or
  objectives through `ADinoGameMode::SetObjectiveTimeScale`) re-anchors, so the light never jumps.
- **`UDinoDayNightSubsystem` moves the level's own sun** (the first movable directional light,
  preferring the sky atmosphere's) by pitch, keeping its compass direction, and fades it out just
  below the horizon so it never lights the world from underneath. The sky, its sunset colours and
  the real-time sky light follow on their own. It adds a dim moonlight (its own light, not lighting
  the atmosphere, so the sky stays dark) and an unbound post-process volume limiting how far the eye
  adjusts: without it auto exposure turns night into an overcast day. A map without a movable sun
  still runs the clock; the subsystem warns once and the self-check fails `Day/night`.
- **Out of time is a death, through `KillPlayer`** (`UDinoDamageType_Nightfall`, kills outright),
  so the round ends the usual way, but not at once. `ADinoGameState::MulticastNightfall` plays the
  game mode's `NightfallRoar` for everyone and fades each screen to black over the roar's length
  (`DinoDayNightRules::NightfallSeconds`: its own duration, else `NightfallFallbackSeconds`); the
  host kills everyone still out as both end, and they can move until then. The roar lives on the
  game mode, not a creature, so it plays whatever the map holds.
- **The fade is held at black, and a seamless restart keeps the camera manager**
  (`APlayerController::GetSeamlessTravelActorList`), so `ADinoPlayerController` lifts it when the
  lobby or the next round begins. Without that the next round starts in the dark.
- **Then the end screen** (`UDinoEndScreen`, shared with winning): black, "The Dinosaurs have overwhelmed you" in
  red, fading in as the fade reaches black. Round over waits `NightfallScreenSeconds` (5) after
  those deaths rather than the usual `SpectateDelay`, so it can be read (`RoundOverDelay`). Taken
  down when the round-over menu opens, or with the fade when a lobby or round begins.
- Announcements (sunset, nightfall) are made by each machine from the clock, not sent.

### Objective: the generator and the boat part

The first retrieval step (GDD): a boat part locked behind a generator. Start the generator (hold
E) and an alarm sounds that draws the dinos; the part is released only when the alarm stops
(`EndAlarm`), so the party has to sit it out. Carry the part to camp to win.
Code in `Objectives/`; the rules are `DinoObjectiveRules` (unit tested), tuning `dino.Objective.*`.

- **Three placeable actors.** `ADinoObjectiveSite` (generator + where the part waits; place 3-4,
  the host picks one at random each round in `ADinoGameMode::SetUpObjective` and hides the rest),
  `ADinoBoatPart` (spawned by the chosen site) and `ADinoCamp` (a box: the part inside it, carried
  or dropped, wins). All work as placed, with engine shapes as placeholders.
- **E is one key for both**: a downed teammate in front is revived; otherwise `UDinoUseComponent`
  ("Use" on every character) uses what the player looks at (`IDinoUsable`). Carrying, E drops it.
  The player's own machine traces for the prompt; the host checks reach, standing and the target's
  own `CanBeUsedBy` again, every tick of a hold, and logs why a hold stops, as revives do.
- **Carrying**: the host attaches the part to the carrier's capsule; the engine's attachment
  replication moves it on every machine. Slower (`CarrySpeed`, applied on the host and the
  carrier's machine alike from the replicated `Carried`, or movement correction drags them back),
  no flare gun, no reviving. Going down, dying or leaving drops it at their feet.
- **Holding E on the generator cranks it**: `IDinoUsable::OnUseBegan` / `OnUseEnded` (host) set
  the site's replicated `bCranking`, which plays the looping `CrankSound` on every machine until
  the hold ends or the generator starts. Counted, so one of two players letting go does not stop it.
- **The alarm needs a player to blame**, as every noise does (Investigate needs a target): whoever
  started it, or the nearest living player once they are gone.
- **Stage** (`EDinoObjectiveStage`) and **result** (`EDinoRunResult`) are the host's, replicated on
  `ADinoGameState`; `UDinoObjectiveOverlay` shows the line and the use prompt from them. A win
  freezes the clock, fades out with "The boat part is secured" (`UDinoEndScreen`, shared with
  nightfall) and round over follows after `WinFadeSeconds + WinScreenSeconds`, everyone alive.
- **Once the run is decided, nothing more happens to anyone.** A win stands every creature down
  (`ADinoAIControllerBase::StandDown`: attack cancelled, pins released, StateTree stopped, senses
  ignored until the map reloads), and players take no damage once `RunResult` is set
  (`DinoObjectiveRules::TakesDamage`). A raptor mid-windup as the part reached camp once pounced,
  downed and killed the winner behind the victory screen.
- The self-check `Objective` fails a map with no site or no camp, since it cannot be won.

---

## Voice chat

Unreal's built-in VOIP over the same connection — no hosted voice service, so no new central
dependency. Open mic (voice-activated, no push-to-talk). Spatialised with distance falloff and
occlusion through geometry.

**Each player's voice is a `UDinoVoiceTalker` on their `ADinoPlayerState`, not on the
character.** A talker on the character only existed while a body did, so voices with no body
yet (the lobby, the first moments of a round) or any more (the dead) played unpositioned, at
full volume to everyone. The PlayerState lasts the whole session; the character only lends it a
position (`SetVoiceBody`), and `RefreshVoicePlacement` decides from scratch where the voice
comes from whenever status or body changes. Alive with a body: from the body, with attenuation.
Anything else: unpositioned.

- `UVOIPTalker` is a `UActorComponent`, not a scene component: spatialisation comes from
  `Settings.ComponentToAttachTo`, and occlusion applies only to spatialised sources.
- **The engine reads those settings only when a speaker's voice starts playing**
  (`FVoiceEngineImpl::SubmitRemoteVoiceData`), and keeps the sound player going between
  sentences. Changing the settings does nothing to a voice already playing, so
  `UDinoVoiceTalker::RefreshVoice` releases the player and the next packet starts a new one.
- **The engine's talker lookup holds one talker per net ID, and a talker leaving deletes
  whatever entry has its ID**, even one a newer talker took over. Every seamless restart gives
  each player a new PlayerState on the server, registers its talker, *then* destroys the old one
  (`AGameMode::HandleSeamlessTravelPlayer`), so from the first restart the host heard every
  client unpositioned. `UDinoVoiceTalker::UnregisterKeepingNewer` puts the newer entry back.
  Register in `OnSetUniqueId`, not `OnRep_UniqueId`: on the server the ID is set at login, after
  BeginPlay, and RepNotifies never fire there. `DinoVoiceStatus` flags `NOT REGISTERED`.
- The engine's talker lookup (`UVOIPStatics`) is one map for the whole process, so in
  multi-client Play In Editor the clients overwrite each other's talkers. Proximity and placement
  can only be tested packaged, on two machines.

**Who hears whom is the server's call, rebuilt from player status** (`ADinoGameMode::
RefreshVoiceRules`, on every status, player list, match state and spectator camera change). It
uses the engine's gameplay mute, so the server stops forwarding the voice rather than each client
discarding it. During a round the living never hear the dead; the dead hear the dead, and the
living only in the follow and free spectator cameras, not overhead. Following, the listening
position moves to the teammate (`ADinoSpectatorPawn::UpdateHearing`); free, it is the camera. Lobby and round over: everyone hears
everyone. A Tab-menu mute is the engine's player mute, a separate reason, so neither undoes the
other.

**The listen-server host needs its own unmute** (`ADinoGameMode::UnmuteForGameplay`). The host's
controller is both the server's and the client's copy of itself, sharing one mute list, so the
gameplay mute's client half adds a second reason to the same list and the gameplay unmute never
completes. Without it the host stops hearing anyone who has ever died, for the rest of the session.

**Mic recovery is `UDinoVoiceSubsystem`.** The engine's Windows capture opens one mic, once: an
unplugged mic never came back and a changed Windows default was ignored. The subsystem watches
Windows device changes and reopens the right mic through the engine's own capture
(`IVoiceCapture::ChangeDevice`). It can only open a mic that existed at startup, because the
engine reads the device list once; a later one gets a "restart to use it" notice. Using any mic
without a restart is the Notion backlog item "Mic capture on AudioCaptureCore". Reaching the
capture needs the engine's protected members (see `GetEngineMicCapture`), written against 5.8.1 and unchanged in 5.8.4:
check it on an engine upgrade.

**Mic sensitivity sets `voice.SilenceDetectionThreshold` at code priority.** Both it and
`voice.MicNoiseGateThreshold` are set in `[SystemSettings]`, which outranks the game-setting
priority `UVOIPStatics::SetMicThreshold` uses, so that call is silently ignored. Words cut off, or
crackle, from a quiet mic means the threshold is too high for it.

Tuning lives in `Config/DefaultEngine.ini` under `[Voice]`, `[SystemSettings]`, and
`[/Script/Engine.AudioSettings]`. **All of it is read once at startup**, so changes need a
repackage, not a restart. `VoiPSampleRate` defaults to 16 kHz and sounds like a telephone;
`voice.JitterBufferDelay` trades latency against choppiness.

**Seamless travel crashes voice chat unless `UDinoVoiceCleanupSubsystem` runs.** The engine gives
each remote speaker an audio component registered straight into the world, owned by no actor,
and only clears it after the *next* map loads (`FVoiceEngineImpl::OnPostLoadMap`). Seamless
travel destroys the old world first, so a restart while someone talks crashed the client on the
audio thread. The subsystem destroys those components on `OnWorldCleanup`, and again on shutdown.
Do not remove it. Stopping a voice must flush the audio thread before destroying its component
(`ReleaseSpeakerAudio`), or the engine's `OwningSynthComponent.IsValid()` ensure fires and the
game stutters.

**Push-to-talk must stay off in config** (`[/Script/Engine.GameSession] bRequiresPushToTalk=False`
in `DefaultGame.ini`). The engine default is on, and the server re-applies it to every player each
time it sets them up (`AGameModeBase::GenericPlayerInitialization`), which includes every seamless
restart. With it on, every mic switched off at each restart and stayed off.

---

## Testing

Three layers, each catching what the one before cannot. **Run `Tools/run_tests.py` after every
code change, before calling it done; run `Tools/check_logs.py` after every test session.**
`package.bat` runs the unit tests between the editor build and the cook, and refuses to package
on a failure, so no playtest build ships with a known regression.

| | What | Run |
|---|---|---|
| Unit tests | `Source/DinoGameTests` (editor-only module, never packaged): rules, voice registration, the host mute quirk, status, join codes | `python Tools/run_tests.py`: the checker's self-test, then the editor build, then the tests headless (~40 s). The editor can stay open unless its C++ is out of date. Any error or ensure in the run fails it, even with every test passing |
| Self-check | `DinoSelfCheck` (`Source/DinoGame/DinoSelfCheck.cpp`): live state on a real two-machine build against the rules. Voice registration, placement and the sound actually playing; mutes; views; and on the host also status, server mutes, creature targets and pins | Automatic after each phase change, death and join; or the console command |
| Log checker | `Tools/check_logs.py`: crashes, ensures (with the game frame), self-check failures, unexplained disconnects, new warnings, build mismatch, crash-report folders, across both machines | `python Tools/check_logs.py [--backups N]`; `--self-test` checks the checker against `Tools/fixtures` |

The log checker judges **only the newest build**; older logs are history, so a fixed bug stops
failing the check once the fix has been played. It explains a disconnect from the other
machine's log (the host left just before) and fails on one it cannot explain. It lists
**coverage gaps**, risky paths the session never exercised, such as a restart while someone
talked: not failures, but next session's test list. It fails on any `Error` our own code
(`LogDino*`) logged, since we log Error only for something believed wrong. It fails when a round
was played and no self-check ran, and when its own parsing missed a marker the raw text contains, the sign an
engine update changed a log format. When that happens, add a real excerpt to `Tools/fixtures`.

- **Every bug fix gets a unit test that fails without the fix**, checked by briefly reverting it.
  A test that has never failed has not shown it can.
- **Rules live once, in plain functions** (`DinoVoiceRules`), which the game applies, the
  self-check compares the engine against, and the tests pin. A new rule follows the same shape,
  so it can be unit tested without a world.
- **Every change logs enough to prove it ran and what it decided**, at `Log` verbosity
  (`Verbose` is invisible in packaged builds). The logs are read in full after a test, so
  more detail is better than less; log changes rather than every tick.
- The unit tests' world (`DinoTestWorld.h`) is bare: no game mode, no players, no net driver. Match
  flow and replication need the PIE test tier, and packaged restarts the Gauntlet tier; both are
  Notion backlog items.
- The engine's voice talker lookup is process-wide: a test that registers a talker must remove it.
- Self-check lines are `DinoSelfCheck[trigger]: PASS|FAIL|SKIP <check> | <detail>`. Check names
  contain colons, so the checker splits on ` | `; keep it when adding a check.
- A new self-check reuses the game's own rule (`DinoVoiceRules`, `IsAcceptableTarget`) rather
  than restating it, so it can only disagree with the engine, never with the game.

---

## Console commands

**The full list, and how to open the console, is `docs/CONSOLE.md`.** It is the only list —
not repeated here, so there is one copy to keep right.

**Update `docs/CONSOLE.md` in the same change as the code** whenever a `UFUNCTION(Exec)` on
`ADinoPlayerController` is added, removed, or renamed; its arguments or defaults change; it
becomes host-only or stops being; or a `TAutoConsoleVariable` is added or removed. A reference
that is wrong is worse than none — it is what gets trusted mid-playtest.

Check nothing is missing — silent when complete, names any command the file lacks:

```
for c in $(grep -A1 "UFUNCTION(Exec)" Source/DinoGame/DinoPlayerController.h | grep -o "Dino[A-Za-z]*(" | tr -d '('); do grep -q "\`$c" docs/CONSOLE.md || echo "missing: $c"; done
```

### Two exec gotchas

- **Exec functions must live on the PlayerController.** `UFUNCTION(Exec)` on a GameInstance
  subsystem compiles, links, ships in the binary, and appears in console autocomplete — but is
  never called, because the console routes through `ULocalPlayer` to the `PlayerController`.
  Autocomplete listing a command proves the `UFunction` exists, not that it is reachable.
- **Optional exec parameters need non-empty `CPP_Default_<name>` metadata.** `= 4` works; an
  empty-string default is indistinguishable from having no default and fails with
  `Bad or missing property`. Hence a parameterless `DinoHost` alongside `DinoHostMap`.

---

## Conventions

- **Anything a player is meant to read goes through `DinoScreenLog` / `DinoScreenError`**
  (`DinoGame.h`). They log *and* mirror on screen. A plain `UE_LOG` is invisible on any machine
  not launched with `-log`, which is every machine running the game from itch.
- **Comments explain why, not what** — particularly where engine behaviour is counter-intuitive
  and the code would otherwise look arbitrary.
- **Temporary code is marked and greppable**: `grep -rn "TODO(" Source/ Config/`.
  `TODO(join-ui)` is console scaffolding to delete once the menu ships; `TODO(ship)` is the
  placeholder Steam AppID.

---

## Where knowledge lives

| | |
|---|---|
| `CLAUDE.md` | How to work in this codebase (this file) |
| `docs/PIPELINE.md` | Team process: version control, art, builds, playtests |
| `docs/CONSOLE.md` | Every console command and how to open the console. Kept in step with the code |
| `docs/TEST_QUEUE.md` | Built but not yet proven: what the next two-machine (or any) test must check |
| Notion, "Dino Game" | Live tasks and bugs. **"Dino Game (BACKUP)" is a duplicate — never write to it** |
| `Builds/Windows/DinoGame/Saved/Logs/DinoGame.log` | What a packaged run actually did |

Reading the log is usually faster than reasoning about what went wrong, and it is written whether
or not `-log` was passed.
