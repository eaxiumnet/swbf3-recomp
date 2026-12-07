"""Top functions from a WIIKIT_PROFILE=1 run (wiikit's sampler: ~1000 stops/s of the guest thread).

    py -3 tools/autotest/profile.py <run folder or log.txt> <wiiboot.exe> [--top 30] [--symbols symbols.tsv]

The sampler prints "profile-raw: <address> <count> [dll]" every 10 s (address = PE image base 0x140000000 + RVA; a
DLL name means the sample was inside that DLL, charged to its caller in the exe). Addresses are named with nm:
recompiled functions are f_<guest address> (named from symbols.tsv), the rest are runtime C++.
"""
import argparse, bisect, collections, re, subprocess, sys
from pathlib import Path

ap = argparse.ArgumentParser()
ap.add_argument('log'); ap.add_argument('exe'); ap.add_argument('--top', type=int, default=30)
ap.add_argument('--symbols', default=str(Path(__file__).resolve().parents[2] / 'build' / 'recomp' / 'symbols.tsv'))
ap.add_argument('--guest', action='store_true', help='list only recompiled guest functions')
ap.add_argument('--after', type=float, default=0, help='ignore log lines before this time (s)')
a = ap.parse_args()
log = Path(a.log)
log = log / 'log.txt' if log.is_dir() else log

nm = subprocess.run(['nm', '-C', '--numeric-sort', a.exe], capture_output=True, text=True).stdout
addrs, names = [], []
for ln in nm.splitlines():
    m = re.match(r'([0-9a-f]{16}) [TtWw] (.*)', ln)
    if m: addrs.append(int(m.group(1), 16)); names.append(m.group(2))
guest = {}
for ln in Path(a.symbols).read_text().splitlines()[1:]:
    f = ln.split('\t')
    if len(f) > 5: guest[int(f[0], 16)] = f[5]

def name(addr):
    i = bisect.bisect_right(addrs, addr) - 1
    if i < 0: return '?'
    n = names[i]
    m = re.match(r'f_([0-9A-F]{8})\(', n)
    if m:
        g = int(m.group(1), 16)
        return f'{g:08X} {guest.get(g, "?")}'
    return 'host: ' + (re.sub(r'\((?:[^()]|\([^()]*\))*\)(?: const)?$', '', n) or n)

count, total = collections.Counter(), 0
for ln in log.read_text(errors='replace').splitlines():
    t, _, rest = ln.partition(' ')
    try:
        if float(t) < a.after: continue
    except ValueError: continue
    m = re.match(r'profile-raw: ([0-9a-f]+) (\d+)(?: (\S+))?', rest)
    if m:
        n = int(m.group(2)); total += n
        count[name(int(m.group(1), 16)) + (f'  (inside {m.group(3)})' if m.group(3) else '')] += n
print(f'{total} samples in {log}')
for k, n in [kv for kv in count.most_common() if not a.guest or not kv[0].startswith('host:')][:a.top]:
    print(f'{n:7d} {100 * n / total:5.1f}%  {k}')
