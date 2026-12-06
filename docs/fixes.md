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
