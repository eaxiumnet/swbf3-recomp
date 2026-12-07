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

    def decompile(self, war):
        """war: path under embed_wi_v4 (data/bf/... or gendata/bf/...). Returns the .res path."""
        dst = os.path.join(self.work, "in", *war.split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy(os.path.join(self.src, *war.split("/")), dst)
        self._run([self.decomp, "-t", "in/data/bf/templates.war", "-i", "in", "-o", "dec", war])
        return os.path.join(self.work, "dec", *war[:-4].split("/")) + ".res"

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
