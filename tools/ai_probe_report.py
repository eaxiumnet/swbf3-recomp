"""Bots moving % / firing % from a SWBF3_AIREC file (S rows: t,p,...,x,y,z,...,label,...,fire).
A bot-second is 'moving' if it moved > 0.5 m horizontally since its previous row (1 s apart)."""
import sys, csv, collections
rows = collections.defaultdict(list)
for r in csv.reader(open(sys.argv[1], errors='replace')):
    if r and r[0] == 'S':
        x, y, z = float(r[6]), float(r[7]), float(r[8])
        if x == x and z == z and (x or y or z) and abs(x) < 5000 and abs(z) < 5000 and len(r) > 16:   # drop nan and the 0,0,0 of a soldier with no body
            rows[r[2]].append((float(r[1]), x, z, r[11], int(r[16])))
t0 = float(sys.argv[2]) if len(sys.argv) > 2 else 0.0   # skip the load/intro: seconds
tot = mov = fire = 0
for p, rs in rows.items():
    for a, b in zip(rs, rs[1:]):
        if b[0] < t0 or b[0] - a[0] > 1.6: continue
        tot += 1
        d = ((b[1]-a[1])**2 + (b[2]-a[2])**2) ** .5
        mov += 0.5 < d < 40   # > 40 m in 1 s is a respawn, not walking
        fire += b[4]
print(f"bot-seconds {tot}, bots {len(rows)}, moving {100*mov/max(tot,1):.1f}%, firing {100*fire/max(tot,1):.1f}%")
