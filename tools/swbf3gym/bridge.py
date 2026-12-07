"""The game side's shared memory (src/swbf3_rl.cpp, RlShared) from Python: ctypes mirror and lockstep.

    b = Bridge('a1')                     # Local\\swbf3rl_a1; create before or after wiiboot starts
    b.configure(lockstep=True, frame_skip=4, fast=True)
    seq = b.wait_obs()                   # the game published an observation and waits
    b.sh.act[0].slot = -2; b.sh.act[0].move_fb = 1.0
    b.release(seq)                       # the game runs frame_skip frames and publishes the next one
"""
import ctypes as C
import mmap, time

VERSION = 2
MAX_SOLDIERS, MAX_CPS, MAX_AGENTS = 64, 32, 8
MAGIC = 0x4C525753

# RlAction.buttons
B_FIRE, B_ALTFIRE, B_JUMP, B_CROUCH, B_SPRINT, B_MELEE, B_USE, B_ZOOM, B_RELOAD = (1 << i for i in range(9))
# RlSoldier.flags
F_ALIVE, F_LOCAL, F_AI, F_AGENT, F_POS, F_ONFOOT = 1, 2, 4, 8, 16, 32
SLOT_NONE, SLOT_LOCAL = -1, -2
# Cmd.op (state setting)
CMD_TELEPORT, CMD_HEALTH, CMD_KILL = 1, 2, 3
# Bot.flags (bot control at the AI layer)
BOT_MOVE, BOT_AIM, BOT_FIRE = 1, 2, 4
WII_A = 0x0800


class Soldier(C.Structure):
    _pack_ = 4
    _fields_ = [('slot', C.c_uint32), ('prop', C.c_uint32), ('pd', C.c_uint32), ('mapper', C.c_uint32),
                ('team', C.c_int32), ('flags', C.c_uint32),
                ('pos', C.c_float * 3), ('fwd', C.c_float * 3), ('vel', C.c_float * 3),
                ('hp', C.c_float), ('hp_max', C.c_float), ('hflags', C.c_uint32), ('ai_state', C.c_uint32),
                ('target', C.c_uint32), ('label', C.c_char * 32)]


class Cp(C.Structure):
    _pack_ = 4
    _fields_ = [('prop', C.c_uint32), ('team', C.c_int32), ('pos', C.c_float * 3), ('flags', C.c_uint32)]


class Action(C.Structure):
    _pack_ = 4
    _fields_ = [('slot', C.c_int32), ('buttons', C.c_uint32), ('move_fb', C.c_float), ('move_lr', C.c_float),
                ('look_lr', C.c_float), ('look_ud', C.c_float), ('wii_buttons', C.c_uint32), ('pad', C.c_uint32 * 3)]


class Cmd(C.Structure):
    _pack_ = 4
    _fields_ = [('seq', C.c_uint32), ('done', C.c_uint32), ('op', C.c_uint32), ('slot', C.c_int32),
                ('v', C.c_float * 4), ('result', C.c_uint32), ('pad', C.c_uint32 * 3)]


class Bot(C.Structure):
    _pack_ = 4
    _fields_ = [('prop', C.c_uint32), ('flags', C.c_uint32), ('move_to', C.c_float * 3), ('aim_at', C.c_float * 3),
                ('moved', C.c_uint32), ('shot', C.c_uint32)]


class Shared(C.Structure):
    _pack_ = 4
    _fields_ = [('magic', C.c_uint32), ('version', C.c_uint32), ('size', C.c_uint32), ('frame', C.c_uint32),
                ('seq_obs', C.c_uint32), ('seq_act', C.c_uint32), ('lockstep', C.c_uint32), ('frame_skip', C.c_uint32),
                ('n_soldiers', C.c_uint32), ('n_cps', C.c_uint32), ('local_slot', C.c_uint32), ('match', C.c_uint32),
                ('guest_time', C.c_double), ('wall_time', C.c_double), ('skipped_time', C.c_double),
                ('kills', C.c_uint32), ('spawns', C.c_uint32), ('quit', C.c_uint32), ('fast', C.c_uint32),
                ('act', Action * MAX_AGENTS), ('sol', Soldier * MAX_SOLDIERS), ('cp', Cp * MAX_CPS),
                ('cmd', Cmd), ('bot', Bot * MAX_AGENTS)]


class Bridge:
    def __init__(self, name):
        self.name = name
        # the same named mapping the game opens (CreateFileMapping on the paging file); whoever comes first makes it
        self.mm = mmap.mmap(-1, C.sizeof(Shared), tagname=f'Local\\swbf3rl_{name}')
        self.sh = Shared.from_buffer(self.mm)

    def ready(self):
        return self.sh.magic == MAGIC

    def check(self):
        if self.sh.version != VERSION or self.sh.size != C.sizeof(Shared):
            raise RuntimeError(f'bridge layout mismatch: game v{self.sh.version} size {self.sh.size}, '
                               f'python v{VERSION} size {C.sizeof(Shared)}')

    def configure(self, lockstep=True, frame_skip=4, fast=True):
        self.sh.frame_skip = frame_skip
        self.sh.fast = int(fast)
        self.sh.lockstep = int(lockstep)

    def wait_obs(self, timeout=60.0, alive=lambda: True):
        """Wait until the game publishes an observation it has not had an action for; -> its seq."""
        end, n = time.monotonic() + timeout, 0
        while True:
            seq = self.sh.seq_obs
            if seq != self.sh.seq_act:
                return seq
            n += 1
            if n > 200:
                time.sleep(0.0002)
                if time.monotonic() > end or not alive():
                    raise TimeoutError('no observation from the game')

    def release(self, seq):
        self.sh.seq_act = seq

    def command(self, op, v=(), slot=SLOT_LOCAL):
        """Queue a state-setting command; the game runs it at the next step (after release). -> its seq."""
        c = self.sh.cmd
        c.op, c.slot = op, slot
        for i in range(4):
            c.v[i] = v[i] if i < len(v) else 0.0
        c.seq = c.seq + 1
        return c.seq

    def command_result(self, seq):
        """None while pending, else 1 (done) or 0 (not possible)."""
        return self.sh.cmd.result if self.sh.cmd.done == seq else None

    def soldiers(self):
        return [self.sh.sol[i] for i in range(min(self.sh.n_soldiers, MAX_SOLDIERS))]

    def local(self):
        for s in self.soldiers():
            if s.flags & F_LOCAL:
                return s
        return None

    def close(self):
        try:
            self.sh.lockstep = 0
        except Exception:
            pass
        del self.sh
        try:
            self.mm.close()
        except BufferError:          # a ctypes view still alive somewhere (a traceback's frame): the GC closes it
            pass
