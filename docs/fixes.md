# Gameplay fixes (branch `fixes`)

Evidence: `swbf3-revival/research/playtest_2026-12-06.md`, `dumps/maps/converted_map_survey.tsv`,
the Ghidra decompile of `main.dol` (read only), and runs of this build. Native rewrites go through
the override table (`rt_override`, switch in `config/overrides.txt`, `--override ADDR=off` to A/B).

| # | Bug | Reproduces here? | Root cause | Fix | Status |
|---|---|---|---|---|---|
| 1 | Polis Massa (`bf2_pol1`) hang in `AIGroupBF::sub_8005942C` | No: this build runs the Wii disc, which has no converted maps | The function walks a route's node chain with no bound (see below); a chain that loops never ends | Override `8005942C` cuts a chain still running after 0x400 nodes (valid chains are never touched); logs `fix: route chain ... cut` | Code in, NOT proven on pol1; no change seen on a native match |
| 2 | Bots frozen on `bf1_rhn2` (5% moving), `bf1_kam1` (13%) | No (same reason) | Not found. Their nav files are Wii-format `nav_wi_v7` `*_-_nav.war` from the unreleased converter; the header counts do not separate good maps from bad (table below) | None | Open: needs the converter's input or a Wii-format nav parser |
| 3 | Scoreboard never opens on Tab/Select | Yes, input found | The Wii input is the Remote's **2** button (`miscMenu`, newPress). `config/keys.txt` maps Tab to Plus (pause), not to 2 | None needed in the game; use **M** (= 2). Mapping Tab to 2 in `keys.txt` is the input lane's call | Works in Instant Action (screenshot below); story untested |
| 4 | Enemy Jedi parry everything | Not run | The PC port's `saber_deflect_360` tweak is in the closed EXE. This build runs the Wii code and `jedi.res`: `deflectionTimerReductionPerHit = 0.22` (each deflected bolt costs 0.22 of a timer that refills 1 per second; the Wii deflects only while blocking, per the closed port's own log text) | None: nothing of the tweak exists here | Native by construction; not tested in a fight |

## 1. The loop (guest 8005942C, `AIGroupBF::sub_8005942C`)

Arguments: r3 = manager (handle table at +0x40), r4 = `&handle`, r5 = out pointer, r6 = flags. It
looks the handle up (`sub_802BDE10`: index = handle >> 22, entry checked against the handle), takes
the object's route, whose head is at object+8 (short count at node+0x2E), and copies the nodes into a
new AI order:

    for (n = head; n != 0 && n[1] != 0; n = n[2]) { if (idx < 0x7D) store n[1] and vec3 at n+0x14; idx--; }

Nothing bounds the walk. Only the first count+1 (at most 0x7D) nodes are stored, so any chain that
returns to a node it has already visited (all with n[1] != 0) spins the game thread, which is the 154
of 200 samples in the freeze report. The converted map's route data is the only thing that can make
that chain loop; native maps never do it.

