#!/bin/sh
# The seven converted maps of the L4 retest, one after another.
#
#   RUN=<run folder> EXE=<wiiboot.exe> SYMBOLS=<symbols.tsv> \
#   XB_PACKS=<newest Addon-*.zip folder> tools/convmap_all.sh [secs] [attempts]
#
# convmap.sh checks the rest of the environment and serializes one map at a
# time.  The summary (one line per attempt plus a done marker) goes to
# $RUN/convmap_summary.txt, or SUMMARY=FILE.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
: "${RUN:?set RUN to the run folder}"
SECS=${1:-345}
ATTEMPTS=${2:-2}
SUMMARY=${SUMMARY:-$RUN/convmap_summary.txt}
TMP=${TMPDIR:-/tmp}/convmap_all.$$
trap 'rm -f "$TMP"' EXIT
trap 'exit 130' INT TERM
: > "$SUMMARY" || { echo "convmap_all: cannot write $SUMMARY"; exit 1; }
failed=0
for m in bf1_end1 bf1_kam1 bf1_rhn2 bf2_dag1 bf2_pol1 bf1_tat1 bf2_fel1; do
    if sh "$HERE/convmap.sh" "$m" "$SECS" "$ATTEMPTS" > "$TMP" 2>&1; then
        status=0
    else
        status=$?
        failed=1
    fi
    tee -a "$SUMMARY" < "$TMP"
    [ "$status" -eq 0 ] || echo "convmap_all: $m failed ($status)" | tee -a "$SUMMARY"
    echo "---- $m done" | tee -a "$SUMMARY"
done
echo "ALL_DONE" | tee -a "$SUMMARY"
exit "$failed"
