"""Swbf3Env: a Gymnasium env over one wiiboot process (headless, lockstep, fast clock).

    env = Swbf3Env('rl0', obs=GoalObs(2), act=MoveParser(), reward=GoalProgressReward(),
                   done=[GoalReachedCondition(), TimeoutCondition(150)], setter=RandomGoalSetter())
    obs, info = env.reset(); obs, r, term, trunc, info = env.step(env.action_space.sample()); env.close()

The first reset boots the game (hard reset: a process start and the scripted menu walk into Instant Action,
real time until the match is up, then the fast clock) and waits for the local player to spawn. Later resets
are episode resets inside the running match: the state setter picks a new goal; a dead agent is respawned
(A on the spawn screen) first. The agent drives the local player through its input mapper (bridge slot -2).
"""
import random, time

import gymnasium as gym
import numpy as np

from . import bridge as B, launch
from .components import GameState


class Swbf3Env(gym.Env):
    metadata = {'render_modes': []}

    def __init__(self, name='rl0', obs=None, act=None, reward=None, done=(), setter=None, frame_skip=4, fast=True,
                 fast_scale=1.0, exe=launch.EXE, script=launch.TATOOINE, extra_env=None, boot_timeout=400.0, log=False):
        self.name, self.obs_builder, self.parser, self.reward_fn = name, obs, act, reward
        self.dones, self.setter, self.frame_skip, self.fast, self.fast_scale = list(done), setter, frame_skip, fast, fast_scale
        self.exe, self.script, self.extra_env, self.boot_timeout, self.log = exe, script, extra_env or {}, boot_timeout, log
        self.observation_space, self.action_space = obs.space, act.space
        self.proc = self.br = self.state = None
        self.seq = None
        self.rng = random.Random()
        self.last_action = None
        self.timing = {}

    # ---- process -----------------------------------------------------------------------------
    def boot(self, attempts=3):
        """Hard reset. A boot that freezes (docs/rlgym.md: about 1 in 6 under load, in the AX interrupt or the
        OS reschedule) is killed and started again."""
        for k in range(attempts):
            try:
                return self._boot_once()
            except RuntimeError as e:
                self.timing['boot_failures'] = self.timing.get('boot_failures', 0) + 1
                print(f'swbf3gym: {self.name}: {e}; retrying' if k + 1 < attempts else f'swbf3gym: {e}', flush=True)
                if self.proc is not None:
                    self.proc.kill()
                    self.proc = None
                if self.br is not None:
                    self.br.close()
                    self.br = None
        raise RuntimeError(f'{self.name}: no match after {attempts} boots')

    def _frozen(self):
        """True once the game's frame counter has not moved for 30 wall seconds."""
        state = self.__dict__.setdefault('_fz', {})
        f, now = self.br.sh.frame, time.monotonic()
        if state.get('f') != f:
            state['f'], state['t'] = f, now
        return now - state['t'] > 30

    def _boot_once(self):
        t0 = time.monotonic()
        self.br = B.Bridge(self.name)
        self.br.configure(lockstep=False, frame_skip=self.frame_skip, fast=False)   # menus at real time
        # fast clock rate: guest seconds per host second of computing (os.cpp). Below 1 a step stays one field
        # on a loaded host, but measured slower overall (docs/rlgym.md): 1 by default
        # WIIKIT_NULL_GP: the GP walks the command stream only for what the game waits on (docs/rlgym.md)
        env = {'SWBF3_RL': self.name, 'WIIKIT_FAST_SCALE': str(self.fast_scale), 'WIIKIT_NULL_GP': '1', **self.extra_env}
        if self.log:
            env['SWBF3_RL_LOG'] = '1'
        d = launch.make_run_dir(self.name)
        self.proc = launch.Proc(d, exe=self.exe, script=self.script, env=env)
        end = t0 + self.boot_timeout
        # the scripted walk ends at PROCEED; the level loads, then the faction / class / spawn screens take A
        while not self.proc.wait_line(r'Loading detail geom:bg/(?!frontend)', 2):
            if time.monotonic() > end or not self.proc.alive() or self._frozen():
                raise RuntimeError(f'boot failed: no level load (alive={self.proc.alive()}); see {d / "log.txt"}')
        self.timing['boot_to_level_s'] = time.monotonic() - t0
        a, k = self.br.sh.act[0], 0
        a.slot = B.SLOT_NONE
        while not (self.br.ready() and self._local_spawned()):
            if time.monotonic() > end or not self.proc.alive() or self._frozen():
                raise RuntimeError(f'boot failed: no spawn (alive={self.proc.alive()}); see {d / "log.txt"}')
            a.wii_buttons = B.WII_A if k % 2 == 0 else 0
            k += 1
            time.sleep(0.5)
        a.wii_buttons = 0
        self.br.check()
        self.timing['boot_to_spawn_s'] = time.monotonic() - t0
        self.timing['boot_guest_s'] = self.br.sh.guest_time
        self.br.configure(lockstep=True, frame_skip=self.frame_skip, fast=self.fast)
        self.seq = self.br.wait_obs(alive=self.proc.alive)

    def _local_spawned(self):
        u = self.br.local()
        return u is not None and (u.flags & B.F_POS) and (u.flags & B.F_ONFOOT) and (u.flags & B.F_ALIVE)

    def _advance(self):
        """Hand the pending action to the game and wait for the next observation."""
        self.br.release(self.seq)
        self.seq = self.br.wait_obs(alive=self.proc.alive)

    def _neutral(self, wii=0):
        a = self.br.sh.act[0]
        a.slot, a.buttons, a.move_fb, a.move_lr, a.look_lr, a.look_ud, a.wii_buttons = B.SLOT_LOCAL, 0, 0, 0, 0, 0, wii

    # ---- gym API -----------------------------------------------------------------------------
    def reset(self, *, seed=None, options=None):
        super().reset(seed=seed)
        if seed is not None:
            self.rng.seed(seed)
        if self.proc is None or not self.proc.alive():
            self.boot()
        t0 = time.monotonic()
        # a dead agent: A on the spawn screen (pulsed) until it is back
        n = 0
        while not self._local_spawned():
            self._neutral(B.WII_A if (n // 8) % 2 == 0 else 0)
            self._advance()
            n += 1
            if n > 60 * 60:
                raise RuntimeError('the agent did not respawn in 60 s of game time')
        self._neutral()
        self.state = GameState.read(self.br.sh, 0)
        cmds = self.setter.reset(self.state, self.rng) or []
        if cmds:                                     # state setting: run at the next step, then read the state again
            before = self.state
            # shortcut: one command per reset (the last); a queue in the bridge when a setter needs several
            seq = self.br.command(*cmds[-1])
            self._advance()
            self.timing['setter_result'] = self.br.command_result(seq)
            self.state = GameState.read(self.br.sh, 0, before.goal)
            if self.state.agent is None:
                self.state.agent = before.agent
        for d in self.dones:
            d.reset(self.state)
        self.reward_fn.reset(self.state)
        self.obs_builder.reset(self.state)
        self.last_action = None
        self.timing['episode_reset_s'] = time.monotonic() - t0
        return self.obs_builder.build(self.state, None), {'respawn_steps': n}

    def step(self, action):
        a = self.br.sh.act[0]
        a.slot, a.wii_buttons = B.SLOT_LOCAL, 0
        self.parser.parse(action, a)
        prev = self.state
        try:
            self._advance()
        except TimeoutError:                        # the game froze mid-match: end the episode, boot again on reset
            print(f'swbf3gym: {self.name}: no frame for 60 s; restarting', flush=True)
            self.timing['freezes'] = self.timing.get('freezes', 0) + 1
            self.proc.kill()
            self.br.close()
            self.proc = self.br = None
            return self.obs_builder.build(prev, self.last_action), 0.0, False, True, {'frozen': True}
        self.state = GameState.read(self.br.sh, prev.step + 1, prev.goal)
        if self.state.step % 10 == 0 and hasattr(self.setter, 'observe'):
            self.setter.observe(self.state)
        if self.state.agent is None:                # the local player has no soldier this frame (dead, between lives)
            self.state.agent = prev.agent
            self.state.agent.alive = False
        r = self.reward_fn.get_reward(self.state, prev)
        term = any(d.is_done(self.state) for d in self.dones if not d.truncation)
        trunc = any(d.is_done(self.state) for d in self.dones if d.truncation)
        self.last_action = np.asarray(action, np.float32) if not isinstance(action, dict) else None
        info = {'guest_time': self.state.guest_time, 'frame': self.state.frame}
        return self.obs_builder.build(self.state, self.last_action), float(r), term, trunc, info

    def speed(self):
        """Game seconds per wall second since boot, and since the fast clock went on."""
        sh = self.br.sh
        return {'guest_s': sh.guest_time, 'wall_s': sh.wall_time, 'skipped_s': sh.skipped_time}

    def close(self):
        if self.br is not None and self.br.ready():
            self.br.sh.quit = 1
            self.br.sh.lockstep = 0
            self.br.release(self.br.sh.seq_obs)
        if self.proc is not None:
            t = time.monotonic()
            while self.proc.alive() and time.monotonic() - t < 3:
                time.sleep(0.05)
            self.proc.kill()
            self.proc = None
        if self.br is not None:
            self.br.close()
            self.br = None
