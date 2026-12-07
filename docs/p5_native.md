# P5: the game's draw list on the backend without the GX vertex path

Date: 2026-12-07. Branch `p5-native`. Engine plan row P5 (`docs/engine_plan.md`).
Tags as in `gx_inventory.md`: **[V]** read in the generated code or measured, **[I]** inferred.

## 0. Result

* The game's draw list (803E5E64) calls every mesh through one function, 803E41DC. Its native
  override marks those calls in the FIFO. wiikit then keeps each mesh's vertices on the GPU,
  decoded once, as one triangle list, and draws it from there.
* Per frame, those meshes cost a hash of their source bytes, a replay of their few state commands,
  and one draw per run of primitives. They no longer cost a decode of every vertex into 132-byte
  `GVtx`, nor a copy of those vertices through the record and the vertex ring.
* Share in a Tatooine match (`p5:` lines, steady state): RESULT_SHARE
* Speed (scripted Tatooine match, 3 + 3 runs, interleaved, same build, `803E41DC=on/off`): RESULT_SPEED
* Correctness:
  * `SWBF3_P5_VERIFY=1` decodes every kept mesh again at each call and compares it byte for byte.
    It found 0 mismatches over two full matches: one on Vulkan, one on GL.
  * Visual diff of the two paths on a paused scene: RESULT_VISUAL
* Switch: `config/overrides.txt` `803E41DC=on` (default) or `--override 803E41DC=off` (the FIFO
  path as on master).

## 1. How the game's renderer produces GX work

Read from the generated code of r2.91120a (`build/recomp`, function by function). The symbol names
are the table's.

### 1.1 Frame and passes

* `hwSwapBuffers` / `hwPresentFrame` end a frame with `GXCopyDisp` (EFB to XFB, clear). Frame
  pacing uses a FIFO breakpoint and the draw-sync tokens 0xCDC1/0xCDC2/0xCDCC/0xCDCD.
  `hwWaitGpuPosition` (803F2110) waits until the GP has read everything written so far, with a
  0.5 s watchdog (`hwGpuHangCheck`, 803F1E6C). See render-thread below.
* A scene pass is one sorted draw list, flushed by `gx::calls_GXSetZScaleOffset_GXSetZMode_803E5E64`.
  It has four callers: the world, plus the talking head and weapon-info 3D views (`gx_inventory.md`
  8.7).
* Around the draw list, other renderers write GX directly (`gx_inventory.md` 3, 6):
  * terrain strips (`terrainHW`, 803F4A38-803F7FF8);
  * CPU-built particles, ribbons, glow and weather (803E775C, `glow::`, `weatherparticles::`);
  * immediate-mode UI and HUD (`gx::calls_GXBegin_803DAF10`, `nw4hbm`);
  * EFB copies for shadows (803DDED4), the 448x448 G8 bloom chain (803DEFD0), the screen buffers
    for specular and refraction (803E0A8C), distortion (803FEF14), blur (803FFE08, 803FA5DC) and the
    minimap rect (80404EB0).

### 1.2 The draw list flush, 803E5E64 [V]

```
803E2678                view for the pass (80941560 view, 809415E0 4x4, 809415A0 inverse)
80382508 == 0 ->        803E2784(ctx + 0x240): the skinning palette, 0x54-byte entries, double-buffered
803E49F0, 803E2B80,     lights, TEV swap table / konst defaults, misc GX defaults
803DC2FC, 803E5954, 803E41F4
for i in 0 .. ctx[+0x8F840]:
    item = 803E29F8(i)                  the sorted item
    if i == ctx[+0x8F844]:              z-special group: GXSetZScaleOffset, GXSetZMode(1, LEQUAL, 0),
                                        GXSetAlphaCompare(ALWAYS)
    if 803E323C(item):                  material: the shader3.txt variant's TEV/blend/Z state (raw FIFO stores)
        803E2FD0(item)                  vertex arrays: GXSetArray POS/NRM/NBT/CLR0/TEX0 from the mesh
                                        record; cloth items (item+0x14 & 8) point POS at the CPU cloth
                                        buffer (8040F590/8041011C); morph targets (mesh flag 0x10000)
                                        offset the arrays
        803E2D30(i)                     palette matrices into XF slots 0..9 (GXLoadPosMtxIndx/NrmMtxIndx3x3,
                                        FIFO 0x20/0x28 from the palette buffer), with an "already loaded" cache
        803E4388(item)                  GXLoadLightObjIndx
        803E598C(item)                  fog (range-adjusted, per camera near/far)
        803E5514(item)                  TEV colour S10 / konst colours
        __GXSetDirtyState
        803E3ED4(item, item+0xC)        texture/material state; may call display lists of state only
        803E3CA8(item)                  texture matrices
        803E5264(item)                  the mesh: 803E41DC(mesh[+0x10] + part[+8], mesh[+0x14])
803DC330, 803E2CFC(0), 803E5170         reset state; clear the list counters; 803E5D8C
```

