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

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

std::string gx_shader_key(const uint32_t* bp, const uint32_t* xf, uint8_t vflags);
void gx_shader_gen(const uint32_t* bp, const uint32_t* xf, uint8_t vflags, std::string& vs, std::string& fs);

namespace {

VideoOptions opt;
constexpr int EFB_W = 640, EFB_H = 528;
int S = 1;
SDL_Window* win = nullptr;

uint32_t bp[0x100], xf[0x1058];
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
// efb_col is what copies read (the multisampled colour resolved into it when --msaa > 1); efb_draw
// and efb_dep are what draws go to
nvrhi::TextureHandle efb_col, efb_draw, efb_dep;
int msaa = 1;
bool efb_resolved = true;
nvrhi::FramebufferHandle efb_fb;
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

struct Prog { nvrhi::ShaderHandle vs, fs; uint32_t id; };
std::unordered_map<std::string, Prog*> programs, programs_by_source;
std::unordered_map<uint64_t, nvrhi::GraphicsPipelineHandle> pipelines;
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
constexpr const char* VK_REWRITE = "vk-rewrite-2";
const char* PC_BLOCK = "layout(push_constant) uniform PC { uint xf_base; uint ps_index; } pc;\n";

// gxshader.cpp's GLSL for GL to Vulkan GLSL
void vk_vs(std::string& s) {
    replace(s, "layout(std140, binding = 0) uniform XFMem { uvec4 xf4[0x416]; };\nuint XU(uint a) { return xf4[a >> 2][a & 3u]; }",
            std::string("layout(std430, set = 0, binding = 8) readonly buffer Ring { uvec4 ring[]; };\n") + PC_BLOCK +
                "uint XU(uint a) { return ring[pc.xf_base + (a >> 2)][a & 3u]; }");
    replace(s, "out vec4 v_col0;\nout vec4 v_col1;\nout vec3 v_tc[8];",
            "layout(location = 0) out vec4 v_col0;\nlayout(location = 1) out vec4 v_col1;\nlayout(location = 2) out vec3 v_tc[8];");
    replace(s, "    gl_Position = clip;", "    gl_Position = clip;\n    gl_PointSize = 1.0;");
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

Prog* program_for_key(uint8_t vflags) {
    std::string key = gx_shader_key(bp, xf, vflags);
    if (auto it = programs.find(key); it != programs.end()) return it->second;
    std::string vs, fs;
    gx_shader_gen(bp, xf, vflags, vs, fs);
    std::string source = vs + '\0' + fs;
    if (auto it = programs_by_source.find(source); it != programs_by_source.end()) {
        programs.emplace(std::move(key), it->second);
        return it->second;
    }
    uint64_t hash = source_hash(std::string(VK_REWRITE) + source);
    std::vector<uint32_t> vspv, fspv;
    bool cached = false;
    if (!opt.shader_cache.empty()) {
        if (FILE* f = std::fopen(cache_path(hash).c_str(), "rb")) {
            uint32_t n[2] = {};
            if (std::fread(n, 4, 2, f) == 2 && n[0] < (1u << 22) && n[1] < (1u << 22)) {
                vspv.resize(n[0]);
                fspv.resize(n[1]);
                cached = std::fread(vspv.data(), 4, n[0], f) == n[0] && std::fread(fspv.data(), 4, n[1], f) == n[1];
            }
            std::fclose(f);
        }
    }
    if (!cached) {
        vk_vs(vs);
        vk_fs(fs);
        if (const char* dir = std::getenv("WIIKIT_SHADERDUMP")) {           // debugging: the Vulkan sources
            std::string path = std::string(dir) + "/vkprog_" + std::to_string(cnt.programs) + ".glsl";
            if (FILE* f = std::fopen(path.c_str(), "w")) { std::fprintf(f, "%s\n// ---- fragment\n%s", vs.c_str(), fs.c_str()); std::fclose(f); }
        }
        if (!glsl_to_spirv(EShLangVertex, vs, vspv) || !glsl_to_spirv(EShLangFragment, fs, fspv)) {
            programs_by_source.emplace(source, nullptr);
            programs.emplace(std::move(key), nullptr);
            return nullptr;
        }
        if (!opt.shader_cache.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(opt.shader_cache, ec);
            if (FILE* f = std::fopen(cache_path(hash).c_str(), "wb")) {
                uint32_t n[2] = {(uint32_t)vspv.size(), (uint32_t)fspv.size()};
                std::fwrite(n, 4, 2, f);
                std::fwrite(vspv.data(), 4, vspv.size(), f);
                std::fwrite(fspv.data(), 4, fspv.size(), f);
                std::fclose(f);
            }
        }
        ++cnt.linked;
    } else {
        ++cnt.cached;
    }
    Prog* p = new Prog{dev->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex), vspv.data(), vspv.size() * 4),
                       dev->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel), fspv.data(), fspv.size() * 4),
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
    uint64_t k = (uint64_t)kind << 56 | (uint64_t)(uint32_t)fb->getFramebufferInfo().colorFormats[0] << 32 | extra;
    if (auto it = util_pipes.find(k); it != util_pipes.end()) return it->second;
    nvrhi::GraphicsPipelineDesc d;
    d.renderState.rasterState.setCullNone().setScissorEnable(true).setDepthClipEnable(true);
    d.renderState.depthStencilState.setDepthTestEnable(false).setDepthWriteEnable(false);
    if (kind == 0) {
        d.setVertexShader(fs_vs).setPixelShader(copy_fs).addBindingLayout(copy_layout);
    } else if (kind == 1) {
        d.setVertexShader(fs_vs).setPixelShader(clear_fs).addBindingLayout(copy_layout);
        d.renderState.blendState.targets[0].setColorWriteMask((nvrhi::ColorMask)(extra & 15));
        bool zw = extra >> 4 & 1;
        d.renderState.depthStencilState.setDepthTestEnable(zw).setDepthWriteEnable(zw).setDepthFunc(nvrhi::ComparisonFunc::Always);
    } else {
        d.setVertexShader(present_vs).setPixelShader(present_fs).addBindingLayout(present_layout);
    }
    nvrhi::GraphicsPipelineHandle p = dev->createGraphicsPipeline(d, fb);
    util_pipes.emplace(k, p);
    return p;
}

