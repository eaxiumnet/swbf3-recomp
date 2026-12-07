// swbf3-recomp renderer: the Vulkan backend (backend.h), on NVRHI (MIT).
// It plays the same GX record as the GL backend (video_gl.cpp), with the
// programs gxshader.cpp generates: their GLSL is rewritten for Vulkan
// (separate textures and samplers, the XF and fragment uniforms read from a
// ring buffer by an index in push constants) and compiled by glslang.
//
// The EFB is a 640 x 528 (times the scale) colour + depth target, rows top
// first as in the GL backend. NVRHI flips Vulkan's viewport to D3D's
// convention; the vertex shaders negate y back, so the same rows are drawn.
// Everything a draw reads (vertices, the XF memory when it changed, the
// fragment uniforms when they changed) is copied into one host-visible ring,
// fenced in quarters as the GL backend's vertex buffer is.
#include "backend.h"
#include "gxstate.h"
#include "video.h"
#include "rt.h"

#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#include <vulkan/vulkan.hpp>
VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE
#include <nvrhi/vulkan.h>
#include <SDL3/SDL_vulkan.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <SPIRV/GlslangToSpv.h>
#ifdef SWBF3_FFX
#include <ffx_api.h>
#include <vk/ffx_api_vk.h>
#include <ffx_upscale.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

std::string gx_shader_key(const uint32_t* bp, const uint32_t* xf, uint8_t vflags);

namespace {

VideoOptions opt;
constexpr int EFB_W = 640, EFB_H = 528;
int S = 1;
SDL_Window* win = nullptr;

// XF, the host words a port injects (video.h), and this renderer's own words after them (R3 step 4):
// XV_PREV the previous frame's value of the position matrices (XF 0x000-0x0FF, from VC_XFPREV),
// XV_VALID one flag per 4-word row (set by VC_XFPREV, cleared by any other load of the row and at
// the frame's end), XV_REL the camera's motion (eye now to eye last frame, 3x4), XV_PPROJ last
// frame's projection (p0-p3), XV_SC the target's scale: what the vertex shader's motion vectors use;
// XV_JIT the upscaler's jitter (x, y)
constexpr uint32_t XV_PREV = 0x1080, XV_VALID = 0x1180, XV_REL = 0x11C0, XV_PPROJ = 0x11CC, XV_SC = 0x11D0, XV_JIT = 0x11D1,
                   XV_END = 0x11E0;
uint32_t bp[0x100], xf[XV_END];
bool xf_dirty = true;
int32_t tev_reg[4][4], tev_konst[4][4];
VideoStats cnt;

// ---- the device ---------------------------------------------------------------------------------
struct MsgCB : nvrhi::IMessageCallback {
    void message(nvrhi::MessageSeverity s, const char* text) override {
        if (s >= nvrhi::MessageSeverity::Warning) rt_log("vulkan: %s", text);
    }
} msg_cb;

vk::Instance instance;
vk::PhysicalDevice gpu;
vk::Device vdev;
vk::Queue queue;
uint32_t qfam = 0;
vk::SurfaceKHR surface;
nvrhi::vulkan::DeviceHandle dev;
nvrhi::CommandListHandle cl;

struct Swap {
    vk::SwapchainKHR chain;
    vk::Format format = vk::Format::eB8G8R8A8Unorm;
    uint32_t w = 0, h = 0;
    std::vector<nvrhi::TextureHandle> images;
    std::vector<nvrhi::FramebufferHandle> fbs;
    std::vector<vk::Semaphore> acquired, presented;   // per image (presented) and per frame (acquired)
    uint32_t frame = 0;
} sw;
nvrhi::EventQueryHandle frame_done[2];

// ---- resources ----------------------------------------------------------------------------------
// The EFB as targets. col is what copies read (the multisampled colour resolved into it when
// --msaa > 1); draw and dep are what draws go to. out_t is at the output scale S; with an upscaler
// (R3, docs/renderer_plan.md section 3) scene_t holds the 3D scene at the render scale, with its
// motion vectors, until the upscaler takes it to out_t, where the HUD is drawn. T is the target drawn
// into now, SC its scale (EFB pixels to target pixels; fractional for the scene).
struct Target {
    nvrhi::TextureHandle col, draw, dep, mv, omv;   // omv: what draws write (R3 step 4), mv: the upscaler's
    nvrhi::FramebufferHandle fb, mv_fb;
    nvrhi::BindingSetHandle copy_set;
    float s = 1;
    int w = 0, h = 0;
};
Target out_t, scene_t;
bool obj_mv = false;                // R3 step 4: draws in the scene write their own motion (Target::omv)
constexpr float MV_NONE = 60000.0f; // omv where no draw wrote: the camera's motion is used there
Target* T = &out_t;
float SC = 1;
int px(int v) { return (int)std::lround((float)v * SC); }
void upscale_setup();
void upscale_shaders();
void scene_copy_hook(bool xfb);
void scene_draw_hook(float wd, float ht, float vx, float vy, int sw, int sh);
int msaa = 1;
bool efb_resolved = true;
nvrhi::BufferHandle ring, quad_ibo;
uint8_t* ring_ptr = nullptr;
vk::DeviceMemory ring_mem;
constexpr size_t RING = 128u << 20, RING_Q = RING / 4;
size_t ring_off = 0;
nvrhi::EventQueryHandle ring_fence[4];
bool ring_fence_set[4];
uint32_t xf_base = 0, ps_index = 0;                // where the last XF / fragment uniforms went (in 16 / 512 bytes)
PSUniforms ps_last;
bool ps_valid = false;

nvrhi::BindingLayoutHandle draw_layout, copy_layout, present_layout;
nvrhi::InputLayoutHandle input_layout;
nvrhi::TextureHandle dummy_tex;
nvrhi::SamplerHandle point_sampler, linear_sampler;

struct Tex { nvrhi::TextureHandle t; int w = 0, h = 0, levels = 0; nvrhi::FramebufferHandle fb; };
std::unordered_map<uint32_t, Tex> texs, efb_copies, xfbs;
uint64_t map_src[8];
uint32_t last_xfb = 0;

struct Prog { nvrhi::ShaderHandle vs, fs, fs_mv; uint32_t id; };   // fs_mv: fs that also writes motion (R3)
std::unordered_map<std::string, Prog*> programs, programs_by_source;
// Draw pipelines are made on worker threads (the driver's compile took up to 190 ms each in a match on
// a loaded machine, and a renderer that stops that long stops the game, whose GPU watchdog then
// "recovers"). A draw waits PIPE_WAIT_MS for its pipeline, then is skipped until it is there; the
// pipeline cache goes to disk (vk_pipelines.bin in the shader cache) so the next run makes them fast.
// SWBF3_VK_SYNC_PIPELINES=1: made on the spot, as before.
struct PipeSlot { nvrhi::GraphicsPipelineHandle h; std::atomic<bool> ready{false}; };
std::unordered_map<uint64_t, std::shared_ptr<PipeSlot>> pipelines;
struct PipeJob { nvrhi::GraphicsPipelineDesc d; nvrhi::FramebufferHandle fb; std::shared_ptr<PipeSlot> slot; };
std::mutex pipe_mx;
std::condition_variable pipe_cv, pipe_done_cv;
std::deque<PipeJob> pipe_jobs;
std::atomic<int> pipes_made{0};
uint64_t draws_skipped = 0;
std::unordered_map<uint64_t, nvrhi::SamplerHandle> samplers;
struct SetKey { nvrhi::ITexture* t[8]; nvrhi::ISampler* s[8]; bool operator==(const SetKey& o) const { return !std::memcmp(this, &o, sizeof *this); } };
struct SetKeyHash { size_t operator()(const SetKey& k) const { size_t h = 0; for (auto p : k.t) h = h * 31 + (size_t)p; for (auto p : k.s) h = h * 31 + (size_t)p; return h; } };
std::unordered_map<SetKey, nvrhi::BindingSetHandle, SetKeyHash> sets;

nvrhi::ShaderHandle fs_vs, copy_fs, clear_fs, present_vs, present_fs;
std::unordered_map<uint64_t, nvrhi::GraphicsPipelineHandle> util_pipes;   // copy, clear, present by (kind, format, mask)
bool logic_op_told = false, has_logic_op = false;
// the last draw's binding set, while no other command has been recorded since: a draw with the same set
// needs no barriers (NVRHI's automatic ones cost more than the draw)
nvrhi::IBindingSet* last_draw_set = nullptr;
// Whether a register the last draw's program (gx_shader_regs: BP and XF registers) or its textures and
// samplers depend on has been written since: when not, the draw takes the last ones without the lookups
bool prog_dirty = true, set_dirty = true;
inline bool bp_shapes_program(uint32_t r) {
    return r == 0x00 || (r >= 0x10 && r <= 0x2F) || r == 0x42 || (r >= 0xC0 && r <= 0xDF) || r == 0xE8 || r == 0xF1 ||
           r == 0xF3 || (r >= 0xF6 && r <= 0xFD);
}
inline bool bp_shapes_set(uint32_t r) { return r == 0x00 || (r >= 0x27 && r <= 0x2F) || (r >= 0x80 && r <= 0x87) || (r >= 0xA0 && r <= 0xA7); }

template <class T> T rd(const uint8_t*& p) { T v; std::memcpy(&v, p, sizeof v); p += sizeof v; return v; }
float fx(uint32_t a) { return xff(xf, a); }

// ---- shaders ------------------------------------------------------------------------------------
void replace(std::string& s, const std::string& a, const std::string& b) {
    size_t i = s.find(a);
    if (i == std::string::npos) rt_die("vulkan: the shader text changed (no \"%s\")", a.c_str());
    s.replace(i, a.size(), b);
}

// bumped whenever vk_vs/vk_fs change what they write: SPIR-V cached by an older rewrite is not used
constexpr const char* VK_REWRITE = "vk-rewrite-4";
const char* PC_BLOCK = "layout(push_constant) uniform PC { uint xf_base; uint ps_index; } pc;\n";

// gxshader.cpp's GLSL for GL to Vulkan GLSL
void vk_vs(std::string& s) {
    replace(s, "layout(std140, binding = 0) uniform XFMem { uvec4 xf4[0x416]; };\nuint XU(uint a) { return xf4[a >> 2][a & 3u]; }",
            std::string("layout(std430, set = 0, binding = 8) readonly buffer Ring { uvec4 ring[]; };\n") + PC_BLOCK +
                "uint XU(uint a) { return ring[pc.xf_base + (a >> 2)][a & 3u]; }");
    replace(s, "out vec4 v_col0;\nout vec4 v_col1;\nout vec3 v_tc[8];",
            "layout(location = 0) out vec4 v_col0;\nlayout(location = 1) out vec4 v_col1;\nlayout(location = 2) out vec3 v_tc[8];\n"
            "layout(location = 10) out vec3 v_mc;\nlayout(location = 11) out vec3 v_mp;");
    // R3: the upscaler's jitter on perspective draws (XV_JIT, EFB pixels; 0 when not upscaling)
    replace(s, "    gl_Position = clip;", "    gl_Position = clip;\n    gl_PointSize = 1.0;\n"
               "    if (XU(0x1026u) == 0u) gl_Position.xy += vec2(X(0x11D1u) / abs(X(0x101Au)), X(0x11D2u) / abs(X(0x101Bu))) * clip.w;\n"
               // R3 step 4: where the vertex was last frame (its matrix's previous value, or the camera's
               // motion alone), both unjittered, in target pixels times w (divided per pixel)
               "    {\n"
               "        vec2 mk = vec2(abs(X(0x101Au)), abs(X(0x101Bu))) * X(0x11D0u);\n"
               "        v_mc = vec3(clip.xy * mk, clip.w);\n"
               "        vec3 q;\n"
               "        if (XU(0x1180u + (pm >> 2u)) != 0u) q = vec3(dot(R(0x1080u + pm), p), dot(R(0x1084u + pm), p), dot(R(0x1088u + pm), p));\n"
               "        else { vec4 pe = vec4(pos, 1.0); q = vec3(dot(R(0x11C0u), pe), dot(R(0x11C4u), pe), dot(R(0x11C8u), pe)); }\n"
               "        vec2 c2 = vec2(X(0x11CCu) * q.x + X(0x11CDu) * q.z, X(0x11CEu) * q.y + X(0x11CFu) * q.z);\n"
               "        if (X(0x101Au) < 0.0) c2.x = -c2.x;\n"
               "        if (X(0x101Bu) < 0.0) c2.y = -c2.y;\n"
               "        v_mp = XU(0x1026u) == 0u ? vec3(c2 * mk, -q.z) : v_mc;\n"
               "    }");
}
// the fragment shader that also writes the motion: no dual-source output (a second attachment may not
// be written with one), so used only where blending is off
void vk_fs_mv(std::string& s) {
    replace(s, "layout(location = 0, index = 0) out vec4 o_col;\nlayout(location = 0, index = 1) out vec4 o_blend;",
            "layout(location = 0) out vec4 o_col;\nvec4 o_blend;\nlayout(location = 1) out vec2 o_mv;\n"
            "layout(location = 10) in vec3 v_mc;\nlayout(location = 11) in vec3 v_mp;");
    replace(s, "void main() {\n", "void main() {\n    o_mv = v_mp.z > 1e-6 && v_mc.z > 1e-6 ? v_mp.xy / v_mp.z - v_mc.xy / v_mc.z : vec2(0.0);\n");
}
void vk_fs(std::string& s) {
    size_t a = s.find("layout(std140, binding = 1) uniform PS {");
    size_t b = s.find("};\n", a);
    if (a == std::string::npos || b == std::string::npos) rt_die("vulkan: the shader text changed (PS block)");
    std::string members = s.substr(a + 40, b - (a + 40));
    std::string defs;
    for (const char* m : {"u_reg", "u_konst", "u_alpha", "u_texdim", "u_indscale", "u_indmtx", "u_fogi", "u_fogf", "u_fogk"})
        defs += std::string("#define ") + m + " psr[pc.ps_index]." + m + "\n";
    s.replace(a, b + 3 - a, "struct PSData {" + members + "};\nlayout(std430, set = 0, binding = 9) readonly buffer PSRing { PSData psr[]; };\n" +
                                PC_BLOCK + defs);
    for (int i = 0; i < 8; ++i) {
        char from[64], to[200];
        std::snprintf(from, sizeof from, "layout(binding = %d) uniform sampler2D s%d;", i, i);
        std::snprintf(to, sizeof to, "layout(set = 0, binding = %d) uniform texture2D t%d;\nlayout(set = 0, binding = %d) uniform sampler p%d;\n#define s%d t%d, p%d",
                      i, i, 16 + i, i, i, i, i);
        replace(s, from, to);
    }
    replace(s, "in vec4 v_col0;\nin vec4 v_col1;\nin vec3 v_tc[8];",
            "layout(location = 0) in vec4 v_col0;\nlayout(location = 1) in vec4 v_col1;\nlayout(location = 2) in vec3 v_tc[8];");
    replace(s, "ivec4 S(sampler2D s, int map, ivec2 c) {", "ivec4 S(texture2D st, sampler ss, int map, ivec2 c) {");
    replace(s, "texture(s, (vec2(c)", "texture(sampler2D(st, ss), (vec2(c)");
}

bool glsl_to_spirv(EShLanguage stage, const std::string& src, std::vector<uint32_t>& out) {
    glslang::TShader sh(stage);
    const char* text = src.c_str();
    sh.setStrings(&text, 1);
    sh.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
    sh.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_3);
    sh.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_6);
    sh.setAutoMapLocations(true);
    if (!sh.parse(GetDefaultResources(), 450, false, EShMsgDefault)) {
        rt_log("vulkan: GLSL error: %s\n%s", sh.getInfoLog(), src.c_str());
        return false;
    }
    glslang::TProgram p;
    p.addShader(&sh);
    if (!p.link(EShMsgDefault)) { rt_log("vulkan: link error: %s", p.getInfoLog()); return false; }
    out.clear();
    glslang::GlslangToSpv(*p.getIntermediate(stage), out);
    return true;
}

