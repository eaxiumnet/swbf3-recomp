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
| `15-xbenjames-maps` | 0 | 30 SWBF1/SWBF2 maps in Instant Action (swap into planet slots) | `XB_PACKS`, 256 MiB MEM2 build |
| `20-hd-ui` | 0 | 273 menu/HUD textures from the 360 build, up to 1024 px | numpy, `X360_MISCTEX`, 256 MiB MEM2 build |
| `25-muted-blank-sounds` | 0 | 2,994 placeholder voice cues made silent | `ZAUGG_MODS` |
| `30-fog-distance` | 0 | pushes the Wii fog back on 6 maps | `FRD_RESCOMP` |
| `35-mustafar-water-fix` | 0 | removes the broken Mustafar water effect | `ZAUGG_MODS` |
| `36-cloth-fix` | 0 | cloth of X1, Dooku, Lando; cutscene starfields | `ZAUGG_MODS`, `FRD_RESCOMP` |
| `40-tree-lod` | 0 | Endor trees keep detailed models farther | `FRD_RESCOMP` |
| `50-hd-ui-dolphin` | 0 | Dolphin HD PNG packs (UI, minimaps, health bars) matched to your textures by hash | numpy, Pillow, `ZAUGG_MODS` |
| `55-music-clone-vo` | 0 | music on 15 maps, clone voice lines | `ZAUGG_MODS`, `FRD_RESCOMP` |
| `60-bolt-range` | 0 | vehicle/turret bolts reach 400 m | `FRD_RESCOMP` |
| `70-bf2-menu-sound` | 0 | the menu select sound becomes Battlefront II's menu accept sound | `SWBF2_LVL` |
| `71-bf2-rifles` | 0 | the four infantry rifles take Battlefront II's rifle stats | `SWBF2_LVL`, `FRD_RESCOMP` |
| `72-es-sounds` | 0 | Elite Squadron (PSP) menu clicks and ground/space/hyperspace transition stings | `PSP_ES_DIR`, `FFMPEG` |
| `73-bf2-chatter-vo` | 0 | clone and droid "Spread out!" chatter becomes Battlefront II's "Take cover!" lines, subtitles too | `SWBF2_LVL` |
| `74-vo-fill` | 0 | placeholder voice lines filled from Battlefront II (loudness-matched), the rest muted, subtitles set to the BF2 words | `SWBF2_LVL` |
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
`[secondaryFire]`); the mod makes it `[weaponFire]`. `string_edits.tsv` holds the change
(file, key, new text; composable string edits, below); add rows for more. `tools/bs_strings.py` reads and edits the
string tables (`dump`, `set`, `build`; run it with no arguments for the usage).

### 20-hd-ui

`tools/x2t_to_wit.py` converts the 360 build's UI textures to the Wii `.wit`
format at the 360's resolution, for every UI texture whose 360 art matches the
Wii art (a correlation test; it keeps the Wii texture class and skips art that
differs). The mod builds it with a **1024 px cap** (the GX limit; 273 files, 15 MB).

Memory: with the old 64 MiB MEM2 the 1024 and 512 sets crashed the level load (4 of 4 and 1 of 1: NULL writes
in `hkPoolMemory` / `CAnimTree::Load`), so the mod used a 256 px cap. After the move to a 256 MiB MEM2 the
caps were re-tested with a scripted Hoth Instant Action match (menus, spawn menu, a few minutes of play, no
other mod): the 1024 set loaded and ran with no fatal and no `memAlloc` failure (result table below), so
1024 is the default now. `HD_UI_MAX_SIDE=512` (or `--max-side`) lowers it. On a build with less MEM2 use 256.
GX also limits a texture to 1024 x 1024 (10-bit size fields), so no output is ever larger than that.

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

### 15-xbenjames-maps

