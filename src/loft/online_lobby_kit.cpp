// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/online_lobby_kit.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <mutex>

#include "platform/platform.h"
#include "ui/image_cache.h"
#include "util/fs.h"

namespace xc::loft::online {
namespace {

constexpr ui::Color kColEmerald    = ui::rgba(52, 211, 153);
constexpr ui::Color kColEmeraldBg  = ui::rgba(6, 62, 49, 224);
constexpr ui::Color kColGold       = ui::rgba(234, 188, 84);
constexpr ui::Color kColGoldWarm   = ui::rgba(253, 241, 200);
constexpr ui::Color kColGoldBorder = ui::rgba(216, 173, 78, 155);
constexpr ui::Color kColDanger     = ui::rgba(239, 68, 68);
constexpr ui::Color kColFocusBd    = ui::rgba(56, 189, 248);
constexpr ui::Color kColMutedBd    = ui::rgba(71, 85, 105, 185);
constexpr ui::Color kColTextPri    = ui::rgba(248, 250, 252);
constexpr ui::Color kColTextSec    = ui::rgba(176, 190, 212);

bool ptInside(int px, int py, const ui::Rect& r) {
    return px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h;
}

void drawEmbossedCentered(ui::Canvas& canvas,
                          const ui::Font& font,
                          const std::string& text,
                          const ui::Rect& box,
                          int px,
                          ui::Color fg,
                          int leftInset = 0) {
    const int availW = std::max(10, box.w - 20 - leftInset);
    const int tw = std::min(availW, font.measure(text, px));
    const int tx = box.x + leftInset + std::max(10, (box.w - leftInset - tw) / 2);
    const int ty = font.centeredY(box.y, box.h, px);
    font.drawTruncated(canvas, text, tx, ty + 2, px, availW, ui::rgba(3, 8, 18, 220));
    font.drawTruncated(canvas, text, tx, ty, px, availW, fg);
}

void drawKitButton(ui::Canvas& canvas,
                   const ui::Fonts& fonts,
                   const ui::Rect& r,
                   const char* label,
                   bool focused,
                   ui::Color accent,
                   bool disabled,
                   int fontSize) {
    const ui::Color bg = disabled
                             ? ui::rgba(16, 24, 40, 150)
                             : (focused ? ui::withAlpha(accent, 70) : ui::rgba(14, 24, 44, 236));
    const ui::Color bd = disabled ? ui::rgba(71, 85, 105, 110) : (focused ? kColGoldWarm : ui::withAlpha(accent, 150));
    const ui::Color fg = disabled ? ui::rgba(100, 116, 139) : (focused ? kColGoldWarm : ui::rgba(232, 238, 248));
    canvas.fillRect(r, bg, 10);
    canvas.strokeRect(r, bd, focused ? 2 : 1, 10);
    drawEmbossedCentered(canvas, fonts.bold, label, r, fontSize, fg);
}

void drawStarNeedle4(ui::Canvas& canvas, float cx, float cy, float outerR, float rotRad, ui::Color col) {
    for (int i = 0; i < 4; ++i) {
        const float a = rotRad + static_cast<float>(i) * 1.5707963f;
        const float ex = cx + std::cos(a) * outerR;
        const float ey = cy + std::sin(a) * outerR;
        canvas.line(cx, cy, ex, ey, 2.2f, col);
    }
    canvas.fillCircle(cx, cy, 2.6f, ui::rgba(255, 250, 228, 240));
}

void drawWrappedTwoLines(ui::Canvas& canvas,
                         const ui::Font& font,
                         const std::string& text,
                         int x,
                         int y,
                         int px,
                         int maxW,
                         int lineGap,
                         ui::Color col) {
    if (font.measure(text, px) <= maxW) {
        font.draw(canvas, text, x, y, px, col);
        return;
    }
    size_t splitPos = std::string::npos;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nextSpace = text.find(' ', pos);
        std::string prefix = text.substr(0, nextSpace == std::string::npos ? text.size() : nextSpace);
        if (font.measure(prefix, px) <= maxW) {
            splitPos = nextSpace;
            if (nextSpace == std::string::npos) break;
            pos = nextSpace + 1;
        } else {
            break;
        }
    }
    if (splitPos == std::string::npos) {
        font.drawTruncated(canvas, text, x, y, px, maxW, col);
        return;
    }
    font.drawTruncated(canvas, text.substr(0, splitPos), x, y, px, maxW, col);
    font.drawTruncated(canvas, text.substr(splitPos + 1), x, y + lineGap, px, maxW, col);
}

} // namespace

const ui::Image* loadOnlineUiArt(OnlineArtId id) {
    static constexpr const char* kFiles[static_cast<size_t>(OnlineArtId::Count)] = {
        "bg_astrolabe_cloth.jpg",
        "duelist_banner.png",
        "panel_side_dock.jpg",
        "panel_modal_ready.jpg",
        "panel_modal_pin.jpg",
        "plaque_hero_idle.png",
        "plaque_hero_cancel.png",
        "plaque_hero_locked.png",
        "plaque_tab_idle.png",
        "plaque_tab_sec.png",
        "plaque_tab_locked.png",
        "plaque_dock_sec.png",
        "plaque_modal_idle.png",
        "plaque_modal_cancel.png",
        "plaque_back_sec.png",
        "insignia_casual_168.png",
        "insignia_casual_96.png",
        "insignia_ranked_168.png",
        "icon_room_key_48.png",
        "icon_room_key_32.png",
        "icon_loft_lantern_24.png",
        "icon_gold_coin_22.png",
        "icon_gold_coin_18.png",
        "icon_season_lock_20.png"
    };
    struct Slot {
        bool attempted = false;
        ui::Image img;
    };
    static std::mutex mu;
    static std::array<Slot, static_cast<size_t>(OnlineArtId::Count)> cache;
    const size_t idx = static_cast<size_t>(id);
    if (idx >= cache.size()) return nullptr;
    std::lock_guard<std::mutex> lock(mu);
    auto& slot = cache[idx];
    if (!slot.attempted) {
        slot.attempted = true;
        std::string bytes;
        if (fs::readFile(platform::assetDir() + "/loft/tcg/online/" + kFiles[idx], bytes)) {
            ui::decodeImage(bytes, slot.img);
        }
    }
    return (slot.img.w > 0 && slot.img.h > 0) ? &slot.img : nullptr;
}

