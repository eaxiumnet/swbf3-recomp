# swbf3-recomp

An open static recompilation of **Star Wars Battlefront III** (Wii, build
r2.91120a) to native PC code, so the community no longer depends on a
closed PC executable. The game's PowerPC `main.dol` is translated to C++ by
[wiikit](https://github.com/vs-sr-dev/wiikit) and linked against wiikit's
runtime.

Status: **dev preview**: boots to the title, walks the menus, plays an
Instant Action match with sound, by hand (keyboard + mouse or a pad) or by
script. See [docs/bringup_log.md](docs/bringup_log.md) and
[DESIGN.md](DESIGN.md).

## BYOG: bring your own game

This repository holds only tools, configuration and documentation. No game
code, no generated C++ (it is derived from the game and is written to
`build/`, which git ignores), no assets. You need your own copy of the game.

## Try it (Windows)

You need your own copy of the game, extracted as a folder holding
`sys\main.dol` (build r2.91120a), `files\`, `disc\`, `ticket.bin`,
`tmd.bin`, `cert.bin`. It is only read, never written.

Tools: Git, Python 3.12+ (the `py` launcher), CMake, Ninja
(`py -m pip install ninja` works) and MinGW-w64 g++ 13+ with its `bin` on
`PATH` (tested: g++ 16.1). Then:

```bat
git clone --recursive https://github.com/eaxiumnet/swbf3-recomp
cd swbf3-recomp
tools\run.bat -Data D:\path\to\SWBF3\DATA
```

The first run takes a while: it applies `patches/wiikit-local.patch`,
downloads SDL3 3.4.20 and the symbol table (pinned, sha256-checked) into
`deps\`, recompiles `main.dol` into `build\` (generated code stays local),
builds `wiiboot`, and makes the play folder `run\` (copies of the disc's
system files, a link to your `files\`, Dolphin's free fonts and DSP
coefficients, the NAND for saves). Later runs start the game at once:
`tools\run.bat` (no `-Data` needed). Options (PowerShell:
`tools\run.ps1 ...`): `-Fullscreen`, `-Window 1920x1080`, `-Rebuild`,
`-Run <folder>`; anything else goes to wiiboot (e.g. `--no-audio`).

In the game: Space/Enter is A, left mouse is B; at the title press A and B
together (Space + left mouse), make a profile, then Play > Arcade > Instant
Action. Controls: [docs/controls.md](docs/controls.md). F11 fullscreen, Esc
wiiboot's pause box. Log: `run\wiiboot.log`.

What works and what doesn't: see "Dev preview" in
[docs/bringup_log.md](docs/bringup_log.md).

## Quick start (manual build)

```sh
git clone --recursive <this repo>
py -3.13 tools/recomp_swbf3.py --dol PATH/main.dol \
    --symbols PATH/guest_symbols_r2.91120a.tsv          # -> build/recomp
cmake -S . -B build/cmake-gcc -G Ninja -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-O1
ninja -C build/cmake-gcc                                 # -> linkcheck.exe
```

Python 3.12+ (wiikit uses PEP 701 f-strings), CMake, Ninja, a C++20
compiler (tested: MinGW-w64 g++ 16.1), and SDL3 for `wiiboot` (tested:
3.4.20 MinGW dev release in `deps/`). After cloning, apply
`patches/wiikit-local.patch` to `third_party/wiikit`. Running: see
`docs/bringup_log.md`.

## Mods

`mods/` holds per-mod folders (`mod.ini`, a build script, optional `disc/` replacement
files) that `tools/setup_run.py` overlays on the game's files when it makes the run
folder. Mods are built from your own copy of the game; nothing of it is in the repo.
See [docs/MODDING.md](docs/MODDING.md).

## Credits

* [wiikit](https://github.com/vs-sr-dev/wiikit) by vs-sr-dev (MIT): the
  recompiler (`recomp/`) and runtime (`runtime/`) this project is built on.
  Submodule at `third_party/wiikit`, its LICENSE kept.
* [pc-thelaststory](https://github.com/vs-sr-dev/pc-thelaststory) by
  vs-sr-dev (MIT): reference wiikit port (layout, hook lists, port layer).
  Submodule at `third_party/pc-thelaststory`, its LICENSE kept.
* sp00nznet's [xboxrecomp](https://github.com/sp00nznet/xboxrecomp) and
  [psprecomp](https://github.com/sp00nznet/psprecomp) (MIT): references
  for the recompiler pipeline and the oracle/trace-diff approach (ideas,
  no code copied).
* [SDL3](https://github.com/libsdl-org/SDL) (zlib), used by wiikit's runtime.
* [Dolphin](https://github.com/dolphin-emu/dolphin): its free system data,
  downloaded at run time, never shipped here: the boot ROM fonts (made from
  Droid Sans, Apache-2.0) and `dsp_coef.bin` (GPL-2.0-or-later).
* luca-bv's SWBF3 Wii decompilation/recomp notes (README only) for
  confirming the wiikit route and the jump-table count.
* Function names and sizes: the swbf3-revival project's
  `guest_symbols_r2.91120a.tsv` (29,630 symbols). It is an input, not
  shipped here.

Clean room: no code, runtime, renderer or patch from any closed PC build of
the game is used or decompiled.

## Licence

MIT for this repository's own files (tools, config, docs). Star Wars
Battlefront III belongs to its rights holders.
