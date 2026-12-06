// swbf3-recomp renderer: the OpenGL 4.5 backend (backend.h). The GL half of
// wiikit's runtime/video.cpp (MIT, Copyright (c) 2026 Samuele Voltan), moved
// here unchanged except for the backend calls at the end.
//
// The EFB is a framebuffer of 640 x 528 (times the scale), stored top row
// first as on the console. EFB copies stay on the host GPU: to the XFB they
// become the frames VI shows, by address; to textures they are converted to
// what the target format would decode to, and the game's later binds of that
// address find them (gx.cpp).
#include "backend.h"
#include "video.h"
#include "gl.h"
#include "rt.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define WIIKIT_GL_DEFINE(T, n) T n = nullptr;
WIIKIT_GL_FUNCS(WIIKIT_GL_DEFINE)
#undef WIIKIT_GL_DEFINE

std::string gx_shader_key(const uint32_t* bp, const uint32_t* xf, uint8_t vflags);
void gx_shader_gen(const uint32_t* bp, const uint32_t* xf, uint8_t vflags, std::string& vs, std::string& fs);

namespace {

VideoOptions opt;
constexpr int EFB_W = 640, EFB_H = 528;
using Clock = std::chrono::steady_clock;

// ---- GX state, as the record left it --------------------------------------------------------
uint32_t bp[0x100], xf[0x1058];
uint32_t xf_lo = 0, xf_hi = 0x1058;                // XF words not yet uploaded
int32_t tev_reg[4][4], tev_konst[4][4];

struct PSUniforms {                                // gxshader.cpp's uniform block PS (std140)
    int32_t reg[4][4], konst[4][4], alpha[4];
    float texdim[8][4];
    int32_t indscale[4][4], indmtx[6][4];
    int32_t fogi[4];
    float fogf[4], fogk[3][4];
};

// ---- GL objects -------------------------------------------------------------------------------
SDL_Window* win = nullptr;
int S = 1;                                         // EFB scale
GLuint efb_fbo, efb_col, efb_dep, copy_fbo, vao, empty_vao, vbo, quad_ibo, xf_ubo, ps_ubo, samplers[8];
GLuint copy_prog;
GLint copy_rect_loc, copy_mode_loc;
constexpr size_t VBO_CAP = 64u << 20;
size_t vbo_off = 0;
// The vertex buffer is a ring mapped once, persistently: draws copy their
// vertices straight into it. glBufferSubData into a buffer the GPU is still
// reading makes the driver order a copy between draws, and at thousands of
// draws a frame the GPU spends its time waiting on those. The ring is fenced
// in quarters: a quarter is written again only when the GPU is done with it.
uint8_t* vbo_ptr = nullptr;
GLsync vbo_fence[4] = {};
constexpr size_t VBO_QUARTER = VBO_CAP / 4;
PSUniforms ps_last;
bool ps_valid = false;
uint32_t sampler_mode[8][2];
bool sampler_set[8];

struct Tex { GLuint name = 0; int w = 0, h = 0, levels = 0; };
std::unordered_map<uint32_t, Tex> texs;            // decoded textures, by id
std::unordered_map<uint32_t, Tex> efb_copies;      // EFB copies to texture, by address
std::unordered_map<uint32_t, Tex> xfbs;            // EFB copies to the XFB, by address
uint64_t map_src[8];                               // per map: texture id, or 1 << 32 | EFB copy address
uint32_t last_xfb = 0;
std::unordered_map<std::string, GLuint> programs;       // by the registers that shape the code (gx_shader_key)
// by the code itself: registers a game rewrites with bits the generator
// ignores give new keys for the same code, and a link costs milliseconds
// (Crystal Bearers: 1 160 keys for 396 programs in its title's first minute)
std::unordered_map<std::string, GLuint> programs_by_source;

struct Counters { uint64_t frames, draws, programs, linked, cached; } cnt;
bool dump_ps = false;                              // WIIKIT_SHADERDUMP: log the next uniforms

int32_t s11(uint32_t v) { return (int32_t)((v & 0x7FF) << 21) >> 21; }
int32_t s10(uint32_t v) { return (int32_t)((v & 0x3FF) << 22) >> 22; }
float fx(uint32_t a) { float f; std::memcpy(&f, &xf[a], 4); return f; }

// ---- GL helpers ---------------------------------------------------------------------------------
bool gl_load() {
    bool ok = true;
#define WIIKIT_GL_LOAD(T, n)                                                   \
    n = reinterpret_cast<T>(SDL_GL_GetProcAddress(#n));                        \
    if (!n) { rt_log("video: no %s", #n); ok = false; }
    WIIKIT_GL_FUNCS(WIIKIT_GL_LOAD)
#undef WIIKIT_GL_LOAD
    return ok;
}

// A link in two halves: started, the driver may compile on its own threads
// (GL_KHR_parallel_shader_compile) while the renderer goes on; finished, it
// waits for the driver if it has to.
struct Linking { GLuint p = 0, v = 0, f = 0; };

Linking link_start(const std::string& vs, const std::string& fs) {
    Linking l;
    auto shader = [](GLenum type, const std::string& src) {
        GLuint sh = glCreateShader(type);
        const char* c = src.c_str();
        glShaderSource(sh, 1, &c, nullptr);
        glCompileShader(sh);
        return sh;
    };
    l.v = shader(GL_VERTEX_SHADER, vs);
    l.f = shader(GL_FRAGMENT_SHADER, fs);
    l.p = glCreateProgram();
    glAttachShader(l.p, l.v);
    glAttachShader(l.p, l.f);
    glProgramParameteri(l.p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);   // for the shader cache
    glLinkProgram(l.p);
    return l;
}

GLuint link_finish(Linking& l, const std::string& vs, const std::string& fs) {
    GLint ok = 0;
    for (auto [sh, src] : {std::pair<GLuint, const std::string*>{l.v, &vs}, {l.f, &fs}}) {
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096];
            glGetShaderInfoLog(sh, sizeof log, nullptr, log);
            rt_log("video: shader does not compile:\n%s\n%s", log, src->c_str());
        }
    }
    glDeleteShader(l.v);
    glDeleteShader(l.f);
    glGetProgramiv(l.p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(l.p, sizeof log, nullptr, log);
        rt_log("video: program does not link: %s", log);
        glDeleteProgram(l.p);
        return 0;
    }
    return l.p;
}

GLuint link(const std::string& vs, const std::string& fs) {
    Linking l = link_start(vs, fs);
    return link_finish(l, vs, fs);
}

// The shader cache: each program linked is kept on disk as the driver's
// binary (VideoOptions::shader_cache, EXTRACT_DIR/../shadercache), named by
// a hash of its source and of the driver. The next time the game asks for
// it, it loads in microseconds where a link takes milliseconds: a scene seen
// once no longer stutters the first time it is drawn again. A driver that
// changed gives other names; one that refuses a binary gets the program
// linked anew.
uint64_t source_hash(const std::string& source) {
    static const std::string driver = std::string((const char*)glGetString(GL_RENDERER)) + '\0' +
                                      (const char*)glGetString(GL_VERSION) + '\0';
    uint64_t h = 0xCBF29CE484222325ull;                                  // FNV-1a
    for (const std::string* s : {&driver, &source})
        for (unsigned char ch : *s) h = (h ^ ch) * 0x100000001B3ull;
    return h;
}

std::string cache_path(uint64_t hash) {
    char name[32];
    std::snprintf(name, sizeof name, "/%016llx.bin", (unsigned long long)hash);
    return opt.shader_cache + name;
}

GLuint load_program(uint64_t hash) {
    if (opt.shader_cache.empty()) return 0;
    FILE* f = std::fopen(cache_path(hash).c_str(), "rb");
    if (!f) return 0;
    std::vector<uint8_t> data;
    uint8_t buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) data.insert(data.end(), buf, buf + n);
    std::fclose(f);
    if (data.size() <= 4) return 0;
    GLenum format;
    std::memcpy(&format, data.data(), 4);
    GLuint p = glCreateProgram();
    glProgramBinary(p, format, data.data() + 4, (GLsizei)(data.size() - 4));
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(p); return 0; }
    return p;
}

void save_program(GLuint p, uint64_t hash) {
    if (opt.shader_cache.empty()) return;
    static bool made = false;
    if (!made) { made = true; std::error_code ec; std::filesystem::create_directories(opt.shader_cache, ec); }
    GLint len = 0;
    glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &len);
    if (len <= 0) return;
    std::vector<uint8_t> data(4 + (size_t)len);
    GLenum format = 0;
    glGetProgramBinary(p, len, nullptr, &format, data.data() + 4);
    std::memcpy(data.data(), &format, 4);
    if (FILE* f = std::fopen(cache_path(hash).c_str(), "wb")) {
        std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
    }
}

