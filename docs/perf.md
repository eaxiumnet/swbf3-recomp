# Performance: compiler flags, harness, profile

Measured 2026-12-07 on the dev box (16 cores, AMD RX 7900 XTX, MinGW-w64 g++ 16.1, wiikit 1280x720, audio on).
The box is shared with other agents building and running the game, so every number below is noisy
(single runs vary by up to 25 %); read the medians, not single runs.

## Harness

`tools/autotest/bf3auto.py` (gym shape: `WiiEnv.reset(script)` / `step(seconds)` / `close()`), `matrix.py`
(builds x runs table), `profile.py` (sampler output to names). Per run it makes a folder under
`SWBF3_work/recomp/autotest/<run>/` (outside git): own cwd, junction to the read-only `extract`, copy of the base
NAND with the profile, a warm shader cache; log with timestamps, `result.json`, optional frame dumps, `gdb.txt`
(all host thread stacks) when the renderer is silent for 20 s, and the exit code on a crash. It sets
`SWBF3_SCRIPT` (scripted Remote input), `WIIKIT_PERF=1` (wiikit's `perf:` line) and the new `SWBF3_STATS=1`
(layer: per-second CPU time of the busiest host threads, stdout unbuffered so game prints keep their time).
Flags come from the log: title (`STR_NET_LAN`), menu (profile read), match (second `[FRAMERATE] Averages have
been reset` = level loaded). `py -3 tools/autotest/bf3auto.py selftest` checks the parsers.

The scripted match is **Instant Action, Tatooine, Conquest, full battlefront** (menus `TATOOINE` in
`bf3auto.py`); Instant Play picks a random map and is not used. The player stands idle (A presses only), bots
fight. fps is the median of the `perf:` lines from 40 s after the level is up to second 185.
The script is open loop (fixed times), so a slow menu step occasionally desyncs it: 2 of 17 runs never got
into the match (counted as flakes, not as results). A state-gated script (wait for a log flag, then press) is the
fix if this matters.

## Build and match results (median of runs)

| Build | Flags | Clean build | wiiboot.exe | Title boot | Match fps (frame ms) | Runs (fps) |
|---|---|---|---|---|---|---|
| o1 (was the default) | `-O1` | 1 min 44 s | 48.1 MB | 9.7 s | 37.9 (26.4) | 40.0 37.9 36.5 |
| o2 | `-O2` | 2 min 28 s | 51.6 MB | 12.9 s | 40.9 (24.4) | 34.9 40.9 43.0 |
| **o3 (new default)** | `-O3` | 2 min 49 s | 66.0 MB | 10.4 s | **46.5** (21.5) | 49.9 44.5 51.4 46.5 37.9 |
| o2 + LTO | `-O2 -flto=auto` | 20 min 46 s | 44.0 MB | 10.2 s | 43.0 (23.4) | 42.5 43.5 (1 flake) |
| o2 + PGO | `-O2 -fprofile-use` | about 4 min + 2 min 35 s instrumented build + 4.5 min training run | 38.1 MB | 11.0 s | 45.4 (19.3 to 28.7) | 51.8 53.0 34.9 39.0 (1 flake) |

* Title boot time (about 10 s) is I/O and driver bound, not CPU bound: no flag changes it beyond noise.
* The match is capped at 60 fps by VI pacing; the Tatooine battle sits at 35 to 55, so flags show up there.
* -O3 is about +23 % fps over the old -O1 and +14 % over -O2. PGO is on par with -O3 within the noise (best single
  runs 53 fps vs 51 fps) and costs a three-step build, so it is not worth it yet. LTO is slow to link (21 to 26 min)
  and only +5 % over -O2 here. Neither of the two earned a place over plain -O3.
* **Recommendation: -O3**, set as the CMake default (`SWBF3_OPT`, `-DSWBF3_OPT=-O1` reproduces the old build).
  3 of 3 boots to the title and 5 of 5 matches ran without a hang or crash at -O3. Costs: 66 MB exe (vs 48 MB)
  and 20 s more build time than -O2.
* clang / clang-cl: not testable. The VS 2022 BuildTools and VS 18 Community installs here carry only
  `clang-format` and `clang-tidy` (no `clang.exe`, `clang-cl.exe`, `lld`), and nothing may be installed.
  (An MSVC build also needs the MSVC SDL3 package, which `deps/` does not have.)
* GCC LTO needs `gcc-ar`/`gcc-ranlib` as `CMAKE_AR`/`CMAKE_RANLIB` and no `-Wa,-mbig-obj` (the LTO plugin cannot
  read big-obj COFF: "COFF object format mismatch"); `SWBF3_LTO=ON` handles the second part in CMake.
* PGO recipe (`SWBF3_PGO`): configure with `-DSWBF3_PGO=gen`, build, run the scripted match with
  `SWBF3_PGO_DUMP=<seconds>` (the runtime ends with `_Exit`, so the layer calls `__gcov_dump` by hand), then
  `cmake -DSWBF3_PGO=use` in the same folder and build again. 214 `.gcda` files, 5.4 MB, from one Tatooine match
  (the instrumented game runs about 2x slow; the training script is stretched accordingly).

## 20-minute match (frame-time growth)

`WiiEnv.reset(TATOOINE, 1500)`, then `drift()` (median frame ms per minute; last 5 minutes against the first 5).
On -O3, 24 minutes of match: the per-minute medians run 17 to 33 ms with no trend (25.0, 21.1, 21.5, 25.7, 31.3,
23.4 ... 18.9, 17.3, 18.2 ... 22.3, 23.3, 33.3, 25.0, 22.3, 18.8, 18.1, 24.4), growth -12.9 %. So the grenade-light
effect leak of the PC port's 0.4.3 notes is **not confirmed on this build**: the scripted player never throws a
grenade (and the battle itself swings the frame time by +-30 %, larger than the 10 % to find). To test it the
script needs grenade throws and a quieter scene (a fixed bot count); `drift()` is ready for that.

## Where the game thread spends its time (sampled)

`WIIKIT_PROFILE=1` (wiikit's sampler: about 1000 stops/s of the running guest thread; costs about 2x speed, so
so the script times are stretched: `bf3auto.py run --stretch 2 --env WIIKIT_PROFILE=1 --secs 330`) on -O3, in the match (34,646
samples, address-aggregated per 16 bytes, only the top 80 addresses per 10 s window are printed by the sampler):

| Share | Where |
|---|---|
| 23.5 % | `decode_vertices` (wiikit GX vertex decode, on the game thread) |
| 22.7 % | `bind_map` (wiikit GX state / bind) |
| 14 % | `parse` (GX command parser), 3.3 % `grow`, 2.4 % `gx_pipe_burst` |
| 5.3 % + 1.5 % | `psq_load` / `psq_store` (paired singles) |
| 4.5 % | `ppc_call_indirect` |
| 3.4 % + 2.4 % | `ppc_mmio_write` |
| under 3 % | all recompiled guest functions together |

In the menus the picture is different (31 % `ppc_timebase`, 5 % `hwGetTimeSeconds`): the game busy-waits on the
time base, which is why the busiest thread always shows about 1000 ms CPU per second; CPU time is not a headroom
measure, fps is. The game thread's own work in a match is the runtime's GX path, not guest code: optimising guest
functions (or the compiler flags for them) has little to gain; moving vertex decode and state binding off the game
thread or speeding them up is where the frame time is.

Top recompiled guest functions in the match (samples, share of all samples; -O3 inlines callees, so these are the
outermost functions only):

```
 179 0.5%  805EC548 hkpContinuousSimulation::m_805EC548
 150 0.4%  800071C4 sub_800071C4
 129 0.4%  803845C4 sub_803845C4
  94 0.3%  80004000 sceneDescriptorSetFromPtr
  83 0.2%  802F8708 havok_physics_mgr::sub_802F8708
  73 0.2%  8000E70C simple_activate_component::sub_8000E70C
  62 0.2%  803EC8A4 texHW::calls_hwStreamIsReady_hwStreamClose_803EC8A4
  57 0.2%  80006F00 sub_80006F00
  29 0.1%  801D1768 CHoverVehiclePhysicsComponentBF::sub_801D1768
  25 0.1%  80007B8C navmeshResolveNode
  19 0.1%  80598F8C hkpEntity::m_80598F8C
  19 0.1%  8047DBE8 msl::sub_8047DBE8
  18 0.1%  80574934 CHavokPhysicsMgr::sub_80574934
  16 0.0%  80558E24 hkpBvTreeAgent::m_80558E24
  13 0.0%  8031AC68 sound_event_mgr::vf11
   8 0.0%  800089C8 sub_800089C8
   8 0.0%  803BEDEC sub_803BEDEC (used by font)
   7 0.0%  8046E7E8 ?
   7 0.0%  800608F8 sub_800608F8
   7 0.0%  80008A30 sub_80008A30
   7 0.0%  805D7D40 hkAgent1nMachine_Process
   6 0.0%  803930C8 CLoadingScene::sub_803930C8
```

Only 22 guest functions appear at all (the list is cut by the sampler's top-80-addresses rule and by the small
share). `py -3 tools/autotest/profile.py <run> <exe> --guest --top 30` makes the list.

## After the renderer split (master fbffd0a + B13), -O3

`tools/smoke.sh` passes (`EXE=...`, own run folder). Two closed-loop matches per renderer, Tatooine:
Vulkan (the default) 41.5 and 53.9 fps (median 47.7), GL (`--renderer gl`) 56.9 and 46.9 (median 51.9); no hang or
crash. The closed-loop script (`WiiEnv.play()`: `SWBF3_SCRIPT_FILE`, the harness appends each press when the log flag
it waits for is set, retries a failed menu walk) replaces the open-loop one in `matrix.py`.

## The GP thread: moving FIFO decode off the game thread (prototype, branch `render-thread`)

### Why
The sampled profile (above) puts about half of the game thread's match time in wiikit's `gx.cpp`: `decode_vertices`
(23 %), `bind_map` (23 %: a full-texture hash every time `GXInvalidateTexAll` bumps `tex_gen`, plus the EFB-copy hash
compare), `parse` and `grow`. All of it runs inside `gx_pipe_burst`, i.e. in the game's own MMIO store, under the
hardware lock, and the guest cannot go on until it is done.

### Design
* Producer (game thread): `gx_pipe_burst` still stores the 32-byte burst into the guest FIFO and moves the PI write
  pointer (the game reads RAM and registers), then pushes the burst (with its FIFO address) on a queue instead of
  parsing it. Breakpoint/`held` logic stays on this side and feeds the queue (`gp_feed`) in the same order as before.
* Consumer (GP thread, `gp_main`): pops up to 256 bursts, `feed()`s them, then hands the finished record to the
  renderer (`submit_record`, where a wait for the renderer now blocks this thread, not the game). It takes no
  hardware lock: the parser's state is its own, the PE registers became atomics, `os_raise()` is already thread-safe.
* What the game may believe has to stay true, because the old code made the GP "always idle":
  * CP read pointer (0x38/0x3A) = the oldest burst not parsed (queue front), else as before; CP status "GP idle"
    (0x0C) only with an empty queue; read-write distance counts the queue; a breakpoint counts as reached only after
    the queue before it is parsed. Tokens and draw-done come when the parse (or the renderer) gets to them.
  * Read-backs (`gx_efb_peek`, `gx_copy_to_ram`) first drain the queue (`gp_drain`), then run as before; the game
    thread cannot add bursts meanwhile, so the parser state is quiet.
  * Guest memory the parser reads (vertex arrays, display lists, textures) is now read later than the write: valid
    on the console too, where the game may only reuse it after the GP has passed (read pointer, tokens, draw-done).
* Switch: `WIIKIT_GXTHREAD=1` (off by default); `WIIKIT_GXDEBUG=1` prints the queue once a second.
  Change set: `gx.cpp` only (in `patches/wiikit-local.patch`); the renderer frontend/backends (`src/render/*`) are
  untouched, so it does not conflict with `r3-fsr`; it touches `gx_submit_pending` semantics (a no-op in thread mode)
  which `src/render/video.cpp` calls through `hw.cpp`/`os.cpp`, not directly.

### Result so far: not stable, not faster yet
* Thread off (default): unchanged, 39.5 fps median in the same match (43.0, 36.0).
* Thread on: boots, menus and the level load work (match flag at 73 and 78 s) but the game then dies in the match with
  "GP is in unknown state / Recovering from a GPU crash" (its own watchdog in `hwWaitGpuPosition`, 0.5 s) and a
  null-callback write in `GXTokenInterruptHandler`. Found and fixed on the way: the CP status register and
  read-write distance (first crash within seconds), the breakpoint reached while bursts are still queued, the
  hardware lock held while parsing (it serialised the two threads). Left: the watchdog still fires about 10 s into
  a match, with the queue at 2,000 to 7,000 bursts (60 to 220 KB) and the GP thread running, and in one run all game
  threads went idle with the renderer waiting (a lost wake-up, not seen again).
* Throughput: the GP thread parsed about 450,000 bursts/s (14 MB/s of FIFO) and ran a backlog all the time in the
  match: `perf:` shows 12 to 24 ms of vertex time per frame, now on the GP thread. The game thread's other half
  (guest code, about 11 ms) cannot run ahead of that, so the best case is a frame time near max(GP, game), about 1.5x
  at 12 to 14 ms each, not 2x, and only if the GP side is not slower for cache reasons.

### Next steps (in order)
1. Find why `hwWaitGpuPosition` does not see the position it waits for (it waits for the read pointer to reach a
   mark the game derives from the write pointer and its breakpoint; log mark, read pointer, held, queue at the
   timeout; compare with `WIIKIT_GXTHREAD=0`, where the read pointer never lags).
2. Cheap wins on the GP side that need no thread: `hash_mem` (scalar, 8 bytes per step) runs over each bound texture
   once per frame after `GXInvalidateTexAll` (`bind_map`, 23 %): a 4-lane or SIMD hash keeps the semantics and is a
   few times faster; rehash only the textures whose registers changed; `decode_vertices` per-attribute branches can be
   specialised per vertex format once per draw.
3. Split the parse: decode on a worker pool per draw (arrays snapshot) so the GP thread itself is not the limit.

### Update (debugging the watchdog, master c9777cc, WIIKIT_NOFOCUS=1 on every run)
* `hwWaitGpuPosition` (803F2110) is not a position wait for a breakpoint: it snapshots the write position
  (`803F1D20`), then loops (`803F1CA8` reads the CP read pointer and counts wraps) until the GP's (wraps, address)
  equals it, i.e. until the GP has **drained everything written so far**, and gives up after 0.5 s with "GP is in
  unknown state / Recovering from a GPU crash" (then clears its callbacks, hence the null write in
  `GXTokenInterruptHandler` when a late token arrives). The old model never spun here because the read pointer was
  always the write pointer; every stall of the parse used to be a stall of the game's own thread, which the 0.5 s
  clock does not see.
