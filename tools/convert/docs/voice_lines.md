# Replacing a SWBF3 voice line

`scripts/voice_line.py` turns any 16-bit PCM WAV (another game's line, a recording, future TTS
output) into a drop-in replacement for one named SWBF3 line, and sets that line's subtitle.
Mod `73-bf2-chatter-vo` uses it for a Battlefront II (2005) clone line and a droid line.

```sh
py -3 -I tools/convert/scripts/voice_line.py --data <DATA> --out mods/NN-name/disc \
    --line mpl_122_clntr --wav take_cover.wav --text "Take cover!"
```

## Finding the line

Voice lines are `sound_wi_v6/english/<name>.dsp`: mono DSP-ADPCM at 22,050 Hz (`docs/dsp.md`).
The string tables `strings_wi_v12/english/strings_*.bs` link text to sound: each entry has
text, speaker and sound name. Dump them and search by text or name:

```sh
py -3 tools/bs_strings.py dump <DATA>/files/assets/bf/strings_wi_v12/english/strings_global.bs -o global.tsv
grep -i "spread out" global.tsv
# 11452  0xaac37a92  STR_SPEECH_MPL_122_CLNTR  Spread out!  STR_CHRNAME_REPCLONETROOPER  mpl_122_clntr  0
```

Names: `mpl_NNN_<who>` are in-match chatter (`clntr` clone trooper, `clnld` clone leader,
`drdtr` battle droid, `rebtr`, `strmp`, ...), `pNNN_<planet>_...` objective lines. With
`WIIKIT_DISCLOG=1` the log shows which lines a run read from disc (`disc: .../english/<name>.dsp`).

**Many English lines on this disc are placeholders.** 2,994 of the 22,982 `english/*.dsp` files
are byte-identical: a synthetic voice saying "This is a blank placeholder sound" (heard with a
speech recogniser). That includes 879 of the 1,034 clone trooper (`*_clntr`) lines, among them
`mpl_060/122/189/201/207_clntr` and `mps_338_clntr`.
These are the lines worth replacing. The same file is the one `voice_line.py` measures the
target level from, so for a placeholder pass `--gain` (or check that `auto` lands near the
level of real lines of the same speaker).

## What the script does

1. Decodes the target line (`dsp decode`) to measure it.
2. Reads the WAV (mono, or stereo averaged), trims silence below -50 dBFS at both ends
   (`--no-trim` keeps it).
3. Loudness: scales the input so the RMS of its active part (20 ms blocks within 40 dB of the
   loudest) equals the target's, lowered if the peak would pass -1 dBFS. `--gain <dB>` instead
   applies a fixed gain.
4. `dsp encode --like <target>`: resampled to the target's rate (22,050 Hz for VO), the
   target's loop flag and 32-byte padding.
5. `--text`: every entry of every `strings_*.bs` whose sound is that line gets the new text, as
   rows (file, `0x` hash, text) appended to the mod's `string_edits.tsv` (`--string-edits`; default
   next to `--out`). `setup_run.py` applies all mods' rows to one copy of each table, so subtitle
   changes of several mods stack (`docs/MODDING.md`, "Composable string edits").

Length may differ from the original (the game plays the file it finds; the 0.7 s BF2 line
replaced a 3.4 s one without trouble).

## Rules and limits

* Output goes to the mod's `disc/`; DATA is never written. Do not commit the WAV or the output.
* Two mods that change the same line: the later folder wins, for the sound and for the subtitle.
* TTS or recordings of real people: only use voices you have the right to use.
* Input other than 16-bit PCM: convert first (`ffmpeg -i IN -c:a pcm_s16le OUT.wav`).

## Checking that it plays

Run with `WIIKIT_AXTRACE=0:<frames>` and compare the trace with the new file's own decode:

```sh
dsp decode mods/NN-name/disc/assets/bf/sound_wi_v6/english/<line>.dsp new.wav
py -3 -I tools/convert/scripts/ax_match.py <run>/axtrace.txt new.wav --min-amp 1024
```

The trace's last samples are the voice's decoded samples before rate conversion, so the
4-sample match works for 22,050 Hz lines as for 32 kHz ones: on a Hoth match it found the
shipped rebel lines `mpl_122_rebtr` (125 voice frames) and `mpl_201_rebtr` (539) where the
disc log shows them read, and not `mpl_189_rebtr`, which that run did not read. Chatter plays only when its event happens near
the player (`mpl_122` "Spread out!" fires around grenades), so a scripted match may or may not
trigger it; the disc log tells you whether it was loaded at all.
