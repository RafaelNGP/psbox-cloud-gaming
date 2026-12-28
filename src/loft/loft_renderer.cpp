// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/arcade/arcade_media.h"
#include "loft/loft_dynamic_media.h"
#include "loft/loft_renderer.h"
#include "loft/loft_text.h"
#include "loft/minigames/cards/card_assets.h"
#include "loft/minigames/kart/kart_tracks.h"
#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"
#include "loft/loft_sprites_data.inc"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"

namespace xc::loft {

#ifdef XC_LOFT_STUDIO
const ui::Image* studioImage(const std::string&);
unsigned studioArtVersion();
#endif

namespace {

// --- Color & Clip Utilities -------------------------------------------------

inline uint8_t rOf(ui::Color c) { return static_cast<uint8_t>(c & 0xFFu); }
inline uint8_t gOf(ui::Color c) { return static_cast<uint8_t>((c >> 8) & 0xFFu); }
inline uint8_t bOf(ui::Color c) { return static_cast<uint8_t>((c >> 16) & 0xFFu); }

inline uint8_t clampU8(int v) {
    return static_cast<uint8_t>(std::clamp(v, 0, 255));
}

inline ui::Color shiftColor(ui::Color c, int dr, int dg, int db, uint8_t alpha = 255) {
    return ui::rgba(clampU8(static_cast<int>(rOf(c)) + dr),
                    clampU8(static_cast<int>(gOf(c)) + dg),
                    clampU8(static_cast<int>(bOf(c)) + db),
                    alpha);
}

inline ui::Color mixColor(ui::Color a, ui::Color b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return ui::rgba(clampU8(static_cast<int>(std::lround(rOf(a) * inv + rOf(b) * t))),
                    clampU8(static_cast<int>(std::lround(gOf(a) * inv + gOf(b) * t))),
                    clampU8(static_cast<int>(std::lround(bOf(a) * inv + bOf(b) * t))),
                    clampU8(static_cast<int>(std::lround(ui::alphaOf(a) * inv + ui::alphaOf(b) * t))));
}

inline ui::Color applyAlpha(ui::Color c, uint8_t masterAlpha) {
    if (masterAlpha >= 255) return c;
    const uint32_t a = (static_cast<uint32_t>(ui::alphaOf(c)) * masterAlpha + 127u) / 255u;
    return ui::withAlpha(c, static_cast<uint8_t>(a));
}

inline uint32_t tileHash(int x, int y, uint32_t salt = 0) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + salt * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

thread_local bool g_hasClip = false;
thread_local ui::Rect g_activeClip{0, 0, 0, 0};

struct ClipGuard {
    ui::Canvas& canvas;
    bool prevHasClip = false;
    ui::Rect prevClip{0, 0, 0, 0};
    ui::Rect prevCanvasClip{0, 0, 0, 0};
    explicit ClipGuard(ui::Canvas& c, ui::Rect r)
        : canvas(c), prevHasClip(g_hasClip), prevClip(g_activeClip), prevCanvasClip(c.clip()) {
        const int ix0 = std::max(r.x, prevCanvasClip.x);
        const int iy0 = std::max(r.y, prevCanvasClip.y);
        const int ix1 = std::min(r.x + r.w, prevCanvasClip.x + prevCanvasClip.w);
        const int iy1 = std::min(r.y + r.h, prevCanvasClip.y + prevCanvasClip.h);
        r = {ix0, iy0, std::max(0, ix1 - ix0), std::max(0, iy1 - iy0)};
        if (prevHasClip) {
            const int jx0 = std::max(r.x, prevClip.x);
            const int jy0 = std::max(r.y, prevClip.y);
            const int jx1 = std::min(r.x + r.w, prevClip.x + prevClip.w);
            const int jy1 = std::min(r.y + r.h, prevClip.y + prevClip.h);
            r = {jx0, jy0, std::max(0, jx1 - jx0), std::max(0, jy1 - jy0)};
        }
        canvas.setClip(r);
        g_hasClip = true;
        g_activeClip = r;
    }
    ~ClipGuard() {
        g_hasClip = prevHasClip;
        g_activeClip = prevClip;
        canvas.setClip(prevCanvasClip);
    }
};

// --- Embedded Sprite Decoder & Blitter --------------------------------------

struct LoftSpriteCacheState {
#ifndef XC_LOFT_STUDIO
    std::mutex mutex;
#endif
    std::unordered_map<std::string, ui::Image> sprites;
    std::unordered_map<std::string, const EmbeddedSpriteEntry*> index;
    bool indexReady = false;
    static constexpr size_t kAtlasCount = sizeof(kEmbeddedAtlases) / sizeof(kEmbeddedAtlases[0]);
    std::array<ui::Image, kAtlasCount> atlases;
    std::array<bool, kAtlasCount> atlasLoaded{};
    std::unordered_map<std::string, std::shared_ptr<const ui::Image>> tintCache;
    std::unordered_map<std::string, std::shared_ptr<const ui::Image>> rotRugCache;

    // Static room shell cache (bezel + walls + floor + cutaway rims + doorway corridor)
    struct RoomShellCache {
        int mapW = 0, mapH = 0;
        int effZoomQ = 0;
        int shellDiv = 1;
        int lastZoomQ = 0;
        int stableZoomFrames = 0;
        std::string floorPattern;
        ui::Color floorColor = 0;
        std::string wallPattern;
        ui::Color wallColor = 0;
        int logicalW = 0, logicalH = 0;
        int offX = 0, offY = 0;  // offset from (0,0) world at cam=0
        std::shared_ptr<const ui::Image> img;
    } roomShell;
};

LoftSpriteCacheState& loftSpriteCache() {
    static LoftSpriteCacheState s;
    return s;
}

const ui::Image* getEmbeddedSprite(const std::string& name) {
#ifdef XC_LOFT_STUDIO
    if (auto* image = studioImage(name)) return image;
#endif
    auto& state = loftSpriteCache();
#ifndef XC_LOFT_STUDIO
    std::lock_guard<std::mutex> lock(state.mutex);
#endif
    auto& s_cache = state.sprites;
    auto& s_index = state.index;
    auto& s_indexReady = state.indexReady;
    constexpr size_t kAtlasCount = LoftSpriteCacheState::kAtlasCount;
    auto& s_atlases = state.atlases;
    auto& s_atlasLoaded = state.atlasLoaded;

    if (!s_indexReady) {
        s_index.reserve(sizeof(kEmbeddedSprites) / sizeof(kEmbeddedSprites[0]));
        for (const auto& entry : kEmbeddedSprites) {
            s_index.emplace(entry.name, &entry);
        }
        s_indexReady = true;
    }

    auto it = s_cache.find(name);
    if (it != s_cache.end()) {
        return it->second.w > 0 ? &it->second : nullptr;
    }

    auto idxIt = s_index.find(name);
    if (idxIt == s_index.end()) {
#ifndef XC_LOFT_STUDIO
        if (!dynamicSpriteHash(name).empty()) {
            return dynamic_media::requestSprite(name);
        }
#endif
        s_cache.emplace(name, ui::Image{});
        return nullptr;
    }
    const EmbeddedSpriteEntry* entry = idxIt->second;
    if (entry->atlasIdx >= kAtlasCount) {
        s_cache.emplace(name, ui::Image{});
        return nullptr;
    }

    if (!s_atlasLoaded[entry->atlasIdx]) {
        const EmbeddedAtlasBlob& blob = kEmbeddedAtlases[entry->atlasIdx];
        int aw = 0, ah = 0, comp = 0;
        unsigned char* raw = stbi_load_from_memory(blob.pngData, static_cast<int>(blob.pngSize), &aw, &ah, &comp, 4);
        ui::Image& atlas = s_atlases[entry->atlasIdx];
        if (raw && aw > 0 && ah > 0) {
            atlas.w = aw;
            atlas.h = ah;
            atlas.opaque = false;
            const size_t count = static_cast<size_t>(aw) * static_cast<size_t>(ah);
            atlas.px.resize(count);
            for (size_t i = 0; i < count; ++i) {
                atlas.px[i] = ui::rgba(raw[i * 4 + 0], raw[i * 4 + 1], raw[i * 4 + 2], raw[i * 4 + 3]);
            }
            stbi_image_free(raw);
        } else if (raw) {
            stbi_image_free(raw);
        }
        s_atlasLoaded[entry->atlasIdx] = true;
    }

    const ui::Image& atlas = s_atlases[entry->atlasIdx];
    ui::Image img;
    if (atlas.w > 0 && atlas.h > 0 &&
        entry->w > 0 && entry->h > 0 &&
        static_cast<int>(entry->x) + static_cast<int>(entry->w) <= atlas.w &&
        static_cast<int>(entry->y) + static_cast<int>(entry->h) <= atlas.h) {
        img.w = entry->w;
        img.h = entry->h;
        img.opaque = false;
        img.px.resize(static_cast<size_t>(entry->w) * static_cast<size_t>(entry->h));
        for (int row = 0; row < entry->h; ++row) {
            const uint32_t* srcRow = atlas.px.data() + static_cast<size_t>(entry->y + row) * atlas.w + entry->x;
            uint32_t* dstRow = img.px.data() + static_cast<size_t>(row) * entry->w;
            std::copy(srcRow, srcRow + entry->w, dstRow);
        }
    }

    auto [inserted, _] = s_cache.emplace(name, std::move(img));
    return inserted->second.w > 0 ? &inserted->second : nullptr;
}

inline void blendPixel(uint32_t& dst, uint32_t src, uint32_t a) {
    if (a == 0) return;
    if (a >= 255) {
        dst = src | 0xFF000000u;
        return;
    }
    const uint32_t d = dst;
    const uint32_t dstA = d >> 24;
    if (dstA == 0) {
        dst = (a << 24) | (src & 0x00FFFFFFu);
        return;
    }
    const uint32_t inv = 255u - a;
    if (dstA == 255u) {
        const uint32_t rb = (((src & 0x00FF00FFu) * a + (d & 0x00FF00FFu) * inv + 0x00800080u) >> 8) & 0x00FF00FFu;
        const uint32_t g = (((src & 0x0000FF00u) * a + (d & 0x0000FF00u) * inv + 0x00008000u) >> 8) & 0x0000FF00u;
        dst = 0xFF000000u | rb | g;
        return;
    }
    const uint32_t outA = a + ((dstA * inv + 127u) >> 8);
    if (outA == 0) {
        dst = 0;
        return;
    }
    const uint32_t dstW = (dstA * inv + 127u) >> 8;
    const uint32_t r = ((src & 0xFFu) * a + (d & 0xFFu) * dstW) / outA;
    const uint32_t g = (((src >> 8) & 0xFFu) * a + ((d >> 8) & 0xFFu) * dstW) / outA;
    const uint32_t b = (((src >> 16) & 0xFFu) * a + ((d >> 16) & 0xFFu) * dstW) / outA;
    dst = (outA << 24) | ((b & 0xFFu) << 16) | ((g & 0xFFu) << 8) | (r & 0xFFu);
}

void blitScaledSubImage(ui::Canvas& canvas,
                        const ui::Image& img,
                        ui::Rect srcRect,
                        ui::Rect dst,
                        uint8_t masterAlpha = 255,
                        bool flipX = false) {
    if (img.w <= 0 || img.h <= 0 || dst.w <= 0 || dst.h <= 0 || masterAlpha == 0) return;
    const int sx0 = std::max(0, srcRect.x);
    const int sy0 = std::max(0, srcRect.y);
    const int sx1 = std::min(img.w, srcRect.x + srcRect.w);
    const int sy1 = std::min(img.h, srcRect.y + srcRect.h);
    const int sw = sx1 - sx0;
    const int sh = sy1 - sy0;
    if (sw <= 0 || sh <= 0) return;

    const int s = canvas.scaleDiv();
    if (s > 1) {
        dst = {dst.x / s, dst.y / s, std::max(1, (dst.x + dst.w) / s - dst.x / s),
               std::max(1, (dst.y + dst.h) / s - dst.y / s)};
    }
    int clipX0 = 0, clipY0 = 0, clipX1 = canvas.bufferWidth(), clipY1 = canvas.bufferHeight();
    if (g_hasClip) {
        clipX0 = std::max(clipX0, g_activeClip.x / s);
        clipY0 = std::max(clipY0, g_activeClip.y / s);
        clipX1 = std::min(clipX1, (g_activeClip.x + g_activeClip.w + s - 1) / s);
        clipY1 = std::min(clipY1, (g_activeClip.y + g_activeClip.h + s - 1) / s);
    }

    const int x0 = std::max(clipX0, dst.x);
    const int y0 = std::max(clipY0, dst.y);
    const int x1 = std::min(clipX1, dst.x + dst.w);
    const int y1 = std::min(clipY1, dst.y + dst.h);
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t* __restrict__ canvasPx = canvas.data();
    const uint32_t* __restrict__ imgPx = img.px.data();
    const int cw = canvas.bufferWidth();
    const int iw = img.w;

    const uint32_t stepX = (static_cast<uint32_t>(sw) << 16) / static_cast<uint32_t>(dst.w);
    const uint32_t stepY = (static_cast<uint32_t>(sh) << 16) / static_cast<uint32_t>(dst.h);
    const uint32_t uStart = static_cast<uint32_t>(x0 - dst.x) * stepX;
    uint32_t vAcc = static_cast<uint32_t>(y0 - dst.y) * stepY;

    for (int y = y0; y < y1; ++y, vAcc += stepY) {
        const int relY = std::min(sh - 1, static_cast<int>(vAcc >> 16));
        const int srcY = sy0 + relY;
        const uint32_t* __restrict__ srcRow = imgPx + static_cast<size_t>(srcY) * iw + sx0;
        uint32_t* __restrict__ dstRow = canvasPx + static_cast<size_t>(y) * cw;
        uint32_t uAcc = uStart;

        if (masterAlpha >= 255) {
            if (!flipX) {
                for (int x = x0; x < x1; ++x, uAcc += stepX) {
                    const int relX = std::min(sw - 1, static_cast<int>(uAcc >> 16));
                    const uint32_t sp = srcRow[relX];
                    const uint32_t a = ui::alphaOf(sp);
                    if (a >= 255u) {
                        dstRow[x] = sp | 0xFF000000u;
                    } else if (a > 0u) {
                        blendPixel(dstRow[x], sp, a);
                    }
                }
            } else {
                for (int x = x0; x < x1; ++x, uAcc += stepX) {
                    const int relX = sw - 1 - std::min(sw - 1, static_cast<int>(uAcc >> 16));
                    const uint32_t sp = srcRow[relX];
                    const uint32_t a = ui::alphaOf(sp);
                    if (a >= 255u) {
                        dstRow[x] = sp | 0xFF000000u;
                    } else if (a > 0u) {
                        blendPixel(dstRow[x], sp, a);
                    }
                }
            }
        } else {
            for (int x = x0; x < x1; ++x, uAcc += stepX) {
                int relX = std::min(sw - 1, static_cast<int>(uAcc >> 16));
                if (flipX) relX = sw - 1 - relX;
                const uint32_t sp = srcRow[relX];
                const uint32_t prod = static_cast<uint32_t>(ui::alphaOf(sp)) * masterAlpha + 128u;
                const uint32_t a = (prod + (prod >> 8)) >> 8;
                if (a > 0u) {
                    blendPixel(dstRow[x], sp, a);
                }
            }
        }
    }
}

void drawScaledImage(ui::Canvas& canvas,
                     const ui::Image& img,
                     ui::Rect dst,
                     uint8_t masterAlpha = 255,
                     bool flipX = false) {
    blitScaledSubImage(canvas, img, {0, 0, img.w, img.h}, dst, masterAlpha, flipX);
}

struct ShadowLight {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 140.0f;
    float intensity = 0.7f;
};

thread_local bool g_shadowDynamicMode = false;
thread_local const std::vector<ShadowLight>* g_shadowLights = nullptr;

void drawEllipticalShadow(ui::Canvas& canvas, float cx, float cy, float rx, float ry, uint8_t alpha) {
    if (rx <= 1.0f || ry <= 1.0f || alpha == 0) return;

    float strength = 0.65f; // Soft overhead contact shadow when general room light is ON
    if (g_shadowDynamicMode && g_shadowLights != nullptr) {
        float dirX = 0.0f;
        float dirY = 0.0f;
        float totalW = 0.0f;
        for (const ShadowLight& ls : *g_shadowLights) {
            const float dx = cx - ls.x;
            const float dy = cy - ls.y;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist >= ls.radius) continue;
            const float oneMinus = 1.0f - (dist / std::max(1.0f, ls.radius));
            const float w = oneMinus * oneMinus * ls.intensity;
            totalW += w;
            if (dist > 4.0f) {
                const float invD = 1.0f / dist;
                dirX += (dx * invD) * w;
                dirY += (dy * invD) * w;
            }
        }
        // In pitch darkness with no nearby light source, cast NO shadow!
        if (totalW < 0.04f) return;

        const float mag = std::sqrt(dirX * dirX + dirY * dirY);
        const float normDir = std::min(1.0f, mag / std::max(0.001f, totalW));
        if (mag > 0.001f) {
            const float nx = dirX / mag;
            const float ny = dirY / mag;
            const float shiftX = nx * std::min(22.0f, rx * 0.42f) * normDir;
            const float shiftY = ny * std::min(14.0f, ry * 0.90f) * normDir;
            cx += shiftX;
            cy += shiftY;
            rx *= (1.0f + 0.16f * normDir);
            ry *= (1.0f + 0.14f * normDir);
        }
        strength = std::clamp(totalW * 1.35f, 0.28f, 1.30f);
    }

    const int s = canvas.scaleDiv();
    if (s > 1) {
        const float invS = 1.0f / static_cast<float>(s);
        cx *= invS;
        cy *= invS;
        rx = std::max(1.0f, rx * invS);
        ry = std::max(1.0f, ry * invS);
    }
    int clipX0 = 0, clipY0 = 0, clipX1 = canvas.bufferWidth(), clipY1 = canvas.bufferHeight();
    if (g_hasClip) {
        clipX0 = std::max(clipX0, g_activeClip.x / s);
        clipY0 = std::max(clipY0, g_activeClip.y / s);
        clipX1 = std::min(clipX1, (g_activeClip.x + g_activeClip.w + s - 1) / s);
        clipY1 = std::min(clipY1, (g_activeClip.y + g_activeClip.h + s - 1) / s);
    }
    const int x0 = std::max(clipX0, static_cast<int>(std::floor(cx - rx)));
    const int y0 = std::max(clipY0, static_cast<int>(std::floor(cy - ry)));
    const int x1 = std::min(clipX1, static_cast<int>(std::ceil(cx + rx)));
    const int y1 = std::min(clipY1, static_cast<int>(std::ceil(cy + ry)));
    if (x0 >= x1 || y0 >= y1) return;

    const float invRx2 = 1.0f / (rx * rx);
    const float invRy2 = 1.0f / (ry * ry);
    uint32_t* px = canvas.data();
    const int cw = canvas.bufferWidth();
    const uint32_t maxA = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround((78.0f * strength * alpha) / 255.0f)), 0, 140));
    for (int y = y0; y < y1; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f - cy);
        const float dy2 = dy * dy * invRy2;
        if (dy2 >= 1.0f) continue;
        uint32_t* row = px + static_cast<size_t>(y) * cw;
        for (int x = x0; x < x1; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f - cx);
            const float d2 = dx * dx * invRx2 + dy2;
            if (d2 >= 1.0f) continue;
            const uint32_t a = static_cast<uint32_t>(maxA * (1.0f - d2));
            blendPixel(row[x], ui::rgba(8, 10, 16), a);
        }
    }
}

void drawMiniDigit(ui::Canvas& c, int x, int y, int s, int digit, ui::Color col) {
    static constexpr uint16_t kGlyphs[10] = {
        0b111101101101111, 0b010110010010111, 0b111001111100111, 0b111001111001111, 0b101101111001001,
        0b111100111001111, 0b111100111101111, 0b111001001001001, 0b111101111101111, 0b111101111001111,
    };
    if (digit < 0 || digit > 9) return;
    const uint16_t g = kGlyphs[digit];
    for (int row = 0; row < 5; ++row) {
        for (int colIdx = 0; colIdx < 3; ++colIdx) {
            const int bit = (4 - row) * 3 + (2 - colIdx);
            if (g & (1u << bit)) {
                c.fillRect({x + colIdx * s, y + row * s, s, s}, col);
            }
        }
    }
}

void drawUsesBadge(ui::Canvas& canvas, const ui::Fonts* fonts, int x, int y, int tilePx, int usesLeft, uint8_t alpha) {
    if (usesLeft < 0 || alpha == 0) return;
    const std::string txt = std::to_string(usesLeft);
    const int radius = std::max(7, tilePx / 4);
    const int boxW = std::max(radius * 2, static_cast<int>(txt.size()) * std::max(6, tilePx / 5) + 8);
    const int boxH = radius * 2;
    const int bx = x + tilePx - boxW - std::max(1, tilePx / 16);
    const int by = y + std::max(1, tilePx / 16);

    const ui::Color bg = applyAlpha(usesLeft > 0 ? ui::rgba(15, 23, 42, 230) : ui::rgba(127, 29, 29, 230), alpha);
    const ui::Color rim = applyAlpha(usesLeft > 0 ? ui::rgba(250, 204, 21, 235) : ui::rgba(248, 113, 113, 235), alpha);
    const ui::Color fg = applyAlpha(ui::rgba(255, 255, 255), alpha);

    canvas.fillRect({bx, by, boxW, boxH}, bg, boxH / 2);
    canvas.strokeRect({bx, by, boxW, boxH}, rim, std::max(1, tilePx / 28), boxH / 2);

    if (fonts && fonts->bold.loaded()) {
        const int px = std::clamp(tilePx / 4, 10, 22);
        const int tw = fonts->bold.measure(txt, px);
        const int tx = bx + (boxW - tw) / 2;
        const int ty = fonts->bold.centeredY(by, boxH, px);
        fonts->bold.draw(canvas, txt, tx, ty, px, fg);
    } else {
        const int ds = std::max(1, boxH / 8);
        const int totalW = static_cast<int>(txt.size()) * 4 * ds - ds;
        int dx = bx + (boxW - totalW) / 2;
        const int dy = by + (boxH - 5 * ds) / 2;
        for (char ch : txt) {
            if (ch >= '0' && ch <= '9') {
                drawMiniDigit(canvas, dx, dy, ds, ch - '0', fg);
            }
            dx += 4 * ds;
        }
    }
}

void drawDrinkSixPack(ui::Canvas& canvas,
                      const ui::Fonts* fonts,
                      const ui::Image& spr,
                      const FurnitureSpec* spec,
                      int drawCx,
                      int drawBotY,
                      int tilePx,
                      int usesLeft,
                      bool onSurface,
                      uint8_t alpha) {
    const int count = (usesLeft < 0) ? 6 : std::clamp(usesLeft, 0, 6);
    const bool isJuice = (spr.w * 100) / std::max(1, spr.h) >= 66; // 35x48 juice boxes vs 31x52 cans

    // Compact 3x2 six-pack carrier footprint (~1.18 * tilePx wide) matching drink_pack scale
    const int packW = std::max(18, static_cast<int>(std::round(1.18f * tilePx)));
    const int sideWall = std::max(2, static_cast<int>(std::round(0.05f * tilePx)));
    const int frontLipH = std::max(4, static_cast<int>(std::round(0.14f * tilePx)));
    const int rowStepY = std::max(5, static_cast<int>(std::round(0.22f * tilePx)));
    const int trayBackPad = std::max(3, static_cast<int>(std::round(0.11f * tilePx)));
    const int border = std::max(1, tilePx / 44);

    // Individual drink dimensions inside the 3x2 tray
    const float drinkWF = isJuice ? 0.37f : 0.34f;
    const int drinkW = std::max(6, static_cast<int>(std::round(drinkWF * tilePx)));
    const int drinkH = std::max(8, (drinkW * spr.h) / std::max(1, spr.w));
    const int colStep = std::max(drinkW - 1, static_cast<int>(std::round(0.35f * tilePx)));

    const int trayLeft = drawCx - packW / 2;
    const int trayBot = drawBotY;
    const int frontRowBotY = trayBot - std::max(2, static_cast<int>(std::round(0.07f * tilePx)));
    const int backRowBotY = frontRowBotY - rowStepY;
    const int trayTop = backRowBotY - trayBackPad;
    const int trayH = std::max(8, trayBot - trayTop);
    const int rad = std::max(2, tilePx / 18);

    // 1. Subtle contact shadow under the cardboard tray
    drawEllipticalShadow(canvas,
                         static_cast<float>(drawCx),
                         static_cast<float>(trayBot - 1),
                         packW * (onSurface ? 0.46f : 0.50f),
                         std::max(3.0f, tilePx * (onSurface ? 0.11f : 0.14f)),
                         static_cast<uint8_t>((static_cast<int>(alpha) * (onSurface ? 150 : 210)) / 255));

    // Kraft cardboard carrier palette matching Loft's drink_pack aesthetic
    const ui::Color colOutline = applyAlpha(ui::rgba(28, 20, 16), alpha);
    const ui::Color colWallOuter = applyAlpha(ui::rgba(148, 108, 74), alpha);
    const ui::Color colWallHi = applyAlpha(ui::rgba(182, 138, 98), alpha);
    const ui::Color colWallShadow = applyAlpha(ui::rgba(104, 73, 49), alpha);
    const ui::Color colBed = applyAlpha(ui::rgba(74, 52, 36), alpha);
    const ui::Color colSlot = applyAlpha(ui::rgba(46, 32, 23), alpha);
    const ui::Color colDivider = applyAlpha(ui::rgba(128, 92, 62), alpha);

    // 2. Cardboard tray outer shell + recessed dark interior floor
    canvas.fillRect({trayLeft, trayTop, packW, trayH}, colWallOuter, rad);
    canvas.strokeRect({trayLeft, trayTop, packW, trayH}, colOutline, border, rad);
    canvas.fillRect({trayLeft + border, trayTop + border, std::max(1, packW - border * 2), std::max(1, border)},
                    colWallHi, 0);

    const int innerX = trayLeft + sideWall;
    const int innerY = trayTop + std::max(2, border + 1);
    const int innerW = std::max(4, packW - sideWall * 2);
    const int innerH = std::max(4, trayH - frontLipH - std::max(2, border + 1));
    canvas.fillRect({innerX, innerY, innerW, innerH}, colBed, std::max(1, rad - 1));

    // 6 recessed slot wells (3x2) + subtle vertical cardboard dividers so empty pockets clearly show
    const int slotW = std::max(4, (drinkW * 78) / 100);
    const int slotH = std::max(3, static_cast<int>(std::round(0.11f * tilePx)));
    for (int row = 0; row < 2; ++row) {
        const int rowBot = (row == 0) ? backRowBotY : frontRowBotY;
        for (int col = 0; col < 3; ++col) {
            const int sx = drawCx + (col - 1) * colStep - slotW / 2;
            const int sy = rowBot - slotH;
            canvas.fillRect({sx, sy, slotW, slotH}, colSlot, std::max(1, slotH / 2));
        }
    }
    const int vDivW = std::max(1, tilePx / 32);
    for (int d = -1; d <= 1; d += 2) {
        const int vx = drawCx + (d * colStep) / 2 - vDivW / 2;
        canvas.fillRect({vx, innerY, vDivW, innerH}, colDivider, 0);
    }

    // 3. Back row drinks (slots 0, 1, 2: left -> center -> right)
    for (int col = 0; col < 3; ++col) {
        if (col >= count) continue;
        const int dx = drawCx + (col - 1) * colStep - drinkW / 2;
        const int dy = backRowBotY - drinkH;
        drawScaledImage(canvas, spr, {dx, dy, drinkW, drinkH}, alpha, false);
    }

    // Thin cardboard middle divider between back and front rows
    const int divH = std::max(2, tilePx / 24);
    const int divY = backRowBotY - divH / 2 + 1;
    canvas.fillRect({innerX, divY, innerW, divH}, colDivider, 0);
    canvas.fillRect({innerX, divY, innerW, 1}, colWallHi, 0);

    // 4. Front row drinks (slots 3, 4, 5: removed 5 -> 4 -> 3 -> 2 -> 1 -> 0 as consumed)
    for (int col = 0; col < 3; ++col) {
        if (3 + col >= count) continue;
        const int dx = drawCx + (col - 1) * colStep - drinkW / 2;
        const int dy = frontRowBotY - drinkH;
        drawScaledImage(canvas, spr, {dx, dy, drinkW, drinkH}, alpha, false);
    }

    // 5. Low cardboard front lip cradling front-row bases + flavor color accent bar
    const int lipY = trayBot - frontLipH;
    canvas.fillRect({trayLeft, lipY, packW, frontLipH}, colWallOuter, std::max(1, rad - 1));
    canvas.fillRect({trayLeft + border, lipY + border, std::max(1, packW - border * 2), std::max(1, border)},
                    colWallHi, 0);
    canvas.fillRect({trayLeft + border, trayBot - border - std::max(1, frontLipH / 4),
                     std::max(1, packW - border * 2), std::max(1, frontLipH / 4)},
                    colWallShadow, 0);
    if (spec && spec->consumable.color != 0 && frontLipH >= 5) {
        const int stripeW = std::max(6, (packW * 44) / 100);
        const int stripeH = std::max(2, frontLipH / 3);
        const int stripeX = drawCx - stripeW / 2;
        const int stripeY = lipY + (frontLipH - stripeH) / 2;
        canvas.fillRect({stripeX, stripeY, stripeW, stripeH},
                        applyAlpha(spec->consumable.color, alpha), std::max(1, stripeH / 2));
    }
    canvas.strokeRect({trayLeft, lipY, packW, frontLipH}, colOutline, border, std::max(1, rad - 1));

    // 6. Compact remaining-uses badge (6..1) floating at top-right without obscuring the drinks
    if (spec && spec->consumable.enabled && usesLeft >= 0) {
        const int packTop = backRowBotY - drinkH;
        const int badgeScale = std::max(22, (tilePx * 54) / 100);
        drawUsesBadge(canvas, fonts,
                      trayLeft + packW - badgeScale + tilePx / 8,
                      packTop - tilePx / 6,
                      badgeScale, usesLeft, alpha);
    }
}

