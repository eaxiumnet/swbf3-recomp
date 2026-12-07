// SWBF3 (Wii r2.91120a): the port's own layer over the wiikit runtime.
// Linked into wiiboot; what only this game needs goes here. Hooked names are
// listed in config/swbf3-hooks.txt (the recompiler gives each a slot).
#include "rt.h"
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
#include "video.h"
#include "disc.h"
#include "mem.h"
#include <cstring>
#include <cstdlib>
#include <string>
#include <thread>
#include <chrono>
#include <atomic>
#include <cmath>
#include <unordered_map>
#include <functional>
#include <map>
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#endif
#include <mutex>
#include <vector>
#include <algorithm>

#include <set>
#include <cstdio>
bool video_wants_motion();     // src/render/video.cpp: the R3 hooks feed only a temporal upscaler

namespace {
PPCFunc o_path_to_entry, o_reloc, o_read, o_hang, o_route_copy, o_scoreboard, o_setlabel, o_gc_result, o_point_xform, o_fx_spawn,
    o_alloc, o_expalloc, o_periodic, o_explosion, o_effect_slot, o_effect_spawn, o_flak_tick, o_dist2, o_attack, o_approach, o_lead, o_fire,
    o_melee_move, o_rule_button, o_dvd_read_prio, o_stream_read, o_team_query, o_space_spawn, o_vehicle_tpl,
    o_dispatch, o_sound_page, o_textbox, o_debug_text;
uint32_t g_missile_st = 0; bool g_missile_set = false; float g_missile_val = 0;   // ai_pilot_missiles
std::map<uint32_t, double> g_missile_last;   // pilot state -> time of its last secondary
double now_s() { static auto t0 = std::chrono::steady_clock::now(); return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); }
bool g_flak = false, g_flak_hold = false;   // flak_bolts_hit: inside a flak bolt's state-2 tick
bool g_skip_effect = false;   // explosion_effect_guard: NewExplosion's first effect has no template
float ldf32(uint32_t a) { uint32_t u = ld32(a); float f; std::memcpy(&f, &u, 4); return f; }
void stf32(uint32_t a, float f) { uint32_t u; std::memcpy(&u, &f, 4); st32(a, u); }
std::string guest_str(uint32_t a) { std::string s; for (char ch; (ch = (char)ld8(a)); ++a) s += ch; return s; }


// ---- bot probe (docs/fixes.md #5) ------------------------------------------------------------
// SWBF3_AIREC=FILE writes one "S" row per bot per second in the old ai_record.csv layout
// (S,t,p,side,class,human,x,y,z,hp,vt,label,tgt,dist,seen,veh,fire,...; unknown columns -1).
// Found by dumping live memory (see docs/fixes.md): the object that sets a label is an AI
// state; state+0xB4 is its soldier's state stack C, C+4 the soldier's transform T, and T+0xF0
// its world position (3 floats). Moving/firing are computed by the reader from x,y,z and label.
struct Bot { uint32_t state; double seen; };
std::map<uint32_t, Bot> g_bots;   // by state stack C
double g_rec_last = -10, g_rec_t0 = -1;
void botprobe_label(uint32_t state) {
    static const char* path = std::getenv("SWBF3_AIREC");
    if (!path || !state) return;
    static auto t0 = std::chrono::steady_clock::now();
    double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    uint32_t c = ld32(state + 0xB4);
    if (c) g_bots[c] = {state, t};
    if (t - g_rec_last < 1.0) return;
    if (g_rec_t0 < 0 && g_bots.size() < 10) return;   // record from the match start: the first 10 bots with labels
    g_rec_last = t;
    static FILE* f = std::fopen(path, "w");
    if (!f) return;
    static bool head = (std::fputs("#ai_record,5,swbf3-recomp bot probe (src/swbf3_layer.cpp)\n#S,t,p,side,class,human,x,y,z,hp,vt,label,tgt,dist,seen,veh,fire\n", f), true);
    (void)head;
    if (g_rec_t0 < 0) g_rec_t0 = t;
    for (auto it = g_bots.begin(); it != g_bots.end();) {
        if (t - it->second.seen > 3.0) { it = g_bots.erase(it); continue; }
        uint32_t tr = ld32(it->first + 4);
        if (tr >= 0x80000000u && tr < 0x94000000u) {
            float p[3];
            for (int i = 0; i < 3; ++i) { uint32_t w = ld32(tr + 0xF0 + 4 * i); std::memcpy(&p[i], &w, 4); }
            std::string label = guest_str(it->second.state + 0x74);
            for (char& ch : label) if (ch == ',' || ch < 32 || ch > 126) ch = ';';   // keep the CSV one row per line
            int fire = label.find("Fire") != std::string::npos || label.find("Shoot") != std::string::npos;
            std::fprintf(f, "S,%.1f,%u,-1,-1,0,%.1f,%.1f,%.1f,-1,%u,%s,-1,-1,-1,0,%d\n", t - g_rec_t0, it->first, p[0], p[1], p[2],
                         ld32(it->second.state), label.c_str(), fire);
        }
        ++it;
    }
    std::fflush(f);
}

// SWBF3_GPWATCH=1: every 5 s, the engine's GP-position bookkeeping (803F1C74,
// 803F1D20, 803F222C) and the CP's FIFO pointers: why a frame-end wait spins.
void gp_watch() {
    const uint32_t b = 0x80971318;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(5));
        std::string s;
        char buf[160];
        for (uint32_t slot = 0; slot < 3; ++slot) {
            uint32_t e = b + slot * 0x28;
            std::snprintf(buf, sizeof buf, " [%u] tgt %08X:%08X fr %08X", slot, ld32(e + 0x2508), ld32(e + 0x250C), ld32(e + 0x2520));
            s += buf;
        }
        char ipc[128];
        ios_report(ipc, sizeof ipc);
        rt_log("gpwatch: pi cause %08X mask %08X %s", ppc_mmio_read(0xCC003000, 4), ppc_mmio_read(0xCC003004, 4), ipc);
        // the OS's threads (__OSActiveThreadQueue at 800000DC; OSThread: state 2C8,
        // suspend 2CC, priority 2D0, saved PC (srr0) 198, linkActive 2FC)
        std::string th;
        for (uint32_t t = ld32(0x800000DC), n = 0; t && n < 32; t = ld32(t + 0x2FC), ++n) {
            std::snprintf(buf, sizeof buf, " %08X:st%u sus%d pri%d pc%08X", t, ld16(t + 0x2C8), (int32_t)ld32(t + 0x2CC),
                          (int32_t)ld32(t + 0x2D0), ld32(t + 0x198));
            th += buf;
        }
        rt_log("gpwatch: threads%s; current %08X; GX thread %08X, overflows %u, suspended %u", th.c_str(), ld32(0x800000E4),
               ld32(0x80AAF46C), ld32(0x80AAF45C), ld32(0x80AAF468));
        rt_log("gpwatch: last rd %08X wraps %u cp rd %04X%04X wr %04X%04X%s", ld32(b + 0x24D0), ld32(b + 0x24D4),
               ppc_mmio_read(0xCC00003A, 2), ppc_mmio_read(0xCC000038, 2), ppc_mmio_read(0xCC000036, 2),
               ppc_mmio_read(0xCC000034, 2), s.c_str());
    }
}

// SWBF3_STATS=1: once a second, "stats: t=S cpu=MS threads=TID:MS,..." with
// the CPU time each host thread of this process used in that second (the top
// four): the busiest is the game's guest thread, the main thread the
// renderer. tools/autotest reads it with the "perf:" lines (WIIKIT_PERF=1).
// stdout goes unbuffered so that the game's own prints keep their timing.
void stats_main() {
#ifdef _WIN32
    auto q = [](FILETIME f) { return ((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10000; };
    std::map<DWORD, uint64_t> last;
    auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        std::map<DWORD, uint64_t> now;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 e{sizeof e};
        for (bool ok = snap != INVALID_HANDLE_VALUE && Thread32First(snap, &e); ok; ok = Thread32Next(snap, &e)) {
            if (e.th32OwnerProcessID != GetCurrentProcessId()) continue;
            if (HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID)) {
                FILETIME c, x, k, u;
                if (GetThreadTimes(h, &c, &x, &k, &u)) now[e.th32ThreadID] = q(k) + q(u);
                CloseHandle(h);
            }
        }
        if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
        std::multimap<uint64_t, DWORD, std::greater<>> top;
        uint64_t sum = 0;
        for (auto& [id, t] : now) { uint64_t d = t - last[id]; sum += d; top.insert({d, id}); }
        last = now;
        std::string s;
        int n = 0;
        for (auto& [d, id] : top) { if (n++ == 4) break; s += (n > 1 ? "," : "") + std::to_string(id) + ":" + std::to_string(d); }
        rt_log("stats: t=%.0f cpu=%llu threads=%s", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
               (unsigned long long)sum, s.c_str());
    }
#endif
}

