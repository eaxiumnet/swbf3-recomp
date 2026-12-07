"""Find a soldier body's position / facing / team among the words SWBF3_RL_LOG dumps (src/swbf3_rl.cpp,
discover_clients: "rl: client ADDR dump N +OFF w0 .. w15").

    py tools/swbf3gym/find_fields.py <run>/log.txt

Position candidates: three floats at OFF..OFF+8, finite, |x|,|z| < 3000, not all zero in every body, that move
between dumps for some bodies by a walking distance (0.2..30 m in 2 s). Facing candidates: three floats with
unit length in every dump. Team candidates: a word with values in {0,1,2,3} that is not constant.
"""
import collections, math, re, struct, sys

RX = re.compile(r'rl: client ([0-9A-F]{8}) dump (\d+) \+([0-9A-F]{3}) ((?:[0-9A-F]{8} ?){16})')


def load(path):
    d = collections.defaultdict(dict)        # (client, dump) -> {off: word}
    for line in open(path, errors='replace'):
        m = RX.search(line)
        if m:
            c, n, off = m.group(1), int(m.group(2)), int(m.group(3), 16)
            for i, w in enumerate(m.group(4).split()):
                d[(c, n)][off + 4 * i] = int(w, 16)
    return d


def f(w):
    return struct.unpack('>f', struct.pack('>I', w))[0]


def main(path):
    d = load(path)
    clients = sorted({c for c, _ in d})
    dumps = sorted({n for _, n in d})
    print(f'{len(clients)} bodies, dumps {dumps}')
    offs = sorted({o for v in d.values() for o in v})
    pos, unit, team = [], [], []
    for o in offs:
        if o + 8 not in offs:
            continue
        ok, moving, nonzero, steps = True, 0, 0, []
        for c in clients:
            vs = [[f(d[(c, n)].get(o + 4 * k, 0)) for k in range(3)] for n in dumps if (c, n) in d]
            for v in vs:
                if not all(math.isfinite(x) for x in v) or abs(v[0]) > 3000 or abs(v[2]) > 3000 or abs(v[1]) > 3000:
                    ok = False
                if any(abs(x) > 1e-3 for x in v):
                    nonzero += 1
            for a, b in zip(vs, vs[1:]):
                dist = math.hypot(b[0] - a[0], b[2] - a[2])
                steps.append(dist)
                moving += 0.2 < dist < 30
        if ok and nonzero >= len(clients) and moving:
            pos.append((moving, o, round(sum(steps) / max(len(steps), 1), 2)))
        # unit vectors
        lens = [math.sqrt(sum(f(d[k].get(o + 4 * i, 0)) ** 2 for i in range(3))) for k in d]
        if lens and all(abs(L - 1) < 0.02 for L in lens):
            unit.append(o)
    for o in offs:
        vals = [d[k].get(o) for k in d if (k[1] == dumps[0])]
        if vals and all(v is not None and v <= 3 for v in vals) and len(set(vals)) > 1:
            team.append((o, collections.Counter(vals)))
    print('position candidates (bodies moving, offset, mean step m):')
    for m, o, s in sorted(pos, reverse=True)[:12]:
        print(f'  +{o:03X} moving {m} mean step {s}  e.g. ' + ', '.join(
            f'{f(d[(clients[i], dumps[0])][o]):.1f},{f(d[(clients[i], dumps[0])][o + 4]):.1f},{f(d[(clients[i], dumps[0])][o + 8]):.1f}'
            for i in range(min(3, len(clients)))))
    print('unit-vector offsets:', ' '.join(f'+{o:03X}' for o in unit[:40]))
    print('small-int fields (team?):', ' '.join(f'+{o:03X}{dict(c)}' for o, c in team[:30]))


if __name__ == '__main__':
    main(sys.argv[1])
