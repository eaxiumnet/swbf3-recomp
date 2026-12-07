"""N matches of one build with the GP thread on (or any env), some under a synthetic CPU load; counts clean runs.

    py -3 tools/autotest/stress.py --build pm --runs 20 --load 6-10 [--env WIIKIT_GXTHREAD=1]
Clean = the match was reached, the game still made frames to the end, and the log has none of the watchdog /
desync / fatal lines. Load = 12 busy-loop processes (ours, killed by PID afterwards) during the run.
"""
import argparse, re, subprocess, sys, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import bf3auto as b

BAD = re.compile(r'GPU crash|stream is lost|guest (read|write) at|rt_die|PPCHalt|gpu-hang check: waited [1-9]\d*\.')
ap = argparse.ArgumentParser()
ap.add_argument('--build', default='pm'); ap.add_argument('--runs', type=int, default=20)
ap.add_argument('--load', default='', help='run numbers under load, e.g. 6-10'); ap.add_argument('--prefix', default='st_')
ap.add_argument('--env', action='append', default=['WIIKIT_GXTHREAD=1'])
a = ap.parse_args()
lo, _, hi = a.load.partition('-')
loaded = set(range(int(lo), int(hi or lo) + 1)) if lo else set()
clean = 0
for i in range(1, a.runs + 1):
    burners = []
    if i in loaded:
        burners = [subprocess.Popen([sys.executable, '-c', 'while True: pass']) for _ in range(12)]
    try:
        env = b.WiiEnv(b.REPO / 'build' / a.build / 'wiiboot.exe', f'{a.prefix}{i}', env=dict(e.split('=', 1) for e in a.env))
        ok = env.play(tries=1)
        r = env.close()
    finally:
        for p in burners: p.kill()
    log = (b.OUT / f'{a.prefix}{i}' / 'log.txt').read_text(errors='replace')
    bad = BAD.findall(log)
    w = r['match_window'] or {}
    good = ok and not bad and not r['crashed'] and not r['hung'] and (w.get('n') or 0) >= 30
    clean += good
    print(f"run {i}{' LOAD' if i in loaded else ''}: {'CLEAN' if good else 'BAD'} match={r['flags'].get('match')} fps={w.get('fps')} n={w.get('n')} bad={len(bad)} exit={r['exit_code']}", flush=True)
print(f'{clean}/{a.runs} clean')
