"""Control probe: boots one env, then drives the local player with fixed inputs and prints where it went.

    py tools/swbf3gym/probe.py [name]

Checks the bridge end to end: lockstep stepping, the input-mapper actions (moveFB, moveLR, lookLR), the
position (prop+0x1B0) and the facing candidate (prop+0x1E8), and measures the stepping speed.
"""
import sys, time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from swbf3gym import components as K, env as E  # noqa: E402


def main(name='probe'):
    env = E.Swbf3Env(name, obs=K.SoldierListObs(), act=K.SoldierParser(), reward=K.FacingReward(),
                     done=[K.TimeoutCondition(10 ** 9)], setter=K.RandomGoalSetter(), frame_skip=4, log=True)
    try:
        obs, info = env.reset(seed=1)
        print('boot', {k: round(v, 1) for k, v in env.timing.items()}, info, flush=True)
        s = env.state
        print('soldiers', len(s.units), 'cps', len(s.cps), 'agent', s.agent and (s.agent.pos, s.agent.fwd))
        for u in s.units[:6]:
            print('  unit', hex(u.prop), u.slot, u.alive, u.local, np.round(u.pos, 2), np.round(u.fwd, 2), round(u.hp, 2), u.label)
        tests = [('stand', [0, 0, 0, 0]), ('forward', [1, 0, 0, 0]), ('back', [-1, 0, 0, 0]), ('right', [0, 1, 0, 0]),
                 ('turn right', [0, 0, 1, 0]), ('forward', [1, 0, 0, 0]), ('look up', [0, 0, 0, 1])]
        g0, w0 = env.br.sh.guest_time, time.monotonic()
        steps = 0
        for label, ax in tests:
            p0, f0 = env.state.agent.pos.copy(), env.state.agent.fwd.copy()
            for _ in range(30):                      # 30 steps x 4 frames = 2 s of game time
                env.step({'axes': np.array(ax, np.float32), 'buttons': np.zeros(6, np.int8)})
                steps += 1
            a = env.state.agent
            d = a.pos - p0
            print(f'{label:11s} moved {np.round(d, 2)} ({np.linalg.norm(K.flat(d)):.2f} m) fwd {np.round(f0, 2)} -> '
                  f'{np.round(a.fwd, 2)} alive {a.alive}', flush=True)
        g1, w1 = env.br.sh.guest_time, time.monotonic()
        print(f'{steps} steps: {g1 - g0:.2f} game s in {w1 - w0:.2f} wall s = {(g1 - g0) / (w1 - w0):.2f}x real time, '
              f'{steps / (w1 - w0):.1f} steps/s; skipped {env.br.sh.skipped_time:.1f} s total', flush=True)
    finally:
        env.close()


if __name__ == '__main__':
    main(*sys.argv[1:])
