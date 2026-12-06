// SWBF3 (Wii r2.91120a): the port's own layer over the wiikit runtime.
// Linked into wiiboot; what only this game needs goes here. Hooked names are
// listed in config/swbf3-hooks.txt (the recompiler gives each a slot).
#include "rt.h"
#include "video.h"
#include <cstring>
#include <cstdlib>
#include <string>
#include <thread>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#endif

namespace {
PPCFunc o_path_to_entry, o_reloc, o_read, o_hang;
std::string guest_str(uint32_t a) { std::string s; for (char ch; (ch = (char)ld8(a)); ++a) s += ch; return s; }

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
        bool active = c.connected && (b || std::hypot(c.lx, c.ly) > 0 || std::hypot(c.rx, c.ry) > 0);
        auto now = std::chrono::steady_clock::now();
        if (active) last_input = now;
        bool use = c.connected && now - last_input < std::chrono::seconds(3);
        if (use) {
            video_inject(b, true, c.rx * 0.98f, -c.ry * 0.98f);   // pointer y grows downwards
            video_inject_stick(c.lx, c.ly);
        } else if (was) {
            video_inject(0, false, 0, 0);
            video_inject_stick(0, 0);
        }
        was = use;
    }
}

#ifdef SWBF3_PGO_GEN
extern "C" void __gcov_dump(void);
#endif

void install() {
#ifdef SWBF3_PGO_GEN      // the runtime leaves with _Exit, so write the profile by hand (see CMakeLists SWBF3_PGO)
    if (const char* s = std::getenv("SWBF3_PGO_DUMP"))
        std::thread([d = std::atof(s)] { std::this_thread::sleep_for(std::chrono::duration<double>(d)); __gcov_dump(); rt_log("pgo: profile written"); }).detach();
#endif
    if (std::getenv("SWBF3_STATS")) { std::setvbuf(stdout, nullptr, _IONBF, 0); std::thread(stats_main).detach(); }
    if (const char* s = std::getenv("SWBF3_SCRIPT")) std::thread(script_main, std::string(s)).detach();
    else if (!std::getenv("SWBF3_NO_PAD")) std::thread(pad_main).detach();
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
}
RtGameLayer layer("swbf3", install);
}  // namespace
