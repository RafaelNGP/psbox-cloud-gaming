// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS display backend using the TV's system SDL2 (GLES2/Wayland).
// Presents the 1920x1080 RGBA UI surface or decoded video + overlay scaled
// to the full panel. Phase 2 will add zero-copy NDL DirectMedia video output.
#include "display/display.h"
#include "display/gpu.h"
#include "util/log.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_webOS.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <vector>

namespace xc::display {

namespace {

SDL_Window* g_window = nullptr;
SDL_Renderer* g_renderer = nullptr;
SDL_Texture* g_uiTex[2] = {nullptr, nullptr};
int g_uiTexWriteIdx = 0;
int g_uiTexDrawIdx = 0;
SDL_Texture* g_videoTex = nullptr;
SDL_Texture* g_overlayTex = nullptr;

std::recursive_mutex g_frameMutex;
std::mutex g_presentMutex;
std::condition_variable g_wakeCv;
bool g_hasPending = false;

enum class FrameKind { None, Rgba, Yuv420, DirectVideo };
struct FrontFrame {
    FrameKind kind = FrameKind::None;
    int width = 0;
    int height = 0;
    std::vector<uint32_t> rgba;
    std::vector<uint8_t> y;
    std::vector<uint8_t> u;
    std::vector<uint8_t> v;
    int strideY = 0;
    int strideU = 0;
    int strideV = 0;
};

struct OverlayState {
    bool active = false;
    bool dirty = false;
    int x = 0, y = 0, w = 0, h = 0;
    uint8_t opacity = 255;
    std::vector<uint32_t> pixels;
};

FrontFrame g_back;
FrontFrame g_front;
OverlayState g_overlay;
std::atomic<bool> g_streamingMode{false};
std::atomic<bool> g_uiFullFrame{false};
std::atomic<int> g_streamAspect{0};
std::atomic<int> g_safeL{0}, g_safeT{0}, g_safeR{0}, g_safeB{0};
int g_directClearRemaining = 3;
bool g_uiTexDirectUploaded = false;
std::atomic<bool> g_dropUiTexOnPump{false};
SDL_threadID g_mainThreadId = 0;
int g_physW = kWidth;
int g_physH = kHeight;

void destroyUiTextures() {
    for (SDL_Texture*& tex : g_uiTex) {
        if (tex) { SDL_DestroyTexture(tex); tex = nullptr; }
    }
    g_uiTexWriteIdx = 0;
    g_uiTexDrawIdx = 0;
    g_uiTexDirectUploaded = false;
}

void destroyTextures() {
    destroyUiTextures();
    if (g_videoTex) { SDL_DestroyTexture(g_videoTex); g_videoTex = nullptr; }
    if (g_overlayTex) { SDL_DestroyTexture(g_overlayTex); g_overlayTex = nullptr; }
}

SDL_Texture* ensureUiTexture(int slot, int w, int h) {
    SDL_Texture*& tex = g_uiTex[slot & 1];
    int tw = 0, th = 0;
    if (tex && SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th) == 0 && tw == w && th == h) {
        return tex;
    }
    if (tex) SDL_DestroyTexture(tex);
    tex = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
    } else {
        XC_LOGE("webos display: ui texture %dx%d: %s", w, h, SDL_GetError());
    }
    return tex;
}

void ensureVideoTexture(int w, int h) {
    int tw = 0, th = 0;
    if (g_videoTex && SDL_QueryTexture(g_videoTex, nullptr, nullptr, &tw, &th) == 0 && tw == w && th == h) {
        return;
    }
    if (g_videoTex) SDL_DestroyTexture(g_videoTex);
    g_videoTex = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!g_videoTex) XC_LOGE("webos display: video texture %dx%d: %s", w, h, SDL_GetError());
}

void ensureOverlayTexture(int w, int h) {
    int tw = 0, th = 0;
    if (g_overlayTex && SDL_QueryTexture(g_overlayTex, nullptr, nullptr, &tw, &th) == 0 && tw == w && th == h) {
        return;
    }
    if (g_overlayTex) SDL_DestroyTexture(g_overlayTex);
    g_overlayTex = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (g_overlayTex) SDL_SetTextureBlendMode(g_overlayTex, SDL_BLENDMODE_BLEND);
}

}  // namespace

SDL_Window* webosSdlWindow() { return g_window; }

