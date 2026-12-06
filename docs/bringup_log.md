# M1 bring-up log: boot to PRESS START

Session 2026-12-06, 18:55 to about 19:45 (about 50 minutes of wall time, all
on this machine). Every run is `wiiboot` from this repo's build, in
`<work>\SWBF3_work\recomp\run` (git-ignored, outside the
repo), against the read-only game folder `C:\Games\SWBF3_0112\DATA` (junction,
only read; wiikit opens disc files `"rb"` and writes only to `run\nand`,
`run\shadercache`, `run\shaderlist.txt`).

**Result: PRESS START reached.** The title screen ("STAR WARS BATTLEFRONT
III", the Coruscant orbit, "PRESS (A)+(B) TO START") renders at 1280x720
(EFB x2) with the Remote and Nunchuk connected. Screenshot (not committed,
derived from the game's assets):
`<work>\SWBF3_work\recomp\screenshots\m1_press_start_2026-12-06.png`.
It does not happen on every run (B8 below).

## How to run

```sh
py -3.13 tools/setup_run.py --data C:/Games/SWBF3_0112/DATA --run <work>/SWBF3_work/recomp/run
# build: see DESIGN.md; SDL3 3.4.20 MinGW dev package in deps/ (git-ignored)
cmake -S . -B build/cmake-gcc -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_CXX_FLAGS_RELEASE=-O1 -DCMAKE_PREFIX_PATH=$PWD/deps/SDL3-3.4.20/x86_64-w64-mingw32
ninja -C build/cmake-gcc wiiboot
cd <work>/SWBF3_work/recomp/run
rm -rf shadercache shaderlist.txt            # see B8
<repo>/build/cmake-gcc/wiiboot.exe extract --nand nand --fonts fonts --keys keys.txt \
      --symbols <repo>/build/recomp/symbols.tsv --window 1280x720 [--dump DIR --dump-every N] [--quit-after S]
```

Env switches in `src/swbf3_layer.cpp`: `SWBF3_DVDLOG=1` (every path the game
looks up), `SWBF3_RESLOG=1` (fileRead and resource relocation),
`SWBF3_NO_NUNCHUK=1`. wiikit's own: `WIIKIT_DISCLOG=all`, `--mmio-log`,
`--watch SECONDS` (guest threads' stacks).

## Inputs and their provenance

* SDL3 3.4.20, `SDL3-devel-3.4.20-mingw.zip` from
  https://github.com/libsdl-org/SDL/releases/tag/release-3.4.20, sha256
  `5d321d3d2d499cfabad3023921e4b56bbec03558060f4e195ce626d200126442`
  (matches the digest GitHub publishes), unpacked into `deps/` (git-ignored).
  No other installer was used.
* Disc system files: copies of `DATA\sys\*`, `DATA\disc\*`, `DATA\{ticket,tmd,cert}.bin`
  into `run\extract`; `run\extract\files` is a junction to `DATA\files`.
  `sys\main.dol` sha256 is `3fe05360...`, the same as our input.
* No boot ROM fonts and no `dsp_coef.bin` (none on this machine; wiiboot logs
  it and goes on: no OSLoadFont text, linear audio resampling).
* MEM2: the console's 64 MiB (wiikit's default). The patch makes it a build
  macro (`WIIKIT_MEM2_SIZE`) so 256 MiB is one define away if the game ever
  runs out; it has not.

## Blockers met and fixed, in order

| # | Symptom | Cause | Fix |
|---|---|---|---|
| B1 | wiikit's Python is a SyntaxError on 3.11 | PEP 701 f-strings | use Python 3.13 (`py -3.13`) |
| B2 | `wiiboot` not built | no SDL3 | SDL3 3.4.20 MinGW dev package in `deps/`, `CMAKE_PREFIX_PATH`; CMake copies `SDL3.dll` next to the exe |
| B3 | wiiboot's defaults would write `nand/`, `shadercache/` next to the extract dir, i.e. into `C:\Games\SWBF3_0112` | wiikit takes `EXTRACT_DIR/..` for its writable folders | never point wiiboot at the game folder: run folder with copied `sys/` and a `files` junction (`tools/setup_run.py`) |
| B4 | after the OS boot, `DVDOpen 'data/bf/settings.res' not found`, then `PPCHalt` from `engineEntry` | the game folder is the PC release's: its `*.pak` files are emptied (16 bytes) and their contents are loose files (62,042 files) that the disc FST (3,281 files) does not list | `tools/make_fst.py`: a FST of every file under `files/` (74,730 entries, synthetic offsets from 1 GiB, 32 KiB aligned); `boot.bin`'s FST size updated in the copy |
| B5 | `assets/bf/embed_wi_v4/data/bf/mgrsetup/particlemgr.war not found` | the unpacked tree has 3 managers (particle, detailgeom, hitcontact; `.war` + `.d`) only under `gendata/` | `make_fst.py` also lists a `data/` dir's missing files from its sibling `gendata/` dir; wiikit `disc.cpp` patched to read `EXTRACT_DIR/overlay/files/<path>` first, where make_fst copies those 6 files |
| B6 | `guest read at 00000004` in `resFileSetupFromHeader` <- `createObjectFromResFile` <- `mgrMgrCreateManager` (mapmgr) | every `fileRead` from the ~510th distinct file on returned zeros: wiikit's disc layer keeps one `FILE*` open per file and the C runtime allows about 512 streams; `fopen` failed silently | wiikit `disc.cpp` patched: close all cached handles once 256 are open, and log a failed open |
| B7 | `WPADSetDataFormat` absent: crash in the unnamed `804C4D28` (reads WPAD's control block, which never exists because `WPADInit` is hooked) | the symbol table calls it `os::calls_OSDisableInterrupts_OSRestoreInterrupts_804C4D28` | `config/swbf3-names.tsv` names it `WPADSetDataFormat` (evidence: placement and body); wiikit's hook binds |
| B7b | (pre-emptive, from `docs/sdk_surface.md`) `WPADControlLed`, `WPADSetClearDeviceCallback`, `KPADSetSensorHeight` unhooked | below wiikit's hooked WPAD API | `config/swbf3-hooks.txt` + `src/swbf3_layer.cpp`: return 0 / no-op |
| B7c | KPADStatus size | Aug 2007 KPAD | `wpad_set_kpad_status_size(0x84)` (KPADRead strides by 0x84 at `804D1958`) |
| B7d | "PLEASE RECONNECT THE NUNCHUK ATTACHMENT" over the title | the game plays Remote + Nunchuk | `wpad_set_nunchuk(true)` (default; `SWBF3_NO_NUNCHUK=1` to turn off) |

Network: nothing to do for M1. `/dev/net/kd/request` and `/dev/net/kd/time`
fail to open and the SDK prints "Failed to register network shutdown
function. -29" etc. and goes on; `/dev/usb/kbd` fails the same way. That is
"no network". No socket device is asked for before the title.

Audio: AX runs (wiikit's DSP/AX model); output through SDL3 works but was
not listened to. `--no-audio` makes B8 worse (below).

## Open blockers

* **B8: intermittent hang on the hyperspace loading screen before the title.**
  The screen freezes (identical frames) and the log never reaches the title's
  `Could not find string with enum STR_NET_LAN`. Counts so far: with audio
  on, 4 of 8 runs reached the title; with `--no-audio`, 2 of 8.
  A run that reused `shadercache/` hung too (programs loaded from disk, no
  link stalls), so it looks timing-dependent, not data-dependent. `--watch`
  during a hang: only 2 guest threads; the main thread is in `engineTick`
  (render loop, `hwGetTimeSeconds`), the other is the engine's NAND request
  thread (803E16AC), idle in `OSSleepTicks` with an empty queue. In every
  hung sample the watch reports MSR[EE] on, `g_ppc_pending` 0, the
  decrementer overdue by tens of thousands of ticks and an external
  interrupt pending: an interrupt that is due but not being delivered to the
  thread that runs. So the frontend loader waits for an event that never
  comes. Leads, in order:
  (1) an alarm/decrementer or AI/DSP interrupt edge lost (wiikit delivers
  interrupts only at loop back-edges and `mtmsr`), (2) a DVD/IPC async
  reply racing the game's own `OSSleepThread`, (3) the missing
  `dgeom_wi_v10/bg/frontend/frontend_bg2_dgloc/dgeom.war` (missing in every
  run, also the good ones). Next step: `--watch` at 10 s intervals and a
  trace of `OSWakeupThread`/`OSSleepThread` and the DVD callbacks in a hung
  run vs a good run.
* **B9: `[ART] No lights setup`** is drawn top-right: a debug string from the
  game for a scene without lights. Probably the frontend scene's lights live
  in a file the unpacked tree lacks (see B5 and the missing `dgeom.war`), or
  are loaded by a path the loose layout serves differently. Cosmetic for M1.
* **B10: no boot ROM fonts / `dsp_coef.bin`.** Not needed so far.
* **B11: input not yet exercised.** The title shows the Remote's pointer;
  pressing A+B (mouse buttons) to go to the menus is M2's first task.

## Boot success rate

Each run 50-60 s, fresh `shadercache/`, logs in `run\*.log`. "Title" = the
log reaches the title's `STR_NET_LAN` line and the frame dump shows PRESS START.

| Set-up | Runs | Title |
|---|---|---|
| audio on (rr3-rr10; rr3/rr4 without Nunchuk) | 8 | 4 (rr3, rr4, rr5, rr8) |
| `--no-audio` (run12-run17, rr1, rr2; some with Nunchuk, run14 with a warm shader cache) | 8 | 2 (run12, run15) |

So about half the boots reach the title with audio on, a quarter without:
B8 is the one blocker between "reached once" and "reaches every time".

# M2 session (2026-12-06, from 19:42)

## B8 fixed: 26 of 26 boots reach the title

Tooling: `tools/boot_check.sh N SECS` boots wiiboot N times (fresh shader
cache each), counts the logs that reach the title, and on a boot that does
not, attaches gdb (`tools/hang_bt.gdb`) for every host thread's stack.
`SWBF3_GPWATCH=1` adds a 5 s watchdog of the GP FIFO bookkeeping, the PI
cause/mask and the IPC state.

What was ruled out, in order:
1. Lost decrementer: the watch's "due in -N ticks" stays small across
   samples; DEC is delivered and re-armed. Not it.
2. GPU-hang recovery (the engine's `hwGpuHangCheck` at 803F1E6C resets GX if
   the GP does not reach a target in 0.5 s; named in `config/swbf3-names.tsv`):
   hooked and logged, never taken in a hung boot. Not it.
3. A stuck renderer or deadlock: gdb shows the renderer idle, the clock
   thread alive, the guest's two threads switching normally, frames
   advancing (the engine's frame counter keeps counting). Not it.
4. Lost IPC reply: the IPC is idle (no requests, no replies) in hung boots.
   But the *load* stops at a random file each time (a different last file in
   each hung boot, `WIIKIT_DISCLOG=1`), and anything that slows the CPU thread
   (disc logging: 0 of 4; `--no-audio`) makes it worse.

That pattern is the race ios.cpp's own comment describes: an async request's
completion delivered (50 us after the call, at the next interrupt check)
before the game has marked the request pending, so the game waits forever.
Raising the reply latency to 2 ms (`ios_set_reply_latency(2000)` from
`src/swbf3_layer.cpp`; new wiikit API in the patch, env
`WIIKIT_IOS_LATENCY_US` overrides) fixed it: 6/6, 10/10 and 10/10 boots,
each to the title in 5-8 s. The exact guest code that loses the completion
was not identified; 2 ms is still faster than the console's drive.

`docs/upstream_wiikit.md` has ready PR descriptions for the four wiikit
changes (file-handle cap, overlay, MEM2 macro, reply latency). No PR opened.

## Menus and a match (M2, M3)

Input is scripted, not typed: `SWBF3_SCRIPT` in `src/swbf3_layer.cpp`
holds timed steps `T:BUTTONS[@X,Y][:HOLD]` (Remote buttons A, B, 1, 2,
PLUS, MINUS, HOME, UP/DOWN/LEFT/RIGHT, Nunchuk C, Z; pointer in -1..1),
fed through `video_inject` (new in the wiikit patch). `tools/play.sh NAME
SECS SCRIPT [dump-every]` runs one boot and dumps frames. The pointer is
parked at -0.95,-0.95 so the host mouse cannot hover a menu item.

Reached, each with a frame dump (screenshots in `<work>/screenshots`, not
in git):

| Step | Script (times in s) | Result |
|---|---|---|
| Title -> profile select | `10:A+B` | PROFILE list (empty) with CREATE (C) / DELETE (Z) |
| New profile | `15:C;19:C`, then pointer at the "A" key + A, pointer at "Done" + A, `29:A` | on-screen keyboard; name "A"; **saved to the NAND** as `title/00010000/30303030/data/p33_A.bf`; the game reads it back on the next boot (`[NAND] Trying to read p33_A.bf`) |
| Main menu | (after the profile) | PLAY / OPTIONS / PROGRESS |
| Play | `18:A` | TRAINING / STORY CAMPAIGN / ARCADE / MULTIPLAYER |
| Arcade | `21:DOWN;22:DOWN;23:A` | GALACTIC CONQUEST / INSTANT ACTION / FREEPLAY |
| Instant Action | `26:DOWN;27:A` | the map list: 16 maps (Tatooine ... Invisible Hand) with preview pictures |
| Instant Play | `31:Z;34:DOWN;35:A` | "start a match with these options? Star Destroyer, Conquest, Galactic Civil War, planet only" -> YES |
| **Match** | wait, then `110:A` (auto-assign) and A at 116/122/128 | the level loads (Havok shape and LOD art warnings, as the game prints them), SELECT FACTION at about 100 s, then **in the match**: troopers running on the ground map, the HUD's score panel, "Respawn in 3 seconds" |

Multiplayer: `21:DOWN;22:DOWN;23:DOWN;24:A;28:A` opens its first entry,
SPLIT SCREEN (controller 1 joined with profile "A", "Press A to join" for a
second). The online/LAN entries were not inspected item by item; the game
prints `Could not find string with enum STR_NET_LAN` at the title in every
boot (a missing string for the LAN entry), and the SDK's network start-up
fails cleanly (`/dev/net/kd/*` absent). Next: screenshot the Multiplayer
list itself and confirm the online/LAN entries are refused or hidden.

The match load takes about 60-70 s from YES to the faction screen. Not
measured against the console. Seen once in the match:
`gx: the FIFO filled up behind a breakpoint (507936 bytes held): the writer waits`
and `gx: texture outside memory at 0`. The first one did stop the game in
other runs: B12 below.

## B9: the frontend's `dgeom.war` is missing from the shipped disc too

`assets/bf/dgeom_wi_v10/bg/frontend/frontend_bg2_dgloc/dgeom.war` is not in
the PC-era tree and not in the retail disc's own FST (which lists dgeom only
for ten level folders: dan, dathomir, des x2, end, jmtest2, kas, mus, tat,
yav). So it is a gap in the game's data as shipped, not something our FST
or overlay lost. The game warns and goes on. Nothing to fix; the
"[ART] No lights setup" overlay in the frontend is still open (not seen in
the match).

## Fonts and DSP coefficients (B10)

`tools/get_dolphin_sys.sh <run>/fonts` downloads, at a pinned Dolphin
commit (a5e2a0d9) with sha256 checks, `font_western.bin` and
`font_japanese.bin` (generated by Dolphin's gc-font-tool from Droid Sans,
Apache-2.0, licence text in `font-licenses.txt`) and `dsp_coef.bin`
(Dolphin's free windowed-sinc coefficients; part of the Dolphin project,
GPL-2.0-or-later). They are data read by the runtime at run time, kept in
the run folder, never committed or linked. wiiboot no longer logs missing
fonts; 5 of 5 boots to the title with them.

## Boot reliability now

31 of 31 boots reach the title (26 after the B8 fix, 5 with the fonts),
each in 4-8 s.

## B12: a freeze (and silent audio) entering the Arcade menu

Found by the audio listen-check: in about half the menu walks the mix went
to zero for good around the Arcade menu (all AX voices stopped), and the
match that followed was silent. The game had in fact frozen: the window
still presented, but the game's frames stopped (1,100 frames in 50 s). Every
such run logged `gx: the FIFO filled up behind a breakpoint`, no good run
did. With the guest's threads and GX state logged (`SWBF3_GPWATCH=1` now
prints them): the CPU had written a whole FIFO lap (496 KiB of 512) past
the GP's breakpoint, the CP's overflow interrupt fired, the SDK's handler
suspended `__GXCurrentThread` (the engine's thread), and nothing ran after
(current thread 0). The engine moves its breakpoint only in its retrace
callback (`hwRetraceCallback`, via 803F0FB4 -> GXEnableBreakPt) once the
next frame is complete, and that frame was the one the suspended thread
was still writing: a deadlock.

Fix (layer + wiikit patch): `gx_set_fifo_overflow(false)`: the overflow
interrupt is not raised for this game, so the writer is never suspended;
what the GP has not read is held on the host as before (wiikit keeps a copy
of each held burst, so the CPU writing over the ring does not lose it).
`SWBF3_FIFO_OVERFLOW=1` restores the console's behaviour. After it: no
freeze in 9 menu walks (6 to the Instant Action dialog, 3 full matches). Open question: why
the engine gets a lap ahead here at all (on the console its GP would have
drained earlier; a hint that the breakpoint/token timing still differs).

## Dev preview (playable build)

* `tools/run.bat` / `tools/run.ps1`: one command from a fresh clone (README
  "Try it"): patch, SDL3 and symbols (pinned), recompile, build, run folder,
  fonts, then wiiboot windowed with `config/keys.txt`.
* Controls: `docs/controls.md` (keyboard + mouse from `config/keys.txt`, an
  SDL3 pad played as Remote + Nunchuk by the layer, derived from the game's
  `playerInputMapper_consoleWii` rules). `video_inject_stick` added to the
  wiikit patch for the pad's left stick.
* Audio (`WIIKIT_AUDIODUMP`, `tools/wavstats.py`): before B12's fix, sound
  only at the title (13 of 171 s). After: 150 of 162 s with sound through a
  whole menu walk and match, RMS around -21 dBFS, peak -0.1 dBFS, no
  clipped samples; the silent seconds are the boot and the level load.
  Music and in-match sound present; not listened to by ear.
* `pak/wii/snd_shared.pak` and `snd_english.pak` are not found (not on the
  PC-era tree); the game loads its loose `sound_wi_v6/*.dsp` files instead,
  and plays.
* Window: resizable (picture keeps its shape, bars at the sides), `F11` /
  `Alt+Enter` / `--fullscreen` borderless at the desktop size (2560x1440
  here). Title and menus 60 fps windowed, resized and fullscreen. In the
  match (Instant Action, `WIIKIT_PERF=1`): median 51 fps, dips to about 20
  in heavy scenes; the game thread's own time dominates (recompiled at -O1).
* Override table (engine plan prerequisite 1): `rt_override(addr, what, fn,
  on)` in the wiikit patch, switches in `config/overrides.txt` and
  `wiiboot --override ADDR=on|off`; hook files take addresses too. The
  layer's three WPAD/KPAD stubs moved onto it (log: `override 804CF6A8
  KPADSetSensorHeight: off` when switched off).
* `tools/smoke.sh [secs]`: boot -> Instant Action -> match by
  `SWBF3_SCRIPT`; passes on the title, the match start (the engine's second
  `[FRAMERATE] Averages have been reset`), >= 25 fps of game frames (a
  freeze fails it) and a non-silent mix. Needs the profile "A" in the NAND.

Not working / not done: motion controls (tilt, swipes, rolls, throw:
flight steering and lightsaber slices; see controls.md), a real pad not
tried (none on the test PC), the "[ART] No lights setup" overlay, odd
planet models in the Instant Action list, 60-70 s level loads, the network
menus (no network).
