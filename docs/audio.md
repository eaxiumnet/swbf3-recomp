# Audio (P4): native AX, stream slots, status

Branch `audio`, 2026-12-06. Code: `src/swbf3_audio.cpp`. Switches: `config/overrides.txt`
(and `wiiboot --override ADDR=on|off`). Captures (WAV and logs, never in git):
`<work>/SWBF3_work/recomp/audio_caps/`.

## How the game makes sound

- **SDK.** The game uses the Aug 2007 RVL AX through its own `soundHW` layer.
  The sound HW init (80462280) calls AIInit and then `AXInitSpecifyMem(40, 0x7440 bytes)`
  (804AC5A4). It follows with `MIXInit` (804B1C60, 0x70 bytes per voice) and three pools:
  - 40 channel objects of 0xB8 bytes at 80A3C450;
  - 20 stream records of 0x38 bytes at 80A3C8D0;
  - 4096 entries of 4 bytes at 80A3A770.
- **Frames.** AX mixes a 3 ms frame of 96 samples at 32 kHz. On every AI DMA block,
  `__AXOutAiCallback` (804ADF40) calls `__AXOutNewFrame` (804ADCE0), which syncs the PBs,
  builds the command list (`__AXNextFrame`) and mails `0xBABE0080` plus the list's address
  to the DSP.
- **Voice API.** The `AXSetVoice*` functions are the unnamed block 804AF518..804AFF48
  ("used by sound").
- **Sound data.** All sound is loose `.dsp` files (standard DSPADPCM, mono, 32 kHz) under
  `assets/bf/sound_wi_v6/{shared,english}`. The emptied `sounds_wii.pak` and the missing
  `pak/wii/snd_*.pak` are only warnings.
  - Short effects are loaded whole.
  - Music, lines, cutscenes, engines and ambience are **disc streams**.
- **Stream slots.** Streams draw from a slot table in the DOL's data at 806481D0 (two
  categories):
  - `"DSP streams"` with **15** slots. This is the old PC port's "15 stream slots all in
    use".
  - `"WSS streams"` with 0 slots.

  The manager init (8042653C) sums the categories into its slot array (`*809BA414`). The
  allocator (8042681C) takes the first free slot in the sound's category, or returns 0.

## The emulated path (wiikit), measured

wiikit already mixes in C++: `ax.cpp` runs the command list that the game mails. What it
emulates is the DSP's boot and mail handshake, its interrupt, and the AI DMA pacing on the
clock thread. Output goes to SDL3 at 32 kHz, and SDL resamples to the device rate.

| run (200 s, menu walk + Instant Action) | WAV | per-scene RMS (10 s windows) | clipping | stale blocks |
|---|---|---|---|---|
| `emu_a` (wiikit DSP model) | 195 s | title -26.4 / -23.7, menus -24.0 / -26.0, load -36, match -24.5 | 0 | 1 |

- **No garble.** No clipping. Clicks appear only at load transitions, where the frame
  dump also shows the cut.
- **Silence after selecting Story was a freeze.** The first capture (`emu_base`) went
  silent from the PLAY menu on. The frame dump shows the game frozen (B12, a GX FIFO
  deadlock fixed on master). It was not an audio fault.
- **Correctness check.** `tools/dsp_check.py` decodes `music_main_title_rebel_blockade_runner_ph.dsp`
  on the host and lines it up with the title capture:
  - envelope correlation about 0.70, sample correlation 0.2 to 0.38 at the source's own
    pitch;
  - the title mixes other sounds over the music, so 1.0 is not expected;
  - a wrong rate or a garbled decode gives about 0.

## Native AX (on by default: 804B60C4, 804AE064)

- **What changed.** The DSP is no longer booted.
  - `__AXOutInitDSP` marks the task ready without `DSPInit` or `DSPAddTask`.
  - `DSPSendMailToDSP` takes the `0xBABE` header and then the list's address. It mixes the
    list at once with the same C++ mixer (`ax_command_list`), tells the AI model a frame is
    ready (`hw_ax_frame_mixed`, new in the wiikit patch), and sets the AX state to idle, as
    the DSP's resume callback would.
