"""SWBF3 infantry rifles with Battlefront II (2005) rifle stats, as composable .res edits.

    SWBF2_LVL=<BF2 LVL folder> FRD_RESCOMP=<rcases compiler folder> \
    python -I build.py --data <DATA> --out <disc>

`odf map mapping.json` reads the BF2 side LVLs (SIDE/ + INGAME.LVL for the shared com_* bases),
resolves each mapped unit -> weapon -> ordnance through the BASE chains, and turns MaxDamage /
ShotDelay / RoundsPerClip / Velocity / LifeSpan into SWBF3 fireInfo fields (damage scaled from
BF2's trooper MaxHealth to SWBF3's soldier_healthcomponent fullhealth, read from templates.war).
The rows go to res_edits.tsv; setup_run.py applies them with other mods' edits of guninfomgr.war
(tools/res_edits.py), so this stacks with 60-bolt-range. Scratch in work/ (git-ignored).
"""
import argparse
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(HERE, "..", "..", "tools")
sys.path.insert(0, TOOLS)
sys.path.insert(0, os.path.join(TOOLS, "convert", "scripts"))
from frdres import Rescomp  # noqa: E402
import convtools as ct  # noqa: E402

WAR = "data/bf/mgrsetup/guninfomgr.war"
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()

root = ct.lvl_root("SWBF2_LVL")
work = os.path.join(HERE, "work")
rc = Rescomp(a.data, work)
mapping = json.load(open(os.path.join(HERE, "mapping.json")))
txt = open(rc.decompile("data/bf/templates.war"), encoding="latin-1").read()
m = re.search(r"template\s+soldier_healthcomponent\b[^{]*\{[^}]*?fullhealth\s*=\s*([0-9.]+)", txt)
if m:
    mapping["trooper_health"]["swbf3"] = float(m.group(1))
print("SWBF3 soldier fullhealth:", mapping["trooper_health"]["swbf3"],
      "(templates.war)" if m else "(mapping.json default; not found in templates.war)")
mp = os.path.join(work, "mapping.json")
json.dump(mapping, open(mp, "w"), indent=1)

tsv = os.path.join(work, "map.tsv")
ct.run(ct.tool("odf"), "map", mp, ct.find(root, "SIDE"), ct.find(root, "INGAME.LVL"), "-o", tsv)
rows = [f"{WAR}\t{r}\n" for r in open(tsv).read().splitlines()[1:] if r.strip()]   # gun, block, field, value, source
open(os.path.join(HERE, "res_edits.tsv"), "w").write("war\tinstance\tblock\tfield\tvalue\tnote\n" + "".join(rows))
print("".join(rows), f"{len(rows)} edits in res_edits.tsv")