// SWBF3_SCRIPT="T:BUTTONS[@X,Y][:HOLD];...": at T seconds after start, hold
// BUTTONS (A+B, PLUS, UP...; "-" for none) for HOLD seconds (default 0.2),
// with the pointer at X, Y (-1..1) if given. For unattended menu walks.
void script_main(std::string s) {
    static const struct { const char* n; uint32_t b; } names[] = {
        {"LEFT", 0x0001}, {"RIGHT", 0x0002}, {"DOWN", 0x0004}, {"UP", 0x0008}, {"PLUS", 0x0010},
        {"2", 0x0100}, {"1", 0x0200}, {"B", 0x0400}, {"A", 0x0800}, {"MINUS", 0x1000},
        {"Z", 0x2000}, {"C", 0x4000}, {"HOME", 0x8000}};
    auto t0 = std::chrono::steady_clock::now();
    size_t pos = 0;
    while (pos < s.size()) {
        size_t end = s.find(';', pos);
        std::string step = s.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? s.size() : end + 1;
        double at = 0, hold = 0.2;
        char btn[64] = {};
        float x = 0, y = 0;
        bool ptr = false;
        if (std::sscanf(step.c_str(), "%lf:%63[^:@]", &at, btn) < 2) { rt_log("script: bad step '%s'", step.c_str()); continue; }
        if (const char* a = std::strchr(step.c_str(), '@')) ptr = std::sscanf(a + 1, "%f,%f", &x, &y) == 2;
        const char* h = std::strrchr(step.c_str(), ':');
        if (h && h != std::strchr(step.c_str(), ':')) hold = std::atof(h + 1);
        uint32_t b = 0;
        for (char* tok = std::strtok(btn, "+"); tok; tok = std::strtok(nullptr, "+"))
            for (auto& n : names) if (!std::strcmp(tok, n.n)) b |= n.b;
        std::this_thread::sleep_until(t0 + std::chrono::duration<double>(at));
        rt_log("script: %.1f s: buttons %04X%s", at, b, ptr ? " + pointer" : "");
        video_inject(b, ptr, x, y);
        std::this_thread::sleep_for(std::chrono::duration<double>(hold));
        video_inject(0, ptr, x, y);
    }
}

// ---- motion as PC actions -----------------------------------------------------------------
// The engine's motion detector (inputHW_UpdateMotion, 8046A8EC) runs per Remote
// and Nunchuk; inputHW_PollControllers (80468248) turns its results into the
// controller's digital inputs (byte 0x48 + n of its state), which
// data/bf/templates/controls.res names (motion(...)) and the DOL's table at
// 8069AFE8 numbers:
//   inputHW_MotionQueryA(chan, dev, id): a gesture seen this frame.
//     Remote id 0..3: LSLICE, RSLICE, USLICE, DSLICE (n 0x10..0x13; sword
//     slices); Remote id 4: n 0x0E, IN_CONTROLLER_R1 = anySwipe (any swing).
//     Nunchuk id 0, 1, 2: LEFT, RIGHT, UP (n 0x16, 0x17, 0x15: flicks; saber
//     spins, drop item); Nunchuk id 3: THROW and DOWN (n 0x1C, 0x14).
//   inputHW_MotionQueryB(chan, dev, v): the Nunchuk's held roll state is v:
//     0..3 LEFT_ROLL, RIGHT_ROLL, UP_ROLL, DOWN_ROLL (n 0x18..0x1B; dodge rolls
//     on foot, barrel rolls and U-turns in flight).
// PC actions answer those queries instead of faked accelerations: a pulse is
// set by an input thread and held for the next few polls (about 100 ms).
enum { kRemote = 0, kNunchuk = 1, kNunchukRoll = 3,               // query: A Remote, A Nunchuk, B Nunchuk
       kLeft = 0, kRight = 1, kUp = 2, kDown = 3, kAnySwing = 4 };
std::atomic<uint32_t> g_pulse{0};        // pending: bit query * 8 + id
uint32_t g_active = 0;                    // this poll's (game thread only)
uint32_t g_dev = 0;                       // SWBF3_INPUTLOG: the device seen
PPCFunc o_poll, o_query, o_queryb, o_btn;
// a motion query (chan 0): answered from the pulses, else by the detector
void answer(PPCContext& c, int q, PPCFunc orig) {
    uint32_t id = c.r[5];
    if (c.r[3] == 0 && id < 8 && (g_active >> (q * 8 + id) & 1)) {
        if (std::getenv("SWBF3_PULSE")) rt_log("pulse: answered query %d id %u", q, id);
        c.r[3] = 1;
    } else
        orig(c);
}
void pulse(int q, int id) { g_pulse |= 1u << (q * 8 + id); }
int direction(float x, float y) {        // y up
    return std::fabs(x) > std::fabs(y) ? (x < 0 ? kLeft : kRight) : (y > 0 ? kUp : kDown);
}
// Roll (dodge / barrel roll / U-turn) the way the stick points; forward if it is centred.
void roll_toward(float sx, float sy) {
    // the stick forward (up) is a forward roll: DOWN_ROLL (rollForward), back is UP_ROLL
    int d = std::hypot(sx, sy) < 0.3f ? kDown : direction(sx, sy);
    pulse(kNunchukRoll, d == kUp ? kDown : d == kDown ? kUp : d);
}

// Rolls (Action 1 + the stick), the throw (Action 2), sword slices (the
// pointer swung fast with B held: the mouse with the left button, the pad's
// right stick with RT) come from the host's PadState (config/keys.txt); the
// twist goes to KPAD directly (wiikit's PadState::roll).
void motion_main() {
    PadState last{};
    auto cool = std::chrono::steady_clock::now();
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
        PadState p = video_pad();
        auto now = std::chrono::steady_clock::now();
        if ((p.actions & 1) && !(last.actions & 1)) roll_toward(p.sx, p.sy);
        if ((p.actions & 2) && !(last.actions & 2)) pulse(kNunchuk, kDown);   // THROW (and DOWN)
        // Nunchuk flicks: right = saber spin clockwise; left = spin counter-clockwise, drop a carried item
        if ((p.actions & 4) && !(last.actions & 4)) pulse(kNunchuk, kRight);
        if ((p.actions & 8) && !(last.actions & 8)) pulse(kNunchuk, kLeft);
        // a swing with B (attack) or C (the Jedi's force-power mode) held
        if (p.pointer && last.pointer && (p.buttons & 0x4400) && now > cool) {
            float dx = p.x - last.x, dy = p.y - last.y;        // per 8 ms; 0.06 = a quarter screen in 33 ms
            if (std::hypot(dx, dy) > 0.06f) {
                pulse(kRemote, direction(dx, -dy));             // pointer y grows downwards
                pulse(kRemote, kAnySwing);
                cool = now + std::chrono::milliseconds(250);
            }
        }
        last = p;
    }
}

// SWBF3_SCRIPT_FILE=path: closed-loop input. Every line the file gains is a step "BUTTONS[@X,Y][:HOLD]" run at
// once (a driver such as tools/autotest watches the log and appends the next press when the screen is ready).
void script_file_main(std::string path) {
    size_t done = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) continue;
        std::string all;
        char buf[4096];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) all.append(buf, n);
        std::fclose(f);
        size_t end;
        while ((end = all.find('\n', done)) != std::string::npos) {
            std::string line = all.substr(done, end - done);
            done = end + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) script_main("0:" + line);
        }
    }
}

// A gamepad (wiikit sees one as a Classic Controller on channel 1) played as
// the Remote + Nunchuk the game wants; docs/controls.md has the table. The
// right stick places the pointer (centre = aim ahead, edge = turn), but only
// while the pad is in use, so that the mouse keeps the pointer otherwise.
void pad_main() {
    enum : uint32_t { CL_UP = 0x0001, CL_LEFT = 0x0002, CL_ZR = 0x0004, CL_X = 0x0008, CL_A = 0x0010, CL_Y = 0x0020,
                      CL_B = 0x0040, CL_ZL = 0x0080, CL_R = 0x0200, CL_PLUS = 0x0400, CL_HOME = 0x0800,
                      CL_MINUS = 0x1000, CL_L = 0x2000, CL_DOWN = 0x4000, CL_RIGHT = 0x8000 };
    static const struct { uint32_t cl, wii; } map[] = {
        {CL_A, 0x0800},     // A: jump, sprint (held), select
        {CL_B, 0x0400},     // B: Remote B (fire; back in menus)
        {CL_ZR, 0x0400},    // RT: fire
        {CL_ZL, 0x2000},    // LT: Z (zoom, lock target)
        {CL_R, 0x4000},     // RB: C (secondary fire, free look)
        {CL_L, 0x1000},     // LB: Minus (crouch)
        {CL_X, 0x0004},     // X: D-pad down (reload, use, exit vehicle)
        {CL_Y, 0x0008},     // Y: D-pad up (melee, lightsaber, bail)
        {CL_UP, 0x0008}, {CL_DOWN, 0x0004}, {CL_LEFT, 0x0001}, {CL_RIGHT, 0x0002},
        {CL_PLUS, 0x0010},  // Start: Plus (pause)
        {CL_MINUS, 0x0100}, // Back: 2 (squad menu, switch seats)
        {CL_HOME, 0x0200},  // Guide: 1 (awareness)
    };
    auto last_input = std::chrono::steady_clock::now() - std::chrono::hours(1);
    bool was = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        ClassicState c = video_classic(0);
        uint32_t b = 0;
        for (auto& m : map) if (c.buttons & m.cl) b |= m.wii;
        // B with the left stick pushed: a roll that way (Action 1 on the keyboard)
        static bool rolled = false;
        bool roll = (c.buttons & CL_B) && std::hypot(c.lx, c.ly) > 0.5f;
        if (roll) {
            b &= ~0x0400u;
            if (!rolled) roll_toward(c.lx, c.ly);
        }
        rolled = roll;
        // B with the D-pad left/right: a Nunchuk flick that way (saber spins, drop item)
        static uint32_t flicked = 0;
        uint32_t flick = c.buttons & CL_B ? c.buttons & (CL_LEFT | CL_RIGHT) : 0;
        if (flick & ~flicked & CL_LEFT) pulse(kNunchuk, kLeft);
        if (flick & ~flicked & CL_RIGHT) pulse(kNunchuk, kRight);
        flicked = flick;
        if (flick) b &= ~(0x0400u | 0x0001u | 0x0002u);
        float twist = flick ? 0.0f : (c.buttons & CL_RIGHT ? 1.0f : 0.0f) - (c.buttons & CL_LEFT ? 1.0f : 0.0f);
        bool active = c.connected && (b || std::hypot(c.lx, c.ly) > 0 || std::hypot(c.rx, c.ry) > 0);
        auto now = std::chrono::steady_clock::now();
        if (active) last_input = now;
        bool use = c.connected && now - last_input < std::chrono::seconds(3);
        if (use) {
            video_inject(b, true, c.rx * 0.98f, -c.ry * 0.98f);   // pointer y grows downwards
            // W9: a pad's square gate reaches past 1 at the diagonals; keys are
            // normalised by wiikit (0.7071 each)
            float len = std::hypot(c.lx, c.ly), k = len > 1 ? 1 / len : 1;
            video_inject_motion(c.lx * k, c.ly * k, twist);
        } else if (was) {
            video_inject(0, false, 0, 0);
            video_inject_motion(0, 0, 0);
        }
        was = use;
    }
}

