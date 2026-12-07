// swbf3-recomp P5 (docs/p5_native.md): the game's draw-list display lists as meshes the renderer keeps.
// Included by wiikit's gx.cpp (patches/wiikit-local.patch) inside its namespace, after call_dl.
//
// The game's draw list (803E5E64) calls each item's display list through one function, 803E41DC
// (an inlined GXCallDisplayList). Its native override (src/p5_native.cpp) writes opcode 0x41 in
// place of 0x40, in the same place in the FIFO, so these calls stay in order with everything else
// the game writes (and behind a FIFO breakpoint like the rest). Here such a list is decoded once:
// its primitives into one triangle list over one vertex buffer the renderer keeps (VC_MESHUP), its
// other commands (XF loads of the skinning palette, BP writes) kept as ranges of the list that are
// parsed again at each call. A later call is checked against the bytes it was built from (the list
// and the array elements its indices reach) and plays: those ranges, and between them draws from
// the kept buffer (VC_MESH): no vertex decoding, no vertices in the record, one draw for each run
// of primitives. A list whose bytes keep changing (CPU-written arrays) is called as before.
//
// SWBF3_P5_VERIFY=1 decodes every hit again and compares (for tests); SWBF3_P5_TRUST=1 checks an
// entry once per frame instead of at each call; SWBF3_P5_ALT=N calls the lists as before in every
// other run of N frames (frame dumps of a paused scene then diff the two paths).

struct MeshOp { uint8_t draw, vflags; uint32_t a, b; };     // draw: first index, count; else: list offset, bytes
struct MeshEnt {
    uint32_t id = 0;                                          // the renderer's buffer; 0: none
    uint64_t hash = 0;
    std::vector<std::pair<uint32_t, uint32_t>> spans;         // physical address, bytes: what was decoded
    std::vector<MeshOp> ops;
    uint32_t verts = 0, idx = 0, prims = 0;
    bool never = false;                                       // tried: cannot be kept (a CP write, lines, ...)
    uint64_t used = 0, checked = UINT64_MAX;                  // frames
    int changes = 0;
    std::vector<GVtx> v_copy;                                 // SWBF3_P5_VERIFY only
    std::vector<uint32_t> i_copy;
};
// what a list's decoding depends on: its address and size, the vertex descriptor and formats, the
// matrix index defaults, and the base and stride of each array the descriptor indexes
constexpr int MESH_KEY = 2 + 4 + 24 + 24;
struct MeshKey {
    uint32_t r[MESH_KEY];
    bool operator==(const MeshKey& o) const { return std::memcmp(r, o.r, sizeof r) == 0; }
};
struct MeshKeyHash {
    size_t operator()(const MeshKey& k) const {
        uint64_t h = 0;
        for (uint32_t v : k.r) h = (h ^ v) * 0x9E3779B97F4A7C15ull, h ^= h >> 29;
        return (size_t)h;
    }
};
std::unordered_map<MeshKey, MeshEnt, MeshKeyHash> meshes;
uint32_t mesh_next_id = 1;
uint64_t mesh_bytes = 0, mesh_swept = 0;
const bool mesh_verify = std::getenv("SWBF3_P5_VERIFY") != nullptr;
const bool mesh_trust = std::getenv("SWBF3_P5_TRUST") != nullptr;
const uint64_t mesh_alt = std::getenv("SWBF3_P5_ALT") ? std::max(1, std::atoi(std::getenv("SWBF3_P5_ALT"))) : 0;

// indexed arrays (0 position, 1 normal, 2-3 colours, 4-11 texture coordinates) the descriptor uses
uint32_t mesh_arrays() {
    uint32_t lo = cp[0x50], hi = cp[0x60], used = 0;
    if ((lo >> 9 & 3) >= 2) used |= 1;
    if ((lo >> 11 & 3) >= 2) used |= 2;
    if ((lo >> 13 & 3) >= 2) used |= 4;
    if ((lo >> 15 & 3) >= 2) used |= 8;
    for (int t = 0; t < 8; ++t)
        if ((hi >> (2 * t) & 3) >= 2) used |= 16u << t;
    return used;
}

