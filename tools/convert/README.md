# tools/convert: Battlefront (2004) / Battlefront II (2005) content to SWBF3 (Wii)

A standalone Rust workspace of converters that read **your own copy** of Star Wars
Battlefront (2004) and Star Wars Battlefront II (2005) and write files in the formats of
Star Wars Battlefront III (Wii r2.91120a), for mods of swbf3-recomp (`docs/MODDING.md`).

**No game data is in this repository, and none may be added.** The tools read your
discs/installs and write to folders you choose; the mods run them at build time and their
output (`mods/*/disc/`, `mods/*/work/`) is git-ignored. WAVs, JSON dumps and converted files
stay on your machine.

## Build

```sh
cd tools/convert
cargo build --release          # target/release/{dsp,lvlsnd,odf}
cargo test --release           # unit tests (synthetic data only)
```

## Getting the inputs out of your discs

Extract with archive tools; never run an installer or game executable for this.

| Your copy | How | The LVL folder (`SWBF1_LVL` / `SWBF2_LVL`) |
|---|---|---|
| Battlefront II, PS2 disc image | `7z x Battlefront2.iso DATA/_LVL_PS2` | `.../DATA/_LVL_PS2` (holds `CORE.LVL`, `SIDE/`, `SOUND/`) |
| Battlefront II, PC install | copy of your install | `.../GameData/data/_LVL_PC` |
| Battlefront, PC discs (InstallShield) | copy `data1.hdr` and `data1..5.cab` of the 3 discs into one folder (`7z e`), then `unshield -d bf1 x data1.cab` | `bf1/Game_Files/GameData/Data/_LVL_PC` |

Tested inputs: Battlefront II **PS2** (PAL, SLES-53501) and Battlefront **PC** (2004).
The readers also handle PC and Xbox LVLs of either game (same chunk formats; IMA ADPCM
audio), but a BF2 PC install was not available to test.

## `dsp`: SWBF3 audio

SWBF3's sounds are loose Nintendo DSP-ADPCM files under `assets/bf/sound_wi_v6/`. The
exact format, measured on all 35,017 shipped files, is in [docs/dsp.md](docs/dsp.md).

```sh
dsp info FILE.dsp...                     # header fields
dsp scan <DATA>/files/assets/bf/sound_wi_v6 --csv headers.csv   # statistics, read-only
dsp decode IN.dsp OUT.wav
dsp encode IN.wav OUT.dsp --like <the .dsp you replace>         # rate, loop flag, padding of REF
dsp encode IN.wav OUT.dsp --rate 32000 [--loop 1] [--pad32]
dsp roundtrip PATH... [--limit N]        # decode -> re-encode -> compare header, size, SNR
dsp find CAPTURE.wav SOUND.dsp           # where a sound occurs in a WIIKIT_AUDIODUMP capture
```

Stereo input is averaged to mono (every SWBF3 `.dsp` is mono) and resampled to the target
rate. Checks: `scripts/crosscheck_dsp.py` compares `dsp decode` with the repository's
independent Python decoder (`tools/dsp_check.py`) on real files (40/40 identical);
`dsp roundtrip` on 120 files: identical header fields and size, SNR 42.5 dB mean.

## `lvlsnd`: Battlefront sounds to WAV

```sh
lvlsnd list LVL...
lvlsnd extract --out DIR --dict <LVL>/SIDE --dict <LVL>/CORE.LVL ... <LVL>/CORE.LVL <LVL>/SOUND
```

Reads every SampleBank and Stream (`SoundBankList`/`StreamList`) of the given LVLs and
writes `DIR/<lvl>/<bank>/<name>.wav` plus `DIR/index.tsv` (lvl, bank, id hash, name, how
the name was found, format, channels, rate, seconds, file). Decodes PS2 SPU2 ADPCM (mono, and
stereo streams in 16 KiB left/right blocks), PC 16-bit PCM and IMA ADPCM (mono and stereo;
stream substreams become `__sub0`, `__sub1` files). The stereo layouts follow openbf's
measurements; on a PS2 stereo stream the decoded channels run on without jumps across the
16 KiB block joins (a wrong left/right pairing would break there), but no stereo file was
checked by ear.

Names: the game stores sample ids and sound names as hashes only. Candidates come from the
printable strings of the `--dict` LVLs (the ODF sound names, e.g. `rep_weap_inf_rifle_fire`)
and `--names` text files, plus numbered variants. A sample whose id has no match takes the
name of the `snd_` sound property that plays it (`name__N` for the N-th sample of a
property). The rest keep their hash. Results on the tested copies:

