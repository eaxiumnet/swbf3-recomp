// SWBF3 (Wii r2.91120a): the port's own layer over the wiikit runtime.
// Linked into wiiboot; what only this game needs goes here. Hooked names are
// listed in config/swbf3-hooks.txt (the recompiler gives each a slot).
#include "rt.h"
#include <cstdlib>
#include <string>

namespace {
PPCFunc o_path_to_entry, o_reloc, o_read;
std::string guest_str(uint32_t a) { std::string s; for (char ch; (ch = (char)ld8(a)); ++a) s += ch; return s; }

void install() {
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