void ensure_tex(Tex& t, int w, int h, int levels) {
    if (t.name && t.w == w && t.h == h && t.levels == levels) return;
    if (t.name) glDeleteTextures(1, &t.name);
    glCreateTextures(GL_TEXTURE_2D, 1, &t.name);
    glTextureStorage2D(t.name, levels, GL_RGBA8, w, h);
    t.w = w; t.h = h; t.levels = levels;
}

void APIENTRY gl_debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg, const void*) {
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) return;
    rt_log("gl: %s%s", type == GL_DEBUG_TYPE_ERROR ? "error: " : "", msg);
}

// ---- the EFB copy pass --------------------------------------------------------------------------
const char* FULLSCREEN_VS = R"(#version 450 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// what a copy to each texture copy format (Dolphin's EFBCopyFormat numbering)
// reads back as when the game samples it
const char* COPY_FS = R"(#version 450 core
layout(binding = 0) uniform sampler2D efb_color;
layout(binding = 1) uniform sampler2D efb_depth;
uniform ivec4 u_rect;   // source x, y (EFB pixels at scale), half size, -
uniform ivec4 u_mode;   // format, from depth, intensity, EFB has alpha
out vec4 o;
vec4 src(ivec2 p) {
    if (u_mode.y != 0) {
        uint z = uint(clamp(texelFetch(efb_depth, p, 0).r, 0.0, 1.0) * 16777215.0);
        return vec4(float(z >> 16), float((z >> 8) & 255u), float(z & 255u), 255.0) / 255.0;
    }
    vec4 c = texelFetch(efb_color, p, 0);
    if (u_mode.w == 0) c.a = 1.0;
    return c;
}
float q(float v, float n) { return floor(v * n + 0.5) / n; }
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 c;
    if (u_rect.z != 0) {
        ivec2 s = u_rect.xy + p * 2;
        c = (src(s) + src(s + ivec2(1, 0)) + src(s + ivec2(0, 1)) + src(s + ivec2(1, 1))) * 0.25;
    } else {
        c = src(u_rect.xy + p);
    }
    float i = (u_mode.z != 0 && u_mode.y == 0) ? clamp(0.257 * c.r + 0.504 * c.g + 0.098 * c.b + 16.0 / 255.0, 0.0, 1.0) : c.r;
    switch (u_mode.x) {
    case 0: o = vec4(q(i, 15.0)); break;                                  // R4 / Z4
    case 1: case 8: o = vec4(i); break;                                   // R8 / Z8
    case 2: o = vec4(vec3(q(i, 15.0)), q(c.a, 15.0)); break;              // RA4
    case 3: o = u_mode.y != 0 ? vec4(c.ggg, c.r) : vec4(vec3(i), c.a); break;   // RA8 / Z16
    case 4: o = vec4(q(c.r, 31.0), q(c.g, 63.0), q(c.b, 31.0), 1.0); break;
    case 5: o = c.a >= 0.875 ? vec4(q(c.r, 31.0), q(c.g, 31.0), q(c.b, 31.0), 1.0)
                             : vec4(q(c.r, 15.0), q(c.g, 15.0), q(c.b, 15.0), q(c.a, 7.0)); break;
    case 7: o = vec4(c.a); break;                                         // A8
    case 9: o = vec4(c.g); break;                                         // G8 / Z8M
    case 10: o = vec4(c.b); break;                                        // B8 / Z8L
    // RG8 and GB8 are two channels in an IA8-shaped texture: the second
    // channel first in memory, so it is the alpha (read as IA8: RG8 is
    // I = R, A = G; GB8 is I = G, A = B). A colour-grading pass reads G as
    // the intensity and B as the alpha of a GB8 copy, as Dolphin encodes it.
    case 11: o = vec4(c.rrr, c.g); break;                                 // RG8
    case 12: o = u_mode.y != 0 ? vec4(c.bbb, c.g) : vec4(c.ggg, c.b); break;   // Z16L / GB8
    default: o = c; break;                                                // RGBA8 / Z24X8
    }
}
)";

// ---- register side effects ----------------------------------------------------------------------
void efb_clear(int x, int y, int w, int h) {
    bool has_alpha = (bp[0x43] & 7) == 1;
    bool cu = bp[0x41] >> 3 & 1, au = bp[0x41] >> 4 & 1, zu = bp[0x40] >> 4 & 1;
    if (!cu && !au && !zu) return;
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x * S, y * S, w * S, h * S);
    glColorMask(cu, cu, cu, au || !has_alpha);
    glDepthMask(zu);
    float a = (bp[0x4F] >> 8 & 255) / 255.0f, r = (bp[0x4F] & 255) / 255.0f;
    float g = (bp[0x50] >> 8 & 255) / 255.0f, b = (bp[0x50] & 255) / 255.0f;
    glClearColor(r, g, b, has_alpha ? a : 1.0f);
    glClearDepth((bp[0x51] & 0xFFFFFF) / 16777215.0);
    glClear((cu || au ? GL_COLOR_BUFFER_BIT : 0) | (zu ? GL_DEPTH_BUFFER_BIT : 0));
}