void renderAstrolabeStage(ui::Canvas& canvas,
                          float nowSec,
                          int cx,
                          int cy,
                          AstrolabeStageMode mode) {
    const bool searching = (mode == AstrolabeStageMode::Searching);
    const bool ranked = (mode == AstrolabeStageMode::Ranked);
    const float fcx = static_cast<float>(cx);
    const float fcy = static_cast<float>(cy);
    const float speedMul = searching ? 2.55f : 0.62f;

    const ui::Color ringBase = searching
                                   ? ui::rgba(72, 235, 204, 108)
                                   : (ranked ? ui::rgba(234, 185, 88, 92) : ui::rgba(218, 174, 84, 78));
    const ui::Color ringGlow = searching
                                   ? ui::rgba(82, 242, 214, 215)
                                   : (ranked ? ui::rgba(248, 206, 108, 175) : ui::rgba(244, 206, 116, 155));

    // Soft layered radial starlight aura behind the central banner
    for (int r = 340; r >= 140; r -= 50) {
        const uint8_t a = searching ? static_cast<uint8_t>(14) : static_cast<uint8_t>(9);
        const ui::Color glowCol = searching ? ui::rgba(28, 178, 166, a) : ui::rgba(214, 168, 72, a);
        canvas.fillCircle(fcx, fcy, static_cast<float>(r), glowCol);
    }

    // Outer Astrolabe Brass Degree Ring (R = 314)
    constexpr float kOuterR = 314.0f;
    canvas.strokeCircle(fcx, fcy, kOuterR, 1.8f, ringBase);

    const float baseRot = nowSec * 0.18f * speedMul;
    for (int i = 0; i < 36; ++i) {
        const float a = baseRot + static_cast<float>(i) * (6.2831853f / 36.0f);
        const float innerR = (i % 3 == 0) ? 297.0f : 305.0f;
        const ui::Color tc = (i % 9 == 0) ? ringGlow : ringBase;
        const float thick = (i % 3 == 0) ? 2.0f : 1.1f;
        canvas.line(fcx + std::cos(a) * innerR, fcy + std::sin(a) * innerR,
                    fcx + std::cos(a) * kOuterR, fcy + std::sin(a) * kOuterR,
                    thick, tc);
    }

    // Counter-Rotating Inner Celestial Ring (R = 266) + Sweeping Comet Arcs
    constexpr float kInnerR = 266.0f;
    canvas.strokeCircle(fcx, fcy, kInnerR, 1.4f, ringBase);

    const float sweep = searching ? 1.22f : 0.78f;
    for (int k = 0; k < 2; ++k) {
        const float startA = -nowSec * 0.54f * speedMul + static_cast<float>(k) * 3.1415926f;
        canvas.strokeArc(fcx, fcy, kInnerR, searching ? 3.6f : 2.3f, startA, sweep, ringGlow, true);
        const float headA = startA + sweep;
        const float hx = fcx + std::cos(headA) * kInnerR;
        const float hy = fcy + std::sin(headA) * kInnerR;
        drawStarNeedle4(canvas, hx, hy, searching ? 9.5f : 6.8f, nowSec * 1.4f, ringGlow);
    }

    // Drifting Warm Starlight Lantern Motes across the stage
    for (int i = 0; i < 24; ++i) {
        const float seedX = static_cast<float>((i * 83 + 47) % 1840 + 40);
        const float baseSpd = (14.0f + static_cast<float>(i % 5) * 6.0f) * (searching ? 1.85f : 1.0f);
        const float rawY = static_cast<float>((i * 139) % 1040) - nowSec * baseSpd;
        float my = std::fmod(rawY, 1040.0f);
        if (my < 0.0f) my += 1040.0f;
        my += 20.0f;
        const float tw = 0.5f + 0.5f * std::sin(nowSec * 2.2f + static_cast<float>(i) * 0.7f);
        const uint8_t ma = static_cast<uint8_t>(45 + tw * 120.0f);
        const ui::Color mc = searching ? ui::rgba(134, 247, 224, ma) : ui::rgba(250, 220, 138, ma);
        canvas.fillCircle(seedX, my, 1.5f + static_cast<float>(i % 3) * 0.8f, mc);
    }
}