| Copy | WAVs | Hours | Named by id / by property / hash only |
|---|---|---|---|
| BF2 PS2: `CORE.LVL` + `SOUND/*.LVL` | 23,004 | 12.3 | 790 / 9,352 / 12,862 |
| BF1 PC: `core.lvl` + `Sound/*` (`common.bnk` holds all map samples) | 2,858 (2,830 samples; music substreams split) | 4.7 | 266 / 903 / 1,661 |

## `odf`: unit and weapon stats

```sh
odf dump <LVL>/SIDE <LVL>/INGAME.LVL -o classes.json      # every entc/wpnc/ordc/expc class
odf unit rep_inf_ep3_rifleman <LVL>/SIDE <LVL>/INGAME.LVL -o unit.json
odf map mapping.json <LVL>/SIDE <LVL>/INGAME.LVL -o res_edits.tsv
```

`dump` lists each class (LVL, kind, name, BASE, props in file order). Property keys are
hashes in the munged files; `crates/odf/keys.txt` names 673 of the 930 key hashes of the two
games' side LVLs (unknown keys print as `#xxxxxxxx`). `unit` resolves a soldier's BASE chain,
its `WeaponName` list, each weapon's chain and its ordnance's chain, and writes normalized
stats with units in the field names (`shot_delay_s`, `bolt_velocity_m_s`, `damage`, BF2's
time falloff, spreads in degrees, health, speeds). The numbers match openbf's reverse-
engineered BF2 rifle (80 damage, 0.2 s, 50 rounds, 160 m/s for 0.8 s).

`map` turns a mapping (BF unit or weapon -> SWBF3 `gunInfo`) into SWBF3 field edits:

| SWBF3 `fireInfo` field | from |
|---|---|
| `bulletDamage` | ordnance `MaxDamage` / BF trooper `MaxHealth` x SWBF3 trooper `fullhealth` (SWBF3 health is about 1-2, BF's hundreds) |
| `autoFireTime`, `manualFireTime` | weapon `ShotDelay` (seconds per shot) |
| `clipSize` | `RoundsPerClip` |
| `bulletSpeed`, `bulletExpireTime` | ordnance `Velocity` (m/s), `LifeSpan` (s) |
| `inaccuracyMax`, `inaccuracyIncreasePerBullet`, `inaccuracyDecreaseRate` | tan of `SpreadLimit`, `SpreadPerShot`, `SpreadRecoverRate` (opt-in; the two spread models differ) |

Its rows (gun, block, field, value, source) prefixed with the `.war` path are the rows of a
mod's `res_edits.tsv`; `tools/setup_run.py` applies all enabled mods' rows to one decompiled copy and
compiles once (`tools/res_edits.py`, `docs/MODDING.md` "Composable `.res` edits"), so
`71-bf2-rifles` stacks with `60-bolt-range`.

## Elite Squadron (PSP) sounds: `scripts/psp_es.py`

```sh
PSP_ES_DIR=<extracted PSP_GAME/USRDIR> py -3 -I scripts/psp_es.py sfx OUT [name_part ...]   # GMSND.ASR VAG effects
PSP_ES_DIR=... FFMPEG=<ffmpeg >= 4> py -3 -I scripts/psp_es.py stream OUT G2S S2G             # SOUNDS/STREAMS/*.AT3
```

`sfx` walks the Asura container's `RSCF` type-3 resources (Sony VAGp, PS-ADPCM mono, mostly
11,025 Hz) and decodes them; `stream` has ffmpeg decode the ATRAC3+ streams (stereo 44.1 kHz).
The old ffmpeg builds that lack ATRAC3+ are refused (`-version` checked).

## Voice lines: `scripts/voice_line.py`

Any 16-bit WAV -> a named SWBF3 line: trim, loudness match (to the target, or `--level-from`
other lines when the target is a placeholder), `dsp encode --like` the target, and the
subtitle in every `strings_*.bs` entry that plays the line. See `docs/voice_lines.md`.

## The mods built with these tools