std::recursive_mutex& frameMutex() { return g_frameMutex; }

bool init(bool) {
    if (g_window) return true;
    g_mainThreadId = SDL_ThreadID();
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    SDL_SetHint("SDL_HINT_VIDEO_WEBOS_ENABLE_CURSOR", "1");
    SDL_SetHint(SDL_HINT_WEBOS_ACCESS_POLICY_KEYS_BACK, "true");
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
            XC_LOGE("webos display: SDL_InitSubSystem(VIDEO): %s", SDL_GetError());
            return false;
        }
    }
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            XC_LOGW("webos display: SDL_InitSubSystem(AUDIO) failed: %s", SDL_GetError());
        }
    }
    g_window = SDL_CreateWindow("PSBox",
                                SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                kWidth, kHeight,
                                SDL_WINDOW_FULLSCREEN | SDL_WINDOW_SHOWN);
    if (!g_window) {
        XC_LOGE("webos display: SDL_CreateWindow: %s", SDL_GetError());
        return false;
    }
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_renderer) {
        XC_LOGW("webos display: accelerated renderer failed (%s), trying software", SDL_GetError());
        g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!g_renderer) {
        XC_LOGE("webos display: SDL_CreateRenderer: %s", SDL_GetError());
        SDL_DestroyWindow(g_window);
        g_window = nullptr;
        return false;
    }
    SDL_RenderSetLogicalSize(g_renderer, kWidth, kHeight);
    int outW = 0, outH = 0;
    if (SDL_GetRendererOutputSize(g_renderer, &outW, &outH) == 0 && outW > 0 && outH > 0) {
        g_physW = outW;
        g_physH = outH;
    }
    SDL_RendererInfo info{};
    if (SDL_GetRendererInfo(g_renderer, &info) == 0) {
        XC_LOGI("webos display: renderer=%s output=%dx%d flags=0x%x",
                info.name ? info.name : "?", g_physW, g_physH, info.flags);
    }
    SDL_SetRenderDrawColor(g_renderer, 8, 12, 22, 255);
    SDL_RenderClear(g_renderer);
    SDL_RenderPresent(g_renderer);
    return true;
}

void shutdown() {
    destroyTextures();
    if (g_renderer) { SDL_DestroyRenderer(g_renderer); g_renderer = nullptr; }
    if (g_window) { SDL_DestroyWindow(g_window); g_window = nullptr; }
}

void drawRgba(const uint32_t* pixels, int w, int h) {
    if (!pixels || w <= 0 || h <= 0) return;
    std::lock_guard<std::recursive_mutex> lock(g_frameMutex);
    g_back.kind = FrameKind::Rgba;
    g_back.width = w;
    g_back.height = h;
    if (g_renderer && SDL_ThreadID() == g_mainThreadId) {
        const int slot = g_uiTexWriteIdx & 1;
        SDL_Texture* tex = ensureUiTexture(slot, w, h);
        if (tex && SDL_UpdateTexture(tex, nullptr, pixels, w * 4) == 0) {
            g_back.rgba.clear();
            std::lock_guard<std::mutex> pl(g_presentMutex);
            g_uiTexDrawIdx = slot;
            g_uiTexWriteIdx = slot ^ 1;
            g_uiTexDirectUploaded = true;
            return;
        }
    }
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    g_back.rgba.assign(pixels, pixels + n);
    std::lock_guard<std::mutex> pl(g_presentMutex);
    g_uiTexDirectUploaded = false;
}

bool drawYuv420(const uint8_t* y, const uint8_t* u, const uint8_t* v,
                int strideY, int strideU, int strideV, int width, int height, bool) {
    if (!y || !u || !v || width <= 0 || height <= 0 || strideY < width) return false;
    std::lock_guard<std::recursive_mutex> lock(g_frameMutex);
    const int cw = width / 2;
    const int ch = height / 2;
    g_back.kind = FrameKind::Yuv420;
    g_back.width = width;
    g_back.height = height;
    g_back.strideY = width;
    g_back.strideU = cw;
    g_back.strideV = cw;
    g_back.y.resize(static_cast<size_t>(width) * height);
    g_back.u.resize(static_cast<size_t>(cw) * ch);
    g_back.v.resize(static_cast<size_t>(cw) * ch);
    for (int row = 0; row < height; ++row) {
        std::memcpy(g_back.y.data() + static_cast<size_t>(row) * width,
                    y + static_cast<size_t>(row) * strideY, static_cast<size_t>(width));
    }
    for (int row = 0; row < ch; ++row) {
        std::memcpy(g_back.u.data() + static_cast<size_t>(row) * cw,
                    u + static_cast<size_t>(row) * strideU, static_cast<size_t>(cw));
        std::memcpy(g_back.v.data() + static_cast<size_t>(row) * cw,
                    v + static_cast<size_t>(row) * strideV, static_cast<size_t>(cw));
    }
    return true;
}

