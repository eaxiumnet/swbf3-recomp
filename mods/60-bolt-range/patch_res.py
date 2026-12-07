"""Raise the bolt lifetime of vehicle/turret guns so their bolts reach MIN_RANGE metres.

Many vehicle and turret bolts of the shipped data expire after 56-300 m (reach = bulletSpeed x bulletExpireTime,
either value possibly inherited from the templates), so they vanish mid-air. Infantry guns (default_* templates)
are left alone. Only bulletExpireTime lines change.
usage: python -I patch_res.py <templates.res> <decompiled guninfomgr.res> <out .res> [range in metres, default 400]
"""
import math, re, sys

MIN_RANGE = 400.0   # metres; build.py passes --range
HEAD = re.compile(r'^(\s*)([A-Za-z_][A-Za-z0-9_]*)\s+([A-Za-z_][A-Za-z0-9_]*)\s*$')
TPL = re.compile(r'^template\s+([A-Za-z0-9_]+)\s*(?::\s*([A-Za-z0-9_]+))?')
FIELD = re.compile(r'^(\s*)(bulletSpeed|bulletExpireTime)\s*=\s*(-?[0-9.]+)f?\s*(//.*)?$')


def parent_values(text):
    """template name -> {'parent': p, 'bulletSpeed': v, 'bulletExpireTime': v} (own values only)."""
    tpl, cur = {}, None
    for ln in text.splitlines():
        m = TPL.match(ln)
        if m:
            cur = tpl.setdefault(m.group(1), {'parent': m.group(2)})
            continue
        m = FIELD.match(ln)
        if m and cur is not None and m.group(2) not in cur:
            cur[m.group(2)] = float(m.group(3))
    return tpl


def inherited(tpl, kind, field):
    seen = set()
    while kind and kind in tpl and kind not in seen:
        seen.add(kind)
        if field in tpl[kind]:
            return tpl[kind][field]
        kind = tpl[kind]['parent']
    return None


def patch(lines, tpl):
    """Blocks are 'kind name' heads; values set in the block override the kind's inherited ones."""
    out, changes, blocks = [], [], []
    for ln in lines:
        m = HEAD.match(ln)
        if m and (m.group(2) in tpl or m.group(2).startswith('gunInfo')):
            blocks.append({'kind': m.group(2), 'name': m.group(3), 'speed_at': None, 'exp_at': None})
        m = FIELD.match(ln)
        if m and blocks:
            b = blocks[-1]
            key = 'speed_at' if m.group(2) == 'bulletSpeed' else 'exp_at'
            if b[key] is None:
                b[key] = len(out)
        out.append(ln)
    inserts = []
    for b in blocks:
        if b['kind'].startswith('default_'):
            continue
        sp = float(FIELD.match(out[b['speed_at']]).group(3)) if b['speed_at'] is not None else inherited(tpl, b['kind'], 'bulletSpeed')
        ex = float(FIELD.match(out[b['exp_at']]).group(3)) if b['exp_at'] is not None else inherited(tpl, b['kind'], 'bulletExpireTime')
        if not sp or not ex or sp < 20 or sp * ex >= MIN_RANGE:
            continue  # unknown, a non-bolt (lobbed/beam) weapon, or already long enough
        if b['exp_at'] is None and b['speed_at'] is None:
            continue  # nothing of its own to anchor an edit on; covered by the template note below
        nt = math.ceil(MIN_RANGE / sp * 100) / 100
        if b['exp_at'] is not None:
            ind = FIELD.match(out[b['exp_at']]).group(1)
            out[b['exp_at']] = f'{ind}bulletExpireTime = {nt:g}f\n'
        else:
            ind = FIELD.match(out[b['speed_at']]).group(1)
            inserts.append((b['speed_at'] + 1, f'{ind}bulletExpireTime = {nt:g}f\n'))
        changes.append((b['name'], sp, ex, nt))
    for at, ln in sorted(inserts, reverse=True):
        out.insert(at, ln)
    return out, changes


def _selftest():
    tpl = parent_values('template gunInfoCore\n{\n}\ntemplate gunInfo_turret : gunInfoCore\n{\nbulletSpeed = 135.0f\n'
                        'bulletExpireTime = 1.f\n}\ntemplate default_pistol : gunInfoCore\n{\n}\n')
    src = ['gunInfo_turret chainTur\n', '{\n', 'bulletSpeed = 400f\n', 'bulletExpireTime = 0.5f\n', '}\n',
           'gunInfo_turret slow\n', '{\n', 'bulletExpireTime = 2f\n', '}\n',
           'gunInfo_turret fast\n', '{\n', 'bulletSpeed = 200f\n', '}\n',
           'default_pistol p\n', '{\n', 'bulletSpeed = 1000f\n', 'bulletExpireTime = 0.3f\n', '}\n']
    out, ch = patch(src, tpl)
    assert ch == [('chainTur', 400.0, 0.5, 1.0), ('slow', 135.0, 2.0, 2.97), ('fast', 200.0, 1.0, 2.0)], ch
    assert out[3] == 'bulletExpireTime = 1f\n' and out[7] == 'bulletExpireTime = 2.97f\n'
    assert out[12] == 'bulletExpireTime = 2f\n' and out[-2] == src[-2], out


if __name__ == '__main__':
    _selftest()
    if len(sys.argv) > 4:
        MIN_RANGE = float(sys.argv[4])
    tpl = parent_values(open(sys.argv[1], encoding='latin-1').read())
    lines = open(sys.argv[2], encoding='latin-1').readlines()
    out, changes = patch(lines, tpl)
    open(sys.argv[3], 'w', encoding='latin-1', newline='').writelines(out)
    for n, s, t, nt in changes:
        print(f'{n}: {s:g} m/s x {t:g} s = {s*t:g} m -> {nt:g} s = {s*nt:g} m')
    print(len(changes), 'guns changed')
