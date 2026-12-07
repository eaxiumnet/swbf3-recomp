"""Fill the disc's placeholder voice lines with Battlefront II (2005) lines; mute the rest.

    SWBF2_LVL=<BF2 LVL folder> python -I build.py --data <DATA> --out <disc> [--no-mute]

tools/convert/data/vo_fill.tsv lists every placeholder line (`fill` with a BF2 sample and its words, or
`mute`). lvlsnd pulls the BF2 samples out of the user's SOUND/*.LVL; voice_line.py matches each to the
loudness of real lines of the same unit type (the placeholder's own level means nothing), encodes it
like the target and writes the subtitle rows (string_edits.tsv). A target that is not the placeholder
recording on this copy is left alone. Scratch in work/ (git-ignored).
"""
import argparse
import csv
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.join(HERE, "..", "..", "tools", "convert", "scripts")
sys.path.insert(0, SCRIPTS)
import convtools as ct  # noqa: E402
import voice_line as vl  # noqa: E402

TABLE = os.path.join(HERE, "..", "..", "tools", "convert", "data", "vo_fill.tsv")
LEVEL_FROM = {"rep": "clntr", "cis": "drdtr", "all": "rebtr", "imp": "strmp"}   # real lines of these speakers set the level

ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--no-mute", action="store_true", help="leave unmatched placeholders as they are")
a = ap.parse_args()

rows = list(csv.DictReader(open(TABLE, encoding="utf-8"), delimiter="\t", quoting=csv.QUOTE_NONE))
eng = os.path.join(a.data, "files", "assets", "bf", "sound_wi_v6", "english")
placeholder = open(os.path.join(eng, rows[0]["line"] + ".dsp"), "rb").read()


def is_placeholder(line):
    p = os.path.join(eng, line + ".dsp")
    return os.path.isfile(p) and os.path.getsize(p) == len(placeholder) and open(p, "rb").read() == placeholder


work = os.path.join(HERE, "work")
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
fill = [r for r in rows if r["status"] == "fill"]
root = ct.lvl_root("SWBF2_LVL")
lst = os.path.join(work, "only.txt")
open(lst, "w").write("\n".join(sorted({r["bf2_sound"] for r in fill})))
dicts = [x for d in ("SIDE", "CORE.LVL", "COMMON.LVL", "SHELL.LVL", "INGAME.LVL", "MISSION.LVL") for x in ("--dict", ct.find(root, d))]
ct.run(ct.tool("lvlsnd"), "extract", "--out", os.path.join(work, "bf2"), *dicts, "--only-list", lst,
       ct.find(root, "CORE.LVL"), ct.find(root, "SOUND"))
wavs = {}
for d, _, fs in os.walk(os.path.join(work, "bf2")):
    for f in fs:
        if f.endswith(".wav"):
            wavs.setdefault((os.path.basename(d), f[:-4]), os.path.join(d, f))
            wavs.setdefault(("", f[:-4]), os.path.join(d, f))

tmp = tempfile.mkdtemp(dir=work)
levels = {}
for fac, code in LEVEL_FROM.items():
    real = sorted(f[:-4] for f in os.listdir(eng) if f.endswith(f"_{code}.dsp") and not is_placeholder(f[:-4]))[:8]
    levels[fac] = vl.level_of(a.data, real, tmp) if real else None
    print(f"{fac}: level from {len(real)} real {code} lines: {vl.db(levels[fac]):.1f} dBFS" if real else f"{fac}: no real lines")

silent = None
done = {"fill": 0, "mute": 0, "skip": 0}
subs = []
for r in rows:
    if not is_placeholder(r["line"]):
        done["skip"] += 1
        continue
    if r["status"] == "fill":
        wav = wavs.get((r["bf2_bank"], r["bf2_sound"])) or wavs.get(("", r["bf2_sound"]))
        if not wav:
            sys.exit(f"{r['bf2_sound']} not found in the BF2 SOUND LVLs")
        vl.replace(a.data, a.out, r["line"], wav, levels[r["faction"]], tmp=tmp)
        subs += vl.subtitle_rows(a.data, r["line"], r["subtitle"])
        done["fill"] += 1
    elif not a.no_mute:
        if silent is None:   # every placeholder has the same header, so one silent encode serves all
            vl.mute(a.data, work, r["line"], tmp)
            silent = os.path.join(work, "assets", "bf", "sound_wi_v6", "english", r["line"] + ".dsp")
        dst = os.path.join(a.out, "assets", "bf", "sound_wi_v6", "english", r["line"] + ".dsp")
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(silent, dst)
        done["mute"] += 1
vl.write_rows(os.path.join(HERE, "string_edits.tsv"), subs)
print(f"{done['fill']} lines filled, {done['mute']} muted, {done['skip']} not a placeholder on this copy; "
      f"{len(subs)} subtitle rows")
