"""Replace one SWBF3 voice line with any WAV (another game's line, a recording, TTS) and its subtitle.

    py -3 -I voice_line.py --data <DATA> --out <mod>/disc --line mpl_122_clntr --wav IN.wav
        [--text "Take cover!"] [--gain auto|<dB>] [--no-trim] [--report]

1. Target: sound_wi_v6/english/<line>.dsp (22,050 Hz mono DSP-ADPCM; `--line` may also be a path
   under sound_wi_v6/, e.g. shared/sounds/...). It is decoded with `dsp decode` for its level.
2. Input: 16-bit PCM WAV, any rate, mono or stereo (stereo is averaged). Leading and trailing
   silence (below -50 dBFS) is trimmed unless --no-trim.
3. Loudness: `--gain auto` (default) scales the input so the RMS of its active part (20 ms blocks
   above -40 dB of its peak) equals the target's, then lowers the gain if that would clip
   (peak at most -1 dBFS). `--level-from` matches other lines' level instead (for a placeholder
   target). `--gain N` applies N dB instead.
4. `dsp encode --like <target>`: resampled to the target's rate, same loop flag and padding.
5. Subtitle: every strings_*.bs entry (strings_wi_v12/english) whose sound is <line> gets --text,
   written as a whole .bs into --out. Two mods that write the same .bs replace each other
   (the later folder wins), so keep one string mod per table or merge the edits.

Writes into --out only; DATA is read-only. Needs the dsp converter (convtools.tool).
"""
import argparse
import array
import math
import os
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", ".."))
import convtools as ct  # noqa: E402
from bs_strings import Bs  # noqa: E402  (tools/bs_strings.py)

SND = "assets/bf/sound_wi_v6"
STR = "assets/bf/strings_wi_v12/english"


