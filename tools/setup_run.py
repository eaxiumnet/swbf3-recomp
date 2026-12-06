"""Make a wiiboot run folder from the game's read-only DATA folder.

    py -3.13 tools/setup_run.py --data C:/Games/SWBF3_0112/DATA --run C:/Users/Support/Downloads/SWBF3_work/recomp/run

Copies sys/, disc/, ticket.bin, tmd.bin, cert.bin into RUN/extract (small),
links RUN/extract/files to DATA/files (a junction: read only, wiikit opens
disc files "rb"), then writes a FST of every loose file (tools/make_fst.py).
Nothing is ever written under --data.
"""
import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", required=True)
    ap.add_argument("--run", required=True)
    a = ap.parse_args()
    ext = os.path.join(a.run, "extract")
    if os.path.realpath(ext).lower().startswith(os.path.realpath(a.data).lower()):
        sys.exit("--run must not be inside --data")
    for d in ("sys", "disc"):
        shutil.copytree(os.path.join(a.data, d), os.path.join(ext, d), dirs_exist_ok=True)
    for f in ("ticket.bin", "tmd.bin", "cert.bin"):
        shutil.copy2(os.path.join(a.data, f), ext)
    for d in ("nand", "fonts"):
        os.makedirs(os.path.join(a.run, d), exist_ok=True)
    files = os.path.join(ext, "files")
    if not os.path.exists(files):
        subprocess.check_call(["cmd", "/c", "mklink", "/J", files, os.path.join(a.data, "files")])
    if os.path.exists(os.path.join(ext, "sys", "fst.orig.bin")):   # a fresh copy of the disc's FST
        os.replace(os.path.join(ext, "sys", "fst.bin"), os.path.join(ext, "sys", "fst.orig.bin"))
    subprocess.check_call([sys.executable, os.path.join(HERE, "make_fst.py"), ext])


if __name__ == "__main__":
    main()