MeshKey mesh_key(uint32_t addr, uint32_t size) {
    MeshKey k{};
    uint32_t* r = k.r;
    *r++ = addr; *r++ = size;
    *r++ = cp[0x50]; *r++ = cp[0x60]; *r++ = cp[0x30]; *r++ = cp[0x40];
    for (int v = 0; v < 8; ++v) { *r++ = cp[0x70 + v]; *r++ = cp[0x80 + v]; *r++ = cp[0x90 + v]; }
    uint32_t used = mesh_arrays();
    for (int a = 0; a < 12; ++a) { *r++ = used >> a & 1 ? cp[0xA0 + a] : 0; *r++ = used >> a & 1 ? cp[0xB0 + a] : 0; }
    return k;
}

uint64_t mesh_hash(const MeshEnt& e) {
    uint64_t h = 0;
    for (auto [a, n] : e.spans) h = (h ^ hash_mem(host(virt(a)), n)) * 0x9E3779B97F4A7C15ull;
    return h;
}

// a command's length in a list, without running it; 0 if it ends the list early or cannot be kept
// (a CP write changes how the vertices after it decode: such a list is not kept)
size_t mesh_cmd_len(const uint8_t* p, size_t n) {
    switch (p[0]) {
    case 0x00: case 0x44: case 0x48: return 1;
    case 0x10: { if (n < 5) return 0; size_t len = 5 + 4 * ((be32(p + 1) >> 16 & 0xF) + 1); return len <= n ? len : 0; }
    case 0x20: case 0x28: case 0x30: case 0x38: case 0x61: return n >= 5 ? 5 : 0;
    }
    return 0;
}

struct MeshBuild { std::vector<GVtx> v; std::vector<uint32_t> idx; std::vector<MeshOp> ops; uint32_t lo[12], hi[12], vsz[12], prims = 0;
                   const char* why = ""; uint32_t why_op = 0; };

// decodes the list at p (the arrays as they are now); false if it cannot be kept
bool mesh_build(const uint8_t* p, uint32_t size, MeshBuild& b) {
    std::fill(b.lo, b.lo + 12, UINT32_MAX);
    std::fill(b.hi, b.hi + 12, 0u);
    std::fill(b.vsz, b.vsz + 12, 0u);
    size_t off = 0;
    while (off < size) {
        uint8_t op = p[off];
        size_t n = size - off;
        if (op >= 0x80 && op < 0xC0) {
            uint8_t prim = op & 0xF8;
            if (prim >= 0xA8) { b.why = "p5: a list called as before: lines or points, opcode"; b.why_op = op; return false; }
            if (n < 3) { b.why = "p5: a list called as before: a primitive past its end, opcode"; b.why_op = op; return false; }
            uint32_t count = (uint32_t)p[off + 1] << 8 | p[off + 2];
            const Plan& pl = get_plan(op & 7);
            size_t len = 3 + (size_t)count * pl.vsize;
            if (n < len) { b.why = "p5: a list called as before: a primitive past its end, opcode"; b.why_op = op; return false; }
            uint32_t base = (uint32_t)b.v.size();
            b.v.resize(base + count);
            uint8_t fl = decode_vertices(pl, p + off + 3, count, b.v.data() + base);
            ++b.prims;
            for (const DOp& o : pl.ops)
                if (o.mode >= 2) b.vsz[o.arr] = std::max<uint32_t>(b.vsz[o.arr], o.sub + o.dsize);
            const uint8_t* q = p + off + 3;                    // the indices each vertex reads
            for (uint32_t k = 0; k < count; ++k) {
                q += pl.mtx.size();
                for (const DOp& o : pl.ops) {
                    if (o.mode == 1) { q += o.dsize; continue; }
                    uint32_t i = o.mode == 2 ? *q++ : (q += 2, be16(q - 2));
                    b.lo[o.arr] = std::min(b.lo[o.arr], i);
                    b.hi[o.arr] = std::max(b.hi[o.arr], i);
                }
            }
            uint32_t first = (uint32_t)b.idx.size();
            auto tri = [&](uint32_t x, uint32_t y, uint32_t z) { b.idx.push_back(base + x); b.idx.push_back(base + y); b.idx.push_back(base + z); };
            switch (prim) {
            case 0x80: case 0x88: for (uint32_t k = 0; k + 3 < count; k += 4) { tri(k, k + 1, k + 2); tri(k, k + 2, k + 3); } break;
            case 0x90: for (uint32_t k = 0; k + 2 < count; k += 3) tri(k, k + 1, k + 2); break;
            case 0x98: for (uint32_t k = 0; k + 2 < count; ++k) if (k & 1) tri(k + 1, k, k + 2); else tri(k, k + 1, k + 2); break;
            case 0xA0: for (uint32_t k = 1; k + 1 < count; ++k) tri(0, k, k + 1); break;
            }
            uint32_t got = (uint32_t)b.idx.size() - first;
            if (got) {
                if (!b.ops.empty() && b.ops.back().draw && b.ops.back().vflags == fl) b.ops.back().b += got;
                else b.ops.push_back({1, fl, first, got});
            }
            off += len;
            continue;
        }
        size_t len = mesh_cmd_len(p + off, n);
        if (!len) { b.why = "p5: a list called as before: a command not kept (CP write, call), opcode"; b.why_op = op; return false; }
        if (op) {
            if (!b.ops.empty() && !b.ops.back().draw && b.ops.back().a + b.ops.back().b == off) b.ops.back().b += (uint32_t)len;
            else b.ops.push_back({0, 0, (uint32_t)off, (uint32_t)len});
        }
        off += len;
    }
    if (b.idx.empty()) b.why = "p5: a list called as before: no triangles (state only)";
    return !b.idx.empty();
}

