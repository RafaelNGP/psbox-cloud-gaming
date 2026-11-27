// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/tcg/tcg_text.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "loft/minigames/tcg/tcg_ui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <utility>

#include "loft/minigames/tcg/tcg_card_renderer.h"
#include "ui/image_cache.h"
#include "ui/app_ui_internal.h"
#include "ui/strings.h"
#include "util/fs.h"

namespace xc::loft::tcg {
namespace {

constexpr int kW = 1920;
constexpr int kH = 1080;
constexpr int kLobbyCarouselSlides = 2;
constexpr std::array<int, 3> kSupportSteps{100, 1000, 10000};
constexpr ui::Rect kSupportMinus{640, 510, 100, 56};
constexpr ui::Rect kSupportPlus{1180, 510, 100, 56};
constexpr ui::Rect kSupportStep{840, 585, 240, 46};
constexpr ui::Rect kSupportConfirm{970, 660, 310, 56};
constexpr ui::Rect kSupportCancel{640, 660, 310, 56};

constexpr float kCarouselAutoAdvanceSec = 5.0f;
constexpr float kCarouselSlideSec = 0.45f;
constexpr float kBoosterShakeSec = 0.40f;
constexpr float kBoosterOpenSec = 0.55f;
constexpr float kBoosterDealSec = 0.65f;

constexpr ui::Color kBgTop        = ui::rgba(10, 15, 30);
constexpr ui::Color kBgBot        = ui::rgba(6, 10, 20);
constexpr ui::Color kPanel        = ui::rgba(15, 23, 42, 240);
constexpr ui::Color kPanelSub     = ui::rgba(22, 32, 54, 235);
constexpr ui::Color kRowBg        = ui::rgba(26, 36, 58, 220);
constexpr ui::Color kRowFocus     = ui::rgba(36, 58, 92, 245);
constexpr ui::Color kBorderMuted  = ui::rgba(71, 85, 105, 175);
constexpr ui::Color kBorderFocus  = ui::rgba(56, 189, 248, 240);
constexpr ui::Color kGold         = ui::rgba(250, 204, 21);
constexpr ui::Color kGoldBg       = ui::rgba(245, 158, 11, 46);
constexpr ui::Color kGoldBorder   = ui::rgba(250, 204, 21, 205);
constexpr ui::Color kEmerald      = ui::rgba(52, 211, 153);
constexpr ui::Color kEmeraldBg    = ui::rgba(16, 185, 129, 46);
constexpr ui::Color kEmeraldBd    = ui::rgba(16, 185, 129, 205);
constexpr ui::Color kDanger       = ui::rgba(248, 113, 113);
constexpr ui::Color kDangerBg     = ui::rgba(220, 38, 38, 56);
constexpr ui::Color kTextPrimary  = ui::rgba(248, 250, 252);
constexpr ui::Color kTextSec      = ui::rgba(186, 200, 224);
constexpr ui::Color kTextDim      = ui::rgba(128, 144, 172);

bool ptIn(int x, int y, ui::Rect r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

float easeOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

int lerpInt(int a, int b, float t) {
    return a + static_cast<int>(std::lround(static_cast<float>(b - a) * t));
}

struct BoosterPackArtCache {
    std::mutex mutex;
    std::unordered_map<std::string, std::shared_ptr<ui::Image>> raw;
    std::unordered_map<std::string, std::shared_ptr<ui::Image>> sized;
};

BoosterPackArtCache& boosterArtCache() {
    static BoosterPackArtCache c;
    return c;
}

std::shared_ptr<const ui::Image> loadBoosterPackArt(const TcgCatalog& cat,
                                                    const std::string& setCode,
                                                    int targetW,
                                                    int targetH) {
    if (targetW <= 0 || targetH <= 0) return nullptr;
    auto& cache = boosterArtCache();
    const std::string key = setCode + "|" + std::to_string(targetW) + "x" + std::to_string(targetH);
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        auto it = cache.sized.find(key);
        if (it != cache.sized.end()) {
            return (it->second && it->second->w > 0) ? it->second : nullptr;
        }
    }

    std::shared_ptr<ui::Image> rawImg;
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        auto it = cache.raw.find(setCode);
        if (it != cache.raw.end()) rawImg = it->second;
    }

    if (!rawImg) {
        auto decoded = std::make_shared<ui::Image>();
        const std::string path = cat.resolveBoosterArtPath(setCode);
        if (!path.empty()) {
            std::string bytes;
            if (fs::readFile(path, bytes)) {
                ui::Image tmp;
                if (ui::decodeImage(bytes, tmp) && tmp.w > 0 && tmp.h > 0) {
                    *decoded = std::move(tmp);
                }
            }
        }
        std::lock_guard<std::mutex> lock(cache.mutex);
        cache.raw[setCode] = decoded;
        rawImg = decoded;
    }

    if (!rawImg || rawImg->w <= 0 || rawImg->h <= 0) {
        std::lock_guard<std::mutex> lock(cache.mutex);
        cache.sized[key] = std::make_shared<ui::Image>();
        return nullptr;
    }

    auto resized = std::make_shared<ui::Image>(ui::coverResize(*rawImg, targetW, targetH));
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        cache.sized[key] = resized;
    }
    return resized;
}

std::string fmtDots(int v) {
    if (v == 0) return "0";
    bool neg = v < 0;
    unsigned int uv = neg ? static_cast<unsigned int>(-v) : static_cast<unsigned int>(v);
    std::string raw = std::to_string(uv);
    std::string out;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (i > 0 && (raw.size() - i) % 3 == 0) out += '.';
        out += raw[i];
    }
    if (neg) out.insert(out.begin(), '-');
    return out;
}

std::string fmtPct(double v) {
    char buf[32];
    if (std::abs(v * 10.0 - std::round(v * 10.0)) < 1e-4) {
        std::snprintf(buf, sizeof(buf), "%.1f%%", v);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f%%", v);
    }
    return buf;
}

void drawButton(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect r, const std::string& lbl,
                bool focused, ui::Color accent, bool disabled = false, int px = 19) {
    const ui::Color bg = disabled ? ui::rgba(20, 26, 40, 200)
                                  : (focused ? ui::withAlpha(accent, 68) : kPanelSub);
    const ui::Color bd = disabled ? ui::rgba(60, 72, 92, 120)
                                  : (focused ? accent : kBorderMuted);
    const ui::Color fg = disabled ? kTextDim : (focused ? kTextPrimary : kTextSec);
    c.fillRect(r, bg, 12);
    c.strokeRect(r, bd, focused && !disabled ? 2 : 1, 12);
    const int tw = fonts.bold.measure(lbl, px);
    const int tx = r.x + std::max(10, (r.w - tw) / 2);
    fonts.bold.drawTruncated(c, lbl, tx, fonts.bold.centeredY(r.y, r.h, px), px, r.w - 20, fg);
}

void drawGoldPill(ui::Canvas& c, const ui::Fonts& fonts, int rightX, int cy, int gold) {
    const std::string txt = fmtDots(gold) + tcgText(" Gold");
    const int px = 19;
    const int w = fonts.bold.measure(txt, px) + 42;
    const ui::Rect r{rightX - w, cy - 21, w, 42};
    c.fillRect(r, kGoldBg, 21);
    c.strokeRect(r, kGoldBorder, 2, 21);
    c.fillCircle(static_cast<float>(r.x + 20), static_cast<float>(cy), 7.0f, kGold);
    fonts.bold.draw(c, txt, r.x + 34, fonts.bold.centeredY(r.y, r.h, px), px, kGold);
}

std::string formatShortCardNum(const std::string& rawNum) {
    size_t pos = 0;
    while (pos + 1 < rawNum.size() && rawNum[pos] == '0') ++pos;
    return "#" + rawNum.substr(pos);
}

// Recessed TCG Binder Mystery Slot (inspired by Pokémon TCG Pocket / digital binders: empty pocket + #2 + ???)
void drawMysteryAlbumSlot(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect r,
                          const std::string& rawNum, bool focused, bool largeInspector = false) {
    const ui::Color outerBg = focused ? ui::rgba(16, 26, 46, 248) : ui::rgba(9, 14, 26, 245);
    const ui::Color pocketBg = focused ? ui::rgba(12, 20, 36, 250) : ui::rgba(6, 10, 20, 250);
    const ui::Color borderCol = focused ? kGold : ui::rgba(51, 65, 88, 175);
    const ui::Color innerStitch = focused ? ui::rgba(250, 204, 21, 95) : ui::rgba(71, 85, 105, 90);

    c.fillRect(r, outerBg, 14);
    c.strokeRect(r, borderCol, focused ? 3 : 1, 14);

    const ui::Rect pocket{r.x + 10, r.y + 10, r.w - 20, r.h - 20};
    c.fillRect(pocket, pocketBg, 10);
    // Subtle top inner recess shadow so it reads like a hollow binder sleeve
    c.fillRect({pocket.x + 2, pocket.y + 2, pocket.w - 4, 8}, ui::rgba(0, 0, 0, 110), 6);
    c.strokeRect(pocket, innerStitch, 1, 10);

    const float cx = static_cast<float>(r.x + r.w / 2);
    const float cy = static_cast<float>(r.y + r.h / 2);
    const float rad = largeInspector ? 62.0f : 44.0f;
    c.fillCircle(cx, cy - 10.0f, rad, ui::rgba(30, 44, 72, 70));
    c.fillCircle(cx, cy - 10.0f, rad * 0.68f, ui::rgba(14, 22, 40, 180));

    // Subtle diamond mystery silhouette watermark
    const int dm = largeInspector ? 24 : 17;
    c.strokeRect({static_cast<int>(cx) - dm, static_cast<int>(cy) - 10 - dm, dm * 2, dm * 2},
                 ui::rgba(100, 118, 150, 55), 1, 6);

    const std::string numTxt = formatShortCardNum(rawNum);
    const int numPx = largeInspector ? 38 : 28;
    const int qPx = largeInspector ? 26 : 20;
    fonts.bold.draw(c, numTxt,
                    r.x + (r.w - fonts.bold.measure(numTxt, numPx)) / 2,
                    static_cast<int>(cy) - (largeInspector ? 38 : 28),
                    numPx, focused ? kTextPrimary : ui::rgba(148, 163, 184));

    const char* qTxt = "???";
    fonts.bold.draw(c, qTxt,
                    r.x + (r.w - fonts.bold.measure(qTxt, qPx)) / 2,
                    static_cast<int>(cy) + (largeInspector ? 16 : 10),
                    qPx, focused ? kGold : ui::rgba(100, 116, 144));
}

// Shared Home Lobby Geometry (Top bar removed — full vertical canvas utilization!)
struct LobbyLayout {
    std::array<float, 3> expansion{1, 0, 0};
    ui::Rect unavailCloseBtn{kW / 2 - 140, 648, 280, 54};
    ui::Rect carousel{32, 16, 1856, 420};
    ui::Rect actionCardRect(int i) const {
        if (i == 6) return {1580, 1020, 308, 48};
        if (i >= 3) return {32 + (i - 3) * 624, 835, 608, 175};
        int x = 32;
        for (int j = 0; j < i; ++j)
            x += 456 + static_cast<int>(std::round(456 * expansion[j])) + 16;
        const int extra = static_cast<int>(std::round(54 * expansion[i]));
        return {x, 475 - extra / 2, 456 + static_cast<int>(std::round(456 * expansion[i])), 318 + extra};
    }
    ui::Rect aiTierPill() const {
        const auto r = actionCardRect(0);
        return {r.x + 22, r.y + r.h - 50, 334, 38};
    }
};

void drawLobbyArt(ui::Canvas& canvas, int index, ui::Rect rect) {
    static constexpr const char* files[] = {"lobby/ai.jpg", "lobby/local.jpg", "lobby/online.jpg",
        "lobby/boosters.jpg", "lobby/deck.jpg", "lobby/album.jpg", "lobby/chronicles.jpg", "duel_ai_arcade.png",
        "lobby/booster_counter.jpg", "arena/result-victory.jpg", "arena/result-defeat.jpg", "arena/energy-frame.jpg", "arena/trap-frame-2.jpg", "arena/trap-frame-3.jpg", "arena/result-frame.png", "lobby/support.jpg"};
    struct Slot { bool loaded = false; ui::Image source, scaled; };
    static std::array<Slot, std::size(files)> slots;
    auto& slot = slots[index];
    if (!slot.loaded) {
        std::string bytes;
        if (fs::readFile(platform::assetDir() + "/loft/tcg/" + files[index], bytes))
            ui::decodeImage(bytes, slot.source);
        if (index == 1 || index == 2) {
            for (auto& pixel : slot.source.px) {
                const unsigned gray = (54 * (pixel & 255) + 183 * ((pixel >> 8) & 255) + 19 * ((pixel >> 16) & 255)) >> 8;
                pixel = ui::rgba(gray, gray, gray);
            }
        }
        slot.loaded = true;
    }
    if (slot.source.w == 0) return;
    if (slot.scaled.w != rect.w || slot.scaled.h != rect.h)
        slot.scaled = ui::coverResize(slot.source, rect.w, rect.h);
    canvas.drawImage(slot.scaled, rect.x, rect.y, 255, index == 9 || index == 10 ? 16 : (index >= 7 ? 0 : 14));
}

// Shared 3-Column Booster Shop Geometry
struct BoosterLayout {
    ui::Rect leftCol{48, 112, 520, 768};
    ui::Rect centerCol{600, 112, 680, 768};
    ui::Rect rightCol{1312, 112, 560, 768};

#if defined(__linux__) && !defined(__ANDROID__)
    ui::Rect packIdle{806, 384, 308, 440};
    ui::Rect buyBtn{1128, 989, 764, 68};
    ui::Rect backBtn{29, 996, 259, 58};
#else
    ui::Rect packIdle{600 + (680 - 308) / 2, 112 + 42, 308, 440};
    ui::Rect buyBtn{600 + 30, 112 + 656, 400, 62};
    ui::Rect backBtn{600 + 448, 112 + 656, 202, 62};

#endif
    ui::Rect revealAllBtn{kW / 2 - 170, 790, 340, 62};
    ui::Rect buyAgainBtn{kW / 2 - 310, 790, 340, 62};
    ui::Rect backMenuBtn{kW / 2 + 54, 790, 256, 62};
};

// Shared Duel Arena Geometry (exact 1920x1080 coordinates shared by render & pointer!)
#if defined(__linux__) && !defined(__ANDROID__)
constexpr bool kExpandedArena = true;
#else
constexpr bool kExpandedArena = false;
#endif

const char* deckDisplayName(const std::string& name) {
    constexpr const char* defaults[] = {"Chama da Aurora", "Deck Personalizado 2", "Deck Personalizado 3", "Deck Personalizado 4"};
    for (const auto* value : defaults)
        if (name == value) return tcgText(value);
    return name.c_str();
}

struct DuelLayout {
    ui::Rect oppPvBox{24, 12, 396, 54};
    ui::Rect oppHandArea{436, 4, 520, 68};
    ui::Rect oppResBox{972, 12, 486, 54};

    ui::Rect playmat{20, 72, 1442, 854};

    ui::Rect oppField{40, 124, 126, 178};
    ui::Rect oppGrave{182, 132, 114, 160};
    std::array<ui::Rect, 4> oppCreatures{};
    std::array<ui::Rect, 3> oppTraps{};
    ui::Rect oppDeck{1344, 138, 106, 150};

    ui::Rect centerStrip{28, 358, 1426, 60};
    ui::Rect endTurnBtn{1114, 366, 336, 44};

    ui::Rect plyField{40, 474, 126, 178};
    ui::Rect plyGrave{182, 482, 114, 160};
    std::array<ui::Rect, 4> plyCreatures{};
    std::array<ui::Rect, 3> plyTraps{};
    ui::Rect plyDeck{1344, 488, 106, 150};

    ui::Rect plyBar{28, 702, 1426, 54};
    ui::Rect plyPvBox{36, 705, 376, 48};

    ui::Rect bottomHud{0, 1034, 1920, 46};
    ui::Rect sidebar{1476, 12, 424, 1010};

    DuelLayout() {
        // Portrait ~5:7 creature proportions (172x242 = 0.711 aspect, zero squashing!)
        const int crW = 172;
        const int crH = 242;
        const int crGap = 22;
        const int crStartX = 334;
        for (int i = 0; i < 4; ++i) {
            oppCreatures[static_cast<size_t>(i)] = {crStartX + i * (crW + crGap), 92, crW, crH};
            plyCreatures[static_cast<size_t>(i)] = {crStartX + i * (crW + crGap), 442, crW, crH};
        }
        const int trW = 68;
        const int trH = 96;
        for (int i = 0; i < 3; ++i) {
            oppTraps[static_cast<size_t>(i)] = {1108 + i * (trW + 8), 164, trW, trH};
            plyTraps[static_cast<size_t>(i)] = {1108 + i * (trW + 8), 514, trW, trH};
        }
        if (kExpandedArena) {
            playmat = {0, 0, kW, kH};
            centerStrip = {28, 454, 1864, 60};
            endTurnBtn = {1548, 462, 336, 44};
            plyBar = {28, 959, 1864, 60};
            oppPvBox = {50, 37, 730, 32};
            plyPvBox = {50, 969, 730, 32};
            oppHandArea = {1130, 23, 450, 78};
            for (int side = 0; side < 2; ++side) {
                const int centerY = side == 0 ? 757 : 281;
                constexpr int mainWidth = 226, mainHeight = 320;
                const int mainY = centerY - mainHeight / 2;
                (side == 0 ? plyGrave : oppGrave) = {1462, centerY - 98, 138, 196};
                (side == 0 ? plyField : oppField) = {220, centerY - 98, 138, 196};
                (side == 0 ? plyDeck : oppDeck) = {1646, mainY, mainWidth, mainHeight};
                auto& creatures = side == 0 ? plyCreatures : oppCreatures;
                auto& traps = side == 0 ? plyTraps : oppTraps;
                for (int i = 0; i < 4; ++i) creatures[i] = {406 + i * 260, mainY, mainWidth, mainHeight};
                for (int i = 0; i < 3; ++i) traps[i] = {44, centerY - 158 + i * 108, 142, 100};
            }
        }
    }
};

ui::Rect duelHandCardRect(const DuelLayout& L, int count, int idx, bool focused, bool tucked = false) {
    const int cw = tucked ? 164 : (focused ? 182 : 168);
    const int ch = tucked ? 232 : (focused ? 258 : 238);
    const int spanW = 1320;
    const int centerX = L.playmat.x + L.playmat.w / 2;
    if (count <= 0) return {centerX - cw / 2, 794, cw, ch};

    const int baseCw = tucked ? 164 : 168;
    const int step = (count <= 1) ? 0 : std::min(baseCw + 12, std::max(84, (spanW - baseCw) / (count - 1)));
    const int totalW = baseCw + step * (count - 1);
    const int x0 = centerX - totalW / 2;

    // Gentle hand arc across cards (edges curve slightly lower)
    const float mid = 0.5f * static_cast<float>(count - 1);
    const float dist = std::abs(static_cast<float>(idx) - mid);
    const int arcDrop = tucked ? 0 : static_cast<int>(std::lround(dist * dist * 1.4f));

    int cx = x0 + idx * step + (baseCw - cw) / 2;
    int cy = tucked ? (884 + arcDrop) : (focused ? 768 : std::min(798, 790 + arcDrop));
    if (kExpandedArena) cy = tucked ? kH : (focused ? 696 : 717 + std::min(12, arcDrop));
    return {cx, cy, cw, ch};
}

ui::Rect oppHandCardRect(const DuelLayout& L, int count, int idx) {
    const int shown = std::min(count, 10);
    const int cw = 48;
    const int ch = 68;
    if (shown <= 0) return {L.oppHandArea.x + L.oppHandArea.w / 2 - cw / 2, L.oppHandArea.y + 4, cw, ch};
    const int maxSpan = L.oppHandArea.w - 110;
    const int step = (shown <= 1) ? 0 : std::min(cw + 4, std::max(26, (maxSpan - cw) / (shown - 1)));
    const int totalW = cw + step * (shown - 1);
    const int x0 = L.oppHandArea.x + (L.oppHandArea.w - totalW) / 2;
    const float mid = 0.5f * static_cast<float>(shown - 1);
    const float dist = std::abs(static_cast<float>(idx) - mid);
    const int y0 = L.oppHandArea.y + 2 + static_cast<int>(std::lround(dist * 1.5f));
    return {x0 + idx * step, y0, cw, ch};
}

void fillTriangleScan(ui::Canvas& c, float x0, float y0, float x1, float y1, float x2, float y2, ui::Color col) {
    auto swp = [](float& a, float& b) { float t = a; a = b; b = t; };
    if (y0 > y1) { swp(x0, x1); swp(y0, y1); }
    if (y1 > y2) { swp(x1, x2); swp(y1, y2); }
    if (y0 > y1) { swp(x0, x1); swp(y0, y1); }
    const int iy0 = static_cast<int>(std::ceil(y0));
    const int iy2 = static_cast<int>(std::floor(y2));
    if (iy2 <= iy0) return;
    auto edgeX = [](float ax, float ay, float bx, float by, float y) -> float {
        if (std::abs(by - ay) < 0.001f) return ax;
        return ax + (bx - ax) * ((y - ay) / (by - ay));
    };
    for (int y = iy0; y <= iy2; ++y) {
        const float fy = static_cast<float>(y);
        float xa = edgeX(x0, y0, x2, y2, fy);
        float xb = (fy < y1) ? edgeX(x0, y0, x1, y1, fy) : edgeX(x1, y1, x2, y2, fy);
        if (xa > xb) swp(xa, xb);
        const int ix0 = static_cast<int>(std::floor(xa));
        const int ix1 = static_cast<int>(std::ceil(xb));
        if (ix1 > ix0) c.fillRect({ix0, y, ix1 - ix0, 1}, col);
    }
}

void drawZoneCornerBrackets(ui::Canvas& c, ui::Rect r, int len, int thick, ui::Color col) {
    c.fillRect({r.x, r.y, len, thick}, col);
    c.fillRect({r.x, r.y, thick, len}, col);
    c.fillRect({r.x + r.w - len, r.y, len, thick}, col);
    c.fillRect({r.x + r.w - thick, r.y, thick, len}, col);
    c.fillRect({r.x, r.y + r.h - thick, len, thick}, col);
    c.fillRect({r.x, r.y + r.h - len, thick, len}, col);
    c.fillRect({r.x + r.w - len, r.y + r.h - thick, len, thick}, col);
    c.fillRect({r.x + r.w - thick, r.y + r.h - len, thick, len}, col);
}

bool drawTavernTable(ui::Canvas& mat, const std::array<std::string, 2>& fields) {
    static const ui::Image table = [] {
        ui::Image image;
        std::string bytes;
        if (fs::readFile(platform::assetDir() + "/loft/tcg/arena/tavern-aligned.jpg", bytes))
            ui::decodeImage(bytes, image);
        return image;
    }();
    static const ui::Image edge = [] {
        ui::Image image;
        std::string bytes;
        if (fs::readFile(platform::assetDir() + "/loft/tcg/arena/table-edge.jpg", bytes))
            ui::decodeImage(bytes, image);
        return image;
    }();
    if (table.w != mat.width() || table.h + edge.h != mat.height()) return false;
    mat.drawImage(edge, 0, table.h);
    mat.drawImage(table, 0, 0);
    // Cover the stitching up to the cloth edges, in player order (human first).
    constexpr ui::Rect cloth[] = {{30, 521, 1860, 504}, {30, 25, 1860, 445}};
    for (size_t side = 0; side < fields.size(); ++side) {
        if (fields[side].empty()) continue;
        std::string bytes;
        ui::Image illustration;
        const auto path = TcgCatalog::shared().resolveCardArtPath(fields[side], false);
        if (fs::readFile(path, bytes) && ui::decodeImage(bytes, illustration)) {
            const auto r = cloth[side];
            mat.drawImage(ui::coverResize(illustration, r.w, r.h), r.x, r.y, 255, 0);
        }
    }
    mat.fillRect({0, 0, mat.width(), mat.height()}, ui::rgba(24, 17, 13, 52));
    return true;
}

std::shared_ptr<const ui::Image> getCachedStylizedPlaymat(const DuelLayout& L,
                                                       const std::array<std::string, 2>& fields) {
    static std::mutex sMutex;
    static std::shared_ptr<const ui::Image> sMat;
    std::lock_guard<std::mutex> lock(sMutex);
    static std::array<std::string, 2> cachedFields;
    if (sMat && cachedFields == fields && sMat->w == L.playmat.w && sMat->h == L.playmat.h) {
        return sMat;
    }

    const int W = L.playmat.w;
    const int H = L.playmat.h;
    ui::Canvas pm(W, H, ui::rgba(9, 15, 29, 255));
    const bool tavern = kExpandedArena && drawTavernTable(pm, fields);
    if (!tavern) {
        pm.gradientV({0, 0, W, H}, ui::rgba(13, 21, 40, 255), ui::rgba(7, 13, 26, 255));

        // Subtle tabletop felt weave lines
        for (int y = 0; y < H; y += 6) {
            pm.fillRect({0, y, W, 1}, ui::rgba(255, 255, 255, (y % 24 == 0) ? 7 : 3));
        }
        for (int x = 0; x < W; x += 28) {
            pm.fillRect({x, 0, 1, H}, ui::rgba(56, 189, 248, 4));
        }

        // Faction ambient halos (crimson/arcane top half vs emerald/teal bottom half)
        pm.fillCircle(static_cast<float>(W) * 0.50f, 155.0f, 380.0f, ui::rgba(185, 28, 28, 22));
        pm.fillCircle(static_cast<float>(W) * 0.25f, 190.0f, 220.0f, ui::rgba(147, 51, 234, 16));
        pm.fillCircle(static_cast<float>(W) * 0.50f, 520.0f, 410.0f, ui::rgba(16, 185, 129, 22));
        pm.fillCircle(static_cast<float>(W) * 0.75f, 520.0f, 240.0f, ui::rgba(14, 165, 233, 18));

        // Subtle inner apron arc at bottom where player's floating hand rests
        if (!kExpandedArena) {
            pm.fillRect({12, H - 156, W - 24, 144}, ui::rgba(5, 10, 20, 115), 14);
            pm.fillRect({24, H - 156, W - 48, 2}, ui::rgba(56, 189, 248, 45));

        }

        // Outer metallic tabletop frame
        pm.strokeRect({0, 0, W, H}, ui::rgba(45, 58, 86, 220), 4, 20);
        pm.strokeRect({5, 5, W - 10, H - 10}, ui::rgba(250, 204, 21, 95), 1, 16);

        // Center arcane divider & clash medallion (between Opponent row and Player row)
        const int divY = (L.centerStrip.y - L.playmat.y) + L.centerStrip.h / 2;
        const int cx = W / 2;
        pm.fillRect({16, divY - 24, W - 32, 48}, ui::rgba(8, 14, 28, 145), 12);
        pm.fillRect({16, divY - 2, W - 32, 4}, ui::rgba(56, 189, 248, 42));
        pm.fillRect({48, divY - 1, W - 96, 2}, ui::rgba(250, 204, 21, 130));
        pm.fillCircle(static_cast<float>(cx), static_cast<float>(divY), 58.0f, ui::rgba(56, 189, 248, 26));
        pm.strokeCircle(static_cast<float>(cx), static_cast<float>(divY), 46.0f, 2.0f, ui::rgba(250, 204, 21, 110));
        pm.strokeCircle(static_cast<float>(cx), static_cast<float>(divY), 31.0f, 1.5f, ui::rgba(56, 189, 248, 120));
        fillTriangleScan(pm, static_cast<float>(cx), static_cast<float>(divY - 52),
                         static_cast<float>(cx - 12), static_cast<float>(divY - 32),
                         static_cast<float>(cx + 12), static_cast<float>(divY - 32), ui::rgba(250, 204, 21, 130));
        fillTriangleScan(pm, static_cast<float>(cx), static_cast<float>(divY + 52),
                         static_cast<float>(cx - 12), static_cast<float>(divY + 32),
                         static_cast<float>(cx + 12), static_cast<float>(divY + 32), ui::rgba(56, 189, 248, 130));
    }

    // Bake recessed zoned pads for all board positions
    auto bakeZone = [&](ui::Rect screenR, ui::Color accent, ui::Color fill, bool isCreaturePad) {
        const ui::Rect r{screenR.x - L.playmat.x, screenR.y - L.playmat.y, screenR.w, screenR.h};
        pm.fillRect({r.x + 2, r.y + 4, r.w, r.h}, ui::rgba(0, 0, 0, 80), 12);
        pm.fillRect(r, tavern ? ui::rgba(31, 25, 25, 110) : fill, 12);
        pm.strokeRect(r, ui::withAlpha(accent, 75), 1, 12);
        drawZoneCornerBrackets(pm, {r.x + 3, r.y + 3, r.w - 6, r.h - 6}, isCreaturePad ? 16 : 11, 2,
                               ui::withAlpha(accent, 155));
        if (isCreaturePad) {
            const float zcx = static_cast<float>(r.x + r.w / 2);
            const float zcy = static_cast<float>(r.y + r.h / 2);
            pm.strokeCircle(zcx, zcy, 36.0f, 1.5f, ui::withAlpha(accent, 38));
            pm.strokeCircle(zcx, zcy, 22.0f, 1.0f, ui::withAlpha(accent, 28));
        }
    };

    const ui::Color oppCol = ui::rgba(248, 113, 113);
    const ui::Color plyCol = ui::rgba(52, 211, 153);
    const ui::Color cryptCol = ui::rgba(168, 85, 247);
    const ui::Color fieldCol = ui::rgba(56, 189, 248);

    bakeZone(L.oppField, fieldCol, ui::rgba(14, 24, 46, 195), false);
    bakeZone(L.plyField, fieldCol, ui::rgba(14, 24, 46, 195), false);
    bakeZone(L.oppGrave, cryptCol, ui::rgba(18, 16, 36, 200), false);
    bakeZone(L.plyGrave, cryptCol, ui::rgba(18, 16, 36, 200), false);
    bakeZone(L.oppDeck, kGold, ui::rgba(20, 22, 40, 200), false);
    bakeZone(L.plyDeck, kGold, ui::rgba(20, 22, 40, 200), false);

    for (int i = 0; i < 4; ++i) {
        bakeZone(L.oppCreatures[static_cast<size_t>(i)], oppCol, ui::rgba(20, 20, 40, 175), true);
        bakeZone(L.plyCreatures[static_cast<size_t>(i)], plyCol, ui::rgba(12, 26, 42, 175), true);
    }
    for (int i = 0; i < 3; ++i) {
        bakeZone(L.oppTraps[static_cast<size_t>(i)], cryptCol, ui::rgba(16, 20, 38, 170), false);
        bakeZone(L.plyTraps[static_cast<size_t>(i)], plyCol, ui::rgba(12, 24, 40, 170), false);
    }

    auto img = std::make_shared<ui::Image>();
    img->w = W;
    img->h = H;
    img->opaque = false;
    img->px.assign(pm.data(), pm.data() + static_cast<size_t>(W) * H);
    cachedFields = fields;
    sMat = img;
    return sMat;
}


// Shared Deck Builder Grid Geometry (5 cols x 2 visible rows)
struct AlbumLayout {
    static constexpr int kCols = 5;
    static constexpr int kVisRows = 2;
    ui::Rect gridArea{28, 152, 1280, 848};
    ui::Rect rightDock{1332, 152, 560, 848};
    int cellW = 242;
    int cellH = 408;
    int colGap = 16;
    int rowGap = 24;

    ui::Rect cellRect(int visRow, int col) const {
        return {gridArea.x + col * (cellW + colGap), gridArea.y + visRow * (cellH + rowGap), cellW, cellH};
    }
};

// Dedicated Album Catalog Grid Geometry (5 cols x 2 visible rows below summary banner)
struct AlbumCatalogLayout {
    static constexpr int kCols = 5;
    static constexpr int kVisRows = 2;
    ui::Rect summaryBanner{28, 92, 1864, 68};
    ui::Rect gridArea{28, 224, 1280, 790};
    ui::Rect rightDock{1332, 224, 560, 790};
    int cellW = 242;
    int cellH = 384;
    int colGap = 16;
    int rowGap = 18;

    ui::Rect cellRect(int visRow, int col) const {
        return {gridArea.x + col * (cellW + colGap), gridArea.y + visRow * (cellH + rowGap), cellW, cellH};
    }
};

ui::Rect resultButton(int choice) {
    if (kExpandedArena) return {kW / 2 + 22 + choice * 232, kH / 2 + 152, 214, 60};
    return {kW / 2 + (choice ? 20 : -250), 620, 230, 58};
}

ui::Rect trapChoiceButton(int count, int choice) {
    const bool single = kExpandedArena && count == 1;
    return {kW / 2 + (choice ? 20 : -330), single ? 560 : (kExpandedArena ? 598 : 742), 310, single ? 64 : 60};
}

ui::Rect trapPromptCardRect(int eligCount, int idx) {
    if (kExpandedArena && eligCount == 1) return {kW / 2 - 251, 343, 152, 200};
    if (kExpandedArena) {
        const int panelWidth = eligCount == 2 ? 920 : 1100;
        return {(kW - panelWidth) / 2 + 50 + idx * 180, 326, 164, 234};
    }
    const ui::Rect box{kW / 2 - 440, 168, 880, 664};
    const int cardW = (eligCount >= 3) ? 246 : 264;
    const int cardH = (eligCount >= 3) ? 352 : 378;
    const int gap = (eligCount >= 3) ? 22 : 28;
    const int totalW = eligCount * cardW + std::max(0, eligCount - 1) * gap;
    const int startX = box.x + (box.w - totalW) / 2;
    const int cardY = (eligCount >= 3) ? (box.y + 170) : (box.y + 158);
    return {startX + idx * (cardW + gap), cardY, cardW, cardH};
}

ui::Rect duelAbilityBtnRect(const DuelLayout& L) {
    if (kExpandedArena) return {1100, 547, 300, 38};
    return {L.sidebar.x + 20, L.sidebar.y + 572, L.sidebar.w - 40, 38};
}

} // namespace

void TcgUi::openMainMenu(const TcgProfile& profile,
                         int currentGold,
                         const std::string& playerName,
                         uint32_t seed,
                         const std::string& p2pRoomCode) {
    profile_ = profile;
    gold_ = currentGold;
    playerName_ = playerName.empty() ? tcgText("Jogador") : playerName;
    p2pRoomCode_ = p2pRoomCode;
    rngState_ = (seed != 0u) ? seed : 0x54434755u;
    quickAlbumOnly_ = false;
    exitRequested_ = false;
    duelPaused_ = false;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    menuFocusIdx_ = 0;
    duelExpansion_ = {1, 0, 0};
    menuCarouselFocused_ = false;
    supportRequested_ = false;
    supportAmountOpen_ = false;
    supportHoverBtn_ = -1;
    lobbyCarouselIdx_ = 0;
    carouselSlideRemaining_ = 0.0f;
    lobbyCarouselTimer_ = 0.0f;
    unavailableModalKind_ = 0;
    screen_ = TcgScreen::MainMenu;

    const auto& cat = TcgCatalog::shared();
    const char* prevEnv = std::getenv("PSBOX_TCG_PREVIEW_ALL");
    previewAllMode_ = (prevEnv && prevEnv[0] == '1');
    if (previewAllMode_) {
        cat.ensureStarterDeckGranted(profile_);
        for (const auto& c : cat.cards()) {
            cat.addCardToCollection(profile_, {c.id, false, false}, 1);
            cat.addCardToCollection(profile_, {c.id, true, false}, 1);
            if (c.hasFullArt && !c.isBasicEnergy()) {
                cat.addCardToCollection(profile_, {c.id, false, true}, 1);
            }
        }
        showNotice(tcgText("Modo Revisão Ativo (100/100 liberadas só em memória — save intacto)!"), 4.5f);
    } else if (cat.ensureStarterDeckGranted(profile_)) {
        markProfileDirty();
        showNotice(tcgText("Deck Inicial 'Chama da Aurora' (30 cartas) recebido gratuitamente!"), 4.0f);
    }
}

void TcgUi::openQuickAlbumAndDeck(const TcgProfile& profile,
                                  int currentGold,
                                  const std::string& playerName) {
    profile_ = profile;
    gold_ = currentGold;
    playerName_ = playerName.empty() ? tcgText("Jogador") : playerName;
    quickAlbumOnly_ = true;
    exitRequested_ = false;
    duelPaused_ = false;
    unavailableModalKind_ = 0;

    openDeckBuilderScreen();
    const auto& cat = TcgCatalog::shared();
    const char* prevEnv = std::getenv("PSBOX_TCG_PREVIEW_ALL");
    previewAllMode_ = (prevEnv && prevEnv[0] == '1');
    if (previewAllMode_) {
        cat.ensureStarterDeckGranted(profile_);
        for (const auto& c : cat.cards()) {
            cat.addCardToCollection(profile_, {c.id, false, false}, 1);
            cat.addCardToCollection(profile_, {c.id, true, false}, 1);
            if (c.hasFullArt && !c.isBasicEnergy()) {
                cat.addCardToCollection(profile_, {c.id, false, true}, 1);
            }
        }
        showNotice(tcgText("Modo Revisão Ativo (100/100 no Álbum sem alterar seu save)!"), 4.5f);
    } else if (cat.ensureStarterDeckGranted(profile_)) {
        markProfileDirty();
        showNotice(tcgText("Deck Inicial 'Chama da Aurora' (30 cartas) recebido!"), 3.5f);
    }
}

void TcgUi::openBoosterShopScreen() {
    if (quickAlbumOnly_) return; // Start Menu quick access strictly forbids Booster Shop!
    screen_ = TcgScreen::BoosterShop;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    boosterPhase_ = BoosterPhase::Idle;
    boosterFocusBtn_ = 0;
    boosterRevealFocusIdx_ = 0;
    boosterAnimSec_ = 0.0f;
    lastPack_.clear();
    revealedCards_.clear();
    noticeText_.clear();
    noticeTimer_ = 0.0f;
}

void TcgUi::openDeckBuilderScreen() {
    screen_ = TcgScreen::DeckBuilder;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    albumDeckPickerMode_ = false;
    deckElementFilter_ = -1;
    deckFocusIdx_ = 0;
    deckScrollRow_ = 0;
    noticeText_.clear();
    noticeTimer_ = 0.0f;
}

void TcgUi::openAlbumScreen() {
    screen_ = TcgScreen::Album;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    albumDeckPickerMode_ = false;
    albumCatalogFilter_ = AlbumCatalogFilter::All;
    albumElementFilter_ = -1;
    albumFocusIdx_ = 0;
    albumScrollRow_ = 0;
    noticeText_.clear();
    noticeTimer_ = 0.0f;
}

void TcgUi::openAlbumForDeckPicker() {
    screen_ = TcgScreen::Album;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    albumDeckPickerMode_ = true;
    albumCatalogFilter_ = AlbumCatalogFilter::Owned;
    albumElementFilter_ = -1;
    albumFocusIdx_ = 0;
    albumScrollRow_ = 0;
    showNotice(tcgText("Selecione cartas possuídas para adicionar ao Deck Ativo!"), 2.8f);
}

bool TcgUi::performDuelMove(DuelMove move, int first, int second) {
    const bool accepted = executeDuelMove(engine_, move, first, second);
    if (accepted && recordingDuel_ && duelReplay_.items().size() <= 4096) {
        auto row = json::Value::array();
        row.push(static_cast<int>(move));
        row.push(first);
        row.push(second);
        duelReplay_.push(std::move(row));
    }
    return accepted;
}

bool TcgUi::startDuelNow(TcgAiTier tier, uint32_t seed) {
    if (quickAlbumOnly_) return false; // Start Menu quick access strictly forbids Duels!
    const auto& cat = TcgCatalog::shared();
    cat.ensureStarterDeckGranted(profile_);
    if (profile_.decks.empty()) return false;
    const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    const TcgDeck& playerDeck = profile_.decks[static_cast<size_t>(dIdx)];

    std::string reason;
    if (!cat.validateDeck(playerDeck, profile_, reason)) {
        showNotice(tcgText("Deck inválido: ") + reason, 3.8f);
        return false;
    }

    const TcgDeck aiDeck = cat.buildAiDeck(tier);
    duelGoldAwarded_ = 0;
    const uint32_t serverSeed = kExpandedArena && beginVerifiedDuel ? beginVerifiedDuel(tier, playerDeck) : 0;
    recordingDuel_ = serverSeed != 0;
    duelReplay_ = json::Value::array();
    const uint32_t useSeed = recordingDuel_ ? serverSeed : seed != 0u ? seed : (rngState_ ^ 0x9E3779B9u);
    rngState_ = useSeed + 1013904223u;
    if (!engine_.startDuel(cat, playerDeck, aiDeck, playerName_, tier, useSeed)) {
        showNotice(tcgText("Erro ao iniciar duelo TCG."), 3.0f);
        return false;
    }

    if (kExpandedArena) engine_.enableTurnStages();
    showDuelHistory_ = false;
    selectedAiTier_ = tier;
    screen_ = TcgScreen::DuelArena;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    duelMode_ = DuelInputMode::BrowseHand;
    duelHandIdx_ = 0;
    duelBoardSlot_ = 0;
    duelTargetSlot_ = 0;
    pendingHandCardIdx_ = -1;
    energyChoiceIdx_ = 0;
    trapChoiceBtn_ = 0;
    trapSelectedEligibleIdx_ = 0;
    duelHoverKind_ = DuelHoverKind::None;
    duelHoverSlot_ = -1;
    duelPaused_ = false;
    duelPauseIdx_ = 0;
    duelResultIdx_ = 0;
    duelResultRecorded_ = false;
    aiThinkTimer_ = 0.55f;
    noticeText_.clear();
    noticeTimer_ = 0.0f;

    resetDuelVisualState();
    consumeEngineVisualEvents(true);
    return true;
}

void TcgUi::resetDuelVisualState() {
    duelAnims_.clear();
    duelFloatingTexts_.clear();
    duelImpactRings_.clear();
    duelBanner_ = DuelBannerAnim{};
    for (auto& arr : slotShakeSec_) arr.fill(0.0f);
    pvShakeSec_.fill(0.0f);
    duelPhase_ = DuelPhase::Draw;
    duelDrawPhaseTimer_ = 0.65f;
}

std::string TcgUi::duelPhaseLabel() const {
    if (kExpandedArena) {
        if (engine_.stage() == TurnStage::Final) return tcgText("FINALIZAÇÃO");
        if (engine_.stage() == TurnStage::Combat) return tcgText("COMBATE");
        return tcgText("PRINCIPAL");
    }
    switch (duelPhase_) {
        case DuelPhase::Draw:   return tcgText("FASE DE COMPRA");
        case DuelPhase::Main:   return tcgText("FASE PRINCIPAL");
        case DuelPhase::Combat: return tcgText("FASE DE COMBATE");
        case DuelPhase::End:    return tcgText("FIM DE TURNO");
    }
    return tcgText("FASE PRINCIPAL");
}

bool TcgUi::isAutoPassPrimed() const {
    return screen_ == TcgScreen::DuelArena &&
           engine_.isActive() &&
           !engine_.isGameOver() &&
           !engine_.hasPendingTrapPrompt() &&
           !duelPaused_ &&
           engine_.activePlayer() == 0 &&
           (duelMode_ == DuelInputMode::BrowseHand || duelMode_ == DuelInputMode::BrowseBoard) &&
           !engine_.hasAnyPossibleAction(0);
}

bool TcgUi::hasActiveDuelAnimations() const {
    return !duelAnims_.empty() || !duelFloatingTexts_.empty() || !duelImpactRings_.empty();
}

void TcgUi::fastForwardDuelAnimations() {
    consumeEngineVisualEvents();
    duelAnims_.clear();
    duelFloatingTexts_.clear();
    duelImpactRings_.clear();
    duelBanner_.active = false;
    duelBanner_.elapsedSec = duelBanner_.durationSec;
    for (auto& arr : slotShakeSec_) arr.fill(0.0f);
    pvShakeSec_.fill(0.0f);
    duelDrawPhaseTimer_ = 0.0f;
    if (duelPhase_ == DuelPhase::Draw) {
        duelPhase_ = (duelMode_ == DuelInputMode::BrowseBoard || duelMode_ == DuelInputMode::SelectAttackTarget)
                         ? DuelPhase::Combat
                         : DuelPhase::Main;
    }
}

void TcgUi::triggerDuelBanner(const std::string& turnTitle,
                              const std::string& phaseLabel,
                              ui::Color accent,
                              float durationSec) {
    duelBanner_.turnTitle = turnTitle;
    duelBanner_.phaseLabel = phaseLabel;
    duelBanner_.accent = accent;
    duelBanner_.elapsedSec = 0.0f;
    duelBanner_.durationSec = std::max(0.45f, durationSec);
    duelBanner_.active = true;
}

void TcgUi::advanceHumanPhase() {
    if (engine_.activePlayer() != 0 || engine_.hasPendingTrapPrompt()) return;
    if (engine_.stage() == TurnStage::Final) {
        performDuelMove(DuelMove::EndTurn);
        aiThinkTimer_ = 0.55f;
        duelMode_ = DuelInputMode::BrowseHand;
        consumeEngineVisualEvents();
        checkAndAwardDuelResult();
        return;
    }
    performDuelMove(DuelMove::Stage);
    const bool combat = engine_.stage() == TurnStage::Combat;
    duelMode_ = combat ? DuelInputMode::BrowseBoard : DuelInputMode::BrowseHand;
    duelHoverKind_ = DuelHoverKind::None;
    setDuelPhase(combat ? DuelPhase::Combat : DuelPhase::End, true);
}

void TcgUi::setDuelPhase(DuelPhase phase, bool showBanner) {
    if (duelPhase_ == phase) return;
    duelPhase_ = phase;
    if (!showBanner || !engine_.isActive() || engine_.isGameOver()) return;
    const std::string turnTxt = (engine_.activePlayer() == 0)
                                    ? (tcgText("SEU TURNO • TURNO ") + std::to_string(engine_.turnNumber()))
                                    : (tcgText("TURNO DO OPONENTE • TURNO ") + std::to_string(engine_.turnNumber()));
    const ui::Color acc = (phase == DuelPhase::Combat)
                              ? kGold
                              : ((engine_.activePlayer() == 0) ? kEmerald : kDanger);
    triggerDuelBanner(turnTxt, duelPhaseLabel(), acc, 0.95f);
}

bool TcgUi::tryAutoPassIfNoActions() {
    if (!isAutoPassPrimed()) return false;
    if (kExpandedArena) { advanceHumanPhase(); return true; }
    duelPhase_ = DuelPhase::End;
    if (performDuelMove(DuelMove::EndTurn)) {
        aiThinkTimer_ = 0.55f;
        duelMode_ = DuelInputMode::BrowseHand;
        pendingHandCardIdx_ = -1;
        showNotice(tcgText("Sem ações possíveis — passando turno automaticamente."), 2.6f);
        consumeEngineVisualEvents();
        checkAndAwardDuelResult();
        return true;
    }
    return false;
}

void TcgUi::consumeEngineVisualEvents(bool openingDeal) {
    if (!engine_.isActive()) return;
    const auto events = engine_.consumeVisualEvents();
    if (events.empty()) return;

    int drawStagger[2] = {0, 0};
    for (const auto& ev : events) {
        switch (ev.kind) {
            case TcgVisualEventKind::TurnStarted: {
                duelPhase_ = DuelPhase::Draw;
                duelDrawPhaseTimer_ = 0.65f;
                const bool isHuman = (ev.playerIdx == 0);
                if (kExpandedArena && isHuman) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    duelHoverKind_ = DuelHoverKind::None;
                    pendingHandCardIdx_ = -1;
                }
                const std::string turnTitle = isHuman
                                                  ? (tcgText("SEU TURNO • TURNO ") + std::to_string(std::max(1, ev.amount)))
                                                  : (tcgText("TURNO DO OPONENTE • TURNO ") + std::to_string(std::max(1, ev.amount)));
                triggerDuelBanner(turnTitle, kExpandedArena ? duelPhaseLabel() : tcgText("FASE DE COMPRA"), isHuman ? kEmerald : kDanger, 1.30f);
                break;
            }
            case TcgVisualEventKind::DrawCard: {
                const int p = (ev.playerIdx == 0) ? 0 : 1;
                DuelAnimItem item;
                if (kExpandedArena && openingDeal && p == 0) break;
                item.kind = DuelAnimKind::DrawFlight;
                item.playerIdx = p;
                item.srcSlot = -1;
                item.dstPlayerIdx = p;
                item.dstSlot = ev.dstSlot;
                item.cardKind = ev.cardKind;
                item.element = ev.element;
                item.cardId = ev.cardId;
                item.foil = ev.foil;
                item.fullArt = ev.fullArt;
                item.delaySec = static_cast<float>(drawStagger[p]++) * 0.055f;
                item.durationSec = 0.36f;
                duelAnims_.push_back(std::move(item));
                break;
            }
            case TcgVisualEventKind::PlayToBoard: {
                DuelAnimItem item;
                item.kind = DuelAnimKind::PlayFlight;
                item.playerIdx = ev.playerIdx;
                item.srcSlot = ev.srcSlot; // -1 = Revive from Graveyard!
                item.dstPlayerIdx = ev.dstPlayerIdx;
                item.dstSlot = ev.dstSlot;
                item.cardKind = ev.cardKind;
                item.element = ev.element;
                item.cardId = ev.cardId;
                item.foil = ev.foil;
                item.fullArt = ev.fullArt;
                item.durationSec = 0.42f;
                duelAnims_.push_back(std::move(item));

                DuelImpactRing ring;
                ring.playerIdx = ev.dstPlayerIdx;
                ring.slot = (ev.cardKind == TcgCardKind::Creature) ? ev.dstSlot : -1;
                ring.color = elementVisual(ev.element).color;
                ring.delaySec = 0.32f;
                ring.durationSec = 0.40f;
                duelImpactRings_.push_back(std::move(ring));

                if (ev.playerIdx == 0) {
                    duelPhase_ = DuelPhase::Main;
                    duelDrawPhaseTimer_ = 0.0f;
                }
                break;
            }
            case TcgVisualEventKind::AttachEnergy:
            case TcgVisualEventKind::AddFreeEnergy: {
                DuelAnimItem item;
                item.kind = DuelAnimKind::EnergyOrb;
                item.reserveDestination = ev.kind == TcgVisualEventKind::AddFreeEnergy;
                item.energyFromHand = ev.energyFromHand;
                item.playerIdx = ev.playerIdx;
                item.srcSlot = ev.srcSlot;
                item.dstPlayerIdx = ev.dstPlayerIdx;
                item.dstSlot = ev.dstSlot;
                item.amount = ev.amount;
                item.cardKind = TcgCardKind::Energy;
                item.element = ev.element;
                item.cardId = ev.cardId;
                item.durationSec = 0.38f;
                duelAnims_.push_back(std::move(item));
                if (ev.playerIdx == 0 && duelPhase_ == DuelPhase::Draw) {
                    duelPhase_ = DuelPhase::Main;
                    duelDrawPhaseTimer_ = 0.0f;
                }
                break;
            }
            case TcgVisualEventKind::SpellCast: {
                DuelAnimItem item;
                item.kind = DuelAnimKind::SpellRipple;
                item.playerIdx = ev.playerIdx;
                item.srcSlot = ev.srcSlot;
                item.dstPlayerIdx = ev.dstPlayerIdx;
                item.dstSlot = ev.dstSlot;
                item.cardKind = TcgCardKind::Spell;
                item.element = ev.element;
                item.cardId = ev.cardId;
                item.foil = ev.foil;
                item.fullArt = ev.fullArt;
                item.durationSec = 0.54f;
                duelAnims_.push_back(std::move(item));

                DuelImpactRing ring;
                ring.playerIdx = ev.dstPlayerIdx;
                ring.slot = ev.dstSlot;
                ring.color = elementVisual(ev.element).light;
                ring.delaySec = 0.16f;
                ring.durationSec = 0.48f;
                duelImpactRings_.push_back(std::move(ring));

                if (ev.playerIdx == 0) {
                    duelPhase_ = DuelPhase::Main;
                    duelDrawPhaseTimer_ = 0.0f;
                }
                break;
            }
            case TcgVisualEventKind::TrapTriggered: {
                DuelAnimItem item;
                item.kind = DuelAnimKind::TrapBurst;
                item.playerIdx = ev.playerIdx;
                item.srcSlot = ev.srcSlot;
                item.dstPlayerIdx = ev.dstPlayerIdx;
                item.dstSlot = ev.dstSlot;
                item.cardKind = TcgCardKind::Trap;
                item.element = ev.element;
                item.cardId = ev.cardId;
                item.durationSec = 0.56f;
                duelAnims_.push_back(std::move(item));

                DuelImpactRing ring;
                ring.playerIdx = ev.dstPlayerIdx;
                ring.slot = ev.dstSlot;
                ring.color = kGold;
                ring.delaySec = 0.10f;
                ring.durationSec = 0.50f;
                duelImpactRings_.push_back(std::move(ring));
                break;
            }
            case TcgVisualEventKind::AbilityActivated: {
                DuelAnimItem item;
                item.kind = DuelAnimKind::AbilityBurst;
                item.playerIdx = ev.playerIdx;
                item.srcSlot = ev.srcSlot;
                item.dstPlayerIdx = ev.dstPlayerIdx;
                item.dstSlot = ev.dstSlot;
                item.cardKind = ev.cardKind;
                item.element = ev.element;
                item.cardId = ev.cardId;
                item.durationSec = 0.50f;
                duelAnims_.push_back(std::move(item));

                DuelImpactRing ring;
                ring.playerIdx = ev.playerIdx;
                ring.slot = ev.srcSlot;
                ring.color = kBorderFocus;
                ring.delaySec = 0.04f;
                ring.durationSec = 0.46f;
                duelImpactRings_.push_back(std::move(ring));
                break;
            }
            case TcgVisualEventKind::AttackDeclare: {
                DuelAnimItem item;
                item.kind = DuelAnimKind::AttackLunge;
                item.playerIdx = ev.playerIdx;
                item.srcSlot = ev.srcSlot;
                item.dstPlayerIdx = ev.dstPlayerIdx;
                item.dstSlot = ev.dstSlot;
                item.amount = ev.amount;
                item.cardKind = TcgCardKind::Creature;
                item.element = ev.element;
                item.cardId = ev.cardId;
                item.foil = ev.foil;
                item.fullArt = ev.fullArt;
                item.durationSec = 0.46f;
                duelAnims_.push_back(std::move(item));

                duelDrawPhaseTimer_ = 0.0f;
                if (duelPhase_ != DuelPhase::Combat) {
                    setDuelPhase(DuelPhase::Combat, true);
                }
                break;
            }
            case TcgVisualEventKind::CombatHit: {
                const int dp = (ev.dstPlayerIdx == 0) ? 0 : 1;
                if (ev.dstSlot >= 0 && ev.dstSlot < 4) {
                    slotShakeSec_[static_cast<size_t>(dp)][static_cast<size_t>(ev.dstSlot)] = 0.30f;
                }
                DuelFloatingText ft;
                ft.playerIdx = dp;
                ft.slot = ev.dstSlot;
                ft.text = "-" + std::to_string(std::max(0, ev.amount));
                ft.color = kDanger;
                ft.delaySec = 0.14f;
                ft.durationSec = 1.05f;
                duelFloatingTexts_.push_back(std::move(ft));

                DuelImpactRing ring;
                ring.playerIdx = dp;
                ring.slot = ev.dstSlot;
                ring.color = kDanger;
                ring.delaySec = 0.14f;
                ring.durationSec = 0.42f;
                duelImpactRings_.push_back(std::move(ring));
                break;
            }
            case TcgVisualEventKind::PlayerDamaged: {
                const int dp = (ev.dstPlayerIdx == 0) ? 0 : 1;
                pvShakeSec_[static_cast<size_t>(dp)] = 0.32f;
                DuelFloatingText ft;
                ft.playerIdx = dp;
                ft.slot = -1;
                ft.text = "-" + std::to_string(std::max(0, ev.amount)) + tcgText(" PV");
                ft.color = kDanger;
                ft.delaySec = (ev.srcSlot >= 0) ? 0.14f : 0.02f;
                ft.durationSec = 1.10f;
                duelFloatingTexts_.push_back(std::move(ft));

                DuelImpactRing ring;
                ring.playerIdx = dp;
                ring.slot = -1;
                ring.color = kDanger;
                ring.delaySec = (ev.srcSlot >= 0) ? 0.14f : 0.02f;
                ring.durationSec = 0.46f;
                duelImpactRings_.push_back(std::move(ring));
                break;
            }
            case TcgVisualEventKind::PlayerHealed: {
                const int dp = (ev.dstPlayerIdx == 0) ? 0 : 1;
                DuelFloatingText ft;
                ft.playerIdx = dp;
                ft.slot = -1;
                ft.text = "+" + std::to_string(std::max(0, ev.amount)) + tcgText(" PV");
                ft.color = kEmerald;
                ft.delaySec = 0.04f;
                ft.durationSec = 1.05f;
                duelFloatingTexts_.push_back(std::move(ft));

                DuelImpactRing ring;
                ring.playerIdx = dp;
                ring.slot = -1;
                ring.color = kEmerald;
                ring.delaySec = 0.04f;
                ring.durationSec = 0.44f;
                duelImpactRings_.push_back(std::move(ring));
                break;
            }
            case TcgVisualEventKind::CreatureDestroyed: {
                DuelAnimItem item;
                item.kind = DuelAnimKind::DestroyFlight;
                item.playerIdx = ev.playerIdx;
                item.srcSlot = ev.srcSlot;
                item.dstPlayerIdx = ev.playerIdx;
                item.dstSlot = -1;
                item.amount = ev.amount;
                item.cardKind = TcgCardKind::Creature;
                item.element = ev.element;
                item.cardId = ev.cardId;
                item.foil = ev.foil;
                item.fullArt = ev.fullArt;
                item.delaySec = 0.18f;
                item.durationSec = 0.48f;
                duelAnims_.push_back(std::move(item));

                DuelImpactRing ring;
                ring.playerIdx = ev.playerIdx;
                ring.slot = ev.srcSlot;
                ring.color = ui::rgba(192, 132, 252);
                ring.delaySec = 0.16f;
                ring.durationSec = 0.48f;
                duelImpactRings_.push_back(std::move(ring));
                break;
            }
        }
    }
    if (kExpandedArena && engine_.stage() == TurnStage::Main && duelMode_ == DuelInputMode::BrowseHand && engine_.activePlayer() == 0 &&
        !engine_.isGameOver() && !engine_.hasPendingTrapPrompt() &&
        std::any_of(events.begin(), events.end(), [](const auto& event) {
            using K = TcgVisualEventKind;
            return event.playerIdx == 0 && (event.kind == K::PlayToBoard || event.kind == K::AttachEnergy ||
                   event.kind == K::AddFreeEnergy || event.kind == K::SpellCast);
        })) {
        for (int i = 0; i < static_cast<int>(engine_.player(0).hand.size()); ++i)
            if (engine_.canPlayCardFromHand(0, i)) return;
        for (int i = 0; i < 4; ++i) {
            if (engine_.canCreatureAttack(0, i) || engine_.canActivateCreatureAbility(0, i)) {
                duelBoardSlot_ = i;
                duelMode_ = DuelInputMode::BrowseBoard;
                duelHoverKind_ = DuelHoverKind::None;
                advanceHumanPhase();
                break;
            }
        }
    }
}

bool TcgUi::buyAndOpenOneBooster() {
    if (quickAlbumOnly_) return false;
    const auto& cat = TcgCatalog::shared();
    const int price = cat.balance().boosterPriceGold;
    if (gold_ < price) {
        showNotice(tcgText("Gold insuficiente! Precisa de ") + fmtDots(price) + tcgText(" Gold."), 3.0f);
        return false;
    }

    if (onlineBooster) {
        auto pack = onlineBooster();
        if (pack.empty()) {
            showNotice(tcgText("Compra de booster não confirmada pelo servidor."));
            return false;
        }
        lastPack_ = std::move(pack);
    } else {
        gold_ -= price;
        queueGoldDelta(-price, tcgText("PSBox TCG: Booster Set #01"));
        lastPack_ = cat.openBoosterPack(profile_, rngState_);
        markProfileDirty();
    }
    revealedCards_.assign(lastPack_.size(), false);
    boosterPhase_ = BoosterPhase::PackShake;
    zoomMode_ = CardZoomMode::Off;
    boosterAnimSec_ = 0.0f;
    boosterFocusBtn_ = 0;
    boosterRevealFocusIdx_ = 0;
    return true;
}

void TcgUi::fastForwardBoosterAnimations() {
    if (boosterPhase_ == BoosterPhase::PackShake ||
        boosterPhase_ == BoosterPhase::PackOpen ||
        boosterPhase_ == BoosterPhase::PackDeal) {
        boosterPhase_ = BoosterPhase::CardReveal;
        boosterAnimSec_ = 0.0f;
        boosterRevealFocusIdx_ = 0;
    }
}

void TcgUi::revealAllBoosterCards() {
    fastForwardBoosterAnimations();
    for (size_t i = 0; i < revealedCards_.size(); ++i) {
        revealedCards_[i] = true;
    }
}

bool TcgUi::isRevelarTodasVisible() const {
    if (screen_ != TcgScreen::BoosterShop || boosterPhase_ != BoosterPhase::CardReveal) {
        return false;
    }
    return std::any_of(revealedCards_.begin(), revealedCards_.end(), [](bool b) { return !b; });
}

bool TcgUi::consumeExitRequest() {
    const bool r = exitRequested_;
    exitRequested_ = false;
    return r;
}

bool TcgUi::consumeProfileDirty(TcgProfile& outProfile) {
    if (!profileDirty_) return false;
    profileDirty_ = false;
    outProfile = profile_;
    return true;
}

bool TcgUi::consumeGoldDelta(int& outDelta, std::string& outDescription) {
    if (pendingGoldOps_.empty()) return false;
    outDelta = pendingGoldOps_.front().delta;
    outDescription = pendingGoldOps_.front().description;
    pendingGoldOps_.erase(pendingGoldOps_.begin());
    return true;
}

void TcgUi::showNotice(const std::string& msg, float seconds) {
    noticeText_ = msg;
    noticeTimer_ = seconds;
}

void TcgUi::queueGoldDelta(int delta, const std::string& desc) {
    if (previewAllMode_) return;
    pendingGoldOps_.push_back(PendingGoldOp{delta, desc});
}

void TcgUi::markProfileDirty() {
    if (previewAllMode_) return;
    profileDirty_ = true;
}

void TcgUi::showCheckoutUnavailable() {
    showNotice(tcgText("Não foi possível abrir o checkout."));
}

void TcgUi::notifySupportBrowserResult(bool opened) {
    showNotice(opened ? tcgText("Checkout aberto no navegador! O Gold cairá automaticamente após a confirmação.")
                      : tcgText("Não foi possível abrir o navegador externo."),
               opened ? 5.0f : 4.0f);
}

void TcgUi::showExternalNotice(const std::string& msg, float durationSec) {
    showNotice(msg, durationSec);
}

bool TcgUi::consumeSupportRequest() {
    return std::exchange(supportRequested_, false);
}

void TcgUi::moveCarousel(int direction) {
    carouselDirection_ = direction;
    lobbyCarouselIdx_ = (lobbyCarouselIdx_ + direction + kLobbyCarouselSlides) % kLobbyCarouselSlides;
    lobbyCarouselTimer_ = 0.0f;
    carouselSlideRemaining_ = kCarouselSlideSec;
}

void TcgUi::activateCarouselSlide(int slideIdx) {
    if (slideIdx == 1) {
        supportAmountOpen_ = true;
        supportAmountMinor_ = 100;
        supportStepIndex_ = 0;
        supportHoverBtn_ = -1;
        return;
    }
    openBoosterShopScreen();
}

void TcgUi::triggerMainMenuAction(int actionIdx) {
    switch (actionIdx) {
        case 0:
            startDuelNow(selectedAiTier_);
            break;
        case 1:
            unavailableModalKind_ = 1;
            showNotice(tcgText("Duelo Local (2 jogadores) indisponível nesta versão."), 3.2f);
            break;
        case 2:
            unavailableModalKind_ = 2;
            if (!p2pRoomCode_.empty()) {
                showNotice(tcgText("Duelo Online indisponível (Sala P2P ") + p2pRoomCode_ + tcgText(" sem transporte de rede)."), 3.4f);
            } else {
                showNotice(tcgText("Duelo Online indisponível nesta versão."), 3.2f);
            }
            break;
        case 3:
            openBoosterShopScreen();
            break;
        case 4:
            openDeckBuilderScreen();
            break;
        case 5:
            openAlbumScreen();
            break;
        case 6:
        default:
            exitRequested_ = true;
            break;
    }
}

void TcgUi::checkAndAwardDuelResult() {
    if (!engine_.isActive() || !engine_.isGameOver() || duelResultRecorded_) return;
    duelResultRecorded_ = true;
    const auto& cat = TcgCatalog::shared();
    const bool online = bool(finishVerifiedDuel);
    const int verified = online && recordingDuel_ ? finishVerifiedDuel(duelReplay_) : 0;
    if (engine_.winner() == 0) {
        profile_.wins += 1;
        const int reward = online ? verified : cat.balance().winGoldFor(engine_.aiTier());
        duelGoldAwarded_ = reward;
        if (!online) gold_ += reward;
        if (!online) queueGoldDelta(reward, tcgText("Vitória PSBox TCG (") + std::string(aiTierLabel(engine_.aiTier())) + ")");
        if (reward > 0) showNotice(tcgText("Vitória no PSBox TCG! +") + std::to_string(reward) + tcgText(" Gold!"), 4.0f);
    } else {
        profile_.losses += 1;
    }
    markProfileDirty();
}

void TcgUi::update(float dtSeconds) {
    if (dtSeconds <= 0.0f) return;
    menuAnimSec_ += dtSeconds;

    if (noticeTimer_ > 0.0f) {
        noticeTimer_ = std::max(0.0f, noticeTimer_ - dtSeconds);
        if (noticeTimer_ <= 0.0f) noticeText_.clear();
    }

    if (screen_ == TcgScreen::MainMenu && unavailableModalKind_ == 0) {
        if (!menuCarouselFocused_ && menuFocusIdx_ < 3) {
            const float blend = std::min(1.0f, dtSeconds * 13.0f);
            for (int i = 0; i < 3; ++i) {
                const float target = i == menuFocusIdx_ ? 1.0f : 0.0f;
                duelExpansion_[i] += (target - duelExpansion_[i]) * blend;
                if (std::abs(target - duelExpansion_[i]) < 0.001f) duelExpansion_[i] = target;
            }
        }
        if (!supportAmountOpen_) {
            lobbyCarouselTimer_ += dtSeconds;
            carouselSlideRemaining_ = std::max(0.0f, carouselSlideRemaining_ - dtSeconds);
            if (lobbyCarouselTimer_ >= kCarouselAutoAdvanceSec) {
                const float elapsed = lobbyCarouselTimer_;
                moveCarousel(1);
                lobbyCarouselTimer_ = std::fmod(elapsed, kCarouselAutoAdvanceSec);
                carouselSlideRemaining_ = std::max(0.0f, kCarouselSlideSec - lobbyCarouselTimer_);
            }
        }
    }

    if (screen_ == TcgScreen::BoosterShop && isBoosterAnimating()) {
        boosterAnimSec_ += dtSeconds;
        if (boosterPhase_ == BoosterPhase::PackShake && boosterAnimSec_ >= kBoosterShakeSec) {
            boosterAnimSec_ -= kBoosterShakeSec;
            boosterPhase_ = BoosterPhase::PackOpen;
        }
        if (boosterPhase_ == BoosterPhase::PackOpen && boosterAnimSec_ >= kBoosterOpenSec) {
            boosterAnimSec_ -= kBoosterOpenSec;
            boosterPhase_ = BoosterPhase::PackDeal;
        }
        if (boosterPhase_ == BoosterPhase::PackDeal && boosterAnimSec_ >= kBoosterDealSec) {
            boosterAnimSec_ = 0.0f;
            boosterPhase_ = BoosterPhase::CardReveal;
            boosterRevealFocusIdx_ = 0;
        }
    }

    if (screen_ == TcgScreen::DuelArena && engine_.isActive() && !duelPaused_) {
        // Consume any newly emitted engine visual events (from player, AI, or direct engine calls)
        consumeEngineVisualEvents();

        // Advance active animations, floating combat numbers, impact rings, and screen/slot shakes
        auto stepItems = [&](auto& vec) {
            for (auto& it : vec) {
                if (it.delaySec > 0.0f) {
                    const float rem = dtSeconds - it.delaySec;
                    it.delaySec = std::max(0.0f, it.delaySec - dtSeconds);
                    if (rem > 0.0f) it.elapsedSec += rem;
                } else {
                    it.elapsedSec += dtSeconds;
                }
            }
            vec.erase(std::remove_if(vec.begin(), vec.end(),
                                     [](const auto& it) { return it.delaySec <= 0.0f && it.elapsedSec >= it.durationSec; }),
                      vec.end());
        };
        stepItems(duelAnims_);
        stepItems(duelFloatingTexts_);
        stepItems(duelImpactRings_);

        for (auto& arr : slotShakeSec_) {
            for (float& s : arr) s = std::max(0.0f, s - dtSeconds);
        }
        for (float& s : pvShakeSec_) s = std::max(0.0f, s - dtSeconds);

        if (duelBanner_.active) {
            duelBanner_.elapsedSec += dtSeconds;
            if (duelBanner_.elapsedSec >= duelBanner_.durationSec) {
                duelBanner_.active = false;
            }
        }

        if (duelPhase_ == DuelPhase::Draw && duelDrawPhaseTimer_ > 0.0f) {
            duelDrawPhaseTimer_ -= dtSeconds;
            if (duelDrawPhaseTimer_ <= 0.0f && !engine_.isGameOver()) {
                setDuelPhase(DuelPhase::Main, engine_.activePlayer() == 0);
            }
        }

        if (engine_.isGameOver()) {
            checkAndAwardDuelResult();
            return;
        }
        if (kExpandedArena && engine_.activePlayer() == 0 && engine_.stage() == TurnStage::Combat &&
            !engine_.hasPendingTrapPrompt() && !hasActiveDuelAnimations() && !engine_.hasReadyAttacker()) {
            advanceHumanPhase();
        }
        // Never step AI while a Human Trap prompt or Card Zoom inspection is active!
        if (engine_.activePlayer() == 1 && !engine_.hasPendingTrapPrompt() && zoomMode_ == CardZoomMode::Off) {
            aiThinkTimer_ -= dtSeconds;
            if (aiThinkTimer_ <= 0.0f) {
                performDuelMove(DuelMove::AiStep);
                consumeEngineVisualEvents();
                aiThinkTimer_ = 0.52f;
                clampDuelSelection();
                checkAndAwardDuelResult();
                if (engine_.hasPendingTrapPrompt()) {
                    trapChoiceBtn_ = 0;
                    trapSelectedEligibleIdx_ = 0;
                }
            }
        }
    }
}

std::vector<TcgUi::AlbumRowEntry> TcgUi::buildDeckOwnedEntries() const {
    const auto& cat = TcgCatalog::shared();
    std::vector<AlbumRowEntry> out;
    if (profile_.decks.empty()) return out;
    const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    const auto& dk = profile_.decks[static_cast<size_t>(dIdx)];

    std::map<TcgCardVariantKey, int> grouped;
    for (const auto& ck : dk.cards) {
        grouped[ck]++;
    }
    for (const auto& [vk, inDeck] : grouped) {
        if (inDeck <= 0) continue;
        const TcgCardDef* def = cat.findCard(vk.cardId);
        if (!def) continue;
        if (deckElementFilter_ >= 0 && static_cast<int>(def->element) != deckElementFilter_) continue;
        const int owned = cat.ownedCount(profile_, vk);
        out.push_back({vk.cardId, vk.foil, vk.fullArt, owned, inDeck});
    }
    auto kindOrder = [](TcgCardKind k) {
        switch (k) {
            case TcgCardKind::Creature:  return 0;
            case TcgCardKind::Equipment: return 1;
            case TcgCardKind::Spell:     return 2;
            case TcgCardKind::Field:     return 3;
            case TcgCardKind::Trap:      return 4;
            case TcgCardKind::Energy:    return 5;
        }
        return 6;
    };
    std::sort(out.begin(), out.end(), [&](const AlbumRowEntry& a, const AlbumRowEntry& b) {
        const TcgCardDef* da = cat.findCard(a.cardId);
        const TcgCardDef* db = cat.findCard(b.cardId);
        if (da && db && da->kind != db->kind) return kindOrder(da->kind) < kindOrder(db->kind);
        if (a.cardId != b.cardId) return a.cardId < b.cardId;
        if (a.fullArt != b.fullArt) return a.fullArt > b.fullArt;
        return a.foil > b.foil;
    });
    return out;
}

std::vector<TcgUi::AlbumCatalogEntry> TcgUi::buildAlbumCatalogEntries() const {
    const auto& cat = TcgCatalog::shared();
    std::vector<AlbumCatalogEntry> out;
    for (const auto& def : cat.cards()) {
        if (albumElementFilter_ >= 0 && static_cast<int>(def.element) != albumElementFilter_) continue;
        AlbumCatalogEntry row;
        row.cardId = def.id;
        row.ownedNormal = cat.ownedCount(profile_, {def.id, false, false});
        row.ownedFoil = cat.ownedCount(profile_, {def.id, true, false});
        row.ownedFullArt = def.hasFullArt ? cat.ownedCount(profile_, {def.id, false, true}) : 0;
        const int total = row.totalOwned();
        if (albumCatalogFilter_ == AlbumCatalogFilter::Missing && total > 0) continue;
        if (albumCatalogFilter_ == AlbumCatalogFilter::Owned && total == 0) continue;
        out.push_back(std::move(row));
    }
    return out;
}

void TcgUi::clampDeckSelection(const std::vector<AlbumRowEntry>& entries) {
    if (entries.empty()) {
        deckFocusIdx_ = 0;
        deckScrollRow_ = 0;
        return;
    }
    deckFocusIdx_ = std::clamp(deckFocusIdx_, 0, static_cast<int>(entries.size()) - 1);
    const int row = deckFocusIdx_ / AlbumLayout::kCols;
    const int totalRows = (static_cast<int>(entries.size()) + AlbumLayout::kCols - 1) / AlbumLayout::kCols;
    const int maxScroll = std::max(0, totalRows - AlbumLayout::kVisRows);
    if (row < deckScrollRow_) deckScrollRow_ = row;
    if (row >= deckScrollRow_ + AlbumLayout::kVisRows) deckScrollRow_ = row - AlbumLayout::kVisRows + 1;
    deckScrollRow_ = std::clamp(deckScrollRow_, 0, maxScroll);
}

void TcgUi::clampAlbumSelection(const std::vector<AlbumCatalogEntry>& entries) {
    if (entries.empty()) {
        albumFocusIdx_ = 0;
        albumScrollRow_ = 0;
        return;
    }
    albumFocusIdx_ = std::clamp(albumFocusIdx_, 0, static_cast<int>(entries.size()) - 1);
    const int row = albumFocusIdx_ / AlbumCatalogLayout::kCols;
    const int totalRows = (static_cast<int>(entries.size()) + AlbumCatalogLayout::kCols - 1) / AlbumCatalogLayout::kCols;
    const int maxScroll = std::max(0, totalRows - AlbumCatalogLayout::kVisRows);
    if (row < albumScrollRow_) albumScrollRow_ = row;
    if (row >= albumScrollRow_ + AlbumCatalogLayout::kVisRows) albumScrollRow_ = row - AlbumCatalogLayout::kVisRows + 1;
    albumScrollRow_ = std::clamp(albumScrollRow_, 0, maxScroll);
}

void TcgUi::clampDuelSelection() {
    const auto& hum = engine_.player(0);
    if (hum.hand.empty()) {
        duelHandIdx_ = 0;
    } else {
        duelHandIdx_ = std::clamp(duelHandIdx_, 0, static_cast<int>(hum.hand.size()) - 1);
    }
    duelBoardSlot_ = std::clamp(duelBoardSlot_, 0, 3);
}

void TcgUi::beginPlayingHandCard(int handIdx) {
    const auto& cat = TcgCatalog::shared();
    const auto& hum = engine_.player(0);
    if (handIdx < 0 || handIdx >= static_cast<int>(hum.hand.size())) return;
    std::string reason;
    if (!engine_.canPlayCardFromHand(0, handIdx, &reason)) {
        showNotice(reason.empty() ? tcgText("Não é possível jogar esta carta agora.") : reason, 2.6f);
        return;
    }
    const TcgCardDef* def = cat.findCard(hum.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def) return;

    if (def->kind == TcgCardKind::Energy) {
        pendingHandCardIdx_ = handIdx;
        duelMode_ = DuelInputMode::EnergyChoice;
        energyChoiceIdx_ = engine_.hasAnyFriendlyCreature(0) ? 0 : 1;
        return;
    }
    if (def->kind == TcgCardKind::Creature) {
        performDuelMove(DuelMove::Summon, handIdx);
        clampDuelSelection();
        checkAndAwardDuelResult();
        return;
    }
    if (def->kind == TcgCardKind::Field) {
        performDuelMove(DuelMove::Field, handIdx);
        clampDuelSelection();
        return;
    }
    if (def->kind == TcgCardKind::Trap) {
        performDuelMove(DuelMove::Trap, handIdx);
        clampDuelSelection();
        return;
    }
    if (def->kind == TcgCardKind::Equipment) {
        pendingHandCardIdx_ = handIdx;
        duelMode_ = DuelInputMode::SelectFriendlySlot;
        duelTargetSlot_ = 0;
        for (int s = 0; s < 4; ++s) {
            if (engine_.canEquipOnCreature(0, handIdx, s)) { duelTargetSlot_ = s; break; }
        }
        return;
    }
    if (def->kind == TcgCardKind::Spell) {
        if (def->effectId == TcgEffectId::SpellHealCreature ||
            def->effectId == TcgEffectId::SpellBuffCreature ||
            def->effectId == TcgEffectId::SpellTransferEnergy) {
            pendingHandCardIdx_ = handIdx;
            duelMode_ = DuelInputMode::SelectFriendlySlot;
            duelTargetSlot_ = 0;
            if (def->effectId == TcgEffectId::SpellTransferEnergy) {
                int bestSlot = -1;
                int fewestEnergies = 999;
                for (int s = 0; s < 4; ++s) {
                    if (!hum.creatures[static_cast<size_t>(s)].has_value()) continue;
                    const int cnt = static_cast<int>(hum.creatures[static_cast<size_t>(s)]->attachedEnergies.size());
                    if (cnt < fewestEnergies) {
                        fewestEnergies = cnt;
                        bestSlot = s;
                    }
                }
                if (bestSlot >= 0) duelTargetSlot_ = bestSlot;
            } else {
                for (int s = 0; s < 4; ++s) {
                    if (hum.creatures[static_cast<size_t>(s)].has_value()) { duelTargetSlot_ = s; break; }
                }
            }
            return;
        }
        if (def->effectId == TcgEffectId::SpellDamageCreature ||
            def->effectId == TcgEffectId::SpellFreezeEnemy ||
            def->effectId == TcgEffectId::SpellDestroyWeakCreature) {
            pendingHandCardIdx_ = handIdx;
            duelMode_ = DuelInputMode::SelectEnemySlot;
            duelTargetSlot_ = 0;
            const auto& opp = engine_.player(1);
            for (int s = 0; s < 4; ++s) {
                if (!opp.creatures[static_cast<size_t>(s)].has_value()) continue;
                if (def->effectId == TcgEffectId::SpellDestroyWeakCreature &&
                    opp.creatures[static_cast<size_t>(s)]->currentHp > def->effectParam) {
                    continue;
                }
                duelTargetSlot_ = s;
                break;
            }
            return;
        }
        performDuelMove(DuelMove::Spell, handIdx);
        clampDuelSelection();
        checkAndAwardDuelResult();
    }
}

void TcgUi::handleInput(const ui::NavInput& nav) {
    if (zoomMode_ != CardZoomMode::Off) {
        handleZoomInput(nav);
        return;
    }

    const auto& cat = TcgCatalog::shared();

    switch (screen_) {
        case TcgScreen::MainMenu: {
            if (supportAmountOpen_) {
                if (nav.back || nav.esc) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                } else if (!supportPilotCheckout_ && nav.up) supportStepIndex_ = (supportStepIndex_ + 1) % kSupportSteps.size();
                else if (!supportPilotCheckout_ && nav.down) supportStepIndex_ = (supportStepIndex_ + kSupportSteps.size() - 1) % kSupportSteps.size();
                else if (!supportPilotCheckout_ && (nav.left || nav.right)) {
                    const int delta = kSupportSteps[supportStepIndex_] * (nav.right ? 1 : -1);
                    supportAmountMinor_ = std::clamp(supportAmountMinor_ + delta, 100, 100000);
                } else if (nav.accept && supportCheckoutEnabled_ && gold_ >= 0) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                    supportRequested_ = true;
                }
                break;
            }
            if (unavailableModalKind_ != 0) {
                if (nav.accept || nav.back || nav.esc || nav.options) {
                    unavailableModalKind_ = 0;
                }
                break;
            }
            if (nav.l1) {
                moveCarousel(-1);
            } else if (nav.r1) {
                moveCarousel(1);
            } else if (nav.l2 || nav.r2 || (nav.triangle && !menuCarouselFocused_ && menuFocusIdx_ == 0)) {
                const int step = nav.l2 ? 2 : 1;
                selectedAiTier_ = static_cast<TcgAiTier>((static_cast<int>(selectedAiTier_) + step) % 3);
            } else if (nav.back || nav.esc) {
                exitRequested_ = true;
            } else if (menuCarouselFocused_) {
                if (nav.left) {
                    moveCarousel(-1);
                } else if (nav.right) {
                    moveCarousel(1);
                } else if (nav.down) {
                    menuCarouselFocused_ = false;
                } else if (nav.accept) {
                    activateCarouselSlide(lobbyCarouselIdx_);
                }
            } else {
                if (nav.up) {
                    if (menuFocusIdx_ <= 2) {
                        menuCarouselFocused_ = true;
                    } else if (menuFocusIdx_ == 6) {
                        menuFocusIdx_ = 5;
                    } else {
                        menuFocusIdx_ -= 3;
                    }
                } else if (nav.down) {
                    menuFocusIdx_ = menuFocusIdx_ < 3 ? menuFocusIdx_ + 3 : 6;
                } else if (nav.left || nav.right) {
                    const int row = menuFocusIdx_ < 3 ? 0 : 3;
                    const int count = row == 0 ? 3 : 4;
                    menuFocusIdx_ = row + (menuFocusIdx_ - row + (nav.right ? 1 : count - 1)) % count;
                } else if (nav.accept) {
                    triggerMainMenuAction(menuFocusIdx_);
                }
            }
            break;
        }

        case TcgScreen::BoosterShop: {
            if (boosterPhase_ == BoosterPhase::Idle) {
                if (nav.left || nav.right || nav.up || nav.down) {
                    boosterFocusBtn_ = 1 - boosterFocusBtn_;
                } else if (nav.back || nav.esc) {
                    screen_ = TcgScreen::MainMenu;
                } else if (nav.accept) {
                    if (boosterFocusBtn_ == 0) buyAndOpenOneBooster();
                    else screen_ = TcgScreen::MainMenu;
                }
            } else if (isBoosterAnimating()) {
                if (nav.accept || nav.triangle) {
                    fastForwardBoosterAnimations();
                } else if (nav.back || nav.esc) {
                    boosterPhase_ = BoosterPhase::Idle;
                    screen_ = TcgScreen::MainMenu;
                }
            } else if (boosterPhase_ == BoosterPhase::CardReveal) {
                const bool allRevealed = std::all_of(revealedCards_.begin(), revealedCards_.end(), [](bool b) { return b; });
                const int n = static_cast<int>(revealedCards_.size());
                if (nav.r3) {
                    tryCycleOrOpenZoom();
                } else if (nav.triangle && !allRevealed) {
                    revealAllBoosterCards();
                } else if (nav.accept) {
                    if (!allRevealed && n > 0) {
                        const int f = std::clamp(boosterRevealFocusIdx_, 0, n - 1);
                        if (!revealedCards_[static_cast<size_t>(f)]) {
                            revealedCards_[static_cast<size_t>(f)] = true;
                        } else {
                            for (int i = 0; i < n; ++i) {
                                if (!revealedCards_[static_cast<size_t>(i)]) {
                                    revealedCards_[static_cast<size_t>(i)] = true;
                                    boosterRevealFocusIdx_ = i;
                                    break;
                                }
                            }
                        }
                    } else {
                        if (boosterFocusBtn_ == 0) buyAndOpenOneBooster();
                        else {
                            boosterPhase_ = BoosterPhase::Idle;
                            screen_ = TcgScreen::MainMenu;
                        }
                    }
                } else if (!allRevealed && n > 0 && (nav.left || nav.right)) {
                    boosterRevealFocusIdx_ = (boosterRevealFocusIdx_ + (nav.right ? 1 : n - 1)) % n;
                } else if (allRevealed && n > 0 && (nav.up || nav.down)) {
                    boosterRevealFocusIdx_ = (boosterRevealFocusIdx_ + (nav.down ? 1 : n - 1)) % n;
                } else if (allRevealed && (nav.left || nav.right)) {
                    boosterFocusBtn_ = 1 - boosterFocusBtn_;
                } else if (nav.back || nav.esc) {
                    boosterPhase_ = BoosterPhase::Idle;
                    screen_ = TcgScreen::MainMenu;
                }
            }
            break;
        }

        case TcgScreen::DeckBuilder: {
            if (nav.r3) {
                tryCycleOrOpenZoom();
                break;
            }
            if (nav.l3) {
                openAlbumScreen();
                break;
            }
            if (nav.triangle) {
                openAlbumForDeckPicker();
                break;
            }
            if (nav.options) {
                deckElementFilter_ = (deckElementFilter_ + 2) % (kElementCount + 1) - 1;
                deckFocusIdx_ = 0;
                deckScrollRow_ = 0;
            } else if (nav.l2 || nav.r2) {
                if (!profile_.decks.empty()) {
                    const int n = static_cast<int>(profile_.decks.size());
                    profile_.activeDeckIdx = (profile_.activeDeckIdx + (nav.r2 ? 1 : n - 1)) % n;
                    deckFocusIdx_ = 0;
                    deckScrollRow_ = 0;
                    markProfileDirty();
                }
            } else if (nav.l1 && !profile_.decks.empty()) {
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                if (static_cast<int>(profile_.decks[static_cast<size_t>(dIdx)].cards.size()) < cat.balance().maxDeckSize) {
                    cat.autoCompleteDeck(profile_.decks[static_cast<size_t>(dIdx)], profile_);
                    markProfileDirty();
                    showNotice(tcgText("Deck preenchido automaticamente!"), 2.2f);
                } else {
                    showNotice(tcgText("Deck já está completo!"), 1.8f);
                }
            } else if (nav.back || nav.esc) {
                if (quickAlbumOnly_) exitRequested_ = true;
                else screen_ = TcgScreen::MainMenu;
                break;
            }

            auto entries = buildDeckOwnedEntries();
            clampDeckSelection(entries);

            if (entries.empty()) {
                if (nav.accept) {
                    openAlbumForDeckPicker();
                }
            } else {
                if (nav.left)  deckFocusIdx_ = std::max(0, deckFocusIdx_ - 1);
                if (nav.right) deckFocusIdx_ = std::min(static_cast<int>(entries.size()) - 1, deckFocusIdx_ + 1);
                if (nav.up)    deckFocusIdx_ = std::max(0, deckFocusIdx_ - AlbumLayout::kCols);
                if (nav.down)  deckFocusIdx_ = std::min(static_cast<int>(entries.size()) - 1, deckFocusIdx_ + AlbumLayout::kCols);
                clampDeckSelection(entries);

                const auto& sel = entries[static_cast<size_t>(deckFocusIdx_)];
                const TcgCardVariantKey vk{sel.cardId, sel.foil, sel.fullArt};
                const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);

                if (nav.accept && !profile_.decks.empty()) {
                    std::string why;
                    if (cat.canAddToDeck(profile_.decks[static_cast<size_t>(dIdx)], profile_, vk, &why)) {
                        profile_.decks[static_cast<size_t>(dIdx)].cards.push_back(vk);
                        markProfileDirty();
                        const TcgCardDef* def = cat.findCard(sel.cardId);
                        showNotice(tcgText("Adicionada +1 cópia: ") + (def ? def->name : sel.cardId), 1.8f);
                    } else if (!why.empty()) {
                        showNotice(why, 2.4f);
                    }
                } else if (nav.square && !profile_.decks.empty()) {
                    auto& dcards = profile_.decks[static_cast<size_t>(dIdx)].cards;
                    auto it = std::find(dcards.begin(), dcards.end(), vk);
                    if (it != dcards.end()) {
                        dcards.erase(it);
                        markProfileDirty();
                        auto refreshed = buildDeckOwnedEntries();
                        clampDeckSelection(refreshed);
                        showNotice(tcgText("Removida 1 cópia do deck."), 1.6f);
                    }
                }
            }
            break;
        }

        case TcgScreen::Album: {
            if (nav.r3) {
                tryCycleOrOpenZoom();
                break;
            }
            if (nav.l3) {
                openDeckBuilderScreen();
                break;
            }
            if (nav.l1) {
                int f = (static_cast<int>(albumCatalogFilter_) + 2) % 3;
                albumCatalogFilter_ = static_cast<AlbumCatalogFilter>(f);
                albumFocusIdx_ = 0;
                albumScrollRow_ = 0;
            } else if (nav.r1) {
                int f = (static_cast<int>(albumCatalogFilter_) + 1) % 3;
                albumCatalogFilter_ = static_cast<AlbumCatalogFilter>(f);
                albumFocusIdx_ = 0;
                albumScrollRow_ = 0;
            } else if (nav.options) {
                albumElementFilter_ = (albumElementFilter_ + 2) % (kElementCount + 1) - 1;
                albumFocusIdx_ = 0;
                albumScrollRow_ = 0;
            } else if (nav.back || nav.esc) {
                if (albumDeckPickerMode_) {
                    openDeckBuilderScreen();
                } else if (quickAlbumOnly_) {
                    exitRequested_ = true;
                } else {
                    screen_ = TcgScreen::MainMenu;
                }
                break;
            }

            auto entries = buildAlbumCatalogEntries();
            clampAlbumSelection(entries);
            if (!entries.empty()) {
                if (nav.left)  albumFocusIdx_ = std::max(0, albumFocusIdx_ - 1);
                if (nav.right) albumFocusIdx_ = std::min(static_cast<int>(entries.size()) - 1, albumFocusIdx_ + 1);
                if (nav.up)    albumFocusIdx_ = std::max(0, albumFocusIdx_ - AlbumCatalogLayout::kCols);
                if (nav.down)  albumFocusIdx_ = std::min(static_cast<int>(entries.size()) - 1, albumFocusIdx_ + AlbumCatalogLayout::kCols);
                clampAlbumSelection(entries);

                const auto& sel = entries[static_cast<size_t>(albumFocusIdx_)];
                const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);

                if (albumDeckPickerMode_ && nav.accept && !profile_.decks.empty()) {
                    if (sel.totalOwned() <= 0) {
                        showNotice(tcgText("Carta misteriosa ainda não descoberta!"), 2.2f);
                    } else {
                        const std::array<TcgCardVariantKey, 3> cands = {{
                            {sel.cardId, false, true},
                            {sel.cardId, true,  false},
                            {sel.cardId, false, false}
                        }};
                        bool added = false;
                        std::string lastWhy;
                        for (const auto& vk : cands) {
                            if (cat.ownedCount(profile_, vk) <= 0) continue;
                            std::string why;
                            if (cat.canAddToDeck(profile_.decks[static_cast<size_t>(dIdx)], profile_, vk, &why)) {
                                profile_.decks[static_cast<size_t>(dIdx)].cards.push_back(vk);
                                markProfileDirty();
                                const TcgCardDef* def = cat.findCard(sel.cardId);
                                const int sz = static_cast<int>(profile_.decks[static_cast<size_t>(dIdx)].cards.size());
                                showNotice("+1 " + (def ? def->name : sel.cardId) + tcgText(" no Deck (") +
                                           std::to_string(sz) + "/" + std::to_string(cat.balance().maxDeckSize) + ")!", 2.0f);
                                added = true;
                                break;
                            }
                            if (!why.empty()) lastWhy = why;
                        }
                        if (!added) {
                            showNotice(lastWhy.empty() ? tcgText("Todas as cópias possuídas já estão no deck.") : lastWhy, 2.4f);
                        }
                    }
                } else if (albumDeckPickerMode_ && nav.square && !profile_.decks.empty()) {
                    auto& dcards = profile_.decks[static_cast<size_t>(dIdx)].cards;
                    auto it = std::find_if(dcards.rbegin(), dcards.rend(),
                                           [&](const TcgCardVariantKey& k) { return k.cardId == sel.cardId; });
                    if (it != dcards.rend()) {
                        dcards.erase(std::next(it).base());
                        markProfileDirty();
                        showNotice(tcgText("Removida 1 cópia do deck."), 1.6f);
                    }
                } else if (!albumDeckPickerMode_ && nav.accept) {
                    tryCycleOrOpenZoom();
                } else if (!albumDeckPickerMode_ && nav.triangle && sel.totalOwned() > 0) {
                    const std::array<TcgCardVariantKey, 3> sellOrder = {{
                        {sel.cardId, false, false},
                        {sel.cardId, true,  false},
                        {sel.cardId, false, true}
                    }};
                    bool attempted = false;
                    for (const auto& vk : sellOrder) {
                        int available = 0;
                        if (!cat.canSellVariant(profile_, vk, available)) continue;
                        attempted = true;
                        int earned = 0;
                        if (onlineSale) {
                            earned = onlineSale(vk);
                        } else if (cat.sellOneFromCollection(profile_, vk, earned)) {
                            gold_ += earned;
                            const TcgCardDef* def = cat.findCard(vk.cardId);
                            queueGoldDelta(earned, tcgText("Venda TCG: ") + (def ? def->name : vk.cardId));
                            markProfileDirty();
                        }
                        if (earned > 0) {
                            auto refreshed = buildAlbumCatalogEntries();
                            clampAlbumSelection(refreshed);
                            showNotice(tcgText("Carta vendida por +") + fmtDots(earned) + tcgText(" Gold!"), 2.4f);
                        } else {
                            showNotice(tcgText("Venda não confirmada."), 2.6f);
                        }
                        break;
                    }
                    if (!attempted) {
                        showNotice(tcgText("Remova do deck antes de vender esta cópia."), 2.6f);
                    }
                }
            }
            break;
        }

        case TcgScreen::DuelArena: {
            if (!engine_.isActive()) {
                screen_ = TcgScreen::MainMenu;
                break;
            }

            if (nav.up || nav.down || nav.left || nav.right || nav.accept || nav.back || nav.r1 || nav.triangle) {
                duelHoverKind_ = DuelHoverKind::None;
                duelHoverSlot_ = -1;
            }

            // 1. Game Over Result Modal
            if (engine_.isGameOver()) {
                checkAndAwardDuelResult();
                if (nav.left || nav.right || nav.up || nav.down) {
                    duelResultIdx_ = 1 - duelResultIdx_;
                } else if (nav.accept) {
                    if (duelResultIdx_ == 0) startDuelNow(selectedAiTier_);
                    else screen_ = TcgScreen::MainMenu;
                } else if (nav.back || nav.esc) {
                    screen_ = TcgScreen::MainMenu;
                }
                break;
            }

            // 2. Pause Overlay
            if (duelPaused_) {
                if (nav.up) duelPauseIdx_ = (duelPauseIdx_ + 2) % 3;
                else if (nav.down) duelPauseIdx_ = (duelPauseIdx_ + 1) % 3;
                else if (nav.back || nav.options || nav.esc) duelPaused_ = false;
                else if (nav.accept) {
                    if (duelPauseIdx_ == 0) duelPaused_ = false;
                    else if (duelPauseIdx_ == 1) {
                        duelPaused_ = false;
                        performDuelMove(DuelMove::Concede);
                        checkAndAwardDuelResult();
                    } else {
                        duelPaused_ = false;
                        screen_ = TcgScreen::MainMenu;
                    }
                }
                break;
            }

            if (kExpandedArena && nav.square) { showDuelHistory_ = !showDuelHistory_; break; }

            // Universal R3 Card Zoom in Duel Arena (works on Hand, Board, Hover, Energy Choice & Trap Prompt!)
            if (nav.r3) {
                tryCycleOrOpenZoom();
                break;
            }

            // 3. HIGHEST PRIORITY: Interactive Optional Trap Activation Prompt!
            if (engine_.hasPendingTrapPrompt()) {
                const auto& tp = engine_.pendingTrapPrompt();
                const int eligCount = static_cast<int>(tp.eligibleTrapSlots.size());
                if (eligCount > 1 && (nav.up || nav.down)) {
                    trapSelectedEligibleIdx_ = (trapSelectedEligibleIdx_ + (nav.down ? 1 : eligCount - 1)) % eligCount;
                }
                if (nav.left || nav.right) {
                    trapChoiceBtn_ = 1 - trapChoiceBtn_;
                } else if (nav.back || nav.esc) {
                    // Explicit Decline -> keep Trap face-down for later!
                    performDuelMove(DuelMove::Respond, false);
                    consumeEngineVisualEvents();
                    checkAndAwardDuelResult();
                } else if (nav.accept) {
                    const int slot = (eligCount > 0)
                                         ? tp.eligibleTrapSlots[static_cast<size_t>(std::clamp(trapSelectedEligibleIdx_, 0, eligCount - 1))]
                                         : -1;
                    performDuelMove(DuelMove::Respond, trapChoiceBtn_ == 0, slot);
                    consumeEngineVisualEvents();
                    checkAndAwardDuelResult();
                }
                break;
            }

            // During AI's turn, only allow Pause
            if (engine_.activePlayer() != 0) {
                if (nav.options || nav.esc) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                }
                break;
            }

            clampDuelSelection();
            const auto& hum = engine_.player(0);
            const auto& opp = engine_.player(1);

            // 4. Energy Play Choice Modal (Esc / Back cancels cleanly BEFORE Pause!)
            if (duelMode_ == DuelInputMode::EnergyChoice) {
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.left || nav.right || nav.up || nav.down) {
                    energyChoiceIdx_ = 1 - energyChoiceIdx_;
                } else if (nav.back || nav.esc) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                } else if (nav.accept) {
                    if (energyChoiceIdx_ == 1) {
                        performDuelMove(DuelMove::Reserve, pendingHandCardIdx_);
                        duelMode_ = DuelInputMode::BrowseHand;
                        pendingHandCardIdx_ = -1;
                        clampDuelSelection();
                        consumeEngineVisualEvents();
                    } else {
                        if (!engine_.hasAnyFriendlyCreature(0)) {
                            showNotice(tcgText("Invoque uma criatura primeiro ou coloque na Reserva Livre!"), 2.4f);
                        } else {
                            duelMode_ = DuelInputMode::SelectFriendlySlot;
                            duelTargetSlot_ = 0;
                            for (int s = 0; s < 4; ++s) {
                                if (hum.creatures[static_cast<size_t>(s)].has_value()) { duelTargetSlot_ = s; break; }
                            }
                        }
                    }
                }
                break;
            }

            // 5. Select Friendly Creature Slot (for Energy Attach, Equipment, or Buff/Heal/Transfer Spell)
            if (duelMode_ == DuelInputMode::SelectFriendlySlot) {
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.left) duelTargetSlot_ = (duelTargetSlot_ + 3) % 4;
                else if (nav.right) duelTargetSlot_ = (duelTargetSlot_ + 1) % 4;
                else if (nav.back || nav.esc) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                } else if (nav.accept) {
                    if (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size())) {
                        const TcgCardDef* def = cat.findCard(hum.hand[static_cast<size_t>(pendingHandCardIdx_)].cardId);
                        bool ok = false;
                        if (def && def->kind == TcgCardKind::Energy) {
                            ok = performDuelMove(DuelMove::Attach, pendingHandCardIdx_, duelTargetSlot_);
                        } else if (def && def->kind == TcgCardKind::Equipment) {
                            std::string why;
                            if (engine_.canEquipOnCreature(0, pendingHandCardIdx_, duelTargetSlot_, &why)) {
                                ok = performDuelMove(DuelMove::Equipment, pendingHandCardIdx_, duelTargetSlot_);
                            } else {
                                showNotice(why, 2.4f);
                            }
                        } else if (def && def->kind == TcgCardKind::Spell) {
                            if (hum.creatures[static_cast<size_t>(duelTargetSlot_)].has_value()) {
                                bool validTransfer = true;
                                if (def->effectId == TcgEffectId::SpellTransferEnergy && hum.freeEnergies.empty()) {
                                    validTransfer = false;
                                    for (int s = 0; s < 4; ++s) {
                                        if (s != duelTargetSlot_ && hum.creatures[static_cast<size_t>(s)].has_value() &&
                                            !hum.creatures[static_cast<size_t>(s)]->attachedEnergies.empty()) {
                                            validTransfer = true;
                                            break;
                                        }
                                    }
                                    if (!validTransfer) {
                                        showNotice(tcgText("Escolha outra criatura: não há outra Energia disponível para mover."), 2.4f);
                                    }
                                }
                                if (validTransfer) {
                                    std::string why;
                                    if (engine_.canPlayCardFromHand(0, pendingHandCardIdx_, &why)) {
                                        ok = performDuelMove(DuelMove::Spell, pendingHandCardIdx_, duelTargetSlot_);
                                    } else if (!why.empty()) {
                                        showNotice(why, 2.4f);
                                    }
                                }
                            } else {
                                showNotice(tcgText("Escolha uma criatura aliada ocupada."), 2.0f);
                            }
                        }
                        if (ok) {
                            duelMode_ = DuelInputMode::BrowseHand;
                            pendingHandCardIdx_ = -1;
                            clampDuelSelection();
                            consumeEngineVisualEvents();
                            checkAndAwardDuelResult();
                        }
                    }
                }
                break;
            }

            // 6. Select Enemy Creature Slot (for Enemy-Target Spell)
            if (duelMode_ == DuelInputMode::SelectEnemySlot) {
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.left) duelTargetSlot_ = (duelTargetSlot_ + 3) % 4;
                else if (nav.right) duelTargetSlot_ = (duelTargetSlot_ + 1) % 4;
                else if (nav.back || nav.esc) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                } else if (nav.accept) {
                    if (opp.creatures[static_cast<size_t>(duelTargetSlot_)].has_value()) {
                        const TcgCardDef* sdef = (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size()))
                                                     ? cat.findCard(hum.hand[static_cast<size_t>(pendingHandCardIdx_)].cardId)
                                                     : nullptr;
                        if (sdef && sdef->effectId == TcgEffectId::SpellDestroyWeakCreature &&
                            opp.creatures[static_cast<size_t>(duelTargetSlot_)]->currentHp > sdef->effectParam) {
                            showNotice(tcgText("Alvo precisa ter ") + std::to_string(sdef->effectParam) + tcgText(" HP ou menos."), 2.4f);
                        } else {
                            performDuelMove(DuelMove::Spell, pendingHandCardIdx_, duelTargetSlot_);
                            duelMode_ = DuelInputMode::BrowseHand;
                            pendingHandCardIdx_ = -1;
                            clampDuelSelection();
                            consumeEngineVisualEvents();
                            checkAndAwardDuelResult();
                        }
                    } else {
                        showNotice(tcgText("Escolha uma criatura inimiga ocupada."), 2.0f);
                    }
                }
                break;
            }

            // 7. Select Attack Target (Enemy Creature Slot 0..3 OR Direct PV Target -1!)
            if (duelMode_ == DuelInputMode::SelectAttackTarget) {
                const bool directOk = engine_.canAttackDirect(0, duelBoardSlot_);
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.up && directOk) {
                    duelTargetSlot_ = -1;
                } else if (nav.down && duelTargetSlot_ < 0 && engine_.hasAnyEnemyCreature(0)) {
                    for (int s = 0; s < 4; ++s) {
                        if (opp.creatures[static_cast<size_t>(s)].has_value()) { duelTargetSlot_ = s; break; }
                    }
                } else if (nav.left || nav.right) {
                    // Cycle through valid attack targets (occupied enemy creatures + direct PV if allowed)
                    std::vector<int> targets;
                    if (directOk) targets.push_back(-1);
                    for (int s = 0; s < 4; ++s) {
                        if (opp.creatures[static_cast<size_t>(s)].has_value()) targets.push_back(s);
                    }
                    if (!targets.empty()) {
                        auto it = std::find(targets.begin(), targets.end(), duelTargetSlot_);
                        size_t pos = (it == targets.end()) ? 0 : static_cast<size_t>(it - targets.begin());
                        pos = (pos + (nav.right ? 1 : targets.size() - 1)) % targets.size();
                        duelTargetSlot_ = targets[pos];
                    }
                } else if (nav.back || nav.esc) {
                    duelMode_ = DuelInputMode::BrowseBoard;
                } else if (nav.accept) {
                    if (performDuelMove(DuelMove::Attack, duelBoardSlot_, duelTargetSlot_)) {
                        duelMode_ = DuelInputMode::BrowseBoard;
                        clampDuelSelection();
                        consumeEngineVisualEvents();
                        checkAndAwardDuelResult();
                    }
                }
                break;
            }

            if (kExpandedArena && nav.viewPressed) {
                duelMode_ = duelMode_ == DuelInputMode::BrowseHand ? DuelInputMode::BrowseBoard : DuelInputMode::BrowseHand;
                duelHoverKind_ = DuelHoverKind::None;
                break;
            }
            // Pause trigger when in base BrowseHand / BrowseBoard mode
            if (nav.options || nav.esc) {
                duelPaused_ = true;
                duelPauseIdx_ = 0;
                break;
            }

            // 8. End Turn shortcut (R1) — also acknowledges Auto-Pass when no actions remain
            if (nav.r1) {
                if (kExpandedArena) { advanceHumanPhase(); break; }
                if (!tryAutoPassIfNoActions()) {
                    duelPhase_ = DuelPhase::End;
                    performDuelMove(DuelMove::EndTurn);
                    aiThinkTimer_ = 0.55f;
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                    consumeEngineVisualEvents();
                    checkAndAwardDuelResult();
                }
                break;
            }

            // 9. Browse Hand vs Browse Board
            if (duelMode_ == DuelInputMode::BrowseHand) {
                if (nav.left && !hum.hand.empty()) {
                    duelHandIdx_ = (duelHandIdx_ + static_cast<int>(hum.hand.size()) - 1) % static_cast<int>(hum.hand.size());
                } else if (nav.right && !hum.hand.empty()) {
                    duelHandIdx_ = (duelHandIdx_ + 1) % static_cast<int>(hum.hand.size());
                } else if (nav.up) {
                    duelMode_ = DuelInputMode::BrowseBoard;
                    for (int s = 0; s < 4; ++s) {
                        if (hum.creatures[static_cast<size_t>(s)].has_value()) { duelBoardSlot_ = s; break; }
                    }
                    if (!kExpandedArena) setDuelPhase(DuelPhase::Combat, true);
                } else if (nav.accept) {
                    if ((!kExpandedArena || engine_.stage() != TurnStage::Combat || hum.hand.empty()) && tryAutoPassIfNoActions()) break;
                    if (!hum.hand.empty()) {
                        beginPlayingHandCard(duelHandIdx_);
                        consumeEngineVisualEvents();
                    }
                }
            } else if (duelMode_ == DuelInputMode::BrowseBoard) {
                if (nav.left) duelBoardSlot_ = (duelBoardSlot_ + 3) % 4;
                else if (nav.right) duelBoardSlot_ = (duelBoardSlot_ + 1) % 4;
                else if (nav.down || nav.back) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    setDuelPhase(DuelPhase::Main, false);
                } else if (nav.triangle) {
                    if (engine_.canActivateCreatureAbility(0, duelBoardSlot_)) {
                        performDuelMove(DuelMove::Ability, duelBoardSlot_);
                        consumeEngineVisualEvents();
                    } else {
                        showNotice(tcgText("Esta criatura não possui habilidade ativável pronta."), 2.2f);
                    }
                } else if (nav.accept) {
                    if (tryAutoPassIfNoActions()) break;
                    std::string why;
                    if (engine_.canCreatureAttack(0, duelBoardSlot_, &why)) {
                        if (kExpandedArena && engine_.stage() == TurnStage::Main) advanceHumanPhase();
                        duelMode_ = DuelInputMode::SelectAttackTarget;
                        if (engine_.canAttackDirect(0, duelBoardSlot_) && !engine_.hasAnyEnemyCreature(0)) {
                            duelTargetSlot_ = -1;
                        } else {
                            duelTargetSlot_ = -1;
                            for (int s = 0; s < 4; ++s) {
                                if (opp.creatures[static_cast<size_t>(s)].has_value()) { duelTargetSlot_ = s; break; }
                            }
                            if (duelTargetSlot_ < 0 && engine_.canAttackDirect(0, duelBoardSlot_)) {
                                duelTargetSlot_ = -1;
                            }
                        }
                    } else if (!why.empty()) {
                        showNotice(why, 2.4f);
                    }
                }
            }
            break;
        }
    }
}

bool TcgUi::handlePointer(int x, int y, bool clicked, int wheelDelta) {
    if (zoomMode_ != CardZoomMode::Off) {
        return handleZoomPointer(x, y, clicked, wheelDelta);
    }

    if (screen_ == TcgScreen::DeckBuilder && wheelDelta != 0) {
        auto entries = buildDeckOwnedEntries();
        const int totalRows = (static_cast<int>(entries.size()) + AlbumLayout::kCols - 1) / AlbumLayout::kCols;
        const int maxScroll = std::max(0, totalRows - AlbumLayout::kVisRows);
        deckScrollRow_ = std::clamp(deckScrollRow_ - wheelDelta, 0, maxScroll);
        return true;
    }
    if (screen_ == TcgScreen::Album && wheelDelta != 0) {
        auto entries = buildAlbumCatalogEntries();
        const int totalRows = (static_cast<int>(entries.size()) + AlbumCatalogLayout::kCols - 1) / AlbumCatalogLayout::kCols;
        const int maxScroll = std::max(0, totalRows - AlbumCatalogLayout::kVisRows);
        albumScrollRow_ = std::clamp(albumScrollRow_ - wheelDelta, 0, maxScroll);
        return true;
    }

    // Hover inspection inside Duel Arena (allows peeking at enemy creatures, Field cards, Graveyards, Traps & floating hand!)
    if (!clicked) {
        if (screen_ == TcgScreen::MainMenu && supportAmountOpen_) {
            const int prevHover = supportHoverBtn_;
            supportHoverBtn_ = -1;
            if (!supportPilotCheckout_ && ptIn(x, y, kSupportMinus)) supportHoverBtn_ = 0;
            else if (!supportPilotCheckout_ && ptIn(x, y, kSupportPlus)) supportHoverBtn_ = 1;
            else if (!supportPilotCheckout_ && ptIn(x, y, kSupportStep)) supportHoverBtn_ = 2;
            else if (ptIn(x, y, kSupportCancel)) supportHoverBtn_ = 3;
            else if (ptIn(x, y, kSupportConfirm)) supportHoverBtn_ = 4;
            return prevHover != supportHoverBtn_;
        }
        const DuelHoverKind prevKind = duelHoverKind_;
        const int prevSlot = duelHoverSlot_;
        if (screen_ == TcgScreen::DuelArena && engine_.isActive() && !duelPaused_ && !engine_.isGameOver() &&
            !engine_.hasPendingTrapPrompt() && duelMode_ != DuelInputMode::EnergyChoice) {
            DuelLayout L;
            const auto& hum = engine_.player(0);
            const auto& opp = engine_.player(1);
            duelHoverKind_ = DuelHoverKind::None;
            duelHoverSlot_ = -1;

            if (kExpandedArena && duelMode_ == DuelInputMode::BrowseHand && engine_.activePlayer() == 0) {
                const int count = static_cast<int>(hum.hand.size());
                const int top = prevKind == DuelHoverKind::HandCard ? prevSlot : duelHandIdx_;
                int hit = -1;
                if (top >= 0 && top < count && ptIn(x, y, duelHandCardRect(L, count, top, true))) hit = top;
                for (int i = count - 1; hit < 0 && i >= 0; --i)
                    if (i != top && ptIn(x, y, duelHandCardRect(L, count, i, false))) hit = i;
                if (hit >= 0) {
                    duelHoverKind_ = DuelHoverKind::HandCard;
                    duelHoverSlot_ = hit;
                    return prevKind != duelHoverKind_ || prevSlot != hit;
                }
            }
            if (opp.fieldCard.has_value() && ptIn(x, y, L.oppField)) {
                duelHoverKind_ = DuelHoverKind::EnemyField;
            } else if (hum.fieldCard.has_value() && ptIn(x, y, L.plyField)) {
                duelHoverKind_ = DuelHoverKind::PlayerField;
            } else if (!opp.graveyard.empty() && ptIn(x, y, L.oppGrave)) {
                duelHoverKind_ = DuelHoverKind::EnemyGraveTop;
            } else if (!hum.graveyard.empty() && ptIn(x, y, L.plyGrave)) {
                duelHoverKind_ = DuelHoverKind::PlayerGraveTop;
            } else {
                bool found = false;
                for (int s = 0; s < 4; ++s) {
                    if (opp.creatures[static_cast<size_t>(s)].has_value() && ptIn(x, y, L.oppCreatures[static_cast<size_t>(s)])) {
                        duelHoverKind_ = DuelHoverKind::EnemyCreature;
                        duelHoverSlot_ = s;
                        found = true;
                        break;
                    }
                    if (hum.creatures[static_cast<size_t>(s)].has_value() && ptIn(x, y, L.plyCreatures[static_cast<size_t>(s)])) {
                        duelHoverKind_ = DuelHoverKind::PlayerCreature;
                        duelHoverSlot_ = s;
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    for (int t = 0; t < 3; ++t) {
                        if (hum.traps[static_cast<size_t>(t)].has_value() && ptIn(x, y, L.plyTraps[static_cast<size_t>(t)])) {
                            duelHoverKind_ = DuelHoverKind::PlayerTrap;
                            duelHoverSlot_ = t;
                            found = true;
                            break;
                        }
                    }
                }
                if (!found && !kExpandedArena) {
                    const int hc = static_cast<int>(hum.hand.size());
                    const bool tucked = (duelMode_ != DuelInputMode::BrowseHand);
                    // Test visually topmost hand card first (matches renderDuelArena z-order & prevents overlap flicker!)
                    const int prevTop = (prevKind == DuelHoverKind::HandCard && prevSlot >= 0 && prevSlot < hc)
                                            ? prevSlot
                                            : ((duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ >= 0 && duelHandIdx_ < hc)
                                                   ? duelHandIdx_
                                                   : -1);
                    if (prevTop >= 0 && ptIn(x, y, duelHandCardRect(L, hc, prevTop, !tucked, tucked))) {
                        duelHoverKind_ = DuelHoverKind::HandCard;
                        duelHoverSlot_ = prevTop;
                        found = true;
                    }
                    if (!found) {
                        for (int i = hc - 1; i >= 0; --i) {
                            if (i == prevTop) continue;
                            if (ptIn(x, y, duelHandCardRect(L, hc, i, false, tucked))) {
                                duelHoverKind_ = DuelHoverKind::HandCard;
                                duelHoverSlot_ = i;
                                break;
                            }
                        }
                    }
                }
            }
        } else {
            duelHoverKind_ = DuelHoverKind::None;
            duelHoverSlot_ = -1;
        }
        return (duelHoverKind_ != prevKind || duelHoverSlot_ != prevSlot);
    }

    const auto& cat = TcgCatalog::shared();

    switch (screen_) {
        case TcgScreen::MainMenu: {
            LobbyLayout LL{duelExpansion_};
            if (supportAmountOpen_) {
                const ui::Rect panel{580, 338, 760, 428};
                if (!ptIn(x, y, panel)) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                    return true;
                }
                if (!supportPilotCheckout_ && (ptIn(x, y, kSupportMinus) || ptIn(x, y, kSupportPlus))) {
                    const int delta = kSupportSteps[supportStepIndex_] * (ptIn(x, y, kSupportPlus) ? 1 : -1);
                    supportAmountMinor_ = std::clamp(supportAmountMinor_ + delta, 100, 100000);
                } else if (!supportPilotCheckout_ && ptIn(x, y, kSupportStep)) {
                    supportStepIndex_ = (supportStepIndex_ + 1) % kSupportSteps.size();
                } else if (ptIn(x, y, kSupportConfirm) && supportCheckoutEnabled_ && gold_ >= 0) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                    supportRequested_ = true;
                } else if (ptIn(x, y, kSupportCancel)) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                }
                return true;
            }
            if (unavailableModalKind_ != 0) {
                unavailableModalKind_ = 0;
                return true;
            }
            if (ptIn(x, y, LL.carousel)) {
                menuCarouselFocused_ = true;
                activateCarouselSlide(lobbyCarouselIdx_);
                return true;
            }
            if (menuFocusIdx_ == 0 && ptIn(x, y, LL.aiTierPill())) {
                const bool goPrev = x < (LL.aiTierPill().x + LL.aiTierPill().w / 2);
                const int step = goPrev ? 2 : 1;
                selectedAiTier_ = static_cast<TcgAiTier>((static_cast<int>(selectedAiTier_) + step) % 3);
                menuCarouselFocused_ = false;
                menuFocusIdx_ = 0;
                return true;
            }
            for (int i = 0; i < 7; ++i) {
                if (ptIn(x, y, LL.actionCardRect(i))) {
                    const bool selectOnly = i < 3 && menuFocusIdx_ != i;
                    menuCarouselFocused_ = false;
                    menuFocusIdx_ = i;
                    if (!selectOnly) triggerMainMenuAction(i);
                    return true;
                }
            }
            return true;
        }

        case TcgScreen::BoosterShop: {
            BoosterLayout BL;
            if (boosterPhase_ == BoosterPhase::Idle) {
                if (ptIn(x, y, BL.buyBtn)) { boosterFocusBtn_ = 0; buyAndOpenOneBooster(); return true; }
                if (ptIn(x, y, BL.backBtn)) { boosterFocusBtn_ = 1; screen_ = TcgScreen::MainMenu; return true; }
            } else if (isBoosterAnimating()) {
                fastForwardBoosterAnimations();
                return true;
            } else if (boosterPhase_ == BoosterPhase::CardReveal) {
                const int cw = 290, ch = 416, gap = 34;
                const int n = static_cast<int>(lastPack_.size());
                const int startX = (kW - (n * cw + std::max(0, n - 1) * gap)) / 2;
                for (int i = 0; i < n; ++i) {
                    if (ptIn(x, y, {startX + i * (cw + gap), 232, cw, ch})) {
                        const bool alreadyRev = revealedCards_[static_cast<size_t>(i)];
                        boosterRevealFocusIdx_ = i;
                        if (!alreadyRev) {
                            revealedCards_[static_cast<size_t>(i)] = true;
                        } else {
                            tryCycleOrOpenZoom();
                        }
                        return true;
                    }
                }
                const bool allRev = std::all_of(revealedCards_.begin(), revealedCards_.end(), [](bool b) { return b; });
                if (allRev) {
                    if (ptIn(x, y, BL.buyAgainBtn)) { boosterFocusBtn_ = 0; buyAndOpenOneBooster(); return true; }
                    if (ptIn(x, y, BL.backMenuBtn)) { boosterFocusBtn_ = 1; boosterPhase_ = BoosterPhase::Idle; screen_ = TcgScreen::MainMenu; return true; }
                } else {
                    if (ptIn(x, y, BL.revealAllBtn)) { revealAllBoosterCards(); return true; }
                }
            }
            return true;
        }

        case TcgScreen::DeckBuilder: {
            // Back button in header
            if (ptIn(x, y, {28, 20, 130, 42})) {
                if (quickAlbumOnly_) exitRequested_ = true;
                else screen_ = TcgScreen::MainMenu;
                return true;
            }
            // Switch to Album button in header
            if (ptIn(x, y, {1090, 20, 218, 42})) {
                openAlbumScreen();
                return true;
            }
            // Deck switcher in header
            if (ptIn(x, y, {1332, 20, 340, 42}) && !profile_.decks.empty()) {
                profile_.activeDeckIdx = (profile_.activeDeckIdx + 1) % static_cast<int>(profile_.decks.size());
                deckFocusIdx_ = 0;
                deckScrollRow_ = 0;
                markProfileDirty();
                return true;
            }
            // Element filter pills
            for (int e = -1; e < kElementCount; ++e) {
                const int idx = e + 1;
                if (ptIn(x, y, {28 + idx * 116, 92, 108, 38})) {
                    deckElementFilter_ = e;
                    deckFocusIdx_ = 0;
                    deckScrollRow_ = 0;
                    return true;
                }
            }
            // Prominent "Adicionar Carta do Álbum" button on toolbar
            if (ptIn(x, y, {932, 92, 376, 38})) {
                openAlbumForDeckPicker();
                return true;
            }

            AlbumLayout AL;
            auto entries = buildDeckOwnedEntries();
            const int totalRows = (static_cast<int>(entries.size()) + AlbumLayout::kCols - 1) / AlbumLayout::kCols;
            const int maxScroll = std::max(0, totalRows - AlbumLayout::kVisRows);
            deckScrollRow_ = std::clamp(deckScrollRow_, 0, maxScroll);
            if (entries.empty()) {
                deckFocusIdx_ = 0;
                if (ptIn(x, y, {AL.gridArea.x + AL.gridArea.w / 2 - 190, AL.gridArea.y + AL.gridArea.h / 2 + 18, 380, 50})) {
                    openAlbumForDeckPicker();
                    return true;
                }
            } else {
                deckFocusIdx_ = std::clamp(deckFocusIdx_, 0, static_cast<int>(entries.size()) - 1);
            }
            for (int r = 0; r < AlbumLayout::kVisRows; ++r) {
                for (int c = 0; c < AlbumLayout::kCols; ++c) {
                    const int idx = (deckScrollRow_ + r) * AlbumLayout::kCols + c;
                    if (idx >= static_cast<int>(entries.size())) continue;
                    if (ptIn(x, y, AL.cellRect(r, c))) {
                        if (deckFocusIdx_ == idx) {
                            tryCycleOrOpenZoom();
                        } else {
                            deckFocusIdx_ = idx;
                        }
                        return true;
                    }
                }
            }

            // Right dock Inspector card click -> Zoom, plus action buttons
            const ui::Rect dock = AL.rightDock;
            if (!entries.empty() && ptIn(x, y, {dock.x + 20, dock.y + 18, 256, 368})) {
                tryCycleOrOpenZoom();
                return true;
            }
            const ui::Rect addBtn{dock.x + 20, dock.y + 422, 122, 44};
            const ui::Rect remBtn{dock.x + 150, dock.y + 422, 134, 44};
            const ui::Rect albumAddBtn{dock.x + 292, dock.y + 422, 248, 44};
            const ui::Rect autoBtn{dock.x + 20, dock.y + dock.h - 56, dock.w - 40, 42};
            if (ptIn(x, y, addBtn)) { ui::NavInput n{}; n.accept = true; handleInput(n); return true; }
            if (ptIn(x, y, remBtn)) { ui::NavInput n{}; n.square = true; handleInput(n); return true; }
            if (ptIn(x, y, albumAddBtn)) { openAlbumForDeckPicker(); return true; }
            if (ptIn(x, y, autoBtn) && !profile_.decks.empty()) {
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                if (static_cast<int>(profile_.decks[static_cast<size_t>(dIdx)].cards.size()) < cat.balance().maxDeckSize) {
                    cat.autoCompleteDeck(profile_.decks[static_cast<size_t>(dIdx)], profile_);
                    markProfileDirty();
                    showNotice(tcgText("Deck preenchido automaticamente!"), 2.2f);
                } else {
                    showNotice(tcgText("Deck já está completo!"), 1.8f);
                }
                return true;
            }
            return true;
        }

        case TcgScreen::Album: {
            if (ptIn(x, y, {28, 20, 160, 42})) {
                if (albumDeckPickerMode_) openDeckBuilderScreen();
                else if (quickAlbumOnly_) exitRequested_ = true;
                else screen_ = TcgScreen::MainMenu;
                return true;
            }
            if (ptIn(x, y, {1056, 20, 252, 42})) {
                openDeckBuilderScreen();
                return true;
            }
            // Single "Todas" Collection Tab on the left
            if (ptIn(x, y, {28, 172, 168, 38})) {
                albumCatalogFilter_ = AlbumCatalogFilter::All;
                albumFocusIdx_ = 0;
                albumScrollRow_ = 0;
                return true;
            }
            // Ownership Filter Selector (cycles Todas -> Não Descobertas -> Possuídas)
            if (ptIn(x, y, {236, 172, 304, 38})) {
                const int f = (static_cast<int>(albumCatalogFilter_) + 1) % 3;
                albumCatalogFilter_ = static_cast<AlbumCatalogFilter>(f);
                albumFocusIdx_ = 0;
                albumScrollRow_ = 0;
                return true;
            }
            // Element filters
            for (int e = -1; e < kElementCount; ++e) {
                const int idx = e + 1;
                if (ptIn(x, y, {564 + idx * 110, 172, 102, 38})) {
                    albumElementFilter_ = e;
                    albumFocusIdx_ = 0;
                    albumScrollRow_ = 0;
                    return true;
                }
            }

            AlbumCatalogLayout ACL;
            auto entries = buildAlbumCatalogEntries();
            const int totalRows = (static_cast<int>(entries.size()) + AlbumCatalogLayout::kCols - 1) / AlbumCatalogLayout::kCols;
            const int maxScroll = std::max(0, totalRows - AlbumCatalogLayout::kVisRows);
            albumScrollRow_ = std::clamp(albumScrollRow_, 0, maxScroll);
            if (entries.empty()) {
                albumFocusIdx_ = 0;
            } else {
                albumFocusIdx_ = std::clamp(albumFocusIdx_, 0, static_cast<int>(entries.size()) - 1);
            }
            for (int r = 0; r < AlbumCatalogLayout::kVisRows; ++r) {
                for (int c = 0; c < AlbumCatalogLayout::kCols; ++c) {
                    const int idx = (albumScrollRow_ + r) * AlbumCatalogLayout::kCols + c;
                    if (idx >= static_cast<int>(entries.size())) continue;
                    if (ptIn(x, y, ACL.cellRect(r, c))) {
                        const bool wasFocused = (albumFocusIdx_ == idx);
                        albumFocusIdx_ = idx;
                        if (albumDeckPickerMode_) {
                            ui::NavInput n{}; n.accept = true; handleInput(n);
                        } else if (wasFocused) {
                            tryCycleOrOpenZoom();
                        }
                        return true;
                    }
                }
            }
            // Right dock Inspector preview click -> Zoom (for discovered cards), plus action buttons
            const ui::Rect dock = ACL.rightDock;
            if (!entries.empty() && ptIn(x, y, {dock.x + 20, dock.y + 18, 256, 368})) {
                tryCycleOrOpenZoom();
                return true;
            }
            if (albumDeckPickerMode_) {
                if (ptIn(x, y, {dock.x + 24, dock.y + 668, 336, 46})) {
                    ui::NavInput n{}; n.accept = true; handleInput(n);
                    return true;
                }
                if (ptIn(x, y, {dock.x + 370, dock.y + 668, 166, 46})) {
                    ui::NavInput n{}; n.square = true; handleInput(n);
                    return true;
                }
            } else {
                if (ptIn(x, y, {dock.x + 24, dock.y + 668, dock.w - 48, 46})) {
                    ui::NavInput n{}; n.triangle = true; handleInput(n);
                    return true;
                }
            }
            return true;
        }

        case TcgScreen::DuelArena: {
            if (!engine_.isActive()) return true;
            if (engine_.isGameOver()) {
                if (ptIn(x, y, resultButton(0))) { startDuelNow(selectedAiTier_); return true; }
                if (ptIn(x, y, resultButton(1))) { screen_ = TcgScreen::MainMenu; return true; }
                return true;
            }
            if (duelPaused_) {
                for (int i = 0; i < 3; ++i) {
                    if (ptIn(x, y, {kW / 2 - 210, 430 + i * 74, 420, 58})) {
                        duelPauseIdx_ = i;
                        ui::NavInput n{}; n.accept = true; handleInput(n);
                        return true;
                    }
                }
                return true;
            }
            // Trap Activation Prompt modal click targets (including clicking Trap cards when 2-3 eligible!)
            if (engine_.hasPendingTrapPrompt()) {
                const auto& tp = engine_.pendingTrapPrompt();
                const int eligCount = static_cast<int>(tp.eligibleTrapSlots.size());
                for (int i = 0; i < eligCount; ++i) {
                    if (ptIn(x, y, trapPromptCardRect(eligCount, i))) {
                        if (trapSelectedEligibleIdx_ == i) {
                            tryCycleOrOpenZoom();
                        } else {
                            trapSelectedEligibleIdx_ = i;
                            trapChoiceBtn_ = 0;
                        }
                        return true;
                    }
                }
                const auto actBtn = trapChoiceButton(eligCount, 0);
                const auto keepBtn = trapChoiceButton(eligCount, 1);
                if (ptIn(x, y, actBtn)) {
                    trapChoiceBtn_ = 0;
                    ui::NavInput n{}; n.accept = true; handleInput(n);
                    return true;
                }
                if (ptIn(x, y, keepBtn)) {
                    trapChoiceBtn_ = 1;
                    performDuelMove(DuelMove::Respond, false);
                    consumeEngineVisualEvents();
                    checkAndAwardDuelResult();
                    return true;
                }
                return true;
            }
            if (engine_.activePlayer() != 0) return true;

            if (duelMode_ == DuelInputMode::EnergyChoice) {
                const ui::Rect attBtn{kW / 2 - 330, 560, 310, 64};
                const ui::Rect resBtn{kW / 2 + 20, 560, 310, 64};
                if (ptIn(x, y, attBtn)) { energyChoiceIdx_ = 0; ui::NavInput n{}; n.accept = true; handleInput(n); return true; }
                if (ptIn(x, y, resBtn)) { energyChoiceIdx_ = 1; ui::NavInput n{}; n.accept = true; handleInput(n); return true; }
                duelMode_ = DuelInputMode::BrowseHand;
                pendingHandCardIdx_ = -1;
                return true;
            }

            DuelLayout L;
            if (kExpandedArena && ptIn(x, y, {1660, 1035, 232, 42})) {
                tryCycleOrOpenZoom();
                return true;
            }
            if (kExpandedArena && duelMode_ == DuelInputMode::BrowseBoard && engine_.stage() != TurnStage::Combat && ptIn(x, y, {780, 920, 360, 48})) {
                duelMode_ = DuelInputMode::BrowseHand;
                setDuelPhase(DuelPhase::Main, false);
                return true;
            }
            if (ptIn(x, y, L.endTurnBtn)) {
                if (kExpandedArena) { advanceHumanPhase(); return true; }
                if (!tryAutoPassIfNoActions()) {
                    duelPhase_ = DuelPhase::End;
                    performDuelMove(DuelMove::EndTurn);
                    aiThinkTimer_ = 0.55f;
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                    consumeEngineVisualEvents();
                    checkAndAwardDuelResult();
                }
                return true;
            }
            // Sidebar clickable Ability button for focused friendly creature
            if (duelMode_ == DuelInputMode::BrowseBoard && engine_.canActivateCreatureAbility(0, duelBoardSlot_) &&
                ptIn(x, y, duelAbilityBtnRect(L))) {
                performDuelMove(DuelMove::Ability, duelBoardSlot_);
                clampDuelSelection();
                consumeEngineVisualEvents();
                return true;
            }
            if (!kExpandedArena || duelMode_ == DuelInputMode::BrowseHand) {
                // Click hand cards: test visually topmost hovered/focused card first, then right-to-left
                const int hc = static_cast<int>(engine_.player(0).hand.size());
                const bool tucked = (duelMode_ != DuelInputMode::BrowseHand);
                const int topHandIdx = (duelHoverKind_ == DuelHoverKind::HandCard && duelHoverSlot_ >= 0 && duelHoverSlot_ < hc)
                                           ? duelHoverSlot_
                                           : ((duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ >= 0 && duelHandIdx_ < hc)
                                                  ? duelHandIdx_
                                                  : -1);
                if (topHandIdx >= 0 && ptIn(x, y, duelHandCardRect(L, hc, topHandIdx, !tucked, tucked))) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    setDuelPhase(DuelPhase::Main, false);
                    pendingHandCardIdx_ = -1;
                    const bool selectOnly = kExpandedArena && duelHandIdx_ != topHandIdx;
                    duelHandIdx_ = topHandIdx;
                    if (selectOnly) return true;
                    beginPlayingHandCard(topHandIdx);
                    consumeEngineVisualEvents();
                    return true;
                }
                for (int i = hc - 1; i >= 0; --i) {
                    if (i == topHandIdx) continue;
                    if (ptIn(x, y, duelHandCardRect(L, hc, i, false, tucked))) {
                        duelMode_ = DuelInputMode::BrowseHand;
                        setDuelPhase(DuelPhase::Main, false);
                        pendingHandCardIdx_ = -1;
                        const bool selectOnly = kExpandedArena && duelHandIdx_ != i;
                        duelHandIdx_ = i;
                        if (selectOnly) return true;
                        beginPlayingHandCard(i);
                        consumeEngineVisualEvents();
                        return true;
                    }
                }
            }
            // Click opponent PV box when selecting attack target (direct attack!)
            if (duelMode_ == DuelInputMode::SelectAttackTarget && ptIn(x, y, L.oppPvBox)) {
                if (engine_.canAttackDirect(0, duelBoardSlot_)) {
                    duelTargetSlot_ = -1;
                    ui::NavInput n{}; n.accept = true; handleInput(n);
                    return true;
                }
            }
            // Click opponent creatures
            for (int s = 0; s < 4; ++s) {
                if (ptIn(x, y, L.oppCreatures[static_cast<size_t>(s)])) {
                    if (duelMode_ == DuelInputMode::SelectEnemySlot || duelMode_ == DuelInputMode::SelectAttackTarget) {
                        duelTargetSlot_ = s;
                        ui::NavInput n{}; n.accept = true; handleInput(n);
                        return true;
                    }
                }
            }
            // Click player creatures
            for (int s = 0; s < 4; ++s) {
                if (ptIn(x, y, L.plyCreatures[static_cast<size_t>(s)])) {
                    if (duelMode_ == DuelInputMode::SelectFriendlySlot) {
                        duelTargetSlot_ = s;
                        ui::NavInput n{}; n.accept = true; handleInput(n);
                        return true;
                    }
                    pendingHandCardIdx_ = -1;
                    // Clicking the same creature while selecting an attack target returns to BrowseBoard
                    // so mouse-only players can also inspect/click its sidebar Ability button cleanly.
                    if (duelMode_ == DuelInputMode::SelectAttackTarget && duelBoardSlot_ == s) {
                        duelMode_ = DuelInputMode::BrowseBoard;
                        duelHoverKind_ = DuelHoverKind::None;
                        duelHoverSlot_ = -1;
                        return true;
                    }
                    duelMode_ = DuelInputMode::BrowseBoard;
                    duelBoardSlot_ = s;
                    if (!kExpandedArena) setDuelPhase(DuelPhase::Combat, false);
                    std::string why;
                    if (engine_.canCreatureAttack(0, duelBoardSlot_, &why)) {
                        if (kExpandedArena && engine_.stage() == TurnStage::Main) advanceHumanPhase();
                        duelMode_ = DuelInputMode::SelectAttackTarget;
                        const auto& opp = engine_.player(1);
                        if (engine_.canAttackDirect(0, duelBoardSlot_) && !engine_.hasAnyEnemyCreature(0)) {
                            duelTargetSlot_ = -1;
                        } else {
                            duelTargetSlot_ = -1;
                            for (int os = 0; os < 4; ++os) {
                                if (opp.creatures[static_cast<size_t>(os)].has_value()) { duelTargetSlot_ = os; break; }
                            }
                            if (duelTargetSlot_ < 0 && engine_.canAttackDirect(0, duelBoardSlot_)) {
                                duelTargetSlot_ = -1;
                            }
                        }
                    } else if (!why.empty()) {
                        showNotice(why, 2.4f);
                    }
                    return true;
                }
            }
            // Click right sidebar Inspector preview card -> Zoom!
            if (!kExpandedArena && ptIn(x, y, {L.sidebar.x + (L.sidebar.w - 280) / 2, L.sidebar.y + 42, 280, 400})) {
                tryCycleOrOpenZoom();
                return true;
            }
            return true;
        }
    }
    return false;
}

void TcgUi::resolveCardInspector(const TcgCardDef*& outDef, bool& outFoil, bool& outFullArt,
                                 int& outAtk, int& outHp, int& outMaxHp,
                                 const TcgFieldCreature*& outBoardCreature) const {
    outDef = nullptr;
    outFoil = false;
    outFullArt = false;
    outAtk = -1;
    outHp = -1;
    outMaxHp = -1;
    outBoardCreature = nullptr;
    const auto& cat = TcgCatalog::shared();
    const auto& hum = engine_.player(0);
    const auto& opp = engine_.player(1);

    // Honor live mouse-hover card inspection first (creatures, fields, graveyards, player traps, hand)
    if (duelHoverKind_ == DuelHoverKind::EnemyField && opp.fieldCard.has_value()) {
        outDef = cat.findCard(opp.fieldCard->cardId);
        outFoil = opp.fieldCard->foil;
        outFullArt = opp.fieldCard->fullArt;
        return;
    }
    if (duelHoverKind_ == DuelHoverKind::PlayerField && hum.fieldCard.has_value()) {
        outDef = cat.findCard(hum.fieldCard->cardId);
        outFoil = hum.fieldCard->foil;
        outFullArt = hum.fieldCard->fullArt;
        return;
    }
    if (duelHoverKind_ == DuelHoverKind::EnemyGraveTop && !opp.graveyard.empty()) {
        const auto& g = opp.graveyard.back();
        outDef = cat.findCard(g.cardId);
        outFoil = g.foil;
        outFullArt = g.fullArt;
        return;
    }
    if (duelHoverKind_ == DuelHoverKind::PlayerGraveTop && !hum.graveyard.empty()) {
        const auto& g = hum.graveyard.back();
        outDef = cat.findCard(g.cardId);
        outFoil = g.foil;
        outFullArt = g.fullArt;
        return;
    }
    if (duelHoverKind_ == DuelHoverKind::PlayerTrap && duelHoverSlot_ >= 0 && duelHoverSlot_ < 3 &&
        hum.traps[static_cast<size_t>(duelHoverSlot_)].has_value()) {
        const auto& tr = *hum.traps[static_cast<size_t>(duelHoverSlot_)];
        outDef = cat.findCard(tr.cardId);
        outFoil = tr.foil;
        outFullArt = tr.fullArt;
        return;
    }
    if (duelHoverKind_ == DuelHoverKind::EnemyCreature && duelHoverSlot_ >= 0 && duelHoverSlot_ < 4 &&
        opp.creatures[static_cast<size_t>(duelHoverSlot_)].has_value()) {
        const auto& cr = *opp.creatures[static_cast<size_t>(duelHoverSlot_)];
        outDef = cat.findCard(cr.card.cardId);
        outFoil = cr.card.foil;
        outFullArt = cr.card.fullArt;
        outAtk = engine_.effectiveAtk(1, duelHoverSlot_);
        outHp = cr.currentHp;
        outMaxHp = cr.maxHp;
        outBoardCreature = &cr;
        return;
    }
    if (duelHoverKind_ == DuelHoverKind::PlayerCreature && duelHoverSlot_ >= 0 && duelHoverSlot_ < 4 &&
        hum.creatures[static_cast<size_t>(duelHoverSlot_)].has_value()) {
        const auto& cr = *hum.creatures[static_cast<size_t>(duelHoverSlot_)];
        outDef = cat.findCard(cr.card.cardId);
        outFoil = cr.card.foil;
        outFullArt = cr.card.fullArt;
        outAtk = engine_.effectiveAtk(0, duelHoverSlot_);
        outHp = cr.currentHp;
        outMaxHp = cr.maxHp;
        outBoardCreature = &cr;
        return;
    }
    if (duelHoverKind_ == DuelHoverKind::HandCard && duelHoverSlot_ >= 0 && duelHoverSlot_ < static_cast<int>(hum.hand.size())) {
        const auto& inst = hum.hand[static_cast<size_t>(duelHoverSlot_)];
        outDef = cat.findCard(inst.cardId);
        outFoil = inst.foil;
        outFullArt = inst.fullArt;
        return;
    }

    if (duelMode_ == DuelInputMode::SelectEnemySlot ||
        (duelMode_ == DuelInputMode::SelectAttackTarget && duelTargetSlot_ >= 0)) {
        if (duelTargetSlot_ >= 0 && duelTargetSlot_ < 4 && opp.creatures[static_cast<size_t>(duelTargetSlot_)].has_value()) {
            const auto& cr = *opp.creatures[static_cast<size_t>(duelTargetSlot_)];
            outDef = cat.findCard(cr.card.cardId);
            outFoil = cr.card.foil;
            outFullArt = cr.card.fullArt;
            outAtk = engine_.effectiveAtk(1, duelTargetSlot_);
            outHp = cr.currentHp;
            outMaxHp = cr.maxHp;
            outBoardCreature = &cr;
            return;
        }
    }

    if (duelMode_ == DuelInputMode::BrowseBoard || duelMode_ == DuelInputMode::SelectFriendlySlot) {
        const int s = (duelMode_ == DuelInputMode::SelectFriendlySlot) ? duelTargetSlot_ : duelBoardSlot_;
        if (s >= 0 && s < 4 && hum.creatures[static_cast<size_t>(s)].has_value()) {
            const auto& cr = *hum.creatures[static_cast<size_t>(s)];
            outDef = cat.findCard(cr.card.cardId);
            outFoil = cr.card.foil;
            outFullArt = cr.card.fullArt;
            outAtk = engine_.effectiveAtk(0, s);
            outHp = cr.currentHp;
            outMaxHp = cr.maxHp;
            outBoardCreature = &cr;
            return;
        }
    }

    const bool usePending = (duelMode_ == DuelInputMode::EnergyChoice ||
                             duelMode_ == DuelInputMode::SelectFriendlySlot ||
                             duelMode_ == DuelInputMode::SelectEnemySlot);
    const int hIdx = (usePending && pendingHandCardIdx_ >= 0) ? pendingHandCardIdx_ : duelHandIdx_;
    if (hIdx >= 0 && hIdx < static_cast<int>(hum.hand.size())) {
        const auto& inst = hum.hand[static_cast<size_t>(hIdx)];
        outDef = cat.findCard(inst.cardId);
        outFoil = inst.foil;
        outFullArt = inst.fullArt;
    }
}

bool TcgUi::resolveZoomCard(const TcgCardDef*& outDef,
                            bool& outFoil,
                            bool& outFullArt,
                            int& outAtk,
                            int& outHp,
                            int& outMaxHp,
                            std::vector<std::pair<bool, bool>>* outAlbumVariants) const {
    outDef = nullptr;
    outFoil = false;
    outFullArt = false;
    outAtk = -1;
    outHp = -1;
    outMaxHp = -1;
    if (outAlbumVariants) outAlbumVariants->clear();

    const auto& cat = TcgCatalog::shared();

    switch (screen_) {
        case TcgScreen::BoosterShop: {
            if (boosterPhase_ != BoosterPhase::CardReveal || lastPack_.empty()) return false;
            const int n = static_cast<int>(lastPack_.size());
            const int f = std::clamp(boosterRevealFocusIdx_, 0, n - 1);
            if (f >= static_cast<int>(revealedCards_.size()) || !revealedCards_[static_cast<size_t>(f)]) {
                return false;
            }
            const auto& pull = lastPack_[static_cast<size_t>(f)];
            outDef = cat.findCard(pull.cardId);
            outFoil = pull.foil;
            outFullArt = pull.fullArt;
            return outDef != nullptr;
        }

        case TcgScreen::DeckBuilder: {
            auto entries = buildDeckOwnedEntries();
            if (entries.empty()) return false;
            const int f = std::clamp(deckFocusIdx_, 0, static_cast<int>(entries.size()) - 1);
            const auto& sel = entries[static_cast<size_t>(f)];
            outDef = cat.findCard(sel.cardId);
            outFoil = sel.foil;
            outFullArt = sel.fullArt;
            return outDef != nullptr;
        }

        case TcgScreen::Album: {
            auto entries = buildAlbumCatalogEntries();
            if (entries.empty()) return false;
            const int f = std::clamp(albumFocusIdx_, 0, static_cast<int>(entries.size()) - 1);
            const auto& sel = entries[static_cast<size_t>(f)];
            // NEVER reveal unowned mystery cards!
            if (sel.totalOwned() <= 0) return false;
            outDef = cat.findCard(sel.cardId);
            if (!outDef) return false;

            std::vector<std::pair<bool, bool>> vars;
            if (sel.ownedFullArt > 0 && outDef->hasFullArt && !outDef->isBasicEnergy()) vars.push_back({false, true});
            if (sel.ownedFoil > 0) vars.push_back({true, false});
            if (sel.ownedNormal > 0) vars.push_back({false, false});
            if (vars.empty()) vars.push_back({false, false});

            const int vi = std::clamp(zoomVariantIdx_, 0, static_cast<int>(vars.size()) - 1);
            outFoil = vars[static_cast<size_t>(vi)].first;
            outFullArt = vars[static_cast<size_t>(vi)].second;
            if (outAlbumVariants) *outAlbumVariants = std::move(vars);
            return true;
        }

        case TcgScreen::DuelArena: {
            if (!engine_.isActive() || duelPaused_ || engine_.isGameOver()) return false;
            if (engine_.hasPendingTrapPrompt()) {
                const auto& tp = engine_.pendingTrapPrompt();
                const auto& owner = engine_.player(tp.trapOwner);
                const int eligCount = static_cast<int>(tp.eligibleTrapSlots.size());
                if (eligCount <= 0) return false;
                const int selElig = std::clamp(trapSelectedEligibleIdx_, 0, eligCount - 1);
                const int slot = tp.eligibleTrapSlots[static_cast<size_t>(selElig)];
                if (slot < 0 || slot >= 3 || !owner.traps[static_cast<size_t>(slot)].has_value()) return false;
                const auto& inst = *owner.traps[static_cast<size_t>(slot)];
                outDef = cat.findCard(inst.cardId);
                outFoil = inst.foil;
                outFullArt = inst.fullArt;
                return outDef != nullptr;
            }
            const TcgFieldCreature* boardCr = nullptr;
            resolveCardInspector(outDef, outFoil, outFullArt, outAtk, outHp, outMaxHp, boardCr);
            return outDef != nullptr;
        }

        case TcgScreen::MainMenu:
        default:
            return false;
    }
}

bool TcgUi::tryCycleOrOpenZoom() {
    if (zoomMode_ == CardZoomMode::Off) {
        const TcgCardDef* def = nullptr;
        bool foil = false, fa = false;
        int atk = -1, hp = -1, maxHp = -1;
        if (!resolveZoomCard(def, foil, fa, atk, hp, maxHp)) {
            if (screen_ == TcgScreen::Album) {
                auto entries = buildAlbumCatalogEntries();
                if (!entries.empty()) {
                    const int f = std::clamp(albumFocusIdx_, 0, static_cast<int>(entries.size()) - 1);
                    if (entries[static_cast<size_t>(f)].totalOwned() <= 0) {
                        showNotice(tcgText("Carta misteriosa ainda não descoberta!"), 2.2f);
                    }
                }
            } else if (screen_ == TcgScreen::BoosterShop && boosterPhase_ == BoosterPhase::CardReveal) {
                showNotice(tcgText("Revele a carta primeiro para dar zoom!"), 2.0f);
            }
            return false;
        }
        zoomVariantIdx_ = 0;
        zoomMode_ = CardZoomMode::Card80;
        return true;
    }
    if (zoomMode_ == CardZoomMode::Card80) {
        zoomMode_ = CardZoomMode::FullScreenArt;
        return true;
    }
    zoomMode_ = CardZoomMode::Off;
    return true;
}

void TcgUi::handleZoomInput(const ui::NavInput& nav) {
    const TcgCardDef* def = nullptr;
    bool foil = false, fa = false;
    int atk = -1, hp = -1, maxHp = -1;
    std::vector<std::pair<bool, bool>> albumVars;
    if (!resolveZoomCard(def, foil, fa, atk, hp, maxHp, &albumVars)) {
        zoomMode_ = CardZoomMode::Off;
        return;
    }

    if (nav.back || nav.esc) {
        zoomMode_ = CardZoomMode::Off;
        return;
    }
    if (kExpandedArena && screen_ == TcgScreen::DuelArena) {
        if (nav.r3) zoomMode_ = CardZoomMode::Off;
        if (nav.r3 || nav.accept || nav.triangle) return;
    }
    if (nav.r3 || nav.accept) {
        tryCycleOrOpenZoom();
        return;
    }
    if (nav.triangle) {
        zoomMode_ = (zoomMode_ == CardZoomMode::Card80) ? CardZoomMode::FullScreenArt : CardZoomMode::Card80;
        return;
    }

    // Cycle owned variants inside Album zoom when multiple variants exist (Padrão / Foil / Full-Art)
    if ((nav.l1 || nav.r1) && screen_ == TcgScreen::Album && albumVars.size() > 1) {
        const int n = static_cast<int>(albumVars.size());
        zoomVariantIdx_ = (zoomVariantIdx_ + (nav.r1 ? 1 : n - 1)) % n;
        return;
    }

    // Seamless card browsing while staying inside Zoom!
    if (!(nav.left || nav.right || nav.up || nav.down)) return;

    if (screen_ == TcgScreen::BoosterShop && boosterPhase_ == BoosterPhase::CardReveal && !lastPack_.empty()) {
        if (nav.left || nav.right) {
            const int n = static_cast<int>(lastPack_.size());
            const int step = nav.right ? 1 : (n - 1);
            for (int k = 1; k <= n; ++k) {
                const int cand = (boosterRevealFocusIdx_ + k * step) % n;
                if (cand < static_cast<int>(revealedCards_.size()) && revealedCards_[static_cast<size_t>(cand)]) {
                    boosterRevealFocusIdx_ = cand;
                    break;
                }
            }
        }
        return;
    }

    if (screen_ == TcgScreen::DeckBuilder) {
        auto entries = buildDeckOwnedEntries();
        if (!entries.empty()) {
            if (nav.left)  deckFocusIdx_ = std::max(0, deckFocusIdx_ - 1);
            if (nav.right) deckFocusIdx_ = std::min(static_cast<int>(entries.size()) - 1, deckFocusIdx_ + 1);
            if (nav.up)    deckFocusIdx_ = std::max(0, deckFocusIdx_ - AlbumLayout::kCols);
            if (nav.down)  deckFocusIdx_ = std::min(static_cast<int>(entries.size()) - 1, deckFocusIdx_ + AlbumLayout::kCols);
            clampDeckSelection(entries);
        }
        return;
    }

    if (screen_ == TcgScreen::Album) {
        auto entries = buildAlbumCatalogEntries();
        if (!entries.empty()) {
            const int n = static_cast<int>(entries.size());
            const int dir = (nav.right || nav.down) ? 1 : -1;
            int idx = std::clamp(albumFocusIdx_, 0, n - 1);
            for (int step = 1; step < n; ++step) {
                const int cand = idx + dir * step;
                if (cand < 0 || cand >= n) break;
                if (entries[static_cast<size_t>(cand)].totalOwned() > 0) {
                    albumFocusIdx_ = cand;
                    zoomVariantIdx_ = 0;
                    clampAlbumSelection(entries);
                    break;
                }
            }
        }
        return;
    }

    if (screen_ == TcgScreen::DuelArena && engine_.isActive()) {
        if (engine_.hasPendingTrapPrompt()) {
            const int eligCount = static_cast<int>(engine_.pendingTrapPrompt().eligibleTrapSlots.size());
            if (eligCount > 1 && (nav.left || nav.right || nav.up || nav.down)) {
                const bool fwd = nav.right || nav.down;
                trapSelectedEligibleIdx_ = (trapSelectedEligibleIdx_ + (fwd ? 1 : eligCount - 1)) % eligCount;
            }
            return;
        }
        duelHoverKind_ = DuelHoverKind::None;
        duelHoverSlot_ = -1;
        const auto& hum = engine_.player(0);
        if (duelMode_ == DuelInputMode::BrowseHand && !hum.hand.empty() && (nav.left || nav.right)) {
            const int hc = static_cast<int>(hum.hand.size());
            duelHandIdx_ = (duelHandIdx_ + (nav.right ? 1 : hc - 1)) % hc;
        } else if (duelMode_ == DuelInputMode::BrowseBoard && (nav.left || nav.right)) {
            const int step = nav.right ? 1 : 3;
            for (int k = 1; k <= 4; ++k) {
                const int cand = (duelBoardSlot_ + k * step) % 4;
                if (hum.creatures[static_cast<size_t>(cand)].has_value()) {
                    duelBoardSlot_ = cand;
                    break;
                }
            }
        }
    }
}

bool TcgUi::handleZoomPointer(int x, int y, bool clicked, int wheelDelta) {
    if (wheelDelta != 0) {
        ui::NavInput n{};
        if (wheelDelta > 0) n.left = true;
        else n.right = true;
        handleZoomInput(n);
        return true;
    }
    if (!clicked) return false;

    const TcgCardDef* def = nullptr;
    bool foil = false, fa = false;
    int atk = -1, hp = -1, maxHp = -1;
    std::vector<std::pair<bool, bool>> albumVars;
    if (!resolveZoomCard(def, foil, fa, atk, hp, maxHp, &albumVars)) {
        zoomMode_ = CardZoomMode::Off;
        return true;
    }

    if (zoomMode_ == CardZoomMode::Card80) {
        const int zh = (kH * 80) / 100;
        const int zw = (zh * 280) / 400;
        const ui::Rect cardR{(kW - zw) / 2, (kH - 52 - zh) / 2 + 8, zw, zh};

        if (kExpandedArena && screen_ == TcgScreen::DuelArena) {
            if (!ptIn(x, y, cardR)) zoomMode_ = CardZoomMode::Off;
            return true;
        }
        // Album variant switcher pills above card when >1 owned variant
        if (screen_ == TcgScreen::Album && albumVars.size() > 1) {
            const int pillW = 128, gap = 10;
            const int totW = static_cast<int>(albumVars.size()) * pillW + (static_cast<int>(albumVars.size()) - 1) * gap;
            const int sx = (kW - totW) / 2;
            for (size_t i = 0; i < albumVars.size(); ++i) {
                if (ptIn(x, y, {sx + static_cast<int>(i) * (pillW + gap), 16, pillW, 34})) {
                    zoomVariantIdx_ = static_cast<int>(i);
                    return true;
                }
            }
        }

        // Bottom bar buttons: Ver Arte em Tela Cheia vs Fechar
        const ui::Rect artBtn{kW / 2 - 270, kH - 58, 286, 42};
        const ui::Rect closeBtn{kW / 2 + 30, kH - 58, 220, 42};
        if (ptIn(x, y, artBtn) || ptIn(x, y, cardR)) {
            zoomMode_ = CardZoomMode::FullScreenArt;
            return true;
        }
        if (ptIn(x, y, closeBtn)) {
            zoomMode_ = CardZoomMode::Off;
            return true;
        }
        // Clicking dimmed backdrop outside card closes zoom
        zoomMode_ = CardZoomMode::Off;
        return true;
    }

    // In FullScreenArt mode, any click closes zoom cleanly
    zoomMode_ = CardZoomMode::Off;
    return true;
}

void TcgUi::render(ui::Canvas& canvas, const ui::Fonts& defaultFonts, float nowSeconds) const {
    const ui::Fonts* selectedFonts = &defaultFonts;
    if (kExpandedArena && screen_ == TcgScreen::DuelArena) {
        static ui::Fonts arenaFonts;
        static const bool loaded = [] {
            const auto path = platform::assetDir() + "/loft/tcg/arena/fonts/InterDisplay-";
            return arenaFonts.regular.load(path + "Regular.ttf") &&
                   arenaFonts.semibold.load(path + "SemiBold.ttf") && arenaFonts.bold.load(path + "Bold.ttf");
        }();
        if (loaded) {
            arenaFonts.setScale(defaultFonts.scale());
            selectedFonts = &arenaFonts;
        }
    }
    const auto& fonts = *selectedFonts;
    canvas.gradientV({0, 0, canvas.width(), canvas.height()}, kBgTop, kBgBot);

    switch (screen_) {
        case TcgScreen::MainMenu:
            renderMainMenu(canvas, fonts, nowSeconds);
            break;
        case TcgScreen::BoosterShop:
            renderBoosterShop(canvas, fonts, nowSeconds);
            break;
        case TcgScreen::DeckBuilder:
            renderDeckBuilder(canvas, fonts, nowSeconds);
            break;
        case TcgScreen::Album:
            renderAlbum(canvas, fonts, nowSeconds);
            break;
        case TcgScreen::DuelArena:
            renderDuelArena(canvas, fonts, nowSeconds);
            break;
    }

    if (zoomMode_ != CardZoomMode::Off) {
        renderCardZoomOverlay(canvas, fonts, nowSeconds);
    }

    renderNoticeBanner(canvas, fonts);
}

// A metal-edged decision tray sits on top of the live playmat.
static void drawDecisionTray(ui::Canvas& canvas, ui::Rect box, int frameIndex) {
    canvas.fillRect({0, 0, kW, kH}, ui::rgba(8, 12, 20, 90));
    canvas.fillRect({box.x + 3, box.y + 8, box.w, box.h}, ui::rgba(8, 7, 12, 164), 14);
    canvas.fillRect(box, ui::rgba(24, 26, 37), 14);
    drawLobbyArt(canvas, frameIndex, box);
}

void TcgUi::renderMainMenu(ui::Canvas& canvas, const ui::Fonts& fonts, float /*nowSec*/) const {
    using ui::Str;
    const LobbyLayout layout{duelExpansion_};
    const auto banner = layout.carousel;
    auto drawSlide = [&](int index, int offset) {
        auto slide = banner;
        slide.x += offset;
        const bool support = index == 1;
        drawLobbyArt(canvas, support ? 15 : 6, slide);
        canvas.gradientH({slide.x, banner.y, 850, banner.h}, ui::rgba(19, 16, 27, 235), ui::rgba(19, 16, 27, 0));
        const int x = slide.x + 42;
        fonts.semibold.draw(canvas, ui::tr(support ? Str::TcgSupportBadge : Str::TcgLaunch), x, 69, 19, kGold);
        fonts.bold.draw(canvas, ui::tr(support ? Str::SupportProject : Str::TcgChronicles), x, 111, 54, kTextPrimary);
        int y = 196;
        for (const auto& line : fonts.regular.wrap(ui::tr(support ? Str::TcgSupportGold : Str::TcgSetDescription), 21, 550, 4)) {
            fonts.regular.draw(canvas, line, x, y, 21, kTextPrimary);
            y += 29;
        }
        const std::string shop = ui::tr(support ? Str::TcgSupportCta : Str::TcgGoShop);
        drawButton(canvas, fonts, {x, 327, fonts.bold.measure(shop, 20) + 44, 54}, shop, menuCarouselFocused_, kGold, false, 20);
    };
    canvas.setClip(banner);
    const float t = carouselSlideRemaining_ / kCarouselSlideSec;
    const int offset = carouselDirection_ * int(std::lround(banner.w * t * t * (3.0f - 2.0f * t)));
    if (offset != 0) {
        const int previous = (lobbyCarouselIdx_ - carouselDirection_ + kLobbyCarouselSlides) % kLobbyCarouselSlides;
        drawSlide(previous, offset - carouselDirection_ * banner.w);
    }
    drawSlide(lobbyCarouselIdx_, offset);
    canvas.resetClip();
    canvas.strokeRect(banner, menuCarouselFocused_ ? kEmerald : kGold, menuCarouselFocused_ ? 3 : 1, 14);
    drawGoldPill(canvas, fonts, banner.x + banner.w - 18, banner.y + 36, gold_);

    constexpr Str titles[] = {Str::TcgAI, Str::TcgLocal, Str::TcgOnline, Str::TcgBoosters, Str::TcgBuilder, Str::TcgAlbum};
    constexpr Str tiers[] = {Str::TcgApprentice, Str::TcgKnight, Str::TcgArchmage};
    for (int i = 0; i < 6; ++i) {
        const auto r = layout.actionCardRect(i);
        const bool focus = !menuCarouselFocused_ && menuFocusIdx_ == i;
        drawLobbyArt(canvas, i, r);
        if (i != 4)
            canvas.gradientV({r.x, r.y + r.h / 2, r.w, r.h - r.h / 2}, ui::rgba(8, 12, 17, 0), ui::rgba(8, 12, 17, 215));
        canvas.strokeRect(r, focus ? kEmerald : kBorderMuted, focus ? 3 : 1, 14);
        const bool difficulty = i == 0 && menuFocusIdx_ == 0;
        const int titleY = r.y + r.h - (difficulty || i == 1 || i == 2 ? 100 : 64);
        fonts.bold.drawTruncated(canvas, ui::tr(titles[i]), r.x + 22, titleY, focus ? 40 : 32, r.w - 80, kTextPrimary);
        if (difficulty) {
            const auto pill = layout.aiTierPill();
            const std::string text = std::string(ui::tr(Str::TcgDifficulty)) + tcgText(" [L2/R2]   ‹ ") +
                                     ui::tr(tiers[static_cast<int>(selectedAiTier_)]) + " ›";
            drawButton(canvas, fonts, pill, text, false, kEmerald, false, 16);
        }
        if (i == 0) drawLobbyArt(canvas, 7, {r.x + r.w - 77, r.y + r.h - 77, 61, 66});
        if (i == 1 || i == 2)
            fonts.semibold.draw(canvas, ui::tr(Str::TcgUnavailable), r.x + 23, r.y + r.h - 44, 20, kTextSec);
    }
    const std::string lobbyNavHint = std::string(tcgText("[Setas] Navegar   •   [X] Confirmar")) +
                                     "   •   " + tcgText("[O / Esc] ") + ui::tr(Str::Back);
    fonts.semibold.draw(canvas, lobbyNavHint, 34, 1031, 18, kTextSec);
    drawButton(canvas, fonts, layout.actionCardRect(6), tcgText("Sair do Loft"), !menuCarouselFocused_ && menuFocusIdx_ == 6, kDanger, false, 18);

    if (supportAmountOpen_) {
        const ui::Rect panel{580, 338, 760, 428};
        drawDecisionTray(canvas, panel, 11);
        fonts.bold.draw(canvas, tcgText("Escolha quanto apoiar"), 640, 384, 38, kTextPrimary);
        fonts.semibold.draw(canvas, tcgText(supportPilotCheckout_ ? "Piloto de R$ 1,00" : "R$ 1,00 a R$ 1.000,00"), 640, 445, 24, kTextSec);
        const auto brl = [](int cents) {
            return "R$ " + fmtDots(cents / 100) + "," + (cents % 100 < 10 ? "0" : "") + std::to_string(cents % 100);
        };
        const auto value = brl(supportAmountMinor_) + "  •  " + fmtDots(supportAmountMinor_) + " Gold";
        fonts.bold.draw(canvas, value, 960 - fonts.bold.measure(value, 28) / 2, 523, 28, kTextPrimary);
        if (!supportPilotCheckout_) {
            drawButton(canvas, fonts, kSupportMinus, "−", supportHoverBtn_ == 0, kGold);
            drawButton(canvas, fonts, kSupportPlus, "+", supportHoverBtn_ == 1, kGold);
            drawButton(canvas, fonts, kSupportStep, brl(kSupportSteps[supportStepIndex_]), supportHoverBtn_ == 2, kGold);
        }
        drawButton(canvas, fonts, kSupportCancel, tcgText("Voltar"), supportHoverBtn_ == 3, kGold);
        const auto status = !supportCheckoutEnabled_ ? tcgText("Checkout desativado") :
                            gold_ < 0 ? tcgText("Conta com pendência") :
                            supportLiveCheckout_ ? tcgText("Continuar para pagar") : tcgText("Checkout de teste");
        drawButton(canvas, fonts, kSupportConfirm, status, supportHoverBtn_ < 0 || supportHoverBtn_ == 4, kGold,
                   !supportCheckoutEnabled_ || gold_ < 0);
        const auto hint = tcgText("[Esq/Dir] Valor  •  [Cima/Baixo] Passo  •  [X] Continuar  •  [O] Voltar");
        fonts.semibold.draw(canvas, hint, 960 - fonts.semibold.measure(hint, 16) / 2, 728, 16, kTextSec);
    }
    if (unavailableModalKind_ != 0) {
        renderUnavailableModal(canvas, fonts);
    }
}

void TcgUi::renderUnavailableModal(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    LobbyLayout LL{duelExpansion_};
    const bool isOnline = (unavailableModalKind_ == 2);
    const ui::Color accent = isOnline ? ui::rgba(168, 85, 247) : ui::rgba(148, 163, 184);

    canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 185));
    const ui::Rect box{kW / 2 - 390, 310, 780, 420};
    canvas.fillRect({box.x + 8, box.y + 12, box.w, box.h}, ui::rgba(0, 0, 0, 155), 22);
    canvas.fillRect(box, kPanel, 22);
    canvas.strokeRect(box, accent, 3, 22);

    const char* badge = tcgText("MODO INDISPONÍVEL");
    const int bw = fonts.bold.measure(badge, 14) + 28;
    const ui::Rect bp{kW / 2 - bw / 2, box.y + 28, bw, 30};
    canvas.fillRect(bp, ui::withAlpha(accent, 48), 15);
    canvas.strokeRect(bp, accent, 1, 15);
    fonts.bold.draw(canvas, badge, bp.x + 14, fonts.bold.centeredY(bp.y, bp.h, 14), 14, accent);

    const char* title = isOnline ? tcgText("Duelo Online (P2P)") : tcgText("Duelo Local (2 Jogadores)");
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 30)) / 2, box.y + 78, 30, kTextPrimary);

    std::string msg;
    if (isOnline) {
        msg = !p2pRoomCode_.empty()
                  ? (tcgText("Sala P2P do Loft detectada (") + p2pRoomCode_ + tcgText("), porém o transporte de duelo online em rede para o PSBox TCG ainda está indisponível nesta versão."))
                  : tcgText("O transporte de duelo online em rede para o PSBox TCG ainda está indisponível nesta versão. Use Duelo contra IA para jogar e ganhar Gold!");
    } else {
        msg = tcgText("O duelo local para 2 jogadores no mesmo console ainda está indisponível nesta versão do PSBox TCG. Utilize Duelo contra IA (Aprendiz, Cavaleiro ou Arquimago).");
    }
    auto lines = fonts.regular.wrap(msg, 18, box.w - 84, 4);
    int ly = box.y + 142;
    for (const auto& l : lines) {
        fonts.regular.draw(canvas, l, box.x + (box.w - fonts.regular.measure(l, 18)) / 2, ly, 18, kTextSec);
        ly += 28;
    }

    drawButton(canvas, fonts, LL.unavailCloseBtn, tcgText("[X / O] Entendido"), true, accent, false, 19);
}

void TcgUi::renderBoosterShop(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const auto& bal = cat.balance();
    BoosterLayout BL;

    canvas.fillRect({0, 0, kW, 88}, ui::rgba(10, 16, 30, 235));
    canvas.fillRect({0, 88, kW, 2}, ui::rgba(250, 204, 21, 100));
    fonts.bold.draw(canvas, tcgText("LOJA DE BOOSTERS — SET #01: ") + bal.setName, 54, 26, 28, kGold);
    const std::string pStr = tcgText("Pacotes Abertos: ") + std::to_string(profile_.packsOpened);
    const int pw = fonts.semibold.measure(pStr, 17);
    fonts.semibold.draw(canvas, pStr, kW - 260 - pw, 33, 17, kTextSec);
    drawGoldPill(canvas, fonts, kW - 42, 44, gold_);

    // Determine inner pack rarity aura color for opening spectacle
    ui::Color packRarityGlow = kGold;
    for (const auto& p : lastPack_) {
        if (p.rarity == TcgRarity::Legendary || p.fullArt) { packRarityGlow = kGold; break; }
        if (p.rarity == TcgRarity::Epic) packRarityGlow = ui::rgba(192, 132, 252);
        else if ((p.rarity == TcgRarity::Rare || p.foil) && packRarityGlow == kGold) packRarityGlow = kBorderFocus;
    }

    if (boosterPhase_ == BoosterPhase::Idle || boosterPhase_ == BoosterPhase::PackShake) {
        const bool shaking = (boosterPhase_ == BoosterPhase::PackShake);

        // Compute unique collection progress (overall & per-element) for Left Column
        std::set<std::string> uniqueOwned;
        for (const auto& e : profile_.collection) {
            if (e.count > 0) uniqueOwned.insert(e.cardId);
        }
        const int totalCatalogCards = static_cast<int>(cat.cards().size());
        std::array<int, kElementCount> elemOwned{};
        std::array<int, kElementCount> elemTotal{};
        for (const auto& c : cat.cards()) {
            const int ei = static_cast<int>(c.element);
            if (ei >= 0 && ei < kElementCount) {
                ++elemTotal[static_cast<size_t>(ei)];
                if (uniqueOwned.count(c.id)) ++elemOwned[static_cast<size_t>(ei)];
            }
        }

#if defined(__linux__) && !defined(__ANDROID__)
        using ui::Str;
        drawLobbyArt(canvas, 8, {0, 0, kW, kH});
        const auto ink = ui::rgba(69, 39, 24);
        constexpr Str elements[] = {Str::TcgFire, Str::TcgFrost, Str::TcgNature, Str::TcgLight, Str::TcgShadow};
        constexpr Str rarities[] = {Str::TcgCommon, Str::TcgUncommon, Str::TcgRare, Str::TcgEpic, Str::TcgLegendary};
        fonts.bold.drawTruncated(canvas, ui::tr(Str::TcgCollection), 1305, 410, 24, 221, ink);
        fonts.bold.drawTruncated(canvas, ui::tr(Str::TcgOdds), 1574, 410, 24, 230, ink);
        int ownedInSet = 0;
        for (int count : elemOwned) ownedInSet += count;
        fonts.bold.draw(canvas, std::to_string(ownedInSet) + "/" + std::to_string(totalCatalogCards),
                        1305, 452, 32, ink);
        auto bookRow = [&](int x, int y, Str label, const std::string& value) {
            const int valueWidth = fonts.semibold.measure(value, 20);
            fonts.regular.drawTruncated(canvas, ui::tr(label), x, y, 20, 223 - valueWidth - 9, ink);
            fonts.semibold.draw(canvas, value, x + 223 - valueWidth, y, 20, ink);
        };
        for (int i = 0; i < kElementCount; ++i)
            bookRow(1305, 510 + i * 40, elements[i], std::to_string(elemOwned[i]) + "/" + std::to_string(elemTotal[i]));
        double totalWeight = 0;
        for (double weight : bal.rarityProbPct) totalWeight += std::max(0.0, weight);
        for (int i = 0; i < kRarityCount; ++i) {
            const double pct = totalWeight > 0 ? 100 * std::max(0.0, bal.rarityProbPct[i]) / totalWeight
                                                : (i == 0 ? 100.0 : 0.0);
            auto rate = fmtPct(pct);
            if (ui::language() != ui::Language::English) std::replace(rate.begin(), rate.end(), '.', ',');
            bookRow(1574, 470 + i * 50, rarities[i], rate);
        }

        auto pack = BL.packIdle;
        if (shaking) {
            pack.x += static_cast<int>(std::sin(boosterAnimSec_ * 68.0f) * 14);
            pack.y += static_cast<int>(std::cos(boosterAnimSec_ * 56.0f) * 6);
        } else {
            pack.y += static_cast<int>(std::sin(nowSec * 2.1f) * 7.0f) - 14;
        }
        if (auto image = loadBoosterPackArt(cat, bal.setCode, pack.w, pack.h))
            canvas.drawImage(*image, pack.x, pack.y);

        const auto plaque = ui::rgba(29, 24, 27, 247);
        canvas.fillRect({29, 19, 640, 74}, plaque, 12);
        fonts.bold.draw(canvas, ui::tr(Str::TcgBoosters), 49, 36, 31, kTextPrimary);
        const int setX = 67 + fonts.bold.measure(ui::tr(Str::TcgBoosters), 31);
        fonts.semibold.drawTruncated(canvas, bal.setName + " · " + bal.setCode, setX, 46, 18, 650 - setX, kGold);
        canvas.fillRect({1410, 19, 480, 64}, plaque, 12);
        fonts.semibold.draw(canvas, ui::trf(Str::TcgOpened, std::to_string(profile_.packsOpened)), 1432, 39, 20, kTextPrimary);
        drawGoldPill(canvas, fonts, 1876, 51, gold_);
        drawButton(canvas, fonts, BL.backBtn, ui::tr(Str::Back),
                   boosterFocusBtn_ == 1, kBorderFocus, shaking, 19);
        drawButton(canvas, fonts, BL.buyBtn, ui::trf(Str::TcgBuyPack, std::to_string(bal.cardsPerPack),
                   fmtDots(bal.boosterPriceGold)), boosterFocusBtn_ == 0, kGold, shaking || gold_ < bal.boosterPriceGold, 22);
        const std::string idleNavHint = std::string(tcgText("[Setas] Navegar   •   [X] Confirmar")) +
                                        "   •   " + tcgText("[O / Esc] ") + ui::tr(Str::Back);
        const int hintPx = 16;
        const int hintW = fonts.semibold.measure(idleNavHint, hintPx);
        const int gapLeft = BL.backBtn.x + BL.backBtn.w + 16;
        const int gapRight = BL.buyBtn.x - 16;
        if (gapRight > gapLeft + 120) {
            const int pillW = std::min(gapRight - gapLeft, hintW + 32);
            const ui::Rect hintPill{gapLeft + (gapRight - gapLeft - pillW) / 2, BL.backBtn.y + (BL.backBtn.h - 36) / 2, pillW, 36};
            canvas.fillRect(hintPill, ui::rgba(14, 18, 28, 212), 18);
            fonts.semibold.drawTruncated(canvas, idleNavHint, hintPill.x + 16,
                                         fonts.semibold.centeredY(hintPill.y, hintPill.h, hintPx),
                                         hintPx, pillW - 32, kTextSec);
        }
        return;
#else
        const int ownedUniqueCount = static_cast<int>(uniqueOwned.size());
        // COLUMN 1 (LEFT): Collection Progress Summary (X/100 + 5 Element Icons owned/20)
        canvas.fillRect(BL.leftCol, kPanel, 22);
        canvas.strokeRect(BL.leftCol, kBorderMuted, 2, 22);
        fonts.bold.draw(canvas, tcgText("SUA COLEÇÃO"), BL.leftCol.x + 28, BL.leftCol.y + 26, 23, kTextPrimary);
        fonts.semibold.draw(canvas, tcgText("Set #01: ") + bal.setName, BL.leftCol.x + 28, BL.leftCol.y + 58, 15, kTextSec);

        const ui::Rect progBox{BL.leftCol.x + 26, BL.leftCol.y + 94, BL.leftCol.w - 52, 114};
        canvas.fillRect(progBox, kPanelSub, 14);
        canvas.strokeRect(progBox, kGoldBorder, 1, 14);
        const std::string fracStr = std::to_string(ownedUniqueCount) + "/" + std::to_string(totalCatalogCards);
        fonts.bold.draw(canvas, fracStr, progBox.x + 20, progBox.y + 14, 34, kGold);
        fonts.semibold.draw(canvas, tcgText("cartas únicas obtidas"), progBox.x + 20, progBox.y + 54, 15, kTextSec);
        const int pctCol = (totalCatalogCards > 0) ? (ownedUniqueCount * 100 / totalCatalogCards) : 0;
        const std::string pctStr = std::to_string(pctCol) + "%";
        fonts.bold.draw(canvas, pctStr, progBox.x + progBox.w - 20 - fonts.bold.measure(pctStr, 22), progBox.y + 22, 22, kEmerald);
        canvas.fillRect({progBox.x + 20, progBox.y + 84, progBox.w - 40, 12}, ui::rgba(10, 16, 30, 220), 6);
        const float colRatio = (totalCatalogCards > 0) ? static_cast<float>(ownedUniqueCount) / static_cast<float>(totalCatalogCards) : 0.0f;
        if (ownedUniqueCount > 0) {
            canvas.fillRect({progBox.x + 20, progBox.y + 84, std::max(8, static_cast<int>((progBox.w - 40) * colRatio)), 12}, kEmerald, 6);
        }

        canvas.fillRect({BL.leftCol.x + 28, BL.leftCol.y + 228, BL.leftCol.w - 56, 1}, ui::rgba(255, 255, 255, 26));
        fonts.bold.draw(canvas, tcgText("Progresso por Elemento"), BL.leftCol.x + 28, BL.leftCol.y + 246, 18, kTextPrimary);

        for (int ei = 0; ei < kElementCount; ++ei) {
            const TcgElement elem = static_cast<TcgElement>(ei);
            const auto& ev = elementVisual(elem);
            const ui::Rect row{BL.leftCol.x + 26, BL.leftCol.y + 286 + ei * 86, BL.leftCol.w - 52, 72};
            canvas.fillRect(row, kPanelSub, 12);
            canvas.strokeRect(row, ui::withAlpha(ev.color, 110), 1, 12);

            drawElementHexBadge(canvas, fonts, row.x + 32, row.y + row.h / 2, 18, elem, "");
            fonts.bold.draw(canvas, ev.name, row.x + 64, row.y + 14, 18, kTextPrimary);

            const int eo = elemOwned[static_cast<size_t>(ei)];
            const int et = std::max(1, elemTotal[static_cast<size_t>(ei)]);
            const std::string eCountStr = std::to_string(eo) + "/" + std::to_string(et);
            fonts.bold.draw(canvas, eCountStr, row.x + row.w - 18 - fonts.bold.measure(eCountStr, 19),
                            row.y + 12, 19, ev.light);

            const int barX = row.x + 64;
            const int barW = row.w - 84;
            canvas.fillRect({barX, row.y + 46, barW, 10}, ui::rgba(10, 16, 30, 220), 5);
            if (eo > 0) {
                const int fillW = std::max(6, static_cast<int>(std::lround(barW * static_cast<double>(eo) / static_cast<double>(et))));
                canvas.fillRect({barX, row.y + 46, fillW, 10}, ev.color, 5);
            }
        }

        // COLUMN 2 (CENTER): Static background circle + floating Booster Pack + ONLY "5 cartas"
        canvas.fillRect(BL.centerCol, ui::rgba(14, 21, 40, 210), 22);
        canvas.strokeRect(BL.centerCol, ui::rgba(250, 204, 21, 75), 2, 22);

        // STATIC backdrop sphere — strictly anchored to BL.packIdle center (NEVER moves with the floating pack!)
        const float fixedCx = static_cast<float>(BL.packIdle.x + BL.packIdle.w / 2);
        const float fixedCy = static_cast<float>(BL.packIdle.y + BL.packIdle.h / 2);
        canvas.fillCircle(fixedCx, fixedCy, 220.0f,
                          shaking ? ui::rgba(250, 204, 21, 40) : ui::rgba(249, 115, 22, 34));
        canvas.fillCircle(fixedCx, fixedCy, 168.0f, ui::rgba(250, 204, 21, shaking ? 32 : 16));

        const float shakeProg = shaking ? std::clamp(boosterAnimSec_ / kBoosterShakeSec, 0.0f, 1.0f) : 0.0f;
        const int shakeX = shaking ? static_cast<int>(std::sin(boosterAnimSec_ * 68.0f) * (8.0f + 12.0f * shakeProg)) : 0;
        const int shakeY = shaking ? static_cast<int>(std::cos(boosterAnimSec_ * 56.0f) * 6.0f)
                                   : static_cast<int>(std::sin(nowSec * 2.1f) * 7.0f);
        const ui::Rect pack{BL.packIdle.x + shakeX, BL.packIdle.y + shakeY, BL.packIdle.w, BL.packIdle.h};

        if (auto packImg = loadBoosterPackArt(cat, bal.setCode, pack.w, pack.h)) {
            canvas.drawImage(*packImg, pack.x, pack.y);
        } else {
            canvas.fillRect({pack.x + 8, pack.y + 10, pack.w, pack.h}, ui::rgba(0, 0, 0, 145), 16);
            canvas.gradientV(pack, ui::rgba(42, 20, 18), ui::rgba(14, 20, 44));
            canvas.strokeRect(pack, kGold, 4, 14);
            fonts.bold.draw(canvas, tcgText("PSBOX TCG"), pack.x + 68, pack.y + 180, 28, kGold);
        }

        // ONLY "5 cartas" caption below the booster pack!
        const std::string packCap = std::to_string(bal.cardsPerPack) + tcgText(" cartas");
        fonts.bold.draw(canvas, packCap,
                        BL.centerCol.x + (BL.centerCol.w - fonts.bold.measure(packCap, 24)) / 2,
                        BL.packIdle.y + BL.packIdle.h + 26, 24, kTextPrimary);

        const bool canAfford = (gold_ >= bal.boosterPriceGold);
        drawButton(canvas, fonts, BL.buyBtn,
                   tcgText("Abrir 1 Booster (") + fmtDots(bal.boosterPriceGold) + tcgText(" Gold)"),
                   boosterFocusBtn_ == 0, kGold, !canAfford || shaking, 20);
        drawButton(canvas, fonts, BL.backBtn, tcgText("Voltar"), boosterFocusBtn_ == 1, kBorderFocus, shaking, 19);

        if (shaking) {
            // Charging golden seam line & converging sparks right along the top foil crimp!
            const int seamY = pack.y + 66;
            const int beamW = static_cast<int>((pack.w + 28) * shakeProg);
            canvas.fillRect({pack.x - 14, seamY - 3, beamW, 6},
                            ui::rgba(254, 249, 195, static_cast<uint8_t>(90 + 165 * shakeProg)), 3);
            canvas.fillCircle(static_cast<float>(pack.x - 14 + beamW), static_cast<float>(seamY),
                              12.0f + shakeProg * 14.0f, ui::rgba(255, 255, 255, 210));
            for (int m = 0; m < 8; ++m) {
                const float ang = static_cast<float>(m) * 0.785398f + boosterAnimSec_ * 5.0f;
                const float dist = (1.0f - shakeProg) * 150.0f + 24.0f;
                canvas.fillCircle(fixedCx + std::cos(ang) * dist, fixedCy - 120.0f + std::sin(ang) * dist * 0.45f,
                                  4.5f, ui::rgba(250, 204, 21, 200));
            }
        }

        // COLUMN 3 (RIGHT): ONLY Probability / Rate Graphs (no forbidden explanatory strings!)
        canvas.fillRect(BL.rightCol, kPanel, 22);
        canvas.strokeRect(BL.rightCol, kBorderMuted, 2, 22);

        fonts.bold.draw(canvas, tcgText("Taxas por Raridade"), BL.rightCol.x + 28, BL.rightCol.y + 26, 23, kTextPrimary);
        canvas.fillRect({BL.rightCol.x + 28, BL.rightCol.y + 68, BL.rightCol.w - 56, 1}, ui::rgba(255, 255, 255, 26));

        for (int r = 0; r < kRarityCount; ++r) {
            const auto& rv = rarityVisual(static_cast<TcgRarity>(r));
            const ui::Rect row{BL.rightCol.x + 26, BL.rightCol.y + 88 + r * 78, BL.rightCol.w - 52, 62};
            canvas.fillRect(row, kPanelSub, 12);
            canvas.fillRect({row.x, row.y, 6, row.h}, rv.border, 3);

            fonts.bold.draw(canvas, rv.name, row.x + 20, row.y + 10, 18, rv.border);
            const double pct = bal.rarityProbPct[static_cast<size_t>(r)];
            const std::string pTxt = fmtPct(pct);
            fonts.bold.draw(canvas, pTxt, row.x + row.w - 18 - fonts.bold.measure(pTxt, 19), row.y + 10, 19, kTextPrimary);

            const int barX = row.x + 20;
            const int barW = row.w - 38;
            canvas.fillRect({barX, row.y + 39, barW, 12}, ui::rgba(10, 16, 30, 220), 6);
            const int fillW = std::max(4, static_cast<int>(std::lround(barW * std::clamp(pct / 80.0, 0.0, 1.0))));
            canvas.fillRect({barX, row.y + 39, fillW, 12}, rv.border, 6);
        }

        canvas.fillRect({BL.rightCol.x + 28, BL.rightCol.y + 492, BL.rightCol.w - 56, 1}, ui::rgba(255, 255, 255, 26));
        fonts.bold.draw(canvas, tcgText("Variantes Especiais"), BL.rightCol.x + 28, BL.rightCol.y + 510, 20, kTextPrimary);

        struct VariantRateRow { const char* name; double pct; ui::Color col; };
        const std::array<VariantRateRow, 2> varRates = {{
            {"Foil", bal.foilChancePct, kBorderFocus},
            {"Full-Art", bal.fullArtChancePct, kGold}
        }};
        for (int vi = 0; vi < 2; ++vi) {
            const auto& vr = varRates[static_cast<size_t>(vi)];
            const ui::Rect row{BL.rightCol.x + 26, BL.rightCol.y + 550 + vi * 84, BL.rightCol.w - 52, 66};
            canvas.fillRect(row, kPanelSub, 12);
            canvas.fillRect({row.x, row.y, 6, row.h}, vr.col, 3);
            fonts.bold.draw(canvas, vr.name, row.x + 20, row.y + 10, 18, vr.col);
            const std::string pTxt = fmtPct(vr.pct);
            fonts.bold.draw(canvas, pTxt, row.x + row.w - 18 - fonts.bold.measure(pTxt, 19), row.y + 10, 19, kTextPrimary);

            const int barX = row.x + 20;
            const int barW = row.w - 38;
            canvas.fillRect({barX, row.y + 41, barW, 12}, ui::rgba(10, 16, 30, 220), 6);
            const int fillW = std::max(6, static_cast<int>(std::lround(barW * std::clamp(vr.pct / 15.0, 0.0, 1.0))));
            canvas.fillRect({barX, row.y + 41, fillW, 12}, vr.col, 6);
        }
#endif
    } else if (boosterPhase_ == BoosterPhase::PackOpen) {
        const float t = std::clamp(boosterAnimSec_ / kBoosterOpenSec, 0.0f, 1.0f);
        const float e = easeOutCubic(t);
        const int pw2 = 308;
        const int ph2 = 440;
        const int px = kW / 2 - pw2 / 2;
        const int py = 216;
        const int crimpH = 68;
        const int seamY = py + crimpH;

        // Static center sphere + erupting inner rarity aura & upward light rays!
        canvas.fillCircle(static_cast<float>(kW / 2), static_cast<float>(py + ph2 / 2),
                          220.0f, ui::rgba(249, 115, 22, 28));
        canvas.fillCircle(static_cast<float>(kW / 2), static_cast<float>(seamY + 26),
                          110.0f + e * 145.0f, ui::withAlpha(packRarityGlow, static_cast<uint8_t>(68 * (1.0f - 0.25f * t))));
        canvas.fillCircle(static_cast<float>(kW / 2), static_cast<float>(seamY + 12),
                          64.0f + e * 72.0f, ui::rgba(255, 250, 220, static_cast<uint8_t>(92 * (1.0f - 0.35f * t))));

        // Dramatic upward light beams erupting out of the ripped booster pouch
        for (int ray = -2; ray <= 2; ++ray) {
            const float rx = static_cast<float>(kW / 2 + ray * 42);
            const float spread = static_cast<float>(ray) * (88.0f + e * 65.0f);
            const float topYRay = static_cast<float>(seamY) - (95.0f + e * 155.0f);
            const uint8_t rayA = static_cast<uint8_t>(std::clamp(44.0f * (1.0f - 0.35f * std::abs(ray)) * (1.0f - 0.35f * t), 0.0f, 60.0f));
            fillTriangleScan(canvas, rx - 14.0f, static_cast<float>(seamY + 24),
                             rx + spread - 36.0f, topYRay,
                             rx + spread + 36.0f, topYRay,
                             ui::withAlpha(packRarityGlow, rayA));
        }

        // 5 Cards fanning upward from INSIDE the opened pouch
        if (t > 0.14f) {
            const float peekT = easeOutCubic((t - 0.14f) / 0.86f);
            const int n = static_cast<int>(lastPack_.size());
            for (int i = 0; i < n; ++i) {
                const float rel = static_cast<float>(i) - static_cast<float>(n - 1) * 0.5f;
                const int spreadX = static_cast<int>(std::lround(rel * 34.0f * peekT));
                const int fanArchY = static_cast<int>(std::abs(rel) * 14.0f * peekT);
                const int cardY = lerpInt(py + 108, py - 46, peekT) + fanArchY;
                const auto& rv = rarityVisual(lastPack_[static_cast<size_t>(i)].rarity);
                drawTcgCardBack(canvas, fonts, {kW / 2 - 98 + spreadX, cardY, 196, 280}, nowSec, i == n / 2, rv.border);
            }
        }

        // Pouch body slides gently downward while torn top foil crimp blasts upward & drifts right!
        const int pyBody = py + static_cast<int>(e * 34.0f);
        auto packImg = loadBoosterPackArt(cat, bal.setCode, pw2, ph2);
        if (packImg) {
            canvas.setClip({px, pyBody + crimpH, pw2, ph2 - crimpH});
            canvas.drawImage(*packImg, px, pyBody);
            canvas.resetClip();
            // Crisp glowing golden lip on the opened lower pouch edge
            canvas.fillRect({px + 2, pyBody + crimpH, pw2 - 4, 3}, ui::withAlpha(kGold, 210), 1);

            const uint8_t topAlpha = static_cast<uint8_t>(std::clamp(255.0f * (1.0f - t * 0.92f), 0.0f, 255.0f));
            const int topY = py - static_cast<int>(e * 136.0f);
            const int topX = px + static_cast<int>(e * 38.0f);
            canvas.setClip({topX, std::max(0, topY), pw2, crimpH});
            canvas.drawImage(*packImg, topX, topY, topAlpha);
            canvas.resetClip();
        } else {
            canvas.fillRect({px, pyBody + crimpH, pw2, ph2 - crimpH}, ui::rgba(28, 22, 42, 240), 14);
            canvas.strokeRect({px, pyBody + crimpH, pw2, ph2 - crimpH}, kGold, 3, 14);
        }

        // Sweeping energy slash beam + diamond star flare + rising golden foil sparks
        const float slashFade = std::clamp(1.0f - t * 0.85f, 0.0f, 1.0f);
        const int slashHalfW = static_cast<int>((pw2 / 2 + 64) * (0.45f + 0.55f * e));
        canvas.fillRect({kW / 2 - slashHalfW, seamY - 5, slashHalfW * 2, 10},
                        ui::withAlpha(packRarityGlow, static_cast<uint8_t>(165 * slashFade)), 5);
        canvas.fillRect({kW / 2 - slashHalfW + 18, seamY - 2, (slashHalfW - 18) * 2, 4},
                        ui::rgba(255, 255, 255, static_cast<uint8_t>(240 * slashFade)), 2);

        for (int sp = 0; sp < 14; ++sp) {
            const float ang = (static_cast<float>(sp) / 14.0f) * 6.28318f + 0.25f;
            const float dist = 24.0f + e * 210.0f;
            const float sx = static_cast<float>(kW / 2) + std::cos(ang) * dist;
            const float sy = static_cast<float>(seamY) + std::sin(ang) * dist * 0.52f - e * 28.0f;
            canvas.fillCircle(sx, sy, 5.5f * (1.0f - 0.55f * t),
                              ui::withAlpha((sp % 2 == 0) ? kGold : packRarityGlow, static_cast<uint8_t>(235 * (1.0f - t))));
        }

        const char* openMsg = tcgText("Abrindo pacote...");
        fonts.bold.draw(canvas, openMsg, (kW - fonts.bold.measure(openMsg, 22)) / 2, 742, 22, kGold);
    } else if (boosterPhase_ == BoosterPhase::PackDeal) {
        const float t = std::clamp(boosterAnimSec_ / kBoosterDealSec, 0.0f, 1.0f);
        const int cw = 290, ch = 416, gap = 34;
        const int n = static_cast<int>(lastPack_.size());
        const int startX = (kW - (n * cw + std::max(0, n - 1) * gap)) / 2;
        const int cardY = 232;

        // Opened pack receding smoothly downward in background
        if (auto packImg = loadBoosterPackArt(cat, bal.setCode, 308, 440)) {
            const uint8_t packA = static_cast<uint8_t>(std::clamp(220.0f * (1.0f - easeOutCubic(t)), 0.0f, 220.0f));
            if (packA > 8) {
                const int py = 250 + static_cast<int>(easeOutCubic(t) * 90.0f);
                canvas.setClip({kW / 2 - 154, py + 68, 308, 372});
                canvas.drawImage(*packImg, kW / 2 - 154, py, packA);
                canvas.resetClip();
            }
        }

        // 5 face-down cards arcing smoothly from the opened pouch into their 5 reveal slots
        const int originX = kW / 2 - cw / 2;
        const int originY = 204;
        const float staggerSpan = std::max(0.0f, static_cast<float>(std::max(0, n - 1)) * 0.07f);
        for (int i = 0; i < n; ++i) {
            const float delay = static_cast<float>(i) * 0.07f;
            const float denom = std::max(0.25f, 1.0f - staggerSpan);
            const float localT = std::clamp((t - delay) / denom, 0.0f, 1.0f);
            const float ease = easeOutCubic(localT);
            const int dstX = startX + i * (cw + gap);
            const int curX = lerpInt(originX, dstX, ease);
            const int arcLift = static_cast<int>(std::sin(localT * 3.14159265f) * 38.0f);
            const int curY = lerpInt(originY, cardY, ease) - arcLift;
            const auto& rv = rarityVisual(lastPack_[static_cast<size_t>(i)].rarity);
            drawTcgCardBack(canvas, fonts, {curX, curY, cw, ch}, nowSec, true, rv.border);
        }
    } else {
        // Card Reveal Theater — 5 large cards across the screen!
        const int cw = 290, ch = 416, gap = 34;
        const int n = static_cast<int>(lastPack_.size());
        const int startX = (kW - (n * cw + std::max(0, n - 1) * gap)) / 2;
        const int cardY = 232;

        const std::string heading = tcgText("SEU BOOSTER — SET #01: ") + bal.setName;
        fonts.bold.draw(canvas, heading, (kW - fonts.bold.measure(heading, 26)) / 2, 132, 26, kTextPrimary);

        for (int i = 0; i < n; ++i) {
            const ui::Rect cr{startX + i * (cw + gap), cardY, cw, ch};
            const auto& pull = lastPack_[static_cast<size_t>(i)];
            const bool rev = (static_cast<size_t>(i) < revealedCards_.size() && revealedCards_[static_cast<size_t>(i)]);
            const auto& rv = rarityVisual(pull.rarity);

            if (!rev) {
                const bool cardFoc = (i == boosterRevealFocusIdx_);
                drawTcgCardBack(canvas, fonts, cr, nowSec, cardFoc, cardFoc ? kGold : rv.border);
                const char* tap = tcgText("Revelar");
                fonts.bold.draw(canvas, tap, cr.x + (cr.w - fonts.bold.measure(tap, 16)) / 2, cr.y + cr.h + 16, 16,
                                cardFoc ? kGold : kTextSec);
            } else {
                // Dramatic glow behind Rare / Epic / Legendary / Full-Art / Foil pulls!
                if (pull.rarity >= TcgRarity::Rare || pull.fullArt || pull.foil) {
                    const ui::Color aura = pull.fullArt ? kGold : rv.border;
                    canvas.fillCircle(static_cast<float>(cr.x + cr.w / 2), static_cast<float>(cr.y + cr.h / 2),
                                      195.0f, ui::withAlpha(aura, 44));
                }
                if (const TcgCardDef* def = cat.findCard(pull.cardId)) {
                    TcgCardRenderOptions opt{};
                    opt.foil = pull.foil;
                    opt.fullArt = pull.fullArt;
                    opt.focused = (i == boosterRevealFocusIdx_) || (pull.rarity >= TcgRarity::Epic || pull.fullArt);
                    drawTcgCard(canvas, fonts, cat, *def, cr, nowSec, opt);
                }

                // Badges above card (NOVO / FULL ART / FOIL)
                int bx = cr.x;
                auto drawTag = [&](const char* txt, ui::Color bg, ui::Color fg) {
                    const int tw = fonts.bold.measure(txt, 13) + 16;
                    canvas.fillRect({bx, cr.y - 34, tw, 24}, bg, 6);
                    fonts.bold.draw(canvas, txt, bx + 8, fonts.bold.centeredY(cr.y - 34, 24, 13), 13, fg);
                    bx += tw + 6;
                };
                if (pull.isNew)   drawTag(tcgText("NOVO!"), kEmeraldBg, kEmerald);
                if (pull.fullArt) drawTag(tcgText("FULL ART"), kGoldBg, kGold);
                if (pull.foil)    drawTag(tcgText("* FOIL"), ui::rgba(56, 189, 248, 56), kBorderFocus);

                const std::string cardLbl = tcgText("Carta ") + std::to_string(i + 1) + " • " + rv.name;
                fonts.semibold.draw(canvas, cardLbl, cr.x + (cr.w - fonts.semibold.measure(cardLbl, 15)) / 2,
                                    cr.y + cr.h + 16, 15, rv.border);
            }
        }

        const bool allRev = std::all_of(revealedCards_.begin(), revealedCards_.end(), [](bool b) { return b; });
        if (allRev) {
            drawButton(canvas, fonts, BL.buyAgainBtn,
                       tcgText("Abrir Outro Booster (") + fmtDots(bal.boosterPriceGold) + tcgText("G)"),
                       boosterFocusBtn_ == 0, kGold, gold_ < bal.boosterPriceGold, 19);
            drawButton(canvas, fonts, BL.backMenuBtn,
                       tcgText("Voltar ao Menu"), boosterFocusBtn_ == 1, kBorderFocus, false, 19);
        } else {
            drawButton(canvas, fonts, BL.revealAllBtn,
                       tcgText("[△] Revelar Todas"), true, kGold, false, 19);
        }
    }

    // Contextual Footer Hint Bar ("Revelar Todas" ONLY while cards are actively in reveal with unrevealed cards!)
    canvas.fillRect({0, kH - 54, kW, 54}, ui::rgba(8, 13, 24, 238));
    std::string footerHint = std::string(tcgText("[Setas] Navegar   •   [X] Confirmar")) +
                             "   •   " + tcgText("[O / Esc] ") + ui::tr(ui::Str::Back);
    if (isBoosterAnimating()) {
        footerHint = tcgText("[X] Pular Animação   •   [O / Esc] Voltar");
    } else if (boosterPhase_ == BoosterPhase::CardReveal) {
        footerHint = isRevelarTodasVisible()
                         ? tcgText("[Esq/Dir] Escolher   •   [X] Revelar Carta   •   [△] Revelar Todas   •   [R3] Zoom   •   [O / Esc] Voltar")
                         : tcgText("[Esq/Dir] Botões   •   [Cima/Baixo] Carta   •   [R3 / Clique] Zoom Carta   •   [X] Confirmar   •   [O] Voltar");
    }
    fonts.semibold.draw(canvas, footerHint, 54, kH - 36, 16, kTextSec);
}

void TcgUi::renderDeckBuilder(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const auto& bal = cat.balance();
    const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);

    // Top Header
    canvas.fillRect({0, 0, kW, 82}, ui::rgba(10, 16, 30, 238));
    canvas.fillRect({0, 82, kW, 2}, ui::rgba(56, 189, 248, 85));

    drawButton(canvas, fonts, {28, 20, 130, 42}, tcgText("< Voltar"), false, kBorderFocus, false, 16);
    fonts.bold.draw(canvas, tcgText("DECK BUILDER — SET #01"), 180, 24, 26, kTextPrimary);

    if (quickAlbumOnly_) {
        const ui::Rect qPill{568, 23, 496, 36};
        canvas.fillRect(qPill, kGoldBg, 10);
        canvas.strokeRect(qPill, kGoldBorder, 1, 10);
        const char* qTxt = tcgText("Acesso Rápido (Menu Loft) • Use a Mesa de TCG para Duelar");
        fonts.semibold.draw(canvas, qTxt, qPill.x + 14, fonts.semibold.centeredY(qPill.y, qPill.h, 13), 13, kGold);
    }

    drawButton(canvas, fonts, {1090, 20, 218, 42}, tcgText("[L3] Ver Álbum"), false, ui::rgba(192, 132, 252), false, 15);

    if (!profile_.decks.empty()) {
        const auto& dk = profile_.decks[static_cast<size_t>(dIdx)];
        const std::string dTitle = tcgText("< Deck ") + std::to_string(dIdx + 1) + ": " + std::string(deckDisplayName(dk.name)) + " (" +
                                   std::to_string(dk.cards.size()) + "/" + std::to_string(bal.maxDeckSize) + ") >";
        const ui::Rect dBtn{1332, 20, 340, 42};
        const bool okDeck = (static_cast<int>(dk.cards.size()) == bal.maxDeckSize);
        drawButton(canvas, fonts, dBtn, dTitle, false, okDeck ? kEmerald : kGold, false, 15);
    }
    drawGoldPill(canvas, fonts, kW - 28, 41, gold_);

    // Toolbar (y=92): Element filters for active deck + prominent "Adicionar Carta do Álbum" CTA button!
    const std::array<const char*, 6> kElemLabels = {tcgText("Todos"), tcgText("Fogo"), tcgText("Gelo"), tcgText("Natureza"), tcgText("Luz"), tcgText("Sombra")};
    for (int i = 0; i < 6; ++i) {
        const ui::Color ec = (i == 0) ? kGold : elementVisual(static_cast<TcgElement>(i - 1)).color;
        drawButton(canvas, fonts, {28 + i * 116, 92, 108, 38}, kElemLabels[static_cast<size_t>(i)],
                   deckElementFilter_ == (i - 1), ec, false, 14);
    }

    drawButton(canvas, fonts, {932, 92, 376, 38}, tcgText("[△] + Adicionar Carta do Álbum"), true, kEmerald, false, 15);

    auto entries = buildDeckOwnedEntries();

    // Left Card Grid (5 cols x 2 rows): shows ONLY the cards currently inside the active deck!
    AlbumLayout AL;
    const int count = static_cast<int>(entries.size());
    const int focus = (count > 0) ? std::clamp(deckFocusIdx_, 0, count - 1) : -1;

    if (entries.empty()) {
        canvas.fillRect(AL.gridArea, kPanel, 18);
        canvas.strokeRect(AL.gridArea, kBorderMuted, 1, 18);
        const char* emptyMsg = (deckElementFilter_ >= 0)
                                   ? tcgText("Nenhuma carta deste elemento no seu Deck atual.")
                                   : tcgText("Seu Deck está vazio. Adicione cartas possuídas diretamente pelo Álbum!");
        fonts.semibold.draw(canvas, emptyMsg,
                            AL.gridArea.x + (AL.gridArea.w - fonts.semibold.measure(emptyMsg, 20)) / 2,
                            AL.gridArea.y + AL.gridArea.h / 2 - 42, 20, kTextSec);
        drawButton(canvas, fonts, {AL.gridArea.x + AL.gridArea.w / 2 - 190, AL.gridArea.y + AL.gridArea.h / 2 + 18, 380, 50},
                   tcgText("[△ / X] Abrir Álbum para Adicionar"), true, kEmerald, false, 16);
    } else {
        for (int r = 0; r < AlbumLayout::kVisRows; ++r) {
            for (int c = 0; c < AlbumLayout::kCols; ++c) {
                const int idx = (deckScrollRow_ + r) * AlbumLayout::kCols + c;
                if (idx >= count) continue;
                const auto& e = entries[static_cast<size_t>(idx)];
                const TcgCardDef* def = cat.findCard(e.cardId);
                if (!def) continue;

                const ui::Rect cell = AL.cellRect(r, c);
                const bool isFoc = (idx == focus);
                const ui::Rect cardR{cell.x + 4, cell.y + 4, cell.w - 8, cell.h - 46};

                TcgCardRenderOptions opt{};
                opt.foil = e.foil;
                opt.fullArt = e.fullArt;
                opt.focused = isFoc;
                opt.dimmed = false;
                opt.compact = true;
                drawTcgCard(canvas, fonts, cat, *def, cardR, nowSec, opt);

                const ui::Rect metaR{cell.x + 4, cardR.y + cardR.h + 6, cell.w - 8, 30};
                canvas.fillRect(metaR, isFoc ? kRowFocus : kPanelSub, 8);
                canvas.strokeRect(metaR, isFoc ? kGold : kBorderMuted, 1, 8);

                const std::string dkTxt = tcgText("No Deck: x") + std::to_string(e.inActiveDeck);
                fonts.bold.draw(canvas, dkTxt, metaR.x + 10, fonts.bold.centeredY(metaR.y, metaR.h, 13), 13, kEmerald);

                const std::string ownTxt = tcgText("Possui: x") + std::to_string(e.owned);
                const int ow = fonts.regular.measure(ownTxt, 12);
                fonts.regular.draw(canvas, ownTxt, metaR.x + metaR.w - ow - 10,
                                   fonts.regular.centeredY(metaR.y, metaR.h, 12), 12, kTextSec);
            }
        }
    }

    // Right Inspector + Visual Deck Composition Charts (Type + Element)
    const ui::Rect dock = AL.rightDock;
    canvas.fillRect(dock, kPanel, 18);
    canvas.strokeRect(dock, kBorderMuted, 2, 18);

    if (focus >= 0) {
        const auto& sel = entries[static_cast<size_t>(focus)];
        if (const TcgCardDef* def = cat.findCard(sel.cardId)) {
            TcgCardRenderOptions iOpt{};
            iOpt.foil = sel.foil;
            iOpt.fullArt = sel.fullArt;
            iOpt.focused = true;
            drawTcgCard(canvas, fonts, cat, *def, {dock.x + 20, dock.y + 18, 256, 368}, nowSec, iOpt);
            const ui::Rect zTag{dock.x + 178, dock.y + 390, 98, 24};
            canvas.fillRect(zTag, ui::rgba(15, 23, 42, 225), 7);
            canvas.strokeRect(zTag, kBorderFocus, 1, 7);
            fonts.bold.draw(canvas, tcgText("[R3] Zoom"), zTag.x + (zTag.w - fonts.bold.measure(tcgText("[R3] Zoom"), 11)) / 2,
                            fonts.bold.centeredY(zTag.y, zTag.h, 11), 11, kBorderFocus);

            const int ix = dock.x + 292;
            const int iw = dock.w - 310;
            fonts.bold.drawTruncated(canvas, def->name, ix, dock.y + 24, 20, iw, kTextPrimary);
            const auto& ev = elementVisual(def->element);
            const auto& rv = rarityVisual(def->rarity);
            fonts.semibold.draw(canvas, std::string(ev.name) + " • " + rv.name, ix, dock.y + 54, 15, rv.border);

            if (!def->isBasicEnergy()) {
                std::string costStr = tcgText("Custo: ") + std::to_string(def->cost);
                if (def->elementCost > 0 && def->anyCost > 0) {
                    costStr += " (" + std::to_string(def->elementCost) + " " + ev.name + " + " +
                               std::to_string(def->anyCost) + tcgText(" Qualquer)");
                } else if (def->elementCost > 0) {
                    costStr += " (" + std::to_string(def->elementCost) + " " + ev.name + ")";
                }
                auto clines = fonts.regular.wrap(costStr, 14, iw, 2);
                int cy = dock.y + 84;
                for (const auto& l : clines) {
                    fonts.regular.draw(canvas, l, ix, cy, 14, kTextSec);
                    cy += 19;
                }
            } else {
                fonts.regular.draw(canvas, tcgText("Energia Básica (1 por turno)"), ix, dock.y + 84, 14, kTextSec);
            }

            const std::string varLbl = std::string(tcgText("Variante: ")) +
                                       (sel.fullArt ? "Full-Art" : (sel.foil ? "Foil" : tcgText("Padrão")));
            fonts.semibold.draw(canvas, varLbl, ix, dock.y + 134, 14, sel.fullArt || sel.foil ? kGold : kTextSec);
            fonts.semibold.draw(canvas, tcgText("No deck ativo: x") + std::to_string(sel.inActiveDeck), ix, dock.y + 166, 15, kEmerald);
            fonts.semibold.draw(canvas, tcgText("Na coleção: x") + std::to_string(sel.owned), ix, dock.y + 194, 15, kTextPrimary);

            if (!def->text.empty()) {
                auto tl = fonts.regular.wrap(def->text, 12, iw, 5);
                int ty = dock.y + 232;
                for (const auto& l : tl) {
                    fonts.regular.draw(canvas, l, ix, ty, 12, kTextDim);
                    ty += 16;
                }
            }

            bool canAdd = false;
            if (!profile_.decks.empty()) {
                canAdd = cat.canAddToDeck(profile_.decks[static_cast<size_t>(dIdx)], profile_, {sel.cardId, sel.foil, sel.fullArt});
            }
            drawButton(canvas, fonts, {dock.x + 20, dock.y + 422, 122, 44}, tcgText("[X] +1"), canAdd, kEmerald, !canAdd, 15);
            drawButton(canvas, fonts, {dock.x + 150, dock.y + 422, 134, 44}, tcgText("[□] Remover"), false, kDanger, sel.inActiveDeck <= 0, 15);
            drawButton(canvas, fonts, {dock.x + 292, dock.y + 422, 248, 44}, tcgText("[△] + do Álbum"), true, kGold, false, 15);
        }
    } else {
        fonts.bold.draw(canvas, tcgText("Monte seu Deck"), dock.x + 24, dock.y + 32, 22, kTextPrimary);
        fonts.regular.draw(canvas, tcgText("Use [△] para abrir o Álbum e escolher cartas."), dock.x + 24, dock.y + 68, 15, kTextSec);
        drawButton(canvas, fonts, {dock.x + 20, dock.y + 422, dock.w - 40, 44},
                   tcgText("[△] + Adicionar Carta do Álbum"), true, kEmerald, false, 15);
    }

    // Active Deck Composition Charts (Replaces textual card list with Type & Element visual charts!)
    canvas.fillRect({dock.x + 18, dock.y + 480, dock.w - 36, 1}, ui::rgba(255, 255, 255, 28));
    if (!profile_.decks.empty()) {
        const auto& dk = profile_.decks[static_cast<size_t>(dIdx)];
        const int sz = static_cast<int>(dk.cards.size());
        const bool valid = (sz == bal.maxDeckSize);
        fonts.bold.drawTruncated(canvas, tcgText("Deck: ") + std::string(deckDisplayName(dk.name)), dock.x + 20, dock.y + 492, 18, 340, kTextPrimary);
        const std::string st = std::to_string(sz) + "/" + std::to_string(bal.maxDeckSize) + (valid ? tcgText(" PRONTO") : tcgText(" INCOMPLETO"));
        fonts.bold.draw(canvas, st, dock.x + dock.w - 20 - fonts.bold.measure(st, 15), dock.y + 494, 15,
                        valid ? kEmerald : kGold);

        int nCr = 0, nEn = 0, nEq = 0, nSp = 0, nTr = 0, nFi = 0;
        std::array<int, kElementCount> elemCounts{};
        for (const auto& ck : dk.cards) {
            if (const TcgCardDef* d = cat.findCard(ck.cardId)) {
                switch (d->kind) {
                    case TcgCardKind::Creature:  ++nCr; break;
                    case TcgCardKind::Energy:    ++nEn; break;
                    case TcgCardKind::Equipment: ++nEq; break;
                    case TcgCardKind::Spell:     ++nSp; break;
                    case TcgCardKind::Trap:      ++nTr; break;
                    case TcgCardKind::Field:     ++nFi; break;
                }
                const int ei = static_cast<int>(d->element);
                if (ei >= 0 && ei < kElementCount) ++elemCounts[static_cast<size_t>(ei)];
            }
        }

        const int denom = std::max(1, std::max(sz, bal.maxDeckSize));

        // Left Sub-Chart: Por Tipo (Criaturas, Energias, Equipamentos, Magias, Armadilhas, Campos)
        const int colLx = dock.x + 20;
        const int colLw = 250;
        fonts.bold.draw(canvas, tcgText("POR CATEGORIA"), colLx, dock.y + 524, 13, kTextSec);
        struct KindBar { const char* label; int val; ui::Color col; };
        const std::array<KindBar, 6> kindBars = {{
            {tcgText("Criaturas"),    nCr, kEmerald},
            {tcgText("Energias"),     nEn, kGold},
            {tcgText("Equipamentos"), nEq, ui::rgba(56, 189, 248)},
            {tcgText("Magias"),       nSp, ui::rgba(192, 132, 252)},
            {tcgText("Armadilhas"),   nTr, ui::rgba(248, 113, 113)},
            {tcgText("Campos"),       nFi, ui::rgba(251, 146, 60)}
        }};
        for (int ki = 0; ki < 6; ++ki) {
            const auto& kb = kindBars[static_cast<size_t>(ki)];
            const int ry = dock.y + 548 + ki * 38;
            canvas.fillRect({colLx, ry, colLw, 32}, kPanelSub, 7);
            fonts.semibold.draw(canvas, kb.label, colLx + 10, ry + 5, 12, kTextPrimary);
            const std::string vStr = std::to_string(kb.val);
            fonts.bold.draw(canvas, vStr, colLx + colLw - 10 - fonts.bold.measure(vStr, 13), ry + 4, 13, kb.col);
            const int bx = colLx + 10;
            const int bw = colLw - 20;
            canvas.fillRect({bx, ry + 22, bw, 6}, ui::rgba(10, 16, 30, 220), 3);
            if (kb.val > 0) {
                const int fw = std::max(5, static_cast<int>(std::lround(bw * static_cast<double>(kb.val) / denom)));
                canvas.fillRect({bx, ry + 22, std::min(bw, fw), 6}, kb.col, 3);
            }
        }

        // Right Sub-Chart: Por Elemento (Fogo, Gelo, Natureza, Luz, Sombra)
        const int colRx = dock.x + 286;
        const int colRw = 254;
        fonts.bold.draw(canvas, tcgText("POR ELEMENTO"), colRx, dock.y + 524, 13, kTextSec);
        for (int ei = 0; ei < kElementCount; ++ei) {
            const TcgElement elem = static_cast<TcgElement>(ei);
            const auto& ev = elementVisual(elem);
            const int val = elemCounts[static_cast<size_t>(ei)];
            const int ry = dock.y + 548 + ei * 46;
            canvas.fillRect({colRx, ry, colRw, 40}, kPanelSub, 8);
            drawElementHexBadge(canvas, fonts, colRx + 20, ry + 20, 11, elem, "");
            fonts.semibold.draw(canvas, ev.name, colRx + 38, ry + 6, 13, kTextPrimary);
            const std::string vStr = std::to_string(val);
            fonts.bold.draw(canvas, vStr, colRx + colRw - 10 - fonts.bold.measure(vStr, 14), ry + 5, 14, ev.light);
            const int bx = colRx + 38;
            const int bw = colRw - 48;
            canvas.fillRect({bx, ry + 27, bw, 7}, ui::rgba(10, 16, 30, 220), 3);
            if (val > 0) {
                const int fw = std::max(5, static_cast<int>(std::lround(bw * static_cast<double>(val) / denom)));
                canvas.fillRect({bx, ry + 27, std::min(bw, fw), 7}, ev.color, 3);
            }
        }

        drawButton(canvas, fonts, {dock.x + 20, dock.y + dock.h - 56, dock.w - 40, 42},
                   tcgText("[L1] Auto-Completar Deck (") + std::to_string(bal.maxDeckSize) + tcgText(" cartas)"),
                   false, kBorderFocus, sz >= bal.maxDeckSize, 15);
    }

    canvas.fillRect({0, kH - 54, kW, 54}, ui::rgba(8, 13, 24, 238));
    fonts.semibold.draw(canvas, tcgText("[R3] Zoom  •  [△] Adicionar do Álbum  •  [X] +1  •  [□] Remover  •  [L1] Auto-Deck  •  [L2/R2] Deck  •  [L3] Álbum  •  [O] Voltar"),
                        34, kH - 36, 14, kTextSec);
}

void TcgUi::renderAlbum(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const auto& bal = cat.balance();
    AlbumCatalogLayout ACL;
    const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);

    // Collection totals across Set #01
    std::set<std::string> uniqueOwned;
    for (const auto& e : profile_.collection) {
        if (e.count > 0) uniqueOwned.insert(e.cardId);
    }
    const int totalCards = static_cast<int>(cat.cards().size());
    const int ownedUnique = static_cast<int>(uniqueOwned.size());
    const int missingUnique = std::max(0, totalCards - ownedUnique);

    std::array<int, kElementCount> elemOwned{};
    std::array<int, kElementCount> elemTotal{};
    for (const auto& c : cat.cards()) {
        const int ei = static_cast<int>(c.element);
        if (ei >= 0 && ei < kElementCount) {
            ++elemTotal[static_cast<size_t>(ei)];
            if (uniqueOwned.count(c.id)) ++elemOwned[static_cast<size_t>(ei)];
        }
    }

    // Top Header
    canvas.fillRect({0, 0, kW, 82}, ui::rgba(10, 16, 30, 238));
    canvas.fillRect({0, 82, kW, 2}, albumDeckPickerMode_ ? kEmeraldBd : ui::rgba(192, 132, 252, 95));

    drawButton(canvas, fonts, {28, 20, 160, 42}, albumDeckPickerMode_ ? tcgText("< Deck") : tcgText("< Voltar"),
               false, albumDeckPickerMode_ ? kEmerald : kBorderFocus, false, 16);

    if (albumDeckPickerMode_ && !profile_.decks.empty()) {
        const auto& dk = profile_.decks[static_cast<size_t>(dIdx)];
        fonts.bold.draw(canvas, tcgText("ADICIONAR AO DECK — ") + std::string(deckDisplayName(dk.name)) + " (" +
                                    std::to_string(dk.cards.size()) + "/" + std::to_string(bal.maxDeckSize) + ")",
                        206, 24, 25, kEmerald);
    } else {
        fonts.bold.draw(canvas, tcgText("ÁLBUM DE COLEÇÃO — SET #01: ") + bal.setName, 206, 24, 26, kGold);
    }
    drawButton(canvas, fonts, {1056, 20, 252, 42},
               albumDeckPickerMode_ ? tcgText("Concluir Deck [O]") : tcgText("[L3] Deck Builder"),
               albumDeckPickerMode_, kEmerald, false, 15);
    drawGoldPill(canvas, fonts, kW - 28, 41, gold_);

    // Collection Summary Banner
    canvas.fillRect(ACL.summaryBanner, kPanel, 14);
    canvas.strokeRect(ACL.summaryBanner, albumDeckPickerMode_ ? kEmeraldBd : kBorderMuted, 1, 14);
    const std::string colTitle = tcgText("Set #01 (") + bal.setCode + "): " + std::to_string(ownedUnique) + "/" +
                                 std::to_string(totalCards) + tcgText(" descobertas");
    fonts.bold.draw(canvas, colTitle, ACL.summaryBanner.x + 22, ACL.summaryBanner.y + 12, 18, kTextPrimary);
    const std::string subBanner = albumDeckPickerMode_
                                      ? tcgText("Clique ou aperte [X] em uma carta possuída para adicioná-la ao Deck!")
                                      : (tcgText("Misteriosas (??\?): ") + std::to_string(missingUnique));
    fonts.semibold.drawTruncated(canvas, subBanner, ACL.summaryBanner.x + 22, ACL.summaryBanner.y + 38, 14, 380,
                                 albumDeckPickerMode_ ? kEmerald : (missingUnique > 0 ? kGold : kEmerald));

    const ui::Rect barBg{ACL.summaryBanner.x + 418, ACL.summaryBanner.y + 26, 252, 14};
    canvas.fillRect(barBg, ui::rgba(10, 16, 30, 220), 7);
    if (ownedUnique > 0 && totalCards > 0) {
        canvas.fillRect({barBg.x, barBg.y, std::max(8, static_cast<int>(barBg.w * static_cast<double>(ownedUnique) / totalCards)), barBg.h},
                        kEmerald, 7);
    }

    for (int ei = 0; ei < kElementCount; ++ei) {
        const TcgElement elem = static_cast<TcgElement>(ei);
        const auto& ev = elementVisual(elem);
        const int ex = ACL.summaryBanner.x + 710 + ei * 228;
        const int ey = ACL.summaryBanner.y + 12;
        canvas.fillRect({ex, ey, 214, 44}, kPanelSub, 10);
        canvas.strokeRect({ex, ey, 214, 44}, ui::withAlpha(ev.color, 110), 1, 10);
        drawElementHexBadge(canvas, fonts, ex + 22, ey + 22, 13, elem, "");
        fonts.semibold.draw(canvas, ev.name, ex + 44, ey + 13, 14, kTextPrimary);
        const std::string cnt = std::to_string(elemOwned[static_cast<size_t>(ei)]) + "/" +
                                std::to_string(elemTotal[static_cast<size_t>(ei)]);
        fonts.bold.draw(canvas, cnt, ex + 200 - fonts.bold.measure(cnt, 15), ey + 12, 15, ev.light);
    }

    // Toolbar (y=172): ONLY "Todas" Tab on the left + separate Ownership & Element FILTERS on the right!
    const ui::Rect tabTodas{28, 172, 168, 38};
    canvas.fillRect(tabTodas, ui::rgba(30, 44, 72, 245), 10);
    canvas.strokeRect(tabTodas, kBorderFocus, 2, 10);
    canvas.fillRect({tabTodas.x + 18, tabTodas.y + tabTodas.h - 4, tabTodas.w - 36, 4}, kBorderFocus, 2);
    const char* tabLbl = tcgText("Todas");
    fonts.bold.draw(canvas, tabLbl, tabTodas.x + (tabTodas.w - fonts.bold.measure(tabLbl, 15)) / 2,
                    fonts.bold.centeredY(tabTodas.y, tabTodas.h, 15), 15, kTextPrimary);

    // Subtle divider between Tab and Filters
    canvas.fillRect({214, 177, 2, 28}, ui::rgba(148, 163, 184, 75));

    std::string filtName = tcgText("Exibir: Todas (") + std::to_string(totalCards) + ")";
    ui::Color filtCol = kBorderFocus;
    if (albumCatalogFilter_ == AlbumCatalogFilter::Missing) {
        filtName = tcgText("Filtro: Misteriosas (") + std::to_string(missingUnique) + ")";
        filtCol = kGold;
    } else if (albumCatalogFilter_ == AlbumCatalogFilter::Owned) {
        filtName = tcgText("Filtro: Possuídas (") + std::to_string(ownedUnique) + ")";
        filtCol = kEmerald;
    }
    drawButton(canvas, fonts, {236, 172, 304, 38}, filtName + tcgText(" [R1]"),
               albumCatalogFilter_ != AlbumCatalogFilter::All, filtCol, false, 13);

    const std::array<const char*, 6> kElemLabels = {tcgText("Todos"), tcgText("Fogo"), tcgText("Gelo"), tcgText("Natureza"), tcgText("Luz"), tcgText("Sombra")};
    for (int i = 0; i < 6; ++i) {
        const ui::Color ec = (i == 0) ? kGold : elementVisual(static_cast<TcgElement>(i - 1)).color;
        drawButton(canvas, fonts, {564 + i * 110, 172, 102, 38}, kElemLabels[static_cast<size_t>(i)],
                   albumElementFilter_ == (i - 1), ec, false, 13);
    }

    // Left Catalog Grid (5 cols x 2 visible rows)
    auto entries = buildAlbumCatalogEntries();
    const int count = static_cast<int>(entries.size());
    const int focus = (count > 0) ? std::clamp(albumFocusIdx_, 0, count - 1) : -1;

    if (entries.empty()) {
        canvas.fillRect(ACL.gridArea, kPanel, 18);
        canvas.strokeRect(ACL.gridArea, kBorderMuted, 1, 18);
        const char* emptyMsg = tcgText("Nenhuma carta corresponde a este filtro.");
        fonts.semibold.draw(canvas, emptyMsg,
                            ACL.gridArea.x + (ACL.gridArea.w - fonts.semibold.measure(emptyMsg, 20)) / 2,
                            ACL.gridArea.y + ACL.gridArea.h / 2 - 12, 20, kTextSec);
    } else {
        for (int r = 0; r < AlbumCatalogLayout::kVisRows; ++r) {
            for (int c = 0; c < AlbumCatalogLayout::kCols; ++c) {
                const int idx = (albumScrollRow_ + r) * AlbumCatalogLayout::kCols + c;
                if (idx >= count) continue;
                const auto& e = entries[static_cast<size_t>(idx)];
                const TcgCardDef* def = cat.findCard(e.cardId);
                if (!def) continue;

                const ui::Rect cell = ACL.cellRect(r, c);
                const bool isFoc = (idx == focus);
                const ui::Rect cardR{cell.x + 4, cell.y + 4, cell.w - 8, cell.h - 46};
                const int tot = e.totalOwned();
                const std::string shortNum = formatShortCardNum(def->num);

                if (tot == 0) {
                    // Empty Mystery Binder Slot (#2 + ???) — NEVER reveals unowned card!
                    drawMysteryAlbumSlot(canvas, fonts, cardR, def->num, isFoc, false);
                } else {
                    TcgCardRenderOptions opt{};
                    opt.fullArt = (e.ownedFullArt > 0);
                    opt.foil = !opt.fullArt && (e.ownedFoil > 0);
                    opt.focused = isFoc;
                    opt.dimmed = false;
                    opt.compact = true;
                    drawTcgCard(canvas, fonts, cat, *def, cardR, nowSec, opt);
                }

                const ui::Rect metaR{cell.x + 4, cardR.y + cardR.h + 6, cell.w - 8, 30};
                canvas.fillRect(metaR, isFoc ? kRowFocus : kPanelSub, 8);
                canvas.strokeRect(metaR, isFoc ? kGold : kBorderMuted, 1, 8);
                fonts.bold.draw(canvas, shortNum, metaR.x + 10, fonts.bold.centeredY(metaR.y, metaR.h, 13), 13, kTextDim);

                if (tot == 0) {
                    const char* mysTxt = "???";
                    const int mw = fonts.bold.measure(mysTxt, 13);
                    fonts.bold.draw(canvas, mysTxt, metaR.x + metaR.w - mw - 10,
                                    fonts.bold.centeredY(metaR.y, metaR.h, 13), 13, ui::rgba(100, 116, 144));
                } else {
                    int deckUsed = 0;
                    if (!profile_.decks.empty()) {
                        for (const auto& ck : profile_.decks[static_cast<size_t>(dIdx)].cards) {
                            if (ck.cardId == def->id) ++deckUsed;
                        }
                    }
                    const std::string rightTxt = (albumDeckPickerMode_ && deckUsed > 0)
                                                     ? (tcgText("Deck: ") + std::to_string(deckUsed) + tcgText("  •  x") + std::to_string(tot))
                                                     : (tcgText("Possui: x") + std::to_string(tot));
                    const int ow = fonts.bold.measure(rightTxt, 12);
                    fonts.bold.draw(canvas, rightTxt, metaR.x + metaR.w - ow - 10,
                                    fonts.bold.centeredY(metaR.y, metaR.h, 12), 12, kEmerald);
                }
            }
        }
    }

    // Right Detailed Collection Inspector (preserves 100% mystery when tot == 0!)
    const ui::Rect dock = ACL.rightDock;
    canvas.fillRect(dock, kPanel, 18);
    canvas.strokeRect(dock, kBorderMuted, 2, 18);

    if (focus >= 0) {
        const auto& sel = entries[static_cast<size_t>(focus)];
        if (const TcgCardDef* def = cat.findCard(sel.cardId)) {
            const int tot = sel.totalOwned();
            const std::string shortNum = formatShortCardNum(def->num);
            const int ix = dock.x + 292;
            const int iw = dock.w - 310;

            if (tot == 0) {
                drawMysteryAlbumSlot(canvas, fonts, {dock.x + 20, dock.y + 18, 256, 368}, def->num, true, true);

                fonts.bold.draw(canvas, shortNum + "  •  ???", ix, dock.y + 26, 22, kTextPrimary);
                fonts.semibold.draw(canvas, tcgText("Carta Misteriosa"), ix, dock.y + 60, 16, kGold);
                fonts.regular.draw(canvas, tcgText("Set #01: ") + bal.setName, ix, dock.y + 90, 14, kTextSec);

                const ui::Rect stPill{ix, dock.y + 128, iw, 34};
                canvas.fillRect(stPill, ui::rgba(30, 41, 59, 220), 10);
                canvas.strokeRect(stPill, ui::rgba(100, 116, 144, 180), 1, 10);
                const char* stTxt = tcgText("NÃO DESCOBERTA (??\?)");
                fonts.bold.draw(canvas, stTxt, stPill.x + 12, fonts.bold.centeredY(stPill.y, stPill.h, 13), 13, kTextSec);

                const char* mysDesc = tcgText("Esta entrada do Álbum ainda é um mistério. Abra pacotes na Loja de Boosters para descobrir qual carta se esconde neste espaço!");
                auto mLines = fonts.regular.wrap(mysDesc, 14, iw, 6);
                int my = dock.y + 184;
                for (const auto& ml : mLines) {
                    fonts.regular.draw(canvas, ml, ix, my, 14, kTextDim);
                    my += 21;
                }

                canvas.fillRect({dock.x + 20, dock.y + 408, dock.w - 40, 1}, ui::rgba(255, 255, 255, 28));
                fonts.bold.draw(canvas, tcgText("REGISTRO NO ÁLBUM (") + def->setCode + ")", dock.x + 24, dock.y + 424, 17, kTextSec);
                const std::array<const char*, 3> kVarNames = {tcgText("Padrão"), "Foil", "Full-Art"};
                for (int vi = 0; vi < 3; ++vi) {
                    const ui::Rect vr{dock.x + 24, dock.y + 462 + vi * 64, dock.w - 48, 52};
                    canvas.fillRect(vr, kPanelSub, 10);
                    canvas.strokeRect(vr, kBorderMuted, 1, 10);
                    fonts.bold.draw(canvas, kVarNames[static_cast<size_t>(vi)], vr.x + 16,
                                    fonts.bold.centeredY(vr.y, vr.h, 16), 16, kTextDim);
                    const char* q = "???";
                    fonts.bold.draw(canvas, q, vr.x + vr.w - 16 - fonts.bold.measure(q, 15),
                                    fonts.bold.centeredY(vr.y, vr.h, 15), 15, ui::rgba(100, 116, 144));
                }

                const ui::Rect tipBox{dock.x + 24, dock.y + 668, dock.w - 48, 86};
                canvas.fillRect(tipBox, ui::rgba(22, 32, 54, 180), 12);
                canvas.strokeRect(tipBox, kBorderMuted, 1, 12);
                fonts.semibold.draw(canvas, tcgText("Onde descobrir: Loja de Boosters — Set #01"), tipBox.x + 16, tipBox.y + 18, 15, kTextPrimary);
                fonts.regular.draw(canvas, tcgText("Número no Set: ") + shortNum + tcgText(" de ") + std::to_string(totalCards),
                                   tipBox.x + 16, tipBox.y + 48, 14, kTextSec);
            } else {
                TcgCardRenderOptions iOpt{};
                iOpt.fullArt = (sel.ownedFullArt > 0);
                iOpt.foil = !iOpt.fullArt && (sel.ownedFoil > 0);
                iOpt.focused = true;
                iOpt.dimmed = false;
                drawTcgCard(canvas, fonts, cat, *def, {dock.x + 20, dock.y + 18, 256, 368}, nowSec, iOpt);
                const char* zLbl = albumDeckPickerMode_ ? tcgText("[R3] Zoom") : tcgText("[R3 / X] Zoom");
                const int zw = fonts.bold.measure(zLbl, 11) + 18;
                const ui::Rect zTag{dock.x + 276 - zw, dock.y + 387, zw, 20};
                canvas.fillRect(zTag, ui::rgba(15, 23, 42, 235), 6);
                canvas.strokeRect(zTag, kBorderFocus, 1, 6);
                fonts.bold.draw(canvas, zLbl, zTag.x + 9, fonts.bold.centeredY(zTag.y, zTag.h, 11), 11, kBorderFocus);

                fonts.bold.drawTruncated(canvas, shortNum + " • " + def->name, ix, dock.y + 22, 19, iw, kTextPrimary);
                const auto& ev = elementVisual(def->element);
                const auto& rv = rarityVisual(def->rarity);
                fonts.semibold.draw(canvas, std::string(ev.name) + " • " + rv.name, ix, dock.y + 52, 15, rv.border);
                fonts.regular.draw(canvas, tcgText("Set #01: ") + bal.setName, ix, dock.y + 78, 14, kTextSec);
                fonts.regular.draw(canvas, std::string(tcgText("Tipo: ")) + cardKindLabel(def->kind), ix, dock.y + 102, 14, kTextSec);

                const ui::Rect stPill{ix, dock.y + 134, iw, 34};
                canvas.fillRect(stPill, kEmeraldBg, 10);
                canvas.strokeRect(stPill, kEmeraldBd, 1, 10);
                const std::string stTxt = tcgText("NA COLEÇÃO (x") + std::to_string(tot) + ")";
                fonts.bold.drawTruncated(canvas, stTxt, stPill.x + 12, fonts.bold.centeredY(stPill.y, stPill.h, 14),
                                         14, iw - 24, kEmerald);

                if (!def->text.empty()) {
                    auto tLines = fonts.regular.wrap(def->text, 13, iw, 5);
                    int ty = dock.y + 184;
                    for (const auto& tl : tLines) {
                        fonts.regular.draw(canvas, tl, ix, ty, 13, kTextSec);
                        ty += 18;
                    }
                } else {
                    fonts.regular.draw(canvas, tcgText("Energia Básica do elemento ") + std::string(ev.name) + ".", ix, dock.y + 186, 13, kTextSec);
                }

                if (!def->flavor.empty()) {
                    auto fLines = fonts.regular.wrap("\"" + def->flavor + "\"", 12, iw, 3);
                    int fy = dock.y + 296;
                    for (const auto& fl : fLines) {
                        fonts.regular.draw(canvas, fl, ix, fy, 12, kTextDim);
                        fy += 17;
                    }
                }

                // Bottom Variant Ownership Breakdown Panel
                canvas.fillRect({dock.x + 20, dock.y + 408, dock.w - 40, 1}, ui::rgba(255, 255, 255, 28));
                fonts.bold.draw(canvas, tcgText("VARIANTES DESTA CARTA (") + def->setCode + ")", dock.x + 24, dock.y + 424, 17, kGold);

                struct VarStatus { const char* name; std::string status; ui::Color col; };
                std::array<VarStatus, 3> vars = {{
                    {tcgText("Padrão"),
                     sel.ownedNormal > 0 ? (tcgText("Possuída: x") + std::to_string(sel.ownedNormal)) : "—",
                     sel.ownedNormal > 0 ? kEmerald : kTextDim},
                    {"Foil",
                     sel.ownedFoil > 0 ? (tcgText("Possuída: x") + std::to_string(sel.ownedFoil)) : "—",
                     sel.ownedFoil > 0 ? kBorderFocus : kTextDim},
                    {"Full-Art",
                     !def->hasFullArt
                         ? "—"
                         : (sel.ownedFullArt > 0 ? (tcgText("Possuída: x") + std::to_string(sel.ownedFullArt)) : "???"),
                     !def->hasFullArt ? kTextDim : (sel.ownedFullArt > 0 ? kGold : kTextDim)}
                }};
                for (int vi = 0; vi < 3; ++vi) {
                    const ui::Rect vr{dock.x + 24, dock.y + 462 + vi * 64, dock.w - 48, 52};
                    canvas.fillRect(vr, kPanelSub, 10);
                    canvas.strokeRect(vr, ui::withAlpha(vars[static_cast<size_t>(vi)].col, 120), 1, 10);
                    fonts.bold.draw(canvas, vars[static_cast<size_t>(vi)].name, vr.x + 16,
                                    fonts.bold.centeredY(vr.y, vr.h, 16), 16, kTextPrimary);
                    const auto& st = vars[static_cast<size_t>(vi)].status;
                    const int stw = fonts.bold.measure(st, 15);
                    fonts.bold.draw(canvas, st, vr.x + vr.w - 16 - stw,
                                    fonts.bold.centeredY(vr.y, vr.h, 15), 15, vars[static_cast<size_t>(vi)].col);
                }

                if (albumDeckPickerMode_) {
                    int deckCopies = 0;
                    if (!profile_.decks.empty()) {
                        for (const auto& ck : profile_.decks[static_cast<size_t>(dIdx)].cards) {
                            if (ck.cardId == def->id) ++deckCopies;
                        }
                    }
                    drawButton(canvas, fonts, {dock.x + 24, dock.y + 668, 336, 46},
                               tcgText("[X] + Adicionar ao Deck (") + std::to_string(deckCopies) + ")", true, kEmerald, false, 15);
                    drawButton(canvas, fonts, {dock.x + 370, dock.y + 668, 166, 46},
                               tcgText("[□] -1 Deck"), false, kDanger, deckCopies <= 0, 15);
                } else {
                    int sellVal = cat.sellValueGold(def->id, false, false);
                    int availTotal = 0;
                    const std::array<TcgCardVariantKey, 3> sOrd = {{
                        {def->id, false, false}, {def->id, true, false}, {def->id, false, true}
                    }};
                    bool canAnySell = false;
                    for (const auto& vk : sOrd) {
                        int av = 0;
                        if (cat.canSellVariant(profile_, vk, av) && av > 0) {
                            availTotal += av;
                            if (!canAnySell) {
                                sellVal = cat.sellValueGold(vk.cardId, vk.foil, vk.fullArt);
                                canAnySell = true;
                            }
                        }
                    }
                    drawButton(canvas, fonts, {dock.x + 24, dock.y + 668, dock.w - 48, 46},
                               tcgText("[△] Vender Cópia Extra (+") + fmtDots(sellVal) + tcgText("G • disp: ") + std::to_string(availTotal) + ")",
                               canAnySell, kGold, !canAnySell, 15);
                    fonts.regular.draw(canvas, tcgText("Raridade: ") + std::string(rv.name) + tcgText("  •  Set #01 (") + bal.setCode + ")",
                                       dock.x + 28, dock.y + 728, 13, kTextSec);
                }
            }
        }
    }

    canvas.fillRect({0, kH - 54, kW, 54}, ui::rgba(8, 13, 24, 238));
    if (albumDeckPickerMode_) {
        fonts.semibold.draw(canvas, tcgText("[X / Clique] Adicionar ao Deck  •  [□] Remover  •  [R3] Zoom  •  [L1/R1] Filtro  •  [Options] Elem.  •  [O] Voltar ao Deck"),
                            34, kH - 36, 14, kTextSec);
    } else {
        fonts.semibold.draw(canvas, tcgText("[R3 / X] Zoom Carta  •  [L1/R1] Filtro  •  [Options] Elemento  •  [△] Vender Extra  •  [L3] Deck Builder  •  [O / Esc] Voltar"),
                            34, kH - 36, 14, kTextSec);
    }
}

void TcgUi::renderDuelArena(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const auto& hum = engine_.player(0);
    const auto& opp = engine_.player(1);
    DuelLayout L;

    auto slotCenter = [&](int playerIdx, int slot, TcgCardKind kind = TcgCardKind::Creature) -> std::pair<float, float> {
        ui::Rect r{};
        if (kind == TcgCardKind::Field) {
            r = (playerIdx == 0) ? L.plyField : L.oppField;
        } else if (kind == TcgCardKind::Trap) {
            const int ts = std::clamp(slot, 0, 2);
            r = (playerIdx == 0) ? L.plyTraps[static_cast<size_t>(ts)] : L.oppTraps[static_cast<size_t>(ts)];
        } else if (slot >= 0 && slot < 4) {
            r = (playerIdx == 0) ? L.plyCreatures[static_cast<size_t>(slot)] : L.oppCreatures[static_cast<size_t>(slot)];
        } else {
            r = (playerIdx == 0) ? L.plyPvBox : L.oppPvBox;
        }
        return {static_cast<float>(r.x) + static_cast<float>(r.w) * 0.5f,
                static_cast<float>(r.y) + static_cast<float>(r.h) * 0.5f};
    };

    // 2. CACHED STYLIZED TCG PLAYMAT (854px tall, zero plain PowerPoint boxes)
    if (auto mat = getCachedStylizedPlaymat(L, {hum.fieldCard ? hum.fieldCard->cardId : "",
                                               opp.fieldCard ? opp.fieldCard->cardId : ""})) {
        canvas.drawImage(*mat, L.playmat.x, L.playmat.y, 255, kExpandedArena ? 0 : 20);
    } else {
        canvas.fillRect(L.playmat, ui::rgba(11, 18, 34, 240), 20);
        canvas.strokeRect(L.playmat, ui::rgba(56, 189, 248, 80), 2, 20);
    }

    // 1. TOP OPPONENT COMPACT HUD + OPPONENT HAND FAN
    const int oppShakeX = (pvShakeSec_[1] > 0.0f) ? static_cast<int>(std::sin(nowSec * 68.0f) * 6.0f) : 0;
    const ui::Rect oppPv{L.oppPvBox.x + oppShakeX, L.oppPvBox.y, L.oppPvBox.w, L.oppPvBox.h};
    const bool directSelected = (duelMode_ == DuelInputMode::SelectAttackTarget && duelTargetSlot_ < 0);
    const bool directAllowed  = (duelMode_ == DuelInputMode::SelectAttackTarget && engine_.canAttackDirect(0, duelBoardSlot_));
    auto drawClothStatus = [&](const auto& player, ui::Rect bar, ui::Color color, bool targeted) {
        canvas.fillRect(bar, ui::rgba(32, 22, 24, 225), 8);
        const float ratio = std::clamp(float(player.hp) / cat.balance().startingPlayerHp, 0.f, 1.f);
        canvas.fillRect({bar.x, bar.y, int(bar.w * ratio), bar.h}, color, 8);
        canvas.strokeRect(bar, targeted ? kGold : ui::rgba(211, 177, 115), targeted ? 4 : 2, 8);
        drawOutlinedText(canvas, fonts.bold, std::to_string(player.hp) + tcgText(" PV"), bar.x + 16, bar.y + 4, 20,
                         kTextPrimary, ui::rgba(28, 21, 22), 1);
        const int step = std::min(31, 314 / std::max(1, int(player.freeEnergies.size())));
        for (int i = 0; i < int(player.freeEnergies.size()); ++i)
            drawElementHexBadge(canvas, fonts, 807 + i * step, bar.y + 16, 13,
                                player.freeEnergies[i].element, "", player.freeEnergies[i].spent);
        drawOutlinedText(canvas, fonts.bold, player.name, 1870 - fonts.bold.measure(player.name, 21),
                         bar.y + 2, 21, kTextPrimary, ui::rgba(28, 21, 22), 2);
    };
    if (kExpandedArena) drawClothStatus(opp, oppPv, kDanger, directSelected);
    else {
        canvas.fillRect(oppPv, directSelected ? ui::rgba(220, 38, 38, 130) : kPanel, 12);
        canvas.strokeRect(oppPv, directSelected ? kGold : (directAllowed ? kDanger : (engine_.activePlayer() == 1 ? kDanger : kBorderMuted)),
                          directSelected ? 3 : 2, 12);
        const float oppRatio = std::clamp(static_cast<float>(opp.hp) / static_cast<float>(cat.balance().startingPlayerHp), 0.0f, 1.0f);
        canvas.fillRect({oppPv.x + 10, oppPv.y + 34, oppPv.w - 20, 11}, ui::rgba(15, 23, 42, 220), 5);
        canvas.fillRect({oppPv.x + 10, oppPv.y + 34, static_cast<int>((oppPv.w - 20) * oppRatio), 11}, kDanger, 5);
        fonts.bold.drawTruncated(canvas, opp.name, oppPv.x + 12, oppPv.y + 6, 17, 230, kTextPrimary);
        const std::string oppPvTxt = std::to_string(opp.hp) + tcgText(" PV");
        fonts.bold.draw(canvas, oppPvTxt, oppPv.x + oppPv.w - 12 - fonts.bold.measure(oppPvTxt, 19), oppPv.y + 5, 19,
                        directSelected ? kGold : ui::rgba(254, 202, 202));
    }
    if (directAllowed) {
        const char* dirTag = directSelected ? tcgText("ATACAR PV DIRETO [X]") : tcgText("PV DIRETO ALVO");
        const int dw = fonts.bold.measure(dirTag, 13) + 20;
        const ui::Rect dPill{oppPv.x + (oppPv.w - dw) / 2, oppPv.y + oppPv.h + 2, dw, 22};
        canvas.fillRect(dPill, ui::rgba(127, 29, 29, 235), 8);
        canvas.strokeRect(dPill, kGold, 1, 8);
        fonts.bold.draw(canvas, dirTag, dPill.x + 10, fonts.bold.centeredY(dPill.y, dPill.h, 13), 13, kGold);
    }

    // Opponent Hand Card-Back Fan at top center
    {
        const int ohc = static_cast<int>(opp.hand.size());
        const int shown = std::min(ohc, 10);
        for (int i = 0; i < shown; ++i) {
            // Suppress card currently in DrawFlight to opponent hand
            bool inDraw = false;
            for (const auto& a : duelAnims_) {
                if (a.kind == DuelAnimKind::DrawFlight && a.playerIdx == 1 && a.dstSlot == i) {
                    inDraw = true;
                    break;
                }
            }
            if (inDraw) continue;
            drawTcgCardBack(canvas, fonts, oppHandCardRect(L, ohc, i), nowSec, false, ui::rgba(248, 113, 113));
        }
        const std::string ohLbl = tcgText("Mão: ") + std::to_string(ohc);
        const int ohw = fonts.bold.measure(ohLbl, 13) + 18;
        const ui::Rect ohPill{L.oppHandArea.x + L.oppHandArea.w - ohw, L.oppHandArea.y + 18, ohw, 26};
        canvas.fillRect(ohPill, kPanel, 13);
        canvas.strokeRect(ohPill, ui::rgba(248, 113, 113, 140), 1, 13);
        fonts.bold.draw(canvas, ohLbl, ohPill.x + 9, fonts.bold.centeredY(ohPill.y, ohPill.h, 13), 13, kTextPrimary);
    }

    // Opponent Free Energy Reserve & Counts Pod
    if (!kExpandedArena) {
        canvas.fillRect(L.oppResBox, kPanel, 12);
        canvas.strokeRect(L.oppResBox, engine_.activePlayer() == 1 ? kDanger : kBorderMuted, 1, 12);
        fonts.semibold.draw(canvas, tcgText("Reserva IA (") + std::to_string(engine_.readyFreeEnergyCount(1)) + "/" +
                                    std::to_string(opp.freeEnergies.size()) + ")",
                            L.oppResBox.x + 14, L.oppResBox.y + 8, 13, kTextSec);
        for (size_t i = 0; i < opp.freeEnergies.size() && i < 10; ++i) {
            drawElementHexBadge(canvas, fonts, L.oppResBox.x + 24 + static_cast<int>(i) * 28, L.oppResBox.y + 38, 11,
                                opp.freeEnergies[i].element, "", opp.freeEnergies[i].spent);
        }
        const std::string oppPileTxt = tcgText("Deck: ") + std::to_string(opp.deck.size()) + tcgText("  •  Cem: ") + std::to_string(opp.graveyard.size());
        fonts.semibold.draw(canvas, oppPileTxt,
                            L.oppResBox.x + L.oppResBox.w - 14 - fonts.semibold.measure(oppPileTxt, 13),
                            L.oppResBox.y + 8, 13, kTextDim);

    }
    // 3. PHYSICAL DECK & GRAVEYARD PILES (both players)
    auto drawDeckPile = [&](ui::Rect r, size_t deckCount, ui::Color accent, const char* tag) {
        if (deckCount == 0) {
            fonts.bold.draw(canvas, tag, r.x + (r.w - fonts.bold.measure(tag, 12)) / 2, r.y + r.h / 2 - 16, 12, kTextDim);
            fonts.bold.draw(canvas, "0", r.x + (r.w - fonts.bold.measure("0", 16)) / 2, r.y + r.h / 2 + 4, 16, kDanger);
            return;
        }
        const int layers = std::min(4, 1 + static_cast<int>(deckCount) / 8);
        for (int k = layers - 1; k >= 1; --k) {
            const ui::Rect lr{r.x - k * 3, r.y - k * 3, r.w, r.h};
            canvas.fillRect(lr, ui::rgba(18, 26, 48, 235), 9);
            canvas.strokeRect(lr, ui::withAlpha(accent, 110), 1, 9);
        }
        drawTcgCardBack(canvas, fonts, r, nowSec, false, accent);

        const std::string cnt = std::to_string(deckCount);
        const ui::Rect badge{r.x + r.w / 2 - 22, r.y + r.h - 28, 44, 22};
        canvas.fillRect(badge, ui::rgba(8, 13, 24, 235), 11);
        canvas.strokeRect(badge, accent, 1, 11);
        fonts.bold.draw(canvas, cnt, badge.x + (badge.w - fonts.bold.measure(cnt, 13)) / 2,
                        fonts.bold.centeredY(badge.y, badge.h, 13), 13, kTextPrimary);
        fonts.bold.draw(canvas, tag, r.x + (r.w - fonts.bold.measure(tag, 11)) / 2, r.y - 16, 11, kTextSec);
    };

    auto drawGraveyardPile = [&](int ownerIdx, ui::Rect r, const std::vector<TcgCardInstance>& grave, bool hovered, const char* tag) {
        fonts.bold.draw(canvas, tag, r.x + (r.w - fonts.bold.measure(tag, 11)) / 2, r.y - 16, 11, ui::rgba(192, 132, 252));
        // Snapshot suppression if top card is still mid-DestroyFlight to this graveyard
        size_t visibleCount = grave.size();
        if (visibleCount > 0) {
            for (const auto& a : duelAnims_) {
                if (a.kind == DuelAnimKind::DestroyFlight && a.playerIdx == ownerIdx && a.cardId == grave.back().cardId) {
                    --visibleCount;
                    break;
                }
            }
        }
        if (visibleCount == 0) {
            const char* em = tcgText("VAZIO");
            fonts.semibold.draw(canvas, em, r.x + (r.w - fonts.semibold.measure(em, 12)) / 2,
                                fonts.semibold.centeredY(r.y, r.h, 12), 12, kTextDim);
            return;
        }
        const int stackLayers = std::min(3, static_cast<int>(visibleCount));
        for (int k = stackLayers - 1; k >= 1; --k) {
            const ui::Rect lr{r.x - k * 2, r.y - k * 2, r.w, r.h};
            canvas.fillRect(lr, ui::rgba(22, 18, 42, 235), 9);
            canvas.strokeRect(lr, ui::rgba(168, 85, 247, 110), 1, 9);
        }
        const auto& top = grave[visibleCount - 1];
        if (const TcgCardDef* gd = cat.findCard(top.cardId)) {
            TcgCardRenderOptions go{};
            go.foil = top.foil;
            go.fullArt = top.fullArt;
            go.compact = true;
            go.dimmed = true;
            go.focused = hovered;
            drawTcgCard(canvas, fonts, cat, *gd, r, nowSec, go);
            canvas.strokeRect(r, hovered ? kBorderFocus : ui::rgba(168, 85, 247, 175), hovered ? 2 : 1, 10);
        }
        const std::string cnt = tcgText("Cem: ") + std::to_string(visibleCount);
        const int bw = fonts.bold.measure(cnt, 11) + 14;
        const ui::Rect badge{r.x + (r.w - bw) / 2, r.y + r.h + 4, bw, 19};
        canvas.fillRect(badge, ui::rgba(24, 14, 44, 240), 9);
        canvas.strokeRect(badge, ui::rgba(192, 132, 252, 210), 1, 9);
        fonts.bold.draw(canvas, cnt, badge.x + 7, fonts.bold.centeredY(badge.y, badge.h, 11), 11, ui::rgba(233, 213, 255));
    };

    drawDeckPile(L.oppDeck, opp.deck.size(), ui::rgba(248, 113, 113), tcgText("DECK IA"));
    drawDeckPile(L.plyDeck, hum.deck.size(), kGold, "DECK");
    drawGraveyardPile(1, L.oppGrave, opp.graveyard, duelHoverKind_ == DuelHoverKind::EnemyGraveTop, tcgText("CEM. IA"));
    drawGraveyardPile(0, L.plyGrave, hum.graveyard, duelHoverKind_ == DuelHoverKind::PlayerGraveTop, tcgText("CEMITÉRIO"));

    // 4. FIELD CARDS
    auto drawFieldSlot = [&](int ownerIdx, ui::Rect r, const std::optional<TcgCardInstance>& fc, const char* emptyLbl, bool hovered) {
        fonts.bold.draw(canvas, emptyLbl, r.x + (r.w - fonts.bold.measure(emptyLbl, 11)) / 2, r.y - 16, 11, kBorderFocus);
        bool suppressed = false;
        for (const auto& a : duelAnims_) {
            if (a.kind == DuelAnimKind::PlayFlight && a.dstPlayerIdx == ownerIdx && a.cardKind == TcgCardKind::Field) {
                suppressed = true;
                break;
            }
        }
        if (fc.has_value() && !suppressed) {
            if (const TcgCardDef* fd = cat.findCard(fc->cardId)) {
                TcgCardRenderOptions o{}; o.foil = fc->foil; o.fullArt = fc->fullArt; o.compact = true; o.focused = hovered;
                drawTcgCard(canvas, fonts, cat, *fd, r, nowSec, o);
                if (hovered) {
                    canvas.strokeRect({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, kBorderFocus, 2, 12);
                }
                return;
            }
        }
        fonts.semibold.draw(canvas, tcgText("CAMPO"), r.x + (r.w - fonts.semibold.measure(tcgText("CAMPO"), 12)) / 2,
                            fonts.semibold.centeredY(r.y, r.h, 12), 12, kTextDim);
    };
    drawFieldSlot(1, L.oppField, opp.fieldCard, tcgText("CAMPO IA"), duelHoverKind_ == DuelHoverKind::EnemyField);
    drawFieldSlot(0, L.plyField, hum.fieldCard, tcgText("SEU CAMPO"), duelHoverKind_ == DuelHoverKind::PlayerField);

    // 5. PORTRAIT CREATURE SLOTS (with snapshot suppression, Ready-to-Attack pulsing aura, lunge & shake!)
    auto drawCreatureSlot = [&](int ownerIdx, int s, ui::Rect baseR) {
        const auto& p = engine_.player(ownerIdx);
        const bool isTargetMode = (ownerIdx == 1 && (duelMode_ == DuelInputMode::SelectEnemySlot || duelMode_ == DuelInputMode::SelectAttackTarget)) ||
                                  (ownerIdx == 0 && duelMode_ == DuelInputMode::SelectFriendlySlot);
        const bool isBoardFoc = (ownerIdx == 0 && duelMode_ == DuelInputMode::BrowseBoard && duelBoardSlot_ == s);
        const bool isTargetFoc = (isTargetMode && duelTargetSlot_ == s);
        const bool isHovered = ((ownerIdx == 1 && duelHoverKind_ == DuelHoverKind::EnemyCreature && duelHoverSlot_ == s) ||
                                (ownerIdx == 0 && duelHoverKind_ == DuelHoverKind::PlayerCreature && duelHoverSlot_ == s));

        // Check if creature summon is still flying into this slot
        bool summonSuppressed = false;
        for (const auto& a : duelAnims_) {
            if (a.kind == DuelAnimKind::PlayFlight && a.dstPlayerIdx == ownerIdx &&
                a.cardKind == TcgCardKind::Creature && a.dstSlot == s) {
                summonSuppressed = true;
                break;
            }
        }

        if (!p.creatures[static_cast<size_t>(s)].has_value() || summonSuppressed) {
            if (isBoardFoc) {
                canvas.strokeRect(baseR, kBorderFocus, 2, 12);
            }
            const char* em = (ownerIdx == 0) ? tcgText("CRIATURA") : tcgText("SLOT IA");
            fonts.semibold.draw(canvas, em, baseR.x + (baseR.w - fonts.semibold.measure(em, 12)) / 2,
                                fonts.semibold.centeredY(baseR.y, baseR.h, 12), 12, ui::rgba(100, 116, 139, 130));
            return;
        }

        // Apply Attack Lunge offset + Hit Shake offset
        ui::Rect r = baseR;
        const float shakeRem = slotShakeSec_[static_cast<size_t>(ownerIdx)][static_cast<size_t>(s)];
        if (shakeRem > 0.0f) {
            r.x += static_cast<int>(std::lround(std::sin(nowSec * 72.0f) * 7.0f * (shakeRem / 0.30f)));
        }
        for (const auto& a : duelAnims_) {
            if (a.kind == DuelAnimKind::AttackLunge && a.delaySec <= 0.0f &&
                a.playerIdx == ownerIdx && a.srcSlot == s && a.durationSec > 0.0f) {
                const float t = std::clamp(a.elapsedSec / a.durationSec, 0.0f, 1.0f);
                const float surge = (t < 0.38f) ? easeOutCubic(t / 0.38f) : (1.0f - easeOutCubic((t - 0.38f) / 0.62f));
                const auto [sx, sy] = slotCenter(ownerIdx, s);
                const auto [tx, ty] = slotCenter(a.dstPlayerIdx, a.dstSlot);
                const float lungeFrac = (a.dstSlot < 0) ? 0.56f : 0.72f;
                r.x += static_cast<int>(std::lround((tx - sx) * lungeFrac * surge));
                r.y += static_cast<int>(std::lround((ty - sy) * lungeFrac * surge));
                // Glowing elemental attack trail
                const ui::Color atkCol = elementVisual(a.element).light;
                canvas.line(sx, sy, static_cast<float>(r.x + r.w / 2), static_cast<float>(r.y + r.h / 2),
                            7.0f * surge, ui::withAlpha(atkCol, static_cast<uint8_t>(160.0f * surge)));
                break;
            }
        }

        const auto& cr = *p.creatures[static_cast<size_t>(s)];
        const TcgCardDef* def = cat.findCard(cr.card.cardId);
        if (!def) return;

        const bool readyToAtk = (ownerIdx == 0 && engine_.canCreatureAttack(0, s));
        const bool readyAbility = (ownerIdx == 0 && engine_.canActivateCreatureAbility(0, s));

        // Ready-to-Attack pulsing golden/emerald aura behind the card
        if (readyToAtk && engine_.activePlayer() == 0) {
            const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.2f + static_cast<float>(s) * 0.9f);
            const uint8_t glowA = static_cast<uint8_t>(42 + static_cast<int>(pulse * 48.0f));
            canvas.fillRect({r.x - 6, r.y - 6, r.w + 12, r.h + 12}, ui::withAlpha(kEmerald, glowA), 15);
            canvas.strokeRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8},
                              ui::withAlpha(kGold, static_cast<uint8_t>(145 + static_cast<int>(pulse * 95.0f))), 2, 14);
        }

        TcgCardRenderOptions o{};
        o.foil = cr.card.foil;
        o.fullArt = cr.card.fullArt;
        o.compact = true;
        o.focused = isBoardFoc || isTargetFoc || isHovered;
        o.overrideAtk = engine_.effectiveAtk(ownerIdx, s);
        o.overrideHp = cr.currentHp;
        o.overrideMaxHp = cr.maxHp;
        drawTcgCard(canvas, fonts, cat, *def, r, nowSec, o);

        if (kExpandedArena && (isBoardFoc || isTargetFoc)) {
            const ui::Rect frame{r.x - 7, r.y - 7, r.w + 14, r.h + 14};
            canvas.strokeRect(frame, ui::rgba(25, 18, 14), 7, 14);
            drawZoneCornerBrackets(canvas, frame, 35, 6, kGold);
            canvas.strokeRect({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, kTextPrimary, 2, 12);
        } else if (isTargetFoc) {
            canvas.strokeRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, kGold, 3, 14);
        } else if (isHovered) {
            canvas.strokeRect({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, kBorderFocus, 2, 14);
        }

        // Attached Energy Gems strip along top-left overhang
        for (size_t ei = 0; ei < cr.attachedEnergies.size() && ei < 5; ++ei) {
            const TcgCardDef* ed = cat.findCard(cr.attachedEnergies[ei].cardId);
            const TcgElement ee = ed ? ed->element : def->element;
            drawElementHexBadge(canvas, fonts, r.x + 12 + static_cast<int>(ei) * 20, r.y - 2, 8, ee, "");
        }

        // Compact Status Badges
        int tagX = r.x + r.w - 4;
        auto drawRightTag = [&](const char* txt, ui::Color bg, ui::Color fg) {
            const int tw = fonts.bold.measure(txt, 10) + 10;
            tagX -= tw;
            canvas.fillRect({tagX, r.y - 10, tw, 17}, bg, 5);
            fonts.bold.draw(canvas, txt, tagX + 5, fonts.bold.centeredY(r.y - 10, 17, 10), 10, fg);
            tagX -= 3;
        };
        if (cr.frozenTurns > 0) drawRightTag(tcgText("CONGELADO"), ui::rgba(2, 132, 199, 235), ui::rgba(224, 242, 254));
        else if (cr.shieldThisTurn) drawRightTag(tcgText("ESCUDO"), ui::rgba(161, 98, 7, 235), kGold);
        else if (cr.attachedEnergies.empty()) drawRightTag(tcgText("0 ENERG."), ui::rgba(51, 65, 85, 235), ui::rgba(203, 213, 225));
        else if (readyToAtk && engine_.activePlayer() == 0) drawRightTag(tcgText("PRONTO"), ui::rgba(6, 95, 70, 240), kGold);

        if (!cr.equipments.empty()) {
            const std::string eqTxt = tcgText("EQ:") + std::to_string(cr.equipments.size()) + "/2";
            drawRightTag(eqTxt.c_str(), ui::rgba(88, 28, 135, 235), ui::rgba(233, 213, 255));
        }
        if (readyAbility && engine_.activePlayer() == 0) {
            const ui::Rect abPip{r.x + 6, r.y + r.h - 20, 44, 16};
            canvas.fillRect(abPip, ui::rgba(14, 116, 144, 235), 5);
            fonts.bold.draw(canvas, "HAB.", abPip.x + 8, fonts.bold.centeredY(abPip.y, abPip.h, 10), 10, ui::rgba(224, 242, 254));
        }
    };

    for (int s = 0; s < 4; ++s) {
        drawCreatureSlot(1, s, L.oppCreatures[static_cast<size_t>(s)]);
        drawCreatureSlot(0, s, L.plyCreatures[static_cast<size_t>(s)]);
    }

    // 6. TRAPS (Opponent: face-down card backs; Player: owner sees armed/ready status)
    for (int t = 0; t < 3; ++t) {
        auto trapSuppressed = [&](int ownerIdx, int slot) {
            for (const auto& a : duelAnims_) {
                if (a.kind == DuelAnimKind::PlayFlight && a.dstPlayerIdx == ownerIdx &&
                    a.cardKind == TcgCardKind::Trap && a.dstSlot == slot) {
                    return true;
                }
            }
            return false;
        };

        auto singleTrap = [&](ui::Rect slot) {
            if (!kExpandedArena) return slot;
            return ui::Rect{slot.x + 5, slot.y + 3, slot.w - 10, slot.h - 7};
        };

        const ui::Rect otr = L.oppTraps[static_cast<size_t>(t)];
        if (opp.traps[static_cast<size_t>(t)].has_value() && !trapSuppressed(1, t)) {
            drawTcgCardBack(canvas, fonts, singleTrap(otr), nowSec, false, ui::rgba(168, 85, 247));
        } else {
            fonts.regular.draw(canvas, "ARM.", otr.x + 15, fonts.regular.centeredY(otr.y, otr.h, 10), 10, kTextDim);
        }

        const ui::Rect ptr = L.plyTraps[static_cast<size_t>(t)];
        if (hum.traps[static_cast<size_t>(t)].has_value() && !trapSuppressed(0, t)) {
            const bool isElig = engine_.hasPendingTrapPrompt() &&
                                std::find(engine_.pendingTrapPrompt().eligibleTrapSlots.begin(),
                                          engine_.pendingTrapPrompt().eligibleTrapSlots.end(), t) !=
                                    engine_.pendingTrapPrompt().eligibleTrapSlots.end();
            const bool isTrapHov = (duelHoverKind_ == DuelHoverKind::PlayerTrap && duelHoverSlot_ == t);
            drawTcgCardBack(canvas, fonts, singleTrap(ptr), nowSec, isElig || isTrapHov, isElig ? kGold : (isTrapHov ? kBorderFocus : kEmerald));
            const char* armLbl = isElig ? tcgText("PRONTA!") : tcgText("ARMADA");
            fonts.bold.draw(canvas, armLbl, ptr.x + (ptr.w - fonts.bold.measure(armLbl, 11)) / 2,
                            ptr.y + ptr.h + 4, 11, isElig ? kGold : kEmerald);
        } else {
            fonts.regular.draw(canvas, "ARM.", ptr.x + 15, fonts.regular.centeredY(ptr.y, ptr.h, 10), 10, kTextDim);
        }
    }

    // 7. CENTER CLASH STRIP (Turn & Stage/Phase Pill + Log Ticker + Auto-Pass Action Button)
    canvas.fillRect(L.centerStrip, ui::rgba(8, 14, 28, 224), 12);
    canvas.strokeRect(L.centerStrip, engine_.activePlayer() == 0 ? kEmeraldBd : kDanger, 1, 12);

    const std::string turnPhaseTxt = "T" + std::to_string(engine_.turnNumber()) + " • " +
                                     (engine_.activePlayer() == 0 ? tcgText("SUA VEZ") : tcgText("VEZ DA IA")) + " • " +
                                     duelPhaseLabel();
    const int tpW = std::min(430, fonts.bold.measure(turnPhaseTxt, 14) + 28);
    const ui::Rect turnPill{L.centerStrip.x + 10, L.centerStrip.y + 11, tpW, 38};
    canvas.fillRect(turnPill, engine_.activePlayer() == 0 ? kEmeraldBg : kDangerBg, 8);
    canvas.strokeRect(turnPill, engine_.activePlayer() == 0 ? kEmeraldBd : kDanger, 1, 8);
    fonts.bold.drawTruncated(canvas, turnPhaseTxt, turnPill.x + 14, fonts.bold.centeredY(turnPill.y, turnPill.h, 14),
                             14, tpW - 24, engine_.activePlayer() == 0 ? kEmerald : kDanger);

    const int logX = turnPill.x + turnPill.w + 16;
    const int logMaxW = L.endTurnBtn.x - logX - 16;
    if (logMaxW > 60) {
        fonts.semibold.drawTruncated(canvas, engine_.lastLogMessage(), logX,
                                     fonts.semibold.centeredY(L.centerStrip.y, L.centerStrip.h, 16),
                                     16, logMaxW, kTextPrimary);
    }

    const bool autoPassReady = isAutoPassPrimed();
    if (autoPassReady) {
        const float pulse = 0.5f + 0.5f * std::sin(nowSec * 6.0f);
        canvas.fillRect({L.endTurnBtn.x - 4, L.endTurnBtn.y - 4, L.endTurnBtn.w + 8, L.endTurnBtn.h + 8},
                        ui::withAlpha(kGold, static_cast<uint8_t>(40 + pulse * 48)), 14);
    }
    const std::string endLbl = autoPassReady
                                   ? tcgText("Sem Ações — Passar Turno [X/R1]")
                                   : (engine_.activePlayer() == 0 ? tcgText("Encerrar Turno [R1]") : tcgText("Vez da IA..."));
    drawButton(canvas, fonts, L.endTurnBtn, kExpandedArena && engine_.activePlayer() == 0 ? (engine_.stage() == TurnStage::Main ? tcgText("Entrar em combate") : engine_.stage() == TurnStage::Combat ? tcgText("Ir para finalização") : tcgText("Encerrar turno")) : endLbl, engine_.activePlayer() == 0,
               autoPassReady ? kGold : kEmerald, engine_.activePlayer() != 0, autoPassReady ? 14 : 15);

    // 8. COMPACT PLAYER PV & FREE FIELD ENERGY RESERVE STRIP (integrated inside lower playmat)
    const int plyShakeX = (pvShakeSec_[0] > 0.0f) ? static_cast<int>(std::sin(nowSec * 68.0f) * 6.0f) : 0;
    if (kExpandedArena) {
        auto bar = L.plyPvBox;
        bar.x += plyShakeX;
        drawClothStatus(hum, bar, kEmerald, false);
    } else {
        canvas.fillRect(L.plyBar, ui::rgba(11, 18, 34, 224), 12);
        canvas.strokeRect(L.plyBar, engine_.activePlayer() == 0 ? kEmeraldBd : kBorderMuted, 1, 12);

        const ui::Rect plyPv{L.plyPvBox.x + plyShakeX, L.plyPvBox.y, L.plyPvBox.w, L.plyPvBox.h};
        canvas.fillRect(plyPv, kPanelSub, 10);
        const float plyRatio = std::clamp(static_cast<float>(hum.hp) / static_cast<float>(cat.balance().startingPlayerHp), 0.0f, 1.0f);
        canvas.fillRect({plyPv.x + 10, plyPv.y + 30, plyPv.w - 20, 10}, ui::rgba(10, 16, 30, 220), 5);
        canvas.fillRect({plyPv.x + 10, plyPv.y + 30, static_cast<int>((plyPv.w - 20) * plyRatio), 10}, kEmerald, 5);
        fonts.bold.drawTruncated(canvas, hum.name, plyPv.x + 12, plyPv.y + 5, 16, 220, kTextPrimary);
        const std::string plyPvTxt = std::to_string(hum.hp) + tcgText(" PV");
        fonts.bold.draw(canvas, plyPvTxt, plyPv.x + plyPv.w - 12 - fonts.bold.measure(plyPvTxt, 18), plyPv.y + 4, 18, kEmerald);

        const int resX = 432;
        fonts.bold.draw(canvas, tcgText("RESERVA LIVRE (") + std::to_string(engine_.readyFreeEnergyCount(0)) + "/" +
                                std::to_string(hum.freeEnergies.size()) + ")",
                        resX, L.plyBar.y + 6, 13, kGold);
        if (hum.freeEnergies.empty()) {
            fonts.regular.draw(canvas, tcgText("Vazia — jogue 1 Energia/turno aqui ou em uma criatura"), resX, L.plyBar.y + 28, 13, kTextDim);
        } else {
            for (size_t i = 0; i < hum.freeEnergies.size() && i < 14; ++i) {
                drawElementHexBadge(canvas, fonts, resX + 14 + static_cast<int>(i) * 30, L.plyBar.y + 37, 11,
                                    hum.freeEnergies[i].element, "", hum.freeEnergies[i].spent);
            }
        }
        const std::string energyTurnStr = tcgText("Energia/Turno: ") + std::to_string(engine_.canPlayEnergyThisTurn(0) ? 1 : 0) + "/1";
        fonts.semibold.draw(canvas, energyTurnStr,
                            L.plyBar.x + L.plyBar.w - 16 - fonts.semibold.measure(energyTurnStr, 14),
                            fonts.semibold.centeredY(L.plyBar.y, L.plyBar.h, 14), 14,
                            engine_.canPlayEnergyThisTurn(0) ? kGold : kTextDim);

    }
    // 9. FLOATING PLAYER HAND (Zero opaque dock! Tucks smoothly during Board/Target modes)
    if (!kExpandedArena || (duelMode_ == DuelInputMode::BrowseHand && engine_.activePlayer() == 0)) {
        canvas.setClip({0, 0, kExpandedArena ? kW : L.sidebar.x, L.bottomHud.y});
        const int hc = static_cast<int>(hum.hand.size());
        const bool tucked = (duelMode_ != DuelInputMode::BrowseHand);
        const int topHandIdx = (duelHoverKind_ == DuelHoverKind::HandCard && duelHoverSlot_ >= 0 && duelHoverSlot_ < hc)
                                   ? duelHoverSlot_
                                   : ((duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ >= 0 && duelHandIdx_ < hc)
                                          ? duelHandIdx_
                                          : -1);
        auto isHandCardInFlight = [&](int idx) {
            for (const auto& a : duelAnims_) {
                if (a.kind == DuelAnimKind::DrawFlight && a.playerIdx == 0 &&
                    a.dstSlot == idx) {
                    return true;
                }
            }
            return false;
        };
        for (int i = 0; i < hc; ++i) {
            if (i == topHandIdx) continue;
            const auto& inst = hum.hand[static_cast<size_t>(i)];
            if (isHandCardInFlight(i)) continue;
            if (const TcgCardDef* def = cat.findCard(inst.cardId)) {
                const ui::Rect r = duelHandCardRect(L, hc, i, false, tucked);
                const bool playable = engine_.canPlayCardFromHand(0, i);
                TcgCardRenderOptions o{};
                o.foil = inst.foil;
                o.fullArt = inst.fullArt;
                o.compact = true;
                if (kExpandedArena) engine_.effectiveCost(0, *def, &o.handElementCost, &o.handAnyCost);
                o.dimmed = (engine_.activePlayer() == 0 && !playable);
                canvas.fillRect({r.x + 4, r.y + 8, r.w, r.h}, ui::rgba(0, 0, 0, 125), 12);
                drawTcgCard(canvas, fonts, cat, *def, r, nowSec, o);
                if (playable && engine_.activePlayer() == 0) {
                    canvas.strokeRect({r.x - 2, r.y - 2, r.w + 4, r.h + 4}, kEmeraldBd, 2, 13);
                }
            }
        }
        if (topHandIdx >= 0 && topHandIdx < hc) {
            const auto& inst = hum.hand[static_cast<size_t>(topHandIdx)];
            if (!isHandCardInFlight(topHandIdx)) {
                if (const TcgCardDef* def = cat.findCard(inst.cardId)) {
                    const ui::Rect r = duelHandCardRect(L, hc, topHandIdx, !tucked, tucked);
                    const bool playable = engine_.canPlayCardFromHand(0, topHandIdx);
                    TcgCardRenderOptions o{};
                    o.foil = inst.foil;
                    o.fullArt = inst.fullArt;
                    o.compact = true;
                    if (kExpandedArena) engine_.effectiveCost(0, *def, &o.handElementCost, &o.handAnyCost);
                    o.focused = true;
                    canvas.fillRect({r.x + 6, r.y + 12, r.w, r.h}, ui::rgba(0, 0, 0, 155), 13);
                    drawTcgCard(canvas, fonts, cat, *def, r, nowSec, o);
                    if (playable && engine_.activePlayer() == 0) {
                        canvas.strokeRect({r.x - 2, r.y - 2, r.w + 4, r.h + 4}, kEmeraldBd, 2, 13);
                    }
                }
            }
        }
        canvas.resetClip();
    }

    // 10. EVENT-DRIVEN DUEL ANIMATIONS (Card Flights, Destroys, Energy Orbs, Spell/Trap/Ability Bursts, Rings, -DMG/+HP, Turn/Phase Banner)
    for (const auto& a : duelAnims_) {
        if (a.delaySec > 0.0f || a.durationSec <= 0.0f) continue;
        const float t = std::clamp(a.elapsedSec / a.durationSec, 0.0f, 1.0f);
        const float u = easeOutCubic(t);
        const float arc = -34.0f * 4.0f * t * (1.0f - t);
        const ui::Color eCol = elementVisual(a.element).color;
        const ui::Color eHi  = elementVisual(a.element).light;

        if (a.kind == DuelAnimKind::DrawFlight) {
            const ui::Rect src = (a.playerIdx == 0) ? L.plyDeck : L.oppDeck;
            const ui::Rect dst = (a.playerIdx == 0)
                                     ? duelHandCardRect(L, std::max(1, static_cast<int>(hum.hand.size())),
                                                        std::clamp(a.dstSlot, 0, std::max(0, static_cast<int>(hum.hand.size()) - 1)),
                                                        false, duelMode_ != DuelInputMode::BrowseHand)
                                     : oppHandCardRect(L, std::max(1, static_cast<int>(opp.hand.size())),
                                                       std::clamp(a.dstSlot, 0, std::max(0, static_cast<int>(opp.hand.size()) - 1)));
            const float cx = lerpInt(src.x + src.w / 2, dst.x + dst.w / 2, u);
            const float cy = lerpInt(src.y + src.h / 2, dst.y + dst.h / 2, u) + arc;
            const int baseW = lerpInt(src.w, dst.w, u);
            const int fh = lerpInt(src.h, dst.h, u);
            float scaleX = 1.0f;
            bool showFront = false;
            if (a.playerIdx == 0) {
                if (t < 0.36f) scaleX = std::max(0.14f, 1.0f - (t / 0.36f));
                else { showFront = true; scaleX = std::min(1.0f, (t - 0.36f) / 0.24f); }
            }
            const int fw = std::max(14, static_cast<int>(std::lround(static_cast<float>(baseW) * scaleX)));
            const ui::Rect fr{static_cast<int>(std::lround(cx)) - fw / 2, static_cast<int>(std::lround(cy)) - fh / 2, fw, fh};
            canvas.fillRect({fr.x + 6, fr.y + 10, fr.w, fr.h}, ui::rgba(0, 0, 0, 130), 10);
            if (fw < 96) {
                canvas.fillRect(fr, showFront ? elementVisual(a.element).mid : ui::rgba(20, 30, 56, 245), 8);
                canvas.strokeRect(fr, kGold, 2, 8);
                canvas.fillCircle(cx, cy, static_cast<float>(std::max(6, fw / 3)), ui::withAlpha(eHi, 160));
            } else if (showFront) {
                if (const TcgCardDef* def = cat.findCard(a.cardId)) {
                    TcgCardRenderOptions fo{}; fo.foil = a.foil; fo.fullArt = a.fullArt; fo.compact = true; fo.focused = true;
                    drawTcgCard(canvas, fonts, cat, *def, fr, nowSec, fo);
                }
            } else {
                drawTcgCardBack(canvas, fonts, fr, nowSec, true, a.playerIdx == 0 ? kGold : ui::rgba(248, 113, 113));
            }
        } else if (a.kind == DuelAnimKind::PlayFlight) {
            ui::Rect src{};
            if (a.srcSlot < 0) {
                src = (a.playerIdx == 0) ? L.plyGrave : L.oppGrave; // Revive from Graveyard!
            } else if (a.playerIdx == 0) {
                src = duelHandCardRect(L, std::max(1, static_cast<int>(hum.hand.size()) + 1), a.srcSlot, true, false);
            } else {
                src = oppHandCardRect(L, std::max(1, static_cast<int>(opp.hand.size()) + 1), std::clamp(a.srcSlot, 0, 9));
            }
            ui::Rect dst{};
            if (a.cardKind == TcgCardKind::Field) dst = (a.dstPlayerIdx == 0) ? L.plyField : L.oppField;
            else if (a.cardKind == TcgCardKind::Trap) dst = (a.dstPlayerIdx == 0) ? L.plyTraps[std::clamp(a.dstSlot, 0, 2)] : L.oppTraps[std::clamp(a.dstSlot, 0, 2)];
            else dst = (a.dstPlayerIdx == 0) ? L.plyCreatures[std::clamp(a.dstSlot, 0, 3)] : L.oppCreatures[std::clamp(a.dstSlot, 0, 3)];

            const float pop = 1.0f + 0.14f * std::sin(t * 3.1415926f);
            const int fw = static_cast<int>(std::lround(static_cast<float>(lerpInt(src.w, dst.w, u)) * pop));
            const int fh = static_cast<int>(std::lround(static_cast<float>(lerpInt(src.h, dst.h, u)) * pop));
            const int cx = lerpInt(src.x + src.w / 2, dst.x + dst.w / 2, u);
            const int cy = lerpInt(src.y + src.h / 2, dst.y + dst.h / 2, u) + static_cast<int>(arc);
            const ui::Rect fr{cx - fw / 2, cy - fh / 2, fw, fh};
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(fw) * 0.65f, ui::withAlpha(eCol, 42));
            if (a.cardKind == TcgCardKind::Trap) {
                drawTcgCardBack(canvas, fonts, fr, nowSec, true, a.playerIdx == 0 ? kEmerald : ui::rgba(168, 85, 247));
            } else if (const TcgCardDef* def = cat.findCard(a.cardId)) {
                TcgCardRenderOptions fo{}; fo.foil = a.foil; fo.fullArt = a.fullArt; fo.compact = true; fo.focused = true;
                drawTcgCard(canvas, fonts, cat, *def, fr, nowSec, fo);
            }
        } else if (a.kind == DuelAnimKind::DestroyFlight) {
            const ui::Rect src = (a.playerIdx == 0) ? L.plyCreatures[std::clamp(a.srcSlot, 0, 3)]
                                                    : L.oppCreatures[std::clamp(a.srcSlot, 0, 3)];
            const ui::Rect dst = (a.playerIdx == 0) ? L.plyGrave : L.oppGrave;
            const float scale = 1.0f - 0.42f * u;
            const int fw = std::max(28, static_cast<int>(std::lround(static_cast<float>(lerpInt(src.w, dst.w, u)) * scale)));
            const int fh = std::max(40, static_cast<int>(std::lround(static_cast<float>(lerpInt(src.h, dst.h, u)) * scale)));
            const int cx = lerpInt(src.x + src.w / 2, dst.x + dst.w / 2, u);
            const int cy = lerpInt(src.y + src.h / 2, dst.y + dst.h / 2, u) + static_cast<int>(arc * 0.8f);
            const ui::Rect fr{cx - fw / 2, cy - fh / 2, fw, fh};
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(fw) * 0.72f,
                              ui::rgba(168, 85, 247, static_cast<uint8_t>(115.0f * (1.0f - t))));
            if (const TcgCardDef* def = cat.findCard(a.cardId)) {
                TcgCardRenderOptions fo{}; fo.foil = a.foil; fo.fullArt = a.fullArt; fo.compact = true; fo.dimmed = true;
                drawTcgCard(canvas, fonts, cat, *def, fr, nowSec, fo);
            }
        } else if (a.kind == DuelAnimKind::EnergyOrb) {
            const int handCount = static_cast<int>(engine_.player(a.playerIdx).hand.size()) + 1;
            const ui::Rect sourceCard = a.playerIdx == 0 ? duelHandCardRect(L, handCount, a.srcSlot, true)
                                                        : oppHandCardRect(L, handCount, a.srcSlot);
            const auto [sx, sy] = a.energyFromHand ? std::pair<float,float>{sourceCard.x + sourceCard.w * 0.5f, sourceCard.y + sourceCard.h * 0.5f} :
                                  (a.srcSlot >= 0 && a.srcSlot < 4)
                                      ? slotCenter(a.playerIdx, a.srcSlot)
                                      : std::pair<float, float>{static_cast<float>(L.playmat.x + L.playmat.w / 2),
                                                                static_cast<float>(a.playerIdx == 0 ? 840 : 45)};
            const auto& reserve = engine_.player(a.dstPlayerIdx).freeEnergies;
            const int step = std::min(31, 314 / std::max(1, int(reserve.size())));
            const auto [dx, dy] = kExpandedArena && a.reserveDestination ?
                                    std::pair<float,float>{float(807 + std::max(0, a.dstSlot) * step),
                                        float((a.dstPlayerIdx == 0 ? L.plyPvBox : L.oppPvBox).y + 16)} :
                                  (!a.reserveDestination && a.dstSlot >= 0 && a.dstSlot < 4)
                                      ? slotCenter(a.dstPlayerIdx, a.dstSlot)
                                      : std::pair<float, float>{static_cast<float>(kExpandedArena ? 807 : (a.dstPlayerIdx == 0 ? 520 : 1080)),
                                                                static_cast<float>(a.dstPlayerIdx == 0 ? L.plyBar.y + 34 : L.oppResBox.y + 36)};
            const float ox = sx + (dx - sx) * u;
            const float oy = sy + (dy - sy) * u + arc * 0.7f;
            canvas.fillCircle(ox, oy, 22.0f, ui::withAlpha(eHi, 75));
            drawElementHexBadge(canvas, fonts, static_cast<int>(ox), static_cast<int>(oy), 13, a.element, "");
        } else if (a.kind == DuelAnimKind::SpellRipple) {
            const float sx = static_cast<float>(L.playmat.x + L.playmat.w / 2);
            const float sy = static_cast<float>(a.playerIdx == 0 ? 740 : 160);
            const auto [tx, ty] = slotCenter(a.dstPlayerIdx, a.dstSlot);
            const float bx = sx + (tx - sx) * u;
            const float by = sy + (ty - sy) * u + arc * 0.6f;
            canvas.line(sx, sy, bx, by, 5.0f, ui::withAlpha(eHi, static_cast<uint8_t>(210.0f * (1.0f - 0.5f * t))));
            canvas.fillCircle(bx, by, 26.0f + 30.0f * (1.0f - t), ui::withAlpha(eCol, static_cast<uint8_t>(145.0f * (1.0f - t))));
            canvas.strokeCircle(tx, ty, 24.0f + 95.0f * u, 4.0f, ui::withAlpha(eHi, static_cast<uint8_t>(225.0f * (1.0f - t))));
            if (t < 0.65f) {
                if (const TcgCardDef* def = cat.findCard(a.cardId)) {
                    const int cw = 128, ch = 180;
                    const ui::Rect spR{static_cast<int>(sx) - cw / 2, static_cast<int>(sy) - ch / 2 - static_cast<int>(u * 40.0f), cw, ch};
                    TcgCardRenderOptions fo{}; fo.foil = a.foil; fo.fullArt = a.fullArt; fo.compact = true; fo.focused = true;
                    drawTcgCard(canvas, fonts, cat, *def, spR, nowSec, fo);
                }
            }
        } else if (a.kind == DuelAnimKind::TrapBurst) {
            const auto [sx, sy] = slotCenter(a.playerIdx, a.srcSlot, TcgCardKind::Trap);
            const auto [tx, ty] = slotCenter(a.dstPlayerIdx, a.dstSlot);
            canvas.line(sx, sy, tx, ty, 6.0f * (1.0f - t * 0.5f), ui::withAlpha(kGold, static_cast<uint8_t>(220.0f * (1.0f - t))));
            canvas.strokeCircle(sx, sy, 18.0f + 78.0f * u, 3.5f, ui::withAlpha(kGold, static_cast<uint8_t>(235.0f * (1.0f - t))));
            canvas.fillCircle(tx, ty, 44.0f * (1.0f - t), ui::withAlpha(ui::rgba(192, 132, 252), static_cast<uint8_t>(155.0f * (1.0f - t))));
        } else if (a.kind == DuelAnimKind::AbilityBurst) {
            const auto [sx, sy] = slotCenter(a.playerIdx, a.srcSlot);
            canvas.strokeCircle(sx, sy, 28.0f + 84.0f * u, 4.0f, ui::withAlpha(kBorderFocus, static_cast<uint8_t>(230.0f * (1.0f - t))));
            canvas.strokeCircle(sx, sy, 14.0f + 54.0f * u, 2.5f, ui::withAlpha(kGold, static_cast<uint8_t>(210.0f * (1.0f - t))));
        }
    }

    for (const auto& ring : duelImpactRings_) {
        if (ring.delaySec > 0.0f || ring.durationSec <= 0.0f) continue;
        const float t = std::clamp(ring.elapsedSec / ring.durationSec, 0.0f, 1.0f);
        const float u = easeOutCubic(t);
        const auto [cx, cy] = slotCenter(ring.playerIdx, ring.slot);
        const uint8_t a = static_cast<uint8_t>(235.0f * (1.0f - t));
        canvas.strokeCircle(cx, cy, 22.0f + 86.0f * u, 4.5f, ui::withAlpha(ring.color, a));
        canvas.fillCircle(cx, cy, 38.0f * (1.0f - t), ui::withAlpha(ring.color, static_cast<uint8_t>(a / 2)));
    }

    for (const auto& ft : duelFloatingTexts_) {
        if (ft.delaySec > 0.0f || ft.durationSec <= 0.0f) continue;
        const float t = std::clamp(ft.elapsedSec / ft.durationSec, 0.0f, 1.0f);
        const float rise = easeOutCubic(t) * 44.0f;
        const uint8_t alpha = (t < 0.70f) ? 255 : static_cast<uint8_t>(std::clamp(255.0f * (1.0f - (t - 0.70f) / 0.30f), 0.0f, 255.0f));
        const auto [cx, cy] = slotCenter(ft.playerIdx, ft.slot);
        const int px = 28;
        const int tw = fonts.bold.measure(ft.text, px);
        const int tx = static_cast<int>(std::lround(cx)) - tw / 2;
        const int ty = static_cast<int>(std::lround(cy - rise)) - 14;
        drawOutlinedText(canvas, fonts.bold, ft.text, tx, ty, px, ui::withAlpha(ft.color, alpha),
                         ui::rgba(6, 10, 20, alpha), 2);
    }

    // Animated Turn & Phase Ribbon Banner
    if (duelBanner_.active && duelBanner_.durationSec > 0.0f) {
        const float t = std::clamp(duelBanner_.elapsedSec / duelBanner_.durationSec, 0.0f, 1.0f);
        const float enter = (t < 0.18f) ? easeOutCubic(t / 0.18f) : 1.0f;
        const float exitFade = (t > 0.78f) ? std::clamp(1.0f - (t - 0.78f) / 0.22f, 0.0f, 1.0f) : 1.0f;
        const uint8_t ba = static_cast<uint8_t>(std::lround(240.0f * enter * exitFade));
        const int slideX = static_cast<int>(std::lround((1.0f - enter) * -140.0f));

        const int bw = 640;
        const int bh = 86;
        const int bx = L.playmat.x + (L.playmat.w - bw) / 2 + slideX;
        const int by = L.centerStrip.y - 13;
        const ui::Rect ban{bx, by, bw, bh};

        // Angled ribbon wing flares
        fillTriangleScan(canvas, static_cast<float>(bx - 38), static_cast<float>(by + bh / 2),
                         static_cast<float>(bx + 8), static_cast<float>(by + 6),
                         static_cast<float>(bx + 8), static_cast<float>(by + bh - 6),
                         ui::withAlpha(duelBanner_.accent, static_cast<uint8_t>(ba * 0.55f)));
        fillTriangleScan(canvas, static_cast<float>(bx + bw + 38), static_cast<float>(by + bh / 2),
                         static_cast<float>(bx + bw - 8), static_cast<float>(by + 6),
                         static_cast<float>(bx + bw - 8), static_cast<float>(by + bh - 6),
                         ui::withAlpha(duelBanner_.accent, static_cast<uint8_t>(ba * 0.55f)));

        canvas.fillRect({ban.x + 4, ban.y + 6, ban.w, ban.h}, ui::rgba(0, 0, 0, static_cast<uint8_t>(ba * 0.65f)), 16);
        canvas.fillRect(ban, ui::rgba(10, 17, 34, ba), 16);
        canvas.strokeRect(ban, ui::withAlpha(duelBanner_.accent, ba), 3, 16);
        canvas.fillRect({ban.x + 28, ban.y + 4, ban.w - 56, 3}, ui::withAlpha(duelBanner_.accent, ba), 2);

        const int tw = fonts.bold.measure(duelBanner_.turnTitle, 26);
        drawOutlinedText(canvas, fonts.bold, duelBanner_.turnTitle,
                         ban.x + (ban.w - tw) / 2, ban.y + 14, 26,
                         ui::withAlpha(kTextPrimary, ba), ui::rgba(6, 10, 20, ba), 2);

        const int pw = fonts.bold.measure(duelBanner_.phaseLabel, 16);
        drawOutlinedText(canvas, fonts.bold, duelBanner_.phaseLabel,
                         ban.x + (ban.w - pw) / 2, ban.y + 52, 16,
                         ui::withAlpha(duelBanner_.accent, ba), ui::rgba(6, 10, 20, ba), 1);
    }

    if (kExpandedArena) {
        if (duelMode_ == DuelInputMode::BrowseBoard && engine_.canActivateCreatureAbility(0, duelBoardSlot_))
            drawButton(canvas, fonts, duelAbilityBtnRect(L), tcgText("Ativar habilidade"), true, kBorderFocus, false, 16);
    } else {
        renderDuelInspector(canvas, fonts, nowSec);
    }
    // 12. BOTTOM CONTEXTUAL CONTROLS BAR
    if (!kExpandedArena) canvas.fillRect(L.bottomHud, ui::rgba(8, 13, 24, 244));
    const char* hint = tcgText("[Esq/Dir] Selecionar  •  [Cima/Baixo] Mão / Campo  •  [X] Jogar / Atacar  •  [△] Habilidade  •  [R3] Zoom  •  [R1] Fim Turno  •  [Options] Menu");
    if (autoPassReady) {
        hint = tcgText("SEM AÇÕES POSSÍVEIS: [X / R1] Passar Turno Automaticamente   •   [Cima/Baixo] Inspecionar Tabuleiro   •   [Options] Menu");
    } else if (duelMode_ == DuelInputMode::SelectAttackTarget) {
        hint = tcgText("ESCOLHA O ALVO DO ATAQUE: [Esq/Dir] Criatura ou PV Direto   •   [X] Confirmar Ataque   •   [O / Esc] Cancelar");
    } else if (duelMode_ == DuelInputMode::SelectFriendlySlot) {
        hint = tcgText("ESCOLHA UMA CRIATURA ALIADA: [Esq/Dir] Selecionar Slot   •   [X] Confirmar   •   [O / Esc] Cancelar");
    } else if (duelMode_ == DuelInputMode::SelectEnemySlot) {
        hint = tcgText("ESCOLHA UMA CRIATURA INIMIGA: [Esq/Dir] Selecionar Alvo   •   [X] Confirmar   •   [O / Esc] Cancelar");
    }
    if (kExpandedArena) {
        const bool targeting = duelMode_ == DuelInputMode::SelectAttackTarget ||
                               duelMode_ == DuelInputMode::SelectFriendlySlot || duelMode_ == DuelInputMode::SelectEnemySlot;
        std::string controls = tcgText("[D-pad] Navegar");
        controls += tcgText("    [×] ");
        controls += targeting ? tcgText("Confirmar alvo") : autoPassReady ? tcgText("Avançar") : tcgText("Jogar / Atacar");
        controls += tcgText("    [○] Voltar    [△] Habilidade    [R1] Avançar fase    [Options] Menu");
        controls += tcgText("    [Touchpad] Mão    [□] Histórico");
        drawOutlinedText(canvas, fonts.semibold, controls, 34, L.bottomHud.y + 13, 16, kTextPrimary, ui::rgba(28, 16, 9), 1);
        if (engine_.activePlayer() == 0) {
            drawOutlinedText(canvas, fonts.semibold, tcgText("[R3] Inspecionar"),
                             1680, L.bottomHud.y + 13, 16, kTextPrimary, ui::rgba(28, 16, 9), 1);
            if (duelMode_ == DuelInputMode::BrowseBoard && engine_.stage() != TurnStage::Combat &&
                !duelPaused_ && !engine_.isGameOver() && !engine_.hasPendingTrapPrompt()) {
                const std::string label = tcgText("Mão escondida  ·  [Touchpad] Mostrar");
                const int y = 950 + int(3 * std::sin(nowSec * 3));
                const int x = kW / 2;
                drawOutlinedText(canvas, fonts.semibold, label, x - fonts.semibold.measure(label, 18) / 2,
                                 y - 32, 18, ui::rgba(184, 235, 255), ui::rgba(12, 30, 52), 2);
                for (int i = 0; i < 2; ++i) {
                    const int top = y + i * 9;
                    const auto glow = ui::rgba(82, 198, 255, i ? 230 : 115);
                    canvas.line(x - 16, top, x, top + 10, 5, glow);
                    canvas.line(x, top + 10, x + 16, top, 5, glow);
                }
            }
        }
    } else fonts.semibold.draw(canvas, hint, 34, L.bottomHud.y + 13, 15, autoPassReady ? kGold : kTextSec);

    if (kExpandedArena && showDuelHistory_ && zoomMode_ == CardZoomMode::Off) {
        const ui::Rect panel{1402, 100, 482, 315};
        canvas.fillRect(panel, ui::rgba(14, 20, 31, 246), 12);
        fonts.bold.draw(canvas, tcgText("Histórico do duelo"), panel.x + 16, panel.y + 12, 18, kGold);
        const auto& log = engine_.log();
        int y = panel.y + panel.h - 12;
        for (auto it = log.rbegin(); it != log.rend(); ++it) {
            const auto lines = fonts.regular.wrap(it->message, 15, panel.w - 32, 3);
            y -= int(lines.size()) * 19 + 5;
            if (y < panel.y + 43) break;
            int row = y;
            for (const auto& line : lines) {
                fonts.regular.draw(canvas, line, panel.x + 16, row, 15, it->important ? kGold : kTextPrimary);
                row += 19;
            }
        }
    }

    // 13. SUB-MODALS (Energy Choice, Optional Trap Prompt, Pause, Result)
    if (duelMode_ == DuelInputMode::EnergyChoice) {
        renderEnergyChoiceOverlay(canvas, fonts, nowSec);
    }
    if (engine_.hasPendingTrapPrompt()) {
        renderTrapPromptOverlay(canvas, fonts, nowSec);
    }
    if (duelPaused_) {
        renderDuelPauseOverlay(canvas, fonts);
    }
    if (engine_.isGameOver()) {
        renderDuelResultOverlay(canvas, fonts);
    }
}

void TcgUi::renderEnergyChoiceOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    if (!kExpandedArena) canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 175));
    const ui::Rect box{kW / 2 - 380, 245, 760, 428};
    if (kExpandedArena) {
        drawDecisionTray(canvas, box, 11);
        fonts.bold.draw(canvas, tcgText("Onde jogar esta energia?"), box.x + 94, box.y + 25, 30, kTextPrimary);
        const int x = box.x + 332;
        fonts.bold.draw(canvas, tcgText("Ligar em criatura"), x, box.y + 114, 23, kTextPrimary);
        fonts.regular.draw(canvas, tcgText("Habilita ataques e efeitos da criatura escolhida."), x, box.y + 149, 17, kTextSec);
        canvas.fillRect({x, box.y + 192, 366, 1}, ui::rgba(70, 75, 90));
        fonts.bold.draw(canvas, tcgText("Reserva livre"), x, box.y + 215, 23, kTextPrimary);
        fonts.regular.draw(canvas, tcgText("Paga o custo das próximas cartas."), x, box.y + 250, 17, kTextSec);
    } else {
    canvas.fillRect(box, kPanel, 22);
    canvas.strokeRect(box, kGold, 3, 22);

    fonts.bold.draw(canvas, tcgText("ONDE JOGAR ESTA ENERGIA? (1 POR TURNO)"),
                    box.x + (box.w - fonts.bold.measure(tcgText("ONDE JOGAR ESTA ENERGIA? (1 POR TURNO)"), 23)) / 2,
                    box.y + 24, 23, kGold);
    const char* sub = tcgText("Ligar em Criatura libera ataques/efeitos; Reserva Livre paga custos de cartas.");
    fonts.regular.draw(canvas, sub, box.x + (box.w - fonts.regular.measure(sub, 16)) / 2, box.y + 60, 16, kTextSec);

    }
    const auto& hum = engine_.player(0);
    if (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size())) {
        const auto& inst = hum.hand[static_cast<size_t>(pendingHandCardIdx_)];
        if (const TcgCardDef* def = cat.findCard(inst.cardId)) {
            TcgCardRenderOptions o{}; o.foil = inst.foil; o.fullArt = inst.fullArt; o.compact = true;
            drawTcgCard(canvas, fonts, cat, *def, {kExpandedArena ? box.x + 129 : kW / 2 - 76, box.y + 98, 152, 200}, nowSec, o);
        }
    }

    drawButton(canvas, fonts, {kW / 2 - 330, 560, 310, 64},
               tcgText("Ligar em Criatura"), energyChoiceIdx_ == 0, kEmerald, !engine_.hasAnyFriendlyCreature(0), 19);
    drawButton(canvas, fonts, {kW / 2 + 20, 560, 310, 64},
               tcgText("Colocar na Reserva Livre"), energyChoiceIdx_ == 1, kGold, false, 19);

    if (kExpandedArena) return;
    const char* cancelHint = tcgText("[D-pad] Escolher    [×] Confirmar    [○] Cancelar");
    fonts.regular.draw(canvas, cancelHint, box.x + (box.w - fonts.regular.measure(cancelHint, 14)) / 2,
                       box.y + box.h - 30, 14, kTextDim);
}

void TcgUi::renderTrapPromptOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const auto& tp = engine_.pendingTrapPrompt();
    const auto& owner = engine_.player(tp.trapOwner);

    if (!kExpandedArena) canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 196));

    const int eligCount = static_cast<int>(tp.eligibleTrapSlots.size());
    const bool single = kExpandedArena && eligCount == 1;
    const int panelWidth = eligCount == 2 ? 920 : 1100;
    const ui::Rect box = single ? ui::Rect{kW / 2 - 380, 245, 760, 428} : kExpandedArena ? ui::Rect{(kW - panelWidth) / 2, 230, panelWidth, 474} : ui::Rect{kW / 2 - 440, 168, 880, 664};
    if (kExpandedArena) {
        drawDecisionTray(canvas, box, single ? 11 : (eligCount == 2 ? 12 : 13));
        fonts.bold.draw(canvas, tcgText("Ativar armadilha?"), box.x + 94, box.y + 24, 30, kTextPrimary);
    } else {
    canvas.fillRect({box.x + 8, box.y + 12, box.w, box.h}, ui::rgba(0, 0, 0, 160), 24);
    canvas.fillRect(box, ui::rgba(15, 22, 40, 248), 24);
    canvas.strokeRect(box, kGold, 4, 24);

    // Pulsing header ribbon announcing the Trap Activation opportunity!
    const ui::Rect hdr{box.x + 24, box.y + 22, box.w - 48, 56};
    canvas.fillRect(hdr, kGoldBg, 14);
    canvas.strokeRect(hdr, kGoldBorder, 2, 14);
    const char* title = tcgText("!  ARMADILHA DISPONÍVEL — DESEJA ATIVAR?  !");
    fonts.bold.draw(canvas, title, hdr.x + (hdr.w - fonts.bold.measure(title, 24)) / 2,
                    fonts.bold.centeredY(hdr.y, hdr.h, 24), 24, kGold);

    }
    // Event trigger description
    auto evLines = fonts.semibold.wrap(tp.eventSummary, 18, box.w - 72, 2);
    int ey = box.y + 92;
    if (!kExpandedArena) for (const auto& l : evLines) {
        fonts.semibold.draw(canvas, l, box.x + (box.w - fonts.semibold.measure(l, 18)) / 2, ey, 18, kTextPrimary);
        ey += 24;
    }

    // Render eligible Trap card(s) crystal-clear in the center (shared geometry with handlePointer!)
    const int selElig = std::clamp(trapSelectedEligibleIdx_, 0, std::max(0, eligCount - 1));
    if (!kExpandedArena && eligCount > 1) {
        const std::string multiHint = tcgText("[Cima/Baixo ou Clique] Escolher qual Armadilha ativar (") +
                                      std::to_string(selElig + 1) + "/" + std::to_string(eligCount) + ")";
        fonts.bold.draw(canvas, multiHint, box.x + (box.w - fonts.bold.measure(multiHint, 14)) / 2,
                        box.y + 132, 14, kGold);
    }

    for (int i = 0; i < eligCount; ++i) {
        const int slot = tp.eligibleTrapSlots[static_cast<size_t>(i)];
        if (slot < 0 || slot >= 3 || !owner.traps[static_cast<size_t>(slot)].has_value()) continue;
        const auto& inst = *owner.traps[static_cast<size_t>(slot)];
        if (const TcgCardDef* def = cat.findCard(inst.cardId)) {
            TcgCardRenderOptions opt{};
            opt.foil = inst.foil;
            opt.fullArt = inst.fullArt;
            opt.focused = (i == selElig);
            opt.compact = kExpandedArena || eligCount >= 3;
            if (kExpandedArena && i == selElig) {
                const int x = single ? box.x + 332 : box.x + 70 + eligCount * 180;
                const int width = box.x + box.w - 48 - x;
                fonts.bold.drawTruncated(canvas, def->name, x, box.y + 106, 24, width, kTextPrimary);
                int y = box.y + 149;
                for (const auto& line : fonts.regular.wrap(def->text, 18, width, 5)) {
                    fonts.regular.draw(canvas, line, x, y, 18, kTextPrimary);
                    y += 23;
                }
                y += 12;
                for (const auto& line : fonts.regular.wrap(tp.eventSummary, 15, width, 2)) {
                    fonts.regular.draw(canvas, line, x, y, 15, kTextSec);
                    y += 19;
                }
            }
            const auto card = trapPromptCardRect(eligCount, i);
            drawTcgCard(canvas, fonts, cat, *def, card, nowSec, opt);
            if (kExpandedArena && !single && i == selElig)
                drawZoneCornerBrackets(canvas, {card.x - 4, card.y - 4, card.w + 8, card.h + 8}, 20, 4, kGold);
        }
    }

    const char* choiceHint = tcgText("A ativação é opcional: você pode disparar agora ou manter virada para baixo.");
    if (!kExpandedArena) fonts.regular.draw(canvas, choiceHint, box.x + (box.w - fonts.regular.measure(choiceHint, 15)) / 2,
                       box.y + 548, 15, kTextSec);

    // Explicit User Choice Buttons: ATIVAR vs GUARDAR!
    drawButton(canvas, fonts, trapChoiceButton(eligCount, 0),
               kExpandedArena ? tcgText("Ativar") : tcgText("[×] Ativar armadilha"), trapChoiceBtn_ == 0, kEmerald, false, 20);
    drawButton(canvas, fonts, trapChoiceButton(eligCount, 1),
               kExpandedArena ? tcgText("Guardar") : tcgText("[○] Guardar"), trapChoiceBtn_ == 1, kDanger, false, 19);
}

void TcgUi::renderDuelPauseOverlay(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 185));
    const ui::Rect box{kW / 2 - 260, 320, 520, 380};
    canvas.fillRect(box, kPanel, 20);
    canvas.strokeRect(box, kBorderFocus, 2, 20);
    const char* title = tcgText("PAUSA — PSBOX TCG");
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 26)) / 2, box.y + 30, 26, kTextPrimary);

    drawButton(canvas, fonts, {kW / 2 - 210, 430, 420, 58}, tcgText("Continuar Duelo"), duelPauseIdx_ == 0, kEmerald, false, 20);
    drawButton(canvas, fonts, {kW / 2 - 210, 504, 420, 58}, tcgText("Render-se"), duelPauseIdx_ == 1, kDanger, false, 20);
    drawButton(canvas, fonts, {kW / 2 - 210, 578, 420, 58}, tcgText("Sair ao Menu TCG"), duelPauseIdx_ == 2, kBorderFocus, false, 20);
}

void TcgUi::renderDuelResultOverlay(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    const bool won = (engine_.winner() == 0);
    const auto& st = engine_.stats();
    if (kExpandedArena) {
        const ui::Rect panel{(kW - 1080) / 2, (kH - 530) / 2, 1080, 530};
        canvas.fillRect({0, 0, kW, kH}, ui::rgba(6, 9, 16, 130));
        drawLobbyArt(canvas, won ? 9 : 10, panel);
        drawLobbyArt(canvas, 14, panel);
        const int x = panel.x + 628;
        const auto accent = won ? kGold : ui::rgba(201, 226, 253);
        const char* title = won ? tcgText("Vitória") : tcgText("Derrota");
        fonts.bold.draw(canvas, title, panel.x + 793 - fonts.bold.measure(title, 64) / 2, panel.y + 44, 64, accent);
        canvas.fillRect({panel.x + 564, panel.y + 137, 446, 1}, ui::rgba(170, 139, 87));
        fonts.semibold.drawTruncated(canvas, engine_.player(1).name, x, panel.y + 171, 27, 394, kTextPrimary);
        fonts.regular.draw(canvas, std::to_string(st.turnsPlayed) + (st.turnsPlayed == 1 ? tcgText(" turno") : tcgText(" turnos")),
                           x, panel.y + 237, 25, kTextPrimary);
        if (won && duelGoldAwarded_ > 0) {
            const int reward = duelGoldAwarded_;
            fonts.bold.draw(canvas, "+" + std::to_string(reward) + tcgText(" Gold"), x, panel.y + 303, 27, kGold);
        }
        drawButton(canvas, fonts, resultButton(0), tcgText("Revanche"), duelResultIdx_ == 0, kEmerald, false, 21);
        drawButton(canvas, fonts, resultButton(1), tcgText("Menu TCG"), duelResultIdx_ == 1, kGold, false, 21);
        return;
    }
    canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 196));

    const ui::Rect box{kW / 2 - 340, 260, 680, 460};
    canvas.fillRect(box, kExpandedArena ? ui::rgba(12, 21, 32, 210) : kPanel, 24);
    canvas.strokeRect(box, won ? kGold : kDanger, 3, 24);

    const char* title = won ? tcgText("VITÓRIA NO DUELO!") : tcgText("DERROTA NO DUELO");
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 36)) / 2, box.y + 38, 36,
                    won ? kGold : kDanger);

    if (won && duelGoldAwarded_ > 0) {
        const std::string rew = "+" + std::to_string(duelGoldAwarded_) + tcgText(" Gold adicionado à carteira do Loft!");
        fonts.bold.draw(canvas, rew, box.x + (box.w - fonts.bold.measure(rew, 20)) / 2, box.y + 96, 20, kEmerald);
    }

    const ui::Rect statBox{box.x + 48, box.y + 148, box.w - 96, 174};
    canvas.fillRect(statBox, kPanelSub, 14);
    fonts.semibold.draw(canvas, tcgText("Oponente: ") + engine_.player(1).name, statBox.x + 24, statBox.y + 20, 18, kTextPrimary);
    fonts.regular.draw(canvas, tcgText("Turnos jogados: ") + std::to_string(st.turnsPlayed), statBox.x + 24, statBox.y + 58, 17, kTextSec);
    fonts.regular.draw(canvas, tcgText("Dano direto causado: ") + std::to_string(st.damageDealtByHuman) + tcgText(" PV"), statBox.x + 24, statBox.y + 92, 17, kTextSec);
    fonts.regular.draw(canvas, tcgText("Criaturas abatidas: ") + std::to_string(st.creaturesDestroyedByHuman) +
                               tcgText("   •   Armadilhas ativadas: ") + std::to_string(st.trapsActivatedByHuman),
                       statBox.x + 24, statBox.y + 126, 17, kTextSec);

    drawButton(canvas, fonts, {kW / 2 - 250, 620, 230, 58}, tcgText("Revanche"), duelResultIdx_ == 0, kEmerald, false, 20);
    drawButton(canvas, fonts, {kW / 2 + 20, 620, 230, 58}, tcgText("Menu TCG"), duelResultIdx_ == 1, kBorderFocus, false, 20);
}

void TcgUi::renderDuelInspector(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const DuelLayout L;
    const auto& cat = TcgCatalog::shared();
    const auto& hum = engine_.player(0);
    // 11. RIGHT SIDEBAR: FULL HIGH-DETAIL CARD INSPECTOR + DUEL LOG
    canvas.fillRect(L.sidebar, kPanel, 18);
    canvas.strokeRect(L.sidebar, kBorderMuted, 2, 18);
    fonts.bold.draw(canvas, tcgText("INSPETOR DE CARTA"), L.sidebar.x + 20, L.sidebar.y + 14, 15, kTextDim);

    const TcgCardDef* inspDef = nullptr;
    bool inspFoil = false, inspFA = false;
    int inspAtk = -1, inspHp = -1, inspMaxHp = -1;
    const TcgFieldCreature* inspCr = nullptr;
    resolveCardInspector(inspDef, inspFoil, inspFA, inspAtk, inspHp, inspMaxHp, inspCr);

    if (inspDef) {
        if (!kExpandedArena) {
            TcgCardRenderOptions io{};
            io.foil = inspFoil;
            io.fullArt = inspFA;
            io.overrideAtk = inspAtk;
            io.overrideHp = inspHp;
            io.overrideMaxHp = inspMaxHp;
            const ui::Rect inspRect{L.sidebar.x + (L.sidebar.w - 280) / 2, L.sidebar.y + 42, 280, 400};
            drawTcgCard(canvas, fonts, cat, *inspDef, inspRect, nowSec, io);
            const ui::Rect zTag{L.sidebar.x + L.sidebar.w - 114, L.sidebar.y + 11, 96, 22};
            canvas.fillRect(zTag, ui::rgba(15, 23, 42, 230), 7);
            canvas.strokeRect(zTag, kBorderFocus, 1, 7);
            fonts.bold.draw(canvas, tcgText("[R3] Zoom"), zTag.x + (zTag.w - fonts.bold.measure(tcgText("[R3] Zoom"), 11)) / 2,
                            fonts.bold.centeredY(zTag.y, zTag.h, 11), 11, kBorderFocus);
        }
        int dy = L.sidebar.y + (kExpandedArena ? 64 : 452);
        const auto& ev = elementVisual(inspDef->element);
        const auto& rv = rarityVisual(inspDef->rarity);
        fonts.semibold.drawTruncated(canvas, std::string(ev.name) + " • " + rv.name + " • " + cardKindLabel(inspDef->kind),
                                     L.sidebar.x + 20, dy, 14, L.sidebar.w - 40, rv.border);
        dy += 22;
        if (!inspDef->isBasicEnergy()) {
            std::string costLine = tcgText("Custo: ") + std::to_string(inspDef->cost);
            if (inspDef->elementCost > 0 && inspDef->anyCost > 0) {
                costLine += " (" + std::to_string(inspDef->elementCost) + " " + ev.name + " + " +
                            std::to_string(inspDef->anyCost) + tcgText(" Qualquer)");
            } else if (inspDef->elementCost > 0) {
                costLine += " (" + std::to_string(inspDef->elementCost) + " " + ev.name + ")";
            }
            fonts.semibold.drawTruncated(canvas, costLine, L.sidebar.x + 20, dy, 15, L.sidebar.w - 40, kGold);
            dy += 24;
        }
        if (inspCr) {
            fonts.semibold.draw(canvas, tcgText("Energias ligadas: ") + std::to_string(inspCr->attachedEnergies.size()) +
                                        tcgText("  •  Equip.: ") + std::to_string(inspCr->equipments.size()) + "/2",
                                L.sidebar.x + 20, dy, 14, kEmerald);
            dy += 22;
            for (const auto& eq : inspCr->equipments) {
                if (const TcgCardDef* ed = cat.findCard(eq.cardId)) {
                    fonts.regular.drawTruncated(canvas, "• " + ed->name, L.sidebar.x + 24, dy, 13, L.sidebar.w - 48, kTextSec);
                    dy += 18;
                }
            }
            const TcgFieldCreature* ownFocusedCr =
                (duelBoardSlot_ >= 0 && duelBoardSlot_ < 4 && hum.creatures[static_cast<size_t>(duelBoardSlot_)].has_value())
                    ? &(*hum.creatures[static_cast<size_t>(duelBoardSlot_)])
                    : nullptr;
            if (!kExpandedArena && duelMode_ == DuelInputMode::BrowseBoard && inspCr == ownFocusedCr &&
                engine_.canActivateCreatureAbility(0, duelBoardSlot_)) {
                const int abCost = (inspDef->effectId == TcgEffectId::OnEnterFreezeAndDrawAbility)
                                       ? std::max(1, inspDef->effectParam2)
                                       : std::max(1, inspDef->effectParam);
                drawButton(canvas, fonts, duelAbilityBtnRect(L),
                           tcgText("[△] Ativar Habilidade (") + std::to_string(abCost) + tcgText(" Energia Livre)"),
                           true, kBorderFocus, false, 14);
            }
        } else {
            const char* ruleTip = tcgText("Paga custo usando a Reserva Livre.");
            if (inspDef->kind == TcgCardKind::Energy) {
                ruleTip = tcgText("1 Energia/turno: ligue em Criatura ou envie à Reserva Livre.");
            } else if (inspDef->kind == TcgCardKind::Creature) {
                ruleTip = (inspDef->cost == 0)
                              ? tcgText("Criatura Base (0): invoque grátis; requer 1+ Energia para atacar.")
                              : tcgText("Invoque pagando da Reserva Livre; requer 1+ Energia p/ atacar.");
            } else if (inspDef->kind == TcgCardKind::Equipment) {
                ruleTip = tcgText("Máx. 2 equipamentos por criatura (1 Arma + 1 Armadura).");
            } else if (inspDef->kind == TcgCardKind::Trap) {
                ruleTip = tcgText("Fica virada p/ baixo e pergunta se deseja ativar no gatilho.");
            } else if (inspDef->kind == TcgCardKind::Field) {
                ruleTip = tcgText("Ativa um bônus contínuo no slot de Campo do seu lado.");
            }
            auto tipLines = fonts.regular.wrap(ruleTip, 13, L.sidebar.w - 40, 3);
            for (const auto& tl : tipLines) {
                if (dy + 17 >= L.sidebar.y + 616) break;
                fonts.regular.draw(canvas, tl, L.sidebar.x + 20, dy, 13, kTextSec);
                dy += 18;
            }
        }
    }

    // Live Battle Log at bottom of sidebar
    const int logTop = L.sidebar.y + (kExpandedArena ? 320 : 620);
    canvas.fillRect({L.sidebar.x + 16, logTop, L.sidebar.w - 32, 1}, ui::rgba(255, 255, 255, 26));
    fonts.bold.draw(canvas, tcgText("HISTÓRICO DO DUELO"), L.sidebar.x + 20, logTop + 12, 14, kTextDim);

    const auto& logs = engine_.log();
    int ly = logTop + 40;
    const int startLog = std::max(0, static_cast<int>(logs.size()) - 8);
    for (int i = startLog; i < static_cast<int>(logs.size()) && ly < L.sidebar.y + L.sidebar.h - 28; ++i) {
        const auto& ev = logs[static_cast<size_t>(i)];
        const ui::Color col = ev.important ? (ev.actorPlayer == 0 ? kGold : ui::rgba(252, 165, 165)) : kTextSec;
        auto wrapped = fonts.regular.wrap(ev.message, 13, L.sidebar.w - 40, 2);
        for (const auto& line : wrapped) {
            fonts.regular.draw(canvas, line, L.sidebar.x + 20, ly, 13, col);
            ly += 17;
        }
        ly += 4;
    }
}

void TcgUi::renderCardZoomOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const TcgCardDef* def = nullptr;
    bool foil = false, fa = false;
    int atk = -1, hp = -1, maxHp = -1;
    std::vector<std::pair<bool, bool>> albumVars;
    if (!resolveZoomCard(def, foil, fa, atk, hp, maxHp, &albumVars) || !def) {
        return;
    }

    const auto& cat = TcgCatalog::shared();
    const auto& ev = elementVisual(def->element);
    const auto& rv = rarityVisual(def->rarity);

    // Stage 2: 100% Uncut Fullscreen Artwork Showcase (with blurred elemental ambient backdrop!)
    if (zoomMode_ == CardZoomMode::FullScreenArt) {
        drawTcgCardArtworkShowcase(canvas, fonts, cat, *def, fa, foil,
                                   {0, 0, canvas.width(), canvas.height()}, nowSec);

        // Ultra-discreet exit hint pill tucked into bottom-right corner (never touches artwork!)
        const char* exitHint = tcgText("[R3 / X / O] Sair   •   [△] Carta");
        const int hw = fonts.semibold.measure(exitHint, 13) + 26;
        const ui::Rect pill{kW - 22 - hw, kH - 42, hw, 28};
        canvas.fillRect(pill, ui::rgba(6, 10, 22, 168), 14);
        canvas.strokeRect(pill, ui::rgba(255, 255, 255, 55), 1, 14);
        fonts.semibold.draw(canvas, exitHint, pill.x + 13, fonts.semibold.centeredY(pill.y, pill.h, 13),
                            13, ui::rgba(226, 232, 240, 225));
        return;
    }

    // Stage 1: 80% Screen-Height Full Card Zoom!
    canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 228));

    const int zh = (kH * 80) / 100; // 864 px on 1080p (exact 80% of screen height!)
    const int zw = (zh * 280) / 400; // 605 px preserving exact 7:10 card aspect
    const ui::Rect cardR{(kW - zw) / 2, (kH - 52 - zh) / 2 + 8, zw, zh};

    // Feathered multi-step ambient elemental & rarity aura behind the zoomed card (no hard disc edge)
    const ui::Color aura = def->isBasicEnergy() ? ev.color : (fa ? kGold : rv.border);
    const float acx = static_cast<float>(cardR.x + cardR.w / 2);
    const float acy = static_cast<float>(cardR.y + cardR.h / 2);
    for (int step = 0; step < 6; ++step) {
        const float r = static_cast<float>(zh) * (0.62f - static_cast<float>(step) * 0.06f);
        canvas.fillCircle(acx, acy, r, ui::withAlpha((step % 2 == 0) ? aura : ev.color, 7));
    }

    // Optional owned-variant switcher pills at top when inspecting in Album with >1 owned variant
    if (screen_ == TcgScreen::Album && albumVars.size() > 1) {
        const int pillW = 128, gap = 10;
        const int totW = static_cast<int>(albumVars.size()) * pillW + (static_cast<int>(albumVars.size()) - 1) * gap;
        const int sx = (kW - totW) / 2;
        const int selVi = std::clamp(zoomVariantIdx_, 0, static_cast<int>(albumVars.size()) - 1);
        for (size_t i = 0; i < albumVars.size(); ++i) {
            const bool vFoil = albumVars[i].first;
            const bool vFA = albumVars[i].second;
            const char* lbl = vFA ? "Full-Art" : (vFoil ? tcgText("* Foil") : tcgText("Padrão"));
            const ui::Color col = vFA ? kGold : (vFoil ? kBorderFocus : kEmerald);
            drawButton(canvas, fonts, {sx + static_cast<int>(i) * (pillW + gap), 16, pillW, 34},
                       lbl, static_cast<int>(i) == selVi, col, false, 13);
        }
    }

    TcgCardRenderOptions zOpt{};
    zOpt.foil = foil;
    zOpt.fullArt = fa;
    zOpt.focused = true;
    zOpt.overrideAtk = atk;
    zOpt.overrideHp = hp;
    zOpt.overrideMaxHp = maxHp;
    drawTcgCard(canvas, fonts, cat, *def, cardR, nowSec, zOpt);



    if (kExpandedArena && screen_ == TcgScreen::DuelArena) {
        drawButton(canvas, fonts, {kW / 2 - 110, kH - 56, 220, 42},
                   tcgText("[○] Fechar"), true, kGold, false, 16);
        return;
    }

    // Sleek bottom controls bar + clickable buttons
    canvas.fillRect({0, kH - 66, kW, 66}, ui::rgba(6, 10, 22, 232));
    canvas.fillRect({0, kH - 66, kW, 1}, ui::rgba(255, 255, 255, 32));

    drawButton(canvas, fonts, {kW / 2 - 270, kH - 56, 286, 42},
               tcgText("[R3 / X] Arte em Tela Cheia"), true, kGold, false, 15);
    drawButton(canvas, fonts, {kW / 2 + 30, kH - 56, 220, 42},
               tcgText("[O / Esc] Fechar Zoom"), false, kBorderFocus, false, 15);

    const char* navHint = (screen_ == TcgScreen::Album && albumVars.size() > 1)
                              ? tcgText("[Setas] Outra Carta  •  [L1/R1] Variante")
                              : tcgText("[Setas / Roda] Outra Carta");
    fonts.semibold.draw(canvas, navHint, 34, kH - 42, 14, kTextSec);
}

void TcgUi::renderNoticeBanner(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    if (noticeText_.empty() || noticeTimer_ <= 0.0f) return;
    if (zoomMode_ == CardZoomMode::Off && screen_ == TcgScreen::DuelArena &&
        (duelPaused_ || engine_.isGameOver() || engine_.hasPendingTrapPrompt() ||
         duelMode_ == DuelInputMode::EnergyChoice)) {
        return;
    }
    const int px = 15;
    const int w = std::min(820, fonts.bold.measure(noticeText_, px) + 40);
    ui::Rect pill{kW - 24 - w, kH - 46, w, 38};
#if defined(__linux__) && !defined(__ANDROID__)
    if (screen_ == TcgScreen::BoosterShop && (boosterPhase_ == BoosterPhase::Idle || boosterPhase_ == BoosterPhase::PackShake))
        pill.y = BoosterLayout{}.buyBtn.y - pill.h - 10;
#endif
    canvas.fillRect(pill, ui::rgba(22, 30, 52, 248), 19);
    canvas.strokeRect(pill, kGoldBorder, 2, 19);
    fonts.bold.drawTruncated(canvas, noticeText_, pill.x + 20,
                             fonts.bold.centeredY(pill.y, pill.h, px), px, pill.w - 40, kGold);
}

} // namespace xc::loft::tcg
