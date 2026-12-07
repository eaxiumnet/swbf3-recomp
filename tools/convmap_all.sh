#!/bin/sh
# The converted maps of the pack, one after another.
#
#   RUN=<run folder> EXE=<wiiboot.exe> SYMBOLS=<symbols.tsv> \
#   XB_PACKS=<newest Addon-*.zip folder> tools/convmap_all.sh [secs] [attempts] [map...]
#
# With no map names, all 30 maps of the pack run (the seven-map L4 set is
# `bf1_end1 bf1_kam1 bf1_rhn2 bf2_dag1 bf2_pol1 bf1_tat1 bf2_fel1`).
# convmap.sh checks the rest of the environment and serializes one map at a
# time.  The summary (one line per attempt plus a done marker) goes to
# $RUN/convmap_summary.txt, or SUMMARY=FILE.  A failing map does not stop the
# rest; the exit status is non-zero if any failed.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
: "${RUN:?set RUN to the run folder}"
SECS=${1:-345}
ATTEMPTS=${2:-2}
[ $# -gt 2 ] && shift 2 || shift $#
MAPS=${*:-bf1_bes1 bf1_bes2 bf1_end1 bf1_geo1 bf1_hot1 bf1_kam1 bf1_kas1 bf1_kas2 bf1_nab1 bf1_nab2 bf1_rhn1 bf1_rhn2 bf1_tat1 bf1_tat2 bf1_yav1 bf1_yav2 bf2_cor1 bf2_dag1 bf2_dea1 bf2_fel1 bf2_geo1 bf2_kam1 bf2_kas2 bf2_mus1 bf2_myg1 bf2_nab2 bf2_pol1 bf2_tan1 bf2_tat3 bf2_uta1}
SUMMARY=${SUMMARY:-$RUN/convmap_summary.txt}
TMP=${TMPDIR:-/tmp}/convmap_all.$$
trap 'rm -f "$TMP"' EXIT
trap 'exit 130' INT TERM
: > "$SUMMARY" || { echo "convmap_all: cannot write $SUMMARY"; exit 1; }
failed=0
for m in $MAPS; do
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
