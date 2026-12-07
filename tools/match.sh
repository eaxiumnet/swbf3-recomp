#!/bin/sh
# One boot to an Instant Action match by SWBF3_SCRIPT (the smoke path), for
# renderer comparisons: title -> profile "A" -> Play -> Arcade -> Instant
# Action -> Instant Play -> match. Needs profile "A" in the run folder's NAND.
#   tools/match.sh NAME [secs] [wiiboot args...]   (default 170 s)
#   EXE=<wiiboot.exe> RUN=<run folder>; output in <run>/match_NAME/
NAME=$1; SECS=${2:-170}; shift; shift
REPO=$(cd "$(dirname "$0")/.." && pwd)
RUN=${RUN:-$REPO/../SWBF3_work/recomp/run}
EXE=${EXE:-$REPO/build/cmake-gcc/wiiboot.exe}
OUT=$RUN/match_$NAME
P="@-0.95,-0.95"   # the pointer parked off the menus
export SWBF3_SCRIPT="10:A+B$P:0.4;14:A$P:0.2;18:A$P:0.2;21:DOWN$P:0.15;22:DOWN$P:0.15;23:A$P:0.2;26:DOWN$P:0.15;27:A$P:0.2;31:Z$P:0.3;34:DOWN$P:0.15;35:A$P:0.2;110:A$P:0.2;116:A$P:0.2;122:A$P:0.2;128:A$P:0.2"
export WIIKIT_PERF=1
export PATH=/c/ProgramData/mingw64/mingw64/bin:$PATH
cd "$RUN" || exit 1
rm -rf "$OUT"; mkdir -p "$OUT/frames"
"$EXE" extract --nand nand --fonts fonts --keys "$REPO/config/keys.txt" --overrides "$REPO/config/overrides.txt" --symbols "$REPO/build/recomp/symbols.tsv" \
    --window 1280x720 --dump "$OUT/frames" --dump-every 600 --quit-after "$SECS" "$@" > "$OUT/match.log" 2>&1
grep -E "^video: [0-9]|^gx: " "$OUT/match.log"
grep -E "^perf:" "$OUT/match.log" | tail -1
echo "frames: $OUT/frames (check the last ones show the match)"
