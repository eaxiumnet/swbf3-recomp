# Backlog from the SWBF3-PC 0.4.3 release notes

Source: the public release notes of [xbenjames/SWBF3-PC v0.4.3](https://github.com/xbenjames/SWBF3-PC/releases/tag/v0.4.3) (KadeFett's PC port), published 2026-12-06. Credit for finding these bugs goes to that project.

**Clean room.** This list comes from the release notes only. We don't download, decompile or copy that EXE. We find each function in the Wii DOL ourselves, then fix it as a native override with an on/off switch (`config/overrides.txt`), A/B tested with the harness.

Many of the bugs are in the Wii game itself, so our recomp has them too. Lane ownership is in brackets.

## Bugs in the Wii game (they apply to us)
| # | bug (from the notes) | lane |
|---|---|---|
| W1 | A thermal detonator's light blink leaves an effect alive for the rest of the match. After about 20 minutes there are hundreds, costing about 10% of each frame, and new effects stop showing. | perf / fixes |
| W2 | AI pilot obstacle dodge aims far outside the map (a maths slip in the Wii build), so pilots crash or fly off the map. | fixes |
| W3 | AI pilots don't pull up on attack dives, so they fly into the ground. | fixes |
| W4 | AI pilots don't lead their shots. The Wii build never lets them fire secondaries; the 360 build did, about once every 45 s. | fixes |
| W5 | Jump-stab sometimes freezes a hero in the stab pose for good. A missed landing or animation-end event causes it. | fixes |
| W6 | If the choking hero dies part-way through a force choke, the victim stays stuck in the choke pose until they roll. | fixes |
| W7 | Hero selection: a hero can switch straight into another, and you can get duplicate heroes. | fixes |
| W8 | Hero on foot keeps running in the direction held when the key was pressed, not the camera direction. | master (controls) |
| W9 | Diagonal movement is about 1.4× faster (no input normalisation). | master (controls) |
| W10 | Sprint drops for one frame whenever the feet leave the ground briefly, so it stutters on bumpy ground (worse at high fps). | fixes |
| W11 | Bots: target pick ignores nearer visible enemies when a crowd of their own side is in view; sight checks don't scale with the soldier count; one-way sight beyond 20 m; give up 2 s after losing sight; one engage range for every weapon. | fixes (bot probe first) |
| W12 | AI saber heroes deflect almost all incoming fire. | fixes |
| W13 | Story: on Tatooine, space kills made in a V-wing or ARC-170 don't count. On Coruscant, a dropship or gunship stopping a few metres short of its hover point stalls the level. | fixes (story) |
| W14 | Story: on the Prologue, a friendly-fire restart leaves you on the wrong team. On Dantooine, the level stalls if the lead villager dies. On Hoth, the data-bank bonus objective fails even when the banks are destroyed. | fixes (story) |
| W15 | Galactic Conquest: the winner of each battle moves again, where Battlefront II alternated turns. In the Galactic Civil War the first turn is random. | fixes |
| W16 | Matchmaking: MATCH SETTINGS reset after each match. | master |
| W17 | Animation: the soldiers' forward run snaps the right leg once a stride; backward and crouch cycles are out of phase. | later |

## Audio (they apply to us; audio lane)
| # | item |
|---|---|
| A1 | AX has 40 voices on the Wii. Allow 96 natively, with a switch to go back to 40. |
| A2 | 24 disc-stream slots. Engines, ambience and effects can fill all of them, so voice lines, music and cutscene audio drop. Reserve 6 slots for speech, music and cutscenes, and cap duplicate copies of the same engine sound at 4. |

## Rendering (renderer lane; check whether our GX path shows it)
| # | item |
|---|---|
| R1 | Starfighter engine flames freeze because the effect's visibility bounds don't follow the engine. Particle life is random by ±0.5 s, which makes the flame ragged. |
| R2 | Faceted shading in the shadows and AO on characters: the port works out facing per triangle, not from the smooth normals. Probably specific to the port's renderer. Check ours. |
| R3 | The map's square edge is visible on 9 open-ground planets. Thicken the fog toward the edge. |
| R4 | Idle-engine heat-haze sprites show as hard grey cards. Probably specific to the port. Check ours. |

## Probably specific to the port (check before working on them)
- Jetpack crash online with "indirect call to 7C7042A6" (null weapon). We have no online yet.
- HD pack hash collision for X2's head (`a_characters.hdpack`). Only matters once we load Dolphin packs. Use the per-texture skip list in the mods lane.

## Features worth matching
- GRAPHICS and DISPLAY option pages (FOV 70–120, FPS limit, V-sync, window mode, render scale).
- A version label in the main menu.
- The Xbox 360 scroll bar look.
- Soldier customisation offline.
- A main-thread core reservation on CPUs with SMT.
- A PGO build (perf lane: try `-fprofile-use` with a big-battle profile).

## Not adopting
- `discord_announce` (posts hosted games to a Discord server, on by default): we won't phone home.