nvrhi::BindingSetHandle copy_set() {
    static nvrhi::BindingSetHandle s;
    if (!s) {
        nvrhi::BindingSetDesc d;
        d.addItem(nvrhi::BindingSetItem::Texture_SRV(0, efb_col)).addItem(nvrhi::BindingSetItem::Texture_SRV(1, efb_dep))
            .addItem(nvrhi::BindingSetItem::Sampler(0, point_sampler)).addItem(nvrhi::BindingSetItem::PushConstants(0, 32));
        s = dev->createBindingSet(d, copy_layout);
    }
    return s;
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
    st.setPipeline(util_pipe(1, efb_fb, mask)).setFramebuffer(efb_fb).addBindingSet(copy_set());
    st.viewport.addViewport(nvrhi::Viewport((float)(EFB_W * S), (float)(EFB_H * S)));
    st.viewport.addScissorRect(nvrhi::Rect(x * S, (x + w) * S, y * S, (y + h) * S));
    cl->setGraphicsState(st);
    float a = (bp[0x4F] >> 8 & 255) / 255.0f, r = (bp[0x4F] & 255) / 255.0f;
    float g = (bp[0x50] >> 8 & 255) / 255.0f, b = (bp[0x50] & 255) / 255.0f;
    float pc[8] = {r, g, b, has_alpha ? a : 1.0f, (float)((bp[0x51] & 0xFFFFFF) / 16777215.0), 0, 0, 0};
    cl->setPushConstants(pc, sizeof pc);
    cl->draw(nvrhi::DrawArguments().setVertexCount(3));
    efb_resolved = false;
}

