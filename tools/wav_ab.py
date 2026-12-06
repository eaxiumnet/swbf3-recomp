"""Levels of a 16-bit stereo WAV (WIIKIT_AUDIODUMP), per window, without ears.

    py -3.13 tools/wav_ab.py A.wav [B.wav] [--win 5] [--from S] [--to S]

Per window: RMS and peak (dBFS), silent share (|x| < 16), clipped samples
(|x| >= 32767), and clicks: sample-to-sample jumps above 12000 that the
neighbouring slope does not explain (a decode or splice fault sounds like
that). With two files: the same table for both, then the RMS difference.
No numpy: the standard library only.
"""
import argparse
import array
import math
import struct
import sys


def read_wav(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        sys.exit(f"{path}: not a WAV")
    pos, rate, ch, body = 12, 0, 0, None
    while pos + 8 <= len(data):
        tag, size = data[pos:pos + 4], struct.unpack_from("<I", data, pos + 4)[0]
        if tag == b"fmt ":
            fmt, ch, rate = struct.unpack_from("<HHI", data, pos + 8)
            bits = struct.unpack_from("<H", data, pos + 22)[0]
            if fmt != 1 or bits != 16:
                sys.exit(f"{path}: only 16-bit PCM")
        elif tag == b"data":
            body = data[pos + 8:pos + 8 + size]   # a header not yet finalised says 0: take what is there
            if size == 0 or pos + 8 + size > len(data):
                body = data[pos + 8:]
            break
        pos += 8 + size
    s = array.array("h")
    s.frombytes(body[:len(body) // 2 * 2])
    return rate, ch, s


def stats(s, ch, lo, hi):
    n = hi - lo
    if n <= 0:
        return None
    sq = peak = silent = clip = clicks = 0
    prev = [0] * ch
    prev_d = [0] * ch
    for i in range(lo, hi):
        for c in range(ch):
            x = s[i * ch + c]
            sq += x * x
            a = abs(x)
            peak = max(peak, a)
            silent += a < 16
            clip += a >= 32767
            d = x - prev[c]
            if abs(d) > 12000 and abs(d - prev_d[c]) > 12000:
                clicks += 1
            prev_d[c], prev[c] = d, x
    rms = math.sqrt(sq / (n * ch))
    db = lambda v: 20 * math.log10(v / 32768) if v > 0 else -120.0
    return db(rms), db(peak), silent / (n * ch), clip, clicks


def table(path, win, t0, t1):
    rate, ch, s = read_wav(path)
    frames = len(s) // ch
    end = frames if t1 is None else min(frames, int(t1 * rate))
    print(f"{path}: {rate} Hz, {ch} ch, {frames / rate:.1f} s")
    print("   from     to   rms dB  peak dB  silent  clipped  clicks")
    rows = []
    t = int(t0 * rate)
    while t < end:
        e = min(end, t + int(win * rate))
        r = stats(s, ch, t, e)
        rows.append(r)
        print(f"{t / rate:7.1f} {e / rate:6.1f}  {r[0]:7.1f}  {r[1]:7.1f}  {r[2]:6.1%}  {r[3]:7d}  {r[4]:6d}")
        t = e
    whole = stats(s, ch, int(t0 * rate), end)
    print(f"  whole         {whole[0]:7.1f}  {whole[1]:7.1f}  {whole[2]:6.1%}  {whole[3]:7d}  {whole[4]:6d}")
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("wav", nargs="+")
    ap.add_argument("--win", type=float, default=5)
    ap.add_argument("--from", dest="t0", type=float, default=0)
    ap.add_argument("--to", dest="t1", type=float)
    a = ap.parse_args()
    res = [table(p, a.win, a.t0, a.t1) for p in a.wav]
    if len(res) == 2:
        print("window  rms diff dB (B - A)")
        for i, (x, y) in enumerate(zip(*res)):
            print(f"{i:6d}  {y[0] - x[0]:+6.1f}")


if __name__ == "__main__":
    main()
