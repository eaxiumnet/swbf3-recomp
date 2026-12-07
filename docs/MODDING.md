# Modding swbf3-recomp

Mods replace files of the game's disc tree (`files/...`) with your own versions.
They live in `mods/` of this repository, one folder each, and are applied when
you make the run folder with `tools/setup_run.py`. The model is the one of
[swbes-recomp](https://github.com/Revgith/swbes-recomp) (`games/swbes/MODDING.md`):
a folder per mod, a `mod.ini`, and a `disc/` tree of replacement files.

**No game data is in this repository.** A mod folder holds a `mod.ini`, a build
script and small text tables (which string, which number). The script builds
`disc/` from *your* copy of the game, on your machine. `disc/` is git-ignored.

```
mods/
  10-prompt-fixes/
    mod.ini         name, author, version, description, on
    build.py        writes disc/ from the game's DATA folder (optional)
    disc/           replacement files, same paths as under DATA/files (git-ignored)
  local.ini         your on/off switches (git-ignored, optional)
```

## mod.ini

```ini
[mod]
name=My Mod
author=you
version=1.0
description=One line.
on=1
```

Every key is optional (`name` defaults to the folder name). `on=0` ships the mod
switched off; `on` is 1 when absent. To switch a mod without editing the repo,
write `mods/local.ini`:

```ini
[mods]
30-fog-distance=1
10-prompt-fixes=0
```

or pass `--enable NAME` / `--disable NAME` (the folder name) to `setup_run.py`.

## Replacing disc files

A file at `mods/<mod>/disc/<path>` is served instead of `files/<path>`, where
`<path>` is the game's own path, for example
`assets/bf/strings_wi_v12/english/strings_global.bs`. A file that is not on the
disc is added. The replacement may have **any size**: `tools/make_fst.py`
writes the size of the overlay file into the file table.

How it works: `tools/setup_run.py` (1) makes `RUN/extract` as before, (2) wipes
`RUN/extract/overlay`, (3) copies every enabled mod's `disc/` into
`RUN/extract/overlay/files` in folder-name order, (4) writes the file table
from `files/` plus the overlay. wiikit's disc layer (`patches/wiikit-local.patch`,
"overlay") opens an overlay file instead of the `files/` one. So:

* **Order:** mods apply in folder-name order and a later mod wins when two
  replace the same file. Prefix the folders (`10-`, `20-`, ...) to set it.
* **Re-run `setup_run.py` after any change** (new mod, switched on/off, rebuilt
  `disc/`). It is safe to re-run; a disabled mod leaves nothing behind. It never
  writes under the game folder (`extract/files` is a read-only junction to it).
* The game reads most files while loading, so a change shows on the next load.
* Check that a file is served: `WIIKIT_DISCLOG=1` prints `disc: extract/overlay/files/<path>`
  the first time wiiboot reads it.

```sh
py -3.13 tools/setup_run.py --data C:/Games/SWBF3_0112/DATA --run <work>/run              # enabled mods that are built
py -3.13 tools/setup_run.py --data ... --run ... --build                                  # first build the enabled mods that have no disc/
py -3.13 tools/setup_run.py --data ... --run ... --rebuild --enable 30-fog-distance       # rebuild every enabled mod
py -3.13 tools/setup_run.py --data ... --run ... --no-mods                                # vanilla
```

`--build` runs `build.py --data <DATA> --out mods/<mod>/disc` of each enabled
mod; a mod whose build fails is skipped with a message. Building needs the
tools below, found through environment variables.

## Tools the mods need (not in this repository)

| Mod needs | Where it comes from | How to point at it |
|---|---|---|
| Python 3.11+ | python.org | `sys.executable` runs the build scripts |
| numpy | `pip install numpy` | HD UI only |
| `FrdEmbeddedResCompiler.exe` + `FrdEmbeddedResDecompiler.exe` | community tool by rcases, from the SWBF3 modding community (Discord), packaged as `EmbeddedResCompiler_with_templates` | `FRD_RESCOMP=<folder holding both .exe files>` |
| `tex_xb_v7/misctex` (`.x2t` files) | your own copy of the Xbox 360 build (70217) of the game | `X360_MISCTEX=<...>/assets/bf/tex_xb_v7/misctex` |
| Battlefront II (2005) LVL folder | your own copy: `DATA/_LVL_PS2` of the PS2 disc or `_LVL_PC` of a PC install (`tools/convert/README.md`) | `SWBF2_LVL=<folder holding CORE.LVL and SIDE/>` |
| the converters `dsp`, `lvlsnd`, `odf` | `tools/convert` (Rust, `cargo build --release`; built on first use when cargo is installed) | `CONVERT_BIN=<folder>` (optional) |