`803E41DC` is the game's own inlined copy of `GXCallDisplayList`: `stb 0x40; stw addr; stw size`
to 0xCC008000. It has three call sites, all in this code: 803E5264, plus two in 803E3ED4 [V].
The mesh display lists are static model data. They hold `PNMTXIDX`-indexed primitives (strips of 4
to 10 vertices for skinned models) and, for skinned meshes, indexed XF loads of further palette
matrices between runs of primitives.

### 1.3 Where the game thread's render time goes

`docs/perf.md`, sampled in a match (game thread): `decode_vertices` 23.5 %, `bind_map` 22.7 %,
`parse` 14 % (+ `grow` 3.3 %, `gx_pipe_burst` 2.4 %). All guest code together is under 3 %.
The state the game writes per item costs little: a few dozen BP/XF words. The cost is per vertex:
* each vertex is decoded into a 132-byte `GVtx`;
* it is copied through the record (30 to 40 MB records in heavy frames);
* it is copied again into the backend's vertex ring.

The other cost is texture hashing (`bind_map`), dealt with in section 6.

## 2. What is intercepted, and why there

* Not the whole flush. Rewriting 803E5E64 natively means translating every material
  (`shader3.txt` variants, applied by 803E323C through raw FIFO stores) into backend pipelines by
  hand. wiikit's backends already do that from the BP/XF registers, and keep the programs and
  pipelines cached (`gx_shader_regs`, the shader list). Those registers are a few words per item,
  so the state path is not where the time goes.
* The narrowest high-volume layer is the mesh call: 803E41DC, below the flush, one function for
  every mesh in every pass. Override it, and every draw-list mesh is covered. Terrain, particles,
  UI and the EFB-copy passes stay on the FIFO path. They do not call it.

## 3. Design

### 3.1 In the FIFO, in order

* The override (`src/p5_native.cpp`) writes the same 9 bytes with opcode **0x41** in place of 0x40.
* The call reaches wiikit's parser in its FIFO position. It sits behind a breakpoint when the rest
  does, and is parsed in order with the state commands before and after it.
* No host side channel is needed. A flag set from the hook would be wrong as soon as bursts are held
  behind the game's frame breakpoint.

### 3.2 The mesh cache (`src/render/gx_mesh.inc`, included by wiikit's `gx.cpp`)

* **Key**:
  * the list's address and size;
  * the vertex descriptor (CP 0x50/0x60) and the 8 vertex formats;
  * the matrix index defaults (CP 0x30/0x40);
  * the base and stride of each array the descriptor indexes.
  Unused arrays are left out of the key, so the order items are drawn in does not split entries.
* **Build** (first call): a dry walk over the list.
  * Primitives (quads, triangles, strips, fans) are decoded with the same plan decoder as the FIFO
    path, into one vertex buffer, and turned into one triangle list. Strip winding alternates as
    the GPU's does.
  * Runs of state commands (indexed XF loads, XF and BP writes, NOPs) are kept as byte ranges of
    the list.
  * The walk also records the lowest and highest index used in each array.
  * A list with a CP write (which changes how later vertices decode), lines, points or unknown
    commands is not kept. It is called as before.
* **Check** (every call): a hash of what the decode read must match the hash taken at build time.
  That is the list's bytes, plus each indexed array's span from its lowest to its highest element.
  * A mismatch rebuilds the entry.
  * After 3 mismatches the entry is called as before for good. This covers CPU-written arrays, such
    as cloth.
  * `SWBF3_P5_TRUST=1` checks an entry once per frame instead of at every call.