bool drawNv12(const uint8_t* y, const uint8_t* uv, int strideY, int strideUV,
              int width, int height, bool, bool isNv21) {
    if (!y || !uv || width <= 0 || height <= 0 || strideY < width || strideUV < width) return false;
    std::lock_guard<std::recursive_mutex> lock(g_frameMutex);
    const int cw = width / 2;
    const int ch = height / 2;
    g_back.kind = FrameKind::Yuv420;
    g_back.width = width;
    g_back.height = height;
    g_back.strideY = width;
    g_back.strideU = cw;
    g_back.strideV = cw;
    g_back.y.resize(static_cast<size_t>(width) * height);
    g_back.u.resize(static_cast<size_t>(cw) * ch);
    g_back.v.resize(static_cast<size_t>(cw) * ch);
    for (int row = 0; row < height; ++row) {
        std::memcpy(g_back.y.data() + static_cast<size_t>(row) * width,
                    y + static_cast<size_t>(row) * strideY, static_cast<size_t>(width));
    }
    for (int row = 0; row < ch; ++row) {
        const uint8_t* src = uv + static_cast<size_t>(row) * strideUV;
        uint8_t* dstU = g_back.u.data() + static_cast<size_t>(row) * cw;
        uint8_t* dstV = g_back.v.data() + static_cast<size_t>(row) * cw;
        for (int col = 0; col < cw; ++col) {
            dstU[col] = src[col * 2 + (isNv21 ? 1 : 0)];
            dstV[col] = src[col * 2 + (isNv21 ? 0 : 1)];
        }
    }
    return true;
}

bool drawDirectVideo(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    std::lock_guard<std::recursive_mutex> lock(g_frameMutex);
    g_back.kind = FrameKind::DirectVideo;
    g_back.width = width;
    g_back.height = height;
    return true;
}

bool videoSlots(size_t, uint8_t* out[2]) {
    out[0] = out[1] = nullptr;
    return false;
}
void waitVideoSlot(const uint8_t*) {}

void present() {
    bool notify = false;
    {
        std::lock_guard<std::recursive_mutex> fl(g_frameMutex);
        std::lock_guard<std::mutex> pl(g_presentMutex);
        std::swap(g_front, g_back);
        if (!(g_front.kind == FrameKind::DirectVideo && g_directClearRemaining <= 0 && !g_overlay.dirty)) {
            g_hasPending = true;
            notify = true;
        }
    }
    if (notify) g_wakeCv.notify_one();
}