void drawWindowDecorOverlay(ui::Canvas& canvas,
                            ui::Rect winRect,
                            const RoomStyle& style,
                            float nowSeconds,
                            uint8_t alpha,
                            bool closed = false) {
    if (winRect.w <= 0 || winRect.h <= 0 || alpha == 0) return;
    const std::string& dec = style.windowDecor;

    if (dec == "curtains") {
        const ui::Color cc = style.curtainColor | 0xFF000000u;
        const ui::Color ccHi = applyAlpha(shiftColor(cc, +30, +30, +32), alpha);
        const ui::Color ccMid = applyAlpha(cc, alpha);
        const ui::Color ccDark = applyAlpha(shiftColor(cc, -34, -32, -30), alpha);
        const ui::Color ccDeep = applyAlpha(shiftColor(cc, -58, -54, -50), alpha);
        const ui::Color ink = applyAlpha(ui::rgba(18, 22, 34), alpha);
        const ui::Color rod = applyAlpha(ui::rgba(196, 156, 96), alpha);
        const ui::Color rodHi = applyAlpha(ui::rgba(238, 208, 146), alpha);
        const ui::Color rodDark = applyAlpha(ui::rgba(108, 78, 42), alpha);

        const int rodH = std::max(3, winRect.h / 26);
        const int rodX = winRect.x - 6;
        const int rodW = winRect.w + 12;
        const int rodY = winRect.y - rodH;

        if (closed) {
            // Closed curtains: rich 8-pleat full fabric drape covering the entire window glass
            const int drapeX = winRect.x - 2;
            const int drapeW = winRect.w + 4;
            const int drapeY = winRect.y;
            const int drapeH = winRect.h + 2;
            canvas.fillRect({drapeX, drapeY, drapeW, drapeH}, ccMid, 2);

            const int pleats = 8;
            for (int p = 0; p < pleats; ++p) {
                const int px0 = drapeX + (p * drapeW) / pleats;
                const int px1 = drapeX + ((p + 1) * drapeW) / pleats;
                const int pw = std::max(2, px1 - px0);
                const int wHi = std::max(1, pw / 3);
                const int wSh = std::max(1, pw / 3);
                canvas.fillRect({px0, drapeY + 1, wHi, std::max(1, drapeH - 2)}, ccHi);
                canvas.fillRect({px1 - wSh, drapeY + 1, wSh, std::max(1, drapeH - 2)}, ccDark);
                canvas.fillRect({px1 - 1, drapeY + 1, 1, std::max(1, drapeH - 2)}, ccDeep);
                // Brass ring on rod for each pleat
                canvas.fillRect({px0 + pw / 2 - 1, rodY - 1, 2, rodH + 2}, rodHi);
            }
            // Center meeting seam between left and right curtain panels + bottom hem stitch
            const int midX = drapeX + drapeW / 2;
            canvas.fillRect({midX - 1, drapeY, 2, drapeH}, ink);
            canvas.fillRect({drapeX + 1, drapeY + drapeH - 3, std::max(1, drapeW - 2), 1}, ccHi);
            canvas.strokeRect({drapeX, drapeY, drapeW, drapeH}, ink, 1, 2);
        } else {
            // Open curtains: sculpted pleated side drapes gathered with golden tiebacks
            const int cw = std::max(9, (winRect.w * 19) / 100);
            const int ch = winRect.h + 2;
            const int tieY = winRect.y + (ch * 60) / 100;
            const int tieH = std::max(3, rodH);

            auto drawOpenSide = [&](int sx, bool isLeft) {
                const int topH = tieY - winRect.y;
                const int botH = (winRect.y + ch) - (tieY + tieH);
                const int cinchShift = isLeft ? -1 : +1;
                // Upper drape above tieback
                canvas.fillRect({sx, winRect.y, cw, topH}, ccMid, 2);
                const int pStep = std::max(2, cw / 3);
                canvas.fillRect({sx + 1, winRect.y + 1, std::max(1, pStep - 1), std::max(1, topH - 1)}, ccHi);
                canvas.fillRect({sx + pStep, winRect.y + 1, 1, std::max(1, topH - 1)}, ccDeep);
                canvas.fillRect({sx + cw - pStep, winRect.y + 1, std::max(1, pStep - 1), std::max(1, topH - 1)}, ccDark);
                canvas.strokeRect({sx, winRect.y, cw, topH}, ink, 1, 2);

                // Flared lower skirt below tieback
                if (botH > 2) {
                    const int bx = sx + cinchShift;
                    canvas.fillRect({bx, tieY + tieH, cw, botH}, ccMid, 2);
                    canvas.fillRect({bx + 1, tieY + tieH, std::max(1, pStep - 1), std::max(1, botH - 1)}, ccHi);
                    canvas.fillRect({bx + pStep, tieY + tieH, 1, std::max(1, botH - 1)}, ccDeep);
                    canvas.fillRect({bx + cw - pStep, tieY + tieH, std::max(1, pStep - 1), std::max(1, botH - 1)}, ccDark);
                    canvas.strokeRect({bx, tieY + tieH, cw, botH}, ink, 1, 2);
                }

                // Golden tieback band
                const int tx = sx + cinchShift - 1;
                canvas.fillRect({tx, tieY, cw + 2, tieH}, rod, 1);
                canvas.fillRect({tx + 1, tieY, std::max(1, cw), 1}, rodHi);
                canvas.strokeRect({tx, tieY, cw + 2, tieH}, rodDark, 1, 1);

                // Top rod rings
                canvas.fillRect({sx + cw / 4, rodY - 1, 2, rodH + 2}, rodHi);
                canvas.fillRect({sx + (cw * 3) / 4, rodY - 1, 2, rodH + 2}, rodHi);
            };
            drawOpenSide(winRect.x - 3, true);
            drawOpenSide(winRect.x + winRect.w - cw + 3, false);
        }

        // Curtain rod & end finials drawn cleanly across top
        canvas.fillRect({rodX, rodY, rodW, rodH}, rod, 1);
        canvas.fillRect({rodX + 1, rodY, std::max(1, rodW - 2), 1}, rodHi);
        canvas.fillRect({rodX + 1, rodY + rodH - 1, std::max(1, rodW - 2), 1}, rodDark);
        const int finSz = rodH + 2;
        canvas.fillRect({rodX - 2, rodY - 1, finSz, finSz}, rodHi, 2);
        canvas.strokeRect({rodX - 2, rodY - 1, finSz, finSz}, rodDark, 1, 2);
        canvas.fillRect({rodX + rodW - finSz + 2, rodY - 1, finSz, finSz}, rodHi, 2);
        canvas.strokeRect({rodX + rodW - finSz + 2, rodY - 1, finSz, finSz}, rodDark, 1, 2);
    } else if (dec == "blinds") {
        // Blend user's curtainColor subtly with crisp venetian slat tone so color customization works on blinds too!
        const ui::Color tint = style.curtainColor | 0xFF000000u;
        const uint8_t br = static_cast<uint8_t>((static_cast<int>(rOf(tint)) * 2 + 215 * 3) / 5);
        const uint8_t bg = static_cast<uint8_t>((static_cast<int>(gOf(tint)) * 2 + 222 * 3) / 5);
        const uint8_t bb = static_cast<uint8_t>((static_cast<int>(bOf(tint)) * 2 + 232 * 3) / 5);
        const ui::Color slatBase = applyAlpha(ui::rgba(br, bg, bb, 245), alpha);
        const ui::Color slatHi = applyAlpha(shiftColor(ui::rgba(br, bg, bb), +22, +22, +22), alpha);
        const ui::Color slatShade = applyAlpha(shiftColor(ui::rgba(br, bg, bb), -58, -56, -52), alpha);
        const ui::Color headCol = applyAlpha(shiftColor(ui::rgba(br, bg, bb), -26, -24, -22), alpha);
        const ui::Color ink = applyAlpha(ui::rgba(18, 24, 36, 235), alpha);
        const ui::Color tapeCol = applyAlpha(ui::rgba(241, 245, 249, 175), alpha);

        const int padX = std::max(3, winRect.w / 24);
        const int innerX = winRect.x + padX;
        const int innerW = std::max(8, winRect.w - 2 * padX);
        const int innerH = std::max(8, winRect.h - 2 * padX);
        const int headH = std::max(4, winRect.h / 15);
        const int step = std::max(4, winRect.h / 16);
        const int slatH = std::max(2, step - 1);

        if (closed) {
            // Closed venetian blinds: opaque dark backing + full-height horizontal slats + ladder tapes
            canvas.fillRect({innerX, winRect.y + padX, innerW, innerH}, applyAlpha(ui::rgba(20, 26, 40, 244), alpha));
            const int botLimit = winRect.y + padX + innerH - 2;
            for (int sy = winRect.y + headH + 1; sy + 2 <= botLimit; sy += step) {
                const int curH = std::min(slatH, botLimit - sy);
                canvas.fillRect({innerX, sy, innerW, curH}, slatBase);
                canvas.fillRect({innerX, sy, innerW, 1}, slatHi);
                canvas.fillRect({innerX, sy + curH - 1, innerW, 1}, slatShade);
            }
            // Vertical ladder tapes & bottom rail
            const int tapeL = innerX + (innerW * 20) / 100;
            const int tapeR = innerX + (innerW * 80) / 100;
            canvas.fillRect({tapeL, winRect.y + headH, std::max(1, innerW / 42), botLimit - (winRect.y + headH)}, tapeCol);
            canvas.fillRect({tapeR, winRect.y + headH, std::max(1, innerW / 42), botLimit - (winRect.y + headH)}, tapeCol);
            canvas.fillRect({innerX, botLimit - 2, innerW, 3}, headCol);
        } else {
            // Open venetian blinds: compact gathered stack at top leaving night skyline clear
            const int stackCount = 3;
            const int openStep = std::max(2, step / 2 + 1);
            for (int i = 0; i < stackCount; ++i) {
                const int sy = winRect.y + headH + i * openStep;
                canvas.fillRect({innerX, sy, innerW, std::max(2, openStep - 1)}, slatBase);
                canvas.fillRect({innerX, sy, innerW, 1}, slatHi);
                canvas.fillRect({innerX, sy + std::max(1, openStep - 1), innerW, 1}, slatShade);
            }
        }

        // Top valance headrail + right-side pull cord & tassel
        canvas.fillRect({innerX - 1, winRect.y, innerW + 2, headH}, headCol, 1);
        canvas.fillRect({innerX, winRect.y + 1, innerW, 1}, slatHi);
        canvas.strokeRect({innerX - 1, winRect.y, innerW + 2, headH}, ink, 1, 1);

        const int cordX = innerX + innerW - std::max(4, innerW / 14);
        const int cordLen = closed ? (winRect.h * 68) / 100 : (winRect.h * 40) / 100;
        canvas.fillRect({cordX, winRect.y + headH, 1, cordLen}, tapeCol);
        canvas.fillRect({cordX - 1, winRect.y + headH + cordLen, 3, 4}, applyAlpha(ui::rgba(218, 175, 108), alpha), 1);
    } else if (dec == "fairy") {
        const ui::Color wire = applyAlpha(ui::rgba(24, 30, 44, 210), alpha);
        const float xL = static_cast<float>(winRect.x + 4);
        const float xM = static_cast<float>(winRect.x + winRect.w / 2);
        const float xR = static_cast<float>(winRect.x + winRect.w - 4);
        const float yT = static_cast<float>(winRect.y + 6);
        const float yDip = static_cast<float>(winRect.y + std::max(12, winRect.h / 8));
        canvas.line(xL, yT, xM, yDip, 1.5f, wire);
        canvas.line(xM, yDip, xR, yT, 1.5f, wire);

        static constexpr std::array<ui::Color, 4> kBulbs = {
            ui::rgba(253, 224, 71),
            ui::rgba(251, 146, 60),
            ui::rgba(125, 211, 252),
            ui::rgba(249, 168, 212),
        };
        const float bulbR = std::max(2.0f, static_cast<float>(winRect.w) / 60.0f);
        for (int i = 0; i <= 10; ++i) {
            const float t = static_cast<float>(i) / 10.0f;
            const float bx = xL + t * (xR - xL);
            const float by = yT + std::sin(t * 3.14159f) * (yDip - yT);
            const float pulse = 0.6f + 0.4f * std::sin(nowSeconds * 3.0f + static_cast<float>(i) * 1.1f);
            const ui::Color bc = kBulbs[static_cast<size_t>(i % 4)];
            canvas.fillCircle(bx, by, bulbR * 2.1f, applyAlpha(ui::withAlpha(bc, static_cast<uint8_t>(95 * pulse)), alpha));
            canvas.fillCircle(bx, by, bulbR, applyAlpha(shiftColor(bc, 28, 28, 28), alpha));
        }
    }
}

void drawCityWindowBackdrop(ui::Canvas& canvas, ui::Rect hole, float nowSeconds, uint8_t alpha) {
    if (hole.w <= 4 || hole.h <= 4 || alpha == 0) return;
    ClipGuard clip(canvas, hole);

    // Midnight city sky gradient
    canvas.gradientV(hole,
                     applyAlpha(ui::rgba(14, 23, 48), alpha),
                     applyAlpha(ui::rgba(31, 49, 86), alpha));

    // Subtle twinkling stars
    static constexpr std::array<std::pair<float, float>, 6> kStars = {{
        {0.14f, 0.16f}, {0.31f, 0.10f}, {0.48f, 0.20f},
        {0.66f, 0.12f}, {0.82f, 0.19f}, {0.91f, 0.09f},
    }};
    for (size_t i = 0; i < kStars.size(); ++i) {
        const float twinkle = 0.45f + 0.55f * (0.5f + 0.5f * std::sin(nowSeconds * 2.1f + static_cast<float>(i) * 1.9f));
        const int sx = hole.x + static_cast<int>(kStars[i].first * hole.w);
        const int sy = hole.y + static_cast<int>(kStars[i].second * hole.h);
        canvas.fillRect({sx, sy, 2, 2}, applyAlpha(ui::rgba(226, 232, 240, static_cast<uint8_t>(185 * twinkle)), alpha));
    }

    // Skyline towers matching v9 proportions + animated lit windows
    struct Tower {
        float xFrac;
        float wFrac;
        float hFrac;
        ui::Color body;
        int winCols;
    };
    static constexpr std::array<Tower, 6> kTowers = {{
        {0.03f, 0.17f, 0.56f, ui::rgba(22, 30, 51), 2},
        {0.19f, 0.16f, 0.69f, ui::rgba(16, 22, 40), 2},
        {0.34f, 0.19f, 0.78f, ui::rgba(23, 32, 56), 2},
        {0.52f, 0.18f, 0.54f, ui::rgba(18, 25, 44), 2},
        {0.69f, 0.15f, 0.65f, ui::rgba(24, 34, 58), 1},
        {0.83f, 0.15f, 0.49f, ui::rgba(16, 22, 40), 2},
    }};
    static constexpr std::array<ui::Color, 4> kWinPalette = {
        ui::rgba(253, 224, 71),
        ui::rgba(251, 146, 60),
        ui::rgba(244, 114, 182),
        ui::rgba(56, 189, 248),
    };

    const int tickPhase = static_cast<int>(std::floor(nowSeconds * 0.45f));
    for (size_t tIdx = 0; tIdx < kTowers.size(); ++tIdx) {
        const Tower& tw = kTowers[tIdx];
        const int tx = hole.x + static_cast<int>(tw.xFrac * hole.w);
        const int w = std::max(6, static_cast<int>(tw.wFrac * hole.w));
        const int h = std::max(8, static_cast<int>(tw.hFrac * hole.h));
        const int ty = hole.y + hole.h - h;

        canvas.fillRect({tx, ty, w, h}, applyAlpha(tw.body, alpha));
        canvas.fillRect({tx, ty, w, 1}, applyAlpha(shiftColor(tw.body, +18, +20, +28), alpha));

        const int cellW = std::max(2, w / (tw.winCols * 2 + 2));
        const int cellH = std::max(2, hole.h / 24);
        const int stepY = std::max(cellH + 3, hole.h / 13);
        const int padX = std::max(2, (w - tw.winCols * cellW - (tw.winCols - 1) * std::max(2, cellW / 2)) / 2);

        for (int wy = ty + 5, rowIdx = 0; wy + cellH < hole.y + hole.h - 3; wy += stepY, ++rowIdx) {
            for (int colIdx = 0; colIdx < tw.winCols; ++colIdx) {
                const uint32_t hVal = tileHash(static_cast<int>(tIdx * 11u + colIdx), rowIdx, 509u);
                // Keep ~70% windows glowing; gently flip ~1 window per few seconds for life
                if ((hVal % 7u) == 0u) continue;
                const bool blink = ((tickPhase + static_cast<int>(hVal % 23u)) % 19) == 0 && (hVal & 1u);
                if (blink) continue;
                const ui::Color wc = kWinPalette[(hVal >> 3) % kWinPalette.size()];
                const int wx = tx + padX + colIdx * (cellW + std::max(2, cellW / 2));
                canvas.fillRect({wx, wy, cellW, cellH}, applyAlpha(wc, alpha));
            }
        }
    }

    // Subtle crisp glass sheen diagonal glints
    const ui::Color sheen = applyAlpha(ui::rgba(186, 230, 253, 85), alpha);
    const int dLen = std::max(6, hole.w / 14);
    canvas.line(static_cast<float>(hole.x + hole.w * 0.16f),
                static_cast<float>(hole.y + hole.h * 0.12f),
                static_cast<float>(hole.x + hole.w * 0.16f + dLen),
                static_cast<float>(hole.y + hole.h * 0.12f + dLen * 0.8f), 1.5f, sheen);
    canvas.line(static_cast<float>(hole.x + hole.w * 0.78f),
                static_cast<float>(hole.y + hole.h * 0.18f),
                static_cast<float>(hole.x + hole.w * 0.78f + dLen * 0.8f),
                static_cast<float>(hole.y + hole.h * 0.18f + dLen * 0.7f), 1.5f, sheen);
}

ui::Rect windowGlassBounds(ui::Rect frame, const ui::Image& sprite, bool rain) {
    const int side = rain ? 11 : 8;
    const int top = rain ? 8 : 9;
    const int bottom = rain ? 17 : 10;
    const int left = frame.w * side / sprite.w;
    const int upper = frame.h * top / sprite.h;
    return {frame.x + left, frame.y + upper, frame.w - 2 * left,
            frame.h - upper - frame.h * bottom / sprite.h};
}

void drawRainWindowBackdrop(ui::Canvas& canvas, ui::Rect hole, float nowSeconds, uint8_t alpha) {
    if (hole.w <= 4 || hole.h <= 4 || alpha == 0) return;
    ClipGuard clip(canvas, hole);

    // Lo-Fi violet twilight sky gradient
    const int topH = (hole.h * 58) / 100;
    canvas.gradientV({hole.x, hole.y, hole.w, topH},
                     applyAlpha(ui::rgba(28, 16, 54), alpha),
                     applyAlpha(ui::rgba(92, 42, 110), alpha));
    canvas.gradientV({hole.x, hole.y + topH, hole.w, hole.h - topH},
                     applyAlpha(ui::rgba(92, 42, 110), alpha),
                     applyAlpha(ui::rgba(148, 66, 118), alpha));

    // Soft dusk moon orb
    const float moonPulse = 0.85f + 0.15f * std::sin(nowSeconds * 1.3f);
    canvas.fillCircle(hole.x + hole.w * 0.72f, hole.y + hole.h * 0.26f,
                      std::max(5.0f, hole.w * 0.10f),
                      applyAlpha(ui::rgba(245, 208, 254, static_cast<uint8_t>(55 * moonPulse)), alpha));
    canvas.fillCircle(hole.x + hole.w * 0.72f, hole.y + hole.h * 0.26f,
                      std::max(3.0f, hole.w * 0.055f),
                      applyAlpha(ui::rgba(253, 230, 138, 210), alpha));

    // Distant twilight buildings with warm magenta/violet lights
    static constexpr std::array<std::pair<float, float>, 5> kDuskSil = {{
        {0.02f, 0.36f}, {0.22f, 0.44f}, {0.43f, 0.38f}, {0.63f, 0.46f}, {0.81f, 0.34f}
    }};
    for (size_t i = 0; i < kDuskSil.size(); ++i) {
        const int bx = hole.x + static_cast<int>(kDuskSil[i].first * hole.w);
        const int bw = std::max(8, hole.w / 4);
        const int bh = std::max(10, static_cast<int>(kDuskSil[i].second * hole.h));
        const int by = hole.y + hole.h - bh;
        canvas.fillRect({bx, by, bw, bh}, applyAlpha(ui::rgba(22, 14, 38), alpha));
        const int wy = by + std::max(4, bh / 5);
        canvas.fillRect({bx + bw / 4, wy, 2, 3}, applyAlpha(ui::rgba(244, 114, 182, 200), alpha));
        canvas.fillRect({bx + (bw * 2) / 3, wy + 5, 2, 3}, applyAlpha(ui::rgba(253, 224, 71, 190), alpha));
    }

    // Animated diagonal raindrops driven continuously by nowSeconds
    const float dropLen = std::max(5.0f, static_cast<float>(hole.h) / 14.0f);
    for (int i = 0; i < 24; ++i) {
        const uint32_t h = tileHash(i, 7, 913u);
        const float speed = 0.65f + 0.55f * (static_cast<float>(h % 11u) / 10.0f);
        const float seed = static_cast<float>((h >> 4) % 100u) * 0.01f;
        const float prog = std::fmod(nowSeconds * speed + seed, 1.0f);
        const float startXFrac = static_cast<float>((h >> 11) % 97u) / 97.0f;
        float rx = static_cast<float>(hole.x) + std::fmod(startXFrac + 1.0f - prog * 0.14f, 1.0f) * static_cast<float>(hole.w);
        float ry = static_cast<float>(hole.y) - dropLen + prog * (static_cast<float>(hole.h) + dropLen * 2.0f);
        const ui::Color rc = (i & 1) ? ui::rgba(196, 181, 253, 190) : ui::rgba(147, 197, 253, 180);
        canvas.line(rx, ry, rx - dropLen * 0.28f, ry + dropLen, 1.3f, applyAlpha(rc, alpha));
    }
}

void drawTvWallScreenOverlay(ui::Canvas& canvas, const std::string& catalogId, ui::Rect dst, float nowSeconds, uint8_t alpha,
                             const ui::Image* frame = nullptr, const ObjectAppearance* look = nullptr) {
    if (dst.w <= 16 || dst.h <= 12 || alpha == 0) return;
    const auto* spec = findFurnitureSpec(catalogId);
    // Per-model inner screen ratios matching our 3 pixel-perfect TV masters
    int bx0 = (dst.w * 5) / 320;
    int by0 = (dst.h * 5) / 194;
    int bw  = std::max(8, (dst.w * 310) / 320);
    int bh  = std::max(6, (dst.h * 182) / 194);
    if (spec && spec->behavior.model == TvModel::Cinema) {
        // Stop cleanly above the integrated soundbar (screen is 10..310 x 10..182 in 320x222)
        bx0 = (dst.w * 10) / 320;
        by0 = (dst.h * 10) / 222;
        bw  = std::max(8, (dst.w * 300) / 320);
        bh  = std::max(6, (dst.h * 172) / 222);
    } else if (spec && spec->behavior.model == TvModel::Gallery) {
        // Fit cleanly inside the thick mitered gallery frame (17..303 x 17..175 in 320x192)
        bx0 = (dst.w * 17) / 320;
        by0 = (dst.h * 17) / 192;
        bw  = std::max(8, (dst.w * 286) / 320);
        bh  = std::max(6, (dst.h * 158) / 192);
    }
    const ui::Rect bezel{dst.x + bx0, dst.y + by0, bw, bh};
    if (frame && frame->w > 0 && frame->h > 0) {
        canvas.fillRect(bezel, applyAlpha(ui::rgba(5, 8, 9), alpha));
        const int width = std::min(bezel.w, bezel.h * frame->w / frame->h);
        const int height = width * frame->h / frame->w;
        drawScaledImage(canvas, *frame, {bezel.x + (bezel.w - width) / 2,
                                         bezel.y + (bezel.h - height) / 2, width, height}, alpha);
        return;
    }


    const TvEffects tv = look ? look->tv : spec ? spec->tv : TvEffects{};
    nowSeconds *= tv.speed / 100.f;
    canvas.gradientV(bezel,
                     applyAlpha(tv.top, alpha),
                     applyAlpha(tv.bottom, alpha));

    // Gentle animated aurora wave + PSBox equalizer bars (proportional across all scales)
    const int waveY = bezel.y + (bezel.h * 2) / 3;
    const int segs = std::clamp(tv.bars, 1, std::max(1, bezel.w / 2));
    const int segW = std::max(2, bezel.w / segs);
    const int padBar = std::max(1, segW / 6);
    for (int i = 0; tv.equalizer && i < segs; ++i) {
        const float pulse = 0.5f + 0.5f * std::sin(nowSeconds * 2.4f + static_cast<float>(i) * 0.7f);
        const int barH = std::max(2, static_cast<int>(bezel.h * (0.14f + 0.24f * pulse * (tv.amplitude / 100.f))));
        const ui::Color col = (i % 3 == 0) ? ui::withAlpha(tv.bar1, 175)
                            : ((i % 3 == 1) ? ui::withAlpha(tv.bar2, 165) : ui::withAlpha(tv.bar3, 175));
        canvas.fillRect({bezel.x + i * segW + padBar, waveY - barH, std::max(1, segW - padBar * 2), barH},
                        applyAlpha(col, alpha), 1);
    }
    // Cute live system clock (HH:MM) centered below the soundwaves!
    if (tv.clock && bezel.w >= 44 && bezel.h >= 28) {
        std::time_t nowT = std::time(nullptr);
        std::tm localTm{};
#if defined(_WIN32)
        localtime_s(&localTm, &nowT);
#else
        localtime_r(&nowT, &localTm);
#endif
        const int digits[4] = {
            (localTm.tm_hour / 10) % 10,
            localTm.tm_hour % 10,
            (localTm.tm_min / 10) % 10,
            localTm.tm_min % 10
        };
        static constexpr uint8_t kSegMask[10] = {
            0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F
        };
        const int availH = std::max(6, (bezel.y + bezel.h - 2) - (waveY + 2));
        const int dh = std::clamp(availH - 4, 7, 16);
        const int dw = std::max(4, (dh * 55) / 100);
        const int th = std::max(1, dh / 6);
        const int dGap = std::max(2, dw / 2);
        const int colW = std::max(3, dw / 2);
        const int totW = dw * 4 + dGap * 2 + colW + 4;
        const int cx0 = bezel.x + (bezel.w - totW) / 2;
        const int cy0 = waveY + 2 + std::max(0, (availH - dh) / 2);
        const ui::Color clkCol = applyAlpha(ui::rgba(224, 244, 255, 240), alpha);
        const ui::Color clkBg = applyAlpha(ui::rgba(6, 16, 36, 155), alpha);
        canvas.fillRect({cx0 - 4, cy0 - 2, totW + 8, dh + 4}, clkBg, 2);

        auto drawDigit = [&](int dx, int digit) {
            const uint8_t m = kSegMask[std::clamp(digit, 0, 9)];
            const int midY = cy0 + dh / 2;
            if (m & 0x01) canvas.fillRect({dx, cy0, dw, th}, clkCol);                        // top
            if (m & 0x02) canvas.fillRect({dx + dw - th, cy0, th, dh / 2}, clkCol);          // top-right
            if (m & 0x04) canvas.fillRect({dx + dw - th, midY, th, dh - dh / 2}, clkCol);    // bot-right
            if (m & 0x08) canvas.fillRect({dx, cy0 + dh - th, dw, th}, clkCol);              // bottom
            if (m & 0x10) canvas.fillRect({dx, midY, th, dh - dh / 2}, clkCol);              // bot-left
            if (m & 0x20) canvas.fillRect({dx, cy0, th, dh / 2}, clkCol);                    // top-left
            if (m & 0x40) canvas.fillRect({dx, midY - th / 2, dw, th}, clkCol);              // middle
        };
        int curX = cx0;
        drawDigit(curX, digits[0]); curX += dw + dGap;
        drawDigit(curX, digits[1]); curX += dw + 2;
        if ((static_cast<int>(nowSeconds * 2.0f) & 1) == 0) {
            const int dotX = curX + colW / 2 - th / 2;
            canvas.fillRect({dotX, cy0 + dh / 3 - th / 2, th, th}, clkCol);
            canvas.fillRect({dotX, cy0 + (dh * 2) / 3 - th / 2, th, th}, clkCol);
        }
        curX += colW + 2;
        drawDigit(curX, digits[2]); curX += dw + dGap;
        drawDigit(curX, digits[3]);
    }
    if (tv.badge) {
        const int cardW = std::max(8, bezel.w / 3);
        const int cardH = std::max(5, bezel.h / 4);
        canvas.fillRect({bezel.x + (bezel.w - cardW) / 2, bezel.y + bezel.h / 5, cardW, cardH},
                        applyAlpha(ui::rgba(56, 189, 248, 130), alpha), 2);
        canvas.strokeRect({bezel.x + (bezel.w - cardW) / 2, bezel.y + bezel.h / 5, cardW, cardH},
                          applyAlpha(ui::rgba(186, 230, 253, 210), alpha), 1, 2);
    }

    if (tv.strip && tv.stripOpacity > 0) {
        const int glowW = std::max(1, (dst.w * tv.stripWidth) / 100);
        const int glowH = std::max(1, (std::max(2, dst.h / 32) * tv.stripHeight + 50) / 100);
        canvas.fillRect({dst.x + (dst.w - glowW) / 2, dst.y + dst.h + tv.stripOffset, glowW, glowH},
                        applyAlpha(ui::withAlpha(tv.stripColor, tv.stripOpacity), alpha), 1);
    }
    if (tv.led) {
        const int ledSz = std::max(2, bezel.h / 32);
        canvas.fillRect({bezel.x + bezel.w - std::max(6, bezel.w / 18),
                         bezel.y + bezel.h + 1, ledSz + 1, ledSz},
                        applyAlpha(tv.ledColor, alpha));
    }
}

struct RgbTriplet {
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
};

RgbTriplet neonLampRgbColor(float nowSeconds) {
    // Smooth RGB ambient cycle: holds each color cleanly, then crossfades smoothly
    static constexpr RgbTriplet kPalette[] = {
        { 40, 225, 255}, // Electric Cyan
        {245,  60, 210}, // Neon Magenta
        {145,  80, 255}, // Royal Violet
        { 55, 135, 255}, // Cobalt Blue
        { 45, 235, 155}, // Emerald Mint
        {255, 155,  45}, // Warm Amber
    };
    static constexpr int kCount = static_cast<int>(sizeof(kPalette) / sizeof(kPalette[0]));
    static constexpr float kStepSec = 5.0f;  // 3.2s hold + 1.8s smooth fade
    static constexpr float kHoldFrac = 0.64f;

    const float wrapped = std::fmod(std::max(0.0f, nowSeconds), kStepSec * static_cast<float>(kCount));
    const float pos = wrapped / kStepSec;
    const int idx0 = static_cast<int>(std::floor(pos)) % kCount;
    const int idx1 = (idx0 + 1) % kCount;
    const float local = pos - std::floor(pos);
    float t = 0.0f;
    if (local > kHoldFrac) {
        const float u = std::clamp((local - kHoldFrac) / (1.0f - kHoldFrac), 0.0f, 1.0f);
        t = u * u * (3.0f - 2.0f * u);
    }
    auto lerpU8 = [t](uint8_t a, uint8_t b) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(a + (b - a) * t)), 0, 255));
    };
    return {
        lerpU8(kPalette[idx0].r, kPalette[idx1].r),
        lerpU8(kPalette[idx0].g, kPalette[idx1].g),
        lerpU8(kPalette[idx0].b, kPalette[idx1].b)
    };
}

void resolveNeonLampColors(ui::Color fixedColor, float nowSeconds, RgbTriplet& outMain, RgbTriplet& outTop) {
    if (fixedColor == 0) {
        outMain = neonLampRgbColor(nowSeconds);
        outTop = neonLampRgbColor(nowSeconds + 1.25f);
        return;
    }
    outMain = {rOf(fixedColor), gOf(fixedColor), bOf(fixedColor)};
    outTop = {
        static_cast<uint8_t>(std::min(255, static_cast<int>(outMain.r) + 28)),
        static_cast<uint8_t>(std::min(255, static_cast<int>(outMain.g) + 28)),
        static_cast<uint8_t>(std::min(255, static_cast<int>(outMain.b) + 34))
    };
}

void drawNeonLampRgbOverlay(ui::Canvas& canvas, ui::Rect dst, ui::Color fixedColor, float nowSeconds, uint8_t alpha) {
    // Exact frosted diffuser tube bounds inside lamp_neon.png (45x192):
    // x=[0.378..0.600], y=[0.064..0.914]
    const int tx = dst.x + static_cast<int>(std::round(dst.w * 0.378f));
    const int ty = dst.y + static_cast<int>(std::round(dst.h * 0.064f));
    const int tw = std::max(2, static_cast<int>(std::round(dst.w * 0.222f)));
    const int th = std::max(8, static_cast<int>(std::round(dst.h * 0.850f)));

    RgbTriplet col{};
    RgbTriplet topCol{};
    resolveNeonLampColors(fixedColor, nowSeconds, col, topCol);

    // Soft outer colored aura hugging the diffuser tube
    const int haloPadX = std::max(2, tw / 2 + 1);
    const int haloPadY = std::max(2, th / 22);
    canvas.fillRect({tx - haloPadX, ty - haloPadY, tw + haloPadX * 2, th + haloPadY * 2},
                    applyAlpha(ui::rgba(col.r, col.g, col.b, 74), alpha), std::max(2, haloPadX));

    // Luminous vertical diffuser column with smooth subtle gradient
    const int bands = std::min(th, 24);
    for (int i = 0; i < bands; ++i) {
        const int y0 = ty + (i * th) / bands;
        const int y1 = ty + ((i + 1) * th) / bands;
        const int bh = std::max(1, y1 - y0);
        const float v = static_cast<float>(i) / static_cast<float>(std::max(1, bands - 1));
        const float wTop = std::max(0.0f, 1.0f - v * 2.2f) * 0.35f;
        const uint8_t br = static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(col.r * (1.0f - wTop) + topCol.r * wTop)), 0, 255));
        const uint8_t bg = static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(col.g * (1.0f - wTop) + topCol.g * wTop)), 0, 255));
        const uint8_t bb = static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(col.b * (1.0f - wTop) + topCol.b * wTop)), 0, 255));
        canvas.fillRect({tx, y0, tw, bh}, applyAlpha(ui::rgba(br, bg, bb, 228), alpha));
    }

    // Crisp bright incandescent inner diffuser core strip
    const int coreW = std::max(1, tw / 3);
    const int coreX = tx + (tw - coreW) / 2;
    const uint8_t cr = static_cast<uint8_t>(std::min(255, static_cast<int>(col.r) + (255 - col.r) * 2 / 3));
    const uint8_t cg = static_cast<uint8_t>(std::min(255, static_cast<int>(col.g) + (255 - col.g) * 2 / 3));
    const uint8_t cb = static_cast<uint8_t>(std::min(255, static_cast<int>(col.b) + (255 - col.b) * 2 / 3));
    canvas.fillRect({coreX, ty + 1, coreW, std::max(2, th - 2)},
                    applyAlpha(ui::rgba(cr, cg, cb, 242), alpha));
}

// --- Fast Scanline Dynamic Lighting (< 1.5 ms on 1080p) ---------------------

struct LightSource {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 140.0f;
    uint8_t r = 255;
    uint8_t g = 205;
    uint8_t b = 120;
    float intensity = 0.7f;
};

struct LightNode {
    uint16_t mulR = 0;
    uint16_t mulG = 0;
    uint16_t mulB = 0;
    uint16_t addR = 0;
    uint16_t addG = 0;
    uint16_t addB = 0;
};