| Mod | What | Needs | Checked |
|---|---|---|---|
| `mods/70-bf2-menu-sound` | menu select sound (`hud/gui_select.dsp`) becomes BF2's `shell_menu_accept` from `CORE.LVL` | `SWBF2_LVL` | served (`WIIKIT_DISCLOG`), and **played**: with `WIIKIT_AXTRACE`, `scripts/ax_match.py` found the AX voice output equal to the new file's decode at every menu A press (540 voice frames); the original sound never |
| `mods/71-bf2-rifles` | DC-15, E-5, E-11, A280 take BF2's rifle damage, rate, clip, bolt speed and life | `SWBF2_LVL`, `FRD_RESCOMP` | the build decompiles its own `guninfomgr.war`: only the 24 mapped lines differ; served, and an Instant Action match loads and plays (no fatal log lines). Feel in combat not judged |
| `mods/72-es-sounds` | Elite Squadron (PSP) menu clicks (`gui_updown`, `gui_barred`, `gui_back`) and its G2S/S2G/H2S/S2H transition stings on the ship exit/reentry and hyperspace sounds (`mapping.tsv`) | `PSP_ES_DIR`, `FFMPEG` | menu half served and **played**: in an `WIIKIT_AXTRACE` menu walk + match, `ax_match.py --min-amp 1024` found the new `gui_updown` (126 voice frames, at the DOWN presses) and `gui_barred` (546) and neither original; `gui_back` was served but not pressed. Stings built, never served: no scripted run flies a ship out of atmosphere or through hyperspace |
| `mods/73-bf2-chatter-vo` | clone (`mpl_122_clntr`, a placeholder on this disc) and droid (`mpl_122_drdtr`) "Spread out!" become BF2's clone and droid "Take cover!", loudness-matched, subtitles changed (`docs/voice_lines.md`) | `SWBF2_LVL` | served (both lines and `strings_global.bs`) and **played**: on a Bespin match the AX trace (`ax_match.py --min-amp 1024`) shows the new clone line (1,078 voice frames, several times from 161 s) and droid line (2,680, from 141 s), the original droid line never. The placeholder's own samples also show (from 239 s): 2,994 lines share that recording, so another placeholder line played. Chatter fires by chance: 1 of 11 scripted matches read both lines. Subtitle on screen not checked |

All are off by default. Build and run:

```sh
SWBF2_LVL=<your LVL folder> FRD_RESCOMP=<rcases tool folder> \
  py -3 tools/setup_run.py --data <DATA> --run <run> --enable 70-bf2-menu-sound --enable 71-bf2-rifles --build
```

`scripts/convtools.py` finds the binaries (`CONVERT_BIN`, default `target/release`, built
with cargo when missing). `scripts/run_min.ps1` runs wiiboot with a script and the window
minimised (frame dumps of a minimised window are black; on a busy machine start the script's
inputs later, the times are wall-clock).

## Credits and licences

This workspace is MIT, like swbf3-recomp. It contains code adapted from:

- **openbf** by sprucey149, https://github.com/sprucey149/openbf, MIT
  (`LICENSES/openbf.txt`). The `zero` crate's chunk walker, FNV hash with the game's byte
  fold, sound bank / stream `info` parser, config tree and class PROP layout, and the SPU2
  and IMA decoders are adapted from its `mungefs` and `bake` crates; its analysis notes
  (`re-sound-banks.md`, `re-sound-global.md`, `re-blaster-damage.md`) are the format and
  semantics reference. ODF key names in `keys.txt` were found by hashing identifiers that
  appear in openbf's source and notes.
- **gc-dspadpcm-encode** by Jack Andersen (jackoalan),
  https://github.com/jackoalan/gc-dspadpcm-encode, MIT (`LICENSES/gc-dspadpcm-encode.txt`).
  `crates/dsp/src/grok.rs` is a Rust port of its `grok.c` (which credits BrawlLib's
  AudioConverter).
- Format references, no code taken: the DSPADPCM header as documented at
  https://wiki.axiodl.com/w/DSP_(File_Format); swbf-unmunge (PrismaticFlower, MIT) for the
  munged-file landscape. centrevilletech/battlefront-eternal (GPL-3) was not used.
- Elite Squadron container and audio facts (Asura chunks, RSCF sounds, VAGp, AT3 headers)
  come from our own analysis of the PSP game (`asura.py` / `at3.py`, same authors, MIT);
  `scripts/psp_es.py` is a trimmed copy. ffmpeg (LGPL/GPL, not included) decodes ATRAC3+.
- `FrdEmbeddedResCompiler` / `FrdEmbeddedResDecompiler` by rcases (SWBF3 modding
  community) compile the `.res` edits; not included, see `docs/MODDING.md`.

Star Wars Battlefront, Battlefront II, Battlefront III and Battlefront: Elite Squadron and their sounds and data belong
to Lucasfilm / Disney and their developers (Pandemic Studios, Free Radical Design, Rebellion).
This is a non-profit fan project; the tools only convert copies you own, on your machine.
