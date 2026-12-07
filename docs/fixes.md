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
    on, one off) are the same: a null effect template in `CExplosionMgr::NewExplosion` (802E0E48 ->
    `sub_800F66F8`, an explosion whose effect index has no template), so not this override; open.
    Tatooine once hit a guest write in `CAnimTree::Load` during a player spawn (fix on), not seen again.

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

## Bot-probe follow-ups

* The recorder now starts when 10 bots have labels (the match populating), not at boot.
* Position cross-check against the player: not done (the player's position address is not known
  yet). Instead a plausibility test on the 1 Hz track: of 992 bot-seconds with a position, median
  speed 0, p95 17 m/s, p99 160 m/s, max 1e33: the field is garbage for some bots (flying, dead).
  The reader now drops |coord| > 5000 and counts a jump of 40 m or more in a second as a respawn.
  Hoth after both filters: 11 bots, 521 bot-seconds, 35.5 % moving. Treat as indicative only.
