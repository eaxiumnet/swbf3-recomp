# Renderer plan: D3D12 + Vulkan, upscaler inputs, HD textures

Date: 2026-12-06. Branch `renderer`. Tags as in `gx_inventory.md`: **[V]** checked in
source or headers this session, **[U]** unverified (needs a build or a run), **[?]** open.

## 0. Status

* **R1 (a) done** (2026-12-06): `src/render/backend.h` (the interface), `src/render/video.cpp`
  (the frontend: queue, window, input, pacing, dumps) and `src/render/video_gl.cpp` (wiikit's GL
  code, moved). The build uses these instead of `third_party/wiikit/runtime/video.cpp`. Checked:
  a boot to the title with frame dumps matches the unsplit build, with the same counts, the same
  41 programs and an identical-looking title frame (**title only**: menus, a match and the HUD
  were not checked on the split build). Not exercised by that boot: EFB/copy
  read-back (the game made 0 peeks).
* **R1 (b) Vulkan backend: opt-in with `--renderer vulkan`** (`src/render/video_vk.cpp`). GL is the
  default again: on a machine loaded with parallel runs, Vulkan matches ran at 8-13 fps (GL about 45)
  with a 341 ms present stall that set off the game's GPU-crash recovery. Vulkan becomes the default
  again once it matches GL under load and survives ten loaded runs.
  * **Stall work (branch `vk-stalls`, 2026-12-07).** Measured first, in a match with other games
    running: new draw pipelines took up to 190 ms each in the driver, on the renderer thread,
    and frames took up to 410 ms. Changes:
    * Draw pipelines are made by worker threads. A draw waits 3 ms for a new one, then it and
      the draws after it are skipped until it is made. `SWBF3_VK_SYNC_PIPELINES=1` restores the
      old behaviour.
    * The VkPipelineCache starts from `<shader cache>/vk_pipelines.bin`, through the NVRHI
      patch, and is written back every 5 s when pipelines were made.
    * `acquireNextImage` waits 5 ms at most. Without an image, the frame is drawn but not shown.
    * Every 5 s the renderer logs the programs and pipelines made, the draws skipped and the
      longest frame.
  * **Thirteen loaded match runs** (`renderer_tools/r3/loop.sh`, minimised, 1-7 other games
    running, Instant Play's random maps; the figure is the average fps after the first minute):

    | | avg fps per run | longest frame | "Recovering from a GPU crash" |
    |---|---|---|---|
    | Vulkan (10 runs) | 59.1, 59.2, 54.4, 59.9, 59.9, 51.9, 37.7, 33.4, 38.1, 37.4 | 63-535 ms | 2 runs (11, 13); the game went on |
    | GL (3 runs) | 59.2, 57.5, 46.5 | (not logged) | 0 |

    The first six Vulkan runs were at GL's level. The last four were not: they ran at 33-38
    against GL's 46.5 at the same time, with 10-35 ms of renderer time per frame in seconds that
    made no pipelines. The game's GPU check went off twice; no renderer wait came before it. The
    work left:
    * Make the programs (glslang, 5-17 ms each, still on the renderer thread) off-thread too.
    * Find where the renderer's 10-35 ms goes under GPU contention. The candidates are
      `waitEventQuery` on frame N-2 and read-backs.
    * Warm the pipelines up from a list, as GL does with its shader list.

    GL stays the default.
  * `vulkan_usable()` checks for Vulkan 1.3 with dual-source blending. It
  uses NVRHI 648f745 and glslang eadc336 with Vulkan-Headers v1.4.352, all fetched into
  `deps/` (git-ignored) by `tools/get_render_deps.sh` and built by our CMake when present. The script
  also applies `patches/nvrhi-swbf3.patch`, which adds the sampler LOD range and Vulkan logic ops.
  * **Builds with MinGW g++ 16.1**, so the MSVC fallback is not needed for Vulkan.
  * NVRHI's **D3D12 backend does not build with MinGW** [V]. mingw-w64's `d3d12.h` declares
    methods that return structs, such as `GetCPUDescriptorHandleForHeapStart` and
    `GetResourceAllocationInfo`, in a form NVRHI's calls do not match, and `pix.h` is absent.
    D3D12 therefore needs either the MSVC DLL route (§1.4) or DirectX-Headers' MinGW support. Deferred.
  * Shaders: wiikit's generated GLSL is rewritten in place:
    * The XF memory and the fragment uniforms move to a host-visible ring buffer. It is read as
      storage buffers and indexed by push constants.
    * `sampler2D` becomes separate `texture2D` + `sampler` objects, because NVRHI has no combined
      image samplers.
    * Varyings get explicit locations. glslang's auto-mapped locations made the AMD driver crash
      in `vkCreateGraphicsPipelines`.
    * Shaders are compiled by glslang and cached as `*.vk.spv` in the shader cache.
  * GX logic ops (numbered as VkLogicOp) and the texture LOD range are applied through the NVRHI
    patch. No run so far has drawn with a logic op.
  * The shader-list warm-up is done: the listed programs the SPIR-V cache lacks are compiled a few per
  poll (a 2 ms budget), so the first run with a list does not compile them mid-match (measured:
  151 of 151 programs in 1.1 s at boot).
  * CPU cost: originally 2.8-3.0 ms a frame on the title against GL's 0.7. Measured with in-code
    timers (a thread-suspending sampler starved the renderer), then fixed:
    * EFB-copy textures are pooled by size. The game copies to one address at alternating sizes, so
      a texture was created about 4 times a frame, and each creation dropped every cached binding
      set. This was 2 ms of the 3.
    * No automatic barriers between draws that share one binding set with no other command between
      them.
    * Vertices are addressed by base vertex, so the vertex-buffer binding never changes.
    * The program and the binding set are reused while no register they depend on changes value.
      Programs are looked up by a hash of `gx_shader_regs`, checked against the registers, instead
      of a key string.
    * Push constants are sent only when they change.
    * Winding: the shader no longer negates y. Instead, the viewport has a positive height (handed
      to NVRHI with minY/maxY swapped, which its D3D-style flip turns back), so rows run as in GL, and
      GL's counter-clockwise front becomes Vulkan's clockwise for every topology. The title's Star
      Destroyer and planet, and a match's characters (`match_vkw`), draw correctly. Quads and fans
      were not checked apart from those scenes. An earlier commit used a per-topology rule; this
      replaces it.
* **Match checks** (`tools/match.sh`, 170 s, the smoke script's inputs). The runs below
  predate master's B12 fix and used an equivalent local switch, applied the same way to every
  build. Since the merge of master, the committed fix is used: `gx_set_fifo_overflow(false)` in
  `swbf3_layer.cpp`, which `SWBF3_FIFO_OVERFLOW=1` turns back on. Instant Play picks the map at
  random.
  * All three reached a match with the HUD. Their numbers are **not comparable**, because the maps
    differ:

    | build | map | programs | draws/frame | fps | renderer ms |
    |---|---|---|---|---|---|
    | master (unsplit GL) | Dathomir | 100 | 516 | 38.9 | 2.7 |
    | split GL | Hoth | 90 | 663 | 50.0 | 1.6 |
    | Vulkan | Hoth hangar | 92 | 575 | 35-44 | 3.9 |
    | Vulkan, winding fix (`match_vkw`) | (map not identified) | 66 | 555 | 60.9 | 4.0 |

  * The same scene, the title screen (renderer ms, the mean of seconds 11-40, both backends held at
    60 fps by the game):
    * Before the CPU work: GL 0.7-0.8, Vulkan 2.8-3.0 (present 0.6 against 0.1).
    * After (`renderer_tools/bench.sh`, three alternating rounds, another agent's game running on
      the same machine): GL 0.63-0.76 + present 0.05-0.12; Vulkan 0.51-0.90 + present 0.20-0.23.
      The renderer figures are at parity within the noise. Vulkan's present is about 0.1 ms
      higher. GL's figure leaves out the work its driver does elsewhere.
  * In a match (`match_o_*`, after the CPU work): Vulkan 59.3 fps, renderer 1.62 ms, present
    0.24 ms. The GL run's numbers cover only 10 s, because the game crashed (below).
  * Guest crashes on null addresses are not specific to Vulkan:
    * Vulkan, on Mustafar: the guest read address 0 in `setup_file_mgr::vf11`.
    * GL (`match_o_gl`), while loading Dathomir's Acclamator hangar: a guest write to 0x410 in
      `CPlayerPersistantDataBF::Tick`.
    * In all of these runs the renderer wrote nothing to guest memory (0 EFB peeks and 0
      read-backs). It can change only the game's timing.
    * Mustafar on GL has not been drawn: Instant Play picks the map, and the smoke path cannot
      choose one.
  * A step on the title planet's horizon was seen in Vulkan before the winding fix. It is not
    visible in the title frame after the fix (`run_renderer/dw/`), but has not been compared side
    by side with GL [?].
* **R2 (Vulkan only):**
  * `--scale N` (integer render scale, as GL).
  * `--msaa N`: a multisampled EFB, resolved before every EFB copy and read-back. The depth copy
    takes sample 0.
  * `--aniso N` on GX's linear-mip-linear samplers.
  * Fractional render scale is not done. EFB copies and their coordinates use the integer scale
    throughout.
* **R3 (Vulkan only; 2026-12-07)**: the scene at a render scale and the HUD at the output scale,
  camera and per-object motion vectors, jitter, and FSR 2/3/4 through the FidelityFX SDK 2.4.0.
  `--upscale`, `--upscale-quality`, `--render-scale` (fractional, for the scene only). As built,
  measured, and known issues: §3.0. DLSS and XeSS licences and path: §3.5.

## 1. Decision

**Keep wiikit's FIFO decoder (`gx.cpp`), its record stream (`VC_*`, `video.h`) and its TEV/XF
shader generator (`gxshader.cpp`). Replace only the executor half of `video.cpp` with backends
behind one interface. New backends: Vulkan and D3D12 through NVRHI (MIT).**

Main reason: the existing decoder + generator already render this game's menus and a match
(M2/M3). Every other choice throws that away and turns "parity" into a regression hunt.

### 1.1 Candidates

| Option | Licence | Fit | Verdict |
|---|---|---|---|
| **wiikit record stream + NVRHI backends (D3D12, Vulkan)** | NVRHI MIT [V `LICENSE.txt`]; deps Vulkan-Headers Apache-2.0, DirectX-Headers MIT | Keeps decoder, generator, EFB-copy tracking, shader list. NVRHI exposes native objects for upscalers: `D3D12_Device`, `D3D12_GraphicsCommandList`, `D3D12_Resource`, `VK_Device`, `VK_CommandBuffer`, `VK_Image` [V `include/nvrhi/common/resource.h` 46-65]. One code path for both APIs. | **Chosen** |
| Aurora (encounter/aurora) | MIT [V] | It is a whole SDK replacement (OS, DVD, pad, GX API) on Dawn. It also has a FIFO/display-list command processor (`lib/gx/command_processor.cpp`, 835 lines [V]), but it decodes into Aurora's GX API state, and some indexed XF loads are logged as unimplemented [V line 272]. Adopting it means swapping a working decoder for a different one, plus Dawn. | **Rejected as a base.** Reuse its MIT `lib/gfx/texture_replacement.cpp` naming, hashing and DDS loader in R4 |
| Dawn / WebGPU directly | BSD-3 | WGSL compiled at runtime (Tint) fits generated shaders. But WebGPU hides the native command list. FSR/DLSS/XeSS need native interop through Dawn-specific APIs and cross-queue sync [U]. Dawn under MinGW is not supported as far as known [U]. Aurora gets Dawn as a prebuilt package or builds it with FetchContent [V `AuroraDependencyVersions.cmake`, `AuroraDawnProvider.cmake`]. | Rejected: R5 is hard |
| SDL_GPU (already in deps, SDL 3.4.20) | zlib | Zero new deps, D3D12 + Vulkan. But `SDL_gpu.h` 3.4.20 has no getter for native device, command list or texture handles. Its only D3D12 properties are create-time and clear-value ones [V header lines 2376-2396, 2592-2595, 2846-2852]. FSR 2/3 could be ported as compute shaders, but FSR4, DLSS and XeSS need native handles. Runtime shaders would also need SDL_shadercross. | Rejected: blocks R5 |
| bgfx | BSD-2 | Shaders are compiled offline (`shaderc`), and the command list is not exposed. | Rejected |
| Hand-written raw D3D12 + raw Vulkan | n/a | Most control, but twice the code of NVRHI. | Fallback if NVRHI blocks |

### 1.2 Which API is primary

* **Vulkan is the first new backend.** It runs natively on Windows, Linux and Steam Deck. Under
  Proton a Windows Vulkan exe goes through winevulkan (thin) [U]. D3D12 goes through vkd3d-proton
  (LGPL, heavier, more variables). Every upscaler we target has a Vulkan path: FSR 2/3/4 (SDK
  2.x), DLSS, and XeSS 1.3+ (XeSS-FG excepted) [U for DLSS/XeSS, see `upscalers_and_apis.md`].
* **D3D12 is the second backend.** It costs little through NVRHI. It is the default on Windows
  once it reaches parity, and needed for XeSS-FG.
* This **supersedes** the "D3D12 only, Deck via Proton" recommendation in
  `upscalers_and_apis.md` section 5. That note has been updated to point here.
* The **GL 4.5 backend stays** as the reference and the fallback (`--renderer gl`).

### 1.3 Shaders at run time

TEV/XF programs are generated per register state, so a compiler ships with the game:

* Vulkan: `gxshader.cpp` GLSL, with Vulkan-GLSL tweaks (descriptor `set`/`binding`,
  `gl_VertexIndex`, clip-space Y and depth range), compiled by **glslang** to SPIR-V. glslang is
  BSD-3/MIT-family. Reportedly one file carries GPL-3 with the Bison exception, which would be
  fine to ship [U: read glslang's LICENSE.txt].
* D3D12: SPIR-V → **SPIRV-Cross** (Apache-2.0) → HLSL → **D3DCompile SM 5.1**
  (`d3dcompiler_47.dll`, part of Windows), or DXC for SM 6. DXC terms and the need for
  `dxil.dll` signing are **[U]**, so start with D3DCompile.
* Warm-up reuses wiikit's shader list (`--shader-list`). The shader cache stores SPIR-V and DXBC
  keyed by the same source hash.
* Not chosen: rewriting the generator to HLSL and using DXC for both outputs. That is cleaner
  long-term but rewrites the 465 working lines first.

### 1.4 Compiler

The project builds with MinGW g++ 16.1. NVRHI under MinGW is **[U]**: its CMake only special-cases
MSVC [V], and mingw-w64 ships `d3d12.h`. **If it fails**, the D3D12/Vulkan backend becomes a DLL
built with MSVC (VS 2026 is installed) behind a C ABI. The record stream is already a byte buffer
(`std::vector<uint8_t>`, no guest pointers), which makes a natural ABI. FidelityFX (an MSVC-built
SDK) is loaded with `LoadLibrary` behind the same ABI.

## 2. Architecture

```
guest threads                        |  renderer thread (main)
-------------------------------------+-------------------------------------------------
recompiled game writes 0xCC008000    |
  -> gx.cpp: CP/BP/XF decode,        |  video.cpp (frontend, backend-agnostic):
     display lists (0x40),           |    queue of records, frames_ahead, VI/XFB,
     indexed XF (0x20-0x38),         |    SDL window + events + input + pads,
     vertices -> GVtx,               |    EFB/copy read-back handshakes, perf, PNG dump
     textures -> RGBA (+HD lookup),  |        |
     EFB-copy tracking by address    |        v  RenderBackend (src/render/backend.h)
  -> record: VC_BP VC_XF VC_DRAW     |    gl  (video_gl.cpp: today's GL code, moved)
     VC_TEXUP VC_TEXBIND VC_TEXEFB   |    vk  (NVRHI Vulkan)      } R1 later steps
     VC_FRAME VC_DRAWDONE            |    d3d12 (NVRHI D3D12)     }
     (+ VC_XFPREV, VC_PASS in R3)    |        |
  -> video_submit(record)            |        v  upscaler hook (R3): FSR 2/3, later FSR4/DLSS/XeSS
```

The **backend interface** (R1, `src/render/backend.h`) is what `video.cpp` calls today on GL:

| Call | Today in `video.cpp` |
|---|---|
| `create(SDL_Window*)` / window flags (GL context vs Vulkan surface vs HWND) | `setup()` |
| `exec(const uint8_t*, size_t)`: plays one record (BP side effects: clear, EFB copy; XF upload; draws; textures) | `exec()` + `draw()` + `efb_*` + `bp_set()` |
| `present(Rect dst, uint32_t xfb)` | `present()` |
| `efb_read(argb, z)` / `copy_read(addr, w, h, rgba)` | `efb_readback()` / `copy_readback()` |
| `shader_warm_poll()` | `warm_*` |
| `frame_png(rgba&)` (dumps) | inside `present()` |

The SDL event loop, input, keys file, pads, rumble and relative mouse stay in the frontend and
never see a backend type.

## 3. Motion vectors and jitter for this game (R3)

### 3.0 As built (R3, Vulkan only, 2026-12-07)

What was built differs from the plan below in four places: no `VC_PASS` (the cut between scene
and HUD is learned in the renderer), the camera travels in the FIFO, the hooks are not
803E2784/803E5E64, and the palette is not double-buffered in play. The plan below is kept for
the reasoning.

**Options.** `--upscale fsr2|fsr3|fsr|linear|off` (`fsr`, recommended, takes the DLL's newest upscaler of version 3 or later; the
digit picks a major version), `--upscale-quality quality|balanced|performance|ultra|native` (1.5,
1.7, 2.0, 3.0 or 1 times smaller per axis than the output) and `--render-scale F` (the scene's
scale of the 640 x 528 EFB, fractional, for example 1.33; it overrides the quality). `linear` is the same split with a bilinear upscale. Without `--upscale`
nothing changes. `--upscale` without `--renderer` draws with Vulkan, because GL is the default
and has no upscaler. MSAA is turned off when upscaling. The game layer's R3 hooks
(`view_to_fifo` and the palette's previous values) only write to the FIFO when the renderer is
Vulkan with an FSR upscaler (`video_wants_motion()`). Otherwise they only call the original
function.

**Targets.** The EFB at the output scale (`out_t`) and the scene at the render scale (`scene_t`,
for example 853 x 704 for 1280 x 1056 at quality). The scene's EFB copies are taken from
`scene_t` at its scale; read-backs and fog's screen range follow the target's scale.

**Scene and HUD (step 1).** The renderer marks events: EFB copies to textures and ortho draws.
A scene begins at the first perspective draw whose viewport and scissor cover the picture
(at least 0.9 x 0.7 of it). At that point the EFB so far is blitted to `scene_t`. The scene
ends at the event after the frame's last perspective draw, learned from the previous frame
(`scene_cut`). The trace shows why: shadow passes (ortho, 448 x 448), about 430 perspective
draws (the sky), two VIEW records, about 17,000 scene draws, then bloom copies (320 x 224,
640 x 448), the composite and the ortho HUD. A menu whose 3D model is drawn into a box (a full
viewport and a small scissor) is not a scene. At the scene's end, `scene_t` is upscaled into
`out_t` (FSR, or a bilinear blit), depth is blitted with it, and the rest of the frame (bloom,
composite, HUD) is drawn at the output scale.

**Camera (step 2).** `swbf3_layer.cpp` overrides 803E2678, which copies the pass's camera
rotation (camera to world, 3x4 with no translation at 80942EB8) to 80941560. After it runs,
the layer writes an XF load to the host words 0x1060-0x106E (`XF_HOST_VIEW`, video.h): the 12
rotation words, then the view's translation (eye space, 80942EE8). The data travels in order
with the FIFO, so it stays correct when the GP runs a frame behind. The game draws relative to
the camera. The view is the rotation transposed, with that translation. `rel = V_prev V_cur^-1`
reprojects depth to last frame's pixel (`MV_FS`). If the camera moved over 50 units or turned
over 60 degrees, the upscaler's history is reset.

**Depth.** GX depth is `far + range * z_ndc`, with z_ndc in [-1, 0]. That is standard [0, 1],
not reversed, not infinite, cleared to 1.0. FSR gets no inverted or infinite flags. Near and far
come from the projection (`p5 / (p4 - 1)`, `p5 / p4`).

**Jitter.** The FSR query gives the phase count and offset per frame (18 phases at quality,
32 at performance). The vertex shader adds it to perspective draws only, as
`clip.xy += j / |viewport half size| * clip.w`. The copies' quads and the HUD stay unjittered.
The motion vectors are taken from unjittered positions, so `motionVectorScale` is (1, 1) and
`previous = current + mv` in render pixels.

**Per-object motion (step 4).** 803E2D30 loads a draw item's matrices with
`GXLoadPosMtxIndx` (804A0D0C). The item comes from 803E29F8, called inside it before each item's
loads. The palette is at `ctx = *0x80941320`, 0x54 bytes per entry. The half at +0x73800, which
`ctx+0x8F84C` would pick, stayed 0 in every frame of a match. The palette is allocated anew each
frame, so the layer keys a matrix by its item (+0, +4, +8 together) and its place in the item
(the base +0xE, or the skinned block +0x10). Frames are counted by GXCopyDisp. Before each load,
the layer writes last frame's value into a gx.cpp mailbox (XF host words 0x1070-0x107D: the
index, 12 words, and a checksum of the current value as the CPU reads it). If the next indexed
load from array A has that index and its words match the checksum, gx.cpp puts `VC_XFPREV`
(addr, n, words) after its `VC_XF`. GL and wiikit's video.cpp skip that record.

The Vulkan renderer keeps the previous words and one flag per XF row in its own words after the
host range (`XV_*`). Any other load of the row clears the flag, and so does the XFB copy. The
vertex shader computes last frame's eye position: from the previous matrix where the row is
flagged, else `rel` times the current one, which is the camera's motion alone. Opaque,
depth-writing perspective draws in the scene write `previous - current` (render pixels) to a
second RG16F attachment. They use a variant of the fragment shader without the dual-source
output, because Vulkan forbids a second attachment with dual-source blending. The motion pass
takes that value where a draw wrote one, and reprojects depth elsewhere: the sky, translucent
draws, particles.

Checks:
* With previous matrices off (`SWBF3_NO_PREVMTX`), the draws' motion equals the depth
  reprojection to 0.001 px on the title.
* In a match (`mvobj.py`, 40 dumped frames), the two differ on 2-5% of the picture: the player's
  model, which moves with the camera, and other characters. There, the draws' motion predicts
  the next frame with a mean error of 2.6-13.8 against 9-81 for the camera's (and 3.9-41 for
  none).
* The layer's statistics (`SWBF3_PALLOG`):
  * no two loads of a frame shared a key in play; each of +0, +4, +8 alone does;
  * 97% of loads had a previous value;
  * gx.cpp refused 0 of about 1.75 million mailboxes.

The title's ships and planet do not use the palette (about 2,500 palette loads in a title run).
They get the camera's motion only.

**FSR on Vulkan (step 3).** The FidelityFX SDK 2.4.0 (commit 7539ae8) ffx API is loaded at
run time (`amd_fidelityfx_loader_vk.dll`, which loads `amd_fidelityfx_upscaler_vk.dll`). It runs
on NVRHI's own VkDevice, queue and command buffer. The DLL offers 4.1.2, 3.1.6 and 2.3.4; on
the RX 7900 XTX, `fsr` is FSR 4.1.2. The device enables the features FSR uses when present:
16-bit types, shaderFloat16, and subgroup size control. `tools/get_render_deps.sh` and
`tools/run.ps1` fetch only the API headers and the two DLLs (sparse checkout), and CMake copies
the DLLs next to `wiiboot.exe`. The context is created with
`FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE` and dispatched with `NON_LINEAR_COLOR_SRGB`. There
is no reactive mask and no exposure texture (exposure is 1.0). `SWBF3_FSR_SHARPNESS` enables
RCAS.

Debugging:
* `SWBF3_R3LOG`: the cut, camera and jitter, every 120 scenes.
* `SWBF3_MV_DUMP=N`: colour PNGs and raw motion every N scenes.
* `SWBF3_FSR_DEBUG` and `SWBF3_FSR_DEBUG_VIEW`: the SDK's checks and its debug view.
* `SWBF3_NO_DRAWMV`, `SWBF3_NO_PREVMTX`, `SWBF3_NO_PALPREV`: turn step 4 off at three levels.

**Measured** (RX 7900 XTX, output x2 = 1280 x 1056, minimised, other agents' games running):
* Title:
  * 60 fps in native, FSR 2 quality and FSR 2 performance.
  * Renderer about 1.0 ms with FSR quality and 0.9 ms native. The FSR dispatch is inside that
    figure.
* Match, FSR 2 quality: 46 fps under heavy load (another run hit 59-60). Renderer 1.8 ms.
* Image:
  * HUD and title logo: as sharp as native, because they are drawn at the output scale.
  * Scene: quality mode is close to native on static parts.
  * Performance mode: softer.
  * Moving ships on the title still trail with FSR, because they have camera motion only.
* Known issues:
  * FSR 2.3.4 shows the title's planet region about 15% darker than native: mean 80 against 94.
    FSR 3.1.6 gives 92.5 and FSR 4.1.2 gives 93.7, so that is FSR 2.3.4. Neither the colourspace
    flags nor alpha restored after the upscale changed it. Not explained.
  * No reactive mask, so particles and translucent draws may ghost.
  * Menus with a 3D background behind their UI (Play, Arcade, the planet select) were checked
    under FSR 2 quality in a match walk. The UI is as sharp as native.

**DLSS and XeSS** (not integrated): see §3.5.

### 3.5 DLSS and XeSS: licences and the integration path (not integrated)

Licence texts read on 2026-12-07. These are the clauses, not legal advice.

* **DLSS** (`github.com/NVIDIA/DLSS`, LICENSE.txt: "NVIDIA RTX SDKs LICENSE", 14 March 2024).
  * The SDK may be distributed in object code inside an application with "material additional
    functionality" (s.1c, s.2a), but "not ... as a stand-alone product" (s.4b).
  * "You may not use the SDK in any manner that would cause it to become subject to an open
    source software license" (s.4e). So `nvngx_dlss.dll` can sit next to the exe in a release,
    but it must not be committed or relicensed under the project's own licence.
  * The supplement adds three duties:
    * NVIDIA GPUs only (s.1).
    * Notify NVIDIA before a commercial release (s.4).
    * Attribution and NVIDIA marks on splash screens (s.7.1b).
* **Streamline** (`github.com/NVIDIA-RTX/Streamline`): MIT-style for its own code. The DLSS
  feature DLLs come from its GitHub releases and fall under the DLSS licence above.
* **XeSS** (`github.com/intel/xess`, "Intel Simplified Software License", October 2022): binary
  redistribution without modification, with the copyright notice and terms, and no reverse
  engineering. `libxess.dll` ships next to the exe. Vulkan 1.1 is supported for XeSS-SR, per the
  XeSS-SR developer guide 2.0. XeSS frame generation is DX12 only.
* **Integration path.** It is the same shape as FSR here: the renderer already produces colour
  at the render scale, D32 depth (standard, not reversed), unjittered RG16F motion in render
  pixels, the jitter, and the camera's near, far and field of view.
  * XeSS: `xessVKCreateContext` on NVRHI's VkInstance, VkPhysicalDevice and VkDevice. The
    instance and device extensions are queried first (`xessVKGetRequiredInstanceExtensions` /
    `...DeviceExtensions`). Then `xessVKInit`, and `xessVKExecute` on our command buffer, as
    `fsr::dispatch` does.
  * DLSS through Streamline on Vulkan, two options:
    * `sl.interposer.dll` in place of `vulkan-1.dll`. SDL loads the Vulkan loader, so it would
      have to be pointed at the interposer.
    * Streamline's manual hooking (recommended by its guide). Then `slSetVulkanInfo` after
      device creation, `slSetTag` for colour, depth, motion and output, `slSetConstants` for the
      jitter, matrices and reset, and `slEvaluateFeature(kFeatureDLSS)` on our command buffer.
  * Whether DLSS Super Resolution runs on Vulkan through Streamline is not stated on the
    Streamline or DLSS guide pages that were read. Check the DLSS programming guide or the
    release notes first.
  * Neither DLL may be committed: they are fetched like the FidelityFX ones.

Facts used [V unless tagged]: GX transforms with `clip = P × PosMtx[idx] × v`. PosMtx is
model-to-eye. The vertex shader already reads the whole XF memory from a UBO (`XFMem`,
`gxshader.cpp` line 36), and per-vertex matrix indices travel in `GVtx.mtx[]`. Draw merging in
`gx.cpp` (line 128) only joins draws with **no** register, matrix or texture write between them,
and vertices are not transformed on the CPU. So per-draw matrices survive to the shader.

### 3.1 Previous matrices travel in the record

Indexed XF loads (0x20-0x38) are resolved from guest RAM in `gx.cpp`, and the renderer never
reads guest memory. So **previous values are found guest-side and sent in the record**:

* New record command `VC_XFPREV u16 addr, u16 n, n×u32`: the previous-frame value for the same
  XF words. The renderer keeps a second 0x1058-word array `xf_prev` and a second UBO
  (`XFPrev`). The vertex shader computes `clip` and `clip_prev` with the same `GVtx.mtx[]`
  indices and writes `mv = ndc_unjittered - ndc_prev_unjittered` to an RG16F target.
* **Game-aware source** (exact, recommended). Use `ppc_hook`s on the palette builder `803E2784`
  and the draw-list flush `803E5E64`. The palette is double-buffered at
  `DAT_80941320 + frame*0x73800`, `0x54` bytes per entry [V layout, I meaning]. At an indexed
  load whose source address falls in the current palette half, `gx.cpp` maps it to
  `(owner = item+8, bone)` from the flush walk. It then fetches the same owner's entry from last
  frame's map (`prevPalette[owner]`, copied before the flip) and emits `VC_XFPREV`. New owner,
  changed bone count, or a jump over a threshold: prev = current (zero motion).
* **Game-agnostic fallback**: key the previous value by `(array base of attr 9 from
  GXSetArray/CP 0xA0, palette index)`. Used for anything the hook does not cover.
* Camera: previous view `80942EB8` and projection `80942EF8`, kept per scene pass. The
  push/pop at `803E9E00`/`803E9E44` marks a second pass. Immediate-mode draws load the view
  with `GXLoadPosMtxImm(slot 0)`. GX uses column vectors (`clip = P·M·v`). A world-static
  immediate draw has `M = V·W`, so `prev = V_prev·W = V_prev·V⁻¹·M`, computed by the hook. The
  order matters because the matrices do not commute.
* Particles, ribbons, glow and lightning are CPU quads in camera space. They get camera-only
  motion and are written to the **reactive mask**.
* Cloth and morph: prev = current (zero object motion) at first. Later, keep the previous decoded
  vertex buffer per `(array addr, count)`.
* Z-special view-model group (`GXSetZScaleOffset`, `+0x8F844` index): undo the scale/offset
  before depth is written for the upscaler.

### 3.2 Passes: what is the "main scene"

New record command `VC_PASS u8 kind`, emitted by `gx.cpp`:

* `scene_begin`: the first perspective draw (`XF 0x1026 == 0`) after an XFB copy or a full-EFB
  clear, with the viewport covering the EFB.
* `ui_begin`: the first ortho draw (`0x1026 == 1`) after scene_begin with a full-EFB viewport,
  i.e. `gfxOrtho2D` `803E9D78`.
* EFB copies **between** them (shadow 803DDED4, glow 803DEFD0, spec/refraction 803E0A8C,
  distortion 803FEF14) stay at native size and unjittered. Copies that later feed the scene by
  screen position are sampled with the unjittered position.

Detection from the projection type needs no hook. A hook on `gfxOrtho2D` is the fallback if
mid-scene ortho draws (bloom quads) confuse it. Fix: require that no EFB copy is pending since
the last ortho draw [?, check with a trace].

### 3.3 Jitter

* Halton(2,3), 8 phases (FSR 2/3 recommends `ffxFsr2GetJitterPhaseCount(render_w, display_w)`).
  Applied in the vertex shader after projection: `clip.xy += j_ndc * clip.w`. Only for
  perspective draws between `scene_begin` and `ui_begin`, never for copies' source draws.
* The guest's matrices, culling and `GXInitFogAdjTable` stay unjittered, because jitter is
  host-only.
* The guest's `GXSetViewportJitter` (interlaced half-line, `803EA158`) is ignored when an
  upscaler is on. It only runs for interlaced modes.

### 3.4 Upscaler inputs

| Input | Source |
|---|---|
| Colour | Scene RT at `ui_begin`, render resolution (EFB × scale) |
| Depth | Scene depth, D32F. GX z mapped to reversed-Z in the vertex shader. Z-special group undone. The Z-texture site 803C8B20 is written with `SV_Depth`/`gl_FragDepth` |
| Motion | RG16F from 3.1. Blended draws do not write |
| Reactive | Draws with blend not `(off)` or z-write off, particle QUADS, and the distortion pass (blend modes from BP 0x41) |
| Exposure | Constant 1.0 |
| HUD | Everything after `ui_begin`, re-rendered on the output-resolution target after upscale |

HUD after upscale: the record from `ui_begin` to `VC_FRAME` is replayed onto the output target
with a viewport scaled to the output. Ortho draws are resolution-independent.

## 4. Render scale, MSAA, anisotropic, widescreen (R2)

* **Render scale**: `VideoOptions.scale` already sets EFB × S. Add fractional scale
  (`--render-scale 0.5..4`) and keep EFB read-back and copy read-back at the native
  640×528 [V: they already return native size].
* **MSAA** (2/4/8x) on the scene RT, resolved before EFB copies and present. It is an
  alternative to temporal upscalers, not combined with them (FSR/DLSS want aliased, jittered
  input).
* **Anisotropic**: per-sampler max anisotropy (1-16) when the GX filter is linear-mip-linear.
* **Widescreen**: two levels.
  1. Anamorphic: the game's own 16:9 if it reads SYSCONF (`--widescreen` already stretches).
     **[?] does SWBF3 honour SYSCONF 16:9?** Check with one boot plus a dump.
  2. Hor+: the EFB is widened to 854×528 (× scale). For perspective draws in the scene pass, the
     horizontal projection terms `0x1020`/`0x1021` are scaled by 3/4, so the vertical FOV stays
     and the horizontal grows. The game's frustum culling is still 4:3, so edge pop-in is
     possible. A guest-side cull FOV patch fixes that later [?].
* **16:9 HUD**: ortho draws keep a 4:3 coordinate space centred in the 16:9 target
  (pillar-boxed HUD) at first. Corner anchoring (radar left, ammo right) needs per-element
  rules keyed on the screen-space x of the ortho quad, with left third → left edge and right
  third → right edge [?, tune on real frames].

## 5. HD texture replacement (R4)

Dolphin naming, verified against Aurora's MIT implementation (`texture_replacement.cpp`
396-433) [V]:

* `tex1_{W}x{H}_{XXH64(level-0 bytes, seed 0):016x}_{fmt}.dds|.png`.
* Palette formats: `tex1_{W}x{H}_{texhash:016x}_{tluthash:016x}_{fmt}`, with `tluthash` =
  XXH64 over the TLUT **range of entries actually referenced** `[min,max]` (lines 329-372).
  `$` is a wildcard TLUT. Mip files use the `_mip{N}` suffix.
* **Where**: `gx.cpp` at the TEXUP decision (lines ~241-256), the only place guest memory is
  readable. wiikit's `hash_mem` is not XXH64, and it hashes `total` (all levels plus palette)
  [V line 249]. Keep it for change detection. Add an XXH64 of level-0 only for the
  name, computed once per new `(addr, size, hash_mem)` entry.
* **Load**: a pack folder is scanned at start into `map<name, path>`. On a hit, `gx.cpp`
  sends `VC_TEXUP` with the replacement's size and levels, decoded from DDS (BC1/BC3/BC7 go to
  the GPU compressed. That needs a format byte added to TEXUP) or PNG. The decode runs on a
  worker thread, and the first frame uses the original texture.
* The `.wit` CMPR colour + CMPR alpha pair (flag 0x201) is two GX textures, so it gets two Dolphin
  names, whether or not packs exist. Whether any Dolphin pack exists for this build is [?].
* **Dump mode** (`--dump-textures`) writes `tex1_…png` for every new level-0, so packs can be
  made from scratch.
* Copy from Aurora: name builder, TLUT range hash, DDS reader (MIT, keep the notice). Not
  from Dolphin (GPL).

## 6. Milestones

| | Scope | Exit check |
|---|---|---|
| **R1** backend parity | (a) `src/render/`: `backend.h`, frontend `video.cpp` and `video_gl.cpp` split from wiikit's patched `video.cpp`, GL still default. (b) NVRHI + glslang + SPIRV-Cross in `deps/`, the GLSL tweaks, a Vulkan backend. (c) D3D12 backend. `--renderer gl\|vk\|d3d12` | Title, menus and a match on each backend. Frame dumps at the same frame CRC-match within tolerance against GL. EFB read-back works |
| **R2** scale, MSAA, aniso, widescreen | §4 | 0.5×-4× render scale, 4x MSAA, 16x aniso, Hor+ 16:9 with a pillar-boxed HUD |
| **R3** depth, MV, jitter, FSR 2/3 | §3, `VC_XFPREV`, `VC_PASS`, hooks 803E2784/803E5E64, FidelityFX SDK 2.x upscaler (FSR 3.1 path, MIT) on VK + D3D12 | A debug view of MV and depth. FSR quality mode at 1440p from 960p with stable static geometry and no ghosting on troopers |
| **R4** HD textures | §5 | A Dolphin-format pack for one texture loads. Dump mode round-trips |
| **R5** FSR4 / DLSS / XeSS | Same inputs through native handles. Licence check first: FSR4 signed DLLs (SDK terms), DLSS SDK licence, XeSS License.pdf. Ship only user-installed DLLs if redistribution is not allowed | Each behind a runtime check, off by default |

## 6a. Port 0.4.3 rendering backlog (`docs/backlog_from_port_0.4.3.md` R1–R4) on our GX path

None of the four items has been seen on our path yet. Our scripted match reaches ground maps only
(Dathomir and Hoth so far), with no starfighters, no flight to the map's edge and no idle engines,
so each still needs a scene. What follows is what the GX path tells us before that:

| # | Item | Expectation on our path | How to check |
|---|---|---|---|
| R1 | Starfighter engine flames freeze (the effect's bounds don't follow the engine) | **Likely present.** The bounds and the particle life are game logic (the CPU particle builder 803E775C feeds the FIFO), so any renderer shows the same thing. It is a fix for the fixes lane, not the renderer | A space map, or a vehicle on a ground map: watch an engine trail while it turns |
| R2 | Faceted shading in shadows and AO on characters | **Likely absent.** GX lights per vertex with the normals from the normal matrix (`gxshader.cpp`: `nrm` from XF 0x400), interpolated across the triangle. There is no per-triangle facing anywhere. The Wii's "AO" is baked vertex colour | A close character frame under GL and Vulkan |
| R3 | The map's square edge shows on open planets | **Likely present.** The edge fog is the game's per-camera fog (BP 0xEE-0xF2 and the range table), which we draw as the Wii does. A thicker fog towards the edge is a game-side change (fog far distance or density near the bounds), or a renderer option on the fog constants | Fly to the edge on an open planet (Tatooine) |
| R4 | Idle-engine heat haze shows as grey cards | **Unknown; probably absent.** On the Wii the haze is the indirect-texture distortion pass (803FEF14: an EFB copy, sampled with offsets). We emulate EFB copies and indirect textures in both backends. Grey cards would mean the copy or the indirect stage is wrong | A parked vehicle with its engines on |

## 7. Risks

* NVRHI or glslang under MinGW [U]. Fallback: an MSVC DLL (§1.4).
* GLSL-to-Vulkan differences in the generated code: clip Y flip, depth 0..1 vs GX's −w..0, and
  `uvec4` vertex attributes, all to be checked on the first frame.
* SPIRV-Cross HLSL of the generated programs plus FXC compile time. The shader cache and the
  list warm-up hide it after the first run.
* EFB copies at fractional scale. Copies are sampled by the game at native coordinates, so
  scale stays per-target.
* `VC_PASS` detection is heuristic until a trace confirms the pass order (`gx_inventory.md`
  8.7).
