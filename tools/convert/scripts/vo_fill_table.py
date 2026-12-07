"""Make tools/convert/data/vo_fill.tsv: which placeholder voice lines a Battlefront II (2005) line can fill.

    py -3 -I vo_fill_table.py inventory --data <DATA> -o inventory.tsv
        every placeholder line (byte-identical to the shared "blank placeholder" recording) with its
        string id, speaker and subtitle; local output, not committed (it holds the game's text)
    py -3 vo_fill_table.py transcribe <BF2 WAV folder from `lvlsnd extract`> -o bf2_transcripts.tsv [--jobs 6]
        speech-to-text of BF2's rep/cis/all/imp unit voice banks (needs `pip install faster-whisper`;
        model small.en, downloaded on first use)
    py -3 -I vo_fill_table.py match inventory.tsv bf2_transcripts.tsv -o vo_fill.tsv

Matching, per line:
  * only generic unit speakers have a BF2 voice of the same kind (FACTION: clone -> BF2 rep, battle droid
    -> cis, rebel soldiers -> all, stormtroopers / imperial officers / dark troopers -> imp); story
    characters, heroes, the female rebel and the rest stay `mute` (candidates for consented TTS later);
  * text: word-sequence similarity of the subtitle and the BF2 transcript >= 0.85, or the BF2 words are
    a subset of the subtitle's covering at least half of it (`subset`, 0.80);
  * meaning class (`category:*`, 0.70) for short generic lines: both texts in the same class (CATS), and the
    BF2 line says nothing beyond the class's own words (so no "Stormtrooper!" for a clone spotting droids);
  * REJECT: pairs read and turned down in review. Among equals the closer wording wins, then the less used BF2 line.
The subtitle of a filled line becomes the BF2 words (sentence case). Only filled rows carry text.
"""
import argparse
import collections
import csv
import difflib
import os
import re
import sys

FACTION = {
    "REPCLONETROOPER": "rep", "CLONE": "rep", "CLONE_LEADER": "rep", "CLONES": "rep", "CLONESKYTROOPER": "rep",
    "BATTLEDROID": "cis",
    "REBELLEAD": "all", "REBEL": "all", "REBEL2": "all", "REBSOLDIER": "all", "REBSOLDIER2": "all",
    "REBSOLDIER4": "all", "REBSOLDER": "all", "REBSOLDER2": "all", "REBSOLDER3": "all",
    "STORMTROOPER": "imp", "STORMTROOPER_LEADER": "imp", "IMP_OFF_LEADER": "imp", "DARKTROOPER": "imp", "IMPPILOT": "imp"}
CATS = [  # meaning classes (anchored ones only take short, generic lines)
    ("grenade", r"\b(grenade|take cover|get down|dive|thermal detonator)\b|^(find (some )?cover|get cover)$"),
    ("ack", r"^(affirmative|yes sir|right away( sir)?|on my way|on our way|be right there|roger( that)?( sir)?|copy( that)?( sir)?"
            r"|i copy( sir)?|understood|order confirmed|right behind you( sir)?|right with you|following( your lead)?|lead the way"
            r"|got it( sir)?|you got it|on it( sir)?|i m on it|will do|can do|right( sir)?|yes|i m with you|your orders|acknowledged)$"),
    ("ready", r"^(ready( sir| for action| to roll)?|always ready( sir)?|fire team ready|in position|standing by|ready and waiting"
              r"|get ready|be ready|weapons ready|lock and load|reporting in)$"),
    ("advance", r"^((squad )?(move out|advance|advancing)|(let s )?move( out| it)?|moving( out)?|heading out( sir)?|ok moving out"
                r"|forward|keep moving|keep going|after me|follow me|let s go|ok let s go|here we go|we re going in|under way|c mon"
                r"|come on|go( go)*|push forward|move up)$"),
    ("spotted", r"^((enemy|enemies|hostiles?|targets?) (sighted|spotted|contact|ahead|in range|in sight)|enemy forces( ahead)?|enemies"
                r"|hostiles|we ve got hostiles|here they come|contact|incoming( enemies)?|there|over there|right there( sir)?|down there"
                r"|they re here|there they are|i see (em|them)|we ve spotted them"
                r"|(cis|droids?|rebels?|imperials?|stormtroopers?|clones?)( forces)?( spotted| sighted| incoming| closing in| in range| ahead)?"
                r"|incoming (cis|droids?|rebels?|imperials?|clones?)( forces)?|here come the (cis|droids?|rebels?|imperials?|clones?)"
                r"|look (droids|rebels|clones)|enemy sighted|look out|watch out|heads up)$"),
    ("attack", r"^((open )?fire|firing|engage|engaging( enemy)?|get (em|them)|let s get (em|them)|blast (em|them)|take (em|them) down"
               r"|hit (em|them) hard|stay on (em|them)|take that|take this|attack|charge|cut (em|them) down)$"),
    ("covered", r"^(i ve got you covered|i got you covered|got you covered|covering you|i ll cover you)$"),
    ("pain", r"^(a+r+g+h*|u+g+h*|a+h+|o+w+|oof|i m hit)$"),
    ("kill", r"^(another one down|got (him|one)|enemy down|boom|target (down|destroyed)|he s down|one less|enemy (down|destroyed)"
             r"|and stay down|got em)$"),
    ("friendlyfire", r"(friendly fire|watch (where you re shooting|your fire)|hold your fire|i m on your side)"),
    ("headshot", r"head ?shot|nice shot|good shot"),
    ("on_tail", r"on (your|my|our) (tail|six)"),
]
FILLER = {"hey", "sir", "the", "a", "now", "it", "quick", "quickly", "men", "squad", "come", "on", "all", "right"}
NOUNS = {"ci", "droid", "rebel", "imperial", "stormtrooper", "clone"}   # who is spotted: never taken from the BF2 line
REJECT = {  # reviewed and turned down: meaning lost or a transcription error
    "l06x_200_rebtr2", "l08x_228_rebtr", "l09x_223_rebtr", "mpl_320_clntr", "l00x_963_clntr"}
