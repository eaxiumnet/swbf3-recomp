"""SWBF3 chatter voice lines replaced by Battlefront II (2005) lines from the user's own copy.

    SWBF2_LVL=<BF2 LVL folder> python -I build.py --data <DATA> --out <disc>

For each row of lines.tsv: lvlsnd pulls the BF2 sample out of SOUND/*.LVL (named through the
snd_ properties in SIDE/, CORE, COMMON and INGAME), then tools/convert/scripts/voice_line.py
loudness-matches it to the SWBF3 line, encodes it like that line and sets the line's subtitle.
Scratch in work/ (git-ignored).
"""
import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.join(HERE, "..", "..", "tools", "convert", "scripts")
sys.path.insert(0, SCRIPTS)
import convtools as ct  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()

root = ct.lvl_root("SWBF2_LVL")
rows = [ln.split("\t") for ln in open(os.path.join(HERE, "lines.tsv"), encoding="utf-8").read().splitlines()
        if ln.strip() and not ln.startswith("#")]
work = os.path.join(HERE, "work")
shutil.rmtree(work, ignore_errors=True)
dicts = [x for d in ("SIDE", "CORE.LVL", "COMMON.LVL", "INGAME.LVL") for x in ("--dict", ct.find(root, d))]
only = [x for r in rows for x in ("--only", r[1])]
ct.run(ct.tool("lvlsnd"), "extract", "--out", work, *dicts, *only, ct.find(root, "CORE.LVL"), ct.find(root, "SOUND"))
wavs = {f[:-4]: os.path.join(d, f) for d, _, fs in os.walk(work) for f in fs if f.endswith(".wav")}
for line, sound, text, *lvl in rows:
    if sound not in wavs:
        sys.exit(f"{sound} not found in the BF2 SOUND LVLs")
    subprocess.check_call([sys.executable, "-I", os.path.join(SCRIPTS, "voice_line.py"), "--data", a.data,
                           "--out", a.out, "--line", line, "--wav", wavs[sound], "--text", text]
                          + (["--level-from", lvl[0]] if lvl and lvl[0] else []))
