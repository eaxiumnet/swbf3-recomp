"""RLGym-style building blocks (rlgym.org: state setters, observation builders, action parsers, rewards, done
conditions), over GameState, a snapshot of the bridge taken at each step.

An Env (env.py) is built from one of each; swap any of them to make a new task without touching the game side.
"""
import math, random
from dataclasses import dataclass, field

import numpy as np
from gymnasium import spaces

from . import bridge as B


@dataclass
class Unit:
    slot: int
    prop: int
    team: int
    alive: bool
    local: bool
    pos: np.ndarray
    fwd: np.ndarray
    vel: np.ndarray
    hp: float
    hp_max: float
    label: str


@dataclass
class GameState:
    step: int = 0
    frame: int = 0
    guest_time: float = 0.0
    agent: Unit = None                 # the soldier the agent drives (the local player in phase 1)
    units: list = field(default_factory=list)
    cps: list = field(default_factory=list)       # (prop, team, pos)
    kills: int = 0
    spawns: int = 0
    goal: np.ndarray = None            # set by a StateSetter for goal tasks
    info: dict = field(default_factory=dict)

    @staticmethod
    def read(sh, step=0, goal=None):
        def unit(s):
            return Unit(s.slot, s.prop, s.team, bool(s.flags & B.F_ALIVE), bool(s.flags & B.F_LOCAL),
                        np.array(s.pos, np.float32), np.array(s.fwd, np.float32), np.array(s.vel, np.float32),
                        s.hp, s.hp_max, s.label.decode('latin-1', 'replace'))
        units = [unit(sh.sol[i]) for i in range(min(sh.n_soldiers, B.MAX_SOLDIERS))]
        agent = next((u for u in units if u.local), None)
        cps = [(sh.cp[i].prop, sh.cp[i].team, np.array(sh.cp[i].pos, np.float32)) for i in range(min(sh.n_cps, B.MAX_CPS))]
        return GameState(step, sh.frame, sh.guest_time, agent, units, cps, sh.kills, sh.spawns, goal)


def flat(v):
    """XZ plane (the game's Y is up)."""
    return np.array([v[0], v[2]], np.float32)


def heading(u):
    """The agent's facing on the XZ plane, normalised (fwd from the bridge; +Z if it is unknown)."""
    f = flat(u.fwd)
    n = float(np.linalg.norm(f))
    return f / n if n > 1e-3 else np.array([0.0, 1.0], np.float32)


def to_local(d, h):
    """World XZ vector d into the agent's frame: (right, forward). 'right' = +90 deg from forward in atan2(z, x):
    the direction move_lr=+1 walks (measured: +105..111 deg, scratch calibration in docs/rlgym.md)."""
    return np.array([d[1] * h[0] - d[0] * h[1], d[0] * h[0] + d[1] * h[1]], np.float32)


assert np.allclose(to_local(np.array([0.0, 1.0]), np.array([1.0, 0.0])), [1.0, 0.0])   # +90 deg is right


# ---- state setters --------------------------------------------------------------------------
class StateSetter:
    def reset(self, state: GameState, rng: random.Random):
        """Called at each episode start with the live state; may set state.goal. May return bridge commands
        [(op, values)] (B.CMD_TELEPORT, B.CMD_HEALTH, ...): the env runs them, steps once and reads the state again."""


class RandomGoalSetter(StateSetter):
    """A goal point on the ground at a random bearing, dmin..dmax metres from the agent."""

    def __init__(self, dmin=6.0, dmax=12.0):
        self.dmin, self.dmax = dmin, dmax

    def reset(self, state, rng):
        a, r = rng.uniform(0, 2 * math.pi), rng.uniform(self.dmin, self.dmax)
        p = state.agent.pos
        state.goal = np.array([p[0] + r * math.cos(a), p[1], p[2] + r * math.sin(a)], np.float32)


class CommandPostGoalSetter(StateSetter):
    """The nearest command post as the goal (falls back to a random goal if no CP is known)."""

    def __init__(self):
        self.fallback = RandomGoalSetter(8, 15)

    def reset(self, state, rng):
        known = [c for c in state.cps if np.isfinite(c[2]).all() and np.abs(c[2]).sum() > 0]
        if not known:
            return self.fallback.reset(state, rng)
        state.goal = min(known, key=lambda c: float(np.linalg.norm(c[2] - state.agent.pos)))[2].copy()


