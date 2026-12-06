"""Recompile SWBF3 (Wii, r2.91120a) main.dol to C++ with wiikit.

    py -3.13 tools/recomp_swbf3.py --dol PATH/main.dol --symbols PATH/guest_symbols_r2.91120a.tsv \
        [--out build/recomp] [--mode sized|discover]

--mode sized (default): the symbol table's own sizes are the function
    boundaries (29,630 sized symbols); wiikit adds `unk_` units for any
    non-zero gap and inner entries for branches into a unit.
--mode discover: wiikit's stripped-DOL discovery, with the table's
    addresses only as seeds and names (wiikit's documented path).
--mode hybrid: the sized symbols, each split again where discovery found a
    clean function start inside it (code after a terminator that nothing in
    the symbol reaches and no branch crosses): more entries for indirect calls.

Writes the generated project into --out (never commit it: derived game code)
and build/recomp_stats.json with the counts DESIGN.md quotes.
"""
import argparse
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "third_party"))

from wiikit.dol import Image, Symbol                      # noqa: E402
from wiikit.recomp import __main__ as R                    # noqa: E402
from wiikit.recomp.discover import load_names, symbolise   # noqa: E402

DOL_SHA256 = "3fe0536012da6cc0a3e6da240e1790edff4e5e05e4eb04fa883f0914fd6c9b5e"


def load_sized(path):
    """[(addr, size, name)] from guest_symbols TSV (guest_addr, size, category, name)."""
    out = []
    with open(path, encoding="utf-8") as f:
        head = f.readline().rstrip("\n").split("\t")
        ia, isz, iname = head.index("guest_addr"), head.index("size"), head.index("name")
        for line in f:
            p = line.rstrip("\n").split("\t")
            out.append((int(p[ia], 16), int(p[isz]), p[iname]))
    out.sort()
    return out


def symbolise_sized(img, syms, log=print):
    """Function symbols from the table's sizes, clamped so none overlaps the next."""
    stats = {"table_symbols": len(syms), "outside_text": 0, "clamped_overlaps": 0, "zero_size": 0}
    text = [(s.vaddr, s.vaddr + len(s.data)) for s in img.text_segments()]
    kept = []
    for k, (a, size, name) in enumerate(syms):
        if not any(lo <= a < hi for lo, hi in text):
            stats["outside_text"] += 1
            continue
        if size <= 0:
            stats["zero_size"] += 1
            continue
        nxt = syms[k + 1][0] if k + 1 < len(syms) else None
        if nxt is not None and a + size > nxt:
            stats["clamped_overlaps"] += 1
            size = nxt - a
        kept.append(Symbol(a, size, 1, 2, ".text", name))
    img.symbols.extend(kept)
    img.symbols.sort(key=lambda x: x.addr)
    img._sym_addrs = [x.addr for x in img.symbols]
    img.by_name = {x.name: x for x in img.symbols}
    stats["function_symbols"] = len(kept)
    log(f"sized symbols: {stats}")
    return stats


def load_tables(path):
    """({bctr: (base, count)}, {bctr}) from config/swbf3-jumptables.txt."""
    tables, notables = {}, set()
    if not os.path.exists(path):
        return tables, notables
    for line in open(path, encoding="utf-8"):
        p = line.split("#")[0].split()
        if not p:
            continue
        if p[0] == "notable":
            notables.add(int(p[1], 16))
        else:
            tables[int(p[0], 16)] = (int(p[1], 16), int(p[2]))
    return tables, notables


def install_tables(tables, notables, log=print):
    """Wrap wiikit's Program._resolve_tables: add the hand-given tables (checked:
    every word must point into the bctr's unit) and drop known non-tables
    from the unresolved count."""
    from wiikit.recomp.program import Program
    orig = Program._resolve_tables

    def resolve(self):
        orig(self)
        for bctr, (base, n) in tables.items():
            u = self.unit_at(bctr)
            words = [self.img.u32(base + 4 * k) for k in range(n)]
            if bctr in self.tables:
                continue
            if u is None or not all(w in u and w % 4 == 0 for w in words):
                log(f"  manual table at {bctr:08X}: words do not all point into its unit, skipped")
                continue
            self.tables[bctr] = words
            self.unresolved_tables -= 1
            log(f"  manual table at {bctr:08X}: {n} cases from {base:08X}")
        for bctr in notables:
            if bctr not in self.tables:
                self.unresolved_tables -= 1
                log(f"  {bctr:08X}: not a switch table (indirect tail call)")

    Program._resolve_tables = resolve


