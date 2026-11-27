// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/kart/kart_ui.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "loft/loft_renderer.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"

extern const unsigned char xc_kart_font[];
extern const std::size_t xc_kart_font_size;

namespace xc::loft::kart {
namespace {

constexpr int kIntW = 480;
constexpr int kIntH = 270;
constexpr int kScale = 4; // 480*4 = 1920, 270*4 = 1080 (True 16:9 Full-Screen Mode-7!)
// Elevated ~37-degree SNES Mode-7 camera pulled back to expose ~33u of asphalt BEHIND the kart
// so dropped Bananas (-16u) & tailgating rivals (-18..-32u) are clearly visible in the viewport!
constexpr int kHorizonY = 60;       // Top 22% sky + mountains; bottom 78% tilted Mode-7 track
constexpr float kCamBackDist = 86.0f;
constexpr float kCamHeight = 64.0f; // atan2(64, 86) ~= 36.7 deg elevation (grounded PixelLab angle)
constexpr float kFocalLen = 175.0f;
constexpr int kCompW = 80;
constexpr int kCompH = 80;
constexpr int kKartPasteX = 8;
constexpr int kKartPasteY = 14;
constexpr float kPodiumTransitionDur = 0.75f;

constexpr ui::Color kTextPrimary = ui::rgba(248, 250, 252);
constexpr ui::Color kTextSecondary = ui::rgba(203, 213, 225);
constexpr ui::Color kTextDim = ui::rgba(148, 163, 184);
constexpr ui::Color kGold = ui::rgba(250, 204, 21);
constexpr ui::Color kGoldBg = ui::rgba(250, 204, 21, 36);
constexpr ui::Color kGoldBorder = ui::rgba(250, 204, 21, 185);
constexpr ui::Color kSilver = ui::rgba(203, 213, 225);
constexpr ui::Color kBronze = ui::rgba(217, 119, 6);
constexpr ui::Color kEmerald = ui::rgba(16, 185, 129);
constexpr ui::Color kEmeraldBorder = ui::rgba(16, 185, 129, 185);
constexpr ui::Color kCyanNeon = ui::rgba(56, 189, 248);
constexpr ui::Color kPurpleNeon = ui::rgba(192, 132, 252);
constexpr ui::Color kDanger = ui::rgba(239, 68, 68);
constexpr ui::Color kPinkNeon = ui::rgba(236, 72, 153);
constexpr ui::Color kBorderMuted = ui::rgba(71, 85, 105, 195);
constexpr ui::Color kScrim = ui::rgba(6, 10, 18, 178);

// Monochrome pixel art stays legible both on the focus stripe and on dark ink.
struct KartMenuMode {
    const char* title;
    const char* icon[12];
    bool upcoming = false;
};

constexpr KartMenuMode kMenuModes[] = {
    {"Campeonato", {
        "..########..",
        "############",
        "#.########.#",
        "#.########.#",
        ".##.####.##.",
        "....####....",
        ".....##.....",
        ".....##.....",
        "....####....",
        "...######...",
        "..########..",
        "............"}},
    {"Co-op", {
        "............",
        "..###...###.",
        ".#####.#####",
        ".#####.#####",
        "..###...###.",
        "............",
        "..###...###.",
        ".#####.#####",
        "######.#####",
        "######.#####",
        "............",
        "............"}, true},
    {"Online", {
        "....####....",
        "..##.##.##..",
        ".##.#..#.##.",
        ".#..#..#..#.",
        "#...#..#...#",
        "############",
        "#...#..#...#",
        "#...#..#...#",
        ".#..#..#..#.",
        ".##.#..#.##.",
        "..##.##.##..",
        "....####...."}, true},
    {"Garagem", {
        ".......###..",
        "......###...",
        "......##...#",
        "......###.##",
        "......######",
        ".....#####..",
        "....###.....",
        "...###......",
        "..###.......",
        ".###........",
        "###.........",
        ".#.........."}},
    {"Voltar ao Loft", {
        ".######.....",
        ".##...#.....",
        ".##.........",
        ".##.....#...",
        ".##.....##..",
        ".##.#######.",
        ".##.########",
        ".##.....###.",
        ".##.....##..",
        ".##.....#...",
        ".##...#.....",
        ".######....."}},
};

void drawKartMenuIcon(ui::Canvas& canvas, const KartMenuMode& mode, int x, int y, ui::Color color) {
    constexpr int pixel = 3;
    for (int row = 0; row < 12; ++row) {
        const char* line = mode.icon[row];
        for (int col = 0; col < 12; ++col) {
            if (line[col] == '#')
                canvas.fillRect({x + col * pixel, y + row * pixel, pixel, pixel}, color);
        }
    }
}

struct KartSwatch {
    const char* name;
    ui::Color color;
};

constexpr std::array<KartSwatch, 12> kKartPaletteSwatches = {{
    {"Vermelho", ui::rgba(230, 32, 32)},
    {"Ciano",    ui::rgba(28, 168, 255)},
    {"Azul",     ui::rgba(37, 99, 235)},
    {"Verde",    ui::rgba(22, 163, 74)},
    {"Ouro",     ui::rgba(250, 204, 21)},
    {"Laranja",  ui::rgba(249, 115, 22)},
    {"Rosa",     ui::rgba(244, 63, 154)},
    {"Roxo",     ui::rgba(147, 51, 234)},
    {"Branco",   ui::rgba(240, 244, 252)},
    {"Carbono",  ui::rgba(40, 46, 62)},
    {"Prata",    ui::rgba(164, 176, 194)},
    {"Lima",     ui::rgba(132, 204, 22)}
}};

struct KartDirLayout {
    const char* spriteKey;
    Facing driverFacing;
    bool holdWheel;
    int driverDx;
    int driverDy;
    int driverClipBottomY;
    int kartFgCutY;
};

constexpr std::array<KartDirLayout, 8> kDirLayouts = {{
    {"kart_n",  Facing::Up,    false,  0, -10, 42, 35}, // 0: N
    {"kart_ne", Facing::Right, true,  -1, -10, 42, 34}, // 1: NE (Drift right)
    {"kart_e",  Facing::Right, true,  -3, -10, 42, 36}, // 2: E
    {"kart_se", Facing::Right, true,  -3, -10, 42, 34}, // 3: SE
    {"kart_s",  Facing::Down,  false,  0, -11, 42, 31}, // 4: S
    {"kart_sw", Facing::Left,  true,   3, -10, 42, 34}, // 5: SW
    {"kart_w",  Facing::Left,  true,   3, -10, 42, 36}, // 6: W
    {"kart_nw", Facing::Left,  true,   1, -10, 42, 34}  // 7: NW (Drift left)
}};

struct KartClipGuard {
    ui::Canvas& canvas;
    ui::Rect prev;
    explicit KartClipGuard(ui::Canvas& c, ui::Rect r) : canvas(c), prev(c.clip()) {
        int x0 = std::max(prev.x, r.x);
        int y0 = std::max(prev.y, r.y);
        int x1 = std::min(prev.x + prev.w, r.x + r.w);
        int y1 = std::min(prev.y + prev.h, r.y + r.h);
        canvas.setClip({x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)});
    }
    ~KartClipGuard() { canvas.setClip(prev); }
};

bool pointInRect(int x, int y, ui::Rect r) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

ui::Rect kartViewportRect(int cw, int ch) {
    return {0, 0, cw, ch};
}

// The menu is drawn and hit-tested in the Loft's 1920 x 1080 logical space.
struct KartMenuLayout {
    ui::Rect box;

    ui::Rect mode(int index) const {
        return {box.x + 104, box.y + 306 + index * 89, 540, 78};
    }
    ui::Rect difficulty(int index) const {
        return {box.x + 104 + index * 126, box.y + 834, 116, 48};
    }
    ui::Rect crt() const {
        return {box.x + box.w - 364, box.y + box.h - 83, 260, 48};
    }
};

ui::Rect pauseModalRect(ui::Rect box) {
    const int mw = std::min(510, box.w - 40);
    const int mh = std::min(574, box.h - 40);
    return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2, mw, mh};
}

ui::Rect garageModalRect(ui::Rect box) {
    const int mw = std::min(960, box.w - 40);
    const int mh = std::min(560, box.h - 40);
    return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2, mw, mh};
}

inline uint32_t lerpColor(uint32_t a, uint32_t b, int t256) {
    const int inv = 256 - t256;
    const uint32_t r = (((a & 0xFFu) * inv) + ((b & 0xFFu) * t256)) >> 8;
    const uint32_t g = ((((a >> 8) & 0xFFu) * inv) + (((b >> 8) & 0xFFu) * t256)) >> 8;
    const uint32_t bl = ((((a >> 16) & 0xFFu) * inv) + (((b >> 16) & 0xFFu) * t256)) >> 8;
    return 0xFF000000u | (bl << 16) | (g << 8) | r;
}

struct HsvColor {
    float h = 0.0f;
    float s = 0.0f;
    float v = 0.0f;
};

HsvColor rgbToHsv(uint8_t r8, uint8_t g8, uint8_t b8) {
    const float r = static_cast<float>(r8) / 255.0f;
    const float g = static_cast<float>(g8) / 255.0f;
    const float b = static_cast<float>(b8) / 255.0f;
    const float cMax = std::max({r, g, b});
    const float cMin = std::min({r, g, b});
    const float delta = cMax - cMin;

    HsvColor out{};
    out.v = cMax;
    out.s = (cMax > 1e-5f) ? (delta / cMax) : 0.0f;
    if (delta > 1e-5f) {
        if (cMax == r) out.h = 60.0f * std::fmod(((g - b) / delta), 6.0f);
        else if (cMax == g) out.h = 60.0f * (((b - r) / delta) + 2.0f);
        else out.h = 60.0f * (((r - g) / delta) + 4.0f);
        if (out.h < 0.0f) out.h += 360.0f;
    }
    return out;
}

ui::Color hsvToRgba(float hDeg, float s, float v, uint8_t a) {
    hDeg = std::fmod(hDeg, 360.0f);
    if (hDeg < 0.0f) hDeg += 360.0f;
    s = std::clamp(s, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);
    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(hDeg / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;
    float rf = 0.0f, gf = 0.0f, bf = 0.0f;
    if (hDeg < 60.0f) { rf = c; gf = x; bf = 0.0f; }
    else if (hDeg < 120.0f) { rf = x; gf = c; bf = 0.0f; }
    else if (hDeg < 180.0f) { rf = 0.0f; gf = c; bf = x; }
    else if (hDeg < 240.0f) { rf = 0.0f; gf = x; bf = c; }
    else if (hDeg < 300.0f) { rf = x; gf = 0.0f; bf = c; }
    else { rf = c; gf = 0.0f; bf = x; }
    return ui::rgba(
        static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround((rf + m) * 255.0f)), 0, 255)),
        static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround((gf + m) * 255.0f)), 0, 255)),
        static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround((bf + m) * 255.0f)), 0, 255)),
        a);
}

ui::Color recolorKartPixel(ui::Color px, const HsvColor& primHsv, const HsvColor& secHsv) {
    const uint8_t a = ui::alphaOf(px);
    if (a < 128) return px;
    const uint8_t r = static_cast<uint8_t>(px & 0xFFu);
    const uint8_t g = static_cast<uint8_t>((px >> 8) & 0xFFu);
    const uint8_t b = static_cast<uint8_t>((px >> 16) & 0xFFu);
    const HsvColor hsv = rgbToHsv(r, g, b);

    auto remapChannel = [&](const HsvColor& dst) -> ui::Color {
        const float ns = hsv.s * dst.s;
        float nv = std::clamp(hsv.v * (0.28f + 0.72f * dst.v), 0.08f, 1.0f);
        if (dst.s < 0.16f) {
            nv = std::clamp(hsv.v * (0.18f + 0.85f * dst.v), 0.07f, 1.0f);
        }
        return hsvToRgba(dst.h, ns, nv, a);
    };

    if (hsv.s >= 0.40f && hsv.v >= 0.16f && (hsv.h >= 325.0f || hsv.h <= 38.0f)) {
        return remapChannel(primHsv);
    }
    if (hsv.h >= 165.0f && hsv.h <= 235.0f && (hsv.s >= 0.45f || (hsv.s >= 0.22f && hsv.v >= 0.72f))) {
        return remapChannel(secHsv);
    }
    return px;
}

// Pixel-clean progressive shear for Stage-1 mild turn-in (+-9 deg)
ui::Image shearSteerKart(const ui::Image& src, float topShiftPx) {
    ui::Image out;
    out.w = src.w;
    out.h = src.h;
    out.px.assign(static_cast<size_t>(src.w * src.h), 0u);
    const float rearY = 46.0f;
    const float topY = 14.0f;
    for (int y = 0; y < src.h; ++y) {
        const float t = std::clamp((rearY - static_cast<float>(y)) / (rearY - topY), 0.0f, 1.0f);
        const int dx = static_cast<int>(std::lround(topShiftPx * std::pow(t, 1.15f)));
        for (int x = 0; x < src.w; ++x) {
            const int sx = x - dx;
            if (sx >= 0 && sx < src.w) {
                out.px[static_cast<size_t>(y) * static_cast<size_t>(src.w) + static_cast<size_t>(x)] =
                    src.px[static_cast<size_t>(y) * static_cast<size_t>(src.w) + static_cast<size_t>(sx)];
            }
        }
    }
    return out;
}

// Clean nearest-neighbor pixel-art rotation for Stage-2 medium turn (+-18 deg NNW/NNE)
ui::Image rotatePixelKart(const ui::Image& src, float degClockwise) {
    ui::Image out;
    out.w = src.w;
    out.h = src.h;
    out.px.assign(static_cast<size_t>(src.w * src.h), 0u);
    const float rad = degClockwise * (kPi / 180.0f);
    const float cs = std::cos(-rad);
    const float sn = std::sin(-rad);
    const float cx = static_cast<float>(src.w) * 0.5f;
    const float cy = static_cast<float>(src.h) * 0.52f;
    for (int y = 0; y < src.h; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f) - cy;
        for (int x = 0; x < src.w; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - cx;
            const int sx = static_cast<int>(std::floor(dx * cs - dy * sn + cx));
            const int sy = static_cast<int>(std::floor(dx * sn + dy * cs + cy));
            if (sx >= 0 && sx < src.w && sy >= 0 && sy < src.h) {
                out.px[static_cast<size_t>(y) * static_cast<size_t>(src.w) + static_cast<size_t>(x)] =
                    src.px[static_cast<size_t>(sy) * static_cast<size_t>(src.w) + static_cast<size_t>(sx)];
            }
        }
    }
    return out;
}

// Bake pixel-accurate ground shadow from any 64x64 kart footprint sprite
ui::Image bakeKartGroundShadow(const ui::Image& kartSpr) {
    ui::Image shad;
    shad.w = kCompW;
    shad.h = kCompH;
    shad.px.assign(static_cast<size_t>(kCompW * kCompH), 0u);
    if (kartSpr.w <= 0 || kartSpr.h <= 0) return shad;

    auto maxAlphaAt = [&](int x, int y, uint8_t a) {
        if (x < 0 || y < 0 || x >= kCompW || y >= kCompH) return;
        ui::Color& dst = shad.px[static_cast<size_t>(y) * static_cast<size_t>(kCompW) + static_cast<size_t>(x)];
        if (a > ui::alphaOf(dst)) dst = ui::rgba(8, 10, 16, a);
    };

    for (int sy = 0; sy < kartSpr.h; ++sy) {
        int minX = kartSpr.w, maxX = -1;
        for (int sx = 0; sx < kartSpr.w; ++sx) {
            if (ui::alphaOf(kartSpr.px[static_cast<size_t>(sy) * static_cast<size_t>(kartSpr.w) + static_cast<size_t>(sx)]) >= 128) {
                minX = std::min(minX, sx);
                maxX = std::max(maxX, sx);
            }
        }
        if (maxX >= minX) {
            const float yFrac = static_cast<float>(sy) / static_cast<float>(kartSpr.h);
            if (yFrac < 0.24f) continue;
            const uint8_t bodyA = (yFrac > 0.55f) ? 132 : 84;
            for (int x = minX; x <= maxX; ++x) {
                const int dx = kKartPasteX + x;
                const int dy = kKartPasteY + sy + 2;
                maxAlphaAt(dx, dy, bodyA);
                maxAlphaAt(dx - 1, dy, static_cast<uint8_t>(bodyA * 2 / 3));
                maxAlphaAt(dx + 1, dy, static_cast<uint8_t>(bodyA * 2 / 3));
                maxAlphaAt(dx, dy + 1, static_cast<uint8_t>(bodyA * 4 / 5));
            }
        }
    }

    for (int sx = 0; sx < kartSpr.w; ++sx) {
        for (int sy = kartSpr.h - 1; sy >= 0; --sy) {
            if (ui::alphaOf(kartSpr.px[static_cast<size_t>(sy) * static_cast<size_t>(kartSpr.w) + static_cast<size_t>(sx)]) < 128) continue;
            const bool belowEmpty = (sy + 1 >= kartSpr.h) ||
                                    (ui::alphaOf(kartSpr.px[static_cast<size_t>(sy + 1) * static_cast<size_t>(kartSpr.w) +
                                                            static_cast<size_t>(sx)]) < 128);
            if (belowEmpty && sy >= kartSpr.h / 3) {
                const int dx = kKartPasteX + sx;
                const int dy = kKartPasteY + sy;
                maxAlphaAt(dx, dy + 1, 205);
                maxAlphaAt(dx, dy + 2, 168);
                maxAlphaAt(dx - 1, dy + 1, 130);
                maxAlphaAt(dx + 1, dy + 1, 130);
                maxAlphaAt(dx, dy + 3, 92);
            }
        }
    }
    return shad;
}

void compositeOver(ui::Image& dst, const ui::Image& src, int dstX, int dstY, int srcMinY = 0, int srcMaxY = -1) {
    if (src.w <= 0 || src.h <= 0 || dst.w <= 0 || dst.h <= 0) return;
    const int y0 = std::max(0, srcMinY);
    const int y1 = (srcMaxY < 0) ? src.h : std::min(src.h, srcMaxY);
    for (int sy = y0; sy < y1; ++sy) {
        const int dy = dstY + sy;
        if (dy < 0 || dy >= dst.h) continue;
        for (int sx = 0; sx < src.w; ++sx) {
            const int dx = dstX + sx;
            if (dx < 0 || dx >= dst.w) continue;
            const ui::Color sp = src.px[static_cast<size_t>(sy) * static_cast<size_t>(src.w) + static_cast<size_t>(sx)];
            const uint8_t sa = ui::alphaOf(sp);
            if (sa == 0) continue;
            ui::Color& dp = dst.px[static_cast<size_t>(dy) * static_cast<size_t>(dst.w) + static_cast<size_t>(dx)];
            if (sa == 255 || ui::alphaOf(dp) == 0) {
                dp = sp;
            } else {
                const uint32_t inv = 255u - sa;
                const uint32_t r = ((sp & 0xFFu) * sa + (dp & 0xFFu) * inv + 127u) / 255u;
                const uint32_t g = (((sp >> 8) & 0xFFu) * sa + ((dp >> 8) & 0xFFu) * inv + 127u) / 255u;
                const uint32_t bl = (((sp >> 16) & 0xFFu) * sa + ((dp >> 16) & 0xFFu) * inv + 127u) / 255u;
                const uint32_t oa = std::min(255u, static_cast<uint32_t>(sa) + (static_cast<uint32_t>(ui::alphaOf(dp)) * inv) / 255u);
                dp = (oa << 24) | (bl << 16) | (g << 8) | r;
            }
        }
    }
}

int findNearestSwatchIndex(ui::Color c) {
    const int r0 = static_cast<int>(c & 0xFFu);
    const int g0 = static_cast<int>((c >> 8) & 0xFFu);
    const int b0 = static_cast<int>((c >> 16) & 0xFFu);
    int bestIdx = 0;
    int bestDist = 1000000000;
    for (int i = 0; i < static_cast<int>(kKartPaletteSwatches.size()); ++i) {
        const ui::Color sc = kKartPaletteSwatches[static_cast<size_t>(i)].color;
        const int dr = r0 - static_cast<int>(sc & 0xFFu);
        const int dg = g0 - static_cast<int>((sc >> 8) & 0xFFu);
        const int db = b0 - static_cast<int>((sc >> 16) & 0xFFu);
        const int d = dr * dr + dg * dg + db * db;
        if (d < bestDist) {
            bestDist = d;
            bestIdx = i;
        }
    }
    return bestIdx;
}

std::string formatClock(float sec) {
    const int tenths = std::max(0, static_cast<int>(std::floor(sec * 10.0f)));
    const int mins = tenths / 600;
    const int secs = (tenths / 10) % 60;
    const int d = tenths % 10;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d.%d", mins, secs, d);
    return std::string(buf);
}

void drawItemSpriteCentered(ui::Canvas& canvas, const char* key, int cx, int cy, int size, ui::Color fallbackCol) {
    const ui::Rect dst{cx - size / 2, cy - size / 2, size, size};
    if (const ui::Image* spr = LoftRenderer::embeddedSprite(key)) {
        LoftRenderer::drawScaledSubImage(canvas, *spr, {0, 0, spr->w, spr->h}, dst, 255);
        return;
    }
    canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(size) * 0.42f, fallbackCol);
}

void drawTrophyCup(ui::Canvas& canvas, int cx, int botY, int scale) {
    const int s = std::max(1, scale);
    // Base pedestal
    canvas.fillRect({cx - 12 * s, botY - 5 * s, 24 * s, 5 * s}, ui::rgba(120, 53, 15), s);
    canvas.fillRect({cx - 9 * s, botY - 8 * s, 18 * s, 4 * s}, ui::rgba(217, 159, 6), s);
    // Stem
    canvas.fillRect({cx - 3 * s, botY - 15 * s, 6 * s, 8 * s}, kGold, s);
    // Cup handles
    canvas.strokeCircle(static_cast<float>(cx - 10 * s), static_cast<float>(botY - 22 * s), 4.5f * s, 2.0f * s, kGold);
    canvas.strokeCircle(static_cast<float>(cx + 10 * s), static_cast<float>(botY - 22 * s), 4.5f * s, 2.0f * s, kGold);
    // Cup chalice
    canvas.fillRect({cx - 10 * s, botY - 30 * s, 20 * s, 16 * s}, kGold, 4 * s);
    canvas.fillRect({cx - 7 * s, botY - 28 * s, 4 * s, 11 * s}, ui::rgba(254, 249, 195), 2 * s);
    canvas.strokeRect({cx - 10 * s, botY - 30 * s, 20 * s, 16 * s}, ui::rgba(180, 120, 12), std::max(1, s / 2), 4 * s);
}

void drawNitroIcon(ui::Canvas& canvas, int cx, int cy, int size) {
    const int r = std::max(12, size / 2);
    // Outer turbo glow
    canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(r) * 0.96f,
                      ui::rgba(56, 189, 248, 38));
    // Flame jet underneath canister
    canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy + r * 5 / 9), static_cast<float>(r) * 0.42f,
                      ui::rgba(249, 115, 22, 235));
    canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy + r * 4 / 9), static_cast<float>(r) * 0.24f, kGold);
    // Metallic cyan/blue N2O tank body
    const int bw = std::max(12, size * 5 / 11);
    const int bh = std::max(14, size * 6 / 10);
    ui::Rect tank{cx - bw / 2, cy - bh / 2 - 2, bw, bh};
    canvas.fillRect(tank, ui::rgba(14, 165, 233), 6);
    canvas.fillRect({tank.x + 3, tank.y + 4, std::max(3, bw / 4), bh - 8}, ui::rgba(186, 230, 253), 2);
    // Gold turbo collar & valve nozzle
    canvas.fillRect({cx - bw / 3, tank.y - 5, (bw * 2) / 3, 6}, kGold, 2);
    canvas.fillRect({cx - bw / 2 - 2, cy - 3, bw + 4, 6}, ui::rgba(250, 204, 21), 2);
    canvas.strokeRect(tank, ui::rgba(15, 23, 42), 2, 6);
}

