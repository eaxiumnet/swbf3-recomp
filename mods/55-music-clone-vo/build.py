"""Build disc/ for Music_and_Clone_VO from the user's download.

    FRD_RESCOMP=<Frd tools folder> ZAUGG_MODS=<folder holding Music_and_Clone_VO.zip>
    python -I build.py --data <DATA> --out <disc> [--no-levels]

The zip holds FRD-decompiled .res files (no audio): sound.res, radiochattermgr.res and one setup/<map>/<map>.res
per map. Each is merged into the user's own decompile and compiled (tools/respack.py). The level files change the
body of the level .war, which loses the shipped "Preload Entries" (docs/MODDING.md); --no-levels leaves them out.
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import respack  # noqa: E402
from frdres import Rescomp  # noqa: E402
from packs import find_zip  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--no-levels", action="store_true")
a = ap.parse_args()
z = find_zip("ZAUGG_MODS", "Music_and_Clone_VO.zip")
rc = Rescomp(a.data, os.path.join(HERE, "work"))
n = respack.apply(rc, respack.res_members(z), a.out, a.data,
                  keep=lambda war: not (a.no_levels and "/setup/" in war))
print(n, "files built")