nvrhi::ShaderHandle make_shader(nvrhi::ShaderType type, const std::string& src) {
    std::vector<uint32_t> spv;
    if (!glsl_to_spirv(type == nvrhi::ShaderType::Vertex ? EShLangVertex : EShLangFragment, src, spv)) return nullptr;
    return dev->createShader(nvrhi::ShaderDesc().setShaderType(type), spv.data(), spv.size() * 4);
}

// the shader cache: SPIR-V of both stages, by the GLSL source's hash
uint64_t source_hash(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}
std::string cache_path(uint64_t h) {
    char name[40];
    std::snprintf(name, sizeof name, "/%016llx.vk.spv", (unsigned long long)h);
    return opt.shader_cache + name;
}

// ---- the shader list's warm-up (docs/renderer_plan.md; GL does the same) -------------------------
// At start, each listed program the cache lacks is turned into SPIR-V and cached, a few per
// poll with a time budget, so the first run with a list does not compile them mid-match.
std::deque<std::string> warm_lines;
std::unordered_map<uint64_t, bool> warm_seen;
int warm_total = 0, warm_done = 0;
std::chrono::steady_clock::time_point warm_t0;

void warm_read(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return;
    std::string text;
    char buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
    std::fclose(f);
    size_t lines = 0, bad = 0, queued = 0;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        ++lines;
        std::string vs, fs;
        if (!gx_list_source(line, vs, fs)) { ++bad; continue; }
        std::string source = vs + '\0' + fs;
        uint64_t hash = source_hash(std::string(VK_REWRITE) + source);
        if (!warm_seen.emplace(hash, true).second) continue;
        if (std::filesystem::exists(cache_path(hash))) continue;
        warm_lines.push_back(line);
        ++queued;
    }
    rt_log("video: shader list %s: %zu programs, %zu to compile%s", path.c_str(), lines, queued,
           bad ? (", " + std::to_string(bad) + " lines not understood").c_str() : "");
}

void warm_start() {
    if (opt.shader_cache.empty()) return;
    for (const std::string& path : opt.shader_lists) warm_read(path);
    if (!opt.shader_list.empty()) warm_read(opt.shader_list);
    warm_total = (int)warm_lines.size();
    warm_t0 = std::chrono::steady_clock::now();
}

void warm_poll() {
    if (warm_lines.empty()) return;
    auto t0 = std::chrono::steady_clock::now();
    while (!warm_lines.empty() && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(2)) {
        std::string line = std::move(warm_lines.front());
        warm_lines.pop_front();
        std::string vs, fs;
        if (!gx_list_source(line, vs, fs)) continue;
        uint64_t hash = source_hash(std::string(VK_REWRITE) + (obj_mv ? "+mv" : "") + vs + '\0' + fs);
        std::vector<uint32_t> vspv, fspv;
        vk_vs(vs);
        vk_fs(fs);
        if (!glsl_to_spirv(EShLangVertex, vs, vspv) || !glsl_to_spirv(EShLangFragment, fs, fspv)) continue;
        std::error_code ec;
        std::filesystem::create_directories(opt.shader_cache, ec);
        if (FILE* f = std::fopen(cache_path(hash).c_str(), "wb")) {
            uint32_t n[3] = {(uint32_t)vspv.size(), (uint32_t)fspv.size(), 0};
            std::fwrite(n, 4, 2, f);
            std::fwrite(vspv.data(), 4, vspv.size(), f);
            std::fwrite(fspv.data(), 4, fspv.size(), f);
            std::fclose(f);
        }
        ++warm_done;
    }
    if (warm_lines.empty())
        rt_log("video: shader list: %d of %d programs compiled in the background in %.1f s", warm_done, warm_total,
               std::chrono::duration<double>(std::chrono::steady_clock::now() - warm_t0).count());
}

Prog* program_for_key(uint8_t vflags);
// the programs again, by a hash of gx_shader_regs (checked against the registers): no key string per draw
struct ProgByRegs { std::vector<uint64_t> regs; Prog* p; };
std::unordered_map<uint64_t, ProgByRegs> programs_by_regs;
Prog* program_for_regs(uint8_t vflags) {
    GxShaderReg r[GX_SHADER_REGS_MAX];
    int n = gx_shader_regs(bp, xf, vflags, r);
    uint64_t packed[GX_SHADER_REGS_MAX], h = 1469598103934665603ull;
    for (int i = 0; i < n; ++i) {
        packed[i] = (uint64_t)(uint8_t)r[i].space << 48 | (uint64_t)r[i].addr << 32 | r[i].value;
        h = (h ^ packed[i]) * 1099511628211ull;
        h ^= h >> 29;
    }
    auto it = programs_by_regs.find(h);
    if (it != programs_by_regs.end() && it->second.regs.size() == (size_t)n && !std::memcmp(it->second.regs.data(), packed, 8 * (size_t)n))
        return it->second.p;
    Prog* p = program_for_key(vflags);
    if (it == programs_by_regs.end()) programs_by_regs.emplace(h, ProgByRegs{std::vector<uint64_t>(packed, packed + n), p});
    return p;
}

Prog* program_for(uint8_t vflags) {
    static Prog* last = nullptr;
    static int last_vflags = -1;
    if (prog_dirty || vflags != last_vflags) {
        last = program_for_regs(vflags);
        last_vflags = vflags;
        prog_dirty = false;
    }
    return last;
}

// time the renderer spent making things a draw waited for, logged by present() (stalls under load)
struct MakeStats { int progs = 0, pipes = 0; double prog_ms = 0, pipe_ms = 0, worst_ms = 0; } mk;
double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}
Prog* program_for_key_made(uint8_t vflags);
Prog* program_for_key(uint8_t vflags) {
    auto t0 = std::chrono::steady_clock::now();
    int before = (int)cnt.programs;
    Prog* p = program_for_key_made(vflags);
    if ((int)cnt.programs != before) {
        double ms = ms_since(t0);
        ++mk.progs;
        mk.prog_ms += ms;
        mk.worst_ms = std::max(mk.worst_ms, ms);
    }
    return p;
}
Prog* program_for_key_made(uint8_t vflags) {
    std::string key = gx_shader_key(bp, xf, vflags);
    if (auto it = programs.find(key); it != programs.end()) return it->second;
    std::string vs, fs;
    gx_shader_gen(bp, xf, vflags, vs, fs);
    std::string source = vs + '\0' + fs;
    if (auto it = programs_by_source.find(source); it != programs_by_source.end()) {
        programs.emplace(std::move(key), it->second);
        return it->second;
    }
    uint64_t hash = source_hash(std::string(VK_REWRITE) + (obj_mv ? "+mv" : "") + source);
    std::vector<uint32_t> vspv, fspv, mspv;
    bool cached = false;
    if (!opt.shader_cache.empty()) {
        if (FILE* f = std::fopen(cache_path(hash).c_str(), "rb")) {
            uint32_t n[3] = {};
            int k = obj_mv ? 3 : 2;
            if (std::fread(n, 4, k, f) == (size_t)k && n[0] < (1u << 22) && n[1] < (1u << 22) && n[2] < (1u << 22)) {
                vspv.resize(n[0]);
                fspv.resize(n[1]);
                mspv.resize(n[2]);
                cached = std::fread(vspv.data(), 4, n[0], f) == n[0] && std::fread(fspv.data(), 4, n[1], f) == n[1] &&
                         std::fread(mspv.data(), 4, n[2], f) == n[2];
            }
            std::fclose(f);
        }
    }
    if (!cached) {
        vk_vs(vs);
        std::string fsm = fs;
        vk_fs(fs);
        if (obj_mv) {
            vk_fs(fsm);
            vk_fs_mv(fsm);
        }
        if (const char* dir = std::getenv("WIIKIT_SHADERDUMP")) {           // debugging: the Vulkan sources
            std::string path = std::string(dir) + "/vkprog_" + std::to_string(cnt.programs) + ".glsl";
            if (FILE* f = std::fopen(path.c_str(), "w")) { std::fprintf(f, "%s\n// ---- fragment\n%s\n// ---- fragment with motion\n%s", vs.c_str(), fs.c_str(), fsm.c_str()); std::fclose(f); }
        }
        if (!glsl_to_spirv(EShLangVertex, vs, vspv) || !glsl_to_spirv(EShLangFragment, fs, fspv) ||
            (obj_mv && !glsl_to_spirv(EShLangFragment, fsm, mspv))) {
            programs_by_source.emplace(source, nullptr);
            programs.emplace(std::move(key), nullptr);
            return nullptr;
        }
        if (!opt.shader_cache.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(opt.shader_cache, ec);
            if (FILE* f = std::fopen(cache_path(hash).c_str(), "wb")) {
                uint32_t n[3] = {(uint32_t)vspv.size(), (uint32_t)fspv.size(), (uint32_t)mspv.size()};
                std::fwrite(n, 4, obj_mv ? 3 : 2, f);
                std::fwrite(vspv.data(), 4, vspv.size(), f);
                std::fwrite(fspv.data(), 4, fspv.size(), f);
                std::fwrite(mspv.data(), 4, mspv.size(), f);
                std::fclose(f);
            }
        }
        ++cnt.linked;
    } else {
        ++cnt.cached;
    }
    Prog* p = new Prog{dev->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex), vspv.data(), vspv.size() * 4),
                       dev->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel), fspv.data(), fspv.size() * 4),
                       mspv.empty() ? nullptr : dev->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel), mspv.data(), mspv.size() * 4),
                       (uint32_t)cnt.programs++};
    programs_by_source.emplace(std::move(source), p);
    programs.emplace(std::move(key), p);
    return p;
}

// the utility passes: a full-screen triangle; the EFB copy; a clear; presenting
const char* FS_VS = R"(#version 450
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";
const char* CLEAR_FS = R"(#version 450
layout(push_constant) uniform PC { vec4 colour; float depth; } pc;
layout(location = 0) out vec4 o;
void main() { o = pc.colour; gl_FragDepth = pc.depth; }
)";
const char* PRESENT_VS = R"(#version 450
layout(location = 0) out vec2 uv;
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    uv = vec2(p.x, 1.0 - p.y);
}
)";
const char* PRESENT_FS = R"(#version 450
layout(set = 0, binding = 0) uniform texture2D t;
layout(set = 0, binding = 16) uniform sampler s;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
void main() { o = vec4(texture(sampler2D(t, s), uv).rgb, 1.0); }
)";

std::string vk_copy_fs(bool ms_depth) {
    std::string s = COPY_FS;
    replace(s, "#version 450 core\nlayout(binding = 0) uniform sampler2D efb_color;\nlayout(binding = 1) uniform sampler2D efb_depth;\n"
               "uniform ivec4 u_rect;   // source x, y (EFB pixels at scale), half size, -\n"
               "uniform ivec4 u_mode;   // format, from depth, intensity, EFB has alpha\nout vec4 o;",
            "#version 450\nlayout(set = 0, binding = 0) uniform texture2D efb_color_t;\nlayout(set = 0, binding = 1) uniform texture2D efb_depth_t;\n"
            "layout(set = 0, binding = 16) uniform sampler smp;\n#define efb_color sampler2D(efb_color_t, smp)\n#define efb_depth sampler2D(efb_depth_t, smp)\n"
            "layout(push_constant) uniform PC { ivec4 u_rect; ivec4 u_mode; };\nlayout(location = 0) out vec4 o;");
    // mode 99: the raw depth to an R32F target (EFB read-back)
    replace(s, "    ivec2 p = ivec2(gl_FragCoord.xy);\n", "    ivec2 p = ivec2(gl_FragCoord.xy);\n    if (u_mode.x == 99) { o = vec4(texelFetch(efb_depth, p, 0).r); return; }\n");
    if (ms_depth) {   // a multisampled depth: its first sample (texelFetch's third argument is the sample)
        replace(s, "uniform texture2D efb_depth_t;", "uniform texture2DMS efb_depth_t;");
        replace(s, "#define efb_depth sampler2D(", "#define efb_depth sampler2DMS(");
    }
    return s;
}

// ---- the ring -----------------------------------------------------------------------------------
void submit() {
    last_draw_set = nullptr;
    cl->close();
    vk::MappedMemoryRange r(ring_mem, 0, VK_WHOLE_SIZE);
    (void)vdev.flushMappedMemoryRanges(1, &r);
    dev->executeCommandList(cl);
    cl->open();
}

// the quarter the ring's last bytes went to (a full quarter's end is still in it)
size_t ring_quarter() { return ring_off ? (ring_off - 1) / RING_Q : 0; }
size_t ring_room() { return (ring_quarter() + 1) * RING_Q - ring_off; }

void next_quarter() {                                      // fence this quarter; wait until the next is free
    size_t q = ring_quarter();
    submit();
    dev->resetEventQuery(ring_fence[q]);
    dev->setEventQuery(ring_fence[q], nvrhi::CommandQueue::Graphics);
    ring_fence_set[q] = true;
    q = (q + 1) % 4;
    if (ring_fence_set[q]) dev->waitEventQuery(ring_fence[q]);
    ring_fence_set[q] = false;
    ring_off = q * RING_Q;
    xf_dirty = true;                                      // the last copies are in a quarter to be reused
    ps_valid = false;
}

size_t ring_alloc(size_t bytes, size_t align) {
    size_t off = (ring_off + align - 1) / align * align;
    if (off + bytes > (ring_quarter() + 1) * RING_Q) {
        next_quarter();
        off = ring_off;
    }
    ring_off = off + bytes;
    return off;
}

// ---- state --------------------------------------------------------------------------------------
nvrhi::SamplerHandle sampler_for(uint32_t m0, uint32_t m1) {
    uint64_t k = (uint64_t)m0 << 32 | m1;
    if (auto it = samplers.find(k); it != samplers.end()) return it->second;
    static const nvrhi::SamplerAddressMode wrap[4] = {nvrhi::SamplerAddressMode::Clamp, nvrhi::SamplerAddressMode::Wrap,
                                                      nvrhi::SamplerAddressMode::Mirror, nvrhi::SamplerAddressMode::Wrap};
    uint32_t mf = m0 >> 5 & 7;
    nvrhi::SamplerDesc d;
    d.setAddressU(wrap[m0 & 3]).setAddressV(wrap[m0 >> 2 & 3]).setMagFilter(m0 >> 4 & 1).setMinFilter(mf >= 4)
        .setMipFilter(mf == 2 || mf == 6).setMipBias((float)(int8_t)(m0 >> 9 & 0xFF) / 32.0f)
        .setLodRange((float)(m1 & 0xFF) / 16.0f, (float)(m1 >> 8 & 0xFF) / 16.0f);
    if (mf == 6 && opt.aniso > 1) d.setMaxAnisotropy((float)std::min(opt.aniso, 16));
    nvrhi::SamplerHandle s = dev->createSampler(d);
    samplers.emplace(k, s);
    return s;
}

nvrhi::ITexture* map_texture(int m) {
    if (map_src[m] >> 32) {
        auto it = efb_copies.find((uint32_t)map_src[m]);
        if (it != efb_copies.end()) return it->second.t;
    } else {
        auto it = texs.find((uint32_t)map_src[m]);
        if (it != texs.end()) return it->second.t;
    }
    return dummy_tex;
}