void drawShieldIcon(ui::Canvas& canvas, int cx, int cy, int size) {
    const float r = std::max(12.0f, static_cast<float>(size) * 0.46f);
    // Translucent protective energy dome
    canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), r, ui::rgba(16, 185, 129, 76));
    canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(cy), r, 3.0f, kCyanNeon);
    canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(cy), r * 0.72f, 2.0f, kEmerald);
    // Inner shield crest + specular glint
    const int w = std::max(10, size * 4 / 9);
    const int h = std::max(12, size * 5 / 9);
    ui::Rect crest{cx - w / 2, cy - h / 2, w, h};
    canvas.fillRect(crest, ui::rgba(56, 189, 248, 175), w / 3);
    canvas.strokeRect(crest, ui::rgba(240, 253, 250), 2, w / 3);
    canvas.fillCircle(static_cast<float>(cx) - r * 0.34f, static_cast<float>(cy) - r * 0.34f, 3.5f,
                      ui::rgba(255, 255, 255, 235));
}

// Optional Retro SNES CRT Shader: subtle 270p scanlines + faint RGB phosphor warmth + soft TV corner vignette!
void applyRetroCrtShader(ui::Canvas& canvas, ui::Rect box) {
    uint32_t* px = canvas.data();
    const int cw = canvas.width();
    const int ch = canvas.height();
    const int x0 = std::max(0, box.x);
    const int y0 = std::max(0, box.y);
    const int x1 = std::min(cw, box.x + box.w);
    const int y1 = std::min(ch, box.y + box.h);
    if (x1 <= x0 || y1 <= y0) return;

    const float invHalfW = 2.0f / static_cast<float>(std::max(1, x1 - x0));
    const float invHalfH = 2.0f / static_cast<float>(std::max(1, y1 - y0));
    const float cx = static_cast<float>(x0 + x1) * 0.5f;
    const float cy = static_cast<float>(y0 + y1) * 0.5f;

    // Precompute per-X vignette & gentle aperture grille triad multipliers (fast O(W) setup!)
    const int rw = x1 - x0;
    std::vector<uint8_t> vigX(static_cast<size_t>(rw));
    for (int i = 0; i < rw; ++i) {
        const float nx = (static_cast<float>(x0 + i) - cx) * invHalfW; // [-1..1]
        const float d2 = nx * nx;
        const float edge = std::max(0.0f, d2 - 0.62f) / 0.38f;
        vigX[static_cast<size_t>(i)] = static_cast<uint8_t>(std::lround(edge * edge * 48.0f));
    }

    for (int y = y0; y < y1; ++y) {
        uint32_t* row = px + static_cast<size_t>(y) * static_cast<size_t>(cw) + x0;
        const int scanPhase = y & 3;
        // Every 4th pixel row = crisp 270p CRT scanline groove (~18% dim); peak rows slightly warm
        const int baseScale = (scanPhase == 3) ? 210 : ((scanPhase == 0) ? 260 : 252);
        const float ny = (static_cast<float>(y) - cy) * invHalfH;
        const float edgeY = std::max(0.0f, ny * ny - 0.62f) / 0.38f;
        const int vigY = static_cast<int>(std::lround(edgeY * edgeY * 54.0f));

        for (int i = 0; i < rw; ++i) {
            const uint32_t c = row[i];
            const int vig = vigY + vigX[static_cast<size_t>(i)];
            const int s = std::max(145, baseScale - vig);
            // Gentle CRT RGB aperture-grille micro-contrast (only +/- 2.5% so text stays razor sharp!)
            const int triad = i % 3;
            const int sr = s + ((triad == 0) ? 6 : -2);
            const int sg = s + ((triad == 1) ? 6 : -2);
            const int sb = s + ((triad == 2) ? 6 : -2);
            const uint32_t r = std::min<uint32_t>(255u, ((c & 0xFFu) * static_cast<uint32_t>(sr)) >> 8);
            const uint32_t g = std::min<uint32_t>(255u, (((c >> 8) & 0xFFu) * static_cast<uint32_t>(sg)) >> 8);
            const uint32_t b = std::min<uint32_t>(255u, (((c >> 16) & 0xFFu) * static_cast<uint32_t>(sb)) >> 8);
            row[i] = (c & 0xFF000000u) | r | (g << 8) | (b << 16);
        }
    }
}

} // namespace

void KartUi::openMainMenu(const AvatarConfig& playerAvatar,
                          const std::string& playerName,
                          uint32_t seed,
                          const KartStyle& playerKartStyle) {
    playerAvatar_ = playerAvatar;
    playerName_ = playerName.empty() ? "Player" : playerName;
    baseSeed_ = (seed != 0u) ? seed : 0x4B415254u;
    playerKartStyle_ = playerKartStyle;

    started_ = true;
    startMenuRace();
    paused_ = false;
    garageOpen_ = false;
    exitRequested_ = false;
    menuFocusIdx_ = 0;
    menuNotice_.clear();
    menuNoticeTimer_ = 0.0f;
    podiumTransSec_ = 0.0f;
    podiumAnimSec_ = 0.0f;
    physicsAccumSec_ = 0.0f;
    recordingCup_ = false;
    replayOverflow_ = false;
    camHeadingInit_ = false;
    pendingInput_ = KartInput{};
    skidMarks_.clear();
    prevSkidValid_.fill(false);

    mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
}

// Start in mid-race. Advance the same simulation a spectator will keep watching.
void KartUi::startMenuRace() {
    screen_ = KartScreen::MainMenu;
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    KartRaceConfig config;
    config.seed = baseSeed_ ^ static_cast<uint32_t>(ticks) ^ (++menuRaceSerial_ * 0x9e3779b9u);
    config.allCpu = true;
    config.countdownSeconds = 0.0f;
    engine_.startNewRace(config);
    skidMarks_.clear();
    prevSkidValid_.fill(false);
    skidEmitAccum_ = 0.0f;
    const int warmupFrames = 240 + static_cast<int>(config.seed % 360u);
    for (int i = 0; i < warmupFrames; ++i) engine_.step(1.0f / 60.0f, {});
    rebuildAllKartCaches();
}

void KartUi::startNewRace(const AvatarConfig& playerAvatar,
                          const std::string& playerName,
                          uint32_t seed,
                          const KartStyle& playerKartStyle,
                          TrackId trackId,
                          int numRacers,
                          KartDifficulty difficulty,
                          float introSeconds) {
    playerAvatar_ = playerAvatar;
    playerName_ = playerName.empty() ? "Player" : playerName;
    baseSeed_ = (seed != 0u) ? seed : 0x4B415254u;
    playerKartStyle_ = playerKartStyle;
    selectedDifficulty_ = difficulty;

    KartRaceConfig cfg;
    cfg.trackId = trackId;
    cfg.difficulty = selectedDifficulty_;
    cfg.playerAvatar = playerAvatar_;
    cfg.playerName = playerName_;
    cfg.playerKartStyle = playerKartStyle_;
    cfg.seed = baseSeed_;
    cfg.totalLaps = 3;
    cfg.numRacers = numRacers;
    cfg.introSeconds = std::max(0.0f, introSeconds);
    cfg.isCupRace = false;
    engine_.startNewRace(cfg);

    started_ = true;
    screen_ = KartScreen::Racing;
    paused_ = false;
    garageOpen_ = false;
    exitRequested_ = false;
    pauseFocusBtn_ = 0;
    standingsFocusBtn_ = 0;
    standingsAnimSec_ = 0.0f;
    podiumFocusBtn_ = 0;
    garageFocusRow_ = 0;
    garagePreviewDir_ = 3;
    garagePreviewTimer_ = 0.0f;
    garageAutoRotate_ = true;
    camHeading_ = engine_.playerKart().heading;
    camHeadingInit_ = true;
    postFinishLockSec_ = 0.0f;
    podiumTransSec_ = 0.0f;
    podiumAnimSec_ = 0.0f;
    goBannerTimer_ = 0.0f;
    rouletteTimer_ = 0.0f;
    physicsAccumSec_ = 0.0f;
    recordingCup_ = false;
    replayOverflow_ = false;
    pendingInput_ = KartInput{};
    skidMarks_.clear();
    prevSkidValid_.fill(false);
    skidEmitAccum_ = 0.0f;

    mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
    rebuildAllKartCaches();
}

void KartUi::recordReplay(int micros, int steering, unsigned flags) {
    if (!recordingCup_ || replayOverflow_) return;
    if (micros > 0 && !replayRuns_.empty()) {
        auto& previous = replayRuns_.back();
        if (previous.micros == micros && previous.steering == steering &&
            previous.flags == flags && previous.repeats < 65535) {
            ++previous.repeats;
            return;
        }
    }
    if (replayRuns_.size() < 16000) replayRuns_.push_back({micros, steering, flags, 1});
    else replayOverflow_ = true;
}

std::string KartUi::serializedReplay() const {
    if (replayOverflow_ || replayRuns_.size() > 16000) return {};
    std::string output;
    output.reserve(replayRuns_.size() * 12);
    for (const auto& run : replayRuns_) {
        char encoded[13];
        std::snprintf(encoded, sizeof(encoded), "%04x%02x%02x%04x", static_cast<unsigned>(run.micros + 1),
                      static_cast<unsigned>(run.steering & 255), run.flags, run.repeats);
        output += encoded;
    }
    return output;
}

bool KartUi::advanceCupRace() {
    if (!engine_.advanceToNextCupRace()) return false;
    physicsAccumSec_ = 0.0f;
    recordReplay(0);
    return true;
}

void KartUi::startChampionship(float introSeconds) {
    ++rematchCounter_;
    const uint32_t cupSeed = baseSeed_ + rematchCounter_ * 0x9E3779B9u;
    const uint32_t serverSeed = beginVerifiedCup ? beginVerifiedCup(selectedDifficulty_) : 0;
    recordingCup_ = serverSeed != 0;
    replayOverflow_ = false;
    replayRuns_.clear();
    verifiedReward_ = 0;
    engine_.startChampionship(playerAvatar_, playerName_, playerKartStyle_, recordingCup_ ? serverSeed : cupSeed, 3,
                              selectedDifficulty_, recordingCup_ ? 3.6f : std::max(0.0f, introSeconds));
    started_ = true;
    screen_ = KartScreen::Racing;
    paused_ = false;
    garageOpen_ = false;
    exitRequested_ = false;
    pauseFocusBtn_ = 0;
    standingsFocusBtn_ = 0;
    standingsAnimSec_ = 0.0f;
    podiumFocusBtn_ = 0;
    camHeading_ = engine_.playerKart().heading;
    camHeadingInit_ = true;
    postFinishLockSec_ = 0.0f;
    podiumTransSec_ = 0.0f;
    podiumAnimSec_ = 0.0f;
    goBannerTimer_ = 0.0f;
    rouletteTimer_ = 0.0f;
    physicsAccumSec_ = 0.0f;
    pendingInput_ = KartInput{};
    skidMarks_.clear();
    prevSkidValid_.fill(false);
    skidEmitAccum_ = 0.0f;
    mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
    rebuildAllKartCaches();
}

void KartUi::setRetroShaderEnabled(bool on) {
    if (playerKartStyle_.retroShader == on) return;
    playerKartStyle_.retroShader = on;
    applyDraftStyleChange();
}

void KartUi::openChampionshipPodium() {
    screen_ = KartScreen::Podium;
    podiumTransSec_ = 0.0f;
    podiumAnimSec_ = 0.0f;
    postFinishLockSec_ = 0.65f;
    podiumFocusBtn_ = 0;
    pendingInput_ = KartInput{};
}

void KartUi::setPlayerKartStyle(const KartStyle& style) {
    playerKartStyle_ = style;
    if (started_ && screen_ == KartScreen::MainMenu) {
        if (garageOpen_) rebuildMenuGaragePreview();
    } else if (started_) {
        engine_.setPlayerKartStyle(playerKartStyle_);
        rebuildKartCacheForRacer(0);
    }
}

bool KartUi::consumeStyleChanged(KartStyle& outStyle) {
    if (!styleChanged_) return false;
    styleChanged_ = false;
    outStyle = playerKartStyle_;
    return true;
}

void KartUi::openGarage() {
    if (!started_) return;
    garageOpen_ = true;
    if (screen_ == KartScreen::MainMenu) rebuildMenuGaragePreview();
    garageFocusRow_ = 0;
    garagePreviewDir_ = 3;
    garagePreviewTimer_ = 0.0f;
    garageAutoRotate_ = true;
    pendingInput_ = KartInput{};
}

void KartUi::applyDraftStyleChange() {
    styleChanged_ = true;
    setPlayerKartStyle(playerKartStyle_);
}

static void bakeKartDirections(const KartState& k, std::array<ui::Image, 12>& directions,
                               ui::Image* parkedKart) {
    const HsvColor primHsv = rgbToHsv(static_cast<uint8_t>(k.kartColor & 0xFFu),
                                      static_cast<uint8_t>((k.kartColor >> 8) & 0xFFu),
                                      static_cast<uint8_t>((k.kartColor >> 16) & 0xFFu));
    const HsvColor secHsv = rgbToHsv(static_cast<uint8_t>(k.kartSecondaryColor & 0xFFu),
                                     static_cast<uint8_t>((k.kartSecondaryColor >> 8) & 0xFFu),
                                     static_cast<uint8_t>((k.kartSecondaryColor >> 16) & 0xFFu));

    const ui::Image drvUp = LoftRenderer::renderKartDriverSprite(
        k.avatar, Facing::Up, false, k.kartColor, k.kartSecondaryColor, k.matchDriverSuit);
    const ui::Image drvDown = LoftRenderer::renderKartDriverSprite(
        k.avatar, Facing::Down, false, k.kartColor, k.kartSecondaryColor, k.matchDriverSuit);
    const ui::Image drvLeft = LoftRenderer::renderKartDriverSprite(
        k.avatar, Facing::Left, true, k.kartColor, k.kartSecondaryColor, k.matchDriverSuit);
    const ui::Image drvRight = LoftRenderer::renderKartDriverSprite(
        k.avatar, Facing::Right, true, k.kartColor, k.kartSecondaryColor, k.matchDriverSuit);

    ui::Image recoloredN;
    for (int d = 0; d < 8; ++d) {
        const KartDirLayout& lay = kDirLayouts[static_cast<size_t>(d)];
        ui::Image comp;
        comp.w = kCompW;
        comp.h = kCompH;
        comp.px.assign(static_cast<size_t>(kCompW * kCompH), 0u);

        const ui::Image* baseSpr = LoftRenderer::embeddedSprite(lay.spriteKey);
        ui::Image recoloredKart;
        if (baseSpr && baseSpr->w > 0 && baseSpr->h > 0) {
            recoloredKart = *baseSpr;
            for (ui::Color& px : recoloredKart.px) {
                px = recolorKartPixel(px, primHsv, secHsv);
            }
            if (d == 0) recoloredN = recoloredKart;
            if (d == 3 && parkedKart) *parkedKart = recoloredKart;
            compositeOver(comp, recoloredKart, kKartPasteX, kKartPasteY);
        }

        const ui::Image& drv = (lay.driverFacing == Facing::Up) ? drvUp
                             : (lay.driverFacing == Facing::Down) ? drvDown
                             : (lay.driverFacing == Facing::Left) ? drvLeft
                                                                  : drvRight;
        compositeOver(comp, drv, kKartPasteX + lay.driverDx, kKartPasteY + lay.driverDy, 0, lay.driverClipBottomY);

        if (recoloredKart.w > 0 && recoloredKart.h > 0) {
            compositeOver(comp, recoloredKart, kKartPasteX, kKartPasteY, lay.kartFgCutY, recoloredKart.h);
        }
        directions[static_cast<size_t>(d)] = std::move(comp);
    }

    // Bake 4 smooth progressive steering frames (8=N_L1 -9 deg, 9=N_R1 +9 deg, 10=NNW -18 deg, 11=NNE +18 deg)
    if (recoloredN.w > 0 && recoloredN.h > 0) {
        auto makeTurnFrame = [&](const ui::Image& turnedKart, int drvDx, int fgCut) {
            ui::Image comp;
            comp.w = kCompW;
            comp.h = kCompH;
            comp.px.assign(static_cast<size_t>(kCompW * kCompH), 0u);
            compositeOver(comp, turnedKart, kKartPasteX, kKartPasteY);
            compositeOver(comp, drvUp, kKartPasteX + drvDx, kKartPasteY - 10, 0, 42);
            compositeOver(comp, turnedKart, kKartPasteX, kKartPasteY, fgCut, turnedKart.h);
            return comp;
        };
        directions[8]  = makeTurnFrame(shearSteerKart(recoloredN, -2.6f), -1, 35);
        directions[9]  = makeTurnFrame(shearSteerKart(recoloredN, +2.6f), +1, 35);
        directions[10] = makeTurnFrame(rotatePixelKart(recoloredN, -18.0f), -2, 36);
        directions[11] = makeTurnFrame(rotatePixelKart(recoloredN, +18.0f), +2, 36);
    }
}

void KartUi::rebuildKartCacheForRacer(int racerIndex) {
    if (racerIndex < 0 || racerIndex >= engine_.numRacers() || racerIndex >= kMaxRacers) return;
    const KartState& k = engine_.kart(racerIndex);

    // Full standing racing-matched avatar for the Visual Podium Ceremony!
    AvatarConfig standCfg = k.avatar;
    if (k.matchDriverSuit) {
        standCfg.outfitStyle = "jacket";
        standCfg.outfitColor = k.kartColor;
        standCfg.pantsStyle = "jeans";
        standCfg.pantsColor = ui::rgba(32, 38, 52);
    }
    cachedStandingAvatars_[static_cast<size_t>(racerIndex)] = LoftRenderer::renderAvatarSprite(standCfg, Facing::Down, 64);

    bakeKartDirections(k, cachedKartDirs_[racerIndex], &cachedKartEmptySE_[racerIndex]);
}

void KartUi::rebuildMenuGaragePreview() {
    KartState driver;
    driver.avatar = playerAvatar_;
    driver.kartColor = playerKartStyle_.primaryColor;
    driver.kartSecondaryColor = playerKartStyle_.effectiveSecondary();
    driver.matchDriverSuit = playerKartStyle_.matchDriverSuit;
    bakeKartDirections(driver, menuGarageDirs_, nullptr);
}

void KartUi::rebuildAllKartCaches() {
    // Bake pixel-accurate ground shadows for all 8 PixelLab angles + 4 progressive turn angles!
    for (int d = 0; d < 8; ++d) {
        const ui::Image* baseSpr = LoftRenderer::embeddedSprite(kDirLayouts[static_cast<size_t>(d)].spriteKey);
        if (baseSpr && baseSpr->w > 0 && baseSpr->h > 0) {
            cachedKartShadows_[static_cast<size_t>(d)] = bakeKartGroundShadow(*baseSpr);
        }
    }
    if (const ui::Image* baseN = LoftRenderer::embeddedSprite("kart_n"); baseN && baseN->w > 0 && baseN->h > 0) {
        cachedKartShadows_[8]  = bakeKartGroundShadow(shearSteerKart(*baseN, -2.6f));
        cachedKartShadows_[9]  = bakeKartGroundShadow(shearSteerKart(*baseN, +2.6f));
        cachedKartShadows_[10] = bakeKartGroundShadow(rotatePixelKart(*baseN, -18.0f));
        cachedKartShadows_[11] = bakeKartGroundShadow(rotatePixelKart(*baseN, +18.0f));
    }

    const int n = std::min(engine_.numRacers(), kMaxRacers);
    for (int i = 0; i < n; ++i) {
        rebuildKartCacheForRacer(i);
    }
}

void KartUi::triggerRematch() {
    if (engine_.isCupMode()) {
        startChampionship();
    } else {
        ++rematchCounter_;
        const uint32_t nextSeed = baseSeed_ + rematchCounter_ * 0x9E3779B9u;
        startNewRace(playerAvatar_, playerName_, nextSeed, playerKartStyle_, engine_.trackId(), engine_.numRacers());
    }
}

void KartUi::update(float dtSeconds) {
    if (!started_) return;
    const float dt = std::clamp(dtSeconds, 0.0f, 0.1f);
    if (dt <= 0.0f) return;

    if (screen_ == KartScreen::MainMenu) {
        const float menuDt = std::min(dt, 0.05f);
        engine_.step(menuDt, {});
        if (engine_.isFinished()) startMenuRace();
        updateSkidMarks(menuDt);
    }

    if (garageOpen_) {
        if (garageAutoRotate_) {
            garagePreviewTimer_ += dt;
            if (garagePreviewTimer_ >= 0.55f) {
                garagePreviewTimer_ -= 0.55f;
                garagePreviewDir_ = (garagePreviewDir_ + 1) & 7;
            }
        }
        return;
    }

    if (screen_ == KartScreen::MainMenu) {
        if (menuNoticeTimer_ > 0.0f) {
            menuNoticeTimer_ = std::max(0.0f, menuNoticeTimer_ - dt);
        }
        return;
    }

    if (screen_ == KartScreen::RaceStandings) {
        standingsAnimSec_ += dt;
        if (postFinishLockSec_ > 0.0f) {
            postFinishLockSec_ = std::max(0.0f, postFinishLockSec_ - dt);
        }
        return;
    }

    if (screen_ == KartScreen::Podium) {
        podiumTransSec_ = std::min(kPodiumTransitionDur, podiumTransSec_ + dt);
        podiumAnimSec_ += dt;
        if (postFinishLockSec_ > 0.0f) {
            postFinishLockSec_ = std::max(0.0f, postFinishLockSec_ - dt);
        }
        return;
    }

    if (paused_) return;

    const RacePhase prevPhase = engine_.phase();
    const KartItem prevHeld = engine_.playerKart().heldItem;

    constexpr int kFixedStepMicros = 16667;
    constexpr float kFixedStepSec = 0.016667f;
    physicsAccumSec_ = std::min(physicsAccumSec_ + dt, kFixedStepSec * 6.0f);
    int steps = 0;
    while (physicsAccumSec_ >= kFixedStepSec && steps < 6 && !engine_.isFinished()) {
        physicsAccumSec_ -= kFixedStepSec;
        ++steps;
        KartInput stepInput = pendingInput_;
        if (recordingCup_) {
            const int steering = std::clamp(static_cast<int>(std::lround(stepInput.steer * 127.0f)), -127, 127);
            stepInput.steer = steering / 127.0f;
            const unsigned flags = (stepInput.accelerate ? 1u : 0u) |
                                   (stepInput.brakeOrReverse ? 2u : 0u) |
                                   (stepInput.useItem ? 4u : 0u) |
                                   (stepInput.drift ? 8u : 0u);
            recordReplay(kFixedStepMicros, steering, flags);
        }
        engine_.step(kFixedStepSec, stepInput);
        pendingInput_.useItem = false;
    }
    if (engine_.isFinished()) {
        physicsAccumSec_ = 0.0f;
    }

    // Smooth spring-arm camera heading follow (creates authentic Mario Kart turn-in feel!)
    const KartState& pl = engine_.playerKart();
    if (!camHeadingInit_) {
        camHeading_ = pl.heading;
        camHeadingInit_ = true;
    } else {
        const float targetCam = KartEngine::wrapAnglePi(pl.heading - pl.driftYawVisual * 0.12f);
        const float followRate = pl.drifting ? 5.6f : 7.8f;
        const float diff = KartEngine::wrapAnglePi(targetCam - camHeading_);
        camHeading_ = KartEngine::wrapAnglePi(camHeading_ + diff * std::min(1.0f, dt * followRate));
    }

    if (prevPhase == RacePhase::Countdown && engine_.phase() == RacePhase::Racing) {
        goBannerTimer_ = 1.15f;
    }
    if (prevPhase != RacePhase::Finished && engine_.phase() == RacePhase::Finished) {
        // After EVERY race, show animated Race Standings & Cup Points tally!
        // Visual Podium ONLY appears after the final Race 4/4 of the Championship!
        screen_ = KartScreen::RaceStandings;
        standingsAnimSec_ = 0.0f;
        standingsFocusBtn_ = 0;
        postFinishLockSec_ = 0.45f;
        pendingInput_ = KartInput{};
    }

    if (goBannerTimer_ > 0.0f) goBannerTimer_ = std::max(0.0f, goBannerTimer_ - dt);
    if (prevHeld == KartItem::None && engine_.playerKart().heldItem != KartItem::None) {
        rouletteTimer_ = 0.70f;
    }
    if (rouletteTimer_ > 0.0f) rouletteTimer_ = std::max(0.0f, rouletteTimer_ - dt);

    updateSkidMarks(dt);
}