The compiler and decompiler are Windows programs that turn the game's compiled
manager files (`*.war`) into editable `.res` text and back, using the game's
own `templates.war` as the library (`tools/frdres.py` drives them). They are
not redistributable by us, so they are never committed: get them from the
community, put them anywhere, set `FRD_RESCOMP`.

## The mods

`on` is the default state. What was tested: see "Results on our build".

| Folder | on | What | Needs |
|---|---|---|---|
| `10-prompt-fixes` | 1 | fixes a hint tag the game cannot resolve | nothing |
| `20-hd-ui` | 0 | 243 menu/HUD textures from the 360 build, capped at 256 px | numpy, `X360_MISCTEX` |
| `30-fog-distance` | 0 | pushes the Wii fog back on 6 maps | `FRD_RESCOMP` |
| `40-tree-lod` | 0 | Endor trees keep detailed models farther | `FRD_RESCOMP` |
| `60-bolt-range` | 0 | vehicle/turret bolts reach 400 m | `FRD_RESCOMP` |
| `70-bf2-menu-sound` | 0 | the menu select sound becomes Battlefront II's menu accept sound | `SWBF2_LVL` |
| `71-bf2-rifles` | 0 | the four infantry rifles take Battlefront II's rifle stats | `SWBF2_LVL`, `FRD_RESCOMP` |
| `72-es-sounds` | 0 | Elite Squadron (PSP) menu clicks and ground/space/hyperspace transition stings | `PSP_ES_DIR`, `FFMPEG` |
| `73-bf2-chatter-vo` | 0 | clone and droid "Spread out!" chatter becomes Battlefront II's "Take cover!" lines, subtitles too | `SWBF2_LVL` |
| `90-example-string` | 0 | template: one changed string | nothing |

### 10-prompt-fixes

The strings of the shipped disc are the Wii originals: hints carry tags like
`[weaponFire]` that the Wii build draws as the button's icon, and the Remote +
Nunchuk emulation gives it the same buttons. The PC port's fixes (mouse wording
such as "Move the mouse to Turn", "Left Click" for fire tags, "Hold [vehicleBail]")
were made for a mouse and keyboard and would be **wrong** here, so they were not
ported. What was checked: every `[tag]` in the English tables against the game's
action names (`templates.war`, `main.dol`). One tag is undefined: `[primaryFire]`
in the Tatooine training's Rancor hint (the other hint of the same fight uses
`[secondaryFire]`); the mod makes it `[weaponFire]`. `edits.tsv` holds the change
(file, key, new text); add rows for more. `tools/bs_strings.py` reads and edits the
string tables (`dump`, `set`, `build`; run it with no arguments for the usage).

### 20-hd-ui

`tools/x2t_to_wit.py` converts the 360 build's UI textures to the Wii `.wit`
format at the 360's resolution, for every UI texture whose 360 art matches the
Wii art (a correlation test; it keeps the Wii texture class and skips art that
differs). The mod builds it with a **256 px cap** (243 files, 3.4 MB).

Why 256: on our build memory is tight during a level load. Tested on Kashyyyk Instant Action
loads: the full set capped at 1024 (273 files, 15 MB) crashed the level load 4 of 4 times (the
first one inspected: a NULL write in `hkPoolMemory`, i.e. a failed allocation), the 512 cap (8.4 MB)
crashed it 1 of 1 (NULL write in `CAnimTree::Load`), the 256 cap loaded and played (2 of 2). The same
map without the mod loaded (2 of 2). Memory exhaustion is the likely cause, not a measured one. `HD_UI_MAX_SIDE=512` (or `--max-side`)
overrides the cap if you want to try it with more memory (`WIIKIT_MEM2_SIZE`,
`docs/upstream_wiikit.md` item 3). GX also limits a texture to 1024 x 1024
(10-bit size fields), so no output is ever larger than that.

