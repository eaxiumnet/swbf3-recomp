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
