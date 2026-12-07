"""bf3auto: gym-shaped scenario runner for wiiboot (the SWBF3 Wii recomp).

    env = WiiEnv(exe, name); obs = env.reset(script); obs, info = env.step(seconds=60); env.close()

reset() makes a run folder (<out>/<name>/: its own cwd, a copy of the base NAND with the profile, fonts, keys),
starts wiiboot with SWBF3_SCRIPT (scripted Remote input), WIIKIT_PERF=1 and SWBF3_STATS=1, and timestamps
every output line into log.txt as "<seconds> <line>". step() waits and returns flags and per-second stats parsed
from that log. A silent renderer (no "perf:" line) for HANG_S seconds, or an early exit, is a hang or a crash:
gdb saves every host thread's stack (gdb.txt, like tools/boot_check.sh). Only the PID started here is ever killed.
Artifacts (log, result.json, --dump frames) stay under <out>, outside git:
default <repo>/../SWBF3_work/recomp/autotest.

    py -3 tools/autotest/bf3auto.py selftest
    py -3 tools/autotest/bf3auto.py run --exe build/o3/wiiboot.exe --name o3_1 --secs 190 [--script S] [--dump-every N]
    py -3 tools/autotest/bf3auto.py run --exe build/o3/wiiboot.exe --name prof --secs 330 --stretch 2 --env WIIKIT_PROFILE=1
    py -3 tools/autotest/bf3auto.py summarize <run folder>
"""
import argparse, json, os, re, shutil, statistics, subprocess, sys, threading, time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
WORK = REPO.parent / 'recomp'                     # <...>/SWBF3_work/recomp when REPO is <...>/SWBF3_work/recomp_perf
OUT = Path(os.environ.get('BF3AUTO_OUT') or WORK / 'autotest')
BASE = Path(os.environ.get('BF3AUTO_BASE') or WORK / 'run')   # has extract/ nand/ fonts/ keys.txt
SYMBOLS = Path(os.environ.get('BF3AUTO_SYMBOLS') or REPO / 'build' / 'recomp' / 'symbols.tsv')
HANG_S = 20
GDB = shutil.which('gdb') or r'C:\ProgramData\mingw64\mingw64\bin\gdb.exe'

# Boot -> main menu -> Play -> Arcade -> Instant Action -> map list (profile "A" exists in the base NAND).
# Pointer parked at -0.95,-0.95 so the host mouse cannot hover a menu entry.
P = '@-0.95,-0.95'
MENU = ';'.join(f'{t}:{b}{P}' for t, b in [(10, 'A+B'), (14, 'A'), (18, 'A'), (21, 'DOWN'), (22, 'DOWN'), (23, 'A'),
                                          (26, 'DOWN'), (27, 'A')])
# Instant Action on a fixed map (Tatooine, Conquest, ...; the defaults of each panel) through MAP SIZE = Full Battlefront,
# then the faction screen's A presses. ~75 s after launch the level is up and the player plays on in the match.
# (Instant Play, Z + DOWN + A, picks a random map: no good for comparisons.)
TATOOINE = MENU + ';' + ';'.join(f'{t}:{b}{P}' for t, b in [(37, 'DOWN'), (39, 'A'), (45, 'A'), (51, 'A'), (57, 'DOWN'), (58, 'A'),
                                                            (62, 'A'), (130, 'A'), (136, 'A'), (142, 'A'), (148, 'A')])

