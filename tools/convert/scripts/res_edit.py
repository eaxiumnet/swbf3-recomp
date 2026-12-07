"""Apply field edits to a decompiled SWBF3 manager .res (FrdEmbeddedResDecompiler output).

    py -3 -I res_edit.py IN.res EDITS.tsv OUT.res

EDITS.tsv (from `odf map`): gun <TAB> block <TAB> field <TAB> value [<TAB> source]. For each row,
the instance block headed `<kind> <gun>` (e.g. `default_blaster bfdc15BR`) gets `field = value`
inside its sub-block `block` (e.g. fireInfo): an existing line of that field at that level is
replaced, otherwise the line is added right after the sub-block's opening brace (the instance
then overrides the value its template inherits). Prints every change; fails on a missing gun.
"""
import re
import sys

HEAD = re.compile(r"^(\s*)([A-Za-z_][A-Za-z0-9_]*)\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")


def block_end(lines, open_at):
    """Index of the line holding the brace that closes the one opened at lines[open_at]."""
    depth = 0
    for i in range(open_at, len(lines)):
        depth += lines[i].count("{") - lines[i].count("}")
        if depth == 0:
            return i
    raise ValueError("unbalanced braces")


def find_instance(lines, gun):
    for i, ln in enumerate(lines):
        m = HEAD.match(ln)
        if m and m.group(3) == gun and i + 1 < len(lines) and lines[i + 1].strip() == "{":
            return i + 1, block_end(lines, i + 1), m.group(1)
    return None


def apply(lines, gun, block, field, value):
    inst = find_instance(lines, gun)
    if not inst:
        raise SystemExit(f"{gun}: no instance block in the .res")
    start, end, indent = inst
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
    field_indent = sub_indent + "    "
    pat = re.compile(r"^" + re.escape(field_indent) + re.escape(field) + r"\s*=")
    new = f"{field_indent}{field} = {value}\n"
    for i in range(s0 + 1, s1):
        if pat.match(lines[i]):
            old = lines[i].strip()
            lines[i] = new
            return f"{gun}.{block}: {old}  ->  {new.strip()}"
    lines.insert(s0 + 1, new)
    return f"{gun}.{block}: + {new.strip()} (was inherited)"


def main():
    src, edits, out = sys.argv[1:4]
    lines = open(src, encoding="latin-1").readlines()
    for row in open(edits, encoding="utf-8").read().splitlines()[1:]:
        if not row.strip():
            continue
        gun, block, field, value = row.split("\t")[:4]
        print(apply(lines, gun, block, field, value))
    open(out, "w", encoding="latin-1", newline="").writelines(lines)


main()
