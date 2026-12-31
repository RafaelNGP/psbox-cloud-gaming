// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/kart/kart_ui.h"
#include "loft/loft_text.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <limits>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#include "input/controller.h"
#include "loft/loft_renderer.h"
#include "loft/minigames/kart/kart_room.h"
#include "platform/platform.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "util/log.h"
#include "util/poll_policy.h"

extern const unsigned char xc_kart_font[];
extern const std::size_t xc_kart_font_size;

namespace xc::loft::kart {
namespace {

constexpr int kIntW = 480;
constexpr int kIntH = 270;
constexpr size_t kMaxReplayRuns = 24000;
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
    {"Versus Local", {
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
        "............"}, false},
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
        "....####...."}, false},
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

using PixelIcon12 = const char* const[12];

constexpr const char* kIconFlag[12] = {
    ".##.........",
    ".##.####.###",
    ".##.##..#...",
    ".##.####.###",
    ".##.##..#...",
    ".##.####.###",
    ".##.........",
    ".##.........",
    ".##.........",
    ".##.........",
    ".##.........",
    "####........"};

constexpr const char* kIconKey[12] = {
    "...#####....",
    "..##...##...",
    ".##..#..##..",
    ".##.....##..",
    "..##...##...",
    "...#####....",
    ".....##.....",
    ".....####...",
    ".....##.....",
    ".....#####..",
    ".....##.....",
    ".....##....."};

constexpr const char* kIconStop[12] = {
    "...######...",
    ".##......##.",
    ".#.#....#.#.",
    "#...#..#...#",
    "#....##....#",
    "#....##....#",
    "#...#..#...#",
    ".#.#....#.#.",
    ".##......##.",
    "...######...",
    "............",
    "............"};

constexpr const char* kIconEye[12] = {
    "............",
    "............",
    "...######...",
    ".##......##.",
    "#...####...#",
    "#..######..#",
    "#...####...#",
    ".##......##.",
    "...######...",
    "............",
    "............",
    "............"};

constexpr const char* kIconTrack[12] = {
    "............",
    "..########..",
    ".##......##.",
    "#..######..#",
    "#.##....##.#",
    "#.##....##.#",
    "#..######..#",
    ".##......##.",
    "..########..",
    "............",
    "####....####",
    "............"};

constexpr const char* kIconGauge[12] = {
    "...######...",
    ".##......##.",
    "#..#....#..#",
    "#.....##...#",
    "#....##....#",
    "#...##.....#",
    "#..####....#",
    ".#..##....#.",
    "..##....##..",
    "............",
    ".##########.",
    "............"};

constexpr const char* kIconCheck[12] = {
    "............",
    "..........##",
    ".........###",
    "........###.",
    ".......###..",
    "##....###...",
    "###..###....",
    ".######.....",
    "..####......",
    "...##.......",
    "............",
    "............"};

void drawKartPixelIcon(ui::Canvas& canvas, const char* const icon[12], int x, int y, ui::Color color, int pixel = 3) {
    for (int row = 0; row < 12; ++row) {
        const char* line = icon[row];
        for (int col = 0; col < 12; ++col) {
            if (line[col] == '#') {
                canvas.fillRect({x + col * pixel, y + row * pixel, pixel, pixel}, color);
            }
        }
    }
}

bool isPureAscii(std::string_view text) {
    for (unsigned char ch : text) {
        if (ch >= 0x80u) return false;
    }
    return true;
}

const ui::Font& kartArcadeFont(const ui::Font& pixel, const ui::Font& fallback, std::string_view text) {
    return isPureAscii(text) ? pixel : fallback;
}

struct KartSplitMetrics {
    int pixelSize = 8;
    int stepHeight = 64;
    int topEdge = 824;
    int edgeAtY(int localY) const {
        return topEdge - (std::max(0, localY) / stepHeight) * pixelSize;
    }
};

constexpr ui::Color kArcadeInk = ui::rgba(13, 29, 55);
constexpr ui::Color kArcadeDeep = ui::rgba(7, 15, 29);
constexpr ui::Color kArcadeYellow = ui::rgba(255, 213, 42);
constexpr ui::Color kArcadePanel = ui::rgba(18, 34, 62, 240);
constexpr ui::Color kArcadeTrim = ui::rgba(56, 98, 158);
constexpr ui::Color kArcadeLight = ui::rgba(141, 220, 255);

KartSplitMetrics drawKartSplitBackdrop(ui::Canvas& canvas, ui::Rect box, int edgePct, ui::Color ink, ui::Color red) {
    KartSplitMetrics m;
    m.pixelSize = 2 * kScale;
    m.stepHeight = 8 * m.pixelSize;
    m.topEdge = (box.w * edgePct / 100 / m.pixelSize) * m.pixelSize;
    for (int y = 0; y < box.h; y += m.stepHeight) {
        const int edge = m.topEdge - (y / m.stepHeight) * m.pixelSize;
        const int height = std::min(m.stepHeight, box.h - y);
        canvas.fillRect({box.x, box.y + y, edge, height}, ink);
        canvas.fillRect({box.x + edge, box.y + y, 2 * m.pixelSize, height}, red);
    }
    return m;
}

void drawKartCheckeredBadge(ui::Canvas& canvas, int x, int y, int cols, int rows, int cell,
                            ui::Color colA, ui::Color colB = ui::rgba(0, 0, 0, 0)) {
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const bool even = ((r + c) & 1) == 0;
            if (even) {
                canvas.fillRect({x + c * cell, y + r * cell, cell, cell}, colA);
            } else if (ui::alphaOf(colB) > 0) {
                canvas.fillRect({x + c * cell, y + r * cell, cell, cell}, colB);
            }
        }
    }
}

void drawKartSlantedBar(ui::Canvas& canvas, ui::Rect row, int clipRightX, ui::Color fillCol, ui::Color accentCol) {
    for (int y = 0; y < row.h; y += 2) {
        const int x = row.x + (row.h - y) / 5;
        const int drawW = std::min(row.w, std::max(0, clipRightX - x));
        if (drawW > 0) {
            canvas.fillRect({x, row.y + y, drawW, 2}, fillCol);
            canvas.fillRect({x, row.y + y, std::min(8, drawW), 2}, accentCol);
        }
    }
}

void drawKartAngledRect(ui::Canvas& canvas, ui::Rect rect, int cut, ui::Color color) {
    const int c = std::clamp(cut, 0, std::min(rect.w, rect.h) / 2);
    if (rect.h > 2 * c) {
        canvas.fillRect({rect.x, rect.y + c, rect.w, rect.h - 2 * c}, color);
    }
    for (int row = 0; row < c; ++row) {
        const int inset = c - row;
        if (rect.w > 2 * inset) {
            canvas.fillRect({rect.x + inset, rect.y + row, rect.w - 2 * inset, 1}, color);
            canvas.fillRect({rect.x + inset, rect.y + rect.h - 1 - row, rect.w - 2 * inset, 1}, color);
        }
    }
}

void drawKartAngledFrame(ui::Canvas& canvas, ui::Rect rect, int cut,
                         ui::Color trimCol, ui::Color lightCol, ui::Color panelCol) {
    drawKartAngledRect(canvas, {rect.x + 4, rect.y + 6, rect.w, rect.h}, cut, ui::rgba(4, 10, 22, 150));
    drawKartAngledRect(canvas, rect, cut, kArcadeDeep);
    const int a = 3, b = 6;
    drawKartAngledRect(canvas, {rect.x + a, rect.y + a, rect.w - 2 * a, rect.h - 2 * a}, std::max(0, cut - a), trimCol);
    drawKartAngledRect(canvas, {rect.x + b, rect.y + b, rect.w - 2 * b, rect.h - 2 * b}, std::max(0, cut - b), panelCol);
    if (rect.w > 32) {
        canvas.fillRect({rect.x + 16, rect.y + 7, rect.w - 32, 3}, lightCol);
    }
}

int drawKartKeyCap(ui::Canvas& canvas, const ui::Fonts& fonts, const char* keyLabel, int x, int cy) {
    const int kw = fonts.bold.measure(keyLabel, 16) + 20;
    const int kh = 30;
    const ui::Rect r{x, cy - kh / 2, kw, kh};
    canvas.fillRect(r, ui::rgba(255, 255, 255, 34), 6);
    canvas.strokeRect(r, ui::rgba(255, 255, 255, 110), 1, 6);
    fonts.bold.draw(canvas, keyLabel, r.x + 10, fonts.bold.centeredY(r.y, r.h, 16), 16, kArcadeYellow);
    return kw;
}

struct KartFooterHint {
    const char* keyText;
    ui::PadButton padBtn;
    bool useArrows;
    std::string label;
};

void drawKartFooterBar(ui::Canvas& canvas, const ui::Fonts& fonts, const ui::Font& pixel,
                       ui::Rect box, int leftX, const std::vector<KartFooterHint>& hints,
                       int rightBtnX = -1, const char* rightText = nullptr,
                       const char* rightKey = nullptr, ui::PadButton rightPad = ui::PadButton::Triangle) {
    const ui::Rect footer{box.x, box.y + box.h - 108, box.w, 108};
    canvas.fillRect(footer, kArcadeInk);
    const bool kb = ui::g_keyboardHints.load();
    const ui::GlyphStyle style = ui::g_glyphStyle.load();
    const int footerCy = footer.y + footer.h / 2;
    const int textPx = 22;
    int hintX = leftX;
    for (const auto& h : hints) {
        if (kb || h.useArrows) {
            hintX += drawKartKeyCap(canvas, fonts, h.keyText, hintX, footerCy) + 12;
        } else {
            ui::drawFaceButton(canvas, fonts.bold, style, h.padBtn,
                               static_cast<float>(hintX + 15), static_cast<float>(footerCy), 15.0f);
            hintX += 42;
        }
        const auto& lblFont = kartArcadeFont(pixel, fonts.bold, h.label);
        const int drawPx = (&lblFont == &pixel) ? textPx : 19;
        hintX = lblFont.draw(canvas, h.label, hintX, lblFont.centeredY(footer.y, footer.h, drawPx),
                             drawPx, kTextSecondary) + 38;
    }
    if (rightText && rightBtnX > 0) {
        const auto& rFont = kartArcadeFont(pixel, fonts.bold, rightText);
        const int rPx = (&rFont == &pixel) ? 21 : 18;
        const int rW = rFont.measure(rightText, rPx);
        const int rTextX = rightBtnX - rW;
        if (kb && rightKey) {
            const int capW = fonts.bold.measure(rightKey, 16) + 20;
            drawKartKeyCap(canvas, fonts, rightKey, rTextX - capW - 12, footerCy);
        } else {
            ui::drawFaceButton(canvas, fonts.bold, style, rightPad,
                               static_cast<float>(rTextX - 27), static_cast<float>(footerCy), 15.0f);
        }
        rFont.draw(canvas, rightText, rTextX, rFont.centeredY(footer.y, footer.h, rPx), rPx, kTextPrimary);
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

ui::Rect kartViewportRect(int cw, int ch, bool compact43 = false) {
    if (compact43 && cw >= 1920) {
        return {240, 0, 1440, ch};
    }
    return {0, 0, cw, ch};
}

constexpr KartMenuMode kResumeMenuMode = {
    "Continuar Copa", {
        "..##........",
        "..####......",
        "..######....",
        "..########..",
        "..##########",
        "..##########",
        "..##########",
        "..########..",
        "..######....",
        "..####......",
        "..##........",
        "............"}};

// The menu is drawn and hit-tested in the Loft's 1920 x 1080 logical space.
struct KartMenuLayout {
    ui::Rect box;
    bool hasResume = false;

    ui::Rect mode(int index) const {
        if (hasResume) {
            return {box.x + 104, box.y + 292 + index * 77, 560, 68};
        }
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
    const int mh = std::min(500, box.h - 40);
    return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2, mw, mh};
}

ui::Rect garageModalRect(ui::Rect box) {
    const int mw = std::min(960, box.w - 40);
    const int mh = std::min(560, box.h - 40);
    return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2, mw, mh};
}

ui::Rect emptyLoftModalRect(ui::Rect box) {
    const int mw = std::min(780, box.w - 80);
    const int mh = 410;
    return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2, mw, mh};
}

ui::Rect emptyLoftOkRect(ui::Rect modal) {
    const int bw = 280;
    const int bh = 62;
    return {modal.x + (modal.w - bw) / 2, modal.y + modal.h - 122, bw, bh};
}

struct KartOnlineLayout {
    ui::Rect box;
    bool compact = false;

    int leftX() const { return box.x + (compact ? 56 : 104); }
    int rowW() const { return compact ? 420 : 520; }
    ui::Rect modeRow(int idx) const {
        return {leftX(), box.y + 344 + idx * 102, rowW(), 80};
    }
    ui::Rect rightCard() const {
        if (compact) return {box.x + 662, box.y + 128, box.w - 712, 780};
        return {box.x + 886, box.y + 128, box.w - 956, 780};
    }
    ui::Rect pinModal() const {
        const int mw = std::min(820, box.w - 80);
        const int mh = 480;
        return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2 - 20, mw, mh};
    }
    ui::Rect pinBtn(int idx) const {
        const ui::Rect m = pinModal();
        const int gap = 18;
        const int bw = (m.w - 72 - gap * 2) / 3;
        return {m.x + 36 + idx * (bw + gap), m.y + 272, bw, 84};
    }
    ui::Rect readyModal() const {
        const int mw = std::min(760, box.w - 80);
        const int mh = 420;
        return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2 - 20, mw, mh};
    }
    ui::Rect readyBtn(int idx) const {
        const ui::Rect m = readyModal();
        const int gap = 24;
        const int bw = (m.w - 96 - gap) / 2;
        return {m.x + 48 + idx * (bw + gap), m.y + 292, bw, 68};
    }
    ui::Rect fillingCard() const {
        const int mw = std::min(1080, box.w - 80);
        const int mh = 650;
        return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2 - 26, mw, mh};
    }
    ui::Rect fillingCancelBtn() const {
        const ui::Rect c = fillingCard();
        const int bw = 340;
        return {c.x + (c.w - bw) / 2, c.y + c.h - 92, bw, 60};
    }
};

struct KartRoomLayout {
    ui::Rect box;
    bool compact = false;

    int leftX() const { return box.x + (compact ? 56 : 104); }
    int rowW() const { return compact ? 420 : 520; }
    ui::Rect actionRow(int idx) const {
        return {leftX(), box.y + 332 + idx * 88, rowW(), 74};
    }
    ui::Rect roleToggle() const {
        return {leftX(), box.y + 728, rowW(), 64};
    }
    ui::Rect rightCard() const {
        if (compact) return {box.x + 662, box.y + 128, box.w - 712, 780};
        return {box.x + 886, box.y + 128, box.w - 956, 780};
    }
};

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

const ui::Font& kartPixelFont(const ui::Font& fallback) {
    static ui::Font silkscreen;
    static const bool loaded = silkscreen.loadMemory(xc_kart_font, xc_kart_font_size - 1, "Silkscreen");
    if (loaded) {
        // Chain Silkscreen -> fallback (Inter-Bold) -> cjkFallback (NanumGothic)
        // so Hangul and accented glyphs never render invisible in Kart HUD/menus.
        silkscreen.setFallback(&fallback);
        silkscreen.setScale(fallback.scale());
        return silkscreen;
    }
    return fallback;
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
    const int s = canvas.scaleDiv();
    if (s > 1) {
        box = {box.x / s, box.y / s, std::max(0, (box.x + box.w + s - 1) / s - box.x / s),
               std::max(0, (box.y + box.h + s - 1) / s - box.y / s)};
    }
    uint32_t* px = canvas.data();
    const int cw = canvas.bufferWidth();
    const int ch = canvas.bufferHeight();
    const int x0 = std::max(0, box.x);
    const int y0 = std::max(0, box.y);
    const int x1 = std::min(cw, box.x + box.w);
    const int y1 = std::min(ch, box.y + box.h);
    if (x1 <= x0 || y1 <= y0) return;

    const float invHalfW = 2.0f / static_cast<float>(std::max(1, x1 - x0));
    const float invHalfH = 2.0f / static_cast<float>(std::max(1, y1 - y0));
    const float cx = static_cast<float>(x0 + x1) * 0.5f;
    const float cy = static_cast<float>(y0 + y1) * 0.5f;

    // Precompute per-X vignette & gentle aperture grille triad multipliers (cached across frames!)
    const int rw = x1 - x0;
    static thread_local int s_cachedRw = 0;
    static thread_local int s_cachedX0 = 0;
    static thread_local float s_cachedCx = 0.0f;
    static thread_local std::vector<uint8_t> s_vigX;
    if (s_cachedRw != rw || s_cachedX0 != x0 || s_cachedCx != cx) {
        s_vigX.resize(static_cast<size_t>(rw));
        for (int i = 0; i < rw; ++i) {
            const float nx = (static_cast<float>(x0 + i) - cx) * invHalfW; // [-1..1]
            const float d2 = nx * nx;
            const float edge = std::max(0.0f, d2 - 0.62f) / 0.38f;
            s_vigX[static_cast<size_t>(i)] = static_cast<uint8_t>(std::lround(edge * edge * 48.0f));
        }
        s_cachedRw = rw;
        s_cachedX0 = x0;
        s_cachedCx = cx;
    }
    const uint8_t* __restrict__ vigX = s_vigX.data();

#if defined(__ARM_NEON)
    alignas(16) static constexpr int16_t kTriadR[3][8] = {
        { 6, -2, -2,  6, -2, -2,  6, -2},
        {-2, -2,  6, -2, -2,  6, -2, -2},
        {-2,  6, -2, -2,  6, -2, -2,  6},
    };
    alignas(16) static constexpr int16_t kTriadG[3][8] = {
        {-2,  6, -2, -2,  6, -2, -2,  6},
        { 6, -2, -2,  6, -2, -2,  6, -2},
        {-2, -2,  6, -2, -2,  6, -2, -2},
    };
    alignas(16) static constexpr int16_t kTriadB[3][8] = {
        {-2, -2,  6, -2, -2,  6, -2, -2},
        {-2,  6, -2, -2,  6, -2, -2,  6},
        { 6, -2, -2,  6, -2, -2,  6, -2},
    };
    const int16x8_t vTriR[3] = {vld1q_s16(kTriadR[0]), vld1q_s16(kTriadR[1]), vld1q_s16(kTriadR[2])};
    const int16x8_t vTriG[3] = {vld1q_s16(kTriadG[0]), vld1q_s16(kTriadG[1]), vld1q_s16(kTriadG[2])};
    const int16x8_t vTriB[3] = {vld1q_s16(kTriadB[0]), vld1q_s16(kTriadB[1]), vld1q_s16(kTriadB[2])};
    const int16x8_t vMinS = vdupq_n_s16(145);
#endif

    for (int y = y0; y < y1; ++y) {
        uint32_t* __restrict__ row = px + static_cast<size_t>(y) * static_cast<size_t>(cw) + x0;
        const int scanPhase = y & 3;
        // Every 4th pixel row = crisp 270p CRT scanline groove (~18% dim); peak rows slightly warm
        const int baseScale = (scanPhase == 3) ? 210 : ((scanPhase == 0) ? 260 : 252);
        const float ny = (static_cast<float>(y) - cy) * invHalfH;
        const float edgeY = std::max(0.0f, ny * ny - 0.62f) / 0.38f;
        const int vigY = static_cast<int>(std::lround(edgeY * edgeY * 54.0f));

        int i = 0;
        int triad = 0;
#if defined(__ARM_NEON)
        const int16x8_t vBase = vdupq_n_s16(static_cast<int16_t>(baseScale - vigY));
        for (; i + 8 <= rw; i += 8) {
            uint8_t* ptr = reinterpret_cast<uint8_t*>(row + i);
            uint8x8x4_t p = vld4_u8(ptr);
            const int16x8_t vVx = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(vigX + i)));
            const int16x8_t vS = vmaxq_s16(vMinS, vsubq_s16(vBase, vVx));
            const uint16x8_t vSr = vreinterpretq_u16_s16(vaddq_s16(vS, vTriR[triad]));
            const uint16x8_t vSg = vreinterpretq_u16_s16(vaddq_s16(vS, vTriG[triad]));
            const uint16x8_t vSb = vreinterpretq_u16_s16(vaddq_s16(vS, vTriB[triad]));
            const uint16x8_t r16 = vmovl_u8(p.val[0]);
            const uint16x8_t g16 = vmovl_u8(p.val[1]);
            const uint16x8_t b16 = vmovl_u8(p.val[2]);
            const uint16x8_t rOut = vcombine_u16(vshrn_n_u32(vmull_u16(vget_low_u16(r16), vget_low_u16(vSr)), 8),
                                                 vshrn_n_u32(vmull_u16(vget_high_u16(r16), vget_high_u16(vSr)), 8));
            const uint16x8_t gOut = vcombine_u16(vshrn_n_u32(vmull_u16(vget_low_u16(g16), vget_low_u16(vSg)), 8),
                                                 vshrn_n_u32(vmull_u16(vget_high_u16(g16), vget_high_u16(vSg)), 8));
            const uint16x8_t bOut = vcombine_u16(vshrn_n_u32(vmull_u16(vget_low_u16(b16), vget_low_u16(vSb)), 8),
                                                 vshrn_n_u32(vmull_u16(vget_high_u16(b16), vget_high_u16(vSb)), 8));
            p.val[0] = vqmovn_u16(rOut);
            p.val[1] = vqmovn_u16(gOut);
            p.val[2] = vqmovn_u16(bOut);
            vst4_u8(ptr, p);
            triad = (triad == 0) ? 2 : (triad - 1);
        }
#endif
        for (; i < rw; ++i) {
            const uint32_t c = row[i];
            const int vig = vigY + vigX[i];
            const int s = std::max(145, baseScale - vig);
            // Gentle CRT RGB aperture-grille micro-contrast (only +/- 2.5% so text stays razor sharp!)
            const int sr = s + ((triad == 0) ? 6 : -2);
            const int sg = s + ((triad == 1) ? 6 : -2);
            const int sb = s + ((triad == 2) ? 6 : -2);
            if (++triad == 3) triad = 0;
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

    if (dualScreen_) rebuildMenuGaragePreview();
    started_ = true;
    startMenuRace();
    paused_ = false;
    garageOpen_ = false;
    localVersusEmptyModalOpen_ = false;
    exitRequested_ = false;
    menuFocusIdx_ = 0;
    menuNotice_.clear();
    menuNoticeTimer_ = 0.0f;
    podiumTransSec_ = 0.0f;
    podiumAnimSec_ = 0.0f;
    physicsAccumSec_ = 0.0f;
    recordingCup_ = false;
    cupEngaged_ = false;
    replayOverflow_ = false;
    camHeadingInit_ = false;
    pendingInput_ = KartInput{};
    skidMarks_.clear();
    prevSkidValid_.fill(false);

    mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
}

// Start in mid-race. Advance the same simulation a spectator will keep watching.
void KartUi::resetBackdropRaceIfFinished() {
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    KartRaceConfig config;
    config.seed = baseSeed_ ^ static_cast<uint32_t>(ticks) ^ (++menuRaceSerial_ * 0x9e3779b9u);
    config.allCpu = true;
    config.countdownSeconds = 0.0f;
    engine_.startNewRace(config);
    skidMarks_.clear();
    prevSkidValid_.fill(false);
    skidEmitAccum_ = 0.0f;
    const int warmupFrames = 90 + static_cast<int>(config.seed % 90u);
    for (int i = 0; i < warmupFrames; ++i) engine_.step(1.0f / 60.0f, KartInput{});
    rebuildAllKartCaches();
}

void KartUi::startMenuRace() {
    screen_ = KartScreen::MainMenu;
    menuFocusIdx_ = 0;
    resetBackdropRaceIfFinished();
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
    localVersusEmptyModalOpen_ = false;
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
    lastCompletedLaps_ = 0;
    lapStartSec_ = 0.0f;
    bestLapSec_ = 0.0f;
    recordingCup_ = false;
    cupEngaged_ = false;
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
    if (replayRuns_.size() < kMaxReplayRuns) replayRuns_.push_back({micros, steering, flags, 1});
    else replayOverflow_ = true;
}

std::string KartUi::serializedReplay() const {
    if (replayOverflow_ || replayRuns_.empty()) return {};
    std::string output = "v8:";
    output.reserve(output.size() + replayRuns_.size() * 12);
    constexpr char hex[] = "0123456789abcdef";
    const auto append = [&](unsigned value, int digits) {
        for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) output.push_back(hex[(value >> shift) & 15u]);
    };
    for (const auto& run : replayRuns_) {
        append(static_cast<unsigned>(run.micros + 1), 4);
        append(static_cast<unsigned>(run.steering) & 255u, 2);
        append(run.flags, 2);
        append(run.repeats, 4);
    }
    return output;
}

bool KartUi::parseReplayRuns(const std::string& data, std::vector<ReplayRun>& outRuns) {
    outRuns.clear();
    if (data.size() < 15 || data.compare(0, 3, "v8:") != 0) return false;
    const size_t hexLen = data.size() - 3;
    if ((hexLen % 12) != 0) return false;
    const size_t runCount = hexLen / 12;
    if (runCount == 0 || runCount > kMaxReplayRuns) return false;
    auto hexNib = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
        if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
        return -1;
    };
    auto readHex = [&](size_t pos, int digits, unsigned& val) -> bool {
        unsigned acc = 0;
        for (int i = 0; i < digits; ++i) {
            const int n = hexNib(data[pos + static_cast<size_t>(i)]);
            if (n < 0) return false;
            acc = (acc << 4) | static_cast<unsigned>(n);
        }
        val = acc;
        return true;
    };
    outRuns.reserve(runCount);
    unsigned totalFrames = 0;
    for (size_t i = 0; i < runCount; ++i) {
        const size_t off = 3 + i * 12;
        unsigned rawMicros = 0, rawSteer = 0, flags = 0, repeats = 0;
        if (!readHex(off, 4, rawMicros) || !readHex(off + 4, 2, rawSteer) ||
            !readHex(off + 6, 2, flags) || !readHex(off + 8, 4, repeats)) {
            outRuns.clear();
            return false;
        }
        const int micros = static_cast<int>(rawMicros) - 1;
        const int steering = static_cast<int>(static_cast<int8_t>(rawSteer & 0xFFu));
        if (micros < -1 || micros > 50000 || steering < -127 || steering > 127 ||
            flags > 15u || repeats < 1u || repeats > 65535u) {
            outRuns.clear();
            return false;
        }
        if (micros <= 0) {
            if (repeats != 1u || steering != 0 || flags != 0u) {
                outRuns.clear();
                return false;
            }
        } else {
            totalFrames += repeats;
            if (totalFrames > 150000u) {
                outRuns.clear();
                return false;
            }
        }
        outRuns.push_back({micros, steering, flags, repeats});
    }
    return true;
}

void KartUi::setSavedCup(std::optional<KartSavedCup> saved) {
    if (saved) {
        std::vector<ReplayRun> check;
        if (saved->seed == 0 || saved->completedRaceIndex < 0 ||
            saved->completedRaceIndex >= kCupTrackCount - 1 ||
            !parseReplayRuns(saved->replay, check)) {
            saved.reset();
        }
    }
    savedCup_ = std::move(saved);
    if (menuFocusIdx_ >= menuItemCount()) menuFocusIdx_ = 0;
}

bool KartUi::resumeSavedCup() {
    if (!savedCup_) return false;
    if (canStartCup && !canStartCup()) return false;
    KartSavedCup saved = *savedCup_;

    std::vector<ReplayRun> runs;
    if (!parseReplayRuns(saved.replay, runs)) {
        savedCup_.reset();
        if (onClearCupProgress) onClearCupProgress();
        menuNotice_ = loftText("Copa salva incompatível ou corrompida.");
        menuNoticeTimer_ = 3.2f;
        return false;
    }

    // Reconstruct exact deterministic championship state from recorded runs so final replay
    // remains 100% bit-identical to services/loft/truenas/replay.cpp!
    KartEngine rebuilt(0x50534258u, engine_.rules());
    rebuilt.startChampionship(playerAvatar_, playerName_, playerKartStyle_, saved.seed, 3,
                              saved.difficulty, std::max(0.0f, saved.introSeconds));
    bool ok = true;
    for (const auto& run : runs) {
        if (rebuilt.isCupComplete()) {
            ok = false;
            break;
        }
        if (run.micros <= 0) {
            if (run.micros == -1) {
                if (!rebuilt.isIntro()) { ok = false; break; }
                rebuilt.skipIntro();
            } else if (!rebuilt.advanceToNextCupRace()) {
                ok = false;
                break;
            }
            continue;
        }
        KartInput in{run.steering / 127.0f, (run.flags & 1u) != 0u, (run.flags & 2u) != 0u,
                     (run.flags & 4u) != 0u, (run.flags & 8u) != 0u};
        for (unsigned tick = 0; tick < run.repeats; ++tick) {
            if (rebuilt.isFinished()) { ok = false; break; }
            rebuilt.step(run.micros / 1000000.0f, in);
        }
        if (!ok) break;
    }
    if (!ok || !rebuilt.isCupMode() || !rebuilt.isFinished() || rebuilt.isCupComplete() ||
        rebuilt.cupRaceIndex() != saved.completedRaceIndex) {
        savedCup_.reset();
        if (onClearCupProgress) onClearCupProgress();
        menuNotice_ = loftText("Não foi possível retomar a copa salva.");
        menuNoticeTimer_ = 3.2f;
        return false;
    }

    engine_ = std::move(rebuilt);
    selectedDifficulty_ = saved.difficulty;
    cupIntroSeconds_ = std::max(0.0f, saved.introSeconds);
    resumedCupOffline_ = saved.expired || !saved.online;
    recordingCup_ = true;
    cupEngaged_ = saved.engaged;
    replayOverflow_ = false;
    replayRuns_ = std::move(runs);
    verifiedReward_ = 0;
    rewardPending_ = false;

    if (!advanceCupRace()) {
        savedCup_.reset();
        if (onClearCupProgress) onClearCupProgress();
        return false;
    }

    started_ = true;
    screen_ = KartScreen::Racing;
    paused_ = false;
    garageOpen_ = false;
    localVersusEmptyModalOpen_ = false;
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
    lastCompletedLaps_ = 0;
    lapStartSec_ = 0.0f;
    bestLapSec_ = 0.0f;
    pendingInput_ = KartInput{};
    skidMarks_.clear();
    prevSkidValid_.fill(false);
    skidEmitAccum_ = 0.0f;
    mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
    rebuildAllKartCaches();

    const bool onlineActive = onResumeCup ? onResumeCup(saved) : (saved.online && !saved.expired);
    resumedCupOffline_ = !onlineActive;
    savedCup_ = saved;
    XC_LOGI("Kart cup resumed: class=%s nextRace=%d/4 online=%d expired=%d runs=%zu",
            difficultyLabel(saved.difficulty), engine_.cupRaceIndex() + 1,
            saved.online ? 1 : 0, saved.expired ? 1 : 0, replayRuns_.size());
    return true;
}