// what the entry's vertices were read from: the list, and the span of each indexed array
void mesh_spans(MeshEnt& e, uint32_t addr, uint32_t size, const MeshBuild& b) {
    e.spans.assign(1, {addr & 0x1FFFFFFFu, size});
    for (int a = 0; a < 12; ++a) {
        if (b.lo[a] > b.hi[a]) continue;
        uint32_t base = (cp[0xA0 + a] & 0x1FFFFFFFu), stride = cp[0xB0 + a];
        uint32_t from = base + b.lo[a] * stride, to = base + b.hi[a] * stride + std::max(b.vsz[a], stride ? stride : 1u);
        if (mem_ok(from, to - from)) e.spans.push_back({from, to - from});
    }
}

struct MeshStats { uint64_t calls, hits, builds, fifo, changed, verts, prims, draws, mismatches; } mst;

void mesh_free(MeshEnt& e) {
    if (!e.id) return;
    put<uint8_t>(VC_MESHFREE);
    put<uint32_t>(e.id);
    mesh_bytes -= (uint64_t)e.verts * sizeof(GVtx) + (uint64_t)e.idx * 4;
    e.id = 0;
}

// once a frame: entries not drawn for 10 s (or 2 s while over 1 GiB) are let go
void mesh_sweep() {
    if (st.frames == mesh_swept) return;
    mesh_swept = st.frames;
    if (st.frames % 60) return;
    uint64_t age = mesh_bytes > (1ull << 30) ? 120 : 600;
    for (auto it = meshes.begin(); it != meshes.end();)
        if (it->second.used + age < st.frames) { mesh_free(it->second); it = meshes.erase(it); }
        else ++it;
}

void mesh_play(const uint8_t* p, const MeshEnt& e) {
    for (const MeshOp& o : e.ops) {
        if (!o.draw) {
            for (size_t off = o.a, end = (size_t)o.a + o.b; off < end;) {
                size_t k = parse(p + off, end - off, true);
                if (!k) break;
                off += k;
            }
            continue;
        }
        sync_textures();
        put<uint8_t>(VC_MESH);
        put<uint32_t>(e.id);
        put<uint8_t>(o.vflags);
        put<uint32_t>(o.a);
        put<uint32_t>(o.b);
        ++mst.draws;
    }
    mst.verts += e.verts;
    mst.prims += e.prims;
    flush(false);
}

