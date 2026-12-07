"""Start wiiboot for training: its own run folder, headless, fast clock, one PID we own.

The run-folder layout is the one tools/autotest (perf lane) uses: a copy of the base NAND (with the
profile "A"), the fonts and the key file, and a junction to the base's extract/ (only read). The base is
<work>/recomp/run (setup_run.py makes it); BF3RL_BASE overrides it. Runs go under <work>/rl_runs
(BF3RL_OUT), outside git.
"""
import os, re, shutil, subprocess, threading, time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
WORK = REPO.parent
BASE = Path(os.environ.get('BF3RL_BASE') or WORK / 'recomp' / 'run')
OUT = Path(os.environ.get('BF3RL_OUT') or WORK / 'rl_runs')
EXE = Path(os.environ.get('BF3RL_EXE') or REPO / 'build' / 'cmake-gcc' / 'wiiboot.exe')
SYMBOLS = REPO / 'build' / 'recomp' / 'symbols.tsv'
MINGW = r'C:\ProgramData\mingw64\mingw64\bin'

# Boot -> title (A+B) -> profile A -> Play -> Arcade -> Instant Action -> Tatooine, Conquest, the defaults of
# each panel, Full Battlefront -> PROCEED (tools/autotest/bf3auto.py's TATOOINE walk, perf lane). Times count game
# frames / 60 (SWBF3_SCRIPT_FRAMES=1), so a stalled game thread delays the walk instead of desyncing it. The
# faction and spawn screens after the load are pressed by the env (env.py) once the match is up. The pointer is
# parked in a corner so no menu entry is hovered.
P = '@-0.95,-0.95'
_MENU = [(10, 'A+B'), (14, 'A'), (18, 'A'), (21, 'DOWN'), (22, 'DOWN'), (23, 'A'), (26, 'DOWN'), (27, 'A')]
_TATOOINE = [(37, 'DOWN'), (39, 'A'), (45, 'A'), (51, 'A'), (57, 'DOWN'), (58, 'A'), (62, 'A')]
TATOOINE = ';'.join(f'{t}:{b}{P}' for t, b in _MENU + _TATOOINE)


def make_run_dir(name, base=BASE, out=OUT):
    d = Path(out) / name
    if (d / 'extract').exists():
        os.rmdir(d / 'extract')                 # a junction: drop the link, never what it points to
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    shutil.copytree(base / 'nand', d / 'nand')
    shutil.copytree(base / 'fonts', d / 'fonts')
    shutil.copy2(base / 'keys.txt', d / 'keys.txt')
    subprocess.check_call(['cmd', '/c', 'mklink', '/J', str(d / 'extract'), str(base / 'extract')],
                          stdout=subprocess.DEVNULL)
    if (base / 'shaderlist.txt').exists():
        shutil.copy2(base / 'shaderlist.txt', d / 'shaderlist.txt')
    return d


def stage_exe(exe, d):
    """A copy of the exe (and SDL3.dll) in the run folder: the build can relink while runs go on."""
    exe = Path(exe).resolve()
    shutil.copy2(exe, d / exe.name)
    if (exe.parent / 'SDL3.dll').exists():
        shutil.copy2(exe.parent / 'SDL3.dll', d / 'SDL3.dll')
    return d / exe.name


class Proc:
    """wiiboot in a run folder; its output timestamped (wall seconds) into log.txt; kill() ends only this PID."""

    def __init__(self, run_dir, exe=EXE, script=TATOOINE, env=None, args=(), video=False, audio=False,
                 quit_after=0):
        self.dir = Path(run_dir)
        a = [str(stage_exe(exe, self.dir)), 'extract', '--nand', 'nand', '--fonts', 'fonts', '--keys', 'keys.txt']
        if SYMBOLS.exists():
            a += ['--symbols', str(SYMBOLS)]             # names in logs (generated locally, never committed)
        if not video:
            a.append('--no-video')
        if not audio:
            a.append('--no-audio')
        if quit_after:
            a += ['--quit-after', str(quit_after)]
        a += list(args)
        e = dict(os.environ, **(env or {}))
        if script:
            e['SWBF3_SCRIPT'] = script
            e.setdefault('SWBF3_SCRIPT_FRAMES', '1')
        e['PATH'] = MINGW + ';' + e['PATH']
        (self.dir / 'cmd.txt').write_text(' '.join(a) + '\n' + '\n'.join(f'{k}={v}' for k, v in (env or {}).items()) + '\n')
        self.log = open(self.dir / 'log.txt', 'w', buffering=1, encoding='utf-8')
        self.t0 = time.monotonic()
        flags = subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0
        self.p = subprocess.Popen(a, cwd=self.dir, env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  creationflags=flags)
        self.pid = self.p.pid
        self.lines = []
        self._cv = threading.Condition()
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self):
        for raw in self.p.stdout:
            line = raw.decode('utf-8', 'replace').rstrip('\r\n')
            t = time.monotonic() - self.t0
            self.log.write(f'{t:.2f} {line}\n')
            with self._cv:
                self.lines.append((t, line))
                self._cv.notify_all()
        with self._cv:
            self._cv.notify_all()

    def alive(self):
        return self.p.poll() is None

    def wait_line(self, pattern, timeout, start=0):
        """Wait for a log line matching pattern (from index start); -> (index, wall t, line) or None."""
        rx, end, i = re.compile(pattern), time.monotonic() + timeout, start
        with self._cv:
            while True:
                while i < len(self.lines):
                    if rx.search(self.lines[i][1]):
                        return i, self.lines[i][0], self.lines[i][1]
                    i += 1
                left = end - time.monotonic()
                if left <= 0 or not self.alive():
                    return None
                self._cv.wait(min(left, 1.0))

    def kill(self):
        if self.p.poll() is None:
            self.p.kill()                       # our PID only
        self.p.wait()
        time.sleep(0.2)
        self.log.close()
        if (self.dir / 'extract').exists():
            os.rmdir(self.dir / 'extract')
