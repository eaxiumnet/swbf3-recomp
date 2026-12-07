#!/usr/bin/env python
"""SWBF3 (Wii-data) strings_*.bs reader/writer. Format: see research/bs_strings.md.

  bs_strings.py dump  FILE.bs [-o out.tsv]          index, hash, id, text, speaker, sound, flags
  bs_strings.py set   FILE.bs KEY "new text" -o OUT.bs   KEY = index | STR_ID | 0xHASH
  bs_strings.py build FILE.bs EDITED.tsv -o OUT.bs  apply text changes of an edited dump
  bs_strings.py retag FILE.bs TAGS.tsv -o OUT.bs    replace [tag] with text in every string (TAGS.tsv: tag<TAB>text)
  bs_strings.py selftest DIR                        parse->build == original for every *.bs in DIR
"""
import argparse, os, struct, sys


def hash_id(name: bytes) -> int:  # CDictionary hash, thunk_dictHash_803BC7D4 (verified vs keystrings)
    u = 0
    for c in name:
        u = ((u + c) * 0x401) & 0xFFFFFFFF
        u ^= u >> 6
    u = (u * 9) & 0xFFFFFFFF
    u ^= u >> 11
    return (u * 0x8001) & 0xFFFFFFFF


class Bs:
    def __init__(self, data: bytes):
        n = struct.unpack_from(">I", data)[0]
        self.hashes = list(struct.unpack_from(f">{n}I", data, 4))
        eo = 4 + 4 * n
        # entry = [text_off, speaker_id_off, sound_off, flags]; offsets relative to pool start
        self.ents = [list(struct.unpack_from(">4I", data, eo + 16 * i)) for i in range(n)]
        self.pool = bytearray(data[eo + 16 * n:])
        assert self.hashes == sorted(self.hashes)

    def build(self) -> bytes:
        n = len(self.hashes)
        out = struct.pack(f">I{n}I", n, *self.hashes)
        for e in self.ents:
            out += struct.pack(">4I", *e)
        return out + bytes(self.pool)

    def cstr(self, off: int) -> bytes:
        return bytes(self.pool[off:self.pool.index(0, off)])

    def text(self, i: int) -> str:
        return self.cstr(self.ents[i][0]).decode("utf-8")

    def set_text(self, i: int, s: str):
        # shortcut: old text stays orphaned in the pool (it may be shared); fine for a few edits
        self.ents[i][0] = len(self.pool)
        self.pool += s.encode("utf-8") + b"\0"

    def add_text(self, key: str, s: str):
        """Add a string (or replace its text if the key exists): the hash table stays sorted."""
        import bisect
        h = int(key, 16) if key.lower().startswith("0x") else hash_id(key.encode())
        if h in self.hashes:
            return self.set_text(self.hashes.index(h), s)
        empty = next((e[1] for e in self.ents if self.cstr(e[1]) == b"" and self.cstr(e[2]) == b"" and e[1] == e[2]), None)
        if empty is None:
            empty = len(self.pool)
            self.pool += b"\0"
        i = bisect.bisect(self.hashes, h)
        self.hashes.insert(i, h)
        self.ents.insert(i, [len(self.pool), empty, empty, 0])
        self.pool += s.encode("utf-8") + b"\0"

    def find(self, key: str) -> int:
        if key.isdigit():
            return int(key)
        h = int(key, 16) if key.lower().startswith("0x") else hash_id(key.encode())
        i = self.hashes.index(h)
        return i


def load_ids(path):
    """hash -> id name, from keystrings_global.bs next to the file (same dir), else {}."""
    p = os.path.join(os.path.dirname(os.path.abspath(path)), "keystrings_global.bs")
    if not os.path.exists(p):
        return {}
    k = open(p, "rb").read()
    return {hash_id(x): x.decode() for x in k[5:].split(b"\0") if x}


def esc(s):
    return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n").replace("\r", "\\r")


def unesc(s):
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\":
            i += 1
            out.append({"t": "\t", "n": "\n", "r": "\r", "\\": "\\"}[s[i]])
        else:
            out.append(s[i])
        i += 1
    return "".join(out)


def dump(path):
    b, ids = Bs(open(path, "rb").read()), None
    ids = load_ids(path)
    yield "index\thash\tid\ttext\tspeaker\tsound\tflags"
    for i, (h, e) in enumerate(zip(b.hashes, b.ents)):
        yield "\t".join([str(i), f"0x{h:08x}", ids.get(h, ""), esc(b.text(i)),
                         b.cstr(e[1]).decode("latin-1"), b.cstr(e[2]).decode("latin-1"), str(e[3])])


def apply_tsv(b, lines):
    for ln in lines[1:]:
        if not ln.strip("\r\n"):
            continue
        f = ln.rstrip("\r\n").split("\t")
        i = int(f[0])
        assert b.hashes[i] == int(f[1], 16), f"row {i}: hash mismatch (dump from a different file?)"
        t = unesc(f[3])
        if t != b.text(i):
            b.set_text(i, t)


def retag(b, pairs):
    """Replace each '[tag]' with its text in every string; returns the number of strings changed."""
    n = 0
    for i in range(len(b.hashes)):
        t = old = b.text(i)
        for tag, txt in pairs:
            t = t.replace(f"[{tag}]", txt)
        if t != old:
            b.set_text(i, t)
            n += 1
    return n


def selftest(d):
    for fn in sorted(os.listdir(d)):
        if not fn.endswith(".bs") or fn.startswith("keystrings"):
            continue
        raw = open(os.path.join(d, fn), "rb").read()
        b = Bs(raw)
        assert b.build() == raw, fn
        for i in range(len(b.hashes)):  # every offset must land in the pool and be terminated
            b.text(i)
        print("ok", fn, len(b.hashes))
    b = Bs(open(os.path.join(d, "strings_global.bs"), "rb").read())
    i = b.find("STR_SHIPPROMPT_BAILOUT")
    b.set_text(i, "Hold [vehicleBail] to Bail")
    b2 = Bs(b.build())
    assert b2.text(i) == "Hold [vehicleBail] to Bail" and b2.text(i + 1) == b.text(i + 1)
    assert retag(b2, [("vehicleBail", "'Space'")]) >= 1 and Bs(b2.build()).text(i) == "Hold 'Space' to Bail"
    print("selftest passed")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["dump", "set", "build", "retag", "selftest"])
    ap.add_argument("file")
    ap.add_argument("arg", nargs="*")
    ap.add_argument("-o")
    a = ap.parse_args()
    if a.cmd == "selftest":
        return selftest(a.file)
    b = Bs(open(a.file, "rb").read())
    if a.cmd == "dump":
        txt = "\n".join(dump(a.file)) + "\n"
        (open(a.o, "w", encoding="utf-8", newline="") if a.o else sys.stdout).write(txt)
        return
    if a.cmd == "set":
        b.set_text(b.find(a.arg[0]), a.arg[1])
    elif a.cmd == "retag":
        pairs = [ln.rstrip("\r\n").split("\t")[:2] for ln in open(a.arg[0], encoding="utf-8")
                 if ln.strip() and not ln.startswith("#")]
        print(f"{os.path.basename(a.file)}: {retag(b, pairs)} string(s) retagged")
    else:
        apply_tsv(b, open(a.arg[0], encoding="utf-8", newline="").read().split("\n"))
    assert a.o and os.path.abspath(a.o) != os.path.abspath(a.file), "-o OUT required (never overwrite input)"
    os.makedirs(os.path.dirname(os.path.abspath(a.o)), exist_ok=True)
    open(a.o, "wb").write(b.build())


if __name__ == "__main__":
    main()
