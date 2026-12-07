// SWBF3 (Wii r2.91120a): native audio (P4, docs/audio.md).
//
// Each feature is an override by guest address (config/overrides.txt,
// wiiboot --override ADDR=on|off), so it can be A/B tested against the
// recompiled original. Written from the observed game code (the recompiled
// bodies of the functions named below) and public AX/DSP knowledge; Dolphin's
// AX documentation was read as reference only, no code taken.
//
// Native AX (804AE064, 804B60C4): the game's AX library still keeps its
// voices and builds a command list each 3 ms frame (__AXOutNewFrame, called
// from its AI callback). The DSP is not booted: the list is mixed by the
// runtime's C++ mixer (wiikit ax.cpp) the moment the game mails its address,
// and the frame is marked done, as the DSP's resume callback would.
// The polyphase resampler uses our own windowed-sinc table, not Dolphin's
// dsp_coef.bin (SWBF3_AX_FILE_COEFS=1 keeps the file's).
//
// More voices (backlog A1; 804AC5A4, 804B1C60): the sound HW init asks AX
// for 40 voices; with 804AC5A4 on, AX and MIX get SWBF3_SOUND_VOICES (96).
// The engine still keeps 40 channel objects (80A3C450): growing that pool
// broke level loads, so a sound still gets at most 40 (docs/audio.md).
//
// Disc-stream slots (backlog A2; 8042653C, 8042681C, 8042CA64): 20 slots
// for sound streams in place of 15 (SWBF3_SOUND_STREAM_SLOTS; the sound HW
// keeps 20 stream records at 80A3C8D0, one a stream, so not more), and engines,
// ambience and effects may not take the last ones (SWBF3_SOUND_STREAM_RESERVE,
// 6) nor stream more than SWBF3_SOUND_STREAM_DUP_CAP (4) copies of one sound
// while fewer than half are free: lines, music and cutscenes keep a slot.
// Idea and numbers from SWBF3-PC 0.4.3 (CREDITS.md); the code is ours.
//
// SWBF3_AUDIOLOG=1: every 5 s, voices in use / peak / refused, the channel
// pool and the sound streams' slots in use.
#include "rt.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>

