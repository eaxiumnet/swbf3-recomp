"""Write a Wii FST (sys/fst.bin) that lists every file under an extracted tree's files/.

    py -3.13 tools/make_fst.py EXTRACT_DIR [--files DIR]

The game's DATA folder holds ~62,000 loose files (data/bf/*.res ...) that the
disc's own FST (3,632 entries) does not list, and the engine opens them by
path (DVDOpen "data/bf/settings.res"). wiikit's disc layer maps FST offsets to
host files, so a FST built from the host tree serves them all. Offsets are
synthetic (sequential from 1 GiB, 32 KiB aligned); nothing is read from them
except through this FST. The original is kept as sys/fst.orig.bin; boot.bin's
FST size fields are updated in the copy under EXTRACT_DIR (never in the game folder).
"""
import os
import struct
import sys


def build(files_dir, overlay_dir=None):
    """FST bytes of files_dir plus overlay_dir (same relative layout; an overlay
    file replaces the one under files_dir, so its size is the one the FST states,
    and an overlay-only file is added). Returns (bytes, entries, aliases)."""
    entries, names = [], bytearray(b"\0")          # root has the empty name at 0

    def name_off(n):
        o = len(names)
        names.extend(n.encode("latin-1") + b"\0")
        return o

    off = 0x40000000
    aliases = []                                    # (relative path, source) copied into the overlay

    def listing(rel):
        """{lowercase name: (name, host path)} of the directory `rel` (a list of names). Sources, last wins:
        files/, a `data` directory's sibling `gendata` files it lacks (the engine asks for
        embed_wi_v4/data/bf/mgrsetup/particlemgr.war; the unpacked tree has it only under gendata/),
        and the overlay."""
        items = {}

        def add(d, over):
            if os.path.isdir(d):
                for n in os.listdir(d):
                    if over or n.lower() not in items:
                        items[n.lower()] = (items[n.lower()][0] if n.lower() in items else n, os.path.join(d, n))

        add(os.path.join(files_dir, *rel), True)
        if "data" in rel:
            k = len(rel) - 1 - rel[::-1].index("data")
            g = [files_dir, *rel[:k], "gendata", *rel[k + 1:]]
            if os.path.isdir(os.path.join(*g)):
                before = set(items)
                add(os.path.join(*g), False)
                for key in sorted(set(items) - before):
                    if os.path.isfile(items[key][1]):
                        aliases.append((os.path.join(*rel, items[key][0]), items[key][1]))
        if overlay_dir:
            add(os.path.join(overlay_dir, *rel), True)
        return items

    def walk(rel, parent):
        nonlocal off
        items = listing(rel)
        for key in sorted(items):
            n, p = items[key]
            if os.path.isdir(p):
                i = len(entries)
                entries.append([1, name_off(n), parent, 0])
                walk(rel + [n], i)
                entries[i][3] = len(entries)       # one past its last entry
            else:
                size = os.path.getsize(p)
                entries.append([0, name_off(n), off >> 2, size])
                off = (off + size + 0x7FFF) & ~0x7FFF

    entries.append([1, 0, 0, 0])
    walk([], 0)
    entries[0][3] = len(entries)
    out = bytearray()
    for typ, no, a, b in entries:
        out += struct.pack(">III", typ << 24 | no, a, b)
    out += names
    while len(out) % 4:
        out += b"\0"
    assert off >> 2 < 1 << 32, "tree too large for 32-bit shifted offsets"
    return bytes(out), len(entries), aliases


def main():
    root = sys.argv[1]
    files = sys.argv[sys.argv.index("--files") + 1] if "--files" in sys.argv else os.path.join(root, "files")
    sysdir = os.path.join(root, "sys")
    if os.path.realpath(sysdir).lower().startswith("c:\\games"):
        sys.exit("refusing to write under C:\\Games: point EXTRACT_DIR at a working copy")
    fst_path, orig = os.path.join(sysdir, "fst.bin"), os.path.join(sysdir, "fst.orig.bin")
    if not os.path.exists(orig):
        os.replace(fst_path, orig)
    overlay = os.path.join(root, "overlay", "files")
    data, n, aliases = build(files, overlay)
    import shutil
    copied = 0
    for rel, src in aliases:                       # copies under EXTRACT_DIR/overlay (wiikit disc.cpp); a mod's file stays
        dst = os.path.join(overlay, rel)
        if os.path.exists(dst):
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
        copied += 1
    print(f"{copied} gendata aliases copied to overlay/files")
    with open(fst_path, "wb") as f:
        f.write(data)
    boot = bytearray(open(os.path.join(sysdir, "boot.bin"), "rb").read())
    struct.pack_into(">II", boot, 0x428, len(data) >> 2, len(data) >> 2)
    open(os.path.join(sysdir, "boot.bin"), "wb").write(boot)
    print(f"fst.bin: {n} entries, {len(data)} bytes")


if __name__ == "__main__":
    main()