def read_wav(path):
    b = open(path, "rb").read()
    if b[:4] != b"RIFF" or b[8:12] != b"WAVE":
        sys.exit(f"{path}: not a WAV")
    p, fmt, data = 12, None, None
    while p + 8 <= len(b):
        cid, n = b[p:p + 4], struct.unpack_from("<I", b, p + 4)[0]
        if cid == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", b, p + 8)
        elif cid == b"data":
            data = b[p + 8:p + 8 + n]
        p += 8 + n + (n & 1)
    if not fmt or data is None or fmt[0] not in (1, 0xFFFE) or fmt[5] != 16:
        sys.exit(f"{path}: want 16-bit PCM (convert it first, e.g. ffmpeg -i IN -c:a pcm_s16le OUT.wav)")
    ch, rate = fmt[1], fmt[2]
    s = array.array("h", data[:len(data) // 2 * 2])
    if sys.byteorder == "big":
        s.byteswap()
    if ch > 1:
        s = array.array("h", (sum(s[i:i + ch]) // ch for i in range(0, len(s) - ch + 1, ch)))
    return rate, s


def write_wav(path, rate, s):
    pcm = array.array("h", s)
    if sys.byteorder == "big":
        pcm.byteswap()
    raw = pcm.tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(raw)) + b"WAVEfmt "
                + struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16) + b"data" + struct.pack("<I", len(raw)) + raw)


def db(x):
    return 20 * math.log10(max(x, 1e-9) / 32768)


def active_rms(s, rate):
    """RMS over the 20 ms blocks within 40 dB of the loudest block (speech, not the pauses)."""
    n = max(1, rate // 50)
    blocks = [math.sqrt(sum(v * v for v in s[i:i + n]) / len(s[i:i + n])) for i in range(0, len(s), n) if s[i:i + n]]
    if not blocks:
        return 0.0
    floor = max(blocks) * 10 ** (-40 / 20)
    act = [r for r in blocks if r >= floor]
    return math.sqrt(sum(r * r for r in act) / len(act))


def trim(s, rate):
    thr = 32768 * 10 ** (-50 / 20)
    idx = [i for i, v in enumerate(s) if abs(v) >= thr]
    if not idx:
        return s
    pad = rate // 100   # keep 10 ms around the speech
    return s[max(0, idx[0] - pad):idx[-1] + pad + 1]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--data", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--line", required=True, help="SWBF3 line name (english/<line>.dsp) or a path under sound_wi_v6/")
    ap.add_argument("--wav", required=True)
    ap.add_argument("--text", help="new subtitle for every string entry that plays this line")
    ap.add_argument("--gain", default="auto")
    ap.add_argument("--level-from", help="line(s) whose loudness to match instead of the target's (comma list;"
                    " for placeholder targets: real lines of the same speaker)")
    ap.add_argument("--no-trim", action="store_true")
    a = ap.parse_args()

    rel = a.line if "/" in a.line else f"english/{a.line}.dsp"
    name = os.path.splitext(os.path.basename(rel))[0]
    ref = os.path.join(a.data, "files", *SND.split("/"), *rel.split("/"))
    if not os.path.isfile(ref):
        sys.exit(f"{ref} missing")
    dsp = ct.tool("dsp")
    tmp = tempfile.mkdtemp(prefix="voice_line_")
    ref_wav = os.path.join(tmp, "ref.wav")
    ct.run(dsp, "decode", ref, ref_wav)
    rrate, r = read_wav(ref_wav)
    level = active_rms(r, rrate)
    if a.level_from:
        lv = []
        for other in a.level_from.split(","):
            orel = other if "/" in other else f"english/{other}.dsp"
            ow = os.path.join(tmp, "lvl.wav")
            ct.run(dsp, "decode", os.path.join(a.data, "files", *SND.split("/"), *orel.split("/")), ow)
            orate, o = read_wav(ow)
            lv.append(active_rms(o, orate))
        level = math.sqrt(sum(x * x for x in lv) / len(lv))
        print(f"level from {a.level_from}: active RMS {db(level):.1f} dBFS")
    rate, s = read_wav(a.wav)
    if not a.no_trim:
        s = trim(s, rate)
    peak = max(1, max(abs(v) for v in s))
    if a.gain == "auto":
        g = level / max(active_rms(s, rate), 1e-9)
        lim = 32768 * 10 ** (-1 / 20) / peak
        if g > lim:
            print(f"gain limited by the peak: {20 * math.log10(g):+.1f} dB -> {20 * math.log10(lim):+.1f} dB")
            g = lim
    else:
        g = 10 ** (float(a.gain) / 20)
    s2 = [max(-32768, min(32767, round(v * g))) for v in s]
    print(f"target {rel}: {len(r) / rrate:.2f} s at {rrate} Hz, active RMS {db(active_rms(r, rrate)):.1f} dBFS")
    print(f"input  {a.wav}: {len(s) / rate:.2f} s at {rate} Hz, gain {20 * math.log10(g):+.1f} dB "
          f"-> active RMS {db(active_rms(s2, rate)):.1f} dBFS, peak {db(max(abs(v) for v in s2)):.1f} dBFS")
    mid = os.path.join(tmp, "in.wav")
    write_wav(mid, rate, s2)
    dst = os.path.join(a.out, *SND.split("/"), *rel.split("/"))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    ct.run(dsp, "encode", mid, dst, "--like", ref)

    if a.text is not None:
        sdir = os.path.join(a.data, "files", *STR.split("/"))
        hits = 0
        for fn in sorted(os.listdir(sdir)):
            if not fn.startswith("strings_") or not fn.endswith(".bs"):
                continue
            b = Bs(open(os.path.join(sdir, fn), "rb").read())
            idx = [i for i, e in enumerate(b.ents) if b.cstr(e[2]).decode("latin-1").lower() == name.lower()]
            for i in idx:
                print(f"subtitle {fn} #{i}: {b.text(i)!r} -> {a.text!r}")
                b.set_text(i, a.text)
            if idx:
                hits += len(idx)
                out = os.path.join(a.out, *STR.split("/"), fn)
                os.makedirs(os.path.dirname(out), exist_ok=True)
                open(out, "wb").write(b.build())
        if not hits:
            print(f"no string entry plays {name}; subtitle unchanged")


if __name__ == "__main__":
    main()