namespace {

struct PlaqueCacheKey {
    uint8_t id;
    int w;
    int h;
    bool operator<(const PlaqueCacheKey& o) const {
        if (id != o.id) return id < o.id;
        if (w != o.w) return w < o.w;
        return h < o.h;
    }
};

std::mutex gPlaqueCacheMtx;
std::map<PlaqueCacheKey, ui::Image> gPlaqueCache;

// Cached 9-slice / bilinear plaque resizer so sculpted TCG plaques render at ANY button size (never flat fallback!)
const ui::Image* getScaledPlaqueArt(OnlineArtId plaqueArt, int targetW, int targetH) {
    const ui::Image* src = loadOnlineUiArt(plaqueArt);
    if (!src || src->w <= 0 || src->h <= 0 || targetW <= 0 || targetH <= 0) return nullptr;
    if (src->w == targetW && src->h == targetH) return src;

    std::lock_guard<std::mutex> lk(gPlaqueCacheMtx);
    const PlaqueCacheKey key{static_cast<uint8_t>(plaqueArt), targetW, targetH};
    if (auto it = gPlaqueCache.find(key); it != gPlaqueCache.end()) return &it->second;

    // 9-slice horizontal (preserve ornate beveled left/right caps proportionally) + vertical bilinear
    ui::Image out;
    out.w = targetW;
    out.h = targetH;
    out.px.resize(static_cast<size_t>(targetW) * static_cast<size_t>(targetH));

    const int srcCap = std::min(src->w / 4, 42);
    const float syScale = static_cast<float>(targetH) / static_cast<float>(src->h);
    const int dstCap = std::min(targetW / 3, std::max(8, static_cast<int>(srcCap * syScale)));

    auto sampleSrc = [&](float sx, float sy) -> uint32_t {
        const float cx = std::clamp(sx, 0.0f, static_cast<float>(src->w - 1));
        const float cy = std::clamp(sy, 0.0f, static_cast<float>(src->h - 1));
        const int x0 = static_cast<int>(cx);
        const int y0 = static_cast<int>(cy);
        const int x1 = std::min(x0 + 1, src->w - 1);
        const int y1 = std::min(y0 + 1, src->h - 1);
        const float fx = cx - static_cast<float>(x0);
        const float fy = cy - static_cast<float>(y0);
        const uint32_t c00 = src->px[static_cast<size_t>(y0) * src->w + x0];
        const uint32_t c10 = src->px[static_cast<size_t>(y0) * src->w + x1];
        const uint32_t c01 = src->px[static_cast<size_t>(y1) * src->w + x0];
        const uint32_t c11 = src->px[static_cast<size_t>(y1) * src->w + x1];
        auto lerpCh = [&](int shift) -> uint32_t {
            const float a = static_cast<float>((c00 >> shift) & 0xFFu);
            const float b = static_cast<float>((c10 >> shift) & 0xFFu);
            const float c = static_cast<float>((c01 >> shift) & 0xFFu);
            const float d = static_cast<float>((c11 >> shift) & 0xFFu);
            const float top = a + (b - a) * fx;
            const float bot = c + (d - c) * fx;
            return static_cast<uint32_t>(std::clamp(top + (bot - top) * fy + 0.5f, 0.0f, 255.0f));
        };
        return (lerpCh(24) << 24) | (lerpCh(16) << 16) | (lerpCh(8) << 8) | lerpCh(0);
    };

    const int dstMidW = std::max(1, targetW - 2 * dstCap);
    const int srcMidW = std::max(1, src->w - 2 * srcCap);
    for (int y = 0; y < targetH; ++y) {
        const float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(src->h) / static_cast<float>(targetH) - 0.5f;
        uint32_t* dstRow = out.px.data() + static_cast<size_t>(y) * targetW;
        for (int x = 0; x < targetW; ++x) {
            float sx = 0.0f;
            if (x < dstCap) {
                sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(srcCap) / static_cast<float>(dstCap) - 0.5f;
            } else if (x >= targetW - dstCap) {
                const int rx = x - (targetW - dstCap);
                sx = static_cast<float>(src->w - srcCap) +
                     (static_cast<float>(rx) + 0.5f) * static_cast<float>(srcCap) / static_cast<float>(dstCap) - 0.5f;
            } else {
                sx = static_cast<float>(srcCap) +
                     (static_cast<float>(x - dstCap) + 0.5f) * static_cast<float>(srcMidW) / static_cast<float>(dstMidW) - 0.5f;
            }
            dstRow[x] = sampleSrc(sx, sy);
        }
    }
    if (gPlaqueCache.size() > 160) gPlaqueCache.clear();
    auto [it, _] = gPlaqueCache.emplace(key, std::move(out));
    return &it->second;
}

std::string formatGoldDots(int value) {
    const bool neg = value < 0;
    std::string raw = std::to_string(neg ? -value : value);
    std::string out;
    int cnt = 0;
    for (int i = static_cast<int>(raw.size()) - 1; i >= 0; --i) {
        if (cnt > 0 && cnt % 3 == 0) out.push_back('.');
        out.push_back(raw[static_cast<size_t>(i)]);
        ++cnt;
    }
    if (neg) out.push_back('-');
    std::reverse(out.begin(), out.end());
    return out;
}

} // namespace

void releaseOnlineUiArtCaches() {
    std::lock_guard<std::mutex> lk(gPlaqueCacheMtx);
    gPlaqueCache.clear();
}

void drawOnlinePlaqueButton(ui::Canvas& canvas,
                            const ui::Fonts& fonts,
                            const ui::Rect& rect,
                            OnlineArtId plaqueArt,
                            const std::string& label,
                            bool focused,
                            ui::Color fallbackAccent,
                            bool disabled,
                            int fontSize,
                            float nowSec,
                            bool shimmer,
                            const ui::Image* leadingIcon) {
    if (const auto* img = getScaledPlaqueArt(plaqueArt, rect.w, rect.h)) {
        if (focused && !disabled) {
            const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.6f);
            const uint8_t outerA = static_cast<uint8_t>(110 + pulse * 95.0f);
            // Unmistakable golden outer aura + crisp bright focus frame
            canvas.strokeRect({rect.x - 4, rect.y - 4, rect.w + 8, rect.h + 8},
                              ui::rgba(253, 224, 71, outerA), 3, 12);
            canvas.strokeRect({rect.x - 2, rect.y - 2, rect.w + 4, rect.h + 4},
                              ui::rgba(255, 248, 196, 255), 2, 11);
        }
        canvas.drawImage(*img, rect.x, rect.y, disabled ? 148 : 255);
        if (focused && !disabled) {
            // Subtle warm inner highlight wash so focused button visibly illuminates
            canvas.fillRect({rect.x + 6, rect.y + 4, std::max(4, rect.w - 12), std::max(4, rect.h - 8)},
                            ui::rgba(255, 245, 190, 42), 8);
        }
        if (shimmer && !disabled) {
            const float phase = std::fmod(nowSec * 0.34f, 1.0f);
            if (phase < 0.62f) {
                const float t = phase / 0.62f;
                const int sw = std::max(36, rect.w / 5);
                const int sx = rect.x + 26 + static_cast<int>((rect.w - 52 - sw) * t);
                const ui::Rect clipBox{rect.x + 28, rect.y + 10, std::max(4, rect.w - 56), std::max(4, rect.h - 20)};
                const ui::Rect prevClip = canvas.clip();
                canvas.setClip(clipBox);
                canvas.gradientH({sx, clipBox.y, sw / 2, clipBox.h},
                                 ui::rgba(255, 248, 210, 0),
                                 ui::rgba(255, 248, 210, focused ? 72 : 46));
                canvas.gradientH({sx + sw / 2, clipBox.y, sw / 2, clipBox.h},
                                 ui::rgba(255, 248, 210, focused ? 72 : 46),
                                 ui::rgba(255, 248, 210, 0));
                canvas.setClip(prevClip);
            }
        }
    } else {
        drawKitButton(canvas, fonts, rect, label.c_str(), focused, fallbackAccent, disabled, fontSize);
        return;
    }

    const ui::Color fg = disabled
                             ? ui::rgba(218, 198, 152, 185)
                             : (focused ? ui::rgba(255, 255, 242) : kColGoldWarm);
    if (leadingIcon && leadingIcon->w > 0) {
        const int gap = 8;
        const int availW = std::max(10, rect.w - 32 - leadingIcon->w - gap);
        const int tw = std::min(availW, fonts.bold.measure(label, fontSize));
        const int totalW = leadingIcon->w + gap + tw;
        const int sx = rect.x + std::max(12, (rect.w - totalW) / 2);
        canvas.drawImage(*leadingIcon, sx, rect.y + (rect.h - leadingIcon->h) / 2, disabled ? 190 : 255);
        const int ty = fonts.bold.centeredY(rect.y, rect.h, fontSize);
        fonts.bold.drawTruncated(canvas, label, sx + leadingIcon->w + gap, ty + 2, fontSize, availW, ui::rgba(3, 8, 18, 225));
        fonts.bold.drawTruncated(canvas, label, sx + leadingIcon->w + gap, ty, fontSize, availW, fg);
    } else {
        drawEmbossedCentered(canvas, fonts.bold, label, rect, fontSize, fg);
    }
}

