"""Template for a string mod: read one shipped .bs from the user's DATA, change a string, write it to disc/.
    python -I build.py --data <DATA> --out <mods/this-mod/disc>
"""
import argparse
import os
import subprocess
import sys

REL = "assets/bf/strings_wi_v12/english/strings_global.bs"
KEY, TEXT = "STR_HINT_PLAY", "Start playing Battlefront III. (this line comes from a mod)"

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()
tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools", "bs_strings.py")
dst = os.path.join(a.out, *REL.split("/"))
os.makedirs(os.path.dirname(dst), exist_ok=True)
subprocess.check_call([sys.executable, "-I", tool, "set", os.path.join(a.data, "files", *REL.split("/")), KEY, TEXT, "-o", dst])
