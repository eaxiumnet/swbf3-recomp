"""Build disc/ for the Mustafar water fix from the user's download (mustafar_water_fix.zip).

    ZAUGG_MODS=<folder holding mustafar_water_fix.zip>  python -I build.py --data <DATA> --out <disc>

The zip holds mus_bg/ob.war and mus_bg/rdata.war: the stock files with 1 byte (ob.war) and 1,342 bytes
(rdata.war) changed. They go to assets/bf/ob_wi_v194/bg/mus/mus_bg/. The build checks that they have the
size of the user's stock files (same game build) and prints how many bytes differ.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
from packs import find_zip, safe  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()
REL = ["assets", "bf", "ob_wi_v194", "bg", "mus", "mus_bg"]
z = find_zip("ZAUGG_MODS", "mustafar_water_fix.zip")
for info in z.infolist():
    p = safe(info.filename)
    if info.is_dir() or p[-1] not in ("ob.war", "rdata.war"):
        continue
    new = z.read(info)
    stock = open(os.path.join(a.data, "files", *REL, p[-1]), "rb").read()
    if len(new) != len(stock):
        sys.exit(f"{p[-1]}: size {len(new)} != your stock file's {len(stock)}: a different game build")
    print(p[-1], sum(x != y for x, y in zip(new, stock)), "bytes differ from stock")
    os.makedirs(os.path.join(a.out, *REL), exist_ok=True)
    open(os.path.join(a.out, *REL, p[-1]), "wb").write(new)
