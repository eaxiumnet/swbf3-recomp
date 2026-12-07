"""SWBF3 infantry rifles with Battlefront II (2005) rifle stats, from the user's own copies.

    SWBF2_LVL=<BF2 LVL folder> FRD_RESCOMP=<rcases compiler folder> \
    python -I build.py --data <DATA> --out <disc>

1. `odf map mapping.json` reads the BF2 side LVLs (SIDE/ + INGAME.LVL for the shared com_*
   bases), resolves each mapped unit -> its first weapon -> ordnance through the BASE chains,
   and turns MaxDamage / ShotDelay / RoundsPerClip / Velocity / LifeSpan into SWBF3 fireInfo
   fields (damage scaled by trooper health: BF2 MaxHealth -> SWBF3 soldier_healthcomponent
   fullhealth, read from templates.war).
2. The edits go into the decompiled guninfomgr.res (tools/convert/scripts/res_edit.py), compiled
   with the shipped templates.war as library, like mods/60-bolt-range. Scratch in work/.
3. The result is decompiled again and diffed against the original: only mapped lines may differ.
"""
import argparse
import difflib
import json
import os
import re
import shutil
import subprocess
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
tpl = rc.decompile("data/bf/templates.war")
res = rc.decompile(WAR)

mapping = json.load(open(os.path.join(HERE, "mapping.json")))
txt = open(tpl, encoding="latin-1").read()
m = re.search(r"template\s+soldier_healthcomponent\b[^{]*\{[^}]*?fullhealth\s*=\s*([0-9.]+)", txt)
if m:
    mapping["trooper_health"]["swbf3"] = float(m.group(1))
print("SWBF3 soldier fullhealth:", mapping["trooper_health"]["swbf3"],
      "(templates.war)" if m else "(mapping.json default; not found in templates.war)")
mp = os.path.join(work, "mapping.json")
json.dump(mapping, open(mp, "w"), indent=1)

edits = os.path.join(work, "edits.tsv")
ct.run(ct.tool("odf"), "map", mp, ct.find(root, "SIDE"), ct.find(root, "INGAME.LVL"), "-o", edits)
print(open(edits).read())
new = res + ".new"
ct.run(sys.executable, "-I", os.path.join(TOOLS, "convert", "scripts", "res_edit.py"), res, edits, new)
out = rc.compile(WAR, new, a.out)
print("written", out)

# check: decompile what we wrote; it may differ from the original only in the mapped fields
chk = os.path.join(work, "check")
dst = os.path.join(chk, "in", *WAR.split("/"))
os.makedirs(os.path.dirname(dst), exist_ok=True)
shutil.copy(out, dst)
shutil.copytree(os.path.join(work, "in", "data", "bf"), os.path.join(chk, "in", "data", "bf"), dirs_exist_ok=True,
                ignore=shutil.ignore_patterns("mgrsetup"))
subprocess.check_call([rc.decomp, "-t", "in/data/bf/templates.war", "-i", "in", "-o", "dec", WAR], cwd=chk,
                      stdout=subprocess.DEVNULL)
back = os.path.join(chk, "dec", *WAR[:-4].split("/")) + ".res"
fields = {row.split("\t")[2] for row in open(edits).read().splitlines()[1:] if row}
diff = [d for d in difflib.unified_diff(open(res, encoding="latin-1").readlines(),
                                        open(back, encoding="latin-1").readlines(), n=0)
        if d[:1] in "+-" and not d.startswith(("+++", "---"))]
bad = [d for d in diff if not any(re.match(r"[+-]\s*" + f + r"\s*=", d) for f in fields)]
print(f"round trip: {len(diff)} changed lines, {len(bad)} outside the mapped fields")
for d in diff:
    print("   ", d.rstrip())
if bad:
    sys.exit("unexpected changes:\n" + "".join(bad[:20]))
