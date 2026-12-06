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
* **W1 grenade glow.** On the Wii the blink is not spawned in `CreateStims` (800EF5B8): that function
  only steps the blink cycle (`sub_8029ED4C`) and sets the glow colour on the effect handle held at
  projectile+0x64 (`sub_800F3FF4`). The handle is created elsewhere (the projectile's setup, via
  `sub_800DEC24`) and the release call is still unidentified, so no override yet.
* Choke, jump-stab, pilot sidestep/pull-up/lead, hero limit, story fixes, flame, sprint, AI set: not started.

## Bot-probe follow-ups

* The recorder now starts when 10 bots have labels (the match populating), not at boot.
* Position cross-check against the player: not done (the player's position address is not known
  yet). Instead a plausibility test on the 1 Hz track: of 992 bot-seconds with a position, median
  speed 0, p95 17 m/s, p99 160 m/s, max 1e33: the field is garbage for some bots (flying, dead).
  The reader now drops |coord| > 5000 and counts a jump of 40 m or more in a second as a respawn.
  Hoth after both filters: 11 bots, 521 bot-seconds, 35.5 % moving. Treat as indicative only.