nvrhi::BindingSetHandle draw_set() {
    static nvrhi::BindingSetHandle last;
    if (!set_dirty && last) return last;
    set_dirty = false;
    SetKey k{};
    uint32_t used = used_maps(bp);
    for (int m = 0; m < 8; ++m) {
        if (used >> m & 1) {
            int off = (m & 3) + (m >= 4 ? 0x20 : 0);
            k.t[m] = map_texture(m);
            k.s[m] = sampler_for(bp[0x80 + off], bp[0x84 + off]);
        } else {
            k.t[m] = dummy_tex;
            k.s[m] = point_sampler;
        }
    }
    if (auto it = sets.find(k); it != sets.end()) return last = it->second;
    if (sets.size() > 4096) { sets.clear(); last_draw_set = nullptr; }
    nvrhi::BindingSetDesc d;
    for (uint32_t m = 0; m < 8; ++m) {
        d.addItem(nvrhi::BindingSetItem::Texture_SRV(m, k.t[m]));
        d.addItem(nvrhi::BindingSetItem::Sampler(m, k.s[m]));
    }
    d.addItem(nvrhi::BindingSetItem::RawBuffer_SRV(8, ring));
    d.addItem(nvrhi::BindingSetItem::RawBuffer_SRV(9, ring));
    d.addItem(nvrhi::BindingSetItem::PushConstants(0, 8));
    nvrhi::BindingSetHandle s = dev->createBindingSet(d, draw_layout);
    sets.emplace(k, s);
    return last = s;
}

nvrhi::FramebufferHandle fb_for(Tex& t) {
    if (!t.fb) t.fb = dev->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(t.t));
    return t.fb;
}

// Textures an address no longer uses, by size, for the next one of that size: games copy the EFB to one
// address at alternating sizes, and making a texture each time (dropping the binding sets with it) cost
// more than the copies themselves. Kept alive here, so the binding-set cache's pointers stay valid.
std::unordered_multimap<uint64_t, Tex> tex_pool;
uint64_t pool_key(int w, int h, int levels, bool target) { return (uint64_t)w << 40 | (uint64_t)h << 16 | (uint64_t)levels << 1 | target; }

void ensure_tex(Tex& t, int w, int h, int levels, bool target, const char* name) {
    if (t.t && t.w == w && t.h == h && t.levels == levels) return;
    set_dirty = true;
    if (t.t) tex_pool.emplace(pool_key(t.w, t.h, t.levels, t.t->getDesc().isRenderTarget), std::move(t));
    if (auto it = tex_pool.find(pool_key(w, h, levels, target)); it != tex_pool.end()) {
        t = std::move(it->second);
        tex_pool.erase(it);
        return;
    }
    if (tex_pool.size() > 256) {                      // freed: their pointers may come back, so the sets go too
        tex_pool.clear();
        sets.clear();
        last_draw_set = nullptr;
    }
    nvrhi::TextureDesc d;
    d.setWidth(w).setHeight(h).setMipLevels(levels).setFormat(nvrhi::Format::RGBA8_UNORM).setDebugName(name)
        .setIsRenderTarget(target).enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource);
    t = Tex{dev->createTexture(d), w, h, levels, nullptr};
}

// util pipelines: kind 0 copy (fmt: target), 1 clear (mask bits), 2 present (fmt)
nvrhi::GraphicsPipelineHandle util_pipe(int kind, nvrhi::IFramebuffer* fb, uint32_t extra) {
    uint64_t k = (uint64_t)kind << 56 | (uint64_t)fb->getFramebufferInfo().colorFormats.size() << 52 |
                 (uint64_t)(uint32_t)fb->getFramebufferInfo().colorFormats[0] << 32 | extra;
    if (auto it = util_pipes.find(k); it != util_pipes.end()) return it->second;
    nvrhi::GraphicsPipelineDesc d;
    d.renderState.rasterState.setCullNone().setScissorEnable(true).setDepthClipEnable(true);
    d.renderState.depthStencilState.setDepthTestEnable(false).setDepthWriteEnable(false);
    if (kind == 0) {
        d.setVertexShader(fs_vs).setPixelShader(copy_fs).addBindingLayout(copy_layout);
    } else if (kind == 1) {
        d.setVertexShader(fs_vs).setPixelShader(clear_fs).addBindingLayout(copy_layout);
        d.renderState.blendState.targets[0].setColorWriteMask((nvrhi::ColorMask)(extra & 15));
        d.renderState.blendState.targets[1].setColorWriteMask(nvrhi::ColorMask(0));
        bool zw = extra >> 4 & 1;
        d.renderState.depthStencilState.setDepthTestEnable(zw).setDepthWriteEnable(zw).setDepthFunc(nvrhi::ComparisonFunc::Always);
    } else {
        d.setVertexShader(present_vs).setPixelShader(present_fs).addBindingLayout(present_layout);
    }
    nvrhi::GraphicsPipelineHandle p = dev->createGraphicsPipeline(d, fb);
    util_pipes.emplace(k, p);
    return p;
}

nvrhi::BindingSetHandle copy_set(Target& t = *T) {
    if (!t.copy_set) {
        nvrhi::BindingSetDesc d;
        d.addItem(nvrhi::BindingSetItem::Texture_SRV(0, t.col)).addItem(nvrhi::BindingSetItem::Texture_SRV(1, t.dep))
            .addItem(nvrhi::BindingSetItem::Sampler(0, point_sampler)).addItem(nvrhi::BindingSetItem::PushConstants(0, 32));
        t.copy_set = dev->createBindingSet(d, copy_layout);
    }
    return t.copy_set;
}

// the EFB copy shader into fb (a target of tw x th), from (x, y) at scale
void copy_pass(nvrhi::IFramebuffer* fb, int tw, int th, int x, int y, int half, int fmt, int from_depth, int intensity, int alpha) {
    last_draw_set = nullptr;
    nvrhi::GraphicsState st;
    st.setPipeline(util_pipe(0, fb, 0)).setFramebuffer(fb).addBindingSet(copy_set());
    st.viewport.addViewportAndScissorRect(nvrhi::Viewport((float)tw, (float)th));
    cl->setGraphicsState(st);
    int32_t pc[8] = {x, y, half, 0, fmt, from_depth, intensity, alpha};
    cl->setPushConstants(pc, sizeof pc);
    cl->draw(nvrhi::DrawArguments().setVertexCount(3));
}

// ---- register side effects ----------------------------------------------------------------------
void efb_clear(int x, int y, int w, int h) {
    bool has_alpha = (bp[0x43] & 7) == 1;
    bool cu = bp[0x41] >> 3 & 1, au = bp[0x41] >> 4 & 1, zu = bp[0x40] >> 4 & 1;
    if (!cu && !au && !zu) return;
    last_draw_set = nullptr;
    uint32_t mask = (cu ? 7u : 0u) | ((au || !has_alpha) ? 8u : 0u) | (zu ? 16u : 0u);
    nvrhi::GraphicsState st;
    st.setPipeline(util_pipe(1, T->fb, mask)).setFramebuffer(T->fb).addBindingSet(copy_set());
    st.viewport.addViewport(nvrhi::Viewport((float)T->w, (float)T->h));
    st.viewport.addScissorRect(nvrhi::Rect(px(x), px(x + w), px(y), px(y + h)));
    cl->setGraphicsState(st);
    float a = (bp[0x4F] >> 8 & 255) / 255.0f, r = (bp[0x4F] & 255) / 255.0f;
    float g = (bp[0x50] >> 8 & 255) / 255.0f, b = (bp[0x50] & 255) / 255.0f;
    float pc[8] = {r, g, b, has_alpha ? a : 1.0f, (float)((bp[0x51] & 0xFFFFFF) / 16777215.0), 0, 0, 0};
    cl->setPushConstants(pc, sizeof pc);
    cl->draw(nvrhi::DrawArguments().setVertexCount(3));
    efb_resolved = false;
}

// the multisampled EFB into T->col, once per run of draws, before anything reads it
void efb_resolve() {
    if (msaa > 1 && !efb_resolved) {
        cl->resolveTexture(T->col, nvrhi::AllSubresources, T->draw, nvrhi::AllSubresources);
        last_draw_set = nullptr;
    }
    efb_resolved = true;
}

void efb_copy(uint32_t v) {
    scene_copy_hook(v >> 14 & 1);
    efb_resolve();
    last_draw_set = nullptr;
    int x = (int)(bp[0x49] & 0x3FF), y = (int)(bp[0x49] >> 10 & 0x3FF);
    int w = (int)(bp[0x4A] & 0x3FF) + 1, h = (int)(bp[0x4A] >> 10 & 0x3FF) + 1;
    uint32_t dest = (bp[0x4B] & 0xFFFFFF) << 5;
    if (v >> 14 & 1) {                                            // to the XFB
        Tex& t = xfbs[dest];
        ensure_tex(t, px(w), px(h), 1, false, "xfb");
        int cw = std::min(px(w), T->w - px(x)), ch = std::min(px(h), T->h - px(y));
        if (cw > 0 && ch > 0)
            cl->copyTexture(t.t, nvrhi::TextureSlice().setWidth(cw).setHeight(ch), T->col,
                            nvrhi::TextureSlice().setOrigin(px(x), px(y)).setWidth(cw).setHeight(ch));
        last_xfb = dest;
        ++cnt.frames;
    } else {                                                      // to a texture
        bool half = v >> 9 & 1;
        int tw = half ? (w + 1) / 2 : w, th = half ? (h + 1) / 2 : h;
        uint32_t tpf = v >> 3 & 15, fmt = tpf / 2 + (tpf & 1) * 8;
        Tex& t = efb_copies[dest];
        ensure_tex(t, px(tw), px(th), 1, true, "efb copy");
        copy_pass(fb_for(t), px(tw), px(th), px(x), px(y), half, (int)fmt, (bp[0x43] & 7) == 3, (int)(v >> 15 & 1),
                  (bp[0x43] & 7) == 1);
    }
    if (v >> 11 & 1) efb_clear(x, y, w, h);
}

void bp_set(uint32_t v) {
    uint32_t reg = v >> 24, val = v & 0xFFFFFF;
    if (bp[reg] != val) {                                   // games write the same values again, draw after draw
        if (bp_shapes_program(reg)) prog_dirty = true;
        if (bp_shapes_set(reg)) set_dirty = true;
    }
    bp[reg] = val;
    if (reg >= 0xE0 && reg < 0xE8) {
        int32_t* r = (val >> 23 & 1) ? tev_konst[(reg - 0xE0) / 2] : tev_reg[(reg - 0xE0) / 2];
        if (!(reg & 1)) { r[0] = s11(val); r[3] = s11(val >> 12); }
        else { r[2] = s11(val); r[1] = s11(val >> 12); }
    }
    if (reg == 0x52) efb_copy(val);
}

// ---- draws --------------------------------------------------------------------------------------
const bool pipe_sync = std::getenv("SWBF3_VK_SYNC_PIPELINES") != nullptr;
constexpr int PIPE_WAIT_MS = 3;
void pipe_worker() {
    for (;;) {
        PipeJob j;
        {
            std::unique_lock<std::mutex> lk(pipe_mx);
            pipe_cv.wait(lk, [] { return !pipe_jobs.empty(); });
            j = std::move(pipe_jobs.front());
            pipe_jobs.pop_front();
        }
        nvrhi::GraphicsPipelineHandle h = dev->createGraphicsPipeline(j.d, j.fb);
        if (!h) rt_log("vulkan: a draw pipeline was not made");
        {
            std::lock_guard<std::mutex> lk(pipe_mx);
            j.slot->h = h;
            j.slot->ready = true;
        }
        ++pipes_made;
        pipe_done_cv.notify_all();
    }
}
void pipe_workers_start() {
    if (pipe_sync) return;
    unsigned n = std::clamp(std::thread::hardware_concurrency() / 4, 1u, 3u);
    for (unsigned i = 0; i < n; ++i) std::thread(pipe_worker).detach();
}
// the pipeline cache on disk: read before the device is made, written (when pipelines were made since)
// every 5 s by present(): the game leaves with _Exit, so not at the end
std::vector<uint8_t> pipe_cache_initial;
int pipes_saved = 0;
std::string pipe_cache_file() { return opt.shader_cache.empty() ? std::string() : opt.shader_cache + "/vk_pipelines.bin"; }
void pipe_cache_load() {
    std::string f = pipe_cache_file();
    if (f.empty()) return;
    if (FILE* fp = std::fopen(f.c_str(), "rb")) {
        std::fseek(fp, 0, SEEK_END);
        long n = std::ftell(fp);
        std::fseek(fp, 0, SEEK_SET);
        if (n > 0 && n < (256l << 20)) {
            pipe_cache_initial.resize((size_t)n);
            if (std::fread(pipe_cache_initial.data(), 1, (size_t)n, fp) != (size_t)n) pipe_cache_initial.clear();
        }
        std::fclose(fp);
    }
    if (!pipe_cache_initial.empty()) rt_log("vulkan: pipeline cache %s (%zu KiB)", f.c_str(), pipe_cache_initial.size() >> 10);
}
void pipe_cache_save(bool force) {
    std::string f = pipe_cache_file();
    int made = pipes_made;
    if (f.empty() || (!force && made == pipes_saved)) return;
    pipes_saved = made;
    std::vector<uint8_t> data = vdev.getPipelineCacheData(vk::PipelineCache(nvrhi::vulkan::getPipelineCache(dev)));
    if (data.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(opt.shader_cache, ec);
    std::string tmp = f + ".tmp";
    FILE* fp = std::fopen(tmp.c_str(), "wb");
    if (!fp) return;
    bool ok = std::fwrite(data.data(), 1, data.size(), fp) == data.size();
    ok = std::fclose(fp) == 0 && ok;
    if (ok) std::filesystem::rename(tmp, f, ec);
}

// a new pipeline when it is made, or after PIPE_WAIT_MS without it, none (the draw is skipped, as are
// the draws that want it before it is there: they do not wait again)
nvrhi::IGraphicsPipeline* pipe_wait(PipeSlot& s) {
    if (s.ready.load(std::memory_order_acquire)) return s.h;
    auto t0 = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lk(pipe_mx);
    pipe_done_cv.wait_for(lk, std::chrono::milliseconds(PIPE_WAIT_MS), [&] { return s.ready.load(); });
    mk.pipe_ms += ms_since(t0);
    return s.ready ? s.h.Get() : nullptr;
}

nvrhi::GraphicsPipelineHandle draw_pipe(Prog* p, uint8_t prim, bool tri, uint32_t cull) {
    uint32_t zm = bp[0x40], cm = bp[0x41];
    bool has_alpha = (bp[0x43] & 7) == 1;
    uint32_t prim_class = prim == 0x80 || prim == 0x88 ? 0x90 : prim;
    // the pipeline's state, packed: what of zm, cm, alpha, cull and the primitive it depends on
    uint64_t k = (uint64_t)p->id << 32 | (uint64_t)(zm & 0x1F) << 24 | (uint64_t)(cm & 0xFFFB) << 8 |
                 (uint64_t)has_alpha << 7 | (uint64_t)(tri ? cull : 0) << 5 | (uint64_t)((prim_class - 0x90) >> 3) | (uint64_t)(prim == 0x80 || prim == 0x88) << 3 |
                 (uint64_t)(obj_mv && T->omv) << 30 | (uint64_t)(xf[0x1026] == 0) << 31;
    if (auto it = pipelines.find(k); it != pipelines.end()) return it->second->ready.load(std::memory_order_acquire) ? it->second->h : nullptr;
    nvrhi::GraphicsPipelineDesc d;
    static const nvrhi::PrimitiveType topo[6] = {nvrhi::PrimitiveType::TriangleList, nvrhi::PrimitiveType::TriangleStrip,
                                                 nvrhi::PrimitiveType::TriangleFan, nvrhi::PrimitiveType::LineList,
                                                 nvrhi::PrimitiveType::LineStrip, nvrhi::PrimitiveType::PointList};
    d.setPrimType(topo[std::min<uint32_t>((prim_class - 0x90) >> 3, 5)]);
    d.setInputLayout(input_layout).setVertexShader(p->vs).setPixelShader(p->fs).addBindingLayout(draw_layout);
    auto& rs = d.renderState.rasterState;
    // GL's counter-clockwise front, seen through a positive-height Vulkan viewport (draw() passes it
    // with minY/maxY swapped, which NVRHI's D3D flip turns back) over the same rows, is clockwise
    rs.setScissorEnable(true).setDepthClipEnable(true).setFrontCounterClockwise(false);
    rs.setCullMode(tri && cull ? (cull == 1 ? nvrhi::RasterCullMode::Back : nvrhi::RasterCullMode::Front) : nvrhi::RasterCullMode::None);
    static const nvrhi::ComparisonFunc zf[8] = {nvrhi::ComparisonFunc::Never, nvrhi::ComparisonFunc::Less, nvrhi::ComparisonFunc::Equal,
                                                nvrhi::ComparisonFunc::LessOrEqual, nvrhi::ComparisonFunc::Greater, nvrhi::ComparisonFunc::NotEqual,
                                                nvrhi::ComparisonFunc::GreaterOrEqual, nvrhi::ComparisonFunc::Always};
    auto& ds = d.renderState.depthStencilState;
    ds.setDepthTestEnable(zm & 1).setDepthFunc(zf[zm >> 1 & 7]).setDepthWriteEnable((zm & 1) && (zm >> 4 & 1));
    if (!(zm & 1) && (zm >> 4 & 1)) ds.setDepthTestEnable(true).setDepthFunc(nvrhi::ComparisonFunc::Always).setDepthWriteEnable(false);
    // R3 step 4: in the scene, an opaque perspective draw that writes depth writes its motion too (what
    // is seen there); a full-screen ortho quad that writes depth must not hide that
    bool mv_out = obj_mv && T->omv && p->fs_mv && !(cm & 1) && (zm & 1) && (zm >> 4 & 1) && xf[0x1026] == 0;
    if (mv_out) d.setPixelShader(p->fs_mv);
    d.renderState.blendState.targets[1].setColorWriteMask(mv_out ? nvrhi::ColorMask::Red | nvrhi::ColorMask::Green : nvrhi::ColorMask(0));
    auto& bt = d.renderState.blendState.targets[0];
    uint32_t mask = ((cm >> 3 & 1) ? 7u : 0u) | (((cm >> 4 & 1) && has_alpha) ? 8u : 0u);
    bt.setColorWriteMask((nvrhi::ColorMask)mask);
    if (cm & 1) {
        bt.enableBlend();
        if (cm >> 11 & 1) {
            bt.setBlendOp(nvrhi::BlendOp::ReverseSubtract).setBlendOpAlpha(nvrhi::BlendOp::ReverseSubtract)
                .setSrcBlend(nvrhi::BlendFactor::One).setDestBlend(nvrhi::BlendFactor::One)
                .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::One);
        } else {
            using F = nvrhi::BlendFactor;
            F da = has_alpha ? F::DstAlpha : F::One, ida = has_alpha ? F::InvDstAlpha : F::Zero;
            const F src[8] = {F::Zero, F::One, F::DstColor, F::InvDstColor, F::Src1Alpha, F::InvSrc1Alpha, da, ida};
            const F dst[8] = {F::Zero, F::One, F::Src1Color, F::InvSrc1Color, F::Src1Alpha, F::InvSrc1Alpha, da, ida};
            F sf = src[cm >> 8 & 7], df = dst[cm >> 5 & 7];
            bt.setSrcBlend(sf).setDestBlend(df).setSrcBlendAlpha(sf).setDestBlendAlpha(df);
        }
    } else if (cm >> 1 & 1) {
        // GX's logic ops are numbered as VkLogicOp; without the device feature, drawn as a copy
        if (has_logic_op) d.renderState.blendState.setLogicOp(true, (uint8_t)(cm >> 12 & 15));
        else if (!logic_op_told) {
            rt_log("vulkan: logic op %u drawn as copy (the GPU has none)", cm >> 12 & 15);
            logic_op_told = true;
        }
    }
    auto slot = std::make_shared<PipeSlot>();
    pipelines.emplace(k, slot);
    ++mk.pipes;
    if (pipe_sync) {
        auto t0 = std::chrono::steady_clock::now();
        slot->h = dev->createGraphicsPipeline(d, T->fb);
        double ms = ms_since(t0);
        mk.pipe_ms += ms;
        mk.worst_ms = std::max(mk.worst_ms, ms);
        slot->ready = true;
        ++pipes_made;
        return slot->h;
    }
    {
        std::lock_guard<std::mutex> lk(pipe_mx);
        pipe_jobs.push_back(PipeJob{d, T->fb, slot});
    }
    pipe_cv.notify_one();
    return pipe_wait(*slot);
}