// WIIKIT_EFBDUMP=N: the EFB as PNGs during frame N (counted in XFB copies):
// before each EFB copy, and every WIIKIT_EFBDUMP_EVERY draws (debugging)
long efb_dump_frame = std::getenv("WIIKIT_EFBDUMP") ? std::atol(std::getenv("WIIKIT_EFBDUMP")) : -1;
long efb_dump_every = std::getenv("WIIKIT_EFBDUMP_EVERY") ? std::atol(std::getenv("WIIKIT_EFBDUMP_EVERY")) : 0;
bool efb_dumping() { return (long)cnt.frames == efb_dump_frame; }
void efb_dump(const char* tag) {
    static int k = 0;
    std::vector<uint8_t> px((size_t)EFB_W * S * EFB_H * S * 4);   // top row first, as the EFB is kept
    glGetTextureImage(efb_col, 0, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)px.size(), px.data());
    char name[160];
    std::snprintf(name, sizeof name, "efb_%ld_%04d_%s.png", efb_dump_frame, k++, tag);
    write_png(name, EFB_W * S, EFB_H * S, px.data());
}

void efb_copy(uint32_t v) {
    int x = (int)(bp[0x49] & 0x3FF), y = (int)(bp[0x49] >> 10 & 0x3FF);
    int w = (int)(bp[0x4A] & 0x3FF) + 1, h = (int)(bp[0x4A] >> 10 & 0x3FF) + 1;
    uint32_t dest = (bp[0x4B] & 0xFFFFFF) << 5;
    glDisable(GL_SCISSOR_TEST);
    if (efb_dumping()) {
        char tag[64];
        std::snprintf(tag, sizeof tag, "copy_%06X_%d_%d_%dx%d", v, x, y, w, h);
        efb_dump(tag);
    }
    if (v >> 14 & 1) {                                           // to the XFB
        Tex& t = xfbs[dest];
        ensure_tex(t, w * S, h * S, 1);
        glNamedFramebufferTexture(copy_fbo, GL_COLOR_ATTACHMENT0, t.name, 0);
        glBlitNamedFramebuffer(efb_fbo, copy_fbo, x * S, y * S, (x + w) * S, (y + h) * S, 0, 0, w * S, h * S,
                               GL_COLOR_BUFFER_BIT, GL_NEAREST);
        last_xfb = dest;
        ++cnt.frames;
    } else {                                                     // to a texture
        bool half = v >> 9 & 1;
        int tw = half ? (w + 1) / 2 : w, th = half ? (h + 1) / 2 : h;
        uint32_t tpf = v >> 3 & 15, fmt = tpf / 2 + (tpf & 1) * 8;
        Tex& t = efb_copies[dest];
        ensure_tex(t, tw * S, th * S, 1);
        glNamedFramebufferTexture(copy_fbo, GL_COLOR_ATTACHMENT0, t.name, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, copy_fbo);
        glViewport(0, 0, tw * S, th * S);
        glDisable(GL_BLEND);
        glDisable(GL_COLOR_LOGIC_OP);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(1, 1, 1, 1);
        glUseProgram(copy_prog);
        glProgramUniform4i(copy_prog, copy_rect_loc, x * S, y * S, half, 0);
        glProgramUniform4i(copy_prog, copy_mode_loc, (int)fmt, (bp[0x43] & 7) == 3, (int)(v >> 15 & 1),
                           (bp[0x43] & 7) == 1);
        glBindTextureUnit(0, efb_col);
        glBindTextureUnit(1, efb_dep);
        glBindSampler(0, 0);
        glBindSampler(1, 0);
        glBindVertexArray(empty_vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(vao);
    }
    if (v >> 11 & 1) efb_clear(x, y, w, h);
}

void bp_set(uint32_t v) {
    uint32_t reg = v >> 24, val = v & 0xFFFFFF;
    bp[reg] = val;
    if (reg >= 0xE0 && reg < 0xE8) {                             // TEV colour and konst registers
        int32_t* r = (val >> 23 & 1) ? tev_konst[(reg - 0xE0) / 2] : tev_reg[(reg - 0xE0) / 2];
        if (!(reg & 1)) { r[0] = s11(val); r[3] = s11(val >> 12); }   // RA
        else { r[2] = s11(val); r[1] = s11(val >> 12); }              // BG
    }
    if (reg == 0x52) efb_copy(val);
}

// ---- the shader list ----------------------------------------------------------------------------
// A link costs 25-200 ms on a desktop driver (The Last Story: 183 in a
// quarter of an hour of play, each one a stall where something came into
// view). The cache keeps them for the next time, but only on that machine and
// that driver, and a change to the generator (fog) makes them new again. The
// list keeps what is the game's own: for each program, the registers that
// shape it (gx_shader_regs), one line of "b00=... x1009=... v=..." in hex.
// At the start, the list's programs that the cache lacks are generated again
// with today's generator and linked in the background, the driver compiling
// on its own threads (GL_KHR_parallel_shader_compile), a few at a time;
// a draw that needs one before it is ready waits only for what is left.
struct Warm { std::string vs, fs; uint64_t hash; Linking l; bool started = false; };
std::unordered_map<std::string, Warm> warming;     // by source: listed, not linked yet
std::deque<std::string> warm_order;                // sources to start, in the list's order
std::unordered_set<uint64_t> listed;               // sources (source_hash) already in a list
int warm_running = 0, warm_total = 0, warm_done = 0;
Clock::time_point warm_t0;

std::string list_line(const GxShaderReg* r, int n) {
    std::string line;
    char buf[24];
    for (int i = 0; i < n; ++i) {
        if (r[i].space == 'v') std::snprintf(buf, sizeof buf, "%sv=%X", i ? " " : "", r[i].value);
        else std::snprintf(buf, sizeof buf, "%s%c%02X=%X", i ? " " : "", r[i].space, r[i].addr, r[i].value);
        line += buf;
    }
    return line;
}

// the code a list line gives, on registers that are zero but for its own
bool list_source(const std::string& line, std::string& vs, std::string& fs) {
    static uint32_t lbp[0x100], lxf[0x1058];
    std::memset(lbp, 0, sizeof lbp);
    std::memset(lxf, 0, sizeof lxf);
    uint8_t vflags = 0;
    const char* p = line.c_str();
    int n = 0;
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        char space = *p++;
        unsigned addr = 0, value = 0;
        int used = 0;
        if (space == 'v' ? std::sscanf(p, "=%x%n", &value, &used) != 1
                         : std::sscanf(p, "%x=%x%n", &addr, &value, &used) != 2) return false;
        p += used;
        if (space == 'b' && addr < 0x100) lbp[addr] = value;
        else if (space == 'x' && addr >= 0x1000 && addr < 0x1058) lxf[addr] = value;
        else if (space == 'v') vflags = (uint8_t)value;
        else return false;
        ++n;
    }
    if (!n) return false;
    gx_shader_gen(lbp, lxf, vflags, vs, fs);
    return true;
}