Installs the 30 Battlefront 1 / 2 maps that KadeFett (xbenjames) converted to the Wii format for the PC
port, from **your own download** of the SWBF3-PC "packs" release (`Addon-*.zip`, GitHub
`xbenjames/SWBF3-PC`, see "Where the packs come from"). Nothing of it is in this repository: `build.py`
reads the zips, copies the 1,504 `Addon/` files (maps, level data, textures, sounds) into `disc/`,
writes the map names and spawn-post names (203 strings) as `string_edits.tsv` rows for the English
`strings_global.bs` (they stack with other mods' string edits), and builds
`data/bf/levelselect.res` from **your** stock file plus the pack's 30 level blocks.

How a map becomes selectable. The Instant Action planet grid is a fixed set of entries of
`levelselect.res` and has no way to list a new one (a new block with the right flags is read, but nothing
shows it). So the mod **swaps** a stock planet entry for a pack map: the entry keeps its name and place and
its block is replaced by the pack map's. `mods/15-xbenjames-maps/swap.ini` is the default set:

    tatooine=bf1_tat2  hoth=bf1_hot1  endor=bf1_end1  bespin=bf1_bes2  yavin=bf1_yav1
    kashyyyk=bf1_kas2  dantooine=bf1_nab1  dathomir=bf1_rhn1  mustafar=bf2_mus1  coruscant=bf2_cor1
    cato=bf2_nab2  desolation=bf2_geo1  deathstar_conquest=bf2_dea1  star_destroyer_conquest=bf2_tan1
    invisible_hand=bf2_pol1

Pick "Hoth" in Instant Action and Battlefront 1's Hoth starts. Edit `swap.ini`, or set
`XB_SWAP="hoth=bf1_geo1,..."`, to choose other pairs; all 30 blocks stay in the file (flags
`|k_lsLocal|k_lsNetworked` added). The file is padded to 65,536 bytes so a later same-size rewrite stays valid.
`build.py --only <map>` and `--levelselect-only` rebuild part of it.

These maps are far bigger than the stock ones (`ob.war` 2 to 35 MB against at most 1.3 MB): on the old 64 MiB
MEM2 build the background allocation failed (`bg.c:354`); with the 256 MiB MEM2 they load. Per-map results:

| Map | Status |
|---|---|
| `bf1_bes1` | loads and runs for the whole test, no crash; bots not judged |
| `bf1_bes2` | loads and runs for the whole test, no crash; bots not judged |
| `bf1_end1` | crashes (guest read outside memory) |
| `bf1_geo1` | loads, bots fight (ticket counters rise), no crash |
| `bf1_hot1` | loads, bots fight (ticket counters rise), no crash |
| `bf1_kam1` | loads, crashes in the match (NULL read, ~2 min in) |
| `bf1_kas1` | loads and runs for the whole test, no crash; bots not judged |
| `bf1_kas2` | loads and runs for the whole test, no crash; bots not judged |
| `bf1_nab1` | loads and runs for the whole test, no crash; bots not judged |
| `bf1_nab2` | did not reach the level in the run (menu stall, 2 tries): untested |
| `bf1_rhn1` | loads and runs for the whole test, no crash; bots not judged |
| `bf1_rhn2` | loads, crashes in the match (NULL read, ~2 min in) |
| `bf1_tat1` | crashes while loading (read at 0x19A) |
| `bf1_tat2` | loads, bots fight (ticket counters rise), no crash |
| `bf1_yav1` | loads and runs for the whole test, no crash; bots not judged |
| `bf1_yav2` | loads, bots fight (ticket counters rise), no crash |
| `bf2_cor1` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_dag1` | crashes (guest read outside memory) |
| `bf2_dea1` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_fel1` | loads; the run hung before finishing (no fatal): unverified |
| `bf2_geo1` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_kam1` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_kas2` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_mus1` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_myg1` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_nab2` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_pol1` | loads, crashes in the match (NULL read, ~2 min in) |
| `bf2_tan1` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_tat3` | loads and runs for the whole test, no crash; bots not judged |
| `bf2_uta1` | loads and runs for the whole test, no crash; bots not judged |

Test: Instant Action through the swap, a scripted match of about 130 s per map, minimised window, own exe copy (256 MiB MEM2), one retry after a menu stall. "Bots fight" means the ticket counters of the montage frames rise (screenshots kept outside git). Not every map's bots were judged. The crashes are in the converted level data or the engine, not in the mod's installer; we did not debug them.


### 25-muted-blank-sounds

2,994 `.dsp` voice cues in the English sound set that the game has no real line for play a robot noise on
the Wii build. The pack replaces them with silent files of the same name. `build.py` copies a file only if the
same name exists in your DATA (all 2,994 did). Credit: Willco710 (choice of files), Major Murphy (script
help).

### 35-mustafar-water-fix

Replaces `ob.war` and `rdata.war` of Mustafar's background (`bg/mus/mus_bg`) with the fixed pair
from the pack. The build checks that the file sizes equal the stock sizes (only 1 and 1,342 bytes differ).
The author is not named in the pack (Free Radical Archive).

### 36-cloth-fix

Fixes the cloth of X1, Count Dooku and Lando: 32 binary `.war` model files are copied, and `abmmgr.res`
plus seven cutscene timelines (`cs*.res`) are **merged** into your own decompile (a three-way merge of
your stock text, the text of earlier mods, and the pack's). The manager change is
`maxPrograms` 122 to 188 and `maxProgramsWii` 64 to 188, which costs memory. Credit: Clonetrooper163.

### 50-hd-ui-dolphin

Reads three **Dolphin custom-texture packs** (`HD_user_interface.zip`, `r904_fixed_minimaps.zip`,
`..._faithful_hpbars_v2.zip`) and writes Wii `.wit` textures. A Dolphin PNG is named
`tex1_<w>x<h>_[m_]<xxh64>_<fmt>.png`: the hash is XXH64 of the **base-level bytes of the original texture**
(format 14 = CMPR). The `.wit` files of the disc hold the same bytes, so `tools/dolphin_png.py` hashes every
CMPR `.wit` of the matching size once (two planes for a texture with alpha), finds the file each PNG
replaces, and writes the PNG into it (`tools/x2t_to_wit.py` encodes it) at the PNG's size, halved down to the
cap if needed, keeping the original's class and mip count. Result on the three packs: 282 of 292 PNGs matched
a file of the Wii game and 221 textures were written (several PNGs hit the same file). Three small `poi_*` bar textures do not
parse and are skipped. XXH64 uses the `xxhash` package if installed, else a pure Python version (about 2
minutes for the full index). Dolphin's textures are the same ones the 360 mod `20-hd-ui` covers in part:
enable only one of the two, or the later number (50) wins file by file.

Not built: the **Dynamic Input** glyph pack. It is an atlas of controller glyphs
(`UniversalDIT_flat.json` holds the rectangles) that Dolphin draws in place of the Wii button images; using it
needs a table "Wii button image -> Xbox glyph" that nobody has written, and `padbuttons.wit` (the hash
verified by hand) is the texture it would go into.

### 55-music-clone-vo

Merges `sound.res` and `radiochattermgr.res`, and the level file of 15 maps (`setup/<map>/<map>.res`),
from `Music_and_Clone_VO.zip` into your own decompile and compiles them: music for Conquest, Hunt and
Heroes vs Villains and clone voice lines in the combat, spotted and grenade lists. 17 wars built.
A recompiled level `.war` loses the shipped "Preload Entries" block; `--no-levels` leaves the 15 level
files out (the sound manager parts only). Credit: unknown (ask the Free Radical Archive Discord).

### Restored vehicles and melee classes (not built)

These two packs ship whole decompiled `templates.res` pieces (units, vehicles, weapons). Our decompile
is one 224,000-line `templates.res` and the `EmbeddedResCompiler_with_templates` package does not ship
the template source tree the packs were built against, so a clean merge is not possible. The parts
that live in managers (`hudmgr`, `guninfomgr`, vehicle descriptions) would be possible, but without the
units they do nothing. Left for the owner of the template source.

### 90-example-string

The smallest string mod: `mod.ini` and a one-row `string_edits.tsv` that changes the main menu
hint to a longer text (which also proves that a replacement of a different size works).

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

Both subtitles (`STR_SPEECH_MPL_122_CLNTR`, `_DRDTR`) become "Take cover!" (`string_edits.tsv`
rows, so they stack with other string mods). With `25-muted-blank-sounds` on as well, 73 (the later folder) keeps its
clone line; the other placeholders stay silent.

### 74-vo-fill

The placeholder voice lines of the English set, filled from Battlefront II (2005) in bulk
(`tools/convert/data/vo_fill.tsv`, `scripts/vo_fill_table.py`, `build.py` of the mod):

* The table lists every placeholder line as `fill` (a BF2 sample and its words) or `mute`.
  A line is matched by meaning and faction (from its name and the unit type that speaks it),
  never by the placeholder's own audio: all 2,994 share one recording.
* `build.py` extracts only the needed BF2 samples from your `SOUND/*.LVL`
  (`lvlsnd --only-list`), matches each to the loudness of real lines of the same speaker,
  encodes it like the target `.dsp`, and writes the subtitle rows to `string_edits.tsv`
  (composable, like 73).
* Every other placeholder is muted, as `25-muted-blank-sounds` does; a line that is not the
  placeholder on your copy is left alone.
* Needs `SWBF2_LVL` (your BF2 data folder). Status: built, not played yet.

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

### Composable string edits (`string_edits.tsv`)

String mods do not ship whole `strings_*.bs` tables either (two would replace each other). A mod lists
its changes in `mods/NN-name/string_edits.tsv`, tab-separated, either committed (fixed text, as in
`10-prompt-fixes` and `90-example-string`) or written by `build.py` (git-ignored; a mod with a
`build.py` gets the file deleted before each build, so it must write it):

```
file	key	text
strings_global.bs	STR_HINT_PLAY	Start playing Battlefront III. (this line comes from a mod)
strings_global.bs	0xaac37a92	Take cover!
```

`file` is a table in `strings_wi_v12/english`, `key` a `STR_` id, `0x` hash or entry index; a key
the table lacks is added. Text escapes: `
`, `	`, `\`. `setup_run.py` collects every enabled
mod's rows in folder order (a later mod wins on the same key; the log says so) and writes each
table once into the overlay, on top of a whole table an enabled mod's `disc/` ships, if any.
Code: `tools/string_edits.py` (`python tools/string_edits.py <DATA>` runs its self-test).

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
`Rescomp.decompile(war, stack=True)` gives the text as the earlier enabled mods' `disc/` left it
(`MODS_PREV_DISC`), you edit it, `Rescomp.compile(war, res, out)` writes the `.war` into `disc/`.
Keep the edit small and check it by decompiling the result and diffing. `res_edits.tsv` rows of
any enabled mod are then applied on top of the last such file (setup_run says so).

## Results on our build

Tested with wiiboot (a copy of the 2026-12-06 build), scripted input like the repository's smoke script (`tools/play.sh`, `SWBF3_SCRIPT`)
(boot, profile "A", Play, Arcade, Instant Action, a planet picked with the pointer, a match),
`WIIKIT_DISCLOG=1`. Screenshots are kept outside git. "Served" means the log shows
`disc: extract/overlay/files/<path>`.

| Mod | Result |
|---|---|
| overlay + FST sizes | works: a replacement of another size (`90-example-string`, the main-menu hint 31 bytes longer) is read in full and drawn |
| `10-prompt-fixes` | built, string file served on every boot; the training level itself was **not** played, so the Rancor hint is unverified in game |
| `20-hd-ui` | 1024 cap on the 256 MiB MEM2 build: Hoth match loads and runs (x360 set at 1024 and 512, Dolphin set at 1024 and 512: 4 of 4, no fatal, no allocation failure); on the old 64 MiB build only 256 worked; the 640x360 logo draws |
| `15-xbenjames-maps` | 31 map runs, see the map table; 23 load and run, 6 crash, 2 not concluded |
| `25`, `35`, `36`, `50`, `55` | built from your packs and served (overlay reads in the log); 55 on Hoth with 25, 35, 36, 50 loads and plays with sound (142 of 174 s); the visual effect of 35, 36 and 50 was not compared before/after |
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

## Where the packs come from

The mods above read files you download yourself; nothing of them is committed. The folder is set with an
environment variable and the zip is found by name below it.

| Variable | What | Source |
|---|---|---|
| `FRD_RESCOMP` | `FrdEmbeddedResCompiler.exe` + `FrdEmbeddedResDecompiler.exe` | rcases, SWBF3 modding community |
| `X360_MISCTEX` | `tex_xb_v7/misctex` | your own Xbox 360 copy |
| `ZAUGG_MODS` | the Zaugg zips (`Muted_Blank_Sounds`, `mustafar_water_fix`, `r911_cloth_fix`, `HD_user_interface`, `r904_fixed_minimaps`, `_faithful_hpbars_v2`, `Music_and_Clone_VO`) | Free Radical Archive mod manifest of MichaelZaugg, `https://starwars.thinggoeserror.net/manifest.json` |
| `XB_PACKS` | `Addon-*.zip` (the newest of each part) | `xbenjames/SWBF3-PC` releases |
| `XB_SWAP` | optional, planet=map pairs | see 15-xbenjames-maps |
| `HD_UI_MAX_SIDE`, `HD_MAX_SIDE` | texture size caps | default 1024 |

## The main.dol data patch (not applied here)

The map pack's `main.dol` differs from the stock DOL in 53 bytes. We never swap the DOL. For the native
overrides: a halfword at VA `0x80662FB6` changes `0DEC` to `1494` (the word at `0x80662FB4` goes from
`0x80080DEC` to `0x80081494`), and the strings at `0x80702D18` (21 bytes) and `0x80702D30` (30 bytes) are zeroed.

## Credits

| Work | Credit |
|---|---|
| Battlefront III (the game, the original SWBF1/SWBF2 maps) | Pandemic Studios, Lucasfilm |
| Converted SWBF1/SWBF2 maps, level select data, PC port packs | KadeFett / xbenjames |
| Muted_Blank_Sounds | Willco710 (files), Major Murphy (script) |
| Cloth fix | Clonetrooper163 |
| Faithful health bars | Keanine |
| Dynamic Input textures (not built) | Venomalia (CC0) |
| HD UI, fixed minimaps, Mustafar water fix, Music and clone VO | unknown: ask the Free Radical Archive Discord |
| Dolphin texture naming and hash | the Dolphin emulator project |
| Resource compiler / decompiler | rcases |
| Mod host and manifest | MichaelZaugg, Free Radical Archive |
| Mod system layout | modelled on swbes-recomp's MODDING.md |

## What is not modded here

Dolphin-style HD packs are converted offline by `50-hd-ui-dolphin`; the Dynamic Input glyphs and the restored vehicles / melee classes are not built. `.pak` archives are not in
the unpacked tree.
