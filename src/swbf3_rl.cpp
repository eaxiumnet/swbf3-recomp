// SWBF3 (Wii r2.91120a): the reinforcement-learning bridge (docs/rlgym.md).
//
// SWBF3_RL=NAME opens a shared-memory block "Local\swbf3rl_NAME" (layout: tools/swbf3gym/bridge.py,
// RlShared below; version kRlVersion). Once per game frame, on the game thread (from the
// inputHW_PollControllers override in swbf3_layer.cpp), the bridge
//   * reads every active soldier (CPlayerMgr's player-or-bot table) into the block: prop, team,
//     position, facing, health, alive, local player, input mapper, AI label;
//   * in lockstep mode (the agent sets lockstep and frame_skip), every frame_skip frames publishes
//     an observation, stops guest time (os_clock_pause) and waits for the agent's action;
//   * applies the agents' actions: an agent owns a player-table slot whose input mapper reads
//     (CPlayerInputMapper::GetFloat, the mapper's button read) are answered from the action, so a
//     policy plays that soldier through the same named inputs (moveFB, lookLR, weaponFire...)
//     the game's controls.res binds; raw Remote buttons (spawn screen, menus) go to wiiboot's
//     input as a script would.
// Structures (guest addresses, from the decompile of main.dol; see docs/rlgym.md "Game structures"):
//   CPlayerMgr*  = *(8076A030); table of 0x24 player data entries at mgr+0xF0; mgr+0x270 != 0: active
//   prop         = CPlayerMgr::GetNthActivePlayerOrBot(mgr, n) (80154F30), n < sub_802086D8(mgr)
//   pd           = *(prop+0xE4); its slot = *(pd+0x10) ^ 0xABCDABCD
//   mapper       = *(*(pd2+0x70)+0x4EC), pd2 = the table entry of that slot (sub_80067D30)
//   health       = sub_80013C24(prop) ('hlth' component): +0x80 health, +0x8C max, +0x40 flags
//   local player = CPlayerMgr::IsPropALocalPlayer(mgr, prop) (80299EA0)
//   transform    = *(prop+0x108): 4x4 matrix rows at +0xA0 (see kXf*), position row at kXfPos
#include "rt.h"
#include "video.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

void rl_frame(PPCContext& c);          // swbf3_layer.cpp's PollControllers override calls this
void rl_install();

