#!/usr/bin/env python
"""Convert Xbox 360 .x2t textures to Wii-format .wit at the 360 resolution.

Run:  python -I x2t_to_wit.py selftest --wii <tex_wi_v2/misctex> --x360 <tex_xb_v7/misctex> --png <dir>
      python -I x2t_to_wit.py convert  --wii ... --x360 ... --out <Addon/assets/bf/tex_wi_v2/misctex>
Needs numpy (+ Pillow only for selftest PNGs). Formats worked out from the files themselves
(see research/hd_ui.md); no game data is embedded. Inputs are only read.

.wit  = 32-byte BE header (w, h, srcbpp, mips, flags, 1, 0, 0) + levels, each padded to GX tiles.
        (srcbpp, flags&0x201): 32/0x201 CMPR colour plane then a CMPR gray alpha plane (all levels each),
        24/0x201 CMPR, 32/0x200 RGBA8, 24/0x200 RGB565, 16/0x200 IA8, 8/0x200 I8.
.x2t  = Xenos-tiled base level + mip tail + 24-byte BE footer (w, h, bpp, mips<<16|0xa, fmt, flags);
        fmt 5 DXT1, 4 DXT5 (16-bit byte-swapped blocks), 3 A8R8G8B8 (32-bit BE words).
"""
import os, sys, struct, glob, argparse
import numpy as np

# ---------------------------------------------------------------- Wii side
TILE = {'CMPR': (8, 8, 32), 'RGBA8': (4, 4, 64), 'RGB565': (4, 4, 32), 'IA8': (4, 4, 32), 'I8': (8, 4, 32)}
CLASS = {(32, 0x201): 'CMPR2', (24, 0x201): 'CMPR', (32, 0x200): 'RGBA8',
         (24, 0x200): 'RGB565', (16, 0x200): 'IA8', (8, 0x200): 'I8'}
BASE = {'CMPR2': 'CMPR', 'CMPR': 'CMPR', 'RGBA8': 'RGBA8', 'RGB565': 'RGB565', 'IA8': 'IA8', 'I8': 'I8'}
REV2 = np.array([sum(((b >> (2 * i)) & 3) << (6 - 2 * i) for i in range(4)) for b in range(256)], np.uint8)


def level_dims(w, h, mips):
    return [(max(1, w >> i), max(1, h >> i)) for i in range(mips + 1)]