The five textures over 1 MB that broke the logo on the PC executable
(`bf_logo_alpha`, `title_screen_widescreen`, `map_coruscant_bg`, `cruiser_interior_map`,
`sniper_reticule`): `bf_logo_alpha` at 640x360 (the 360's 1280x720 halved to fit GX),
tested on its own beside the 256 set, **draws correctly on the title screen** here.
`title_screen_widescreen` is 960x540 already (the 360's 1920x1080 does not fit GX) and is left
alone. The other three are 256/512-px textures that the 256 cap leaves unchanged.

### 30-fog-distance

`scene_descriptors.war` holds one block per sky/map with the Wii's fixed-function
fog (`Wii_fogFar`, metres). Hoth 400, Dantooine 400, Dathomir 300, Kashyyyk 700,
Mustafar and Yavin 1000 hide the world early; the mod sets them to 1200, 1200,
900, 1600, 2400, 2400. Other maps are untouched. Only those lines change.

### 40-tree-lod

`detailgeommgr.war` lists the LOD switch distances of the trees, bushes and rocks.
Endor's trees switch to a cruder model at 50 / 150 m (big) and 70 m (mid, small);
the 360 build keeps them to 200 / 500 and 100 m. The mod uses the 360's numbers
(4 values). The game reads this file from `data/bf/mgrsetup/` (make_fst
aliases it from `gendata/`), so the mod's `disc/` has it there.

### 60-bolt-range

12 vehicle and turret guns (AT-TE, AT-ST, AT-AT, AAT, Republic hover tank, chain
and infantry turrets, Hoth laser turret, ...) shoot bolts that expire after 56 to 300 m
and vanish mid-air. The mod raises `bulletExpireTime` (never the speed) so that
speed x lifetime is 400 m, in `guninfomgr.war`; inherited values come from
`templates.war`. A gameplay change, so it is off by default. `build.py` writes the 12 changes as
`res_edits.tsv` rows (composable edits, below). `--range` changes the 400 (run it by hand: `FRD_RESCOMP=... python -I mods/60-bolt-range/build.py --data ... --out ... --range 300`).

### 90-example-string

A 20-line template: reads a string table from DATA, changes one string, writes
it to `disc/`. It changes the main menu hint to a longer text, which also proves
that a replacement of a different size works.

### 72-es-sounds

From Star Wars Battlefront: Elite Squadron (PSP, 2009), your own copy (`PSP_ES_DIR` = the extracted
`PSP_GAME/USRDIR`; an ffmpeg >= 4 for ATRAC3+, `FFMPEG`). `mapping.tsv`:

* menu: ES `ui_navigation` -> `hud/gui_updown` (cursor move), `ui_fail` -> `hud/gui_barred`,
  `ui_cancel` -> `hud/gui_back` (VAG effects from `SOUNDS/GMSND.ASR`, 11,025 Hz, encoded at 32 kHz).
  `gui_select` is left to `70-bf2-menu-sound`.
* transitions (`SOUNDS/STREAMS/*.AT3`, stereo 44.1 kHz, averaged to mono 32 kHz): G2S (ground to
  space) on the four `atmosphere_transition/ship_exit_*`, S2G on the four `ship_reentry_*_end`
  (the `*_loop` files are kept: a sting in a loop slot would repeat through the reentry), S2H on
  the four `hyperspace/*_into*`, H2S on the three `*_outof*`. The ES stings run 6.1 s (S2H/H2S)
  to 7.5 s (G2S/S2G) against 2 to 6 s originals; whether the game cuts them short is untested.

`--only sfx` or `--only stream` (by hand) builds one half.

### 73-bf2-chatter-vo

The voice-line pipeline (`tools/convert/docs/voice_lines.md`, `scripts/voice_line.py`) on the
grenade warning "Spread out!" of two speakers (`lines.tsv`):

* clone trooper `english/mpl_122_clntr.dsp`: on this disc the shared placeholder recording
  ("This is a blank placeholder sound"; 2,994 English files are that recording, 879 of the 1,034
  clone trooper lines). It becomes BF2's clone `rep1_inf_chatter_grenade__5` ("Take cover!"),
  matched to the loudness of three real clone lines (the placeholder's level means nothing).
* battle droid `mpl_122_drdtr.dsp` (a real recording): BF2's droid `cis1_inf_chatter_grenade__2`
  ("Take cover!"), matched to the original's loudness (limited by the peak: 4 dB quieter).

Both subtitles (`STR_SPEECH_MPL_122_CLNTR`, `_DRDTR`) become "Take cover!". It writes the whole
`strings_global.bs`, as `90-example-string` does: with both on, the later folder (90) wins and
73's subtitles are lost.

### 70-bf2-menu-sound and 71-bf2-rifles

Ports from Star Wars Battlefront II (2005), built by the converters in `tools/convert`
from your own BF2 copy (`tools/convert/README.md`). 70 pulls `shell_menu_accept` out of
BF2's `CORE.LVL` sound bank and encodes it as `hud/gui_select.dsp` with that file's rate,
loop flag and padding. 71 maps BF2's rifleman rifles (damage, ShotDelay, RoundsPerClip,
bolt Velocity and LifeSpan; damage scaled from BF2's 400-health trooper to SWBF3's
`soldier_healthcomponent` fullhealth) onto `bfdc15BR`, `bfE5Blaster`, `bfE11BR`, `bfa280BR`
in `guninfomgr.war` (`mapping.json`); the `_up` upgrades keep SWBF3's values. BF2's damage
falloff over the bolt's flight (80 to 50 for the rifle) is not mapped. 71 and `60-bolt-range`
both edit `guninfomgr.war` and **stack** (composable edits, below): 60 changes 12 vehicle and
turret guns' `bulletExpireTime`, 71 four infantry rifles; with both on, the run gets one file with
all 36 edits.

## Writing a mod

1. `mods/NN-name/mod.ini`.
2. Either put the files in `mods/NN-name/disc/<game path>` yourself (a small
   file you made), or write `build.py` that makes them from `--data` (the
   game's DATA folder) into `--out` (the mod's `disc/`). Never commit a file
   that came from the game; commit the script and the tables it reads.
3. `py -3.13 tools/setup_run.py --data ... --run ... --enable NN-name --build`,
   then run wiiboot (`tools/play.sh`) with `WIIKIT_DISCLOG=1` and look for
   `disc: extract/overlay/files/<your path>`.

### Composable `.res` edits (`res_edits.tsv`)

Mods that change a manager or template `.res` should not ship the whole compiled file: two such
mods would replace each other's file. Instead `build.py` writes `mods/NN-name/res_edits.tsv`
(git-ignored, made from your data), one field edit per row, tab-separated:

```
war	instance	block	field	value	note
data/bf/mgrsetup/guninfomgr.war	bfdc15BR	fireInfo	bulletDamage	0.32f	BF2 rifle
data/bf/mgrsetup/guninfomgr.war	bfAATBlaster	fireInfo	bulletExpireTime	1.6f	bolt range 400 m
```

* `war`: the file's path under `assets/bf/embed_wi_v4`.
* `instance`: the name in the block header `<kind> <instance>` (`default_blaster bfdc15BR`).
* `block`: the sub-block (`fireInfo`, `fireInfoSecondary`), or `.` for the instance block itself.
* `field`, `value`: the line `field = value`. An existing line of that field at that level is
  replaced; otherwise the line is added and overrides the value inherited from the template.
  A missing sub-block is created.

`tools/setup_run.py` (after the `disc/` overlays) collects the rows of every enabled mod in
folder order, decompiles each file once, applies the rows (on the same field a later folder
wins, and the log says so), compiles once into the overlay, then decompiles that result again
and **stops** if any line other than an edited field changed. So `setup_run.py` needs
`FRD_RESCOMP` whenever an enabled mod has an `res_edits.tsv`. The code is `tools/res_edits.py`
(`python tools/res_edits.py` runs its self-test). Examples: `60-bolt-range/build.py` (computes
values from the decompiled text and diffs them into rows), `71-bf2-rifles/build.py` (rows from
`odf map`).

If you must ship a whole `.res` file instead (a structural change rows cannot express):
`Rescomp.decompile(war)` gives the text, you edit it, `Rescomp.compile(war, res, out)`
writes the `.war` into `disc/`. Keep the edit small and check it by decompiling the result
and diffing. Such a mod does not stack: edits of other mods to the same file are applied on
top of the shipped one, and setup_run prints a warning.

## Results on our build

Tested with wiiboot (a copy of the 2026-12-06 build), scripted input like the repository's smoke script (`tools/play.sh`, `SWBF3_SCRIPT`)
(boot, profile "A", Play, Arcade, Instant Action, a planet picked with the pointer, a match),
`WIIKIT_DISCLOG=1`. Screenshots are kept outside git. "Served" means the log shows
`disc: extract/overlay/files/<path>`.

| Mod | Result |
|---|---|
| overlay + FST sizes | works: a replacement of another size (`90-example-string`, the main-menu hint 31 bytes longer) is read in full and drawn |
| `10-prompt-fixes` | built, string file served on every boot; the training level itself was **not** played, so the Rancor hint is unverified in game |
| `20-hd-ui` | 256 cap: title, menus, Instant Action map list, spawn menu and HUD draw, match loads (Kashyyyk, 2 of 2 reached); 512 and 1024 caps crash the level load (memory, above); the 640x360 logo draws |
| `30-fog-distance`, `40-tree-lod`, `60-bolt-range` | built; decompile-diff shows only the intended lines; served; Kashyyyk match loads and runs with all three. **No visual or in-play A/B was captured**: the scripted spawn looks at a hangar ceiling, so fog, tree LOD (Endor) and bolt range (needs a vehicle) are unverified |
| `70-bf2-menu-sound` | (wiiboot of 2026-12-07, master with local changes) built from the BF2 PS2 disc; served; **plays**: an `WIIKIT_AXTRACE` run of the menu walk shows AX voice output equal, 4 samples at a time, to the new file's own decode at every menu A press (540 voice frames, `tools/convert/scripts/ax_match.py`), and the original sound nowhere |
| `71-bf2-rifles` | (same build) built from the BF2 PS2 disc; decompile-diff shows only the 24 mapped lines; served; Instant Action match loads and plays with 70 and 71 on, no fatal log lines. Damage/rate in combat not measured |
| `60-bolt-range` + `71-bf2-rifles` (composable edits) | setup_run applies 36 rows (12 + 24) to one `guninfomgr.war`: 45 changed lines after the compile round trip, none outside the edited fields; served with 70 on; Mustafar Instant Action loaded and played in 1 of 2 runs, the other died loading a capital-ship prop (`CCapitalShipProp::Serialise`, a NULL read), which reads no `guninfomgr` data; not seen without the mods but not ruled out either |
| `72-es-sounds` | built from the ES ISO's files; the 3 menu sounds served; **plays**: with `WIIKIT_AXTRACE`, `ax_match.py --min-amp 1024` finds the new `gui_updown` (126 voice frames, at the DOWN presses) and `gui_barred` (546), the originals nowhere; `gui_back` not triggered by the walk. The 15 transition stings are built and encoded but **not verified**: no scripted run reaches a ship leaving or entering atmosphere or a hyperspace jump, and none of those files was read from disc |
| `73-bf2-chatter-vo` | built from the BF2 PS2 disc; both lines and `strings_global.bs` served; **plays**: on a Bespin Instant Action match `ax_match.py --min-amp 1024` finds the new clone line (1,078 voice frames, several times from 161 s) and droid line (2,680, from 141 s) and the original droid line nowhere (the placeholder recording also shows, later, because 2,994 lines share it). Chatter is chance: 1 of 11 scripted matches (era and side vary) read these lines. The subtitle on screen was not checked |

Known problems of the base build that you will meet while testing (not caused by mods):

* **A menu stall**: about half of the scripted runs, with or without mods, stop rendering
  right after Arcade is picked, always after the same 902nd disc read
  (`textures/3d517703.wit`), the main loop frozen. Retry the run.
* **Some hint icons draw as nothing**: the hero offer ("Play as Darth Vader?" / "[holocronSwitcherOn] to accept 4",
  `STR_HEROSELECT_BUTTONPROMPT`; the 4 is a countdown, %1) shows a blank where the button icon should be.
  The tag is defined in `templates.war`, so this is the game's icon drawing on our build, not a string error;
  a string mod cannot fix it. Whether every in-match tag draws blank (so that the `[weaponFire]` swap of
  `10-prompt-fixes` would also show nothing) is not tested: only this one hint was seen.
* A level load can still die in a Havok allocation (NULL write) when memory is short; see 20-hd-ui.

## What is not modded here

Textures by hash (Dolphin-style HD packs) have no mod folder yet: that needs a
renderer feature (DESIGN.md, "Renderer option"). `.pak` archives are not in
the unpacked tree.