int measurePsBoxGoldCounter(const ui::Fonts& fonts, int goldAmount, bool compact) {
    const int coinDia = compact ? 32 : 30;
    const int px = compact ? 28 : 26;
    const std::string numStr = formatGoldDots(goldAmount);
    const std::string lblStr = "PSBox Gold";
    return coinDia + 10 + fonts.bold.measure(numStr, px) + 8 + fonts.semibold.measure(lblStr, px);
}

int drawPsBoxGoldCounter(ui::Canvas& canvas,
                         const ui::Fonts& fonts,
                         int rightX,
                         int barH,
                         int goldAmount,
                         bool compact) {
    const int coinDia = compact ? 32 : 30;
    const int coinR = coinDia / 2;
    const int px = compact ? 28 : 26;
    const std::string numStr = formatGoldDots(goldAmount);
    const std::string lblStr = "PSBox Gold";
    const int numW = fonts.bold.measure(numStr, px);
    const int lblW = fonts.semibold.measure(lblStr, px);
    const int totalW = coinDia + 10 + numW + 8 + lblW;
    const int leftX = rightX - totalW;

    // 1. Sculpted gold coin emblem (open, high-contrast, no cramping capsule)
    const float cx = static_cast<float>(leftX + coinR);
    const float cy = static_cast<float>(barH) * 0.5f;
    const float r = static_cast<float>(coinR);
    canvas.fillCircle(cx + 1.0f, cy + 2.0f, r, ui::rgba(0, 0, 0, 150));
    canvas.fillCircle(cx, cy, r, ui::rgba(250, 204, 21));
    canvas.fillCircle(cx, cy, r - 2.5f, ui::rgba(217, 146, 18));
    canvas.strokeCircle(cx, cy, r - 3.5f, 1.5f, ui::rgba(254, 240, 138, 220));
    const int gPx = compact ? 19 : 17;
    const int gW = fonts.bold.measure("G", gPx);
    const int gX = static_cast<int>(std::lround(cx)) - gW / 2;
    const int gY = fonts.bold.centeredY(0, barH, gPx);
    fonts.bold.draw(canvas, "G", gX + 1, gY + 1, gPx, ui::rgba(110, 62, 6, 220));
    fonts.bold.draw(canvas, "G", gX, gY, gPx, ui::rgba(255, 250, 220));

    // 2. Unified balance number & "PSBox Gold" label at the exact same font size and vertical alignment
    const int numX = leftX + coinDia + 10;
    const int textY = fonts.bold.centeredY(0, barH, px);
    fonts.bold.draw(canvas, numStr, numX + 1, textY + 2, px, ui::rgba(0, 0, 0, 180));
    fonts.bold.draw(canvas, numStr, numX, textY, px, ui::rgba(255, 248, 220));

    const int lblX = numX + numW + 8;
    fonts.semibold.draw(canvas, lblStr, lblX + 1, textY + 2, px, ui::rgba(0, 0, 0, 175));
    fonts.semibold.draw(canvas, lblStr, lblX, textY, px, ui::rgba(242, 200, 96));

    return leftX;
}

void RoomPinPad::setCode(std::string_view raw) {
    std::string cleaned;
    cleaned.reserve(6);
    bool allDigits = true;
    for (char ch : raw) {
        unsigned char uc = static_cast<unsigned char>(ch);
        if (uc >= 'a' && uc <= 'z') uc = static_cast<unsigned char>(uc - 'a' + 'A');
        if ((uc >= 'A' && uc <= 'Z') || (uc >= '0' && uc <= '9')) {
            if (uc < '0' || uc > '9') allDigits = false;
            cleaned.push_back(static_cast<char>(uc));
            if (cleaned.size() == 6) break;
        }
    }
    if (cleaned.empty()) {
        code = "0000";
    } else if (allDigits && cleaned.size() <= 4) {
        while (cleaned.size() < 4) cleaned.push_back('0');
        code = std::move(cleaned);
    } else if (cleaned.size() == 4) {
        code = std::move(cleaned);
    } else {
        while (cleaned.size() < 6) cleaned.push_back('A');
        code = std::move(cleaned);
    }
    cursor = std::clamp(cursor, 0, static_cast<int>(code.size()) - 1);
}

void RoomPinPad::openNumpad(int initialSlot) {
    if (code.size() != 4) {
        code = "0000";
    }
    cursor = std::clamp(initialSlot, 0, 3);
    numpadFocus = 0;
    editing = true;
}

void RoomPinPad::requestCopy(const std::string& pin, const std::function<void(const std::string&)>& cb) {
    if (pin.empty()) return;
    pendingClipboard = pin;
    if (cb) cb(pin);
}

bool RoomPinPad::consumePendingClipboard(std::string& out) {
    if (pendingClipboard.empty()) return false;
    out = std::move(pendingClipboard);
    pendingClipboard.clear();
    return true;
}

ui::Rect RoomPinPad::codeSlotRect(int baseX, int baseY, int slot, int totalSlots) {
    if (totalSlots <= 4) {
        const int clamped = std::clamp(slot, 0, 3);
        return {baseX + clamped * 62, baseY, 54, 64};
    }
    const int clamped = std::clamp(slot, 0, 5);
    return {baseX + clamped * 40, baseY + 4, 36, 56};
}

ui::Rect RoomPinPad::numpadKeyRect(const ui::Rect& panel, int keyIdx) {
    const int k = std::clamp(keyIdx, 0, 11);
    const int col = k % 3;
    const int row = k / 3;
    return {panel.x + 16 + col * 118, panel.y + 52 + row * 68, 108, 58};
}

ui::Rect RoomPinPad::modalRect(int screenW, int screenH) {
    return {screenW / 2 - 450, screenH / 2 - 250, 900, 500};
}

ui::Rect RoomPinPad::modalCloseRect(int screenW, int screenH) {
    const ui::Rect m = modalRect(screenW, screenH);
    return {m.x + m.w - 64 - 172, m.y + 44, 172, 46};
}

ui::Rect RoomPinPad::modalHostBtnRect(int screenW, int screenH) {
    const ui::Rect m = modalRect(screenW, screenH);
    return {m.x + 64 + 18, m.y + 122 + 190, 284, 50};
}