def tiles(cls, w, h):
    tw, th, _ = TILE[BASE[cls]]
    return -(-h // th), -(-w // tw)


def level_bytes(cls, w, h):
    ny, nx = tiles(cls, w, h)
    return ny * nx * TILE[BASE[cls]][2]


def parse_wit(d):
    w, h, bpp, mips, flags, f5, f6, f7 = struct.unpack('>8I', d[:32])
    cls = CLASS.get((bpp, flags & 0x201))
    if cls is None or flags & 0x10000:
        raise ValueError('unsupported wit class bpp=%d flags=%#x' % (bpp, flags))
    dims = level_dims(w, h, mips)
    sizes = [level_bytes(cls, *x) for x in dims]
    nplane = 2 if cls == 'CMPR2' else 1
    if len(d) != 32 + nplane * sum(sizes):
        raise ValueError('size %d != expected %d' % (len(d), 32 + nplane * sum(sizes)))
    planes, o = [], 32
    for _ in range(nplane):
        lv = []
        for s in sizes:
            lv.append(d[o:o + s]); o += s
        planes.append(lv)
    return dict(w=w, h=h, bpp=bpp, mips=mips, flags=flags, f5=f5, f67=(f6, f7), cls=cls, dims=dims, planes=planes)


def unpack_level(cls, raw, w, h):
    """raw tile bytes -> canonical padded array (no cropping, padding bytes kept)."""
    ny, nx = tiles(cls, w, h)
    a = np.frombuffer(raw, np.uint8)
    b = BASE[cls]
    if b == 'CMPR':   # -> (BH, BW, 8) GX blocks
        return a.reshape(ny, nx, 2, 2, 8).transpose(0, 2, 1, 3, 4).reshape(ny * 2, nx * 2, 8)
    if b == 'RGBA8':  # -> (H, W, 4) as A,R,G,B
        t = a.reshape(ny, nx, 2, 4, 4, 2)
        p = np.concatenate([t[:, :, 0], t[:, :, 1]], axis=-1)           # (ny,nx,4,4,4) A R G B
        return p.transpose(0, 2, 1, 3, 4).reshape(ny * 4, nx * 4, 4)
    if b in ('RGB565', 'IA8'):  # -> (H, W, 2) raw bytes
        return a.reshape(ny, nx, 4, 4, 2).transpose(0, 2, 1, 3, 4).reshape(ny * 4, nx * 4, 2)
    return a.reshape(ny, nx, 4, 8).transpose(0, 2, 1, 3).reshape(ny * 4, nx * 8)   # I8


def pack_level(cls, arr):
    b = BASE[cls]
    if b == 'CMPR':
        BH, BW, _ = arr.shape
        return arr.reshape(BH // 2, 2, BW // 2, 2, 8).transpose(0, 2, 1, 3, 4).tobytes()
    if b == 'RGBA8':
        H, W, _ = arr.shape
        t = arr.reshape(H // 4, 4, W // 4, 4, 4).transpose(0, 2, 1, 3, 4)   # ny,nx,4,4,ARGB
        return np.stack([t[..., :2], t[..., 2:]], axis=2).tobytes()
    if b in ('RGB565', 'IA8'):
        H, W, _ = arr.shape
        return arr.reshape(H // 4, 4, W // 4, 4, 2).transpose(0, 2, 1, 3, 4).tobytes()
    H, W = arr.shape
    return arr.reshape(H // 4, 4, W // 8, 8).transpose(0, 2, 1, 3).tobytes()


def gx_to_dxt(blk):  # GX CMPR block (BE colours, MSB-first indices) <-> DXT1 little-endian block (an involution)
    o = blk.copy()
    o[..., 0], o[..., 1], o[..., 2], o[..., 3] = blk[..., 1], blk[..., 0], blk[..., 3], blk[..., 2]
    o[..., 4:] = REV2[blk[..., 4:]]
    return o


dxt_to_gx = gx_to_dxt


def dxt1_decode(blk):
    """(BH,BW,8) DXT1 LE blocks -> (BH*4,BW*4,4) RGBA uint8 (c0<=c1: 3 colour + transparent)."""
    BH, BW = blk.shape[:2]
    c0 = blk[..., 0].astype(np.int32) | blk[..., 1].astype(np.int32) << 8
    c1 = blk[..., 2].astype(np.int32) | blk[..., 3].astype(np.int32) << 8

    def x(c):
        r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
        return np.stack([r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2], -1)
    p0, p1 = x(c0), x(c1)
    four = (c0 > c1)[..., None]
    p2 = np.where(four, (2 * p0 + p1) // 3, (p0 + p1) // 2)
    p3 = np.where(four, (p0 + 2 * p1) // 3, 0)
    pal = np.stack([p0, p1, p2, p3], -2)                                  # BH,BW,4,3
    pa = np.full((BH, BW, 4, 1), 255, np.int32)
    pa[:, :, 3, 0] = np.where(four[..., 0], 255, 0)
    pal = np.concatenate([pal, pa], -1)                                   # BH,BW,4,4
    idx = ((blk[..., 4:, None] >> (2 * np.arange(4))) & 3).reshape(BH, BW, 16).astype(np.intp)
    out = np.empty((BH, BW, 16, 4), np.uint8)
    for k in range(4):
        out[..., k] = np.take_along_axis(pal[..., k], idx, 2)
    return out.reshape(BH, BW, 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(BH * 4, BW * 4, 4)


def dxt5_alpha(blk8):
    """(BH,BW,8) DXT5 alpha blocks -> (BH*4,BW*4) uint8."""
    BH, BW = blk8.shape[:2]
    a0, a1 = blk8[..., 0].astype(np.int32), blk8[..., 1].astype(np.int32)
    bits = np.zeros((BH, BW), np.uint64)
    for i in range(6):
        bits |= blk8[..., 2 + i].astype(np.uint64) << np.uint64(8 * i)
    idx = ((bits[..., None] >> (np.uint64(3) * np.arange(16, dtype=np.uint64))) & np.uint64(7)).astype(np.intp)
    pal = np.zeros((BH, BW, 8), np.int32)
    pal[..., 0], pal[..., 1] = a0, a1
    big = a0 > a1
    for i in range(1, 7):
        pal[..., i + 1] = np.where(big, ((7 - i) * a0 + i * a1) // 7, 0)
    for i in range(1, 5):
        pal[..., i + 1] = np.where(big, pal[..., i + 1], ((5 - i) * a0 + i * a1) // 5)
    pal[..., 6] = np.where(big, pal[..., 6], 0)
    pal[..., 7] = np.where(big, pal[..., 7], 255)
    out = np.take_along_axis(pal, idx, 2).astype(np.uint8)
    return out.reshape(BH, BW, 4, 4).transpose(0, 2, 1, 3).reshape(BH * 4, BW * 4)


def decode_wit(wit, level=0, crop=True):
    """-> RGBA uint8 of one level. CMPR2 alpha = gray plane (R channel)."""
    cls, (w, h) = wit['cls'], wit['dims'][level]
    a = unpack_level(cls, wit['planes'][0][level], w, h)
    b = BASE[cls]
    if b == 'CMPR':
        img = dxt1_decode(gx_to_dxt(a))
        if cls == 'CMPR2':
            img[..., 3] = dxt1_decode(gx_to_dxt(unpack_level(cls, wit['planes'][1][level], w, h)))[..., 0]
    elif b == 'RGBA8':
        img = a[..., [1, 2, 3, 0]]
    elif b == 'RGB565':
        v = a[..., 0].astype(np.int32) << 8 | a[..., 1]
        r, g, bl = v >> 11, (v >> 5) & 63, v & 31
        img = np.stack([r << 3 | r >> 2, g << 2 | g >> 4, bl << 3 | bl >> 2, np.full(v.shape, 255)], -1).astype(np.uint8)
    elif b == 'IA8':
        img = np.stack([a[..., 1], a[..., 1], a[..., 1], a[..., 0]], -1)
    else:
        img = np.stack([a] * 3 + [np.full(a.shape, 255, np.uint8)], -1)
    return img[:h, :w] if crop else img


# ---------------------------------------------------------------- DXT1 encoder (bbox endpoints)
def _q565(c):
    c = np.clip(np.rint(c), 0, 255)
    return (np.rint(c[..., 0] * 31 / 255).astype(np.int32) << 11) | (np.rint(c[..., 1] * 63 / 255).astype(np.int32) << 5) \
        | np.rint(c[..., 2] * 31 / 255).astype(np.int32)


def _x565(c):
    r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
    return np.stack([r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2], -1).astype(np.float64)


def _blocks_from_endpoints(px, q0, q1):
    """px (BH,BW,16,3) float; q0,q1 565 ints -> DXT1 LE blocks (BH,BW,8), always 4-colour mode."""
    sw = q0 < q1
    q0, q1 = np.where(sw, q1, q0), np.where(sw, q0, q1)
    p0, p1 = _x565(q0), _x565(q1)
    pal = np.stack([p0, p1, (2 * p0 + p1) / 3, (p0 + 2 * p1) / 3], -2)       # BH,BW,4,3
    d = ((px[..., None, :] - pal[:, :, None]) ** 2).sum(-1)                   # BH,BW,16,4
    idx = d.argmin(-1)
    idx[q0 == q1] = 0
    ib = (idx.reshape(idx.shape[:2] + (4, 4)) << (2 * np.arange(4))).sum(-1).astype(np.uint8)
    out = np.empty(q0.shape + (8,), np.uint8)
    out[..., 0], out[..., 1], out[..., 2], out[..., 3] = q0 & 255, q0 >> 8, q1 & 255, q1 >> 8
    out[..., 4:] = ib
    return out


def _pixels_blocks(img):  # (H,W,C) -> (BH,BW,16,C)
    H, W, C = img.shape
    return img.reshape(H // 4, 4, W // 4, 4, C).transpose(0, 2, 1, 3, 4).reshape(H // 4, W // 4, 16, C)


def encode_dxt1_rgb(rgb):
    px = _pixels_blocks(rgb.astype(np.float64))
    mn, mx = px.min(2), px.max(2)
    inset = (mx - mn) / 16
    return _blocks_from_endpoints(px, _q565(mx - inset), _q565(mn + inset))


def encode_dxt1_gray(a):
    """gray plane (alpha) with exact-gray endpoints like the shipped planes (r=b=k, g=2k+(k>>4))."""
    px = _pixels_blocks(a[..., None].astype(np.float64))[..., 0]               # BH,BW,16
    mn, mx = px.min(2), px.max(2)
    inset = (mx - mn) / 16
    k0 = np.clip(np.rint((mx - inset) * 31 / 255), 0, 31).astype(np.int32)
    k1 = np.clip(np.rint((mn + inset) * 31 / 255), 0, 31).astype(np.int32)
    q = lambda k: k << 11 | (2 * k + (k >> 4)) << 5 | k
    return _blocks_from_endpoints(np.repeat(px[..., None], 3, -1), q(k0), q(k1))


# ---------------------------------------------------------------- Wii encoders
def pad_tiles(img, cls):
    tw, th, _ = TILE[BASE[cls]]
    H, W = img.shape[:2]
    ph, pw = -H % th, -W % tw
    return np.pad(img, ((0, ph), (0, pw), (0, 0)), mode='edge') if ph or pw else img


def encode_level(cls, rgba, blocks=None):
    """RGBA level -> list of packed plane bytes. `blocks`: optional ready DXT1-LE colour blocks (tile padded)."""
    b = BASE[cls]
    img = pad_tiles(rgba, cls)
    if b == 'CMPR':
        blk = blocks if blocks is not None else encode_dxt1_rgb(img[..., :3])
        planes = [pack_level(cls, dxt_to_gx(blk))]
        if cls == 'CMPR2':
            planes.append(pack_level(cls, dxt_to_gx(encode_dxt1_gray(img[..., 3]))))
        return planes
    if b == 'RGBA8':
        return [pack_level(cls, img[..., [3, 0, 1, 2]])]
    if b == 'RGB565':
        r, g, bl = (img[..., i].astype(np.int32) for i in range(3))
        v = (r >> 3) << 11 | (g >> 2) << 5 | bl >> 3
        return [pack_level(cls, np.stack([v >> 8, v & 255], -1).astype(np.uint8))]
    i32 = img.astype(np.int32)
    lum = ((i32[..., 0] * 77 + i32[..., 1] * 151 + i32[..., 2] * 28 + 128) >> 8).astype(np.uint8)
    if b == 'IA8':
        return [pack_level(cls, np.stack([img[..., 3], lum], -1))]
    return [pack_level(cls, lum)]


def build_wit(hdr, levels, blocks0=None):
    """hdr: dict w,h,bpp,flags,f5,f67,cls. levels: RGBA arrays, level 0 first."""
    planes = [[], []]
    for i, lv in enumerate(levels):
        for p, by in enumerate(encode_level(hdr['cls'], lv, blocks0 if i == 0 else None)):
            planes[p].append(by)
    body = b''.join(b''.join(p) for p in planes)
    return struct.pack('>8I', hdr['w'], hdr['h'], hdr['bpp'], len(levels) - 1, hdr['flags'], hdr['f5'], *hdr['f67']) + body


def repack_wit(wit):
    """byte-exact re-serialise of a parsed wit through the canonical arrays (selftest)."""
    out = struct.pack('>8I', wit['w'], wit['h'], wit['bpp'], wit['mips'], wit['flags'], wit['f5'], *wit['f67'])
    for pl in wit['planes']:
        for (w, h), raw in zip(wit['dims'], pl):
            out += pack_level(wit['cls'], unpack_level(wit['cls'], raw, w, h))
    return out


# ---------------------------------------------------------------- Xbox 360 side
def tiled2d(x, y, pitch, log2):
    """Xenos 2D tiled address in bytes (x,y,pitch in blocks/texels, pitch multiple of 32)."""
    macro = ((x >> 5) + (y >> 5) * (pitch >> 5)) << (log2 + 7)
    micro = ((x & 7) + ((y & 0xE) << 2)) << log2
    off = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4)
    return ((off & ~0x1FF) << 3) + ((y & 16) << 7) + ((off & 0x1C0) << 2) + \
        (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (off & 0x3F)


def parse_x2t(d):
    w, h, bpp, mi, fmt, fl = struct.unpack('>6I', d[-24:])
    if fl & 0x10000 or fmt not in (3, 4, 5):
        raise ValueError('unsupported x2t fmt=%d flags=%#x' % (fmt, fl))
    return dict(w=w, h=h, bpp=bpp, mips=mi >> 16, fmt=fmt, flags=fl, data=d[:-24])


def untile_base(x):
    """-> ('dxt1'|'dxt5', (BH,BW,8|16) standard DXT LE blocks) or ('argb', (H,W,4) RGBA)."""
    w, h, fmt, d = x['w'], x['h'], x['fmt'], x['data']
    if fmt == 3:
        log2, bw, bh = 2, w, h
    else:
        log2, bw, bh = (4 if fmt == 4 else 3), -(-w // 4), -(-h // 4)
    pitch = -(-bw // 32) * 32
    yy, xx = np.mgrid[0:bh, 0:bw]
    off = tiled2d(xx, yy, pitch, log2).astype(np.int64)
    esz = 1 << log2
    out = np.frombuffer(d, np.uint8)[off[..., None] + np.arange(esz)]       # (bh,bw,esz)
    if fmt == 3:   # 32-bit BE words: A R G B
        return 'argb', np.ascontiguousarray(out[..., [1, 2, 3, 0]])
    out = out.reshape(bh, bw, esz // 2, 2)[..., ::-1].reshape(bh, bw, esz)   # undo the 16-bit byte swap
    return ('dxt5' if fmt == 4 else 'dxt1'), np.ascontiguousarray(out)


def _force4(c):
    """DXT5 colour half -> DXT1-LE with c0>c1 so the 4-colour meaning survives GX's 3-colour rule."""
    c = c.copy()
    c0 = c[..., 0].astype(np.int32) | c[..., 1].astype(np.int32) << 8
    c1 = c[..., 2].astype(np.int32) | c[..., 3].astype(np.int32) << 8
    sw = c0 < c1
    n0, n1 = np.where(sw, c1, c0), np.where(sw, c0, c1)
    c[..., 0], c[..., 1], c[..., 2], c[..., 3] = n0 & 255, n0 >> 8, n1 & 255, n1 >> 8
    c[..., 4:] = np.where(sw[..., None], c[..., 4:] ^ 0x55, c[..., 4:])        # idx 0<->1, 2<->3
    c[..., 4:] = np.where((c0 == c1)[..., None], 0, c[..., 4:])                 # equal endpoints: flat colour
    return c


def x2t_rgba(kind, data, w, h):
    if kind == 'argb':
        return data[:h, :w]
    if kind == 'dxt1':
        img = dxt1_decode(data)
    else:
        img = dxt1_decode(_force4(data[..., 8:]))
        img[..., 3] = dxt5_alpha(data[..., :8])
    return img[:h, :w]


def downsample(img):
    h, w = img.shape[:2]
    h2, w2 = max(1, h // 2), max(1, w // 2)
    s = img[:h2 * 2, :w2 * 2].astype(np.uint32).reshape(h2, 2, w2, 2, -1).sum((1, 3))
    return ((s + 2) // 4).astype(np.uint8)


MAX_SIDE = 1024   # GX texture width/height are 10-bit fields (TX_SETIMAGE0): 1024 is the most the Wii's GPU (and wiikit's renderer) can state


def convert(wit_bytes, x2t_bytes, max_side=MAX_SIDE):
    """-> (wit bytes, info). Same GX class as the Wii original, 360 resolution, box-halved until both sides fit max_side."""
    wi, x = parse_wit(wit_bytes), parse_x2t(x2t_bytes)
    w, h, cls = x['w'], x['h'], wi['cls']
    kind, data = untile_base(x)
    rgba = x2t_rgba(kind, data, w, h)
    capped = False
    while max(w, h) > max_side and min(w, h) > 8:
        rgba = downsample(rgba)
        h, w = rgba.shape[:2]
        capped = True
    blocks0, how = None, 're-encoded from decoded pixels' + (' (halved to fit %d px)' % max_side if capped else '')
    if not capped and BASE[cls] == 'CMPR' and kind in ('dxt1', 'dxt5') and w % 8 == 0 and h % 8 == 0:
        blocks0 = data if kind == 'dxt1' else _force4(data[..., 8:])
        how = 'lossless DXT colour blocks' + (' + re-encoded gray alpha plane' if cls == 'CMPR2' else '')
    mips = 0
    if wi['mips'] > 0:   # keep mips only where the Wii original had them; smallest level >= 4 px
        mips = max(0, min(x['mips'], int(np.log2(min(w, h))) - 2))
    levels = [rgba]
    for _ in range(mips):
        levels.append(downsample(levels[-1]))
    hdr = dict(w=w, h=h, bpp=wi['bpp'], flags=wi['flags'], f5=wi['f5'], f67=wi['f67'], cls=cls)
    return build_wit(hdr, levels, blocks0), dict(cls=cls, w=w, h=h, mips=mips, how=how, src=kind)


# ---------------------------------------------------------------- CLI
def rels(root, ext):
    return sorted(os.path.relpath(p, root).replace(os.sep, '/')[:-len(ext)] for p in glob.glob(os.path.join(root, '**', '*' + ext), recursive=True))


def read(p):
    with open(p, 'rb') as f:
        return f.read()


def luma(img):  # composited over mid gray so colour under transparent pixels does not count
    al = img[..., 3] / 255
    return (img[..., 0] * .299 + img[..., 1] * .587 + img[..., 2] * .114) * al + 128 * (1 - al)


def corr(a, b):
    a, b = a.ravel() - a.mean(), b.ravel() - b.mean()
    d = np.sqrt((a * a).sum() * (b * b).sum())
    return float((a * b).sum() / d) if d > 1e-9 else 1.0


def encode_level_arr(cls, full):  # canonical padded RGBA -> canonical array (lossless classes only)
    return unpack_level(cls, encode_level(cls, full)[0], full.shape[1], full.shape[0])


def usable(wi, x):
    """scale rule shared by selftest/convert: uniform integer scale >= 2."""
    if x['w'] % wi['w'] or x['h'] % wi['h'] or x['w'] // wi['w'] != x['h'] // wi['h']:
        return 'aspect/scale mismatch wii %dx%d vs 360 %dx%d' % (wi['w'], wi['h'], x['w'], x['h'])
    if x['w'] <= wi['w']:
        return 'no gain (360 %dx%d, wii %dx%d)' % (x['w'], x['h'], wi['w'], wi['h'])
    return None


def similarity(wi, x, big=None):
    """(luma corr, alpha corr) of the 360 image box-downscaled to Wii size vs the Wii image; low = different art."""
    if big is None:
        k, d = untile_base(x)
        big = x2t_rgba(k, d, x['w'], x['h'])
    w, h, s = wi['w'], wi['h'], x['w'] // wi['w']
    small = big.astype(np.float64).reshape(h, s, w, s, 4).mean((1, 3))
    ref = decode_wit(wi, 0).astype(np.float64)
    c = corr(luma(small), luma(ref)) if np.ptp(luma(ref)) > 1 else 1.0
    ca = corr(small[..., 3], ref[..., 3]) if np.ptp(ref[..., 3]) > 1 else 1.0
    return c, ca


MIN_CORR = 0.6   # below this the 360 art differs from the Wii art (other layout / orientation): not converted


def selftest(a):
    from PIL import Image
    ok = True
    files = rels(a.wii, '.wit')
    # 1. .wit writer: byte-exact re-serialise of every shipped wit (tile padding bytes included)
    bad = n = 0
    parsed = {}
    for r in files:
        d = read(os.path.join(a.wii, r + '.wit'))
        try:
            parsed[r] = wi = parse_wit(d)
        except ValueError as e:
            print('  skip (unsupported class)', r, e); continue
        n += 1
        if repack_wit(wi) != d:
            bad += 1; print('  REPACK MISMATCH', r)
    print('wit repack byte-exact: %d/%d (skipped %d unsupported)' % (n - bad, n, len(files) - n)); ok &= bad == 0
    # 2. pixel-level: encode(decode(x)) must give x for lossless classes; GX<->DXT block transform is an involution
    bad = n = 0
    for r, wi in list(parsed.items())[::3]:
        cls, (w, h) = wi['cls'], wi['dims'][0]
        raw = wi['planes'][0][0]
        arr = unpack_level(cls, raw, w, h)
        if BASE[cls] == 'CMPR':
            same = np.array_equal(dxt_to_gx(gx_to_dxt(arr)), arr)
        else:
            same = pack_level(cls, encode_level_arr(cls, decode_wit(wi, 0, crop=False))) == raw
        n += 1
        if not same:
            bad += 1; print('  PIXEL ROUNDTRIP MISMATCH', r, cls)
    print('wit decode->encode pixel round trip: %d/%d' % (n - bad, n)); ok &= bad == 0
    # 3. x2t untile/decoder vs the Wii image of the same texture
    os.makedirs(a.png, exist_ok=True)
    rs, shown = [], 0
    for r in rels(a.x360, '.x2t'):
        wi = parsed.get(r)
        if wi is None:
            continue
        x = parse_x2t(read(os.path.join(a.x360, r + '.x2t')))
        if usable(wi, x):
            continue
        w, h, s = wi['w'], wi['h'], x['w'] // wi['w']
        kind, data = untile_base(x)
        big = x2t_rgba(kind, data, x['w'], x['h'])
        ref = decode_wit(wi, 0).astype(np.float64)
        c, ca = similarity(wi, x, big)
        rs.append((c, ca, r))
        if shown < 14 and w >= 16 and x['h'] <= 512 and (shown < 10 or c < 0.9):
            H = max(h, x['h'])
            cv = np.full((H, w + x['w'] + 8, 3), 90, np.uint8)
            for img, ox in ((ref, 0), (big.astype(np.float64), w + 8)):
                al = img[..., 3:4] / 255
                cv[:img.shape[0], ox:ox + img.shape[1]] = (img[..., :3] * al + 90 * (1 - al)).astype(np.uint8)
            Image.fromarray(cv).resize((cv.shape[1] * 2, cv.shape[0] * 2), Image.NEAREST).save(os.path.join(a.png, r.replace('/', '_') + '.png'))
            shown += 1
    arr_ = np.array([(c, ca) for c, ca, _ in rs])
    print('x2t vs wii (360 box-downscaled to wii size) luma corr: n=%d min=%.3f median=%.3f ; alpha corr min=%.3f median=%.3f' %
          (len(rs), arr_[:, 0].min(), np.median(arr_[:, 0]), arr_[:, 1].min(), np.median(arr_[:, 1])))
    for c, ca, r in sorted(rs)[:8]:
        print('  lowest %.3f alpha %.3f %s' % (c, ca, r))
    good = arr_[(arr_[:, 0] >= MIN_CORR) & (arr_[:, 1] >= MIN_CORR)]
    print('  %d of %d pairs pass the similarity gate (corr >= %.1f); their median luma corr %.3f' % (len(good), len(arr_), MIN_CORR, np.median(good[:, 0])))
    ok &= float(np.median(good[:, 0])) > 0.9 and len(good) > 0.6 * len(arr_)
    # 4. converted wit decodes back to (nearly) the 360 source
    errs = []
    seen = {}
    for c, ca, r in rs:   # up to 4 per Wii class
        k = parse_wit(read(os.path.join(a.wii, r + '.wit')))['cls']
        seen[k] = seen.get(k, 0) + 1
        if seen[k] > 4 or c < MIN_CORR:
            continue
        out, info = convert(read(os.path.join(a.wii, r + '.wit')), read(os.path.join(a.x360, r + '.x2t')))
        x = parse_x2t(read(os.path.join(a.x360, r + '.x2t')))
        k, dd = untile_base(x)
        src = x2t_rgba(k, dd, x['w'], x['h']).astype(np.int32)
        wo = parse_wit(out)
        got = decode_wit(wo, 0).astype(np.int32)
        e = float(np.abs(got - src)[..., :3].mean() if info['cls'] != 'CMPR2' else np.abs(got - src)[..., :4].mean())
        errs.append((e, info['cls'] + ' mips=%d' % wo['mips'], r))
    errs.sort(reverse=True)
    print('converted wit decoded vs 360 source, mean abs RGB error (0-255): worst', [(round(e, 1), c, r) for e, c, r in errs[:4]],
          'median %.2f' % np.median([e for e, _, _ in errs]))
    print('SELFTEST', 'PASS' if ok else 'FAIL')
    return 0 if ok else 1


# UI sub-trees of misctex that get converted; fx / sky / cubemaps / editors are left alone.
UI_DIRS = ('buttons', 'frontend', 'generic', 'gui', 'guieditor', 'hud', 'icons')
# textures the recomp's [bars] patch re-lays (thin planes); do not shadow them.
BARS = {'gui/interface/draw_bar_thin', 'gui/interface/frnt_cntr_bdr_cnt', 'gui/interface/frnt_cntr_bdr_side',
        'hud/bullet_icon', 'hud/health_overcharge_bar', 'hud/poi_currenthealth', 'hud/poi_depletedhealth',
        'hud/poi_healthbar', 'hud/poi_healthborder', 'hud/poi_healthbox', 'hud/speed_bar'}


def convert_all(a):
    tot = n = 0
    skipped, notui = [], 0
    for r in rels(a.x360, '.x2t'):
        if r.split('/')[0] not in UI_DIRS or '/' not in r:
            notui += 1; continue
        wp = os.path.join(a.wii, r + '.wit')
        if r in BARS:
            skipped.append((r, '[bars] patched by the recomp')); continue
        if not os.path.exists(wp):
            skipped.append((r, 'no wii wit')); continue
        try:
            wi, x = parse_wit(read(wp)), parse_x2t(read(os.path.join(a.x360, r + '.x2t')))
        except ValueError as e:
            skipped.append((r, str(e))); continue
        why = usable(wi, x)
        if why:
            skipped.append((r, why)); continue
        c, ca = similarity(wi, x)
        if c < MIN_CORR or ca < MIN_CORR:
            skipped.append((r, 'different art than Wii (luma corr %.2f, alpha corr %.2f)' % (c, ca))); continue
        out, info = convert(read(wp), read(os.path.join(a.x360, r + '.x2t')), a.max_side)
        if info['w'] <= wi['w']:
            skipped.append((r, 'no gain once capped to %d px' % a.max_side)); continue
        dst = os.path.join(a.out, r + '.wit')
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, 'wb') as f:
            f.write(out)
        n += 1; tot += len(out)
        print('%-58s %-6s %4dx%-4d -> %4dx%-4d %8d B  %s' % (r, info['cls'], wi['w'], wi['h'], info['w'], info['h'], len(out), info['how']))
    print('converted %d files, %d bytes' % (n, tot))
    for r, why in skipped:
        print('SKIP', r, '-', why)
    print('not UI (left alone):', notui)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('cmd', choices=['selftest', 'convert'])
    p.add_argument('--wii', required=True, help='.../tex_wi_v2/misctex (read only)')
    p.add_argument('--x360', required=True, help='.../tex_xb_v7/misctex (read only)')
    p.add_argument('--out', help='output .../Addon/assets/bf/tex_wi_v2/misctex')
    p.add_argument('--png', help='selftest preview dir')
    p.add_argument('--max-side', type=int, default=MAX_SIDE, help='largest width/height written (default 1024, the GX limit)')
    a = p.parse_args()
    if a.cmd == 'selftest':
        if not a.png:
            p.error('--png needed')
        sys.exit(selftest(a))
    if not a.out:
        p.error('--out needed')
    convert_all(a)


if __name__ == '__main__':
    main()