namespace {
constexpr uint32_t kRlVersion = 1;
constexpr int kMaxSoldiers = 64, kMaxCps = 32, kMaxAgents = 8;

// ---- shared block (mirror in tools/swbf3gym/bridge.py) -------------------------------------
#pragma pack(push, 4)
struct RlSoldier {
    uint32_t slot, prop, pd, mapper;
    int32_t team;                      // -1 unknown
    uint32_t flags;                    // 1 alive, 2 local player, 4 has AI label, 8 agent-controlled, 16 position valid
    float pos[3], fwd[3], vel[3];
    float hp, hp_max;
    uint32_t hflags;                   // health component flags (+0x40)
    uint32_t ai_state;                 // AI state object that last set a label for this soldier, 0 none
    char label[32];
};
struct RlCp {
    uint32_t prop;
    int32_t team;
    float pos[3];
    uint32_t flags;                    // 1 position valid
};
struct RlAction {
    int32_t slot;                      // player-table slot this agent drives; -1 none; -2 the local player
    uint32_t buttons;                  // kB*: fire, alt fire, jump, crouch, sprint, melee, use, zoom
    float move_fb, move_lr, look_lr, look_ud;
    uint32_t wii_buttons;              // raw Remote buttons for menus / spawn screen (A = 0x0800)
    uint32_t pad[3];
};
struct RlShared {
    uint32_t magic, version, size;
    uint32_t frame;                    // game frames seen
    uint32_t seq_obs, seq_act;         // the game bumps seq_obs at each step; the agent sets seq_act = seq_obs
    uint32_t lockstep, frame_skip;     // set by the agent
    uint32_t n_soldiers, n_cps, local_slot;
    uint32_t match;                    // 1 once soldiers exist
    double guest_time, wall_time, skipped_time;
    uint32_t kills, spawns;            // event counters (CHealthComponent::Kill, CSpawnProp spawns)
    uint32_t quit;                     // agent: 1 = leave the process
    uint32_t fast;                     // agent: 1 = fast clock (idle and frame-end waits skipped)
    RlAction act[kMaxAgents];
    RlSoldier sol[kMaxSoldiers];
    RlCp cp[kMaxCps];
};
#pragma pack(pop)
enum : uint32_t { kBFire = 1, kBAltFire = 2, kBJump = 4, kBCrouch = 8, kBSprint = 16, kBMelee = 32, kBUse = 64,
                  kBZoom = 128, kBReload = 256 };

RlShared* g_sh = nullptr;
RlShared g_local;                      // without SWBF3_RL: the census still runs (SWBF3_RL_LOG)
bool g_log = false;
uint32_t kXfOff = 0x108, kXfPos = 0xD0, kXfFwd = 0xC0;   // CPs: transform pointer, its position and forward rows
uint32_t kPos = 0x1B0, kFwd = 0x1E8;                     // soldiers: position, facing candidate (docs/rlgym.md)
auto g_wall0 = std::chrono::steady_clock::now();

// ---- guest calls ------------------------------------------------------------------------------
// On the game thread inside an override: a copy of the registers, interrupts off (no reschedule
// inside), the stack pointer below the caller's frame.
uint32_t gcall(PPCContext& c, uint32_t fn, uint32_t a0, uint32_t a1 = 0) {
    PPCContext x = c;
    x.r[1] = (c.r[1] - 0x200) & ~0xFu;
    x.r[3] = a0;
    x.r[4] = a1;
    x.msr &= ~0x8000u;
    x.lr = 0;
    ppc_call_indirect(x, fn);
    return x.r[3];
}
bool guest_ptr(uint32_t a) { return a >= 0x80000000u && a < 0x81800000u || (a >= 0x90000000u && a < 0x94000000u); }
float ldf(uint32_t a) { uint32_t u = ld32(a); float f; std::memcpy(&f, &u, 4); return f; }
std::string gstr(uint32_t a, size_t max = 64) {
    std::string s;
    if (!guest_ptr(a)) return s;
    for (char ch; s.size() < max && (ch = (char)ld8(a)); ++a) s += ch;
    return s;
}

// ---- AI labels (AI state SetLabel, 8000772C): state -> soldier ------------------------------------
// origin/fixes' bot probe overrides the same address; merge both into one override if the branches meet.
struct AiState { uint32_t state, c, t; double seen; };
std::unordered_map<uint32_t, AiState> g_ai;          // by state object
PPCFunc o_setlabel, o_getfloat, o_button, o_onfoot, o_kill, o_spawn, o_fspawn, o_cp, o_getbool, o_tick;

// ---- agents -----------------------------------------------------------------------------------
struct Agent { uint32_t mapper = 0, prop = 0; RlAction a{}; bool on = false; };
Agent g_agent[kMaxAgents];
std::unordered_map<uint32_t, int> g_mapper_agent;     // mapper -> agent index (this frame's)
std::unordered_map<uint32_t, int> g_name_kind;        // guest name pointer -> input kind
enum { kNone = -1, kMoveFB, kMoveLR, kLookLR, kLookUD, kBtnBase = 100 };
// mapper input names (controls.res) -> action fields; buttons by kB* bit
int name_kind(uint32_t p) {
    auto it = g_name_kind.find(p);
    if (it != g_name_kind.end()) return it->second;
    std::string n = gstr(p);
    static const struct { const char* n; int k; } tab[] = {
        {"moveFB", kMoveFB}, {"moveLR", kMoveLR}, {"lookLR", kLookLR}, {"lookUD", kLookUD},
        {"weaponFire", kBtnBase + 0}, {"fire", kBtnBase + 0}, {"secondaryFire", kBtnBase + 1},
        {"jump", kBtnBase + 2}, {"crouch", kBtnBase + 3}, {"playerSprint", kBtnBase + 4},
        {"fireMeleeWeapon", kBtnBase + 5}, {"melee", kBtnBase + 5}, {"use", kBtnBase + 6},
        {"zoom", kBtnBase + 7}, {"reload", kBtnBase + 8}};
    int k = kNone;
    for (auto& t : tab) if (n == t.n) k = t.k;
    g_name_kind[p] = k;
    if (g_log) rt_log("rl: input name %08X '%s' -> %d", p, n.c_str(), k);
    return k;
}
// SWBF3_RL_LOG: each (mapper, name) read once, to learn the vocabulary and which mappers are read
std::map<std::pair<uint32_t, uint32_t>, uint32_t> g_reads;
void note_read(uint32_t mapper, uint32_t name, const char* kind) {
    if (!g_log) return;
    if (g_reads[{mapper, name}]++ == 0) rt_log("rl: %s read: mapper %08X name %08X '%s'", kind, mapper, name, gstr(name).c_str());
}

// ---- the census -------------------------------------------------------------------------------
struct Track { float pos[3]; uint32_t frame; };
std::unordered_map<uint32_t, Track> g_track;          // by prop: last position, for velocity
std::unordered_map<uint32_t, uint32_t> g_cps;         // CP prop -> last frame seen ticking
std::unordered_map<uint32_t, uint32_t> g_ticked;      // soldier prop (CBFPlayerProp::Tick) -> last frame seen ticking

void census(PPCContext& c, RlShared& s) {
    uint32_t mgr = ld32(0x8076A030);
    s.n_soldiers = 0;
    s.local_slot = 0xFFFFFFFFu;
    if (!guest_ptr(mgr) || !ld8(mgr + 0x270)) { g_ticked.clear(); return; }
    // AI state -> soldier: the state's C (state+0xB4) is matched against the prop
    std::unordered_map<uint32_t, const AiState*> by_c;
    for (auto& [k, a] : g_ai) by_c[a.c] = &a;
    uint32_t m = 0;
    for (auto tk = g_ticked.begin(); tk != g_ticked.end() && m < (uint32_t)kMaxSoldiers;) {
        uint32_t prop = tk->first;
        if (s.frame - tk->second > 30) { g_track.erase(prop); tk = g_ticked.erase(tk); continue; }   // gone
        ++tk;
        RlSoldier& o = s.sol[m++];
        std::memset(&o, 0, sizeof o);
        o.prop = prop;
        o.team = -1;
        o.pd = ld32(prop + 0xE4);
        uint32_t slot = guest_ptr(o.pd) ? (ld32(o.pd + 0x10) ^ 0xABCDABCDu) : 0xFFFFFFFFu;
        o.slot = slot < 0x24 ? slot : 0xFFFFFFFFu;
        if (slot < 0x24) {
            uint32_t e = ld32(mgr + 0xF0 + slot * 4);
            uint32_t pers = guest_ptr(e) ? ld32(e + 0x70) : 0;
            o.mapper = guest_ptr(pers) ? ld32(pers + 0x4EC) : 0;
        }
        uint32_t hc = gcall(c, 0x80013C24, prop);
        if (guest_ptr(hc)) {
            o.hp = ldf(hc + 0x80);
            o.hp_max = ldf(hc + 0x8C);
            o.hflags = ld32(hc + 0x40);
            if (!(o.hflags & 0x200)) o.flags |= 1;          // CHealthComponent::Kill sets 0x200
        }
        if (gcall(c, 0x80299EA0, mgr, prop) & 0xFF) { o.flags |= 2; s.local_slot = o.slot; }
        for (int k = 0; k < 3; ++k) { o.pos[k] = ldf(prop + kPos + 4 * k); o.fwd[k] = ldf(prop + kFwd + 4 * k); }
        if (std::isfinite(o.pos[0]) && std::isfinite(o.pos[2]) && std::fabs(o.pos[0]) < 1e5f && std::fabs(o.pos[2]) < 1e5f) o.flags |= 16;
        auto& tr = g_track[prop];
        if (tr.frame && s.frame > tr.frame && (o.flags & 16)) {
            float dt = (float)(s.frame - tr.frame) / 60.0f;
            for (int k = 0; k < 3; ++k) o.vel[k] = (o.pos[k] - tr.pos[k]) / dt;
        }
        std::memcpy(tr.pos, o.pos, sizeof tr.pos);
        tr.frame = s.frame;
        auto it = by_c.find(prop);
        if (it != by_c.end()) {
            o.ai_state = it->second->state;
            o.flags |= 4;
            std::snprintf(o.label, sizeof o.label, "%s", gstr(it->second->state + 0x74, 31).c_str());
        }
        for (int a = 0; a < kMaxAgents; ++a)
            if (g_agent[a].on && g_agent[a].prop == prop) o.flags |= 8;
    }
    s.n_soldiers = m;
    s.match = m > 0;
    uint32_t k = 0;
    for (auto it = g_cps.begin(); it != g_cps.end() && k < (uint32_t)kMaxCps;) {
        if (s.frame - it->second > 120) { it = g_cps.erase(it); continue; }
        RlCp& o = s.cp[k++];
        std::memset(&o, 0, sizeof o);
        o.prop = it->first;
        o.team = -1;
        uint32_t xf = ld32(it->first + kXfOff);
        if (guest_ptr(xf)) {
            for (int j = 0; j < 3; ++j) o.pos[j] = ldf(xf + kXfPos + 4 * j);
            if (std::isfinite(o.pos[0])) o.flags |= 1;
        }
        ++it;
    }
    s.n_cps = k;
}

// SWBF3_RL_LOG: discovery dumps, once, when the match has soldiers (docs/rlgym.md: how the fields were found)
void discover(PPCContext& c, RlShared& s) {
    static int done = 0;
    if (!g_log || done >= 3 || s.n_soldiers < 4) return;
    static uint32_t first_frame = s.frame;
    if (s.frame - first_frame < (uint32_t)(done * 600 + 300)) return;   // 5 s, 15 s, 25 s into the match
    ++done;
    for (uint32_t i = 0; i < s.n_soldiers && i < 6; ++i) {
        const RlSoldier& o = s.sol[i];
        rt_log("rl: soldier %u slot %u prop %08X pd %08X mapper %08X flags %X hp %.1f/%.1f hflags %08X pos %.2f %.2f %.2f ai %08X '%s'",
               i, o.slot, o.prop, o.pd, o.mapper, o.flags, o.hp, o.hp_max, o.hflags, o.pos[0], o.pos[1], o.pos[2], o.ai_state, o.label);
        std::string line;
        char b[16];
        for (uint32_t k = 0; k < 0x400; k += 4) {
            if (k % 64 == 0) { if (!line.empty()) rt_log("rl:  prop+%03X %s", k - 64, line.c_str()); line.clear(); }
            std::snprintf(b, sizeof b, "%08X ", ld32(o.prop + k));
            line += b;
        }
        rt_log("rl:  prop+3C0 %s", line.c_str());
        uint32_t xf = ld32(o.prop + kXfOff);
        if (guest_ptr(xf)) {
            line.clear();
            for (uint32_t k = 0x80; k < 0x140; k += 4) { std::snprintf(b, sizeof b, "%.2f ", (double)ldf(xf + k)); line += b; }
            rt_log("rl:  xf %08X +80..140: %s", xf, line.c_str());
        }
    }
    // the bot entries' fields that point at an object shaped like the local player's prop (a float vec at
    // +0x1B0 and a radius-like float at +0x1BC, as the player prop has)
    for (uint32_t i = 0; i < s.n_soldiers && i < 8; ++i) {
        uint32_t b = s.sol[i].prop;
        std::string hit;
        for (uint32_t off = 0; off < 0x400; off += 4) {
            uint32_t p = ld32(b + off);
            if (!guest_ptr(p)) continue;
            uint32_t r = ld32(p + 0x1BC);
            if (r >= 0x42000000u && r < 0x44800000u && std::isfinite(ldf(p + 0x1B0))) {
                char t[96];
                std::snprintf(t, sizeof t, " +%X->%08X(%.1f %.1f %.1f r%.0f)", off, p, (double)ldf(p + 0x1B0), (double)ldf(p + 0x1B4),
                              (double)ldf(p + 0x1B8), (double)ldf(p + 0x1BC));
                hit += t;
            }
        }
        rt_log("rl: entry %u %08X: %s", i, b, hit.c_str());
    }
    // the AI states' C and T (the bot probe's soldier and transform) against the props
    int shown = 0;
    for (auto& [k, a] : g_ai) {
        if (shown++ >= 6) break;
        std::string hit;
        for (uint32_t i = 0; i < s.n_soldiers; ++i) {
            uint32_t p = s.sol[i].prop;
            if (p == a.c) hit += " C=prop" + std::to_string(i);
            for (uint32_t off = 0; off < 0x400; off += 4) {
                if (ld32(p + off) == a.c) { char t[48]; std::snprintf(t, sizeof t, " prop%u+%X=C", i, off); hit += t; }
                if (ld32(p + off) == a.t) { char t[48]; std::snprintf(t, sizeof t, " prop%u+%X=T", i, off); hit += t; }
            }
        }
        rt_log("rl: ai state %08X C %08X T %08X pos %.2f %.2f %.2f '%s'%s", a.state, a.c, a.t, (double)ldf(a.t + 0xF0),
               (double)ldf(a.t + 0xF4), (double)ldf(a.t + 0xF8), gstr(a.state + 0x74, 31).c_str(), hit.c_str());
    }
    rt_log("rl: %zu command posts ticking", g_cps.size());
}

void apply_agents(RlShared& s) {
    g_mapper_agent.clear();
    uint32_t wii = 0;
    for (int a = 0; a < kMaxAgents; ++a) {
        Agent& g = g_agent[a];
        g.a = s.act[a];
        g.on = false;
        wii |= g.a.wii_buttons;
        int32_t want = g.a.slot == -2 ? (int32_t)s.local_slot : g.a.slot;
        if (want < 0) continue;
        for (uint32_t i = 0; i < s.n_soldiers; ++i)
            if ((int32_t)s.sol[i].slot == want) {
                g.on = true;
                g.prop = s.sol[i].prop;
                g.mapper = s.sol[i].mapper;
                if (g.mapper) g_mapper_agent[g.mapper] = a;
                s.sol[i].flags |= 8;
            }
    }
    static uint32_t last_wii = 0;
    if (wii != last_wii) { video_inject(wii, wii != 0, -0.95f, -0.95f); last_wii = wii; }
}

// ---- frame-cost probes (SWBF3_RL_PROF=1) ------------------------------------------------------
// Host time spent in engineTick and its parts, summed and reported every 600 frames as ms per frame.
struct Prof { uint32_t addr; const char* what; PPCFunc orig; std::atomic<uint64_t> ns{0}; };
Prof g_prof[] = {{0x8037E370, "engineTick"}, {0x8037E1EC, "8037E1EC"}, {0x803B5D44, "803B5D44 (scene?)"},
                 {0x803D34FC, "803D34FC"}, {0x803EA5B8, "hwPresentFrame"}, {0x80380A28, "80380A28 (frame-end wait)"},
                 {0x803CBF84, "803CBF84"}, {0x803DA4F4, "803DA4F4"}, {0x803A94B8, "803A94B8 (input)"}};
bool g_prof_on = false;
template <int I> void prof_fn(PPCContext& c) {
    auto t0 = std::chrono::steady_clock::now();
    g_prof[I].orig(c);
    g_prof[I].ns += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
}
template <int... I> void prof_install(std::integer_sequence<int, I...>) {
    ((g_prof[I].orig = rt_override(g_prof[I].addr, g_prof[I].what, prof_fn<I>)), ...);
}
void prof_report(const RlShared& s) {
    static uint32_t last = 0;
    if (!g_prof_on || s.frame - last < 600) return;
    uint32_t n = s.frame - last;
    last = s.frame;
    std::string line;
    char b[96];
    for (auto& p : g_prof) {
        std::snprintf(b, sizeof b, " %s %.2f", p.what, p.ns.exchange(0) * 1e-6 / n);
        line += b;
    }
    rt_log("rl-prof: ms/frame over %u frames:%s; game update (807E2BA4) %.2f", n, line.c_str(), (double)ldf(0x807E2BA4));
}

void open_shared() {
    const char* name = std::getenv("SWBF3_RL");
    g_log = std::getenv("SWBF3_RL_LOG") != nullptr;
    if (const char* x = std::getenv("SWBF3_RL_XF")) std::sscanf(x, "%x,%x,%x", &kXfOff, &kXfPos, &kXfFwd);
    if (const char* x = std::getenv("SWBF3_RL_POS")) std::sscanf(x, "%x,%x", &kPos, &kFwd);
    if (!name) { if (g_log || std::getenv("SWBF3_RL_PROF")) g_sh = &g_local; return; }
#ifdef _WIN32
    std::string n = std::string("Local\\swbf3rl_") + name;
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(RlShared), n.c_str());
    if (h) g_sh = (RlShared*)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(RlShared));