- **What the game keeps.** It still owns its voices, PB sync, aux callbacks (AXFX reverb
  and chorus run recompiled on the 96-sample aux buffers) and its frame cadence.
- **Resampler.** The polyphase resampler uses **our own** table: 4 x 128 phases x 4 taps,
  a Lanczos-2 windowed sinc at 0.5, 0.75 and 1.0 of Nyquist for the SDK's 8, 12 and
  16 kHz filters. Dolphin's GPL `dsp_coef.bin` is no longer needed. Set
  `SWBF3_AX_FILE_COEFS=1` to keep the file's table for A/B.
- **A/B.** The title and menu are deterministic. Same script, 10 s windows:

| window | emulated `emu_a` | native `nat_c` | native `nat_final` |
|---|---|---|---|
| 0-10 s (boot, title in) | -26.4 dB | -26.4 dB | -24.7 (20 s window) |
| 10-20 s title | -23.7 | -23.3 | |
| 20-30 s menus | -24.0 | -24.0 | -24.9 (20 s window) |
| 30-40 s menus | -26.0 | -26.1 | |
| title music vs source (sample corr, 12-17 s) | 0.378 | 0.374 | |
| frames mixed per second | about 333 | 333 (`native frames` counter) | 333 |
| WAV seconds / wall seconds | 195/200 | 181/200 (see below); 197/200 in `nat_s24` | 218/220 |

- **Slow frames under load.** The first native build (`nat_b`, 176 of 200 s) left
  wiikit's AI model believing no frame was ever pending. `hw_ax_frame_mixed` fixed that:
  since then no stale blocks are logged.
- **Not fixed.** On `nat_c`'s map (and in `fin20`) the native path mixed only 220-260
  frames/s through level loads and heavy match moments, against 333/s on other maps
  (`nat_s24`, `nat_final`). The AI schedule falls behind when the game thread is late; it
  does not skip blocks. The emulated path was not measured on those maps: both
  emulated runs on the new build crashed during the load (see Gaps).
- **Matches.** Native matches play SFX, music and lines at -14 to -27 dB, depending on the
  map and the fighting. Clipping is rare (at most 18 samples in 200 s) and is in both
  paths. Maps differ between runs (Instant Action picks one), so match levels are compared
  per scene, not sample by sample.
- **Switching back.** `804B60C4=off` and `804AE064=off` together restore the emulated DSP.
- **Output knobs (defaults unchanged).** `WIIKIT_AUDIO_BUFFER=N` sets the SDL device buffer in
  sample frames (default 256, about 5 ms; a larger one trades latency for safety against
  crackle when the game thread is late). `WIIKIT_AUDIO_RATIO=0` turns off the playback-rate
  control that holds the queue at 20 ms, to tell whether its constant small changes are what
  buzzes on sustained tones. The device's real format is logged at start.

## A2: disc-stream slots (on by default: 8042653C, 8042681C, 8042CA64)

- **Measured.** A busy match filled all **15/15** slots (`nat_c`). From that point new
  streams fail: lines, music, cutscene audio.
- **Slots.** 15 becomes **20** (`SWBF3_SOUND_STREAM_SLOTS`). It stops at 20 because the
  sound HW keeps 20 stream records (80A3C8D0), and in the logs one record is used per
  stream.
- **Reserve and copy cap.** When fewer than half the slots are free, the allocator refuses
  an engine, ambience or effect stream if:
  - `SWBF3_SOUND_STREAM_RESERVE` (6) or fewer slots are free, or
  - `SWBF3_SOUND_STREAM_DUP_CAP` (4) copies of that sound already stream.

  0 turns either rule off.
- **Who may be refused.** The kind of stream comes from the path the game's localiser
  (8042CA64) builds for it. Paths with `/english/`, `music`, `cutscene` or `/speech/` are
  lines, music or cutscenes and are never refused.
  - Shortcut: a sound's first stream is never refused, because its path is learnt as it
    opens.
