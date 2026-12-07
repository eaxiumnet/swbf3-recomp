"""Mods for the run folder: per-mod folders under mods/, replacing disc files.

    mods/<NN-name>/mod.ini     [mod] name, author, version, description, on (1 = enabled by default)
    mods/<NN-name>/disc/...    files that replace (or add to) the game's files/ tree
    mods/<NN-name>/build.py    optional: makes disc/ (and res_edits.tsv) from the user's own game data
    mods/<NN-name>/res_edits.tsv   optional, written by build.py: .res field edits (tools/res_edits.py)
    mods/<NN-name>/string_edits.tsv  optional (committed, or written by build.py): string table edits (tools/string_edits.py)
    mods/local.ini             optional, git-ignored: [mods] <folder>=1|0 overrides `on`

docs/MODDING.md is the user's guide. Mods apply in folder-name order, a later mod
wins. The result is RUN/extract/overlay/files (wiikit's disc layer reads it before
files/); tools/make_fst.py then lists those files with their own sizes.
"""
import configparser
import os
import shutil
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_DIR = os.path.join(REPO, "mods")


class Mod:
    def __init__(self, path):
        self.path = path
        self.folder = os.path.basename(path)
        cp = configparser.ConfigParser(interpolation=None)
        cp.read(os.path.join(path, "mod.ini"), encoding="utf-8")
        m = cp["mod"] if cp.has_section("mod") else {}
        self.name = m.get("name", self.folder)
        self.author = m.get("author", "")
        self.version = m.get("version", "")
        self.description = m.get("description", "")
        self.on = m.get("on", "1").strip().lower() not in ("0", "false", "no", "off")
        self.disc = os.path.join(path, "disc")
        self.build_py = os.path.join(path, "build.py")
        self.edits = os.path.join(path, "res_edits.tsv")
        self.string_edits = os.path.join(path, "string_edits.tsv")

    def built(self):
        return os.path.isfile(self.edits) or os.path.isfile(self.string_edits) or (os.path.isdir(self.disc) and any(f for _, _, f in os.walk(self.disc)))


def discover(mods_dir=DEFAULT_DIR, enable=(), disable=()):
    """Mods in folder-name order, with `on` from mod.ini, then local.ini, then the arguments."""
    local = configparser.ConfigParser(interpolation=None)
    local.optionxform = str
    local.read(os.path.join(mods_dir, "local.ini"), encoding="utf-8")
    mods = []
    if not os.path.isdir(mods_dir):
        return mods
    for d in sorted(os.listdir(mods_dir), key=str.lower):
        p = os.path.join(mods_dir, d)
        if not os.path.isfile(os.path.join(p, "mod.ini")):
            continue
        m = Mod(p)
        if local.has_option("mods", d):
            m.on = local.getboolean("mods", d)
        if d in enable:
            m.on = True
        if d in disable:
            m.on = False
        mods.append(m)
    return mods


def build(mod, data, prev=()):
    """Run the mod's build.py: it writes mod/disc from DATA (the game's read-only folder)."""
    if not os.path.isfile(mod.build_py):
        return True
    shutil.rmtree(mod.disc, ignore_errors=True)
    for f in (mod.edits, mod.string_edits):   # tables a build.py writes; a mod with build.py never commits them
        if os.path.isfile(f):
            os.remove(f)
    env = dict(os.environ, MODS_PREV_DISC=os.pathsep.join(prev))   # earlier enabled mods (tools/frdres.py merges onto them)
    r = subprocess.run([sys.executable, "-I", mod.build_py, "--data", data, "--out", mod.disc], env=env)
    return r.returncode == 0


def apply(mods, extract):
    """Wipe EXTRACT/overlay and copy every enabled, built mod's disc/ into overlay/files in order.
    Returns [(mod, file count)]. Only ever writes under EXTRACT/overlay."""
    overlay = os.path.realpath(os.path.join(extract, "overlay"))
    if overlay.lower().startswith(os.path.realpath(os.path.join(extract, "files")).lower()) or "c:\\games" in overlay.lower():
        sys.exit("refusing: the overlay would be inside the game folder")
    shutil.rmtree(overlay, ignore_errors=True)
    os.makedirs(os.path.join(overlay, "files"))
    done = []
    for m in mods:
        if not m.on:
            continue
        if not m.built():
            print(f"mod {m.folder}: no disc/ files (run with --build); skipped")
            continue
        n = 0
        if os.path.isfile(m.edits):
            print(f"mod {m.folder} ({m.name}): .res edits from res_edits.tsv")
        if os.path.isfile(m.string_edits):
            print(f"mod {m.folder} ({m.name}): string edits from string_edits.tsv")
        for root, _, names in os.walk(m.disc):
            for f in names:
                src = os.path.join(root, f)
                dst = os.path.join(overlay, "files", os.path.relpath(src, m.disc))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copyfile(src, dst)
                n += 1
        done.append((m, n))
        print(f"mod {m.folder} ({m.name}): {n} file(s)")
    return done