void KartUi::updateSkidMarks(float dt) {
    // Continuous dual rear-tire asphalt skidmark ribbons during drift / spinout
    for (auto& sm : skidMarks_) sm.ageSec += dt;
    skidMarks_.erase(std::remove_if(skidMarks_.begin(), skidMarks_.end(),
                                    [](const SkidMark& sm) { return sm.ageSec > 2.6f; }),
                     skidMarks_.end());
    skidEmitAccum_ += dt;
    if (skidEmitAccum_ >= 0.015f && engine_.isRacing()) {
        skidEmitAccum_ = 0.0f;
        const int n = std::min(engine_.numRacers(), kMaxRacers);
        for (int i = 0; i < n; ++i) {
            const KartState& k = engine_.kart(i);
            const bool emit = (!k.offRoad && k.speed > 70.0f && (k.drifting || k.spinTimer > 0.0f));
            if (!emit) {
                prevSkidValid_[static_cast<size_t>(i)] = false;
                continue;
            }
            const float fx = std::cos(k.heading);
            const float fy = std::sin(k.heading);
            const float rx = -fy;
            const float ry = fx;
            const float lx = k.x - fx * 6.0f - rx * 7.2f;
            const float ly = k.y - fy * 6.0f - ry * 7.2f;
            const float rtx = k.x - fx * 6.0f + rx * 7.2f;
            const float rty = k.y - fy * 6.0f + ry * 7.2f;
            if (prevSkidValid_[static_cast<size_t>(i)]) {
                const auto& p = prevSkidPts_[static_cast<size_t>(i)];
                if (std::hypot(lx - p[0], ly - p[1]) < 26.0f) {
                    skidMarks_.push_back(SkidMark{p[0], p[1], lx, ly, 0.0f});
                    skidMarks_.push_back(SkidMark{p[2], p[3], rtx, rty, 0.0f});
                }
            }
            prevSkidPts_[static_cast<size_t>(i)] = {lx, ly, rtx, rty};
            prevSkidValid_[static_cast<size_t>(i)] = true;
        }
        if (skidMarks_.size() > 260) {
            skidMarks_.erase(skidMarks_.begin(), skidMarks_.begin() + static_cast<ptrdiff_t>(skidMarks_.size() - 260));
        }
    }
}

void KartUi::handleInput(const ui::NavInput& nav) {
    if (!started_) return;

    // 1. Garage Customizer Modal (works from MainMenu, Pause, or Podium!)
    if (garageOpen_) {
        pendingInput_ = KartInput{};
        if (nav.back || nav.esc) {
            garageOpen_ = false;
            return;
        }
        if (nav.l1) {
            garageAutoRotate_ = false;
            garagePreviewDir_ = (garagePreviewDir_ + 7) & 7;
            return;
        }
        if (nav.r1) {
            garageAutoRotate_ = false;
            garagePreviewDir_ = (garagePreviewDir_ + 1) & 7;
            return;
        }
        if (nav.up) {
            garageFocusRow_ = (garageFocusRow_ + 4) % 5;
            if (garageFocusRow_ == 2 && !playerKartStyle_.twoChannel) garageFocusRow_ = 1;
            return;
        }
        if (nav.down) {
            garageFocusRow_ = (garageFocusRow_ + 1) % 5;
            if (garageFocusRow_ == 2 && !playerKartStyle_.twoChannel) garageFocusRow_ = 3;
            return;
        }
        if (nav.left || nav.right || nav.accept) {
            const int dir = nav.left ? -1 : 1;
            if (garageFocusRow_ == 0) {
                playerKartStyle_.twoChannel = !playerKartStyle_.twoChannel;
                applyDraftStyleChange();
            } else if (garageFocusRow_ == 1) {
                const int n = static_cast<int>(kKartPaletteSwatches.size());
                const int idx = (findNearestSwatchIndex(playerKartStyle_.primaryColor) + dir + n) % n;
                playerKartStyle_.primaryColor = kKartPaletteSwatches[static_cast<size_t>(idx)].color;
                applyDraftStyleChange();
            } else if (garageFocusRow_ == 2 && playerKartStyle_.twoChannel) {
                const int n = static_cast<int>(kKartPaletteSwatches.size());
                const int idx = (findNearestSwatchIndex(playerKartStyle_.secondaryColor) + dir + n) % n;
                playerKartStyle_.secondaryColor = kKartPaletteSwatches[static_cast<size_t>(idx)].color;
                applyDraftStyleChange();
            } else if (garageFocusRow_ == 3) {
                playerKartStyle_.matchDriverSuit = !playerKartStyle_.matchDriverSuit;
                applyDraftStyleChange();
            } else if (garageFocusRow_ == 4 && nav.accept) {
                garageOpen_ = false;
            }
        }
        return;
    }

    // 2. Main Menu Screen (+ 50cc / 100cc / 150cc Difficulty Class Selector via Left/Right!)
    if (screen_ == KartScreen::MainMenu) {
        pendingInput_ = KartInput{};
        if (nav.back || nav.esc) {
            exitRequested_ = true;
            return;
        }
        if (nav.up) {
            menuFocusIdx_ = (menuFocusIdx_ + 4) % 5;
        } else if (nav.down) {
            menuFocusIdx_ = (menuFocusIdx_ + 1) % 5;
        } else if (nav.left || nav.l1) {
            const int d = (static_cast<int>(selectedDifficulty_) + 2) % 3;
            selectedDifficulty_ = static_cast<KartDifficulty>(d);
        } else if (nav.right || nav.r1) {
            const int d = (static_cast<int>(selectedDifficulty_) + 1) % 3;
            selectedDifficulty_ = static_cast<KartDifficulty>(d);
        } else if (nav.triangle) {
            setRetroShaderEnabled(!playerKartStyle_.retroShader);
        } else if (nav.accept) {
            if (menuFocusIdx_ == 0) {
                startChampionship();
            } else if (menuFocusIdx_ == 1) {
                menuNotice_ = "Co-op com amigos chegará em breve.";
                menuNoticeTimer_ = 3.0f;
            } else if (menuFocusIdx_ == 2) {
                menuNotice_ = "As corridas online chegarão em breve.";
                menuNoticeTimer_ = 3.0f;
            } else if (menuFocusIdx_ == 3) {
                openGarage();
            } else {
                exitRequested_ = true;
            }
        }
        return;
    }

    // 3a. Between-Race Animated Points Tally Screen (NO Podium between races!)
    if (screen_ == KartScreen::RaceStandings || (engine_.isFinished() && screen_ != KartScreen::Podium)) {
        if (screen_ != KartScreen::RaceStandings) {
            screen_ = KartScreen::RaceStandings;
            standingsAnimSec_ = 2.80f;
        }
        pendingInput_ = KartInput{};
        if (nav.back || nav.esc) {
            startMenuRace();
            return;
        }
        if (nav.left || nav.up) {
            standingsFocusBtn_ = (standingsFocusBtn_ + 2) % 3;
        } else if (nav.right || nav.down) {
            standingsFocusBtn_ = (standingsFocusBtn_ + 1) % 3;
        } else if (nav.triangle) {
            openGarage();
        } else if (nav.accept && postFinishLockSec_ <= 0.0f) {
            // If tally count-up is still animating, first Accept fast-forwards straight to final sorted totals!
            if (standingsAnimSec_ < 2.25f) {
                standingsAnimSec_ = 2.85f;
                return;
            }
            if (standingsFocusBtn_ == 0) {
                if (engine_.isCupMode()) {
                    if (!engine_.isCupComplete() && advanceCupRace()) {
                        screen_ = KartScreen::Racing;
                        camHeading_ = engine_.playerKart().heading;
                        camHeadingInit_ = true;
                        goBannerTimer_ = 0.0f;
                        skidMarks_.clear();
                        prevSkidValid_.fill(false);
                        rebuildAllKartCaches();
                    } else if (engine_.isCupComplete()) {
                        // ONLY after Race 4/4 do we unveil the Championship Visual Podium Ceremony!
                        openChampionshipPodium();
                    } else {
                        triggerRematch();
                    }
                } else {
                    triggerRematch();
                }
            } else if (standingsFocusBtn_ == 1) {
                openGarage();
            } else {
                startMenuRace();
            }
        }
        return;
    }

    // 3b. Visual Podium Ceremony Screen (ONLY reached at end of the 4-Race Championship!)
    if (screen_ == KartScreen::Podium) {
        pendingInput_ = KartInput{};
        if (nav.back || nav.esc) {
            startMenuRace();
            return;
        }
        if (nav.left || nav.up) {
            podiumFocusBtn_ = (podiumFocusBtn_ + 2) % 3;
        } else if (nav.right || nav.down) {
            podiumFocusBtn_ = (podiumFocusBtn_ + 1) % 3;
        } else if (nav.triangle) {
            openGarage();
        } else if (nav.accept && postFinishLockSec_ <= 0.0f) {
            if (podiumFocusBtn_ == 0) {
                startChampionship();
            } else if (podiumFocusBtn_ == 1) {
                openGarage();
            } else {
                startMenuRace();
            }
        }
        return;
    }

    // 4. Active Racing Screen (+ Pause Modal)
    if (nav.esc) {
        paused_ = !paused_;
        pauseFocusBtn_ = 0;
        pendingInput_ = KartInput{};
        return;
    }
    if (nav.back) {
        if (paused_) {
            paused_ = false;
        } else {
            paused_ = true;
            pauseFocusBtn_ = 0;
            pendingInput_ = KartInput{};
        }
        return;
    }
    if (nav.options) {
        paused_ = !paused_;
        pauseFocusBtn_ = 0;
        pendingInput_ = KartInput{};
        return;
    }

    if (paused_) {
        pendingInput_ = KartInput{};
        if (nav.up) {
            pauseFocusBtn_ = (pauseFocusBtn_ + 5) % 6;
        } else if (nav.down) {
            pauseFocusBtn_ = (pauseFocusBtn_ + 1) % 6;
        } else if ((nav.left || nav.right) && pauseFocusBtn_ == 1) {
            setRetroShaderEnabled(!playerKartStyle_.retroShader);
        } else if (nav.accept) {
            if (pauseFocusBtn_ == 0) paused_ = false;
            else if (pauseFocusBtn_ == 1) setRetroShaderEnabled(!playerKartStyle_.retroShader);
            else if (pauseFocusBtn_ == 2) openGarage();
            else if (pauseFocusBtn_ == 3) triggerRematch();
            else if (pauseFocusBtn_ == 4) { paused_ = false; startMenuRace(); }
            else exitRequested_ = true;
        }
        return;
    }

    // During Track Intro Flyover, pressing Accept skips straight into 3..2..1 Countdown!
    if (engine_.isIntro()) {
        pendingInput_ = KartInput{};
        if (nav.accept) {
            engine_.skipIntro();
            physicsAccumSec_ = 0.0f;
            recordReplay(-1);
            camHeading_ = engine_.playerKart().heading;
            camHeadingInit_ = true;
        }
        return;
    }

    // Continuous driving inputs (gamepad + PC keyboard)
    float steer = 0.0f;
    if (std::fabs(nav.stickX) >= 0.08f) {
        steer = std::clamp(nav.stickX, -1.0f, 1.0f);
    } else if (std::fabs(nav.rawLX) >= 0.15f) {
        steer = std::clamp(nav.rawLX, -1.0f, 1.0f);
    } else {
        const float r = (nav.rightHeld || nav.right) ? 1.0f : 0.0f;
        const float l = (nav.leftHeld || nav.left) ? 1.0f : 0.0f;
        steer = r - l;
    }

    const bool accel = nav.acceptHeld || (nav.r2Analog > 0.20f) || (nav.stickY < -0.35f) ||
                       nav.upHeld || nav.up;
    const bool brake = nav.squareHeld || (nav.l2Analog > 0.20f) || (nav.stickY > 0.35f) ||
                       nav.downHeld || nav.down;
    const bool drift = nav.driftHeld || nav.l1Held || (accel && brake);

    pendingInput_.steer = steer;
    pendingInput_.accelerate = accel;
    pendingInput_.brakeOrReverse = brake && !drift;
    pendingInput_.drift = drift;
    if (nav.triangle || nav.r1 || nav.accept) {
        pendingInput_.useItem = true;
    }
}

bool KartUi::handlePointer(int x, int y, bool clicked, int /*wheelDelta*/) {
    if (!started_) return false;
    const ui::Rect box = kartViewportRect(1920, 1080);

    if (garageOpen_) {
        const ui::Rect modal = garageModalRect(box);
        if (!pointInRect(x, y, modal)) {
            if (clicked) garageOpen_ = false;
            return true;
        }
        const int leftPaneX = modal.x + 28;
        const int leftPaneW = 288;
        ui::Rect rotL{leftPaneX + 24, modal.y + 422, 108, 40};
        ui::Rect rotR{leftPaneX + leftPaneW - 132, modal.y + 422, 108, 40};
        if (pointInRect(x, y, rotL)) {
            if (clicked) { garageAutoRotate_ = false; garagePreviewDir_ = (garagePreviewDir_ + 7) & 7; }
            return true;
        }
        if (pointInRect(x, y, rotR)) {
            if (clicked) { garageAutoRotate_ = false; garagePreviewDir_ = (garagePreviewDir_ + 1) & 7; }
            return true;
        }
        const int rx = modal.x + 344;
        const int rw = modal.w - 372;
        ui::Rect modeBtn{rx, modal.y + 92, rw, 44};
        if (pointInRect(x, y, modeBtn)) {
            garageFocusRow_ = 0;
            if (clicked) { playerKartStyle_.twoChannel = !playerKartStyle_.twoChannel; applyDraftStyleChange(); }
            return true;
        }
        const int swSize = 36, swGap = 10;
        for (int i = 0; i < static_cast<int>(kKartPaletteSwatches.size()); ++i) {
            ui::Rect sw{rx + (i % 6) * (swSize + swGap), modal.y + 174 + (i / 6) * (swSize + 8), swSize, swSize};
            if (pointInRect(x, y, sw)) {
                garageFocusRow_ = 1;
                if (clicked) { playerKartStyle_.primaryColor = kKartPaletteSwatches[static_cast<size_t>(i)].color; applyDraftStyleChange(); }
                return true;
            }
        }
        if (playerKartStyle_.twoChannel) {
            for (int i = 0; i < static_cast<int>(kKartPaletteSwatches.size()); ++i) {
                ui::Rect sw{rx + (i % 6) * (swSize + swGap), modal.y + 298 + (i / 6) * (swSize + 8), swSize, swSize};
                if (pointInRect(x, y, sw)) {
                    garageFocusRow_ = 2;
                    if (clicked) { playerKartStyle_.secondaryColor = kKartPaletteSwatches[static_cast<size_t>(i)].color; applyDraftStyleChange(); }
                    return true;
                }
            }
        }
        ui::Rect suitBtn{rx, modal.y + 408, rw, 44};
        if (pointInRect(x, y, suitBtn)) {
            garageFocusRow_ = 3;
            if (clicked) { playerKartStyle_.matchDriverSuit = !playerKartStyle_.matchDriverSuit; applyDraftStyleChange(); }
            return true;
        }
        ui::Rect doneBtn{rx, modal.y + 474, rw, 50};
        if (pointInRect(x, y, doneBtn)) {
            garageFocusRow_ = 4;
            if (clicked) garageOpen_ = false;
            return true;
        }
        return true;
    }

    if (screen_ == KartScreen::MainMenu) {
        const KartMenuLayout layout{box};
        if (pointInRect(x, y, layout.crt())) {
            if (clicked) setRetroShaderEnabled(!playerKartStyle_.retroShader);
            return true;
        }
        for (int d = 0; d < 3; ++d) {
            const ui::Rect p = layout.difficulty(d);
            if (pointInRect(x, y, p)) {
                if (clicked) selectedDifficulty_ = static_cast<KartDifficulty>(d);
                return true;
            }
        }
        for (int i = 0; i < 5; ++i) {
            const ui::Rect row = layout.mode(i);
            if (pointInRect(x, y, row)) {
                menuFocusIdx_ = i;
                if (clicked) {
                    if (i == 0) startChampionship();
                    else if (i == 1) { menuNotice_ = "Co-op com amigos chegará em breve."; menuNoticeTimer_ = 3.0f; }
                    else if (i == 2) { menuNotice_ = "As corridas online chegarão em breve."; menuNoticeTimer_ = 3.0f; }
                    else if (i == 3) openGarage();
                    else exitRequested_ = true;
                }
                return true;
            }
        }
        return pointInRect(x, y, box);
    }

    if (screen_ == KartScreen::RaceStandings || (engine_.isFinished() && screen_ != KartScreen::Podium)) {
        const int barW = std::min(920, box.w - 80);
        const int barX = box.x + (box.w - barW) / 2;
        const int btnY = box.y + box.h - 86;
        const int btnGap = 18;
        const int btnW = (barW - btnGap * 2) / 3;
        for (int i = 0; i < 3; ++i) {
            ui::Rect btn{barX + i * (btnW + btnGap), btnY, btnW, 54};
            if (pointInRect(x, y, btn)) {
                standingsFocusBtn_ = i;
                if (clicked) {
                    if (standingsAnimSec_ < 2.25f) {
                        standingsAnimSec_ = 2.85f;
                        return true;
                    }
                    if (i == 0) {
                        if (engine_.isCupMode() && !engine_.isCupComplete() && advanceCupRace()) {
                            screen_ = KartScreen::Racing;
                            camHeading_ = engine_.playerKart().heading;
                            camHeadingInit_ = true;
                            goBannerTimer_ = 0.0f;
                            skidMarks_.clear();
                            prevSkidValid_.fill(false);
                            rebuildAllKartCaches();
                        } else if (engine_.isCupMode() && engine_.isCupComplete()) {
                            openChampionshipPodium();
                        } else {
                            triggerRematch();
                        }
                    } else if (i == 1) {
                        openGarage();
                    } else {
                        startMenuRace();
                    }
                }
                return true;
            }
        }
        return pointInRect(x, y, box);
    }

    if (screen_ == KartScreen::Podium) {
        const int barW = std::min(920, box.w - 80);
        const int barX = box.x + (box.w - barW) / 2;
        const int btnY = box.y + box.h - 86;
        const int btnGap = 18;
        const int btnW = (barW - btnGap * 2) / 3;
        for (int i = 0; i < 3; ++i) {
            ui::Rect btn{barX + i * (btnW + btnGap), btnY, btnW, 54};
            if (pointInRect(x, y, btn)) {
                podiumFocusBtn_ = i;
                if (clicked) {
                    if (i == 0) startChampionship();
                    else if (i == 1) openGarage();
                    else startMenuRace();
                }
                return true;
            }
        }
        return pointInRect(x, y, box);
    }

    if (paused_) {
        const ui::Rect modal = pauseModalRect(box);
        if (!pointInRect(x, y, modal)) {
            if (clicked) paused_ = false;
            return true;
        }
        for (int i = 0; i < 6; ++i) {
            ui::Rect row{modal.x + 28, modal.y + 82 + i * 74, modal.w - 56, 58};
            if (pointInRect(x, y, row)) {
                pauseFocusBtn_ = i;
                if (clicked) {
                    if (i == 0) paused_ = false;
                    else if (i == 1) setRetroShaderEnabled(!playerKartStyle_.retroShader);
                    else if (i == 2) openGarage();
                    else if (i == 3) triggerRematch();
                    else if (i == 4) { paused_ = false; startMenuRace(); }
                    else exitRequested_ = true;
                }
                return true;
            }
        }
        return true;
    }

    return pointInRect(x, y, box);
}

bool KartUi::consumeExitRequest() {
    const bool r = exitRequested_;
    exitRequested_ = false;
    return r;
}

bool KartUi::consumePendingWinGold(int& outGold) {
    outGold = engine_.consumePendingWinGold();
    return outGold > 0;
}