class ReachableGoalSetter(StateSetter):
    """Start and goal where soldiers have stood: ground the game's own AI walks on, so reachable as a rule.

    A pool of points (2 m grid) collects the positions of living soldiers on the ground (observe(), every few
    steps, and at each reset). An episode teleports the agent to a pool point (teleport=True) and sets the goal at
    another pool point dmin..dmax metres from it; until the pool has such a pair, a random goal around the agent.
    """

    def __init__(self, dmin=8.0, dmax=20.0, teleport=True, max_y=60.0, pool_max=4000):
        self.dmin, self.dmax, self.teleport, self.max_y, self.pool_max = dmin, dmax, teleport, max_y, pool_max
        self.pool = {}
        self.fallback = RandomGoalSetter(dmin, min(dmax, 12.0))

    def observe(self, state):
        for u in state.units:
            if u.alive and abs(u.pos[1]) < self.max_y and np.isfinite(u.pos).all() and np.abs(u.pos).sum() > 1:
                key = (int(u.pos[0] // 2), int(u.pos[2] // 2))
                if key not in self.pool and len(self.pool) < self.pool_max:
                    self.pool[key] = np.array(u.pos, np.float32)

    def reset(self, state, rng):
        self.observe(state)
        pts = list(self.pool.values())
        start = np.array(state.agent.pos, np.float32)
        cmds = []
        if self.teleport and len(pts) >= 8:
            for _ in range(20):                      # a start with at least one goal at the right distance
                s = pts[rng.randrange(len(pts))]
                if any(self.dmin <= np.linalg.norm(flat(q - s)) <= self.dmax for q in pts):
                    start = s
                    cmds.append((B.CMD_TELEPORT, (float(s[0]), float(s[1]) + 0.5, float(s[2]))))
                    break
        goals = [q for q in pts if self.dmin <= np.linalg.norm(flat(q - start)) <= self.dmax]
        if goals:
            state.goal = goals[rng.randrange(len(goals))].copy()
        else:
            self.fallback.reset(state, rng)
        return cmds


# ---- observation builders ---------------------------------------------------------------------
class ObsBuilder:
    space: spaces.Space

    def reset(self, state):
        pass

    def build(self, state, last_action) -> np.ndarray:
        raise NotImplementedError


class GoalObs(ObsBuilder):
    """Goal in the agent's frame (/20 m), distance, the agent's velocity in its frame (/10 m/s), heading, last action."""

    def __init__(self, n_act):
        self.n_act = n_act
        self.space = spaces.Box(-np.inf, np.inf, (7 + n_act,), np.float32)

    def build(self, state, last_action):
        a = state.agent
        h = heading(a)
        d = flat(state.goal - a.pos)
        g = to_local(d, h) / 20.0
        v = to_local(flat(a.vel), h) / 10.0
        la = np.zeros(self.n_act, np.float32) if last_action is None else np.asarray(last_action, np.float32).ravel()
        return np.concatenate([g, [np.linalg.norm(d) / 20.0], v, h, la]).astype(np.float32)


class SoldierListObs(ObsBuilder):
    """Every soldier relative to the agent (pos /50 m, vel /10, alive, team == agent's), padded to n."""

    def __init__(self, n=32):
        self.n = n
        self.space = spaces.Box(-np.inf, np.inf, (6 + 8 * n,), np.float32)

    def build(self, state, last_action):
        a = state.agent
        h = heading(a)
        rows = []
        for u in sorted((u for u in state.units if not u.local), key=lambda u: float(np.linalg.norm(u.pos - a.pos)))[:self.n]:
            rel = to_local(flat(u.pos - a.pos), h) / 50.0
            rows.append([*rel, (u.pos[1] - a.pos[1]) / 50.0, *(to_local(flat(u.vel), h) / 10.0), u.alive,
                         u.team == a.team and u.team >= 0, 1.0])
        rows += [[0.0] * 8] * (self.n - len(rows))
        own = [*(to_local(flat(a.vel), h) / 10.0), *h, a.hp / max(a.hp_max, 1e-3), a.alive]
        return np.concatenate([own, np.ravel(rows)]).astype(np.float32)


# ---- action parsers ---------------------------------------------------------------------------
class ActionParser:
    space: spaces.Space

    def parse(self, action, act: B.Action):
        """Write the policy's action into the bridge's RlAction for the agent's slot."""
        raise NotImplementedError


class MoveParser(ActionParser):
    """Continuous (move_fb, move_lr) in [-1, 1]."""
    space = spaces.Box(-1.0, 1.0, (2,), np.float32)

    def parse(self, action, act):
        a = np.clip(np.asarray(action, np.float32), -1, 1)
        act.move_fb, act.move_lr, act.look_lr, act.look_ud, act.buttons = float(a[0]), float(a[1]), 0.0, 0.0, 0


class DiscreteMoveParser(ActionParser):
    """9 choices: stand, or one of 8 directions at full stick."""
    space = spaces.Discrete(9)
    DIRS = [(0, 0)] + [(math.cos(k * math.pi / 4), math.sin(k * math.pi / 4)) for k in range(8)]

    def parse(self, action, act):
        fb, lr = self.DIRS[int(action)]
        act.move_fb, act.move_lr, act.look_lr, act.look_ud, act.buttons = fb, lr, 0.0, 0.0, 0


class SoldierParser(ActionParser):
    """Full infantry action: move fb/lr, look lr/ud (continuous) + fire, alt fire, jump, crouch, sprint, melee."""
    space = spaces.Dict({'axes': spaces.Box(-1.0, 1.0, (4,), np.float32), 'buttons': spaces.MultiBinary(6)})
    BITS = [B.B_FIRE, B.B_ALTFIRE, B.B_JUMP, B.B_CROUCH, B.B_SPRINT, B.B_MELEE]

    def parse(self, action, act):
        ax = np.clip(np.asarray(action['axes'], np.float32), -1, 1)
        act.move_fb, act.move_lr, act.look_lr, act.look_ud = map(float, ax)
        act.buttons = sum(b for b, on in zip(self.BITS, action['buttons']) if on)


# ---- rewards ------------------------------------------------------------------------------------
class RewardFunction:
    def reset(self, state):
        pass

    def get_reward(self, state, prev) -> float:
        raise NotImplementedError


class GoalProgressReward(RewardFunction):
    """Metres closed on the goal this step (XZ), plus a bonus on arrival."""

    def __init__(self, arrive=1.5, bonus=5.0):
        self.arrive, self.bonus = arrive, bonus

    def get_reward(self, state, prev):
        d0 = float(np.linalg.norm(flat(prev.goal - prev.agent.pos)))
        d1 = float(np.linalg.norm(flat(state.goal - state.agent.pos)))
        return (d0 - d1) + (self.bonus if d1 < self.arrive else 0.0)


class FacingReward(RewardFunction):
    """Cosine between the agent's heading and the direction to the goal (aim tasks)."""

    def get_reward(self, state, prev):
        d = flat(state.goal - state.agent.pos)
        n = float(np.linalg.norm(d))
        return float(np.dot(heading(state.agent), d / n)) if n > 1e-3 else 0.0


class CombinedReward(RewardFunction):
    def __init__(self, *pairs):
        self.pairs = pairs

    def reset(self, state):
        for r, _ in self.pairs:
            r.reset(state)

    def get_reward(self, state, prev):
        return sum(w * r.get_reward(state, prev) for r, w in self.pairs)


# ---- done conditions --------------------------------------------------------------------------
class DoneCondition:
    truncation = False

    def reset(self, state):
        pass

    def is_done(self, state) -> bool:
        raise NotImplementedError


class TimeoutCondition(DoneCondition):
    truncation = True

    def __init__(self, steps):
        self.steps = steps

    def is_done(self, state):
        return state.step >= self.steps


class GoalReachedCondition(DoneCondition):
    def __init__(self, radius=1.5):
        self.radius = radius

    def is_done(self, state):
        return float(np.linalg.norm(flat(state.goal - state.agent.pos))) < self.radius


class AgentDeadCondition(DoneCondition):
    def is_done(self, state):
        return not state.agent.alive