def split_by_discovery(img, syms, log=print):
    """Add discovery's unit starts that fall strictly inside a sized symbol."""
    from wiikit.recomp.discover import discover
    import bisect
    units, _inner = discover(img, seeds={a for a, _, _ in syms}, log=log)
    starts = [a for a, _, _ in syms]
    have = set(starts)
    extra = []
    for u, _e in units:
        if u in have:
            continue
        i = bisect.bisect_right(starts, u) - 1
        if i >= 0 and u < syms[i][0] + syms[i][1]:
            extra.append((u, 0, f"fn_{u:08X}"))
    out = sorted(syms + extra)
    # re-size: each symbol ends where it ended, or at the next start inside it
    sized = []
    for k, (a, size, name) in enumerate(out):
        if size == 0:                        # a split: runs to its parent's end
            parent = next(s for s in reversed(sized) if s[1])
            size = parent[0] + parent[1] - a
        sized.append((a, size, name))
    log(f"hybrid: {len(extra)} discovery starts inside sized symbols")
    return sized, len(extra)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dol", required=True)
    ap.add_argument("--symbols", required=True)
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "recomp"))
    ap.add_argument("--mode", choices=("hybrid", "sized", "discover"), default="hybrid")
    ap.add_argument("--hooks", action="append",
                    default=[os.path.join(ROOT, "config", "swbf3-hooks.txt")])
    ap.add_argument("--per-file", type=int, default=8000)
    a = ap.parse_args()

    import hashlib
    with open(a.dol, "rb") as f:
        sha = hashlib.sha256(f.read()).hexdigest()
    if sha != DOL_SHA256:
        print(f"warning: main.dol sha256 {sha} is not r2.91120a's {DOL_SHA256[:8]}...")

    img = Image(a.dol)
    renames = {}
    names_path = os.path.join(ROOT, "config", "swbf3-names.tsv")
    if os.path.exists(names_path):
        for line in open(names_path, encoding="utf-8").read().splitlines()[1:]:
            p = line.split("	")
            if len(p) >= 2 and p[0].strip():
                renames[int(p[0], 16)] = p[1]
    stats = {"mode": a.mode, "dol_sha256": sha}
    if a.mode in ("sized", "hybrid"):
        syms = [(ad, sz, renames.get(ad, n)) for ad, sz, n in load_sized(a.symbols)]
        if a.mode == "hybrid":
            syms, stats["discovery_splits"] = split_by_discovery(img, syms)
        stats.update(symbolise_sized(img, syms))
    else:
        symbolise(img, load_names(a.symbols))

    lines = []
    install_tables(*load_tables(os.path.join(ROOT, "config", "swbf3-jumptables.txt")),
                   log=lambda s: (print(s), lines.append(s)))

    def log(s):
        print(s)
        lines.append(s)

    hooks = [os.path.join(R.RUNTIME, "hooks.txt")] + [h for h in a.hooks if os.path.exists(h)]
    R.generate(img, a.out, a.per_file, True, hooks, (), log=log)

    report = open(os.path.join(a.out, "report.txt"), encoding="utf-8").read()
    for key, rx in (("units", r"units\s+(\d+) \((\d+) gaps\)"),
                    ("entries", r"entries\s+(\d+) \((\d+) inside"),
                    ("instructions", r"instructions\s+(\d+)"),
                    ("switch_tables", r"switch tables\s+(\d+) resolved, (\d+) unresolved"),
                    ("bad_targets", r"bad targets\s+(\d+)"),
                    ("hooks", r"hooks\s+(\d+) functions"),
                    ("files", r"files\s+(\d+)")):
        m = re.search(rx, report)
        if m:
            stats[key] = [int(x) for x in m.groups()] if len(m.groups()) > 1 else int(m.group(1))
    stats["unresolved_switch_tables"] = [l.strip() for l in lines if "unresolved switch" in l]
    stats["missing_hook_names"] = sorted(l.split("no symbol ")[1] for l in lines if "no symbol" in l)
    # every ppc_unimplemented the generated code can reach, by reason
    reasons = {}
    for fn in os.listdir(a.out):
        if fn.startswith("recomp_") and fn.endswith(".cpp"):
            for m in re.finditer(r'ppc_unimplemented\(c, 0x[0-9A-F]+u, "([^"]+)"\)',
                                 open(os.path.join(a.out, fn), encoding="utf-8").read()):
                reasons[m.group(1)] = reasons.get(m.group(1), 0) + 1
    stats["unimplemented_sites"] = reasons
    with open(os.path.join(os.path.dirname(a.out), f"recomp_stats_{a.mode}.json"), "w") as f:
        json.dump(stats, f, indent=1)
    print(json.dumps({k: v for k, v in stats.items() if k != "missing_hook_names"}, indent=1))


if __name__ == "__main__":
    main()