Override (`src/swbf3_layer.cpp`): replays the lookup, walks the chain and, if it is still going after
0x400 nodes, sets that node's next pointer to 0, then calls the original. A/B: `--override
8005942C=off`. Evidence needed to close this: load `bf2_pol1` (needs the closed port's level list and
files; the Wii `levelselect.res` has none of the converted maps) and watch for the `fix:` log line.

## 3. Scoreboard check

Instant Action, `SWBF3_SCRIPT` pressing `2` at 175 s: the SCOREBOARD page opens over the match
(both teams, kills/deaths columns) and the log shows `GUI_Menu_Scoreboard_BF created` (probe on
`create_GUI_Menu_Scoreboard_BF` 8018BB54, `SWBF3_FIXLOG=1`). The handler is in
`CPlayerPersistantDataBF::Tick` (803087F0): on `miscMenu` it switches on the game mode at
`DAT_8073ed50+0xd48`: 2, 4, 0x10 open page `ingm_DC_page5` (this one), 8 opens `ingm_XLC_page1`.
So story mode (8, if that is what it is) may show a different page by design; not run here.

## Nav header table (observation only)

Words 0..7 of `*_-_nav.war` (big endian). Native maps: word5 = 125..591. Converted: 14..149; bad maps
`bf1_kam1` (442, 1039, ..., 30), `bf1_rhn2` (774, 1804, ..., 35) are among the smallest files but
`bf2_tan1` (14) is fine, so this alone says nothing.

## 5. Story mode on our build (run 2026-12-07)

Script: title, profile, Play, Story Campaign (second entry), Tatooine (Act I Mission 1), A.
* Reached: the hyperspace loading screen, the "ACT I: A SPLINTERED LEGION" title, the intro
  cutscenes (three cruisers over a planet, an Imperial officer's dialogue) and then playable
  Tatooine ("Main Objective: Engage the Droid Invaders", player on foot). About 470 s from
  boot. Sound in 456 of 475 one-second windows (`tools/wavstats.py`), peaks to -1.8 dBFS; one
  `DVDOpen` warning for `timeline_tpfs/cs01.tpf`. Whether the dialogue is audible was judged only
  from the mix, not by ear.
* A second identical run froze after the story load (`audio: N blocks without a new AX frame`,
  title frame stuck): story load can still hang; not investigated.
* NOT reached: cs00a-cs00d (the Prologue and later Tatooine cutscenes), the rancor fight and the AT-TE
  "floating" scene, and the scoreboard handler in story mode (mode 8). They need many minutes of
  real play; the scripted input cannot fight. So (a), (b) for cs00c/d and (c) remain open.

## 6. Bot probe (`SWBF3_AIREC=FILE`)

`CBFAIPilotState::NeedsToLand` (8000772C) is in fact the AI states' `SetLabel(fmt, ...)`; its r3 is
the state object, label text at +0x74. A native override tracks every state that sets a label.
Found by dumping live memory: `state+0xB4` = the soldier's state stack C, `C+4` = a transform T,
`T+0xF0` = three floats, the soldier's world position (matches a second copy at another
object to within 0.3 m). Once per second it writes `S,t,p,side,class,human,x,y,z,hp,vt,label,...,fire`
rows in the old `ai_record.csv` layout (side, class, hp, target unknown = -1; `fire` = label contains
"Fire" or "Shoot"). `tools/ai_probe_report.py FILE [skip_seconds]` prints bot-seconds, moving % (> 0.5 m
horizontal per second) and firing %. Rows with position 0,0,0 or NaN (soldier without a body, many
flying bots) are dropped.

Measured, Conquest, default settings, about 400 s each including load (`fix_map.sh` pointer-clicks the planet):

| map | bots | bot-seconds | moving | firing |
|---|---|---|---|---|
| Hoth | 17 | 2332 | 16.6 % | 0.6 % |
| Endor | 34 | 2831 | 15.4 % | 3.2 % |

Caveats, so the numbers are not over-read: the position field is correct for ground soldiers but
unverified against ground truth; the record starts at boot, not at match start (the first ~70 s
are load); the firing column is a label guess, since bullets or targets are not read; hp is missing.
These percentages are far below the old recorder's native figures (54-64 % moving), so either our
build's bots move less or the probe undercounts: not resolved. Next: read the target and health
from the soldier's state stack, and skip until the match starts.

## 0.4.3 backlog (W-items), state on this branch

Implemented, with a switch (`config/overrides.txt`, `--override ADDR=off`):
* **W15 gc_one_move_each, 800889BC** (the GC battle-result handler; the symbol table calls it
  `soundReallyStopAll`). The handler ends by storing the next turn's player at manager+0x17C: the
  winner, so a winner moves again. The override remembers the value on entry (the player who just
  moved), runs the original, then stores 1 minus that. Battlefront II alternated turns. Not tested in
  a GC match (no scripted GC walk yet); only that the override installs (`override 800889BC ... on`).

Not implemented; what was found:
* **W2 ai_flying_sidestep, 803871C8** (switch `803871C8`). `flying_vehicle_avoidance_mgr::vf11`
  (8004A2B4) puts a pilot's side-step way through `sub_803871C8` with the ship's matrix. That
  function is a 4x4 transform of a *point*: it loads the vector with w = 1, so the matrix's
  translation (the ship's position, M+0x30) is always added. Three calls:
  * 8004A470 (retry: line test toward the next way) and 8004A544 (retry: the steering target,
    entry+0x10 = ship pos + 50 x way) use the result as a **direction**, so the way comes out as
    "ship position + way" and the target lands about 50 x the ship's position away, far off the map.
  * 8004A60C (the first dodge) uses it as a **point**: the vector is the side offset, the result is
    line-tested from the ship's position (stack 0xC, a copy of M+0x30) and then pushed forward along
    the ship's axis. That one is correct and is left alone (the brief said all three; the code says two).

  The override wraps `803871C8` and, only when the return address is 8004A474 or 8004A548,
  subtracts M+0x30..0x38 from the result (rotation only). Our override slots catch direct `bl`
  calls as well as indirect ones (`f_803871C8` dispatches to the hook), so the return-address check
  is what keeps the many other callers untouched.

  A/B, Instant Action Conquest, Hoth and Tatooine (`SWBF3_FIXLOG=1` logs the game's value, then ours):
  * on: `retry at 8004A470: the game's way 3115 1186 -1323` -> `ship at 3115 1185 -1323, way 0.00 1.00 0.00`
    (Tatooine); Hoth the same with the ship at 316 927 269. The game's "way" is the ship's position
    plus a unit vector, ours the unit vector. First dodges: thousands per match, their targets 0-11 m
    from the ship (Hoth) (`target N m from the ship (a point: kept)`).
  * off (`--override 803871C8=off`): no fix lines, the game's values stand.
  * Stability, Hoth, 480 s each: fix on 2 of 4 ran to the end, fix off 2 of 3. All three crashes (two
    on, one off) were the explosion crash below (now guarded), so not this override.

