#!/bin/sh
# One converted map in a deterministic Instant Action match.
#
# The Wii frontend's planet grid is fixed, so the map's levelselect block
# replaces the Hoth entry; the script then clicks Hoth (its position in the
# planet list) and Instant Play.  A fresh NAND is copied for each attempt: a
# crashed wiiboot can keep parts.dat open, which makes a reused folder
# corrupt on the next copy.
#
#   RUN=<run folder> EXE=<wiiboot.exe> SYMBOLS=<symbols.tsv> \
#   XB_PACKS=<folder of Addon-*.zip> tools/convmap.sh <map> [secs] [attempts]
#
# The run folder's overlay must already hold the pack's files (a full
# `mods/15-xbenjames-maps` build); this only rebuilds levelselect.res.  Point
# XB_PACKS at the same pack upload the overlay was built from: the levelselect
# block and the map's setup file must be one version.  A mismatched pair loads
# the map and then reads a null in a MoveBg component's serialiser (bf1_end1
# with an older block against a newer setup), which looks like a map crash.
# With guards on (config/overrides.txt), a pass is a match with no fatal read and
# the map's `bg/<map>/` load in the log; SWBF3_FIXLOG=1 records which guard
# fired.  A run that has not loaded its map by STALL seconds is killed and
# retried: an intermittent host GPU-watchdog recovery at boot can leave the
# frontend on the wrong screen (the "GP status"/"Recovering from a GPU crash"
# line), and the fixed-time input script then never reaches Instant Play.
# Results: <run>/convmap_<map>/log_<attempt>.txt.
#
# RUN, EXE, SYMBOLS and XB_PACKS are required (their paths are lane-specific);
# DATA and OVERRIDES have defaults.
set -u
MAP=${1:?usage: tools/convmap.sh <map> [secs] [attempts]}
SECS=${2:-345}
ATTEMPTS=${3:-2}
STALL=${STALL:-110}
REPO=$(cd "$(dirname "$0")/.." && pwd)
RUN=${RUN:?set RUN to the run folder}
EXE=${EXE:?set EXE to wiiboot.exe}
SYMBOLS=${SYMBOLS:?set SYMBOLS to symbols.tsv}
OVERRIDES=${OVERRIDES:-$REPO/config/overrides.txt}
DATA=${DATA:-/c/Games/SWBF3_0112/DATA}
: "${XB_PACKS:?set XB_PACKS to the folder holding the Addon-*.zip files of the map pack}"
[ -d "$RUN" ] || { echo "convmap: RUN is not a directory: $RUN"; exit 1; }
[ -x "$EXE" ] || { echo "convmap: EXE is not executable: $EXE"; exit 1; }
[ -f "$SYMBOLS" ] || { echo "convmap: SYMBOLS not found: $SYMBOLS"; exit 1; }
OUT=$RUN/convmap_$MAP
P="@-0.95,-0.95"          # the pointer parked off the menus
H="@-0.27,-0.42"          # Hoth in the Instant Action planet list (tools/bench.sh)
export WIIKIT_NOFOCUS=1 SWBF3_FIXLOG=1
export PATH=/c/ProgramData/mingw64/mingw64/bin:$PATH
SCRIPT="10:A+B$P:0.4;14:A$P:0.2;18:A$P:0.2;21:DOWN$P:0.15;22:DOWN$P:0.15;23:A$P:0.2;26:DOWN$P:0.15;27:A$P:0.2;31:A$H:0.3;36:A@0.0,0.60:0.3;40:A$P:0.2;44:A$P:0.2;48:A$P:0.2;52:A$P:0.2;56:A$P:0.2;60:A$P:0.2;64:A$P:0.2"
t=100
while [ "$t" -le "$SECS" ]; do SCRIPT="$SCRIPT;$t:A$P:0.2"; t=$((t + 10)); done
export SWBF3_SCRIPT="$SCRIPT"
mkdir -p "$OUT" || { echo "convmap: cannot create $OUT"; exit 1; }
LOCK=$RUN/.convmap.lock
mkdir "$LOCK" 2>/dev/null ||
    { echo "convmap: another run holds $LOCK (remove it only if no wiiboot is running)"; exit 1; }
