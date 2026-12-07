"""Build disc/ for the HD UI mod: the Xbox 360 build's UI textures (.x2t) as Wii .wit at the 360 resolution.

    X360_MISCTEX=<...>/assets/bf/tex_xb_v7/misctex  python -I build.py --data <DATA> --out <disc> [--max-side 1024]  (or HD_UI_MAX_SIDE=512)

Needs numpy. Only the user's own files are read (the game's DATA and their copy of the 360 build); the
converter (tools/x2t_to_wit.py) decides per texture whether the 360 art matches the Wii art and skips the rest.
The cap is 1024 px (the GX limit) by default; on the 64 MiB MEM2 build it had to be 256 (docs/MODDING.md, "20-hd-ui").
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--max-side", default=os.environ.get("HD_UI_MAX_SIDE", "1024"))
a = ap.parse_args()
x360 = os.environ.get("X360_MISCTEX", "")
if not os.path.isdir(x360):
    sys.exit("set X360_MISCTEX to the Xbox 360 build's assets/bf/tex_xb_v7/misctex folder (see docs/MODDING.md)")
try:
    import numpy  # noqa: F401
except ImportError:
    sys.exit("this mod needs numpy (pip install numpy)")
wii = os.path.join(a.data, "files", "assets", "bf", "tex_wi_v2", "misctex")
out = os.path.join(a.out, "assets", "bf", "tex_wi_v2", "misctex")
os.makedirs(out, exist_ok=True)
log = os.path.join(HERE, "convert.log")
with open(log, "w") as f:
    r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "..", "..", "tools", "x2t_to_wit.py"), "convert",
                        "--wii", wii, "--x360", x360, "--out", out, "--max-side", a.max_side], stdout=f)
print("converted; per-texture log:", log)
sys.exit(r.returncode)
