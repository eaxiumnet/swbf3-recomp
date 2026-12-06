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

The compiler and decompiler are Windows programs that turn the game's compiled
manager files (`*.war`) into editable `.res` text and back, using the game's
own `templates.war` as the library (`tools/frdres.py` drives them). They are
not redistributable by us, so they are never committed: get them from the
community, put them anywhere, set `FRD_RESCOMP`.

## The mods

Built and tested on our build (wiiboot, a smoke run to an Instant Action match). `on` is the default state.

| Folder | on | What | Needs |
|---|---|---|---|
| `10-prompt-fixes` | 1 | fixes a hint tag the game cannot resolve | nothing |
| `20-hd-ui` | 0 | ~270 menu/HUD textures at the 360's resolution | numpy, `X360_MISCTEX` |
| `30-fog-distance` | 0 | pushes the Wii fog back on 6 maps | `FRD_RESCOMP` |
| `40-tree-lod` | 0 | Endor trees keep detailed models farther | `FRD_RESCOMP` |
| `60-bolt-range` | 0 | vehicle/turret bolts reach 400 m | `FRD_RESCOMP` |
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
Wii art (a correlation test; 273 files, 15 MB). It keeps the Wii texture class.
**GX limits a texture to 1024 x 1024** (10-bit size fields), so every output is
capped at 1024 on the long side (`--max-side`); the five textures that came
out larger on the PC executable (`bf_logo_alpha` 1280x720, `title_screen_widescreen`
1920x1080, `map_coruscant_bg`, `cruiser_interior_map`, `sniper_reticule`) are
box-halved to fit. See "Results" for how they behave on our build.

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
`templates.war`. A gameplay change, so it is off by default. `--range` of
`build.py` changes the 400 (run it by hand: `FRD_RESCOMP=... python -I mods/60-bolt-range/build.py --data ... --out ... --range 300`).

### 90-example-string

A 20-line template: reads a string table from DATA, changes one string, writes
it to `disc/`. It changes the main menu hint to a longer text, which also proves
that a replacement of a different size works.

## Writing a mod

1. `mods/NN-name/mod.ini`.
2. Either put the files in `mods/NN-name/disc/<game path>` yourself (a small
   file you made), or write `build.py` that makes them from `--data` (the
   game's DATA folder) into `--out` (the mod's `disc/`). Never commit a file
   that came from the game; commit the script and the tables it reads.
3. `py -3.13 tools/setup_run.py --data ... --run ... --enable NN-name --build`,
   then run `tools/smoke.sh` (or wiiboot) with `WIIKIT_DISCLOG=1` and look for
   `disc: extract/overlay/files/<your path>`.

For `.res`-based mods (managers, templates), copy `60-bolt-range/build.py`:
`Rescomp.decompile(war)` gives the text, you edit it, `Rescomp.compile(war, res, out)`
writes the `.war`. Keep the edit small and check it by decompiling the result
and diffing: only the lines you meant should differ.

## What is not modded here

Textures by hash (Dolphin-style HD packs) have no mod folder yet: that needs a
renderer feature (DESIGN.md, "Renderer option"). `.pak` archives are not in
the unpacked tree.
