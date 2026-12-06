#!/bin/sh
# One wiiboot run with a scripted input (SWBF3_SCRIPT), frames dumped to DUMP.
#   tools/play.sh NAME SECS "T:BUTTONS[@X,Y][:HOLD];..." [dump-every]
NAME=$1; SECS=$2; export SWBF3_SCRIPT=$3; EVERY=${4:-60}
REPO=$(cd "$(dirname "$0")/.." && pwd)
RUN=${RUN:-$REPO/../SWBF3_work/recomp/run}
export PATH=/c/ProgramData/mingw64/mingw64/bin:$PATH
cd "$RUN" || exit 1
rm -rf shadercache shaderlist.txt "dump_$NAME"; mkdir -p "dump_$NAME"
"$REPO/build/cmake-gcc/wiiboot.exe" extract --nand nand --fonts fonts --keys keys.txt \
    --symbols "$REPO/build/recomp/symbols.tsv" --window 1280x720 --dump "dump_$NAME" --dump-every "$EVERY" \
    --quit-after "$SECS" > "play_$NAME.log" 2>&1
echo "$NAME: $(ls dump_$NAME | wc -l) frames; log play_$NAME.log"
