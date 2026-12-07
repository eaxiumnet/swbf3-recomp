"""Run each build N times through the same Tatooine match and print a table (docs/perf.md).

    py -3 tools/autotest/matrix.py --builds o1,o2,o3 --runs 3 [--secs 185]    # build/<name>/wiiboot.exe
Results: <autotest out>/<build>_<k>/result.json; the table goes to stdout and <out>/matrix.json.
"""
import argparse, json, statistics, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import bf3auto as b

ap = argparse.ArgumentParser()
ap.add_argument('--builds', required=True); ap.add_argument('--runs', type=int, default=3)
ap.add_argument('--secs', type=float, default=185); ap.add_argument('--prefix', default=''); ap.add_argument('--env', action='append', default=[]); ap.add_argument('--args', default='', help='extra wiiboot args, e.g. "--renderer gl"')
a = ap.parse_args()
allres = {}
for name in a.builds.split(','):
    rs = []
    for k in range(1, a.runs + 1):
        env = b.WiiEnv(b.REPO / 'build' / name / 'wiiboot.exe', f'{a.prefix}{name}_{k}', args=a.args.split(), env=dict(e.split('=', 1) for e in a.env))
        env.play()
        r = env.close()
        rs.append(r)
        w = r['match_window'] or {}
        print(name, k, 'title', r['flags'].get('title'), 'match', r['flags'].get('match'), 'fps', w.get('fps'),
              'frame_ms', w.get('frame_ms'), 'hung', r['hung'], 'crashed', r['crashed'], flush=True)
    allres[name] = rs
    med = lambda f: round(statistics.median([x for x in (f(r) for r in rs) if x is not None]), 2) if any(f(r) is not None for r in rs) else None
    print(f'{name}: title {med(lambda r: r["flags"].get("title"))} s, match {med(lambda r: r["flags"].get("match"))} s, '
          f'fps {med(lambda r: (r["match_window"] or {}).get("fps"))}, frame {med(lambda r: (r["match_window"] or {}).get("frame_ms"))} ms, '
          f'gt {med(lambda r: (r["match_window"] or {}).get("gt_ms"))} ms, busiest {med(lambda r: (r["match_window"] or {}).get("busiest_thread_ms_per_s"))} ms/s', flush=True)
(b.OUT / f'matrix_{a.prefix}{a.builds.replace(",", "_")}.json').write_text(json.dumps(allres, indent=1))
