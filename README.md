# swbf3-recomp

An open static recompilation of **Star Wars Battlefront III** (Wii, build
r2.91120a) to native PC code, so the community no longer depends on a
closed PC executable. The game's PowerPC `main.dol` is translated to C++ by
[wiikit](https://github.com/vs-sr-dev/wiikit) and linked against wiikit's
runtime.

Status: **M0 done**: all of `main.dol` recompiles to C++ and links into an
executable (it does not run the game yet). See [DESIGN.md](DESIGN.md) for
how, the exact counts, the gap list and the M1 plan.

## BYOG: bring your own game

This repository holds only tools, configuration and documentation. No game
code, no generated C++ (it is derived from the game and is written to
`build/`, which git ignores), no assets. You need your own copy of the game.

## Quick start

```sh
git clone --recursive <this repo>
py -3.13 tools/recomp_swbf3.py --dol PATH/main.dol \
    --symbols PATH/guest_symbols_r2.91120a.tsv          # -> build/recomp
cmake -S . -B build/cmake-gcc -G Ninja -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-O1
ninja -C build/cmake-gcc                                 # -> linkcheck.exe
```

Python 3.12+ (wiikit uses PEP 701 f-strings), CMake, Ninja, a C++20
compiler (tested: MinGW-w64 g++ 16.1). SDL3 is needed only for `wiiboot`
(M1).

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
