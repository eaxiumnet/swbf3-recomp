"""Build disc/ for Muted Blank Sounds from the user's download (Free Radical Archive community mod).

    ZAUGG_MODS=<folder holding Muted_Blank_Sounds.zip>  python -I build.py --data <DATA> --out <disc>

The zip holds 2,994 silent .dsp files, flat; each replaces the file of the same name in
assets/bf/sound_wi_v6/english/ (names not present in the user's DATA are skipped and counted).
Credit: Willco710 (picked the blank files), Major Murphy (script help).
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
REL = ["assets", "bf", "sound_wi_v6", "english"]
z = find_zip("ZAUGG_MODS", "Muted_Blank_Sounds.zip")
have = set(os.listdir(os.path.join(a.data, "files", *REL)))
os.makedirs(os.path.join(a.out, *REL), exist_ok=True)
n = skipped = 0
for info in z.infolist():
    name = safe(info.filename)[-1] if not info.is_dir() else ""
    if not name.endswith(".dsp"):
        continue
    if name not in have:
        skipped += 1
        continue
    with open(os.path.join(a.out, *REL, name), "wb") as f:
        f.write(z.read(info))
    n += 1
print(f"{n} silent .dsp files written, {skipped} names not in this game's data")