ui::Rect RoomPinPad::modalStreamerBtnRect(int screenW, int screenH) {
    const ui::Rect m = modalRect(screenW, screenH);
    return {m.x + 64 + 18, m.y + 122 + 252, 136, 40};
}

ui::Rect RoomPinPad::modalCopyBtnRect(int screenW, int screenH) {
    const ui::Rect m = modalRect(screenW, screenH);
    return {m.x + 64 + 166, m.y + 122 + 252, 136, 40};
}

ui::Rect RoomPinPad::modalJoinBtnRect(int screenW, int screenH) {
    const ui::Rect m = modalRect(screenW, screenH);
    return {m.x + 400 + 16, m.y + 122 + 236, 240, 50};
}

ui::Rect RoomPinPad::modalPinSlotRect(int slot, int totalSlots, int screenW, int screenH) {
    const ui::Rect m = modalRect(screenW, screenH);
    return codeSlotRect(m.x + 400 + 16, m.y + 122 + 114, slot, totalSlots);
}

ui::Rect RoomPinPad::modalNumpadPanelRect(int screenW, int screenH) {
    const ui::Rect m = modalRect(screenW, screenH);
    return {m.x + 400 + 270, m.y + 122 + 40, 150, 246};
}

ui::Rect RoomPinPad::modalNumpadKeyRect(int keyIdx, int screenW, int screenH) {
    const ui::Rect np = modalNumpadPanelRect(screenW, screenH);
    const int k = std::clamp(keyIdx, 0, 11);
    const int col = k % 3;
    const int row = k / 3;
    return {np.x + col * 52, np.y + row * 63, 46, 55};
}

PinPadAction RoomPinPad::pressKey(int keyIdx) {
    if (code.size() != 4) {
        code = "0000";
        cursor = 0;
    }
    if (keyIdx == 9) {
        cursor = std::clamp(cursor - 1, 0, 3);
        code[static_cast<size_t>(cursor)] = '0';
        return PinPadAction::Consumed;
    }
    if (keyIdx == 11) {
        editing = false;
        return PinPadAction::Confirmed;
    }
    const char digit = (keyIdx == 10) ? '0' : static_cast<char>('1' + std::clamp(keyIdx, 0, 8));
    const int cur = std::clamp(cursor, 0, 3);
    code[static_cast<size_t>(cur)] = digit;
    if (cur < 3) {
        cursor = cur + 1;
    } else {
        numpadFocus = 11; // Auto-highlight OK after 4th digit for < 2.5s controller PIN entry
    }
    return PinPadAction::Consumed;
}

PinPadAction RoomPinPad::handleNumpadInput(const ui::NavInput& nav) {
    if (!editing) return PinPadAction::None;
    if (nav.back || nav.esc) {
        editing = false;
        return PinPadAction::Closed;
    }
    if (nav.left) {
        numpadFocus = (numpadFocus / 3) * 3 + ((numpadFocus % 3 + 2) % 3);
        return PinPadAction::Consumed;
    }
    if (nav.right) {
        numpadFocus = (numpadFocus / 3) * 3 + ((numpadFocus % 3 + 1) % 3);
        return PinPadAction::Consumed;
    }
    if (nav.up) {
        numpadFocus = (numpadFocus + 9) % 12;
        return PinPadAction::Consumed;
    }
    if (nav.down) {
        numpadFocus = (numpadFocus + 3) % 12;
        return PinPadAction::Consumed;
    }
    if (nav.triangle) {
        editing = false;
        return PinPadAction::Confirmed;
    }
    if (nav.square) {
        return pressKey(9);
    }
    if (nav.accept) {
        return pressKey(numpadFocus);
    }
    return PinPadAction::Consumed;
}

PinPadAction RoomPinPad::handleNumpadPointer(int x, int y, const ui::Rect& panel) {
    if (!editing) return PinPadAction::None;
    for (int k = 0; k < 12; ++k) {
        if (ptInside(x, y, numpadKeyRect(panel, k))) {
            numpadFocus = k;
            return pressKey(k);
        }
    }
    if (!ptInside(x, y, panel)) {
        editing = false;
        return PinPadAction::Closed;
    }
    return PinPadAction::Consumed;
}

PinPadAction RoomPinPad::handleModalNumpadClick(int x, int y, int screenW, int screenH) {
    for (int k = 0; k < 12; ++k) {
        if (ptInside(x, y, modalNumpadKeyRect(k, screenW, screenH))) {
            numpadFocus = k;
            return pressKey(k);
        }
    }
    return PinPadAction::None;
}

void RoomPinPad::renderPinSlots(ui::Canvas& canvas,
                                const ui::Fonts& fonts,
                                int baseX,
                                int baseY,
                                bool slotsFocused) const {
    const int totalSlots = static_cast<int>(code.size());
    for (int s = 0; s < totalSlots; ++s) {
        const ui::Rect sr = codeSlotRect(baseX, baseY, s, totalSlots);
        const bool slotFocused = (slotsFocused && cursor == s);
        const std::string chStr(1, code[static_cast<size_t>(s)]);
        canvas.fillRect(sr, slotFocused ? ui::rgba(19, 41, 75, 248) : ui::rgba(6, 12, 26, 238), 10);
        canvas.strokeRect(sr,
                          slotFocused ? kColGoldWarm : (slotsFocused ? kColGold : kColGoldBorder),
                          slotFocused ? 2 : 1, 10);
        const int fsz = (totalSlots <= 4) ? 28 : 22;
        fonts.bold.draw(canvas, chStr,
                        sr.x + (sr.w - fonts.bold.measure(chStr, fsz)) / 2,
                        fonts.bold.centeredY(sr.y, sr.h, fsz),
                        fsz, slotFocused ? kColGoldWarm : kColTextPri);
    }
}

void RoomPinPad::renderNumpadPopover(ui::Canvas& canvas,
                                     const ui::Fonts& fonts,
                                     const ui::Rect& panel,
                                     const char* title) const {
    if (!editing) return;
    canvas.fillRect({panel.x + 6, panel.y + 8, panel.w, panel.h}, ui::rgba(0, 0, 0, 185), 16);
    canvas.fillRect(panel, ui::rgba(12, 20, 36, 252), 16);
    canvas.strokeRect(panel, kColGold, 2, 16);
    fonts.bold.drawTruncated(canvas, title, panel.x + 18, panel.y + 14, 15, panel.w - 36, kColGold);
    static constexpr const char* kPadLabels[12] = {
        "1", "2", "3",
        "4", "5", "6",
        "7", "8", "9",
        "DEL", "0", "OK"
    };
    for (int k = 0; k < 12; ++k) {
        const ui::Rect kr = numpadKeyRect(panel, k);
        const ui::Color accent = (k == 11) ? kColEmerald : ((k == 9) ? kColDanger : kColGold);
        drawKitButton(canvas, fonts, kr, kPadLabels[k], numpadFocus == k, accent, false, (k == 9 || k == 11) ? 18 : 22);
    }
}

