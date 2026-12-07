"""Apply the .res files of a community pack (a zip the user downloaded) to the game's compiled managers.

Each `.../data/bf/<x>.res` member is merged (3-way, tools/frdres.py) into the user's own decompile of
`embed_wi_v4/data/bf/<x>.war` and compiled; members whose stock .war does not exist are reported and skipped.
"""
import os
import sys

from frdres import EMBED, Rescomp


def res_members(z):
    """{war path under embed_wi_v4: res text} for the members under a `data/bf/` folder."""
    out = {}
    for info in z.infolist():
        parts = info.filename.replace("\\", "/").split("/")
        if info.is_dir() or not parts[-1].endswith(".res") or "data" not in parts:
            continue
        i = len(parts) - 1 - parts[::-1].index("data")
        if parts[i + 1:i + 2] != ["bf"] or " - Copy" in parts[-1]:
            continue
        out["/".join(parts[i:])[:-4] + ".war"] = z.read(info).decode("latin-1")
    return out


def apply(rc, members, out_disc, data, keep=lambda war: True):
    n = 0
    for war, text in sorted(members.items()):
        if not keep(war):
            continue
        if not os.path.isfile(os.path.join(data, "files", *EMBED.split("/"), *war.split("/"))):
            print("skipped (no such file in your game):", war)
            continue
        print("merged", os.path.relpath(rc.merge_pack_res(war, text, out_disc), out_disc))
        n += 1
    return n