void KartUi::activateMainMenuRow(int rowIdx) {
    const int offset = savedCup_.has_value() ? 1 : 0;
    if (savedCup_.has_value() && rowIdx == 0) {
        resumeSavedCup();
        return;
    }
    const int baseIdx = rowIdx - offset;
    if (baseIdx == 0) {
        startChampionship();
    } else if (baseIdx == 1) {
        if (onEnterRoomLobby) onEnterRoomLobby();
        else openRoomLobby();
    } else if (baseIdx == 2) {
        openOnlineLobby();
    } else if (baseIdx == 3) {
        openGarage();
    } else {
        exitRequested_ = true;
    }
}

void KartUi::showLocalVersusEmptyModal() {
    localVersusEmptyModalOpen_ = true;
    pendingInput_ = KartInput{};
}

void KartUi::openRoomLobby() {
    started_ = true;
    paused_ = false;
    garageOpen_ = false;
    localVersusEmptyModalOpen_ = false;
    roomLobbyFocus_ = 0;
    screen_ = KartScreen::RoomLobby;
    rebuildMenuGaragePreview();
    if (!roomLobby_.inLoftRoom) {
        roomLobby_.isHost = true;
        roomLobby_.localRole = 0;
        roomLobby_.localSeat = 0;
        roomLobby_.racerCount = 1;
        roomLobby_.spectatorCount = 0;
        roomLobby_.racerOccupied.fill(false);
        roomLobby_.racerOccupied[0] = true;
        roomLobby_.racerNames[0] = playerName_;
        roomLobby_.difficulty = selectedDifficulty_;
    }
}

void KartUi::stopOnlineRaceSession(bool notifyLeave) {
    const std::string prevMid = onlineMatchId_;
    onlineSearching_ = false;
    onlineFilling_ = false;
    onlineWaitingRoom_ = false;
    onlineReadyActive_ = false;
    onlineMyReady_ = false;
    onlineRaceActive_ = false;
    onlineRacers_.clear();
    onlineHostXuid_.clear();
    onlineIsHost_ = false;
    onlineFillRemSec_ = 0.0f;
    if (onOnlineP2pStop) onOnlineP2pStop();
    if (notifyLeave && !prevMid.empty() && onlineKartAsyncRequest) {
        auto req = json::Value::object();
        req.set("op", "leave");
        req.set("matchId", prevMid);
        onlineKartAsyncRequest(std::move(req), nullptr);
    }
    onlineMatchId_.clear();
    onlinePollErrorStreak_ = 0;
    onlinePollNextInterval_ = util::jitteredSec(1.0f);
    ++onlineSessionGen_;
}

void KartUi::sendOnlineSettleIfNeeded() {
    if (!onlineRaceActive_ || onlineSettleSent_ || onlineMatchId_.empty() || !onlineKartAsyncRequest) return;
    onlineSettleSent_ = true;
    const int seat = std::clamp(viewerSeat_ >= 0 ? viewerSeat_ : 0, 0, std::max(0, engine_.numRacers() - 1));
    const int rank = std::clamp(engine_.kart(seat).place, 1, kMaxRacers);
    const std::string mid = onlineMatchId_;
    const uint64_t gen = onlineSessionGen_;
    auto req = json::Value::object();
    req.set("op", "settle");
    req.set("matchId", mid);
    req.set("rank", rank);
    onlineKartAsyncRequest(std::move(req), [this, gen](json::Value reply) {
        if (gen != onlineSessionGen_) return;
        onlineSettleDone_ = true;
        onlineRewardGold_ = static_cast<int>(reply["rewardGold"].asInt(0));
        onlineRewardCapReason_ = reply["rewardCapReason"].str();
        if (onlineRewardGold_ > 0 && onOnlineGoldAwarded) {
            onOnlineGoldAwarded(onlineRewardGold_);
        }
    });
}

void KartUi::applyOnlineLiveCounts(const json::Value& reply) {
    if (reply["onlineLoftCount"].isNumber()) {
        onlineLoftCount_ = std::max(0, static_cast<int>(reply["onlineLoftCount"].asInt(0)));
    } else if (reply["onlineDuelists"].isNumber()) {
        onlineLoftCount_ = std::max(0, static_cast<int>(reply["onlineDuelists"].asInt(0)));
    }
    if (reply["queueCount"].isNumber()) {
        onlineQueueCount_ = std::max(0, static_cast<int>(reply["queueCount"].asInt(0)));
    }
}

void KartUi::pollOnlineLobbyStatus() {
    if (!onlineKartEnabled_ || !onlineKartAsyncRequest || onlinePollBusy_) return;
    onlinePollTimer_ = 0.0f;
    onlinePollBusy_ = true;
    const uint64_t gen = onlineSessionGen_;
    auto req = json::Value::object();
    req.set("op", "status");
    if (!onlineMatchId_.empty()) req.set("matchId", onlineMatchId_);
    onlineKartAsyncRequest(std::move(req), [this, gen](json::Value reply) {
        onlinePollBusy_ = false;
        if (gen != onlineSessionGen_) return;
        if (reply.isNull() || reply.has("error")) {
            onlinePollErrorStreak_ = std::min(onlinePollErrorStreak_ + 1, 5);
            const int http = static_cast<int>(reply["httpStatus"].asInt(0));
            const int retryAfter = static_cast<int>(reply["retryAfterSec"].asInt(0));
            const uint64_t backoffMs = util::errorBackoffMs(
                onlinePollErrorStreak_, 2000ULL, 30000ULL, http, retryAfter);
            onlinePollNextInterval_ = static_cast<float>(util::jitteredMs(backoffMs)) * 0.001f;
            return;
        }
        onlinePollErrorStreak_ = 0;
        applyOnlineLiveCounts(reply);
        const std::string st = reply["status"].str();
        onlineRacersCount_ = static_cast<int>(reply["racersCount"].asInt(onlineRacersCount_));
        onlineSpectatorsCount_ = static_cast<int>(reply["spectatorsCount"].asInt(onlineSpectatorsCount_));
        if (reply["isHost"].isBool()) onlineIsHost_ = reply["isHost"].asBool();
        if (reply["hostXuid"].isString()) onlineHostXuid_ = reply["hostXuid"].str();
        if (reply["racers"].isArray()) {
            onlineRacers_.clear();
            for (const auto& r : reply["racers"].items()) {
                onlineRacers_.emplace_back(r["xuid"].str(), r["name"].str());
            }
        }
        if (st == "filling") {
            onlineSearching_ = false;
            onlineFilling_ = true;
            onlineMatchId_ = reply["matchId"].str();
            onlineFillRemSec_ = static_cast<float>(reply["fillRemainingSec"].asInt(30));
            onlineStatusMsg_ = loftText("Aguardando mais pilotos (30s)...");
        } else if (st == "ready_check") {
            onlineSearching_ = false;
            onlineFilling_ = false;
            onlineReadyActive_ = true;
            onlineMatchId_ = reply["matchId"].str();
            onlineReadyRemSec_ = static_cast<float>(reply["readyRemainingSec"].asInt(10));
        } else if (st == "active") {
            onlineSearching_ = false;
            onlineFilling_ = false;
            onlineWaitingRoom_ = false;
            onlineReadyActive_ = false;
            onlineMatchId_ = reply["matchId"].str();
            onlineRaceActive_ = true;
            onlineSettleSent_ = false;
            onlineSettleDone_ = false;
            onlineRewardGold_ = 0;
            onlineRewardCapReason_.clear();
            KartRaceConfig cfg;
            cfg.trackId = static_cast<TrackId>(std::clamp(static_cast<int>(reply["trackId"].asInt(0)), 0, kCupTrackCount - 1));
            cfg.difficulty = static_cast<KartDifficulty>(std::clamp(static_cast<int>(reply["difficulty"].asInt(1)), 0, 2));
            cfg.isRoomVersus = true;
            cfg.numRacers = kMaxRacers; // Bots fill remaining open seats up to 8!
            cfg.seed = static_cast<uint32_t>(reply["seed"].asInt(1));
            cfg.introSeconds = 0.0f;
            cfg.countdownSeconds = 3.0f;
            const int mySeat = static_cast<int>(reply["seat"].asInt(0));
            for (size_t i = 0; i < onlineRacers_.size() && i < static_cast<size_t>(kMaxRacers); ++i) {
                cfg.humanSlots[i] = true;
                cfg.humanNames[i] = onlineRacers_[i].second;
            }
            if (mySeat >= 0 && mySeat < kMaxRacers) {
                cfg.humanSlots[static_cast<size_t>(mySeat)] = true;
                cfg.humanNames[static_cast<size_t>(mySeat)] = playerName_;
                cfg.humanAvatars[static_cast<size_t>(mySeat)] = playerAvatar_;
                cfg.humanKartStyles[static_cast<size_t>(mySeat)] = playerKartStyle_;
            }
            enterRoomRace(mySeat, cfg);
            if (onOnlineP2pStart) {
                onOnlineP2pStart(onlineMatchId_, onlineIsHost_, mySeat, onlineRacers_, cfg);
            }
        }
    });
}

void KartUi::openOnlineLobby() {
    started_ = true;
    paused_ = false;
    garageOpen_ = false;
    localVersusEmptyModalOpen_ = false;
    onlinePinModalOpen_ = false;
    onlineFilling_ = false;
    onlineFillRemSec_ = 0.0f;
    onlineRacers_.clear();
    onlineFocusBtn_ = 0;
    onlinePollTimer_ = 0.0f;
    onlinePollErrorStreak_ = 0;
    onlinePollNextInterval_ = util::jitteredSec(1.0f);
    onlinePollBusy_ = false;
    if (!onlineKartEnabled_) {
        onlineLoftCount_ = -1;
        onlineQueueCount_ = -1;
    }
    rebuildMenuGaragePreview();
    onlineStatusMsg_ = onlineKartEnabled_
        ? loftText("Encontre pilotos online para corridas de até 8 jogadores.")
        : loftText("Conecte-se à sua conta online para disputar corridas no matchmaking.");
    screen_ = KartScreen::OnlineLobby;
    pollOnlineLobbyStatus();
}

void KartUi::setRoomLobbyInfo(const KartRoomLobbyInfo& info) {
    roomLobby_ = info;
    selectedDifficulty_ = info.difficulty;
}

void KartUi::setViewerSeat(int seat) {
    viewerSeat_ = std::clamp(seat, -1, kMaxRacers - 1);
    if (viewerSeat_ >= 0) spectateTarget_ = viewerSeat_;
}

void KartUi::enterRoomRace(int viewerSeat, const KartRaceConfig& cfg) {
    recordingCup_ = false;
    cupEngaged_ = false;
    replayOverflow_ = false;
    replayRuns_.clear();
    verifiedReward_ = 0;
    rewardPending_ = false;
    setViewerSeat(viewerSeat);
    engine_.startNewRace(cfg);
    started_ = true;
    screen_ = KartScreen::Racing;
    paused_ = false;
    garageOpen_ = false;
    exitRequested_ = false;
    const int camIdx = std::clamp(viewerSeat_ >= 0 ? viewerSeat_ : spectateTarget_, 0, std::max(0, engine_.numRacers() - 1));
    camHeading_ = engine_.kart(camIdx).heading;
    camHeadingInit_ = true;
    pendingInput_ = KartInput{};
    skidMarks_.clear();
    prevSkidValid_.fill(false);
    mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
    rebuildAllKartCaches();
}

void KartUi::applyProjectedRoomRace(const json::Value& snap, int viewerSeat) {
    const int prevRacers = engine_.numRacers();
    const TrackId prevTrack = engine_.trackId();
    if (!KartRoom::receive(engine_, snap)) return;
    started_ = true;
    setViewerSeat(viewerSeat);
    if (screen_ == KartScreen::RoomLobby || screen_ == KartScreen::MainMenu) {
        screen_ = KartScreen::Racing;
        paused_ = false;
        garageOpen_ = false;
    }
    if (engine_.numRacers() != prevRacers || engine_.trackId() != prevTrack) {
        mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
        rebuildAllKartCaches();
    }
    if (engine_.isFinished() && screen_ == KartScreen::Racing) {
        if (onlineRaceActive_) sendOnlineSettleIfNeeded();
        screen_ = KartScreen::RaceStandings;
        standingsAnimSec_ = 0.0f;
        standingsFocusBtn_ = 0;
        postFinishLockSec_ = 0.45f;
    }
}

void KartUi::renderLocalVersusEmptyModal(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float /*nowSeconds*/) const {
    const ui::Font& pixel = kartPixelFont(fonts.bold);
    const ui::Color red = engine_.track().theme.curbA;
    canvas.fillRect(box, ui::rgba(4, 9, 18, 196));

    const ui::Rect modal = emptyLoftModalRect(box);
    drawKartAngledFrame(canvas, modal, 14, red, kArcadeYellow, kArcadeInk);

    // Top checkered racing accent strip
    drawKartCheckeredBadge(canvas, modal.x + 28, modal.y + 26, 4, 2, 8, kArcadeYellow, red);
    drawKartPixelIcon(canvas, kMenuModes[1].icon, modal.x + 74, modal.y + 22, kArcadeYellow, 2);
    const char* eyebrow = loftText("VERSUS LOCAL");
    const auto& eyeFont = kartArcadeFont(pixel, fonts.bold, eyebrow);
    const int eyePx = (&eyeFont == &pixel) ? 20 : 18;
    eyeFont.draw(canvas, eyebrow, modal.x + 110, eyeFont.centeredY(modal.y + 18, 34, eyePx), eyePx, kArcadeYellow);
    canvas.fillRect({modal.x + 28, modal.y + 68, modal.w - 56, 3}, red);

    const std::string title = loftText("Nenhum outro jogador no Loft");
    const int titleW = fonts.bold.measure(title, 30);
    fonts.bold.draw(canvas, title, modal.x + (modal.w - titleW) / 2, modal.y + 98, 30, kTextPrimary);

    const std::string msg = loftText("Não há nenhum outro jogador no seu Loft no momento. Crie uma sala multiplayer no menu do Loft e convide seus amigos para correr em Versus Local!");
    const auto lines = fonts.regular.wrap(msg, 20, modal.w - 104, 4);
    int ly = modal.y + 158;
    for (const auto& line : lines) {
        const int lw = fonts.regular.measure(line, 20);
        fonts.regular.draw(canvas, line, modal.x + (modal.w - lw) / 2, ly, 20, kTextSecondary);
        ly += 30;
    }

    const ui::Rect okBtn = emptyLoftOkRect(modal);
    drawKartSlantedBar(canvas, okBtn, okBtn.x + okBtn.w, red, kArcadeYellow);
    const std::string okTxt = loftText("ENTENDI");
    const auto& okFont = kartArcadeFont(pixel, fonts.bold, okTxt);
    const int okPx = (&okFont == &pixel) ? 26 : 22;
    const int okW = okFont.measure(okTxt, okPx);
    okFont.draw(canvas, okTxt, okBtn.x + (okBtn.w - okW) / 2,
                okFont.centeredY(okBtn.y, okBtn.h, okPx), okPx, kTextPrimary);

    const bool kb = ui::g_keyboardHints.load();
    const std::string hint = kb ? loftText("Enter / Esc  •  Fechar")
                                : ui::formatPromptText(loftText("[X] / [O]  •  Fechar"));
    const int hw = fonts.semibold.measure(hint, 16);
    fonts.semibold.draw(canvas, hint, modal.x + (modal.w - hw) / 2, modal.y + modal.h - 42, 16, kTextDim);
}