* **Play**: the state ranges are parsed again at every call, in order: matrices and BP state stay
  live. Between them, `sync_textures()` runs and then one `VC_MESH` per run of primitives.
* **Lifetime**:
  * Entries not drawn for 600 frames are freed (`VC_MESHFREE`).
  * Above 1 GiB of kept vertices and indices, the limit is 120 frames.

### 3.3 Record and backends

* `video.h` adds three record commands:
  * `VC_MESHUP` (0x20): id, the vertices, the indices;
  * `VC_MESH` (0x21): id, vertex flags, first index, count;
  * `VC_MESHFREE` (0x22).
  The values start at 0x20 so they cannot collide with r3-fsr's `VC_XFPREV`.
* GL: a buffer pair per mesh. A mesh draw binds the pair to the VAO and calls
  `glDrawElementsBaseVertex`, then binds the ring and the quad index buffer back.
* Vulkan:
  * NVRHI buffers per mesh: vertex and index, uploaded with `writeBuffer`, then put back to
    VertexBuffer/IndexBuffer state at once. Later draws with an unchanged binding set skip barriers.
  * A mesh draw sets them as the draw's vertex and index buffers and calls `drawIndexed`.
  * Released buffers stay alive in NVRHI while an in-flight frame uses them.
* Both backends draw a mesh through their normal `draw()`. Viewport, scissor, Z, blend, cull,
  program and the XF/fragment uniforms come from the same register state. The only differences are
  the vertex source and the triangle-list topology.
* So whatever the backend derives from the registers per draw applies unchanged, including
  r3-fsr's per-object motion vectors from the previous XF matrices: the matrix loads still pass
  through the FIFO.

## 4. The GP handshake

* An intercepted call is the same 9-byte FIFO command it was. It adds no tokens and no
  draw-sync, and it does not move or wait on the breakpoint.
* `hwWaitGpuPosition`, the breakpoint and the draw-done interrupts behave exactly as before. The GP
  is still "always idle": what the game wrote has been parsed by the time it looks.
* What changes is how long that parse takes. For a kept mesh it is a hash plus a few XF loads,
  instead of decoding thousands of vertices.
* Why the GP thread on `render-thread` deadlocked:
  * `hwWaitGpuPosition` is not a breakpoint wait. It waits until the GP has read **everything
    written so far**, and gives up after 0.5 s ("GP is in unknown state", then cleared callbacks
    and a null write in `GXTokenInterruptHandler`).
  * The asynchronous parser fell behind on the heavy first frames of a match: 30 to 40 MB
    records, and the parse rate dropped from about 450k to 11k bursts/s. It could not drain within
    0.5 s.
  * The handshake itself was right. The parse was too slow to be asynchronous.
* This change removes most of that per-vertex parse work. A GP thread built on top of it would
  have far less to drain per frame, and that is the precondition `docs/perf.md` named.

## 5. Measurements

RESULT_TABLE

## 6. Limits and next steps

* Not covered: terrain, particles, glow, HUD and UI, and the EFB-copy passes. These are about
  RESULT_REST of the vertices.
  * Terrain is the largest of these. Its strips are rebuilt and written straight into the FIFO
    (`terrainHW`); keeping them needs a terrain-specific path.
* `bind_map` (texture hashing after every `GXInvalidateTexAll`, 22.7 % of the game thread in the
  old profile) is untouched. It is the next target for the game thread: hash a texture at most once
  per frame, or learn from `texHWCreate` which textures are immutable.
* Memory: vertices are kept as 132-byte `GVtx`, so a scene's meshes take tens to hundreds of
  MB of VRAM. A compact vertex format (s16 positions, packed normals) would need its own input
  layout and shaders.
* With meshes resident, the next steps are:
  * drawing items without the per-item state replay (a native material table);
  * a GP thread, since the parse is now small.

## Status 2026-12-07 (after merging master)

The merge with master (the Vulkan R3 renderer and the runtime guard) builds, and a
170 s smoke run (GL, P5 on, `SWBF3_STATS=1`) starts a match with no crash: 5,520 list
calls/s, 3,780 kept, 59% of vertices (2.26 M of 3.8 M) and 88.5% of primitives served
from 92 kept meshes (5 MB), 0 verify mismatches. FPS was not compared against master
(the smoke run is vsync-capped); the kept-vertex share is the mechanism's measure.
