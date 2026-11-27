// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/loft_screen.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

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
constexpr int kTopBarH = 76;
constexpr int kBottomHudH = 64;
constexpr float kNormalZoom = 1.88f;
constexpr float kDesignZoom = 1.62f;
constexpr float kDesignModeZoom = 1.18f;
constexpr uint64_t kToastPendingFlag = uint64_t{1} << 63;

// Shared palette colors (dark modern console UI)
constexpr ui::Color kScrim = ui::rgba(6, 10, 18, 178);
constexpr ui::Color kPanelBg = ui::rgba(16, 21, 33, 242);
constexpr ui::Color kPanelSubBg = ui::rgba(24, 31, 48, 235);
constexpr ui::Color kRowBg = ui::rgba(28, 37, 56, 210);
constexpr ui::Color kRowFocusBg = ui::rgba(36, 56, 86, 245);
constexpr ui::Color kBorderMuted = ui::rgba(92, 112, 148, 130);
constexpr ui::Color kBorderFocus = ui::rgba(96, 165, 250, 240);
constexpr ui::Color kTextPrimary = ui::rgba(248, 250, 252);
constexpr ui::Color kTextSecondary = ui::rgba(176, 190, 214);
constexpr ui::Color kTextDim = ui::rgba(120, 136, 164);
constexpr ui::Color kEmerald = ui::rgba(52, 211, 153);
constexpr ui::Color kEmeraldBg = ui::rgba(16, 185, 129, 38);
constexpr ui::Color kEmeraldBorder = ui::rgba(16, 185, 129, 190);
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
    {"Ardosia Escura", ui::rgba(0x28, 0x32, 0x46)},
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
    const ui::GlyphStyle style = ui::g_glyphStyle.load();
    int x = rightX;

    for (auto it = hints.rbegin(); it != hints.rend(); ++it) {
        int lw = fonts.semibold.measure(it->label, textPx);
        x -= lw;
        fonts.semibold.draw(c, it->label, x, fonts.semibold.centeredY(cy - 14, 28, textPx), textPx, kTextSecondary);
        x -= 10;

        if (it->kind == HudHint::Kind::Face) {
            float btnCx = static_cast<float>(x) - r;
            ui::drawFaceButton(c, fonts.bold, style, it->face, btnCx, static_cast<float>(cy), r);
            x -= static_cast<int>(2.0f * r);
        } else {
            int leftX = x;
            drawKeyPill(c, fonts, x, cy, it->pillText, leftX);
            x = leftX;
        }
        x -= gap;
    }
}

// Geometry helpers shared between render*() and handlePointer()
ui::Rect startMenuRect(int cw, int ch) {
    (void)ch;
    return {cw - 340, 110, 300, 496};
}

ui::Rect inventoryDrawerRect(int cw, int ch) {
    int w = 340;
    int h = std::min(760, ch - 172);
    return {cw - w - 24, 92, w, h};
}

