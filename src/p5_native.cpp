// swbf3-recomp P5 (docs/p5_native.md): the game's draw list drawn from meshes the renderer keeps.
//
// 803E41DC is the game's own copy of GXCallDisplayList (two FIFO stores: opcode 0x40, then the list's
// address and size). Only the draw list's code calls it: 803E5264 (each draw item's mesh, from the
// flush 803E5E64) and 803E3ED4 (an item's material lists). The override writes opcode 0x41 instead,
// at the same place in the FIFO: wiikit's parser (src/render/gx_mesh.inc) then keeps the list's
// vertices on the GPU and draws them from there, and replays only the list's state commands.
// Off (config/overrides.txt 803E41DC=off, or --override 803E41DC=off): the original, every vertex
// decoded at every call.
//
// SWBF3_STATS=1 (or SWBF3_P5LOG=1): a "p5:" line each second with the share of the vertices and
// primitives that came from kept meshes.
#include "rt.h"
#include "ppc.h"
#include "video.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace {

PPCFunc o_call_dl;

void stats_main() {
    uint64_t last[9] = {}, gx_last[2] = {};
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        uint64_t m[11];
        gx_mesh_stats(m);
        uint64_t d[9];
        for (int i = 0; i < 9; ++i) d[i] = m[i] - last[i], last[i] = m[i];
        uint64_t g[2];
        gx_fifo_draw_stats(g);
        uint64_t fifo_prims = g[0] - gx_last[0], fifo_verts = g[1] - gx_last[1];
        gx_last[0] = g[0]; gx_last[1] = g[1];
        if (!d[0] && !fifo_prims) continue;
        // calls, hits, builds, fifo, changed, verts, prims, draws, mismatches
        double vshare = d[5] + fifo_verts ? 100.0 * (double)d[5] / (double)(d[5] + fifo_verts) : 0;
        double pshare = d[6] + fifo_prims ? 100.0 * (double)d[6] / (double)(d[6] + fifo_prims) : 0;
        rt_log("p5: %llu list calls/s: %llu kept, %llu built, %llu as before (%llu changed); vertices %.1f%% kept "
               "(%llu of %llu), primitives %.1f%% (%llu, as %llu draws); %llu lists, %.0f MB kept%s",
               (unsigned long long)d[0], (unsigned long long)d[1], (unsigned long long)d[2], (unsigned long long)d[3],
               (unsigned long long)d[4], vshare, (unsigned long long)d[5], (unsigned long long)(d[5] + fifo_verts), pshare,
               (unsigned long long)d[6], (unsigned long long)d[7], (unsigned long long)m[9], (double)m[10] / 1e6,
               m[8] ? " VERIFY MISMATCHES" : "");
    }
}

void install() {
    o_call_dl = rt_override(0x803E41DC, "GXCallDisplayList copy (P5: draw-list meshes kept on the GPU)", [](PPCContext& c) {
        st8(0xCC008000u, 0x41);
        st32(0xCC008000u, c.r[3]);
        st32(0xCC008000u, c.r[4]);
    });
    if (std::getenv("SWBF3_STATS") || std::getenv("SWBF3_P5LOG")) std::thread(stats_main).detach();
}
RtGameLayer layer("swbf3-p5", install);

}  // namespace
