// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/arcade/arcade_media.h"
#include "loft/loft_dynamic_media.h"
#include "loft/loft_faq.h"
#include "loft/loft_screen.h"
#include "loft/minigames/cards/uno_room.h"
#include "loft/minigames/kart/kart_room.h"
#include "loft/minigames/tcg/tcg_room.h"
#include "loft/loft_text.h"
#include "app/loft_presence.h"

#include <atomic>
#include <thread>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <deque>
#include <limits>
#include <mutex>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#include "input/controller.h"
#if defined(XC_PLATFORM_MOBILE)
#include "display/display.h"
#endif
#include "util/fs.h"
#include "util/log.h"
#include "loft/minigames/cards/card_assets.h"
#include "loft/minigames/tcg/tcg_card_renderer.h"
#include "loft/online_lobby_kit.h"
#include "platform/platform.h"
#include "platform/secondary_display.h"
#include "ui/brand.h"
#include "ui/image_cache.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"

namespace xc::loft {
namespace {

tcg::TcgCardVariantKey cardVariant(const std::string& key) {
    const auto suffix = key.find('@');
    return {key.substr(0, suffix), key.ends_with("@foil"), key.ends_with("@fullart")};
}

constexpr int kVirtualW = 1920;
constexpr int kVirtualH = 1080;
constexpr ui::Rect kTouchMove{64, 680, 280, 280};
constexpr ui::Rect kTouchInteract{1520, 810, 324, 148};
constexpr ui::Rect kTouchMenu{1640, 682, 204, 108};
constexpr int kTopBarH = 76;

bool hasLoftVirtualPad() {
#if defined(XC_PLATFORM_MOBILE)
    return platform::hasTouchscreen() && !input::hasGamepad();
#else
    return false;
#endif
}
constexpr int kBottomHudH = 64;
constexpr float kNormalZoom = 1.88f;
constexpr float kDesignZoom = 1.62f;
constexpr float kDesignModeZoom = 1.18f;
constexpr uint64_t kToastPendingFlag = uint64_t{1} << 63;

// Shared palette colors (dark modern console UI)
// Match the native menu chrome to the SmartGlass dark-green palette.
constexpr ui::Color kMenuBackground = ui::rgba(7, 11, 9);
constexpr ui::Color kMenuHeader = ui::rgba(11, 16, 14, 242);
constexpr ui::Color kScrim = ui::rgba(7, 11, 9, 178);
constexpr ui::Color kPanelBg = ui::rgba(17, 24, 21, 246);
constexpr ui::Color kPanelSubBg = ui::rgba(23, 32, 27, 242);
constexpr ui::Color kRowBg = ui::rgba(26, 37, 31, 224);
constexpr ui::Color kRowFocusBg = ui::rgba(20, 64, 41, 249);
constexpr ui::Color kBorderMuted = ui::rgba(167, 243, 208, 70);
constexpr ui::Color kBorderFocus = ui::rgba(34, 197, 94);
constexpr ui::Color kTextPrimary = ui::rgba(238, 245, 241);
constexpr ui::Color kTextSecondary = ui::rgba(181, 201, 190);
constexpr ui::Color kTextDim = ui::rgba(139, 160, 149);
constexpr ui::Color kEmerald = ui::rgba(74, 222, 128);
constexpr ui::Color kEmeraldBg = ui::rgba(22, 163, 74, 56);
constexpr ui::Color kEmeraldBorder = ui::rgba(22, 163, 74, 190);
constexpr ui::Color kGold = ui::rgba(251, 191, 36);
constexpr ui::Color kGoldBg = ui::rgba(245, 158, 11, 38);
constexpr ui::Color kGoldBorder = ui::rgba(245, 158, 11, 190);
constexpr ui::Color kDanger = ui::rgba(248, 113, 113);
constexpr ui::Color kAccentBlue = ui::rgba(59, 130, 246);

struct ColorSwatch {
    const char* name;
    ui::Color color;
};

// Rich 16-hue RGB palette for Design surfaces & Avatar outfits/shoes/eyes
constexpr std::array<ColorSwatch, 16> kRichPalette = {{
    {"Madeira Quente", ui::rgba(0x6b, 0x47, 0x30)},
    {"Ardósia Escura", ui::rgba(0x28, 0x32, 0x46)},
    {"Carvalho Mel", ui::rgba(0xa1, 0x6c, 0x3b)},
    {"Nogueira", ui::rgba(0x4a, 0x30, 0x22)},
    {"Cinza Urbano", ui::rgba(0x64, 0x74, 0x8b)},
    {"Grafite", ui::rgba(0x1e, 0x29, 0x3b)},
    {"Branco Neve", ui::rgba(0xe2, 0xe8, 0xf0)},
    {"Creme Areia", ui::rgba(0xd6, 0xc7, 0xb2)},
    {"Azul Royal", ui::rgba(0x3b, 0x82, 0xf6)},
    {"Ciano Neon", ui::rgba(0x06, 0xb6, 0xd4)},
    {"Verde Esmeralda", ui::rgba(0x10, 0xb9, 0x81)},
    {"Verde Oliva", ui::rgba(0x4d, 0x7c, 0x0f)},
    {"Vermelho Rubi", ui::rgba(0xdc, 0x26, 0x26)},
    {"Laranja Terracota", ui::rgba(0xea, 0x58, 0x0c)},
    {"Dourado Ambar", ui::rgba(0xf5, 0x9e, 0x0b)},
    {"Roxo Violeta", ui::rgba(0x8b, 0x5c, 0xf6)},
}};

// Natural human skin tone presets (full 16.7M free HSL picker also available via Cor Livre HSL!)
constexpr std::array<ColorSwatch, 8> kSkinPalette = {{
    {"Porcelana", ui::rgba(0xfc, 0xe4, 0xd6)},
    {"Claro Rosado", ui::rgba(0xf8, 0xd1, 0xba)},
    {"Pessego Claro", ui::rgba(0xf0, 0xbf, 0xa0)},
    {"Dourado Suave", ui::rgba(0xe5, 0xae, 0x86)},
    {"Trigo Quente", ui::rgba(0xd9, 0x9b, 0x6e)},
    {"Caramelo", ui::rgba(0xb2, 0x72, 0x47)},
    {"Castanho Rico", ui::rgba(0x71, 0x3c, 0x22)},
    {"Ebano Profundo", ui::rgba(0x42, 0x22, 0x14)},
}};

void rgbToHsl(ui::Color c, float& outH, float& outS, float& outL) {
    const float r = static_cast<float>(c & 0xFFu) / 255.0f;
    const float g = static_cast<float>((c >> 8) & 0xFFu) / 255.0f;
    const float b = static_cast<float>((c >> 16) & 0xFFu) / 255.0f;
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    const float d = mx - mn;
    outL = (mx + mn) * 0.5f * 100.0f;
    if (d < 1e-5f) {
        outH = 0.0f;
        outS = 0.0f;
        return;
    }
    const float l01 = (mx + mn) * 0.5f;
    outS = (d / (1.0f - std::fabs(2.0f * l01 - 1.0f))) * 100.0f;
    float h = 0.0f;
    if (mx == r) h = std::fmod((g - b) / d, 6.0f);
    else if (mx == g) h = (b - r) / d + 2.0f;
    else h = (r - g) / d + 4.0f;
    h *= 60.0f;
    if (h < 0.0f) h += 360.0f;
    outH = h;
}

ui::Color hslToRgb(float hDeg, float sPct, float lPct) {
    float h = std::fmod(hDeg, 360.0f);
    if (h < 0.0f) h += 360.0f;
    const float s = std::clamp(sPct, 0.0f, 100.0f) / 100.0f;
    const float l = std::clamp(lPct, 8.0f, 96.0f) / 100.0f;
    const float c = (1.0f - std::fabs(2.0f * l - 1.0f)) * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = l - c * 0.5f;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 60.0f) { r = c; g = x; }
    else if (h < 120.0f) { r = x; g = c; }
    else if (h < 180.0f) { g = c; b = x; }
    else if (h < 240.0f) { g = x; b = c; }
    else if (h < 300.0f) { r = x; b = c; }
    else { r = c; b = x; }
    auto toU8 = [](float v) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
    };
    return ui::rgba(toU8(r + m), toU8(g + m), toU8(b + m));
}

std::string formatHexColor(ui::Color c) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                  static_cast<unsigned>(c & 0xFFu),
                  static_cast<unsigned>((c >> 8) & 0xFFu),
                  static_cast<unsigned>((c >> 16) & 0xFFu));
    return std::string(buf);
}

// Hair color palette (16 tones)
constexpr std::array<ColorSwatch, 16> kHairPalette = {{
    {"Castanho Escuro", ui::rgba(0x24, 0x19, 0x14)},
    {"Preto Carvao", ui::rgba(0x14, 0x16, 0x1c)},
    {"Castanho Medio", ui::rgba(0x52, 0x33, 0x22)},
    {"Chocolate", ui::rgba(0x6e, 0x42, 0x28)},
    {"Loiro Mel", ui::rgba(0xc2, 0x8b, 0x3c)},
    {"Loiro Platinado", ui::rgba(0xeb, 0xd5, 0x98)},
    {"Ruivo Cobre", ui::rgba(0xb8, 0x47, 0x1e)},
    {"Vermelho Vivo", ui::rgba(0xdc, 0x26, 0x26)},
    {"Grisalho", ui::rgba(0x94, 0xa3, 0xb8)},
    {"Branco Prata", ui::rgba(0xe2, 0xe8, 0xf0)},
    {"Azul Eletrico", ui::rgba(0x25, 0x63, 0xeb)},
    {"Ciano Neon", ui::rgba(0x06, 0xb6, 0xd4)},
    {"Verde Esmeralda", ui::rgba(0x10, 0xb9, 0x81)},
    {"Rosa Chiclete", ui::rgba(0xec, 0x48, 0x99)},
    {"Roxo Ametista", ui::rgba(0x8b, 0x5c, 0xf6)},
    {"Dourado Solar", ui::rgba(0xf5, 0x9e, 0x0b)},
}};

int colorDistSq(ui::Color a, ui::Color b) {
    int dr = static_cast<int>(a & 0xFFu) - static_cast<int>(b & 0xFFu);
    int dg = static_cast<int>((a >> 8) & 0xFFu) - static_cast<int>((b >> 8) & 0xFFu);
    int db = static_cast<int>((a >> 16) & 0xFFu) - static_cast<int>((b >> 16) & 0xFFu);
    return dr * dr + dg * dg + db * db;
}

template <size_t N>
int findClosestColorIndex(const std::array<ColorSwatch, N>& palette, ui::Color c) {
    int bestIdx = 0;
    int bestDist = colorDistSq(palette[0].color, c);
    for (size_t i = 1; i < N; ++i) {
        int d = colorDistSq(palette[i].color, c);
        if (d < bestDist) {
            bestDist = d;
            bestIdx = static_cast<int>(i);
        }
    }
    return bestIdx;
}

template <size_t N>
const char* paletteColorName(const std::array<ColorSwatch, N>& palette, ui::Color c) {
    int idx = findClosestColorIndex(palette, c);
    if (colorDistSq(palette[static_cast<size_t>(idx)].color, c) == 0) {
        return palette[static_cast<size_t>(idx)].name;
    }
    return "Personalizada";
}

bool pointInRect(int x, int y, ui::Rect r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

std::string formatIntDots(int value) {
    if (value == 0) return "0";
    bool neg = value < 0;
    unsigned int v = neg ? static_cast<unsigned int>(-value) : static_cast<unsigned int>(value);
    std::string raw = std::to_string(v);
    std::string out;
    out.reserve(raw.size() + raw.size() / 3 + 1);
    for (size_t i = 0; i < raw.size(); ++i) {
        if (i > 0 && (raw.size() - i) % 3 == 0) out += '.';
        out += raw[i];
    }
    if (neg) out.insert(out.begin(), '-');
    return out;
}

std::string formatPriceShort(Currency /*c*/, int price) {
    if (price <= 0) return "Gratis";
    return formatIntDots(price) + " Gold";
}

ui::Color currencyColor(Currency /*c*/) {
    return kGold;
}

std::string formatDurationMinSec(int totalSeconds) {
    if (totalSeconds < 0) totalSeconds = 0;
    int mins = totalSeconds / 60;
    int secs = totalSeconds % 60;
    return std::to_string(mins) + "m " + (secs < 10 ? "0" : "") + std::to_string(secs) + "s";
}

void drawPointerTriangle(ui::Canvas& c, int x, int cy, int size, ui::Color col) {
    for (int i = -size; i <= size; ++i) {
        int span = size - std::abs(i);
        c.fillRect({x, cy + i, std::max(1, span + 1), 1}, col);
    }
}

void drawLockBadge(ui::Canvas& c, const ui::Fonts& fonts, int x, int y, Currency cur, int price) {
    const std::string txt = "[LOCK] " + formatPriceShort(cur, price);
    int px = 14;
    int w = fonts.bold.measure(txt, px) + 14;
    ui::Rect r{x, y, w, 24};
    ui::Color accent = currencyColor(cur);
    c.fillRect(r, ui::withAlpha(accent, 34), 6);
    c.strokeRect(r, ui::withAlpha(accent, 180), 1, 6);
    fonts.bold.draw(c, txt, r.x + 7, fonts.bold.centeredY(r.y, r.h, px), px, accent);
}

void drawModalFrame(ui::Canvas& c, ui::Rect box, ui::Color borderCol = kBorderMuted) {
    c.fillRect({box.x + 4, box.y + 8, box.w, box.h}, ui::rgba(0, 0, 0, 130), 20);
    c.fillRect(box, kPanelBg, 20);
    c.strokeRect(box, borderCol, 2, 20);
}

void drawPillButton(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect box, const std::string& label,
                    bool focused, ui::Color accent) {
    ui::Color bg = focused ? ui::withAlpha(accent, 58) : kPanelSubBg;
    ui::Color border = focused ? accent : kBorderMuted;
    c.fillRect(box, bg, 12);
    c.strokeRect(box, border, focused ? 2 : 1, 12);
    int px = 19;
    int tw = fonts.semibold.measure(label, px);
    int tx = box.x + std::max(12, (box.w - tw) / 2);
    fonts.semibold.drawTruncated(c, label, tx, fonts.semibold.centeredY(box.y, box.h, px),
                                 px, box.w - 24, focused ? kTextPrimary : kTextSecondary);
}

void drawKeyPill(ui::Canvas& c, const ui::Fonts& fonts, int rightX, int cy, const std::string& keyLabel, int& outLeftX) {
    const int px = 14;
    const int w = fonts.bold.measure(keyLabel, px) + 18;
    const int h = 26;
    ui::Rect r{rightX - w, cy - h / 2, w, h};
    c.fillRect(r, ui::rgba(255, 255, 255, 38), 8);
    c.strokeRect(r, ui::rgba(255, 255, 255, 95), 1, 8);
    fonts.bold.draw(c, keyLabel, r.x + 9, fonts.bold.centeredY(r.y, r.h, px), px, kTextPrimary);
    outLeftX = r.x;
}

struct HudHint {
    enum class Kind { Face, Pill } kind = Kind::Face;
    ui::PadButton face = ui::PadButton::Cross;
    const char* pillText = "";
    const char* label = "";
};

void drawHudHintsRight(ui::Canvas& c, const ui::Fonts& fonts, int rightX, int cy,
                       const std::vector<HudHint>& hints) {
    const int textPx = 18;
    const int gap = 24;
    const float r = 13.0f;
    const bool kb = ui::g_keyboardHints.load();
    const ui::GlyphStyle style = ui::g_glyphStyle.load();
    int x = rightX;

    auto resolvePill = [&](std::string_view raw) -> std::string {
        if (raw == "L1/R1" || raw == "L1 / R1") {
            return kb ? "Q / E" : (style == ui::GlyphStyle::Switch ? "L / R" : style == ui::GlyphStyle::Xbox ? "LB / RB" : "L1 / R1");
        }
        if (raw == "R1") {
            return kb ? "E" : (style == ui::GlyphStyle::Switch ? "R" : style == ui::GlyphStyle::Xbox ? "RB" : "R1");
        }
        if (raw == "L1") {
            return kb ? "Q" : (style == ui::GlyphStyle::Switch ? "L" : style == ui::GlyphStyle::Xbox ? "LB" : "L1");
        }
        if (raw == "OPTIONS" || raw == "Options" || raw == "ESC / TAB") {
            return kb ? "Tab / Esc" : (style == ui::GlyphStyle::Switch ? "+" : style == ui::GlyphStyle::Xbox ? "Menu" : "OPTIONS");
        }
        if (raw == "</>") {
            return kb ? "← / →" : "</>";
        }
        if (raw == "D-Pad") {
            return kb ? "↑↓←→" : "D-Pad";
        }
        if (raw == "Stick") {
            return kb ? "WASD" : ((style == ui::GlyphStyle::Xbox || style == ui::GlyphStyle::Switch) ? "L-Stick" : loftText("Analógico"));
        }
        return std::string(raw);
    };

    for (auto it = hints.rbegin(); it != hints.rend(); ++it) {
        int lw = fonts.semibold.measure(loftText(it->label), textPx);
        x -= lw;
        fonts.semibold.draw(c, loftText(it->label), x, fonts.semibold.centeredY(cy - 14, 28, textPx), textPx, kTextSecondary);
        x -= 10;

        if (!kb && it->face == ui::PadButton::Options) {
            const float halfWidth = r + 4.0f;
            const float btnCx = static_cast<float>(x) - halfWidth;
            if (style == ui::GlyphStyle::Switch)
                ui::drawSwitchPlusButton(c, btnCx, static_cast<float>(cy), r, kTextSecondary);
            else if (style == ui::GlyphStyle::Xbox)
                ui::drawXboxMenuButton(c, btnCx, static_cast<float>(cy), r, kTextSecondary);
            else
                ui::drawPlayStationOptionsButton(c, btnCx, static_cast<float>(cy), r, kTextSecondary);
            x -= static_cast<int>(2.0f * halfWidth);
        } else if (it->kind == HudHint::Kind::Face) {
            if (kb) {
                int leftX = x;
                drawKeyPill(c, fonts, x, cy, ui::keyLabelForButton(it->face), leftX);
                x = leftX;
            } else {
                float btnCx = static_cast<float>(x) - r;
                ui::drawFaceButton(c, fonts.bold, style, it->face, btnCx, static_cast<float>(cy), r);
                x -= static_cast<int>(2.0f * r);
            }
        } else {
            int leftX = x;
            drawKeyPill(c, fonts, x, cy, resolvePill(it->pillText), leftX);
            x = leftX;
        }
        x -= gap;
    }
}

// Geometry helpers shared between render*() and handlePointer()
ui::Rect startMenuRect(int cw, int ch, bool compact43 = false) {
    (void)ch;
    const int w = compact43 ? 420 : 344;
    const int x = compact43 ? (1656 - w) : (cw - 384);
    return {x, 110, w, 594};
}

ui::Rect inventoryDrawerRect(int cw, int ch, size_t count, bool compact43 = false) {
    if (cw <= 1280) {
        return {16, 84, cw - 32, ch - 98};
    }
    int w = compact43 ? 420 : 340;
    int h = std::min({760, ch - 172, 146 + 44 * std::clamp(static_cast<int>(count), 2, 14)});
    int rightEdge = compact43 ? 1656 : (cw - 24);
    return {rightEdge - w, 92, w, h};
}

ui::Rect inventorySellBtnRect(ui::Rect box) {
    return {box.x + 12, box.y + box.h - 56, box.w - 24, 42};
}

ui::Rect inventoryPickupBtnRect(ui::Rect box) {
    return {box.x + 12, box.y + box.h - 62, box.w - 24, 48};
}

ui::Rect sellConfirmModalRect(int cw, int ch) {
    int w = std::min(560, cw - 80);
    int h = 300;
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

void sellConfirmButtons(ui::Rect box, ui::Rect& outCancel, ui::Rect& outConfirm) {
    const int btnW = (box.w - 72) / 2;
    outCancel = {box.x + 28, box.y + box.h - 76, btnW, 48};
    outConfirm = {outCancel.x + btnW + 16, outCancel.y, btnW, 48};
}

ui::Rect designDrawerRect(int cw, int ch, bool compact43 = false) {
    if (cw <= 1280) {
        return {16, 84, cw - 32, ch - 98};
    }
    int w = compact43 ? 740 : std::min(880, std::max(560, cw - 680));
    int h = std::min(616, ch - 230);
    int y = std::clamp((ch - h) / 2, 146, 190);
    int rightEdge = compact43 ? 1656 : (cw - 24);
    return {rightEdge - w, y, w, h};
}

ui::Rect designRowRect(ui::Rect box, int rowIdx) {
    const int rowH = (box.h >= 720) ? 196 : 142;
    const int rowGap = (box.h >= 720) ? 14 : 8;
    return {box.x + 16, box.y + 80 + rowIdx * (rowH + rowGap), box.w - 32, rowH};
}

ui::Rect shopModalRect(int cw, int ch) {
    if (cw <= 1280) {
        return {16, 84, cw - 32, ch - 98};
    }
    int w = std::min(1360, cw - 80);
    int h = std::min(820, ch - 140);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

int shopGridCols(ui::Rect box) {
    return (box.w >= 920) ? 3 : 2;
}

std::array<ui::Rect, kShopTabCount> computeShopTabRects(ui::Rect box, const ui::Fonts& fonts) {
    std::array<ui::Rect, kShopTabCount> rects{};
    const int startX = box.x + 28;
    const int maxRight = box.x + box.w - 28;
    int cx = startX;
    int cy = box.y + 58;
    const int h = 32;
    const int gap = 8;
    for (int t = 0; t < kShopTabCount; ++t) {
        const char* lbl = loftText(shopCategoryLabel(static_cast<ShopCategory>(t)));
        const int w = fonts.semibold.measure(lbl, 14) + 22;
        if (cx > startX && cx + w > maxRight) {
            cx = startX;
            cy += h + 6;
        }
        rects[static_cast<size_t>(t)] = {cx, cy, w, h};
        cx += w + gap;
    }
    return rects;
}

struct ShopGridLayout {
    ui::Rect gridArea;
    int dividerY;
    int cols;
    int colGap;
    int rowGap;
    int cardW;
    int cardH;
    int visibleRows;
};

ShopGridLayout computeShopGridLayout(ui::Rect box, const std::array<ui::Rect, kShopTabCount>& tabRects) {
    ShopGridLayout G{};
    const int tabBottom = tabRects.back().y + tabRects.back().h;
    G.dividerY = tabBottom + 8;
    const int topY = tabBottom + 18;
    const int areaH = std::max(220, (box.y + box.h - 22) - topY);
    G.gridArea = {box.x + 28, topY, std::max(200, box.w - 72), areaH};
    G.cols = shopGridCols(box);
    G.colGap = 16;
    G.rowGap = 14;
    G.cardW = (G.gridArea.w - (G.cols - 1) * G.colGap) / G.cols;
    G.visibleRows = (G.gridArea.h < 500) ? 2 : 3;
    G.cardH = (G.gridArea.h - (G.visibleRows - 1) * G.rowGap) / G.visibleRows;
    return G;
}

ui::Rect shopGridCardRect(const ShopGridLayout& G, int visRow, int col) {
    return {
        G.gridArea.x + col * (G.cardW + G.colGap),
        G.gridArea.y + visRow * (G.cardH + G.rowGap),
        G.cardW,
        G.cardH
    };
}

ui::Rect shopPreviewModalRect(int cw, int ch) {
    if (cw <= 1280) {
        return {16, 84, cw - 32, ch - 98};
    }
    int w = std::min(1060, cw - 80);
    int h = std::min(680, ch - 160);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect shopPreviewChannelCardRect(ui::Rect box, int ch) {
    const int rx = box.x + 28 + 464 + 32;
    const int rw = box.x + box.w - rx - 28;
    return {rx, box.y + 188 + ch * 116, rw, 108};
}

ui::Rect shopPreviewSwatchRect(ui::Rect card, int colIdx) {
    const int swW = 46;
    const int swH = 30;
    const int gap = 8;
    const int padX = (card.w - (9 * swW + 8 * gap)) / 2;
    const int row = colIdx / 9;
    const int col = colIdx % 9;
    return {card.x + padX + col * (swW + gap), card.y + 32 + row * (swH + 8), swW, swH};
}

ui::Rect avatarModalRect(int cw, int ch) {
    if (cw <= 1280) {
        return {16, 84, cw - 32, ch - 98};
    }
    int w = std::min(1560, cw - 80);
    int h = std::min(840, ch - 120);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect avatarLeftPaneRect(ui::Rect box) {
    return {box.x + 24, box.y + 66, 344, box.h - 90};
}

enum class AvatarRowKind {
    CategoryWithColor = 0, // Unified right-pane row: thumbnails on left + 16 colors & HSL on right
    CategoryOnly = 1,      // Unified right-pane row without colors (Boca)
    LeftSkinPanel = 2,     // Natural skin tones (8 presets + HSL) inside left preview card
    SaveAction = 3,        // Save / Cart CTA at bottom of left preview card
};

struct AvatarRowDef {
    AvatarRowKind kind;
    const char* title;
    const char* category; // "hair", "eye", "mouth", "outfit", "pants", "shoe", "accessory"
    int colorSlot;        // 0=Skin, 1=Eye, 2=Accessory, 3=Hair, 4=Outfit, 5=Pants, 6=Shoe, -1=none
    int heightPx;
};

constexpr int kAvatarGalleryRowCount = 8;
constexpr int kAvatarSkinRowIdx = kAvatarGalleryRowCount;
constexpr int kAvatarSaveRowIdx = kAvatarSkinRowIdx + 1;
constexpr int kAvatarTotalRowCount = kAvatarSaveRowIdx + 1;
constexpr int kAvatarRowGapPx = 8;
constexpr int kAvatarUnifiedRowH = 142;
constexpr int kAvatarCardsPerLine = 6;
constexpr int kAvatarCardHeight = 98;
constexpr int kAvatarCardGap = 7;
constexpr int kAvatarCardPitch = kAvatarCardHeight + kAvatarCardGap;

// Right-pane order: Cabelo -> Olhos -> Boca -> Roupa -> Calca -> Sapato -> Acessorios -> Fantasias
// Left preview pane: Cor da Pele (8 natural tones + HSL) -> Salvar Avatar
constexpr std::array<AvatarRowDef, kAvatarTotalRowCount> kAvatarRows = {{
    {AvatarRowKind::CategoryWithColor, "Cabelo",        "hair",      3, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Olhos",         "eye",       1, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryOnly,      "Boca",          "mouth",    -1, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Roupa",         "outfit",    4, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Calca",         "pants",     5, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Sapato",        "shoe",      6, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Acessorios",    "accessory", 2, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Fantasias",     "costume",   4, kAvatarUnifiedRowH},
    {AvatarRowKind::LeftSkinPanel,     "Cor da Pele",   "",          0, 0},
    {AvatarRowKind::SaveAction,        "Salvar Avatar", "",         -1, 0},
}};

constexpr int kSkinSwatchColumns = 4;
constexpr int kColorSwatchColumns = 8;

// Returns -1 at the edge of the palette so the editor can change category.
int verticalPaletteCell(int cell, int count, int columns, int direction) {
    if (cell == count)
        return direction < 0 ? count - columns + (columns - 1) / 2 : -1;
    if (direction > 0 && cell >= count - columns) return count; // Full-width custom color button.
    const int next = cell + direction * columns;
    return next >= 0 && next < count ? next : -1;
}

// Shared geometry for Left Pane (Preview + Rotate + Cor da Pele + Save) so render & pointer match 100%
struct AvatarLeftLayout {
    ui::Rect pane;
    int avatarCx;
    int avatarFootY;
    int dirTextY;
    ui::Rect rotL;
    ui::Rect rotR;
    int dividerY;
    ui::Rect skinCard;
    ui::Rect skinSwatch[8];
    ui::Rect skinHslBtn;
    ui::Rect saveBtn;
};

AvatarLeftLayout computeAvatarLeftLayout(ui::Rect box) {
    AvatarLeftLayout L{};
    L.pane = avatarLeftPaneRect(box);
    L.avatarCx = L.pane.x + L.pane.w / 2;
    L.avatarFootY = L.pane.y + 340;
    L.dirTextY = L.pane.y + 368;
    L.rotL = {L.pane.x + 20, L.pane.y + 394, 144, 36};
    L.rotR = {L.pane.x + L.pane.w - 164, L.pane.y + 394, 144, 36};
    L.dividerY = L.pane.y + 444;
    L.skinCard = {L.pane.x + 14, L.pane.y + 458, L.pane.w - 28, 198};
    const int swX0 = L.skinCard.x + 12;
    const int swY0 = L.skinCard.y + 34;
    const int swW = 67;
    const int swH = 34;
    const int swGap = 8;
    for (int i = 0; i < 8; ++i) {
        const int col = i % kSkinSwatchColumns;
        const int row = i / kSkinSwatchColumns;
        L.skinSwatch[i] = {swX0 + col * (swW + swGap), swY0 + row * (swH + swGap), swW, swH};
    }
    L.skinHslBtn = {swX0, L.skinCard.y + 128, L.skinCard.w - 24, 38};
    // Tighten skinCard height tightly around skinHslBtn + 12px bottom pad
    L.skinCard.h = (L.skinHslBtn.y + L.skinHslBtn.h + 12) - L.skinCard.y;
    L.saveBtn = {L.pane.x + 20, L.pane.y + L.pane.h - 68, L.pane.w - 40, 50};
    return L;
}

// Shared geometry for each Unified Right-Pane Category Row (Thumbnails Left | Colors Right)
struct AvatarUnifiedRowLayout {
    int stripY;
    int cardX0;
    int cardW;
    int cardH;
    int cardGap;
    int cardCols;
    int dividerX;
    int colorX0;
    int colorW;
    int swW;
    int swH;
    int swGapX;
    int swGapY;
    ui::Rect hslBtn;
};

AvatarUnifiedRowLayout computeAvatarUnifiedRowLayout(ui::Rect rowR, AvatarRowKind kind, int nOpts, int maxColumns = 0) {
    AvatarUnifiedRowLayout U{};
    U.stripY = rowR.y + 32;
    U.cardH = kAvatarCardHeight;
    U.cardGap = kAvatarCardGap;
    U.swW = 38;
    U.swH = 26;
    U.swGapX = 5;
    U.swGapY = 6;
    U.colorW = kColorSwatchColumns * U.swW + (kColorSwatchColumns - 1) * U.swGapX; // 339px
    U.colorX0 = rowR.x + rowR.w - 12 - U.colorW;
    U.dividerX = U.colorX0 - 12;

    const bool hasColors = (kind == AvatarRowKind::CategoryWithColor);
    const int zoneX0 = rowR.x + 12;
    const int zoneX1 = hasColors ? (U.dividerX - 10) : (rowR.x + rowR.w - 12);
    const int zoneW = std::max(120, zoneX1 - zoneX0);
    const int count = std::max(1, nOpts);
    U.cardCols = maxColumns > 0 ? std::min(count, maxColumns) : count;
    U.cardX0 = zoneX0;
    U.cardW = std::min(104, std::max(64, (zoneW - (U.cardCols - 1) * U.cardGap) / U.cardCols));

    U.hslBtn = {U.colorX0, U.stripY + 66, U.colorW, 32};
    return U;
}

ui::Rect avatarStyleCardRect(const AvatarUnifiedRowLayout& layout, int index) {
    return {layout.cardX0 + (index % layout.cardCols) * (layout.cardW + layout.cardGap),
            layout.stripY + (index / layout.cardCols) * (layout.cardH + layout.cardGap),
            layout.cardW, layout.cardH};
}

struct AvatarVisibilityScope {
    const LoftMap* map = nullptr;
    bool online = false;
    const json::Value* hidden = nullptr;
};
const AvatarVisibilityScope* g_avatarVisScope = nullptr;

struct ScopedAvatarVis {
    const AvatarVisibilityScope* prev;
    AvatarVisibilityScope cur;
    ScopedAvatarVis(const LoftMap& map, bool online, const json::Value& hidden)
        : prev(g_avatarVisScope), cur{&map, online, &hidden} {
        g_avatarVisScope = &cur;
    }
    ~ScopedAvatarVis() { g_avatarVisScope = prev; }
};

bool isAvatarOptionVisibleWithCtx(const std::string& specCat, const std::string& id) {
    if (!g_avatarVisScope) return true;
    if (g_avatarVisScope->map && g_avatarVisScope->map->isOptionUnlocked(specCat, id)) return true;
    if (g_avatarVisScope->online && g_avatarVisScope->hidden) {
        return !(*g_avatarVisScope->hidden)[specCat + ":" + id].asBool();
    }
    return !isDefaultHolidayLockedOffline(specCat, id);
}

std::vector<const AvatarOptionSpec*> avatarOptionsForCategory(const std::string& cat) {
    std::vector<const AvatarOptionSpec*> out;
    auto pushIfMatch = [&](const AvatarOptionSpec& opt) {
        if (cat == "outfit") {
            if (opt.category == "outfit" && !isFullCostumeOutfit(opt.id) &&
                isAvatarOptionVisibleWithCtx("outfit", opt.id)) out.push_back(&opt);
        } else if (cat == "costume") {
            if (opt.category == "outfit" && isFullCostumeOutfit(opt.id) &&
                isAvatarOptionVisibleWithCtx("outfit", opt.id)) out.push_back(&opt);
        } else if (opt.category == cat && isAvatarOptionVisibleWithCtx(cat, opt.id)) {
            out.push_back(&opt);
        }
    };
    for (const auto& opt : avatarOptionsCatalog()) pushIfMatch(opt);
    for (const auto& opt : dynamicAvatarOptions()) pushIfMatch(opt);
    return out;
}

int avatarOptionCountForRow(int rowIdx);

int avatarCategoryHeight(int rowIdx) {
    const int nOpts = avatarOptionCountForRow(rowIdx);
    if (nOpts == 0) return 0;
    const int extraLines = std::max(0, nOpts - 1) / kAvatarCardsPerLine;
    return kAvatarRows[static_cast<size_t>(rowIdx)].heightPx + extraLines * kAvatarCardPitch;
}

int avatarRowTopY(int rowIdx) {
    int y = 0;
    const int lim = std::clamp(rowIdx, 0, kAvatarGalleryRowCount);
    for (int i = 0; i < lim; ++i) {
        const int h = avatarCategoryHeight(i);
        if (h > 0) y += h + kAvatarRowGapPx;
    }
    return y;
}

int avatarGalleryTotalHeight() {
    int total = avatarRowTopY(kAvatarGalleryRowCount);
    return std::max(0, total - kAvatarRowGapPx);
}

ui::Color* avatarColorPtrForSlot(AvatarConfig& cfg, int slot) {
    switch (slot) {
        case 0: return &cfg.skinColor;
        case 1: return &cfg.eyeColor;
        case 2: return &cfg.accessoryColor;
        case 3: return &cfg.hairColor;
        case 4: return &cfg.outfitColor;
        case 5: return &cfg.pantsColor;
        case 6: return &cfg.shoeColor;
        default: return nullptr;
    }
}

const std::array<ColorSwatch, 16>& avatarPaletteForSlot(int slot) {
    if (slot == 3) return kHairPalette;
    return kRichPalette;
}

const char* avatarColorPickerTitleForSlot(int slot) {
    switch (slot) {
        case 0: return "Cor Livre da Pele";
        case 1: return "Cor Livre dos Olhos";
        case 2: return "Cor Livre do Acessorio";
        case 3: return "Cor Livre do Cabelo";
        case 4: return "Cor Livre da Roupa";
        case 5: return "Cor Livre da Calca";
        case 6: return "Cor Livre do Sapato";
        default: return "Cor Livre";
    }
}

std::string* avatarStyleFieldForCategory(AvatarConfig& cfg, const std::string& cat) {
    if (cat == "eye") return &cfg.eyeStyle;
    if (cat == "mouth") return &cfg.mouthStyle;
    if (cat == "accessory") return &cfg.accessoryStyle;
    if (cat == "hair") return &cfg.hairStyle;
    if (cat == "outfit" || cat == "costume") return &cfg.outfitStyle;
    if (cat == "pants") return &cfg.pantsStyle;
    if (cat == "shoe") return &cfg.shoeStyle;
    return nullptr;
}

int avatarOptionCountForRow(int rowIdx) {
    if (rowIdx < 0 || rowIdx >= kAvatarGalleryRowCount) return 0;
    const auto& def = kAvatarRows[static_cast<size_t>(rowIdx)];
    return static_cast<int>(avatarOptionsForCategory(def.category).size());
}

int avatarItemCountForRow(int rowIdx) {
    if (rowIdx < 0 || rowIdx >= kAvatarTotalRowCount) return 1;
    const auto& def = kAvatarRows[static_cast<size_t>(rowIdx)];
    if (def.kind == AvatarRowKind::CategoryWithColor) {
        return std::max(1, avatarOptionCountForRow(rowIdx)) + 17; // N style thumbs + 16 swatches + 1 HSL button
    }
    if (def.kind == AvatarRowKind::CategoryOnly) {
        return std::max(1, avatarOptionCountForRow(rowIdx));
    }
    if (def.kind == AvatarRowKind::LeftSkinPanel) {
        return static_cast<int>(kSkinPalette.size()) + 1; // 8 natural skin presets + 1 HSL button
    }
    return 1;
}

int avatarEquippedColorColForRow(const AvatarConfig& cfg, int rowIdx) {
    if (rowIdx < 0 || rowIdx >= kAvatarTotalRowCount) return 0;
    const auto& def = kAvatarRows[static_cast<size_t>(rowIdx)];
    AvatarConfig tmp = cfg;
    const ui::Color* cp = avatarColorPtrForSlot(tmp, def.colorSlot);
    if (def.kind == AvatarRowKind::LeftSkinPanel) {
        if (!cp) return 0;
        int idx = findClosestColorIndex(kSkinPalette, *cp);
        if (colorDistSq(kSkinPalette[static_cast<size_t>(idx)].color, *cp) == 0) return idx;
        return static_cast<int>(kSkinPalette.size()); // Custom HSL skin
    }
    if (def.kind == AvatarRowKind::CategoryWithColor) {
        const int nOpts = avatarOptionCountForRow(rowIdx);
        if (!cp) return nOpts;
        const auto& pal = avatarPaletteForSlot(def.colorSlot);
        int idx = findClosestColorIndex(pal, *cp);
        if (colorDistSq(pal[static_cast<size_t>(idx)].color, *cp) == 0) return nOpts + idx;
        return nOpts + 16; // Custom HSL color
    }
    return 0;
}

int avatarEquippedColForRow(const AvatarConfig& cfg, int rowIdx, bool preferColorZone = false) {
    if (rowIdx < 0 || rowIdx >= kAvatarTotalRowCount) return 0;
    const auto& def = kAvatarRows[static_cast<size_t>(rowIdx)];
    if (def.kind == AvatarRowKind::LeftSkinPanel) {
        return avatarEquippedColorColForRow(cfg, rowIdx);
    }
    if (def.kind == AvatarRowKind::CategoryWithColor && preferColorZone) {
        return avatarEquippedColorColForRow(cfg, rowIdx);
    }
    if (def.kind == AvatarRowKind::CategoryWithColor || def.kind == AvatarRowKind::CategoryOnly) {
        AvatarConfig tmp = cfg;
        const std::string* field = avatarStyleFieldForCategory(tmp, def.category);
        auto opts = avatarOptionsForCategory(def.category);
        if (field) {
            for (size_t i = 0; i < opts.size(); ++i) {
                if (opts[i]->id == *field) return static_cast<int>(i);
            }
        }
    }
    return 0;
}

void ensureAvatarRowInView(int rowIdx, int colIdx, int viewportH, int& scrollPx) {
    const int maxScroll = std::max(0, avatarGalleryTotalHeight() - viewportH);
    if (rowIdx >= 0 && rowIdx < kAvatarGalleryRowCount) {
        const int line = colIdx < avatarOptionCountForRow(rowIdx) ? colIdx / kAvatarCardsPerLine : 0;
        const int top = avatarRowTopY(rowIdx) + line * kAvatarCardPitch;
        const int bot = top + (line == 0 ? kAvatarUnifiedRowH : kAvatarCardPitch + 32);
        if (top - 8 < scrollPx) scrollPx = std::max(0, top - 8);
        if (bot + 8 > scrollPx + viewportH) scrollPx = std::min(maxScroll, bot + 8 - viewportH);
    }
    scrollPx = std::clamp(scrollPx, 0, maxScroll);
}


struct DesignRowDef {
    const char* title;
    const char* kind; // "floor", "wall", "winDecor", "" (Save)
    int colorSlot;    // 0=Floor, 1=Wall, 2=Curtain, -1=none
};

constexpr int kDesignCategoryRowCount = 3;
constexpr int kDesignSaveRowIdx = 3;
constexpr int kDesignTotalRowCount = 4;

constexpr std::array<DesignRowDef, kDesignTotalRowCount> kDesignRows = {{
    {"Piso / Chao",       "floor",    0},
    {"Parede",            "wall",     1},
    {"Janela & Cortina",  "winDecor", 2},
    {"Salvar Alteracoes", "",        -1},
}};

const std::vector<SurfaceOptionSpec>& designOptionsForKind(const std::string& kind) {
    if (kind == "floor") return floorPatternsCatalog();
    if (kind == "wall") return wallPatternsCatalog();
    return windowDecorsCatalog();
}

std::string* designStyleFieldForKind(RoomStyle& st, const std::string& kind) {
    if (kind == "floor") return &st.floorPattern;
    if (kind == "wall") return &st.wallPattern;
    if (kind == "winDecor") return &st.windowDecor;
    return nullptr;
}

ui::Color* designColorPtrForSlot(RoomStyle& st, int slot) {
    switch (slot) {
        case 0: return &st.floorColor;
        case 1: return &st.wallColor;
        case 2: return &st.curtainColor;
        default: return nullptr;
    }
}

const char* designColorPickerTitleForSlot(int slot) {
    switch (slot) {
        case 0: return "Cor Livre do Chao";
        case 1: return "Cor Livre da Parede";
        case 2: return "Cor Livre da Cortina";
        default: return "Cor Livre";
    }
}

int designItemCountForRow(int rowIdx) {
    if (rowIdx < 0 || rowIdx >= kDesignCategoryRowCount) return 1;
    const auto& def = kDesignRows[static_cast<size_t>(rowIdx)];
    const int nOpts = static_cast<int>(designOptionsForKind(def.kind).size());
    return std::max(1, nOpts) + 17; // N pattern thumbnails + 16 palette swatches + 1 HSL button
}

int designEquippedColForRow(const RoomStyle& st, int rowIdx, bool preferColorZone = false) {
    if (rowIdx < 0 || rowIdx >= kDesignCategoryRowCount) return 0;
    const auto& def = kDesignRows[static_cast<size_t>(rowIdx)];
    const auto& opts = designOptionsForKind(def.kind);
    const int nOpts = static_cast<int>(opts.size());
    RoomStyle tmp = st;
    if (preferColorZone) {
        const ui::Color* cp = designColorPtrForSlot(tmp, def.colorSlot);
        if (!cp) return nOpts;
        int idx = findClosestColorIndex(kRichPalette, *cp);
        if (colorDistSq(kRichPalette[static_cast<size_t>(idx)].color, *cp) == 0) return nOpts + idx;
        return nOpts + 16;
    }
    const std::string* field = designStyleFieldForKind(tmp, def.kind);
    if (field) {
        for (size_t i = 0; i < opts.size(); ++i) {
            if (opts[i].id == *field) return static_cast<int>(i);
        }
    }
    return 0;
}

ui::Rect cartModalRect(int cw, int ch, size_t count) {
    if (cw <= 1280) {
        int w = cw - 64;
        int h = std::min({ch - 130, 260 + 56 * std::clamp(static_cast<int>(count), 1, 9)});
        return {(cw - w) / 2, 84 + (ch - 98 - h) / 2, w, h};
    }
    int w = std::min(920, cw - 80);
    int h = std::min({640, ch - 160, 246 + 56 * std::clamp(static_cast<int>(count), 1, 7)});
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect trophyModalRect(int cw, int ch) {
    if (cw <= 1280) {
        return {16, 84, cw - 32, ch - 98};
    }
    int w = std::min(1080, cw - 80);
    int h = std::min(660, ch - 160);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect unoModalRect(int cw, int ch, bool compact43 = false) {
    if (compact43 && cw >= 1920) {
        return {240, 0, 1440, ch};
    }
    return {0, 0, cw, ch};
}

ui::Rect unoNewGameRect(int cw) {
    return {cw - 376, 22, 208, 48};
}

ui::Rect unoExitRect(int right) {
    return {right - 99, 7, 76, 64};
}

ui::Rect unoDeckRect(ui::Rect box, bool dual = false) {
    if (dual) return {box.x + box.w / 2 - 354, 306, 308, 420};
    return {box.x + box.w / 2 - 319, 214, 272, 370};
}

ui::Rect unoTopPileRect(ui::Rect box, bool dual = false) {
    if (dual) return {box.x + box.w / 2 + 46, 306, 308, 420};
    return {box.x + box.w / 2 + 47, 214, 272, 370};
}

ui::Rect unoBuyLabelRect(ui::Rect deck) {
    return {deck.x, deck.y + deck.h + 26, deck.w, 66};
}

// Absolute seat order is south, west, north, east. Never rotate for a viewer.
ui::Rect unoSeatRect(ui::Rect box, int seat, bool dual) {
    const int margin = box.w < 1600 ? 180 : 192;
    const int x = box.x + (seat == 1 || seat == 2 ? margin : box.w - margin);
    const int y = dual ? (seat >= 2 ? 286 : 846) : (seat >= 2 ? 265 : 584);
    const int radius = dual ? 76 : 65;
    return {x - radius, y - radius, radius * 2, radius * 2};
}

// Shared anchor for the full-size fan and public card animations.
ui::Rect unoFanRect(ui::Rect box, int seat, bool dual) {
    const auto avatar = unoSeatRect(box, seat, dual);
    return {avatar.x + avatar.w / 2 - 155, avatar.y + avatar.h / 2 - 136, 310, 122};
}

ui::Rect unoChoiceRect(int w, int h, bool right, bool result = false) {
    return {w / 2 + (right ? 14 : -398), h / 2 + (result ? 124 : 28), 384, 78};
}

struct UnoHandGeom {
    int cardW = 162;
    int cardH = 226;
    int step = 0;
    int startX = 0;
    int baseY = 0;
};

UnoHandGeom computeUnoHandGeom(ui::Rect box, int handCount) {
    UnoHandGeom G{};
    const int availW = box.w - 490;
    G.step = (handCount <= 1) ? G.cardW
                              : std::min(G.cardW + 12, (availW - G.cardW) / std::max(1, handCount - 1));
    const int totalW = (handCount == 0) ? 0 : (G.cardW + (handCount - 1) * G.step);
    G.startX = box.x + (box.w - totalW) / 2;
    G.baseY = box.y + box.h - G.cardH - 30;
    return G;
}

ui::Rect rackTvPanel(int w, int h) {
    const int width = std::min(680, w - 48);
    return {(w - width) / 2, (h - 334) / 2, width, 334};
}

ui::Rect rackTvRow(ui::Rect panel, int index) {
    return {panel.x + 24, panel.y + 69 + 78 * index, panel.w - 48, 64};
}

ui::Rect miniConsoleModalRect(int cw, int ch) {
    if (cw <= 1280) {
        int w = std::min(760, cw - 64);
        int h = std::min(560, ch - 140);
        return {(cw - w) / 2, 84 + (ch - 98 - h) / 2, w, h};
    }
    int w = std::min(640, cw - 80);
    int h = std::min(552, ch - 140);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

enum class MultiplayerLayout { Friends, ActiveRoom, RoomForm };

ui::Rect multiplayerModalRect(int cw, int ch, MultiplayerLayout layout = MultiplayerLayout::Friends) {
    const bool secondary = cw <= 1280;
    constexpr int top = 88;
    const int bottom = secondary ? 20 : 82;
    const int availableHeight = ch - top - bottom;
    const int width = layout == MultiplayerLayout::Friends ? 1120
                    : layout == MultiplayerLayout::RoomForm ? 760 : 640;
    const int height = layout == MultiplayerLayout::Friends ? 770
                     : layout == MultiplayerLayout::RoomForm ? 506 : 258;
    const int w = std::min(width, cw - (secondary ? 48 : 96));
    const int h = std::min(height, availableHeight);
    return {(cw - w) / 2, top + (availableHeight - h) / 2, w, h};
}

constexpr std::string_view kLoftRoomDigits = "1234567890";
constexpr size_t kLoftRoomCodeLength = 6;
constexpr size_t kLoftRoomPinMin = 4;
constexpr size_t kLoftRoomPinMax = 8;
constexpr int kLoftRoomKeyColumns = 5;

ui::Rect loftRoomFieldRect(ui::Rect box, bool pin, bool joining) {
    const int width = joining ? (box.w - 72) / 2 : box.w - 56;
    return {box.x + 28 + (pin && joining ? width + 16 : 0), box.y + 108, width, 56};
}

ui::Rect loftRoomKeyRect(ui::Rect box, int key) {
    constexpr int gap = 12;
    constexpr int height = 64;
    const int width = (box.w - 56 - (kLoftRoomKeyColumns - 1) * gap) / kLoftRoomKeyColumns;
    return {box.x + 28 + (key % kLoftRoomKeyColumns) * (width + gap),
            box.y + 192 + (key / kLoftRoomKeyColumns) * (height + gap), width, height};
}

ui::Rect loftRoomActionRect(ui::Rect box, int option) {
    const int width = (box.w - 72) / 2;
    return {box.x + 28 + option * (width + 16), box.y + box.h - 116, width, 52};
}

ui::Rect loftRoomLandingActionRect(ui::Rect box, int option) {
    auto button = loftRoomActionRect(box, option);
    button.y = box.y + 98;
    return button;
}

constexpr int kLoftFriendRowHeight = 64;
constexpr int kAddFriendRowHeight = 62;

ui::Rect friendSearchRect(ui::Rect box) {
    const int addW = box.w <= 960 ? 176 : 210;
    return {box.x + 28, box.y + 198, box.w - 56 - addW - 14, 48};
}

ui::Rect friendSearchClearRect(ui::Rect box) {
    const auto s = friendSearchRect(box);
    return {s.x + s.w - 42, s.y + 6, 36, 36};
}

ui::Rect friendAddBtnRect(ui::Rect box) {
    const int addW = box.w <= 960 ? 176 : 210;
    return {box.x + box.w - 28 - addW, box.y + 198, addW, 48};
}

ui::Rect loftFriendViewport(ui::Rect box) {
    return {box.x + 28, box.y + 260, box.w - 56, box.h - 308};
}

int loftFriendVisibleRows(ui::Rect box) {
    return std::max(1, (loftFriendViewport(box).h - 16) / kLoftFriendRowHeight);
}

ui::Rect loftFriendRow(ui::Rect box, int row) {
    const auto list = loftFriendViewport(box);
    return {list.x + 8, list.y + 8 + row * kLoftFriendRowHeight, list.w - 16, kLoftFriendRowHeight - 6};
}

ui::Rect loftFriendAcceptBtn(ui::Rect rowRect) {
    return {rowRect.x + rowRect.w - 244, rowRect.y + (rowRect.h - 38) / 2, 112, 38};
}

ui::Rect loftFriendRejectBtn(ui::Rect rowRect) {
    return {rowRect.x + rowRect.w - 122, rowRect.y + (rowRect.h - 38) / 2, 112, 38};
}

ui::Rect loftFriendActionBtn(ui::Rect rowRect) {
    return {rowRect.x + rowRect.w - 144, rowRect.y + (rowRect.h - 38) / 2, 132, 38};
}

ui::Rect addFriendModalRect(int cw, int ch) {
    const bool secondary = cw <= 1280;
    const int w = std::min(760, cw - (secondary ? 48 : 96));
    const int h = std::min(560, ch - (secondary ? 110 : 160));
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect addFriendInputRect(ui::Rect modal) {
    return {modal.x + 28, modal.y + 104, modal.w - 56 - 156 - 14, 48};
}

ui::Rect addFriendSearchBtnRect(ui::Rect modal) {
    return {modal.x + modal.w - 28 - 156, modal.y + 104, 156, 48};
}

ui::Rect addFriendResultsViewport(ui::Rect modal) {
    return {modal.x + 28, modal.y + 168, modal.w - 56, modal.h - 224};
}

int addFriendVisibleRows(ui::Rect modal) {
    return std::max(1, (addFriendResultsViewport(modal).h - 16) / kAddFriendRowHeight);
}

ui::Rect addFriendResultRow(ui::Rect modal, int row) {
    const auto list = addFriendResultsViewport(modal);
    return {list.x + 8, list.y + 8 + row * kAddFriendRowHeight, list.w - 16, kAddFriendRowHeight - 6};
}

ui::Rect addFriendResultActionBtn(ui::Rect rowRect) {
    return {rowRect.x + rowRect.w - 148, rowRect.y + (rowRect.h - 36) / 2, 136, 36};
}

std::string formatLastSeenText(bool online, int64_t lastSeenSec) {
    if (online) return loftText("Online agora");
    if (lastSeenSec <= 0) return loftText("Offline");
    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    const int64_t diff = std::max<int64_t>(0, nowSec - lastSeenSec);
    if (diff < 60) return loftText("Visto agora há pouco");
    if (diff < 3600) return loftFormatText("Visto há %1 min", std::to_string(diff / 60));
    if (diff < 86400) return loftFormatText("Visto há %1 h", std::to_string(diff / 3600));
    return loftFormatText("Visto há %1 d", std::to_string(diff / 86400));
}

ui::Rect allowLoftFriendsRow(ui::Rect box) {
    return {box.x + 28, box.y + 160, box.w - 56, 72};
}

ui::Rect matchIndicatorsRow(ui::Rect box) {
    return {box.x + 28, box.y + 244, box.w - 56, 52};
}

ui::Rect musicToggleRow(ui::Rect box) {
    return {box.x + 28, box.y + 306, box.w - 56, 52};
}

ui::Rect avatarNameRow(ui::Rect box) {
    return {box.x + 28, box.y + 368, box.w - 56, 56};
}

ui::Rect settingsModalRect(int cw, int ch) {
    if (cw <= 1280) {
        return {16, 84, cw - 32, ch - 98};
    }
    int w = std::min(920, cw - 80);
    int h = std::min(780, ch - 120);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

enum LoftMenuItem {
    LoftInventory, LoftDesign, LoftShop, LoftAvatarEditor, LoftMultiplayer,
    LoftDailyWheel, LoftSupport, LoftFeedback, LoftSettings, LoftExit, LoftMenuCount
};

constexpr std::array<const char*, LoftMenuCount> kLoftMenuLabels{
    "Inventário", "Design", "Loja do Loft", "Editar Avatar", "Multiplayer",
    "Roleta Diária", "Apoiar o Projeto", "Enviar Feedback", "Configurações", "Sair do Loft"
};

constexpr int kFeedbackMinChars = 5;
constexpr int kFeedbackMaxChars = 500;
constexpr int kFeedbackCategoryCount = 4;
constexpr int kFeedbackOskRows = 4;
constexpr int kFeedbackOskCols = 12;
constexpr int kFeedbackUtilCount = 6;

struct FeedbackCategoryDef {
    const char* id;
    const char* label;
    ui::Color accent;
};

constexpr std::array<FeedbackCategoryDef, kFeedbackCategoryCount> kFeedbackCategories = {{
    {"suggestion", "Sugestão", kEmerald},
    {"bug", "Problema / Bug", kDanger},
    {"balance", "Economia / Jogos", kGold},
    {"other", "Elogio / Outro", kAccentBlue},
}};

const char* feedbackOskKey(bool accents, bool shift, int row, int col) {
    static constexpr const char* kStdLower[kFeedbackOskRows][kFeedbackOskCols] = {
        {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "?"},
        {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "!", "@"},
        {"a", "s", "d", "f", "g", "h", "j", "k", "l", "ç", ".", ","},
        {"z", "x", "c", "v", "b", "n", "m", ":", ";", "/", "(", ")"},
    };
    static constexpr const char* kStdUpper[kFeedbackOskRows][kFeedbackOskCols] = {
        {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "?"},
        {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "!", "@"},
        {"A", "S", "D", "F", "G", "H", "J", "K", "L", "Ç", ".", ","},
        {"Z", "X", "C", "V", "B", "N", "M", ":", ";", "/", "(", ")"},
    };
    static constexpr const char* kAccLower[kFeedbackOskRows][kFeedbackOskCols] = {
        {"á", "à", "â", "ã", "é", "ê", "í", "ó", "ô", "õ", "ú", "ü"},
        {"ñ", "ç", "+", "=", "*", "%", "#", "&", "\"", "'", "[", "]"},
        {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "<", ">"},
        {".", ",", "!", "?", ":", ";", "-", "_", "/", "(", ")", "$"},
    };
    static constexpr const char* kAccUpper[kFeedbackOskRows][kFeedbackOskCols] = {
        {"Á", "À", "Â", "Ã", "É", "Ê", "Í", "Ó", "Ô", "Õ", "Ú", "Ü"},
        {"Ñ", "Ç", "+", "=", "*", "%", "#", "&", "\"", "'", "[", "]"},
        {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "<", ">"},
        {".", ",", "!", "?", ":", ";", "-", "_", "/", "(", ")", "$"},
    };
    const int r = std::clamp(row, 0, kFeedbackOskRows - 1);
    const int c = std::clamp(col, 0, kFeedbackOskCols - 1);
    if (accents) return shift ? kAccUpper[r][c] : kAccLower[r][c];
    return shift ? kStdUpper[r][c] : kStdLower[r][c];
}

int utf8CodepointCount(std::string_view text) {
    int count = 0;
    for (unsigned char ch : text) {
        if ((ch & 0xC0u) != 0x80u) ++count;
    }
    return count;
}

bool popLastUtf8Codepoint(std::string& text) {
    if (text.empty()) return false;
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0u) == 0x80u) {
        text.pop_back();
    }
    if (!text.empty()) text.pop_back();
    return true;
}

std::string sanitizeFeedbackText(std::string_view raw) {
    std::string filtered;
    filtered.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(raw[i]);
        if (ch == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') continue;
            filtered.push_back('\n');
        } else if (ch == '\n' || (ch >= 0x20u && ch != 0x7Fu)) {
            filtered.push_back(static_cast<char>(ch));
        }
    }
    std::string collapsed;
    collapsed.reserve(filtered.size());
    int consecutiveNewlines = 0;
    for (char ch : filtered) {
        if (ch == '\n') {
            if (++consecutiveNewlines <= 2) collapsed.push_back('\n');
        } else {
            consecutiveNewlines = 0;
            collapsed.push_back(ch);
        }
    }
    size_t first = 0;
    while (first < collapsed.size() && (collapsed[first] == ' ' || collapsed[first] == '\n')) ++first;
    size_t last = collapsed.size();
    while (last > first && (collapsed[last - 1] == ' ' || collapsed[last - 1] == '\n')) --last;
    std::string trimmed = collapsed.substr(first, last - first);
    while (utf8CodepointCount(trimmed) > kFeedbackMaxChars) {
        popLastUtf8Codepoint(trimmed);
    }
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\n')) {
        trimmed.pop_back();
    }
    return trimmed;
}

ui::Rect feedbackModalRect(int cw, int ch) {
    if (cw <= 1280) {
        return {16, 84, cw - 32, ch - 98};
    }
    const int w = std::min(1120, cw - 80);
    const int h = std::min(760, ch - 160);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

struct FeedbackModalLayout {
    ui::Rect box{};
    ui::Rect l1Pill{};
    ui::Rect r1Pill{};
    std::array<ui::Rect, kFeedbackCategoryCount> categories{};
    ui::Rect textBox{};
    std::array<std::array<ui::Rect, kFeedbackOskCols>, kFeedbackOskRows> oskKeys{};
    std::array<ui::Rect, kFeedbackUtilCount> utilButtons{};
    std::vector<ui::Rect> footerButtons{};
};

FeedbackModalLayout computeFeedbackLayout(int cw, int ch, bool hasSysKb,
                                          bool compact43 = false, bool dualScreen = false) {
    FeedbackModalLayout L{};
    if (compact43 && cw >= 1920) {
        // Fill the entire 4:3 visible viewport on top screen (240..1680 x 0..1080)
        L.box = {240, 0, 1440, ch};
    } else {
        L.box = feedbackModalRect(cw, ch);
    }
    const int innerX = L.box.x + 28;
    const int innerW = L.box.w - 56;

    const int catY = L.box.y + (compact43 ? 96 : 88);
    const int catH = compact43 ? 54 : 44;
    L.l1Pill = {innerX, catY + (catH - 36) / 2, 48, 36};
    L.r1Pill = {innerX + innerW - 48, catY + (catH - 36) / 2, 48, 36};
    const int catsStartX = innerX + 58;
    const int catsTotalW = innerW - 116;
    const int catGap = 10;
    const int catW = (catsTotalW - catGap * (kFeedbackCategoryCount - 1)) / kFeedbackCategoryCount;
    for (int i = 0; i < kFeedbackCategoryCount; ++i) {
        L.categories[static_cast<size_t>(i)] = {catsStartX + i * (catW + catGap), catY, catW, catH};
    }

    if (hasSysKb) {
        // Native system keyboard (Android single-screen or RG DS bottom screen):
        // no custom drawn OSK — expand textBox across the entire body!
        const int footerH = compact43 ? 64 : 56;
        const int footerY = L.box.y + L.box.h - footerH - (compact43 ? 52 : 48);
        const int tbY = catY + catH + 18;
        const int tbH = std::max(180, footerY - tbY - 20);
        L.textBox = {innerX, tbY, innerW, tbH};

        if (dualScreen) {
            const int fGap = 18;
            const int cancelW = innerW * 35 / 100;
            const int sendW = innerW - cancelW - fGap;
            L.footerButtons = {
                {innerX, footerY, cancelW, footerH},
                {innerX + cancelW + fGap, footerY, sendW, footerH},
            };
        } else {
            const int fGap = 14;
            const int cancelW = 240;
            const int sysW = 310;
            const int sendW = innerW - cancelW - sysW - fGap * 2;
            L.footerButtons = {
                {innerX, footerY, cancelW, footerH},
                {innerX + cancelW + fGap, footerY, sysW, footerH},
                {innerX + cancelW + fGap + sysW + fGap, footerY, sendW, footerH},
            };
        }
        return L;
    }

    L.textBox = {innerX, L.box.y + 146, innerW, 168};

    const int oskStartY = L.box.y + 328;
    const int keyH = 52;
    const int rowGap = 8;
    const int colGap = 8;
    const int keyW = (innerW - colGap * (kFeedbackOskCols - 1)) / kFeedbackOskCols;
    const int gridW = keyW * kFeedbackOskCols + colGap * (kFeedbackOskCols - 1);
    const int gridX = innerX + (innerW - gridW) / 2;
    for (int r = 0; r < kFeedbackOskRows; ++r) {
        for (int c = 0; c < kFeedbackOskCols; ++c) {
            L.oskKeys[static_cast<size_t>(r)][static_cast<size_t>(c)] = {
                gridX + c * (keyW + colGap),
                oskStartY + r * (keyH + rowGap),
                keyW,
                keyH,
            };
        }
    }

    const int utilY = oskStartY + kFeedbackOskRows * (keyH + rowGap) + 6; // box.y + 574
    const int utilH = 48;
    const int utilGap = 8;
    // Proportional widths across gridW
    static constexpr std::array<int, kFeedbackUtilCount> kWeights = {145, 165, 305, 140, 155, 110};
    int weightSum = 0;
    for (int w : kWeights) weightSum += w;
    const int availUtilW = gridW - utilGap * (kFeedbackUtilCount - 1);
    int curX = gridX;
    for (int i = 0; i < kFeedbackUtilCount; ++i) {
        int bw = (i == kFeedbackUtilCount - 1)
                     ? (gridX + gridW - curX)
                     : (availUtilW * kWeights[static_cast<size_t>(i)] / weightSum);
        L.utilButtons[static_cast<size_t>(i)] = {curX, utilY, bw, utilH};
        curX += bw + utilGap;
    }

    const int footerY = utilY + utilH + 18; // box.y + 640
    const int footerH = 54;
    const int fGap = 16;
    const int cancelW = 320;
    const int sendW = gridW - cancelW - fGap;
    L.footerButtons = {
        {gridX, footerY, cancelW, footerH},
        {gridX + cancelW + fGap, footerY, sendW, footerH},
    };
    return L;
}

struct DailyWheelSliceSpec {
    int index = 0;
    const char* title = "";
    const char* subtitle = "";
    const char* oddsLabel = "";
    const char* previewItemId = ""; // "" = gold, booster, or rare card custom emblem
    int goldAmount = 0;
    bool isBooster = false;
    bool isRareCard = false;
    ui::Color wedgeInner = 0;
    ui::Color wedgeOuter = 0;
    ui::Color accent = 0;
    float sweepDeg = 45.0f;
};

// Smooth proportional slice angles (total = 360 deg, min 20 deg floor for rare jackpot legibility)
static constexpr std::array<DailyWheelSliceSpec, 8> kDailyWheelSlices = {{
    {0, "+25 Gold",            "Moedas do Loft",    "34%",   "",           25, false, false, ui::rgba(51, 65, 85),   ui::rgba(30, 41, 59),   ui::rgba(251, 191, 36), 82.0f},
    {1, "Jogo de UM",          "Minigame do Loft",  "3,5%",  "game_uno",   0,  false, false, ui::rgba(154, 52, 18),  ui::rgba(124, 45, 18),  ui::rgba(251, 146, 60), 32.0f},
    {2, "+50 Gold",            "Moedas do Loft",    "22%",   "",           50, false, false, ui::rgba(30, 64, 115),  ui::rgba(23, 37, 84),   ui::rgba(251, 191, 36), 62.0f},
    {3, "Jogo de Poker",       "Minigame do Loft",  "3,5%",  "game_poker", 0,  false, false, ui::rgba(14, 116, 144), ui::rgba(21, 94, 117),  ui::rgba(56, 189, 248), 32.0f},
    {4, "Pacote TCG",          "8 cartas S01",      "20%",   "",           0,  true,  false, ui::rgba(109, 40, 217), ui::rgba(76, 29, 149),  ui::rgba(192, 132, 252), 58.0f},
    {5, "Mesa de TCG",         "Móvel raro",        "2%",    "table_tcg",  0,  false, false, ui::rgba(6, 95, 70),    ui::rgba(6, 78, 59),    ui::rgba(52, 211, 153), 26.0f},
    {6, "+75 Gold",            "Moedas do Loft",    "14%",   "",           75, false, false, ui::rgba(146, 64, 14),  ui::rgba(120, 53, 15),  ui::rgba(252, 211, 77), 48.0f},
    {7, "Espada Vorpal #080",  "Full-Art Exclusiva","1%",    "",           0,  false, true,  ui::rgba(159, 18, 57),  ui::rgba(136, 19, 55),  ui::rgba(251, 113, 133), 20.0f},
}};

constexpr float kWheelTwoPi = 6.28318530718f;
constexpr float kWheelDegToRad = kWheelTwoPi / 360.0f;

float dailyWheelSliceStartRad(int idx) {
    float deg = 0.0f;
    const int clamped = std::clamp(idx, 0, 7);
    for (int i = 0; i < clamped; ++i) deg += kDailyWheelSlices[static_cast<size_t>(i)].sweepDeg;
    return deg * kWheelDegToRad;
}

float dailyWheelSliceSpanRad(int idx) {
    return kDailyWheelSlices[static_cast<size_t>(std::clamp(idx, 0, 7))].sweepDeg * kWheelDegToRad;
}

float dailyWheelSliceCenterRad(int idx) {
    return dailyWheelSliceStartRad(idx) + 0.5f * dailyWheelSliceSpanRad(idx);
}

ui::Rect dailyWheelModalRect(int cw, int ch) {
    const int w = std::min(1260, cw - 80);
    const int h = std::min(770, ch - 168);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

struct DailyWheelBackdropCache {
    bool valid = false;
    int bw = 0;
    int bh = 0;
    bool compact43 = false;
    bool roomLightOn = false;
    std::vector<uint32_t> px;
};

DailyWheelBackdropCache& dailyWheelBackdropCache() {
    static DailyWheelBackdropCache s;
    return s;
}

struct UnoBackdropCache {
    ui::Image img;
    bool cachedDual = false;
};

UnoBackdropCache& unoBackdropCache() {
    static UnoBackdropCache s;
    return s;
}

struct DailyWheelLayout {
    ui::Rect box{};
    ui::Rect rightPanel{};
    int wheelCx = 0;
    int wheelCy = 0;
    int wheelRadius = 272;
    ui::Rect spinBtn{};
    ui::Rect closeBtn{};
    ui::Rect bannerBox{};
    ui::Rect openBoosterBtn{};
    std::array<ui::Rect, 8> legendCells{};
};

DailyWheelLayout computeDailyWheelLayout(int cw, int ch) {
    DailyWheelLayout L{};
    L.box = {0, 0, cw, ch};
    if (cw <= 1280) {
        L.closeBtn = {16, 13, 150, 46};
        L.wheelCx = 278;
        L.wheelCy = 420;
        L.wheelRadius = 200;
        L.spinBtn = {38, 706, 480, 74};
        L.rightPanel = {548, 90, cw - 564, ch - 106};
        const int innerX = L.rightPanel.x + 20;
        const int innerW = L.rightPanel.w - 40;
        L.bannerBox = {innerX, L.rightPanel.y + 62, innerW, 174};
        L.openBoosterBtn = {L.bannerBox.x + L.bannerBox.w - 214, L.bannerBox.y + 118, 198, 42};
        const int gridTopY = L.bannerBox.y + L.bannerBox.h + 44;
        const int colGap = 10;
        const int rowGap = 10;
        const int cellW = (innerW - colGap) / 2;
        const int cellH = std::max(84, (L.rightPanel.y + L.rightPanel.h - 18 - gridTopY - rowGap * 3) / 4);
        for (int i = 0; i < 8; ++i) {
            const int r = i / 2;
            const int c = i % 2;
            L.legendCells[static_cast<size_t>(i)] = {
                innerX + c * (cellW + colGap),
                gridTopY + r * (cellH + rowGap),
                cellW,
                cellH,
            };
        }
        return L;
    }
    L.closeBtn = {36, 22, 172, 44};

    L.wheelCx = 510;
    L.wheelCy = 510;
    L.wheelRadius = 276;
    L.spinBtn = {L.wheelCx - 256, 874, 512, 80};

    L.rightPanel = {1040, 136, 804, 830};
    const int innerX = L.rightPanel.x + 28;
    const int innerW = L.rightPanel.w - 56;
    L.bannerBox = {innerX, L.rightPanel.y + 28, innerW, 182};
    L.openBoosterBtn = {L.bannerBox.x + L.bannerBox.w - 224, L.bannerBox.y + 124, 204, 44};

    const int gridTopY = L.bannerBox.y + L.bannerBox.h + 54;
    const int colGap = 14;
    const int rowGap = 12;
    const int cellW = (innerW - colGap) / 2;
    const int cellH = std::max(96, (L.rightPanel.y + L.rightPanel.h - 28 - gridTopY - rowGap * 3) / 4);
    for (int i = 0; i < 8; ++i) {
        const int r = i / 2;
        const int c = i % 2;
        L.legendCells[static_cast<size_t>(i)] = {
            innerX + c * (cellW + colGap),
            gridTopY + r * (cellH + rowGap),
            cellW,
            cellH,
        };
    }
    return L;
}

LoftScreen::DailySpinReward parseDailySpinRewardJson(const json::Value& obj) {
    LoftScreen::DailySpinReward r{};
    if (!obj.isObject()) return r;
    r.valid = true;
    r.spinDay = obj["spinDay"].str();
    r.streak = static_cast<int>(obj["streak"].asInt(0));
    r.sliceIndex = std::clamp(static_cast<int>(obj["sliceIndex"].asInt(0)), 0, 7);
    r.kind = obj["kind"].str();
    r.rewardId = obj["rewardId"].str();
    r.amount = static_cast<int>(obj["amount"].asInt(0));
    if (obj["cards"].isArray()) {
        for (const auto& entry : obj["cards"].items()) {
            if (entry.isObject()) r.cards.push_back(entry["card"].str());
            else if (entry.isString()) r.cards.push_back(entry.str());
        }
    }
    // Reconcile visual sliceIndex against kDailyWheelSlices so rewards recorded before
    // a prize-table re-order NEVER highlight the wrong slice on the wheel or list!
    for (const auto& spec : kDailyWheelSlices) {
        if (r.kind == "booster" && spec.isBooster) {
            r.sliceIndex = spec.index;
            break;
        }
        if (r.kind == "card" && spec.isRareCard) {
            r.sliceIndex = spec.index;
            break;
        }
        if (r.kind == "gold" && spec.goldAmount > 0 && spec.goldAmount == r.amount) {
            r.sliceIndex = spec.index;
            break;
        }
        if (!r.rewardId.empty() && spec.previewItemId[0] != '\0' && r.rewardId == spec.previewItemId) {
            r.sliceIndex = spec.index;
            break;
        }
    }
    return r;
}

std::string formatCountdownHms(int totalSec) {
    totalSec = std::max(0, totalSec);
    const int h = totalSec / 3600;
    const int m = (totalSec % 3600) / 60;
    const int s = totalSec % 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, s);
    return buf;
}

std::string formatCountdownCompact(int totalSec) {
    totalSec = std::max(0, totalSec);
    const int h = totalSec / 3600;
    const int m = (totalSec % 3600) / 60;
    if (h > 0) return std::to_string(h) + "h " + (m < 10 ? "0" : "") + std::to_string(m) + "m";
    return std::to_string(std::max(1, m)) + "m";
}

std::string describeDailySpinRewardTitle(const LoftScreen::DailySpinReward& r) {
    if (!r.valid) return {};
    if (r.kind == "gold") {
        return "+" + std::to_string(r.amount) + " Gold";
    }
    if (r.kind == "booster") {
        return std::string(loftText("Pacote de Booster TCG")) + " (5)";
    }
    if (r.kind == "card") {
        return loftText("Espada Vorpal Runada #080 FA");
    }
    if (const FurnitureSpec* spec = findFurnitureSpec(r.rewardId)) {
        return loftText(spec->name);
    }
    return r.rewardId;
}

float cameraTopLeftXForFocus(float focusWorldX, float screenFocusX, float zoom) {
    return focusWorldX - screenFocusX / std::max(0.25f, zoom);
}

float cameraTopLeftYForFocus(float focusWorldY, float screenFocusY, float zoom) {
    return focusWorldY - screenFocusY / std::max(0.25f, zoom);
}

std::vector<const FurnitureSpec*> filterShopItems(int tab, bool online, const json::Value& hidden) {
    std::vector<const FurnitureSpec*> out;
    const int clamped = std::clamp(tab, 0, kShopTabCount - 1);
    for (const auto& s : furnitureCatalog()) {
        if (s.id == "tcg_booster_pack" || s.id == kKartCartridgeId) continue;
        if (online && hidden[s.id].asBool()) continue;
        if (clamped == 0 || static_cast<int>(furnitureShopCategory(s)) == clamped) {
            out.push_back(&s);
        }
    }
    if (online && (clamped == 0 || clamped == static_cast<int>(ShopCategory::Minigames))) {
        for (const auto& [id, spec] : arcadeFurniture())
            if (!hidden[id].asBool()) out.push_back(&spec);
    }
    if (online) {
        for (const auto& [id, spec] : dynamicFurniture()) {
            if (hidden[id].asBool()) continue;
            if (clamped == 0 || static_cast<int>(furnitureShopCategory(spec)) == clamped) {
                out.push_back(&spec);
            }
        }
    }
    return out;
}

std::vector<std::pair<std::string, int>> collectInventoryItems(const LoftMap& map) {
    std::vector<std::pair<std::string, int>> out;
    for (const auto& [id, count] : map.inventory()) {
        if (count > 0) {
            out.emplace_back(id, count);
        }
    }
    return out;
}

ui::Color unoCardColor(cards::CardColor c) {
    switch (c) {
        case cards::CardColor::Red:    return ui::rgba(220, 38, 38);
        case cards::CardColor::Blue:   return ui::rgba(37, 99, 235);
        case cards::CardColor::Green:  return ui::rgba(22, 163, 74);
        case cards::CardColor::Yellow: return ui::rgba(234, 179, 8);
        case cards::CardColor::Wild:   return ui::rgba(30, 41, 59);
    }
    return ui::rgba(30, 41, 59);
}

const char* unoColorLabelPt(cards::CardColor c) {
    switch (c) {
        case cards::CardColor::Red:    return loftText("Vermelho");
        case cards::CardColor::Blue:   return loftText("Azul");
        case cards::CardColor::Green:  return loftText("Verde");
        case cards::CardColor::Yellow: return loftText("Amarelo");
        case cards::CardColor::Wild:   return loftText("Coringa");
    }
    return "-";
}

cards::CardColor bestWildColorForHand(const std::vector<cards::Card>& hand, int excludeIdx) {
    std::array<int, 4> counts{0, 0, 0, 0};
    for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
        if (i == excludeIdx) continue;
        switch (hand[static_cast<size_t>(i)].color) {
            case cards::CardColor::Red:    ++counts[0]; break;
            case cards::CardColor::Blue:   ++counts[1]; break;
            case cards::CardColor::Green:  ++counts[2]; break;
            case cards::CardColor::Yellow: ++counts[3]; break;
            case cards::CardColor::Wild:   break;
        }
    }
    constexpr std::array<cards::CardColor, 4> kColors = {
        cards::CardColor::Red,
        cards::CardColor::Blue,
        cards::CardColor::Green,
        cards::CardColor::Yellow,
    };
    size_t best = 0;
    for (size_t i = 1; i < counts.size(); ++i) {
        if (counts[i] > counts[best]) best = i;
    }
    return kColors[best];
}

void drawUnoCardBox(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect box, const cards::Card& card,
                    bool playable, bool focused, bool dimUnplayable, bool drawText = true) {
    cards::drawStylizedUnoCardFace(c, fonts, box, card, playable, focused, dimUnplayable, drawText);
}

void drawUnoCardBack(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect box, bool drawText = true, int stackLayers = 0) {
    cards::drawStylizedUnoCardBack(c, fonts, box, stackLayers, drawText);
}

std::string transactionDisplayText(const std::string& source) {
    for (const char* prefix : {"Compra: ", "Venda: ", "Uso ativo: ", "Vitoria em minigame: "}) {
        if (!source.starts_with(prefix)) continue;
        std::string detail = source.substr(std::char_traits<char>::length(prefix));
        std::string suffix;
        if (const auto last = detail.rfind(" x"); last != std::string::npos &&
            detail.find_first_not_of("0123456789", last + 2) == std::string::npos) {
            suffix = detail.substr(last);
            detail.resize(last);
        }
        return std::string(loftText(prefix)) + loftText(detail) + suffix;
    }
    return loftText(source);
}

std::string unoSeatNamePt(const cards::UnoEngine& uno, int seat, int localSeat = 0) {
    return seat >= 0 && seat == localSeat ? loftText("Você") : uno.playerLabel(seat);
}

std::string unoSpecialCallout(const cards::UnoTurnEvent& ev) {
    if (ev.action != cards::UnoTurnAction::PlayCard && ev.action != cards::UnoTurnAction::DrawAndPlay) {
        return "";
    }
    switch (ev.card.type) {
        case cards::CardType::DrawTwo:      return "+2";
        case cards::CardType::WildDrawFour: return "+4";
        case cards::CardType::Skip:         return loftText("PULAR");
        case cards::CardType::Reverse:      return loftText("INV");
        case cards::CardType::WildChoice:   return loftText("CORINGA");
        case cards::CardType::Number0_9:    return "";
    }
    return "";
}

std::string unoEventBannerTitle(const cards::UnoEngine& uno, const cards::UnoTurnEvent& ev, int localSeat = 0) {
    const std::string actor = unoSeatNamePt(uno, ev.actingPlayer, localSeat);
    if (ev.action == cards::UnoTurnAction::DrawAndPass) {
        return actor + loftText(" comprou 1 carta e passou");
    }
    if (ev.action == cards::UnoTurnAction::DrawKeepTurn) {
        return actor + loftText(" comprou 1 carta jogável.");
    }
    if (ev.action == cards::UnoTurnAction::PassAfterDraw) {
        return actor + loftText(" passou a vez.");
    }
    if (ev.action == cards::UnoTurnAction::PassNoCards) {
        return actor + loftText(" passou (monte vazio)");
    }
    const std::string verb = (ev.action == cards::UnoTurnAction::DrawAndPlay) ? loftText(" comprou e jogou ") : loftText(" jogou ");
    std::string desc;
    if (ev.card.type == cards::CardType::WildChoice) {
        desc = std::string(loftText("Coringa -> ")) + unoColorLabelPt(ev.activeColorAfter);
    } else if (ev.card.type == cards::CardType::WildDrawFour) {
        desc = std::string("+4 -> ") + unoColorLabelPt(ev.activeColorAfter);
    } else {
        desc = std::string(unoColorLabelPt(ev.activeColorAfter)) + " " + ev.card.label();
    }
    std::string title = actor + verb + desc;
    if (ev.drawPenaltyCount > 0 && ev.affectedPlayer >= 0) {
        title += " (" + unoSeatNamePt(uno, ev.affectedPlayer, localSeat) + " +" + std::to_string(ev.drawPenaltyCount) + ")";
    } else if (ev.skipped && ev.affectedPlayer >= 0) {
        title += " (" + unoSeatNamePt(uno, ev.affectedPlayer, localSeat) + loftText(" pulado)");
    } else if (ev.reversed) {
        title += loftText(" (Inverteu!)");
    }
    return title;
}

std::string unoNextPlayerSubtitle(const cards::UnoEngine& uno, int nextPlayer, int localSeat = 0) {
    if (nextPlayer >= 0 && nextPlayer == localSeat) {
        return loftText("SUA VEZ");
    }
    if (nextPlayer >= 0) {
        return std::string(loftText("Próximo turno: ")) + uno.playerLabel(nextPlayer);
    }
    return "";
}

const char* facingLabelPt(Facing f) {
    switch (f) {
        case Facing::Down:  return "Frente";
        case Facing::Left:  return "Esquerda";
        case Facing::Up:    return "Costas";
        case Facing::Right: return "Direita";
    }
    return "Frente";
}

Facing rotateFacing(Facing f, int delta) {
    // Clockwise order: Down -> Left -> Up -> Right
    constexpr std::array<Facing, 4> kOrder = {Facing::Down, Facing::Left, Facing::Up, Facing::Right};
    int idx = 0;
    for (size_t i = 0; i < kOrder.size(); ++i) {
        if (kOrder[i] == f) {
            idx = static_cast<int>(i);
            break;
        }
    }
    int next = ((idx + delta) % 4 + 4) % 4;
    return kOrder[static_cast<size_t>(next)];
}

void drawTrophyArtBadge(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect box, const TrophyShowcaseSlot& slot) {
    if (slot.empty()) {
        c.fillRect(box, ui::rgba(255, 255, 255, 10), 12);
        c.strokeRect(box, ui::rgba(148, 163, 184, 70), 1, 12);
        const char* emptyTxt = "Vazio";
        int w = fonts.semibold.measure(emptyTxt, 16);
        fonts.semibold.draw(c, emptyTxt, box.x + (box.w - w) / 2, fonts.semibold.centeredY(box.y, box.h, 16), 16, kTextDim);
        return;
    }

    c.fillRect(box, slot.artBg, 12);
    c.strokeRect(box, slot.artAccent, 2, 12);

    float cx = static_cast<float>(box.x + box.w / 2);
    float cy = static_cast<float>(box.y + box.h / 2) - 4.0f;
    float r = static_cast<float>(std::min(box.w, box.h)) * 0.28f;

    // Stylized trophy cup inside the artwork box
    c.fillCircle(cx, cy - r * 0.15f, r * 0.72f, slot.artAccent);
    c.fillRect({static_cast<int>(cx - r * 0.72f), static_cast<int>(cy - r * 0.85f),
                static_cast<int>(r * 1.44f), static_cast<int>(r * 0.65f)},
               slot.artAccent, 4);
    c.strokeArc(cx - r * 0.7f, cy - r * 0.3f, r * 0.35f, 2.5f, 1.57f, 3.14f, slot.artAccent);
    c.strokeArc(cx + r * 0.7f, cy - r * 0.3f, r * 0.35f, 2.5f, -1.57f, 3.14f, slot.artAccent);
    c.fillRect({static_cast<int>(cx - 3), static_cast<int>(cy + r * 0.5f), 6, static_cast<int>(r * 0.5f)}, slot.artAccent, 2);
    c.fillRect({static_cast<int>(cx - r * 0.55f), static_cast<int>(cy + r * 0.95f),
                static_cast<int>(r * 1.1f), 5},
               slot.artAccent, 2);
}

void drawModeTag(ui::Canvas& c, const ui::Fonts& fonts, int x, int y, const std::string& label) {
    int px = 14;
    int w = fonts.bold.measure(label, px) + 20;
    ui::Rect pill{x, y, w, 28};
    c.fillRect(pill, ui::rgba(59, 130, 246, 40), 14);
    c.strokeRect(pill, ui::rgba(59, 130, 246, 170), 1, 14);
    fonts.bold.draw(c, label, pill.x + 10, fonts.bold.centeredY(pill.y, pill.h, px), px, ui::rgba(147, 197, 253));
}

} // namespace

LoftScreen::LoftScreen(const ui::Fonts& fonts) : fonts_(fonts) {
    cameraZoom_ = kNormalZoom;
    cameraX_ = cameraTopLeftXForFocus(12.5f * static_cast<float>(kTileSize), static_cast<float>(kVirtualW) * 0.5f, cameraZoom_);
    cameraY_ = cameraTopLeftYForFocus(5.4f * static_cast<float>(kTileSize),
                                      static_cast<float>(kTopBarH + (kVirtualH - kBottomHudH)) * 0.5f, cameraZoom_);
    resetUnoUiState(false);
}

struct LoftScreen::AsyncLayoutSave {
    std::string xuid;
    std::atomic<bool> done{false};
    json::Value reply;
    std::thread worker;
};

LoftScreen::~LoftScreen() {
    if (asyncLayoutSave_ && asyncLayoutSave_->worker.joinable()) {
        asyncLayoutSave_->worker.join();
    }
}

static void enterThroughDoor(LoftAvatar& avatar, const LoftMap& room) {
    avatar.resetPosition((room.width()/2 + 0.5f) * room.tileWidth(),
                         (room.height() - 1.5f) * room.tileHeight(), Facing::Up);
}

void LoftScreen::open(const std::string& profilePath, const std::string& gamertag, bool online) {
    profilePath_ = profilePath;
    isOpened_ = true;
    wantsClose_ = false;
    wantsHostTv_ = false;
    launchWaitingOnTv_ = false;
    pendingGuestRoom_.reset();
    guestEntryFadeAt_ = 0;
    resetRoomTvFocus();
    roomTvGameChannel_ = false;
    confirmExitOpen_ = false;
    wantsSmartGlassWebView_ = false;
    secondaryDirty_ = true;
    mode_ = Mode::Explore;
    lastUpdateMs_ = 0;
    unoWinAwarded_ = false;
    unoMatch_.clear();
    kartMatch_.clear();
    kartMatchStartedAtSec_ = 0;
    unoEngaged_ = false;
    kartEngaged_ = false;
    tcgEngaged_ = false;
    pendingKartSettlement_.reset();
    kartSettled_ = false;
    checkUnconfirmedKart_ = true;
    nextKartRetryMs_ = 0;
    kartRetryBackoffStep_ = 0;
    unoMatchElapsedSec_ = 0.0f;
    kartMatchElapsedSec_ = 0.0f;
    tcgMatchElapsedSec_ = 0.0f;
    pokerObjects_ = {};
    gifts_.reset();
    faqStore_.loadCache();
    faqSelectedIdx_ = 0;
    faqListScrollPx_ = 0;
    faqAnswerScrollPx_ = 0;
    lastFaqServerVersion_ = 0;
    pokerUi().setCompact43(compact43_);
    pokerUi().setDualScreen(dualScreen_);
    kartUi_.setCompact43(compact43_);
    kartUi_.setDualScreen(dualScreen_);
    toastText_.clear();
    toastUntilMs_ = 0;
    startMenuIdx_ = 0;
    loftRoomCode_.clear();
    privateLoftRoomActive_ = false;
    loftRoomDraft_.clear();
    loftRoomError_.clear();
    loftConnecting_.clear();
    loftRoomHosting_ = false;
    loftRoomWaiting_ = false;
    loftRoomForm_ = LoftRoomForm::None;
    loftRoomPin_.clear();
    loftRoomKey_ = 0;
    resetRoomPlay();
    loftGuestMap_.reset();
    setLoftGuestRoom({});
    miniConsoleIdx_ = 0;
    invFocusIdx_ = 0;
    carryingActive_ = false;
    carryingInventoryKey_.clear();
    carryingCatalogId_.clear();
    carryingPrimaryColor_ = 0;
    carryingSecondaryColor_ = 0;
    carryingUsesLeft_ = -1;
    carryingTx_ = 12;
    carryingTy_ = 8;
    carryingRot_ = 0;
    confirmSellOpen_ = false;
    confirmSellKey_.clear();
    confirmSellFocusBtn_ = 0;
    cart_.clear();
    cartFocusIdx_ = 0;
    previewFromDesign_ = false;
    previewKind_.clear();
    previewItemId_.clear();

    onlineContents_.clear();
    pendingConsumedKeys_.clear();
    committingOnlineEdit_ = false;
    onlineAccount_ = false;
    onlineGold_ = 0;
    goldCreditAccount_.clear();
    goldCreditBaseline_ = -1;
    seenGoldCredits_.clear();
    pendingGoldCredits_.clear();
    goldCreditStartMs_ = 0;
    tcgUi_.onlineBooster = {};
    tcgUi_.onlineWeeklyBuy = {};
    tcgUi_.clearServerWeeklyShop();
    tcgUi_.onlineSale = {};
    tcgUi_.beginVerifiedDuel = {};
    tcgUi_.finishVerifiedDuel = {};
    tcgUi_.onFirstHumanDuelAction = {};
    tcgUi_.claimTutorialReward = {};
    tcgUi_.setVerifiedMulliganEnabled(false);
    tcgUi_.onlinePvpAsyncRequest = {};
    tcgUi_.setOnlinePvpEnabled(false);
    pendingTcgOnline_.clear();
    tcgMatch_.clear();
    waitingForAccount_ = false;
    waitingSinceMs_ = 0;
    welcomeToastPending_ = online;
    map_.resetDefault();
    if (!profilePath_.empty()) {
        map_.loadFromFile(profilePath_);
    }
    map_.setRackConsoleSlotsAllowed(!online);
    if (online && gamertag.empty()) {
        map_.wallet().gamertag.clear();
    } else if (!gamertag.empty() && (online || gamertag != "Player" || map_.wallet().gamertag.empty())) {
        map_.wallet().gamertag = gamertag;
    }

    const bool clearedEntrance = !online && map_.clearSouthEntrance();
    enterThroughDoor(avatar_, map_);
    cameraZoom_ = kNormalZoom;
    cameraX_ = cameraTopLeftXForFocus(12.5f * static_cast<float>(kTileSize), static_cast<float>(kVirtualW) * 0.5f, cameraZoom_);
    cameraY_ = cameraTopLeftYForFocus(5.4f * static_cast<float>(kTileSize),
                                      static_cast<float>(kTopBarH + (kVirtualH - kBottomHudH)) * 0.5f, cameraZoom_);

    savedRoomStyle_ = map_.roomStyle();
    draftRoomStyle_ = savedRoomStyle_;
    savedAvatarCfg_ = map_.avatarConfig();
    draftAvatarCfg_ = savedAvatarCfg_;
    uno() = cards::UnoEngine{};
    unoWinAwarded_ = false;
    unoVerifiedGold_ = 0;
    resetUnoUiState(false);
    pendingDailySpin_.reset();
    pendingDailySpinSnapshot_ = {};
    dailySpinState_ = {};
    dailySpinPhase_ = DailySpinPhase::Idle;
    dailySpinResult_ = {};
    dailyWheelAngleRad_ = 0.0f;
    dailyWheelStartAngleRad_ = 0.0f;
    dailyWheelTargetAngleRad_ = 0.0f;
    dailySpinElapsedSec_ = 0.0f;
    dailySpinDurationSec_ = 2.8f;
    dailySpinFocusBtn_ = 0;
    dailySpinErrorMsg_.clear();
    onlineAccount_ = online;
    waitingForAccount_ = online;
    if (online) {
        bindOnlineTcgCallbacks();
    }

    if (!online) {
        if (clearedEntrance && saveProfile())
            showToast(loftText("Entrada liberada. Móveis devolvidos ao inventário."));
        else
            showToast(loftText("Bem-vindo ao PSBox Loft!"));
        openAvatarEditorOnFirstVisit();
    }
}

void LoftScreen::trackGoldCredits(const json::Value& snapshot) {
    const auto& credits = snapshot["goldCredits"];
    if (!credits.isArray()) return;

    const std::string xuid = snapshot["xuid"].str();
    if (xuid != goldCreditAccount_) {
        goldCreditAccount_ = xuid;
        goldCreditBaseline_ = -1;
        seenGoldCredits_.clear();
        pendingGoldCredits_.clear();
        goldCreditStartMs_ = 0;
    }
    const bool isBaseline = goldCreditBaseline_ < 0;
    if (isBaseline) goldCreditBaseline_ = 0;
    for (const auto& credit : credits.items()) {
        const std::string receipt = credit["id"].str();
        const auto amount = credit["amount"].asInt();
        const auto earnedAt = credit["earnedAt"].asInt();
        if (receipt.empty() || amount <= 0 || amount > std::numeric_limits<int>::max() || earnedAt <= 0) continue;
        if (isBaseline) {
            goldCreditBaseline_ = std::max(goldCreditBaseline_, earnedAt);
            seenGoldCredits_.insert(receipt);
        } else if (earnedAt >= goldCreditBaseline_ && seenGoldCredits_.insert(receipt).second) {
            pendingGoldCredits_.push_back(static_cast<int>(amount));
        }
    }
}

void LoftScreen::applyOnlineSnapshot(const json::Value& snapshot) {
    secondaryDirty_ = true;
    onlineAccount_ = true;
    bindOnlineTcgCallbacks();
    const bool wasWaiting = waitingForAccount_;
    const int prevOnlineGold = onlineGold_;
    updateArcadeCatalog(snapshot["arcades"]);
    const int64_t newDynVer = snapshot["dynamicCatalogVersion"].asInt(0);
    if (newDynVer != lastDynamicCatalogVersion_) {
        lastDynamicCatalogVersion_ = newDynVer;
        auto dynFetch = kartSettlementWriter ? kartSettlementWriter : onlineWriter;
        if (dynFetch) dynamic_media::refresh(dynFetch);
    }
    if (snapshot["accountId"].isNumber()) {
        map_.wallet().accountId = static_cast<int>(snapshot["accountId"].asInt(-1));
    }
    if (snapshot["avatarName"].isString()) {
        map_.wallet().avatarName = snapshot["avatarName"].str();
    }
    const int64_t newFaqVer = snapshot["faqVersion"].asInt(0);
    if (newFaqVer > 0 && newFaqVer != lastFaqServerVersion_) {
        lastFaqServerVersion_ = newFaqVer;
        if (auto faqFetch = kartSettlementWriter ? kartSettlementWriter : onlineWriter) {
            faqStore_.syncIfNeeded(lastFaqServerVersion_, faqFetch, false);
        }
    }
    lastSnapshot_ = snapshot;
    waitingForAccount_ = snapshot.isNull();
    tcgUi_.setVerifiedMulliganEnabled(!onlineAccount_ || lastSnapshot_["tcgMulligan"].asBool(false));
    if (!onlineAccount_) {
        tcgUi_.claimTutorialReward = {};
    }
    tcgUi_.setOnlinePvpEnabled(onlineAccount_ && !waitingForAccount_ &&
                               (static_cast<bool>(kartSettlementWriter) || static_cast<bool>(onlineWriter)));
    if (waitingForAccount_) {
        if (!wasWaiting) waitingSinceMs_ = lastUpdateMs_;
        gifts_.syncOnlineSnapshot({});
        onlineContents_.clear();
        onlineGold_ = 0;
        dailySpinState_ = {};
        carryingActive_ = false;
        carryingInventoryKey_.clear();
        carryingCatalogId_.clear();
        carryingPrimaryColor_ = 0;
        carryingSecondaryColor_ = 0;
        carryingUsesLeft_ = -1;
        confirmSellOpen_ = false;
        confirmSellKey_.clear();
        confirmSellFocusBtn_ = 0;
        colorPickerOpen_ = false;
        mode_ = Mode::Explore;
        return;
    }
    map_.setRackConsoleSlotsAllowed(snapshot["rackConsoleSlots"].asBool(false));
    if (mode_ == Mode::ShopPreview && previewKind_ == "furn" &&
        snapshot["shopHiddenItems"][previewItemId_].asBool()) {
        colorPickerOpen_ = false;
        mode_ = Mode::Shop;
        showToast(loftText("Este item saiu da loja."));
    }
    waitingSinceMs_ = 0;
    if (!snapshot["xuid"].str().empty()) {
        if (wasWaiting) {
            checkUnconfirmedKart_ = true;
            kartRetryBackoffStep_ = 0;
        }
        // Receiving an online snapshot proves connectivity is up: allow any
        // pending unconfirmed Kart replay to retry immediately on next tick.
        if (checkUnconfirmedKart_) nextKartRetryMs_ = 0;
    }
    onlineGold_ = static_cast<int>(snapshot["gold"].asInt());
    map_.wallet().gold = onlineGold_;
    pokerObjects_.syncOnlineSnapshot(snapshot);
    gifts_.syncOnlineSnapshot(snapshot);
    if (snapshot["passiveGoldToday"].isNumber()) {
        map_.wallet().passiveGoldEarnedToday = static_cast<int>(
            std::clamp<int64_t>(snapshot["passiveGoldToday"].asInt(0), 0, kPassiveDailyGoldCap));
        map_.wallet().passiveGoldUtcDate = LoftMap::currentUtcDateString();
        if (map_.wallet().passiveGoldEarnedToday >= kPassiveDailyGoldCap) {
            map_.wallet().activeGoldRemainderSeconds = 0;
        }
    }
    if (snapshot["minigameGoldToday"].isNumber()) {
        map_.wallet().minigameGoldEarnedToday = static_cast<int>(
            std::clamp<int64_t>(snapshot["minigameGoldToday"].asInt(0), 0, kMinigameDailyGoldCap));
        map_.wallet().minigameGoldUtcDate = LoftMap::currentUtcDateString();
    }
    if (snapshot["dailySpin"].isObject()) {
        const auto& ds = snapshot["dailySpin"];
        dailySpinState_.canSpin = ds["canSpin"].asBool(false);
        dailySpinState_.spinDay = ds["spinDay"].str();
        dailySpinState_.streak = static_cast<int>(ds["streak"].asInt(0));
        dailySpinState_.nextResetSec = std::max(0, static_cast<int>(ds["nextResetSec"].asInt(0)));
        dailySpinState_.syncedAtMs = lastUpdateMs_;
        dailySpinState_.lastReward = parseDailySpinRewardJson(ds["lastReward"]);
    }
    tcgUi_.syncExternalGold(onlineGold_);
    trackGoldCredits(snapshot);
    if (snapshot["transactions"].isArray()) {
        map_.wallet().transactions.clear();
        for (const auto& tx : snapshot["transactions"].items()) {
            if (!tx.isObject()) continue;
            map_.wallet().transactions.push_back(TransactionRecord{
                tx["date"].str(),
                tx["description"].str(),
                static_cast<int>(tx["delta"].asInt()),
                Currency::Gold
            });
        }
    }
    if (!wasWaiting && !committingOnlineEdit_ && onlineGold_ - prevOnlineGold >= 100) {
        const std::string creditMsg = "+" + formatIntDots(onlineGold_ - prevOnlineGold) + " Gold creditados na sua conta!";
        showToast(creditMsg, 5000);
        if (mode_ == Mode::TcgGame) {
            tcgUi_.showExternalNotice(creditMsg, 5.0f);
        }
    }
    // A presence tick that only changes Gold must not interrupt a duel or a deck edit.
    const auto contents = snapshot["placements"].dump() + snapshot["inventory"].dump() +
                          snapshot["collection"].dump() + snapshot["decks"].dump() + snapshot["revision"].dump() +
                          snapshot["avatarConfig"].dump() + snapshot["avatarSync"].dump() +
                          snapshot["trophyShowcase"].dump() + snapshot["style"].dump() + snapshot["unlocks"].dump() +
                          snapshot["tcgTutorialCompleted"].dump();
    if (contents == onlineContents_) {
        if (welcomeToastPending_) {
            welcomeToastPending_ = false;
            if (toastText_.empty()) showToast(loftText("Bem-vindo ao PSBox Loft!"));
        }
        return;
    }
    onlineContents_ = contents;
    auto& inventory = map_.inventory();
    inventory.clear();
    for (const auto& [id, count] : snapshot["inventory"].members())
        inventory[id] = static_cast<int>(count.asInt());
    auto& placed = map_.placedItems();
    placed.clear();
    for (const auto& row : snapshot["placements"].items()) {
        PlacedItem item;
        item.uid = row["instance"].str();
        const auto key = row["item"].str();
        decodeFurnitureVariantKey(key, item.catalogId, item.primaryColor, item.secondaryColor);
        item.rot = static_cast<int>(row["rot"].asInt());
        item.tx = static_cast<int>(row["x"].asInt());
        item.ty = static_cast<int>(row["y"].asInt());
        item.parentUid = row["surface"].str();
        item.onSurface = !item.parentUid.empty();
        item.inRackConsoleSlot = item.onSurface && isConsolePropId(item.catalogId) &&
                                 row["slot"].asString() == kRackConsoleSlot;
        item.usesLeft = row.has("usesLeft") && row["usesLeft"].isNumber() ? static_cast<int>(row["usesLeft"].asInt()) : -1;
        item.closed = row["closed"].asBool(false);
        placed.push_back(item);
        // Server inventory counts owned copies, drawer counts unplaced copies.
        map_.addInventory(key, -1);
    }
    map_.rebuildColliders();
    const int prevWins = map_.tcgProfile().wins;
    const int prevLosses = map_.tcgProfile().losses;
    tcg::TcgProfile profile;
    profile.starterGranted = true;
    profile.wins = prevWins;
    profile.losses = prevLosses;
    profile.packsOpened = static_cast<int>(snapshot["packsOpened"].asInt());
    if (snapshot["tcgTutorialCompleted"].isArray()) {
        for (const auto& lid : snapshot["tcgTutorialCompleted"].items()) {
            const std::string s = lid.str();
            if (!s.empty() &&
                std::find(profile.tutorialCompletedLessons.begin(), profile.tutorialCompletedLessons.end(), s) ==
                    profile.tutorialCompletedLessons.end()) {
                profile.tutorialCompletedLessons.push_back(s);
            }
        }
    }
    tcgUi_.setVerifiedMulliganEnabled(snapshot["tcgMulligan"].asBool(false));
    for (const auto& [id, count] : snapshot["collection"].members()) {
        const auto card = cardVariant(id);
        profile.collection.push_back({card.cardId, card.foil, card.fullArt, static_cast<int>(count.asInt())});
    }
    for (const auto& row : snapshot["decks"].items()) {
        tcg::TcgDeck deck;
        deck.name = row["name"].str();
        if (row["order"].isArray()) {
            for (const auto& id : row["order"].items()) deck.cards.push_back(cardVariant(id.str()));
        } else {
            for (const auto& [id, count] : row["cards"].members())
                deck.cards.insert(deck.cards.end(), count.asInt(), cardVariant(id));
        }
        profile.decks.push_back(std::move(deck));
    }
    profile.activeDeckIdx = static_cast<int>(snapshot["activeDeck"].asInt());
    if (snapshot["tcgWeeklyShop"].isObject()) {
        const auto& ws = snapshot["tcgWeeklyShop"];
        tcg::TcgWeeklyShopState wsState;
        wsState.weekIndex = ws["weekIndex"].asInt(0);
        wsState.weekKey = ws["weekKey"].str();
        wsState.setId = ws["setId"].str("S01");
        wsState.themeId = ws["themeId"].str("flame");
        const char* srcTitle = tcg::TcgCatalog::weeklyThemeSourceTitle(
            wsState.themeId, &wsState.themeElement, &wsState.themeAllElements);
        wsState.themeTitle = tcg::tcgText(srcTitle);
        wsState.renewsAt = ws["renewsAt"].asInt(0);
        profile.weeklyShopWeekKey = wsState.weekKey;
        profile.weeklyShopBought = {false, false, false};
        if (ws["items"].isArray()) {
            for (const auto& item : ws["items"].items()) {
                if (!item.isObject()) continue;
                const int slot = static_cast<int>(item["slot"].asInt(-1));
                if (slot < 0 || slot >= tcg::kWeeklyShopSlotCount) continue;
                tcg::TcgWeeklyShopItem it;
                it.slot = slot;
                it.cardId = item["card"].str();
                it.rarity = tcg::parseTcgRarity(item["rarity"].str("common"));
                it.priceGold = static_cast<int>(item["price"].asInt(slot == 0 ? 35 : (slot == 1 ? 90 : 250)));
                it.bought = item["bought"].asBool(false);
                wsState.items[static_cast<size_t>(slot)] = std::move(it);
                profile.weeklyShopBought[static_cast<size_t>(slot)] = wsState.items[static_cast<size_t>(slot)].bought;
            }
        }
        tcgUi_.syncServerWeeklyShop(wsState);
    } else {
        tcgUi_.clearServerWeeklyShop();
    }
    map_.tcgProfile() = std::move(profile);
    const auto& style = snapshot["style"];
    if (style.isObject()) {
        auto& room = map_.roomStyle();
        room.floorPattern = style["floorPattern"].str();
        room.wallPattern = style["wallPattern"].str();
        room.windowDecor = style["windowDecor"].str();
        room.floorColor = static_cast<ui::Color>(style["floorColor"].asInt());
        room.wallColor = static_cast<ui::Color>(style["wallColor"].asInt());
        room.curtainColor = static_cast<ui::Color>(style["curtainColor"].asInt());
        map_.wallet().roomLightOn = style["roomLightOn"].asBool();
        savedRoomStyle_ = room;
        if (mode_ != Mode::Design &&
            !(mode_ == Mode::ShopPreview && previewFromDesign_) &&
            !(mode_ == Mode::Cart && cartReturnMode_ == Mode::Design)) {
            draftRoomStyle_ = savedRoomStyle_;
        }
    }
    map_.resetUnlocksToDefault();
    for (const auto& unlock : snapshot["unlocks"].items()) {
        auto key = unlock.str();
        auto sep = key.find(':');
        if (sep == std::string::npos) continue;
        auto kind = key.substr(0, sep);
        auto id = key.substr(sep + 1);
        if (kind == "outfit_all") map_.unlockOutfitAllColors(id);
        else map_.unlockOption(kind, id);
    }
    map_.applyAvatarJson(snapshot["avatarConfig"]);
    savedAvatarCfg_ = map_.avatarConfig();
    if (mode_ != Mode::AvatarEditor &&
        !(mode_ == Mode::Cart && cartReturnMode_ == Mode::AvatarEditor)) {
        draftAvatarCfg_ = savedAvatarCfg_;
    }
    if (snapshot["trophyShowcase"].isArray()) {
        map_.trophyShowcase().fill(TrophyShowcaseSlot{});
        const auto& arr = snapshot["trophyShowcase"].items();
        const size_t n = std::min(arr.size(), map_.trophyShowcase().size());
        for (size_t i = 0; i < n; ++i) {
            const auto& slot = arr[i];
            if (!slot.isObject()) continue;
            TrophyShowcaseSlot ts;
            ts.achievementId = slot["achievementId"].str();
            ts.gameTitle = slot["gameTitle"].str();
            ts.achievementTitle = slot["achievementTitle"].str();
            ts.tier = slot["tier"].str();
            ts.artBg = static_cast<ui::Color>(slot["artBg"].asInt());
            ts.artAccent = static_cast<ui::Color>(slot["artAccent"].asInt());
            map_.trophyShowcase()[i] = std::move(ts);
        }
    }
    savedEdit_ = editableState();
    if (mode_ == Mode::TcgGame) {
        tcgUi_.syncExternalProfile(map_.tcgProfile());
        tcgUi_.syncExternalGold(displayedGold());
    }
    if (!repairingEntrance_ && map_.clearSouthEntrance()) {
        repairingEntrance_ = true;
        if (saveProfile())
            showToast(loftText("Entrada liberada. Móveis devolvidos ao inventário."));
        else
            map_.clearSouthEntrance(); // Keep this visit playable when the NAS rejects the write.
        repairingEntrance_ = false;
    }
    if (welcomeToastPending_) {
        welcomeToastPending_ = false;
        if (toastText_.empty()) {
            showToast(loftText("Bem-vindo ao PSBox Loft!"));
        }
    }
    if (wasWaiting) openAvatarEditorOnFirstVisit();
}

void LoftScreen::close() {
    flushAsyncLayoutSave();
    pokerObjects_.forceCloseAllStakes(*this, "loft_closed");
    flushPendingDailySpinSnapshot();
    setLoftGuestRoom({});
    isOpened_ = false;
    wantsClose_ = false;
    wantsHostTv_ = false;
    launchWaitingOnTv_ = false;
    pendingGuestRoom_.reset();
    guestEntryFadeAt_ = 0;
    resetRoomTvFocus();
    resetTouchDrag();
    roomTvGameChannel_ = false;
    pendingConsumedKeys_.clear();
    carryingActive_ = false;
    carryingInventoryKey_.clear();
    carryingCatalogId_.clear();
    carryingPrimaryColor_ = 0;
    carryingSecondaryColor_ = 0;
    carryingUsesLeft_ = -1;
    confirmSellOpen_ = false;
    confirmSellKey_.clear();
    confirmSellFocusBtn_ = 0;
    colorPickerOpen_ = false;
    mode_ = Mode::Explore;
}

static json::Value roomStyleJson(const RoomStyle& room, bool lightOn) {
    auto style = json::Value::object();
    style.set("floorPattern", room.floorPattern);
    style.set("floorColor", int64_t(room.floorColor));
    style.set("wallPattern", room.wallPattern);
    style.set("wallColor", int64_t(room.wallColor));
    style.set("windowDecor", room.windowDecor);
    style.set("curtainColor", int64_t(room.curtainColor));
    style.set("roomLightOn", lightOn);
    return style;
}

json::Value LoftScreen::loftRoomPublicSnapshot() const {
    json::Value state = json::Value::object();
    auto placements = json::Value::array();
    for (const auto& item : map_.placedItems()) {
        auto row = json::Value::object();
        row.set("instance", item.uid);
        row.set("item", encodeFurnitureVariantKey(item.catalogId, item.primaryColor, item.secondaryColor));
        row.set("x", item.tx);
        row.set("y", item.ty);
        row.set("rot", item.rot);
        row.set("surface", item.onSurface ? json::Value(item.parentUid) : json::Value{});
        if (item.inRackConsoleSlot) row.set("slot", kRackConsoleSlot);
        if (item.usesLeft >= 0) row.set("usesLeft", item.usesLeft);
        if (item.closed) row.set("closed", true);
        placements.push(std::move(row));
    }
    state.set("placements", std::move(placements));
    state.set("style", roomStyleJson(map_.roomStyle(), map_.wallet().roomLightOn));
    return state;
}

json::Value LoftScreen::editableState() const {
    auto state = loftRoomPublicSnapshot();
    auto decks = json::Value::array();
    for (const auto& deck : map_.tcgProfile().decks) {
        auto row = json::Value::object();
        row.set("name", deck.name);
        auto counts = json::Value::object();
        auto order = json::Value::array();
        for (const auto& card : deck.cards) {
            const auto key = card.cardId + (card.fullArt ? "@fullart" : card.foil ? "@foil" : "");
            counts.set(key, counts[key].asInt() + 1);
            order.push(key);
        }
        row.set("order", std::move(order));
        row.set("cards", std::move(counts));
        decks.push(std::move(row));
    }
    state.set("decks", std::move(decks));
    state.set("activeDeck", map_.tcgProfile().activeDeckIdx);
    auto trophyArr = json::Value::array();
    for (const auto& slot : map_.trophyShowcase()) {
        auto ts = json::Value::object();
        ts.set("achievementId", slot.achievementId);
        ts.set("gameTitle", slot.gameTitle);
        ts.set("achievementTitle", slot.achievementTitle);
        ts.set("tier", slot.tier);
        ts.set("artBg", static_cast<int64_t>(slot.artBg));
        ts.set("artAccent", static_cast<int64_t>(slot.artAccent));
        trophyArr.push(std::move(ts));
    }
    state.set("trophyShowcase", std::move(trophyArr));
    if (lastSnapshot_["avatarSync"].asBool()) state.set("avatarConfig", map_.avatarJson());
    return state;
}

bool LoftScreen::commitOnlineEdit(json::Value edit) {
    flushAsyncLayoutSave();
    edit.set("revision", lastSnapshot_["revision"].asInt());
    committingOnlineEdit_ = true;
    auto reply = onlineWriter ? onlineWriter(std::move(edit)) : json::Value{};
    bool ok = reply.has("revision");
    onlineContents_.clear();
    applyOnlineSnapshot(ok ? reply : json::Value(lastSnapshot_));
    committingOnlineEdit_ = false;
    if (!ok) showToast(loftText("Alteração não confirmada pelo servidor."));
    return ok;
}

void LoftScreen::queueAsyncLayoutSave() {
    if (!isOpened_) return;
    if (!onlineAccount_) {
        if (!profilePath_.empty()) map_.saveToFile(profilePath_);
        return;
    }
    if (waitingForAccount_ || !kartSettlementWriter) {
        saveProfile();
        return;
    }
    if (asyncLayoutSave_) {
        // Another layout save is already in flight; coalesce the next diff once it finishes.
        asyncLayoutDirty_ = true;
        return;
    }
    const auto current = editableState();
    auto edit = json::Value::object();
    for (const auto& [key, value] : current.members()) {
        if (value.dump() != savedEdit_[key].dump()) edit.set(key, value);
    }
    if (!pendingConsumedKeys_.empty()) {
        auto consumed = json::Value::array();
        for (const auto& k : pendingConsumedKeys_) consumed.push(k);
        edit.set("consumed", std::move(consumed));
        edit.set("placements", current["placements"]);
        pendingConsumedKeys_.clear();
    }
    if (edit.members().empty()) return;
    edit.set("revision", lastSnapshot_["revision"].asInt());
    auto save = std::make_shared<AsyncLayoutSave>();
    save->xuid = lastSnapshot_["xuid"].str();
    try {
        save->worker = std::thread([writer = kartSettlementWriter, req = std::move(edit), save]() mutable {
            try {
                save->reply = writer(std::move(req));
            } catch (...) {
            }
            save->done.store(true, std::memory_order_release);
        });
        asyncLayoutSave_ = std::move(save);
        asyncLayoutDirty_ = false;
    } catch (const std::system_error&) {
        saveProfile();
    }
}

void LoftScreen::pollAsyncLayoutSave() {
    if (!asyncLayoutSave_ || !asyncLayoutSave_->done.load(std::memory_order_acquire)) return;
    auto save = std::move(asyncLayoutSave_);
    if (save->worker.joinable()) save->worker.join();
    if (!onlineAccount_ || lastSnapshot_["xuid"].str() != save->xuid) {
        asyncLayoutDirty_ = false;
        return;
    }
    const bool ok = save->reply.has("revision");
    if (ok) {
        if (asyncLayoutDirty_) {
            // Preserve newer local furniture edits: only advance the server revision and immediately
            // fire the coalesced edit so the local room never snaps back visually.
            lastSnapshot_.set("revision", save->reply["revision"].asInt());
            if (acceptKartSettlementSnapshot) acceptKartSettlementSnapshot(save->reply);
            asyncLayoutDirty_ = false;
            queueAsyncLayoutSave();
            return;
        }
        onlineContents_.clear();
        if (!acceptKartSettlementSnapshot || acceptKartSettlementSnapshot(save->reply)) {
            applyOnlineSnapshot(save->reply);
        }
    } else {
        asyncLayoutDirty_ = false;
        showToast(loftText("Alteração não confirmada pelo servidor."));
    }
}

void LoftScreen::flushAsyncLayoutSave() {
    if (!asyncLayoutSave_) {
        if (asyncLayoutDirty_) {
            asyncLayoutDirty_ = false;
            saveProfile();
        }
        return;
    }
    auto save = std::move(asyncLayoutSave_);
    if (save->worker.joinable()) save->worker.join();
    if (onlineAccount_ && lastSnapshot_["xuid"].str() == save->xuid && save->reply.has("revision")) {
        if (asyncLayoutDirty_) {
            lastSnapshot_.set("revision", save->reply["revision"].asInt());
            if (acceptKartSettlementSnapshot) acceptKartSettlementSnapshot(save->reply);
        } else {
            onlineContents_.clear();
            if (!acceptKartSettlementSnapshot || acceptKartSettlementSnapshot(save->reply)) {
                applyOnlineSnapshot(save->reply);
            }
        }
    }
    if (asyncLayoutDirty_) {
        asyncLayoutDirty_ = false;
        saveProfile();
    }
}

void LoftScreen::computeCarryBoundsFor(const std::string& catalogId, int rot, int& outMinTy, int& outMaxTy, int& outMaxTx) const {
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    auto [rw, rh] = rotatedItemDims(catalogId, rot);
    outMinTy = (spec && spec->placement == PlacementType::Window) ? 1
             : (spec && (spec->placement == PlacementType::Tall || spec->tabletop || isLampId(catalogId))) ? 2 : 3;
    outMaxTy = (spec && spec->placement == PlacementType::Window) ? 1
             : (spec && spec->placement == PlacementType::Floor)
                   ? std::max(outMinTy, kMapHeight - rh)
                   : std::max(outMinTy, kMapHeight - 1 - rh);
    outMaxTx = std::max(1, kMapWidth - 1 - rw);
}

bool LoftScreen::updateCarryTileFromScreen(int x, int y) {
    if (!carryingActive_ || carryingCatalogId_.empty()) return false;
    float camX = cameraX_, camY = cameraY_, camZoom = cameraZoom_;
    if (loftGuestMap_) {
        const LoftMap& guestMap = *loftGuestMap_;
        camZoom = compact43_ ? kNormalZoom * 1.40f : kNormalZoom;
        const float roomW = static_cast<float>(guestMap.width() * guestMap.tileWidth());
        const float roomH = static_cast<float>(guestMap.height() * guestMap.tileHeight());
        const float wallY = -2.2f * guestMap.tileHeight();
        const float halfW = (compact43_ ? 1080.0f * (2.0f / 3.0f) : 960.0f) / camZoom;
        const float halfH = 540.0f / camZoom;
        auto foc = [](float pos, float mn, float mx, float hs) {
            return (mx - mn <= hs * 2) ? (mn + mx) * 0.5f : std::clamp(pos, mn + hs, mx - hs);
        };
        camX = cameraTopLeftXForFocus(foc(loftGuestAvatar_.x(), 0, roomW, halfW), 960.0f, camZoom);
        camY = cameraTopLeftYForFocus(foc(loftGuestAvatar_.y(), wallY, roomH, halfH), 540.0f, camZoom);
    }
    const float zoom = std::max(0.25f, camZoom);
    const float wx = camX + static_cast<float>(x) / zoom;
    const float wy = camY + static_cast<float>(y) / zoom;
    const auto [rw, rh] = rotatedItemDims(carryingCatalogId_, carryingRot_);
    int minTy = 3, maxTy = 11, maxTx = 23;
    computeCarryBoundsFor(carryingCatalogId_, carryingRot_, minTy, maxTy, maxTx);
    const int newTx = std::clamp(
        static_cast<int>(std::floor(wx / static_cast<float>(kTileSize) - static_cast<float>(rw) * 0.5f + 0.5f)),
        1, maxTx);
    const int newTy = std::clamp(
        static_cast<int>(std::floor(wy / static_cast<float>(kTileSize) - static_cast<float>(rh) * 0.5f + 0.5f)),
        minTy, maxTy);
    const bool changed = (newTx != carryingTx_ || newTy != carryingTy_);
    carryingTx_ = newTx;
    carryingTy_ = newTy;
    if (changed && isChairId(carryingCatalogId_) && !loftGuestMap_) {
        const auto adj = map_.findAdjacentRoundTableSide(
            (static_cast<float>(carryingTx_) + 0.5f) * static_cast<float>(kTileSize),
            (static_cast<float>(carryingTy_) + 0.6f) * static_cast<float>(kTileSize));
        if (!adj.tableUid.empty()) {
            carryingRot_ = static_cast<int>(adj.faceTable);
        }
    }
    return changed;
}

int LoftScreen::sellOnlineItem(const char* kind, const std::string& key) {
    auto sale = json::Value::object();
    sale.set("kind", kind);
    sale.set("key", key);
    auto edit = json::Value::object();
    edit.set("sale", std::move(sale));
    if (!commitOnlineEdit(std::move(edit))) return 0;
    return static_cast<int>(lastSnapshot_["saleGold"].asInt());
}

int LoftScreen::shopBasePrice(const FurnitureSpec& spec) const {
    if (!onlineAccount_) return spec.price;
    const auto overridePrice = lastSnapshot_["shopPrices"][spec.id].asInt();
    return overridePrice >= 1 && overridePrice <= 100000 ? static_cast<int>(overridePrice) : spec.price;
}

int LoftScreen::cartUnitPrice(const CartEntry& entry) const {
    const auto* spec = entry.kind == "furn" ? findFurnitureSpec(entry.id) : nullptr;
    return spec ? furnitureCustomColorPrice(*spec, entry.primaryColor, entry.secondaryColor, shopBasePrice(*spec))
                : entry.unitPrice;
}

int LoftScreen::inventoryRefund(const std::string& key) const {
    const int fallback = map_.sellRefundForInventoryKey(key);
    if (!onlineAccount_ || fallback <= 0) return fallback;
    const auto* spec = findFurnitureSpec(key.substr(0, key.find('@')));
    if (!spec) return fallback;
    const auto paid = lastSnapshot_["paid_prices"][key].asInt(spec->price);
    return std::min(std::max(1, shopBasePrice(*spec) / 4),
                    static_cast<int>(std::max<int64_t>(1, paid / 4)));
}

bool LoftScreen::checkout(const std::vector<CartEntry>& cart) {
    if (!onlineAccount_) return map_.checkoutCart(cart);
    auto rows = json::Value::array();
    for (const auto& entry : cart) {
        if (entry.kind == "furn" && lastSnapshot_["shopHiddenItems"][entry.id].asBool()) {
            showToast(loftText("Um item do carrinho saiu da loja."));
            return false;
        }
        if (entry.kind == "outfit" || entry.kind == "accessory" || entry.kind == "hair" ||
            entry.kind == "eye" || entry.kind == "pants" || entry.kind == "shoe") {
            const std::string optKey = entry.kind + ":" + entry.id;
            if (lastSnapshot_["avatarHiddenItems"][optKey].asBool() && !map_.isOptionUnlocked(entry.kind, entry.id)) {
                showToast(loftText("Um item do carrinho saiu da loja."));
                return false;
            }
        }
        if (entry.kind == "outfit_color" || entry.kind == "outfit_all") {
            const auto piece = entry.id.substr(0, entry.id.find(':'));
            const std::string optKey = "outfit:" + piece;
            if (lastSnapshot_["avatarHiddenItems"][optKey].asBool() && !map_.isOptionUnlocked("outfit", piece)) {
                showToast(loftText("Um item do carrinho saiu da loja."));
                return false;
            }
        }
        auto row = json::Value::object();
        row.set("kind", entry.kind);
        row.set("key", entry.kind == "furn" ?
            encodeFurnitureVariantKey(entry.id, entry.primaryColor, entry.secondaryColor) : entry.id);
        row.set("qty", entry.qty);
        if (entry.kind == "furn") row.set("expectedUnitPrice", cartUnitPrice(entry));
        rows.push(std::move(row));
    }
    auto edit = json::Value::object();
    edit.set("cart", std::move(rows));
    if (mode_ == Mode::Cart && cartReturnMode_ == Mode::Design)
        edit.set("style", roomStyleJson(draftRoomStyle_, map_.wallet().roomLightOn));
    if (mode_ == Mode::Cart && cartReturnMode_ == Mode::AvatarEditor)
        edit.set("avatarConfig", LoftMap::avatarJson(draftAvatarCfg_));
    return commitOnlineEdit(std::move(edit));
}

bool LoftScreen::saveProfile() {
    if (!isOpened_) return false;
    if (!onlineAccount_) {
        return profilePath_.empty() || map_.saveToFile(profilePath_);
    }
    if (!waitingForAccount_ && onlineWriter) {
        const auto current = editableState();
        auto edit = json::Value::object();
        for (const auto& [key, value] : current.members()) {
            if (value.dump() != savedEdit_[key].dump()) edit.set(key, value);
        }
        if (edit.has("decks") || edit.has("activeDeck")) {
            edit.set("decks", current["decks"]);
            edit.set("activeDeck", current["activeDeck"]);
        }
        if (!pendingConsumedKeys_.empty()) {
            auto consumed = json::Value::array();
            for (const auto& k : pendingConsumedKeys_) consumed.push(k);
            edit.set("consumed", std::move(consumed));
            edit.set("placements", current["placements"]);
            pendingConsumedKeys_.clear();
        }
        if (!edit.members().empty() && !commitOnlineEdit(std::move(edit))) return false;
    } else {
        pendingConsumedKeys_.clear();
    }
    if (profilePath_.empty()) return true;
    // Personal preferences and play time still belong to the local profile.
    LoftMap local;
    local.loadFromFile(profilePath_);
    local.avatarConfig() = map_.avatarConfig();
    local.roomStyle() = map_.roomStyle();
    local.kartStyle() = map_.kartStyle();
    local.trophyShowcase() = map_.trophyShowcase();
    local.tcgProfile().wins = map_.tcgProfile().wins;
    local.tcgProfile().losses = map_.tcgProfile().losses;
    local.wallet().totalPlaySeconds = map_.wallet().totalPlaySeconds;
    local.wallet().roomLightOn = map_.wallet().roomLightOn;
    local.wallet().showMatchIndicators = showMatchIndicators();
    local.wallet().visitedLoft = map_.wallet().visitedLoft;
    local.wallet().p2pRoomCode = map_.wallet().p2pRoomCode;
    return local.saveToFile(profilePath_);
}

void LoftScreen::showToast(const std::string& msg, uint64_t durationMs) {
    roomToastColor_ = 0;
    toastText_ = msg;
    if (msg.empty()) {
        toastUntilMs_ = 0;
        return;
    }
    if (lastUpdateMs_ > 0) {
        toastUntilMs_ = lastUpdateMs_ + durationMs;
    } else {
        // Anchor on first update/render tick so caller-agnostic timing works cleanly.
        toastUntilMs_ = kToastPendingFlag | (durationMs & ~kToastPendingFlag);
    }
}

void LoftScreen::setShopTab(int tab) {
    shopTab_ = std::clamp(tab, 0, kShopTabCount - 1);
    shopItemIdx_ = 0;
    shopScrollOffset_ = 0;
}

void LoftScreen::setMode(Mode m) {
    if (mode_ == Mode::PokerGame && m != mode_) pokerObjects_.leave(*this);
    if (unoTableActive()) {
        if (mode_ == Mode::UnoGame && m != mode_) leaveUnoTable();
        if (m == Mode::UnoGame && unoFocus_->view[localRoomRole()] == -2) return;
    }
    if (m != mode_ && mode_ != Mode::Explore) {
        roomPlay_.localGame.clear();
        roomPlay_.liveGame.clear();
        roomPlay_.outgoing.clear();
        roomPlay_.allow = roomPlay_.requested = false;
    }
    if (m == Mode::Design && loftGuestMap_) {
        showToast(loftText("Você só pode editar a decoração no seu próprio Loft."));
        return;
    }
    secondaryDirty_ = true;
    resetTouchDrag();
    confirmExitOpen_ = false;
    wantsSmartGlassWebView_ = false;
    if (mode_ == Mode::Explore && m != mode_) {
        touchMoveFinger_.reset();
        roomTvFocused_ = false;
    }
    if ((mode_ == Mode::UnoGame || mode_ == Mode::PokerGame || mode_ == Mode::KartGame || mode_ == Mode::TcgGame) &&
        m != mode_) {
        if (mode_ == Mode::TcgGame) {
            syncTcgState();
            tcgUi_.releaseCaches();
        } else if (mode_ == Mode::PokerGame) {
            pokerUi().releaseCaches();
        } else if (mode_ == Mode::KartGame) {
            kartUi_.releaseCaches();
        }
        saveProfile();
    }

    if (mode_ == Mode::Inventory && m != Mode::Inventory) {
        carryingActive_ = false;
        carryingInventoryKey_.clear();
        carryingCatalogId_.clear();
        carryingPrimaryColor_ = 0;
        carryingSecondaryColor_ = 0;
        carryingUsesLeft_ = -1;
        confirmSellOpen_ = false;
        confirmSellKey_.clear();
        confirmSellFocusBtn_ = 0;
    }

    if (m == Mode::Design) {
        if (mode_ == Mode::ShopPreview || mode_ == Mode::Cart) {
            mode_ = Mode::Design;
        } else {
            openDesignMode();
        }
        return;
    }

    if (m == Mode::AvatarEditor) {
        if (mode_ == Mode::Cart) {
            mode_ = Mode::AvatarEditor;
        } else {
            openAvatarEditorMode();
        }
        return;
    }

    if (m == Mode::StartMenu) {
        startMenuIdx_ = 0;
    } else if (m == Mode::MiniConsoleMenu) {
        miniConsoleIdx_ = 0;
    } else if (m == Mode::Inventory) {
        invFocusIdx_ = 0;
        carryingActive_ = false;
        carryingInventoryKey_.clear();
        carryingCatalogId_.clear();
        carryingPrimaryColor_ = 0;
        carryingSecondaryColor_ = 0;
        carryingUsesLeft_ = -1;
        confirmSellOpen_ = false;
        confirmSellKey_.clear();
        confirmSellFocusBtn_ = 0;
    } else if (m == Mode::Shop) {
        if (onlineAccount_) {
            arcade::refresh(kartSettlementWriter);
            auto dynFetch = kartSettlementWriter ? kartSettlementWriter : onlineWriter;
            if (dynFetch) dynamic_media::refresh(dynFetch);
        }
        shopItemIdx_ = 0;
        shopScrollOffset_ = 0;
    } else if (m == Mode::Cart) {
        cartFocusIdx_ = 0;
    } else if (m == Mode::TrophyWall) {
        trophySlotIdx_ = 0;
        trophyPoolIdx_ = 0;
    } else if (m == Mode::UnoGame) {
        toastText_.clear();
        toastUntilMs_ = 0;
        if (!unoTableActive() && (uno().getHand(0).empty() || uno().isGameOver() || (onlineAccount_ && unoMatch_.empty()))) {
            resetUnoUiState(true);
        } else {
            resetUnoUiState(false);
        }
        unoHandIdx_ = 0;
    } else if (m == Mode::PokerGame) {
        toastText_.clear();
        toastUntilMs_ = 0;
        pokerObjects_.enter(*this);
    } else if (m == Mode::KartGame) {
        kartUi_.setCompact43(compact43_);
        kartUi_.setDualScreen(dualScreen_);
        kartUi_.setOnlineRewards(onlineAccount_);
        kartUi_.canStartCup = [this]() {
            pollAsyncLayoutSave();
    pollKartSettlement();
            if (!pendingKartSettlement_) return true;
            showToast(loftText("Aguarde a confirmação da copa anterior."));
            return false;
        };
        kartUi_.onFirstCupInput = [this]() {
            if (!kartEngaged_ && !kartMatch_.empty()) {
                kartEngaged_ = true;
                engageMatchAsync("kart", kartMatch_);
            }
        };
        kartUi_.beginVerifiedCup = [this](kart::KartDifficulty difficulty) -> uint32_t {
            if (!onlineAccount_) {
                kartMatch_.clear();
                kartMatchStartedAtSec_ = 0;
                kartEngaged_ = false;
                kartSettled_ = false;
                kartMatchElapsedSec_ = 0.0f;
                return 0;
            }
            // Settle any unconfirmed previous cup BEFORE starting a new one,
            // since starting a new cup deletes unfinished kart_matches server-side.
            flushUnconfirmedKartReplayBeforeNewCup();
            uint32_t seed = 0;
            if (onlineWriter && lastSnapshot_["minigameRewards"].asBool(lastSnapshot_["pokerPilot"].asBool())) {
                auto start = json::Value::object();
                start.set("difficulty", static_cast<int>(difficulty));
                start.set("deferred", true);
                auto request = json::Value::object();
                request.set("kart", std::move(start));
                auto reply = onlineWriter(std::move(request));
                if (!reply["kartMatch"].str().empty() && reply["kartSeed"].asInt() > 0) {
                    kartMatch_ = reply["kartMatch"].str();
                    kartMatchStartedAtSec_ = static_cast<int64_t>(std::time(nullptr));
                    kartEngaged_ = false;
                    kartSettled_ = false;
                    kartMatchElapsedSec_ = 0.0f;
                    XC_LOGI("Kart cup accepted: match=%.8s class=%s", kartMatch_.c_str(), kart::difficultyLabel(difficulty));
                    applyOnlineSnapshot(reply);
                    seed = static_cast<uint32_t>(reply["kartSeed"].asInt());
                }
            }
            if (seed == 0) showToast(loftText("O servidor não confirmou o início da copa."));
            return seed;
        };
        kartUi_.onSaveCupProgress = [this](kart::KartSavedCup& snap) {
            const bool wasExpired = snap.expired;
            snap.online = onlineAccount_ && !kartMatch_.empty();
            snap.matchId = snap.online ? kartMatch_ : std::string{};
            snap.startedAtSec = snap.online ? kartMatchStartedAtSec_ : 0;
            snap.elapsedSec = kartMatchElapsedSec_;
            snap.engaged = kartEngaged_;
            const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
            snap.expired = wasExpired || (snap.online && snap.startedAtSec > 0 && nowSec >= snap.startedAtSec + 7200);
            saveSavedKartCup(snap);
        };
        kartUi_.onClearCupProgress = [this]() {
            clearSavedKartCup();
        };
        kartUi_.onResumeCup = [this](kart::KartSavedCup& saved) -> bool {
            kartSettled_ = false;
            const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
            const bool liveExpired = saved.online &&
                (!onlineAccount_ || saved.matchId.empty() ||
                 (saved.startedAtSec > 0 && nowSec >= saved.startedAtSec + 7200));
            if (liveExpired) saved.expired = true;
            if (onlineAccount_ && saved.online && !saved.expired && !saved.matchId.empty()) {
                kartMatch_ = saved.matchId;
                kartMatchStartedAtSec_ = saved.startedAtSec;
                kartMatchElapsedSec_ = saved.elapsedSec;
                kartEngaged_ = saved.engaged;
                XC_LOGI("Kart verified cup resumed: match=%.8s nextRace=%d/4",
                        kartMatch_.c_str(), saved.completedRaceIndex + 2);
                return true;
            }
            kartMatch_.clear();
            kartMatchStartedAtSec_ = 0;
            kartMatchElapsedSec_ = saved.elapsedSec;
            kartEngaged_ = false;
            if (saved.online && saved.expired) {
                showToast(loftText("Copa retomada offline (janela 2h expirou)."));
            }
            return false;
        };
        const std::string pName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
        const uint32_t seed = static_cast<uint32_t>(lastUpdateMs_ ^ (lastUpdateMs_ >> 32)) ^
                              static_cast<uint32_t>(map_.wallet().totalPlaySeconds * 2654435761u) ^
                              0x4B415254u;
        bindOnlineTcgCallbacks();
        kartUi_.openMainMenu(map_.avatarConfig(), pName, seed, map_.kartStyle());
        kartUi_.setSavedCup(loadSavedKartCup());
    } else if (m == Mode::TcgGame) {
        const std::string pName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
        const uint32_t seed = static_cast<uint32_t>(lastUpdateMs_ ^ (lastUpdateMs_ >> 32)) ^
                              static_cast<uint32_t>(map_.wallet().totalPlaySeconds * 2654435761u) ^
                              0x54434755u;
        bindOnlineTcgCallbacks();
        tcgUi_.openMainMenu(map_.tcgProfile(), displayedGold(), pName, seed, map_.wallet().p2pRoomCode);
        syncTcgState();
    } else if (m == Mode::Multiplayer) {
        settingsFocusIdx_ = 0;
        loftFriendsFirst_ = 0;
        friendRowSubFocus_ = 0;
        addFriendModalOpen_ = false;
        loftRoomForm_ = LoftRoomForm::None;
        loftRoomPin_.clear();
        if (onRefreshLoftFriends) onRefreshLoftFriends();
    } else if (m == Mode::Settings) {
        settingsFocusIdx_ = 0;
    } else if (m == Mode::Faq) {
        const auto items = faqStore_.resolvedEntries(ui::language());
        if (!items.empty()) {
            faqSelectedIdx_ = std::clamp(faqSelectedIdx_, 0, static_cast<int>(items.size()) - 1);
        } else {
            faqSelectedIdx_ = 0;
        }
        faqAnswerScrollPx_ = 0;
        if (lastFaqServerVersion_ > 0) {
            if (auto faqFetch = kartSettlementWriter ? kartSettlementWriter : onlineWriter) {
                faqStore_.syncIfNeeded(lastFaqServerVersion_, faqFetch, false);
            }
        }
    } else if (m == Mode::Feedback) {
        const bool hasSysKb = platform::systemKeyboardAvailable();
        feedbackFocusZone_ = hasSysKb ? 6 : 1;
        feedbackFocusCol_ = 0;
        feedbackAccents_ = false;
        feedbackShift_ = feedbackMessage_.empty();
        feedbackAutoShift_ = feedbackShift_;
        feedbackSystemImeOpen_ = false;
        feedbackStatusMsg_.clear();
        feedbackStatusError_ = false;
        if (dualScreen_ && hasSysKb) {
            platform::setSecondaryImeRequest(true, feedbackMessage_, kFeedbackMaxChars);
        } else if (hasSysKb) {
            if (platform::openSystemKeyboard(loftText("Enviar Feedback"), feedbackMessage_, kFeedbackMaxChars)) {
                feedbackSystemImeOpen_ = true;
            }
        }
    } else if (m == Mode::DailyWheel) {
        dailyWheelBackdropCache().valid = false;
        dailySpinErrorMsg_.clear();
        const bool canSpinNow = onlineAccount_ && !waitingForAccount_ && dailySpinState_.canSpin;
        const bool hasRewardBooster = !canSpinNow && dailySpinState_.lastReward.valid &&
                                      dailySpinState_.lastReward.kind == "booster" &&
                                      !dailySpinState_.lastReward.cards.empty();
        dailySpinFocusBtn_ = canSpinNow ? 0 : (hasRewardBooster ? 2 : 1);
        if (!dailySpinState_.canSpin && dailySpinState_.lastReward.valid &&
            dailySpinPhase_ == DailySpinPhase::Idle) {
            dailyWheelAngleRad_ = -dailyWheelSliceCenterRad(dailySpinState_.lastReward.sliceIndex);
        }
    }

    if (mode_ == Mode::Feedback && m != Mode::Feedback) {
        platform::setSecondaryImeRequest(false, "", 0);
        feedbackSystemImeOpen_ = false;
    }

    if (mode_ == Mode::DailyWheel && m != Mode::DailyWheel) {
        dailyWheelBackdropCache().valid = false;
        flushPendingDailySpinSnapshot();
        if (dailySpinPhase_ == DailySpinPhase::Spinning) {
            dailyWheelAngleRad_ = dailyWheelTargetAngleRad_;
            dailySpinPhase_ = DailySpinPhase::Revealed;
        }
    }

    mode_ = m;
}

struct LoftScreen::TcgOnlineSubmission {
    json::Value reply;
    std::function<void(json::Value)> callback;
    std::atomic<bool> done{false};
};

struct LoftScreen::SupportRefreshSubmission {
    std::string xuid;
    json::Value reply;
    std::atomic<bool> done{false};
};

void LoftScreen::bindOnlineTcgCallbacks() {
    if (onlineAccount_) {
    tcgUi_.onlineSale = [this](const tcg::TcgCardVariantKey& card) {
        return sellOnlineItem("card", card.cardId + (card.fullArt ? "@fullart" : card.foil ? "@foil" : ""));
    };
    tcgUi_.onRequestSupportRefresh = [this]() {
        if (!onlineAccount_ || !kartSettlementWriter || pendingSupportRefresh_) return;
        const std::string ref = tcgUi_.supportCheckoutRef();
        if (ref.empty()) return;
        const bool isLive = tcgUi_.supportCheckoutIsLive();
        auto sub = std::make_shared<SupportRefreshSubmission>();
        sub->xuid = lastSnapshot_["xuid"].str();
        pendingSupportRefresh_ = sub;
        auto writer = kartSettlementWriter;
        std::thread([sub, writer, ref, isLive]() {
            auto order = json::Value::object();
            order.set("reference", ref);
            order.set("live", isLive);
            auto req = json::Value::object();
            req.set("stripeOrder", std::move(order));
            sub->reply = writer(std::move(req));
            sub->done.store(true, std::memory_order_release);
        }).detach();
    };
    tcgUi_.onFirstHumanDuelAction = [this]() {
        if (!tcgEngaged_ && !tcgMatch_.empty()) {
            tcgEngaged_ = true;
            engageMatchAsync("tcg", tcgMatch_);
        }
    };
    tcgUi_.beginVerifiedDuel = [this](tcg::TcgAiTier tier, const tcg::TcgDeck& deck) -> uint32_t {
        tcgMatch_.clear();
        tcgEngaged_ = false;
        tcgMatchElapsedSec_ = 0.0f;
        if (!onlineAccount_ || tcgUi_.isPracticeMatch()) return 0;
        uint32_t seed = 0;
        if (onlineWriter && lastSnapshot_["minigameRewards"].asBool(lastSnapshot_["pokerPilot"].asBool())) {
            auto keys = json::Value::array();
            for (const auto& card : deck.cards)
                keys.push(card.cardId + (card.fullArt ? "@fullart" : card.foil ? "@foil" : ""));
            auto start = json::Value::object();
            start.set("tier", static_cast<int>(tier));
            start.set("deck", std::move(keys));
            start.set("deferred", true);
            auto request = json::Value::object();
            request.set("tcg", std::move(start));
            auto reply = onlineWriter(std::move(request));
            tcgMatch_ = reply["tcgMatch"].str();
            // The UI still holds a reference to its active deck while starting the duel.
            if (!tcgMatch_.empty()) {
                seed = static_cast<uint32_t>(reply["tcgSeed"].asInt());
            }
        }
        if (seed == 0) {
            showToast(loftText("Partida sem recompensa online."));
            tcgUi_.showExternalNotice("Partida sem recompensa online.", 3.5f);
        }
        return seed;
    };
    tcgUi_.finishVerifiedDuel = [this](const json::Value& moves) {
        if (tcgUi_.isPracticeMatch()) {
            tcgMatch_.clear();
            tcgMatchElapsedSec_ = 0.0f;
            return 0;
        }
        if (!onlineWriter || tcgMatch_.empty()) return 0;
        auto submission = json::Value::object();
        submission.set("match", tcgMatch_);
        submission.set("moves", moves);
        submission.set("durationSeconds", std::max(1, static_cast<int>(std::lround(tcgMatchElapsedSec_))));
        auto request = json::Value::object();
        request.set("tcg", std::move(submission));
        const auto reply = onlineWriter(std::move(request));
        if (!reply.has("tcgReward")) {
            showToast(loftText("Resultado do TCG não confirmado pelo servidor."));
            return 0;
        }
        applyOnlineSnapshot(reply);
        const int reward = static_cast<int>(reply["tcgReward"].asInt());
        if (reward > 0 && !reply["goldCredits"].isArray()) pendingGoldCredits_.push_back(reward);
        return reward;
    };
    tcgUi_.onlineBooster = [this] {
        std::vector<tcg::TcgBoosterPull> pulls;
        auto edit = json::Value::object();
        edit.set("booster", true);
        edit.set("revision", lastSnapshot_["revision"].asInt());
        auto reply = onlineWriter ? onlineWriter(std::move(edit)) : json::Value{};
        for (const auto& row : reply["boosterPulls"].items()) {
            const auto key = cardVariant(row["card"].str());
            const auto* card = tcg::TcgCatalog::shared().findCard(key.cardId);
            if (card) pulls.push_back({key.cardId, card->rarity, key.foil, key.fullArt,
                                       row["new"].asBool()});
        }
        if (!pulls.empty()) applyOnlineSnapshot(reply);
        return pulls;
    };
    tcgUi_.onlineWeeklyBuy = [this](int slot, const std::string& weekKey) {
        auto wc = json::Value::object();
        wc.set("slot", slot);
        if (!weekKey.empty()) wc.set("weekKey", weekKey);
        auto edit = json::Value::object();
        edit.set("weeklyCard", std::move(wc));
        edit.set("revision", lastSnapshot_["revision"].asInt());
        auto reply = onlineWriter ? onlineWriter(std::move(edit)) : json::Value{};
        const bool ok = reply.has("weeklyPurchase") && reply["weeklyPurchase"].isObject();
        if (ok) {
            applyOnlineSnapshot(reply);
        } else if (reply.has("revision")) {
            applyOnlineSnapshot(reply);
        }
        return ok;
    };
    tcgUi_.setVerifiedMulliganEnabled(!onlineAccount_ || lastSnapshot_["tcgMulligan"].asBool(false));
    tcgUi_.claimTutorialReward = [this](const std::string& lessonId, bool& outAlreadyClaimed) {
        std::vector<tcg::TcgBoosterPull> pulls;
        outAlreadyClaimed = false;
        if (!onlineAccount_ || !onlineWriter || lessonId.empty()) {
            XC_LOGW("tcg tutorial claim skipped: lesson=%s online=%d writer=%d",
                    lessonId.c_str(), onlineAccount_ ? 1 : 0, onlineWriter ? 1 : 0);
            return pulls;
        }
        auto body = json::Value::object();
        body.set("lessonId", lessonId);
        auto req = json::Value::object();
        req.set("tcgTutorialClaim", std::move(body));
        auto reply = onlineWriter(std::move(req));
        if (reply.has("alreadyClaimed")) {
            outAlreadyClaimed = reply["alreadyClaimed"].asBool(false);
        }
        const json::Value* pullsArr = nullptr;
        const char* pullsKey = "none";
        if (reply["boosterPulls"].isArray()) {
            pullsArr = &reply["boosterPulls"];
            pullsKey = "boosterPulls";
        } else if (reply["pulls"].isArray()) {
            pullsArr = &reply["pulls"];
            pullsKey = "pulls";
        } else if (reply["cards"].isArray()) {
            pullsArr = &reply["cards"];
            pullsKey = "cards";
        }
        if (pullsArr) {
            for (const auto& row : pullsArr->items()) {
                std::string rawCard = row["card"].str();
                if (rawCard.empty()) rawCard = row["cardId"].str();
                if (rawCard.empty()) rawCard = row["id"].str();
                const auto key = cardVariant(rawCard);
                const auto* card = tcg::TcgCatalog::shared().findCard(key.cardId);
                if (card) {
                    pulls.push_back({key.cardId, card->rarity, key.foil, key.fullArt, row["new"].asBool()});
                }
            }
        }
        const bool hasSnapshot = reply["snapshot"].isObject() || reply.has("revision");
        const std::string errTxt = reply["error"].str();
        if (!pulls.empty() || outAlreadyClaimed) {
            XC_LOGI("tcg tutorial claim: lesson=%s alreadyClaimed=%d key=%s pulls=%zu snapshot=%d",
                    lessonId.c_str(), outAlreadyClaimed ? 1 : 0, pullsKey, pulls.size(), hasSnapshot ? 1 : 0);
        } else {
            XC_LOGW("tcg tutorial claim empty: lesson=%s alreadyClaimed=%d key=%s snapshot=%d err=%s",
                    lessonId.c_str(), outAlreadyClaimed ? 1 : 0, pullsKey, hasSnapshot ? 1 : 0,
                    errTxt.empty() ? "none" : errTxt.c_str());
        }
        if (reply["snapshot"].isObject()) {
            applyOnlineSnapshot(reply["snapshot"]);
        } else if (reply.has("revision")) {
            applyOnlineSnapshot(reply);
        }
        return pulls;
    };
    tcgUi_.setOnlinePvpEnabled(onlineAccount_ && !waitingForAccount_ &&
                               (static_cast<bool>(kartSettlementWriter) || static_cast<bool>(onlineWriter)));
    tcgUi_.onlinePvpAsyncRequest = [this](json::Value payload, std::function<void(json::Value)> onReply) {
        if (!onlineAccount_ || waitingForAccount_ || (!kartSettlementWriter && !onlineWriter)) {
            if (onReply) {
                auto err = json::Value::object();
                err.set("error", "offline");
                onReply(std::move(err));
            }
            return;
        }
        auto req = json::Value::object();
        req.set("tcgOnline", std::move(payload));
        auto sub = std::make_shared<TcgOnlineSubmission>();
        sub->callback = std::move(onReply);
        if (kartSettlementWriter) {
            try {
                std::thread([sub, writer = kartSettlementWriter, r = std::move(req)]() mutable {
                    try {
                        sub->reply = writer(std::move(r));
                    } catch (...) {
                    }
                    sub->done.store(true, std::memory_order_release);
                }).detach();
                pendingTcgOnline_.push_back(std::move(sub));
                return;
            } catch (const std::system_error&) {
                if (sub->callback) {
                    auto err = json::Value::object();
                    err.set("error", "thread_error");
                    sub->callback(std::move(err));
                }
                return;
            }
        }
        sub->reply = onlineWriter(std::move(req));
        sub->done.store(true, std::memory_order_release);
        pendingTcgOnline_.push_back(std::move(sub));
        pollTcgOnlineSubmissions();
    };
    } else {
        tcgUi_.setOnlinePvpEnabled(false);
    }
    tcgUi_.onRoomStartLocalVersus = [this]() {
        if (visiblePeers().empty()) {
            tcgUi_.showNoLoftPlayersModal();
            return;
        }
        const std::string key = roomPlay_.localGame.empty() ? "game_tcg/default" : roomPlay_.localGame;
        const auto& prof = tcgUi_.profile();
        const tcg::TcgDeck* deckPtr = nullptr;
        if (!prof.decks.empty()) {
            const int dIdx = std::clamp(prof.activeDeckIdx, 0, static_cast<int>(prof.decks.size()) - 1);
            deckPtr = &prof.decks[static_cast<size_t>(dIdx)];
        }
        if (loftGuestMap_) {
            requestTcgRoomAction("join_vs", key, "", -1, -1, -1, deckPtr);
            tcgUi_.openLocalRoomLobby();
        } else {
            joinTcgRoom(key, 0, 0, deckPtr);
        }
    };
    tcgUi_.onRoomSelectDeck = [this](const tcg::TcgDeck& deck) {
        const std::string key = tcgFocus_ ? tcgFocus_->key : (roomPlay_.localGame.empty() ? "game_tcg/default" : roomPlay_.localGame);
        if (loftGuestMap_) requestTcgRoomAction("deck", key, "", -1, -1, -1, &deck);
        else setTcgRoomDeck(key, 0, deck);
    };
    tcgUi_.onRoomToggleReady = [this](bool ready) {
        const std::string key = tcgFocus_ ? tcgFocus_->key : (roomPlay_.localGame.empty() ? "game_tcg/default" : roomPlay_.localGame);
        if (loftGuestMap_) requestTcgRoomAction(ready ? "ready" : "unready", key);
        else setTcgRoomReady(key, 0, ready);
    };
    tcgUi_.onRoomSpectate = [this]() {
        const std::string key = tcgFocus_ ? tcgFocus_->key : (roomPlay_.localGame.empty() ? "game_tcg/default" : roomPlay_.localGame);
        if (loftGuestMap_) requestTcgRoomAction("spectate", key);
        else joinTcgRoom(key, 0, -1);
    };
    tcgUi_.onRoomRematch = [this]() {
        const std::string key = tcgFocus_ ? tcgFocus_->key : (roomPlay_.localGame.empty() ? "game_tcg/default" : roomPlay_.localGame);
        if (loftGuestMap_) requestTcgRoomAction("rematch", key);
        else requestTcgRoomRematch(key, 0);
    };
    tcgUi_.onRoomLeave = [this]() {
        leaveTcgRoom();
    };
    tcgUi_.onPublishSoloState = [this](const json::Value& projectedSoloState) {
        const std::string key = roomPlay_.localGame.empty() ? "game_tcg/default" : roomPlay_.localGame;
        publishSoloTcgTable(key, projectedSoloState);
    };
    tcgUi_.onRoomTcgAction = [this](const std::string& kind, int a, int b, int c) {
        if (!tcgFocus_) return;
        const std::string key = tcgFocus_->key;
        if (loftGuestMap_) {
            requestTcgRoomAction("act", key, kind, a, b, c);
            return;
        }
        auto& table = *tcgFocus_;
        tcg::TcgNetAction act;
        act.actor = table.view[0];
        act.kind = kind;
        act.a = a;
        act.b = b;
        act.c = c;
        if (act.actor >= 0 && act.actor <= 1 && !table.soloBroadcast && table.game.applyNetAction(act)) {
            if (table.game.activePlayer() != table.lastActivePlayer) {
                table.lastActivePlayer = table.game.activePlayer();
                table.turnRemainingSec = 45.0f;
            }
            table.revision = ++tcgRevision_;
            tcgUi_.applyProjectedRoomDuel(tcg::TcgRoom::project(table.game, table.revision, table.view[0]), table.view[0]);
        }
    };

    kartUi_.setOnlineKartEnabled(onlineAccount_ && !waitingForAccount_ &&
                                 (static_cast<bool>(kartSettlementWriter) || static_cast<bool>(onlineWriter)));
    kartUi_.onlineKartAsyncRequest = [this](json::Value payload, std::function<void(json::Value)> onReply) {
        if (!onlineAccount_ || waitingForAccount_ || (!kartSettlementWriter && !onlineWriter)) {
            if (onReply) {
                auto err = json::Value::object();
                err.set("error", "offline");
                onReply(std::move(err));
            }
            return;
        }
        auto req = json::Value::object();
        req.set("kartOnline", std::move(payload));
        auto sub = std::make_shared<TcgOnlineSubmission>();
        sub->callback = std::move(onReply);
        if (kartSettlementWriter) {
            try {
                std::thread([sub, writer = kartSettlementWriter, r = std::move(req)]() mutable {
                    try { sub->reply = writer(std::move(r)); } catch (...) {}
                    sub->done.store(true, std::memory_order_release);
                }).detach();
                pendingTcgOnline_.push_back(std::move(sub));
                return;
            } catch (const std::system_error&) {
                if (sub->callback) {
                    auto err = json::Value::object();
                    err.set("error", "thread_error");
                    sub->callback(std::move(err));
                }
                return;
            }
        }
        sub->reply = onlineWriter(std::move(req));
        sub->done.store(true, std::memory_order_release);
        pendingTcgOnline_.push_back(std::move(sub));
        pollTcgOnlineSubmissions();
    };
    kartUi_.onEnterRoomLobby = [this]() {
        if (visiblePeers().empty()) {
            kartUi_.showLocalVersusEmptyModal();
            return;
        }
        const std::string key = kartPendingKey_.empty() ? "arcade_kart/default" : kartPendingKey_;
        if (loftGuestMap_) {
            requestKartAction("join", key);
            kartUi_.openRoomLobby();
        } else {
            joinKartRoom(key, 0, false);
        }
    };
    kartUi_.onOnlineP2pStart = [this](const std::string& matchId, bool isHost, int mySeat,
                                      const std::vector<std::pair<std::string, std::string>>& racers,
                                      const kart::KartRaceConfig& cfg) {
        if (kartOnlineP2pStart) kartOnlineP2pStart(matchId, isHost, mySeat, racers, cfg);
    };
    kartUi_.onOnlineP2pInput = [this](const kart::KartInput& in) {
        if (kartOnlineP2pInput) kartOnlineP2pInput(in);
    };
    kartUi_.onOnlineP2pStop = [this]() {
        if (kartOnlineP2pStop) kartOnlineP2pStop();
    };
    kartUi_.onOnlineGoldAwarded = [this](int) {
        if (onUnoReward) onUnoReward();
    };
    kartUi_.onRoomStartRace = [this]() {
        if (!kartFocus_) joinKartRoom("arcade_kart/default", 0, false);
        if (kartFocus_ && !loftGuestMap_) startKartRoomRace(kartFocus_->key);
    };
    kartUi_.onRoomTogglePlaySpectate = [this]() {
        if (!kartFocus_) return;
        const int role = localRoomRole();
        const bool wantSpec = (kartFocus_->view[role] >= 0);
        if (loftGuestMap_) requestKartAction(wantSpec ? "spectate" : "join", kartFocus_->key);
        else joinKartRoom(kartFocus_->key, 0, wantSpec);
    };
    kartUi_.onRoomSelectTrack = [this](kart::TrackId tr) {
        if (!kartFocus_ || loftGuestMap_) return;
        kartFocus_->trackId = tr;
        kartFocus_->revision = ++kartRevision_;
        kartUi_.setRoomLobbyInfo(buildKartLobbyInfo(*kartFocus_));
    };
    kartUi_.onRoomSelectDifficulty = [this](kart::KartDifficulty df) {
        if (!kartFocus_ || loftGuestMap_) return;
        kartFocus_->difficulty = df;
        kartFocus_->revision = ++kartRevision_;
        kartUi_.setRoomLobbyInfo(buildKartLobbyInfo(*kartFocus_));
    };
    kartUi_.onRoomLeave = [this]() { leaveKartRoom(); };
    kartUi_.onRoomLocalInput = [this](const kart::KartInput& in) {
        if (!kartFocus_) return;
        if (loftGuestMap_) {
            requestKartAction("in", kartFocus_->key, &in);
        } else if (kartFocus_->view[0] >= 0 && kartFocus_->view[0] < kart::kMaxRacers) {
            kartFocus_->inputs[static_cast<size_t>(kartFocus_->view[0])] = in;
        }
    };
}

void LoftScreen::openTcgQuickAlbum() {
    const std::string pName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
    bindOnlineTcgCallbacks();
    tcgUi_.openQuickAlbumAndDeck(map_.tcgProfile(), displayedGold(), pName);
    syncTcgState();
    mode_ = Mode::TcgGame;
}

void LoftScreen::openSupportProject() {
    const std::string pName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
    bindOnlineTcgCallbacks();
    if (onlineAccount_ && !lastSnapshot_.isNull()) {
        const bool liveCheckout = lastSnapshot_["stripeLiveCheckout"].asBool();
        tcgUi_.setSupportCheckoutEnabled(
            static_cast<bool>(onlineWriter) && (liveCheckout || lastSnapshot_["stripeTestCheckout"].asBool()),
            liveCheckout,
            liveCheckout && lastSnapshot_["stripeLivePilot"].asBool());
        const auto& fx = lastSnapshot_["supportFx"]["rates"];
        if (fx.isObject()) {
            std::unordered_map<std::string, double> rates;
            for (const auto& [k, v] : fx.members()) {
                const double r = v.asNumber(0.0);
                if (r > 0.0001) rates[k] = r;
            }
            tcgUi_.setSupportFxRates(rates);
        }
    }
    tcgUi_.openSupportOnly(displayedGold(), pName);
    syncTcgState();
    mode_ = Mode::TcgGame;
}

void LoftScreen::openDesignMode() {
    savedRoomStyle_ = map_.roomStyle();
    draftRoomStyle_ = savedRoomStyle_;
    designSectionIdx_ = 0;
    designColIdx_ = designEquippedColForRow(draftRoomStyle_, 0, false);
    colorPickerOpen_ = false;
    colorPickerRow_ = 0;
    mode_ = Mode::Design;
}

void LoftScreen::cancelDesignMode() {
    colorPickerOpen_ = false;
    draftRoomStyle_ = savedRoomStyle_;
    setMode(Mode::Explore);
}

void LoftScreen::commitDesignOrOpenCart() {
    auto unowned = map_.unownedInRoomStyle(draftRoomStyle_);
    if (unowned.empty()) {
        map_.roomStyle() = draftRoomStyle_;
        savedRoomStyle_ = draftRoomStyle_;
        if (saveProfile())
            showToast(loftText("Design do Loft salvo!"));
        setMode(Mode::Explore);
        return;
    }
    cart_ = std::move(unowned);
    cartReturnMode_ = Mode::Design;
    cartFocusIdx_ = 0;
    mode_ = Mode::Cart;
}

void LoftScreen::openAvatarEditorOnFirstVisit() {
    if (!isOpened_ || map_.wallet().visitedLoft ||
        (profilePath_.empty() && visitedWithoutProfile_)) return;

    map_.wallet().visitedLoft = true;
    if (profilePath_.empty()) visitedWithoutProfile_ = true;
    openAvatarEditorMode();
    saveProfile();
}

void LoftScreen::openAvatarEditorMode() {
    if (onlineAccount_) {
        auto dynFetch = kartSettlementWriter ? kartSettlementWriter : onlineWriter;
        if (dynFetch) dynamic_media::refresh(dynFetch);
    }
    savedAvatarCfg_ = map_.avatarConfig();
    draftAvatarCfg_ = savedAvatarCfg_;
    previewFacing_ = Facing::Down;
    avatarSectionIdx_ = 0; // Focus first right-pane category (Cabelo)
    avatarColIdx_ = avatarEquippedColForRow(draftAvatarCfg_, avatarSectionIdx_, false);
    avatarScrollOffset_ = 0;
    ensureAvatarRowInView(avatarSectionIdx_, avatarColIdx_,
                          avatarModalRect(modalCanvasW(), modalCanvasH()).h - 90, avatarScrollOffset_);
    colorPickerOpen_ = false;
    colorPickerRow_ = 0;
    mode_ = Mode::AvatarEditor;
}

void LoftScreen::cancelAvatarEditorMode() {
    colorPickerOpen_ = false;
    draftAvatarCfg_ = savedAvatarCfg_;
    setMode(Mode::Explore);
}

std::vector<CartEntry> LoftScreen::pendingAvatarCart() const {
    return map_.unownedInAvatarConfig(draftAvatarCfg_);
}

void LoftScreen::commitAvatarOrOpenCart() {
    auto unowned = pendingAvatarCart();
    if (unowned.empty()) {
        map_.avatarConfig() = draftAvatarCfg_;
        savedAvatarCfg_ = draftAvatarCfg_;
        if (saveProfile())
            showToast(loftText("Avatar salvo!"));
        setMode(Mode::Explore);
        return;
    }
    cart_ = std::move(unowned);
    cartReturnMode_ = Mode::AvatarEditor;
    cartFocusIdx_ = 0;
    mode_ = Mode::Cart;
}

const PlacedItem* LoftScreen::rackConsoleForTv(const PlacedItem& tv) const {
    const int tvWidth = rotatedItemDims(tv.catalogId, tv.rot).first;
    const int centerX = tv.tx + tvWidth / 2;
    for (const PlacedItem& rack : map_.placedItems()) {
        if (rack.catalogId != "tv_rack" || rack.ty != tv.ty + 1) continue;
        if (rack.tx > centerX || centerX >= rack.tx + rotatedItemDims(rack.catalogId, rack.rot).first) continue;
        if (const PlacedItem* console = map_.findRackConsole(rack.uid)) return console;
    }
    return nullptr;
}

bool LoftScreen::showsHomeOnTv() const {
    if (loftGuestMap_ || roomTvGameChannel_) return false;
    return std::any_of(map_.placedItems().begin(), map_.placedItems().end(), [this](const PlacedItem& tv) {
        const auto& b = ObjectBehavior::of(tv);
        return b.powered(tv) || (launchWaitingOnTv_ && b.television());
    });
}

json::Value LoftScreen::loftTvState() const {
    return ObjectBehavior::snapshot(map_.placedItems(), roomTvGameChannel_);
}

bool LoftScreen::setLoftGuestTvState(const json::Value& state) {
    if (!loftGuestMap_ || !ObjectBehavior::synchronize(loftGuestMap_->placedItems(), roomTvGameChannel_, state))
        return false;
    if (state["broadcasting"].asBool()) guestBroadcastActive_ = true;
    else if (guestBroadcastActive_) endGuestBroadcast();
    return true;
}

void LoftScreen::endGuestBroadcast() {
    guestBroadcastActive_ = false;
    loftGuestTvFrame_ = {};
    if (loftGuestMap_) resetRoomTvFocus();
    secondaryDirty_ = true;
}

bool LoftScreen::requireGuestBroadcast() {
    if (!loftGuestMap_ || guestBroadcastActive_) return true;
    resetRoomTvFocus();
    showToast(loftText("O host ainda não iniciou a transmissão"), 3500);
    roomToastColor_ = kDanger;
    return false;
}

namespace {

bool isRoomTv(const PlacedItem& item) {
    return ObjectBehavior::of(item).television();
}

void objectEvent(LoftMap& room, const PlacedItem& item, const char* name, TvContext context) {
    const auto* spec = findFurnitureSpec(item.catalogId);
    if (!spec || spec->behavior.source.empty()) return;
    if (auto* target = room.findPlacedByUid(item.uid))
        spec->behavior.dispatch(*spec, *target, name, context);
}

const PlacedItem* sofaTv(const LoftMap& map, const LoftAvatar& avatar) {
    if (!avatar.isSitting() || avatar.facing() != Facing::Up) return nullptr;
    const auto* seat = map.findPlacedByUid(avatar.sittingOnUid());
    if (!seat || !isSofaId(seat->catalogId)) return nullptr;
    const float seatX = avatar.x() / map.tileWidth();
    const float seatY = avatar.y() / map.tileHeight();
    const PlacedItem* nearest = nullptr;
    float nearestDistance = 8.0f;
    for (const auto& tv : map.placedItems()) {
        if (!isRoomTv(tv)) continue;
        const auto [width, height] = rotatedItemDims(tv.catalogId, tv.rot);
        const float distance = seatY - (tv.ty + height);
        if (distance > 0.0f && distance <= nearestDistance &&
            seatX >= tv.tx && seatX < tv.tx + width) {
            nearest = &tv;
            nearestDistance = distance;
        }
    }
    return nearest;
}

bool roomTvMovement(const ui::NavInput& movement) {
    return movement.up || movement.down || movement.left || movement.right ||
           std::abs(movement.stickX) > 0.05f || std::abs(movement.stickY) > 0.05f ||
           std::abs(movement.rawLX) >= 0.25f || std::abs(movement.rawLY) >= 0.25f;
}

} // namespace

void LoftScreen::focusRoomTv(const PlacedItem& tv) {
    if (!requireGuestBroadcast()) return;
    if (focusedRoomTvUid_ != tv.uid) roomTvZoomProgress_ = 0.0f;
    focusedRoomTvUid_ = tv.uid;
    auto& room = loftGuestMap_ ? *loftGuestMap_ : map_;
    if (auto* local = room.findPlacedByUid(tv.uid)) {
        const bool guest = loftGuestMap_.has_value();
        const bool changed = ObjectBehavior::of(*local).setPower(*local, true, guest);
        objectEvent(room, *local, changed ? "power_on" : "interact", {guest, roomTvGameChannel_});
        if (changed) saveProfile();
    }
    roomTvFocused_ = true;
    roomTvChannelInputHeld_ = false;
    secondaryDirty_ = true;
}

const PlacedItem* LoftScreen::roomTvCameraTarget() const {
    if (focusedRoomTvUid_.empty()) return nullptr;
    const LoftMap& room = loftGuestMap_ ? *loftGuestMap_ : map_;
    const auto* tv = room.findPlacedByUid(focusedRoomTvUid_);
    return tv && isRoomTv(*tv) ? tv : nullptr;
}

const PlacedItem* LoftScreen::focusedRoomTv() const {
    return mode_ == Mode::Explore && roomTvFocused_ ? roomTvCameraTarget() : nullptr;
}

bool LoftScreen::handleRoomTvInput(const ui::NavInput& input) {
    if (!focusedRoomTv()) return false;
    if (input.options || input.back || input.esc) {
        roomTvFocused_ = false;
        return !input.options;
    }
    const float stickX = std::abs(input.stickX) > 0.05f ? input.stickX : input.rawLX;
    const float stickY = std::abs(input.stickY) > 0.05f ? input.stickY : input.rawLY;
    const bool horizontal = input.left || input.right || input.leftHeld || input.rightHeld ||
                            (std::abs(stickX) >= 0.25f && std::abs(stickX) > std::abs(stickY));
    const bool vertical = input.up || input.down || input.upHeld || input.downHeld ||
                          (std::abs(stickY) >= 0.25f && std::abs(stickY) >= std::abs(stickX));
    if (vertical) {
        roomTvFocused_ = false;
        return false;
    }
    const auto& tv = *focusedRoomTv();
    if (horizontal && !roomTvChannelInputHeld_ &&
        ObjectBehavior::of(tv).switchChannel(roomTvGameChannel_, loftGuestMap_.has_value())) {
        for (const auto& item : map_.placedItems())
            if (isRoomTv(item)) objectEvent(map_, item, "channel", {false, roomTvGameChannel_});
        secondaryDirty_ = true;
    }
    roomTvChannelInputHeld_ = horizontal;
    if (input.accept) confirmRoomTv();
    return true;
}

void LoftScreen::resetRoomTvFocus() {
    focusedRoomTvUid_.clear();
    roomTvFocused_ = false;
    roomTvZoomProgress_ = 0.0f;
    roomTvChannelInputHeld_ = false;
}

void LoftScreen::confirmRoomTv() {
    if (!requireGuestBroadcast()) return;
    const auto* tv = focusedRoomTv();
    if (!tv) return;
    const bool guest = loftGuestMap_.has_value();
    const TvContext ctx{guest, roomTvGameChannel_,
        !guest && roomTvGameChannel_ && rackConsoleForTv(*tv),
        !guest && roomTvGameChannel_ && map_.ownsFurniture(kKartCartridgeId)};
    const auto action = ObjectBehavior::of(*tv).confirm(*tv, ctx);
    if (action == TvAction::None || (action == TvAction::Watch && !onWatchLoftTv)) return;
    auto& room = guest ? *loftGuestMap_ : map_;
    if (action == TvAction::Play) {
        objectEvent(room, *tv, "play", ctx);
        setMode(Mode::KartGame);
        return;
    }
    roomTvFocused_ = false;
    secondaryDirty_ = true;
    if (action == TvAction::Watch) {
        objectEvent(room, *tv, "watch", ctx);
        onWatchLoftTv();
    } else {
        objectEvent(room, *tv, "broadcast", ctx);
        wantsHostTv_ = true;
    }
}

void LoftScreen::applyRoomTvCamera(const ui::Canvas& canvas, const PlacedItem& tv,
                                  float& x, float& y, float& zoom) const {
    const auto [width, height] = rotatedItemDims(tv.catalogId, tv.rot);
    const float visibleWidth = compact43_ ? canvas.height() * (4.0f / 3.0f) : canvas.width();
    const float tileSize = static_cast<float>(kTileSize);
    const float focusZoom = std::min(visibleWidth * 0.78f / (3.8125f * tileSize),
                                     canvas.height() * 0.78f / (2.5f * tileSize));
    const float viewportX = canvas.width() * 0.5f;
    const float viewportY = canvas.height() * 0.5f;
    const float focusX = (tv.tx + width * 0.5f) * tileSize;
    const float focusY = (tv.ty + (isWallTvId(tv.catalogId) ? -0.35f : height * 0.5f)) * tileSize;
    const float t = roomTvZoomProgress_;
    const float ease = t * t * (3.0f - 2.0f * t);
    const float centerX = std::lerp(x + viewportX / zoom, focusX, ease);
    const float centerY = std::lerp(y + viewportY / zoom, focusY, ease);
    zoom = std::lerp(zoom, focusZoom, ease);
    x = cameraTopLeftXForFocus(centerX, viewportX, zoom);
    y = cameraTopLeftYForFocus(centerY, viewportY, zoom);
}

bool LoftScreen::openRackTv(const PlacedItem& tv) {
    if (!rackConsoleForTv(tv) && !loftRoomHosting_) return false;
    rackTvUid_ = tv.uid;
    rackTvOption_ = 0;
    setMode(Mode::RackTv);
    return true;
}

void LoftScreen::activateRackTvOption(int option) {
    auto* tv = map_.findPlacedByUid(rackTvUid_);
    if (!tv || (!rackConsoleForTv(*tv) && !loftRoomHosting_)) {
        setMode(Mode::Explore);
        return;
    }
    if (option == 0) {
        setMode(Mode::Explore);
        focusRoomTv(*tv);
    } else if (option == 1) {
        if (!rackConsoleForTv(*tv)) { showToast(loftText("Mini Videogame")); return; }
        if (map_.ownsFurniture(kKartCartridgeId)) setMode(Mode::KartGame);
        else showToast(loftText("Cartucho do PSBox Kart necessário"));
    } else if (option == 2) {
        const auto& behavior = ObjectBehavior::of(*tv);
        if (!behavior.setPower(*tv, !behavior.powered(*tv), loftGuestMap_.has_value())) return;
        objectEvent(map_, *tv, behavior.powered(*tv) ? "power_on" : "power_off", {false, roomTvGameChannel_});
        if (saveProfile()) showToast(loftText(tv->usesLeft > 0 ? "TV ligada!" : "TV desligada!"));
        setMode(Mode::Explore);
    }
}

bool LoftScreen::atMultiplayerDoor(const LoftMap& room, const LoftAvatar& avatar) const {
    const float x = avatar.x() / room.tileWidth();
    const float y = avatar.y() / room.tileHeight();
    return (!loftRoomCode_.empty() || privateLoftRoomActive_ || loftGuestMap_) &&
           room.width() >= 15 && !avatar.isSitting() &&
           x >= 11.0f && x < 14.0f && y >= room.height() - 2.0f;
}

static std::optional<LoftScreen::Mode> roomGameMode(std::string_view game) {
    using Mode = LoftScreen::Mode;
    if (game == "game_uno") return Mode::UnoGame;
    if (game == "game_poker") return Mode::PokerGame;
    if (game == "game_tcg" || game == "table_tcg") return Mode::TcgGame;
    if (game == "arcade_kart") return Mode::KartGame;
    if (game.starts_with("cab_") && findFurnitureSpec(std::string(game))) return Mode::ArcadeGame;
    return std::nullopt;
}

#include "room_play.inc"
#include "uno_table.inc"
#include "kart_room.inc"
#include "tcg_room.inc"
#include "minigames/cards/poker_objects.inc"
#include "loft_gifts.inc"

bool LoftScreen::openRoomGame(const PlacedItem* item) {
    if (!item) return false;
    const auto& game = item->catalogId;
    const auto mode = roomGameMode(game);
    if (!mode) return false;
    auto& play = roomPlay_;
    if (*mode == Mode::UnoGame) { openUnoTable(*item); return true; }
    if (*mode == Mode::PokerGame) { pokerObjects_.open(*this,*item); return true; }
    if (*mode == Mode::KartGame) { openKartRoom(*item); return true; }
    play.localGame = roomObjectKey(*item);
    if (*mode == Mode::ArcadeGame) {
        arcadeVersion_ = arcadeRecord(std::string(game));
        arcadeGame_.reset();
        arcadeInput_ = {};
        arcadeMoveFinger_.reset();
        arcadeFireFinger_.reset();
        arcadeTouchDirection_ = 0;
        arcadeTicks_ = 0;
        arcade::requestImage(arcadeVersion_["sprites"].str(), true);
    }
    setMode(*mode);
    return true;
}

bool LoftScreen::sitInRoom(const LoftMap& room, LoftAvatar& who, const PlacedItem& item) {
    const auto& catalogId = item.catalogId;
    const auto* game = room.gameItemAtSeat(item);
    const bool tableSeat = game && (game->catalogId == "game_uno" || game->catalogId == "game_poker");
    const int side = tableSeat ? tableChair(room,&item,roomObjectKey(*game)) : -1;
    if (side >= 0) {
        const auto key = roomObjectKey(*game);
        if (auto text=pokerObjects_.reservation(key,side,localRoomRole()); !text.empty()) { showToast(text); return true; }
        if (const auto* table = unoTable(key); table && table->reserved(side,localRoomRole())) {
            showToast(loftFormatText("Reservado por %1", table->game.playerLabel(side)));
            return true;
        }
        for (int role=0; role<kUnoRoles; ++role)
            if (role != localRoomRole() && tablePosition(role,key) == side) return true;
    }
    unsigned occupied = 0;
    for (const auto* peer : visiblePeers()) {
        if (!peer->sitting) continue;
        const auto* spec = findFurnitureSpec(catalogId);
        for (int slot = 0; spec && slot < spec->seatCount; ++slot) {
            const auto pos = sofaSeatWorldPos(item, slot);
            if (std::abs(pos.x - peer->x) < 1.1f && std::abs(pos.y - peer->y) < 1.1f)
                occupied |= 1u << slot;
        }
    }
    if (who.sitOnSofa(item, item.uid, -1, occupied)) {
        if (isSingleSeatId(catalogId)) {
            const StoolTuckTiles tuck = computeStoolTuckTiles(item, room);
            const float seatWx = (static_cast<float>(item.tx) + 0.5f + tuck.dx) * static_cast<float>(kTileSize);
            const float seatWy = (static_cast<float>(item.ty) + 0.5f + tuck.dy) * static_cast<float>(kTileSize);
            if (side >= 0) {
                constexpr Facing facing[] = {Facing::Up,Facing::Right,Facing::Down,Facing::Left};
                who.setFacing(facing[side]);
                showToast(ui::formatPromptText(loftFormatText(
                    "Sentado! Aperte [X] para jogar %1 ou mova para levantar.", loftText(findFurnitureSpec(game->catalogId)->name))));
                return true;
            }
            const auto adj = room.findAdjacentRoundTableSide(seatWx, seatWy);
            if (!adj.tableUid.empty()) {
                // Backrest-less stools face the table automatically; rotatable chairs preserve their backrest facing.
                if (isStoolId(catalogId)) {
                    who.setFacing(adj.faceTable);
                }
                if (!adj.gameCatalogId.empty()) {
                    const FurnitureSpec* gSpec = findFurnitureSpec(adj.gameCatalogId);
                    const std::string gName = adj.gameCatalogId == "game_tcg" ? "PSBox TCG"
                                              : gSpec ? loftText(gSpec->name) : loftText("o jogo");
                    showToast(ui::formatPromptText(loftFormatText(
                        "Sentado! Aperte [X] para jogar %1 ou mova para levantar.", gName)));
                    return true;
                }
            }
            for (const auto& tbl : room.placedItems()) {
                if (tbl.onSurface || tbl.catalogId != "table_tcg") continue;
                const auto [tw, th] = rotatedItemDims(tbl.catalogId, tbl.rot);
                const float cx = (static_cast<float>(tbl.tx) + static_cast<float>(tw) * 0.5f) * static_cast<float>(kTileSize);
                const float cy = (static_cast<float>(tbl.ty) + static_cast<float>(th) * 0.5f) * static_cast<float>(kTileSize);
                if (std::abs(seatWx - cx) <= 2.85f * static_cast<float>(kTileSize) &&
                    std::abs(seatWy - cy) <= 2.45f * static_cast<float>(kTileSize)) {
                    if (isStoolId(catalogId)) {
                        const float dx = seatWx - cx;
                        const float dy = seatWy - cy;
                        who.setFacing(std::abs(dy) >= std::abs(dx)
                                              ? (dy < 0.0f ? Facing::Down : Facing::Up)
                                              : (dx < 0.0f ? Facing::Right : Facing::Left));
                    }
                    showToast(ui::formatPromptText(loftFormatText(
                        "Sentado! Aperte [X] para jogar %1 ou mova para levantar.", "PSBox TCG")));
                    return true;
                }
            }
        }
        showToast(loftText("Sentado! Mova para levantar."));
        return true;
    }
    return false;
}

bool LoftScreen::interactNearest() {
    if (atMultiplayerDoor(map_, avatar_)) {
        if (onLeaveLoftRoom && !loftRoomWaiting_) {
            loftRoomWaiting_ = true;
            onLeaveLoftRoom();
        }
        return true;
    }
    if (gifts_.atSoloDoorGift(*this)) {
        return gifts_.claimNext(*this);
    }
    // 0. If seated on a single-seat stool/chair (never a sofa!) adjacent to a table with a game,
    //    pressing [X] launches the table's game even if a rotatable chair is facing away!
    if (avatar_.isSitting()) {
        const PlacedItem* seat = map_.findPlacedByUid(avatar_.sittingOnUid());
        if (seat) {
            if (const auto* tv = sofaTv(map_, avatar_)) {
                focusRoomTv(*tv);
                return true;
            }
            if (openRoomGame(map_.gameItemAtSeat(*seat))) return true;
        }
    }

    const PlacedItem* found = avatar_.checkInteraction(map_, true);
    if (!found) {
        return false;
    }

    const std::string uid = found->uid;
    const std::string catalogId = found->catalogId;
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    if (!spec) {
        return false;
    }

    if (isRoomTv(*found)) {
        focusRoomTv(*found);
        return true;
    }
    objectEvent(map_, *found, "interact", {});
    if (found->inRackConsoleSlot && isConsolePropId(catalogId)) {
        for (const auto& tv : map_.placedItems()) {
            if (isWallTvId(tv.catalogId) && rackConsoleForTv(tv) == found) {
                return openRackTv(tv);
            }
        }
    }

    // 1b. Window Curtains / Venetian Blinds open & close toggle
    if (isWindowId(catalogId)) {
        const std::string& dec = map_.roomStyle().windowDecor;
        if (dec == "curtains" || dec == "blinds") {
            if (PlacedItem* mut = map_.findPlacedByUid(uid)) {
                mut->closed = !mut->closed;
                const bool closedNow = mut->closed;
                const bool isBlinds = (dec == "blinds");
                if (saveProfile()) {
                    showToast(loftText(closedNow ? (isBlinds ? "Persiana fechada!" : "Cortina fechada!")
                                                 : (isBlinds ? "Persiana aberta!" : "Cortina aberta!")));
                }
                return true;
            }
        }
        return false;
    }

    // 1c. Neon RGB Lamp mode toggle: Ciclo RGB <-> 8 vibrant fixed neon colors
    if (catalogId == "lamp_neon") {
        if (PlacedItem* mut = map_.findPlacedByUid(uid)) {
            const auto& pal = neonLampPresetPalette();
            constexpr int kCycleFixedCount = 8; // First 8 vibrant neon colors + mode 0 (Ciclo RGB)
            int curMode = -1;
            if (mut->primaryColor == 0) {
                curMode = 0;
            } else {
                const uint32_t curRgb = mut->primaryColor & 0x00FFFFFFu;
                for (int i = 0; i < kCycleFixedCount; ++i) {
                    if ((pal[static_cast<size_t>(i)].color & 0x00FFFFFFu) == curRgb) {
                        curMode = i + 1;
                        break;
                    }
                }
            }
            const int nextMode = (curMode < 0) ? 0 : ((curMode + 1) % (kCycleFixedCount + 1));
            if (nextMode == 0) {
                mut->primaryColor = 0;
                if (saveProfile())
                    showToast(loftText("Luminária Neon: Ciclo RGB"));
            } else {
                const auto& chosen = pal[static_cast<size_t>(nextMode - 1)];
                mut->primaryColor = chosen.color;
                if (saveProfile())
                    showToast(std::string(loftText("Luminária Neon: ")) + loftText(chosen.name));
            }
            return true;
        }
        return false;
    }

    // 2. Trophy Wall
    if (catalogId == "trophy_wall") {
        setMode(Mode::TrophyWall);
        return true;
    }

    // 3. Minigames
    if (openRoomGame(found)) return true;
    if (catalogId == "mini_console" || spec->isMinigame) {
        setMode(Mode::MiniConsoleMenu);
        return true;
    }

    // 4. Fridge / Fridge Slim (dispenses random free chilled drink from the 12 drink_* catalog items directly to hand)
    if (isFridgeId(catalogId)) {
        if (avatar_.heldConsumable().active() && avatar_.heldConsumable().kind == "drink") {
            showToast(loftText("Termine primeiro o que ja esta na sua mao!"));
            return true;
        }
        static constexpr std::array<const char*, 12> kFridgeDrinkIds = {{
            "drink_soda_cola", "drink_soda_orange", "drink_soda_lime", "drink_soda_blue",
            "drink_juice_orange", "drink_juice_grape", "drink_juice_strawberry", "drink_juice_tropical",
            "drink_energy_neon", "drink_energy_silver", "drink_energy_volt", "drink_energy_blaze",
        }};
        if (fridgeRngState_ == 0u) {
            uint32_t seed = static_cast<uint32_t>(lastUpdateMs_ ^ (lastUpdateMs_ >> 32)) ^
                            static_cast<uint32_t>(map_.wallet().totalPlaySeconds * 2654435761u) ^
                            0x46524944u;
            fridgeRngState_ = (seed != 0u) ? seed : 0x46524944u;
        }
        uint32_t r = fridgeRngState_;
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        fridgeRngState_ = r;
        const std::string chosenId = kFridgeDrinkIds[static_cast<size_t>(r % kFridgeDrinkIds.size())];
        const FurnitureSpec* drinkSpec = findFurnitureSpec(chosenId);
        const std::string kind = (drinkSpec && !drinkSpec->consumable.kind.empty())
                                     ? drinkSpec->consumable.kind
                                     : std::string("drink");
        const ui::Color color = drinkSpec ? drinkSpec->consumable.color : ui::rgba(56, 189, 248);
        if (!avatar_.tryHoldConsumable(chosenId, kind, color)) {
            showToast(loftText("Termine primeiro o que ja esta na sua mao!"));
            return true;
        }
        const std::string verb = (drinkSpec && !drinkSpec->consumable.verb.empty())
                                     ? drinkSpec->consumable.verb
                                     : std::string("uma bebida gelada");
        showToast(std::string(loftText("Voce pegou ")) + verb + " no frigobar!");
        return true;
    }

    // 5. Consumable food/drink placed on table/counter
    if (spec->consumable.enabled) {
        if (!avatar_.tryHoldConsumable(catalogId, spec->consumable.kind, spec->consumable.color)) {
            showToast(loftText("Termine primeiro o que ja esta na sua mao!"));
            return true;
        }

        int remain = 0;
        if (PlacedItem* mut = map_.findPlacedByUid(uid)) {
            if (mut->usesLeft > 0) {
                mut->usesLeft -= 1;
            } else if (mut->usesLeft < 0 && spec->consumable.maxUses > 0) {
                mut->usesLeft = spec->consumable.maxUses - 1;
            }
            remain = mut->usesLeft;
            if (remain <= 0) {
                if (onlineAccount_) {
                    pendingConsumedKeys_.push_back(
                        encodeFurnitureVariantKey(mut->catalogId, mut->primaryColor, mut->secondaryColor));
                }
                auto& items = map_.placedItems();
                items.erase(std::remove_if(items.begin(), items.end(),
                                           [&](const PlacedItem& p) { return p.uid == uid; }),
                            items.end());
                map_.rebuildColliders();
            }
        }

        if (!saveProfile() && onlineAccount_) {
            return true;
        }
        if (remain > 0) {
            const std::string verb = spec->consumable.verb.empty() ? loftText(spec->name) : spec->consumable.verb;
            showToast(std::string(loftText("Voce pegou ")) + verb + "! (" + loftCountText("%1 restante", "%1 restantes", remain) + ")");
        } else {
            showToast(std::string(loftText("Voce pegou a ultima porcao de ")) + loftText(spec->name) + "!");
        }
        return true;
    }

    // 6. Sofa, Stool & Chair seating
    if (spec->seatCount > 0) {
        return sitInRoom(map_, avatar_, *found);
    }

    if (spec->light.enabled) {
        showToast(loftText(spec->name));
        return true;
    }

    return false;
}

const PlacedItem* LoftScreen::nearestPickupItem() const {
    if (const auto* item = avatar_.checkInteraction(map_, false)) return item;
    return map_.findNearbyItem(avatar_.x(), avatar_.y(), false);
}

bool LoftScreen::pickupBlocked(const PlacedItem& item) const {
    if (!onlineAccount_) return false;
    auto partial = [](const PlacedItem& p) {
        const auto* spec = findFurnitureSpec(p.catalogId);
        return spec && spec->consumable.enabled && p.usesLeft > 0 && p.usesLeft < spec->consumable.maxUses;
    };
    return partial(item) || std::any_of(map_.placedItems().begin(), map_.placedItems().end(),
        [&](const PlacedItem& child) { return child.onSurface && child.parentUid == item.uid && partial(child); });
}

bool LoftScreen::pickupNearestInInventoryMode() {
    if (loftGuestMap_) {
        showToast(loftText("Você só pode editar a decoração no seu próprio Loft."));
        return false;
    }
    const auto* item = nearestPickupItem();
    if (!item) {
        showToast(loftText("Nenhum movel proximo para recolher."));
        return false;
    }
    if (pickupBlocked(*item)) {
        showToast(loftText("Termine de consumir na mesa antes de guardar!"));
        return false;
    }

    const std::string uid = item->uid;
    const std::string catalogId = item->catalogId;
    const std::string variantKey = encodeFurnitureVariantKey(
        item->catalogId, item->primaryColor, item->secondaryColor, item->usesLeft);
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    const std::string name = spec ? loftText(spec->name) : catalogId;

    if (!map_.removePlacedToInventory(uid)) {
        return false;
    }

    auto inv = collectInventoryItems(map_);
    for (size_t i = 0; i < inv.size(); ++i) {
        if (inv[i].first == variantKey) {
            invFocusIdx_ = static_cast<int>(i);
            break;
        }
    }

    queueAsyncLayoutSave();
    showToast(std::string(loftText("Recolhido ao inventario: ")) + name);
    return true;
}

void LoftScreen::awardUnoVictoryIfNeeded() {
    if (unoTableActive()) return;
    if (!uno().isGameOver() || unoWinAwarded_) return;
    unoWinAwarded_ = true;
    if (onlineAccount_) {
        if (unoMatch_.empty() || !onlineWriter) return;
        auto submission = json::Value::object();
        submission.set("match", unoMatch_);
        submission.set("moves", unoMoves_);
        submission.set("durationSeconds", std::max(1, static_cast<int>(std::lround(unoMatchElapsedSec_))));
        auto request = json::Value::object();
        request.set("uno", std::move(submission));
        auto reply = onlineWriter(std::move(request));
        if (!reply.has("unoReward")) {
            showToast(loftText("Resultado do UNO não confirmado pelo servidor."));
            return;
        }
        unoVerifiedGold_ = static_cast<int>(reply["unoReward"].asInt());
        applyOnlineSnapshot(reply);
        if (unoVerifiedGold_ > 0) {
            if (!reply["goldCredits"].isArray()) pendingGoldCredits_.push_back(unoVerifiedGold_);
        }
    } else {
        if (uno().winner() != 0) return;
        unoVerifiedGold_ = map_.awardMinigameGold(kUnoWinGold, "Vitoria em minigame: PSBox Cards (UNO)");
        if (saveProfile() && unoVerifiedGold_ > 0) {
            pendingGoldCredits_.push_back(unoVerifiedGold_);
        }
    }
}

struct LoftScreen::KartSettlement {
    std::string match;
    std::string xuid;
    bool fromRetry = false;
    json::Value reply;
    std::atomic<bool> done{false};
};

struct LoftScreen::FeedbackSubmission {
    std::string xuid;
    std::string category;
    std::string message;
    json::Value reply;
    std::atomic<bool> done{false};
};

struct LoftScreen::AvatarNameSubmission {
    std::string requestedName;
    json::Value reply;
    std::atomic<bool> done{false};
};

namespace {
std::string toLowerAsciiSimple(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}
}  // namespace

std::string LoftScreen::formattedDisplayName() const {
    const std::string& av = map_.wallet().avatarName;
    const std::string& gt = map_.wallet().gamertag;
    if (!av.empty() && !gt.empty() && toLowerAsciiSimple(av) != toLowerAsciiSimple(gt)) {
        return av + " (" + gt + ")";
    }
    if (!av.empty()) return av;
    if (!gt.empty()) return gt;
    return "Player";
}

void LoftScreen::typeAvatarNameText(std::string_view utf8) {
    if (pendingAvatarName_) return;
    avatarNameError_.clear();
    avatarNameSuggestion_.clear();
    size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 == '\b' || b0 == 0x7Fu) {
            popLastUtf8Codepoint(avatarNameInput_);
            ++i;
            continue;
        }
        if (b0 == '\r' || b0 == '\n') {
            ++i;
            continue;
        }
        size_t cpLen = 1;
        if ((b0 & 0xE0u) == 0xC0u) cpLen = 2;
        else if ((b0 & 0xF0u) == 0xE0u) cpLen = 3;
        else if ((b0 & 0xF8u) == 0xF0u) cpLen = 4;
        if (i + cpLen > utf8.size()) break;
        if (b0 >= 0x20u && utf8CodepointCount(avatarNameInput_) < 24) {
            avatarNameInput_.append(utf8.data() + i, cpLen);
        }
        i += cpLen;
    }
}

void LoftScreen::pollAvatarNameSubmission() {
    if (!pendingAvatarName_ || !pendingAvatarName_->done.load(std::memory_order_acquire)) return;
    auto sub = std::move(pendingAvatarName_);
    const auto& reply = sub->reply;
    if (reply["ok"].asBool(false)) {
        map_.wallet().avatarName = reply["avatarName"].str(sub->requestedName);
        if (reply["accountId"].isNumber()) {
            map_.wallet().accountId = static_cast<int>(reply["accountId"].asInt(map_.wallet().accountId));
        }
        saveProfile();
        avatarNameEditOpen_ = false;
        avatarNameError_.clear();
        avatarNameSuggestion_.clear();
        showToast(loftFormatText("Nome atualizado: %1", formattedDisplayName()), 3500);
        return;
    }
    const std::string err = reply["error"].str();
    if (err == "name_taken") {
        avatarNameError_ = loftText("Esse nome já está em uso.");
        avatarNameSuggestion_ = reply["suggestion"].str();
        avatarNameModalFocus_ = avatarNameSuggestion_.empty() ? 0 : 1;
        return;
    }
    if (err == "invalid_name") {
        avatarNameError_ = loftText("Use entre 2 e 24 caracteres.");
        avatarNameSuggestion_.clear();
        return;
    }
    avatarNameError_ = loftText("Sem conexão com o servidor. Tente novamente.");
    avatarNameSuggestion_.clear();
}

bool LoftScreen::submitAvatarNameNow(const std::string& candidate) {
    pollAvatarNameSubmission();
    if (pendingAvatarName_) return false;
    std::string trimmed = candidate;
    while (!trimmed.empty() && trimmed.front() == ' ') trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && trimmed.back() == ' ') trimmed.pop_back();
    if (utf8CodepointCount(trimmed) < 2 || utf8CodepointCount(trimmed) > 24) {
        avatarNameError_ = loftText("Use entre 2 e 24 caracteres.");
        avatarNameSuggestion_.clear();
        return false;
    }
    if (!onlineAccount_ || (!kartSettlementWriter && !onlineWriter)) {
        map_.wallet().avatarName = trimmed;
        saveProfile();
        avatarNameEditOpen_ = false;
        avatarNameError_.clear();
        avatarNameSuggestion_.clear();
        showToast(loftFormatText("Nome salvo localmente: %1", formattedDisplayName()), 3500);
        return true;
    }
    json::Value req = json::Value::object();
    json::Value body = json::Value::object();
    body.set("name", trimmed);
    req.set("profileName", std::move(body));
    auto sub = std::make_shared<AvatarNameSubmission>();
    sub->requestedName = trimmed;
    avatarNameError_.clear();
    avatarNameSuggestion_.clear();
    if (kartSettlementWriter) {
        try {
            std::thread([sub, writer = kartSettlementWriter, r = std::move(req)]() mutable {
                try {
                    sub->reply = writer(std::move(r));
                } catch (...) {
                }
                sub->done.store(true, std::memory_order_release);
            }).detach();
            pendingAvatarName_ = std::move(sub);
            return true;
        } catch (const std::system_error&) {
            avatarNameError_ = loftText("Erro ao iniciar envio.");
            return false;
        }
    }
    sub->reply = onlineWriter(std::move(req));
    sub->done.store(true, std::memory_order_release);
    pendingAvatarName_ = std::move(sub);
    pollAvatarNameSubmission();
    return !avatarNameEditOpen_;
}

void LoftScreen::pollSupportRefresh() {
    if (!pendingSupportRefresh_ || !pendingSupportRefresh_->done.load(std::memory_order_acquire)) return;
    auto sub = std::move(pendingSupportRefresh_);
    if (!onlineAccount_ || sub->reply.isNull()) return;
    if (!sub->xuid.empty() && !sub->reply["xuid"].str().empty() && sub->reply["xuid"].str() != sub->xuid) return;
    const std::string ref = sub->reply["reference"].str();
    if (sub->reply["paid"].asBool() && !ref.empty() && ref == tcgUi_.supportCheckoutRef()) {
        const int credited = static_cast<int>(sub->reply["goldCredited"].asInt(0));
        if (sub->reply["snapshot"].isObject()) {
            applyOnlineSnapshot(sub->reply["snapshot"]);
            tcgUi_.syncExternalGold(displayedGold());
        }
        if (credited > 0) {
            tcgUi_.confirmSupportPayment(credited);
        }
        secondaryDirty_ = true;
    }
}

struct LoftScreen::DailySpinSubmission {
    std::string xuid;
    json::Value reply;
    std::atomic<bool> done{false};
};

void LoftScreen::pollTcgOnlineSubmissions() {
    if (pendingTcgOnline_.empty()) return;
    std::vector<std::shared_ptr<TcgOnlineSubmission>> ready;
    for (auto it = pendingTcgOnline_.begin(); it != pendingTcgOnline_.end();) {
        if ((*it)->done.load(std::memory_order_acquire)) {
            ready.push_back(std::move(*it));
            it = pendingTcgOnline_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& sub : ready) {
        if (sub->reply.has("snapshot") && sub->reply["snapshot"].isObject()) {
            const auto& snap = sub->reply["snapshot"];
            if (!acceptKartSettlementSnapshot || acceptKartSettlementSnapshot(snap)) {
                onlineContents_.clear();
                applyOnlineSnapshot(snap);
            }
        }
        if (sub->callback) {
            sub->callback(std::move(sub->reply));
        }
    }
}

int LoftScreen::liveDailySpinResetSec(uint64_t nowMs) const {
    if (dailySpinState_.nextResetSec <= 0) return 0;
    if (dailySpinState_.syncedAtMs == 0 || nowMs <= dailySpinState_.syncedAtMs) {
        return dailySpinState_.nextResetSec;
    }
    const int elapsed = static_cast<int>((nowMs - dailySpinState_.syncedAtMs) / 1000ULL);
    return std::max(0, dailySpinState_.nextResetSec - elapsed);
}

void LoftScreen::flushPendingDailySpinSnapshot() {
    if (pendingDailySpinSnapshot_.isNull()) return;
    json::Value snap = std::move(pendingDailySpinSnapshot_);
    pendingDailySpinSnapshot_ = {};
    if (!acceptKartSettlementSnapshot || acceptKartSettlementSnapshot(snap)) {
        onlineContents_.clear();
        applyOnlineSnapshot(snap);
    }
}

void LoftScreen::pollDailySpinSubmission() {
    if (!pendingDailySpin_ || !pendingDailySpin_->done.load(std::memory_order_acquire)) return;
    auto sub = std::move(pendingDailySpin_);
    const auto& reply = sub->reply;
    if (reply.has("dailySpinResult") && reply["dailySpinResult"].isObject()) {
        dailySpinResult_ = parseDailySpinRewardJson(reply["dailySpinResult"]);
        pendingDailySpinSnapshot_ = reply;
        dailySpinErrorMsg_.clear();

        constexpr float kTwoPi = 6.28318530718f;
        float curMod = std::fmod(dailyWheelAngleRad_, kTwoPi);
        if (curMod < 0.0f) curMod += kTwoPi;
        float targetMod = std::fmod(kTwoPi - dailyWheelSliceCenterRad(dailySpinResult_.sliceIndex & 7), kTwoPi);
        if (targetMod < 0.0f) targetMod += kTwoPi;
        float delta = targetMod - curMod;
        if (delta < 0.0f) delta += kTwoPi;

        dailyWheelStartAngleRad_ = dailyWheelAngleRad_;
        dailyWheelTargetAngleRad_ = dailyWheelAngleRad_ + 5.0f * kTwoPi + delta;
        dailySpinElapsedSec_ = 0.0f;
        dailySpinDurationSec_ = 2.8f;
        dailySpinPhase_ = DailySpinPhase::Spinning;
        return;
    }
    dailySpinPhase_ = DailySpinPhase::Idle;
    if (reply.has("revision")) {
        applyOnlineSnapshot(reply);
    }
    dailySpinErrorMsg_ = loftText("Não foi possível confirmar o giro no servidor. Tente novamente.");
    dailySpinFocusBtn_ = (onlineAccount_ && dailySpinState_.canSpin) ? 0 : 1;
    showToast(dailySpinErrorMsg_, 4000);
}

bool LoftScreen::openDailySpinRewardBooster() {
    const bool justRevealed = (dailySpinPhase_ == DailySpinPhase::Revealed && dailySpinResult_.valid);
    const DailySpinReward& activeReward = justRevealed ? dailySpinResult_ : dailySpinState_.lastReward;
    if (!activeReward.valid || activeReward.kind != "booster" || activeReward.cards.empty()) {
        return false;
    }
    flushPendingDailySpinSnapshot();
    std::vector<tcg::TcgBoosterPull> pulls;
    pulls.reserve(activeReward.cards.size());
    for (const auto& rawCard : activeReward.cards) {
        const auto cv = cardVariant(rawCard);
        if (cv.cardId.empty()) continue;
        tcg::TcgBoosterPull pull{};
        pull.cardId = cv.cardId;
        pull.foil = cv.foil;
        pull.fullArt = cv.fullArt;
        pull.isNew = false;
        pulls.push_back(std::move(pull));
    }
    if (pulls.empty()) return false;
    const std::string pName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
    const uint32_t seed = static_cast<uint32_t>(lastUpdateMs_ ^ (lastUpdateMs_ >> 32)) ^ 0x54434755u;
    bindOnlineTcgCallbacks();
    tcgReturnMode_ = mode_;
    tcgUi_.openRewardBoosterReveal(map_.tcgProfile(), displayedGold(), pName, seed, map_.wallet().p2pRoomCode, pulls, true);
    mode_ = Mode::TcgGame;
    return true;
}

bool LoftScreen::useInventoryBoosterPack() {
    if (map_.inventoryCount("tcg_booster_pack") <= 0) {
        showToast(loftText("Nenhum Pacote de Booster no Inventário."));
        return false;
    }
    std::vector<tcg::TcgBoosterPull> pulls;
    if (onlineAccount_) {
        if (!onlineWriter) {
            showToast(loftText("Conexão online necessária para abrir este Booster."));
            return false;
        }
        auto edit = json::Value::object();
        edit.set("useBoosterItem", true);
        edit.set("revision", lastSnapshot_["revision"].asInt());
        auto reply = onlineWriter(std::move(edit));
        for (const auto& row : reply["boosterPulls"].items()) {
            const auto key = cardVariant(row["card"].str());
            const auto* card = tcg::TcgCatalog::shared().findCard(key.cardId);
            if (card) pulls.push_back({key.cardId, card->rarity, key.foil, key.fullArt, row["new"].asBool()});
        }
        if (pulls.empty()) {
            showToast(loftText("Não foi possível abrir o Booster no servidor."));
            return false;
        }
        applyOnlineSnapshot(reply);
    } else {
        map_.addInventory("tcg_booster_pack", -1);
        uint32_t rng = static_cast<uint32_t>(lastUpdateMs_ ^ (lastUpdateMs_ >> 32)) ^ 0xB0057E11u;
        pulls = tcg::TcgCatalog::shared().openBoosterPack(map_.tcgProfile(), rng);
        saveProfile();
    }
    if (pulls.empty()) return false;
    const std::string pName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
    const uint32_t seed = static_cast<uint32_t>(lastUpdateMs_ ^ (lastUpdateMs_ >> 32)) ^ 0x54434755u;
    bindOnlineTcgCallbacks();
    tcgReturnMode_ = mode_;
    tcgUi_.openRewardBoosterReveal(map_.tcgProfile(), displayedGold(), pName, seed, map_.wallet().p2pRoomCode, pulls, true);
    mode_ = Mode::TcgGame;
    return true;
}

bool LoftScreen::triggerDailySpinNow() {
    pollDailySpinSubmission();
    if (pendingDailySpin_ || dailySpinPhase_ == DailySpinPhase::Requesting ||
        dailySpinPhase_ == DailySpinPhase::Spinning) {
        return false;
    }
    if (!onlineAccount_ || waitingForAccount_ || (!kartSettlementWriter && !onlineWriter)) {
        dailySpinErrorMsg_ = loftText("Conecte-se online ao Loft para girar a Roleta Diária.");
        showToast(dailySpinErrorMsg_, 4000);
        return false;
    }
    if (!dailySpinState_.canSpin) {
        dailySpinErrorMsg_ = loftText("Você já girou a Roleta Diária hoje. Volte amanhã!");
        showToast(dailySpinErrorMsg_, 3500);
        return false;
    }

    auto request = json::Value::object();
    request.set("dailySpin", true);
    // /v1/daily-spin only accepts {dailySpin, request_id}; sending "revision"
    // made the NAS reject every spin with HTTP 400.

    dailySpinErrorMsg_.clear();
    dailySpinPhase_ = DailySpinPhase::Requesting;

    if (kartSettlementWriter) {
        auto sub = std::make_shared<DailySpinSubmission>();
        sub->xuid = lastSnapshot_["xuid"].str();
        try {
            std::thread([sub, writer = kartSettlementWriter, req = std::move(request)]() mutable {
                try {
                    sub->reply = writer(std::move(req));
                } catch (...) {
                }
                sub->done.store(true, std::memory_order_release);
            }).detach();
            pendingDailySpin_ = std::move(sub);
            return true;
        } catch (const std::system_error&) {
            dailySpinPhase_ = DailySpinPhase::Idle;
            dailySpinErrorMsg_ = loftText("Não foi possível confirmar o giro no servidor. Tente novamente.");
            showToast(dailySpinErrorMsg_, 4000);
            return false;
        }
    }

    auto sub = std::make_shared<DailySpinSubmission>();
    sub->xuid = lastSnapshot_["xuid"].str();
    sub->reply = onlineWriter(std::move(request));
    sub->done.store(true, std::memory_order_release);
    pendingDailySpin_ = std::move(sub);
    pollDailySpinSubmission();
    return dailySpinPhase_ == DailySpinPhase::Spinning;
}

void LoftScreen::fastForwardDailySpinAnimation() {
    pollDailySpinSubmission();
    if (dailySpinPhase_ == DailySpinPhase::Spinning) {
        dailySpinElapsedSec_ = dailySpinDurationSec_;
        dailyWheelAngleRad_ = dailyWheelTargetAngleRad_;
        dailySpinPhase_ = DailySpinPhase::Revealed;
        dailySpinFocusBtn_ = 1;
        flushPendingDailySpinSnapshot();
        if (dailySpinResult_.valid) {
            showToast(std::string(loftText("Roleta Diária")) + ": " + describeDailySpinRewardTitle(dailySpinResult_), 4200);
        }
    }
}

void LoftScreen::setFeedbackCategoryIndex(int idx) {
    feedbackCategoryIdx_ = std::clamp(idx, 0, kFeedbackCategoryCount - 1);
}

std::string LoftScreen::offlineFeedbackPath() const {
    if (!profilePath_.empty()) {
        const auto slash = profilePath_.find_last_of("/\\");
        if (slash != std::string::npos) {
            return profilePath_.substr(0, slash + 1) + "loft_feedback_outbox.json";
        }
    }
    const std::string dir = platform::dataDir();
    if (!dir.empty()) return dir + "/loft_feedback_outbox.json";
    return {};
}

bool LoftScreen::saveOfflineFeedback(const std::string& category, const std::string& message) {
    const std::string path = offlineFeedbackPath();
    if (path.empty()) return false;
    json::Value list = json::Value::array();
    std::string raw;
    if (platform::readFile(path, raw) && !raw.empty()) {
        if (auto parsed = json::parse(raw); parsed && parsed->isArray()) {
            for (const auto& item : parsed->items()) {
                if (list.size() >= 19) break;
                list.push(item);
            }
        }
    }
    auto entry = json::Value::object();
    entry.set("category", category);
    entry.set("message", message);
    entry.set("gamertag", map_.wallet().gamertag.empty() ? std::string("Player") : map_.wallet().gamertag);
    const std::string plat = app::detectLoftPlatform(
        platform::platformName(), platform::isHandheld(),
        dualScreen_ || platform::isSecondaryDisplayAttached() || platform::hadSecondaryDisplay());
    entry.set("platform", plat.empty() ? platform::reportPlatformName() : plat);
    entry.set("release", std::string(XC_APP_VERSION));
    list.push(std::move(entry));
    return platform::writeFileAtomic(path, list.dump());
}

void LoftScreen::typeFeedbackText(std::string_view utf8) {
    if (pendingFeedback_) return;
    feedbackStatusMsg_.clear();
    feedbackStatusError_ = false;
    size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 == '\b' || b0 == 0x7Fu) {
            popLastUtf8Codepoint(feedbackMessage_);
            ++i;
            if (feedbackMessage_.empty()) {
                feedbackShift_ = true;
                feedbackAutoShift_ = true;
            }
            continue;
        }
        if (b0 == '\r') {
            if (i + 1 < utf8.size() && utf8[i + 1] == '\n') ++i;
            if (!feedbackMessage_.empty() && utf8CodepointCount(feedbackMessage_) < kFeedbackMaxChars) {
                const size_t n = feedbackMessage_.size();
                if (!(n >= 2 && feedbackMessage_[n - 1] == '\n' && feedbackMessage_[n - 2] == '\n')) {
                    feedbackMessage_.push_back('\n');
                    feedbackShift_ = true;
                    feedbackAutoShift_ = true;
                }
            }
            ++i;
            continue;
        }
        if (b0 == '\n') {
            if (!feedbackMessage_.empty() && utf8CodepointCount(feedbackMessage_) < kFeedbackMaxChars) {
                const size_t n = feedbackMessage_.size();
                if (!(n >= 2 && feedbackMessage_[n - 1] == '\n' && feedbackMessage_[n - 2] == '\n')) {
                    feedbackMessage_.push_back('\n');
                    feedbackShift_ = true;
                    feedbackAutoShift_ = true;
                }
            }
            ++i;
            continue;
        }
        if (b0 < 0x20u) {
            ++i;
            continue;
        }
        size_t cpLen = 1;
        if ((b0 & 0xE0u) == 0xC0u) cpLen = 2;
        else if ((b0 & 0xF0u) == 0xE0u) cpLen = 3;
        else if ((b0 & 0xF8u) == 0xF0u) cpLen = 4;
        if (i + cpLen > utf8.size()) break;
        bool validCont = true;
        for (size_t k = 1; k < cpLen; ++k) {
            if ((static_cast<unsigned char>(utf8[i + k]) & 0xC0u) != 0x80u) {
                validCont = false;
                break;
            }
        }
        if (!validCont) {
            ++i;
            continue;
        }
        // Filter C1 control characters U+0080..U+009F (0xC2 0x80..0x9F)
        if (cpLen == 2 && b0 == 0xC2u &&
            static_cast<unsigned char>(utf8[i + 1]) >= 0x80u &&
            static_cast<unsigned char>(utf8[i + 1]) <= 0x9Fu) {
            i += cpLen;
            continue;
        }
        if (utf8CodepointCount(feedbackMessage_) < kFeedbackMaxChars) {
            feedbackMessage_.append(utf8.substr(i, cpLen));
            if (feedbackAutoShift_ && b0 != ' ') {
                feedbackShift_ = false;
                feedbackAutoShift_ = false;
            }
        }
        i += cpLen;
    }
}

void LoftScreen::pollFeedbackSubmission() {
    if (!pendingFeedback_ || !pendingFeedback_->done.load(std::memory_order_acquire)) return;
    auto sub = std::move(pendingFeedback_);
    const auto& reply = sub->reply;
    if (reply.has("feedback") && reply["feedback"].isObject()) {
        if (!acceptKartSettlementSnapshot || acceptKartSettlementSnapshot(reply)) {
            applyOnlineSnapshot(reply);
        }
        feedbackMessage_.clear();
        feedbackShift_ = true;
        feedbackAutoShift_ = true;
        feedbackStatusMsg_.clear();
        feedbackStatusError_ = false;
        if (mode_ == Mode::Feedback) setMode(Mode::Explore);
        showToast(loftText("Feedback enviado! Obrigado pela colaboração."), 4000);
        return;
    }
    if (reply["feedbackError"].str() == "rate_limit") {
        feedbackStatusMsg_ = loftText("Limite de feedbacks atingido agora. Tente novamente mais tarde.");
        feedbackStatusError_ = true;
        showToast(feedbackStatusMsg_, 4500);
        return;
    }
    saveOfflineFeedback(sub->category, sub->message);
    feedbackStatusMsg_ = loftText("Sem conexão com o servidor do Loft. Seu rascunho foi salvo.");
    feedbackStatusError_ = true;
    showToast(feedbackStatusMsg_, 4500);
}

bool LoftScreen::submitFeedbackNow() {
    pollFeedbackSubmission();
    if (pendingFeedback_) return false;
    const std::string cleaned = sanitizeFeedbackText(feedbackMessage_);
    if (utf8CodepointCount(cleaned) < kFeedbackMinChars) {
        feedbackStatusMsg_ = loftText("Escreva pelo menos 5 caracteres antes de enviar.");
        feedbackStatusError_ = true;
        showToast(feedbackStatusMsg_, 3200);
        return false;
    }
    const std::string category = kFeedbackCategories[static_cast<size_t>(
        std::clamp(feedbackCategoryIdx_, 0, kFeedbackCategoryCount - 1))].id;

    if (!onlineAccount_ || (!kartSettlementWriter && !onlineWriter)) {
        saveOfflineFeedback(category, cleaned);
        feedbackMessage_.clear();
        feedbackShift_ = true;
        feedbackAutoShift_ = true;
        feedbackStatusMsg_.clear();
        feedbackStatusError_ = false;
        if (mode_ == Mode::Feedback) setMode(Mode::Explore);
        showToast(loftText("Modo offline: feedback salvo localmente no dispositivo."), 4000);
        return true;
    }

    auto fbObj = json::Value::object();
    fbObj.set("category", category);
    fbObj.set("message", cleaned);
    fbObj.set("gamertag", map_.wallet().gamertag.empty() ? std::string("Player") : map_.wallet().gamertag);
    const std::string plat = app::detectLoftPlatform(
        platform::platformName(), platform::isHandheld(),
        dualScreen_ || platform::isSecondaryDisplayAttached() || platform::hadSecondaryDisplay());
    fbObj.set("platform", plat.empty() ? platform::reportPlatformName() : plat);
    fbObj.set("release", std::string(XC_APP_VERSION));

    auto request = json::Value::object();
    request.set("feedback", std::move(fbObj));
    if (lastSnapshot_.has("revision")) {
        request.set("revision", lastSnapshot_["revision"].asInt());
    }

    if (kartSettlementWriter) {
        auto sub = std::make_shared<FeedbackSubmission>();
        sub->xuid = lastSnapshot_["xuid"].str();
        sub->category = category;
        sub->message = cleaned;
        try {
            std::thread([sub, writer = kartSettlementWriter, req = std::move(request)]() mutable {
                try {
                    sub->reply = writer(std::move(req));
                } catch (...) {
                }
                sub->done.store(true, std::memory_order_release);
            }).detach();
            pendingFeedback_ = std::move(sub);
            feedbackStatusMsg_ = loftText("Enviando...");
            feedbackStatusError_ = false;
            return true;
        } catch (const std::system_error&) {
            saveOfflineFeedback(category, cleaned);
            feedbackStatusMsg_ = loftText("Sem conexão com o servidor do Loft. Seu rascunho foi salvo.");
            feedbackStatusError_ = true;
            showToast(feedbackStatusMsg_, 4500);
            return false;
        }
    }

    // Synchronous writer path (unit tests or direct writer)
    auto sub = std::make_shared<FeedbackSubmission>();
    sub->xuid = lastSnapshot_["xuid"].str();
    sub->category = category;
    sub->message = cleaned;
    sub->reply = onlineWriter(std::move(request));
    sub->done.store(true, std::memory_order_release);
    pendingFeedback_ = std::move(sub);
    pollFeedbackSubmission();
    return !feedbackStatusError_;
}

namespace {
std::string kartUnconfirmedFilePath() {
    return platform::dataDir() + "/kart-unconfirmed.json";
}

int64_t currentEpochSec() {
    return static_cast<int64_t>(std::time(nullptr));
}

bool isKartCaptureExpired(const json::Value& capture, int64_t nowSec) {
    const int64_t savedAtSec = capture["savedAtSec"].asInt(0);
    // Server kart_matches expire after 7200s (2h); ignore negative clock skew.
    return savedAtSec > 0 && nowSec > savedAtSec + 7200;
}

bool isPermanentKartRejectStatus(int httpStatus) {
    return httpStatus == 400 || httpStatus == 403 || httpStatus == 404 || httpStatus == 409;
}

void removeKartUnconfirmedIfMatch(const std::string& match) {
    const std::string path = kartUnconfirmedFilePath();
    std::string raw;
    if (!platform::readFile(path, raw)) return;
    auto parsed = json::parse(raw);
    if (!parsed || !parsed->isObject() || (*parsed)["match"].str() == match) {
        std::remove(path.c_str());
    }
}
}  // namespace

std::string LoftScreen::kartResumeFilePath() const {
    std::string suffix = "local";
    if (onlineAccount_) {
        const std::string xuid = lastSnapshot_["xuid"].str();
        if (!xuid.empty()) {
            suffix.clear();
            suffix.reserve(xuid.size());
            for (char c : xuid) {
                if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                    (c >= 'A' && c <= 'Z') || c == '_' || c == '-') {
                    suffix.push_back(c);
                }
            }
            if (suffix.empty()) suffix = "online";
        } else {
            suffix = "online";
        }
    }
    return platform::dataDir() + "/kart-cup-" + suffix + ".json";
}

std::optional<kart::KartSavedCup> LoftScreen::loadSavedKartCup() const {
    const std::string path = kartResumeFilePath();
    std::string raw;
    if (!platform::readFile(path, raw) || raw.empty()) return std::nullopt;
    auto parsed = json::parse(raw);
    if (!parsed || !parsed->isObject()) {
        std::remove(path.c_str());
        return std::nullopt;
    }
    const auto& obj = *parsed;
    const int version = static_cast<int>(obj["version"].asInt(0));
    const int64_t seedVal = obj["seed"].asInt(0);
    const int diffVal = static_cast<int>(obj["difficulty"].asInt(-1));
    const int completedIdx = static_cast<int>(obj["completedRaceIndex"].asInt(-1));
    const std::string replay = obj["replay"].str();
    if (version != 1 || seedVal <= 0 || diffVal < 0 || diffVal > 2 ||
        completedIdx < 0 || completedIdx >= kart::kCupTrackCount - 1 ||
        replay.size() < 15 || replay.compare(0, 3, "v8:") != 0) {
        std::remove(path.c_str());
        return std::nullopt;
    }
    kart::KartSavedCup cup;
    cup.seed = static_cast<uint32_t>(seedVal);
    cup.difficulty = static_cast<kart::KartDifficulty>(diffVal);
    cup.completedRaceIndex = completedIdx;
    cup.playerCupPoints = static_cast<int>(obj["playerCupPoints"].asInt(0));
    cup.playerCupRank = std::clamp(static_cast<int>(obj["playerCupRank"].asInt(1)), 1, kart::kMaxRacers);
    cup.introSeconds = std::clamp(static_cast<float>(obj["introSeconds"].asNumber(3.6)), 0.0f, 10.0f);
    cup.replay = replay;
    cup.matchId = obj["match"].str();
    cup.startedAtSec = obj["startedAtSec"].asInt(0);
    cup.elapsedSec = std::max(0.0f, static_cast<float>(obj["elapsedSec"].asNumber(0.0)));
    cup.engaged = obj["engaged"].asBool(false);
    cup.online = obj["online"].asBool(false);
    const int64_t nowSec = currentEpochSec();
    const bool windowExpired = cup.startedAtSec > 0 && nowSec >= cup.startedAtSec + 7200;
    cup.expired = cup.online && (!onlineAccount_ || cup.matchId.empty() || windowExpired);
    return cup;
}

void LoftScreen::saveSavedKartCup(const kart::KartSavedCup& cup) {
    if (cup.seed == 0 || cup.completedRaceIndex < 0 ||
        cup.completedRaceIndex >= kart::kCupTrackCount - 1 || cup.replay.empty()) {
        return;
    }
    auto obj = json::Value::object();
    obj.set("version", 1);
    obj.set("seed", static_cast<int64_t>(cup.seed));
    obj.set("difficulty", static_cast<int>(cup.difficulty));
    obj.set("completedRaceIndex", cup.completedRaceIndex);
    obj.set("playerCupPoints", cup.playerCupPoints);
    obj.set("playerCupRank", cup.playerCupRank);
    obj.set("introSeconds", static_cast<double>(cup.introSeconds));
    obj.set("replay", cup.replay);
    obj.set("match", cup.matchId);
    obj.set("startedAtSec", cup.startedAtSec);
    obj.set("elapsedSec", static_cast<double>(cup.elapsedSec));
    obj.set("engaged", cup.engaged);
    obj.set("online", cup.online);
    obj.set("savedAtSec", currentEpochSec());
    const std::string path = kartResumeFilePath();
    if (platform::writeFileAtomic(path, obj.dump())) {
        XC_LOGI("Kart mid-cup progress saved: class=%s nextRace=%d/4 online=%d",
                kart::difficultyLabel(cup.difficulty), cup.completedRaceIndex + 2, cup.online ? 1 : 0);
    }
}

void LoftScreen::clearSavedKartCup() {
    std::remove(kartResumeFilePath().c_str());
}

void LoftScreen::pollKartSettlement() {
    if (!pendingKartSettlement_ || !pendingKartSettlement_->done.load(std::memory_order_acquire)) return;
    auto settlement = std::move(pendingKartSettlement_);
    const auto& reply = settlement->reply;
    const bool settledOk = reply.has("kartReward") && reply["xuid"].str() == settlement->xuid;
    const int httpStatus = static_cast<int>(reply["httpStatus"].asInt(0));
    if (settledOk) {
        removeKartUnconfirmedIfMatch(settlement->match);
    } else if (settlement->fromRetry && isPermanentKartRejectStatus(httpStatus)) {
        XC_LOGW("Kart unconfirmed replay rejected (HTTP=%d); discarding match=%.8s",
                httpStatus, settlement->match.c_str());
        removeKartUnconfirmedIfMatch(settlement->match);
    }
    if (!onlineAccount_ || waitingForAccount_ || lastSnapshot_["xuid"].str() != settlement->xuid) return;
    if (kartMatch_ == settlement->match) kartUi_.setRewardPending(false);
    if (!settledOk) {
        if (settlement->fromRetry) {
            if (isPermanentKartRejectStatus(httpStatus)) {
                checkUnconfirmedKart_ = false;
                kartRetryBackoffStep_ = 0;
                nextKartRetryMs_ = 0;
            } else {
                kartRetryBackoffStep_ = std::min(kartRetryBackoffStep_ + 1, 5);
                const uint64_t backoffMs = std::min<uint64_t>(120000ULL, 5000ULL << (kartRetryBackoffStep_ - 1));
                nextKartRetryMs_ = lastUpdateMs_ + backoffMs;
                checkUnconfirmedKart_ = true;
            }
        } else {
            showToast(loftText("Resultado do Kart não confirmado pelo servidor."));
            if (!isPermanentKartRejectStatus(httpStatus)) {
                checkUnconfirmedKart_ = true;
                kartRetryBackoffStep_ = 0;
                nextKartRetryMs_ = lastUpdateMs_ + 5000ULL;
            } else {
                checkUnconfirmedKart_ = false;
            }
        }
        return;
    }
    checkUnconfirmedKart_ = false;
    kartRetryBackoffStep_ = 0;
    nextKartRetryMs_ = 0;
    if (!acceptKartSettlementSnapshot || acceptKartSettlementSnapshot(reply)) applyOnlineSnapshot(reply);
    const int gold = static_cast<int>(reply["kartReward"].asInt());
    if (kartMatch_ == settlement->match) kartUi_.setVerifiedReward(gold);
    if (settlement->fromRetry) {
        XC_LOGI("Kart unconfirmed replay settled on retry: match=%.8s gold=%d",
                settlement->match.c_str(), gold);
        if (gold > 0 && toastText_.empty()) {
            showToast(loftText("Resultado do Kart confirmado!"));
        }
    }
    if (gold > 0) {
        if (!reply["goldCredits"].isArray()) pendingGoldCredits_.push_back(gold);
    }
}

void LoftScreen::retryUnconfirmedKartReplayIfNeeded(uint64_t nowMs) {
    if (!checkUnconfirmedKart_ || !onlineAccount_ || waitingForAccount_ || pendingKartSettlement_) return;
    auto writer = kartSettlementWriter ? kartSettlementWriter : onlineWriter;
    if (!writer) return;
    if (nextKartRetryMs_ != 0 && nowMs < nextKartRetryMs_) return;

    const std::string curXuid = lastSnapshot_["xuid"].str();
    if (curXuid.empty()) return;

    const std::string path = kartUnconfirmedFilePath();
    std::string raw;
    if (!platform::readFile(path, raw) || raw.empty()) {
        checkUnconfirmedKart_ = false;
        return;
    }
    auto capture = json::parse(raw);
    if (!capture || !capture->isObject()) {
        std::remove(path.c_str());
        checkUnconfirmedKart_ = false;
        return;
    }
    if (!(*capture)["retryable"].asBool(true)) {
        checkUnconfirmedKart_ = false;
        return;
    }
    const std::string savedXuid = (*capture)["xuid"].str();
    const std::string savedMatch = (*capture)["match"].str();
    const json::Value savedReplay = (*capture)["replay"];
    if (savedXuid != curXuid) {
        // Belongs to another account (or legacy file without xuid/match): stop polling for this account.
        checkUnconfirmedKart_ = false;
        return;
    }
    if (savedMatch.empty() || !savedReplay.isString() || savedReplay.str().empty()) {
        std::remove(path.c_str());
        checkUnconfirmedKart_ = false;
        return;
    }
    if (isKartCaptureExpired(*capture, currentEpochSec())) {
        XC_LOGI("Kart unconfirmed replay expired locally; discarding match=%.8s", savedMatch.c_str());
        std::remove(path.c_str());
        checkUnconfirmedKart_ = false;
        return;
    }
    const int durationSeconds = std::max(1, static_cast<int>((*capture)["durationSeconds"].asInt(1)));
    const int attempts = static_cast<int>((*capture)["attempts"].asInt(1)) + 1;
    capture->set("attempts", attempts);
    platform::writeFileAtomic(path, capture->dump());

    auto settlement = std::make_shared<KartSettlement>();
    settlement->match = savedMatch;
    settlement->xuid = curXuid;
    settlement->fromRetry = true;
    try {
        XC_LOGI("Retrying unconfirmed Kart settlement: match=%.8s attempt=%d", savedMatch.c_str(), attempts);
        std::thread([settlement, writer = std::move(writer), replay = savedReplay.str(), durationSeconds]() mutable {
            try {
                auto submission = json::Value::object();
                submission.set("match", settlement->match);
                submission.set("replay", std::move(replay));
                submission.set("durationSeconds", durationSeconds);
                auto request = json::Value::object();
                request.set("kart", std::move(submission));
                settlement->reply = writer(std::move(request));
            } catch (...) {
                // Handled on UI thread in pollKartSettlement().
            }
            settlement->done.store(true, std::memory_order_release);
        }).detach();
        pendingKartSettlement_ = std::move(settlement);
    } catch (const std::system_error&) {
        nextKartRetryMs_ = nowMs + 15000ULL;
    }
}

void LoftScreen::flushUnconfirmedKartReplayBeforeNewCup() {
    if (!onlineAccount_ || waitingForAccount_ || pendingKartSettlement_) return;
    auto writer = kartSettlementWriter ? kartSettlementWriter : onlineWriter;
    if (!writer) return;
    const std::string curXuid = lastSnapshot_["xuid"].str();
    if (curXuid.empty()) return;

    const std::string path = kartUnconfirmedFilePath();
    std::string raw;
    if (!platform::readFile(path, raw) || raw.empty()) return;
    auto capture = json::parse(raw);
    if (!capture || !capture->isObject() || !(*capture)["retryable"].asBool(true)) return;
    if ((*capture)["xuid"].str() != curXuid) return;
    const std::string savedMatch = (*capture)["match"].str();
    const auto& savedReplay = (*capture)["replay"];
    if (savedMatch.empty() || !savedReplay.isString() || savedReplay.str().empty()) {
        std::remove(path.c_str());
        checkUnconfirmedKart_ = false;
        return;
    }
    if (isKartCaptureExpired(*capture, currentEpochSec())) {
        XC_LOGI("Kart unconfirmed replay expired before new cup; discarding match=%.8s", savedMatch.c_str());
        std::remove(path.c_str());
        checkUnconfirmedKart_ = false;
        return;
    }
    const int durationSeconds = std::max(1, static_cast<int>((*capture)["durationSeconds"].asInt(1)));

    auto submission = json::Value::object();
    submission.set("match", savedMatch);
    submission.set("replay", savedReplay.str());
    submission.set("durationSeconds", durationSeconds);
    auto request = json::Value::object();
    request.set("kart", std::move(submission));
    auto reply = writer(std::move(request));
    if (reply.has("kartReward") && reply["xuid"].str() == curXuid) {
        removeKartUnconfirmedIfMatch(savedMatch);
        checkUnconfirmedKart_ = false;
        kartRetryBackoffStep_ = 0;
        nextKartRetryMs_ = 0;
        if (!acceptKartSettlementSnapshot || acceptKartSettlementSnapshot(reply)) applyOnlineSnapshot(reply);
        const int gold = static_cast<int>(reply["kartReward"].asInt());
        XC_LOGI("Kart unconfirmed replay settled before new cup: match=%.8s gold=%d", savedMatch.c_str(), gold);
        if (gold > 0 && !reply["goldCredits"].isArray()) pendingGoldCredits_.push_back(gold);
    } else if (isPermanentKartRejectStatus(static_cast<int>(reply["httpStatus"].asInt(0)))) {
        removeKartUnconfirmedIfMatch(savedMatch);
        checkUnconfirmedKart_ = false;
    }
}

void LoftScreen::awardKartVictoryIfNeeded() {
    if (onlineAccount_) {
        if (!kartUi_.engine().isCupComplete() || kartSettled_ || kartMatch_.empty() ||
            pendingKartSettlement_ || !kartSettlementWriter) return;
        kartSettled_ = true;
        auto replay = kartUi_.serializedReplay();
        XC_LOGI("Kart cup complete: match=%.8s class=%s rank=%d replayBytes=%zu",
                kartMatch_.c_str(), kart::difficultyLabel(kartUi_.engine().difficulty()),
                kartUi_.engine().playerKart().cupRank, replay.size());
        if (replay.empty()) {
            showToast(loftText("Resultado do Kart não confirmado pelo servidor."));
            return;
        }
        const int durationSeconds = std::max(1, static_cast<int>(std::lround(kartMatchElapsedSec_)));
        auto settlement = std::make_shared<KartSettlement>();
        settlement->match = kartMatch_;
        settlement->xuid = lastSnapshot_["xuid"].str();
        try {
            std::thread([settlement, writer = kartSettlementWriter, replay = std::move(replay), durationSeconds,
                         seed = kartUi_.engine().cupSeed(), difficulty = kartUi_.engine().difficulty()]() mutable {
                try {
                    auto submission = json::Value::object();
                    submission.set("match", settlement->match);
                    submission.set("replay", std::move(replay));
                    submission.set("durationSeconds", durationSeconds);
                    auto request = json::Value::object();
                    request.set("kart", submission);
                    settlement->reply = writer(std::move(request));
                    if (!settlement->reply.has("kartReward")) {
                        const int httpStatus = static_cast<int>(settlement->reply["httpStatus"].asInt(0));
                        // Persist full metadata so unconfirmed replays retry automatically once online.
                        auto capture = json::Value::object();
                        capture.set("xuid", settlement->xuid);
                        capture.set("match", settlement->match);
                        capture.set("durationSeconds", durationSeconds);
                        capture.set("seed", static_cast<int64_t>(seed));
                        capture.set("difficulty", static_cast<int>(difficulty));
                        capture.set("replay", submission["replay"]);
                        capture.set("savedAtSec", currentEpochSec());
                        capture.set("attempts", 1);
                        capture.set("retryable", !isPermanentKartRejectStatus(httpStatus));
                        if (platform::writeFileAtomic(kartUnconfirmedFilePath(), capture.dump())) {
                            XC_LOGI("Kart unconfirmed replay saved for match=%.8s (retryable=%d)",
                                    settlement->match.c_str(), !isPermanentKartRejectStatus(httpStatus) ? 1 : 0);
                        }
                    }
                } catch (...) {
                    // A failed transport is handled on the UI thread.
                }
                settlement->done.store(true, std::memory_order_release);
            }).detach();
            pendingKartSettlement_ = std::move(settlement);
            kartUi_.setRewardPending(true);
        } catch (const std::system_error&) {
            showToast(loftText("Resultado do Kart não confirmado pelo servidor."));
        }
        return;
    }
    int winGold = 0;
    if (kartUi_.consumePendingWinGold(winGold)) {
        const auto& race = kartUi_.engine();
        const std::string result = "Copa PSBox Kart " + std::string(kart::difficultyLabel(race.difficulty())) +
                                   " • " + std::to_string(race.playerKart().cupRank) + "º lugar";
        const int credited = map_.awardMinigameGold(winGold, result);
        if (saveProfile() && credited > 0) {
            pendingGoldCredits_.push_back(credited);
        }
    }
}

void LoftScreen::syncTcgState() {
    bool dirty = false;
    int delta = 0;
    std::string desc;
    bool duelReward = false;
    std::vector<int> rewards;
    while (tcgUi_.consumeGoldDelta(delta, desc, duelReward)) {
        if (duelReward && tcgUi_.isPracticeMatch()) continue;
        if (!onlineAccount_ && duelReward && delta > 0) {
            const int credited = map_.awardMinigameGold(delta, desc);
            if (credited > 0) {
                dirty = true;
                rewards.push_back(credited);
            }
            continue;
        }
        const int before = map_.wallet().gold;
        if (map_.applyGoldDelta(delta, desc)) {
            dirty = true;
            if (!onlineAccount_ && duelReward && map_.wallet().gold > before)
                rewards.push_back(map_.wallet().gold - before);
        }
    }
    tcg::TcgProfile updated;
    if (tcgUi_.consumeProfileDirty(updated)) {
        map_.tcgProfile() = std::move(updated);
        dirty = true;
    }
    tcgUi_.syncExternalGold(displayedGold());
    tcgUi_.setP2pRoomCode(map_.wallet().p2pRoomCode);
    if (dirty && saveProfile()) {
        pendingGoldCredits_.insert(pendingGoldCredits_.end(), rewards.begin(), rewards.end());
    }
}

media::CardAudioEvents LoftScreen::takeUnoAudioEvents() {
    auto events = std::exchange(unoAudio_, {});
    events.active = mode_ == Mode::UnoGame;
    return events;
}

void LoftScreen::engageMatchAsync(const char* gameKey, const std::string& matchId) {
    if (!onlineAccount_ || !gameKey || matchId.empty()) return;
    auto body = json::Value::object();
    body.set("match", matchId);
    body.set("engage", true);
    auto request = json::Value::object();
    request.set(gameKey, std::move(body));
    if (kartSettlementWriter) {
        try {
            std::thread([writer = kartSettlementWriter, req = std::move(request)]() mutable {
                try {
                    writer(std::move(req));
                } catch (...) {
                }
            }).detach();
            return;
        } catch (const std::system_error&) {
            return;
        }
    }
    if (onlineWriter) {
        onlineWriter(std::move(request));
    }
}

void LoftScreen::selectUnoDraw(int count) {
    if (unoHandIdx_ < count) unoReturnCard_ = unoHandIdx_;
    unoHandIdx_ = count;
}

bool LoftScreen::unoDrawFocused() const {
    const int seat = unoLocalSeat();
    return seat >= 0 && unoAnim_.phase == UnoAnimPhase::Idle && uno().currentPlayer() == seat &&
           unoHandIdx_ >= static_cast<int>(uno().getHand(seat).size());
}

bool LoftScreen::prepareUnoPointerTurn() {
    const int seat = unoLocalSeat();
    if (unoAnim_.phase == UnoAnimPhase::TurnBanner && !uno().isGameOver() && uno().currentPlayer() == seat) {
        unoAnim_.phase = UnoAnimPhase::Idle;
        unoAnim_.elapsedSec = unoAnim_.durationSec = 0.0f;
        unoAnim_.highlightedSeat = seat;
    }
    if (unoAnim_.phase != UnoAnimPhase::Idle || uno().currentPlayer() != seat) {
        fastForwardUnoAnimation();
        return false;
    }
    return true;
}

void LoftScreen::activateUnoDraw() {
    if (!prepareUnoPointerTurn()) return;
    selectUnoDraw(static_cast<int>(uno().getHand(unoLocalSeat()).size()));
    ui::NavInput nav{};
    nav.accept = true;
    handleInput(nav);
    unoPointer_ = true;
}

void LoftScreen::resetUnoUiState(bool startNew) {
    unoReturnCard_ = 0;
    unoAudio_ = {};
    if (unoTableActive()) {
        unoHandIdx_ = 0;
    } else if (startNew) {
        awardUnoVictoryIfNeeded();
        unoMatch_.clear();
        unoEngaged_ = false;
        unoMatchElapsedSec_ = 0.0f;
        unoMoves_ = json::Value::array();
        if (onlineAccount_ && onlineWriter) {
            auto start = json::Value::object();
            start.set("start", true);
            start.set("deferred", true);
            auto request = json::Value::object();
            request.set("uno", std::move(start));
            auto reply = onlineWriter(std::move(request));
            unoMatch_ = reply["unoMatch"].str();
            if (!unoMatch_.empty()) {
                uno() = cards::UnoEngine(static_cast<uint32_t>(reply["unoSeed"].asInt()));
                applyOnlineSnapshot(reply);
            } else {
                uno().startNewGame(4);
                showToast(loftText("Partida de UNO sem recompensa online."));
            }
        } else {
            uno().startNewGame(4);
        }
        unoWinAwarded_ = false;
        unoVerifiedGold_ = 0;
        unoHandIdx_ = 0;
    }
    unoExitOpen_ = false;
    unoResultExitFocused_ = false;
    unoWildPickerOpen_ = false;
    unoWildPendingCardIdx_ = -1;
    unoWildColorFocus_ = 0;
    unoAnim_ = UnoAnimState{};
    unoAnim_.phase = UnoAnimPhase::Idle;
    unoAnim_.displayTopCard = uno().topCard();
    unoAnim_.displayActiveColor = uno().activeColor();
    unoAnim_.highlightedSeat = uno().isGameOver() ? std::max(0, uno().winner()) : uno().currentPlayer();
    if (uno().isGameOver()) {
        unoAnim_.bannerTitle = (uno().winner() == unoLocalSeat())
                                   ? loftText("Voce venceu o UNO!")
                                   : (uno().playerLabel(uno().winner()) + loftText(" venceu o UNO!"));
        unoAnim_.bannerSubtitle = unoLocalSeat() < 0 ? "" : loftText("Aperte [X] ou [Triangulo] para Nova Partida");
    } else if (!unoTableActive() && uno().currentPlayer() != unoLocalSeat()) {
        beginUnoTurnLeadIn(uno().currentPlayer());
    } else {
        unoAnim_.bannerTitle = unoNextPlayerSubtitle(uno(), uno().currentPlayer(), unoLocalSeat());
        unoAnim_.bannerSubtitle = uno().currentPlayer() == unoLocalSeat() ? loftText("Escolha uma carta compativel ou compre do monte.") : "";
    }
}

void LoftScreen::beginUnoTurnLeadIn(int botPlayer) {
    constexpr float kUnoTurnLeadInSec = 0.28f;
    unoAnim_.phase = UnoAnimPhase::TurnLeadIn;
    unoAnim_.elapsedSec = 0.0f;
    unoAnim_.durationSec = kUnoTurnLeadInSec;
    unoAnim_.displayTopCard = uno().topCard();
    unoAnim_.displayActiveColor = uno().activeColor();
    unoAnim_.highlightedSeat = botPlayer;
    unoAnim_.hasCustomStartRect = false;
    unoAnim_.bannerTitle = loftFormatText("Vez de %1", uno().playerLabel(botPlayer));
    unoAnim_.bannerSubtitle = loftText("Analisando jogada...");
}

std::array<int, 4> LoftScreen::captureUnoCounts(const cards::UnoEngine& game) {
    std::array<int, 4> counts{0, 0, 0, 0};
    for (int i = 0; i < 4; ++i) {
        counts[static_cast<size_t>(i)] = static_cast<int>(game.getHand(i).size());
    }
    return counts;
}

int LoftScreen::unoRecordedMoveIndex(const cards::UnoTurnEvent& ev, int requestedIndex) {
    switch (ev.action) {
        case cards::UnoTurnAction::PlayCard:
        case cards::UnoTurnAction::DrawAndPlay:
            return requestedIndex;
        case cards::UnoTurnAction::DrawKeepTurn:
            return -2;
        case cards::UnoTurnAction::PassAfterDraw:
            return -3;
        case cards::UnoTurnAction::DrawAndPass:
        case cards::UnoTurnAction::PassNoCards:
        case cards::UnoTurnAction::None:
            return -1;
    }
    return -1;
}

void LoftScreen::executeUnoEngineAction(cards::UnoEngine& game, int seat, int index,
                                        cards::CardColor color, bool isBot, cards::UnoTurnEvent& outEvent) {
    outEvent = {};
    if (isBot) {
        game.stepRoomBot(outEvent);
    } else if (index == -2) {
        game.passAfterDraw(seat, &outEvent);
    } else if (index == -1) {
        game.drawCard(seat, &outEvent);
    } else {
        game.playCard(seat, index, color, &outEvent);
    }
}

void LoftScreen::executeUnoLocalTurn(int index, cards::CardColor color) {
    const int localSeat = unoLocalSeat();
    if (localSeat < 0 || uno().isGameOver() || uno().currentPlayer() != localSeat) return;
    if (index >= 0) unoHandIdx_ = index;
    if (unoTableActive()) {
        submitUnoTurn(index, index < 0 ? 0 : static_cast<int>(color));
        return;
    }
    const auto prevTop = uno().topCard();
    const auto prevColor = uno().activeColor();
    const auto prevCounts = captureUnoCounts(uno());
    cards::UnoTurnEvent ev{};
    executeUnoEngineAction(uno(), localSeat, index, color, false, ev);
    if (!ev.valid) return;
    if (!unoMatch_.empty()) {
        const int moveIdx = unoRecordedMoveIndex(ev, index);
        auto move = json::Value::array();
        move.push(moveIdx);
        move.push(moveIdx < 0 ? 0 : static_cast<int>(color));
        unoMoves_.push(std::move(move));
        if (!unoEngaged_) {
            unoEngaged_ = true;
            engageMatchAsync("uno", unoMatch_);
        }
    }
    if (index >= 0) awardUnoVictoryIfNeeded();
    animateRoomTurn(ev, prevTop, prevColor, prevCounts);
}

void LoftScreen::animateRoomTurn(const cards::UnoTurnEvent& ev, cards::Card prevTop,
                                 cards::CardColor prevColor, const std::array<int, 4>& prevCounts) {
    if (!ev.valid) return;
    const int localSeat = unoLocalSeat();
    const bool local = ev.actingPlayer == localSeat;
    const bool draw = (ev.action == cards::UnoTurnAction::DrawAndPass ||
                       ev.action == cards::UnoTurnAction::DrawKeepTurn);
    if (draw || ev.action == cards::UnoTurnAction::DrawAndPlay) unoAudio_.draw = true;
    unoWildPickerOpen_ = false;
    unoWildPendingCardIdx_ = -1;
    unoAnim_.event = ev;
    unoAnim_.elapsedSec = 0.0f;
    unoAnim_.hasCustomStartRect = false;
    unoAnim_.preTurnCounts = prevCounts;
    unoAnim_.hasPreTurnCounts = true;
    secondaryDirty_ = true;
    if (ev.action == cards::UnoTurnAction::PassNoCards || ev.action == cards::UnoTurnAction::PassAfterDraw) {
        unoAnim_.phase = UnoAnimPhase::TurnBanner;
        unoAnim_.durationSec = 0.48f;
        unoAnim_.displayTopCard = uno().topCard();
        unoAnim_.displayActiveColor = uno().activeColor();
        unoAnim_.hasPreTurnCounts = false;
        unoAnim_.highlightedSeat = ev.nextPlayer >= 0 ? ev.nextPlayer : ev.actingPlayer;
        unoAnim_.bannerTitle = unoEventBannerTitle(uno(), ev, localSeat);
        unoAnim_.bannerSubtitle = unoNextPlayerSubtitle(uno(), ev.nextPlayer, localSeat);
        return;
    }
    if (local && ev.action == cards::UnoTurnAction::PlayCard) {
        const int count = static_cast<int>(uno().getHand(localSeat).size());
        unoHandIdx_ = std::clamp(unoHandIdx_, 0, count);
        const UnoHandGeom geom = computeUnoHandGeom(unoModalRect(kVirtualW, kVirtualH, compact43_), count + 1);
        unoAnim_.customStartRect = {geom.startX + unoHandIdx_ * geom.step, geom.baseY - 26, geom.cardW, geom.cardH};
        unoAnim_.hasCustomStartRect = true;
    } else if (local && ev.action == cards::UnoTurnAction::DrawKeepTurn && uno().hasPendingDrawnCard(localSeat)) {
        unoHandIdx_ = uno().pendingDrawnIndex();
    }
    unoAnim_.phase = UnoAnimPhase::CardFlight;
    unoAnim_.durationSec = local ? (draw ? 0.26f : 0.30f) : (draw ? 0.40f : 0.50f);
    unoAnim_.displayTopCard = prevTop;
    unoAnim_.displayActiveColor = prevColor;
    unoAnim_.highlightedSeat = ev.actingPlayer;
    unoAnim_.bannerTitle = local
        ? (draw ? loftText("Voce comprou 1 carta") : unoEventBannerTitle(uno(), ev, localSeat))
        : unoSeatNamePt(uno(), ev.actingPlayer, localSeat) +
            (draw ? loftText(" comprando carta...") : loftText(" jogando carta..."));
    unoAnim_.bannerSubtitle.clear();
}

void LoftScreen::updateUnoAnimation(float dt) {
    constexpr float kUnoTurnBannerSec = 0.48f;

    if (unoAnim_.phase == UnoAnimPhase::Idle) {
        if (!uno().isGameOver() && !unoTableActive() && uno().currentPlayer() != unoLocalSeat()) {
            beginUnoTurnLeadIn(uno().currentPlayer());
        } else if (uno().isGameOver()) {
            if (!unoTableActive()) awardUnoVictoryIfNeeded();
        }
        return;
    }

    if (unoAnim_.phase == UnoAnimPhase::TurnLeadIn) {
        unoAnim_.elapsedSec += dt;
        if (unoAnim_.elapsedSec >= unoAnim_.durationSec) {
            const cards::Card prevTop = uno().topCard();
            const cards::CardColor prevCol = uno().activeColor();
            const auto prevCounts = captureUnoCounts(uno());
            cards::UnoTurnEvent ev{};
            if (!unoTableActive() && uno().stepBotTurn(ev)) {
                animateRoomTurn(ev, prevTop, prevCol, prevCounts);
            } else {
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
                secondaryDirty_ = true;
            }
        }
        return;
    }

    if (unoAnim_.phase == UnoAnimPhase::CardFlight) {
        unoAnim_.elapsedSec += dt;
        if (unoAnim_.elapsedSec >= unoAnim_.durationSec) {
            const auto action = unoAnim_.event.action;
            if (action == cards::UnoTurnAction::PlayCard || action == cards::UnoTurnAction::DrawAndPlay)
                unoAudio_.place = true;
            if (unoAnim_.event.drawPenaltyCount > 0) unoAudio_.draw = true;
            unoAnim_.displayTopCard = uno().topCard();
            unoAnim_.displayActiveColor = uno().activeColor();
            unoAnim_.hasCustomStartRect = false;
            unoAnim_.hasPreTurnCounts = false;
            secondaryDirty_ = true;
            if (unoAnim_.event.gameOver || uno().isGameOver()) {
                if (!unoTableActive()) awardUnoVictoryIfNeeded();
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
                const int winSeat = (uno().winner() >= 0) ? uno().winner() : unoAnim_.event.winner;
                unoAnim_.highlightedSeat = std::max(0, winSeat);
                unoAnim_.bannerTitle = (winSeat == unoLocalSeat())
                                           ? loftText("Voce venceu o UNO!")
                                           : (uno().playerLabel(winSeat) + loftText(" venceu o UNO!"));
                unoAnim_.bannerSubtitle = unoLocalSeat() < 0 ? "" : loftText("Aperte [X] ou [Triangulo] para Nova Partida");
            } else if (action == cards::UnoTurnAction::DrawKeepTurn &&
                       unoAnim_.event.actingPlayer == unoLocalSeat() &&
                       uno().hasPendingDrawnCard(unoLocalSeat())) {
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
                unoAnim_.highlightedSeat = unoLocalSeat();
                unoHandIdx_ = uno().pendingDrawnIndex();
                unoAnim_.bannerTitle = unoEventBannerTitle(uno(), unoAnim_.event, unoLocalSeat());
                unoAnim_.bannerSubtitle = loftText("Jogue a carta comprada ou passe a vez.");
            } else {
                unoAnim_.phase = UnoAnimPhase::TurnBanner;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = kUnoTurnBannerSec;
                unoAnim_.highlightedSeat = std::max(0, unoAnim_.event.nextPlayer);
                unoAnim_.bannerTitle = unoEventBannerTitle(uno(), unoAnim_.event, unoLocalSeat());
                unoAnim_.bannerSubtitle = unoNextPlayerSubtitle(uno(), unoAnim_.event.nextPlayer, unoLocalSeat());
            }
        }
        return;
    }

    if (unoAnim_.phase == UnoAnimPhase::TurnBanner) {
        unoAnim_.elapsedSec += dt;
        if (unoAnim_.elapsedSec >= unoAnim_.durationSec) {
            secondaryDirty_ = true;
            if (uno().isGameOver()) {
                if (!unoTableActive()) awardUnoVictoryIfNeeded();
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
            } else if (!unoTableActive() && uno().currentPlayer() != unoLocalSeat()) {
                beginUnoTurnLeadIn(uno().currentPlayer());
            } else {
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
                unoAnim_.highlightedSeat = uno().currentPlayer();
                if (uno().hasPendingDrawnCard(unoLocalSeat())) {
                    unoHandIdx_ = uno().pendingDrawnIndex();
                }
                unoAnim_.bannerTitle = unoNextPlayerSubtitle(uno(), uno().currentPlayer(), unoLocalSeat());
                unoAnim_.bannerSubtitle = uno().currentPlayer() == unoLocalSeat()
                    ? (uno().hasPendingDrawnCard(unoLocalSeat())
                           ? loftText("Jogue a carta comprada ou passe a vez.")
                           : loftText("Escolha uma carta compativel ou compre do monte."))
                    : "";
            }
        }
    }
}

void LoftScreen::fastForwardUnoAnimation() {
    if (unoAnim_.phase != UnoAnimPhase::Idle) {
        unoAnim_.elapsedSec = unoAnim_.durationSec;
        updateUnoAnimation(0.001f);
    } else if (!uno().isGameOver() && !unoTableActive() && uno().currentPlayer() != unoLocalSeat()) {
        beginUnoTurnLeadIn(uno().currentPlayer());
        unoAnim_.elapsedSec = unoAnim_.durationSec;
        updateUnoAnimation(0.001f);
    }
}

void LoftScreen::update(uint64_t nowMs) {
    arcade::poll(kartSettlementWriter);
    if (dynamic_media::poll(kartSettlementWriter ? kartSettlementWriter : onlineWriter)) {
        secondaryDirty_ = true;
    }
    if (faqStore_.poll()) {
        secondaryDirty_ = true;
    }
    if (guestEntryFadeAt_ && nowMs >= guestEntryFadeAt_ + 220) {
        if (pendingGuestRoom_) {
            auto room = std::move(*pendingGuestRoom_);
            pendingGuestRoom_.reset();
            setLoftGuestRoom(room);
            guestEntryFadeAt_ = nowMs;
        } else {
            guestEntryFadeAt_ = 0;
        }
    }
    if (guestExitFadeAt_ && nowMs >= guestExitFadeAt_ + 220) {
        if (loftGuestMap_) {
            guestExitFadeAt_ = 0;
            if (onLeaveLoftRoom) onLeaveLoftRoom();
            guestExitFadeAt_ = nowMs;
        } else {
            guestExitFadeAt_ = 0;
        }
    }

    pollAsyncLayoutSave();
    pollKartSettlement();
    retryUnconfirmedKartReplayIfNeeded(nowMs);
    pollFeedbackSubmission();
    pollAvatarNameSubmission();
    pollDailySpinSubmission();
    pollTcgOnlineSubmissions();
    pollSupportRefresh();
    if (avatarNameImeOpen_) {
        std::string sysText;
        const auto st = platform::pollSystemKeyboard(sysText);
        if (st == platform::KeyboardStatus::Accepted) {
            avatarNameImeOpen_ = false;
            avatarNameInput_.clear();
            typeAvatarNameText(sysText);
            if (!avatarNameInput_.empty()) submitAvatarNameNow(avatarNameInput_);
        } else if (st == platform::KeyboardStatus::Cancelled) {
            avatarNameImeOpen_ = false;
        }
    }
    if (feedbackSystemImeOpen_) {
        std::string sysText;
        const auto st = platform::pollSystemKeyboard(sysText);
        if (st == platform::KeyboardStatus::Accepted) {
            feedbackSystemImeOpen_ = false;
            feedbackMessage_.clear();
            typeFeedbackText(sysText);
        } else if (st == platform::KeyboardStatus::Cancelled || st == platform::KeyboardStatus::Closed) {
            feedbackSystemImeOpen_ = false;
        }
    }
    if (friendFilterImeOpen_) {
        std::string sysText;
        const auto st = platform::pollSystemKeyboard(sysText);
        if (st == platform::KeyboardStatus::Accepted) {
            friendFilterImeOpen_ = false;
            friendFilterQuery_.clear();
            typeFriendText(friendFilterQuery_, sysText, 24);
            loftFriendsFirst_ = 0;
        } else if (st == platform::KeyboardStatus::Cancelled || st == platform::KeyboardStatus::Closed) {
            friendFilterImeOpen_ = false;
        }
    }
    if (addFriendImeOpen_) {
        std::string sysText;
        const auto st = platform::pollSystemKeyboard(sysText);
        if (st == platform::KeyboardStatus::Accepted) {
            addFriendImeOpen_ = false;
            addFriendQuery_.clear();
            typeFriendText(addFriendQuery_, sysText, 24);
            submitAddFriendSearch();
        } else if (st == platform::KeyboardStatus::Cancelled || st == platform::KeyboardStatus::Closed) {
            addFriendImeOpen_ = false;
        }
    }
    if (mode_ == Mode::Feedback && dualScreen_ && !pendingFeedback_) {
        std::string imeText;
        bool imeSubmitted = false;
        if (platform::pollSecondaryImeText(imeText, imeSubmitted)) {
            feedbackMessage_ = std::move(imeText);
            feedbackStatusMsg_.clear();
            feedbackStatusError_ = false;
            secondaryDirty_ = true;
            if (imeSubmitted) {
                const bool ready = utf8CodepointCount(sanitizeFeedbackText(feedbackMessage_)) >= kFeedbackMinChars;
                feedbackFocusZone_ = 6;
                feedbackFocusCol_ = ready ? 1 : 0;
                if (ready) {
                    submitFeedbackNow();
                }
            }
        }
    }
    // Anchor any pending toast that was created before the first timestamp tick
    if (!toastText_.empty() && (toastUntilMs_ & kToastPendingFlag)) {
        uint64_t dur = toastUntilMs_ & ~kToastPendingFlag;
        toastUntilMs_ = nowMs + dur;
    }
    if (!toastText_.empty() && !(toastUntilMs_ & kToastPendingFlag) && nowMs >= toastUntilMs_) {
        toastText_.clear();
        toastUntilMs_ = 0;
    }

    float dt = 0.0f;
    if (lastUpdateMs_ == 0) {
        if (nowMs > 0) lastUpdateMs_ = nowMs;
    } else if (nowMs > lastUpdateMs_) {
        dt = std::min(0.1f, static_cast<float>(nowMs - lastUpdateMs_) / 1000.0f);
        lastUpdateMs_ = nowMs;
    }

    decorReaders_ = 0;
    if (!loftGuestMap_ && avatar_.isSitting() && !map_.findPlacedByUid(avatar_.sittingOnUid()))
        avatar_.standUp();
    tickUnoTable(dt);
    pokerObjects_.tick(*this,dt);
    tickKartRoom(dt);
    tickTcgRoom(dt);
    gifts_.update(dt);
    if (dt > 0.0f) {
        if (!focusedRoomTvUid_.empty()) {
            constexpr float zoomDurationSec = 0.36f;
            const float target = roomTvFocused_ ? 1.0f : -1.0f;
            roomTvZoomProgress_ = std::clamp(roomTvZoomProgress_ + target * dt / zoomDurationSec, 0.0f, 1.0f);
            if (!roomTvFocused_ && roomTvZoomProgress_ == 0.0f) resetRoomTvFocus();
        }
        if (dailySpinPhase_ == DailySpinPhase::Requesting) {
            dailyWheelAngleRad_ += 11.0f * dt;
        } else if (dailySpinPhase_ == DailySpinPhase::Spinning) {
            dailySpinElapsedSec_ = std::min(dailySpinDurationSec_, dailySpinElapsedSec_ + dt);
            const float t = std::clamp(dailySpinElapsedSec_ / std::max(0.01f, dailySpinDurationSec_), 0.0f, 1.0f);
            const float inv = 1.0f - t;
            const float easeOutCubic = 1.0f - inv * inv * inv;
            dailyWheelAngleRad_ = dailyWheelStartAngleRad_ +
                                  (dailyWheelTargetAngleRad_ - dailyWheelStartAngleRad_) * easeOutCubic;
            if (dailySpinElapsedSec_ >= dailySpinDurationSec_) {
                dailyWheelAngleRad_ = dailyWheelTargetAngleRad_;
                dailySpinPhase_ = DailySpinPhase::Revealed;
                dailySpinFocusBtn_ = 1;
                flushPendingDailySpinSnapshot();
                if (dailySpinResult_.valid) {
                    showToast(std::string(loftText("Roleta Diária")) + ": " +
                                  describeDailySpinRewardTitle(dailySpinResult_),
                              4200);
                }
            }
        }

        // Keep TCG Casual Online Queue / Ready Check alive anywhere in the Loft!
        if (mode_ != Mode::TcgGame && (tcgUi_.isOnlineSearching() || tcgUi_.isOnlineReadyCheckOpen())) {
            pollTcgOnlineSubmissions();
            tcgUi_.update(dt);
            if (tcgUi_.screen() == tcg::TcgScreen::DuelArena) {
                mode_ = Mode::TcgGame;
            }
        }

        // Tick consumable/emote/walk-grace timers without wiping active walk animation phase
        avatar_.tickPassive(dt);
        if (loftGuestMap_) loftGuestAvatar_.tickPassive(dt);

        // Smooth camera zoom and pan (cameraX_/cameraY_ are top-left world coords in LoftRenderer)
        float targetZoom = (mode_ == Mode::Design) ? kDesignModeZoom
                         : ((mode_ == Mode::Inventory) ? kDesignZoom : kNormalZoom);
        const bool keepCompactZoom = compact43_;
        if (keepCompactZoom) {
            // Never zoom out to tiny unreadable sprites when opening StartMenu/Inventory/Design on 4:3 handhelds
            targetZoom = kNormalZoom * 1.40f;
        }
        const float alpha = 1.0f - std::exp(-8.0f * dt);
        cameraZoom_ += (targetZoom - cameraZoom_) * alpha;

        float focusWorldX = 12.5f * static_cast<float>(kTileSize);
        float focusWorldY = 5.4f * static_cast<float>(kTileSize);
        float screenFocusX = static_cast<float>(kVirtualW) * 0.5f;
        float screenFocusY = dualScreen_
            ? (static_cast<float>(kVirtualH) * 0.5f)
            : (static_cast<float>(kTopBarH + (kVirtualH - kBottomHudH)) * 0.5f);

        if (keepCompactZoom) {
            // Follow the avatar smoothly inside the centered 1440x1080 4:3 viewport so the room
            // fills 100% of compact 4:3 screens with large sprites and zero empty sidebars.
            const float halfVisW = (1440.0f * 0.5f) / std::max(0.25f, cameraZoom_);
            const float visH = dualScreen_ ? static_cast<float>(kVirtualH)
                                           : static_cast<float>(kVirtualH - kTopBarH - kBottomHudH);
            const float halfVisH = (visH * 0.5f) / std::max(0.25f, cameraZoom_);
            const float roomMinX = 0.0f;
            const float roomMaxX = static_cast<float>(map_.width()) * static_cast<float>(kTileSize);
            const float roomMinY = -2.2f * static_cast<float>(kTileSize);
            const float roomMaxY = static_cast<float>(map_.height()) * static_cast<float>(kTileSize);
            const float minFx = roomMinX + halfVisW;
            const float maxFx = roomMaxX - halfVisW;
            const float minFy = roomMinY + halfVisH;
            const float maxFy = roomMaxY - halfVisH;
            focusWorldX = (minFx < maxFx) ? std::clamp(avatar_.x(), minFx, maxFx) : (roomMinX + roomMaxX) * 0.5f;
            focusWorldY = (minFy < maxFy) ? std::clamp(avatar_.y(), minFy, maxFy) : (roomMinY + roomMaxY) * 0.5f;
        }

        if (!compact43_ && mode_ == Mode::Design) {
            const ui::Rect drawer = designDrawerRect(kVirtualW, kVirtualH, false);
            screenFocusX = static_cast<float>(drawer.x) * 0.5f;
        } else if (!compact43_ && mode_ == Mode::Inventory) {
            const ui::Rect drawer = inventoryDrawerRect(kVirtualW, kVirtualH, map_.inventory().size(), false);
            screenFocusX = static_cast<float>(drawer.x) * 0.5f;
        }

        const float targetCamX = cameraTopLeftXForFocus(focusWorldX, screenFocusX, cameraZoom_);
        const float targetCamY = cameraTopLeftYForFocus(focusWorldY, screenFocusY, cameraZoom_);
        cameraX_ += (targetCamX - cameraX_) * alpha;
        cameraY_ += (targetCamY - cameraY_) * alpha;
    }

    if (mode_ == Mode::ArcadeGame && arcadeGame_) {
        arcadeTicks_ += dt * arcade::kTicksPerSecond;
        auto input = arcadeInput_;
        input.fire |= arcadeFireFinger_.has_value();
        input.left |= arcadeTouchDirection_ < 0;
        input.right |= arcadeTouchDirection_ > 0;
        while (arcadeTicks_ >= 1) {
            arcadeGame_->step(input);
            arcadeTicks_ -= 1;
        }
    } else if (mode_ == Mode::UnoGame) {
        if (!unoTableActive() && dt > 0.0f && !unoMatch_.empty() && !uno().isGameOver()) unoMatchElapsedSec_ += dt;
        updateUnoAnimation(dt);
        if (uno().isGameOver()) unoExitOpen_ = false;
    } else if (mode_ == Mode::PokerGame) {
        pokerObjects_.updateView(*this,dt);
    } else if (mode_ == Mode::KartGame) {
        if (dt > 0.0f && !kartMatch_.empty() && kartUi_.screen() != kart::KartScreen::MainMenu &&
            !kartUi_.isPaused() && !kartUi_.engine().isCupComplete()) {
            kartMatchElapsedSec_ += dt;
        }
        kartUi_.update(dt);
        KartStyle updatedStyle;
        if (kartUi_.consumeStyleChanged(updatedStyle)) {
            map_.kartStyle() = updatedStyle;
            saveProfile();
        }
        awardKartVictoryIfNeeded();
    } else if (mode_ == Mode::TcgGame) {
        if (tcgUi_.isPracticeMatch() && !tcgMatch_.empty()) {
            tcgMatch_.clear();
            tcgMatchElapsedSec_ = 0.0f;
        } else if (dt > 0.0f && !tcgMatch_.empty() && tcgUi_.engine().isActive() &&
                   !tcgUi_.isDuelPaused() && !tcgUi_.engine().isGameOver()) {
            tcgMatchElapsedSec_ += dt;
        }
        tcgUi_.update(dt);
        if (tcgUi_.consumeSecondaryDirty()) secondaryDirty_ = true;
        syncTcgState();
    }
}

bool LoftScreen::handleInput(const ui::NavInput& nav) {
    if (gifts_.hasOverlay()) {
        gifts_.handleOverlayInput(*this, nav);
        return false;
    }
    if (pokerObjects_.hasOverlay()) {
        pokerObjects_.handleOverlayInput(*this, nav);
        return false;
    }
    if (roomInput(nav)) return false;
    if (loftGuestMap_ && mode_ == Mode::Explore) {
        handleGuestRoomInput(nav);
        return false;
    }
    if (waitingForAccount_) {
        if (nav.back || nav.esc) {
            wantsClose_ = true;
            return true;
        }
        return false;
    }
    const uint64_t effectiveNow = nav.nowMs > 0 ? nav.nowMs : lastUpdateMs_;

    // Advance frame timers when handleInput arrives with a newer timestamp
    if (nav.nowMs > 0 && nav.nowMs > lastUpdateMs_) {
        update(nav.nowMs);
    }

    if (nav.up || nav.down || nav.left || nav.right || nav.accept || nav.back ||
        nav.square || nav.triangle || nav.l1 || nav.r1 || nav.l2 || nav.r2 ||
        nav.options || nav.esc) {
        secondaryDirty_ = true;
        unoPointer_ = false;
    }

    if (confirmExitOpen_) {
        if (nav.left || nav.up) {
            confirmExitFocusBtn_ = 0;
        } else if (nav.right || nav.down) {
            confirmExitFocusBtn_ = 1;
        } else if (nav.back || nav.esc) {
            confirmExitOpen_ = false;
        } else if (nav.accept) {
            if (confirmExitFocusBtn_ == 1) {
                confirmExitOpen_ = false;
                saveProfile();
                wantsClose_ = true;
                return true;
            }
            confirmExitOpen_ = false;
        }
        return false;
    }

    // Global Ready Check modal intercepts input from anywhere in the Loft!
    if (mode_ != Mode::TcgGame && tcgUi_.isOnlineReadyCheckOpen()) {
        tcgUi_.handleInput(nav);
        if (tcgUi_.screen() == tcg::TcgScreen::DuelArena) {
            mode_ = Mode::TcgGame;
        }
        return false;
    }

    switch (mode_) {
        case Mode::ArcadeGame:
            if (nav.back || nav.esc || nav.options) {
                setMode(Mode::Explore);
                break;
            }
            arcadeInput_ = {nav.left || nav.leftHeld || nav.stickX < -0.25f,
                            nav.right || nav.rightHeld || nav.stickX > 0.25f,
                            nav.accept || nav.acceptHeld || nav.r2Analog > 0.2f};
            if (nav.accept) arcadeAccept();
            break;
        case Mode::Explore: {
            ui::NavInput movement = nav;
            if (touchMoveFinger_ && hasLoftVirtualPad()) {
                movement.stickX = touchMoveX_;
                movement.stickY = touchMoveY_;
            } else {
                touchMoveFinger_.reset();
            }
            if (handleRoomTvInput(movement)) break;
            const bool hasMove = roomTvMovement(movement);
            if (hasMove) {
                float moveDt = 1.0f / 60.0f;
                if (nav.nowMs > 0) {
                    if (lastMoveMs_ > 0) {
                        moveDt = (nav.nowMs > lastMoveMs_)
                                     ? std::min(0.05f, static_cast<float>(nav.nowMs - lastMoveMs_) / 1000.0f)
                                     : 0.0f;
                    }
                    lastMoveMs_ = nav.nowMs;
                }
                if (moveDt > 0.0f) {
                    avatar_.update(moveDt, movement, map_);
                }
            } else {
                lastMoveMs_ = 0;
            }

            if (nav.options || nav.esc) {
                setMode(Mode::StartMenu);
                break;
            }
            if (nav.accept) {
                interactNearest();
                break;
            }
            if (nav.square && pokerObjects_.seatedAtPokerTable(*this)) {
                pokerObjects_.openWalletModal(*this);
                break;
            }
            break;
        }

        case Mode::StartMenu: {
            if (dualScreen_) {
                const int row = startMenuIdx_ / 3;
                const int col = startMenuIdx_ % 3;
                if (nav.down) {
                    startMenuIdx_ = row == 3 ? LoftInventory : row == 2 ? LoftExit : startMenuIdx_ + 3;
                } else if (nav.up) {
                    startMenuIdx_ = row == 0 ? LoftExit : row == 3 ? LoftFeedback : startMenuIdx_ - 3;
                } else if (row < 3 && nav.left) {
                    startMenuIdx_ = row * 3 + (col + 2) % 3;
                } else if (row < 3 && nav.right) {
                    startMenuIdx_ = row * 3 + (col + 1) % 3;
                }
            } else {
                if (nav.up) startMenuIdx_ = (startMenuIdx_ + LoftMenuCount - 1) % LoftMenuCount;
                else if (nav.down) startMenuIdx_ = (startMenuIdx_ + 1) % LoftMenuCount;
            }
            if (nav.back || nav.options) {
                setMode(Mode::Explore);
            } else if (nav.accept) {
                return activateLoftMenuItem(startMenuIdx_);
            }
            break;
        }

        case Mode::Inventory: {
            if (confirmSellOpen_) {
                const int refund = inventoryRefund(confirmSellKey_);
                if (map_.inventoryCount(confirmSellKey_) <= 0 || refund <= 0) {
                    confirmSellOpen_ = false;
                    confirmSellKey_.clear();
                    confirmSellFocusBtn_ = 0;
                    break;
                }
                if (nav.left || nav.up) {
                    confirmSellFocusBtn_ = 0;
                } else if (nav.right || nav.down) {
                    confirmSellFocusBtn_ = 1;
                } else if (nav.back) {
                    confirmSellOpen_ = false;
                    confirmSellKey_.clear();
                    confirmSellFocusBtn_ = 0;
                } else if (nav.accept) {
                    if (confirmSellFocusBtn_ == 1) {
                        int earned = 0;
                        if (onlineAccount_) earned = sellOnlineItem("furn", confirmSellKey_);
                        else map_.sellInventoryItem(confirmSellKey_, earned);
                        if (earned > 0) {
                            std::string catId;
                            ui::Color c1 = 0, c2 = 0;
                            decodeFurnitureVariantKey(confirmSellKey_, catId, c1, c2);
                            const FurnitureSpec* spec = findFurnitureSpec(catId);
                            if (onlineAccount_ || saveProfile())
                                showToast(std::string(loftText("Vendido: ")) + (spec ? loftText(spec->name) : catId) + " (+" + formatIntDots(earned) + " Gold)");
                        }
                    }
                    confirmSellOpen_ = false;
                    confirmSellKey_.clear();
                    confirmSellFocusBtn_ = 0;
                    auto remInv = collectInventoryItems(map_);
                    invFocusIdx_ = remInv.empty()
                                       ? 0
                                       : std::clamp(invFocusIdx_, 0, static_cast<int>(remInv.size()) - 1);
                }
                break;
            }

            auto inv = collectInventoryItems(map_);
            if (inv.empty()) {
                invFocusIdx_ = 0;
            } else {
                invFocusIdx_ = std::clamp(invFocusIdx_, 0, static_cast<int>(inv.size()) - 1);
            }

            // Analog stick / WASD moves the avatar freely around the room while Inventory is open
            // (both when browsing/collecting AND while carrying furniture)
            const bool hasStick = std::abs(nav.stickX) > 0.05f || std::abs(nav.stickY) > 0.05f ||
                                  std::abs(nav.rawLX) >= 0.25f || std::abs(nav.rawLY) >= 0.25f;
            if (hasStick) {
                float moveDt = 1.0f / 60.0f;
                if (nav.nowMs > 0) {
                    if (lastMoveMs_ > 0) {
                        moveDt = (nav.nowMs > lastMoveMs_)
                                     ? std::min(0.05f, static_cast<float>(nav.nowMs - lastMoveMs_) / 1000.0f)
                                     : 0.0f;
                    }
                    lastMoveMs_ = nav.nowMs;
                }
                if (moveDt > 0.0f) {
                    ui::NavInput walkNav = nav;
                    walkNav.up = false;
                    walkNav.down = false;
                    walkNav.left = false;
                    walkNav.right = false;
                    auto& avatar = loftGuestMap_ ? loftGuestAvatar_ : avatar_;
                    const auto& room = loftGuestMap_ ? *loftGuestMap_ : map_;
                    avatar.update(moveDt, walkNav, room);
                }
            } else {
                lastMoveMs_ = 0;
            }

            if (!carryingActive_) {
                // Only use D-pad/keyboard arrows for list scroll (prevent analog stick walk from scrolling list)
                const bool stickYIdle = std::abs(nav.stickY) < 0.45f && std::abs(nav.rawLY) < 0.45f;
                if (stickYIdle && nav.up && !inv.empty()) {
                    invFocusIdx_ = (invFocusIdx_ > 0) ? invFocusIdx_ - 1 : static_cast<int>(inv.size()) - 1;
                } else if (stickYIdle && nav.down && !inv.empty()) {
                    invFocusIdx_ = (invFocusIdx_ + 1) % static_cast<int>(inv.size());
                } else if (nav.triangle) {
                    pickupNearestInInventoryMode();
                } else if (nav.square && !inv.empty()) {
                    const std::string& key = inv[static_cast<size_t>(invFocusIdx_)].first;
                    if (map_.sellRefundForInventoryKey(key) <= 0) {
                        showToast(loftText("Este item gratuito nao pode ser vendido."));
                    } else {
                        confirmSellOpen_ = true;
                        confirmSellKey_ = key;
                        confirmSellFocusBtn_ = 0; // Safe default: Cancelar
                    }
                } else if (nav.accept && !inv.empty()) {
                    const std::string pickedKey = inv[static_cast<size_t>(invFocusIdx_)].first;
                    std::string pickedCatId;
                    ui::Color dummyP = 0, dummyS = 0;
                    int dummyUses = -1;
                    decodeFurnitureVariantKey(pickedKey, pickedCatId, dummyP, dummyS, &dummyUses);
                    if (pickedCatId == "tcg_booster_pack") {
                        useInventoryBoosterPack();
                        break;
                    }
                    const FurnitureSpec* pickedSpec = findFurnitureSpec(pickedCatId);
                    if (loftGuestMap_ && (!pickedSpec || !pickedSpec->consumable.enabled)) {
                        showToast(loftText("No quarto de um amigo você só pode posicionar comidas e bebidas."));
                        break;
                    }
                    carryingInventoryKey_ = pickedKey;
                    decodeFurnitureVariantKey(carryingInventoryKey_, carryingCatalogId_,
                                              carryingPrimaryColor_, carryingSecondaryColor_,
                                              &carryingUsesLeft_);
                    carryingActive_ = true;
                    carryingRot_ = isChairId(carryingCatalogId_) ? 2 : 0;

                    auto [px, py] = (loftGuestMap_ ? loftGuestAvatar_ : avatar_).interactionProbePoint();
                    const FurnitureSpec* spec = findFurnitureSpec(carryingCatalogId_);
                    int tx = std::clamp(static_cast<int>(std::floor(px / static_cast<float>(kTileSize))), 1, kMapWidth - 2);
                    int ty = std::clamp(static_cast<int>(std::floor(py / static_cast<float>(kTileSize))), 1, kMapHeight - 2);
                    if (spec) {
                        if (spec->placement == PlacementType::Window) {
                            ty = 1;
                        } else if (spec->placement == PlacementType::Tall || isLampId(carryingCatalogId_)) {
                            ty = std::max(2, ty);
                        } else {
                            ty = std::max(3, ty);
                        }
                    }
                    carryingTx_ = tx;
                    carryingTy_ = ty;
                    if (isChairId(carryingCatalogId_)) {
                        const auto adj = map_.findAdjacentRoundTableSide(
                            (static_cast<float>(carryingTx_) + 0.5f) * static_cast<float>(kTileSize),
                            (static_cast<float>(carryingTy_) + 0.6f) * static_cast<float>(kTileSize));
                        if (!adj.tableUid.empty()) {
                            carryingRot_ = static_cast<int>(adj.faceTable);
                        }
                    }
                } else if (nav.back) {
                    saveProfile();
                    setMode(Mode::Explore);
                }
            } else {
                const FurnitureSpec* spec = findFurnitureSpec(carryingCatalogId_);
                auto computeCarryBounds = [&](int rot, int& outMinTy, int& outMaxTy, int& outMaxTx) {
                    computeCarryBoundsFor(carryingCatalogId_, rot, outMinTy, outMaxTy, outMaxTx);
                };
                int minTy = 3, maxTy = 11, maxTx = 23;
                computeCarryBounds(carryingRot_, minTy, maxTy, maxTx);

                const int prevTx = carryingTx_;
                const int prevTy = carryingTy_;
                // Only move furniture with D-pad/arrows so the Left Analog Stick moves ONLY the avatar
                const bool stickXIdle = std::abs(nav.stickX) < 0.45f && std::abs(nav.rawLX) < 0.45f;
                const bool stickYIdle = std::abs(nav.stickY) < 0.45f && std::abs(nav.rawLY) < 0.45f;
                if (stickXIdle && nav.left)  carryingTx_ = std::max(1, carryingTx_ - 1);
                if (stickXIdle && nav.right) carryingTx_ = std::min(maxTx, carryingTx_ + 1);
                if (stickYIdle && nav.up)    carryingTy_ = std::max(minTy, carryingTy_ - 1);
                if (stickYIdle && nav.down)  carryingTy_ = std::min(maxTy, carryingTy_ + 1);
                if ((carryingTx_ != prevTx || carryingTy_ != prevTy) && isChairId(carryingCatalogId_)) {
                    const auto adj = map_.findAdjacentRoundTableSide(
                        (static_cast<float>(carryingTx_) + 0.5f) * static_cast<float>(kTileSize),
                        (static_cast<float>(carryingTy_) + 0.6f) * static_cast<float>(kTileSize));
                    if (!adj.tableUid.empty()) {
                        carryingRot_ = static_cast<int>(adj.faceTable);
                    }
                }

                if (nav.r1 || nav.square) {
                    if (spec && spec->rotatable) {
                        const int rotStates = itemRotationStates(carryingCatalogId_);
                        carryingRot_ = (carryingRot_ + 1) % rotStates;
                        computeCarryBounds(carryingRot_, minTy, maxTy, maxTx);
                        carryingTx_ = std::clamp(carryingTx_, 1, maxTx);
                        carryingTy_ = std::clamp(carryingTy_, minTy, maxTy);
                        if (isCardGameId(carryingCatalogId_)) {
                            showToast(std::string("Modo: ") + cardGameModeLabel(carryingCatalogId_, carryingRot_));
                        }
                    } else {
                        showToast(loftText("Este movel nao gira."));
                    }
                } else if (nav.l1) {
                    if (spec && spec->rotatable) {
                        const int rotStates = itemRotationStates(carryingCatalogId_);
                        carryingRot_ = (carryingRot_ + rotStates - 1) % rotStates;
                        computeCarryBounds(carryingRot_, minTy, maxTy, maxTx);
                        carryingTx_ = std::clamp(carryingTx_, 1, maxTx);
                        carryingTy_ = std::clamp(carryingTy_, minTy, maxTy);
                        if (isCardGameId(carryingCatalogId_)) {
                            showToast(std::string("Modo: ") + cardGameModeLabel(carryingCatalogId_, carryingRot_));
                        }
                    } else {
                        showToast(loftText("Este movel nao gira."));
                    }
                } else if (nav.accept) {
                    if (loftGuestMap_) {
                        if (!spec || !spec->consumable.enabled) {
                            showToast(loftText("No quarto de um amigo você só pode posicionar comidas e bebidas."));
                            break;
                        }
                        const int effectiveUses = (carryingUsesLeft_ >= 0) ? carryingUsesLeft_ : spec->consumable.maxUses;
                        if (!loftGuestMap_->canPlaceItem(carryingCatalogId_, carryingTx_, carryingTy_, carryingRot_,
                                                         loftGuestAvatar_.x(), loftGuestAvatar_.y()).ok) {
                            showToast(loftText("Espaco ocupado ou invalido!"));
                            break;
                        }
                        if (onlineAccount_ && onlineWriter) {
                            auto body = json::Value::object();
                            body.set("item", carryingInventoryKey_);
                            auto req = json::Value::object();
                            req.set("giftConsumable", std::move(body));
                            const json::Value reply = onlineWriter(std::move(req));
                            if (!reply["ok"].asBool()) {
                                showToast(loftText("Nao foi possivel transferir o item para o quarto do amigo."));
                                break;
                            }
                            if (reply["snapshot"].isObject()) {
                                applyOnlineSnapshot(reply["snapshot"]);
                            }
                        } else {
                            map_.addInventory(carryingInventoryKey_, -1);
                        }
                        if (loftGuestMap_->placeGuestConsumable(carryingCatalogId_, carryingTx_, carryingTy_,
                                                                carryingRot_, carryingPrimaryColor_,
                                                                carryingSecondaryColor_, effectiveUses,
                                                                loftGuestAvatar_.x(), loftGuestAvatar_.y())) {
                            auto gp = json::Value::object();
                            gp.set("seq", ++guestPlaceSeq_);
                            gp.set("cat", carryingCatalogId_);
                            gp.set("tx", carryingTx_);
                            gp.set("ty", carryingTy_);
                            gp.set("rot", carryingRot_);
                            gp.set("p", static_cast<int64_t>(carryingPrimaryColor_));
                            gp.set("s", static_cast<int64_t>(carryingSecondaryColor_));
                            gp.set("uses", effectiveUses);
                            pendingGuestPlace_ = std::move(gp);
                            const std::string placedName = loftText(spec->name);
                            carryingActive_ = false;
                            carryingInventoryKey_.clear();
                            carryingCatalogId_.clear();
                            carryingPrimaryColor_ = 0;
                            carryingSecondaryColor_ = 0;
                            carryingUsesLeft_ = -1;
                            if (!onlineAccount_) saveProfile();
                            showToast(std::string(loftText("Posicionado: ")) + placedName);
                        } else {
                            showToast(loftText("Espaco ocupado ou invalido!"));
                        }
                        break;
                    }
                    if (map_.placeFromInventory(carryingInventoryKey_, carryingTx_, carryingTy_, carryingRot_,
                                                avatar_.x(), avatar_.y())) {
                        const std::string placedName = spec ? loftText(spec->name) : carryingCatalogId_;
                        carryingActive_ = false;
                        carryingInventoryKey_.clear();
                        carryingCatalogId_.clear();
                        carryingPrimaryColor_ = 0;
                        carryingSecondaryColor_ = 0;
                        carryingUsesLeft_ = -1;
                        if (onlineAccount_) {
                            queueAsyncLayoutSave();
                            showToast(std::string(loftText("Posicionado: ")) + placedName);
                        } else if (saveProfile()) {
                            showToast(std::string(loftText("Posicionado: ")) + placedName);
                        }
                    } else {
                        showToast(loftText("Espaco ocupado ou invalido!"));
                    }
                } else if (nav.back) {
                    carryingActive_ = false;
                    carryingInventoryKey_.clear();
                    carryingCatalogId_.clear();
                    carryingPrimaryColor_ = 0;
                    carryingSecondaryColor_ = 0;
                    carryingUsesLeft_ = -1;
                    showToast(loftText("Item mantido no inventario."));
                }
            }
            break;
        }

        case Mode::Design: {
            auto openHslForSlot = [&](int slot) {
                if (ui::Color* colPtr = designColorPtrForSlot(draftRoomStyle_, slot)) {
                    colorPickerOpen_ = true;
                    colorPickerTargetSec_ = slot;
                    colorPickerRow_ = 0;
                    colorPickerBackup_ = *colPtr;
                    rgbToHsl(*colPtr, colorPickerH_, colorPickerS_, colorPickerL_);
                }
            };

            auto applyFocusedCell = [&]() {
                if (designSectionIdx_ < 0 || designSectionIdx_ >= kDesignCategoryRowCount) return;
                const auto& def = kDesignRows[static_cast<size_t>(designSectionIdx_)];
                const auto& opts = designOptionsForKind(def.kind);
                const int nOpts = static_cast<int>(opts.size());
                const int count = designItemCountForRow(designSectionIdx_);
                designColIdx_ = std::clamp(designColIdx_, 0, std::max(0, count - 1));
                if (designColIdx_ < nOpts) {
                    if (std::string* field = designStyleFieldForKind(draftRoomStyle_, def.kind)) {
                        *field = opts[static_cast<size_t>(designColIdx_)].id;
                    }
                } else {
                    const int swIdx = designColIdx_ - nOpts;
                    if (swIdx >= 0 && swIdx < 16) {
                        if (ui::Color* cp = designColorPtrForSlot(draftRoomStyle_, def.colorSlot)) {
                            *cp = kRichPalette[static_cast<size_t>(swIdx)].color;
                        }
                    }
                }
            };

            if (colorPickerOpen_) {
                if (nav.up) {
                    colorPickerRow_ = (colorPickerRow_ + 3) % 4;
                } else if (nav.down) {
                    colorPickerRow_ = (colorPickerRow_ + 1) % 4;
                } else if (nav.left || nav.right) {
                    const float dir = nav.right ? 1.0f : -1.0f;
                    if (colorPickerRow_ == 0) {
                        colorPickerH_ = std::fmod(colorPickerH_ + dir * 6.0f + 360.0f, 360.0f);
                    } else if (colorPickerRow_ == 1) {
                        colorPickerS_ = std::clamp(colorPickerS_ + dir * 5.0f, 0.0f, 100.0f);
                    } else if (colorPickerRow_ == 2) {
                        colorPickerL_ = std::clamp(colorPickerL_ + dir * 4.0f, 10.0f, 95.0f);
                    }
                } else if (nav.accept) {
                    if (ui::Color* dst = designColorPtrForSlot(draftRoomStyle_, colorPickerTargetSec_)) {
                        *dst = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
                    }
                    colorPickerOpen_ = false;
                } else if (nav.back) {
                    if (ui::Color* dst = designColorPtrForSlot(draftRoomStyle_, colorPickerTargetSec_)) {
                        *dst = colorPickerBackup_;
                    }
                    colorPickerOpen_ = false;
                }
                break;
            }

            if (nav.up || nav.down) {
                const int delta = nav.down ? 1 : -1;
                bool preferColor = false;
                if (designSectionIdx_ >= 0 && designSectionIdx_ < kDesignCategoryRowCount) {
                    const auto& def = kDesignRows[static_cast<size_t>(designSectionIdx_)];
                    const int nOpts = static_cast<int>(designOptionsForKind(def.kind).size());
                    preferColor = designColIdx_ >= nOpts;
                    if (preferColor) {
                        const int next = verticalPaletteCell(designColIdx_ - nOpts,
                                                             static_cast<int>(kRichPalette.size()),
                                                             kColorSwatchColumns, delta);
                        if (next >= 0) {
                            designColIdx_ = nOpts + next;
                            break;
                        }
                    }
                }
                designSectionIdx_ = (designSectionIdx_ + delta + kDesignTotalRowCount) % kDesignTotalRowCount;
                designColIdx_ = designEquippedColForRow(draftRoomStyle_, designSectionIdx_, preferColor);
            } else if (nav.left || nav.right) {
                if (designSectionIdx_ >= 0 && designSectionIdx_ < kDesignCategoryRowCount) {
                    const int count = designItemCountForRow(designSectionIdx_);
                    const int delta = nav.right ? 1 : -1;
                    designColIdx_ = ((designColIdx_ + delta) % count + count) % count;
                }
            } else if (nav.square) {
                if (designSectionIdx_ >= 0 && designSectionIdx_ < kDesignCategoryRowCount) {
                    openHslForSlot(kDesignRows[static_cast<size_t>(designSectionIdx_)].colorSlot);
                }
            } else if (nav.options) {
                commitDesignOrOpenCart();
            } else if (nav.accept) {
                if (designSectionIdx_ == kDesignSaveRowIdx) {
                    commitDesignOrOpenCart();
                } else {
                    const auto& def = kDesignRows[static_cast<size_t>(designSectionIdx_)];
                    const int nOpts = static_cast<int>(designOptionsForKind(def.kind).size());
                    if (designColIdx_ == nOpts + 16) {
                        openHslForSlot(def.colorSlot);
                    } else {
                        applyFocusedCell();
                    }
                }
            } else if (nav.back) {
                cancelDesignMode();
            }
            break;
        }

        case Mode::Shop: {
            auto items = filterShopItems(shopTab_, onlineAccount_, std::as_const(lastSnapshot_)["shopHiddenItems"]);
            const int count = static_cast<int>(items.size());
            if (count > 0) {
                shopItemIdx_ = std::clamp(shopItemIdx_, 0, count - 1);
            } else {
                shopItemIdx_ = 0;
            }
            const ui::Rect box = shopModalRect(modalCanvasW(), modalCanvasH());
            const int cols = shopGridCols(box);
            const int totalRows = (count > 0) ? ((count + cols - 1) / cols) : 0;
            const int curRow = (count > 0) ? (shopItemIdx_ / cols) : 0;
            const int curCol = (count > 0) ? (shopItemIdx_ % cols) : 0;

            if (nav.l1) {
                setShopTab((shopTab_ + kShopTabCount - 1) % kShopTabCount);
            } else if (nav.r1) {
                setShopTab((shopTab_ + 1) % kShopTabCount);
            } else if (nav.left && count > 0) {
                shopItemIdx_ = (shopItemIdx_ > 0) ? (shopItemIdx_ - 1) : (count - 1);
            } else if (nav.right && count > 0) {
                shopItemIdx_ = (shopItemIdx_ + 1) % count;
            } else if (nav.up && count > 0) {
                shopItemIdx_ = (curRow > 0)
                                   ? ((curRow - 1) * cols + curCol)
                                   : std::min(count - 1, (totalRows - 1) * cols + curCol);
            } else if (nav.down && count > 0) {
                shopItemIdx_ = (curRow + 1 < totalRows)
                                   ? std::min(count - 1, (curRow + 1) * cols + curCol)
                                   : std::min(count - 1, curCol);
            } else if (nav.accept && count > 0) {
                previewKind_ = "furn";
                previewItemId_ = items[static_cast<size_t>(shopItemIdx_)]->id;
                previewFromDesign_ = false;
                previewPrimaryColor_ = 0;
                previewSecondaryColor_ = 0;
                previewColorRow_ = 0;
                previewColorCol_ = 0;
                previewRot_ = (isSofaId(previewItemId_) || isChairId(previewItemId_)) ? 2 : 0;
                colorPickerOpen_ = false;
                mode_ = Mode::ShopPreview;
            } else if (nav.back) {
                setMode(Mode::Explore);
            }
            break;
        }

        case Mode::ShopPreview: {
            const FurnitureSpec* fSpec = (previewKind_ == "furn") ? findFurnitureSpec(previewItemId_) : nullptr;
            const int channels = fSpec ? fSpec->colorChannels : 0;
            const bool canSpin = fSpec && (isSofaId(fSpec->id) || isChairId(fSpec->id) || isRugId(fSpec->id));
            const auto& itemPalette = fSpec ? furniturePresetPaletteForItem(fSpec->id) : outfitPresetPalette();

            auto previewChannelPtr = [&](int ch) -> ui::Color* {
                if (ch == 0) return &previewPrimaryColor_;
                if (ch == 1) return &previewSecondaryColor_;
                return nullptr;
            };

            auto openShopHsl = [&](int ch) {
                if (!fSpec || ch < 0 || ch >= channels) return;
                ui::Color* colPtr = previewChannelPtr(ch);
                if (!colPtr) return;
                colorPickerOpen_ = true;
                colorPickerTargetSec_ = 10 + ch;
                colorPickerRow_ = 0;
                colorPickerBackup_ = *colPtr;
                const ui::Color seedCol = (*colPtr != 0) ? *colPtr
                                        : ((ch == 0 && fSpec->defaultColor1 != 0) ? fSpec->defaultColor1
                                           : ((ch == 1 && fSpec->defaultColor2 != 0) ? fSpec->defaultColor2
                                              : ui::rgba(56, 189, 248)));
                rgbToHsl(seedCol, colorPickerH_, colorPickerS_, colorPickerL_);
                *colPtr = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
            };

            auto doShopBuy = [&]() {
                std::string name = previewItemId_;
                Currency cur = Currency::Gold;
                int price = 0;
                bool valid = false;
                ui::Color buyC1 = 0;
                ui::Color buyC2 = 0;

                if (previewKind_ == "furn" && fSpec) {
                    name = loftText(fSpec->name);
                    cur = fSpec->currency;
                    buyC1 = (channels >= 1) ? previewPrimaryColor_ : 0;
                    buyC2 = (channels >= 2) ? previewSecondaryColor_ : 0;
                    price = furnitureCustomColorPrice(*fSpec, buyC1, buyC2, shopBasePrice(*fSpec));
                    if (buyC1 != 0 || buyC2 != 0) {
                        std::string tag;
                        if (buyC1 != 0) {
                            std::string pn;
                            tag += isStandardFurniturePresetColor(fSpec->id, buyC1, &pn) ? pn : formatRgbHexKey(buyC1);
                        }
                        if (buyC2 != 0) {
                            if (!tag.empty()) tag += " + ";
                            std::string pn2;
                            tag += isStandardFurniturePresetColor(fSpec->id, buyC2, &pn2) ? pn2 : formatRgbHexKey(buyC2);
                        }
                        name += " (" + tag + ")";
                    }
                    valid = true;
                } else if (previewKind_ != "furn") {
                    if (const SurfaceOptionSpec* ss = findSurfaceOption(previewKind_, previewItemId_)) {
                        name = loftText(ss->name);
                        cur = ss->currency;
                        price = ss->price;
                        valid = true;
                    }
                }

                if (valid) {
                    std::vector<CartEntry> single = {{previewKind_, previewItemId_, name, cur, price, 1, buyC1, buyC2}};
                    if (checkout(single)) {
                        if (previewFromDesign_) {
                            previewFromDesign_ = false;
                            if (map_.unownedInRoomStyle(draftRoomStyle_).empty()) {
                                map_.roomStyle() = draftRoomStyle_;
                                savedRoomStyle_ = draftRoomStyle_;
                                if (saveProfile())
                                    showToast(loftText("Comprado e design do Loft salvo!"));
                                setMode(Mode::Explore);
                            } else {
                                if (saveProfile())
                                    showToast(std::string(loftText("Desbloqueado: ")) + name);
                                mode_ = Mode::Design;
                            }
                        } else {
                            if (saveProfile())
                                showToast(std::string(loftText("Comprado: ")) + name + " (+1 no inventario)");
                            mode_ = Mode::Shop;
                        }
                    } else {
                        showToast(onlineAccount_ ? loftText("Compra não confirmada pelo servidor.") : loftText("Gold insuficiente!"));
                    }
                }
            };

            if (canSpin && nav.l1) {
                previewRot_ = (previewRot_ + 3) % 4;
                break;
            }
            if (canSpin && nav.r1) {
                previewRot_ = (previewRot_ + 1) % 4;
                break;
            }

            // Inline Free HSL Color Picker inside ShopPreview
            if (colorPickerOpen_) {
                const int ch = std::clamp(colorPickerTargetSec_ - 10, 0, 1);
                ui::Color* colPtr = previewChannelPtr(ch);
                if (nav.up) {
                    colorPickerRow_ = (colorPickerRow_ + 3) % 4;
                } else if (nav.down) {
                    colorPickerRow_ = (colorPickerRow_ + 1) % 4;
                } else if ((nav.left || nav.right) && colorPickerRow_ < 3 && colPtr) {
                    const float dir = nav.right ? 1.0f : -1.0f;
                    if (colorPickerRow_ == 0) {
                        colorPickerH_ = std::fmod(colorPickerH_ + dir * 10.0f + 360.0f, 360.0f);
                    } else if (colorPickerRow_ == 1) {
                        colorPickerS_ = std::clamp(colorPickerS_ + dir * 5.0f, 0.0f, 100.0f);
                    } else {
                        colorPickerL_ = std::clamp(colorPickerL_ + dir * 4.0f, 12.0f, 92.0f);
                    }
                    *colPtr = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
                } else if (nav.accept) {
                    colorPickerOpen_ = false;
                } else if (nav.back) {
                    if (colPtr) *colPtr = colorPickerBackup_;
                    colorPickerOpen_ = false;
                }
                break;
            }

            if (nav.back) {
                if (previewFromDesign_) {
                    previewFromDesign_ = false;
                    mode_ = Mode::Design;
                } else {
                    mode_ = Mode::Shop;
                }
            } else if (channels > 0) {
                const int maxRow = channels; // 0..channels-1 = color swatch rows, channels = Buy button
                previewColorRow_ = std::clamp(previewColorRow_, 0, maxRow);
                previewColorCol_ = std::clamp(previewColorCol_, 0, 17);

                auto syncColForRow = [&](int row) {
                    if (row < 0 || row >= channels) return;
                    const ui::Color c = (row == 0) ? previewPrimaryColor_ : previewSecondaryColor_;
                    if (c == 0) {
                        previewColorCol_ = 0;
                        return;
                    }
                    for (int k = 0; k < 16; ++k) {
                        if ((c & 0x00FFFFFFu) == (itemPalette[static_cast<size_t>(k)].color & 0x00FFFFFFu)) {
                            previewColorCol_ = k + 1;
                            return;
                        }
                    }
                    previewColorCol_ = 17;
                };

                if (nav.up) {
                    previewColorRow_ = (previewColorRow_ > 0) ? previewColorRow_ - 1 : maxRow;
                    syncColForRow(previewColorRow_);
                } else if (nav.down) {
                    previewColorRow_ = (previewColorRow_ < maxRow) ? previewColorRow_ + 1 : 0;
                    syncColForRow(previewColorRow_);
                } else if ((nav.left || nav.right) && previewColorRow_ < channels) {
                    previewColorCol_ = (previewColorCol_ + (nav.right ? 1 : 17)) % 18;
                    if (previewColorCol_ < 17) {
                        if (ui::Color* cp = previewChannelPtr(previewColorRow_)) {
                            *cp = (previewColorCol_ == 0)
                                      ? 0u
                                      : itemPalette[static_cast<size_t>(previewColorCol_ - 1)].color;
                        }
                    }
                } else if (nav.square && previewColorRow_ < channels) {
                    openShopHsl(previewColorRow_);
                } else if (nav.options) {
                    doShopBuy();
                } else if (nav.accept) {
                    if (previewColorRow_ < channels) {
                        if (previewColorCol_ == 17) {
                            openShopHsl(previewColorRow_);
                        } else {
                            if (ui::Color* cp = previewChannelPtr(previewColorRow_)) {
                                *cp = (previewColorCol_ == 0)
                                          ? 0u
                                          : itemPalette[static_cast<size_t>(previewColorCol_ - 1)].color;
                            }
                            previewColorRow_ = std::min(maxRow, previewColorRow_ + 1);
                        }
                    } else {
                        doShopBuy();
                    }
                }
            } else if (nav.accept) {
                doShopBuy();
            }
            break;
        }

        case Mode::AvatarEditor: {
            ScopedAvatarVis avVisScope(map_, onlineAccount_, std::as_const(lastSnapshot_)["avatarHiddenItems"]);
            if (avatarSectionIdx_ < kAvatarGalleryRowCount && avatarOptionCountForRow(avatarSectionIdx_) == 0) {
                avatarSectionIdx_ = 0;
                avatarColIdx_ = 0;
            }
            auto openHslForSlot = [&](int slot) {
                if (ui::Color* colPtr = avatarColorPtrForSlot(draftAvatarCfg_, slot)) {
                    colorPickerOpen_ = true;
                    colorPickerTargetSec_ = slot;
                    colorPickerRow_ = 0;
                    colorPickerBackup_ = *colPtr;
                    rgbToHsl(*colPtr, colorPickerH_, colorPickerS_, colorPickerL_);
                }
            };

            auto applyFocusedCell = [&]() {
                if (avatarSectionIdx_ < 0 || avatarSectionIdx_ >= kAvatarTotalRowCount) return;
                const auto& def = kAvatarRows[static_cast<size_t>(avatarSectionIdx_)];
                if (def.kind == AvatarRowKind::CategoryWithColor || def.kind == AvatarRowKind::CategoryOnly) {
                    auto opts = avatarOptionsForCategory(def.category);
                    const int nOpts = static_cast<int>(opts.size());
                    const int count = avatarItemCountForRow(avatarSectionIdx_);
                    avatarColIdx_ = std::clamp(avatarColIdx_, 0, std::max(0, count - 1));
                    if (avatarColIdx_ < nOpts) {
                        const std::string& chosenId = opts[static_cast<size_t>(avatarColIdx_)]->id;
                        if (std::string* field = avatarStyleFieldForCategory(draftAvatarCfg_, def.category)) {
                            *field = chosenId;
                            if (std::string_view(def.category) == "costume" && isFullCostumeOutfit(chosenId)) {
                                if (!map_.isOutfitColorUnlocked(chosenId, draftAvatarCfg_.outfitColor)) {
                                    const ui::Color santaRed = ui::rgba(220, 38, 38);
                                    if (map_.isOutfitColorUnlocked(chosenId, santaRed)) {
                                        draftAvatarCfg_.outfitColor = santaRed;
                                    } else {
                                        ui::Color pick = santaRed;
                                        for (const auto& sw : outfitPresetPalette()) {
                                            if (map_.isOutfitColorUnlocked(chosenId, sw.color)) {
                                                pick = sw.color;
                                                break;
                                            }
                                        }
                                        draftAvatarCfg_.outfitColor = pick;
                                    }
                                }
                            }
                        }
                    } else if (def.kind == AvatarRowKind::CategoryWithColor) {
                        const int swIdx = avatarColIdx_ - nOpts;
                        if (swIdx >= 0 && swIdx < 16) {
                            if (std::string_view(def.category) == "costume" &&
                                !isFullCostumeOutfit(draftAvatarCfg_.outfitStyle) && !opts.empty()) {
                                draftAvatarCfg_.outfitStyle = opts[0]->id;
                            }
                            if (ui::Color* cp = avatarColorPtrForSlot(draftAvatarCfg_, def.colorSlot)) {
                                *cp = avatarPaletteForSlot(def.colorSlot)[static_cast<size_t>(swIdx)].color;
                            }
                        }
                    }
                } else if (def.kind == AvatarRowKind::LeftSkinPanel) {
                    const int nSkin = static_cast<int>(kSkinPalette.size());
                    avatarColIdx_ = std::clamp(avatarColIdx_, 0, nSkin);
                    if (avatarColIdx_ < nSkin) {
                        draftAvatarCfg_.skinColor = kSkinPalette[static_cast<size_t>(avatarColIdx_)].color;
                    }
                }
            };

            if (nav.l1) {
                previewFacing_ = rotateFacing(previewFacing_, -1);
                break;
            }
            if (nav.r1) {
                previewFacing_ = rotateFacing(previewFacing_, 1);
                break;
            }

            if (colorPickerOpen_) {
                if (nav.up) {
                    colorPickerRow_ = (colorPickerRow_ + 3) % 4;
                } else if (nav.down) {
                    colorPickerRow_ = (colorPickerRow_ + 1) % 4;
                } else if (nav.left || nav.right) {
                    const float dir = nav.right ? 1.0f : -1.0f;
                    if (colorPickerRow_ == 0) {
                        colorPickerH_ = std::fmod(colorPickerH_ + dir * 6.0f + 360.0f, 360.0f);
                    } else if (colorPickerRow_ == 1) {
                        colorPickerS_ = std::clamp(colorPickerS_ + dir * 5.0f, 0.0f, 100.0f);
                    } else if (colorPickerRow_ == 2) {
                        colorPickerL_ = std::clamp(colorPickerL_ + dir * 4.0f, 10.0f, 95.0f);
                    }
                    if (ui::Color* dst = avatarColorPtrForSlot(draftAvatarCfg_, colorPickerTargetSec_)) {
                        *dst = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
                    }
                } else if (nav.accept) {
                    if (ui::Color* dst = avatarColorPtrForSlot(draftAvatarCfg_, colorPickerTargetSec_)) {
                        *dst = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
                    }
                    colorPickerOpen_ = false;
                } else if (nav.back) {
                    if (ui::Color* dst = avatarColorPtrForSlot(draftAvatarCfg_, colorPickerTargetSec_)) {
                        *dst = colorPickerBackup_;
                    }
                    colorPickerOpen_ = false;
                }
                break;
            }

            const ui::Rect modalBox = avatarModalRect(modalCanvasW(), modalCanvasH());
            const int viewportH = modalBox.h - 90;

            if (nav.up || nav.down) {
                const int delta = nav.down ? 1 : -1;
                const auto kind = kAvatarRows[static_cast<size_t>(avatarSectionIdx_)].kind;
                const int nOpts = avatarOptionCountForRow(avatarSectionIdx_);
                const bool skin = kind == AvatarRowKind::LeftSkinPanel;
                const bool inPalette = skin || (kind == AvatarRowKind::CategoryWithColor && avatarColIdx_ >= nOpts);
                int targetCol = -1;
                if (inPalette) {
                    const int count = skin ? static_cast<int>(kSkinPalette.size()) : static_cast<int>(kRichPalette.size());
                    const int columns = skin ? kSkinSwatchColumns : kColorSwatchColumns;
                    const int next = verticalPaletteCell(avatarColIdx_ - nOpts, count, columns, delta);
                    if (next >= 0) targetCol = nOpts + next;
                } else if (avatarColIdx_ < nOpts) {
                    const int targetLineStart = (avatarColIdx_ / kAvatarCardsPerLine + delta) * kAvatarCardsPerLine;
                    if (targetLineStart >= 0 && targetLineStart < nOpts)
                        targetCol = std::min(nOpts - 1, targetLineStart + avatarColIdx_ % kAvatarCardsPerLine);
                }
                if (targetCol >= 0) {
                    avatarColIdx_ = targetCol;
                } else {
                    for (int step = 0; step < kAvatarTotalRowCount; ++step) {
                        avatarSectionIdx_ = (avatarSectionIdx_ + delta + kAvatarTotalRowCount) % kAvatarTotalRowCount;
                        if (avatarSectionIdx_ >= kAvatarGalleryRowCount || avatarOptionCountForRow(avatarSectionIdx_) > 0) break;
                    }
                    avatarColIdx_ = avatarEquippedColForRow(draftAvatarCfg_, avatarSectionIdx_, inPalette);
                }
                ensureAvatarRowInView(avatarSectionIdx_, avatarColIdx_, viewportH, avatarScrollOffset_);
            } else if (nav.left || nav.right) {
                if (avatarSectionIdx_ != kAvatarSaveRowIdx) {
                    const int count = avatarItemCountForRow(avatarSectionIdx_);
                    const int delta = nav.right ? 1 : -1;
                    avatarColIdx_ = (avatarColIdx_ + delta + count) % count;
                    ensureAvatarRowInView(avatarSectionIdx_, avatarColIdx_, viewportH, avatarScrollOffset_);
                }
            } else if (nav.square) {
                if (avatarSectionIdx_ >= 0 && avatarSectionIdx_ < kAvatarTotalRowCount) {
                    const int slot = kAvatarRows[static_cast<size_t>(avatarSectionIdx_)].colorSlot;
                    if (slot >= 0) openHslForSlot(slot);
                }
            } else if (nav.options) {
                commitAvatarOrOpenCart();
            } else if (nav.accept) {
                if (avatarSectionIdx_ == kAvatarSaveRowIdx) {
                    commitAvatarOrOpenCart();
                } else {
                    const auto& def = kAvatarRows[static_cast<size_t>(avatarSectionIdx_)];
                    const int nOpts = avatarOptionCountForRow(avatarSectionIdx_);
                    if (def.kind == AvatarRowKind::CategoryWithColor && avatarColIdx_ == nOpts + 16) {
                        if (std::string_view(def.category) == "costume" &&
                            !isFullCostumeOutfit(draftAvatarCfg_.outfitStyle)) {
                            const auto costumeOpts = avatarOptionsForCategory(def.category);
                            if (!costumeOpts.empty()) draftAvatarCfg_.outfitStyle = costumeOpts[0]->id;
                        }
                        openHslForSlot(def.colorSlot);
                    } else if (def.kind == AvatarRowKind::LeftSkinPanel &&
                               avatarColIdx_ == static_cast<int>(kSkinPalette.size())) {
                        openHslForSlot(0);
                    } else {
                        applyFocusedCell();
                    }
                }
            } else if (nav.back) {
                cancelAvatarEditorMode();
            }
            break;
        }

        case Mode::Cart: {
            const int n = static_cast<int>(cart_.size());
            const int totalRows = n + 1; // n items + final checkout/back button
            cartFocusIdx_ = std::clamp(cartFocusIdx_, 0, n);

            if (nav.up) {
                cartFocusIdx_ = (cartFocusIdx_ + totalRows - 1) % totalRows;
            } else if (nav.down) {
                cartFocusIdx_ = (cartFocusIdx_ + 1) % totalRows;
            } else if (nav.left && cartFocusIdx_ < n) {
                if (cart_[static_cast<size_t>(cartFocusIdx_)].qty > 1) {
                    cart_[static_cast<size_t>(cartFocusIdx_)].qty -= 1;
                }
            } else if (nav.right && cartFocusIdx_ < n) {
                if (cart_[static_cast<size_t>(cartFocusIdx_)].kind == "furn" && cart_[static_cast<size_t>(cartFocusIdx_)].qty < 99) {
                    cart_[static_cast<size_t>(cartFocusIdx_)].qty += 1;
                }
            } else if ((nav.square || nav.triangle) && cartFocusIdx_ < n && cartReturnMode_ != Mode::Design && cartReturnMode_ != Mode::AvatarEditor) {
                cart_.erase(cart_.begin() + cartFocusIdx_);
                if (cart_.empty()) {
                    cartFocusIdx_ = 0;
                } else {
                    cartFocusIdx_ = std::min(cartFocusIdx_, static_cast<int>(cart_.size()));
                }
                showToast(loftText("Item removido do carrinho."));
            } else if (nav.accept) {
                if (cartFocusIdx_ < n) {
                    cartFocusIdx_ = n; // move focus to final checkout button
                } else if (cart_.empty()) {
                    setMode(cartReturnMode_);
                } else {
                    if (checkout(cart_)) {
                        cart_.clear();
                        cartFocusIdx_ = 0;
                        if (cartReturnMode_ == Mode::Design) {
                            if (map_.unownedInRoomStyle(draftRoomStyle_).empty()) {
                                map_.roomStyle() = draftRoomStyle_;
                                savedRoomStyle_ = draftRoomStyle_;
                                if (saveProfile())
                                    showToast(loftText("Compra concluida e design salvo!"));
                                setMode(Mode::Explore);
                            } else {
                                if (saveProfile())
                                    showToast(loftText("Itens comprados! Ajuste o restante no Design."));
                                mode_ = Mode::Design;
                            }
                        } else if (cartReturnMode_ == Mode::AvatarEditor) {
                            if (pendingAvatarCart().empty()) {
                                map_.avatarConfig() = draftAvatarCfg_;
                                savedAvatarCfg_ = draftAvatarCfg_;
                                if (saveProfile())
                                    showToast(loftText("Compra concluida e avatar salvo!"));
                                setMode(Mode::Explore);
                            } else {
                                if (saveProfile())
                                    showToast(loftText("Itens comprados! Ajuste o restante no Avatar."));
                                mode_ = Mode::AvatarEditor;
                            }
                        } else {
                            if (saveProfile())
                                showToast(loftText("Compra concluida!"));
                            setMode(cartReturnMode_);
                        }
                    } else {
                        showToast(onlineAccount_ ? loftText("Compra não confirmada pelo servidor.") : loftText("Saldo insuficiente de Gold!"));
                    }
                }
            } else if (nav.back) {
                setMode(cartReturnMode_);
            }
            break;
        }

        case Mode::TrophyWall: {
            const auto& pool = defaultEarnedTrophiesPool();
            const int poolCount = static_cast<int>(pool.size());
            trophySlotIdx_ = std::clamp(trophySlotIdx_, 0, 5);
            if (poolCount > 0) {
                trophyPoolIdx_ = std::clamp(trophyPoolIdx_, 0, poolCount - 1);
            } else {
                trophyPoolIdx_ = 0;
            }

            auto syncPoolToCurrentSlot = [&]() {
                const auto& cur = map_.trophyShowcase()[static_cast<size_t>(trophySlotIdx_)];
                if (!cur.empty()) {
                    for (int i = 0; i < poolCount; ++i) {
                        if (pool[static_cast<size_t>(i)].achievementId == cur.achievementId) {
                            trophyPoolIdx_ = i;
                            break;
                        }
                    }
                }
            };

            if (nav.up || nav.l1) {
                trophySlotIdx_ = (trophySlotIdx_ + 5) % 6;
                syncPoolToCurrentSlot();
            } else if (nav.down || nav.r1) {
                trophySlotIdx_ = (trophySlotIdx_ + 1) % 6;
                syncPoolToCurrentSlot();
            } else if (nav.left && poolCount > 0) {
                trophyPoolIdx_ = (trophyPoolIdx_ + poolCount - 1) % poolCount;
            } else if (nav.right && poolCount > 0) {
                trophyPoolIdx_ = (trophyPoolIdx_ + 1) % poolCount;
            } else if (nav.triangle) {
                map_.trophyShowcase()[static_cast<size_t>(trophySlotIdx_)] = TrophyShowcaseSlot{};
                if (saveProfile())
                    showToast(loftCountText("Pedestal #%1 limpo.", "Pedestal #%1 limpo.", trophySlotIdx_ + 1));
            } else if (nav.accept && poolCount > 0) {
                map_.trophyShowcase()[static_cast<size_t>(trophySlotIdx_)] = pool[static_cast<size_t>(trophyPoolIdx_)];
                if (saveProfile())
                    showToast(loftCountText("Trofeu salvo no pedestal #%1!", "Trofeu salvo no pedestal #%1!", trophySlotIdx_ + 1));
            } else if (nav.back) {
                saveProfile();
                setMode(Mode::Explore);
            }
            break;
        }

        case Mode::UnoGame: {
            if (unoExitOpen_) {
                if (nav.back || nav.esc) unoExitOpen_ = false;
                else if (nav.right || nav.down) unoExitSelected_ = true;
                else if (nav.left || nav.up) unoExitSelected_ = false;
                else if (nav.accept) {
                    unoExitOpen_ = false;
                    if (unoExitSelected_) setMode(Mode::Explore);
                }
                break;
            }
            const int localSeat = unoLocalSeat();
            if (localSeat < 0) {
                if (nav.back || nav.esc) setMode(Mode::Explore);
                break;
            }
            const auto& hand = uno().getHand(localSeat);
            const int handCount = static_cast<int>(hand.size());
            const int maxIdx = handCount; // handCount index = Draw Pile
            unoHandIdx_ = std::clamp(unoHandIdx_, 0, maxIdx);

            if (nav.triangle && unoTableActive()) {
                if (uno().isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle) restartUnoTable();
                break;
            }
            if (nav.triangle) {
                resetUnoUiState(true);
                showToast(loftText("Nova partida de UNO iniciada!"));
                break;
            }
            if (nav.back || nav.esc) {
                if (unoWildPickerOpen_) {
                    unoWildPickerOpen_ = false;
                    unoWildPendingCardIdx_ = -1;
                    break;
                }
                requestUnoExit();
                break;
            }

            if (unoWildPickerOpen_) {
                if (nav.left) {
                    unoWildColorFocus_ = (unoWildColorFocus_ + 3) % 4;
                } else if (nav.right) {
                    unoWildColorFocus_ = (unoWildColorFocus_ + 1) % 4;
                } else if (nav.accept) {
                    constexpr std::array<cards::CardColor, 4> kWildCols = {
                        cards::CardColor::Red,
                        cards::CardColor::Blue,
                        cards::CardColor::Green,
                        cards::CardColor::Yellow,
                    };
                    const int playIdx = unoWildPendingCardIdx_;
                    const cards::CardColor wildCol = kWildCols[static_cast<size_t>(std::clamp(unoWildColorFocus_, 0, 3))];
                    unoWildPickerOpen_ = false;
                    unoWildPendingCardIdx_ = -1;
                    if (playIdx >= 0 && playIdx < handCount && uno().currentPlayer() == localSeat && uno().canPlayCard(localSeat, playIdx)) {
                        executeUnoLocalTurn(playIdx, wildCol);
                    }
                }
                break;
            }

            if (unoAnim_.phase == UnoAnimPhase::TurnBanner && !uno().isGameOver() && uno().currentPlayer() == localSeat &&
                (nav.up || nav.down || nav.left || nav.right || nav.accept)) {
                // Non-blocking transition once it's the local player's turn
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
                unoAnim_.highlightedSeat = localSeat;
            }

            if (uno().isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle) {
                if (nav.left || nav.up) unoResultExitFocused_ = false;
                else if (nav.right || nav.down) unoResultExitFocused_ = true;
                else if (nav.accept && unoResultExitFocused_) setMode(Mode::Explore);
                else if (nav.accept && unoTableActive()) restartUnoTable();
                else if (nav.accept) resetUnoUiState(true);
                break;
            }

            if (dualScreen_ ? nav.down : nav.up) {
                selectUnoDraw(handCount);
                break;
            }
            if ((dualScreen_ ? nav.up : nav.down) && unoHandIdx_ == maxIdx && handCount > 0) {
                unoHandIdx_ = dualScreen_ ? std::clamp(unoReturnCard_, 0, handCount - 1) : 0;
                break;
            }

            if (unoAnim_.phase != UnoAnimPhase::Idle || uno().currentPlayer() != localSeat) {
                if (nav.accept || nav.r1) {
                    fastForwardUnoAnimation();
                }
                break;
            }

            if (nav.left || nav.right) {
                if (dualScreen_ && unoHandIdx_ == maxIdx) break;
                const int slots = dualScreen_ ? handCount : handCount + 1;
                if (slots > 0) unoHandIdx_ = (unoHandIdx_ + (nav.left ? slots - 1 : 1)) % slots;
            } else if (nav.accept && uno().currentPlayer() == localSeat) {
                if (unoHandIdx_ == handCount) {
                    const int drawOrPass = uno().hasPendingDrawnCard(localSeat) ? -2 : -1;
                    executeUnoLocalTurn(drawOrPass, cards::CardColor::Red);
                } else if (uno().canPlayCard(localSeat, unoHandIdx_)) {
                    const cards::Card& chosenCard = hand[static_cast<size_t>(unoHandIdx_)];
                    if (chosenCard.color == cards::CardColor::Wild ||
                        chosenCard.type == cards::CardType::WildChoice ||
                        chosenCard.type == cards::CardType::WildDrawFour) {
                        const cards::CardColor defCol = bestWildColorForHand(hand, unoHandIdx_);
                        unoWildPickerOpen_ = true;
                        unoWildPendingCardIdx_ = unoHandIdx_;
                        unoWildColorFocus_ = std::clamp(static_cast<int>(defCol), 0, 3);
                        break;
                    }

                    executeUnoLocalTurn(unoHandIdx_, bestWildColorForHand(hand, unoHandIdx_));
                } else {
                    showToast(uno().hasPendingDrawnCard(localSeat)
                                  ? loftText("Jogue a carta comprada ou passe a vez.")
                                  : loftText("Carta incompatível! Escolha outra ou compre."));
                }
            }
            break;
        }

        case Mode::RackTv:
            if (nav.back || nav.options || nav.esc) setMode(Mode::Explore);
            else if (nav.up) rackTvOption_ = (rackTvOption_ + 2) % 3;
            else if (nav.down) rackTvOption_ = (rackTvOption_ + 1) % 3;
            else if (nav.accept) activateRackTvOption(rackTvOption_);
            break;

        case Mode::MiniConsoleMenu: {
            if (nav.up) {
                miniConsoleIdx_ = (std::clamp(miniConsoleIdx_, 0, 3) + 3) % 4;
            } else if (nav.down) {
                miniConsoleIdx_ = (std::clamp(miniConsoleIdx_, 0, 3) + 1) % 4;
            } else if (nav.back || nav.options) {
                setMode(Mode::Explore);
            } else if (nav.accept) {
                if (miniConsoleIdx_ == 0) {
                    setMode(Mode::UnoGame);
                } else if (miniConsoleIdx_ == 1) {
                    setMode(Mode::PokerGame);
                } else if (miniConsoleIdx_ == 2) {
                    setMode(Mode::KartGame);
                } else {
                    setMode(Mode::TcgGame);
                }
            }
            break;
        }

        case Mode::PokerGame: {
            pokerUi().handleInput(nav);
            pokerObjects_.settle(*this);
            if (pokerUi().consumeExitRequest()) {
                setMode(Mode::Explore);
            }
            break;
        }

        case Mode::KartGame: {
            kartUi_.handleInput(nav);
            KartStyle updatedStyle;
            if (kartUi_.consumeStyleChanged(updatedStyle)) {
                map_.kartStyle() = updatedStyle;
                saveProfile();
            }
            awardKartVictoryIfNeeded();
            if (kartUi_.consumeExitRequest()) {
                setMode(Mode::Explore);
            }
            break;
        }

        case Mode::TcgGame: {
            tcgUi_.handleInput(nav);
            syncTcgState();
            if (tcgUi_.consumeExitRequest()) {
                setMode(std::exchange(tcgReturnMode_, Mode::Explore));
            }
            break;
        }

        case Mode::Multiplayer: {
            if (addFriendModalOpen_) {
                if (nav.back || nav.esc) {
                    addFriendModalOpen_ = false;
                    addFriendSearching_ = false;
                    break;
                }
                const int resCount = static_cast<int>(addFriendResults_.size());
                if (nav.left || nav.right) {
                    if (addFriendFocus_ < 2) addFriendFocus_ = 1 - addFriendFocus_;
                } else if (nav.up || nav.down) {
                    if (addFriendFocus_ < 2) {
                        if (resCount > 0) addFriendFocus_ = nav.down ? 2 : (resCount + 1);
                    } else {
                        const int idx = addFriendFocus_ - 2 + (nav.down ? 1 : -1);
                        addFriendFocus_ = (idx >= 0 && idx < resCount) ? (idx + 2) : 0;
                    }
                    const int rIdx = addFriendFocus_ - 2;
                    if (rIdx >= 0) {
                        const auto modal = dualScreen_ ? addFriendModalRect(1280, 960)
                                                       : addFriendModalRect(kVirtualW, kVirtualH);
                        const int rows = addFriendVisibleRows(modal);
                        addFriendFirst_ = std::clamp(addFriendFirst_, std::max(0, rIdx - rows + 1),
                                                     std::min(rIdx, std::max(0, resCount - rows)));
                    }
                } else if (nav.square && addFriendFocus_ == 0 && platform::systemKeyboardAvailable() && !addFriendImeOpen_) {
                    addFriendImeOpen_ = platform::openSystemKeyboard(loftText("Adicionar amigo"), addFriendQuery_, 24);
                } else if (nav.accept) {
                    if (addFriendFocus_ == 0) {
                        if (!addFriendQuery_.empty()) submitAddFriendSearch();
                        else if (platform::systemKeyboardAvailable() && !addFriendImeOpen_) {
                            addFriendImeOpen_ = platform::openSystemKeyboard(loftText("Adicionar amigo"), addFriendQuery_, 24);
                        }
                    } else if (addFriendFocus_ == 1) {
                        submitAddFriendSearch();
                    } else if (addFriendFocus_ - 2 >= 0 && addFriendFocus_ - 2 < resCount) {
                        auto& p = addFriendResults_[static_cast<size_t>(addFriendFocus_ - 2)];
                        if (p.relation == "none" && onAddLoftFriend) {
                            p.relation = "outgoing";
                            onAddLoftFriend(p.xuid);
                        } else if (p.relation == "incoming" && onRespondLoftFriend) {
                            p.relation = "friend";
                            onRespondLoftFriend(p.xuid, true);
                        }
                    }
                }
                break;
            }
            if (nav.back || nav.esc) {
                if (loftRoomForm_ != LoftRoomForm::None && !loftRoomWaiting_) {
                    loftRoomForm_ = LoftRoomForm::None;
                    loftRoomPin_.clear();
                    loftRoomError_.clear();
                } else {
                    setMode(Mode::StartMenu);
                }
                break;
            }
            if (loftRoomWaiting_) break;
            if (loftRoomForm_ != LoftRoomForm::None) {
                constexpr int kKeyErase = 10;
                constexpr int kKeySubmit = 11;
                if ((nav.l1 || nav.r1) && loftRoomForm_ == LoftRoomForm::Join) {
                    loftRoomEditingPin_ = !loftRoomEditingPin_;
                } else if (nav.square) {
                    typeText("\b");
                } else if (nav.triangle) {
                    submitLoftRoomForm();
                } else if (nav.accept) {
                    if (loftRoomKey_ == kKeyErase) {
                        typeText("\b");
                    } else if (loftRoomKey_ == kKeySubmit) {
                        submitLoftRoomForm();
                    } else if (loftRoomKey_ >= 0 && loftRoomKey_ < static_cast<int>(kLoftRoomDigits.size())) {
                        typeText(kLoftRoomDigits.substr(static_cast<size_t>(loftRoomKey_), 1));
                    }
                } else if (nav.left || nav.right || nav.up || nav.down) {
                    if (loftRoomKey_ >= kKeyErase) {
                        if (nav.left || nav.right) {
                            loftRoomKey_ = (loftRoomKey_ == kKeyErase) ? kKeySubmit : kKeyErase;
                        } else if (nav.up) {
                            loftRoomKey_ = (loftRoomKey_ == kKeyErase) ? 6 : 8;
                        } else if (nav.down) {
                            loftRoomKey_ = (loftRoomKey_ == kKeyErase) ? 1 : 3;
                        }
                    } else {
                        const int row = loftRoomKey_ / kLoftRoomKeyColumns;
                        const int col = loftRoomKey_ % kLoftRoomKeyColumns;
                        if (nav.left) {
                            loftRoomKey_ = row * kLoftRoomKeyColumns + (col + kLoftRoomKeyColumns - 1) % kLoftRoomKeyColumns;
                        } else if (nav.right) {
                            loftRoomKey_ = row * kLoftRoomKeyColumns + (col + 1) % kLoftRoomKeyColumns;
                        } else if (nav.up) {
                            loftRoomKey_ = (row == 0) ? (col < 3 ? kKeyErase : kKeySubmit)
                                                      : (row - 1) * kLoftRoomKeyColumns + col;
                        } else if (nav.down) {
                            loftRoomKey_ = (row == 1) ? (col < 3 ? kKeyErase : kKeySubmit)
                                                      : (row + 1) * kLoftRoomKeyColumns + col;
                        }
                    }
                }
                break;
            }
            const bool active = !loftRoomCode_.empty();
            const auto filtered = filteredLoftFriendIndices();
            const int friendCount = static_cast<int>(filtered.size());
            // Focus layout:
            //   0, 1: Top buttons (active: 0 = End/Leave room; idle: 0 = Create, 1 = Join)
            //   2: Friend search filter input
            //   3: "+ Adicionar" button
            //   4..: Filtered friend rows (pending incoming rows use friendRowSubFocus_ 0=Accept, 1=Reject)
            if (nav.left || nav.right) {
                if (settingsFocusIdx_ < 2) {
                    if (!active) settingsFocusIdx_ = 1 - settingsFocusIdx_;
                } else if (settingsFocusIdx_ == 2 || settingsFocusIdx_ == 3) {
                    settingsFocusIdx_ = (settingsFocusIdx_ == 2) ? 3 : 2;
                } else if (settingsFocusIdx_ >= 4 && settingsFocusIdx_ - 4 < friendCount) {
                    const int fIdx = filtered[static_cast<size_t>(settingsFocusIdx_ - 4)];
                    if (loftFriends_[static_cast<size_t>(fIdx)].pendingIncoming) {
                        friendRowSubFocus_ = 1 - friendRowSubFocus_;
                    }
                }
            } else if (nav.up || nav.down) {
                friendRowSubFocus_ = 0;
                if (settingsFocusIdx_ < 2) {
                    settingsFocusIdx_ = nav.down ? 2 : (friendCount > 0 ? friendCount + 3 : 2);
                } else if (settingsFocusIdx_ == 2 || settingsFocusIdx_ == 3) {
                    if (nav.up) {
                        settingsFocusIdx_ = 0;
                    } else {
                        settingsFocusIdx_ = (friendCount > 0) ? 4 : 0;
                    }
                } else {
                    const int cur = settingsFocusIdx_ - 4;
                    const int next = cur + (nav.down ? 1 : -1);
                    if (next < 0) settingsFocusIdx_ = 2;
                    else if (next >= friendCount) settingsFocusIdx_ = 0;
                    else settingsFocusIdx_ = next + 4;
                }
                const int fPos = settingsFocusIdx_ - 4;
                if (fPos >= 0 && friendCount > 0) {
                    const auto box = dualScreen_ ? multiplayerModalRect(1280, 960)
                                                 : multiplayerModalRect(kVirtualW, kVirtualH);
                    const int rows = loftFriendVisibleRows(box);
                    loftFriendsFirst_ = std::clamp(loftFriendsFirst_, std::max(0, fPos - rows + 1),
                                                  std::min(fPos, std::max(0, friendCount - rows)));
                }
            } else if (nav.square && settingsFocusIdx_ == 2 && platform::systemKeyboardAvailable() && !friendFilterImeOpen_) {
                friendFilterImeOpen_ = platform::openSystemKeyboard(loftText("Procurar amigo..."), friendFilterQuery_, 24);
            } else if (nav.accept) {
                loftRoomError_.clear();
                if (settingsFocusIdx_ == 0 && active && onLeaveLoftRoom) {
                    loftRoomWaiting_ = true;
                    onLeaveLoftRoom();
                } else if (settingsFocusIdx_ == 2) {
                    if (platform::systemKeyboardAvailable() && !friendFilterImeOpen_) {
                        friendFilterImeOpen_ = platform::openSystemKeyboard(loftText("Procurar amigo..."), friendFilterQuery_, 24);
                    }
                } else if (settingsFocusIdx_ == 3) {
                    openAddFriendModal();
                } else if (settingsFocusIdx_ >= 4 && settingsFocusIdx_ - 4 < friendCount) {
                    const int fIdx = filtered[static_cast<size_t>(settingsFocusIdx_ - 4)];
                    const auto& fv = loftFriends_[static_cast<size_t>(fIdx)];
                    if (fv.pendingIncoming) {
                        if (onRespondLoftFriend) onRespondLoftFriend(fv.xuid, friendRowSubFocus_ == 0);
                    } else {
                        activateLoftFriend(fIdx);
                    }
                } else if (!active) {
                    const bool creating = settingsFocusIdx_ == 0;
                    if ((creating && onCreateLoftRoom) || (!creating && onJoinLoftRoom)) {
                        loftRoomForm_ = creating ? LoftRoomForm::Create : LoftRoomForm::Join;
                        loftRoomEditingPin_ = creating;
                        loftRoomPin_.clear();
                        loftRoomKey_ = creating ? 11 : 0;
                    }
                }
            }
            break;
        }

        case Mode::Settings: {
            if (avatarNameEditOpen_) {
                if (pendingAvatarName_) return true;
                if (nav.back || nav.esc) {
                    avatarNameEditOpen_ = false;
                    avatarNameError_.clear();
                    avatarNameSuggestion_.clear();
                    break;
                }
                const bool hasSug = !avatarNameSuggestion_.empty();
                if (nav.left || nav.right) {
                    if (hasSug) {
                        avatarNameModalFocus_ = (avatarNameModalFocus_ + (nav.right ? 1 : 2)) % 3;
                    } else {
                        avatarNameModalFocus_ = (avatarNameModalFocus_ == 0) ? 2 : 0;
                    }
                    break;
                }
                if (nav.triangle && hasSug) {
                    avatarNameInput_ = avatarNameSuggestion_;
                    submitAvatarNameNow(avatarNameInput_);
                    break;
                }
                if (nav.square && platform::systemKeyboardAvailable() && !avatarNameImeOpen_) {
                    avatarNameImeOpen_ = platform::openSystemKeyboard(loftText("Nome do Avatar"), avatarNameInput_, 24);
                    break;
                }
                if (nav.accept) {
                    if (avatarNameModalFocus_ == 1 && hasSug) {
                        avatarNameInput_ = avatarNameSuggestion_;
                        submitAvatarNameNow(avatarNameInput_);
                    } else if (avatarNameModalFocus_ == 2) {
                        avatarNameEditOpen_ = false;
                        avatarNameError_.clear();
                        avatarNameSuggestion_.clear();
                    } else {
                        submitAvatarNameNow(avatarNameInput_);
                    }
                }
                break;
            }
            const int optionCount = dualScreen_ ? 6 : 5;
            if (nav.up || nav.down) {
                settingsFocusIdx_ = (settingsFocusIdx_ + optionCount + (nav.down ? 1 : -1)) % optionCount;
            } else if (nav.left || nav.right || nav.accept) {
                if (settingsFocusIdx_ == 0) {
                    map_.wallet().roomLightOn = !map_.wallet().roomLightOn;
                    if (saveProfile())
                        showToast(loftFormatText("Iluminação: %1", loftText(map_.wallet().roomLightOn
                            ? "Luz Geral Acesa" : "Luz Real Dinamica")));
                } else if (settingsFocusIdx_ == 1 && onAllowLoftFriendsChanged) {
                    setAllowLoftFriends(!allowLoftFriends_);
                    onAllowLoftFriendsChanged(allowLoftFriends_);
                } else if (settingsFocusIdx_ == 2) {
                    map_.wallet().showMatchIndicators = !showMatchIndicators();
                    secondaryDirty_ = true;
                    saveProfile();
                } else if (settingsFocusIdx_ == 3) {
                    map_.wallet().musicEnabled = !map_.wallet().musicEnabled;
                    saveProfile();
                    showToast(loftText(map_.wallet().musicEnabled ? "Música do Loft ligada" : "Música do Loft desligada"));
                } else if (nav.accept && settingsFocusIdx_ == 4) {
                    avatarNameEditOpen_ = true;
                    avatarNameInput_ = !map_.wallet().avatarName.empty() ? map_.wallet().avatarName : map_.wallet().gamertag;
                    avatarNameError_.clear();
                    avatarNameSuggestion_.clear();
                    avatarNameModalFocus_ = 0;
                    if (platform::systemKeyboardAvailable()) {
                        avatarNameImeOpen_ = platform::openSystemKeyboard(loftText("Nome do Avatar"), avatarNameInput_, 24);
                    }
                } else if (nav.accept && dualScreen_ && settingsFocusIdx_ == 5) {
                    wantsSmartGlassWebView_ = true;
                }
            } else if (nav.back || nav.esc) {
                setMode(Mode::Explore);
            }
            break;
        }

        case Mode::Faq: {
            const auto items = faqStore_.resolvedEntries(ui::language());
            const int count = static_cast<int>(items.size());
            if (nav.back || nav.esc) {
                setMode(Mode::Explore);
            } else if (nav.triangle) {
                if (auto faqFetch = kartSettlementWriter ? kartSettlementWriter : onlineWriter) {
                    faqStore_.syncIfNeeded(lastFaqServerVersion_, faqFetch, true);
                    secondaryDirty_ = true;
                } else {
                    showToast(loftText("Modo offline — exibindo FAQ local."));
                }
            } else if ((nav.up || nav.down) && count > 0) {
                faqSelectedIdx_ = (faqSelectedIdx_ + count + (nav.down ? 1 : -1)) % count;
                faqAnswerScrollPx_ = 0;
                secondaryDirty_ = true;
            } else if (nav.l1 || nav.left) {
                faqAnswerScrollPx_ = std::max(0, faqAnswerScrollPx_ - 120);
                secondaryDirty_ = true;
            } else if (nav.r1 || nav.right) {
                faqAnswerScrollPx_ = std::min(faqMaxAnswerScrollPx_, faqAnswerScrollPx_ + 120);
                secondaryDirty_ = true;
            }
            break;
        }

        case Mode::Feedback: {
            if (pendingFeedback_) {
                if (nav.esc || (nav.back && !ui::g_keyboardHints.load())) {
                    setMode(Mode::Explore);
                }
                break;
            }
            const bool hasSysKb = platform::systemKeyboardAvailable();
            const int footerCount = (hasSysKb && !dualScreen_) ? 3 : 2;
            auto zoneCols = [&](int z) -> int {
                if (z == 0) return kFeedbackCategoryCount;
                if (z >= 1 && z <= 4) return kFeedbackOskCols;
                if (z == 5) return kFeedbackUtilCount;
                return footerCount;
            };
            feedbackFocusZone_ = std::clamp(feedbackFocusZone_, 0, 6);
            if (hasSysKb && feedbackFocusZone_ >= 1 && feedbackFocusZone_ <= 5) {
                feedbackFocusZone_ = 6;
            }
            feedbackFocusCol_ = std::clamp(feedbackFocusCol_, 0, zoneCols(feedbackFocusZone_) - 1);

            if (nav.l1) {
                feedbackCategoryIdx_ = (feedbackCategoryIdx_ + kFeedbackCategoryCount - 1) % kFeedbackCategoryCount;
                if (feedbackFocusZone_ == 0) feedbackFocusCol_ = feedbackCategoryIdx_;
                break;
            }
            if (nav.r1) {
                feedbackCategoryIdx_ = (feedbackCategoryIdx_ + 1) % kFeedbackCategoryCount;
                if (feedbackFocusZone_ == 0) feedbackFocusCol_ = feedbackCategoryIdx_;
                break;
            }
            if (nav.square) {
                typeFeedbackText("\b");
                break;
            }
            if (nav.triangle) {
                typeFeedbackText(" ");
                break;
            }
            if (nav.r2 || nav.options) {
                submitFeedbackNow();
                break;
            }
            if (nav.esc) {
                setMode(Mode::Explore);
                break;
            }
            if (nav.back) {
                if (ui::g_keyboardHints.load() && !feedbackMessage_.empty()) {
                    typeFeedbackText("\b");
                } else {
                    setMode(Mode::Explore);
                }
                break;
            }
            if (nav.up || nav.down) {
                const int prevCols = zoneCols(feedbackFocusZone_);
                int nextZone = 0;
                if (hasSysKb) {
                    nextZone = (feedbackFocusZone_ == 0) ? 6 : 0;
                } else {
                    nextZone = nav.up ? ((feedbackFocusZone_ + 6) % 7) : ((feedbackFocusZone_ + 1) % 7);
                }
                const int nextCols = zoneCols(nextZone);
                if (nextZone == 0) {
                    feedbackFocusCol_ = feedbackCategoryIdx_;
                } else if (nextZone == 6) {
                    const bool ready = utf8CodepointCount(sanitizeFeedbackText(feedbackMessage_)) >= kFeedbackMinChars;
                    feedbackFocusCol_ = ready ? (footerCount - 1) : 0;
                } else if (prevCols > 1 && nextCols > 1) {
                    feedbackFocusCol_ = (feedbackFocusCol_ * (nextCols - 1) + (prevCols - 1) / 2) / (prevCols - 1);
                } else {
                    feedbackFocusCol_ = 0;
                }
                feedbackFocusZone_ = nextZone;
                break;
            }
            if (nav.left || nav.right) {
                const int cols = zoneCols(feedbackFocusZone_);
                feedbackFocusCol_ = nav.left ? ((feedbackFocusCol_ + cols - 1) % cols)
                                             : ((feedbackFocusCol_ + 1) % cols);
                if (feedbackFocusZone_ == 0) {
                    feedbackCategoryIdx_ = feedbackFocusCol_;
                }
                break;
            }
            if (nav.accept) {
                if (feedbackFocusZone_ == 0) {
                    feedbackCategoryIdx_ = std::clamp(feedbackFocusCol_, 0, kFeedbackCategoryCount - 1);
                    feedbackFocusZone_ = hasSysKb ? 6 : 1;
                    feedbackFocusCol_ = 0;
                } else if (!hasSysKb && feedbackFocusZone_ >= 1 && feedbackFocusZone_ <= 4) {
                    const char* keyStr = feedbackOskKey(
                        feedbackAccents_, feedbackShift_, feedbackFocusZone_ - 1, feedbackFocusCol_);
                    typeFeedbackText(keyStr);
                } else if (!hasSysKb && feedbackFocusZone_ == 5) {
                    switch (feedbackFocusCol_) {
                        case 0:
                            feedbackShift_ = !feedbackShift_;
                            feedbackAutoShift_ = false;
                            break;
                        case 1:
                            feedbackAccents_ = !feedbackAccents_;
                            break;
                        case 2:
                            typeFeedbackText(" ");
                            break;
                        case 3:
                            typeFeedbackText("\n");
                            break;
                        case 4:
                            typeFeedbackText("\b");
                            break;
                        case 5:
                            feedbackMessage_.clear();
                            feedbackShift_ = true;
                            feedbackAutoShift_ = true;
                            feedbackStatusMsg_.clear();
                            feedbackStatusError_ = false;
                            break;
                    }
                } else if (feedbackFocusZone_ == 6) {
                    if (feedbackFocusCol_ == 0) {
                        setMode(Mode::Explore);
                    } else if (hasSysKb && !dualScreen_ && feedbackFocusCol_ == 1) {
                        if (platform::openSystemKeyboard(loftText("Enviar Feedback"), feedbackMessage_, kFeedbackMaxChars)) {
                            feedbackSystemImeOpen_ = true;
                        }
                    } else {
                        submitFeedbackNow();
                    }
                }
            }
            break;
        }

        case Mode::DailyWheel: {
            pollDailySpinSubmission();
            const bool busy = (dailySpinPhase_ == DailySpinPhase::Requesting ||
                               dailySpinPhase_ == DailySpinPhase::Spinning);
            if (nav.back || nav.options) {
                if (!busy) setMode(Mode::Explore);
                break;
            }
            if (busy) break;
            if (nav.left || nav.up) {
                dailySpinFocusBtn_ = 0;
            } else if (nav.right || nav.down) {
                dailySpinFocusBtn_ = 1;
            } else if (nav.accept) {
                if (dailySpinFocusBtn_ == 1) {
                    setMode(Mode::Explore);
                } else {
                    triggerDailySpinNow();
                }
            }
            break;
        }
    }

    return wantsClose_;
}

bool LoftScreen::handleTouch(const app::shell::TouchEvent& ev) {
    using Kind = app::shell::TouchEvent::Kind;
    if (roomPlay_.watch) {
        if (ev.kind == Kind::Down) handlePointer(int(ev.x), int(ev.y), true, 0);
        return true;
    }
    if (mode_ != Mode::TcgGame && tcgUi_.isOnlineReadyCheckOpen()) {
        if (ev.kind == Kind::Down) {
            return handlePointer(static_cast<int>(std::lround(ev.x)), static_cast<int>(std::lround(ev.y)), true, 0);
        }
        return true;
    }
    if (mode_ == Mode::ArcadeGame) {
        if (ev.kind == Kind::Cancel || ev.kind == Kind::Up) {
            if (ev.kind == Kind::Cancel || arcadeMoveFinger_ == ev.fingerId) {
                arcadeMoveFinger_.reset();
                arcadeTouchDirection_ = 0;
            }
            if (ev.kind == Kind::Cancel || arcadeFireFinger_ == ev.fingerId) arcadeFireFinger_.reset();
        } else if (ev.kind == Kind::Down && ev.y < 140 && ev.x > 1400) {
            setMode(Mode::Explore);
        } else if (ev.kind == Kind::Down && ev.x >= 960) {
            arcadeAccept();
            arcadeFireFinger_ = ev.fingerId;
        } else if (arcadeMoveFinger_ == ev.fingerId || ev.kind == Kind::Down) {
            arcadeMoveFinger_ = ev.fingerId;
            arcadeTouchDirection_ = ev.x < 600 ? -1 : 1;
        }
        return true;
    }
    if (mode_ == Mode::KartGame) return kartUi_.handleTouch(ev);
    if (mode_ == Mode::TcgGame) {
        float x = ev.x;
        float y = ev.y;
#if defined(XC_PLATFORM_MOBILE)
        if (dualScreen_ && compact43_) {
            int width = 0, height = 0;
            display::physicalSize(width, height);
            if (width > 0 && height > 0) {
                // Touch is mapped through the full canvas, but mobile presents its centered 4:3 crop.
                constexpr float centerX = kVirtualW / 2.0f;
                constexpr float centerY = kVirtualH / 2.0f;
                constexpr float croppedWidth = kVirtualH * 4.0f / 3.0f;
                const float inputScale = std::min(width / static_cast<float>(kVirtualW), height / static_cast<float>(kVirtualH));
                const float cropScale = std::min(width / croppedWidth, height / static_cast<float>(kVirtualH));
                x = centerX + (x - centerX) * (inputScale / cropScale);
                y = centerY + (y - centerY) * (inputScale / cropScale);
            }
        }
#endif
        const int ix = static_cast<int>(std::lround(x));
        const int iy = static_cast<int>(std::lround(y));
        if (ev.kind == Kind::Down) {
            tcgUi_.handleTouchDown(ix, iy);
            syncTcgState();
            if (tcgUi_.consumeExitRequest()) setMode(Mode::Explore);
            return true;
        }
        if (ev.kind == Kind::Motion) {
            tcgUi_.handlePointer(ix, iy, false, 0, 1);
            return true;
        }
        if (ev.kind == Kind::Up || ev.kind == Kind::Cancel) {
            handlePointerUp(ix, iy);
            return true;
        }
        return true;
    }
    if (mode_ == Mode::UnoGame || mode_ == Mode::Feedback || mode_ == Mode::DailyWheel || mode_ == Mode::StartMenu) {
        if (ev.kind == Kind::Down) {
            return handlePointer(static_cast<int>(std::lround(ev.x)), static_cast<int>(std::lround(ev.y)), true, 0);
        }
        return true;
    }
    const bool modalTouchMode =
        gifts_.hasOverlay() || pokerObjects_.hasOverlay() ||
        mode_ == Mode::AvatarEditor || mode_ == Mode::Faq || mode_ == Mode::Shop ||
        (mode_ == Mode::Inventory && !carryingActive_) || mode_ == Mode::Design ||
        mode_ == Mode::Cart || mode_ == Mode::TrophyWall || mode_ == Mode::Multiplayer ||
        mode_ == Mode::Settings || mode_ == Mode::MiniConsoleMenu || loftFriendsVisible();
    if (modalTouchMode) {
        const int ix = static_cast<int>(std::lround(ev.x));
        const int iy = static_cast<int>(std::lround(ev.y));
        if (ev.kind == Kind::Cancel) {
            resetTouchDrag();
            return true;
        }
        if (ev.kind == Kind::Down) {
            touchDragActive_ = true;
            touchDragFinger_ = ev.fingerId;
            touchDragStartX_ = ix;
            touchDragStartY_ = iy;
            touchDragLastY_ = iy;
            touchDragAccumY_ = 0;
            touchDragScrolled_ = false;
            if (mode_ == Mode::Faq) {
                const int sidePad = compact43_ ? 264 : 48;
                const int boxW = kVirtualW - sidePad * 2;
                const int listW = std::clamp(boxW * 37 / 100, 300, 480);
                touchDragFaqZone_ = (ix <= sidePad + 16 + listW) ? 1 : 2;
            } else {
                touchDragFaqZone_ = 0;
            }
            return true;
        }
        if (ev.kind == Kind::Motion) {
            if (!touchDragActive_ || touchDragFinger_ != ev.fingerId) return false;
            if ((mode_ == Mode::AvatarEditor || mode_ == Mode::Design) && colorPickerOpen_) {
                return handlePointer(ix, iy, true, 0);
            }
            const int dy = iy - touchDragLastY_;
            if (!touchDragScrolled_ &&
                (std::abs(iy - touchDragStartY_) > 16 || std::abs(ix - touchDragStartX_) > 16)) {
                touchDragScrolled_ = true;
            }
            if (touchDragScrolled_ && dy != 0) {
                touchDragLastY_ = iy;
                if (mode_ == Mode::AvatarEditor && !colorPickerOpen_) {
                    ScopedAvatarVis avVisScope(map_, onlineAccount_, std::as_const(lastSnapshot_)["avatarHiddenItems"]);
                    const ui::Rect box = avatarModalRect(kVirtualW, kVirtualH);
                    const int maxScroll = std::max(0, avatarGalleryTotalHeight() - (box.h - 90));
                    avatarScrollOffset_ = std::clamp(avatarScrollOffset_ - dy, 0, maxScroll);
                    secondaryDirty_ = true;
                    return true;
                }
                if (mode_ == Mode::Faq) {
                    if (touchDragFaqZone_ == 1) {
                        faqListScrollPx_ = std::clamp(faqListScrollPx_ - dy, 0, faqMaxListScrollPx_);
                    } else {
                        faqAnswerScrollPx_ = std::clamp(faqAnswerScrollPx_ - dy, 0, faqMaxAnswerScrollPx_);
                    }
                    secondaryDirty_ = true;
                    return true;
                }
                touchDragAccumY_ += dy;
                while (std::abs(touchDragAccumY_) >= 40) {
                    const int step = touchDragAccumY_ > 0 ? 1 : -1;
                    touchDragAccumY_ -= step * 40;
                    if (mode_ == Mode::Inventory && !carryingActive_ && !confirmSellOpen_) {
                        auto inv = collectInventoryItems(map_);
                        if (!inv.empty()) {
                            invFocusIdx_ = std::clamp(invFocusIdx_ - step, 0, static_cast<int>(inv.size()) - 1);
                            secondaryDirty_ = true;
                        }
                    } else {
                        handlePointer(touchDragStartX_, touchDragStartY_, false, step);
                    }
                }
                return true;
            }
            return true;
        }
        if (ev.kind == Kind::Up) {
            if (!touchDragActive_ || touchDragFinger_ != ev.fingerId) return false;
            const bool scrolled = touchDragScrolled_;
            resetTouchDrag();
            if (!scrolled) return handlePointer(ix, iy, true, 0);
            return true;
        }
        return true;
    }
    if (mode_ != Mode::Explore || waitingForAccount_ || !hasLoftVirtualPad()) return false;
    if (ev.kind == Kind::Cancel) {
        touchMoveFinger_.reset();
        return false;
    }

    const int x = static_cast<int>(ev.x);
    const int y = static_cast<int>(ev.y);
    const bool movingFinger = touchMoveFinger_ == ev.fingerId;
    if (movingFinger || (ev.kind == Kind::Down && pointInRect(x, y, kTouchMove))) {
        if (movingFinger && ev.kind == Kind::Up) {
            touchMoveFinger_.reset();
        } else if (!touchMoveFinger_ || movingFinger) {
            touchMoveFinger_ = ev.fingerId;
            touchMoveX_ = (ev.x - (kTouchMove.x + kTouchMove.w / 2)) / 105.0f;
            touchMoveY_ = (ev.y - (kTouchMove.y + kTouchMove.h / 2)) / 105.0f;
            const float length = std::hypot(touchMoveX_, touchMoveY_);
            const float scale = length < 0.18f ? 0.0f : 1.0f / std::max(1.0f, length);
            touchMoveX_ *= scale;
            touchMoveY_ *= scale;
        }
        return true;
    }
    if (ev.kind != Kind::Down) return false;
    if (pointInRect(x, y, kTouchInteract)) {
        if (focusedRoomTv()) confirmRoomTv();
        else if (loftGuestMap_) interactGuestRoom();
        else interactNearest();
        return true;
    }
    if (pointInRect(x, y, kTouchMenu)) {
        setMode(Mode::StartMenu);
        return true;
    }
    return false;
}

void LoftScreen::handlePointerUp(int x, int y) {
    if (mode_ == Mode::TcgGame) {
        tcgUi_.handlePointerUp(x, y);
        syncTcgState();
    }
}

void LoftScreen::typeFriendText(std::string& target, std::string_view utf8, size_t maxLen) {
    size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 == '\b' || b0 == 0x7Fu) {
            popLastUtf8Codepoint(target);
            ++i;
            continue;
        }
        if (b0 == '\r' || b0 == '\n') {
            ++i;
            continue;
        }
        size_t cpLen = 1;
        if ((b0 & 0xE0u) == 0xC0u) cpLen = 2;
        else if ((b0 & 0xF0u) == 0xE0u) cpLen = 3;
        else if ((b0 & 0xF8u) == 0xF0u) cpLen = 4;
        if (i + cpLen > utf8.size()) break;
        if (target.size() + cpLen <= maxLen) {
            target.append(utf8.data() + i, cpLen);
        }
        i += cpLen;
    }
    secondaryDirty_ = true;
}

std::vector<int> LoftScreen::filteredLoftFriendIndices() const {
    std::vector<int> out;
    out.reserve(loftFriends_.size());
    const std::string q = toLowerAsciiSimple(friendFilterQuery_);
    for (int i = 0; i < static_cast<int>(loftFriends_.size()); ++i) {
        if (!q.empty() && toLowerAsciiSimple(loftFriends_[static_cast<size_t>(i)].gamertag).find(q) == std::string::npos) {
            continue;
        }
        out.push_back(i);
    }
    return out;
}

int LoftScreen::visibleFilteredFriendCount() const {
    return static_cast<int>(filteredLoftFriendIndices().size());
}

void LoftScreen::openAddFriendModal() {
    addFriendModalOpen_ = true;
    addFriendQuery_.clear();
    addFriendResults_.clear();
    addFriendPortraits_.clear();
    addFriendStatus_ = loftText("Busque pelo nome do jogador no Loft.");
    addFriendSearching_ = false;
    addFriendFocus_ = 0;
    addFriendFirst_ = 0;
    secondaryDirty_ = true;
}

void LoftScreen::submitAddFriendSearch() {
    if (addFriendQuery_.empty()) {
        addFriendStatus_ = loftText("Digite um nome para buscar jogadores.");
        return;
    }
    addFriendSearching_ = true;
    addFriendStatus_ = loftText("Buscando...");
    if (onSearchLoftPlayers) onSearchLoftPlayers(addFriendQuery_);
    secondaryDirty_ = true;
}

void LoftScreen::setLoftPlayerSearchResults(std::vector<LoftPlayerSearchResult> results, std::string error) {
    addFriendSearching_ = false;
    addFriendResults_ = std::move(results);
    addFriendPortraits_.clear();
    addFriendPortraits_.reserve(addFriendResults_.size());
    for (const auto& p : addFriendResults_) {
        addFriendPortraits_.push_back(LoftRenderer::renderAvatarSprite(p.avatar, Facing::Down, 42));
    }
    addFriendFirst_ = 0;
    if (!error.empty()) {
        addFriendStatus_ = std::move(error);
    } else if (addFriendResults_.empty()) {
        addFriendStatus_ = loftText("Nenhum jogador encontrado.");
    } else {
        addFriendStatus_.clear();
    }
    secondaryDirty_ = true;
}

void LoftScreen::notifyLoftFriendActionResult(bool ok, const std::string& message) {
    if (!message.empty()) showToast(message, 4000);
    if (addFriendModalOpen_ && !message.empty()) addFriendStatus_ = message;
    if (!ok && onRefreshLoftFriends) onRefreshLoftFriends();
    secondaryDirty_ = true;
}

void LoftScreen::setLoftFriends(std::vector<LoftFriendVisit> friends) {
    const auto prevFiltered = filteredLoftFriendIndices();
    const bool focused = loftFriendsVisible() && settingsFocusIdx_ >= 4 &&
                         settingsFocusIdx_ - 4 < static_cast<int>(prevFiltered.size());
    const std::string selected = focused ? loftFriends_[static_cast<size_t>(prevFiltered[static_cast<size_t>(settingsFocusIdx_ - 4)])].xuid : "";
    std::stable_sort(friends.begin(), friends.end(), [](const LoftFriendVisit& a, const LoftFriendVisit& b) {
        if (a.pendingIncoming != b.pendingIncoming) return a.pendingIncoming;
        if (a.invitedYou != b.invitedYou) return a.invitedYou;
        if (a.joinable != b.joinable) return a.joinable;
        if (a.online != b.online) return a.online;
        return a.lastSeenSec > b.lastSeenSec;
    });
    loftFriends_ = std::move(friends);
    loftFriendPortraits_.clear();
    loftFriendPortraits_.reserve(loftFriends_.size());
    for (const auto& friendVisit : loftFriends_) {
        loftFriendPortraits_.push_back(LoftRenderer::renderAvatarSprite(friendVisit.avatar, Facing::Down, 42));
    }
    const auto newFiltered = filteredLoftFriendIndices();
    if (focused) {
        int foundPos = -1;
        for (int i = 0; i < static_cast<int>(newFiltered.size()); ++i) {
            if (loftFriends_[static_cast<size_t>(newFiltered[static_cast<size_t>(i)])].xuid == selected) {
                foundPos = i;
                break;
            }
        }
        settingsFocusIdx_ = foundPos < 0 ? 0 : foundPos + 4;
    }
    const auto box = dualScreen_ ? multiplayerModalRect(1280, 960) : multiplayerModalRect(kVirtualW, kVirtualH);
    const int rows = loftFriendVisibleRows(box);
    const int last = std::max(0, static_cast<int>(newFiltered.size()) - rows);
    loftFriendsFirst_ = std::min(loftFriendsFirst_, last);
    if (loftFriendsVisible() && settingsFocusIdx_ >= 4) {
        const int index = settingsFocusIdx_ - 4;
        loftFriendsFirst_ = std::clamp(loftFriendsFirst_, std::max(0, index - rows + 1), std::min(index, last));
    }
    secondaryDirty_ = true;
}

void LoftScreen::setAllowLoftFriends(bool allowed) {
    allowLoftFriends_ = allowed;
    secondaryDirty_ = true;
}

void LoftScreen::activateLoftFriend(int index) {
    if (index < 0 || index >= static_cast<int>(loftFriends_.size()) || loftRoomWaiting_) return;
    const auto& friendVisit = loftFriends_[static_cast<size_t>(index)];
    if (friendVisit.pendingIncoming) return;
    if (friendVisit.joinable && onJoinLoftFriend) {
        setLoftRoomConnecting(friendVisit.gamertag);
        onJoinLoftFriend(friendVisit.xuid);
        return;
    }
    if (onInviteLoftFriend) {
        onInviteLoftFriend(friendVisit.xuid, friendVisit.gamertag);
        return;
    }
    loftRoomError_ = loftText("O Loft deste amigo está indisponível.");
}

void LoftScreen::notifyLoftRoom(RoomNotice notice, const std::string& name) {
    const auto guest = name.empty() ? std::string(loftText("Visitante")) : name;
    const char* message = nullptr;
    ui::Color color = kTextSecondary;
    switch (notice) {
        case RoomNotice::Joining: message = "%1 está tentando entrar…"; color = kGold; break;
        case RoomNotice::Joined: message = "%1 entrou no Loft."; color = kEmerald; break;
        case RoomNotice::Failed: message = "%1 não conseguiu se conectar."; color = kDanger; break;
        case RoomNotice::Left: message = "%1 saiu do Loft."; break;
        case RoomNotice::Interrupted: message = "%1 perdeu a conexão."; color = kDanger; break;
    }
    showToast(loftFormatText(message,guest),notice == RoomNotice::Joining ? 30000 : 4500);
    roomToastColor_ = color;
}

void LoftScreen::setLoftRoomConnecting(const std::string& hostName) {
    if (roomToastColor_) showToast("");
    loftConnecting_ = hostName.empty() ? loftText("Conectando ao Loft…")
                                      : loftFormatText("Conectando ao Loft de %1…",hostName);
    if (mode_ != Mode::Multiplayer) {
        showToast(loftConnecting_,30000);
        roomToastColor_ = kGold;
    }
    loftRoomError_.clear();
    loftRoomWaiting_ = true;
    secondaryDirty_ = true;
}

void LoftScreen::setLoftRoomStatus(std::string code, bool hosting, std::string error, bool privateRoomActive) {
    if (!loftConnecting_.empty() && toastText_ == loftConnecting_) showToast("");
    loftConnecting_.clear();
    if (!error.empty() && code.empty()) {
        loftRoomCode_.clear();
        loftRoomHosting_ = privateLoftRoomActive_ = false;
        if (mode_ != Mode::Multiplayer) {
            showToast(error,5000);
            roomToastColor_ = kDanger;
        }
    }
    if (error.empty()) {
        if (loftRoomHosting_ && code.empty() && loftRoomWaiting_) enterThroughDoor(avatar_, map_);
        const bool created = hosting && !code.empty() && loftRoomWaiting_ &&
                             loftRoomForm_ == LoftRoomForm::Create;
        loftRoomCode_ = std::move(code);
        privateLoftRoomActive_ = privateRoomActive;
        loftRoomHosting_ = hosting && !loftRoomCode_.empty();
        loftRoomForm_ = LoftRoomForm::None;
        loftRoomPin_.clear();
        loftRoomDraft_.clear();
        if (mode_ == Mode::Multiplayer) {
            settingsFocusIdx_ = 0;
            if (created) setMode(Mode::Explore);
        }
    }
    loftRoomError_ = std::move(error);
    loftRoomWaiting_ = false;
    secondaryDirty_ = true;
}

void LoftScreen::setLoftGuestRoom(const json::Value& room) {
    if (!room["placements"].isArray()) {
        pendingGuestRoom_.reset();
        guestEntryFadeAt_ = 0;
        const bool wasVisiting = loftGuestMap_.has_value();
        guestBroadcastActive_ = false;
        loftGuestMap_.reset();
        if (wasVisiting) {
            pokerObjects_.notifyRoomExit(*this);
            enterThroughDoor(avatar_, map_);
            resetRoomTvFocus();
            roomTvGameChannel_ = false;
            setMode(Mode::Explore);
            if (guestExitFadeAt_) guestExitFadeAt_ = platform::nowMs();
            clearLoftPeerAvatar();
        }
        loftGuestTvFrame_ = {};
        loftGuestRoomTitle_.clear();


        touchMoveFinger_.reset();
        secondaryDirty_ = true;
        return;
    }

    const bool entering = !loftGuestMap_;
    if (entering && !guestEntryFadeAt_) {
        pendingGuestRoom_ = room;
        guestEntryFadeAt_ = platform::nowMs();
        return;
    }
    if (pendingGuestRoom_) {
        pendingGuestRoom_ = room;
        return;
    }
    if (entering) {
        guestExitFadeAt_ = 0;
        resetRoomTvFocus();
        roomTvGameChannel_ = false;
    }
    if (room.has("arcades")) updateArcadeCatalog(room["arcades"]);
    LoftMap guestMap;
    guestMap.placedItems().clear();
    guestMap.inventory().clear();
    guestMap.trophyShowcase().fill(TrophyShowcaseSlot{});
    for (const auto& row : room["placements"].items()) {
        PlacedItem item;
        item.uid = row["instance"].str();
        if (item.uid.empty() || !decodeFurnitureVariantKey(row["item"].str(), item.catalogId,
                                                           item.primaryColor, item.secondaryColor) ||
            !findFurnitureSpec(item.catalogId)) continue;
        item.tx = static_cast<int>(row["x"].asInt());
        item.ty = static_cast<int>(row["y"].asInt());
        item.rot = static_cast<int>(row["rot"].asInt());
        if (item.tx < 0 || item.tx >= guestMap.width() || item.ty < 0 || item.ty >= guestMap.height() ||
            item.rot < 0 || item.rot > (item.catalogId == "game_tcg" ? 5 : isCardGameId(item.catalogId) ? 4 : 3)) continue;
        item.parentUid = row["surface"].str();
        item.onSurface = !item.parentUid.empty();
        item.inRackConsoleSlot = item.onSurface && isConsolePropId(item.catalogId) &&
                                 row["slot"].asString() == kRackConsoleSlot;
        item.usesLeft = static_cast<int>(row["usesLeft"].asInt(-1));
        item.closed = row["closed"].asBool();
        guestMap.placedItems().push_back(std::move(item));
    }
    auto& style = guestMap.roomStyle();
    const auto& payloadStyle = room["style"];
    style.floorPattern = payloadStyle["floorPattern"].str(style.floorPattern);
    style.wallPattern = payloadStyle["wallPattern"].str(style.wallPattern);
    style.windowDecor = payloadStyle["windowDecor"].str(style.windowDecor);
    style.floorColor = static_cast<ui::Color>(payloadStyle["floorColor"].asInt(style.floorColor));
    style.wallColor = static_cast<ui::Color>(payloadStyle["wallColor"].asInt(style.wallColor));
    style.curtainColor = static_cast<ui::Color>(payloadStyle["curtainColor"].asInt(style.curtainColor));
    guestMap.wallet().roomLightOn = payloadStyle["roomLightOn"].asBool(guestMap.wallet().roomLightOn);
    guestMap.rebuildColliders();
    if (entering) {
        loftGuestAvatar_ = LoftAvatar{};
        enterThroughDoor(loftGuestAvatar_, guestMap);
        loftGuestMoveMs_ = 0;
        loftGuestTvFrame_ = {};
        touchMoveFinger_.reset();
        setMode(Mode::Explore);
    } else if (loftGuestAvatar_.isSitting() &&
               !guestMap.findPlacedByUid(loftGuestAvatar_.sittingOnUid())) {
        loftGuestAvatar_.standUp();
    }
    loftGuestMap_ = std::move(guestMap);
    if (entering || room.has("gamertag")) loftGuestRoomTitle_ = room["gamertag"].str();
    if (!entering) {
        reconcileUnoTables();
        if (!focusedRoomTvUid_.empty() && !loftGuestMap_->findPlacedByUid(focusedRoomTvUid_))
            resetRoomTvFocus();
    resetTouchDrag();
    }
    secondaryDirty_ = true;
}

void LoftScreen::requestLeaveGuestRoom() {
    if (onLeaveLoftRoom && !loftRoomWaiting_) {
        loftRoomWaiting_ = true;
        guestExitFadeAt_ = platform::nowMs();
    }
}

void LoftScreen::interactGuestRoom() {
    if (!loftGuestMap_ || loftRoomWaiting_) return;
    if (focusedRoomTv()) {
        confirmRoomTv();
        return;
    }
    const LoftMap& room = *loftGuestMap_;
    if (atMultiplayerDoor(room, loftGuestAvatar_)) {
        requestLeaveGuestRoom();
        return;
    }
    if (loftGuestAvatar_.isSitting()) {
        if (const auto* tv = sofaTv(room, loftGuestAvatar_)) {
            focusRoomTv(*tv);
        } else if (const auto* seat = room.findPlacedByUid(loftGuestAvatar_.sittingOnUid())) {
            openRoomGame(room.gameItemAtSeat(*seat));
        }
        return;
    }
    const auto* target = loftGuestAvatar_.checkInteraction(room, true);
    if (!target) return;
    if (!isRoomTv(*target)) objectEvent(*loftGuestMap_, *target, "interact", {true});
    if (isRoomTv(*target)) {
        focusRoomTv(*target);
    } else if (!openRoomGame(target)) {
        const auto* spec = findFurnitureSpec(target->catalogId);
        if (target->catalogId == "fridge" || target->catalogId == "fridge_slim") {
            static constexpr const char* kFridgeDrinks[] = {
                "drink_soda_cola", "drink_soda_orange", "drink_soda_lime", "drink_soda_blue",
                "drink_juice_orange", "drink_juice_grape", "drink_juice_strawberry", "drink_juice_tropical",
                "drink_energy_neon", "drink_energy_silver", "drink_energy_volt", "drink_energy_blaze",
            };
            const uint32_t seed = static_cast<uint32_t>(platform::nowMs() ^ static_cast<uint64_t>(loftGuestAvatar_.x() * 31.0f));
            const char* drinkId = kFridgeDrinks[seed % (sizeof(kFridgeDrinks) / sizeof(kFridgeDrinks[0]))];
            const FurnitureSpec* drinkSpec = findFurnitureSpec(drinkId);
            const std::string kind = (drinkSpec && !drinkSpec->consumable.kind.empty()) ? drinkSpec->consumable.kind : "soda";
            const ui::Color color = drinkSpec ? drinkSpec->consumable.color : ui::rgba(56, 189, 248);
            if (!loftGuestAvatar_.tryHoldConsumable(drinkId, kind, color)) {
                showToast(loftText("Termine primeiro o que ja esta na sua mao!"));
                return;
            }
            const std::string verb = (drinkSpec && !drinkSpec->consumable.verb.empty())
                                         ? drinkSpec->consumable.verb
                                         : loftText(drinkSpec ? drinkSpec->name : "uma bebida gelada");
            showToast(std::string(loftText("Voce pegou ")) + verb + loftText(" na geladeira!"));
            return;
        }
        if (spec && spec->consumable.enabled) {
            if (!loftGuestAvatar_.tryHoldConsumable(target->catalogId, spec->consumable.kind, spec->consumable.color)) {
                showToast(loftText("Termine primeiro o que ja esta na sua mao!"));
                return;
            }
            const std::string uid = target->uid;
            const std::string cat = target->catalogId;
            const int tx = target->tx;
            const int ty = target->ty;
            int remain = 0;
            if (PlacedItem* mut = loftGuestMap_->findPlacedByUid(uid)) {
                if (mut->usesLeft > 0) {
                    mut->usesLeft -= 1;
                } else if (mut->usesLeft < 0 && spec->consumable.maxUses > 0) {
                    mut->usesLeft = spec->consumable.maxUses - 1;
                }
                remain = mut->usesLeft;
                if (remain <= 0) {
                    auto& items = loftGuestMap_->placedItems();
                    items.erase(std::remove_if(items.begin(), items.end(),
                                               [&](const PlacedItem& p) { return p.uid == uid; }),
                                items.end());
                    loftGuestMap_->rebuildColliders();
                }
            }
            auto gc = json::Value::object();
            gc.set("seq", ++guestConsumeSeq_);
            gc.set("uid", uid);
            gc.set("cat", cat);
            gc.set("tx", tx);
            gc.set("ty", ty);
            pendingGuestConsume_ = std::move(gc);
            if (remain > 0) {
                const std::string verb = spec->consumable.verb.empty() ? loftText(spec->name) : spec->consumable.verb;
                showToast(std::string(loftText("Voce pegou ")) + verb + "! (" + loftCountText("%1 restante", "%1 restantes", remain) + ")");
            } else {
                showToast(std::string(loftText("Voce pegou a ultima porcao de ")) + loftText(spec->name) + "!");
            }
            return;
        }
        if (spec && spec->seatCount > 0) sitInRoom(room, loftGuestAvatar_, *target);
    }
}

void LoftScreen::handleGuestRoomInput(const ui::NavInput& nav) {
    if (nav.options) {
        setMode(Mode::StartMenu);
        return;
    }
    if (loftRoomWaiting_) return;
    ui::NavInput movement = nav;
    if (touchMoveFinger_ && hasLoftVirtualPad()) {
        movement.stickX = touchMoveX_;
        movement.stickY = touchMoveY_;
    }
    if (handleRoomTvInput(movement)) return;
    if (nav.accept && !roomTvMovement(movement)) {
        interactGuestRoom();
        return;
    }
    if (nav.square && pokerObjects_.seatedAtPokerTable(*this)) {
        pokerObjects_.openWalletModal(*this);
        return;
    }
    float dt = 1.0f / 60.0f;
    if (nav.nowMs > 0 && loftGuestMoveMs_ > 0) {
        dt = nav.nowMs > loftGuestMoveMs_
            ? std::min(0.05f, static_cast<float>(nav.nowMs - loftGuestMoveMs_) / 1000.0f)
            : 0.0f;
    }
    loftGuestMoveMs_ = nav.nowMs;
    if (dt > 0.0f) loftGuestAvatar_.update(dt, movement, *loftGuestMap_);
}

std::vector<const PlacedItem*> LoftScreen::playingTables() const {
    if (!showMatchIndicators()) return {};
    std::vector<const PlacedItem*> tables;
    const auto& room = visualLoftMap();
    for (const auto& item : room.placedItems()) {
        if (!activeUnoGame(item) && !(item.catalogId == "game_poker" && pokerObjects_.active(roomObjectKey(item)))) continue;
        if (const auto* table = room.findPlacedByUid(item.parentUid)) tables.push_back(table);
    }
    return tables;
}

static std::unordered_map<std::string, uint8_t> seatedSides(
    const LoftMap& room, const LoftAvatar& local, const std::vector<const LoftPeerAvatar*>& peers) {
    std::unordered_map<std::string, uint8_t> sides;
    auto add = [&](float x, float y) {
        for (const auto& chair : room.placedItems()) {
            if (!isSingleSeatId(chair.catalogId)) continue;
            const auto pos = sofaSeatWorldPos(chair,0);
            if (std::abs(pos.x-x)>=1.1f || std::abs(pos.y-y)>=1.1f) continue;
            const auto* game = room.gameItemAtSeat(chair);
            if (!game || (game->catalogId != "game_uno" && game->catalogId != "game_poker")) break;
            constexpr uint8_t bits[] = {kTableSideSouth,kTableSideWest,kTableSideNorth,kTableSideEast};
            const int side = tableChair(room,&chair,roomObjectKey(*game));
            if (side >= 0) { sides[game->parentUid] |= bits[side]; return; }
        }
        const auto adj = room.findAdjacentRoundTableSide(x, y);
        if (adj.gameCatalogId == "game_uno") return;
        if (!adj.tableUid.empty() && adj.sideBit) sides[adj.tableUid] |= adj.sideBit;
    };
    if (local.isSitting()) add(local.x(), local.y());
    for (const auto* peer:peers) if (peer->sitting) add(peer->x, peer->y);
    return sides;
}

void LoftScreen::renderGuestRoom(ui::Canvas& canvas, float nowSec) {
    const LoftMap& guestMap = *loftGuestMap_;
    float zoom = compact43_ ? kNormalZoom * 1.40f : kNormalZoom;
    const float roomWidth = static_cast<float>(guestMap.width() * guestMap.tileWidth());
    const float roomHeight = static_cast<float>(guestMap.height() * guestMap.tileHeight());
    const float wallY = -2.2f * guestMap.tileHeight();
    const float centerX = canvas.width() * 0.5f;
    const float centerY = canvas.height() * 0.5f;
    const float halfWidth = (compact43_ ? canvas.height() * (2.0f / 3.0f) : centerX) / zoom;
    const float halfHeight = centerY / zoom;
    const auto focus = [](float position, float min, float max, float halfSpan) {
        if (max - min <= halfSpan * 2) return (min + max) * 0.5f;
        return std::clamp(position, min + halfSpan, max - halfSpan);
    };
    float x = cameraTopLeftXForFocus(focus(loftGuestAvatar_.x(), 0, roomWidth, halfWidth), centerX, zoom);
    float y = cameraTopLeftYForFocus(focus(loftGuestAvatar_.y(), wallY, roomHeight, halfHeight), centerY, zoom);
    const auto* tv = roomTvCameraTarget();
    if (tv) applyRoomTvCamera(canvas, *tv, x, y, zoom);
    const char* action = "";
    if (mode_ == Mode::Explore && !loftRoomWaiting_ && !tv) {
        if (atMultiplayerDoor(guestMap, loftGuestAvatar_)) {
            action = loftText("Sair da sala");
        } else if (loftGuestAvatar_.isSitting()) {
            if (sofaTv(guestMap, loftGuestAvatar_)) action = loftText("Assistir ou jogar");
            else if (const auto* seat = guestMap.findPlacedByUid(loftGuestAvatar_.sittingOnUid());
                     seat && !guestMap.gameAtSeat(*seat).empty()) action = loftText("Jogar");
        } else if (const auto* target = loftGuestAvatar_.checkInteraction(guestMap, true)) {
            if (isRoomTv(*target)) action = loftText("Assistir ou jogar");
            else if (isSofaId(target->catalogId)) action = loftText("Sentar no sofá");
            else if (roomGameMode(target->catalogId)) action = loftText("Jogar");
            else if (isSingleSeatId(target->catalogId)) action = loftText("Sentar na cadeira");
            else if (target->catalogId == "fridge" || target->catalogId == "fridge_slim") action = loftText("Pegar bebida");
            else if (const auto* spec = findFurnitureSpec(target->catalogId); spec && spec->consumable.enabled) {
                action = (spec->consumable.kind == "food") ? loftText("Comer") : loftText("Beber");
            }
        }
    }
    const ui::Image* frame = nullptr;
    if (!roomTvGameChannel_) {
        const auto& cloud = loftGuestTvFrame_.px.empty() ? hostHomeFrame_ : loftGuestTvFrame_;
        if (!cloud.px.empty()) frame = &cloud;
    }
    const char* channel = focusedRoomTv() && tv->usesLeft > 0
        ? loftText(roomTvGameChannel_ ? "Videogame" : "Cloud Gaming") : nullptr;
    bool informational = false;
    auto prompt = unoPrompt(informational);
    if (prompt.empty()) prompt = pokerObjects_.prompt(*this, informational);
    if (!prompt.empty()) action = prompt.c_str();
    const auto peers = visiblePeers();
    const auto sides = seatedSides(guestMap, loftGuestAvatar_, peers);
    const auto stakesUids = pokerObjects_.activeStakesTableUids(*this);
    const auto chipBubble = pokerObjects_.privateChipBubbleText(*this);
    ui::Rect bubbleRect{};
    GhostPlacementPreview guestGhost{};
    const bool guestInvOpen = (mode_ == Mode::Inventory);
    if (guestInvOpen && carryingActive_ && !carryingCatalogId_.empty()) {
        const auto res = guestMap.canPlaceItem(carryingCatalogId_, carryingTx_, carryingTy_, carryingRot_,
                                               loftGuestAvatar_.x(), loftGuestAvatar_.y());
        guestGhost.active = true;
        guestGhost.catalogId = carryingCatalogId_;
        guestGhost.tx = carryingTx_;
        guestGhost.ty = carryingTy_;
        guestGhost.rot = carryingRot_;
        guestGhost.valid = res.ok;
        guestGhost.onSurface = res.onSurface;
        guestGhost.primaryColor = carryingPrimaryColor_;
        guestGhost.secondaryColor = carryingSecondaryColor_;
        guestGhost.usesLeft = carryingUsesLeft_;
    }
    renderer_.renderRoom(canvas, fonts_, guestMap, loftGuestAvatar_, guestMap.roomStyle(), map_.avatarConfig(),
                         x, y, zoom, nowSec, guestInvOpen, guestGhost, &sides, guestInvOpen, nullptr,
                         mode_ == Mode::Explore,
                         frame, nullptr, action, tv, channel, watchAvailable(), playingTables(), peers, informational,
                         &stakesUids, chipBubble.empty() ? nullptr : &chipBubble, &bubbleRect);
    pokerObjects_.setChipBubbleRect(bubbleRect);
}

void LoftScreen::submitLoftRoomForm() {
    if (loftRoomWaiting_ || loftRoomForm_ == LoftRoomForm::None) return;
    const bool joining = loftRoomForm_ == LoftRoomForm::Join;
    if (joining && loftRoomDraft_.size() != kLoftRoomCodeLength) {
        loftRoomError_ = loftText("Digite os 6 dígitos do código.");
        loftRoomEditingPin_ = false;
        return;
    }
    if (!loftRoomPin_.empty() && loftRoomPin_.size() < kLoftRoomPinMin) {
        loftRoomError_ = loftText("O PIN deve ter de 4 a 8 dígitos.");
        loftRoomEditingPin_ = true;
        return;
    }
    if ((joining && !onJoinLoftRoom) || (!joining && !onCreateLoftRoom)) return;
    loftRoomError_.clear();
    loftRoomWaiting_ = true;
    if (joining) {
        setLoftRoomConnecting({});
        onJoinLoftRoom(loftRoomDraft_, loftRoomPin_);
    }
    else onCreateLoftRoom(loftRoomPin_);
}

bool LoftScreen::wantsTextInput() const {
    return (mode_ == Mode::Feedback && !pendingFeedback_) ||
           (mode_ == Mode::Settings && avatarNameEditOpen_ && !pendingAvatarName_) ||
           (mode_ == Mode::Multiplayer && (addFriendModalOpen_ ||
                                           (loftFriendsVisible() && settingsFocusIdx_ == 2) ||
                                           (loftRoomForm_ != LoftRoomForm::None && !loftRoomWaiting_))) ||
           (mode_ == Mode::TcgGame && tcgUi_.wantsTextInput());
}

void LoftScreen::typeText(std::string_view utf8) {
    if (mode_ == Mode::Feedback && !pendingFeedback_) {
        typeFeedbackText(utf8);
    } else if (mode_ == Mode::Settings && avatarNameEditOpen_ && !pendingAvatarName_) {
        typeAvatarNameText(utf8);
    } else if (mode_ == Mode::Multiplayer && addFriendModalOpen_) {
        if (utf8.find('\n') != std::string_view::npos || utf8.find('\r') != std::string_view::npos) {
            typeFriendText(addFriendQuery_, utf8, 24);
            submitAddFriendSearch();
        } else {
            typeFriendText(addFriendQuery_, utf8, 24);
        }
    } else if (mode_ == Mode::Multiplayer && loftFriendsVisible() && settingsFocusIdx_ == 2) {
        typeFriendText(friendFilterQuery_, utf8, 24);
        loftFriendsFirst_ = 0;
    } else if (mode_ == Mode::Multiplayer && loftRoomForm_ != LoftRoomForm::None && !loftRoomWaiting_) {
        loftRoomError_.clear();
        auto& text = loftRoomEditingPin_ ? loftRoomPin_ : loftRoomDraft_;
        const auto max = loftRoomEditingPin_ ? kLoftRoomPinMax : kLoftRoomCodeLength;
        for (const char ch : utf8) {
            if (ch == '\n') {
                submitLoftRoomForm();
                break;
            } else if (ch == '\b') {
                if (!text.empty()) text.pop_back();
            } else if (text.size() < max && kLoftRoomDigits.find(ch) != std::string_view::npos) {
                text.push_back(ch);
            }
        }
        secondaryDirty_ = true;
    } else if (mode_ == Mode::TcgGame) {
        tcgUi_.typeText(utf8);
    }
}

bool LoftScreen::handlePointer(int x, int y, bool clicked, int wheelDelta, int mouseButton) {
    return handlePointerInCanvas(x, y, clicked, kVirtualW, kVirtualH, wheelDelta, mouseButton);
}

bool LoftScreen::handlePointerInCanvas(int x, int y, bool clicked, int cw, int ch, int wheelDelta, int mouseButton) {
    const bool pointerChanged = !unoPointer_;
    unoPointer_ = true;
    if (gifts_.hasOverlay()) {
        return gifts_.handleOverlayPointer(*this, x, y, clicked, cw, ch);
    }
    if (pokerObjects_.hasOverlay()) {
        return pokerObjects_.handleOverlayPointer(*this, x, y, clicked, cw, ch);
    }
    if (mode_ == Mode::Explore && clicked && pokerObjects_.seatedAtPokerTable(*this) && pokerObjects_.hitChipBubble(x, y)) {
        pokerObjects_.openWalletModal(*this);
        return true;
    }
    if (clicked && onlineAccount_ && goldCounterRect_.w > 0 && pointInRect(x, y, goldCounterRect_) &&
        (mode_ == Mode::Explore || mode_ == Mode::StartMenu || mode_ == Mode::Shop || mode_ == Mode::Inventory)) {
        openSupportProject();
        return true;
    }
    if (mode_ == Mode::UnoGame && unoExitOpen_) {
        if (!dualScreen_ && clicked) clickUnoExit(x,y,cw,ch);
        return true;
    }
    if (mode_ == Mode::UnoGame && !clicked) return pointerChanged;
    if (roomPlay_.watch) {
        if (clicked) {
            ui::NavInput input;
            input.back = true;
            roomInput(input);
        }
        return true;
    }
    if (clicked || wheelDelta != 0) secondaryDirty_ = true;
    if (loftGuestMap_ && mode_ == Mode::Explore) {
        return false;
    }
    if (waitingForAccount_) {
        if (clicked) {
            const ui::Rect card{(cw - 760) / 2, (ch - 300) / 2, 760, 300};
            const ui::Rect backBtn{card.x + (card.w - 240) / 2, card.y + card.h - 74, 240, 46};
            if (pointInRect(x, y, backBtn)) {
                wantsClose_ = true;
                return true;
            }
        }
        return false;
    }
    if (mouseButton == 3 && clicked) {
        if (mode_ == Mode::TcgGame) {
            const bool handled = tcgUi_.handlePointer(x, y, true, 0, 3);
            syncTcgState();
            if (tcgUi_.consumeExitRequest()) setMode(Mode::Explore);
            return handled;
        }
        if (mode_ == Mode::Inventory && carryingActive_) {
            ui::NavInput nav{};
            nav.r1 = true;
            handleInput(nav);
            return true;
        }
        return false;
    }
    if (mode_ != Mode::TcgGame && tcgUi_.isOnlineReadyCheckOpen()) {
        if (tcgUi_.handleGlobalOnlinePointer(x, y, clicked)) {
            if (tcgUi_.screen() == tcg::TcgScreen::DuelArena) {
                mode_ = Mode::TcgGame;
            }
            return true;
        }
    }
    if (wheelDelta != 0) {
        if (mode_ == Mode::TcgGame) {
            const bool handled = tcgUi_.handlePointer(x, y, false, wheelDelta);
            syncTcgState();
            return handled;
        }
        if (mode_ == Mode::AvatarEditor && !colorPickerOpen_) {
            ScopedAvatarVis avVisScope(map_, onlineAccount_, std::as_const(lastSnapshot_)["avatarHiddenItems"]);
            const ui::Rect box = avatarModalRect(cw, ch);
            const int viewportH = box.h - 90;
            const int maxScroll = std::max(0, avatarGalleryTotalHeight() - viewportH);
            avatarScrollOffset_ = std::clamp(avatarScrollOffset_ - wheelDelta * 96, 0, maxScroll);
            return true;
        }
        if (loftFriendsVisible()) {
            const auto box = multiplayerModalRect(cw, ch);
            if (!pointInRect(x, y, loftFriendViewport(box))) return false;
            const int rows = loftFriendVisibleRows(box);
            const int count = visibleFilteredFriendCount();
            loftFriendsFirst_ = std::clamp(loftFriendsFirst_ - wheelDelta, 0, std::max(0, count - rows));
            if (settingsFocusIdx_ >= 4 && count > 0) {
                settingsFocusIdx_ = std::clamp(settingsFocusIdx_, loftFriendsFirst_ + 4,
                                               std::min(count, loftFriendsFirst_ + rows) + 3);
            }
            return true;
        }
        if (mode_ == Mode::Shop) {
            const ui::Rect box = shopModalRect(cw, ch);
            const auto tabRects = computeShopTabRects(box, fonts_);
            const ShopGridLayout G = computeShopGridLayout(box, tabRects);
            const auto items = filterShopItems(shopTab_, onlineAccount_, std::as_const(lastSnapshot_)["shopHiddenItems"]);
            const int totalRows = (static_cast<int>(items.size()) + G.cols - 1) / G.cols;
            const int maxRowScroll = std::max(0, totalRows - G.visibleRows);
            shopScrollOffset_ = std::clamp(shopScrollOffset_ - wheelDelta, 0, maxRowScroll);
            if (!items.empty()) {
                const int minIdx = shopScrollOffset_ * G.cols;
                const int maxIdx = std::min(static_cast<int>(items.size()) - 1,
                                            (shopScrollOffset_ + G.visibleRows) * G.cols - 1);
                shopItemIdx_ = std::clamp(shopItemIdx_, minIdx, maxIdx);
            }
            return true;
        }
        ui::NavInput nav{};
        if (wheelDelta > 0) nav.up = true;
        else nav.down = true;
        if (mode_ == Mode::AvatarEditor || mode_ == Mode::Cart) {
            handleInput(nav);
            return true;
        }
        if (mode_ == Mode::Faq) {
            const bool isSec = (cw <= 1280 && dualScreen_);
            const int sidePad = isSec ? 18 : (compact43_ ? 264 : 48);
            const int boxW = cw - sidePad * 2;
            const int listW = std::clamp(boxW * 37 / 100, 300, 480);
            if (x <= sidePad + 16 + listW) {
                faqListScrollPx_ = std::clamp(faqListScrollPx_ - wheelDelta * 64, 0, faqMaxListScrollPx_);
            } else {
                faqAnswerScrollPx_ = std::clamp(faqAnswerScrollPx_ - wheelDelta * 72, 0, faqMaxAnswerScrollPx_);
            }
            secondaryDirty_ = true;
            return true;
        }
        return false;
    }

    if (!clicked) {
        if (mode_ == Mode::TcgGame) {
            return tcgUi_.handlePointer(x, y, false, 0);
        }
        if (mode_ == Mode::StartMenu) {
            ui::Rect box = startMenuRect(cw, ch, compact43_);
            const int listY = box.y + 48;
            const int rowH = 52;
            for (int i = 0; i < LoftMenuCount; ++i) {
                ui::Rect r{box.x + 12, listY + i * rowH, box.w - 24, rowH - 4};
                if (pointInRect(x, y, r)) {
                    if (startMenuIdx_ != i) { startMenuIdx_ = i; return true; }
                    return false;
                }
            }
        } else if (mode_ == Mode::DailyWheel) {
            const DailyWheelLayout L = computeDailyWheelLayout(cw, ch);
            const int prev = dailySpinFocusBtn_;
            if (pointInRect(x, y, L.spinBtn)) dailySpinFocusBtn_ = 0;
            else if (pointInRect(x, y, L.closeBtn)) dailySpinFocusBtn_ = 1;
            return dailySpinFocusBtn_ != prev;
        } else if (mode_ == Mode::Inventory) {
            if (confirmSellOpen_) {
                const ui::Rect mbox = sellConfirmModalRect(cw, ch);
                const ui::Rect cancelBtn{mbox.x + 28, mbox.y + mbox.h - 72, (mbox.w - 72) / 2, 48};
                const ui::Rect confirmBtn{cancelBtn.x + cancelBtn.w + 16, cancelBtn.y, cancelBtn.w, 48};
                const int prev = confirmSellFocusBtn_;
                if (pointInRect(x, y, cancelBtn)) confirmSellFocusBtn_ = 0;
                else if (pointInRect(x, y, confirmBtn)) confirmSellFocusBtn_ = 1;
                return confirmSellFocusBtn_ != prev;
            }
            ui::Rect box = inventoryDrawerRect(cw, ch, map_.inventory().size());
            if (!pointInRect(x, y, box)) {
                if (carryingActive_) {
                    return updateCarryTileFromScreen(x, y);
                }
                return false;
            }
            if (pointInRect(x, y, box)) {
                auto inv = collectInventoryItems(map_);
                const int listY = box.y + 74;
                const int rowH = (box.w >= 700) ? 124 : 44;
                const int listH = box.h - 146;
                const int maxRows = std::max(1, listH / rowH);
                const int start = std::clamp(invFocusIdx_ - maxRows / 2, 0, std::max(0, static_cast<int>(inv.size()) - maxRows));
                for (int i = 0; i < maxRows && start + i < static_cast<int>(inv.size()); ++i) {
                    ui::Rect r{box.x + 12, listY + i * rowH, box.w - 24, rowH - 4};
                    if (pointInRect(x, y, r)) {
                        if (invFocusIdx_ != start + i) { invFocusIdx_ = start + i; return true; }
                        return false;
                    }
                }
            }
        } else if (mode_ == Mode::Shop) {
            ui::Rect box = shopModalRect(cw, ch);
            if (pointInRect(x, y, box)) {
                const auto tabRects = computeShopTabRects(box, fonts_);
                auto items = filterShopItems(shopTab_, onlineAccount_, std::as_const(lastSnapshot_)["shopHiddenItems"]);
                const int count = static_cast<int>(items.size());
                const ShopGridLayout G = computeShopGridLayout(box, tabRects);
                for (int r = 0; r < G.visibleRows; ++r) {
                    for (int c = 0; c < G.cols; ++c) {
                        const int idx = (shopScrollOffset_ + r) * G.cols + c;
                        if (idx >= count) break;
                        if (pointInRect(x, y, shopGridCardRect(G, r, c))) {
                            if (shopItemIdx_ != idx) { shopItemIdx_ = idx; return true; }
                            return false;
                        }
                    }
                }
            }
        } else if (mode_ == Mode::MiniConsoleMenu) {
            ui::Rect box = miniConsoleModalRect(cw, ch);
            for (int i = 0; i < 4; ++i) {
                ui::Rect row{box.x + 28, box.y + 102 + i * 96, box.w - 56, 80};
                if (pointInRect(x, y, row)) {
                    if (miniConsoleIdx_ != i) { miniConsoleIdx_ = i; return true; }
                    return false;
                }
            }
        }
        return false;
    }

    switch (mode_) {
        case Mode::StartMenu: {
            ui::Rect box = startMenuRect(cw, ch, compact43_);
            if (!pointInRect(x, y, box)) {
                setMode(Mode::Explore);
                return true;
            }
            int listY = box.y + 48;
            int rowH = 52;
            for (int i = 0; i < LoftMenuCount; ++i) {
                ui::Rect r{box.x + 12, listY + i * rowH, box.w - 24, rowH - 4};
                if (pointInRect(x, y, r)) {
                    startMenuIdx_ = i;
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
            }
            return true;
        }

        case Mode::Inventory: {
            if (confirmSellOpen_) {
                const ui::Rect mbox = sellConfirmModalRect(cw, ch);
                if (!pointInRect(x, y, mbox)) {
                    confirmSellOpen_ = false;
                    confirmSellKey_.clear();
                    confirmSellFocusBtn_ = 0;
                    return true;
                }
                ui::Rect cancelBtn, confirmBtn;
                sellConfirmButtons(mbox, cancelBtn, confirmBtn);
                if (pointInRect(x, y, cancelBtn)) {
                    confirmSellFocusBtn_ = 0;
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
                if (pointInRect(x, y, confirmBtn)) {
                    confirmSellFocusBtn_ = 1;
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
                return true;
            }

            ui::Rect box = inventoryDrawerRect(cw, ch, map_.inventory().size());
            if (!pointInRect(x, y, box)) {
                if (carryingActive_) {
                    updateCarryTileFromScreen(x, y);
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
                return false;
            }

            auto inv = collectInventoryItems(map_);
            int listY = box.y + 74;
            int rowH = (box.w >= 700) ? 124 : 44;
            int listH = box.h - 146;
            int maxRows = std::max(1, listH / rowH);
            int start = std::clamp(invFocusIdx_ - maxRows / 2, 0, std::max(0, static_cast<int>(inv.size()) - maxRows));
            for (int i = 0; i < maxRows && start + i < static_cast<int>(inv.size()); ++i) {
                ui::Rect r{box.x + 12, listY + i * rowH, box.w - 24, rowH - 4};
                if (pointInRect(x, y, r)) {
                    invFocusIdx_ = start + i;
                    if (!carryingActive_) {
                        ui::NavInput nav{};
                        nav.accept = true;
                        handleInput(nav);
                    }
                    return true;
                }
            }
            if (!carryingActive_ && !inv.empty()) {
                ui::Rect sellBtn = inventorySellBtnRect(box);
                if (pointInRect(x, y, sellBtn)) {
                    ui::NavInput nav{};
                    nav.square = true;
                    handleInput(nav);
                    return true;
                }
            }
            ui::Rect btn = inventoryPickupBtnRect(box);
            if (carryingActive_ && pointInRect(x, y, btn)) {
                carryingActive_ = false;
                carryingInventoryKey_.clear();
                carryingCatalogId_.clear();
                carryingPrimaryColor_ = 0;
                carryingSecondaryColor_ = 0;
                carryingUsesLeft_ = -1;
                return true;
            }
            return true;
        }

        case Mode::Design: {
            ui::Rect box = designDrawerRect(cw, ch);
            if (!pointInRect(x, y, box)) return false;

            if (colorPickerOpen_) {
                auto applyPicked = [&]() {
                    if (ui::Color* cp = designColorPtrForSlot(draftRoomStyle_, colorPickerTargetSec_)) {
                        *cp = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
                    }
                };
                const int barX = box.x + 36;
                const int barW = box.w - 72;
                for (int row = 0; row < 3; ++row) {
                    ui::Rect barR{barX, box.y + 170 + row * 94 + 30, barW, 44};
                    if (pointInRect(x, y, barR)) {
                        colorPickerRow_ = row;
                        const float t = std::clamp(
                            static_cast<float>(x - barR.x) / static_cast<float>(std::max(1, barR.w - 1)), 0.0f, 1.0f);
                        if (row == 0) colorPickerH_ = t * 360.0f;
                        else if (row == 1) colorPickerS_ = t * 100.0f;
                        else colorPickerL_ = 10.0f + t * 85.0f;
                        return true;
                    }
                }
                const int btnW = (box.w - 52) / 2;
                ui::Rect okBtn{box.x + 20, box.y + box.h - 70, btnW, 48};
                ui::Rect cancelBtn{okBtn.x + btnW + 12, okBtn.y, btnW, 48};
                if (pointInRect(x, y, okBtn)) {
                    applyPicked();
                    colorPickerOpen_ = false;
                    return true;
                }
                if (pointInRect(x, y, cancelBtn)) {
                    if (ui::Color* cp = designColorPtrForSlot(draftRoomStyle_, colorPickerTargetSec_)) {
                        *cp = colorPickerBackup_;
                    }
                    colorPickerOpen_ = false;
                    return true;
                }
                return true;
            }

            for (int rowIdx = 0; rowIdx < kDesignCategoryRowCount; ++rowIdx) {
                const ui::Rect rowR = designRowRect(box, rowIdx);
                if (!pointInRect(x, y, rowR)) continue;
                const auto& def = kDesignRows[static_cast<size_t>(rowIdx)];
                const auto& opts = designOptionsForKind(def.kind);
                const int nOpts = static_cast<int>(opts.size());
                const AvatarUnifiedRowLayout U = computeAvatarUnifiedRowLayout(rowR, AvatarRowKind::CategoryWithColor, nOpts, 0);

                for (int i = 0; i < nOpts; ++i) {
                    const ui::Rect cardR{U.cardX0 + i * (U.cardW + U.cardGap), U.stripY, U.cardW, U.cardH};
                    if (pointInRect(x, y, cardR)) {
                        designSectionIdx_ = rowIdx;
                        designColIdx_ = i;
                        if (std::string* field = designStyleFieldForKind(draftRoomStyle_, def.kind)) {
                            *field = opts[static_cast<size_t>(i)].id;
                        }
                        return true;
                    }
                }
                for (int i = 0; i < 16; ++i) {
                    const int c = i % kColorSwatchColumns;
                    const int r = i / kColorSwatchColumns;
                    const ui::Rect swR{U.colorX0 + c * (U.swW + U.swGapX),
                                       U.stripY + r * (U.swH + U.swGapY),
                                       U.swW, U.swH};
                    if (pointInRect(x, y, swR)) {
                        designSectionIdx_ = rowIdx;
                        designColIdx_ = nOpts + i;
                        if (ui::Color* cp = designColorPtrForSlot(draftRoomStyle_, def.colorSlot)) {
                            *cp = kRichPalette[static_cast<size_t>(i)].color;
                        }
                        return true;
                    }
                }
                if (pointInRect(x, y, U.hslBtn)) {
                    designSectionIdx_ = rowIdx;
                    designColIdx_ = nOpts + 16;
                    if (ui::Color* cp = designColorPtrForSlot(draftRoomStyle_, def.colorSlot)) {
                        colorPickerOpen_ = true;
                        colorPickerTargetSec_ = def.colorSlot;
                        colorPickerRow_ = 0;
                        colorPickerBackup_ = *cp;
                        rgbToHsl(*cp, colorPickerH_, colorPickerS_, colorPickerL_);
                    }
                    return true;
                }
            }

            ui::Rect footerBtn{box.x + 16, box.y + box.h - 68, box.w - 32, 50};
            if (pointInRect(x, y, footerBtn)) {
                designSectionIdx_ = kDesignSaveRowIdx;
                commitDesignOrOpenCart();
                return true;
            }
            return true;
        }

        case Mode::Shop: {
            ui::Rect box = shopModalRect(cw, ch);
            if (!pointInRect(x, y, box)) {
                setMode(Mode::Explore);
                return true;
            }
            const auto tabRects = computeShopTabRects(box, fonts_);
            for (int t = 0; t < kShopTabCount; ++t) {
                if (pointInRect(x, y, tabRects[static_cast<size_t>(t)])) {
                    setShopTab(t);
                    return true;
                }
            }
            auto items = filterShopItems(shopTab_, onlineAccount_, std::as_const(lastSnapshot_)["shopHiddenItems"]);
            const int count = static_cast<int>(items.size());
            const ShopGridLayout G = computeShopGridLayout(box, tabRects);
            const int totalRows = (count > 0) ? ((count + G.cols - 1) / G.cols) : 0;
            shopScrollOffset_ = std::clamp(shopScrollOffset_, 0, std::max(0, totalRows - G.visibleRows));
            for (int r = 0; r < G.visibleRows; ++r) {
                for (int c = 0; c < G.cols; ++c) {
                    const int idx = (shopScrollOffset_ + r) * G.cols + c;
                    if (idx >= count) break;
                    if (pointInRect(x, y, shopGridCardRect(G, r, c))) {
                        shopItemIdx_ = idx;
                        ui::NavInput nav{};
                        nav.accept = true;
                        handleInput(nav);
                        return true;
                    }
                }
            }
            return true;
        }

        case Mode::ShopPreview: {
            ui::Rect box = shopPreviewModalRect(cw, ch);
            if (!pointInRect(x, y, box)) {
                ui::NavInput nav{};
                nav.back = true;
                handleInput(nav);
                return true;
            }
            const FurnitureSpec* fSpec = (previewKind_ == "furn") ? findFurnitureSpec(previewItemId_) : nullptr;
            const int channels = fSpec ? fSpec->colorChannels : 0;
            const bool canSpin = fSpec && (isSofaId(fSpec->id) || isChairId(fSpec->id) || isRugId(fSpec->id));
            const auto& itemPalette = fSpec ? furniturePresetPaletteForItem(fSpec->id) : outfitPresetPalette();
            const int rightX = box.x + 28 + 464 + 32;
            const int rightW = box.x + box.w - rightX - 28;

            // Optional spin button inside preview box bottom-right
            if (canSpin) {
                ui::Rect spinBtn{box.x + 28 + 464 - 118, box.y + box.h - 28 - 44, 106, 34};
                if (pointInRect(x, y, spinBtn)) {
                    previewRot_ = (previewRot_ + 1) % 4;
                    return true;
                }
            }

            // Inline HSL slider click handling inside ShopPreview
            if (colorPickerOpen_) {
                const int ch = std::clamp(colorPickerTargetSec_ - 10, 0, 1);
                ui::Color* colPtr = (ch == 0) ? &previewPrimaryColor_ : &previewSecondaryColor_;
                const int panelY = box.y + 188;
                const int barX = rightX + 16;
                const int barW = rightW - 32;
                for (int row = 0; row < 3; ++row) {
                    ui::Rect sliderHit{barX, panelY + 58 + row * 68, barW, 44};
                    if (pointInRect(x, y, sliderHit)) {
                        colorPickerRow_ = row;
                        const float t = std::clamp((x - static_cast<float>(barX)) / static_cast<float>(std::max(1, barW)), 0.0f, 1.0f);
                        if (row == 0) colorPickerH_ = t * 360.0f;
                        else if (row == 1) colorPickerS_ = t * 100.0f;
                        else colorPickerL_ = 12.0f + t * 80.0f;
                        *colPtr = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
                        return true;
                    }
                }
                ui::Rect okBtn{rightX, panelY + 266, (rightW - 12) / 2, 42};
                ui::Rect cancelBtn{okBtn.x + okBtn.w + 12, okBtn.y, okBtn.w, 42};
                if (pointInRect(x, y, okBtn)) {
                    colorPickerOpen_ = false;
                    return true;
                }
                if (pointInRect(x, y, cancelBtn)) {
                    *colPtr = colorPickerBackup_;
                    colorPickerOpen_ = false;
                    return true;
                }
                return true;
            }

            // Color channel swatches (1 or 2 channels)
            for (int ch = 0; ch < channels; ++ch) {
                ui::Rect card = shopPreviewChannelCardRect(box, ch);
                ui::Color* colPtr = (ch == 0) ? &previewPrimaryColor_ : &previewSecondaryColor_;
                for (int col = 0; col < 18; ++col) {
                    ui::Rect sw = shopPreviewSwatchRect(card, col);
                    if (pointInRect(x, y, sw)) {
                        previewColorRow_ = ch;
                        previewColorCol_ = col;
                        if (col == 17) {
                            ui::NavInput nav{};
                            nav.square = true;
                            handleInput(nav);
                        } else {
                            *colPtr = (col == 0) ? 0u : itemPalette[static_cast<size_t>(col - 1)].color;
                        }
                        return true;
                    }
                }
            }

            ui::Rect buyBtn{rightX, box.y + box.h - 86, (rightW - 16) / 2, 52};
            ui::Rect backBtn{buyBtn.x + buyBtn.w + 16, buyBtn.y, buyBtn.w, 52};
            if (pointInRect(x, y, buyBtn)) {
                previewColorRow_ = channels;
                ui::NavInput nav{};
                nav.accept = true;
                handleInput(nav);
                return true;
            }
            if (pointInRect(x, y, backBtn)) {
                ui::NavInput nav{};
                nav.back = true;
                handleInput(nav);
                return true;
            }
            return true;
        }

        case Mode::AvatarEditor: {
            ScopedAvatarVis avVisScope(map_, onlineAccount_, std::as_const(lastSnapshot_)["avatarHiddenItems"]);
            ui::Rect box = avatarModalRect(cw, ch);
            if (!pointInRect(x, y, box)) return false;

            const AvatarLeftLayout L = computeAvatarLeftLayout(box);
            if (pointInRect(x, y, L.rotL)) {
                previewFacing_ = rotateFacing(previewFacing_, -1);
                return true;
            }
            if (pointInRect(x, y, L.rotR)) {
                previewFacing_ = rotateFacing(previewFacing_, 1);
                return true;
            }
            if (!colorPickerOpen_) {
                for (int i = 0; i < static_cast<int>(kSkinPalette.size()); ++i) {
                    if (pointInRect(x, y, L.skinSwatch[i])) {
                        avatarSectionIdx_ = kAvatarSkinRowIdx;
                        avatarColIdx_ = i;
                        draftAvatarCfg_.skinColor = kSkinPalette[static_cast<size_t>(i)].color;
                        return true;
                    }
                }
                if (pointInRect(x, y, L.skinHslBtn)) {
                    avatarSectionIdx_ = kAvatarSkinRowIdx;
                    avatarColIdx_ = static_cast<int>(kSkinPalette.size());
                    colorPickerOpen_ = true;
                    colorPickerTargetSec_ = 0;
                    colorPickerRow_ = 0;
                    colorPickerBackup_ = draftAvatarCfg_.skinColor;
                    rgbToHsl(draftAvatarCfg_.skinColor, colorPickerH_, colorPickerS_, colorPickerL_);
                    return true;
                }
                if (pointInRect(x, y, L.saveBtn)) {
                    avatarSectionIdx_ = kAvatarSaveRowIdx;
                    commitAvatarOrOpenCart();
                    return true;
                }
            }

            const int rightX = L.pane.x + L.pane.w + 22;
            const int rightW = box.x + box.w - rightX - 24;
            const int listY = box.y + 66;
            const int listH = box.h - 90;

            if (colorPickerOpen_) {
                auto applyPicked = [&]() {
                    if (ui::Color* cp = avatarColorPtrForSlot(draftAvatarCfg_, colorPickerTargetSec_)) {
                        *cp = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
                    }
                };
                const int barX = rightX + 18;
                const int barW = rightW - 36;
                for (int row = 0; row < 3; ++row) {
                    ui::Rect barR{barX, listY + 104 + row * 94, barW, 42};
                    if (pointInRect(x, y, barR)) {
                        colorPickerRow_ = row;
                        const float t = std::clamp(static_cast<float>(x - barR.x) / static_cast<float>(std::max(1, barR.w - 1)), 0.0f, 1.0f);
                        if (row == 0) colorPickerH_ = t * 360.0f;
                        else if (row == 1) colorPickerS_ = t * 100.0f;
                        else colorPickerL_ = 10.0f + t * 85.0f;
                        applyPicked();
                        return true;
                    }
                }
                ui::Rect okBtn{rightX, box.y + box.h - 74, rightW, 50};
                if (pointInRect(x, y, okBtn)) {
                    applyPicked();
                    colorPickerOpen_ = false;
                    return true;
                }
                return true;
            }

            // Direct hit-test on EVERY visible unified category row (Thumbnails Left | Colors & HSL Right)
            const int contentW = rightW - 18;
            if (x >= rightX && x < rightX + contentW && y >= listY && y < listY + listH) {
                for (int rowIdx = 0; rowIdx < kAvatarGalleryRowCount; ++rowIdx) {
                    const auto& def = kAvatarRows[static_cast<size_t>(rowIdx)];
                    const int categoryH = avatarCategoryHeight(rowIdx);
                    if (categoryH <= 0) continue;
                    const int ry = listY + avatarRowTopY(rowIdx) - avatarScrollOffset_;
                    const ui::Rect rowR{rightX, ry, contentW, categoryH};
                    if (!pointInRect(x, y, rowR)) continue;

                    const auto opts = avatarOptionsForCategory(def.category);
                    const int nOpts = static_cast<int>(opts.size());
                    const AvatarUnifiedRowLayout U = computeAvatarUnifiedRowLayout(
                        rowR, def.kind, nOpts, kAvatarCardsPerLine);

                    for (int i = 0; i < nOpts; ++i) {
                        if (pointInRect(x, y, avatarStyleCardRect(U, i))) {
                            avatarSectionIdx_ = rowIdx;
                            avatarColIdx_ = i;
                            const std::string& chosenId = opts[static_cast<size_t>(i)]->id;
                            if (std::string* field = avatarStyleFieldForCategory(draftAvatarCfg_, def.category)) {
                                *field = chosenId;
                                if (std::string_view(def.category) == "costume" && isFullCostumeOutfit(chosenId)) {
                                    if (!map_.isOutfitColorUnlocked(chosenId, draftAvatarCfg_.outfitColor)) {
                                        const ui::Color santaRed = ui::rgba(220, 38, 38);
                                        if (map_.isOutfitColorUnlocked(chosenId, santaRed)) {
                                            draftAvatarCfg_.outfitColor = santaRed;
                                        } else {
                                            ui::Color pick = santaRed;
                                            for (const auto& sw : outfitPresetPalette()) {
                                                if (map_.isOutfitColorUnlocked(chosenId, sw.color)) {
                                                    pick = sw.color;
                                                    break;
                                                }
                                            }
                                            draftAvatarCfg_.outfitColor = pick;
                                        }
                                    }
                                }
                            }
                            ensureAvatarRowInView(rowIdx, avatarColIdx_, listH, avatarScrollOffset_);
                            return true;
                        }
                    }

                    // 2. Color swatches (8x2) + Cor Livre HSL on the right
                    if (def.kind == AvatarRowKind::CategoryWithColor) {
                        for (int i = 0; i < 16; ++i) {
                            const int c = i % kColorSwatchColumns;
                            const int r = i / kColorSwatchColumns;
                            const ui::Rect swR{U.colorX0 + c * (U.swW + U.swGapX),
                                               U.stripY + r * (U.swH + U.swGapY),
                                               U.swW, U.swH};
                            if (pointInRect(x, y, swR)) {
                                avatarSectionIdx_ = rowIdx;
                                avatarColIdx_ = nOpts + i;
                                if (std::string_view(def.category) == "costume" &&
                                    !isFullCostumeOutfit(draftAvatarCfg_.outfitStyle) && !opts.empty()) {
                                    draftAvatarCfg_.outfitStyle = opts[0]->id;
                                }
                                if (ui::Color* cp = avatarColorPtrForSlot(draftAvatarCfg_, def.colorSlot)) {
                                    *cp = avatarPaletteForSlot(def.colorSlot)[static_cast<size_t>(i)].color;
                                }
                                ensureAvatarRowInView(rowIdx, avatarColIdx_, listH, avatarScrollOffset_);
                                return true;
                            }
                        }
                        if (pointInRect(x, y, U.hslBtn)) {
                            avatarSectionIdx_ = rowIdx;
                            avatarColIdx_ = nOpts + 16;
                            if (std::string_view(def.category) == "costume" &&
                                !isFullCostumeOutfit(draftAvatarCfg_.outfitStyle) && !opts.empty()) {
                                draftAvatarCfg_.outfitStyle = opts[0]->id;
                            }
                            if (ui::Color* cp = avatarColorPtrForSlot(draftAvatarCfg_, def.colorSlot)) {
                                colorPickerOpen_ = true;
                                colorPickerTargetSec_ = def.colorSlot;
                                colorPickerRow_ = 0;
                                colorPickerBackup_ = *cp;
                                rgbToHsl(*cp, colorPickerH_, colorPickerS_, colorPickerL_);
                            }
                            return true;
                        }
                    }
                }
            }
            return true;
        }

        case Mode::Cart: {
            ui::Rect box = cartModalRect(cw, ch, cart_.size());
            if (!pointInRect(x, y, box)) {
                setMode(cartReturnMode_);
                return true;
            }
            ui::Rect buyBtn{box.x + 28, box.y + box.h - 78, box.w - 56, 52};
            if (pointInRect(x, y, buyBtn)) {
                cartFocusIdx_ = static_cast<int>(cart_.size());
                ui::NavInput nav{};
                nav.accept = true;
                handleInput(nav);
                return true;
            }
            return true;
        }

        case Mode::TrophyWall: {
            ui::Rect box = trophyModalRect(cw, ch);
            if (!pointInRect(x, y, box)) {
                saveProfile();
                setMode(Mode::Explore);
                return true;
            }
            const int slotW = (box.w - 56 - 5 * 12) / 6;
            for (int i = 0; i < 6; ++i) {
                ui::Rect sr{box.x + 28 + i * (slotW + 12), box.y + 84, slotW, 198};
                if (pointInRect(x, y, sr)) {
                    trophySlotIdx_ = i;
                    return true;
                }
            }
            const auto& pool = defaultEarnedTrophiesPool();
            ui::Rect poolBox{box.x + 28, box.y + 304, box.w - 56, box.h - 332};
            int dotX = poolBox.x + 24;
            int dotY = poolBox.y + poolBox.h - 36;
            for (int i = 0; i < static_cast<int>(pool.size()); ++i) {
                ui::Rect chip{dotX, dotY, 130, 22};
                if (pointInRect(x, y, chip)) {
                    trophyPoolIdx_ = i;
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
                dotX += 138;
                if (dotX + 130 > poolBox.x + poolBox.w - 20) break;
            }
            return true;
        }

        case Mode::UnoGame: {
            ui::Rect box = unoModalRect(kVirtualW, kVirtualH, compact43_);
            if (!pointInRect(x, y, box)) return false;

            const int localSeat = unoLocalSeat();
            if (localSeat < 0) {
                if (pointInRect(x, y, unoExitRect(box.x + box.w)) || (uno().isGameOver() && pointInRect(x,y,unoChoiceRect(cw,ch,true,true)))) setMode(Mode::Explore);
                return true;
            }
            if (uno().isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle) {
                if (pointInRect(x, y, unoChoiceRect(cw,ch,true,true)))
                    setMode(Mode::Explore);
                else if (pointInRect(x, y, unoChoiceRect(cw,ch,false,true))) {
                    if (unoTableActive()) restartUnoTable();
                    else resetUnoUiState(true);
                }
                return true;
            }

            if (!unoTableActive() && pointInRect(x, y, unoNewGameRect(box.x + box.w))) {
                ui::NavInput nav{};
                nav.triangle = true;
                handleInput(nav);
                unoPointer_ = true;
                return true;
            }
            if (pointInRect(x, y, unoExitRect(box.x + box.w))) {
                requestUnoExit();
                return true;
            }
            if (unoWildPickerOpen_) {
                const int trayW = 620;
                const int trayX = box.x + (box.w - trayW) / 2;
                const int trayY = box.h / 2 - 42;
                for (int ci = 0; ci < 4; ++ci) {
                    ui::Rect cr{trayX + 18 + ci * 148, trayY + 26, 136, 46};
                    if (pointInRect(x, y, cr)) {
                        unoWildColorFocus_ = ci;
                        ui::NavInput nav{};
                        nav.accept = true;
                        handleInput(nav);
                        unoPointer_ = true;
                        return true;
                    }
                }
                unoWildPickerOpen_ = false;
                unoWildPendingCardIdx_ = -1;
                return true;
            }

            const auto deckRect = unoDeckRect(box,dualScreen_);
            if (pointInRect(x, y, deckRect) || pointInRect(x, y, unoBuyLabelRect(deckRect))) {
                activateUnoDraw();
                return true;
            }
            if (!prepareUnoPointerTurn()) return true;

            const auto& hand = uno().getHand(localSeat);
            const int handCount = static_cast<int>(hand.size());
            const UnoHandGeom HG = computeUnoHandGeom(box, handCount);
            for (int i = handCount - 1; i >= 0; --i) {
                ui::Rect cr{HG.startX + i * HG.step, HG.baseY - 28, HG.cardW, HG.cardH + 28};
                if (pointInRect(x, y, cr)) {
                    unoHandIdx_ = i;
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    unoPointer_ = true;
                    return true;
                }
            }
            return true;
        }

        case Mode::RackTv: {
            const ui::Rect panel = rackTvPanel(cw, ch);
            if (!pointInRect(x, y, panel)) setMode(Mode::Explore);
            else for (int index = 0; index < 3; ++index) {
                if (pointInRect(x, y, rackTvRow(panel, index))) {
                    activateRackTvOption(index);
                    break;
                }
            }
            return true;
        }

        case Mode::MiniConsoleMenu: {
            ui::Rect box = miniConsoleModalRect(cw, ch);
            if (!pointInRect(x, y, box)) {
                setMode(Mode::Explore);
                return true;
            }
            for (int i = 0; i < 4; ++i) {
                ui::Rect row{box.x + 28, box.y + 102 + i * 96, box.w - 56, 80};
                if (pointInRect(x, y, row)) {
                    miniConsoleIdx_ = i;
                    setMode(i == 0 ? Mode::UnoGame : (i == 1 ? Mode::PokerGame : (i == 2 ? Mode::KartGame : Mode::TcgGame)));
                    return true;
                }
            }
            return true;
        }

        case Mode::PokerGame: {
            const bool handled = pokerUi().handlePointer(x, y, clicked, wheelDelta);
            pokerObjects_.settle(*this);
            if (pokerUi().consumeExitRequest()) {
                setMode(Mode::Explore);
            }
            return handled;
        }

        case Mode::KartGame: {
            const bool handled = kartUi_.handlePointer(x, y, clicked, wheelDelta);
            KartStyle updatedStyle;
            if (kartUi_.consumeStyleChanged(updatedStyle)) {
                map_.kartStyle() = updatedStyle;
                saveProfile();
            }
            awardKartVictoryIfNeeded();
            if (kartUi_.consumeExitRequest()) {
                setMode(Mode::Explore);
            }
            return handled;
        }

        case Mode::TcgGame: {
            int tx = x;
            int ty = y;
            if (tcgUi_.isSupportOnly() && cw < kVirtualW) {
                tx = x + (kVirtualW - cw) / 2;
                ty = y + (kVirtualH - ch) / 2;
            }
            const bool handled = tcgUi_.handlePointer(tx, ty, clicked, wheelDelta, mouseButton);
            syncTcgState();
            if (tcgUi_.consumeExitRequest()) {
                setMode(std::exchange(tcgReturnMode_, Mode::Explore));
            }
            return handled;
        }

        case Mode::Multiplayer: {
            if (addFriendModalOpen_) {
                const ui::Rect modal = addFriendModalRect(cw, ch);
                if (!pointInRect(x, y, modal)) {
                    addFriendModalOpen_ = false;
                    return true;
                }
                if (pointInRect(x, y, addFriendInputRect(modal))) {
                    addFriendFocus_ = 0;
                    if (platform::systemKeyboardAvailable() && !addFriendImeOpen_) {
                        addFriendImeOpen_ = platform::openSystemKeyboard(loftText("Adicionar amigo"), addFriendQuery_, 24);
                    }
                    return true;
                }
                if (pointInRect(x, y, addFriendSearchBtnRect(modal))) {
                    addFriendFocus_ = 1;
                    submitAddFriendSearch();
                    return true;
                }
                const int rows = addFriendVisibleRows(modal);
                const int count = static_cast<int>(addFriendResults_.size());
                const int first = std::min(addFriendFirst_, std::max(0, count - rows));
                for (int row = 0; row < rows && first + row < count; ++row) {
                    const ui::Rect rr = addFriendResultRow(modal, row);
                    if (pointInRect(x, y, rr)) {
                        addFriendFocus_ = first + row + 2;
                        auto& p = addFriendResults_[static_cast<size_t>(first + row)];
                        if (p.relation == "none" && onAddLoftFriend) {
                            p.relation = "outgoing";
                            onAddLoftFriend(p.xuid);
                        } else if (p.relation == "incoming" && onRespondLoftFriend) {
                            p.relation = "friend";
                            onRespondLoftFriend(p.xuid, true);
                        }
                        return true;
                    }
                }
                return true;
            }
            const bool form = loftRoomForm_ != LoftRoomForm::None;
            const bool active = !loftRoomCode_.empty();
            const ui::Rect box = multiplayerModalRect(cw, ch, form ? MultiplayerLayout::RoomForm
                                                                   : MultiplayerLayout::Friends);
            if (!pointInRect(x, y, box)) {
                handleInput(ui::NavInput{.back = true});
                return true;
            }
            if (loftRoomWaiting_) return true;
            if (form) {
                const bool joining = loftRoomForm_ == LoftRoomForm::Join;
                if (pointInRect(x, y, loftRoomFieldRect(box, true, joining))) loftRoomEditingPin_ = true;
                if (joining && pointInRect(x, y, loftRoomFieldRect(box, false, joining))) {
                    loftRoomEditingPin_ = false;
                }
                for (size_t key = 0; key < kLoftRoomDigits.size(); ++key) {
                    if (pointInRect(x, y, loftRoomKeyRect(box, static_cast<int>(key)))) {
                        loftRoomKey_ = static_cast<int>(key);
                        typeText(kLoftRoomDigits.substr(key, 1));
                        return true;
                    }
                }
                if (pointInRect(x, y, loftRoomActionRect(box, 0))) typeText("\b");
                if (pointInRect(x, y, loftRoomActionRect(box, 1))) submitLoftRoomForm();
                return true;
            }
            if (active) {
                const auto leaveBtn = loftRoomLandingActionRect(box, 1);
                if (pointInRect(x, y, leaveBtn)) {
                    settingsFocusIdx_ = 0;
                    handleInput(ui::NavInput{.accept = true});
                    return true;
                }
            } else {
                for (int option = 0; option < 2; ++option) {
                    if (pointInRect(x, y, loftRoomLandingActionRect(box, option))) {
                        settingsFocusIdx_ = option;
                        handleInput(ui::NavInput{.accept = true});
                        return true;
                    }
                }
            }
            if (!friendFilterQuery_.empty() && pointInRect(x, y, friendSearchClearRect(box))) {
                friendFilterQuery_.clear();
                loftFriendsFirst_ = 0;
                settingsFocusIdx_ = 2;
                return true;
            }
            if (pointInRect(x, y, friendSearchRect(box))) {
                settingsFocusIdx_ = 2;
                if (platform::systemKeyboardAvailable() && !friendFilterImeOpen_) {
                    friendFilterImeOpen_ = platform::openSystemKeyboard(loftText("Procurar amigo..."), friendFilterQuery_, 24);
                }
                return true;
            }
            if (pointInRect(x, y, friendAddBtnRect(box))) {
                settingsFocusIdx_ = 3;
                openAddFriendModal();
                return true;
            }
            {
                const auto filtered = filteredLoftFriendIndices();
                const int rows = loftFriendVisibleRows(box);
                const int first = std::min(loftFriendsFirst_, std::max(0, static_cast<int>(filtered.size()) - rows));
                for (int row = 0; row < rows && first + row < static_cast<int>(filtered.size()); ++row) {
                    const ui::Rect rr = loftFriendRow(box, row);
                    if (pointInRect(x, y, rr)) {
                        const int fIdx = filtered[static_cast<size_t>(first + row)];
                        const auto& fv = loftFriends_[static_cast<size_t>(fIdx)];
                        settingsFocusIdx_ = first + row + 4;
                        if (fv.pendingIncoming) {
                            if (pointInRect(x, y, loftFriendAcceptBtn(rr))) {
                                friendRowSubFocus_ = 0;
                                if (onRespondLoftFriend) onRespondLoftFriend(fv.xuid, true);
                            } else if (pointInRect(x, y, loftFriendRejectBtn(rr))) {
                                friendRowSubFocus_ = 1;
                                if (onRespondLoftFriend) onRespondLoftFriend(fv.xuid, false);
                            }
                        } else {
                            activateLoftFriend(fIdx);
                        }
                        break;
                    }
                }
            }
            return true;
        }

        case Mode::Settings: {
            ui::Rect box = settingsModalRect(cw, ch);
            if (!pointInRect(x, y, box)) {
                setMode(Mode::Explore);
                return true;
            }
            ui::Rect toggleRow{box.x + 28, box.y + 76, box.w - 56, 72};
            if (pointInRect(x, y, toggleRow)) {
                settingsFocusIdx_ = 0;
                ui::NavInput nav{};
                nav.accept = true;
                handleInput(nav);
                return true;
            }
            if (pointInRect(x, y, allowLoftFriendsRow(box))) {
                settingsFocusIdx_ = 1;
                handleInput(ui::NavInput{.accept = true});
                return true;
            }
            if (pointInRect(x, y, matchIndicatorsRow(box))) {
                settingsFocusIdx_ = 2;
                handleInput(ui::NavInput{.accept = true});
                return true;
            }
            if (pointInRect(x, y, musicToggleRow(box))) {
                settingsFocusIdx_ = 3;
                handleInput(ui::NavInput{.accept = true});
                return true;
            }
            if (pointInRect(x, y, avatarNameRow(box))) {
                settingsFocusIdx_ = 4;
                handleInput(ui::NavInput{.accept = true});
                return true;
            }
            if (cw <= 1280) {
                ui::Rect sgBtn{box.x + 28, box.y + box.h - 68, box.w - 56, 48};
                if (pointInRect(x, y, sgBtn)) {
                    settingsFocusIdx_ = 5;
                    handleInput(ui::NavInput{.accept = true});
                    return true;
                }
            }
            return true;
        }

        case Mode::Faq: {
            const bool isSec = (cw <= 1280 && dualScreen_);
            const int topPad = isSec ? 84 : (kTopBarH + 18);
            const int botPad = isSec ? 18 : (kBottomHudH + 18);
            const int sidePad = isSec ? 18 : (compact43_ ? 264 : 48);
            const ui::Rect box{sidePad, topPad, cw - sidePad * 2, ch - topPad - botPad};
            if (!pointInRect(x, y, box)) {
                setMode(Mode::Explore);
                return true;
            }
            const int headerH = 66;
            const int btnH = 38;
            const int btnY = box.y + (headerH - btnH) / 2;
            const int closeW = isSec ? 0 : 108;
            const ui::Rect closeBtn{box.x + box.w - 18 - closeW, btnY, closeW, btnH};
            const int refreshW = 132;
            const ui::Rect refreshBtn{(closeW > 0 ? closeBtn.x - 10 : box.x + box.w - 18) - refreshW, btnY, refreshW, btnH};
            if (closeW > 0 && pointInRect(x, y, closeBtn)) {
                setMode(Mode::Explore);
                return true;
            }
            if (pointInRect(x, y, refreshBtn)) {
                if (auto faqFetch = kartSettlementWriter ? kartSettlementWriter : onlineWriter) {
                    faqStore_.syncIfNeeded(lastFaqServerVersion_, faqFetch, true);
                    secondaryDirty_ = true;
                } else {
                    showToast(loftText("Modo offline — exibindo FAQ local."));
                }
                return true;
            }
            const int bodyTop = box.y + headerH + 14;
            const int bodyH = box.h - headerH - 30;
            const int listW = std::clamp(box.w * 37 / 100, 300, 480);
            const ui::Rect listRect{box.x + 16, bodyTop, listW, bodyH};
            if (pointInRect(x, y, listRect)) {
                const auto items = faqStore_.resolvedEntries(ui::language());
                const int rowH = isSec ? 78 : 74;
                const int rowGap = 8;
                const int idx = (y - listRect.y + faqListScrollPx_) / (rowH + rowGap);
                if (idx >= 0 && idx < static_cast<int>(items.size())) {
                    faqSelectedIdx_ = idx;
                    faqAnswerScrollPx_ = 0;
                    secondaryDirty_ = true;
                }
            }
            return true;
        }

        case Mode::Feedback: {
            const bool hasSysKb = platform::systemKeyboardAvailable();
            const FeedbackModalLayout L = computeFeedbackLayout(cw, ch, hasSysKb, compact43_, dualScreen_);
            if (!pointInRect(x, y, L.box)) {
                if (!pendingFeedback_) setMode(Mode::Explore);
                return true;
            }
            if (pendingFeedback_) return true;
            if (pointInRect(x, y, L.l1Pill)) {
                ui::NavInput nav{};
                nav.l1 = true;
                handleInput(nav);
                return true;
            }
            if (pointInRect(x, y, L.r1Pill)) {
                ui::NavInput nav{};
                nav.r1 = true;
                handleInput(nav);
                return true;
            }
            for (int i = 0; i < kFeedbackCategoryCount; ++i) {
                if (pointInRect(x, y, L.categories[static_cast<size_t>(i)])) {
                    feedbackCategoryIdx_ = i;
                    feedbackFocusZone_ = 0;
                    feedbackFocusCol_ = i;
                    return true;
                }
            }
            if (pointInRect(x, y, L.textBox)) {
                if (hasSysKb && dualScreen_) {
                    platform::setSecondaryImeRequest(true, feedbackMessage_, kFeedbackMaxChars);
                } else if (hasSysKb && platform::openSystemKeyboard(loftText("Enviar Feedback"), feedbackMessage_, kFeedbackMaxChars)) {
                    feedbackSystemImeOpen_ = true;
                } else if (!hasSysKb) {
                    feedbackFocusZone_ = 1;
                }
                return true;
            }
            if (!hasSysKb) {
                for (int r = 0; r < kFeedbackOskRows; ++r) {
                    for (int c = 0; c < kFeedbackOskCols; ++c) {
                        if (pointInRect(x, y, L.oskKeys[static_cast<size_t>(r)][static_cast<size_t>(c)])) {
                            feedbackFocusZone_ = r + 1;
                            feedbackFocusCol_ = c;
                            ui::NavInput nav{};
                            nav.accept = true;
                            handleInput(nav);
                            return true;
                        }
                    }
                }
                for (int i = 0; i < kFeedbackUtilCount; ++i) {
                    if (pointInRect(x, y, L.utilButtons[static_cast<size_t>(i)])) {
                        feedbackFocusZone_ = 5;
                        feedbackFocusCol_ = i;
                        ui::NavInput nav{};
                        nav.accept = true;
                        handleInput(nav);
                        return true;
                    }
                }
            }
            for (size_t i = 0; i < L.footerButtons.size(); ++i) {
                if (pointInRect(x, y, L.footerButtons[i])) {
                    feedbackFocusZone_ = 6;
                    feedbackFocusCol_ = static_cast<int>(i);
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
            }
            return true;
        }

        case Mode::DailyWheel: {
            const DailyWheelLayout L = computeDailyWheelLayout(cw, ch);
            const bool busy = (dailySpinPhase_ == DailySpinPhase::Requesting ||
                               dailySpinPhase_ == DailySpinPhase::Spinning);
            if (!pointInRect(x, y, L.box)) {
                if (!busy) setMode(Mode::Explore);
                return true;
            }
            if (!busy && pointInRect(x, y, L.spinBtn)) {
                dailySpinFocusBtn_ = 0;
                triggerDailySpinNow();
                return true;
            }
            if (!busy && pointInRect(x, y, L.closeBtn)) {
                dailySpinFocusBtn_ = 1;
                setMode(Mode::Explore);
                return true;
            }
            return true;
        }

        case Mode::Explore:
            if (faqHeaderBtnRect_.w > 0 && pointInRect(x, y, faqHeaderBtnRect_)) {
                setMode(Mode::Faq);
                return true;
            }
            if (onlineAccount_ && !waitingForAccount_ && dailySpinState_.canSpin && y >= 18 && y <= 58) {
                setMode(Mode::DailyWheel);
                return true;
            }
            return false;
    }

    return false;
}

void LoftScreen::arcadeAccept() {
    const auto hash = arcadeVersion_["sprites"].str();
    if (!arcade::requestImage(hash, true)) return;
    if (arcadeGame_ && arcadeGame_->result() == arcade::Result::Playing) return;
    if (auto definition = arcade::Definition::parse(arcadeVersion_)) {
        arcadeGame_.emplace(*definition);
        arcadeTicks_ = 0;
    }
}

void LoftScreen::renderArcade(ui::Canvas& canvas) {
    const int scale = std::max(1, std::min(canvas.width() / 320, (canvas.height() - 104) / 240));
    const int left = (canvas.width() - scale * 320) / 2;
    const int top = (canvas.height() - scale * 240) / 2;
    const auto mint = ui::rgba(76, 255, 215);
    const auto amber = ui::rgba(255, 159, 81);
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, ui::rgba(9, 9, 29));
    canvas.fillRect({left, top, 320 * scale, 240 * scale}, ui::rgba(17, 16, 48));
    canvas.strokeRect({left, top, 320 * scale, 240 * scale}, ui::rgba(99, 77, 177), 2);
    for (int i = 1; i <= 92; ++i) {
        const int x = left + (i * 71 % 319) * scale;
        const int y = top + (i * i * 17 % 239) * scale;
        canvas.fillRect({x, y, 2, 2}, ui::rgba(132, 133, 209));
    }
    auto centered = [&](const std::string& text, int y, int size, ui::Color color) {
        fonts_.bold.draw(canvas, text, (canvas.width() - fonts_.bold.measure(text, size)) / 2, y, size, color);
    };
    const auto hash = arcadeVersion_["sprites"].str();
    const auto* sprites = arcade::requestImage(hash);
    fonts_.bold.drawTruncated(canvas, arcadeVersion_["name"].str(), left + 12, top - 47, 30, scale * 240, mint);
    fonts_.bold.draw(canvas, "Sair", left + 320 * scale - 80, top - 47, 28, kTextPrimary);
    if (!sprites) {
        centered(arcade::failed(hash) ? "Falha no download · Confirmar para tentar novamente" : "Carregando jogo…",
                 canvas.height() / 2, 30, kTextPrimary);
        return;
    }
    auto entity = [&](arcade::Point p, bool enemy) {
        LoftRenderer::drawScaledSubImage(canvas, *sprites, {enemy ? 32 : 0, 0, 32, 32},
            {left + (p.x - 8) * scale, top + (p.y - 8) * scale, 16 * scale, 16 * scale});
    };
    if (arcadeGame_) {
        const auto& game = *arcadeGame_;
        for (auto enemy : game.enemies()) entity(enemy, true);
        entity(game.player(), false);
        for (const auto& shot : game.shots()) {
            canvas.fillRect({left + shot.position.x * scale - scale, top + (shot.position.y - 2) * scale,
                             scale * 2, scale * 4}, shot.enemy ? amber : mint, 2);
        }
        centered("Pontos  " + std::to_string(game.score()) + "      Vidas  " + std::to_string(game.lives()),
                 top + 8, 26, kTextPrimary);
    }
    if (!arcadeGame_ || arcadeGame_->result() != arcade::Result::Playing) {
        const int mid = canvas.height() / 2;
        canvas.fillRect({left + 15, mid - 110, 320 * scale - 30, 220}, ui::rgba(18, 14, 49, 244), 16);
        if (!arcadeGame_) {
            entity({148, 112}, false);
            entity({172, 112}, true);
        } else {
            centered(arcadeGame_->result() == arcade::Result::Won ? "Vitória!" : "Fim da partida", mid - 72, 48, amber);
        }
        centered("Confirmar para jogar", mid + 24, 32, mint);
    }
    const int footer = top + 240 * scale + 10;
    if (hasLoftVirtualPad()) {
        fonts_.bold.draw(canvas, "←", 410, footer, 30, mint);
        fonts_.bold.draw(canvas, "→", 760, footer, 30, mint);
        fonts_.bold.draw(canvas, "Atirar", 1380, footer, 26, mint);
    } else {
        centered("Direcional • mover      Confirmar • atirar      Voltar • sair", footer, 26, kTextPrimary);
    }
}

void LoftScreen::render(ui::Canvas& canvas, uint64_t nowMs) {
    if (roomPlay_.watch) {
        renderRoomPlay(canvas);
        return;
    }
    if (waitingForAccount_) {
        if (waitingSinceMs_ == 0 && nowMs > 0) {
            waitingSinceMs_ = nowMs;
        }
        canvas.clear(ui::rgba(10, 14, 22));
        canvas.fillCircle(static_cast<float>(kVirtualW) * 0.5f, static_cast<float>(kVirtualH) * 0.5f,
                          320.0f, ui::rgba(56, 189, 248, 18));
        const ui::Rect card{(kVirtualW - 760) / 2, (kVirtualH - 300) / 2, 760, 300};
        canvas.fillRect({card.x + 4, card.y + 8, card.w, card.h}, ui::rgba(4, 8, 16, 175), 18);
        canvas.fillRect(card, kPanelBg, 18);
        canvas.strokeRect(card, kBorderMuted, 2, 18);
        canvas.strokeRect({card.x + 2, card.y + 2, card.w - 4, card.h - 4}, ui::rgba(250, 204, 21, 90), 1, 16);

        const std::string title = loftText("Conectando ao PSBox Loft...");
        fonts_.bold.draw(canvas, title, card.x + (card.w - fonts_.bold.measure(title, 30)) / 2,
                         card.y + 52, 30, kTextPrimary);

        std::string subtitle;
        if (map_.wallet().gamertag.empty()) {
            subtitle = loftText("Aguardando autenticação Xbox Live...");
        } else if (waitingSinceMs_ > 0 && nowMs > waitingSinceMs_ && (nowMs - waitingSinceMs_) > 6000) {
            subtitle = loftText("Servidor indisponível no momento — tentando reconectar...");
        } else {
            subtitle = loftText("Sincronizando sua carteira, móveis e coleção...");
        }
        fonts_.regular.drawTruncated(canvas, subtitle,
                                     card.x + (card.w - std::min(card.w - 64, fonts_.regular.measure(subtitle, 19))) / 2,
                                     card.y + 124, 19, card.w - 64, kTextSecondary);

        const ui::Rect backBtn{card.x + (card.w - 240) / 2, card.y + card.h - 74, 240, 46};
        canvas.fillRect(backBtn, ui::rgba(30, 41, 59, 235), 23);
        canvas.strokeRect(backBtn, kGold, 2, 23);
        const std::string backLabel = ui::formatPromptText(loftText("[O] Voltar"));
        fonts_.bold.draw(canvas, backLabel, backBtn.x + (backBtn.w - fonts_.bold.measure(backLabel, 17)) / 2,
                         fonts_.bold.centeredY(backBtn.y, backBtn.h, 17), 17, kGold);
        return;
    }
    if (!toastText_.empty() && (toastUntilMs_ & kToastPendingFlag)) {
        uint64_t dur = toastUntilMs_ & ~kToastPendingFlag;
        toastUntilMs_ = nowMs + dur;
    }
    if (!toastText_.empty() && !(toastUntilMs_ & kToastPendingFlag) && nowMs >= toastUntilMs_) {
        toastText_.clear();
        toastUntilMs_ = 0;
    }
    if (lastUpdateMs_ == 0 && nowMs > 0) {
        lastUpdateMs_ = nowMs;
    }

    struct RoomFade {
        ui::Canvas& canvas;
        uint64_t start;
        uint64_t now;
        bool leaving;
        ~RoomFade() {
            if (!start) return;
            const float p = std::clamp(float(now >= start ? now - start : 0) / 220.0f, 0.0f, 1.0f);
            canvas.fillRect({0, 0, canvas.width(), canvas.height()},
                            ui::rgba(0, 0, 0, static_cast<uint8_t>(255 * (leaving ? p : 1 - p))));
        }
    } fade{canvas, guestEntryFadeAt_ ? guestEntryFadeAt_ : guestExitFadeAt_, nowMs,
           guestEntryFadeAt_ ? pendingGuestRoom_.has_value() : loftGuestMap_.has_value()};
    const float nowSec = static_cast<float>(nowMs) / 1000.0f;
    canvas.clear(ui::rgba(10, 14, 22));

    const RoomStyle& activeStyle = (mode_ == Mode::Design) ? draftRoomStyle_ : map_.roomStyle();
    const AvatarConfig& activeAvatarCfg = (mode_ == Mode::AvatarEditor) ? draftAvatarCfg_ : map_.avatarConfig();

    GhostPlacementPreview ghost;
    bool showGrid = false;
    if ((mode_ == Mode::Inventory || mode_ == Mode::Explore) && carryingActive_ && !carryingCatalogId_.empty()) {
        const PlacementResult pr = map_.canPlaceItem(carryingCatalogId_, carryingTx_, carryingTy_,
                                                     carryingRot_, avatar_.x(), avatar_.y());
        ghost.active = true;
        ghost.catalogId = carryingCatalogId_;
        ghost.tx = carryingTx_;
        ghost.ty = carryingTy_;
        ghost.rot = carryingRot_;
        ghost.valid = pr.ok;
        ghost.onSurface = pr.onSurface;
        ghost.primaryColor = carryingPrimaryColor_;
        ghost.secondaryColor = carryingSecondaryColor_;
        ghost.usesLeft = carryingUsesLeft_;
        showGrid = true;
    }

    if (mode_ == Mode::ArcadeGame) {
        renderArcade(canvas);
        captureRoomGame(canvas, nowMs);
        return;
    }
    if (mode_ == Mode::KartGame) {
        // PSBox Kart runs in true edge-to-edge Full Screen (1920x1080) for maximum Mode-7 visibility & retro immersion!
        kartUi_.render(canvas, fonts_, nowSec);
        captureRoomGame(canvas, nowMs);
        renderGoldHud(canvas, nowMs, GoldHud::CreditsOnly);
        renderToast(canvas);
        return;
    }

    if (mode_ == Mode::TcgGame && !(dualScreen_ && tcgUi_.isSupportOnly())) {
        // PSBox TCG runs in true edge-to-edge Full Screen (1920x1080) like PSBox Kart!
        tcgUi_.render(canvas, fonts_, nowSec);
        captureRoomGame(canvas, nowMs);
        // Single unified Gold HUD overlay: shown ONLY on screens where Gold can be spent/earned via selling (BoosterShop, Album, Support)!
        const bool showGoldBalance =
            tcgUi_.screen() == tcg::TcgScreen::BoosterShop ||
            tcgUi_.screen() == tcg::TcgScreen::Album ||
            tcgUi_.isSupportOnly();
        renderGoldHud(canvas, nowMs, showGoldBalance ? GoldHud::BoosterShop : GoldHud::CreditsOnly);
        renderToast(canvas);
        return;
    }

    if (mode_ == Mode::PokerGame) {
        // PSBox Poker runs in true edge-to-edge Full Screen (1920x1080) with diegetic table HUD!
        pokerUi().render(canvas, fonts_, nowSec);
        captureRoomGame(canvas, nowMs);
        renderGoldHud(canvas, nowMs, GoldHud::CreditsOnly);
        if (!dualScreen_ && pokerObjects_.hasOverlay()) {
            pokerObjects_.renderOverlay(*this, canvas, fonts_);
        }
        if (!pokerUi().engine().isMatchOver()) renderToast(canvas);
        return;
    }

    if (mode_ == Mode::UnoGame) {
        // PSBox UM runs in true edge-to-edge Full Screen (1920x1080) with diegetic table HUD!
        renderUnoModal(canvas, nowSec);
        captureRoomGame(canvas, nowMs);
        renderGoldHud(canvas, nowMs, GoldHud::CreditsOnly);
        if (!uno().isGameOver() || unoAnim_.phase != UnoAnimPhase::Idle) renderToast(canvas);
        return;
    }

    bool dailyWheelScrimApplied = false;
    const bool useDailyWheelBgCache = (mode_ == Mode::DailyWheel && !loftGuestMap_ && !dualScreen_);
    if (useDailyWheelBgCache) {
        auto& bg = dailyWheelBackdropCache();
        const int bw = canvas.bufferWidth();
        const int bh = canvas.bufferHeight();
        const bool roomLight = map_.wallet().roomLightOn;
        if (bg.valid && bg.bw == bw && bg.bh == bh && bg.compact43 == compact43_ &&
            bg.roomLightOn == roomLight && bg.px.size() == static_cast<size_t>(bw) * static_cast<size_t>(bh)) {
            std::memcpy(canvas.data(), bg.px.data(), bg.px.size() * sizeof(uint32_t));
            dailyWheelScrimApplied = true;
        }
    }

    if (dailyWheelScrimApplied) {
        // Dimmed Loft backdrop already copied from cache for DailyWheel
    } else if (loftGuestMap_) {
        renderGuestRoom(canvas, nowSec);
    } else {
        const bool inventoryOpen = mode_ == Mode::Inventory;
        const auto* pickup = inventoryOpen && !carryingActive_ && !confirmSellOpen_ ? nearestPickupItem() : nullptr;
        if (pickup && pickupBlocked(*pickup)) pickup = nullptr;
        if (compact43_) {
            // Skip the off-screen 16:9 sidebars on 4:3 handhelds (saves ~25% CPU fill & lighting work)
            canvas.setClip({240, 0, 1440, 1080});
        }
        float roomX = cameraX_;
        float roomY = cameraY_;
        float roomZoom = cameraZoom_;
        const auto* tv = roomTvCameraTarget();
        if (tv) applyRoomTvCamera(canvas, *tv, roomX, roomY, roomZoom);
        const char* action = nullptr;
        if (!tv && mode_ == Mode::Explore) {
            if (atMultiplayerDoor(map_, avatar_)) action = loftText("Sair da sala");
            else if (sofaTv(map_, avatar_)) action = loftText("Assistir ou jogar");
        }
        const char* channel = focusedRoomTv()
            ? loftText(roomTvGameChannel_ ? "Videogame"
                                          : (launchWaitingOnTv_ ? "Fila de espera" : "Cloud Gaming"))
            : nullptr;
        bool informational = false;
        auto prompt = unoPrompt(informational);
        if (prompt.empty()) prompt = pokerObjects_.prompt(*this, informational);
        if (!prompt.empty()) action = prompt.c_str();
        const auto peers = visiblePeers();
        const auto activeTableSides = seatedSides(map_, avatar_, peers);
        const auto stakesUids = pokerObjects_.activeStakesTableUids(*this);
        const auto chipBubble = pokerObjects_.privateChipBubbleText(*this);
        const bool isSoloRoom = loftRoomCode_.empty() && !privateLoftRoomActive_ && !loftGuestMap_;
        const int doorGiftCount = isSoloRoom ? gifts_.pendingCount() : 0;
        if (!action && gifts_.atSoloDoorGift(*this)) {
            static std::string sGiftPrompt;
            sGiftPrompt = gifts_.prompt(*this);
            action = sGiftPrompt.c_str();
        }
        ui::Rect bubbleRect{};
        renderer_.renderRoom(canvas, fonts_, map_, avatar_, activeStyle, activeAvatarCfg,
                             roomX, roomY, roomZoom, nowSec, showGrid, ghost,
                             &activeTableSides, inventoryOpen, pickup, mode_ == Mode::Explore && !tv,
                             showsHomeOnTv() && !tvFrame_.px.empty() ? &tvFrame_ : nullptr,
                             nullptr, action, tv, channel, watchAvailable(), playingTables(), peers, informational,
                             &stakesUids, chipBubble.empty() ? nullptr : &chipBubble, &bubbleRect, doorGiftCount);
        pokerObjects_.setChipBubbleRect(bubbleRect);
        if (compact43_) {
            canvas.resetClip();
        }
        if (useDailyWheelBgCache && !dailyWheelScrimApplied) {
            const int cw = canvas.width();
            const int ch = canvas.height();
            canvas.fillRect({0, 0, cw, ch}, ui::rgba(6, 10, 20, 182));
            canvas.gradientV({0, 0, cw, 116}, ui::rgba(5, 9, 20, 224), ui::rgba(5, 9, 20, 0));
            auto& bg = dailyWheelBackdropCache();
            bg.bw = canvas.bufferWidth();
            bg.bh = canvas.bufferHeight();
            bg.compact43 = compact43_;
            bg.roomLightOn = map_.wallet().roomLightOn;
            const size_t nPx = static_cast<size_t>(bg.bw) * static_cast<size_t>(bg.bh);
            bg.px.assign(canvas.data(), canvas.data() + nPx);
            bg.valid = true;
            dailyWheelScrimApplied = true;
        }
    }

    const bool offloadUiToBottom = dualScreen_ && !isNonSupportMinigame() && mode_ != Mode::Feedback;

    if (!offloadUiToBottom) {
        switch (mode_) {
            case Mode::Explore:
                if (gifts_.hasOverlay()) gifts_.renderOverlay(*this, canvas, fonts_);
                else if (pokerObjects_.hasOverlay()) pokerObjects_.renderOverlay(*this, canvas, fonts_);
                break;
            case Mode::StartMenu:
                renderStartMenu(canvas, nowMs);
                break;
            case Mode::Inventory:
                renderInventoryDrawer(canvas);
                if (confirmSellOpen_) {
                    renderSellConfirmModal(canvas, nowSec);
                }
                break;
            case Mode::Design:
                renderDesignDrawer(canvas, nowSec);
                break;
            case Mode::Shop:
                renderShopModal(canvas, nowSec);
                break;
            case Mode::ShopPreview:
                renderShopPreviewModal(canvas, nowSec);
                break;
            case Mode::AvatarEditor:
                renderAvatarEditorModal(canvas);
                break;
            case Mode::Cart:
                renderCartModal(canvas);
                break;
            case Mode::TrophyWall:
                renderTrophyWallModal(canvas);
                break;
            case Mode::UnoGame:
                renderUnoModal(canvas, nowSec);
                break;
            case Mode::RackTv:
                renderRackTvModal(canvas);
                break;
            case Mode::MiniConsoleMenu:
                renderMiniConsoleModal(canvas);
                break;
            case Mode::PokerGame:
                pokerUi().render(canvas, fonts_, nowSec);
                break;
            case Mode::KartGame:
                kartUi_.render(canvas, fonts_, nowSec);
                break;
            case Mode::TcgGame:
                tcgUi_.render(canvas, fonts_, nowSec);
                break;
            case Mode::Multiplayer:
                renderMultiplayerModal(canvas);
                break;
            case Mode::Settings:
                renderSettingsModal(canvas);
                break;
            case Mode::Faq:
                renderFaqModal(canvas, nowSec);
                break;
            case Mode::Feedback:
                renderFeedbackModal(canvas, nowSec);
                break;
            case Mode::DailyWheel:
                renderDailyWheelModal(canvas, nowMs, nowSec, dailyWheelScrimApplied);
                break;
        }

        if (mode_ == Mode::Feedback && dualScreen_) {
            // Feedback fills the entire 4:3 top viewport in dual-screen mode
        } else if (mode_ != Mode::DailyWheel) {
            renderTopBar(canvas, nowMs);
            if (!loftGuestMap_) renderBottomHud(canvas);
        } else {
            // Reuse the single unified global Gold HUD overlay on DailyWheel (no duplicate screen-specific pill!)
            renderGoldHud(canvas, nowMs, GoldHud::Loft);
        }
    }
    if (mode_ != Mode::TcgGame) {
        tcgUi_.renderGlobalOnlineOverlays(canvas, fonts_, nowSec);
    }
    if (loftGuestMap_ && mode_ == Mode::Explore && hasLoftVirtualPad()) {
        renderExploreTouchControls(canvas);
    }
    renderToast(canvas);
}

std::string LoftScreen::loftHeaderNames() const {
    const std::string local = formattedDisplayName();
    std::string names;
    for (int i=0;i<10;++i) {
        const auto* p=roomPeer(i);
        const auto& name = i==localRoomRole() ? local : p && !p->name.empty() ? p->name :
                           i==0 ? loftGuestRoomTitle_ : std::string{};
        if (!name.empty()) {
            if (!names.empty()) names += " · ";
            names += name;
        }
    }
    return names;
}

int LoftScreen::drawLoftHeaderIdentity(ui::Canvas& canvas, int x, int barH, int rightLimit) const {
    const std::string tag = loftHeaderNames();
    const int codeW = loftRoomCode_.empty() ? 0 : fonts_.bold.measure(loftRoomCode_, 19) + 46;
    const int tagBudget = std::max(0, rightLimit - x - (codeW ? codeW + 12 : 0));
    const int tagW = std::min(fonts_.semibold.measure(tag, 16) + 20, tagBudget);
    if (tagW > 20) {
        const ui::Rect tagPill{x, (barH - 28) / 2, tagW, 28};
        canvas.fillRect(tagPill, ui::rgba(255, 255, 255, 18), 14);
        fonts_.semibold.drawTruncated(canvas, tag, tagPill.x + 10,
                                     fonts_.semibold.centeredY(tagPill.y, tagPill.h, 16),
                                     16, tagPill.w - 20, kTextSecondary);
        x += tagW + 12;
    }
    if (codeW && x + codeW <= rightLimit + 20) {
        const int pillY = (barH - 32) / 2;
        const ui::Rect pill{x, pillY, codeW, 32};
        canvas.fillRect(pill, ui::withAlpha(kEmerald, 24), 16);
        canvas.strokeRect(pill, ui::withAlpha(kEmerald, 145), 1, 16);
        for (int dx : {14, 24}) {
            canvas.fillCircle(x + dx, pillY + 12, 3, kEmerald);
            canvas.fillRect({x + dx - 4, pillY + 17, 8, 6}, kEmerald, 3);
        }
        fonts_.bold.draw(canvas, loftRoomCode_, x + 34, fonts_.bold.centeredY(pillY, 32, 19), 19, kTextPrimary);
        x += codeW + 12;
    }
    return x;
}

void LoftScreen::renderTopBar(ui::Canvas& canvas, uint64_t nowMs) {
    const int cw = canvas.width();
    canvas.fillRect({0, 0, cw, kTopBarH}, kMenuHeader);
    canvas.fillRect({0, kTopBarH - 1, cw, 1}, kBorderMuted);

    // Left: Official PSBox brand mark & player tag
    const int leftMargin = compact43_ ? 264 : 32;
    const int rightLimit = compact43_ ? 1656 : cw;
    int x = leftMargin;
    ui::drawBrandMark(canvas, static_cast<float>(x) + 16.0f, static_cast<float>(kTopBarH) * 0.5f, 16.0f);

    x += 44;
    const std::string title = loftText("PSBox Loft");
    const int titleW = fonts_.bold.measure(title, 26);
    fonts_.bold.draw(canvas, title, x, fonts_.bold.centeredY(0, kTopBarH, 26), 26, kTextPrimary);
    x += titleW + 18;

    const int faqBtnW = 92;
    const int goldReserve = goldHudWidth(cw) + 52 + faqBtnW + 14;
    x = drawLoftHeaderIdentity(canvas, x, kTopBarH, rightLimit - goldReserve);

    if (!loftGuestMap_) {
        if (avatar_.heldConsumable().active()) {
            int rem = static_cast<int>(std::ceil(avatar_.heldConsumable().remainSec));
            std::string holdTxt = (avatar_.heldConsumable().kind == "drink" ? "Bebendo " : "Comendo ") +
                                  std::to_string(rem) + "s";
            int hw = fonts_.semibold.measure(holdTxt, 14) + 20;
            ui::Rect holdPill{x, 24, hw, 28};
            canvas.fillRect(holdPill, ui::withAlpha(avatar_.heldConsumable().color, 44), 14);
            canvas.strokeRect(holdPill, ui::withAlpha(avatar_.heldConsumable().color, 180), 1, 14);
            fonts_.semibold.draw(canvas, holdTxt, holdPill.x + 10,
                                 fonts_.semibold.centeredY(holdPill.y, holdPill.h, 14), 14, kTextPrimary);
            x += hw + 12;
        }

        if (onlineAccount_ && !waitingForAccount_ && dailySpinState_.canSpin && mode_ != Mode::DailyWheel) {
            const std::string spinLbl = loftText("Roleta Diária");
            const int sw = fonts_.semibold.measure(spinLbl, 14) + 34;
            if (x + sw < rightLimit - goldReserve) {
                ui::Rect spinPill{x, 24, sw, 28};
                canvas.fillRect(spinPill, ui::rgba(251, 191, 36, 30), 14);
                canvas.strokeRect(spinPill, ui::rgba(251, 191, 36, 138), 1, 14);
                canvas.fillCircle(static_cast<float>(spinPill.x + 14), static_cast<float>(spinPill.y + 14), 4.5f, kGold);
                fonts_.semibold.draw(canvas, spinLbl, spinPill.x + 24,
                                     fonts_.semibold.centeredY(spinPill.y, spinPill.h, 14), 14, kGold);
            }
        }
    }

    renderGoldHud(canvas, nowMs, GoldHud::Loft);
    // Persistent "FAQ" button left of the shared PSBox Gold counter
    {
        const int goldLeft = (goldCounterRect_.w > 0) ? goldCounterRect_.x : (rightLimit - goldHudWidth(cw) - 32);
        const int btnH = 34;
        const int btnY = (kTopBarH - btnH) / 2;
        faqHeaderBtnRect_ = {goldLeft - 14 - faqBtnW, btnY, faqBtnW, btnH};
        const bool active = (mode_ == Mode::Faq);
        canvas.fillRect(faqHeaderBtnRect_, active ? ui::rgba(56, 189, 248, 65) : ui::rgba(30, 41, 59, 220), 17);
        canvas.strokeRect(faqHeaderBtnRect_, active ? kAccentBlue : ui::rgba(148, 163, 184, 150), 1, 17);
        const std::string faqLbl = "FAQ";
        const int flw = fonts_.bold.measure(faqLbl, 15);
        fonts_.bold.draw(canvas, faqLbl, faqHeaderBtnRect_.x + (faqHeaderBtnRect_.w - flw) / 2,
                         fonts_.bold.centeredY(faqHeaderBtnRect_.y, faqHeaderBtnRect_.h, 15), 15,
                         active ? kTextPrimary : ui::rgba(226, 232, 240));
    }
    if (!loftGuestMap_ && mode_ == Mode::Explore && hasLoftVirtualPad()) renderExploreTouchControls(canvas);
}

void LoftScreen::renderExploreTouchControls(ui::Canvas& canvas) const {
    const float cx = kTouchMove.x + kTouchMove.w / 2.0f;
    const float cy = kTouchMove.y + kTouchMove.h / 2.0f;
    canvas.fillCircle(cx, cy, kTouchMove.w / 2.0f, ui::rgba(15, 23, 42, 165));
    const float sx = touchMoveFinger_ ? touchMoveX_ : 0.0f;
    const float sy = touchMoveFinger_ ? touchMoveY_ : 0.0f;
    canvas.fillCircle(cx + sx * 86, cy + sy * 86, 50, ui::rgba(226, 232, 240, 200));
    auto drawButton = [&](ui::Rect r, const char* label) {
        canvas.fillRect(r, ui::rgba(15, 23, 42, 179), 20);
        canvas.strokeRect(r, ui::rgba(226, 232, 240, 188), 2, 20);
        const int width = fonts_.bold.measure(label, 27);
        fonts_.bold.draw(canvas, label, r.x + (r.w - width) / 2,
                         fonts_.bold.centeredY(r.y, r.h, 27), 27, kTextPrimary);
    };
    const auto* seat = avatar_.isSitting() ? map_.findPlacedByUid(avatar_.sittingOnUid()) : nullptr;
    drawButton(kTouchInteract, loftText(focusedRoomTv() ? "Confirmar" :
        !loftGuestMap_ && seat && !map_.gameAtSeat(*seat).empty() ? "Jogar" : "Interagir"));
    drawButton(kTouchMenu, loftText("Menu"));
}

int LoftScreen::goldHudWidth(int canvasWidth) const {
    const bool compact = (canvasWidth <= 1280) || compact43_;
    return online::measurePsBoxGoldCounter(fonts_, displayedGold(), compact);
}

void LoftScreen::renderGoldHud(ui::Canvas& canvas, uint64_t nowMs, GoldHud style) {
    constexpr uint64_t durationMs = 1600;
    if (!pendingGoldCredits_.empty() && goldCreditStartMs_ != 0 &&
        nowMs >= goldCreditStartMs_ + durationMs) {
        pendingGoldCredits_.pop_front();
        goldCreditStartMs_ = 0;
    }
    const bool showCredit = !pendingGoldCredits_.empty();
    const bool showBalance = style == GoldHud::Loft || (style == GoldHud::BoosterShop && !showCredit);
    if (!showBalance && !showCredit) return;

    const bool secScreen = canvas.width() <= 1280;
    const bool compact = secScreen || compact43_;
    const int barH = secScreen ? 72 : kTopBarH;
    const int rightX = secScreen ? (canvas.width() - 22)
                                 : (compact43_ ? 1656 : (canvas.width() - 32));
    int creditRightX = rightX;
    if (showBalance) {
        const int leftX = online::drawPsBoxGoldCounter(canvas, fonts_, rightX, barH, displayedGold(), compact);
        if (!secScreen) {
            goldCounterRect_ = {leftX - 8, 0, rightX - leftX + 16, barH};
        }
        creditRightX = leftX - 16;
    } else if (!secScreen) {
        goldCounterRect_ = {};
    }

    if (showCredit) {
        if (goldCreditStartMs_ == 0) goldCreditStartMs_ = nowMs;
        const uint64_t elapsed = nowMs >= goldCreditStartMs_ ? nowMs - goldCreditStartMs_ : 0;
        const float opacity = elapsed < 1100 ? 1.0f : static_cast<float>(durationMs - elapsed) / 500.0f;
        const auto alpha = static_cast<uint8_t>(std::lround(255.0f * opacity));
        const int creditPx = compact ? 30 : 26;
        const std::string label = "+" + formatIntDots(pendingGoldCredits_.front());
        const int labelW = fonts_.bold.measure(label, creditPx);
        const int lx = creditRightX - labelW;
        const int ly = fonts_.bold.centeredY(0, barH, creditPx);
        fonts_.bold.draw(canvas, label, lx + 1, ly + 2, creditPx, ui::rgba(0, 0, 0, static_cast<uint8_t>(alpha * 0.7f)));
        fonts_.bold.draw(canvas, label, lx, ly, creditPx, ui::withAlpha(kGold, alpha));
    }
}

void LoftScreen::renderBottomHud(ui::Canvas& canvas) {
    const int cw = canvas.width();
    const int ch = canvas.height();
    const int topY = ch - kBottomHudH;
    const int cy = topY + kBottomHudH / 2;

    canvas.fillRect({0, topY, cw, kBottomHudH}, ui::rgba(10, 14, 22, 212));
    canvas.fillRect({0, topY, cw, 1}, ui::rgba(255, 255, 255, 26));

    // Bottom-left: Loft status pill
    std::string statusText;
    ui::Color dotColor = kEmerald;
    if (mode_ == Mode::Inventory) {
        if (confirmSellOpen_) {
            statusText = loftText("Confirmar venda do item");
            dotColor = kGold;
        } else if (carryingActive_) {
            const FurnitureSpec* spec = findFurnitureSpec(carryingCatalogId_);
            const auto pr = map_.canPlaceItem(carryingCatalogId_, carryingTx_, carryingTy_,
                                              carryingRot_, avatar_.x(), avatar_.y());
            statusText = std::string(loftText("Posicionando: ")) + (spec ? loftText(spec->name) : carryingCatalogId_) +
                         " (" + std::to_string(carryingTx_) + "," + std::to_string(carryingTy_) + ")";
            dotColor = pr.ok ? kEmerald : kDanger;
        } else {
            statusText = ui::formatPromptText(loftText(
                ui::g_keyboardHints.load()
                    ? "Inventario: WASD anda • Setas lista • [Triangulo] recolhe • [Quadrado] vende"
                    : "Inventario: ande com o analogico • [Triangulo] recolhe • [Quadrado] vende"));
            dotColor = kAccentBlue;
        }
    } else if (mode_ == Mode::Explore) {
        if (avatar_.isSitting()) {
            statusText = loftText("Sentado • Mova para levantar");
            dotColor = kAccentBlue;
        } else if (!loftRoomCode_.empty()) {
            statusText = loftText("Multiplayer");
            dotColor = kEmerald;
        }
    } else if (mode_ == Mode::Design) {
        statusText = loftText("Design do Loft • Previa ao vivo");
        dotColor = kAccentBlue;
    } else if (mode_ == Mode::Shop || mode_ == Mode::ShopPreview) {
        statusText = loftText("Loja do Loft");
        dotColor = kGold;
    } else if (mode_ == Mode::AvatarEditor) {
        statusText = loftText("Editor de Avatar");
        dotColor = kAccentBlue;
    } else if (mode_ == Mode::Cart) {
        statusText = std::string(loftText("Carrinho de Compras (")) + std::to_string(cart_.size()) + ")";
        dotColor = kGold;
    } else if (mode_ == Mode::TrophyWall) {
        statusText = std::string(loftText("Mural de Trofeus • Pedestal #")) + std::to_string(trophySlotIdx_ + 1);
        dotColor = kGold;
    } else if (mode_ == Mode::UnoGame) {
        statusText = loftText("PSBox Cards (UNO)");
        dotColor = kEmerald;
    } else if (mode_ == Mode::MiniConsoleMenu) {
        statusText = loftText("Mini Videogame");
        dotColor = kAccentBlue;
    } else if (mode_ == Mode::PokerGame) {
        statusText = loftText("PSBox Poker (Texas Hold'em)");
        dotColor = kGold;
    } else if (mode_ == Mode::KartGame) {
        statusText = "PSBox Kart (SNES)";
        dotColor = ui::rgba(236, 72, 153);
    } else if (mode_ == Mode::TcgGame) {
        statusText = "PSBox TCG — Set #01";
        dotColor = kGold;
    } else if (mode_ == Mode::Multiplayer) {
        statusText = loftText("Multiplayer");
        dotColor = loftRoomCode_.empty() ? kTextDim : kEmerald;
    } else if (mode_ == Mode::Settings) {
        statusText = loftText("Configuracoes & Carteira");
        dotColor = kAccentBlue;
    } else if (mode_ == Mode::Faq) {
        statusText = loftText("FAQ · PSBox Loft");
        dotColor = kAccentBlue;
    } else if (mode_ == Mode::Feedback) {
        statusText = loftText("Feedback do Loft");
        dotColor = kEmerald;
    } else if (mode_ == Mode::DailyWheel) {
        statusText = loftText("Roleta Diária do Loft");
        dotColor = kGold;
    }

    if (!statusText.empty()) {
        const int statusPx = 16;
        const int leftX = compact43_ ? 264 : 32;
        const int maxStatusW = compact43_ ? 460 : std::max(240, cw / 2 - 80);
        const int rawStatusW = fonts_.semibold.measure(statusText, statusPx) + 48;
        const int pillW = std::min(maxStatusW, rawStatusW);
        ui::Rect statusPill{leftX, cy - 18, pillW, 36};
        canvas.fillRect(statusPill, ui::rgba(255, 255, 255, 18), 18);
        canvas.strokeRect(statusPill, ui::rgba(255, 255, 255, 42), 1, 18);
        canvas.fillCircle(static_cast<float>(statusPill.x + 17), static_cast<float>(cy), 5.0f, dotColor);
        fonts_.semibold.drawTruncated(canvas, statusText, statusPill.x + 30,
                                      fonts_.semibold.centeredY(statusPill.y, statusPill.h, statusPx),
                                      statusPx, pillW - 42, kTextPrimary);
    }

    // Bottom-right: Contextual button legends
    std::vector<HudHint> hints;
    switch (mode_) {
        case Mode::Explore:
            if (hasLoftVirtualPad()) break;
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Interagir"},
                {HudHint::Kind::Pill, ui::PadButton::Options, "OPTIONS", "Menu"},
            };
            if (avatar_.isSitting()) {
                const auto* seat = map_.findPlacedByUid(avatar_.sittingOnUid());
                if (seat && !map_.gameAtSeat(*seat).empty()) {
                    hints = {{HudHint::Kind::Face, ui::PadButton::Cross, "", "Jogar"},
                             {HudHint::Kind::Pill, ui::PadButton::Options, "OPTIONS", "Menu"}};
                }
            }
            break;
        case Mode::Inventory:
            if (confirmSellOpen_) {
                hints = {
                    {HudHint::Kind::Pill, ui::PadButton::L1, "</>", "Escolher"},
                    {HudHint::Kind::Face, ui::PadButton::Cross, "", "Confirmar"},
                    {HudHint::Kind::Face, ui::PadButton::Circle, "", "Cancelar"},
                };
            } else if (carryingActive_) {
                hints = {
                    {HudHint::Kind::Pill, ui::PadButton::L1, "D-Pad", "Mover móvel"},
                    {HudHint::Kind::Pill, ui::PadButton::L1, "Stick", "Andar"},
                    {HudHint::Kind::Face, ui::PadButton::Cross, "", "Posicionar"},
                    {HudHint::Kind::Pill, ui::PadButton::R1, "R1", "Girar"},
                    {HudHint::Kind::Face, ui::PadButton::Circle, "", "Cancelar"},
                };
            } else {
                hints = {
                    {HudHint::Kind::Face, ui::PadButton::Cross, "", "Pegar"},
                    {HudHint::Kind::Face, ui::PadButton::Triangle, "", "Recolher"},
                    {HudHint::Kind::Face, ui::PadButton::Square, "", "Vender"},
                    {HudHint::Kind::Face, ui::PadButton::Circle, "", "Concluir"},
                };
            }
            break;
        case Mode::StartMenu:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Cross, "", loftText("Selecionar")},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")},
            };
            break;
        case Mode::Design:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Square, "", "Cor Livre"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", loftText("Selecionar")},
                {HudHint::Kind::Pill, ui::PadButton::Options, "OPTIONS", "Salvar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Cancelar"},
            };
            break;
        case Mode::Shop:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "L1/R1", "Categorias"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Detalhes"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Fechar"},
            };
            break;
        case Mode::ShopPreview: {
            const FurnitureSpec* fs = (previewKind_ == "furn") ? findFurnitureSpec(previewItemId_) : nullptr;
            if (fs && (isSofaId(fs->id) || isChairId(fs->id) || isRugId(fs->id))) {
                hints.push_back({HudHint::Kind::Pill, ui::PadButton::L1, "L1/R1", "Girar"});
            }
            if (fs && fs->colorChannels > 0) {
                hints.push_back({HudHint::Kind::Face, ui::PadButton::Square, "", "Cor HSL"});
            }
            hints.push_back({HudHint::Kind::Face, ui::PadButton::Cross, "", "Confirmar"});
            hints.push_back({HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")});
            break;
        }
        case Mode::AvatarEditor:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "L1/R1", "Girar"},
                {HudHint::Kind::Face, ui::PadButton::Square, "", "Cor Livre"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", loftText("Selecionar")},
                {HudHint::Kind::Pill, ui::PadButton::Options, "OPTIONS", "Salvar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Cancelar"},
            };
            break;
        case Mode::Cart:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Comprar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")},
            };
            break;
        case Mode::TrophyWall:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "L1/R1", "Pedestal"},
                {HudHint::Kind::Face, ui::PadButton::Triangle, "", "Limpar"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Exibir"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")},
            };
            break;
        case Mode::UnoGame:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "</>", loftText("Carta")},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", loftText("Jogar / Comprar")},
                {HudHint::Kind::Face, ui::PadButton::Triangle, "", loftText("Novo Jogo")},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Sair")},
            };
            break;
        case Mode::RackTv:
        case Mode::MiniConsoleMenu:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Cross, "", loftText("Iniciar")},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")},
            };
            break;
        case Mode::PokerGame:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "</>", loftText("Ação")},
                {HudHint::Kind::Pill, ui::PadButton::R1, "L1/R1", loftText("Aposta")},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", loftText("Confirmar")},
                {HudHint::Kind::Face, ui::PadButton::Square, "", loftText("Pagar/Mesa")},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Sair")},
            };
            break;
        case Mode::KartGame:
        case Mode::TcgGame:
            break;
        case Mode::Multiplayer:
            if (loftRoomForm_ != LoftRoomForm::None) {
                hints = {
                    {HudHint::Kind::Face, ui::PadButton::Cross, "", loftText("Selecionar")},
                    {HudHint::Kind::Face, ui::PadButton::Square, "", loftText("Apagar")},
                    {HudHint::Kind::Face, ui::PadButton::Triangle, "",
                     loftText(loftRoomForm_ == LoftRoomForm::Create ? "Criar sala" : "Entrar na sala")},
                    {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")},
                };
                if (loftRoomForm_ == LoftRoomForm::Join) {
                    hints.insert(hints.begin(),
                                 {HudHint::Kind::Pill, ui::PadButton::L1, "L1/R1", loftText("Trocar campo")});
                }
                break;
            }
            [[fallthrough]];
        case Mode::Settings:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Confirmar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")},
            };
            break;
        case Mode::Faq:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "L1/R1", loftText("Rolar")},
                {HudHint::Kind::Face, ui::PadButton::Triangle, "", loftText("Atualizar")},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")},
            };
            break;
        case Mode::Feedback:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "L1/R1", loftText("Categorias")},
                {HudHint::Kind::Face, ui::PadButton::Square, "", loftText("Apagar")},
                {HudHint::Kind::Face, ui::PadButton::Triangle, "", loftText("Espaço")},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", loftText("Selecionar")},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")},
            };
            break;
        case Mode::DailyWheel:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "</>", loftText("Escolher")},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", loftText("Selecionar")},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", loftText("Voltar")},
            };
            break;
    }

    drawHudHintsRight(canvas, fonts_, compact43_ ? 1656 : (cw - 32), cy, hints);
}

void LoftScreen::renderToast(ui::Canvas& canvas) {
    if (toastText_.empty()) return;

    const int px = 20;
    const int maxW = std::max(240, canvas.width() - 120);
    const int w = std::min(maxW, fonts_.semibold.measure(toastText_, px) + 64);
    const int toastY = (mode_ == Mode::UnoGame || mode_ == Mode::PokerGame)
                           ? (canvas.height() - 246)
                           : (kTopBarH + 14);
    ui::Rect pill{(canvas.width() - w) / 2, toastY, w, 44};

    canvas.fillRect({pill.x + 2, pill.y + 4, pill.w, pill.h}, ui::rgba(0, 0, 0, 125), 22);
    canvas.fillRect(pill, kPanelBg, 22);
    canvas.strokeRect(pill, roomToastColor_ ? roomToastColor_ : kEmeraldBorder, 2, 22);
    canvas.fillCircle(static_cast<float>(pill.x + 22), static_cast<float>(pill.y + pill.h / 2),
                      5.0f, roomToastColor_ ? roomToastColor_ : kEmerald);
    fonts_.semibold.drawTruncated(canvas, toastText_, pill.x + 36,
                                  fonts_.semibold.centeredY(pill.y, pill.h, px),
                                  px, pill.w - 54, kTextPrimary);
}

bool LoftScreen::activateLoftMenuItem(int item) {
    switch (item) {
        case LoftInventory: setMode(Mode::Inventory); break;
        case LoftDesign: setMode(Mode::Design); break;
        case LoftShop: setMode(Mode::Shop); break;
        case LoftAvatarEditor: setMode(Mode::AvatarEditor); break;
        case LoftMultiplayer: setMode(Mode::Multiplayer); break;
        case LoftDailyWheel: setMode(Mode::DailyWheel); break;
        case LoftSupport: openSupportProject(); break;
        case LoftFeedback: setMode(Mode::Feedback); break;
        case LoftSettings: setMode(Mode::Settings); break;
        case LoftExit:
            if (loftGuestMap_) {
                requestLeaveGuestRoom();
            } else if (dualScreen_) {
                confirmExitOpen_ = true;
                confirmExitFocusBtn_ = 0;
            } else {
                saveProfile();
                wantsClose_ = true;
                return true;
            }
            break;
    }
    return false;
}

void LoftScreen::renderStartMenu(ui::Canvas& canvas, uint64_t nowMs) {
    const ui::Rect box = startMenuRect(canvas.width(), canvas.height(), compact43_);
    canvas.fillRect({box.x + 5, box.y + 7, box.w, box.h}, ui::rgba(0, 0, 0, 130), 14);
    canvas.fillRect(box, kPanelBg, 14);
    canvas.strokeRect(box, kBorderMuted, 2, 14);

    fonts_.bold.draw(canvas, loftText("MENU DO LOFT"), box.x + 20, box.y + 15, 15, kTextDim);
    canvas.fillRect({box.x + 14, box.y + 40, box.w - 28, 1}, kBorderMuted);

    const int listY = box.y + 48;
    const int rowH = 52;
    for (int i = 0; i < LoftMenuCount; ++i) {
        ui::Rect row{box.x + 12, listY + i * rowH, box.w - 24, rowH - 4};
        const bool sel = (i == startMenuIdx_);
        const bool isExit = (i == LoftExit);
        const bool isSupport = (i == LoftSupport);
        const bool isFeedback = (i == LoftFeedback);
        const bool isWheel = (i == LoftDailyWheel);
        if (sel) {
            canvas.fillRect(
                row,
                isExit ? ui::rgba(220, 38, 38, 52)
                       : ((isSupport || isWheel) ? kGoldBg
                                                 : kRowFocusBg),
                10);
            canvas.strokeRect(
                row,
                isExit ? kDanger
                       : ((isSupport || isWheel) ? kGold : kBorderFocus),
                2, 10);
            drawPointerTriangle(canvas, row.x + 14, row.y + row.h / 2, 6,
                                isExit ? kDanger : ((isSupport || isWheel) ? kGold : kEmerald));
        }
        ui::Color ink = sel ? kTextPrimary
                            : (isExit ? ui::rgba(252, 165, 165)
                                      : ((isSupport || (isWheel && onlineAccount_ && dailySpinState_.canSpin))
                                             ? kGold
                                             : (isFeedback ? ui::rgba(167, 243, 208) : kTextSecondary)));

        int rightReserve = 12;
        if (isWheel && onlineAccount_ && !waitingForAccount_) {
            if (dailySpinState_.canSpin) {
                const std::string badgeTxt = loftText("GRÁTIS");
                const int bw = fonts_.bold.measure(badgeTxt, 12) + 24;
                const ui::Rect badge{row.x + row.w - bw - 8, row.y + (row.h - 24) / 2, bw, 24};
                canvas.fillRect(badge, ui::rgba(251, 191, 36, 40), 12);
                canvas.strokeRect(badge, ui::rgba(251, 191, 36, 175), 1, 12);
                canvas.fillCircle(static_cast<float>(badge.x + 10), static_cast<float>(badge.y + 12), 3.8f, kGold);
                fonts_.bold.draw(canvas, badgeTxt, badge.x + 17,
                                 fonts_.bold.centeredY(badge.y, badge.h, 12), 12, kGold);
                rightReserve = bw + 16;
            } else {
                const int rem = liveDailySpinResetSec(nowMs);
                if (rem > 0) {
                    const std::string cd = formatCountdownCompact(rem);
                    const int cwTxt = fonts_.semibold.measure(cd, 13);
                    fonts_.semibold.draw(canvas, cd, row.x + row.w - cwTxt - 10,
                                         fonts_.semibold.centeredY(row.y, row.h, 13), 13, kTextDim);
                    rightReserve = cwTxt + 18;
                }
            }
        }

        fonts_.semibold.drawTruncated(
            canvas,
            loftText(i == LoftExit && loftGuestMap_ ? "Sair da sala" : kLoftMenuLabels[static_cast<size_t>(i)]),
            row.x + 34,
            fonts_.semibold.centeredY(row.y, row.h, 20),
            20,
            row.w - 34 - rightReserve,
            ink);
    }
}

void LoftScreen::renderInventoryDrawer(ui::Canvas& canvas) {
    const ui::Rect box = inventoryDrawerRect(canvas.width(), canvas.height(), map_.inventory().size(), compact43_);
    drawModalFrame(canvas, box, carryingActive_ ? kEmeraldBorder : kBorderMuted);

    const bool bigCards = (box.w >= 700);
    fonts_.bold.draw(canvas, loftText("Inventário"), box.x + 20, box.y + 14, bigCards ? 28 : 22, kTextPrimary);
    fonts_.regular.draw(canvas, loftText(carryingActive_ ? "Escolha o local na sala" : "Somente itens guardados"),
                        box.x + 20, box.y + (bigCards ? 48 : 44), bigCards ? 17 : 14, kTextDim);
    canvas.fillRect({box.x + 14, box.y + (bigCards ? 74 : 66), box.w - 28, 1}, ui::rgba(255, 255, 255, 24));

    auto inv = collectInventoryItems(map_);
    const int listY = box.y + (bigCards ? 84 : 74);
    const int listH = box.h - (bigCards ? 164 : 146);
    const int rowH = bigCards ? 124 : 44;
    const int maxRows = std::max(1, listH / rowH);

    if (inv.empty()) {
        fonts_.semibold.draw(canvas, loftText("Inventário vazio"), box.x + 18, listY + 20, 17, kTextSecondary);
        const std::string emptyHint = ui::formatPromptText(
            ui::g_keyboardHints.load()
                ? "Ande com WASD ate um movel e aperte [Triangulo] para recolher."
                : "Ande com o analogico ate um movel e aperte [Triangulo] para recolher.");
        auto wrapped = fonts_.regular.wrap(emptyHint, 14, box.w - 36, 3);
        int wy = listY + 52;
        for (const auto& l : wrapped) {
            fonts_.regular.draw(canvas, l, box.x + 18, wy, 14, kTextDim);
            wy += 20;
        }
    } else {
        const int count = static_cast<int>(inv.size());
        const int focus = std::clamp(invFocusIdx_, 0, count - 1);
        const int start = std::clamp(focus - maxRows / 2, 0, std::max(0, count - maxRows));

        canvas.setClip({box.x + 8, listY, box.w - 16, listH});
        for (int i = 0; i < maxRows && start + i < count; ++i) {
            const int idx = start + i;
            const auto& [invKey, qty] = inv[static_cast<size_t>(idx)];
            std::string catId;
            ui::Color c1 = 0, c2 = 0;
            int usesLeft = -1;
            decodeFurnitureVariantKey(invKey, catId, c1, c2, &usesLeft);
            const FurnitureSpec* spec = findFurnitureSpec(catId);
            const std::string name = spec ? loftText(spec->name) : catId;

            ui::Rect row{box.x + 12, listY + i * rowH, box.w - 24, rowH - 6};
            const bool sel = (idx == focus);
            if (sel) {
                canvas.fillRect(row, kRowFocusBg, 10);
                canvas.strokeRect(row, carryingActive_ ? kEmerald : kBorderFocus, 2, 10);
            } else {
                canvas.fillRect(row, kRowBg, 10);
            }

            const int namePx = (rowH >= 100) ? 28 : ((rowH >= 64) ? 20 : 16);
            const int countPx = (rowH >= 100) ? 28 : ((rowH >= 64) ? 20 : 16);
            const std::string countTxt = "x" + std::to_string(qty);
            const int cw = fonts_.bold.measure(countTxt, countPx);
            fonts_.bold.draw(canvas, countTxt, row.x + row.w - cw - 16,
                             fonts_.bold.centeredY(row.y, row.h, countPx), countPx, kEmerald);

            int rightReservedW = cw + 24;
            if (spec && spec->consumable.enabled && usesLeft >= 0 && usesLeft < spec->consumable.maxUses) {
                const std::string usesTxt = std::to_string(usesLeft) + "/" + std::to_string(spec->consumable.maxUses);
                const int uw = fonts_.bold.measure(usesTxt, 12) + 12;
                const ui::Rect badgeR{row.x + row.w - cw - 22 - uw, row.y + (row.h - 22) / 2, uw, 22};
                canvas.fillRect(badgeR, kGoldBg, 6);
                canvas.strokeRect(badgeR, kGoldBorder, 1, 6);
                fonts_.bold.draw(canvas, usesTxt, badgeR.x + 6,
                                 fonts_.bold.centeredY(badgeR.y, badgeR.h, 12), 12, kGold);
                rightReservedW = cw + 22 + uw + 10;
            }

            int textX = row.x + 12;
            if (spec) {
                const int iconBoxSz = (rowH >= 100) ? 94 : ((rowH >= 64) ? 54 : 32);
                const ui::Rect iconBox{row.x + 14, row.y + (row.h - iconBoxSz) / 2, iconBoxSz, iconBoxSz};
                canvas.fillRect(iconBox, ui::rgba(10, 15, 26, 220), 12);
                canvas.strokeRect(iconBox, ui::rgba(71, 85, 105, 140), 1, 12);
                LoftRenderer::drawFurnitureThumbnail(
                    canvas, fonts_,
                    {iconBox.x + 4, iconBox.y + 4, iconBox.w - 8, iconBox.h - 8},
                    *spec, 0.0f, c1, c2);
                textX = iconBox.x + iconBox.w + 20;
            }
            if (c1 != 0 || c2 != 0) {
                const float cy = static_cast<float>(row.y + row.h / 2);
                const ui::Color dot1 = (c1 != 0) ? c1 : (spec && spec->defaultColor1 != 0 ? spec->defaultColor1 : kTextDim);
                canvas.fillCircle(static_cast<float>(textX + 7), cy, 6.5f, dot1);
                canvas.strokeCircle(static_cast<float>(textX + 7), cy, 6.5f, 1.0f, ui::rgba(255, 255, 255, 190));
                textX += 18;
                if (c2 != 0) {
                    canvas.fillCircle(static_cast<float>(textX + 5), cy, 6.5f, c2);
                    canvas.strokeCircle(static_cast<float>(textX + 5), cy, 6.5f, 1.0f, ui::rgba(255, 255, 255, 190));
                    textX += 16;
                }
                textX += 4;
            }

            fonts_.semibold.drawTruncated(canvas, name, textX,
                                          fonts_.semibold.centeredY(row.y, row.h, namePx),
                                          namePx, std::max(40, row.w - rightReservedW - (textX - row.x)),
                                          sel ? kTextPrimary : kTextSecondary);
        }
        canvas.resetClip();
    }

    // Sell action button for selected inventory item (when not carrying)
    ui::Rect sellBtn = inventorySellBtnRect(box);
    if (!carryingActive_ && !inv.empty()) {
        const int focus = std::clamp(invFocusIdx_, 0, static_cast<int>(inv.size()) - 1);
        const int refund = inventoryRefund(inv[static_cast<size_t>(focus)].first);
        if (refund > 0) {
            drawPillButton(canvas, fonts_, sellBtn,
                           std::string(loftText("Vender (+")) + formatIntDots(refund) + " Gold)", false, kGold);
        } else {
            canvas.fillRect(sellBtn, ui::rgba(24, 31, 48, 165), 10);
            canvas.strokeRect(sellBtn, ui::rgba(92, 112, 148, 80), 1, 10);
            const std::string lbl = loftText("Item gratuito (nao vendavel)");
            const int lw = fonts_.semibold.measure(lbl, 14);
            fonts_.semibold.drawTruncated(canvas, lbl,
                                          sellBtn.x + std::max(10, (sellBtn.w - lw) / 2),
                                          fonts_.semibold.centeredY(sellBtn.y, sellBtn.h, 14),
                                          14, sellBtn.w - 20, kTextDim);
        }
    }

    // Bottom info / pickup card inside drawer
    if (!carryingActive_) return;
    ui::Rect info = inventoryPickupBtnRect(box);
    canvas.fillRect(info, kPanelSubBg, 10);
    canvas.strokeRect(info, ui::rgba(92, 112, 148, 95), 1, 10);
    if (carryingActive_) {
        const auto pr = map_.canPlaceItem(carryingCatalogId_, carryingTx_, carryingTy_,
                                          carryingRot_, avatar_.x(), avatar_.y());
        const std::string status = (box.w >= 700)
            ? ui::formatPromptText(
                  pr.ok ? loftText("Local livre • [D-Pad] Mover movel · [Analogico] Andar · [X] Colocar · [Quadrado] Girar · [O] Cancelar")
                        : loftText("Bloqueado • [D-Pad] Mover movel · [Analogico] Andar · [Quadrado] Girar · [O] Cancelar"))
            : (pr.ok ? ui::formatPromptText(loftText("Local livre [X] Colocar"))
                     : std::string(loftText("Bloqueado • Mova o cursor")));
        fonts_.semibold.drawTruncated(canvas, status, info.x + 12,
                                      fonts_.semibold.centeredY(info.y, info.h, 15),
                                      15, info.w - 24, pr.ok ? kEmerald : kDanger);
    }
}

void LoftScreen::renderSellConfirmModal(ui::Canvas& canvas, float nowSec) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);
    const ui::Rect box = sellConfirmModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kGoldBorder);

    fonts_.bold.draw(canvas, loftText("Confirmar Venda"), box.x + 28, box.y + 20, 24, kTextPrimary);
    canvas.fillRect({box.x + 24, box.y + 56, box.w - 48, 1}, ui::rgba(255, 255, 255, 24));

    std::string catId;
    ui::Color c1 = 0, c2 = 0;
    int usesLeft = -1;
    decodeFurnitureVariantKey(confirmSellKey_, catId, c1, c2, &usesLeft);
    const FurnitureSpec* spec = findFurnitureSpec(catId);
    const int refund = inventoryRefund(confirmSellKey_);

    const ui::Rect thumbR{box.x + 28, box.y + 72, 96, 96};
    if (spec) {
        LoftRenderer::drawFurnitureThumbnail(canvas, fonts_, thumbR, *spec, nowSec, c1, c2);
    } else {
        canvas.fillRect(thumbR, kPanelSubBg, 10);
        canvas.strokeRect(thumbR, kBorderMuted, 1, 10);
    }

    const int infoX = thumbR.x + thumbR.w + 18;
    const int infoW = (box.x + box.w - 28) - infoX;
    fonts_.bold.drawTruncated(canvas, spec ? loftText(spec->name) : catId, infoX, box.y + 76, 20, infoW, kTextPrimary);

    std::string sub = "1 unidade sera removida do inventario";
    if (spec && spec->consumable.enabled && usesLeft >= 0 && usesLeft < spec->consumable.maxUses) {
        sub += " (" + std::to_string(usesLeft) + "/" + std::to_string(spec->consumable.maxUses) + " usos)";
    } else if (c1 != 0 || c2 != 0) {
        sub += " (Cor personalizada)";
    }
    fonts_.regular.drawTruncated(canvas, sub, infoX, box.y + 106, 14, infoW, kTextSecondary);

    const std::string refundTxt = "Valor recebido: +" + formatIntDots(refund) + " Gold";
    const int rw = std::min(infoW, fonts_.bold.measure(refundTxt, 16) + 28);
    const ui::Rect refundPill{infoX, box.y + 136, rw, 34};
    canvas.fillRect(refundPill, kGoldBg, 10);
    canvas.strokeRect(refundPill, kGoldBorder, 1, 10);
    fonts_.bold.drawTruncated(canvas, refundTxt, refundPill.x + 14,
                              fonts_.bold.centeredY(refundPill.y, refundPill.h, 16),
                              16, refundPill.w - 20, kGold);

    ui::Rect cancelBtn, confirmBtn;
    sellConfirmButtons(box, cancelBtn, confirmBtn);
    drawPillButton(canvas, fonts_, cancelBtn, loftText("Cancelar"), confirmSellFocusBtn_ == 0, kBorderFocus);
    drawPillButton(canvas, fonts_, confirmBtn, loftText("Confirmar Venda"), confirmSellFocusBtn_ == 1, kEmerald);
}

void LoftScreen::renderDesignDrawer(ui::Canvas& canvas, float nowSec) {
    const ui::Rect box = designDrawerRect(canvas.width(), canvas.height(), compact43_);
    drawModalFrame(canvas, box, kBorderFocus);

    fonts_.bold.draw(canvas, loftText("Design do Loft"), box.x + 20, box.y + 16, 24, kTextPrimary);
    canvas.fillRect({box.x + 16, box.y + 70, box.w - 32, 1}, ui::rgba(255, 255, 255, 24));

    if (colorPickerOpen_) {
        const ui::Color curCol = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
        const char* targetLabel = designColorPickerTitleForSlot(colorPickerTargetSec_);

        ui::Rect hdr{box.x + 20, box.y + 82, box.w - 40, 74};
        canvas.fillRect(hdr, kPanelSubBg, 12);
        canvas.strokeRect(hdr, kBorderMuted, 1, 12);
        ui::Rect bigSw{hdr.x + 14, hdr.y + 13, 48, 48};
        canvas.fillRect(bigSw, curCol, 10);
        canvas.strokeRect(bigSw, ui::rgba(255, 255, 255, 220), 2, 10);
        fonts_.bold.draw(canvas, targetLabel, hdr.x + 76, hdr.y + 12, 20, kTextPrimary);
        const std::string hslSub = formatHexColor(curCol) +
                                   ui::formatPromptText(loftText("   ([D-Pad] ou clique na barra  •  [O] Cancelar)"));
        fonts_.semibold.drawTruncated(canvas, hslSub, hdr.x + 76, hdr.y + 42, 14, hdr.w - 90, kTextSecondary);

        const int barX = box.x + 36;
        const int barW = box.w - 72;
        const char* sliderNames[3] = {"Matiz (Cor)", "Saturacao", "Luminosidade"};
        const float sliderVals[3] = {
            colorPickerH_ / 360.0f,
            colorPickerS_ / 100.0f,
            (colorPickerL_ - 10.0f) / 85.0f
        };

        for (int row = 0; row < 3; ++row) {
            const bool focused = (colorPickerRow_ == row);
            ui::Rect card{box.x + 20, box.y + 170 + row * 94, box.w - 40, 82};
            canvas.fillRect(card, focused ? kRowFocusBg : kRowBg, 10);
            if (focused) canvas.strokeRect(card, kBorderFocus, 2, 10);

            char valBuf[32];
            if (row == 0) std::snprintf(valBuf, sizeof(valBuf), "%d deg", static_cast<int>(std::lround(colorPickerH_)));
            else if (row == 1) std::snprintf(valBuf, sizeof(valBuf), "%d%%", static_cast<int>(std::lround(colorPickerS_)));
            else std::snprintf(valBuf, sizeof(valBuf), "%d%%", static_cast<int>(std::lround(colorPickerL_)));

            fonts_.semibold.draw(canvas, sliderNames[row], card.x + 16, card.y + 8, 15,
                                 focused ? kTextPrimary : kTextSecondary);
            const int vw = fonts_.semibold.measure(valBuf, 15);
            fonts_.semibold.draw(canvas, valBuf, card.x + card.w - vw - 16, card.y + 8, 15, kTextDim);

            ui::Rect barR{barX, card.y + 34, barW, 28};
            const int segs = 64;
            for (int s = 0; s < segs; ++s) {
                const float t = (static_cast<float>(s) + 0.5f) / static_cast<float>(segs);
                ui::Color sc = curCol;
                if (row == 0) sc = hslToRgb(t * 360.0f, 92.0f, 54.0f);
                else if (row == 1) sc = hslToRgb(colorPickerH_, t * 100.0f, colorPickerL_);
                else sc = hslToRgb(colorPickerH_, colorPickerS_, 10.0f + t * 85.0f);
                const int sx0 = barR.x + (s * barR.w) / segs;
                const int sx1 = barR.x + ((s + 1) * barR.w) / segs;
                canvas.fillRect({sx0, barR.y, std::max(1, sx1 - sx0), barR.h}, sc);
            }
            canvas.strokeRect(barR, focused ? ui::rgba(255, 255, 255, 220) : kBorderMuted, 1, 4);
            const int knobX = barR.x + static_cast<int>(std::lround(
                std::clamp(sliderVals[row], 0.0f, 1.0f) * static_cast<float>(barR.w)));
            canvas.fillRect({knobX - 5, barR.y - 4, 10, barR.h + 8}, ui::rgba(255, 255, 255, 250), 4);
            canvas.strokeRect({knobX - 5, barR.y - 4, 10, barR.h + 8}, ui::rgba(15, 23, 42, 240), 2, 4);
        }

        const int btnW = (box.w - 52) / 2;
        ui::Rect okBtn{box.x + 20, box.y + box.h - 70, btnW, 48};
        ui::Rect cancelBtn{okBtn.x + btnW + 12, okBtn.y, btnW, 48};
        drawPillButton(canvas, fonts_, okBtn, ui::formatPromptText(loftText("[X] Confirmar Cor Livre")), colorPickerRow_ == 3, kEmerald);
        drawPillButton(canvas, fonts_, cancelBtn, loftText("Cancelar"), false, kBorderMuted);
        return;
    }

    for (int rowIdx = 0; rowIdx < kDesignCategoryRowCount; ++rowIdx) {
        const auto& def = kDesignRows[static_cast<size_t>(rowIdx)];
        const bool rowFocused = (designSectionIdx_ == rowIdx);
        const ui::Rect rowR = designRowRect(box, rowIdx);
        canvas.fillRect(rowR, rowFocused ? ui::rgba(28, 40, 64, 235) : kPanelSubBg, 12);
        canvas.strokeRect(rowR, rowFocused ? kBorderFocus : ui::rgba(72, 88, 120, 95), rowFocused ? 2 : 1, 12);

        const auto& opts = designOptionsForKind(def.kind);
        const int nOpts = static_cast<int>(opts.size());
        const AvatarUnifiedRowLayout U = computeAvatarUnifiedRowLayout(rowR, AvatarRowKind::CategoryWithColor, nOpts, 0);
        std::string* curField = designStyleFieldForKind(draftRoomStyle_, def.kind);
        const std::string curId = curField ? *curField : "";
        const SurfaceOptionSpec* curSpec = findSurfaceOption(def.kind, curId);

        // Left-zone header: Category title + equipped style name
        fonts_.bold.draw(canvas, loftText(def.title), rowR.x + 14, rowR.y + 7, 15,
                         rowFocused ? kTextPrimary : kTextSecondary);
        if (curSpec) {
            const std::string eqTxt = loftText(curSpec->name);
            const int ew = fonts_.semibold.measure(eqTxt, 13);
            fonts_.semibold.draw(canvas, eqTxt, (U.dividerX - 14) - ew, rowR.y + 8, 13, kEmerald);
        }

        // Left-zone visual pattern thumbnails
        for (int i = 0; i < nOpts; ++i) {
            const SurfaceOptionSpec& opt = opts[static_cast<size_t>(i)];
            const bool equipped = (curId == opt.id);
            const bool focused = rowFocused && (designColIdx_ == i);
            const bool unlocked = map_.isOptionUnlocked(def.kind, opt.id);

            const ui::Rect cardR{U.cardX0 + i * (U.cardW + U.cardGap), U.stripY, U.cardW, U.cardH};
            const ui::Color cardBg = focused ? kRowFocusBg
                                   : (equipped ? ui::rgba(16, 48, 44, 215) : kRowBg);
            canvas.fillRect(cardR, cardBg, 10);

            const ui::Rect thumbR{cardR.x + 5, cardR.y + 5, cardR.w - 10, 66};
            LoftRenderer::drawDesignOptionThumbnail(canvas, thumbR, def.kind, opt.id, draftRoomStyle_, nowSec);
            canvas.strokeRect(thumbR, ui::rgba(255, 255, 255, 28), 1, 8);

            if (equipped) {
                canvas.fillCircle(static_cast<float>(thumbR.x + thumbR.w - 8),
                                  static_cast<float>(thumbR.y + 8), 5.0f, kEmerald);
            }
            if (!unlocked && opt.price > 0) {
                const std::string pTxt = std::to_string(opt.price) + "G";
                const int pw = fonts_.bold.measure(pTxt, 10) + 8;
                const ui::Color pCol = currencyColor(opt.currency);
                ui::Rect badge{thumbR.x + 3, thumbR.y + 3, pw, 16};
                canvas.fillRect(badge, ui::rgba(10, 14, 24, 225), 4);
                canvas.strokeRect(badge, pCol, 1, 4);
                fonts_.bold.draw(canvas, pTxt, badge.x + 4, badge.y + 2, 10, pCol);
            }

            const int lw = fonts_.semibold.measure(loftText(opt.name), 12);
            const int lx = cardR.x + std::max(4, (cardR.w - lw) / 2);
            fonts_.semibold.drawTruncated(canvas, loftText(opt.name), lx, cardR.y + 76, 12, cardR.w - 8,
                                          focused ? kTextPrimary : (equipped ? kEmerald : kTextSecondary));

            if (focused) {
                canvas.strokeRect(cardR, kBorderFocus, 2, 10);
            } else if (equipped) {
                canvas.strokeRect(cardR, kEmeraldBorder, 2, 10);
            } else {
                canvas.strokeRect(cardR, ui::rgba(72, 88, 120, 110), 1, 10);
            }
        }

        // Right-zone inline Colors (8x2 swatches + Cor Livre HSL)
        canvas.fillRect({U.dividerX, rowR.y + 10, 1, rowR.h - 20}, ui::rgba(255, 255, 255, 22));

        const ui::Color* cp = designColorPtrForSlot(draftRoomStyle_, def.colorSlot);
        const ui::Color curCol = cp ? *cp : ui::rgba(255, 255, 255);
        const bool isCustom = std::string_view(paletteColorName(kRichPalette, curCol)) == "Personalizada";
        const int focusSwatch = designColIdx_ - nOpts;
        const bool inspectSwatch = rowFocused && focusSwatch >= 0 && focusSwatch < 16;
        const ui::Color displayColor = inspectSwatch ? kRichPalette[focusSwatch].color : curCol;
        const std::string colTxt = paletteColorName(kRichPalette, displayColor) == std::string_view("Personalizada")
                                       ? formatHexColor(displayColor) : loftText(paletteColorName(kRichPalette, displayColor));
        const bool freePalette = map_.isOptionUnlocked("surface_all", def.kind) ||
                                 (std::string_view(def.kind) == "winDecor" && draftRoomStyle_.windowDecor == "none");
        RoomStyle preview = draftRoomStyle_;
        *designColorPtrForSlot(preview, def.colorSlot) = displayColor;
        int colorPrice = 0;
        for (const auto& line : map_.unownedInRoomStyle(preview)) {
            if ((line.kind == "surface_color" && line.id == std::string(def.kind) + ":" + formatHexColor(displayColor)) ||
                (line.kind == "surface_all" && line.id == def.kind))
                colorPrice = line.unitPrice;
        }
        fonts_.bold.draw(canvas, std::string(loftText("Cor • ")) + formatIntDots(colorPrice) + "G", U.colorX0, rowR.y + 8, 13,
                         rowFocused ? kTextPrimary : kTextSecondary);
        const int cwTxt = fonts_.semibold.measure(colTxt, 12);
        fonts_.semibold.drawTruncated(canvas, colTxt, std::max(U.colorX0 + 92, rowR.x + rowR.w - cwTxt - 14),
                                      rowR.y + 9, 12, U.colorW - 92, kTextDim);

        for (int i = 0; i < 16; ++i) {
            const int c = i % kColorSwatchColumns;
            const int r = i / kColorSwatchColumns;
            const ui::Color swCol = kRichPalette[static_cast<size_t>(i)].color;
            const bool equipped = (colorDistSq(swCol, curCol) == 0);
            const bool focused = rowFocused && (designColIdx_ == nOpts + i);
            const ui::Rect swR{U.colorX0 + c * (U.swW + U.swGapX),
                               U.stripY + r * (U.swH + U.swGapY),
                               U.swW, U.swH};

            canvas.fillRect(swR, swCol, 6);
            if (focused) {
                canvas.strokeRect({swR.x - 2, swR.y - 2, swR.w + 4, swR.h + 4}, kBorderFocus, 2, 7);
                canvas.strokeRect(swR, ui::rgba(255, 255, 255, 235), 2, 6);
            } else if (equipped) {
                canvas.strokeRect(swR, ui::rgba(255, 255, 255, 235), 2, 6);
                canvas.fillCircle(static_cast<float>(swR.x + swR.w / 2),
                                  static_cast<float>(swR.y + swR.h / 2), 3.5f, ui::rgba(255, 255, 255, 230));
            } else {
                canvas.strokeRect(swR, ui::rgba(255, 255, 255, 60), 1, 6);
            }
        }

        const bool hslFocused = rowFocused && (designColIdx_ == nOpts + 16);
        canvas.fillRect(U.hslBtn, hslFocused ? ui::rgba(59, 130, 246, 85) : ui::rgba(36, 46, 68, 225), 8);
        for (int seg = 0; seg < 6; ++seg) {
            const ui::Color rc = hslToRgb(static_cast<float>(seg) * 60.0f, 90.0f, 56.0f);
            canvas.fillRect({U.hslBtn.x + 10 + seg * 5, U.hslBtn.y + 8, 5, U.hslBtn.h - 16}, rc);
        }
        const std::string hslTxt = freePalette ? (isCustom ? "HSL " + formatHexColor(curCol) : loftText("Cor Livre HSL")) : "HSL • 1.000G";
        const ui::Color hslBorder = hslFocused ? kBorderFocus : (isCustom ? kEmeraldBorder : kBorderMuted);
        fonts_.bold.drawTruncated(canvas, hslTxt, U.hslBtn.x + 48,
                                  fonts_.bold.centeredY(U.hslBtn.y, U.hslBtn.h, 13), 13, U.hslBtn.w - 56,
                                  hslFocused ? kTextPrimary : kTextSecondary);
        canvas.strokeRect(U.hslBtn, hslBorder, hslFocused ? 2 : 1, 8);
    }

    const auto unowned = map_.unownedInRoomStyle(draftRoomStyle_);
    std::string btnTxt;
    ui::Color accent = kEmerald;
    if (unowned.empty()) {
        btnTxt = loftText("Salvar Alteracoes");
    } else if (unowned.size() == 1) {
        btnTxt = "Comprar Item (" + formatPriceShort(unowned[0].currency, unowned[0].unitPrice) + ")";
        accent = currencyColor(unowned[0].currency);
    } else {
        btnTxt = std::string(loftText("Comprar no Carrinho (")) + loftCountText("%1 item", "%1 itens", static_cast<int>(unowned.size())) + ")";
        accent = kGold;
    }

    ui::Rect footerBtn{box.x + 16, box.y + box.h - 68, box.w - 32, 50};
    drawPillButton(canvas, fonts_, footerBtn, btnTxt, designSectionIdx_ == kDesignSaveRowIdx, accent);
}

void LoftScreen::renderShopModal(ui::Canvas& canvas, float nowSec) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = shopModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kGoldBorder);

    fonts_.bold.draw(canvas, loftText("Loja do Loft"), box.x + 28, box.y + 18, 26, kTextPrimary);

    const auto items = filterShopItems(shopTab_, onlineAccount_, std::as_const(lastSnapshot_)["shopHiddenItems"]);
    const int count = static_cast<int>(items.size());

    const std::string hdrInfo = ui::formatPromptText(loftText("[L1 / R1] Categoria")) + "  •  " + loftCountText("%1 item", "%1 itens", count);
    const int hiw = fonts_.regular.measure(hdrInfo, 15);
    fonts_.regular.draw(canvas, hdrInfo, box.x + box.w - hiw - 28, box.y + 25, 15, kTextDim);

    const auto tabRects = computeShopTabRects(box, fonts_);
    for (int t = 0; t < kShopTabCount; ++t) {
        const ui::Rect& tr = tabRects[static_cast<size_t>(t)];
        const bool active = (shopTab_ == t);
        canvas.fillRect(tr, active ? ui::rgba(245, 158, 11, 56) : kPanelSubBg, 8);
        canvas.strokeRect(tr, active ? kGold : kBorderMuted, active ? 2 : 1, 8);
        const char* lbl = loftText(shopCategoryLabel(static_cast<ShopCategory>(t)));
        const int lw = fonts_.semibold.measure(lbl, 14);
        fonts_.semibold.draw(canvas, lbl, tr.x + (tr.w - lw) / 2,
                             fonts_.semibold.centeredY(tr.y, tr.h, 14), 14,
                             active ? kGold : kTextSecondary);
    }

    const ShopGridLayout G = computeShopGridLayout(box, tabRects);
    canvas.fillRect({box.x + 28, G.dividerY, box.w - 56, 1}, ui::rgba(255, 255, 255, 24));

    const int totalRows = (count > 0) ? ((count + G.cols - 1) / G.cols) : 0;
    const int maxRowScroll = std::max(0, totalRows - G.visibleRows);
    if (count > 0) {
        shopItemIdx_ = std::clamp(shopItemIdx_, 0, count - 1);
        const int focusRow = shopItemIdx_ / G.cols;
        if (focusRow < shopScrollOffset_) shopScrollOffset_ = focusRow;
        if (focusRow >= shopScrollOffset_ + G.visibleRows) shopScrollOffset_ = focusRow - G.visibleRows + 1;
        shopScrollOffset_ = std::clamp(shopScrollOffset_, 0, maxRowScroll);
    } else {
        shopItemIdx_ = 0;
        shopScrollOffset_ = 0;
    }

    canvas.setClip({box.x + 20, G.gridArea.y - 4, G.gridArea.w + 16, G.gridArea.h + 8});
    for (int r = 0; r < G.visibleRows; ++r) {
        for (int c = 0; c < G.cols; ++c) {
            const int idx = (shopScrollOffset_ + r) * G.cols + c;
            if (idx >= count) break;

            const FurnitureSpec* spec = items[static_cast<size_t>(idx)];
            const ui::Rect card = shopGridCardRect(G, r, c);
            const bool sel = (idx == shopItemIdx_);

            canvas.fillRect(card, sel ? kRowFocusBg : kRowBg, 12);
            canvas.strokeRect(card, sel ? kGold : kBorderMuted, sel ? 2 : 1, 12);

            const ui::Rect thumbR{card.x + 10, card.y + 10, card.w - 20, std::max(72, card.h - 86)};
            LoftRenderer::drawFurnitureThumbnail(canvas, fonts_, thumbR, *spec, nowSec);

            // Top-left category tag inside thumbnail
            const char* catTag = loftText(shopCategoryShortTag(furnitureShopCategory(*spec)));
            const int ctw = fonts_.semibold.measure(catTag, 11) + 12;
            const ui::Rect catPill{thumbR.x + 6, thumbR.y + 6, ctw, 20};
            canvas.fillRect(catPill, ui::rgba(10, 14, 24, 215), 5);
            canvas.strokeRect(catPill, ui::rgba(148, 163, 184, 95), 1, 5);
            fonts_.semibold.draw(canvas, catTag, catPill.x + 6,
                                 fonts_.semibold.centeredY(catPill.y, catPill.h, 11), 11, kTextSecondary);

            // Top-right owned count badge (counts custom colors & partial consumables!)
            const int owned = map_.inventoryTotalCountForCatalog(spec->id);
            if (owned > 0) {
                const std::string ownTxt = "No inv.: " + std::to_string(owned);
                const int ow = fonts_.bold.measure(ownTxt, 11) + 12;
                const ui::Rect ownPill{thumbR.x + thumbR.w - ow - 6, thumbR.y + 6, ow, 20};
                canvas.fillRect(ownPill, ui::rgba(10, 32, 26, 232), 5);
                canvas.strokeRect(ownPill, kEmeraldBorder, 1, 5);
                fonts_.bold.draw(canvas, ownTxt, ownPill.x + 6,
                                 fonts_.bold.centeredY(ownPill.y, ownPill.h, 11), 11, kEmerald);
            }

            if (spec->colorChannels > 0) {
                const std::string custTxt = "Personalizavel";
                const int cw2 = fonts_.semibold.measure(custTxt, 10) + 10;
                const ui::Rect custPill{thumbR.x + thumbR.w - cw2 - 6, thumbR.y + thumbR.h - 24, cw2, 18};
                canvas.fillRect(custPill, ui::rgba(10, 14, 24, 210), 4);
                canvas.strokeRect(custPill, ui::rgba(96, 165, 250, 130), 1, 4);
                fonts_.semibold.draw(canvas, custTxt, custPill.x + 5,
                                     fonts_.semibold.centeredY(custPill.y, custPill.h, 10), 10, ui::rgba(147, 197, 253));
            }

            // Card footer: item title + size/meta + Gold price pill
            fonts_.bold.drawTruncated(canvas, loftText(spec->name), card.x + 12, card.y + card.h - 68,
                                      18, card.w - 24, sel ? kTextPrimary : kTextSecondary);

            const std::string priceTxt = formatPriceShort(spec->currency, shopBasePrice(*spec));
            const int pricePillW = fonts_.bold.measure(priceTxt, 15) + 20;
            const ui::Rect pricePill{card.x + card.w - pricePillW - 12, card.y + card.h - 38, pricePillW, 26};
            canvas.fillRect(pricePill, kGoldBg, 8);
            canvas.strokeRect(pricePill, kGoldBorder, 1, 8);
            fonts_.bold.draw(canvas, priceTxt, pricePill.x + 10,
                             fonts_.bold.centeredY(pricePill.y, pricePill.h, 15), 15, kGold);

            std::string meta = std::to_string(spec->w) + "x" + std::to_string(spec->h);
            if (spec->consumable.enabled) {
                meta += " • " + std::to_string(spec->consumable.maxUses) + " porcoes";
            } else if (spec->rotatable) {
                meta += " • Giratorio";
            }
            fonts_.regular.drawTruncated(canvas, meta, card.x + 12,
                                         fonts_.regular.centeredY(pricePill.y, pricePill.h, 13),
                                         13, std::max(40, card.w - pricePillW - 36), kTextDim);
        }
    }
    canvas.resetClip();

    // Vertical scrollbar when grid overflows visible rows
    if (totalRows > G.visibleRows) {
        ui::Rect track{box.x + box.w - 26, G.gridArea.y, 8, G.gridArea.h};
        canvas.fillRect(track, ui::rgba(255, 255, 255, 20), 4);
        const int thumbH = std::max(36, (G.gridArea.h * G.visibleRows) / std::max(1, totalRows));
        const int thumbY = G.gridArea.y + ((G.gridArea.h - thumbH) * shopScrollOffset_) / std::max(1, maxRowScroll);
        canvas.fillRect({track.x, thumbY, track.w, thumbH}, kGold, 4);
    }
}

void LoftScreen::renderShopPreviewModal(ui::Canvas& canvas, float nowSec) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = shopPreviewModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kGoldBorder);

    std::string title = previewItemId_;
    std::string desc;
    std::string categoryLbl = "Item";
    std::string metaTxt;
    Currency cur = Currency::Gold;
    int price = 0;
    const FurnitureSpec* fSpec = (previewKind_ == "furn") ? findFurnitureSpec(previewItemId_) : nullptr;
    const int channels = fSpec ? fSpec->colorChannels : 0;
    const bool canSpin = fSpec && (isSofaId(fSpec->id) || isChairId(fSpec->id) || isRugId(fSpec->id));
    const auto& itemPalette = fSpec ? furniturePresetPaletteForItem(fSpec->id) : outfitPresetPalette();

    if (fSpec) {
        title = loftText(fSpec->name);
        desc = loftText(fSpec->description);
        cur = fSpec->currency;
        price = furnitureCustomColorPrice(*fSpec,
                                          (channels >= 1) ? previewPrimaryColor_ : 0,
                                          (channels >= 2) ? previewSecondaryColor_ : 0,
                                          shopBasePrice(*fSpec));
        categoryLbl = fSpec->isMinigame ? "Minigame" : (fSpec->consumable.enabled ? loftText("Comida & Bebida") : loftText("Movel"));
        metaTxt = "Tamanho: " + std::to_string(fSpec->w) + "x" + std::to_string(fSpec->h) + " tiles";
        if (fSpec->rotatable) metaTxt += "  •  Giratorio";
        if (fSpec->consumable.enabled) metaTxt += "  •  " + std::to_string(fSpec->consumable.maxUses) + " porcoes";
        if (fSpec->light.enabled) metaTxt += "  •  Emite luz";
        if (channels == 1) metaTxt += "  •  1 cor";
        else if (channels == 2) metaTxt += "  •  2 cores";
    } else if (previewKind_ != "furn") {
        if (const SurfaceOptionSpec* ss = findSurfaceOption(previewKind_, previewItemId_)) {
            title = loftText(ss->name);
            desc = loftText(ss->description);
            cur = ss->currency;
            price = ss->price;
            categoryLbl = (previewKind_ == "floor") ? loftText("Padrao de Chao")
                        : (previewKind_ == "wall") ? loftText("Padrao de Parede") : loftText("Decoracao de Janela");
        }
    }

    // Left large live item preview inside user's room style & lighting (with live chosen colors & rotation!)
    ui::Rect previewBox{box.x + 28, box.y + 28, 464, box.h - 56};
    canvas.fillRect(previewBox, ui::rgba(10, 14, 22, 235), 14);
    canvas.strokeRect(previewBox, kBorderMuted, 2, 14);
    LoftRenderer::drawShopItemPreview(canvas, fonts_, previewBox, map_, previewKind_, previewItemId_, nowSec,
                                      (channels >= 1) ? previewPrimaryColor_ : 0,
                                      (channels >= 2) ? previewSecondaryColor_ : 0,
                                      canSpin ? previewRot_ : -1);
    canvas.strokeRect(previewBox, kBorderMuted, 2, 14);

    if (canSpin) {
        static constexpr const char* kRotNames[4] = {"Costas", "Dir.", "Frente", "Esq."};
        ui::Rect spinBtn{previewBox.x + previewBox.w - 126, previewBox.y + previewBox.h - 44, 114, 34};
        canvas.fillRect(spinBtn, ui::rgba(15, 23, 42, 225), 8);
        canvas.strokeRect(spinBtn, kBorderFocus, 1, 8);
        const char* rotLbl = (fSpec && isRugId(fSpec->id))
                                 ? (((previewRot_ % 2) == 0) ? "Horiz." : "Vert.")
                                 : kRotNames[((previewRot_ % 4) + 4) % 4];
        const std::string spTxt = std::string("Girar: ") + rotLbl;
        const int spW = fonts_.semibold.measure(spTxt, 13);
        fonts_.semibold.draw(canvas, spTxt, spinBtn.x + (spinBtn.w - spW) / 2,
                             fonts_.semibold.centeredY(spinBtn.y, spinBtn.h, 13), 13, kTextPrimary);
    }

    // Right details pane
    const int rx = previewBox.x + previewBox.w + 32;
    const int rw = box.x + box.w - rx - 28;
    drawModeTag(canvas, fonts_, rx, box.y + 24, categoryLbl);

    fonts_.bold.drawTruncated(canvas, title, rx, box.y + 60, 28, rw, kTextPrimary);

    if (!metaTxt.empty()) {
        fonts_.semibold.drawTruncated(canvas, metaTxt, rx, box.y + 98, 15, rw, kTextDim);
    }

    int descY = metaTxt.empty() ? box.y + 104 : box.y + 124;
    const int maxDescLines = (channels > 0) ? 2 : 7;
    const int descSz = (channels > 0) ? 17 : 20;
    auto lines = fonts_.regular.wrap(desc, descSz, rw, maxDescLines);
    for (const auto& l : lines) {
        fonts_.regular.draw(canvas, l, rx, descY, descSz, kTextSecondary);
        descY += (channels > 0) ? 24 : 30;
    }

    // Interactive 1- or 2-channel furniture color customization (Standard Presets + Inline Free HSL!)
    if (channels > 0 && fSpec) {
        if (colorPickerOpen_) {
            const int ch = std::clamp(colorPickerTargetSec_ - 10, 0, 1);
            const ui::Color curCol = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
            const std::string chName = (ch == 0) ? fSpec->colorLabel1 : fSpec->colorLabel2;
            const int panelY = box.y + 188;

            ui::Rect hdr{rx, panelY, rw, 50};
            canvas.fillRect(hdr, kPanelSubBg, 10);
            canvas.strokeRect(hdr, kBorderMuted, 1, 10);
            ui::Rect sw{hdr.x + 10, hdr.y + 9, 32, 32};
            canvas.fillRect(sw, curCol, 7);
            canvas.strokeRect(sw, ui::rgba(255, 255, 255, 220), 2, 7);
            fonts_.bold.drawTruncated(canvas, std::string(loftText("Cor Livre HSL: ")) + chName, hdr.x + 52, hdr.y + 6, 16, hdr.w - 64, kTextPrimary);
            fonts_.semibold.drawTruncated(canvas, formatHexColor(curCol) + "  •  Pintura personalizada (+50%)",
                                          hdr.x + 52, hdr.y + 27, 13, hdr.w - 64, kGold);

            const int barX = rx + 16;
            const int barW = rw - 32;
            const char* sliderNames[3] = {"Matiz (Cor)", "Saturacao", "Luminosidade"};
            const float sliderVals[3] = {
                colorPickerH_ / 360.0f,
                colorPickerS_ / 100.0f,
                (colorPickerL_ - 12.0f) / 80.0f
            };
            for (int row = 0; row < 3; ++row) {
                const bool foc = (colorPickerRow_ == row);
                ui::Rect card{rx, panelY + 58 + row * 68, rw, 60};
                canvas.fillRect(card, foc ? kRowFocusBg : kRowBg, 8);
                if (foc) canvas.strokeRect(card, kBorderFocus, 2, 8);
                fonts_.semibold.draw(canvas, sliderNames[row], card.x + 14, card.y + 5, 13,
                                     foc ? kTextPrimary : kTextSecondary);
                ui::Rect barR{barX, card.y + 26, barW, 24};
                const int segs = 48;
                for (int s = 0; s < segs; ++s) {
                    const float t = (static_cast<float>(s) + 0.5f) / static_cast<float>(segs);
                    ui::Color sc = curCol;
                    if (row == 0) sc = hslToRgb(t * 360.0f, 92.0f, 54.0f);
                    else if (row == 1) sc = hslToRgb(colorPickerH_, t * 100.0f, std::clamp(colorPickerL_, 36.0f, 64.0f));
                    else sc = hslToRgb(colorPickerH_, colorPickerS_, 12.0f + t * 80.0f);
                    const int sx0 = barR.x + (s * barR.w) / segs;
                    const int sx1 = barR.x + ((s + 1) * barR.w) / segs;
                    canvas.fillRect({sx0, barR.y, std::max(1, sx1 - sx0), barR.h}, sc);
                }
                canvas.strokeRect(barR, ui::rgba(255, 255, 255, 95), 1, 5);
                const int knobX = barR.x + static_cast<int>(std::round(std::clamp(sliderVals[row], 0.0f, 1.0f) * static_cast<float>(barR.w)));
                canvas.fillRect({knobX - 4, barR.y - 3, 8, barR.h + 6}, ui::rgba(255, 255, 255, 245), 3);
                canvas.strokeRect({knobX - 4, barR.y - 3, 8, barR.h + 6}, ui::rgba(15, 23, 42, 240), 1, 3);
            }

            ui::Rect okBtn{rx, panelY + 266, (rw - 12) / 2, 42};
            ui::Rect cancelBtn{okBtn.x + okBtn.w + 12, okBtn.y, okBtn.w, 42};
            drawPillButton(canvas, fonts_, okBtn, loftText("Aplicar Cor"), colorPickerRow_ == 3, kEmerald);
            drawPillButton(canvas, fonts_, cancelBtn, loftText("Cancelar"), false, kBorderMuted);
        } else {
            for (int ch = 0; ch < channels; ++ch) {
                ui::Rect card = shopPreviewChannelCardRect(box, ch);
                const bool rowFocused = (previewColorRow_ == ch);
                canvas.fillRect(card, rowFocused ? kRowFocusBg : kRowBg, 10);
                canvas.strokeRect(card, rowFocused ? kBorderFocus : ui::rgba(255, 255, 255, 28), rowFocused ? 2 : 1, 10);

                const ui::Color activeCol = (ch == 0) ? previewPrimaryColor_ : previewSecondaryColor_;
                const ui::Color defCol = (ch == 0) ? fSpec->defaultColor1 : fSpec->defaultColor2;
                const std::string& lbl = (ch == 0) ? fSpec->colorLabel1 : fSpec->colorLabel2;
                const bool isNeonRgbMode = (fSpec->id == "lamp_neon" && ch == 0);
                std::string colStatus = isNeonRgbMode ? "Ciclo RGB" : "Original";
                bool isCustomHsl = false;
                if (activeCol != 0) {
                    std::string pname;
                    if (isStandardFurniturePresetColor(fSpec->id, activeCol, &pname)) {
                        colStatus = pname;
                    } else {
                        colStatus = "HSL " + formatHexColor(activeCol) + " (+50%)";
                        isCustomHsl = true;
                    }
                }
                const std::string chTitle = (channels == 2 ? ("Cor " + std::to_string(ch + 1) + ": ") : "Cor: ") + lbl;
                fonts_.bold.draw(canvas, chTitle, card.x + 12, card.y + 8, 14, rowFocused ? kTextPrimary : kTextSecondary);
                const int stW = fonts_.semibold.measure(colStatus, 13);
                fonts_.semibold.draw(canvas, colStatus, card.x + card.w - stW - 12, card.y + 8, 13,
                                     isCustomHsl ? kGold : ((activeCol != 0 || isNeonRgbMode) ? kEmerald : kTextDim));

                for (int col = 0; col < 18; ++col) {
                    ui::Rect sw = shopPreviewSwatchRect(card, col);
                    const bool swFoc = rowFocused && (previewColorCol_ == col);
                    if (col == 0) {
                        // Original / RGB cycle default swatch
                        if (isNeonRgbMode) {
                            for (int seg = 0; seg < 4; ++seg) {
                                const ui::Color rc = hslToRgb(static_cast<float>(seg) * 85.0f + 185.0f, 95.0f, 55.0f);
                                const int sx0 = sw.x + (seg * sw.w) / 4;
                                const int sx1 = sw.x + ((seg + 1) * sw.w) / 4;
                                canvas.fillRect({sx0, sw.y, std::max(1, sx1 - sx0), sw.h}, rc, seg == 0 || seg == 3 ? 4 : 0);
                            }
                        } else {
                            canvas.fillRect(sw, defCol != 0 ? defCol : ui::rgba(71, 85, 105), 6);
                        }
                        const char* zeroTag = isNeonRgbMode ? "RGB" : "Ori";
                        const int ow = fonts_.bold.measure(zeroTag, 11);
                        fonts_.bold.draw(canvas, zeroTag, sw.x + (sw.w - ow) / 2,
                                         fonts_.bold.centeredY(sw.y, sw.h, 11), 11, ui::rgba(255, 255, 255, 245));
                        const bool eq = (activeCol == 0);
                        if (swFoc) canvas.strokeRect({sw.x - 2, sw.y - 2, sw.w + 4, sw.h + 4}, kBorderFocus, 2, 7);
                        canvas.strokeRect(sw, eq ? ui::rgba(255, 255, 255, 245) : ui::rgba(255, 255, 255, 65), eq ? 2 : 1, 6);
                    } else if (col <= 16) {
                        const ui::Color sc = itemPalette[static_cast<size_t>(col - 1)].color;
                        const bool eq = (activeCol != 0 && ((activeCol & 0x00FFFFFFu) == (sc & 0x00FFFFFFu)));
                        canvas.fillRect(sw, sc, 6);
                        if (swFoc) canvas.strokeRect({sw.x - 2, sw.y - 2, sw.w + 4, sw.h + 4}, kBorderFocus, 2, 7);
                        canvas.strokeRect(sw, eq ? ui::rgba(255, 255, 255, 245) : ui::rgba(255, 255, 255, 55), eq ? 2 : 1, 6);
                        if (eq) {
                            canvas.fillCircle(static_cast<float>(sw.x + sw.w / 2),
                                              static_cast<float>(sw.y + sw.h / 2), 3.5f, ui::rgba(255, 255, 255, 235));
                        }
                    } else {
                        // Free HSL rainbow swatch button
                        canvas.fillRect(sw, swFoc ? ui::rgba(59, 130, 246, 110) : ui::rgba(36, 46, 68, 230), 6);
                        for (int seg = 0; seg < 6; ++seg) {
                            const ui::Color rc = hslToRgb(static_cast<float>(seg) * 60.0f, 90.0f, 56.0f);
                            canvas.fillRect({sw.x + 4 + seg * 6, sw.y + 4, 6, 6}, rc);
                        }
                        const int hw = fonts_.bold.measure("HSL", 11);
                        fonts_.bold.draw(canvas, "HSL", sw.x + (sw.w - hw) / 2, sw.y + 13, 11,
                                         isCustomHsl ? kGold : kTextPrimary);
                        if (swFoc) canvas.strokeRect({sw.x - 2, sw.y - 2, sw.w + 4, sw.h + 4}, kBorderFocus, 2, 7);
                        canvas.strokeRect(sw, isCustomHsl ? kGoldBorder : kBorderMuted, isCustomHsl ? 2 : 1, 6);
                    }
                }
            }
        }
    }

    const int balance = displayedGold();
    const bool affordable = (balance >= price);
    const bool hasCustomSurcharge = (fSpec && price > shopBasePrice(*fSpec));

    ui::Rect priceCard{rx, box.y + box.h - 172, rw, 68};
    canvas.fillRect(priceCard, kGoldBg, 12);
    canvas.strokeRect(priceCard, kGoldBorder, 1, 12);
    fonts_.semibold.draw(canvas, loftText(hasCustomSurcharge ? "Preco (Cor Especial HSL)" : "Preco"),
                         priceCard.x + 16, priceCard.y + 10, 14, kTextSecondary);
    fonts_.bold.draw(canvas, formatPriceShort(cur, price), priceCard.x + 16, priceCard.y + 31, 24, currencyColor(cur));

    const std::string balTxt = affordable ? (std::string(loftText("Disponivel: ")) + formatIntDots(balance))
                                          : (std::string(loftText("Faltam ")) + formatIntDots(price - balance));
    const int bw = fonts_.semibold.measure(balTxt, 16);
    fonts_.semibold.draw(canvas, balTxt, priceCard.x + priceCard.w - bw - 16,
                         fonts_.semibold.centeredY(priceCard.y, priceCard.h, 16), 16,
                         affordable ? kTextPrimary : kDanger);

    const bool buyFocused = !colorPickerOpen_ && (channels == 0 || previewColorRow_ >= channels);
    ui::Rect buyBtn{rx, box.y + box.h - 86, (rw - 16) / 2, 52};
    ui::Rect backBtn{buyBtn.x + buyBtn.w + 16, buyBtn.y, buyBtn.w, 52};
    drawPillButton(canvas, fonts_, buyBtn, loftText("Comprar"), buyFocused, affordable ? kEmerald : kDanger);
    drawPillButton(canvas, fonts_, backBtn, loftText("Voltar"), false, kBorderMuted);
}

void LoftScreen::renderAvatarEditorModal(ui::Canvas& canvas) {
    ScopedAvatarVis avVisScope(map_, onlineAccount_, std::as_const(lastSnapshot_)["avatarHiddenItems"]);
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = avatarModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kBorderFocus);

    fonts_.bold.draw(canvas, loftText("Editar Avatar"), box.x + 24, box.y + 18, 26, kTextPrimary);
    const std::string subHint = ui::formatPromptText(loftText("Miniaturas a esquerda  •  Cores a direita  •  [X] Aplicar item/cor  •  [Options] Salvar / Carrinho"));
    const int shW = fonts_.regular.measure(subHint, 15);
    fonts_.regular.draw(canvas, subHint, box.x + box.w - shW - 26, box.y + 25, 15, kTextDim);

    // Fixed left column: 360 Avatar Preview + Rotate + Cor da Pele (8 natural presets + HSL) + Save CTA
    const AvatarLeftLayout L = computeAvatarLeftLayout(box);
    canvas.fillRect(L.pane, kPanelSubBg, 16);
    canvas.strokeRect(L.pane, kBorderMuted, 1, 16);

    canvas.fillCircle(static_cast<float>(L.avatarCx), static_cast<float>(L.avatarFootY - 4), 68.0f, ui::rgba(0, 0, 0, 78));
    LoftRenderer::drawModularAvatar(canvas, &fonts_, L.avatarCx, L.avatarFootY, 4.1f, draftAvatarCfg_,
                                    previewFacing_, 0.0f, false, false, nullptr, "");

    const std::string dirTxt = std::string(loftText("Direcao: ")) + loftText(facingLabelPt(previewFacing_));
    const int dw = fonts_.semibold.measure(dirTxt, 15);
    fonts_.semibold.draw(canvas, dirTxt, L.avatarCx - dw / 2, L.dirTextY, 15, kTextSecondary);

    drawPillButton(canvas, fonts_, L.rotL, ui::formatPromptText(loftText("[L1] Girar")), false, kBorderMuted);
    drawPillButton(canvas, fonts_, L.rotR, ui::formatPromptText(loftText("Girar [R1]")), false, kBorderMuted);

    canvas.fillRect({L.pane.x + 18, L.dividerY, L.pane.w - 36, 1}, ui::rgba(255, 255, 255, 24));

    // Cor da Pele (8 natural skin presets + Cor Livre HSL) right alongside the avatar preview!
    {
        const bool skinFocused = !colorPickerOpen_ && (avatarSectionIdx_ == kAvatarSkinRowIdx);
        canvas.fillRect(L.skinCard, skinFocused ? ui::rgba(28, 40, 64, 235) : ui::rgba(16, 22, 36, 210), 12);
        canvas.strokeRect(L.skinCard, skinFocused ? kBorderFocus : ui::rgba(72, 88, 120, 95), skinFocused ? 2 : 1, 12);

        const ui::Color curSkin = draftAvatarCfg_.skinColor;
        const char* skinName = paletteColorName(kSkinPalette, curSkin);
        const bool isCustomSkin = (std::string(skinName) == "Personalizada");
        const std::string skinLbl = isCustomSkin ? formatHexColor(curSkin) : std::string(loftText(skinName));

        fonts_.bold.draw(canvas, loftText("Cor da Pele"), L.skinCard.x + 12, L.skinCard.y + 8, 14,
                         skinFocused ? kTextPrimary : kTextSecondary);
        const int snW = fonts_.semibold.measure(skinLbl, 12);
        fonts_.semibold.draw(canvas, skinLbl, L.skinCard.x + L.skinCard.w - snW - 12, L.skinCard.y + 9, 12, kTextDim);

        for (int i = 0; i < static_cast<int>(kSkinPalette.size()); ++i) {
            const ui::Color swCol = kSkinPalette[static_cast<size_t>(i)].color;
            const bool equipped = (colorDistSq(swCol, curSkin) == 0);
            const bool focused = skinFocused && (avatarColIdx_ == i);
            const ui::Rect swR = L.skinSwatch[i];
            canvas.fillRect(swR, swCol, 7);
            if (focused) {
                canvas.strokeRect({swR.x - 2, swR.y - 2, swR.w + 4, swR.h + 4}, kBorderFocus, 2, 8);
                canvas.strokeRect(swR, ui::rgba(255, 255, 255, 235), 2, 7);
            } else if (equipped) {
                canvas.strokeRect(swR, ui::rgba(255, 255, 255, 235), 2, 7);
                canvas.fillCircle(static_cast<float>(swR.x + swR.w / 2),
                                  static_cast<float>(swR.y + swR.h / 2), 4.0f, ui::rgba(255, 255, 255, 230));
            } else {
                canvas.strokeRect(swR, ui::rgba(255, 255, 255, 60), 1, 7);
            }
        }

        const bool hslFocused = skinFocused && (avatarColIdx_ == static_cast<int>(kSkinPalette.size()));
        canvas.fillRect(L.skinHslBtn, hslFocused ? ui::rgba(59, 130, 246, 85) : ui::rgba(36, 46, 68, 225), 8);
        for (int seg = 0; seg < 6; ++seg) {
            const ui::Color rc = hslToRgb(static_cast<float>(seg) * 60.0f, 90.0f, 56.0f);
            canvas.fillRect({L.skinHslBtn.x + 10 + seg * 5, L.skinHslBtn.y + 10, 5, L.skinHslBtn.h - 20}, rc);
        }
        const std::string hslTxt = isCustomSkin ? ("HSL " + formatHexColor(curSkin)) : loftText("Cor Livre HSL");
        fonts_.bold.drawTruncated(canvas, hslTxt, L.skinHslBtn.x + 48,
                                  fonts_.bold.centeredY(L.skinHslBtn.y, L.skinHslBtn.h, 13), 13, L.skinHslBtn.w - 56,
                                  hslFocused ? kTextPrimary : kTextSecondary);
        canvas.strokeRect(L.skinHslBtn, hslFocused ? kBorderFocus : (isCustomSkin ? kEmeraldBorder : kBorderMuted),
                          hslFocused ? 2 : 1, 8);
    }

    const auto unowned = pendingAvatarCart();
    int totalPendingGold = 0;
    for (const auto& entry : unowned) {
        totalPendingGold += entry.unitPrice * entry.qty;
    }
    std::string footerTxt = unowned.empty()
                                ? loftText("Salvar Avatar")
                                : (std::string(loftText("Carrinho (")) + loftCountText("%1 item", "%1 itens", static_cast<int>(unowned.size())) + " • " +
                                   formatIntDots(totalPendingGold) + "G)");
    drawPillButton(canvas, fonts_, L.saveBtn, footerTxt,
                   !colorPickerOpen_ && avatarSectionIdx_ == kAvatarSaveRowIdx,
                   unowned.empty() ? kEmerald : kGold);

    // Right column: either inline Free HSL Color Picker OR Unified Category Gallery (Thumbnails Left | Colors Right)
    const int rightX = L.pane.x + L.pane.w + 22;
    const int rightW = box.x + box.w - rightX - 24;
    const int listY = box.y + 66;
    const int listH = box.h - 90;

    if (colorPickerOpen_) {
        const ui::Color curCol = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
        const char* targetLabel = avatarColorPickerTitleForSlot(colorPickerTargetSec_);

        ui::Rect hdr{rightX, listY, rightW, 76};
        canvas.fillRect(hdr, kPanelSubBg, 12);
        canvas.strokeRect(hdr, kBorderMuted, 1, 12);
        ui::Rect bigSw{hdr.x + 14, hdr.y + 14, 48, 48};
        canvas.fillRect(bigSw, curCol, 10);
        canvas.strokeRect(bigSw, ui::rgba(255, 255, 255, 220), 2, 10);
        fonts_.bold.draw(canvas, targetLabel, hdr.x + 76, hdr.y + 12, 21, kTextPrimary);
        std::string hslSub = formatHexColor(curCol) +
                             ui::formatPromptText(loftText("   ([D-Pad] ou clique na barra  •  [O] Cancelar)"));
        for (const auto& row : kAvatarRows) {
            if (row.kind != AvatarRowKind::CategoryWithColor || row.colorSlot != colorPickerTargetSec_) continue;
            if (std::string_view(row.category) == "costume") continue;
            AvatarConfig preview = draftAvatarCfg_;
            *avatarColorPtrForSlot(preview, row.colorSlot) = curCol;
            if (const auto line = map_.pendingAvatarColor(row.category, preview)) {
                const char* label = loftText(line->kind.ends_with("_all") ? "Todas as cores" : "Cor da paleta");
                hslSub = formatHexColor(curCol) + "   •   " + label + loftText(" por ") + formatPriceShort(line->currency, line->unitPrice);
            }
            break;
        }
        fonts_.semibold.drawTruncated(canvas, hslSub, hdr.x + 76, hdr.y + 42, 14, hdr.w - 90, kTextSecondary);

        const int barX = rightX + 18;
        const int barW = rightW - 36;
        const char* sliderNames[3] = {"Matiz (Cor)", "Saturacao", "Luminosidade"};
        const float sliderVals[3] = {
            colorPickerH_ / 360.0f,
            colorPickerS_ / 100.0f,
            (colorPickerL_ - 10.0f) / 85.0f
        };

        for (int row = 0; row < 3; ++row) {
            const bool focused = (colorPickerRow_ == row);
            ui::Rect card{rightX, listY + 88 + row * 94, rightW, 82};
            canvas.fillRect(card, focused ? kRowFocusBg : kRowBg, 10);
            if (focused) canvas.strokeRect(card, kBorderFocus, 2, 10);

            char valBuf[32];
            if (row == 0) std::snprintf(valBuf, sizeof(valBuf), "%d deg", static_cast<int>(std::lround(colorPickerH_)));
            else if (row == 1) std::snprintf(valBuf, sizeof(valBuf), "%d%%", static_cast<int>(std::lround(colorPickerS_)));
            else std::snprintf(valBuf, sizeof(valBuf), "%d%%", static_cast<int>(std::lround(colorPickerL_)));

            fonts_.semibold.draw(canvas, sliderNames[row], card.x + 16, card.y + 8, 15,
                                 focused ? kTextPrimary : kTextSecondary);
            const int vw = fonts_.semibold.measure(valBuf, 15);
            fonts_.semibold.draw(canvas, valBuf, card.x + card.w - vw - 16, card.y + 8, 15, kTextDim);

            ui::Rect barR{barX, listY + 104 + row * 94 + 14, barW, 28};
            const int segs = 64;
            for (int s = 0; s < segs; ++s) {
                const float t = (static_cast<float>(s) + 0.5f) / static_cast<float>(segs);
                ui::Color sc = curCol;
                if (row == 0) sc = hslToRgb(t * 360.0f, 92.0f, 54.0f);
                else if (row == 1) sc = hslToRgb(colorPickerH_, t * 100.0f, colorPickerL_);
                else sc = hslToRgb(colorPickerH_, colorPickerS_, 10.0f + t * 85.0f);
                const int sx0 = barR.x + (s * barR.w) / segs;
                const int sx1 = barR.x + ((s + 1) * barR.w) / segs;
                canvas.fillRect({sx0, barR.y, std::max(1, sx1 - sx0), barR.h}, sc);
            }
            canvas.strokeRect(barR, focused ? ui::rgba(255, 255, 255, 220) : kBorderMuted, 1, 4);
            const int knobX = barR.x + static_cast<int>(std::lround(std::clamp(sliderVals[row], 0.0f, 1.0f) * static_cast<float>(barR.w)));
            canvas.fillRect({knobX - 5, barR.y - 4, 10, barR.h + 8}, ui::rgba(255, 255, 255, 250), 4);
            canvas.strokeRect({knobX - 5, barR.y - 4, 10, barR.h + 8}, ui::rgba(15, 23, 42, 240), 2, 4);
        }

        ui::Rect okBtn{rightX, box.y + box.h - 74, rightW, 50};
        drawPillButton(canvas, fonts_, okBtn, ui::formatPromptText(loftText("[X] Confirmar Cor Livre")), colorPickerRow_ == 3, kEmerald);
        return;
    }

    const int totalH = avatarGalleryTotalHeight();
    const int maxScroll = std::max(0, totalH - listH);
    avatarScrollOffset_ = std::clamp(avatarScrollOffset_, 0, maxScroll);
    const int contentW = rightW - 18;

    canvas.setClip({rightX - 4, listY, contentW + 8, listH});
    for (int rowIdx = 0; rowIdx < kAvatarGalleryRowCount; ++rowIdx) {
        const auto& def = kAvatarRows[static_cast<size_t>(rowIdx)];
        const int categoryHeight = avatarCategoryHeight(rowIdx);
        if (categoryHeight <= 0) continue;
        const int ry = listY + avatarRowTopY(rowIdx) - avatarScrollOffset_;
        if (ry + categoryHeight < listY || ry > listY + listH) continue;

        const bool rowFocused = (avatarSectionIdx_ == rowIdx);
        const ui::Rect rowR{rightX, ry, contentW, categoryHeight};
        canvas.fillRect(rowR, rowFocused ? ui::rgba(28, 40, 64, 235) : kPanelSubBg, 12);
        canvas.strokeRect(rowR, rowFocused ? kBorderFocus : ui::rgba(72, 88, 120, 95), rowFocused ? 2 : 1, 12);

        auto opts = avatarOptionsForCategory(def.category);
        const int nOpts = static_cast<int>(opts.size());
        const AvatarUnifiedRowLayout U = computeAvatarUnifiedRowLayout(
            rowR, def.kind, nOpts, kAvatarCardsPerLine);
        std::string* curField = avatarStyleFieldForCategory(draftAvatarCfg_, def.category);
        const std::string curId = curField ? *curField : std::string{};
        const bool isCostumeRow = (std::string_view(def.category) == "costume");
        const bool isRegularOutfitRow = (std::string_view(def.category) == "outfit");
        const std::string specCat = isCostumeRow ? "outfit" : def.category;
        const bool matchRow = isCostumeRow ? isFullCostumeOutfit(curId)
                             : (isRegularOutfitRow ? !isFullCostumeOutfit(curId) : true);
        const AvatarOptionSpec* curSpec = matchRow ? findAvatarOption(specCat, curId) : nullptr;

        // Left-zone header: Category title + equipped style name
        fonts_.bold.draw(canvas, loftText(def.title), rowR.x + 14, rowR.y + 7, 15,
                         rowFocused ? kTextPrimary : kTextSecondary);
        if (curSpec) {
            const std::string eqTxt = loftText(curSpec->name);
            const int ew = fonts_.semibold.measure(eqTxt, 13);
            const int eqRight = (def.kind == AvatarRowKind::CategoryWithColor)
                                    ? (U.dividerX - 14)
                                    : (rowR.x + rowR.w - 14);
            fonts_.semibold.draw(canvas, eqTxt, eqRight - ew, rowR.y + 8, 13, kEmerald);
        }

        for (int i = 0; i < nOpts; ++i) {
            const AvatarOptionSpec* opt = opts[static_cast<size_t>(i)];
            const bool equipped = (matchRow && curId == opt->id);
            const bool focused = rowFocused && (avatarColIdx_ == i);
            const bool unlocked = map_.isOptionUnlocked(specCat, opt->id);

            const ui::Rect cardR = avatarStyleCardRect(U, i);
            const ui::Color cardBg = focused ? kRowFocusBg
                                   : (equipped ? ui::rgba(16, 48, 44, 215) : kRowBg);
            canvas.fillRect(cardR, cardBg, 10);

            const ui::Rect thumbR{cardR.x + 5, cardR.y + 5, cardR.w - 10, 66};
            LoftRenderer::drawAvatarPartThumbnail(canvas, thumbR, draftAvatarCfg_, def.category, opt->id);
            canvas.strokeRect(thumbR, ui::rgba(255, 255, 255, 28), 1, 8);

            if (equipped) {
                canvas.fillCircle(static_cast<float>(thumbR.x + thumbR.w - 8),
                                  static_cast<float>(thumbR.y + 8), 5.0f, kEmerald);
            }

            // Compact ownership / per-color price badge (top-left of thumb)
            if (!unlocked && opt->price > 0) {
                const std::string pTxt = std::to_string(opt->price) + "G";
                const int pw = fonts_.bold.measure(pTxt, 10) + 8;
                const ui::Color pCol = currencyColor(opt->currency);
                ui::Rect badge{thumbR.x + 3, thumbR.y + 3, pw, 16};
                canvas.fillRect(badge, ui::rgba(10, 14, 24, 225), 4);
                canvas.strokeRect(badge, pCol, 1, 4);
                fonts_.bold.draw(canvas, pTxt, badge.x + 4, badge.y + 2, 10, pCol);
            }

            const int lw = fonts_.semibold.measure(loftText(opt->name), 12);
            const int lx = cardR.x + std::max(4, (cardR.w - lw) / 2);
            fonts_.semibold.drawTruncated(canvas, loftText(opt->name), lx, cardR.y + 76, 12, cardR.w - 8,
                                          focused ? kTextPrimary : (equipped ? kEmerald : kTextSecondary));

            if (focused) {
                canvas.strokeRect(cardR, kBorderFocus, 2, 10);
            } else if (equipped) {
                canvas.strokeRect(cardR, kEmeraldBorder, 2, 10);
            } else {
                canvas.strokeRect(cardR, ui::rgba(72, 88, 120, 110), 1, 10);
            }
        }

        // Right-zone inline Colors (8x2 swatches + Cor Livre HSL) in the EXACT same category row!
        if (def.kind == AvatarRowKind::CategoryWithColor) {
            canvas.fillRect({U.dividerX, rowR.y + 10, 1, rowR.h - 20}, ui::rgba(255, 255, 255, 22));

            const ui::Color* cp = avatarColorPtrForSlot(draftAvatarCfg_, def.colorSlot);
            const ui::Color curCol = cp ? *cp : ui::rgba(255, 255, 255);
            const auto& pal = avatarPaletteForSlot(def.colorSlot);
            const bool isCustom = std::string_view(paletteColorName(pal, curCol)) == "Personalizada";
            const int focusSwatch = avatarColIdx_ - nOpts;
            const bool inspectSwatch = rowFocused && focusSwatch >= 0 && focusSwatch < 16;
            const ui::Color displayColor = inspectSwatch ? pal[focusSwatch].color : curCol;
            const char* name = paletteColorName(pal, displayColor);
            const std::string colTxt = std::string_view(name) == "Personalizada" ? formatHexColor(displayColor) : loftText(name);
            const std::string category = specCat;
            const std::string effId = isCostumeRow
                                          ? (isFullCostumeOutfit(curId) ? curId : (opts.empty() ? std::string("costume_santa") : opts[0]->id))
                                          : curId;
            const AvatarOptionSpec* effSpec = isCostumeRow ? findAvatarOption("outfit", effId) : curSpec;
            const bool hair = category == "hair";
            const bool allColors = !effSpec || effSpec->price == 0 || category == "eye" ||
                                   (hair && effId == "bald") ||
                                   (category == "accessory" && effId == "santa_beard") ||
                                   map_.isOptionUnlocked(category + "_all", hair ? "all" : effId) ||
                                   (category == "outfit" && map_.isOutfitAllColorsUnlocked(effId));
            AvatarConfig preview = draftAvatarCfg_;
            if (isCostumeRow) preview.outfitStyle = effId;
            auto* previewColor = avatarColorPtrForSlot(preview, def.colorSlot);
            *previewColor = displayColor;
            const auto colorLine = map_.pendingAvatarColor(category, preview);
            const std::string colHeader = std::string(loftText("Cor • ")) + formatIntDots(colorLine ? colorLine->unitPrice : 0) + "G";
            fonts_.bold.draw(canvas, colHeader, U.colorX0, rowR.y + 8, 13,
                             rowFocused ? kTextPrimary : kTextSecondary);
            const int cwTxt = fonts_.semibold.measure(colTxt, 12);
            fonts_.semibold.drawTruncated(canvas, colTxt, std::max(U.colorX0 + 96, rowR.x + rowR.w - cwTxt - 14),
                                          rowR.y + 9, 12, U.colorW - 96, kTextDim);

            for (int i = 0; i < 16; ++i) {
                const int c = i % kColorSwatchColumns;
                const int r = i / kColorSwatchColumns;
                const ui::Color swCol = pal[static_cast<size_t>(i)].color;
                const bool equipped = (colorDistSq(swCol, curCol) == 0);
                const bool focused = rowFocused && (avatarColIdx_ == nOpts + i);
                *previewColor = swCol;
                const bool swLocked = !allColors && map_.pendingAvatarColor(category, preview).has_value();
                const ui::Rect swR{U.colorX0 + c * (U.swW + U.swGapX),
                                   U.stripY + r * (U.swH + U.swGapY),
                                   U.swW, U.swH};

                canvas.fillRect(swR, swCol, 6);
                if (swLocked) {
                    const ui::Color lockAccent = kGold;
                    ui::Rect pip{swR.x + swR.w - 11, swR.y + swR.h - 11, 9, 9};
                    canvas.fillRect(pip, ui::rgba(10, 14, 24, 230), 2);
                    canvas.strokeRect(pip, lockAccent, 1, 2);
                } else if (!allColors) {
                    canvas.fillCircle(static_cast<float>(swR.x + swR.w - 6),
                                      static_cast<float>(swR.y + 6), 3.0f, kEmerald);
                }
                if (focused) {
                    canvas.strokeRect({swR.x - 2, swR.y - 2, swR.w + 4, swR.h + 4}, kBorderFocus, 2, 7);
                    canvas.strokeRect(swR, ui::rgba(255, 255, 255, 235), 2, 6);
                } else if (equipped) {
                    canvas.strokeRect(swR, ui::rgba(255, 255, 255, 235), 2, 6);
                    canvas.fillCircle(static_cast<float>(swR.x + swR.w / 2),
                                      static_cast<float>(swR.y + swR.h / 2), 3.5f, ui::rgba(255, 255, 255, 230));
                } else {
                    canvas.strokeRect(swR, ui::rgba(255, 255, 255, 60), 1, 6);
                }
            }

            // Free 16.7M HSL Color Picker pill directly below the 8x2 color grid
            const bool hslFocused = rowFocused && (avatarColIdx_ == nOpts + 16);
            canvas.fillRect(U.hslBtn, hslFocused ? ui::rgba(59, 130, 246, 85) : ui::rgba(36, 46, 68, 225), 8);
            for (int seg = 0; seg < 6; ++seg) {
                const ui::Color rc = hslToRgb(static_cast<float>(seg) * 60.0f, 90.0f, 56.0f);
                canvas.fillRect({U.hslBtn.x + 10 + seg * 5, U.hslBtn.y + 8, 5, U.hslBtn.h - 16}, rc);
            }
            std::string hslTxt = isCustom ? ("HSL " + formatHexColor(curCol)) : loftText("Cor Livre HSL");
            ui::Color hslBorder = hslFocused ? kBorderFocus : (isCustom ? kEmeraldBorder : kBorderMuted);
            if (!allColors) {
                const int bundlePrice = (category == "outfit") ? map_.outfitAllColorsBundlePrice(effId) : 1000;
                hslTxt = "HSL • " + formatIntDots(bundlePrice > 0 ? bundlePrice : 1000) + "G";
                if (!hslFocused) hslBorder = kGold;
            }
            fonts_.bold.drawTruncated(canvas, hslTxt, U.hslBtn.x + 48,
                                      fonts_.bold.centeredY(U.hslBtn.y, U.hslBtn.h, 13), 13, U.hslBtn.w - 56,
                                      hslFocused ? kTextPrimary : kTextSecondary);
            canvas.strokeRect(U.hslBtn, hslBorder, hslFocused ? 2 : 1, 8);
        }
    }
    canvas.resetClip();

    // Clean vertical scrollbar on right edge
    if (maxScroll > 0) {
        ui::Rect track{rightX + rightW - 9, listY, 9, listH};
        canvas.fillRect(track, ui::rgba(255, 255, 255, 18), 4);
        const int thumbH = std::max(36, (listH * listH) / std::max(1, totalH));
        const int thumbY = listY + ((listH - thumbH) * avatarScrollOffset_) / maxScroll;
        canvas.fillRect({track.x, thumbY, track.w, thumbH}, kBorderFocus, 4);
    }
}

void LoftScreen::renderCartModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = cartModalRect(canvas.width(), canvas.height(), cart_.size());
    drawModalFrame(canvas, box, kGoldBorder);

    fonts_.bold.draw(canvas, loftText("Carrinho de Compras"), box.x + 28, box.y + 20, 26, kTextPrimary);
    fonts_.regular.draw(canvas,
                        cartReturnMode_ == Mode::Design || cartReturnMode_ == Mode::AvatarEditor ?
                            "Itens e cores selecionados" : ui::formatPromptText(loftText("[</>] Ajustar quantidade   [Quadrado/Triangulo] Remover item")),
                        box.x + 28, box.y + 52, 15, kTextDim);

    int totalGold = 0;
    for (const auto& e : cart_) {
        if (e.qty <= 0) continue;
        totalGold += cartUnitPrice(e) * e.qty;
    }

    const int n = static_cast<int>(cart_.size());
    const int listY = box.y + 88;
    const int listH = box.h - 246;
    const int pitch = 56;
    const int visible = std::max(1, listH / pitch);
    const int start = std::clamp(cartFocusIdx_ - visible / 2, 0, std::max(0, n - visible));

    if (cart_.empty()) {
        fonts_.semibold.draw(canvas, loftText("Seu carrinho esta vazio."), box.x + 28, listY + 30, 20, kTextSecondary);
    } else {
        canvas.setClip({box.x + 20, listY, box.w - 40, listH});
        for (int i = 0; i < visible && start + i < n; ++i) {
            const int idx = start + i;
            const auto& entry = cart_[static_cast<size_t>(idx)];
            ui::Rect row{box.x + 28, listY + i * pitch, box.w - 56, 48};
            const bool sel = (cartFocusIdx_ == idx);

            canvas.fillRect(row, sel ? kRowFocusBg : kRowBg, 10);
            if (sel) canvas.strokeRect(row, kBorderFocus, 2, 10);

            const std::string qtyTxt = entry.kind == "furn" ? "<  x" + std::to_string(entry.qty) + "  >" : "";
            const std::string subTxt = formatPriceShort(entry.currency, cartUnitPrice(entry) * entry.qty);
            const int subW = fonts_.bold.measure(subTxt, 18);
            const int qtyW = fonts_.semibold.measure(qtyTxt, 17);

            fonts_.bold.draw(canvas, subTxt, row.x + row.w - subW - 18,
                             fonts_.bold.centeredY(row.y, row.h, 18), 18, currencyColor(entry.currency));
            fonts_.semibold.draw(canvas, qtyTxt, row.x + row.w - subW - qtyW - 44,
                                 fonts_.semibold.centeredY(row.y, row.h, 17), 17, kTextPrimary);
            fonts_.semibold.drawTruncated(canvas, loftText(entry.name), row.x + 18,
                                          fonts_.semibold.centeredY(row.y, row.h, 18),
                                          18, row.w - subW - qtyW - 80, sel ? kTextPrimary : kTextSecondary);
        }
        canvas.resetClip();
    }

    // Totals panel
    ui::Rect totals{box.x + 28, box.y + box.h - 148, box.w - 56, 56};
    canvas.fillRect(totals, kPanelSubBg, 12);
    canvas.strokeRect(totals, kBorderMuted, 1, 12);
    fonts_.semibold.draw(canvas, loftText("Total:"), totals.x + 18, fonts_.semibold.centeredY(totals.y, totals.h, 19), 19, kTextSecondary);

    const std::string gdTotal = formatIntDots(totalGold) + " Gold";
    const int gdW = fonts_.bold.measure(gdTotal, 20);
    fonts_.bold.draw(canvas, gdTotal, totals.x + totals.w - gdW - 18,
                     fonts_.bold.centeredY(totals.y, totals.h, 20), 20, kGold);

    const bool canAfford = (totalGold <= displayedGold());
    const std::string btnTxt = cart_.empty() ? loftText("Voltar")
                             : (canAfford ? "Finalizar Compra e Aplicar" : "Saldo Insuficiente");
    ui::Rect confirmBtn{box.x + 28, box.y + box.h - 78, box.w - 56, 52};
    drawPillButton(canvas, fonts_, confirmBtn, btnTxt, cartFocusIdx_ == n,
                   cart_.empty() ? kBorderMuted : (canAfford ? kEmerald : kDanger));
}

void LoftScreen::renderTrophyWallModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = trophyModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kGoldBorder);

    fonts_.bold.draw(canvas, loftText("Mural de Trofeus"), box.x + 28, box.y + 20, 26, kTextPrimary);
    fonts_.regular.draw(canvas, loftText("Selecione um dos 6 pedestais e escolha uma conquista desbloqueada"),
                        box.x + 28, box.y + 52, 15, kTextDim);

    // 6 Showcase Pedestals
    const int slotW = (box.w - 56 - 5 * 12) / 6;
    const auto& showcase = map_.trophyShowcase();
    for (int i = 0; i < 6; ++i) {
        const auto& slot = showcase[static_cast<size_t>(i)];
        ui::Rect card{box.x + 28 + i * (slotW + 12), box.y + 84, slotW, 198};
        const bool sel = (i == trophySlotIdx_);
        canvas.fillRect(card, sel ? kRowFocusBg : kRowBg, 12);
        canvas.strokeRect(card, sel ? kGold : kBorderMuted, sel ? 2 : 1, 12);

        fonts_.bold.draw(canvas, "#" + std::to_string(i + 1), card.x + 10, card.y + 8, 13, sel ? kGold : kTextDim);
        drawTrophyArtBadge(canvas, fonts_, {card.x + 14, card.y + 30, card.w - 28, 92}, slot);

        if (!slot.empty()) {
            fonts_.semibold.drawTruncated(canvas, slot.achievementTitle, card.x + 10, card.y + 132, 14,
                                          card.w - 20, kTextPrimary);
            fonts_.regular.drawTruncated(canvas, slot.gameTitle, card.x + 10, card.y + 154, 13,
                                         card.w - 20, kTextSecondary);
            fonts_.bold.drawTruncated(canvas, slot.tier, card.x + 10, card.y + 174, 12,
                                      card.w - 20, slot.artAccent);
        }
    }

    // Pool selection section
    const auto& pool = defaultEarnedTrophiesPool();
    ui::Rect poolBox{box.x + 28, box.y + 304, box.w - 56, box.h - 332};
    canvas.fillRect(poolBox, kPanelSubBg, 14);
    canvas.strokeRect(poolBox, kBorderMuted, 1, 14);

    fonts_.semibold.draw(canvas,
                         ui::formatPromptText(loftText("Conquistas Disponiveis ([</>] Escolher  •  [X] Exibir  •  [Triangulo] Limpar)")),
                         poolBox.x + 18, poolBox.y + 14, 16, kTextSecondary);

    if (!pool.empty()) {
        const int pIdx = std::clamp(trophyPoolIdx_, 0, static_cast<int>(pool.size()) - 1);
        const auto& chosen = pool[static_cast<size_t>(pIdx)];

        drawTrophyArtBadge(canvas, fonts_, {poolBox.x + 24, poolBox.y + 52, 130, 124}, chosen);

        const int infoX = poolBox.x + 176;
        const int infoW = poolBox.w - 200;
        fonts_.bold.drawTruncated(canvas, chosen.achievementTitle, infoX, poolBox.y + 58, 24, infoW, kTextPrimary);
        fonts_.semibold.drawTruncated(canvas, chosen.gameTitle, infoX, poolBox.y + 92, 18, infoW, kTextSecondary);
        drawModeTag(canvas, fonts_, infoX, poolBox.y + 126, "Tier: " + chosen.tier);

        // Mini dots across pool
        int dotX = poolBox.x + 24;
        int dotY = poolBox.y + poolBox.h - 36;
        for (int i = 0; i < static_cast<int>(pool.size()); ++i) {
            ui::Rect chip{dotX, dotY, 130, 22};
            const bool active = (i == pIdx);
            canvas.fillRect(chip, active ? ui::withAlpha(pool[static_cast<size_t>(i)].artAccent, 50)
                                         : ui::rgba(255, 255, 255, 16), 11);
            if (active) canvas.strokeRect(chip, pool[static_cast<size_t>(i)].artAccent, 1, 11);
            fonts_.semibold.drawTruncated(canvas, pool[static_cast<size_t>(i)].gameTitle,
                                          chip.x + 8, fonts_.semibold.centeredY(chip.y, chip.h, 12),
                                          12, chip.w - 16, active ? kTextPrimary : kTextDim);
            dotX += 138;
            if (dotX + 130 > poolBox.x + poolBox.w - 20) break;
        }
    }
}

#include "uno_layout.inc"

void LoftScreen::renderUnoModal(ui::Canvas& canvas, float nowSec) {
    const int localSeat = unoLocalSeat();
    const bool spectator = localSeat < 0;
    const ui::Rect box = unoModalRect(canvas.width(), canvas.height(), compact43_);
    // Crop the side margins of the original artwork and repeat its wooden rim below the felt.
    if (auto mat = cards::getCardAsset("um/table_backdrop.png")) {
        auto& backdrop = unoBackdropCache();
        if (backdrop.img.w != box.w || backdrop.img.h != box.h || backdrop.cachedDual != dualScreen_) {
            backdrop.cachedDual = dualScreen_;
            ui::Canvas surface(box.w,box.h);
            const int inset = mat->w*8/100;
            LoftRenderer::drawScaledSubImage(surface,*mat,{inset,0,mat->w-2*inset,mat->h},
                                             {0,-10,box.w,dualScreen_ ? 1150 : 850},255);
            for (int y=755;!dualScreen_ && y<box.h;y+=78)
                LoftRenderer::drawScaledSubImage(surface,*mat,{0,0,mat->w,45},{0,y,box.w,78},255);
            backdrop.img.w=box.w;
            backdrop.img.h=box.h;
            backdrop.img.opaque=true;
            backdrop.img.px.assign(surface.data(),surface.data()+box.w*box.h);
        }
        canvas.drawImage(backdrop.img,box.x,box.y);
    } else {
        canvas.gradientV(box,ui::rgba(14,54,43),ui::rgba(9,30,34));
    }
    if (!dualScreen_) {
        canvas.gradientV({box.x,755,box.w,box.h-755},ui::rgba(23,9,0,158),ui::rgba(16,5,0,185));
        canvas.fillRect({box.x,754,box.w,4},kGoldBorder);
    }
    canvas.gradientV({box.x,0,box.w,75},ui::rgba(12,6,0,130),ui::rgba(12,6,0,50));

    // Cached portraits for seats currently controlled by the CPU.
    static bool sBotAvatarsBuilt = false;
    static std::array<ui::Image, 4> sBotAvatars{};
    if (!sBotAvatarsBuilt) {
        AvatarConfig b1{};
        b1.skinColor = ui::rgba(235, 188, 154);
        b1.hairStyle = "bob";
        b1.hairColor = ui::rgba(194, 65, 12);
        b1.eyeStyle = "happy";
        b1.eyeColor = ui::rgba(16, 185, 129);
        b1.mouthStyle = "smile";
        b1.outfitStyle = "jacket";
        b1.outfitColor = ui::rgba(124, 58, 237);

        AvatarConfig b2{};
        b2.skinColor = ui::rgba(148, 98, 66);
        b2.hairStyle = "spiky";
        b2.hairColor = ui::rgba(24, 24, 32);
        b2.eyeStyle = "cool";
        b2.eyeColor = ui::rgba(245, 158, 11);
        b2.mouthStyle = "smirk";
        b2.outfitStyle = "hoodie";
        b2.outfitColor = ui::rgba(37, 99, 235);

        AvatarConfig b3{};
        b3.skinColor = ui::rgba(246, 214, 192);
        b3.hairStyle = "ponytail";
        b3.hairColor = ui::rgba(234, 179, 8);
        b3.eyeStyle = "sparkle";
        b3.eyeColor = ui::rgba(59, 130, 246);
        b3.mouthStyle = "cat";
        b3.outfitStyle = "kimono";
        b3.outfitColor = ui::rgba(220, 38, 38);

        sBotAvatars[0] = LoftRenderer::renderAvatarSprite(AvatarConfig{}, Facing::Down, 64);
        sBotAvatars[1] = LoftRenderer::renderAvatarSprite(b1, Facing::Down, 64);
        sBotAvatars[2] = LoftRenderer::renderAvatarSprite(b2, Facing::Down, 64);
        sBotAvatars[3] = LoftRenderer::renderAvatarSprite(b3, Facing::Down, 64);
        sBotAvatarsBuilt = true;
    }

    const auto actCol = unoCardColor(unoAnim_.displayActiveColor);
    auto seatName = [&](int seat) {
        if (seat == localSeat && !map_.wallet().gamertag.empty()) return map_.wallet().gamertag;
        return uno().playerLabel(seat);
    };
    auto portrait = [&](int seat, ui::Rect rect, bool active) {
        const int owner = unoFocus_ ? unoFocus_->owner[seat] : -1;
        const bool ai = owner == -2 || (owner >= 0 && unoFocus_->view[owner] != seat);
        const auto* config = unoSeatAvatar(seat);
        ui::Image image;
        if (config) image = LoftRenderer::renderAvatarSprite(*config,Facing::Down,64);
        if (ai) {
            for (auto& px : image.px) {
                const uint8_t gray = ((px&255)*3 + ((px>>8)&255)*6 + ((px>>16)&255))/10;
                px = ui::rgba(gray,gray,gray,ui::alphaOf(px));
            }
        }
        const int x=rect.x+rect.w/2, y=rect.y+rect.h/2, r=rect.w/2;
        if (active) {
            const float pulse=.7f+.3f*std::sin(nowSec*5);
            for (int i=1;i<=6;++i)
                canvas.fillCircle(x,y,r+3*i,ui::rgba(255,174,12,uint8_t((7-i)*11*pulse)));
        }
        canvas.fillCircle(x,y,r,ui::rgba(17,13,14));
        const auto& sprite = config ? image : sBotAvatars[seat];
        if (sprite.w) LoftRenderer::drawScaledSubImage(canvas,sprite,{14,6,36,36},
            {rect.x+9,rect.y+8,rect.w-18,rect.h-17},ai ? 185 : 255);
        canvas.strokeCircle(x,y,r,active ? 5 : 2,active ? kGold : kGoldBorder);
        if (ai) {
            const ui::Rect badge{x+r-32,y+r-34,51,34};
            canvas.fillRect(badge,ui::rgba(42,46,52),10);
            canvas.strokeRect(badge,kTextSecondary,2,10);
            unoCaption(canvas,fonts_,badge,loftText("IA"),22,kTextPrimary);
        }
    };
    const int center=box.x+box.w/2;
    if (uno().isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle) {
        const int winner=uno().winner();
        canvas.fillRect(box,ui::rgba(0,0,0,115));
        ui::Rect panel{center-450,box.h/2-266,900,530};
        canvas.fillRect(panel,ui::rgba(17,22,25,250),32);
        canvas.strokeRect(panel,kGold,3,32);
        portrait(winner,{center-76,panel.y+42,152,152},true);
        unoCaption(canvas,fonts_,{center-420,panel.y+214,840,82},
                   loftFormatText("%1 venceu!",seatName(winner)),54,kTextPrimary);
        if (winner == localSeat && (!unoTableActive() || unoFocus_->view[localRoomRole()] == winner)) {
            unoCaption(canvas,fonts_,{center-410,panel.y+300,820,56},
                       loftFormatText("+%1 PSBox Gold", std::to_string(unoFocus_ ? unoFocus_->gold[localRoomRole()] : unoVerifiedGold_)),38,kGold);
        }
        if (!spectator) unoChoice(canvas,fonts_,false,true,!unoResultExitFocused_,loftText("Nova partida"));
        unoChoice(canvas,fonts_,true,true,spectator || unoResultExitFocused_,loftText("Voltar ao Loft"));
        return;
    }
    if (unoPointer_ && !dualScreen_) {
        const auto exit = unoExitRect(box.x+box.w);
        canvas.fillRect(exit,ui::rgba(184,14,23),9);
        canvas.strokeRect(exit,ui::rgba(255,83,75),2,9);
        unoCaption(canvas,fonts_,{exit.x+4,exit.y,exit.w-8,exit.h},loftText("Sair"),24,kTextPrimary);
        if (!unoTableActive())
            cards::drawDiegeticPromptTrigger(canvas,fonts_,unoNewGameRect(box.x+box.w),
                ui::PadButton::Triangle,true,loftText("Novo Jogo"),"",true,false,kGold);
    }
    if (spectator) {
        fonts_.bold.draw(canvas,loftText("Assistindo à partida"),box.x+35,20,27,kTextPrimary);
    } else if (unoFocus_) {
        int x = box.x+34;
        for (int role=0; role<kUnoRoles; ++role) {
            if (unoFocus_->view[role] != -1) continue;
            const auto* peer = roomPeer(role);
            if (!peer) continue;
            const auto sprite=LoftRenderer::renderAvatarSprite(peer->config,Facing::Down,64);
            canvas.fillCircle(x+28,39,32,ui::rgba(20,15,20));
            canvas.strokeCircle(x+28,39,32,2,kGold);
            LoftRenderer::drawScaledSubImage(canvas,sprite,{14,6,36,36},{x,11,56,56},255);
            const auto label=peer->name+" "+loftText("assistindo");
            const int space=std::min(380,box.x+box.w-180-x);
            if (space<140) break;
            fonts_.bold.drawTruncated(canvas,label,x+74,20,27,space-74,kTextPrimary);
            x+=std::min(space,fonts_.bold.measure(label,27)+74)+20;
            if (x>=box.x+box.w-320) break;
        }
    }
    const int turn = uno().isGameOver() ? uno().winner() : uno().currentPlayer();
    const int activeSeat = (unoAnim_.phase == UnoAnimPhase::CardFlight) ? unoAnim_.highlightedSeat : turn;
    const auto title = activeSeat == localSeat ? std::string(loftText("SUA VEZ")) : loftFormatText("Vez de %1", seatName(activeSeat));
    unoTurnPlaque(canvas, fonts_, center, box.w, title);
    unoArrows(canvas,box,uno().direction(),nowSec,dualScreen_);
    for (int seat=0;seat<4;++seat) {
        const auto rect=unoSeatRect(box,seat,dualScreen_);
        const int x = rect.x + rect.w / 2;
        const int y = rect.y + rect.h / 2;
        const int r = rect.w / 2;
        const int width = 2 * (std::min(x - box.x, box.x + box.w - x) - 14);
        const int shownCount = (unoAnim_.phase == UnoAnimPhase::CardFlight && unoAnim_.hasPreTurnCounts)
                                   ? unoAnim_.preTurnCounts[static_cast<size_t>(seat)]
                                   : static_cast<int>(uno().getHand(seat).size());
        unoFan(canvas,unoFanRect(box,seat,dualScreen_),shownCount);
        portrait(seat,rect,seat==activeSeat);
        // Numeric hand-count badge on the bottom-left of each avatar (opposite the bottom-right IA badge).
        {
            const bool unoAlert = (shownCount == 1);
            const ui::Rect countBadge{x - r - 18, y + r - 34, 48, 34};
            canvas.fillRect(countBadge, unoAlert ? ui::rgba(196, 28, 36, 248) : ui::rgba(16, 22, 28, 240), 11);
            canvas.strokeRect(countBadge, unoAlert ? kGold : kGoldBorder, unoAlert ? 3 : 2, 11);
            unoCaption(canvas, fonts_, countBadge, std::to_string(shownCount), 22, kTextPrimary);
        }
        const auto label=seat==localSeat ? loftFormatText("%1 (Você)",seatName(seat)) : seatName(seat);
        unoCaption(canvas,fonts_,{x-width/2,rect.y+rect.h+6,width,54},label,dualScreen_ ? 40 : 34,kTextPrimary);
    }

    // Center table: 3D Stacked Draw Deck & Top Discard Card (visual snapshot!) + Active Color Pill
    const auto& hand = uno().getHand(localSeat);
    const int handCount = static_cast<int>(hand.size());
    const bool hidingIncomingLocalDraw =
        unoAnim_.phase == UnoAnimPhase::CardFlight &&
        unoAnim_.event.actingPlayer == localSeat &&
        (unoAnim_.event.action == cards::UnoTurnAction::DrawAndPass ||
         unoAnim_.event.action == cards::UnoTurnAction::DrawKeepTurn) &&
        handCount > 0;
    const int visibleHandCount = hidingIncomingLocalDraw ? (handCount - 1) : handCount;
    const int focus = std::clamp(unoHandIdx_, 0, visibleHandCount);
    const bool drawFocused = unoDrawFocused();
    const bool passMode = (localSeat >= 0 && uno().hasPendingDrawnCard(localSeat));

    const ui::Rect deckRect = unoDeckRect(box,dualScreen_);
    if (drawFocused) {
        canvas.fillRect({deckRect.x - 5, deckRect.y - 5, deckRect.w + 10, deckRect.h + 10}, ui::rgba(253, 224, 71, 225), 16);
    }
    drawUnoCardBack(canvas, fonts_, deckRect, true, 4);
    unoDrawButton(canvas, fonts_, unoBuyLabelRect(deckRect), drawFocused, passMode);

    const ui::Rect topRect = unoTopPileRect(box,dualScreen_);
    canvas.fillRect({topRect.x - 4, topRect.y + 4, topRect.w, topRect.h}, ui::rgba(232, 236, 244, 120), 13);
    if (unoAnim_.phase == UnoAnimPhase::TurnBanner &&
        (unoAnim_.event.action == cards::UnoTurnAction::PlayCard ||
         unoAnim_.event.action == cards::UnoTurnAction::DrawAndPlay)) {
        const float p = std::clamp(unoAnim_.elapsedSec / std::max(0.01f, unoAnim_.durationSec), 0.0f, 1.0f);
        const int pad = static_cast<int>(std::lround(4.0f + 14.0f * p));
        const uint8_t ringA = static_cast<uint8_t>(std::lround(220.0f * (1.0f - p)));
        canvas.strokeRect({topRect.x - pad, topRect.y - pad, topRect.w + pad * 2, topRect.h + pad * 2},
                          ui::withAlpha(actCol, ringA), 3, 16);

        const std::string callout = unoSpecialCallout(unoAnim_.event);
        if (!callout.empty()) {
            const int cw = fonts_.bold.measure(callout, 18) + 32;
            ui::Rect callPill{topRect.x + (topRect.w - cw) / 2, topRect.y - 36, cw, 34};
            canvas.fillRect(callPill, ui::rgba(16, 24, 22, 250), 12);
            canvas.strokeRect(callPill, ui::rgba(248, 250, 252, 230), 1, 12);
            fonts_.bold.draw(canvas, callout, callPill.x + 16,
                             fonts_.bold.centeredY(callPill.y, callPill.h, 18), 18, kTextPrimary);
        }
    }
    drawUnoCardBox(canvas, fonts_, topRect, unoAnim_.displayTopCard, false, false, false);

    const std::string actTxt = unoColorLabelPt(unoAnim_.displayActiveColor);
    const auto pill = unoBuyLabelRect(topRect);
    canvas.fillRect(pill,ui::rgba(16,18,20),30);
    canvas.strokeRect(pill,actCol,3,30);
    canvas.fillCircle(pill.x+36,pill.y+33,14,actCol);
    canvas.strokeCircle(pill.x+36,pill.y+33,14,2,kTextPrimary);
    unoCaption(canvas,fonts_,{pill.x+54,pill.y,pill.w-72,pill.h},actTxt,32,kTextPrimary);

    const UnoHandGeom HG = computeUnoHandGeom(box, visibleHandCount);
    const bool playerInteractive = !uno().isGameOver() && uno().currentPlayer() == localSeat && unoAnim_.phase == UnoAnimPhase::Idle;
    if (!dualScreen_ && !spectator) {
        fonts_.bold.drawTruncated(canvas,loftText("Sua mão"),box.x+36,868,40,202,kTextPrimary);
        fonts_.semibold.drawTruncated(canvas,loftCountText("%1 carta","%1 cartas",visibleHandCount),
                                      box.x+36,929,29,202,kTextSecondary);
        for (int i = 0; i < visibleHandCount; ++i) {
            const bool playable = playerInteractive && uno().canPlayCard(localSeat, i);
            const bool isFocused = playerInteractive && (focus == i);
            int lift = isFocused ? 28 : (playable ? 12 : 0);
            ui::Rect cr{HG.startX + i * HG.step, HG.baseY - lift, HG.cardW, HG.cardH};
            drawUnoCardBox(canvas, fonts_, cr, hand[static_cast<size_t>(i)], playable, isFocused, playerInteractive);
        }
        if (playerInteractive && focus >= 0 && focus < visibleHandCount) {
            const bool playable = uno().canPlayCard(localSeat, focus);
            ui::Rect cr{HG.startX + focus * HG.step, HG.baseY - 28, HG.cardW, HG.cardH};
            drawUnoCardBox(canvas, fonts_, cr, hand[static_cast<size_t>(focus)], playable, true, true);
        }

        // Diegetic 4-Color Wild Picker Tray when Human plays Wild or +4!
        if (unoWildPickerOpen_) {
            const int trayW = 620;
            const int trayH = 92;
            ui::Rect tray{box.x + (box.w - trayW) / 2, box.h / 2 - 42, trayW, trayH};
            canvas.fillRect({tray.x + 3, tray.y + 6, tray.w, tray.h}, ui::rgba(0, 0, 0, 185), 24);
            canvas.fillRect(tray, ui::rgba(24, 16, 12, 246), 24);
            canvas.strokeRect(tray, kGold, 2, 24);
            const char* hdr = loftText("Escolha a cor do Coringa:");
            const int hw = fonts_.bold.measure(hdr, 14);
            fonts_.bold.draw(canvas, hdr, tray.x + (tray.w - hw) / 2, tray.y + 6, 14, ui::rgba(252, 236, 190));

            static constexpr std::array<std::pair<cards::CardColor, const char*>, 4> kWildChoices = {{
                {cards::CardColor::Red, "Vermelho"},
                {cards::CardColor::Blue, "Azul"},
                {cards::CardColor::Green, "Verde"},
                {cards::CardColor::Yellow, "Amarelo"},
            }};
            for (int ci = 0; ci < 4; ++ci) {
                const bool sel = (unoWildColorFocus_ == ci);
                const ui::Color cc = unoCardColor(kWildChoices[static_cast<size_t>(ci)].first);
                ui::Rect cr{tray.x + 18 + ci * 148, tray.y + 28, 136, 46};
                if (sel) {
                    canvas.fillRect({cr.x - 3, cr.y - 3, cr.w + 6, cr.h + 6}, ui::withAlpha(kGold, 85), 26);
                }
                canvas.fillRect(cr, cc, 23);
                canvas.strokeRect(cr, sel ? ui::rgba(255, 255, 255) : ui::rgba(255, 255, 255, 130), sel ? 3 : 1, 23);
                const int lw = fonts_.bold.measure(unoColorLabelPt(kWildChoices[static_cast<size_t>(ci)].first), 15);
                fonts_.bold.draw(canvas, unoColorLabelPt(kWildChoices[static_cast<size_t>(ci)].first),
                                 cr.x + (cr.w - lw) / 2, fonts_.bold.centeredY(cr.y, cr.h, 15), 15,
                                 ci == 3 ? ui::rgba(24, 18, 8) : ui::rgba(255, 255, 255));
            }
        }
    }

    // Animated Card Flight overlay (rendered above table & banner)
    if (unoAnim_.phase == UnoAnimPhase::CardFlight && unoAnim_.durationSec > 0.0f) {
        const float t = std::clamp(unoAnim_.elapsedSec / unoAnim_.durationSec, 0.0f, 1.0f);
        const float u = 1.0f - std::pow(1.0f - t, 3.0f);
        const float arcY = -42.0f * 4.0f * t * (1.0f - t);

        const int actor = unoAnim_.event.actingPlayer;
        const auto seatRect = unoFanRect(box,actor,dualScreen_);
        const ui::Rect privateHand = dualScreen_ ? seatRect : ui::Rect{center-HG.cardW/2,HG.baseY,HG.cardW,HG.cardH};
        ui::Rect srcRect{};
        ui::Rect dstRect{};
        const bool isDrawAction = (unoAnim_.event.action == cards::UnoTurnAction::DrawAndPass ||
                                   unoAnim_.event.action == cards::UnoTurnAction::DrawKeepTurn);
        if (isDrawAction) {
            srcRect = deckRect;
            dstRect = actor == localSeat ? privateHand : seatRect;
        } else if (unoAnim_.event.action == cards::UnoTurnAction::DrawAndPlay) {
            // Card was drawn from the deck and played immediately — fly straight from the deck
            // so opponents with 1 card visibly keep their remaining card instead of appearing to
            // play their last card without winning.
            srcRect = deckRect;
            dstRect = topRect;
        } else {
            srcRect = (!dualScreen_ && actor == localSeat && unoAnim_.hasCustomStartRect)
                          ? unoAnim_.customStartRect
                          : (actor == localSeat ? privateHand : seatRect);
            dstRect = topRect;
        }

        const float srcCx = static_cast<float>(srcRect.x) + static_cast<float>(srcRect.w) * 0.5f;
        const float srcCy = static_cast<float>(srcRect.y) + static_cast<float>(srcRect.h) * 0.5f;
        const float dstCx = static_cast<float>(dstRect.x) + static_cast<float>(dstRect.w) * 0.5f;
        const float dstCy = static_cast<float>(dstRect.y) + static_cast<float>(dstRect.h) * 0.5f;

        const float cx = srcCx + (dstCx - srcCx) * u;
        const float cy = srcCy + (dstCy - srcCy) * u + arcY;

        const float popScale = 1.0f + 0.14f * std::sin(t * 3.1415926f);
        const int baseFlyW = 104;
        const int baseFlyH = 148;
        const int flyH = static_cast<int>(std::lround(static_cast<float>(baseFlyH) * popScale));

        const bool isOpponentPlay = (actor != localSeat && !isDrawAction);
        const bool isDraw = isDrawAction;

        float scaleX = 1.0f;
        bool showBack = isDraw;
        if (isOpponentPlay) {
            if (t < 0.22f) {
                showBack = true;
                scaleX = std::max(0.10f, 1.0f - (t / 0.22f));
            } else {
                showBack = false;
                scaleX = std::min(1.0f, (t - 0.22f) / 0.18f);
            }
        }
        const int flyW = std::max(8, static_cast<int>(std::lround(static_cast<float>(baseFlyW) * popScale * scaleX)));
        ui::Rect flyRect{static_cast<int>(std::lround(cx)) - flyW / 2,
                         static_cast<int>(std::lround(cy)) - flyH / 2,
                         flyW, flyH};

        canvas.fillRect({flyRect.x + 6, flyRect.y + 10, flyRect.w, flyRect.h}, ui::rgba(0, 0, 0, 140), 13);
        if (showBack) {
            drawUnoCardBack(canvas, fonts_, flyRect, scaleX >= 0.45f, 0);
        } else {
            drawUnoCardBox(canvas, fonts_, flyRect, unoAnim_.event.card, true, false, false, scaleX >= 0.45f);
        }
    }
    if (!dualScreen_ && unoExitOpen_) renderUnoExit(canvas);
}

void LoftScreen::renderRackTvModal(ui::Canvas& canvas) {
    const PlacedItem* tv = map_.findPlacedByUid(rackTvUid_);
    const PlacedItem* console = tv ? rackConsoleForTv(*tv) : nullptr;
    const FurnitureSpec* spec = console ? findFurnitureSpec(console->catalogId) : nullptr;
    const ui::Rect panel = rackTvPanel(canvas.width(), canvas.height());
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);
    drawModalFrame(canvas, panel, kBorderFocus);
    fonts_.bold.draw(canvas, spec ? loftText(spec->name) : "TV", panel.x + 28, panel.y + 24, 24, kTextPrimary);
    const std::array<const char*, 3> labels = {
        "PSBox Cloud Gaming",
        map_.ownsFurniture(kKartCartridgeId) ? "PSBox Kart" : loftText("Cartucho do PSBox Kart necessário"),
        loftText(tv && tv->usesLeft > 0 ? "Desligar TV" : "Ligar TV"),
    };
    for (int index = 0; index < 3; ++index) {
        const ui::Rect row = rackTvRow(panel, index);
        const bool selected = index == rackTvOption_;
        canvas.fillRect(row, selected ? kRowFocusBg : kRowBg, 12);
        canvas.strokeRect(row, selected ? kBorderFocus : kBorderMuted, selected ? 2 : 1, 12);
        fonts_.semibold.drawTruncated(canvas, labels[index], row.x + 20,
                                    fonts_.semibold.centeredY(row.y, row.h, 22), 22,
                                    row.w - 40, selected ? kTextPrimary : kTextSecondary);
    }
}

void LoftScreen::renderMiniConsoleModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = miniConsoleModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kBorderFocus);

    fonts_.bold.draw(canvas, loftText("Mini Videogame — Minigames"), box.x + 28, box.y + 22, 24, kTextPrimary);
    fonts_.regular.draw(canvas, loftText("Escolha um jogo para iniciar"), box.x + 28, box.y + 54, 15, kTextDim);
    canvas.fillRect({box.x + 24, box.y + 84, box.w - 48, 1}, ui::rgba(255, 255, 255, 24));

    struct MiniOption {
        const char* title;
        const char* desc;
        ui::Color accent;
    };
    static constexpr std::array<MiniOption, 4> kOptions = {{
        {"PSBox Cards (UNO)", "Partida 4 jogadores com bots e jogadas animadas", kEmerald},
        {"Texas Hold'em Poker", "Mesa 4 assentos com blinds, all-in, side pots e bots", kGold},
        {"PSBox Kart (SNES)", "Copa de 4 pistas • Campeonato Mode-7 SNES", ui::rgba(236, 72, 153)},
        {"PSBox TCG (Crônicas do Reino)", "Set #01 (100 cartas) • Duelos 4000 PV • Boosters 50G & Álbum", ui::rgba(56, 189, 248)},
    }};

    for (int i = 0; i < 4; ++i) {
        ui::Rect row{box.x + 28, box.y + 102 + i * 96, box.w - 56, 80};
        const bool sel = (miniConsoleIdx_ == i);
        canvas.fillRect(row, sel ? kRowFocusBg : kRowBg, 14);
        canvas.strokeRect(row, sel ? kOptions[static_cast<size_t>(i)].accent : kBorderMuted, sel ? 2 : 1, 14);

        if (sel) {
            drawPointerTriangle(canvas, row.x + 18, row.y + row.h / 2, 7, kOptions[static_cast<size_t>(i)].accent);
        }
        fonts_.bold.draw(canvas, i == 3 ? tcg::tcgText(kOptions[3].title) : loftText(kOptions[static_cast<size_t>(i)].title), row.x + 40, row.y + 15, 20,
                         sel ? kTextPrimary : kTextSecondary);
        fonts_.regular.drawTruncated(canvas, i == 3 ? tcg::tcgText(kOptions[3].desc) : loftText(kOptions[static_cast<size_t>(i)].desc), row.x + 40, row.y + 44,
                                     14, row.w - 58, kTextDim);
    }

    const std::string footer = ui::formatPromptText(loftText("Aperte [X] para jogar ou [O] para voltar ao Loft"));
    const int fw = fonts_.semibold.measure(footer, 14);
    fonts_.semibold.draw(canvas, footer, box.x + (box.w - fw) / 2, box.y + box.h - 42, 14, kTextSecondary);
}

void LoftScreen::renderMultiplayerModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);
    const bool active = !loftRoomCode_.empty();
    const bool creating = loftRoomForm_ == LoftRoomForm::Create;
    const bool joining = loftRoomForm_ == LoftRoomForm::Join;
    const auto layout = creating || joining ? MultiplayerLayout::RoomForm : MultiplayerLayout::Friends;
    const ui::Rect box = multiplayerModalRect(canvas.width(), canvas.height(), layout);
    drawModalFrame(canvas, box);
    fonts_.bold.draw(canvas, loftText(creating ? "Criar sala" : joining ? "Entrar na sala" : "Multiplayer"),
                     box.x + 28, box.y + 22, 26, kTextPrimary);

    const char* status = !loftConnecting_.empty() ? loftConnecting_.c_str()
                       : !loftRoomError_.empty() ? loftRoomError_.c_str()
                       : creating ? loftText("Defina um PIN ou deixe em branco.")
                       : joining ? loftText("Digite o código e o PIN, se houver.")
                       : active && loftRoomHosting_ ? loftText("Compartilhe este código com seus amigos.")
                       : active ? loftText("Você entrou em uma sala do Loft.")
                       : loftText("Crie uma sala ou entre com um código.");
    fonts_.semibold.drawTruncated(canvas, status, box.x + 28, box.y + 60, 18, box.w - 56,
                                  !loftRoomError_.empty() ? kDanger : !loftConnecting_.empty() ? kGold : kTextSecondary);

    const auto drawField = [&](bool pin, bool focused, const std::string& value) {
        const auto field = loftRoomFieldRect(box, pin, joining);
        canvas.fillRect(field, focused ? kRowFocusBg : kPanelSubBg, 10);
        canvas.strokeRect(field, focused ? kBorderFocus : kBorderMuted, 1, 10);
        const int labelY = fonts_.semibold.centeredY(field.y, field.h, 17);
        const char* label = loftText(pin ? "PIN opcional" : "Código da sala");
        fonts_.semibold.drawTruncated(canvas, label, field.x + 14, labelY, 17,
                                      field.w / 2 - 28, kTextSecondary);
        const int textY = fonts_.bold.centeredY(field.y, field.h, 24);
        const int valueWidth = fonts_.bold.measure(value, 24);
        const int valueX = std::max(field.x + field.w / 2, field.x + field.w - 18 - valueWidth);
        fonts_.bold.drawTruncated(canvas, value, valueX, textY, 24,
                                 field.x + field.w - 14 - valueX, kTextPrimary);
    };

    if (creating || joining) {
        if (joining) drawField(false, !loftRoomEditingPin_, loftRoomDraft_);
        drawField(true, loftRoomEditingPin_, std::string(loftRoomPin_.size(), '*'));
        for (size_t key = 0; key < kLoftRoomDigits.size(); ++key) {
            drawPillButton(canvas, fonts_, loftRoomKeyRect(box, static_cast<int>(key)),
                           std::string(kLoftRoomDigits.substr(key, 1)),
                           loftRoomKey_ == static_cast<int>(key), kBorderFocus);
        }
        drawPillButton(canvas, fonts_, loftRoomActionRect(box, 0), loftText("Apagar"),
                       loftRoomKey_ == 10 && !loftRoomWaiting_, kBorderFocus);
        const bool validPin = loftRoomPin_.empty() || loftRoomPin_.size() >= kLoftRoomPinMin;
        const bool ready = validPin && (creating || loftRoomDraft_.size() == kLoftRoomCodeLength);
        drawPillButton(canvas, fonts_, loftRoomActionRect(box, 1),
                       loftText(creating ? "Criar sala" : "Entrar na sala"),
                       loftRoomKey_ == 11 && !loftRoomWaiting_,
                       ready ? kEmerald : kBorderFocus);
        std::string shortcutBar;
        if (joining) {
            shortcutBar += std::string("[L1/R1] ") + loftText("Trocar campo") + "   •   ";
        }
        shortcutBar += std::string("[Quadrado] ") + loftText("Apagar") + "   •   [Triangulo] " +
                       loftText(creating ? "Criar sala" : "Entrar na sala") + "   •   [O] " + loftText("Voltar");
        const std::string formatted = ui::formatPromptText(shortcutBar);
        const int sw = std::min(box.w - 48, fonts_.semibold.measure(formatted, 15));
        fonts_.semibold.drawTruncated(canvas, formatted, box.x + (box.w - sw) / 2, box.y + box.h - 42,
                                     15, box.w - 48, kTextSecondary);
    } else if (active) {
        const ui::Rect codeRect = loftRoomLandingActionRect(box, 0);
        canvas.fillRect(codeRect, kPanelSubBg, 10);
        canvas.strokeRect(codeRect, kBorderMuted, 1, 10);
        fonts_.semibold.draw(canvas, loftText("Código da sala"), codeRect.x + 16,
                             fonts_.semibold.centeredY(codeRect.y, codeRect.h, 16), 16, kTextSecondary);
        const int cwVal = fonts_.bold.measure(loftRoomCode_, 22);
        fonts_.bold.draw(canvas, loftRoomCode_, codeRect.x + codeRect.w - 18 - cwVal,
                         fonts_.bold.centeredY(codeRect.y, codeRect.h, 22), 22, kEmerald);
        drawPillButton(canvas, fonts_, loftRoomLandingActionRect(box, 1),
                       loftText(loftRoomHosting_ ? "Encerrar Sessao" : "Sair da sala"),
                       settingsFocusIdx_ == 0 && !loftRoomWaiting_, kDanger);
    } else if (onCreateLoftRoom || onJoinLoftRoom) {
        drawPillButton(canvas, fonts_, loftRoomLandingActionRect(box, 0), loftText("Criar sala"),
                       settingsFocusIdx_ == 0 && !loftRoomWaiting_, kBorderFocus);
        drawPillButton(canvas, fonts_, loftRoomLandingActionRect(box, 1), loftText("Entrar com código"),
                       settingsFocusIdx_ == 1 && !loftRoomWaiting_, kBorderFocus);
    }

    if (loftFriendsVisible()) {
        const auto search = friendSearchRect(box);
        const auto addBtn = friendAddBtnRect(box);
        const auto list = loftFriendViewport(box);
        fonts_.bold.draw(canvas, loftText("Amigos do Loft"), list.x, box.y + 166, 19, kTextPrimary);

        // Search input box to filter friends by Loft name
        const bool searchFocused = (settingsFocusIdx_ == 2 && !addFriendModalOpen_);
        canvas.fillRect(search, searchFocused ? kRowFocusBg : kPanelSubBg, 10);
        canvas.strokeRect(search, searchFocused ? kBorderFocus : kBorderMuted, searchFocused ? 2 : 1, 10);
        const bool emptyQuery = friendFilterQuery_.empty();
        const std::string displayQ = emptyQuery ? std::string(loftText("Procurar amigo..."))
                                                : (friendFilterQuery_ + (searchFocused ? "|" : ""));
        fonts_.semibold.drawTruncated(canvas, displayQ, search.x + 16,
                                      fonts_.semibold.centeredY(search.y, search.h, 17), 17,
                                      search.w - (emptyQuery ? 32 : 60),
                                      emptyQuery ? kTextDim : kTextPrimary);
        if (!emptyQuery) {
            const ui::Rect clr = friendSearchClearRect(box);
            canvas.fillRect(clr, ui::rgba(255, 255, 255, 22), 8);
            fonts_.bold.draw(canvas, "x", clr.x + (clr.w - fonts_.bold.measure("x", 16)) / 2,
                             fonts_.bold.centeredY(clr.y, clr.h, 16), 16, kTextSecondary);
        }

        // "+ Adicionar" button right beside the search bar
        drawPillButton(canvas, fonts_, addBtn, std::string("+ ") + loftText("Adicionar"),
                       settingsFocusIdx_ == 3 && !addFriendModalOpen_, kEmerald);

        canvas.fillRect(list, kPanelSubBg, 10);
        const auto filtered = filteredLoftFriendIndices();
        if (filtered.empty()) {
            const char* emptyMsg = loftFriends_.empty()
                ? loftText("Nenhum amigo com Loft disponível.")
                : loftText("Nenhum amigo encontrado.");
            fonts_.regular.drawTruncated(canvas, emptyMsg, list.x + 18, list.y + 22, 16, list.w - 36, kTextSecondary);
        }
        const int rows = loftFriendVisibleRows(box);
        const int count = static_cast<int>(filtered.size());
        const int first = std::min(loftFriendsFirst_, std::max(0, count - rows));
        for (int row = 0; row < rows && first + row < count; ++row) {
            const int fIdx = filtered[static_cast<size_t>(first + row)];
            const auto& fv = loftFriends_[static_cast<size_t>(fIdx)];
            const auto rect = loftFriendRow(box, row);
            const bool focused = (settingsFocusIdx_ == first + row + 4 && !addFriendModalOpen_);
            const auto offline = ui::rgba(144, 152, 149);
            canvas.fillRect(rect, focused ? kRowFocusBg : kRowBg, 10);
            canvas.strokeRect(rect, focused ? kBorderFocus : (fv.pendingIncoming ? kGold : kBorderMuted),
                              focused ? 2 : 1, 10);
            if (static_cast<size_t>(fIdx) < loftFriendPortraits_.size()) {
                canvas.drawImage(loftFriendPortraits_[static_cast<size_t>(fIdx)], rect.x + 10, rect.y + 8,
                                 (fv.online || fv.pendingIncoming) ? 255 : 155);
            }
            if (fv.pendingIncoming) {
                const ui::Rect accBtn = loftFriendAcceptBtn(rect);
                const ui::Rect rejBtn = loftFriendRejectBtn(rect);
                const int textMaxW = std::max(80, accBtn.x - rect.x - 76);
                fonts_.bold.drawTruncated(canvas, fv.gamertag, rect.x + 62, rect.y + 10, 18, textMaxW, kTextPrimary);
                fonts_.semibold.drawTruncated(canvas, loftText("Pedido de amizade"), rect.x + 62, rect.y + 34,
                                              14, textMaxW, kGold);
                drawPillButton(canvas, fonts_, accBtn, loftText("Aceitar"),
                               focused && friendRowSubFocus_ == 0, kEmerald);
                drawPillButton(canvas, fonts_, rejBtn, loftText("Rejeitar"),
                               focused && friendRowSubFocus_ == 1, kDanger);
            } else {
                const ui::Rect actBtn = loftFriendActionBtn(rect);
                const int textMaxW = std::max(80, actBtn.x - rect.x - 76);
                fonts_.bold.drawTruncated(canvas, fv.gamertag, rect.x + 62, rect.y + 10, 18, textMaxW,
                                          fv.online ? kTextPrimary : offline);
                const ui::Color dotCol = fv.invitedYou ? kGold
                                       : fv.joinable ? kEmerald
                                       : fv.online ? kEmerald : offline;
                const char* statusTag = fv.invitedYou ? loftText("Convidou você!")
                                      : fv.joinable ? loftText("Sala aberta")
                                      : fv.online ? loftText("Online agora")
                                                  : loftText("Offline");
                std::string subLine = statusTag;
                if (!fv.online) {
                    subLine += std::string("  •  ") + formatLastSeenText(false, fv.lastSeenSec);
                }
                canvas.fillCircle(static_cast<float>(rect.x + 67), static_cast<float>(rect.y + 42), 4.0f, dotCol);
                fonts_.semibold.drawTruncated(canvas, subLine, rect.x + 78, rect.y + 34, 14, textMaxW - 16,
                                              fv.invitedYou ? kGold : fv.online ? kEmerald : kTextSecondary);
                drawPillButton(canvas, fonts_, actBtn,
                               loftText(fv.joinable ? "Entrar" : "Convidar"),
                               focused, fv.joinable ? kEmerald : kBorderFocus);
            }
        }
        if (count > rows) {
            const int track = rows * kLoftFriendRowHeight - 6;
            const int thumb = std::max(22, track * rows / count);
            const int offset = (track - thumb) * first / (count - rows);
            canvas.fillRect({list.x + list.w - 5, list.y + offset, 3, thumb}, kBorderMuted, 2);
        }
    }

    const std::string feedback = loftRoomWaiting_ && loftConnecting_.empty() ? loftText("Aguarde...")
                               : !active && !onCreateLoftRoom && !onJoinLoftRoom
                                   ? loftText("Visitas online indisponíveis.") : "";
    fonts_.semibold.drawTruncated(canvas, feedback, box.x + 28,
                                  box.y + box.h - 30, 16,
                                  box.w - 56, loftRoomError_.empty() ? kTextSecondary : kDanger);

    if (addFriendModalOpen_) {
        renderAddFriendModal(canvas);
    }
}

void LoftScreen::renderAddFriendModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, ui::rgba(0, 0, 0, 155));
    const ui::Rect modal = addFriendModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, modal, kBorderFocus);
    fonts_.bold.draw(canvas, loftText("Adicionar amigo"), modal.x + 28, modal.y + 22, 24, kTextPrimary);
    fonts_.regular.drawTruncated(canvas, loftText("Busque pelo nome do jogador no Loft."),
                                 modal.x + 28, modal.y + 58, 16, modal.w - 56, kTextSecondary);

    const ui::Rect inp = addFriendInputRect(modal);
    const ui::Rect sbtn = addFriendSearchBtnRect(modal);
    const bool inpFocus = (addFriendFocus_ == 0);
    canvas.fillRect(inp, inpFocus ? kRowFocusBg : kPanelSubBg, 10);
    canvas.strokeRect(inp, inpFocus ? kBorderFocus : kBorderMuted, inpFocus ? 2 : 1, 10);
    const bool emptyQ = addFriendQuery_.empty();
    const std::string disp = emptyQ ? std::string(loftText("Procurar amigo..."))
                                    : (addFriendQuery_ + (inpFocus ? "|" : ""));
    fonts_.semibold.drawTruncated(canvas, disp, inp.x + 16,
                                  fonts_.semibold.centeredY(inp.y, inp.h, 17), 17,
                                  inp.w - 32, emptyQ ? kTextDim : kTextPrimary);
    drawPillButton(canvas, fonts_, sbtn, loftText("Buscar"), addFriendFocus_ == 1, kEmerald);

    const ui::Rect list = addFriendResultsViewport(modal);
    canvas.fillRect(list, kPanelSubBg, 10);
    if (addFriendResults_.empty() && !addFriendStatus_.empty()) {
        fonts_.regular.drawTruncated(canvas, addFriendStatus_, list.x + 18, list.y + 22, 16,
                                     list.w - 36, kTextSecondary);
    }
    const int rows = addFriendVisibleRows(modal);
    const int count = static_cast<int>(addFriendResults_.size());
    const int first = std::min(addFriendFirst_, std::max(0, count - rows));
    for (int row = 0; row < rows && first + row < count; ++row) {
        const int idx = first + row;
        const auto& p = addFriendResults_[static_cast<size_t>(idx)];
        const ui::Rect rr = addFriendResultRow(modal, row);
        const bool focused = (addFriendFocus_ == idx + 2);
        canvas.fillRect(rr, focused ? kRowFocusBg : kRowBg, 10);
        canvas.strokeRect(rr, focused ? kBorderFocus : kBorderMuted, focused ? 2 : 1, 10);
        if (static_cast<size_t>(idx) < addFriendPortraits_.size()) {
            canvas.drawImage(addFriendPortraits_[static_cast<size_t>(idx)], rr.x + 10, rr.y + 7,
                             p.online ? 255 : 165);
        }
        const ui::Rect actBtn = addFriendResultActionBtn(rr);
        const int textMaxW = std::max(80, actBtn.x - rr.x - 76);
        fonts_.bold.drawTruncated(canvas, p.name, rr.x + 62, rr.y + 9, 17, textMaxW, kTextPrimary);
        fonts_.semibold.drawTruncated(canvas, formatLastSeenText(p.online, p.lastSeenSec), rr.x + 62, rr.y + 32,
                                      13, textMaxW, p.online ? kEmerald : kTextSecondary);
        const char* btnLbl = p.relation == "friend" ? loftText("Já é amigo")
                           : p.relation == "outgoing" ? loftText("Pendente")
                           : p.relation == "incoming" ? loftText("Aceitar")
                                                      : loftText("Adicionar");
        const ui::Color accent = p.relation == "friend" ? kBorderMuted
                               : p.relation == "outgoing" ? kGold
                                                          : kEmerald;
        drawPillButton(canvas, fonts_, actBtn, btnLbl, focused, accent);
    }
    const bool kb = ui::g_keyboardHints.load();
    const std::string hint = kb ? loftText("Enter Buscar/Adicionar  •  Esc Fechar")
                                : ui::formatPromptText(loftText("[X] Buscar/Adicionar  •  [Quadrado] Teclado  •  [O] Voltar"));
    fonts_.semibold.drawTruncated(canvas, hint, modal.x + 28, modal.y + modal.h - 36, 14,
                                  modal.w - 56, kTextSecondary);
}

void LoftScreen::renderSettingsModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = settingsModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kBorderFocus);

    fonts_.bold.draw(canvas, loftText("Configuracoes do Loft"), box.x + 28, box.y + 22, 26, kTextPrimary);

    // Interactive lighting toggle row
    const bool secScreen = canvas.width() <= 1280;
    const bool lightFocused = settingsFocusIdx_ == 0;
    ui::Rect lightRow{box.x + 28, box.y + 76, box.w - 56, 72};
    canvas.fillRect(lightRow, lightFocused ? kRowFocusBg : kRowBg, 12);
    canvas.strokeRect(lightRow, lightFocused ? kBorderFocus : kBorderMuted, lightFocused ? 2 : 1, 12);

    fonts_.semibold.draw(canvas, loftText("Iluminacao Local"), lightRow.x + 18, lightRow.y + 12, 19, kTextPrimary);
    fonts_.regular.draw(canvas, loftText("Alterna entre sombras das luminarias e luz geral da sala"),
                        lightRow.x + 18, lightRow.y + 40, 14, kTextDim);

    const bool lightOn = map_.wallet().roomLightOn;
    const std::string modeTxt = std::string("<  ") + loftText(lightOn ? "Luz Geral Acesa" : "Luz Real Dinamica") + "  >";
    const int mw = fonts_.bold.measure(modeTxt, 18) + 28;
    ui::Rect modePill{lightRow.x + lightRow.w - mw - 18, lightRow.y + 17, mw, 38};
    canvas.fillRect(modePill, lightOn ? kGoldBg : kEmeraldBg, 10);
    canvas.strokeRect(modePill, lightOn ? kGoldBorder : kBorderFocus, 1, 10);
    fonts_.bold.draw(canvas, modeTxt, modePill.x + 14,
                     fonts_.bold.centeredY(modePill.y, modePill.h, 18), 18,
                     lightOn ? kGold : kEmerald);

    const ui::Rect friendRow = allowLoftFriendsRow(box);
    const bool friendFocused = settingsFocusIdx_ == 1;
    canvas.fillRect(friendRow, friendFocused ? kRowFocusBg : kRowBg, 12);
    canvas.strokeRect(friendRow, friendFocused ? kBorderFocus : kBorderMuted, friendFocused ? 2 : 1, 12);
    const char* preference = loftText(allowLoftFriends_ ? "Sim" : "Não");
    const int preferenceWidth = std::max(64, fonts_.bold.measure(preference, 18) + 28);
    const ui::Rect preferencePill{friendRow.x + friendRow.w - preferenceWidth - 18,
                                  friendRow.y + 17, preferenceWidth, 38};
    fonts_.semibold.drawTruncated(canvas, loftText("Permitir visitas de amigos"), friendRow.x + 18,
                                  friendRow.y + 12, 19, friendRow.w - preferenceWidth - 68, kTextPrimary);
    fonts_.regular.drawTruncated(canvas, loftText("Amigos do Xbox podem entrar no seu Loft quando você estiver online."),
                                 friendRow.x + 18, friendRow.y + 40, 14, friendRow.w - preferenceWidth - 68, kTextDim);
    drawPillButton(canvas, fonts_, preferencePill, preference, friendFocused, kBorderFocus);

    const auto indicatorRow = matchIndicatorsRow(box);
    const bool indicatorFocused = settingsFocusIdx_ == 2;
    canvas.fillRect(indicatorRow, indicatorFocused ? kRowFocusBg : kRowBg, 12);
    canvas.strokeRect(indicatorRow, indicatorFocused ? kBorderFocus : kBorderMuted, indicatorFocused ? 2 : 1, 12);
    const char* indicatorValue = loftText(showMatchIndicators() ? "Sim" : "Não");
    const int indicatorWidth = std::max(64, fonts_.bold.measure(indicatorValue, 18) + 28);
    fonts_.semibold.drawTruncated(canvas, loftText("Mostrar indicadores de partidas em andamento"),
                                  indicatorRow.x + 18, fonts_.semibold.centeredY(indicatorRow.y, indicatorRow.h, 19),
                                  19, indicatorRow.w - indicatorWidth - 68, kTextPrimary);
    drawPillButton(canvas, fonts_, {indicatorRow.x + indicatorRow.w - indicatorWidth - 18,
                   indicatorRow.y + 7, indicatorWidth, 38}, indicatorValue, indicatorFocused, kBorderFocus);

    const auto musicRow = musicToggleRow(box);
    const bool musicFocused = settingsFocusIdx_ == 3;
    canvas.fillRect(musicRow, musicFocused ? kRowFocusBg : kRowBg, 12);
    canvas.strokeRect(musicRow, musicFocused ? kBorderFocus : kBorderMuted, musicFocused ? 2 : 1, 12);
    const char* musicValue = loftText(map_.wallet().musicEnabled ? "Ligada" : "Desligada");
    const int musicWidth = std::max(84, fonts_.bold.measure(musicValue, 18) + 28);
    fonts_.semibold.drawTruncated(canvas, loftText("Música do Loft"),
                                  musicRow.x + 18, fonts_.semibold.centeredY(musicRow.y, musicRow.h, 19),
                                  19, musicRow.w - musicWidth - 68, kTextPrimary);
    drawPillButton(canvas, fonts_, {musicRow.x + musicRow.w - musicWidth - 18,
                   musicRow.y + 7, musicWidth, 38}, musicValue, musicFocused, kBorderFocus);

    const auto nameRow = avatarNameRow(box);
    const bool nameFocused = settingsFocusIdx_ == 4;
    canvas.fillRect(nameRow, nameFocused ? kRowFocusBg : kRowBg, 12);
    canvas.strokeRect(nameRow, nameFocused ? kBorderFocus : kBorderMuted, nameFocused ? 2 : 1, 12);
    const std::string editLbl = loftText("Editar");
    const int editW = std::max(84, fonts_.bold.measure(editLbl, 18) + 28);
    fonts_.semibold.drawTruncated(canvas, loftText("Nome do Avatar"),
                                  nameRow.x + 18, nameRow.y + 8,
                                  18, nameRow.w - editW - 68, kTextPrimary);
    fonts_.regular.drawTruncated(canvas, formattedDisplayName(),
                                 nameRow.x + 18, nameRow.y + 30,
                                 15, nameRow.w - editW - 68, kTextDim);
    drawPillButton(canvas, fonts_, {nameRow.x + nameRow.w - editW - 18,
                   nameRow.y + 9, editW, 38}, editLbl, nameFocused, kBorderFocus);

    // Account & Wallet Summary
    const int bottomReserve = secScreen ? 84 : 28;
    const int walletY = nameRow.y + nameRow.h + 14;
    ui::Rect walletBox{box.x + 28, walletY, box.w - 56, box.y + box.h - walletY - bottomReserve};
    canvas.fillRect(walletBox, kPanelSubBg, 14);
    canvas.strokeRect(walletBox, kBorderMuted, 1, 14);

    fonts_.bold.draw(canvas, loftText("Conta & Carteira"), walletBox.x + 20, walletBox.y + 16, 20, kTextPrimary);

    const std::string idPart = map_.wallet().accountId >= 0
                                   ? ("ID #" + std::to_string(map_.wallet().accountId) + "   •   ")
                                   : std::string{};
    const std::string accountInfo =
        idPart + formattedDisplayName() +
        "   •   " + loftFormatText("Tempo Ativo: %1", formatDurationMinSec(map_.wallet().totalPlaySeconds));
    fonts_.semibold.drawTruncated(canvas, accountInfo, walletBox.x + 20, walletBox.y + 48, 16, walletBox.w - 40, kTextSecondary);

    // Unified Gold currency card inside summary
    ui::Rect gdCard{walletBox.x + 20, walletBox.y + 82, walletBox.w - 40, 56};
    canvas.fillRect(gdCard, kGoldBg, 10);
    canvas.strokeRect(gdCard, kGoldBorder, 1, 10);
    fonts_.semibold.draw(canvas, loftText("Saldo PSBox Gold"), gdCard.x + 14, gdCard.y + 8, 13, kTextSecondary);
    fonts_.bold.draw(canvas, formatIntDots(displayedGold()) + " Gold", gdCard.x + 14, gdCard.y + 27, 20, kGold);

    fonts_.semibold.draw(canvas, loftText("Ultimas Transacoes"), walletBox.x + 20, walletBox.y + 154, 16, kTextSecondary);
    canvas.fillRect({walletBox.x + 20, walletBox.y + 180, walletBox.w - 40, 1}, ui::rgba(255, 255, 255, 22));

    const auto& txs = map_.wallet().transactions;
    int ty = walletBox.y + 190;
    if (txs.empty()) {
        fonts_.regular.draw(canvas, loftText("Nenhuma transacao registrada ainda."), walletBox.x + 20, ty + 4, 16, kTextDim);
    } else {
        const int maxShown = std::clamp((walletBox.h - 194) / 38, 0, 6);
        int shown = 0;
        for (int i = static_cast<int>(txs.size()) - 1; i >= 0 && shown < maxShown; --i, ++shown) {
            const auto& tx = txs[static_cast<size_t>(i)];
            ui::Rect row{walletBox.x + 20, ty + shown * 38, walletBox.w - 40, 32};
            canvas.fillRect(row, ui::rgba(255, 255, 255, 10), 6);

            const std::string deltaStr = (tx.delta >= 0 ? "+" : "") + formatIntDots(tx.delta) + " Gold";
            const ui::Color deltaCol = (tx.delta < 0) ? kDanger : kGold;
            const int dw = fonts_.bold.measure(deltaStr, 15);
            fonts_.bold.draw(canvas, deltaStr, row.x + row.w - dw - 12,
                             fonts_.bold.centeredY(row.y, row.h, 15), 15, deltaCol);

            const auto description = transactionDisplayText(tx.description);
            std::string descTxt = tx.date.empty() ? description : (tx.date + " • " + description);
            fonts_.regular.drawTruncated(canvas, descTxt, row.x + 12,
                                         fonts_.regular.centeredY(row.y, row.h, 15),
                                         15, row.w - dw - 36, kTextSecondary);
        }
    }
    if (secScreen) {
        ui::Rect sgBtn{box.x + 28, box.y + box.h - 68, box.w - 56, 48};
        drawPillButton(canvas, fonts_, sgBtn, loftText("SmartGlass (Video & Audio)"), settingsFocusIdx_ == 5, kBorderFocus);
    }
    if (avatarNameEditOpen_) {
        renderAvatarNameEditModal(canvas);
    }
}

void LoftScreen::renderAvatarNameEditModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, ui::rgba(0, 0, 0, 175));
    const int mw = std::min(720, canvas.width() - 80);
    const bool hasSug = !avatarNameSuggestion_.empty();
    const int mh = hasSug ? 340 : 284;
    const ui::Rect m{(canvas.width() - mw) / 2, (canvas.height() - mh) / 2, mw, mh};
    drawModalFrame(canvas, m, kBorderFocus);

    fonts_.bold.draw(canvas, loftText("Alterar nome do avatar"), m.x + 28, m.y + 24, 24, kTextPrimary);

    const std::string gt = map_.wallet().gamertag;
    const std::string preview = (!avatarNameInput_.empty() && !gt.empty() &&
                                 toLowerAsciiSimple(avatarNameInput_) != toLowerAsciiSimple(gt))
                                    ? (avatarNameInput_ + " (" + gt + ")")
                                    : (!avatarNameInput_.empty() ? avatarNameInput_ : (gt.empty() ? "Player" : gt));
    fonts_.regular.drawTruncated(canvas, loftFormatText("Exibição: %1", preview),
                                 m.x + 28, m.y + 60, 16, m.w - 56, kTextSecondary);

    const ui::Rect inputBox{m.x + 28, m.y + 92, m.w - 56, 54};
    canvas.fillRect(inputBox, ui::rgba(14, 19, 30, 255), 10);
    canvas.strokeRect(inputBox, avatarNameError_.empty() ? kBorderFocus : kDanger, 2, 10);
    const std::string shown = avatarNameInput_ + (pendingAvatarName_ ? "" : "_");
    fonts_.semibold.drawTruncated(canvas, shown, inputBox.x + 16,
                                  fonts_.semibold.centeredY(inputBox.y, inputBox.h, 22),
                                  22, inputBox.w - 32, kTextPrimary);

    int btnY = m.y + m.h - 72;
    if (!avatarNameError_.empty()) {
        fonts_.semibold.drawTruncated(canvas, avatarNameError_, m.x + 28, m.y + 158, 17, m.w - 56, kDanger);
    } else if (pendingAvatarName_) {
        fonts_.regular.draw(canvas, loftText("Verificando disponibilidade..."), m.x + 28, m.y + 158, 16, kTextSecondary);
    } else {
        fonts_.regular.drawTruncated(canvas, loftText("Digite no teclado ou use o teclado do sistema (2 a 24 caracteres)."),
                                     m.x + 28, m.y + 158, 15, m.w - 56, kTextDim);
    }

    if (hasSug) {
        const ui::Rect sugBtn{m.x + 28, m.y + 194, m.w - 56, 46};
        const std::string sugLbl = loftFormatText("Usar sugestão: %1", avatarNameSuggestion_);
        drawPillButton(canvas, fonts_, sugBtn, sugLbl, avatarNameModalFocus_ == 1, kGoldBorder);
    }

    const int bw = 180;
    const ui::Rect saveBtn{m.x + m.w - 28 - bw, btnY, bw, 46};
    const ui::Rect cancelBtn{saveBtn.x - 14 - bw, btnY, bw, 46};
    drawPillButton(canvas, fonts_, cancelBtn, loftText("Cancelar"), avatarNameModalFocus_ == 2, kBorderMuted);
    drawPillButton(canvas, fonts_, saveBtn, loftText("Salvar"), avatarNameModalFocus_ == 0, kBorderFocus);
}

void LoftScreen::renderFeedbackModal(ui::Canvas& canvas, float nowSec) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const bool hasSysKb = platform::systemKeyboardAvailable();
    const FeedbackModalLayout L = computeFeedbackLayout(
        canvas.width(), canvas.height(), hasSysKb, compact43_, dualScreen_);
    const ui::Rect box = L.box;
    const auto& activeCat = kFeedbackCategories[static_cast<size_t>(
        std::clamp(feedbackCategoryIdx_, 0, kFeedbackCategoryCount - 1))];
    drawModalFrame(canvas, box, activeCat.accent);

    // Header
    fonts_.bold.draw(canvas, loftText("Enviar Feedback"), box.x + 28, box.y + 18, compact43_ ? 30 : 26, kTextPrimary);
    fonts_.regular.drawTruncated(
        canvas,
        loftText("Envie sugestões, reporte problemas ou avalie sua experiência no Loft"),
        box.x + 28, box.y + (compact43_ ? 56 : 50), compact43_ ? 17 : 15, box.w - 300, kTextDim);

    // Online / Offline status badge on header right
    {
        const bool isOnline = onlineAccount_ && (kartSettlementWriter || onlineWriter);
        const std::string badgeTxt = isOnline ? loftText("Conectado ao Loft") : loftText("Modo Offline");
        const int bw = fonts_.semibold.measure(badgeTxt, 14) + 38;
        const ui::Rect badge{box.x + box.w - 28 - bw, box.y + 22, bw, 32};
        canvas.fillRect(badge, isOnline ? kEmeraldBg : kGoldBg, 16);
        canvas.strokeRect(badge, isOnline ? kEmeraldBorder : kGoldBorder, 1, 16);
        canvas.fillCircle(static_cast<float>(badge.x + 15), static_cast<float>(badge.y + 16),
                          4.5f, isOnline ? kEmerald : kGold);
        fonts_.semibold.draw(canvas, badgeTxt, badge.x + 26,
                             fonts_.semibold.centeredY(badge.y, badge.h, 14), 14,
                             isOnline ? ui::rgba(167, 243, 208) : kGold);
    }
    canvas.fillRect({box.x + 24, box.y + (compact43_ ? 82 : 74), box.w - 48, 1}, ui::rgba(255, 255, 255, 24));

    // Zone 0: Category selector with L1 / R1 bumper badges
    auto drawBumperBadge = [&](ui::Rect r, const char* label) {
        canvas.fillRect(r, ui::rgba(30, 41, 59, 220), 9);
        canvas.strokeRect(r, ui::rgba(148, 163, 184, 140), 1, 9);
        const int tw = fonts_.bold.measure(label, 13);
        fonts_.bold.draw(canvas, label, r.x + (r.w - tw) / 2,
                         fonts_.bold.centeredY(r.y, r.h, 13), 13, kTextSecondary);
    };
    const bool kbHints = ui::g_keyboardHints.load();
    drawBumperBadge(L.l1Pill, kbHints ? "Q" : "L1");
    drawBumperBadge(L.r1Pill, kbHints ? "E" : "R1");

    for (int i = 0; i < kFeedbackCategoryCount; ++i) {
        const ui::Rect cr = L.categories[static_cast<size_t>(i)];
        const auto& cat = kFeedbackCategories[static_cast<size_t>(i)];
        const bool selected = (feedbackCategoryIdx_ == i);
        const bool focused = (!pendingFeedback_ && feedbackFocusZone_ == 0 && feedbackFocusCol_ == i);

        canvas.fillRect(cr, selected ? ui::withAlpha(cat.accent, 48) : kRowBg, 11);
        canvas.strokeRect(cr, focused ? ui::rgba(255, 255, 255)
                                      : (selected ? cat.accent : kBorderMuted),
                          (focused || selected) ? 2 : 1, 11);
        canvas.fillCircle(static_cast<float>(cr.x + 18), static_cast<float>(cr.y + cr.h / 2),
                          5.0f, selected ? cat.accent : kTextDim);
        const std::string lbl = loftText(cat.label);
        const int catFs = compact43_ ? 20 : 16;
        fonts_.bold.drawTruncated(
            canvas, lbl, cr.x + 30, fonts_.bold.centeredY(cr.y, cr.h, catFs),
            catFs, cr.w - 40, selected ? kTextPrimary : kTextSecondary);
    }

    // Message input box with live word-wrap, blinking cursor & codepoint counter
    const std::string sanitizedPreview = sanitizeFeedbackText(feedbackMessage_);
    const int cpCount = utf8CodepointCount(feedbackMessage_);
    const int cleanCount = utf8CodepointCount(sanitizedPreview);
    const bool meetsMin = cleanCount >= kFeedbackMinChars;

    canvas.fillRect(L.textBox, ui::rgba(10, 15, 25, 246), 14);
    canvas.strokeRect(L.textBox, meetsMin ? kEmeraldBorder : kBorderFocus, 2, 14);

    const int bodyFs = hasSysKb ? (compact43_ ? 26 : 22) : 18;
    const int lineStep = hasSysKb ? (compact43_ ? 36 : 30) : 24;
    const int footerStripH = hasSysKb ? 44 : 34;

    const bool cursorOn = !pendingFeedback_ && (std::fmod(nowSec, 1.0f) < 0.55f);
    if (feedbackMessage_.empty()) {
        const std::string ph = hasSysKb
                                   ? (dualScreen_
                                          ? loftText("Digite sua mensagem usando o teclado na tela inferior (mín. 5 caracteres)...")
                                          : loftText("Toque aqui para digitar sua mensagem (mín. 5 caracteres)..."))
                                   : loftText("Digite sua mensagem com o teclado ou use as teclas abaixo (mín. 5 caracteres)...");
        auto wrappedPh = fonts_.regular.wrap(ph, bodyFs, L.textBox.w - 40, 4);
        int py = L.textBox.y + 20;
        for (size_t li = 0; li < wrappedPh.size(); ++li) {
            fonts_.regular.draw(canvas, wrappedPh[li], L.textBox.x + 22, py, bodyFs, kTextDim);
            py += lineStep;
        }
        if (cursorOn) {
            canvas.fillRect({L.textBox.x + 18, L.textBox.y + 22, 3, bodyFs + 4}, kEmerald);
        }
    } else {
        std::string displayStr = feedbackMessage_;
        if (cursorOn) displayStr += "|";
        std::vector<std::string> allLines;
        size_t start = 0;
        while (start <= displayStr.size()) {
            const size_t nl = displayStr.find('\n', start);
            const std::string para = (nl == std::string::npos)
                                         ? displayStr.substr(start)
                                         : displayStr.substr(start, nl - start);
            if (para.empty()) {
                allLines.emplace_back("");
            } else {
                auto wrapped = fonts_.regular.wrap(para, bodyFs, L.textBox.w - 40, 32);
                for (auto& wl : wrapped) allLines.push_back(std::move(wl));
            }
            if (nl == std::string::npos) break;
            start = nl + 1;
        }
        const int maxVisibleLines = std::max(5, (L.textBox.h - footerStripH - 28) / lineStep);
        const int firstLine = std::max(0, static_cast<int>(allLines.size()) - maxVisibleLines);
        int ty = L.textBox.y + 18;
        for (int li = firstLine; li < static_cast<int>(allLines.size()); ++li) {
            fonts_.regular.draw(canvas, allLines[static_cast<size_t>(li)], L.textBox.x + 22, ty, bodyFs, kTextPrimary);
            ty += lineStep;
        }
    }

    // Footer strip inside textBox: status / minimum hint on left, counter on right
    canvas.fillRect({L.textBox.x + 16, L.textBox.y + L.textBox.h - footerStripH, L.textBox.w - 32, 1},
                    ui::rgba(255, 255, 255, 18));
    const std::string counterStr = std::to_string(cpCount) + " / " + std::to_string(kFeedbackMaxChars);
    const ui::Color counterCol = !meetsMin ? kTextDim : (cpCount >= 450 ? kGold : kEmerald);
    const int cntFs = hasSysKb ? 18 : 15;
    const int cntW = fonts_.bold.measure(counterStr, cntFs);
    fonts_.bold.draw(canvas, counterStr, L.textBox.x + L.textBox.w - 20 - cntW,
                     fonts_.bold.centeredY(L.textBox.y + L.textBox.h - footerStripH, footerStripH, cntFs),
                     cntFs, counterCol);

    const std::string leftInfo = !feedbackStatusMsg_.empty()
                                     ? feedbackStatusMsg_
                                     : (meetsMin ? std::string(loftText("Pronto para enviar"))
                                                 : std::string(loftText("Mínimo de 5 caracteres")));
    const ui::Color leftCol = !feedbackStatusMsg_.empty()
                                  ? (feedbackStatusError_ ? ui::rgba(252, 165, 165) : kGold)
                                  : (meetsMin ? ui::rgba(167, 243, 208) : kTextDim);
    const int infoFs = hasSysKb ? 17 : 14;
    fonts_.semibold.drawTruncated(canvas, leftInfo, L.textBox.x + 20,
                                  fonts_.semibold.centeredY(L.textBox.y + L.textBox.h - footerStripH, footerStripH, infoFs),
                                  infoFs, L.textBox.w - cntW - 56, leftCol);

    if (!hasSysKb) {
        // Zones 1..4: Virtual On-Screen Keyboard (OSK) — consoles/desktop without system IME
        for (int r = 0; r < kFeedbackOskRows; ++r) {
            for (int c = 0; c < kFeedbackOskCols; ++c) {
                const ui::Rect kr = L.oskKeys[static_cast<size_t>(r)][static_cast<size_t>(c)];
                const bool focused = (!pendingFeedback_ && feedbackFocusZone_ == (r + 1) && feedbackFocusCol_ == c);
                const char* keyLabel = feedbackOskKey(feedbackAccents_, feedbackShift_, r, c);

                canvas.fillRect(kr, focused ? kRowFocusBg : ui::rgba(26, 35, 52, 232), 10);
                canvas.strokeRect(kr, focused ? kGold : ui::rgba(71, 85, 105, 180), focused ? 2 : 1, 10);
                const int kw = fonts_.bold.measure(keyLabel, 20);
                fonts_.bold.draw(canvas, keyLabel, kr.x + (kr.w - kw) / 2,
                                 fonts_.bold.centeredY(kr.y, kr.h, 20), 20,
                                 focused ? kGold : kTextPrimary);
            }
        }

        // Zone 5: OSK Utility Row (Shift, Symbols, Space, Newline, Backspace, Clear)
        const std::array<std::string, kFeedbackUtilCount> utilLabels = {
            std::string("Aa ") + loftText("Maiúsc."),
            std::string("Áé# ") + loftText("Símbolos"),
            loftText("Espaço"),
            std::string("↵ ") + loftText("Linha"),
            std::string("← ") + loftText("Apagar"),
            loftText("Limpar"),
        };
        for (int i = 0; i < kFeedbackUtilCount; ++i) {
            const ui::Rect ur = L.utilButtons[static_cast<size_t>(i)];
            const bool focused = (!pendingFeedback_ && feedbackFocusZone_ == 5 && feedbackFocusCol_ == i);
            const bool toggled = (i == 0 && feedbackShift_) || (i == 1 && feedbackAccents_);
            const ui::Color bg = focused ? kRowFocusBg : (toggled ? ui::rgba(59, 130, 246, 64) : kRowBg);
            const ui::Color border = focused ? kGold : (toggled ? kBorderFocus : kBorderMuted);
            canvas.fillRect(ur, bg, 10);
            canvas.strokeRect(ur, border, (focused || toggled) ? 2 : 1, 10);
            const std::string& lbl = utilLabels[static_cast<size_t>(i)];
            const int lw = std::min(ur.w - 14, fonts_.semibold.measure(lbl, 16));
            fonts_.semibold.drawTruncated(
                canvas, lbl, ur.x + (ur.w - lw) / 2,
                fonts_.semibold.centeredY(ur.y, ur.h, 16), 16, ur.w - 12,
                focused ? kGold : (toggled ? ui::rgba(191, 219, 254) : kTextSecondary));
        }
    }

    // Zone 6: Primary Footer Buttons (Cancel, optional System Keyboard on single-screen Android, Send Feedback)
    for (size_t i = 0; i < L.footerButtons.size(); ++i) {
        const ui::Rect br = L.footerButtons[i];
        const bool focused = (!pendingFeedback_ && feedbackFocusZone_ == 6 &&
                              feedbackFocusCol_ == static_cast<int>(i));
        const bool isSend = (i + 1 == L.footerButtons.size());
        const bool isCancel = (i == 0);
        if (isCancel) {
            drawPillButton(canvas, fonts_, br, loftText("Cancelar"), focused, kDanger);
        } else if (!isSend) {
            drawPillButton(canvas, fonts_, br, loftText("Teclado"), focused, kAccentBlue);
        } else {
            const std::string sendLabel = pendingFeedback_ ? loftText("Enviando...") : loftText("Enviar Feedback");
            if (focused) {
                drawPillButton(canvas, fonts_, br, sendLabel, true, meetsMin ? kEmerald : kBorderFocus);
            } else if (meetsMin && !pendingFeedback_) {
                canvas.fillRect(br, ui::rgba(16, 185, 129, 46), 12);
                canvas.strokeRect(br, kEmerald, 2, 12);
                const int tw = fonts_.bold.measure(sendLabel, 19);
                fonts_.bold.draw(canvas, sendLabel, br.x + (br.w - tw) / 2,
                                 fonts_.bold.centeredY(br.y, br.h, 19), 19, ui::rgba(209, 250, 229));
            } else {
                drawPillButton(canvas, fonts_, br, sendLabel, false, kBorderMuted);
            }
        }
    }

    // Bottom controller/keyboard shortcut legend inside modal
    const std::string shortcutHint = hasSysKb
                                         ? loftText("L1/R1 Categoria  •  R2 Enviar")
                                         : ui::formatPromptText(
                                               loftText("L1/R1 Categoria  •  [Quadrado] Apagar  •  [Triangulo] Espaço  •  R2 Enviar"));
    const int shFs = compact43_ ? 16 : 14;
    const int shW = std::min(box.w - 56, fonts_.semibold.measure(shortcutHint, shFs));
    fonts_.semibold.drawTruncated(
        canvas, shortcutHint, box.x + (box.w - shW) / 2,
        box.y + box.h - (compact43_ ? 36 : 38), shFs, box.w - 56, kTextDim);
}

namespace {

ui::Color lerpColorRgba(ui::Color a, ui::Color b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const auto ar = static_cast<float>(a & 0xFFu);
    const auto ag = static_cast<float>((a >> 8) & 0xFFu);
    const auto ab = static_cast<float>((a >> 16) & 0xFFu);
    const auto br = static_cast<float>(b & 0xFFu);
    const auto bg = static_cast<float>((b >> 8) & 0xFFu);
    const auto bb = static_cast<float>((b >> 16) & 0xFFu);
    return ui::rgba(
        static_cast<uint8_t>(std::lround(ar + (br - ar) * t)),
        static_cast<uint8_t>(std::lround(ag + (bg - ag) * t)),
        static_cast<uint8_t>(std::lround(ab + (bb - ab) * t)),
        255);
}

struct DailyWheelArtCache {
    bool loaded = false;
    ui::Image hub{};
    ui::Image pointer{};
    ui::Image goldCell{};
    ui::Image goldBanner{};
    ui::Image boosterWheel{};
    ui::Image boosterCell{};
    ui::Image boosterBanner{};
    ui::Image rareCardWheel{};
    ui::Image rareCardCell{};
    ui::Image rareCardBanner{};
};

DailyWheelArtCache& dailyWheelArtCache() {
    static DailyWheelArtCache cache;
    return cache;
}

const DailyWheelArtCache& dailyWheelArt() {
    auto& cache = dailyWheelArtCache();
    if (!cache.loaded) {
        cache.loaded = true;
        auto loadRaw = [](const char* rel, ui::Image& dst) -> bool {
            std::string bytes;
            return fs::readFile(platform::assetDir() + "/" + rel, bytes) && ui::decodeImage(bytes, dst) &&
                   dst.w > 0 && dst.h > 0;
        };
        auto fitOrCopy = [](const ui::Image& src, ui::Image& dst, int targetW = 0, int targetH = 0) {
            if (src.w <= 0 || src.h <= 0) return;
            dst = (targetW > 0 && targetH > 0 && (src.w != targetW || src.h != targetH))
                      ? ui::coverResize(src, targetW, targetH)
                      : src;
        };
        ui::Image raw;
        if (loadRaw("loft/daily_wheel/wheel_hub.png", raw)) fitOrCopy(raw, cache.hub, 116, 116);
        loadRaw("loft/daily_wheel/wheel_pointer.png", cache.pointer);
        if (loadRaw("loft/tcg/online/icon_gold_coin_22.png", raw)) {
            fitOrCopy(raw, cache.goldCell, 36, 36);
            fitOrCopy(raw, cache.goldBanner, 56, 56);
        }
        if (loadRaw("loft/tcg/set01/booster_pack.png", raw)) {
            fitOrCopy(raw, cache.boosterWheel, 40, 58);
            fitOrCopy(raw, cache.boosterCell, 36, 52);
            fitOrCopy(raw, cache.boosterBanner, 74, 106);
        }
        if (loadRaw("loft/tcg/set01/fullart/s01_080.png", raw)) {
            fitOrCopy(raw, cache.rareCardWheel, 42, 58);
            fitOrCopy(raw, cache.rareCardCell, 38, 52);
            fitOrCopy(raw, cache.rareCardBanner, 76, 106);
        }
    }
    return cache;
}

ui::Image buildDailyWheelImage(int radius, float wheelAngleRad, int highlightSlice) {
    const float rWheel = static_cast<float>(radius);
    const float rBezel = rWheel + 20.0f;
    const float rHub = 54.0f;
    const int imgSize = static_cast<int>(std::ceil((rBezel + 2.0f) * 2.0f));
    const float cx = static_cast<float>(imgSize) * 0.5f;
    const float cy = static_cast<float>(imgSize) * 0.5f;

    ui::Image img;
    img.w = imgSize;
    img.h = imgSize;
    img.opaque = false;
    img.px.assign(static_cast<size_t>(imgSize) * static_cast<size_t>(imgSize), 0u);

    constexpr float kHalfPi = 1.5707963268f;
    constexpr float kTwoPi = 6.28318530718f;
    std::array<float, 9> sliceBounds{};
    sliceBounds[0] = 0.0f;
    for (int i = 0; i < 8; ++i) {
        sliceBounds[static_cast<size_t>(i + 1)] = sliceBounds[static_cast<size_t>(i)] + dailyWheelSliceSpanRad(i);
    }

    for (int py = 0; py < imgSize; ++py) {
        const float dy = (static_cast<float>(py) + 0.5f) - cy;
        for (int px = 0; px < imgSize; ++px) {
            const float dx = (static_cast<float>(px) + 0.5f) - cx;
            const float dist = std::hypot(dx, dy);
            if (dist > rBezel + 1.0f) continue;

            const float outerCov = std::clamp(rBezel + 0.65f - dist, 0.0f, 1.0f);
            ui::Color col = ui::rgba(18, 26, 42);

            if (dist >= rWheel) {
                const float bU = std::clamp((dist - rWheel) / (rBezel - rWheel), 0.0f, 1.0f);
                col = lerpColorRgba(ui::rgba(92, 62, 22), ui::rgba(32, 22, 12), std::abs(bU - 0.5f) * 1.8f);
                if (dist >= rBezel - 3.6f || dist <= rWheel + 3.2f) {
                    col = ui::rgba(234, 188, 84);
                } else if (dist >= rBezel - 5.2f || dist <= rWheel + 5.0f) {
                    col = ui::rgba(148, 106, 36);
                }
            } else if (dist <= rHub) {
                col = (dist >= rHub - 3.5f) ? ui::rgba(234, 188, 84) : ui::rgba(15, 23, 42);
            } else {
                const float relAngle = std::atan2(dy, dx) + kHalfPi;
                float local = std::fmod(relAngle - wheelAngleRad, kTwoPi);
                if (local < 0.0f) local += kTwoPi;
                int idx = 7;
                for (int si = 0; si < 8; ++si) {
                    if (local < sliceBounds[static_cast<size_t>(si + 1)]) {
                        idx = si;
                        break;
                    }
                }
                const auto& spec = kDailyWheelSlices[static_cast<size_t>(idx)];
                const float u = std::clamp((dist - rHub) / (rWheel - rHub), 0.0f, 1.0f);
                col = lerpColorRgba(spec.wedgeInner, spec.wedgeOuter, u);

                // Subtle brass inner ring filigree at 86% radius
                if (std::abs(u - 0.86f) < 0.012f) {
                    col = lerpColorRgba(col, ui::rgba(234, 188, 84), 0.35f);
                }

                if (idx == highlightSlice) {
                    col = lerpColorRgba(col, spec.accent, 0.30f + 0.22f * u);
                    if (dist >= rWheel - 5.5f) {
                        col = ui::rgba(253, 224, 71);
                    }
                }

                const float sliceStart = sliceBounds[static_cast<size_t>(idx)];
                const float sliceEnd = sliceBounds[static_cast<size_t>(idx + 1)];
                const float angDist = std::min(local - sliceStart, sliceEnd - local);
                const float spokeDistPx = angDist * dist;
                if (spokeDistPx < 2.2f) {
                    const float lineMix = std::clamp((2.2f - spokeDistPx) / 2.2f, 0.0f, 1.0f);
                    col = lerpColorRgba(col, ui::rgba(234, 188, 84), lineMix * 0.88f);
                }
            }

            const auto a = static_cast<uint8_t>(std::lround(outerCov * 255.0f));
            img.px[static_cast<size_t>(py) * static_cast<size_t>(imgSize) + static_cast<size_t>(px)] =
                ui::withAlpha(col, a);
        }
    }
    return img;
}

struct DailyWheelBaseCache {
    int radius = 0;
    int highlightSlice = -2;
    ui::Image img;
};

DailyWheelBaseCache& dailyWheelBaseCache() {
    static DailyWheelBaseCache s;
    return s;
}

const ui::Image& getCachedDailyWheelBase(int radius, int highlightSlice) {
    auto& c = dailyWheelBaseCache();
    if (c.radius != radius || c.highlightSlice != highlightSlice || c.img.px.empty()) {
        c.img = buildDailyWheelImage(radius, 0.0f, highlightSlice);
        c.radius = radius;
        c.highlightSlice = highlightSlice;
    }
    return c.img;
}

void blitRotatedDailyWheel(ui::Canvas& canvas, const ui::Image& wheel, int cx, int cy, float angleRad) {
    if (wheel.w <= 0 || wheel.h <= 0 || wheel.px.empty()) return;
    constexpr float kTwoPi = 6.28318530718f;
    float normAng = std::fmod(angleRad, kTwoPi);
    if (normAng < 0.0f) normAng += kTwoPi;
    if (normAng < 1e-4f || kTwoPi - normAng < 1e-4f) {
        canvas.drawImage(wheel, cx - wheel.w / 2, cy - wheel.h / 2);
        return;
    }

    const int s = canvas.scaleDiv();
    const float invS = 1.0f / static_cast<float>(s);
    const int bufW = canvas.bufferWidth();
    const int bufH = canvas.bufferHeight();
    const ui::Rect clip = canvas.clip();
    const int clipX0 = std::max(0, clip.x / s);
    const int clipY0 = std::max(0, clip.y / s);
    const int clipX1 = std::min(bufW, (clip.x + clip.w + s - 1) / s);
    const int clipY1 = std::min(bufH, (clip.y + clip.h + s - 1) / s);

    const float bcx = static_cast<float>(cx) * invS;
    const float bcy = static_cast<float>(cy) * invS;
    const float bRad = static_cast<float>(wheel.w) * 0.5f * invS + 1.0f;
    const float bRad2 = bRad * bRad;

    const int y0 = std::max(clipY0, static_cast<int>(std::floor(bcy - bRad)));
    const int y1 = std::min(clipY1, static_cast<int>(std::ceil(bcy + bRad)) + 1);
    if (y0 >= y1 || clipX0 >= clipX1) return;

    const float cosA = std::cos(angleRad) * static_cast<float>(s);
    const float sinA = std::sin(angleRad) * static_cast<float>(s);
    const float wheelCx = static_cast<float>(wheel.w) * 0.5f;
    const float wheelCy = static_cast<float>(wheel.h) * 0.5f;
    const int32_t duFix = static_cast<int32_t>(std::lround(cosA * 65536.0f));
    const int32_t dvFix = static_cast<int32_t>(std::lround(-sinA * 65536.0f));

    const uint32_t* __restrict__ srcPx = wheel.px.data();
    const unsigned uw = static_cast<unsigned>(wheel.w);
    const unsigned uh = static_cast<unsigned>(wheel.h);
    uint32_t* __restrict__ dstPx = canvas.data();

    for (int y = y0; y < y1; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f) - bcy;
        const float dy2 = dy * dy;
        if (dy2 > bRad2) continue;
        const float dxSpan = std::sqrt(bRad2 - dy2);
        const int rx0 = std::max(clipX0, static_cast<int>(std::floor(bcx - dxSpan)));
        const int rx1 = std::min(clipX1, static_cast<int>(std::ceil(bcx + dxSpan)) + 1);
        if (rx0 >= rx1) continue;

        const float dx0 = (static_cast<float>(rx0) + 0.5f) - bcx;
        int32_t uFix = static_cast<int32_t>(std::lround((wheelCx + dx0 * cosA + dy * sinA) * 65536.0f));
        int32_t vFix = static_cast<int32_t>(std::lround((wheelCy - dx0 * sinA + dy * cosA) * 65536.0f));
        uint32_t* __restrict__ dstRow = dstPx + static_cast<size_t>(y) * static_cast<size_t>(bufW);

        for (int x = rx0; x < rx1; ++x, uFix += duFix, vFix += dvFix) {
            const int sx = uFix >> 16;
            const int sy = vFix >> 16;
            if (static_cast<unsigned>(sx) < uw && static_cast<unsigned>(sy) < uh) {
                const uint32_t sp = srcPx[static_cast<size_t>(sy) * uw + static_cast<size_t>(sx)];
                const uint32_t a = sp >> 24;
                if (a == 255u) {
                    dstRow[x] = sp;
                } else if (a > 0u) {
                    const uint32_t d = dstRow[x];
                    const uint32_t inv = 255u - a;
                    const uint32_t rb = (((sp & 0x00FF00FFu) * a + (d & 0x00FF00FFu) * inv + 0x00800080u) >> 8) & 0x00FF00FFu;
                    const uint32_t g = (((sp & 0x0000FF00u) * a + (d & 0x0000FF00u) * inv + 0x00008000u) >> 8) & 0x0000FF00u;
                    dstRow[x] = 0xFF000000u | rb | g;
                }
            }
        }
    }
}

void drawBoosterPackEmblem(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect r) {
    canvas.fillRect({r.x + 2, r.y + 3, r.w, r.h}, ui::rgba(0, 0, 0, 95), 8);
    canvas.gradientV(r, ui::rgba(124, 58, 237), ui::rgba(67, 20, 130));
    canvas.strokeRect(r, ui::rgba(251, 191, 36), 2, 8);
    canvas.fillRect({r.x + 3, r.y + 3, r.w - 6, 4}, ui::rgba(251, 191, 36, 210), 2);
    canvas.fillRect({r.x + 3, r.y + r.h - 7, r.w - 6, 4}, ui::rgba(251, 191, 36, 210), 2);
    const bool large = (r.w >= 72);
    const float mx = static_cast<float>(r.x + r.w / 2);
    const float my = static_cast<float>(r.y + (large ? (r.h / 2 - 8) : 16));
    const float mr = large ? 15.0f : 5.5f;
    canvas.fillCircle(mx, my, mr, ui::rgba(251, 191, 36, 60));
    canvas.strokeCircle(mx, my, mr, 1.5f, ui::rgba(253, 224, 71));
    const std::string tag = large ? "TCG S01" : "TCG";
    const int px = large ? 15 : 10;
    const int tw = fonts.bold.measure(tag, px);
    fonts.bold.draw(canvas, tag, r.x + (r.w - tw) / 2,
                    r.y + r.h - (large ? 27 : 19), px, ui::rgba(254, 243, 199));
}

void drawGoldTreasureEmblem(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect r, int amount) {
    canvas.fillRect(r, ui::rgba(251, 191, 36, 26), 14);
    canvas.strokeRect(r, ui::rgba(251, 191, 36, 150), 1, 14);
    const float cx = static_cast<float>(r.x + r.w / 2);
    const float cy = static_cast<float>(r.y + r.h / 2 - 10);
    const float cr = std::min(26.0f, static_cast<float>(std::min(r.w, r.h)) * 0.26f);
    canvas.fillCircle(cx + 2.0f, cy + 3.0f, cr, ui::rgba(0, 0, 0, 90));
    canvas.fillCircle(cx, cy, cr, ui::rgba(245, 158, 11));
    canvas.fillCircle(cx, cy, cr - 3.0f, ui::rgba(251, 191, 36));
    canvas.strokeCircle(cx, cy, cr - 5.0f, 1.5f, ui::rgba(254, 243, 199));
    const int gPx = cr >= 20.0f ? 22 : 14;
    const int gw = fonts.bold.measure("G", gPx);
    fonts.bold.draw(canvas, "G", static_cast<int>(cx) - gw / 2,
                    fonts.bold.centeredY(static_cast<int>(cy - cr), static_cast<int>(cr * 2.0f), gPx),
                    gPx, ui::rgba(120, 53, 15));
    const std::string amt = "+" + std::to_string(amount);
    const int aPx = r.w >= 80 ? 18 : 13;
    const int aw = fonts.bold.measure(amt, aPx);
    fonts.bold.draw(canvas, amt, r.x + (r.w - aw) / 2, r.y + r.h - (r.w >= 80 ? 28 : 20), aPx, kGold);
}

void drawWrappedRegularText(ui::Canvas& canvas, const ui::Font& font, const std::string& text,
                            int x, int y, int maxW, int px, int lineH, int maxLines, ui::Color col) {
    std::vector<std::string> lines;
    std::string current;
    const int spaceW = font.measure(" ", px);
    int currentW = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        while (pos < text.size() && text[pos] == ' ') ++pos;
        if (pos >= text.size()) break;
        size_t next = text.find(' ', pos);
        if (next == std::string::npos) next = text.size();
        const std::string_view word(text.data() + pos, next - pos);
        const int wordW = font.measure(word, px);
        if (!current.empty() && currentW + spaceW + wordW > maxW) {
            lines.push_back(std::move(current));
            current.assign(word.data(), word.size());
            currentW = wordW;
            if (static_cast<int>(lines.size()) >= maxLines - 1) {
                if (next < text.size()) current.append(text.data() + next, text.size() - next);
                break;
            }
        } else {
            if (!current.empty()) {
                current.push_back(' ');
                currentW += spaceW;
            }
            current.append(word.data(), word.size());
            currentW += wordW;
        }
        pos = next;
    }
    if (!current.empty() && static_cast<int>(lines.size()) < maxLines) {
        lines.push_back(std::move(current));
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        font.drawTruncated(canvas, lines[i], x, y + static_cast<int>(i) * lineH, px, maxW, col);
    }
}

} // namespace

void LoftScreen::renderDailyWheelModal(ui::Canvas& canvas, uint64_t nowMs, float nowSec, bool scrimAlreadyApplied) {
    const int cw = canvas.width();
    const int ch = canvas.height();
    const DailyWheelLayout L = computeDailyWheelLayout(cw, ch);
    const auto& art = dailyWheelArt();

    const bool spinning = (dailySpinPhase_ == DailySpinPhase::Requesting ||
                           dailySpinPhase_ == DailySpinPhase::Spinning);
    const bool justRevealed = (dailySpinPhase_ == DailySpinPhase::Revealed && dailySpinResult_.valid);
    const bool hasTodayReward = justRevealed ||
                                (onlineAccount_ && !dailySpinState_.canSpin && dailySpinState_.lastReward.valid);
    const DailySpinReward& activeReward = justRevealed ? dailySpinResult_ : dailySpinState_.lastReward;
    const int highlightSlice = (!spinning && hasTodayReward) ? activeReward.sliceIndex : -1;

    // 1. Keep the live Loft room visible in the background under a soft dark scrim
    if (!scrimAlreadyApplied) {
        canvas.fillRect({0, 0, cw, ch}, ui::rgba(6, 10, 20, 182));
        canvas.gradientV({0, 0, cw, 116}, ui::rgba(5, 9, 20, 224), ui::rgba(5, 9, 20, 0));
    }

    // 2. Clean Top Header Bar (on secondary 1280x960 screen, renderSecondaryTopBar already draws brand + Back + Gold!)
    const bool secScreen = (cw <= 1280);
    const ui::Image* coinIcon = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin22);
    const int streakVal = onlineAccount_ ? dailySpinState_.streak : 0;
    const std::string streakTxt = loftCountText("Sequência: %1 dia", "Sequência: %1 dias", streakVal);
    const int streakW = std::max(190, fonts_.bold.measure(streakTxt, 15) + 44);
    if (!secScreen) {
        online::drawOnlinePlaqueButton(
            canvas, fonts_, L.closeBtn, online::OnlineArtId::PlaqueBackSec,
            loftText("VOLTAR"),
            !spinning && dailySpinFocusBtn_ == 1, kAccentBlue, spinning, 15, nowSec);

        fonts_.bold.draw(canvas, loftText("PSBOX LOFT · CHECK-IN DIÁRIO"), 234, 20, 12, ui::rgba(234, 188, 84));
        fonts_.bold.draw(canvas, loftText("ROLETA DIÁRIA"), 234, 38, 24, ui::rgba(248, 250, 252));

        const int goldRightX = compact43_ ? 1656 : (cw - 32);
        const int globalGoldLeftX = goldRightX - goldHudWidth(cw); // Matches LoftScreen::renderGoldHud single global counter!
        const ui::Rect streakPill{globalGoldLeftX - 18 - streakW, 18, streakW, 40};
        canvas.fillRect(streakPill, streakVal > 0 ? ui::rgba(46, 33, 12, 222) : ui::rgba(14, 20, 36, 214), 20);
        canvas.strokeRect(streakPill, streakVal > 0 ? ui::rgba(234, 188, 84, 195) : ui::rgba(100, 116, 139, 135), 1, 20);
        canvas.fillCircle(static_cast<float>(streakPill.x + 20), static_cast<float>(streakPill.y + 20),
                          5.5f, streakVal > 0 ? kGold : kTextDim);
        fonts_.bold.draw(canvas, streakTxt, streakPill.x + 34,
                         fonts_.bold.centeredY(streakPill.y, streakPill.h, 15), 15,
                         streakVal > 0 ? ui::rgba(253, 241, 200) : kTextSecondary);
    } else {
        fonts_.bold.draw(canvas, loftText("ROLETA DIÁRIA"), 38, 96, 22, ui::rgba(248, 250, 252));
    }

    // 3. Left Stage: Large Physical Prize Wheel floating over the Loft (pre-baked at angle 0 + fast affine rotation!)
    const ui::Image& wheelImg = getCachedDailyWheelBase(L.wheelRadius, highlightSlice);
    canvas.fillCircle(static_cast<float>(L.wheelCx + 4), static_cast<float>(L.wheelCy + 10),
                      static_cast<float>(L.wheelRadius + 24), ui::rgba(0, 0, 0, 155));
    blitRotatedDailyWheel(canvas, wheelImg, L.wheelCx, L.wheelCy, dailyWheelAngleRad_);

    // 16 warm lantern bezel studs
    constexpr float kTwoPi = 6.28318530718f;
    const float studR = static_cast<float>(L.wheelRadius) + 10.5f;
    const int phaseTick = spinning ? static_cast<int>(nowSec * 12.0f) : static_cast<int>(nowSec * 1.8f);
    for (int b = 0; b < 16; ++b) {
        const float a = -1.5707963268f + static_cast<float>(b) * (kTwoPi / 16.0f);
        const float bx = static_cast<float>(L.wheelCx) + std::cos(a) * studR;
        const float by = static_cast<float>(L.wheelCy) + std::sin(a) * studR;
        const bool lit = ((b + phaseTick) & 1) == 0;
        if (lit) {
            canvas.fillCircle(bx, by, 7.2f, ui::rgba(254, 240, 138, 65));
        }
        canvas.fillCircle(bx, by, 4.0f, lit ? ui::rgba(254, 243, 199) : ui::rgba(148, 122, 68, 210));
    }

    // Radial slice badges positioned at exact proportional slice centers (narrow slices pushed slightly outward for clean spacing!)
    for (int i = 0; i < 8; ++i) {
        const auto& s = kDailyWheelSlices[static_cast<size_t>(i)];
        const float iconRadius = static_cast<float>(L.wheelRadius) * (s.sweepDeg <= 32.0f ? 0.70f : 0.62f);
        const float ang = -1.5707963268f + dailyWheelSliceCenterRad(i) + dailyWheelAngleRad_;
        const int ix = static_cast<int>(std::lround(static_cast<float>(L.wheelCx) + std::cos(ang) * iconRadius));
        const int iy = static_cast<int>(std::lround(static_cast<float>(L.wheelCy) + std::sin(ang) * iconRadius));

        if (s.goldAmount > 0) {
            const ui::Rect pill{ix - 44, iy - 19, 88, 38};
            canvas.fillRect({pill.x + 2, pill.y + 3, pill.w, pill.h}, ui::rgba(0, 0, 0, 120), 19);
            canvas.fillRect(pill, ui::rgba(12, 19, 36, 236), 19);
            canvas.strokeRect(pill, ui::rgba(234, 188, 84), 2, 19);
            const std::string lbl = "+" + std::to_string(s.goldAmount);
            if (coinIcon && coinIcon->w > 0 && coinIcon->h > 0) {
                const int tw = fonts_.bold.measure(lbl, 16);
                const int contentW = coinIcon->w + 6 + tw;
                const int startX = pill.x + (pill.w - contentW) / 2;
                canvas.drawImage(*coinIcon, startX, pill.y + (pill.h - coinIcon->h) / 2);
                fonts_.bold.draw(canvas, lbl, startX + coinIcon->w + 6,
                                 fonts_.bold.centeredY(pill.y, pill.h, 16), 16, ui::rgba(253, 241, 200));
            } else {
                const int tw = fonts_.bold.measure(lbl + "G", 16);
                fonts_.bold.draw(canvas, lbl + "G", pill.x + (pill.w - tw) / 2,
                                 fonts_.bold.centeredY(pill.y, pill.h, 16), 16, ui::rgba(253, 241, 200));
            }
        } else if (s.isBooster) {
            if (art.boosterWheel.w > 0 && art.boosterWheel.h > 0) {
                canvas.drawImage(art.boosterWheel, ix - art.boosterWheel.w / 2, iy - art.boosterWheel.h / 2);
            } else {
                drawBoosterPackEmblem(canvas, fonts_, {ix - 20, iy - 28, 40, 56});
            }
        } else if (s.isRareCard) {
            const ui::Rect cardFrame{ix - 23, iy - 31, 46, 62};
            canvas.fillRect({cardFrame.x + 2, cardFrame.y + 3, cardFrame.w, cardFrame.h}, ui::rgba(0, 0, 0, 130), 6);
            canvas.fillRect(cardFrame, ui::rgba(253, 224, 71), 6);
            if (art.rareCardWheel.w > 0 && art.rareCardWheel.h > 0) {
                canvas.drawImage(art.rareCardWheel, ix - art.rareCardWheel.w / 2, iy - art.rareCardWheel.h / 2, 255, 4);
            }
            canvas.strokeRect(cardFrame, ui::rgba(254, 243, 199), 2, 6);
        } else if (const FurnitureSpec* spec = findFurnitureSpec(s.previewItemId)) {
            const ui::Rect badge{ix - 29, iy - 29, 58, 58};
            canvas.fillRect({badge.x + 2, badge.y + 3, badge.w, badge.h}, ui::rgba(0, 0, 0, 115), 14);
            canvas.fillRect(badge, ui::rgba(12, 19, 36, 224), 14);
            canvas.strokeRect(badge, ui::rgba(234, 188, 84, 210), 2, 14);
            LoftRenderer::drawFurnitureThumbnail(canvas, fonts_, {ix - 25, iy - 25, 50, 50}, *spec, nowSec);
        }
    }

    // Center hub medallion
    if (art.hub.w > 0 && art.hub.h > 0) {
        canvas.drawImage(art.hub, L.wheelCx - art.hub.w / 2, L.wheelCy - art.hub.h / 2);
    } else {
        const int hubG = fonts_.bold.measure("G", 22);
        fonts_.bold.draw(canvas, "G", L.wheelCx - hubG / 2, L.wheelCy - 13, 22, kGold);
    }

    // Chunky brass & ruby pointer at 12 o'clock (with subtle tick bounce during spin)
    const int ptrX = L.wheelCx;
    int ptrTickY = 0;
    if (spinning) {
        const float slicePhase = std::fmod(std::abs(dailyWheelAngleRad_), 0.7853981634f) / 0.7853981634f;
        ptrTickY = static_cast<int>(std::lround(std::sin(slicePhase * 3.14159265f) * 5.0f));
    }
    if (art.pointer.w > 0 && art.pointer.h > 0) {
        canvas.drawImage(art.pointer, ptrX - art.pointer.w / 2, L.wheelCy - L.wheelRadius - 42 - ptrTickY);
    }

    // Sculpted Hero Spin CTA below the wheel
    const bool canSpinOnline = onlineAccount_ && !waitingForAccount_ && dailySpinState_.canSpin;
    if (spinning) {
        online::drawOnlinePlaqueButton(
            canvas, fonts_, L.spinBtn, online::OnlineArtId::PlaqueHeroIdle,
            loftText("GIRANDO A ROLETA..."), true, kGold, false, 20, nowSec, true);
    } else if (!onlineAccount_ || waitingForAccount_) {
        online::drawOnlinePlaqueButton(
            canvas, fonts_, L.spinBtn, online::OnlineArtId::PlaqueHeroLocked,
            loftText("CONEXÃO ONLINE NECESSÁRIA"), dailySpinFocusBtn_ == 0, kBorderMuted, true, 18, nowSec);
    } else if (canSpinOnline) {
        online::drawOnlinePlaqueButton(
            canvas, fonts_, L.spinBtn, online::OnlineArtId::PlaqueHeroIdle,
            loftText("GIRAR ROLETA GRÁTIS"),
            dailySpinFocusBtn_ == 0, kGold, false, 21, nowSec, true);
    } else {
        const std::string nextTxt = loftFormatText(
            "Próximo giro em %1", formatCountdownHms(liveDailySpinResetSec(nowMs)));
        online::drawOnlinePlaqueButton(
            canvas, fonts_, L.spinBtn, online::OnlineArtId::PlaqueHeroLocked,
            nextTxt, dailySpinFocusBtn_ == 0, kEmerald, false, 19, nowSec);
    }

    // Subtle reset note / error message under hero button
    const std::string footerNote = !dailySpinErrorMsg_.empty()
                                       ? dailySpinErrorMsg_
                                       : std::string(loftText("Renova às 21h (Brasília) • 00h UTC"));
    const ui::Color footerCol = !dailySpinErrorMsg_.empty() ? ui::rgba(252, 165, 165) : ui::rgba(194, 206, 224);
    const int fnW = std::min(680, fonts_.semibold.measure(footerNote, 15));
    fonts_.semibold.drawTruncated(canvas, footerNote,
                                  L.wheelCx - fnW / 2,
                                  L.spinBtn.y + L.spinBtn.h + 14, 15, 680, footerCol);

    // 4. Right Column: Clean Translucent Glass Panel over the Loft (no cropped ornate frame!)
    canvas.fillRect({L.rightPanel.x + 6, L.rightPanel.y + 10, L.rightPanel.w, L.rightPanel.h},
                    ui::rgba(0, 0, 0, 125), 20);
    canvas.fillRect(L.rightPanel, ui::rgba(11, 18, 34, 232), 20);
    canvas.strokeRect(L.rightPanel, ui::rgba(216, 173, 78, 125), 1, 20);

    if (secScreen) {
        const ui::Rect streakPill{L.rightPanel.x + L.rightPanel.w - 20 - streakW, L.rightPanel.y + 12, streakW, 38};
        canvas.fillRect(streakPill, streakVal > 0 ? ui::rgba(46, 33, 12, 236) : ui::rgba(18, 26, 46, 236), 19);
        canvas.strokeRect(streakPill, streakVal > 0 ? ui::rgba(234, 188, 84, 220) : ui::rgba(100, 116, 139, 155), 1, 19);
        canvas.fillCircle(static_cast<float>(streakPill.x + 20), static_cast<float>(streakPill.y + 19),
                          5.0f, streakVal > 0 ? kGold : kTextDim);
        fonts_.bold.draw(canvas, streakTxt, streakPill.x + 34,
                         fonts_.bold.centeredY(streakPill.y, streakPill.h, 14), 14,
                         streakVal > 0 ? ui::rgba(253, 241, 200) : kTextSecondary);
    }

    // Top of Right Panel: Reward Reveal Banner OR Ready/Offline Card
    const ui::Rect banner = L.bannerBox;
    if (!onlineAccount_ || waitingForAccount_) {
        canvas.fillRect(banner, ui::rgba(24, 32, 52, 220), 14);
        canvas.strokeRect(banner, ui::rgba(248, 113, 113, 150), 1, 14);
        fonts_.bold.drawTruncated(canvas, loftText("Conexão online necessária"),
                                  banner.x + 24, banner.y + 28, 22, banner.w - 48, ui::rgba(252, 165, 165));
        drawWrappedRegularText(
            canvas, fonts_.regular,
            loftText("Conecte-se online ao Loft para girar a Roleta Diária."),
            banner.x + 24, banner.y + 68, banner.w - 48, 16, 24, 3, kTextSecondary);
    } else if (hasTodayReward && !spinning) {
        canvas.fillRect(banner, justRevealed ? ui::rgba(52, 37, 12, 232) : ui::rgba(12, 34, 34, 220), 14);
        canvas.strokeRect(banner, justRevealed ? ui::rgba(253, 224, 71) : kEmerald, 2, 14);

        const ui::Rect iconBox{banner.x + 20, banner.y + (banner.h - 124) / 2, 124, 124};
        canvas.fillRect(iconBox, ui::rgba(10, 16, 30, 210), 14);
        canvas.strokeRect(iconBox, ui::rgba(234, 188, 84, 170), 1, 14);
        if (activeReward.kind == "gold") {
            if (art.goldBanner.w > 0 && art.goldBanner.h > 0) {
                canvas.drawImage(art.goldBanner,
                                 iconBox.x + (iconBox.w - art.goldBanner.w) / 2,
                                 iconBox.y + 18);
                const std::string amt = "+" + std::to_string(activeReward.amount);
                const int aw = fonts_.bold.measure(amt, 20);
                fonts_.bold.draw(canvas, amt, iconBox.x + (iconBox.w - aw) / 2, iconBox.y + 84, 20, kGold);
            } else {
                drawGoldTreasureEmblem(canvas, fonts_, iconBox, activeReward.amount);
            }
        } else if (activeReward.kind == "booster") {
            if (art.boosterBanner.w > 0 && art.boosterBanner.h > 0) {
                canvas.drawImage(art.boosterBanner,
                                 iconBox.x + (iconBox.w - art.boosterBanner.w) / 2,
                                 iconBox.y + (iconBox.h - art.boosterBanner.h) / 2);
            } else {
                drawBoosterPackEmblem(canvas, fonts_, {iconBox.x + 24, iconBox.y + 12, 76, 100});
            }
        } else if (activeReward.kind == "card") {
            if (art.rareCardBanner.w > 0 && art.rareCardBanner.h > 0) {
                canvas.drawImage(art.rareCardBanner,
                                 iconBox.x + (iconBox.w - art.rareCardBanner.w) / 2,
                                 iconBox.y + (iconBox.h - art.rareCardBanner.h) / 2, 255, 6);
            }
        } else if (const FurnitureSpec* spec = findFurnitureSpec(activeReward.rewardId)) {
            LoftRenderer::drawFurnitureThumbnail(canvas, fonts_,
                                                 {iconBox.x + 10, iconBox.y + 10, iconBox.w - 20, iconBox.h - 20},
                                                 *spec, nowSec);
        }

        const int tx = iconBox.x + iconBox.w + 22;
        const int twMax = banner.x + banner.w - 22 - tx;
        const char* eyebrow = justRevealed ? "PRÊMIO CONQUISTADO!" : "PRÊMIO DE HOJE";
        fonts_.bold.drawTruncated(canvas, loftText(eyebrow), tx, banner.y + 24, 14, twMax,
                                  justRevealed ? ui::rgba(253, 224, 71) : kEmerald);

        const std::string prizeTitle = describeDailySpinRewardTitle(activeReward);
        fonts_.bold.drawTruncated(canvas, prizeTitle, tx, banner.y + 48, 25, twMax, kTextPrimary);

        std::string desc;
        if (activeReward.kind == "gold") {
            desc = loftText("Creditado instantaneamente na sua carteira do Loft.");
        } else if (activeReward.kind == "booster") {
            desc = loftText("Pacote enviado ao seu Inventário! Use-o no Inventário para abrir.");
        } else if (activeReward.kind == "card") {
            desc = loftText("Carta Full-Art exclusiva adicionada à sua coleção de PSBox TCG!");
        } else {
            desc = loftText("Adicionado ao seu Inventário do Loft (+1 unidade).");
        }
        drawWrappedRegularText(canvas, fonts_.regular, desc, tx, banner.y + 88, twMax, 15, 22, 2, kTextSecondary);
    } else {
        canvas.fillRect(banner, ui::rgba(14, 28, 44, 224), 14);
        canvas.strokeRect(banner, ui::rgba(216, 173, 78, 155), 1, 14);
        fonts_.bold.drawTruncated(canvas, loftText("CHECK-IN DIÁRIO DISPONÍVEL"),
                                  banner.x + 24, banner.y + 24, 13, banner.w - 48, ui::rgba(234, 188, 84));
        fonts_.bold.drawTruncated(canvas, loftText("Sua tentativa grátis de hoje está pronta!"),
                                  banner.x + 24, banner.y + 50, 22, banner.w - 48, kTextPrimary);
        drawWrappedRegularText(
            canvas, fonts_.regular,
            loftText("Concorra a até 75 Gold, pacotes S01 de PSBox TCG, mesas de jogos e à carta exclusiva Espada Vorpal #080 FA!"),
            banner.x + 24, banner.y + 88, banner.w - 48, 15, 22, 2, kTextSecondary);
        if (dailySpinState_.lastReward.valid) {
            const std::string lastStr = loftFormatText(
                "Último prêmio: %1", describeDailySpinRewardTitle(dailySpinState_.lastReward));
            fonts_.semibold.drawTruncated(canvas, lastStr, banner.x + 24, banner.y + 144,
                                          14, banner.w - 48, ui::rgba(253, 241, 200));
        }
    }

    // Bottom of Right Panel: Clean, Vertically-Balanced 2x4 Prizes & Probabilities Grid
    const int legendTitleY = L.bannerBox.y + L.bannerBox.h + 22;
    fonts_.bold.draw(canvas, loftText("PRÊMIOS DA ROLETA"),
                     L.bannerBox.x, legendTitleY, 15, ui::rgba(234, 188, 84));
    const std::string countLbl = loftText("8 fatias");
    const int cntW = fonts_.semibold.measure(countLbl, 13);
    fonts_.semibold.draw(canvas, countLbl, L.bannerBox.x + L.bannerBox.w - cntW,
                         legendTitleY + 1, 13, ui::rgba(176, 190, 212));

    for (int i = 0; i < 8; ++i) {
        const auto& s = kDailyWheelSlices[static_cast<size_t>(i)];
        const ui::Rect cell = L.legendCells[static_cast<size_t>(i)];
        const bool won = (highlightSlice == i);

        canvas.fillRect(cell, won ? ui::rgba(234, 188, 84, 42) : ui::rgba(16, 24, 44, 214), 12);
        canvas.strokeRect(cell, won ? ui::rgba(253, 224, 71) : ui::rgba(71, 85, 105, 115), won ? 2 : 1, 12);

        // Left standardized icon box (60x60 centered vertically)
        const ui::Rect miniBox{cell.x + 14, cell.y + (cell.h - 60) / 2, 60, 60};
        canvas.fillRect(miniBox, ui::rgba(9, 15, 28, 215), 12);
        canvas.strokeRect(miniBox, ui::withAlpha(s.accent, 130), 1, 12);
        if (s.goldAmount > 0) {
            if (art.goldCell.w > 0 && art.goldCell.h > 0) {
                canvas.drawImage(art.goldCell,
                                 miniBox.x + (miniBox.w - art.goldCell.w) / 2,
                                 miniBox.y + (miniBox.h - art.goldCell.h) / 2);
            } else {
                drawGoldTreasureEmblem(canvas, fonts_, miniBox, s.goldAmount);
            }
        } else if (s.isBooster) {
            if (art.boosterCell.w > 0 && art.boosterCell.h > 0) {
                canvas.drawImage(art.boosterCell,
                                 miniBox.x + (miniBox.w - art.boosterCell.w) / 2,
                                 miniBox.y + (miniBox.h - art.boosterCell.h) / 2);
            } else {
                drawBoosterPackEmblem(canvas, fonts_, {miniBox.x + 12, miniBox.y + 8, 36, 44});
            }
        } else if (s.isRareCard) {
            if (art.rareCardCell.w > 0 && art.rareCardCell.h > 0) {
                canvas.drawImage(art.rareCardCell,
                                 miniBox.x + (miniBox.w - art.rareCardCell.w) / 2,
                                 miniBox.y + (miniBox.h - art.rareCardCell.h) / 2, 255, 4);
            }
        } else if (const FurnitureSpec* spec = findFurnitureSpec(s.previewItemId)) {
            LoftRenderer::drawFurnitureThumbnail(
                canvas, fonts_, {miniBox.x + 6, miniBox.y + 6, 48, 48}, *spec, nowSec);
        }

        // Right odds pill (vertically centered in the cell!)
        const std::string oddsStr = s.oddsLabel;
        const int oddsW = fonts_.bold.measure(oddsStr, 13) + 18;
        const ui::Rect oddsPill{cell.x + cell.w - oddsW - 14, cell.y + (cell.h - 28) / 2, oddsW, 28};
        canvas.fillRect(oddsPill, ui::withAlpha(s.accent, 30), 14);
        canvas.strokeRect(oddsPill, ui::withAlpha(s.accent, 165), 1, 14);
        fonts_.bold.draw(canvas, oddsStr, oddsPill.x + 9,
                         fonts_.bold.centeredY(oddsPill.y, oddsPill.h, 13), 13, s.accent);

        // Center 2-line title + subtitle block (tightly paired and vertically centered!)
        const int textX = miniBox.x + miniBox.w + 14;
        const int textMaxW = std::max(72, oddsPill.x - textX - 12);
        const int blockTopY = cell.y + (cell.h - 42) / 2;
        const std::string sliceTitle = s.goldAmount > 0 ? std::string(s.title) : std::string(loftText(s.title));
        fonts_.bold.drawTruncated(canvas, sliceTitle, textX, blockTopY, 17, textMaxW,
                                  won ? ui::rgba(253, 241, 200) : kTextPrimary);
        fonts_.regular.drawTruncated(canvas, loftText(s.subtitle), textX, blockTopY + 23,
                                     13, textMaxW, ui::rgba(176, 190, 212));
    }
}

bool LoftScreen::wantsSecondaryScreen() const {
    return dualScreen_ && !wantsSmartGlassWebView_ && mode_ != Mode::ArcadeGame;
}

void LoftScreen::releaseCachesForStreaming() {
    LoftRenderer::releaseCaches();
    {
        auto& art = dailyWheelArtCache();
        art = DailyWheelArtCache{};
    }
    {
        auto& base = dailyWheelBaseCache();
        base = DailyWheelBaseCache{};
    }
    {
        auto& bg = dailyWheelBackdropCache();
        bg.px.clear();
        bg.px.shrink_to_fit();
        bg.valid = false;
    }
    {
        auto& unoBg = unoBackdropCache();
        unoBg.img = ui::Image{};
        unoBg.cachedDual = false;
    }
    dynamic_media::releaseCaches();
    arcade::releaseCaches();
    tcgUi_.releaseCaches();
    pokerUi().releaseCaches();
    kartUi_.releaseCaches();
    online::releaseOnlineUiArtCaches();
}

const char* LoftScreen::debugModeName() const {
    switch (mode_) {
        case Mode::Explore: return loftGuestMap_ ? "GuestExplore" : "Explore";
        case Mode::StartMenu: return "StartMenu";
        case Mode::Inventory: return "Inventory";
        case Mode::Design: return "Design";
        case Mode::Shop: return "Shop";
        case Mode::ShopPreview: return "ShopPreview";
        case Mode::AvatarEditor: return "AvatarEditor";
        case Mode::Cart: return "Cart";
        case Mode::TrophyWall: return "TrophyWall";
        case Mode::UnoGame: return "UNO";
        case Mode::RackTv: return "RackTv";
        case Mode::MiniConsoleMenu: return "MiniConsole";
        case Mode::PokerGame: return "Poker";
        case Mode::ArcadeGame: return "Arcade";
        case Mode::Multiplayer: return "Multiplayer";
        case Mode::Settings: return "Settings";
        case Mode::Faq: return "Faq";
        case Mode::Feedback: return "Feedback";
        case Mode::DailyWheel: return "DailyWheel";
        case Mode::KartGame:
            switch (kartUi_.screen()) {
                case kart::KartScreen::MainMenu: return kartUi_.isGarageOpen() ? "Kart:Garage" : "Kart:Menu";
                case kart::KartScreen::RoomLobby: return "Kart:RoomLobby";
                case kart::KartScreen::OnlineLobby: return "Kart:OnlineLobby";
                case kart::KartScreen::Racing: return "Kart:Racing";
                case kart::KartScreen::RaceStandings: return "Kart:Standings";
                case kart::KartScreen::Podium: return "Kart:Podium";
            }
            return "Kart";
        case Mode::TcgGame:
            switch (tcgUi_.screen()) {
                case tcg::TcgScreen::MainMenu: return "TCG:Menu";
                case tcg::TcgScreen::AiTierSelect: return "TCG:AiTier";
                case tcg::TcgScreen::OpponentSelect: return "TCG:Opponent";
                case tcg::TcgScreen::OnlineLobby: return "TCG:Online";
                case tcg::TcgScreen::BoosterShop: return "TCG:BoosterShop";
                case tcg::TcgScreen::DeckBuilder: return "TCG:DeckBuilder";
                case tcg::TcgScreen::Album: return "TCG:Album";
                case tcg::TcgScreen::DuelArena: return "TCG:Duel";
                case tcg::TcgScreen::TutorialSelect: return "TCG:Tutorial";
            }
            return "TCG";
    }
    return "Loft";
}

uint32_t LoftScreen::recommendedFrameIntervalMs() const {
    auto compute = [&]() -> uint32_t {
        if (guestEntryFadeAt_ || guestExitFadeAt_ ||
            (roomTvFocused_ ? roomTvZoomProgress_ < 1.0f : roomTvZoomProgress_ > 0.0f)) {
            return 16;
        }
        if (mode_ == Mode::KartGame) {
            const auto ks = kartUi_.screen();
            return ((ks == kart::KartScreen::MainMenu || ks == kart::KartScreen::RoomLobby ||
                     ks == kart::KartScreen::OnlineLobby) && !kartUi_.isGarageOpen()) ? 33 : 16;
        }
        if (mode_ == Mode::ArcadeGame || gifts_.isAnimating()) return 16; // 60 FPS for arcade & gift unboxing
        if (mode_ == Mode::DailyWheel &&
            (dailySpinPhase_ == DailySpinPhase::Requesting || dailySpinPhase_ == DailySpinPhase::Spinning)) {
            return 16; // Smooth 60 FPS wheel spin
        }
        if (mode_ == Mode::TcgGame && tcgUi_.isBoosterEffectActive()) {
            return 16; // Smooth 60 FPS booster flip, drag, fling & rarity particles
        }
        if (mode_ == Mode::TcgGame && tcgUi_.supportQrOpen()) {
            return 100; // Smooth pulsing status badge & timely 4s payment confirmation poll
        }
        if (mode_ == Mode::UnoGame || mode_ == Mode::PokerGame ||
            (mode_ == Mode::TcgGame && !tcgUi_.isSupportOnly())) {
            return 33; // 30 FPS smooth card animations
        }
        if (loftGuestMap_ && mode_ == Mode::Explore) {
            return (loftGuestAvatar_.isMoving() || loftGuestAvatar_.heldConsumable().active() ||
                    !loftGuestTvFrame_.px.empty() || !visiblePeers().empty()) ? 33 : 66;
        }
        // Static modal menus (StartMenu, Shop, Settings, AvatarEditor, Cart, Multiplayer, Feedback, etc.)
        // redraw immediately on any input via AppUi::dirty_, so a 4 FPS ambient tick saves massive CPU/battery
        // on both single-screen and dual-screen devices.
        if (mode_ != Mode::Explore && mode_ != Mode::Inventory) {
            return 250;
        }
        if (avatar_.isMoving() || carryingActive_ || !toastText_.empty() ||
            avatar_.heldConsumable().active() ||
            !pendingGoldCredits_.empty() || !visiblePeers().empty()) {
            return 33; // 30 FPS smooth walking, placement & live peers
        }
        if (gifts_.pendingCount() > 0) {
            return compact43_ ? 200 : 166; // Smooth doorstep gift bob (~5-6 FPS)
        }
        if (showsHomeOnTv()) {
            return compact43_ ? 125 : 100; // 8-10 FPS ambient TV glow
        }
        return 333; // 3 FPS when completely static idle -> minimal CPU/GPU usage
    };
    const uint32_t interval = compute();
#if defined(__SWITCH__)
    if (platform::isHandheld() && interval < 33u) return 33u;
#endif
    return interval;
}

bool LoftScreen::needsSecondaryRedraw(uint64_t nowMs) const {
    if (!wantsSecondaryScreen()) return false;
    if (secondaryDirty_ || lastSecondaryRenderMs_ == 0) return true;
    const uint64_t elapsed = (nowMs >= lastSecondaryRenderMs_) ? (nowMs - lastSecondaryRenderMs_) : 0;
    if (mode_ == Mode::KartGame) {
        return elapsed >= 33; // ~30 FPS live minimap, standings, and race timer
    }
    if (mode_ == Mode::UnoGame) {
        return (unoAnim_.phase != UnoAnimPhase::Idle || uno().currentPlayer() != unoLocalSeat()) ? (elapsed >= 66) : (elapsed >= 400);
    }
    if (mode_ == Mode::PokerGame) {
        return (!pokerUi().engine().isWaitingForHuman() && !pokerUi().engine().isHandOver()) ? (elapsed >= 80) : (elapsed >= 400);
    }
    if (mode_ == Mode::TcgGame && !tcgUi_.isSupportOnly()) {
        return tcgUi_.hasActiveDuelAnimations() ? (elapsed >= 66) : (elapsed >= 250);
    }
    const bool animating =
        (mode_ == Mode::DailyWheel &&
         (dailySpinPhase_ == DailySpinPhase::Spinning || dailySpinPhase_ == DailySpinPhase::Requesting)) ||
        !pendingGoldCredits_.empty() ||
        (mode_ == Mode::ShopPreview) ||
        (mode_ == Mode::AvatarEditor);
    if (animating) return elapsed >= 66; // ~15 FPS only while actively animating
    if (mode_ == Mode::DailyWheel || mode_ == Mode::Explore || mode_ == Mode::StartMenu) {
        return elapsed >= 1000; // 1 Hz for Daily Wheel countdown timer
    }
    return false;
}

void LoftScreen::renderSecondaryTopBar(ui::Canvas& canvas, uint64_t nowMs) {
    constexpr int kSecBarH = 72;
    const int cw = canvas.width();
    canvas.fillRect({0, 0, cw, kSecBarH}, kMenuHeader);
    canvas.fillRect({0, kSecBarH - 1, cw, 1}, kBorderMuted);

    int x = 20;
    const bool inSubScreen = confirmExitOpen_ || (mode_ != Mode::Explore && mode_ != Mode::StartMenu);
    if (inSubScreen) {
        ui::Rect backBtn{x, 13, 146, 46};
        canvas.fillRect(backBtn, kPanelSubBg, 12);
        canvas.strokeRect(backBtn, kBorderMuted, 1, 12);
        const std::string lbl = loftText("Voltar");
        const int lw = fonts_.bold.measure(lbl, 18);
        fonts_.bold.draw(canvas, lbl, backBtn.x + (backBtn.w - lw) / 2,
                         fonts_.bold.centeredY(backBtn.y, backBtn.h, 18), 18, kTextPrimary);
        x += backBtn.w + 18;
    }

    // Real official PSBox brand mark + PSBox Loft title + Gamertag pill (moved from top screen!)
    ui::drawBrandMark(canvas, static_cast<float>(x) + 16.0f, static_cast<float>(kSecBarH) * 0.5f, 16.0f);
    x += 44;

    const std::string title = loftText("PSBox Loft");
    const int titleW = fonts_.bold.measure(title, 26);
    fonts_.bold.draw(canvas, title, x, fonts_.bold.centeredY(0, kSecBarH, 26), 26, kTextPrimary);
    x += titleW + 16;

    const int secFaqW = 94;
    drawLoftHeaderIdentity(canvas, x, kSecBarH, cw - goldHudWidth(cw) - 38 - secFaqW - 14);

    // Single shared PSBox Gold header counter (DS displays it on the secondary screen)
    renderGoldHud(canvas, nowMs, GoldHud::Loft);

    // Persistent "FAQ" pill button on DS secondary header (left of PSBox Gold)
    {
        const int goldLeft = (goldCounterRect_.w > 0) ? goldCounterRect_.x : (cw - goldHudWidth(cw) - 20);
        const int btnH = 40;
        const int btnY = (kSecBarH - btnH) / 2;
        faqSecHeaderBtnRect_ = {goldLeft - 12 - secFaqW, btnY, secFaqW, btnH};
        const bool active = (mode_ == Mode::Faq);
        canvas.fillRect(faqSecHeaderBtnRect_, active ? ui::rgba(56, 189, 248, 70) : ui::rgba(30, 41, 59, 228), 20);
        canvas.strokeRect(faqSecHeaderBtnRect_, active ? kAccentBlue : ui::rgba(148, 163, 184, 155), 1, 20);
        const std::string faqLbl = "FAQ";
        const int flw = fonts_.bold.measure(faqLbl, 17);
        fonts_.bold.draw(canvas, faqLbl, faqSecHeaderBtnRect_.x + (faqSecHeaderBtnRect_.w - flw) / 2,
                         fonts_.bold.centeredY(faqSecHeaderBtnRect_.y, faqSecHeaderBtnRect_.h, 17), 17,
                         active ? kTextPrimary : ui::rgba(226, 232, 240));
    }
}

namespace {
ui::Rect secondaryHubTileRect(int cw, int ch, int idx, int topOffset = 0) {
    constexpr int padX = 24;
    const int topY = 88 + topOffset;
    constexpr int padBot = 80;
    constexpr int gap = 18;
    const int col = idx % 3;
    const int row = idx / 3;
    const int tileW = (cw - padX * 2 - gap * 2) / 3;
    const int tileH = (ch - topY - padBot - gap * 2) / 3;
    return {padX + col * (tileW + gap), topY + row * (tileH + gap), tileW, tileH};
}
ui::Rect secondaryHubExitRect(int cw, int ch) {
    return {24, ch - 62, cw - 48, 42};
}
} // namespace

void LoftScreen::renderSecondaryHub(ui::Canvas& canvas, uint64_t nowMs) {
    const int cw = canvas.width();
    const int ch = canvas.height();
    struct HubTileDef {
        const char* sub;
        ui::Color accent;
    };
    const std::array<HubTileDef, LoftExit> kTiles = {{
        {"Seus móveis",           ui::rgba(16, 185, 129)},
        {"Piso, parede e janela", ui::rgba(56, 189, 248)},
        {"Comprar móveis",        ui::rgba(249, 115, 22)},
        {"Estilo e cores",        ui::rgba(168, 85, 247)},
        {"",                     ui::rgba(52, 211, 153)},
        {"Prêmio diário",         ui::rgba(250, 204, 21)},
        {"PSBox Gold",            ui::rgba(244, 114, 182)},
        {"Sugestões e bugs",       ui::rgba(45, 212, 191)},
        {"Luz e conta",           ui::rgba(148, 163, 184)},
    }};

    // Cache the player's live Avatar portrait for tile #3 (Edit Avatar)
    static AvatarConfig sHubAvatarCfg{};
    static ui::Image sHubAvatarImg{};
    static bool sHubAvatarReady = false;
    const auto& curAv = map_.avatarConfig();
    if (!sHubAvatarReady ||
        sHubAvatarCfg.skinColor != curAv.skinColor ||
        sHubAvatarCfg.hairStyle != curAv.hairStyle ||
        sHubAvatarCfg.hairColor != curAv.hairColor ||
        sHubAvatarCfg.eyeStyle != curAv.eyeStyle ||
        sHubAvatarCfg.eyeColor != curAv.eyeColor ||
        sHubAvatarCfg.mouthStyle != curAv.mouthStyle ||
        sHubAvatarCfg.outfitStyle != curAv.outfitStyle ||
        sHubAvatarCfg.outfitColor != curAv.outfitColor) {
        sHubAvatarCfg = curAv;
        sHubAvatarImg = LoftRenderer::renderAvatarSprite(sHubAvatarCfg, Facing::Down, 64);
        sHubAvatarReady = true;
    }

    auto drawHubIcon = [&](int idx, const ui::Rect& ib, ui::Color accent) {
        const float cx = ib.x + ib.w * 0.5f;
        const float cy = ib.y + ib.h * 0.5f;
        canvas.fillRect(ib, kMenuBackground, 18);
        canvas.strokeRect(ib, ui::withAlpha(accent, 185), 2, 18);

        switch (idx) {
            case 0: { // Inventory: Cozy wooden storage chest
                const ui::Rect body{ib.x + 14, ib.y + 32, ib.w - 28, ib.h - 46};
                const ui::Rect lid{ib.x + 12, ib.y + 18, ib.w - 24, 18};
                canvas.fillRect(body, ui::rgba(146, 92, 46), 6);
                canvas.fillRect(lid, ui::rgba(180, 118, 62), 6);
                canvas.fillRect({ib.x + 12, ib.y + 32, ib.w - 24, 5}, accent, 2);
                canvas.fillRect({static_cast<int>(cx) - 7, ib.y + 29, 14, 14}, kGold, 3);
                break;
            }
            case 1: { // Room Design: Paint roller
                canvas.fillRect({ib.x + 16, ib.y + 18, ib.w - 36, 20}, accent, 6);
                canvas.fillRect({ib.x + 20, ib.y + 22, ib.w - 44, 6}, ui::rgba(224, 242, 254), 3);
                canvas.line(ib.x + ib.w - 20.0f, ib.y + 28.0f, ib.x + ib.w - 14.0f, ib.y + 28.0f, 4.0f, ui::rgba(203, 213, 225));
                canvas.line(ib.x + ib.w - 14.0f, ib.y + 28.0f, ib.x + ib.w - 14.0f, cy + 8.0f, 4.0f, ui::rgba(203, 213, 225));
                canvas.line(ib.x + ib.w - 14.0f, cy + 8.0f, cx, cy + 8.0f, 4.0f, ui::rgba(203, 213, 225));
                canvas.fillRect({static_cast<int>(cx) - 6, static_cast<int>(cy) + 8, 12, 26}, ui::rgba(245, 158, 11), 5);
                break;
            }
            case 2: { // Loft Shop: Storefront awning + bag
                for (int s = 0; s < 4; ++s) {
                    const int sw = (ib.w - 24) / 4;
                    canvas.fillRect({ib.x + 12 + s * sw, ib.y + 16, sw, 18},
                                    (s % 2 == 0) ? accent : ui::rgba(255, 247, 237), 3);
                }
                canvas.fillRect({ib.x + 16, ib.y + 34, ib.w - 32, ib.h - 48}, ui::rgba(254, 215, 170), 5);
                canvas.fillRect({ib.x + 24, ib.y + 42, ib.w - 48, 22}, ui::rgba(30, 41, 59), 4);
                break;
            }
            case 3: { // Edit Avatar: Live real Avatar Portrait!
                if (sHubAvatarImg.w > 0) {
                    LoftRenderer::drawScaledSubImage(canvas, sHubAvatarImg, {12, 4, 40, 40},
                                                     {ib.x + 6, ib.y + 6, ib.w - 12, ib.h - 12}, 255);
                }
                break;
            }
            case LoftDailyWheel: { // Daily Wheel: Colorful fortune wheel + pointer
                canvas.fillCircle(cx, cy + 2.0f, 26.0f, ui::rgba(250, 204, 21));
                canvas.fillCircle(cx, cy + 2.0f, 22.0f, ui::rgba(239, 68, 68));
                canvas.fillCircle(cx, cy + 2.0f, 16.0f, ui::rgba(56, 189, 248));
                canvas.fillCircle(cx, cy + 2.0f, 10.0f, ui::rgba(16, 185, 129));
                canvas.fillCircle(cx, cy + 2.0f, 5.0f, ui::rgba(255, 255, 255));
                canvas.line(cx - 22.0f, cy + 2.0f, cx + 22.0f, cy + 2.0f, 2.0f, ui::rgba(255, 255, 255, 160));
                canvas.line(cx, cy - 20.0f, cx, cy + 24.0f, 2.0f, ui::rgba(255, 255, 255, 160));
                canvas.fillCircle(cx, ib.y + 13.0f, 6.0f, kGold);
                break;
            }
            case LoftSettings: { // Settings: Mechanical gear cog
                for (int t = 0; t < 8; ++t) {
                    const float ang = static_cast<float>(t) * 0.785398f;
                    canvas.line(cx + std::cos(ang) * 14.0f, cy + std::sin(ang) * 14.0f,
                                cx + std::cos(ang) * 24.0f, cy + std::sin(ang) * 24.0f, 7.0f, accent);
                }
                canvas.fillCircle(cx, cy, 17.0f, accent);
                canvas.fillCircle(cx, cy, 8.0f, ui::rgba(12, 18, 30));
                break;
            }
            case LoftFeedback: { // Send Feedback: Speech bubble
                canvas.fillRect({ib.x + 14, ib.y + 18, ib.w - 28, ib.h - 42}, accent, 12);
                canvas.fillCircle(ib.x + 26.0f, ib.y + ib.h - 22.0f, 7.0f, accent);
                canvas.fillRect({ib.x + 24, ib.y + 29, ib.w - 48, 4}, ui::rgba(10, 26, 30), 2);
                canvas.fillRect({ib.x + 24, ib.y + 39, ib.w - 60, 4}, ui::rgba(10, 26, 30), 2);
                break;
            }
            case LoftSupport: { // Support the Project: Crisp symmetrical pixel-art Heart + Sparkle
                static constexpr const char* kHeart[10] = {
                    "..OOO.OOO..",
                    ".OHHHMHHMO.",
                    "OHWHMMMMMMO",
                    "OHWMMMMMMDO",
                    "OHMMMMMMMMO",
                    ".OMMMMMMMO.",
                    "..OMMMMMO..",
                    "...OMMMO...",
                    "....OMO....",
                    ".....O.....",
                };
                const int px = 4;
                const int hx = static_cast<int>(cx) - (11 * px) / 2;
                const int hy = static_cast<int>(cy) - (10 * px) / 2 + 2;
                const ui::Color cOut  = ui::rgba(136, 19, 55);   // deep ruby outline
                const ui::Color cMain = ui::rgba(244, 63, 94);   // vibrant rose-red
                const ui::Color cHi   = ui::rgba(253, 164, 175); // soft pink highlight
                const ui::Color cWht  = ui::rgba(255, 241, 242); // glossy white gleam
                const ui::Color cShd  = ui::rgba(190, 18, 60);   // lower-right shading
                for (int r = 0; r < 10; ++r) {
                    for (int c = 0; c < 11; ++c) {
                        const char ch = kHeart[r][c];
                        if (ch == '.') continue;
                        ui::Color col = cMain;
                        if (ch == 'O') col = cOut;
                        else if (ch == 'H') col = cHi;
                        else if (ch == 'W') col = cWht;
                        else if (ch == 'D') col = cShd;
                        canvas.fillRect({hx + c * px, hy + r * px, px, px}, col);
                    }
                }
                // Crisp 4-point golden sparkle at top-right
                const int sx = ib.x + ib.w - 18;
                const int sy = ib.y + 18;
                canvas.fillRect({sx - 2, sy - 8, 4, 16}, kGold, 1);
                canvas.fillRect({sx - 8, sy - 2, 16, 4}, kGold, 1);
                canvas.fillRect({sx - 2, sy - 2, 4, 4}, ui::rgba(255, 255, 240));
                break;
            }
            case LoftMultiplayer: {
                canvas.fillCircle(cx - 12.0f, cy - 10.0f, 9.0f, accent);
                canvas.fillCircle(cx + 12.0f, cy - 10.0f, 9.0f, accent);
                canvas.fillRect({ib.x + 14, ib.y + 44, 25, 19}, accent, 8);
                canvas.fillRect({ib.x + 43, ib.y + 44, 25, 19}, accent, 8);
                break;
            }
        }
    };

    const bool showFocus = (mode_ == Mode::StartMenu);
    const int invCount = static_cast<int>(collectInventoryItems(map_).size());
    const int hubTopOffset = pokerObjects_.seatedAtPokerTable(*this) ? 70 : 0;

    for (int i = 0; i < LoftExit; ++i) {
        const ui::Rect r = secondaryHubTileRect(cw, ch, i, hubTopOffset);
        const auto& def = kTiles[static_cast<size_t>(i)];
        const bool sel = showFocus && (startMenuIdx_ == i);
        const bool wheelReady = i == LoftDailyWheel && onlineAccount_ &&
                                !waitingForAccount_ && dailySpinState_.canSpin;

        canvas.fillRect({r.x + 2, r.y + 6, r.w, r.h}, ui::rgba(0, 0, 0, 125), 22);
        const ui::Color border = sel ? kBorderFocus : (wheelReady ? kGold : kBorderMuted);
        canvas.fillRect(r, sel ? kRowFocusBg : kPanelBg, 22);
        canvas.strokeRect(r, border, (sel || wheelReady) ? 3 : 2, 22);

        // Large centered Icon Badge on top half of tile
        constexpr int kIconSz = 82;
        const int contentY = r.y + std::max(10, (r.h - 142) / 2);
        const ui::Rect iconBox{r.x + (r.w - kIconSz) / 2, contentY, kIconSz, kIconSz};
        drawHubIcon(i, iconBox, def.accent);

        // Centered Title & Subtitle below icon
        const std::string title = loftText(kLoftMenuLabels[static_cast<size_t>(i)]);
        const int tw = fonts_.bold.measure(title, 25);
        fonts_.bold.drawTruncated(canvas, title, r.x + std::max(16, (r.w - tw) / 2), contentY + kIconSz + 12, 25, r.w - 32,
                                  kTextPrimary);

        std::string sub = loftText(def.sub);
        if (i == 0 && invCount > 0) {
            sub = loftCountText("%1 item", "%1 itens", invCount);
        } else if (i == LoftDailyWheel && onlineAccount_ && !waitingForAccount_) {
            if (dailySpinState_.canSpin) {
                sub = loftText("GRÁTIS");
            } else {
                const int rem = liveDailySpinResetSec(nowMs);
                if (rem > 0) sub = formatCountdownCompact(rem);
            }
        }
        if (!sub.empty()) {
            const int sw = fonts_.semibold.measure(sub, 17);
            fonts_.semibold.drawTruncated(canvas, sub, r.x + std::max(16, (r.w - sw) / 2),
                                         contentY + kIconSz + 44, 17, r.w - 32,
                                         wheelReady ? kGold : kTextSecondary);
        }

        if (wheelReady) {
            const std::string badge = loftText("GRÁTIS");
            const int bw = fonts_.bold.measure(badge, 14) + 22;
            const ui::Rect br{r.x + r.w - bw - 14, r.y + 14, bw, 28};
            canvas.fillRect(br, ui::rgba(250, 204, 21, 56), 14);
            canvas.strokeRect(br, kGold, 1, 14);
            fonts_.bold.draw(canvas, badge, br.x + 11, fonts_.bold.centeredY(br.y, br.h, 14), 14, kGold);
        }
    }
    drawPillButton(canvas, fonts_, secondaryHubExitRect(cw, ch),
                   loftText(loftGuestMap_ ? "Sair da sala" : kLoftMenuLabels[LoftExit]),
                   showFocus && startMenuIdx_ == LoftExit, kDanger);
    pokerObjects_.renderSecondaryChipBanner(*this, canvas, fonts_);

}

void LoftScreen::renderConfirmExitModal(ui::Canvas& canvas) {
    const int cw = canvas.width();
    const int ch = canvas.height();
    canvas.fillRect({0, 72, cw, ch - 72}, ui::rgba(4, 8, 16, 185));
    const ui::Rect box{(cw - 640) / 2, 72 + (ch - 72 - 280) / 2, 640, 280};
    drawModalFrame(canvas, box, kDanger);

    const std::string title = loftText("Sair do Loft");
    const int tw = fonts_.bold.measure(title, 30);
    fonts_.bold.draw(canvas, title, box.x + (box.w - tw) / 2, box.y + 38, 30, kTextPrimary);

    const std::string msg = loftText("Sair do PSBox Loft e voltar ao menu inicial?");
    const int mw = fonts_.semibold.measure(msg, 19);
    fonts_.semibold.drawTruncated(canvas, msg, box.x + std::max(24, (box.w - mw) / 2),
                                  box.y + 104, 19, box.w - 48, kTextSecondary);

    const int btnW = (box.w - 72) / 2;
    const ui::Rect stayBtn{box.x + 28, box.y + box.h - 86, btnW, 56};
    const ui::Rect leaveBtn{stayBtn.x + btnW + 16, stayBtn.y, btnW, 56};
    drawPillButton(canvas, fonts_, stayBtn, loftText("Cancelar"), confirmExitFocusBtn_ == 0, kBorderFocus);
    drawPillButton(canvas, fonts_, leaveBtn, loftText("Sair do Loft"), confirmExitFocusBtn_ == 1, kDanger);
}

void LoftScreen::renderSecondaryUno(ui::Canvas& canvas, float /*nowSec*/) {
    const int localSeat = unoLocalSeat();
    const int cw = canvas.width();
    const int ch = canvas.height();
    canvas.gradientV({0, 0, cw, ch}, ui::rgba(14, 52, 42), ui::rgba(8, 26, 28));

    if (unoExitOpen_) { renderUnoExit(canvas); return; }
    // Top bar
    constexpr int kBarH = 72;
    canvas.fillRect({0, 0, cw, kBarH}, ui::rgba(9, 20, 20, 244));
    canvas.fillRect({0, kBarH - 1, cw, 1}, ui::rgba(218, 174, 72, 95));

    const ui::Rect exitBtn{20, 5, 76, 62};
    canvas.fillRect(exitBtn, ui::rgba(184, 14, 23), 9);
    canvas.strokeRect(exitBtn, ui::rgba(239, 68, 68, 175), 1, 12);
    {
        const std::string lbl = loftText("Sair");
        const int lw = fonts_.bold.measure(lbl, 18);
        fonts_.bold.draw(canvas, lbl, exitBtn.x + (exitBtn.w - lw) / 2,
                         fonts_.bold.centeredY(exitBtn.y, exitBtn.h, 18), 18, kTextPrimary);
    }

    if (!unoTableActive()) {
        const ui::Rect newBtn{cw - 210, 13, 190, 46};
        canvas.fillRect(newBtn, ui::rgba(32, 26, 14, 235), 12);
        canvas.strokeRect(newBtn, kGold, 1, 12);
        {
            const std::string lbl = loftText("Novo Jogo");
            const int lw = fonts_.bold.measure(lbl, 17);
            fonts_.bold.draw(canvas, lbl, newBtn.x + (newBtn.w - lw) / 2,
                             fonts_.bold.centeredY(newBtn.y, newBtn.h, 17), 17, kGold);
        }
    }

    // Active color dot + Turn label in center of top bar
    const ui::Color actCol = unoCardColor(unoAnim_.displayActiveColor);
    const bool playerInteractive = (!uno().isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle && uno().currentPlayer() == localSeat);
    const int activeSeat = (unoAnim_.phase == UnoAnimPhase::CardFlight) ? unoAnim_.highlightedSeat : uno().currentPlayer();
    const std::string turnTxt = uno().isGameOver()
        ? loftFormatText("%1 venceu!",uno().winner() == localSeat ? map_.wallet().gamertag : uno().playerLabel(uno().winner()))
        : (activeSeat == localSeat ? loftText("SUA VEZ") :
           loftFormatText("Vez de %1",unoSeatNamePt(uno(),activeSeat,localSeat)));
    const int tw = std::min(760, fonts_.bold.measure(turnTxt, 34));
    const int tx = (cw - tw) / 2 + 16;
    canvas.fillCircle(tx - 28, kBarH / 2, 15, actCol);
    canvas.strokeCircle(tx - 28, kBarH / 2, 15, 2, kTextPrimary);
    unoCaption(canvas,fonts_,{tx,0,tw,kBarH},turnTxt,34,playerInteractive ? kGold : kTextPrimary);
    if (localSeat < 0) {
        unoCaption(canvas,fonts_,{64,ch/2-48,cw-128,96},loftText("Assistindo à partida"),44,kGold);
        return;
    }

    // Match Over buttons
    if (uno().isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle) {
        const ui::Rect replayBtn{cw / 2 - 280, ch / 2 - 110, 560, 96};
        const ui::Rect leaveBtn{cw / 2 - 280, ch / 2 + 16, 560, 96};
        canvas.fillRect(replayBtn, !unoResultExitFocused_ ? ui::rgba(22, 68, 48, 242) : ui::rgba(18, 28, 34, 230), 20);
        canvas.strokeRect(replayBtn, !unoResultExitFocused_ ? kGold : kEmerald, !unoResultExitFocused_ ? 3 : 2, 20);
        {
            const std::string lbl = loftText("Novo Jogo");
            const int lw = fonts_.bold.measure(lbl, 28);
            fonts_.bold.draw(canvas, lbl, replayBtn.x + (replayBtn.w - lw) / 2,
                             fonts_.bold.centeredY(replayBtn.y, replayBtn.h, 28), 28, kTextPrimary);
        }
        canvas.fillRect(leaveBtn, unoResultExitFocused_ ? ui::rgba(72, 22, 26, 242) : ui::rgba(18, 28, 34, 230), 20);
        canvas.strokeRect(leaveBtn, unoResultExitFocused_ ? kGold : kDanger, unoResultExitFocused_ ? 3 : 2, 20);
        {
            const std::string lbl = loftText("Sair ao Loft");
            const int lw = fonts_.bold.measure(lbl, 28);
            fonts_.bold.draw(canvas, lbl, leaveBtn.x + (leaveBtn.w - lw) / 2,
                             fonts_.bold.centeredY(leaveBtn.y, leaveBtn.h, 28), 28, kTextPrimary);
        }
        return;
    }

    // Huge 2x2 4-Color Wild Picker when player plays Wild / +4
    if (unoWildPickerOpen_) {
        const std::string hdr = loftText("Escolha a cor do Coringa:");
        const int hw = fonts_.bold.measure(hdr, 30);
        fonts_.bold.draw(canvas, hdr, (cw - hw) / 2, 134, 30, kGold);

        static constexpr std::array<std::pair<cards::CardColor, const char*>, 4> kWildChoices = {{
            {cards::CardColor::Red, "Vermelho"},
            {cards::CardColor::Blue, "Azul"},
            {cards::CardColor::Green, "Verde"},
            {cards::CardColor::Yellow, "Amarelo"},
        }};
        for (int ci = 0; ci < 4; ++ci) {
            const int col = ci % 2;
            const int row = ci / 2;
            const ui::Rect cr{160 + col * 496, 224 + row * 280, 464, 244};
            const bool sel = (unoWildColorFocus_ == ci);
            if (sel) {
                canvas.fillRect({cr.x - 6, cr.y - 6, cr.w + 12, cr.h + 12}, kGold, 28);
            }
            canvas.fillRect(cr, unoCardColor(kWildChoices[static_cast<size_t>(ci)].first), 24);
            canvas.strokeRect(cr, sel ? ui::rgba(255, 255, 255) : ui::rgba(255, 255, 255, 135), sel ? 4 : 2, 24);
            const std::string lbl = loftText(kWildChoices[static_cast<size_t>(ci)].second);
            const int lw = fonts_.bold.measure(lbl, 34);
            fonts_.bold.draw(canvas, lbl, cr.x + (cr.w - lw) / 2,
                             fonts_.bold.centeredY(cr.y, cr.h, 34), 34,
                             ci == 3 ? ui::rgba(24, 18, 8) : ui::rgba(255, 255, 255));
        }
        return;
    }

    // Player's Hand: ALWAYS fixed large card size, vertically centered, overlapping smoothly as hand grows,
    // with the selected card lifted & drawn ON TOP of neighbors!
    const auto& hand = uno().getHand(localSeat);
    const int fullHandCount = static_cast<int>(hand.size());
    const bool hidingIncomingLocalDraw =
        unoAnim_.phase == UnoAnimPhase::CardFlight &&
        unoAnim_.event.actingPlayer == localSeat &&
        (unoAnim_.event.action == cards::UnoTurnAction::DrawAndPass ||
         unoAnim_.event.action == cards::UnoTurnAction::DrawKeepTurn) &&
        fullHandCount > 0;
    const int handCount = hidingIncomingLocalDraw ? (fullHandCount - 1) : fullHandCount;
    const int focus = std::clamp(unoHandIdx_, 0, handCount);
    const bool passMode = uno().hasPendingDrawnCard(localSeat);

    if (handCount > 0) {
        constexpr int kCardW = 224;
        constexpr int kCardH = 318;
        constexpr int kIdealGap = 20;
        const int availW = cw - 64;
        const int maxStep = kCardW + kIdealGap;
        const int step = (handCount <= 1)
            ? maxStep
            : std::min(maxStep, std::max(52, (availW - kCardW) / (handCount - 1)));
        const int totalW = kCardW + std::max(0, handCount - 1) * step;
        const int startX = (cw - totalW) / 2;
        const int baseY = kBarH + (ch - kBarH - 120 - kCardH) / 2 + 10;

        for (int i = 0; i < handCount; ++i) {
            if (playerInteractive && focus == i) continue; // Draw focused card last so it sits on top!
            const bool playable = playerInteractive && uno().canPlayCard(localSeat, i);
            const int lift = playable ? 10 : 0;
            const ui::Rect cr{startX + i * step, baseY - lift, kCardW, kCardH};
            drawUnoCardBox(canvas, fonts_, cr, hand[static_cast<size_t>(i)], playable, false, playerInteractive);
        }
        if (playerInteractive && focus >= 0 && focus < handCount) {
            const bool playable = uno().canPlayCard(localSeat, focus);
            const ui::Rect cr{startX + focus * step, baseY - 36, kCardW, kCardH};
            canvas.fillRect({cr.x - 7, cr.y - 7, cr.w + 14, cr.h + 14}, ui::withAlpha(kGold, 220), 22);
            drawUnoCardBox(canvas, fonts_, cr, hand[static_cast<size_t>(focus)], playable, true, true);
        }
    }

    unoDrawButton(canvas, fonts_, unoSecondaryDrawRect(cw, ch), unoDrawFocused(), passMode);
}

int LoftScreen::unoSecondaryCardAt(int x, int y, int cw, int ch, int localSeat, bool horizontalStrip) const {
    if (localSeat < 0) return -1;
    const auto& hand = uno().getHand(localSeat);
    const int handCount = static_cast<int>(hand.size());
    if (handCount <= 0) return -1;

    constexpr int kBarH = 72;
    constexpr int kCardW = 224;
    constexpr int kCardH = 318;
    constexpr int kIdealGap = 20;
    const int availW = cw - 64;
    const int maxStep = kCardW + kIdealGap;
    const int step = (handCount <= 1)
        ? maxStep
        : std::min(maxStep, std::max(52, (availW - kCardW) / (handCount - 1)));
    const int totalW = kCardW + std::max(0, handCount - 1) * step;
    const int startX = (cw - totalW) / 2;
    const int baseY = kBarH + (ch - kBarH - 120 - kCardH) / 2 + 10;

    if (horizontalStrip) {
        if (y < baseY - 60 || y > baseY + kCardH + 40) return -1;
        if (handCount == 1) return (x >= startX - 24 && x <= startX + kCardW + 24) ? 0 : -1;
        if (x < startX - 24 || x > startX + totalW + 24) return -1;
        // Map horizontal finger position smoothly across overlapping cards (each slot owns step px, last owns full card)
        const int rel = x - startX;
        const int idx = std::clamp(rel / std::max(1, step), 0, handCount - 1);
        return idx;
    }

    // Hit-test focused card first (drawn on top!), then right-to-left for overlapping cards
    const int focus = std::clamp(unoHandIdx_, 0, handCount);
    if (focus >= 0 && focus < handCount) {
        if (pointInRect(x, y, {startX + focus * step, baseY - 36, kCardW, kCardH})) {
            return focus;
        }
    }
    for (int i = handCount - 1; i >= 0; --i) {
        if (i == focus) continue;
        if (pointInRect(x, y, {startX + i * step, baseY - 12, kCardW, kCardH + 12})) {
            return i;
        }
    }
    return -1;
}

bool LoftScreen::handleSecondaryUnoTouch(int x, int y, bool down, bool playSelected) {
    if (!down || mode_ != Mode::UnoGame) return false;
    constexpr int cw = 1280;
    constexpr int ch = 960;

    if (unoExitOpen_) return clickUnoExit(x,y,cw,ch);
    if (pointInRect(x, y, {20, 5, 76, 62})) {
        requestUnoExit();
        return true;
    }
    const int localSeat = unoLocalSeat();
    if (localSeat < 0) return true;
    if (!unoTableActive() && pointInRect(x, y, {cw - 210, 13, 190, 46})) {
        resetUnoUiState(true);
        secondaryDirty_ = true;
        return true;
    }
    if (uno().isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle) {
        if (pointInRect(x, y, {cw / 2 - 280, ch / 2 - 110, 560, 96})) {
            if (unoTableActive()) restartUnoTable();
            else resetUnoUiState(true);
            secondaryDirty_ = true;
            return true;
        }
        if (pointInRect(x, y, {cw / 2 - 280, ch / 2 + 16, 560, 96})) {
            setMode(Mode::Explore);
            return true;
        }
        return false;
    }
    if (unoWildPickerOpen_) {
        for (int ci = 0; ci < 4; ++ci) {
            const int col = ci % 2;
            const int row = ci / 2;
            const ui::Rect cr{160 + col * 496, 224 + row * 280, 464, 244};
            if (pointInRect(x, y, cr)) {
                unoWildColorFocus_ = ci;
                ui::NavInput nav{};
                nav.accept = true;
                handleInput(nav);
                return true;
            }
        }
        return false;
    }

    const bool playerInteractive = (!uno().isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle && uno().currentPlayer() == localSeat);
    const auto& hand = uno().getHand(localSeat);
    const int handCount = static_cast<int>(hand.size());

    if (pointInRect(x, y, unoSecondaryDrawRect(cw, ch))) {
        activateUnoDraw();
        return true;
    }

    if (!playerInteractive || handCount <= 0) return false;

    const int hit = unoSecondaryCardAt(x, y, cw, ch, localSeat, false);
    if (hit >= 0) {
        const bool alreadyFocused = (unoHandIdx_ == hit);
        unoHandIdx_ = hit;
        secondaryDirty_ = true;
        if (playSelected && alreadyFocused && uno().canPlayCard(localSeat, hit)) {
            ui::NavInput nav{};
            nav.accept = true;
            handleInput(nav);
        }
        return true;
    }
    return false;
}

void LoftScreen::renderSecondary(ui::Canvas& canvas, uint64_t nowMs) {
    secondaryDirty_ = false;
    lastSecondaryRenderMs_ = nowMs;
    const float nowSec = static_cast<float>(nowMs) / 1000.0f;

    // Full-screen native DS minigame views (own their full 1280x960 bottom screen!)
    if (!waitingForAccount_) {
        if (gifts_.hasOverlay()) {
            gifts_.renderOverlay(*this, canvas, fonts_);
            return;
        }
        if (pokerObjects_.hasOverlay()) {
            pokerObjects_.renderOverlay(*this, canvas, fonts_);
            return;
        }
        if (mode_ == Mode::TcgGame && !tcgUi_.isSupportOnly()) {
            tcgUi_.renderSecondary(canvas, fonts_, nowSec);
            return;
        }
        if (mode_ == Mode::UnoGame) {
            renderSecondaryUno(canvas, nowSec);
            return;
        }
        if (mode_ == Mode::PokerGame) {
            pokerUi().renderSecondary(canvas, fonts_, nowSec);
            return;
        }
        if (mode_ == Mode::KartGame) {
            kartUi_.renderSecondary(canvas, fonts_, nowSec);
            return;
        }
    }

    canvas.gradientV({0, 0, canvas.width(), canvas.height()}, kPanelSubBg, kMenuBackground);

    if (waitingForAccount_) {
        const std::string waitTxt = loftText("Conectando ao Loft...");
        const int ww = fonts_.bold.measure(waitTxt, 28);
        fonts_.bold.draw(canvas, waitTxt, (canvas.width() - ww) / 2, canvas.height() / 2 - 14, 28, kTextPrimary);
        renderSecondaryTopBar(canvas, nowMs);
        return;
    }

    switch (mode_) {
        case Mode::Explore:
        case Mode::StartMenu:
            renderSecondaryHub(canvas, nowMs);
            break;
        case Mode::Inventory:
            renderInventoryDrawer(canvas);
            if (confirmSellOpen_) {
                renderSellConfirmModal(canvas, nowSec);
            }
            break;
        case Mode::Design:
            renderDesignDrawer(canvas, nowSec);
            break;
        case Mode::Shop:
            renderShopModal(canvas, nowSec);
            break;
        case Mode::ShopPreview:
            renderShopPreviewModal(canvas, nowSec);
            break;
        case Mode::AvatarEditor:
            renderAvatarEditorModal(canvas);
            break;
        case Mode::Cart:
            renderCartModal(canvas);
            break;
        case Mode::TrophyWall:
            renderTrophyWallModal(canvas);
            break;
        case Mode::RackTv:
            renderRackTvModal(canvas);
            break;
        case Mode::MiniConsoleMenu:
            renderMiniConsoleModal(canvas);
            break;
        case Mode::Multiplayer:
            renderMultiplayerModal(canvas);
            break;
        case Mode::Settings:
            renderSettingsModal(canvas);
            break;
        case Mode::Faq:
            renderFaqModal(canvas, nowSec);
            break;
        case Mode::Feedback: {
            // Feedback text & category selector render full-screen on the TOP display;
            // bottom screen hosts the native Android system keyboard (IME).
            const int sw = canvas.width();
            const std::string tip = loftText("Use o teclado do sistema abaixo para escrever seu feedback");
            const int tw = std::min(sw - 80, fonts_.semibold.measure(tip, 24));
            fonts_.semibold.drawTruncated(canvas, tip, (sw - tw) / 2, 120, 24, sw - 80, kTextSecondary);
            break;
        }
        case Mode::DailyWheel:
            renderDailyWheelModal(canvas, nowMs, nowSec);
            break;
        case Mode::TcgGame:
            if (tcgUi_.isSupportOnly()) {
                tcgUi_.render(canvas, fonts_, nowSec);
            }
            break;
        default:
            break;
    }

    if (confirmExitOpen_) {
        renderConfirmExitModal(canvas);
    }
    renderSecondaryTopBar(canvas, nowMs);
}

bool LoftScreen::handleSecondaryTouch(const app::shell::TouchEvent& ev) {
    if (!wantsSecondaryScreen()) return false;
    constexpr int cw = 1280;
    constexpr int ch = 960;
    const int x = static_cast<int>(std::lround(ev.x));
    const int y = static_cast<int>(std::lround(ev.y));

    // Native TCG bottom-screen touch supports both short taps and hold-to-inspect zoom.
    if (mode_ == Mode::TcgGame && !tcgUi_.isSupportOnly()) {
        const int act = (ev.kind == app::shell::TouchEvent::Kind::Down) ? 0
                      : (ev.kind == app::shell::TouchEvent::Kind::Motion) ? 1 : 2;
        const bool handled = tcgUi_.handleSecondaryTouchEvent(act, x, y);
        if (handled) secondaryDirty_ = true;
        return handled;
    }

    // Native UM (UNO) bottom-screen touch: supports smooth horizontal swiping across cards
    // and highlights an unselected card on first tap before playing it on a second tap.
    if (mode_ == Mode::UnoGame) {
        static bool sUnoTracking = false;
        static bool sUnoSwiped = false;
        static int sUnoDownX = 0;
        static int sUnoDownCard = -1;
        static bool sUnoWasFocused = false;
        const int localSeat = unoLocalSeat();
        const bool canSelectHand = (localSeat >= 0 && !unoExitOpen_ && !unoWildPickerOpen_ &&
                                    !uno().isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle &&
                                    uno().currentPlayer() == localSeat);
        if (ev.kind == app::shell::TouchEvent::Kind::Down) {
            sUnoTracking = true;
            sUnoSwiped = false;
            sUnoDownX = x;
            sUnoDownCard = canSelectHand ? unoSecondaryCardAt(x, y, cw, ch, localSeat, false) : -1;
            sUnoWasFocused = (sUnoDownCard >= 0 && unoHandIdx_ == sUnoDownCard);
            if (sUnoDownCard >= 0 && !sUnoWasFocused) {
                unoHandIdx_ = sUnoDownCard;
                secondaryDirty_ = true;
                return true;
            }
            return false;
        }
        if (ev.kind == app::shell::TouchEvent::Kind::Motion) {
            if (!sUnoTracking || !canSelectHand) return false;
            if (!sUnoSwiped && std::abs(x - sUnoDownX) > 14) {
                sUnoSwiped = true;
            }
            if (sUnoSwiped) {
                const int hover = unoSecondaryCardAt(x, y, cw, ch, localSeat, true);
                if (hover >= 0 && hover != unoHandIdx_) {
                    unoHandIdx_ = hover;
                    secondaryDirty_ = true;
                    return true;
                }
            }
            return false;
        }
        // Touch Up
        const bool swiped = sUnoSwiped;
        const int downCard = sUnoDownCard;
        const bool wasFocused = sUnoWasFocused;
        sUnoTracking = false;
        sUnoSwiped = false;
        sUnoDownCard = -1;
        sUnoWasFocused = false;
        if (swiped) return true; // Keep highlighted card without playing
        if (downCard >= 0) {
            if (wasFocused && canSelectHand && unoHandIdx_ == downCard && uno().canPlayCard(localSeat, downCard)) {
                ui::NavInput nav{};
                nav.accept = true;
                handleInput(nav);
                secondaryDirty_ = true;
                return true;
            }
            return true; // First tap already highlighted the card on Down
        }
        secondaryDirty_ = true;
        return handleSecondaryUnoTouch(x, y, true, true);
    }

    // Smooth touch drag scrolling inside unified FAQ modal on DS bottom screen
    if (mode_ == Mode::Faq && !gifts_.hasOverlay() && !pokerObjects_.hasOverlay()) {
        const ui::Rect box{18, 84, cw - 36, ch - 84 - 18};
        const int listW = std::clamp(box.w * 37 / 100, 300, 480);
        const ui::Rect listRect{box.x + 16, box.y + 80, listW, box.h - 96};
        if (ev.kind == app::shell::TouchEvent::Kind::Down) {
            faqTouchDragZone_ = pointInRect(x, y, listRect) ? 1 : (pointInRect(x, y, box) ? 2 : 0);
            faqTouchLastY_ = y;
            faqTouchDragged_ = false;
            return true;
        }
        if (ev.kind == app::shell::TouchEvent::Kind::Motion && faqTouchDragZone_ != 0) {
            const int dy = faqTouchLastY_ - y;
            if (std::abs(dy) > 4) faqTouchDragged_ = true;
            if (faqTouchDragged_) {
                if (faqTouchDragZone_ == 1) {
                    faqListScrollPx_ = std::clamp(faqListScrollPx_ + dy, 0, faqMaxListScrollPx_);
                } else {
                    faqAnswerScrollPx_ = std::clamp(faqAnswerScrollPx_ + dy, 0, faqMaxAnswerScrollPx_);
                }
                faqTouchLastY_ = y;
                secondaryDirty_ = true;
            }
            return true;
        }
        if (ev.kind == app::shell::TouchEvent::Kind::Up) {
            const bool dragged = faqTouchDragged_;
            faqTouchDragZone_ = 0;
            faqTouchDragged_ = false;
            if (!dragged) {
                return handlePointerInCanvas(x, y, true, cw, ch);
            }
            return true;
        }
    }

    static bool sDragging = false;
    static int sDownY = 0;
    static int sLastY = 0;
    static bool sScrolled = false;

    if (ev.kind == app::shell::TouchEvent::Kind::Down) {
        sDragging = true;
        sDownY = y;
        sLastY = y;
        sScrolled = false;
        return false;
    }

    if (ev.kind == app::shell::TouchEvent::Kind::Motion) {
        if (!sDragging) return false;
        const int dy = y - sLastY;
        if (!sScrolled && std::abs(y - sDownY) > 22) {
            sScrolled = true;
        }
        if (sScrolled && std::abs(dy) >= 12) {
            sLastY = y;
            if (mode_ == Mode::AvatarEditor && !colorPickerOpen_) {
                const ui::Rect box = avatarModalRect(cw, ch);
                ScopedAvatarVis avVisScope(map_, onlineAccount_, std::as_const(lastSnapshot_)["avatarHiddenItems"]);
                const int maxScroll = std::max(0, avatarGalleryTotalHeight() - (box.h - 90));
                avatarScrollOffset_ = std::clamp(avatarScrollOffset_ - dy, 0, maxScroll);
                secondaryDirty_ = true;
                return true;
            }
            if (loftFriendsVisible()) {
                return handlePointerInCanvas(x, y, false, cw, ch, dy > 0 ? 1 : -1);
            }
            if (mode_ == Mode::Shop) {
                if (std::abs(dy) >= 48) {
                    handlePointerInCanvas(x, y, false, cw, ch, dy > 0 ? 1 : -1);
                    return true;
                }
            }
            if (mode_ == Mode::Inventory && !carryingActive_ && !confirmSellOpen_) {
                auto inv = collectInventoryItems(map_);
                if (!inv.empty() && std::abs(dy) >= 48) {
                    const int step = (dy > 0) ? -1 : 1;
                    invFocusIdx_ = std::clamp(invFocusIdx_ + step, 0, static_cast<int>(inv.size()) - 1);
                    secondaryDirty_ = true;
                    return true;
                }
            }
        }
        return false;
    }

    // Touch Up -> execute tap if user did not drag-scroll
    const bool wasScrolled = sScrolled;
    sDragging = false;
    sScrolled = false;
    if (wasScrolled) return false;

    secondaryDirty_ = true;

    // 0. Native DS Minigames handle their own bottom-screen touch directly
    if (gifts_.hasOverlay()) {
        return gifts_.handleOverlayPointer(*this, x, y, true, cw, ch);
    }
    if (pokerObjects_.hasOverlay()) {
        return pokerObjects_.handleOverlayPointer(*this, x, y, true, cw, ch);
    }
    if (mode_ == Mode::TcgGame && !tcgUi_.isSupportOnly()) {
        return tcgUi_.handleSecondaryTouch(x, y, true);
    }
    if (mode_ == Mode::UnoGame) {
        return handleSecondaryUnoTouch(x, y, true);
    }
    if (mode_ == Mode::PokerGame) {
        const bool handled = pokerUi().handleSecondaryTouch(x, y, true);
        if (pokerUi().consumeExitRequest()) {
            setMode(Mode::Explore);
            return true;
        }
        return handled;
    }
    if (mode_ == Mode::KartGame) {
        const bool handled = kartUi_.handleSecondaryTouch(x, y, true);
        if (kartUi_.consumeExitRequest()) {
            setMode(Mode::Explore);
            return true;
        }
        return handled;
    }

    // 1. Confirm Exit modal
    if (confirmExitOpen_) {
        const ui::Rect box{(cw - 640) / 2, 72 + (ch - 72 - 280) / 2, 640, 280};
        const int btnW = (box.w - 72) / 2;
        const ui::Rect stayBtn{box.x + 28, box.y + box.h - 86, btnW, 56};
        const ui::Rect leaveBtn{stayBtn.x + btnW + 16, stayBtn.y, btnW, 56};
        if (pointInRect(x, y, leaveBtn)) {
            confirmExitOpen_ = false;
            saveProfile();
            wantsClose_ = true;
            return true;
        }
        if (pointInRect(x, y, stayBtn) || !pointInRect(x, y, box)) {
            confirmExitOpen_ = false;
            return true;
        }
        return true;
    }

    // 2. Top bar Back button when inside any sub-screen
    const bool inSubScreen = (mode_ != Mode::Explore && mode_ != Mode::StartMenu);
    if (inSubScreen && pointInRect(x, y, {20, 13, 146, 46})) {
        ui::NavInput nav{};
        nav.back = true;
        handleInput(nav);
        return true;
    }

    // Persistent "FAQ" button in DS secondary header (always accessible)
    if (faqSecHeaderBtnRect_.w > 0 && pointInRect(x, y, faqSecHeaderBtnRect_) &&
        ev.kind == app::shell::TouchEvent::Kind::Down) {
        setMode(mode_ == Mode::Faq ? Mode::Explore : Mode::Faq);
        secondaryDirty_ = true;
        return true;
    }

    if (mode_ == Mode::Explore || mode_ == Mode::StartMenu) {
        if (pokerObjects_.hitSecondaryChipBanner(*this, x, y, cw, ch)) {
            pokerObjects_.openWalletModal(*this);
            return true;
        }
        const int hubTopOffset = pokerObjects_.seatedAtPokerTable(*this) ? 70 : 0;
        for (int i = 0; i < LoftMenuCount; ++i) {
            const ui::Rect tile = i == LoftExit ? secondaryHubExitRect(cw, ch) : secondaryHubTileRect(cw, ch, i, hubTopOffset);
            if (pointInRect(x, y, tile)) {
                startMenuIdx_ = i;
                activateLoftMenuItem(i);
                return true;
            }
        }
        return false;
    }

    // 4. Feedback renders on TOP display; bottom display hosts the native Android IME
    if (mode_ == Mode::Feedback) {
        return false;
    }

    // 5. All real existing C++ sub-screens reuse handlePointerInCanvas directly!
    return handlePointerInCanvas(x, y, true, cw, ch);
}

namespace {
std::vector<std::string> wrapFaqParagraphs(const ui::Font& font, const std::string& text, int fontPx, int maxW) {
    std::vector<std::string> lines;
    if (maxW <= 40) {
        lines.push_back(text);
        return lines;
    }
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        const std::string para = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        if (para.empty()) {
            lines.emplace_back();
        } else {
            std::string current;
            size_t wp = 0;
            while (wp < para.size()) {
                while (wp < para.size() && para[wp] == ' ') ++wp;
                if (wp >= para.size()) break;
                size_t we = para.find(' ', wp);
                if (we == std::string::npos) we = para.size();
                const std::string word = para.substr(wp, we - wp);
                const std::string candidate = current.empty() ? word : (current + " " + word);
                if (!current.empty() && font.measure(candidate, fontPx) > maxW) {
                    lines.push_back(current);
                    current = word;
                } else {
                    current = candidate;
                }
                wp = we;
            }
            if (!current.empty()) lines.push_back(current);
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return lines;
}

std::string faqCategoryBadgeLabel(const std::string& cat) {
    if (cat == "gold") return "PSBox Gold";
    if (cat == "multiplayer") return "Multiplayer";
    if (cat == "minigames") return "Minigames";
    if (cat == "loft") return "Loft";
    return "Geral";
}
} // namespace

void LoftScreen::renderFaqModal(ui::Canvas& canvas, float /*nowSec*/) {
    const int cw = canvas.width();
    const int ch = canvas.height();
    const bool isSec = (cw <= 1280 && dualScreen_);

    if (!isSec) {
        canvas.fillRect({0, 0, cw, ch}, ui::rgba(6, 10, 20, 178));
    }

    const int topPad = isSec ? 84 : (kTopBarH + 18);
    const int botPad = isSec ? 18 : (kBottomHudH + 18);
    const int sidePad = isSec ? 18 : (compact43_ ? 264 : 48);
    const ui::Rect box{sidePad, topPad, cw - sidePad * 2, ch - topPad - botPad};

    canvas.fillRect({box.x + 4, box.y + 6, box.w, box.h}, ui::rgba(0, 0, 0, 130), 16);
    canvas.fillRect(box, ui::rgba(15, 23, 42, 246), 16);
    canvas.strokeRect(box, kBorderMuted, 2, 16);

    // Header row
    const int headerH = 66;
    const int titlePx = isSec ? 24 : 26;
    fonts_.bold.draw(canvas, loftText("FAQ · PSBox Loft"), box.x + 22,
                     fonts_.bold.centeredY(box.y, headerH, titlePx), titlePx, kTextPrimary);

    // Sync status pill
    const std::string st = faqStore_.isSyncing()
        ? loftText("Atualizando...")
        : (faqStore_.hasServerData() ? ("v" + std::to_string(faqStore_.version())) : loftText("Local / Offline"));
    const int titleW = fonts_.bold.measure(loftText("FAQ · PSBox Loft"), titlePx);
    const int stW = fonts_.semibold.measure(st, 14) + 22;
    const ui::Rect stPill{box.x + 22 + titleW + 14, box.y + (headerH - 28) / 2, stW, 28};
    const ui::Color stColor = faqStore_.hasServerData() ? kEmerald : kGold;
    canvas.fillRect(stPill, ui::withAlpha(stColor, 34), 14);
    canvas.strokeRect(stPill, ui::withAlpha(stColor, 165), 1, 14);
    fonts_.semibold.draw(canvas, st, stPill.x + 11, fonts_.semibold.centeredY(stPill.y, stPill.h, 14), 14, stColor);

    const int btnH = 38;
    const int btnY = box.y + (headerH - btnH) / 2;
    const int closeW = isSec ? 0 : 108;
    const ui::Rect closeBtn{box.x + box.w - 18 - closeW, btnY, closeW, btnH};
    const int refreshW = 132;
    const ui::Rect refreshBtn{(closeW > 0 ? closeBtn.x - 10 : box.x + box.w - 18) - refreshW, btnY, refreshW, btnH};

    canvas.fillRect(refreshBtn, ui::rgba(30, 58, 138, 195), 10);
    canvas.strokeRect(refreshBtn, kAccentBlue, 1, 10);
    const std::string refLbl = loftText("Atualizar");
    const int rlw = fonts_.bold.measure(refLbl, 15);
    fonts_.bold.draw(canvas, refLbl, refreshBtn.x + (refreshBtn.w - rlw) / 2,
                     fonts_.bold.centeredY(refreshBtn.y, refreshBtn.h, 15), 15, kTextPrimary);

    if (closeW > 0) {
        canvas.fillRect(closeBtn, kPanelSubBg, 10);
        canvas.strokeRect(closeBtn, kBorderMuted, 1, 10);
        const std::string clsLbl = loftText("Voltar");
        const int clw = fonts_.bold.measure(clsLbl, 15);
        fonts_.bold.draw(canvas, clsLbl, closeBtn.x + (closeBtn.w - clw) / 2,
                         fonts_.bold.centeredY(closeBtn.y, closeBtn.h, 15), 15, kTextPrimary);
    }

    canvas.fillRect({box.x + 16, box.y + headerH, box.w - 32, 1}, kBorderMuted);

    // Body: unified 2-column layout on ONE single screen (Desktop & DS alike!)
    const auto items = faqStore_.resolvedEntries(ui::language());
    const int bodyTop = box.y + headerH + 14;
    const int bodyH = box.h - headerH - 30;
    const int listW = std::clamp(box.w * 37 / 100, 300, 480);
    const ui::Rect listRect{box.x + 16, bodyTop, listW, bodyH};
    const ui::Rect ansRect{listRect.x + listRect.w + 16, bodyTop, box.w - 32 - listRect.w - 16, bodyH};

    canvas.fillRect(listRect, ui::rgba(9, 14, 28, 220), 12);
    canvas.strokeRect(listRect, ui::rgba(71, 85, 105, 110), 1, 12);
    canvas.fillRect(ansRect, ui::rgba(9, 14, 28, 220), 12);
    canvas.strokeRect(ansRect, ui::rgba(71, 85, 105, 110), 1, 12);

    if (items.empty()) {
        fonts_.semibold.draw(canvas, loftText("Nenhuma pergunta disponível."), ansRect.x + 24, ansRect.y + 28, 18, kTextSecondary);
        faqMaxListScrollPx_ = 0;
        faqMaxAnswerScrollPx_ = 0;
        return;
    }

    faqSelectedIdx_ = std::clamp(faqSelectedIdx_, 0, static_cast<int>(items.size()) - 1);

    // Left column: scrollable question list
    const int rowH = isSec ? 78 : 74;
    const int rowGap = 8;
    const int totalListH = static_cast<int>(items.size()) * (rowH + rowGap) - rowGap + 16;
    faqMaxListScrollPx_ = std::max(0, totalListH - listRect.h);
    faqListScrollPx_ = std::clamp(faqListScrollPx_, 0, faqMaxListScrollPx_);

    const ui::Rect prevListClip = canvas.clip();
    canvas.setClip({listRect.x + 4, listRect.y + 4, listRect.w - 8, listRect.h - 8});
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        const ui::Rect row{listRect.x + 10, listRect.y + 8 + i * (rowH + rowGap) - faqListScrollPx_, listRect.w - 22, rowH};
        if (row.y + row.h < listRect.y || row.y > listRect.y + listRect.h) continue;
        const bool sel = (i == faqSelectedIdx_);
        canvas.fillRect(row, sel ? kRowFocusBg : ui::rgba(20, 30, 52, 185), 10);
        canvas.strokeRect(row, sel ? kAccentBlue : ui::rgba(71, 85, 105, 95), sel ? 2 : 1, 10);
        const std::string catLbl = faqCategoryBadgeLabel(items[i].category);
        fonts_.bold.draw(canvas, catLbl, row.x + 12, row.y + 10, 12, sel ? kGold : kAccentBlue);
        const int qPx = isSec ? 16 : 16;
        const auto qLines = wrapFaqParagraphs(fonts_.semibold, items[i].question, qPx, row.w - 24);
        int qy = row.y + 28;
        for (size_t li = 0; li < qLines.size() && li < 2; ++li) {
            fonts_.semibold.drawTruncated(canvas, qLines[li], row.x + 12, qy, qPx, row.w - 24,
                                          sel ? kTextPrimary : kTextSecondary);
            qy += qPx + 4;
        }
    }
    canvas.setClip(prevListClip);

    if (faqMaxListScrollPx_ > 0) {
        const int barH = std::max(36, listRect.h * listRect.h / totalListH);
        const int barY = listRect.y + (listRect.h - barH) * faqListScrollPx_ / faqMaxListScrollPx_;
        canvas.fillRect({listRect.x + listRect.w - 6, barY, 4, barH}, ui::rgba(148, 163, 184, 150), 2);
    }

    // Right column: selected question + wrapped scrollable answer
    const auto& selItem = items[faqSelectedIdx_];
    const int padX = 24;
    const int textW = ansRect.w - padX * 2 - 8;
    const int qHeadPx = isSec ? 23 : 25;
    const int bodyPx = isSec ? 18 : 19;
    const int lineStep = bodyPx + 9;

    const auto headLines = wrapFaqParagraphs(fonts_.bold, selItem.question, qHeadPx, textW);
    const auto bodyLines = wrapFaqParagraphs(fonts_.regular, selItem.answer, bodyPx, textW);

    const int headH = 38 + static_cast<int>(headLines.size()) * (qHeadPx + 6) + 18;
    const int totalAnsH = headH + static_cast<int>(bodyLines.size()) * lineStep + 28;
    faqMaxAnswerScrollPx_ = std::max(0, totalAnsH - ansRect.h);
    faqAnswerScrollPx_ = std::clamp(faqAnswerScrollPx_, 0, faqMaxAnswerScrollPx_);

    const ui::Rect prevAnsClip = canvas.clip();
    canvas.setClip({ansRect.x + 6, ansRect.y + 6, ansRect.w - 12, ansRect.h - 12});
    int curY = ansRect.y + 20 - faqAnswerScrollPx_;
    const std::string catText = faqCategoryBadgeLabel(selItem.category);
    const int cwBadge = fonts_.bold.measure(catText, 13) + 20;
    const ui::Rect cBadge{ansRect.x + padX, curY, cwBadge, 26};
    canvas.fillRect(cBadge, ui::rgba(251, 191, 36, 36), 13);
    canvas.strokeRect(cBadge, ui::rgba(251, 191, 36, 165), 1, 13);
    fonts_.bold.draw(canvas, catText, cBadge.x + 10, fonts_.bold.centeredY(cBadge.y, cBadge.h, 13), 13, kGold);
    curY += 38;

    for (const auto& hl : headLines) {
        fonts_.bold.draw(canvas, hl, ansRect.x + padX, curY, qHeadPx, kTextPrimary);
        curY += qHeadPx + 6;
    }
    curY += 8;
    canvas.fillRect({ansRect.x + padX, curY, textW, 1}, ui::rgba(71, 85, 105, 140));
    curY += 16;

    for (const auto& bl : bodyLines) {
        if (bl.empty()) {
            curY += lineStep / 2;
            continue;
        }
        fonts_.regular.draw(canvas, bl, ansRect.x + padX, curY, bodyPx, ui::rgba(226, 232, 240));
        curY += lineStep;
    }
    canvas.setClip(prevAnsClip);

    if (faqMaxAnswerScrollPx_ > 0) {
        const int barH = std::max(36, ansRect.h * ansRect.h / totalAnsH);
        const int barY = ansRect.y + (ansRect.h - barH) * faqAnswerScrollPx_ / faqMaxAnswerScrollPx_;
        canvas.fillRect({ansRect.x + ansRect.w - 6, barY, 4, barH}, ui::rgba(148, 163, 184, 150), 2);
    }
}

void LoftScreen::fillMinigameJson(json::Value& out) const {
    if (mode_ == Mode::TcgGame && !tcgUi_.isSupportOnly()) {
        out.set("mode", "tcg");
        tcgUi_.fillCompanionJson(out);
    } else if (dualScreen_ && wantsSmartGlassWebView_) {
        out.set("mode", "loft_smartglass");
    } else {
        out.set("mode", "none");
    }
}

bool LoftScreen::handleMinigameAction(const json::Value& body) {
    if (mode_ == Mode::TcgGame && !tcgUi_.isSupportOnly()) {
        return tcgUi_.handleCompanionAction(body);
    }
    if (body.has("action") && body["action"].isString() && body["action"].str() == "loft_restore_native") {
        wantsSmartGlassWebView_ = false;
        secondaryDirty_ = true;
        return true;
    }
    return false;
}

bool LoftScreen::renderTcgCardPng(const std::string& cardId, bool foil, bool fullArt,
                                  int atk, int hp, int maxHp, std::string& outPng) const {
    return tcgUi_.renderCardPng(fonts_, cardId, foil, fullArt, atk, hp, maxHp, outPng);
}

} // namespace xc::loft