BANKS = [f"{f}_unit_vo_{s}" for f in ("rep", "cis", "all", "imp") for s in ("slow", "quick")]


def norm(s):
    return re.sub(r"\s+", " ", re.sub(r"[^a-z0-9 ]", " ", s.lower().replace("'", " "))).strip()


def stem(w):
    return w[:-1] if len(w) > 3 and w.endswith("s") else w


def words(s):
    return [stem(w) for w in norm(s).split()]


CATWORDS = {c: ({stem(w) for w in re.findall(r"[a-z]+", p)} - NOUNS) | FILLER for c, p in CATS}


def cat(s, strict=False):
    c = next((c for c, p in CATS if re.search(p, norm(s))), None)
    if c and strict and not set(words(s)) <= CATWORDS[c]:
        return None
    return c


def sentence_case(t):
    if t.upper() != t:
        return t
    t = re.sub(r"(^|[.!?]\s+)([a-z])", lambda m: m.group(1) + m.group(2).upper(), t.lower())
    return re.sub(r"\bi\b", "I", t)


def inventory(data, out):
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    from bs_strings import Bs, load_ids
    eng = os.path.join(data, "files", "assets", "bf", "sound_wi_v6", "english")
    names = sorted(os.listdir(eng))
    sizes = collections.Counter(os.path.getsize(os.path.join(eng, f)) for f in names)
    blobs = collections.Counter()
    for f in names:   # the placeholder: the most common byte-identical file
        if sizes[os.path.getsize(os.path.join(eng, f))] > 100:
            blobs[open(os.path.join(eng, f), "rb").read()] += 1
    ph_blob, n = blobs.most_common(1)[0]
    ph = [f[:-4] for f in names if os.path.getsize(os.path.join(eng, f)) == len(ph_blob)
          and open(os.path.join(eng, f), "rb").read() == ph_blob]
    sdir = os.path.join(data, "files", "assets", "bf", "strings_wi_v12", "english")
    ids, by_sound = load_ids(os.path.join(sdir, "strings_global.bs")), {}
    for fn in sorted(os.listdir(sdir)):
        if fn.startswith("strings_") and fn.endswith(".bs"):
            b = Bs(open(os.path.join(sdir, fn), "rb").read())
            for i, (h, e) in enumerate(zip(b.hashes, b.ents)):
                by_sound.setdefault(b.cstr(e[2]).decode("latin-1").lower(), (ids.get(h, f"0x{h:08x}"),
                                    b.cstr(e[1]).decode("latin-1"), b.text(i)))
    with open(out, "w", encoding="utf-8") as f:
        f.write("line\tstring_id\tspeaker\ttext\n")
        for p in ph:
            sid, sp, text = by_sound.get(p.lower(), ("", "", ""))
            f.write("\t".join([p, sid, sp, " ".join(text.split())]) + "\n")
    print(f"{len(ph)} placeholder lines of {len(names)} -> {out}")


