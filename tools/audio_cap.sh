#!/bin/sh
# One scripted wiiboot run that records everything played to a WAV
# (WIIKIT_AUDIODUMP) for tools/wav_ab.py.
#   [OVR="--override ADDR=off ..."] tools/audio_cap.sh NAME SECS [extra env assignments...]
# The default script walks title -> Instant Action -> a match (as play.sh).
# WAVs and logs go to $CAPS (default <work>/SWBF3_work/recomp/audio_caps).
NAME=$1; SECS=$2; shift 2
REPO=$(cd "$(dirname "$0")/.." && pwd)
RUN=${RUN:-$REPO/../run_audio}
CAPS=${CAPS:-$REPO/../recomp/audio_caps}
P=@-0.95,-0.95
export SWBF3_SCRIPT=${SWBF3_SCRIPT:-"10:A+B$P;15:A$P;20:A$P;24:DOWN$P;26:DOWN$P;28:A$P;32:DOWN$P;34:A$P;38:Z$P;41:DOWN$P;43:A$P;120:A$P;126:A$P;132:A$P;138:A$P;150:A$P"}
export PATH=/c/ProgramData/mingw64/mingw64/bin:$PATH
mkdir -p "$CAPS"; cd "$RUN" || exit 1
rm -rf shadercache shaderlist.txt "dump_$NAME"; mkdir -p "dump_$NAME"
env WIIKIT_AUDIODUMP="$CAPS/$NAME.wav" "$@" "$REPO/build/cmake-gcc/wiiboot.exe" extract --nand nand --fonts fonts \
    --keys "$REPO/config/keys.txt" --overrides "$REPO/config/overrides.txt" --symbols "$REPO/build/recomp/symbols.tsv" --window 1280x720 --dump "dump_$NAME" --dump-every ${EVERY:-600} \
    --quit-after "$SECS" $OVR > "$CAPS/$NAME.log" 2>&1
echo "$NAME: rc $?, $(ls dump_$NAME | wc -l) frames, $CAPS/$NAME.wav"
