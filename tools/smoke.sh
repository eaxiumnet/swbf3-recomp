#!/bin/sh
# Smoke test: boot -> profile "A" -> Play -> Arcade -> Instant Action -> Instant
# Play -> a match, by SWBF3_SCRIPT. Pass: the title, a match started, the game
# still making frames (no freeze) and some sound in the mix.
# Needs the profile "A" in the run folder's NAND (docs/bringup_log.md, "New profile").
#   tools/smoke.sh [secs]     (default 170; log, wav and frames in <run>/smoke/)
SECS=${1:-170}
REPO=$(cd "$(dirname "$0")/.." && pwd)
RUN=${RUN:-$REPO/../SWBF3_work/recomp/run}
OUT=$RUN/smoke
P="@-0.95,-0.95"   # the pointer parked off the menus, so the real mouse can't hover one
export SWBF3_SCRIPT="10:A+B$P:0.4;14:A$P:0.2;18:A$P:0.2;21:DOWN$P:0.15;22:DOWN$P:0.15;23:A$P:0.2;26:DOWN$P:0.15;27:A$P:0.2;31:Z$P:0.3;34:DOWN$P:0.15;35:A$P:0.2;110:A$P:0.2;116:A$P:0.2;122:A$P:0.2;128:A$P:0.2"
export WIIKIT_NOFOCUS=1 WIIKIT_PERF=1 WIIKIT_AUDIODUMP=$OUT/audio.wav
export PATH=/c/ProgramData/mingw64/mingw64/bin:$PATH
cd "$RUN" || exit 1
rm -rf "$OUT"; mkdir -p "$OUT/frames"
"${EXE:-$REPO/build/cmake-gcc/wiiboot.exe}" extract --nand nand --fonts fonts --keys "$REPO/config/keys.txt" --overrides "$REPO/config/overrides.txt" \
    --symbols "$REPO/build/recomp/symbols.tsv" --window 1280x720 --dump "$OUT/frames" --dump-every 600 \
    --quit-after "$SECS" > "$OUT/smoke.log" 2>&1
grep -E "^perf:" "$OUT/smoke.log" | tail -3
py -3 "$REPO/tools/wavstats.py" "$OUT/audio.wav"
fail=""
grep -q "STR_NET_LAN" "$OUT/smoke.log" || fail="$fail title"
# the engine prints this at the frontend and again when a match starts
[ "$(grep -c 'Averages have been reset' "$OUT/smoke.log")" -ge 2 ] || fail="$fail match"
# a freeze (B12) still presents, but the game's frames stop: want >= 25 fps on average
frames=$(sed -n 's/^video: \([0-9]*\) frames.*/\1/p' "$OUT/smoke.log")
[ -n "$frames" ] && [ "$frames" -ge $((SECS * 25)) ] || fail="$fail frames(${frames:-none})"
py -3 "$REPO/tools/wavstats.py" "$OUT/audio.wav" | grep -q "seconds with sound: 0/" && fail="$fail silent"
grep -qiE "rt_die|PPCHalt|guest read at|guest write at" "$OUT/smoke.log" && fail="$fail fatal"
if [ -z "$fail" ]; then echo "SMOKE PASS ($OUT)"; else echo "SMOKE FAIL:$fail ($OUT/smoke.log)"; exit 1; fi