// R3 (docs/renderer_plan.md): the camera of each scene pass, into the FIFO.
// 803E2678 copies the camera's rotation (3x4 at 80942EB8, camera to world, no
// translation: the game draws relative to the camera) to 80941560 once per
// pass, before the pass's draws. The view's translation (eye space, so it turns
// with the camera) is kept after it, at 80942EE8. The
// renderer needs it for camera motion vectors; read anywhere else, it would
// be a frame off whenever the GP runs behind the CPU (a FIFO breakpoint holds
// the next frame's commands). So it travels with the commands: an XF load to
// XF_HOST_VIEW, an address with no GX register, which the renderer records.
PPCFunc o_view;
void view_to_fifo() {
    ppc_mmio_write(0xCC008000, 0x10, 1);
    ppc_mmio_write(0xCC008000, 14u << 16 | XF_HOST_VIEW, 4);
    for (uint32_t i = 0; i < 12; ++i) ppc_mmio_write(0xCC008000, ld32(0x80941560 + 4 * i), 4);
    for (uint32_t i = 0; i < 3; ++i) ppc_mmio_write(0xCC008000, ld32(0x80942EE8 + 4 * i), 4);
    static const bool log = std::getenv("SWBF3_VIEWLOG") != nullptr;
    static int n = 0;
    if (log && ++n % 120 == 0) {
        std::string s;
        char b[24];
        for (uint32_t a = 0x80942E60; a < 0x80942F60; a += 4) { float f; uint32_t u = ld32(a); std::memcpy(&f, &u, 4); std::snprintf(b, sizeof b, " %.2f", f); s += b; }
        rt_log("viewlog %d:%s", n, s.c_str());
    }
}

// R3 step 4: the previous frame's palette matrices, for per-object motion vectors. 803E2D30 loads
// an item's matrices (palette entries of 0x54 bytes at ctx = *0x80941320; the second half at
// +0x73800 that ctx+0x8F84C would pick is never used in play) with GXLoadPosMtxIndx (804A0D0C); the
// item comes from 803E29F8, called inside it before each item's loads. The palette is allocated anew
// each frame, so an index means nothing a frame later: a matrix is known by its item's identity (+0,
// +4, +8 together: no two loads of a frame share it in a match; each alone does) and its place in the
// item (base +0xE, or the skinned block +0x10). A frame is counted by GXCopyDisp. Before each load,
// the previous frame's value of the same matrix goes into gx.cpp's mailbox (video.h XF_HOST_PREV), in
// order with the commands, with a checksum of the current value: gx.cpp checks it against what the
// load reads. A key two loads of one frame share is not trusted that frame or the next; a matrix that
// moved over 300 units in eye space (a respawn) has no previous value.
PPCFunc o_palset, o_palitem, o_ldpos, o_copydisp;
uint32_t pal_copies = 0;
int pal_depth = 0;
uint32_t pal_item = 0;
struct PalEntry { uint32_t cur[12], prev[12]; uint32_t fcur = 0, fprev = 0, ncur = 0; bool clash = false, clash_prev = false; };
std::unordered_map<uint64_t, PalEntry> pal;
uint32_t pal_frame = 1, pal_frame_copies = ~0u;
struct PalStats { uint64_t loads, sent, clash, fresh, jump; } pal_st;
const bool pal_off = std::getenv("SWBF3_NO_PALPREV") != nullptr;

// SWBF3_PALLOG: how unique each candidate key is (loads whose key another load of the frame had with
// another index), every 300 frames
struct PalKeyStat { std::unordered_map<uint64_t, uint32_t> seen; uint64_t clash = 0; };
PalKeyStat pal_ks[4];
const bool pal_log = std::getenv("SWBF3_PALLOG") != nullptr;

uint64_t pal_mix(uint64_t h, uint32_t v) { return (h ^ v) * 1099511628211ull; }

void pal_load(uint32_t n) {
    uint32_t ctx = ld32(0x80941320);
    if (!ctx || !pal_item) return;
    if (pal_copies != pal_frame_copies) {                    // a frame since the last load (GXCopyDisp)
        pal_frame_copies = pal_copies;
        ++pal_frame;
        if (pal_log && pal_frame % 300 == 0) {
            rt_log("palprev %u: %llu loads, %llu with a previous value, %llu shared keys, %llu new, %llu jumps; "
                   "keys' clashes: +0 %llu, +4 %llu, +8 %llu, +0+4+8 %llu; %zu entries",
                   pal_frame, (unsigned long long)pal_st.loads, (unsigned long long)pal_st.sent, (unsigned long long)pal_st.clash,
                   (unsigned long long)pal_st.fresh, (unsigned long long)pal_st.jump, (unsigned long long)pal_ks[0].clash,
                   (unsigned long long)pal_ks[1].clash, (unsigned long long)pal_ks[2].clash, (unsigned long long)pal_ks[3].clash,
                   pal.size());
            pal_st = PalStats{};
            for (auto& k : pal_ks) k.clash = 0;
        }
        for (auto& k : pal_ks) k.seen.clear();
        if (pal_frame % 64 == 0)                             // entries not seen for a while
            for (auto it = pal.begin(); it != pal.end();) it = pal_frame - it->second.fcur > 8 ? pal.erase(it) : std::next(it);
    }
    uint32_t it = pal_item, base = ld16(it + 0xE), bl = ld16(it + 0x10);
    uint32_t off = (bl != 0xFFFF && n >= bl && (bl > base || n < base)) ? 0x10000 | ((n - bl) & 0xFFFF) : (n - base) & 0xFFFF;
    uint32_t i0 = ld32(it), i4 = ld32(it + 4), i8 = ld32(it + 8);
    uint64_t key = pal_mix(pal_mix(pal_mix(pal_mix(1469598103934665603ull, i0), i4), i8), off);
    if (pal_log) {
        uint64_t ks[4] = {(uint64_t)i0 << 20 ^ off, (uint64_t)i4 << 20 ^ off, (uint64_t)i8 << 20 ^ off, key};
        for (int k = 0; k < 4; ++k) {
            auto [e, fresh] = pal_ks[k].seen.emplace(ks[k], n);
            if (!fresh && e->second != n) ++pal_ks[k].clash;
        }
    }
    ++pal_st.loads;
    uint32_t a = ctx + n * 0x54, w[12];
    for (int i = 0; i < 12; ++i) w[i] = ld32(a + 4 * i);
    PalEntry& e = pal[key];
    if (e.fcur != pal_frame) {
        if (e.fcur) {
            std::memcpy(e.prev, e.cur, sizeof e.cur);
            e.fprev = e.fcur;
            e.clash_prev = e.clash;
        }
        std::memcpy(e.cur, w, sizeof w);
        e.fcur = pal_frame;
        e.ncur = n;
        e.clash = false;
    } else if (e.ncur != n) {
        e.clash = true;
    }
    if (e.clash || e.clash_prev) { ++pal_st.clash; return; }
    if (e.fprev != pal_frame - 1) { ++pal_st.fresh; return; }
    float t[6];
    for (int i = 0; i < 3; ++i) { std::memcpy(&t[i], &w[4 * i + 3], 4); std::memcpy(&t[3 + i], &e.prev[4 * i + 3], 4); }
    if (std::fabs(t[0] - t[3]) + std::fabs(t[1] - t[4]) + std::fabs(t[2] - t[5]) > 300.0f) { ++pal_st.jump; return; }
    ++pal_st.sent;
    ppc_mmio_write(0xCC008000, 0x10, 1);
    ppc_mmio_write(0xCC008000, 13u << 16 | XF_HOST_PREV, 4);
    ppc_mmio_write(0xCC008000, n, 4);
    for (int i = 0; i < 12; ++i) ppc_mmio_write(0xCC008000, e.prev[i], 4);
    ppc_mmio_write(0xCC008000, xf_prev_sum(w, 12), 4);
}

#ifdef SWBF3_PGO_GEN
extern "C" void __gcov_dump(void);
#endif
// SWBF3_MEMSITES=1: bytes asked of memAlloc's allocator per source line (not net of
// frees), the top 25 every 30 s: what a level load spends the root heap on.
std::mutex g_sites_mu;
std::map<std::pair<uint32_t, uint32_t>, std::pair<uint64_t, uint32_t>> g_sites;   // (file ptr, line) -> bytes, count
void sites_dump() {
    std::vector<std::pair<uint64_t, std::string>> v;
    {
        std::lock_guard<std::mutex> lk(g_sites_mu);
        for (auto& [k, b] : g_sites) {
            char buf[200];
            std::snprintf(buf, sizeof buf, "%s:%u x%u", k.first ? guest_str(k.first).c_str() : "?", k.second, b.second);
            v.push_back({b.first, buf});
        }
    }
    std::sort(v.rbegin(), v.rend());
    for (size_t i = 0; i < v.size() && i < 25; ++i) rt_log("memsites: %8llu KB %s", (unsigned long long)(v[i].first >> 10), v[i].second.c_str());
}

