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
        rt_log("gpwatch: last rd %08X wraps %u cp rd %04X%04X wr %04X%04X%s", ld32(b + 0x24D0), ld32(b + 0x24D4),
               ppc_mmio_read(0xCC00003A, 2), ppc_mmio_read(0xCC000038, 2), ppc_mmio_read(0xCC000036, 2),
               ppc_mmio_read(0xCC000034, 2), s.c_str());
    }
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

void install() {
    if (const char* s = std::getenv("SWBF3_SCRIPT")) std::thread(script_main, std::string(s)).detach();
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
    // KPADRead's body strides its samples by 0x84 (mulli r5, r30, 0x84 at
    // 804D1958): the Aug 2007 KPAD's KPADStatus.
    wpad_set_kpad_status_size(0x84);
    // The title asks to "reconnect the Nunchuk attachment" without one: it plays
    // Remote + Nunchuk (SWBF3_NO_NUNCHUK=1 to see the prompt).
    if (!std::getenv("SWBF3_NO_NUNCHUK")) wpad_set_nunchuk(true);
    // WPAD below the hooked API never starts: these would touch its
    // control blocks (WPADControlLed) or WUD (the clear-device callback).
    ppc_hook("WPADControlLed", [](PPCContext& c) { c.r[3] = 0; });        // WPAD_ERR_NONE
    ppc_hook("WPADSetClearDeviceCallback", [](PPCContext& c) { c.r[3] = 0; });   // no previous callback
    ppc_hook("KPADSetSensorHeight", [](PPCContext&) {});
}
RtGameLayer layer("swbf3", install);
}  // namespace