void applyDynamicLighting(ui::Canvas& canvas,
                          ui::Rect region,
                          const std::vector<LightSource>& lights,
                          bool subtleVignette) {
    const int s = canvas.scaleDiv();
    const float invS = 1.0f / static_cast<float>(s);
    if (s > 1) {
        region = {region.x / s, region.y / s,
                  std::max(0, (region.x + region.w + s - 1) / s - region.x / s),
                  std::max(0, (region.y + region.h + s - 1) / s - region.y / s)};
    }
    const int cw = canvas.bufferWidth();
    const int ch = canvas.bufferHeight();
    const ui::Rect cClip = canvas.clip();
    const int clipX0 = std::max(0, cClip.x / s);
    const int clipY0 = std::max(0, cClip.y / s);
    const int clipX1 = std::min(cw, (cClip.x + cClip.w + s - 1) / s);
    const int clipY1 = std::min(ch, (cClip.y + cClip.h + s - 1) / s);
    const int rx0 = std::max(clipX0, region.x);
    const int ry0 = std::max(clipY0, region.y);
    const int rx1 = std::min(clipX1, region.x + region.w);
    const int ry1 = std::min(clipY1, region.y + region.h);
    const int rw = rx1 - rx0;
    const int rh = ry1 - ry0;
    if (rw <= 0 || rh <= 0) return;

#if defined(XC_TARGET_WEBOS) || defined(__SWITCH__)
    constexpr int kStep = 16;
    constexpr int kStepShift = 4;
    constexpr int kStepMask = 15;
#else
    constexpr int kStep = 8;
    constexpr int kStepShift = 3;
    constexpr int kStepMask = 7;
#endif
    const int gw = (rw + kStep - 1) / kStep + 1;
    const int gh = (rh + kStep - 1) / kStep + 1;

#ifdef XC_LOFT_STUDIO
    static std::vector<LightNode> s_grid;
#else
    thread_local std::vector<LightNode> s_grid;
#endif
    const size_t needed = static_cast<size_t>(gw) * static_cast<size_t>(gh);
    if (s_grid.size() < needed) s_grid.resize(needed);

    // Balanced nocturnal ambient (~20% base visibility) so unlit areas stay atmospheric yet readable (zero pitch-black holes)
    constexpr uint16_t kBaseAmbR = 48;
    constexpr uint16_t kBaseAmbG = 53;
    constexpr uint16_t kBaseAmbB = 70;
    if (subtleVignette) {
        const float halfW = static_cast<float>(rw) * 0.5f;
        const float halfH = static_cast<float>(rh) * 0.5f;
        const float invW2 = 1.0f / std::max(1.0f, halfW * halfW);
        const float invH2 = 1.0f / std::max(1.0f, halfH * halfH);
        for (int gy = 0; gy < gh; ++gy) {
            const float dy = static_cast<float>(gy * kStep) - halfH;
            const float vy = dy * dy * invH2;
            LightNode* row = &s_grid[static_cast<size_t>(gy) * gw];
            for (int gx = 0; gx < gw; ++gx) {
                const float dx = static_cast<float>(gx * kStep) - halfW;
                const float vig = std::clamp(1.0f - 0.16f * (dx * dx * invW2 + vy), 0.78f, 1.0f);
                row[gx] = {static_cast<uint16_t>(kBaseAmbR * vig),
                           static_cast<uint16_t>(kBaseAmbG * vig),
                           static_cast<uint16_t>(kBaseAmbB * vig),
                           0, 0, 0};
            }
        }
    } else {
        for (size_t i = 0; i < needed; ++i) {
            s_grid[i] = {kBaseAmbR, kBaseAmbG, kBaseAmbB, 0, 0, 0};
        }
    }

    auto softAccum = [](uint16_t cur, int delta, int cap) -> uint16_t {
        if (delta <= 0 || cur >= cap) return cur;
        const int next = static_cast<int>(cur) + ((cap - static_cast<int>(cur)) * std::min(delta, cap)) / cap;
        return static_cast<uint16_t>(std::min(cap, next));
    };

    for (const LightSource& ls : lights) {
        const float lsX = ls.x * invS;
        const float lsY = ls.y * invS;
        const float lsRadius = ls.radius * invS;
        if (lsRadius <= 1.0f || ls.intensity <= 0.01f) continue;
        const float invRad2 = 1.0f / (lsRadius * lsRadius);

        const int gx0 = std::max(0, static_cast<int>(std::floor((lsX - lsRadius - rx0) / kStep)));
        const int gy0 = std::max(0, static_cast<int>(std::floor((lsY - lsRadius - ry0) / kStep)));
        const int gx1 = std::min(gw - 1, static_cast<int>(std::ceil((lsX + lsRadius - rx0) / kStep)));
        const int gy1 = std::min(gh - 1, static_cast<int>(std::ceil((lsY + lsRadius - ry0) / kStep)));
        if (gx0 > gx1 || gy0 > gy1) continue;

        const float nr = static_cast<float>(ls.r) / 255.0f;
        const float ng = static_cast<float>(ls.g) / 255.0f;
        const float nb = static_cast<float>(ls.b) / 255.0f;
        const float maxC = std::max({nr, ng, nb});
        const float minC = std::min({nr, ng, nb});
        const float sat = (maxC > 0.01f) ? ((maxC - minC) / maxC) : 0.0f;
        // Soft-knee chromatic lighting: preserves warm/RGB hue on pure white walls (zero #FFFFFF blowout) AND crisp contrast on wood!
        const float chroma = std::clamp((sat - 0.20f) / 0.52f, 0.0f, 1.0f);
        const float whiteBase = 0.14f * (1.0f - chroma) + 0.03f * chroma;
        const float colorMul = 0.86f * (1.0f - chroma) + 0.97f * chroma;
        const float boost = 224.0f * std::min(1.12f, 0.48f + ls.intensity * 0.62f);

        const float tR = (whiteBase + colorMul * nr) * boost;
        const float tG = (whiteBase + colorMul * ng) * boost;
        const float tB = (whiteBase + colorMul * nb) * boost;

        // Purely chromatic bounce (subtracts neutral grey floor) so overlapping lights NEVER create milky wash over dark surfaces!
        const float addPower = (36.0f * (1.0f - chroma) + 96.0f * chroma) * std::min(1.18f, 0.35f + ls.intensity * 0.82f);
        const float chromFloor = minC * 0.65f;
        const float gR = std::max(0.0f, nr - chromFloor) * addPower;
        const float gG = std::max(0.0f, ng - chromFloor) * addPower;
        const float gB = std::max(0.0f, nb - chromFloor) * addPower;

        for (int gy = gy0; gy <= gy1; ++gy) {
            const float py = static_cast<float>(ry0 + gy * kStep) - lsY;
            const float py2 = py * py;
            LightNode* row = &s_grid[static_cast<size_t>(gy) * gw];
            for (int gx = gx0; gx <= gx1; ++gx) {
                const float px = static_cast<float>(rx0 + gx * kStep) - lsX;
                const float nd2 = (px * px + py2) * invRad2;
                if (nd2 >= 1.0f) continue;
                const float oneMinus = 1.0f - nd2;
                const float falloff = oneMinus * (0.38f + 0.62f * oneMinus);

                LightNode& n = row[gx];
                n.mulR = softAccum(n.mulR, static_cast<int>(tR * falloff), 226);
                n.mulG = softAccum(n.mulG, static_cast<int>(tG * falloff), 226);
                n.mulB = softAccum(n.mulB, static_cast<int>(tB * falloff), 226);

                const float tintFalloff = falloff * (0.50f + 0.50f * oneMinus);
                n.addR = softAccum(n.addR, static_cast<int>(gR * tintFalloff), 108);
                n.addG = softAccum(n.addG, static_cast<int>(gG * tintFalloff), 108);
                n.addB = softAccum(n.addB, static_cast<int>(gB * tintFalloff), 108);
            }
        }
    }

    // Cancel any residual neutral grey accumulation where warm + cool lights overlap (zero milky fog!)
    for (size_t i = 0; i < needed; ++i) {
        LightNode& n = s_grid[i];
        const uint16_t grey = (std::min({n.addR, n.addG, n.addB}) * 3u) >> 2;
        n.addR -= grey;
        n.addG -= grey;
        n.addB -= grey;
    }

    // Scanline-ordered pixel shading over contiguous memory (8x8 grid with non-clipping Screen tint bounce)
    uint32_t* __restrict__ pixels = canvas.data();
    const int fullBlocks = rw / kStep;
    const int tailStart = rx0 + fullBlocks * kStep;

    for (int y = ry0; y < ry1; ++y) {
        const int by = (y - ry0) >> kStepShift;
        const int wy = (y - ry0) & kStepMask;
        const int wyInv = kStep - wy;
        const LightNode* __restrict__ gTop = &s_grid[static_cast<size_t>(by) * gw];
        const LightNode* __restrict__ gBot = &s_grid[static_cast<size_t>(by + 1) * gw];
        uint32_t* __restrict__ row = pixels + static_cast<size_t>(y) * cw;

        int mR0 = (gTop[0].mulR * wyInv + gBot[0].mulR * wy) >> kStepShift;
        int mG0 = (gTop[0].mulG * wyInv + gBot[0].mulG * wy) >> kStepShift;
        int mB0 = (gTop[0].mulB * wyInv + gBot[0].mulB * wy) >> kStepShift;
        int aR0 = (gTop[0].addR * wyInv + gBot[0].addR * wy) >> kStepShift;
        int aG0 = (gTop[0].addG * wyInv + gBot[0].addG * wy) >> kStepShift;
        int aB0 = (gTop[0].addB * wyInv + gBot[0].addB * wy) >> kStepShift;

#if defined(__ARM_NEON)
        const uint16x8_t v16 = vdupq_n_u16(16u);
        const uint16x8_t v255 = vdupq_n_u16(255u);
        const uint16x8_t v256 = vdupq_n_u16(256u);
#endif
        for (int bx = 0; bx < fullBlocks; ++bx) {
            const int mR1 = (gTop[bx + 1].mulR * wyInv + gBot[bx + 1].mulR * wy) >> kStepShift;
            const int mG1 = (gTop[bx + 1].mulG * wyInv + gBot[bx + 1].mulG * wy) >> kStepShift;
            const int mB1 = (gTop[bx + 1].mulB * wyInv + gBot[bx + 1].mulB * wy) >> kStepShift;
            const int aR1 = (gTop[bx + 1].addR * wyInv + gBot[bx + 1].addR * wy) >> kStepShift;
            const int aG1 = (gTop[bx + 1].addG * wyInv + gBot[bx + 1].addG * wy) >> kStepShift;
            const int aB1 = (gTop[bx + 1].addB * wyInv + gBot[bx + 1].addB * wy) >> kStepShift;

            const uint32_t mR = static_cast<uint32_t>((mR0 + mR1) >> 1);
            const uint32_t mG = static_cast<uint32_t>((mG0 + mG1) >> 1);
            const uint32_t mB = static_cast<uint32_t>((mB0 + mB1) >> 1);
            const uint32_t aR = static_cast<uint32_t>((aR0 + aR1) >> 1);
            const uint32_t aG = static_cast<uint32_t>((aG0 + aG1) >> 1);
            const uint32_t aB = static_cast<uint32_t>((aB0 + aB1) >> 1);

            uint32_t* __restrict__ p = row + rx0 + bx * kStep;
#if defined(__ARM_NEON)
            const uint16x8_t vmR = vdupq_n_u16(static_cast<uint16_t>(mR));
            const uint16x8_t vmG = vdupq_n_u16(static_cast<uint16_t>(mG));
            const uint16x8_t vmB = vdupq_n_u16(static_cast<uint16_t>(mB));
            const uint16x8_t vaR = vdupq_n_u16(static_cast<uint16_t>(aR));
            const uint16x8_t vaG = vdupq_n_u16(static_cast<uint16_t>(aG));
            const uint16x8_t vaB = vdupq_n_u16(static_cast<uint16_t>(aB));
            for (int k = 0; k < kStep; k += 8) {
                uint8_t* ptr = reinterpret_cast<uint8_t*>(p + k);
                uint8x8x4_t px8 = vld4_u8(ptr);
                const uint16x8_t sr = vmovl_u8(px8.val[0]);
                const uint16x8_t sg = vmovl_u8(px8.val[1]);
                const uint16x8_t sb = vmovl_u8(px8.val[2]);
                const uint16x8_t ink = vminq_u16(v256, vaddq_u16(v16, vaddq_u16(sr, vaddq_u16(sg, sb))));
                const uint16x8_t litR = vminq_u16(v255, vshrq_n_u16(vmulq_u16(sr, vmR), 8));
                const uint16x8_t litG = vminq_u16(v255, vshrq_n_u16(vmulq_u16(sg, vmG), 8));
                const uint16x8_t litB = vminq_u16(v255, vshrq_n_u16(vmulq_u16(sb, vmB), 8));
                const uint16x8_t effR = vshrq_n_u16(vmulq_u16(vaR, ink), 8);
                const uint16x8_t effG = vshrq_n_u16(vmulq_u16(vaG, ink), 8);
                const uint16x8_t effB = vshrq_n_u16(vmulq_u16(vaB, ink), 8);
                const uint16x8_t outR = vaddq_u16(litR, vshrq_n_u16(vmulq_u16(vsubq_u16(v255, litR), effR), 8));
                const uint16x8_t outG = vaddq_u16(litG, vshrq_n_u16(vmulq_u16(vsubq_u16(v255, litG), effG), 8));
                const uint16x8_t outB = vaddq_u16(litB, vshrq_n_u16(vmulq_u16(vsubq_u16(v255, litB), effB), 8));
                px8.val[0] = vmovn_u16(outR);
                px8.val[1] = vmovn_u16(outG);
                px8.val[2] = vmovn_u16(outB);
                vst4_u8(ptr, px8);
            }
#else
            for (int k = 0; k < kStep; ++k) {
                const uint32_t c = p[k];
                const uint32_t sr = c & 0xFFu;
                const uint32_t sg = (c >> 8) & 0xFFu;
                const uint32_t sb = (c >> 16) & 0xFFu;
                const uint32_t inkGuard = std::min(256u, 16u + sr + sg + sb);
                const uint32_t litR = std::min(255u, (sr * mR) >> 8);
                const uint32_t litG = std::min(255u, (sg * mG) >> 8);
                const uint32_t litB = std::min(255u, (sb * mB) >> 8);
                const uint32_t r = litR + (((255u - litR) * ((aR * inkGuard) >> 8)) >> 8);
                const uint32_t g = litG + (((255u - litG) * ((aG * inkGuard) >> 8)) >> 8);
                const uint32_t b = litB + (((255u - litB) * ((aB * inkGuard) >> 8)) >> 8);
                p[k] = (c & 0xFF000000u) | (b << 16) | (g << 8) | r;
            }
#endif

            mR0 = mR1; mG0 = mG1; mB0 = mB1;
            aR0 = aR1; aG0 = aG1; aB0 = aB1;
        }

        for (int x = tailStart; x < rx1; ++x) {
            const uint32_t c = row[x];
            const uint32_t sr = c & 0xFFu;
            const uint32_t sg = (c >> 8) & 0xFFu;
            const uint32_t sb = (c >> 16) & 0xFFu;
            const uint32_t inkGuard = std::min(256u, 56u + ((sr + sg + sb) * 3u >> 1));
            const uint32_t litR = std::min(255u, (sr * static_cast<uint32_t>(mR0)) >> 8);
            const uint32_t litG = std::min(255u, (sg * static_cast<uint32_t>(mG0)) >> 8);
            const uint32_t litB = std::min(255u, (sb * static_cast<uint32_t>(mB0)) >> 8);
            const uint32_t r = litR + (((255u - litR) * ((static_cast<uint32_t>(aR0) * inkGuard) >> 8)) >> 8);
            const uint32_t g = litG + (((255u - litG) * ((static_cast<uint32_t>(aG0) * inkGuard) >> 8)) >> 8);
            const uint32_t b = litB + (((255u - litB) * ((static_cast<uint32_t>(aB0) * inkGuard) >> 8)) >> 8);
            row[x] = (c & 0xFF000000u) | (b << 16) | (g << 8) | r;
        }
    }
}

// --- Modular 64x64 Paper-Doll Chibi Avatar Compositor -----------------------
// True layered pipeline (head layers dynamically track base headDx/headDy across all walk & sit frames):
//   0: Back Hair     (chibi_hair_<style>_back_<dir>_<pose>, tinted by hairColor)
//   1: Base Body     (chibi_base_<dir>_<pose>, skin-tinted to ANY free RGB/HSL skinColor)
//   2a: Eyes / Brows (chibi_eyes_<style>_<dir>_<pose>, EyeTint iris-only to ANY free eyeColor)
//   2b: Mouth        (chibi_mouth_<style>_<dir>_<pose>, independent mix-and-match expression)
//   3: Pants/Bottoms (chibi_pants_<style>_<dir>_<pose>, tinted by pantsColor)
//   4: Shoes         (chibi_shoes_<style>_<dir>_<pose>, tinted by shoeColor)
//   5: Tops/Outfits  (chibi_outfit_<style>_<dir>_<pose>, tinted by outfitColor)
//   6: Front Hair    (chibi_hair_<style>_front_<dir>_<pose>, tinted by hairColor)
//   7: Accessories   (chibi_acc_<style>_<dir>_<pose>, tinted by accessoryColor)

constexpr int kAvW = 64;
constexpr int kAvH = 64;
constexpr int kAvFootY = 52;

enum class LayerTintMode {
    None = 0,
    SkinMask,     // Recolors warm peach base skin to ANY arbitrary RGB color (preserving outlines & neutral tank/shorts)
    EyeTint,      // Recolors blue-encoded iris pixels to ANY arbitrary RGB eyeColor (preserving white sclera, dark lashes/brows & rosy blush)
    FullTint,     // Recolors modular clothing/hair/shoes/accessories to ANY arbitrary RGB color (preserving outlines & pure white)
    CostumeTint,  // Recolors full-body costumes preserving dark ink/belt/boots, pure white fur trim, and golden buckles
};

inline uint32_t tintCostumePixel(uint32_t src, ui::Color target) {
    const uint8_t a = ui::alphaOf(src);
    const int r = static_cast<int>(rOf(src));
    const int g = static_cast<int>(gOf(src));
    const int b = static_cast<int>(bOf(src));
    const float luma = 0.299f * static_cast<float>(r) + 0.587f * static_cast<float>(g) + 0.114f * static_cast<float>(b);
    const int cmax = std::max({r, g, b});
    const int cmin = std::min({r, g, b});
    const int chroma = cmax - cmin;

    // Preserve dark ink outlines & neutral charcoal/black belt & boots
    if (luma < 44.0f || (chroma < 20 && luma < 92.0f)) return src;
    // Preserve pure white fur trim & pompom
    if (cmin > 205 && chroma < 26) return src;
    // Preserve warm golden belt buckle
    if (r > 185 && g > 140 && b < 95 && (r - b) > 95) return src;

    const float tr = static_cast<float>(rOf(target));
    const float tg = static_cast<float>(gOf(target));
    const float tb = static_cast<float>(bOf(target));

    float s = static_cast<float>(cmax) / 205.0f;
    if (s > 1.05f) {
        const float mix = std::min(0.45f, (s - 1.0f) * 1.4f);
        return ui::rgba(clampU8(static_cast<int>(std::lround(tr * (1.0f - mix) + 255.0f * mix))),
                        clampU8(static_cast<int>(std::lround(tg * (1.0f - mix) + 255.0f * mix))),
                        clampU8(static_cast<int>(std::lround(tb * (1.0f - mix) + 255.0f * mix))),
                        a);
    }
    if (s < 0.92f) {
        s *= 0.92f;
    }
    return ui::rgba(clampU8(static_cast<int>(std::lround(tr * s))),
                    clampU8(static_cast<int>(std::lround(tg * s))),
                    clampU8(static_cast<int>(std::lround(tb * s))),
                    a);
}

inline uint32_t tintFreeColorPixel(uint32_t src, ui::Color target, float baseLuma, bool preservePureWhite) {
    const uint8_t a = ui::alphaOf(src);
    const int r = static_cast<int>(rOf(src));
    const int g = static_cast<int>(gOf(src));
    const int b = static_cast<int>(bOf(src));
    const float luma = 0.299f * static_cast<float>(r) + 0.587f * static_cast<float>(g) + 0.114f * static_cast<float>(b);

    // Always preserve crisp dark pixel-art ink outlines
    if (luma < 44.0f) return src;
    if (preservePureWhite && r > 224 && g > 224 && b > 224) return src;

    const float tr = static_cast<float>(rOf(target));
    const float tg = static_cast<float>(gOf(target));
    const float tb = static_cast<float>(bOf(target));

    float s = luma / std::max(1.0f, baseLuma);
    if (s > 1.05f) {
        // Juicy specular pixel-art highlight mixing gently toward white
        const float mix = std::min(0.45f, (s - 1.0f) * 1.4f);
        return ui::rgba(clampU8(static_cast<int>(std::lround(tr * (1.0f - mix) + 255.0f * mix))),
                        clampU8(static_cast<int>(std::lround(tg * (1.0f - mix) + 255.0f * mix))),
                        clampU8(static_cast<int>(std::lround(tb * (1.0f - mix) + 255.0f * mix))),
                        a);
    }
    if (s < 0.92f) {
        s *= 0.92f; // Richer comic shadow contrast even on vivid neon colors (green, cyan, purple)
    }
    return ui::rgba(clampU8(static_cast<int>(std::lround(tr * s))),
                    clampU8(static_cast<int>(std::lround(tg * s))),
                    clampU8(static_cast<int>(std::lround(tb * s))),
                    a);
}

bool findChibiHeadAnchor(const ui::Image* img, int& outX, int& outY) {
    if (!img || img->w != kAvW || img->h != kAvH) return false;
    int topY = -1;
    for (int y = 0; y < kAvH && topY < 0; ++y) {
        const size_t rowOff = static_cast<size_t>(y) * kAvW;
        for (int x = 0; x < kAvW; ++x) {
            if (ui::alphaOf(img->px[rowOff + x]) > 18) {
                topY = y;
                break;
            }
        }
    }
    if (topY < 0) return false;
    const int probeY = std::min(kAvH - 1, topY + 8);
    const size_t probeOff = static_cast<size_t>(probeY) * kAvW;
    int minX = kAvW;
    for (int x = 0; x < kAvW; ++x) {
        if (ui::alphaOf(img->px[probeOff + x]) > 18) {
            minX = x;
            break;
        }
    }
    outX = (minX < kAvW) ? minX : 0;
    outY = topY;
    return true;
}

void blitModularChibiLayer(std::array<uint32_t, kAvW * kAvH>& dst,
                           const ui::Image* src,
                           ui::Color tintColor,
                           bool flipX,
                           LayerTintMode tintMode,
                           int offsetX = 0,
                           int offsetY = 0,
                           int clipMinSrcY = 0) {
    if (!src || src->w != kAvW || src->h != kAvH) return;
    constexpr float kBasePeachLuma = 0.299f * 238.0f + 0.587f * 166.0f + 0.114f * 122.0f;
    constexpr float kBaseBlueIrisLuma = 0.299f * 62.0f + 0.587f * 114.0f + 0.114f * 204.0f;

    for (int y = 0; y < kAvH; ++y) {
        const int sy = y - offsetY;
        if (sy < clipMinSrcY || sy >= kAvH) continue;
        for (int x = 0; x < kAvW; ++x) {
            const int unflippedX = flipX ? (kAvW - 1 - x) : x;
            const int sx = unflippedX - offsetX;
            if (sx < 0 || sx >= kAvW) continue;
            uint32_t s = src->px[static_cast<size_t>(sy) * kAvW + sx];
            const uint8_t a = ui::alphaOf(s);
            if (a <= 18) continue;

            if (tintMode == LayerTintMode::SkinMask) {
                const int r = static_cast<int>(rOf(s));
                const int g = static_cast<int>(gOf(s));
                const int b = static_cast<int>(bOf(s));
                // Warm skin mask: recolors skin to ANY free color (including green/blue/purple) while leaving
                // neutral cool-grey tank top, dark-slate shorts, and crisp dark outlines untouched!
                if (r > b + 22 && r > g + 8) {
                    s = tintFreeColorPixel(s, tintColor, kBasePeachLuma, false);
                }
            } else if (tintMode == LayerTintMode::EyeTint) {
                const int r = static_cast<int>(rOf(s));
                const int g = static_cast<int>(gOf(s));
                const int b = static_cast<int>(bOf(s));
                // Blue-encoded iris mask: recolors ONLY the iris to ANY free RGB/HSL eyeColor while keeping
                // crisp white sclera/catchlights, warm dark lashes/brows, and soft rosy blush untouched!
                if (b > r + 20 && b > g + 8) {
                    s = tintFreeColorPixel(s, tintColor, kBaseBlueIrisLuma, false);
                }
            } else if (tintMode == LayerTintMode::FullTint) {
                s = tintFreeColorPixel(s, tintColor, 175.0f, true);
            } else if (tintMode == LayerTintMode::CostumeTint) {
                s = tintCostumePixel(s, tintColor);
            }

            if (a >= 250) {
                dst[static_cast<size_t>(y) * kAvW + x] = s;
            } else {
                blendPixel(dst[static_cast<size_t>(y) * kAvW + x], s, a);
            }
        }
    }
}

const ui::Image* resolveChibiLayerSprite(const std::string& prefix,
                                         const char* dirTag,
                                         const char* poseTag,
                                         bool* outIsExactPose = nullptr) {
    if (const ui::Image* exact = getEmbeddedSprite(prefix + "_" + dirTag + "_" + poseTag)) {
        if (outIsExactPose) *outIsExactPose = true;
        return exact;
    }
    if (const ui::Image* idleFallback = getEmbeddedSprite(prefix + "_" + dirTag + "_idle")) {
        if (outIsExactPose) *outIsExactPose = false;
        return idleFallback;
    }
    if (outIsExactPose) *outIsExactPose = false;
    return nullptr;
}

enum class HeldArmPose {
    None = 0,
    Hold,
    Eat,
};

void blitModularChibiLayerRegion(std::array<uint32_t, kAvW * kAvH>& dst,
                                 const ui::Image* src,
                                 ui::Color tintColor,
                                 bool flipX,
                                 LayerTintMode tintMode,
                                 int offsetX,
                                 int offsetY,
                                 int minUx,
                                 int maxUx,
                                 int minY,
                                 int maxY) {
    if (!src || src->w != kAvW || src->h != kAvH) return;
    constexpr float kBasePeachLuma = 0.299f * 238.0f + 0.587f * 166.0f + 0.114f * 122.0f;
    constexpr float kBaseBlueIrisLuma = 0.299f * 62.0f + 0.587f * 114.0f + 0.114f * 204.0f;

    const int y0 = std::max(0, minY);
    const int y1 = std::min(kAvH - 1, maxY);
    for (int y = y0; y <= y1; ++y) {
        const int sy = y - offsetY;
        if (sy < 0 || sy >= kAvH) continue;
        for (int x = 0; x < kAvW; ++x) {
            const int unflippedX = flipX ? (kAvW - 1 - x) : x;
            if (unflippedX < minUx || unflippedX > maxUx) continue;
            const int sx = unflippedX - offsetX;
            if (sx < 0 || sx >= kAvW) continue;
            uint32_t s = src->px[static_cast<size_t>(sy) * kAvW + sx];
            const uint8_t a = ui::alphaOf(s);
            if (a <= 18) continue;

            if (tintMode == LayerTintMode::SkinMask) {
                const int r = static_cast<int>(rOf(s));
                const int g = static_cast<int>(gOf(s));
                const int b = static_cast<int>(bOf(s));
                if (r > b + 22 && r > g + 8) {
                    s = tintFreeColorPixel(s, tintColor, kBasePeachLuma, false);
                }
            } else if (tintMode == LayerTintMode::EyeTint) {
                const int r = static_cast<int>(rOf(s));
                const int g = static_cast<int>(gOf(s));
                const int b = static_cast<int>(bOf(s));
                if (b > r + 20 && b > g + 8) {
                    s = tintFreeColorPixel(s, tintColor, kBaseBlueIrisLuma, false);
                }
            } else if (tintMode == LayerTintMode::FullTint) {
                s = tintFreeColorPixel(s, tintColor, 175.0f, true);
            } else if (tintMode == LayerTintMode::CostumeTint) {
                s = tintCostumePixel(s, tintColor);
            }

            if (a >= 250) {
                dst[static_cast<size_t>(y) * kAvW + x] = s;
            } else {
                blendPixel(dst[static_cast<size_t>(y) * kAvW + x], s, a);
            }
        }
    }
}

void blitWalkLayerWithHeldArm(std::array<uint32_t, kAvW * kAvH>& dst,
                              const ui::Image* walkSpr,
                              const ui::Image* idleSpr,
                              const ui::Image* armSpr,
                              ui::Color tintColor,
                              bool flipX,
                              LayerTintMode tintMode,
                              bool isLeftArm,
                              bool isDress,
                              int headDx,
                              int headDy) {
    if (!walkSpr || walkSpr->w != kAvW || walkSpr->h != kAvH) return;
    if (!armSpr || armSpr->w != kAvW || armSpr->h != kAvH) {
        blitModularChibiLayer(dst, walkSpr, tintColor, flipX, tintMode);
        return;
    }

    // Erase ONLY the swinging lower arm (y >= 33 + headDy) — NEVER touch head, ears, cheeks, or high collars!
    // Front ('f') uses screen-RIGHT arm (x >= 38); Side-left ('s') and Back ('b') use screen-LEFT arm (x <= 25).
    const int eraseMinUx = isLeftArm ? 0 : (38 + headDx);
    const int eraseMaxUx = isLeftArm ? (25 + headDx) : (kAvW - 1);
    const int eraseMinY = 33 + headDy;
    const int eraseMaxY = (isDress ? 37 : 44) + headDy;

    constexpr float kBasePeachLuma = 0.299f * 238.0f + 0.587f * 166.0f + 0.114f * 122.0f;
    auto tintPx = [&](uint32_t s) -> uint32_t {
        if (tintMode == LayerTintMode::SkinMask) {
            const int r = static_cast<int>(rOf(s));
            const int g = static_cast<int>(gOf(s));
            const int b = static_cast<int>(bOf(s));
            if (r > b + 22 && r > g + 8) {
                return tintFreeColorPixel(s, tintColor, kBasePeachLuma, false);
            }
        } else if (tintMode == LayerTintMode::FullTint) {
            return tintFreeColorPixel(s, tintColor, 175.0f, true);
        } else if (tintMode == LayerTintMode::CostumeTint) {
            return tintCostumePixel(s, tintColor);
        }
        return s;
    };

    // 1. Blit walk frame everywhere outside the old swinging arm column (head, torso, legs, skirt stay 100% intact)
    for (int y = 0; y < kAvH; ++y) {
        for (int x = 0; x < kAvW; ++x) {
            const int ux = flipX ? (kAvW - 1 - x) : x;
            if (ux >= eraseMinUx && ux <= eraseMaxUx && y >= eraseMinY && y <= eraseMaxY) continue;
            const uint32_t s = walkSpr->px[static_cast<size_t>(y) * kAvW + ux];
            const uint8_t a = ui::alphaOf(s);
            if (a <= 18) continue;
            const uint32_t ts = tintPx(s);
            if (a >= 250) {
                dst[static_cast<size_t>(y) * kAvW + x] = ts;
            } else {
                blendPixel(dst[static_cast<size_t>(y) * kAvW + x], ts, a);
            }
        }
    }

    // 2. Blit the bent/raised arm from armSpr shifted by (headDx, headDy):
    //    - Below y=33+headDy: paint the full arm & sealed torso outline in the active arm column
    //    - Above y=33+headDy (y=28..32): paint ONLY pixels that differ from idleSpr (the raised hand itself!),
    //      so we never overwrite walkSpr's head, ears, or high collar!
    const int drawMinUx = isLeftArm ? 0 : (36 + headDx);
    const int drawMaxUx = isLeftArm ? (25 + headDx) : (kAvW - 1);
    const int drawMinY = std::max(0, 28 + headDy);
    const int drawMaxY = std::min(kAvH - 1, eraseMaxY);
    for (int y = drawMinY; y <= drawMaxY; ++y) {
        const int sy = y - headDy;
        if (sy < 0 || sy >= kAvH) continue;
        for (int x = 0; x < kAvW; ++x) {
            const int ux = flipX ? (kAvW - 1 - x) : x;
            if (ux < drawMinUx || ux > drawMaxUx) continue;
            const int sx = ux - headDx;
            if (sx < 0 || sx >= kAvW) continue;
            const uint32_t s = armSpr->px[static_cast<size_t>(sy) * kAvW + sx];
            const uint8_t a = ui::alphaOf(s);
            if (a <= 18) continue;
            if (y < eraseMinY && idleSpr && idleSpr->w == kAvW && idleSpr->h == kAvH) {
                if (s == idleSpr->px[static_cast<size_t>(sy) * kAvW + sx]) continue;
            }
            const uint32_t ts = tintPx(s);
            if (a >= 250) {
                dst[static_cast<size_t>(y) * kAvW + x] = ts;
            } else {
                blendPixel(dst[static_cast<size_t>(y) * kAvW + x], ts, a);
            }
        }
    }
}

