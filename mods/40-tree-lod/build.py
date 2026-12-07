"""Build disc/ for the tree-LOD mod: detailgeommgr.war with the 360's LOD switch distances for Endor's trees.

    FRD_RESCOMP=<folder with the Frd compiler/decompiler> python -I build.py --data <DATA> --out <disc>

end_tree_01_big: 50 / 150 -> 200 / 500 (the last, 5000, stays); end_tree_01_mid and end_tree_01_sma: 70 -> 100.
The game reads this manager from data/bf/mgrsetup/ (make_fst aliases it from gendata/), so the output goes there.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from frdres import Rescomp  # noqa: E402

NEW = {"end_tree_01_big": {50: 200, 150: 500}, "end_tree_01_mid": {70: 100}, "end_tree_01_sma": {70: 100}}
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()

rc = Rescomp(a.data, os.path.join(HERE, "work"))
res = rc.decompile("gendata/bf/mgrsetup/detailgeommgr.war", stack=True, install_as="data/bf/mgrsetup/detailgeommgr.war")
cur, out, n = None, [], 0
for ln in open(res, encoding="latin-1", newline="").read().splitlines(keepends=True):
    m = re.match(r"\s*detailGeom\s+(\w+)", ln)
    if m:
        cur = m.group(1)
    m = re.match(r'(\s*"[^"]*,\s*)(\d+)(")(.*)', ln, re.S)
    if m and cur in NEW and int(m.group(2)) in NEW[cur]:
        ln = f"{m.group(1)}{NEW[cur][int(m.group(2))]}{m.group(3)}{m.group(4)}"
        n += 1
    out.append(ln)
if n != 4:
    sys.exit(f"expected 4 LOD distances to change, changed {n}")
open(res + ".new", "w", encoding="latin-1", newline="").write("".join(out))
print("written", rc.compile("gendata/bf/mgrsetup/detailgeommgr.war", res + ".new", a.out, install_as="data/bf/mgrsetup/detailgeommgr.war"))
