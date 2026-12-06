#!/bin/sh
# Boot wiiboot N times in RUN (default the SWBF3_work run folder), each up to
# SECS seconds, and count the boots whose log reaches the title screen.
# On a boot that does not, attach gdb and save every host thread's stack.
#   tools/boot_check.sh [N] [SECS] [extra wiiboot args...]
N=${1:-10}; SECS=${2:-45}; shift 2 2>/dev/null
REPO=$(cd "$(dirname "$0")/.." && pwd)
RUN=${RUN:-$REPO/../SWBF3_work/recomp/run}
export PATH=/c/ProgramData/mingw64/mingw64/bin:$PATH
cd "$RUN" || exit 1
ok=0
for i in $(seq 1 "$N"); do
  rm -rf shadercache shaderlist.txt
  log=boot_$i.log
  "$REPO/build/cmake-gcc/wiiboot.exe" extract --nand nand --fonts fonts --keys keys.txt \
      --symbols "$REPO/build/recomp/symbols.tsv" --window 1280x720 --watch 20 "$@" > "$log" 2>&1 &
  pid=$!
  t=0
  while [ $t -lt "$SECS" ] && ! grep -q STR_NET_LAN "$log"; do sleep 1; t=$((t+1)); done
  if grep -q STR_NET_LAN "$log"; then ok=$((ok+1)); echo "boot $i: title after ${t}s";
  else
    echo "boot $i: no title after ${SECS}s"
    wpid=$(ps -W | awk 'index($0, "cmake-gcc/wiiboot") {print $4; exit}')
    [ -n "$wpid" ] && gdb -batch -p "$wpid" -x "$REPO/tools/hang_bt.gdb" > "gdb_$i.txt" 2>&1
  fi
  kill $pid 2>/dev/null; wpid=$(ps -W | awk 'index($0, "cmake-gcc/wiiboot") {print $4; exit}'); [ -n "$wpid" ] && taskkill //F //PID "$wpid" >/dev/null 2>&1
  wait $pid 2>/dev/null
done
echo "title reached in $ok of $N boots"