void RoomPinPad::renderWaitingPinBanner(ui::Canvas& canvas,
                                        const ui::Fonts& fonts,
                                        const ui::Rect& banner,
                                        const std::string& activePin,
                                        const char* titleText,
                                        const char* hintVisible,
                                        const char* hintHidden) const {
    canvas.fillRect(banner, ui::rgba(10, 28, 44, 242), 12);
    canvas.strokeRect(banner, kColGold, 2, 12);
    const std::string rawPin = activePin.empty() ? std::string("----") : activePin;
    const std::string dispCode = hiddenForStream ? std::string("• • • •") : rawPin;
    fonts.semibold.draw(canvas, titleText, banner.x + 18, banner.y + 10, 13, kColTextSec);
    fonts.regular.drawTruncated(canvas,
                                hiddenForStream ? hintHidden : hintVisible,
                                banner.x + 18, banner.y + 34, 13, banner.w - 200, kColEmerald);
    const int cw = fonts.bold.measure(dispCode, 30);
    fonts.bold.draw(canvas, dispCode, banner.x + banner.w - cw - 24,
                    fonts.bold.centeredY(banner.y, banner.h, 30), 30, kColGold);
}

void RoomPinPad::renderPrivateRoomModal(ui::Canvas& canvas,
                                        const ui::Fonts& fonts,
                                        float nowSec,
                                        const PrivateRoomModalLabels& labels,
                                        bool waitingRoom,
                                        const std::string& activeRoomPin,
                                        int modalFocusBtn,
                                        int modalHoverBtn,
                                        int screenW,
                                        int screenH) const {
    const ui::Rect m = modalRect(screenW, screenH);
    canvas.fillRect({m.x + 8, m.y + 14, m.w, m.h}, ui::rgba(0, 0, 0, 190), 16);

    if (const auto* frame = loadOnlineUiArt(OnlineArtId::PanelModalPin); frame && frame->w == m.w && frame->h == m.h) {
        canvas.drawImage(*frame, m.x, m.y, 255, 10);
    } else {
        canvas.fillRect(m, ui::rgba(10, 20, 40, 252), 16);
        canvas.strokeRect(m, kColGold, 2, 16);
    }

    // Header
    if (const auto* keyIco = loadOnlineUiArt(OnlineArtId::IconRoomKey32)) {
        canvas.drawImage(*keyIco, m.x + 68, m.y + 50);
    }
    fonts.bold.drawTruncated(canvas, labels.eyebrow, m.x + 112, m.y + 44, 13, 460, kColGold);
    fonts.bold.drawTruncated(canvas, labels.title, m.x + 112, m.y + 64, 23, 490, kColGoldWarm);

    const ui::Rect closeR = modalCloseRect(screenW, screenH);
    drawOnlinePlaqueButton(canvas, fonts, closeR, OnlineArtId::PlaqueBackSec, labels.closeBtn,
                           modalFocusBtn == 4 || modalHoverBtn == 4, kColGold, false, 14, nowSec);

    canvas.fillRect({m.x + 64, m.y + 104, m.w - 128, 1}, ui::rgba(216, 173, 78, 88));

    // Left Chamber: 1. Hospedar Sala
    const ui::Rect hostBox{m.x + 64, m.y + 122, 320, 312};
    canvas.fillRect(hostBox, ui::rgba(7, 15, 32, 214), 12);
    canvas.strokeRect(hostBox, (modalFocusBtn == 1) ? kColGold : kColGoldBorder, (modalFocusBtn == 1) ? 2 : 1, 12);
    fonts.bold.drawTruncated(canvas, labels.hostTitle, hostBox.x + 18, hostBox.y + 16, 15, hostBox.w - 36, kColGoldWarm);
    drawWrappedTwoLines(canvas, fonts.regular, labels.hostDesc, hostBox.x + 18, hostBox.y + 42, 13, hostBox.w - 36, 18, kColTextSec);

    const ui::Rect pinDisplay{hostBox.x + 18, hostBox.y + 92, hostBox.w - 36, 84};
    canvas.fillRect(pinDisplay, ui::rgba(4, 9, 20, 240), 10);
    canvas.strokeRect(pinDisplay, waitingRoom ? kColGold : ui::rgba(216, 173, 78, 105), 1, 10);
    const int hdrW = fonts.semibold.measure(labels.hostPinHeader, 12);
    fonts.semibold.draw(canvas, labels.hostPinHeader, pinDisplay.x + (pinDisplay.w - hdrW) / 2, pinDisplay.y + 12, 12, kColTextSec);

    std::string dispPin = "— — — —";
    if (waitingRoom && !activeRoomPin.empty()) {
        if (hiddenForStream) {
            dispPin = "• • • •";
        } else {
            dispPin.clear();
            for (size_t i = 0; i < activeRoomPin.size(); ++i) {
                if (i > 0) dispPin += ' ';
                dispPin += activeRoomPin[i];
            }
        }
    }
    const int pw = fonts.bold.measure(dispPin, 28);
    fonts.bold.draw(canvas, dispPin, pinDisplay.x + (pinDisplay.w - pw) / 2, pinDisplay.y + 38, 28,
                    waitingRoom ? kColGoldWarm : ui::rgba(100, 116, 139));

    const ui::Rect hostBtn = modalHostBtnRect(screenW, screenH);
    drawKitButton(canvas, fonts, hostBtn,
                  waitingRoom ? labels.hostCancelBtn : labels.hostCreateBtn,
                  modalFocusBtn == 1 || modalHoverBtn == 1,
                  waitingRoom ? kColDanger : kColGold,
                  false, 16);

    const ui::Rect strBtn = modalStreamerBtnRect(screenW, screenH);
    const ui::Rect cpyBtn = modalCopyBtnRect(screenW, screenH);
    drawKitButton(canvas, fonts, strBtn, labels.streamerBtn, modalHoverBtn == 5, kColFocusBd, !waitingRoom, 13);
    drawKitButton(canvas, fonts, cpyBtn, labels.copyBtn, modalHoverBtn == 6, kColEmerald, !waitingRoom, 13);

    // Right Chamber: 2. Entrar com PIN + Integrated Tactile 3x4 Numpad
    const ui::Rect joinBox{m.x + 400, m.y + 122, 436, 312};
    canvas.fillRect(joinBox, ui::rgba(7, 15, 32, 214), 12);
    const bool joinFocused = (modalFocusBtn == 2 || modalFocusBtn == 3 || editing);
    canvas.strokeRect(joinBox, joinFocused ? kColFocusBd : ui::rgba(56, 189, 248, 105), joinFocused ? 2 : 1, 12);

    fonts.bold.drawTruncated(canvas, labels.joinTitle, joinBox.x + 16, joinBox.y + 16, 15, 244, kColFocusBd);
    drawWrappedTwoLines(canvas, fonts.regular, labels.joinDesc, joinBox.x + 16, joinBox.y + 42, 13, 240, 18, kColTextSec);

    renderPinSlots(canvas, fonts, joinBox.x + 16, joinBox.y + 114,
                   modalFocusBtn == 2 || modalHoverBtn == 2 || editing);

    const ui::Rect joinBtn = modalJoinBtnRect(screenW, screenH);
    drawOnlinePlaqueButton(canvas, fonts, joinBtn, OnlineArtId::PlaqueTabIdle, labels.joinBtn,
                           modalFocusBtn == 3 || modalHoverBtn == 3, kColEmerald, waitingRoom, 15, nowSec, true);

    static constexpr const char* kPadLabels[12] = {
        "1", "2", "3",
        "4", "5", "6",
        "7", "8", "9",
        "DEL", "0", "OK"
    };
    for (int k = 0; k < 12; ++k) {
        const ui::Rect kr = modalNumpadKeyRect(k, screenW, screenH);
        const bool keyFoc = (editing && numpadFocus == k);
        const ui::Color bg = (k == 11)
                                 ? (keyFoc ? ui::rgba(16, 145, 104, 248) : ui::rgba(8, 78, 58, 224))
                                 : (k == 9)
                                       ? (keyFoc ? ui::rgba(165, 38, 56, 248) : ui::rgba(76, 18, 30, 224))
                                       : (keyFoc ? ui::rgba(28, 54, 98, 250) : ui::rgba(14, 28, 54, 232));
        const ui::Color bd = keyFoc ? kColGoldWarm : ((k == 11) ? kColEmerald : ((k == 9) ? ui::rgba(244, 63, 94, 150) : kColGoldBorder));
        canvas.fillRect(kr, bg, 8);
        canvas.strokeRect(kr, bd, keyFoc ? 2 : 1, 8);
        drawEmbossedCentered(canvas, fonts.bold, kPadLabels[k], kr, (k == 9 || k == 11) ? 13 : 17,
                             keyFoc ? kColGoldWarm : kColTextPri);
    }
}