void draw(uint8_t prim, uint8_t vflags, const uint8_t* pieces, uint32_t npieces) {
    uint32_t n = 0;
    for (uint32_t i = 0, k; i < npieces; ++i) {
        std::memcpy(&k, pieces + (size_t)n * sizeof(GVtx) + 4 * i, 4);
        n += k;
    }
    uint32_t cull = bp[0x00] >> 14 & 3;
    bool tri = prim < 0xA8;
    if (tri && cull == 3) return;
    Prog* p = program_for(vflags);
    if (!p) return;
    ++cnt.draws;

    int offx = s10(bp[0x59]) * 2, offy = s10(bp[0x59] >> 10) * 2;
    float wd = std::fabs(fx(0x101A)), ht = std::fabs(fx(0x101B));
    float vx = 0, vy = 0;
    int sx0 = (int)(bp[0x20] >> 12 & 0x7FF) - offx, sy0 = (int)(bp[0x20] & 0x7FF) - offy;
    int sx1 = (int)(bp[0x21] >> 12 & 0x7FF) - offx + 1, sy1 = (int)(bp[0x21] & 0x7FF) - offy + 1;
    sx0 = std::max(sx0, 0); sy0 = std::max(sy0, 0); sx1 = std::min(sx1, EFB_W); sy1 = std::min(sy1, EFB_H);
    if (sx1 <= sx0 || sy1 <= sy0) return;
    scene_draw_hook(wd, ht, fx(0x101D) - wd - (float)offx, fx(0x101E) - ht - (float)offy, sx1 - sx0, sy1 - sy0);
    vx = (fx(0x101D) - wd - (float)offx) * SC;
    vy = (fx(0x101E) - ht - (float)offy) * SC;
    nvrhi::GraphicsPipelineHandle pipe = draw_pipe(p, prim, tri, cull);   // after the hook: it may change T
    if (!pipe) { ++draws_skipped; return; }

    // the ring: XF and fragment uniforms when changed, then the vertices
    size_t bytes = (size_t)n * sizeof(GVtx);
    size_t need = bytes + sizeof xf + sizeof(PSUniforms) + 1024;
    if (need > RING_Q) return;                            // shortcut: a draw over 32 MiB is dropped (none seen)
    if (ring_room() < need) next_quarter();             // all of a draw in one quarter
    if (xf_dirty) {
        size_t o = ring_alloc(sizeof xf, 16);
        std::memcpy(ring_ptr + o, xf, sizeof xf);
        xf_base = (uint32_t)(o / 16);
        xf_dirty = false;
    }
    PSUniforms u;
    fill_ps_uniforms(bp, xf, tev_reg, tev_konst, 1, u);
    u.fogf[2] *= SC;                          // the fog's range: x / scale - centre, over half the width; at any scale
    u.fogf[3] *= SC;
    if (!ps_valid || std::memcmp(&u, &ps_last, sizeof u)) {
        size_t o = ring_alloc(sizeof u, sizeof u);
        std::memcpy(ring_ptr + o, &u, sizeof u);
        ps_index = (uint32_t)(o / sizeof u);
        ps_last = u;
        ps_valid = true;
    }
    size_t voff = ring_alloc(bytes, sizeof(GVtx));
    uint32_t base = (uint32_t)(voff / sizeof(GVtx));
    uint32_t at = 0;
    static std::vector<uint32_t> counts;
    counts.clear();
    for (uint32_t i = 0, k; i < npieces; ++i) {
        std::memcpy(&k, pieces, 4);
        std::memcpy(ring_ptr + voff + (size_t)at * sizeof(GVtx), pieces + 4, (size_t)k * sizeof(GVtx));
        counts.push_back(k);
        pieces += 4 + (size_t)k * sizeof(GVtx);
        at += k;
    }

    nvrhi::GraphicsState st;
    nvrhi::IBindingSet* set = draw_set();
    st.setPipeline(pipe).setFramebuffer(T->fb).addBindingSet(set);
    st.viewport.addViewport(nvrhi::Viewport(vx, vx + 2 * wd * SC, vy + 2 * ht * SC, vy, 0.0f, 1.0f));
    st.viewport.addScissorRect(nvrhi::Rect(px(sx0), px(sx1), px(sy0), px(sy1)));
    st.addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(ring).setSlot(0));
    bool quads = prim == 0x80 || prim == 0x88;
    if (quads) st.setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(quad_ibo).setFormat(nvrhi::Format::R32_UINT));
    bool same = set == last_draw_set, after_draw = last_draw_set != nullptr;
    if (same) cl->setEnableAutomaticBarriers(false);
    cl->setGraphicsState(st);
    if (same) cl->setEnableAutomaticBarriers(true);
    last_draw_set = set;
    efb_resolved = false;
    // push constants last as long as draws follow draws (one layout); anything else in between, pushed again
    static uint64_t last_pc;
    uint64_t pcv = (uint64_t)ps_index << 32 | xf_base;
    if (!after_draw || pcv != last_pc) {
        uint32_t pc[2] = {xf_base, ps_index};
        cl->setPushConstants(pc, sizeof pc);
        last_pc = pcv;
    }
    at = base;
    for (uint32_t k : counts) {
        if (quads) cl->drawIndexed(nvrhi::DrawArguments().setVertexCount(k / 4 * 6).setStartVertexLocation(at));
        else cl->draw(nvrhi::DrawArguments().setVertexCount(k).setStartVertexLocation(at));
        at += k;
    }
}

void exec(const std::vector<uint8_t>& data) {
    const uint8_t* p = data.data();
    const uint8_t* end = p + data.size();
    while (p < end) {
        switch (*p++) {
        case VC_BP: bp_set(rd<uint32_t>(p)); break;
        case VC_XF: {
            uint16_t a = rd<uint16_t>(p), n = rd<uint16_t>(p);
            if (a + n > 0x1000 && a < XF_GX_END && std::memcmp(&xf[a], p, 4u * n)) prog_dirty = true;
            std::memcpy(&xf[a], p, 4u * n);
            for (uint32_t r = a >> 2; r < 64 && r <= (a + n - 1u) >> 2; ++r) xf[XV_VALID + r] = 0;
            p += 4u * n;
            xf_dirty = true;
            break;
        }
        case VC_DRAW: {
            uint8_t prim = rd<uint8_t>(p), fl = rd<uint8_t>(p);
            uint32_t pieces = rd<uint32_t>(p);
            draw(prim, fl, p, pieces);
            for (uint32_t i = 0; i < pieces; ++i) {
                uint32_t n = rd<uint32_t>(p);
                p += (size_t)n * sizeof(GVtx);
            }
            break;
        }
        case VC_TEXUP: {
            uint8_t m = rd<uint8_t>(p);
            uint32_t id = rd<uint32_t>(p);
            int w = rd<uint16_t>(p), h = rd<uint16_t>(p), levels = rd<uint8_t>(p);
            Tex& t = texs[id];
            ensure_tex(t, w, h, levels, false, "gx texture");
            last_draw_set = nullptr;
            for (int l = 0; l < levels; ++l) {
                int lw = std::max(1, w >> l), lh = std::max(1, h >> l);
                cl->writeTexture(t.t, 0, l, p, (size_t)lw * 4);
                p += (size_t)lw * lh * 4;
            }
            map_src[m] = id;
            set_dirty = true;
            break;
        }
        case VC_TEXBIND: { uint8_t m = rd<uint8_t>(p); map_src[m] = rd<uint32_t>(p); set_dirty = true; break; }
        case VC_TEXEFB: { uint8_t m = rd<uint8_t>(p); map_src[m] = 1ull << 32 | rd<uint32_t>(p); set_dirty = true; break; }
        case VC_FRAME: break;
        case VC_DRAWDONE: gx_draw_done_reached(); break;
        case VC_XFPREV: {                                  // R3 step 4: the previous value of what was just loaded
            static const bool off = std::getenv("SWBF3_NO_PREVMTX") != nullptr;
            uint16_t a = rd<uint16_t>(p), n = rd<uint16_t>(p);
            if (!off && obj_mv && n && a + n <= 0x100) {
                std::memcpy(&xf[XV_PREV + a], p, 4u * n);
                for (uint32_t r = a >> 2; r <= (a + n - 1u) >> 2; ++r) xf[XV_VALID + r] = 1;
                xf_dirty = true;
            }
            p += 4u * n;
            break;
        }
        default: rt_die("vulkan: bad record byte %02X", p[-1]);
        }
    }
}

// ---- R3: the scene at its own scale, camera motion vectors, the upscaler -------------------------
// docs/renderer_plan.md section 3. With --upscale the frame is drawn in three parts:
//   out:   everything before the 3D scene (shadow maps, their copies) on out_t, at the output scale
//   scene: from the first perspective draw over (nearly) the whole picture, on scene_t at the render
//          scale, jittered; EFB copies in it are taken from scene_t
//   done:  from the scene's end on out_t: the upscaler's output, then the post effects and the HUD
// The scene ends at the XFB copy, or earlier at an event (an EFB copy to a texture, or an ortho draw):
// the first after as many events as the last frame's scene had before its last perspective draw. So
// the bloom chain's first copy or a menu's first 2D draw after its 3D background ends it, while a copy
// or a 2D draw that perspective draws still follow (a refraction buffer, a full-screen tint) does not.
// A frame without a scene stays on out_t throughout (menus without 3D).
enum class Up { off, linear, fsr };
Up upscaler = Up::off;
float scene_scale = 1;
enum class Phase { out, scene, done };
Phase phase = Phase::out;
int scene_events = 0, last_persp_event = 0, scene_cut = 0;
// the scene's camera: projection (XF 0x1020..0x1025), viewport (scene pixels, signed half sizes),
// depth mapping, view (XF_HOST_VIEW, which the port puts into the FIFO); and the last frame's
struct SceneCam { float p[6]; float vx, vy, wd, ht, zfar, zrange; float view[12]; bool view_ok; };
SceneCam cam, cam_prev;
bool cam_prev_ok = false;
int scene_vw = EFB_W, scene_vh = EFB_H;               // the scene's viewport (EFB pixels): the upscaler's sizes
float jit_x = 0, jit_y = 0;                           // this frame's jitter, scene pixels
bool cam_words_set = false;                           // XV_REL / XV_PPROJ hold this scene's camera motion
uint32_t jit_index = 0;
int jit_phases = 8;
uint64_t scene_count = 0;
nvrhi::ShaderHandle blit_fs, mv_fs;
nvrhi::BindingLayoutHandle blit_layout, mv_layout;
std::unordered_map<uint64_t, nvrhi::GraphicsPipelineHandle> r3_pipes;
std::chrono::steady_clock::time_point last_scene_time;

const char* BLIT_FS = R"(#version 450
layout(set = 0, binding = 0) uniform texture2D col_t;
layout(set = 0, binding = 1) uniform texture2D dep_t;
layout(set = 0, binding = 16) uniform sampler pt;
layout(set = 0, binding = 17) uniform sampler ln;
layout(push_constant) uniform PC { vec4 k; } pc;     // source pixels per target pixel (x, y)
layout(location = 0) out vec4 o;
void main() {
    vec2 sp = gl_FragCoord.xy * pc.k.xy;
    o = texture(sampler2D(col_t, ln), sp / vec2(textureSize(sampler2D(col_t, ln), 0)));
    ivec2 ds = textureSize(sampler2D(dep_t, pt), 0) - 1;
    gl_FragDepth = texelFetch(sampler2D(dep_t, pt), min(ivec2(sp), ds), 0).r;
}
)";