# Closed loop (SWBF3_SCRIPT_FILE: the layer runs each line the harness appends): (gate, delay s, press). The delay counts
# from the gate flag (title, menu, match) or, with no gate, from the previous press. Same menu walk as TATOOINE, but
# anchored on the title instead of the process start, and the faction screen is answered when the level is up.
_d = lambda b, h=0.2: f'{b}{P}:{h}'
TATOOINE_STEPS = [('title', 1, _d('A+B', 0.4)), (None, 4, _d('A')), (None, 4, _d('A')), (None, 3, _d('DOWN', 0.15)),
                  (None, 1, _d('DOWN', 0.15)), (None, 1, _d('A')), (None, 3, _d('DOWN', 0.15)), (None, 1, _d('A')),
                  (None, 10, _d('DOWN', 0.15)), (None, 2, _d('A')), (None, 6, _d('A')), (None, 6, _d('A')),
                  (None, 6, _d('DOWN', 0.15)), (None, 1, _d('A')), (None, 4, _d('A')),
                  ('match', 5, _d('A')), (None, 6, _d('A')), (None, 6, _d('A')), (None, 6, _d('A'))]

# --- parsing (pure functions on "<t> <line>" text; selftested) ---
FLAGS = {  # name -> regex
    'title': r'STR_NET_LAN',
    'menu': r'Trying to read c_\w+\.bf',
    'match': r'\[FRAMERATE\] Averages have been reset',
}
COUNT = {'match': 2}   # the n-th occurrence counts: the first reset is the frontend's, the second the level's
PERF = re.compile(r'perf: ([\d.]+) fps; frame ([\d.]+) ms; game thread: vertices ([\d.]+), textures ([\d.]+), '
                  r'waiting for the renderer ([\d.]+); renderer ([\d.]+), presenting ([\d.]+) ms')
STATS = re.compile(r'stats: t=(\d+) cpu=(\d+) threads=((?:\d+:\d+,?)*)')
MAPRE = re.compile(r'Loading detail geom:bg/([\w/]+?)_terrain')
CRASH = re.compile(r'(wiikit: .*|rt_die.*|Unhandled.*|exception.*|FATAL.*)', re.I)


def parse_log(text):
    """-> dict(flags={name: t}, perf=[(t, fps, frame_ms, gt_ms, wait_ms, renderer_ms)], stats=[(t, cpu_ms, [(tid, ms)])],
    map, errors)"""
    flags, seen, perf, stats, errors, mp = {}, {}, [], [], [], None
    for ln in text.splitlines():
        t, _, line = ln.partition(' ')
        try: t = float(t)
        except ValueError: continue
        for k, rx in FLAGS.items():
            if k not in flags and re.search(rx, line):
                seen[k] = seen.get(k, 0) + 1
                if seen[k] >= COUNT.get(k, 1): flags[k] = t
        if (m := PERF.search(line)):
            f = [float(x) for x in m.groups()]
            perf.append((t, f[0], f[1], f[2] + f[3], f[4], f[5]))     # game thread's own render-side work: vertices + textures
        elif (m := STATS.search(line)):
            th = [(int(a), int(b)) for a, b in (p.split(':') for p in m.group(3).split(',') if p)]
            stats.append((t, int(m.group(2)), th))
        elif (m := MAPRE.search(line)): mp = m.group(1)
        elif CRASH.search(line) and len(errors) < 10: errors.append(line.strip())
    return dict(flags=flags, perf=perf, stats=stats, map=mp, errors=errors)


def window_stats(p, t0, t1=1e9):
    """Median fps / frame ms / per-thread CPU ms per second over perf+stats lines in [t0, t1]."""
    pf = [x for x in p['perf'] if t0 <= x[0] <= t1]
    st = [x for x in p['stats'] if t0 <= x[0] <= t1 and x[2]]
    med = lambda v: round(statistics.median(v), 2) if v else None
    return dict(n=len(pf), fps=med([x[1] for x in pf]), frame_ms=med([x[2] for x in pf]),
                gt_ms=med([x[3] for x in pf]), wait_ms=med([x[4] for x in pf]), renderer_ms=med([x[5] for x in pf]),
                busiest_thread_ms_per_s=med([x[2][0][1] for x in st]),
                second_thread_ms_per_s=med([x[2][1][1] for x in st if len(x[2]) > 1]),
                cpu_ms_per_s=med([x[1] for x in st]))