ui::Rect ReadyCheckOverlay::modalRect(int screenW, int screenH) {
    return {screenW / 2 - 320, screenH / 2 - 194, 640, 388};
}

ui::Rect ReadyCheckOverlay::buttonRect(int idx, int screenW, int screenH) {
    const ui::Rect m = modalRect(screenW, screenH);
    return {m.x + 54 + (idx == 0 ? 0 : 276), m.y + 280, 256, 54};
}

ReadyCheckAction ReadyCheckOverlay::handleInput(const ui::NavInput& nav) {
    if (!active) return ReadyCheckAction::None;
    if (nav.left || nav.right || nav.up || nav.down) {
        focusBtn = 1 - focusBtn;
        return ReadyCheckAction::Consumed;
    }
    if (nav.back || nav.esc) {
        return ReadyCheckAction::Declined;
    }
    if (nav.accept) {
        return (focusBtn == 0) ? ReadyCheckAction::Accepted : ReadyCheckAction::Declined;
    }
    return ReadyCheckAction::Consumed;
}

ReadyCheckAction ReadyCheckOverlay::handlePointer(int x, int y, bool clicked, int screenW, int screenH) {
    if (!active) return ReadyCheckAction::None;
    for (int i = 0; i < 2; ++i) {
        if (ptInside(x, y, buttonRect(i, screenW, screenH))) {
            focusBtn = i;
            if (clicked) {
                return (i == 0) ? ReadyCheckAction::Accepted : ReadyCheckAction::Declined;
            }
            return ReadyCheckAction::Consumed;
        }
    }
    return ReadyCheckAction::Consumed;
}

