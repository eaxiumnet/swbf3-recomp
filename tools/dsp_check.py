"""Check a capture against the game's own source sound, without ears.

    py -3.13 tools/dsp_check.py SOUND.dsp CAPTURE.wav --from S --to S

Decodes SOUND.dsp (the standard DSPADPCM header: 0x60 bytes, mono, then
8-byte frames of a predictor/scale byte and 14 nibbles) on the host, finds
where the capture's (L+R)/2 window best lines up with it (10 ms envelopes
first, then samples), and prints the correlation and the gain. A correlation
near 1 at the source's own rate says the mixer decoded, resampled and mixed
that voice right; a garbled decode, a wrong rate or a broken PB layout fall
well below. Both must be 32 kHz (the AX output rate and the music's).
"""
import argparse
import math
import struct
import sys

sys.path.insert(0, __import__("os").path.dirname(__file__))
from wav_ab import read_wav  # noqa: E402


def decode_dsp(path, max_samples):
    d = open(path, "rb").read()
    n, _, rate = struct.unpack_from(">III", d, 0)
    coefs = struct.unpack_from(">16h", d, 0x1C)
    out, h1, h2, pos = [], 0, 0, 0x60
    n = min(n, max_samples)
    while len(out) < n and pos + 8 <= len(d):
        ps = d[pos]
        scale, c1, c2 = 1 << (ps & 0xF), coefs[2 * (ps >> 4)], coefs[2 * (ps >> 4) + 1]
        for b in d[pos + 1:pos + 8]:
            for nib in (b >> 4, b & 0xF):
                v = nib - 16 if nib >= 8 else nib
                s = max(-32768, min(32767, (v * scale * 2048 + 1024 + c1 * h1 + c2 * h2) >> 11))
                h2, h1 = h1, s
                out.append(s)
        pos += 8
    return rate, out[:n]


def env(x, hop=320):
    return [math.sqrt(sum(v * v for v in x[i:i + hop]) / hop) for i in range(0, len(x) - hop, hop)]


def corr(a, b):
    ma, mb = sum(a) / len(a), sum(b) / len(b)
    sab = sum((x - ma) * (y - mb) for x, y in zip(a, b))
    sa = math.sqrt(sum((x - ma) ** 2 for x in a))
    sb = math.sqrt(sum((y - mb) ** 2 for y in b))
    return sab / (sa * sb) if sa and sb else 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dsp")
    ap.add_argument("wav")
    ap.add_argument("--from", dest="t0", type=float, required=True)
    ap.add_argument("--to", dest="t1", type=float, required=True)
    ap.add_argument("--search", type=float, default=60, help="seconds of the source to search")
    a = ap.parse_args()
    rate, ch, s = read_wav(a.wav)
    src_rate, src = decode_dsp(a.dsp, int(a.search * 32000) + int((a.t1 - a.t0) * 32000))
    if rate != 32000 or src_rate != 32000:
        sys.exit(f"rates {rate}/{src_rate}: both must be 32000")
    cap = [(s[i * ch] + s[i * ch + ch - 1]) / 2 for i in range(int(a.t0 * rate), int(a.t1 * rate))]
    ec, es = env(cap), env(src)
    best = max(range(len(es) - len(ec)), key=lambda o: corr(ec, es[o:o + len(ec)]))
    win = cap[:8000]
    lo = max(0, best * 320 - 640)
    fine = max(range(lo, best * 320 + 640), key=lambda o: corr(win, src[o:o + len(win)]))
    seg = src[fine:fine + len(cap)]
    c = corr(cap, seg)
    gain = math.sqrt(sum(v * v for v in cap) / max(1, sum(v * v for v in seg)))
    print(f"{a.dsp}: capture {a.t0}-{a.t1} s matches the source at {fine / 32000:.3f} s: "
          f"envelope corr {corr(ec, es[best:best + len(ec)]):.3f}, sample corr {c:.3f}, gain {20 * math.log10(gain or 1e-9):+.1f} dB")


if __name__ == "__main__":
    main()