* **explosion_effect_guard, 802E0C68** (switch `802E0C68`; helpers on 800F66F8 and 800F649C act
  only while it runs). Crash in Hoth Conquest in 3 of 7 matches before the B13 merge: `guest read at 000000F0`,
  lr 802E0E48 `CExplosionMgr::NewExplosion+0x1E0`, from `CreateQueuedExplosions` / `TickWorld`.
  * What happens: the queued request's effect index (+0x48) is -1. NewExplosion loads
    `table[-1]` from the effect manager (8076A054, table at +0x1C), which is the heap block's header
    word 0x30, and `sub_800F66F8` reads 0x30 + 0xC0. A logged request: type 0x2B, effect -1, second
    effect (+0x4C) -1, flags 0x40.
  * Why the index is -1: projectile explosions are queued by `sub_800F632C`, which copies the
    projectile's explosion info: effect from info+0x14. That word starts as -1 and is filled only by
    `ticking_stone::sub_800F19D4`'s impact path (800F1CD8: `if (info+0x14 <= -1) info+0x14 = impact
    effect`). The other path, `ticking_stone::sub_800F1DF4` (800F20D0), queues it as it is, so the first
    projectile of a kind to blow up that way carries -1. Not our disc or IPC layer: the index is game
    state, not a short read. NewExplosion already skips a -1 for its second effect (802E0E78); the first
    has no such check. So this is a game bug, which our build hits (whether the Wii survives it depends
    on what 0xF0 maps to there; not checked).
  * After merging master's B13 (MEM2 64 -> 256 MiB, failed-allocation log), the crash did not
    come back: Hoth Conquest, GL, 480 s each, `SWBF3_MEMWATCH=1`: guard on 6 runs (5 to the end, 1
    exited at 165 s with no message), guard off 3 runs, **0 crashes and 0 guard hits**, against 3 of
    7 crashes before the merge. So the -1 index went with the memory fix (the explosion info's effect
    is probably resolved at load and stays -1 when that load ran out of memory); the lazy fill above
    is the game's own fallback, not the whole story. The guard is kept as a defensive check of an
    unchecked path; it logs if it ever fires.
  * Also seen in 8 of 10 of those runs (not fixed, for the memory lane): MEM1's hardware heap
    80B70300 runs dry in the match (`memwatch: ... free 452`), `MEMAllocFromExpHeapEx: 8256 bytes ...
    failed (called from 803F0E98)` = `hwAlloc` (803F0E68), 20 lines per run.
  * Fix: when the first effect's index has no template, `sub_800F66F8` (called from 802E0E44) and
    `sub_800F649C` (from 802E0E70, whose handle the game discards) are skipped, as for the second
    effect. The explosion prop, damage and sound go ahead. Logs `fix: explosion with effect index -1
    ... skipped` (first 5).
* **flak_bolts_hit, 800F1DF4** (switch `800F1DF4`, helper hook on `sub_80006EC0`, |a-b|^2, active
  only inside it). A flak bolt's fuse tick (`ticking_stone::sub_800F1DF4`, state 2) bursts it when a
  sample is within `k_bf_turret_flakDetRange` (8073F958, 12 m) of its target (800F1EEC) or of any
  ship (`'sshp'` loop, 800F1FD4), or when it is farther from the target than last tick. A bolt that
  is still closing on the hull bursts short of it. Now, while the bolt is inside the 12 m but still
  closing ((T - P) . (P - prev) > 0, from its position +0x38 and last position +0x5C), the distances
  it reads come back as exactly R^2, so it does not burst yet; it bursts on the game's own "farther
  than last tick" test or when it leaves the sphere. This path (800F20D0) is also the one that queues
  the -1-effect explosions above.
  **Status: off by default.** Not exercised yet: no flak fuse tick ran in Hoth Conquest (GL, 360-480 s;
  `fix: flak fuse ticks` never logged); needs a map with flak turrets (space/capital ships).
* **ai_pilot_missiles, 8003B854** (switch `8003B854`; helpers on `mathApproachf` 8001DBD8 at
  8003BC3C, `sub_80044F18` at 8003BCCC, `sub_80041CA8` at 8003BDE0). `CBFAIPilotState::AttackTick`
  takes its secondary-fire branch (8003BDD4: `sub_80041CA8(state, ship, 2)`, missiles or bombs) only
  if state+0x1C4 >= 5 (8003BCB4), and +0x1C4 only approaches weapon+0x164, below 5: Wii pilots never
  fire secondaries in an attack. Now a pilot that has not fired one for 45 s (15 s after it first
  attacks) sees +0x1C4 = 5 at that compare on one tick in 4; the game's other conditions (its random
  roll, its own secondary interval at state+0x238) still decide. The real value is put back before
  the primary path reads it and at the end of the tick. Behaviour change (360 parity), not a crash fix.
  **Status: off by default.** Not exercised yet: in Hoth Conquest runs no AI attack tick reached the
  compare (the `fix: pilot attack gates` diagnostic never logged), on or off; 0 secondaries both ways.
* **Tatooine crash (not fixed, seen once):** `guest write at 00000410`, lr 8022C710
  `CAnimTree::sub_8022C6EC+0x24` <- `CAnimTree::Load+0x2E4` <- `CChrAnimComponent::Serialise+0x1CC` <-
  `npc_brain_bf::vf05+0x38C` <- `driver_brain_bf::vf05` <- `CNPCProp::Serialise` <- ... <-
  `CGameModeComponent::SpawnCharacterFromDictionary+0x34` <- `SpawnPlayer+0x300` <- conquest
  `vf48` <- `CPlayerPersistantDataBF::Tick` <- `TickWorld`. `CAnimTree::Load` places sub-trees with a
  bump cursor at its buffer+0x20 (+0x70 each); the buffer base was 0, so an allocation for the tree
  failed (likely out of memory) and the constructor wrote at the cursor. Next: log the allocation
  that returned 0 when it happens again.

* **W1 grenade glow: not reproduced on the Wii code, no override.** projectile+0x64 is not an
  effect handle: `CTickingComponent_Projectile` setup stores `sub_803D1F8C(prop model)` there, a
  pointer into the model's glow slots (model+0xB8, 0x108 each). `CreateStims` (800EF5B8) only steps
  the blink (`sub_8029ED4C`) and sets that glow's colour (`sub_800F3FF4` -> `sub_803D2018/2170`); it
  spawns nothing. The particle `aw_bombblink01` exists on the disc (`particle_wi_v1/particles/bfx_cs_ferroda/`)
  but nothing spawned it by name in three Conquest matches where bots threw thermal detonators
  (`SWBF3_FXLOG=1` logs every effect spawned through `sub_800DEC24` with its caller; `gren_thermal`
  explosions appear, `aw_bombblink01` never). For reference, the game's own effect release is
  `sub_803D53A8(handle)` (as `CForceChokeComponentBF::SetInactive` uses it); it checks the handle's
  serial, so a stale handle is harmless.
* **W4 ai_pilot_lead: not reproduced, no override.** The lead is `sub_80044F18(weapon, target, out)`,
  called from `CBFAIPilotState::AttackTick` at 8003BCCC: it iterates aim = target pos + target vel x
  t, t = dist / (speed x height multipliers). A probe on Hoth logged the weapon component's speed
  (+0x28) as **800** m/s (+0x20 0.8, +0x24 2000) for every pilot, not 10000, so the lead is real there.
  Space or other ship classes were not checked.
* **W14 Dantooine guide: mod `mods/50-dantooine-guide`.** 9 words of
  `omv_v10/scripts/dantooine/story/dantooine_guide.omv` (big-endian, at 0x10 + 4 x index) so that the
  script deletes `obj3Trig` whether the lead villager lives or not. `build.py` refuses any file that
  is not the shipped one (size 3000, CRC-32 FE64DC8F, every old word). The bytecode was not decoded;
  checked only by the byte diff (12 bytes in 9 words), not in game (the mission is not scripted).
* Choke, jump-stab, pull-up, hero limit, other story fixes, flame, sprint, AI set: not done (below).

## Converted-map crashes (`mods/15-xbenjames-maps`)

`tools/convmap.sh` runs one map deterministically: the map's levelselect block is swapped into the
fixed Hoth planet slot (`XB_SWAP=hoth=<map>`, `build.py --levelselect-only`), a clean NAND is copied
for every attempt, and the fixed-time input script opens Instant Action on Hoth (`@-0.27,-0.42`) and
starts a match; 345 s, GL, minimised (`WIIKIT_NOFOCUS=1`), guards on.  A run that has not loaded the
map by 110 s is killed and retried (an intermittent host GPU-watchdog recovery can leave the frontend
on the wrong screen).  A pass is the map's `bg/<map>/` load, two `Averages have been reset` lines and
no fatal guest read or host violation; `SWBF3_FIXLOG=1` records the guard hits.  Build the run overlay and the
levelselect from the same pack upload: the newest Addon zips in `SWBF3_mods/xbenjames` (2026-12-06
23:21) make bf1_end1's setup 57,532 bytes, the older `swbf3pc_packs_v0.4.2` snapshot 57,528; use the
former.  A block from the older set against the newer overlay loads bf1_end1 and then reads NULL in
`CTickingComponent_MoveBg::Serialise`.  That is an asset mismatch, not a map crash.  Two game bugs that stock data never reaches:

* **space_spawn_guard, 8009B850** (switch `8009B850`, helper on 801E028C). bf1_rhn2, bf1_kam1, bf2_pol1,
  bf2_dag1 and bf1_end1 all crashed with `guest read at 00000000`, lr 8009BBE4
  `CInSpaceSpawnMgr::CreateVehicleInSpace+0x394`, from `CBFGameModeComponent` (8008F094) when the player
  spawned (the script's first spawn press, ~100 s). The command post has its vehicle-spawn flag
  (+0x1F0) set, so the game mode asks `CreateVehicleInSpace` for a vehicle; its template lookup
  (801E028C) finds none in these levels and returns NULL, and 8009BBE0 calls through it. The guard
  abandons the call at that NULL (nothing is created before it) with the game's own "no vehicle" result
  0 (as 8009BAD8 does for a class of -1); the player keeps the normal spawn. The C++ unwind restores
  the context saved at entry.
* **team_query_guard, 80046B0C** (switch `80046B0C`). bf1_tat1 crashed right after the match started
  (`guest read at 0000019A`, lr 80212618, `npc_gun_handling_component::sub_802125B4` from `CNPCMgr`).
  `sub_80046B0C(mgr, team, sphere)` returns NULL for a team above 1; the converted maps have a local
  team (logged: team 2). Eight of its ten callers test for NULL; `npc_gun_handling_component`
  (8021260C) and `CAIGrenadeReactState` (8001A198) do not. For those two the guard returns the game's
  static iterator (80754CA4) set up empty (its constructor's fields, count 0): no hits.
* bf2_fel1 did not hang here: 345 s, 10,389 frames, bots fighting (tickets falling).

| map | result (345 s, guards on) | fix log | notes |
|---|---|---|---|
| bf1_end1 | pass, 10,431 frames | space 5 | |
| bf1_kam1 | pass, 18,238 frames | space 5 | |
| bf1_rhn2 | pass, 15,977 frames | space 5 | attempt 1 stalled before the map load; retry passed |
| bf2_dag1 | pass, 16,698 frames | space 5 | |
| bf2_pol1 | pass, 13,443 frames | space 5 | attempt 1 stalled before the map load; retry passed |
| bf1_tat1 | pass, 16,210 frames | team 5 | one host GPU-watchdog recovery before the map load, survived |
| bf2_fel1 | pass, 10,389 frames | — | attempt 1 stalled before the map load; retry passed |

In the earlier lane's A/B (commit `f0bb6bd`; no log kept in `run_xb`), `--override 80046B0C=off` crashed
bf1_tat1 at match start (`guest read at 0000019A`); the guarded run above passes.  bf2_pol1 also needs the
route count-fit (commit `f0bb6bd`, in this build): without it a route chain reaches a node it cannot
handle at `sub_802BCCCC+0x90`.  No log in the seven passing runs has a fatal guest read or host
violation.  Logs:
`run_xb/convmap_<map>/log_<n>.txt`, summary `run_xb/convmap_summary.txt`; the mismatch evidence is
`run_xb/convmap_old_end1/log_1.txt`, `log_2.txt` and `build.log`.

The table is from the fixes build `606c2ac` (09:25).  A `wiiboot` built from the merged branch
(`6494e41`, generated code with the new hook slots, merged config) passes bf1_end1 for 345 s too:
17,168 frames, no fatal read or host violation
(`recomp_fixes/run_merge/_bisect/accept345_fixed.txt`).

Before that guard it stopped at ~120 s with `wiikit: host access violation`, five times in about
twenty runs of bf1_end1 (roughly one run in four, so a single pass proves little).  It is **not** one
of the four L1 hooks.  The first A/B was made with generated code that predates the new slots, so all four
reported `no hook slot` and were inert, and the fixes lane's `config/overrides.txt` omits the four
lines while an omitted override takes its default (on): those runs were all one configuration.
With the four hooks explicitly `=off` the binary passes, and with them on it has since passed 180 s
in eight consecutive runs (7,994 to 8,924 frames).

The fault was in the OpenGL backend's `draw()` (`src/render/video_gl.cpp`).  A draw's pieces are
copied into the persistent 64 MiB vertex-buffer mapping, whose four quarters are fenced in turn, but
the draw's size was never checked against a quarter: a draw whose piece counts sum past the quarter
ran off the mapping.  The crash report named it: `ucrtbase.dll` (the memcpy) called from the render
thread's `draw()`, writing to a reserved page, with no guest context on the thread.  The Vulkan
backend already dropped a draw that does not fit its ring quarter (`need > RING_Q`); GL now drops a
draw whose pieces do not fit one quarter, and stops the piece walk at the first piece that cannot
fit instead of reading on.  Such a draw overran the buffer before, so this is a bound, not a visual
change.  A one-line `host=` count in the `convmap.sh` summary separates these host faults from guest
reads.

To make this class of fault visible next time, `patches/wiikit-local.patch` now prints before
`rt_die`: the faulting host instruction (module and its offset), whether the access was a read, a
write or an execute, the faulting address's region and allocation, whether the thread had a guest
context, and then either the guest backtrace or the host call frames.  A frame is symbolized with
`addr2line -e wiiboot.exe -f -C 0x<offset + 0x140000000>`.  Reproduce one map from this worktree:

```sh
cd /c/Users/Support/Downloads/SWBF3_work/recomp_l4
RUN=/c/Users/Support/Downloads/SWBF3_work/recomp_fixes/run_xb \
EXE=/c/Users/Support/Downloads/SWBF3_work/recomp_fixes/build/cmake-gcc/wiiboot.exe \
SYMBOLS=/c/Users/Support/Downloads/SWBF3_work/recomp_fixes/build/recomp/symbols.tsv \
OVERRIDES=/c/Users/Support/Downloads/SWBF3_work/recomp_fixes/config/overrides.txt \
XB_PACKS=/c/Users/Support/Downloads/SWBF3_mods/xbenjames \
tools/convmap.sh bf1_end1 345 2
```

All 30 maps of the pack in turn (export the same RUN/EXE/SYMBOLS/OVERRIDES/XB_PACKS first; one at a
time internally, with a lock; a subset can be named after the two numbers, and the summary goes to
`$RUN/convmap_summary.txt`):

```sh
tools/convmap_all.sh 345 2                    # all 30
tools/convmap_all.sh 345 2 bf1_end1 bf2_mus1  # just these
```

## Bot-probe follow-ups

* The recorder now starts when 10 bots have labels (the match populating), not at boot.
* Position cross-check against the player: not done (the player's position address is not known
  yet). Instead a plausibility test on the 1 Hz track: of 992 bot-seconds with a position, median
  speed 0, p95 17 m/s, p99 160 m/s, max 1e33: the field is garbage for some bots (flying, dead).
  The reader now drops |coord| > 5000 and counts a jump of 40 m or more in a second as a respawn.
  Hoth after both filters: 11 bots, 521 bot-seconds, 35.5 % moving. Treat as indicative only.