def transcribe(root, out, jobs):
    from concurrent.futures import ProcessPoolExecutor
    rows = [r for r in csv.DictReader(open(os.path.join(root, "index.tsv"), encoding="utf-8"), delimiter="\t")
            if r["bank"] in BANKS]
    done = {ln.split("\t")[3] for ln in open(out, encoding="utf-8")} if os.path.exists(out) else set()
    todo = [(root, r) for r in rows if r["file"] not in done]
    print(len(rows), "clips,", len(todo), "to do", flush=True)
    with open(out, "a", encoding="utf-8") as f, ProcessPoolExecutor(jobs, initializer=_init) as ex:
        for i, res in enumerate(ex.map(_hear, todo, chunksize=8)):
            f.write("\t".join(res) + "\n")
            f.flush()


_M = None


def _init():
    global _M
    from faster_whisper import WhisperModel
    _M = WhisperModel("small.en", device="cpu", compute_type="int8", cpu_threads=2)


def _hear(job):
    root, r = job
    segs, _ = _M.transcribe(os.path.join(root, r["file"]), language="en", beam_size=5)
    return r["bank"], r["name"], r["seconds"], r["file"], " ".join(s.text.strip() for s in segs)


def match(inv, trans, out):
    bf2 = collections.defaultdict(list)
    for bank, name, _secs, file, text in csv.reader(open(trans, encoding="utf-8"), delimiter="\t", quoting=csv.QUOTE_NONE):
        if len(norm(text)) >= 2:
            bf2[bank[:3]].append(dict(bank=bank, name=name, file=file, text=text.strip(), w=words(text),
                                      cat=cat(text, strict=True)))
    use = collections.Counter()
    rows = []
    for r in csv.DictReader(open(inv, encoding="utf-8"), delimiter="\t", quoting=csv.QUOTE_NONE):
        sp = r["speaker"].replace("STR_CHRNAME_", "")
        fac, t = FACTION.get(sp), r["text"].strip()
        row = dict(line=r["line"], faction=fac or "", speaker=sp, string_id=r["string_id"], status="mute")
        if not fac or not t or r["line"] in REJECT:
            rows.append(dict(row, method="no_bf2_voice" if not fac else "rejected" if t else "no_text", confidence="0"))
            continue
        c, wn = cat(t), words(t)
        best = []
        for b in bf2[fac]:
            raw = s = difflib.SequenceMatcher(None, wn, b["w"]).ratio()
            m = "text"
            if s < 0.85:   # partial: only when the BF2 line says nothing the SWBF3 line does not
                ok = len(b["w"]) >= 2 and set(b["w"]) <= set(wn) and len(set(b["w"])) >= 0.5 * len(set(wn))
                s, m = (0.8, "subset") if ok else (min(s, 0.5), "text")
            if c and b["cat"] == c and s < 0.7 and len(wn) <= 6:
                s, m = 0.7, "category:" + c
            best.append((s, raw, -use[b["file"]], m, b))
        best.sort(key=lambda x: x[:3], reverse=True)
        if not best or best[0][0] < 0.7:
            rows.append(dict(row, method="no_match", confidence=f"{best[0][0]:.2f}" if best else "0"))
            continue
        s, _, _, m, b = best[0]
        use[b["file"]] += 1
        rows.append(dict(row, status="fill", method=m, confidence=f"{s:.2f}", swbf3_text=t, bf2_bank=b["bank"],
                         bf2_sound=b["name"], subtitle=sentence_case(b["text"])))
    cols = ["line", "faction", "speaker", "string_id", "status", "method", "confidence", "swbf3_text", "bf2_bank",
            "bf2_sound", "subtitle"]
    with open(out, "w", encoding="utf-8", newline="") as f:
        w = csv.DictWriter(f, cols, delimiter="\t", quoting=csv.QUOTE_NONE, escapechar="\\", lineterminator="\n")
        w.writeheader()
        w.writerows(rows)
    report(rows)


def report(rows):
    tot, fill = collections.Counter(), collections.Counter()
    for r in rows:
        k = r["faction"] or "no BF2 voice"
        tot[k] += 1
        fill[k] += r["status"] == "fill"
    for k in sorted(tot):
        print(f"{k:13s} {fill[k]:5d} / {tot[k]:5d} filled ({100 * fill[k] / tot[k]:.1f} %)")
    n = sum(fill.values())
    print(f"{'all':13s} {n:5d} / {len(rows):5d} filled ({100 * n / len(rows):.1f} %)")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split(chr(10))[0])
    ap.add_argument("cmd", choices=["inventory", "transcribe", "match"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--data")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--jobs", type=int, default=6)
    a = ap.parse_args()
    if a.cmd == "inventory":
        inventory(a.data, a.out)
    elif a.cmd == "transcribe":
        transcribe(a.args[0], a.out, a.jobs)
    else:
        match(a.args[0], a.args[1], a.out)