void KartUi::renderMode7Background(ui::Canvas& canvas, ui::Rect box,
                                   float camX, float camY, float camTheta,
                                   float camHeight, float focalLen,
                                   float /*nowSeconds*/) const {
    if (mode7Fb_.size() < static_cast<size_t>(kIntW * kIntH)) {
        mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
    }

    const BakedTrackMap& trk = engine_.track();
    const TrackTheme& th = trk.theme;
    const float fwdX = std::cos(camTheta);
    const float fwdY = std::sin(camTheta);
    const float rightX = -fwdY;
    const float rightY = fwdX;

    // 1. Top 22%: Track-Themed SNES Sky, Clouds / Stars & Layered Mountains / Cyber Skyline
    for (int sy = 0; sy < kHorizonY; ++sy) {
        const int t256 = (sy * 256) / std::max(1, kHorizonY - 1);
        const uint32_t rowSky = lerpColor(th.skyTop, th.skyBot, t256);
        uint32_t* dst = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
        for (int sx = 0; sx < kIntW; ++sx) dst[sx] = rowSky;
    }

    if (th.isNight) {
        // Twinkling stars + glowing cyber-city skyline silhouette!
        for (int s = 0; s < 36; ++s) {
            const float rawSx = static_cast<float>((s * 97) % 425) - camTheta * 45.0f;
            const int sx = (static_cast<int>(std::fmod(std::fmod(rawSx, 425.0f) + 425.0f, 425.0f)));
            const int sy = 3 + (s * 17) % (kHorizonY - 16);
            mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW) + static_cast<size_t>(sx)] =
                ((s & 3) == 0) ? ui::rgba(56, 189, 248) : ui::rgba(240, 249, 255);
        }
        for (int sx = 0; sx < kIntW; ++sx) {
            const float worldCol = static_cast<float>(sx) + camTheta * 85.0f;
            const int bIdx = static_cast<int>(std::floor(worldCol / 14.0f));
            const uint32_t bh = static_cast<uint32_t>(bIdx * 2654435761u);
            const int h = 7 + static_cast<int>((bh >> 24) % 16u);
            const int localX = static_cast<int>(std::floor(worldCol)) - bIdx * 14;
            for (int sy = std::max(0, kHorizonY - h); sy < kHorizonY; ++sy) {
                const bool win = ((sy & 3) == 1) && (localX >= 2 && localX <= 11) && ((localX & 3) == 2) && (((bh >> (sy & 15)) & 1u) != 0);
                mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW) + static_cast<size_t>(sx)] =
                    win ? (((bIdx & 1) == 0) ? ui::rgba(34, 211, 238) : ui::rgba(236, 72, 153)) : th.nearHill;
            }
            mode7Fb_[static_cast<size_t>(kHorizonY - 1) * static_cast<size_t>(kIntW) + static_cast<size_t>(sx)] = th.horizonLine;
        }
    } else {
        const uint32_t cloudWhite = ui::rgba(248, 251, 255);
        const uint32_t cloudShade = lerpColor(cloudWhite, th.skyBot, 86);
        // One camera revolution spans exactly one cloud panorama, including
        // the offscreen margins where clouds wrap out of view.
        constexpr int margin = 48;
        constexpr int panoramaWidth = kIntW + 2 * margin;
        const int skyOffset = static_cast<int>(std::lround(camTheta * (panoramaWidth / (2.0f * kPi))));
        for (int c = 0; c < 6; ++c) {
            const int column = (c * 86 + 32 - skyOffset) % panoramaWidth;
            const int cx = (column < 0 ? column + panoramaWidth : column) - margin;
            const int cy = 10 + (c % 3) * 8;
            const int rw = 22 + (c % 2) * 8;
            const int rh = 5 + (c % 2) * 2;
            for (int dy = -rh; dy <= rh; ++dy) {
                const int py = cy + dy;
                if (py < 0 || py >= kHorizonY - 10) continue;
                const float normY = static_cast<float>(dy) / static_cast<float>(rh);
                const int halfSpan = static_cast<int>(static_cast<float>(rw) * std::sqrt(std::max(0.0f, 1.0f - normY * normY)));
                const uint32_t col = (dy > rh / 2) ? cloudShade : cloudWhite;
                uint32_t* dst = &mode7Fb_[static_cast<size_t>(py) * static_cast<size_t>(kIntW)];
                for (int px = std::max(0, cx - halfSpan); px <= std::min(kIntW - 1, cx + halfSpan); ++px) dst[px] = col;
            }
        }
        for (int sx = 0; sx < kIntW; ++sx) {
            const float u = static_cast<float>(sx) / static_cast<float>(kIntW);
            const int farH = static_cast<int>(10.0f + 5.5f * std::sin(u * 9.5f + camTheta * 2.0f) +
                                              3.0f * std::cos(u * 21.0f + camTheta * 2.0f));
            const int nearH = static_cast<int>(5.0f + 3.8f * std::sin(u * 15.0f + camTheta * 4.0f));
            for (int sy = std::max(0, kHorizonY - farH); sy < kHorizonY; ++sy) {
                mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW) + static_cast<size_t>(sx)] = th.farHill;
            }
            for (int sy = std::max(0, kHorizonY - nearH); sy < kHorizonY; ++sy) {
                mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW) + static_cast<size_t>(sx)] = th.nearHill;
            }
            mode7Fb_[static_cast<size_t>(kHorizonY - 1) * static_cast<size_t>(kIntW) + static_cast<size_t>(sx)] = th.horizonLine;
        }
    }

    // 2. Bottom 78%: True O(1) SNES Mode-7 512x512 Baked Track Scanline Sampler!
    const uint32_t fogCol = th.skyBot;
    const float uLeft = (0.5f - static_cast<float>(kIntW) * 0.5f) / focalLen;
    for (int sy = kHorizonY; sy < kIntH; ++sy) {
        const float dy = static_cast<float>(sy - kHorizonY) + 0.5f;
        const float dist = (camHeight * focalLen) / dy;
        const int fog256 = std::clamp(static_cast<int>((1.0f - dy / 28.0f) * 224.0f), 0, 224);

        float wx = camX + dist * (fwdX + uLeft * rightX);
        float wy = camY + dist * (fwdY + uLeft * rightY);
        const float stepWx = (dist / focalLen) * rightX;
        const float stepWy = (dist / focalLen) * rightY;

        uint32_t* dst = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
        for (int sx = 0; sx < kIntW; ++sx) {
            const uint32_t pxCol = trk.sampleColor(wx, wy);
            dst[sx] = (fog256 > 0) ? lerpColor(pxCol, fogCol, fog256) : pxCol;
            wx += stepWx;
            wy += stepWy;
        }
    }

    // 3. Blit internal Mode-7 framebuffer to Canvas::data() (4x integer fast path)
    uint32_t* canvasPx = canvas.data();
    const int stride = canvas.width();
    const ui::Rect clip = canvas.clip();
    const int dstX0 = std::max(box.x, clip.x);
    const int dstY0 = std::max(box.y, clip.y);
    const int dstX1 = std::min(box.x + box.w, clip.x + clip.w);
    const int dstY1 = std::min(box.y + box.h, clip.y + clip.h);

    if (dstX1 > dstX0 && dstY1 > dstY0) {
        if (box.w == kIntW * kScale && box.h == kIntH * kScale && dstX0 == box.x && dstX1 == box.x + box.w) {
            for (int sy = 0; sy < kIntH; ++sy) {
                const int outY = box.y + sy * kScale;
                if (outY + kScale <= dstY0 || outY >= dstY1) continue;
                const uint32_t* srcRow = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
                const int firstY = std::max(outY, dstY0);
                const int lastY = std::min(outY + kScale, dstY1);
                uint32_t* baseRow = canvasPx + static_cast<size_t>(firstY) * static_cast<size_t>(stride) +
                                    static_cast<size_t>(box.x);
                for (int sx = 0; sx < kIntW; ++sx) {
                    const uint32_t p = srcRow[sx];
                    uint32_t* dst4 = baseRow + sx * kScale;
                    dst4[0] = p; dst4[1] = p; dst4[2] = p; dst4[3] = p;
                }
                const size_t rowBytes = static_cast<size_t>(box.w) * sizeof(uint32_t);
                for (int ry = firstY + 1; ry < lastY; ++ry) {
                    std::memcpy(canvasPx + static_cast<size_t>(ry) * static_cast<size_t>(stride) + static_cast<size_t>(box.x),
                                baseRow, rowBytes);
                }
            }
        } else {
            for (int dy = dstY0; dy < dstY1; ++dy) {
                const int sy = ((dy - box.y) * kIntH) / std::max(1, box.h);
                const uint32_t* srcRow = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
                uint32_t* dstRow = canvasPx + static_cast<size_t>(dy) * static_cast<size_t>(stride);
                for (int dx = dstX0; dx < dstX1; ++dx) {
                    const int sx = ((dx - box.x) * kIntW) / std::max(1, box.w);
                    dstRow[dx] = srcRow[sx];
                }
            }
        }
    }
}

void KartUi::renderRaceWorld(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds,
                             float camX, float camY, float camTheta, float camH, float focal) const {
    const float fwdX = std::cos(camTheta);
    const float fwdY = std::sin(camTheta);
    const float rightX = -fwdY;
    const float rightY = fwdX;

    renderMode7Background(canvas, box, camX, camY, camTheta, camH, focal, nowSeconds);

    // 4. Grounded Asphalt Skidmarks & Far-to-Near 3D Billboard Sprites
    {
        KartClipGuard vpClip(canvas, box);
        const float scaleX = static_cast<float>(box.w) / static_cast<float>(kIntW);
        const float scaleY = static_cast<float>(box.h) / static_cast<float>(kIntH);

        for (const auto& sm : skidMarks_) {
            const float dx0 = sm.x0 - camX, dy0 = sm.y0 - camY;
            const float dx1 = sm.x1 - camX, dy1 = sm.y1 - camY;
            const float d0 = dx0 * fwdX + dy0 * fwdY;
            const float d1 = dx1 * fwdX + dy1 * fwdY;
            if (d0 <= 10.0f || d1 <= 10.0f || (d0 > 460.0f && d1 > 460.0f)) continue;
            const float lat0 = dx0 * rightX + dy0 * rightY;
            const float lat1 = dx1 * rightX + dy1 * rightY;
            const float sx0 = static_cast<float>(box.x) + (static_cast<float>(kIntW) * 0.5f + (lat0 / d0) * focal) * scaleX;
            const float sy0 = static_cast<float>(box.y) + (static_cast<float>(kHorizonY) + (camH * focal) / d0) * scaleY;
            const float sx1 = static_cast<float>(box.x) + (static_cast<float>(kIntW) * 0.5f + (lat1 / d1) * focal) * scaleX;
            const float sy1 = static_cast<float>(box.y) + (static_cast<float>(kHorizonY) + (camH * focal) / d1) * scaleY;
            const float avgD = (d0 + d1) * 0.5f;
            const float thick = std::clamp((focal / avgD) * scaleX * 1.65f, 2.0f, 15.0f);
            const float life = std::clamp(1.0f - sm.ageSec / 2.6f, 0.0f, 1.0f);
            canvas.line(sx0, sy0, sx1, sy1, thick, ui::rgba(14, 16, 22, static_cast<uint8_t>(std::lround(life * 112.0f))));
        }

        enum class BillboardKind : uint8_t { ItemBox, Obstacle, Banana, Shell, Kart };
        struct Billboard {
            BillboardKind kind;
            int index;
            float depth;
            int screenX;
            int groundY;
            float pxPerWorld;
        };
        std::vector<Billboard> billboards;
        billboards.reserve(64);

        auto project = [&](float wx, float wy, BillboardKind kind, int idx) {
            const float dx = wx - camX;
            const float dy = wy - camY;
            const float depth = dx * fwdX + dy * fwdY;
            if (depth <= 10.0f || depth > 920.0f) return;
            const float lat = dx * rightX + dy * rightY;
            const float sxInt = static_cast<float>(kIntW) * 0.5f + (lat / depth) * focal;
            const float syInt = static_cast<float>(kHorizonY) + (camH * focal) / depth;
            const int screenX = box.x + static_cast<int>(std::lround(sxInt * scaleX));
            const int groundY = box.y + static_cast<int>(std::lround(syInt * scaleY));
            const float pxPerWorld = (focal / depth) * scaleX;
            if (screenX < box.x - 220 || screenX > box.x + box.w + 220) return;
            if (groundY < box.y + 40 || groundY > box.y + box.h + 220) return;
            billboards.push_back(Billboard{kind, idx, depth, screenX, groundY, pxPerWorld});
        };

        for (int i = 0; i < static_cast<int>(engine_.itemBoxes().size()); ++i) {
            const auto& b = engine_.itemBoxes()[static_cast<size_t>(i)];
            if (b.active) project(b.x, b.y, BillboardKind::ItemBox, i);
        }
        for (int i = 0; i < static_cast<int>(engine_.track().obstacles.size()); ++i) {
            const auto& ob = engine_.track().obstacles[static_cast<size_t>(i)];
            project(ob.x, ob.y, BillboardKind::Obstacle, i);
        }
        for (int i = 0; i < static_cast<int>(engine_.bananas().size()); ++i) {
            const auto& b = engine_.bananas()[static_cast<size_t>(i)];
            project(b.x, b.y, BillboardKind::Banana, i);
        }
        for (int i = 0; i < static_cast<int>(engine_.shells().size()); ++i) {
            const auto& s = engine_.shells()[static_cast<size_t>(i)];
            project(s.x, s.y, BillboardKind::Shell, i);
        }
        for (int i = 0; i < engine_.numRacers(); ++i) {
            const auto& k = engine_.kart(i);
            project(k.x, k.y, BillboardKind::Kart, i);
        }

        std::sort(billboards.begin(), billboards.end(), [](const Billboard& a, const Billboard& b) {
            return a.depth > b.depth;
        });

        for (const auto& bb : billboards) {
            switch (bb.kind) {
                case BillboardKind::ItemBox: {
                    const int sz = std::clamp(static_cast<int>(std::lround(bb.pxPerWorld * 16.5f)), 14, 108);
                    const int bob = static_cast<int>(std::lround(std::sin(nowSeconds * 4.5f + static_cast<float>(bb.index) * 1.1f) *
                                                                static_cast<float>(sz) * 0.14f));
                    canvas.fillRect({bb.screenX - sz / 3, bb.groundY - std::max(2, sz / 8),
                                     std::max(4, sz * 2 / 3), std::max(3, sz / 4)},
                                    ui::rgba(0, 0, 0, 98), std::max(2, sz / 8));
                    const int cy = bb.groundY - sz / 2 - std::max(6, sz / 5) + bob;
                    canvas.fillCircle(static_cast<float>(bb.screenX), static_cast<float>(cy),
                                      static_cast<float>(sz) * 0.54f, ui::rgba(56, 189, 248, 34));
                    drawItemSpriteCentered(canvas, "kart_item_box", bb.screenX, cy, sz, kGold);
                    break;
                }
                case BillboardKind::Obstacle: {
                    const auto& ob = engine_.track().obstacles[static_cast<size_t>(bb.index)];
                    const float visWorld = (ob.kind == ObstacleKind::TrafficCone)  ? 18.0f
                                         : (ob.kind == ObstacleKind::BarrierCrate) ? 21.5f
                                         : (ob.kind == ObstacleKind::CanyonRock)   ? 22.0f
                                                                                   : 17.0f;
                    const int sz = std::clamp(static_cast<int>(std::lround(bb.pxPerWorld * visWorld)), 10, 148);
                    // Ground contact shadow
                    canvas.fillRect({bb.screenX - sz * 5 / 9, bb.groundY - std::max(2, sz / 9),
                                     std::max(6, sz * 10 / 9), std::max(4, sz / 4)},
                                    ui::rgba(6, 10, 18, 150), std::max(2, sz / 8));
                    const int baseY = bb.groundY;
                    if (ob.kind == ObstacleKind::TrafficCone) {
                        // Retro striped orange/white racing traffic cone on dark rubber pad
                        const int baseW = std::max(8, sz * 9 / 10);
                        canvas.fillRect({bb.screenX - baseW / 2, baseY - std::max(4, sz / 5), baseW, std::max(4, sz / 5)},
                                        ui::rgba(28, 34, 48), 2);
                        const int h1 = std::max(4, sz * 3 / 10);
                        const int h2 = std::max(3, sz * 2 / 10);
                        const int h3 = std::max(4, sz * 3 / 10);
                        const int w1 = std::max(6, sz * 7 / 10);
                        const int w2 = std::max(4, sz * 5 / 10);
                        const int w3 = std::max(3, sz * 3 / 10);
                        const int y1 = baseY - std::max(4, sz / 5) - h1;
                        const int y2 = y1 - h2;
                        const int y3 = y2 - h3;
                        canvas.fillRect({bb.screenX - w1 / 2, y1, w1, h1}, ui::rgba(249, 115, 22), 2);
                        canvas.fillRect({bb.screenX - w2 / 2, y2, w2, h2}, ui::rgba(248, 250, 252), 1);
                        canvas.fillRect({bb.screenX - w3 / 2, y3, w3, h3}, ui::rgba(234, 88, 12), 2);
                        canvas.strokeRect({bb.screenX - w1 / 2, y1, w1, h1}, ui::rgba(15, 23, 42, 190), 1, 2);
                    } else if (ob.kind == ObstacleKind::BarrierCrate) {
                        // Beach striped hazard wooden sawhorse / crate barrier
                        const int bw = std::max(10, sz);
                        const int bh = std::max(8, sz * 4 / 5);
                        ui::Rect cr{bb.screenX - bw / 2, baseY - bh, bw, bh};
                        canvas.fillRect(cr, ui::rgba(180, 83, 9), 4);
                        canvas.fillRect({cr.x + 2, cr.y + bh / 5, bw - 4, std::max(3, bh / 4)}, ui::rgba(250, 204, 21), 2);
                        canvas.fillRect({cr.x + bw / 4, cr.y + bh / 5, std::max(3, bw / 5), std::max(3, bh / 4)}, ui::rgba(15, 23, 42), 1);
                        canvas.fillRect({cr.x + bw * 2 / 3, cr.y + bh / 5, std::max(3, bw / 5), std::max(3, bh / 4)}, ui::rgba(15, 23, 42), 1);
                        canvas.strokeRect(cr, ui::rgba(24, 24, 34), 2, 4);
                    } else if (ob.kind == ObstacleKind::CanyonRock) {
                        // Faceted terracotta desert boulder pillar
                        const int bw = std::max(10, sz);
                        const int bh = std::max(10, sz * 9 / 10);
                        ui::Rect rk{bb.screenX - bw / 2, baseY - bh, bw, bh};
                        canvas.fillRect(rk, ui::rgba(154, 68, 38), std::max(4, bw / 4));
                        canvas.fillRect({rk.x + bw / 6, rk.y + 3, bw * 2 / 3, std::max(3, bh / 3)},
                                        ui::rgba(217, 119, 68), std::max(3, bw / 5));
                        canvas.strokeRect(rk, ui::rgba(54, 24, 18), 2, std::max(4, bw / 4));
                    } else {
                        // Cyber Neon glowing lane bollard
                        const int bw = std::max(6, sz * 5 / 10);
                        const int bh = std::max(10, sz * 10 / 9);
                        ui::Rect py{bb.screenX - bw / 2, baseY - bh, bw, bh};
                        canvas.fillRect(py, ui::rgba(20, 28, 52), 3);
                        canvas.fillRect({py.x + 1, py.y + bh / 4, std::max(2, bw - 2), std::max(3, bh / 5)}, kPinkNeon, 1);
                        canvas.fillRect({py.x + 1, py.y + bh * 3 / 5, std::max(2, bw - 2), std::max(3, bh / 5)}, kCyanNeon, 1);
                        canvas.fillCircle(static_cast<float>(bb.screenX), static_cast<float>(py.y),
                                          std::max(3.0f, static_cast<float>(bw) * 0.55f), kCyanNeon);
                        canvas.strokeRect(py, ui::rgba(226, 232, 240, 180), 1, 3);
                    }
                    break;
                }
                case BillboardKind::Banana: {
                    const int sz = std::clamp(static_cast<int>(std::lround(bb.pxPerWorld * 15.0f)), 12, 88);
                    canvas.fillRect({bb.screenX - sz * 2 / 5, bb.groundY - std::max(2, sz / 10),
                                     std::max(4, sz * 4 / 5), std::max(3, sz / 4)},
                                    ui::rgba(8, 10, 16, 138), std::max(2, sz / 8));
                    drawItemSpriteCentered(canvas, "kart_item_banana", bb.screenX, bb.groundY - sz * 3 / 8, sz, kGold);
                    break;
                }
                case BillboardKind::Shell: {
                    const int sz = std::clamp(static_cast<int>(std::lround(bb.pxPerWorld * 14.0f)), 12, 82);
                    const int pulseW = sz + static_cast<int>(std::lround(std::sin(nowSeconds * 26.0f) * std::max(1.0f, sz * 0.06f)));
                    canvas.fillRect({bb.screenX - sz * 2 / 5, bb.groundY - std::max(2, sz / 10),
                                     std::max(4, sz * 4 / 5), std::max(3, sz / 4)},
                                    ui::rgba(8, 10, 16, 145), std::max(2, sz / 8));
                    const ui::Rect dst{bb.screenX - pulseW / 2, bb.groundY - sz * 7 / 8, pulseW, sz};
                    if (const ui::Image* spr = LoftRenderer::embeddedSprite("kart_item_shell")) {
                        LoftRenderer::drawScaledSubImage(canvas, *spr, {0, 0, spr->w, spr->h}, dst, 255);
                    }
                    break;
                }
                case BillboardKind::Kart: {
                    const KartState& k = engine_.kart(bb.index);
                    // Matches tight kKartRadius = 8.5u (~17u tire-to-tire footprint in 80x80 frame!)
                    const int sprSz = std::clamp(static_cast<int>(std::lround(bb.pxPerWorld * 25.0f)), 22, 260);
                    const int bodyW = (sprSz * 56) / kCompW;

                    // 7-Stage Smooth Player Steering Progression (0 -> 9 -> 18 deg normal; 45 deg ONLY on Drift!)
                    // During Track Intro flyover, show player kart from true 3D relative camera angle!
                    int frameIdx = 0;
                    if (k.spinTimer > 0.0f) {
                        frameIdx = static_cast<int>(std::floor(k.spinVisualAngle / (kPi * 0.25f))) & 7;
                    } else if (k.isPlayer && !engine_.isIntro()) {
                        const float yaw = k.visualYawDeg;
                        if (yaw <= -31.0f)      frameIdx = 7;  // NW (-45 deg Drift Left)
                        else if (yaw <= -14.5f) frameIdx = 10; // NNW (-18 deg Medium Turn Left)
                        else if (yaw <= -5.5f)  frameIdx = 8;  // N_L1 (-9 deg Mild Turn-in Left)
                        else if (yaw < 5.5f)    frameIdx = 0;  // N (0 deg Straight)
                        else if (yaw < 14.5f)   frameIdx = 9;  // N_R1 (+9 deg Mild Turn-in Right)
                        else if (yaw < 31.0f)   frameIdx = 11; // NNE (+18 deg Medium Turn Right)
                        else                    frameIdx = 1;  // NE (+45 deg Drift Right)
                    } else {
                        const float rel = KartEngine::wrapAnglePi(k.heading - camTheta + k.driftYawVisual * 0.42f);
                        const float norm = KartEngine::normalizeAngle0To2Pi(rel + kPi * 0.125f);
                        frameIdx = static_cast<int>(std::floor(norm / (kPi * 0.25f))) & 7;
                    }

                    const int hopPx = static_cast<int>(std::lround(k.hopOffset * bb.pxPerWorld * 0.48f));
                    const int vibAmp = std::max(1, sprSz / 92);
                    const int vibY = (k.accelerating || k.boostTimer > 0.0f)
                                         ? ((static_cast<int>(k.engineVibPhase) & 1) ? -vibAmp : 0)
                                         : 0;
                    const int leanPx = k.isPlayer
                                           ? static_cast<int>(std::lround((k.steerVisual * 0.04f - k.driftYawVisual * 0.06f) *
                                                                          static_cast<float>(bodyW)))
                                           : 0;

                    const int dstX = bb.screenX - sprSz / 2 + leanPx;
                    const int groundDstY = bb.groundY - static_cast<int>(std::lround(static_cast<float>(sprSz) * 0.72f));
                    const int dstY = groundDstY - hopPx + vibY;

                    // Pixel-accurate contact shadow for all 12 frames (pinned flat to asphalt during hop!)
                    const ui::Image& shadSpr = cachedKartShadows_[static_cast<size_t>(frameIdx)];
                    if (shadSpr.w > 0 && shadSpr.h > 0) {
                        LoftRenderer::drawScaledSubImage(canvas, shadSpr, {0, 0, shadSpr.w, shadSpr.h},
                                                         {dstX, groundDstY, sprSz, sprSz}, (hopPx > 2) ? 190 : 255);
                    }

                    const bool showDriftFx = (k.drifting && k.speed > 75.0f && k.spinTimer <= 0.0f);
                    const bool showBoostFx = (k.boostTimer > 0.0f);
                    const bool showAccelFx = (k.accelerating && k.speed > 55.0f && k.spinTimer <= 0.0f);

                    auto compPt = [&](float cx80, float cy80, float& outX, float& outY) {
                        outX = static_cast<float>(dstX) + (cx80 / static_cast<float>(kCompW)) * static_cast<float>(sprSz);
                        outY = static_cast<float>(groundDstY - hopPx) + (cy80 / static_cast<float>(kCompH)) * static_cast<float>(sprSz);
                    };
                    float rlX = 0.0f, rlY = 0.0f, rrX = 0.0f, rrY = 0.0f;
                    if (frameIdx == 1) {       compPt(26.0f, 48.0f, rlX, rlY); compPt(43.0f, 66.0f, rrX, rrY); }
                    else if (frameIdx == 7) {  compPt(37.0f, 66.0f, rlX, rlY); compPt(54.0f, 48.0f, rrX, rrY); }
                    else if (frameIdx == 11) { compPt(23.0f, 60.0f, rlX, rlY); compPt(55.0f, 67.0f, rrX, rrY); }
                    else if (frameIdx == 10) { compPt(25.0f, 67.0f, rlX, rlY); compPt(57.0f, 60.0f, rrX, rrY); }
                    else {                     compPt(22.0f, 65.0f, rlX, rlY); compPt(58.0f, 65.0f, rrX, rrY); }

                    if (showDriftFx && sprSz >= 48) {
                        for (int p = 0; p < 3; ++p) {
                            const float phase = std::fmod(nowSeconds * 7.5f + static_cast<float>(p) * 0.33f + static_cast<float>(k.index), 1.0f);
                            const float smokeR = std::max(3.0f, static_cast<float>(bodyW) * (0.055f + 0.065f * phase));
                            const uint8_t alpha = static_cast<uint8_t>(std::clamp(static_cast<int>((1.0f - phase) * 155.0f), 14, 155));
                            const float driftSign = (k.driftDir != 0) ? static_cast<float>(k.driftDir) : 1.0f;
                            const float driftShiftX = -driftSign * phase * static_cast<float>(bodyW) * 0.36f;
                            const float liftY = -phase * static_cast<float>(bodyW) * 0.14f;
                            canvas.fillCircle(rlX + driftShiftX, rlY + liftY, smokeR, ui::rgba(226, 232, 240, alpha));
                            canvas.fillCircle(rrX + driftShiftX, rrY + liftY, smokeR, ui::rgba(203, 213, 225, alpha));
                        }
                    }

                    const ui::Image& compSpr = cachedKartDirs_[static_cast<size_t>(k.index)][static_cast<size_t>(frameIdx)];
                    if (compSpr.w > 0 && compSpr.h > 0) {
                        LoftRenderer::drawScaledSubImage(canvas, compSpr, {0, 0, compSpr.w, compSpr.h},
                                                         {dstX, dstY, sprSz, sprSz}, 255);
                    }

                    const bool rearVisible = (frameIdx == 0 || frameIdx == 1 || frameIdx == 7 || frameIdx >= 8);
                    if ((showAccelFx || showBoostFx) && rearVisible && sprSz >= 52) {
                        const int flick = static_cast<int>(k.engineVibPhase * 1.4f) & 1;
                        const float fR = std::max(2.5f, static_cast<float>(bodyW) * (showBoostFx ? (flick ? 0.115f : 0.085f)
                                                                                                 : (flick ? 0.048f : 0.034f)));
                        const ui::Color flameOuter = showBoostFx
                                                         ? (flick ? kCyanNeon : kGold)
                                                         : (flick ? ui::rgba(249, 115, 22, 205) : ui::rgba(250, 204, 21, 185));
                        const ui::Color flameCore = ui::rgba(255, 255, 255, showBoostFx ? 235 : 170);
                        float exL = 0.0f, exLY = 0.0f, exR = 0.0f, exRY = 0.0f;
                        if (frameIdx == 1)      { compPt(30.0f, 54.0f, exL, exLY); compPt(36.0f, 59.0f, exR, exRY); }
                        else if (frameIdx == 7) { compPt(44.0f, 59.0f, exL, exLY); compPt(50.0f, 54.0f, exR, exRY); }
                        else                    { compPt(34.0f, 62.0f, exL, exLY); compPt(46.0f, 62.0f, exR, exRY); }
                        canvas.fillCircle(exL, exLY + static_cast<float>(vibY), fR, flameOuter);
                        canvas.fillCircle(exR, exRY + static_cast<float>(vibY), fR, flameOuter);
                        canvas.fillCircle(exL, exLY + static_cast<float>(vibY), fR * 0.45f, flameCore);
                        canvas.fillCircle(exR, exRY + static_cast<float>(vibY), fR * 0.45f, flameCore);
                    }

                    // 3-Tier Mario Kart Drift Sparks (Yellow -> Blue -> Orange -> Purple Ultra!)
                    if (showDriftFx && sprSz >= 52) {
                        const bool ultraSparks = (k.driftChargeSec >= 2.05f);
                        const bool superSparks = (k.driftChargeSec >= 1.25f);
                        const bool blueSparks  = (k.driftChargeSec >= 0.55f);
                        const ui::Color sparkCol = ultraSparks ? kPurpleNeon
                                                 : superSparks ? ui::rgba(251, 146, 60, 245)
                                                 : blueSparks  ? kCyanNeon
                                                               : ui::rgba(254, 240, 138, 235);
                        const ui::Color sparkTip = ultraSparks ? ui::rgba(250, 232, 255, 245) : ui::rgba(240, 249, 255, 240);
                        const float dSign = (k.driftDir != 0) ? static_cast<float>(k.driftDir) : 1.0f;
                        const float sparkLen = static_cast<float>(bodyW) * (ultraSparks ? 0.28f : (superSparks ? 0.24f : (blueSparks ? 0.19f : 0.13f)));
                        const std::array<std::pair<float, float>, 2> tires = {{{rlX, rlY}, {rrX, rrY}}};
                        for (int side = 0; side < 2; ++side) {
                            const float tx = tires[static_cast<size_t>(side)].first;
                            const float ty = tires[static_cast<size_t>(side)].second;
                            for (int sp = 0; sp < 2; ++sp) {
                                const float ang = (sp == 0 ? 0.35f : 0.78f) + 0.18f * std::sin(nowSeconds * 34.0f + static_cast<float>(sp * 3 + side));
                                const float ex = tx - dSign * std::cos(ang) * sparkLen;
                                const float ey = ty - std::sin(ang) * sparkLen * 0.72f;
                                canvas.line(tx, ty, ex, ey, std::max(2.0f, static_cast<float>(bodyW) * 0.028f), sparkCol);
                                canvas.fillCircle(ex, ey, std::max(1.8f, static_cast<float>(bodyW) * 0.026f), sparkTip);
                            }
                        }
                    }

                    // Protective Energy Shield Bubble around kart (absorbs NEXT Banana / Shell / Obstacle!)
                    if (k.shieldActive && sprSz >= 26) {
                        const float scx = static_cast<float>(dstX + sprSz / 2);
                        const float scy = static_cast<float>(dstY + sprSz * 52 / 100);
                        const float sr = static_cast<float>(bodyW) * (0.64f + 0.04f * std::sin(nowSeconds * 7.5f));
                        canvas.fillCircle(scx, scy, sr, ui::rgba(56, 189, 248, 42));
                        canvas.strokeCircle(scx, scy, sr, std::max(2.0f, static_cast<float>(bodyW) * 0.032f), kCyanNeon);
                        canvas.strokeCircle(scx, scy, sr * 0.84f, std::max(1.5f, static_cast<float>(bodyW) * 0.02f),
                                            ui::rgba(16, 185, 129, 200));
                        // Two orbiting energy sparkle glints
                        for (int g = 0; g < 2; ++g) {
                            const float ga = nowSeconds * 3.8f + static_cast<float>(g) * kPi;
                            canvas.fillCircle(scx + std::cos(ga) * sr * 0.78f,
                                              scy + std::sin(ga) * sr * 0.45f,
                                              std::max(2.5f, static_cast<float>(bodyW) * 0.045f),
                                              ui::rgba(240, 253, 250, 235));
                        }
                    } else if (k.shieldBreakFlash > 0.0f && sprSz >= 26) {
                        // Expanding energy shockwave ring when Shield blocks a hit!
                        const float frac = 1.0f - std::clamp(k.shieldBreakFlash / 0.55f, 0.0f, 1.0f);
                        const float scx = static_cast<float>(dstX + sprSz / 2);
                        const float scy = static_cast<float>(dstY + sprSz * 52 / 100);
                        const float sr = static_cast<float>(bodyW) * (0.62f + frac * 0.65f);
                        const uint8_t al = static_cast<uint8_t>(std::lround((1.0f - frac) * 230.0f));
                        canvas.strokeCircle(scx, scy, sr, 3.5f, ui::rgba(56, 189, 248, al));
                    }

                    if (!k.isPlayer && bb.depth < 380.0f && sprSz >= 34) {
                        const std::string tag = "#" + std::to_string(k.place);
                        const int tw = fonts.bold.measure(tag, 12) + 12;
                        ui::Rect tagR{bb.screenX - tw / 2, dstY - 4, tw, 18};
                        canvas.fillRect(tagR, ui::rgba(10, 15, 25, 195), 9);
                        canvas.strokeRect(tagR, ui::withAlpha(k.kartColor, 225), 1, 9);
                        fonts.bold.draw(canvas, tag, tagR.x + 6, fonts.bold.centeredY(tagR.y, tagR.h, 12), 12, kTextPrimary);
                    }
                    break;
                }
            }
        }
    }
}

