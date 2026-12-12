# Test queue

Changes that are built but not yet proven, because proving them needs something a quick solo
test does not have: two machines, a second player, or a particular situation. **Work through
this list at the start of the next session that has what an item needs.**

- **Add an item** in the same change as the code, whenever something can only be proven that
  way (see "PIE and packaged builds must behave the same" in `CLAUDE.md`). Say what to do, and
  what to look for, in the game and in the logs.
- **Remove it** once it has been seen working, and put the build version (shown on screen) in
  the commit message. If it fails instead, it becomes a bug in Notion and leaves this list.
- `python Tools/check_logs.py` lists **coverage gaps** on its own: risky paths a session never
  exercised. Those are the same kind of item, and are not repeated here.

---

## Needs two machines

The packaged build, host plus SOPHIE (`.\package.bat deploy`), both on Steam.

### Creature sounds reach the other machine
*Added 2026-11-28.* Calls and attack sounds are sent from the host; only a second machine shows
they arrive. On SOPHIE, stand near a raptor and get it to go through calm, alert, pounce:
- each sound is heard once, at the moment the host hears it, from where the raptor is;
- footsteps are heard, and speed up when it runs;
- on the host, `DinoCreatureSound alert` near a raptor is heard on SOPHIE too.

In SOPHIE's log, every `plays <sound>` line should have a matching `makes its <sound> sound`
line in the host's log, a moment earlier.

### Nameplates' microphone lights up
*Added 2026-11-29.* Multi-client PIE shares one voice talker map, so only two machines show it.
Within range and in sight of each other, talk on SOPHIE: the microphone beside SOPHIE's player's
name on the host lights green while they talk, dims within half a second of stopping, and stays
dim through pauses between sentences. The host's log says `Nameplate: <name> shown as speaking (voice level ...)`.
If it never lights, the voice level never passes 0.02: that line never appears, and
`DinoSelfCheck` shows the plate without `speaking`.

### Day and night agree between machines
*Added 2026-11-30.* The clock is the host's; each machine lights its own world from it. With
both machines in a round, `DinoTime 4.9` on the host: both see the sun set at the same moment, the
same "The sun has set" message, and the same darkness through the night. Both logs' `Day/night:`
lines give the phase changes; `DinoSelfCheck` on each shows the same phase and time left, and its
sun within a degree of the rule. Then a restart: the new round starts at day on both.

### Steam names on nameplates
*Added 2026-11-30.* PIE names players after the machine (`DESKTOP-...-18BB`); packaged, they should
be Steam display names. On both machines, check each other's nameplate shows the other's Steam
name, and `DinoSelfCheck`'s `Nameplates` line says the same.

### The objective on a client
*Added 2026-12-02.* PIE shows it works; only two machines show it works for a client, through real
latency. On SOPHIE (a client): hold E on the generator - the bar fills, the alarm is heard on both
machines from the generator. Pick up the part (E): the host sees it in SOPHIE's player's hands;
SOPHIE walks at 70% speed **without stuttering** (if it stutters, the speed is not being applied on
the client as well as the host); the flare gun will not fire. Drop it (E), pick it up on the host,
get downed with it - it drops where they fall. Carry it into camp: both see "The boat part is
secured" and round over 7 s later. Both logs: `Objective: ... -> ...` stage lines (host),
`... carries the boat part: walking 420` on the carrier's machine, `End screen up`.

### Being dragged, on a client
*Added 2026-12-05.* Only a second machine shows the dragged player's own view through real latency.
Let a raptor down SOPHIE's player with a nest placed: on SOPHIE, "It's dragging you to its nest!",
the body moves smoothly with the raptor (no jitter or snapping back), lying on its back, view still
free to look around. On the host, the body travels in the raptor's jaws the same way. At the nest
it is left lying; SOPHIE's player stays down and can be revived there. Shoot the raptor mid-drag
from the host: the body drops where it is on both machines.

### Hosting reaches Lvl_BigMap, packaged
*Added 2026-12-06.* Forest was renamed `Lvl_BigMap` in the editor; `GameplayMap` and `MapsToCook` now
name it directly instead of through the old name's redirector. PIE does not read either. After the
next `.\package.bat`, host from the main menu: the round starts on the map with the terrain, not back
at the main menu. The log says `LoadMap: ... /Game/FirstPerson/Lvl_BigMap`; a `TickWorldTravel failed`
means the map was not cooked.