ui::Rect inventorySellBtnRect(ui::Rect box) {
    return {box.x + 12, box.y + box.h - 114, box.w - 24, 42};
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

ui::Rect designDrawerRect(int cw, int ch) {
    int w = std::min(880, std::max(560, cw - 680));
    int h = std::min(616, ch - 230);
    int y = std::clamp((ch - h) / 2, 146, 190);
    return {cw - w - 24, y, w, h};
}

ui::Rect designRowRect(ui::Rect box, int rowIdx) {
    return {box.x + 16, box.y + 80 + rowIdx * (142 + 8), box.w - 32, 142};
}

ui::Rect shopModalRect(int cw, int ch) {
    int w = std::min(1440, cw - 80);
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
        const char* lbl = shopCategoryLabel(static_cast<ShopCategory>(t));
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

constexpr int kAvatarGalleryRowCount = 7;
constexpr int kAvatarSkinRowIdx = 7;
constexpr int kAvatarSaveRowIdx = 8;
constexpr int kAvatarTotalRowCount = 9;
constexpr int kAvatarRowGapPx = 8;
constexpr int kAvatarUnifiedRowH = 142;

// Right-pane order: Cabelo -> Olhos -> Boca -> Roupa -> Calca -> Sapato -> Acessorios
// Left preview pane: Cor da Pele (8 natural tones + HSL) -> Salvar Avatar
constexpr std::array<AvatarRowDef, kAvatarTotalRowCount> kAvatarRows = {{
    {AvatarRowKind::CategoryWithColor, "Cabelo",        "hair",      3, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Olhos",         "eye",       1, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryOnly,      "Boca",          "mouth",    -1, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Roupa",         "outfit",    4, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Calca",         "pants",     5, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Sapato",        "shoe",      6, kAvatarUnifiedRowH},
    {AvatarRowKind::CategoryWithColor, "Acessorios",    "accessory", 2, kAvatarUnifiedRowH},
    {AvatarRowKind::LeftSkinPanel,     "Cor da Pele",   "",          0, 0},
    {AvatarRowKind::SaveAction,        "Salvar Avatar", "",         -1, 0},
}};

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
        const int col = i % 4;
        const int row = i / 4;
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
    int dividerX;
    int colorX0;
    int colorW;
    int swW;
    int swH;
    int swGapX;
    int swGapY;
    ui::Rect hslBtn;
};

AvatarUnifiedRowLayout computeAvatarUnifiedRowLayout(ui::Rect rowR, int nOpts) {
    AvatarUnifiedRowLayout U{};
    U.stripY = rowR.y + 32;
    U.cardX0 = rowR.x + 12;
    U.cardH = 98;
    U.cardGap = 7;
    U.swW = 38;
    U.swH = 26;
    U.swGapX = 5;
    U.swGapY = 6;
    U.colorW = 8 * U.swW + 7 * U.swGapX; // 339px
    U.colorX0 = rowR.x + rowR.w - 12 - U.colorW;
    U.dividerX = U.colorX0 - 12;
    const int leftAvailW = std::max(100, (U.dividerX - 10) - U.cardX0); // 745px -> fits 7 x 100px + 6 x 7px = 742px!
    const int count = std::max(1, nOpts);
    U.cardW = std::min(100, std::max(56, (leftAvailW - (count - 1) * U.cardGap) / count));
    U.hslBtn = {U.colorX0, U.stripY + 66, U.colorW, 32};
    return U;
}

std::vector<const AvatarOptionSpec*> avatarOptionsForCategory(const std::string& cat) {
    std::vector<const AvatarOptionSpec*> out;
    for (const auto& opt : avatarOptionsCatalog()) {
        if (opt.category == cat) out.push_back(&opt);
    }
    return out;
}

int avatarRowTopY(int rowIdx) {
    int y = 0;
    const int lim = std::clamp(rowIdx, 0, kAvatarGalleryRowCount);
    for (int i = 0; i < lim; ++i) {
        y += kAvatarRows[static_cast<size_t>(i)].heightPx + kAvatarRowGapPx;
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
    if (cat == "outfit") return &cfg.outfitStyle;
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

void ensureAvatarRowInView(int rowIdx, int viewportH, int& scrollPx) {
    const int maxScroll = std::max(0, avatarGalleryTotalHeight() - viewportH);
    if (rowIdx >= 0 && rowIdx < kAvatarGalleryRowCount) {
        const int top = avatarRowTopY(rowIdx);
        const int bot = top + kAvatarRows[static_cast<size_t>(rowIdx)].heightPx;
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

ui::Rect cartModalRect(int cw, int ch) {
    int w = std::min(920, cw - 80);
    int h = std::min(640, ch - 160);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect trophyModalRect(int cw, int ch) {
    int w = std::min(1080, cw - 80);
    int h = std::min(660, ch - 160);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect unoModalRect(int cw, int ch) {
    int w = std::min(1180, cw - 80);
    int h = std::min(740, ch - 150);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect unoDeckRect(ui::Rect box) {
    return {box.x + box.w / 2 - 120, box.y + box.h / 2 - 114, 98, 138};
}

ui::Rect unoTopPileRect(ui::Rect box) {
    return {box.x + box.w / 2 + 22, box.y + box.h / 2 - 114, 98, 138};
}

ui::Rect unoSeatRect(ui::Rect box, int seat) {
    switch (seat) {
        case 1:  return {box.x + 28, box.y + box.h / 2 - 110, 200, 68};
        case 2:  return {box.x + box.w / 2 - 115, box.y + 56, 230, 66};
        case 3:  return {box.x + box.w - 228, box.y + box.h / 2 - 110, 200, 68};
        default: return {box.x + box.w / 2 - 42, box.y + box.h - 148, 84, 118};
    }
}

ui::Rect miniConsoleModalRect(int cw, int ch) {
    int w = std::min(640, cw - 80);
    int h = std::min(552, ch - 140);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect multiplayerModalRect(int cw, int ch) {
    int w = std::min(720, cw - 80);
    int h = std::min(440, ch - 180);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

ui::Rect settingsModalRect(int cw, int ch) {
    int w = std::min(900, cw - 80);
    int h = std::min(640, ch - 160);
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

float cameraTopLeftXForFocus(float focusWorldX, float screenFocusX, float zoom) {
    return focusWorldX - screenFocusX / std::max(0.25f, zoom);
}

float cameraTopLeftYForFocus(float focusWorldY, float screenFocusY, float zoom) {
    return focusWorldY - screenFocusY / std::max(0.25f, zoom);
}

std::vector<const FurnitureSpec*> filterShopItems(int tab) {
    std::vector<const FurnitureSpec*> out;
    const int clamped = std::clamp(tab, 0, kShopTabCount - 1);
    for (const auto& s : furnitureCatalog()) {
        if (clamped == 0 || static_cast<int>(furnitureShopCategory(s)) == clamped) {
            out.push_back(&s);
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
        case cards::CardColor::Red:    return "Vermelho";
        case cards::CardColor::Blue:   return "Azul";
        case cards::CardColor::Green:  return "Verde";
        case cards::CardColor::Yellow: return "Amarelo";
        case cards::CardColor::Wild:   return "Coringa";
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
    ui::Color base = unoCardColor(card.color);
    if (focused) {
        c.fillRect({box.x - 4, box.y - 4, box.w + 8, box.h + 8}, ui::rgba(253, 224, 71, 220), 14);
    }
    c.fillRect(box, ui::rgba(248, 250, 252), 11);
    ui::Rect inner{box.x + 4, box.y + 4, std::max(2, box.w - 8), std::max(2, box.h - 8)};
    c.fillRect(inner, base, 8);

    if (drawText && box.w >= 44) {
        // Center white/tinted oval badge
        ui::Rect badge{box.x + 10, box.y + box.h / 2 - 20, std::max(8, box.w - 20), 40};
        c.fillRect(badge, ui::rgba(255, 255, 255, 42), 12);

        std::string lbl = card.label();
        int px = (lbl.size() <= 2) ? 24 : 18;
        ui::Color ink = (card.color == cards::CardColor::Yellow) ? ui::rgba(15, 23, 42) : kTextPrimary;
        int lw = fonts.bold.measure(lbl, px);
        fonts.bold.draw(c, lbl, box.x + (box.w - lw) / 2, fonts.bold.centeredY(badge.y, badge.h, px), px, ink);

        // Corner mini label
        fonts.bold.draw(c, lbl, box.x + 9, box.y + 7, 13, ink);

        if (card.color == cards::CardColor::Wild && box.w >= 54) {
            // 4 color quadrants indicator at bottom of wild card
            int qx = box.x + box.w / 2 - 14;
            int qy = box.y + box.h - 22;
            c.fillRect({qx, qy, 13, 6}, ui::rgba(220, 38, 38), 2);
            c.fillRect({qx + 15, qy, 13, 6}, ui::rgba(37, 99, 235), 2);
            c.fillRect({qx, qy + 8, 13, 6}, ui::rgba(22, 163, 74), 2);
            c.fillRect({qx + 15, qy + 8, 13, 6}, ui::rgba(234, 179, 8), 2);
        }
    }

    if (dimUnplayable && !playable) {
        c.fillRect(box, ui::rgba(6, 10, 18, 135), 11);
    } else if (playable) {
        c.strokeRect(box, ui::rgba(255, 255, 255, 220), 2, 11);
    }
}

void drawUnoCardBack(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect box, bool drawText = true) {
    c.fillRect(box, ui::rgba(248, 250, 252), 11);
    ui::Rect inner{box.x + 4, box.y + 4, std::max(2, box.w - 8), std::max(2, box.h - 8)};
    c.fillRect(inner, ui::rgba(15, 23, 42), 8);
    c.strokeRect(inner, ui::rgba(220, 38, 38, 210), 2, 8);
    if (drawText && box.w >= 52) {
        const int uw = fonts.bold.measure("UNO", 20);
        fonts.bold.draw(c, "UNO", box.x + (box.w - uw) / 2, fonts.bold.centeredY(box.y, box.h, 20), 20, kDanger);
    }
}

std::string unoSeatNamePt(int seat) {
    return (seat == 0) ? "Voce" : ("Bot " + std::to_string(seat));
}

std::string unoSpecialCallout(const cards::UnoTurnEvent& ev) {
    if (ev.action != cards::UnoTurnAction::PlayCard && ev.action != cards::UnoTurnAction::DrawAndPlay) {
        return "";
    }
    switch (ev.card.type) {
        case cards::CardType::DrawTwo:      return "+2";
        case cards::CardType::WildDrawFour: return "+4";
        case cards::CardType::Skip:         return "SKIP";
        case cards::CardType::Reverse:      return "REV";
        case cards::CardType::WildChoice:   return "CORINGA";
        case cards::CardType::Number0_9:    return "";
    }
    return "";
}

std::string unoEventBannerTitle(const cards::UnoTurnEvent& ev) {
    const std::string actor = unoSeatNamePt(ev.actingPlayer);
    if (ev.action == cards::UnoTurnAction::DrawAndPass) {
        return actor + " comprou 1 carta e passou";
    }
    if (ev.action == cards::UnoTurnAction::PassNoCards) {
        return actor + " passou (monte vazio)";
    }
    const std::string verb = (ev.action == cards::UnoTurnAction::DrawAndPlay) ? " comprou e jogou " : " jogou ";
    std::string desc;
    if (ev.card.type == cards::CardType::WildChoice) {
        desc = std::string("Coringa -> ") + unoColorLabelPt(ev.activeColorAfter);
    } else if (ev.card.type == cards::CardType::WildDrawFour) {
        desc = std::string("+4 -> ") + unoColorLabelPt(ev.activeColorAfter);
    } else {
        desc = std::string(unoColorLabelPt(ev.activeColorAfter)) + " " + ev.card.label();
    }
    std::string title = actor + verb + desc;
    if (ev.drawPenaltyCount > 0 && ev.affectedPlayer >= 0) {
        title += " (" + unoSeatNamePt(ev.affectedPlayer) + " +" + std::to_string(ev.drawPenaltyCount) + ")";
    } else if (ev.skipped && ev.affectedPlayer >= 0) {
        title += " (" + unoSeatNamePt(ev.affectedPlayer) + " pulado)";
    } else if (ev.reversed) {
        title += " (Inverteu!)";
    }
    return title;
}

std::string unoNextPlayerSubtitle(int nextPlayer) {
    if (nextPlayer == 0) {
        return "Sua vez!";
    }
    if (nextPlayer > 0) {
        return "Proximo turno: Bot " + std::to_string(nextPlayer);
    }
    return "";
}

std::string generateP2pCode(uint64_t seedHint) {
    static constexpr char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"; // unambiguous chars
    constexpr uint32_t kLen = sizeof(kAlphabet) - 1;
    uint32_t s = static_cast<uint32_t>(seedHint ^ (seedHint >> 32) ^ 0x50534258u);
    if (s == 0) s = 0x13579BDFu;
    std::string code = "PSBX-";
    for (int i = 0; i < 4; ++i) {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        code += kAlphabet[s % kLen];
    }
    return code;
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
    resetUnoUiState(true);
}

void LoftScreen::open(const std::string& profilePath, const std::string& gamertag, bool online) {
    profilePath_ = profilePath;
    isOpened_ = true;
    wantsClose_ = false;
    mode_ = Mode::Explore;
    lastUpdateMs_ = 0;
    unoWinAwarded_ = false;
    unoMatch_.clear();
    pokerMatch_.clear();
    kartMatch_.clear();
    kartSettled_ = false;
    pokerSettled_ = false;
    pokerUi_ = cards::PokerUi{};
    toastText_.clear();
    toastUntilMs_ = 0;
    startMenuIdx_ = 0;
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
    tcgUi_.onlineBooster = {};
    tcgUi_.onlineSale = {};
    tcgUi_.beginVerifiedDuel = {};
    tcgUi_.finishVerifiedDuel = {};
    tcgMatch_.clear();
    waitingForAccount_ = false;
    waitingSinceMs_ = 0;
    welcomeToastPending_ = online;
    map_.resetDefault();
    if (!profilePath_.empty()) {
        map_.loadFromFile(profilePath_);
    }
    if (online && gamertag.empty()) {
        map_.wallet().gamertag.clear();
    } else if (!gamertag.empty()) {
        map_.wallet().gamertag = gamertag;
    }

    const bool clearedEntrance = !online && map_.clearSouthEntrance();
    avatar_.resetPosition((map_.width() / 2 + 0.5f) * map_.tileWidth(),
                          (map_.height() - 1.5f) * map_.tileHeight(), Facing::Up);
    cameraZoom_ = kNormalZoom;
    cameraX_ = cameraTopLeftXForFocus(12.5f * static_cast<float>(kTileSize), static_cast<float>(kVirtualW) * 0.5f, cameraZoom_);
    cameraY_ = cameraTopLeftYForFocus(5.4f * static_cast<float>(kTileSize),
                                      static_cast<float>(kTopBarH + (kVirtualH - kBottomHudH)) * 0.5f, cameraZoom_);

    savedRoomStyle_ = map_.roomStyle();
    draftRoomStyle_ = savedRoomStyle_;
    savedAvatarCfg_ = map_.avatarConfig();
    draftAvatarCfg_ = savedAvatarCfg_;
    unoWinAwarded_ = true;
    unoVerifiedGold_ = 0;
    resetUnoUiState(true);
    onlineAccount_ = online;
    waitingForAccount_ = online;
    if (online) {
        bindOnlineTcgCallbacks();
    }

    if (!online) {
        if (clearedEntrance && saveProfile())
            showToast("Entrada liberada. Móveis devolvidos ao inventário.");
        else
            showToast("Bem-vindo ao PSBox Loft!");
    }
}

void LoftScreen::applyOnlineSnapshot(const json::Value& snapshot) {
    onlineAccount_ = true;
    bindOnlineTcgCallbacks();
    const bool wasWaiting = waitingForAccount_;
    const int prevOnlineGold = onlineGold_;
    lastSnapshot_ = snapshot;
    waitingForAccount_ = snapshot.isNull();
    if (waitingForAccount_) {
        if (!wasWaiting) waitingSinceMs_ = lastUpdateMs_;
        onlineContents_.clear();
        onlineGold_ = 0;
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
    waitingSinceMs_ = 0;
    onlineGold_ = static_cast<int>(snapshot["gold"].asInt());
    map_.wallet().gold = onlineGold_;
    tcgUi_.syncExternalGold(onlineGold_);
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
                          snapshot["trophyShowcase"].dump() + snapshot["style"].dump() + snapshot["unlocks"].dump();
    if (contents == onlineContents_) {
        if (welcomeToastPending_) {
            welcomeToastPending_ = false;
            if (toastText_.empty()) showToast("Bem-vindo ao PSBox Loft!");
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
        else map_.unlockOption(kind == "outfit_color" ? "outfit" : kind, id);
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
    if (mode_ == Mode::TcgGame) tcgUi_.syncExternalProfile(map_.tcgProfile());
    if (!repairingEntrance_ && map_.clearSouthEntrance()) {
        repairingEntrance_ = true;
        if (saveProfile())
            showToast("Entrada liberada. Móveis devolvidos ao inventário.");
        else
            map_.clearSouthEntrance(); // Keep this visit playable when the NAS rejects the write.
        repairingEntrance_ = false;
    }
    if (welcomeToastPending_) {
        welcomeToastPending_ = false;
        if (toastText_.empty()) {
            showToast("Bem-vindo ao PSBox Loft!");
        }
    }
}

void LoftScreen::close() {
    isOpened_ = false;
    wantsClose_ = false;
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

json::Value LoftScreen::editableState() const {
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
        if (item.usesLeft >= 0) row.set("usesLeft", item.usesLeft);
        if (item.closed) row.set("closed", true);
        placements.push(std::move(row));
    }
    state.set("placements", std::move(placements));
    const auto& room = map_.roomStyle();
    auto style = json::Value::object();
    style.set("floorPattern", room.floorPattern);
    style.set("floorColor", int64_t(room.floorColor));
    style.set("wallPattern", room.wallPattern);
    style.set("wallColor", int64_t(room.wallColor));
    style.set("windowDecor", room.windowDecor);
    style.set("curtainColor", int64_t(room.curtainColor));
    style.set("roomLightOn", map_.wallet().roomLightOn);
    state.set("style", std::move(style));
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
    edit.set("revision", lastSnapshot_["revision"].asInt());
    committingOnlineEdit_ = true;
    auto reply = onlineWriter ? onlineWriter(std::move(edit)) : json::Value{};
    bool ok = reply.has("revision");
    onlineContents_.clear();
    applyOnlineSnapshot(ok ? reply : json::Value(lastSnapshot_));
    committingOnlineEdit_ = false;
    if (!ok) showToast("Alteração não confirmada pela NAS.");
    return ok;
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

bool LoftScreen::checkout(const std::vector<CartEntry>& cart) {
    if (!onlineAccount_) return map_.checkoutCart(cart);
    auto rows = json::Value::array();
    for (const auto& entry : cart) {
        auto row = json::Value::object();
        row.set("kind", entry.kind);
        row.set("key", entry.kind == "furn" ?
            encodeFurnitureVariantKey(entry.id, entry.primaryColor, entry.secondaryColor) : entry.id);
        row.set("qty", entry.qty);
        rows.push(std::move(row));
    }
    auto edit = json::Value::object();
    edit.set("cart", std::move(rows));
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
    local.wallet().p2pRoomCode = map_.wallet().p2pRoomCode;
    return local.saveToFile(profilePath_);
}

void LoftScreen::showToast(const std::string& msg, uint64_t durationMs) {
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
    if ((mode_ == Mode::UnoGame || mode_ == Mode::PokerGame || mode_ == Mode::KartGame || mode_ == Mode::TcgGame) &&
        m != mode_) {
        if (mode_ == Mode::TcgGame) {
            syncTcgState();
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
        shopItemIdx_ = 0;
        shopScrollOffset_ = 0;
    } else if (m == Mode::Cart) {
        cartFocusIdx_ = 0;
    } else if (m == Mode::TrophyWall) {
        trophySlotIdx_ = 0;
        trophyPoolIdx_ = 0;
    } else if (m == Mode::UnoGame) {
        if (uno_.getHand(0).empty() || uno_.isGameOver() || (onlineAccount_ && unoMatch_.empty())) {
            resetUnoUiState(true);
        } else {
            resetUnoUiState(false);
        }
        unoHandIdx_ = 0;
    } else if (m == Mode::PokerGame) {
        pokerUi_.setOnlineRewards(onlineAccount_);
        pokerUi_.beginVerifiedMatch = [this]() -> uint32_t {
            pokerMatch_.clear();
            pokerSettled_ = false;
            if (!onlineAccount_) return 0;
            uint32_t seed = 0;
            if (onlineWriter && lastSnapshot_["minigameRewards"].asBool(lastSnapshot_["pokerPilot"].asBool())) {
                auto start = json::Value::object();
                start.set("start", true);
                auto request = json::Value::object();
                request.set("poker", std::move(start));
                auto reply = onlineWriter(std::move(request));
                if (!reply["pokerMatch"].str().empty()) {
                    pokerMatch_ = reply["pokerMatch"].str();
                    applyOnlineSnapshot(reply);
                    seed = static_cast<uint32_t>(reply["pokerSeed"].asInt());
                }
            }
            if (seed == 0) showToast("Partida sem recompensa online.");
            return seed;
        };
        if (!pokerUi_.hasActiveMatch() || pokerUi_.engine().isMatchOver()) {
            const std::string pName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
            pokerUi_.startNewMatch(map_.avatarConfig(), pName);
        }
    } else if (m == Mode::KartGame) {
        kartUi_.setOnlineRewards(onlineAccount_);
        kartUi_.beginVerifiedCup = [this](kart::KartDifficulty difficulty) -> uint32_t {
            kartMatch_.clear();
            kartSettled_ = false;
            if (!onlineAccount_) return 0;
            uint32_t seed = 0;
            if (onlineWriter && lastSnapshot_["minigameRewards"].asBool(lastSnapshot_["pokerPilot"].asBool())) {
                auto start = json::Value::object();
                start.set("difficulty", static_cast<int>(difficulty));
                auto request = json::Value::object();
                request.set("kart", std::move(start));
                auto reply = onlineWriter(std::move(request));
                kartMatch_ = reply["kartMatch"].str();
                if (!kartMatch_.empty()) {
                    applyOnlineSnapshot(reply);
                    seed = static_cast<uint32_t>(reply["kartSeed"].asInt());
                }
            }
            if (seed == 0) showToast("Partida sem recompensa online.");
            return seed;
        };
        const std::string pName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
        const uint32_t seed = static_cast<uint32_t>(lastUpdateMs_ ^ (lastUpdateMs_ >> 32)) ^
                              static_cast<uint32_t>(map_.wallet().totalPlaySeconds * 2654435761u) ^
                              0x4B415254u;
        kartUi_.openMainMenu(map_.avatarConfig(), pName, seed, map_.kartStyle());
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
    } else if (m == Mode::Settings) {
        settingsFocusIdx_ = 0;
    }

    mode_ = m;
}

void LoftScreen::bindOnlineTcgCallbacks() {
    if (!onlineAccount_) return;
    tcgUi_.onlineSale = [this](const tcg::TcgCardVariantKey& card) {
        return sellOnlineItem("card", card.cardId + (card.fullArt ? "@fullart" : card.foil ? "@foil" : ""));
    };
    tcgUi_.beginVerifiedDuel = [this](tcg::TcgAiTier tier, const tcg::TcgDeck& deck) -> uint32_t {
        tcgMatch_.clear();
        if (!onlineAccount_) return 0;
        uint32_t seed = 0;
        if (onlineWriter && lastSnapshot_["minigameRewards"].asBool(lastSnapshot_["pokerPilot"].asBool())) {
            auto keys = json::Value::array();
            for (const auto& card : deck.cards)
                keys.push(card.cardId + (card.fullArt ? "@fullart" : card.foil ? "@foil" : ""));
            auto start = json::Value::object();
            start.set("tier", static_cast<int>(tier));
            start.set("deck", std::move(keys));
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
            showToast("Partida sem recompensa online.");
            tcgUi_.showExternalNotice("Partida sem recompensa online.", 3.5f);
        }
        return seed;
    };
    tcgUi_.finishVerifiedDuel = [this](const json::Value& moves) {
        if (!onlineWriter || tcgMatch_.empty()) return 0;
        auto submission = json::Value::object();
        submission.set("match", tcgMatch_);
        submission.set("moves", moves);
        auto request = json::Value::object();
        request.set("tcg", std::move(submission));
        const auto reply = onlineWriter(std::move(request));
        if (!reply.has("tcgReward")) {
            showToast("Resultado do TCG não confirmado pela NAS.");
            return 0;
        }
        applyOnlineSnapshot(reply);
        return static_cast<int>(reply["tcgReward"].asInt());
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
}

void LoftScreen::openTcgQuickAlbum() {
    const std::string pName = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
    bindOnlineTcgCallbacks();
    tcgUi_.openQuickAlbumAndDeck(map_.tcgProfile(), displayedGold(), pName);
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
            showToast("Design do Loft salvo!");
        setMode(Mode::Explore);
        return;
    }
    if (unowned.size() == 1) {
        previewKind_ = unowned[0].kind;
        previewItemId_ = unowned[0].id;
        previewFromDesign_ = true;
        previewPrimaryColor_ = 0;
        previewSecondaryColor_ = 0;
        previewColorRow_ = 0;
        previewColorCol_ = 0;
        previewRot_ = 0;
        colorPickerOpen_ = false;
        mode_ = Mode::ShopPreview;
        return;
    }
    cart_ = std::move(unowned);
    cartReturnMode_ = Mode::Design;
    cartFocusIdx_ = 0;
    mode_ = Mode::Cart;
}

void LoftScreen::openAvatarEditorMode() {
    savedAvatarCfg_ = map_.avatarConfig();
    draftAvatarCfg_ = savedAvatarCfg_;
    previewFacing_ = Facing::Down;
    avatarSectionIdx_ = 0; // Focus first right-pane category (Cabelo)
    avatarColIdx_ = avatarEquippedColForRow(draftAvatarCfg_, avatarSectionIdx_, false);
    avatarScrollOffset_ = 0;
    colorPickerOpen_ = false;
    colorPickerRow_ = 0;
    mode_ = Mode::AvatarEditor;
}

void LoftScreen::cancelAvatarEditorMode() {
    colorPickerOpen_ = false;
    draftAvatarCfg_ = savedAvatarCfg_;
    setMode(Mode::Explore);
}

void LoftScreen::commitAvatarOrOpenCart() {
    auto unowned = map_.unownedInAvatarConfig(draftAvatarCfg_);
    if (unowned.empty()) {
        map_.avatarConfig() = draftAvatarCfg_;
        savedAvatarCfg_ = draftAvatarCfg_;
        if (saveProfile())
            showToast("Avatar salvo!");
        setMode(Mode::Explore);
        return;
    }
    cart_ = std::move(unowned);
    cartReturnMode_ = Mode::AvatarEditor;
    cartFocusIdx_ = 0;
    mode_ = Mode::Cart;
}

bool LoftScreen::interactNearest() {
    // 0. If seated on a single-seat stool/chair (never a sofa!) adjacent to a table with a game,
    //    pressing [X] launches the table's game even if a rotatable chair is facing away!
    if (avatar_.isSitting()) {
        const PlacedItem* seat = map_.findPlacedByUid(avatar_.sittingOnUid());
        if (seat && isSingleSeatId(seat->catalogId)) {
            const StoolTuckTiles tuck = computeStoolTuckTiles(*seat, map_);
            const float seatWx = (static_cast<float>(seat->tx) + 0.5f + tuck.dx) * static_cast<float>(kTileSize);
            const float seatWy = (static_cast<float>(seat->ty) + 0.5f + tuck.dy) * static_cast<float>(kTileSize);
            const auto adj = map_.findAdjacentRoundTableSide(seatWx, seatWy);
            if (!adj.tableUid.empty() && !adj.gameCatalogId.empty()) {
                if (adj.gameCatalogId == "game_uno") {
                    setMode(Mode::UnoGame);
                } else if (adj.gameCatalogId == "game_poker") {
                    setMode(Mode::PokerGame);
                } else if (adj.gameCatalogId == "game_tcg") {
                    setMode(Mode::TcgGame);
                }
                return true;
            }
            for (const auto& tbl : map_.placedItems()) {
                if (tbl.onSurface || tbl.catalogId != "table_tcg") continue;
                const auto [tw, th] = rotatedItemDims(tbl.catalogId, tbl.rot);
                const float cx = (static_cast<float>(tbl.tx) + static_cast<float>(tw) * 0.5f) * static_cast<float>(kTileSize);
                const float cy = (static_cast<float>(tbl.ty) + static_cast<float>(th) * 0.5f) * static_cast<float>(kTileSize);
                if (std::abs(seatWx - cx) <= 2.85f * static_cast<float>(kTileSize) &&
                    std::abs(seatWy - cy) <= 2.45f * static_cast<float>(kTileSize)) {
                    setMode(Mode::TcgGame);
                    return true;
                }
            }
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

    // 1. TV: wall TVs toggle ON/OFF (dynamic lighting + screen glow); legacy tv_console exits back to library
    if (isWallTvId(catalogId)) {
        if (PlacedItem* mut = map_.findPlacedByUid(uid)) {
            mut->usesLeft = (mut->usesLeft > 0) ? 0 : 1;
            if (saveProfile())
                showToast(mut->usesLeft > 0 ? "TV ligada!" : "TV desligada!");
        }
        return true;
    }
    if (catalogId == "tv_console") {
        saveProfile();
        wantsClose_ = true;
        return true;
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
                    showToast(closedNow ? (isBlinds ? "Persiana fechada!" : "Cortina fechada!")
                                        : (isBlinds ? "Persiana aberta!" : "Cortina aberta!"));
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
                    showToast("Luminária Neon: Ciclo RGB");
            } else {
                const auto& chosen = pal[static_cast<size_t>(nextMode - 1)];
                mut->primaryColor = chosen.color;
                if (saveProfile())
                    showToast(std::string("Luminária Neon: ") + chosen.name);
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

    // 3. Card Games placed on Modular Round Tables
    if (isCardGameId(catalogId)) {
        if (catalogId == "game_uno") {
            setMode(Mode::UnoGame);
        } else if (catalogId == "game_poker") {
            setMode(Mode::PokerGame);
        } else if (catalogId == "game_tcg") {
            setMode(Mode::TcgGame);
        }
        return true;
    }

    // 3b. Dedicated TCG Table, Arcade & Mini Console Minigames
    if (catalogId == "table_tcg") {
        setMode(Mode::TcgGame);
        return true;
    }
    if (catalogId == "arcade_kart") {
        setMode(Mode::KartGame);
        return true;
    }
    if (catalogId == "mini_console") {
        setMode(Mode::MiniConsoleMenu);
        return true;
    }
    if (spec->isMinigame) {
        if (catalogId == "game_poker") {
            setMode(Mode::PokerGame);
        } else if (catalogId == "game_uno") {
            setMode(Mode::UnoGame);
        } else if (catalogId == "game_tcg" || catalogId == "table_tcg") {
            setMode(Mode::TcgGame);
        } else {
            setMode(Mode::MiniConsoleMenu);
        }
        return true;
    }

    // 4. Fridge / Fridge Slim (dispenses random free chilled drink from the 12 drink_* catalog items directly to hand)
    if (isFridgeId(catalogId)) {
        if (avatar_.heldConsumable().active() && avatar_.heldConsumable().kind == "drink") {
            showToast("Termine primeiro o que ja esta na sua mao!");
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
            showToast("Termine primeiro o que ja esta na sua mao!");
            return true;
        }
        const std::string verb = (drinkSpec && !drinkSpec->consumable.verb.empty())
                                     ? drinkSpec->consumable.verb
                                     : std::string("uma bebida gelada");
        showToast("Voce pegou " + verb + " no frigobar!");
        return true;
    }

    // 5. Consumable food/drink placed on table/counter
    if (spec->consumable.enabled) {
        if (!avatar_.tryHoldConsumable(catalogId, spec->consumable.kind, spec->consumable.color)) {
            showToast("Termine primeiro o que ja esta na sua mao!");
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
            const std::string verb = spec->consumable.verb.empty() ? spec->name : spec->consumable.verb;
            showToast("Voce pegou " + verb + "! (" + std::to_string(remain) +
                      (remain == 1 ? " restante)" : " restantes)"));
        } else {
            showToast("Voce pegou a ultima porcao de " + spec->name + "!");
        }
        return true;
    }

    // 6. Sofa, Stool & Chair seating
    if (spec->seatCount > 0) {
        if (avatar_.sitOnSofa(*found)) {
            if (isSingleSeatId(catalogId)) {
                const StoolTuckTiles tuck = computeStoolTuckTiles(*found, map_);
                const float seatWx = (static_cast<float>(found->tx) + 0.5f + tuck.dx) * static_cast<float>(kTileSize);
                const float seatWy = (static_cast<float>(found->ty) + 0.5f + tuck.dy) * static_cast<float>(kTileSize);
                const auto adj = map_.findAdjacentRoundTableSide(seatWx, seatWy);
                if (!adj.tableUid.empty()) {
                    // Backrest-less stools face the table automatically; rotatable chairs preserve their backrest facing.
                    if (isStoolId(catalogId)) {
                        avatar_.setFacing(adj.faceTable);
                    }
                    if (!adj.gameCatalogId.empty()) {
                        const FurnitureSpec* gSpec = findFurnitureSpec(adj.gameCatalogId);
                        const std::string gName = gSpec ? gSpec->name : std::string("o jogo");
                        showToast("Sentado! Aperte X para jogar " + gName + " ou mova para levantar.");
                        return true;
                    }
                }
                for (const auto& tbl : map_.placedItems()) {
                    if (tbl.onSurface || tbl.catalogId != "table_tcg") continue;
                    const auto [tw, th] = rotatedItemDims(tbl.catalogId, tbl.rot);
                    const float cx = (static_cast<float>(tbl.tx) + static_cast<float>(tw) * 0.5f) * static_cast<float>(kTileSize);
                    const float cy = (static_cast<float>(tbl.ty) + static_cast<float>(th) * 0.5f) * static_cast<float>(kTileSize);
                    if (std::abs(seatWx - cx) <= 2.85f * static_cast<float>(kTileSize) &&
                        std::abs(seatWy - cy) <= 2.45f * static_cast<float>(kTileSize)) {
                        if (isStoolId(catalogId)) {
                            const float dx = seatWx - cx;
                            const float dy = seatWy - cy;
                            avatar_.setFacing(std::abs(dy) >= std::abs(dx)
                                                  ? (dy < 0.0f ? Facing::Down : Facing::Up)
                                                  : (dx < 0.0f ? Facing::Right : Facing::Left));
                        }
                        showToast(tcg::tcgText("Sentado! Aperte [X] para jogar PSBox TCG ou mova para levantar."));
                        return true;
                    }
                }
            }
            showToast("Sentado! Mova para levantar.");
            return true;
        }
        return false;
    }

    if (spec->light.enabled) {
        showToast(spec->name);
        return true;
    }

    return false;
}

bool LoftScreen::pickupNearestInInventoryMode() {
    const PlacedItem* item = avatar_.checkInteraction(map_, false);
    if (!item) {
        item = map_.findNearbyItem(avatar_.x(), avatar_.y(), false);
    }
    if (!item) {
        showToast("Nenhum movel proximo para recolher.");
        return false;
    }

    if (onlineAccount_) {
        auto hasPartialConsumable = [&](const PlacedItem& p) {
            const FurnitureSpec* s = findFurnitureSpec(p.catalogId);
            return s && s->consumable.enabled && p.usesLeft > 0 && p.usesLeft < s->consumable.maxUses;
        };
        bool blocked = hasPartialConsumable(*item);
        if (!blocked) {
            for (const auto& other : map_.placedItems()) {
                if (other.onSurface && other.parentUid == item->uid && hasPartialConsumable(other)) {
                    blocked = true;
                    break;
                }
            }
        }
        if (blocked) {
            showToast("Termine de consumir na mesa antes de guardar!");
            return false;
        }
    }

    const std::string uid = item->uid;
    const std::string catalogId = item->catalogId;
    const std::string variantKey = encodeFurnitureVariantKey(
        item->catalogId, item->primaryColor, item->secondaryColor, item->usesLeft);
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    const std::string name = spec ? spec->name : catalogId;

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

    if (saveProfile())
        showToast("Recolhido ao inventario: " + name);
    return true;
}

void LoftScreen::awardUnoVictoryIfNeeded() {
    if (!uno_.isGameOver() || unoWinAwarded_) return;
    unoWinAwarded_ = true;
    if (onlineAccount_) {
        if (unoMatch_.empty() || !onlineWriter) return;
        auto submission = json::Value::object();
        submission.set("match", unoMatch_);
        submission.set("moves", unoMoves_);
        auto request = json::Value::object();
        request.set("uno", std::move(submission));
        auto reply = onlineWriter(std::move(request));
        if (!reply.has("unoReward")) {
            showToast("Resultado do UNO não confirmado pela NAS.");
            return;
        }
        unoVerifiedGold_ = static_cast<int>(reply["unoReward"].asInt());
        applyOnlineSnapshot(reply);
        if (unoVerifiedGold_ > 0) showToast("Voce venceu o UNO! (+" + std::to_string(unoVerifiedGold_) + " Gold)");
    } else {
        if (uno_.winner() != 0) return;
        map_.awardMinigameWinGold(kMinigameWinGold, "PSBox Cards (UNO)");
        if (saveProfile())
            showToast("Voce venceu o UNO! (+5 Gold)");
    }
}

void LoftScreen::awardPokerVictoryIfNeeded() {
    if (onlineAccount_) {
        if (!pokerUi_.engine().isMatchOver() || pokerSettled_ || pokerMatch_.empty() || !onlineWriter) return;
        pokerSettled_ = true;
        auto moves = json::Value::array();
        for (const auto& action : pokerUi_.replayMoves()) {
            auto row = json::Value::array();
            row.push(action.type == cards::PokerActionType::NextHand ? -1 : static_cast<int>(action.type));
            row.push(action.amount);
            moves.push(std::move(row));
        }
        auto submission = json::Value::object();
        submission.set("match", pokerMatch_);
        submission.set("moves", std::move(moves));
        auto request = json::Value::object();
        request.set("poker", std::move(submission));
        const auto reply = onlineWriter(std::move(request));
        if (!reply.has("pokerReward")) {
            showToast("Resultado do Poker não confirmado pela NAS.");
            return;
        }
        applyOnlineSnapshot(reply);
        pokerUi_.setVerifiedReward(static_cast<int>(reply["pokerReward"].asInt()));
        if (reply["pokerReward"].asInt() > 0)
            showToast("Voce venceu o Poker! (+5 Gold)");
        return;
    }
    int winGold = 0;
    if (pokerUi_.consumePendingWinGold(winGold)) {
        map_.awardMinigameWinGold(winGold, "PSBox Poker (Texas Hold'em)");
        if (saveProfile())
            showToast("Voce venceu o Poker! (+5 Gold)");
    }
}

void LoftScreen::awardKartVictoryIfNeeded() {
    if (onlineAccount_) {
        if (!kartUi_.engine().isCupComplete() || kartSettled_ || kartMatch_.empty() || !onlineWriter) return;
        kartSettled_ = true;
        auto submission = json::Value::object();
        submission.set("match", kartMatch_);
        submission.set("replay", kartUi_.serializedReplay());
        auto request = json::Value::object();
        request.set("kart", std::move(submission));
        const auto reply = onlineWriter(std::move(request));
        if (!reply.has("kartReward")) {
            showToast("Resultado do Kart não confirmado pela NAS.");
            return;
        }
        applyOnlineSnapshot(reply);
        const int gold = static_cast<int>(reply["kartReward"].asInt());
        kartUi_.setVerifiedReward(gold);
        if (gold > 0) showToast("Copa PSBox Kart: +" + std::to_string(gold) + " Gold");
        return;
    }
    int winGold = 0;
    if (kartUi_.consumePendingWinGold(winGold)) {
        const auto& race = kartUi_.engine();
        const std::string result = "Copa PSBox Kart " + std::string(kart::difficultyLabel(race.difficulty())) +
                                   " • " + std::to_string(race.playerKart().cupRank) + "º lugar";
        map_.applyGoldDelta(winGold, result);
        if (saveProfile())
            showToast(result + " (+" + std::to_string(winGold) + " PSBox Gold)");
    }
}

void LoftScreen::syncTcgState() {
    bool dirty = false;
    int delta = 0;
    std::string desc;
    while (tcgUi_.consumeGoldDelta(delta, desc)) {
        if (map_.applyGoldDelta(delta, desc)) {
            dirty = true;
        }
    }
    tcg::TcgProfile updated;
    if (tcgUi_.consumeProfileDirty(updated)) {
        map_.tcgProfile() = std::move(updated);
        dirty = true;
    }
    tcgUi_.syncExternalGold(displayedGold());
    tcgUi_.setP2pRoomCode(map_.wallet().p2pRoomCode);
    if (dirty) {
        saveProfile();
    }
}

void LoftScreen::resetUnoUiState(bool startNew) {
    if (startNew) {
        awardUnoVictoryIfNeeded();
        unoMatch_.clear();
        unoMoves_ = json::Value::array();
        if (onlineAccount_ && onlineWriter) {
            auto start = json::Value::object();
            start.set("start", true);
            auto request = json::Value::object();
            request.set("uno", std::move(start));
            auto reply = onlineWriter(std::move(request));
            unoMatch_ = reply["unoMatch"].str();
            if (!unoMatch_.empty()) {
                uno_ = cards::UnoEngine(static_cast<uint32_t>(reply["unoSeed"].asInt()));
                applyOnlineSnapshot(reply);
            } else {
                uno_.startNewGame(4);
                showToast("Partida de UNO sem recompensa online.");
            }
        } else {
            uno_.startNewGame(4);
        }
        unoWinAwarded_ = false;
        unoVerifiedGold_ = 0;
        unoHandIdx_ = 0;
    }
    unoAnim_ = UnoAnimState{};
    unoAnim_.phase = UnoAnimPhase::Idle;
    unoAnim_.displayTopCard = uno_.topCard();
    unoAnim_.displayActiveColor = uno_.activeColor();
    unoAnim_.highlightedSeat = uno_.isGameOver() ? std::max(0, uno_.winner()) : uno_.currentPlayer();
    if (uno_.isGameOver()) {
        unoAnim_.bannerTitle = (uno_.winner() == 0)
                                   ? "Voce venceu o UNO!"
                                   : ("Bot " + std::to_string(uno_.winner()) + " venceu o UNO!");
        unoAnim_.bannerSubtitle = "Aperte [X] ou [Triangulo] para Nova Partida";
        unoAnim_.bannerAccent = (uno_.winner() == 0) ? kGold : kDanger;
    } else if (uno_.currentPlayer() > 0) {
        beginUnoTurnLeadIn(uno_.currentPlayer());
    } else {
        unoAnim_.bannerTitle = "Sua vez!";
        unoAnim_.bannerSubtitle = "Escolha uma carta compativel ou compre do monte.";
        unoAnim_.bannerAccent = kEmerald;
    }
}

void LoftScreen::beginUnoTurnLeadIn(int botPlayer) {
    constexpr float kUnoTurnLeadInSec = 0.28f;
    unoAnim_.phase = UnoAnimPhase::TurnLeadIn;
    unoAnim_.elapsedSec = 0.0f;
    unoAnim_.durationSec = kUnoTurnLeadInSec;
    unoAnim_.displayTopCard = uno_.topCard();
    unoAnim_.displayActiveColor = uno_.activeColor();
    unoAnim_.highlightedSeat = botPlayer;
    unoAnim_.hasCustomStartRect = false;
    unoAnim_.bannerTitle = "Vez de Bot " + std::to_string(botPlayer);
    unoAnim_.bannerSubtitle = "Analisando jogada...";
    unoAnim_.bannerAccent = unoCardColor(unoAnim_.displayActiveColor);
}

void LoftScreen::updateUnoAnimation(float dt) {
    constexpr float kUnoBotPlayFlightSec = 0.50f;
    constexpr float kUnoBotDrawFlightSec = 0.40f;
    constexpr float kUnoTurnBannerSec = 0.48f;

    if (unoAnim_.phase == UnoAnimPhase::Idle) {
        if (!uno_.isGameOver() && uno_.currentPlayer() > 0) {
            beginUnoTurnLeadIn(uno_.currentPlayer());
        } else if (uno_.isGameOver()) {
            awardUnoVictoryIfNeeded();
        }
        return;
    }

    if (unoAnim_.phase == UnoAnimPhase::TurnLeadIn) {
        unoAnim_.elapsedSec += dt;
        if (unoAnim_.elapsedSec >= unoAnim_.durationSec) {
            const cards::Card prevTop = uno_.topCard();
            const cards::CardColor prevCol = uno_.activeColor();
            cards::UnoTurnEvent ev{};
            if (uno_.stepBotTurn(ev)) {
                unoAnim_.event = ev;
                unoAnim_.hasCustomStartRect = false;
                if (ev.action == cards::UnoTurnAction::PassNoCards) {
                    unoAnim_.phase = UnoAnimPhase::TurnBanner;
                    unoAnim_.elapsedSec = 0.0f;
                    unoAnim_.durationSec = kUnoTurnBannerSec;
                    unoAnim_.displayTopCard = uno_.topCard();
                    unoAnim_.displayActiveColor = uno_.activeColor();
                    unoAnim_.highlightedSeat = (ev.nextPlayer >= 0) ? ev.nextPlayer : ev.actingPlayer;
                    unoAnim_.bannerTitle = unoEventBannerTitle(ev);
                    unoAnim_.bannerSubtitle = unoNextPlayerSubtitle(ev.nextPlayer);
                    unoAnim_.bannerAccent = kBorderMuted;
                } else {
                    unoAnim_.phase = UnoAnimPhase::CardFlight;
                    unoAnim_.elapsedSec = 0.0f;
                    unoAnim_.durationSec = (ev.action == cards::UnoTurnAction::DrawAndPass)
                                               ? kUnoBotDrawFlightSec
                                               : kUnoBotPlayFlightSec;
                    unoAnim_.displayTopCard = prevTop;
                    unoAnim_.displayActiveColor = prevCol;
                    unoAnim_.highlightedSeat = ev.actingPlayer;
                    unoAnim_.bannerTitle = (ev.action == cards::UnoTurnAction::DrawAndPass)
                                               ? (unoSeatNamePt(ev.actingPlayer) + " comprando carta...")
                                               : (unoSeatNamePt(ev.actingPlayer) + " jogando carta...");
                    unoAnim_.bannerSubtitle.clear();
                    unoAnim_.bannerAccent = unoCardColor(ev.activeColorAfter);
                }
            } else {
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
            }
        }
        return;
    }

    if (unoAnim_.phase == UnoAnimPhase::CardFlight) {
        unoAnim_.elapsedSec += dt;
        if (unoAnim_.elapsedSec >= unoAnim_.durationSec) {
            unoAnim_.displayTopCard = uno_.topCard();
            unoAnim_.displayActiveColor = uno_.activeColor();
            unoAnim_.hasCustomStartRect = false;
            if (unoAnim_.event.gameOver || uno_.isGameOver()) {
                awardUnoVictoryIfNeeded();
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
                const int winSeat = (uno_.winner() >= 0) ? uno_.winner() : unoAnim_.event.winner;
                unoAnim_.highlightedSeat = std::max(0, winSeat);
                unoAnim_.bannerTitle = (winSeat == 0)
                                           ? "Voce venceu o UNO!"
                                           : ("Bot " + std::to_string(winSeat) + " venceu o UNO!");
                unoAnim_.bannerSubtitle = "Aperte [X] ou [Triangulo] para Nova Partida";
                unoAnim_.bannerAccent = (winSeat == 0) ? kGold : kDanger;
            } else {
                unoAnim_.phase = UnoAnimPhase::TurnBanner;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = kUnoTurnBannerSec;
                unoAnim_.highlightedSeat = std::max(0, unoAnim_.event.nextPlayer);
                unoAnim_.bannerTitle = unoEventBannerTitle(unoAnim_.event);
                unoAnim_.bannerSubtitle = unoNextPlayerSubtitle(unoAnim_.event.nextPlayer);
                unoAnim_.bannerAccent = (unoAnim_.event.nextPlayer == 0)
                                            ? kEmerald
                                            : unoCardColor(unoAnim_.displayActiveColor);
            }
        }
        return;
    }

    if (unoAnim_.phase == UnoAnimPhase::TurnBanner) {
        unoAnim_.elapsedSec += dt;
        if (unoAnim_.elapsedSec >= unoAnim_.durationSec) {
            if (uno_.isGameOver()) {
                awardUnoVictoryIfNeeded();
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
            } else if (uno_.currentPlayer() > 0) {
                beginUnoTurnLeadIn(uno_.currentPlayer());
            } else {
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
                unoAnim_.highlightedSeat = 0;
                unoAnim_.bannerTitle = "Sua vez!";
                unoAnim_.bannerSubtitle = "Escolha uma carta compativel ou compre do monte.";
                unoAnim_.bannerAccent = kEmerald;
            }
        }
    }
}

void LoftScreen::fastForwardUnoAnimation() {
    if (unoAnim_.phase != UnoAnimPhase::Idle) {
        unoAnim_.elapsedSec = unoAnim_.durationSec;
        updateUnoAnimation(0.001f);
    } else if (!uno_.isGameOver() && uno_.currentPlayer() > 0) {
        beginUnoTurnLeadIn(uno_.currentPlayer());
        unoAnim_.elapsedSec = unoAnim_.durationSec;
        updateUnoAnimation(0.001f);
    }
}

void LoftScreen::update(uint64_t nowMs) {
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

    if (dt > 0.0f) {
        // Tick consumable/emote/walk-grace timers without wiping active walk animation phase
        avatar_.tickPassive(dt);

        // Smooth camera zoom and pan (cameraX_/cameraY_ are top-left world coords in LoftRenderer)
        const float targetZoom = (mode_ == Mode::Design) ? kDesignModeZoom
                               : ((mode_ == Mode::Inventory) ? kDesignZoom : kNormalZoom);
        const float alpha = 1.0f - std::exp(-8.0f * dt);
        cameraZoom_ += (targetZoom - cameraZoom_) * alpha;

        float focusWorldX = 12.5f * static_cast<float>(kTileSize);
        float focusWorldY = 5.4f * static_cast<float>(kTileSize);
        float screenFocusX = static_cast<float>(kVirtualW) * 0.5f;
        float screenFocusY = static_cast<float>(kTopBarH + (kVirtualH - kBottomHudH)) * 0.5f;

        if (mode_ == Mode::Design) {
            const ui::Rect drawer = designDrawerRect(kVirtualW, kVirtualH);
            screenFocusX = static_cast<float>(drawer.x) * 0.5f;
        } else if (mode_ == Mode::Inventory) {
            const ui::Rect drawer = inventoryDrawerRect(kVirtualW, kVirtualH);
            screenFocusX = static_cast<float>(drawer.x) * 0.5f;
        }

        const float targetCamX = cameraTopLeftXForFocus(focusWorldX, screenFocusX, cameraZoom_);
        const float targetCamY = cameraTopLeftYForFocus(focusWorldY, screenFocusY, cameraZoom_);
        cameraX_ += (targetCamX - cameraX_) * alpha;
        cameraY_ += (targetCamY - cameraY_) * alpha;
    }

    if (mode_ == Mode::UnoGame) {
        updateUnoAnimation(dt);
    } else if (mode_ == Mode::PokerGame) {
        pokerUi_.update(dt);
        awardPokerVictoryIfNeeded();
    } else if (mode_ == Mode::KartGame) {
        kartUi_.update(dt);
        KartStyle updatedStyle;
        if (kartUi_.consumeStyleChanged(updatedStyle)) {
            map_.kartStyle() = updatedStyle;
            saveProfile();
        }
        awardKartVictoryIfNeeded();
    } else if (mode_ == Mode::TcgGame) {
        tcgUi_.update(dt);
        syncTcgState();
    }
}

bool LoftScreen::handleInput(const ui::NavInput& nav) {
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

    switch (mode_) {
        case Mode::Explore: {
            const bool hasMove = nav.up || nav.down || nav.left || nav.right ||
                                 std::abs(nav.stickX) > 0.05f || std::abs(nav.stickY) > 0.05f ||
                                 std::abs(nav.rawLX) >= 0.25f || std::abs(nav.rawLY) >= 0.25f;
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
                    avatar_.update(moveDt, nav, map_);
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
            if (nav.triangle) {
                std::vector<const AvatarOptionSpec*> unlockedEmotes;
                for (const auto& opt : avatarOptionsCatalog()) {
                    if (opt.category == "emote" && map_.isOptionUnlocked("emote", opt.id)) {
                        unlockedEmotes.push_back(&opt);
                    }
                }
                if (!unlockedEmotes.empty()) {
                    int idx = 0;
                    for (size_t i = 0; i < unlockedEmotes.size(); ++i) {
                        if (unlockedEmotes[i]->id == avatar_.activeEmote()) {
                            idx = static_cast<int>((i + 1) % unlockedEmotes.size());
                            break;
                        }
                    }
                    const auto* chosen = unlockedEmotes[static_cast<size_t>(idx)];
                    avatar_.triggerEmote(chosen->id, 3.5f);
                    showToast("Emote: " + chosen->name, 2000);
                } else {
                    avatar_.triggerEmote("wave", 3.5f);
                    showToast("Emote: Acenar", 2000);
                }
                break;
            }
            if (nav.back) {
                saveProfile();
                wantsClose_ = true;
                return true;
            }
            break;
        }

        case Mode::StartMenu: {
            if (nav.up) {
                startMenuIdx_ = (startMenuIdx_ + 7) % 8;
            } else if (nav.down) {
                startMenuIdx_ = (startMenuIdx_ + 1) % 8;
            } else if (nav.back || nav.options) {
                setMode(Mode::Explore);
            } else if (nav.accept) {
                switch (startMenuIdx_) {
                    case 0: setMode(Mode::Inventory); break;
                    case 1: setMode(Mode::Design); break;
                    case 2: setMode(Mode::Shop); break;
                    case 3: setMode(Mode::AvatarEditor); break;
                    case 4: setMode(Mode::Multiplayer); break;
                    case 5: setMode(Mode::Settings); break;
                    case 6: openTcgQuickAlbum(); break;
                    case 7:
                        saveProfile();
                        wantsClose_ = true;
                        return true;
                }
            }
            break;
        }

        case Mode::Inventory: {
            if (confirmSellOpen_) {
                const int refund = map_.sellRefundForInventoryKey(confirmSellKey_);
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
                                showToast("Vendido: " + (spec ? spec->name : catId) + " (+" + formatIntDots(earned) + " Gold)");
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
                    avatar_.update(moveDt, walkNav, map_);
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
                        showToast("Este item gratuito nao pode ser vendido.");
                    } else {
                        confirmSellOpen_ = true;
                        confirmSellKey_ = key;
                        confirmSellFocusBtn_ = 0; // Safe default: Cancelar
                    }
                } else if (nav.accept && !inv.empty()) {
                    carryingInventoryKey_ = inv[static_cast<size_t>(invFocusIdx_)].first;
                    decodeFurnitureVariantKey(carryingInventoryKey_, carryingCatalogId_,
                                              carryingPrimaryColor_, carryingSecondaryColor_,
                                              &carryingUsesLeft_);
                    carryingActive_ = true;
                    carryingRot_ = isChairId(carryingCatalogId_) ? 2 : 0;

                    auto [px, py] = avatar_.interactionProbePoint();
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
                    auto [rw, rh] = rotatedItemDims(carryingCatalogId_, rot);
                    outMinTy = (spec && spec->placement == PlacementType::Window) ? 1
                             : (spec && (spec->placement == PlacementType::Tall || spec->tabletop || isLampId(carryingCatalogId_))) ? 2 : 3;
                    outMaxTy = (spec && spec->placement == PlacementType::Window) ? 1
                             : (spec && spec->placement == PlacementType::Floor)
                                   ? std::max(outMinTy, kMapHeight - rh)
                                   : std::max(outMinTy, kMapHeight - 1 - rh);
                    outMaxTx = std::max(1, kMapWidth - 1 - rw);
                };
                int minTy = 3, maxTy = 11, maxTx = 23;
                computeCarryBounds(carryingRot_, minTy, maxTy, maxTx);

                const int prevTx = carryingTx_;
                const int prevTy = carryingTy_;
                if (nav.left)  carryingTx_ = std::max(1, carryingTx_ - 1);
                if (nav.right) carryingTx_ = std::min(maxTx, carryingTx_ + 1);
                if (nav.up)    carryingTy_ = std::max(minTy, carryingTy_ - 1);
                if (nav.down)  carryingTy_ = std::min(maxTy, carryingTy_ + 1);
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
                        showToast("Este movel nao gira.");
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
                        showToast("Este movel nao gira.");
                    }
                } else if (nav.accept) {
                    if (map_.placeFromInventory(carryingInventoryKey_, carryingTx_, carryingTy_, carryingRot_,
                                                avatar_.x(), avatar_.y())) {
                        const std::string placedName = spec ? spec->name : carryingCatalogId_;
                        carryingActive_ = false;
                        carryingInventoryKey_.clear();
                        carryingCatalogId_.clear();
                        carryingPrimaryColor_ = 0;
                        carryingSecondaryColor_ = 0;
                        carryingUsesLeft_ = -1;
                        if (saveProfile())
                            showToast("Posicionado: " + placedName);
                    } else {
                        showToast("Espaco ocupado ou invalido!");
                    }
                } else if (nav.back) {
                    carryingActive_ = false;
                    carryingInventoryKey_.clear();
                    carryingCatalogId_.clear();
                    carryingPrimaryColor_ = 0;
                    carryingSecondaryColor_ = 0;
                    carryingUsesLeft_ = -1;
                    showToast("Item mantido no inventario.");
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
                    if (ui::Color* dst = designColorPtrForSlot(draftRoomStyle_, colorPickerTargetSec_)) {
                        *dst = hslToRgb(colorPickerH_, colorPickerS_, colorPickerL_);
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

            auto wasInColorZone = [&]() -> bool {
                if (designSectionIdx_ < 0 || designSectionIdx_ >= kDesignCategoryRowCount) return false;
                const auto& def = kDesignRows[static_cast<size_t>(designSectionIdx_)];
                const int nOpts = static_cast<int>(designOptionsForKind(def.kind).size());
                return designColIdx_ >= nOpts;
            };

            if (nav.up) {
                const bool preferColor = wasInColorZone();
                designSectionIdx_ = (designSectionIdx_ + kDesignTotalRowCount - 1) % kDesignTotalRowCount;
                designColIdx_ = designEquippedColForRow(draftRoomStyle_, designSectionIdx_, preferColor);
            } else if (nav.down) {
                const bool preferColor = wasInColorZone();
                designSectionIdx_ = (designSectionIdx_ + 1) % kDesignTotalRowCount;
                designColIdx_ = designEquippedColForRow(draftRoomStyle_, designSectionIdx_, preferColor);
            } else if (nav.left || nav.right) {
                if (designSectionIdx_ >= 0 && designSectionIdx_ < kDesignCategoryRowCount) {
                    const int count = designItemCountForRow(designSectionIdx_);
                    const int delta = nav.right ? 1 : -1;
                    designColIdx_ = ((designColIdx_ + delta) % count + count) % count;
                    applyFocusedCell();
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
            auto items = filterShopItems(shopTab_);
            const int count = static_cast<int>(items.size());
            if (count > 0) {
                shopItemIdx_ = std::clamp(shopItemIdx_, 0, count - 1);
            } else {
                shopItemIdx_ = 0;
            }
            const ui::Rect box = shopModalRect(kVirtualW, kVirtualH);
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
                    name = fSpec->name;
                    cur = fSpec->currency;
                    buyC1 = (channels >= 1) ? previewPrimaryColor_ : 0;
                    buyC2 = (channels >= 2) ? previewSecondaryColor_ : 0;
                    price = furnitureCustomColorPrice(*fSpec, buyC1, buyC2);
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
                        name = ss->name;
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
                                    showToast("Comprado e design do Loft salvo!");
                                setMode(Mode::Explore);
                            } else {
                                if (saveProfile())
                                    showToast("Desbloqueado: " + name);
                                mode_ = Mode::Design;
                            }
                        } else {
                            if (saveProfile())
                                showToast("Comprado: " + name + " (+1 no inventario)");
                            mode_ = Mode::Shop;
                        }
                    } else {
                        showToast(onlineAccount_ ? "Compra não confirmada pela NAS." : "Gold insuficiente!");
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
                        if (std::string* field = avatarStyleFieldForCategory(draftAvatarCfg_, def.category)) {
                            *field = opts[static_cast<size_t>(avatarColIdx_)]->id;
                        }
                    } else if (def.kind == AvatarRowKind::CategoryWithColor) {
                        const int swIdx = avatarColIdx_ - nOpts;
                        if (swIdx >= 0 && swIdx < 16) {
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

            const ui::Rect modalBox = avatarModalRect(kVirtualW, kVirtualH);
            const int viewportH = modalBox.h - 90;

            auto wasInColorZone = [&]() -> bool {
                if (avatarSectionIdx_ < 0 || avatarSectionIdx_ >= kAvatarGalleryRowCount) return false;
                const auto& def = kAvatarRows[static_cast<size_t>(avatarSectionIdx_)];
                if (def.kind != AvatarRowKind::CategoryWithColor) return false;
                return avatarColIdx_ >= avatarOptionCountForRow(avatarSectionIdx_);
            };

            if (nav.up) {
                const bool preferColor = wasInColorZone();
                avatarSectionIdx_ = (avatarSectionIdx_ + kAvatarTotalRowCount - 1) % kAvatarTotalRowCount;
                avatarColIdx_ = avatarEquippedColForRow(draftAvatarCfg_, avatarSectionIdx_, preferColor);
                ensureAvatarRowInView(avatarSectionIdx_, viewportH, avatarScrollOffset_);
            } else if (nav.down) {
                const bool preferColor = wasInColorZone();
                avatarSectionIdx_ = (avatarSectionIdx_ + 1) % kAvatarTotalRowCount;
                avatarColIdx_ = avatarEquippedColForRow(draftAvatarCfg_, avatarSectionIdx_, preferColor);
                ensureAvatarRowInView(avatarSectionIdx_, viewportH, avatarScrollOffset_);
            } else if (nav.left || nav.right) {
                if (avatarSectionIdx_ != kAvatarSaveRowIdx) {
                    const int count = avatarItemCountForRow(avatarSectionIdx_);
                    const int delta = nav.right ? 1 : -1;
                    avatarColIdx_ = ((avatarColIdx_ + delta) % count + count) % count;
                    applyFocusedCell();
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
                if (cart_[static_cast<size_t>(cartFocusIdx_)].qty < 99) {
                    cart_[static_cast<size_t>(cartFocusIdx_)].qty += 1;
                }
            } else if ((nav.square || nav.triangle) && cartFocusIdx_ < n) {
                cart_.erase(cart_.begin() + cartFocusIdx_);
                if (cart_.empty()) {
                    cartFocusIdx_ = 0;
                } else {
                    cartFocusIdx_ = std::min(cartFocusIdx_, static_cast<int>(cart_.size()));
                }
                showToast("Item removido do carrinho.");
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
                                    showToast("Compra concluida e design salvo!");
                                setMode(Mode::Explore);
                            } else {
                                if (saveProfile())
                                    showToast("Itens comprados! Ajuste o restante no Design.");
                                mode_ = Mode::Design;
                            }
                        } else if (cartReturnMode_ == Mode::AvatarEditor) {
                            if (map_.unownedInAvatarConfig(draftAvatarCfg_).empty()) {
                                map_.avatarConfig() = draftAvatarCfg_;
                                savedAvatarCfg_ = draftAvatarCfg_;
                                if (saveProfile())
                                    showToast("Compra concluida e avatar salvo!");
                                setMode(Mode::Explore);
                            } else {
                                if (saveProfile())
                                    showToast("Itens comprados! Ajuste o restante no Avatar.");
                                mode_ = Mode::AvatarEditor;
                            }
                        } else {
                            if (saveProfile())
                                showToast("Compra concluida!");
                            setMode(cartReturnMode_);
                        }
                    } else {
                        showToast(onlineAccount_ ? "Compra não confirmada pela NAS." : "Saldo insuficiente de Gold!");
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
                    showToast("Pedestal #" + std::to_string(trophySlotIdx_ + 1) + " limpo.");
            } else if (nav.accept && poolCount > 0) {
                map_.trophyShowcase()[static_cast<size_t>(trophySlotIdx_)] = pool[static_cast<size_t>(trophyPoolIdx_)];
                if (saveProfile())
                    showToast("Trofeu salvo no pedestal #" + std::to_string(trophySlotIdx_ + 1) + "!");
            } else if (nav.back) {
                saveProfile();
                setMode(Mode::Explore);
            }
            break;
        }

        case Mode::UnoGame: {
            const auto& hand = uno_.getHand(0);
            const int handCount = static_cast<int>(hand.size());
            const int maxIdx = handCount; // handCount index = Draw Pile
            unoHandIdx_ = std::clamp(unoHandIdx_, 0, maxIdx);

            if (nav.triangle) {
                resetUnoUiState(true);
                showToast("Nova partida de UNO iniciada!");
                break;
            }
            if (nav.back) {
                setMode(Mode::Explore);
                break;
            }

            if (unoAnim_.phase == UnoAnimPhase::TurnBanner && !uno_.isGameOver() && uno_.currentPlayer() == 0 &&
                (nav.left || nav.right || nav.accept)) {
                // Non-blocking transition once it's Player 0's turn
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
                unoAnim_.highlightedSeat = 0;
            }

            if (uno_.isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle) {
                if (nav.accept) {
                    resetUnoUiState(true);
                    showToast("Nova partida de UNO iniciada!");
                }
                break;
            }

            if (unoAnim_.phase != UnoAnimPhase::Idle || uno_.currentPlayer() > 0) {
                if (nav.accept || nav.r1) {
                    fastForwardUnoAnimation();
                }
                break;
            }

            if (nav.left) {
                unoHandIdx_ = (unoHandIdx_ + maxIdx) % (maxIdx + 1);
            } else if (nav.right) {
                unoHandIdx_ = (unoHandIdx_ + 1) % (maxIdx + 1);
            } else if (nav.accept && uno_.currentPlayer() == 0) {
                const ui::Rect box = unoModalRect(kVirtualW, kVirtualH);
                const cards::Card prevTop = uno_.topCard();
                const cards::CardColor prevCol = uno_.activeColor();
                if (unoHandIdx_ == handCount) {
                    cards::UnoTurnEvent ev{};
                    uno_.drawCard(0, &ev);
                    if (!ev.valid) {
                        break;
                    }
                    if (!unoMatch_.empty()) {
                        auto move = json::Value::array();
                        move.push(-1);
                        move.push(0);
                        unoMoves_.push(std::move(move));
                    }
                    unoAnim_.event = ev;
                    unoAnim_.highlightedSeat = 0;
                    unoAnim_.hasCustomStartRect = false;
                    if (ev.action == cards::UnoTurnAction::PassNoCards) {
                        unoAnim_.phase = UnoAnimPhase::TurnBanner;
                        unoAnim_.elapsedSec = 0.0f;
                        unoAnim_.durationSec = 0.48f;
                        unoAnim_.displayTopCard = uno_.topCard();
                        unoAnim_.displayActiveColor = uno_.activeColor();
                        unoAnim_.highlightedSeat = (ev.nextPlayer >= 0) ? ev.nextPlayer : 0;
                        unoAnim_.bannerTitle = unoEventBannerTitle(ev);
                        unoAnim_.bannerSubtitle = unoNextPlayerSubtitle(ev.nextPlayer);
                        unoAnim_.bannerAccent = kBorderMuted;
                    } else {
                        unoAnim_.displayTopCard = prevTop;
                        unoAnim_.displayActiveColor = prevCol;
                        unoAnim_.phase = UnoAnimPhase::CardFlight;
                        unoAnim_.elapsedSec = 0.0f;
                        unoAnim_.durationSec = 0.26f;
                        unoAnim_.bannerTitle = "Voce comprou 1 carta";
                        unoAnim_.bannerSubtitle.clear();
                        unoAnim_.bannerAccent = kEmerald;
                    }
                } else if (uno_.canPlayCard(0, unoHandIdx_)) {
                    const int cardW = 84;
                    const int cardH = 118;
                    const int availW = box.w - 80;
                    const int step = (handCount <= 1) ? cardW
                                                      : std::min(cardW + 10, (availW - cardW) / std::max(1, handCount - 1));
                    const int totalW = (handCount == 0) ? 0 : (cardW + (handCount - 1) * step);
                    const int startX = box.x + (box.w - totalW) / 2;
                    const int baseY = box.y + box.h - cardH - 30;
                    const ui::Rect slotRect{startX + unoHandIdx_ * step, baseY - 22, cardW, cardH};

                    cards::CardColor wildCol = bestWildColorForHand(hand, unoHandIdx_);
                    cards::UnoTurnEvent ev{};
                    if (uno_.playCard(0, unoHandIdx_, wildCol, &ev)) {
                        if (!unoMatch_.empty()) {
                            auto move = json::Value::array();
                            move.push(unoHandIdx_);
                            move.push(static_cast<int>(wildCol));
                            unoMoves_.push(std::move(move));
                        }
                        const int newCount = static_cast<int>(uno_.getHand(0).size());
                        unoHandIdx_ = std::clamp(unoHandIdx_, 0, newCount);
                        awardUnoVictoryIfNeeded();
                        unoAnim_.event = ev;
                        unoAnim_.displayTopCard = prevTop;
                        unoAnim_.displayActiveColor = prevCol;
                        unoAnim_.highlightedSeat = 0;
                        unoAnim_.hasCustomStartRect = true;
                        unoAnim_.customStartRect = slotRect;
                        unoAnim_.phase = UnoAnimPhase::CardFlight;
                        unoAnim_.elapsedSec = 0.0f;
                        unoAnim_.durationSec = 0.30f;
                        unoAnim_.bannerTitle = unoEventBannerTitle(ev);
                        unoAnim_.bannerSubtitle.clear();
                        unoAnim_.bannerAccent = unoCardColor(ev.activeColorAfter);
                    }
                } else {
                    showToast("Carta incompatível! Escolha outra ou compre.");
                }
            }
            break;
        }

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
            pokerUi_.handleInput(nav);
            awardPokerVictoryIfNeeded();
            if (pokerUi_.consumeExitRequest()) {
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
                setMode(Mode::Explore);
            }
            break;
        }

        case Mode::Multiplayer: {
            const bool hasCode = !map_.wallet().p2pRoomCode.empty();
            if (!hasCode) {
                settingsFocusIdx_ = 0;
                if (nav.accept) {
                    uint64_t seed = effectiveNow + static_cast<uint64_t>(map_.wallet().totalPlaySeconds) +
                                    static_cast<uint64_t>(map_.placedItems().size()) * 131ULL;
                    map_.wallet().p2pRoomCode = generateP2pCode(seed);
                    if (saveProfile())
                        showToast("Sala P2P criada: " + map_.wallet().p2pRoomCode);
                } else if (nav.back) {
                    setMode(Mode::Explore);
                }
            } else {
                settingsFocusIdx_ = std::clamp(settingsFocusIdx_, 0, 1);
                if (nav.up || nav.down || nav.left || nav.right) {
                    settingsFocusIdx_ = 1 - settingsFocusIdx_;
                } else if (nav.accept) {
                    if (settingsFocusIdx_ == 0) {
                        map_.wallet().p2pRoomCode.clear();
                        if (saveProfile())
                            showToast("Sessao P2P encerrada.");
                    } else {
                        uint64_t seed = effectiveNow + static_cast<uint64_t>(map_.wallet().totalPlaySeconds) + 997ULL;
                        map_.wallet().p2pRoomCode = generateP2pCode(seed);
                        if (saveProfile())
                            showToast("Novo codigo P2P: " + map_.wallet().p2pRoomCode);
                    }
                } else if (nav.back) {
                    setMode(Mode::Explore);
                }
            }
            break;
        }

        case Mode::Settings: {
            if (nav.left || nav.right || nav.accept) {
                map_.wallet().roomLightOn = !map_.wallet().roomLightOn;
                if (saveProfile())
                    showToast(map_.wallet().roomLightOn ? "Iluminacao: Luz Geral Acesa"
                                                    : "Iluminacao: Luz Real Dinamica");
            } else if (nav.back) {
                setMode(Mode::Explore);
            }
            break;
        }
    }

    return wantsClose_;
}

bool LoftScreen::handlePointer(int x, int y, bool clicked, int wheelDelta) {
    if (waitingForAccount_) {
        if (clicked) {
            const ui::Rect card{(kVirtualW - 760) / 2, (kVirtualH - 300) / 2, 760, 300};
            const ui::Rect backBtn{card.x + (card.w - 240) / 2, card.y + card.h - 74, 240, 46};
            if (pointInRect(x, y, backBtn)) {
                wantsClose_ = true;
                return true;
            }
        }
        return false;
    }
    if (wheelDelta != 0) {
        if (mode_ == Mode::TcgGame) {
            const bool handled = tcgUi_.handlePointer(x, y, false, wheelDelta);
            syncTcgState();
            return handled;
        }
        if (mode_ == Mode::AvatarEditor && !colorPickerOpen_) {
            const ui::Rect box = avatarModalRect(kVirtualW, kVirtualH);
            const int viewportH = box.h - 90;
            const int maxScroll = std::max(0, avatarGalleryTotalHeight() - viewportH);
            avatarScrollOffset_ = std::clamp(avatarScrollOffset_ - wheelDelta * 96, 0, maxScroll);
            return true;
        }
        if (mode_ == Mode::Shop) {
            const ui::Rect box = shopModalRect(kVirtualW, kVirtualH);
            const auto tabRects = computeShopTabRects(box, fonts_);
            const ShopGridLayout G = computeShopGridLayout(box, tabRects);
            const auto items = filterShopItems(shopTab_);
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
        return false;
    }

    if (!clicked) {
        if (mode_ == Mode::TcgGame) {
            return tcgUi_.handlePointer(x, y, false, 0);
        }
        return false;
    }

    switch (mode_) {
        case Mode::StartMenu: {
            ui::Rect box = startMenuRect(kVirtualW, kVirtualH);
            if (!pointInRect(x, y, box)) {
                setMode(Mode::Explore);
                return true;
            }
            int listY = box.y + 48;
            int rowH = 52;
            for (int i = 0; i < 8; ++i) {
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
                const ui::Rect mbox = sellConfirmModalRect(kVirtualW, kVirtualH);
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

            ui::Rect box = inventoryDrawerRect(kVirtualW, kVirtualH);
            if (!pointInRect(x, y, box)) return false;

            auto inv = collectInventoryItems(map_);
            int listY = box.y + 74;
            int rowH = 44;
            int listH = box.h - 204;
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
            if (pointInRect(x, y, btn)) {
                if (carryingActive_) {
                    carryingActive_ = false;
                    carryingInventoryKey_.clear();
                    carryingCatalogId_.clear();
                    carryingPrimaryColor_ = 0;
                    carryingSecondaryColor_ = 0;
                    carryingUsesLeft_ = -1;
                } else {
                    pickupNearestInInventoryMode();
                }
                return true;
            }
            return true;
        }

        case Mode::Design: {
            ui::Rect box = designDrawerRect(kVirtualW, kVirtualH);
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
                        applyPicked();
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
                const AvatarUnifiedRowLayout U = computeAvatarUnifiedRowLayout(rowR, nOpts);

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
                    const int c = i % 8;
                    const int r = i / 8;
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
            ui::Rect box = shopModalRect(kVirtualW, kVirtualH);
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
            auto items = filterShopItems(shopTab_);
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
            ui::Rect box = shopPreviewModalRect(kVirtualW, kVirtualH);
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
            ui::Rect box = avatarModalRect(kVirtualW, kVirtualH);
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
                    const int ry = listY + avatarRowTopY(rowIdx) - avatarScrollOffset_;
                    const ui::Rect rowR{rightX, ry, contentW, def.heightPx};
                    if (!pointInRect(x, y, rowR)) continue;

                    auto opts = avatarOptionsForCategory(def.category);
                    const int nOpts = static_cast<int>(opts.size());
                    const AvatarUnifiedRowLayout U = computeAvatarUnifiedRowLayout(rowR, nOpts);

                    // 1. Style thumbnails on the left
                    for (int i = 0; i < nOpts; ++i) {
                        const ui::Rect cardR{U.cardX0 + i * (U.cardW + U.cardGap), U.stripY, U.cardW, U.cardH};
                        if (pointInRect(x, y, cardR)) {
                            avatarSectionIdx_ = rowIdx;
                            avatarColIdx_ = i;
                            if (std::string* field = avatarStyleFieldForCategory(draftAvatarCfg_, def.category)) {
                                *field = opts[static_cast<size_t>(i)]->id;
                            }
                            ensureAvatarRowInView(rowIdx, listH, avatarScrollOffset_);
                            return true;
                        }
                    }

                    // 2. Color swatches (8x2) + Cor Livre HSL on the right
                    if (def.kind == AvatarRowKind::CategoryWithColor) {
                        for (int i = 0; i < 16; ++i) {
                            const int c = i % 8;
                            const int r = i / 8;
                            const ui::Rect swR{U.colorX0 + c * (U.swW + U.swGapX),
                                               U.stripY + r * (U.swH + U.swGapY),
                                               U.swW, U.swH};
                            if (pointInRect(x, y, swR)) {
                                avatarSectionIdx_ = rowIdx;
                                avatarColIdx_ = nOpts + i;
                                if (ui::Color* cp = avatarColorPtrForSlot(draftAvatarCfg_, def.colorSlot)) {
                                    *cp = avatarPaletteForSlot(def.colorSlot)[static_cast<size_t>(i)].color;
                                }
                                ensureAvatarRowInView(rowIdx, listH, avatarScrollOffset_);
                                return true;
                            }
                        }
                        if (pointInRect(x, y, U.hslBtn)) {
                            avatarSectionIdx_ = rowIdx;
                            avatarColIdx_ = nOpts + 16;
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
            ui::Rect box = cartModalRect(kVirtualW, kVirtualH);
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
            ui::Rect box = trophyModalRect(kVirtualW, kVirtualH);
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
            ui::Rect box = unoModalRect(kVirtualW, kVirtualH);
            if (!pointInRect(x, y, box)) return false;

            if (unoAnim_.phase == UnoAnimPhase::TurnBanner && !uno_.isGameOver() && uno_.currentPlayer() == 0) {
                unoAnim_.phase = UnoAnimPhase::Idle;
                unoAnim_.elapsedSec = 0.0f;
                unoAnim_.durationSec = 0.0f;
                unoAnim_.highlightedSeat = 0;
            }

            if (unoAnim_.phase != UnoAnimPhase::Idle || uno_.currentPlayer() > 0) {
                fastForwardUnoAnimation();
                return true;
            }

            ui::Rect deckRect = unoDeckRect(box);
            if (pointInRect(x, y, deckRect)) {
                unoHandIdx_ = static_cast<int>(uno_.getHand(0).size());
                ui::NavInput nav{};
                nav.accept = true;
                handleInput(nav);
                return true;
            }

            const auto& hand = uno_.getHand(0);
            const int handCount = static_cast<int>(hand.size());
            const int cardW = 84;
            const int cardH = 118;
            const int availW = box.w - 80;
            const int step = (handCount <= 1) ? cardW : std::min(cardW + 10, (availW - cardW) / std::max(1, handCount - 1));
            const int totalW = (handCount == 0) ? 0 : (cardW + (handCount - 1) * step);
            const int startX = box.x + (box.w - totalW) / 2;
            const int baseY = box.y + box.h - cardH - 30;
            for (int i = handCount - 1; i >= 0; --i) {
                ui::Rect cr{startX + i * step, baseY - 22, cardW, cardH + 22};
                if (pointInRect(x, y, cr)) {
                    unoHandIdx_ = i;
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
            }
            return true;
        }

        case Mode::MiniConsoleMenu: {
            ui::Rect box = miniConsoleModalRect(kVirtualW, kVirtualH);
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
            const bool handled = pokerUi_.handlePointer(x, y, clicked, wheelDelta);
            awardPokerVictoryIfNeeded();
            if (pokerUi_.consumeExitRequest()) {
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
            const bool handled = tcgUi_.handlePointer(x, y, clicked, wheelDelta);
            syncTcgState();
            if (tcgUi_.consumeExitRequest()) {
                setMode(Mode::Explore);
            }
            return handled;
        }

        case Mode::Multiplayer: {
            ui::Rect box = multiplayerModalRect(kVirtualW, kVirtualH);
            if (!pointInRect(x, y, box)) {
                setMode(Mode::Explore);
                return true;
            }
            if (map_.wallet().p2pRoomCode.empty()) {
                ui::Rect btn{box.x + 80, box.y + box.h - 86, box.w - 160, 52};
                if (pointInRect(x, y, btn)) {
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
            } else {
                const int btnW = (box.w - 72) / 2;
                ui::Rect endBtn{box.x + 28, box.y + box.h - 86, btnW, 52};
                ui::Rect regenBtn{box.x + 44 + btnW, box.y + box.h - 86, btnW, 52};
                if (pointInRect(x, y, endBtn)) {
                    settingsFocusIdx_ = 0;
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
                if (pointInRect(x, y, regenBtn)) {
                    settingsFocusIdx_ = 1;
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                    return true;
                }
            }
            return true;
        }

        case Mode::Settings: {
            ui::Rect box = settingsModalRect(kVirtualW, kVirtualH);
            if (!pointInRect(x, y, box)) {
                setMode(Mode::Explore);
                return true;
            }
            ui::Rect toggleRow{box.x + 28, box.y + 76, box.w - 56, 72};
            if (pointInRect(x, y, toggleRow)) {
                ui::NavInput nav{};
                nav.accept = true;
                handleInput(nav);
                return true;
            }
            return true;
        }

        case Mode::Explore:
            return false;
    }

    return false;
}

void LoftScreen::render(ui::Canvas& canvas, uint64_t nowMs) {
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

        const std::string title = "Conectando ao PSBox Loft...";
        fonts_.bold.draw(canvas, title, card.x + (card.w - fonts_.bold.measure(title, 30)) / 2,
                         card.y + 52, 30, kTextPrimary);

        std::string subtitle;
        if (map_.wallet().gamertag.empty()) {
            subtitle = "Aguardando autenticação Xbox Live...";
        } else if (waitingSinceMs_ > 0 && nowMs > waitingSinceMs_ && (nowMs - waitingSinceMs_) > 6000) {
            subtitle = "Servidor na NAS indisponível no momento — tentando reconectar...";
        } else {
            subtitle = "Sincronizando sua carteira, móveis e coleção...";
        }
        fonts_.regular.drawTruncated(canvas, subtitle,
                                     card.x + (card.w - std::min(card.w - 64, fonts_.regular.measure(subtitle, 19))) / 2,
                                     card.y + 124, 19, card.w - 64, kTextSecondary);

        const ui::Rect backBtn{card.x + (card.w - 240) / 2, card.y + card.h - 74, 240, 46};
        canvas.fillRect(backBtn, ui::rgba(30, 41, 59, 235), 23);
        canvas.strokeRect(backBtn, kGold, 2, 23);
        const std::string backLabel = "[O / Esc] Voltar";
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

    const float nowSec = static_cast<float>(nowMs) / 1000.0f;
    canvas.clear(ui::rgba(10, 14, 22));

    const RoomStyle& activeStyle = (mode_ == Mode::Design) ? draftRoomStyle_ : map_.roomStyle();
    const AvatarConfig& activeAvatarCfg = (mode_ == Mode::AvatarEditor) ? draftAvatarCfg_ : map_.avatarConfig();

    GhostPlacementPreview ghost;
    bool showGrid = false;
    if (mode_ == Mode::Inventory && carryingActive_ && !carryingCatalogId_.empty()) {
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

    // Compute live active sides for modular 3x3 round tables (Dynamic card game display!)
    std::unordered_map<std::string, uint8_t> activeTableSides;
    if (avatar_.isSitting() || mode_ == Mode::UnoGame || mode_ == Mode::PokerGame) {
        const auto adj = map_.findAdjacentRoundTableSide(avatar_.x(), avatar_.y());
        if (!adj.tableUid.empty() && adj.sideBit != 0) {
            activeTableSides[adj.tableUid] |= adj.sideBit;
        }
    }

    if (mode_ == Mode::KartGame) {
        // PSBox Kart runs in true edge-to-edge Full Screen (1920x1080) for maximum Mode-7 visibility & retro immersion!
        kartUi_.render(canvas, fonts_, nowSec);
        renderToast(canvas);
        return;
    }

    if (mode_ == Mode::TcgGame) {
        // PSBox TCG runs in true edge-to-edge Full Screen (1920x1080) like PSBox Kart!
        tcgUi_.render(canvas, fonts_, nowSec);
        renderToast(canvas);
        return;
    }

    renderer_.renderRoom(canvas, fonts_, map_, avatar_, activeStyle, activeAvatarCfg,
                         cameraX_, cameraY_, cameraZoom_, nowSec, showGrid, ghost,
                         &activeTableSides);

    switch (mode_) {
        case Mode::Explore:
            break;
        case Mode::StartMenu:
            renderStartMenu(canvas);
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
        case Mode::MiniConsoleMenu:
            renderMiniConsoleModal(canvas);
            break;
        case Mode::PokerGame:
            pokerUi_.render(canvas, fonts_, nowSec);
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
    }

    renderTopBar(canvas);
    renderBottomHud(canvas);
    renderToast(canvas);
}

void LoftScreen::renderTopBar(ui::Canvas& canvas) {
    const int cw = canvas.width();
    canvas.fillRect({0, 0, cw, kTopBarH}, ui::rgba(10, 15, 25, 212));
    canvas.fillRect({0, kTopBarH - 1, cw, 1}, ui::rgba(255, 255, 255, 28));

    // Left: PSBox Loft brand & player tag
    int x = 32;
    ui::Rect emblem{x, 22, 32, 32};
    canvas.fillRect(emblem, ui::rgba(16, 185, 129, 44), 8);
    canvas.strokeRect(emblem, kEmerald, 2, 8);
    fonts_.bold.draw(canvas, "L", emblem.x + 10, fonts_.bold.centeredY(emblem.y, emblem.h, 18), 18, kEmerald);

    x += 44;
    const std::string title = "PSBox Loft";
    const int titleW = fonts_.bold.measure(title, 26);
    fonts_.bold.draw(canvas, title, x, fonts_.bold.centeredY(0, kTopBarH, 26), 26, kTextPrimary);
    x += titleW + 18;

    const std::string tag = map_.wallet().gamertag.empty() ? "Player" : map_.wallet().gamertag;
    const int tagW = fonts_.semibold.measure(tag, 16) + 20;
    ui::Rect tagPill{x, 24, tagW, 28};
    canvas.fillRect(tagPill, ui::rgba(255, 255, 255, 18), 14);
    fonts_.semibold.draw(canvas, tag, tagPill.x + 10, fonts_.semibold.centeredY(tagPill.y, tagPill.h, 16), 16, kTextSecondary);
    x += tagW + 12;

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
    }

    // Right: Unified Gold currency pill
    const int rightX = cw - 32;

    const std::string goldVal = formatIntDots(displayedGold()) + " Gold";
    const int goldW = fonts_.bold.measure(goldVal, 18) + 46;
    ui::Rect goldPill{rightX - goldW, 19, goldW, 38};
    canvas.fillRect(goldPill, kGoldBg, 19);
    canvas.strokeRect(goldPill, kGoldBorder, 1, 19);
    canvas.fillCircle(static_cast<float>(goldPill.x + 19), static_cast<float>(goldPill.y + 19), 9.0f, kGold);
    fonts_.bold.draw(canvas, "G", goldPill.x + 14, fonts_.bold.centeredY(goldPill.y, goldPill.h, 12), 12, ui::rgba(15, 23, 42));
    fonts_.bold.draw(canvas, goldVal, goldPill.x + 34, fonts_.bold.centeredY(goldPill.y, goldPill.h, 18), 18, kGold);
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
            statusText = "Confirmar venda do item";
            dotColor = kGold;
        } else if (carryingActive_) {
            const FurnitureSpec* spec = findFurnitureSpec(carryingCatalogId_);
            const auto pr = map_.canPlaceItem(carryingCatalogId_, carryingTx_, carryingTy_,
                                              carryingRot_, avatar_.x(), avatar_.y());
            statusText = "Posicionando: " + (spec ? spec->name : carryingCatalogId_) +
                         " (" + std::to_string(carryingTx_) + "," + std::to_string(carryingTy_) + ")";
            dotColor = pr.ok ? kEmerald : kDanger;
        } else {
            statusText = ui::g_keyboardHints.load()
                             ? "Inventario: WASD anda • Setas lista • F recolhe • H vende"
                             : "Inventario: ande com o analogico • △ recolhe • Quadrado vende";
            dotColor = kAccentBlue;
        }
    } else if (mode_ == Mode::Explore) {
        if (avatar_.isSitting()) {
            statusText = "Sentado • Mova para levantar";
            dotColor = kAccentBlue;
        } else if (const PlacedItem* near = avatar_.checkInteraction(map_, true)) {
            statusText = "Proximo: " + interactionPromptLabel(*near, map_);
            dotColor = kEmerald;
        } else if (!map_.wallet().p2pRoomCode.empty()) {
            statusText = "Sala P2P ativa: " + map_.wallet().p2pRoomCode;
            dotColor = kEmerald;
        } else {
            statusText = std::string(map_.wallet().roomLightOn ? "Luz Geral Acesa" : "Luz Real Dinamica") +
                         " • " + std::to_string(map_.placedItems().size()) + " itens no Loft";
            dotColor = map_.wallet().roomLightOn ? kGold : kAccentBlue;
        }
    } else if (mode_ == Mode::Design) {
        statusText = "Design do Loft • Previa ao vivo";
        dotColor = kAccentBlue;
    } else if (mode_ == Mode::Shop || mode_ == Mode::ShopPreview) {
        statusText = "Loja do Loft";
        dotColor = kGold;
    } else if (mode_ == Mode::AvatarEditor) {
        statusText = "Editor de Avatar";
        dotColor = kAccentBlue;
    } else if (mode_ == Mode::Cart) {
        statusText = "Carrinho de Compras (" + std::to_string(cart_.size()) + ")";
        dotColor = kGold;
    } else if (mode_ == Mode::TrophyWall) {
        statusText = "Mural de Trofeus • Pedestal #" + std::to_string(trophySlotIdx_ + 1);
        dotColor = kGold;
    } else if (mode_ == Mode::UnoGame) {
        statusText = "PSBox Cards (UNO)";
        dotColor = kEmerald;
    } else if (mode_ == Mode::MiniConsoleMenu) {
        statusText = "Mini Videogame";
        dotColor = kAccentBlue;
    } else if (mode_ == Mode::PokerGame) {
        statusText = "PSBox Poker (Texas Hold'em)";
        dotColor = kGold;
    } else if (mode_ == Mode::KartGame) {
        statusText = "PSBox Kart (SNES)";
        dotColor = ui::rgba(236, 72, 153);
    } else if (mode_ == Mode::TcgGame) {
        statusText = "PSBox TCG — Set #01";
        dotColor = kGold;
    } else if (mode_ == Mode::Multiplayer) {
        statusText = map_.wallet().p2pRoomCode.empty() ? "Multiplayer P2P (Offline)"
                                                       : ("Sala P2P: " + map_.wallet().p2pRoomCode);
        dotColor = map_.wallet().p2pRoomCode.empty() ? kTextDim : kEmerald;
    } else {
        statusText = "Configuracoes & Carteira";
        dotColor = kAccentBlue;
    }

    const int statusPx = 16;
    const int maxStatusW = std::max(240, cw / 2 - 80);
    const int rawStatusW = fonts_.semibold.measure(statusText, statusPx) + 48;
    const int pillW = std::min(maxStatusW, rawStatusW);
    ui::Rect statusPill{32, cy - 18, pillW, 36};
    canvas.fillRect(statusPill, ui::rgba(255, 255, 255, 18), 18);
    canvas.strokeRect(statusPill, ui::rgba(255, 255, 255, 42), 1, 18);
    canvas.fillCircle(static_cast<float>(statusPill.x + 17), static_cast<float>(cy), 5.0f, dotColor);
    fonts_.semibold.drawTruncated(canvas, statusText, statusPill.x + 30,
                                  fonts_.semibold.centeredY(statusPill.y, statusPill.h, statusPx),
                                  statusPx, pillW - 42, kTextPrimary);

    // Bottom-right: Contextual button legends
    std::vector<HudHint> hints;
    switch (mode_) {
        case Mode::Explore:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Interagir"},
                {HudHint::Kind::Face, ui::PadButton::Triangle, "", "Emote"},
                {HudHint::Kind::Pill, ui::PadButton::Options,
                 ui::g_keyboardHints.load() ? "ESC / TAB" : "OPTIONS", "Menu"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Sair"},
            };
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
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Selecionar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Voltar"},
            };
            break;
        case Mode::Design:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Square, "", "Cor Livre"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Selecionar"},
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
            hints.push_back({HudHint::Kind::Face, ui::PadButton::Circle, "", "Voltar"});
            break;
        }
        case Mode::AvatarEditor:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "L1/R1", "Girar"},
                {HudHint::Kind::Face, ui::PadButton::Square, "", "Cor Livre"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Selecionar"},
                {HudHint::Kind::Pill, ui::PadButton::Options, "OPTIONS", "Salvar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Cancelar"},
            };
            break;
        case Mode::Cart:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "</>", "Qtd"},
                {HudHint::Kind::Face, ui::PadButton::Square, "", "Remover"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Comprar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Voltar"},
            };
            break;
        case Mode::TrophyWall:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "L1/R1", "Pedestal"},
                {HudHint::Kind::Face, ui::PadButton::Triangle, "", "Limpar"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Exibir"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Voltar"},
            };
            break;
        case Mode::UnoGame:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "</>", "Carta"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Jogar / Comprar"},
                {HudHint::Kind::Face, ui::PadButton::Triangle, "", "Novo Jogo"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Sair"},
            };
            break;
        case Mode::MiniConsoleMenu:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Iniciar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Voltar"},
            };
            break;
        case Mode::PokerGame:
            hints = {
                {HudHint::Kind::Pill, ui::PadButton::L1, "</>", "Acao"},
                {HudHint::Kind::Pill, ui::PadButton::R1, "L1/R1", "Aposta"},
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Confirmar"},
                {HudHint::Kind::Face, ui::PadButton::Square, "", "Call/Check"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Sair"},
            };
            break;
        case Mode::KartGame:
            if (kartUi_.isGarageOpen()) {
                hints = {
                    {HudHint::Kind::Pill, ui::PadButton::L1, ui::g_keyboardHints.load() ? "Q/E" : "L1/R1", "Girar 360"},
                    {HudHint::Kind::Pill, ui::PadButton::R1, "</>", "Cor / Modo"},
                    {HudHint::Kind::Face, ui::PadButton::Circle, "", "Fechar"},
                };
            } else if (kartUi_.screen() == kart::KartScreen::MainMenu) {
                hints = {
                    {HudHint::Kind::Pill, ui::PadButton::L1, "</>", "Classe (50-150cc)"},
                    {HudHint::Kind::Face, ui::PadButton::Cross, "", "Selecionar"},
                    {HudHint::Kind::Face, ui::PadButton::Circle, "", "Sair pro Loft"},
                };
            } else if (kartUi_.screen() == kart::KartScreen::RaceStandings ||
                       kartUi_.screen() == kart::KartScreen::Podium) {
                hints = {
                    {HudHint::Kind::Pill, ui::PadButton::L1, "</>", "Opcao"},
                    {HudHint::Kind::Face, ui::PadButton::Cross, "", "Confirmar"},
                    {HudHint::Kind::Face, ui::PadButton::Circle, "", "Menu Inicial"},
                };
            } else {
                hints = {
                    {HudHint::Kind::Pill, ui::PadButton::R2, ui::g_keyboardHints.load() ? "W/UP" : "R2/X", "Acelerar"},
                    {HudHint::Kind::Pill, ui::PadButton::L2, ui::g_keyboardHints.load() ? "S/DOWN" : "L2/[]", "Frear/Re"},
                    {HudHint::Kind::Pill, ui::PadButton::L1, ui::g_keyboardHints.load() ? "SHIFT/Q" : "L1", "Pulo/Drift"},
                    {HudHint::Kind::Pill, ui::PadButton::R1, ui::g_keyboardHints.load() ? "E/F" : "R1/^", "Item"},
                    {HudHint::Kind::Pill, ui::PadButton::Options, ui::g_keyboardHints.load() ? "ESC" : "OPTIONS", "Pausar/Cores"},
                    {HudHint::Kind::Face, ui::PadButton::Circle, "", "Pausar"},
                };
            }
            break;
        case Mode::TcgGame:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Confirmar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Voltar"},
            };
            break;
        case Mode::Multiplayer:
        case Mode::Settings:
            hints = {
                {HudHint::Kind::Face, ui::PadButton::Cross, "", "Confirmar"},
                {HudHint::Kind::Face, ui::PadButton::Circle, "", "Voltar"},
            };
            break;
    }

    drawHudHintsRight(canvas, fonts_, cw - 32, cy, hints);
}

void LoftScreen::renderToast(ui::Canvas& canvas) {
    if (toastText_.empty()) return;

    const int px = 20;
    const int maxW = std::max(240, canvas.width() - 120);
    const int w = std::min(maxW, fonts_.semibold.measure(toastText_, px) + 64);
    ui::Rect pill{(canvas.width() - w) / 2, kTopBarH + 14, w, 44};

    canvas.fillRect({pill.x + 2, pill.y + 4, pill.w, pill.h}, ui::rgba(0, 0, 0, 125), 22);
    canvas.fillRect(pill, ui::rgba(20, 26, 40, 244), 22);
    canvas.strokeRect(pill, kEmeraldBorder, 2, 22);
    canvas.fillCircle(static_cast<float>(pill.x + 22), static_cast<float>(pill.y + pill.h / 2), 5.0f, kEmerald);
    fonts_.semibold.drawTruncated(canvas, toastText_, pill.x + 36,
                                  fonts_.semibold.centeredY(pill.y, pill.h, px),
                                  px, pill.w - 54, kTextPrimary);
}

void LoftScreen::renderStartMenu(ui::Canvas& canvas) {
    // Pokémon FireRed style right-anchored start menu without darkening the room
    const ui::Rect box = startMenuRect(canvas.width(), canvas.height());
    canvas.fillRect({box.x + 5, box.y + 7, box.w, box.h}, ui::rgba(0, 0, 0, 130), 14);
    canvas.fillRect(box, ui::rgba(18, 24, 38, 244), 14);
    canvas.strokeRect(box, ui::rgba(203, 213, 225, 220), 2, 14);
    canvas.strokeRect({box.x + 4, box.y + 4, box.w - 8, box.h - 8}, ui::rgba(71, 85, 105, 170), 1, 10);

    fonts_.bold.draw(canvas, "MENU DO LOFT", box.x + 20, box.y + 15, 15, kTextDim);
    canvas.fillRect({box.x + 14, box.y + 40, box.w - 28, 1}, ui::rgba(255, 255, 255, 28));

    static constexpr std::array<const char*, 8> kItems = {
        "Inventário",
        "Design",
        "Loja do Loft",
        "Editar Avatar",
        "Multiplayer",
        "Configurações",
        "Deck & Álbum TCG",
        "Sair do Loft",
    };

    const int listY = box.y + 48;
    const int rowH = 52;
    for (int i = 0; i < 8; ++i) {
        ui::Rect row{box.x + 12, listY + i * rowH, box.w - 24, rowH - 4};
        const bool sel = (i == startMenuIdx_);
        const bool isExit = (i == 7);
        const bool isTcg = (i == 6);
        if (sel) {
            canvas.fillRect(row, isExit ? ui::rgba(220, 38, 38, 52)
                                        : (isTcg ? kGoldBg : ui::rgba(59, 130, 246, 56)), 10);
            canvas.strokeRect(row, isExit ? kDanger : (isTcg ? kGold : kBorderFocus), 2, 10);
            drawPointerTriangle(canvas, row.x + 14, row.y + row.h / 2, 6, isExit ? kDanger : kGold);
        }
        ui::Color ink = sel ? kTextPrimary : (isExit ? ui::rgba(252, 165, 165) : (isTcg ? kGold : kTextSecondary));
        fonts_.semibold.draw(canvas, i == 6 ? tcg::tcgText(kItems[6]) : kItems[static_cast<size_t>(i)], row.x + 34,
                             fonts_.semibold.centeredY(row.y, row.h, 21), 21, ink);
    }
}

void LoftScreen::renderInventoryDrawer(ui::Canvas& canvas) {
    const ui::Rect box = inventoryDrawerRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, carryingActive_ ? kEmeraldBorder : kBorderMuted);

    fonts_.bold.draw(canvas, "Inventário", box.x + 18, box.y + 16, 22, kTextPrimary);
    fonts_.regular.draw(canvas, carryingActive_ ? "Escolha o local na sala" : "Somente itens guardados",
                        box.x + 18, box.y + 44, 14, kTextDim);
    canvas.fillRect({box.x + 14, box.y + 66, box.w - 28, 1}, ui::rgba(255, 255, 255, 24));

    auto inv = collectInventoryItems(map_);
    const int listY = box.y + 74;
    const int listH = box.h - 204;
    const int rowH = 44;
    const int maxRows = std::max(1, listH / rowH);

    if (inv.empty()) {
        fonts_.semibold.draw(canvas, "Inventário vazio", box.x + 18, listY + 20, 17, kTextSecondary);
        auto wrapped = fonts_.regular.wrap(
            "Ande com WASD / analogico ate um movel e aperte Triangulo para recolher.",
            14, box.w - 36, 3);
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
            const std::string name = spec ? spec->name : catId;

            ui::Rect row{box.x + 12, listY + i * rowH, box.w - 24, rowH - 4};
            const bool sel = (idx == focus);
            if (sel) {
                canvas.fillRect(row, kRowFocusBg, 8);
                canvas.strokeRect(row, carryingActive_ ? kEmerald : kBorderFocus, 2, 8);
            } else {
                canvas.fillRect(row, kRowBg, 8);
            }

            const std::string countTxt = "x" + std::to_string(qty);
            const int cw = fonts_.bold.measure(countTxt, 16);
            fonts_.bold.draw(canvas, countTxt, row.x + row.w - cw - 12,
                             fonts_.bold.centeredY(row.y, row.h, 16), 16, kEmerald);

            int rightReservedW = cw + 20;
            if (spec && spec->consumable.enabled && usesLeft >= 0 && usesLeft < spec->consumable.maxUses) {
                const std::string usesTxt = std::to_string(usesLeft) + "/" + std::to_string(spec->consumable.maxUses);
                const int uw = fonts_.bold.measure(usesTxt, 12) + 12;
                const ui::Rect badgeR{row.x + row.w - cw - 18 - uw, row.y + (row.h - 22) / 2, uw, 22};
                canvas.fillRect(badgeR, kGoldBg, 6);
                canvas.strokeRect(badgeR, kGoldBorder, 1, 6);
                fonts_.bold.draw(canvas, usesTxt, badgeR.x + 6,
                                 fonts_.bold.centeredY(badgeR.y, badgeR.h, 12), 12, kGold);
                rightReservedW = cw + 18 + uw + 10;
            }

            int textX = row.x + 12;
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
                                          fonts_.semibold.centeredY(row.y, row.h, 16),
                                          16, std::max(40, row.w - rightReservedW - (textX - row.x)),
                                          sel ? kTextPrimary : kTextSecondary);
        }
        canvas.resetClip();
    }

    // Sell action button for selected inventory item (when not carrying)
    ui::Rect sellBtn = inventorySellBtnRect(box);
    if (!carryingActive_ && !inv.empty()) {
        const int focus = std::clamp(invFocusIdx_, 0, static_cast<int>(inv.size()) - 1);
        const int refund = map_.sellRefundForInventoryKey(inv[static_cast<size_t>(focus)].first);
        if (refund > 0) {
            drawPillButton(canvas, fonts_, sellBtn,
                           "Vender (+" + formatIntDots(refund) + " Gold)", false, kGold);
        } else {
            canvas.fillRect(sellBtn, ui::rgba(24, 31, 48, 165), 10);
            canvas.strokeRect(sellBtn, ui::rgba(92, 112, 148, 80), 1, 10);
            const std::string lbl = "Item gratuito (nao vendavel)";
            const int lw = fonts_.semibold.measure(lbl, 14);
            fonts_.semibold.drawTruncated(canvas, lbl,
                                          sellBtn.x + std::max(10, (sellBtn.w - lw) / 2),
                                          fonts_.semibold.centeredY(sellBtn.y, sellBtn.h, 14),
                                          14, sellBtn.w - 20, kTextDim);
        }
    }

    // Bottom info / pickup card inside drawer
    ui::Rect info = inventoryPickupBtnRect(box);
    canvas.fillRect(info, kPanelSubBg, 10);
    canvas.strokeRect(info, ui::rgba(92, 112, 148, 95), 1, 10);
    if (carryingActive_) {
        const auto pr = map_.canPlaceItem(carryingCatalogId_, carryingTx_, carryingTy_,
                                          carryingRot_, avatar_.x(), avatar_.y());
        const char* status = pr.ok ? "Local livre [X] Colocar" : "Bloqueado • Mova o cursor";
        fonts_.semibold.drawTruncated(canvas, status, info.x + 12,
                                      fonts_.semibold.centeredY(info.y, info.h, 15),
                                      15, info.w - 24, pr.ok ? kEmerald : kDanger);
    } else {
        const PlacedItem* near = avatar_.checkInteraction(map_, false);
        const FurnitureSpec* nSpec = near ? findFurnitureSpec(near->catalogId) : nullptr;
        std::string nearTxt = near ? ("Recolher: " + (nSpec ? nSpec->name : near->catalogId))
                                   : "Aproxime-se de um movel";
        fonts_.semibold.drawTruncated(canvas, nearTxt, info.x + 12,
                                      fonts_.semibold.centeredY(info.y, info.h, 14),
                                      14, info.w - 24, near ? kEmerald : kTextDim);
    }
}

void LoftScreen::renderSellConfirmModal(ui::Canvas& canvas, float nowSec) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);
    const ui::Rect box = sellConfirmModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kGoldBorder);

    fonts_.bold.draw(canvas, "Confirmar Venda", box.x + 28, box.y + 20, 24, kTextPrimary);
    canvas.fillRect({box.x + 24, box.y + 56, box.w - 48, 1}, ui::rgba(255, 255, 255, 24));

    std::string catId;
    ui::Color c1 = 0, c2 = 0;
    int usesLeft = -1;
    decodeFurnitureVariantKey(confirmSellKey_, catId, c1, c2, &usesLeft);
    const FurnitureSpec* spec = findFurnitureSpec(catId);
    const int refund = map_.sellRefundForInventoryKey(confirmSellKey_);

    const ui::Rect thumbR{box.x + 28, box.y + 72, 96, 96};
    if (spec) {
        LoftRenderer::drawFurnitureThumbnail(canvas, fonts_, thumbR, *spec, nowSec, c1, c2);
    } else {
        canvas.fillRect(thumbR, kPanelSubBg, 10);
        canvas.strokeRect(thumbR, kBorderMuted, 1, 10);
    }

    const int infoX = thumbR.x + thumbR.w + 18;
    const int infoW = (box.x + box.w - 28) - infoX;
    fonts_.bold.drawTruncated(canvas, spec ? spec->name : catId, infoX, box.y + 76, 20, infoW, kTextPrimary);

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
    drawPillButton(canvas, fonts_, cancelBtn, "Cancelar", confirmSellFocusBtn_ == 0, kBorderFocus);
    drawPillButton(canvas, fonts_, confirmBtn, "Confirmar Venda", confirmSellFocusBtn_ == 1, kEmerald);
}

void LoftScreen::renderDesignDrawer(ui::Canvas& canvas, float nowSec) {
    const ui::Rect box = designDrawerRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kBorderFocus);

    fonts_.bold.draw(canvas, "Design do Loft", box.x + 20, box.y + 16, 24, kTextPrimary);
    fonts_.regular.draw(canvas,
                        "Miniaturas a esquerda  •  Cores a direita  •  [Quadrado] Cor Livre HSL",
                        box.x + 20, box.y + 46, 14, kTextDim);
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
        const std::string hslSub = formatHexColor(curCol) + "   (D-Pad ou clique na barra  •  [O] Cancelar)";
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
        drawPillButton(canvas, fonts_, okBtn, "[X] Confirmar Cor Livre", colorPickerRow_ == 3, kEmerald);
        drawPillButton(canvas, fonts_, cancelBtn, "Cancelar", false, kBorderMuted);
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
        const AvatarUnifiedRowLayout U = computeAvatarUnifiedRowLayout(rowR, nOpts);
        std::string* curField = designStyleFieldForKind(draftRoomStyle_, def.kind);
        const std::string curId = curField ? *curField : "";
        const SurfaceOptionSpec* curSpec = findSurfaceOption(def.kind, curId);

        // Left-zone header: Category title + equipped style name
        fonts_.bold.draw(canvas, def.title, rowR.x + 14, rowR.y + 7, 15,
                         rowFocused ? kTextPrimary : kTextSecondary);
        if (curSpec) {
            const std::string eqTxt = curSpec->name;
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

            const int lw = fonts_.semibold.measure(opt.name, 12);
            const int lx = cardR.x + std::max(4, (cardR.w - lw) / 2);
            fonts_.semibold.drawTruncated(canvas, opt.name, lx, cardR.y + 76, 12, cardR.w - 8,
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
        const char* pName = paletteColorName(kRichPalette, curCol);
        const bool isCustom = (std::string(pName) == "Personalizada");
        const std::string colTxt = isCustom ? formatHexColor(curCol) : std::string(pName);

        fonts_.bold.draw(canvas, "Cor", U.colorX0, rowR.y + 8, 13,
                         rowFocused ? kTextPrimary : kTextSecondary);
        const int cwTxt = fonts_.semibold.measure(colTxt, 12);
        fonts_.semibold.drawTruncated(canvas, colTxt, std::max(U.colorX0 + 60, rowR.x + rowR.w - cwTxt - 14),
                                      rowR.y + 9, 12, U.colorW - 60, kTextDim);

        for (int i = 0; i < 16; ++i) {
            const int c = i % 8;
            const int r = i / 8;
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
        const std::string hslTxt = isCustom ? ("HSL " + formatHexColor(curCol)) : "Cor Livre HSL";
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
        btnTxt = "Salvar Alteracoes";
    } else if (unowned.size() == 1) {
        btnTxt = "Comprar Item (" + formatPriceShort(unowned[0].currency, unowned[0].unitPrice) + ")";
        accent = currencyColor(unowned[0].currency);
    } else {
        btnTxt = "Comprar no Carrinho (" + std::to_string(unowned.size()) + " itens)";
        accent = kGold;
    }

    ui::Rect footerBtn{box.x + 16, box.y + box.h - 68, box.w - 32, 50};
    drawPillButton(canvas, fonts_, footerBtn, btnTxt, designSectionIdx_ == kDesignSaveRowIdx, accent);
}

void LoftScreen::renderShopModal(ui::Canvas& canvas, float nowSec) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = shopModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kGoldBorder);

    fonts_.bold.draw(canvas, "Loja do Loft", box.x + 28, box.y + 18, 26, kTextPrimary);

    const auto items = filterShopItems(shopTab_);
    const int count = static_cast<int>(items.size());

    const std::string hdrInfo = "[L1 / R1] Categoria  •  " + std::to_string(count) +
                                (count == 1 ? " item" : " itens");
    const int hiw = fonts_.regular.measure(hdrInfo, 15);
    fonts_.regular.draw(canvas, hdrInfo, box.x + box.w - hiw - 28, box.y + 25, 15, kTextDim);

    const auto tabRects = computeShopTabRects(box, fonts_);
    for (int t = 0; t < kShopTabCount; ++t) {
        const ui::Rect& tr = tabRects[static_cast<size_t>(t)];
        const bool active = (shopTab_ == t);
        canvas.fillRect(tr, active ? ui::rgba(245, 158, 11, 56) : kPanelSubBg, 8);
        canvas.strokeRect(tr, active ? kGold : kBorderMuted, active ? 2 : 1, 8);
        const char* lbl = shopCategoryLabel(static_cast<ShopCategory>(t));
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
            const char* catTag = shopCategoryShortTag(furnitureShopCategory(*spec));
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
            fonts_.bold.drawTruncated(canvas, spec->name, card.x + 12, card.y + card.h - 68,
                                      18, card.w - 24, sel ? kTextPrimary : kTextSecondary);

            const std::string priceTxt = formatPriceShort(spec->currency, spec->price);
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
        title = fSpec->name;
        desc = fSpec->description;
        cur = fSpec->currency;
        price = furnitureCustomColorPrice(*fSpec,
                                          (channels >= 1) ? previewPrimaryColor_ : 0,
                                          (channels >= 2) ? previewSecondaryColor_ : 0);
        categoryLbl = fSpec->isMinigame ? "Minigame" : (fSpec->consumable.enabled ? "Comida & Bebida" : "Movel");
        metaTxt = "Tamanho: " + std::to_string(fSpec->w) + "x" + std::to_string(fSpec->h) + " tiles";
        if (fSpec->rotatable) metaTxt += "  •  Giratorio";
        if (fSpec->consumable.enabled) metaTxt += "  •  " + std::to_string(fSpec->consumable.maxUses) + " porcoes";
        if (fSpec->light.enabled) metaTxt += "  •  Emite luz";
        if (channels == 1) metaTxt += "  •  1 cor";
        else if (channels == 2) metaTxt += "  •  2 cores";
    } else if (previewKind_ != "furn") {
        if (const SurfaceOptionSpec* ss = findSurfaceOption(previewKind_, previewItemId_)) {
            title = ss->name;
            desc = ss->description;
            cur = ss->currency;
            price = ss->price;
            categoryLbl = (previewKind_ == "floor") ? "Padrao de Chao"
                        : (previewKind_ == "wall") ? "Padrao de Parede" : "Decoracao de Janela";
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
            fonts_.bold.drawTruncated(canvas, "Cor Livre HSL: " + chName, hdr.x + 52, hdr.y + 6, 16, hdr.w - 64, kTextPrimary);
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
            drawPillButton(canvas, fonts_, okBtn, "Aplicar Cor", colorPickerRow_ == 3, kEmerald);
            drawPillButton(canvas, fonts_, cancelBtn, "Cancelar", false, kBorderMuted);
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
    const bool hasCustomSurcharge = (fSpec && price > fSpec->price);

    ui::Rect priceCard{rx, box.y + box.h - 172, rw, 68};
    canvas.fillRect(priceCard, kGoldBg, 12);
    canvas.strokeRect(priceCard, kGoldBorder, 1, 12);
    fonts_.semibold.draw(canvas, hasCustomSurcharge ? "Preco (Cor Especial HSL)" : "Preco",
                         priceCard.x + 16, priceCard.y + 10, 14, kTextSecondary);
    fonts_.bold.draw(canvas, formatPriceShort(cur, price), priceCard.x + 16, priceCard.y + 31, 24, currencyColor(cur));

    const std::string balTxt = affordable ? ("Disponivel: " + formatIntDots(balance))
                                          : ("Faltam " + formatIntDots(price - balance));
    const int bw = fonts_.semibold.measure(balTxt, 16);
    fonts_.semibold.draw(canvas, balTxt, priceCard.x + priceCard.w - bw - 16,
                         fonts_.semibold.centeredY(priceCard.y, priceCard.h, 16), 16,
                         affordable ? kTextPrimary : kDanger);

    const bool buyFocused = !colorPickerOpen_ && (channels == 0 || previewColorRow_ >= channels);
    ui::Rect buyBtn{rx, box.y + box.h - 86, (rw - 16) / 2, 52};
    ui::Rect backBtn{buyBtn.x + buyBtn.w + 16, buyBtn.y, buyBtn.w, 52};
    drawPillButton(canvas, fonts_, buyBtn, "Comprar", buyFocused, affordable ? kEmerald : kDanger);
    drawPillButton(canvas, fonts_, backBtn, "Voltar", false, kBorderMuted);
}

void LoftScreen::renderAvatarEditorModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = avatarModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kBorderFocus);

    fonts_.bold.draw(canvas, "Editar Avatar", box.x + 24, box.y + 18, 26, kTextPrimary);
    const std::string subHint = "Miniaturas a esquerda  •  Cores a direita  •  [Quadrado] Cor Livre HSL";
    const int shW = fonts_.regular.measure(subHint, 15);
    fonts_.regular.draw(canvas, subHint, box.x + box.w - shW - 26, box.y + 25, 15, kTextDim);

    // Fixed left column: 360 Avatar Preview + Rotate + Cor da Pele (8 natural presets + HSL) + Save CTA
    const AvatarLeftLayout L = computeAvatarLeftLayout(box);
    canvas.fillRect(L.pane, kPanelSubBg, 16);
    canvas.strokeRect(L.pane, kBorderMuted, 1, 16);

    canvas.fillCircle(static_cast<float>(L.avatarCx), static_cast<float>(L.avatarFootY - 4), 68.0f, ui::rgba(0, 0, 0, 78));
    LoftRenderer::drawModularAvatar(canvas, &fonts_, L.avatarCx, L.avatarFootY, 4.1f, draftAvatarCfg_,
                                    previewFacing_, 0.0f, false, false, nullptr, "");

    const std::string dirTxt = std::string("Direcao: ") + facingLabelPt(previewFacing_);
    const int dw = fonts_.semibold.measure(dirTxt, 15);
    fonts_.semibold.draw(canvas, dirTxt, L.avatarCx - dw / 2, L.dirTextY, 15, kTextSecondary);

    drawPillButton(canvas, fonts_, L.rotL, "[L1] Girar", false, kBorderMuted);
    drawPillButton(canvas, fonts_, L.rotR, "Girar [R1]", false, kBorderMuted);

    canvas.fillRect({L.pane.x + 18, L.dividerY, L.pane.w - 36, 1}, ui::rgba(255, 255, 255, 24));

    // Cor da Pele (8 natural skin presets + Cor Livre HSL) right alongside the avatar preview!
    {
        const bool skinFocused = !colorPickerOpen_ && (avatarSectionIdx_ == kAvatarSkinRowIdx);
        canvas.fillRect(L.skinCard, skinFocused ? ui::rgba(28, 40, 64, 235) : ui::rgba(16, 22, 36, 210), 12);
        canvas.strokeRect(L.skinCard, skinFocused ? kBorderFocus : ui::rgba(72, 88, 120, 95), skinFocused ? 2 : 1, 12);

        const ui::Color curSkin = draftAvatarCfg_.skinColor;
        const char* skinName = paletteColorName(kSkinPalette, curSkin);
        const bool isCustomSkin = (std::string(skinName) == "Personalizada");
        const std::string skinLbl = isCustomSkin ? formatHexColor(curSkin) : std::string(skinName);

        fonts_.bold.draw(canvas, "Cor da Pele", L.skinCard.x + 12, L.skinCard.y + 8, 14,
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
        const std::string hslTxt = isCustomSkin ? ("HSL " + formatHexColor(curSkin)) : "Cor Livre HSL";
        fonts_.bold.drawTruncated(canvas, hslTxt, L.skinHslBtn.x + 48,
                                  fonts_.bold.centeredY(L.skinHslBtn.y, L.skinHslBtn.h, 13), 13, L.skinHslBtn.w - 56,
                                  hslFocused ? kTextPrimary : kTextSecondary);
        canvas.strokeRect(L.skinHslBtn, hslFocused ? kBorderFocus : (isCustomSkin ? kEmeraldBorder : kBorderMuted),
                          hslFocused ? 2 : 1, 8);
    }

    const auto unowned = map_.unownedInAvatarConfig(draftAvatarCfg_);
    std::string footerTxt = unowned.empty()
                                ? "Salvar Avatar"
                                : ("Carrinho (" + std::to_string(unowned.size()) +
                                   (unowned.size() == 1 ? " item)" : " itens)"));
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
        std::string hslSub = formatHexColor(curCol) + "   (D-Pad ou clique na barra  •  [O] Cancelar)";
        if (colorPickerTargetSec_ == 4 && !map_.isOutfitAllColorsUnlocked(draftAvatarCfg_.outfitStyle)) {
            if (const AvatarOptionSpec* os = findAvatarOption("outfit", draftAvatarCfg_.outfitStyle)) {
                hslSub = formatHexColor(curCol) + "   •   Cor Especial libera TODAS as cores (-50%): " +
                         formatPriceShort(os->currency, map_.outfitAllColorsBundlePrice(os->id));
            }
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
        drawPillButton(canvas, fonts_, okBtn, "[X] Confirmar Cor Livre", colorPickerRow_ == 3, kEmerald);
        return;
    }

    const int totalH = avatarGalleryTotalHeight();
    const int maxScroll = std::max(0, totalH - listH);
    avatarScrollOffset_ = std::clamp(avatarScrollOffset_, 0, maxScroll);
    const int contentW = rightW - 18;

    canvas.setClip({rightX - 4, listY, contentW + 8, listH});
    for (int rowIdx = 0; rowIdx < kAvatarGalleryRowCount; ++rowIdx) {
        const auto& def = kAvatarRows[static_cast<size_t>(rowIdx)];
        const int ry = listY + avatarRowTopY(rowIdx) - avatarScrollOffset_;
        if (ry + def.heightPx < listY || ry > listY + listH) continue;

        const bool rowFocused = (avatarSectionIdx_ == rowIdx);
        const ui::Rect rowR{rightX, ry, contentW, def.heightPx};
        canvas.fillRect(rowR, rowFocused ? ui::rgba(28, 40, 64, 235) : kPanelSubBg, 12);
        canvas.strokeRect(rowR, rowFocused ? kBorderFocus : ui::rgba(72, 88, 120, 95), rowFocused ? 2 : 1, 12);

        auto opts = avatarOptionsForCategory(def.category);
        const int nOpts = static_cast<int>(opts.size());
        const AvatarUnifiedRowLayout U = computeAvatarUnifiedRowLayout(rowR, nOpts);
        std::string* curField = avatarStyleFieldForCategory(draftAvatarCfg_, def.category);
        const std::string curId = curField ? *curField : "";
        const AvatarOptionSpec* curSpec = findAvatarOption(def.category, curId);

        // Left-zone header: Category title + equipped style name
        fonts_.bold.draw(canvas, def.title, rowR.x + 14, rowR.y + 7, 15,
                         rowFocused ? kTextPrimary : kTextSecondary);
        if (curSpec) {
            const std::string eqTxt = curSpec->name;
            const int ew = fonts_.semibold.measure(eqTxt, 13);
            const int eqRight = (def.kind == AvatarRowKind::CategoryWithColor)
                                    ? (U.dividerX - 14)
                                    : (rowR.x + rowR.w - 14);
            fonts_.semibold.draw(canvas, eqTxt, eqRight - ew, rowR.y + 8, 13, kEmerald);
        }

        // Left-zone style thumbnails
        for (int i = 0; i < nOpts; ++i) {
            const AvatarOptionSpec* opt = opts[static_cast<size_t>(i)];
            const bool equipped = (curId == opt->id);
            const bool focused = rowFocused && (avatarColIdx_ == i);
            const bool unlocked = map_.isOptionUnlocked(def.category, opt->id);

            const ui::Rect cardR{U.cardX0 + i * (U.cardW + U.cardGap), U.stripY, U.cardW, U.cardH};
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
            if (std::string(def.category) == "outfit") {
                const bool allOwned = map_.isOutfitAllColorsUnlocked(opt->id);
                const int ownedCnt = map_.countOwnedOutfitPresetColors(opt->id);
                if (opt->price > 0) {
                    std::string pTxt;
                    ui::Color pCol = currencyColor(opt->currency);
                    if (allOwned) {
                        pTxt = "TODAS";
                        pCol = kEmerald;
                    } else if (ownedCnt > 0) {
                        pTxt = std::to_string(ownedCnt) + "/16";
                        pCol = kEmerald;
                    } else {
                        pTxt = std::to_string(opt->price) + "G/cor";
                    }
                    const int pw = fonts_.bold.measure(pTxt, 10) + 8;
                    ui::Rect badge{thumbR.x + 3, thumbR.y + 3, pw, 16};
                    canvas.fillRect(badge, ui::rgba(10, 14, 24, 225), 4);
                    canvas.strokeRect(badge, pCol, 1, 4);
                    fonts_.bold.draw(canvas, pTxt, badge.x + 4, badge.y + 2, 10, pCol);
                }
            } else if (!unlocked && opt->price > 0) {
                const std::string pTxt = std::to_string(opt->price) + "G";
                const int pw = fonts_.bold.measure(pTxt, 10) + 8;
                const ui::Color pCol = currencyColor(opt->currency);
                ui::Rect badge{thumbR.x + 3, thumbR.y + 3, pw, 16};
                canvas.fillRect(badge, ui::rgba(10, 14, 24, 225), 4);
                canvas.strokeRect(badge, pCol, 1, 4);
                fonts_.bold.draw(canvas, pTxt, badge.x + 4, badge.y + 2, 10, pCol);
            }

            const int lw = fonts_.semibold.measure(opt->name, 12);
            const int lx = cardR.x + std::max(4, (cardR.w - lw) / 2);
            fonts_.semibold.drawTruncated(canvas, opt->name, lx, cardR.y + 76, 12, cardR.w - 8,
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
            const char* pName = paletteColorName(pal, curCol);
            const bool isCustom = (std::string(pName) == "Personalizada");
            const std::string colTxt = isCustom ? formatHexColor(curCol) : std::string(pName);

            const bool isOutfitColorRow = (def.colorSlot == 4);
            const AvatarOptionSpec* outfitSpec = isOutfitColorRow ? findAvatarOption("outfit", draftAvatarCfg_.outfitStyle) : nullptr;
            const bool outfitAllUnlocked = !isOutfitColorRow || map_.isOutfitAllColorsUnlocked(draftAvatarCfg_.outfitStyle);

            std::string colHeader = "Cor";
            if (isOutfitColorRow && !outfitAllUnlocked && outfitSpec && outfitSpec->price > 0) {
                colHeader = formatPriceShort(outfitSpec->currency, outfitSpec->price) + "/cor";
            } else if (isOutfitColorRow && outfitSpec && outfitSpec->id == "hoodie") {
                colHeader = "Cores Gratis";
            }
            fonts_.bold.draw(canvas, colHeader, U.colorX0, rowR.y + 8, 13,
                             rowFocused ? kTextPrimary : kTextSecondary);
            const int cwTxt = fonts_.semibold.measure(colTxt, 12);
            fonts_.semibold.drawTruncated(canvas, colTxt, std::max(U.colorX0 + 96, rowR.x + rowR.w - cwTxt - 14),
                                          rowR.y + 9, 12, U.colorW - 96, kTextDim);

            for (int i = 0; i < 16; ++i) {
                const int c = i % 8;
                const int r = i / 8;
                const ui::Color swCol = pal[static_cast<size_t>(i)].color;
                const bool equipped = (colorDistSq(swCol, curCol) == 0);
                const bool focused = rowFocused && (avatarColIdx_ == nOpts + i);
                const bool swLocked = isOutfitColorRow && !map_.isOutfitColorUnlocked(draftAvatarCfg_.outfitStyle, swCol);
                const ui::Rect swR{U.colorX0 + c * (U.swW + U.swGapX),
                                   U.stripY + r * (U.swH + U.swGapY),
                                   U.swW, U.swH};

                canvas.fillRect(swR, swCol, 6);
                if (swLocked) {
                    const ui::Color lockAccent = kGold;
                    ui::Rect pip{swR.x + swR.w - 11, swR.y + swR.h - 11, 9, 9};
                    canvas.fillRect(pip, ui::rgba(10, 14, 24, 230), 2);
                    canvas.strokeRect(pip, lockAccent, 1, 2);
                } else if (isOutfitColorRow && !outfitAllUnlocked) {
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
            std::string hslTxt = isCustom ? ("HSL " + formatHexColor(curCol)) : "Cor Livre HSL";
            ui::Color hslBorder = hslFocused ? kBorderFocus : (isCustom ? kEmeraldBorder : kBorderMuted);
            if (isOutfitColorRow && !outfitAllUnlocked && outfitSpec && outfitSpec->price > 0) {
                const int bPrice = map_.outfitAllColorsBundlePrice(outfitSpec->id);
                hslTxt = "Todas as Cores (" + formatIntDots(bPrice) + "G)";
                if (!hslFocused) hslBorder = currencyColor(outfitSpec->currency);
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

    const ui::Rect box = cartModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kGoldBorder);

    fonts_.bold.draw(canvas, "Carrinho de Compras", box.x + 28, box.y + 20, 26, kTextPrimary);
    fonts_.regular.draw(canvas, "[</>] Ajustar quantidade   [Quadrado/Triangulo] Remover item",
                        box.x + 28, box.y + 52, 15, kTextDim);

    int totalGold = 0;
    for (const auto& e : cart_) {
        if (e.qty <= 0) continue;
        totalGold += e.unitPrice * e.qty;
    }

    const int n = static_cast<int>(cart_.size());
    const int listY = box.y + 88;
    const int listH = box.h - 246;
    const int pitch = 56;
    const int visible = std::max(1, listH / pitch);
    const int start = std::clamp(cartFocusIdx_ - visible / 2, 0, std::max(0, n - visible));

    if (cart_.empty()) {
        fonts_.semibold.draw(canvas, "Seu carrinho esta vazio.", box.x + 28, listY + 30, 20, kTextSecondary);
    } else {
        canvas.setClip({box.x + 20, listY, box.w - 40, listH});
        for (int i = 0; i < visible && start + i < n; ++i) {
            const int idx = start + i;
            const auto& entry = cart_[static_cast<size_t>(idx)];
            ui::Rect row{box.x + 28, listY + i * pitch, box.w - 56, 48};
            const bool sel = (cartFocusIdx_ == idx);

            canvas.fillRect(row, sel ? kRowFocusBg : kRowBg, 10);
            if (sel) canvas.strokeRect(row, kBorderFocus, 2, 10);

            const std::string qtyTxt = "<  x" + std::to_string(entry.qty) + "  >";
            const std::string subTxt = formatPriceShort(entry.currency, entry.unitPrice * entry.qty);
            const int subW = fonts_.bold.measure(subTxt, 18);
            const int qtyW = fonts_.semibold.measure(qtyTxt, 17);

            fonts_.bold.draw(canvas, subTxt, row.x + row.w - subW - 18,
                             fonts_.bold.centeredY(row.y, row.h, 18), 18, currencyColor(entry.currency));
            fonts_.semibold.draw(canvas, qtyTxt, row.x + row.w - subW - qtyW - 44,
                                 fonts_.semibold.centeredY(row.y, row.h, 17), 17, kTextPrimary);
            fonts_.semibold.drawTruncated(canvas, entry.name, row.x + 18,
                                          fonts_.semibold.centeredY(row.y, row.h, 18),
                                          18, row.w - subW - qtyW - 80, sel ? kTextPrimary : kTextSecondary);
        }
        canvas.resetClip();
    }

    // Totals panel
    ui::Rect totals{box.x + 28, box.y + box.h - 148, box.w - 56, 56};
    canvas.fillRect(totals, kPanelSubBg, 12);
    canvas.strokeRect(totals, kBorderMuted, 1, 12);
    fonts_.semibold.draw(canvas, "Total:", totals.x + 18, fonts_.semibold.centeredY(totals.y, totals.h, 19), 19, kTextSecondary);

    const std::string gdTotal = formatIntDots(totalGold) + " Gold";
    const int gdW = fonts_.bold.measure(gdTotal, 20);
    fonts_.bold.draw(canvas, gdTotal, totals.x + totals.w - gdW - 18,
                     fonts_.bold.centeredY(totals.y, totals.h, 20), 20, kGold);

    const bool canAfford = (totalGold <= displayedGold());
    const std::string btnTxt = cart_.empty() ? "Voltar"
                             : (canAfford ? "Finalizar Compra e Aplicar" : "Saldo Insuficiente");
    ui::Rect confirmBtn{box.x + 28, box.y + box.h - 78, box.w - 56, 52};
    drawPillButton(canvas, fonts_, confirmBtn, btnTxt, cartFocusIdx_ == n,
                   cart_.empty() ? kBorderMuted : (canAfford ? kEmerald : kDanger));
}

void LoftScreen::renderTrophyWallModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = trophyModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kGoldBorder);

    fonts_.bold.draw(canvas, "Mural de Trofeus", box.x + 28, box.y + 20, 26, kTextPrimary);
    fonts_.regular.draw(canvas, "Selecione um dos 6 pedestais e escolha uma conquista desbloqueada",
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

    fonts_.semibold.draw(canvas, "Conquistas Disponiveis ([</>] Escolher  •  [X] Exibir  •  [Triangulo] Limpar)",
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

void LoftScreen::renderUnoModal(ui::Canvas& canvas, float nowSec) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = unoModalRect(canvas.width(), canvas.height());
    canvas.fillRect({box.x + 4, box.y + 8, box.w, box.h}, ui::rgba(0, 0, 0, 145), 22);
    canvas.gradientV(box, ui::rgba(14, 54, 43, 248), ui::rgba(9, 30, 34, 248));
    canvas.strokeRect(box, kEmeraldBorder, 2, 22);

    fonts_.bold.draw(canvas, "PSBox Cards (UNO)", box.x + 28, box.y + 18, 24, kTextPrimary);

    const std::string dirStr = (uno_.direction() >= 0) ? "Sentido: Horario" : "Sentido: Anti-horario";
    const int dirW = fonts_.semibold.measure(dirStr, 15);
    fonts_.semibold.draw(canvas, dirStr, box.x + box.w - dirW - 28, box.y + 22, 15, kTextSecondary);

    // 3 Bot opponent seats (Bot 1 left, Bot 2 top-center, Bot 3 right)
    auto drawBotSeat = [&](int botIdx, ui::Rect r) {
        const bool isHighlighted = !uno_.isGameOver() && (unoAnim_.highlightedSeat == botIdx);
        const bool isPenaltyVictim = (unoAnim_.phase == UnoAnimPhase::TurnBanner &&
                                      unoAnim_.event.affectedPlayer == botIdx &&
                                      (unoAnim_.event.skipped || unoAnim_.event.drawPenaltyCount > 0));
        const size_t cards = uno_.getHand(botIdx).size();

        if (isHighlighted) {
            canvas.fillRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, ui::rgba(250, 204, 21, 56), 15);
        }
        ui::Color seatBg = isHighlighted ? ui::rgba(16, 185, 129, 52)
                                         : (isPenaltyVictim ? ui::rgba(127, 29, 29, 140) : ui::rgba(10, 18, 28, 195));
        ui::Color seatBorder = isPenaltyVictim ? kDanger : (isHighlighted ? kGold : kBorderMuted);
        canvas.fillRect(r, seatBg, 12);
        canvas.strokeRect(r, seatBorder, (isHighlighted || isPenaltyVictim) ? 3 : 1, 12);

        fonts_.bold.draw(canvas, "Bot " + std::to_string(botIdx), r.x + 14, r.y + 10, 17,
                         isHighlighted ? kGold : kTextPrimary);
        fonts_.semibold.draw(canvas, std::to_string(cards) + (cards == 1 ? " carta" : " cartas"),
                             r.x + 14, r.y + 34, 15, kTextSecondary);

        // Miniature card-back fan
        int fanN = std::min<int>(5, static_cast<int>(cards));
        for (int k = 0; k < fanN; ++k) {
            ui::Rect cb{r.x + r.w - 30 - k * 10, r.y + 12, 18, 28};
            canvas.fillRect(cb, ui::rgba(30, 41, 59), 4);
            canvas.strokeRect(cb, ui::rgba(248, 250, 252, 180), 1, 4);
        }

        if (isHighlighted) {
            ui::Rect vezPill{r.x + r.w - 56, r.y - 12, 48, 20};
            canvas.fillRect(vezPill, kGold, 10);
            fonts_.bold.draw(canvas, "VEZ", vezPill.x + 10, fonts_.bold.centeredY(vezPill.y, vezPill.h, 11),
                             11, ui::rgba(15, 23, 42));
        }
        if (isPenaltyVictim) {
            const std::string pTxt = (unoAnim_.event.drawPenaltyCount > 0)
                                         ? ("+" + std::to_string(unoAnim_.event.drawPenaltyCount))
                                         : "PULADO";
            const int pw = fonts_.bold.measure(pTxt, 12) + 14;
            ui::Rect pPill{r.x + 10, r.y - 12, pw, 22};
            canvas.fillRect(pPill, kDanger, 11);
            fonts_.bold.draw(canvas, pTxt, pPill.x + 7, fonts_.bold.centeredY(pPill.y, pPill.h, 12),
                             12, kTextPrimary);
        }
    };

    drawBotSeat(1, unoSeatRect(box, 1));
    drawBotSeat(2, unoSeatRect(box, 2));
    drawBotSeat(3, unoSeatRect(box, 3));

    // Turn Announcement Banner between Bot 2 and Center Piles
    {
        ui::Rect banner{box.x + box.w / 2 - 280, box.y + 138, 560, 64};
        ui::Color accent = (unoAnim_.bannerAccent != 0) ? unoAnim_.bannerAccent : kEmerald;
        canvas.fillRect({banner.x + 2, banner.y + 4, banner.w, banner.h}, ui::rgba(0, 0, 0, 110), 16);
        canvas.fillRect(banner, ui::rgba(10, 17, 30, 236), 16);
        canvas.strokeRect(banner, accent, 2, 16);

        const float pulseR = 5.0f + 1.5f * std::sin(nowSec * 6.0f);
        canvas.fillCircle(static_cast<float>(banner.x + 24), static_cast<float>(banner.y + banner.h / 2),
                          pulseR, accent);

        const std::string title = unoAnim_.bannerTitle.empty()
                                      ? (uno_.currentPlayer() == 0 ? "Sua vez!" : ("Vez de Bot " + std::to_string(uno_.currentPlayer())))
                                      : unoAnim_.bannerTitle;
        const std::string sub = unoAnim_.bannerSubtitle;
        if (sub.empty()) {
            fonts_.bold.drawTruncated(canvas, title, banner.x + 42,
                                      fonts_.bold.centeredY(banner.y, banner.h, 18),
                                      18, banner.w - 60, kTextPrimary);
        } else {
            fonts_.bold.drawTruncated(canvas, title, banner.x + 42, banner.y + 10, 18, banner.w - 60, kTextPrimary);
            fonts_.semibold.drawTruncated(canvas, sub, banner.x + 42, banner.y + 36, 14, banner.w - 60,
                                          (uno_.currentPlayer() == 0 && !uno_.isGameOver()) ? kEmerald : kGold);
        }
    }

    // Center table: Draw pile & Top card (visual snapshot!) + Active color pill
    const auto& hand = uno_.getHand(0);
    const int handCount = static_cast<int>(hand.size());
    const int focus = std::clamp(unoHandIdx_, 0, handCount);
    const bool drawFocused = (focus == handCount) && (unoAnim_.phase == UnoAnimPhase::Idle) && (uno_.currentPlayer() == 0);

    const ui::Rect deckRect = unoDeckRect(box);
    if (drawFocused) {
        canvas.fillRect({deckRect.x - 4, deckRect.y - 4, deckRect.w + 8, deckRect.h + 8}, ui::rgba(253, 224, 71, 220), 14);
    }
    canvas.fillRect(deckRect, ui::rgba(15, 23, 42), 12);
    canvas.strokeRect(deckRect, ui::rgba(248, 250, 252, 200), 2, 12);
    fonts_.bold.draw(canvas, "UNO", deckRect.x + 22, deckRect.y + 42, 22, kDanger);
    fonts_.semibold.draw(canvas, "Comprar", deckRect.x + 14, deckRect.y + 78, 15, kTextPrimary);

    const ui::Rect topRect = unoTopPileRect(box);
    if (unoAnim_.phase == UnoAnimPhase::TurnBanner &&
        (unoAnim_.event.action == cards::UnoTurnAction::PlayCard ||
         unoAnim_.event.action == cards::UnoTurnAction::DrawAndPlay)) {
        const float p = std::clamp(unoAnim_.elapsedSec / std::max(0.01f, unoAnim_.durationSec), 0.0f, 1.0f);
        const int pad = static_cast<int>(std::lround(4.0f + 12.0f * p));
        const uint8_t ringA = static_cast<uint8_t>(std::lround(210.0f * (1.0f - p)));
        canvas.strokeRect({topRect.x - pad, topRect.y - pad, topRect.w + pad * 2, topRect.h + pad * 2},
                          ui::withAlpha(unoCardColor(unoAnim_.displayActiveColor), ringA), 3, 14);

        const std::string callout = unoSpecialCallout(unoAnim_.event);
        if (!callout.empty()) {
            const int cw = fonts_.bold.measure(callout, 13) + 18;
            ui::Rect callPill{topRect.x + (topRect.w - cw) / 2, topRect.y - 32, cw, 24};
            canvas.fillRect(callPill, unoCardColor(unoAnim_.displayActiveColor), 12);
            canvas.strokeRect(callPill, ui::rgba(248, 250, 252, 220), 1, 12);
            fonts_.bold.draw(canvas, callout, callPill.x + 9,
                             fonts_.bold.centeredY(callPill.y, callPill.h, 13), 13, kTextPrimary);
        }
    }
    drawUnoCardBox(canvas, fonts_, topRect, unoAnim_.displayTopCard, false, false, false);

    // Active color indicator (synchronized with visual snapshot)
    const ui::Color actCol = unoCardColor(unoAnim_.displayActiveColor);
    const std::string actTxt = std::string("Cor ativa: ") + unoColorLabelPt(unoAnim_.displayActiveColor);
    const int actW = fonts_.bold.measure(actTxt, 15) + 34;
    ui::Rect actPill{box.x + (box.w - actW) / 2, box.y + box.h / 2 + 40, actW, 32};
    canvas.fillRect(actPill, ui::rgba(10, 15, 25, 215), 16);
    canvas.strokeRect(actPill, actCol, 2, 16);
    canvas.fillCircle(static_cast<float>(actPill.x + 16), static_cast<float>(actPill.y + 16), 7.0f, actCol);
    fonts_.bold.draw(canvas, actTxt, actPill.x + 28, fonts_.bold.centeredY(actPill.y, actPill.h, 15), 15, kTextPrimary);

    // Status message (synchronized with CardFlight so play result is not spoiled mid-air)
    std::string status = (unoAnim_.phase == UnoAnimPhase::CardFlight)
                             ? unoAnim_.bannerTitle
                             : uno_.statusMessage();
    if (uno_.isGameOver() && unoAnim_.phase == UnoAnimPhase::Idle) {
        if (uno_.winner() == 0) {
            if (onlineAccount_) {
                status = unoVerifiedGold_ > 0
                             ? ("PARABENS! Voce venceu a partida! (+" + std::to_string(unoVerifiedGold_) +
                                " Gold) ([X] ou [Triangulo] para Novo Jogo)")
                             : "PARABENS! Voce venceu a partida! ([X] ou [Triangulo] para Novo Jogo)";
            } else {
                status = "PARABENS! Voce venceu a partida! (+5 Gold) ([X] ou [Triangulo] para Novo Jogo)";
            }
        } else {
            status = "Bot " + std::to_string(uno_.winner()) + " venceu! ([X] ou [Triangulo] para Novo Jogo)";
        }
    }
    const int sw = std::min(box.w - 80, fonts_.semibold.measure(status, 17));
    fonts_.semibold.drawTruncated(canvas, status, box.x + (box.w - sw) / 2, box.y + box.h / 2 + 84,
                                  17, box.w - 80, uno_.isGameOver() ? kGold : kTextPrimary);

    // Player 0 hand at bottom
    const int cardW = 84;
    const int cardH = 118;
    const int availW = box.w - 80;
    const int step = (handCount <= 1) ? cardW : std::min(cardW + 10, (availW - cardW) / std::max(1, handCount - 1));
    const int totalW = (handCount == 0) ? 0 : (cardW + (handCount - 1) * step);
    const int startX = box.x + (box.w - totalW) / 2;
    const int baseY = box.y + box.h - cardH - 30;
    const bool playerInteractive = !uno_.isGameOver() && uno_.currentPlayer() == 0 && unoAnim_.phase == UnoAnimPhase::Idle;

    for (int i = 0; i < handCount; ++i) {
        const bool playable = playerInteractive && uno_.canPlayCard(0, i);
        const bool isFocused = playerInteractive && (focus == i);
        int lift = isFocused ? 22 : (playable ? 10 : 0);
        ui::Rect cr{startX + i * step, baseY - lift, cardW, cardH};
        drawUnoCardBox(canvas, fonts_, cr, hand[static_cast<size_t>(i)], playable, isFocused, playerInteractive);
    }
    if (playerInteractive && focus >= 0 && focus < handCount) {
        const bool playable = uno_.canPlayCard(0, focus);
        ui::Rect cr{startX + focus * step, baseY - 22, cardW, cardH};
        drawUnoCardBox(canvas, fonts_, cr, hand[static_cast<size_t>(focus)], playable, true, true);
    }

    // Animated Card Flight overlay (rendered above table & banner)
    if (unoAnim_.phase == UnoAnimPhase::CardFlight && unoAnim_.durationSec > 0.0f) {
        const float t = std::clamp(unoAnim_.elapsedSec / unoAnim_.durationSec, 0.0f, 1.0f);
        const float u = 1.0f - std::pow(1.0f - t, 3.0f);
        const float arcY = -36.0f * 4.0f * t * (1.0f - t);

        ui::Rect srcRect{};
        ui::Rect dstRect{};
        if (unoAnim_.event.action == cards::UnoTurnAction::DrawAndPass) {
            srcRect = deckRect;
            dstRect = unoSeatRect(box, unoAnim_.event.actingPlayer);
        } else {
            srcRect = (unoAnim_.event.actingPlayer == 0 && unoAnim_.hasCustomStartRect)
                          ? unoAnim_.customStartRect
                          : unoSeatRect(box, unoAnim_.event.actingPlayer);
            dstRect = topRect;
        }

        const float srcCx = static_cast<float>(srcRect.x) + static_cast<float>(srcRect.w) * 0.5f;
        const float srcCy = static_cast<float>(srcRect.y) + static_cast<float>(srcRect.h) * 0.5f;
        const float dstCx = static_cast<float>(dstRect.x) + static_cast<float>(dstRect.w) * 0.5f;
        const float dstCy = static_cast<float>(dstRect.y) + static_cast<float>(dstRect.h) * 0.5f;

        const float cx = srcCx + (dstCx - srcCx) * u;
        const float cy = srcCy + (dstCy - srcCy) * u + arcY;

        const float popScale = 1.0f + 0.12f * std::sin(t * 3.1415926f);
        const int baseFlyW = 92;
        const int baseFlyH = 130;
        const int flyH = static_cast<int>(std::lround(static_cast<float>(baseFlyH) * popScale));

        const bool isBotPlay = (unoAnim_.event.actingPlayer > 0 &&
                                unoAnim_.event.action != cards::UnoTurnAction::DrawAndPass);
        const bool isDraw = (unoAnim_.event.action == cards::UnoTurnAction::DrawAndPass);

        float scaleX = 1.0f;
        bool showBack = isDraw;
        if (isBotPlay) {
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

        canvas.fillRect({flyRect.x + 6, flyRect.y + 10, flyRect.w, flyRect.h}, ui::rgba(0, 0, 0, 120), 11);
        if (showBack) {
            drawUnoCardBack(canvas, fonts_, flyRect, scaleX >= 0.45f);
        } else {
            drawUnoCardBox(canvas, fonts_, flyRect, unoAnim_.event.card, true, false, false, scaleX >= 0.45f);
        }
    }
}

void LoftScreen::renderMiniConsoleModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = miniConsoleModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kBorderFocus);

    fonts_.bold.draw(canvas, "Mini Videogame — Minigames", box.x + 28, box.y + 22, 24, kTextPrimary);
    fonts_.regular.draw(canvas, "Escolha um jogo para iniciar", box.x + 28, box.y + 54, 15, kTextDim);
    canvas.fillRect({box.x + 24, box.y + 84, box.w - 48, 1}, ui::rgba(255, 255, 255, 24));

    struct MiniOption {
        const char* title;
        const char* desc;
        ui::Color accent;
    };
    static constexpr std::array<MiniOption, 4> kOptions = {{
        {"PSBox Cards (UNO)", "Partida 4 jogadores com bots e jogadas animadas", kEmerald},
        {"Texas Hold'em Poker", "Mesa 4 assentos com blinds, all-in, side pots e bots", kGold},
        {"PSBox Kart (SNES)", "Copa de 4 pistas • PSBox Gold pelo pódio final", ui::rgba(236, 72, 153)},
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
        fonts_.bold.draw(canvas, i == 3 ? tcg::tcgText(kOptions[3].title) : kOptions[static_cast<size_t>(i)].title, row.x + 40, row.y + 15, 20,
                         sel ? kTextPrimary : kTextSecondary);
        fonts_.regular.drawTruncated(canvas, i == 3 ? tcg::tcgText(kOptions[3].desc) : kOptions[static_cast<size_t>(i)].desc, row.x + 40, row.y + 44,
                                     14, row.w - 58, kTextDim);
    }

    const char* footer = "Aperte [X] para jogar ou [O] para voltar ao Loft";
    const int fw = fonts_.semibold.measure(footer, 14);
    fonts_.semibold.draw(canvas, footer, box.x + (box.w - fw) / 2, box.y + box.h - 42, 14, kTextSecondary);
}

void LoftScreen::renderMultiplayerModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = multiplayerModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, map_.wallet().p2pRoomCode.empty() ? kBorderMuted : kEmeraldBorder);

    fonts_.bold.draw(canvas, "Multiplayer P2P do Loft", box.x + 28, box.y + 22, 26, kTextPrimary);
    fonts_.regular.draw(canvas, "Convide amigos com o codigo da sua sala P2P", box.x + 28, box.y + 56, 16, kTextDim);

    const bool active = !map_.wallet().p2pRoomCode.empty();
    ui::Rect codePanel{box.x + 28, box.y + 98, box.w - 56, 164};
    canvas.fillRect(codePanel, kPanelSubBg, 14);
    canvas.strokeRect(codePanel, active ? kEmeraldBorder : kBorderMuted, 1, 14);

    if (!active) {
        const char* offTxt = "Nenhuma sessao P2P ativa";
        int ow = fonts_.semibold.measure(offTxt, 22);
        fonts_.semibold.draw(canvas, offTxt, codePanel.x + (codePanel.w - ow) / 2, codePanel.y + 50, 22, kTextSecondary);
        const char* sub = "Gere um codigo PSBX-XXXX para hospedar visitas no seu Loft.";
        int sw = fonts_.regular.measure(sub, 16);
        fonts_.regular.draw(canvas, sub, codePanel.x + (codePanel.w - sw) / 2, codePanel.y + 92, 16, kTextDim);

        ui::Rect btn{box.x + 80, box.y + box.h - 86, box.w - 160, 52};
        drawPillButton(canvas, fonts_, btn, "Gerar Codigo da Sala P2P", true, kEmerald);
    } else {
        const char* onTxt = "Codigo da Sala P2P Ativa";
        int ow = fonts_.semibold.measure(onTxt, 16);
        fonts_.semibold.draw(canvas, onTxt, codePanel.x + (codePanel.w - ow) / 2, codePanel.y + 22, 16, kEmerald);

        const int cw = fonts_.bold.measure(map_.wallet().p2pRoomCode, 44);
        fonts_.bold.draw(canvas, map_.wallet().p2pRoomCode, codePanel.x + (codePanel.w - cw) / 2,
                         codePanel.y + 58, 44, kTextPrimary);

        const char* sub = "Compartilhe este codigo com seus amigos.";
        int sw = fonts_.regular.measure(sub, 15);
        fonts_.regular.draw(canvas, sub, codePanel.x + (codePanel.w - sw) / 2, codePanel.y + 122, 15, kTextDim);

        const int btnW = (box.w - 72) / 2;
        ui::Rect endBtn{box.x + 28, box.y + box.h - 86, btnW, 52};
        ui::Rect regenBtn{box.x + 44 + btnW, box.y + box.h - 86, btnW, 52};
        drawPillButton(canvas, fonts_, endBtn, "Encerrar Sessao", settingsFocusIdx_ == 0, kDanger);
        drawPillButton(canvas, fonts_, regenBtn, "Gerar Novo Codigo", settingsFocusIdx_ == 1, kAccentBlue);
    }
}

void LoftScreen::renderSettingsModal(ui::Canvas& canvas) {
    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);

    const ui::Rect box = settingsModalRect(canvas.width(), canvas.height());
    drawModalFrame(canvas, box, kBorderFocus);

    fonts_.bold.draw(canvas, "Configuracoes do Loft", box.x + 28, box.y + 22, 26, kTextPrimary);

    // Interactive lighting toggle row
    ui::Rect lightRow{box.x + 28, box.y + 76, box.w - 56, 72};
    canvas.fillRect(lightRow, kRowFocusBg, 12);
    canvas.strokeRect(lightRow, kBorderFocus, 2, 12);

    fonts_.semibold.draw(canvas, "Iluminacao Local", lightRow.x + 18, lightRow.y + 12, 19, kTextPrimary);
    fonts_.regular.draw(canvas, "Alterna entre sombras das luminarias e luz geral da sala",
                        lightRow.x + 18, lightRow.y + 40, 14, kTextDim);

    const bool lightOn = map_.wallet().roomLightOn;
    const std::string modeTxt = lightOn ? "<  Luz Geral Acesa  >" : "<  Luz Real Dinamica  >";
    const int mw = fonts_.bold.measure(modeTxt, 18) + 28;
    ui::Rect modePill{lightRow.x + lightRow.w - mw - 18, lightRow.y + 17, mw, 38};
    canvas.fillRect(modePill, lightOn ? kGoldBg : ui::rgba(59, 130, 246, 45), 10);
    canvas.strokeRect(modePill, lightOn ? kGoldBorder : kBorderFocus, 1, 10);
    fonts_.bold.draw(canvas, modeTxt, modePill.x + 14,
                     fonts_.bold.centeredY(modePill.y, modePill.h, 18), 18,
                     lightOn ? kGold : ui::rgba(147, 197, 253));

    // Account & Wallet Summary
    ui::Rect walletBox{box.x + 28, box.y + 168, box.w - 56, box.h - 196};
    canvas.fillRect(walletBox, kPanelSubBg, 14);
    canvas.strokeRect(walletBox, kBorderMuted, 1, 14);

    fonts_.bold.draw(canvas, "Conta & Carteira", walletBox.x + 20, walletBox.y + 16, 20, kTextPrimary);

    const std::string accountInfo =
        "Gamertag: " + (map_.wallet().gamertag.empty() ? std::string("Player") : map_.wallet().gamertag) +
        "   •   Tempo Ativo: " + formatDurationMinSec(map_.wallet().totalPlaySeconds);
    fonts_.semibold.draw(canvas, accountInfo, walletBox.x + 20, walletBox.y + 48, 16, kTextSecondary);

    // Unified Gold currency card inside summary
    ui::Rect gdCard{walletBox.x + 20, walletBox.y + 82, walletBox.w - 40, 56};
    canvas.fillRect(gdCard, kGoldBg, 10);
    canvas.strokeRect(gdCard, kGoldBorder, 1, 10);
    fonts_.semibold.draw(canvas, "Saldo PSBox Gold", gdCard.x + 14, gdCard.y + 8, 13, kTextSecondary);
    fonts_.bold.draw(canvas, formatIntDots(displayedGold()) + " Gold", gdCard.x + 14, gdCard.y + 27, 20, kGold);

    fonts_.semibold.draw(canvas, "Ultimas Transacoes", walletBox.x + 20, walletBox.y + 154, 16, kTextSecondary);
    canvas.fillRect({walletBox.x + 20, walletBox.y + 180, walletBox.w - 40, 1}, ui::rgba(255, 255, 255, 22));

    const auto& txs = map_.wallet().transactions;
    int ty = walletBox.y + 190;
    if (txs.empty()) {
        fonts_.regular.draw(canvas, "Nenhuma transacao registrada ainda.", walletBox.x + 20, ty + 12, 16, kTextDim);
    } else {
        const int maxShown = 6;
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

            std::string descTxt = tx.date.empty() ? tx.description : (tx.date + " • " + tx.description);
            fonts_.regular.drawTruncated(canvas, descTxt, row.x + 12,
                                         fonts_.regular.centeredY(row.y, row.h, 15),
                                         15, row.w - dw - 36, kTextSecondary);
        }
    }
}

} // namespace xc::loft
