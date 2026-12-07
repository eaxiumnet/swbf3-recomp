"""Build disc/ for the r911 cloth fix (Clonetrooper163) from the user's download.

    FRD_RESCOMP=<Frd compiler/decompiler folder>  ZAUGG_MODS=<folder holding r911_cloth_fix.zip>
    python -I build.py --data <DATA> --out <disc>

* the 32 binary ob.war / rdata.war model files under assets/ are copied as they are;
* the pack's abmmgr.res and 7 timelines/cs*.res are applied as a 3-way merge (stock decompile = base) onto the
  user's own decompile (tools/frdres.py), so nothing of the pack's text is stored here and earlier mods stack.
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from frdres import Rescomp  # noqa: E402
from packs import find_zip, safe  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()
z = find_zip("ZAUGG_MODS", "r911_cloth_fix.zip")
res = {}
n = 0
for info in z.infolist():
    if info.is_dir():
        continue
    p = safe(info.filename)
    if "assets" in p and p[-1].endswith(".war"):
        rel = p[p.index("assets"):]
        dst = os.path.join(a.out, *rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        open(dst, "wb").write(z.read(info))
        n += 1
    elif p[-1].endswith(".res") and "data" in p:
        res["/".join(p[p.index("data"):])[:-4] + ".war"] = z.read(info).decode("latin-1")
print(n, "model files copied")
rc = Rescomp(a.data, os.path.join(HERE, "work"))
for war, text in sorted(res.items()):
    print("merged", rc.merge_pack_res(war, text, a.out))