### First packaged build on Unreal 5.8.4
*Added 2026-12-12.* The launcher updated the engine from 5.8.1. Unit tests pass and both targets compile
on it; cooking, the editor, Steam and voice have not been run. Package, then on two machines: host, join
by code, talk both ways, unplug and replug a mic, restart the round while someone talks. The voice code
reaches into the engine's own classes, so voice is the part to watch. Both logs should say
`Engine Version: 5.8.4`.

### A restart while someone is talking
*Listed by the log checker for several sessions.* Talk continuously, on either machine, while the
host restarts the round. Neither machine should crash, and voices should work in the new round.
The checker drops this gap once it sees a restart with a voice playing.

### Play with someone outside the local network
*From `docs/PIPELINE.md` §7, "What is still unproven".* Every test so far was on one LAN, so the
Steam relay path has never been used. Any session with a remote player proves it.

---

## Any test

### One Alert per encounter
*Added 2026-11-29.* A creature calls Alert once, then not again until it has gone back to
Unaware. Get spotted, break line of sight a few times, let it find you again: one Alert. Then let
it give up and wander off; the next time it spots you, it calls again. The log says `holds its
Alert sound ... already raised the alarm`, then `has calmed down`.

### Nameplates
*Added 2026-11-29.* Multi-client PIE (Net Mode "Play As Listen Server", 2 players) is enough.
A teammate's name shows over their head when they are in view and within 25 m, fades out
towards 25 m, and disappears behind a wall, a tree, or in a bush. Down, it turns red with
`DOWNED` and their seconds left, counting down; still hidden behind walls. Not shown for
yourself, the dead, or in spectate for the teammate you follow. `DinoSelfCheck` lists each plate
and why it is shown or hidden.