// Camera motion: each pixel's depth back to the eye space of this frame's camera, through the last
// frame's view (rel = V_prev V_cur^-1) and projection, to where it was; in scene pixels, from the
// unjittered position (what the upscaler takes: previous = current + mv). Far pixels (the clear's
// depth: sky) move with the rotation only.
const char* MV_FS = R"(#version 450
layout(set = 0, binding = 1) uniform texture2D dep_t;
layout(set = 0, binding = 2) uniform texture2D omv_t;
layout(set = 0, binding = 16) uniform sampler pt;
layout(push_constant) uniform PC { vec4 cur; vec4 pz; vec4 prev; vec4 vp; vec4 zj; vec4 r0; vec4 r1; vec4 r2; } pc;
layout(location = 0) out vec2 o;
void main() {
    vec2 dm = texelFetch(sampler2D(omv_t, pt), ivec2(gl_FragCoord.xy), 0).xy;
    if (dm.x < 30000.0) { o = dm; return; }           // a draw's own motion (R3 step 4)
    vec2 pu = gl_FragCoord.xy - pc.zj.zw;
    float d = texelFetch(sampler2D(dep_t, pt), ivec2(gl_FragCoord.xy), 0).r;
    vec2 sg = sign(pc.vp.zw);
    vec2 n = ((pu - pc.vp.xy) / abs(pc.vp.zw) - 1.0) * sg;
    vec4 e;
    if (d >= 0.9999999) {
        e = vec4((n.x + pc.cur.y) / pc.cur.x, (n.y + pc.cur.w) / pc.cur.z, -1.0, 0.0);
    } else {
        float zn = (d - pc.zj.x) / pc.zj.y;
        float ze = -pc.pz.y / (zn + pc.pz.x);
        e = vec4(-ze * (n.x + pc.cur.y) / pc.cur.x, -ze * (n.y + pc.cur.w) / pc.cur.z, ze, 1.0);
    }
    vec3 q = vec3(dot(pc.r0, e), dot(pc.r1, e), dot(pc.r2, e));
    float w = -q.z;
    if (w <= 1e-6) { o = vec2(0.0); return; }
    vec2 m = vec2((pc.prev.x * q.x + pc.prev.y * q.z) / w, (pc.prev.z * q.y + pc.prev.w * q.z) / w) * sg;
    o = pc.vp.xy + (m + 1.0) * abs(pc.vp.zw) - pu;
}
)";

// kind 0: blit (colour mask in extra, depth always written); kind 1: motion vectors
nvrhi::GraphicsPipelineHandle r3_pipe(int kind, nvrhi::IFramebuffer* fb, uint32_t extra) {
    uint64_t k = (uint64_t)kind << 56 | (uint64_t)fb->getFramebufferInfo().colorFormats.size() << 52 |
                 (uint64_t)(uint32_t)fb->getFramebufferInfo().colorFormats[0] << 32 | extra;
    if (auto it = r3_pipes.find(k); it != r3_pipes.end()) return it->second;
    nvrhi::GraphicsPipelineDesc d;
    d.renderState.rasterState.setCullNone().setScissorEnable(false).setDepthClipEnable(true);
    if (kind == 0) {
        d.setVertexShader(fs_vs).setPixelShader(blit_fs).addBindingLayout(blit_layout);
        d.renderState.blendState.targets[0].setColorWriteMask((nvrhi::ColorMask)(extra & 15));
        d.renderState.blendState.targets[1].setColorWriteMask(nvrhi::ColorMask(0));
        d.renderState.depthStencilState.setDepthTestEnable(true).setDepthWriteEnable(true).setDepthFunc(nvrhi::ComparisonFunc::Always);
    } else {
        d.setVertexShader(fs_vs).setPixelShader(mv_fs).addBindingLayout(mv_layout);
        d.renderState.depthStencilState.setDepthTestEnable(false).setDepthWriteEnable(false);
    }
    nvrhi::GraphicsPipelineHandle p = dev->createGraphicsPipeline(d, fb);
    r3_pipes.emplace(k, p);
    return p;
}

// src's colour (bilinear) and depth (nearest) over all of dst; colour only where mask says
void blit(Target& src, Target& dst, uint32_t mask) {
    static std::unordered_map<nvrhi::ITexture*, nvrhi::BindingSetHandle> bsets;
    nvrhi::BindingSetHandle& set = bsets[src.col.Get()];
    if (!set) {
        nvrhi::BindingSetDesc d;
        d.addItem(nvrhi::BindingSetItem::Texture_SRV(0, src.col)).addItem(nvrhi::BindingSetItem::Texture_SRV(1, src.dep))
            .addItem(nvrhi::BindingSetItem::Sampler(0, point_sampler)).addItem(nvrhi::BindingSetItem::Sampler(1, linear_sampler))
            .addItem(nvrhi::BindingSetItem::PushConstants(0, 16));
        set = dev->createBindingSet(d, blit_layout);
    }
    last_draw_set = nullptr;
    nvrhi::GraphicsState st;
    st.setPipeline(r3_pipe(0, dst.fb, mask)).setFramebuffer(dst.fb).addBindingSet(set);
    st.viewport.addViewportAndScissorRect(nvrhi::Viewport((float)dst.w, (float)dst.h));
    cl->setGraphicsState(st);
    float k[4] = {(float)src.w / (float)dst.w, (float)src.h / (float)dst.h, 0, 0};
    cl->setPushConstants(k, sizeof k);
    cl->draw(nvrhi::DrawArguments().setVertexCount(3));
}

// 3x4 affine: out = a * b^-1
void rel_view(const float* a, const float* b, double* out) {
    double r[3][3], t[3];
    for (int i = 0; i < 3; ++i) { for (int j = 0; j < 3; ++j) r[i][j] = b[i * 4 + j]; t[i] = b[i * 4 + 3]; }
    double det = r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0]) +
                 r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]);
    if (std::fabs(det) < 1e-12) det = 1e-12;
    double inv[3][4];
    inv[0][0] = (r[1][1] * r[2][2] - r[1][2] * r[2][1]) / det; inv[0][1] = (r[0][2] * r[2][1] - r[0][1] * r[2][2]) / det;
    inv[0][2] = (r[0][1] * r[1][2] - r[0][2] * r[1][1]) / det; inv[1][0] = (r[1][2] * r[2][0] - r[1][0] * r[2][2]) / det;
    inv[1][1] = (r[0][0] * r[2][2] - r[0][2] * r[2][0]) / det; inv[1][2] = (r[0][2] * r[1][0] - r[0][0] * r[1][2]) / det;
    inv[2][0] = (r[1][0] * r[2][1] - r[1][1] * r[2][0]) / det; inv[2][1] = (r[0][1] * r[2][0] - r[0][0] * r[2][1]) / det;
    inv[2][2] = (r[0][0] * r[1][1] - r[0][1] * r[1][0]) / det;
    for (int i = 0; i < 3; ++i) inv[i][3] = -(inv[i][0] * t[0] + inv[i][1] * t[1] + inv[i][2] * t[2]);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            out[i * 4 + j] = a[i * 4 + 0] * inv[0][j] + a[i * 4 + 1] * inv[1][j] + a[i * 4 + 2] * inv[2][j] + (j == 3 ? a[i * 4 + 3] : 0.0);
}

bool camera_jumped(const double* rel) {                 // a cut or a respawn: no history
    double tr = std::sqrt(rel[3] * rel[3] + rel[7] * rel[7] + rel[11] * rel[11]);
    return tr > 50.0 || rel[0] + rel[5] + rel[10] < 2.0;  // over 50 units, or a turn of over 60 degrees
}

void mv_pass(const double* rel, bool have_prev) {
    static nvrhi::BindingSetHandle set;
    static nvrhi::FramebufferHandle fb;
    if (!set) {
        nvrhi::BindingSetDesc d;
        d.addItem(nvrhi::BindingSetItem::Texture_SRV(1, scene_t.dep)).addItem(nvrhi::BindingSetItem::Texture_SRV(2, scene_t.omv))
            .addItem(nvrhi::BindingSetItem::Sampler(0, point_sampler)).addItem(nvrhi::BindingSetItem::PushConstants(0, 128));
        set = dev->createBindingSet(d, mv_layout);
        fb = dev->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(scene_t.mv));
    }
    last_draw_set = nullptr;
    if (!have_prev) {
        cl->clearTextureFloat(scene_t.mv, nvrhi::AllSubresources, nvrhi::Color(0));
        return;
    }
    nvrhi::GraphicsState st;
    st.setPipeline(r3_pipe(1, fb, 0)).setFramebuffer(fb).addBindingSet(set);
    st.viewport.addViewportAndScissorRect(nvrhi::Viewport((float)scene_t.w, (float)scene_t.h));
    cl->setGraphicsState(st);
    const SceneCam& c = cam;
    const SceneCam& q = cam_prev;
    float pcd[32] = {c.p[0], c.p[1], c.p[2], c.p[3], c.p[4], c.p[5], q.p[4], q.p[5], q.p[0], q.p[1], q.p[2], q.p[3],
                     c.vx, c.vy, c.wd, c.ht, c.zfar, c.zrange, jit_x, jit_y};
    for (int i = 0; i < 12; ++i) pcd[20 + i] = (float)rel[i];
    cl->setPushConstants(pcd, sizeof pcd);
    cl->draw(nvrhi::DrawArguments().setVertexCount(3));
}

