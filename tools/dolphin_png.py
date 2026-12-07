"""Dolphin custom-texture PNGs -> Wii .wit, for textures that live as loose files under tex_wi_v2.

Dolphin names a replacement `tex1_<w>x<h>_[m_]<xxh64>_<fmt>.png` (w x h: the ORIGINAL texture's size; `m_`: it has
mip levels; the hash: XXH64, seed 0, over the base level's GX bytes; fmt 14 = CMPR). The disc tree has the
same bytes in `tex_wi_v2/**/*.wit` (a 32-byte header, then the levels; a CMPR2 texture, flags 0x201 with 32 bpp, is
two CMPR planes: colour, then a grey alpha plane, each hashed on its own). So the hash finds the .wit, offline:

    idx = build_index(wii_dir, sizes)            # {hash: [(rel path, plane, w, h)]} for CMPR wits of those sizes
    convert(wit_bytes, {plane: (rgba array)}, max_side)   # -> new .wit bytes at the PNG's resolution

Verified by hand on `misctex/buttons/padbuttons.wit`: planes hash to the two names in the Dynamic Input pack.
Only the base level is hashed (Dolphin does the same), so a texture whose base level the PNG pack saw is found.
numpy and Pillow are needed (not xxhash: a pure Python XXH64 is the fallback, the `xxhash` package is used if present).
"""
import os
import re
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import x2t_to_wit as xw  # noqa: E402

NAME = re.compile(r"tex1_(\d+)x(\d+)_(m_)?([0-9a-f]{16})_(\d+)\.png$", re.I)

try:
    import xxhash

    def xxh64(b):
        return xxhash.xxh64_intdigest(b)
except ImportError:      # pure Python XXH64 (seed 0)
    _M = (1 << 64) - 1
    _P1, _P2, _P3, _P4, _P5 = 11400714785074694791, 14029467366897019727, 1609587929392839161, 9650029242287828579, 2870177450012600261

    def _rotl(x, r):
        return ((x << r) | (x >> (64 - r))) & _M

    def _round(acc, inp):
        return (_rotl((acc + inp * _P2) & _M, 31) * _P1) & _M

    def _merge(acc, v):
        return ((acc ^ _round(0, v)) * _P1 + _P4) & _M

    def xxh64(b):
        n, i = len(b), 0
        if n >= 32:
            v = [(_P1 + _P2) & _M, _P2, 0, (-_P1) & _M]
            for _ in range(n // 32):
                for k, x in enumerate(struct.unpack_from("<4Q", b, i)):
                    v[k] = _round(v[k], x)
                i += 32
            h = (_rotl(v[0], 1) + _rotl(v[1], 7) + _rotl(v[2], 12) + _rotl(v[3], 18)) & _M
            for x in v:
                h = _merge(h, x)
        else:
            h = _P5
        h = (h + n) & _M
        while i + 8 <= n:
            h = (_rotl(h ^ _round(0, struct.unpack_from("<Q", b, i)[0]), 27) * _P1 + _P4) & _M
            i += 8
        if i + 4 <= n:
            h = (_rotl(h ^ (struct.unpack_from("<I", b, i)[0] * _P1 & _M), 23) * _P2 + _P3) & _M
            i += 4
        while i < n:
            h = (_rotl(h ^ (b[i] * _P5 & _M), 11) * _P1) & _M
            i += 1
        h ^= h >> 33
        h = (h * _P2) & _M
        h ^= h >> 29
        h = (h * _P3) & _M
        return h ^ (h >> 32)


def build_index(wii_dir, sizes):
    """Hash the base-level planes of every CMPR .wit whose (w, h) is in `sizes`."""
    idx = {}
    for dp, _, fn in os.walk(wii_dir):
        for f in fn:
            if not f.endswith(".wit"):
                continue
            p = os.path.join(dp, f)
            with open(p, "rb") as fh:
                d = fh.read()
            if len(d) < 32:
                continue
            w, h, bpp, mips, flags = struct.unpack(">5I", d[:20])
            if (flags & 0x201) != 0x201 or bpp not in (24, 32) or (w, h) not in sizes:
                continue
            sz = [xw.level_bytes("CMPR", *x) for x in xw.level_dims(w, h, mips)]
            tot, b0 = sum(sz), sz[0]
            for pl in range(2 if bpp == 32 else 1):
                o = 32 + pl * tot
                if o + b0 <= len(d):
                    idx.setdefault(xxh64(d[o:o + b0]), []).append((os.path.relpath(p, wii_dir).replace(os.sep, "/"), pl, w, h))
    return idx


def convert(wit_bytes, planes, max_side):
    """planes: {0: RGBA array (colour), 1: RGBA array (alpha in R)} for the planes the pack has; the other plane
    is taken from the original, resized. Result: a .wit with the original's class and flags at the pack's size
    (box-halved while above max_side); mip levels only if the original had them."""
    from PIL import Image
    wi = xw.parse_wit(wit_bytes)
    cls = wi["cls"]
    h, w = max((v.shape[:2] for v in planes.values()), key=lambda t: t[0] * t[1])
    while max(w, h) > max_side and min(w, h) > 8:
        h, w = max(1, h // 2), max(1, w // 2)
    old = xw.decode_wit(wi, 0)

    def fit(img):
        return np.asarray(Image.fromarray(img).resize((w, h), Image.LANCZOS)) if img.shape[:2] != (h, w) else img
    planes = {k: fit(v) for k, v in planes.items()}
    rgba = planes[0].copy() if 0 in planes else fit(old).copy()
    if cls == "CMPR2":
        rgba[..., 3] = planes[1][..., 0] if 1 in planes else fit(old)[..., 3]
    else:
        rgba[..., 3] = 255
    mips = 0
    if wi["mips"] > 0:
        mips = max(0, min(wi["mips"], int(np.log2(min(w, h))) - 2))
    levels = [rgba]
    for _ in range(mips):
        levels.append(xw.downsample(levels[-1]))
    hdr = dict(w=w, h=h, bpp=wi["bpp"], flags=wi["flags"], f5=wi["f5"], f67=wi["f67"], cls=cls)
    return xw.build_wit(hdr, levels)