void KartUi::renderMenuRace(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const {
    // Follow the middle of the leading pack. Absolute lap progress stays
    // continuous at the finish line and when two adjacent racers trade places.
    std::array<float, kMaxRacers> progress{};
    int finishers = 0;
    for (const auto& kart : engine_.karts()) {
        progress[kart.place - 1] = kart.progressLaps;
        if (kart.finished) ++finishers;
    }
    const int anchor = std::min(engine_.numRacers() - 1, finishers + 3);
    const auto& track = engine_.track();
    const float gap = progress[anchor - 1] - progress[anchor];
    const float focusT = progress[anchor] + std::clamp(gap * 0.5f, 0.0f, 30.0f / track.totalLength);
    const auto camera = track.sampleAtNormT(focusT - 122.0f / track.totalLength);
    const auto ahead = track.sampleAtNormT(focusT + 24.0f / track.totalLength);
    const float heading = std::atan2(ahead.y - camera.y, ahead.x - camera.x) - 0.31f;
    renderRaceWorld(canvas, fonts, box, nowSeconds, camera.x, camera.y, heading, kCamHeight + 12.0f, kFocalLen);
}

void KartUi::renderMainMenu(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const {
    renderMenuRace(canvas, fonts, box, nowSeconds);

    static ui::Font silkscreen;
    static const bool loaded = silkscreen.loadMemory(xc_kart_font, xc_kart_font_size - 1, "Silkscreen");
    const ui::Font& pixel = loaded ? silkscreen : fonts.bold;
    const KartMenuLayout layout{box};
    const int left = layout.mode(0).x;
    constexpr ui::Color ink = ui::rgba(13, 29, 55);
    const ui::Color red = engine_.track().theme.curbA;
    constexpr ui::Color yellow = ui::rgba(255, 213, 42);
    // Build the diagonal from square pixels at the circuit's rendering scale.
    constexpr int pixelSize = 2 * kScale;
    constexpr int stepHeight = 8 * pixelSize;
    const int topEdge = (box.w * 43 / 100 / pixelSize) * pixelSize;
    for (int y = 0; y < box.h; y += stepHeight) {
        const int edge = topEdge - (y / stepHeight) * pixelSize;
        const int height = std::min(stepHeight, box.h - y);
        canvas.fillRect({box.x, box.y + y, edge, height}, ink);
        canvas.fillRect({box.x + edge, box.y + y, 2 * pixelSize, height}, red);
    }

    const int psboxLsb = loaded ? 5 : 0;
    const int kartLsb = loaded ? 16 : 0;
    pixel.draw(canvas, "PSBox", left - psboxLsb, box.y + 62, 52, kTextPrimary);
    pixel.draw(canvas, "KART", left - kartLsb + 8, box.y + 76, 164, red);
    const int logoEnd = pixel.draw(canvas, "KART", left - kartLsb, box.y + 68, 164, kTextPrimary);
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 3; ++row) {
            if ((col + row) % 2 == 0) {
                canvas.fillRect({logoEnd - 4 + col * 15, box.y + 138 + row * 15, 15, 15}, yellow);
            }
        }
    }

    for (int i = 0; i < static_cast<int>(std::size(kMenuModes)); ++i) {
        const auto& mode = kMenuModes[i];
        const ui::Rect row = layout.mode(i);
        const bool selected = i == menuFocusIdx_;
        if (selected) {
            for (int y = 0; y < row.h; y += 2) {
                const int x = row.x + (row.h - y) / 5;
                canvas.fillRect({x, row.y + y, row.w - 16, 2}, red);
                canvas.fillRect({x, row.y + y, 8, 2}, yellow);
            }
        }
        const auto color = mode.upcoming && !selected ? kTextDim : kTextPrimary;
        drawKartMenuIcon(canvas, mode, row.x + 34, row.y + (row.h - 36) / 2, selected ? yellow : color);
        pixel.draw(canvas, mode.title, row.x + 92, pixel.centeredY(row.y, row.h, 40), 40, color);
        if (mode.upcoming) {
            pixel.draw(canvas, "Em breve", row.x + 384,
                                pixel.centeredY(row.y, row.h, 21), 21, color);
        }
    }

    pixel.draw(canvas, "CILINDRADA", left, box.y + 786, 22, kTextSecondary);
    for (int d = 0; d < 3; ++d) {
        const ui::Rect r = layout.difficulty(d);
        const auto diff = static_cast<KartDifficulty>(d);
        const bool selected = selectedDifficulty_ == diff;
        const char* label = difficultyLabel(diff);
        pixel.draw(canvas, label, r.x + (r.w - pixel.measure(label, 27)) / 2,
                        pixel.centeredY(r.y, r.h, 27), 27, selected ? yellow : kTextSecondary);
        if (selected) canvas.fillRect({r.x, r.y + r.h - 3, r.w, 3}, yellow);
    }

    const ui::Rect footer{box.x, box.y + box.h - 108, box.w, 108};
    canvas.fillRect(footer, ink);
    const bool kb = ui::g_keyboardHints.load();
    const ui::GlyphStyle style = ui::g_glyphStyle.load();
    const int footerCy = footer.y + footer.h / 2;
    const int hintY = pixel.centeredY(footer.y, footer.h, 23);
    auto drawKeyCap = [&](const char* keyLabel, int x, int cy) {
        const int kw = fonts.bold.measure(keyLabel, 16) + 20;
        const int kh = 30;
        const ui::Rect r{x, cy - kh / 2, kw, kh};
        canvas.fillRect(r, ui::rgba(255, 255, 255, 34), 6);
        canvas.strokeRect(r, ui::rgba(255, 255, 255, 110), 1, 6);
        fonts.bold.draw(canvas, keyLabel, r.x + 10, fonts.bold.centeredY(r.y, r.h, 16), 16, yellow);
        return kw;
    };
    const ui::Rect crt = layout.crt();
    const char* crtText = playerKartStyle_.retroShader ? "CRT ligado" : "CRT desligado";
    const int crtTextX = crt.x + crt.w - pixel.measure(crtText, 22);
    const int crtCy = crt.y + crt.h / 2;
    if (kb) {
        int hintX = left;
        hintX += drawKeyCap("Enter", hintX, footerCy) + 12;
        hintX = pixel.draw(canvas, "Selecionar", hintX, hintY, 23, kTextSecondary) + 40;
        hintX += drawKeyCap("← →", hintX, footerCy) + 12;
        hintX = pixel.draw(canvas, "Cilindrada", hintX, hintY, 23, kTextSecondary) + 40;
        hintX += drawKeyCap("Esc", hintX, footerCy) + 12;
        pixel.draw(canvas, "Voltar", hintX, hintY, 23, kTextSecondary);

        const int fCapW = fonts.bold.measure("F", 16) + 20;
        drawKeyCap("F", crtTextX - fCapW - 12, crtCy);
        pixel.draw(canvas, crtText, crtTextX, pixel.centeredY(crt.y, crt.h, 22), 22, kTextPrimary);
    } else {
        int hintX = left;
        ui::drawFaceButton(canvas, fonts.bold, style, ui::PadButton::Cross,
                           static_cast<float>(hintX + 15), static_cast<float>(footerCy), 15.0f);
        hintX = pixel.draw(canvas, "Selecionar", hintX + 42, hintY, 23, kTextSecondary) + 44;
        hintX = fonts.bold.draw(canvas, "← →", hintX, fonts.bold.centeredY(footer.y, footer.h, 23), 23, yellow);
        hintX = pixel.draw(canvas, "Cilindrada", hintX + 12, hintY, 23, kTextSecondary) + 44;
        ui::drawFaceButton(canvas, fonts.bold, style, ui::PadButton::Circle,
                           static_cast<float>(hintX + 15), static_cast<float>(footerCy), 15.0f);
        pixel.draw(canvas, "Voltar", hintX + 42, hintY, 23, kTextSecondary);

        ui::drawFaceButton(canvas, fonts.bold, style, ui::PadButton::Triangle,
                           static_cast<float>(crtTextX - 27), static_cast<float>(crtCy), 15.0f);
        pixel.draw(canvas, crtText, crtTextX, pixel.centeredY(crt.y, crt.h, 22), 22, kTextPrimary);
    }

    // Notice toast if user clicked Co-op or Online Play
    if (menuNoticeTimer_ > 0.0f && !menuNotice_.empty()) {
        const int nw = pixel.measure(menuNotice_, 21) + 44;
        ui::Rect pill{box.x + (box.w - nw) / 2, box.y + box.h - 114, nw, 44};
        canvas.fillRect(pill, ink, 3);
        canvas.strokeRect(pill, yellow, 2, 3);
        pixel.draw(canvas, menuNotice_, pill.x + 22,
                            pixel.centeredY(pill.y, pill.h, 21), 21, kTextPrimary);
    }
}

