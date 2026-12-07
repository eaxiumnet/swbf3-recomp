"""Phase-2 check of the soldier census (teams, bots) and of bot control at the AI layer.

    py tools/swbf3gym/probe_bots.py [name]
Prints one JSON object: the census, then a bot sent to a point of the agent's choosing compared with the others.
"""
import json, math, sys

import numpy as np

sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[1]))
from swbf3gym import bridge as B, train_ppo as T  # noqa: E402


def flat(v):
    return np.array([v[0], v[2]], np.float64)


def main(name='pbots'):
    env = T.make(name)
    out = {}
    try:
        env.reset(seed=0)
        br, sh = env.br, env.br.sh
        a = sh.act[0]

        def step(n=1):
            for _ in range(n):
                a.slot, a.move_fb, a.move_lr, a.look_lr, a.look_ud, a.buttons, a.wii_buttons = B.SLOT_LOCAL, 0, 0, 0, 0, 0, 0
                env._advance()

        step(60)
        sol = br.soldiers()
        bots = [s for s in sol if s.flags & B.F_AI]
        local = br.local()
        foot = [s for s in bots if (s.flags & B.F_ALIVE) and abs(s.pos[1]) < 60]
        heading_err = []
        for s in foot:                      # forward row vs walking direction, for bots that move
            v = flat(s.vel)
            if np.linalg.norm(v) > 2 and np.linalg.norm(flat(s.fwd)) > 0.1:
                d = math.degrees(math.atan2(v[1], v[0]) - math.atan2(s.fwd[2], s.fwd[0]))
                heading_err.append(round((d + 540) % 360 - 180, 1))
        out['census'] = {
            'soldiers': len(sol), 'bots': len(bots), 'local_team': local.team if local else None,
            'bots_per_team': {t: sum(1 for s in bots if s.team == t) for t in sorted({s.team for s in bots})},
            'alive_bots': sum(1 for s in bots if s.flags & B.F_ALIVE), 'bots_on_ground': len(foot),
            'with_label': sum(1 for s in bots if s.label), 'with_target': sum(1 for s in bots if s.target),
            'targets_that_are_soldiers': sum(1 for s in bots if s.target and any(o.prop == s.target for o in sol)),
            'heading_vs_velocity_deg': heading_err[:12],
            'sample': [{'prop': hex(s.prop), 'team': s.team, 'pos': [round(x, 1) for x in s.pos], 'hp': round(s.hp, 2),
                        'label': s.label.decode('latin-1'), 'target': hex(s.target)} for s in foot[:6]],
        }
        # bot control: the first bot on the ground is sent 20 m away from where it stands, the next is the control
        if len(foot) >= 2:
            ctl, ref = foot[0], foot[1]
            p0 = np.array(ctl.pos, np.float64)
            goal = p0 + np.array([20.0, 0.0, 0.0])
            b = sh.bot[0]
            b.prop, b.flags = ctl.prop, B.BOT_MOVE
            for k in range(3):
                b.move_to[k] = goal[k]
            trace = []
            for i in range(20):
                step(15)
                cur = next((s for s in br.soldiers() if s.prop == ctl.prop), None)
                if cur is None:
                    trace.append(None)
                    continue
                trace.append(round(float(np.linalg.norm(flat(np.array(cur.pos) - goal))), 1))
            out['bot_move'] = {'bot': hex(ctl.prop), 'start_dist': round(float(np.linalg.norm(flat(p0 - goal))), 1),
                               'dist_each_s': trace, 'frames_overridden': b.moved}
            b.flags = 0
            # aim + fire at the local player (the shoot action only runs while the AI is shooting): a bot that has
            # a target now
            shooter = next((s for s in br.soldiers() if (s.flags & B.F_AI) and s.target and (s.flags & B.F_ALIVE)), None)
            if local is not None and shooter is not None:
                b.prop, b.flags = shooter.prop, B.BOT_AIM | B.BOT_FIRE
                for k in range(3):
                    b.aim_at[k] = local.pos[k]
                s0 = b.shot
                step(150)
                out['bot_fire'] = {'frames_overridden': b.shot - s0}
            b.prop = b.flags = 0
    finally:
        env.close()
    print(json.dumps(out, indent=1, default=float), flush=True)


if __name__ == '__main__':
    main(*sys.argv[1:])
