"""Make a wiiboot run folder from the game's read-only DATA folder.

    py -3.13 tools/setup_run.py --data C:/Games/SWBF3_0112/DATA --run <work>/SWBF3_work/recomp/run
        [--mods DIR] [--no-mods] [--build] [--rebuild] [--enable NAME]... [--disable NAME]...

Copies sys/, disc/, ticket.bin, tmd.bin, cert.bin into RUN/extract (small),
links RUN/extract/files to DATA/files (a junction: read only, wiikit opens
disc files "rb"), applies the enabled mods (tools/mods.py, docs/MODDING.md)
into RUN/extract/overlay, then writes a FST of every loose file plus the
overlay (tools/make_fst.py). Nothing is ever written under --data.
Safe to re-run: the overlay is rebuilt from scratch, so a disabled mod leaves nothing.
"""
import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mods as modlib  # noqa: E402
import res_edits  # noqa: E402
import string_edits  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", required=True)
    ap.add_argument("--run", required=True)
    ap.add_argument("--mods", default=modlib.DEFAULT_DIR, help="mods folder (default: <repo>/mods)")
    ap.add_argument("--no-mods", action="store_true", help="vanilla: no mod applied")
    ap.add_argument("--build", action="store_true", help="run build.py of each enabled mod that has no disc/ yet")
    ap.add_argument("--rebuild", action="store_true", help="run build.py of each enabled mod, even if it has a disc/")
    ap.add_argument("--enable", action="append", default=[], help="mod folder to switch on for this run")
    ap.add_argument("--disable", action="append", default=[], help="mod folder to switch off for this run")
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
        subprocess.check_call(["cmd", "/c", "mklink", "/J", os.path.normpath(files), os.path.normpath(os.path.join(a.data, "files"))])
    if os.path.exists(os.path.join(ext, "sys", "fst.orig.bin")):   # a fresh copy of the disc's FST
        os.replace(os.path.join(ext, "sys", "fst.bin"), os.path.join(ext, "sys", "fst.orig.bin"))
    mods = [] if a.no_mods else modlib.discover(a.mods, a.enable, a.disable)
    prev = []
    for m in mods:
        if not m.on:
            continue
        if (a.build or a.rebuild) and (a.rebuild or not m.built()):
            print(f"building mod {m.folder} ...")
            if not modlib.build(m, a.data, prev):
                print(f"mod {m.folder}: build FAILED; skipped")
                m.on = False
                continue
        prev.append(m.disc)
    modlib.apply(mods, ext)
    res_edits.apply_all(mods, a.data, ext)   # .res edits of all enabled mods, one compile per manager
    string_edits.apply_all(mods, a.data, ext)   # string table edits of all enabled mods, one write per table
    subprocess.check_call([sys.executable, os.path.join(HERE, "make_fst.py"), ext])


if __name__ == "__main__":
    main()
