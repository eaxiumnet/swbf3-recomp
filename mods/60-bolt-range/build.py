"""Build disc/ for the bolt-range mod from the user's own game data.

    FRD_RESCOMP=<folder with FrdEmbeddedResCompiler.exe and FrdEmbeddedResDecompiler.exe> \
    python -I build.py --data <DATA> --out <disc> [--range 400]

Decompiles guninfomgr.war and templates.war, raises bulletExpireTime (patch_res.py), compiles
guninfomgr.war with the shipped templates.war as library. Scratch files in work/ (git-ignored).
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from frdres import Rescomp  # noqa: E402

WAR = "data/bf/mgrsetup/guninfomgr.war"
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--range", default="400", help="metres a bolt must reach (default 400)")
a = ap.parse_args()

rc = Rescomp(a.data, os.path.join(HERE, "work"))
tpl = rc.decompile("data/bf/templates.war")
res = rc.decompile(WAR, stack=True)
r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "patch_res.py"), tpl, res, res + ".new", a.range])
if r.returncode:
    sys.exit(r.returncode)
print("written", rc.compile(WAR, res + ".new", a.out))
