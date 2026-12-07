"""Shared helpers for mods built with tools/convert (the Rust converters).

    CONVERT_BIN   folder with the built dsp / lvlsnd / odf binaries
                  (default tools/convert/target/release, built with cargo when missing)
    SWBF2_LVL     your Battlefront II (2005) LVL folder: _LVL_PC of a PC install, or
                  DATA/_LVL_PS2 of the PS2 disc (the folder holding CORE.LVL and SIDE/)
    SWBF1_LVL     the same for Battlefront (2004)
"""
import os
import shutil
import subprocess
import sys

CONVERT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def tool(name):
    d = os.environ.get("CONVERT_BIN") or os.path.join(CONVERT, "target", "release")
    exe = os.path.join(d, name + (".exe" if os.name == "nt" else ""))
    if not os.path.isfile(exe) and not os.environ.get("CONVERT_BIN"):
        if not shutil.which("cargo"):
            sys.exit(f"{exe} missing and no cargo to build it: build tools/convert (cargo build --release) or set CONVERT_BIN")
        subprocess.check_call(["cargo", "build", "--release", "--quiet"], cwd=CONVERT)
    if not os.path.isfile(exe):
        sys.exit(f"{exe} missing: set CONVERT_BIN to the folder with the built converters")
    return exe


def lvl_root(var):
    d = os.environ.get(var, "")
    if not d or not os.path.isdir(d):
        sys.exit(f"set {var} to your own game's LVL folder (see tools/convert/README.md); skipped")
    for name in os.listdir(d):   # the PS2 disc spells it CORE.LVL, PC installs core.lvl
        if name.lower() == "core.lvl":
            return d
    sys.exit(f"{var}={d}: no core.lvl there; point it at the folder holding CORE.LVL and SIDE/")


def find(root, rel):
    """Case-insensitive path lookup under root (PS2 discs are upper case, PC installs mixed)."""
    cur = root
    for part in rel.replace("\\", "/").split("/"):
        hit = [n for n in os.listdir(cur) if n.lower() == part.lower()]
        if not hit:
            sys.exit(f"{rel} not found under {root}")
        cur = os.path.join(cur, hit[0])
    return cur


def run(*cmd):
    subprocess.check_call([str(c) for c in cmd])