def drift(p, t0, minutes=1, edge=5):
    """Frame-time growth over a long match: median frame ms per `minutes` bucket from t0, and the last `edge`
    buckets against the first `edge` (percent). A leak (e.g. effects never freed) shows as a positive growth."""
    buckets = {}
    for x in p['perf']:
        if x[0] >= t0: buckets.setdefault(int((x[0] - t0) // (60 * minutes)), []).append(x[2])
    ms = [round(statistics.median(v), 2) for _, v in sorted(buckets.items())]
    if len(ms) < 2 * edge: return dict(per_bucket_ms=ms, growth_pct=None)
    a, b = statistics.mean(ms[:edge]), statistics.mean(ms[-edge:])
    return dict(per_bucket_ms=ms, growth_pct=round(100 * (b - a) / a, 1))


def summarize(rundir, warm=40):
    p = parse_log((Path(rundir) / 'log.txt').read_text(errors='replace'))
    m = p['flags'].get('match')
    res = dict(flags=p['flags'], map=p['map'], errors=p['errors'])
    res['match_window'] = window_stats(p, m + warm) if m else None   # warm: faction screen, spawn
    res['drift'] = drift(p, m + warm) if m else None
    res['title_window'] = window_stats(p, p['flags']['title'] + 2, p['flags']['title'] + 8) if 'title' in p['flags'] else None
    return res


# --- the gym ---
class WiiEnv:
    def __init__(self, exe, name, out=OUT, window='1280x720', dump_every=0, env=None, audio=True, stats=True, args=()):
        self.exe, self.dir, self.window, self.dump_every = Path(exe).resolve(), Path(out) / name, window, dump_every
        self.extra, self.audio, self.stats, self.args = env or {}, audio, stats, list(args)
        self.proc = self.f = self.t0 = None
        self.hung = self.crashed = False

    def reset(self, script=TATOOINE, secs=240, closed=False):
        d = self.dir
        if (d / 'extract').exists(): os.rmdir(d / 'extract')      # a junction: drop the link, never what it points to
        if d.exists(): shutil.rmtree(d)
        d.mkdir(parents=True)
        shutil.copytree(BASE / 'nand', d / 'nand')
        shutil.copytree(BASE / 'fonts', d / 'fonts')
        shutil.copy2(BASE / 'keys.txt', d / 'keys.txt')
        # extract/ is a junction (read only use) so that shaderlist.txt/shadercache next to it are this run's own;
        # they start as a copy of the base's, i.e. a warm shader cache like a normal start
        subprocess.check_call(['cmd', '/c', 'mklink', '/J', str(d / 'extract'), str(BASE / 'extract')], stdout=subprocess.DEVNULL)
        if (BASE / 'shaderlist.txt').exists(): shutil.copy2(BASE / 'shaderlist.txt', d / 'shaderlist.txt')
        if (BASE / 'shadercache').exists(): shutil.copytree(BASE / 'shadercache', d / 'shadercache')
        args = [str(self.exe), 'extract', '--nand', 'nand', '--fonts', 'fonts', '--keys', str(REPO / 'config' / 'keys.txt'), '--overrides', str(REPO / 'config' / 'overrides.txt'),
                '--symbols', str(SYMBOLS), '--window', self.window, '--quit-after', str(secs)]
        args += self.args
        if not self.audio: args.append('--no-audio')
        if self.dump_every: (d / 'dump').mkdir(); args += ['--dump', 'dump', '--dump-every', str(self.dump_every)]
        env = dict(os.environ, WIIKIT_NOFOCUS='1', **self.extra)
        if closed: (d / 'input.txt').write_text(''); env['SWBF3_SCRIPT_FILE'] = str(d / 'input.txt')
        else: env['SWBF3_SCRIPT'] = script
        if self.stats: env.update(WIIKIT_PERF='1', SWBF3_STATS='1')
        env['PATH'] = r'C:\ProgramData\mingw64\mingw64\bin;' + env['PATH']
        (d / 'cmd.txt').write_text(' '.join(args) + f'\nSWBF3_SCRIPT={script}\n')
        self.f = open(d / 'log.txt', 'w', buffering=1)
        self.t0 = time.monotonic()
        self.proc = subprocess.Popen(args, cwd=d, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.last_perf = self.last_out = self.t0
        threading.Thread(target=self._pump, daemon=True).start()
        return self.obs()

    def send(self, line):
        with open(self.dir / 'input.txt', 'a') as f: f.write(line + chr(10))

    def drive(self, steps, timeout=200):
        """Closed-loop menu walk (see TATOOINE_STEPS); False if a gate flag is not set within `timeout` s of the previous
        press or the process ends."""
        t_prev = time.monotonic()
        for gate, delay, line in steps:
            while gate and gate not in self.obs()['flags']:
                if self.proc.poll() is not None or time.monotonic() - t_prev > timeout: return False
                time.sleep(0.25)
            base = time.monotonic() if gate else t_prev
            while time.monotonic() < base + delay:
                if self.proc.poll() is not None: return False
                time.sleep(0.1)
            self.send(line)
            t_prev = time.monotonic()
        return True

    def play(self, measure_s=100, warm=40, tries=3, secs=900):
        """reset + drive into the Tatooine match + keep running until `warm + measure_s` s after the level is up; retries a
        run whose menu walk went wrong. -> True when the match was reached."""
        for _ in range(tries):
            self.reset(closed=True, secs=secs)
            if self.drive(TATOOINE_STEPS):
                m = self.obs()['flags'].get('match')
                while self.proc.poll() is None and time.monotonic() - self.t0 < m + warm + measure_s: time.sleep(0.5)
                return True
            self.close()
        return False

    def _pump(self):
        for raw in self.proc.stdout:
            now = time.monotonic()
            line = raw.decode('utf-8', 'replace').rstrip('\r\n')
            self.last_out = now
            if 'perf: ' in line: self.last_perf = now
            self.f.write(f'{now - self.t0:.2f} {line}\n')
        self.f.flush()

    def obs(self):
        self.f.flush()
        p = parse_log((self.dir / 'log.txt').read_text(errors='replace'))
        return dict(t=round(time.monotonic() - self.t0, 1), alive=self.proc.poll() is None, flags=p['flags'],
                    map=p['map'], fps=p['perf'][-1][1] if p['perf'] else None, errors=p['errors'])

    def step(self, seconds, until=None):
        """Wait up to `seconds` (or until flag `until` is set, or the run ends/hangs); -> (obs, info)."""
        end, info = time.monotonic() + seconds, {}
        while time.monotonic() < end:
            time.sleep(0.5)
            if self.proc.poll() is not None: break
            o = self.obs()
            if until and until in o['flags']: break
            # a stalled renderer once the title is up, or a stalled log before it, is a hang
            ref = self.last_perf if 'title' in o['flags'] else self.last_out
            if time.monotonic() - ref > HANG_S and o['t'] > 30:
                self.hung = True; info['hang'] = True; self._gdb(); break
        rc = self.proc.poll()
        if rc not in (None, 0): self.crashed = True; info['exit_code'] = rc
        return self.obs(), info

    def _gdb(self):
        with open(self.dir / 'gdb.txt', 'w') as g:
            subprocess.run([GDB, '-batch', '-p', str(self.proc.pid), '-x', str(REPO / 'tools' / 'hang_bt.gdb')],
                           stdout=g, stderr=subprocess.STDOUT, timeout=120)

    def close(self):
        if self.proc.poll() is None:
            self.proc.kill()                                   # our PID only
        self.proc.wait()
        time.sleep(0.3); self.f.close()
        if (self.dir / 'extract').exists(): os.rmdir(self.dir / 'extract')
        res = summarize(self.dir)
        res.update(hung=self.hung, crashed=self.crashed, exit_code=self.proc.returncode, wall_s=round(time.monotonic() - self.t0, 1))
        (self.dir / 'result.json').write_text(json.dumps(res, indent=1))
        return res


def selftest():
    log = '\n'.join([
        '1.0 << RVL_SDK - OS >>', '5.00 [FRAMERATE] Averages have been reset', '9.50 Could not find string with enum STR_NET_LAN',
        '20.0 [NAND] Trying to read c_A.bf', '70.1 [CC] Loading detail geom:bg/hoth_terrain_dgloc',
        '90.0 [FRAMERATE] Averages have been reset',
        '100.0 perf: 30.0 fps; frame 33.3 ms; game thread: vertices 5.0, textures 1.0, waiting for the renderer 2.0; renderer 8.0, presenting 1.0 ms',
        '101.0 perf: 20.0 fps; frame 50.0 ms; game thread: vertices 7.0, textures 1.0, waiting for the renderer 2.0; renderer 8.0, presenting 1.0 ms',
        '102.0 perf: 40.0 fps; frame 25.0 ms; game thread: vertices 6.0, textures 2.0, waiting for the renderer 2.0; renderer 8.0, presenting 1.0 ms',
        '100.1 stats: t=100 cpu=900 threads=77:700,12:150', '101.1 stats: t=101 cpu=950 threads=77:800,12:100',
        '102.1 stats: t=102 cpu=1000 threads=77:900', 'garbage', 'x notatime', '103 wiikit: the main thread returned'])
    p = parse_log(log)
    assert p['flags'] == {'title': 9.5, 'menu': 20.0, 'match': 90.0}, p['flags']
    assert p['map'] == 'hoth' and len(p['perf']) == 3 and len(p['stats']) == 3 and p['errors']
    w = window_stats(p, 95)
    assert w['fps'] == 30.0 and w['gt_ms'] == 8.0 and w['busiest_thread_ms_per_s'] == 800 and w['second_thread_ms_per_s'] == 125.0, w
    long_log = chr(10).join(f'{60 * i + 1} perf: 30.0 fps; frame {20 + i} ms; game thread: vertices 1, textures 1, waiting for the renderer 0; renderer 1, presenting 1 ms' for i in range(12))
    d = drift(parse_log(long_log), 0)
    assert d['growth_pct'] == 31.8 and len(d['per_bucket_ms']) == 12, d    # mean(27..31)=29 vs mean(20..24)=22
    assert parse_log('')['flags'] == {} and window_stats(parse_log(''), 0)['fps'] is None
    print('selftest ok')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('cmd', choices=['selftest', 'run', 'summarize'])
    ap.add_argument('arg', nargs='?')
    ap.add_argument('--exe'); ap.add_argument('--name', default='run'); ap.add_argument('--script', default=TATOOINE)
    ap.add_argument('--secs', type=float, default=240); ap.add_argument('--dump-every', type=int, default=0)
    ap.add_argument('--until'); ap.add_argument('--no-stats', action='store_true')
    ap.add_argument('--env', action='append', default=[], help='K=V for the game, e.g. WIIKIT_PROFILE=1')
    ap.add_argument('--stretch', type=float, default=1, help='multiply the script times (slow runs: profiler, PGO training)')
    a = ap.parse_args()
    if a.cmd == 'selftest': selftest()
    elif a.cmd == 'summarize': print(json.dumps(summarize(a.arg), indent=1))
    else:
        env = WiiEnv(a.exe, a.name, dump_every=a.dump_every, stats=not a.no_stats, env=dict(e.split('=', 1) for e in a.env))
        script = ';'.join(f'{float(x.split(":")[0]) * a.stretch:g}:' + x.split(':', 1)[1] for x in a.script.split(';'))
        env.reset(script, a.secs)
        o, info = env.step(a.secs + 20, a.until)
        print(json.dumps(dict(obs=o, info=info, result=env.close()), indent=1))
