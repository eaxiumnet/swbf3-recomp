"""Sounds from Star Wars Battlefront: Elite Squadron (PSP, 2009), from the user's own copy.

    PSP_ES_DIR    the extracted disc's PSP_GAME/USRDIR folder (or the folder holding PSP_GAME/)
    FFMPEG        an ffmpeg >= 4 (decodes ATRAC3+); default: ffmpeg on PATH, checked with -version

    py -3 -I psp_es.py sfx OUTDIR [NAME_PART ...]   GMSND.ASR VAG effects -> 16-bit WAV
    py -3 -I psp_es.py stream OUTDIR NAME ...       SOUNDS/STREAMS/NAME.AT3 -> 16-bit WAV

Container facts (Asura chunks, RSCF type 3 = Sony VAGp mono PS-ADPCM, AT3 = RIFF ATRAC3+) are
from our own Elite Squadron analysis (SWBF3_analysis/psp_es, FORMATS.md, asura.py/at3.py);
this is a trimmed copy of that code. No game data here.
"""
import os
import re
import struct
import subprocess
import sys

_VAG_K = ((0, 0), (60, 0), (115, -52), (98, -55), (122, -60))


def usrdir():
    d = os.environ.get("PSP_ES_DIR", "")
    for c in (d, os.path.join(d, "PSP_GAME", "USRDIR")):
        if c and os.path.isdir(os.path.join(c, "SOUNDS")):
            return c
    sys.exit("set PSP_ES_DIR to your extracted Elite Squadron PSP_GAME/USRDIR folder (the one holding SOUNDS/)")


def ffmpeg():
    exe = os.environ.get("FFMPEG") or "ffmpeg"
    try:
        r = subprocess.run([exe, "-hide_banner", "-version"], capture_output=True, text=True)
        out = r.stdout + r.stderr
    except OSError:
        sys.exit(f"ffmpeg not found ({exe}); set FFMPEG to an ffmpeg >= 4")
    m = re.search(r"version (?:n)?(\d+)\.", out)
    if not m or int(m.group(1)) < 4:
        sys.exit(f"{exe} is too old for ATRAC3+ ({out.splitlines()[0] if out else '?'}); set FFMPEG to ffmpeg >= 4")
    return exe


def write_wav(path, rate, pcm):
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt "
                + struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16) + b"data" + struct.pack("<I", len(pcm)) + pcm)


def vag_decode(vag):
    """Sony VAGp (big-endian header, PS-ADPCM mono) -> (rate, 16-bit PCM bytes)."""
    if vag[:4] != b"VAGp":
        raise ValueError("not VAGp")
    rate = struct.unpack_from(">I", vag, 16)[0]
    s1 = s2 = 0
    pcm = bytearray()
    for p in range(48, len(vag) - 15, 16):
        sh, flag = vag[p] & 15, vag[p + 1]
        if flag == 7:
            break
        k1, k2 = _VAG_K[min(vag[p] >> 4, 4)]
        for j in range(28):
            nib = vag[p + 2 + j // 2] >> (4 * (j & 1)) & 15
            if nib > 7:
                nib -= 16
            v = max(-32768, min(32767, ((nib << 12) >> sh) + (s1 * k1 + s2 * k2 + 32) // 64))
            s2, s1 = s1, v
            pcm += struct.pack("<h", v)
    return rate, bytes(pcm)


def sfx(buf):
    """Yield (name, vag bytes) of every RSCF type-3 (sound) resource of an Asura file."""
    i = 0
    while True:
        i = buf.find(b"RSCF", i)
        if i < 0 or i + 28 > len(buf):
            return
        size, ver = struct.unpack_from("<II", buf, i + 4)
        if 16 < size < 0x2000000 and i + size <= len(buf):
            if struct.unpack_from("<I", buf, i + (20 if ver == 3 else 16))[0] == 3:
                dl = struct.unpack_from("<I", buf, i + 24)[0]
                e = buf.index(b"\0", i + 28)
                name = buf[i + 28:e].decode("latin-1")
                p = i + 28 + ((e - i - 28 + 1 + 3) & ~3)
                yield name, buf[p:p + dl]
        i += 4


def safe(name):
    """`sounds\\menu\\ui_cancel.wav` -> `sounds_menu_ui_cancel`."""
    n = re.sub(r"\.wav$", "", name.strip("\\").replace("\\", "_").replace("/", "_"), flags=re.I)
    return re.sub(r"[^A-Za-z0-9_.-]", "_", n).lower()


def extract_sfx(out, parts=()):
    os.makedirs(out, exist_ok=True)
    buf = open(os.path.join(usrdir(), "SOUNDS", "GMSND.ASR"), "rb").read()
    done = {}
    for name, vag in sfx(buf):
        n = safe(name)
        if parts and not any(p.lower() in n for p in parts):
            continue
        rate, pcm = vag_decode(vag)
        path = os.path.join(out, n + ".wav")
        write_wav(path, rate, pcm)
        done[n] = path
    return done


def decode_stream(out, name):
    os.makedirs(out, exist_ok=True)
    src = os.path.join(usrdir(), "SOUNDS", "STREAMS", name.upper() + ".AT3")
    if not os.path.isfile(src):
        sys.exit(f"{src} missing")
    dst = os.path.join(out, name.upper() + ".wav")
    subprocess.check_call([ffmpeg(), "-hide_banner", "-loglevel", "error", "-y", "-i", src, "-c:a", "pcm_s16le", dst])
    return dst


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] not in ("sfx", "stream"):
        sys.exit(__doc__)
    if sys.argv[1] == "sfx":
        for n, p in sorted(extract_sfx(sys.argv[2], sys.argv[3:]).items()):
            print(p)
    else:
        for s in sys.argv[3:]:
            print(decode_stream(sys.argv[2], s))