#ifdef SWBF3_FFX
// AMD FSR through the FidelityFX SDK's ffx API (amd_fidelityfx_loader_vk.dll, which loads the signed
// amd_fidelityfx_upscaler_vk.dll next to it), on our own VkDevice and command buffer
namespace fsr {
SDL_SharedObject* lib = nullptr;
PfnFfxCreateContext Create;
PfnFfxQuery Query;
PfnFfxDispatch Dispatch;
ffxContext ctx = nullptr;
std::string version;

void message(uint32_t type, const wchar_t* m) {
    std::string s;
    for (; *m; ++m) s += (char)(*m < 128 ? *m : '?');
    static int n = 0;
    if (n++ < 50) rt_log("fsr: %s: %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", s.c_str());
}

bool init(const std::string& want, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) {
    lib = SDL_LoadObject("amd_fidelityfx_loader_vk.dll");
    if (!lib) { rt_log("fsr: amd_fidelityfx_loader_vk.dll not found (tools/get_render_deps.sh): %s", SDL_GetError()); return false; }
    Create = (PfnFfxCreateContext)SDL_LoadFunction(lib, "ffxCreateContext");
    Query = (PfnFfxQuery)SDL_LoadFunction(lib, "ffxQuery");
    Dispatch = (PfnFfxDispatch)SDL_LoadFunction(lib, "ffxDispatch");
    if (!Create || !Query || !Dispatch) { rt_log("fsr: the loader DLL lacks the ffx API"); return false; }
    VkDeviceContext dc{vdev, gpu, VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr};
    // the upscaler versions the DLL has (newest first); --upscale fsr2/fsr3/fsr4 picks the first of that
    // major number, plain fsr the first of 3 or newer
    uint64_t n = 0;
    ffxQueryDescGetVersions q{};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    q.device = &dc;
    q.outputCount = &n;
    Query(nullptr, &q.header);
    std::vector<uint64_t> ids(n);
    std::vector<const char*> names(n);
    q.versionIds = ids.data();
    q.versionNames = names.data();
    if (n) Query(nullptr, &q.header);
    std::string list;
    int pick = -1;
    char major = want.size() == 4 ? want[3] : 0;          // fsr2 -> '2'
    for (uint64_t i = 0; i < n; ++i) {
        const char* nm = names[i] ? names[i] : "?";
        list += std::string(i ? ", " : "") + nm;
        const char* d = nm + std::strcspn(nm, "0123456789");
        if (pick < 0 && (major ? *d == major : *d >= '3')) pick = (int)i;   // plain fsr: the newest of 3 and up (2.3.4 darkens)
    }
    rt_log("fsr: upscaler versions in the DLL: %s", list.c_str());
    if (major && pick < 0) rt_log("fsr: no %s in the DLL: its default", want.c_str());

    ffxCreateBackendVKDesc be{};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    be.deviceContext = dc;
    ffxCreateContextDescUpscaleVersion ver{};
    ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
    ver.version = FFX_UPSCALER_VERSION;
    ffxOverrideVersion ov{};
    ov.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    ffxCreateContextDescUpscale cd{};
    cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    cd.flags = FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE | (std::getenv("SWBF3_FSR_DEBUG") ? FFX_UPSCALE_ENABLE_DEBUG_CHECKING : 0u) |
               (std::getenv("SWBF3_FSR_DEBUG_VIEW") ? FFX_UPSCALE_ENABLE_DEBUG_VISUALIZATION : 0u);
    if (const char* e = std::getenv("SWBF3_FSR_CFLAGS")) cd.flags = (uint32_t)std::strtoul(e, nullptr, 0);
    cd.maxRenderSize = {rw, rh};
    cd.maxUpscaleSize = {ow, oh};
    cd.fpMessage = message;
    cd.header.pNext = &be.header;
    be.header.pNext = &ver.header;
    if (pick >= 0) { ov.versionId = ids[pick]; ver.header.pNext = &ov.header; }
    ffxReturnCode_t r = Create(&ctx, &cd.header, nullptr);
    if (r != FFX_API_RETURN_OK) { rt_log("fsr: context creation failed (%u)", r); ctx = nullptr; return false; }
    ffxQueryGetProviderVersion pv{};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    Query(&ctx, &pv.header);
    version = pv.versionName ? pv.versionName : "?";
    rt_log("fsr: %s, up to %u x %u to %u x %u", version.c_str(), rw, rh, ow, oh);
    return true;
}

void jitter(uint32_t index, uint32_t rw, uint32_t ow, float& x, float& y, int& phases) {
    ffxQueryDescUpscaleGetJitterPhaseCount pc{};
    pc.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTERPHASECOUNT;
    pc.renderWidth = rw;
    pc.displayWidth = ow;
    pc.pOutPhaseCount = &phases;
    ffxReturnCode_t r1 = Query(&ctx, &pc.header);
    if (phases <= 0) phases = 8;
    ffxQueryDescUpscaleGetJitterOffset jo{};
    jo.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTEROFFSET;
    jo.index = (int32_t)(index % (uint32_t)phases);
    jo.phaseCount = phases;
    jo.pOutX = &x;
    jo.pOutY = &y;
    ffxReturnCode_t r2 = Query(&ctx, &jo.header);
    static int told = 0;
    if (told++ < 3) rt_log("fsr: jitter query %u %u: %d phases, %f %f", r1, r2, phases, x, y);
}

FfxApiResource res(nvrhi::ITexture* t, uint32_t usage, uint32_t state) {
    const nvrhi::TextureDesc& d = t->getDesc();
    FfxApiResourceDescription rd{};
    rd.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
    rd.format = d.format == nvrhi::Format::D32 ? FFX_API_SURFACE_FORMAT_R32_FLOAT
              : d.format == nvrhi::Format::RG16_FLOAT ? FFX_API_SURFACE_FORMAT_R16G16_FLOAT : FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
    rd.width = d.width;
    rd.height = d.height;
    rd.depth = 1;
    rd.mipCount = 1;
    rd.usage = usage;
    return ffxApiGetResourceVK((void*)(VkImage)t->getNativeObject(nvrhi::ObjectTypes::VK_Image).pointer, rd, state);
}

bool dispatch(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, bool reset, float ms) {
    cl->clearState();
    cl->setTextureState(scene_t.col, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    cl->setTextureState(scene_t.dep, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    cl->setTextureState(scene_t.mv, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    cl->setTextureState(out_t.col, nvrhi::AllSubresources, nvrhi::ResourceStates::UnorderedAccess);
    cl->commitBarriers();
    ffxDispatchDescUpscale d{};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = (void*)(VkCommandBuffer)cl->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer).pointer;
    d.color = res(scene_t.col, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    d.depth = res(scene_t.dep, FFX_API_RESOURCE_USAGE_DEPTHTARGET, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    d.motionVectors = res(scene_t.mv, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    d.output = res(out_t.col, FFX_API_RESOURCE_USAGE_UAV, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    d.jitterOffset = {jit_x, jit_y};
    d.motionVectorScale = {1.0f, 1.0f};
    d.renderSize = {rw, rh};
    d.upscaleSize = {ow, oh};
    static float sharp = std::getenv("SWBF3_FSR_SHARPNESS") ? (float)std::atof(std::getenv("SWBF3_FSR_SHARPNESS")) : 0.0f;
    d.enableSharpening = sharp > 0;
    d.sharpness = sharp;
    d.frameTimeDelta = ms;
    d.preExposure = 1.0f;
    d.reset = reset;
    float p4 = cam.p[4], p5 = cam.p[5];
    d.cameraNear = std::fabs(p5 / (p4 - 1.0f));
    d.cameraFar = std::fabs(p4) > 1e-9f ? std::fabs(p5 / p4) : 1e6f;
    d.cameraFovAngleVertical = 2.0f * std::atan(1.0f / std::max(std::fabs(cam.p[2]), 1e-6f));
    d.viewSpaceToMetersFactor = 1.0f;
    d.flags = std::getenv("SWBF3_FSR_DFLAGS") ? (uint32_t)std::strtoul(std::getenv("SWBF3_FSR_DFLAGS"), nullptr, 0) : FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
    if (std::getenv("SWBF3_FSR_DEBUG_VIEW")) d.flags |= FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW;
    ffxReturnCode_t r = Dispatch(&ctx, &d.header);
    cl->clearState();
    if (r != FFX_API_RETURN_OK) {
        static int told = 0;
        if (told++ < 5) rt_log("fsr: dispatch failed (%u)", r);
        return false;
    }
    return true;
}
}  // namespace fsr
#endif

void upscale_setup() {
    std::string u = opt.upscale;
    if (u.empty() || u == "off" || u == "none") return;
    if (u == "linear") upscaler = Up::linear;
    else if (u == "fsr" || u == "fsr2" || u == "fsr3" || u == "fsr4") upscaler = Up::fsr;
    else rt_die("video: --upscale is off, linear, fsr, fsr2, fsr3 or fsr4 (not %s)", u.c_str());
    const std::string& q = opt.upscale_quality;
    if (!q.empty() && q != "quality" && q != "balanced" && q != "performance" && q != "ultra" && q != "native")
        rt_die("video: --upscale-quality is quality, balanced, performance, ultra or native (not %s)", q.c_str());
    float ratio = q == "balanced" ? 1.7f : q == "performance" ? 2.0f : q == "ultra" ? 3.0f : q == "native" ? 1.0f : 1.5f;
    scene_scale = opt.render_scale > 0 ? opt.render_scale : (float)S / ratio;
    if (msaa > 1) { rt_log("video: no MSAA with --upscale (the upscaler wants aliased input)"); msaa = 1; }
    rt_log("video: upscaler %s, the scene at x%.3g of the EFB, output x%d", u.c_str(), scene_scale, S);
#ifdef SWBF3_FFX
    if (upscaler == Up::fsr) {
        uint32_t rw = (uint32_t)std::lround(EFB_W * scene_scale), rh = (uint32_t)std::lround(EFB_H * scene_scale);
        if (!fsr::init(u, rw, rh, (uint32_t)(EFB_W * S), (uint32_t)(EFB_H * S))) {
            rt_log("video: no FSR: the scene is scaled up bilinearly");
            upscaler = Up::linear;
        }
    }
#else
    if (upscaler == Up::fsr) { rt_log("video: this build has no FSR (deps/FidelityFX-SDK): bilinear"); upscaler = Up::linear; }
#endif
}

void upscale_shaders() {
    if (upscaler == Up::off) return;
    blit_fs = make_shader(nvrhi::ShaderType::Pixel, BLIT_FS);
    mv_fs = make_shader(nvrhi::ShaderType::Pixel, MV_FS);
    if (!blit_fs || !mv_fs) rt_die("vulkan: an upscaler shader does not compile");
    nvrhi::VulkanBindingOffsets offs;
    offs.setShaderResourceOffset(0).setSamplerOffset(16).setConstantBufferOffset(32).setUnorderedAccessViewOffset(48);
    nvrhi::BindingLayoutDesc bl;
    bl.setVisibility(nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel).setBindingOffsets(offs);
    bl.addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)).addItem(nvrhi::BindingLayoutItem::Sampler(1))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0, 16));
    blit_layout = dev->createBindingLayout(bl);
    nvrhi::BindingLayoutDesc ml;
    ml.setVisibility(nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel).setBindingOffsets(offs);
    ml.addItem(nvrhi::BindingLayoutItem::Texture_SRV(1)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0, 128));
    mv_layout = dev->createBindingLayout(ml);
}

constexpr uint32_t XF_HOST_JITTER = XV_JIT;            // the jitter, EFB pixels (x, y): the renderer's own words
void set_jitter(float x, float y) {
    static const bool flip = std::getenv("SWBF3_JITTER_FLIPY") != nullptr;
    float jx = x / SC, jy = (flip ? -y : y) / SC;
    std::memcpy(&xf[XF_HOST_JITTER], &jx, 4);
    std::memcpy(&xf[XF_HOST_JITTER + 1], &jy, 4);
    xf_dirty = true;
}

void begin_scene() {
    efb_resolve();
    T = &scene_t;
    SC = scene_t.s;
    blit(out_t, scene_t, 15);                             // what is in the EFB so far, at the scene's scale
    if (obj_mv) cl->clearTextureFloat(scene_t.omv, nvrhi::AllSubresources, nvrhi::Color(MV_NONE));
    std::memcpy(&xf[XV_SC], &SC, 4);
    cam_words_set = false;
    xf_dirty = true;
    phase = Phase::scene;
    scene_events = 0;
    last_persp_event = 0;
    jit_x = jit_y = 0;
#ifdef SWBF3_FFX
    if (upscaler == Up::fsr) fsr::jitter(jit_index, (uint32_t)std::lround(scene_vw * scene_scale), (uint32_t)(scene_vw * S), jit_x, jit_y, jit_phases);
#endif
    set_jitter(jit_x, jit_y);
}

std::vector<uint8_t> read_texture(nvrhi::ITexture* tex, int w, int h, nvrhi::Format f, int bpp);
float half_to_float(uint16_t h) {
    uint32_t sgn = (uint32_t)(h >> 15) << 31, e = h >> 10 & 31, m = h & 1023, u;
    if (e == 0) { float f = (float)m / 16777216.0f; return sgn ? -f : f; }
    if (e == 31) u = sgn | 0x7F800000u | m << 13;
    else u = sgn | (e + 112) << 23 | m << 13;
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}
// SWBF3_MV_DUMP=N: every N scenes, the motion vectors as a PNG (x and y in red and green, 8 per pixel
// of motion, 128 none) and some values in the log
void mv_dump(const double* rel) {
    static const int every = std::getenv("SWBF3_MV_DUMP") ? std::atoi(std::getenv("SWBF3_MV_DUMP")) : 0;
    if (!every || !opt.dump_dir) return;
    int w = scene_t.w, h = scene_t.h;
    uint64_t ph = scene_count % (uint64_t)every;
    if (ph == (uint64_t)every - 1 || ph <= 1) {   // the scene's colour, this and the last
        std::vector<uint8_t> c = read_texture(scene_t.col, w, h, nvrhi::Format::RGBA8_UNORM, 4);
        char name[64];
        std::snprintf(name, sizeof name, "/col_%06llu.png", (unsigned long long)scene_count);
        write_png(std::string(opt.dump_dir) + name, w, h, c.data());
    }
    if (ph > 1) return;
    std::vector<uint8_t> raw = read_texture(scene_t.mv, w, h, nvrhi::Format::RG16_FLOAT, 4);
    std::vector<uint8_t> png((size_t)w * h * 4);
    double sx = 0, sy = 0, mx = 0;
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        uint16_t a, b;
        std::memcpy(&a, &raw[i * 4], 2);
        std::memcpy(&b, &raw[i * 4 + 2], 2);
        float x = half_to_float(a), y = half_to_float(b);
        sx += x; sy += y; mx = std::max(mx, (double)std::hypot(x, y));
        png[i * 4] = (uint8_t)std::clamp(128.0f + x * 8, 0.0f, 255.0f);
        png[i * 4 + 1] = (uint8_t)std::clamp(128.0f + y * 8, 0.0f, 255.0f);
        png[i * 4 + 2] = 128;
        png[i * 4 + 3] = 255;
    }
    auto at = [&](int x, int y) {
        uint16_t a, b;
        size_t i = (size_t)y * w + x;
        std::memcpy(&a, &raw[i * 4], 2);
        std::memcpy(&b, &raw[i * 4 + 2], 2);
        static char buf[64];
        std::snprintf(buf, sizeof buf, "(%.2f %.2f)", half_to_float(a), half_to_float(b));
        return std::string(buf);
    };
    rt_log("mvdump %llu: mean %.3f %.3f max %.2f; corners %s %s centre %s %s %s; rel %.4f %.4f %.4f %.3f / %.4f %.4f %.4f %.3f / %.4f %.4f %.4f %.3f",
           (unsigned long long)scene_count, sx / (w * h), sy / (w * h), mx, at(20, 20).c_str(), at(w - 20, 20).c_str(),
           at(w / 2, h * 4 / 10).c_str(), at(20, h * 7 / 10).c_str(), at(w - 20, h * 7 / 10).c_str(),
           rel[0], rel[1], rel[2], rel[3], rel[4], rel[5], rel[6], rel[7], rel[8], rel[9], rel[10], rel[11]);
    char name[64];
    std::snprintf(name, sizeof name, "/mv_%06llu.png", (unsigned long long)scene_count);
    write_png(std::string(opt.dump_dir) + name, w, h, png.data());
    std::snprintf(name, sizeof name, "/mv_%06llu.rg16f", (unsigned long long)scene_count);   // raw, rows top first
    if (FILE* f = std::fopen((std::string(opt.dump_dir) + name).c_str(), "wb")) { std::fwrite(raw.data(), 1, raw.size(), f); std::fclose(f); }
}

// SWBF3_MV_DUMP with draw motion: what the draws wrote (omv_N.rg16f, MV_NONE where none), and the
// camera's motion alone for the same scene (cam_N.rg16f); that scene's upscaler then has camera motion only
void mv_dump_draws(const double* rel, bool have_prev) {
    static const int every = std::getenv("SWBF3_MV_DUMP") ? std::atoi(std::getenv("SWBF3_MV_DUMP")) : 0;
    if (!obj_mv || !every || scene_count % (uint64_t)every || !opt.dump_dir || !have_prev) return;
    int w = scene_t.w, h = scene_t.h;
    char name[64];
    std::vector<uint8_t> raw = read_texture(scene_t.omv, w, h, nvrhi::Format::RG16_FLOAT, 4);
    std::snprintf(name, sizeof name, "/omv_%06llu.rg16f", (unsigned long long)scene_count);
    if (FILE* f = std::fopen((std::string(opt.dump_dir) + name).c_str(), "wb")) { std::fwrite(raw.data(), 1, raw.size(), f); std::fclose(f); }
    cl->clearTextureFloat(scene_t.omv, nvrhi::AllSubresources, nvrhi::Color(MV_NONE));
    mv_pass(rel, have_prev);
    raw = read_texture(scene_t.mv, w, h, nvrhi::Format::RG16_FLOAT, 4);
    std::snprintf(name, sizeof name, "/cam_%06llu.rg16f", (unsigned long long)scene_count);
    if (FILE* f = std::fopen((std::string(opt.dump_dir) + name).c_str(), "wb")) { std::fwrite(raw.data(), 1, raw.size(), f); std::fclose(f); }
}