// a program the game uses for the first time in this run, into the list
void list_add(uint8_t vflags, const std::string& source, uint64_t hash) {
    if (opt.shader_list.empty() || !listed.insert(hash).second) return;
    GxShaderReg r[GX_SHADER_REGS_MAX];
    std::string line = list_line(r, gx_shader_regs(bp, xf, vflags, r)), vs, fs;
    // the line must give this code back, or it is no use
    if (!list_source(line, vs, fs) || vs + '\0' + fs != source) {
        static bool told = false;
        if (!told) { told = true; rt_log("video: shader list: a program its registers do not give back (not listed)"); }
        return;
    }
    if (FILE* f = std::fopen(opt.shader_list.c_str(), "ab")) {
        std::fprintf(f, "%s\n", line.c_str());
        std::fclose(f);
    }
}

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
        Warm w;
        if (!list_source(line, w.vs, w.fs)) { ++bad; continue; }
        std::string source = w.vs + '\0' + w.fs;
        w.hash = source_hash(source);
        if (!listed.insert(w.hash).second) continue;              // in a list already
        if (std::filesystem::exists(cache_path(w.hash))) continue;  // the cache has it
        warm_order.push_back(source);
        warming.emplace(std::move(source), std::move(w));
        ++queued;
    }
    rt_log("video: shader list %s: %zu programs, %zu to link%s", path.c_str(), lines, queued,
           bad ? (", " + std::to_string(bad) + " lines not understood").c_str() : "");
}

void warm_start() {
    if (opt.shader_cache.empty()) return;
    for (const std::string& path : opt.shader_lists) warm_read(path);
    if (!opt.shader_list.empty()) warm_read(opt.shader_list);
    warm_total = (int)warming.size();
    if (!warm_total) return;
    bool parallel = SDL_GL_ExtensionSupported("GL_KHR_parallel_shader_compile") ||
                    SDL_GL_ExtensionSupported("GL_ARB_parallel_shader_compile");
    if (parallel) {
        using MaxThreads = void(APIENTRY*)(GLuint);
        auto max_threads = reinterpret_cast<MaxThreads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsKHR"));
        if (!max_threads) max_threads = reinterpret_cast<MaxThreads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsARB"));
        if (max_threads) max_threads(0xFFFFFFFF);            // as many as the driver likes
    } else {
        rt_log("video: shader list: the driver cannot link in the background; the programs link when first drawn");
        warming.clear();
        warm_order.clear();
        warm_total = 0;
        return;
    }
    warm_t0 = Clock::now();
}

// once per turn of the renderer's loop: start a few, finish the ready ones
void warm_poll() {
    if (!warm_total) return;
    constexpr int RUNNING = 16, STARTS = 4;
    for (int k = 0; k < STARTS && warm_running < RUNNING && !warm_order.empty();) {
        std::string source = std::move(warm_order.front());
        warm_order.pop_front();
        auto w = warming.find(source);
        if (w == warming.end()) continue;                       // a draw took it
        w->second.l = link_start(w->second.vs, w->second.fs);
        w->second.started = true;
        ++warm_running;
        ++k;
    }
    for (auto w = warming.begin(); w != warming.end();) {
        if (!w->second.started) { ++w; continue; }
        GLint done = 0;
        glGetProgramiv(w->second.l.p, GL_COMPLETION_STATUS_KHR, &done);
        if (!done) { ++w; continue; }
        GLuint p = link_finish(w->second.l, w->second.vs, w->second.fs);
        if (p) save_program(p, w->second.hash);
        programs_by_source.emplace(w->first, p);                // where the first draw with it looks
        --warm_running;
        ++warm_done;
        w = warming.erase(w);
    }
    if (warming.empty()) {
        rt_log("video: shader list: %d of %d programs linked in the background in %.1f s", warm_done, warm_total,
               std::chrono::duration<double>(Clock::now() - warm_t0).count());
        warm_total = 0;
    }
}

// ---- draws --------------------------------------------------------------------------------------
GLuint program_for(uint8_t vflags) {
    std::string key = gx_shader_key(bp, xf, vflags);
    auto it = programs.find(key);
    if (it != programs.end()) return it->second;
    std::string vs, fs;
    gx_shader_gen(bp, xf, vflags, vs, fs);
    std::string source = vs + '\0' + fs;
    if (auto same = programs_by_source.find(source); same != programs_by_source.end()) {
        programs.emplace(std::move(key), same->second);
        return same->second;
    }
    uint64_t hash = source_hash(source);
    // WIIKIT_PERF=1: links that hold up the frame (a scene's first sight)
    static const bool tell = std::getenv("WIIKIT_PERF") != nullptr;
    auto t0 = Clock::now();
    GLuint p = 0;
    const char* how = "linked";
    if (auto w = warming.find(source); w != warming.end()) {
        // in the shader list, not linked yet: the draw waits for the rest
        if (w->second.started) { p = link_finish(w->second.l, vs, fs); how = "waited for (listed)"; --warm_running; }
        else p = link(vs, fs);
        warming.erase(w);
        if (p) { ++cnt.linked; save_program(p, hash); }
    } else if ((p = load_program(hash))) {
        ++cnt.cached;
    } else if ((p = link(vs, fs))) {
        ++cnt.linked;
        save_program(p, hash);
    }
    double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (tell && ms >= 20) rt_log("video: program %llu %s in %.1f ms", (unsigned long long)cnt.programs, how, ms);
    list_add(vflags, source, hash);
    programs_by_source.emplace(std::move(source), p);
    if (const char* dir = std::getenv("WIIKIT_SHADERDUMP")) {           // debugging: the sources
        std::string path = std::string(dir) + "/prog_" + std::to_string(cnt.programs) + ".glsl";
        if (FILE* f = std::fopen(path.c_str(), "w")) {
            std::fprintf(f, "%s\n// ---- fragment\n%s", vs.c_str(), fs.c_str());
            std::fclose(f);
        }
        dump_ps = true;
    }
    programs.emplace(std::move(key), p);
    ++cnt.programs;
    return p;
}

uint32_t used_maps() {
    uint32_t gen = bp[0x00], used = 0;
    int ntev = (int)(gen >> 10 & 15) + 1, nind = (int)(gen >> 16 & 7);
    for (int s = 0; s < ntev; ++s) {
        uint32_t t = bp[0x28 + s / 2] >> (12 * (s & 1));
        if (t & 0x40) used |= 1u << (t & 7);
    }
    for (int i = 0; i < nind && i < 4; ++i) used |= 1u << (bp[0x27] >> (6 * i) & 7);
    return used;
}