void KartUi::renderRoomLobby(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const {
    renderMenuRace(canvas, fonts, box, nowSeconds);
    const ui::Font& pixel = kartPixelFont(fonts.bold);
    const ui::Color red = engine_.track().theme.curbA;
    const KartRoomLayout layout{box, compact43_};
    const KartSplitMetrics split = drawKartSplitBackdrop(canvas, box, 43, kArcadeInk, red);
    const int left = layout.leftX();

    // Left header: PSBox / VERSUS + yellow checkered flag
    pixel.draw(canvas, "PSBox", left - (&pixel != &fonts.bold ? 5 : 0), box.y + 58, 48, kTextPrimary);
    const int vSize = compact43_ ? 92 : 122;
    pixel.draw(canvas, "VERSUS", left + 6, box.y + 74, vSize, red);
    const int logoEnd = pixel.draw(canvas, "VERSUS", left, box.y + 68, vSize, kTextPrimary);
    drawKartCheckeredBadge(canvas, logoEnd + 4, box.y + (compact43_ ? 116 : 126), 4, 3, compact43_ ? 10 : 12, kArcadeYellow);

    // Left panel eyebrow
    {
        const std::string ey = loftText("SALA DO LOFT");
        const auto& ef = kartArcadeFont(pixel, fonts.bold, ey);
        const int ePx = (&ef == &pixel) ? 20 : 18;
        ef.draw(canvas, ey, left, box.y + 244, ePx, kArcadeYellow);
        canvas.fillRect({left, box.y + 276, 128, 3}, kArcadeYellow);
    }

    // 4 Slanted Arcade Action Rows
    const std::string action0 = roomLobby_.isHost ? loftText("INICIAR CORRIDA") : loftText("AGUARDANDO HOST");
    const std::string trackVal = loftText(trackName(roomLobby_.trackId));
    const std::string diffVal = difficultyLabel(roomLobby_.difficulty);
    const std::string trackTxt = roomLobby_.isHost
        ? (std::string(loftText("PISTA: ")) + "< " + trackVal + " >")
        : (std::string(loftText("PISTA: ")) + trackVal);
    const std::string diffTxt = roomLobby_.isHost
        ? (std::string(loftText("CLASSE: ")) + "< " + diffVal + " >")
        : (std::string(loftText("CLASSE: ")) + diffVal);
    const std::string backTxt = loftText("VOLTAR");
    const std::array<std::string, 4> rowLabels = {{action0, trackTxt, diffTxt, backTxt}};
    const std::array<const char* const*, 4> rowIcons = {{kIconFlag, kIconTrack, kIconGauge, kMenuModes[4].icon}};

    for (int i = 0; i < 4; ++i) {
        const ui::Rect row = layout.actionRow(i);
        const bool sel = (roomLobbyFocus_ == i);
        const int edgeAtY = box.x + split.edgeAtY(row.y - box.y + row.h / 2) - 8;
        if (sel) {
            const ui::Color barCol = (i == 0 && roomLobby_.isHost) ? kEmerald : red;
            drawKartSlantedBar(canvas, row, edgeAtY, barCol, kArcadeYellow);
        }
        drawKartPixelIcon(canvas, rowIcons[static_cast<size_t>(i)], row.x + 26, row.y + (row.h - 36) / 2,
                          sel ? kArcadeYellow : kTextPrimary, 3);
        const auto& rf = kartArcadeFont(pixel, fonts.bold, rowLabels[static_cast<size_t>(i)]);
        const int rPx = (i == 1) ? (compact43_ ? 18 : 22) : ((&rf == &pixel) ? (compact43_ ? 24 : 30) : (compact43_ ? 21 : 25));
        const int maxW = std::max(120, std::min(row.w, edgeAtY - row.x) - 86);
        rf.drawTruncated(canvas, rowLabels[static_cast<size_t>(i)], row.x + 78,
                         rf.centeredY(row.y, row.h, rPx), rPx, maxW,
                         (i == 0 && !roomLobby_.isHost && !sel) ? kTextDim : kTextPrimary);
    }

    // Play / Spectate toggle pill (clickable + keyboard/gamepad hint)
    {
        const ui::Rect tog = layout.roleToggle();
        const int edgeAtY = box.x + split.edgeAtY(tog.y - box.y + tog.h / 2) - 10;
        const ui::Rect drawTog{tog.x, tog.y, std::min(tog.w, std::max(260, edgeAtY - tog.x)), tog.h};
        const bool isSpec = (roomLobby_.localSeat == -1);
        drawKartAngledFrame(canvas, drawTog, 8, isSpec ? kArcadeLight : kEmerald,
                            isSpec ? kArcadeLight : kArcadeYellow, ui::rgba(10, 22, 42, 228));
        drawKartPixelIcon(canvas, isSpec ? kIconEye : kMenuModes[1].icon,
                          drawTog.x + 20, drawTog.y + (drawTog.h - 24) / 2,
                          isSpec ? kArcadeLight : kEmerald, 2);
        const std::string roleLbl = isSpec ? loftText("MODO: ESPECTADOR") : loftText("MODO: PILOTO");
        const auto& rlf = kartArcadeFont(pixel, fonts.bold, roleLbl);
        const int rlPx = (&rlf == &pixel) ? 18 : 16;
        rlf.drawTruncated(canvas, roleLbl, drawTog.x + 56, rlf.centeredY(drawTog.y, drawTog.h, rlPx),
                          rlPx, drawTog.w - 72, kTextPrimary);
    }

    // Right side: Angled-corner Loft Starting Grid card (8 slots)
    {
        const ui::Rect card = layout.rightCard();
        drawKartAngledFrame(canvas, card, 14, kArcadeTrim, kArcadeYellow, ui::rgba(12, 24, 46, 236));
        drawKartCheckeredBadge(canvas, card.x + 28, card.y + 26, 4, 2, 8, kArcadeYellow, red);
        const std::string hdr = loftText("GRID DO LOFT (8 VAGAS)");
        const auto& hf = kartArcadeFont(pixel, fonts.bold, hdr);
        const int hPx = (&hf == &pixel) ? 22 : 20;
        hf.draw(canvas, hdr, card.x + 74, hf.centeredY(card.y + 18, 34, hPx), hPx, kTextPrimary);

        const std::string counts = std::to_string(roomLobby_.racerCount) + "/8 " + loftText("PILOTOS") +
                                   "  •  " + std::to_string(roomLobby_.spectatorCount) + " " + loftText("ESPECTADORES");
        fonts.bold.draw(canvas, counts, card.x + 28, card.y + 72, 18, kArcadeYellow);

        const bool isSpec = (roomLobby_.localSeat == -1);
        const std::string roleBadge = isSpec ? loftText("ESPECTADOR") : loftText("PILOTO");
        const int rbw = fonts.bold.measure(roleBadge, 14) + 28;
        const ui::Rect rb{card.x + card.w - 28 - rbw, card.y + 66, rbw, 32};
        drawKartAngledRect(canvas, rb, 5, isSpec ? ui::rgba(56, 189, 248, 48) : ui::rgba(16, 185, 129, 54));
        canvas.strokeRect(rb, isSpec ? kCyanNeon : kEmerald, 2, 4);
        fonts.bold.draw(canvas, roleBadge, rb.x + 14, fonts.bold.centeredY(rb.y, rb.h, 14), 14,
                        isSpec ? kCyanNeon : kEmerald);

        canvas.fillRect({card.x + 28, card.y + 114, card.w - 56, 3}, kArcadeTrim);

        // 2x4 Starting Grid
        const int cols = 2;
        const int gapX = 18;
        const int gapY = 16;
        const int cellW = (card.w - 56 - gapX) / cols;
        const int cellH = 104;
        const int gridY = card.y + 142;
        for (int i = 0; i < kMaxRacers; ++i) {
            const int c = i % cols;
            const int r = i / cols;
            const ui::Rect sr{card.x + 28 + c * (cellW + gapX), gridY + r * (cellH + gapY), cellW, cellH};
            const bool occ = roomLobby_.racerOccupied[static_cast<size_t>(i)];
            const bool isMe = (roomLobby_.localSeat == i);
            drawKartAngledFrame(canvas, sr, 7,
                                isMe ? kArcadeYellow : (occ ? kEmerald : ui::rgba(48, 68, 98)),
                                isMe ? kArcadeYellow : (occ ? kArcadeLight : ui::rgba(62, 84, 118)),
                                occ ? ui::rgba(20, 42, 74, 232) : ui::rgba(13, 24, 42, 200));
            const std::string pTag = "P" + std::to_string(i + 1);
            pixel.draw(canvas, pTag, sr.x + 16, sr.y + 16, 20,
                       isMe ? kArcadeYellow : (occ ? kEmerald : kTextDim));
            const std::string nm = occ && !roomLobby_.racerNames[static_cast<size_t>(i)].empty()
                                       ? roomLobby_.racerNames[static_cast<size_t>(i)]
                                       : std::string(loftText("BOT IA (VAGA ABERTA)"));
            fonts.bold.drawTruncated(canvas, nm, sr.x + 16, sr.y + 50, 19, sr.w - 32,
                                     occ ? kTextPrimary : kTextDim);
            if (isMe) {
                const char* you = loftText("VOCÊ");
                const int yw = fonts.bold.measure(you, 12) + 16;
                canvas.fillRect({sr.x + sr.w - yw - 14, sr.y + 16, yw, 22}, kArcadeYellow, 4);
                fonts.bold.draw(canvas, you, sr.x + sr.w - yw - 6, fonts.bold.centeredY(sr.y + 16, 22, 12), 12, kArcadeInk);
            }
        }

        // Bottom info bar inside card
        const ui::Rect infoBox{card.x + 28, card.y + card.h - 118, card.w - 56, 86};
        drawKartAngledRect(canvas, infoBox, 8, kArcadeDeep);
        canvas.fillRect({infoBox.x + 10, infoBox.y + 6, infoBox.w - 20, 2}, kArcadeTrim);
        const std::string infoLine = loftText("Até 8 jogadores no Loft + espectadores ilimitados. Bots preenchem as vagas abertas.");
        const auto infoLines = fonts.semibold.wrap(infoLine, 16, infoBox.w - 36, 2);
        int iy = infoBox.y + (infoBox.h - static_cast<int>(infoLines.size()) * 24) / 2;
        for (const auto& l : infoLines) {
            fonts.semibold.draw(canvas, l, infoBox.x + 18, iy, 16, kTextSecondary);
            iy += 24;
        }
    }

    // Adaptive bottom footer bar
    std::vector<KartFooterHint> hints;
    hints.push_back({"Enter", ui::PadButton::Cross, false, loftText("Selecionar")});
    hints.push_back({"← →", ui::PadButton::Cross, true, loftText("Pista / Classe")});
    hints.push_back({"Esc", ui::PadButton::Circle, false, loftText("Voltar")});
    drawKartFooterBar(canvas, fonts, pixel, box, left, hints,
                      box.x + box.w - (compact43_ ? 56 : 104),
                      loftText("Jogar / Assistir"), "T", ui::PadButton::Triangle);
}

void KartUi::renderOnlineLobby(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const {
    renderMenuRace(canvas, fonts, box, nowSeconds);
    const ui::Font& pixel = kartPixelFont(fonts.bold);
    const ui::Color red = engine_.track().theme.curbA;
    const KartOnlineLayout layout{box, compact43_};

    // Dedicated full-card Filling state (30s countdown + 8-slot Starting Grid + Bots)
    if (onlineFilling_) {
        canvas.fillRect(box, ui::rgba(5, 11, 22, 184));
        const ui::Rect card = layout.fillingCard();
        drawKartAngledFrame(canvas, card, 16, kEmerald, kArcadeYellow, ui::rgba(13, 27, 50, 244));

        // Header bar with checkered flag + huge countdown
        drawKartCheckeredBadge(canvas, card.x + 34, card.y + 30, 4, 2, 9, kArcadeYellow, red);
        const std::string hdr = loftText("GRID ENCONTRADO");
        const auto& hf = kartArcadeFont(pixel, fonts.bold, hdr);
        const int hPx = (&hf == &pixel) ? 32 : 28;
        hf.draw(canvas, hdr, card.x + 86, hf.centeredY(card.y + 20, 48, hPx), hPx, kTextPrimary);

        const int remSec = std::max(0, static_cast<int>(std::ceil(onlineFillRemSec_)));
        const std::string cdTxt = std::to_string(remSec) + "s";
        const int cdW = pixel.measure(cdTxt, 44);
        pixel.draw(canvas, cdTxt, card.x + card.w - 36 - cdW, card.y + 18, 44,
                   remSec <= 5 ? red : kArcadeYellow);

        // Smooth 30s countdown bar
        const ui::Rect progBg{card.x + 34, card.y + 82, card.w - 68, 14};
        canvas.fillRect(progBg, kArcadeDeep, 4);
        const float frac = std::clamp(onlineFillRemSec_ / 30.0f, 0.0f, 1.0f);
        const int fillW = std::max(0, static_cast<int>(std::lround(frac * static_cast<float>(progBg.w))));
        if (fillW > 0) {
            canvas.fillRect({progBg.x, progBg.y, fillW, progBg.h}, remSec <= 5 ? red : kArcadeYellow, 4);
        }

        // Info row
        const std::string countInfo = std::to_string(std::max(1, onlineRacersCount_)) + "/8 " +
                                      loftText("PILOTOS HUMANOS · BOTS COMPLETAM AS VAGAS");
        fonts.semibold.draw(canvas, countInfo, card.x + 34, card.y + 114, 18, kArcadeLight);
        const std::string p2pTag = onlineIsHost_ ? "HOST" : loftText("CONECTADO AO HOST");
        const int ptW = fonts.bold.measure(p2pTag, 14) + 26;
        const ui::Rect pt{card.x + card.w - 34 - ptW, card.y + 110, ptW, 30};
        drawKartAngledRect(canvas, pt, 5, onlineIsHost_ ? ui::rgba(255, 213, 42, 46) : ui::rgba(56, 189, 248, 42));
        canvas.strokeRect(pt, onlineIsHost_ ? kArcadeYellow : kCyanNeon, 2, 4);
        fonts.bold.draw(canvas, p2pTag, pt.x + 13, fonts.bold.centeredY(pt.y, pt.h, 14), 14,
                        onlineIsHost_ ? kArcadeYellow : kCyanNeon);

        // 2x4 Starting Grid showing ALL 8 slots (humans + bots!)
        const int gapX = 20;
        const int gapY = 14;
        const int cellW = (card.w - 68 - gapX) / 2;
        const int cellH = 82;
        const int gridY = card.y + 162;
        for (int i = 0; i < kMaxRacers; ++i) {
            const int c = i % 2;
            const int r = i / 2;
            const ui::Rect sr{card.x + 34 + c * (cellW + gapX), gridY + r * (cellH + gapY), cellW, cellH};
            const bool isHuman = (static_cast<size_t>(i) < onlineRacers_.size());
            const bool isHostRacer = isHuman && (onlineRacers_[static_cast<size_t>(i)].first == onlineHostXuid_);
            drawKartAngledFrame(canvas, sr, 7,
                                isHostRacer ? kArcadeYellow : (isHuman ? kEmerald : ui::rgba(48, 68, 98)),
                                isHostRacer ? kArcadeYellow : (isHuman ? kArcadeLight : ui::rgba(62, 84, 118)),
                                isHuman ? ui::rgba(20, 42, 74, 234) : ui::rgba(12, 22, 38, 198));
            const std::string pTag = "P" + std::to_string(i + 1);
            pixel.draw(canvas, pTag, sr.x + 16, pixel.centeredY(sr.y, sr.h, 20), 20,
                       isHostRacer ? kArcadeYellow : (isHuman ? kEmerald : kTextDim));
            const std::string nm = isHuman ? onlineRacers_[static_cast<size_t>(i)].second : loftText("BOT IA");
            fonts.bold.drawTruncated(canvas, nm, sr.x + 76, fonts.bold.centeredY(sr.y, sr.h, 20), 20,
                                     sr.w - (isHostRacer ? 186 : 96), isHuman ? kTextPrimary : kTextDim);
            if (isHostRacer) {
                const char* hb = "HOST";
                const int hw = fonts.bold.measure(hb, 12) + 16;
                canvas.fillRect({sr.x + sr.w - hw - 14, sr.y + (sr.h - 24) / 2, hw, 24}, kArcadeYellow, 4);
                fonts.bold.draw(canvas, hb, sr.x + sr.w - hw - 6, fonts.bold.centeredY(sr.y + (sr.h - 24) / 2, 24, 12), 12, kArcadeInk);
            }
        }

        // Cancel slanted button
        const ui::Rect cancelBtn = layout.fillingCancelBtn();
        drawKartSlantedBar(canvas, cancelBtn, cancelBtn.x + cancelBtn.w, red, kArcadeYellow);
        const std::string cLbl = loftText("CANCELAR E SAIR");
        const auto& cf = kartArcadeFont(pixel, fonts.bold, cLbl);
        const int cPx = (&cf == &pixel) ? 22 : 19;
        const int cW = cf.measure(cLbl, cPx);
        cf.draw(canvas, cLbl, cancelBtn.x + (cancelBtn.w - cW) / 2,
                cf.centeredY(cancelBtn.y, cancelBtn.h, cPx), cPx, kTextPrimary);

        std::vector<KartFooterHint> hints;
        hints.push_back({"Esc", ui::PadButton::Circle, false, loftText("Cancelar")});
        drawKartFooterBar(canvas, fonts, pixel, box, layout.leftX(), hints);
        return;
    }

    // Standard PSBox Kart Split Arcade Layout (Idle & Searching!)
    const KartSplitMetrics split = drawKartSplitBackdrop(canvas, box, 43, kArcadeInk, red);
    const int left = layout.leftX();

    // Header: PSBox / KART + yellow checkered flag, followed by ONLINE
    const int psboxLsb = &pixel != &fonts.bold ? 5 : 0;
    const int kartLsb = &pixel != &fonts.bold ? 16 : 0;
    pixel.draw(canvas, "PSBox", left - psboxLsb, box.y + 56, 50, kTextPrimary);
    const int kSize = compact43_ ? 116 : 152;
    pixel.draw(canvas, "KART", left - kartLsb + 8, box.y + 72, kSize, red);
    const int logoEnd = pixel.draw(canvas, "KART", left - kartLsb, box.y + 64, kSize, kTextPrimary);
    drawKartCheckeredBadge(canvas, logoEnd - 4, box.y + (compact43_ ? 118 : 132), 4, 3, compact43_ ? 11 : 14, kArcadeYellow);
    const int onlineY = box.y + (compact43_ ? 198 : 232);
    const int onlineSz = compact43_ ? 34 : 44;
    pixel.draw(canvas, "ONLINE", left + 3, onlineY + 3, onlineSz, red);
    const int onlineEnd = pixel.draw(canvas, "ONLINE", left, onlineY, onlineSz, kArcadeYellow);
    canvas.fillRect({left, onlineY + onlineSz + 8, std::max(140, onlineEnd - left), 4}, red);

    // 3 Signature Slanted Racing Action Rows
    const bool searchingPulse = ((static_cast<int>(nowSeconds * 4.0f) & 1) == 0);
    const std::string row0 = onlineSearching_ ? loftText("CANCELAR BUSCA") : loftText("BUSCAR CASUAL");
    const std::string row1 = loftText("BUSCAR RANQUEADA");
    const std::string row2 = loftText("VOLTAR");
    const std::array<std::string, 3> rows = {{row0, row1, row2}};
    const std::array<const char* const*, 3> rowIcons = {{
        onlineSearching_ ? kIconStop : kIconFlag,
        kMenuModes[0].icon,
        kMenuModes[4].icon
    }};

    for (int i = 0; i < 3; ++i) {
        const ui::Rect row = layout.modeRow(i);
        const bool isRanked = (i == 1);
        const bool sel = (!onlinePinModalOpen_ && !onlineReadyActive_ && onlineFocusBtn_ == i);
        const bool disabled = (i == 0 && !onlineKartEnabled_ && !onlineSearching_);
        const int edgeAtY = box.x + split.edgeAtY(row.y - box.y + row.h / 2) - 8;
        if (sel) {
            const ui::Color barCol = isRanked
                                         ? ui::rgba(44, 58, 82, 220)
                                         : ((i == 0 && onlineSearching_)
                                                ? (searchingPulse ? ui::rgba(217, 119, 6) : red)
                                                : (disabled ? ui::rgba(71, 85, 105) : red));
            const ui::Color accentCol = isRanked ? ui::rgba(128, 146, 172) : kArcadeYellow;
            drawKartSlantedBar(canvas, row, edgeAtY, barCol, accentCol);
        }
        const ui::Color icCol = isRanked
                                    ? ui::rgba(116, 134, 160)
                                    : (sel ? kArcadeYellow : (disabled ? kTextDim : kTextPrimary));
        drawKartPixelIcon(canvas, rowIcons[static_cast<size_t>(i)], row.x + 26, row.y + (row.h - 36) / 2, icCol, 3);
        const auto& rf = kartArcadeFont(pixel, fonts.bold, rows[static_cast<size_t>(i)]);
        const int rPx = (&rf == &pixel) ? (compact43_ ? 24 : 30) : (compact43_ ? 22 : 26);
        const int maxW = std::max(120, std::min(row.w, edgeAtY - row.x) - 86);
        const ui::Color txtCol = isRanked
                                     ? (sel ? ui::rgba(156, 172, 196) : ui::rgba(110, 126, 150))
                                     : (disabled && !sel ? kTextDim : kTextPrimary);
        rf.drawTruncated(canvas, rows[static_cast<size_t>(i)], row.x + 78,
                         rf.centeredY(row.y, row.h, rPx) - (isRanked ? 11 : 0),
                         rPx, maxW, txtCol);
        if (isRanked) {
            const char* soon = loftText("EM BREVE");
            const int sw = fonts.bold.measure(soon, 11) + 16;
            const ui::Rect badge{row.x + 78, row.y + 49, sw, 20};
            canvas.fillRect(badge, ui::rgba(48, 62, 86, 210), 4);
            canvas.strokeRect(badge, ui::rgba(120, 138, 164, 190), 1, 4);
            fonts.bold.draw(canvas, soon, badge.x + 8, fonts.bold.centeredY(badge.y, badge.h, 11), 11,
                            ui::rgba(186, 200, 220));
        }
    }

    // Right side over live Mode-7 track: Angled-corner GRID ONLINE showcase card
    {
        const ui::Rect card = layout.rightCard();
        drawKartAngledFrame(canvas, card, 14, onlineSearching_ ? kArcadeYellow : kArcadeTrim,
                            onlineSearching_ ? kArcadeYellow : kArcadeLight, ui::rgba(12, 24, 46, 236));

        // Top card header + status badge (only while searching or offline)
        drawKartCheckeredBadge(canvas, card.x + 28, card.y + 26, 4, 2, 8, kArcadeYellow, red);
        const std::string hdr = loftText("GRID ONLINE");
        const auto& hf = kartArcadeFont(pixel, fonts.bold, hdr);
        const int hPx = (&hf == &pixel) ? 21 : 19;
        hf.draw(canvas, hdr, card.x + 74, hf.centeredY(card.y + 18, 34, hPx), hPx, kTextPrimary);

        if (onlineSearching_ || !onlineKartEnabled_) {
            const std::string badgeTxt = onlineSearching_ ? loftText("BUSCANDO...") : loftText("OFFLINE");
            const ui::Color badgeCol = onlineSearching_ ? kArcadeYellow : red;
            const int bw = fonts.bold.measure(badgeTxt, 13) + 28;
            const ui::Rect bp{card.x + card.w - 28 - bw, card.y + 22, bw, 30};
            drawKartAngledRect(canvas, bp, 5, ui::withAlpha(badgeCol, 42));
            canvas.strokeRect(bp, badgeCol, 2, 4);
            fonts.bold.draw(canvas, badgeTxt, bp.x + 14, fonts.bold.centeredY(bp.y, bp.h, 13), 13, badgeCol);
        }

        canvas.fillRect({card.x + 28, card.y + 68, card.w - 56, 3}, onlineSearching_ ? kArcadeYellow : kArcadeTrim);

        // Player Kart Showcase + Driver Stats
        const ui::Rect pit{card.x + 28, card.y + 88, card.w - 56, 178};
        drawKartAngledRect(canvas, pit, 10, ui::rgba(8, 17, 34, 224));
        const int kcx = pit.x + 106;
        const int kcy = pit.y + 114;
        canvas.fillCircle(static_cast<float>(kcx), static_cast<float>(kcy), 62.0f,
                          ui::withAlpha(playerKartStyle_.primaryColor, 42));
        canvas.fillRect({kcx - 56, kcy + 26, 112, 16}, ui::rgba(0, 0, 0, 128), 8);
        const ui::Image& kartSpr = menuGarageDirs_[static_cast<size_t>(garagePreviewDir_ & 7)];
        if (kartSpr.w > 0 && kartSpr.h > 0) {
            constexpr int kSz = 148;
            LoftRenderer::drawScaledSubImage(canvas, kartSpr, {0, 0, kartSpr.w, kartSpr.h},
                                             {kcx - kSz / 2, pit.y + 14, kSz, kSz}, 255);
        }

        const int statsW = compact43_ ? 236 : 332;
        const int statsX = pit.x + pit.w - statsW - 18;
        const int infoX = pit.x + 206;
        const int infoW = std::max(120, statsX - infoX - 18);
        fonts.bold.draw(canvas, loftText("SEU PILOTO"), infoX, pit.y + 24, 13, kArcadeLight);
        fonts.bold.drawTruncated(canvas, playerName_, infoX, pit.y + 46, 28, infoW, kTextPrimary);

        const std::string goldTag = loftText("+GOLD POR CORRIDA");
        const int gw = fonts.bold.measure(goldTag, 13) + 22;
        const ui::Rect gp{infoX, pit.y + 92, std::min(infoW, gw), 28};
        drawKartAngledRect(canvas, gp, 5, ui::rgba(255, 213, 42, 34));
        canvas.strokeRect(gp, kArcadeYellow, 1, 4);
        fonts.bold.drawTruncated(canvas, goldTag, gp.x + 11, fonts.bold.centeredY(gp.y, gp.h, 13), 13, gp.w - 22, kArcadeYellow);

        // Live counters beside pilot info: online in Loft & in Kart queue
        auto drawLiveStatCard = [&](const ui::Rect& r, ui::Color accent, ui::Color border,
                                    const char* label, int count) {
            drawKartAngledFrame(canvas, r, 7, border, kArcadeLight, ui::rgba(14, 30, 56, 236));
            canvas.fillCircle(static_cast<float>(r.x + 18), static_cast<float>(r.y + r.h / 2), 5.0f, accent);
            const std::string valTxt = (count >= 0) ? std::to_string(count) : "--";
            const int valPx = compact43_ ? 24 : 30;
            const int valW = pixel.measure(valTxt, valPx);
            const int valX = r.x + r.w - 18 - valW;
            pixel.draw(canvas, valTxt, valX, pixel.centeredY(r.y, r.h, valPx), valPx, accent);
            const int lblX = r.x + 34;
            const int lblPx = compact43_ ? 12 : 13;
            const int lblMaxW = std::max(40, valX - lblX - 10);
            fonts.bold.drawTruncated(canvas, label, lblX, fonts.bold.centeredY(r.y, r.h, lblPx),
                                     lblPx, lblMaxW, kArcadeLight);
        };
        const ui::Rect c0{statsX, pit.y + 17, statsW, 66};
        const ui::Rect c1{statsX, pit.y + 17 + 66 + 12, statsW, 66};
        drawLiveStatCard(c0, kEmerald, kEmerald, loftText("ONLINE NO LOFT"), onlineLoftCount_);
        drawLiveStatCard(c1, kArcadeYellow, onlineSearching_ ? kArcadeYellow : kArcadeTrim,
                         loftText("NA FILA DO KART"), onlineQueueCount_);

        // Compact 2x4 Starting Grid Preview
        const int gridY = card.y + 290;
        const int gapX = 14;
        const int gapY = 12;
        const int cellW = (card.w - 56 - gapX) / 2;
        const int cellH = 68;
        const int scanIdx = 1 + (static_cast<int>(nowSeconds * 4.0f) % 7);
        for (int i = 0; i < kMaxRacers; ++i) {
            const int c = i % 2;
            const int r = i / 2;
            const ui::Rect sr{card.x + 28 + c * (cellW + gapX), gridY + r * (cellH + gapY), cellW, cellH};
            const bool isP1 = (i == 0);
            const bool scanningHere = onlineSearching_ && (i == scanIdx);
            drawKartAngledFrame(canvas, sr, 6,
                                isP1 ? kArcadeYellow : (scanningHere ? kArcadeLight : ui::rgba(46, 66, 96)),
                                isP1 ? kArcadeYellow : (scanningHere ? kCyanNeon : ui::rgba(58, 80, 114)),
                                isP1 ? ui::rgba(26, 48, 82, 232) : (scanningHere ? ui::rgba(18, 42, 72, 224) : ui::rgba(12, 22, 38, 198)));
            pixel.draw(canvas, "P" + std::to_string(i + 1), sr.x + 14, pixel.centeredY(sr.y, sr.h, 17), 17,
                       isP1 ? kArcadeYellow : (scanningHere ? kArcadeLight : kTextDim));
            const std::string slotName = isP1 ? playerName_
                                       : (onlineSearching_ ? std::string(loftText("PROCURANDO..."))
                                                           : std::string(loftText("VAGA / BOT IA")));
            fonts.semibold.drawTruncated(canvas, slotName, sr.x + 62, fonts.semibold.centeredY(sr.y, sr.h, 16), 16,
                                         sr.w - 76, isP1 ? kTextPrimary : (scanningHere ? kArcadeLight : kTextDim));
        }

        // Bottom status readout panel
        const ui::Rect stBox{card.x + 28, card.y + card.h - 132, card.w - 56, 104};
        drawKartAngledRect(canvas, stBox, 8, kArcadeDeep);
        canvas.fillRect({stBox.x + 12, stBox.y + 6, stBox.w - 24, 2}, onlineSearching_ ? kArcadeYellow : kArcadeTrim);
        const std::string statusMsg = onlineStatusMsg_.empty()
            ? loftText("Encontre pilotos online para corridas de até 8 jogadores.")
            : onlineStatusMsg_;
        const auto stLines = fonts.semibold.wrap(statusMsg, 17, stBox.w - 40, 2);
        const int lineH = 24;
        const int blockH = static_cast<int>(stLines.size()) * lineH;
        int sy = stBox.y + 8 + std::max(0, (stBox.h - 8 - blockH) / 2);
        for (const auto& l : stLines) {
            fonts.semibold.draw(canvas, l, stBox.x + 20, sy, 17, onlineKartEnabled_ ? kTextPrimary : ui::rgba(253, 186, 116));
            sy += lineH;
        }
    }

    // Adaptive bottom footer bar
    std::vector<KartFooterHint> hints;
    hints.push_back({"Enter", ui::PadButton::Cross, false, loftText("Selecionar")});
    hints.push_back({"Esc", ui::PadButton::Circle, false, loftText("Voltar")});
    drawKartFooterBar(canvas, fonts, pixel, box, left, hints);

    // Ready Check Modal (100% PSBox Kart arcade style — NO online_lobby_kit!)
    if (onlineReadyActive_) {
        canvas.fillRect(box, ui::rgba(4, 9, 18, 200));
        const ui::Rect m = layout.readyModal();
        drawKartAngledFrame(canvas, m, 14, kEmerald, kArcadeYellow, kArcadeInk);
        drawKartCheckeredBadge(canvas, m.x + 28, m.y + 24, 4, 2, 8, kArcadeYellow, red);
        const std::string ey = loftText("FILA CASUAL · CORRIDA PRONTA");
        fonts.bold.draw(canvas, ey, m.x + 74, m.y + 28, 16, kArcadeYellow);
        canvas.fillRect({m.x + 28, m.y + 66, m.w - 56, 3}, kEmerald);

        const std::string title = loftText("PILOTOS ENCONTRADOS!");
        const int tw = fonts.bold.measure(title, 34);
        fonts.bold.draw(canvas, title, m.x + (m.w - tw) / 2, m.y + 98, 34, kTextPrimary);

        const std::string cnt = std::to_string(std::max(2, onlineRacersCount_)) + " " + loftText("pilotos na pista");
        const int cw = fonts.semibold.measure(cnt, 20);
        fonts.semibold.draw(canvas, cnt, m.x + (m.w - cw) / 2, m.y + 154, 20, kArcadeLight);

        const int remSec = std::max(0, static_cast<int>(std::ceil(onlineReadyRemSec_)));
        const std::string secTxt = std::to_string(remSec) + "s";
        const int sw = pixel.measure(secTxt, 32);
        pixel.draw(canvas, secTxt, m.x + (m.w - sw) / 2, m.y + 194, 32, remSec <= 3 ? red : kArcadeYellow);

        const ui::Rect progBg{m.x + 64, m.y + 244, m.w - 128, 14};
        canvas.fillRect(progBg, kArcadeDeep, 4);
        const float frac = std::clamp(onlineReadyRemSec_ / 10.0f, 0.0f, 1.0f);
        canvas.fillRect({progBg.x, progBg.y, static_cast<int>(std::lround(frac * progBg.w)), progBg.h},
                        remSec <= 3 ? red : kEmerald, 4);

        const std::array<std::string, 2> rLabels = {{
            onlineMyReady_ ? loftText("AGUARDANDO...") : loftText("PRONTO!"),
            loftText("RECUSAR")
        }};
        for (int i = 0; i < 2; ++i) {
            const ui::Rect br = layout.readyBtn(i);
            const bool sel = (onlineFocusBtn_ == i);
            const ui::Color fill = sel ? (i == 0 ? kEmerald : red) : ui::rgba(22, 38, 66, 232);
            drawKartSlantedBar(canvas, br, br.x + br.w, fill, sel ? kArcadeYellow : kArcadeTrim);
            const int lw = fonts.bold.measure(rLabels[static_cast<size_t>(i)], 21);
            fonts.bold.draw(canvas, rLabels[static_cast<size_t>(i)], br.x + (br.w - lw) / 2,
                            fonts.bold.centeredY(br.y, br.h, 21), 21, kTextPrimary);
        }
        return;
    }

    // Private Room PIN Modal (100% PSBox Kart arcade style — NO online_lobby_kit!)
    if (onlinePinModalOpen_) {
        canvas.fillRect(box, ui::rgba(4, 9, 18, 200));
        const ui::Rect m = layout.pinModal();
        drawKartAngledFrame(canvas, m, 14, kArcadeYellow, red, kArcadeInk);
        drawKartCheckeredBadge(canvas, m.x + 28, m.y + 26, 4, 2, 8, kArcadeYellow, red);
        drawKartPixelIcon(canvas, kIconKey, m.x + 74, m.y + 22, kArcadeYellow, 2);
        const std::string hdr = loftText("SALA PRIVADA ONLINE (PIN)");
        fonts.bold.draw(canvas, hdr, m.x + 110, m.y + 24, 24, kTextPrimary);
        canvas.fillRect({m.x + 28, m.y + 68, m.w - 56, 3}, kArcadeYellow);

        // Arcade Scoreboard PIN Display
        const ui::Rect pinBox{m.x + 36, m.y + 98, m.w - 72, 132};
        drawKartAngledRect(canvas, pinBox, 10, kArcadeDeep);
        canvas.fillRect({pinBox.x + 14, pinBox.y + 6, pinBox.w - 28, 2}, kArcadeTrim);
        const std::string pinTag = loftText("CÓDIGO PIN");
        fonts.bold.draw(canvas, pinTag, pinBox.x + (pinBox.w - fonts.bold.measure(pinTag, 14)) / 2,
                        pinBox.y + 18, 14, kArcadeLight);
        std::string spacedPin;
        for (size_t i = 0; i < onlinePinCode_.size(); ++i) {
            if (i > 0) spacedPin += "  ";
            spacedPin.push_back(onlinePinCode_[i]);
        }
        const int pw = pixel.measure(spacedPin, 54);
        pixel.draw(canvas, spacedPin, pinBox.x + (pinBox.w - pw) / 2, pinBox.y + 42, 54, kArcadeYellow);

        const std::string roomInfo = std::to_string(onlineRacersCount_) + "/8 " + loftText("pilotos") +
                                     "  •  " + std::to_string(onlineSpectatorsCount_) + " " + loftText("assistindo");
        fonts.semibold.draw(canvas, roomInfo,
                            pinBox.x + (pinBox.w - fonts.semibold.measure(roomInfo, 16)) / 2,
                            pinBox.y + pinBox.h - 28, 16, kTextSecondary);

        // 3 Angled Arcade Action Buttons
        const std::array<std::string, 3> pBtns = {{
            loftText("Criar Sala (PIN)"),
            loftText("Entrar como Piloto"),
            loftText("Assistir Sala")
        }};
        const std::array<const char* const*, 3> pIcons = {{kIconKey, kIconFlag, kIconEye}};
        for (int i = 0; i < 3; ++i) {
            const ui::Rect r = layout.pinBtn(i);
            const bool sel = (onlineFocusBtn_ == i);
            drawKartAngledFrame(canvas, r, 8,
                                sel ? kArcadeYellow : kArcadeTrim,
                                sel ? kArcadeYellow : kArcadeLight,
                                sel ? red : ui::rgba(20, 36, 64, 232));
            drawKartPixelIcon(canvas, pIcons[static_cast<size_t>(i)], r.x + (r.w - 24) / 2, r.y + 14,
                              sel ? kArcadeYellow : kArcadeLight, 2);
            const int tw = fonts.bold.measure(pBtns[static_cast<size_t>(i)], 16);
            const int lx = std::max(r.x + 12, r.x + (r.w - tw) / 2);
            fonts.bold.drawTruncated(canvas, pBtns[static_cast<size_t>(i)],
                                     lx, r.y + 48, 16, r.w - 24,
                                     kTextPrimary);
        }

        const bool kb = ui::g_keyboardHints.load();
        const std::string hint = kb ? loftText("← → Selecionar  •  Enter Confirmar  •  Esc Voltar")
                                    : ui::formatPromptText(loftText("← → Selecionar  •  [X] Confirmar  •  [O] Voltar"));
        fonts.semibold.draw(canvas, hint, m.x + (m.w - fonts.semibold.measure(hint, 15)) / 2,
                            m.y + m.h - 56, 15, kTextDim);
    }
}

void KartUi::notifyCupInputIfNeeded(const KartInput& input) {
    if (cupEngaged_ || !engine_.isCupMode() || engine_.isIntro() || screen_ != KartScreen::Racing || paused_) return;
    const bool hasInput = input.accelerate || input.brakeOrReverse || std::fabs(input.steer) >= 0.08f ||
                          input.useItem || input.drift;
    if (hasInput) {
        cupEngaged_ = true;
        if (onFirstCupInput) onFirstCupInput();
    }
}

bool KartUi::advanceCupRace() {
    if (!engine_.advanceToNextCupRace()) return false;
    physicsAccumSec_ = 0.0f;
    recordReplay(0);
    return true;
}

void KartUi::startChampionship(float introSeconds) {
    if (canStartCup && !canStartCup()) return;
    ++rematchCounter_;
    const uint32_t cupSeed = baseSeed_ + rematchCounter_ * 0x9E3779B9u;
    if (onlineRewards_) {
        const char* source = "menu";
        if (paused_) source = "pause-restart";
        else if (screen_ == KartScreen::Podium) source = "podium-rematch";
        else if (screen_ == KartScreen::RaceStandings) source = "standings";
        XC_LOGI("Kart cup requested: source=%s class=%s", source, difficultyLabel(selectedDifficulty_));
    }
    const uint32_t serverSeed = beginVerifiedCup ? beginVerifiedCup(selectedDifficulty_) : 0;
    if (onlineRewards_ && !serverSeed) return;
    const bool verified = serverSeed != 0;
    savedCup_.reset();
    if (onClearCupProgress) onClearCupProgress();
    recordingCup_ = true;
    resumedCupOffline_ = !verified;
    cupIntroSeconds_ = verified ? 3.6f : std::max(0.0f, introSeconds);
    cupEngaged_ = false;
    replayOverflow_ = false;
    replayRuns_.clear();
    verifiedReward_ = 0;
    rewardPending_ = false;
    engine_.startChampionship(playerAvatar_, playerName_, playerKartStyle_, verified ? serverSeed : cupSeed, 3,
                              selectedDifficulty_, cupIntroSeconds_);
    started_ = true;
    screen_ = KartScreen::Racing;
    paused_ = false;
    garageOpen_ = false;
    localVersusEmptyModalOpen_ = false;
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
    lastCompletedLaps_ = 0;
    lapStartSec_ = 0.0f;
    bestLapSec_ = 0.0f;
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

void KartUi::setDualScreen(bool on) {
    if (on && !dualScreen_ && started_ && screen_ == KartScreen::MainMenu) {
        rebuildMenuGaragePreview();
    }
    dualScreen_ = on;
}

void KartUi::setPlayerKartStyle(const KartStyle& style) {
    playerKartStyle_ = style;
    if (started_ && screen_ == KartScreen::MainMenu) {
        if (garageOpen_ || dualScreen_) rebuildMenuGaragePreview();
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
    if (!started_ || screen_ != KartScreen::MainMenu) return;
    localVersusEmptyModalOpen_ = false;
    garageOpen_ = true;
    rebuildMenuGaragePreview();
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
    // Bake pixel-accurate ground shadows once (they depend only on static base sprites).
    if (cachedKartShadows_[0].w <= 0) {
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
    }

    const int n = std::min(engine_.numRacers(), kMaxRacers);
    for (int i = 0; i < n; ++i) {
        rebuildKartCacheForRacer(i);
    }
}

void KartUi::triggerRematch() {
    if (engine_.isCupMode()) {
        startChampionship();
    } else if (engine_.isRoomVersus()) {
        openRoomLobby();
    } else {
        ++rematchCounter_;
        const uint32_t nextSeed = baseSeed_ + rematchCounter_ * 0x9E3779B9u;
        startNewRace(playerAvatar_, playerName_, nextSeed, playerKartStyle_, engine_.trackId(), engine_.numRacers());
    }
}

void KartUi::update(float dtSeconds) {
    if (!touchControlsActive()) resetTouchControls();
    if (!started_) return;
    const float dt = std::clamp(dtSeconds, 0.0f, 0.1f);
    if (dt <= 0.0f) return;

    if (screen_ == KartScreen::MainMenu || screen_ == KartScreen::OnlineLobby || screen_ == KartScreen::RoomLobby) {
        const float menuDt = std::min(dt, 0.05f);
        engine_.step(menuDt, KartInput{});
        if (engine_.isFinished()) resetBackdropRaceIfFinished();
        updateSkidMarks(menuDt);
    }

    if (screen_ == KartScreen::OnlineLobby) {
        garagePreviewTimer_ += dt;
        if (garagePreviewTimer_ >= 0.65f) {
            garagePreviewTimer_ -= 0.65f;
            garagePreviewDir_ = (garagePreviewDir_ + 1) & 7;
        }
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

    if (screen_ == KartScreen::RoomLobby) {
        return;
    }
    if (screen_ == KartScreen::OnlineLobby) {
        if (onlineFilling_) {
            onlineFillRemSec_ = std::max(0.0f, onlineFillRemSec_ - dt);
        }
        if (onlineKartEnabled_ && onlineKartAsyncRequest && !onlinePollBusy_) {
            const float baseInterval = (onlineSearching_ || onlineFilling_ || onlineWaitingRoom_ || onlineReadyActive_)
                                           ? 1.0f
                                           : 3.5f;
            const float pollInterval = onlinePollErrorStreak_ > 0
                                           ? onlinePollNextInterval_
                                           : std::clamp(onlinePollNextInterval_, baseInterval * 0.85f, baseInterval * 1.15f);
            onlinePollTimer_ += dt;
            if (onlinePollTimer_ >= pollInterval) {
                onlinePollNextInterval_ = util::jitteredSec(baseInterval);
                pollOnlineLobbyStatus();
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
        const int touchSteer = int(touchFingers_[Right].has_value()) - int(touchFingers_[Left].has_value());
        if (touchSteer) stepInput.steer = static_cast<float>(touchSteer);
        stepInput.accelerate |= touchFingers_[Gas].has_value();
        stepInput.brakeOrReverse |= touchFingers_[Brake].has_value();
        stepInput.drift |= touchFingers_[Drift].has_value() || touchDriftPressed_;
        stepInput.brakeOrReverse &= !stepInput.drift;
        stepInput.useItem |= touchItemPressed_;
        touchDriftPressed_ = false;
        touchItemPressed_ = false;
        if (recordingCup_) {
            const int steering = std::clamp(static_cast<int>(std::lround(stepInput.steer * 127.0f)), -127, 127);
            stepInput.steer = steering / 127.0f;
            const unsigned flags = (stepInput.accelerate ? 1u : 0u) |
                                   (stepInput.brakeOrReverse ? 2u : 0u) |
                                   (stepInput.useItem ? 4u : 0u) |
                                   (stepInput.drift ? 8u : 0u);
            recordReplay(kFixedStepMicros, steering, flags);
        }
        notifyCupInputIfNeeded(stepInput);
        if (onlineRaceActive_ && viewerSeat_ >= 0 && onOnlineP2pInput) {
            onOnlineP2pInput(stepInput);
        }
        if (engine_.isProjected()) {
            if (viewerSeat_ >= 0 && !onlineRaceActive_ && onRoomLocalInput) onRoomLocalInput(stepInput);
            break;
        }
        if (engine_.isRoomVersus() && !onlineRaceActive_ && onRoomLocalInput && viewerSeat_ >= 0) {
            onRoomLocalInput(stepInput);
        }
        if (!engine_.isRoomVersus() || (onlineRaceActive_ && !onOnlineP2pStart)) {
            engine_.step(kFixedStepSec, stepInput);
        }
        pendingInput_.useItem = false;
    }
    if (engine_.isFinished()) {
        physicsAccumSec_ = 0.0f;
    }

    // Smooth spring-arm camera heading follow (creates authentic Mario Kart turn-in feel!)
    const int camIdx = std::clamp(viewerSeat_ >= 0 ? viewerSeat_ : spectateTarget_,
                                  0, std::max(0, engine_.numRacers() - 1));
    const KartState& pl = engine_.kart(camIdx);
    if (!camHeadingInit_ || (pl.gapRecoverySec > 0.0f && pl.gapRecoverySec <= KartState::kGapFadeSec)) {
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
        lastCompletedLaps_ = 0;
        lapStartSec_ = engine_.raceElapsedSec();
        bestLapSec_ = 0.0f;
    }
    // Accurate lap timer: check right after physics step so Lap 1, Lap 2, and final lap all record cleanly!
    if (pl.completedLaps > lastCompletedLaps_) {
        const float nowRace = engine_.raceElapsedSec();
        const float lapDur = std::max(0.0f, nowRace - lapStartSec_);
        if (lapDur > 1.0f && (bestLapSec_ <= 0.0f || lapDur < bestLapSec_)) {
            bestLapSec_ = lapDur;
        }
        lapStartSec_ = nowRace;
        lastCompletedLaps_ = pl.completedLaps;
    }
    if (prevPhase != RacePhase::Finished && engine_.phase() == RacePhase::Finished) {
        if (recordingCup_) {
            XC_LOGI("Kart race finished: class=%s track=%d/%d replayRuns=%zu overflow=%d",
                    difficultyLabel(engine_.difficulty()), engine_.cupRaceIndex() + 1,
                    kCupTrackCount, replayRuns_.size(), replayOverflow_ ? 1 : 0);
        }
        if (engine_.isCupMode()) {
            if (!engine_.isCupComplete()) {
                const std::string rep = serializedReplay();
                if (!rep.empty()) {
                    KartSavedCup snap;
                    snap.seed = engine_.cupSeed();
                    snap.difficulty = engine_.difficulty();
                    snap.completedRaceIndex = engine_.cupRaceIndex();
                    snap.playerCupPoints = engine_.playerKart().cupPoints;
                    snap.playerCupRank = engine_.playerKart().cupRank;
                    snap.introSeconds = cupIntroSeconds_;
                    snap.replay = rep;
                    snap.engaged = cupEngaged_;
                    snap.online = onlineRewards_ && !resumedCupOffline_;
                    snap.expired = false;
                    if (onSaveCupProgress) onSaveCupProgress(snap);
                    savedCup_ = snap;
                }
            } else {
                savedCup_.reset();
                if (onClearCupProgress) onClearCupProgress();
            }
        }
        // After EVERY race, show animated Race Standings & Cup Points tally!
        // Visual Podium ONLY appears after the final Race 4/4 of the Championship!
        if (onlineRaceActive_) sendOnlineSettleIfNeeded();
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
            const bool emit = (!k.offRoad && !k.inWater && !k.rampAirborne && k.speed > 70.0f && (k.drifting || k.spinTimer > 0.0f));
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

    // 0. Empty-Loft Versus Local Modal
    if (localVersusEmptyModalOpen_) {
        pendingInput_ = KartInput{};
        if (nav.accept || nav.back || nav.esc) {
            localVersusEmptyModalOpen_ = false;
        }
        return;
    }

    // 1. Garage Customizer Modal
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
        const int count = menuItemCount();
        if (menuFocusIdx_ < 0 || menuFocusIdx_ >= count) menuFocusIdx_ = 0;
        if (nav.back || nav.esc) {
            exitRequested_ = true;
            return;
        }
        if (nav.up) {
            menuFocusIdx_ = (menuFocusIdx_ + count - 1) % count;
        } else if (nav.down) {
            menuFocusIdx_ = (menuFocusIdx_ + 1) % count;
        } else if (nav.left || nav.l1) {
            const int d = (static_cast<int>(selectedDifficulty_) + 2) % 3;
            selectedDifficulty_ = static_cast<KartDifficulty>(d);
        } else if (nav.right || nav.r1) {
            const int d = (static_cast<int>(selectedDifficulty_) + 1) % 3;
            selectedDifficulty_ = static_cast<KartDifficulty>(d);
        } else if (nav.triangle) {
            setRetroShaderEnabled(!playerKartStyle_.retroShader);
        } else if (nav.accept) {
            activateMainMenuRow(menuFocusIdx_);
        }
        return;
    }

    if (screen_ == KartScreen::RoomLobby) {
        pendingInput_ = KartInput{};
        if (nav.back || nav.esc) {
            if (onRoomLeave) onRoomLeave();
            startMenuRace();
            return;
        }
        if (nav.up) roomLobbyFocus_ = (roomLobbyFocus_ + 3) % 4;
        else if (nav.down) roomLobbyFocus_ = (roomLobbyFocus_ + 1) % 4;
        else if (nav.triangle) {
            if (onRoomTogglePlaySpectate) onRoomTogglePlaySpectate();
        } else if (roomLobby_.isHost && (nav.left || nav.right)) {
            const int dir = nav.right ? 1 : -1;
            if (roomLobbyFocus_ == 1) {
                const int t = (static_cast<int>(roomLobby_.trackId) + dir + kCupTrackCount) % kCupTrackCount;
                roomLobby_.trackId = static_cast<TrackId>(t);
                if (onRoomSelectTrack) onRoomSelectTrack(roomLobby_.trackId);
            } else if (roomLobbyFocus_ == 2) {
                const int d = (static_cast<int>(roomLobby_.difficulty) + dir + 3) % 3;
                roomLobby_.difficulty = static_cast<KartDifficulty>(d);
                selectedDifficulty_ = roomLobby_.difficulty;
                if (onRoomSelectDifficulty) onRoomSelectDifficulty(roomLobby_.difficulty);
            }
        } else if (nav.accept) {
            if (roomLobbyFocus_ == 0 && roomLobby_.isHost) {
                if (onRoomStartRace) onRoomStartRace();
            } else if (roomLobbyFocus_ == 1 || roomLobbyFocus_ == 2) {
                if (onRoomTogglePlaySpectate) onRoomTogglePlaySpectate();
            } else if (roomLobbyFocus_ == 3) {
                if (onRoomLeave) onRoomLeave();
                startMenuRace();
            }
        }
        return;
    }

    if (screen_ == KartScreen::OnlineLobby) {
        pendingInput_ = KartInput{};
        if (onlineReadyActive_) {
            if (nav.left || nav.right) onlineFocusBtn_ = 1 - onlineFocusBtn_;
            else if (nav.back || nav.esc) {
                onlineReadyActive_ = false;
                if (onlineKartAsyncRequest) {
                    auto req = json::Value::object();
                    req.set("op", "leave");
                    req.set("matchId", onlineMatchId_);
                    onlineKartAsyncRequest(std::move(req), nullptr);
                }
            } else if (nav.accept && onlineKartAsyncRequest) {
                auto req = json::Value::object();
                req.set("op", onlineFocusBtn_ == 0 ? "ready" : "leave");
                req.set("matchId", onlineMatchId_);
                onlineKartAsyncRequest(std::move(req), [this](json::Value reply) {
                    if (onlineFocusBtn_ == 0) {
                        onlineMyReady_ = true;
                        onlineStatusMsg_ = loftText("Pronto! Aguardando demais pilotos...");
                    } else {
                        onlineReadyActive_ = false;
                    }
                    (void)reply;
                });
            }
            return;
        }
        if (onlinePinModalOpen_) {
            if (nav.back || nav.esc) {
                onlinePinModalOpen_ = false;
                return;
            }
            if (nav.left || nav.right) onlineFocusBtn_ = (onlineFocusBtn_ + (nav.right ? 1 : 2)) % 3;
            else if (nav.accept && onlineKartAsyncRequest) {
                auto req = json::Value::object();
                if (onlineFocusBtn_ == 0) {
                    req.set("op", "create_room");
                    req.set("trackId", static_cast<int>(roomLobby_.trackId));
                    req.set("difficulty", static_cast<int>(selectedDifficulty_));
                } else if (onlineFocusBtn_ == 1) {
                    req.set("op", "join_room");
                    req.set("roomCode", onlinePinCode_);
                } else {
                    req.set("op", "spectate_room");
                    req.set("roomCode", onlinePinCode_);
                }
                onlineKartAsyncRequest(std::move(req), [this](json::Value reply) {
                    if (reply["roomCode"].isString() && !reply["roomCode"].str().empty()) {
                        onlinePinCode_ = reply["roomCode"].str();
                        onlineMatchId_ = reply["matchId"].str();
                        onlineWaitingRoom_ = true;
                        onlineStatusMsg_ = std::string(loftText("Sala Online PIN: ")) + onlinePinCode_;
                    } else if (reply["error"].isString()) {
                        onlineStatusMsg_ = loftText("Não foi possível entrar na sala: ") + reply["error"].str();
                    }
                });
            }
            return;
        }
        if (nav.back || nav.esc) {
            if (onlineFilling_ || onlineWaitingRoom_) {
                stopOnlineRaceSession(true);
            } else if (onlineSearching_ && onlineKartAsyncRequest) {
                auto req = json::Value::object();
                req.set("op", "cancel_queue");
                onlineKartAsyncRequest(std::move(req), nullptr);
            }
            onlineSearching_ = false;
            onlineWaitingRoom_ = false;
            onlineFilling_ = false;
            startMenuRace();
            return;
        }
        if (onlineFilling_) return;
        if (nav.up) onlineFocusBtn_ = (onlineFocusBtn_ + 2) % 3;
        else if (nav.down) onlineFocusBtn_ = (onlineFocusBtn_ + 1) % 3;
        else if (nav.accept) {
            if (onlineFocusBtn_ == 0 && onlineKartEnabled_ && onlineKartAsyncRequest) {
                if (onlineSearching_) {
                    onlineSearching_ = false;
                    auto req = json::Value::object();
                    req.set("op", "cancel_queue");
                    const uint64_t gen = onlineSessionGen_;
                    onlineKartAsyncRequest(std::move(req), [this, gen](json::Value reply) {
                        if (gen != onlineSessionGen_) return;
                        applyOnlineLiveCounts(reply);
                    });
                    onlineStatusMsg_ = loftText("Busca cancelada.");
                } else {
                    onlineSearching_ = true;
                    onlineStatusMsg_ = loftText("Buscando pilotos online (Casual · 2–8 jogadores)...");
                    auto req = json::Value::object();
                    req.set("op", "queue");
                    req.set("mode", "casual");
                    req.set("difficulty", static_cast<int>(selectedDifficulty_));
                    const uint64_t gen = onlineSessionGen_;
                    onlineKartAsyncRequest(std::move(req), [this, gen](json::Value reply) {
                        if (gen != onlineSessionGen_) return;
                        applyOnlineLiveCounts(reply);
                        const std::string st = reply["status"].str();
                        if (st == "filling") {
                            onlineSearching_ = false;
                            onlineFilling_ = true;
                            onlineMatchId_ = reply["matchId"].str();
                            onlineFillRemSec_ = static_cast<float>(reply["fillRemainingSec"].asInt(30));
                            onlineRacersCount_ = static_cast<int>(reply["racersCount"].asInt(2));
                            onlineIsHost_ = reply["isHost"].asBool();
                            onlineHostXuid_ = reply["hostXuid"].str();
                            onlineRacers_.clear();
                            for (const auto& r : reply["racers"].items()) {
                                onlineRacers_.emplace_back(r["xuid"].str(), r["name"].str());
                            }
                        } else if (st == "ready_check") {
                            onlineSearching_ = false;
                            onlineReadyActive_ = true;
                            onlineMatchId_ = reply["matchId"].str();
                        }
                    });
                }
            } else if (onlineFocusBtn_ == 1) {
                onlineStatusMsg_ = loftText("Modo Ranqueado em breve!");
            } else if (onlineFocusBtn_ == 2) {
                startMenuRace();
            }
        }
        return;
    }

    // 3a. Between-Race Animated Points Tally Screen (NO Podium between races!)
    if (screen_ == KartScreen::RaceStandings || (engine_.isFinished() && screen_ != KartScreen::Podium)) {
        if (screen_ != KartScreen::RaceStandings) {
            screen_ = KartScreen::RaceStandings;
            standingsAnimSec_ = 2.80f;
            standingsFocusBtn_ = 0;
            postFinishLockSec_ = 0.45f;
        }
        pendingInput_ = KartInput{};
        if (nav.back || nav.esc) {
            if (onlineRaceActive_) {
                stopOnlineRaceSession(true);
                startMenuRace();
                return;
            }
            if (engine_.isCupMode() && !engine_.isCupComplete() && standingsFocusBtn_ != 1) {
                if (standingsAnimSec_ < 2.25f) standingsAnimSec_ = 2.85f;
                standingsFocusBtn_ = 1;
                return;
            }
            startMenuRace();
            return;
        }
        if (nav.left || nav.up || nav.right || nav.down) {
            standingsFocusBtn_ = 1 - standingsFocusBtn_;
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
            } else {
                if (onlineRaceActive_) stopOnlineRaceSession(true);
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
        if (nav.left || nav.up || nav.right || nav.down) {
            podiumFocusBtn_ = 1 - podiumFocusBtn_;
        } else if (nav.accept && postFinishLockSec_ <= 0.0f) {
            if (podiumFocusBtn_ == 0) {
                startChampionship();
            } else {
                if (onlineRaceActive_) stopOnlineRaceSession(true);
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
    if (viewerSeat_ == -1 && (nav.l1 || nav.r1 || nav.left || nav.right)) {
        const int n = std::max(1, engine_.numRacers());
        const int dir = (nav.r1 || nav.right) ? 1 : -1;
        spectateTarget_ = (spectateTarget_ + dir + n) % n;
        return;
    }
    if (viewerSeat_ == -1 && (nav.back || nav.esc)) {
        if (onRoomLeave) onRoomLeave();
        startMenuRace();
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
            pauseFocusBtn_ = (pauseFocusBtn_ + 4) % 5;
        } else if (nav.down) {
            pauseFocusBtn_ = (pauseFocusBtn_ + 1) % 5;
        } else if ((nav.left || nav.right) && pauseFocusBtn_ == 1) {
            setRetroShaderEnabled(!playerKartStyle_.retroShader);
        } else if (nav.accept) {
            if (pauseFocusBtn_ == 0) paused_ = false;
            else if (pauseFocusBtn_ == 1) setRetroShaderEnabled(!playerKartStyle_.retroShader);
            else if (pauseFocusBtn_ == 2) triggerRematch();
            else if (pauseFocusBtn_ == 3) {
                paused_ = false;
                if (onlineRaceActive_) stopOnlineRaceSession(true);
                startMenuRace();
            } else {
                if (onlineRaceActive_) stopOnlineRaceSession(true);
                exitRequested_ = true;
            }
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

    const bool accel = nav.accept || nav.acceptHeld || nav.r2Analog > 0.20f;
    const bool brake = nav.l2Analog > 0.20f;
    const bool drift = nav.r1 || nav.r1Held || nav.driftHeld;

    pendingInput_.steer = steer;
    pendingInput_.accelerate = accel;
    pendingInput_.brakeOrReverse = brake;
    pendingInput_.drift = drift;
    if (nav.l1 || nav.square) {
        pendingInput_.useItem = true;
    }
    notifyCupInputIfNeeded(pendingInput_);
}

ui::Rect KartUi::touchControlRect(TouchControl control, const ui::Rect& box) {
    constexpr std::array<ui::Rect, TouchControlCount> positions{{
        {48, 876, 156, 144}, {220, 876, 156, 144},
        {1502, 876, 156, 144}, {1502, 716, 156, 144},
        {1674, 716, 156, 144}, {1674, 876, 156, 144},
        {1702, 602, 128, 96},
    }};
    const auto r = positions[control];
    return {box.x + r.x * box.w / 1920, box.y + r.y * box.h / 1080,
            r.w * box.w / 1920, r.h * box.h / 1080};
}

bool KartUi::touchControlsActive() const {
    if (dualScreen_ || viewerSeat_ == -1) return false;
#if defined(XC_PLATFORM_MOBILE)
    return started_ && screen_ == KartScreen::Racing && !paused_ &&
           !engine_.isFinished() && platform::hasTouchscreen() && !input::hasGamepad();
#else
    return false;
#endif
}

void KartUi::resetTouchControls() {
    touchFingers_ = {};
    touchItemPressed_ = false;
    touchDriftPressed_ = false;
}

bool KartUi::handleTouch(const app::shell::TouchEvent& ev) {
    using Kind = app::shell::TouchEvent::Kind;
    if (!touchControlsActive()) {
        resetTouchControls();
        return false;
    }
    if (ev.kind == Kind::Cancel) {
        resetTouchControls();
        return true;
    }
    for (auto& finger : touchFingers_) {
        if (finger != ev.fingerId) continue;
        if (ev.kind == Kind::Up) finger.reset();
        return true;
    }
    if (ev.kind != Kind::Down) return false;

    for (size_t i = 0; i < touchFingers_.size(); ++i) {
        const auto control = static_cast<TouchControl>(i);
        const auto rect = touchControlRect(control, {0, 0, 1920, 1080});
        if (!pointInRect(static_cast<int>(ev.x), static_cast<int>(ev.y), rect)) continue;
        if (touchFingers_[i]) return true;
        if (control == Pause) {
            resetTouchControls();
            ui::NavInput nav;
            nav.options = true;
            handleInput(nav);
        } else {
            touchFingers_[i] = ev.fingerId;
            if (control == Item && !engine_.isIntro()) touchItemPressed_ = true;
            if (control == Drift && !engine_.isIntro()) touchDriftPressed_ = true;
            if (control == Gas && engine_.isIntro()) {
                ui::NavInput nav;
                nav.accept = true;
                handleInput(nav);
            }
        }
        return true;
    }
    return false;
}

bool KartUi::handlePointer(int x, int y, bool clicked, int /*wheelDelta*/) {
    if (!started_) return false;
    const ui::Rect box = kartViewportRect(1920, 1080, compact43_);

    if (localVersusEmptyModalOpen_) {
        const ui::Rect modal = emptyLoftModalRect(box);
        const ui::Rect okBtn = emptyLoftOkRect(modal);
        if (clicked && (pointInRect(x, y, okBtn) || !pointInRect(x, y, modal))) {
            localVersusEmptyModalOpen_ = false;
        }
        return true;
    }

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

    if (screen_ == KartScreen::RoomLobby) {
        const KartRoomLayout layout{box, compact43_};
        for (int i = 0; i < 4; ++i) {
            const ui::Rect row = layout.actionRow(i);
            if (pointInRect(x, y, row)) {
                roomLobbyFocus_ = i;
                if (clicked) {
                    if (i == 0 && roomLobby_.isHost) {
                        if (onRoomStartRace) onRoomStartRace();
                    } else if (i == 1 && roomLobby_.isHost) {
                        const int dir = (x < row.x + row.w / 2) ? -1 : 1;
                        const int t = (static_cast<int>(roomLobby_.trackId) + dir + kCupTrackCount) % kCupTrackCount;
                        roomLobby_.trackId = static_cast<TrackId>(t);
                        if (onRoomSelectTrack) onRoomSelectTrack(roomLobby_.trackId);
                    } else if (i == 2 && roomLobby_.isHost) {
                        const int dir = (x < row.x + row.w / 2) ? -1 : 1;
                        const int d = (static_cast<int>(roomLobby_.difficulty) + dir + 3) % 3;
                        roomLobby_.difficulty = static_cast<KartDifficulty>(d);
                        selectedDifficulty_ = roomLobby_.difficulty;
                        if (onRoomSelectDifficulty) onRoomSelectDifficulty(roomLobby_.difficulty);
                    } else if (i == 3) {
                        if (onRoomLeave) onRoomLeave();
                        startMenuRace();
                    }
                }
                return true;
            }
        }
        if (pointInRect(x, y, layout.roleToggle())) {
            if (clicked && onRoomTogglePlaySpectate) onRoomTogglePlaySpectate();
            return true;
        }
        return pointInRect(x, y, box);
    }

    if (screen_ == KartScreen::OnlineLobby) {
        const KartOnlineLayout layout{box, compact43_};
        if (onlineReadyActive_) {
            for (int i = 0; i < 2; ++i) {
                if (pointInRect(x, y, layout.readyBtn(i))) {
                    onlineFocusBtn_ = i;
                    if (clicked) {
                        ui::NavInput nav{};
                        nav.accept = true;
                        handleInput(nav);
                    }
                    return true;
                }
            }
            return pointInRect(x, y, box);
        }
        if (onlinePinModalOpen_) {
            const ui::Rect modal = layout.pinModal();
            if (!pointInRect(x, y, modal)) {
                if (clicked) onlinePinModalOpen_ = false;
                return true;
            }
            for (int i = 0; i < 3; ++i) {
                if (pointInRect(x, y, layout.pinBtn(i))) {
                    onlineFocusBtn_ = i;
                    if (clicked) {
                        ui::NavInput nav{};
                        nav.accept = true;
                        handleInput(nav);
                    }
                    return true;
                }
            }
            return true;
        }
        if (onlineFilling_) {
            if (pointInRect(x, y, layout.fillingCancelBtn())) {
                if (clicked) {
                    stopOnlineRaceSession(true);
                    startMenuRace();
                }
                return true;
            }
            return pointInRect(x, y, box);
        }
        for (int i = 0; i < 3; ++i) {
            if (pointInRect(x, y, layout.modeRow(i))) {
                onlineFocusBtn_ = i;
                if (clicked) {
                    ui::NavInput nav{};
                    nav.accept = true;
                    handleInput(nav);
                }
                return true;
            }
        }
        return pointInRect(x, y, box);
    }

    if (screen_ == KartScreen::MainMenu) {
        const KartMenuLayout layout{box, savedCup_.has_value()};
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
        const int count = menuItemCount();
        for (int i = 0; i < count; ++i) {
            const ui::Rect row = layout.mode(i);
            if (pointInRect(x, y, row)) {
                menuFocusIdx_ = i;
                if (clicked) activateMainMenuRow(i);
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
        const int btnW = (barW - btnGap) / 2;
        for (int i = 0; i < 2; ++i) {
            ui::Rect btn{barX + i * (btnW + btnGap), btnY, btnW, 54};
            if (pointInRect(x, y, btn)) {
                if (clicked || (standingsAnimSec_ >= 2.25f && postFinishLockSec_ <= 0.0f)) {
                    standingsFocusBtn_ = i;
                }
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
        const int btnW = (barW - btnGap) / 2;
        for (int i = 0; i < 2; ++i) {
            ui::Rect btn{barX + i * (btnW + btnGap), btnY, btnW, 54};
            if (pointInRect(x, y, btn)) {
                podiumFocusBtn_ = i;
                if (clicked) {
                    if (i == 0) startChampionship();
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
        for (int i = 0; i < 5; ++i) {
            ui::Rect row{modal.x + 28, modal.y + 82 + i * 74, modal.w - 56, 58};
            if (pointInRect(x, y, row)) {
                pauseFocusBtn_ = i;
                if (clicked) {
                    if (i == 0) paused_ = false;
                    else if (i == 1) setRetroShaderEnabled(!playerKartStyle_.retroShader);
                    else if (i == 2) triggerRematch();
                    else if (i == 3) { paused_ = false; startMenuRace(); }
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
    // In 4:3 compact mode (box.w == 1440 inside 1920), only sample the centered 360 columns (-25% CPU)
    // and blit 2x2 exact integer pixels into the 720x540 buffer for zero stretching!
    const bool slice43 = (compact43_ && box.w == 1440 && box.h == 1080);
    const int sxBegin = slice43 ? 60 : 0;
    const int sxEnd = slice43 ? 420 : kIntW;
    const uint32_t fogCol = th.skyBot;
    const float uLeft = (0.5f - static_cast<float>(kIntW) * 0.5f) / focalLen;
    const int texSize = trk.textureSize;
    const float worldHalf = trk.worldHalf;
    const float texScale = static_cast<float>(texSize) / (2.0f * worldHalf);
    const uint32_t* __restrict__ colorTexPtr = trk.colorTex.data();
    const uint32_t farA = th.farTerrainA;
    const uint32_t farB = th.farTerrainB;
    const float farScale = 0.045f;
    for (int sy = kHorizonY; sy < kIntH; ++sy) {
        const float dy = static_cast<float>(sy - kHorizonY) + 0.5f;
        const float dist = (camHeight * focalLen) / dy;
        const int fog256 = std::clamp(static_cast<int>((1.0f - dy / 28.0f) * 224.0f), 0, 224);

        const float stepWx = (dist / focalLen) * rightX;
        const float stepWy = (dist / focalLen) * rightY;
        const float wx0 = camX + dist * (fwdX + uLeft * rightX) + static_cast<float>(sxBegin) * stepWx;
        const float wy0 = camY + dist * (fwdY + uLeft * rightY) + static_cast<float>(sxBegin) * stepWy;

        float u = (wx0 + worldHalf) * texScale;
        float v = (wy0 + worldHalf) * texScale;
        const float du = stepWx * texScale;
        const float dv = stepWy * texScale;
        float gxF = wx0 * farScale;
        float gyF = wy0 * farScale;
        const float dgxF = stepWx * farScale;
        const float dgyF = stepWy * farScale;

        uint32_t* __restrict__ dst = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
        if (fog256 == 0) {
            for (int sx = sxBegin; sx < sxEnd; ++sx) {
                const int ix = static_cast<int>(u);
                const int iy = static_cast<int>(v);
                if (static_cast<unsigned>(ix) < static_cast<unsigned>(texSize) &&
                    static_cast<unsigned>(iy) < static_cast<unsigned>(texSize)) {
                    dst[sx] = colorTexPtr[static_cast<size_t>(iy) * static_cast<size_t>(texSize) + static_cast<size_t>(ix)];
                } else {
                    dst[sx] = ((static_cast<int>(gxF) ^ static_cast<int>(gyF)) & 1) ? farA : farB;
                }
                u += du;
                v += dv;
                gxF += dgxF;
                gyF += dgyF;
            }
        } else {
            for (int sx = sxBegin; sx < sxEnd; ++sx) {
                const int ix = static_cast<int>(u);
                const int iy = static_cast<int>(v);
                uint32_t pxCol;
                if (static_cast<unsigned>(ix) < static_cast<unsigned>(texSize) &&
                    static_cast<unsigned>(iy) < static_cast<unsigned>(texSize)) {
                    pxCol = colorTexPtr[static_cast<size_t>(iy) * static_cast<size_t>(texSize) + static_cast<size_t>(ix)];
                } else {
                    pxCol = ((static_cast<int>(gxF) ^ static_cast<int>(gyF)) & 1) ? farA : farB;
                }
                dst[sx] = lerpColor(pxCol, fogCol, fog256);
                u += du;
                v += dv;
                gxF += dgxF;
                gyF += dgyF;
            }
        }
    }

    // 3. Blit internal Mode-7 framebuffer to Canvas::data() (integer fast path, respects Canvas::scaleDiv)
    const int s = canvas.scaleDiv();
    ui::Rect dstBox = box;
    ui::Rect clip = canvas.clip();
    if (s > 1) {
        dstBox = {box.x / s, box.y / s, std::max(1, (box.x + box.w) / s - box.x / s),
                  std::max(1, (box.y + box.h) / s - box.y / s)};
        clip = {clip.x / s, clip.y / s, std::max(0, (clip.x + clip.w + s - 1) / s - clip.x / s),
                std::max(0, (clip.y + clip.h + s - 1) / s - clip.y / s)};
    }
    uint32_t* canvasPx = canvas.data();
    const int stride = canvas.bufferWidth();
    const int dstX0 = std::max(0, std::max(dstBox.x, clip.x));
    const int dstY0 = std::max(0, std::max(dstBox.y, clip.y));
    const int dstX1 = std::min(canvas.bufferWidth(), std::min(dstBox.x + dstBox.w, clip.x + clip.w));
    const int dstY1 = std::min(canvas.bufferHeight(), std::min(dstBox.y + dstBox.h, clip.y + clip.h));

    if (dstX1 > dstX0 && dstY1 > dstY0) {
        if (slice43 && s == 2 && dstBox.w == 720 && dstBox.h == 540 && dstX0 == dstBox.x &&
            dstX1 == dstBox.x + dstBox.w) {
            // Exact 2x2 integer fast-path blit for 360x270 -> 720x540 (RG DS 4:3)
            for (int sy = 0; sy < kIntH; ++sy) {
                const int outY = dstBox.y + sy * 2;
                if (outY + 2 <= dstY0 || outY >= dstY1) continue;
                const uint32_t* srcRow = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW) + 60];
                uint32_t* row0 = canvasPx + static_cast<size_t>(outY) * static_cast<size_t>(stride) +
                                 static_cast<size_t>(dstBox.x);
                for (int sx = 0; sx < 360; ++sx) {
                    const uint32_t p = srcRow[sx];
                    row0[sx * 2] = p;
                    row0[sx * 2 + 1] = p;
                }
                if (outY + 1 < dstY1) {
                    std::memcpy(row0 + stride, row0, 720 * sizeof(uint32_t));
                }
            }
        } else if (!slice43 && s == 2 && dstBox.w == kIntW * 2 && dstBox.h == kIntH * 2 &&
                   dstX0 == dstBox.x && dstX1 == dstBox.x + dstBox.w) {
            // Exact 2x2 integer fast-path blit for 480x270 -> 960x540 (webOS / 540p 16:9)
            const size_t rowBytes = static_cast<size_t>(dstBox.w) * sizeof(uint32_t);
            for (int sy = 0; sy < kIntH; ++sy) {
                const int outY = dstBox.y + sy * 2;
                if (outY + 2 <= dstY0 || outY >= dstY1) continue;
                const uint32_t* srcRow = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
                const int firstY = std::max(outY, dstY0);
                uint32_t* row0 = canvasPx + static_cast<size_t>(firstY) * static_cast<size_t>(stride) +
                                 static_cast<size_t>(dstBox.x);
                for (int sx = 0; sx < kIntW; ++sx) {
                    const uint32_t p = srcRow[sx];
                    row0[sx * 2] = p;
                    row0[sx * 2 + 1] = p;
                }
                if (firstY == outY && outY + 1 < dstY1) {
                    std::memcpy(row0 + stride, row0, rowBytes);
                }
            }
        } else if (s == 1 && dstBox.w == kIntW * kScale && dstBox.h == kIntH * kScale && dstX0 == dstBox.x &&
            dstX1 == dstBox.x + dstBox.w) {
            for (int sy = 0; sy < kIntH; ++sy) {
                const int outY = dstBox.y + sy * kScale;
                if (outY + kScale <= dstY0 || outY >= dstY1) continue;
                const uint32_t* srcRow = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
                const int firstY = std::max(outY, dstY0);
                const int lastY = std::min(outY + kScale, dstY1);
                uint32_t* baseRow = canvasPx + static_cast<size_t>(firstY) * static_cast<size_t>(stride) +
                                    static_cast<size_t>(dstBox.x);
                for (int sx = 0; sx < kIntW; ++sx) {
                    const uint32_t p = srcRow[sx];
                    uint32_t* dst4 = baseRow + sx * kScale;
#if defined(__ARM_NEON)
                    vst1q_u32(dst4, vdupq_n_u32(p));
#else
                    dst4[0] = p; dst4[1] = p; dst4[2] = p; dst4[3] = p;
#endif
                }
                const size_t rowBytes = static_cast<size_t>(dstBox.w) * sizeof(uint32_t);
                for (int ry = firstY + 1; ry < lastY; ++ry) {
                    std::memcpy(canvasPx + static_cast<size_t>(ry) * static_cast<size_t>(stride) + static_cast<size_t>(dstBox.x),
                                baseRow, rowBytes);
                }
            }
        } else {
            for (int dy = dstY0; dy < dstY1; ++dy) {
                const int sy = ((dy - dstBox.y) * kIntH) / std::max(1, dstBox.h);
                const uint32_t* srcRow = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
                uint32_t* dstRow = canvasPx + static_cast<size_t>(dy) * static_cast<size_t>(stride);
                for (int dx = dstX0; dx < dstX1; ++dx) {
                    const int sx = ((dx - dstBox.x) * kIntW) / std::max(1, dstBox.w);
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
        const ui::Rect projBox = (compact43_ && box.w == 1440 && box.h == 1080)
                                     ? ui::Rect{0, 0, 1920, 1080}
                                     : box;
        const float scaleX = static_cast<float>(projBox.w) / static_cast<float>(kIntW);
        const float scaleY = static_cast<float>(projBox.h) / static_cast<float>(kIntH);

        for (const auto& sm : skidMarks_) {
            const float dx0 = sm.x0 - camX, dy0 = sm.y0 - camY;
            const float dx1 = sm.x1 - camX, dy1 = sm.y1 - camY;
            const float d0 = dx0 * fwdX + dy0 * fwdY;
            const float d1 = dx1 * fwdX + dy1 * fwdY;
            if (d0 <= 10.0f || d1 <= 10.0f || (d0 > 460.0f && d1 > 460.0f)) continue;
            const float lat0 = dx0 * rightX + dy0 * rightY;
            const float lat1 = dx1 * rightX + dy1 * rightY;
            const float sx0 = static_cast<float>(projBox.x) + (static_cast<float>(kIntW) * 0.5f + (lat0 / d0) * focal) * scaleX;
            const float sy0 = static_cast<float>(projBox.y) + (static_cast<float>(kHorizonY) + (camH * focal) / d0) * scaleY;
            const float sx1 = static_cast<float>(projBox.x) + (static_cast<float>(kIntW) * 0.5f + (lat1 / d1) * focal) * scaleX;
            const float sy1 = static_cast<float>(projBox.y) + (static_cast<float>(kHorizonY) + (camH * focal) / d1) * scaleY;
            const float avgD = (d0 + d1) * 0.5f;
            const float thick = std::clamp((focal / avgD) * scaleX * 1.65f, 2.0f, 15.0f);
            const float life = std::clamp(1.0f - sm.ageSec / 2.6f, 0.0f, 1.0f);
            canvas.line(sx0, sy0, sx1, sy1, thick, ui::rgba(14, 16, 22, static_cast<uint8_t>(std::lround(life * 112.0f))));
        }

        struct OccluderSpan {
            int x0, x1, y;
            float inverseDepthAtX0, inverseDepthStep;
            ui::Color color;
        };
        std::vector<OccluderSpan> occluders;
        int occMinX = std::numeric_limits<int>::max();
        int occMaxX = std::numeric_limits<int>::min();
        int occMinY = std::numeric_limits<int>::max();
        int occMaxY = std::numeric_limits<int>::min();
        struct WorldVertex { float x, y, z; };
        struct ViewVertex { float lateral, depth, z; };
        struct ScreenVertex { float x, y, inverseDepth; };
        const bool maskTrackBillboards = engine_.track().tunnels.empty();
        auto drawFace = [&](std::initializer_list<WorldVertex> face, ui::Color color) {
            constexpr float nearPlane = 12.0f;
            std::array<ViewVertex, 6> vertices{};
            size_t count = 0;
            auto view = [&](WorldVertex p) {
                const float dx = p.x - camX, dy = p.y - camY;
                return ViewVertex{dx * rightX + dy * rightY, dx * fwdX + dy * fwdY, p.z};
            };
            auto previous = view(*(face.end() - 1));
            for (const auto& p : face) {
                const auto current = view(p);
                const bool inside = current.depth >= nearPlane;
                if (inside != (previous.depth >= nearPlane)) {
                    const float f = (nearPlane - previous.depth) / (current.depth - previous.depth);
                    vertices[count++] = {previous.lateral + f * (current.lateral - previous.lateral),
                                         nearPlane, previous.z + f * (current.z - previous.z)};
                }
                if (inside) vertices[count++] = current;
                previous = current;
            }
            if (count < 3) return;
            std::array<ScreenVertex, 6> screen{};
            float top = static_cast<float>(box.y + box.h);
            float bottom = static_cast<float>(box.y);
            for (size_t n = 0; n < count; ++n) {
                const auto& p = vertices[n];
                screen[n] = {projBox.x + (kIntW * 0.5f + p.lateral * focal / p.depth) * scaleX,
                             projBox.y + (kHorizonY + (camH - p.z) * focal / p.depth) * scaleY,
                             1.0f / p.depth};
                top = std::min(top, screen[n].y);
                bottom = std::max(bottom, screen[n].y);
            }
            const int first = std::max(box.y, static_cast<int>(std::floor(top)));
            const int end = std::min(box.y + box.h, static_cast<int>(std::ceil(bottom)));
            for (int y = first; y < end; ++y) {
                const float scan = y + 0.5f;
                float left = std::numeric_limits<float>::infinity();
                float right = -left;
                float leftDepth = 0.0f, rightDepth = 0.0f;
                for (size_t n = 0; n < count; ++n) {
                    const auto& a = screen[n];
                    const auto& b = screen[(n + 1) % count];
                    if ((a.y > scan) == (b.y > scan)) continue;
                    const float f = (scan - a.y) / (b.y - a.y);
                    const float x = a.x + (b.x - a.x) * f;
                    const float invDepth = a.inverseDepth + (b.inverseDepth - a.inverseDepth) * f;
                    if (x < left) { left = x; leftDepth = invDepth; }
                    if (x > right) { right = x; rightDepth = invDepth; }
                }
                if (!(left < right)) continue;
                const int x0 = std::max(box.x, static_cast<int>(std::floor(left)));
                const int x1 = std::min(box.x + box.w, static_cast<int>(std::ceil(right)));
                if (x1 > x0) {
                    canvas.fillRect({x0, y, x1 - x0, 1}, color);
                    if (maskTrackBillboards) {
                        const float step = (rightDepth - leftDepth) / (right - left);
                        occluders.push_back({x0, x1, y, leftDepth + (x0 + 0.5f - left) * step, step, color});
                        occMinX = std::min(occMinX, x0);
                        occMaxX = std::max(occMaxX, x1);
                        occMinY = std::min(occMinY, y);
                        occMaxY = std::max(occMaxY, y);
                    }
                }
            }
        };

        auto drawPyramid = [&](float x, float y, float half, float height, bool distant) {
            const float dx = x - camX, dy = y - camY;
            const float depth = dx * fwdX + dy * fwdY;
            const float lateral = dx * rightX + dy * rightY;
            if (depth < -half * 1.5f || std::fabs(lateral) > std::max(depth, 0.0f) * kIntW / (2.0f * focal) + half * 2.5f)
                return;
            const std::array<WorldVertex, 4> base{{
                {-half,-half,0}, {half,-half,0}, {half,half,0}, {-half,half,0}
            }};
            const float edge = half * (1.0f - camH / height);
            const std::array visible{dy > edge, -dx > edge, -dy > edge, dx > edge};
            const std::array colors{ui::rgba(212,150,73), ui::rgba(244,190,104),
                                    ui::rgba(177,112,57), ui::rgba(154,94,48)};
            const int courses = distant ? 1 : 14;
            for (size_t face = 0; face < base.size(); ++face) {
                if (!visible[face]) continue;
                const auto a = base[face];
                const auto b = base[(face + 1) % base.size()];
                auto course = [&](WorldVertex corner, int level) {
                    const float t = static_cast<float>(level) / courses;
                    return WorldVertex{x + corner.x * (1.0f-t), y + corner.y * (1.0f-t), height * t};
                };
                for (int level = 0; level < courses; ++level) {
                    const auto c = distant ? lerpColor(colors[face], ui::rgba(171, 115, 104), 143) : colors[face];
                    const auto shade = level % 2 ? c : ui::rgba((c & 255) * 94 / 100, ((c >> 8) & 255) * 94 / 100,
                                                                ((c >> 16) & 255) * 94 / 100);
                    drawFace({course(a,level),course(b,level),course(b,level+1),course(a,level+1)}, shade);
                }
            }
        };
        if (engine_.track().id == TrackId::ValeDoPorDoSol) {
            drawPyramid(-1670, 220, 195, 205, true);
            drawPyramid(-1340, -1030, 145, 145, true);
            drawPyramid(-300, -1700, 210, 225, true);
            drawPyramid(1070, -1470, 180, 180, true);
            drawPyramid(1670, 330, 240, 245, true);
            drawPyramid(630, 1690, 170, 175, true);
            drawPyramid(-670, 1530, 210, 215, true);
            drawPyramid(0, 0, 225, 225, false);
        }

        for (const auto& tunnel : engine_.track().tunnels) {
            const auto& map = engine_.track();
            constexpr int segments = 14;
            constexpr float ceiling = 108.0f;
            const float half = map.roadHalfWidth + 8.0f;
            auto point = [&](float t, float lateral, float z) {
                WorldVertex p{0, 0, z};
                float heading;
                map.worldPosAt(t, lateral, p.x, p.y, heading);
                return p;
            };
            for (int i = segments - 1; i >= 0; --i) {
                const float start = tunnel.entryT + (tunnel.exitT - tunnel.entryT) * i / segments;
                const float end = tunnel.entryT + (tunnel.exitT - tunnel.entryT) * (i + 1) / segments;
                const auto center = point((start + end) * 0.5f, 0.0f, 0.0f);
                const float dx = center.x - camX, dy = center.y - camY;
                const float depth = dx * fwdX + dy * fwdY;
                if (depth < -100.0f || depth > 1050.0f ||
                    std::fabs(dx * rightX + dy * rightY) > std::max(0.0f, depth) * kIntW / (2.0f * focal) + 140.0f)
                    continue;
                const auto wall = i % 2 ? ui::rgba(53,31,94) : ui::rgba(33,24,67);
                for (float side : {-half, half}) {
                    drawFace({point(start,side,0),point(end,side,0),point(end,side,ceiling),point(start,side,ceiling)}, wall);
                    drawFace({point(start,side,44),point(end,side,44),point(end,side,49),point(start,side,49)},
                             i % 2 ? ui::rgba(130,100,255) : ui::rgba(84,212,248));
                    const float stripe = start + (end-start)*0.10f;
                    drawFace({point(start,side,0),point(stripe,side,0),point(stripe,side,ceiling),point(start,side,ceiling)},
                             ui::rgba(91,60,155));
                }
                drawFace({point(start,-half,ceiling),point(start,half,ceiling),
                          point(end,half,ceiling),point(end,-half,ceiling)}, ui::rgba(28,20,57));
                const float stripe = start + (end-start)*0.12f;
                drawFace({point(start,-half,ceiling),point(start,half,ceiling),
                          point(stripe,half,ceiling),point(stripe,-half,ceiling)}, ui::rgba(224,76,225));
                if (i == 0 || i == segments - 1) {
                    const float t = i == 0 ? start : end;
                    drawFace({point(t,-half,ceiling-12),point(t,half,ceiling-12),
                              point(t,half,ceiling),point(t,-half,ceiling)}, ui::rgba(237,95,222));
                }
            }
        }

        for (const auto& ramp : engine_.track().ramps) {
            const bool neon = !engine_.track().tunnels.empty();
            auto deck = [&](float progress, float side, float height) {
                WorldVertex pos{0, 0, height};
                float heading;
                const float t = ramp.startT + (ramp.lipT - ramp.startT) * progress;
                engine_.track().worldPosAt(t, ramp.lateral + ramp.halfWidth * side, pos.x, pos.y, heading);
                return pos;
            };
            const auto leftFoot = deck(0,-1,0), rightFoot = deck(0,1,0);
            const auto leftLip = deck(1,-1,ramp.height), rightLip = deck(1,1,ramp.height);
            const auto leftBase = deck(1,-1,0), rightBase = deck(1,1,0);
            drawFace({leftFoot,leftBase,leftLip}, ui::rgba(115,65,36));
            drawFace({rightFoot,rightBase,rightLip}, ui::rgba(131,73,37));
            drawFace({leftBase,rightBase,rightLip,leftLip}, ui::rgba(106,60,35));
            for (int plank = 0; plank < 10; ++plank) {
                const float a = plank / 10.0f, b = (plank + 1) / 10.0f;
                drawFace({deck(a,-1,a*ramp.height),deck(a,1,a*ramp.height),
                          deck(b,1,b*ramp.height),deck(b,-1,b*ramp.height)},
                         neon ? (plank % 2 ? ui::rgba(76,56,169) : ui::rgba(100,113,226))
                              : (plank % 2 ? ui::rgba(182,110,55) : ui::rgba(226,157,80)));
            }
            drawFace({deck(0.9f,-1,ramp.height*0.9f),deck(0.9f,1,ramp.height*0.9f),
                      rightLip,leftLip}, neon ? ui::rgba(255,102,215) : ui::rgba(255,221,125));
        }

        // A mesh face can be in front of only part of a sprite. Compare reciprocal
        // depth along each covered scanline and redraw only that part of the face.
        auto occludeBillboard = [&](ui::Rect bounds, float depth) {
            if (occluders.empty()) return;
            if (bounds.y + bounds.h <= occMinY || bounds.y > occMaxY ||
                bounds.x + bounds.w <= occMinX || bounds.x >= occMaxX) return;
            const float spriteDepth = 1.0f / depth;
            for (const auto& span : occluders) {
                if (span.y < bounds.y || span.y >= bounds.y + bounds.h) continue;
                int from = std::max(span.x0, bounds.x);
                int to = std::min(span.x1, bounds.x + bounds.w);
                if (from >= to) continue;
                const float first = span.inverseDepthAtX0 + (from - span.x0) * span.inverseDepthStep;
                const float last = span.inverseDepthAtX0 + (to - 1 - span.x0) * span.inverseDepthStep;
                if (std::max(first, last) <= spriteDepth) continue;
                if (std::min(first, last) <= spriteDepth) {
                    const float crossing = (spriteDepth - first) / span.inverseDepthStep;
                    if (span.inverseDepthStep > 0) from += static_cast<int>(std::floor(crossing)) + 1;
                    else to = from + static_cast<int>(std::ceil(crossing));
                }
                if (from < to) canvas.fillRect({from, span.y, to - from, 1}, span.color);
            }
        };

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

        auto project = [&](float wx, float wy, BillboardKind kind, int idx, float plantHeight = 0.0f) {
            const float dx = wx - camX;
            const float dy = wy - camY;
            const float depth = dx * fwdX + dy * fwdY;
            if (depth <= (plantHeight > 0.0f ? 0.0f : 10.0f) || depth > 920.0f) return;
            const float projectionDepth = std::max(depth, 10.0f);
            const float lat = dx * rightX + dy * rightY;
            const float sxInt = static_cast<float>(kIntW) * 0.5f + (lat / projectionDepth) * focal;
            const float syInt = static_cast<float>(kHorizonY) + (camH * focal) / projectionDepth;
            const int screenX = projBox.x + static_cast<int>(std::lround(sxInt * scaleX));
            const int groundY = projBox.y + static_cast<int>(std::lround(syInt * scaleY));
            const float pxPerWorld = (focal / projectionDepth) * scaleX;
            if (plantHeight > 0.0f) {
                const float height = plantHeight * pxPerWorld;
                if (screenX + height < box.x || screenX - height > box.x + box.w ||
                    groundY - height * 1.3f > box.y + box.h || groundY < box.y) return;
            } else {
                if (screenX < box.x - 220 || screenX > box.x + box.w + 220) return;
                if (groundY < box.y + 40 || groundY > box.y + box.h + 220) return;
            }
            billboards.push_back(Billboard{kind, idx, depth, screenX, groundY, pxPerWorld});
        };

        for (int i = 0; i < static_cast<int>(engine_.itemBoxes().size()); ++i) {
            const auto& b = engine_.itemBoxes()[static_cast<size_t>(i)];
            if (b.active) project(b.x, b.y, BillboardKind::ItemBox, i);
        }
        for (int i = 0; i < static_cast<int>(engine_.track().obstacles.size()); ++i) {
            const auto& ob = engine_.track().obstacles[static_cast<size_t>(i)];
            const float plantHeight = ob.kind == ObstacleKind::Palm ? 82.0f
                                    : ob.kind == ObstacleKind::Cactus ? 47.0f : 0.0f;
            project(ob.x, ob.y, BillboardKind::Obstacle, i, plantHeight);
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
                    const bool plant = ob.kind == ObstacleKind::Palm || ob.kind == ObstacleKind::Cactus;
                    const float visWorld = (ob.kind == ObstacleKind::TrafficCone)  ? 18.0f
                                         : (ob.kind == ObstacleKind::BarrierCrate) ? 21.5f
                                         : (ob.kind == ObstacleKind::CanyonRock)   ? 22.0f
                                         : (ob.kind == ObstacleKind::Palm)         ? 82.0f
                                         : (ob.kind == ObstacleKind::Cactus)       ? 47.0f : 17.0f;
                    const int sz = std::max(10, static_cast<int>(std::lround(bb.pxPerWorld * visWorld)));
                    const int size = plant ? sz : std::min(sz, 148);
                    if (!plant) {
                        canvas.fillRect({bb.screenX - size * 5 / 9, bb.groundY - std::max(2, size / 9),
                                         std::max(6, size * 10 / 9), std::max(4, size / 4)},
                                        ui::rgba(6, 10, 18, 150), std::max(2, size / 8));
                    }
                    const int baseY = bb.groundY;
                    if (ob.kind == ObstacleKind::TrafficCone) {
                        // Retro striped orange/white racing traffic cone on dark rubber pad
                        const int baseW = std::max(8, size * 9 / 10);
                        canvas.fillRect({bb.screenX - baseW / 2, baseY - std::max(4, size / 5), baseW, std::max(4, size / 5)},
                                        ui::rgba(28, 34, 48), 2);
                        const int h1 = std::max(4, size * 3 / 10);
                        const int h2 = std::max(3, size * 2 / 10);
                        const int h3 = std::max(4, size * 3 / 10);
                        const int w1 = std::max(6, size * 7 / 10);
                        const int w2 = std::max(4, size * 5 / 10);
                        const int w3 = std::max(3, size * 3 / 10);
                        const int y1 = baseY - std::max(4, size / 5) - h1;
                        const int y2 = y1 - h2;
                        const int y3 = y2 - h3;
                        canvas.fillRect({bb.screenX - w1 / 2, y1, w1, h1}, ui::rgba(249, 115, 22), 2);
                        canvas.fillRect({bb.screenX - w2 / 2, y2, w2, h2}, ui::rgba(248, 250, 252), 1);
                        canvas.fillRect({bb.screenX - w3 / 2, y3, w3, h3}, ui::rgba(234, 88, 12), 2);
                        canvas.strokeRect({bb.screenX - w1 / 2, y1, w1, h1}, ui::rgba(15, 23, 42, 190), 1, 2);
                    } else if (ob.kind == ObstacleKind::BarrierCrate) {
                        // Beach striped hazard wooden sawhorse / crate barrier
                        const int bw = std::max(10, size);
                        const int bh = std::max(8, size * 4 / 5);
                        ui::Rect cr{bb.screenX - bw / 2, baseY - bh, bw, bh};
                        canvas.fillRect(cr, ui::rgba(180, 83, 9), 4);
                        canvas.fillRect({cr.x + 2, cr.y + bh / 5, bw - 4, std::max(3, bh / 4)}, ui::rgba(250, 204, 21), 2);
                        canvas.fillRect({cr.x + bw / 4, cr.y + bh / 5, std::max(3, bw / 5), std::max(3, bh / 4)}, ui::rgba(15, 23, 42), 1);
                        canvas.fillRect({cr.x + bw * 2 / 3, cr.y + bh / 5, std::max(3, bw / 5), std::max(3, bh / 4)}, ui::rgba(15, 23, 42), 1);
                        canvas.strokeRect(cr, ui::rgba(24, 24, 34), 2, 4);
                    } else if (ob.kind == ObstacleKind::Cactus) {
                        const int x = bb.screenX;
                        const int trunk = std::max(3, size / 4);
                        const int arm = std::max(2, size / 6);
                        const auto green = ui::rgba(32, 128, 75);
                        canvas.fillRect({x - trunk / 2, baseY - size, trunk, size}, green, arm / 2);
                        canvas.fillRect({x - arm * 2, baseY - size * 3 / 4, arm, size / 3}, green, arm / 2);
                        canvas.fillRect({x + arm, baseY - size * 4 / 5, arm, size * 3 / 8}, green, arm / 2);
                        canvas.fillRect({x - arm * 2, baseY - size / 2, arm * 4, arm}, green, arm / 2);
                        canvas.fillRect({x - trunk / 3, baseY - size + arm, std::max(1, trunk / 4),
                                         size - arm * 2}, ui::rgba(91, 179, 101));
                    } else if (ob.kind == ObstacleKind::Palm) {
                        const float x = static_cast<float>(bb.screenX);
                        const float y = static_cast<float>(baseY);
                        const float h = static_cast<float>(size);
                        const float crownX = x + h * 0.17f;
                        const float crownY = y - h;
                        canvas.line(x, y, x + h * 0.07f, y - h * 0.5f, h * 0.16f, ui::rgba(147, 91, 49));
                        canvas.line(x + h * 0.07f, y - h * 0.5f, crownX, crownY, h * 0.11f, ui::rgba(182, 122, 63));
                        for (int side : {-1, 1}) {
                            const float direction = static_cast<float>(side);
                            for (int leaf = 0; leaf < 3; ++leaf) {
                                const float fan = static_cast<float>(leaf);
                                const float tipX = crownX + direction * h * (0.48f - fan * 0.09f);
                                const float arcY = crownY + h * (fan * 0.16f - 0.19f);
                                const auto green = leaf == 0 ? ui::rgba(70, 169, 84) : ui::rgba(30, 122, 70);
                                canvas.line(crownX, crownY, (crownX + tipX) * 0.5f, arcY, h * 0.12f, green);
                                canvas.line((crownX + tipX) * 0.5f, arcY, tipX, arcY + h * 0.12f, h * 0.07f, green);
                            }
                        }
                    } else if (ob.kind == ObstacleKind::CanyonRock) {
                        // Faceted terracotta desert boulder pillar
                        const int bw = std::max(10, size);
                        const int bh = std::max(10, size * 9 / 10);
                        ui::Rect rk{bb.screenX - bw / 2, baseY - bh, bw, bh};
                        canvas.fillRect(rk, ui::rgba(154, 68, 38), std::max(4, bw / 4));
                        canvas.fillRect({rk.x + bw / 6, rk.y + 3, bw * 2 / 3, std::max(3, bh / 3)},
                                        ui::rgba(217, 119, 68), std::max(3, bw / 5));
                        canvas.strokeRect(rk, ui::rgba(54, 24, 18), 2, std::max(4, bw / 4));
                    } else {
                        // Cyber Neon glowing lane bollard
                        const int bw = std::max(6, size * 5 / 10);
                        const int bh = std::max(10, size * 10 / 9);
                        ui::Rect py{bb.screenX - bw / 2, baseY - bh, bw, bh};
                        canvas.fillRect(py, ui::rgba(20, 28, 52), 3);
                        canvas.fillRect({py.x + 1, py.y + bh / 4, std::max(2, bw - 2), std::max(3, bh / 5)}, kPinkNeon, 1);
                        canvas.fillRect({py.x + 1, py.y + bh * 3 / 5, std::max(2, bw - 2), std::max(3, bh / 5)}, kCyanNeon, 1);
                        canvas.fillCircle(static_cast<float>(bb.screenX), static_cast<float>(py.y),
                                          std::max(3.0f, static_cast<float>(bw) * 0.55f), kCyanNeon);
                        canvas.strokeRect(py, ui::rgba(226, 232, 240, 180), 1, 3);
                    }
                    occludeBillboard({bb.screenX - size, baseY - 2 * size, 2 * size + 1, 3 * size}, bb.depth);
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
                    const int pulseW = ui::reduceMotion()
                        ? sz
                        : sz + static_cast<int>(std::lround(std::sin(nowSeconds * 26.0f) * std::max(1.0f, sz * 0.06f)));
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

                    float height = k.hopOffset * (k.rampAirborne ? 1.0f : 0.48f);
                    if (!k.rampAirborne && !engine_.track().ramps.empty()) {
                        const auto q = engine_.track().queryPoint(k.x, k.y);
                        for (const auto& ramp : engine_.track().ramps) {
                            if (q.normT >= ramp.startT && q.normT <= ramp.lipT &&
                                std::fabs(q.signedLat - ramp.lateral) <= ramp.halfWidth)
                                height += ramp.height * (q.normT - ramp.startT) / (ramp.lipT - ramp.startT);
                        }
                    }
                    float projectedHop = height * bb.pxPerWorld;
                    if (k.rampAirborne) {
                        // Compress the drawn arc without changing the flight time or where the kart lands.
                        const float groundCenter = bb.groundY - sprSz * 0.22f;
                        const float lowerLimit = box.y + box.h * 0.50f;
                        const float headroom = std::min(box.h * 0.14f,
                                                        std::max(box.h * 0.035f, groundCenter - lowerLimit));
                        const float rampHeight = !engine_.track().tunnels.empty() ? 19.0f : 17.0f;
                        const float deck = std::min(headroom, rampHeight * bb.pxPerWorld);
                        projectedHop = height <= rampHeight ? deck * height / rampHeight
                                      : deck + (headroom - deck) * std::clamp((height - rampHeight) / 93.0f, 0.0f, 1.0f);
                    }
                    const int hopPx = static_cast<int>(std::lround(projectedHop));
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
                    if (!k.inWater && shadSpr.w > 0 && shadSpr.h > 0) {
                        LoftRenderer::drawScaledSubImage(canvas, shadSpr, {0, 0, shadSpr.w, shadSpr.h},
                                                         {dstX, groundDstY, sprSz, sprSz}, (hopPx > 2) ? 190 : 255);
                    }

                    if (k.inWater && k.accelerating && k.speed > 28.0f) {
                        const float power = std::clamp(k.speed / 170.0f, 0.2f, 1.0f);
                        const float scale = static_cast<float>(sprSz) / 90.0f;
                        for (int side : {-1, 1}) {
                            for (int drop = 0; drop < 7; ++drop) {
                                const float life = std::fmod(nowSeconds * (2.8f + power) +
                                                   drop / 7.0f + bb.index * 0.11f, 1.0f);
                                const float x = bb.screenX + side * (18.0f + life * (25.0f + 20.0f * power)) * scale;
                                const float y = bb.groundY + (life * 9.0f -
                                                4.0f * life * (1.0f-life) * (13.0f + 14.0f * power)) * scale;
                                canvas.fillCircle(x, y, (3.2f - life) * scale,
                                                  ui::rgba(207, 250, 255, static_cast<uint8_t>(225.0f * (1-life))));
                            }
                        }
                    }
                    const bool showDriftFx = (!k.inWater && k.drifting && k.speed > 75.0f && k.spinTimer <= 0.0f);
                    const bool showBoostFx = (k.boostTimer > 0.0f);
                    const bool showAccelFx = (!k.inWater && k.accelerating && k.speed > 55.0f && k.spinTimer <= 0.0f);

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
                                                         {dstX, dstY, sprSz, sprSz},
                                                         k.gapRecoverySec > 0.0f
                                                             ? static_cast<uint8_t>(255.0f * std::fabs(1.0f - k.gapRecoverySec / KartState::kGapFadeSec))
                                                             : 255);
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

                    int tagWidth = 0;
                    if (!k.isPlayer && !k.name.empty() && bb.depth < 380.0f && sprSz >= 34) {
                        tagWidth = std::min(148, fonts.bold.measure(k.name, 12) + 12);
                        ui::Rect tagR{bb.screenX - tagWidth / 2, dstY - 18, tagWidth, 18};
                        canvas.fillRect(tagR, ui::rgba(10, 15, 25, 195), 9);
                        canvas.strokeRect(tagR, ui::withAlpha(k.kartColor, 225), 1, 9);
                        fonts.bold.drawTruncated(canvas, k.name, tagR.x + 6,
                                                 fonts.bold.centeredY(tagR.y, tagR.h, 12), 12, tagWidth - 12, kTextPrimary);
                    }
                    // Include the kart, effects, shield and name tag in the mesh depth comparison.
                    const int left = std::min(std::min(dstX, bb.screenX) - sprSz / 2, bb.screenX - tagWidth / 2);
                    const int top = dstY - std::max(18, sprSz / 12);
                    const int right = std::max(std::max(dstX + sprSz, bb.screenX) + sprSz / 2,
                                               bb.screenX - tagWidth / 2 + tagWidth);
                    const int bottom = std::max(dstY + sprSz, groundDstY + sprSz) + sprSz / 4;
                    occludeBillboard({left, top, right - left, bottom - top}, bb.depth);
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

    const ui::Font& pixel = kartPixelFont(fonts.bold);
    const bool hasResume = savedCup_.has_value();
    const KartMenuLayout layout{box, hasResume};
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

    const int psboxLsb = &pixel != &fonts.bold ? 5 : 0;
    const int kartLsb = &pixel != &fonts.bold ? 16 : 0;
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

    const int count = menuItemCount();
    const int titlePx = hasResume ? (compact43_ ? 28 : 33) : 40;
    for (int i = 0; i < count; ++i) {
        const bool isResumeRow = hasResume && (i == 0);
        const int baseIdx = hasResume ? (i - 1) : i;
        const auto& mode = isResumeRow ? kResumeMenuMode : kMenuModes[baseIdx];
        const ui::Rect row = layout.mode(i);
        const bool selected = i == menuFocusIdx_;
        if (selected) {
            const int barW = compact43_ ? (row.w - 110) : (row.w - 16);
            for (int y = 0; y < row.h; y += 2) {
                const int x = row.x + (row.h - y) / 5;
                const int edgeAtY = topEdge - ((row.y - box.y + y) / stepHeight) * pixelSize;
                const int drawW = std::min(barW, std::max(0, (box.x + edgeAtY - 6) - x));
                if (drawW > 0) {
                    canvas.fillRect({x, row.y + y, drawW, 2}, isResumeRow ? kEmerald : red);
                    canvas.fillRect({x, row.y + y, std::min(8, drawW), 2}, yellow);
                }
            }
        }
        const auto color = mode.upcoming && !selected ? kTextDim : kTextPrimary;
        drawKartMenuIcon(canvas, mode, row.x + 34, row.y + (row.h - 36) / 2,
                         (selected || isResumeRow) ? yellow : color);
        if (isResumeRow && savedCup_) {
            const int nextRaceNum = std::clamp(savedCup_->completedRaceIndex + 2, 2, kCupTrackCount);
            const int64_t nowEpoch = static_cast<int64_t>(std::time(nullptr));
            const bool isExpired = savedCup_->expired ||
                (savedCup_->online && savedCup_->startedAtSec > 0 && nowEpoch >= savedCup_->startedAtSec + 7200);
            const bool isOfflineOnOnline = onlineRewards_ && (!savedCup_->online || isExpired);
            std::string sub = std::string(difficultyLabel(savedCup_->difficulty)) + "  •  " +
                              loftText("Corrida ") + std::to_string(nextRaceNum) + "/4";
            if (isExpired) {
                sub += std::string("  •  ") + loftText("Offline (2h)");
            } else if (isOfflineOnOnline) {
                sub += std::string("  •  ") + loftText("Offline");
            }
            pixel.draw(canvas, loftText(mode.title), row.x + 92, row.y + 8, compact43_ ? 24 : 28, color);
            const ui::Color subCol = isOfflineOnOnline
                                         ? ui::rgba(253, 186, 116)
                                         : (selected ? kTextPrimary : yellow);
            fonts.semibold.drawTruncated(canvas, sub, row.x + 92, row.y + 42, 16,
                                         compact43_ ? (row.w - 200) : (row.w - 110), subCol);
        } else {
            const char* rowTitle = (hasResume && baseIdx == 0) ? loftText("Nova Copa") : loftText(mode.title);
            pixel.draw(canvas, rowTitle, row.x + 92, pixel.centeredY(row.y, row.h, titlePx), titlePx, color);
            if (!isResumeRow && baseIdx == 1 && roomLobby_.inLoftRoom &&
                (roomLobby_.raceActive || roomLobby_.racerCount > 0 || roomLobby_.spectatorCount > 0)) {
                const std::string live = roomLobby_.raceActive
                    ? std::string(loftText("Corrida ativa (Entrar/Assistir)"))
                    : (std::to_string(roomLobby_.racerCount) + "/8");
                const int subPx = compact43_ ? 14 : 18;
                const int subX = compact43_ ? (row.x + 250) : (row.x + 390);
                pixel.draw(canvas, live.c_str(), subX, pixel.centeredY(row.y, row.h, subPx), subPx,
                           roomLobby_.raceActive ? kEmerald : (selected ? yellow : kCyanNeon));
            } else if (mode.upcoming) {
                const char* soonTxt = loftText("Em breve");
                const int soonPx = compact43_ ? 16 : 21;
                const int soonX = compact43_ ? (row.x + 256) : (row.x + 384);
                pixel.draw(canvas, soonTxt, soonX, pixel.centeredY(row.y, row.h, soonPx), soonPx, color);
            }
        }
    }

    pixel.draw(canvas, loftText("CILINDRADA"), left, box.y + 786, 22, kTextSecondary);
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
    const char* crtText = playerKartStyle_.retroShader ? loftText("CRT ligado") : loftText("CRT desligado");
    const int crtTextX = crt.x + crt.w - pixel.measure(crtText, 22);
    const int crtCy = crt.y + crt.h / 2;
    if (kb) {
        int hintX = left;
        hintX += drawKeyCap("Enter", hintX, footerCy) + 12;
        hintX = pixel.draw(canvas, loftText("Selecionar"), hintX, hintY, 23, kTextSecondary) + 40;
        hintX += drawKeyCap("← →", hintX, footerCy) + 12;
        hintX = pixel.draw(canvas, loftText("Cilindrada"), hintX, hintY, 23, kTextSecondary) + 40;
        hintX += drawKeyCap("Esc", hintX, footerCy) + 12;
        pixel.draw(canvas, loftText("Voltar"), hintX, hintY, 23, kTextSecondary);

        const int fCapW = fonts.bold.measure("F", 16) + 20;
        drawKeyCap("F", crtTextX - fCapW - 12, crtCy);
        pixel.draw(canvas, crtText, crtTextX, pixel.centeredY(crt.y, crt.h, 22), 22, kTextPrimary);
    } else {
        int hintX = left;
        ui::drawFaceButton(canvas, fonts.bold, style, ui::PadButton::Cross,
                           static_cast<float>(hintX + 15), static_cast<float>(footerCy), 15.0f);
        hintX = pixel.draw(canvas, loftText("Selecionar"), hintX + 42, hintY, 23, kTextSecondary) + 44;
        hintX = fonts.bold.draw(canvas, "← →", hintX, fonts.bold.centeredY(footer.y, footer.h, 23), 23, yellow);
        hintX = pixel.draw(canvas, loftText("Cilindrada"), hintX + 12, hintY, 23, kTextSecondary) + 44;
        ui::drawFaceButton(canvas, fonts.bold, style, ui::PadButton::Circle,
                           static_cast<float>(hintX + 15), static_cast<float>(footerCy), 15.0f);
        pixel.draw(canvas, loftText("Voltar"), hintX + 42, hintY, 23, kTextSecondary);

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
    const int activeCamIdx = std::clamp(viewerSeat_ >= 0 ? viewerSeat_ : spectateTarget_,
                                        0, std::max(0, engine_.numRacers() - 1));
    const KartState& player = engine_.kart(activeCamIdx);
    const int n = engine_.numRacers();

    // Subtle darkened live Mode-7 vista of the finished track behind the scoreboard!
    const float flyT = std::fmod(nowSeconds * 0.025f, 1.0f);
    float cx = 0.0f, cy = 0.0f, ch = 0.0f;
    engine_.track().worldPosAt(flyT, 0.0f, cx, cy, ch);
    renderMode7Background(canvas, box, cx, cy, ch, kCamHeight + 16.0f, kFocalLen, nowSeconds);
    canvas.fillRect(box, ui::rgba(8, 13, 25, 206), 16);

    // 3-Phase Tally Animation Timings:
    // 0.00..0.45s: Reveal rows with pre-race totals + earned race points (+15..+1)
    // 0.45..2.15s: Point-by-point animated transfer from "+pts" -> loftText("TOTAL DA COPA")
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

    const auto kartOrdinalPlace = [](int place) -> std::string {
        const std::string n = std::to_string(place);
        switch (ui::language()) {
        case ui::Language::English: {
            const int m100 = place % 100;
            const int m10 = place % 10;
            const char* suf = (m100 >= 11 && m100 <= 13) ? "th"
                            : (m10 == 1) ? "st"
                            : (m10 == 2) ? "nd"
                            : (m10 == 3) ? "rd" : "th";
            return n + suf + " Place";
        }
        case ui::Language::Spanish:
            return n + ".º lugar";
        case ui::Language::French:
            return n + (place == 1 ? "re place" : "e place");
        case ui::Language::German:
            return n + ". Platz";
        case ui::Language::Italian:
            return n + "° posto";
        case ui::Language::Korean:
            return n + "위";
        case ui::Language::PortugueseBR:
        default:
            return n + "º Lugar";
        }
    };

    // 1. Top Race Result Banner
    const int boardW = std::min(1160, box.w - 80);
    const int boardX = box.x + (box.w - boardW) / 2;
    {
        ui::Rect hdr{boardX, box.y + 44, boardW, 96};
        canvas.fillRect(hdr, ui::rgba(13, 21, 36, 238), 16);
        canvas.strokeRect(hdr, (player.place == 1) ? kGoldBorder : kBorderMuted, (player.place == 1) ? 2 : 1, 16);

        const std::string localizedTrack = loftText(engine_.track().name.c_str());
        const std::string title = engine_.isCupMode()
                                      ? (std::string(loftText("RESULTADO DA CORRIDA ")) + std::to_string(engine_.cupRaceIndex() + 1) + "/4 — " + localizedTrack)
                                      : (std::string(loftText("RESULTADO DA CORRIDA — ")) + localizedTrack);
        fonts.bold.draw(canvas, title, hdr.x + 24, hdr.y + 14, 28, kTextPrimary);

        std::string sub = loftText("Classe %1  •  Você chegou em %2 (+%3 pts)");
        if (onlineRaceActive_ || onlineSettleDone_) {
            const KartState& leader = [&]() -> const KartState& {
                for (int i = 0; i < n; ++i) if (engine_.kart(i).place == 1) return engine_.kart(i);
                return player;
            }();
            sub = std::string(loftText("Online Casual  •  1º: ")) + leader.name;
            if (onlineSettleDone_) {
                if (onlineRewardGold_ > 0) {
                    sub += "  •  +" + std::to_string(onlineRewardGold_) + " PSBox Gold";
                } else if (onlineRewardCapReason_ == "hourly_cap") {
                    sub += loftText("  •  0G (teto 60G/h)");
                } else if (onlineRewardCapReason_ == "daily_cap") {
                    sub += loftText("  •  0G (teto 120G/dia)");
                }
            } else {
                sub += loftText("  •  Confirmando Gold...");
            }
        } else if (engine_.isRoomVersus()) {
            const KartState& leader = [&]() -> const KartState& {
                for (int i = 0; i < n; ++i) if (engine_.kart(i).place == 1) return engine_.kart(i);
                return player;
            }();
            sub = std::string(loftText("Versus Local  •  1º: ")) + leader.name;
        } else {
            auto replaceToken = [](std::string& s, const char* tok, const std::string& val) {
                if (const auto pos = s.find(tok); pos != std::string::npos) s.replace(pos, 2, val);
            };
            replaceToken(sub, "%1", difficultyLabel(engine_.difficulty()));
            replaceToken(sub, "%2", kartOrdinalPlace(player.place));
            replaceToken(sub, "%3", std::to_string(player.lastRacePoints));
        }
        fonts.semibold.draw(canvas, sub, hdr.x + 24, hdr.y + 54, 16,
                            (player.place == 1) ? kGold : kTextSecondary);

        // Status Pill on Top-Right (Contabilizando... / Classificacao Atualizada!)
        const char* stLbl = countingNow ? loftText("CONTABILIZANDO...") : (doneAnim ? loftText("PONTOS ATUALIZADOS") : loftText("FIM DA CORRIDA"));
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
        fonts.bold.draw(canvas, loftText("COPA"),           colPos,   hy, 13, kTextDim);
        fonts.bold.draw(canvas, loftText("PILOTO"),         colName,  hy, 13, kTextDim);
        fonts.bold.draw(canvas, loftText("CHEGADA"),        colPlace, hy, 13, kTextDim);
        fonts.bold.draw(canvas, loftText("PONTOS CORRIDA"), colGain,  hy, 13, kTextDim);
        fonts.bold.draw(canvas, loftText("TOTAL DA COPA"),  colBar,   hy, 13, kTextDim);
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
            const std::string nameLbl = rk.name + (rk.isPlayer ? loftText(" (Voce)") : "");
            fonts.semibold.draw(canvas, nameLbl, colName, fonts.semibold.centeredY(row.y, row.h, 18), 18,
                                rk.isPlayer ? kGold : kTextPrimary);

            // Race Finish Position pill (localized ordinal)
            const std::string plStr = kartOrdinalPlace(rk.place);
            ui::Rect plPill{colPlace, row.y + (row.h - 32) / 2, 118, 32};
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
                const int pulse = ui::reduceMotion()
                    ? 16
                    : static_cast<int>(std::lround(std::fabs(std::sin(t * 14.0f)) * 32.0f));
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
    const int btnW = (barW - btnGap) / 2;

    std::string btn0 = loftText("Nova Corrida [X]");
    if (t < 2.25f) {
        btn0 = loftText("Pular Contagem [X]");
    } else if (engine_.isCupMode()) {
        if (!engine_.isCupComplete()) {
            btn0 = std::string(loftText("Proxima Corrida (")) + std::to_string(engine_.cupRaceIndex() + 2) + "/4) [X]";
        } else {
            btn0 = loftText("Cerimonia do Podio! [X]");
        }
    }
    const std::array<std::string, 2> btnLabels = {{
        ui::formatPromptText(btn0),
        ui::formatPromptText(loftText("Menu Inicial [O]"))
    }};
    for (int i = 0; i < 2; ++i) {
        ui::Rect btn{barX + i * (btnW + btnGap), btnY, btnW, 54};
        const bool sel = (standingsFocusBtn_ == i);
        const ui::Color accent = (i == 0) ? (engine_.isCupComplete() && doneAnim ? kGold : kEmerald)
                                          : kGold;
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
    const int activeCamIdx = std::clamp(viewerSeat_ >= 0 ? viewerSeat_ : spectateTarget_,
                                        0, std::max(0, engine_.numRacers() - 1));
    const KartState& player = engine_.kart(activeCamIdx);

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
        const char* msg = playerWon ? loftText("LINHA DE CHEGADA! 1o LUGAR!") : loftText("CORRIDA FINALIZADA!");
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
        const int skyH = dualScreen_ ? ((box.h * 68) / 100) : ((box.h * 58) / 100);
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
        const int floorRows = dualScreen_ ? ((floorH / tileH) + 2) : 4;
        for (int ry = 0; ry < floorRows; ++ry) {
            for (int rx = 0; rx < (box.w / tileW) + 2; ++rx) {
                const bool w = ((rx ^ ry) & 1) == 0;
                canvas.fillRect({box.x + rx * tileW, floorY + ry * tileH, tileW, tileH},
                                w ? ui::rgba(44, 52, 72) : ui::rgba(24, 30, 44));
            }
        }
        canvas.fillRect({box.x, floorY - 3, box.w, 6}, playerWon ? kGold : kBorderMuted);

        // 2. Parked Customized PixelLab Karts flanking the podium stage!
        const int kartSz = dualScreen_ ? 204 : 156;
        const int kartOffX = dualScreen_ ? 356 : 276;
        const int kartY = dualScreen_ ? (floorY - 36) : (floorY - 56);
        if (byRank.size() >= 1) {
            const int r1 = byRank[0];
            if (cachedKartEmptySE_[static_cast<size_t>(r1)].w > 0) {
                const ui::Image& k1 = cachedKartEmptySE_[static_cast<size_t>(r1)];
                canvas.fillRect({box.x + box.w / 2 + kartOffX + 12, kartY + kartSz - 44, kartSz - 24, 24}, ui::rgba(0, 0, 0, 120), 12);
                LoftRenderer::drawScaledSubImage(canvas, k1, {0, 0, k1.w, k1.h},
                                                 {box.x + box.w / 2 + kartOffX, kartY, kartSz, kartSz}, 255);
            }
        }
        if (byRank.size() >= 2) {
            const int r2 = byRank[1];
            if (cachedKartEmptySE_[static_cast<size_t>(r2)].w > 0) {
                const ui::Image& k2 = cachedKartEmptySE_[static_cast<size_t>(r2)];
                canvas.fillRect({box.x + box.w / 2 - kartOffX - kartSz + 12, kartY + kartSz - 44, kartSz - 24, 24}, ui::rgba(0, 0, 0, 120), 12);
                LoftRenderer::drawScaledSubImage(canvas, k2, {0, 0, k2.w, k2.h},
                                                 {box.x + box.w / 2 - kartOffX - kartSz, kartY, kartSz, kartSz}, 255);
            }
        }

        // 3. 3D Podium Pedestals: #2 Silver (Left), #1 Gold (Center Tallest), #3 Bronze (Right)
        const int stageCx = box.x + box.w / 2;
        const int pedBaseY = dualScreen_ ? (floorY + 168) : (floorY + 72);
        struct PedestalSpec {
            int rankIdx; // 0=1st, 1=2nd, 2=3rd
            int cx;
            int w;
            int h;
            ui::Color topCol;
            ui::Color frontCol;
            const char* numTxt;
        };
        const auto pedestalRankTxt = [](int rank) -> const char* {
            if (ui::language() == ui::Language::English) {
                if (rank == 1) return "1st";
                if (rank == 2) return "2nd";
                return "3rd";
            }
            if (rank == 1) return "1º";
            if (rank == 2) return "2º";
            return "3º";
        };
        const int sideOff = dualScreen_ ? 226 : 178;
        const std::array<PedestalSpec, 3> peds = {{
            {1, stageCx - sideOff, dualScreen_ ? 214 : 168, dualScreen_ ? 172 : 124, ui::rgba(226, 232, 240), ui::rgba(100, 116, 139), pedestalRankTxt(2)},
            {0, stageCx,           dualScreen_ ? 242 : 190, dualScreen_ ? 240 : 174, kGold,                   ui::rgba(180, 120, 14),  pedestalRankTxt(1)},
            {2, stageCx + sideOff, dualScreen_ ? 214 : 168, dualScreen_ ? 124 :  88, ui::rgba(245, 158, 11),  ui::rgba(124, 58, 18),   pedestalRankTxt(3)}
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
            const int numPx = dualScreen_ ? 48 : 38;
            const int nw = fonts.bold.measure(ped.numTxt, numPx);
            fonts.bold.draw(canvas, ped.numTxt, ped.cx - nw / 2, py + ped.h / 2 - numPx / 2, numPx, kTextPrimary);

            // Animated CELEBRATING Winner Chibi standing on top of this pedestal!
            if (ped.rankIdx < static_cast<int>(byRank.size())) {
                const int racerId = byRank[static_cast<size_t>(ped.rankIdx)];
                const KartState& rk = engine_.kart(racerId);
                const ui::Image& av = cachedStandingAvatars_[static_cast<size_t>(racerId)];
                const float jumpFreq = (ped.rankIdx == 0) ? 5.6f : 4.6f;
                const float jumpAmp = (ped.rankIdx == 0) ? (dualScreen_ ? 30.0f : 24.0f) : (dualScreen_ ? 20.0f : 15.0f);
                const int jumpY = static_cast<int>(std::lround(std::fabs(std::sin(animT * jumpFreq + static_cast<float>(ped.rankIdx) * 1.1f)) * jumpAmp));
                const int avSz = dualScreen_ ? 196 : 148;
                // Ground shadow on pedestal deck
                const int shW = std::max(30, (dualScreen_ ? 84 : 62) - jumpY / 2);
                canvas.fillRect({ped.cx - shW / 2, py - 8, shW, 10}, ui::rgba(0, 0, 0, 95), 5);
                if (av.w > 0 && av.h > 0) {
                    LoftRenderer::drawScaledSubImage(canvas, av, {0, 0, av.w, av.h},
                                                     {ped.cx - avSz / 2, py - avSz + 22 - jumpY, avSz, avSz}, 255);
                }
                // Celebratory sparkle stars above the winners!
                for (int sp = 0; sp < 2; ++sp) {
                    const float sx = static_cast<float>(ped.cx + (sp == 0 ? -54 : +54));
                    const float sy = static_cast<float>(py - avSz + 30 - jumpY) + std::sin(animT * 6.0f + static_cast<float>(sp * 2 + ped.rankIdx)) * 8.0f;
                    canvas.fillCircle(sx, sy, 5.0f, (ped.rankIdx == 0) ? kGold : kCyanNeon);
                }
                // Nameplate above winner
                const std::string tag = rk.name + (rk.isPlayer ? loftText(" (Voce)") : "");
                const int tagPx = dualScreen_ ? 18 : 14;
                const int tw = fonts.semibold.measure(tag, tagPx) + 22;
                ui::Rect pill{ped.cx - tw / 2, py - avSz - 12, tw, dualScreen_ ? 30 : 24};
                canvas.fillRect(pill, rk.isPlayer ? ui::rgba(250, 204, 21, 52) : ui::rgba(10, 15, 25, 205), 14);
                canvas.strokeRect(pill, rk.isPlayer ? kGold : kBorderMuted, 1, 14);
                fonts.semibold.draw(canvas, tag, pill.x + 11, fonts.semibold.centeredY(pill.y, pill.h, tagPx), tagPx, kTextPrimary);
            }
        }

        // Gleaming Gold Trophy Cup resting proudly at the front of the #1 Pedestal!
        drawTrophyCup(canvas, stageCx, pedBaseY - 12, dualScreen_ ? 3 : 2);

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

            const std::string sadTag = player.name + " (" +
                (ui::language() == ui::Language::PortugueseBR
                     ? (std::to_string(playerDisplayRank) + "º")
                     : ("#" + std::to_string(playerDisplayRank))) + ")";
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
        const std::string rank = ui::language() == ui::Language::PortugueseBR
            ? std::to_string(playerDisplayRank) + "º lugar"
            : "#" + std::to_string(playerDisplayRank);
        if (showFinalCup) {
            if (playerWon) headline = loftText("CAMPEAO DA COPA PSBOX!");
            else if (playerOnPodium) headline = std::string(loftText("PODIO DA COPA — ")) + rank + "!";
            else headline = std::string(loftText("Copa Finalizada — ")) + rank;
            const int prize = onlineRewards_ ? (resumedCupOffline_ ? 0 : verifiedReward_) : engine_.championshipGold();
            if (prize > 0) headline += " (+" + std::to_string(prize) + " PSBox Gold)";
            subline = std::string(loftText("Classificacao Geral Final das 4 Corridas • Total: ")) + std::to_string(player.cupPoints) + " pts";
            if (rewardPending_) subline += std::string("  •  ") + loftText("Verificando Gold...");
            else if (onlineRewards_ && resumedCupOffline_) subline += std::string("  •  ") + loftText("Offline (janela 2h expirada)");
        } else {
            if (playerWon) headline = loftText("VITORIA! 1o Lugar!");
            else if (playerOnPodium) headline = std::string(loftText("PODIO! ")) + rank + "!";
            else headline = std::string(loftText("Nao foi dessa vez... ")) + rank;
            subline = std::string(loftText(engine_.track().name.c_str())) + " (" + loftCountText("%1 volta", "%1 voltas", engine_.totalLaps()) + ")" +
                      (engine_.isCupMode() ? (std::string(loftText("  •  Copa ")) + std::to_string(engine_.cupRaceIndex() + 1) + "/4  •  +" +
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

        // 7. Compact Standings Strip + Interactive Action Buttons at Bottom (moved to bottom screen in DS mode!)
        if (!dualScreen_) {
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
                                               : (rk.finished ? formatClock(rk.finishTimeSec) : loftText("Em pista"));
                const int pw = fonts.regular.measure(ptsTxt, 12);
                fonts.regular.draw(canvas, ptsTxt, cell.x + cell.w - pw - 8,
                                   fonts.regular.centeredY(cell.y, cell.h, 12), 12, kTextDim);
            }

            const int btnY = box.y + box.h - 86;
            const int btnGap = 18;
            const int btnW = (barW - btnGap) / 2;
            std::string btn0 = loftText("Nova Corrida");
            if (engine_.isCupMode()) {
                if (!engine_.isCupComplete()) {
                    btn0 = std::string(loftText("Próxima Corrida")) + " (" + std::to_string(engine_.cupRaceIndex() + 2) + "/4)";
                } else {
                    btn0 = loftText("Novo Campeonato");
                }
            }
            const std::array<std::string, 2> btnLabels = {{
                btn0,
                loftText("Menu Inicial")
            }};
            for (int i = 0; i < 2; ++i) {
                ui::Rect btn{barX + i * (btnW + btnGap), btnY, btnW, 54};
                const bool sel = (podiumFocusBtn_ == i);
                const ui::Color accent = (i == 0) ? kEmerald : kGold;
                canvas.fillRect(btn, sel ? ui::withAlpha(accent, 64) : ui::rgba(15, 23, 42, 230), 12);
                canvas.strokeRect(btn, sel ? accent : kBorderMuted, sel ? 2 : 1, 12);
                const int tw = fonts.bold.measure(btnLabels[static_cast<size_t>(i)], 17);
                fonts.bold.draw(canvas, btnLabels[static_cast<size_t>(i)], btn.x + (btn.w - tw) / 2,
                                fonts.bold.centeredY(btn.y, btn.h, 17), 17, kTextPrimary);
            }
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

    fonts.bold.draw(canvas, loftText("Garagem PSBox Kart — Personalizacao"), modal.x + 28, modal.y + 22, 24, kTextPrimary);
    fonts.regular.draw(canvas, loftText("Escolha 1 ou 2 canais de cor e combine o uniforme do seu piloto"),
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

    const ui::Image& prevImg = menuGarageDirs_[static_cast<size_t>(garagePreviewDir_ & 7)];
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
    const std::string rotLTxt = ui::formatPromptText(loftText("< Girar [L1]"));
    const int rlW = fonts.semibold.measure(rotLTxt, 13);
    fonts.semibold.draw(canvas, rotLTxt, rotL.x + (rotL.w - rlW) / 2,
                        fonts.semibold.centeredY(rotL.y, rotL.h, 13), 13, kTextSecondary);
    canvas.fillRect(rotR, ui::rgba(255, 255, 255, 18), 10);
    canvas.strokeRect(rotR, kBorderMuted, 1, 10);
    const std::string rotRTxt = ui::formatPromptText(loftText("Girar [R1] >"));
    const int rrW = fonts.semibold.measure(rotRTxt, 13);
    fonts.semibold.draw(canvas, rotRTxt, rotR.x + (rotR.w - rrW) / 2,
                        fonts.semibold.centeredY(rotR.y, rotR.h, 13), 13, kTextSecondary);

    const std::string closeHint = ui::formatPromptText(loftText("[O] Voltar"));
    const int closeW = fonts.semibold.measure(closeHint, 14);
    fonts.semibold.draw(canvas, closeHint, leftPaneX + (leftPaneW - closeW) / 2,
                        fonts.semibold.centeredY(modal.y + 474, 50, 14), 14, kTextDim);

    const int rx = modal.x + 344;
    const int rw = modal.w - 372;

    ui::Rect modeBtn{rx, modal.y + 92, rw, 44};
    const bool f0 = (garageFocusRow_ == 0);
    canvas.fillRect(modeBtn, f0 ? ui::rgba(56, 189, 248, 42) : ui::rgba(255, 255, 255, 14), 10);
    canvas.strokeRect(modeBtn, f0 ? kCyanNeon : kBorderMuted, f0 ? 2 : 1, 10);
    const char* modeLbl = playerKartStyle_.twoChannel ? loftText("Pintura:  2 Canais (Carroceria + Faixa)")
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
    const std::string okTxt = ui::formatPromptText(loftText("Aplicar e Voltar [X]"));
    const int okW = fonts.bold.measure(okTxt, 17);
    fonts.bold.draw(canvas, okTxt, doneBtn.x + (doneBtn.w - okW) / 2,
                    fonts.bold.centeredY(doneBtn.y, doneBtn.h, 17), 17, kTextPrimary);
}

void KartUi::render(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const {
    if (!started_) return;

    const int cw = canvas.width();
    const int ch = canvas.height();
    const ui::Rect box = kartViewportRect(cw, ch, compact43_);

    if (box.x != 0 || box.y != 0 || box.w != cw || box.h != ch) {
        canvas.fillRect({0, 0, cw, ch}, kScrim);
        canvas.fillRect({box.x + 4, box.y + 8, box.w, box.h}, ui::rgba(0, 0, 0, 150), 16);
    }

    if (screen_ == KartScreen::MainMenu) {
        renderMainMenu(canvas, fonts, box, nowSeconds);
        if (playerKartStyle_.retroShader && !garageOpen_ && !localVersusEmptyModalOpen_) applyRetroCrtShader(canvas, box);
        if (garageOpen_ && !dualScreen_) renderGarageModal(canvas, fonts, box);
        if (localVersusEmptyModalOpen_) renderLocalVersusEmptyModal(canvas, fonts, box, nowSeconds);
        return;
    }

    if (screen_ == KartScreen::RoomLobby) {
        renderRoomLobby(canvas, fonts, box, nowSeconds);
        return;
    }

    if (screen_ == KartScreen::OnlineLobby) {
        renderOnlineLobby(canvas, fonts, box, nowSeconds);
        return;
    }

    if (screen_ == KartScreen::RaceStandings || (engine_.isFinished() && screen_ != KartScreen::Podium)) {
        if (dualScreen_) {
            // Dual-screen DS: bottom screen shows the full Race Results & buttons; keep the top screen clean
            // with only the live Mode-7 scenic track flyover vista.
            const float flyT = std::fmod(nowSeconds * 0.025f, 1.0f);
            float cx = 0.0f, cy = 0.0f, ch = 0.0f;
            engine_.track().worldPosAt(flyT, 0.0f, cx, cy, ch);
            renderMode7Background(canvas, box, cx, cy, ch, kCamHeight + 16.0f, kFocalLen, nowSeconds);
        } else {
            renderRaceStandingsScene(canvas, fonts, box, nowSeconds);
        }
        if (playerKartStyle_.retroShader) applyRetroCrtShader(canvas, box);
        return;
    }

    if (screen_ == KartScreen::Podium) {
        renderPodiumScene(canvas, fonts, box, nowSeconds);
        if (playerKartStyle_.retroShader) applyRetroCrtShader(canvas, box);
        return;
    }

    const bool showTouchControls = touchControlsActive();
    // Active Full-Screen Mode-7 Viewport (Track Intro Flyover -> Smooth Lock-In -> Race!)
    const int activeCamIdx = std::clamp(viewerSeat_ >= 0 ? viewerSeat_ : spectateTarget_,
                                        0, std::max(0, engine_.numRacers() - 1));
    const KartState& player = engine_.kart(activeCamIdx);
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
        float flyHeading = KartEngine::wrapAnglePi(fh + std::sin(flyFrac * kPi) * 0.22f);
        if (engine_.track().id == TrackId::ValeDoPorDoSol) {
            const float lookAtPyramid = 1.0f - std::clamp((flyFrac - 0.5f) * 2.0f, 0.0f, 1.0f);
            flyHeading += KartEngine::wrapAnglePi(std::atan2(-fy, -fx) - flyHeading) * lookAtPyramid;
        }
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
    if (viewerSeat_ == -1) {
        const std::string specBanner = std::string(loftText("ESPECTADOR  •  Seguindo: ")) + player.name +
                                       " (#" + std::to_string(player.place) + ")  •  [L1/R1] Trocar  •  [O] Sair";
        const int bw = std::min(box.w - 40, fonts.bold.measure(specBanner, 18) + 36);
        ui::Rect sb{box.x + (box.w - bw) / 2, box.y + 18, bw, 44};
        canvas.fillRect(sb, ui::rgba(10, 15, 28, 224), 22);
        canvas.strokeRect(sb, kCyanNeon, 2, 22);
        fonts.bold.drawTruncated(canvas, specBanner, sb.x + 18, fonts.bold.centeredY(sb.y, sb.h, 18), 18, bw - 36, kTextPrimary);
    }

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
                    const bool blink = ui::reduceMotion() ? true : ((static_cast<int>(nowSeconds * 12.0f) & 1) == 0);
                    ui::Rect warn{wx - 58, wy - 14, 116, 28};
                    canvas.fillRect(warn, blink ? ui::rgba(239, 68, 68, 225) : ui::rgba(249, 115, 22, 225), 14);
                    canvas.strokeRect(warn, kTextPrimary, 2, 14);
                    const int tw = fonts.bold.measure(loftText("! CASCO !"), 13);
                    fonts.bold.draw(canvas, loftText("! CASCO !"), warn.x + (warn.w - tw) / 2,
                                    fonts.bold.centeredY(warn.y, warn.h, 13), 13, kTextPrimary);
                }
            }
        }
    }

    // Shared racing HUD chassis, with a palette for each circuit.
    struct HudPalette { ui::Color trim, light, panel, label; };
    const auto rgba = ui::rgba;
    const auto& pixel = kartPixelFont(fonts.bold);
    const auto colors = [&]() -> HudPalette {
        switch (engine_.trackId()) {
            case TrackId::PraiaDoSol: return {rgba(50,110,112,255), rgba(158,243,214,255), rgba(24,55,59,255), rgba(209,236,224,255)};
            case TrackId::CircuitoNeon: return {rgba(118,84,198,255), rgba(143,249,255,255), rgba(37,29,71,255), rgba(210,201,247,255)};
            case TrackId::ValeDoPorDoSol: return {rgba(151,84,54,255), rgba(255,203,139,255), rgba(65,35,39,255), rgba(245,215,192,255)};
            default: return {rgba(50,89,143,255), rgba(141,220,255,255), rgba(22,40,65,255), rgba(198,224,246,255)};
        }
    }();
    constexpr auto ink = ui::rgba(11,20,32);
    constexpr auto digits = ui::rgba(255,249,233);
    const float hudScale = std::clamp(static_cast<float>(box.h) / 720.0f, 0.55f, 1.5f);
    const auto u = [hudScale](int value) { return static_cast<int>(std::lround(value * hudScale)); };
    auto angled = [&](ui::Rect rect, int cut, ui::Color color) {
        canvas.fillRect({rect.x, rect.y + cut, rect.w, rect.h - 2 * cut}, color);
        for (int row = 0; row < cut; ++row) {
            const int inset = cut - row;
            canvas.fillRect({rect.x + inset, rect.y + row, rect.w - 2 * inset, 1}, color);
            canvas.fillRect({rect.x + inset, rect.y + rect.h - 1 - row, rect.w - 2 * inset, 1}, color);
        }
    };
    auto frame = [&](ui::Rect rect, bool lit = true) {
        const int cut = u(9);
        angled({rect.x + u(3), rect.y + u(5), rect.w, rect.h}, cut, ui::rgba(4,10,22,130));
        angled(rect, cut, ink);
        const int a = u(3), b = u(6);
        angled({rect.x+a, rect.y+a, rect.w-2*a, rect.h-2*a}, cut-a, colors.trim);
        angled({rect.x+b, rect.y+b, rect.w-2*b, rect.h-2*b}, cut-b, colors.panel);
        canvas.fillRect({rect.x+u(14), rect.y+u(7), rect.w-u(28), u(2)}, lit ? colors.light : colors.trim);
    };
    auto label = [&](const ui::Font& font, std::string_view text, ui::Rect slot, int size,
                     ui::Color color, int align = 0) {
        const int px = u(size);
        const int width = font.measure(text, px);
        const int x = slot.x + (align < 0 ? 0 : align > 0 ? slot.w - width : (slot.w - width) / 2);
        font.draw(canvas, text, x, font.centeredY(slot.y, slot.h, px), px, color);
    };

    if (engine_.isIntro()) {
        const int width = std::min(box.w - u(56), u(490));
        const ui::Rect card{box.x + (box.w - width) / 2, box.y + box.h - u(152), width, u(121)};
        frame(card);
        const std::string heading = engine_.isCupMode()
            ? std::string(loftText("COPA PSBOX")) + "  •  " + std::to_string(engine_.cupRaceIndex() + 1) + "/4"
            : loftText("PRÓXIMA CORRIDA");
        label(pixel, heading, {card.x, card.y + u(12), card.w, u(21)}, 14, colors.light);
        const auto& name = engine_.track().name;
        label(fonts.bold, loftText(name.c_str()), {card.x, card.y + u(33), card.w, u(40)}, 30, digits);
        const std::string skip = showTouchControls ? loftText("Pular apresentação")
            : ui::formatPromptText(loftText("[X] Pular apresentação"));
        label(fonts.semibold, skip, {card.x, card.y + u(76), card.w, u(25)}, 14, colors.label);
        const ui::Rect progress{card.x + u(16), card.y + u(105), card.w - u(32), u(3)};
        canvas.fillRect(progress, ink);
        canvas.fillRect({progress.x, progress.y, static_cast<int>(progress.w * engine_.introProgress()), progress.h},
                        colors.light);
    } else {
        // In dual-screen mode, Position/Lap and Item panels move to the bottom screen so top screen is pure racing!
        if (!dualScreen_) {
            const ui::Rect rank{box.x+u(28), box.y+u(25), u(170), u(131)};
            frame(rank);
            for (int x = 0; x < 4; ++x) {
                for (int y = 0; y < 2; ++y) {
                    if ((x+y)%2 == 0)
                        canvas.fillRect({rank.x+u(15+x*4),rank.y+u(16+y*4),u(4),u(4)}, colors.light);
                }
            }
            label(fonts.bold, loftText("POSIÇÃO"), {rank.x+u(37), rank.y+u(10), u(119), u(20)}, 14, colors.light, -1);
            label(fonts.bold, std::to_string(player.place), {rank.x+u(15),rank.y+u(30),u(40),u(59)}, 48, digits, -1);
            label(fonts.bold, "/ " + std::to_string(engine_.numRacers()),
                  {rank.x+u(58),rank.y+u(30),u(95),u(59)}, 18, colors.label, -1);
            canvas.fillRect({rank.x+u(12),rank.y+u(91),rank.w-u(24),u(2)}, colors.trim);
            const int lap = std::min(engine_.totalLaps(), player.completedLaps + 1);
            const auto lapRow = ui::Rect{rank.x+u(15), rank.y+u(94), rank.w-u(30), u(29)};
            label(pixel,loftText("VOLTA"),lapRow,13,colors.label,-1);
            label(fonts.bold,std::to_string(lap)+" / "+std::to_string(engine_.totalLaps()),lapRow,20,digits,1);
            const ui::Rect item{box.x+(box.w-u(124))/2,box.y+u(25),u(124),u(106)};
            const bool hasItem = player.heldItem != KartItem::None;
            frame(item, hasItem);
            label(pixel,loftText("ITEM"),{item.x,item.y+u(9),item.w,u(19)},13,hasItem ? colors.light : colors.label);
            const ui::Rect well{item.x+u(13),item.y+u(32),item.w-u(26),u(61)};
            canvas.fillRect(well,ink);
            canvas.fillRect({well.x+u(4),well.y+u(3),well.w-u(8),u(1)},colors.trim);
            KartItem shown = player.heldItem;
            if (hasItem && rouletteTimer_ > 0.0f) {
                constexpr std::array spin{KartItem::Banana,KartItem::ForwardShell,KartItem::NitroBoost,KartItem::Shield};
                const float spinRate = ui::reduceMotion() ? 2.0f : 18.0f;
                shown = spin[static_cast<size_t>(static_cast<int>(rouletteTimer_*spinRate)&3)];
            }
            const int cx = well.x+well.w/2, cy = well.y+well.h/2;
            switch (shown) {
                case KartItem::Banana: drawItemSpriteCentered(canvas,"kart_item_banana",cx,cy,u(48),kGold); break;
                case KartItem::ForwardShell: drawItemSpriteCentered(canvas,"kart_item_shell",cx,cy,u(48),kEmerald); break;
                case KartItem::NitroBoost: drawNitroIcon(canvas,cx,cy,u(46)); break;
                case KartItem::Shield: drawShieldIcon(canvas,cx,cy,u(46)); break;
                default: label(fonts.semibold,"—",well,20,colors.trim); break;
            }
        }

        // The minimap shares the chassis and palette of the other race panels (moved to bottom screen in DS mode).
        if (!dualScreen_) {
            const auto& track = engine_.track();
            const ui::Rect mapCard{box.x+box.w-u(208),box.y+u(25),u(180),u(190)};
            frame(mapCard);
            const ui::Rect clock{mapCard.x,mapCard.y+mapCard.h+u(8),mapCard.w,u(36)};
            frame(clock);
            const ui::Rect clockReadout{clock.x+u(9),clock.y+u(9),clock.w-u(18),clock.h-u(15)};
            label(fonts.bold,formatClock(engine_.raceElapsedSec()),clockReadout,16,digits);
            label(fonts.bold, loftText(track.name.c_str()), {mapCard.x+u(9),mapCard.y+u(10),mapCard.w-u(18),u(24)},
                  12, colors.light);
            const ui::Rect mapWell{mapCard.x+u(12),mapCard.y+u(36),mapCard.w-u(24),mapCard.h-u(48)};
            angled(mapWell,u(4),ink);
            canvas.fillRect({mapWell.x+u(7),mapWell.y+u(2),mapWell.w-u(14),u(1)},colors.trim);

            const float mcx = mapWell.x + mapWell.w * 0.5f;
            const float mcy = mapWell.y + mapWell.h * 0.5f;
            float extent = 600.0f;
            for (const auto& point : track.spine) {
                extent = std::max(extent, std::max(std::fabs(point.x),std::fabs(point.y)));
            }
            const float mapScale = (std::min(mapWell.w,mapWell.h)*0.5f-u(11)) / (extent + 100.0f);
            auto pointAt = [&](float t) {
                const auto sample = track.sampleAtNormT(t);
                return Vec2{mcx+sample.x*mapScale,mcy+sample.y*mapScale};
            };
            auto drawRoute = [&](float start, float end, ui::Color color) {
                const int steps = std::max(1, static_cast<int>(std::ceil((end-start)*108.0f)));
                auto previous = pointAt(start);
                for (int i = 1; i <= steps; ++i) {
                    const auto next = pointAt(start+(end-start)*static_cast<float>(i)/steps);
                    canvas.line(previous.x,previous.y,next.x,next.y,static_cast<float>(u(5)),colors.trim);
                    canvas.line(previous.x,previous.y,next.x,next.y,static_cast<float>(u(2)),color);
                    previous = next;
                }
            };
            constexpr auto tunnelColor = ui::rgba(84,231,255);
            float start = 0.0f;
            for (const auto& tunnel : track.tunnels) {
                drawRoute(start,tunnel.entryT,colors.label);
                drawRoute(tunnel.entryT,tunnel.exitT,tunnelColor);
                start = tunnel.landingT;
            }
            drawRoute(start,1.0f,colors.label);

            if (track.id == TrackId::ValeDoPorDoSol) {
                const int half = std::max(u(4),static_cast<int>(190.0f*mapScale));
                const int x = static_cast<int>(mcx), y = static_cast<int>(mcy);
                canvas.fillRect({x-half,y-half,half*2,half*2},colors.trim);
                canvas.line(x-half,y-half,x+half,y+half,u(1),colors.light);
                canvas.line(x-half,y+half,x+half,y-half,u(1),colors.label);
            }
            auto gate = [&](float t, ui::Color color) {
                const auto p = pointAt(t);
                const auto sample = track.sampleAtNormT(t);
                const float dx = sample.nx * u(5), dy = sample.ny * u(5);
                canvas.line(p.x-dx,p.y-dy,p.x+dx,p.y+dy,u(2),color);
            };
            gate(0.0f,digits);
            for (const auto& tunnel : track.tunnels) gate(tunnel.entryT,tunnelColor);
            for (const auto& ramp : track.ramps) {
                const auto p = pointAt(ramp.lipT);
                const auto ahead = track.sampleAtNormT(ramp.lipT);
                const float x = p.x+ahead.tx*u(3), y = p.y+ahead.ty*u(3);
                canvas.line(x,y,p.x+ahead.nx*u(4)-ahead.tx*u(2),p.y+ahead.ny*u(4)-ahead.ty*u(2),u(2),kGold);
                canvas.line(x,y,p.x-ahead.nx*u(4)-ahead.tx*u(2),p.y-ahead.ny*u(4)-ahead.ty*u(2),u(2),kGold);
            }
            for (const auto& banana : engine_.bananas()) {
                canvas.fillCircle(mcx+banana.x*mapScale,mcy+banana.y*mapScale,u(2),kGold);
            }
            for (const auto& shell : engine_.shells()) {
                canvas.fillCircle(mcx+shell.x*mapScale,mcy+shell.y*mapScale,u(2),kEmerald);
            }
            for (int i = engine_.numRacers() - 1; i >= 0; --i) {
                const auto& kart = engine_.kart(i);
                const float x = mcx+kart.x*mapScale, y = mcy+kart.y*mapScale;
                if (kart.isPlayer) {
                    canvas.fillCircle(x,y,u(6),digits);
                    canvas.fillCircle(x,y,u(4),kart.kartColor);
                    canvas.line(x,y,x+std::cos(kart.heading)*u(8),y+std::sin(kart.heading)*u(8),u(2),digits);
                } else {
                    canvas.fillCircle(x,y,u(3),kart.kartColor);
                }
            }
        }

        // Speed and six turbo LEDs (moved to bottom screen in DS mode).
        if (!dualScreen_) {
            const int speedY = showTouchControls ? box.y + box.h * 39 / 100 : box.y + box.h - u(140);
            const ui::Rect speed{box.x+box.w-u(262), speedY, u(228), u(113)};
            frame(speed);
            const bool nitro = player.nitroTimer > 0.0f;
            const bool boost = nitro || player.boostTimer > 0.0f;
            const char* mode = nitro ? "NITRO" : boost ? "TURBO" : player.shieldActive ? loftText("ESCUDO")
                             : player.speed < -1.0f ? loftText("RÉ") : player.offRoad ? loftText("FORA") : "TURBO";
            const auto active = nitro ? kGold : colors.light;
            const int lit = boost ? 6 : player.drifting ? (player.driftChargeSec >= 2.05f ? 6
                        : player.driftChargeSec >= 1.25f ? 4 : player.driftChargeSec >= 0.55f ? 2 : 0) : 0;
            label(pixel,mode,{speed.x+u(16),speed.y+u(8),u(69),u(21)},13,active,-1);
            for (int led = 0; led < 6; ++led) {
                const int x = speed.x+u(92+20*led);
                const int h = u(13);
                for (int y = 0; y < h; ++y) {
                    const int skew = (h-y)*u(4)/h;
                    canvas.fillRect({x+skew,speed.y+u(13)+y,u(13),1},
                                    led >= lit ? ink : y==0 ? digits : active);
                }
            }
            canvas.fillRect({speed.x+u(14),speed.y+u(35),speed.w-u(28),u(2)},colors.trim);
            const ui::Rect reading{speed.x+u(16),speed.y+u(38),speed.w-u(32),u(68)};
            const auto kmh = std::to_string(static_cast<int>(std::lround(std::fabs(player.speed)*0.65f)));
            label(fonts.bold,kmh,reading,51,digits,-1);
            label(pixel,loftText("KM/H"),reading,14,colors.label,1);
        }

        if (engine_.isCountdown() || goBannerTimer_ > 0.0f) {
            const bool counting = engine_.isCountdown();
            const int number = counting ? engine_.countdownNumber() : 0;
            const bool rocket = !counting && player.boostTimer > 0.0f;
            const ui::Rect badge{box.x + (box.w - u(176)) / 2, box.y + u(146), u(176), u(109)};
            frame(badge);
            const std::string text = counting ? std::to_string(number) : "GO!";
            label(fonts.bold, text, {badge.x, badge.y + u(10), badge.w, u(69)}, 50, digits);
            if (rocket) {
                label(pixel, loftText("LARGADA TURBO"), {badge.x, badge.y + u(77), badge.w, u(17)}, 13, colors.light);
            } else {
                for (int i = 0; i < 3; ++i) {
                    const int x = badge.x + badge.w / 2 + u((i - 1) * 29 - 10);
                    const auto color = counting ? (i < 4 - number ? colors.light : colors.trim) : kEmerald;
                    angled({x, badge.y + u(83), u(20), u(7)}, u(2), color);
                }
            }
        }

        if (engine_.isRacing() && goBannerTimer_ <= 0.0f && player.shieldBreakFlash > 0.0f) {
            ui::Rect ok{box.x + box.w / 2 - 135, box.y + 162, 270, 42};
            canvas.fillRect(ok, ui::rgba(16, 185, 129, 218), 21);
            const int ww = fonts.bold.measure(loftText("ESCUDO PROTEGEU!"), 17);
            fonts.bold.draw(canvas, loftText("ESCUDO PROTEGEU!"), ok.x + (ok.w - ww) / 2,
                            fonts.bold.centeredY(ok.y, ok.h, 17), 17, ui::rgba(15, 23, 42));
        } else if (engine_.isRacing() && goBannerTimer_ <= 0.0f && player.spinTimer > 0.0f) {
            ui::Rect warn{box.x + box.w / 2 - 110, box.y + 162, 220, 42};
            canvas.fillRect(warn, ui::rgba(239, 68, 68, 215), 21);
            const int ww = fonts.bold.measure(loftText("RODOU!"), 18);
            fonts.bold.draw(canvas, loftText("RODOU!"), warn.x + (warn.w - ww) / 2,
                            fonts.bold.centeredY(warn.y, warn.h, 18), 18, kTextPrimary);
        } else if (engine_.isRacing() && goBannerTimer_ <= 0.0f && player.wrongWay) {
            ui::Rect warn{box.x + box.w / 2 - 120, box.y + 162, 240, 42};
            canvas.fillRect(warn, ui::rgba(239, 68, 68, 220), 21);
            const int ww = fonts.bold.measure(loftText("CONTRA-MAO!"), 18);
            fonts.bold.draw(canvas, loftText("CONTRA-MAO!"), warn.x + (warn.w - ww) / 2,
                            fonts.bold.centeredY(warn.y, warn.h, 18), 18, kTextPrimary);
        }
    }

    // Optional Retro CRT Scanline + Phosphor Vignette Shader (applied cleanly before Pause/Garage modals!)
    if (playerKartStyle_.retroShader) {
        applyRetroCrtShader(canvas, box);
    }

    if (player.gapRecoverySec > 0.0f) {
        const float fade = 1.0f - std::fabs(1.0f - player.gapRecoverySec / KartState::kGapFadeSec);
        canvas.fillRect(box, ui::rgba(0, 0, 0, static_cast<uint8_t>(255.0f * std::clamp(fade, 0.0f, 1.0f))));
    }

    if (showTouchControls) {
        const std::array<const char*, TouchControlCount> labels{{
            "<", ">", loftText("FREAR"), loftText("ITEM"),
            loftText("DERRAPAR"), loftText(engine_.isIntro() ? "Pular" : "ACELERAR"), "II"
        }};
        for (size_t i = 0; i < labels.size(); ++i) {
            const auto rect = touchControlRect(static_cast<TouchControl>(i), box);
            const bool pressed = touchFingers_[i].has_value();
            canvas.fillRect(rect, pressed ? ui::rgba(31, 91, 119, 230) : ui::rgba(15, 23, 42, 179), 20);
            canvas.strokeRect(rect, pressed ? kCyanNeon : ui::rgba(226, 232, 240, 188), 2, 20);
            int size = i <= Right || i == Pause ? 40 : 24;
            while (size > 13 && fonts.bold.measure(labels[i], size) > rect.w - 16) --size;
            const int width = fonts.bold.measure(labels[i], size);
            fonts.bold.draw(canvas, labels[i], rect.x + (rect.w - width) / 2,
                            fonts.bold.centeredY(rect.y, rect.h, size), size, kTextPrimary);
        }
    }

    // 6. Pause Modal (includes live Retro CRT Shader ON/OFF toggle!)
    if (paused_) {
        canvas.fillRect(box, kScrim);
        const ui::Rect modal = pauseModalRect(box);
        canvas.fillRect(modal, ui::rgba(15, 23, 42, 246), 18);
        canvas.strokeRect(modal, kPinkNeon, 2, 18);
        fonts.bold.draw(canvas, loftText("PSBox Kart — Pausado"), modal.x + 28, modal.y + 24, 24, kTextPrimary);

        const std::string crtItem = playerKartStyle_.retroShader
                                        ? loftText("Shader Retro CRT:  LIGADO")
                                        : loftText("Shader Retro CRT:  DESLIGADO");
        const std::array<std::string, 5> kPauseItems = {{
            loftText("Continuar Corrida"),
            crtItem,
            engine_.isCupMode() ? loftText("Reiniciar Copa") : loftText("Reiniciar Corrida"),
            loftText("Menu Inicial do Kart"),
            loftText("Voltar ao Loft")
        }};
        for (int i = 0; i < 5; ++i) {
            ui::Rect row{modal.x + 28, modal.y + 82 + i * 74, modal.w - 56, 58};
            const bool sel = (pauseFocusBtn_ == i);
            const ui::Color hiCol = (i == 1) ? kCyanNeon : kPinkNeon;
            canvas.fillRect(row, sel ? ui::withAlpha(hiCol, 52) : ui::rgba(255, 255, 255, 16), 12);
            canvas.strokeRect(row, sel ? hiCol : kBorderMuted, sel ? 2 : 1, 12);
            fonts.semibold.draw(canvas, kPauseItems[static_cast<size_t>(i)], row.x + 20,
                                fonts.semibold.centeredY(row.y, row.h, 18), 18,
                                sel ? kTextPrimary : kTextSecondary);
        }
    }

}

void KartUi::renderSecondary(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const {
    if (!started_) return;
    const int cw = canvas.width();
    const int ch = canvas.height();

    canvas.gradientV({0, 0, cw, ch}, ui::rgba(14, 21, 38), ui::rgba(7, 10, 18));

    // ONLY on Kart MainMenu when Garage is open: show the real Garage controls on the bottom screen!
    if (screen_ == KartScreen::MainMenu && garageOpen_) {
        renderGarageModal(canvas, fonts, {0, 0, cw, ch});
        return;
    }

    // MainMenu (without Garage): Rich Arcade Showcase with Live Rotating Player Kart + 4 Visual Circuit Splines!
    if (screen_ == KartScreen::MainMenu) {
        const auto rgba = ui::rgba;
        const auto& pixel = kartPixelFont(fonts.bold);
        constexpr auto ink = ui::rgba(11, 20, 32);
        constexpr auto digits = ui::rgba(255, 249, 233);
        const ui::Color trim = rgba(50, 89, 143, 255);
        const ui::Color light = rgba(141, 220, 255, 255);
        const ui::Color panel = rgba(22, 40, 65, 255);
        const ui::Color labelCol = rgba(198, 224, 246, 255);

        auto angled = [&](ui::Rect rect, int cut, ui::Color color) {
            canvas.fillRect({rect.x, rect.y + cut, rect.w, rect.h - 2 * cut}, color);
            for (int row = 0; row < cut; ++row) {
                const int inset = cut - row;
                canvas.fillRect({rect.x + inset, rect.y + row, rect.w - 2 * inset, 1}, color);
                canvas.fillRect({rect.x + inset, rect.y + rect.h - 1 - row, rect.w - 2 * inset, 1}, color);
            }
        };
        auto frame = [&](ui::Rect rect, ui::Color tCol, ui::Color lCol, ui::Color pCol) {
            constexpr int cut = 12;
            angled({rect.x + 4, rect.y + 6, rect.w, rect.h}, cut, ui::rgba(4, 10, 22, 145));
            angled(rect, cut, ink);
            constexpr int a = 4, b = 8;
            angled({rect.x + a, rect.y + a, rect.w - 2 * a, rect.h - 2 * a}, cut - a, tCol);
            angled({rect.x + b, rect.y + b, rect.w - 2 * b, rect.h - 2 * b}, cut - b, pCol);
            canvas.fillRect({rect.x + 18, rect.y + 9, rect.w - 36, 3}, lCol);
        };

        canvas.fillRect({0, 0, cw, ch}, ui::rgba(8, 14, 24));

        // Left Panel: Live 360-degree Rotating Player Kart Showcase + Engine Class Gauge
        const ui::Rect leftCard{20, 20, 444, ch - 40};
        frame(leftCard, trim, light, panel);
        pixel.draw(canvas, loftText("SEU KART"), leftCard.x + 24, leftCard.y + 22, 22, light);

        const ui::Rect stage{leftCard.x + 20, leftCard.y + 62, leftCard.w - 40, 396};
        angled(stage, 8, ink);
        canvas.fillRect({stage.x + 12, stage.y + 4, stage.w - 24, 2}, trim);

        const int stageCenterX = stage.x + stage.w / 2;
        const int dirIdx = static_cast<int>(nowSeconds * 2.2f) & 7;
        const ui::Image& spr = menuGarageDirs_[static_cast<size_t>(dirIdx)];
        if (spr.w > 0 && spr.h > 0) {
            constexpr int kSprSz = 264;
            LoftRenderer::drawScaledSubImage(canvas, spr, {0, 0, spr.w, spr.h},
                                             {stageCenterX - kSprSz / 2, stage.y + 38, kSprSz, kSprSz}, 255);
        }

        // Driver Nameplate
        const int nw = fonts.bold.measure(playerName_, 28);
        fonts.bold.drawTruncated(canvas, playerName_, leftCard.x + std::max(24, (leftCard.w - nw) / 2),
                                 stage.y + stage.h + 24, 28, leftCard.w - 48, digits);

        // Selected Engine Class Badge + Visual Speed Gauge
        const int ccTier = (selectedDifficulty_ == KartDifficulty::Cc50) ? 1
                         : (selectedDifficulty_ == KartDifficulty::Cc100) ? 2 : 3;
        const char* ccTitle = (ccTier == 1) ? loftText("50CC  •  INICIANTE")
                            : (ccTier == 2) ? loftText("100CC  •  CLÁSSICO")
                                            : "150CC  •  TURBO";
        const ui::Rect ccBox{leftCard.x + 22, stage.y + stage.h + 74, leftCard.w - 44, 152};
        angled(ccBox, 8, ink);
        pixel.draw(canvas, ccTitle, ccBox.x + 18, ccBox.y + 18, 18, kGold);
        pixel.draw(canvas, loftText("VELOCIDADE"), ccBox.x + 18, ccBox.y + 60, 15, labelCol);
        for (int b = 0; b < 6; ++b) {
            const bool lit = (b < ccTier * 2);
            const ui::Rect seg{ccBox.x + 18 + b * 60, ccBox.y + 92, 50, 32};
            canvas.fillRect(seg, lit ? (ccTier == 3 ? kGold : light) : ui::rgba(24, 34, 52), 4);
        }

        // Compact Controls Legend at bottom of Left Panel (synced to active input device)
        const ui::Rect ctrlBox{leftCard.x + 22, leftCard.y + leftCard.h - 166, leftCard.w - 44, 144};
        angled(ctrlBox, 8, ink);
        pixel.draw(canvas, loftText("CONTROLES"), ctrlBox.x + 16, ctrlBox.y + 14, 15, light);
        const bool kbLegend = ui::g_keyboardHints.load();
        const ui::GlyphStyle legendStyle = ui::g_glyphStyle.load();
        const bool switchLegend = (legendStyle == ui::GlyphStyle::Switch);
        const bool xboxLegend = (legendStyle == ui::GlyphStyle::Xbox);
        const char* accelLine = kbLegend ? "W / Enter: Acelerar   •   S / Esc: Freiar"
                              : switchLegend ? "A / ZR: Acelerar   •   B / ZL: Freiar"
                              : xboxLegend ? "A / RT: Acelerar   •   B / LT: Freiar"
                                           : "Cross / R2: Acelerar   •   Circle / L2: Freiar";
        const char* driftLine = kbLegend ? "Shift / E: Drift / Turbo   •   Space / Q: Item"
                              : switchLegend ? "R: Drift / Turbo   •   Y / L: Item"
                              : xboxLegend ? "RB: Drift / Turbo   •   X / LB: Item"
                                           : "R1: Drift / Turbo   •   Square / L1: Item";
        const char* pauseLine = kbLegend ? "Tab / Esc: Pausa"
                              : switchLegend ? "+: Pausa"
                              : xboxLegend ? "Menu: Pausa"
                                           : "OPTIONS: Pausa";
        fonts.semibold.draw(canvas, loftText(accelLine),
                            ctrlBox.x + 16, ctrlBox.y + 50, 17, digits);
        fonts.semibold.draw(canvas, loftText(driftLine),
                            ctrlBox.x + 16, ctrlBox.y + 84, 17, labelCol);
        fonts.semibold.draw(canvas, loftText(pauseLine),
                            ctrlBox.x + 16, ctrlBox.y + 114, 16, labelCol);

        // Right Panel: Visual 2x2 Grand Prix Circuit Map Grid (real baked splines + per-circuit palettes!)
        const ui::Rect rightCard{480, 20, cw - 500, ch - 40};
        frame(rightCard, trim, light, panel);
        pixel.draw(canvas, loftText("COPA PSBOX  •  4 CIRCUITOS"),
                   rightCard.x + 24, rightCard.y + 22, 22, kGold);

        struct CupTrackPreview {
            TrackId id;
            const char* name;
            ui::Color trim, light, panel, label;
            std::vector<Vec2> pts;
        };
        static std::array<CupTrackPreview, 4> sCupPreviews = {{
            {TrackId::CircuitoPsbox,  trackName(TrackId::CircuitoPsbox),  rgba(50,89,143,255),  rgba(141,220,255,255), rgba(22,40,65,255), rgba(198,224,246,255), {}},
            {TrackId::PraiaDoSol,     trackName(TrackId::PraiaDoSol),     rgba(50,110,112,255), rgba(158,243,214,255), rgba(24,55,59,255), rgba(209,236,224,255), {}},
            {TrackId::ValeDoPorDoSol, trackName(TrackId::ValeDoPorDoSol), rgba(151,84,54,255),  rgba(255,203,139,255), rgba(65,35,39,255), rgba(245,215,192,255), {}},
            {TrackId::CircuitoNeon,   trackName(TrackId::CircuitoNeon),   rgba(118,84,198,255), rgba(143,249,255,255), rgba(37,29,71,255), rgba(210,201,247,255), {}},
        }};
        static bool sCupSplinesBuilt = false;
        if (!sCupSplinesBuilt) {
            sCupSplinesBuilt = true;
            for (auto& cp : sCupPreviews) {
                BakedTrackMap bm = bakeTrack(cp.id);
                float ext = 600.0f;
                for (const auto& pt : bm.spine) ext = std::max(ext, std::max(std::fabs(pt.x), std::fabs(pt.y)));
                const float inv = 1.0f / (ext + 100.0f);
                cp.pts.reserve(72);
                for (int s = 0; s < 72; ++s) {
                    const auto smp = bm.sampleAtNormT(static_cast<float>(s) / 72.0f);
                    cp.pts.push_back({smp.x * inv, smp.y * inv});
                }
            }
        }

        const int cellGap = 18;
        const int cellW = (rightCard.w - 48 - cellGap) / 2;
        const int cellH = (rightCard.h - 90 - cellGap) / 2;
        const int resumeNextIdx = savedCup_ ? std::clamp(savedCup_->completedRaceIndex + 1, 0, 3) : -1;
        for (int i = 0; i < 4; ++i) {
            const auto& cp = sCupPreviews[static_cast<size_t>(i)];
            const int col = i % 2;
            const int row = i / 2;
            const ui::Rect cell{rightCard.x + 24 + col * (cellW + cellGap),
                                rightCard.y + 66 + row * (cellH + cellGap), cellW, cellH};
            const bool isNextResume = (i == resumeNextIdx);
            frame(cell, isNextResume ? kGold : cp.trim, isNextResume ? kGold : cp.light, cp.panel);
            const std::string trackTitle = std::to_string(i + 1) + ". " + loftText(cp.name);
            fonts.bold.drawTruncated(canvas, trackTitle, cell.x + 18, cell.y + 18, 22,
                                     isNextResume ? (cell.w - 130) : (cell.w - 36), isNextResume ? kGold : cp.light);
            if (isNextResume) {
                const char* nxtLbl = loftText("PRÓXIMA");
                const int nw2 = fonts.bold.measure(nxtLbl, 14) + 18;
                const ui::Rect badge{cell.x + cell.w - nw2 - 14, cell.y + 16, nw2, 26};
                canvas.fillRect(badge, ui::withAlpha(kEmerald, 210), 8);
                fonts.bold.draw(canvas, nxtLbl, badge.x + 9, fonts.bold.centeredY(badge.y, badge.h, 14), 14, digits);
            }
            const ui::Rect well{cell.x + 16, cell.y + 52, cell.w - 32, cell.h - 68};
            angled(well, 6, ink);

            if (cp.pts.size() >= 2) {
                const float cx = well.x + well.w * 0.5f;
                const float cy = well.y + well.h * 0.5f;
                const float rad = std::min(well.w, well.h) * 0.44f;
                for (size_t s = 0; s < cp.pts.size(); ++s) {
                    const Vec2& a = cp.pts[s];
                    const Vec2& b = cp.pts[(s + 1) % cp.pts.size()];
                    canvas.line(cx + a.x * rad, cy + a.y * rad, cx + b.x * rad, cy + b.y * rad, 11.0f, cp.trim);
                    canvas.line(cx + a.x * rad, cy + a.y * rad, cx + b.x * rad, cy + b.y * rad, 5.0f, cp.light);
                }
                // Start line marker
                const Vec2& p0 = cp.pts[0];
                canvas.fillCircle(cx + p0.x * rad, cy + p0.y * rad, 7.0f, digits);
            }
        }
        return;
    }

    // Championship Podium / Standings bottom screen: Final Standings (1st-8th) + Clean Action Buttons (NO [A]/[B]!)
    if (screen_ == KartScreen::Podium || screen_ == KartScreen::RaceStandings) {
        const auto rgba = ui::rgba;
        const auto& pixel = kartPixelFont(fonts.bold);
        constexpr auto ink = ui::rgba(11, 20, 32);
        constexpr auto digits = ui::rgba(255, 249, 233);
        const ui::Color trim = rgba(50, 89, 143, 255);
        const ui::Color light = rgba(141, 220, 255, 255);
        const ui::Color panel = rgba(22, 40, 65, 255);
        const ui::Color labelCol = rgba(198, 224, 246, 255);

        auto angled = [&](ui::Rect rect, int cut, ui::Color color) {
            canvas.fillRect({rect.x, rect.y + cut, rect.w, rect.h - 2 * cut}, color);
            for (int row = 0; row < cut; ++row) {
                const int inset = cut - row;
                canvas.fillRect({rect.x + inset, rect.y + row, rect.w - 2 * inset, 1}, color);
                canvas.fillRect({rect.x + inset, rect.y + rect.h - 1 - row, rect.w - 2 * inset, 1}, color);
            }
        };
        auto frame = [&](ui::Rect rect, ui::Color tCol, ui::Color lCol, ui::Color pCol) {
            constexpr int cut = 12;
            angled({rect.x + 4, rect.y + 6, rect.w, rect.h}, cut, ui::rgba(4, 10, 22, 145));
            angled(rect, cut, ink);
            constexpr int a = 4, b = 8;
            angled({rect.x + a, rect.y + a, rect.w - 2 * a, rect.h - 2 * a}, cut - a, tCol);
            angled({rect.x + b, rect.y + b, rect.w - 2 * b, rect.h - 2 * b}, cut - b, pCol);
            canvas.fillRect({rect.x + 18, rect.y + 9, rect.w - 36, 3}, lCol);
        };

        canvas.fillRect({0, 0, cw, ch}, ui::rgba(8, 14, 24));

        const ui::Rect standCard{24, 24, cw - 48, ch - 188};
        frame(standCard, trim, kGold, panel);
        const bool showFinalCup = engine_.isCupComplete();
        const char* hdr = showFinalCup
            ? loftText("CLASSIFICAÇÃO FINAL DO CAMPEONATO")
            : loftText("CLASSIFICAÇÃO DA COPA");
        pixel.draw(canvas, hdr, standCard.x + 28, standCard.y + 24, 22, kGold);

        std::vector<int> byRank;
        byRank.reserve(static_cast<size_t>(engine_.numRacers()));
        for (int i = 0; i < engine_.numRacers(); ++i) byRank.push_back(i);
        std::sort(byRank.begin(), byRank.end(), [&](int a, int b) {
            const KartState& ka = engine_.kart(a);
            const KartState& kb = engine_.kart(b);
            return engine_.isCupMode() ? (ka.cupRank < kb.cupRank) : (ka.place < kb.place);
        });

        const int rowH = std::max(64, (standCard.h - 86) / std::max(1, engine_.numRacers()));
        for (size_t idx = 0; idx < byRank.size(); ++idx) {
            const KartState& rk = engine_.kart(byRank[idx]);
            const ui::Rect row{standCard.x + 22, standCard.y + 68 + static_cast<int>(idx) * rowH,
                               standCard.w - 44, rowH - 8};
            canvas.fillRect(row, rk.isPlayer ? ui::withAlpha(trim, 185) : ink);
            if (rk.isPlayer) {
                canvas.fillRect({row.x, row.y, 6, row.h}, kGold);
                canvas.strokeRect(row, kGold, 2, 0);
            }
            const int rNum = engine_.isCupMode() ? rk.cupRank : rk.place;
            const ui::Color rCol = (rNum == 1) ? kGold : (rNum == 2 ? ui::rgba(226, 232, 240)
                                 : (rNum == 3 ? ui::rgba(245, 158, 11) : (rk.isPlayer ? digits : labelCol)));
            const std::string pStr = "#" + std::to_string(rNum);
            fonts.bold.draw(canvas, pStr, row.x + 22, fonts.bold.centeredY(row.y, row.h, 28), 28, rCol);
            canvas.fillCircle(static_cast<float>(row.x + 114), static_cast<float>(row.y + row.h / 2), 11.0f, rk.kartColor);
            const std::string nameTxt = rk.name + (rk.isPlayer ? (" (" + std::string(loftText("Você")) + ")") : "");
            fonts.bold.drawTruncated(canvas, nameTxt, row.x + 144,
                                     fonts.bold.centeredY(row.y, row.h, 26), 26, row.w - 360,
                                     rk.isPlayer ? digits : labelCol);
            const std::string ptsTxt = engine_.isCupMode()
                ? (std::to_string(rk.cupPoints) + " pts")
                : (rk.finished ? formatClock(rk.finishTimeSec) : "--:--.--");
            const int pw = fonts.bold.measure(ptsTxt, 26);
            fonts.bold.draw(canvas, ptsTxt, row.x + row.w - pw - 24,
                            fonts.bold.centeredY(row.y, row.h, 26), 26, rk.isPlayer ? kGold : digits);
        }

        // Bottom 2 Action Buttons (clean text, ZERO [A]/[B] tags!)
        const int btnY = ch - 138;
        const int btnH = 112;
        const int btnGap = 24;
        const int btnW = (cw - 48 - btnGap) / 2;
        std::string btn0 = loftText("Nova Corrida");
        if (engine_.isCupMode()) {
            if (!engine_.isCupComplete()) {
                btn0 = std::string(loftText("Próxima Corrida")) + " (" + std::to_string(engine_.cupRaceIndex() + 2) + "/4)";
            } else if (screen_ == KartScreen::RaceStandings) {
                btn0 = loftText("Cerimônia do Pódio");
            } else {
                btn0 = loftText("Novo Campeonato");
            }
        }
        const std::array<std::string, 2> btnLabels = {{
            btn0,
            loftText("Menu Inicial")
        }};
        const int focusIdx = (screen_ == KartScreen::Podium) ? podiumFocusBtn_ : standingsFocusBtn_;
        for (int i = 0; i < 2; ++i) {
            const ui::Rect btn{24 + i * (btnW + btnGap), btnY, btnW, btnH};
            const bool sel = (focusIdx == i);
            const ui::Color accent = (i == 0) ? kEmerald : kGold;
            frame(btn, sel ? accent : trim, sel ? digits : accent,
                  sel ? ui::withAlpha(accent, 90) : panel);
            const int tw = fonts.bold.measure(btnLabels[static_cast<size_t>(i)], 28);
            fonts.bold.draw(canvas, btnLabels[static_cast<size_t>(i)], btn.x + (btn.w - tw) / 2,
                            fonts.bold.centeredY(btn.y, btn.h, 28), 28, digits);
        }
        return;
    }

    // Racing / Standings / Podium: 100% PURELY INFORMATIVE DASHBOARD using the exact PSBox Kart arcade HUD style!
    const auto& track = engine_.track();
    const int activeCamIdx = std::clamp(viewerSeat_ >= 0 ? viewerSeat_ : spectateTarget_,
                                        0, std::max(0, engine_.numRacers() - 1));
    const KartState& player = engine_.kart(activeCamIdx);

    struct HudPalette { ui::Color trim, light, panel, label; };
    const auto rgba = ui::rgba;
    const auto& pixel = kartPixelFont(fonts.bold);
    const auto colors = [&]() -> HudPalette {
        switch (engine_.trackId()) {
            case TrackId::PraiaDoSol: return {rgba(50,110,112,255), rgba(158,243,214,255), rgba(24,55,59,255), rgba(209,236,224,255)};
            case TrackId::CircuitoNeon: return {rgba(118,84,198,255), rgba(143,249,255,255), rgba(37,29,71,255), rgba(210,201,247,255)};
            case TrackId::ValeDoPorDoSol: return {rgba(151,84,54,255), rgba(255,203,139,255), rgba(65,35,39,255), rgba(245,215,192,255)};
            default: return {rgba(50,89,143,255), rgba(141,220,255,255), rgba(22,40,65,255), rgba(198,224,246,255)};
        }
    }();
    constexpr auto ink = ui::rgba(11, 20, 32);
    constexpr auto digits = ui::rgba(255, 249, 233);
    auto angled = [&](ui::Rect rect, int cut, ui::Color color) {
        canvas.fillRect({rect.x, rect.y + cut, rect.w, rect.h - 2 * cut}, color);
        for (int row = 0; row < cut; ++row) {
            const int inset = cut - row;
            canvas.fillRect({rect.x + inset, rect.y + row, rect.w - 2 * inset, 1}, color);
            canvas.fillRect({rect.x + inset, rect.y + rect.h - 1 - row, rect.w - 2 * inset, 1}, color);
        }
    };
    auto frame = [&](ui::Rect rect, bool lit = true) {
        constexpr int cut = 12;
        angled({rect.x + 4, rect.y + 6, rect.w, rect.h}, cut, ui::rgba(4, 10, 22, 145));
        angled(rect, cut, ink);
        constexpr int a = 4, b = 8;
        angled({rect.x + a, rect.y + a, rect.w - 2 * a, rect.h - 2 * a}, cut - a, colors.trim);
        angled({rect.x + b, rect.y + b, rect.w - 2 * b, rect.h - 2 * b}, cut - b, colors.panel);
        canvas.fillRect({rect.x + 18, rect.y + 9, rect.w - 36, 3}, lit ? colors.light : colors.trim);
    };
    auto label = [&](const ui::Font& font, std::string_view text, ui::Rect slot, int px,
                     ui::Color color, int align = 0) {
        const int width = font.measure(text, px);
        const int x = slot.x + (align < 0 ? 0 : align > 0 ? slot.w - width : (slot.w - width) / 2);
        font.draw(canvas, text, x, font.centeredY(slot.y, slot.h, px), px, color);
    };

    // Subtle dark arcade backdrop tinted by circuit palette
    canvas.fillRect({0, 0, cw, ch}, ui::rgba(8, 14, 24));

    // Left 54%: Large live Track Minimap using exact circuit HUD chassis
    const ui::Rect mapPanel{20, 20, 676, ch - 40};
    frame(mapPanel);
    label(fonts.bold, loftText(track.name.c_str()), {mapPanel.x + 22, mapPanel.y + 18, mapPanel.w - 200, 34}, 24, colors.light, -1);
    {
        const int pLap = std::clamp(player.completedLaps + 1, 1, engine_.totalLaps());
        const std::string lapHdr = std::string(loftText("VOLTA")) + " " +
                                   std::to_string(pLap) + "/" + std::to_string(engine_.totalLaps());
        label(pixel, lapHdr, {mapPanel.x + mapPanel.w - 210, mapPanel.y + 20, 188, 30}, 18, digits, 1);
    }

    const ui::Rect mapWell{mapPanel.x + 18, mapPanel.y + 62, mapPanel.w - 36, mapPanel.h - 80};
    angled(mapWell, 6, ink);
    canvas.fillRect({mapWell.x + 10, mapWell.y + 3, mapWell.w - 20, 2}, colors.trim);

    const float mcx = mapWell.x + mapWell.w * 0.5f;
    const float mcy = mapWell.y + mapWell.h * 0.5f;
    float extent = 600.0f;
    for (const auto& point : track.spine) {
        extent = std::max(extent, std::max(std::fabs(point.x), std::fabs(point.y)));
    }
    const float mapScale = (std::min(mapWell.w, mapWell.h) * 0.5f - 28.0f) / (extent + 100.0f);
    auto pointAt = [&](float t) {
        const auto sample = track.sampleAtNormT(t);
        return Vec2{mcx + sample.x * mapScale, mcy + sample.y * mapScale};
    };
    auto drawRoute = [&](float start, float end, ui::Color color) {
        const int steps = std::max(1, static_cast<int>(std::ceil((end - start) * 140.0f)));
        auto previous = pointAt(start);
        for (int i = 1; i <= steps; ++i) {
            const auto next = pointAt(start + (end - start) * static_cast<float>(i) / steps);
            canvas.line(previous.x, previous.y, next.x, next.y, 14.0f, colors.trim);
            canvas.line(previous.x, previous.y, next.x, next.y, 6.0f, color);
            previous = next;
        }
    };
    constexpr auto tunnelColor = ui::rgba(84, 231, 255);
    float routeStart = 0.0f;
    for (const auto& tunnel : track.tunnels) {
        drawRoute(routeStart, tunnel.entryT, colors.label);
        drawRoute(tunnel.entryT, tunnel.exitT, tunnelColor);
        routeStart = tunnel.landingT;
    }
    drawRoute(routeStart, 1.0f, colors.label);

    if (track.id == TrackId::ValeDoPorDoSol) {
        const int half = std::max(10, static_cast<int>(190.0f * mapScale));
        const int px = static_cast<int>(mcx), py = static_cast<int>(mcy);
        canvas.fillRect({px - half, py - half, half * 2, half * 2}, colors.trim);
        canvas.line(px - half, py - half, px + half, py + half, 2.0f, colors.light);
        canvas.line(px - half, py + half, px + half, py - half, 2.0f, colors.label);
    }
    auto gate = [&](float t, ui::Color color) {
        const auto p = pointAt(t);
        const auto sample = track.sampleAtNormT(t);
        const float dx = sample.nx * 16.0f, dy = sample.ny * 16.0f;
        canvas.line(p.x - dx, p.y - dy, p.x + dx, p.y + dy, 5.0f, color);
    };
    gate(0.0f, digits);
    for (const auto& tunnel : track.tunnels) gate(tunnel.entryT, tunnelColor);
    for (const auto& ramp : track.ramps) {
        const auto p = pointAt(ramp.lipT);
        const auto ahead = track.sampleAtNormT(ramp.lipT);
        const float x = p.x + ahead.tx * 9.0f, y = p.y + ahead.ty * 9.0f;
        canvas.line(x, y, p.x + ahead.nx * 11.0f - ahead.tx * 5.0f, p.y + ahead.ny * 11.0f - ahead.ty * 5.0f, 4.0f, kGold);
        canvas.line(x, y, p.x - ahead.nx * 11.0f - ahead.tx * 5.0f, p.y - ahead.ny * 11.0f - ahead.ty * 5.0f, 4.0f, kGold);
    }
    for (const auto& banana : engine_.bananas()) {
        canvas.fillCircle(mcx + banana.x * mapScale, mcy + banana.y * mapScale, 5.0f, kGold);
    }
    for (const auto& shell : engine_.shells()) {
        canvas.fillCircle(mcx + shell.x * mapScale, mcy + shell.y * mapScale, 6.0f, kEmerald);
    }
    for (int i = engine_.numRacers() - 1; i >= 0; --i) {
        const auto& kart = engine_.kart(i);
        const float x = mcx + kart.x * mapScale;
        const float y = mcy + kart.y * mapScale;
        if (kart.isPlayer) {
            canvas.fillCircle(x, y, 13.0f, digits);
            canvas.fillCircle(x, y, 9.0f, kart.kartColor);
            canvas.line(x, y, x + std::cos(kart.heading) * 18.0f, y + std::sin(kart.heading) * 18.0f, 4.0f, digits);
        } else {
            canvas.fillCircle(x, y, 9.0f, ink);
            canvas.fillCircle(x, y, 7.0f, kart.kartColor);
        }
    }

    // Right 44%: Migrated Arcade HUD Panels (Rank + Item + Times/Speed + Live Standings)
    const int rx = 716;
    const int rw = cw - rx - 20;

    // 1. Top Row: Position/Lap Panel (left) + Item Box Panel (right) — exact migrated arcade style!
    const int rankW = 248;
    const ui::Rect rank{rx, 20, rankW, 176};
    frame(rank);
    for (int cx = 0; cx < 4; ++cx) {
        for (int cy = 0; cy < 2; ++cy) {
            if ((cx + cy) % 2 == 0)
                canvas.fillRect({rank.x + 20 + cx * 6, rank.y + 22 + cy * 6, 6, 6}, colors.light);
        }
    }
    label(fonts.bold, loftText("POSIÇÃO"), {rank.x + 52, rank.y + 14, rank.w - 68, 26}, 18, colors.light, -1);
    label(fonts.bold, std::to_string(std::max(1, player.place)), {rank.x + 22, rank.y + 42, 68, 76}, 62, digits, -1);
    label(fonts.bold, "/ " + std::to_string(engine_.numRacers()), {rank.x + 92, rank.y + 52, 120, 62}, 26, colors.label, -1);
    canvas.fillRect({rank.x + 18, rank.y + 124, rank.w - 36, 3}, colors.trim);
    {
        const int pLap = std::clamp(player.completedLaps + 1, 1, engine_.totalLaps());
        const ui::Rect lapRow{rank.x + 20, rank.y + 130, rank.w - 40, 36};
        label(pixel, loftText("VOLTA"), lapRow, 17, colors.label, -1);
        label(fonts.bold, std::to_string(pLap) + " / " + std::to_string(engine_.totalLaps()), lapRow, 26, digits, 1);
    }

    const ui::Rect itemCard{rx + rankW + 16, 20, rw - rankW - 16, 176};
    const bool hasItem = player.heldItem != KartItem::None;
    frame(itemCard, hasItem);
    label(pixel, loftText("ITEM"), {itemCard.x, itemCard.y + 14, itemCard.w, 24}, 18, hasItem ? colors.light : colors.label);
    const ui::Rect itemWell{itemCard.x + 18, itemCard.y + 44, itemCard.w - 36, 114};
    canvas.fillRect(itemWell, ink);
    canvas.fillRect({itemWell.x + 6, itemWell.y + 4, itemWell.w - 12, 2}, colors.trim);
    {
        constexpr std::array<KartItem, 4> kSpinItems{KartItem::Banana, KartItem::ForwardShell, KartItem::NitroBoost, KartItem::Shield};
        const float spinRate = ui::reduceMotion() ? 2.0f : 18.0f;
        const KartItem shown = (hasItem && rouletteTimer_ > 0.0f)
            ? kSpinItems[static_cast<size_t>(static_cast<int>(rouletteTimer_ * spinRate) & 3)]
            : player.heldItem;
        const int icx = itemWell.x + 56;
        const int icy = itemWell.y + itemWell.h / 2;
        switch (shown) {
            case KartItem::Banana: drawItemSpriteCentered(canvas, "kart_item_banana", icx, icy, 66, kGold); break;
            case KartItem::ForwardShell: drawItemSpriteCentered(canvas, "kart_item_shell", icx, icy, 66, kEmerald); break;
            case KartItem::NitroBoost: drawNitroIcon(canvas, icx, icy, 64); break;
            case KartItem::Shield: drawShieldIcon(canvas, icx, icy, 64); break;
            default: label(fonts.semibold, "—", {icx - 24, icy - 20, 48, 40}, 28, colors.trim); break;
        }
        const char* itemName = (shown == KartItem::Banana) ? loftText("Banana")
                             : (shown == KartItem::ForwardShell) ? loftText("Casco Verde")
                             : (shown == KartItem::NitroBoost) ? "Nitro Turbo"
                             : (shown == KartItem::Shield) ? loftText("Escudo")
                                                           : loftText("Sem item");
        label(fonts.bold, itemName, {itemWell.x + 104, itemWell.y + 12, itemWell.w - 116, itemWell.h - 24},
              22, shown == KartItem::None ? colors.label : digits, -1);
    }

    // 2. Middle Panel: Race & Lap Times + Speed & Skewed 6 Turbo LEDs (exact migrated arcade style!)
    const ui::Rect timeCard{rx, 212, rw, 232};
    frame(timeCard);
    const float totalSec = engine_.raceElapsedSec();
    const float curLapSec = engine_.isRacing() ? std::max(0.0f, totalSec - lapStartSec_) : 0.0f;
    auto drawTimeRow = [&](int y, const char* lbl, const std::string& val, ui::Color col) {
        label(pixel, lbl, {timeCard.x + 22, y, 250, 32}, 15, colors.label, -1);
        label(fonts.bold, val, {timeCard.x + timeCard.w - 220, y, 198, 32}, 24, col, 1);
    };
    drawTimeRow(timeCard.y + 18, loftText("TEMPO TOTAL"), formatClock(totalSec), digits);
    drawTimeRow(timeCard.y + 56, loftText("VOLTA ATUAL"), formatClock(curLapSec), colors.light);
    drawTimeRow(timeCard.y + 94, loftText("MELHOR VOLTA"),
                bestLapSec_ > 0.0f ? formatClock(bestLapSec_) : "--:--.--", kGold);

    canvas.fillRect({timeCard.x + 18, timeCard.y + 136, timeCard.w - 36, 3}, colors.trim);
    {
        const bool nitro = player.nitroTimer > 0.0f;
        const bool boost = nitro || player.boostTimer > 0.0f;
        const char* mode = nitro ? "NITRO" : boost ? "TURBO" : player.shieldActive ? loftText("ESCUDO")
                         : player.speed < -1.0f ? loftText("RÉ") : player.offRoad ? loftText("FORA") : "TURBO";
        const auto activeCol = nitro ? kGold : colors.light;
        const int lit = boost ? 6 : player.drifting ? (player.driftChargeSec >= 2.05f ? 6
                    : player.driftChargeSec >= 1.25f ? 4 : player.driftChargeSec >= 0.55f ? 2 : 0) : 0;
        const int kmhVal = static_cast<int>(std::lround(std::fabs(player.speed) * 0.65f));
        label(fonts.bold, std::to_string(kmhVal), {timeCard.x + 22, timeCard.y + 148, 128, 68}, 52, digits, -1);
        label(pixel, "KM/H", {timeCard.x + 146, timeCard.y + 174, 88, 30}, 16, colors.label, -1);

        label(pixel, mode, {timeCard.x + timeCard.w - 252, timeCard.y + 146, 230, 22}, 14, activeCol, 1);
        for (int led = 0; led < 6; ++led) {
            const int lx = timeCard.x + timeCard.w - 22 - (6 - led) * 34;
            constexpr int lh = 22;
            for (int ly = 0; ly < lh; ++ly) {
                const int skew = (lh - ly) * 7 / lh;
                canvas.fillRect({lx + skew, timeCard.y + 176 + ly, 22, 1},
                                led >= lit ? ink : (ly == 0 ? digits : activeCol));
            }
        }
    }

    // 3. Bottom Panel: Live Race Standings (1st to 8th) with "x/3" lap format!
    const ui::Rect standCard{rx, 460, rw, ch - 480};
    frame(standCard);
    label(pixel, loftText("CLASSIFICAÇÃO"), {standCard.x + 22, standCard.y + 14, standCard.w - 44, 24}, 16, colors.light, -1);

    std::vector<int> order;
    order.reserve(static_cast<size_t>(engine_.numRacers()));
    for (int i = 0; i < engine_.numRacers(); ++i) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return engine_.kart(a).place < engine_.kart(b).place;
    });
    const int rowH = std::max(46, (standCard.h - 60) / std::max(1, engine_.numRacers()));
    for (size_t idx = 0; idx < order.size(); ++idx) {
        const auto& k = engine_.kart(order[idx]);
        const ui::Rect row{standCard.x + 16, standCard.y + 46 + static_cast<int>(idx) * rowH,
                           standCard.w - 32, rowH - 6};
        canvas.fillRect(row, k.isPlayer ? ui::withAlpha(colors.trim, 165) : ink);
        if (k.isPlayer) {
            canvas.fillRect({row.x, row.y, 4, row.h}, colors.light);
            canvas.strokeRect(row, colors.light, 1, 0);
        }
        const std::string pStr = (ui::language() == ui::Language::PortugueseBR)
                                     ? (std::to_string(k.place) + "º")
                                     : ("#" + std::to_string(k.place));
        label(fonts.bold, pStr, {row.x + 10, row.y, 46, row.h}, 20,
              k.place == 1 ? kGold : (k.isPlayer ? digits : colors.label), -1);
        canvas.fillCircle(static_cast<float>(row.x + 68), static_cast<float>(row.y + row.h / 2), 8.0f, k.kartColor);
        fonts.semibold.drawTruncated(canvas, k.name, row.x + 88,
                                     fonts.semibold.centeredY(row.y, row.h, 20), 20, row.w - 172,
                                     k.isPlayer ? digits : colors.label);
        const int racerLap = std::clamp(k.completedLaps + 1, 1, engine_.totalLaps());
        const std::string lapTxt = std::to_string(racerLap) + "/" + std::to_string(engine_.totalLaps());
        label(fonts.bold, lapTxt, {row.x + row.w - 78, row.y, 64, row.h}, 20,
              k.isPlayer ? colors.light : colors.label, 1);
    }
}

bool KartUi::handleSecondaryTouch(int x, int y, bool down) {
    // STRICT RULE: During Racing, bottom screen is 100% purely informative (ZERO interaction!)
    if (!started_ || !down) return false;
    if (screen_ == KartScreen::MainMenu && garageOpen_) {
        return handlePointer(x, y, true, 0);
    }
    if (screen_ == KartScreen::Podium || screen_ == KartScreen::RaceStandings) {
        constexpr int cw = 1280, ch = 960;
        const int btnY = ch - 138;
        const int btnH = 112;
        const int btnGap = 24;
        const int btnW = (cw - 48 - btnGap) / 2;
        for (int i = 0; i < 2; ++i) {
            const ui::Rect btn{24 + i * (btnW + btnGap), btnY, btnW, btnH};
            if (x >= btn.x && x < btn.x + btn.w && y >= btn.y && y < btn.y + btn.h) {
                if (screen_ == KartScreen::Podium) podiumFocusBtn_ = i;
                else standingsFocusBtn_ = i;
                ui::NavInput nav{};
                nav.accept = true;
                handleInput(nav);
                return true;
            }
        }
    }
    return false;
}

void KartUi::releaseCaches() {
    mode7Fb_.clear();
    mode7Fb_.shrink_to_fit();
    skidMarks_.clear();
    skidMarks_.shrink_to_fit();
    for (auto& racerDirs : cachedKartDirs_) {
        for (auto& img : racerDirs) img = ui::Image{};
    }
    for (auto& img : menuGarageDirs_) img = ui::Image{};
    for (auto& img : cachedKartShadows_) img = ui::Image{};
    for (auto& img : cachedStandingAvatars_) img = ui::Image{};
    for (auto& img : cachedKartEmptySE_) img = ui::Image{};
}

} // namespace xc::loft::kart
