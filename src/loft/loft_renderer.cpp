// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/loft_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"
#include "loft/loft_sprites_data.inc"
#include "ui/pad_glyphs.h"

namespace xc::loft {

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

const ui::Image* getEmbeddedSprite(const std::string& name) {
    static std::mutex s_mutex;
    static std::unordered_map<std::string, ui::Image> s_cache;
    std::lock_guard<std::mutex> lock(s_mutex);
    auto it = s_cache.find(name);
    if (it != s_cache.end()) {
        return it->second.w > 0 ? &it->second : nullptr;
    }

    const EmbeddedSpriteBlob* found = nullptr;
    for (const auto& blob : kEmbeddedSprites) {
        if (name == blob.name) {
            found = &blob;
            break;
        }
    }
    if (!found) {
        s_cache.emplace(name, ui::Image{});
        return nullptr;
    }

    int w = 0, h = 0, comp = 0;
    unsigned char* raw = stbi_load_from_memory(found->pngData, static_cast<int>(found->pngSize), &w, &h, &comp, 4);
    ui::Image img;
    if (raw && w > 0 && h > 0) {
        img.w = w;
        img.h = h;
        img.opaque = false;
        const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
        img.px.resize(count);
        for (size_t i = 0; i < count; ++i) {
            img.px[i] = ui::rgba(raw[i * 4 + 0], raw[i * 4 + 1], raw[i * 4 + 2], raw[i * 4 + 3]);
        }
        stbi_image_free(raw);
    } else if (raw) {
        stbi_image_free(raw);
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

void drawScaledSubImage(ui::Canvas& canvas,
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

    int clipX0 = 0, clipY0 = 0, clipX1 = canvas.width(), clipY1 = canvas.height();
    if (g_hasClip) {
        clipX0 = std::max(clipX0, g_activeClip.x);
        clipY0 = std::max(clipY0, g_activeClip.y);
        clipX1 = std::min(clipX1, g_activeClip.x + g_activeClip.w);
        clipY1 = std::min(clipY1, g_activeClip.y + g_activeClip.h);
    }

    const int x0 = std::max(clipX0, dst.x);
    const int y0 = std::max(clipY0, dst.y);
    const int x1 = std::min(clipX1, dst.x + dst.w);
    const int y1 = std::min(clipY1, dst.y + dst.h);
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t* __restrict__ canvasPx = canvas.data();
    const uint32_t* __restrict__ imgPx = img.px.data();
    const int cw = canvas.width();
    const int iw = img.w;

    for (int y = y0; y < y1; ++y) {
        const int srcY = sy0 + ((y - dst.y) * sh) / dst.h;
        const uint32_t* __restrict__ srcRow = imgPx + static_cast<size_t>(srcY) * iw;
        uint32_t* __restrict__ dstRow = canvasPx + static_cast<size_t>(y) * cw;

        if (masterAlpha >= 255) {
            for (int x = x0; x < x1; ++x) {
                int relX = ((x - dst.x) * sw) / dst.w;
                if (flipX) relX = sw - 1 - relX;
                const uint32_t s = srcRow[sx0 + relX];
                const uint32_t a = ui::alphaOf(s);
                if (a >= 255u) {
                    dstRow[x] = s | 0xFF000000u;
                } else if (a > 0u) {
                    blendPixel(dstRow[x], s, a);
                }
            }
        } else {
            for (int x = x0; x < x1; ++x) {
                int relX = ((x - dst.x) * sw) / dst.w;
                if (flipX) relX = sw - 1 - relX;
                const uint32_t s = srcRow[sx0 + relX];
                const uint32_t a = (static_cast<uint32_t>(ui::alphaOf(s)) * masterAlpha + 127u) / 255u;
                if (a > 0u) {
                    blendPixel(dstRow[x], s, a);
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
    drawScaledSubImage(canvas, img, {0, 0, img.w, img.h}, dst, masterAlpha, flipX);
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

    int clipX0 = 0, clipY0 = 0, clipX1 = canvas.width(), clipY1 = canvas.height();
    if (g_hasClip) {
        clipX0 = std::max(clipX0, g_activeClip.x);
        clipY0 = std::max(clipY0, g_activeClip.y);
        clipX1 = std::min(clipX1, g_activeClip.x + g_activeClip.w);
        clipY1 = std::min(clipY1, g_activeClip.y + g_activeClip.h);
    }
    const int x0 = std::max(clipX0, static_cast<int>(std::floor(cx - rx)));
    const int y0 = std::max(clipY0, static_cast<int>(std::floor(cy - ry)));
    const int x1 = std::min(clipX1, static_cast<int>(std::ceil(cx + rx)));
    const int y1 = std::min(clipY1, static_cast<int>(std::ceil(cy + ry)));
    if (x0 >= x1 || y0 >= y1) return;

    const float invRx2 = 1.0f / (rx * rx);
    const float invRy2 = 1.0f / (ry * ry);
    uint32_t* px = canvas.data();
    const int cw = canvas.width();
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

void drawWindowDecorOverlay(ui::Canvas& canvas,
                            ui::Rect winRect,
                            const RoomStyle& style,
                            float nowSeconds,
                            uint8_t alpha) {
    if (winRect.w <= 0 || winRect.h <= 0 || alpha == 0) return;
    const std::string& dec = style.windowDecor;

    if (dec == "curtains") {
        // Sleek side curtains + thin brass rod so the glowing night cityscape shines clearly
        const ui::Color cc = style.curtainColor | 0xFF000000u;
        const ui::Color ccDark = shiftColor(cc, -34, -34, -34);
        const ui::Color ccLight = shiftColor(cc, +24, +24, +24);
        const ui::Color rod = ui::rgba(190, 152, 96);
        const int rodH = std::max(2, winRect.h / 34);
        canvas.fillRect({winRect.x - 4, winRect.y - rodH, winRect.w + 8, rodH}, applyAlpha(rod, alpha), 1);

        const int cw = std::max(6, winRect.w / 10);
        auto drawSide = [&](int px) {
            canvas.fillRect({px, winRect.y, cw, winRect.h}, applyAlpha(cc, alpha), 2);
            canvas.fillRect({px + cw / 4, winRect.y, std::max(2, cw / 4), winRect.h}, applyAlpha(ccLight, alpha));
            canvas.fillRect({px + (cw * 2) / 3, winRect.y, std::max(2, cw / 4), winRect.h}, applyAlpha(ccDark, alpha));
            canvas.fillRect({px - 1, winRect.y + (winRect.h * 3) / 5, cw + 2, std::max(2, rodH)},
                            applyAlpha(ui::rgba(235, 200, 130), alpha), 1);
        };
        drawSide(winRect.x - 2);
        drawSide(winRect.x + winRect.w - cw + 2);
    } else if (dec == "blinds") {
        const ui::Color slat = applyAlpha(ui::rgba(226, 232, 240, 195), alpha);
        const ui::Color slatShade = applyAlpha(ui::rgba(100, 116, 139, 170), alpha);
        const int innerX = winRect.x + std::max(4, winRect.w / 22);
        const int innerW = std::max(8, winRect.w - 2 * std::max(4, winRect.w / 22));
        const int step = std::max(5, winRect.h / 18);
        for (int sy = winRect.y + step; sy < winRect.y + winRect.h / 2; sy += step) {
            canvas.fillRect({innerX, sy, innerW, std::max(2, step / 2)}, slat);
            canvas.fillRect({innerX, sy + std::max(2, step / 2), innerW, 1}, slatShade);
        }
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

void drawTvWallScreenOverlay(ui::Canvas& canvas, const std::string& catalogId, ui::Rect dst, float nowSeconds, uint8_t alpha) {
    if (dst.w <= 16 || dst.h <= 12 || alpha == 0) return;
    // Per-model inner screen ratios matching our 3 pixel-perfect TV masters
    int bx0 = (dst.w * 5) / 320;
    int by0 = (dst.h * 5) / 194;
    int bw  = std::max(8, (dst.w * 310) / 320);
    int bh  = std::max(6, (dst.h * 182) / 194);
    if (catalogId == "tv_cinema") {
        // Stop cleanly above the integrated soundbar (screen is 10..310 x 10..182 in 320x222)
        bx0 = (dst.w * 10) / 320;
        by0 = (dst.h * 10) / 222;
        bw  = std::max(8, (dst.w * 300) / 320);
        bh  = std::max(6, (dst.h * 172) / 222);
    } else if (catalogId == "tv_frame") {
        // Fit cleanly inside the thick mitered gallery frame (17..303 x 17..175 in 320x192)
        bx0 = (dst.w * 17) / 320;
        by0 = (dst.h * 17) / 192;
        bw  = std::max(8, (dst.w * 286) / 320);
        bh  = std::max(6, (dst.h * 158) / 192);
    }
    const ui::Rect bezel{dst.x + bx0, dst.y + by0, bw, bh};

    // Cool TV glow around screen & dark glowing dashboard inside screen
    canvas.gradientV(bezel,
                     applyAlpha(ui::rgba(12, 30, 62), alpha),
                     applyAlpha(ui::rgba(22, 62, 110), alpha));

    // Gentle animated aurora wave + PSBox equalizer bars
    const int waveY = bezel.y + (bezel.h * 2) / 3;
    const int segs = 10;
    const int segW = std::max(2, bezel.w / segs);
    for (int i = 0; i < segs; ++i) {
        const float pulse = 0.5f + 0.5f * std::sin(nowSeconds * 2.4f + static_cast<float>(i) * 0.7f);
        const int barH = std::max(2, static_cast<int>(bezel.h * (0.14f + 0.24f * pulse)));
        const ui::Color col = (i % 3 == 0) ? ui::rgba(56, 189, 248, 175)
                            : ((i % 3 == 1) ? ui::rgba(34, 197, 94, 165) : ui::rgba(129, 140, 248, 175));
        canvas.fillRect({bezel.x + i * segW + 2, waveY - barH, std::max(2, segW - 4), barH},
                        applyAlpha(col, alpha), 1);
    }
    const int cardW = std::max(8, bezel.w / 3);
    const int cardH = std::max(5, bezel.h / 4);
    canvas.fillRect({bezel.x + (bezel.w - cardW) / 2, bezel.y + bezel.h / 5, cardW, cardH},
                    applyAlpha(ui::rgba(56, 189, 248, 130), alpha), 2);
    canvas.strokeRect({bezel.x + (bezel.w - cardW) / 2, bezel.y + bezel.h / 5, cardW, cardH},
                      applyAlpha(ui::rgba(186, 230, 253, 210), alpha), 1, 2);

    // Subtle green power LED strictly on the TV's own bottom-right bezel rim (never floating on the wall)
    const int ledSz = std::max(2, bezel.h / 32);
    canvas.fillRect({bezel.x + bezel.w - std::max(6, bezel.w / 18),
                     bezel.y + bezel.h + 1,
                     ledSz + 1, ledSz},
                    applyAlpha(ui::rgba(34, 197, 94), alpha));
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

void drawNeonLampRgbOverlay(ui::Canvas& canvas, ui::Rect dst, float nowSeconds, uint8_t alpha) {
    // Exact frosted diffuser tube bounds inside lamp_neon.png (45x192):
    // x=[0.378..0.600], y=[0.064..0.914]
    const int tx = dst.x + static_cast<int>(std::round(dst.w * 0.378f));
    const int ty = dst.y + static_cast<int>(std::round(dst.h * 0.064f));
    const int tw = std::max(3, static_cast<int>(std::round(dst.w * 0.222f)));
    const int th = std::max(10, static_cast<int>(std::round(dst.h * 0.850f)));

    const RgbTriplet col = neonLampRgbColor(nowSeconds);
    const RgbTriplet topCol = neonLampRgbColor(nowSeconds + 1.25f);

    // Soft outer colored aura hugging the diffuser tube
    const int haloPadX = std::max(2, tw / 2);
    const int haloPadY = std::max(2, th / 24);
    canvas.fillRect({tx - haloPadX, ty - haloPadY, tw + haloPadX * 2, th + haloPadY * 2},
                    applyAlpha(ui::rgba(col.r, col.g, col.b, 58), alpha), std::max(2, haloPadX));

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
        canvas.fillRect({tx, y0, tw, bh}, applyAlpha(ui::rgba(br, bg, bb, 215), alpha));
    }

    // Crisp bright incandescent inner diffuser core strip
    const int coreW = std::max(1, tw / 3);
    const int coreX = tx + (tw - coreW) / 2;
    const uint8_t cr = static_cast<uint8_t>(std::min(255, static_cast<int>(col.r) + (255 - col.r) * 2 / 3));
    const uint8_t cg = static_cast<uint8_t>(std::min(255, static_cast<int>(col.g) + (255 - col.g) * 2 / 3));
    const uint8_t cb = static_cast<uint8_t>(std::min(255, static_cast<int>(col.b) + (255 - col.b) * 2 / 3));
    canvas.fillRect({coreX, ty + 1, coreW, std::max(2, th - 2)},
                    applyAlpha(ui::rgba(cr, cg, cb, 235), alpha));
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
    const int cw = canvas.width();
    const int ch = canvas.height();
    const int rx0 = std::max(0, region.x);
    const int ry0 = std::max(0, region.y);
    const int rx1 = std::min(cw, region.x + region.w);
    const int ry1 = std::min(ch, region.y + region.h);
    const int rw = rx1 - rx0;
    const int rh = ry1 - ry0;
    if (rw <= 0 || rh <= 0) return;

    constexpr int kStep = 8;
    const int gw = (rw + kStep - 1) / kStep + 1;
    const int gh = (rh + kStep - 1) / kStep + 1;

    thread_local std::vector<LightNode> s_grid;
    const size_t needed = static_cast<size_t>(gw) * static_cast<size_t>(gh);
    if (s_grid.size() < needed) s_grid.resize(needed);

    // Deep dark-room ambient (~13% visibility: "quase um breu" where no light reaches)
    // so lamps, TVs, trophy wall, arcade, fridge, and neon tables truly illuminate the Loft!
    constexpr uint16_t kBaseAmbR = 32;
    constexpr uint16_t kBaseAmbG = 34;
    constexpr uint16_t kBaseAmbB = 44;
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
                const float vig = std::clamp(1.0f - 0.24f * (dx * dx * invW2 + vy), 0.62f, 1.0f);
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

    for (const LightSource& ls : lights) {
        if (ls.radius <= 1.0f || ls.intensity <= 0.01f) continue;
        const float invRad2 = 1.0f / (ls.radius * ls.radius);

        const int gx0 = std::max(0, static_cast<int>(std::floor((ls.x - ls.radius - rx0) / kStep)));
        const int gy0 = std::max(0, static_cast<int>(std::floor((ls.y - ls.radius - ry0) / kStep)));
        const int gx1 = std::min(gw - 1, static_cast<int>(std::ceil((ls.x + ls.radius - rx0) / kStep)));
        const int gy1 = std::min(gh - 1, static_cast<int>(std::ceil((ls.y + ls.radius - ry0) / kStep)));
        if (gx0 > gx1 || gy0 > gy1) continue;

        const float boost = 248.0f * std::min(1.18f, 0.42f + ls.intensity * 0.78f);
        const float tR = (0.55f + 0.45f * (ls.r / 255.0f)) * boost;
        const float tG = (0.55f + 0.45f * (ls.g / 255.0f)) * boost;
        const float tB = (0.55f + 0.45f * (ls.b / 255.0f)) * boost;
        const float gR = (ls.r / 255.0f) * 42.0f * ls.intensity;
        const float gG = (ls.g / 255.0f) * 42.0f * ls.intensity;
        const float gB = (ls.b / 255.0f) * 42.0f * ls.intensity;

        for (int gy = gy0; gy <= gy1; ++gy) {
            const float py = static_cast<float>(ry0 + gy * kStep) - ls.y;
            const float py2 = py * py;
            LightNode* row = &s_grid[static_cast<size_t>(gy) * gw];
            for (int gx = gx0; gx <= gx1; ++gx) {
                const float px = static_cast<float>(rx0 + gx * kStep) - ls.x;
                const float nd2 = (px * px + py2) * invRad2;
                if (nd2 >= 1.0f) continue;
                const float oneMinus = 1.0f - nd2;
                const float falloff = oneMinus * oneMinus;

                LightNode& n = row[gx];
                n.mulR = static_cast<uint16_t>(std::min<int>(296, n.mulR + static_cast<int>(tR * falloff)));
                n.mulG = static_cast<uint16_t>(std::min<int>(296, n.mulG + static_cast<int>(tG * falloff)));
                n.mulB = static_cast<uint16_t>(std::min<int>(296, n.mulB + static_cast<int>(tB * falloff)));

                const float core = falloff * falloff;
                n.addR = static_cast<uint16_t>(std::min<int>(54, n.addR + static_cast<int>(gR * core)));
                n.addG = static_cast<uint16_t>(std::min<int>(54, n.addG + static_cast<int>(gG * core)));
                n.addB = static_cast<uint16_t>(std::min<int>(54, n.addB + static_cast<int>(gB * core)));
            }
        }
    }

    // Scanline-ordered pixel shading over contiguous memory (8x8 grid with per-row lerp)
    uint32_t* __restrict__ pixels = canvas.data();
    const int fullBlocks = rw / kStep;
    const int tailStart = rx0 + fullBlocks * kStep;

    for (int y = ry0; y < ry1; ++y) {
        const int by = (y - ry0) >> 3;
        const int wy = (y - ry0) & 7;
        const int wyInv = 8 - wy;
        const LightNode* __restrict__ gTop = &s_grid[static_cast<size_t>(by) * gw];
        const LightNode* __restrict__ gBot = &s_grid[static_cast<size_t>(by + 1) * gw];
        uint32_t* __restrict__ row = pixels + static_cast<size_t>(y) * cw;

        int mR0 = (gTop[0].mulR * wyInv + gBot[0].mulR * wy) >> 3;
        int mG0 = (gTop[0].mulG * wyInv + gBot[0].mulG * wy) >> 3;
        int mB0 = (gTop[0].mulB * wyInv + gBot[0].mulB * wy) >> 3;
        int aR0 = (gTop[0].addR * wyInv + gBot[0].addR * wy) >> 3;
        int aG0 = (gTop[0].addG * wyInv + gBot[0].addG * wy) >> 3;
        int aB0 = (gTop[0].addB * wyInv + gBot[0].addB * wy) >> 3;

        for (int bx = 0; bx < fullBlocks; ++bx) {
            const int mR1 = (gTop[bx + 1].mulR * wyInv + gBot[bx + 1].mulR * wy) >> 3;
            const int mG1 = (gTop[bx + 1].mulG * wyInv + gBot[bx + 1].mulG * wy) >> 3;
            const int mB1 = (gTop[bx + 1].mulB * wyInv + gBot[bx + 1].mulB * wy) >> 3;
            const int aR1 = (gTop[bx + 1].addR * wyInv + gBot[bx + 1].addR * wy) >> 3;
            const int aG1 = (gTop[bx + 1].addG * wyInv + gBot[bx + 1].addG * wy) >> 3;
            const int aB1 = (gTop[bx + 1].addB * wyInv + gBot[bx + 1].addB * wy) >> 3;

            const uint32_t mR = static_cast<uint32_t>((mR0 + mR1) >> 1);
            const uint32_t mG = static_cast<uint32_t>((mG0 + mG1) >> 1);
            const uint32_t mB = static_cast<uint32_t>((mB0 + mB1) >> 1);
            const uint32_t aR = static_cast<uint32_t>((aR0 + aR1) >> 1);
            const uint32_t aG = static_cast<uint32_t>((aG0 + aG1) >> 1);
            const uint32_t aB = static_cast<uint32_t>((aB0 + aB1) >> 1);

            uint32_t* __restrict__ p = row + rx0 + bx * kStep;
            for (int k = 0; k < kStep; ++k) {
                const uint32_t c = p[k];
                const uint32_t pr = (((c & 0xFFu) * mR) >> 8) + aR;
                const uint32_t pg = ((((c >> 8) & 0xFFu) * mG) >> 8) + aG;
                const uint32_t pb = ((((c >> 16) & 0xFFu) * mB) >> 8) + aB;
                const uint32_t r = pr > 255u ? 255u : pr;
                const uint32_t g = pg > 255u ? 255u : pg;
                const uint32_t b = pb > 255u ? 255u : pb;
                p[k] = (c & 0xFF000000u) | (b << 16) | (g << 8) | r;
            }

            mR0 = mR1; mG0 = mG1; mB0 = mB1;
            aR0 = aR1; aG0 = aG1; aB0 = aB1;
        }

        for (int x = tailStart; x < rx1; ++x) {
            const uint32_t c = row[x];
            const uint32_t pr = (((c & 0xFFu) * static_cast<uint32_t>(mR0)) >> 8) + static_cast<uint32_t>(aR0);
            const uint32_t pg = ((((c >> 8) & 0xFFu) * static_cast<uint32_t>(mG0)) >> 8) + static_cast<uint32_t>(aG0);
            const uint32_t pb = ((((c >> 16) & 0xFFu) * static_cast<uint32_t>(mB0)) >> 8) + static_cast<uint32_t>(aB0);
            const uint32_t r = pr > 255u ? 255u : pr;
            const uint32_t g = pg > 255u ? 255u : pg;
            const uint32_t b = pb > 255u ? 255u : pb;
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
    SkinMask,  // Recolors warm peach base skin to ANY arbitrary RGB color (preserving outlines & neutral tank/shorts)
    EyeTint,   // Recolors blue-encoded iris pixels to ANY arbitrary RGB eyeColor (preserving white sclera, dark lashes/brows & rosy blush)
    FullTint,  // Recolors modular clothing/hair/shoes/accessories to ANY arbitrary RGB color (preserving outlines & pure white)
};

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

void composeModularAvatar(std::array<uint32_t, kAvW * kAvH>& buf,
                          const AvatarConfig& cfg,
                          Facing facing,
                          float animPhase,
                          bool moving,
                          bool sitting) {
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

    // Resolve base sprite and compute dynamic head tracking delta (headDx, headDy) vs idle pose
    // so static idle Head/Eyes/Mouth/Hair/Accessory sprites track every walk/sit frame with 0px slip!
    const ui::Image* baseIdleSpr = getEmbeddedSprite(std::string("chibi_base_") + dirTag + "_idle");
    const ui::Image* baseSpr = resolveChibiLayerSprite("chibi_base", dirTag, poseTag);
    int headDx = 0;
    int headDy = 0;
    if (baseSpr && baseIdleSpr && baseSpr != baseIdleSpr) {
        int ix = 0, iy = 0, cx = 0, cy = 0;
        if (findChibiHeadAnchor(baseIdleSpr, ix, iy) && findChibiHeadAnchor(baseSpr, cx, cy)) {
            headDx = cx - ix;
            headDy = cy - iy;
        }
    }

    auto blitHeadLayer = [&](const std::string& prefix, ui::Color col, LayerTintMode mode, int clipMinSrcY = 0) {
        bool exact = false;
        if (const ui::Image* spr = resolveChibiLayerSprite(prefix, dirTag, poseTag, &exact)) {
            const int dx = exact ? 0 : headDx;
            const int dy = exact ? 0 : headDy;
            blitModularChibiLayer(buf, spr, col, flipX, mode, dx, dy, clipMinSrcY);
        }
    };

    // Wearing a hat/cap tucks upper hair crown neatly inside the cap (y < 18 clipped)
    // so spiky/messy hair never pokes through the crown while bangs & long hair flow cleanly below!
    const bool wearsHat = (cfg.accessoryStyle == "cap");
    const int hairClipMinY = wearsHat ? 18 : 0;

    // Layer 0: Back Hair (for long hair / ponytail behind shoulders)
    if (!cfg.hairStyle.empty() && cfg.hairStyle != "bald") {
        blitHeadLayer("chibi_hair_" + cfg.hairStyle + "_back", cfg.hairColor, LayerTintMode::FullTint, hairClipMinY);
    }

    // Layer 1: Approved Modular Chibi Base Body (free-color skin tinting)
    if (baseSpr) {
        blitModularChibiLayer(buf, baseSpr, cfg.skinColor, flipX, LayerTintMode::SkinMask);
    }

    // Layer 2a: Eyes & Brows (front & 3/4 side, iris-only free RGB/HSL tinting)
    if (!isBack && !cfg.eyeStyle.empty() && cfg.eyeStyle != "none") {
        blitHeadLayer("chibi_eyes_" + cfg.eyeStyle, cfg.eyeColor, LayerTintMode::EyeTint);
    }

    // Layer 2b: Mouth (100% independent of eyes — mix-and-match any eye with any mouth!)
    if (!isBack && !cfg.mouthStyle.empty() && cfg.mouthStyle != "none") {
        blitHeadLayer("chibi_mouth_" + cfg.mouthStyle, ui::rgba(255, 255, 255), LayerTintMode::None);
    }

    // Layer 3: Pants / Bottoms
    if (!cfg.pantsStyle.empty() && cfg.pantsStyle != "none") {
        if (const ui::Image* spr = resolveChibiLayerSprite("chibi_pants_" + cfg.pantsStyle, dirTag, poseTag)) {
            blitModularChibiLayer(buf, spr, cfg.pantsColor, flipX, LayerTintMode::FullTint);
        }
    }

    // Layer 4: Shoes
    if (!cfg.shoeStyle.empty() && cfg.shoeStyle != "none") {
        if (const ui::Image* spr = resolveChibiLayerSprite("chibi_shoes_" + cfg.shoeStyle, dirTag, poseTag)) {
            blitModularChibiLayer(buf, spr, cfg.shoeColor, flipX, LayerTintMode::FullTint);
        }
    }

    // Layer 5: Tops / Outfits
    if (!cfg.outfitStyle.empty() && cfg.outfitStyle != "none") {
        if (const ui::Image* spr = resolveChibiLayerSprite("chibi_outfit_" + cfg.outfitStyle, dirTag, poseTag)) {
            blitModularChibiLayer(buf, spr, cfg.outfitColor, flipX, LayerTintMode::FullTint);
        }
    }

    // Layer 6: Front Hair
    if (!cfg.hairStyle.empty() && cfg.hairStyle != "bald") {
        blitHeadLayer("chibi_hair_" + cfg.hairStyle + "_front", cfg.hairColor, LayerTintMode::FullTint, hairClipMinY);
    }

    // Layer 7: Accessories (Glasses, Headset RGB LED, Cap — 100% independent layer)
    if (!cfg.accessoryStyle.empty() && cfg.accessoryStyle != "none") {
        const LayerTintMode accTintMode = (cfg.accessoryStyle == "headset")
                                              ? LayerTintMode::EyeTint
                                              : LayerTintMode::FullTint;
        blitHeadLayer("chibi_acc_" + cfg.accessoryStyle, cfg.accessoryColor, accTintMode);
    }
}

void drawEmoteBubble(ui::Canvas& canvas,
                     const ui::Fonts* fonts,
                     int centerX,
                     int headTopY,
                     float scale,
                     const std::string& emoteId) {
    if (emoteId.empty()) return;
    const int bw = std::max(26, static_cast<int>(std::round(28.0f * scale)));
    const int bh = std::max(20, static_cast<int>(std::round(22.0f * scale)));
    const int bx = centerX - bw / 2;
    const int by = headTopY - bh - std::max(6, static_cast<int>(std::round(6.0f * scale)));

    canvas.fillRect({bx, by, bw, bh}, ui::rgba(255, 255, 255, 240), bh / 3);
    canvas.strokeRect({bx, by, bw, bh}, ui::rgba(20, 24, 34, 220), std::max(1, static_cast<int>(scale)), bh / 3);
    canvas.fillRect({centerX - std::max(2, bw / 8), by + bh - 1, std::max(4, bw / 4), std::max(3, bh / 5)},
                    ui::rgba(255, 255, 255, 240));

    const float ecx = static_cast<float>(centerX);
    const float ecy = static_cast<float>(by + bh / 2);
    const float u = static_cast<float>(bh) / 14.0f;

    if (emoteId == "heart") {
        const ui::Color red = ui::rgba(239, 68, 68);
        canvas.fillCircle(ecx - 2.0f * u, ecy - 1.2f * u, 2.2f * u, red);
        canvas.fillCircle(ecx + 2.0f * u, ecy - 1.2f * u, 2.2f * u, red);
        canvas.fillRect({static_cast<int>(ecx - 3.2f * u), static_cast<int>(ecy - 0.6f * u),
                         static_cast<int>(6.4f * u), static_cast<int>(2.6f * u)}, red);
        canvas.fillRect({static_cast<int>(ecx - 1.6f * u), static_cast<int>(ecy + 1.8f * u),
                         static_cast<int>(3.2f * u), static_cast<int>(1.8f * u)}, red);
    } else if (emoteId == "wave") {
        const ui::Color gold = ui::rgba(245, 158, 11);
        canvas.fillRect({static_cast<int>(ecx - 2.6f * u), static_cast<int>(ecy - 1.5f * u),
                         static_cast<int>(5.2f * u), static_cast<int>(5.0f * u)}, gold, 2);
        canvas.fillRect({static_cast<int>(ecx - 2.8f * u), static_cast<int>(ecy - 3.8f * u),
                         static_cast<int>(1.4f * u), static_cast<int>(2.6f * u)}, gold);
        canvas.fillRect({static_cast<int>(ecx - 0.5f * u), static_cast<int>(ecy - 4.2f * u),
                         static_cast<int>(1.4f * u), static_cast<int>(3.0f * u)}, gold);
        canvas.fillRect({static_cast<int>(ecx + 1.6f * u), static_cast<int>(ecy - 3.6f * u),
                         static_cast<int>(1.4f * u), static_cast<int>(2.4f * u)}, gold);
    } else if (emoteId == "dance") {
        const ui::Color note = ui::rgba(139, 92, 246);
        canvas.fillCircle(ecx - 2.4f * u, ecy + 2.2f * u, 1.8f * u, note);
        canvas.fillCircle(ecx + 2.4f * u, ecy + 1.2f * u, 1.8f * u, note);
        canvas.fillRect({static_cast<int>(ecx - 1.2f * u), static_cast<int>(ecy - 3.6f * u),
                         static_cast<int>(1.4f * u), static_cast<int>(5.6f * u)}, note);
        canvas.fillRect({static_cast<int>(ecx + 3.4f * u), static_cast<int>(ecy - 4.2f * u),
                         static_cast<int>(1.4f * u), static_cast<int>(5.6f * u)}, note);
        canvas.fillRect({static_cast<int>(ecx - 1.2f * u), static_cast<int>(ecy - 4.2f * u),
                         static_cast<int>(6.0f * u), static_cast<int>(1.6f * u)}, note);
    } else if (emoteId == "cool") {
        const ui::Color dark = ui::rgba(15, 23, 42);
        canvas.fillRect({static_cast<int>(ecx - 5.2f * u), static_cast<int>(ecy - 1.8f * u),
                         static_cast<int>(4.5f * u), static_cast<int>(3.2f * u)}, dark, 1);
        canvas.fillRect({static_cast<int>(ecx + 0.7f * u), static_cast<int>(ecy - 1.8f * u),
                         static_cast<int>(4.5f * u), static_cast<int>(3.2f * u)}, dark, 1);
        canvas.fillRect({static_cast<int>(ecx - 1.0f * u), static_cast<int>(ecy - 1.2f * u),
                         static_cast<int>(2.0f * u), static_cast<int>(1.2f * u)}, dark);
    } else if (fonts && fonts->bold.loaded()) {
        const int px = std::clamp(bh / 2, 10, 18);
        const int tw = fonts->bold.measure(emoteId, px);
        fonts->bold.draw(canvas, emoteId, centerX - tw / 2, fonts->bold.centeredY(by, bh, px), px, ui::rgba(15, 23, 42));
    }
}

void drawInteractionBalloon(ui::Canvas& canvas,
                            const ui::Fonts& fonts,
                            int anchorX,
                            int anchorTopY,
                            const std::string& itemName) {
    if (itemName.empty()) return;
    const int textPx = 19;
    const int padX = 16;
    const int iconR = 12;
    const int textW = fonts.semibold.loaded() ? fonts.semibold.measure(itemName, textPx)
                                              : static_cast<int>(itemName.size()) * 11;
    const int pillW = std::clamp(padX * 2 + iconR * 2 + 18 + textW, 120, 380);
    const int pillH = 42;
    const int px = std::clamp(anchorX - pillW / 2, 14, std::max(14, canvas.width() - pillW - 14));
    const int py = std::clamp(anchorTopY - pillH - 12, 84, std::max(84, canvas.height() - pillH - 76));

    canvas.fillRect({px + 2, py + 4, pillW, pillH}, ui::rgba(0, 0, 0, 120), 12);
    canvas.fillRect({px, py, pillW, pillH}, ui::rgba(22, 28, 40, 224), 12);
    canvas.strokeRect({px, py, pillW, pillH}, ui::rgba(160, 178, 206, 175), 1, 12);

    // Small downward triangle pointer centered toward avatar
    const int ptrX = std::clamp(anchorX, px + 16, px + pillW - 16);
    for (int i = 0; i < 6; ++i) {
        canvas.fillRect({ptrX - (5 - i), py + pillH + i, std::max(1, (5 - i) * 2 + 1), 1},
                        ui::rgba(22, 28, 40, 224));
    }

    const float btnCx = static_cast<float>(px + padX + iconR);
    const float btnCy = static_cast<float>(py + pillH / 2);
    if (fonts.bold.loaded()) {
        ui::drawFaceButton(canvas, fonts.bold, ui::g_glyphStyle.load(), ui::PadButton::Cross, btnCx, btnCy, static_cast<float>(iconR));
        fonts.semibold.drawTruncated(canvas, itemName,
                                     px + padX + iconR * 2 + 10,
                                     fonts.semibold.centeredY(py, pillH, textPx),
                                     textPx, pillW - padX * 2 - iconR * 2 - 12,
                                     ui::rgba(248, 250, 252));
    } else {
        canvas.fillCircle(btnCx, btnCy, static_cast<float>(iconR), ui::rgba(59, 130, 246));
    }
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

    // Default RoomStyle floorColor (0x6b, 0x47, 0x30) gets concept-art warm amber wood (#9c5a34)
    const bool isDefaultFloorColor = (style.floorColor == ui::rgba(0x6b, 0x47, 0x30));
    const ui::Color base = isDefaultFloorColor ? ui::rgba(0x9c, 0x5a, 0x34) : (style.floorColor | 0xFF000000u);
    const ui::Color light1 = shiftColor(base, +16, +12, +8);
    const ui::Color dark1 = shiftColor(base, -18, -14, -10);
    const ui::Color seam = isDefaultFloorColor ? ui::rgba(0x3b, 0x1e, 0x0e) : shiftColor(base, -42, -32, -24);
    const ui::Color grain = shiftColor(base, -12, -10, -7);

    const int totalW = cols * tilePx;
    const int totalH = rows * tilePx;
    canvas.fillRect({x0, y0, totalW, totalH}, base);

    const int c0 = std::max(0, (-x0) / tilePx);
    const int r0 = std::max(0, (-y0) / tilePx);
    const int c1 = std::min(cols, (canvas.width() - x0 + tilePx - 1) / tilePx);
    const int r1 = std::min(rows, (canvas.height() - y0 + tilePx - 1) / tilePx);
    if (c0 >= c1 || r0 >= r1) return;

    const std::string& pat = style.floorPattern;

    if (pat == "checker") {
        const ui::Color checkA = shiftColor(base, +20, +20, +20);
        const ui::Color checkB = shiftColor(base, -28, -26, -24);
        const int half = std::max(1, tilePx / 2);
        for (int r = r0; r < r1; ++r) {
            for (int c = c0; c < c1; ++c) {
                const int tx = x0 + c * tilePx;
                const int ty = y0 + r * tilePx;
                for (int sy = 0; sy < 2; ++sy) {
                    const int py = ty + (sy == 0 ? 0 : half);
                    const int ph = (sy == 0) ? half : (tilePx - half);
                    for (int sx = 0; sx < 2; ++sx) {
                        const int px = tx + (sx == 0 ? 0 : half);
                        const int pw = (sx == 0) ? half : (tilePx - half);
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
        const int half = std::max(2, tilePx / 2);
        const int lineT = std::max(1, tilePx / 30);
        for (int r = r0; r < r1; ++r) {
            for (int c = c0; c < c1; ++c) {
                const int tx = x0 + c * tilePx;
                const int ty = y0 + r * tilePx;
                const bool flip = ((c + r) & 1) != 0;
                canvas.fillRect({tx, ty, half, tilePx}, flip ? light1 : base);
                canvas.fillRect({tx + half, ty, tilePx - half, half}, flip ? base : dark1);
                canvas.fillRect({tx + half, ty + half, tilePx - half, tilePx - half}, light1);
                canvas.fillRect({tx, ty, tilePx, lineT}, seam);
                canvas.fillRect({tx + half, ty, lineT, tilePx}, seam);
                canvas.fillRect({tx + half, ty + half, tilePx - half, lineT}, seam);
            }
        }
        return;
    }

    if (pat == "tatami") {
        const ui::Color border = shiftColor(base, -44, -36, -26);
        const int borderT = std::max(2, tilePx / 12);
        const int weaveStep = std::max(3, tilePx / 8);
        for (int r = r0; r < r1; ++r) {
            for (int c = c0; c < c1; ++c) {
                const int tx = x0 + c * tilePx;
                const int ty = y0 + r * tilePx;
                const bool alt = ((c / 2 + r) & 1) != 0;
                canvas.fillRect({tx, ty, tilePx, tilePx}, alt ? light1 : base);
                for (int i = borderT; i < tilePx - borderT; i += weaveStep) {
                    if (alt) canvas.fillRect({tx + i, ty, 1, tilePx}, grain);
                    else canvas.fillRect({tx, ty + i, tilePx, 1}, grain);
                }
                if ((c & 1) == 0) canvas.fillRect({tx, ty, borderT, tilePx}, border);
                if ((c & 1) == 1) canvas.fillRect({tx + tilePx - borderT, ty, borderT, tilePx}, border);
                canvas.fillRect({tx, ty, tilePx, std::max(1, borderT / 2)}, border);
                canvas.fillRect({tx, ty + tilePx - std::max(1, borderT / 2), tilePx, std::max(1, borderT / 2)}, border);
            }
        }
        return;
    }

    if (pat == "slate") {
        const int halfH = std::max(2, tilePx / 2);
        const int jointT = std::max(1, tilePx / 24);
        for (int r = r0; r < r1; ++r) {
            for (int c = c0; c < c1; ++c) {
                const int tx = x0 + c * tilePx;
                const int ty = y0 + r * tilePx;
                for (int sub = 0; sub < 2; ++sub) {
                    const int sy = ty + (sub == 0 ? 0 : halfH);
                    const int sh = (sub == 0) ? halfH : (tilePx - halfH);
                    const uint32_t h = tileHash(c, r * 2 + sub, 91u);
                    const int delta = static_cast<int>(h % 19u) - 9;
                    canvas.fillRect({tx, sy, tilePx, sh}, shiftColor(base, delta, delta, delta));
                    canvas.fillRect({tx, sy, tilePx, jointT}, seam);
                    const int splitX = tx + ((sub == 0) ? (tilePx / 3) : ((tilePx * 2) / 3));
                    canvas.fillRect({splitX, sy, jointT, sh}, seam);
                    canvas.fillRect({tx + 2, sy + jointT, tilePx - 4, 1}, light1);
                }
            }
        }
        return;
    }

    // Default: "planks" — rich staggered long floorboards with warm tone variation, bevel & dark seams
    const int plankH = std::max(4, tilePx / 2);
    const int seamT = std::max(2, tilePx / 18);
    const int visX0 = x0 + c0 * tilePx;
    const int visX1 = std::min(x0 + totalW, x0 + c1 * tilePx);
    const int boardW = std::max(tilePx * 2, tilePx * 3);
    const int stepHalf = std::max(1, tilePx / 2);

    for (int r = r0; r < r1; ++r) {
        for (int sub = 0; sub < 2; ++sub) {
            const int plankRow = r * 2 + sub;
            const int sy = y0 + r * tilePx + (sub == 0 ? 0 : plankH);
            const int sh = (sub == 0) ? plankH : (tilePx - plankH);
            const int rowStagger = ((plankRow * 5 + static_cast<int>(tileHash(0, plankRow, 71u) % 3u)) % 6) * stepHalf;

            const int startSpan = static_cast<int>(std::floor(static_cast<float>((visX0 - x0) + rowStagger) / static_cast<float>(boardW))) - 1;
            const int endSpan = static_cast<int>(std::ceil(static_cast<float>((visX1 - x0) + rowStagger) / static_cast<float>(boardW))) + 1;

            for (int sp = startSpan; sp <= endSpan; ++sp) {
                const int rawX = x0 + sp * boardW - rowStagger;
                const int drawX0 = std::max(visX0, rawX);
                const int drawX1 = std::min(visX1, rawX + boardW);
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
                    canvas.fillRect({drawX0, sy + sh / 2, drawW, sh - sh / 2 - seamH}, lowBand);
                }
                canvas.fillRect({drawX0, sy, drawW, 1}, topSheen);
                canvas.fillRect({drawX0, sy + sh - seamH, drawW, seamH}, softSeam);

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

void LoftRenderer::drawWallRegion(ui::Canvas& canvas,
                                  int x0,
                                  int y0,
                                  int widthPx,
                                  int tilePx,
                                  const RoomStyle& style) {
    if (widthPx <= 0 || tilePx <= 0) return;

    const int wallH = std::max(12, static_cast<int>(std::round(4.8f * static_cast<float>(tilePx))));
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
            const int step = std::max(8, tilePx / 2);
            const int startOffset = ((cx0 - x0) / step) * step;
            for (int gx = x0 + startOffset; gx < cx1; gx += step) {
                if (gx >= cx0) canvas.fillRect({gx, faceY, 1, faceH}, gridLine);
            }
            for (int gy = faceY; gy < faceY + faceH; gy += step) {
                canvas.fillRect({cx0, gy, cw, 1}, gridLine);
                for (int gx = x0 + startOffset; gx < cx1; gx += step) {
                    if (gx >= cx0) canvas.fillRect({gx - 1, gy - 1, 3, 3}, gridNode);
                }
            }
        } else if (pat == "brick") {
            const ui::Color mortar = shiftColor(base, -24, -22, -20);
            const ui::Color hi = shiftColor(base, +12, +10, +8);
            canvas.fillRect({cx0, faceY, cw, faceH}, mortar);
            const int bw = std::max(10, tilePx / 2);
            const int bh = std::max(6, tilePx / 4);
            const int gap = std::max(1, tilePx / 28);
            int rowIdx = 0;
            for (int by = faceY; by < faceY + faceH; by += bh) {
                const int rh = std::min(bh - gap, faceY + faceH - by);
                if (rh <= 0) break;
                const int shift = (rowIdx & 1) ? (bw / 2) : 0;
                const int firstBx = x0 + (((cx0 - x0 + shift) / bw) * bw) - shift - bw;
                for (int bx = firstBx; bx < cx1; bx += bw) {
                    const int drawX = std::max(cx0, bx);
                    const int drawEnd = std::min(cx1, bx + bw - gap);
                    if (drawEnd <= drawX) continue;
                    const uint32_t h = tileHash(bx / std::max(1, bw), rowIdx, 43u);
                    const int d = static_cast<int>(h % 17u) - 8;
                    canvas.fillRect({drawX, by, drawEnd - drawX, rh}, shiftColor(base, d, d * 3 / 4, d / 2));
                    canvas.fillRect({drawX, by, drawEnd - drawX, 1}, hi);
                }
                ++rowIdx;
            }
        } else if (pat == "woodSlat") {
            const ui::Color slatA = base;
            const ui::Color slatB = shiftColor(base, +12, +10, +8);
            const ui::Color groove = shiftColor(base, -32, -30, -26);
            const int sw = std::max(4, tilePx / 6);
            const int gap = std::max(1, sw / 4);
            const int firstX = x0 + ((cx0 - x0) / sw) * sw;
            int idx = (cx0 - x0) / sw;
            for (int sx = firstX; sx < cx1; sx += sw, ++idx) {
                const int dx = std::max(cx0, sx);
                const int de = std::min(cx1, sx + sw - gap);
                if (de > dx) canvas.fillRect({dx, faceY, de - dx, faceH}, (idx & 1) ? slatB : slatA);
                const int gx = sx + sw - gap;
                if (gx >= cx0 && gx < cx1) canvas.fillRect({gx, faceY, std::min(gap, cx1 - gx), faceH}, groove);
            }
        } else if (pat == "stripes") {
            const ui::Color stripeA = base;
            const ui::Color stripeB = shiftColor(base, +14, +14, +16);
            const ui::Color pin = shiftColor(base, -10, -10, -8);
            const int sw = std::max(6, tilePx / 3);
            const int firstX = x0 + ((cx0 - x0) / sw) * sw;
            int idx = (cx0 - x0) / sw;
            for (int sx = firstX; sx < cx1; sx += sw, ++idx) {
                const int dx = std::max(cx0, sx);
                const int de = std::min(cx1, sx + sw);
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
                                       uint8_t activeTableSides) {
    if (tilePx <= 0 || alpha == 0) return;

    const auto [dw, dh] = rotatedItemDims(item.catalogId, item.rot);
    const int footW = dw * tilePx;
    const int footH = dh * tilePx;
    const int baseY = item.onSurface ? (screenY - (tilePx * 4) / 32) : screenY;
    const int footBotY = baseY + footH;
    const std::string& id = item.catalogId;

    // Resolve embedded sprite name (4-direction sofas: rot 0=Up->back, 1=Right->v flip, 2=Down->h, 3=Left->v)
    std::string spriteKey = id;
    bool flipX = false;
    if (isSofaId(id)) {
        const std::string base = (id == "sofa") ? "sofa_navy" : id;
        const int r = ((item.rot % 4) + 4) % 4;
        if (r == 0) {
            spriteKey = base + "_back";
        } else if (r == 2) {
            spriteKey = base + "_h";
        } else {
            spriteKey = base + "_v";
            flipX = (r == 1);
        }
    }

    const ui::Image* spr = getEmbeddedSprite(spriteKey);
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
            // Strictly 2 equally-spaced middle slots on the 4x2 wooden tabletop (left=30%, right=70%, centered Y=52%)
            const bool isLeftSlot = (item.tx < parent->tx + 2);
            outCx = pScreenX + (pFootW * (isLeftSlot ? 30 : 70)) / 100;
            outBotY = pScreenY + (pFootH * 52) / 100;
            return true;
        }
        if (isFridgeId(parent->catalogId)) {
            // Centered cleanly on top of fridge / fridge_slim's flat gray top lid
            const ui::Image* fridgeSpr = getEmbeddedSprite(parent->catalogId);
            const int fDstW = pFootW;
            const int fDstH = fridgeSpr ? std::max(tilePx, (fDstW * fridgeSpr->h) / fridgeSpr->w) : tilePx * 2;
            const int wallSnug = (parent->ty > 0 && parent->ty <= 2) ? static_cast<int>(std::round(0.28f * tilePx)) : 0;
            const int fTopY = (pFootBotY - wallSnug) - fDstH;
            outCx = pScreenX + pFootW / 2;
            outBotY = fTopY + (fDstH * 14) / 100;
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
            const ui::Image* rackSpr = getEmbeddedSprite("tv_rack");
            const int rDstW = pFootW;
            const int rDstH = rackSpr ? std::max(tilePx, (rDstW * rackSpr->h) / rackSpr->w) : tilePx * 2;
            const int wallSnug = (parent->ty > 0 && parent->ty <= 2) ? static_cast<int>(std::round(0.28f * tilePx)) : 0;
            const int rTopY = (pFootBotY - wallSnug) - rDstH;
            outCx = screenX + footW / 2;
            outBotY = rTopY + (rDstH * 24) / 100;
            return true;
        }
        return false;
    };

    if (isWallTvId(id)) {
        // Wall-mounted matte 4K TV above tv_rack (no overflowing box; soft room glow handled by dynamic lighting)
        const int dstW = footW;
        const int dstH = std::max(tilePx, (dstW * spr->h) / spr->w);
        const int dstY = screenY - static_cast<int>(std::round(2.42f * tilePx));
        dst = {screenX, dstY, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
        if (item.usesLeft > 0) {
            drawTvWallScreenOverlay(canvas, id, dst, nowSeconds, alpha);
        }
    } else if (id == "trophy_wall") {
        // Wall-mounted illuminated trophy showcase cabinet hanging cleanly on the back wall
        const int dstW = footW;
        const int dstH = std::max(tilePx, (dstW * spr->h) / spr->w);
        const int dstY = screenY - static_cast<int>(std::round(2.46f * tilePx));
        dst = {screenX, dstY, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
    } else if (id == "tv_rack" || id == "tv_console" ||
               id == "arcade_kart" || isFridgeId(id) || id == "bookshelf") {
        // Tall wall/floor furniture anchored along baseboard (if ty == 2 in room) or tile bottom
        const int dstW = footW;
        const int dstH = std::max(tilePx, (dstW * spr->h) / spr->w);
        const int wallSnug = (item.ty > 0 && item.ty <= 2) ? static_cast<int>(std::round(0.28f * tilePx)) : 0;
        const int anchorBotY = footBotY - wallSnug;
        dst = {screenX, anchorBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, flipX);
        if (id == "tv_rack") {
            // Code-driven tech LEDs: Soundbar cyan status LED + VHS retro green digital clock
            const float pulse = 0.68f + 0.32f * std::sin(nowSeconds * 2.2f);
            const uint8_t ledA = static_cast<uint8_t>(std::round(225.0f * pulse));
            const int sbX = dst.x + static_cast<int>(std::round(dst.w * 0.625f));
            const int sbY = dst.y + static_cast<int>(std::round(dst.h * 0.532f));
            const int ledSz = std::max(2, dst.w / 100);
            canvas.fillRect({sbX, sbY, ledSz, ledSz}, applyAlpha(ui::rgba(72, 224, 255, ledA), alpha));

            // VHS green digital VFD clock (x=[0.583..0.621], y=[0.722..0.754]) + blinking colon + power LED
            const int ckX = dst.x + static_cast<int>(std::round(dst.w * 0.583f));
            const int ckY = dst.y + static_cast<int>(std::round(dst.h * 0.726f));
            const int ckW = std::max(6, static_cast<int>(std::round(dst.w * 0.038f)));
            const int ckH = std::max(3, static_cast<int>(std::round(dst.h * 0.030f)));
            const ui::Color vfdGreen = applyAlpha(ui::rgba(46, 232, 132, 230), alpha);
            const int digW = std::max(1, ckW / 6);
            canvas.fillRect({ckX + 1, ckY, digW, ckH}, vfdGreen);
            canvas.fillRect({ckX + 1 + digW + 1, ckY, digW, ckH}, vfdGreen);
            if (static_cast<int>(std::floor(nowSeconds * 2.0f)) % 2 == 0) {
                canvas.fillRect({ckX + ckW / 2, ckY, 1, std::max(1, ckH / 2)}, vfdGreen);
            }
            canvas.fillRect({ckX + ckW - 2 * digW - 2, ckY, digW, ckH}, vfdGreen);
            canvas.fillRect({ckX + ckW - digW - 1, ckY, digW, ckH}, vfdGreen);

            const int pwrX = dst.x + static_cast<int>(std::round(dst.w * 0.376f));
            const int pwrY = dst.y + static_cast<int>(std::round(dst.h * 0.793f));
            canvas.fillRect({pwrX, pwrY, std::max(2, ledSz), std::max(1, ledSz - 1)},
                            applyAlpha(ui::rgba(220, 235, 92, 210), alpha));
        }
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

        const ui::Rect hole{
            dst.x + (dst.w * 4) / std::max(1, spr->w),
            dst.y + (dst.h * 4) / std::max(1, spr->h),
            std::max(8, (dst.w * (spr->w - 8)) / std::max(1, spr->w)),
            std::max(8, (dst.h * (spr->h - (isRain ? 20 : 8))) / std::max(1, spr->h))
        };
        if (isRain) {
            drawRainWindowBackdrop(canvas, hole, nowSeconds, alpha);
        } else {
            drawCityWindowBackdrop(canvas, hole, nowSeconds, alpha);
        }
        drawScaledImage(canvas, *spr, dst, alpha, false);
        drawWindowDecorOverlay(canvas, dst, style, nowSeconds, alpha);
    } else if (id == "neon_sign") {
        const int dstW = footW;
        const int dstH = std::max(tilePx / 2, (dstW * spr->h) / spr->w);
        dst = {screenX, screenY + (footH - dstH) / 4, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
    } else if (id == "rug_blue" || id == "rug_emerald") {
        // Render strictly 1:1 with grid footprint so placement never extends outside walls
        dst = {screenX, screenY, footW, footH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
    } else if (isSofaId(id)) {
        const int dstW = footW;
        const int dstH = std::max(tilePx, (dstW * spr->h) / spr->w);
        dst = {screenX, footBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, flipX);
    } else if (id == "counter") {
        // Exact 1:1 4x2 grid (256x128 sprite): zero overhang outside grid or bottom wall!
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
    } else if (isStoolId(id)) {
        // Compact cozy 1x1 stool strictly aligned with its own grid tile (zero phantom collider).
        // Around 3x2 round tables, N/S/E/W stools sit symmetrically close (North legs naturally tuck behind rim).
        const int dstW = std::max(12, static_cast<int>(std::round(0.72f * tilePx)));
        const int dstH = std::max(14, (dstW * spr->h) / spr->w);
        int tuckX = 0;
        int tuckY = 0;
        for (const PlacedItem& tbl : map.placedItems()) {
            if (tbl.onSurface || !isRoundTableId(tbl.catalogId)) continue;
            const auto [tw, th] = rotatedItemDims(tbl.catalogId, tbl.rot);
            if (item.tx >= tbl.tx && item.tx < tbl.tx + tw && item.ty == tbl.ty - 1) {
                tuckY = static_cast<int>(std::round(0.24f * tilePx));  // North: legs tuck neatly behind back rim
                break;
            }
            if (item.tx >= tbl.tx && item.tx < tbl.tx + tw && item.ty == tbl.ty + th) {
                tuckY = -static_cast<int>(std::round(0.32f * tilePx)); // South: snugs right up to front rim
                break;
            }
            if (item.ty >= tbl.ty && item.ty < tbl.ty + th && item.tx == tbl.tx - 1) {
                tuckX = static_cast<int>(std::round(0.14f * tilePx));
                tuckY = (item.ty == tbl.ty)
                            ? static_cast<int>(std::round(0.18f * tilePx))
                            : -static_cast<int>(std::round(0.18f * tilePx));
                break;
            }
            if (item.ty >= tbl.ty && item.ty < tbl.ty + th && item.tx == tbl.tx + tw) {
                tuckX = -static_cast<int>(std::round(0.14f * tilePx));
                tuckY = (item.ty == tbl.ty)
                            ? static_cast<int>(std::round(0.18f * tilePx))
                            : -static_cast<int>(std::round(0.18f * tilePx));
                break;
            }
        }
        dst = {screenX + (footW - dstW) / 2 + tuckX, footBotY - dstH + tuckY, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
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
            const int dstW = static_cast<int>(std::round((isEW ? 1.16f : 1.66f) * tilePx));
            const int dstH = std::max(tilePx, (dstW * baseSpr->h) / baseSpr->w);
            dst = {cx - dstW / 2, cy - dstH / 2, dstW, dstH};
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
            const int dstW = static_cast<int>(std::round(1.58f * tilePx));
            const int dstH = std::max(tilePx, (dstW * baseSpr->h) / baseSpr->w);
            dst = {cx - dstW / 2, cy - dstH / 2, dstW, dstH};
            drawScaledImage(canvas, *baseSpr, dst, alpha, false);

            uint8_t sides = 0;
            if (mode == 0) {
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
        const float wTiles = (id == "lamp_tripod") ? 1.34f
                           : ((id == "lamp_neon") ? 0.78f : 1.15f);
        const int dstW = std::max(14, static_cast<int>(std::round(wTiles * tilePx)));
        const int dstH = std::max(tilePx, (dstW * spr->h) / spr->w);
        const int wallSnug = (!item.onSurface && item.ty == 3) ? static_cast<int>(std::round(0.24f * tilePx)) : 0;
        int drawCx = screenX + footW / 2;
        int anchorBotY = footBotY - wallSnug;
        resolveSurfaceAnchor(drawCx, anchorBotY);
        dst = {drawCx - dstW / 2, anchorBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
        if (id == "lamp_neon") {
            drawNeonLampRgbOverlay(canvas, dst, nowSeconds, alpha);
        }
    } else {
        // Tabletop items & 1x1 consumables (food_pizza, food_cake, food_choco, food_bread, drink_pack, mini_console)
        int drawCx = screenX + footW / 2;
        int drawBotY = footBotY - tilePx / 12;
        const float itemScaleW = (id == "mini_console") ? 1.06f : 1.08f;
        resolveSurfaceAnchor(drawCx, drawBotY);

        const int dstW = std::max(12, static_cast<int>(std::round(itemScaleW * tilePx)));
        const int dstH = std::max(12, (dstW * spr->h) / spr->w);
        dst = {drawCx - dstW / 2, drawBotY - dstH, dstW, dstH};
        drawScaledImage(canvas, *spr, dst, alpha, false);
        if (spec && spec->consumable.enabled && item.usesLeft >= 0) {
            drawUsesBadge(canvas, fonts, dst.x + 4, dst.y - tilePx / 12, std::max(22, (dstW * 3) / 4), item.usesLeft, alpha);
        }
    }
}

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
                                     const std::string& emoteId) {
    if (scale <= 0.05f) return;

    std::array<uint32_t, kAvW * kAvH> buf;
    composeModularAvatar(buf, cfg, facing, animPhase, moving, sitting);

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
    const int seatAdjustY = sitting
                                ? static_cast<int>(std::round(((facing == Facing::Up) ? 8.0f : -2.0f) * scale))
                                : 0;
    const ui::Rect dst{centerX - dstW / 2, footY - footOffset + seatAdjustY, dstW, dstH};

    if (!sitting) {
        drawEllipticalShadow(canvas, static_cast<float>(centerX), static_cast<float>(footY),
                             dstW * 0.20f, dstW * 0.08f, 255);
    }

    drawScaledImage(canvas, composed, dst, 255, false);

    // Held food/drink sprite miniature near right hand
    if (held && held->active()) {
        std::string holdSprName = held->catalogId;
        const ui::Image* holdSpr = getEmbeddedSprite(holdSprName);
        if (!holdSpr) {
            holdSpr = getEmbeddedSprite(held->kind == "drink" ? "drink_pack" : "food_pizza");
        }
        const int itemSize = std::max(12, static_cast<int>(std::round(22.0f * scale)));
        const int sipLift = held->sipping ? static_cast<int>(std::round(6.0f * scale)) : 0;
        const int hx = (facing == Facing::Left) ? (centerX - dstW / 3 - itemSize / 2)
                                                : (centerX + dstW / 3 - itemSize / 2);
        const int hy = footY - static_cast<int>(std::round(dstH * 0.42f)) - sipLift;
        if (holdSpr) {
            const int ih = std::max(10, (itemSize * holdSpr->h) / holdSpr->w);
            drawScaledImage(canvas, *holdSpr, {hx, hy, itemSize, ih}, 255, false);
        } else {
            canvas.fillCircle(static_cast<float>(hx + itemSize / 2), static_cast<float>(hy + itemSize / 2),
                              itemSize * 0.4f, held->color);
        }
    }

    if (!emoteId.empty()) {
        drawEmoteBubble(canvas, fonts, centerX, dst.y + static_cast<int>(std::round(dstH * 0.05f)), scale, emoteId);
    }
}

void LoftRenderer::drawAvatarPartThumbnail(ui::Canvas& canvas,
                                           ui::Rect box,
                                           const AvatarConfig& baseCfg,
                                           const std::string& category,
                                           const std::string& optionId) {
    if (box.w <= 0 || box.h <= 0) return;
    ClipGuard clip(canvas, box);

    const bool isFaceCloseUp = (category == "eye" || category == "mouth");
    const ui::Color bg = isFaceCloseUp ? ui::rgba(26, 34, 52) : ui::rgba(20, 26, 40);
    canvas.fillRect(box, bg, 8);

    AvatarConfig cfg = baseCfg;
    ui::Rect srcCrop{16, 6, 32, 32};

    if (category == "eye") {
        cfg.hairStyle = "bald";
        cfg.mouthStyle = "none";
        cfg.accessoryStyle = "none";
        cfg.eyeStyle = optionId;
        srcCrop = {21, 18, 22, 13};
    } else if (category == "mouth") {
        cfg.hairStyle = "bald";
        cfg.eyeStyle = "none";
        cfg.accessoryStyle = "none";
        cfg.mouthStyle = optionId;
        srcCrop = {22, 24, 20, 10};
    } else if (category == "hair") {
        cfg.hairStyle = optionId;
        cfg.accessoryStyle = "none";
        srcCrop = {14, 5, 36, 36};
    } else if (category == "accessory") {
        cfg.accessoryStyle = optionId;
        srcCrop = {15, 7, 34, 24};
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
    drawScaledSubImage(canvas, composed, srcCrop, dst, 255, false);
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

void LoftRenderer::drawShopItemPreview(ui::Canvas& canvas,
                                       const ui::Fonts& fonts,
                                       ui::Rect box,
                                       const LoftMap& map,
                                       const std::string& kind,
                                       const std::string& itemId,
                                       float nowSeconds) {
    if (box.w <= 0 || box.h <= 0) return;
    ClipGuard clip(canvas, box);

    RoomStyle previewStyle = map.roomStyle();
    if (kind == "floor") previewStyle.floorPattern = itemId;
    else if (kind == "wall") previewStyle.wallPattern = itemId;
    else if (kind == "winDecor") previewStyle.windowDecor = itemId;

    const FurnitureSpec* spec = findFurnitureSpec(itemId);
    const auto [dw, dh] = spec ? rotatedItemDims(itemId, 0) : std::pair<int, int>{1, 1};

    const int maxTilesW = (itemId == "rug_blue") ? 10 : std::max(4, dw + 1);
    const int tilePx = std::clamp(std::min(box.w / maxTilesW, box.h / 9), 26, 56);

    const int wallH = static_cast<int>(std::round(4.8f * tilePx));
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
        previewItem.rot = isSofaId(itemId) ? 2 : 0;
        previewItem.usesLeft = isWallTvId(itemId) ? 0
                             : (spec->consumable.enabled ? spec->consumable.maxUses : -1);

        const int itemW = dw * tilePx;
        const int itemH = dh * tilePx;
        const int sx = box.x + (box.w - itemW) / 2;
        int sy = box.y + wallH + std::max(tilePx / 4, (box.h - wallH - itemH) / 2);
        if (spec->placement == PlacementType::Window) {
            sy = box.y + static_cast<int>(std::round(3.2f * tilePx));
        } else if (spec->placement == PlacementType::Tall) {
            sy = box.y + static_cast<int>(std::round(4.1f * tilePx));
        }

        drawPlacedFurniture(canvas, &fonts, previewItem, map, previewStyle, sx, sy, tilePx, nowSeconds);

        if (spec->light.enabled) {
            const float zoomScale = static_cast<float>(tilePx) / static_cast<float>(kTileSize);
            const float rad = std::max(tilePx * 2.5f, static_cast<float>(spec->light.radiusPx) * zoomScale);
            uint8_t lr = rOf(spec->light.tint);
            uint8_t lg = gOf(spec->light.tint);
            uint8_t lb = bOf(spec->light.tint);
            if (itemId == "lamp_neon") {
                const RgbTriplet rgb = neonLampRgbColor(nowSeconds);
                lr = rgb.r;
                lg = rgb.g;
                lb = rgb.b;
            }
            previewLights.push_back({sx + itemW * 0.5f,
                                     sy + itemH * 0.5f,
                                     rad,
                                     lr, lg, lb,
                                     static_cast<float>(ui::alphaOf(spec->light.tint)) / 255.0f});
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
                              const std::unordered_map<std::string, uint8_t>* activeTableSides) {
    if (canvas.width() <= 0 || canvas.height() <= 0) return;

    canvas.clear(ui::rgba(0x14, 0x18, 0x22));

    const float effZoom = std::max(0.25f, zoom);
    const int tilePx = std::max(4, static_cast<int>(std::round(static_cast<float>(kTileSize) * effZoom)));

    auto worldToScreenX = [&](float wx) -> int {
        return static_cast<int>(std::round((wx - cameraX) * effZoom));
    };
    auto worldToScreenY = [&](float wy) -> int {
        return static_cast<int>(std::round((wy - cameraY) * effZoom));
    };

    const int roomX = worldToScreenX(0.0f);
    const int roomW = map.width() * tilePx;
    const int innerW = std::max(0, map.width() - 2) * tilePx;
    const int wallTopY = worldToScreenY(-2.2f * static_cast<float>(kTileSize));
    const int wallBotY = worldToScreenY(2.6f * static_cast<float>(kTileSize));
    const int roomBotY = worldToScreenY(static_cast<float>(map.height() * kTileSize));
    const int outerPad = std::max(4, tilePx / 5);

    const int rimThick = std::max(4, tilePx / 3);
    const int frameX = roomX + tilePx - rimThick;
    const int frameW = innerW + rimThick * 2;
    const int topRimH = rimThick;

    // Outer dark architectural bezel (#141822 + flush #2a3140 wall rim with zero corner overhang)
    canvas.fillRect({frameX - outerPad, wallTopY - topRimH - outerPad,
                     frameW + outerPad * 2, (roomBotY - wallTopY) + topRimH + outerPad * 2},
                    ui::rgba(0x14, 0x18, 0x22), 4);
    canvas.fillRect({frameX, wallTopY - topRimH,
                     frameW, (roomBotY - wallTopY) + topRimH},
                    ui::rgba(0x2a, 0x31, 0x40), 2);

    // Architectural Back Wall (-2.2 .. 2.6 tiles) & Warm Wood Interior Floor (2.6 .. height-1)
    drawWallRegion(canvas, roomX + tilePx, wallTopY, innerW, tilePx, activeStyle);
    const int floorRows = std::max(1, map.height() - 3);
    if (map.width() > 2) {
        drawFloorRegion(canvas, roomX + tilePx, wallBotY, map.width() - 2, floorRows, tilePx, activeStyle);
    }

    // Side & bottom cutaway wall rims matching LoftMap colliders (tx==0, tx==width-1, ty==height-1)
    const ui::Color wallTrim = ui::rgba(0x2a, 0x31, 0x40);
    const ui::Color wallEdge = ui::rgba(0x14, 0x18, 0x22);
    const ui::Color wallLip = ui::rgba(0x47, 0x52, 0x66);
    // Left wall (tx==0)
    canvas.fillRect({roomX, wallTopY, tilePx, roomBotY - wallTopY}, wallEdge);
    canvas.fillRect({roomX + tilePx - rimThick, wallTopY, rimThick, roomBotY - wallTopY}, wallTrim);
    canvas.fillRect({roomX + tilePx - 1, wallTopY, 1, roomBotY - wallTopY}, wallLip);
    // Right wall (tx==width-1)
    if (map.width() > 1) {
        const int rx = roomX + (map.width() - 1) * tilePx;
        canvas.fillRect({rx, wallTopY, tilePx, roomBotY - wallTopY}, wallEdge);
        canvas.fillRect({rx, wallTopY, rimThick, roomBotY - wallTopY}, wallTrim);
        canvas.fillRect({rx, wallTopY, 1, roomBotY - wallTopY}, wallLip);
    }
    // Bottom cutaway wall (ty==height-1) with recessed central doorway corridor (tx=11..13)
    if (map.height() > 1) {
        const int by = roomBotY - tilePx;
        canvas.fillRect({roomX, by, roomW, tilePx}, wallEdge);
        canvas.fillRect({roomX + tilePx - rimThick, by, innerW + rimThick * 2, rimThick}, wallTrim);
        canvas.fillRect({roomX + tilePx, by, innerW, 2}, wallLip);

        // Recessed exit corridor at tx = 11..13 (3 tiles wide) matching v9
        if (map.width() >= 15) {
            const int doorX = roomX + 11 * tilePx;
            const int doorW = 3 * tilePx;
            const int corrH = tilePx + outerPad;
            const int jambW = std::max(4, tilePx / 5);

            // Cutaway frame & outer jamb notches
            canvas.fillRect({doorX - jambW - 2, by - 2, doorW + jambW * 2 + 4, corrH + 2}, wallEdge, 2);
            {
                ClipGuard corrClip(canvas, {doorX, by, doorW, corrH});
                drawFloorRegion(canvas, roomX + tilePx, by, map.width() - 2, 2, tilePx, activeStyle);
                // Progressive smooth corridor shadow fading into exterior dark (#141822)
                for (int y = by; y < by + corrH; ++y) {
                    const float t = static_cast<float>(y - by) / static_cast<float>(std::max(1, corrH - 1));
                    const uint8_t shadeA = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(42.0f + t * t * 198.0f)), 0, 240));
                    canvas.fillRect({doorX, y, doorW, 1}, ui::rgba(0x14, 0x18, 0x22, shadeA));
                }
            }

            // Doorway jambs & threshold sill strip
            canvas.fillRect({doorX - jambW, by, jambW, corrH}, wallTrim);
            canvas.fillRect({doorX - 1, by, 1, corrH}, wallLip);
            canvas.fillRect({doorX + doorW, by, jambW, corrH}, wallTrim);
            canvas.fillRect({doorX + doorW, by, 1, corrH}, wallLip);
            canvas.fillRect({doorX, by, doorW, std::max(2, tilePx / 12)}, ui::rgba(0x3b, 0x1e, 0x0e));
            canvas.fillRect({doorX, by + std::max(2, tilePx / 12), doorW, std::max(1, tilePx / 24)}, ui::rgba(0x7c, 0x48, 0x28, 175));

            // Subtle cream downward exit chevron centered cleanly inside doorway tile above HUD bar
            const float chevCx = static_cast<float>(doorX) + static_cast<float>(doorW) * 0.5f;
            const float chevCy = static_cast<float>(by) + static_cast<float>(tilePx) * 0.34f;
            const float cs = std::max(5.0f, static_cast<float>(tilePx) * 0.19f);
            const ui::Color chevShadow = ui::rgba(0x14, 0x18, 0x22, 215);
            const ui::Color chevCol = ui::rgba(241, 245, 249, 228);
            canvas.line(chevCx - cs, chevCy - cs * 0.45f + 1.5f, chevCx, chevCy + cs * 0.45f + 1.5f, 2.5f, chevShadow);
            canvas.line(chevCx, chevCy + cs * 0.45f + 1.5f, chevCx + cs, chevCy - cs * 0.45f + 1.5f, 2.5f, chevShadow);
            canvas.line(chevCx - cs, chevCy - cs * 0.45f, chevCx, chevCy + cs * 0.45f, 2.2f, chevCol);
            canvas.line(chevCx, chevCy + cs * 0.45f, chevCx + cs, chevCy - cs * 0.45f, 2.2f, chevCol);
        }
    }

    // Placement grid overlay (Design / Inventory carry mode)
    if (showGrid && map.width() > 2 && map.height() > 4) {
        const ui::Color gridCol = ui::rgba(255, 255, 255, 34);
        const int floorX = roomX + tilePx;
        const int floorY = worldToScreenY(3.0f * static_cast<float>(kTileSize));
        const int floorH = (map.height() - 4) * tilePx;
        for (int tx = 1; tx <= map.width() - 1; ++tx) {
            const int gx = roomX + tx * tilePx;
            if (gx >= 0 && gx < canvas.width()) canvas.fillRect({gx, floorY, 1, floorH}, gridCol);
        }
        for (int ty = 3; ty <= map.height() - 1; ++ty) {
            const int gy = worldToScreenY(static_cast<float>(ty * kTileSize));
            if (gy >= 0 && gy < canvas.height()) canvas.fillRect({floorX, gy, innerW, 1}, gridCol);
        }
    }

    // Layer 1: Back-wall Windows, Neon Signs, Architectural Posters & Floor Rugs
    const auto& items = map.placedItems();
    bool hasRightWallWindow = false;
    for (const PlacedItem& it : items) {
        const FurnitureSpec* spec = findFurnitureSpec(it.catalogId);
        if (spec && spec->placement == PlacementType::Window) {
            if (it.tx + rotatedItemDims(it.catalogId, it.rot).first > 17) {
                hasRightWallWindow = true;
            }
            drawPlacedFurniture(canvas, &fonts, it, map, activeStyle,
                                worldToScreenX(static_cast<float>(it.tx * kTileSize)),
                                worldToScreenY(static_cast<float>(it.ty * kTileSize)),
                                tilePx, nowSeconds);
        }
    }

    // Architectural game posters & PSBox neon sign on right back wall when unobstructed by window items
    if (!hasRightWallWindow) {
        if (const ui::Image* p1 = getEmbeddedSprite("poster_1")) {
            const int pw = static_cast<int>(std::round(1.35f * tilePx));
            const int ph = std::max(tilePx, (pw * p1->h) / p1->w);
            drawScaledImage(canvas, *p1,
                            {worldToScreenX(17.25f * kTileSize), worldToScreenY(-1.75f * kTileSize), pw, ph});
        }
        if (const ui::Image* ns = getEmbeddedSprite("neon_sign")) {
            const int nw = static_cast<int>(std::round(2.15f * tilePx));
            const int nh = std::max(tilePx / 2, (nw * ns->h) / ns->w);
            const int nx = worldToScreenX(18.85f * kTileSize);
            const int ny = worldToScreenY(-1.55f * kTileSize);
            canvas.fillRect({nx - 4, ny - 4, nw + 8, nh + 8}, ui::rgba(56, 189, 248, 28), 6);
            drawScaledImage(canvas, *ns, {nx, ny, nw, nh});
        }
        if (const ui::Image* p2 = getEmbeddedSprite("poster_2")) {
            const int pw = static_cast<int>(std::round(1.35f * tilePx));
            const int ph = std::max(tilePx, (pw * p2->h) / p2->w);
            drawScaledImage(canvas, *p2,
                            {worldToScreenX(21.30f * kTileSize), worldToScreenY(-1.75f * kTileSize), pw, ph});
        }
    }

    for (const PlacedItem& it : items) {
        const FurnitureSpec* spec = findFurnitureSpec(it.catalogId);
        if (spec && spec->placement == PlacementType::Rug) {
            drawPlacedFurniture(canvas, &fonts, it, map, activeStyle,
                                worldToScreenX(static_cast<float>(it.tx * kTileSize)),
                                worldToScreenY(static_cast<float>(it.ty * kTileSize)),
                                tilePx, nowSeconds);
        }
    }

    // Layer 2: Unified Y-Sorted Render List (furniture + onSurface items + player avatar)
    struct RenderEntry {
        float sortY = 0.0f;
        int subLayer = 0; // -1 = sitting behind sofa_back, 0 = furniture/standing avatar, 1 = onSurface item, 2 = sitting front
        bool isAvatar = false;
        const PlacedItem* item = nullptr;
    };

    std::vector<RenderEntry> drawList;
    drawList.reserve(items.size() + 1);

    for (const PlacedItem& it : items) {
        const FurnitureSpec* spec = findFurnitureSpec(it.catalogId);
        if (spec && (spec->placement == PlacementType::Window || spec->placement == PlacementType::Rug)) {
            continue;
        }
        if (it.onSurface) {
            float parentSortY = 0.0f;
            const PlacedItem* parent = it.parentUid.empty() ? nullptr : map.findPlacedByUid(it.parentUid);
            if (parent) {
                const auto pdims = rotatedItemDims(parent->catalogId, parent->rot);
                parentSortY = static_cast<float>((parent->ty + pdims.second) * kTileSize);
            } else {
                const auto dims = rotatedItemDims(it.catalogId, it.rot);
                parentSortY = static_cast<float>((it.ty + dims.second) * kTileSize);
            }
            drawList.push_back({parentSortY, 1, false, &it});
        } else {
            const auto dims = rotatedItemDims(it.catalogId, it.rot);
            const float sortY = static_cast<float>((it.ty + dims.second) * kTileSize);
            drawList.push_back({sortY, 0, false, &it});
        }
    }

    float avatarSortY = player.y() + 4.0f;
    int avatarSubLayer = 0;
    if (player.isSitting()) {
        // When facing Up on sofa_back (rot == 0), draw avatar behind backrest so head/shoulders peek cleanly above
        avatarSubLayer = (player.facing() == Facing::Up) ? -1 : 2;
        if (const PlacedItem* sofa = map.findPlacedByUid(player.sittingOnUid())) {
            const auto sdims = rotatedItemDims(sofa->catalogId, sofa->rot);
            avatarSortY = static_cast<float>((sofa->ty + sdims.second) * kTileSize);
        }
    }
    drawList.push_back({avatarSortY, avatarSubLayer, true, nullptr});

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

    const int avScreenX = worldToScreenX(player.x());
    const int avScreenY = worldToScreenY(player.y());
    const int avHeadTopY = avScreenY - static_cast<int>(std::round(74.0f * effZoom));

    // Pre-collect active lights BEFORE drawing furniture so dynamic directional shadows & lighting share exact sources
    std::vector<LightSource> lights;
    std::vector<ShadowLight> shadowLights;
    if (!map.wallet().roomLightOn) {
        lights.reserve(16);
        shadowLights.reserve(16);
        for (const PlacedItem& it : items) {
            if (isWallTvId(it.catalogId)) {
                if (it.usesLeft > 0) {
                    const auto dims = rotatedItemDims(it.catalogId, it.rot);
                    const float wx = (static_cast<float>(it.tx) + dims.first * 0.5f) * kTileSize;
                    const float wy = (static_cast<float>(it.ty) - 0.5f) * kTileSize;
                    const float rad = std::max(static_cast<float>(tilePx) * 2.8f, 145.0f * effZoom * 1.35f);
                    const float lx = static_cast<float>(worldToScreenX(wx));
                    const float ly = static_cast<float>(worldToScreenY(wy));
                    lights.push_back({lx, ly, rad, 56, 189, 248, 175.0f / 255.0f});
                    shadowLights.push_back({lx, ly, rad * 1.15f, 0.72f});
                }
                continue;
            }
            const FurnitureSpec* spec = findFurnitureSpec(it.catalogId);
            if (!spec || !spec->light.enabled) continue;
            const auto dims = rotatedItemDims(it.catalogId, it.rot);
            const float wx = (static_cast<float>(it.tx) + dims.first * 0.5f) * kTileSize;
            const float wy = (static_cast<float>(it.ty) + dims.second * 0.5f) * kTileSize;
            float rad = std::max(static_cast<float>(tilePx) * 2.4f,
                                 static_cast<float>(spec->light.radiusPx) * effZoom * 1.45f);
            const float lx = static_cast<float>(worldToScreenX(wx));
            const float ly = static_cast<float>(worldToScreenY(wy));
            float intens = static_cast<float>(ui::alphaOf(spec->light.tint)) / 255.0f;
            uint8_t lr = rOf(spec->light.tint);
            uint8_t lg = gOf(spec->light.tint);
            uint8_t lb = bOf(spec->light.tint);
            if (it.catalogId == "lamp_neon") {
                const RgbTriplet rgb = neonLampRgbColor(nowSeconds);
                lr = rgb.r;
                lg = rgb.g;
                lb = rgb.b;
                rad = static_cast<float>(spec->light.radiusPx) * effZoom * 1.15f; // Tighter, focused neon pool
                intens = 1.65f; // Much higher vivid intensity right around the RGB column
            }
            lights.push_back({lx, ly, rad, lr, lg, lb, intens});
            shadowLights.push_back({lx, ly, rad * 1.15f, intens});
        }
        if (!hasRightWallWindow) {
            const float lx = static_cast<float>(worldToScreenX(19.9f * kTileSize));
            const float ly = static_cast<float>(worldToScreenY(-1.05f * kTileSize));
            const float rad = std::max(static_cast<float>(tilePx) * 2.2f, 105.0f * effZoom);
            lights.push_back({lx, ly, rad, 56, 189, 248, 130.0f / 255.0f});
            shadowLights.push_back({lx, ly, rad, 0.50f});
        }
    }

    g_shadowDynamicMode = !map.wallet().roomLightOn;
    g_shadowLights = g_shadowDynamicMode ? &shadowLights : nullptr;

    for (const RenderEntry& e : drawList) {
        if (e.isAvatar) {
            const HeldConsumable* held = player.heldConsumable().active() ? &player.heldConsumable() : nullptr;
            drawModularAvatar(canvas, &fonts,
                              avScreenX,
                              avScreenY,
                              effZoom,
                              activeAvatarCfg,
                              player.facing(),
                              player.animPhase(),
                              player.isMoving(),
                              player.isSitting(),
                              held,
                              player.activeEmote());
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
        }
    }
    g_shadowDynamicMode = false;
    g_shadowLights = nullptr;

    // Foreground cutaway front wall cap (ty == height-1, excluding central doorway tx=11..13)
    // Occludes the lower edge of any furniture tucked into the hidden bottom wall row for true 2.5D RPG layering
    if (map.height() > 1 && map.width() >= 15) {
        const int by = roomBotY - tilePx;
        const int doorX = roomX + 11 * tilePx;
        const int doorW = 3 * tilePx;
        const int jambW = std::max(4, tilePx / 5);
        const int leftCapX = frameX;
        const int leftCapW = std::max(0, (doorX - jambW) - leftCapX);
        const int rightCapX = doorX + doorW + jambW;
        const int rightCapW = std::max(0, (frameX + frameW) - rightCapX);

        if (leftCapW > 0) {
            canvas.fillRect({leftCapX, by, leftCapW, tilePx + outerPad}, wallEdge);
            canvas.fillRect({leftCapX, by, leftCapW, rimThick}, wallTrim);
            canvas.fillRect({roomX + tilePx, by, std::max(0, (doorX - jambW) - (roomX + tilePx)), 2}, wallLip);
        }
        if (rightCapW > 0) {
            canvas.fillRect({rightCapX, by, rightCapW, tilePx + outerPad}, wallEdge);
            canvas.fillRect({rightCapX, by, rightCapW, rimThick}, wallTrim);
            canvas.fillRect({rightCapX, by, std::max(0, (roomX + (map.width() - 1) * tilePx) - rightCapX), 2}, wallLip);
        }
        // Redraw doorway side jambs in foreground so tucked plants/furniture never bleed over the doorway edges
        canvas.fillRect({doorX - jambW, by, jambW, tilePx + outerPad}, wallTrim);
        canvas.fillRect({doorX - 1, by, 1, tilePx + outerPad}, wallLip);
        canvas.fillRect({doorX + doorW, by, jambW, tilePx + outerPad}, wallTrim);
        canvas.fillRect({doorX + doorW, by, 1, tilePx + outerPad}, wallLip);
    }

    // Ghost placement preview
    if (ghost.active && !ghost.catalogId.empty()) {
        PlacedItem ghostItem;
        ghostItem.catalogId = ghost.catalogId;
        ghostItem.tx = ghost.tx;
        ghostItem.ty = ghost.ty;
        ghostItem.rot = ghost.rot;
        ghostItem.onSurface = ghost.onSurface;
        const FurnitureSpec* gSpec = findFurnitureSpec(ghost.catalogId);
        if (gSpec && gSpec->consumable.enabled) {
            ghostItem.usesLeft = gSpec->consumable.maxUses;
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

    // Deep Real Dynamic Lighting (near-pitch-black unlit areas + rich radial light pools)
    if (!map.wallet().roomLightOn) {
        applyDynamicLighting(canvas, {0, 0, canvas.width(), canvas.height()}, lights, true);
    }

    // Floating concept-art interaction prompt balloon above nearby interactive furniture / avatar
    if (!player.isSitting() && !showGrid) {
        if (const PlacedItem* near = player.checkInteraction(map, true)) {
            const FurnitureSpec* spec = findFurnitureSpec(near->catalogId);
            if (spec) {
                drawInteractionBalloon(canvas, fonts, avScreenX, avHeadTopY, spec->name);
            }
        }
    }
}

} // namespace xc::loft
