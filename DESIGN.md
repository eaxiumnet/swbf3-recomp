# SWBF3 static recompilation: design and status

Target: Star Wars Battlefront III, Wii, build r2.91120a, `main.dol`
(sha256 `3fe0536012da6cc0a3e6da240e1790edff4e5e05e4eb04fa883f0914fd6c9b5e`,
7,585,792 bytes, entry `800060A4`). Date: 2026-12-06.

## 000. Status update: dev preview (2026-12-06, night)

* Playable by hand: `tools/run.bat -Data <DATA>` builds and starts it from a
  fresh clone (README "Try it"); keyboard + mouse and an SDL3 pad mapped to
  the Remote + Nunchuk from the game's own Wii input rules
  (`docs/controls.md`).
* B12 fixed: a GX FIFO overflow deadlock entering the Arcade menu (about
  half the menu walks froze, which also silenced the audio). Audio now
  plays through menus and the match. `tools/smoke.sh` catches both.
* Details and the open list: `docs/bringup_log.md`, "B12" and "Dev preview".

## 00. Status update: M2 and M3 reached (2026-12-06, evening)

* Boot: 31 of 31 boots reach the title (B8, a lost async completion, fixed
  by a longer IOS reply latency; `docs/bringup_log.md`).
* Menus: profile creation (on-screen keyboard; saved to the NAND), main
  menu, Play, Arcade, Instant Action's map list, all driven by scripted
  input (`SWBF3_SCRIPT`, `tools/play.sh`).
* **M3: an Instant Action match loads and plays** (Instant Play, faction
  auto-assign, spawn: troopers on the ground map, HUD, respawn timer).
* wiikit changes offered upstream as PR descriptions: `docs/upstream_wiikit.md`.

Renderer option to evaluate after M2 (from swbf3-revival's
`research/hd_update_precedents.md`): **Aurora** (MIT), a GX implementation on
WebGPU (Dawn: D3D12, Vulkan, Metal), used by the Twilight Princess port
Dusklight and by Wind Waker Recomp, with Dolphin-format HD texture
replacement (`tex1_WxH_<XXH64>_<fmt>`). It targets the APIs the upscalers
need (section 7) and would let Dolphin HD packs load unchanged. Questions
before choosing it over extending wiikit's GL 4.5 renderer: Aurora's input
is the GX API (calls), while wiikit renders from the FIFO and this game
writes most GX state straight into the FIFO (`docs/gx_inventory.md` 0.1),
so it needs a FIFO-to-Aurora front end or a wiikit backend on Aurora's
lower layer; how it does EFB copies to RAM and FIFO breakpoints; and where
per-draw previous matrices (motion vectors) would hook in. Not evaluated
in code yet.

## 0. Status update: M1 reached (2026-12-06, same day)

`wiiboot` boots `main.dol` from `__start` through the SDK, the FRD engine's
init, ~2,000 file loads and the frontend loading screen to the **title screen
("PRESS (A)+(B) TO START")**, rendered by wiikit's OpenGL 4.5 renderer at
1280x720 with the Remote + Nunchuk connected. Not on every run: an
intermittent hang on the loading screen before it (B8). Full log, blockers,
fixes and success rate: [docs/bringup_log.md](docs/bringup_log.md).

What M1 added: SDL3 3.4.20 (deps/, git-ignored), `src/swbf3_layer.cpp` (KPADStatus
0x84, Nunchuk, 3 WPAD/KPAD stubs, debug logs), `config/swbf3-names.tsv`
(`WPADSetDataFormat`), `tools/setup_run.py` + `tools/make_fst.py` (run folder
from the read-only DATA, FST of the 62k loose files), and
`patches/wiikit-local.patch` (MEM2 size macro, disc overlay, open-file cap).
The patch is applied in the `third_party/wiikit` working tree; apply it with
`git -C third_party/wiikit apply ../../patches/wiikit-local.patch` after a
fresh clone. The overlay and file-cap parts are game-agnostic and worth
sending upstream.

## 1. Status: M0 done