void set_ps_uniforms() {
    PSUniforms u{};
    std::memcpy(u.reg, tev_reg, sizeof u.reg);
    std::memcpy(u.konst, tev_konst, sizeof u.konst);
    u.alpha[0] = (int32_t)(bp[0xF3] & 255);
    u.alpha[1] = (int32_t)(bp[0xF3] >> 8 & 255);
    u.alpha[2] = (int32_t)(bp[0x42] & 255);
    for (int m = 0; m < 8; ++m) {
        uint32_t img0 = bp[0x88 + (m & 3) + (m >= 4 ? 0x20 : 0)];
        u.texdim[m][0] = 1.0f / (float)(((img0 & 0x3FF) + 1) * 128);
        u.texdim[m][1] = 1.0f / (float)(((img0 >> 10 & 0x3FF) + 1) * 128);
        u.texdim[m][2] = (float)(((bp[0x30 + 2 * m] & 0xFFFF) + 1) * 128);
        u.texdim[m][3] = (float)(((bp[0x31 + 2 * m] & 0xFFFF) + 1) * 128);
    }
    for (int i = 0; i < 4; ++i) {
        uint32_t r = bp[0x25 + i / 2] >> (8 * (i & 1));
        u.indscale[i][0] = (int32_t)(r & 15);
        u.indscale[i][1] = (int32_t)(r >> 4 & 15);
    }
    for (int m = 0; m < 3; ++m) {
        uint32_t c0 = bp[0x06 + 3 * m], c1 = bp[0x07 + 3 * m], c2 = bp[0x08 + 3 * m];
        int32_t scale = (int32_t)((c0 >> 22 & 3) | (c1 >> 22 & 3) << 2 | (c2 >> 22 & 3) << 4);
        int32_t r0[4] = {s11(c0), s11(c1), s11(c2), 17 - scale};
        int32_t r1[4] = {s11(c0 >> 11), s11(c1 >> 11), s11(c2 >> 11), 17 - scale};
        std::memcpy(u.indmtx[2 * m], r0, sizeof r0);
        std::memcpy(u.indmtx[2 * m + 1], r1, sizeof r1);
    }
    if (bp[0xF1] >> 21 & 7) {                                  // fog (gxshader.cpp)
        // A and C: a sign, an 8-bit exponent and an 11-bit mantissa, a float's
        // top 20 bits
        uint32_t a = (bp[0xEE] & 0xFFFFF) << 12, c = (bp[0xF1] & 0xFFFFF) << 12;
        std::memcpy(&u.fogf[0], &a, 4);
        std::memcpy(&u.fogf[1], &c, 4);
        // the range's centre is in the viewport's coordinates, the scissor offset in
        u.fogf[2] = (float)((int)(bp[0xE8] & 0x3FF) - s10(bp[0x59]) * 2);
        u.fogf[3] = std::fabs(fx(0x101A));
        u.fogi[0] = (int32_t)(bp[0xEF] & 0xFFFFFF);
        u.fogi[1] = (int32_t)(bp[0xF0] & 31);
        u.fogi[2] = (int32_t)(bp[0xF2] & 0xFFFFFF);
        u.fogi[3] = S;
        for (int i = 0; i < 12; ++i) {
            int j = i < 10 ? i : 9;
            u.fogk[i / 4][i % 4] = (float)(bp[0xE9 + j / 2] >> (12 * (j & 1)) & 0xFFF) / 256.0f;
        }
    }
    if (dump_ps) {
        dump_ps = false;
        std::string t = "video: program " + std::to_string(cnt.programs - 1) + " uniforms:";
        for (int i = 0; i < 4; ++i) t += " reg" + std::to_string(i) + "(" + std::to_string(u.reg[i][0]) + "," + std::to_string(u.reg[i][1]) + "," + std::to_string(u.reg[i][2]) + "," + std::to_string(u.reg[i][3]) + ")";
        for (int i = 0; i < 4; ++i) t += " k" + std::to_string(i) + "(" + std::to_string(u.konst[i][0]) + "," + std::to_string(u.konst[i][1]) + "," + std::to_string(u.konst[i][2]) + "," + std::to_string(u.konst[i][3]) + ")";
        for (int i = 0; i < 8; ++i) t += " td" + std::to_string(i) + "(" + std::to_string(1 / u.texdim[i][0] / 128) + "," + std::to_string(1 / u.texdim[i][1] / 128) + "," + std::to_string(u.texdim[i][2] / 128) + "," + std::to_string(u.texdim[i][3] / 128) + ")";
        for (int i = 0; i < 4; ++i) t += " is" + std::to_string(i) + "(" + std::to_string(u.indscale[i][0]) + "," + std::to_string(u.indscale[i][1]) + ")";
        for (int i = 0; i < 6; ++i) t += " im" + std::to_string(i) + "(" + std::to_string(u.indmtx[i][0]) + "," + std::to_string(u.indmtx[i][1]) + "," + std::to_string(u.indmtx[i][2]) + "," + std::to_string(u.indmtx[i][3]) + ")";
        rt_log("%s", t.c_str());
    }
    if (ps_valid && !std::memcmp(&u, &ps_last, sizeof u)) return;
    glNamedBufferSubData(ps_ubo, 0, sizeof u, &u);
    ps_last = u;
    ps_valid = true;
}

void bind_textures() {
    static const GLint wrap[4] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT, GL_REPEAT};
    static const GLint minf[8] = {GL_NEAREST, GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR, GL_NEAREST,
                                  GL_LINEAR, GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR};
    uint32_t used = used_maps();
    for (int m = 0; m < 8; ++m) {
        if (!(used >> m & 1)) continue;
        GLuint name = 0;
        if (map_src[m] >> 32) {
            auto it = efb_copies.find((uint32_t)map_src[m]);
            if (it != efb_copies.end()) name = it->second.name;
        } else {
            auto it = texs.find((uint32_t)map_src[m]);
            if (it != texs.end()) name = it->second.name;
        }
        glBindTextureUnit(m, name);
        int off = (m & 3) + (m >= 4 ? 0x20 : 0);
        uint32_t m0 = bp[0x80 + off], m1 = bp[0x84 + off];
        if (!sampler_set[m] || sampler_mode[m][0] != m0 || sampler_mode[m][1] != m1) {
            GLuint s = samplers[m];
            glSamplerParameteri(s, GL_TEXTURE_WRAP_S, wrap[m0 & 3]);
            glSamplerParameteri(s, GL_TEXTURE_WRAP_T, wrap[m0 >> 2 & 3]);
            glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, (m0 >> 4 & 1) ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, minf[m0 >> 5 & 7]);
            glSamplerParameterf(s, GL_TEXTURE_LOD_BIAS, (float)(int8_t)(m0 >> 9 & 0xFF) / 32.0f);
            glSamplerParameterf(s, GL_TEXTURE_MIN_LOD, (float)(m1 & 0xFF) / 16.0f);
            glSamplerParameterf(s, GL_TEXTURE_MAX_LOD, (float)(m1 >> 8 & 0xFF) / 16.0f);
            sampler_mode[m][0] = m0;
            sampler_mode[m][1] = m1;
            sampler_set[m] = true;
        }
        glBindSampler(m, samplers[m]);
    }
}

