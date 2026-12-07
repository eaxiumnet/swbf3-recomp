"""Prove that a sound played in wiiboot, sample for sample.

    WIIKIT_AXTRACE=0:5000000 <run wiiboot>      (writes axtrace.txt in the run folder)
    dsp decode SOUND.dsp sound.wav
    py -3 -I ax_match.py <run>/axtrace.txt sound.wav [other.wav ...] [--min-amp 1024]

Every line of axtrace.txt is one running AX voice in one 3 ms audio frame and carries the
voice's last four output samples ("last a b c d"). At the file's own rate (32 kHz voices
are not resampled) those are decoded samples of the file, so a voice that plays SOUND
shows 4-sample runs that occur in SOUND's own decode. Silent runs are ignored. Prints the
hit count and the audio times (s) of the hits for each WAV. Quiet 4-sample runs (small values)
occur in many sounds, so short UI sounds can show chance hits; --min-amp N counts only runs with
a sample of magnitude >= N (1024 separated played from unplayed menu sounds cleanly).
"""
import struct
import sys


def pcm(path):
    b = open(path, "rb").read()
    i = b.index(b"data")
    n = struct.unpack_from("<I", b, i + 4)[0] // 2
    return struct.unpack_from("<%dh" % n, b, i + 8)


def main():
    args = sys.argv[1:]
    amp = 0
    if "--min-amp" in args:
        k = args.index("--min-amp")
        amp = int(args[k + 1])
        del args[k:k + 2]
    trace = args[0]
    for wav in args[1:]:
        s = pcm(wav)
        runs = {t for t in (tuple(s[i:i + 4]) for i in range(len(s) - 3)) if max(map(abs, t)) >= amp}
        hits, total = [], 0
        for ln in open(trace):
            p = ln.split()
            k = p.index("last")
            t = tuple(int(v) for v in p[k + 1:k + 5])
            if not any(t):
                continue
            total += 1
            if t in runs:
                hits.append(int(p[0]) * 96 / 32000)
        times = sorted({round(h, 1) for h in hits})
        print(f"{wav}: {len(hits)} of {total} non-silent voice frames match; at {times[:40]}")


main()