`main.dol` recompiles to C++ and links into one executable (`linkcheck.exe`:
every recompiled function, the dispatch table, wiikit_core and the
no-hardware stub services). It runs and prints
`linked 30077 recompiled functions; first 80004000, last 8061A010`.
It does not run the game; that is M1.

| Count (hybrid mode, the default) | Value |
|---|---|
| Symbols in `guest_symbols_r2.91120a.tsv` | 29,630 (all in text, all sized, no overlaps) |
| Extra function starts found by wiikit discovery inside symbols | 400 |
| Units (C++ functions' code ranges) | 30,033 (30,030 from symbols + 3 gaps: `unk_80004134` 7,988 B in T0, `unk_800063A0` 156 B, `unk_8047EA0C` 4 B) |
| Entries (C++ functions emitted) | **30,077** (44 inside units: CodeWarrior `__save/restgpr+N` style) |
| Instructions translated | 1,594,809 |
| Switch tables | **220 resolved, 0 unresolved** (219 automatic + 1 by hand; luca-bv reported 217 typed tables) |
| Bad branch targets (to no unit) | 0 |
| Unsupported opcodes | none. Paired singles, `psq_l/st`, `lwarx/stwcx`, `lswx` all translate |
| `ppc_unimplemented` sites in output | 1,637 `.long` (data words inside sized symbols, never executed: constant pools/padding; 76 of them are in T0 `80004000-80006460`), 43 `rfi` (exception/interrupt return; the runtime delivers interrupts itself), 1 "fell off the end" (`8000643C`, end of the T0 data blob) |
| Hooks bound (wiikit `runtime/hooks.txt`) | 43 functions found; 23 names absent (below) |
| Game-specific HLE stubs | 0 needed for link (the stub runtime satisfies every external) |
| Generated output | 195 `recomp_NNN.cpp` + `funcs.h`, `table.cpp`, `hooks.cpp`, `rso.cpp`: 117.6 MB of C++ |
| Build | MinGW-w64 g++ 16.1, `-O1` (now `-O3`, docs/perf.md), Ninja `-j12`, 16 cores: 2 min 58 s clean; 0 errors, 0 warnings; `librecomp.a` 53.7 MB, `linkcheck.exe` 40.4 MB |
| Recompile time | ~20 s (Python 3.13) |

For comparison, `--mode discover` (wiikit's documented stripped-DOL path,
table addresses as seeds only): 30,053 units, 30,099 entries, 219+2 tables,
76 `.long` sites. `--mode sized` (table sizes only): 29,633 units, 29,677
entries. Hybrid keeps the table's exact boundaries and adds discovery's 400
clean cuts (each is code after a terminator that nothing in the symbol
reaches and no branch crosses, i.e. a function the table folded into its
neighbour), which matters for indirect calls: every target needs an entry.

Missing hook names (the runtime's list is for all games; these are absent
or unnamed in this executable): `KPADDisableDPD KPADEnableDPD
KPADGetSensorHeight KPADInitEx KPADIsEnableAimingMode KPADReadEx KPADReset
KPADSetConnectCallback KPADSetPosParam OSRestart RSOLinkListFixed
RSOUnLinkList WPADGetInfo WPADGetLatestIndexInBuf WPADGetRadioSensitivity
WPADIsUsedCallbackByKPAD WPADResetAutoSleepTimeCount WPADSetAutoSleepTime
WPADSetCallbackByKPAD WPADSetDataFormat WPADStartFastSimpleSync
WPADStopSimpleSync kpad_wpad_status`. RSO ones are irrelevant (no RSO
modules); the WPAD/KPAD ones matter for M1 (see 5).

## 2. Base choice: wiikit

* It is the only maintained, open (MIT), Wii-specific recompiler **plus**
  runtime: CPU model (`ppc.h`, paired singles, GQRs), OS threads/interrupts,
  IOS/NAND/disc HLE, GX FIFO to OpenGL 4.5, AX audio, WPAD/KPAD on mouse,
  keys and SDL gamepads. Nine shipped-or-playing ports, several with
  stripped DOLs of the same era.
* luca-bv already recompiled this exact game via wiikit (README only), so
  the route is known to reach code generation; our numbers agree (217 vs our
  219+1 tables).
* Our symbol table gives what wiikit's stripped path otherwise guesses
  (boundaries and names), so we skip signature matching (`sigmatch`/Dolphin
  `.dsy`) that pc-thelaststory needed.
* SDK match: this DOL's RVL SDK libraries are from Aug-Dec 2007 (KPAD Aug 8
  2007, WPAD/OS/GX/NAND Dec 11 2007, HBM Jun 2008). wiikit already covers
  "the 2007 SDK's KPAD and WPAD" (pc-arcrisefantasia) and a stripped 2007
  PAL DOL (pc-dragonquestswords).