// SWBF3_MEMWATCH=1: every 2 s, the engine's heaps (0x50-byte records at 8082CC98)
// and the free bytes of the MEM1 expanded heap hw allocates from (*(80971318+0x78)).
void mem_watch() {
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        std::string row;
        for (uint32_t h = 0; h < 64; ++h) {
            uint32_t e = 0x8082CC98 + h * 0x50;
            if (!ld8(e)) continue;
            char b[64];
            std::snprintf(b, sizeof b, " [%u] %08X/%08X/%08X", h, ld32(e + 4), ld32(e + 0x10), ld32(e + 0x14));
            row += b;
        }
        uint32_t heap = ld32(0x80971318 + 0x78), free = 0, big = 0, n = 0;
        if (heap >= 0x80000000 && heap < 0x81800000)
            for (uint32_t b = ld32(heap + 0x3C); b && n < 100000; b = ld32(b + 0xC), ++n) {
                uint32_t sz = ld32(b + 4); free += sz; big = std::max(big, sz);
            }
        rt_log("memwatch: mem1 heap %08X free %u (largest %u, %u blocks); engine heaps%s", heap, free, big, n, row.c_str());
    }
}

// SWBF3_WATCH=LO:HI[,LO:HI...] (guest hex, up to 4 ranges): log each new writing instruction into one with the
// guest backtrace and the host RIP. The host page(s) are made read-only; a
// write faults, is logged, and is let through by single-stepping it with the
// page writable (another thread's write in that one instruction slips by).
#ifdef _WIN32
struct WatchRange { uint32_t lo, hi; uintptr_t page0, pages; };
WatchRange g_watch[4];
int g_nwatch = 0;
thread_local int t_watch_rearm = -1;
void watch_protect(const WatchRange& w, DWORD prot) { DWORD old; VirtualProtect((void*)w.page0, w.pages, prot, &old); }
LONG WINAPI watch_handler(EXCEPTION_POINTERS* ep) {
    const EXCEPTION_RECORD* r = ep->ExceptionRecord;
    if (r->ExceptionCode == EXCEPTION_SINGLE_STEP && t_watch_rearm >= 0) {
        watch_protect(g_watch[t_watch_rearm], PAGE_READONLY);
        t_watch_rearm = -1;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2 || !r->ExceptionInformation[0])
        return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t a = (uintptr_t)r->ExceptionInformation[1];
    int wi = 0;
    while (wi < g_nwatch && (a < g_watch[wi].page0 || a - g_watch[wi].page0 >= g_watch[wi].pages)) ++wi;
    if (wi == g_nwatch) return EXCEPTION_CONTINUE_SEARCH;
    const WatchRange& w = g_watch[wi];
    uint32_t g = (uint32_t)(a - (uintptr_t)g_mem);
    static std::mutex mu;
    static std::vector<DWORD64> seen;                 // one report per writing instruction
    bool report = false;
    if (g >= w.lo && g < w.hi) {
        std::lock_guard<std::mutex> lk(mu);
        if (seen.size() < 64 && std::find(seen.begin(), seen.end(), ep->ContextRecord->Rip) == seen.end()) {
            seen.push_back(ep->ContextRecord->Rip);
            report = true;
        }
    }
    if (report) {
        rt_log("watch: write at %08X, host rip %p (exe+%llX)", g, (void*)ep->ContextRecord->Rip,
               (unsigned long long)(ep->ContextRecord->Rip - (uintptr_t)GetModuleHandleA(nullptr)));
        if (t_ppc) rt_backtrace(*t_ppc, stderr, 12);
    }
    watch_protect(w, PAGE_READWRITE);
    t_watch_rearm = wi;
    ep->ContextRecord->EFlags |= 0x100;          // trap after this one store
    return EXCEPTION_CONTINUE_EXECUTION;
}
void write_watch(const char* spec) {
    for (const char* p = spec; p && *p && g_nwatch < 4; p = std::strchr(p, ',') ? std::strchr(p, ',') + 1 : nullptr) {
        WatchRange& w = g_watch[g_nwatch];
        if (std::sscanf(p, "%x:%x", &w.lo, &w.hi) != 2 || w.hi <= w.lo) { rt_log("watch: bad SWBF3_WATCH"); return; }
        w.page0 = ((uintptr_t)g_mem + w.lo) & ~(uintptr_t)0xFFF;
        w.pages = (((uintptr_t)g_mem + w.hi + 0xFFF) & ~(uintptr_t)0xFFF) - w.page0;
        ++g_nwatch;
    }
    AddVectoredExceptionHandler(1, watch_handler);
    for (int i = 0; i < g_nwatch; ++i) {
        watch_protect(g_watch[i], PAGE_READONLY);
        rt_log("watch: writes to %08X..%08X", g_watch[i].lo, g_watch[i].hi);
    }
}
#else
void write_watch(const char*) { rt_log("watch: Windows only"); }
#endif

