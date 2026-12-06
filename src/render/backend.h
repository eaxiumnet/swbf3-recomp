// swbf3-recomp renderer: the backend interface between the frontend (video.cpp:
// the record queue from gx.cpp, the window, input, pacing) and a graphics API.
// Split from wiikit's runtime/video.cpp (MIT, Copyright (c) 2026 Samuele Voltan).
//
// A backend plays the GX record (video.h: VC_BP, VC_XF, VC_DRAW, VC_TEXUP,
// VC_TEXBIND, VC_TEXEFB, VC_FRAME, VC_DRAWDONE) on its API. All calls come
// from the main thread. docs/renderer_plan.md has the plan for the others.
#pragma once
#include "video.h"
#include <SDL3/SDL.h>
#include <cstdint>
#include <vector>

struct VideoStats { uint64_t frames = 0, draws = 0, programs = 0, linked = 0, cached = 0; };

struct RenderBackend {
    virtual ~RenderBackend() = default;
    // Before the window exists: the API's window attributes; returns its SDL window flags.
    virtual SDL_WindowFlags window_flags() = 0;
    // The window exists: create the device, the EFB at 640 x 528 x scale, start shader warm-up.
    virtual void init(SDL_Window* win, int scale) = 0;
    // Play one record chunk from gx.cpp.
    virtual void exec(const std::vector<uint8_t>& record) = 0;
    // The EFB at its native 640 x 528: ARGB and 24-bit Z per pixel, rows from the top.
    virtual void efb_read(std::vector<uint32_t>& argb, std::vector<uint32_t>& z) = 0;
    // The EFB copy to texture at addr at its native w x h, RGBA rows from the top.
    virtual void copy_read(uint32_t addr, int w, int h, std::vector<uint8_t>& rgba) = 0;
    // Show the XFB copy at xfb (or the last one seen) in the window rectangle
    // x, y, w, h (pixels, top-left origin); with png, also write the window there.
    virtual void present(uint32_t xfb, float x, float y, float w, float h, const char* png) = 0;
    // Between records: background work (shader warm-up).
    virtual void poll() {}
    virtual VideoStats stats() const = 0;
};

RenderBackend* render_backend_gl(const VideoOptions& opt);
RenderBackend* render_backend_vulkan(const VideoOptions& opt);   // only with SWBF3_VULKAN
bool vulkan_usable();                                              // only with SWBF3_VULKAN