* Alternatives considered: GXRuntime (GPL-3.0, GameCube, would force copyleft),
  GekkoAOT (pre-alpha), XenonRecomp (Xbox 360 only). xboxrecomp/psprecomp
  (sp00nznet, MIT) are other consoles; we take their oracle/trace-diff idea
  for M1 verification, not code.

## 3. Repository layout and how to reproduce

```
CMakeLists.txt              our build: recomp lib + wiikit_core/stub + linkcheck; wiiboot if SDL3 found
tools/recomp_swbf3.py       the driver: loads the DOL + symbol TSV, symbolises (hybrid/sized/discover),
                            applies config/, runs wiikit's generator, writes build/recomp_stats_<mode>.json
config/swbf3-hooks.txt      game-specific hook list (empty for M0)
config/swbf3-jumptables.txt switch tables given by hand + bctrs that are not tables
third_party/wiikit          submodule, pinned a60fb59 (MIT)
third_party/pc-thelaststory submodule, pinned 25d7c7d (MIT, reference only)
build/                      (git-ignored) generated C++, CMake build trees, logs. Never commit.
```

```sh
git submodule update --init
py -3.13 tools/recomp_swbf3.py --dol <work>/SWBF3_work/recomp/main.dol \
   --symbols <work>/swbf3-revival/dumps/symbols/guest_symbols_r2.91120a.tsv
# PATH must contain C:/ProgramData/mingw64/mingw64/bin
cmake -S . -B build/cmake-gcc -G Ninja -DCMAKE_CXX_COMPILER=g++ \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-O1
ninja -C build/cmake-gcc && build/cmake-gcc/linkcheck.exe
```

Toolchain found on this machine: Python 3.11 (too old for wiikit: PEP 701
f-strings in `emit.py` are a SyntaxError) and 3.13 (used); CMake 4.2.3;
Ninja 1.13; MinGW-w64 g++ 16.1 (used); VS 2026 (18) Community with MSVC (not
yet tried; its bundled LLVM folder has only clang-format/clang-tidy, no
compiler). No clang was installed and none was needed (no winget install).
wiikit's own docs use MSYS2 clang; `ppc.h` also has MSVC paths.

Hand-given table (verified: all 16 words point into the function):
`hkpConvexVerticesShape::vf12` bctr `8056B638`, base `8073AE38`, 16 cases.
wiikit's tracker is linear and saw a second `lis r6, 0x8065` after the
real `lis r6, 0x8074` on the loop's path. `__ptmf_scall` (`8046E66C`) is a
pointer-to-member virtual call, not a table: kept as an indirect tail call.

## 4. What works / what does not

Works: the whole executable translates with no unsupported instruction,
compiles with 0 warnings, links, and the dispatch table holds all 30,077
entries. Wii SDK, MSL, Havok (`hkp*`) and FRD engine code all go through the
same path.

Not tried yet: running anything (no unit tests of game functions like
wiikit's 15 Victorious tests), wiiboot (needs SDL3), MSVC/clang builds,
`-O2`.

## 5. Gap list

### Recompiler (wiikit) and our config

1. **Indirect-call coverage is unproven.** 16,324 data words point into code;
   257 point at code nothing reaches. Any vtable/callback target that is
   not an entry dies at run time ("not a known function"). Fix by seeding:
   every data pointer to a 4-aligned code word after a terminator, plus the
   runtime's log of unknown targets fed back as seeds (wiikit supports
   seeds; our driver needs a `config/swbf3-seeds.txt`).
