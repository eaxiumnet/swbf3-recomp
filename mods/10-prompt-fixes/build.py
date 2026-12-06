"""Build disc/ for the prompt-fixes mod: apply edits.tsv (file, key, text) to the shipped English string tables.

    python -I build.py --data <DATA> --out <disc>

key = STR_ID, 0xHASH or index (tools/bs_strings.py). Reads the user's strings, writes only the changed files.
"""
import argparse
import csv
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "bs_strings.py")
REL = ["assets", "bf", "strings_wi_v12", "english"]
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()
src, dst = os.path.join(a.data, "files", *REL), os.path.join(a.out, *REL)
os.makedirs(dst, exist_ok=True)
edits = list(csv.DictReader(open(os.path.join(HERE, "edits.tsv"), encoding="utf-8"), delimiter="\t"))
for f in sorted({e["file"] for e in edits}):
    cur = os.path.join(src, f)
    for i, e in enumerate(x for x in edits if x["file"] == f):
        tmp = os.path.join(dst, f + ".tmp")
        subprocess.check_call([sys.executable, "-I", TOOL, "set", cur, e["key"], e["text"], "-o", tmp])
        cur = os.path.join(dst, f + ".cur")
        shutil.move(tmp, cur)
    shutil.move(cur, os.path.join(dst, f))
    print(f, "edited")
