"""Composable string edits: mods declare text changes, the run folder gets one file per string table.

A mod lists its changes in mods/<mod>/string_edits.tsv (written by build.py, or committed when it is fixed text):

    file <TAB> key <TAB> text
    strings_global.bs  STR_SPEECH_MPL_122_CLNTR  Take cover!

`file` is a table in assets/bf/strings_wi_v12/english; `key` is a STR_ID name, 0xHASH or entry index
(tools/bs_strings.py); a key the table lacks is added. Text escapes: \\n \\t \\\\.
setup_run.py collects the rows of every enabled mod in folder order (a later mod wins on the same key,
and the log says so) and writes each edited table once into the overlay. If an enabled mod's disc/
ships a whole table, the rows are applied on top of that one.
"""
import os

from bs_strings import Bs, hash_id, unesc

REL = "assets/bf/strings_wi_v12/english"


def read_table(path):
    rows = []
    for ln in open(path, encoding="utf-8").read().splitlines():
        if not ln.strip() or ln.startswith("#") or ln.startswith("file\t"):
            continue
        c = ln.split("\t")
        if len(c) < 3:
            raise SystemExit(f"{path}: bad row (want file, key, text): {ln!r}")
        rows.append((c[0], c[1], unesc(c[2])))
    return rows


def key_hash(b, key):
    if key.isdigit():
        return b.hashes[int(key)]
    return int(key, 16) if key.lower().startswith("0x") else hash_id(key.encode())


def apply(b, key, text):
    if key.isdigit():
        b.set_text(int(key), text)
    else:
        b.add_text(key, text)


def apply_all(mods, data, extract):
    by_file = {}
    for m in mods:
        if m.on and os.path.isfile(m.string_edits):
            for row in read_table(m.string_edits):
                by_file.setdefault(row[0], []).append((m.folder, row))
    for fn, edits in by_file.items():
        out = os.path.join(extract, "overlay", "files", *REL.split("/"), fn)
        base = out if os.path.isfile(out) else os.path.join(data, "files", *REL.split("/"), fn)
        if base == out:
            print(f"string edits: a mod's disc/ ships {fn}; the edits apply on top of it")
        b = Bs(open(base, "rb").read())
        seen = {}
        for folder, (_, key, text) in edits:
            h = key_hash(b, key)
            if h in seen and seen[h] != folder:
                print(f"string edits: {folder} overrides {seen[h]} on {fn} {key}")
            seen[h] = folder
            apply(b, key, text)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        open(out, "wb").write(b.build())
        print(f"string edits: {fn}: {len(edits)} edits from {len({e[0] for e in edits})} mod(s)")


def _selftest(data):
    src = os.path.join(data, "files", *REL.split("/"), "strings_global.bs")
    b = Bs(open(src, "rb").read())
    n = len(b.hashes)
    apply(b, "STR_SPEECH_MPL_122_CLNTR", "Take cover!")
    apply(b, "STR_TEST_NEW_KEY", "new")
    b2 = Bs(b.build())
    assert b2.text(b2.find("STR_SPEECH_MPL_122_CLNTR")) == "Take cover!"
    assert b2.text(b2.find("STR_TEST_NEW_KEY")) == "new" and len(b2.hashes) == n + 1


if __name__ == "__main__":
    import sys
    _selftest(sys.argv[1])
    print("string_edits self-test ok")
