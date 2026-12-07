# Engine plan: from Wii emulation to a native engine

Goal: a fully open, better and faster SWBF3 that no longer depends on the Wii SDK or emulated hardware.

How we get there is the route projects that shipped have taken: Ship of Harkinian, Zelda64Recomp, Unleashed Recompiled, Dusklight. They keep the game's recompiled logic (AI, Havok physics, scripts, UI, frontend: 30,077 functions) and replace the platform underneath it with native code. Then they rewrite individual subsystems natively once they are measured and understood.

A ground-up new engine would mean reimplementing all gameplay first, which is years of work, so we replace pieces bottom-up instead.

## Language
**C++** for the engine and runtime. The recompiled output, wiikit, NVRHI and the FidelityFX, Streamline and XeSS SDKs are all C++, so Rust would put an FFI boundary around every replaced function. Standalone tools (asset converters, packers, the launcher) may be written in Rust.

## Prerequisites
1. **Override table keyed by guest address.** Any recompiled function can be replaced by a native one, each with an on/off switch (config file + command line). This lets every replacement be A/B tested against the original. Start from wiikit's hook mechanism (`config/swbf3-hooks.txt`).
2. **Measurement.** The autotest harness is ported to wiiboot (branch `perf`): boot, menu and match reached; fps; game-thread ms per second; hangs with stacks; screenshots. No replacement merges without a before/after run.

## Stage 1: native platform layer (replaces the Wii SDK and emulated hardware)
Written from public SDK docs and observed behaviour.

| # | subsystem | today (wiikit) | native replacement | wins |
|---|---|---|---|---|
| P1 | Input | Bluetooth/WPAD emulation fed by SDL | SDL3 straight into the game's KPAD/WPAD reads; PC-native actions (mouse aim, rebinding, pads) | real PC controls, no pointer emulation |
| P2 | Disc / NAND | emulated DVD drive + IOS | direct host file I/O and a mods overlay; saves in a user folder | no I/O races (bug B8 was one), faster loading |

P2 status: disc reads are native (`DVDReadPrio`, `hwStreamReadAsync`; loads 33-45% faster, bringup_log "P2"); NAND is still the emulated IOS.

| P3 | OS threads / alarms / interrupts | emulated decrementer and interrupt delivery | host threads and timers | stability, lower CPU overhead |
| P4 | Audio (AX/DSP) | emulated DSP | native mixer on SDL3 audio; game streams decoded on the host | correct audio, more voices, no DSP emulation cost |
| P5 | Video / GX | game FIFO, then wiikit decoder, then GL | the game's draw list (803E5E64) and skinning palette (803E2784) are overridden to submit straight to the new backend (`renderer` branch: NVRHI Vulkan/D3D12). The FIFO path stays as the fallback and as the reference to diff against | speed, per-object motion vectors for FSR/DLSS/XeSS, HD assets |

## Stage 2: faster
1. Compiler: the build is MinGW `-O1` today. Measure `-O2`/`-O3`, LTO and clang (branch `perf`, docs/perf.md).
2. Profile the game thread during a match. Rewrite only the functions the profiler names, as native overrides through the table.
3. Threading: split rendering and audio fully off the game thread; consider parallel animation posing. Keep game logic deterministic.
4. Havok stays recompiled. Replacing physics changes how the game plays.

## Stage 3: better
Renderer milestones are R1–R5 in docs/renderer_plan.md:
- render scale, MSAA, anisotropic filtering;
- widescreen with a 16:9 HUD;
- FSR 2/3, then FSR 4, DLSS and XeSS (after their licences are checked);
- Dolphin-format HD texture packs.

Gameplay fixes are rewritten natively as overrides:
- AI navigation on converted maps;
- the Polis Massa AI loop;
- saber-deflection tuning;
- the scoreboard in story mode.

Content goes through the mods system (branch `mods`).

## Publishing policy (decided 2026-12-06)
- **Platform layer, renderer, tools and docs:** ours, published.
- **Hand-written native rewrites of game functions:** published, like decomp projects do. The owner accepted the takedown risk. Each rewrite credits the guest address and symbol it replaces.
- **Bulk generated code, the DOL and game assets:** never committed. Users regenerate from their own disc.
