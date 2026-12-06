# SWBF3 (Wii r2.91120a): what the game asks of the GX GPU

Purpose: size the modern renderer (D3D12 or Vulkan) that must also emit depth, per-pixel motion vectors and camera jitter for FSR 2/3/4, DLSS and XeSS.
Method: static only. Inputs were the guest symbol table (29,630 rows; 169 are `GX*`/`__GX*`), the Ghidra decompile of main.dol (read for which GX calls and arguments the game's render code makes; nothing copied), `research/hd_ui.md`, `research/hd_textures.md`, the PC port's log tags (observations only), the shipped text asset `data/common/wii/shader3.txt` (the game's own TEV recipe file), the render-mode structs read straight from main.dol, and the wiikit source. The game was never run.
Tags: **[V]** read directly in the decompile, the DOL or a data file. **[I]** inferred from code shape, needs a runtime check. **[?]** not determined.
Addresses are guest addresses (r2.91120a). Function names are the symbol table's.

## 0. Findings that change the renderer design

1. **The game does not call the GX SDK for most of its state.** It carries its own `gx::` wrapper layer (about 803DAA68 to 803DC6C8, plus `texHW`, `terrainHW`, `obHW`, `gfx*`) that keeps shadow state and writes BP/XF/CP words straight to the write-gather pipe 0xCC008000. Many SDK entry points are thunks into raw pipe stores (for example 803DBE08 TevColorIn, 803DBF78 TevOrder, 803DC1C8 SetCopyFilter, 803DBCD8 LoadLightObjImm). Counting SDK calls therefore undercounts what the GPU is asked. **Consume the FIFO (BP/XF/CP registers), not SDK calls.** wiikit already works this way (section 9). [V]
2. **Skinning is on the GPU, with a CPU-built matrix palette.** Meshes carry per-vertex matrix indices; up to 10 matrices at a time are loaded into XF slots with `GXLoadPosMtxIndx`/`GXLoadNrmMtxIndx3x3` from a per-frame palette (function 803E2D30). The palette builder (803E2784) is CPU code that blends bones into 0x54-byte entries (3x4 position matrix plus 3x3 normal matrix) in a double-buffered per-frame buffer. [V for the load path, I for the blend]
3. **One central, sorted draw list is flushed per scene pass** (803E5E64): per draw item it sets vertex arrays, palette matrices, lights, fog, TEV constants and calls the mesh's display list. This is the single best hook point for per-draw previous-frame data. [V]
4. **Framebuffer is plain RGB8 + Z24, no MSAA, 640x480 (PAL 640x528).** All five render-mode structs in main.dol have `aa = 0`, so `GXSetPixelFmt(0,0)` (RGB8_Z24) is what runs; the `(2,0)` RGB565_Z16 branch in `hwInitGX` is dead for the shipped modes. [V]
5. **The world is lit by lights and TEV recipes from `shader3.txt`**: 8 base shaders and 7 modifiers, expanded into at most 256 compiled variants. Indirect textures are used only for specular on world (BG) shaders. Z-texture is used at exactly one site. [V]
6. **Post effects are EFB-copy chains**: shadow-map copies, a 448x448 single-channel (G8) glow/bloom chain that uses the copy filter as a blur, a screen-space indirect distortion pass, and a final XFB copy. [V for the structure, I for the purpose of each]

## 1. GX API usage

Counts are call sites in the decompile outside the SDK's own address range (0x8049A000 to 0x804A1C00). "Engine" is code below 0x80500000. "UI" is code at or above 0x80500000 (the `nw4hbm` layout library, HOME Button, and a few engine-side UI helpers). Only the top rows are listed; all 101 distinct GX functions that have at least one external call site are accounted for in the groups below. Total external call sites: 444 engine, 290 UI.

| Group | Function (engine sites / UI sites) | Notes |
|---|---|---|
| Blend | GXSetBlendMode (50 / 10) | 13 distinct argument sets; see section 4 |
| TEV swap | GXSetTevSwapMode (46 / 11), GXSetTevSwapModeTable (39 / 13) | heavy use of channel swizzles (alpha plane in R etc.) |
| TEV konst | GXSetTevKColorSel (32 / 3), GXSetTevKColor (29 / 4), GXSetTevKAlphaSel (2 / 3) | per-draw constants (shadow amount, spec scale) |
| TEV stage | SetTevOrder (1 / 17), SetTevColorIn/AlphaIn (0 / 11 each), SetTevColorOp/AlphaOp (1 / 5), SetTevOp (0 / 6), SetNumTevStages (2 / 11), SetTevColorS10 (6 / 3) | engine stages are written by the shader-script applier through raw pipe stores; the UI library uses the SDK calls |
| Indirect | GXSetTevDirect (10 / 9), GXSetIndTexOrder (7 / 1), GXSetIndTexMtx (5 / 1), GXSetNumIndStages (1 / 9), GXSetIndTexCoordScale (0 / 1) | engine sites mostly "turn it off" resets |
| Draw | GXBegin (22 / 5) | immediate-mode UI/particle/line/terrain-strip draws; meshes use display lists (section 3) |
| Vertex format | GXSetVtxDesc (0 / 25), GXSetVtxAttrFmt (1 / 25), GXClearVtxDesc (0 / 10), GXSetArray (2 / 0), GXInvalidateVtxCache (5 / 0) | engine sets the vertex layout through its own wrapper (803DB654 is a copy of GXSetVtxDesc that writes the game's shadow struct) |
| Lighting | GXInitLightPos (8), InitLightColor (9), InitLightAttn (3), InitLightAttnK (2), InitLightSpot (3), InitLightDir (2), LoadLightObjIndx (1), SetChanCtrl (1 / 19), SetChanMatColor (1 / 2), SetChanAmbColor (1 / 0), SetNumChans (1 / 10) | lights loaded by index into XF; engine channel setup is raw |
| Texgen | GXSetTexCoordGen2 (1 / 7), GXSetNumTexGens (1 / 10), GXLoadTexMtxImm (2 / 1) | |
| Texture objects | GXInitTexObj (0 / 1), GXLoadTexObj (1 / 2), GXInitTlutObj (3), GXLoadTlut (3 / 1), GXGetTexBufferSize (4), GXInvalidateTexAll (10) | engine texture objects are built inside `texHWCreate` (803EBE94) and `texHW::` helpers, which call GXInitTexObj/LOD with raw stores; UI side is `nw4hbm` |
| Matrices | GXLoadPosMtxImm (2 / 3), GXLoadPosMtxIndx (3), GXLoadNrmMtxIndx3x3 (3), GXLoadNrmMtxImm (1), GXSetCurrentMtx (1 / 2), GXSetProjection (3 / 0) | see sections 5 and 8 |
| Z / alpha / cull | GXSetZMode (8 / 1), GXSetZCompLoc (2), GXSetZScaleOffset (2), GXSetZTexture (2 / 6), GXSetAlphaCompare (3 / 3), GXSetCullMode (3 / 2), GXSetColorUpdate (2), GXSetAlphaUpdate (1 / 1) | |
| Fog | GXSetFog (8 / 6), GXInitFogAdjTable (2) | |
| Copies | GXCopyTex (6), GXCopyDisp (3), GXSetTexCopySrc/Dst (1 each, via 803DC1CC/803DC20C), GXSetCopyClear (1), GXSetDispCopySrc/Dst/YScale/Gamma, GXPixModeSync (13) | |
| Viewport / scissor | GXSetScissor (2), GXGetViewportv (1); `GXSetViewport`/`GXSetViewportJitter` are reached from 803EA158 | |
| Sync | GXSetDrawSync (6; tokens 0xCDC1, 0xCDC2, 0xCDCC, 0xCDCD), GXFlush (5), GXAbortFrame (2), GXGetFifoPtrs/GXGetGPFifo (4 each), break-point calls (3) | frame pacing and FIFO overflow handling in `hw::` |
| Misc | GXSetLineWidth (1 / 2), GXSetPointSize (1), GXSetGPMetric (1; arguments 0x23, 0x16), `occqueryHW` (803E7374, allocates a 0x800-byte table) | occlusion / metric use is small; purpose not confirmed [?] |

Not found anywhere in the decompile: `GXCallDisplayList` as a symbol (it is inlined; see section 3), `GXSetTevIndirect` outside the SDK, `GXInitTexObjCI`, `GXSetCopyClamp`, `GXSetFieldMask`.

Primitive types sent through GXBegin (counted from the call sites and the table at 806FCAF0, which maps the engine's index 0 to 8 to opcodes B8, A8, B0, 90, 98, A0, 80, A0): QUADS (0x80) at most direct sites, TRIANGLESTRIP (0x98) for terrain and particle ribbons, LINESTRIP (0xB0) once, LINES (0xA8) once, TRIANGLES via the dynamic wrapper. [V]

## 2. TEV, shaders and indirect textures

The game's materials are not hand-coded in C. A script parser (`shaderScript_*` at 804006BC to 8040111C; directives SHADER, MODIFY, AMBIENT, MATREG, CHANNEL, TEX/TEX2, COLORIN, ALPHAIN, COLOROP, ALPHAOP, ORDER, INDORD/IND, KCOLOR, KALPHA, SWAP, OPTION) reads `data/common/wii/shader3.txt` and expands base shaders crossed with modifier option sets. Limits seen in the parser: **at most 256 shader variants** ("Too many shaders" above 0x100), each variant record 0xADC bytes with room for **16 TEV stages, 4 indirect stages, 8 texcoord generators, 2 colour channels**. [V]

Contents of the shipped file (482 lines):

| Shader (base) | TEV stages | Indirect stages | Texgens | Konst colours | Colour channels | Modifiers it can combine with |
|---|---|---|---|---|---|---|
| BG_NO_SPEC_NO_SHADOW | 1 | 0 | 1 | 0 | 1 | incandescent, alpha+transparency, beam, LOD blend |
| BG_SPEC_NO_SHADOW | 4 | 1 | 1 (+screen, +reflect) | 1 | 1 | same set |
| BG_SPEC_1_SHADOW | 6 | 1 | 2 | 2 | 1 | same set |
| BG_SPEC_2_SHADOW | 7 | 1 | 3 | 3 | 1 | same set |
| OB_SPEC (objects) | 2 | 0 | 2 | 1 | 2 | alpha+transparency, beam, LOD blend, hologram, cloak, incandescent |
| OB_NO_SPEC | 1 | 0 | 1 | 0 | 2 | same set |
| SHADOW (blob/decal shadow) | 1 | 0 | 0 | 1 | 1 | none |
| DGEOM (detail geometry) | 1 | 0 | 1 | 0 | 2 | alpha |

| Modifier | Extra TEV stages | Notes |
|---|---|---|
| INCANDESCENT | 1 | emissive texture on its own texmap, animated texmtx |
| TRANSPARENCY | 1 | alpha from texture, swap table 0/2 |
| ALPHA | 1 | alpha from texture only |
| BEAM | 2 | two colour-channel set-ups |
| LOD_BLEND | 1 | |
| HOLOGRAM | 5 | two scan-line texgens driven by position (TG_POS) and `SCANLINEMTX0/1` |
| CLOAK | 1 | uses a colour-generated texcoord (TG_SRTG from COLOR0/COLOR1: the "rainbow" lookup) |

So: **typical world draw 1 to 7 stages, objects 1 to 3 with modifiers up to 8, hologram path about 6 to 8.** The hard maximum the engine allows is 16. Texture maps in use go up to TEXMAP7. Indirect texturing appears in the three world "SPEC" shaders only: one indirect stage, `GX_ITF_8` format, matrix 0, driven by a screen-space texcoord (`SCREENTEXMTX`) and a reflection-space texcoord (`REFLECTTEXMTX`) that sample a screen-sized EFB copy. [V]. Two projective shadow lookups (`SHADOWTEX1/2`, TEXMAP6/7) are blended with a konst "shadow amount". [V]

Other GX_TG sources used: TEX0 (UV), NRM (reflection, 3x4 matrix), POS (screen and scan-line), COLOR0/COLOR1 (SRTG). Animated texture matrices occupy PTTEXMTX10 to 13; `GX_TEXMTX7`/`8` are the reflection and screen matrices. [V]

Per-draw dynamic TEV state (the flush loop): konst colours (K colours via 803E5514), TEV colour registers S10 (6 engine sites), swap tables (45+ sites, the UI uses them for alpha-plane reads), fog (803E598C per item), lights (803E43F0/803E49F0 plus indexed light load). [V]

## 3. Geometry submission, display lists, skinning

| Path | Where | What it does |
|---|---|---|
| Mesh draw | flush 803E5E64, per-item setup 803E2FD0, call 803E5264 -> 803E41DC | sets vertex arrays with GXSetArray for POS (attr 9), NRM (10), NBT (0x19), COLOR0 (0xB), TEX0 (0xD); positions have 6-byte stride (3 x s16), normals 6 bytes, colour 3 bytes. The mesh is then drawn by a two-word FIFO write (display-list address and size) [I: GXCallDisplayList is inlined and not a symbol; the 0x40 opcode byte is lost in the decompile, the pointer/size pair is visible]. wiikit parses opcode 0x40 from RAM. |
| Morph | flag 0x10000 in the mesh record, 0x34-byte per-target records | per-frame vertex offset selects an array slice (position, normal, colour offsets by morph index) [I] |
| CPU-deformed (cloth) | item flag 8, `cloth::` (8040F620 to 80410130) | positions and normals come from a per-frame CPU buffer instead of the model's array [V] |
| Skinned | 803E2D30 | per item, up to 10 palette matrices loaded into XF slots 0..9 (3 rows each) with a small "already loaded" cache (table at 809417C0 keyed by palette index + 1). Normal matrices loaded alongside. Texmtx slots 0x1E+ get per-bone texture matrices when the item asks for them. [V] |
| Matrix palette | built by 803E2784 into the buffer at (DAT_80941320 + frame * 0x73800), 0x54 bytes per entry, hard caps at about 0x1600 entries per frame (checks at 0x153B and 0x1600) | CPU bone blending (up to 3 weights per vertex group, byte weights) [I] |
| Immediate / UI / particles | `gx::calls_GXBegin_803DAF10` (prim index, count, vertex-format index) and direct GXBegin | about 70 distinct callers, mostly HUD (CBFPlayerProp), menus, fonts, ropes, volume lines, glow, spawn map |
| Terrain | `terrainHW::` 803F4A38 to 803F7ff8, strips of 0x98 with vertex format 5 | continuous heightfield strips in the background renderer |

Particles: the large function 803E775C (6,412 bytes) builds billboard quads on the CPU (QUADS with 4 vertices per particle, count masked to 14 bits; a TRIANGLESTRIP variant for ribbons) using locked-cache scratch (`LCQueueWait`), so particles are camera-space CPU geometry, not instanced GPU points. The log tag `limits` says the PC port raises the effect cap from 150 to 1000. Weather (`weatherparticles::`), lightning (`lightning::`), glow flares (`glow::`, 803D0A2C to 803D1D34), hologram (`hologram::`) and volume lines (`volumeline::`) have their own CPU builders. [V names, I behaviour]

## 4. Fixed-function pipeline state

Z mode (GXSetZMode arguments seen): `(on, ALWAYS, write)` x3; `(on, LEQUAL, write from table)` with the compare function read from a table at 80702D88 (per-material); `(on, LEQUAL, no write)` for the post-opaque split; `(off, ALWAYS, off)`. [V]

Z scale/offset: the flush loop switches to a special mode at the draw index stored at `+0x8F844` of the frame buffer: `GXSetZScaleOffset`, then Z `(on, LEQUAL, no write)` and alpha compare ALWAYS. This is the "z-special" group (symbol `render_timeline_zspecial`): foreground or view-model geometry drawn with compressed depth. **Upscalers need these pixels' depth made consistent.** [V for the calls, I for what is drawn]

Z texture: `GXSetZTexture` with op ADD, format Z24X8 at one engine site (803C8B20, background renderer); the other seven sites are "disabled" resets, six of them in `nw4hbm` code. Depth is therefore modified per pixel in at least the BG pass. wiikit lists Z textures as not implemented. [V]

Alpha compare: ALWAYS/always (7,0,0,7,0) at five sites; the rest take a runtime function and reference (alpha test on foliage, decals, particles). [V]

Blend (GXSetBlendMode: type, src, dst, logic-op), counted over 60 sites:

| Arguments | Meaning | Sites |
|---|---|---|
| (1,4,5,COPY) | SRCALPHA / INVSRCALPHA, standard alpha | 10 |
| (1,0,3) | ZERO / INVSRCCLR, multiply-style | 4 |
| (1,4,1) | SRCALPHA / ONE, additive glow and particles | 4 |
| (1,0,5) | ZERO / INVSRCALPHA | 4 |
| (1,1,5) | ONE / INVSRCALPHA, premultiplied | 2 |
| (1,1,3) | ONE / INVSRCCLR | 2 |
| (1,6,7) | DSTALPHA / INVDSTALPHA | 2 |
| (0,1,1) | blend off | 2 |
| (3,0,0) | subtract | 2 |
| (2,0,0,op) | logic-op | 4 |

Cull: none, front and back all used (3, 1, 1 sites). Fog: types mapped through the table at 806FCEC0 to GX types 0 (none), 2 (perspective linear), 4 (exponential), 5 (exponential squared). The main scene sets fog per draw item from per-camera near/far (offsets +0x14C8/+0x14CC of the active camera record) and uses `GXInitFogAdjTable` (range adjust) with the screen width and the projection matrix, so fog is **range-based and projection-dependent**. [V] The PC port log shows map_fog and a hangar fog added on top; those are PC-side features.

Alpha test, blend and fog must be applied after any upscaling-input split: the colour the upscaler receives should be the final-lit pre-UI image (see section 8).

Pixel format: RGB8_Z24, no AA (section 0 item 4). `GXSetCopyFilter` vertical filter for the display copy: NTSC interlaced {8,8,10,12,10,8,8}, progressive {0,0,21,22,21,0,0} [V]. `GXSetDispCopyGamma(0)`; `GXSetCopyClear` used with a 24-bit clear colour (0xFFFFFF) at one site.

## 5. Projection and matrices

| Item | Address | Finding |
|---|---|---|
| Camera state | view matrix at 80942EB8, projection source at 80942EF8, dirty bits at 80942F40/80942F41, ortho flag at 80942F38 | one global camera. `GXSetProjection` (803E9F9C, 803E9ED8) is called only when the dirty bit says so; `GXLoadPosMtxImm(slot 0)` + `GXLoadNrmMtxImm` + `GXSetCurrentMtx(0)` load the view for immediate-mode draws. [V] |
| Camera push / pop | 803E9E00 saves 80942EB8 and 80942EF8 to 80942E98 and 80942EA8, 803E9E44 restores and marks dirty | HUD or sub-scene passes can swap camera state and return [V] |
| Perspective vs ortho | `GXSetProjection(mtx, flag)` with flag from 80942F38 (`!= 0`) | main world: perspective. `gfxOrtho2D` (803E9D78) and `mtx::C_MTXOrtho` (804064E4) give the 2D HUD, menus, bloom quads. A third GXSetProjection site, 80406A04, draws a screen-space quad (HOME Menu feed). [V] |
| Viewport | 803EA158 | calls `GXSetViewport`, or `GXSetViewportJitter` when `hw::sub_803F23FC` says the video mode is interlaced (a field-dependent half-line jitter). **A viewport-jitter entry point already exists in the SDK path.** [V] |
| View for draw list | 803E2678 | builds 80941560 (view), 809415E0 (4x4 form), 809415A0 (inverse) once per scene pass [V] |
| Screen size | `DAT_808281EC` is the EFB height; the 448x448 glow region is placed at the bottom-left via 803DA9D8/803DAA20 | |

Matrix loads counted: `GXLoadPosMtxImm` 5 external sites (camera load, HUD, `terrainHW`, `nw4hbm`), `GXLoadPosMtxIndx` 1 site (3 calls: palette), `GXLoadNrmMtxIndx3x3` 1 site, `GXLoadTexMtxImm` about 5 sites, `GXLoadLightObjIndx` 1 site.

## 6. EFB copies and post effects

GXCopyDisp: 3 sites (`hwInitGX`, `hwSwapBuffers`, `hwPresentFrame`), all with clear = 1, to the two XFBs (80971364/80971368). GXCopyTex: wrapper 803EFB40 (allocates a pool slot per target texture, 32 slots, size from `GXGetTexBufferSize`, then `GXInvalidateTexAll`), 6 raw call sites:

| Caller | What it copies | Evidence |
|---|---|---|
| 803DEFD0 | **glow / bloom chain.** Scene quad drawn, then a 448x448 copy (copy format 0x29 = single 8-bit channel, G8) with the copy filter set to {4,4,14,20,14,4,4} (a 7-tap blur), repeated two to three times with offset quads, targets chosen from DAT_809418A4 | [V] filter and format, [I] purpose |
| 803DDED4 (3,356 bytes) | per-light or per-shadow copies into DAT_80941898 targets | [I] shadow maps (the BG shaders sample two shadow textures) |
| 803E0A8C (2,428 bytes) | three copies into DAT_806FCDD0/D4/E0 | [I] screen buffers for specular / refraction |
| 803FEF14 | post-pass with indirect textures and TEV konst constants, two copies | [I] screen distortion, heat or damage effect |
| 803FFE08 / 803FA5DC | copy then blurred quad draw | [I] blur |
| 80404EB0 | copy of a small rect to texture 809A2150 | [I] minimap or HUD |

PC-port log observations that match: HDR eye adaptation, pain motion blur, low-health screen effects, rain, the water reflection (map_water) are **PC additions** over the Wii output, not Wii GX work. The Wii's own post chain is the bloom/glow, shadows, the screen-space spec/reflection buffer and one indirect distortion pass. The PC port's `[gx]` log counts draws after batching and texture uploads per second, and a `[gpu]` line says GX runs on its own thread with a 64 MB command ring.

## 7. Texture formats

Formats are chosen at asset load (`texHWCreate` 803EBE94, flags 0x200 / 0x201 in the `.wit` header). From `research/hd_ui.md` (verified on files) and the decompile:

| Class | Where | Notes |
|---|---|---|
| CMPR (DXT1-like, 8x8 tiles of 2x2 blocks), with mips | all diffuse, most world textures (`.wit` size about 4/3 x w x h / 2) | the dominant format |
| CMPR colour + second CMPR plane for alpha | 32-bit sources (flag 0x201) | the engine makes a second texobj at `+bufsize`, internal format 9, alpha read through the red channel via a TEV swap table. The renderer should keep this two-texture form or merge to BC3 at upload. |
| RGBA8, RGB565, IA8, I8 | UI, HUD, fonts (flag 0x200) | 4x4 tiles (I8 8x4) |
| Palette (CI): `GXInitTlutObj` 3 sites, `GXLoadTlut` 3 + 1 | `calls_GXInitTlutObj_803FED4C`, TLUT region set up in `tmem::` | C4/C8/C14X2 present as a code path; how many assets use it is [?] |
| Cube maps | flag 0x10000 | environment and reflection (`cubemaps` folder, 48 files in the research notes) |
| EFB copy targets | G8 (0x29) for the bloom; other copy formats at the shadow/spec buffers | see section 6 |
| Z formats | Z24X8 (0x16) for the one Z texture | |

I4, RGB5A3 and RGBA8-CMPR variants are not confirmed as a distinct class in the engine: the research notes list only CMPR, RGBA8, RGB565, IA8, I8 [V from file inspection of the UI set]. A full census over `textures_wii.pak` was not done [?]. A custom TMEM manager (`tmem::` 803F8F44 to 803F98E0, with `GXInitTexCacheRegion` / `GXInitTlutRegion` and the locked-cache DMA) exists; a modern renderer can ignore TMEM and keep textures resident.

## 8. Motion vectors and jitter: how to derive them in a GX-emulating renderer for this game

### 8.1 What the game gives you

- GX has no "previous frame". The GPU sees `clip = Projection x PosMtx[slot] x vertex`, where `PosMtx` is **already model-to-eye** (model-view). So the game must hand it eye-space matrices: the palette entries built by 803E2784 (skinned and static items) and the camera matrix at 80942EB8 (immediate-mode draws, particles, UI). [I, forced by how GX works]
- The palette sits in a **double-buffered per-frame buffer** (frame index at +0x8F84C of the context at DAT_80941320, 0x73800 bytes per frame). The previous frame's palette is therefore still in memory at the moment the current frame is drawn. [V for the layout]
- Each draw item carries its owner (the model/instance pointer at item +8, with bone-count and bone-list at +0x24/+0x28 of that record) and a palette base index (item +0xE). [V for the reads, I for the meaning]
- Projection comes from one source (80942EF8), set at most a few times per frame, with an explicit ortho flag. [V]

### 8.2 Two ways to get the previous matrix per draw

**A. Game-aware (recommended; small hook).** Use wiikit's `ppc_hook` slots on 803E5E64 (flush) and 803E2784 (palette build).
1. At flush entry, for each draw item, record `owner = item[+8]`, `paletteBase = item[+0xE]`, `boneCount = owner[+0x24]`.
2. At frame end (just before the palette buffer flips), copy each owner's `boneCount x 0x54` bytes into a host-side map `prevPalette[owner]` (double-buffer the map by frame parity).
3. At the indexed matrix load (FIFO opcode 0x20 with source address inside the current palette buffer), translate the source address to `(owner, bone)` using the table from step 1 and fetch `prevPalette[owner][bone]`. Write it to a parallel **previous-XF memory** next to the current one (the shader already reads XF memory from a UBO in wiikit's `gxshader.cpp`).
4. If the owner is new this frame, its bone count changed, or it teleported (distance threshold), use the current matrix as the previous one (zero motion).
5. For static world geometry the palette entry is camera-only, so previous = previous camera.

**B. Game-agnostic (fallback).** Key each indexed load by its guest source address modulo the buffer size and the draw's vertex-array base (set by `GXSetArray`, attribute 9). The same mesh keeps the same array base across frames; keep one previous-matrix set per `(arrayBase, paletteIndex)`. Cheaper to write, less exact (when the engine's sort order changes slots).

### 8.3 Other motion sources

| Source | How to get its previous position |
|---|---|
| Camera | keep previous view (80942EB8) and previous projection (80942EF8) per scene pass; the push/pop pair 803E9E00/803E9E44 shows when a second pass starts, so keep state per pass |
| Immediate-mode, UI, HUD (ortho) | motion = 0; do not jitter them (see 8.4) |
| Particles, ribbons, lightning, glow (CPU quads built in camera space each frame) | motion = camera motion only (treat as static in world); write them to the **reactive / transparency mask**, not into the motion buffer |
| Cloth and morph | positions come from a CPU array rebuilt each frame; keep the previous decoded vertex buffer per `(array address, count)`; if the layout changes use zero motion |
| Z-special (view-model) group | motion relative to the camera is small; render it into the motion buffer with its own previous matrix, and undo `GXSetZScaleOffset` before writing depth (8.5) |
| Terrain strips | camera only |

### 8.4 Jitter

- Apply jitter **in clip space after the GX projection is built**: `clip.xy += jitter_ndc * clip.w`, with `jitter_ndc = (2 * jx / width, -2 * jy / height)` and a Halton(2,3) sequence of 8 to 16 phases (FSR 2/3 and XeSS accept any; DLSS wants its own length). Do it in the renderer's vertex shader, not in the guest's matrix, so the game's own culling and fog constants are untouched.
- Apply it **only to perspective scene passes** (XF projection type = perspective; viewport full-EFB; between the frame's first clear and the HUD's first ortho projection). Do not jitter: ortho passes (HUD, menus, bloom quads, minimap), shadow-map renders (the 448x448 copies), and the view-model group if you resolve it separately.
- The game's range-based fog uses `GXInitFogAdjTable` with the projection matrix: build that table from the **unjittered** projection.
- Screen-space texgens (`SCREENTEXMTX`, TG_POS of the BG spec shaders) sample EFB copies by position: feed them the unjittered position so that the lookup lands on the pixel the copy was taken from, or accept a sub-pixel shift. Same for the post-effect that samples the screen buffer by indirect offset.
- A hook already exists in the guest's viewport code (`GXSetViewportJitter` for interlaced fields). Keep it disabled when the upscaler is on.

### 8.5 Depth

- Hardware depth is Z24, GX clip z from -w to 0. Convert to the upscaler's convention in the vertex shader (reverse-Z, depth 0..1 float, D32F). The EFB-copy shaders that read depth (wiikit's `COPY_FS` reads `efb_depth`) need the same conversion; the game copies depth only through the Z-texture path (see below).
- `GXSetZScaleOffset` view-model group (section 4): undo scale/offset to a normal depth range, or render the group to a separate depth and merge. Without this FSR/DLSS see a depth discontinuity on the weapon.
- The one Z-texture site (803C8B20, ADD op) alters depth per pixel in the BG pass. Emulating it with `gl_FragDepth` / `SV_Depth` disables early-Z for those draws only; skipping it leaves small depth errors on that geometry. [?] what it draws.

### 8.6 What the upscaler's inputs look like

| Input | Source |
|---|---|
| Colour | the scene RT right before the HUD pass (the first ortho projection after the main perspective pass); linear if the TEV output is treated as sRGB-encoded 8-bit, convert before upscaling or use the encoded flag |
| Depth | scene depth, reverse-Z float |
| Motion vectors | RG16F, current NDC minus previous NDC, both unjittered, written by every opaque and alpha-tested draw of the main scene; blended passes do not write |
| Reactive / transparency mask | draws whose blend is not opaque or has Z write off: types (1,4,5), (1,4,1), (1,0,3), (1,1,5), subtract, and all particle QUADS draws; also the screen distortion pass |
| Exposure | constant (the Wii path has none; the PC port's HDR adaptation is a PC feature) |
| UI | HUD, menus and fonts drawn after the upscaler, into the output-resolution target; the game's `gfxOrtho2D` boundary marks the start |

### 8.7 Open checks before building

1. Run with the FIFO trace (wiikit `WIIKIT_GXTRACE`) on a frame and confirm that opcode 0x20 sources fall inside the palette buffer and that owner pointers repeat across frames.
2. Confirm that palette entries are model-to-eye (compare to the camera matrix times a known bone).
3. Find which pass draws the Z-texture BG geometry and the z-special group.
4. Confirm how many scene passes occur per frame (the flush has 4 callers, including the talking head and the weapon-info 3D) and whether any renders to an EFB copy used later (portraits).

## 9. What wiikit already supports (and what it would need)

wiikit (`C:\Users\Support\Downloads\SWBF3_work\wiikit_ref`, a local copy also under `swbf3-recomp\third_party\wiikit`) emulates GX at the hardware level: the write-gather pipe, CP/XF/BP register writes, XF loads from indexed arrays (opcodes 0x20 to 0x38), display-list calls from RAM (0x40), primitives decoded through VCD/VAT, textures decoded to RGBA and cached by content (including palettes), EFB copies kept on the host GPU and tracked by address, EFB clear, and read-back of EFB pixels and copies into RAM when the CPU reads them. Its renderer (`video.cpp`, `gxshader.cpp`) is OpenGL 4.5 with a 640x528 EFB (times a scale), TEV and XF translated to GLSL, indirect textures, alpha test, range-adjusted fog, and draw merging for many tiny strips. It has a trace and EFB-dump facility. The README lists Z textures as not yet done.

| Need for this project | State |
|---|---|
| FIFO-level parsing, display lists, indexed XF loads | present |
| Skinned draws with palette (PNMTXIDX, 10 slots) | present (XF memory UBO) |
| TEV with 16 stages, 4 indirect stages, swap tables, konst | present |
| Fog with range adjust | present |
| Texture formats CMPR, RGBA8, RGB565, IA8, I8, palettes, cube | present (`gxtex`) |
| EFB copies to texture and XFB, G8/RG8/GB8 copy formats | present (README: RG8/GB8 copies seen in another port) |
| Z textures | **missing** (used once here) |
| D3D12 / Vulkan backend | **missing** (OpenGL 4.5 only; `gl.h`, `video.cpp`) |
| Depth output in reverse-Z, motion vectors, previous-matrix store, jitter | **missing** |
| Per-draw hook with game knowledge (the `RtGameLayer` and `ppc_hook` slots exist) | present as a mechanism; needs the 803E5E64/803E2784 hooks from 8.2A |
| MSAA | not needed (the game uses none) |

## 10. Risks and limits of this inventory

- Everything marked [I] needs a runtime trace. No game run was done.
- Call-site counts come from text matching of Ghidra output. Calls inside functions that Ghidra mis-split, and indirect calls through function pointers or vtables, are not counted. The engine's raw FIFO stores are not counted at all (about 75 functions write 0xCC008000 directly; the FIFO is the authority).
- The HD UI work in `research/hd_ui.md` shows the UI is 2D textures only; nothing in the UI path affects motion vectors.
- The 360-style effects in the PC port (eye adaptation, rain, water reflections, pain blur) are not Wii GX work and are not part of the Wii inventory above.
