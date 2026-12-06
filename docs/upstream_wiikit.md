# Changes to offer wiikit upstream (ready PR descriptions; no PR opened)

All four are in `patches/wiikit-local.patch` (against wiikit a60fb59) and are
game-agnostic. Each was found and checked on SWBF3 only; wiikit's rule is that
every change is checked on every port, which we cannot do (we have no other
game discs), so each description says what was and was not tested.

## 1. disc: keep at most 256 host files open (fixes zero reads past ~512 files)

**Problem.** `disc_read` caches one `FILE*` per disc file in `g_files` and never
closes it. The Microsoft C runtime allows about 512 open streams by default, so
after ~510 distinct files `fopen` returns NULL, the read is skipped (`if (!f)
continue;`) and the guest gets zeros. A game whose disc holds thousands of
loose files (SWBF3's PC-era data: 62,042) crashes far from the cause: here
`resFileSetupFromHeader` read a null pointer out of a zeroed resource.

**Change.** When the cache holds 256 handles and a new file is needed, close
them all and clear the map; log a failed `fopen` instead of skipping silently.

**Tested.** SWBF3: about 2,000 disc files read in a boot, no zero reads, boot
to the title. Not tested on the other ports (they read fewer files, so the
branch should not trigger for them).

## 2. disc: an overlay folder (`EXTRACT_DIR/overlay/files/...`) read before `files/`

**Why.** A port can supply or replace disc files (fixes, aliases, mods) without
touching the extracted tree, which may be read-only (here a junction to the
user's install). `walk()` checks once, at open, whether the overlay has the
FST path and maps the region to it.

**Tested.** SWBF3: six manager files aliased from `gendata/` served from the
overlay. No overlay folder = no change in behaviour.

## 3. mem: MEM2 size as a build macro (`WIIKIT_MEM2_SIZE`, default 64 MiB)

`kRegions`, the OS globals at `0x80003118..0x8000314C` (sizes, end, arena end,
IPC buffer, IOS reserved, all moved with the end), `mem_ok` in gx.cpp and the
backtrace bound in core.cpp follow one macro. Default unchanged (64 MiB).
Tested: SWBF3 boots with the default; a 256 MiB build was compiled but not
needed.

## 4. ios: reply latency a port can raise (`ios_set_reply_latency`, `WIIKIT_IOS_LATENCY_US`)

**Problem.** ios.cpp's own comment describes the race: a completion delivered
before the game marks its request pending is lost. 50 us is enough for the SDK
but not for every game's bookkeeping between interrupt checks. SWBF3 (FRD
engine): about half the boots stopped loading the frontend at a random file,
the IPC idle, the main loop still drawing the loading screen.

**Change.** The latency is a variable (default 50 us, unchanged), settable by a
port's layer or the environment. Also `ios_report()`, one line of IPC state for
a watchdog.

**Tested.** SWBF3 with 2,000 us: 26 of 26 boots reach the title (before: 6 of
16 with audio on/off mixed). Default behaviour unchanged for other ports.

## 5. gx: a port may turn off the CP FIFO overflow interrupt (`gx_set_fifo_overflow`)

**Problem.** SWBF3's engine moves its FIFO breakpoint only from its retrace
callback, once the next frame is complete. Entering one menu it sometimes
writes a whole FIFO lap past the breakpoint; the overflow interrupt then
suspends the GX thread, which is the thread that would complete the frame:
a deadlock (the window still presents, the game's frames and audio stop).

**Change.** `gx_set_fifo_overflow(bool)` (default true, unchanged). With it
off, `cp_overflow()` is never true: the writer is not suspended and the
held bursts (already copies on the host) keep growing until the breakpoint
moves. Also more state in the one-time "FIFO filled up" log line
(watermarks, breakpoint, pointers, CP control).

**Tested.** SWBF3: the freeze, seen in about half the menu walks, gone in
all walks since (see the port's bringup log, B12).

## 6. video: `video_inject_stick(sx, sy)`, the Nunchuk stick for scripted / mapped input

**Problem.** `video_inject` carries buttons and the pointer but not the
Nunchuk's stick, so a port cannot map a gamepad (seen as a Classic
Controller) onto a Remote + Nunchuk game.

**Change.** A stick value that wins over the keys' while it is the larger.

## 7. Overrides by guest address (`rt_override`, `--overrides FILE`, `--override ADDR=on|off`)

**Problem.** `ppc_hook` replaces a function by name, with no switch: a port
that rewrites game functions natively cannot A/B them against the
recompiled originals, and unnamed functions cannot get a slot.

**Change.** Hook files also take a guest address (8 hex digits) for a
function without a name. `rt_override(addr, what, fn, on)` registers a
native replacement by address and returns the original;
`rt_game_install` installs the enabled ones after the layers and logs each
(`override 804CF6A8 KPADSetSensorHeight: off`). Switches come from
`--overrides FILE` (`ADDR=on|off` lines) and `--override` (later wins).