// the multisampled EFB into efb_col, once per run of draws, before anything reads it
void efb_resolve() {
    if (msaa > 1 && !efb_resolved) {
        cl->resolveTexture(efb_col, nvrhi::AllSubresources, efb_draw, nvrhi::AllSubresources);
        last_draw_set = nullptr;
    }
    efb_resolved = true;
}

void efb_copy(uint32_t v) {
    efb_resolve();
    last_draw_set = nullptr;
    int x = (int)(bp[0x49] & 0x3FF), y = (int)(bp[0x49] >> 10 & 0x3FF);
    int w = (int)(bp[0x4A] & 0x3FF) + 1, h = (int)(bp[0x4A] >> 10 & 0x3FF) + 1;
    uint32_t dest = (bp[0x4B] & 0xFFFFFF) << 5;
    if (v >> 14 & 1) {                                            // to the XFB
        Tex& t = xfbs[dest];
        ensure_tex(t, w * S, h * S, 1, false, "xfb");
        int cw = std::min(w * S, EFB_W * S - x * S), ch = std::min(h * S, EFB_H * S - y * S);
        if (cw > 0 && ch > 0)
            cl->copyTexture(t.t, nvrhi::TextureSlice().setWidth(cw).setHeight(ch), efb_col,
                            nvrhi::TextureSlice().setOrigin(x * S, y * S).setWidth(cw).setHeight(ch));
        last_xfb = dest;
        ++cnt.frames;
    } else {                                                      // to a texture
        bool half = v >> 9 & 1;
        int tw = half ? (w + 1) / 2 : w, th = half ? (h + 1) / 2 : h;
        uint32_t tpf = v >> 3 & 15, fmt = tpf / 2 + (tpf & 1) * 8;
        Tex& t = efb_copies[dest];
        ensure_tex(t, tw * S, th * S, 1, true, "efb copy");
        copy_pass(fb_for(t), tw * S, th * S, x * S, y * S, half, (int)fmt, (bp[0x43] & 7) == 3, (int)(v >> 15 & 1),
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
nvrhi::GraphicsPipelineHandle draw_pipe(Prog* p, uint8_t prim, bool tri, uint32_t cull) {
    uint32_t zm = bp[0x40], cm = bp[0x41];
    bool has_alpha = (bp[0x43] & 7) == 1;
    uint32_t prim_class = prim == 0x80 || prim == 0x88 ? 0x90 : prim;
    // the pipeline's state, packed: what of zm, cm, alpha, cull and the primitive it depends on
    uint64_t k = (uint64_t)p->id << 32 | (uint64_t)(zm & 0x1F) << 24 | (uint64_t)(cm & 0xFFFB) << 8 |
                 (uint64_t)has_alpha << 7 | (uint64_t)(tri ? cull : 0) << 5 | (uint64_t)((prim_class - 0x90) >> 3) | (uint64_t)(prim == 0x80 || prim == 0x88) << 3;
    if (auto it = pipelines.find(k); it != pipelines.end()) return it->second;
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
    nvrhi::GraphicsPipelineHandle pp = dev->createGraphicsPipeline(d, efb_fb);
    pipelines.emplace(k, pp);
    return pp;
}

// Meshes the record keeps (VC_MESHUP, P5: gx_mesh.inc): their vertices and triangles, by id.
struct Mesh { nvrhi::BufferHandle vb, ib; };
std::unordered_map<uint32_t, Mesh> meshes;

// A VC_DRAW's pieces, or (pieces null) a kept mesh's triangles first..first + count
void draw(uint8_t prim, uint8_t vflags, const uint8_t* pieces, uint32_t npieces, const Mesh* mesh = nullptr,
          uint32_t first = 0, uint32_t count = 0) {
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
    float vx = (fx(0x101D) - wd - (float)offx) * (float)S, vy = (fx(0x101E) - ht - (float)offy) * (float)S;
    int sx0 = (int)(bp[0x20] >> 12 & 0x7FF) - offx, sy0 = (int)(bp[0x20] & 0x7FF) - offy;
    int sx1 = (int)(bp[0x21] >> 12 & 0x7FF) - offx + 1, sy1 = (int)(bp[0x21] & 0x7FF) - offy + 1;
    sx0 = std::max(sx0, 0); sy0 = std::max(sy0, 0); sx1 = std::min(sx1, EFB_W); sy1 = std::min(sy1, EFB_H);
    if (sx1 <= sx0 || sy1 <= sy0) return;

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
    fill_ps_uniforms(bp, xf, tev_reg, tev_konst, S, u);
    if (!ps_valid || std::memcmp(&u, &ps_last, sizeof u)) {
        size_t o = ring_alloc(sizeof u, sizeof u);
        std::memcpy(ring_ptr + o, &u, sizeof u);
        ps_index = (uint32_t)(o / sizeof u);
        ps_last = u;
        ps_valid = true;
    }
    size_t voff = mesh ? 0 : ring_alloc(bytes, sizeof(GVtx));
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
    st.setPipeline(draw_pipe(p, prim, tri, cull)).setFramebuffer(efb_fb).addBindingSet(set);
    st.viewport.addViewport(nvrhi::Viewport(vx, vx + 2 * wd * (float)S, vy + 2 * ht * (float)S, vy, 0.0f, 1.0f));
    st.viewport.addScissorRect(nvrhi::Rect(sx0 * S, sx1 * S, sy0 * S, sy1 * S));
    st.addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(mesh ? mesh->vb.Get() : ring.Get()).setSlot(0));
    bool quads = prim == 0x80 || prim == 0x88;
    if (quads) st.setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(quad_ibo).setFormat(nvrhi::Format::R32_UINT));
    if (mesh) st.setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(mesh->ib).setFormat(nvrhi::Format::R32_UINT));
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
    if (mesh) {
        cl->drawIndexed(nvrhi::DrawArguments().setVertexCount(count).setStartIndexLocation(first));
        return;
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
            if (a + n > 0x1000 && std::memcmp(&xf[a], p, 4u * n)) prog_dirty = true;
            std::memcpy(&xf[a], p, 4u * n);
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
        case VC_MESHUP: {
            uint32_t id = rd<uint32_t>(p), nv = rd<uint32_t>(p), ni = rd<uint32_t>(p);
            Mesh& m = meshes[id];
            nvrhi::BufferDesc d;
            d.setByteSize((uint64_t)nv * sizeof(GVtx)).setIsVertexBuffer(true).setDebugName("mesh")
                .setInitialState(nvrhi::ResourceStates::VertexBuffer).setKeepInitialState(true);
            m.vb = dev->createBuffer(d);
            cl->writeBuffer(m.vb, p, (size_t)nv * sizeof(GVtx));
            p += (size_t)nv * sizeof(GVtx);
            d.setByteSize((uint64_t)ni * 4).setIsVertexBuffer(false).setIsIndexBuffer(true)
                .setInitialState(nvrhi::ResourceStates::IndexBuffer);
            m.ib = dev->createBuffer(d);
            cl->writeBuffer(m.ib, p, (size_t)ni * 4);
            p += (size_t)ni * 4;
            // back to drawing now: a later draw with the same binding set sets no barriers
            cl->setBufferState(m.vb, nvrhi::ResourceStates::VertexBuffer);
            cl->setBufferState(m.ib, nvrhi::ResourceStates::IndexBuffer);
            cl->commitBarriers();
            break;
        }
        case VC_MESH: {
            uint32_t id = rd<uint32_t>(p);
            uint8_t fl = rd<uint8_t>(p);
            uint32_t first = rd<uint32_t>(p), count = rd<uint32_t>(p);
            auto it = meshes.find(id);
            if (it != meshes.end()) draw(0x90, fl, nullptr, 0, &it->second, first, count);
            break;
        }
        case VC_MESHFREE: meshes.erase(rd<uint32_t>(p)); break;   // NVRHI keeps it while a frame in flight uses it
        case VC_FRAME: break;
        case VC_DRAWDONE: gx_draw_done_reached(); break;
        default: rt_die("vulkan: bad record byte %02X", p[-1]);
        }
    }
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
    int W = EFB_W * S, H = EFB_H * S;
    efb_resolve();
    std::vector<uint8_t> px = read_texture(efb_col, W, H, nvrhi::Format::RGBA8_UNORM, 4);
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
            size_t s = (size_t)y * S * W + (size_t)x * S, d = (size_t)y * EFB_W + x;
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
    for (int y = 0; y < rb_h && y * S < t.h; ++y)
        for (int x = 0; x < rb_w && x * S < t.w; ++x)
            std::memcpy(&rgba[((size_t)y * rb_w + x) * 4], &px[((size_t)y * S * t.w + (size_t)x * S) * 4], 4);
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
    if (!sw.chain || (uint32_t)ww != sw.w || (uint32_t)wh != sw.h) make_swapchain();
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

    uint32_t f = sw.frame % 2;
    if (frame_done[f]) dev->waitEventQuery(frame_done[f]);     // at most two frames on the GPU
    uint32_t idx = 0;
    vk::Result r = vdev.acquireNextImageKHR(sw.chain, UINT64_MAX, sw.acquired[f], nullptr, &idx);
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
    vk::PhysicalDeviceVulkan12Features f12;
    f12.setTimelineSemaphore(true);
    vk::PhysicalDeviceVulkan13Features f13;
    f13.setDynamicRendering(true).setSynchronization2(true).setPNext(&f12);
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
    dev = nvrhi::vulkan::createDevice(dd);
    if (!dev) rt_die("vulkan: NVRHI device creation failed");
}