namespace {

uint32_t env_u32(const char* name, uint32_t def) { const char* v = std::getenv(name); return v ? (uint32_t)std::atoi(v) : def; }
const uint32_t kVoices = env_u32("SWBF3_SOUND_VOICES", 96);   // A1; the game asks for 40
uint32_t g_voices = 0;                               // what AXInitSpecifyMem was given (0: untouched)

// SDA (r13) variables of the AX output layer, from __AXOutInitDSP/__AXOutAiCallback/__AXDSP*Callback
constexpr int32_t kDspInitDone = -0x7000;            // set by __AXDSPInitCallback
constexpr int32_t kDspTaskDone = -0x7004;            // set by __AXDSPDoneCallback (the task ended)
constexpr int32_t kDspState = -0x6FF8;               // 0 busy, 1 idle (next AI callback mixes), 2 frame due

// ---- calling guest code from an override ---------------------------------------------------
uint32_t guest_call(PPCContext& c, uint32_t fn, uint32_t a0, uint32_t a1 = 0) {
    uint32_t r[32], lr = c.lr, ctr = c.ctr;
    uint8_t cr[32];
    std::memcpy(r, c.r, sizeof r);
    std::memcpy(cr, c.cr, sizeof cr);
    c.r[3] = a0;
    c.r[4] = a1;
    ppc_lookup(fn)(c);
    uint32_t ret = c.r[3];
    std::memcpy(c.r, r, sizeof r);
    std::memcpy(c.cr, cr, sizeof cr);
    c.lr = lr;
    c.ctr = ctr;
    return ret;
}
// hw::memAllocEx wrapper (803F0E68): the engine's own allocator, as the sound init uses it
uint32_t guest_alloc_zeroed(PPCContext& c, uint32_t size) {
    uint32_t p = guest_call(c, 0x803F0E68, size);
    if (p) std::memset(host(p), 0, size);
    return p;
}

// ---- our polyphase table --------------------------------------------------------------------
// 4 tables (the PB's coef select: 0, 1, 2 for the SDK's 8, 12 and 16 kHz
// filters; 3 unused) x 128 phases x 4 taps, Q15, big-endian order as the
// mixer reads it: taps on the 4 last input samples, oldest first, the output
// point between the 2nd and 3rd at the phase's fraction. Lanczos-2 windowed
// sinc, cut off at fc of the input's Nyquist, each phase normalised to 1.
void make_coefs(int16_t* out) {
    const double fc[4] = {0.5, 0.75, 1.0, 1.0};
    const double pi = 3.14159265358979323846;
    auto sinc = [&](double x) { return x == 0 ? 1.0 : std::sin(pi * x) / (pi * x); };
    for (int t = 0; t < 4; ++t)
        for (int ph = 0; ph < 128; ++ph) {
            double f = ph / 128.0, w[4], sum = 0;
            for (int j = 0; j < 4; ++j) {
                double d = (j - 1) - f;                  // distance of tap j from the output point
                w[j] = fc[t] * sinc(fc[t] * d) * sinc(d / 2);
                sum += w[j];
            }
            for (int j = 0; j < 4; ++j)
                out[t * 512 + ph * 4 + j] = (int16_t)std::lround(std::fmin(32767.0, 32768.0 * w[j] / sum));
        }
}

// ---- native AX: no DSP ----------------------------------------------------------------------
PPCFunc o_send_mail;
bool expect_list = false;
std::atomic<uint64_t> native_frames{0};

void ax_init_dsp(PPCContext& c) {                    // __AXOutInitDSP: the DSP task is never started
    st32(c.r[13] + kDspTaskDone, 0);
    st32(c.r[13] + kDspInitDone, 1);
    if (!std::getenv("SWBF3_AX_FILE_COEFS")) {
        static int16_t t[0x800];
        make_coefs(t);
        ax_set_coefs(t);
    }
    rt_log("audio: native AX (no DSP task), %s polyphase table", std::getenv("SWBF3_AX_FILE_COEFS") ? "the file's" : "our");
}

void dsp_send_mail(PPCContext& c) {                  // DSPSendMailToDSP(mail)
    uint32_t m = c.r[3];
    if ((m >> 16) == 0xBABE) { expect_list = true; return; }   // "a command list of N bytes follows"
    if (!expect_list) { o_send_mail(c); return; }
    expect_list = false;
    ax_command_list(m);                              // the frame, mixed now
    hw_ax_frame_mixed();
    ++native_frames;
    st32(c.r[13] + kDspState, 1);                    // done before the next AI block, as the resume callback marks it
}

// ---- A1: 96 voices --------------------------------------------------------------------------
PPCFunc o_ax_init_mem, o_mix_init;

void ax_init_specify_mem(PPCContext& c) {            // AXInitSpecifyMem(num, mem)
    if (c.r[3] < kVoices) {
        uint32_t mem = guest_alloc_zeroed(c, kVoices * 0x2E8);   // 0x2E8 a voice: 0x7440 / 40, as the game sizes it
        if (mem) { rt_log("audio: AX voices %u -> %u", c.r[3], kVoices); c.r[3] = kVoices; c.r[4] = mem; }
    }
    g_voices = c.r[3];
    o_ax_init_mem(c);
}

void mix_init(PPCContext& c) {                       // MIXInit(mem): 0x70 a voice, for AXGetMaxVoices voices
    if (g_voices > 40)
        if (uint32_t m = guest_alloc_zeroed(c, g_voices * 0x70)) c.r[3] = m;
    o_mix_init(c);
}

constexpr uint32_t kChannelPool = 0x80A3C450;        // the sound HW's 40 channels (80462358: 40 x 0xB8 at 80A3A790)
constexpr uint32_t kStreamRecPool = 0x80A3C8D0;      // its 20 records of 0x38 (80462368)

// ---- A2: more disc-stream slots -------------------------------------------------------------
// The sound streams' slots come from a category table in the DOL's data
// (806481D0, 0x28 bytes an entry, the count of categories at 80648240): "DSP
// streams" with 15 slots (+0x1C), "WSS streams" with none. The manager's
// init (8042653C) sums them into its slot array (*809BA414) and gives each
// slot its buffers; the allocator (8042681C) takes the first free slot in
// the sound's category. The old PC port's "15 stream slots all in use" is
// this table. With 8042653C on, the DSP streams get kStreamSlotCount.
constexpr uint32_t kStreamCats = 0x806481D0, kStreamMgr = 0x809BA410, kStreamSlots = kStreamMgr + 4;
const uint32_t kStreamSlotCount = env_u32("SWBF3_SOUND_STREAM_SLOTS", 20);
const uint32_t kReserve = env_u32("SWBF3_SOUND_STREAM_RESERVE", 6), kDupCap = env_u32("SWBF3_SOUND_STREAM_DUP_CAP", 4);
PPCFunc o_stream_init;
std::unordered_map<uint32_t, bool> g_refusable;      // sound desc -> may be refused (8042681C)
void stream_mgr_init(PPCContext& c) {
    rt_log("audio: sound stream manager init");
    g_refusable.clear();                             // (runs once, at boot)
    if (std::strcmp(guest_cstr(ld32(kStreamCats)).c_str(), "DSP streams") == 0 && ld32(kStreamCats + 0x1C) < kStreamSlotCount) {
        rt_log("audio: DSP stream slots %u -> %u", ld32(kStreamCats + 0x1C), kStreamSlotCount);
        st32(kStreamCats + 0x1C, kStreamSlotCount);
    }
    o_stream_init(c);
}

// Which streams may be refused: the path the localiser (8042CA64: (desc,
// buf)) builds for a sound decides it. Lines (english/), music and
// cutscenes never are; engines, ambience and effects may be.
// shortcut: a sound's first stream is never refused (its path is learnt
// when it opens); classify from the sound's own record once that is decoded.
PPCFunc o_localise, o_stream_alloc;
std::atomic<int> streams_refused{0};
bool refusable_path(const std::string& p) {
    for (const char* k : {"/english/", "music", "cutscene", "/speech/"})
        if (p.find(k) != std::string::npos) return false;
    return true;
}
void localise(PPCContext& c) {
    uint32_t desc = c.r[3], buf = c.r[4];
    o_localise(c);
    g_refusable[desc] = refusable_path(guest_cstr(buf));
}
// (?, ?, desc, kind): a free slot of the sound's category, or 0. When fewer
// than half the slots are free, an engine/ambience/effect stream is refused
// if kReserve or fewer are free or kDupCap copies of it already stream.
void stream_alloc(PPCContext& c) {
    uint32_t desc = c.r[5];
    auto it = desc ? g_refusable.find(desc) : g_refusable.end();
    if (it != g_refusable.end() && it->second && (kReserve || kDupCap)) {
        uint32_t total = ld32(kStreamMgr + 0xC), slots = ld32(kStreamMgr + 4), recs = ld32(kStreamMgr + 8);
        uint32_t used = 0, dups = 0;
        for (uint32_t i = 0; slots && recs && i < total && i < 256; ++i)
            if (ld32(slots + 4 * i)) { ++used; dups += ld32(recs + 12 * i + 4) == desc; }
        uint32_t free = total - used;
        bool reserve = kReserve && free <= kReserve, dup = kDupCap && dups >= kDupCap;
        if (2 * free < total && (reserve || dup)) {
            if (!dup) g_refusable.erase(it);         // its path is learnt again at its next open
            if (++streams_refused % 50 == 1)
                rt_log("audio: stream refused (%u of %u slots free, %u copies of it); %d so far", free, total, dups, streams_refused.load());
            c.r[3] = 0;
            return;
        }
    }
    o_stream_alloc(c);
}

// ---- SWBF3_AUDIOLOG -------------------------------------------------------------------------
PPCFunc o_acquire, o_free;
std::atomic<int> live{0}, peak{0}, refused{0};

void stats_main() {
    int speak = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(5));
        uint32_t slots = ld32(kStreamSlots), total = ld32(kStreamMgr + 0xC);
        int used = 0;
        for (uint32_t i = 0; slots && i < total && i < 256; ++i) used += ld32(slots + 4 * i) != 0;
        speak = std::max(speak, used);
        rt_log("audiolog: voices %d (peak %d, refused %d); channels free %u of %u; stream slots %d/%u (peak %d, refused %d); "
               "stream records free %u of %u; native frames %llu", live.load(), peak.load(), refused.load(),
               ld32(kChannelPool + 0x8), ld32(kChannelPool + 0xC), used, total, speak, streams_refused.load(),
               ld32(kStreamRecPool + 0x8), ld32(kStreamRecPool + 0xC), (unsigned long long)native_frames.load());
    }
}

