"""Build disc/ for the fog-distance mod: scene_descriptors.war with a larger Wii_fogFar on the short-fog maps.

    FRD_RESCOMP=<folder with the Frd compiler/decompiler> python -I build.py --data <DATA> --out <disc>

Wii_fogFar, in metres (shipped -> new):  hoth 400 -> 1200, dantooine 400 -> 1200, dathomir 300 -> 900,
kashyyyk 700 -> 1600, mustafar 1000 -> 2400, yavin 1000 -> 2400. Other maps (>= 1200 m) are left alone.
Only the Wii_fogFar line of those sky descriptors changes.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from frdres import Rescomp  # noqa: E402

WAR = "data/bf/mgrsetup/scene_descriptors.war"
FAR = {"sky_hoth": 1200, "sky_dantooine_ground": 1200, "sky_dathomir": 900, "sky_kashyyyk": 1600,
       "sky_mustafar": 2400, "sky_yavin_ground": 2400}
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()

rc = Rescomp(a.data, os.path.join(HERE, "work"))
res = rc.decompile(WAR, stack=True)
cur, out, done = None, [], []
for ln in open(res, encoding="latin-1", newline="").read().splitlines(keepends=True):
    m = re.match(r"scene_descriptor_bf\s+(\w+)", ln)
    if m:
        cur = m.group(1)
    m = re.match(r"(\s*)Wii_fogFar\s*=\s*([0-9.]+)f", ln)
    if m and cur in FAR:
        ln = f"{m.group(1)}Wii_fogFar = {FAR[cur]}f" + ln[m.end():]
        done.append(cur)
    out.append(ln)
missing = set(FAR) - set(done)
if missing:
    sys.exit(f"descriptors without Wii_fogFar: {sorted(missing)}")
open(res + ".new", "w", encoding="latin-1", newline="").write("".join(out))
print("fog far raised on", ", ".join(done))
print("written", rc.compile(WAR, res + ".new", a.out))