void pump() {
    if (!g_renderer) return;
    if (g_dropUiTexOnPump.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard<std::mutex> pl(g_presentMutex);
        if (g_streamingMode.load(std::memory_order_acquire)) {
            destroyUiTextures();
        }
    }
    bool upload = false;
    {
        std::lock_guard<std::mutex> pl(g_presentMutex);
        if (g_hasPending) {
            upload = true;
            g_hasPending = false;
        }
    }
    if (!upload && !g_overlay.dirty) return;

    const int sl = std::clamp(g_safeL.load(std::memory_order_relaxed), 0, static_cast<int>(kWidth) / 4);
    const int st = std::clamp(g_safeT.load(std::memory_order_relaxed), 0, static_cast<int>(kHeight) / 4);
    const int sr = std::clamp(g_safeR.load(std::memory_order_relaxed), 0, static_cast<int>(kWidth) / 4);
    const int sb = std::clamp(g_safeB.load(std::memory_order_relaxed), 0, static_cast<int>(kHeight) / 4);
    const bool hasSafe = (sl | st | sr | sb) != 0;
    const SDL_Rect safeFull{sl, st, std::max(64, static_cast<int>(kWidth) - sl - sr),
                            std::max(64, static_cast<int>(kHeight) - st - sb)};
    auto mapOverlayDst = [&](int ox, int oy, int ow, int oh) -> SDL_Rect {
        if (!hasSafe) return {ox, oy, ow, oh};
        return {
            safeFull.x + (ox * safeFull.w) / static_cast<int>(kWidth),
            safeFull.y + (oy * safeFull.h) / static_cast<int>(kHeight),
            std::max(1, (ow * safeFull.w) / static_cast<int>(kWidth)),
            std::max(1, (oh * safeFull.h) / static_cast<int>(kHeight)),
        };
    };

    std::lock_guard<std::mutex> pl(g_presentMutex);
    if (g_front.kind == FrameKind::DirectVideo) {
        if (g_directClearRemaining > 0 || g_overlay.dirty) {
            SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(g_renderer, 0, 0, 0, 0);
            SDL_RenderClear(g_renderer);
            if (g_overlay.active && g_overlay.w > 0 && g_overlay.h > 0 && !g_overlay.pixels.empty()) {
                ensureOverlayTexture(g_overlay.w, g_overlay.h);
                if (g_overlayTex) {
                    if (g_overlay.dirty) {
                        SDL_UpdateTexture(g_overlayTex, nullptr, g_overlay.pixels.data(), g_overlay.w * 4);
                        SDL_SetTextureAlphaMod(g_overlayTex, g_overlay.opacity);
                    }
                    const SDL_Rect dst = mapOverlayDst(g_overlay.x, g_overlay.y, g_overlay.w, g_overlay.h);
                    SDL_RenderCopy(g_renderer, g_overlayTex, nullptr, &dst);
                }
            }
            g_overlay.dirty = false;
            SDL_RenderPresent(g_renderer);
            if (g_directClearRemaining > 0) --g_directClearRemaining;
        }
        return;
    }

    g_directClearRemaining = 3;
    SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_NONE);

    if (g_front.kind == FrameKind::Rgba && (g_uiTexDirectUploaded || !g_front.rgba.empty())) {
        if (hasSafe) {
            SDL_SetRenderDrawColor(g_renderer, 0, 0, 0, 255);
            SDL_RenderClear(g_renderer);
        }
        if (g_uiTexDirectUploaded && g_uiTex[g_uiTexDrawIdx & 1]) {
            SDL_RenderCopy(g_renderer, g_uiTex[g_uiTexDrawIdx & 1], nullptr, &safeFull);
        } else {
            const int slot = g_uiTexWriteIdx & 1;
            SDL_Texture* tex = ensureUiTexture(slot, g_front.width, g_front.height);
            if (tex) {
                if (upload) {
                    SDL_UpdateTexture(tex, nullptr, g_front.rgba.data(), g_front.width * 4);
                    g_uiTexDrawIdx = slot;
                    g_uiTexWriteIdx = slot ^ 1;
                }
                SDL_RenderCopy(g_renderer, g_uiTex[g_uiTexDrawIdx & 1], nullptr, &safeFull);
            }
        }
    } else if (g_front.kind == FrameKind::Yuv420 && !g_front.y.empty()) {
        SDL_SetRenderDrawColor(g_renderer, 0, 0, 0, 255);
        SDL_RenderClear(g_renderer);
        ensureVideoTexture(g_front.width, g_front.height);
        if (g_videoTex) {
            if (upload) {
                SDL_UpdateYUVTexture(g_videoTex, nullptr,
                                     g_front.y.data(), g_front.strideY,
                                     g_front.u.data(), g_front.strideU,
                                     g_front.v.data(), g_front.strideV);
            }
            SDL_RenderCopy(g_renderer, g_videoTex, nullptr, &safeFull);
        }
        if (g_overlay.active && g_overlay.w > 0 && g_overlay.h > 0 && !g_overlay.pixels.empty()) {
            ensureOverlayTexture(g_overlay.w, g_overlay.h);
            if (g_overlayTex) {
                if (g_overlay.dirty) {
                    SDL_UpdateTexture(g_overlayTex, nullptr, g_overlay.pixels.data(), g_overlay.w * 4);
                    SDL_SetTextureAlphaMod(g_overlayTex, g_overlay.opacity);
                    g_overlay.dirty = false;
                }
                const SDL_Rect dst = mapOverlayDst(g_overlay.x, g_overlay.y, g_overlay.w, g_overlay.h);
                SDL_RenderCopy(g_renderer, g_overlayTex, nullptr, &dst);
            }
        }
    }
    SDL_RenderPresent(g_renderer);
}

