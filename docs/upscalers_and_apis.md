# Upscaling / frame generation tech and graphics APIs: research notes

Research date: 2026-12-06. Web sources only; nothing was downloaded or run.
"Unverified" marks anything I could not confirm from a primary source. Versions and dates come from the cited pages and may move quickly.

## 1. Upscalers and frame generation

| Tech | Renderer inputs | APIs | Vendor limits | SDK name and URL | Licence and redistribution | Current version (as of research) |
|---|---|---|---|---|---|---|
| FSR 1 (EASU + RCAS) | Final colour frame only. No motion vectors, no depth. [1] | DX11, DX12, Vulkan. [1] | None stated; runs on a wide range of GPUs. [1] | FidelityFX SDK, https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK (FSR 1 page: https://gpuopen.com/fidelityfx-superresolution/) [1] | MIT ("Provided on GPUOpen under an MIT license"). [1] Source can be copied and shipped; attribution per MIT notice. | FSR 1.1 (July 2024). Not described as actively developed. [1] |
| FSR 2 (temporal) | Colour, depth, motion vectors, all at render resolution. Exposure and reactive mask recommended for best quality. [2] Jitter is needed in practice (per FSR 2 programming guide; not confirmed on the summary page, **unverified**). | DX12, Vulkan. UE4/UE5 plugin. [2] | None stated; no ML hardware needed. Performance tables list AMD cards only. [2] | FidelityFX SDK, https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK; FSR 2 page: https://gpuopen.com/fidelityfx-superresolution-2/ [2] | MIT. [2] | FSR 2.2.2 (per GPUOpen page). [2] Superseded by FSR 3.1 upscaler and FSR 4 per AMD. [2] |
| FSR 3 (upscaling + frame gen) | Upscaler: as FSR 2. Frame gen: extra dispatch for Optical Flow / frame gen prepare, swapchain replacement, UI composition step. Native AA mode also needs reactive and transparency/composition masks. [3] | DX12, Vulkan, UE 5.1 to 5.6. [3] | Vendor list not named; all performance data from AMD Radeon. Frame gen on NVIDIA/Intel: not confirmed by this page (**unverified**). [3] | FSR 3 page: https://gpuopen.com/fidelityfx-superresolution-3/; SDK: https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK [3] | MIT ("Available here on GPUOpen under the MIT license"). [3] | FSR 3.1.5 on the GPUOpen page (Aug 2025). FidelityFX SDK 2.4.0 lists Upscaling 3.1.6 and FG 3.1.6/3.1.7. [3][4] |
| FSR 4 (ML upscaling, "AMD FSR Upscaling") | Colour (linear, or flag set), depth (inverted recommended), 2D motion vectors, sub-pixel jitter. Reactive and transparency masks no longer required. [5] | DX12 (CS_6_6), Vulkan 1.2 (SPIR-V 1.5). Windows 10/11. [5] | Discrete RX 6000, 7000, 9000 and select Ryzen AI APUs. RDNA2/RDNA3 supported. Falls back to FSR 3.1.6 analytical upscaler on other hardware (RX 500+ or SM 6.2 equivalent). NVIDIA/Intel use of ML path not stated (**unverified**). [5] | FidelityFX SDK 2.x: https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK [4][5] | Prebuilt, signed DLLs only, distributed through SDK releases. Driver can update the version by default. [5] Redistribution of the signed DLLs: SDK's own licence (not read directly; **unverified** whether the DLL carries separate terms). | Upscaling 4.1.2 (latest listed, Oct 2026). Frame Gen (ML) 4.0.2; Swapchain FG 4.0.0. [4][5] |
| FidelityFX SDK 2.x (umbrella) | Per effect (see rows above). | DX12, Vulkan. Vulkan parity with DX12 reached in v2.4.0 for most effects; Ray Regeneration and Neural Radiance Caching not on Vulkan at time of release. [4] | As per effect. | https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK (releases: https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/releases) [4] | README: "AMD FSR™ Samples are open source, and available under the MIT license." The DLLs are signed binaries; the LICENSE file was not fetched directly (**unverified** on exact DLL terms). [4] | v2.4.0 (28 Oct, per release page; year not shown on the page). [4] |
| NVIDIA DLSS (Super Resolution, Frame Gen, Ray Reconstruction, DLAA) | Per DLSS programming guide, not read (**unverified**). Streamline page lists DX11 and Vulkan 1.2 as hardware/API requirement. [6] | Streamline page: D3D11 and Vulkan 1.2+. D3D12 not listed on the Streamline page; DLSS Vulkan status not confirmed (**unverified**). [6][7] | NVIDIA RTX GPUs only (per public DLSS documentation, **unverified** from these pages). | DLSS developer page: https://developer.nvidia.com/dlss [7]; DLSS SDK repo: https://github.com/NVIDIA/DLSS [8] | DLSS SDK licence: **unverified**. The repo LICENSE.txt was not readable. NVIDIA's DLSS licence (2020) says developer tools are for internal use unless the agreement names them as distributable; whether the DLSS runtime DLL is on that list is **not confirmed**. [9] NVIDIA RTX SDK licence (2023) allows distribution only under terms at least as protective as the licence. [9] | DLSS 4.5 (SL 2.14.16 / NGX 310.9.16 plugin package, per DLSS page, Oct 2026). [7] |
| NVIDIA Streamline (SL) | Per feature. | D3D11, Vulkan 1.2+ (per page). [6] | Features listed: DLSS SR, DLSS FG, Reflex, NIS. Ray Reconstruction and DLAA not listed on the Streamline page. [6] | https://github.com/NVIDIA-RTX/Streamline [6] | Licence file: `license.txt` (named but not shown on fetched page; **unverified** as MIT or otherwise). Plugin DLLs: ship only signed production builds, or verify signatures. [6] | SL 2.14.16. [6] |
| Intel XeSS (SR) | Per XeSS developer guide (not fetched in full; **unverified**). | DX11, DX12, Vulkan (per Intel support table for SR and general reporting; **unverified** from the repo page). [10][11] | XeSS-SR: runs on "all GPUs with SM 6.4 (DP4a)" support; XMX-accelerated on Intel Arc. [10] | https://github.com/intel/xess [10]; developer page: https://www.intel.com/content/www/us/en/developer/topic-technology/gamedev/xess.html [11] | Licence: Intel proprietary binaries. Repo LICENSE.txt not shown on fetched page. Reporting says previous XeSS releases used the Intel Simplified Software License (2022 revision); redistribution-in-binary-only is the likely term (**unverified**). Treat as **closed-source; redistribution terms must be read from the SDK's License.pdf** before any release. [10][11][12] | XeSS 3.0 SDK (March 2026 release, per Phoronix and TechPowerUp reporting). [11][12] |
| Intel XeSS-FG (frame gen) and XeLL | Not specified in fetched sources. | XeSS-FG: Windows DX12 only per reporting; not on Vulkan. XeLL requires Intel Arc or (with XeSS-FG) non-Intel SM 6.4. [10][12] | Intel Arc discrete and integrated; non-Intel SM 6.4 for FG. [10][12] | Same SDK as XeSS. [10] | Same as XeSS. Closed-source. [12] | XeSS-FG multi-frame gen (3x/4x) and XeLL in XeSS 3.0. [12] |
| NVIDIA NIS (Image Scaling) | Colour only (spatial sharpening/upscaling). | D3D11, D3D12, Vulkan (sample code). [13] | None stated. | https://github.com/NVIDIAGameWorks/NVIDIAImageScaling [13] | MIT, copyright 2022 NVIDIA. [13] | v1.0.3 (per README, Nov 2022 copyright; activity unclear). [13] |
| CAS (AMD Contrast Adaptive Sharpening) | Colour only. | Same family as FidelityFX SDK (DX12, Vulkan). | None stated. | FidelityFX SDK (CAS is part of FidelityFX; not separately verified on fetched pages). [4] | MIT (as FidelityFX SDK samples; **unverified** for the CAS file specifically). | Part of FidelityFX SDK. |
| Open reimplementations (EASU/RCAS clones, etc.) | Colour only (EASU/RCAS). | Any (depends on implementation). | None. | Not researched in depth; FSR 1 source is in the MIT FidelityFX SDK. [1] | MIT for FSR 1 source. | N/A |
| TAA / TAAU references | Colour, depth, motion vectors, jitter (standard TAA inputs). | Any. | None. | Not researched; standard renderer technique (no SDK). | No licence issue (implement from scratch). | N/A |

Sources for table (also mapped to row citations above):
[1] https://gpuopen.com/fidelityfx-superresolution/
[2] https://gpuopen.com/fidelityfx-superresolution-2/
[3] https://gpuopen.com/fidelityfx-superresolution-3/
[4] https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK and https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/releases
[5] https://gpuopen.com/fidelityfx-superresolution-4/
[6] https://github.com/NVIDIA-RTX/Streamline
[7] https://developer.nvidia.com/dlss
[8] https://github.com/NVIDIA/DLSS
[9] NVIDIA DLSS License Agreement (06.26.2020): https://developer.download.nvidia.com/gameworks/dlss/NVIDIA_DLSS_License_Agreement-(06.26.2020).pdf ; NVIDIA RTX SDKs License (23 Jan 2023): https://developer.download.nvidia.com/gameworks/NVIDIA-RTX-SDKs-License-23Jan2023.pdf (search-result summaries, not read in full; may be superseded)
[10] https://github.com/intel/xess
[11] https://www.intel.com/content/www/us/en/developer/topic-technology/gamedev/xess.html ; https://www.techpowerup.com/347202/intel-releases-official-xess-3-0-software-development-kit (dated 9 Mar 2026 in search results)
[12] Reporting on XeSS 3.0 (Tom's Hardware, PC Gamer, Phoronix): https://www.phoronix.com/news/intel-xess-3-sdk-github ; https://www.tomshardware.com/pc-components/gpu-drivers/intel-shares-xess-3-0-sdk-for-game-devs-with-3x-and-4x-mfg-modes-but-it-still-hasnt-followed-through-on-its-open-source-promise
[13] https://github.com/NVIDIAGameWorks/NVIDIAImageScaling

## 2. Graphics APIs and open-source translation layers

| Item | Notes | Source |
|---|---|---|
| DXVK (D3D9/10/11 to Vulkan) | Licence: zlib. Build needs Wine 10.0+, Meson 0.58+, mingw-w64 10+. Uses `VK_EXT_graphics_pipeline_library` where present to reduce stutter. Needs a recent driver. Latest release number not read. | https://github.com/doitsujin/dxvk |
| vkd3d-proton (D3D12 to Vulkan) | Licence: LGPL-2.1. Requires Vulkan 1.3; descriptor indexing (1M UpdateAfterBind); `samplerMirrorClampToEdge`, `shaderDrawParameters`, `VK_EXT_robustness2`, `VK_KHR_push_descriptor`. Recommended: `VK_EXT_image_view_min_lod`, `VK_EXT_mutable_descriptor_type` (or VALVE alias), `VK_EXT_descriptor_buffer`. Upscaler support not stated on repo page. | https://github.com/HansKristian-Work/vkd3d-proton |
| Steam Deck | AMD APU (RDNA2). Games run through Proton (which bundles DXVK and vkd3d-proton). Background knowledge, not fetched from a source in this run (**unverified** here). | Valve/Proton docs (not fetched). |

## 3. Trade-offs: D3D12 vs Vulkan vs OpenGL for a small team, Windows + Steam Deck

- **OpenGL.** Lowest effort, but no path to modern upscalers (FSR 2+ needs DX12 or Vulkan; DLSS SR/FG are DX12/Vulkan in practice). Not recommended for new work. (Based on the API lists above.)
- **D3D12 native + vkd3d-proton on Deck.** One renderer (D3D12) for Windows. Steam Deck gets D3D12 via Proton's vkd3d-proton (LGPL-2.1, so link as a separate DLL, not statically; see licensing). Upscalers available on D3D12: FSR 1/2/3/4, DLSS, XeSS, NIS. Risk: Deck performance and correctness depend on vkd3d-proton; the shipped binary must pass Proton testing.
- **Native Vulkan (Windows + Linux).** One renderer that runs natively on Deck and Windows. Upscalers available: FSR 1/2/3 and FSR 4 (via SDK) and NIS (sample exists). DLSS and XeSS-FG: Vulkan support not confirmed (DLSS **unverified**; XeSS-FG not on Vulkan per reporting). More engineering for a small team (sync, memory, shader toolchain), but no translation layer.
- **Recommendation logic.** For a small team, a single D3D12 renderer on Windows, plus Proton on Deck, is the lowest total work. It leaves FSR and NIS available on both paths. Going native Vulkan only pays off if the Deck port is a priority from the start.

## 4. Licensing: can binaries ship in a GitHub release? MIT conflicts?

- **MIT code (FSR 1/2/3/4 sample source, FidelityFX SDK, NIS, Streamline-style MIT samples where stated).** MIT code can be combined with an MIT project and redistributed with the MIT notice kept. No copyleft conflict.
- **Signed prebuilt DLLs (FSR 4 upscaling, FSR FG DLLs).** The page states FSR 4 is "available only as prebuilt, signed DLLs as part of AMD FSR SDK." The SDK is MIT, so shipping those DLLs appears permitted by the SDK's MIT notice, but the DLL's own terms were **not verified**. Check the SDK's `3rdpartynotice.md` and LICENSE before a GitHub release.
- **DLSS.** Redistribution terms **unverified**. Default NVIDIA developer-tool terms (2020 agreement, as summarised) are internal-use unless named as distributable. Do not ship DLSS DLLs in a public GitHub release until the current DLSS SDK licence is read. Calling a user-installed DLSS DLL at runtime is a different and lower-risk path (**unverified** as to whether it is allowed under NVIDIA terms).
- **XeSS.** Closed-source Intel binaries. Redistribution is expected by Intel's docs (libxess.dll ships beside the exe), but the licence is binary-only with no modification (per reporting; **unverified** from the actual SDK licence). XeSS 3 frame gen is Windows/DX12 only.
- **Attribution.** MIT requires the copyright notice and licence text with copies. Closed SDKs usually require their own notice and may restrict reverse engineering. Keep the notices in the release.
- **Project itself.** Shipping game assets and game-derived code is a separate question and is not covered here.

## 5. Recommendation

> Superseded for the API choice by `docs/renderer_plan.md` (2026-12-06): Vulkan first (native on Windows, Linux and Steam Deck; thin winevulkan under Proton), D3D12 second, both through NVRHI; GL kept as reference.

1. API: **D3D12 on Windows as the single renderer path**, with Steam Deck via Proton/vkd3d-proton. Revisit native Vulkan only if the Deck port must be native from day one.
2. First upscaler: **FSR 2.x (or the FSR 3.1 upscaler from FidelityFX SDK 2.x)**. MIT, cross-vendor, DX12 and Vulkan, needs colour + depth + motion vectors + jitter that the renderer will likely have anyway.
3. Zero-input fallback and cheap option: **FSR 1 (EASU + RCAS)**, which needs colour only, and/or **NIS** (MIT) for sharpening.
4. Defer: **FSR 4** (needs signed DLL review and RDNA2+ or other ML-capable hardware; fallback is FSR 3.1), **DLSS** and **XeSS** (licence review before any binary ships; XeSS-FG is Windows/DX12 only).
5. Before any release: read the LICENSE and redistribution text inside the exact SDK version used, and keep their notices.

## 6. Known gaps in this research

- DLSS redistribution and DLSS Vulkan support: not confirmed from a primary licence or programming guide.
- XeSS SDK licence text: not read directly (only reporting and a search snippet).
- FSR 2 jitter requirement: not stated on the GPUOpen summary; taken from general knowledge (unverified here).
- FSR 3 frame gen on non-AMD GPUs: not confirmed.
- DXVK and vkd3d-proton latest release numbers: not captured (repo pages showed no release list).
- Steam Deck details: general background, not fetched.