void KartUi::renderRaceStandingsScene(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const {
    const KartState& player = engine_.playerKart();
    const int n = engine_.numRacers();

    // Subtle darkened live Mode-7 vista of the finished track behind the scoreboard!
    const float flyT = std::fmod(nowSeconds * 0.025f, 1.0f);
    float cx = 0.0f, cy = 0.0f, ch = 0.0f;
    engine_.track().worldPosAt(flyT, 0.0f, cx, cy, ch);
    renderMode7Background(canvas, box, cx, cy, ch, kCamHeight + 16.0f, kFocalLen, nowSeconds);
    canvas.fillRect(box, ui::rgba(8, 13, 25, 206), 16);

    // 3-Phase Tally Animation Timings:
    // 0.00..0.45s: Reveal rows with pre-race totals + earned race points (+15..+1)
    // 0.45..2.15s: Point-by-point animated transfer from "+pts" -> "TOTAL DA COPA"
    // 2.15..2.70s: Smooth vertical row interpolation into new Championship standings!
    const float t = standingsAnimSec_;
    const float countT = std::clamp((t - 0.45f) / 1.70f, 0.0f, 1.0f);
    const float rawSortT = std::clamp((t - 2.15f) / 0.55f, 0.0f, 1.0f);
    const float sortT = rawSortT * rawSortT * (3.0f - 2.0f * rawSortT); // smoothstep!
    const bool countingNow = (t >= 0.45f && t < 2.15f);
    const bool doneAnim = (t >= 2.25f);

    // Compute pre-race row slots (by prevCupRank / race place on Race 1) and post-race slots (by new cupRank)
    std::vector<int> prevOrder(static_cast<size_t>(n));
    std::vector<int> newOrder(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        prevOrder[static_cast<size_t>(i)] = i;
        newOrder[static_cast<size_t>(i)] = i;
    }
    std::sort(prevOrder.begin(), prevOrder.end(), [&](int a, int b) {
        const auto& ka = engine_.kart(a);
        const auto& kb = engine_.kart(b);
        if (ka.prevCupPoints != kb.prevCupPoints) return ka.prevCupPoints > kb.prevCupPoints;
        if (ka.prevCupRank != kb.prevCupRank) return ka.prevCupRank < kb.prevCupRank;
        return ka.place < kb.place;
    });
    std::sort(newOrder.begin(), newOrder.end(), [&](int a, int b) {
        const auto& ka = engine_.kart(a);
        const auto& kb = engine_.kart(b);
        if (ka.cupPoints != kb.cupPoints) return ka.cupPoints > kb.cupPoints;
        return ka.place < kb.place;
    });

    std::array<int, kMaxRacers> prevSlot{};
    std::array<int, kMaxRacers> newSlot{};
    for (int s = 0; s < n; ++s) {
        prevSlot[static_cast<size_t>(prevOrder[static_cast<size_t>(s)])] = s;
        newSlot[static_cast<size_t>(newOrder[static_cast<size_t>(s)])] = s;
    }

    // 1. Top Race Result Banner
    const int boardW = std::min(1160, box.w - 80);
    const int boardX = box.x + (box.w - boardW) / 2;
    {
        ui::Rect hdr{boardX, box.y + 44, boardW, 96};
        canvas.fillRect(hdr, ui::rgba(13, 21, 36, 238), 16);
        canvas.strokeRect(hdr, (player.place == 1) ? kGoldBorder : kBorderMuted, (player.place == 1) ? 2 : 1, 16);

        const std::string title = engine_.isCupMode()
                                      ? ("RESULTADO DA CORRIDA " + std::to_string(engine_.cupRaceIndex() + 1) + "/4 — " + engine_.track().name)
                                      : ("RESULTADO DA CORRIDA — " + engine_.track().name);
        fonts.bold.draw(canvas, title, hdr.x + 24, hdr.y + 14, 28, kTextPrimary);

        const std::string sub = std::string("Classe ") + difficultyLabel(engine_.difficulty()) +
                                "  •  Voce chegou em " + std::to_string(player.place) + "o Lugar (+" +
                                std::to_string(player.lastRacePoints) + " pts)";
        fonts.semibold.draw(canvas, sub, hdr.x + 24, hdr.y + 54, 16,
                            (player.place == 1) ? kGold : kTextSecondary);

        // Status Pill on Top-Right (Contabilizando... / Classificacao Atualizada!)
        const char* stLbl = countingNow ? "CONTABILIZANDO..." : (doneAnim ? "PONTOS ATUALIZADOS" : "FIM DA CORRIDA");
        const ui::Color stCol = countingNow ? kCyanNeon : (doneAnim ? kEmerald : kGold);
        const int sw = fonts.bold.measure(stLbl, 13) + 26;
        ui::Rect pill{hdr.x + hdr.w - sw - 20, hdr.y + 28, sw, 34};
        canvas.fillRect(pill, ui::withAlpha(stCol, 42), 17);
        canvas.strokeRect(pill, stCol, 1, 17);
        fonts.bold.draw(canvas, stLbl, pill.x + 13, fonts.bold.centeredY(pill.y, pill.h, 13), 13, stCol);
    }

    // 2. Main Animated Standings Table (8 Rows — spacious 1080p Full-Screen layout!)
    const int tableY = box.y + 164;
    const int rowPitch = 74;
    const int rowH = 64;
    const int tableH = 48 + n * rowPitch + 14;
    {
        ui::Rect tbl{boardX, tableY, boardW, tableH};
        canvas.fillRect(tbl, ui::rgba(11, 18, 32, 236), 16);
        canvas.strokeRect(tbl, kBorderMuted, 1, 16);

        // Column Headers
        const int colPos   = tbl.x + 22;
        const int colName  = tbl.x + 120;
        const int colPlace = tbl.x + 430;
        const int colGain  = tbl.x + 585;
        const int colBar   = tbl.x + 730;
        const int colTotal = tbl.x + tbl.w - 118;
        const int hy = tbl.y + 14;
        fonts.bold.draw(canvas, "COPA",           colPos,   hy, 13, kTextDim);
        fonts.bold.draw(canvas, "PILOTO",         colName,  hy, 13, kTextDim);
        fonts.bold.draw(canvas, "CHEGADA",        colPlace, hy, 13, kTextDim);
        fonts.bold.draw(canvas, "PONTOS CORRIDA", colGain,  hy, 13, kTextDim);
        fonts.bold.draw(canvas, "TOTAL DA COPA",  colBar,   hy, 13, kTextDim);
        canvas.fillRect({tbl.x + 16, tbl.y + 38, tbl.w - 32, 1}, ui::rgba(255, 255, 255, 24));

        // Max points for scaling the visual total bar
        int maxPts = 15;
        for (int i = 0; i < n; ++i) maxPts = std::max(maxPts, engine_.kart(i).cupPoints);
        maxPts = std::max(maxPts, (engine_.cupRaceIndex() + 1) * 15);

        const int rowsBaseY = tbl.y + 46;
        // Draw non-player rows first, then player row on top so moving highlight never clips behind bots!
        auto drawRacerRow = [&](int i) {
            const KartState& rk = engine_.kart(i);
            const float pSlot = static_cast<float>(prevSlot[static_cast<size_t>(i)]);
            const float nSlot = static_cast<float>(newSlot[static_cast<size_t>(i)]);
            const float curSlot = pSlot + (nSlot - pSlot) * sortT;
            const int ry = rowsBaseY + static_cast<int>(std::lround(curSlot * static_cast<float>(rowPitch)));

            const int added = static_cast<int>(std::lround(static_cast<float>(rk.lastRacePoints) * countT));
            const int remaining = std::max(0, rk.lastRacePoints - added);
            const int displayTotal = rk.prevCupPoints + added;
            const int displayRank = (sortT >= 0.5f) ? (newSlot[static_cast<size_t>(i)] + 1)
                                                    : (prevSlot[static_cast<size_t>(i)] + 1);

            ui::Rect row{tbl.x + 16, ry, tbl.w - 32, rowH};
            const ui::Color rowBg = rk.isPlayer ? ui::rgba(250, 204, 21, 34) : ui::rgba(255, 255, 255, 11);
            canvas.fillRect(row, rowBg, 10);
            canvas.strokeRect(row, rk.isPlayer ? kGoldBorder : ui::rgba(255, 255, 255, 22), rk.isPlayer ? 2 : 1, 10);
            // Racer primary color ribbon
            canvas.fillRect({row.x + 6, row.y + 8, 6, row.h - 16}, rk.kartColor, 3);

            // Cup Rank #1..#8 + rank delta arrow after sorting!
            const ui::Color rankCol = (displayRank == 1) ? kGold
                                    : (displayRank == 2) ? kSilver
                                    : (displayRank == 3) ? ui::rgba(251, 146, 60)
                                                         : kTextSecondary;
            const std::string rankStr = "#" + std::to_string(displayRank);
            fonts.bold.draw(canvas, rankStr, colPos + 4, fonts.bold.centeredY(row.y, row.h, 22), 22, rankCol);
            if (rawSortT > 0.35f && engine_.isCupMode() && engine_.cupRaceIndex() > 0) {
                const int delta = prevSlot[static_cast<size_t>(i)] - newSlot[static_cast<size_t>(i)];
                if (delta > 0) {
                    fonts.bold.draw(canvas, "+" + std::to_string(delta), colPos + 50,
                                    fonts.bold.centeredY(row.y, row.h, 13), 13, kEmerald);
                } else if (delta < 0) {
                    fonts.bold.draw(canvas, std::to_string(delta), colPos + 50,
                                    fonts.bold.centeredY(row.y, row.h, 13), 13, kDanger);
                }
            }

            // Racer Name
            const std::string nameLbl = rk.name + (rk.isPlayer ? " (Voce)" : "");
            fonts.semibold.draw(canvas, nameLbl, colName, fonts.semibold.centeredY(row.y, row.h, 18), 18,
                                rk.isPlayer ? kGold : kTextPrimary);

            // Race Finish Position pill ("1o lugar" .. "8o lugar")
            const std::string plStr = std::to_string(rk.place) + "o lugar";
            ui::Rect plPill{colPlace, row.y + (row.h - 32) / 2, 102, 32};
            const ui::Color plCol = (rk.place == 1) ? kGold : ((rk.place <= 3) ? kEmerald : kTextDim);
            canvas.fillRect(plPill, ui::withAlpha(plCol, 28), 16);
            canvas.strokeRect(plPill, ui::withAlpha(plCol, 160), 1, 16);
            const int pw = fonts.semibold.measure(plStr, 13);
            fonts.semibold.draw(canvas, plStr, plPill.x + (plPill.w - pw) / 2,
                                fonts.semibold.centeredY(plPill.y, plPill.h, 13), 13, plCol);

            // Animated Race Points Earned badge (+15 -> ticks down as it adds to Total!)
            const std::string gainStr = (countT < 1.0f)
                                            ? ("+" + std::to_string(remaining) + " pts")
                                            : ("(+" + std::to_string(rk.lastRacePoints) + ")");
            const ui::Color gainCol = (countT < 1.0f) ? kCyanNeon : kTextDim;
            ui::Rect gPill{colGain, row.y + (row.h - 32) / 2, 108, 32};
            if (countT < 1.0f) {
                const int pulse = static_cast<int>(std::lround(std::fabs(std::sin(t * 14.0f)) * 32.0f));
                canvas.fillRect(gPill, ui::rgba(56, 189, 248, static_cast<uint8_t>(34 + pulse)), 16);
                canvas.strokeRect(gPill, kCyanNeon, 1, 16);
            } else {
                canvas.fillRect(gPill, ui::rgba(255, 255, 255, 10), 16);
            }
            const int gw = fonts.bold.measure(gainStr, 14);
            fonts.bold.draw(canvas, gainStr, gPill.x + (gPill.w - gw) / 2,
                            fonts.bold.centeredY(gPill.y, gPill.h, 14), 14, gainCol);

            // Total Cup Points animated progress bar + live counter!
            const int barTrackW = colTotal - colBar - 16;
            ui::Rect barBg{colBar, row.y + (row.h - 14) / 2, barTrackW, 14};
            canvas.fillRect(barBg, ui::rgba(255, 255, 255, 18), 7);
            const int fillW = std::clamp((displayTotal * barTrackW) / std::max(1, maxPts), 6, barTrackW);
            const ui::Color barCol = rk.isPlayer ? kGold : (countingNow ? kCyanNeon : rk.kartColor);
            canvas.fillRect({barBg.x, barBg.y, fillW, barBg.h}, barCol, 7);

            const std::string totStr = std::to_string(displayTotal) + " pts";
            const int tw = fonts.bold.measure(totStr, 20);
            const ui::Color totCol = countingNow ? kCyanNeon : (rk.isPlayer ? kGold : kTextPrimary);
            fonts.bold.draw(canvas, totStr, tbl.x + tbl.w - 28 - tw,
                            fonts.bold.centeredY(row.y, row.h, 20), 20, totCol);
        };

        for (int i = 1; i < n; ++i) drawRacerRow(i);
        if (n > 0) drawRacerRow(0);
    }

    // 3. Footer Action Buttons
    const int barW = std::min(920, box.w - 80);
    const int barX = box.x + (box.w - barW) / 2;
    const int btnY = box.y + box.h - 86;
    const int btnGap = 18;
    const int btnW = (barW - btnGap * 2) / 3;

    std::string btn0 = "Nova Corrida [X]";
    if (t < 2.25f) {
        btn0 = "Pular Contagem [X]";
    } else if (engine_.isCupMode()) {
        if (!engine_.isCupComplete()) {
            btn0 = "Proxima Corrida (" + std::to_string(engine_.cupRaceIndex() + 2) + "/4) [X]";
        } else {
            btn0 = "Cerimonia do Podio! [X]";
        }
    }
    const std::array<std::string, 3> btnLabels = {{
        ui::formatPromptText(btn0),
        ui::formatPromptText("Garagem [Triangulo]"),
        ui::formatPromptText("Menu Inicial [O]")
    }};
    for (int i = 0; i < 3; ++i) {
        ui::Rect btn{barX + i * (btnW + btnGap), btnY, btnW, 54};
        const bool sel = (standingsFocusBtn_ == i);
        const ui::Color accent = (i == 0) ? (engine_.isCupComplete() && doneAnim ? kGold : kEmerald)
                                          : ((i == 1) ? kCyanNeon : kGold);
        canvas.fillRect(btn, sel ? ui::withAlpha(accent, 64) : ui::rgba(15, 23, 42, 230), 12);
        canvas.strokeRect(btn, sel ? accent : kBorderMuted, sel ? 2 : 1, 12);
        const int tw = fonts.bold.measure(btnLabels[static_cast<size_t>(i)], 17);
        fonts.bold.draw(canvas, btnLabels[static_cast<size_t>(i)], btn.x + (btn.w - tw) / 2,
                        fonts.bold.centeredY(btn.y, btn.h, 17), 17, kTextPrimary);
    }

    canvas.strokeRect(box, (player.place == 1) ? kGoldBorder : kBorderMuted, 2, 16);
}

void KartUi::renderPodiumScene(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const {
    const float tTrans = std::clamp(podiumTransSec_ / kPodiumTransitionDur, 0.0f, 1.0f);
    const KartState& player = engine_.playerKart();

    // Sort standings: by Cup Rank after Final Cup race, otherwise by current Race Place
    const bool showFinalCup = engine_.isCupComplete();
    std::vector<int> byRank;
    byRank.reserve(static_cast<size_t>(engine_.numRacers()));
    for (int i = 0; i < engine_.numRacers(); ++i) byRank.push_back(i);
    std::sort(byRank.begin(), byRank.end(), [&](int a, int b) {
        if (showFinalCup) return engine_.kart(a).cupRank < engine_.kart(b).cupRank;
        return engine_.kart(a).place < engine_.kart(b).place;
    });

    const int playerDisplayRank = showFinalCup ? player.cupRank : player.place;
    const bool playerOnPodium = (playerDisplayRank <= 3);
    const bool playerWon = (playerDisplayRank == 1);

    // Phase 1 of transition (0 .. 0.45): smooth dark curtain over the finish line
    // Phase 2 of transition (0.45 .. 1.0): curtain lifts cleanly to reveal the visual Podium Stage!
    if (tTrans < 0.45f) {
        const float fadeIn = tTrans / 0.45f;
        canvas.fillRect(box, ui::rgba(8, 12, 22, static_cast<uint8_t>(std::lround(fadeIn * 255.0f))), 16);
        const char* msg = playerWon ? "LINHA DE CHEGADA! 1o LUGAR!" : "CORRIDA FINALIZADA!";
        const int mw = fonts.bold.measure(msg, 34);
        fonts.bold.draw(canvas, msg, box.x + (box.w - mw) / 2, box.y + box.h / 2 - 20, 34,
                        playerWon ? kGold : kTextPrimary);
        return;
    }

    const float animT = podiumAnimSec_ + nowSeconds;

    // 1. Visual Stadium Podium Sky & Dramatic Spotlights
    {
        KartClipGuard clip(canvas, box);
        const ui::Color skyA = playerOnPodium ? ui::rgba(20, 48, 118) : ui::rgba(22, 30, 50);
        const ui::Color skyB = playerOnPodium ? ui::rgba(62, 134, 212) : ui::rgba(46, 58, 82);
        const int bands = 24;
        const int skyH = (box.h * 58) / 100;
        for (int i = 0; i < bands; ++i) {
            const int y0 = box.y + (i * skyH) / bands;
            const int y1 = box.y + ((i + 1) * skyH) / bands;
            canvas.fillRect({box.x, y0, box.w, std::max(1, y1 - y0)},
                            lerpColor(skyA, skyB, (i * 256) / std::max(1, bands - 1)));
        }

        // Sweeping stadium light beams!
        for (int b = 0; b < 3; ++b) {
            const float sway = std::sin(animT * 1.4f + static_cast<float>(b) * 1.8f) * 90.0f;
            const float bx = static_cast<float>(box.x + (b + 1) * (box.w / 4));
            canvas.line(bx, static_cast<float>(box.y + skyH), bx + sway, static_cast<float>(box.y),
                        90.0f, ui::rgba(254, 240, 138, playerOnPodium ? 24 : 10));
        }

        // Checkered Stadium Floor
        const int floorY = box.y + skyH;
        const int floorH = box.h - skyH;
        canvas.fillRect({box.x, floorY, box.w, floorH}, ui::rgba(28, 34, 48));
        const int tileW = 64, tileH = 30;
        for (int ry = 0; ry < 4; ++ry) {
            for (int rx = 0; rx < (box.w / tileW) + 2; ++rx) {
                const bool w = ((rx ^ ry) & 1) == 0;
                canvas.fillRect({box.x + rx * tileW, floorY + ry * tileH, tileW, tileH},
                                w ? ui::rgba(44, 52, 72) : ui::rgba(24, 30, 44));
            }
        }
        canvas.fillRect({box.x, floorY - 3, box.w, 6}, playerWon ? kGold : kBorderMuted);

        // 2. Parked Customized PixelLab Karts flanking the podium stage!
        if (byRank.size() >= 1) {
            const int r1 = byRank[0];
            if (cachedKartEmptySE_[static_cast<size_t>(r1)].w > 0) {
                const ui::Image& k1 = cachedKartEmptySE_[static_cast<size_t>(r1)];
                canvas.fillRect({box.x + box.w / 2 + 286, floorY + 52, 136, 22}, ui::rgba(0, 0, 0, 120), 11);
                LoftRenderer::drawScaledSubImage(canvas, k1, {0, 0, k1.w, k1.h},
                                                 {box.x + box.w / 2 + 276, floorY - 56, 156, 156}, 255);
            }
        }
        if (byRank.size() >= 2) {
            const int r2 = byRank[1];
            if (cachedKartEmptySE_[static_cast<size_t>(r2)].w > 0) {
                const ui::Image& k2 = cachedKartEmptySE_[static_cast<size_t>(r2)];
                canvas.fillRect({box.x + box.w / 2 - 422, floorY + 52, 136, 22}, ui::rgba(0, 0, 0, 120), 11);
                LoftRenderer::drawScaledSubImage(canvas, k2, {0, 0, k2.w, k2.h},
                                                 {box.x + box.w / 2 - 432, floorY - 56, 156, 156}, 255);
            }
        }

        // 3. 3D Podium Pedestals: #2 Silver (Left), #1 Gold (Center Tallest), #3 Bronze (Right)
        const int stageCx = box.x + box.w / 2;
        const int pedBaseY = floorY + 72;
        struct PedestalSpec {
            int rankIdx; // 0=1st, 1=2nd, 2=3rd
            int cx;
            int w;
            int h;
            ui::Color topCol;
            ui::Color frontCol;
            const char* numTxt;
        };
        const std::array<PedestalSpec, 3> peds = {{
            {1, stageCx - 178, 168, 124, ui::rgba(226, 232, 240), ui::rgba(100, 116, 139), "2o"},
            {0, stageCx,       190, 174, kGold,                   ui::rgba(180, 120, 14),  "1o"},
            {2, stageCx + 178, 168,  88, ui::rgba(245, 158, 11),  ui::rgba(124, 58, 18),   "3o"}
        }};

        for (const auto& ped : peds) {
            const int px = ped.cx - ped.w / 2;
            const int py = pedBaseY - ped.h;
            // Drop shadow on floor
            canvas.fillRect({px - 6, pedBaseY - 6, ped.w + 12, 14}, ui::rgba(0, 0, 0, 135), 6);
            // Front body
            canvas.fillRect({px, py, ped.w, ped.h}, ped.frontCol, 8);
            // Bright top deck lip
            canvas.fillRect({px - 4, py - 8, ped.w + 8, 18}, ped.topCol, 6);
            canvas.strokeRect({px, py, ped.w, ped.h}, ui::withAlpha(ped.topCol, 220), 2, 8);
            // Big rank number
            const int nw = fonts.bold.measure(ped.numTxt, 38);
            fonts.bold.draw(canvas, ped.numTxt, ped.cx - nw / 2, py + ped.h / 2 - 20, 38, kTextPrimary);

            // Animated CELEBRATING Winner Chibi standing on top of this pedestal!
            if (ped.rankIdx < static_cast<int>(byRank.size())) {
                const int racerId = byRank[static_cast<size_t>(ped.rankIdx)];
                const KartState& rk = engine_.kart(racerId);
                const ui::Image& av = cachedStandingAvatars_[static_cast<size_t>(racerId)];
                const float jumpFreq = (ped.rankIdx == 0) ? 5.6f : 4.6f;
                const float jumpAmp = (ped.rankIdx == 0) ? 24.0f : 15.0f;
                const int jumpY = static_cast<int>(std::lround(std::fabs(std::sin(animT * jumpFreq + static_cast<float>(ped.rankIdx) * 1.1f)) * jumpAmp));
                const int avSz = 148;
                // Ground shadow on pedestal deck
                const int shW = std::max(30, 62 - jumpY / 2);
                canvas.fillRect({ped.cx - shW / 2, py - 8, shW, 10}, ui::rgba(0, 0, 0, 95), 5);
                if (av.w > 0 && av.h > 0) {
                    LoftRenderer::drawScaledSubImage(canvas, av, {0, 0, av.w, av.h},
                                                     {ped.cx - avSz / 2, py - avSz + 18 - jumpY, avSz, avSz}, 255);
                }
                // Celebratory sparkle stars above the winners!
                for (int sp = 0; sp < 2; ++sp) {
                    const float sx = static_cast<float>(ped.cx + (sp == 0 ? -44 : +44));
                    const float sy = static_cast<float>(py - 118 - jumpY) + std::sin(animT * 6.0f + static_cast<float>(sp * 2 + ped.rankIdx)) * 8.0f;
                    canvas.fillCircle(sx, sy, 4.0f, (ped.rankIdx == 0) ? kGold : kCyanNeon);
                }
                // Nameplate above winner
                const std::string tag = rk.name + (rk.isPlayer ? " (Voce)" : "");
                const int tw = fonts.semibold.measure(tag, 14) + 18;
                ui::Rect pill{ped.cx - tw / 2, py - 154, tw, 24};
                canvas.fillRect(pill, rk.isPlayer ? ui::rgba(250, 204, 21, 52) : ui::rgba(10, 15, 25, 205), 12);
                canvas.strokeRect(pill, rk.isPlayer ? kGold : kBorderMuted, 1, 12);
                fonts.semibold.draw(canvas, tag, pill.x + 9, fonts.semibold.centeredY(pill.y, pill.h, 14), 14, kTextPrimary);
            }
        }

        // Gleaming Gold Trophy Cup resting proudly at the front of the #1 Pedestal!
        drawTrophyCup(canvas, stageCx, pedBaseY - 12, 2);

        // 4. IF PLAYER LOST (4th - 8th): Show Player's Chibi down beside the podium VISIBLY LAMENTING!
        if (!playerOnPodium) {
            const int sadCx = box.x + 218;
            const int sadFootY = floorY + 74;
            const int droopY = static_cast<int>(std::lround(std::sin(animT * 2.5f) * 3.5f));
            const int avSz = 148;
            // Shadow on floor
            canvas.fillRect({sadCx - 34, sadFootY - 6, 68, 12}, ui::rgba(0, 0, 0, 125), 6);
            const ui::Image& plAv = cachedStandingAvatars_[0];
            if (plAv.w > 0 && plAv.h > 0) {
                // Slightly squashed drooping posture
                LoftRenderer::drawScaledSubImage(canvas, plAv, {0, 0, plAv.w, plAv.h},
                                                 {sadCx - avSz / 2, sadFootY - avSz + 26 + droopY, avSz, avSz - 6}, 255);
            }
            // Gloomy little animated storm cloud + falling raindrops right over the lamenting player!
            const int clX = sadCx;
            const int clY = sadFootY - 156 + droopY / 2;
            canvas.fillCircle(static_cast<float>(clX - 20), static_cast<float>(clY + 4), 16.0f, ui::rgba(71, 85, 105, 235));
            canvas.fillCircle(static_cast<float>(clX + 20), static_cast<float>(clY + 4), 16.0f, ui::rgba(71, 85, 105, 235));
            canvas.fillCircle(static_cast<float>(clX),      static_cast<float>(clY - 4), 21.0f, ui::rgba(100, 116, 139, 245));
            for (int r = 0; r < 5; ++r) {
                const float rPhase = std::fmod(animT * 2.2f + static_cast<float>(r) * 0.21f, 1.0f);
                const float rx = static_cast<float>(clX - 24 + r * 12);
                const float ry = static_cast<float>(clY + 18) + rPhase * 54.0f;
                canvas.line(rx, ry, rx - 3.0f, ry + 8.0f, 2.0f, ui::rgba(125, 211, 252, 210));
            }
            // Animated sigh bubble ("...")
            ui::Rect sighBox{sadCx + 34, sadFootY - 118 + droopY, 52, 26};
            canvas.fillRect(sighBox, ui::rgba(15, 23, 42, 220), 13);
            canvas.strokeRect(sighBox, ui::rgba(148, 163, 184, 180), 1, 13);
            fonts.bold.draw(canvas, "...", sighBox.x + 15, fonts.bold.centeredY(sighBox.y, sighBox.h, 15), 15, kCyanNeon);

            const std::string sadTag = player.name + " (" + std::to_string(playerDisplayRank) + "o)";
            const int sw = fonts.semibold.measure(sadTag, 14) + 18;
            ui::Rect pill{sadCx - sw / 2, sadFootY + 14, sw, 24};
            canvas.fillRect(pill, ui::rgba(239, 68, 68, 48), 12);
            canvas.strokeRect(pill, kDanger, 1, 12);
            fonts.semibold.draw(canvas, sadTag, pill.x + 9, fonts.semibold.centeredY(pill.y, pill.h, 14), 14, kTextPrimary);
        }

        // 5. Falling Rainbow Confetti across the celebration!
        static constexpr std::array<ui::Color, 5> kConfetti = {{
            kGold, kPinkNeon, kCyanNeon, kEmerald, ui::rgba(249, 115, 22)
        }};
        const int confCount = playerOnPodium ? 48 : 22;
        for (int c = 0; c < confCount; ++c) {
            const float phase = std::fmod(animT * (0.28f + static_cast<float>(c % 5) * 0.06f) + static_cast<float>(c) * 0.137f, 1.0f);
            const int baseSpan = playerOnPodium ? box.w : 640;
            const int baseStart = playerOnPodium ? box.x : (stageCx - 320);
            const int cx = baseStart + ((c * 137) % baseSpan) + static_cast<int>(std::sin(animT * 3.0f + static_cast<float>(c)) * 18.0f);
            const int cy = box.y + static_cast<int>(phase * static_cast<float>(skyH + 90));
            canvas.fillRect({cx, cy, 8, 5}, kConfetti[static_cast<size_t>(c) % kConfetti.size()], 2);
        }

        // 6. Top Ceremony Banner
        std::string headline;
        std::string subline;
        if (showFinalCup) {
            if (playerWon) headline = "CAMPEAO DA COPA PSBOX!";
            else if (playerOnPodium) headline = "PODIO DA COPA — " + std::to_string(playerDisplayRank) + "o Lugar!";
            else headline = "Copa Finalizada — " + std::to_string(playerDisplayRank) + "o Lugar (Nao foi dessa vez...)";
            const int prize = onlineRewards_ ? verifiedReward_ : engine_.championshipGold();
            if (prize > 0) headline += " (+" + std::to_string(prize) + " PSBox Gold)";
            subline = "Classificacao Geral Final das 4 Corridas • Total: " + std::to_string(player.cupPoints) + " pts";
        } else {
            if (playerWon) headline = "VITORIA! 1o Lugar!";
            else if (playerOnPodium) headline = "PODIO! " + std::to_string(playerDisplayRank) + "o Lugar!";
            else headline = "Nao foi dessa vez... " + std::to_string(playerDisplayRank) + "o Lugar";
            subline = engine_.track().name + " (" + std::to_string(engine_.totalLaps()) +
                      (engine_.totalLaps() == 1 ? " volta)" : " voltas)") +
                      (engine_.isCupMode() ? ("  •  Copa " + std::to_string(engine_.cupRaceIndex() + 1) + "/4  •  +" +
                                              std::to_string(player.lastRacePoints) + " pts (Total: " +
                                              std::to_string(player.cupPoints) + " pts)") : "");
        }
        const int hw = fonts.bold.measure(headline, 32);
        const int sw = fonts.semibold.measure(subline, 16);
        const int banW = std::min(box.w - 80, std::max(hw, sw) + 64);
        ui::Rect banner{box.x + (box.w - banW) / 2, box.y + 18, banW, 78};
        canvas.fillRect(banner, ui::rgba(10, 15, 25, 224), 16);
        canvas.strokeRect(banner, playerWon ? kGold : (playerOnPodium ? kEmerald : kDanger), 2, 16);
        fonts.bold.draw(canvas, headline, banner.x + (banner.w - hw) / 2, banner.y + 12, 32,
                        playerWon ? kGold : (playerOnPodium ? kEmerald : kTextPrimary));
        fonts.semibold.draw(canvas, subline, banner.x + (banner.w - sw) / 2, banner.y + 50, 16, kTextSecondary);

        // 7. Compact Standings Strip + Interactive Action Buttons at Bottom
        const int barW = std::min(920, box.w - 80);
        const int barX = box.x + (box.w - barW) / 2;
        ui::Rect strip{barX, box.y + box.h - 210, barW, 108};
        canvas.fillRect(strip, ui::rgba(10, 15, 25, 228), 14);
        canvas.strokeRect(strip, kBorderMuted, 1, 14);

        const int cols = 4;
        const int cellW = (strip.w - 24) / cols;
        const int shown = std::min(static_cast<int>(byRank.size()), 8);
        for (int idx = 0; idx < shown; ++idx) {
            const KartState& rk = engine_.kart(byRank[static_cast<size_t>(idx)]);
            const int c = idx % cols;
            const int r = idx / cols;
            ui::Rect cell{strip.x + 12 + c * cellW, strip.y + 10 + r * 46, cellW - 8, 40};
            canvas.fillRect(cell, rk.isPlayer ? kGoldBg : ui::rgba(255, 255, 255, 10), 8);
            if (rk.isPlayer) canvas.strokeRect(cell, kGoldBorder, 1, 8);
            const int rankNum = showFinalCup ? rk.cupRank : rk.place;
            const std::string line = "#" + std::to_string(rankNum) + " " + rk.name;
            fonts.semibold.draw(canvas, line, cell.x + 10, fonts.semibold.centeredY(cell.y, cell.h, 14), 14,
                                rk.isPlayer ? kGold : kTextPrimary);
            const std::string ptsTxt = engine_.isCupMode()
                                           ? (std::to_string(rk.cupPoints) + " pts")
                                           : (rk.finished ? formatClock(rk.finishTimeSec) : "Em pista");
            const int pw = fonts.regular.measure(ptsTxt, 12);
            fonts.regular.draw(canvas, ptsTxt, cell.x + cell.w - pw - 8,
                               fonts.regular.centeredY(cell.y, cell.h, 12), 12, kTextDim);
        }

        const int btnY = box.y + box.h - 86;
        const int btnGap = 18;
        const int btnW = (barW - btnGap * 2) / 3;
        std::string btn0 = "Nova Corrida [X]";
        if (engine_.isCupMode()) {
            if (!engine_.isCupComplete()) {
                btn0 = "Proxima Corrida (" + std::to_string(engine_.cupRaceIndex() + 2) + "/4) [X]";
            } else {
                btn0 = "Novo Campeonato [X]";
            }
        }
        const std::array<std::string, 3> btnLabels = {{
            ui::formatPromptText(btn0),
            ui::formatPromptText("Garagem [Triangulo]"),
            ui::formatPromptText("Menu Inicial [O]")
        }};
        for (int i = 0; i < 3; ++i) {
            ui::Rect btn{barX + i * (btnW + btnGap), btnY, btnW, 54};
            const bool sel = (podiumFocusBtn_ == i);
            const ui::Color accent = (i == 0) ? kEmerald : ((i == 1) ? kCyanNeon : kGold);
            canvas.fillRect(btn, sel ? ui::withAlpha(accent, 64) : ui::rgba(15, 23, 42, 230), 12);
            canvas.strokeRect(btn, sel ? accent : kBorderMuted, sel ? 2 : 1, 12);
            const int tw = fonts.bold.measure(btnLabels[static_cast<size_t>(i)], 17);
            fonts.bold.draw(canvas, btnLabels[static_cast<size_t>(i)], btn.x + (btn.w - tw) / 2,
                            fonts.bold.centeredY(btn.y, btn.h, 17), 17, kTextPrimary);
        }

        // Curtain reveal fade-out during 0.45..1.0
        if (tTrans < 1.0f) {
            const float rem = 1.0f - (tTrans - 0.45f) / 0.55f;
            canvas.fillRect(box, ui::rgba(8, 12, 22, static_cast<uint8_t>(std::lround(rem * 255.0f))), 16);
        }
    }
    canvas.strokeRect(box, playerWon ? kGoldBorder : kBorderMuted, 2, 16);
}

void KartUi::renderGarageModal(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box) const {
    canvas.fillRect(box, kScrim, 16);
    const ui::Rect modal = garageModalRect(box);
    canvas.fillRect(modal, ui::rgba(13, 21, 35, 250), 20);
    canvas.strokeRect(modal, kCyanNeon, 2, 20);

    fonts.bold.draw(canvas, "Garagem PSBox Kart — Personalizacao", modal.x + 28, modal.y + 22, 24, kTextPrimary);
    fonts.regular.draw(canvas, "Escolha 1 ou 2 canais de cor e combine o uniforme do seu piloto",
                       modal.x + 28, modal.y + 52, 14, kTextDim);

    const int leftPaneX = modal.x + 28;
    const int leftPaneW = 288;
    ui::Rect previewCard{leftPaneX, modal.y + 92, leftPaneW, 314};
    canvas.fillRect(previewCard, ui::rgba(22, 32, 52, 240), 16);
    canvas.strokeRect(previewCard, kBorderMuted, 1, 16);

    canvas.fillCircle(static_cast<float>(previewCard.x + previewCard.w / 2),
                      static_cast<float>(previewCard.y + 220), 86.0f,
                      ui::withAlpha(playerKartStyle_.primaryColor, 34));
    canvas.fillRect({previewCard.x + 64, previewCard.y + 234, 160, 22}, ui::rgba(0, 0, 0, 118), 11);

    const auto& garageDirs = screen_ == KartScreen::MainMenu ? menuGarageDirs_ : cachedKartDirs_[0];
    const ui::Image& prevImg = garageDirs[static_cast<size_t>(garagePreviewDir_ & 7)];
    if (prevImg.w > 0 && prevImg.h > 0) {
        const int pSz = 240;
        LoftRenderer::drawScaledSubImage(canvas, prevImg, {0, 0, prevImg.w, prevImg.h},
                                         {previewCard.x + (previewCard.w - pSz) / 2, previewCard.y + 38, pSz, pSz}, 255);
    }

    static constexpr std::array<const char*, 8> kDirNames = {{
        "Traseira (N)", "3/4 Traseira Dir (NE)", "Lateral Dir (E)", "3/4 Frente Dir (SE)",
        "Frente (S)", "3/4 Frente Esq (SW)", "Lateral Esq (W)", "3/4 Traseira Esq (NW)"
    }};
    const char* angleTxt = kDirNames[static_cast<size_t>(garagePreviewDir_ & 7)];
    const int aw = fonts.semibold.measure(angleTxt, 13);
    fonts.semibold.draw(canvas, angleTxt, previewCard.x + (previewCard.w - aw) / 2, previewCard.y + 284, 13, kTextSecondary);

    ui::Rect rotL{leftPaneX + 24, modal.y + 422, 108, 40};
    ui::Rect rotR{leftPaneX + leftPaneW - 132, modal.y + 422, 108, 40};
    canvas.fillRect(rotL, ui::rgba(255, 255, 255, 18), 10);
    canvas.strokeRect(rotL, kBorderMuted, 1, 10);
    const std::string rotLTxt = ui::formatPromptText("< Girar [L1]");
    const int rlW = fonts.semibold.measure(rotLTxt, 13);
    fonts.semibold.draw(canvas, rotLTxt, rotL.x + (rotL.w - rlW) / 2,
                        fonts.semibold.centeredY(rotL.y, rotL.h, 13), 13, kTextSecondary);
    canvas.fillRect(rotR, ui::rgba(255, 255, 255, 18), 10);
    canvas.strokeRect(rotR, kBorderMuted, 1, 10);
    const std::string rotRTxt = ui::formatPromptText("Girar [R1] >");
    const int rrW = fonts.semibold.measure(rotRTxt, 13);
    fonts.semibold.draw(canvas, rotRTxt, rotR.x + (rotR.w - rrW) / 2,
                        fonts.semibold.centeredY(rotR.y, rotR.h, 13), 13, kTextSecondary);

    const std::string closeHint = ui::formatPromptText("[O] Voltar");
    const int closeW = fonts.semibold.measure(closeHint, 14);
    fonts.semibold.draw(canvas, closeHint, leftPaneX + (leftPaneW - closeW) / 2,
                        fonts.semibold.centeredY(modal.y + 474, 50, 14), 14, kTextDim);

    const int rx = modal.x + 344;
    const int rw = modal.w - 372;

    ui::Rect modeBtn{rx, modal.y + 92, rw, 44};
    const bool f0 = (garageFocusRow_ == 0);
    canvas.fillRect(modeBtn, f0 ? ui::rgba(56, 189, 248, 42) : ui::rgba(255, 255, 255, 14), 10);
    canvas.strokeRect(modeBtn, f0 ? kCyanNeon : kBorderMuted, f0 ? 2 : 1, 10);
    const char* modeLbl = playerKartStyle_.twoChannel ? "Pintura:  2 Canais (Carroceria + Faixa)"
                                                      : "Pintura:  1 Canal (Cor Unica)";
    fonts.semibold.draw(canvas, modeLbl, modeBtn.x + 16, fonts.semibold.centeredY(modeBtn.y, modeBtn.h, 16), 16, kTextPrimary);

    const bool f1 = (garageFocusRow_ == 1);
    const int pIdx = findNearestSwatchIndex(playerKartStyle_.primaryColor);
    const std::string lbl1 = std::string("Cor Principal (Carroceria): ") + kKartPaletteSwatches[static_cast<size_t>(pIdx)].name;
    fonts.semibold.draw(canvas, lbl1, rx, modal.y + 150, 14, f1 ? kCyanNeon : kTextSecondary);
    const int swSize = 36, swGap = 10;
    for (int i = 0; i < static_cast<int>(kKartPaletteSwatches.size()); ++i) {
        ui::Rect sw{rx + (i % 6) * (swSize + swGap), modal.y + 174 + (i / 6) * (swSize + 8), swSize, swSize};
        const bool active = (i == pIdx);
        canvas.fillRect(sw, kKartPaletteSwatches[static_cast<size_t>(i)].color, 8);
        canvas.strokeRect(sw, active ? (f1 ? kGold : kTextPrimary) : ui::rgba(255, 255, 255, 55), active ? 3 : 1, 8);
    }

    const bool f2 = (garageFocusRow_ == 2);
    const int sIdx = findNearestSwatchIndex(playerKartStyle_.secondaryColor);
    const std::string lbl2 = playerKartStyle_.twoChannel
                                 ? (std::string("Cor Secundaria (Faixa & Detalhes): ") +
                                    kKartPaletteSwatches[static_cast<size_t>(sIdx)].name)
                                 : "Cor Secundaria: bloqueada (Modo 1 Canal ativo)";
    fonts.semibold.draw(canvas, lbl2, rx, modal.y + 274, 14,
                        !playerKartStyle_.twoChannel ? kTextDim : (f2 ? kCyanNeon : kTextSecondary));
    for (int i = 0; i < static_cast<int>(kKartPaletteSwatches.size()); ++i) {
        ui::Rect sw{rx + (i % 6) * (swSize + swGap), modal.y + 298 + (i / 6) * (swSize + 8), swSize, swSize};
        const bool active = playerKartStyle_.twoChannel && (i == sIdx);
        const ui::Color fillCol = playerKartStyle_.twoChannel
                                      ? kKartPaletteSwatches[static_cast<size_t>(i)].color
                                      : ui::withAlpha(kKartPaletteSwatches[static_cast<size_t>(i)].color, 55);
        canvas.fillRect(sw, fillCol, 8);
        canvas.strokeRect(sw, active ? (f2 ? kGold : kTextPrimary) : ui::rgba(255, 255, 255, 45), active ? 3 : 1, 8);
    }

    ui::Rect suitBtn{rx, modal.y + 408, rw, 44};
    const bool f3 = (garageFocusRow_ == 3);
    canvas.fillRect(suitBtn, f3 ? ui::rgba(56, 189, 248, 42) : ui::rgba(255, 255, 255, 14), 10);
    canvas.strokeRect(suitBtn, f3 ? kCyanNeon : kBorderMuted, f3 ? 2 : 1, 10);
    const char* suitLbl = playerKartStyle_.matchDriverSuit
                              ? "Piloto:  Uniforme combinando com o Kart"
                              : "Piloto:  Roupa original do Loft";
    fonts.semibold.draw(canvas, suitLbl, suitBtn.x + 16, fonts.semibold.centeredY(suitBtn.y, suitBtn.h, 16), 16, kTextPrimary);

    ui::Rect doneBtn{rx, modal.y + 474, rw, 50};
    const bool f4 = (garageFocusRow_ == 4);
    canvas.fillRect(doneBtn, f4 ? ui::rgba(16, 185, 129, 72) : ui::rgba(16, 185, 129, 32), 12);
    canvas.strokeRect(doneBtn, f4 ? kEmerald : kEmeraldBorder, f4 ? 2 : 1, 12);
    const std::string okTxt = ui::formatPromptText("Aplicar e Voltar [X]");
    const int okW = fonts.bold.measure(okTxt, 17);
    fonts.bold.draw(canvas, okTxt, doneBtn.x + (doneBtn.w - okW) / 2,
                    fonts.bold.centeredY(doneBtn.y, doneBtn.h, 17), 17, kTextPrimary);
}

void KartUi::render(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const {
    if (!started_) return;

    const int cw = canvas.width();
    const int ch = canvas.height();
    const ui::Rect box = kartViewportRect(cw, ch);

    canvas.fillRect({0, 0, cw, ch}, kScrim);
    canvas.fillRect({box.x + 4, box.y + 8, box.w, box.h}, ui::rgba(0, 0, 0, 150), 16);

    if (screen_ == KartScreen::MainMenu) {
        renderMainMenu(canvas, fonts, box, nowSeconds);
        if (playerKartStyle_.retroShader && !garageOpen_) applyRetroCrtShader(canvas, box);
        if (garageOpen_) renderGarageModal(canvas, fonts, box);
        return;
    }

    if (screen_ == KartScreen::RaceStandings || (engine_.isFinished() && screen_ != KartScreen::Podium)) {
        renderRaceStandingsScene(canvas, fonts, box, nowSeconds);
        if (playerKartStyle_.retroShader && !garageOpen_) applyRetroCrtShader(canvas, box);
        if (garageOpen_) renderGarageModal(canvas, fonts, box);
        return;
    }

    if (screen_ == KartScreen::Podium) {
        renderPodiumScene(canvas, fonts, box, nowSeconds);
        if (playerKartStyle_.retroShader && !garageOpen_) applyRetroCrtShader(canvas, box);
        if (garageOpen_) renderGarageModal(canvas, fonts, box);
        return;
    }

    // Active Full-Screen Mode-7 Viewport (Track Intro Flyover -> Smooth Lock-In -> Race!)
    const KartState& player = engine_.playerKart();
    const float raceCamTheta = camHeadingInit_ ? camHeading_ : player.heading;
    const float raceFwdX = std::cos(raceCamTheta);
    const float raceFwdY = std::sin(raceCamTheta);
    const float camBack = kCamBackDist + ((player.boostTimer > 0.0f) ? 6.0f : 0.0f);
    const float raceCamX = player.x - raceFwdX * camBack;
    const float raceCamY = player.y - raceFwdY * camBack;

    float camX = raceCamX;
    float camY = raceCamY;
    float camTheta = raceCamTheta;
    float camH = kCamHeight;
    float focal = kFocalLen;

    if (engine_.isIntro()) {
        // Phase 1 (0.00..0.65): High scenic aerial flyover gliding over the track landmarks & 8-racer grid!
        // Phase 2 (0.65..1.00): Smooth cubic ease-in-out swoop locking seamlessly behind the player's kart!
        const float p = engine_.introProgress();
        const float flyFrac = std::clamp(p / 0.65f, 0.0f, 1.0f);
        const float flyT = std::fmod(1.0f + 0.16f - 0.175f * flyFrac, 1.0f);
        const float flyLat = std::sin(flyFrac * kPi) * 44.0f;
        float fx = 0.0f, fy = 0.0f, fh = 0.0f;
        engine_.track().worldPosAt(flyT, flyLat, fx, fy, fh);
        // Aim smoothly down the track / toward the starting grid
        const float flyHeading = KartEngine::wrapAnglePi(fh + std::sin(flyFrac * kPi) * 0.22f);
        const float flyHeight = 128.0f - 32.0f * flyFrac;
        const float flyFocal = 166.0f + 9.0f * flyFrac;

        if (p < 0.65f) {
            camX = fx;
            camY = fy;
            camTheta = flyHeading;
            camH = flyHeight;
            focal = flyFocal;
        } else {
            const float rawLock = std::clamp((p - 0.65f) / 0.35f, 0.0f, 1.0f);
            const float lockT = rawLock * rawLock * (3.0f - 2.0f * rawLock); // smoothstep!
            camX = fx + (raceCamX - fx) * lockT;
            camY = fy + (raceCamY - fy) * lockT;
            camTheta = KartEngine::wrapAnglePi(flyHeading + KartEngine::wrapAnglePi(raceCamTheta - flyHeading) * lockT);
            camH = flyHeight + (kCamHeight - flyHeight) * lockT;
            focal = flyFocal + (kFocalLen - flyFocal) * lockT;
        }
    }

    renderRaceWorld(canvas, fonts, box, nowSeconds, camX, camY, camTheta, camH, focal);

    // 4b. Nitro Speed Lines along screen edges during NitroBoost!
    if (engine_.isRacing() && player.nitroTimer > 0.0f) {
        KartClipGuard vpClip(canvas, box);
        for (int s = 0; s < 14; ++s) {
            const bool leftSide = ((s & 1) == 0);
            const float phase = std::fmod(nowSeconds * 10.5f + static_cast<float>(s) * 0.27f, 1.0f);
            const float yFrac = 0.14f + 0.72f * (static_cast<float>(s / 2) / 6.0f);
            const float yPos = static_cast<float>(box.y) + yFrac * static_cast<float>(box.h);
            const float len = 90.0f + 120.0f * phase;
            const float xOuter = leftSide ? static_cast<float>(box.x) : static_cast<float>(box.x + box.w);
            const float xInner = leftSide ? (xOuter + len) : (xOuter - len);
            const uint8_t al = static_cast<uint8_t>(std::lround((1.0f - phase) * 165.0f));
            canvas.line(xOuter, yPos, xInner, yPos + (yFrac - 0.5f) * 30.0f, 3.5f,
                        ((s % 3) == 0) ? ui::rgba(250, 204, 21, al) : ui::rgba(56, 189, 248, al));
        }
    }

    // 4c. Rear-View Proximity Warning Indicators along bottom edge for close tailgating rivals & rear shells!
    if (engine_.isRacing()) {
        const float pFwdX = std::cos(player.heading);
        const float pFwdY = std::sin(player.heading);
        const float pRightX = -pFwdY;
        const float pRightY = pFwdX;

        // Approaching rivals just beyond the visible 32u rear edge (30..105u behind!)
        for (int i = 1; i < engine_.numRacers(); ++i) {
            const KartState& rk = engine_.kart(i);
            const float dx = rk.x - player.x;
            const float dy = rk.y - player.y;
            const float fwdD = dx * pFwdX + dy * pFwdY; // negative = behind player
            if (fwdD < -30.0f && fwdD > -105.0f) {
                const float latD = dx * pRightX + dy * pRightY;
                if (std::fabs(latD) < 88.0f) {
                    const float normLat = std::clamp(latD / 88.0f, -0.78f, 0.78f);
                    const int wx = box.x + box.w / 2 + static_cast<int>(std::lround(normLat * static_cast<float>(box.w) * 0.36f));
                    const int wy = box.y + box.h - 26;
                    const float urgency = std::clamp((-fwdD - 30.0f) / 75.0f, 0.0f, 1.0f);
                    const std::string tag = "v #" + std::to_string(rk.place);
                    const int tw = fonts.bold.measure(tag, 13) + 18;
                    ui::Rect warn{wx - tw / 2, wy - 14, tw, 26};
                    canvas.fillRect(warn, ui::rgba(10, 15, 25, static_cast<uint8_t>(225 - urgency * 60.0f)), 13);
                    canvas.strokeRect(warn, rk.kartColor, 2, 13);
                    fonts.bold.draw(canvas, tag, warn.x + 9, fonts.bold.centeredY(warn.y, warn.h, 13), 13, kTextPrimary);
                }
            }
        }
        // Incoming Green Shell from behind!
        for (const auto& s : engine_.shells()) {
            const float dx = s.x - player.x;
            const float dy = s.y - player.y;
            const float fwdD = dx * pFwdX + dy * pFwdY;
            if (fwdD < -18.0f && fwdD > -150.0f) {
                const float latD = dx * pRightX + dy * pRightY;
                if (std::fabs(latD) < 72.0f) {
                    const float normLat = std::clamp(latD / 72.0f, -0.78f, 0.78f);
                    const int wx = box.x + box.w / 2 + static_cast<int>(std::lround(normLat * static_cast<float>(box.w) * 0.36f));
                    const int wy = box.y + box.h - 58;
                    const bool blink = (static_cast<int>(nowSeconds * 12.0f) & 1) == 0;
                    ui::Rect warn{wx - 58, wy - 14, 116, 28};
                    canvas.fillRect(warn, blink ? ui::rgba(239, 68, 68, 225) : ui::rgba(249, 115, 22, 225), 14);
                    canvas.strokeRect(warn, kTextPrimary, 2, 14);
                    const int tw = fonts.bold.measure("! CASCO !", 13);
                    fonts.bold.draw(canvas, "! CASCO !", warn.x + (warn.w - tw) / 2,
                                    fonts.bold.centeredY(warn.y, warn.h, 13), 13, kTextPrimary);
                }
            }
        }
    }

    // 5. Track Presentation Card (Intro Flyover) OR SNES Racing HUD Panels!
    if (engine_.isIntro()) {
        const float p = engine_.introProgress();
        const float fadeOut = (p > 0.82f) ? std::clamp(1.0f - (p - 0.82f) / 0.18f, 0.0f, 1.0f) : 1.0f;
        const uint8_t cardA = static_cast<uint8_t>(std::lround(fadeOut * 232.0f));
        const uint8_t txtA  = static_cast<uint8_t>(std::lround(fadeOut * 255.0f));
        if (cardA > 12) {
            ui::Rect card{box.x + 56, box.y + box.h - 216, 660, 162};
            canvas.fillRect(card, ui::rgba(10, 15, 28, cardA), 20);
            canvas.strokeRect(card, ui::withAlpha(engine_.track().theme.accentColor, cardA), 2, 20);

            const std::string cupTag = engine_.isCupMode()
                                           ? ("COPA PSBOX  •  PISTA " + std::to_string(engine_.cupRaceIndex() + 1) + "/4  •  " +
                                              difficultyLabel(engine_.difficulty()))
                                           : (std::string("APRESENTACAO DA PISTA  •  ") + difficultyLabel(engine_.difficulty()));
            fonts.bold.draw(canvas, cupTag, card.x + 26, card.y + 18, 14,
                            ui::withAlpha(engine_.track().theme.accentColor, txtA));
            fonts.bold.draw(canvas, engine_.track().name, card.x + 26, card.y + 42, 42,
                            ui::withAlpha(kTextPrimary, txtA));
            const std::string detail = engine_.track().subtitle + "  •  " + std::to_string(engine_.totalLaps()) +
                                       (engine_.totalLaps() == 1 ? " volta" : " voltas") + "  •  8 pilotos";
            fonts.semibold.draw(canvas, detail, card.x + 26, card.y + 102, 16,
                                ui::withAlpha(kTextSecondary, txtA));

            // Progress line + Skip hint
            const std::string skipTxt = ui::formatPromptText("[X] Pular Intro");
            const int skipW = std::max(154, fonts.semibold.measure(skipTxt, 13) + 34);
            ui::Rect skipPill{card.x + card.w - skipW - 22, card.y + 18, skipW, 28};
            canvas.fillRect(skipPill, ui::rgba(255, 255, 255, static_cast<uint8_t>(fadeOut * 24.0f)), 14);
            const int stw = fonts.semibold.measure(skipTxt, 13);
            fonts.semibold.draw(canvas, skipTxt, skipPill.x + (skipPill.w - stw) / 2,
                                fonts.semibold.centeredY(skipPill.y, skipPill.h, 13), 13,
                                ui::withAlpha(kTextSecondary, txtA));
        }
    } else {
        // 5a. Top-Left Rank, Lap, Clock & Track/Cup Name
        {
            ui::Rect rankCard{box.x + 28, box.y + 24, 304, 132};
            canvas.fillRect(rankCard, ui::rgba(10, 15, 25, 212), 14);
            canvas.strokeRect(rankCard, kBorderMuted, 1, 14);

            const ui::Color rankCol = (player.place == 1) ? kGold
                                      : (player.place == 2) ? kSilver
                                      : (player.place == 3) ? ui::rgba(251, 146, 60)
                                                            : kTextDim;
            const std::string rankTxt = std::to_string(player.place) + "o / " + std::to_string(engine_.numRacers());
            fonts.bold.draw(canvas, rankTxt, rankCard.x + 16, rankCard.y + 8, 34, rankCol);

            // Active Difficulty Class pill (50cc / 100cc / 150cc)
            const char* diffLbl = difficultyLabel(engine_.difficulty());
            const ui::Color diffCol = (engine_.difficulty() == KartDifficulty::Cc50)  ? kEmerald
                                    : (engine_.difficulty() == KartDifficulty::Cc150) ? kPinkNeon
                                                                                      : kGold;
            const int dw = fonts.bold.measure(diffLbl, 13) + 18;
            ui::Rect dPill{rankCard.x + rankCard.w - dw - 14, rankCard.y + 14, dw, 24};
            canvas.fillRect(dPill, ui::withAlpha(diffCol, 38), 12);
            canvas.strokeRect(dPill, diffCol, 1, 12);
            fonts.bold.draw(canvas, diffLbl, dPill.x + 9, fonts.bold.centeredY(dPill.y, dPill.h, 13), 13, diffCol);

            const int displayLap = std::min(engine_.totalLaps(), player.completedLaps + 1);
            const std::string lapTxt = "Volta " + std::to_string(displayLap) + " / " + std::to_string(engine_.totalLaps()) +
                                       "  •  " + formatClock(engine_.raceElapsedSec());
            fonts.semibold.draw(canvas, lapTxt, rankCard.x + 16, rankCard.y + 52, 16, kTextPrimary);

            const std::string trkTxt = engine_.isCupMode()
                                           ? ("Copa " + std::to_string(engine_.cupRaceIndex() + 1) + "/4 • " + engine_.track().name)
                                           : engine_.track().name;
            fonts.semibold.draw(canvas, trkTxt, rankCard.x + 16, rankCard.y + 78, 14, engine_.track().theme.accentColor);
            if (engine_.isCupMode()) {
                fonts.regular.draw(canvas, "Pontos Copa: " + std::to_string(player.cupPoints) + " pts",
                                   rankCard.x + 16, rankCard.y + 102, 13, kTextDim);
            }
        }

        // 5b. Top-Center 4-Item Roulette Slot (Banana, Casco, Nitro Boost & Protective Shield!)
        {
            ui::Rect itemBox{box.x + (box.w - 138) / 2, box.y + 24, 138, 122};
            const bool hasItem = (player.heldItem != KartItem::None);
            canvas.fillRect(itemBox, ui::rgba(10, 15, 25, 218), 14);
            canvas.strokeRect(itemBox, hasItem ? kGoldBorder : kBorderMuted, hasItem ? 2 : 1, 14);

            const int iw = fonts.semibold.measure("ITEM", 12);
            fonts.semibold.draw(canvas, "ITEM", itemBox.x + (itemBox.w - iw) / 2, itemBox.y + 8, 12, kTextDim);

            KartItem shown = player.heldItem;
            if (hasItem && rouletteTimer_ > 0.0f) {
                static constexpr std::array<KartItem, 4> kSpin = {{
                    KartItem::Banana, KartItem::ForwardShell, KartItem::NitroBoost, KartItem::Shield
                }};
                shown = kSpin[static_cast<size_t>(static_cast<int>(rouletteTimer_ * 18.0f) & 3)];
            }
            const int icx = itemBox.x + itemBox.w / 2;
            const int icy = itemBox.y + 60;
            if (shown == KartItem::Banana) {
                drawItemSpriteCentered(canvas, "kart_item_banana", icx, icy, 56, kGold);
                const std::string lbl = ui::formatPromptText("Banana [R1]");
                const int lw = fonts.semibold.measure(lbl, 13);
                fonts.semibold.draw(canvas, lbl, itemBox.x + (itemBox.w - lw) / 2, itemBox.y + 96, 13, kGold);
            } else if (shown == KartItem::ForwardShell) {
                drawItemSpriteCentered(canvas, "kart_item_shell", icx, icy, 56, kEmerald);
                const std::string lbl = ui::formatPromptText("Casco [R1]");
                const int lw = fonts.semibold.measure(lbl, 13);
                fonts.semibold.draw(canvas, lbl, itemBox.x + (itemBox.w - lw) / 2, itemBox.y + 96, 13, kEmerald);
            } else if (shown == KartItem::NitroBoost) {
                drawNitroIcon(canvas, icx, icy, 52);
                const std::string lbl = ui::formatPromptText("Nitro [R1]");
                const int lw = fonts.semibold.measure(lbl, 13);
                fonts.semibold.draw(canvas, lbl, itemBox.x + (itemBox.w - lw) / 2, itemBox.y + 96, 13, kCyanNeon);
            } else if (shown == KartItem::Shield) {
                drawShieldIcon(canvas, icx, icy, 52);
                const std::string lbl = ui::formatPromptText("Escudo [R1]");
                const int lw = fonts.semibold.measure(lbl, 13);
                fonts.semibold.draw(canvas, lbl, itemBox.x + (itemBox.w - lw) / 2, itemBox.y + 96, 13, kEmerald);
            } else {
                const int vw = fonts.regular.measure("Vazio", 14);
                fonts.regular.draw(canvas, "Vazio", itemBox.x + (itemBox.w - vw) / 2, itemBox.y + 56, 14, kTextDim);
            }
        }

        // 5c. Top-Right Dynamic Auto-Fitting Spline Minimap
        {
            ui::Rect mapCard{box.x + box.w - 208, box.y + 24, 180, 180};
            canvas.fillRect(mapCard, ui::rgba(10, 15, 25, 212), 16);
            canvas.strokeRect(mapCard, kBorderMuted, 1, 16);

            const float mcx = static_cast<float>(mapCard.x + mapCard.w / 2);
            const float mcy = static_cast<float>(mapCard.y + mapCard.h / 2);
            const auto& sp = engine_.track().spine;
            float maxExtent = 600.0f;
            for (const auto& s : sp) {
                maxExtent = std::max(maxExtent, std::max(std::fabs(s.x), std::fabs(s.y)));
            }
            const float mapScale = 68.0f / (maxExtent + 100.0f);
            const int sn = static_cast<int>(sp.size());
            const int step = std::max(1, sn / 72);
            for (int i = 0; i < sn; i += step) {
                const auto& a = sp[static_cast<size_t>(i)];
                const auto& b = sp[static_cast<size_t>((i + step) % sn)];
                canvas.line(mcx + a.x * mapScale, mcy + a.y * mapScale,
                            mcx + b.x * mapScale, mcy + b.y * mapScale,
                            8.0f, ui::rgba(71, 85, 105, 200));
            }
            for (int i = 0; i < sn; i += step) {
                const auto& a = sp[static_cast<size_t>(i)];
                const auto& b = sp[static_cast<size_t>((i + step) % sn)];
                canvas.line(mcx + a.x * mapScale, mcy + a.y * mapScale,
                            mcx + b.x * mapScale, mcy + b.y * mapScale,
                            1.4f, ui::rgba(226, 232, 240, 130));
            }
            if (!sp.empty()) {
                const auto& f0 = sp.front();
                canvas.line(mcx + (f0.x - f0.nx * 74.0f) * mapScale, mcy + (f0.y - f0.ny * 74.0f) * mapScale,
                            mcx + (f0.x + f0.nx * 74.0f) * mapScale, mcy + (f0.y + f0.ny * 74.0f) * mapScale,
                            3.0f, kTextPrimary);
            }

            for (const auto& ob : engine_.track().obstacles) {
                canvas.fillCircle(mcx + ob.x * mapScale, mcy + ob.y * mapScale, 2.0f, ui::rgba(249, 115, 22, 220));
            }
            for (const auto& b : engine_.bananas()) {
                canvas.fillCircle(mcx + b.x * mapScale, mcy + b.y * mapScale, 2.2f, kGold);
            }
            for (const auto& s : engine_.shells()) {
                canvas.fillCircle(mcx + s.x * mapScale, mcy + s.y * mapScale, 2.8f, kEmerald);
            }
            for (int i = engine_.numRacers() - 1; i >= 0; --i) {
                const auto& k = engine_.kart(i);
                const float kx = mcx + k.x * mapScale;
                const float ky = mcy + k.y * mapScale;
                if (k.isPlayer) {
                    canvas.fillCircle(kx, ky, 5.8f, kTextPrimary);
                    canvas.fillCircle(kx, ky, 4.0f, k.kartColor);
                } else {
                    canvas.fillCircle(kx, ky, 3.4f, k.kartColor);
                }
            }
        }

        // 5d. Bottom-Right Speedometer + Nitro / Turbo / Shield / 3-Tier Drift Badge
        {
            ui::Rect spdCard{box.x + box.w - 374, box.y + box.h - 122, 346, 98};
            canvas.fillRect(spdCard, ui::rgba(10, 15, 25, 212), 14);
            const ui::Color borderCol = (player.nitroTimer > 0.0f) ? kGold
                                      : (player.boostTimer > 0.0f) ? kCyanNeon
                                      : player.shieldActive        ? kEmerald
                                                                   : kBorderMuted;
            canvas.strokeRect(spdCard, borderCol,
                              (player.boostTimer > 0.0f || player.shieldActive) ? 2 : 1, 14);

            const int kmh = static_cast<int>(std::lround(std::fabs(player.speed) * 0.65f));
            const std::string spdTxt = std::to_string(kmh) + " km/h";
            const ui::Color spdCol = (player.nitroTimer > 0.0f) ? kGold
                                   : (player.boostTimer > 0.0f) ? kCyanNeon
                                   : player.offRoad             ? ui::rgba(251, 146, 60)
                                                                : kTextPrimary;
            fonts.bold.draw(canvas, spdTxt, spdCard.x + 18, spdCard.y + 14, 30, spdCol);

            if (player.nitroTimer > 0.0f) {
                ui::Rect b{spdCard.x + spdCard.w - 104, spdCard.y + 16, 88, 28};
                canvas.fillRect(b, ui::rgba(250, 204, 21, 64), 8);
                canvas.strokeRect(b, kGold, 1, 8);
                const int tw = fonts.bold.measure("NITRO!", 14);
                fonts.bold.draw(canvas, "NITRO!", b.x + (b.w - tw) / 2, fonts.bold.centeredY(b.y, b.h, 14), 14, kGold);
            } else if (player.boostTimer > 0.0f) {
                ui::Rect b{spdCard.x + spdCard.w - 104, spdCard.y + 16, 88, 28};
                canvas.fillRect(b, ui::rgba(56, 189, 248, 56), 8);
                canvas.strokeRect(b, kCyanNeon, 1, 8);
                const int tw = fonts.bold.measure("TURBO!", 14);
                fonts.bold.draw(canvas, "TURBO!", b.x + (b.w - tw) / 2, fonts.bold.centeredY(b.y, b.h, 14), 14, kCyanNeon);
            } else if (player.drifting) {
                const bool ultraReady = (player.driftChargeSec >= 2.05f);
                const bool superReady = (player.driftChargeSec >= 1.25f);
                const bool miniReady  = (player.driftChargeSec >= 0.55f);
                const ui::Color dCol = ultraReady ? kPurpleNeon : (superReady ? ui::rgba(251, 146, 60) : (miniReady ? kCyanNeon : kGold));
                const char* dLbl = ultraReady ? "ULTRA!" : (superReady ? "SUPER!" : "DRIFT");
                ui::Rect b{spdCard.x + spdCard.w - 94, spdCard.y + 16, 78, 28};
                canvas.fillRect(b, ui::withAlpha(dCol, 48), 8);
                canvas.strokeRect(b, dCol, 1, 8);
                const int tw = fonts.bold.measure(dLbl, 14);
                fonts.bold.draw(canvas, dLbl, b.x + (b.w - tw) / 2, fonts.bold.centeredY(b.y, b.h, 14), 14, dCol);
            } else if (player.shieldActive) {
                ui::Rect b{spdCard.x + spdCard.w - 104, spdCard.y + 16, 88, 28};
                canvas.fillRect(b, ui::rgba(16, 185, 129, 52), 8);
                canvas.strokeRect(b, kEmerald, 1, 8);
                const int tw = fonts.bold.measure("ESCUDO", 13);
                fonts.bold.draw(canvas, "ESCUDO", b.x + (b.w - tw) / 2, fonts.bold.centeredY(b.y, b.h, 13), 13, kEmerald);
            } else if (player.speed < -1.0f) {
                ui::Rect reBadge{spdCard.x + spdCard.w - 64, spdCard.y + 16, 48, 28};
                canvas.fillRect(reBadge, ui::rgba(239, 68, 68, 56), 8);
                canvas.strokeRect(reBadge, kDanger, 1, 8);
                fonts.bold.draw(canvas, "RE", reBadge.x + 12, fonts.bold.centeredY(reBadge.y, reBadge.h, 15), 15, kDanger);
            } else if (player.offRoad) {
                fonts.semibold.draw(canvas, "FORA DA PISTA", spdCard.x + spdCard.w - 126, spdCard.y + 22, 12, ui::rgba(251, 146, 60));
            }

            const char* ctrlLine = ui::g_keyboardHints.load()
                                       ? "W Acelerar • S Frear • Shift Drift • Esc Pausa"
                                       : (ui::g_glyphStyle.load() == ui::GlyphStyle::Xbox
                                              ? "RT/A Acelerar • LT/X Frear • LB Drift • Menu Pausa"
                                              : "R2/× Acelerar • L2/□ Frear • L1 Drift • Options Pausa");
            fonts.regular.draw(canvas, ctrlLine, spdCard.x + 18, spdCard.y + 62, 12, kTextDim);
        }

        // 5e. Countdown / GO! / Rocket Start / Shield Block / Spinout / Wrong-Way Banners
        if (engine_.isCountdown()) {
            const int num = engine_.countdownNumber();
            const std::string cnt = std::to_string(num);
            ui::Rect badge{box.x + box.w / 2 - 110, box.y + box.h / 2 - 126, 220, 134};
            canvas.fillRect(badge, ui::rgba(10, 15, 25, 228), 22);
            canvas.strokeRect(badge, (num == 1) ? kEmeraldBorder : kGoldBorder, 2, 22);
            const int nw = fonts.bold.measure(cnt, 68);
            fonts.bold.draw(canvas, cnt, badge.x + (badge.w - nw) / 2, badge.y + 14, 68, (num == 1) ? kEmerald : kGold);
            const char* sub = (num == 1) ? "ACELERE PARA TURBO!" : "PREPARE-SE!";
            const int sw = fonts.semibold.measure(sub, 13);
            fonts.semibold.draw(canvas, sub, badge.x + (badge.w - sw) / 2, badge.y + 98, 13, kTextSecondary);
        } else if (goBannerTimer_ > 0.0f) {
            const bool rocket = (player.boostTimer > 0.0f);
            const char* goTxt = rocket ? "LARGADA TURBO!" : "GO!";
            const int gw = fonts.bold.measure(goTxt, 28);
            const int bw = std::max(210, gw + 48);
            ui::Rect badge{box.x + (box.w - bw) / 2, box.y + 162, bw, 56};
            canvas.fillRect(badge, rocket ? ui::rgba(56, 189, 248, 230) : ui::rgba(16, 185, 129, 224), 28);
            canvas.strokeRect(badge, kTextPrimary, 2, 28);
            fonts.bold.draw(canvas, goTxt, badge.x + (badge.w - gw) / 2,
                            fonts.bold.centeredY(badge.y, badge.h, 28), 28, ui::rgba(15, 23, 42));
        }

        if (engine_.isRacing() && player.shieldBreakFlash > 0.0f) {
            ui::Rect ok{box.x + box.w / 2 - 135, box.y + 162, 270, 42};
            canvas.fillRect(ok, ui::rgba(16, 185, 129, 218), 21);
            const int ww = fonts.bold.measure("ESCUDO PROTEGEU!", 17);
            fonts.bold.draw(canvas, "ESCUDO PROTEGEU!", ok.x + (ok.w - ww) / 2,
                            fonts.bold.centeredY(ok.y, ok.h, 17), 17, ui::rgba(15, 23, 42));
        } else if (engine_.isRacing() && player.spinTimer > 0.0f) {
            ui::Rect warn{box.x + box.w / 2 - 110, box.y + 162, 220, 42};
            canvas.fillRect(warn, ui::rgba(239, 68, 68, 215), 21);
            const int ww = fonts.bold.measure("RODOU!", 18);
            fonts.bold.draw(canvas, "RODOU!", warn.x + (warn.w - ww) / 2,
                            fonts.bold.centeredY(warn.y, warn.h, 18), 18, kTextPrimary);
        } else if (engine_.isRacing() && player.wrongWay) {
            ui::Rect warn{box.x + box.w / 2 - 120, box.y + 162, 240, 42};
            canvas.fillRect(warn, ui::rgba(239, 68, 68, 220), 21);
            const int ww = fonts.bold.measure("CONTRA-MAO!", 18);
            fonts.bold.draw(canvas, "CONTRA-MAO!", warn.x + (warn.w - ww) / 2,
                            fonts.bold.centeredY(warn.y, warn.h, 18), 18, kTextPrimary);
        }
    }

    // Optional Retro CRT Scanline + Phosphor Vignette Shader (applied cleanly before Pause/Garage modals!)
    if (playerKartStyle_.retroShader) {
        applyRetroCrtShader(canvas, box);
    }

    // 6. Pause Modal (includes live Retro CRT Shader ON/OFF toggle!)
    if (paused_ && !garageOpen_) {
        canvas.fillRect(box, kScrim);
        const ui::Rect modal = pauseModalRect(box);
        canvas.fillRect(modal, ui::rgba(15, 23, 42, 246), 18);
        canvas.strokeRect(modal, kPinkNeon, 2, 18);
        fonts.bold.draw(canvas, "PSBox Kart — Pausado", modal.x + 28, modal.y + 24, 24, kTextPrimary);

        const std::string crtItem = playerKartStyle_.retroShader
                                        ? "Shader Retro CRT:  LIGADO"
                                        : "Shader Retro CRT:  DESLIGADO";
        const std::array<std::string, 6> kPauseItems = {{
            "Continuar Corrida",
            crtItem,
            "Personalizar Kart (Garagem)",
            "Reiniciar Corrida",
            "Menu Inicial do Kart",
            "Sair ao Loft"
        }};
        for (int i = 0; i < 6; ++i) {
            ui::Rect row{modal.x + 28, modal.y + 82 + i * 74, modal.w - 56, 58};
            const bool sel = (pauseFocusBtn_ == i);
            const ui::Color hiCol = (i == 1) ? kCyanNeon : kPinkNeon;
            canvas.fillRect(row, sel ? ui::withAlpha(hiCol, 52) : ui::rgba(255, 255, 255, 16), 12);
            canvas.strokeRect(row, sel ? hiCol : kBorderMuted, sel ? 2 : 1, 12);
            fonts.semibold.draw(canvas, kPauseItems[static_cast<size_t>(i)], row.x + 20,
                                fonts.semibold.centeredY(row.y, row.h, 18), 18,
                                sel ? kTextPrimary : kTextSecondary);
        }
        const char* pauseHint = ui::g_keyboardHints.load()
                                    ? "[↑↓] Navegar • [Enter] Confirmar • [Esc] Continuar"
                                    : (ui::g_glyphStyle.load() == ui::GlyphStyle::Xbox
                                           ? "[D-pad] Navegar • [A] Confirmar • [B] Continuar"
                                           : "[D-pad] Navegar • [×] Confirmar • [○] Continuar");
        const int phw = fonts.semibold.measure(pauseHint, 13);
        fonts.semibold.draw(canvas, pauseHint, modal.x + (modal.w - phw) / 2, modal.y + 532, 13, kTextDim);
    }

    // 7. Garage Modal
    if (garageOpen_) {
        renderGarageModal(canvas, fonts, box);
    }
}

} // namespace xc::loft::kart
