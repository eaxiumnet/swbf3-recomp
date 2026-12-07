"""Composable .res edits: mods declare field edits, the run folder gets one compiled file per manager.

A mod's build.py writes mods/<mod>/res_edits.tsv (git-ignored, made from the user's data), one edit per row:

    war <TAB> instance <TAB> block <TAB> field <TAB> value [<TAB> note]
    data/bf/mgrsetup/guninfomgr.war  bfdc15BR  fireInfo  bulletDamage  0.32f  BF2 rifle

`war` is the manager's path under assets/bf/embed_wi_v4. setup_run.py collects the edits of every
enabled mod in folder order, decompiles each manager once (rcases' tool, FRD_RESCOMP), applies them
(a later mod wins on the same field), compiles once into the overlay, and decompiles the result
again: the run fails unless only the edited fields changed. So mods that edit the same file stack.
If an enabled mod's disc/ ships the whole compiled file, the edits are applied on top of that file.

The instance block headed `<kind> <instance>` gets `field = value` inside its sub-block `block`
(`.` = the instance block itself): an existing line of that field at that level is replaced,
otherwise the line is added after the opening brace and overrides the inherited template value.
"""
import difflib
import os
import re
import shutil
import subprocess

HEAD = re.compile(r"^(\s*)([A-Za-z_][A-Za-z0-9_]*)\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")
EMBED = "assets/bf/embed_wi_v4"


def block_end(lines, open_at):
    depth = 0
    for i in range(open_at, len(lines)):
        depth += lines[i].count("{") - lines[i].count("}")
        if depth == 0:
            return i
    raise ValueError("unbalanced braces")


def apply_edit(lines, inst, block, field, value):
    """Edit `lines` (a decompiled .res) in place; returns a one-line description."""
    hit = None
    for i, ln in enumerate(lines):
        m = HEAD.match(ln)
        if m and m.group(3) == inst and i + 1 < len(lines) and lines[i + 1].strip() == "{":
            hit = (i + 1, block_end(lines, i + 1), m.group(1))
            break
    if not hit:
        raise SystemExit(f"res edit: no instance block `{inst}`")
    start, end, indent = hit
    if block in (".", ""):
        s0, s1, sub_indent = start, end, indent
    else:
        sub_indent = indent + "    "
        sub = None
        for i in range(start + 1, end):
            if lines[i].rstrip() == sub_indent + block and lines[i + 1].strip() == "{":
                sub = (i + 1, block_end(lines, i + 1))
                break
        if sub is None:   # no such sub-block yet: add one before the instance's closing brace
            lines[end:end] = [f"{sub_indent}{block}\n", f"{sub_indent}{{\n", f"{sub_indent}}}\n"]
            sub = (end + 1, end + 2)
        s0, s1 = sub
    fi = sub_indent + "    "
    pat = re.compile(r"^" + re.escape(fi) + re.escape(field) + r"\s*=")
    new = f"{fi}{field} = {value}\n"
    for i in range(s0 + 1, s1):
        if pat.match(lines[i]):
            old = lines[i].strip()
            lines[i] = new
            return f"{inst}.{block}: {old} -> {new.strip()}"
    lines.insert(s0 + 1, new)
    return f"{inst}.{block}: + {new.strip()}"


def read_table(path):
    rows = []
    for ln in open(path, encoding="utf-8").read().splitlines():
        if not ln.strip() or ln.startswith("#") or ln.startswith("war\t"):
            continue
        c = ln.split("\t")
        if len(c) < 5:
            raise SystemExit(f"{path}: bad row (want war, instance, block, field, value): {ln!r}")
        rows.append(tuple(c[:5]))
    return rows


def changed_lines(a, b):
    return [d for d in difflib.unified_diff(a, b, n=0) if d[:1] in "+-" and not d.startswith(("+++", "---"))]