2. **Hand table list is ad hoc.** Should be cross-checked against all
   `bctr`s: 221 bctr-through-lwzx sites found, 220 tables + 1 ptmf call.
3. **`.long` sites inside sized symbols** (1,637): harmless at link, but
   if a symbol size is wrong they hide a real fall-through. The hybrid split
   reduces the risk; a check "no reached `.long`" belongs in the driver.
4. **Single-precision rounding** is wiikit's known gap ("faithful
   single-precision rounding" is listed as next): `fmadds` etc. round once
   through double. Watch for physics (Havok) and replay divergence.
5. **Interrupts at safe points** only (loop back-edges, `mtmsr` EE). Long
   straight-line code runs uninterrupted; fine on wiikit ports so far.
6. **Build size/speed**: 117 MB of C++, 3 min at -O1 with g++. Acceptable;
   MSVC needs `/bigobj` (set) and may be much slower on the large functions.

### Runtime (wiikit, per game)

1. **SDL3** not installed: `wiiboot` is not built. Needs SDL3 dev package
   for MinGW (or vcpkg/MSVC).
2. **MEM2 size.** wiikit maps and reports 64 MiB MEM2 (`mem.cpp`,
   `boot.cpp` OS globals `0x80003118..0x80003128`). swbf3-revival's
   `research/runtime_memory.md` notes MEM2 expanded to 256 MiB at
   `0x90000000` for the PC build. Retail behaviour should work with 64;
   the bigger heap is an M2 option (`mem.cpp` region + OS globals + the
   game's heap init at `0x803A27FC`/`0x803A3700` per firestar300's notes).
3. **Input**: the 2007 KPAD is hooked by name (`KPADInit`, `KPADRead`,
   `KPADSetAccParam`); the 2007 KPAD's private copy of WPAD samples
   (`kpad_wpad_status`) is unnamed here, and WPAD calls the game uses that
   the runtime list lacks under these names need checking (the table has
   `WPADiCopyOut`, `read_kpad_stick`, `reset_kpad`). Classic Controller and
   Nunchuk forms: verify `KPADStatus` size for this SDK.
4. **Disc/files**: wiikit's `disc.cpp` serves an extracted tree
   (`wiiboot EXTRACT_DIR`). We need our own extract of a legally owned disc
   (never the `C:\Games` install folder, read-only for us).
5. **GX**: FRD engine renderer behaviour (FIFO usage, EFB copies for
   post-effects/shadows, display lists in MEM2, frame pacing on draw-sync
   tokens or FIFO breakpoints) is unknown until it runs.
6. **Audio**: AX on the 2007 micro-code; wiikit lists "the early (2006-07)
   AX micro-code" as not done yet. Expect silence or work here.
7. **Network**: SWBF3 online used `/dev/net/*` sockets (luca-bv mentions
   UDP netcode). wiikit has no socket HLE: stub it to "no network" for M1.
8. **Home Button menu** (HBM 2008): may need its resources from the disc or
   a hook that skips it.

## 6. Next milestone M1: boot to PRESS START

Goal: `wiiboot` runs `__start` -> `main` -> the FRD engine's init -> the
title screen ("PRESS START") drawn, at any frame rate, keyboard/pad usable.

The evidence supports **days, not months**: M0 took one session with zero
recompiler changes; wiikit ports of the same SDK era (Arc Rise Fantasia,
DQ Swords) reached their titles in one or two sessions, and our symbol
table removes the naming work they needed. The unknowns are FRD's GX use
and the early AX micro-code. Estimate 3-7 working days with an agent doing
the loop below; M2 (in-game, playable offline) 2-4 weeks after.

Concrete tasks, in order:

1. **SDL3 + wiiboot build** (0.5 day): install SDL3 for MinGW (or build it),
   configure with `-DCMAKE_PREFIX_PATH`, build `wiiboot`. Also try MSVC and
   clang-cl for compile-time comparison.
2. **Disc extract** (0.5 day): `py -3.13 -m wiikit.disc OWN_DISC --extract
   build/extract` (ISO/WBFS/RVZ), check `sys/main.dol` sha256 equals ours.