#endif
    if (!g_sh) { rt_log("rl: cannot open shared memory %s", name); g_sh = &g_local; return; }
    if (g_sh->magic != 0x4C525753u) {         // the agent may have made it first and set lockstep already
        uint32_t lock = g_sh->lockstep, skip = g_sh->frame_skip;
        std::memset(g_sh, 0, sizeof(RlShared));
        g_sh->lockstep = lock;
        g_sh->frame_skip = skip;
    }
    for (auto& a : g_sh->act) if (a.slot == 0) a.slot = -1;
    g_sh->version = kRlVersion;
    g_sh->size = sizeof(RlShared);
    g_sh->magic = 0x4C525753u;                // 'SWRL'
    rt_log("rl: shared memory %s, %zu bytes, version %u", n.c_str(), sizeof(RlShared), kRlVersion);
}
}  // namespace

void rl_frame(PPCContext& c) {
    if (!g_sh) return;
    RlShared& s = *g_sh;
    ++s.frame;
    s.guest_time = os_guest_seconds();
    s.wall_time = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_wall0).count();
    s.skipped_time = os_skipped_seconds();
    if (g_log && s.frame % 600 == 0)
        rt_log("rl: frame %u guest %.2f s wall %.2f s skipped %.2f s soldiers %u", s.frame, s.guest_time, s.wall_time,
               s.skipped_time, s.n_soldiers);
    if (g_log && s.frame % 120 == 0 && s.n_soldiers && guest_ptr(s.sol[0].prop)) {

        for (uint32_t i = 0; i < s.n_soldiers && i < 4; ++i) {
            const RlSoldier& o = s.sol[i];
            rt_log("rl: soldier %u %08X flags %X hp %.1f/%.1f h %08X pos %.2f %.2f %.2f fwd %.2f %.2f %.2f '%s'", i, o.prop, o.flags, o.hp, o.hp_max,
                   o.hflags, o.pos[0], o.pos[1], o.pos[2], o.fwd[0], o.fwd[1], o.fwd[2], o.label);
        }
    }
    prof_report(s);
    if (s.quit) { rt_log("rl: the agent asked to quit"); std::fflush(stdout); std::_Exit(0); }
    static const bool fast_at_match = std::getenv("SWBF3_RL_FAST_AT_MATCH") != nullptr;
    if (fast_at_match && s.match) s.fast = 1;
    if ((s.fast != 0) != os_fast()) { os_set_fast(s.fast != 0); rt_log("rl: fast clock %s at guest %.1f s", s.fast ? "on" : "off", s.guest_time); }
    uint32_t skip = s.frame_skip ? s.frame_skip : 1;
    bool step = s.lockstep && s.frame % skip == 0;
    if (!step && !g_log && !(s.frame % 4 == 0)) { return; }   // free-running: the census every 4th frame
    census(c, s);
    discover(c, s);
    // AI states that stopped labelling (dead, freed) go after 3 s
    for (auto it = g_ai.begin(); it != g_ai.end();) it = s.guest_time - it->second.seen > 3 ? g_ai.erase(it) : std::next(it);
    if (step) {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        uint32_t seq = ++s.seq_obs;
        os_clock_pause(true);
        auto t0 = std::chrono::steady_clock::now();
        for (uint32_t spins = 0; ((volatile RlShared&)s).seq_act != seq && s.lockstep && !s.quit; ++spins) {
            if (spins > 2000) std::this_thread::sleep_for(std::chrono::microseconds(200));
            else std::this_thread::yield();
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(600)) { rt_log("rl: no action for 600 s: free-running"); s.lockstep = 0; }
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);
        os_clock_pause(false);
    }
    apply_agents(s);
}