void idleWait(uint32_t ms) {
    if (ms == 0) return;
    std::unique_lock<std::mutex> lock(g_presentMutex);
    g_wakeCv.wait_for(lock, std::chrono::milliseconds(std::clamp<uint32_t>(ms, 8u, 16u)),
                      [] { return g_hasPending; });
}

void setOverlay(const uint32_t* pixels, int x, int y, int w, int h, uint8_t opacity) {
    std::lock_guard<std::mutex> pl(g_presentMutex);
    if (!pixels || w <= 0 || h <= 0) {
        g_overlay.active = false;
        g_overlay.dirty = true;
        return;
    }
    g_overlay.active = true;
    g_overlay.dirty = true;
    g_overlay.x = x;
    g_overlay.y = y;
    g_overlay.w = w;
    g_overlay.h = h;
    g_overlay.opacity = opacity;
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    g_overlay.pixels.assign(pixels, pixels + n);
}

void setSharpness(int) {}
void setDeband(int) {}
void setUpscaler(int) {}
void setStreamAspect(int mode) { g_streamAspect.store(mode); }
void setSafeAreaInsets(int left, int top, int right, int bottom) {
    g_safeL.store(std::max(0, left), std::memory_order_relaxed);
    g_safeT.store(std::max(0, top), std::memory_order_relaxed);
    g_safeR.store(std::max(0, right), std::memory_order_relaxed);
    g_safeB.store(std::max(0, bottom), std::memory_order_relaxed);
}
void setStreamingMode(bool active) {
    g_streamingMode.store(active, std::memory_order_release);
    if (active) {
        std::lock_guard<std::recursive_mutex> fl(g_frameMutex);
        std::lock_guard<std::mutex> pl(g_presentMutex);
        for (FrontFrame* f : {&g_back, &g_front}) {
            std::vector<uint32_t>().swap(f->rgba);
            std::vector<uint8_t>().swap(f->y);
            std::vector<uint8_t>().swap(f->u);
            std::vector<uint8_t>().swap(f->v);
        }
        g_uiTexDirectUploaded = false;
        if (g_uiTex[0] || g_uiTex[1]) {
            if (SDL_ThreadID() == g_mainThreadId) {
                destroyUiTextures();
            } else {
                g_dropUiTexOnPump.store(true, std::memory_order_release);
            }
        }
    } else {
        g_dropUiTexOnPump.store(false, std::memory_order_release);
    }
}
void setUiFullFrame(bool full) { g_uiFullFrame.store(full); }
void physicalSize(int& outW, int& outH) { outW = g_physW; outH = g_physH; }
void setRestore(bool) {}
void setLegacyPrecision(bool) {}
void setChromaGuide(bool) {}
void setOverlayRefreshAlways(bool) {}
DisplayCaps caps() {
    DisplayCaps c{};
    // 20 Mbps TV default (matching gfn-webos for unprivileged webOS 512 KiB rmem_max)
    // and 250 ms max video lag backlog before keyframe reset.
    c.defaultMaxBitrate = 20000000u;
    c.maxVideoLagMs = 250u;
    return c;
}
void setSwapImages(int) {}
void setLowLatencyPresent(bool) {}
void setPresentWait(bool) {}
bool setHighRefresh(bool) { return false; }
bool canSwitchRefresh() { return false; }
bool bringUpTest(int) { return false; }
uint64_t lastPresentId() { return 0; }
bool lastShown(uint64_t&, uint64_t&) { return false; }
bool readBackRgb(std::vector<uint8_t>&, int&, int&) { return false; }

}  // namespace xc::display

namespace xc::display::gpu {

void setPresentationMode(DisplayPresentationMode) {}
void setSafeAreaInsets(int left, int top, int right, int bottom) {
    g_safeL.store(std::max(0, left), std::memory_order_relaxed);
    g_safeT.store(std::max(0, top), std::memory_order_relaxed);
    g_safeR.store(std::max(0, right), std::memory_order_relaxed);
    g_safeB.store(std::max(0, bottom), std::memory_order_relaxed);
}
bool recreateSurface() { return true; }

}  // namespace xc::display::gpu