def apply_all(mods, data, extract):
    """Apply every enabled mod's res_edits.tsv; compiled managers go to EXTRACT/overlay/files."""
    by_war = {}
    for m in mods:
        if m.on and os.path.isfile(m.edits):
            for row in read_table(m.edits):
                by_war.setdefault(row[0], []).append((m.folder, row))
    if not by_war:
        return
    import sys
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from frdres import Rescomp
    work = os.path.join(os.path.dirname(os.path.abspath(extract)), "res_work")
    rc = Rescomp(data, work)
    overlay = os.path.join(extract, "overlay", "files")
    for war, edits in by_war.items():
        res = rc.decompile(war)
        shipped = os.path.join(overlay, *EMBED.split("/"), *war.split("/"))
        if os.path.exists(shipped):   # a mod's disc/ replaced the whole file: edit that one
            print(f"res edits: a mod's disc/ replaces {war}; the edits apply on top of it")
            shutil.copy(shipped, os.path.join(work, "in", *war.split("/")))
            rc._run([rc.decomp, "-t", "in/data/bf/templates.war", "-i", "in", "-o", "dec", war])
        orig = open(res, encoding="latin-1").readlines()
        lines = list(orig)
        seen = {}
        for folder, (_, inst, block, field, value) in edits:
            key = (inst, block, field)
            if key in seen and seen[key] != folder:
                print(f"res edits: {folder} overrides {seen[key]} on {inst}.{block}.{field}")
            seen[key] = folder
            print(f"  {folder}: {apply_edit(lines, inst, block, field, value)}")
        new = res + ".new"
        open(new, "w", encoding="latin-1", newline="").writelines(lines)
        out = rc.compile(war, new, overlay)
        # check: decompile what we compiled; only the edited fields may differ from the shipped file
        chk = os.path.join(work, "check")
        dst = os.path.join(chk, "in", *war.split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy(out, dst)
        shutil.copytree(os.path.join(work, "in", "data", "bf"), os.path.join(chk, "in", "data", "bf"),
                        dirs_exist_ok=True, ignore=shutil.ignore_patterns("mgrsetup"))
        subprocess.check_call([rc.decomp, "-t", "in/data/bf/templates.war", "-i", "in", "-o", "dec", war], cwd=chk,
                              stdout=subprocess.DEVNULL)
        back = open(os.path.join(chk, "dec", *war[:-4].split("/")) + ".res", encoding="latin-1").readlines()
        fields = {e[1][3] for e in edits}
        diff = changed_lines(orig, back)
        bad = [d for d in diff if not any(re.match(r"[+-]\s*" + re.escape(f) + r"\s*=", d) for f in fields)]
        print(f"res edits: {war}: {len(edits)} edits from {len({e[0] for e in edits})} mod(s), "
              f"{len(diff)} changed lines after the compile round trip, {len(bad)} outside the edited fields")
        if bad:
            raise SystemExit("res edits: unexpected changes:\n" + "".join(bad[:20]))
        shutil.rmtree(chk, ignore_errors=True)


def _selftest():
    src = ["default_blaster gunA\n", "{\n", "    fireInfo\n", "    {\n", "        clipSize = 30\n", "    }\n", "}\n",
           "default_blaster gunB\n", "{\n", "    animmap = \"x\"\n", "}\n"]
    ln = list(src)
    apply_edit(ln, "gunA", "fireInfo", "clipSize", "50")
    apply_edit(ln, "gunA", "fireInfo", "bulletSpeed", "160f")
    apply_edit(ln, "gunB", "fireInfo", "clipSize", "40")
    apply_edit(ln, "gunB", ".", "animmap", "\"y\"")
    assert ln[4] == "        bulletSpeed = 160f\n" and ln[5] == "        clipSize = 50\n", ln
    assert "    animmap = \"y\"\n" in ln and "        clipSize = 40\n" in ln, ln
    assert ln.count("    fireInfo\n") == 2


if __name__ == "__main__":
    _selftest()
    print("res_edits self-test ok")
