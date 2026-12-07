"""Build disc/ for the Dantooine guide fix: rewrite 9 words of the guide's OMV script.

    python -I build.py --data <DATA> --out <disc>

The story script deletes its trigger obj3Trig only on the lead villager's survival path; the new words delete it
on both paths, so the objective after the barn can end (docs/fixes.md W14). Words are big-endian u32 at
0x10 + 4 * index. The build checks the shipped file's size, CRC-32 and every old word first.
"""
import argparse
import os
import struct
import zlib

REL = "assets/bf/omv_v10/scripts/dantooine/story/dantooine_guide.omv"
SIZE, CRC = 3000, 0xFE64DC8F
EDITS = [  # (word index, shipped, new)
    (0x28D, 0x25, 0x06), (0x28E, 0x2CB, 0x03), (0x29C, 0x0, 0x05), (0x29D, 0x0, 0x03), (0x29E, 0x33, 0x20),
    (0x29F, 0x0, 0x24), (0x2A0, 0x10000, 0x20), (0x2A1, 0x1, 0x26), (0x2A2, 0x185, 0x2CB),
]

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()
d = bytearray(open(os.path.join(a.data, "files", *REL.split("/")), "rb").read())
if len(d) != SIZE or zlib.crc32(d) != CRC:
    raise SystemExit(f"{REL}: not the shipped file (size {len(d)}, crc {zlib.crc32(d):08X}); not patched")
for i, old, new in EDITS:
    got = struct.unpack_from(">I", d, 0x10 + 4 * i)[0]
    if got != old:
        raise SystemExit(f"{REL}: word {i:#x} is {got:#x}, expected {old:#x}; not patched")
    struct.pack_into(">I", d, 0x10 + 4 * i, new)
dst = os.path.join(a.out, *REL.split("/"))
os.makedirs(os.path.dirname(dst), exist_ok=True)
open(dst, "wb").write(d)
print(REL, "patched")