* First cause found with `WIIKIT_GXDEBUG=1` (a 100 ms STALL line per blocked phase): the GP thread sat in
  `video_submit` (the renderer compiling shaders at the title, 500+ ms) instead of parsing. Fixed: the GP thread
  now hands over with `video_submit(..., 0)` and keeps parsing (the record grows; retried every 1 ms); only
  past 48 MB of record does the game's thread wait in `gx_submit_pending`, outside the hardware lock, as before.
  No more watchdog hits at the title or during the menus.
* Remaining cause (match, about 20 s in, the heavy first frames: records of 30 to 40 MB): the GP thread's parse
  rate collapses from about 450,000 to about 11,000 bursts/s, the backlog takes over 0.5 s to drain, and the
  watchdog fires (status `0011000`: breakpoint reached, GP not idle). The 450k/s average was not the limit; the
  per-draw decode of very large vertex runs is (and the record's growth: 30 MB vectors, page faults).
* Batching: the GP thread already takes 256 bursts per hand-off and the parse is per command; parsing whole chunks
  would not change the per-draw cost, so it was not done.
* Conclusion: an asynchronous GP is only safe if it drains a frame well inside 0.5 s in the worst frame, so the parse
  itself has to get faster first (vertex decode specialised per format; a pooled/reserved record buffer; skipping
  the `GXInvalidateTexAll` rehash, already 4-lane in master's `hash_mem`), and the thread is worth adding after. In
  this state it does not give fps: thread on, the frame rate before the watchdog hit was 33 to 40 fps in the
  same scene where thread off gives 36 to 43 (39.5 median over 2 runs). Thread off stays the default and unchanged.

### Update 2: plan-based vertex decode, GP thread re-tested (branch `render-thread`)
* **Vertex decode:** `decode_vertices` now runs a cached plan per (VCD, VAT, matrix registers): a list of ops in stream
  order with the GVtx destination, scale and format, a template vertex (defaults, white colours) copied per vertex,
  array bases resolved once per draw. Output is bit-identical to the old decoder over 12.9 million draws of a match
  (`WIIKIT_VTXCHECK`, since removed). Game-thread vertex+texture time in the match, same scene, thread off, pairs
  new/old (`WIIKIT_VTXREF=1` selects the old one): 4.3 / 5.35, 4.5 / 7.0, 2.8 / 4.2 ms (about 20 to 35 % less); match fps
  44.9 / 44.0 median (noise is larger than the difference).
* **GP thread:** with the plan decoder, the wait for the renderer gone from the GP thread, a bound on how far the GP
  may lag (`WIIKIT_GXQUEUE`, 2048 bursts = 64 KB; the writer waits in `gx_submit_pending`) and above-normal priority for
  the GP thread, the thread-on runs split: matches that complete give 59.9, 52.0, 57.0, 45.0, 44.3 and 54.9 fps, against
  44 to 45 with the thread off; but 4 of 10 runs hit the 0.5 s watchdog once (3 at the title or level load while the
  machine was heavily loaded, one with the GP held at a breakpoint a FIFO lap behind) and one earlier run lost the
  stream ("unknown command FF": a display list or array changed between the game's write and the GP's later read). So
  the thread can give +20 to +30 % but is not safe to turn on: the watchdog needs the GP to drain within 0.5 s of wall
  time under any load, and late reads of guest memory need a snapshot (display lists at least) at write time. It
  stays opt-in (`WIIKIT_GXTHREAD=1`).
## Plan-based vertex decode (merged to master)
`gx.cpp`'s `decode_vertices` runs a cached per-(VCD, VAT, matrix registers) plan instead of deciding per vertex; output
bit-identical to the old decoder over 12.9 million draws of a Tatooine match. Game-thread vertex+texture ms in the match,
same scene, new / old: 4.3 / 5.35, 4.5 / 7.0, 2.8 / 4.2 (about 20 to 35 % less); match fps unchanged within the noise
(44.9 / 44.0 median). Smoke passes. The GP thread work (opt-in, not stable) is on `render-thread`.

### Update 3: watchdog hook, stress runs, the remaining deadlock (not default-on)
* `hwGpuHangCheck` (the watchdog the game calls from `hwWaitGpuPosition`'s loop) is hooked always now: while the GP thread
  has queued or running work it returns without resetting GX, up to 10 s (the loop keeps polling interrupts); no native
  override of `hwWaitGpuPosition` was needed. The lag bound (`WIIKIT_GXQUEUE`) is 256 bursts by default.
* Display-list snapshots were not done: the producer cannot find a CALL_DL command in the byte stream without parsing
  (draw lengths depend on VCD/VAT), so a snapshot needs a command scanner on the game thread (CP register mirror,
  command lengths, copy at DL calls), about the cost of a second parse. The small lag bound is the stand-in.
* `tools/autotest/stress.py` (N matches, some under a 12-process CPU load, counts clean runs): thread on, 3 of 20-run
  attempts were aborted early on what they showed: of the first 7 runs (3 + 4 with the debug state line) 2 were clean.
* What the failures are (`gx_state()` printed by the hang hook): GP idle (queue 0) **held at its breakpoint**, the
  breakpoint equal to the read pointer, 590 to 600 KB held (about two frames written beyond it), pe token one frame
  behind; the game's thread is in `hwWaitGpuPosition` waiting for a position beyond the breakpoint, and the
  breakpoint is moved only by the retrace callback, which waits for the frame this thread is writing: the B12 deadlock.
  It happens with a lag bound of 8 bursts as well, so it is not the GP's lag: the thread model reaches a state the
  synchronous one avoids (there the same game never gets two frames beyond the breakpoint). Not found why yet.
  Next: log `held` and the breakpoint moves per frame in both modes and compare where they first differ; `held` only
  stays small in the synchronous model because the parse of a frame inside the game's own thread throttles the writer.
* Decision: the GP thread stays opt-in (`WIIKIT_GXTHREAD=1`); not merged to master, no default change.
