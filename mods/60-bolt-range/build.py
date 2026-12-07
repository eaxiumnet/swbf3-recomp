"""Bolt range as composable .res edits, from the user's own game data.

    FRD_RESCOMP=<folder with FrdEmbeddedResCompiler.exe and FrdEmbeddedResDecompiler.exe> \
    python -I build.py --data <DATA> --out <disc> [--range 400]

Decompiles guninfomgr.war and templates.war, works out the new bulletExpireTime of each gun
(patch_res.py) and writes them to res_edits.tsv; setup_run.py applies them together with other mods'
edits of the same file (tools/res_edits.py). Scratch files in work/ (git-ignored).
"""
import argparse
import difflib
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
sys.path.insert(0, HERE)
from frdres import Rescomp  # noqa: E402
import patch_res  # noqa: E402

WAR = "data/bf/mgrsetup/guninfomgr.war"
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--range", default="400", help="metres a bolt must reach (default 400)")
a = ap.parse_args()

rc = Rescomp(a.data, os.path.join(HERE, "work"))
tpl = patch_res.parent_values(open(rc.decompile("data/bf/templates.war"), encoding="latin-1").read())
lines = open(rc.decompile(WAR), encoding="latin-1").readlines()
patch_res.MIN_RANGE = float(a.range)
out, changes = patch_res.patch(list(lines), tpl)

# the enclosing (instance, sub-block) of every line of the patched text
where, stack = [], []
for i, ln in enumerate(out):
    if ln.strip() == "}" and stack:
        stack.pop()
    where.append(tuple(stack))
    if i + 1 < len(out) and out[i + 1].strip() == "{" and ln.strip():
        stack.append(ln.split()[-1])
rows = []
for op in difflib.SequenceMatcher(a=lines, b=out, autojunk=False).get_opcodes():
    for j in range(op[3], op[4]):
        if op[0] == "equal":
            continue
        st = where[j]
        inst, block = st[2], ".".join(st[3:]) or "."   # st = (gunInfoManager, gunInfos, <gun>, fireInfo)
        field, value = out[j].split("=")
        rows.append(f"{WAR}\t{inst}\t{block}\t{field.strip()}\t{value.strip()}\tbolt range {a.range} m\n")
open(os.path.join(HERE, "res_edits.tsv"), "w").write("war\tinstance\tblock\tfield\tvalue\tnote\n" + "".join(rows))
for n, s, t, nt in changes:
    print(f"{n}: {s:g} m/s x {t:g} s = {s*t:g} m -> {nt:g} s = {s*nt:g} m")
print(f"{len(rows)} edits in res_edits.tsv")
