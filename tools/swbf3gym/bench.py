"""Speed of N instances at once: each boots, then steps a random policy; prints per-instance and total speed.

    py tools/swbf3gym/bench.py [n_instances] [steps] [ENV=VALUE ...]     # e.g. bench.py 4 600 WIIKIT_PROFILE=1
"""
import json, multiprocessing as mp, os, sys, time

from train_ppo import make


def one(args):
    name, steps, extra = args
    env = make(name)
    env.extra_env.update(extra)
    try:
        env.reset(seed=0)
        sh = env.br.sh
        g0, f0, w0 = sh.guest_time, sh.frame, time.monotonic()
        for _ in range(steps):
            _, _, term, trunc, _ = env.step(env.action_space.sample())
            if term or trunc:
                env.reset()
        g1, f1, w1 = sh.guest_time, sh.frame, time.monotonic()
        return {'name': name, 'x_realtime': round((g1 - g0) / (w1 - w0), 2), 'steps_per_s': round(steps / (w1 - w0), 1),
                'game_fps': round((f1 - f0) / max(g1 - g0, 1e-6), 1), 'wall_fps': round((f1 - f0) / (w1 - w0), 1),
                'boot_s': round(env.timing.get('boot_to_spawn_s', 0), 1)}
    finally:
        env.close()


if __name__ == '__main__':
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 1
    steps = int(sys.argv[2]) if len(sys.argv) > 2 else 600
    extra = dict(a.split('=', 1) for a in sys.argv[3:])
    tag = f'b{n}_{os.getpid()}'
    with mp.get_context('spawn').Pool(n) as pool:
        res = pool.map(one, [(f'{tag}_{i}', steps, extra) for i in range(n)])
    tot = {'instances': n, 'total_steps_per_s': round(sum(r['steps_per_s'] for r in res), 1),
           'total_x_realtime': round(sum(r['x_realtime'] for r in res), 2),
           'total_wall_fps': round(sum(r['wall_fps'] for r in res), 1), 'per_instance': res}
    print(json.dumps(tot, indent=1), flush=True)