void end_scene() {
    efb_resolve();
    ++scene_count;
    auto now = std::chrono::steady_clock::now();
    float ms = scene_count > 1 ? std::chrono::duration<float, std::milli>(now - last_scene_time).count() : 16.7f;
    last_scene_time = now;
    double rel[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    bool have_prev = cam_prev_ok && cam.view_ok && cam_prev.view_ok;
    if (have_prev) rel_view(cam_prev.view, cam.view, rel);
    if (have_prev && camera_jumped(rel)) have_prev = false;
    static const bool log = std::getenv("SWBF3_R3LOG") != nullptr;
    if (log && scene_count % 120 == 0)
        rt_log("r3: scene %llu: view %d prev %d history %d; cut at event %d of %d; move %.3f %.3f %.3f; jitter %.3f %.3f of %d",
               (unsigned long long)scene_count, cam.view_ok, cam_prev_ok, have_prev, scene_cut, scene_events,
               rel[3], rel[7], rel[11], jit_x, jit_y, jit_phases);
    if (log && obj_mv && scene_count % 120 == 0)
        rt_log("r3: draw motion words: scale %.3f, rel move %.3f %.3f %.3f diag %.4f %.4f %.4f, last projection %.3f %.3f %.3f %.3f, %d rows with previous matrices",
               fx(XV_SC), fx(XV_REL + 3), fx(XV_REL + 7), fx(XV_REL + 11), fx(XV_REL), fx(XV_REL + 5), fx(XV_REL + 10),
               fx(XV_PPROJ), fx(XV_PPROJ + 1), fx(XV_PPROJ + 2), fx(XV_PPROJ + 3), (int)std::count(&xf[XV_VALID], &xf[XV_VALID + 64], 1u));
    mv_dump_draws(rel, have_prev);
    mv_pass(rel, have_prev);
    mv_dump(rel);
    bool done = false;
#ifdef SWBF3_FFX
    if (upscaler == Up::fsr)
        done = fsr::dispatch((uint32_t)std::lround(scene_vw * scene_scale), (uint32_t)std::lround(scene_vh * scene_scale),
                             (uint32_t)(scene_vw * S), (uint32_t)(scene_vh * S), !have_prev, std::clamp(ms, 1.0f, 100.0f));
#endif
    T = &out_t;
    SC = out_t.s;
    blit(scene_t, out_t, done ? 0 : 15);                  // depth (the HUD may test against it); colour without FSR
    phase = Phase::done;
    set_jitter(0, 0);
    cam_prev = cam;
    cam_prev_ok = true;
    ++jit_index;
}

// before a draw (viewport in EFB pixels: half sizes, top left; the scissor's size). A scene is a
// perspective draw whose viewport and scissor both cover nearly the whole picture: a menu's 3D
// model in a box (a full viewport, a small scissor) is not one
void scene_draw_hook(float wd, float ht, float vx, float vy, int sw, int sh) {
    if (upscaler == Up::off) return;
    bool persp = xf[0x1026] == 0;
    bool full = 2 * wd >= 0.9f * EFB_W && 2 * ht >= 0.7f * EFB_H && sw >= 0.9f * EFB_W && sh >= 0.7f * EFB_H;
    if (!persp) {                                         // an ortho draw: an event the scene may end at
        if (phase == Phase::scene && scene_events >= scene_cut) end_scene();
        if (phase != Phase::out) ++scene_events;
        return;
    }
    if (!full) return;
    if (phase == Phase::out) {
        bool origin = std::fabs(vx) < 1 && std::fabs(vy) < 1;
        scene_vw = origin ? (int)std::lround(2 * wd) : EFB_W;
        scene_vh = origin ? (int)std::lround(2 * ht) : EFB_H;
        begin_scene();
    }
    last_persp_event = scene_events;
    if (phase == Phase::scene) {
        for (int i = 0; i < 6; ++i) cam.p[i] = fx(0x1020 + i);
        cam.vx = vx * SC;
        cam.vy = vy * SC;
        cam.wd = fx(0x101A) * SC;
        cam.ht = fx(0x101B) * SC;
        cam.zfar = fx(0x101F) / 16777216.0f;
        cam.zrange = fx(0x101C) / 16777216.0f;
        // the port's camera words (swbf3_layer.cpp): the rotation camera to world (3x4, no translation),
        // then the view's translation; the view (world to eye) is the rotation transposed, with it
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 4; ++j) cam.view[i * 4 + j] = j < 3 ? fx(XF_HOST_VIEW + j * 4 + i) : fx(XF_HOST_VIEW + 12 + i);
        cam.view_ok = xf[XF_HOST_VIEW] || xf[XF_HOST_VIEW + 5] || xf[XF_HOST_VIEW + 10];
        // the camera's motion, for the vertex shader's fallback; again whenever the view changes (the
        // scene's first draws, the sky, come before this frame's view does)
        static float words_view[12];
        if (obj_mv && (!cam_words_set || std::memcmp(words_view, cam.view, sizeof words_view))) {
            std::memcpy(words_view, cam.view, sizeof words_view);
            double rel[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            if (cam_prev_ok && cam.view_ok && cam_prev.view_ok) rel_view(cam_prev.view, cam.view, rel);
            for (int i = 0; i < 12; ++i) { float f = (float)rel[i]; std::memcpy(&xf[XV_REL + i], &f, 4); }
            std::memcpy(&xf[XV_PPROJ], cam_prev_ok ? cam_prev.p : cam.p, 16);
            cam_words_set = true;
            xf_dirty = true;
        }
    }
}

// before an EFB copy (to a texture: an event; to the XFB: the frame's end)
void scene_copy_hook(bool xfb) {
    if (upscaler == Up::off) return;
    if (xfb) {
        std::memset(&xf[XV_VALID], 0, 64 * 4);           // previous matrices are a frame's own
        xf_dirty = true;
        if (phase == Phase::scene) end_scene();
        if (phase != Phase::out) scene_cut = last_persp_event;
        else cam_prev_ok = false;                         // a frame without a scene: no history after it
        phase = Phase::out;
        return;
    }
    if (phase == Phase::scene && scene_events >= scene_cut) end_scene();
    if (phase != Phase::out) ++scene_events;
}

// ---- read-back ----------------------------------------------------------------------------------
// tex (w x h, of format f) to CPU rows of bpp bytes
std::vector<uint8_t> read_texture(nvrhi::ITexture* tex, int w, int h, nvrhi::Format f, int bpp) {
    nvrhi::TextureDesc d;
    d.setWidth(w).setHeight(h).setFormat(f);
    nvrhi::StagingTextureHandle st = dev->createStagingTexture(d, nvrhi::CpuAccessMode::Read);
    last_draw_set = nullptr;
    cl->copyTexture(st, nvrhi::TextureSlice().setWidth(w).setHeight(h), tex, nvrhi::TextureSlice().setWidth(w).setHeight(h));
    submit();
    dev->waitForIdle();
    size_t pitch = 0;
    auto* src = static_cast<const uint8_t*>(dev->mapStagingTexture(st, nvrhi::TextureSlice().setWidth(w).setHeight(h),
                                                                     nvrhi::CpuAccessMode::Read, &pitch));
    std::vector<uint8_t> px((size_t)w * h * bpp);
    for (int y = 0; y < h; ++y) std::memcpy(&px[(size_t)y * w * bpp], src + (size_t)y * pitch, (size_t)w * bpp);
    dev->unmapStagingTexture(st);
    return px;
}

void efb_readback(std::vector<uint32_t>& argb, std::vector<uint32_t>& z) {
    int W = T->w, H = T->h;
    efb_resolve();
    std::vector<uint8_t> px = read_texture(T->col, W, H, nvrhi::Format::RGBA8_UNORM, 4);
    static Tex depth32;
    if (!depth32.t) {
        nvrhi::TextureDesc d;
        d.setWidth(W).setHeight(H).setFormat(nvrhi::Format::R32_FLOAT).setIsRenderTarget(true).setDebugName("depth read-back")
            .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource);
        depth32.t = dev->createTexture(d);
        depth32.w = W;
        depth32.h = H;
    }
    copy_pass(fb_for(depth32), W, H, 0, 0, 0, 99, 1, 0, 0);
    std::vector<uint8_t> dz = read_texture(depth32.t, W, H, nvrhi::Format::R32_FLOAT, 4);
    argb.resize((size_t)EFB_W * EFB_H);
    z.resize((size_t)EFB_W * EFB_H);
    for (int y = 0; y < EFB_H; ++y)
        for (int x = 0; x < EFB_W; ++x) {
            size_t s = (size_t)std::min((int)(y * SC), H - 1) * W + (size_t)std::min((int)(x * SC), W - 1), d = (size_t)y * EFB_W + x;
            const uint8_t* c = &px[s * 4];
            float f;
            std::memcpy(&f, &dz[s * 4], 4);
            argb[d] = (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            z[d] = (uint32_t)(std::clamp(f, 0.0f, 1.0f) * 16777215.0f);
        }
}

void copy_readback(uint32_t addr, int rb_w, int rb_h, std::vector<uint8_t>& rgba) {
    rgba.assign((size_t)rb_w * rb_h * 4, 0);
    auto it = efb_copies.find(addr);
    if (it == efb_copies.end() || !it->second.t) return;
    const Tex& t = it->second;
    std::vector<uint8_t> px = read_texture(t.t, t.w, t.h, nvrhi::Format::RGBA8_UNORM, 4);
    float ks = (float)t.w / (float)rb_w;                     // the copy's scale (the target's when it was made)
    for (int y = 0; y < rb_h && (int)(y * ks) < t.h; ++y)
        for (int x = 0; x < rb_w && (int)(x * ks) < t.w; ++x)
            std::memcpy(&rgba[((size_t)y * rb_w + x) * 4], &px[((size_t)(y * ks) * t.w + (size_t)(x * ks)) * 4], 4);
}

// ---- the swapchain ------------------------------------------------------------------------------
void make_swapchain() {
    vdev.waitIdle();
    sw.fbs.clear();
    sw.images.clear();
    for (auto s : sw.acquired) vdev.destroySemaphore(s);
    for (auto s : sw.presented) vdev.destroySemaphore(s);
    sw.acquired.clear();
    sw.presented.clear();
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    vk::SurfaceCapabilitiesKHR caps = gpu.getSurfaceCapabilitiesKHR(surface);
    sw.w = std::clamp((uint32_t)std::max(ww, 1), caps.minImageExtent.width, caps.maxImageExtent.width);
    sw.h = std::clamp((uint32_t)std::max(wh, 1), caps.minImageExtent.height, caps.maxImageExtent.height);
    if (caps.currentExtent.width != 0xFFFFFFFFu) { sw.w = caps.currentExtent.width; sw.h = caps.currentExtent.height; }
    auto modes = gpu.getSurfacePresentModesKHR(surface);
    vk::PresentModeKHR mode = vk::PresentModeKHR::eFifo;   // VI paces the presents: never wait for the display
    for (auto m : {vk::PresentModeKHR::eMailbox, vk::PresentModeKHR::eImmediate})
        if (std::find(modes.begin(), modes.end(), m) != modes.end()) { mode = m; break; }
    uint32_t count = std::max(caps.minImageCount + 1, 3u);
    if (caps.maxImageCount) count = std::min(count, caps.maxImageCount);
    vk::SwapchainCreateInfoKHR ci;
    ci.setSurface(surface).setMinImageCount(count).setImageFormat(sw.format).setImageColorSpace(vk::ColorSpaceKHR::eSrgbNonlinear)
        .setImageExtent({sw.w, sw.h}).setImageArrayLayers(1)
        .setImageUsage(vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst)
        .setPreTransform(caps.currentTransform).setCompositeAlpha(vk::CompositeAlphaFlagBitsKHR::eOpaque)
        .setPresentMode(mode).setClipped(true).setOldSwapchain(sw.chain);
    vk::SwapchainKHR old = sw.chain;
    sw.chain = vdev.createSwapchainKHR(ci);
    if (old) vdev.destroySwapchainKHR(old);
    for (vk::Image img : vdev.getSwapchainImagesKHR(sw.chain)) {
        nvrhi::TextureDesc d;
        d.setWidth(sw.w).setHeight(sw.h).setFormat(nvrhi::Format::BGRA8_UNORM).setIsRenderTarget(true)
            .setDebugName("swapchain").setInitialState(nvrhi::ResourceStates::Present).setKeepInitialState(true);
        nvrhi::TextureHandle t = dev->createHandleForNativeTexture(nvrhi::ObjectTypes::VK_Image, nvrhi::Object(VkImage(img)), d);
        sw.images.push_back(t);
        sw.fbs.push_back(dev->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(t)));
        sw.presented.push_back(vdev.createSemaphore({}));
    }
    for (int i = 0; i < 2; ++i) sw.acquired.push_back(vdev.createSemaphore({}));
}

void draw_picture(nvrhi::IFramebuffer* fb, nvrhi::ITexture* src, float x, float y, float w, float h, uint32_t fw, uint32_t fh) {
    static std::unordered_map<nvrhi::ITexture*, nvrhi::BindingSetHandle> psets;
    if (psets.size() > 64) psets.clear();
    nvrhi::BindingSetHandle& set = psets[src];
    if (!set) {
        nvrhi::BindingSetDesc d;
        d.addItem(nvrhi::BindingSetItem::Texture_SRV(0, src)).addItem(nvrhi::BindingSetItem::Sampler(0, linear_sampler));
        set = dev->createBindingSet(d, present_layout);
    }
    last_draw_set = nullptr;
    cl->clearTextureFloat(fb->getDesc().colorAttachments[0].texture, nvrhi::AllSubresources, nvrhi::Color(0, 0, 0, 1));
    nvrhi::GraphicsState st;
    st.setPipeline(util_pipe(2, fb, 0)).setFramebuffer(fb).addBindingSet(set);
    st.viewport.addViewport(nvrhi::Viewport(x, x + w, y, y + h, 0, 1));
    st.viewport.addScissorRect(nvrhi::Rect(0, (int)fw, 0, (int)fh));
    cl->setGraphicsState(st);
    cl->draw(nvrhi::DrawArguments().setVertexCount(3));
}

void present(uint32_t xfb, float rx, float ry, float rw, float rh, const char* png) {
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    if (ww <= 0 || wh <= 0) return;
    bool minimized = SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED;
    if (!minimized && (!sw.chain || (uint32_t)ww != sw.w || (uint32_t)wh != sw.h)) make_swapchain();
    auto it = xfbs.find(xfb);
    if (it == xfbs.end()) it = xfbs.find(last_xfb);
    nvrhi::ITexture* src = it != xfbs.end() ? it->second.t.Get() : dummy_tex.Get();

    if (png) {                                                   // the window, as shown, into a PNG
        static Tex shot;
        if (!shot.t || shot.w != ww || shot.h != wh) {
            nvrhi::TextureDesc d;
            d.setWidth(ww).setHeight(wh).setFormat(nvrhi::Format::RGBA8_UNORM).setIsRenderTarget(true).setDebugName("shot")
                .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource);
            shot = Tex{dev->createTexture(d), ww, wh, 1, nullptr};
        }
        draw_picture(fb_for(shot), src, rx, ry, rw, rh, ww, wh);
        std::vector<uint8_t> px = read_texture(shot.t, ww, wh, nvrhi::Format::RGBA8_UNORM, 4);
        write_png(png, ww, wh, px.data());
    }

    {
        static auto last = std::chrono::steady_clock::now(), since = last;
        static double longest = 0;
        auto now = std::chrono::steady_clock::now();
        longest = std::max(longest, std::chrono::duration<double, std::milli>(now - last).count());
        last = now;
        if (now - since > std::chrono::seconds(5)) {
            if (mk.progs || mk.pipes || longest > 100 || draws_skipped)
                rt_log("vulkan: last 5 s: %d programs made (%.0f ms), %d pipelines asked for (%.0f ms waited or made), %llu draws "
                       "skipped for them; slowest program %.0f ms; longest frame %.0f ms",
                       mk.progs, mk.prog_ms, mk.pipes, mk.pipe_ms, (unsigned long long)draws_skipped, mk.worst_ms, longest);
            draws_skipped = 0;
            pipe_cache_save(false);
            mk = MakeStats{};
            longest = 0;
            since = now;
        }
    }
    uint32_t f = sw.frame % 2;
    if (frame_done[f]) dev->waitEventQuery(frame_done[f]);     // at most two frames on the GPU
    uint32_t idx = 0;
    vk::Result r = vk::Result::eSuccess;
    // a present never waits long for an image (5 ms): a compositor or a GPU shared with other work that
    // holds them makes this frame drawn but not shown, rather than the game wait
    if (!minimized) r = vdev.acquireNextImageKHR(sw.chain, 5000000, sw.acquired[f], nullptr, &idx);
    if (r == vk::Result::eTimeout || r == vk::Result::eNotReady) {
        static uint64_t dropped = 0;
        if (++dropped % 100 == 1) rt_log("vulkan: no swapchain image within 5 ms: frame not shown (%llu so far)", (unsigned long long)dropped);
    }
    if (minimized || r == vk::Result::eTimeout || r == vk::Result::eNotReady) {   // drawn, not shown
        submit();
        if (!frame_done[f]) frame_done[f] = dev->createEventQuery();
        dev->resetEventQuery(frame_done[f]);
        dev->setEventQuery(frame_done[f], nvrhi::CommandQueue::Graphics);
        ++sw.frame;
        dev->runGarbageCollection();
        return;
    }
    if (r == vk::Result::eErrorOutOfDateKHR) { make_swapchain(); return; }
    draw_picture(sw.fbs[idx], src, rx, ry, rw, rh, sw.w, sw.h);
    cl->close();
    vk::MappedMemoryRange mr(ring_mem, 0, VK_WHOLE_SIZE);
    (void)vdev.flushMappedMemoryRanges(1, &mr);
    dev->queueWaitForSemaphore(nvrhi::CommandQueue::Graphics, sw.acquired[f], 0);
    dev->queueSignalSemaphore(nvrhi::CommandQueue::Graphics, sw.presented[idx], 0);
    dev->executeCommandList(cl);
    if (!frame_done[f]) frame_done[f] = dev->createEventQuery();
    dev->resetEventQuery(frame_done[f]);
    dev->setEventQuery(frame_done[f], nvrhi::CommandQueue::Graphics);
    vk::PresentInfoKHR pi;
    pi.setWaitSemaphores(sw.presented[idx]).setSwapchains(sw.chain).setImageIndices(idx);
    r = queue.presentKHR(&pi);
    if (r == vk::Result::eErrorOutOfDateKHR || r == vk::Result::eSuboptimalKHR) make_swapchain();
    ++sw.frame;
    dev->runGarbageCollection();
    cl->open();
}

