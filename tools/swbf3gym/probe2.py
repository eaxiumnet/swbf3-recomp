"""Phase-2 control check: state setting (teleport, health), turning with the pointer, jump, fire.

    py tools/swbf3gym/probe2.py [name]
Prints one JSON object; every test drives the local player through the bridge directly (no parser).
"""
import json, math, sys, time

import numpy as np

sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[1]))
from swbf3gym import bridge as B, components as K, train_ppo as T  # noqa: E402


def heading_deg(u):
    return math.degrees(math.atan2(u.fwd[2], u.fwd[0]))


def main(name='probe2'):
    env = T.make(name)
    out = {}
    try:
        env.reset(seed=0)
        br = env.br
        a = br.sh.act[0]

        def step(n=1, fb=0.0, lr=0.0, lx=0.0, ly=0.0, buttons=0):
            for _ in range(n):
                a.slot, a.move_fb, a.move_lr, a.look_lr, a.look_ud, a.buttons, a.wii_buttons = B.SLOT_LOCAL, fb, lr, lx, ly, buttons, 0
                env._advance()
            return br.local()

        u = step(5)
        p0 = np.array(u.pos)
        # teleport 8 m along +x (same height + 1 m), then stand and see where the soldier settles
        seq = br.command(B.CMD_TELEPORT, (p0[0] + 8, p0[1] + 1, p0[2]))
        u = step(1)
        res = br.command_result(seq)
        u = step(15)
        p1 = np.array(u.pos)
        out['teleport'] = {'result': res, 'from': p0.round(2).tolist(), 'asked': [round(p0[0] + 8, 2), round(p0[1] + 1, 2), round(p0[2], 2)],
                           'after_1s': p1.round(2).tolist(), 'moved_m': round(float(np.linalg.norm(p1 - p0)), 2)}
        # then walk: does the body follow the new position (physics proxy moved too)?
        u = step(15, fb=1.0)
        out['teleport']['walk_after_m'] = round(float(np.linalg.norm(np.array(u.pos) - p1)), 2)
        # health
        hp0 = (u.hp, u.hp_max)
        seq = br.command(B.CMD_HEALTH, (0.25,))
        u = step(2)
        out['health'] = {'result': br.command_result(seq), 'before': [round(x, 3) for x in hp0], 'after': [round(u.hp, 3), round(u.hp_max, 3)]}
        seq = br.command(B.CMD_HEALTH, (1.0,))
        u = step(2)
        out['health']['restored'] = round(u.hp, 3)
        # turning: the pointer at the right edge, the left edge, the centre
        turns = {}
        for label, lx in [('centre', 0.0), ('right_edge', 1.0), ('left_edge', -1.0), ('right_0.6', 0.6)]:
            h0 = heading_deg(step(3, lx=0.0))
            h1 = heading_deg(step(30, lx=lx))
            turns[label] = round(((h1 - h0 + 540) % 360) - 180, 1)
        out['turn_deg_per_2s'] = turns
        updown = {}
        for label, ly in [('up_edge', -1.0), ('down_edge', 1.0)]:
            f0 = step(3).fwd[1]
            f1 = step(30, ly=ly).fwd[1]
            updown[label] = round(f1 - f0, 3)
        out['pitch_fwd_y_change'] = updown
        step(5)
        # jump: height over the next frames
        y0 = br.local().pos[1]
        ys = [step(1, buttons=B.B_JUMP if i < 2 else 0).pos[1] - y0 for i in range(12)]
        out['jump_dy_max'] = round(max(ys), 2)
        # fire: kills/health of others are noisy; count the game's own fire-button reads that saw 1 (log) and
        # watch the kill counter while firing at the nearest unit for 5 s
        k0 = br.sh.kills
        step(75, buttons=B.B_FIRE)
        out['fire_5s_kills_delta'] = br.sh.kills - k0
        # kill and respawn
        seq = br.command(B.CMD_KILL)
        u = step(10)
        out['kill'] = {'result': br.command_result(seq), 'alive_after': bool(u and (u.flags & B.F_ALIVE)) if u else None}
        t0 = time.monotonic()
        env.reset()
        out['kill']['respawn_wall_s'] = round(time.monotonic() - t0, 2)
        out['kill']['respawned'] = bool(env._local_spawned())
    finally:
        env.close()
    print(json.dumps(out, indent=1, default=float), flush=True)


if __name__ == '__main__':
    main(*sys.argv[1:])
