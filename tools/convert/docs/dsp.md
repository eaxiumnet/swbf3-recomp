# SWBF3 (Wii r2.91120a) `.dsp` audio

Measured on the retail disc tree, `files/assets/bf/sound_wi_v6/**` (read-only), with
`dsp scan` over **all 35,017 files**. Every file parsed; every file passes the checks below.

## Summary

Every `.dsp` is a **standard Nintendo DSP-ADPCM file**: a 0x60-byte big-endian header,
**one channel**, then 8-byte ADPCM frames. There is no stereo/interleaved variant: the
`*_stereo_mix.dsp` cutscene mixes are mono too (one header, one coefficient set, a data
length that fits one channel). So: interleave = none, channels = 1.

| | |
|---|---|
| Header | 0x60 bytes, big-endian, layout below |
| Channels | 1 (all 35,017) |
| Frame | 8 bytes = 1 header byte `predictor << 4 | scale` + 7 bytes = 14 signed 4-bit samples, high nibble first |
| Rates | 22,050 Hz: 21,924 files; 32,000 Hz: 13,090; 44,100 Hz: 2; 48,000 Hz: 1 |
| Rate by folder | `english/` VO: 20,939 at 22,050, 2,043 at 32,000. `shared/` (SFX, music, speech): 32,000, except `hit_reacts*` (931 at 22,050) and a few dozen speech/react files |
| Loop flag | 1 on 34,979 files, 0 on 38 (36 `speech/ingame_signposting/l00*` lines, `footsteps_trooper/c5.dsp`, `weapons/ground_turret/wpn_hothdishlaser3.dsp`) |
| Loop range | always `loop_start = 2` (first sample) and `loop_end = num_nibbles - 1` (last sample) |
| Length | 0.028 s to 667 s; median 1.26 s |
| File size | `0x60 + ceil(nibbles / 2)` exactly (9,681 files), or that plus 1..31 zero bytes so the file is a multiple of 32 bytes (25,336 files). 8,503 files are not 32-byte aligned, so the engine does not need the padding. Padding bytes are zero (checked on 800 random padded files) |

The loop flag is **set on one-shot sounds** (menu clicks, voice lines, weapon shots), so
whether a sound repeats is decided by the game's sound data (`sound.war` events), not by
this flag. A replacement should copy the flag of the file it replaces (`dsp encode --like`).

## Header layout

| Offset | Size | Field | SWBF3 value |
|---|---|---|---|
| 0x00 | u32 | sample count | any |
| 0x04 | u32 | nibble count (incl. 2 frame-header nibbles per 14 samples) | always `16 * (samples / 14) + (samples % 14 ? samples % 14 + 2 : 0)` |
| 0x08 | u32 | sample rate (Hz) | 22050 / 32000 / 44100 / 48000 |
| 0x0C | u16 | loop flag | 1 (34,979) or 0 (38) |
| 0x0E | u16 | format | 0 (ADPCM), all |
| 0x10 | u32 | loop start (nibble address) | 2, all |
| 0x14 | u32 | loop end (nibble address) | nibble count - 1, all |
| 0x18 | u32 | current address (nibble) | 2, all |
| 0x1C | 16 x s16 | coefficients: 8 pairs (a1, a2), 5.11 fixed point | per file |
| 0x3C | u16 | gain | 0, all |
| 0x3E | u16 | initial predictor/scale | = the first data byte, all |
| 0x40 | s16 | initial history 1 | 0, all |
| 0x42 | s16 | initial history 2 | 0, all |
| 0x44 | u16 | loop predictor/scale | = initial ps when the loop flag is 1; **0 when it is 0** (30 of the 38; the other 8 have ps = 0 anyway) |
| 0x46 | s16 | loop history 1 | 0, all |
| 0x48 | s16 | loop history 2 | 0, all |
| 0x4A | 22 bytes | reserved | zero, all |
| 0x60 | | ADPCM frames | |

Decoding (standard): for each frame, `scale = 1 << (ps & 15)`, `(c1, c2) = coefs[ps >> 4]`,
then for each nibble `n` (sign-extended), `s = clamp16((n * scale << 11) + 1024 + c1*h1 + c2*h2) >> 11)`,
`h2 = h1, h1 = s`. Histories start at 0.

## Verification

- **Decoder against an independent one.** `scripts/crosscheck_dsp.py` decodes 40 random
  files with `dsp decode` and with the repository's own Python decoder
  (`tools/dsp_check.py`): **40 of 40 identical**, sample for sample. (`dsp_check.py`
  stops at the last whole 8-byte frame, so on unpadded files it leaves out the final
  partial frame; the script compares the samples it does decode.)
- **Round trip.** `dsp roundtrip` decodes an original, re-encodes the PCM with the original's
  rate, loop flag and padding convention, and compares. On 120 files (all of `hud/`,
  ground-turret weapons, a non-looped footstep and VO line, music): **120 of 120 have
  identical header fields** (sample and nibble count, rate, loop flag, format, loop
  start/end, current address, gain, histories, reserved bytes) **and identical file size**;
  re-decoded audio vs the original's decode: **SNR mean 42.5 dB, worst 28.5 dB**.
  Coefficients, `ps` and `loop ps` differ by nature: they come from the encoder's own
  coefficient search (a re-encode of decoded ADPCM cannot recover Nintendo's), and `ps`
  is the first frame's header byte.
- **In the game.** `mods/70-bf2-menu-sound` replaces `shared/sounds/hud/gui_select.dsp`
  (32 kHz) with a Battlefront II sound encoded by `dsp encode --like`. With
  `WIIKIT_AXTRACE`, `scripts/ax_match.py` found the AX voice output equal to the new file's
  own decode at every menu A press (540 voice frames, 4-sample runs) and the original
  sound nowhere. See the README.

## Encoder

`dsp encode` is a Rust port of jackoalan's gc-dspadpcm-encode (`grok.c`, MIT), which follows
BrawlLib's AudioConverter: a coefficient search over the whole signal (8 predictor pairs),
then per frame the best of the 8 predictors with the smallest scale that fits. Input WAV is
averaged to mono and resampled (windowed sinc) to the target rate. The header follows the
SWBF3 conventions above; `--like REF.dsp` copies rate, loop flag and the 32-byte padding
choice from the file being replaced.