void mesh_call_(uint32_t addr, uint32_t size);
// timed as the vertices are (WIIKIT_PERF's game-thread vertex ms), FIFO decoding inside included
void mesh_call(uint32_t addr, uint32_t size) {
    if (!g_vperf_on) { mesh_call_(addr, size); return; }
    auto t0 = std::chrono::steady_clock::now();
    uint64_t before = g_vperf.vtx.load(std::memory_order_relaxed);
    mesh_call_(addr, size);
    uint64_t ns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
    uint64_t inner = g_vperf.vtx.load(std::memory_order_relaxed) - before;   // call_dl's own, already counted
    g_vperf.vtx += ns > inner ? ns - inner : 0;
}

void mesh_call_(uint32_t addr, uint32_t size) {
    ++mst.calls;
    if (mesh_alt && (st.frames / mesh_alt & 1)) { ++mst.fifo; call_dl(addr, size); return; }
    if (!video || !mem_ok(addr & 0x1FFFFFFFu, size)) { call_dl(addr, size); return; }
    mesh_sweep();
    MeshEnt& e = meshes[mesh_key(addr, size)];
    const uint8_t* p = host(virt(addr));
    e.used = st.frames;
    if (e.changes > 2) { ++mst.fifo; call_dl(addr, size); return; }   // its bytes keep changing
    if (e.id) {
        if (mesh_trust && e.checked == st.frames) { ++mst.hits; mesh_play(p, e); return; }
        if (mesh_hash(e) == e.hash) {
            e.checked = st.frames;
            if (mesh_verify) {
                MeshBuild b;
                if (!mesh_build(p, size, b) || b.v.size() != e.v_copy.size() || b.idx != e.i_copy ||
                    std::memcmp(b.v.data(), e.v_copy.data(), b.v.size() * sizeof(GVtx))) {
                    if (++mst.mismatches <= 20) rt_log("p5: mesh %08X+%u decodes differently from its cached copy", addr, size);
                }
            }
            ++mst.hits;
            mesh_play(p, e);
            return;
        }
        ++e.changes;
        ++mst.changed;
        mesh_free(e);
        if (e.changes > 2) { ++mst.fifo; call_dl(addr, size); return; }
    } else if (e.never) {
        ++mst.fifo;
        call_dl(addr, size);
        return;
    }
    MeshBuild b;
    if (!mesh_build(p, size, b)) {
        warn_once(b.why, b.why_op);                         // once per reason: what is left on the FIFO path
        e.never = true;
        ++mst.fifo;
        call_dl(addr, size);
        return;
    }
    ++mst.builds;
    e.id = mesh_next_id++;
    e.ops = std::move(b.ops);
    e.verts = (uint32_t)b.v.size();
    e.idx = (uint32_t)b.idx.size();
    e.prims = b.prims;
    mesh_spans(e, addr, size, b);
    e.hash = mesh_hash(e);
    e.checked = st.frames;
    mesh_bytes += (uint64_t)e.verts * sizeof(GVtx) + (uint64_t)e.idx * 4;
    // VC_MESHUP: u32 id, u32 vertices, u32 indices, the vertices, the indices
    put<uint8_t>(VC_MESHUP);
    put<uint32_t>(e.id);
    put<uint32_t>(e.verts);
    put<uint32_t>(e.idx);
    std::memcpy(grow(b.v.size() * sizeof(GVtx)), b.v.data(), b.v.size() * sizeof(GVtx));
    std::memcpy(grow(b.idx.size() * 4), b.idx.data(), b.idx.size() * 4);
    if (mesh_verify) { e.v_copy = std::move(b.v); e.i_copy = std::move(b.idx); }
    mesh_play(p, e);
}