### Day, night, and nightfall
*Added 2026-11-30.* Any round, solo is fine. The sun starts high (40 degrees) and sinks; "Sunset in
5:00" shows at the start. `DinoTime 4.9`: within seconds the sun sets with sunset colours, "The sun
has set. 5:00 until the night takes you", and it darkens over the next minute or so, with a little
blue moonlight. Judge by eye whether night is playable and frightening; tune with
`dino.DayNight.MoonLux` and `dino.DayNight.NightMinEV100` live, and tell Claude the numbers. Then
`DinoTime 9.9`: "Night has fallen", the game mode's Nightfall Roar plays while the screen fades to
black over the roar's length, and you can still move until both end together; then everyone dies,
"The Dinosaurs have overwhelmed you" fades in in red on black, and it gives way to the round-over
menu (Tab menu: "was overwhelmed when night fell"). Logs: `Nightfall screen up`, then `down: the
round-over menu opened`. The host's log says `Night has fallen
... timed to the roar` (or `fallback length` if the cue reports no fixed length). Then restart:
the next round must start in daylight, not black (`Lifting the nightfall fade`), in PIE and
packaged both - packaged restarts keep the camera.

### Aimed pounce, solo
*Added 2026-12-07.* PIE on Lvl_BigMap, AI debug draw on. Let raptors pounce at you on flat ground,
from below a rise (up to ~2.5 m higher) and from above down a slope: each lands at your distance and
height, not a fixed 6 m along its own height. Sidestep during a windup: it still pounces where it
faced. Stand on something higher than 2.5 m above it, or behind a tall rock: it does not wind up
(log `holds back from pouncing at ... no room` / `arc blocked`), and the debug draw shows the red
arcs. Move behind something mid-windup: `balks at pouncing`. Step off a slope as it pounces, so it
lands lower than aimed: it keeps flying on its arc and lands further down (`pounce ended in the air
... carrying on`, then `landed N m on`). Every `pounces at` line gives its cost; tell Claude the
largest `ms` seen. Each `pounces at` line now ends with the landing's slope; note how often it says
`too steep to stand on`.

### Creature speeds and losing a raptor, solo
*Added 2026-12-12.* After setting Max Walk Speed on BP_Raptor (690) and BP_TRex (550). PIE on
Lvl_BigMap, without firing the flare gun. Run from a raptor over open ground: it gains on you, pounces,
and has to make up the distance after a miss. Break line of sight behind trees or a rise and crouch
away: it should slow noticeably once it starts searching, and be possible to lose. The opposite matters
too: running past a tree or turning sharply in the open must *not* drop it into a search (the reason the
tracking was once 3 s). Logs: `moves at 690 cm/s while Hunting`, `414 ... while Searching`; a `lost sight
of` followed by `giving up the chase` while you were in plain view is the bad case. `DinoSelfCheck`
shows `Creature speed` and `Creature slopes` for each, and one `tuning:` line per creature lists the values it runs with. If a raptor stops dead, look for `has not moved for 3 s while hunting`.

### Getting back onto the navmesh, solo
*Added 2026-12-08.* PIE on Lvl_BigMap, AI debug draw on. Lure a raptor onto steep ground and let it
pounce down a slope at you, or pounce and miss onto a slope, until a `NO PATH, not even partial` line
appears (press P in the editor first to see where the navmesh has gaps). Within about half a second
of the attack ending it should be moving again: walking down or across onto the navmesh (green
points, cyan line to the one it tries), or leaping up to it if it cannot walk. Then it carries on
hunting you. Try the middle of a large area with no navmesh too: since 2026-12-12 it looks out to 15 m.
Logs: `is off its navmesh while ...`, `found N navmesh points within 15 m`, `walks back` or `leaps
back` (`checked K of N points, T traces, X ms`), `is back on its navmesh ... after N s`. Tell Claude the
largest `ms` on those lines, and any `is stranded` Error with where it happened. While it
is getting back, a search it was on should not end early (no `search legs are still failing
instantly`). `DinoSelfCheck` shows `Creature on navmesh` for each.

### The pounce on a client
*Added 2026-12-07.* The pounce's arc is our own root motion source, replicated to clients and flown
there from three values. Multi-client PIE (Play As Listen Server, 2 players) shows it arrives; two
machines show it through real latency. Watch a raptor pounce at the *other* player, up and down
slopes, from each machine: the same arc on both, no snapping to a different path partway or at the
landing, and a carry past the arc's end looks the same on both. A client log with `Unknown
RootMotionSource` or `NetSerialize` errors means the struct did not reach it. A raptor leaping back
onto its navmesh flies the same arc, so it should look the same on both machines too.

### Raptor nests, solo
*Added 2026-12-05.* PIE, after placing a Dino Raptor Nest within 100 m of a raptor. Get bitten down
(or `DinoDown`, then let a raptor find you): it drags you to the nest at walking pace, you lie there
down. It then wanders around the nest (within ~20 m) and leaves you alone. Run a second player into
its sight outside that area: it chases; break line of sight and it walks back toward the nest. Revive the
downed player in the nest: the nest's rescue sound plays (log `rescued by ... `, `plays its rescue
sound`). Let the downed player bleed out (or revive them and leave), then let the raptor come back near the
nest: it gives the nest up and wanders as before. Shoot it mid-drag: the body drops. With no nest
in range it pins and bites to the death, as before. Logs: `drags ... to its nest`, `lets go of ...
(home)`, `guards its nest`, `stops guarding ... found the nest empty`; `DinoSelfCheck` lists the
nests and who guards them.

### The objective, solo
*Added 2026-12-02.* PIE, one player, after placing sites and a camp. The objective line reads "Find
the generator and start it"; only one site is visible. Hold E on its generator ~6 s (letting go
starts over; the bar shows it; the crank sound plays only while E is held); the alarm sounds, the line becomes "Hold out until the alarm stops...", creatures come to
investigate the generator, and the part says "Released when the alarm stops" and cannot be taken.
After 45 s the alarm stops and the line becomes "Take the boat part". Pick the part up, walk slower, try the flare gun (nothing), drop
and pick up again, then carry it into camp: fade to "The boat part is secured", round over. Win with a raptor on you:
it lets go and stands still, and you stay standing (logs: `stands down: the run is won`, and
`damage ... ignored - the run is already decided` if a hit was already on its way). Restart
a few times: a different site each time, at random. `DinoObjective status` at any point.

---

## To look at in the editor

### A bush the T-Rex cannot stand in, with nothing in the way
*Added 2026-11-29.* The self-check `Navmesh under bushes: TRex` fails on one bush at
(1520, 4040) (`StaticMeshActor_UAID_D843AE162748F30703_1907451113`): navmesh all round it, none
in its middle, and nothing solid found near the middle. The raptor can stand there. Press P in
the editor and look at the ground there for something the check does not see, such as a slope
too steep for the T-Rex or something just outside its reach. If nothing is there, Build Paths
and save.