- **Results.** `fin20` (the committed config, 20 slots, reserve and cap on) reached a
  match: peak 6 slots, 14 of 20 stream records left at the lowest, 0 refusals, stable.
  `tools/smoke.sh` passes on this build. `nat_final` ran this logic with 24 slots, before the cap was lowered to 20:
  peak 11 slots, 7 duplicate streams refused at the start of the match, the match stable.
  `nat_s24` (24 slots, no reserve): peak 14, stable. `story` (20 slots): menus fine.
- **Init runs once.** The manager init runs once, at boot, not per level. The
  classification is keyed by the sound record's address. A refusal by the reserve rule
  forgets that record's classification, so its next open learns the path again.
- **Credit.** The idea and numbers come from SWBF3-PC 0.4.3 (CREDITS.md). The
  addresses and code are ours, derived from the DOL.

## A1: 96 voices (off in code and in overrides.txt: 804AC5A4, 804B1C60)

- **What it does.** The override gives AX and MIX 96 voices from the game's own heap
  (803F0E68).
- **Why it is off.** With it on, every level load crashed: a guest write at 0x20 in
  `IPCInterruptHandler` (`nat_v96`, `nat_all`).
- **The engine side.** The engine's 40 channel objects are a separate pool. Adding a second
  block of 56 to it also crashed. Not done: re-pointing all three of the Wii's tables
  (80A3A770, 80A3C450, 80A3C8D0), and finding the AX-internal array that 96 overruns.
- **Measured need.** Peak voices were 19 of 40 in every match so far, with 0
  `AXAcquireVoice` refusals. The 40-voice cap was never reached.
- **Not done.** Removing the DSP-time voice culling (the game's "[SOUND] Wii sound audio
  frame used %d extra cycles" path).

## Tools

- `tools/audio_cap.sh NAME SECS [ENV=..]` runs a scripted menu-to-match run with
  `WIIKIT_AUDIODUMP`. `OVR="--override ADDR=off ..."` sets switches.
- `tools/wav_ab.py A.wav [B.wav]` gives per-window RMS, peak, silence, clipping and clicks,
  and the difference when given two files.
- `tools/dsp_check.py SOUND.dsp CAP.wav --from --to` correlates a capture with a sound
  decoded on the host.
- `SWBF3_AUDIOLOG=1` prints, every 5 s: voices (peak, refused), free channels, stream
  slots (peak, refused), stream records, native frames.

## Gaps

- **Cutscene audio (cs00a-cs00d) not checked: the Prologue crashes while loading.**
  The scripted walk picked PROLOGUE with the pointer at (-0.41, -0.56) on the Story
  screen. The game then resolved the cutscene streams `english/cs0_stereo_mix.dsp`,
  `cs0c_stereo_mix.dsp` and `cs0d_stereo_mix.dsp`, and the mocap for scene_00b/00c.
  Both runs crashed on the hyperspace loading screen, with any audio setting, so the crash
  is not in the audio code:
  - native audio (`prologue`): a guest write at 0x410 in `CAnimTree::Load`;
  - every audio override off (`prologue_emu`): a guest write at 0 in `hkPoolMemory`.

  The cutscene streams are lines (`/english/`), so the A2 reserve never refuses them.
- **Not a full AX API rewrite.** The game's own AX library still runs recompiled. It owns
  voice allocation, `AXSetVoice*` and PB sync. A native `AXSetVoice*` set means naming the
  block 804AF518..804AFF48 first. Native output is still SDL3 fed at 32 kHz through
  `audio.cpp`.
- **The AI interrupt cadence is still wiikit's clock thread.** That is the guest's only
  frame trigger.
- **Master is unstable on level loads, with all audio overrides off.** Two runs crashed
  while loading: `emu_b` (GPU-hang recovery, then a guest write at 0) and `emu_c` (null
  read in `CTickingComponent_MoveBg::Serialise`). This is not audio.