void rl_install() {
    open_shared();
    if (std::getenv("SWBF3_RL_PROF")) { g_prof_on = true; prof_install(std::make_integer_sequence<int, 9>()); }
    if (!g_sh) return;                         // neither SWBF3_RL nor SWBF3_RL_LOG: the game as it is
    if (os_fast()) g_sh->fast = 1;            // WIIKIT_FAST=1 from the start
    // AI state SetLabel (r3 = the state; label at +0x74 after the call). The bot probe's chain:
    // state+0xB4 = C, C+4 = T, T+0xF0 = a position.
    o_setlabel = rt_override(0x8000772C, "AI state SetLabel (RL: AI labels)", [](PPCContext& c) {
        uint32_t st = c.r[3];
        o_setlabel(c);
        if (guest_ptr(st)) {
            uint32_t cc = ld32(st + 0xB4);
            g_ai[st] = {st, cc, guest_ptr(cc) ? ld32(cc + 4) : 0, os_guest_seconds()};
        }
    });
    // CPlayerInputMapper::GetFloat(mapper, name) -> f1
    o_getfloat = rt_override(0x801331F8, "CPlayerInputMapper::GetFloat (RL actions)", [](PPCContext& c) {
        uint32_t m = c.r[3], name = c.r[4];
        note_read(m, name, "float");
        auto it = g_mapper_agent.find(m);
        if (it != g_mapper_agent.end()) {
            const RlAction& a = g_agent[it->second].a;
            int k = name_kind(name);
            float v;
            switch (k) {
            case kMoveFB: v = a.move_fb; break;
            case kMoveLR: v = a.move_lr; break;
            case kLookLR: v = a.look_lr; break;
            case kLookUD: v = a.look_ud; break;
            default: o_getfloat(c); return;
            }
            c.f[1] = v;
            return;
        }
        o_getfloat(c);
    });
    // the mapper's button read (mapper, name) -> r3 (the table calls it GetPlayerDataHandle)
    o_button = rt_override(0x800FD568, "mapper button read (RL actions)", [](PPCContext& c) {
        uint32_t m = c.r[3], name = c.r[4];
        note_read(m, name, "button");
        auto it = g_mapper_agent.find(m);
        if (it != g_mapper_agent.end()) {
            int k = name_kind(name);
            if (k >= kBtnBase) { c.r[3] = (g_agent[it->second].a.buttons >> (k - kBtnBase)) & 1; return; }
        }
        o_button(c);
    });
    o_getbool = rt_override(0x80009D98, "CPlayerInputMapper::GetBool (RL log)", [](PPCContext& c) {
        if (g_log) { static std::map<std::pair<uint32_t, uint32_t>, int> seen; if (!seen[{c.r[3], c.r[4]}]++) rt_log("rl: bool read: mapper %08X id %08X", c.r[3], c.r[4]); }
        o_getbool(c);
    });
    // on-foot move vector (state, prop, mapper, out[2]): logged per prop (does AI go through it?)
    o_onfoot = rt_override(0x8015BDE0, "player_state_on_foot::vf15 (RL move vector)", [](PPCContext& c) {
        if (g_log) { static std::map<uint32_t, int> seen; if (!seen[c.r[4]]++) rt_log("rl: on-foot move read: prop %08X mapper %08X", c.r[4], c.r[5]); }
        o_onfoot(c);
    });
    o_kill = rt_override(0x8007E910, "CHealthComponent::Kill (RL events)", [](PPCContext& c) {
        if (g_sh) ++g_sh->kills;
        o_kill(c);
    });
    o_spawn = rt_override(0x8030E7D8, "CSpawnProp::DoSpawn (RL events)", [](PPCContext& c) {
        if (g_sh) ++g_sh->spawns;
        o_spawn(c);
    });
    o_fspawn = rt_override(0x8030EA48, "CSpawnProp::ForceSpawn (RL events)", [](PPCContext& c) {
        if (g_sh) ++g_sh->spawns;
        o_fspawn(c);
    });
    // every soldier ticks once a frame: the census's list (r3 = the prop)
    o_tick = rt_override(0x80163AA0, "CBFPlayerProp::Tick (RL census)", [](PPCContext& c) {
        if (g_sh && guest_ptr(c.r[3])) g_ticked[c.r[3]] = g_sh->frame;
        o_tick(c);
    });
    o_cp = rt_override(0x801736B0, "command_post_prop tick (RL command posts)", [](PPCContext& c) {
        if (g_sh && guest_ptr(c.r[3])) g_cps[c.r[3]] = g_sh->frame;
        o_cp(c);
    });
}