// A VC_DRAW's pieces (each n, then n vertices), drawn with one call.
void draw(uint8_t prim, uint8_t vflags, const uint8_t* pieces, uint32_t npieces) {
    uint32_t n = 0;
    const uint8_t* vtx = pieces + 4;                           // the first vertex
    for (uint32_t i = 0, k; i < npieces; ++i) {
        std::memcpy(&k, pieces + (size_t)n * sizeof(GVtx) + 4 * i, 4);
        n += k;
    }
    uint32_t cull = bp[0x00] >> 14 & 3;
    bool tri = prim < 0xA8;
    if (tri && cull == 3) return;
    GLuint prog = program_for(vflags);
    if (!prog) return;
    ++cnt.draws;
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glUseProgram(prog);

    int offx = s10(bp[0x59]) * 2, offy = s10(bp[0x59] >> 10) * 2;
    float wd = std::fabs(fx(0x101A)), ht = std::fabs(fx(0x101B));
    glViewportIndexedf(0, (fx(0x101D) - wd - (float)offx) * (float)S, (fx(0x101E) - ht - (float)offy) * (float)S,
                       2 * wd * (float)S, 2 * ht * (float)S);
    int sx0 = (int)(bp[0x20] >> 12 & 0x7FF) - offx, sy0 = (int)(bp[0x20] & 0x7FF) - offy;
    int sx1 = (int)(bp[0x21] >> 12 & 0x7FF) - offx + 1, sy1 = (int)(bp[0x21] & 0x7FF) - offy + 1;
    sx0 = std::max(sx0, 0); sy0 = std::max(sy0, 0); sx1 = std::min(sx1, EFB_W); sy1 = std::min(sy1, EFB_H);
    if (sx1 <= sx0 || sy1 <= sy0) return;
    glEnable(GL_SCISSOR_TEST);
    glScissor(sx0 * S, sy0 * S, (sx1 - sx0) * S, (sy1 - sy0) * S);

    static const GLenum zf[8] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    uint32_t zm = bp[0x40];
    if (zm & 1) { glEnable(GL_DEPTH_TEST); glDepthFunc(zf[zm >> 1 & 7]); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(zm >> 4 & 1);

    uint32_t cm = bp[0x41];
    bool has_alpha = (bp[0x43] & 7) == 1;
    glColorMask(cm >> 3 & 1, cm >> 3 & 1, cm >> 3 & 1, (cm >> 4 & 1) && has_alpha);
    if (cm & 1) {
        glDisable(GL_COLOR_LOGIC_OP);
        glEnable(GL_BLEND);
        if (cm >> 11 & 1) {                                      // subtract: dst - src
            glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
            glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE);
        } else {
            GLenum da = has_alpha ? GL_DST_ALPHA : GL_ONE, ida = has_alpha ? GL_ONE_MINUS_DST_ALPHA : GL_ZERO;
            const GLenum src[8] = {GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
                                   GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, da, ida};
            const GLenum dst[8] = {GL_ZERO, GL_ONE, GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR,
                                   GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, da, ida};
            GLenum sf = src[cm >> 8 & 7], df = dst[cm >> 5 & 7];
            glBlendEquation(GL_FUNC_ADD);
            glBlendFuncSeparate(sf, df, sf, df);
        }
    } else if (cm >> 1 & 1) {
        static const GLenum lo[16] = {GL_CLEAR, GL_AND, GL_AND_REVERSE, GL_COPY, GL_AND_INVERTED, GL_NOOP,
                                      GL_XOR, GL_OR, GL_NOR, GL_EQUIV, GL_INVERT, GL_OR_REVERSE,
                                      GL_COPY_INVERTED, GL_OR_INVERTED, GL_NAND, GL_SET};
        glDisable(GL_BLEND);
        glEnable(GL_COLOR_LOGIC_OP);
        glLogicOp(lo[cm >> 12 & 15]);
    } else {
        glDisable(GL_BLEND);
        glDisable(GL_COLOR_LOGIC_OP);
    }
    // GX's front faces are clockwise on screen: counter-clockwise for GL,
    // whose y runs the other way over the same rows
    if (tri && cull) { glEnable(GL_CULL_FACE); glCullFace(cull == 1 ? GL_BACK : GL_FRONT); }
    else glDisable(GL_CULL_FACE);

    if (xf_lo < xf_hi) {
        glNamedBufferSubData(xf_ubo, xf_lo * 4, (xf_hi - xf_lo) * 4, &xf[xf_lo]);
        xf_lo = 0x1058;
        xf_hi = 0;
    }
    set_ps_uniforms();
    bind_textures();

    if (efb_dumping() && std::getenv("WIIKIT_DRAWLOG")) {         // debugging: where each draw lands
        static FILE* lf = std::fopen("drawlog.txt", "w");
        const GVtx& v0 = *reinterpret_cast<const GVtx*>(vtx);
        uint32_t pm = v0.mtx[0] * 4u;
        float pos[3];
        for (int r = 0; r < 3; ++r)
            pos[r] = fx(pm + r * 4) * v0.pos[0] + fx(pm + r * 4 + 1) * v0.pos[1] + fx(pm + r * 4 + 2) * v0.pos[2] + fx(pm + r * 4 + 3);
        float c[4];
        if (xf[0x1026] == 0) { c[0] = fx(0x1020) * pos[0] + fx(0x1021) * pos[2]; c[1] = fx(0x1022) * pos[1] + fx(0x1023) * pos[2];
                               c[2] = fx(0x1024) * pos[2] + fx(0x1025); c[3] = -pos[2]; }
        else { c[0] = fx(0x1020) * pos[0] + fx(0x1021); c[1] = fx(0x1022) * pos[1] + fx(0x1023);
               c[2] = fx(0x1024) * pos[2] + fx(0x1025); c[3] = 1; }
        std::fprintf(lf, "%ld prim %02X n %u zm %X cm %X pix %X at %X ztex %X fog %X | vp %g %g %g %g %g %g | proj%u %g %g %g %g %g %g | "
                     "mtx %u obj %g %g %g eye %g %g %g ndc %g %g w %g | tev %u chans %u\n",
                     (long)cnt.draws, prim, n, bp[0x40], bp[0x41], bp[0x43], bp[0xF3], bp[0xF4], bp[0xF1],
                     fx(0x101A), fx(0x101B), fx(0x101C), fx(0x101D), fx(0x101E), fx(0x101F),
                     xf[0x1026], fx(0x1020), fx(0x1021), fx(0x1022), fx(0x1023), fx(0x1024), fx(0x1025),
                     v0.mtx[0], v0.pos[0], v0.pos[1], v0.pos[2], pos[0], pos[1], pos[2], c[0] / c[3], c[1] / c[3], c[3],
                     (bp[0x00] >> 10 & 15) + 1, xf[0x1009] & 3);
    }
    size_t bytes = (size_t)n * sizeof(GVtx);
    // a draw never straddles two quarters; offsets stay whole vertices
    size_t q = vbo_off / VBO_QUARTER;
    if ((vbo_off + bytes - 1) / VBO_QUARTER != q) {          // on to the next quarter: fence this one
        vbo_fence[q] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        q = (q + 1) % 4;
        vbo_off = (q * VBO_QUARTER + sizeof(GVtx) - 1) / sizeof(GVtx) * sizeof(GVtx);
        if (vbo_fence[q]) {
            glClientWaitSync(vbo_fence[q], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
            glDeleteSync(vbo_fence[q]);
            vbo_fence[q] = nullptr;
        }
    }
    GLint base = (GLint)(vbo_off / sizeof(GVtx));
    static std::vector<GLint> firsts;
    static std::vector<GLsizei> counts;
    static std::vector<const void*> offsets;
    firsts.clear();
    counts.clear();
    for (uint32_t i = 0, at = 0, k; i < npieces; ++i) {       // the pieces' vertices, one after another
        std::memcpy(&k, pieces, 4);
        std::memcpy(vbo_ptr + vbo_off + (size_t)at * sizeof(GVtx), pieces + 4, (size_t)k * sizeof(GVtx));
        firsts.push_back(base + (GLint)at);
        counts.push_back((GLsizei)k);
        pieces += 4 + (size_t)k * sizeof(GVtx);
        at += k;
    }
    vbo_off += bytes;
    GLenum mode;
    switch (prim) {
    case 0x80: case 0x88:                                      // quads: a static index buffer of their triangles
        for (GLsizei& k : counts) k = k / 4 * 6;
        offsets.assign(npieces, nullptr);
        if (npieces == 1) glDrawElementsBaseVertex(GL_TRIANGLES, counts[0], GL_UNSIGNED_INT, nullptr, base);
        else glMultiDrawElementsBaseVertex(GL_TRIANGLES, counts.data(), GL_UNSIGNED_INT, offsets.data(),
                                           (GLsizei)npieces, firsts.data());
        mode = 0;
        break;
    case 0x90: mode = GL_TRIANGLES; break;
    case 0x98: mode = GL_TRIANGLE_STRIP; break;
    case 0xA0: mode = GL_TRIANGLE_FAN; break;
    case 0xA8: mode = GL_LINES; break;
    case 0xB0: mode = GL_LINE_STRIP; break;
    default: mode = GL_POINTS; break;
    }
    if (mode && npieces == 1) glDrawArrays(mode, base, counts[0]);
    else if (mode) glMultiDrawArrays(mode, firsts.data(), counts.data(), (GLsizei)npieces);
    if (efb_dump_every && efb_dumping()) {
        static long k = 0;
        if (++k % efb_dump_every == 0) {
            char tag[32];
            std::snprintf(tag, sizeof tag, "draw%05ld", k);
            efb_dump(tag);
        }
    }
}

// ---- the record -----------------------------------------------------------------------------------
template <class T> T rd(const uint8_t*& p) { T v; std::memcpy(&v, p, sizeof v); p += sizeof v; return v; }

// The EFB at its native size: the pixel at each native position's top-left
// sample of the scaled EFB (rows from the top, as the EFB copies read it).
void efb_readback(std::vector<uint32_t>& argb, std::vector<uint32_t>& z) {
    int W = EFB_W * S, H = EFB_H * S;
    std::vector<uint8_t> px((size_t)W * H * 4);
    std::vector<float> dz((size_t)W * H);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, dz.data());
    argb.resize((size_t)EFB_W * EFB_H);
    z.resize((size_t)EFB_W * EFB_H);
    for (int y = 0; y < EFB_H; ++y)
        for (int x = 0; x < EFB_W; ++x) {
            size_t s = (size_t)y * S * W + (size_t)x * S, d = (size_t)y * EFB_W + x;
            const uint8_t* c = &px[s * 4];
            argb[d] = (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            z[d] = (uint32_t)(std::clamp(dz[s], 0.0f, 1.0f) * 16777215.0f);
        }
}

// An EFB copy to texture at its native size: the top-left sample of each
// native pixel of the scaled copy (rows from the top, as it was copied).
void copy_readback(uint32_t addr, int rb_w, int rb_h, std::vector<uint8_t>& rgba) {
    rgba.assign((size_t)rb_w * rb_h * 4, 0);
    auto it = efb_copies.find(addr);
    if (it != efb_copies.end() && it->second.name) {
        const Tex& t = it->second;
        std::vector<uint8_t> px((size_t)t.w * t.h * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glGetTextureImage(t.name, 0, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)px.size(), px.data());
        for (int y = 0; y < rb_h && y * S < t.h; ++y)
            for (int x = 0; x < rb_w && x * S < t.w; ++x)
                std::memcpy(&rgba[((size_t)y * rb_w + x) * 4], &px[((size_t)y * S * t.w + (size_t)x * S) * 4], 4);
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
            std::memcpy(&xf[a], p, 4u * n);
            p += 4u * n;
            xf_lo = std::min<uint32_t>(xf_lo, a);
            xf_hi = std::max<uint32_t>(xf_hi, a + n);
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
            ensure_tex(t, w, h, levels);
            for (int l = 0; l < levels; ++l) {
                int lw = std::max(1, w >> l), lh = std::max(1, h >> l);
                glTextureSubImage2D(t.name, l, 0, 0, lw, lh, GL_RGBA, GL_UNSIGNED_BYTE, p);
                p += (size_t)lw * lh * 4;
            }
            map_src[m] = id;
            break;
        }
        case VC_TEXBIND: { uint8_t m = rd<uint8_t>(p); map_src[m] = rd<uint32_t>(p); break; }
        case VC_TEXEFB: { uint8_t m = rd<uint8_t>(p); map_src[m] = 1ull << 32 | rd<uint32_t>(p); break; }
        case VC_FRAME: break;
        case VC_DRAWDONE: gx_draw_done_reached(); break;
        default: rt_die("video: bad record byte %02X", p[-1]);
        }
    }
}