void composeModularAvatar(std::array<uint32_t, kAvW * kAvH>& buf,
                          const AvatarConfig& cfg,
                          Facing facing,
                          float animPhase,
                          bool moving,
                          bool sitting,
                          HeldArmPose armPose = HeldArmPose::None,
                          int* outHeadDx = nullptr,
                          int* outHeadDy = nullptr,
                          ui::Color racingStripeColor = 0) {
    buf.fill(0u);

    const bool isBack = (facing == Facing::Up);
    const bool isSide = (facing == Facing::Left || facing == Facing::Right);
    // 3 unique cardinal/3-4 directions: Front (f), Back (b), Side 3/4 Left (s, mirrored for Right)
    const bool flipX = (facing == Facing::Right);
    const char* dirTag = isBack ? "b" : (isSide ? "s" : "f");

    // Smooth 8-frame native PixMiniMax looping walk cycle (walk1..walk8)
    const char* poseTag = "idle";
    if (sitting) {
        poseTag = "sit";
    } else if (moving) {
        constexpr float kTwoPi = 6.2831853f;
        float p = std::fmod(animPhase, kTwoPi);
        if (p < 0.0f) p += kTwoPi;
        const int beat = static_cast<int>(std::floor((p / kTwoPi) * 8.0f)) & 7;
        static constexpr const char* kWalkTags[8] = {
            "walk1", "walk2", "walk3", "walk4", "walk5", "walk6", "walk7", "walk8"
        };
        poseTag = kWalkTags[beat];
    }

    // Front ('f'), Side ('s'), and subtle screen-LEFT Back ('b') arm poses
    const char* actionTag = (armPose == HeldArmPose::Eat) ? "eat"
                          : ((armPose == HeldArmPose::Hold) ? "hold" : nullptr);
    const bool useStaticArmVariant = (actionTag != nullptr && !moving);
    const bool useWalkArmOverlay = (actionTag != nullptr && moving && !sitting);
    const std::string bodyPoseStr = useStaticArmVariant
                                        ? (sitting ? (std::string("sit_") + actionTag) : std::string(actionTag))
                                        : std::string(poseTag);

    // Resolve base sprite and compute dynamic head tracking delta (headDx, headDy) vs idle pose
    // so static idle Head/Eyes/Mouth/Hair/Accessory sprites track every walk/sit frame with 0px slip!
    const ui::Image* baseIdleSpr = getEmbeddedSprite(std::string("chibi_base_") + dirTag + "_idle");
    const ui::Image* baseSpr = resolveChibiLayerSprite("chibi_base", dirTag, bodyPoseStr.c_str());
    const ui::Image* baseArmSpr = useWalkArmOverlay
                                      ? getEmbeddedSprite(std::string("chibi_base_") + dirTag + "_" + actionTag)
                                      : nullptr;
    int headDx = 0;
    int headDy = 0;
    if (baseSpr && baseIdleSpr && baseSpr != baseIdleSpr) {
        int ix = 0, iy = 0, cx = 0, cy = 0;
        if (findChibiHeadAnchor(baseIdleSpr, ix, iy) && findChibiHeadAnchor(baseSpr, cx, cy)) {
            headDx = cx - ix;
            headDy = cy - iy;
        }
    }
    if (outHeadDx) *outHeadDx = headDx;
    if (outHeadDy) *outHeadDy = headDy;

    auto blitHeadLayer = [&](const std::string& prefix, ui::Color col, LayerTintMode mode, int clipMinSrcY = 0) {
        bool exact = false;
        if (const ui::Image* spr = resolveChibiLayerSprite(prefix, dirTag, poseTag, &exact)) {
            const int dx = exact ? 0 : headDx;
            const int dy = exact ? 0 : headDy;
            blitModularChibiLayer(buf, spr, col, flipX, mode, dx, dy, clipMinSrcY);
        }
    };

    // Wearing a hat/cap or full costume with hat tucks upper hair crown neatly inside (y < 18 clipped)
    // so spiky/messy hair never pokes through the crown while bangs & long hair flow cleanly below!
    const bool fullCostume = isFullCostumeOutfit(cfg.outfitStyle);
    const LayerTintMode outfitTintMode = fullCostume ? LayerTintMode::CostumeTint : LayerTintMode::FullTint;
    const bool wearsHat = (cfg.accessoryStyle == "cap" || fullCostume);
    const int hairClipMinY = fullCostume ? 15 : (cfg.accessoryStyle == "cap" ? 18 : 0);

    // Layer 0: Back Hair (for long hair / ponytail behind shoulders)
    if (!cfg.hairStyle.empty() && cfg.hairStyle != "bald") {
        blitHeadLayer("chibi_hair_" + cfg.hairStyle + "_back", cfg.hairColor, LayerTintMode::FullTint, hairClipMinY);
    }

    // Layer 1: Approved Modular Chibi Base Body (free-color skin tinting)
    if (baseSpr) {
        if (useWalkArmOverlay && baseArmSpr) {
            blitWalkLayerWithHeldArm(buf, baseSpr, baseIdleSpr, baseArmSpr, cfg.skinColor, flipX,
                                     LayerTintMode::SkinMask, isSide || isBack, false, headDx, headDy);
        } else {
            blitModularChibiLayer(buf, baseSpr, cfg.skinColor, flipX, LayerTintMode::SkinMask);
        }
    }

    // Layer 2a: Eyes & Brows (front & 3/4 side, iris-only free RGB/HSL tinting)
    if (!isBack && !cfg.eyeStyle.empty() && cfg.eyeStyle != "none") {
        blitHeadLayer("chibi_eyes_" + cfg.eyeStyle, cfg.eyeColor, LayerTintMode::EyeTint);
    }

    // Layer 2b: Mouth (100% independent of eyes — mix-and-match any eye with any mouth!)
    if (!isBack && !cfg.mouthStyle.empty() && cfg.mouthStyle != "none") {
        blitHeadLayer("chibi_mouth_" + cfg.mouthStyle, ui::rgba(255, 255, 255), LayerTintMode::None);
    }

    // Layer 3: Pants / Bottoms (skipped for full-body costumes)
    if (!fullCostume && !cfg.pantsStyle.empty() && cfg.pantsStyle != "none") {
        if (const ui::Image* spr = resolveChibiLayerSprite("chibi_pants_" + cfg.pantsStyle, dirTag, poseTag)) {
            blitModularChibiLayer(buf, spr, cfg.pantsColor, flipX, LayerTintMode::FullTint);
        }
    }

    // Layer 4: Shoes (skipped for full-body costumes or from behind when sitting)
    if (!fullCostume && !(sitting && isBack) && !cfg.shoeStyle.empty() && cfg.shoeStyle != "none") {
        if (const ui::Image* spr = resolveChibiLayerSprite("chibi_shoes_" + cfg.shoeStyle, dirTag, poseTag)) {
            blitModularChibiLayer(buf, spr, cfg.shoeColor, flipX, LayerTintMode::FullTint);
        }
    }

    // Layer 5: Tops / Outfits / Full Costumes
    const ui::Image* outfitSpr = nullptr;
    const ui::Image* outfitArmSpr = nullptr;
    if (!cfg.outfitStyle.empty() && cfg.outfitStyle != "none") {
        const std::string outfitPrefix = "chibi_outfit_" + cfg.outfitStyle;
        outfitSpr = resolveChibiLayerSprite(outfitPrefix, dirTag, bodyPoseStr.c_str());
        const ui::Image* outfitIdleSpr = useWalkArmOverlay
                                             ? getEmbeddedSprite(outfitPrefix + "_" + dirTag + "_idle")
                                             : nullptr;
        if (useWalkArmOverlay) {
            outfitArmSpr = getEmbeddedSprite(outfitPrefix + "_" + dirTag + "_" + actionTag);
        }
        if (outfitSpr) {
            if (useWalkArmOverlay && outfitArmSpr) {
                blitWalkLayerWithHeldArm(buf, outfitSpr, outfitIdleSpr, outfitArmSpr, cfg.outfitColor, flipX,
                                         outfitTintMode, isSide || isBack, cfg.outfitStyle == "dress",
                                         headDx, headDy);
            } else {
                blitModularChibiLayer(buf, outfitSpr, cfg.outfitColor, flipX, outfitTintMode);
            }
            // Optional kart racing livery Channel-2 collar & back stripe strictly inside jacket layer
            // (applied BEFORE Layer 6 Front Hair so long hair / ponytails always flow naturally over it!)
            if (ui::alphaOf(racingStripeColor) > 0) {
                const uint8_t sr = rOf(racingStripeColor);
                const uint8_t sg = gOf(racingStripeColor);
                const uint8_t sb = bOf(racingStripeColor);
                for (int y = 29; y <= 41 && y < outfitSpr->h && y < kAvH; ++y) {
                    for (int x = 22; x <= 41 && x < outfitSpr->w && x < kAvW; ++x) {
                        const int srcX = flipX ? (outfitSpr->w - 1 - x) : x;
                        const ui::Color op = outfitSpr->px[static_cast<size_t>(y) * static_cast<size_t>(outfitSpr->w) +
                                                           static_cast<size_t>(srcX)];
                        if (ui::alphaOf(op) < 160) continue;
                        const uint8_t or_ = rOf(op), og_ = gOf(op), ob_ = bOf(op);
                        if (or_ < 48 && og_ < 48 && ob_ < 48) continue;
                        const bool isCollarStripe = (y == 30 || y == 31);
                        const bool isBackStripe = (isBack && (x == 31 || x == 32) && y >= 30 && y <= 40);
                        if (!isCollarStripe && !isBackStripe) continue;
                        const float lum = (0.299f * or_ + 0.587f * og_ + 0.114f * ob_) / 255.0f;
                        const float shade = std::clamp(0.45f + lum * 0.80f, 0.35f, 1.15f);
                        buf[static_cast<size_t>(y) * static_cast<size_t>(kAvW) + static_cast<size_t>(x)] = ui::rgba(
                            clampU8(static_cast<int>(std::lround(sr * shade))),
                            clampU8(static_cast<int>(std::lround(sg * shade))),
                            clampU8(static_cast<int>(std::lround(sb * shade))),
                            255);
                    }
                }
            }
        }
    }

    // Layer 6: Front Hair
    if (!cfg.hairStyle.empty() && cfg.hairStyle != "bald") {
        blitHeadLayer("chibi_hair_" + cfg.hairStyle + "_front", cfg.hairColor, LayerTintMode::FullTint, hairClipMinY);
    }

    // Layer 6b: In front-view eating/sipping pose, bring the raised foreground hand & wrist
    // cleanly in front of long/bob side hair locks so the hand never gets buried behind hair!
    if (armPose == HeldArmPose::Eat && !isSide && !isBack) {
        const ui::Image* fgBase = useWalkArmOverlay ? baseArmSpr : baseSpr;
        const ui::Image* fgOutfit = useWalkArmOverlay ? outfitArmSpr : outfitSpr;
        const int ox = useWalkArmOverlay ? headDx : 0;
        const int oy = useWalkArmOverlay ? headDy : 0;
        if (fgBase) {
            blitModularChibiLayerRegion(buf, fgBase, cfg.skinColor, flipX, LayerTintMode::SkinMask,
                                        ox, oy, 36, 42, 29, 34);
        }
        if (fgOutfit) {
            blitModularChibiLayerRegion(buf, fgOutfit, cfg.outfitColor, flipX, outfitTintMode,
                                        ox, oy, 37, 42, 32, 35);
        }
    }

    // Layer 7: Accessories (Glasses, Headset RGB LED, Cap, Santa Beard — skip Cap when wearing full costume hat)
    if (!cfg.accessoryStyle.empty() && cfg.accessoryStyle != "none" &&
        !(fullCostume && cfg.accessoryStyle == "cap")) {
        const LayerTintMode accTintMode = (cfg.accessoryStyle == "santa_beard")
                                              ? LayerTintMode::None
                                              : ((cfg.accessoryStyle == "headset")
                                                     ? LayerTintMode::EyeTint
                                                     : LayerTintMode::FullTint);
        blitHeadLayer("chibi_acc_" + cfg.accessoryStyle, cfg.accessoryColor, accTintMode);
    }

    // Layer 7b: Full-body costume matching hat
    if (fullCostume) {
        blitHeadLayer("chibi_hat_" + cfg.outfitStyle, cfg.outfitColor, LayerTintMode::CostumeTint);
    }
}

// 26 x 17 pixels at 2x on a standard 180 px tabletop.
void drawMatchIndicator(ui::Canvas& canvas, int x, int y, int width, float seconds) {
    static constexpr const char* sprite[] = {
        "....######......######....",
        "...#wwwwww######wwwwww#...",
        "..#wwgggggwwwwwwgggggww#..",
        "..#wggggggggggggggggggw#..",
        ".#wggg##ggggggggggg##ggw#.",
        ".#gggg##gggggggggg####gg#.",
        ".#gg######ggggggggg##ggg#.",
        "#ggg######gggggg##ggggggg#",
        "#ggggg##ggggggg####gggggg#",
        "#ggggg##gggggggg##ggggggg#",
        "#ggggggggssssssssgggggggg#",
        "#sggggggs########sggggggs#",
        "#ssggggs#........#sggggss#",
        "#dssggss#........#ssggssd#",
        ".#dssss#..........#ssssd#.",
        ".#dddd#............#dddd#.",
        "..####..............####.."
    };
    const int bob = int(std::lround(2.0f * std::sin(seconds * 3.14159265f)));
    const auto edge = [width](int v) { return (v * width + 13) / 26; };
    x -= width / 2;
    y += bob - edge(17)/2;
    for (int row=0; row<17; ++row) {
        const char* line = sprite[row];
        for (int col=0; col<26;) {
            const char pixel = line[col];
            int end = col+1;
            while (end<26 && line[end]==pixel) ++end;
            if (pixel!='.') {
                const auto color = pixel=='#' ? ui::rgba(4,20,17) :
                                   pixel=='w' ? ui::rgba(210,255,219) :
                                   pixel=='g' ? ui::rgba(79,252,151) :
                                   pixel=='s' ? ui::rgba(22,205,113) : ui::rgba(9,142,82);
                canvas.fillRect({x+edge(col),y+edge(row),edge(end)-edge(col),edge(row+1)-edge(row)},color);
            }
            col=end;
        }
    }
}

// Poker chip badge drawn beside the green active-match icon for Com apostas Poker tables.
void drawStakesChipIndicator(ui::Canvas& canvas, int cx, int cy, int diameter, float seconds) {
    const int bob = int(std::lround(2.0f * std::sin(seconds * 3.14159265f)));
    const int d = std::max(16, diameter);
    const float r = static_cast<float>(d) * 0.5f;
    const float fx = static_cast<float>(cx);
    const float fy = static_cast<float>(cy + bob);
    canvas.fillCircle(fx + 1.0f, fy + 2.0f, r + 1.0f, ui::rgba(0, 0, 0, 140));
    const ui::Rect chipRect{cx - d / 2, cy + bob - d / 2, d, d};
    if (!cards::drawCardSpriteFit(canvas, "poker/chip_red.png", chipRect)) {
        canvas.fillCircle(fx, fy, r, ui::rgba(190, 32, 40));
        canvas.strokeCircle(fx, fy, r * 0.78f, 2.0f, ui::rgba(255, 251, 235));
    }
}

ui::Rect drawPrivatePokerChipBubble(ui::Canvas& canvas, const ui::Fonts& fonts,
                                    int anchorX, int anchorTopY, const std::string& label) {
    if (label.empty()) return {};
    const bool kb = ui::g_keyboardHints.load();
    const char* keyTxt = ui::keyLabelForButton(ui::PadButton::Square);
    const int textPx = 18;
    const int padX = 14;
    const int chipD = 26;
    const int keyBadgeW = kb && fonts.bold.loaded() ? std::max(22, fonts.bold.measure(keyTxt, 13) + 14) : 22;
    const int textW = fonts.semibold.loaded() ? fonts.semibold.measure(label, textPx)
                                              : static_cast<int>(label.size()) * 10;
    const int pillW = std::clamp(padX * 2 + chipD + 10 + keyBadgeW + 10 + textW, 190, 460);
    const int pillH = 42;
    const int px = std::clamp(anchorX - pillW / 2, 14, std::max(14, canvas.width() - pillW - 14));
    const int py = std::clamp(anchorTopY - pillH - 10, 84, std::max(84, canvas.height() - pillH - 130));
    const ui::Rect rect{px, py, pillW, pillH};
    canvas.fillRect({px + 2, py + 4, pillW, pillH}, ui::rgba(0, 0, 0, 125), 14);
    canvas.fillRect(rect, ui::rgba(36, 26, 12, 238), 14);
    canvas.strokeRect(rect, ui::rgba(250, 204, 21, 215), 2, 14);
    // Real Poker chip sprite inside bubble
    const int chipX = px + padX;
    const int chipY = py + (pillH - chipD) / 2;
    const float chipCy = static_cast<float>(py + pillH / 2);
    if (!cards::drawCardSpriteFit(canvas, "poker/chip_red.png", {chipX, chipY, chipD, chipD})) {
        canvas.fillCircle(static_cast<float>(chipX + chipD / 2), chipCy, chipD * 0.48f, ui::rgba(190, 32, 40));
    }
    // Action glyph ([Square] / [H])
    const int badgeX = chipX + chipD + 8;
    if (fonts.bold.loaded()) {
        if (kb) {
            const ui::Rect kr{badgeX, py + (pillH - 22) / 2, keyBadgeW, 22};
            canvas.fillRect(kr, ui::rgba(250, 204, 21, 45), 6);
            canvas.strokeRect(kr, ui::rgba(250, 204, 21, 170), 1, 6);
            fonts.bold.draw(canvas, keyTxt, kr.x + (kr.w - fonts.bold.measure(keyTxt, 13)) / 2,
                            fonts.bold.centeredY(kr.y, kr.h, 13), 13, ui::rgba(254, 243, 199));
        } else {
            ui::drawFaceButton(canvas, fonts.bold, ui::g_glyphStyle.load(), ui::PadButton::Square,
                               static_cast<float>(badgeX + 11), chipCy, 11.0f);
        }
        fonts.semibold.drawTruncated(canvas, label, badgeX + keyBadgeW + 8,
                                     fonts.semibold.centeredY(py, pillH, textPx), textPx,
                                     pillW - (badgeX - px) - keyBadgeW - padX - 8,
                                     ui::rgba(254, 243, 199));
    }
    return rect;
}

void drawInteractionBalloon(ui::Canvas& canvas,
                            const ui::Fonts& fonts,
                            int anchorX,
                            int anchorTopY,
                            const std::string& itemName, bool pickup = false, bool informational = false) {
    if (itemName.empty()) return;
    const bool kb = ui::g_keyboardHints.load();
    const int textPx = 19;
    const int padX = 16;
    const int iconR = 12;
    const int keyPx = 13;
    const int keyBadgeW = kb && fonts.bold.loaded() ? (fonts.bold.measure(pickup ? "F" : "Enter", keyPx) + 16) : (iconR * 2);
    const int keyBadgeH = 24;
    const int textW = fonts.semibold.loaded() ? fonts.semibold.measure(itemName, textPx)
                                              : static_cast<int>(itemName.size()) * 11;
    const int pillW = informational ? std::min(380, padX * 2 + textW)
                             : std::clamp(padX * 2 + keyBadgeW + 18 + textW, kb ? 136 : 120, kb ? 410 : 380);
    const int pillH = 42;
    const int px = std::clamp(anchorX - pillW / 2, 14, std::max(14, canvas.width() - pillW - 14));
    const int py = std::clamp(anchorTopY - pillH - 12, 84, std::max(84, canvas.height() - pillH - 76));

    const auto fill = ui::rgba(22, 28, 40, 224);
    canvas.fillRect({px + 2, py + 4, pillW, pillH}, ui::rgba(0, 0, 0, 120), 12);
    canvas.fillRect({px, py, pillW, pillH}, fill, 12);
    canvas.strokeRect({px, py, pillW, pillH}, ui::rgba(160, 178, 206, 175), 1, 12);

    // Small downward triangle pointer centered toward avatar
    const int ptrX = std::clamp(anchorX, px + 16, px + pillW - 16);
    for (int i = 0; i < 6; ++i) {
        canvas.fillRect({ptrX - (5 - i), py + pillH + i, std::max(1, (5 - i) * 2 + 1), 1},
                        fill);
    }

    if (informational) {
        fonts.semibold.drawTruncated(canvas, itemName, px + padX, py + 9, textPx, pillW - 2 * padX, ui::rgba(246,248,255));
        return;
    }
    const float btnCx = static_cast<float>(px + padX + iconR);
    const float btnCy = static_cast<float>(py + pillH / 2);
    if (fonts.bold.loaded()) {
        if (kb) {
            ui::Rect keyRect{px + padX, py + (pillH - keyBadgeH) / 2, keyBadgeW, keyBadgeH};
            canvas.fillRect(keyRect, ui::rgba(255, 255, 255, 38), 7);
            canvas.strokeRect(keyRect, ui::rgba(255, 255, 255, 115), 1, 7);
            fonts.bold.draw(canvas, pickup ? "F" : "Enter", keyRect.x + 8,
                            fonts.bold.centeredY(keyRect.y, keyRect.h, keyPx), keyPx,
                            ui::rgba(248, 250, 252));
        } else {
            ui::drawFaceButton(canvas, fonts.bold, ui::g_glyphStyle.load(), pickup ? ui::PadButton::Triangle : ui::PadButton::Cross, btnCx, btnCy, static_cast<float>(iconR));
        }
        fonts.semibold.drawTruncated(canvas, itemName,
                                     px + padX + keyBadgeW + 10,
                                     fonts.semibold.centeredY(py, pillH, textPx),
                                     textPx, pillW - padX * 2 - keyBadgeW - 12,
                                     ui::rgba(248, 250, 252));
    } else {
        canvas.fillCircle(btnCx, btnCy, static_cast<float>(iconR), ui::rgba(59, 130, 246));
    }
}

// Resolve 4-direction sprite key & horizontal flip for sofas and rotatable backrest chairs.
std::string resolveFurnitureSpriteKey(const std::string& id, int rot, bool& outFlipX) {
    outFlipX = false;
    if (auto* spec = findFurnitureSpec(id); spec && !spec->behavior.sprite.empty())
        return spec->behavior.sprite;
    if (isSofaId(id)) {
        const std::string base = (id == "sofa") ? "sofa_navy" : id;
        const int r = ((rot % 4) + 4) % 4;
        if (r == 0) return base + "_back";
        if (r == 2) return base + "_h";
        outFlipX = (r == 1);
        return base + "_v";
    }
    if (isChairId(id)) {
        const int r = ((rot % 4) + 4) % 4;
        if (r == 0) return id + "_back";
        if (r == 2) return id + "_front";
        outFlipX = (r == 1); // _side faces Left (r==3); flipX mirrors it to face Right (r==1)
        return id + "_side";
    }
    return id;
}

// Overlay a grayscale furniture tint mask onto a destination RGBA pixel buffer.
void overlayTintedMask(ui::Image& dst, const ui::Image& mask, ui::Color tintColor, bool emissive) {
    if (dst.w != mask.w || dst.h != mask.h || tintColor == 0) return;
    const float tr = static_cast<float>(rOf(tintColor));
    const float tg = static_cast<float>(gOf(tintColor));
    const float tb = static_cast<float>(bOf(tintColor));
    const size_t n = dst.px.size();
    for (size_t i = 0; i < n; ++i) {
        const uint32_t mp = mask.px[i];
        const uint32_t ma = (mp >> 24) & 0xFFu;
        if (ma == 0) continue;
        const float lum = (0.299f * static_cast<float>(mp & 0xFFu) +
                           0.587f * static_cast<float>((mp >> 8) & 0xFFu) +
                           0.114f * static_cast<float>((mp >> 16) & 0xFFu)) / 255.0f;
        float nr = 0.0f, ng = 0.0f, nb = 0.0f;
        if (emissive) {
            const float k = std::min(1.35f, 0.55f + lum * 0.85f);
            const float hi = std::max(0.0f, (lum - 0.82f) / 0.18f) * 0.45f;
            nr = std::min(255.0f, tr * k + (255.0f - tr * k) * hi);
            ng = std::min(255.0f, tg * k + (255.0f - tg * k) * hi);
            nb = std::min(255.0f, tb * k + (255.0f - tb * k) * hi);
        } else {
            const float f = lum / 0.72f;
            nr = std::min(255.0f, tr * f);
            ng = std::min(255.0f, tg * f);
            nb = std::min(255.0f, tb * f);
        }
        const uint32_t sr = static_cast<uint32_t>(std::round(nr));
        const uint32_t sg = static_cast<uint32_t>(std::round(ng));
        const uint32_t sb = static_cast<uint32_t>(std::round(nb));
        if (ma == 255) {
            dst.px[i] = (255u << 24) | (sb << 16) | (sg << 8) | sr;
        } else {
            const uint32_t dp = dst.px[i];
            const uint32_t da = (dp >> 24) & 0xFFu;
            const uint32_t inv = 255u - ma;
            const uint32_t dr = ((dp & 0xFFu) * inv + sr * ma) / 255u;
            const uint32_t dg = (((dp >> 8) & 0xFFu) * inv + sg * ma) / 255u;
            const uint32_t db = (((dp >> 16) & 0xFFu) * inv + sb * ma) / 255u;
            const uint32_t outA = std::min(255u, da + ma);
            dst.px[i] = (outA << 24) | (db << 16) | (dg << 8) | dr;
        }
    }
}

bool furnitureSecondaryIsEmissive(const std::string& catalogId) {
    return catalogId == "table_neon" || catalogId == "stool_neon" ||
           catalogId == "stool_cyber";
}

void tintRugFallbackLuminance(ui::Image& dst, ui::Color tintColor) {
    if (dst.w <= 0 || dst.h <= 0 || tintColor == 0) return;
    const float tr = static_cast<float>(rOf(tintColor));
    const float tg = static_cast<float>(gOf(tintColor));
    const float tb = static_cast<float>(bOf(tintColor));
    const int fringeW = std::max(2, (dst.w * 21) / 448);

    for (int y = 0; y < dst.h; ++y) {
        uint32_t* row = &dst.px[static_cast<size_t>(y) * static_cast<size_t>(dst.w)];
        for (int x = 0; x < dst.w; ++x) {
            // Preserve side fringes untouched
            if (x < fringeW || x >= dst.w - fringeW) continue;
            const uint32_t p = row[x];
            const uint32_t a = (p >> 24) & 0xFFu;
            if (a == 0) continue;
            const int sr = static_cast<int>(p & 0xFFu);
            const int sg = static_cast<int>((p >> 8) & 0xFFu);
            const int sb = static_cast<int>((p >> 16) & 0xFFu);
            const float luma = 0.299f * static_cast<float>(sr) +
                               0.587f * static_cast<float>(sg) +
                               0.114f * static_cast<float>(sb);
            // Preserve crisp dark outer ink line & neutral near-white highlights
            if (luma < 22.0f) continue;
            const int maxC = std::max({sr, sg, sb});
            const int minC = std::min({sr, sg, sb});
            if (luma > 195.0f && (maxC - minC) < 42) continue;

            const float f = luma / 82.0f;
            float nr = 0.0f, ng = 0.0f, nb = 0.0f;
            if (f <= 1.0f) {
                nr = tr * f;
                ng = tg * f;
                nb = tb * f;
            } else {
                const float hi = std::min(0.65f, (f - 1.0f) * 0.55f);
                nr = tr + (255.0f - tr) * hi;
                ng = tg + (255.0f - tg) * hi;
                nb = tb + (255.0f - tb) * hi;
            }
            const uint32_t rr = static_cast<uint32_t>(std::clamp(static_cast<int>(std::round(nr)), 0, 255));
            const uint32_t rg = static_cast<uint32_t>(std::clamp(static_cast<int>(std::round(ng)), 0, 255));
            const uint32_t rb = static_cast<uint32_t>(std::clamp(static_cast<int>(std::round(nb)), 0, 255));
            row[x] = (a << 24) | (rb << 16) | (rg << 8) | rr;
        }
    }
}

std::shared_ptr<const ui::Image> getTintedFurnitureSprite(const std::string& catalogId,
                                                          const std::string& spriteKey,
                                                          ui::Color primaryColor,
                                                          ui::Color secondaryColor,
                                                          const ui::Image*& rawFallbackOut) {
    rawFallbackOut = nullptr;
    if (catalogId.starts_with("cab_")) {
        rawFallbackOut = arcade::requestImage(arcadeRecord(catalogId)["cabinet"].str());
        return nullptr;
    }
    const ui::Image* base = getEmbeddedSprite(spriteKey);
    if (!base) return nullptr;
    if (catalogId == "lamp_neon" || (primaryColor == 0 && secondaryColor == 0)) {
        rawFallbackOut = base;
        return nullptr;
    }

    const ui::Image* m1 = (primaryColor != 0) ? getEmbeddedSprite(spriteKey + "_mask1") : nullptr;
    const ui::Image* m2 = (secondaryColor != 0) ? getEmbeddedSprite(spriteKey + "_mask2") : nullptr;
    const bool rugFallback = !m1 && (primaryColor != 0) && isRugId(catalogId);
    if (!m1 && !m2 && !rugFallback) {
        rawFallbackOut = base;
        return nullptr;
    }

    char keyBuf[128];
    std::snprintf(keyBuf, sizeof(keyBuf), "%s|%08X|%08X", spriteKey.c_str(),
                  static_cast<unsigned>(primaryColor), static_cast<unsigned>(secondaryColor));
    const std::string cacheKey(keyBuf);

    auto& state = loftSpriteCache();
    {
#ifndef XC_LOFT_STUDIO
        std::lock_guard<std::mutex> lock(state.mutex);
#endif
#ifdef XC_LOFT_STUDIO
        static unsigned version = 0;
        if (version != studioArtVersion()) {
            version = studioArtVersion();
            state.tintCache.clear();
        }
#endif
        auto it = state.tintCache.find(cacheKey);
        if (it != state.tintCache.end()) {
            return it->second;
        }
    }

    auto composed = std::make_shared<ui::Image>(*base);
    if (m1) {
        overlayTintedMask(*composed, *m1, primaryColor, false);
    } else if (rugFallback) {
        tintRugFallbackLuminance(*composed, primaryColor);
    }
    if (m2) overlayTintedMask(*composed, *m2, secondaryColor, furnitureSecondaryIsEmissive(catalogId));

#ifndef XC_LOFT_STUDIO
    std::lock_guard<std::mutex> lock(state.mutex);
#endif
    if (state.tintCache.size() > 256) {
        state.tintCache.clear();
    }
    auto [insIt, ok] = state.tintCache.emplace(cacheKey, std::move(composed));
    return insIt->second;
}

std::shared_ptr<const ui::Image> getRotatedRugSprite(const ui::Image* src,
                                                     const std::string& spriteKey,
                                                     ui::Color primaryColor,
                                                     int rot) {
    if (!src || src->w <= 0 || src->h <= 0) return nullptr;
    const int r = ((rot % 4) + 4) % 4;
    if ((r % 2) == 0) return nullptr;

    char keyBuf[128];
    std::snprintf(keyBuf, sizeof(keyBuf), "%s|%08X|r%d", spriteKey.c_str(),
                  static_cast<unsigned>(primaryColor), r);
    const std::string cacheKey(keyBuf);

    auto& state = loftSpriteCache();
    {
#ifndef XC_LOFT_STUDIO
        std::lock_guard<std::mutex> lock(state.mutex);
#endif
#ifdef XC_LOFT_STUDIO
        static unsigned version = 0;
        if (version != studioArtVersion()) {
            version = studioArtVersion();
            state.rotRugCache.clear();
        }
#endif
        auto it = state.rotRugCache.find(cacheKey);
        if (it != state.rotRugCache.end()) {
            return it->second;
        }
    }

    auto rotated = std::make_shared<ui::Image>();
    rotated->w = src->h;
    rotated->h = src->w;
    rotated->opaque = src->opaque;
    rotated->px.resize(static_cast<size_t>(rotated->w) * static_cast<size_t>(rotated->h));
    for (int y = 0; y < src->h; ++y) {
        for (int x = 0; x < src->w; ++x) {
            const uint32_t p = src->px[static_cast<size_t>(y) * static_cast<size_t>(src->w) + static_cast<size_t>(x)];
            const int dx = (r == 1) ? (rotated->w - 1 - y) : y;
            const int dy = (r == 1) ? x : (rotated->h - 1 - x);
            rotated->px[static_cast<size_t>(dy) * static_cast<size_t>(rotated->w) + static_cast<size_t>(dx)] = p;
        }
    }

#ifndef XC_LOFT_STUDIO
    std::lock_guard<std::mutex> lock(state.mutex);
#endif
    if (state.rotRugCache.size() > 64) {
        state.rotRugCache.clear();
    }
    auto [insIt, ok] = state.rotRugCache.emplace(cacheKey, std::move(rotated));
    return insIt->second;
}

ui::Rect computeStoolDrawRect(const PlacedItem& item,
                              const LoftMap& map,
                              int screenX,
                              int screenY,
                              int tilePx,
                              int sprW,
                              int sprH) {
    const float wTiles = (item.catalogId == "chair_gamer") ? 1.32f
                       : (isChairId(item.catalogId) ? 1.05f : 0.91f);
    const int dstW = std::max(14, static_cast<int>(std::round(wTiles * tilePx)));
    const int dstH = std::max(16, (dstW * sprH) / std::max(1, sprW));
    const StoolTuckTiles tuck = computeStoolTuckTiles(item, map);
    const int tuckX = static_cast<int>(std::round(tuck.dx * tilePx));
    const int tuckY = static_cast<int>(std::round(tuck.dy * tilePx));
    const int footBotY = screenY + tilePx;
    return {screenX + (tilePx - dstW) / 2 + tuckX, footBotY - dstH + tuckY, dstW, dstH};
}

// Vertical lift (world px above the seat's visual bottom leg/wheel edge) per seat style & facing so
// the avatar's seat plane sits squarely on the seat cushion.
float stoolSeatLiftWorldPx(const std::string& catalogId, Facing facing) {
    if (catalogId == "chair_gamer") {
        if (facing == Facing::Down) return 15.0f;
        if (facing == Facing::Up) return 21.0f;
        return 14.0f;
    }
    if (catalogId == "chair_cafe" || catalogId == "chair_lounge") {
        if (facing == Facing::Down) return 9.0f;
        if (facing == Facing::Up) return 13.0f;
        return 8.5f;
    }
    // Canonical 56x72 chubby stools
    if (facing == Facing::Down) return 14.0f;
    if (facing == Facing::Up) return 16.5f;
    return 12.25f;
}

// Horizontal seat offset for side-profile backrest chairs so the avatar leans cleanly against the backrest.
float chairSeatShiftXWorldPx(const std::string& catalogId, Facing facing) {
    if (!isChairId(catalogId)) return 0.0f;
    const float mag = (catalogId == "chair_gamer") ? 3.0f : 3.0f;
    if (facing == Facing::Left) return -mag;
    if (facing == Facing::Right) return mag;
    return 0.0f;
}

