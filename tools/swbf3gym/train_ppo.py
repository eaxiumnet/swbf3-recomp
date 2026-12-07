"""Smoke test and tiny PPO sanity run on the 'move to a goal' toy task.

    py tools/swbf3gym/train_ppo.py random [steps] [name]     # random policy: the loop works, speed
    py tools/swbf3gym/train_ppo.py ppo [timesteps] [n_envs]   # PPO (stable-baselines3), then an evaluation

Task: the agent (the local player, on foot) is teleported to a point where a soldier stood and gets a goal 8-20 m
away where another soldier stood (ReachableGoalSetter; phase 1 used a random bearing); observation: the goal
and its velocity in its own frame, its heading, its last action; action: (move_fb, move_lr) in [-1, 1]; reward:
metres closed on the goal per step + 5 on arrival (1.5 m); episode: arrival, death or 150 steps (10 s of game
time at frame_skip 4). Needs numpy, gymnasium, torch, stable-baselines3 (a venv: docs/rlgym.md).
"""
import json, sys, time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from swbf3gym import components as K, env as E  # noqa: E402


def make(name, log=False):
    import os
    act = K.MoveParser()
    return E.Swbf3Env(name, obs=K.GoalObs(2), act=act, reward=K.GoalProgressReward(),
                      done=[K.GoalReachedCondition(1.5), K.AgentDeadCondition(), K.TimeoutCondition(150)],
                      setter=K.ReachableGoalSetter(8, 20), frame_skip=4, log=log,
                      fast_scale=float(os.environ.get('BF3RL_SCALE', '1')))


def scripted(obs):
    """The baseline: the stick straight at the goal in the agent's frame (GoalObs: right, forward first)."""
    g = np.asarray(obs[:2], np.float64)
    n = float(np.linalg.norm(g)) or 1.0
    return np.array([g[1] / n, g[0] / n], np.float32)


def run_episodes(env, policy, n):
    rets, wins, lens = [], 0, []
    for ep in range(n):
        obs, _ = env.reset()
        done, ret, t = False, 0.0, 0
        while not done:
            obs, r, term, trunc, _ = env.step(policy(obs))
            ret += r
            t += 1
            done = term or trunc
        d = float(np.linalg.norm(K.flat(env.state.goal - env.state.agent.pos)))
        wins += d < 1.5
        rets.append(ret)
        lens.append(t)
    return {'episodes': n, 'mean_return': round(float(np.mean(rets)), 3), 'success': wins / n,
            'mean_len': round(float(np.mean(lens)), 1)}


def random_test(steps=600, name='rand0'):
    env = make(name)
    try:
        t0 = time.monotonic()
        obs, _ = env.reset(seed=0)
        boot = time.monotonic() - t0
        g0, w0 = env.br.sh.guest_time, time.monotonic()
        n, eps, resets = 0, 0, []
        while n < steps:
            obs, r, term, trunc, info = env.step(env.action_space.sample())
            n += 1
            if term or trunc:
                eps += 1
                t = time.monotonic()
                env.reset()
                resets.append(time.monotonic() - t)
        g1, w1 = env.br.sh.guest_time, time.monotonic()
        out = {'boot_to_first_obs_s': round(boot, 1), **{k: round(v, 2) for k, v in env.timing.items()},
               'steps': n, 'episodes': eps, 'game_s': round(g1 - g0, 2), 'wall_s': round(w1 - w0, 2),
               'speed_x_realtime': round((g1 - g0) / (w1 - w0), 2), 'steps_per_s': round(n / (w1 - w0), 1),
               'game_fps': round(4 * n / max(g1 - g0, 1e-6), 1),
               'episode_reset_s_mean': round(float(np.mean(resets)), 4) if resets else None}
        print(json.dumps(out, indent=1), flush=True)
        return out
    finally:
        env.close()


def ppo(timesteps=20000, n_envs=1):
    from stable_baselines3 import PPO
    from stable_baselines3.common.vec_env import DummyVecEnv, SubprocVecEnv
    fns = [lambda i=i: make(f'ppo{i}') for i in range(n_envs)]
    venv = SubprocVecEnv(fns) if n_envs > 1 else DummyVecEnv(fns)
    t0 = time.monotonic()
    try:
        model = PPO('MlpPolicy', venv, n_steps=256, batch_size=64, n_epochs=8, learning_rate=3e-4, gamma=0.97,
                    verbose=1, seed=0)
        model.learn(total_timesteps=timesteps)
        train_s = time.monotonic() - t0
        model.save(str(Path(__file__).resolve().parents[3] / 'rl_runs' / 'ppo_goal'))
    finally:
        venv.close()
    env = make('ppo_eval')
    try:
        run_episodes(env, scripted, 10)              # warm-up: fills the setter's pool of points
        trained = run_episodes(env, lambda o: model.predict(o, deterministic=True)[0], 40)
        base = run_episodes(env, scripted, 40)
        rnd = run_episodes(env, lambda o: env.action_space.sample(), 20)
        zero = run_episodes(env, lambda o: np.zeros(2, np.float32), 10)
    finally:
        env.close()
    out = {'timesteps': timesteps, 'n_envs': n_envs, 'train_wall_s': round(train_s, 1), 'trained': trained,
           'scripted': base, 'random': rnd, 'stand_still': zero}
    print(json.dumps(out, indent=1), flush=True)
    return out


if __name__ == '__main__':
    cmd = sys.argv[1] if len(sys.argv) > 1 else 'random'
    if cmd == 'random':
        random_test(int(sys.argv[2]) if len(sys.argv) > 2 else 600, sys.argv[3] if len(sys.argv) > 3 else 'rand0')
    elif cmd == 'scripted':
        env = make(sys.argv[2] if len(sys.argv) > 2 else 'scr0')
        try:
            run_episodes(env, scripted, 10)
            print(json.dumps(run_episodes(env, scripted, int(sys.argv[3]) if len(sys.argv) > 3 else 30)), flush=True)
        finally:
            env.close()
    else:
        ppo(int(sys.argv[2]) if len(sys.argv) > 2 else 20000, int(sys.argv[3]) if len(sys.argv) > 3 else 1)
