"""Find and read the community packs a mod installs from (the user's own downloads; nothing is stored in the repo).

    from packs import find_zip
    z = find_zip("ZAUGG_MODS", "Muted_Blank_Sounds.zip")   # a zipfile.ZipFile; the env var names a folder (searched recursively)
"""
import glob
import os
import sys
import zipfile


def find_zip(envvar, name):
    root = os.environ.get(envvar, "")
    if not os.path.isdir(root):
        sys.exit(f"set {envvar} to the folder holding your download of {name} (docs/MODDING.md, 'Where the packs come from')")
    hits = glob.glob(os.path.join(root, "**", name), recursive=True)
    if not hits:
        sys.exit(f"{name} not found under {root}")
    return zipfile.ZipFile(hits[0])


def safe(rel):
    """A zip member path made safe to write under a folder: no drive, no .., no leading slash."""
    parts = [p for p in rel.replace("\\", "/").split("/") if p]
    if ".." in parts or (parts and ":" in parts[0]):
        sys.exit("unsafe path in zip: " + rel)
    return parts
