"""Build disc/ for the 30-map pack from the user's download of xbenjames/SWBF3-PC's `packs` release.

    XB_PACKS=<folder holding the Addon-*.zip assets of the release>  python -I build.py --data <DATA> --out <disc>

Nothing of the pack is stored in this repository. The newest upload of each asset family is used (the names
below; an older variant is used with a warning). Files under `Addon/` are copied to disc/ with the same path
(models, terrain, textures, descriptors, nav, minimaps, sarlacc). Two things are made, not copied:
  * data/bf/levelselect.res: the user's own loose file plus the pack's 30 new `levelselect` blocks;
  * the 30 level names and spawn-post names (209 strings) from the pack's bf2maps/*_map.txt, added to the
    English strings_global.bs (the pack leaves them to the PC port's runtime).
Credit: KadeFett / xbenjames (the conversion and packs), Pandemic / Lucasfilm (the original maps).
"""
import argparse
import glob
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import bs_strings  # noqa: E402

# newest upload (2026-12-06 23:2x UTC) of each family
NEWEST = ["Addon-assets-0-b67d04275c", "Addon-assets-1-19181df3df", "Addon-assets-2-d7300f11de",
          "Addon-assets-3-8f2ee36df3", "Addon-assets-4-50cfef6d0d", "Addon-assets-5-804e9f2acb",
          "Addon-assets-6-0270a43aba", "Addon-assets-7-ae7ed0e703", "Addon-assets-a-cf41433f6d",
          "Addon-assets-b-85ab929d78", "Addon-assets-o-04fae6c101", "Addon-assets-r-2499e3d06b",
          "Addon-assets-t-90c148e8a6", "Addon-data-l-127f6cdb88"]

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--levelselect-only", action="store_true", help="write only levelselect.res and the strings (for tests that swap maps)")
ap.add_argument("--only", default="", help="comma list of map names (bf1_tat2,...): only those maps' own files; for tests")
a = ap.parse_args()
packs = os.environ.get("XB_PACKS", "")
if not os.path.isdir(packs):
    sys.exit("set XB_PACKS to the folder with the Addon-*.zip files of github.com/xbenjames/SWBF3-PC's `packs` release (docs/MODDING.md)")
zips = {}
for fam in NEWEST:
    name = fam + ".zip"
    p = next(iter(glob.glob(os.path.join(packs, "**", name), recursive=True)), None)
    if not p:
        stem = "-".join(fam.split("-")[:3])
        alt = sorted(glob.glob(os.path.join(packs, "**", stem + "-*.zip"), recursive=True))
        if not alt:
            sys.exit(f"missing {name} (family {stem}) in {packs}")
        print(f"warning: {name} not found, using {os.path.basename(alt[-1])} (an older upload may lack files)")
        p = alt[-1]
    zips[fam] = p

only = [x for x in a.only.split(",") if x]
mapre = re.compile(r"bf[12]_[a-z0-9]{4}")


def wanted(path):
    if not only:
        return True
    m = mapre.findall(path)
    return not m or any(x in only for x in m)    # shared files (generic textures) always


names = {}          # STR_ id -> text
newblocks = []
out = os.path.abspath(a.out)
n = 0
for fam, zp in zips.items():
    with zipfile.ZipFile(zp) as z:
        for info in z.infolist():
            if info.is_dir() or not info.filename.startswith("Addon/"):
                continue
            rel = info.filename[len("Addon/"):]
            if ".." in rel.split("/") or rel.startswith("/") or ":" in rel:
                sys.exit("unsafe path in zip: " + info.filename)
            if rel.endswith(".bak"):
                continue
            if rel.startswith("assets/bf/bf2maps/"):
                if rel.endswith("_map.txt"):
                    for ln in z.read(info).decode("utf-8", "replace").splitlines():
                        m = re.match(r"(?:name|post)\s+(STR_\w+)\s+(.+)", ln)
                        if m:
                            names[m.group(1)] = m.group(2).strip()
                continue
            if rel == "data/bf/levelselect.res":
                newblocks = re.findall(r"levelselect\s+(bf[12]_\w+)\s*\{.*?\n\}", z.read(info).decode("latin-1"), re.S)
                pack_ls = z.read(info).decode("latin-1")
                continue
            if a.levelselect_only or not wanted(rel):
                continue
            dst = os.path.join(out, *rel.split("/"))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, "wb") as f:
                f.write(z.read(info))
            n += 1
print(n, "files copied")

# levelselect.res: the user's own loose file + the pack's new blocks
stock = open(os.path.join(a.data, "files", "data", "bf", "levelselect.res"), "rb").read().decode("latin-1")
blocks = re.findall(r"(?:^|\n)((?://[^\n]*\n)*levelselect\s+(bf[12]_\w+)\s*\n?\{.*?\n\})", pack_ls, re.S)
keep = {nm: b for b, nm in blocks if (not only or nm in only) and f"levelselect {nm}" not in stock}
# the pack's flags are for the PC port; the Wii frontend lists local games only with k_lsLocal (and Instant Action wants k_lsNetworked like the stock maps)
keep = {k: b.replace('flags = "k_lsWii|k_lsLinux|k_lsWindows"', 'flags = "k_lsWii|k_lsLinux|k_lsWindows|k_lsLocal|k_lsNetworked"') for k, b in keep.items()}

# The Wii frontend's planet grid is fixed: a new block is not reachable from it. A "swap" puts a pack map in place
# of the stock Instant Action entry of a planet (the block keeps the stock name, so the planet picks the pack map).
swaps = os.environ.get("XB_SWAP")
if swaps is None:
    import configparser
    cp = configparser.ConfigParser()
    cp.optionxform = str
    cp.read(os.path.join(HERE, "swap.ini"))
    swaps = ",".join(f"{k}={v}" for k, v in cp["swap"].items()) if cp.has_section("swap") else ""
for pair in [x for x in swaps.split(",") if x]:
    planet, nm = pair.split("=")
    if nm not in keep:
        sys.exit(f"swap {pair}: no such pack map (--only filter?)")
    pat = re.compile(r"levelselect\s+" + re.escape(planet) + r"\s*\n?\{.*?\n\}", re.S)
    if not pat.search(stock):
        sys.exit(f"swap {pair}: no stock levelselect block called {planet}")
    stock = pat.sub(lambda m: re.sub(r"levelselect\s+\w+", "levelselect " + planet, keep.pop(nm), 1), stock, count=1)
    print(f"swap: planet entry {planet} now starts {nm}")
keep = list(keep.values())
dst = os.path.join(out, "data", "bf", "levelselect.res")
os.makedirs(os.path.dirname(dst), exist_ok=True)
txt = stock.rstrip() + "\n\n" + "\n\n".join(x.strip() for x in keep) + "\n"
# the file table states the size, so a rewrite for another swap must fit: pad to 64 KiB (the parser ignores blank space)
assert len(txt) < 65536
with open(dst, "wb") as f:
    f.write((txt + " " * (65535 - len(txt)) + "\n").encode("latin-1"))
print(len(keep), "unswapped levelselect blocks added")

# strings
src = os.path.join(a.data, "files", "assets", "bf", "strings_wi_v12", "english", "strings_global.bs")
b = bs_strings.Bs(open(src, "rb").read())
for k, v in sorted(names.items()):
    b.add_text(k, v)
dst = os.path.join(out, "assets", "bf", "strings_wi_v12", "english", "strings_global.bs")
os.makedirs(os.path.dirname(dst), exist_ok=True)
open(dst, "wb").write(b.build())
print(len(names), "strings added")