void ReadyCheckOverlay::renderModal(ui::Canvas& canvas,
                                    const ui::Fonts& fonts,
                                    float nowSec,
                                    const ReadyCheckLabels& labels,
                                    int screenW,
                                    int screenH) const {
    if (!active) return;
    canvas.fillRect({0, 0, screenW, screenH}, ui::rgba(3, 7, 18, 210));
    const ui::Rect m = modalRect(screenW, screenH);
    canvas.fillRect({m.x + 8, m.y + 14, m.w, m.h}, ui::rgba(0, 0, 0, 190), 18);

    if (const auto* frame = loadOnlineUiArt(OnlineArtId::PanelModalReady); frame && frame->w == m.w && frame->h == m.h) {
        canvas.drawImage(*frame, m.x, m.y, 255, 10);
    } else {
        canvas.fillRect(m, ui::rgba(14, 24, 42, 252), 20);
        canvas.strokeRect(m, kColGold, 2, 20);
    }

    const int eyeW = fonts.bold.measure(labels.eyebrow, 13);
    fonts.bold.draw(canvas, labels.eyebrow, m.x + (m.w - eyeW) / 2, m.y + 42, 13, kColEmerald);

    const int titW = fonts.bold.measure(labels.title, 28);
    fonts.bold.draw(canvas, labels.title, m.x + (m.w - titW) / 2, m.y + 68, 28, ui::rgba(3, 8, 18, 225));
    fonts.bold.draw(canvas, labels.title, m.x + (m.w - titW) / 2, m.y + 66, 28, kColGoldWarm);

    // Radial Countdown Ring + Casual Swords Insignia
    const float rcx = static_cast<float>(m.x + 166);
    const float rcy = static_cast<float>(m.y + 188);
    canvas.fillCircle(rcx, rcy, 58.0f, ui::rgba(6, 13, 28, 232));
    canvas.strokeCircle(rcx, rcy, 56.0f, 5.0f, ui::rgba(216, 173, 78, 64));

    const float denom = std::max(1.0f, totalSec);
    const float ratio = std::clamp(remainingSec / denom, 0.0f, 1.0f);
    const ui::Color arcCol = (remainingSec <= 3.5f) ? kColDanger : kColEmerald;
    if (ratio > 0.01f) {
        canvas.strokeArc(rcx, rcy, 56.0f, 5.5f, -1.5707963f, ratio * 6.2831853f, arcCol, false);
    }
    if (const auto* crest = loadOnlineUiArt(OnlineArtId::InsigniaCasual96)) {
        canvas.drawImage(*crest, m.x + 166 - 48, m.y + 188 - 48);
    }

    // Challenger & 2 Readiness Seals
    const int infoX = m.x + 248;
    const int infoW = m.w - 304;
    fonts.bold.drawTruncated(canvas, labels.challengerLine, infoX, m.y + 138, 19, infoW, kColGoldWarm);

    const int remInt = std::max(0, static_cast<int>(std::ceil(remainingSec)));
    const std::string oppBadge = oppReady ? labels.oppReadyBadge : labels.oppWaitBadge;
    const std::string youBadge = myReady
                                     ? std::string(labels.youReadyBadge)
                                     : (std::string(labels.youWaitPrefix) +
                                        (remInt < 10 ? "0" : "") + std::to_string(remInt) + "s)");

    const int p1W = fonts.bold.measure(oppBadge, 13) + 22;
    const ui::Rect p1R{infoX, m.y + 174, p1W, 28};
    canvas.fillRect(p1R, oppReady ? kColEmeraldBg : ui::rgba(18, 28, 46, 220), 14);
    canvas.strokeRect(p1R, oppReady ? kColEmerald : kColMutedBd, 1, 14);
    fonts.bold.draw(canvas, oppBadge, p1R.x + 11, fonts.bold.centeredY(p1R.y, p1R.h, 13), 13,
                    oppReady ? kColEmerald : kColTextSec);

    const int p2W = fonts.bold.measure(youBadge, 13) + 22;
    const ui::Rect p2R{p1R.x + p1R.w + 10, m.y + 174, p2W, 28};
    canvas.fillRect(p2R, myReady ? kColEmeraldBg : ui::rgba(62, 38, 10, 232), 14);
    canvas.strokeRect(p2R, myReady ? kColEmerald : kColGold, 1, 14);
    fonts.bold.draw(canvas, youBadge, p2R.x + 11, fonts.bold.centeredY(p2R.y, p2R.h, 13), 13,
                    myReady ? kColEmerald : kColGoldWarm);

    const char* sub = myReady ? labels.waitingSubtitle : labels.promptSubtitle;
    fonts.regular.drawTruncated(canvas, sub, infoX, m.y + 214, 14, infoW, myReady ? kColEmerald : kColTextSec);

    drawOnlinePlaqueButton(canvas, fonts, buttonRect(0, screenW, screenH), OnlineArtId::PlaqueModalIdle,
                           myReady ? labels.readyBtn : labels.acceptBtn,
                           focusBtn == 0, kColEmerald, myReady, 16, nowSec, !myReady);
    drawOnlinePlaqueButton(canvas, fonts, buttonRect(1, screenW, screenH), OnlineArtId::PlaqueModalCancel,
                           labels.declineBtn,
                           focusBtn == 1, kColDanger, false, 16, nowSec, false);
}

void renderBackgroundQueuePill(ui::Canvas& canvas,
                               const ui::Fonts& fonts,
                               float nowSec,
                               const std::string& label,
                               int screenW,
                               int topY,
                               bool rightAligned) {
    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.0f);
    const int pw = std::clamp(fonts.bold.measure(label, 14) + 54, 280, 460);
    const int px = rightAligned ? (screenW - pw - 28) : (screenW / 2 - pw / 2);
    const ui::Rect pill{px, topY, pw, 40};
    canvas.fillRect(pill, ui::rgba(8, 26, 38, 245), 20);
    canvas.strokeRect(pill, kColGold, 2, 20);
    canvas.fillCircle(static_cast<float>(pill.x + 20), static_cast<float>(pill.y + 20),
                      4.5f + pulse * 1.5f, kColEmerald);
    fonts.bold.drawTruncated(canvas, label, pill.x + 34,
                             fonts.bold.centeredY(pill.y, pill.h, 14), 14, pill.w - 48, kColGoldWarm);
}

int TurnClockHudState::renderClockPill(ui::Canvas& canvas,
                                       const ui::Fonts& fonts,
                                       int x,
                                       int y,
                                       int h,
                                       const char* reactionPrefix,
                                       const char* bankPrefix) const {
    const int remSec = std::max(0, static_cast<int>(std::ceil(turnRemainingSec)));
    const std::string timerTxt = inReactionWindow
                                     ? (std::string(reactionPrefix) + std::to_string(remSec) + "s")
                                     : usingBank
                                           ? (std::string(bankPrefix) + std::to_string(remSec) + "s")
                                           : (std::to_string(remSec) + "s  •  B:" + std::to_string(myBankSec) + "s");
    const ui::Color timerCol = (remSec <= 10 || myTimeouts > 0)
                                   ? kColDanger
                                   : ((inReactionWindow || usingBank || remSec <= 18) ? kColGold : kColFocusBd);
    const int tw = std::max(108, fonts.bold.measure(timerTxt, 14) + 24);
    const ui::Rect timerPill{x, y, tw, h};
    canvas.fillRect(timerPill, ui::rgba(14, 22, 38, 238), 8);
    canvas.strokeRect(timerPill, timerCol, 1, 8);
    fonts.bold.draw(canvas, timerTxt,
                    timerPill.x + (timerPill.w - fonts.bold.measure(timerTxt, 14)) / 2,
                    fonts.bold.centeredY(timerPill.y, timerPill.h, 14), 14, timerCol);
    return tw;
}

void TurnClockHudState::renderReconnectBanner(ui::Canvas& canvas,
                                              const ui::Fonts& fonts,
                                              int centerX,
                                              int y,
                                              const char* prefix) const {
    if (!opponentReconnecting) return;
    const ui::Rect recBox{centerX - 220, y, 440, 36};
    canvas.fillRect(recBox, ui::rgba(58, 30, 10, 244), 10);
    canvas.strokeRect(recBox, kColGold, 2, 10);
    const std::string recMsg = std::string(prefix) + std::to_string(std::max(0, opponentDisconnectRemSec)) + "s)...";
    fonts.bold.draw(canvas, recMsg,
                    recBox.x + (recBox.w - fonts.bold.measure(recMsg, 15)) / 2,
                    fonts.bold.centeredY(recBox.y, recBox.h, 15), 15, kColGold);
}

} // namespace xc::loft::online
