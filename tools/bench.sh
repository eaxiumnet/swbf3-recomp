#!/bin/sh
# Match benchmark on a fixed map: boot -> Instant Action -> Hoth, Conquest,
# Galactic Civil War, planet only -> auto-assigned faction -> spawn, then
# WIIKIT_PERF's fps and game-thread times over BENCH_FROM..SECS s (the game
# stands still; the AI plays). Needs the profile "A" in the NAND (as smoke.sh).
#   tools/bench.sh [secs]      (default 200; log in <run>/bench/bench.log)
SECS=${1:-200}; FROM=${BENCH_FROM:-150}
REPO=$(cd "$(dirname "$0")/.." && pwd)
RUN=${RUN:-$REPO/../SWBF3_work/recomp/run}
OUT=$RUN/bench
P="@-0.95,-0.95"; H="@-0.27,-0.42"   # pointer parked; pointer on Hoth in the map list
export SWBF3_SCRIPT="10:A+B$P:0.4;14:A$P:0.2;18:A$P:0.2;21:DOWN$P:0.15;22:DOWN$P:0.15;23:A$P:0.2;26:DOWN$P:0.15;27:A$P:0.2;31:-$H:0.5;32:A$H:0.2;36:-$P:0.2;38:A$P:0.2;41:DOWN$P:0.15;42:A$P:0.2;45:A$P:0.2;48:A$P:0.2;120:A$P:0.2;126:A$P:0.2;132:A$P:0.2;138:A$P:0.2;144:-@0,0:0.2"
export WIIKIT_PERF=1 PATH=/c/ProgramData/mingw64/mingw64/bin:$PATH
cd "$RUN" || exit 1
rm -rf "$OUT"; mkdir -p "$OUT"
"$REPO/build/cmake-gcc/wiiboot.exe" extract --nand nand --fonts fonts --keys "$REPO/config/keys.txt" --overrides "$REPO/config/overrides.txt" \
    --symbols "$REPO/build/recomp/symbols.tsv" --window 1280x720 --dump "$OUT" --dump-every 3000 --quit-after "$SECS" $BENCH_ARGS > "$OUT/bench.log" 2>&1
grep -q "hoth_terrain" "$OUT/bench.log" || { echo "BENCH: not on Hoth ($OUT/bench.log)"; exit 1; }
# one perf line a second: the ones from FROM s on
awk -v from="$FROM" '/^perf:/{n++; if (n < from - 8) next; sub(/;/,"",$2); f[++c]=$2; s+=$2; split($0,a,"vertices "); v+=a[2]+0; split($0,b,"textures "); t+=b[2]+0}
     END{asort(f); printf "BENCH Hoth: %d s, fps mean %.1f median %.1f min %.1f; game thread: vertices %.1f ms, textures %.1f ms\n", c, s/c, f[int(c/2)+1], f[1], v/c, t/c}' "$OUT/bench.log"
