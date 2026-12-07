"""Check the Rust decoder (`dsp decode`) sample for sample against tools/dsp_check.py's decoder,
an independent implementation, on real files. Read-only on the game tree; WAVs go to a temp dir.

    py -3 -I scripts/crosscheck_dsp.py <dsp binary> <sound_wi_v6 dir> [count]
"""
import os, random, struct, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", ".."))  # tools/
from dsp_check import decode_dsp  # noqa: E402


def wav_samples(path):
    b = open(path, "rb").read()
    i = b.index(b"data")
    n = struct.unpack_from("<I", b, i + 4)[0] // 2
    return list(struct.unpack_from("<%dh" % n, b, i + 8))


def main():
    exe, root = sys.argv[1], sys.argv[2]
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    files = [os.path.join(d, f) for d, _, fs in os.walk(root) for f in fs if f.endswith(".dsp")]
    random.Random(1).shuffle(files)
    files = sorted(files[:count], key=os.path.getsize)
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        for f in files:
            out = os.path.join(tmp, "x.wav")
            subprocess.check_call([exe, "decode", f, out])
            mine = wav_samples(out)
            _, ref = decode_dsp(f, 1 << 31)
            # dsp_check.py stops at the last whole 8-byte frame, so on files stored without
            # padding it leaves out the final partial frame (< 14 samples): compare its samples.
            short = len(mine) - len(ref)
            same = mine[:len(ref)] == ref and 0 <= short < 14
            bad += not same
            note = f" (+{short} tail samples the reference does not decode)" if short else ""
            print(("same " if same else "DIFF ") + f"{len(ref):9d} samples  {os.path.relpath(f, root)}{note}")
    print(f"{len(files) - bad} of {len(files)} files decode identically")
    sys.exit(1 if bad else 0)


main()