// ---- set-up -------------------------------------------------------------------------------------
void create_device() {
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (!gipa) rt_die("vulkan: no Vulkan loader: %s", SDL_GetError());
    VULKAN_HPP_DEFAULT_DISPATCHER.init(gipa);
    uint32_t n = 0;
    const char* const* sdl_ext = SDL_Vulkan_GetInstanceExtensions(&n);
    std::vector<const char*> iext(sdl_ext, sdl_ext + n);
    vk::ApplicationInfo app("swbf3-recomp", 1, "wiikit", 1, VK_API_VERSION_1_3);
    instance = vk::createInstance(vk::InstanceCreateInfo({}, &app, {}, iext));
    VULKAN_HPP_DEFAULT_DISPATCHER.init(instance);
    VkSurfaceKHR s = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(win, instance, nullptr, &s)) rt_die("vulkan: SDL_Vulkan_CreateSurface: %s", SDL_GetError());
    surface = s;

    // a GPU with Vulkan 1.3, a graphics queue that presents, dual-source blending; discrete first
    int best = -1;
    for (vk::PhysicalDevice pd : instance.enumeratePhysicalDevices()) {
        auto props = pd.getProperties();
        if (props.apiVersion < VK_API_VERSION_1_3 || !pd.getFeatures().dualSrcBlend) continue;
        auto qs = pd.getQueueFamilyProperties();
        for (uint32_t i = 0; i < qs.size(); ++i) {
            if (!(qs[i].queueFlags & vk::QueueFlagBits::eGraphics) || !pd.getSurfaceSupportKHR(i, surface)) continue;
            int score = props.deviceType == vk::PhysicalDeviceType::eDiscreteGpu ? 2 : 1;
            if (score > best) { best = score; gpu = pd; qfam = i; }
            break;
        }
    }
    if (best < 0) rt_die("vulkan: no GPU with Vulkan 1.3, dual-source blending and a presenting queue");
    auto props = gpu.getProperties();
    rt_log("video: Vulkan, %s, API %u.%u.%u", props.deviceName.data(), VK_API_VERSION_MAJOR(props.apiVersion),
           VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion));

    float prio = 1.0f;
    vk::DeviceQueueCreateInfo qci({}, qfam, 1, &prio);
    vk::PhysicalDeviceFeatures f10;
    f10.setDualSrcBlend(true).setSamplerAnisotropy(gpu.getFeatures().samplerAnisotropy).setShaderClipDistance(true)
        .setLogicOp(has_logic_op = gpu.getFeatures().logicOp);
    // what the FSR DLL's shaders may use when the GPU has it (16-bit types, wave size control)
    auto have = gpu.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features, vk::PhysicalDeviceVulkan12Features,
                                 vk::PhysicalDeviceVulkan13Features>();
    const auto& h11 = have.get<vk::PhysicalDeviceVulkan11Features>();
    const auto& h12 = have.get<vk::PhysicalDeviceVulkan12Features>();
    const auto& h13 = have.get<vk::PhysicalDeviceVulkan13Features>();
    f10.setShaderInt16(have.get<vk::PhysicalDeviceFeatures2>().features.shaderInt16);
    vk::PhysicalDeviceVulkan11Features f11;
    f11.setStorageBuffer16BitAccess(h11.storageBuffer16BitAccess).setUniformAndStorageBuffer16BitAccess(h11.uniformAndStorageBuffer16BitAccess);
    vk::PhysicalDeviceVulkan12Features f12;
    f12.setTimelineSemaphore(true).setShaderFloat16(h12.shaderFloat16).setPNext(&f11);
    vk::PhysicalDeviceVulkan13Features f13;
    f13.setDynamicRendering(true).setSynchronization2(true).setSubgroupSizeControl(h13.subgroupSizeControl)
        .setComputeFullSubgroups(h13.computeFullSubgroups).setPNext(&f12);
    const char* dext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    vk::DeviceCreateInfo dci({}, qci, {}, dext, &f10, &f13);
    vdev = gpu.createDevice(dci);
    VULKAN_HPP_DEFAULT_DISPATCHER.init(vdev);
    queue = vdev.getQueue(qfam, 0);

    nvrhi::vulkan::DeviceDesc dd;
    dd.errorCB = &msg_cb;
    dd.instance = instance;
    dd.physicalDevice = gpu;
    dd.device = vdev;
    dd.graphicsQueue = queue;
    dd.graphicsQueueIndex = (int)qfam;
    dd.instanceExtensions = iext.data();
    dd.numInstanceExtensions = iext.size();
    dd.deviceExtensions = dext;
    dd.numDeviceExtensions = 1;
    pipe_cache_load();
    dd.pipelineCacheData = pipe_cache_initial.data();
    dd.pipelineCacheSize = pipe_cache_initial.size();
    dev = nvrhi::vulkan::createDevice(dd);
    pipe_workers_start();
    if (!dev) rt_die("vulkan: NVRHI device creation failed");
}

// an EFB target at scale s: colour (a storage image too when the upscaler writes it), depth, and
// with mv an RG16F motion-vector target
void make_target(Target& t, float s, bool uav, bool mv, const char* name) {
    t.s = s;
    t.w = (int)std::lround(EFB_W * s);
    t.h = (int)std::lround(EFB_H * s);
    nvrhi::TextureDesc cd;
    cd.setWidth(t.w).setHeight(t.h).setFormat(nvrhi::Format::RGBA8_UNORM).setIsRenderTarget(true).setIsUAV(uav).setDebugName(name)
        .setClearValue(nvrhi::Color(0, 0, 0, 1)).enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget);
    t.col = dev->createTexture(cd);
    t.draw = t.col;
    if (msaa > 1) {
        nvrhi::TextureDesc md = cd;
        md.setSampleCount(msaa).setDimension(nvrhi::TextureDimension::Texture2DMS).setIsUAV(false).setDebugName("efb msaa");
        t.draw = dev->createTexture(md);
    }
    nvrhi::TextureDesc dd = cd;
    dd.setFormat(nvrhi::Format::D32).setIsUAV(false).setDebugName("efb depth").setClearValue(nvrhi::Color(1.0f)).setSampleCount(msaa)
        .setDimension(msaa > 1 ? nvrhi::TextureDimension::Texture2DMS : nvrhi::TextureDimension::Texture2D)
        .enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite);
    t.dep = dev->createTexture(dd);
    nvrhi::FramebufferDesc fd;
    fd.addColorAttachment(t.draw).setDepthAttachment(t.dep);
    if (mv) {
        nvrhi::TextureDesc vd = cd;
        vd.setFormat(nvrhi::Format::RG16_FLOAT).setIsUAV(false).setDebugName("motion").setClearValue(nvrhi::Color(0));
        t.mv = dev->createTexture(vd);
        vd.setDebugName("draw motion").setClearValue(nvrhi::Color(MV_NONE));
        t.omv = dev->createTexture(vd);
        if (obj_mv) fd.addColorAttachment(t.omv);
        t.mv_fb = dev->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(t.mv).setDepthAttachment(t.dep));
    }
    t.fb = dev->createFramebuffer(fd);
    rt_log("video: %s target %d x %d (x%.3g)", name, t.w, t.h, s);
}

void setup() {
    glslang::InitializeProcess();
    msaa = std::clamp(opt.msaa, 1, 8);
    {
        auto lim = gpu.getProperties().limits;
        while (msaa > 1 && !(lim.framebufferColorSampleCounts & lim.framebufferDepthSampleCounts & vk::SampleCountFlags(static_cast<vk::SampleCountFlagBits>(msaa)))) msaa /= 2;
    }
    upscale_setup();                                  // may turn msaa off: temporal upscalers want aliased input
    if (msaa > 1) rt_log("video: %dx MSAA", msaa);
    obj_mv = upscaler == Up::fsr && msaa == 1 && !std::getenv("SWBF3_NO_DRAWMV");
    make_target(out_t, (float)S, upscaler != Up::off, false, "efb");
    if (upscaler != Up::off) make_target(scene_t, scene_scale, false, true, "scene");
    T = &out_t;
    SC = out_t.s;

    nvrhi::BufferDesc rb;
    rb.setByteSize(RING).setCanHaveRawViews(true).setIsVertexBuffer(true).setCpuAccess(nvrhi::CpuAccessMode::Write)
        .setDebugName("ring").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource | nvrhi::ResourceStates::VertexBuffer);
    ring = dev->createBuffer(rb);
    ring_ptr = static_cast<uint8_t*>(dev->mapBuffer(ring, nvrhi::CpuAccessMode::Write));   // kept mapped
    ring_mem = vk::DeviceMemory((VkDeviceMemory)ring->getNativeObject(nvrhi::ObjectTypes::VK_DeviceMemory).pointer);
    for (auto& f : ring_fence) f = dev->createEventQuery();

    std::vector<uint32_t> qi;
    for (uint32_t k = 0; k < 0x10000 / 4; ++k)
        for (uint32_t d : {0u, 1u, 2u, 0u, 2u, 3u}) qi.push_back(4 * k + d);
    nvrhi::BufferDesc ib;
    ib.setByteSize(qi.size() * 4).setIsIndexBuffer(true).setDebugName("quads").enableAutomaticStateTracking(nvrhi::ResourceStates::IndexBuffer);
    quad_ibo = dev->createBuffer(ib);

    using VA = nvrhi::VertexAttributeDesc;
    using F = nvrhi::Format;
    auto a = [](const char* n, F f, size_t off) { return VA().setName(n).setFormat(f).setOffset((uint32_t)off).setElementStride(sizeof(GVtx)); };
    VA attrs[] = {a("pos", F::RGB32_FLOAT, offsetof(GVtx, pos)), a("nrm", F::RGB32_FLOAT, offsetof(GVtx, nrm)),
                  a("bin", F::RGB32_FLOAT, offsetof(GVtx, bin)), a("tan", F::RGB32_FLOAT, offsetof(GVtx, tan)),
                  a("col0", F::RGBA8_UNORM, offsetof(GVtx, col)), a("col1", F::RGBA8_UNORM, offsetof(GVtx, col) + 4),
                  a("tc01", F::RGBA32_FLOAT, offsetof(GVtx, tc)), a("tc23", F::RGBA32_FLOAT, offsetof(GVtx, tc) + 16),
                  a("tc45", F::RGBA32_FLOAT, offsetof(GVtx, tc) + 32), a("tc67", F::RGBA32_FLOAT, offsetof(GVtx, tc) + 48),
                  a("mtx0", F::RGBA8_UINT, offsetof(GVtx, mtx)), a("mtx1", F::RGBA8_UINT, offsetof(GVtx, mtx) + 4),
                  a("mtx2", F::RGBA8_UINT, offsetof(GVtx, mtx) + 8)};
    input_layout = dev->createInputLayout(attrs, 13);

    // bindings: textures 0-7, samplers 16-23, the ring as XF (8) and fragment uniforms (9), push constants
    nvrhi::VulkanBindingOffsets offs;
    offs.setShaderResourceOffset(0).setSamplerOffset(16).setConstantBufferOffset(32).setUnorderedAccessViewOffset(48);
    nvrhi::BindingLayoutDesc dl;
    dl.setVisibility(nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel).setBindingOffsets(offs);
    for (uint32_t m = 0; m < 8; ++m) dl.addItem(nvrhi::BindingLayoutItem::Texture_SRV(m)).addItem(nvrhi::BindingLayoutItem::Sampler(m));
    dl.addItem(nvrhi::BindingLayoutItem::RawBuffer_SRV(8)).addItem(nvrhi::BindingLayoutItem::RawBuffer_SRV(9))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0, 8));
    draw_layout = dev->createBindingLayout(dl);
    nvrhi::BindingLayoutDesc cpl;
    cpl.setVisibility(nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel).setBindingOffsets(offs);
    cpl.addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)).addItem(nvrhi::BindingLayoutItem::PushConstants(0, 32));
    copy_layout = dev->createBindingLayout(cpl);
    nvrhi::BindingLayoutDesc prl;
    prl.setVisibility(nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel).setBindingOffsets(offs);
    prl.addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Sampler(0));
    present_layout = dev->createBindingLayout(prl);

    point_sampler = dev->createSampler(nvrhi::SamplerDesc().setAllFilters(false));
    linear_sampler = dev->createSampler(nvrhi::SamplerDesc().setAllFilters(true));
    nvrhi::TextureDesc td;
    td.setWidth(1).setHeight(1).setFormat(nvrhi::Format::RGBA8_UNORM).setDebugName("dummy")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource);
    dummy_tex = dev->createTexture(td);

    fs_vs = make_shader(nvrhi::ShaderType::Vertex, FS_VS);
    copy_fs = make_shader(nvrhi::ShaderType::Pixel, vk_copy_fs(msaa > 1));
    clear_fs = make_shader(nvrhi::ShaderType::Pixel, CLEAR_FS);
    present_vs = make_shader(nvrhi::ShaderType::Vertex, PRESENT_VS);
    present_fs = make_shader(nvrhi::ShaderType::Pixel, PRESENT_FS);
    if (!fs_vs || !copy_fs || !clear_fs || !present_vs || !present_fs) rt_die("vulkan: a built-in shader does not compile");

    cl = dev->createCommandList();
    cl->open();
    cl->writeBuffer(quad_ibo, qi.data(), qi.size() * 4);
    uint32_t white = 0xFFFFFFFFu;
    cl->writeTexture(dummy_tex, 0, 0, &white, 4);
    for (Target* t : {&out_t, &scene_t}) {
        if (!t->col) continue;
        cl->clearTextureFloat(t->draw, nvrhi::AllSubresources, nvrhi::Color(0, 0, 0, 1));
        if (msaa > 1) cl->clearTextureFloat(t->col, nvrhi::AllSubresources, nvrhi::Color(0, 0, 0, 1));
        cl->clearDepthStencilTexture(t->dep, nvrhi::AllSubresources, true, 1.0f, false, 0);
        if (t->mv) cl->clearTextureFloat(t->mv, nvrhi::AllSubresources, nvrhi::Color(0));
        if (t->omv) cl->clearTextureFloat(t->omv, nvrhi::AllSubresources, nvrhi::Color(MV_NONE));
    }
    upscale_shaders();
    make_swapchain();
}

struct VkBackend final : RenderBackend {
    SDL_WindowFlags window_flags() override {
        if (!SDL_Vulkan_LoadLibrary(nullptr)) rt_die("vulkan: SDL_Vulkan_LoadLibrary: %s", SDL_GetError());
        return SDL_WINDOW_VULKAN;
    }
    void init(SDL_Window* w, int scale) override {
        win = w;
        S = scale;
        create_device();
        setup();
        warm_start();
    }
    void poll() override { warm_poll(); }
    void exec(const std::vector<uint8_t>& r) override { ::exec(r); }
    void efb_read(std::vector<uint32_t>& argb, std::vector<uint32_t>& z) override { efb_readback(argb, z); }
    void copy_read(uint32_t addr, int w, int h, std::vector<uint8_t>& rgba) override { copy_readback(addr, w, h, rgba); }
    void present(uint32_t xfb, float x, float y, float w, float h, const char* png) override { ::present(xfb, x, y, w, h, png); }
    VideoStats stats() const override { return cnt; }
};

}  // namespace

RenderBackend* render_backend_vulkan(const VideoOptions& o) {
    opt = o;
    return new VkBackend;
}

// whether this machine has a GPU the Vulkan backend can use (Vulkan 1.3, dual-source blending): the
// default renderer when it has, GL when not. Presenting is not checked (no window yet).
bool vulkan_usable() {
    if (!SDL_Vulkan_LoadLibrary(nullptr)) return false;
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (!gipa) return false;
    bool ok = false;
    try {
        VULKAN_HPP_DEFAULT_DISPATCHER.init(gipa);
        vk::ApplicationInfo app("swbf3-recomp", 1, "wiikit", 1, VK_API_VERSION_1_3);
        vk::Instance inst = vk::createInstance(vk::InstanceCreateInfo({}, &app));
        VULKAN_HPP_DEFAULT_DISPATCHER.init(inst);
        for (vk::PhysicalDevice pd : inst.enumeratePhysicalDevices())
            ok = ok || (pd.getProperties().apiVersion >= VK_API_VERSION_1_3 && pd.getFeatures().dualSrcBlend);
        inst.destroy();
    } catch (const std::exception&) {
        ok = false;
    }
    return ok;
}
