"""SWBF3 sounds replaced by Star Wars Battlefront: Elite Squadron (PSP) sounds from the user's own copy.

    PSP_ES_DIR=<extracted PSP_GAME/USRDIR> FFMPEG=<ffmpeg >= 4> python -I build.py --data <DATA> --out <disc>

mapping.tsv lists source -> SWBF3 target: `sfx:` names are VAG effects in SOUNDS/GMSND.ASR,
`stream:` names are SOUNDS/STREAMS/*.AT3 (ATRAC3+, decoded by ffmpeg); tools/convert/scripts/psp_es.py
reads both. Each is encoded with `dsp encode --like <target>`: the target's rate (resampled, stereo
averaged), loop flag and padding. Scratch in work/ (git-ignored); nothing from either game is committed.
"""
import argparse
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "convert", "scripts"))
import convtools as ct  # noqa: E402
import psp_es  # noqa: E402

SND = "assets/bf/sound_wi_v6"
ap = argparse.ArgumentParser()
ap.add_argument("--data", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--only", default="", help="comma list of source kinds to build (sfx,stream); default both")
a = ap.parse_args()

rows = [ln.split("\t")[:2] for ln in open(os.path.join(HERE, "mapping.tsv"), encoding="utf-8").read().splitlines()
        if ln.strip() and not ln.startswith("#")]
kinds = set(a.only.split(",")) if a.only else {"sfx", "stream"}
rows = [r for r in rows if r[0].split(":")[0] in kinds]
psp_es.usrdir()   # fail early without PSP_ES_DIR
work = os.path.join(HERE, "work")
shutil.rmtree(work, ignore_errors=True)
sfx = psp_es.extract_sfx(work, [r[0][4:] for r in rows if r[0].startswith("sfx:")])
streams = {}
for src, target in rows:
    kind, name = src.split(":", 1)
    if kind == "sfx":
        if name not in sfx:
            sys.exit(f"{name} not found in GMSND.ASR")
        wav = sfx[name]
    else:
        wav = streams.get(name) or streams.setdefault(name, psp_es.decode_stream(work, name))
    ref = os.path.join(a.data, "files", *SND.split("/"), *target.split("/"))
    dst = os.path.join(a.out, *SND.split("/"), *target.split("/"))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    ct.run(ct.tool("dsp"), "encode", wav, dst, "--like", ref)
    print(f"{src} -> {target}")