void setup() {
    glslang::InitializeProcess();
    nvrhi::TextureDesc cd;
    cd.setWidth(EFB_W * S).setHeight(EFB_H * S).setFormat(nvrhi::Format::RGBA8_UNORM).setIsRenderTarget(true).setDebugName("efb")
        .setClearValue(nvrhi::Color(0, 0, 0, 1)).enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget);
    efb_col = dev->createTexture(cd);
    msaa = std::clamp(opt.msaa, 1, 8);
    {
        auto lim = gpu.getProperties().limits;
        while (msaa > 1 && !(lim.framebufferColorSampleCounts & lim.framebufferDepthSampleCounts & vk::SampleCountFlags(static_cast<vk::SampleCountFlagBits>(msaa)))) msaa /= 2;
    }
    if (msaa > 1) rt_log("video: %dx MSAA", msaa);
    efb_draw = efb_col;
    if (msaa > 1) {
        nvrhi::TextureDesc md = cd;
        md.setSampleCount(msaa).setDimension(nvrhi::TextureDimension::Texture2DMS).setDebugName("efb msaa");
        efb_draw = dev->createTexture(md);
    }
    nvrhi::TextureDesc dd = cd;
    dd.setFormat(nvrhi::Format::D32).setDebugName("efb depth").setClearValue(nvrhi::Color(1.0f)).setSampleCount(msaa)
        .setDimension(msaa > 1 ? nvrhi::TextureDimension::Texture2DMS : nvrhi::TextureDimension::Texture2D)
        .enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite);
    efb_dep = dev->createTexture(dd);
    efb_fb = dev->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(efb_draw).setDepthAttachment(efb_dep));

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
    cl->clearTextureFloat(efb_draw, nvrhi::AllSubresources, nvrhi::Color(0, 0, 0, 1));
    if (msaa > 1) cl->clearTextureFloat(efb_col, nvrhi::AllSubresources, nvrhi::Color(0, 0, 0, 1));
    cl->clearDepthStencilTexture(efb_dep, nvrhi::AllSubresources, true, 1.0f, false, 0);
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
    }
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