3. **Unit tests of game code under wiikit_stub** (0.5 day): like wiikit's
   Victorious tests, call `memcpy`, `sprintf`, `strtod`, `PSMTXConcat`,
   `__div2i` recompiled and compare with host results. Cheap proof the
   translation is right before booting.
4. **First boot, `--no-video --no-audio`** (1 day): run to the first
   unknown target / unimplemented MMIO / unknown IOS ioctl; log with
   `--symbols build/recomp/symbols.tsv --mmio-log`. Loop: add seeds
   (`config/swbf3-seeds.txt`, driver change), hooks, or a tiny
   `RtGameLayer` (`src/swbf3_layer.cpp`, wiikit's port layer via
   `-DWIIKIT_EXTRA`). Expect: `OSInit` report, DVD reads of `.pak`/`.war`,
   NAND save probe, network init (stub `/dev/net/ip/top` and `kd` to
   "unavailable").
5. **Input** (0.5 day): name `kpad_wpad_status` equivalent and the missing
   WPAD calls in `config/swbf3-hooks.txt` (or a names patch to the TSV), so
   the Remote/Classic/Nunchuk reach the game; verify by the menu reacting.
6. **Video on** (1-2 days): run with video; fix FRD-specific GX (EFB
   copies to RAM if the engine reads them, FIFO breakpoints/draw sync for
   frame pacing, texture formats). Use F12 GX trace. Exit criterion: the
   title screen and "PRESS START" visible.
7. **Audio** (0.5-1 day, may slip to M2): AX on the 2007 micro-code.
8. **Oracle** (in parallel): Dolphin (GPL, run as a separate program, never
   linked) traces of function entry/exit and memory checksums at chosen
   points, diffed against the recomp's own trace (psprecomp's ORACLE idea):
   finds translation bugs by first divergence instead of by symptoms.
9. **CI-able check**: a script that re-runs tools/recomp_swbf3.py and the
   build and fails if counts regress (entries, tables, unsupported).

Hard rules carried into M1: never write into `C:\Games\*`; never touch a
running `BattlefrontIII.exe`; nothing from the closed PC build's code;
generated C++ and game data stay in `build/` (git-ignored).

## 7. Renderer note (for upscalers)

wiikit's renderer is OpenGL 4.5 and draws the GX stream directly. To
integrate **FSR 2/3/4, DLSS and XeSS** later, the future renderer (likely a
D3D12 or Vulkan backend beside or replacing `video.cpp`; see
`docs/upscalers_and_apis.md` for API and licence notes) must output, per
frame:

* **Depth** at render resolution (the GX EFB Z; keep it as a real depth
  texture, not only the colour EFB; reversed-Z if the upscaler prefers).
* **Per-pixel motion vectors**: for every draw keep the **previous frame's
  GX position matrices** (XF position matrix memory `0x0000-0x0077`, the
  indexed matrices loaded via `LOAD_INDX_A`, and the projection from XF
  `0x1020-0x1026`) keyed by a stable draw identity (vertex array base +
  matrix index + display-list address, or the game's object pointer via a
  hook on the FRD draw call). The vertex shader transforms each vertex with
  both current and previous matrices and writes the screen-space delta.
  Skinned meshes: keep previous bone (indexed) matrices too. Draws with no
  match last frame: motion = camera-only reprojection from depth.
* **Camera jitter**: a sub-pixel offset added to the GX projection matrix
  (`GXSetProjection` / XF projection registers) per frame, Halton(2,3)
  sequence, reported to the upscaler; UI/2D draws (orthographic projection)
  are drawn unjittered after upscaling.
* Also useful: exposure (or a fixed value), a reactive/transparency mask
  for particles and alpha-blended draws (blend mode known from BP regs),
  and a separate HUD pass so the HUD is composited at output resolution.
* EFB copies the game itself reads (shadow maps, post-effects) must stay at
  a size the game expects or be upscaled consistently.

This design means the per-draw state cache is a first-class part of the
renderer from the start, not a retrofit.
