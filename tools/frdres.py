"""Edit one of the game's compiled manager files (embed_wi_v4/**/*.war) through its decompiled .res text.

Uses the community's FrdEmbeddedResCompiler / FrdEmbeddedResDecompiler (by rcases; not in this repo, see
docs/MODDING.md). Set FRD_RESCOMP to the folder that holds both .exe files.

    from frdres import Rescomp
    rc = Rescomp(data, work)                         # data: the game's DATA folder; work: scratch folder
    res = rc.decompile("data/bf/mgrsetup/guninfomgr.war")   # -> path of the decompiled .res (editable text)
    ... edit the text of `res` ...
    rc.compile("data/bf/mgrsetup/guninfomgr.war", res, out_disc)   # -> out_disc/assets/bf/embed_wi_v4/<same path>
"""
import os
import shutil
import subprocess
import sys

EMBED = "assets/bf/embed_wi_v4"


class Rescomp:
    def __init__(self, data, work):
        d = os.environ.get("FRD_RESCOMP", "")
        self.comp, self.decomp = (os.path.join(d, n) for n in ("FrdEmbeddedResCompiler.exe", "FrdEmbeddedResDecompiler.exe"))
        if not (os.path.isfile(self.comp) and os.path.isfile(self.decomp)):
            sys.exit("set FRD_RESCOMP to the folder holding FrdEmbeddedResCompiler.exe and FrdEmbeddedResDecompiler.exe "
                     "(the community tool by rcases; see docs/MODDING.md)")
        self.src = os.path.join(data, "files", *EMBED.split("/"))
        self.work = os.path.abspath(work)
        shutil.rmtree(self.work, ignore_errors=True)
        os.makedirs(self.work)
        self.tpl = os.path.join(self.work, "in", "data", "bf", "templates.war")
        os.makedirs(os.path.dirname(self.tpl))
        shutil.copy(os.path.join(self.src, "data", "bf", "templates.war"), self.tpl)

    def _run(self, cmd, cwd=None):
        subprocess.check_call(cmd, cwd=cwd or self.work, stdout=subprocess.DEVNULL)

    def decompile(self, war, stack=False, install_as=None):
        """war: path under embed_wi_v4 (data/bf/... or gendata/bf/...). Returns the .res path.
        stack=True: the text as the earlier enabled mods left it (MODS_PREV_DISC), so an edit stacks on theirs."""
        dst = os.path.join(self.work, "in", *war.split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy(os.path.join(self.src, *war.split("/")), dst)
        self._run([self.decomp, "-t", "in/data/bf/templates.war", "-i", "in", "-o", "dec", war])
        res = os.path.join(self.work, "dec", *war[:-4].split("/")) + ".res"
        if stack:
            cur = _current(self, war, install_as)
            if cur is not None:
                open(res, "wb").write(cur.encode("latin-1"))
        return res

    def compile(self, war, res, out_disc, install_as=None):
        """Compile `res` (edited text) as `war`, with the shipped templates.war as library.
        install_as: the path the game reads it from, when not `war` (gendata/... managers are read from data/...)."""
        rel = war[:-4] + ".res"
        srcdir = os.path.join(self.work, "src")
        dst = os.path.join(srcdir, *rel.split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy(res, dst)
        self._run([self.comp, "-I", ".", "-o", "../out", "-l", "../in/data/bf/templates.war", rel], cwd=srcdir)
        out = os.path.join(self.work, "out", *war.split("/"))
        final = os.path.join(out_disc, *EMBED.split("/"), *(install_as or war).split("/"))
        os.makedirs(os.path.dirname(final), exist_ok=True)
        shutil.copy(out, final)
        return final


# ---- stacking: apply another author's edited .res as a 3-way merge ------------------------------------------
import re            # noqa: E402
import tempfile      # noqa: E402

_BANNER = re.compile(r"^\s*\*\*.*\*\*\s*$")


def _norm(text):
    """LF endings, and the decompiler's banner line (it names the folder it ran in) made constant."""
    return "\n".join("** banner **" if _BANNER.match(l) else l.rstrip("\r") for l in text.split("\n"))


def _read(path):
    return open(path, "rb").read().decode("latin-1")


def merge3(base, mine, theirs):
    """git merge-file: base = stock decompile, mine = the text so far (earlier mods), theirs = the pack's .res.
    Returns the merged text; exits if the changes overlap."""
    with tempfile.TemporaryDirectory() as d:
        paths = []
        for n, t in (("mine", mine), ("base", base), ("theirs", theirs)):
            p = os.path.join(d, n)
            open(p, "wb").write(_norm(t).encode("latin-1"))
            paths.append(p)
        r = subprocess.run(["git", "merge-file", "-p", *paths], capture_output=True)
        if r.returncode:
            sys.exit(f"the pack's .res changes overlap an earlier mod's ({r.returncode} conflicts); enable only one of them")
        return r.stdout.decode("latin-1")


def _current(self, war, install_as):
    """Decompiled text of `war` as the earlier enabled mods left it (MODS_PREV_DISC, os.pathsep-separated disc dirs), else stock."""
    inst = (install_as or war)
    for d in reversed([p for p in os.environ.get("MODS_PREV_DISC", "").split(os.pathsep) if p]):
        f = os.path.join(d, *EMBED.split("/"), *inst.split("/"))
        if os.path.isfile(f):
            dst = os.path.join(self.work, "prev", *war.split("/"))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy(f, dst)
            self._run([self.decomp, "-t", "in/data/bf/templates.war", "-i", "prev", "-o", "decprev", war])
            return _read(os.path.join(self.work, "decprev", *war[:-4].split("/")) + ".res")
    return None


def merge_pack_res(self, war, pack_text, out_disc, install_as=None):
    """Apply the pack's whole edited .res of `war` as a 3-way merge on top of the earlier mods; compile into out_disc."""
    base_path = self.decompile(war)
    base = _read(base_path)
    cur = _current(self, war, install_as)
    merged = merge3(base, cur if cur is not None else base, pack_text)
    out = base_path + ".merged"
    open(out, "wb").write(merged.encode("latin-1"))
    return self.compile(war, out, out_disc, install_as)


Rescomp.merge_pack_res = merge_pack_res