trap 'rmdir "$LOCK" 2>/dev/null' EXIT INT TERM
{ ls "$RUN/extract/overlay/files/assets/bf/terrain_wi_v44/bg/$MAP" >/dev/null 2>&1 ||
  ls "$RUN/extract/overlay/files/assets/bf/ob_wi_v194/bg/$MAP" >/dev/null 2>&1; } ||
    { echo "convmap: $MAP's files are not in $RUN/extract/overlay (build the mod fully first)"; exit 1; }
rm -rf "$OUT/levelselect" || { echo "convmap: cannot clear $OUT/levelselect"; exit 1; }
XB_SWAP="hoth=$MAP" py -3 -I "$REPO/mods/15-xbenjames-maps/build.py" --data "$DATA" \
    --out "$OUT/levelselect" --levelselect-only > "$OUT/build.log" 2>&1
[ -f "$OUT/levelselect/data/bf/levelselect.res" ] ||
    { echo "convmap: levelselect build failed ($OUT/build.log)"; exit 1; }
grep -q "not found, using" "$OUT/build.log" &&
    { echo "convmap: XB_PACKS is not the newest set; build.py fell back (see $OUT/build.log)"; exit 1; }
cp "$OUT/levelselect/data/bf/levelselect.res" "$RUN/extract/overlay/files/data/bf/levelselect.res" ||
    { echo "convmap: cannot install levelselect.res into $RUN/extract/overlay"; exit 1; }
cd "$RUN" || exit 1
attempt=1
while [ "$attempt" -le "$ATTEMPTS" ]; do
    NB=$RUN/nand_convmap_${MAP}_$$_$attempt
    rm -rf "$NB" || { echo "convmap: cannot remove $NB"; exit 1; }
    cp -a "$RUN/nand_clean" "$NB" || { echo "convmap: cannot copy $RUN/nand_clean"; exit 1; }
    LOG=$OUT/log_$attempt.txt
    "$EXE" extract --nand "$NB" --fonts fonts --keys "$REPO/config/keys.txt" \
        --overrides "$OVERRIDES" --symbols "$SYMBOLS" \
        --window 1280x720 --quit-after "$SECS" > "$LOG" 2>&1 &
    pid=$!
    waited=0
    seen=0
    while kill -0 "$pid" 2>/dev/null && [ "$waited" -lt $((SECS + 30)) ]; do
        sleep 5
        waited=$((waited + 5))
        [ "$seen" -eq 0 ] && grep -a -q "bg/$MAP/" "$LOG" && seen=1
        if [ "$seen" -eq 0 ] && [ "$waited" -ge "$STALL" ]; then
            kill -9 "$pid" 2>/dev/null
            break
        fi
    done
    wait "$pid" 2>/dev/null
    loaded=$(grep -a -c "bg/$MAP/" "$LOG")
    match=$(grep -a -c "Averages have been reset" "$LOG")
    crash=$(grep -a -c -E "guest read at|guest write at|host access violation|rt_die|PPCHalt" "$LOG")
    # a host fault is a hiccup of this machine's side (see docs/fixes.md), not the map: counted apart
    host=$(grep -a -c "host access violation" "$LOG")
    space=$(grep -a -c "space spawn vehicle has no template" "$LOG")
    team=$(grep -a -c "entity query from" "$LOG")
    route=$(grep -a -c "route chain at" "$LOG")
    fit=$(grep -a -c "count fitted" "$LOG")
    gpu=$(grep -a -c "Recovering from a GPU crash" "$LOG")
    frames=$(sed -n 's/^video: \([0-9][0-9]*\) frames.*/\1/p' "$LOG" | tail -1)
    echo "convmap $MAP attempt $attempt: loads=$loaded match=$match crash=$crash host=$host space=$space team=$team route=$route fit=$fit gpu=$gpu frames=${frames:-0}: $LOG"
    { [ "$loaded" -gt 0 ] && [ "$match" -ge 2 ] && [ "$crash" -eq 0 ]; } && break
    attempt=$((attempt + 1))
done
[ "$loaded" -gt 0 ] && [ "$match" -ge 2 ] && [ "$crash" -eq 0 ]
