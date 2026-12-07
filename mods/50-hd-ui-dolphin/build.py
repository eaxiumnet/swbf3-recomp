"""Build disc/ from the community's Dolphin PNG packs, by Dolphin's texture hash.

    ZAUGG_MODS=<folder with the packs>  python -I build.py --data <DATA> --out <disc> [--max-side 1024]

Packs read (any that is present): HD_user_interface.zip, r904_fixed_minimaps.zip, _faithful_hpbars_v2.zip.
For each PNG named tex1_<w>x<h>_[m_]<hash>_14.png the build hashes the base level of every CMPR .wit of that size in
the user's own tex_wi_v2 (tools/dolphin_png.py explains the hash), finds the one it belongs to and writes it again at the
PNG's resolution (capped to --max-side or HD_MAX_SIDE per side). PNGs without a matching texture are counted and skipped.
Later packs in the list win over earlier ones; this mod's folder number (50) wins over 20-hd-ui (360 art).
"""
import argparse
import glob
import io
import os
import sys
import zipfile

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import dolphin_png as dp  # noqa: E402

PACKS = ["HD_user_interface.zip", "r904_fixed_minimaps.zip", "_faithful_hpbars_v2.zip"]
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--max-side", type=int, default=int(os.environ.get("HD_MAX_SIDE", "1024")))
a = ap.parse_args()
root = os.environ.get("ZAUGG_MODS", "")
if not os.path.isdir(root):
    sys.exit("set ZAUGG_MODS to the folder holding the packs (docs/MODDING.md)")

pngs = {}            # hash -> (png bytes, w, h, fmt)
for name in PACKS:
    hit = glob.glob(os.path.join(root, "**", name), recursive=True)
    if not hit:
        print("pack not found, skipped:", name)
        continue
    with zipfile.ZipFile(hit[0]) as z:
        n = 0
        for info in z.infolist():
            m = dp.NAME.search(info.filename)
            if m and m.group(5) == "14":
                pngs[int(m.group(4), 16)] = (z.read(info), int(m.group(1)), int(m.group(2)))
                n += 1
    print(f"{name}: {n} CMPR PNGs")

wii = os.path.join(a.data, "files", "assets", "bf", "tex_wi_v2")
idx = dp.build_index(wii, {(w, h) for _, w, h in pngs.values()})
targets = {}         # rel -> {plane: rgba}
miss = 0
for hsh, (data, w, h) in pngs.items():
    if hsh not in idx:
        miss += 1
        continue
    img = np.asarray(Image.open(io.BytesIO(data)).convert("RGBA"))
    for rel, plane, *_ in idx[hsh]:
        targets.setdefault(rel, {})[plane] = img
print(f"{len(pngs) - miss} PNGs matched a texture of yours, {miss} unmatched; {len(targets)} textures to write (max side {a.max_side})")
for rel, planes in sorted(targets.items()):
    src = open(os.path.join(wii, *rel.split("/")), "rb").read()
    dst = os.path.join(a.out, "assets", "bf", "tex_wi_v2", *rel.split("/"))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    try:
        out = dp.convert(src, planes, a.max_side)
    except ValueError as e:        # a texture whose layout the writer does not know (unpadded smallest mip)
        print("skipped", rel, e)
        continue
    open(dst, "wb").write(out)