void install() {
#ifdef SWBF3_PGO_GEN      // the runtime leaves with _Exit, so write the profile by hand (see CMakeLists SWBF3_PGO)
    if (const char* s = std::getenv("SWBF3_PGO_DUMP"))
        std::thread([d = std::atof(s)] { std::this_thread::sleep_for(std::chrono::duration<double>(d)); __gcov_dump(); rt_log("pgo: profile written"); }).detach();
#endif
    if (std::getenv("SWBF3_STATS")) { std::setvbuf(stdout, nullptr, _IONBF, 0); std::thread(stats_main).detach(); }
    if (!std::getenv("SWBF3_NO_VIEW") && !pal_off) {
        o_palset = rt_override(0x803E2D30, "an item's palette matrices (+ their previous values into the FIFO, R3)", [](PPCContext& c) {
            if (!video_wants_motion()) { o_palset(c); return; }
            ++pal_depth;
            pal_item = 0;
            o_palset(c);
            --pal_depth;
            pal_item = 0;
        });
        o_palitem = rt_override(0x803E29F8, "a draw item by index (R3: which item 803E2D30 loads)", [](PPCContext& c) {
            o_palitem(c);
            if (pal_depth) pal_item = c.r[3];
        });
        o_copydisp = rt_override(0x8049E0B0, "GXCopyDisp (R3: a frame's end, for the previous matrices)", [](PPCContext& c) {
            ++pal_copies;
            o_copydisp(c);
        });
        o_ldpos = rt_override(0x804A0D0C, "GXLoadPosMtxIndx (R3: the matrix's previous value first)", [](PPCContext& c) {
            if (pal_depth) pal_load(c.r[3] & 0xFFFF);
            o_ldpos(c);
        });
    }
    if (!std::getenv("SWBF3_NO_VIEW"))
        o_view = rt_override(0x803E2678, "the pass's view (+ into the FIFO for the renderer)", [](PPCContext& c) {
            o_view(c);
            if (video_wants_motion()) view_to_fifo();
        });
    // SWBF3_TRACE_AT=T: the GX commands of the first frame after T seconds to gxtrace_N.txt (as F12)
    if (const char* e = std::getenv("SWBF3_TRACE_AT"))
        std::thread([](double t) {
            std::this_thread::sleep_for(std::chrono::duration<double>(t));
            gx_trace_next_frame();
        }, std::atof(e)).detach();
    o_poll = rt_override(0x80468248, "inputHW_PollControllers (+ PC motion pulses)", [](PPCContext& c) {
        // a pulse holds for kHold polls: about 100 ms, as long as a real flick reads
        static uint32_t age[32];
        uint32_t fresh = g_pulse.exchange(0);
        g_active = 0;
        for (int i = 0; i < 32; ++i) {
            static const uint32_t hold = std::getenv("SWBF3_PULSE_HOLD") ? std::atoi(std::getenv("SWBF3_PULSE_HOLD")) : 6;
            if (fresh >> i & 1) age[i] = hold;
            if (age[i]) { g_active |= 1u << i; --age[i]; }
        }
        o_poll(c);
        static int n = 0;
        if (g_dev && std::getenv("SWBF3_INPUTLOG") && ++n % 30 == 0) {
            auto f = [](uint32_t k) { uint32_t u = ld32(ld32(g_dev + 0x10) + k * 0x14 + 4); float v; std::memcpy(&v, &u, 4); return (double)v; };
            rt_log("input: tilt x %.2f y %.2f z %.2f g %.2f; nunchuk x %.2f y %.2f z %.2f", f(102), f(103), f(104), f(108), f(105), f(106), f(107));
        }
        if (g_dev && g_active && std::getenv("SWBF3_INPUTLOG"))
            for (uint32_t k = 89; k <= 101; ++k) {
                uint32_t e = ld32(g_dev + 0x10) + k * 0x14;
                if (ld32(e + 4) || (ld32(e + 0xC) >> 30)) rt_log("input: after poll slot %u value %08X flags %08X", k, ld32(e + 4), ld32(e + 0xC));
            }
    });
    o_query = rt_override(0x8046AEE4, "inputHW_MotionQueryA (gestures from PC actions)", [](PPCContext& c) {
        answer(c, c.r[4] ? kNunchuk : kRemote, o_query);
    });
    o_queryb = rt_override(0x8046AF8C, "inputHW_MotionQueryB (Nunchuk rolls from PC actions)", [](PPCContext& c) {
        answer(c, c.r[4] ? kNunchukRoll : 2, o_queryb);
    });
    std::thread(motion_main).detach();
    // SWBF3_INPUTLOG=1: each device input the mapper asks for, once: its slot,
    // descriptor type and byte (what controls.res bound to it)
    if (std::getenv("SWBF3_INPUTLOG"))
        o_btn = rt_override(0x803AAE2C, "inputButtonPressed (log)", [](PPCContext& c) {
            uint32_t dev = c.r[4], n = c.r[5];
            o_btn(c);
            static bool once = false;
            g_dev = dev;
            if (dev && !once) {                 // the table of names: 8070EBB0
                once = true;
                for (uint32_t k = 0; k < ld32(dev + 0xC) && k < 128; ++k) {
                    uint32_t e = ld32(dev + 0x10) + k * 0x14, d = ld32(e + 0x10);
                    if (d) rt_log("input: slot %u (%s) type %u index %X value %f", k, guest_str(ld32(0x8070EBB0 + 4 * k)).c_str(),
                                  ld32(d), ld32(d + 0x40), (double)[&] { uint32_t u = ld32(e + 4); float f; std::memcpy(&f, &u, 4); return f; }());
                }
            }
            (void)n;
        });
    // SWBF3_PULSE="T:Q:ID;...": at T seconds, answer query Q (0 Remote gesture,
    // 1 Nunchuk gesture, 3 Nunchuk roll) ID, as an action would (tests)
    if (const char* e = std::getenv("SWBF3_PULSE"))
        std::thread([](std::string s) {
            auto t0 = std::chrono::steady_clock::now();
            for (size_t pos = 0; pos < s.size();) {
                size_t end = s.find(';', pos);
                double at = 0; int dev = 0, id = 0;
                if (std::sscanf(s.c_str() + pos, "%lf:%d:%d", &at, &dev, &id) == 3) {
                    std::this_thread::sleep_until(t0 + std::chrono::duration<double>(at));
                    rt_log("pulse: %.1f s: query %d id %d", at, dev, id);
                    if (dev == 8) {                 // twisted 1.5 s (id 0 left, 1 right)
                        video_inject_motion(0, 0, id ? 1.0f : -1.0f);
                        std::thread([] { std::this_thread::sleep_for(std::chrono::milliseconds(1500)); video_inject_motion(0, 0, 0); }).detach();
                    } else if (dev == 9) {                 // the stick held 1.5 s that way (id: left right up down)
                        static const float sx[4] = {-1, 1, 0, 0}, sy[4] = {0, 0, 1, -1};
                        video_inject_motion(sx[id & 3], sy[id & 3], 0);
                        std::thread([] { std::this_thread::sleep_for(std::chrono::milliseconds(1500)); video_inject_motion(0, 0, 0); }).detach();
                    } else
                        pulse(dev, id);
                }
                pos = end == std::string::npos ? s.size() : end + 1;
            }
        }, std::string(e)).detach();
    if (const char* f = std::getenv("SWBF3_SCRIPT_FILE")) std::thread(script_file_main, std::string(f)).detach();
    if (const char* s = std::getenv("SWBF3_SCRIPT")) std::thread(script_main, std::string(s)).detach();
    else if (!std::getenv("SWBF3_NO_PAD") && !std::getenv("SWBF3_SCRIPT_FILE")) std::thread(pad_main).detach();
    // The game's Remote-speaker alarm (OSSetPeriodicAlarm at 80462494: alarm
    // 80A3CBE0, every 405000 ticks = 150 Hz, handler 80463AC8, which for each of
    // 4 channels (80A3C9E0 + 0x80 n) pulls AX's Remote samples, ADPCM-encodes
    // them and sends them, 80466088). We have no Remote speaker: that alarm is
    // never armed, so nothing in the OS alarm queue points into its block.
    // Idea credit: SWBF3-PC 0.4.4 (stopping wii_remote_speaker_alarm); our code.
    o_periodic = rt_override(0x80485634, "OSSetPeriodicAlarm (the Remote speaker's 150 Hz alarm is never armed)", [](PPCContext& c) {
        static const bool log = std::getenv("SWBF3_ALARMLOG");   // (alarm, start r5:r6, period r7:r8, handler r9)
        if (log) rt_log("alarm: periodic %08X period %08X%08X handler %08X from %08X", c.r[3], c.r[7], c.r[8], c.r[9], c.lr);
        if (c.r[3] == 0x80A3CBE0 && c.r[9] == 0x80463AC8) return;
        o_periodic(c);
    });
    rt_override(0x80463AC8, "Remote speaker alarm handler (a no-op: second line, the alarm is never armed)", [](PPCContext&) {});
    // The OS handler tables in low memory: OSExceptionTable (80003000, 16
    // entries) and __OSInterruptHandlerTable (80003040, 32). On the other port
    // long matches clobbered entries with data ("OS callback pointer overwritten
    // with data", 0.5.0 spec). Before each interrupt dispatch every non-zero
    // entry must be a guest function; one that is not is logged (the first time
    // with the 256 bytes at 80003000; SWBF3_WATCH=80003000:80003100 names the
    // writer) and put back to its last good value (0 if it never had one).
    // 800030C0.. is OS data, not pointers: not checked. Idea credit: SWBF3-PC
    // 0.5.0 spec; our code.
    o_dispatch = rt_override(0x8048ACA4, "__OSDispatchInterrupt (handler tables checked first)", [](PPCContext& c) {
        static uint32_t good[48];
        for (int i = 0; i < 48; ++i) {
            uint32_t at = 0x80003000 + 4 * i, h = ld32(at);
            if (!h || ppc_lookup(h)) { good[i] = h; continue; }
            static bool said = false;
            rt_log("os: handler table entry %08X = %08X is not a guest function: restored to %08X", at, h, good[i]);
            if (!said) {
                said = true;
                for (uint32_t r = 0; r < 0x100; r += 32) {
                    char line[128];
                    int n = std::snprintf(line, sizeof line, "  %08X:", 0x80003000 + r);
                    for (uint32_t k = 0; k < 32; k += 4) n += std::snprintf(line + n, sizeof line - n, " %08X", ld32(0x80003000 + r + k));
                    rt_log("%s", line);
                }
            }
            st32(at, good[i]);
        }
        o_dispatch(c);
    });
    // W8: a saber hero on foot ran the way the stick pointed when it was
    // pressed, not where the camera faces. melee_component_bf::vf43 (8014FC04,
    // (this, out vec2)) builds the hero's move: locked on (8006B460), the
    // circling move; else, with flag 4 of this+0x20, it re-projects the stick
    // through 8013328C into the frame stored at the start of the move (+0x50
    // rows 0x40/0x20). Without that flag it only scales the stick, so the move
    // is relative to the hero's facing each frame. Locked on is unchanged (that
    // branch never reads the flag). Credit: the backlog W8 / SWBF3-PC 0.4.3's
    // hero_soldier_movement idea; our code.
    o_melee_move = rt_override(0x8014FC04, "melee_component_bf::vf43 (W8: hero moves relative to facing)", [](PPCContext& c) {
        uint32_t flags = c.r[3] + 0x20, v = ld32(flags);
        st32(flags, v & ~4u);
        o_melee_move(c);
        st32(flags, (ld32(flags) & ~4u) | (v & 4u));
    });
    // Blank hint icon: "Play as <hero>? [holocronSwitcherOn] to accept" is the
    // PS3/360 string; the Wii mapper has no rule of that name (the Wii takes the
    // hero through the holocron switcher: 1, then A), so nothing was drawn. The
    // hint expander (8006B980) copies a [tag] into a 32-byte name and asks
    // 803067F8 (mapper, name, ?, out, room, ?) to write the button's glyph; a
    // miss (0) on that name is asked again as "awarenessHolocronToggle".
    o_rule_button = rt_override(0x803067F8, "hint glyph writer (holocronSwitcherOn -> the Wii's 1 button)", [](PPCContext& c) {
        PPCContext in = c;
        o_rule_button(c);
        if (c.r[3] == 0 && in.r[4] && guest_str(in.r[4]) == "holocronSwitcherOn") {
            const char alias[] = "awarenessHolocronToggle";
            for (uint32_t i = 0; i < sizeof alias; ++i) st8(in.r[4] + i, (uint8_t)alias[i]);
            uint32_t lr = c.lr;
            c = in; c.lr = lr;
            o_rule_button(c);
            static bool said = false;
            if (!said) { said = true; rt_log("hint: [holocronSwitcherOn] -> %s", c.r[3] ? "the 1 button's glyph" : "still nothing"); }
        }
    });
    // Sound Setup's OUTPUT row (docs/qa_menus.md #5): the page callback
    // 800D86E8 (this, event) fills its widgets on event 4 (+0x134 of the
    // event) but never sets the toggle comm_MC_tggl21 (MONO/STEREO/5.1); on
    // save it looks the toggle up and drops it. The Wii's output is the
    // system setting (SYSCONF IPL.SND, stereo), so after the fill the toggle
    // shows entry 1, STEREO, through the same setter (80118F78 name, index).
    o_sound_page = rt_override(0x800D86E8, "Sound Setup page callback (OUTPUT shows STEREO)", [](PPCContext& c) {
        uint32_t event = ld32(c.r[4] + 0x134), lr = c.lr;
        o_sound_page(c);
        if (event != 4) return;
        c.r[3] = 0x8066B470; c.r[4] = 1;   // "comm_MC_tggl21", STEREO
        ppc_lookup(0x80118F78)(c);
        c.lr = lr;
    });
    // Engine plan P2: native disc reads. The engine reads through its own thin
    // layer (hwFileRead -> DVDReadPrio, hwStreamReadAsync -> DVDReadAsyncPrio,
    // Havok's reader -> DVDReadPrio); each went DVD SDK -> IPC -> wiikit's
    // emulated DI, completing after the reply latency (B8's race). Both reads
    // are now served from the host at once, on the calling thread: no IPC, no
    // callback. A stream read sets its "ready" flag (+0x44) itself, last, after
    // the bookkeeping the original does after its call: a completion delivered
    // before that store is what B8 lost. (A worker thread could beat that
    // store the same way, so it is synchronous.) Opens, seeks and closes stay
    // the game's own code (the guest FST lookup has no IPC).
    o_dvd_read_prio = rt_override(0x804A3CBC, "DVDReadPrio (native: read from the host, no IPC)", [](PPCContext& c) {
        uint32_t fi = c.r[3], dst = c.r[4], len = c.r[5], off = c.r[6];   // (DVDFileInfo*, addr, len, offset, prio)
        if ((int32_t)len <= 0 || dst < 0x80000000u || (uint64_t)dst + len > WIIKIT_MEM2_END) { o_dvd_read_prio(c); return; }
        uint64_t at = (uint64_t)(ld32(fi + 0x30) + (off >> 2)) << 2;   // as the SDK: startAddr + (offset >> 2), Wii words
        disc_read(at, host(dst), len);
        c.r[3] = len;
    });
    o_stream_read = rt_override(0x803F0A70, "hwStreamReadAsync (native: read now, then ready)", [](PPCContext& c) {
        uint32_t h = c.r[3], dst = c.r[4], off = c.r[5], size = c.r[6];  // (handle, dst, offset, size, prio)
        uint32_t e = h < 0x40 ? 0x8096F7F0 + h * 0x48 : h < 0x60 ? 0x809709F0 + (h - 0x40) * 0x48 : 0;
        uint32_t n = (size + 0x1F) & ~0x1Fu;
        if (!e || (dst & 0x1F) || dst < 0x80000000u || (uint64_t)dst + n > WIIKIT_MEM2_END) { o_stream_read(c); return; }
        uint32_t pos = ld32(e + 0x40) + off;                             // the stream's base + offset (hwFileSeek, set)
        disc_read(((uint64_t)ld32(e + 0x30) << 2) + pos, host(dst), n);
        st32(e + 0x3C, pos + n);
        st16(e + 0x44, 1);                                               // ready, as hwStreamReadCallback sets it
        c.r[3] = 1;
    });
    if (const char* w = std::getenv("SWBF3_WATCH")) write_watch(w);
    if (std::getenv("SWBF3_MEMWATCH")) std::thread(mem_watch).detach();
    if (std::getenv("SWBF3_MEMSITES"))
        std::thread([] { for (;;) { std::this_thread::sleep_for(std::chrono::seconds(30)); sites_dump(); } }).detach();
    if (std::getenv("SWBF3_GPWATCH")) {
        std::thread(gp_watch).detach();
        o_hang = ppc_hook("hwGpuHangCheck", [](PPCContext& c) {
            static int n = 0;
            if (c.f[1] > 0.5 && n++ < 5)
                rt_log("gpu-hang check: waited %.3f s, token %04X; cp rd %04X%04X wr %04X%04X bp %04X%04X", c.f[1],
                       ld16(c.r[3]), ppc_mmio_read(0xCC00003A, 2), ppc_mmio_read(0xCC000038, 2),
                       ppc_mmio_read(0xCC000036, 2), ppc_mmio_read(0xCC000034, 2), ppc_mmio_read(0xCC00003E, 2),
                       ppc_mmio_read(0xCC00003C, 2));
            o_hang(c);
        });
    }
    // A level load that runs the game heap dry crashes later at a small address
    // (the engine does not check): say so where it happens.
    o_alloc = rt_override(0x803A3134, "memAlloc's allocator (logs a failure)", [](PPCContext& c) {
        uint32_t size = c.r[3], heap = c.r[4], group = c.r[5], file = c.r[7], line = c.r[8], lr = c.lr;
        o_alloc(c);
        static const bool sites = std::getenv("SWBF3_MEMSITES");
        if (sites && c.r[3]) {
            std::lock_guard<std::mutex> lk(g_sites_mu);
            auto& b = g_sites[{file > 0x80000000 && file < 0x81800000 ? file : 0, line}];
            b.first += size; ++b.second;
        }
        static int n = 0;
        if (!c.r[3] && size && n++ < 20) {
            rt_log("memAlloc: %u bytes from heap %08X (group %08X) failed (%s:%u, called from %08X)", size, heap, group,
                   file > 0x80000000 && file < 0x81800000 ? guest_str(file).c_str() : "?", line, lr);
            if (n == 1 && std::getenv("SWBF3_MEMLOG"))   // the engine's allocator table, 0x28 bytes a handle
                for (uint32_t h = 0; h < 0x100; ++h) {
                    uint32_t e = 0x8082E098 + h * 0x28;
                    if (!ld32(e) && !ld32(e + 0x14)) continue;
                    std::string row;
                    for (uint32_t k = 0; k < 0x28; k += 4) { char b[12]; std::snprintf(b, sizeof b, " %08X", ld32(e + k)); row += b; }
                    rt_log("memAlloc: handle %02X:%s", h, row.c_str());
                }
        }
    }, true);
    o_expalloc = rt_override(0x804B188C, "MEMAllocFromExpHeapEx (logs a failure)", [](PPCContext& c) {
        uint32_t heap = c.r[3], size = c.r[4], lr = c.lr;
        o_expalloc(c);
        static int n = 0;
        if (!c.r[3] && size && n++ < 20) rt_log("MEMAllocFromExpHeapEx: %u bytes from %08X failed (called from %08X)", size, heap, lr);
    }, true);
    if (std::getenv("SWBF3_DVDLOG"))
        o_path_to_entry = ppc_hook("DVDConvertPathToEntrynum", [](PPCContext& c) {
            std::string path = guest_str(c.r[3]);
            o_path_to_entry(c);
            rt_log("dvd: %s -> %d", path.c_str(), (int32_t)c.r[3]);
        });
    if (std::getenv("SWBF3_RESLOG"))
        o_read = ppc_hook("fileRead", [](PPCContext& c) {        // (file, buf, size)
            uint32_t buf = c.r[4], n = c.r[5];
            o_read(c);
            rt_log("res: fileRead buf %08X size %X -> %08X, buf %08X %08X", buf, n, c.r[3], ld32(buf), ld32(buf + 4));
        });
    if (std::getenv("SWBF3_RESLOG"))
        o_reloc = ppc_hook("resRelocateFile", [](PPCContext& c) {
            uint32_t buf = c.r[3];
            rt_log("res: relocate %08X: %08X %08X %08X %08X", buf, buf ? ld32(buf) : 0, buf ? ld32(buf + 4) : 0,
                   buf ? ld32(buf + 8) : 0, buf ? ld32(buf + 12) : 0);
            o_reloc(c);
            rt_log("res: -> %08X", c.r[3]);
        });
    // B8: with wiikit's 50 us IPC replies about half the boots stalled in the
    // frontend load (the loader stopped issuing reads at a random file, IPC
    // idle). Most likely the race ios.cpp describes: a completion taken at an
    // interrupt check before the game marked its own request pending. With
    // 2 ms (still faster than the console's drive): 26 of 26 boots.
    ios_set_reply_latency(2000);
    // B12: entering a menu (Arcade) the engine sometimes writes a whole FIFO
    // lap (496 KiB) past its breakpoint; the CP's overflow interrupt then
    // suspends the GX thread, and the breakpoint, moved only by the retrace
    // callback once a frame is complete, never moves: a freeze (with the
    // audio silent) in about half the menu walks. Held on the host instead.
    if (!std::getenv("SWBF3_FIFO_OVERFLOW")) gx_set_fifo_overflow(false);
    // The engine draws "[ART] No lights setup" (80702D18) and "[ART] Only 1
    // directional light" (80702D30) over the picture when a scene's lighting
    // data is short (the shipped frontend, some maps): artists' debug text.
    // Emptied (SWBF3_ART_WARNINGS=1 keeps them).
    if (!std::getenv("SWBF3_ART_WARNINGS")) { st8(0x80702D18, 0); st8(0x80702D30, 0); }
    // The [ART] band (docs/qa_menus.md #7): the debug text overlay (803AE054,
    // from engineTick through 80380A28) still draws each line's 20 % black box
    // with the text emptied. It is not drawn (SWBF3_ART_WARNINGS=1 draws it).
    o_debug_text = rt_override(0x803AE054, "debug text overlay (the [ART] lines' box is not drawn)", [](PPCContext& c) {
        static const bool keep = std::getenv("SWBF3_ART_WARNINGS");
        if (keep) o_debug_text(c);
    });
    // KPADRead's body strides its samples by 0x84 (mulli r5, r30, 0x84 at
    // 804D1958): the Aug 2007 KPAD's KPADStatus.
    wpad_set_kpad_status_size(0x84);
    // The title asks to "reconnect the Nunchuk attachment" without one: it plays
    // Remote + Nunchuk (SWBF3_NO_NUNCHUK=1 to see the prompt).
    if (!std::getenv("SWBF3_NO_NUNCHUK")) wpad_set_nunchuk(true);
    // WPAD below the hooked API never starts: these would touch its
    // control blocks (WPADControlLed) or WUD (the clear-device callback).
    // Overrides by guest address (rt_override; switches in config/overrides.txt
    // or wiiboot --override ADDR=off). Each names the guest symbol it replaces.
    rt_override(0x804C5184, "WPADControlLed", [](PPCContext& c) { c.r[3] = 0; });   // WPAD_ERR_NONE
    rt_override(0x804C3854, "WPADSetClearDeviceCallback", [](PPCContext& c) { c.r[3] = 0; });   // no previous callback
    rt_override(0x804CF6A8, "KPADSetSensorHeight", [](PPCContext&) {});

    // docs/fixes.md #1. AIGroupBF::sub_8005942C (guest 8005942C) copies a route's
    // node chain (head at obj+8, next at node+8, ends at a null node or one whose
    // +4 is 0) into a new AI order. Its loop has no bound: a chain that loops back on
    // itself never ends (Polis Massa hang). Only the first count+1 <= 0x7D nodes are
    // stored, so a chain still running after 0x400 nodes is cut there; a sound chain
    // is never touched. r3 this, r4 &handle; the handle table is this+0x40.
    o_route_copy = rt_override(0x8005942C, "AIGroupBF::sub_8005942C", [](PPCContext& c) {
        uint32_t tab = c.r[3] + 0x40, h = c.r[4] ? ld32(c.r[4]) : 0;
        uint32_t idx = h >> 22, ent = h && idx < ld32(tab + 8) ? ld32(ld32(tab + 0xC) + idx * 4) : 0;
        uint32_t obj = ent && ld32(ent) == h ? ld32(ent + 4) : 0, head = obj ? ld32(obj + 8) : 0, n = head, k = 0;
        for (; n && ld32(n + 4); n = ld32(n + 8), ++k)
            if (k == 0x400) {
                st32(n + 8, 0);
                rt_log("fix: route chain at %08X still running after 0x400 nodes: cut (8005942C)", obj);
                break;
            }
        // The copy stores node i at slot count-i (count = head+0x2E) into a pool block it never clears,
        // and the order's consumer (802BCCCC) reads slots 1..count-1. A chain of fewer than count nodes
        // (stock routes have exactly count) leaves low slots as old data that it dereferences. If any
        // route is short, the count is made to fit the chain for the copy.
        uint16_t count = head ? ld16(head + 0x2E) : 0;
        bool fit = head && k < count;
        if (fit) {
            static int nf = 0;
            if (nf++ < 5) rt_log("fix: route at %08X lists %u nodes, chain has %u: count fitted (8005942C)", obj, count, k);
            st16(head + 0x2E, k);
        }
        o_route_copy(c);
        if (fit) st16(head + 0x2E, count);
    });
    // docs/fixes.md #3 probe: SWBF3_FIXLOG=1 logs each scoreboard menu creation.
    o_scoreboard = rt_override(0x8018BB54, "create_GUI_Menu_Scoreboard_BF", [](PPCContext& c) {
        if (std::getenv("SWBF3_FIXLOG")) rt_log("fix: GUI_Menu_Scoreboard_BF created");
        o_scoreboard(c);
    });
    // SWBF3_FONTLOG=1: each text fontDraw (803AFB60) draws, once per (text, three callers), so a
    // stray label can be traced to its widget (docs/qa_menus.md #3).
    if (std::getenv("SWBF3_FONTLOG")) {
        static PPCFunc o_font = rt_override(0x803AFB60, "fontDraw (SWBF3_FONTLOG)", [](PPCContext& c) {
            static std::set<std::string> seen;
            std::string s; uint32_t a = c.r[3];
            bool wide = a && ld8(a) == 0 && ld8(a + 1);
            for (int i = 0; a && i < 64; ++i) { uint32_t ch = wide ? ld16(a + 2 * i) : ld8(a + i); if (!ch) break; s += ch < 128 ? (char)ch : '?'; }
            uint32_t f1 = ld32(c.r[1]), f2 = f1 ? ld32(f1) : 0;
            char k[160]; std::snprintf(k, sizeof k, "%08X %08X %08X flags %X '%s'", c.lr, f1 ? ld32(f1 + 4) : 0, f2 ? ld32(f2 + 4) : 0, c.r[4], s.c_str());
            if (seen.insert(k).second) rt_log("font: %s", k);
            o_font(c);
        });
    }
    // Scoreboard "Hold" (docs/qa_menus.md #3): the pause scoreboard's layout (ingame.war) has two
    // text boxes, ingm_DC_text22/23, whose only text is STR_HOLD ("Hold"); nothing sets or hides
    // them, so they draw over the team tab headers ("Hold" over "Republic", a clipped "OLD" on the
    // right). CGuiMenuTextBox::Render (this; the box's name inline at +0x60) skips those two.
    o_textbox = rt_override(0x80287608, "CGuiMenuTextBox::Render (the scoreboard's two \"Hold\" boxes are not drawn)", [](PPCContext& c) {
        std::string name = guest_str(c.r[3] + 0x60);
        if (name == "ingm_DC_text22" || name == "ingm_DC_text23") return;
        o_textbox(c);
    });

    // docs/fixes.md #5 bot probe (SWBF3_BOTDUMP=1: hex dumps of the first brains).
    // CBFAIPilotState::NeedsToLand (8000772C) is really the AI brain's SetLabel(fmt, ...): the
    // debug text lands at brain+0x74. Every brain that sets a label is tracked.
    o_setlabel = rt_override(0x8000772C, "CBFAIPilotState::NeedsToLand (AI SetLabel)", [](PPCContext& c) {
        botprobe_label(c.r[3]);
        o_setlabel(c);
    });

    // docs/fixes.md W15 gc_one_move_each. 800889BC is the Galactic Conquest battle-result handler
    // (the symbol table calls it soundReallyStopAll). r3 = the GC manager, r4 = the winning team.
    // It ends by storing the next turn's player at this+0x17C: the winner, so a winner moves again.
    // Battlefront II alternated turns: the next player is the side that did not just move.
    o_gc_result = rt_override(0x800889BC, "GC battle-result handler", [](PPCContext& c) {
        uint32_t mgr = c.r[3], moved = ld32(mgr + 0x17C);
        o_gc_result(c);
        if (moved < 2) st32(mgr + 0x17C, 1 - moved);
    });

    // SWBF3_FXLOG=1: effects spawned by name (sub_800DEC24: r3 manager, r4 name; returns the handle),
    // each name's first spawn with its caller, then the totals every 2000 spawns.
    if (std::getenv("SWBF3_FXLOG"))
        o_fx_spawn = rt_override(0x800DEC24, "effect spawn by name (log)", [](PPCContext& c) {
            static std::map<std::string, int> n;
            static int total = 0;
            std::string name = c.r[4] ? guest_str(c.r[4]) : "?";
            uint32_t lr = c.lr;
            o_fx_spawn(c);
            if (n[name]++ == 0) rt_log("fx: first %s from %08X -> %08X", name.c_str(), lr - 4, c.r[3]);
            if (++total % 2000 == 0) {
                std::string s;
                for (auto& [k, v] : n) s += " " + k + "=" + std::to_string(v);
                rt_log("fx: %d spawns:%s", total, s.c_str());
            }
        });

    // docs/fixes.md explosion_effect_guard (switch 802E0C68). A projectile's explosion info keeps its
    // effect index at +0x14 = -1 until ticking_stone::sub_800F19D4's impact path fills it (800F1CD8);
    // a projectile that blows up by the other path first (sub_800F1DF4, 800F20D0) queues an explosion
    // with effect -1. CExplosionMgr::NewExplosion then indexes the effect table with -1 (802E0E3C) and
    // sub_800F66F8 reads through the heap header word: a crash. The game skips a -1 for the second
    // effect (802E0E78); the first one now gets the same skip: no smoke/flash, the explosion itself
    // (damage, sound) is unchanged.
    o_explosion = rt_override(0x802E0C68, "CExplosionMgr::NewExplosion (explosion_effect_guard)", [](PPCContext& c) {
        uint32_t req = c.r[4], mgr = ld32(0x8076A054);
        int32_t idx = (int32_t)ld32(req + 0x48);
        uint32_t ent = mgr && idx >= 0 ? ld32(ld32(mgr + 0x1C) + idx * 4) : 0;
        g_skip_effect = ent < 0x80000000u || ent >= 0x94000000u;
        static int n = 0;
        if (g_skip_effect && n++ < 5)
            rt_log("fix: explosion with effect index %d (type %d): its effect skipped (802E0C68)", idx, (int)ld32(req + 0x44));
        o_explosion(c);
        g_skip_effect = false;
    });
    // docs/fixes.md team_query_guard (switch 80046B0C). sub_80046B0C(mgr, team, sphere) fills the static
    // entity iterator 80754CA4 from mgr+0x74[team] and returns it, or NULL for a team above 1. Stock maps
    // have teams 0/1 only; the converted SWBF1/2 maps have locals (team 2+). Most callers test for NULL;
    // npc_gun_handling_component (8021260C) and CAIGrenadeReactState (8001A198) do not and crash reading
    // +0x19A. For those two an empty iterator is returned (the ctor's fields, count 0): no hits.
    o_team_query = rt_override(0x80046B0C, "team entity query (team_query_guard)", [](PPCContext& c) {
        if (c.r[4] <= 1 || (c.lr != 0x80212610 && c.lr != 0x8001A19C)) { o_team_query(c); return; }
        static int n = 0;
        if (n++ < 5) rt_log("fix: team %u entity query from %08X: empty iterator (80046B0C)", c.r[4], c.lr - 4);
        const uint32_t it = 0x80754CA4;
        st32(0x80754C94, ld32(0x80754C94) + 1);   // as the game's path does
        st32(it, 0x806A6B50); st32(it + 4, 0xFFFFFFFEu); st16(it + 0x198, 0xFFFE); st16(it + 0x19A, 0);
        c.r[3] = it;
    });
    // docs/fixes.md space_spawn_guard (switch 8009B850). When a player spawns at a command post flagged
    // for a vehicle (+0x1F0), the game mode calls CInSpaceSpawnMgr::CreateVehicleInSpace (8008F094). It
    // picks a vehicle class and looks its template up (801E028C, at 8009BAE8); the converted SWBF1/2
    // maps have no such template, the lookup returns NULL and the next call reads through it (8009BBE0).
    // Nothing has been created at that point, so the call is abandoned there with the game's own
    // "no vehicle" result (0, as at 8009BAD8): the player keeps the normal spawn.
    struct SpaceAbort {};
    static bool in_space = false;
    o_space_spawn = rt_override(0x8009B850, "CInSpaceSpawnMgr::CreateVehicleInSpace (space_spawn_guard)", [](PPCContext& c) {
        static PPCContext saved;
        saved = c;
        in_space = true;
        try { o_space_spawn(c); }
        catch (SpaceAbort&) {
            c = saved; c.r[3] = 0;
            static int n = 0;
            if (n++ < 5) rt_log("fix: space spawn vehicle has no template: no vehicle (8009B850)");
        }
        in_space = false;
    });
    o_vehicle_tpl = rt_override(0x801E028C, "vehicle template lookup (space_spawn_guard)", [](PPCContext& c) {
        uint32_t lr = c.lr;
        o_vehicle_tpl(c);
        if (in_space && lr == 0x8009BAEC && c.r[3] == 0) throw SpaceAbort{};
    });
    o_effect_slot = rt_override(0x800F66F8, "effect template slot (explosion_effect_guard)", [](PPCContext& c) {
        if (g_skip_effect && c.lr == 0x802E0E48) { c.r[3] = 0; return; }
        o_effect_slot(c);
    });
    o_effect_spawn = rt_override(0x800F649C, "effect spawn (explosion_effect_guard)", [](PPCContext& c) {
        if (g_skip_effect && c.lr == 0x802E0E74) { c.r[3] = 0; return; }   // the handle is discarded there
        o_effect_spawn(c);
    });

    // docs/fixes.md flak_bolts_hit (switch 800F1DF4). A flak bolt's fuse (ticking_stone::sub_800F1DF4,
    // state 2) bursts it as soon as a sample puts it within k_bf_turret_flakDetRange (8073F958, 12 m) of
    // its target (800F1EEC) or of any ship (800F1FD4), or once it is farther than last tick. A bolt
    // still closing on the hull bursts short of it. While it is inside but closing, the distances it
    // reads (sub_80006EC0, |a-b|^2) come back as exactly R^2: no burst; it bursts once it moves away
    // (the game's own "farther than last tick" test) or leaves. Closing = (T - P) . (P - prev) > 0.
    o_flak_tick = rt_override(0x800F1DF4, "ticking_stone flak fuse (flak_bolts_hit)", [](PPCContext& c) {
        static unsigned ticks = 0;
        if (c.r[4] == 2 && std::getenv("SWBF3_FIXLOG") && ticks++ % 5000 == 0) rt_log("fix: flak fuse ticks %u", ticks);
        g_flak = c.r[4] == 2;
        g_flak_hold = false;
        o_flak_tick(c);
        g_flak = false;
    });
    o_dist2 = rt_override(0x80006EC0, "|a-b|^2 (flak_bolts_hit, only inside 800F1DF4)", [](PPCContext& c) {
        uint32_t a = c.r[3], b = c.r[4], lr = c.lr;
        o_dist2(c);
        if (!g_flak) return;
        float r = ldf32(0x8073F958), r2 = r * r;
        auto closing = [](uint32_t bolt, uint32_t t) {   // bolt: its +0x38 position; t: a point
            float d = 0;
            for (int i = 0; i < 3; ++i) {
                float p = ldf32(bolt + 0x38 + 4 * i);
                d += (ldf32(t + 4 * i) - p) * (p - ldf32(bolt + 0x5C + 4 * i));
            }
            return d > 0;
        };
        static unsigned holds = 0;
        if (lr == 0x800F1ED8) {                  // d = |T - P|^2 (r3 T, r4 P = bolt+0x38)
            g_flak_hold = c.f[1] < r2 && closing(b - 0x38, a);
            if (g_flak_hold) c.f[1] = r2;
        } else if (lr == 0x800F1EEC) {           // |T - prev|^2: the "farther than last tick" test
            if (g_flak_hold) c.f[1] = r2;
        } else if (lr == 0x800F1FD4) {           // a ship S: |P - S|^2 (r3 P, r4 S)
            if (c.f[1] < r2 && closing(a - 0x38, b)) { c.f[1] = r2; g_flak_hold = true; }
        } else
            return;
        if (g_flak_hold && std::getenv("SWBF3_FIXLOG") && holds++ % 500 == 0) rt_log("fix: flak bolt held inside its fuse while closing (%u)", holds);
    });

    // docs/fixes.md ai_pilot_missiles (switch 8003B854). CBFAIPilotState::AttackTick takes the
    // secondary-fire branch (8003BDD4: sub_80041CA8(state, ship, 2), missiles or bombs) only when
    // state+0x1C4 >= 5 (8003BCB4), but +0x1C4 only approaches weapon+0x164 (8003BC3C), which stays
    // below 5, so Wii pilots never fire secondaries in an attack. Now, when a pilot has not fired one
    // for 45 s, one attack tick in 4 sees +0x1C4 = 5 at that compare; the game's other conditions
    // (random roll, its own secondary interval) still apply. The value is put back before the primary
    // path reads it (8003BCCC) and after the tick.
    o_attack = rt_override(0x8003B854, "CBFAIPilotState::AttackTick (ai_pilot_missiles)", [](PPCContext& c) {
        double now = now_s();
        uint32_t st = c.r[3];
        auto it = g_missile_last.find(st);
        if (it == g_missile_last.end()) it = g_missile_last.emplace(st, now - 30).first;   // a new pilot waits 15 s
        g_missile_st = now - it->second >= 45 && std::rand() % 4 == 0 ? st : 0;
        o_attack(c);
        if (g_missile_set) { stf32(st + 0x1C4, g_missile_val); g_missile_set = false; }
        g_missile_st = 0;
    });
    o_approach = rt_override(0x8001DBD8, "mathApproachf (ai_pilot_missiles at 8003BC3C)", [](PPCContext& c) {
        uint32_t p = c.r[3], lr = c.lr;
        o_approach(c);
        if (lr == 0x8003BC40 && std::getenv("SWBF3_FIXLOG")) {   // the secondary branch's gates, a few times
            static int k = 0;
            uint32_t st = p - 0x1C4;
            if (k++ % 2000 == 0)
                rt_log("fix: pilot attack gates: +0x1C4 %.2f, firePrimary%% %.2f, secondary interval %.1f, last %.1f, now %.1f, armed %d", ldf32(p),
                       ldf32(0x8073EEAC), ldf32(0x8073EEB0), [&] { uint64_t u = ld64(st + 0x238); double d; std::memcpy(&d, &u, 8); return d; }(),
                       [&] { uint64_t u = ld64(0x807F1950); double d; std::memcpy(&d, &u, 8); return d; }(), g_missile_st == st);
        }
        if (lr == 0x8003BC40 && g_missile_st && p == g_missile_st + 0x1C4) {
            g_missile_val = ldf32(p);
            g_missile_set = true;
            stf32(p, 5.0f);
        }
    });
    o_lead = rt_override(0x80044F18, "AI aim with lead (ai_pilot_missiles: primary path)", [](PPCContext& c) {
        if (g_missile_set && c.lr == 0x8003BCD0) { stf32(g_missile_st + 0x1C4, g_missile_val); g_missile_set = false; }
        o_lead(c);
    });
    o_fire = rt_override(0x80041CA8, "AI pilot fire (ai_pilot_missiles: secondary fired)", [](PPCContext& c) {
        if (c.lr == 0x8003BDE4 && c.r[5] == 2) {   // any attack-tick secondary (with the fix off too: the A/B count)
            g_missile_last[c.r[3]] = now_s();
            static unsigned n = 0;
            if (std::getenv("SWBF3_FIXLOG") && n++ % 20 == 0) rt_log("fix: AI pilot %08X fires a secondary (%u)", c.r[3], n);
        }
        o_fire(c);
    });

    // docs/fixes.md W2 ai_flying_sidestep. flying_vehicle_avoidance_mgr::vf11 (8004A2B4) turns a
    // pilot's retry side-step way into world space with 803871C8, a 4x4 point transform (out = M x
    // (v, 1): it adds the ship's position, M+0x30). At 8004A470 and 8004A544 the result is used as
    // a direction (ship pos + 50 x it), so the dodge aims at about 50 x the ship's position. Those
    // two calls get the rotation only. The third call (8004A60C) wants a point and is left alone.
    o_point_xform = rt_override(0x803871C8, "4x4 point transform (ai_flying_sidestep at 8004A470/8004A544)", [](PPCContext& c) {
        uint32_t out = c.r[3], m = c.r[4], lr = c.lr;
        o_point_xform(c);
        if (lr == 0x8004A610 && std::getenv("SWBF3_FIXLOG")) {   // the first dodge (a point; left as it is)
            static int k = 0;
            float d = std::hypot(ldf32(out) - ldf32(m + 0x30), ldf32(out + 4) - ldf32(m + 0x34), ldf32(out + 8) - ldf32(m + 0x38));
            if (k++ % 200 == 0) rt_log("fix: sidestep first dodge #%d, target %.0f m from the ship (a point: kept)", k, d);
        }
        if (lr != 0x8004A474 && lr != 0x8004A548) return;
        if (std::getenv("SWBF3_FIXLOG")) {
            static int k = 0;
            if (k++ < 20) rt_log("fix: sidestep retry at %08X: the game's way %.0f %.0f %.0f", lr - 4, ldf32(out), ldf32(out + 4), ldf32(out + 8));
        }
        for (int i = 0; i < 3; ++i) stf32(out + 4 * i, ldf32(out + 4 * i) - ldf32(m + 0x30 + 4 * i));
        static int n = 0;
        if (std::getenv("SWBF3_FIXLOG") && n++ < 20)
            rt_log("fix: sidestep way at %08X: ship at %.0f %.0f %.0f, way %.2f %.2f %.2f", lr - 4, ldf32(m + 0x30), ldf32(m + 0x34),
                   ldf32(m + 0x38), ldf32(out), ldf32(out + 4), ldf32(out + 8));
    });
}
RtGameLayer layer("swbf3", install);
}  // namespace