void install() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);       // --quit-after ends with _Exit: keep every log line
    o_send_mail = rt_override(0x804B60C4, "DSPSendMailToDSP (native AX: mix the list now)", dsp_send_mail);
    rt_override(0x804AE064, "__AXOutInitDSP (native AX: no DSP task)", ax_init_dsp);
    o_ax_init_mem = rt_override(0x804AC5A4, "AXInitSpecifyMem (96 voices)", ax_init_specify_mem, false);
    o_mix_init = rt_override(0x804B1C60, "MIXInit (table for the voice count)", mix_init, false);
    o_stream_init = rt_override(0x8042653C, "sound stream manager init (20 DSP stream slots)", stream_mgr_init);
    o_stream_alloc = rt_override(0x8042681C, "sound stream slot allocator (reserve 6, 4 copies at most)", stream_alloc);
    o_localise = rt_override(0x8042CA64, "sound stream path (learns which streams may be refused)", localise);
    if (std::getenv("SWBF3_AUDIOLOG")) {
        o_acquire = ppc_hook("AXAcquireVoice", [](PPCContext& c) {
            o_acquire(c);
            if (!c.r[3]) { ++refused; return; }
            int n = ++live;
            for (int p = peak; n > p && !peak.compare_exchange_weak(p, n);) {}
        });
        o_free = ppc_hook("AXFreeVoice", [](PPCContext& c) { --live; o_free(c); });
        std::thread(stats_main).detach();
    }
}
RtGameLayer layer("swbf3-audio", install);

}  // namespace
