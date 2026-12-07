"""Replace one SWBF3 sound with a Battlefront II (2005) sound from the user's own copy.

    SWBF2_LVL=<your BF2 LVL folder> python -I build.py --data <DATA> --out <disc>
        [--sound shell_menu_accept] [--target shared/sounds/hud/gui_select.dsp]

lvlsnd pulls the BF2 sample out of CORE.LVL's sound bank (named through its snd_ property),
dsp encodes it like the target: same rate (resampled), loop flag and padding convention.
Scratch files go to work/ (git-ignored); nothing from the game is committed.
"""
import argparse
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "convert", "scripts"))
import convtools as ct  # noqa: E402

SND = "assets/bf/sound_wi_v6"
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--sound", default="shell_menu_accept", help="BF2 sound (property or sample name) to use")
ap.add_argument("--lvl", default="CORE.LVL", help="BF2 LVL holding it, relative to SWBF2_LVL")
ap.add_argument("--target", default="shared/sounds/hud/gui_select.dsp", help="SWBF3 file to replace, under sound_wi_v6/")
a = ap.parse_args()

root = ct.lvl_root("SWBF2_LVL")
work = os.path.join(HERE, "work")
shutil.rmtree(work, ignore_errors=True)
ct.run(ct.tool("lvlsnd"), "extract", "--out", work, "--names", os.path.join(HERE, "names.txt"),
       "--only", a.sound, ct.find(root, a.lvl))
wavs = [os.path.join(d, f) for d, _, fs in os.walk(work) for f in fs if f.lower() == a.sound + ".wav"]
if not wavs:
    sys.exit(f"{a.sound} not found in {a.lvl}")
ref = os.path.join(a.data, "files", *SND.split("/"), *a.target.split("/"))
dst = os.path.join(a.out, *SND.split("/"), *a.target.split("/"))
os.makedirs(os.path.dirname(dst), exist_ok=True)
ct.run(ct.tool("dsp"), "encode", wavs[0], dst, "--like", ref)