void drawFloorRegionScaled(ui::Canvas& canvas,
                           float x0f,
                           float y0f,
                           int cols,
                           int rows,
                           float tilePxF,
                           int totalW,
                           int totalH,
                           const RoomStyle& style) {
    if (cols <= 0 || rows <= 0 || tilePxF <= 0.0f || totalW <= 0 || totalH <= 0) return;

    const int x0 = static_cast<int>(std::lround(x0f));
    const int y0 = static_cast<int>(std::lround(y0f));
    ClipGuard clip(canvas, {x0, y0, totalW, totalH});

    // Default RoomStyle floorColor (0x6b, 0x47, 0x30) gets concept-art warm amber wood (#9c5a34)
    const bool isDefaultFloorColor = (style.floorColor == ui::rgba(0x6b, 0x47, 0x30));
    const ui::Color base = isDefaultFloorColor ? ui::rgba(0x9c, 0x5a, 0x34) : (style.floorColor | 0xFF000000u);
    const ui::Color light1 = shiftColor(base, +16, +12, +8);
    const ui::Color dark1 = shiftColor(base, -18, -14, -10);
    const ui::Color seam = isDefaultFloorColor ? ui::rgba(0x3b, 0x1e, 0x0e) : shiftColor(base, -42, -32, -24);
    const ui::Color grain = shiftColor(base, -12, -10, -7);

    canvas.fillRect({x0, y0, totalW, totalH}, base);

    const int c0 = std::max(0, static_cast<int>(std::floor((0.0f - x0f) / tilePxF)) - 1);
    const int r0 = std::max(0, static_cast<int>(std::floor((0.0f - y0f) / tilePxF)) - 1);
    const int c1 = std::min(cols, static_cast<int>(std::ceil((static_cast<float>(canvas.width()) - x0f) / tilePxF)) + 1);
    const int r1 = std::min(rows, static_cast<int>(std::ceil((static_cast<float>(canvas.height()) - y0f) / tilePxF)) + 1);
    if (c0 >= c1 || r0 >= r1) return;

    const int tilePxInt = std::max(4, static_cast<int>(std::lround(tilePxF)));
    auto colX = [&](int c) -> int {
        return static_cast<int>(std::lround(x0f + static_cast<float>(c) * tilePxF));
    };
    auto colHalfX = [&](float c) -> int {
        return static_cast<int>(std::lround(x0f + c * tilePxF));
    };
    auto rowY = [&](float r) -> int {
        return static_cast<int>(std::lround(y0f + r * tilePxF));
    };

    const std::string& pat = style.floorPattern;

    if (pat == "checker") {
        const ui::Color checkA = shiftColor(base, +20, +20, +20);
        const ui::Color checkB = shiftColor(base, -28, -26, -24);
        for (int r = r0; r < r1; ++r) {
            const int ty0 = rowY(static_cast<float>(r));
            const int my = rowY(static_cast<float>(r) + 0.5f);
            const int ty1 = rowY(static_cast<float>(r + 1));
            for (int c = c0; c < c1; ++c) {
                const int tx0 = colX(c);
                const int mx = colHalfX(static_cast<float>(c) + 0.5f);
                const int tx1 = colX(c + 1);
                for (int sy = 0; sy < 2; ++sy) {
                    const int py = (sy == 0) ? ty0 : my;
                    const int ph = std::max(0, ((sy == 0) ? my : ty1) - py);
                    if (ph <= 0) continue;
                    for (int sx = 0; sx < 2; ++sx) {
                        const int px = (sx == 0) ? tx0 : mx;
                        const int pw = std::max(0, ((sx == 0) ? mx : tx1) - px);
                        if (pw <= 0) continue;
                        canvas.fillRect({px, py, pw, ph}, ((sx ^ sy) == 0) ? checkA : checkB);
                        canvas.fillRect({px, py, pw, 1}, seam);
                        canvas.fillRect({px, py, 1, ph}, seam);
                    }
                }
            }
        }
        return;
    }

    if (pat == "herringbone") {
        const int lineT = std::max(1, tilePxInt / 30);
        for (int r = r0; r < r1; ++r) {
            const int ty0 = rowY(static_cast<float>(r));
            const int my = rowY(static_cast<float>(r) + 0.5f);
            const int ty1 = rowY(static_cast<float>(r + 1));
            const int th = std::max(0, ty1 - ty0);
            if (th <= 0) continue;
            for (int c = c0; c < c1; ++c) {
                const int tx0 = colX(c);
                const int mx = colHalfX(static_cast<float>(c) + 0.5f);
                const int tx1 = colX(c + 1);
                const int tw = std::max(0, tx1 - tx0);
                if (tw <= 0) continue;
                const int lw = std::max(1, mx - tx0);
                const int rw = std::max(1, tx1 - mx);
                const int uh = std::max(1, my - ty0);
                const int bh = std::max(1, ty1 - my);
                const bool flip = ((c + r) & 1) != 0;
                canvas.fillRect({tx0, ty0, lw, th}, flip ? light1 : base);
                canvas.fillRect({mx, ty0, rw, uh}, flip ? base : dark1);
                canvas.fillRect({mx, my, rw, bh}, light1);
                canvas.fillRect({tx0, ty0, tw, lineT}, seam);
                canvas.fillRect({mx, ty0, lineT, th}, seam);
                canvas.fillRect({mx, my, rw, lineT}, seam);
            }
        }
        return;
    }

    if (pat == "tatami") {
        const ui::Color border = shiftColor(base, -44, -36, -26);
        const int borderT = std::max(2, tilePxInt / 12);
        const int weaveStep = std::max(3, tilePxInt / 8);
        for (int r = r0; r < r1; ++r) {
            const int ty0 = rowY(static_cast<float>(r));
            const int ty1 = rowY(static_cast<float>(r + 1));
            const int ph = std::max(0, ty1 - ty0);
            if (ph <= 0) continue;
            for (int c = c0; c < c1; ++c) {
                const int tx0 = colX(c);
                const int tx1 = colX(c + 1);
                const int pw = std::max(0, tx1 - tx0);
                if (pw <= 0) continue;
                const bool alt = ((c / 2 + r) & 1) != 0;
                canvas.fillRect({tx0, ty0, pw, ph}, alt ? light1 : base);
                if (alt) {
                    for (int i = borderT; i < pw - borderT; i += weaveStep) {
                        canvas.fillRect({tx0 + i, ty0, 1, ph}, grain);
                    }
                } else {
                    for (int i = borderT; i < ph - borderT; i += weaveStep) {
                        canvas.fillRect({tx0, ty0 + i, pw, 1}, grain);
                    }
                }
                if ((c & 1) == 0) canvas.fillRect({tx0, ty0, std::min(borderT, pw), ph}, border);
                if ((c & 1) == 1) canvas.fillRect({tx1 - std::min(borderT, pw), ty0, std::min(borderT, pw), ph}, border);
                const int hBorder = std::min(ph, std::max(1, borderT / 2));
                canvas.fillRect({tx0, ty0, pw, hBorder}, border);
                canvas.fillRect({tx0, ty1 - hBorder, pw, hBorder}, border);
            }
        }
        return;
    }

    if (pat == "slate") {
        const int jointT = std::max(1, tilePxInt / 24);
        for (int r = r0; r < r1; ++r) {
            const int ty0 = rowY(static_cast<float>(r));
            const int my = rowY(static_cast<float>(r) + 0.5f);
            const int ty1 = rowY(static_cast<float>(r + 1));
            for (int c = c0; c < c1; ++c) {
                const int tx0 = colX(c);
                const int tx1 = colX(c + 1);
                const int pw = std::max(0, tx1 - tx0);
                if (pw <= 0) continue;
                for (int sub = 0; sub < 2; ++sub) {
                    const int sy = (sub == 0) ? ty0 : my;
                    const int sh = std::max(0, ((sub == 0) ? my : ty1) - sy);
                    if (sh <= 0) continue;
                    const uint32_t h = tileHash(c, r * 2 + sub, 91u);
                    const int delta = static_cast<int>(h % 19u) - 9;
                    canvas.fillRect({tx0, sy, pw, sh}, shiftColor(base, delta, delta, delta));
                    canvas.fillRect({tx0, sy, pw, std::min(jointT, sh)}, seam);
                    const int splitX = colHalfX(static_cast<float>(c) + (sub == 0 ? 0.333f : 0.667f));
                    canvas.fillRect({splitX, sy, jointT, sh}, seam);
                    if (pw > 4 && sy + jointT < ty1) {
                        canvas.fillRect({tx0 + 2, sy + jointT, pw - 4, 1}, light1);
                    }
                }
            }
        }
        return;
    }

    // Default: "planks" — continuous-float staggered floorboards with zero discrete tilePx snapping
    const int seamT = std::max(2, tilePxInt / 18);
    const int visX0 = std::max(0, x0);
    const int visX1 = std::min(canvas.width(), x0 + totalW);
    if (visX0 >= visX1) return;

    for (int r = r0; r < r1; ++r) {
        for (int sub = 0; sub < 2; ++sub) {
            const int plankRow = r * 2 + sub;
            const int sy = rowY(static_cast<float>(r) + static_cast<float>(sub) * 0.5f);
            const int syEnd = rowY(static_cast<float>(r) + static_cast<float>(sub + 1) * 0.5f);
            const int sh = syEnd - sy;
            if (sh <= 0) continue;
            const float staggerTiles =
                static_cast<float>((plankRow * 5 + static_cast<int>(tileHash(0, plankRow, 71u) % 3u)) % 6) * 0.5f;

            const int startSpan = static_cast<int>(std::floor(
                ((static_cast<float>(visX0) - x0f) / tilePxF + staggerTiles) / 3.0f)) - 1;
            const int endSpan = static_cast<int>(std::ceil(
                ((static_cast<float>(visX1) - x0f) / tilePxF + staggerTiles) / 3.0f)) + 1;

            for (int sp = startSpan; sp <= endSpan; ++sp) {
                const int rawX = static_cast<int>(std::lround(
                    x0f + (static_cast<float>(sp) * 3.0f - staggerTiles) * tilePxF));
                const int rawEndX = static_cast<int>(std::lround(
                    x0f + (static_cast<float>(sp + 1) * 3.0f - staggerTiles) * tilePxF));
                const int drawX0 = std::max(visX0, rawX);
                const int drawX1 = std::min(visX1, rawEndX);
                if (drawX0 >= drawX1) continue;

                const uint32_t h = tileHash(sp, plankRow, 17u);
                const int shade = static_cast<int>(h % 19u) - 9;
                const int warmth = ((h >> 6) & 1u) ? 4 : -3;
                const ui::Color pCol = shiftColor(base, shade + warmth, shade * 3 / 4, shade / 2 - warmth / 2);
                const ui::Color topSheen = shiftColor(pCol, +10, +8, +6);
                const ui::Color lowBand = shiftColor(pCol, -7, -6, -4);
                const ui::Color softSeam = isDefaultFloorColor ? ui::rgba(0x4b, 0x28, 0x15) : shiftColor(base, -32, -24, -18);

                const int drawW = drawX1 - drawX0;
                const int seamH = std::max(1, seamT - 1);
                canvas.fillRect({drawX0, sy, drawW, sh}, pCol);
                if (sh >= 8) {
                    canvas.fillRect({drawX0, sy + sh / 2, drawW, std::max(0, sh - sh / 2 - seamH)}, lowBand);
                }
                canvas.fillRect({drawX0, sy, drawW, 1}, topSheen);
                canvas.fillRect({drawX0, sy + std::max(0, sh - seamH), drawW, std::min(sh, seamH)}, softSeam);

                // Vertical plank joint & delicate side highlight
                if (rawX >= visX0 && rawX < visX1) {
                    const int jw = std::min(seamH, visX1 - rawX);
                    canvas.fillRect({rawX, sy, jw, sh}, softSeam);
                    if (rawX + jw < visX1 && sh > seamH + 1) {
                        canvas.fillRect({rawX + jw, sy + 1, 1, sh - seamH - 1}, topSheen);
                    }
                }
            }
        }
    }
}

void drawWallRegionScaled(ui::Canvas& canvas,
                          float x0f,
                          int y0,
                          int widthPx,
                          int wallH,
                          float tilePxF,
                          const RoomStyle& style) {
    if (widthPx <= 0 || wallH <= 0 || tilePxF <= 0.0f) return;

    const int x0 = static_cast<int>(std::lround(x0f));
    const int tilePx = std::max(4, static_cast<int>(std::lround(tilePxF)));
    const int topCapH = std::max(3, (tilePx * 7) / 32);
    const int baseH = std::max(6, (tilePx * 10) / 32);
    const int faceY = y0 + topCapH;
    const int faceH = std::max(1, wallH - topCapH - baseH);

    const bool isDefaultWall = (style.wallColor == ui::rgba(0x28, 0x32, 0x46));
    const ui::Color base = isDefaultWall ? ui::rgba(0x3a, 0x3f, 0x4b) : (style.wallColor | 0xFF000000u);
    const ui::Color topCap = shiftColor(base, -26, -24, -22);
    const ui::Color topLip = shiftColor(base, +14, +14, +14);
    const ui::Color baseboard = isDefaultWall ? ui::rgba(0x52, 0x2e, 0x1a) : shiftColor(base, -22, -20, -18);
    const ui::Color baseTrim = isDefaultWall ? ui::rgba(0x7c, 0x48, 0x28) : shiftColor(base, +10, +10, +10);

    canvas.fillRect({x0, y0, widthPx, topCapH}, topCap);
    canvas.fillRect({x0, y0 + topCapH - std::max(1, topCapH / 4), widthPx, std::max(1, topCapH / 4)}, topLip);

    const int cx0 = std::max(x0, 0);
    const int cx1 = std::min(x0 + widthPx, canvas.width());
    const int cw = cx1 - cx0;
    const std::string& pat = style.wallPattern;

    if (cw > 0) {
        if (pat == "cyberGrid") {
            const ui::Color darkBg = shiftColor(base, -28, -28, -22);
            const ui::Color gridLine = ui::rgba(34, 211, 238, 95);
            const ui::Color gridNode = ui::rgba(236, 72, 153, 145);
            canvas.fillRect({cx0, faceY, cw, faceH}, darkBg);
            const float stepF = std::max(6.0f, tilePxF * 0.5f);
            const int firstK = static_cast<int>(std::floor((static_cast<float>(cx0) - x0f) / stepF));
            const int lastK = static_cast<int>(std::ceil((static_cast<float>(cx1) - x0f) / stepF));
            for (int k = firstK; k <= lastK; ++k) {
                const int gx = static_cast<int>(std::lround(x0f + static_cast<float>(k) * stepF));
                if (gx >= cx0 && gx < cx1) canvas.fillRect({gx, faceY, 1, faceH}, gridLine);
            }
            for (int r = 0;; ++r) {
                const int gy = faceY + static_cast<int>(std::lround(static_cast<float>(r) * stepF));
                if (gy >= faceY + faceH) break;
                canvas.fillRect({cx0, gy, cw, 1}, gridLine);
                for (int k = firstK; k <= lastK; ++k) {
                    const int gx = static_cast<int>(std::lround(x0f + static_cast<float>(k) * stepF));
                    if (gx >= cx0 && gx < cx1) canvas.fillRect({gx - 1, gy - 1, 3, 3}, gridNode);
                }
            }
        } else if (pat == "brick") {
            const ui::Color mortar = shiftColor(base, -24, -22, -20);
            const ui::Color hi = shiftColor(base, +12, +10, +8);
            canvas.fillRect({cx0, faceY, cw, faceH}, mortar);
            const float bwF = std::max(8.0f, tilePxF * 0.5f);
            const float bhF = std::max(5.0f, tilePxF * 0.25f);
            const int gap = std::max(1, tilePx / 28);
            for (int rowIdx = 0;; ++rowIdx) {
                const int by = faceY + static_cast<int>(std::lround(static_cast<float>(rowIdx) * bhF));
                if (by >= faceY + faceH) break;
                const int nextBy = faceY + static_cast<int>(std::lround(static_cast<float>(rowIdx + 1) * bhF));
                const int rh = std::min(std::max(1, nextBy - by - gap), faceY + faceH - by);
                if (rh <= 0) continue;
                const float shift = (rowIdx & 1) ? 0.5f : 0.0f;
                const int firstK = static_cast<int>(std::floor((static_cast<float>(cx0) - x0f) / bwF - shift)) - 1;
                const int lastK = static_cast<int>(std::ceil((static_cast<float>(cx1) - x0f) / bwF - shift)) + 1;
                for (int k = firstK; k <= lastK; ++k) {
                    const int bx = static_cast<int>(std::lround(x0f + (static_cast<float>(k) + shift) * bwF));
                    const int bxEnd = static_cast<int>(std::lround(x0f + (static_cast<float>(k + 1) + shift) * bwF));
                    const int drawX = std::max(cx0, bx);
                    const int drawEnd = std::min(cx1, bxEnd - gap);
                    if (drawEnd <= drawX) continue;
                    const uint32_t h = tileHash(k, rowIdx, 43u);
                    const int d = static_cast<int>(h % 17u) - 8;
                    canvas.fillRect({drawX, by, drawEnd - drawX, rh}, shiftColor(base, d, d * 3 / 4, d / 2));
                    canvas.fillRect({drawX, by, drawEnd - drawX, 1}, hi);
                }
            }
        } else if (pat == "woodSlat") {
            const ui::Color slatA = base;
            const ui::Color slatB = shiftColor(base, +12, +10, +8);
            const ui::Color groove = shiftColor(base, -32, -30, -26);
            const float swF = std::max(4.0f, tilePxF / 6.0f);
            const int gap = std::max(1, static_cast<int>(std::lround(swF)) / 4);
            const int firstIdx = static_cast<int>(std::floor((static_cast<float>(cx0) - x0f) / swF)) - 1;
            const int lastIdx = static_cast<int>(std::ceil((static_cast<float>(cx1) - x0f) / swF)) + 1;
            for (int idx = firstIdx; idx <= lastIdx; ++idx) {
                const int sx = static_cast<int>(std::lround(x0f + static_cast<float>(idx) * swF));
                const int nextSx = static_cast<int>(std::lround(x0f + static_cast<float>(idx + 1) * swF));
                const int dx = std::max(cx0, sx);
                const int de = std::min(cx1, nextSx - gap);
                if (de > dx) canvas.fillRect({dx, faceY, de - dx, faceH}, (idx & 1) ? slatB : slatA);
                const int gx = nextSx - gap;
                if (gx >= cx0 && gx < cx1) canvas.fillRect({gx, faceY, std::min(gap, cx1 - gx), faceH}, groove);
            }
        } else if (pat == "stripes") {
            const ui::Color stripeA = base;
            const ui::Color stripeB = shiftColor(base, +14, +14, +16);
            const ui::Color pin = shiftColor(base, -10, -10, -8);
            const float swF = std::max(6.0f, tilePxF / 3.0f);
            const int firstIdx = static_cast<int>(std::floor((static_cast<float>(cx0) - x0f) / swF)) - 1;
            const int lastIdx = static_cast<int>(std::ceil((static_cast<float>(cx1) - x0f) / swF)) + 1;
            for (int idx = firstIdx; idx <= lastIdx; ++idx) {
                const int sx = static_cast<int>(std::lround(x0f + static_cast<float>(idx) * swF));
                const int nextSx = static_cast<int>(std::lround(x0f + static_cast<float>(idx + 1) * swF));
                const int dx = std::max(cx0, sx);
                const int de = std::min(cx1, nextSx);
                if (de > dx) {
                    canvas.fillRect({dx, faceY, de - dx, faceH}, (idx & 1) ? stripeB : stripeA);
                    if (sx >= cx0) canvas.fillRect({sx, faceY, 1, faceH}, pin);
                }
            }
        } else {
            canvas.gradientV({cx0, faceY, cw, faceH}, shiftColor(base, +8, +8, +10), shiftColor(base, -10, -10, -8));
        }
    }

    // Wooden baseboard & floor contact shadow
    const int baseY = y0 + wallH - baseH;
    canvas.fillRect({x0, baseY, widthPx, baseH}, baseboard);
    canvas.fillRect({x0, baseY, widthPx, std::max(2, baseH / 4)}, baseTrim);
    canvas.fillRect({x0, baseY + baseH - 1, widthPx, 1}, ui::rgba(0x14, 0x18, 0x22));
    canvas.fillRect({x0, y0 + wallH, widthPx, std::max(3, tilePx / 10)}, ui::rgba(0, 0, 0, 58));
}

} // namespace

// --- Public LoftRenderer Methods --------------------------------------------

void LoftRenderer::drawFloorRegion(ui::Canvas& canvas,
                                   int x0,
                                   int y0,
                                   int cols,
                                   int rows,
                                   int tilePx,
                                   const RoomStyle& style) {
    if (cols <= 0 || rows <= 0 || tilePx <= 0) return;
    drawFloorRegionScaled(canvas,
                          static_cast<float>(x0),
                          static_cast<float>(y0),
                          cols,
                          rows,
                          static_cast<float>(tilePx),
                          cols * tilePx,
                          rows * tilePx,
                          style);
}

void LoftRenderer::drawWallRegion(ui::Canvas& canvas,
                                  int x0,
                                  int y0,
                                  int widthPx,
                                  int tilePx,
                                  const RoomStyle& style) {
    if (widthPx <= 0 || tilePx <= 0) return;
    const int wallH = std::max(12, static_cast<int>(std::round(4.8f * static_cast<float>(tilePx))));
    drawWallRegionScaled(canvas,
                         static_cast<float>(x0),
                         y0,
                         widthPx,
                         wallH,
                         static_cast<float>(tilePx),
                         style);
}

