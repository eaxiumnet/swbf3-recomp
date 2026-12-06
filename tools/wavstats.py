"""Levels of a 16-bit PCM wav (WIIKIT_AUDIODUMP): per-second RMS/peak in dBFS, clipping, silence."""
import math, sys, wave, array

with wave.open(sys.argv[1]) as w:
    rate, ch = w.getframerate(), w.getnchannels()
    a = array.array('h', w.readframes(w.getnframes()))
n = len(a) // ch
db = lambda v: 20 * math.log10(v / 32768) if v > 0 else -120.0
print(f"{sys.argv[1]}: {rate} Hz, {ch} ch, {n / rate:.1f} s")
loud = 0
for s in range(0, n // rate):
    seg = a[s * rate * ch:(s + 1) * rate * ch]
    peak = max(map(abs, seg))
    rms = math.sqrt(sum(x * x for x in seg) / len(seg))
    loud += rms > 33  # above -60 dBFS
    if s % 10 == 0 or peak >= 32767:
        print(f"  {s:4d} s: rms {db(rms):6.1f} dBFS, peak {db(peak):6.1f} dBFS{'  CLIP' if peak >= 32767 else ''}")
clip = sum(1 for x in a if abs(x) >= 32767)
print(f"  seconds with sound: {loud}/{n // rate}; clipped samples: {clip}; overall peak {db(max(map(abs, a)) if a else 0):.1f} dBFS")