// ---- presenting -----------------------------------------------------------------------------------
void present(uint32_t xfb, float rx, float ry, float rw, float rh, const char* png) {
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    auto it = xfbs.find(xfb);
    if (it == xfbs.end()) it = xfbs.find(last_xfb);
    if (it != xfbs.end() && ww > 0 && wh > 0) {
        const Tex& t = it->second;
        int dx = (int)std::lround(rx), dw = (int)std::lround(rw), dh = (int)std::lround(rh);
        int dy = wh - (int)std::lround(ry) - dh;                                       // GL's origin is bottom-left
        glNamedFramebufferTexture(copy_fbo, GL_COLOR_ATTACHMENT0, t.name, 0);
        glBlitNamedFramebuffer(copy_fbo, 0, 0, 0, t.w, t.h, dx, dy + dh, dx + dw, dy,   // top row first
                               GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    if (png && ww > 0 && wh > 0) {
        std::vector<uint8_t> px((size_t)ww * wh * 4), flip(px.size());   // the window, as shown
        glReadPixels(0, 0, ww, wh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        for (int y = 0; y < wh; ++y)
            std::memcpy(&flip[(size_t)y * ww * 4], &px[(size_t)(wh - 1 - y) * ww * 4], (size_t)ww * 4);
        write_png(png, ww, wh, flip.data());
    }
    SDL_GL_SwapWindow(win);
}

void setup() {
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glDisable(GL_DITHER);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);

    glCreateTextures(GL_TEXTURE_2D, 1, &efb_col);
    glTextureStorage2D(efb_col, 1, GL_RGBA8, EFB_W * S, EFB_H * S);
    glCreateTextures(GL_TEXTURE_2D, 1, &efb_dep);
    glTextureStorage2D(efb_dep, 1, GL_DEPTH_COMPONENT32F, EFB_W * S, EFB_H * S);
    for (GLuint t : {efb_col, efb_dep}) {
        glTextureParameteri(t, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTextureParameteri(t, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glCreateFramebuffers(1, &efb_fbo);
    glNamedFramebufferTexture(efb_fbo, GL_COLOR_ATTACHMENT0, efb_col, 0);
    glNamedFramebufferTexture(efb_fbo, GL_DEPTH_ATTACHMENT, efb_dep, 0);
    if (glCheckNamedFramebufferStatus(efb_fbo, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        rt_die("video: the EFB framebuffer is incomplete");
    glCreateFramebuffers(1, &copy_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glClearColor(0, 0, 0, 1);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glCreateBuffers(1, &vbo);
    const GLbitfield map = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glNamedBufferStorage(vbo, VBO_CAP, nullptr, map);
    vbo_ptr = static_cast<uint8_t*>(glMapNamedBufferRange(vbo, 0, VBO_CAP, map));
    if (!vbo_ptr) rt_die("video: the vertex buffer cannot be mapped");
    std::vector<uint32_t> qi;
    for (uint32_t k = 0; k < 0x10000 / 4; ++k)
        for (uint32_t d : {0u, 1u, 2u, 0u, 2u, 3u}) qi.push_back(4 * k + d);
    glCreateBuffers(1, &quad_ibo);
    glNamedBufferStorage(quad_ibo, qi.size() * 4, qi.data(), 0);
    glCreateVertexArrays(1, &vao);
    glCreateVertexArrays(1, &empty_vao);
    glVertexArrayVertexBuffer(vao, 0, vbo, 0, sizeof(GVtx));
    glVertexArrayElementBuffer(vao, quad_ibo);
    struct A { GLuint loc; int n; GLenum type; bool norm, integer; size_t off; };
    const A attrs[] = {{0, 3, GL_FLOAT, false, false, offsetof(GVtx, pos)},
                       {1, 3, GL_FLOAT, false, false, offsetof(GVtx, nrm)},
                       {2, 3, GL_FLOAT, false, false, offsetof(GVtx, bin)},
                       {3, 3, GL_FLOAT, false, false, offsetof(GVtx, tan)},
                       {4, 4, GL_UNSIGNED_BYTE, true, false, offsetof(GVtx, col)},
                       {5, 4, GL_UNSIGNED_BYTE, true, false, offsetof(GVtx, col) + 4},
                       {6, 4, GL_FLOAT, false, false, offsetof(GVtx, tc)},
                       {7, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 16},
                       {8, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 32},
                       {9, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 48},
                       {10, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx)},
                       {11, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx) + 4},
                       {12, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx) + 8}};
    for (const A& a : attrs) {
        glEnableVertexArrayAttrib(vao, a.loc);
        if (a.integer) glVertexArrayAttribIFormat(vao, a.loc, a.n, a.type, (GLuint)a.off);
        else glVertexArrayAttribFormat(vao, a.loc, a.n, a.type, a.norm, (GLuint)a.off);
        glVertexArrayAttribBinding(vao, a.loc, 0);
    }
    glBindVertexArray(vao);

    glCreateBuffers(1, &xf_ubo);
    glNamedBufferStorage(xf_ubo, sizeof xf, nullptr, GL_DYNAMIC_STORAGE_BIT);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, xf_ubo);
    glCreateBuffers(1, &ps_ubo);
    glNamedBufferStorage(ps_ubo, sizeof(PSUniforms), nullptr, GL_DYNAMIC_STORAGE_BIT);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, ps_ubo);
    glCreateSamplers(8, samplers);

    copy_prog = link(FULLSCREEN_VS, COPY_FS);
    if (!copy_prog) rt_die("video: the EFB copy program does not build");
    copy_rect_loc = glGetUniformLocation(copy_prog, "u_rect");
    copy_mode_loc = glGetUniformLocation(copy_prog, "u_mode");
}

}  // namespace

// ---- the backend ----------------------------------------------------------------------------------
namespace {

struct GlBackend final : RenderBackend {
    SDL_WindowFlags window_flags() override {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        if (std::getenv("WIIKIT_GLDEBUG")) SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
        return SDL_WINDOW_OPENGL;
    }
    void init(SDL_Window* w, int scale) override {
        win = w;
        S = scale;
        SDL_GLContext ctx = SDL_GL_CreateContext(win);
        if (!ctx) rt_die("video: no OpenGL 4.5 context: %s", SDL_GetError());
        SDL_GL_MakeCurrent(win, ctx);
        SDL_GL_SetSwapInterval(0);                   // VI paces the presents
        if (!gl_load()) rt_die("video: OpenGL functions missing");
        rt_log("video: %s, %s", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
        if (std::getenv("WIIKIT_GLDEBUG")) {
            glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
            glDebugMessageCallback(gl_debug, nullptr);
        }
        setup();
        warm_start();
    }
    void exec(const std::vector<uint8_t>& r) override { ::exec(r); }
    void efb_read(std::vector<uint32_t>& argb, std::vector<uint32_t>& z) override { efb_readback(argb, z); }
    void copy_read(uint32_t addr, int w, int h, std::vector<uint8_t>& rgba) override { copy_readback(addr, w, h, rgba); }
    void present(uint32_t xfb, float x, float y, float w, float h, const char* png) override { ::present(xfb, x, y, w, h, png); }
    void poll() override { warm_poll(); }
    VideoStats stats() const override { return {cnt.frames, cnt.draws, cnt.programs, cnt.linked, cnt.cached}; }
};

}  // namespace

RenderBackend* render_backend_gl(const VideoOptions& o) {
    opt = o;
    return new GlBackend;
}