void LoftRenderer::drawPlacedFurniture(ui::Canvas& canvas,
                                       const ui::Fonts* fonts,
                                       const PlacedItem& item,
                                       const LoftMap& map,
                                       const RoomStyle& style,
                                       int screenX,
                                       int screenY,
                                       int tilePx,
                                       float nowSeconds,
                                       uint8_t alpha,
                                       uint8_t activeTableSides, ui::Rect rugFootprint,
                                       const ui::Image* tvFrame, const char* tvChannel,
                                       bool allowScreenAnim) {
    if (tilePx <= 0 || alpha == 0 || item.inRackConsoleSlot) return;

    const auto [dw, dh] = rotatedItemDims(item.catalogId, item.rot);
    const int footW = dw * tilePx;
    const int footH = dh * tilePx;
    const int baseY = item.onSurface ? (screenY - (tilePx * 4) / 32) : screenY;
    const int footBotY = baseY + footH;
    const std::string& id = item.catalogId;

    // Resolve embedded sprite name (4-direction sofas & backrest chairs) and optional per-channel color tinting
    bool flipX = false;
    const std::string spriteKey = resolveFurnitureSpriteKey(id, item.rot, flipX);

    const ui::Image* spr = nullptr;
    std::shared_ptr<const ui::Image> sprOwner;
    if (item.usesLeft > 0 && (id == "food_pizza" || id == "food_cake" || id == "food_choco" || id == "food_bread"))
        spr = getEmbeddedSprite(id + "_" + std::to_string(item.usesLeft));
    if (!spr) {
        sprOwner = getTintedFurnitureSprite(
            id, spriteKey,
            item.appearance ? item.appearance->primary : item.primaryColor,
            item.appearance ? item.appearance->secondary : item.secondaryColor,
            spr);
        if (sprOwner) spr = sprOwner.get();
    }
    if (!spr) {
        // Clean fallback for any non-sprite item
        canvas.fillRect({screenX + 4, baseY + 4, std::max(4, footW - 8), std::max(4, footH - 8)},
                        applyAlpha(ui::rgba(100, 116, 139), alpha), 6);
        return;
    }

    const FurnitureSpec* spec = findFurnitureSpec(id);
    ui::Rect dst{screenX, baseY, footW, footH};

    // Helper to resolve parent surface anchor for any 1x1 tabletop item (foods, drinks, mini_console, plant, lamp)
    auto resolveSurfaceAnchor = [&](int& outCx, int& outBotY) -> bool {
        if (!item.onSurface) return false;
        const PlacedItem* parent = nullptr;
        if (!item.parentUid.empty()) {
            parent = map.findPlacedByUid(item.parentUid);
        } else {
            for (const PlacedItem& cand : map.placedItems()) {
                if (cand.onSurface) continue;
                const FurnitureSpec* cs = findFurnitureSpec(cand.catalogId);
                if (!cs || !cs->isSurface) continue;
                const auto [cw, ch] = rotatedItemDims(cand.catalogId, cand.rot);
                if (item.tx >= cand.tx && item.tx < cand.tx + cw &&
                    item.ty >= cand.ty && item.ty < cand.ty + ch) {
                    parent = &cand;
                    break;
                }
            }
        }
        if (!parent) return false;
        const auto [pw, ph] = rotatedItemDims(parent->catalogId, parent->rot);
        const int pScreenX = screenX - (item.tx - parent->tx) * tilePx;
        const int pScreenY = screenY - (item.ty - parent->ty) * tilePx;
        const int pFootW = pw * tilePx;
        const int pFootH = ph * tilePx;
        const int pFootBotY = pScreenY + pFootH;

        if (parent->catalogId == "counter") {
            // Strictly 2 equally-spaced middle slots on the rescaled counter tabletop
            const bool horiz = ((parent->rot % 2) == 0);
            if (horiz) {
                const int cDstW = std::max(tilePx, static_cast<int>(std::round(pFootW * 0.84f)));
                const int cDstH = std::max(tilePx, static_cast<int>(std::round(1.38f * tilePx)));
                const int cDstX = pScreenX + (pFootW - cDstW) / 2;
                const int cBotY = pFootBotY - static_cast<int>(std::round(0.14f * tilePx));
                const int cDstY = cBotY - cDstH;
                const bool isLeftSlot = (item.tx < parent->tx + 2);
                outCx = cDstX + (cDstW * (isLeftSlot ? 30 : 70)) / 100;
                outBotY = cDstY + (cDstH * 48) / 100;
            } else {
                const int cDstW = std::max(tilePx, static_cast<int>(std::round(pFootW * 0.82f)));
                const int cDstH = std::max(tilePx, static_cast<int>(std::round(pFootH * 0.84f)));
                const int cDstX = pScreenX + (pFootW - cDstW) / 2;
                const int cBotY = pFootBotY - static_cast<int>(std::round(0.12f * tilePx));
                const int cDstY = cBotY - cDstH;
                const bool isTopSlot = (item.ty < parent->ty + 2);
                outCx = cDstX + cDstW / 2;
                outBotY = cDstY + (cDstH * (isTopSlot ? 34 : 68)) / 100;
            }
            return true;
        }
        if (isFridgeId(parent->catalogId)) {
            // Centered cleanly on top of rescaled fridge / fridge_slim flat top lid
            const ui::Image* fridgeSpr = getEmbeddedSprite(parent->catalogId);
            const float maxW = (parent->catalogId == "fridge_slim") ? (1.10f * tilePx) : (1.8125f * tilePx);
            const float maxH = (parent->catalogId == "fridge_slim") ? (1.50f * tilePx) : (1.5625f * tilePx);
            int fDstW = static_cast<int>(std::round(maxW));
            int fDstH = static_cast<int>(std::round(maxH));
            if (fridgeSpr && fridgeSpr->w > 0 && fridgeSpr->h > 0) {
                const float sc = std::min(maxW / static_cast<float>(fridgeSpr->w),
                                          maxH / static_cast<float>(fridgeSpr->h));
                fDstW = std::max(12, static_cast<int>(std::round(fridgeSpr->w * sc)));
                fDstH = std::max(16, static_cast<int>(std::round(fridgeSpr->h * sc)));
            }
            const int wallSnug = (parent->ty > 0 && parent->ty <= 2)
                                     ? static_cast<int>(std::round(0.45f * tilePx))
                                     : static_cast<int>(std::round(0.16f * tilePx));
            const int fTopY = (pFootBotY - wallSnug) - fDstH;
            outCx = pScreenX + pFootW / 2;
            outBotY = fTopY + std::max(2, (fDstH * 16) / 100);
            return true;
        }
        if (isRoundTableId(parent->catalogId)) {
            // Centered cleanly in the middle of the circular tabletop
            const ui::Image* tblSpr = getEmbeddedSprite(parent->catalogId);
            const int tDstW = pFootW;
            const int tDstH = tblSpr ? std::max(tilePx, (tDstW * tblSpr->h) / tblSpr->w) : pFootH;
            const int tDstY = pScreenY + (pFootH - tDstH) / 2;
            outCx = pScreenX + pFootW / 2;
            outBotY = tDstY + (tDstH * 47) / 100;
            return true;
        }
        if (parent->catalogId == "tv_rack") {
            const int rDstW = std::max(tilePx, static_cast<int>(std::round(3.875f * tilePx)));
            const int rDstH = std::max(tilePx, static_cast<int>(std::round(1.375f * tilePx)));
            const int rDstX = pScreenX + (pFootW - rDstW) / 2;
            const int wallSnug = (parent->ty > 0 && parent->ty <= 2)
                                     ? static_cast<int>(std::round(0.48f * tilePx))
                                     : static_cast<int>(std::round(0.18f * tilePx));
            const int rTopY = (pFootBotY - wallSnug) - rDstH;
            const float slotFrac = (static_cast<float>(item.tx - parent->tx) + 0.5f) / static_cast<float>(std::max(1, pw));
            outCx = rDstX + static_cast<int>(std::round((0.14f + slotFrac * 0.72f) * static_cast<float>(rDstW)));
            outBotY = rTopY + (rDstH * ((isConsolePropId(id) || isGamepadPropId(id)) ? 33 : 28)) / 100;
            return true;
        }
        return false;
    };

    if (isWallTvId(id)) {
        // Wall-mounted 4K TV (~0.76x = ~122 world px wide), centered cleanly above lowered tv_rack with ceiling breathing room
        const int dstW = std::max(tilePx, static_cast<int>(std::round(3.8125f * tilePx)));
        const int dstH = std::max(tilePx, (dstW * spr->h) / std::max(1, spr->w));
        const int dstX = screenX + (footW - dstW) / 2;
        const float botOffsetTiles = (spec && spec->behavior.model == TvModel::Cinema) ? 0.84f : 0.74f;
        const int dstBotY = screenY + static_cast<int>(std::round(botOffsetTiles * tilePx));
        dst = {dstX, dstBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
        if (allowScreenAnim && (item.usesLeft > 0 || tvFrame)) {
            drawTvWallScreenOverlay(canvas, id, dst, nowSeconds, alpha, tvFrame, item.appearance.get());
        }
        if (fonts && tvChannel) {
            constexpr int textSize = 24;
            const int labelWidth = fonts->semibold.measure(tvChannel, textSize) + 32;
            const ui::Rect label{dst.x + (dst.w - labelWidth) / 2, dst.y + dst.h + 12, labelWidth, 38};
            canvas.fillRect(label, ui::rgba(22, 28, 40, 224), 10);
            fonts->semibold.draw(canvas, tvChannel, label.x + 16,
                                 fonts->semibold.centeredY(label.y, label.h, textSize),
                                 textSize, ui::rgba(255, 255, 255));
        }
    } else if (id == "trophy_wall") {
        // Wall-mounted illuminated trophy showcase (~0.78x = ~125 world px wide) hanging cleanly above the baseboard
        const int dstW = std::max(tilePx, static_cast<int>(std::round(footW * 0.78f)));
        const int dstH = std::max(tilePx, (dstW * spr->h) / std::max(1, spr->w));
        const int dstX = screenX + (footW - dstW) / 2;
        const int dstBotY = screenY + static_cast<int>(std::round(1.18f * tilePx));
        dst = {dstX, dstBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
    } else if (id == "tv_rack" || id == "tv_console") {
        // Low-profile gamer TV rack (~124 x 44 world px, waist/chest height matching concept art!)
        const int dstW = std::max(tilePx, static_cast<int>(std::round(3.875f * tilePx)));
        const int dstH = (id == "tv_rack")
                             ? std::max(tilePx, static_cast<int>(std::round(1.375f * tilePx)))
                             : std::max(tilePx, (dstW * spr->h) / std::max(1, spr->w));
        const int dstX = screenX + (footW - dstW) / 2;
        const float snugTiles = (item.ty > 0 && item.ty <= 2) ? ((id == "tv_rack") ? 0.48f : 0.42f) : 0.18f;
        const int anchorBotY = footBotY - static_cast<int>(std::round(snugTiles * tilePx));
        dst = {dstX, anchorBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, flipX);
        if (id == "tv_rack") {
            if (const PlacedItem* console = map.findRackConsole(item.uid)) {
                if (const ui::Image* art = getEmbeddedSprite(console->catalogId)) {
                    const int maxW = std::max(1, dst.w * 36 / 100);
                    const int maxH = std::max(1, dst.h * 43 / 100);
                    const int w = std::min(maxW, maxH * art->w / std::max(1, art->h));
                    const int h = std::max(1, w * art->h / std::max(1, art->w));
                    drawScaledImage(canvas, *art, {dst.x + (dst.w - w) / 2,
                                                  dst.y + dst.h * 84 / 100 - h, w, h},
                                    alpha, false);
                }
            }
        }
    } else if (id.starts_with("cab_")) {
        const int width = tilePx * 7 / 4;
        const int height = width * 3 / 2;
        dst = {screenX + (footW - width) / 2, footBotY - height - tilePx / 8, width, height};
        drawScaledImage(canvas, *spr, dst, alpha);
        return;
    } else if (id == "arcade_kart") {
        // Compact PSBox Kart arcade (~48 x 92 world px): controls at waist/hands, screen at avatar eye level!
        const float maxW = 1.625f * tilePx; // 52 world px max
        const float maxH = 2.875f * tilePx; // 92 world px target height
        const float sc = std::min(maxW / static_cast<float>(std::max(1, spr->w)),
                                  maxH / static_cast<float>(std::max(1, spr->h)));
        const int dstW = std::max(16, static_cast<int>(std::round(spr->w * sc)));
        const int dstH = std::max(tilePx, static_cast<int>(std::round(spr->h * sc)));
        const int wallSnug = (item.ty > 0 && item.ty <= 2)
                                 ? static_cast<int>(std::round(0.36f * tilePx))
                                 : static_cast<int>(std::round(0.12f * tilePx));
        const int anchorBotY = footBotY - wallSnug;
        dst = {screenX + (footW - dstW) / 2, anchorBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, flipX);
        // Map both exclusive edges with the same nearest-neighbor rule as the cabinet blit (x=18..74, y=42..84).
        const auto edgeX = [&](int x) { return dst.x + (x * dst.w + 91) / 92; };
        const auto edgeY = [&](int y) { return dst.y + (y * dst.h + 174) / 175; };
        const ui::Rect crt{edgeX(18), edgeY(42), edgeX(74) - edgeX(18), edgeY(84) - edgeY(42)};
        if (!allowScreenAnim) {
            // Powered-off CRT glass (Shop preview / thumbnails): no Mode-7 attract animation.
            canvas.fillRect(crt, applyAlpha(ui::rgba(14, 18, 28), alpha), 2);
            canvas.fillRect({crt.x + 2, crt.y + 2, std::max(1, crt.w / 3), std::max(1, crt.h / 6)},
                            applyAlpha(ui::rgba(148, 163, 184, 34), alpha), 1);
        } else {
            ui::Image frame;
            frame.w = 56;
            frame.h = 42;
            frame.px.resize(static_cast<size_t>(frame.w * frame.h), ui::rgba(58, 106, 190));
            // Clean artifact-free Mode-7 attract preview: crisp sky, stadium horizon, lush green grass,
            // red/white rumble curbs, and smooth curving asphalt road (zero deformed boost-pad/barrier blocks!).
            const float scrollArc = nowSeconds * 168.0f;
            const float roadCurve = 10.5f * std::sin(nowSeconds * 0.85f) + 4.5f * std::sin(nowSeconds * 0.41f + 1.1f);
            for (int y = 0; y < frame.h; ++y) {
                if (y < 11) {
                    const ui::Color skyCol = (y < 4) ? ui::rgba(52, 98, 184)
                                           : ((y < 9) ? ui::rgba(82, 138, 218) : ui::rgba(40, 114, 72));
                    for (int x = 0; x < frame.w; ++x) {
                        frame.px[static_cast<size_t>(y * frame.w + x)] = skyCol;
                    }
                    continue;
                }
                const float rowT = static_cast<float>(y - 11) / 30.0f;
                const float depth = 250.0f / (static_cast<float>(y) - 9.2f);
                const float arc = scrollArc + depth;
                const int band = (static_cast<int>(std::floor(arc * 0.085f)) & 1);
                const float centerShift = (1.0f - rowT) * (1.0f - rowT) * roadCurve;
                const float halfRoad = 6.8f + rowT * 17.8f;
                const float curbWidth = std::max(1.2f, 0.95f + rowT * 2.3f);
                const float edgeLineW = std::max(0.85f, rowT * 1.35f);
                for (int x = 0; x < frame.w; ++x) {
                    const float dx = (static_cast<float>(x) - 27.5f) - centerShift;
                    const float adx = std::fabs(dx);
                    ui::Color col;
                    if (adx <= halfRoad) {
                        if (adx < 0.75f && band == 0 && y > 14) {
                            col = ui::rgba(234, 240, 248);
                        } else if (adx >= halfRoad - edgeLineW) {
                            col = ui::rgba(214, 222, 236);
                        } else {
                            col = band ? ui::rgba(66, 72, 88) : ui::rgba(74, 80, 96);
                        }
                    } else if (adx <= halfRoad + curbWidth) {
                        col = band ? ui::rgba(230, 54, 68) : ui::rgba(246, 248, 252);
                    } else {
                        col = band ? ui::rgba(46, 138, 72) : ui::rgba(58, 154, 82);
                    }
                    frame.px[static_cast<size_t>(y * frame.w + x)] = col;
                }
            }
            // Preserve 1px dark curved CRT tube corners matching arcade_kart.png bezel (x=18..73, y=42..83).
            const ui::Color bezelCorner = ui::rgba(14, 10, 26);
            frame.px[0] = bezelCorner;
            frame.px[static_cast<size_t>(frame.w - 1)] = bezelCorner;
            frame.px[static_cast<size_t>((frame.h - 1) * frame.w)] = bezelCorner;
            frame.px[static_cast<size_t>(frame.h * frame.w - 1)] = bezelCorner;

            drawScaledImage(canvas, frame, crt, alpha, false);
            const float sway = std::sin(nowSeconds * 1.7f);
            auto drawRacer = [&](const char* sprite, ui::Rect crop, float center, int top, int w, int h,
                                 ui::Color helmetColor) {
                const auto* kartImage = getEmbeddedSprite(sprite);
                if (!kartImage) return;
                const ui::Rect car{crt.x + static_cast<int>((center - 0.5f * w) * crt.w / frame.w),
                                   crt.y + top * crt.h / frame.h,
                                   std::max(1, w * crt.w / frame.w), std::max(1, h * crt.h / frame.h)};
                blitScaledSubImage(canvas, *kartImage, crop, car, alpha);
                const int helmetW = std::max(1, car.w / 3);
                canvas.fillRect({car.x + (car.w - helmetW) / 2, car.y + car.h / 4,
                                 helmetW, std::max(1, car.h / 3)}, applyAlpha(helmetColor, alpha));
            };
            // Crop the transparent margins of the 64x64 sprites before scaling to CRT pixels.
            const float curveLead = -0.32f * roadCurve;
            drawRacer("kart_ne", {3, 10, 57, 46}, 25.5f + curveLead - 3.8f * sway, 18, 6, 5, ui::rgba(250, 190, 60));
            drawRacer("kart_n", {10, 13, 43, 40}, 28.0f + 2.6f * sway, 28, 12, 10, ui::rgba(62, 218, 246));
            for (int y = 1; y < crt.h; y += 3)
                canvas.fillRect({crt.x, crt.y + y, crt.w, 1}, applyAlpha(ui::rgba(0, 0, 0, 26), alpha));
        }
    } else if (isFridgeId(id)) {
        // Low shoulder/chest-height gamer mini-fridges (fridge_slim ~35x48, fridge double ~58x50 world px)
        const float maxW = (id == "fridge_slim") ? (1.10f * tilePx) : (1.8125f * tilePx);
        const float maxH = (id == "fridge_slim") ? (1.50f * tilePx) : (1.5625f * tilePx);
        const float sc = std::min(maxW / static_cast<float>(std::max(1, spr->w)),
                                  maxH / static_cast<float>(std::max(1, spr->h)));
        const int dstW = std::max(12, static_cast<int>(std::round(spr->w * sc)));
        const int dstH = std::max(16, static_cast<int>(std::round(spr->h * sc)));
        const int wallSnug = (item.ty > 0 && item.ty <= 2)
                                 ? static_cast<int>(std::round(0.45f * tilePx))
                                 : static_cast<int>(std::round(0.16f * tilePx));
        const int anchorBotY = footBotY - wallSnug;
        dst = {screenX + (footW - dstW) / 2, anchorBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, flipX);
    } else if (id == "bookshelf") {
        // Bookshelf rescaled ~0.80x..0.85x (~55 x <=84 world px), centered horizontally & snug against wall
        const float maxW = 1.72f * tilePx;
        const float maxH = 2.62f * tilePx;
        const float sc = std::min(maxW / static_cast<float>(std::max(1, spr->w)),
                                  maxH / static_cast<float>(std::max(1, spr->h)));
        const int dstW = std::max(tilePx, static_cast<int>(std::round(spr->w * sc)));
        const int dstH = std::max(tilePx, static_cast<int>(std::round(spr->h * sc)));
        const int wallSnug = (item.ty > 0 && item.ty <= 2)
                                 ? static_cast<int>(std::round(0.42f * tilePx))
                                 : static_cast<int>(std::round(0.16f * tilePx));
        const int anchorBotY = footBotY - wallSnug;
        dst = {screenX + (footW - dstW) / 2, anchorBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, flipX);
    } else if (id == "window_city" || id == "window_rain") {
        // Hollow windows anchored cleanly ABOVE the baseboard (baseY <= wallBaseTop) with animated backdrop behind frame
        const bool isRain = (id == "window_rain");
        const float wTiles = isRain ? 3.05f : 3.45f;
        const int dstW = std::max(footW, static_cast<int>(std::round(wTiles * tilePx)));
        const int dstH = std::max(tilePx, (dstW * spr->h) / spr->w);
        const int dstX = screenX + (footW - dstW) / 2;
        const int dstBotY = screenY + static_cast<int>(std::round((isRain ? 0.68f : 0.62f) * tilePx));
        const int dstY = dstBotY - dstH;
        dst = {dstX, dstY, dstW, dstH};

        const ui::Rect hole = windowGlassBounds(dst, *spr, isRain);
        if (isRain) {
            drawRainWindowBackdrop(canvas, hole, nowSeconds, alpha);
        } else {
            drawCityWindowBackdrop(canvas, hole, nowSeconds, alpha);
        }
        drawScaledImage(canvas, *spr, dst, alpha, false);
        drawWindowDecorOverlay(canvas, dst, style, nowSeconds, alpha, item.closed);
    } else if (id == "neon_sign") {
        const int dstW = footW;
        const int dstH = std::max(tilePx / 2, (dstW * spr->h) / spr->w);
        dst = {screenX, screenY - tilePx - dstH / 2, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
    } else if (id == "rug_blue" || id == "rug_emerald") {
        // Render 1:1 with rotated grid footprint (cached 90-degree pixel rotation when item.rot % 2 != 0!)
        auto rugOwner = getRotatedRugSprite(spr, spriteKey, item.primaryColor, item.rot);
        dst = rugFootprint.w > 0 ? rugFootprint : ui::Rect{screenX, screenY, footW, footH};
        drawScaledImage(canvas, *(rugOwner ? rugOwner.get() : spr), dst, alpha, false);
    } else if (isSofaId(id)) {
        // Concept-art proportioned 3-seat sofa (~0.785x -> ~126 x 57 world px horizontal, below avatar head!)
        constexpr float kSofaScale = 0.785f;
        const bool isVert = ((item.rot % 2) != 0);
        const int dstW = std::max(tilePx, static_cast<int>(std::round(footW * kSofaScale)));
        const int dstH = std::max(tilePx, (dstW * spr->h) / std::max(1, spr->w));
        const int botInset = static_cast<int>(std::round((isVert ? 0.18f : 0.06f) * tilePx));
        dst = {screenX + (footW - dstW) / 2, (footBotY - botInset) - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, flipX);
    } else if (id == "counter") {
        // Rescaled food counter (~0.84x width, ~44 world px waist-height tabletop)
        const bool horiz = ((item.rot % 2) == 0);
        const int dstW = std::max(tilePx, static_cast<int>(std::round(footW * (horiz ? 0.84f : 0.82f))));
        const int dstH = horiz ? std::max(tilePx, static_cast<int>(std::round(1.38f * tilePx)))
                               : std::max(tilePx, static_cast<int>(std::round(footH * 0.84f)));
        const int botInset = static_cast<int>(std::round((horiz ? 0.14f : 0.12f) * tilePx));
        dst = {screenX + (footW - dstW) / 2, (footBotY - botInset) - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
    } else if (id == "table_tcg") {
        // Dedicated PSBox TCG 3x2 table — full size preserved per round-table rule!
        dst = {screenX, screenY, footW, footH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
    } else if (isRoundTableId(id)) {
        // Modular 3x2 empty round table centered cleanly over its 3x2 solid grid footprint
        const int dstW = footW;
        const int dstH = std::max(tilePx, (dstW * spr->h) / spr->w);
        const int dstX = screenX + (footW - dstW) / 2;
        const int dstY = screenY + (footH - dstH) / 2;
        dst = {dstX, dstY, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
    } else if (isSingleSeatId(id)) {
        // Concept-art 1x1 stools & 4-direction rotatable backrest chairs sized proportionally to 3x2 round tables.
        // Shared via computeStoolDrawRect() with Y-sorting and seated-avatar anchoring.
        dst = computeStoolDrawRect(item, map, screenX, screenY, tilePx, spr->w, spr->h);
        drawScaledImage(canvas, *spr, dst, alpha, flipX);
    } else if (isCardGameId(id)) {
        // Modular 3x2 card game overlay (game_uno, game_poker, game_tcg) dead-center inside the flat circular tabletop!
        int cx = screenX + footW / 2;
        int cy = screenY + (footH * 28) / 100;
        if (item.onSurface && !item.parentUid.empty()) {
            if (const PlacedItem* parent = map.findPlacedByUid(item.parentUid)) {
                const int pScreenX = screenX - (item.tx - parent->tx) * tilePx;
                const int pScreenY = screenY - (item.ty - parent->ty) * tilePx;
                const auto [pw, ph] = rotatedItemDims(parent->catalogId, parent->rot);
                const ui::Image* tblSpr = getEmbeddedSprite(parent->catalogId);
                const int tDstW = pw * tilePx;
                const int tDstH = tblSpr ? std::max(tilePx, (tDstW * tblSpr->h) / tblSpr->w) : (ph * tilePx);
                const int tDstY = pScreenY + (ph * tilePx - tDstH) / 2;
                cx = pScreenX + tDstW / 2;
                cy = tDstY + (tDstH * 315) / 1000;
            }
        }

        const int rStates = itemRotationStates(id);
        const int mode = ((item.rot % rStates) + rStates) % rStates;

        if (id == "game_tcg") {
            const bool isEW = (mode >= 3);
            const int subMode = mode % 3; // 0=Dynamic, 1=1P, 2=2P
            const ui::Image* baseSpr = getEmbeddedSprite(isEW ? "game_tcg_base_v" : "game_tcg_base");
            if (!baseSpr) return;
            const int dstW = static_cast<int>(std::round(1.44f * tilePx));
            const int dstH = std::max(16, (dstW * baseSpr->h) / baseSpr->w);
            const int tcgCy = cy + (item.onSurface ? static_cast<int>(std::round(0.03f * tilePx)) : 0);
            dst = {cx - dstW / 2, tcgCy - dstH / 2, dstW, dstH};
            drawScaledImage(canvas, *baseSpr, dst, alpha, false);

            bool showA = false; // South (N/S) or East (E/W)
            bool showB = false; // North (N/S) or West (E/W)
            if (subMode == 0) {
                showA = (activeTableSides & (isEW ? kTableSideEast : kTableSideSouth)) != 0;
                showB = (activeTableSides & (isEW ? kTableSideWest : kTableSideNorth)) != 0;
            } else if (subMode == 1) {
                showA = true;
            } else {
                showA = true;
                showB = true;
            }
            if (showA) {
                if (const ui::Image* s = getEmbeddedSprite(isEW ? "game_tcg_e" : "game_tcg_s")) {
                    drawScaledImage(canvas, *s, dst, alpha, false);
                }
            }
            if (showB) {
                if (const ui::Image* s = getEmbeddedSprite(isEW ? "game_tcg_w" : "game_tcg_n")) {
                    drawScaledImage(canvas, *s, dst, alpha, false);
                }
            }
        } else {
            const std::string prefix = (id == "game_poker") ? "game_poker_" : "game_uno_";
            const ui::Image* baseSpr = getEmbeddedSprite(prefix + "base");
            if (!baseSpr) return;
            const int dstW = static_cast<int>(std::round(1.94f * tilePx));
            const int dstH = std::max(tilePx, (dstW * baseSpr->h) / baseSpr->w);
            const int cardCy = cy + (item.onSurface ? static_cast<int>(std::round(0.04f * tilePx)) : 0);
            dst = {cx - dstW / 2, cardCy - dstH / 2, dstW, dstH};
            drawScaledImage(canvas, *baseSpr, dst, alpha, false);

            uint8_t sides = 0;
            if (mode == 0 || ((id == "game_uno" || id == "game_poker") && activeTableSides)) {
                sides = activeTableSides;
            } else if (mode == 1) {
                sides = kTableSideSouth;
            } else if (mode == 2) {
                sides = kTableSideNorth | kTableSideSouth;
            } else if (mode == 3) {
                sides = kTableSideNorth | kTableSideSouth | kTableSideWest;
            } else {
                sides = kTableSideNorth | kTableSideSouth | kTableSideWest | kTableSideEast;
            }
            if (sides & kTableSideNorth) {
                if (const ui::Image* s = getEmbeddedSprite(prefix + "n")) drawScaledImage(canvas, *s, dst, alpha, false);
            }
            if (sides & kTableSideSouth) {
                if (const ui::Image* s = getEmbeddedSprite(prefix + "s")) drawScaledImage(canvas, *s, dst, alpha, false);
            }
            if (sides & kTableSideWest) {
                if (const ui::Image* s = getEmbeddedSprite(prefix + "w")) drawScaledImage(canvas, *s, dst, alpha, false);
            }
            if (sides & kTableSideEast) {
                if (const ui::Image* s = getEmbeddedSprite(prefix + "e")) drawScaledImage(canvas, *s, dst, alpha, false);
            }
        }
    } else if (isPlantId(id)) {
        const float wTiles = (id == "plant_snake") ? 0.95f : 1.50f;
        const int dstW = static_cast<int>(std::round(wTiles * tilePx));
        const int dstH = std::max(tilePx, (dstW * spr->h) / spr->w);
        const int wallSnug = (!item.onSurface && item.ty == 3) ? static_cast<int>(std::round(0.24f * tilePx)) : 0;
        int drawCx = screenX + footW / 2;
        int anchorBotY = footBotY - wallSnug;
        resolveSurfaceAnchor(drawCx, anchorBotY);
        dst = {drawCx - dstW / 2, anchorBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
    } else if (isLampId(id)) {
        // Sleek concept-art floor & neon lamps (~72..74 world px height; snug against baseboard at ty == 2!)
        const float hTiles = (id == "lamp_neon") ? 2.25f
                           : (item.onSurface ? 1.85f : ((id == "lamp_tripod") ? 2.32f : 2.30f));
        const int dstH = std::max(tilePx, static_cast<int>(std::round(hTiles * tilePx)));
        const int dstW = std::max(10, (dstH * spr->w) / std::max(1, spr->h));
        int wallSnug = 0;
        if (!item.onSurface) {
            if (item.ty == 2) {
                wallSnug = static_cast<int>(std::round(0.18f * tilePx)); // Base touches ty ~ 2.82 right below 2.60 baseboard!
            } else if (item.ty == 3) {
                wallSnug = static_cast<int>(std::round(0.24f * tilePx));
            }
        }
        int drawCx = screenX + footW / 2;
        int anchorBotY = footBotY - wallSnug;
        resolveSurfaceAnchor(drawCx, anchorBotY);
        dst = {drawCx - dstW / 2, anchorBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
        if (id == "lamp_neon") {
            drawNeonLampRgbOverlay(canvas, dst, item.primaryColor, nowSeconds, alpha);
        }
    } else if (isDrinkSixPackId(id)) {
        int drawCx = screenX + footW / 2;
        int drawBotY = footBotY - tilePx / 12;
        resolveSurfaceAnchor(drawCx, drawBotY);
        drawDrinkSixPack(canvas, fonts, *spr, spec, drawCx, drawBotY, tilePx, item.usesLeft, item.onSurface, alpha);
    } else {
        // Tabletop items & 1x1 consumables (food_pizza, food_cake, food_choco, food_bread, drink_pack, mini_console, console_*, gamepad_*)
        int drawCx = screenX + footW / 2;
        int drawBotY = footBotY - tilePx / 12;
        const float itemScaleW = isConsolePropId(id)
                                     ? ((spr->h > spr->w) ? 0.48f : 0.86f)
                                     : (isGamepadPropId(id) ? 0.42f : ((id == "mini_console") ? 1.06f : 1.08f));
        resolveSurfaceAnchor(drawCx, drawBotY);

        const int dstW = std::max(12, static_cast<int>(std::round(itemScaleW * tilePx)));
        const int dstH = std::max(12, (dstW * spr->h) / spr->w);
        dst = {drawCx - dstW / 2, drawBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
        if (spec && spec->consumable.enabled && spec->consumable.kind != "food" && item.usesLeft >= 0) {
            drawUsesBadge(canvas, fonts, dst.x + 4, dst.y - tilePx / 12, std::max(22, (dstW * 3) / 4), item.usesLeft, alpha);
        }
    }
}

namespace {

void drawHeldConsumableAtHand(ui::Canvas& canvas,
                              const ui::Rect& dst,
                              float scale,
                              Facing facing,
                              const HeldConsumable& held,
                              int headDx,
                              int headDy) {
    if (!held.active()) return;
    const bool isFood = held.kind == "food";
    const ui::Image* holdSpr = getEmbeddedSprite(isFood ? held.catalogId + "_portion" : held.catalogId);
    if (!holdSpr && held.kind == "drink") holdSpr = getEmbeddedSprite("drink_pack");

    // Exact 64x64 sprite palm coordinates matching loft_gen_eat_poses.py (hold & eat arms).
    // When Facing::Up (back view), the drink is held in the SAME physical arm (screen-LEFT,
    // mirrored from screen-RIGHT in Front view) and drawn BEHIND the body so only a subtle
    // sliver peeks out past the left arm while holding, and tucks behind the body when sipping!
    const bool isSide = (facing == Facing::Left || facing == Facing::Right);
    const bool isBack = (facing == Facing::Up);
    float handSx = 42.0f;
    float handSy = 37.5f;
    if (isBack) {
        handSx = held.sipping ? 28.5f : 22.5f;
        handSy = held.sipping ? 31.0f : 39.5f;
    } else if (isSide) {
        handSx = held.sipping ? 21.5f : 20.0f;
        handSy = held.sipping ? 30.5f : 36.5f;
    } else {
        handSx = held.sipping ? 38.5f : 42.0f;
        handSy = held.sipping ? 31.0f : 37.5f;
    }

    const bool onLeft = (facing == Facing::Left || facing == Facing::Up);
    const float effSx = (facing == Facing::Right)
                            ? (static_cast<float>(kAvW - 1) - (handSx + static_cast<float>(headDx)))
                            : (handSx + static_cast<float>(headDx));
    const float effSy = handSy + static_cast<float>(headDy);
    const int handPxX = dst.x + static_cast<int>(std::round((effSx * static_cast<float>(dst.w)) / static_cast<float>(kAvW)));
    const int handPxY = dst.y + static_cast<int>(std::round((effSy * static_cast<float>(dst.h)) / static_cast<float>(kAvH)));
    const int inwardSign = onLeft ? +1 : -1;

    if (holdSpr && isDrinkSixPackId(held.catalogId)) {
        const bool isJuice = (holdSpr->w * 100) / std::max(1, holdSpr->h) >= 66;
        const int ih = std::max(11, static_cast<int>(std::round(17.5f * scale)));
        const int iw = std::max(7, (ih * holdSpr->w) / std::max(1, holdSpr->h));
        const int nudgeX = isBack ? 0
                                  : (held.sipping
                                         ? static_cast<int>(std::round((isSide ? 2.5f : 3.5f) * scale)) * inwardSign
                                         : static_cast<int>(std::round(1.0f * scale)) * (-inwardSign));
        const int hx = handPxX - iw / 2 + nudgeX;
        const int hy = handPxY - (ih * (held.sipping ? 62 : 70)) / 100;
        const bool flipStraw = isJuice && !onLeft;
        drawScaledImage(canvas, *holdSpr, {hx, hy, iw, ih}, 255, flipStraw);
    } else {
        int iw = std::max(isFood ? 6 : 12, static_cast<int>(std::round((isFood ? 13.0f : 19.0f) * scale)));
        int ih = holdSpr ? std::max(isFood ? 5 : 9, (iw * holdSpr->h) / std::max(1, holdSpr->w)) : iw;
        if (isFood && holdSpr) {
            const int maxHeight = std::max(6, static_cast<int>(std::round(12.0f * scale)));
            if (ih > maxHeight) {
                iw = std::max(1, (maxHeight * holdSpr->w) / std::max(1, holdSpr->h));
                ih = maxHeight;
            }
        }
        const int nudgeX = isBack ? 0
                                  : (held.sipping
                                         ? static_cast<int>(std::round((isSide ? 2.5f : 3.0f) * scale)) * inwardSign
                                         : 0);
        const int hx = handPxX - iw / 2 + nudgeX;
        const int hy = handPxY - (ih * (held.sipping ? 65 : 75)) / 100;
        if (holdSpr) {
            drawScaledImage(canvas, *holdSpr, {hx, hy, iw, ih}, 255, false);
        } else {
            canvas.fillCircle(static_cast<float>(hx + iw / 2), static_cast<float>(hy + ih / 2),
                              iw * 0.4f, held.color);
        }
    }
}

void drawModularAvatarCore(ui::Canvas& canvas,
                           const ui::Fonts* fonts,
                           int centerX,
                           int footY,
                           float scale,
                           const AvatarConfig& cfg,
                           Facing facing,
                           float animPhase,
                           bool moving,
                           bool sitting,
                           const HeldConsumable* held,
                           const std::string& emoteId,
                           bool sittingOnStool,
                           bool deferForegroundHeld,
                           bool onlyDeferredOverlay) {
    if (scale <= 0.05f) return;

    const bool hasHeld = (held && held->active());
    const HeldArmPose armPose = hasHeld
                                    ? (held->sipping ? HeldArmPose::Eat : HeldArmPose::Hold)
                                    : HeldArmPose::None;
    int headDx = 0;
    int headDy = 0;
    std::array<uint32_t, kAvW * kAvH> buf;
    composeModularAvatar(buf, cfg, facing, animPhase, moving, sitting, armPose, &headDx, &headDy);

    ui::Image composed;
    composed.w = kAvW;
    composed.h = kAvH;
    composed.px.assign(buf.begin(), buf.end());

    // 64x64 sprite has ~41px tall chibi inside (y=11..52); targetH = 96*scale yields ~61.5px visible chibi (~1.92 tiles, exact concept-art scale)
    const float targetH = 96.0f * scale;
    const float targetW = targetH * (static_cast<float>(kAvW) / static_cast<float>(kAvH));
    const int dstW = std::max(16, static_cast<int>(std::round(targetW)));
    const int dstH = std::max(16, static_cast<int>(std::round(targetH)));
    const int footOffset = (dstH * kAvFootY) / kAvH;
    // Sofa sitting uses legacy Facing::Up (+8) / other (-2) adjustment; stool sitting passes exact cushion-locked footY directly.
    const int seatAdjustY = (sitting && !sittingOnStool)
                                ? static_cast<int>(std::round(((facing == Facing::Up) ? 8.0f : -2.0f) * scale))
                                : 0;
    const ui::Rect dst{centerX - dstW / 2, footY - footOffset + seatAdjustY, dstW, dstH};

    if (onlyDeferredOverlay) {
        if (!hasHeld || facing == Facing::Up) return;
        // Re-blit ONLY the active outstretched hand/forearm strip ABOVE the table edge,
        // keeping seated legs/hips tucked cleanly UNDER the table!
        ui::Rect armCrop{37, 29, 8, 12}; // Facing::Down (screen-RIGHT arm)
        if (facing == Facing::Left) {
            armCrop = {18, 29, 8, 11};   // Facing::Left (screen-LEFT reaching arm)
        } else if (facing == Facing::Right) {
            armCrop = {38, 29, 8, 11};   // Facing::Right (flipped screen-RIGHT reaching arm)
        }
        const int ax0 = dst.x + (armCrop.x * dst.w) / kAvW;
        const int ay0 = dst.y + (armCrop.y * dst.h) / kAvH;
        const int ax1 = dst.x + ((armCrop.x + armCrop.w) * dst.w) / kAvW;
        const int ay1 = dst.y + ((armCrop.y + armCrop.h) * dst.h) / kAvH;
        blitScaledSubImage(canvas, composed, armCrop,
                           {ax0, ay0, std::max(1, ax1 - ax0), std::max(1, ay1 - ay0)}, 255, false);
        drawHeldConsumableAtHand(canvas, dst, scale, facing, *held, headDx, headDy);
        return;
    }

    if (!sitting) {
        drawEllipticalShadow(canvas, static_cast<float>(centerX), static_cast<float>(footY),
                             dstW * 0.20f, dstW * 0.08f, 255);
    }

    const bool drawHeldBehind = (hasHeld && facing == Facing::Up);
    if (drawHeldBehind) {
        drawHeldConsumableAtHand(canvas, dst, scale, facing, *held, headDx, headDy);
    }

    drawScaledImage(canvas, composed, dst, 255, false);

    if (hasHeld && !drawHeldBehind && !deferForegroundHeld) {
        drawHeldConsumableAtHand(canvas, dst, scale, facing, *held, headDx, headDy);
    }

    if (!emoteId.empty()) {
        // Emotes removed temporarily for future rework.
    }
}

} // namespace

void LoftRenderer::drawModularAvatar(ui::Canvas& canvas,
                                     const ui::Fonts* fonts,
                                     int centerX,
                                     int footY,
                                     float scale,
                                     const AvatarConfig& cfg,
                                     Facing facing,
                                     float animPhase,
                                     bool moving,
                                     bool sitting,
                                     const HeldConsumable* held,
                                     const std::string& emoteId,
                                     bool sittingOnStool) {
    drawModularAvatarCore(canvas, fonts, centerX, footY, scale, cfg, facing,
                          animPhase, moving, sitting, held, emoteId, sittingOnStool,
                          false, false);
}

ui::Image LoftRenderer::renderAvatarSprite(const AvatarConfig& cfg, Facing facing, int size, bool sitting) {
    std::array<uint32_t, kAvW * kAvH> buf{};
    composeModularAvatar(buf, cfg, facing, 0.0f, false, sitting);

    ui::Image out;
    if (size <= 0 || size == kAvW) {
        out.w = kAvW;
        out.h = kAvH;
        out.px.assign(buf.begin(), buf.end());
        return out;
    }

    out.w = size;
    out.h = size;
    out.px.resize(static_cast<size_t>(size) * static_cast<size_t>(size));
    for (int y = 0; y < size; ++y) {
        const int sy = (y * kAvH) / size;
        for (int x = 0; x < size; ++x) {
            const int sx = (x * kAvW) / size;
            out.px[static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)] =
                buf[static_cast<size_t>(sy) * static_cast<size_t>(kAvW) + static_cast<size_t>(sx)];
        }
    }
    return out;
}

void LoftRenderer::drawSofaFrontSprite(ui::Canvas& canvas, ui::Rect dst,
                                       const std::string& catalogId,
                                       ui::Color primaryColor,
                                       ui::Color secondaryColor) {
    if (dst.w <= 0 || dst.h <= 0) return;
    const std::string id = isSofaId(catalogId) ? catalogId : std::string("sofa_leather");
    bool flipX = false;
    const std::string spriteKey = resolveFurnitureSpriteKey(id, 2, flipX);
    const ui::Image* spr = nullptr;
    std::shared_ptr<const ui::Image> sprOwner = getTintedFurnitureSprite(id, spriteKey, primaryColor, secondaryColor, spr);
    if (sprOwner) spr = sprOwner.get();
    if (!spr) spr = getEmbeddedSprite("sofa_leather_h");
    if (!spr) spr = getEmbeddedSprite("sofa_navy_h");
    if (!spr || spr->w <= 0 || spr->h <= 0) return;

    int fw = dst.w;
    int fh = (fw * spr->h) / spr->w;
    if (fh > dst.h) {
        fh = dst.h;
        fw = (fh * spr->w) / spr->h;
    }
    fw = std::max(1, fw);
    fh = std::max(1, fh);
    const ui::Rect fitted{dst.x + (dst.w - fw) / 2, dst.y + (dst.h - fh), fw, fh};
    drawScaledImage(canvas, *spr, fitted, 255, false);
}

const ui::Image* LoftRenderer::embeddedSprite(const std::string& name) {
    return getEmbeddedSprite(name);
}

ui::Image LoftRenderer::renderKartDriverSprite(const AvatarConfig& cfg,
                                               Facing facing,
                                               bool holdWheel,
                                               ui::Color kartPrimary,
                                               ui::Color kartSecondary,
                                               bool matchKartSuit) {
    AvatarConfig d = cfg;
    if (matchKartSuit) {
        d.outfitStyle = "jacket";
        d.outfitColor = kartPrimary;
        d.pantsStyle = "jeans";
        d.pantsColor = ui::rgba(32, 38, 52);
    }

    const HeldArmPose pose = holdWheel ? HeldArmPose::Hold : HeldArmPose::None;
    std::array<uint32_t, kAvW * kAvH> buf{};
    composeModularAvatar(buf, d, facing, 0.0f, false, /*sitting=*/true, pose,
                         nullptr, nullptr, matchKartSuit ? kartSecondary : 0);

    ui::Image out;
    out.w = kAvW;
    out.h = kAvH;
    out.px.assign(buf.begin(), buf.end());
    return out;
}

void LoftRenderer::drawScaledSubImage(ui::Canvas& canvas,
                                      const ui::Image& img,
                                      ui::Rect src,
                                      ui::Rect dst,
                                      uint8_t alpha) {
    blitScaledSubImage(canvas, img, src, dst, alpha, false);
}

void LoftRenderer::drawAvatarPartThumbnail(ui::Canvas& canvas,
                                           ui::Rect box,
                                           const AvatarConfig& baseCfg,
                                           const std::string& category,
                                           const std::string& optionId) {
    if (box.w <= 0 || box.h <= 0) return;
    ClipGuard clip(canvas, box);

    const bool isFaceCloseUp = (category == "eye" || category == "mouth");
    const ui::Color bg = isFaceCloseUp ? ui::rgba(28, 38, 58) : ui::rgba(20, 26, 40);
    canvas.fillRect(box, bg, 8);
    if (isFaceCloseUp && box.w > 12 && box.h > 12) {
        canvas.fillRect({box.x + 4, box.y + 4, box.w - 8, box.h - 8}, ui::rgba(36, 48, 72, 140), 6);
    }

    AvatarConfig cfg = baseCfg;
    ui::Rect srcCrop{16, 6, 32, 32};

    if (category == "eye") {
        cfg.hairStyle = "bald";
        cfg.mouthStyle = "none";
        cfg.accessoryStyle = "none";
        cfg.eyeStyle = optionId;
        // Frame cheek/ear/chin contour cleanly around brows & eyes for clear spatial orientation
        srcCrop = {19, 15, 26, 18};
    } else if (category == "mouth") {
        cfg.hairStyle = "bald";
        cfg.eyeStyle = "none";
        cfg.accessoryStyle = "none";
        cfg.mouthStyle = optionId;
        // Frame full cheek & jaw/chin contour around mouth, with gentle reference eyes blended below
        srcCrop = {20, 19, 24, 14};
    } else if (category == "hair") {
        cfg.hairStyle = optionId;
        cfg.accessoryStyle = "none";
        srcCrop = {14, 5, 36, 36};
    } else if (category == "accessory") {
        cfg.accessoryStyle = optionId;
        srcCrop = (optionId == "santa_beard") ? ui::Rect{17, 16, 30, 24} : ui::Rect{15, 7, 34, 24};
    } else if (category == "costume") {
        cfg.outfitStyle = optionId;
        if (!isFullCostumeOutfit(baseCfg.outfitStyle)) {
            cfg.outfitColor = ui::rgba(220, 38, 38);
        }
        srcCrop = {14, 6, 36, 48};
    } else if (category == "outfit") {
        cfg.outfitStyle = optionId;
        srcCrop = {17, 27, 30, 20};
    } else if (category == "pants") {
        cfg.pantsStyle = optionId;
        srcCrop = {19, 36, 26, 18};
    } else if (category == "shoe") {
        cfg.shoeStyle = optionId;
        srcCrop = {21, 42, 22, 12};
    }

    std::array<uint32_t, kAvW * kAvH> buf;
    composeModularAvatar(buf, cfg, Facing::Down, 0.0f, false, false);

    // Subtle facial reference guides at soft opacity so close-ups never look like disembodied skin blobs!
    if (category == "eye") {
        if (const ui::Image* refMouth = getEmbeddedSprite("chibi_mouth_calm_f_idle")) {
            for (int i = 0; i < kAvW * kAvH && i < static_cast<int>(refMouth->px.size()); ++i) {
                const uint32_t mp = refMouth->px[static_cast<size_t>(i)];
                const uint8_t ma = ui::alphaOf(mp);
                if (ma > 18) {
                    blendPixel(buf[static_cast<size_t>(i)], mp, static_cast<uint8_t>((ma * 85) / 255));
                }
            }
        }
    } else if (category == "mouth") {
        std::array<uint32_t, kAvW * kAvH> refEyeBuf{};
        if (const ui::Image* refEyes = getEmbeddedSprite("chibi_eyes_classic_f_idle")) {
            blitModularChibiLayer(refEyeBuf, refEyes, baseCfg.eyeColor, false, LayerTintMode::EyeTint);
            for (int i = 0; i < kAvW * kAvH; ++i) {
                const uint32_t ep = refEyeBuf[static_cast<size_t>(i)];
                const uint8_t ea = ui::alphaOf(ep);
                if (ea > 18) {
                    blendPixel(buf[static_cast<size_t>(i)], ep, static_cast<uint8_t>((ea * 75) / 255));
                }
            }
        }
    }
    ui::Image composed;
    composed.w = kAvW;
    composed.h = kAvH;
    composed.px.assign(buf.begin(), buf.end());

    // Aspect-preserving nearest-neighbor fit (zero stretched/squashed pixel art!)
    const int pad = std::max(2, std::min(box.w, box.h) / 18);
    const int availW = std::max(1, box.w - pad * 2);
    const int availH = std::max(1, box.h - pad * 2);
    const float sc = std::min(static_cast<float>(availW) / static_cast<float>(srcCrop.w),
                              static_cast<float>(availH) / static_cast<float>(srcCrop.h));
    const int drawW = std::max(1, static_cast<int>(std::lround(static_cast<float>(srcCrop.w) * sc)));
    const int drawH = std::max(1, static_cast<int>(std::lround(static_cast<float>(srcCrop.h) * sc)));
    const ui::Rect dst{box.x + (box.w - drawW) / 2, box.y + (box.h - drawH) / 2, drawW, drawH};
    blitScaledSubImage(canvas, composed, srcCrop, dst, 255, false);
}

void LoftRenderer::drawHairThumbnail(ui::Canvas& canvas,
                                     ui::Rect box,
                                     const AvatarConfig& baseCfg,
                                     const std::string& hairStyle) {
    drawAvatarPartThumbnail(canvas, box, baseCfg, "hair", hairStyle);
}

void LoftRenderer::drawEyeThumbnail(ui::Canvas& canvas,
                                    ui::Rect box,
                                    const AvatarConfig& baseCfg,
                                    const std::string& eyeStyle) {
    drawAvatarPartThumbnail(canvas, box, baseCfg, "eye", eyeStyle);
}

void LoftRenderer::drawDesignOptionThumbnail(ui::Canvas& canvas,
                                             ui::Rect box,
                                             const std::string& kind,
                                             const std::string& optionId,
                                             const RoomStyle& baseStyle,
                                             float nowSeconds) {
    if (box.w <= 0 || box.h <= 0) return;
    ClipGuard clip(canvas, box);
    canvas.fillRect(box, ui::rgba(20, 26, 40), 8);

    RoomStyle thumbStyle = baseStyle;
    if (kind == "floor") {
        thumbStyle.floorPattern = optionId;
        const int cols = std::max(1, (box.w + 27) / 28);
        const int rows = std::max(1, (box.h + 27) / 28);
        drawFloorRegionScaled(canvas,
                              static_cast<float>(box.x),
                              static_cast<float>(box.y),
                              cols,
                              rows,
                              28.0f,
                              box.w,
                              box.h,
                              thumbStyle);
    } else if (kind == "wall") {
        thumbStyle.wallPattern = optionId;
        drawWallRegionScaled(canvas,
                             static_cast<float>(box.x),
                             box.y,
                             box.w,
                             box.h,
                             static_cast<float>(std::max(10, box.h / 5)),
                             thumbStyle);
    } else if (kind == "winDecor") {
        thumbStyle.windowDecor = optionId;
        drawWallRegionScaled(canvas,
                             static_cast<float>(box.x),
                             box.y,
                             box.w,
                             box.h,
                             static_cast<float>(std::max(10, box.h / 5)),
                             thumbStyle);
        const ui::Image* winSpr = getEmbeddedSprite("window_city");
        if (winSpr && winSpr->w > 0 && winSpr->h > 0) {
            const int pad = std::max(4, std::min(box.w, box.h) / 10);
            const int availW = std::max(8, box.w - pad * 2);
            const int availH = std::max(8, box.h - pad * 2);
            const float sc = std::min(static_cast<float>(availW) / static_cast<float>(winSpr->w),
                                      static_cast<float>(availH) / static_cast<float>(winSpr->h));
            const int dw = std::max(8, static_cast<int>(std::lround(winSpr->w * sc)));
            const int dh = std::max(8, static_cast<int>(std::lround(winSpr->h * sc)));
            const ui::Rect winDst{box.x + (box.w - dw) / 2, box.y + (box.h - dh) / 2, dw, dh};
            const ui::Rect hole = windowGlassBounds(winDst, *winSpr, false);
            drawCityWindowBackdrop(canvas, hole, nowSeconds, 255);
            drawScaledImage(canvas, *winSpr, winDst, 255, false);
            drawWindowDecorOverlay(canvas, winDst, thumbStyle, nowSeconds, 255);
        }
    }
}

void LoftRenderer::drawFurnitureThumbnail(ui::Canvas& canvas,
                                          const ui::Fonts& fonts,
                                          ui::Rect box,
                                          const FurnitureSpec& spec,
                                          float nowSeconds,
                                          ui::Color primaryColor,
                                          ui::Color secondaryColor) {
    if (box.w <= 0 || box.h <= 0) return;
    ClipGuard clip(canvas, box);

    canvas.fillRect(box, ui::rgba(14, 20, 34, 245), 10);
    const int shelfH = std::max(8, (box.h * 26) / 100);
    canvas.fillRect({box.x + 2, box.y + box.h - shelfH, std::max(1, box.w - 4), shelfH - 2},
                    ui::rgba(28, 37, 58, 170), 6);
    canvas.strokeRect(box, ui::rgba(255, 255, 255, 24), 1, 10);

    const int pad = std::max(6, std::min(box.w, box.h) / 10);
    const ui::Rect inner{
        box.x + pad,
        box.y + pad,
        std::max(8, box.w - pad * 2),
        std::max(8, box.h - pad * 2)
    };

    if (isDrinkSixPackId(spec.id)) {
        if (const ui::Image* spr = getEmbeddedSprite(spec.id)) {
            const int tilePx = std::clamp(std::min((inner.w * 100) / 122, (inner.h * 100) / 145), 18, 96);
            const int drawBotY = inner.y + inner.h - std::max(2, tilePx / 16);
            drawDrinkSixPack(canvas, &fonts, *spr, &spec,
                             inner.x + inner.w / 2, drawBotY, tilePx, -1, false, 255);
        }
        return;
    }

    if (spec.id == "tcg_booster_pack") {
        static ui::Image cachedBooster;
        static bool boosterTried = false;
        if (!boosterTried) {
            boosterTried = true;
            std::ifstream f(platform::assetDir() + "/loft/tcg/set01/booster_pack.png", std::ios::binary);
            if (f) {
                std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                int w = 0, h = 0, ch = 0;
                if (unsigned char* rgba = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &ch, 4)) {
                    cachedBooster.w = w;
                    cachedBooster.h = h;
                    cachedBooster.px.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
                    std::memcpy(cachedBooster.px.data(), rgba, static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
                    stbi_image_free(rgba);
                }
            }
        }
        const int bh = std::max(16, inner.h);
        const int bw = std::max(12, (bh * 7) / 10);
        const ui::Rect dst{inner.x + (inner.w - bw) / 2, inner.y + (inner.h - bh) / 2, bw, bh};
        if (cachedBooster.w > 0 && cachedBooster.h > 0) {
            drawScaledImage(canvas, cachedBooster, dst, 255, false);
        } else {
            canvas.fillRect(dst, ui::rgba(30, 58, 138), 4);
            canvas.strokeRect(dst, ui::rgba(250, 204, 21), 2, 4);
        }
        return;
    }

    if (isCardGameId(spec.id)) {
        if (spec.id == "game_tcg") {
            const ui::Image* baseSpr = getEmbeddedSprite("game_tcg_base");
            if (baseSpr && baseSpr->w > 0 && baseSpr->h > 0) {
                const float sc = std::min(static_cast<float>(inner.w) / static_cast<float>(baseSpr->w),
                                          static_cast<float>(inner.h) / static_cast<float>(baseSpr->h));
                const int dw = std::max(8, static_cast<int>(std::lround(baseSpr->w * sc)));
                const int dh = std::max(8, static_cast<int>(std::lround(baseSpr->h * sc)));
                const ui::Rect dst{inner.x + (inner.w - dw) / 2, inner.y + (inner.h - dh) / 2, dw, dh};
                drawScaledImage(canvas, *baseSpr, dst, 255, false);
                if (const ui::Image* s = getEmbeddedSprite("game_tcg_s")) drawScaledImage(canvas, *s, dst, 255, false);
                if (const ui::Image* n = getEmbeddedSprite("game_tcg_n")) drawScaledImage(canvas, *n, dst, 255, false);
            }
        } else {
            const std::string prefix = (spec.id == "game_poker") ? "game_poker_" : "game_uno_";
            const ui::Image* baseSpr = getEmbeddedSprite(prefix + "base");
            if (baseSpr && baseSpr->w > 0 && baseSpr->h > 0) {
                const float sc = std::min(static_cast<float>(inner.w) / static_cast<float>(baseSpr->w),
                                          static_cast<float>(inner.h) / static_cast<float>(baseSpr->h));
                const int dw = std::max(8, static_cast<int>(std::lround(baseSpr->w * sc)));
                const int dh = std::max(8, static_cast<int>(std::lround(baseSpr->h * sc)));
                const ui::Rect dst{inner.x + (inner.w - dw) / 2, inner.y + (inner.h - dh) / 2, dw, dh};
                drawScaledImage(canvas, *baseSpr, dst, 255, false);
                for (const char* side : {"n", "s", "w", "e"}) {
                    if (const ui::Image* s = getEmbeddedSprite(prefix + side)) {
                        drawScaledImage(canvas, *s, dst, 255, false);
                    }
                }
            }
        }
        return;
    }

    bool flipX = false;
    const int previewRot = (isSofaId(spec.id) || isChairId(spec.id)) ? 2 : 0;
    const std::string spriteKey = resolveFurnitureSpriteKey(spec.id, previewRot, flipX);
    const ui::Image* spr = nullptr;
    auto sprOwner = getTintedFurnitureSprite(spec.id, spriteKey, primaryColor, secondaryColor, spr);
    if (sprOwner) spr = sprOwner.get();
    if (!spr || spr->w <= 0 || spr->h <= 0) return;

    const float sc = std::min(static_cast<float>(inner.w) / static_cast<float>(spr->w),
                              static_cast<float>(inner.h) / static_cast<float>(spr->h));
    const int dw = std::max(8, static_cast<int>(std::lround(spr->w * sc)));
    const int dh = std::max(8, static_cast<int>(std::lround(spr->h * sc)));
    const ui::Rect dst{inner.x + (inner.w - dw) / 2, inner.y + (inner.h - dh) / 2, dw, dh};

    if (spec.id == "window_city" || spec.id == "window_rain") {
        const bool isRain = (spec.id == "window_rain");
        const ui::Rect hole = windowGlassBounds(dst, *spr, isRain);
        if (isRain) drawRainWindowBackdrop(canvas, hole, nowSeconds, 255);
        else drawCityWindowBackdrop(canvas, hole, nowSeconds, 255);
    }
    drawScaledImage(canvas, *spr, dst, 255, flipX);
    if (spec.id == "arcade_kart") {
        // Powered-off CRT glass on shop/inventory thumbnails.
        const auto edgeX = [&](int x) { return dst.x + (x * dst.w + 91) / 92; };
        const auto edgeY = [&](int y) { return dst.y + (y * dst.h + 174) / 175; };
        const ui::Rect crt{edgeX(18), edgeY(42), edgeX(74) - edgeX(18), edgeY(84) - edgeY(42)};
        canvas.fillRect(crt, ui::rgba(14, 18, 28), 2);
        canvas.fillRect({crt.x + 2, crt.y + 2, std::max(1, crt.w / 3), std::max(1, crt.h / 6)},
                        ui::rgba(148, 163, 184, 34), 1);
    } else if (spec.id == "lamp_neon") {
        drawNeonLampRgbOverlay(canvas, dst, primaryColor, nowSeconds, 255);
    }
}

void LoftRenderer::drawShopItemPreview(ui::Canvas& canvas,
                                       const ui::Fonts& fonts,
                                       ui::Rect box,
                                       const LoftMap& map,
                                       const std::string& kind,
                                       const std::string& itemId,
                                       float nowSeconds,
                                       ui::Color primaryColor,
                                       ui::Color secondaryColor,
                                       int previewRot) {
    if (box.w <= 0 || box.h <= 0) return;
    ClipGuard clip(canvas, box);

    RoomStyle previewStyle = map.roomStyle();
    if (kind == "floor") previewStyle.floorPattern = itemId;
    else if (kind == "wall") previewStyle.wallPattern = itemId;
    else if (kind == "winDecor") previewStyle.windowDecor = itemId;

    const FurnitureSpec* spec = findFurnitureSpec(itemId);
    const int effRot = (previewRot >= 0) ? previewRot : ((isSofaId(itemId) || isChairId(itemId)) ? 2 : 0);
    const auto [dw, dh] = spec ? rotatedItemDims(itemId, effRot) : std::pair<int, int>{1, 1};

    const int maxTilesW = (itemId == "rug_blue") ? 10 : std::max(4, dw + 1);
    const bool compactSingleTile = (spec != nullptr && dw == 1 && dh == 1 && spec->placement == PlacementType::Floor);
    const int tilePx = compactSingleTile
                           ? std::clamp(std::min(box.w / 4, box.h / 7), 44, 82)
                           : std::clamp(std::min(box.w / maxTilesW, box.h / 9), 26, 56);

    const int wallH = compactSingleTile
                          ? static_cast<int>(std::round(3.0f * tilePx))
                          : static_cast<int>(std::round(4.8f * tilePx));
    drawWallRegion(canvas, box.x, box.y, box.w, tilePx, previewStyle);
    const int floorCols = (box.w + tilePx - 1) / tilePx;
    const int floorRows = std::max(1, (box.h - wallH + tilePx - 1) / tilePx);
    drawFloorRegion(canvas, box.x, box.y + wallH, floorCols, floorRows, tilePx, previewStyle);

    std::vector<LightSource> previewLights;

    if (kind == "winDecor") {
        PlacedItem sampleWin;
        sampleWin.catalogId = "window_city";
        sampleWin.tx = 0;
        sampleWin.ty = 1;
        const auto [ww, wh] = rotatedItemDims("window_city", 0);
        const int sx = box.x + (box.w - ww * tilePx) / 2;
        const int sy = box.y + static_cast<int>(std::round(3.2f * tilePx));
        drawPlacedFurniture(canvas, &fonts, sampleWin, map, previewStyle, sx, sy, tilePx, nowSeconds);
        previewLights.push_back({sx + ww * tilePx * 0.5f, sy + wh * tilePx * 0.5f,
                                 tilePx * 4.2f, 130, 175, 255, 0.72f});
    } else if (spec != nullptr) {
        PlacedItem previewItem;
        previewItem.catalogId = itemId;
        previewItem.rot = effRot;
        previewItem.primaryColor = primaryColor;
        previewItem.secondaryColor = secondaryColor;
        previewItem.usesLeft = isWallTvId(itemId) ? 0
                             : (spec->consumable.enabled ? spec->consumable.maxUses : -1);

        const int previewTilePx = (isConsolePropId(itemId) || isGamepadPropId(itemId)) ? (tilePx * 5) / 2 : tilePx;
        const int itemW = dw * previewTilePx;
        const int itemH = dh * previewTilePx;
        const int sx = box.x + (box.w - itemW) / 2;
        int sy = box.y + wallH + std::max(tilePx / 4, (box.h - wallH - itemH) / 2);
        if (spec->placement == PlacementType::Window) {
            sy = box.y + static_cast<int>(std::round(3.2f * tilePx));
        } else if (spec->placement == PlacementType::Tall) {
            sy = box.y + static_cast<int>(std::round(4.1f * tilePx));
        }

        drawPlacedFurniture(canvas, &fonts, previewItem, map, previewStyle, sx, sy, previewTilePx, nowSeconds,
                            255, 0, {}, nullptr, nullptr, /*allowScreenAnim=*/false);

        if (spec->light.enabled) {
            const float zoomScale = static_cast<float>(tilePx) / static_cast<float>(kTileSize);
            const float rad = std::max(tilePx * 2.5f, static_cast<float>(spec->light.radiusPx) * zoomScale * 1.35f);
            uint8_t lr = rOf(spec->light.tint);
            uint8_t lg = gOf(spec->light.tint);
            uint8_t lb = bOf(spec->light.tint);
            if (itemId == "lamp_neon") {
                RgbTriplet mainC{}, topC{};
                resolveNeonLampColors(primaryColor, nowSeconds, mainC, topC);
                lr = mainC.r;
                lg = mainC.g;
                lb = mainC.b;
                previewLights.push_back({sx + itemW * 0.5f, sy + itemH * 0.65f, rad, lr, lg, lb, 1.30f});
                previewLights.push_back({sx + itemW * 0.5f, sy - tilePx * 0.9f, rad * 0.95f, lr, lg, lb, 1.25f});
            } else {
                if (itemId == "table_neon" && secondaryColor != 0) {
                    lr = rOf(secondaryColor);
                    lg = gOf(secondaryColor);
                    lb = bOf(secondaryColor);
                }
                previewLights.push_back({sx + itemW * 0.5f,
                                         sy + itemH * 0.5f,
                                         rad,
                                         lr, lg, lb,
                                         static_cast<float>(ui::alphaOf(spec->light.tint)) / 255.0f});
            }
        }
    }

    if (!previewLights.empty() || !map.wallet().roomLightOn) {
        if (previewLights.empty()) {
            previewLights.push_back({box.x + box.w * 0.5f, box.y + box.h * 0.5f,
                                     static_cast<float>(std::max(box.w, box.h)) * 0.6f,
                                     210, 215, 235, 0.6f});
        }
        applyDynamicLighting(canvas, box, previewLights, false);
    }
}

void LoftRenderer::renderRoom(ui::Canvas& canvas,
                              const ui::Fonts& fonts,
                              const LoftMap& map,
                              const LoftAvatar& player,
                              const RoomStyle& activeStyle,
                              const AvatarConfig& activeAvatarCfg,
                              float cameraX,
                              float cameraY,
                              float zoom,
                              float nowSeconds,
                              bool showGrid,
                              const GhostPlacementPreview& ghost,
                              const std::unordered_map<std::string, uint8_t>* activeTableSides, bool inventoryOpen, const PlacedItem* pickup, bool showInteraction,
                              const ui::Image* tvFrame, const LoftPeerAvatar* peer,
                              const char* interactionLabel, const PlacedItem* focusedTv,
                              const char* tvChannel, bool canWatch, const std::vector<const PlacedItem*>& playingTables,
                              const std::vector<const LoftPeerAvatar*>& peers, bool informational,
                              const std::set<std::string>* stakesTableUids,
                              const std::string* privatePokerChipBubble,
                              ui::Rect* outChipBubbleRect,
                              int pendingGiftCount) {
    if (canvas.width() <= 0 || canvas.height() <= 0) return;

    const float effZoom = std::max(0.25f, zoom);
    const float effTilePx = static_cast<float>(kTileSize) * effZoom;
    const int tilePx = std::max(4, static_cast<int>(std::lround(effTilePx)));

    auto worldToScreenX = [&](float wx) -> int {
        return static_cast<int>(std::round((wx - cameraX) * effZoom));
    };
    auto worldToScreenY = [&](float wy) -> int {
        return static_cast<int>(std::round((wy - cameraY) * effZoom));
    };
    auto tileScreenX = [&](float tx) -> int {
        return worldToScreenX(tx * static_cast<float>(kTileSize));
    };
    auto tileScreenY = [&](float ty) -> int {
        return worldToScreenY(ty * static_cast<float>(kTileSize));
    };

    const int roomX = tileScreenX(0.0f);
    const int innerX0 = tileScreenX(1.0f);
    const int innerX1 = tileScreenX(static_cast<float>(map.width() - 1));
    const int roomX1 = tileScreenX(static_cast<float>(map.width()));
    const int innerW = std::max(0, innerX1 - innerX0);
    const int roomW = std::max(0, roomX1 - roomX);
    const int leftWallW = std::max(1, innerX0 - roomX);
    const int rightWallW = std::max(1, roomX1 - innerX1);

    const int wallTopY = tileScreenY(-2.2f);
    const int wallBotY = tileScreenY(2.6f);
    const int wallH = std::max(12, wallBotY - wallTopY);
    const int by = tileScreenY(static_cast<float>(map.height() - 1));
    const int roomBotY = tileScreenY(static_cast<float>(map.height()));
    const int botWallH = std::max(1, roomBotY - by);
    const int outerPad = std::max(4, tilePx / 5);

    const int rimThick = std::max(4, tilePx / 3);
    const int frameX = innerX0 - rimThick;
    const int frameW = innerW + rimThick * 2;
    const int topRimH = rimThick;

    const ui::Color wallTrim = ui::rgba(0x2a, 0x31, 0x40);
    const ui::Color wallEdge = ui::rgba(0x14, 0x18, 0x22);
    const ui::Color wallLip = ui::rgba(0x47, 0x52, 0x66);

    auto drawStaticShellOn = [&](ui::Canvas& dst, float camX, float camY) {
        auto sX = [&](float tx) -> int {
            return static_cast<int>(std::round((tx * static_cast<float>(kTileSize) - camX) * effZoom));
        };
        auto sY = [&](float ty) -> int {
            return static_cast<int>(std::round((ty * static_cast<float>(kTileSize) - camY) * effZoom));
        };
        const int rX = sX(0.0f);
        const int iX0 = sX(1.0f);
        const int iX1 = sX(static_cast<float>(map.width() - 1));
        const int rX1 = sX(static_cast<float>(map.width()));
        const int iW = std::max(0, iX1 - iX0);
        const int rW = std::max(0, rX1 - rX);
        const int lWW = std::max(1, iX0 - rX);
        const int rWW = std::max(1, rX1 - iX1);
        const int wTopY = sY(-2.2f);
        const int wBotY = sY(2.6f);
        const int wH = std::max(12, wBotY - wTopY);
        const int bY = sY(static_cast<float>(map.height() - 1));
        const int rBotY = sY(static_cast<float>(map.height()));
        const int bWH = std::max(1, rBotY - bY);
        const int fX = iX0 - rimThick;
        const int fW = iW + rimThick * 2;

        // Outer dark architectural bezel (#141822 + flush #2a3140 wall rim with zero corner overhang)
        dst.fillRect({fX - outerPad, wTopY - topRimH - outerPad,
                      fW + outerPad * 2, (rBotY - wTopY) + topRimH + outerPad * 2},
                     wallEdge, 4);
        dst.fillRect({fX, wTopY - topRimH,
                      fW, (rBotY - wTopY) + topRimH},
                     wallTrim, 2);

        // Architectural Back Wall (-2.2 .. 2.6 tiles) & Warm Wood Interior Floor (2.6 .. height-1)
        const float iX0f = (1.0f * static_cast<float>(kTileSize) - camX) * effZoom;
        const float wBotYf = (2.6f * static_cast<float>(kTileSize) - camY) * effZoom;
        drawWallRegionScaled(dst, iX0f, wTopY, iW, wH, effTilePx, activeStyle);
        const int floorRows = std::max(1, map.height() - 3);
        const int floorDrawH = std::max(1, bY - wBotY);
        if (map.width() > 2) {
            drawFloorRegionScaled(dst, iX0f, wBotYf, map.width() - 2, floorRows,
                                  effTilePx, iW, floorDrawH, activeStyle);
        }

        // Left wall (tx==0)
        dst.fillRect({rX, wTopY, lWW, rBotY - wTopY}, wallEdge);
        dst.fillRect({iX0 - rimThick, wTopY, rimThick, rBotY - wTopY}, wallTrim);
        dst.fillRect({iX0 - 1, wTopY, 1, rBotY - wTopY}, wallLip);
        // Right wall (tx==width-1)
        if (map.width() > 1) {
            const int rx = iX1;
            dst.fillRect({rx, wTopY, rWW, rBotY - wTopY}, wallEdge);
            dst.fillRect({rx, wTopY, rimThick, rBotY - wTopY}, wallTrim);
            dst.fillRect({rx, wTopY, 1, rBotY - wTopY}, wallLip);
        }
        // Bottom cutaway wall (ty==height-1) with recessed central doorway corridor (tx=11..13)
        if (map.height() > 1) {
            dst.fillRect({rX, bY, rW, bWH}, wallEdge);
            dst.fillRect({iX0 - rimThick, bY, iW + rimThick * 2, rimThick}, wallTrim);
            dst.fillRect({iX0, bY, iW, 2}, wallLip);

            if (map.width() >= 15) {
                const int doorX = sX(11.0f);
                const int doorX1 = sX(14.0f);
                const int doorW = std::max(1, doorX1 - doorX);
                const int corrH = bWH + outerPad;
                const int jambW = std::max(4, tilePx / 5);

                if (const ui::Image* doorSpr = getEmbeddedSprite("loft_door");
                    doorSpr && doorSpr->w > 0 && doorSpr->h > 0 && !doorSpr->px.empty()) {
                    // Clean architectural top-down cutaway entry doorway inside [doorX, doorX + doorW],
                    // with its woven doormat (top 1/3 of sprite) resting on the interior floor above bY
                    // and its wooden doorframe casings sitting cleanly inside the grey wallTrim jambs.
                    dst.fillRect({doorX - jambW - 2, bY, doorW + jambW * 2 + 4, corrH}, wallEdge, 2);
                    const int matH = std::max(1, corrH / 2);
                    const int drawH = corrH + matH;
                    const int drawY = bY - matH;
                    blitScaledSubImage(dst, *doorSpr, {0, 0, doorSpr->w, doorSpr->h},
                                       {doorX, drawY, doorW, drawH}, 255, false);
                    dst.fillRect({doorX - jambW, bY, jambW, corrH}, wallTrim);
                    dst.fillRect({doorX - 1, bY, 1, corrH}, wallLip);
                    dst.fillRect({doorX + doorW, bY, jambW, corrH}, wallTrim);
                    dst.fillRect({doorX + doorW, bY, 1, corrH}, wallLip);
                } else {
                    const int sillOffset = std::max(3, static_cast<int>(std::round(0.28f * effTilePx)));
                    const int sillY = bY + sillOffset;
                    dst.fillRect({doorX - jambW - 2, bY, doorW + jambW * 2 + 4, corrH}, wallEdge, 2);
                    {
                        ClipGuard corrClip(dst, {doorX, bY, doorW, corrH});
                        drawFloorRegionScaled(dst, iX0f, static_cast<float>(bY), map.width() - 2, 2,
                                              effTilePx, iW, corrH, activeStyle);
                        const int fadeH = std::max(1, (bY + corrH) - sillY);
                        for (int y = sillY; y < bY + corrH; ++y) {
                            const float t = static_cast<float>(y - sillY) / static_cast<float>(std::max(1, fadeH - 1));
                            const uint8_t shadeA = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(38.0f + t * t * 204.0f)), 0, 242));
                            dst.fillRect({doorX, y, doorW, 1}, ui::rgba(0x14, 0x18, 0x22, shadeA));
                        }
                    }
                    dst.fillRect({doorX - jambW, bY, jambW, corrH}, wallTrim);
                    dst.fillRect({doorX - 1, bY, 1, corrH}, wallLip);
                    dst.fillRect({doorX + doorW, bY, jambW, corrH}, wallTrim);
                    dst.fillRect({doorX + doorW, bY, 1, corrH}, wallLip);
                    const int sillThick = std::max(2, tilePx / 10);
                    dst.fillRect({doorX, sillY, doorW, sillThick}, ui::rgba(0x3b, 0x1e, 0x0e));
                    dst.fillRect({doorX, sillY + sillThick, doorW, std::max(1, tilePx / 20)}, ui::rgba(0x7c, 0x48, 0x28, 195));
                }
            }
        }
    };

    // Cached static room shell (baked once per zoom/style; avoids redrawing walls & wood planks every frame!)
    const int effZoomQ = static_cast<int>(std::lround(effZoom * 256.0f));
#if defined(XC_TARGET_WEBOS) || defined(__SWITCH__)
    const int wantShellDiv = (canvas.scaleDiv() == 1) ? 2 : canvas.scaleDiv();
#elif !defined(XC_LOFT_STUDIO)
    const int wantShellDiv = (platform::isPS4() && canvas.scaleDiv() == 1) ? 2 : canvas.scaleDiv();
#else
    const int wantShellDiv = canvas.scaleDiv();
#endif
    auto& state = loftSpriteCache();
    int zInnerX0 = static_cast<int>(std::round(1.0f * static_cast<float>(kTileSize) * effZoom));
    int zInnerX1 = static_cast<int>(std::round(static_cast<float>(map.width() - 1) * static_cast<float>(kTileSize) * effZoom));
    int zRoomX1 = static_cast<int>(std::round(static_cast<float>(map.width()) * static_cast<float>(kTileSize) * effZoom));
    int zWallTopY = static_cast<int>(std::round(-2.2f * static_cast<float>(kTileSize) * effZoom));
    int zRoomBotY = static_cast<int>(std::round(static_cast<float>(map.height()) * static_cast<float>(kTileSize) * effZoom));
    int zFrameX = zInnerX0 - rimThick;
    int zFrameW = std::max(0, zInnerX1 - zInnerX0) + rimThick * 2;
    int zShellX0 = std::min(0, zFrameX - outerPad);
    int zShellX1 = std::max(zRoomX1, zFrameX + zFrameW + outerPad);
    int zShellY0 = zWallTopY - topRimH - outerPad;
    int zShellY1 = zRoomBotY + outerPad;
    int shellLogicalW = zShellX1 - zShellX0;
    int shellLogicalH = zShellY1 - zShellY0;

    std::shared_ptr<const ui::Image> shellImg;
    int shellDiv = 0;
    int shellLogicalWCached = 0;
    int shellLogicalHCached = 0;
    int shellOffX = 0;
    int shellOffY = 0;
    bool cacheMatches = false;
    int stableZoomFrames = 0;
    {
#ifndef XC_LOFT_STUDIO
        std::lock_guard<std::mutex> lock(state.mutex);
#endif
        auto& shell = state.roomShell;
        if (shell.lastZoomQ == effZoomQ) {
            if (shell.stableZoomFrames < 4) ++shell.stableZoomFrames;
        } else {
            shell.lastZoomQ = effZoomQ;
            shell.stableZoomFrames = 0;
        }
        stableZoomFrames = shell.stableZoomFrames;
        cacheMatches =
            shell.img && !shell.img->px.empty() &&
            shell.mapW == map.width() && shell.mapH == map.height() &&
            shell.effZoomQ == effZoomQ && shell.shellDiv == wantShellDiv &&
            shell.floorPattern == activeStyle.floorPattern && shell.floorColor == activeStyle.floorColor &&
            shell.wallPattern == activeStyle.wallPattern && shell.wallColor == activeStyle.wallColor;
        if (cacheMatches) {
            shellImg = shell.img;
            shellDiv = shell.shellDiv;
            shellLogicalWCached = shell.logicalW;
            shellLogicalHCached = shell.logicalH;
            shellOffX = shell.offX;
            shellOffY = shell.offY;
        }
    }

    const bool canCache = shellLogicalW > 0 && shellLogicalH > 0 &&
                          shellLogicalW <= 4096 && shellLogicalH <= 3072 &&
                          (cacheMatches || stableZoomFrames >= 1);

    if (canCache) {
        if (!cacheMatches) {
            // Release any previous baked room shell before allocating the replacement canvas
            // so two full-room RGBA buffers never coexist in RAM on PS4.
            {
#ifndef XC_LOFT_STUDIO
                std::lock_guard<std::mutex> lock(state.mutex);
#endif
                state.roomShell.img.reset();
            }
            ui::Canvas off(shellLogicalW, shellLogicalH, wallEdge, wantShellDiv);
            const float bakeCamX = static_cast<float>(zShellX0) / effZoom;
            const float bakeCamY = static_cast<float>(zShellY0) / effZoom;
            drawStaticShellOn(off, bakeCamX, bakeCamY);
            auto baked = std::make_shared<ui::Image>();
            baked->w = off.bufferWidth();
            baked->h = off.bufferHeight();
            baked->opaque = true;
            baked->px = off.takePixels();
            shellImg = baked;
            shellDiv = wantShellDiv;
            shellLogicalWCached = shellLogicalW;
            shellLogicalHCached = shellLogicalH;
            shellOffX = zShellX0;
            shellOffY = zShellY0;
            {
#ifndef XC_LOFT_STUDIO
                std::lock_guard<std::mutex> lock(state.mutex);
#endif
                auto& shell = state.roomShell;
                shell.mapW = map.width();
                shell.mapH = map.height();
                shell.effZoomQ = effZoomQ;
                shell.shellDiv = wantShellDiv;
                shell.floorPattern = activeStyle.floorPattern;
                shell.floorColor = activeStyle.floorColor;
                shell.wallPattern = activeStyle.wallPattern;
                shell.wallColor = activeStyle.wallColor;
                shell.logicalW = shellLogicalW;
                shell.logicalH = shellLogicalH;
                shell.offX = zShellX0;
                shell.offY = zShellY0;
                shell.img = std::move(baked);
            }
        }

        const int dstX = shellOffX - static_cast<int>(std::round(cameraX * effZoom));
        const int dstY = shellOffY - static_cast<int>(std::round(cameraY * effZoom));
        const int cw = canvas.width();
        const int ch = canvas.height();
        const int topH = std::clamp(dstY, 0, ch);
        const int botY0 = std::clamp(dstY + shellLogicalHCached, 0, ch);
        if (topH > 0) canvas.fillRect({0, 0, cw, topH}, wallEdge);
        if (botY0 < ch) canvas.fillRect({0, botY0, cw, ch - botY0}, wallEdge);
        const int midH = botY0 - topH;
        if (midH > 0) {
            const int leftW = std::clamp(dstX, 0, cw);
            const int rightX0 = std::clamp(dstX + shellLogicalWCached, 0, cw);
            if (leftW > 0) canvas.fillRect({0, topH, leftW, midH}, wallEdge);
            if (rightX0 < cw) canvas.fillRect({rightX0, topH, cw - rightX0, midH}, wallEdge);
        }

        const int cs = canvas.scaleDiv();
        if (shellDiv == cs && cs == 1) {
            canvas.drawImage(*shellImg, dstX, dstY, 255, 0);
        } else if (shellDiv == 2 && cs == 1) {
            // Fast 2x2 blit from half-res baked shell onto crisp 1080p canvas
            const ui::Rect clip = canvas.clip();
            const int vx0 = std::max(clip.x, std::max(0, dstX));
            const int vy0 = std::max(clip.y, std::max(0, dstY));
            const int vx1 = std::min(clip.x + clip.w, std::min(cw, dstX + shellLogicalWCached));
            const int vy1 = std::min(clip.y + clip.h, std::min(ch, dstY + shellLogicalHCached));
            if (vx1 > vx0 && vy1 > vy0) {
                uint32_t* __restrict__ dstPx = canvas.data();
                const int stride = canvas.bufferWidth();
                const uint32_t* __restrict__ srcPx = shellImg->px.data();
                const int sw = shellImg->w;
                const int sh = shellImg->h;
                const size_t rowBytes = static_cast<size_t>(vx1 - vx0) * sizeof(uint32_t);
                for (int y = vy0; y < vy1; ) {
                    const int relY = y - dstY;
                    const int sy = std::min(sh - 1, relY >> 1);
                    const uint32_t* __restrict__ sRow = srcPx + static_cast<size_t>(sy) * static_cast<size_t>(sw);
                    uint32_t* __restrict__ dRow = dstPx + static_cast<size_t>(y) * static_cast<size_t>(stride);
                    int x = vx0;
                    if (((x - dstX) & 1) != 0) {
                        const int sx = std::min(sw - 1, (x - dstX) >> 1);
                        dRow[x] = sRow[sx];
                        ++x;
                    }
                    int sx = (x - dstX) >> 1;
                    for (; x + 1 < vx1; x += 2, ++sx) {
                        const uint32_t p = sRow[std::min(sw - 1, sx)];
                        dRow[x] = p;
                        dRow[x + 1] = p;
                    }
                    if (x < vx1) {
                        dRow[x] = sRow[std::min(sw - 1, sx)];
                    }
                    if ((relY & 1) == 0 && y + 1 < vy1) {
                        std::memcpy(dRow + stride + vx0, dRow + vx0, rowBytes);
                        y += 2;
                    } else {
                        ++y;
                    }
                }
            }
        } else if (shellDiv == cs) {
            // Direct buffer-space 1:1 copy for scaleDiv > 1 (e.g. 4:3 compact handhelds)
            const ui::Rect clip = canvas.clip();
            const int bDstX = dstX / cs;
            const int bDstY = dstY / cs;
            const int vx0 = std::max(clip.x / cs, std::max(0, bDstX));
            const int vy0 = std::max(clip.y / cs, std::max(0, bDstY));
            const int vx1 = std::min((clip.x + clip.w + cs - 1) / cs, std::min(canvas.bufferWidth(), bDstX + shellImg->w));
            const int vy1 = std::min((clip.y + clip.h + cs - 1) / cs, std::min(canvas.bufferHeight(), bDstY + shellImg->h));
            if (vx1 > vx0 && vy1 > vy0) {
                uint32_t* __restrict__ dstPx = canvas.data();
                const int stride = canvas.bufferWidth();
                const uint32_t* __restrict__ srcPx = shellImg->px.data();
                const size_t rowBytes = static_cast<size_t>(vx1 - vx0) * sizeof(uint32_t);
                for (int y = vy0; y < vy1; ++y) {
                    const int sy = y - bDstY;
                    std::memcpy(dstPx + static_cast<size_t>(y) * stride + vx0,
                                srcPx + static_cast<size_t>(sy) * shellImg->w + (vx0 - bDstX),
                                rowBytes);
                }
            }
        } else {
            canvas.clear(wallEdge);
            drawStaticShellOn(canvas, cameraX, cameraY);
        }
    } else {
        canvas.clear(wallEdge);
        drawStaticShellOn(canvas, cameraX, cameraY);
    }

    // Placement grid overlay (Design / Inventory carry mode)
    if (showGrid && map.width() > 2 && map.height() > 4) {
        const ui::Color gridCol = ui::rgba(255, 255, 255, 34);
        const int floorX = innerX0;
        const int floorY = tileScreenY(3.0f);
        const int floorH = std::max(0, by - floorY);
        for (int tx = 1; tx <= map.width() - 1; ++tx) {
            const int gx = tileScreenX(static_cast<float>(tx));
            if (gx >= 0 && gx < canvas.width()) canvas.fillRect({gx, floorY, 1, floorH}, gridCol);
        }
        for (int ty = 3; ty <= map.height() - 1; ++ty) {
            const int gy = tileScreenY(static_cast<float>(ty));
            if (gy >= 0 && gy < canvas.height()) canvas.fillRect({floorX, gy, innerW, 1}, gridCol);
        }
    }

    // Layer 1: Back-wall furniture and floor rugs
    const auto& items = map.placedItems();
    for (const PlacedItem& it : items) {
        const FurnitureSpec* spec = findFurnitureSpec(it.catalogId);
        if (spec && spec->placement == PlacementType::Window) {
            const bool tvFocused = &it == focusedTv;
            const ui::Image* attachedFrame = spec->behavior.powered(it) ? tvFrame : nullptr;
            drawPlacedFurniture(canvas, &fonts, it, map, activeStyle,
                                worldToScreenX(static_cast<float>(it.tx * kTileSize)),
                                worldToScreenY(static_cast<float>(it.ty * kTileSize)),
                                tilePx, nowSeconds, 255, 0, {}, attachedFrame, tvFocused ? tvChannel : nullptr);
        }
    }

    for (const PlacedItem& it : items) {
        const FurnitureSpec* spec = findFurnitureSpec(it.catalogId);
        if (spec && spec->placement == PlacementType::Rug) {
            const auto [w, h] = rotatedItemDims(it.catalogId, it.rot);
            const int x = tileScreenX(it.tx);
            const int y = tileScreenY(it.ty);
            const ui::Rect footprint{x, y, tileScreenX(it.tx + w) - x, tileScreenY(it.ty + h) - y};
            drawPlacedFurniture(canvas, &fonts, it, map, activeStyle, x, y, tilePx,
                                nowSeconds, 255, 0, footprint);
        }
    }

    // Layer 2: Unified Y-Sorted Render List (furniture + onSurface items + player avatar)
    struct RenderEntry {
        float sortY = 0.0f;
        int subLayer = 0; // -1 = sitting behind sofa_back, 0 = furniture/standing avatar, 1 = onSurface item, 2 = sitting front, 3 = seated hand+drink above adjacent table
        bool isAvatar = false;
        bool isDeferredHeldOverlay = false;
        const PlacedItem* item = nullptr;
        const LoftPeerAvatar* remote = nullptr;
        const PlacedItem* remoteSeat = nullptr;
    };

    std::vector<RenderEntry> drawList;
    drawList.reserve(items.size() + 2);

    auto itemVisualSortY = [&](const PlacedItem& src) -> float {
        const auto d = rotatedItemDims(src.catalogId, src.rot);
        float sy = static_cast<float>((src.ty + d.second) * kTileSize);
        if (isSingleSeatId(src.catalogId)) {
            const StoolTuckTiles tuck = computeStoolTuckTiles(src, map);
            sy = (static_cast<float>(src.ty + d.second) + tuck.dy) * static_cast<float>(kTileSize);
        } else if (isLampId(src.catalogId)) {
            if (src.ty == 2) sy = 2.82f * static_cast<float>(kTileSize);
            else if (src.ty == 3) sy -= 0.24f * static_cast<float>(kTileSize);
        } else if (isPlantId(src.catalogId) && src.ty == 3) {
            sy -= 0.24f * static_cast<float>(kTileSize);
        } else if (src.catalogId == "tv_rack" || src.catalogId == "tv_console") {
            sy -= ((src.ty > 0 && src.ty <= 2) ? 0.48f : 0.18f) * static_cast<float>(kTileSize);
        } else if (isFridgeId(src.catalogId)) {
            sy -= ((src.ty > 0 && src.ty <= 2) ? 0.45f : 0.16f) * static_cast<float>(kTileSize);
        } else if (src.catalogId == "arcade_kart") {
            sy -= ((src.ty > 0 && src.ty <= 2) ? 0.36f : 0.12f) * static_cast<float>(kTileSize);
        } else if (src.catalogId == "bookshelf") {
            sy -= ((src.ty > 0 && src.ty <= 2) ? 0.42f : 0.16f) * static_cast<float>(kTileSize);
        } else if (src.catalogId == "counter") {
            sy -= 0.14f * static_cast<float>(kTileSize);
        }
        return sy;
    };

    for (const PlacedItem& it : items) {
        const FurnitureSpec* spec = findFurnitureSpec(it.catalogId);
        if (spec && (spec->placement == PlacementType::Window || spec->placement == PlacementType::Rug)) {
            continue;
        }
        if (it.onSurface) {
            float parentSortY = 0.0f;
            const PlacedItem* parent = it.parentUid.empty() ? nullptr : map.findPlacedByUid(it.parentUid);
            if (parent) {
                parentSortY = itemVisualSortY(*parent);
            } else {
                const auto dims = rotatedItemDims(it.catalogId, it.rot);
                parentSortY = static_cast<float>((it.ty + dims.second) * kTileSize);
            }
            drawList.push_back({parentSortY, 1, false, false, &it});
        } else {
            drawList.push_back({itemVisualSortY(it), 0, false, false, &it});
        }
    }

    const PlacedItem* seatItem = player.isSitting() ? map.findPlacedByUid(player.sittingOnUid()) : nullptr;
    const bool sittingOnSingleSeat = seatItem && isSingleSeatId(seatItem->catalogId);
    // Presence sends truncated world coordinates. Reconstruct the same seat on either client.
    auto layer = [&](const PlacedItem* seatItem, Facing facing, float y) {
        const bool sittingOnSingleSeat = seatItem && isSingleSeatId(seatItem->catalogId);
        int avatarSubLayer = 0;
        float avatarSortY = y + 4.0f;
        if (seatItem) {
            // When facing Up on sofa_back or a backrest chair (rot == 0), draw avatar behind backrest (subLayer = -1)
            // so the backrest naturally sits in front of the avatar's back while head/shoulders peek above;
            // on backrest-less stools (or front/side views), draw avatar in front (subLayer = 2).
            const bool behindBackrest = seatItem &&
                                        (isSofaId(seatItem->catalogId) || isChairId(seatItem->catalogId)) &&
                                        (facing == Facing::Up);
            avatarSubLayer = behindBackrest ? -1 : 2;
            if (seatItem) {
                const auto sdims = rotatedItemDims(seatItem->catalogId, seatItem->rot);
                float seatSortY = static_cast<float>((seatItem->ty + sdims.second) * kTileSize);
                if (sittingOnSingleSeat) {
                    const StoolTuckTiles tuck = computeStoolTuckTiles(*seatItem, map);
                    seatSortY = (static_cast<float>(seatItem->ty + sdims.second) + tuck.dy) * static_cast<float>(kTileSize);
                }
                avatarSortY = seatSortY;
            }
        }
        return std::pair{avatarSortY, avatarSubLayer};
    };
    const auto [avatarSortY, avatarSubLayer] = layer(seatItem, player.facing(), player.y());
    drawList.push_back({avatarSortY, avatarSubLayer, true, false, nullptr});
    auto addPeer = [&](const LoftPeerAvatar* remote) {
        const PlacedItem* peerSeat = nullptr;
        if (remote->sitting) {
            for (const auto& candidate : items) {
                const auto* spec = findFurnitureSpec(candidate.catalogId);
                for (int n = 0; spec && n < spec->seatCount; ++n) {
                    const auto pos = sofaSeatWorldPos(candidate, n);
                    if (std::abs(pos.x - remote->x) < 1.1f && std::abs(pos.y - remote->y) < 1.1f)
                        peerSeat = &candidate;
                }
            }
        }
        const auto [y, sub] = layer(peerSeat, remote->facing, remote->y);
        drawList.push_back({y, sub, false, false, nullptr, remote, peerSeat});
    };
    if (peer) addPeer(peer);
    for (const auto* remote : peers) addPeer(remote);

    // When seated behind/beside a table or counter whose sortY > avatarSortY (North, West, or East seats),
    // keep legs naturally tucked UNDER the table while drawing the holding/eating hand + drink/food OVER the table!
    float deferHeldSortY = -1.0f;
    if (player.isSitting() && seatItem && player.heldConsumable().active() && player.facing() != Facing::Up) {
        const auto sdims = rotatedItemDims(seatItem->catalogId, seatItem->rot);
        for (const PlacedItem& cand : items) {
            if (cand.onSurface) continue;
            const FurnitureSpec* cs = findFurnitureSpec(cand.catalogId);
            if (!cs || !cs->isSurface) continue;
            const auto cdims = rotatedItemDims(cand.catalogId, cand.rot);
            const bool nearX = (seatItem->tx <= cand.tx + cdims.first) && (seatItem->tx + sdims.first >= cand.tx);
            const bool nearY = (seatItem->ty <= cand.ty + cdims.second) && (seatItem->ty + sdims.second >= cand.ty);
            if (!nearX || !nearY) continue;
            const float candSortY = static_cast<float>((cand.ty + cdims.second) * kTileSize);
            if (candSortY > avatarSortY) {
                deferHeldSortY = std::max(deferHeldSortY, candSortY);
            }
        }
    }
    if (deferHeldSortY > 0.0f) {
        drawList.push_back({deferHeldSortY, 3, false, true, nullptr});
    }

    std::stable_sort(drawList.begin(), drawList.end(), [](const RenderEntry& a, const RenderEntry& b) {
        if (std::abs(a.sortY - b.sortY) > 0.001f) {
            return a.sortY < b.sortY;
        }
        if (a.subLayer != b.subLayer) {
            return a.subLayer < b.subLayer;
        }
        if (!a.isAvatar && !b.isAvatar && a.item && b.item) {
            return a.item->ty < b.item->ty;
        }
        return false;
    });

    int avScreenX = worldToScreenX(player.x());
    int avScreenY = worldToScreenY(player.y());
    const ui::Image* seatFgSpr = nullptr;
    std::shared_ptr<const ui::Image> seatFgOwner;
    ui::Rect seatFgRect{};
    bool seatFgFlip = false;
    auto anchor = [&](const PlacedItem* seatItem, Facing facing, int avatarSubLayer,
                      int& avScreenX, int& avScreenY, const ui::Image*& seatFgSpr,
                      std::shared_ptr<const ui::Image>& seatFgOwner,
                      ui::Rect& seatFgRect, bool& seatFgFlip) {
        if (seatItem && isSingleSeatId(seatItem->catalogId)) {
            bool seatFlip = false;
            const std::string seatKey = resolveFurnitureSpriteKey(seatItem->catalogId, seatItem->rot, seatFlip);
            const ui::Image* sSpr = getEmbeddedSprite(seatKey);
            const int sw = sSpr ? sSpr->w : 56;
            const int sh = sSpr ? sSpr->h : 72;
            const ui::Rect sRect = computeStoolDrawRect(
                *seatItem, map,
                worldToScreenX(static_cast<float>(seatItem->tx * kTileSize)),
                worldToScreenY(static_cast<float>(seatItem->ty * kTileSize)),
                tilePx, sw, sh);
            avScreenX = sRect.x + sRect.w / 2 +
                        static_cast<int>(std::round(chairSeatShiftXWorldPx(seatItem->catalogId, facing) * effZoom));
            avScreenY = (sRect.y + sRect.h) -
                        static_cast<int>(std::round(stoolSeatLiftWorldPx(seatItem->catalogId, facing) * effZoom));
    #ifdef XC_LOFT_STUDIO
            // Single seats align to sprite pixels instead of the avatar's world point.
            extern void studioSeatOffset(const PlacedItem&, int&, int&);
            studioSeatOffset(*seatItem, avScreenX, avScreenY);
    #endif
            // Optional foreground armrest overlay (<spriteKey>_fg) drawn OVER the seated avatar when avatar is in front
            if (avatarSubLayer >= 0) {
                const ui::Image* fgSpr = nullptr;
                auto fgOwner = getTintedFurnitureSprite(
                    seatItem->catalogId, seatKey + "_fg", seatItem->primaryColor, seatItem->secondaryColor, fgSpr);
                if (fgOwner) fgSpr = fgOwner.get();
                if (fgSpr && fgSpr->w > 0 && fgSpr->h > 0) {
                    seatFgOwner = std::move(fgOwner);
                    seatFgSpr = fgSpr;
                    seatFgRect = sRect;
                    seatFgFlip = seatFlip;
                }
            }
        }
    };
    anchor(seatItem, player.facing(), avatarSubLayer, avScreenX, avScreenY, seatFgSpr, seatFgOwner, seatFgRect, seatFgFlip);
    const int avHeadTopY = avScreenY - static_cast<int>(std::round(74.0f * effZoom));

    // Pre-collect active lights BEFORE drawing furniture so dynamic directional shadows & lighting share exact sources
    std::vector<LightSource> lights;
    std::vector<ShadowLight> shadowLights;
    if (!map.wallet().roomLightOn) {
        lights.reserve(16);
        shadowLights.reserve(16);
        for (const PlacedItem& it : items) {
            const FurnitureSpec* spec = findFurnitureSpec(it.catalogId);
            if (!spec) continue;
            if (spec->behavior.wall()) {
                const auto& tv = it.appearance ? it.appearance->tv : spec->tv;
                if (!tv.ambient || tv.intensity == 0) continue;
                if (it.usesLeft > 0) {
                    const auto dims = rotatedItemDims(it.catalogId, it.rot);
                    const float wx = (static_cast<float>(it.tx) + dims.first * 0.5f) * kTileSize;
                    const float wy = (static_cast<float>(it.ty) - 0.3f) * kTileSize;
                    const float rad = std::max(1.f, tv.radius * effZoom * 2.05f);
                    const float lx = static_cast<float>(worldToScreenX(wx));
                    const float ly = static_cast<float>(worldToScreenY(wy));
                    lights.push_back({lx, ly, rad, rOf(tv.lightColor), gOf(tv.lightColor),
                                      bOf(tv.lightColor), tv.intensity / 255.f});
                    shadowLights.push_back({lx, ly, rad * 1.15f, 0.72f * (tv.intensity / 185.f)});
                }
                continue;
            }
            const auto& light = it.appearance ? it.appearance->light : spec->light;
            if (!light.enabled) continue;
            const auto dims = rotatedItemDims(it.catalogId, it.rot);
            const float wx = (static_cast<float>(it.tx) + dims.first * 0.5f) * kTileSize;
            float wy = (static_cast<float>(it.ty) + dims.second * 0.5f) * kTileSize;
            float rad = std::max(static_cast<float>(tilePx) * 3.6f,
                                 static_cast<float>(light.radiusPx) * effZoom * 1.95f);
            float intens = static_cast<float>(ui::alphaOf(light.tint)) / 255.0f;
            uint8_t lr = rOf(light.tint);
            uint8_t lg = gOf(light.tint);
            uint8_t lb = bOf(light.tint);

            if (it.catalogId == "lamp_neon") {
                RgbTriplet mainC{}, topC{};
                resolveNeonLampColors(it.appearance ? it.appearance->primary : it.primaryColor, nowSeconds, mainC, topC);
                lr = mainC.r;
                lg = mainC.g;
                lb = mainC.b;
                const float baseWy = (!it.onSurface && it.ty == 2) ? (2.82f * kTileSize)
                                   : ((!it.onSurface && it.ty == 3) ? (3.76f * kTileSize)
                                                                    : (static_cast<float>(it.ty + 1) * kTileSize));
                const float lx = static_cast<float>(worldToScreenX(wx));
                const float lyLow = static_cast<float>(worldToScreenY(baseWy - 10.0f));
                const float lyHigh = static_cast<float>(worldToScreenY(baseWy - 48.0f));
                const float radFloor = static_cast<float>(light.radiusPx) * effZoom * 1.95f;
                const float radWall = static_cast<float>(light.radiusPx) * effZoom * 1.75f;
                lights.push_back({lx, lyLow, radFloor, lr, lg, lb, 0.96f});
                lights.push_back({lx, lyHigh, radWall, lr, lg, lb, 0.90f});
                shadowLights.push_back({lx, static_cast<float>(worldToScreenY(baseWy - 26.0f)), radFloor * 1.15f, 1.15f});
                continue;
            }
            if (isLampId(it.catalogId)) {
                const float baseWy = (!it.onSurface && it.ty == 2) ? (2.82f * kTileSize)
                                   : ((!it.onSurface && it.ty == 3) ? (3.76f * kTileSize)
                                                                    : (static_cast<float>(it.ty + 1) * kTileSize));
                wy = baseWy - (it.onSurface ? 36.0f : 44.0f);
            } else if (it.catalogId == "trophy_wall") {
                wy = (static_cast<float>(it.ty) - 0.30f) * kTileSize;
            } else if (isWindowId(it.catalogId)) {
                wy = (static_cast<float>(it.ty) - 0.45f) * kTileSize;
                if (it.closed && (activeStyle.windowDecor == "curtains" || activeStyle.windowDecor == "blinds")) {
                    intens *= 0.22f;
                    rad *= 0.65f;
                }
            } else if (it.catalogId == "table_neon" && it.secondaryColor != 0) {
                lr = rOf(it.secondaryColor);
                lg = gOf(it.secondaryColor);
                lb = bOf(it.secondaryColor);
            }
            const float lx = static_cast<float>(worldToScreenX(wx));
            const float ly = static_cast<float>(worldToScreenY(wy));
            lights.push_back({lx, ly, rad, lr, lg, lb, intens});
            shadowLights.push_back({lx, ly, rad * 1.15f, intens});
        }
    }

    g_shadowDynamicMode = !map.wallet().roomLightOn;
    g_shadowLights = g_shadowDynamicMode ? &shadowLights : nullptr;

    for (const RenderEntry& e : drawList) {
        if (e.isAvatar) {
            const HeldConsumable* held = player.heldConsumable().active() ? &player.heldConsumable() : nullptr;
            drawModularAvatarCore(canvas, &fonts,
                                  avScreenX,
                                  avScreenY,
                                  effZoom,
                                  activeAvatarCfg,
                                  player.facing(),
                                  player.animPhase(),
                                  player.isMoving(),
                                  player.isSitting(),
                                  held,
                                  "",
                                  sittingOnSingleSeat,
                                  deferHeldSortY > 0.0f,
                                  false);
            if (seatFgSpr) {
                drawScaledImage(canvas, *seatFgSpr, seatFgRect, 255, seatFgFlip);
            }
        } else if (e.isDeferredHeldOverlay) {
            const HeldConsumable* held = player.heldConsumable().active() ? &player.heldConsumable() : nullptr;
            drawModularAvatarCore(canvas, &fonts,
                                  avScreenX,
                                  avScreenY,
                                  effZoom,
                                  activeAvatarCfg,
                                  player.facing(),
                                  player.animPhase(),
                                  player.isMoving(),
                                  player.isSitting(),
                                  held,
                                  "",
                                  sittingOnSingleSeat,
                                  false,
                                  true);
        } else if (e.remote) {
            const auto* peer = e.remote;
            const auto* peerSeat = e.remoteSeat;
            int x = worldToScreenX(peer->x), y = worldToScreenY(peer->y);
            const ui::Image* fg = nullptr;
            std::shared_ptr<const ui::Image> fgOwner;
            ui::Rect rect{};
            bool flip = false;
            anchor(peerSeat, peer->facing, e.subLayer, x, y, fg, fgOwner, rect, flip);
            const HeldConsumable* peerHeld = peer->held.active() ? &peer->held : nullptr;
            drawModularAvatarCore(canvas, &fonts, x, y, effZoom, peer->config, peer->facing,
                                  peer->animPhase, peer->moving, peer->sitting, peerHeld, {},
                                  peerSeat && isSingleSeatId(peerSeat->catalogId), false, false);
            if (fg) drawScaledImage(canvas, *fg, rect, 255, flip);
        } else if (e.item) {
            uint8_t sides = 0;
            if (activeTableSides && isCardGameId(e.item->catalogId) && !e.item->parentUid.empty()) {
                auto itS = activeTableSides->find(e.item->parentUid);
                if (itS != activeTableSides->end()) sides = itS->second;
            }
            drawPlacedFurniture(canvas, &fonts, *e.item, map, activeStyle,
                                worldToScreenX(static_cast<float>(e.item->tx * kTileSize)),
                                worldToScreenY(static_cast<float>(e.item->ty * kTileSize)),
                                tilePx, nowSeconds, 255, sides);
            // Draw in the surface layer so the marker follows the game, not the avatar.
            if (!playingTables.empty() && showInteraction && !showGrid && !inventoryOpen && !focusedTv) {
                for (const auto* table : playingTables) {
                    if (table->uid != e.item->parentUid) continue;
                    const auto [w,h] = rotatedItemDims(table->catalogId, table->rot);
                    const int x = tileScreenX(table->tx + w * 0.5f);
                    const int y = tileScreenY(table->ty + h * 0.27f);
                    if (x >= 0 && x < canvas.width() && y >= 105 && y < canvas.height()-76) {
                        const int indW = std::max(26, int(std::lround(w * effTilePx * 0.29f)));
                        const bool isStakes = stakesTableUids && stakesTableUids->count(table->uid);
                        drawMatchIndicator(canvas, isStakes ? (x - indW / 3) : x, y, indW, nowSeconds);
                        if (isStakes) {
                            drawStakesChipIndicator(canvas, x + indW / 2, y, std::max(18, indW * 55 / 100), nowSeconds);
                        }
                    }
                    break;
                }
            }
        }
    }
    g_shadowDynamicMode = false;
    g_shadowLights = nullptr;

    // Real Dynamic Lighting strictly inside the interior wall & floor bounds BEFORE drawing the cutaway front wall cap!
    if (!map.wallet().roomLightOn) {
        const ui::Rect roomLightClip{innerX0, wallTopY, innerW, std::max(1, by - wallTopY)};
        applyDynamicLighting(canvas, roomLightClip, lights, true);
        if (map.height() > 1 && map.width() >= 15) {
            const int doorX = tileScreenX(11.0f);
            const int doorX1 = tileScreenX(14.0f);
            const int doorW = std::max(1, doorX1 - doorX);
            const ui::Rect doorLightClip{doorX, by, doorW, std::max(1, botWallH + outerPad)};
            applyDynamicLighting(canvas, doorLightClip, lights, false);
        }
    }

    // Foreground cutaway front wall cap (ty == height-1, excluding central doorway tx=11..13)
    // Occludes the lower edge of any furniture tucked into the hidden bottom wall row for true 2.5D RPG layering
    if (map.height() > 1 && map.width() >= 15) {
        const int doorX = tileScreenX(11.0f);
        const int doorX1 = tileScreenX(14.0f);
        const int doorW = std::max(1, doorX1 - doorX);
        const int capH = botWallH + outerPad;
        const int jambW = std::max(4, tilePx / 5);
        const int leftCapX = frameX;
        const int leftCapW = std::max(0, (doorX - jambW) - leftCapX);
        const int rightCapX = doorX + doorW + jambW;
        const int rightCapW = std::max(0, (frameX + frameW) - rightCapX);

        if (leftCapW > 0) {
            canvas.fillRect({leftCapX, by, leftCapW, capH}, wallEdge);
            canvas.fillRect({leftCapX, by, leftCapW, rimThick}, wallTrim);
            canvas.fillRect({innerX0, by, std::max(0, (doorX - jambW) - innerX0), 2}, wallLip);
        }
        if (rightCapW > 0) {
            canvas.fillRect({rightCapX, by, rightCapW, capH}, wallEdge);
            canvas.fillRect({rightCapX, by, rightCapW, rimThick}, wallTrim);
            canvas.fillRect({rightCapX, by, std::max(0, innerX1 - rightCapX), 2}, wallLip);
        }
        // Redraw doorway side jambs in foreground so tucked plants/furniture never bleed over the doorway edges
        canvas.fillRect({doorX - jambW, by, jambW, capH}, wallTrim);
        canvas.fillRect({doorX - 1, by, 1, capH}, wallLip);
        canvas.fillRect({doorX + doorW, by, jambW, capH}, wallTrim);
        canvas.fillRect({doorX + doorW, by, 1, capH}, wallLip);

        // Solo doorstep Gift Box (§22) — pixel-art sprite beside the entrance threshold, never blocks movement!
        if (pendingGiftCount > 0 && showInteraction && !showGrid && !inventoryOpen) {
            const float gx = static_cast<float>(tileScreenX(11.65f));
            const float bob = std::sin(nowSeconds * 3.0f) * std::max(1.5f, static_cast<float>(tilePx) * 0.04f);
            const int boxH = std::max(34, static_cast<int>(std::round(tilePx * 1.05f)));
            const ui::Image* gSpr = getEmbeddedSprite("gift_box");
            const float gAspect = (gSpr && gSpr->w > 0 && gSpr->h > 0)
                                      ? (static_cast<float>(gSpr->w) / static_cast<float>(gSpr->h))
                                      : (48.0f / 51.0f);
            const int boxW = std::max(28, static_cast<int>(std::round(static_cast<float>(boxH) * gAspect)));
            const int bx = static_cast<int>(std::round(gx)) - boxW / 2;
            const int footY = by - std::max(4, tilePx / 6);
            const int gy = footY - boxH + static_cast<int>(std::round(bob));
            const int pulseR = boxW / 2 + 10 + static_cast<int>(std::round(std::sin(nowSeconds * 3.0f) * 3.0f));
            canvas.fillCircle(static_cast<float>(bx + boxW / 2), static_cast<float>(footY - boxH / 3),
                              static_cast<float>(pulseR), ui::rgba(250, 204, 21, 48));
            canvas.fillRect({bx + boxW / 8, footY - 4, (boxW * 3) / 4, 8}, ui::rgba(0, 0, 0, 128), 4);
            LoftRenderer::drawGiftBoxSprite(canvas, {bx, gy, boxW, boxH});
            // Multi-gift counter badge
            if (pendingGiftCount > 1) {
                const int cr = std::max(10, tilePx / 4);
                const int ccx = bx + boxW - 2;
                const int ccy = gy + 4;
                canvas.fillCircle(static_cast<float>(ccx), static_cast<float>(ccy), static_cast<float>(cr), ui::rgba(250, 204, 21));
                canvas.fillCircle(static_cast<float>(ccx), static_cast<float>(ccy), static_cast<float>(cr - 2), ui::rgba(153, 27, 27));
                const std::string cnt = std::to_string(pendingGiftCount);
                const int cfs = std::max(10, cr + 1);
                const int cwTxt = fonts.bold.measure(cnt, cfs);
                fonts.bold.draw(canvas, cnt, ccx - cwTxt / 2, fonts.bold.centeredY(ccy - cr, cr * 2, cfs), cfs, ui::rgba(255, 248, 220));
            }
        }
    }

    // Ghost placement preview
    if (ghost.active && !ghost.catalogId.empty()) {
        PlacedItem ghostItem;
        ghostItem.catalogId = ghost.catalogId;
        ghostItem.tx = ghost.tx;
        ghostItem.ty = ghost.ty;
        ghostItem.rot = ghost.rot;
        ghostItem.onSurface = ghost.onSurface;
        ghostItem.primaryColor = ghost.primaryColor;
        ghostItem.secondaryColor = ghost.secondaryColor;
        const FurnitureSpec* gSpec = findFurnitureSpec(ghost.catalogId);
        if (gSpec && gSpec->consumable.enabled) {
            ghostItem.usesLeft = (ghost.usesLeft >= 0)
                                     ? std::min(ghost.usesLeft, gSpec->consumable.maxUses)
                                     : gSpec->consumable.maxUses;
        }

        const auto gdims = rotatedItemDims(ghost.catalogId, ghost.rot);
        const int gx = worldToScreenX(static_cast<float>(ghost.tx * kTileSize));
        const int gy = worldToScreenY(static_cast<float>(ghost.ty * kTileSize));
        const int gw = gdims.first * tilePx;
        const int gh = gdims.second * tilePx;

        const ui::Color tintFill = ghost.valid ? ui::rgba(34, 197, 94, 55) : ui::rgba(239, 68, 68, 65);
        const ui::Color tintBorder = ghost.valid ? ui::rgba(74, 222, 128, 220) : ui::rgba(248, 113, 113, 230);
        canvas.fillRect({gx, gy, gw, gh}, tintFill, 4);
        canvas.strokeRect({gx, gy, gw, gh}, tintBorder, std::max(2, tilePx / 16), 4);
        drawPlacedFurniture(canvas, &fonts, ghostItem, map, activeStyle, gx, gy, tilePx, nowSeconds, 165);
    }


    if (outChipBubbleRect) *outChipBubbleRect = {};
    if (privatePokerChipBubble && !privatePokerChipBubble->empty() && showInteraction && !showGrid && !inventoryOpen) {
        const int chipTopY = std::max(132, avHeadTopY - (canWatch ? 104 : 54));
        const ui::Rect r = drawPrivatePokerChipBubble(canvas, fonts, avScreenX, chipTopY, *privatePokerChipBubble);
        if (outChipBubbleRect) *outChipBubbleRect = r;
    }
    const bool primaryAlreadyWatch = (interactionLabel && std::string(interactionLabel) == loftText("Assistir"));
    if (canWatch && !primaryAlreadyWatch && showInteraction && !showGrid)
        drawInteractionBalloon(canvas, fonts, avScreenX, std::max(138, avHeadTopY - 54), loftText("Assistir"), true);
    // Floating concept-art interaction prompt balloon above nearby interactive furniture / avatar
    if (inventoryOpen) {
        if (pickup) {
            if (const auto* spec = findFurnitureSpec(pickup->catalogId))
                drawInteractionBalloon(canvas, fonts, avScreenX, avHeadTopY, std::string(loftText("Recolher ")) + loftText(spec->name), true);
        }
    } else if (showInteraction && !showGrid && interactionLabel) {
        if (*interactionLabel) {
            drawInteractionBalloon(canvas, fonts, avScreenX, avHeadTopY, interactionLabel, false, informational);
        }
    } else if (showInteraction && player.isSitting() && !showGrid) {
        if (const auto* seat = map.findPlacedByUid(player.sittingOnUid())) {
            const auto game = map.gameAtSeat(*seat);
            if (!game.empty())
                drawInteractionBalloon(canvas, fonts, avScreenX, avHeadTopY,
                                      loftText(game == "game_uno" ? "Jogar UM" :
                                               game == "game_poker" ? "Jogar Poker" : "Jogar PSBox TCG"));
        }
    } else if (showInteraction && !showGrid) {
        if (const PlacedItem* near = player.checkInteraction(map, true)) {
            const std::string promptTxt = interactionPromptLabel(*near, map);
            if (!promptTxt.empty()) {
                drawInteractionBalloon(canvas, fonts, avScreenX, avHeadTopY, promptTxt);
            }
        }
    }
}

#ifdef XC_LOFT_STUDIO
std::string studioSprite(const std::string& id, int rot, bool& flip) {
    return resolveFurnitureSpriteKey(id, rot, flip);
}
const ui::Image* studioOriginal(const std::string& key) { return getEmbeddedSprite(key); }
bool studioEmissive(const std::string& id) { return furnitureSecondaryIsEmissive(id); }
#endif

void LoftRenderer::drawGiftBoxSprite(ui::Canvas& canvas, ui::Rect dst) {
    if (dst.w <= 0 || dst.h <= 0) return;
    if (const ui::Image* spr = getEmbeddedSprite("gift_box")) {
        if (spr->w > 0 && spr->h > 0) {
            const float sc = std::min(static_cast<float>(dst.w) / static_cast<float>(spr->w),
                                      static_cast<float>(dst.h) / static_cast<float>(spr->h));
            const int dw = std::max(1, static_cast<int>(std::round(static_cast<float>(spr->w) * sc)));
            const int dh = std::max(1, static_cast<int>(std::round(static_cast<float>(spr->h) * sc)));
            const ui::Rect fit{dst.x + (dst.w - dw) / 2, dst.y + (dst.h - dh) / 2, dw, dh};
            drawScaledImage(canvas, *spr, fit, 255, false);
            return;
        }
    }
    canvas.fillRect(dst, ui::rgba(176, 28, 52), 4);
    canvas.strokeRect(dst, ui::rgba(250, 204, 21, 210), 1, 4);
}

void LoftRenderer::releaseCaches() {
    auto& state = loftSpriteCache();
#ifndef XC_LOFT_STUDIO
    std::lock_guard<std::mutex> lock(state.mutex);
#endif
    state.sprites.clear();
    for (size_t i = 0; i < LoftSpriteCacheState::kAtlasCount; ++i) {
        state.atlases[i] = ui::Image{};
        state.atlasLoaded[i] = false;
    }
    state.tintCache.clear();
    state.rotRugCache.clear();
    state.roomShell.img.reset();
    state.roomShell.mapW = 0;
    state.roomShell.mapH = 0;
    state.roomShell.effZoomQ = 0;
}

} // namespace xc::loft
