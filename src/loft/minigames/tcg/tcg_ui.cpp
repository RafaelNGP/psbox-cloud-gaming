// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/loft_text.h"
#include "loft/minigames/tcg/tcg_text.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "loft/minigames/tcg/tcg_ui.h"
#include "loft/minigames/tcg/tcg_room.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <utility>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#include "loft/minigames/tcg/tcg_card_renderer.h"
#include "loft/loft_renderer.h"
#include "ui/image_cache.h"
#include "ui/app_ui_internal.h"
#include "ui/strings.h"
#include "util/fs.h"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace xc::loft::tcg {
namespace {

bool enableCollectionPreview(const TcgCatalog& catalog, TcgProfile& profile) {
    const char* preview = std::getenv("PSBOX_TCG_PREVIEW_ALL");
    if (!preview || preview[0] != '1') return false;

    catalog.ensureStarterDeckGranted(profile);
    for (const auto& card : catalog.cards()) {
        catalog.addCardToCollection(profile, {card.id, false, false}, 1);
        catalog.addCardToCollection(profile, {card.id, true, false}, 1);
        if (card.hasFullArt && !card.isBasicEnergy()) {
            catalog.addCardToCollection(profile, {card.id, false, true}, 1);
        }
    }
    return true;
}

constexpr int kW = 1920;
constexpr int kH = 1080;
constexpr int kLobbyCarouselSlides = 2;
constexpr std::array<int, 4> kSupportPresetCents{500, 1000, 2500, 5000};
constexpr std::array<int, 3> kSupportSteps{500, 1000, 5000};
constexpr ui::Rect kSupportPanel{500, 232, 920, 616};
constexpr ui::Rect supportPresetRect(int i) { return {541 + i * 214, 356, 196, 146}; }
constexpr ui::Rect kSupportMinus{541, 556, 86, 56};
constexpr ui::Rect kSupportPlus{1119, 556, 86, 56};
constexpr ui::Rect kSupportStep{1219, 556, 160, 56};
constexpr ui::Rect kSupportCancel{541, 742, 360, 58};
constexpr ui::Rect kSupportConfirm{959, 742, 420, 58};
constexpr ui::Rect kSupportQrPanel{300, 170, 1320, 740};
constexpr ui::Rect kSupportQrClose{380, 768, 310, 58};
constexpr ui::Rect kSupportConfirmedClose{kW / 2 - 190, 704, 380, 60};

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
                                  : (focused ? ui::withAlpha(accent, 68) : ui::rgba(37, 30, 34, 248));
    const ui::Color bd = disabled ? ui::rgba(60, 72, 92, 120)
                                  : (focused ? accent : ui::rgba(151, 116, 77, 200));
    const ui::Color fg = disabled ? kTextDim : (focused ? kTextPrimary : kTextSec);
    c.fillRect(r, bg, 12);
    c.strokeRect(r, bd, focused && !disabled ? 2 : 1, 12);
    if (!disabled && r.h >= 34 && r.w >= 40)
        c.fillRect({r.x + 16, r.y + r.h - 5, r.w - 32, 1}, ui::withAlpha(bd, 115));
    const std::string prompt = ui::formatPromptText(lbl);
    const int tw = fonts.bold.measure(prompt, px);
    const int tx = r.x + std::max(10, (r.w - tw) / 2);
    fonts.bold.drawTruncated(c, prompt, tx, fonts.bold.centeredY(r.y, r.h, px), px, r.w - 20, fg);
}

std::string formatShortCardNum(const std::string& rawNum) {
    size_t pos = 0;
    while (pos + 1 < rawNum.size() && rawNum[pos] == '0') ++pos;
    return "#" + rawNum.substr(pos);
}

// Recessed TCG Binder Mystery Slot (inspired by Pokémon TCG Pocket / digital binders: empty pocket + #2 + ???)
void drawMysteryAlbumSlot(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect r,
                          const std::string& rawNum, bool focused, bool largeInspector = false,
                          bool fullArtBonus = false) {
    const ui::Color outerBg = focused ? ui::rgba(16, 26, 46, 248) : ui::rgba(9, 14, 26, 245);
    const ui::Color pocketBg = focused ? ui::rgba(12, 20, 36, 250) : ui::rgba(6, 10, 20, 250);
    const ui::Color borderCol = focused ? kGold : (fullArtBonus ? ui::rgba(250, 204, 21, 115) : ui::rgba(51, 65, 88, 175));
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

    const std::string numTxt = fullArtBonus ? ("FA-" + rawNum) : formatShortCardNum(rawNum);
    const int numPx = largeInspector ? (fullArtBonus ? 30 : 38) : (fullArtBonus ? 22 : 28);
    const int qPx = largeInspector ? 26 : 20;
    fonts.bold.draw(c, numTxt,
                    r.x + (r.w - fonts.bold.measure(numTxt, numPx)) / 2,
                    static_cast<int>(cy) - (largeInspector ? 36 : 26),
                    numPx, focused ? kTextPrimary : (fullArtBonus ? kGold : ui::rgba(148, 163, 184)));

    const char* qTxt = "???";
    fonts.bold.draw(c, qTxt,
                    r.x + (r.w - fonts.bold.measure(qTxt, qPx)) / 2,
                    static_cast<int>(cy) + (largeInspector ? 16 : 10),
                    qPx, focused ? kGold : ui::rgba(100, 116, 144));
}

// Shared Home Lobby Geometry (Top bar removed — full vertical canvas utilization!)
struct LobbyLayout {
    std::array<float, 3> expansion{1, 0, 0};
    bool compact43 = false;
    ui::Rect unavailCloseBtn{kW / 2 - 140, 648, 280, 54};
    ui::Rect carousel{32, 16, 1856, 420};
    LobbyLayout(std::array<float, 3> exp, bool c43 = false) : expansion(exp), compact43(c43) {
        if (compact43) {
            carousel = {264, 16, 1392, 420};
        }
    }
    ui::Rect actionCardRect(int i) const {
        if (compact43) {
            if (i == 6) return {1350, 1020, 306, 48};
            if (i == 7) return {1024, 1020, 310, 48};
            if (i >= 3) return {264 + (i - 3) * 470, 835, 452, 175};
            int x = 264;
            for (int j = 0; j < i; ++j)
                x += 340 + static_cast<int>(std::round(340 * expansion[j])) + 16;
            const int extra = static_cast<int>(std::round(54 * expansion[i]));
            return {x, 475 - extra / 2, 340 + static_cast<int>(std::round(340 * expansion[i])), 318 + extra};
        }
        if (i == 6) return {1580, 1020, 308, 48};
        if (i == 7) return {1248, 1020, 316, 48};
        if (i >= 3) return {32 + (i - 3) * 624, 835, 608, 175};
        int x = 32;
        for (int j = 0; j < i; ++j)
            x += 456 + static_cast<int>(std::round(456 * expansion[j])) + 16;
        const int extra = static_cast<int>(std::round(54 * expansion[i]));
        return {x, 475 - extra / 2, 456 + static_cast<int>(std::round(456 * expansion[i])), 318 + extra};
    }
    ui::Rect aiTierPill() const {
        const auto r = actionCardRect(0);
        return {r.x + 22, r.y + r.h - 50, compact43 ? std::min(300, r.w - 44) : 412, 38};
    }
};

struct AiTierSelectLayout {
    bool compact43 = false;
    ui::Rect backBtn{36, 22, 172, 44};
    ui::Rect practiceBtn{1536, 106, 344, 52};
    ui::Rect infoBanner{44, 108, 1472, 48};

    explicit AiTierSelectLayout(bool c43 = false) : compact43(c43) {
        if (compact43) {
            backBtn = {264, 22, 160, 44};
            infoBanner = {264, 108, 1068, 48};
            practiceBtn = {1346, 106, 310, 52};
        }
    }

    ui::Rect tierCardRect(int tierIdx) const {
        if (compact43) return {264 + tierIdx * 352, 196, 334, 796};
        return {48 + tierIdx * 462, 196, 438, 796};
    }
    ui::Rect tierStartBtn(int tierIdx) const {
        const ui::Rect r = tierCardRect(tierIdx);
        const int bw = compact43 ? 280 : 344;
        return {r.x + (r.w - bw) / 2, r.y + r.h - 110, bw, 54};
    }
};

struct OpponentSelectLayout {
    static constexpr int kCols = 3;
    static constexpr int kVisRows = 2;
    bool compact43 = false;
    int cardW = 396;
    int cardH = 400;
    int gapX = 20;
    int gapY = 24;

    ui::Rect gridArea{40, 162, 1228, 824};
    ui::Rect scrollTrack{1278, 162, 10, 824};
    ui::Rect inspector{1306, 162, 574, 824};
    ui::Rect inspCard{1330, 186, 208, 294};
    ui::Rect zoomTag{1760, 178, 98, 26};
    ui::Rect startBtn{1330, 840, 526, 58};
    ui::Rect randomBtn{1330, 910, 526, 52};
    ui::Rect backBtn{40, 1004, 224, 54};

    explicit OpponentSelectLayout(bool c43 = false) : compact43(c43) {
        if (compact43) {
            cardW = 286;
            cardH = 396;
            gapX = 14;
            gapY = 20;
            gridArea = {264, 162, 886, 824};
            scrollTrack = {1158, 162, 10, 824};
            inspector = {1178, 162, 478, 824};
            inspCard = {1196, 186, 186, 260};
            zoomTag = {1546, 178, 96, 26};
            startBtn = {1198, 840, 438, 58};
            randomBtn = {1198, 910, 438, 52};
            backBtn = {264, 1004, 210, 54};
        }
    }

    ui::Rect tierTab(int idx) const {
        if (compact43) return {264 + idx * 230, 98, 220, 48};
        return {40 + idx * 249, 98, 238, 48};
    }
    ui::Rect cardRect(int visCol, int visRow) const {
        return {gridArea.x + visCol * (cardW + gapX),
                gridArea.y + visRow * (cardH + gapY),
                cardW, cardH};
    }
};

ui::Color aiTierAccentColor(TcgAiTier tier) {
    switch (tier) {
        case TcgAiTier::Apprentice:  return ui::rgba(16, 185, 129);
        case TcgAiTier::Knight:      return ui::rgba(56, 189, 248);
        case TcgAiTier::Archmage:    return ui::rgba(192, 132, 252);
        case TcgAiTier::Grandmaster: return ui::rgba(250, 204, 21);
    }
    return ui::rgba(16, 185, 129);
}

void drawLobbyArt(ui::Canvas& canvas, int index, ui::Rect rect) {
    static constexpr const char* files[] = {"lobby/ai.jpg", "lobby/local.jpg", "lobby/online.jpg",
        "lobby/boosters.jpg", "lobby/deck.jpg", "lobby/album.jpg", "lobby/chronicles.jpg", "duel_ai_arcade.png",
        "lobby/booster_counter.jpg", "arena/result-victory.jpg", "arena/result-defeat.jpg", "arena/energy-frame.jpg", "arena/trap-frame-2.jpg", "arena/trap-frame-3.jpg", "arena/result-frame.png", "lobby/support.jpg", "lobby/collection-s01.png", "lobby/support_bg.jpg", "lobby/booster_counter_43.jpg"};
    struct Slot { bool loaded = false; ui::Image source, scaled; };
    static std::array<Slot, std::size(files)> slots;
    auto& slot = slots[index];
    if (!slot.loaded) {
        std::string bytes;
        if (fs::readFile(platform::assetDir() + "/loft/tcg/" + files[index], bytes))
            ui::decodeImage(bytes, slot.source);
        if (index == 1) {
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

// Shared Booster Shop geometry for rendering and input.
struct BoosterLayout {
    bool compact43 = false;
    ui::Rect packIdle{806, 384, 308, 440};
    ui::Rect buyBtn{1128, 989, 764, 68};
    ui::Rect backBtn{29, 996, 176, 58};
    ui::Rect weeklyPanel{220, 656, 548, 404};
    int weeklyCardW = 156;
    int weeklyCardH = 222;
    int weeklyGap = 18;
    int weeklyStartX = 220 + (548 - (3 * 156 + 2 * 18)) / 2; // 242
    explicit BoosterLayout(bool c43 = false) : compact43(c43) {
        if (compact43) {
            backBtn = {264, 996, 176, 58};
            weeklyPanel = {264, 560, 560, 412};
            weeklyCardW = 160;
            weeklyCardH = 224;
            weeklyGap = 16;
            weeklyStartX = 264 + (560 - (3 * 160 + 2 * 16)) / 2;
            packIdle = {1102, 118, 308, 440};
            buyBtn = {856, 992, 800, 64};
        }
    }
    ui::Rect weeklyCard(int slot) const {
        return {weeklyStartX + slot * (weeklyCardW + weeklyGap), compact43 ? 650 : 746, weeklyCardW, weeklyCardH};
    }
    ui::Rect weeklyBuyBtn(int slot) const {
        return {weeklyStartX + slot * (weeklyCardW + weeklyGap), compact43 ? 884 : 974, weeklyCardW, 38};
    }
    ui::Rect weeklyZoomTag(int slot) const {
        const auto cr = weeklyCard(slot);
        return {cr.x + cr.w - 62, cr.y + cr.h - 24, 56, 20};
    }
    ui::Rect revealAllBtn{kW / 2 - 170, 898, 340, 62};
    ui::Rect buyAgainBtn{kW / 2 - 310, 898, 340, 62};
    ui::Rect backMenuBtn{kW / 2 + 54, 898, 256, 62};
    static ui::Rect heroCardRect() { return {kW / 2 - 170, 196, 340, 488}; }
    static ui::Rect summaryCardRect(int idx, int n, bool c43) {
        if (n <= 5) {
            const int cw = c43 ? 248 : 290;
            const int ch = c43 ? 356 : 416;
            const int gap = c43 ? 20 : 34;
            const int startX = (kW - (n * cw + std::max(0, n - 1) * gap)) / 2;
            return {startX + idx * (cw + gap), 232, cw, ch};
        }
        const int cols = 4;
        const int cw = c43 ? 200 : 216;
        const int ch = c43 ? 286 : 308;
        const int gapX = c43 ? 22 : 28;
        const int gapY = c43 ? 44 : 52;
        const int col = idx % cols;
        const int row = idx / cols;
        const int rowStart = row * cols;
        const int rowCount = std::min(cols, std::max(0, n - rowStart));
        const int startX = (kW - (rowCount * cw + std::max(0, rowCount - 1) * gapX)) / 2;
        return {startX + col * (cw + gapX), 160 + row * (ch + gapY), cw, ch};
    }
    static ui::Rect progressPipRect(int idx, int n) {
        const int pw = 42, ph = 24, gap = 10;
        const int totalW = n * pw + std::max(0, n - 1) * gap;
        return {(kW - totalW) / 2 + idx * (pw + gap), 108, pw, ph};
    }
};

static constexpr const char* kOnlineRoomAlphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

static TcgCardVariantKey parseOnlineCardVariantKey(const std::string& raw) {
    TcgCardVariantKey out{};
    const size_t at = raw.find('@');
    if (at == std::string::npos) {
        out.cardId = raw;
        return out;
    }
    out.cardId = raw.substr(0, at);
    const std::string tag = raw.substr(at + 1);
    if (tag == "fullart") out.fullArt = true;
    else if (tag == "foil") out.foil = true;
    return out;
}

static TcgDeck parseOnlineDeckJson(const json::Value& arr) {
    TcgDeck deck{};
    deck.name = "Online Deck";
    if (!arr.isArray()) return deck;
    deck.cards.reserve(arr.size());
    for (const auto& item : arr.items()) {
        if (item.isString()) {
            deck.cards.push_back(parseOnlineCardVariantKey(item.str()));
        }
    }
    return deck;
}

struct OnlineLobbyLayout {
    bool compact43 = false;
    ui::Rect backBtn{38, 22, 172, 46};
    ui::Rect casualTab{710, 96, 240, 50};
    ui::Rect rankedTab{970, 96, 240, 50};
    ui::Rect presencePill{1350, 22, 532, 54};
    ui::Rect goldPill{1670, 22, 212, 46};

    ui::Rect deckPanel{104, 186, 480, 686};
    ui::Rect deckArtHit{232, 290, 224, 232};
    ui::Rect deckSwapBtn{178, 780, 332, 52};

    ui::Rect centerBanner{730, 166, 460, 588};

    ui::Rect friendPanel{1336, 186, 480, 686};
    ui::Rect peerCard{1378, 334, 396, 200};
    ui::Rect peerChallengeBtn{1642, 372, 116, 38};
    ui::Rect peerAcceptBtn{1394, 478, 364, 40};
    ui::Rect friendRoomBtn{1410, 780, 332, 52};

    ui::Rect queueBtn{700, 906, 520, 86};

    explicit OnlineLobbyLayout(bool c43 = false) : compact43(c43) {
        if (compact43) {
            backBtn = {256, 22, 160, 46};
            presencePill = {1220, 22, 436, 54};
            goldPill = {1444, 22, 212, 46};
            deckPanel = {256, 186, 404, 686};
            deckArtHit = {346, 290, 224, 232};
            deckSwapBtn = {292, 780, 332, 52};
            friendPanel = {1260, 186, 404, 686};
            peerCard = {1302, 334, 320, 200};
            peerChallengeBtn = {1490, 372, 116, 38};
            peerAcceptBtn = {1318, 478, 288, 40};
            friendRoomBtn = {1296, 780, 332, 52};
        }
    }
};

struct OnlineLobbySecondaryLayout {
    ui::Rect modes;
    ui::Rect deckPanel;
    ui::Rect deckSwapBtn;
    ui::Rect friendPanel;
    ui::Rect friendRoomBtn;
    ui::Rect peerCard;
    ui::Rect peerChallengeBtn;
    ui::Rect queueBtn;

    OnlineLobbySecondaryLayout(int width, int height) {
        const int margin = width / 40;
        const int gap = width / 64;
        const int panelWidth = (width - margin * 2 - gap) / 2;
        const int buttonHeight = height / 12;
        modes = {margin, margin, width - margin * 2, height / 9};
        queueBtn = {margin, height - margin - height / 9, modes.w, height / 9};
        const int panelY = modes.y + modes.h + margin;
        const int panelHeight = queueBtn.y - margin - panelY;
        deckPanel = {margin, panelY, panelWidth, panelHeight};
        friendPanel = {margin + panelWidth + gap, panelY, panelWidth, panelHeight};
        deckSwapBtn = {deckPanel.x + margin, panelY + panelHeight - margin - buttonHeight,
                       panelWidth - margin * 2, buttonHeight};
        friendRoomBtn = {friendPanel.x + margin, deckSwapBtn.y, deckSwapBtn.w, deckSwapBtn.h};
        const int peerY = panelY + 132;
        const int peerH = std::max(140, (friendRoomBtn.y - peerY - 128));
        peerCard = {friendRoomBtn.x, peerY, friendRoomBtn.w, peerH};
        peerChallengeBtn = {peerCard.x + gap, peerCard.y + peerCard.h - gap - std::min(buttonHeight, 58),
                            peerCard.w - gap * 2, std::min(buttonHeight, 58)};
    }
};

ui::Rect expandedPrivateRoomRect(const ui::Rect& regular) {
    const int width = regular.w * 3 / 2;
    const int height = regular.h * 3 / 2;
    return {regular.x + (regular.w - width) / 2, regular.y + (regular.h - height) / 2, width, height};
}

inline ui::Rect onlineReadyModalRect() {
    return online::ReadyCheckOverlay::modalRect(1920, 1080);
}

inline ui::Rect onlineReadyBtnRect(int idx) {
    const ui::Rect m = onlineReadyModalRect();
    return {m.x + 48 + (idx == 0 ? 0 : 284), m.y + 258, 260, 58};
}

// Shared Duel Arena Geometry (exact 1920x1080 coordinates shared by render & pointer!)
constexpr bool kExpandedArena = true;

inline ui::Rect onlineTrapModePillRect() {
    return kExpandedArena ? ui::Rect{1324, 465, 212, 38} : ui::Rect{890, 369, 212, 38};
}

const char* deckDisplayName(const std::string& name) {
    constexpr const char* defaults[] = {"Chama da Aurora", "Deck Personalizado 2", "Deck Personalizado 3", "Deck Personalizado 4", "Deck Personalizado 5"};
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
    bool compact43 = false;

    explicit DuelLayout(bool c43 = false) : compact43(c43) {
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
            if (compact43) {
                centerStrip = {264, 454, 1392, 60};
                endTurnBtn = {1320, 462, 336, 44};
                plyBar = {264, 959, 1392, 60};
                oppPvBox = {264, 24, 364, 50};
                plyPvBox = {264, 958, 364, 50};
                oppHandArea = {960, 23, 420, 78};
                for (int side = 0; side < 2; ++side) {
                    const int centerY = side == 0 ? 757 : 281;
                    constexpr int mainWidth = 202, mainHeight = 286;
                    const int mainY = centerY - mainHeight / 2;
                    (side == 0 ? plyGrave : oppGrave) = {1370, centerY - 81, 114, 162};
                    (side == 0 ? plyField : oppField) = {378, centerY - 74, 104, 148};
                    (side == 0 ? plyDeck : oppDeck) = {1498, centerY - 112, 158, 224};
                    auto& creatures = side == 0 ? plyCreatures : oppCreatures;
                    auto& traps = side == 0 ? plyTraps : oppTraps;
                    for (int i = 0; i < 4; ++i) creatures[i] = {498 + i * 218, mainY, mainWidth, mainHeight};
                    for (int i = 0; i < 3; ++i) traps[i] = {264, centerY - 146 + i * 100, 104, 92};
                }
            } else {
                centerStrip = {28, 454, 1864, 60};
                endTurnBtn = {1548, 462, 336, 44};
                plyBar = {28, 959, 1864, 60};
                oppPvBox = {48, 24, 392, 50};
                plyPvBox = {48, 958, 392, 50};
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
    }
};

ui::Rect duelHandCardRect(const DuelLayout& L, int count, int idx, bool focused, bool tucked = false) {
    const int cw = tucked ? 172 : (focused ? 206 : 192);
    const int ch = tucked ? 242 : (focused ? 290 : 270);
    const int spanW = 1420;
    const int centerX = L.playmat.x + L.playmat.w / 2;
    if (count <= 0) return {centerX - cw / 2, 794, cw, ch};

    const int baseCw = tucked ? 172 : 192;
    const int step = (count <= 1) ? 0 : std::min(baseCw + 12, std::max(92, (spanW - baseCw) / (count - 1)));
    const int totalW = baseCw + step * (count - 1);
    const int x0 = centerX - totalW / 2;

    // Gentle hand arc across cards (edges curve slightly lower)
    const float mid = 0.5f * static_cast<float>(count - 1);
    const float dist = std::abs(static_cast<float>(idx) - mid);
    const int arcDrop = tucked ? 0 : static_cast<int>(std::lround(dist * dist * 1.2f));

    int cx = x0 + idx * step + (baseCw - cw) / 2;
    int cy = tucked ? (884 + arcDrop) : (focused ? 768 : std::min(798, 790 + arcDrop));
    if (kExpandedArena) cy = tucked ? kH : (focused ? 748 : 776 + std::min(12, arcDrop));
    return {cx, cy, cw, ch};
}

// Reusable Option B: Sculpted 8-Segment Chamfered Antique-Gold PV Bar (500 PV per segment)
void drawSegmentedPvBar(ui::Canvas& canvas,
                        const ui::Fonts& fonts,
                        ui::Rect bar,
                        int hp,
                        int maxBaseHp,
                        bool isEnemy,
                        bool targeted,
                        float nowSec) {
    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 6.0f);
    const ui::Color goldOuter = targeted ? ui::rgba(254, 240, 138, 255) : ui::rgba(218, 178, 94, 248);
    const ui::Color goldInner = targeted ? ui::rgba(250, 204, 21, 245) : ui::rgba(148, 114, 52, 230);
    const ui::Color segTop = isEnemy ? ui::rgba(239, 68, 68, 255) : ui::rgba(52, 211, 153, 255);
    const ui::Color segBot = isEnemy ? ui::rgba(153, 27, 27, 255) : ui::rgba(5, 150, 105, 255);
    const ui::Color segGlow = isEnemy ? ui::rgba(252, 165, 165, 220) : ui::rgba(167, 243, 208, 220);

    // Subtle drop shadow & target pulse halo
    if (targeted) {
        const uint8_t haloA = static_cast<uint8_t>(55 + static_cast<int>(pulse * 70.0f));
        canvas.fillRect({bar.x - 6, bar.y - 6, bar.w + 12, bar.h + 12}, ui::rgba(250, 204, 21, haloA), 12);
    }
    canvas.fillRect({bar.x + 2, bar.y + 4, bar.w, bar.h}, ui::rgba(0, 0, 0, 155), 9);

    // Sculpted chamfered antique-gold metallic outer plaque
    canvas.fillRect(bar, ui::rgba(16, 22, 38, 246), 8);
    canvas.strokeRect(bar, goldOuter, targeted ? 3 : 2, 8);
    canvas.strokeRect({bar.x + 3, bar.y + 3, bar.w - 6, bar.h - 6}, goldInner, 1, 6);

    // Decorative left/right corner filigree diamonds
    const float midY = static_cast<float>(bar.y) + static_cast<float>(bar.h) * 0.5f;
    canvas.fillCircle(static_cast<float>(bar.x + 6), midY, 3.0f, goldOuter);
    canvas.fillCircle(static_cast<float>(bar.x + bar.w - 6), midY, 3.0f, goldOuter);

    // Right-side sculpted PV numeric readout capsule (leaves clean space for 8 segments on the left)
    const bool hasOverheal = (hp > maxBaseHp);
    const std::string pvText = std::to_string(std::max(0, hp)) + tcgText(" PV");
    const int pvBadgeW = 112;
    constexpr int pvFontSize = 24;
    const ui::Rect pvBadge{bar.x + bar.w - pvBadgeW - 10, bar.y + 6, pvBadgeW, bar.h - 12};
    canvas.fillRect(pvBadge, hasOverheal ? ui::rgba(36, 26, 8, 240) : ui::rgba(10, 14, 26, 235), 5);
    canvas.strokeRect(pvBadge, hasOverheal ? ui::rgba(250, 204, 21, 240) : ui::withAlpha(goldOuter, 175), hasOverheal ? 2 : 1, 5);
    const int tw = fonts.bold.measure(pvText, pvFontSize);
    drawOutlinedText(canvas, fonts.bold, pvText,
                     pvBadge.x + (pvBadge.w - tw) / 2,
                     fonts.bold.centeredY(pvBadge.y, pvBadge.h, pvFontSize), pvFontSize,
                     (targeted || hasOverheal) ? ui::rgba(254, 240, 138) : kTextPrimary, ui::rgba(10, 12, 18), 1);

    // 8 Discrete Glowing Segments inside dark recessed channel (500 PV each)
    constexpr int kSegments = 8;
    const int chanX = bar.x + 14;
    const int chanY = bar.y + 9;
    const int chanW = pvBadge.x - chanX - 10;
    const int chanH = bar.h - 18;
    canvas.fillRect({chanX - 2, chanY - 2, chanW + 4, chanH + 4}, ui::rgba(7, 10, 18, 240), 5);
    canvas.strokeRect({chanX - 2, chanY - 2, chanW + 4, chanH + 4}, ui::rgba(90, 74, 44, 175), 1, 5);

    const int gap = 4;
    const int segW = std::max(8, (chanW - gap * (kSegments - 1)) / kSegments);
    const float denom = static_cast<float>(std::max(1, maxBaseHp));
    const float exactFilled = std::clamp(static_cast<float>(hp) / denom, 0.0f, 1.0f) * static_cast<float>(kSegments);
    // Intentional Overheal above startingPlayerHp (up to +2000 PV) renders as a radiant gold overlay bar
    const float overhealFilled = hasOverheal
                                     ? std::clamp(static_cast<float>(hp - maxBaseHp) / 2000.0f, 0.0f, 1.0f) * static_cast<float>(kSegments)
                                     : 0.0f;

    for (int i = 0; i < kSegments; ++i) {
        const ui::Rect sr{chanX + i * (segW + gap), chanY, segW, chanH};
        canvas.fillRect(sr, ui::rgba(24, 30, 44, 220), 3);
        const float frac = std::clamp(exactFilled - static_cast<float>(i), 0.0f, 1.0f);
        if (frac > 0.01f) {
            const int fw = std::max(3, static_cast<int>(std::lround(static_cast<float>(sr.w) * frac)));
            const ui::Rect fr{sr.x, sr.y, fw, sr.h};
            canvas.gradientV(fr, segTop, segBot);
            // Crisp specular top highlight inside segment
            canvas.fillRect({fr.x + 1, fr.y + 1, std::max(1, fr.w - 2), 4}, ui::withAlpha(segGlow, 145), 1);
            canvas.strokeRect(fr, ui::withAlpha(segGlow, 175), 1, 2);
            const float oFrac = std::clamp(overhealFilled - static_cast<float>(i), 0.0f, 1.0f);
            if (oFrac > 0.01f) {
                const int ow = std::max(3, static_cast<int>(std::lround(static_cast<float>(sr.w) * oFrac)));
                const ui::Rect orr{sr.x, sr.y, ow, std::max(6, sr.h / 2)};
                canvas.gradientV(orr, ui::rgba(254, 240, 138, 245), ui::rgba(217, 119, 6, 235));
                canvas.strokeRect(orr, ui::rgba(255, 251, 235, 210), 1, 2);
            }
        } else {
            canvas.strokeRect(sr, ui::rgba(56, 68, 92, 130), 1, 2);
        }
    }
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

namespace {
struct TcgMiscArtCache {
    bool tavernLoaded = false;
    ui::Image tavernTable;
    ui::Image tavernEdge;
    ui::Image lobbyBgResized;
    ui::Image scaledBanner;
    ui::Image casualCrest;
};

TcgMiscArtCache& tcgMiscArtCache() {
    static TcgMiscArtCache s;
    return s;
}
} // namespace

bool drawTavernTable(ui::Canvas& mat, const std::array<std::string, 2>& fields) {
    auto& misc = tcgMiscArtCache();
    if (!misc.tavernLoaded) {
        misc.tavernLoaded = true;
        std::string bytes;
        if (fs::readFile(platform::assetDir() + "/loft/tcg/arena/tavern-aligned.jpg", bytes))
            ui::decodeImage(bytes, misc.tavernTable);
        bytes.clear();
        if (fs::readFile(platform::assetDir() + "/loft/tcg/arena/table-edge.jpg", bytes))
            ui::decodeImage(bytes, misc.tavernEdge);
    }
    const auto& table = misc.tavernTable;
    const auto& edge = misc.tavernEdge;
    if (table.w != mat.width() || table.h + edge.h != mat.height()) return false;
    mat.drawImage(edge, 0, table.h);
    mat.drawImage(table, 0, 0);
    // Cover the stitching up to the cloth edges, in player order (human first).
    constexpr ui::Rect cloth[] = {{30, 521, 1860, 504}, {30, 25, 1860, 445}};
    for (size_t side = 0; side < fields.size(); ++side) {
        if (fields[side].empty()) continue;
        std::string bytes;
        ui::Image illustration;
        const auto path = TcgCatalog::shared().resolveFieldBgPath(fields[side]);
        if (fs::readFile(path, bytes) && ui::decodeImage(bytes, illustration) &&
            illustration.w > 0 && illustration.h > 0) {
            const auto r = cloth[side];
            mat.drawImage(ui::coverResize(illustration, r.w, r.h), r.x, r.y, 228, 0);
            // Balanced darkening veil so cards, stats, and glowing energy icons remain sharp
            mat.fillRect(r, ui::rgba(14, 16, 24, 58));
            // Feathered HUD contrast strip where PV bar, energy reserve, and player name sit
            if (side == 1) {
                mat.gradientV({r.x, r.y, r.w, 78}, ui::rgba(10, 12, 20, 120), ui::rgba(10, 12, 20, 0));
            } else {
                mat.gradientV({r.x, r.y + r.h - 86, r.w, 86}, ui::rgba(10, 12, 20, 0), ui::rgba(10, 12, 20, 124));
            }
            // Subtle warm stitched inner frame anchoring the field art inside the wooden table
            mat.strokeRect({r.x + 1, r.y + 1, r.w - 2, r.h - 2}, ui::rgba(232, 205, 148, 76), 2, 0);
            mat.strokeRect(r, ui::rgba(18, 12, 9, 138), 1, 0);
        }
    }
    mat.fillRect({0, 0, mat.width(), mat.height()}, ui::rgba(24, 17, 13, 44));
    return true;
}

struct PlaymatCache {
    std::mutex mutex;
    std::shared_ptr<const ui::Image> mat;
    std::array<std::string, 2> fields;
    bool compact43 = false;
};

PlaymatCache& playmatCache() {
    static PlaymatCache s;
    return s;
}

std::shared_ptr<const ui::Image> getCachedStylizedPlaymat(const DuelLayout& L,
                                                       const std::array<std::string, 2>& fields) {
    auto& pc = playmatCache();
    std::lock_guard<std::mutex> lock(pc.mutex);
    if (pc.mat && pc.fields == fields && pc.compact43 == L.compact43 && pc.mat->w == L.playmat.w && pc.mat->h == L.playmat.h) {
        return pc.mat;
    }
    pc.compact43 = L.compact43;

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

        // Dynamic high-resolution field backgrounds in non-tavern fallback mode
        const int fallbackDivY = (L.centerStrip.y - L.playmat.y) + L.centerStrip.h / 2;
        const std::array<ui::Rect, 2> fallbackHalves = {{
            {8, fallbackDivY, std::max(1, W - 16), std::max(1, H - fallbackDivY - 8)},
            {8, 8, std::max(1, W - 16), std::max(1, fallbackDivY - 8)},
        }};
        for (size_t side = 0; side < fields.size(); ++side) {
            if (fields[side].empty()) continue;
            std::string bytes;
            ui::Image illustration;
            const auto path = TcgCatalog::shared().resolveFieldBgPath(fields[side]);
            if (fs::readFile(path, bytes) && ui::decodeImage(bytes, illustration) &&
                illustration.w > 0 && illustration.h > 0) {
                const auto r = fallbackHalves[side];
                pm.drawImage(ui::coverResize(illustration, r.w, r.h), r.x, r.y, 170, 12);
                pm.fillRect(r, ui::rgba(10, 14, 26, 78), 12);
            }
        }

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
    auto bakeZone = [&](ui::Rect screenR, ui::Color accent, ui::Color fill, bool isCreaturePad, bool hasActiveField) {
        const ui::Rect r{screenR.x - L.playmat.x, screenR.y - L.playmat.y, screenR.w, screenR.h};
        pm.fillRect({r.x + 2, r.y + 4, r.w, r.h}, ui::rgba(0, 0, 0, 80), 12);
        const ui::Color tavernPad = hasActiveField ? ui::rgba(20, 18, 24, 132) : ui::rgba(31, 25, 25, 110);
        pm.fillRect(r, tavern ? tavernPad : fill, 12);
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
    const bool plyFieldActive = !fields[0].empty();
    const bool oppFieldActive = !fields[1].empty();

    bakeZone(L.oppField, fieldCol, ui::rgba(14, 24, 46, 195), false, oppFieldActive);
    bakeZone(L.plyField, fieldCol, ui::rgba(14, 24, 46, 195), false, plyFieldActive);
    bakeZone(L.oppGrave, cryptCol, ui::rgba(18, 16, 36, 200), false, oppFieldActive);
    bakeZone(L.plyGrave, cryptCol, ui::rgba(18, 16, 36, 200), false, plyFieldActive);
    bakeZone(L.oppDeck, kGold, ui::rgba(20, 22, 40, 200), false, oppFieldActive);
    bakeZone(L.plyDeck, kGold, ui::rgba(20, 22, 40, 200), false, plyFieldActive);

    for (int i = 0; i < 4; ++i) {
        bakeZone(L.oppCreatures[static_cast<size_t>(i)], oppCol, ui::rgba(20, 20, 40, 175), true, oppFieldActive);
        bakeZone(L.plyCreatures[static_cast<size_t>(i)], plyCol, ui::rgba(12, 26, 42, 175), true, plyFieldActive);
    }
    for (int i = 0; i < 3; ++i) {
        bakeZone(L.oppTraps[static_cast<size_t>(i)], cryptCol, ui::rgba(16, 20, 38, 170), false, oppFieldActive);
        bakeZone(L.plyTraps[static_cast<size_t>(i)], plyCol, ui::rgba(12, 24, 40, 170), false, plyFieldActive);
    }

    auto img = std::make_shared<ui::Image>();
    img->w = W;
    img->h = H;
    img->opaque = true;
    img->px.assign(pm.data(), pm.data() + static_cast<size_t>(W) * H);
    pc.fields = fields;
    pc.mat = img;
    return pc.mat;
}


// Unified Strategist Desk Geometry (v11 — 2x3 element tabs aligning Collection & Deck grids at y=294, K/D/T stats, L3 keyword hints!)
struct AlbumLayout {
    static constexpr int kCols = 5;       // 5x3 visible + 4th-row peek + vertical scroll
    static constexpr int kVisRows = 3;
    static constexpr int kColCols = 3;    // 3x3 visible + 4th-row peek — EXACT SAME 144x202 card size as Deck!
    static constexpr int kColVisRows = 3;
    bool compact43 = false;

    // Slim Top Sculpted Wood Header Bar (y=0..58 gold trim; buttons centered cleanly at y=8..48!)
    ui::Rect backBtn{32, 8, 148, 40};
    ui::Rect goldPill{1596, 8, 292, 40};

    // Unified Playmat Left Division (EXACT vertical centering inside stitched teal mat y=102..1050: 55px top = 55px bottom!)
    ui::Rect inspPanel{50, 112, 348, 922};
    ui::Rect inspCardRect{52, 209, 344, 482};   // Vertically centered 5:7 card with 18px margin from stitched edge!
    ui::Rect kwLinkRect{334, 469, 56, 56};      // Hit rect over circular Keyword token at bottom-right of artwork/type bar!
    ui::Rect statsBoxRect{52, 747, 344, 94};    // Card Performance (Abates / Mortes / Empates / Vitórias)
    ui::Rect inspAddRemRect{52, 865, 344, 54};  // Unified sculpted split button: Left=Adicionar (green), Right=Remover (red)!
    ui::Rect inspBtnAdd{52, 865, 172, 54};      // Left half hit rect
    ui::Rect inspBtnRem{224, 865, 172, 54};     // Right half hit rect
    ui::Rect inspBtnZoom{52, 941, 344, 54};

    // Unified Playmat Center Division (x=416..1238, y=110..1038)
    ui::Rect deckHeaderRect{416, 110, 822, 126};
    ui::Rect editDeckBtn{432, 155, 36, 36};     // Vertically centered inside deckHeaderRect (y=110..236)!
    // 4 Action Buttons in exact requested order: 0=Deck Ativo, 1=Ordem, 2=Auto-Completar, 3=Limpar Deck
    ui::Rect deckSwitchBtn{416, 250, 264, 44};
    ui::Rect sortDeckBtn{688, 250, 186, 44};
    ui::Rect autoCompleteBtn{882, 250, 182, 44};
    ui::Rect clearDeckBtn{1072, 250, 166, 44};
    ui::Rect gridArea{416, 308, 800, 730};
    int cellW = 152;
    int cellH = 213;
    int colGap = 10;
    int rowGap = 14;

    // Right Clean Mitered Walnut & Felt Collection Tray (snug 8px next to Teal Mat! Felt x=1312..1870, y=116..1034!)
    ui::Rect rightDock{1312, 116, 558, 918};
    ui::Rect collectionArea{1320, 252, 534, 774};
    int colCellW = 168;
    int colCellH = 235;
    int colCellGapX = 15;
    int colCellGapY = 14;

    explicit AlbumLayout(bool c43 = false) : compact43(c43) {
        if (compact43) {
            // In DS dual-screen mode, the bottom screen IS the full real-time inspector,
            // so the top screen dedicates 100% of [264..1656] to full-size Deck + Collection grids!
            backBtn = {264, 8, 140, 40};
            goldPill = {1384, 8, 272, 40};
            inspPanel = {0, 0, 0, 0};
            inspCardRect = {0, 0, 0, 0};
            kwLinkRect = {0, 0, 0, 0};
            statsBoxRect = {0, 0, 0, 0};
            inspAddRemRect = {0, 0, 0, 0};
            inspBtnAdd = {0, 0, 0, 0};
            inspBtnRem = {0, 0, 0, 0};
            inspBtnZoom = {0, 0, 0, 0};
            deckHeaderRect = {264, 72, 810, 120};
            editDeckBtn = {278, 114, 36, 36};
            deckSwitchBtn = {264, 204, 260, 44};
            sortDeckBtn = {532, 204, 178, 44};
            autoCompleteBtn = {718, 204, 182, 44};
            clearDeckBtn = {908, 204, 166, 44};
            gridArea = {264, 262, 810, 780};
            cellW = 152;
            cellH = 213;
            colGap = 10;
            rowGap = 14;
            rightDock = {1094, 72, 562, 970};
            collectionArea = {1104, 208, 540, 826};
            colCellW = 170;
            colCellH = 238;
            colCellGapX = 14;
            colCellGapY = 14;
            elemRibbonRect = {1104, 80, 542, 56};
            kindRibbonRect = {1104, 142, 542, 52};
        }
    }

    ui::Rect deckActionRect(int idx) const {
        if (idx == 0) return deckSwitchBtn;
        if (idx == 1) return sortDeckBtn;
        if (idx == 2) return autoCompleteBtn;
        if (idx == 3) return clearDeckBtn;
        return editDeckBtn;
    }
    ui::Rect cellRect(int visRow, int col) const {
        return {gridArea.x + col * (cellW + colGap), gridArea.y + visRow * (cellH + rowGap), cellW, cellH};
    }
    ui::Rect colCellRect(int visRow, int col) const {
        return {collectionArea.x + col * (colCellW + colCellGapX), collectionArea.y + visRow * (colCellH + colCellGapY), colCellW, colCellH};
    }
    // Stacked Dual 5-Segment Toggle Ribbons FLUSH at the top of the Right Walnut Tray (aligned with Deck Info Box y=110..236!)
    ui::Rect elemRibbonRect{1318, 120, 546, 58};
    ui::Rect kindRibbonRect{1318, 184, 546, 52};
    ui::Rect elemTabRect(int idx) const {
        const int clamped = std::clamp(idx, 0, 4);
        const int tipW = 6;
        const int innerX = elemRibbonRect.x + tipW;
        const int innerW = elemRibbonRect.w - tipW * 2;
        const int x0 = (clamped == 0) ? elemRibbonRect.x : (innerX + (clamped * innerW) / 5);
        const int x1 = (clamped == 4) ? (elemRibbonRect.x + elemRibbonRect.w) : (innerX + ((clamped + 1) * innerW) / 5);
        return {x0, elemRibbonRect.y, x1 - x0, elemRibbonRect.h};
    }
    ui::Rect colFilterRect(int idx) const {
        const int clamped = std::clamp(idx, 0, 4);
        const int tipW = 6;
        const int innerX = kindRibbonRect.x + tipW;
        const int innerW = kindRibbonRect.w - tipW * 2;
        const int x0 = (clamped == 0) ? kindRibbonRect.x : (innerX + (clamped * innerW) / 5);
        const int x1 = (clamped == 4) ? (kindRibbonRect.x + kindRibbonRect.w) : (innerX + ((clamped + 1) * innerW) / 5);
        return {x0, kindRibbonRect.y, x1 - x0, kindRibbonRect.h};
    }
    ui::Rect inspBtnRect(int idx) const {
        // 0=Keyword token, 1=Add, 2=Remove, 3=Zoom
        if (idx == 0) return kwLinkRect;
        if (idx == 1) return inspBtnAdd;
        if (idx == 2) return inspBtnRem;
        return inspBtnZoom;
    }
};

// Collector Binder + Sepia Encyclopedia Album Geometry (v8 — slim 76px top bar, expanded 6x3 binder + folio!)
struct AlbumCatalogLayout {
    static constexpr int kCols = 6;
    static constexpr int kVisRows = 3;
    bool compact43 = false;

    // Slim Top Sculpted Wood Header Bar (y=0..76, buttons centered at y=16..60!)
    ui::Rect backBtn{32, 16, 148, 44};
    ui::Rect goldPill{1596, 16, 292, 44};

    // Left Stitched Navy Binder safe interior (expanded 6x3 original 5:7 normal-format cards!)
    ui::Rect gridArea{60, 194, 1176, 816};
    int cellW = 186;
    int cellH = 260;
    int colGap = 12;
    int rowGap = 18;

    // Right Sepia Encyclopedia Folio:
    // - No card selected: Collection Statistics (overall + 5 elements + Normal/Foil/Full-Art bars)
    // - Card selected: Enlarged 448x628 card (no Set Progress box!) + 70%/30% Split Inspect/Sell button
    ui::Rect rightDock{1324, 130, 536, 904};
    ui::Rect progCardRect{1352, 146, 480, 62};
    ui::Rect inspCardRect{1368, 196, 448, 628}; // Majestic 448x628 5:7 card filling the freed vertical space!
    ui::Rect kwLinkRect{1742, 536, 68, 68};     // Hit rect over circular Keyword token at bottom-right of artwork/type bar!
    ui::Rect inspSplitRect{1352, 876, 480, 58}; // 70% Inspect (w=336) | 30% Hold-to-Sell (w=144)

    // Unified Sculpted Toggle Ribbons in Album (matching Deck Builder ribbon style 100%!)
    ui::Rect catalogRibbonRect{548, 16, 732, 44}; // 4-segment: Todas | Obtidas | Faltando | Vendáveis
    ui::Rect elemRibbonRect{60, 138, 452, 46};    // 5-segment: Fire | Frost | Nature | Light | Shadow
    ui::Rect kindRibbonRect{524, 138, 452, 46};   // 5-segment: Creatures | Spells | Equipment | Traps | Fields
    ui::Rect sortRibbonRect{988, 138, 248, 46};   // 1-segment: Ordem: Set #01 ↑

    explicit AlbumCatalogLayout(bool c43 = false) : compact43(c43) {
        if (compact43) {
            // In DS dual-screen mode, the bottom screen IS the full real-time inspector,
            // so the top screen dedicates 100% of [264..1656] to a giant 6x3 card binder!
            backBtn = {264, 16, 132, 44};
            catalogRibbonRect = {408, 16, 700, 44};
            goldPill = {1384, 16, 272, 44};
            elemRibbonRect = {264, 80, 520, 46};
            kindRibbonRect = {796, 80, 520, 46};
            sortRibbonRect = {1328, 80, 328, 46};
            gridArea = {264, 144, 1380, 916};
            cellW = 216;
            cellH = 302;
            colGap = 15;
            rowGap = 18;
            rightDock = {0, 0, 0, 0};
            progCardRect = {0, 0, 0, 0};
            inspCardRect = {0, 0, 0, 0};
            kwLinkRect = {0, 0, 0, 0};
            inspSplitRect = {0, 0, 0, 0};
        }
    }

    ui::Rect filterTabRect(int idx) const {
        const int clamped = std::clamp(idx, 0, 3);
        const int tipW = 6;
        const int innerX = catalogRibbonRect.x + tipW;
        const int innerW = catalogRibbonRect.w - tipW * 2;
        const int x0 = (clamped == 0) ? catalogRibbonRect.x : (innerX + (clamped * innerW) / 4);
        const int x1 = (clamped == 3) ? (catalogRibbonRect.x + catalogRibbonRect.w) : (innerX + ((clamped + 1) * innerW) / 4);
        return {x0, catalogRibbonRect.y, x1 - x0, catalogRibbonRect.h};
    }
    ui::Rect elemTabRect(int idx) const {
        // 0..4 = Elemental Ribbon, 5..9 = Card-Type Ribbon, 10 = Sort Ribbon
        if (idx < 5) {
            const int tipW = 6;
            const int innerX = elemRibbonRect.x + tipW;
            const int innerW = elemRibbonRect.w - tipW * 2;
            const int x0 = (idx == 0) ? elemRibbonRect.x : (innerX + (idx * innerW) / 5);
            const int x1 = (idx == 4) ? (elemRibbonRect.x + elemRibbonRect.w) : (innerX + ((idx + 1) * innerW) / 5);
            return {x0, elemRibbonRect.y, x1 - x0, elemRibbonRect.h};
        }
        if (idx < 10) {
            const int k = idx - 5;
            const int tipW = 6;
            const int innerX = kindRibbonRect.x + tipW;
            const int innerW = kindRibbonRect.w - tipW * 2;
            const int x0 = (k == 0) ? kindRibbonRect.x : (innerX + (k * innerW) / 5);
            const int x1 = (k == 4) ? (kindRibbonRect.x + kindRibbonRect.w) : (innerX + ((k + 1) * innerW) / 5);
            return {x0, kindRibbonRect.y, x1 - x0, kindRibbonRect.h};
        }
        return sortRibbonRect;
    }
    ui::Rect cellRect(int visRow, int col) const {
        return {gridArea.x + col * (cellW + colGap), gridArea.y + visRow * (cellH + rowGap), cellW, cellH};
    }
    ui::Rect inspBtnRect(int idx) const {
        // 0 = Keyword token, 1 = 70% Tela Cheia, 2 = 30% Vender Extra (hold 3s)
        if (idx == 0) return kwLinkRect;
        const int leftW = (inspSplitRect.w * 70) / 100;
        if (idx == 1) return {inspSplitRect.x, inspSplitRect.y, leftW, inspSplitRect.h};
        return {inspSplitRect.x + leftW, inspSplitRect.y, inspSplitRect.w - leftW, inspSplitRect.h};
    }
};

void desaturateCanvasRect(ui::Canvas& canvas, ui::Rect r, float brightness = 0.56f) {
    const int s = canvas.scaleDiv();
    const int x0 = std::max(0, r.x / s);
    const int y0 = std::max(0, r.y / s);
    const int x1 = std::min(canvas.bufferWidth(), (r.x + r.w + s - 1) / s);
    const int y1 = std::min(canvas.bufferHeight(), (r.y + r.h + s - 1) / s);
    if (x0 >= x1 || y0 >= y1) return;
    const uint32_t wR = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(0.299f * brightness * 256.0f)), 0, 255));
    const uint32_t wG = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(0.587f * brightness * 256.0f)), 0, 255));
    const uint32_t wB = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(0.114f * brightness * 256.0f)), 0, 255));
    uint32_t* __restrict__ px = canvas.data();
    const int w = canvas.bufferWidth();
#if defined(__ARM_NEON)
    const uint8x8_t vwR = vdup_n_u8(static_cast<uint8_t>(wR));
    const uint8x8_t vwG = vdup_n_u8(static_cast<uint8_t>(wG));
    const uint8x8_t vwB = vdup_n_u8(static_cast<uint8_t>(wB));
#endif
    for (int y = y0; y < y1; ++y) {
        uint32_t* __restrict__ row = px + static_cast<size_t>(y) * static_cast<size_t>(w);
        int x = x0;
#if defined(__ARM_NEON)
        for (; x + 8 <= x1; x += 8) {
            uint8_t* ptr = reinterpret_cast<uint8_t*>(row + x);
            uint8x8x4_t p = vld4_u8(ptr);
            uint16x8_t acc = vmull_u8(p.val[0], vwR);
            acc = vmlal_u8(acc, p.val[1], vwG);
            acc = vmlal_u8(acc, p.val[2], vwB);
            const uint8x8_t l = vshrn_n_u16(acc, 8);
            p.val[0] = l;
            p.val[1] = l;
            p.val[2] = l;
            vst4_u8(ptr, p);
        }
#endif
        for (; x < x1; ++x) {
            const uint32_t c = row[x];
            const uint32_t r8 = c & 0xFFu;
            const uint32_t g8 = (c >> 8) & 0xFFu;
            const uint32_t b8 = (c >> 16) & 0xFFu;
            const uint32_t l = std::min<uint32_t>(255u, (r8 * wR + g8 * wG + b8 * wB) >> 8);
            row[x] = (c & 0xFF000000u) | (l << 16) | (l << 8) | l;
        }
    }
}

void desaturateCanvasCircle(ui::Canvas& canvas, int cx, int cy, int rad, float brightness = 0.62f) {
    const int s = canvas.scaleDiv();
    cx /= s;
    cy /= s;
    rad = std::max(1, rad / s);
    const int x0 = std::max(0, cx - rad);
    const int y0 = std::max(0, cy - rad);
    const int x1 = std::min(canvas.bufferWidth(), cx + rad + 1);
    const int y1 = std::min(canvas.bufferHeight(), cy + rad + 1);
    const int r2 = rad * rad;
    uint32_t* px = canvas.data();
    const int w = canvas.bufferWidth();
    for (int y = y0; y < y1; ++y) {
        const int dy = y - cy;
        uint32_t* row = px + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = x0; x < x1; ++x) {
            const int dx = x - cx;
            if (dx * dx + dy * dy > r2) continue;
            const uint32_t c = row[x];
            const uint32_t r8 = (c >> 0) & 0xFFu;
            const uint32_t g8 = (c >> 8) & 0xFFu;
            const uint32_t b8 = (c >> 16) & 0xFFu;
            const uint32_t a8 = (c >> 24) & 0xFFu;
            const uint32_t lum = static_cast<uint32_t>((0.299f * r8 + 0.587f * g8 + 0.114f * b8) * brightness);
            const uint32_t l = lum > 255u ? 255u : lum;
            row[x] = (a8 << 24) | (l << 16) | (l << 8) | l;
        }
    }
}

int syncDeckElementFilterFromMask(uint8_t mask) {
    int count = 0;
    int lastIdx = -1;
    for (int i = 0; i < 5; ++i) {
        if (mask & (1u << i)) {
            ++count;
            lastIdx = i;
        }
    }
    return (count == 1) ? lastIdx : -1;
}

bool matchesDeckElementMask(uint8_t mask, TcgElement elem) {
    if (mask == 0) return true;
    return (mask & (1u << static_cast<int>(elem))) != 0;
}

// Refined Sculpted 5-Segment Multi-Toggle Elemental Filter Ribbon (Fire | Frost | Nature | Light | Shadow)
void drawOnEnterPreviewPill(ui::Canvas& canvas,
                            const ui::Fonts& fonts,
                            ui::Rect cardRect,
                            int boundsX0,
                            int boundsX1,
                            bool etbReady,
                            bool isRelink,
                            bool largeSecondary,
                            float nowSec) {
    const char* badgeLbl = etbReady
        ? (isRelink ? tcgText("Religar Energia ATIVO") : tcgText("Efeito Ao Entrar ATIVO (+1 Energ.)"))
        : (isRelink ? tcgText("Sem energia na reserva para religar") : tcgText("Sem energia extra: entra SEM efeito!"));
    const int fs = largeSecondary ? 22 : 20;
    const int pillH = largeSecondary ? 44 : 40;
    const int orbR = largeSecondary ? 13 : 12;
    const int padX = 14;
    const int textW = fonts.bold.measure(badgeLbl, fs);
    const int maxW = std::max(220, boundsX1 - boundsX0 - 20);
    const int pillW = std::min(maxW, padX * 2 + orbR * 2 + 12 + textW);
    const int bx = std::clamp(cardRect.x + (cardRect.w - pillW) / 2, boundsX0 + 10, std::max(boundsX0 + 10, boundsX1 - pillW - 10));
    const int by = std::max(10, cardRect.y - pillH - 12);
    const ui::Rect tag{bx, by, pillW, pillH};
    const int rad = pillH / 2;

    const float pulse = 0.85f + 0.15f * std::sin(nowSec * 4.5f);
    const ui::Color bg = etbReady ? ui::rgba(8, 56, 36, 246) : ui::rgba(104, 48, 8, 248);
    const ui::Color border = etbReady
        ? ui::rgba(52, 211, 153, static_cast<uint8_t>(std::lround(235 * pulse)))
        : ui::rgba(251, 191, 36, static_cast<uint8_t>(std::lround(245 * pulse)));
    const ui::Color textCol = etbReady ? ui::rgba(220, 252, 231) : ui::rgba(254, 243, 199);

    canvas.fillRect({tag.x + 2, tag.y + 4, tag.w, tag.h}, ui::rgba(0, 0, 0, 155), rad);
    canvas.fillRect(tag, bg, rad);
    canvas.strokeRect(tag, border, 2, rad);

    const float ocx = static_cast<float>(tag.x + padX + orbR);
    const float ocy = static_cast<float>(tag.y + tag.h / 2);
    canvas.fillCircle(ocx, ocy, static_cast<float>(orbR), etbReady ? ui::rgba(16, 185, 129) : ui::rgba(245, 158, 11));
    const char* sym = etbReady ? (isRelink ? "+" : "+1") : "!";
    const int sfs = largeSecondary ? 14 : 13;
    fonts.bold.draw(canvas, sym, static_cast<int>(ocx) - fonts.bold.measure(sym, sfs) / 2,
                    fonts.bold.centeredY(tag.y, tag.h, sfs), sfs, ui::rgba(12, 16, 24));

    const int txtX = tag.x + padX + orbR * 2 + 10;
    const int txtMax = std::max(40, tag.x + tag.w - txtX - padX);
    fonts.bold.drawTruncated(canvas, badgeLbl, txtX, fonts.bold.centeredY(tag.y, tag.h, fs), fs, txtMax, textCol);
}

void drawElementalToggleRibbon(ui::Canvas& canvas, ui::Rect r, uint8_t activeMask,
                               bool zoneFocused, int focusIdx, float nowSec) {
    if (r.w < 120 || r.h < 28) return;
    const float tipW = 6.0f;
    const float slant = 12.0f; // Forward diagonal slant (bottom-left to top-right)
    const float halfH = static_cast<float>(r.h) * 0.5f;
    const float innerLeft = static_cast<float>(r.x) + tipW;
    const float innerRight = static_cast<float>(r.x + r.w) - tipW;
    const float innerW = innerRight - innerLeft;
    const float segW = innerW / 5.0f;

    struct ElemGrad {
        uint8_t topR, topG, topB;
        uint8_t botR, botG, botB;
    };
    static constexpr std::array<ElemGrad, 5> kGrads = {{
        {236, 98, 32,   148, 22, 18},   // Fire: glowing amber-crimson -> deep ruby
        {64, 188, 240,  16, 72, 138},   // Frost: luminous glacier cyan -> deep cobalt
        {68, 190, 92,   18, 92, 42},    // Nature: lush jade-emerald -> deep forest
        {246, 212, 98,  156, 106, 20},  // Light: sunlit gold -> warm antique ochre
        {162, 68, 226,  64, 20, 108},   // Shadow: luminous amethyst -> deep obsidian violet
    }};

    auto blendPx = [](uint32_t dst, uint8_t sr, uint8_t sg, uint8_t sb, float alpha) -> uint32_t {
        if (alpha <= 0.001f) return dst;
        if (alpha >= 0.999f) return (0xFFu << 24) | (uint32_t(sb) << 16) | (uint32_t(sg) << 8) | uint32_t(sr);
        const uint32_t dr = (dst >> 0) & 0xFFu;
        const uint32_t dg = (dst >> 8) & 0xFFu;
        const uint32_t db = (dst >> 16) & 0xFFu;
        const float inv = 1.0f - alpha;
        const uint32_t rr = static_cast<uint32_t>(sr * alpha + dr * inv);
        const uint32_t rg = static_cast<uint32_t>(sg * alpha + dg * inv);
        const uint32_t rb = static_cast<uint32_t>(sb * alpha + db * inv);
        return (0xFFu << 24) | (rb << 16) | (rg << 8) | rr;
    };

    const int sDiv = canvas.scaleDiv();
    const int bw = canvas.bufferWidth();
    const int bh = canvas.bufferHeight();
    const int cw = canvas.width();
    const int ch = canvas.height();
    uint32_t* px = canvas.data();

    // 1. Soft sculpted drop shadow beneath the pointed ribbon
    const int shY0 = std::max(0, r.y + 3);
    const int shY1 = std::min(ch, r.y + r.h + 6);
    const int shX0 = std::max(0, r.x - 2);
    const int shX1 = std::min(cw, r.x + r.w + 4);
    for (int y = shY0; y < shY1; y += sDiv) {
        const float ly = static_cast<float>(y - (r.y + 3));
        const float dy = std::abs(ly - halfH);
        const float tTip = std::clamp(dy / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);
        for (int x = shX0; x < shX1; x += sDiv) {
            const float fx = static_cast<float>(x);
            if (fx < leftEdge - 2.0f || fx > rightEdge + 2.0f) continue;
            const float edgeD = std::min({fx - (leftEdge - 2.0f), (rightEdge + 2.0f) - fx,
                                          static_cast<float>(shY1 - y), static_cast<float>(y - shY0 + 1)});
            const float a = std::clamp(edgeD * 0.25f, 0.0f, 0.45f);
            row[x / sDiv] = blendPx(row[x / sDiv], 0, 0, 0, a);
        }
    }

    // 2. Main sculpted ribbon body: 5 diagonal segments + metallic antique-gold outer frame & dividers
    const int y0 = std::max(0, r.y);
    const int y1 = std::min(ch, r.y + r.h);
    const int x0 = std::max(0, r.x);
    const int x1 = std::min(cw, r.x + r.w);
    const float borderW = 3.2f;
    const float divHalfW = 1.65f;
    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.0f);

    for (int y = y0; y < y1; y += sDiv) {
        const float ly = static_cast<float>(y - r.y) + 0.5f;
        const float vFrac = ly / static_cast<float>(r.h); // 0 = top, 1 = bottom
        const float dy = std::abs(ly - halfH);
        const float tTip = std::clamp(dy / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        // Diagonal boundary x-offset: shifts right toward top, left toward bottom
        const float diagShift = (0.5f - vFrac) * slant;
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);

        for (int x = x0; x < x1; x += sDiv) {
            const float fx = static_cast<float>(x) + 0.5f;
            const float dLeft = fx - leftEdge;
            const float dRight = rightEdge - fx;
            const float dTop = ly;
            const float dBot = static_cast<float>(r.h) - ly;
            // Perpendicular distance to angled tips (scaled by cos(atan(tipW/halfH)) ~ 0.81)
            const float dOuter = std::min({dLeft * 0.81f, dRight * 0.81f, dTop, dBot});
            if (dOuter <= 0.0f) continue;

            const float cov = std::clamp(dOuter, 0.0f, 1.0f);

            // Determine segment index 0..4 and distance to nearest diagonal divider
            int seg = 0;
            float minDivDist = 999.0f;
            for (int d = 1; d < 5; ++d) {
                const float divX = innerLeft + static_cast<float>(d) * segW + diagShift;
                const float dist = std::abs(fx - divX) * 0.94f;
                if (dist < minDivDist) minDivDist = dist;
                if (fx >= divX) seg = d;
            }

            const bool isActive = (activeMask & (1u << seg)) != 0;
            const bool isFoc = zoneFocused && (focusIdx == seg);

            // Outer sculpted antique-gold frame
            if (dOuter < borderW) {
                uint8_t br = 196, bg = 158, bb = 76;
                if (dOuter < 1.1f) {
                    // Crisp dark bronze hairline outside
                    br = 54; bg = 38; bb = 18;
                } else if (vFrac < 0.45f) {
                    // Sunlit champagne-gold upper bevel
                    br = 242; bg = 212; bb = 128;
                } else {
                    // Warm brushed antique brass lower bevel
                    br = 158; bg = 120; bb = 50;
                }
                if (isFoc) {
                    const float boost = 0.65f + 0.35f * pulse;
                    br = static_cast<uint8_t>(std::min(255.0f, br + 55.0f * boost));
                    bg = static_cast<uint8_t>(std::min(255.0f, bg + 55.0f * boost));
                    bb = static_cast<uint8_t>(std::min(255.0f, bb + 18.0f * boost));
                }
                row[x / sDiv] = blendPx(row[x / sDiv], br, bg, bb, cov);
                continue;
            }

            // Diagonal antique-gold divider bars between segments
            if (minDivDist < divHalfW) {
                const bool brightSide = (vFrac < 0.5f);
                uint8_t dr = brightSide ? 228 : 162;
                uint8_t dg = brightSide ? 194 : 128;
                uint8_t db = brightSide ? 106 : 56;
                if (minDivDist > divHalfW - 0.65f) {
                    dr = 52; dg = 38; db = 18;
                }
                row[x / sDiv] = blendPx(row[x / sDiv], dr, dg, db, cov);
                continue;
            }

            // Segment interior fill
            uint8_t fr = 0, fg = 0, fb = 0;
            if (isActive) {
                const auto& g = kGrads[static_cast<size_t>(seg)];
                fr = static_cast<uint8_t>(g.topR * (1.0f - vFrac) + g.botR * vFrac);
                fg = static_cast<uint8_t>(g.topG * (1.0f - vFrac) + g.botG * vFrac);
                fb = static_cast<uint8_t>(g.topB * (1.0f - vFrac) + g.botB * vFrac);
                // Subtle top glass gloss band
                if (vFrac < 0.38f) {
                    const float gloss = (0.38f - vFrac) / 0.38f * 0.28f;
                    fr = static_cast<uint8_t>(std::min(255.0f, fr + (255.0f - fr) * gloss));
                    fg = static_cast<uint8_t>(std::min(255.0f, fg + (255.0f - fg) * gloss));
                    fb = static_cast<uint8_t>(std::min(255.0f, fb + (255.0f - fb) * gloss));
                }
            } else {
                // Sleek dark desaturated slate-charcoal when inactive
                fr = static_cast<uint8_t>(36.0f * (1.0f - vFrac) + 20.0f * vFrac);
                fg = static_cast<uint8_t>(40.0f * (1.0f - vFrac) + 23.0f * vFrac);
                fb = static_cast<uint8_t>(48.0f * (1.0f - vFrac) + 30.0f * vFrac);
            }

            // Subtle inner dark vignette near frame edges for engraved depth
            if (dOuter < borderW + 2.2f) {
                fr = static_cast<uint8_t>(fr * 0.72f);
                fg = static_cast<uint8_t>(fg * 0.72f);
                fb = static_cast<uint8_t>(fb * 0.72f);
            }

            // Focused segment luminous gold inner rim highlight
            if (isFoc && (dOuter < borderW + 3.0f || minDivDist < divHalfW + 2.6f)) {
                const float gA = 0.72f + 0.28f * pulse;
                fr = static_cast<uint8_t>(fr * (1.0f - gA) + 253.0f * gA);
                fg = static_cast<uint8_t>(fg * (1.0f - gA) + 224.0f * gA);
                fb = static_cast<uint8_t>(fb * (1.0f - gA) + 71.0f * gA);
            }

            row[x / sDiv] = blendPx(row[x / sDiv], fr, fg, fb, cov);
        }
    }

    // 3. Draw the 5 centered element icons (full vivid color when active, desaturated grey when inactive!)
    const int cy = r.y + r.h / 2;
    const int iconR = 17;
    for (int i = 0; i < 5; ++i) {
        const TcgElement elem = static_cast<TcgElement>(i);
        const bool isActive = (activeMask & (1u << i)) != 0;
        const bool isFoc = zoneFocused && (focusIdx == i);
        const int cx = static_cast<int>(innerLeft + (static_cast<float>(i) + 0.5f) * segW);

        // Subtle circular socket backdrop so icons sit cleanly like inlaid gems
        canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(iconR + 2),
                          isActive ? ui::rgba(14, 16, 22, 165) : ui::rgba(14, 16, 22, 195));
        drawTcgElementIcon(canvas, cx, cy, iconR, elem);
        if (!isActive) {
            desaturateCanvasCircle(canvas, cx, cy, iconR + 1, isFoc ? 0.80f : 0.56f);
        }
        canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(iconR + 2),
                            isFoc ? 2.2f : 1.4f,
                            isFoc ? ui::rgba(253, 224, 71, 255)
                                  : (isActive ? ui::rgba(255, 244, 200, 235) : ui::rgba(128, 134, 146, 150)));
    }

    // 4. Tiny antique-gold diamond ornaments at the left & right pointed tips (matching the plaques below!)
    auto drawTipStar = [&](int tx, int ty) {
        canvas.fillCircle(static_cast<float>(tx), static_cast<float>(ty), 3.2f, ui::rgba(252, 232, 156, 245));
        canvas.fillCircle(static_cast<float>(tx), static_cast<float>(ty), 1.4f, ui::rgba(255, 255, 240, 255));
    };
    drawTipStar(r.x + 5, cy);
    drawTipStar(r.x + r.w - 5, cy);
}

int syncDeckKindFilterFromMask(uint8_t mask) {
    static constexpr std::array<TcgCardKind, 5> kSlotKinds = {{
        TcgCardKind::Creature, TcgCardKind::Spell, TcgCardKind::Equipment, TcgCardKind::Trap, TcgCardKind::Field
    }};
    int count = 0;
    int lastKind = -1;
    for (int i = 0; i < 5; ++i) {
        if (mask & (1u << i)) {
            ++count;
            lastKind = static_cast<int>(kSlotKinds[static_cast<size_t>(i)]);
        }
    }
    return (count == 1) ? lastKind : -1;
}

bool matchesDeckKindMask(uint8_t mask, TcgCardKind kind) {
    if (mask == 0) return true;
    switch (kind) {
        case TcgCardKind::Creature:  return (mask & (1u << 0)) != 0;
        case TcgCardKind::Spell:     return (mask & (1u << 1)) != 0;
        case TcgCardKind::Equipment: return (mask & (1u << 2)) != 0;
        case TcgCardKind::Trap:      return (mask & (1u << 3)) != 0;
        case TcgCardKind::Field:     return (mask & (1u << 4)) != 0;
        case TcgCardKind::Energy:    return false;
    }
    return false;
}

// Refined Sculpted 5-Segment Multi-Toggle Card-Type Ribbon (Creatures | Spells | Equipment | Traps | Fields)
void drawCardTypeToggleRibbon(ui::Canvas& canvas, ui::Rect r, uint8_t activeMask,
                              bool zoneFocused, int focusIdx, float nowSec) {
    if (r.w < 120 || r.h < 28) return;
    const float tipW = 6.0f;
    const float slant = 11.0f;
    const float halfH = static_cast<float>(r.h) * 0.5f;
    const float innerLeft = static_cast<float>(r.x) + tipW;
    const float innerRight = static_cast<float>(r.x + r.w) - tipW;
    const float innerW = innerRight - innerLeft;
    const float segW = innerW / 5.0f;

    struct KindGrad {
        uint8_t topR, topG, topB;
        uint8_t botR, botG, botB;
    };
    static constexpr std::array<KindGrad, 5> kGrads = {{
        {222, 86, 48,   138, 26, 22},   // 0: Creatures (crimson-amber dragon)
        {52, 168, 232,  18, 66, 138},   // 1: Spells (arcane sapphire-cyan)
        {218, 178, 76,  112, 78, 24},   // 2: Equipment (forged steel-gold)
        {230, 96, 36,   136, 32, 16},   // 3: Traps (fiery ember-crimson)
        {64, 184, 96,   20, 90, 44},    // 4: Fields (emerald sanctuary)
    }};
    static constexpr std::array<const char*, 5> kIcons = {{
        "icon_creatures", "icon_spells", "icon_equipment", "icon_traps", "icon_fields"
    }};

    auto blendPx = [](uint32_t dst, uint8_t sr, uint8_t sg, uint8_t sb, float alpha) -> uint32_t {
        if (alpha <= 0.001f) return dst;
        if (alpha >= 0.999f) return (0xFFu << 24) | (uint32_t(sb) << 16) | (uint32_t(sg) << 8) | uint32_t(sr);
        const uint32_t dr = (dst >> 0) & 0xFFu;
        const uint32_t dg = (dst >> 8) & 0xFFu;
        const uint32_t db = (dst >> 16) & 0xFFu;
        const float inv = 1.0f - alpha;
        const uint32_t rr = static_cast<uint32_t>(sr * alpha + dr * inv);
        const uint32_t rg = static_cast<uint32_t>(sg * alpha + dg * inv);
        const uint32_t rb = static_cast<uint32_t>(sb * alpha + db * inv);
        return (0xFFu << 24) | (rb << 16) | (rg << 8) | rr;
    };

    const int sDiv = canvas.scaleDiv();
    const int bw = canvas.bufferWidth();
    const int bh = canvas.bufferHeight();
    const int cw = canvas.width();
    const int ch = canvas.height();
    uint32_t* px = canvas.data();

    // 1. Drop shadow
    const int shY0 = std::max(0, r.y + 3);
    const int shY1 = std::min(ch, r.y + r.h + 5);
    const int shX0 = std::max(0, r.x - 2);
    const int shX1 = std::min(cw, r.x + r.w + 4);
    for (int y = shY0; y < shY1; y += sDiv) {
        const float ly = static_cast<float>(y - (r.y + 3));
        const float dy = std::abs(ly - halfH);
        const float tTip = std::clamp(dy / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);
        for (int x = shX0; x < shX1; x += sDiv) {
            const float fx = static_cast<float>(x);
            if (fx < leftEdge - 2.0f || fx > rightEdge + 2.0f) continue;
            const float edgeD = std::min({fx - (leftEdge - 2.0f), (rightEdge + 2.0f) - fx,
                                          static_cast<float>(shY1 - y), static_cast<float>(y - shY0 + 1)});
            const float a = std::clamp(edgeD * 0.25f, 0.0f, 0.42f);
            row[x / sDiv] = blendPx(row[x / sDiv], 0, 0, 0, a);
        }
    }

    // 2. Main sculpted ribbon body
    const int y0 = std::max(0, r.y);
    const int y1 = std::min(ch, r.y + r.h);
    const int x0 = std::max(0, r.x);
    const int x1 = std::min(cw, r.x + r.w);
    const float borderW = 3.0f;
    const float divHalfW = 1.6f;
    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.0f);

    for (int y = y0; y < y1; y += sDiv) {
        const float ly = static_cast<float>(y - r.y) + 0.5f;
        const float vFrac = ly / static_cast<float>(r.h);
        const float dy = std::abs(ly - halfH);
        const float tTip = std::clamp(dy / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        const float diagShift = (0.5f - vFrac) * slant;
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);

        for (int x = x0; x < x1; x += sDiv) {
            const float fx = static_cast<float>(x) + 0.5f;
            const float dLeft = fx - leftEdge;
            const float dRight = rightEdge - fx;
            const float dTop = ly;
            const float dBot = static_cast<float>(r.h) - ly;
            const float dOuter = std::min({dLeft * 0.80f, dRight * 0.80f, dTop, dBot});
            if (dOuter <= 0.0f) continue;

            const float cov = std::clamp(dOuter, 0.0f, 1.0f);
            int seg = 0;
            float minDivDist = 999.0f;
            for (int d = 1; d < 5; ++d) {
                const float divX = innerLeft + static_cast<float>(d) * segW + diagShift;
                const float dist = std::abs(fx - divX) * 0.94f;
                if (dist < minDivDist) minDivDist = dist;
                if (fx >= divX) seg = d;
            }

            const bool isActive = (activeMask & (1u << seg)) != 0;
            const bool isFoc = zoneFocused && (focusIdx == seg);

            if (dOuter < borderW) {
                uint8_t br = 196, bg = 158, bb = 76;
                if (dOuter < 1.05f) { br = 54; bg = 38; bb = 18; }
                else if (vFrac < 0.45f) { br = 242; bg = 212; bb = 128; }
                else { br = 158; bg = 120; bb = 50; }
                if (isFoc) {
                    const float boost = 0.65f + 0.35f * pulse;
                    br = static_cast<uint8_t>(std::min(255.0f, br + 55.0f * boost));
                    bg = static_cast<uint8_t>(std::min(255.0f, bg + 55.0f * boost));
                    bb = static_cast<uint8_t>(std::min(255.0f, bb + 18.0f * boost));
                }
                row[x / sDiv] = blendPx(row[x / sDiv], br, bg, bb, cov);
                continue;
            }

            if (minDivDist < divHalfW) {
                const bool brightSide = (vFrac < 0.5f);
                uint8_t dr = brightSide ? 228 : 162;
                uint8_t dg = brightSide ? 194 : 128;
                uint8_t db = brightSide ? 106 : 56;
                if (minDivDist > divHalfW - 0.6f) { dr = 52; dg = 38; db = 18; }
                row[x / sDiv] = blendPx(row[x / sDiv], dr, dg, db, cov);
                continue;
            }

            uint8_t fr = 0, fg = 0, fb = 0;
            if (isActive) {
                const auto& g = kGrads[static_cast<size_t>(seg)];
                fr = static_cast<uint8_t>(g.topR * (1.0f - vFrac) + g.botR * vFrac);
                fg = static_cast<uint8_t>(g.topG * (1.0f - vFrac) + g.botG * vFrac);
                fb = static_cast<uint8_t>(g.topB * (1.0f - vFrac) + g.botB * vFrac);
                if (vFrac < 0.38f) {
                    const float gloss = (0.38f - vFrac) / 0.38f * 0.26f;
                    fr = static_cast<uint8_t>(std::min(255.0f, fr + (255.0f - fr) * gloss));
                    fg = static_cast<uint8_t>(std::min(255.0f, fg + (255.0f - fg) * gloss));
                    fb = static_cast<uint8_t>(std::min(255.0f, fb + (255.0f - fb) * gloss));
                }
            } else {
                fr = static_cast<uint8_t>(36.0f * (1.0f - vFrac) + 20.0f * vFrac);
                fg = static_cast<uint8_t>(40.0f * (1.0f - vFrac) + 23.0f * vFrac);
                fb = static_cast<uint8_t>(48.0f * (1.0f - vFrac) + 30.0f * vFrac);
            }
            if (dOuter < borderW + 2.0f) {
                fr = static_cast<uint8_t>(fr * 0.72f);
                fg = static_cast<uint8_t>(fg * 0.72f);
                fb = static_cast<uint8_t>(fb * 0.72f);
            }
            if (isFoc && (dOuter < borderW + 2.8f || minDivDist < divHalfW + 2.4f)) {
                const float gA = 0.72f + 0.28f * pulse;
                fr = static_cast<uint8_t>(fr * (1.0f - gA) + 253.0f * gA);
                fg = static_cast<uint8_t>(fg * (1.0f - gA) + 224.0f * gA);
                fb = static_cast<uint8_t>(fb * (1.0f - gA) + 71.0f * gA);
            }
            row[x / sDiv] = blendPx(row[x / sDiv], fr, fg, fb, cov);
        }
    }

    // 3. Draw the 5 centered PixelLab card-type icons (full vivid color when active, desaturated grey when inactive!)
    const int cy = r.y + r.h / 2;
    const int iconSz = std::min(30, r.h - 10);
    const int halfSz = iconSz / 2;
    for (int i = 0; i < 5; ++i) {
        const bool isActive = (activeMask & (1u << i)) != 0;
        const bool isFoc = zoneFocused && (focusIdx == i);
        const int cx = static_cast<int>(innerLeft + (static_cast<float>(i) + 0.5f) * segW);
        drawTcgUiIcon(canvas, kIcons[static_cast<size_t>(i)], cx - halfSz, cy - halfSz, iconSz, iconSz);
        if (!isActive) {
            desaturateCanvasCircle(canvas, cx, cy, halfSz + 1, isFoc ? 0.82f : 0.58f);
        }
    }

    auto drawTipStar = [&](int tx, int ty) {
        canvas.fillCircle(static_cast<float>(tx), static_cast<float>(ty), 2.8f, ui::rgba(252, 232, 156, 245));
        canvas.fillCircle(static_cast<float>(tx), static_cast<float>(ty), 1.2f, ui::rgba(255, 255, 240, 255));
    };
    drawTipStar(r.x + 5, cy);
    drawTipStar(r.x + r.w - 5, cy);
}

// Sculpted Multi-Segment Text Ribbon (same antique-gold beveled frame & diagonal dividers as Elemental/Type ribbons!)
void drawTextToggleRibbon(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect r,
                          const std::vector<std::string>& labels, int activeIdx,
                          bool zoneFocused, int focusIdx, int fontPx, float nowSec) {
    const int count = static_cast<int>(labels.size());
    if (count <= 0 || r.w < 60 || r.h < 28) return;
    const float tipW = 6.0f;
    const float slant = (count > 1) ? 11.0f : 0.0f;
    const float halfH = static_cast<float>(r.h) * 0.5f;
    const float innerLeft = static_cast<float>(r.x) + tipW;
    const float innerRight = static_cast<float>(r.x + r.w) - tipW;
    const float innerW = innerRight - innerLeft;
    const float segW = innerW / static_cast<float>(count);

    auto blendPx = [](uint32_t dst, uint8_t sr, uint8_t sg, uint8_t sb, float alpha) -> uint32_t {
        if (alpha <= 0.001f) return dst;
        if (alpha >= 0.999f) return (0xFFu << 24) | (uint32_t(sb) << 16) | (uint32_t(sg) << 8) | uint32_t(sr);
        const uint32_t dr = (dst >> 0) & 0xFFu;
        const uint32_t dg = (dst >> 8) & 0xFFu;
        const uint32_t db = (dst >> 16) & 0xFFu;
        const float inv = 1.0f - alpha;
        const uint32_t rr = static_cast<uint32_t>(sr * alpha + dr * inv);
        const uint32_t rg = static_cast<uint32_t>(sg * alpha + dg * inv);
        const uint32_t rb = static_cast<uint32_t>(sb * alpha + db * inv);
        return (0xFFu << 24) | (rb << 16) | (rg << 8) | rr;
    };

    const int sDiv = canvas.scaleDiv();
    const int bw = canvas.bufferWidth();
    const int bh = canvas.bufferHeight();
    const int cw = canvas.width();
    const int ch = canvas.height();
    uint32_t* px = canvas.data();
    const float borderW = 3.0f;
    const float divHalfW = 1.6f;
    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.0f);

    // Drop shadow
    const int shY0 = std::max(0, r.y + 3);
    const int shY1 = std::min(ch, r.y + r.h + 5);
    const int shX0 = std::max(0, r.x - 2);
    const int shX1 = std::min(cw, r.x + r.w + 4);
    for (int y = shY0; y < shY1; y += sDiv) {
        const float ly = static_cast<float>(y - (r.y + 3));
        const float dy = std::abs(ly - halfH);
        const float tTip = std::clamp(dy / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);
        for (int x = shX0; x < shX1; x += sDiv) {
            const float fx = static_cast<float>(x);
            if (fx < leftEdge - 2.0f || fx > rightEdge + 2.0f) continue;
            const float edgeD = std::min({fx - (leftEdge - 2.0f), (rightEdge + 2.0f) - fx,
                                          static_cast<float>(shY1 - y), static_cast<float>(y - shY0 + 1)});
            row[x / sDiv] = blendPx(row[x / sDiv], 0, 0, 0, std::clamp(edgeD * 0.25f, 0.0f, 0.42f));
        }
    }

    const int y0 = std::max(0, r.y);
    const int y1 = std::min(ch, r.y + r.h);
    const int x0 = std::max(0, r.x);
    const int x1 = std::min(cw, r.x + r.w);
    for (int y = y0; y < y1; y += sDiv) {
        const float ly = static_cast<float>(y - r.y) + 0.5f;
        const float vFrac = ly / static_cast<float>(r.h);
        const float dy = std::abs(ly - halfH);
        const float tTip = std::clamp(dy / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        const float diagShift = (0.5f - vFrac) * slant;
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);

        for (int x = x0; x < x1; x += sDiv) {
            const float fx = static_cast<float>(x) + 0.5f;
            const float dOuter = std::min({(fx - leftEdge) * 0.80f, (rightEdge - fx) * 0.80f, ly, static_cast<float>(r.h) - ly});
            if (dOuter <= 0.0f) continue;
            const float cov = std::clamp(dOuter, 0.0f, 1.0f);

            int seg = 0;
            float minDivDist = 999.0f;
            for (int d = 1; d < count; ++d) {
                const float divX = innerLeft + static_cast<float>(d) * segW + diagShift;
                const float dist = std::abs(fx - divX) * 0.94f;
                if (dist < minDivDist) minDivDist = dist;
                if (fx >= divX) seg = d;
            }
            const bool isActive = (seg == activeIdx);
            const bool isFoc = zoneFocused && (focusIdx == seg);

            if (dOuter < borderW) {
                uint8_t br = 196, bg = 158, bb = 76;
                if (dOuter < 1.05f) { br = 54; bg = 38; bb = 18; }
                else if (vFrac < 0.45f) { br = 242; bg = 212; bb = 128; }
                else { br = 158; bg = 120; bb = 50; }
                if (isFoc) {
                    const float boost = 0.65f + 0.35f * pulse;
                    br = static_cast<uint8_t>(std::min(255.0f, br + 55.0f * boost));
                    bg = static_cast<uint8_t>(std::min(255.0f, bg + 55.0f * boost));
                    bb = static_cast<uint8_t>(std::min(255.0f, bb + 18.0f * boost));
                }
                row[x / sDiv] = blendPx(row[x / sDiv], br, bg, bb, cov);
                continue;
            }
            if (minDivDist < divHalfW) {
                const bool brightSide = (vFrac < 0.5f);
                uint8_t dr = brightSide ? 228 : 162;
                uint8_t dg = brightSide ? 194 : 128;
                uint8_t db = brightSide ? 106 : 56;
                if (minDivDist > divHalfW - 0.6f) { dr = 52; dg = 38; db = 18; }
                row[x / sDiv] = blendPx(row[x / sDiv], dr, dg, db, cov);
                continue;
            }

            uint8_t fr = 0, fg = 0, fb = 0;
            if (isActive) {
                // Rich luminous sapphire-emerald active gradient
                fr = static_cast<uint8_t>(38.0f * (1.0f - vFrac) + 18.0f * vFrac);
                fg = static_cast<uint8_t>(112.0f * (1.0f - vFrac) + 148.0f * vFrac);
                fb = static_cast<uint8_t>(218.0f * (1.0f - vFrac) + 116.0f * vFrac);
                if (vFrac < 0.38f) {
                    const float gloss = (0.38f - vFrac) / 0.38f * 0.24f;
                    fr = static_cast<uint8_t>(std::min(255.0f, fr + (255.0f - fr) * gloss));
                    fg = static_cast<uint8_t>(std::min(255.0f, fg + (255.0f - fg) * gloss));
                    fb = static_cast<uint8_t>(std::min(255.0f, fb + (255.0f - fb) * gloss));
                }
            } else {
                fr = static_cast<uint8_t>(36.0f * (1.0f - vFrac) + 20.0f * vFrac);
                fg = static_cast<uint8_t>(40.0f * (1.0f - vFrac) + 23.0f * vFrac);
                fb = static_cast<uint8_t>(48.0f * (1.0f - vFrac) + 30.0f * vFrac);
            }
            if (dOuter < borderW + 2.0f) {
                fr = static_cast<uint8_t>(fr * 0.72f);
                fg = static_cast<uint8_t>(fg * 0.72f);
                fb = static_cast<uint8_t>(fb * 0.72f);
            }
            if (isFoc && (dOuter < borderW + 2.8f || minDivDist < divHalfW + 2.4f)) {
                const float gA = 0.72f + 0.28f * pulse;
                fr = static_cast<uint8_t>(fr * (1.0f - gA) + 253.0f * gA);
                fg = static_cast<uint8_t>(fg * (1.0f - gA) + 224.0f * gA);
                fb = static_cast<uint8_t>(fb * (1.0f - gA) + 71.0f * gA);
            }
            row[x / sDiv] = blendPx(row[x / sDiv], fr, fg, fb, cov);
        }
    }

    // Centered crisp labels per segment
    const int ty = fonts.bold.centeredY(r.y, r.h, fontPx);
    for (int i = 0; i < count; ++i) {
        const int cx = static_cast<int>(innerLeft + (static_cast<float>(i) + 0.5f) * segW);
        const int maxW = std::max(24, static_cast<int>(segW) - 14);
        const std::string& lbl = labels[static_cast<size_t>(i)];
        const int lw = std::min(maxW, fonts.bold.measure(lbl, fontPx));
        const bool isActive = (i == activeIdx);
        const bool isFoc = zoneFocused && (focusIdx == i);
        const ui::Color tc = (isActive || isFoc) ? ui::rgba(255, 252, 236) : ui::rgba(200, 206, 216);
        fonts.bold.drawTruncated(canvas, lbl, cx - lw / 2, ty, fontPx, maxW, tc);
    }

    const int cy = r.y + r.h / 2;
    auto drawTipStar = [&](int tx, int ty2) {
        canvas.fillCircle(static_cast<float>(tx), static_cast<float>(ty2), 2.8f, ui::rgba(252, 232, 156, 245));
        canvas.fillCircle(static_cast<float>(tx), static_cast<float>(ty2), 1.2f, ui::rgba(255, 255, 240, 255));
    };
    drawTipStar(r.x + 5, cy);
    drawTipStar(r.x + r.w - 5, cy);
}

// Unified Sculpted Split Button: Left = Adicionar (emerald green), Right = Remover (crimson red) with diagonal antique-gold divider
void drawSplitActionRibbon(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect r,
                           const std::string& leftLbl, const std::string& rightLbl,
                           bool leftEnabled, bool rightEnabled, int focusSide, float nowSec,
                           int fontSize = 15, bool neutralDisabled = false) {
    if (r.w < 120 || r.h < 28) return;
    const float tipW = 8.0f;
    const float slant = 12.0f;
    const float halfH = static_cast<float>(r.h) * 0.5f;
    const float midX = static_cast<float>(r.x) + static_cast<float>(r.w) * 0.5f;

    auto blendPx = [](uint32_t dst, uint8_t sr, uint8_t sg, uint8_t sb, float alpha) -> uint32_t {
        if (alpha <= 0.001f) return dst;
        if (alpha >= 0.999f) return (0xFFu << 24) | (uint32_t(sb) << 16) | (uint32_t(sg) << 8) | uint32_t(sr);
        const uint32_t dr = (dst >> 0) & 0xFFu;
        const uint32_t dg = (dst >> 8) & 0xFFu;
        const uint32_t db = (dst >> 16) & 0xFFu;
        const float inv = 1.0f - alpha;
        const uint32_t rr = static_cast<uint32_t>(sr * alpha + dr * inv);
        const uint32_t rg = static_cast<uint32_t>(sg * alpha + dg * inv);
        const uint32_t rb = static_cast<uint32_t>(sb * alpha + db * inv);
        return (0xFFu << 24) | (rb << 16) | (rg << 8) | rr;
    };

    const int sDiv = canvas.scaleDiv();
    const int bw = canvas.bufferWidth();
    const int bh = canvas.bufferHeight();
    const int cw = canvas.width();
    const int ch = canvas.height();
    uint32_t* px = canvas.data();
    const float borderW = 3.0f;
    const float divHalfW = 1.7f;
    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.0f);

    // Drop shadow
    const int shY0 = std::max(0, r.y + 3);
    const int shY1 = std::min(ch, r.y + r.h + 6);
    const int shX0 = std::max(0, r.x - 2);
    const int shX1 = std::min(cw, r.x + r.w + 4);
    for (int y = shY0; y < shY1; y += sDiv) {
        const float ly = static_cast<float>(y - (r.y + 3));
        const float tTip = std::clamp(std::abs(ly - halfH) / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);
        for (int x = shX0; x < shX1; x += sDiv) {
            const float fx = static_cast<float>(x);
            if (fx < leftEdge - 2.0f || fx > rightEdge + 2.0f) continue;
            const float edgeD = std::min({fx - (leftEdge - 2.0f), (rightEdge + 2.0f) - fx,
                                          static_cast<float>(shY1 - y), static_cast<float>(y - shY0 + 1)});
            row[x / sDiv] = blendPx(row[x / sDiv], 0, 0, 0, std::clamp(edgeD * 0.25f, 0.0f, 0.45f));
        }
    }

    const int y0 = std::max(0, r.y);
    const int y1 = std::min(ch, r.y + r.h);
    const int x0 = std::max(0, r.x);
    const int x1 = std::min(cw, r.x + r.w);
    for (int y = y0; y < y1; y += sDiv) {
        const float ly = static_cast<float>(y - r.y) + 0.5f;
        const float vFrac = ly / static_cast<float>(r.h);
        const float tTip = std::clamp(std::abs(ly - halfH) / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        const float divX = midX + (0.5f - vFrac) * slant;
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);

        for (int x = x0; x < x1; x += sDiv) {
            const float fx = static_cast<float>(x) + 0.5f;
            const float dOuter = std::min({(fx - leftEdge) * 0.80f, (rightEdge - fx) * 0.80f, ly, static_cast<float>(r.h) - ly});
            if (dOuter <= 0.0f) continue;
            const float cov = std::clamp(dOuter, 0.0f, 1.0f);
            const float divDist = std::abs(fx - divX) * 0.94f;
            const int side = (fx < divX) ? 1 : 2; // 1 = left (Adicionar), 2 = right (Remover)
            const bool enabled = (side == 1) ? leftEnabled : rightEnabled;
            const bool isFoc = (focusSide == side);

            if (dOuter < borderW) {
                uint8_t br = 196, bg = 158, bb = 76;
                if (dOuter < 1.05f) { br = 54; bg = 38; bb = 18; }
                else if (vFrac < 0.45f) { br = 242; bg = 212; bb = 128; }
                else { br = 158; bg = 120; bb = 50; }
                if (isFoc) {
                    const float boost = 0.65f + 0.35f * pulse;
                    br = static_cast<uint8_t>(std::min(255.0f, br + 55.0f * boost));
                    bg = static_cast<uint8_t>(std::min(255.0f, bg + 55.0f * boost));
                    bb = static_cast<uint8_t>(std::min(255.0f, bb + 18.0f * boost));
                }
                row[x / sDiv] = blendPx(row[x / sDiv], br, bg, bb, cov);
                continue;
            }
            if (divDist < divHalfW) {
                const bool brightSide = (vFrac < 0.5f);
                uint8_t dr = brightSide ? 232 : 164;
                uint8_t dg = brightSide ? 198 : 130;
                uint8_t db = brightSide ? 110 : 58;
                if (divDist > divHalfW - 0.6f) { dr = 52; dg = 38; db = 18; }
                row[x / sDiv] = blendPx(row[x / sDiv], dr, dg, db, cov);
                continue;
            }

            uint8_t fr = 0, fg = 0, fb = 0;
            if (side == 1) {
                if (enabled) {
                    // Rich emerald green gradient for Adicionar
                    fr = static_cast<uint8_t>(38.0f * (1.0f - vFrac) + 14.0f * vFrac);
                    fg = static_cast<uint8_t>(164.0f * (1.0f - vFrac) + 86.0f * vFrac);
                    fb = static_cast<uint8_t>(92.0f * (1.0f - vFrac) + 48.0f * vFrac);
                } else {
                    fr = static_cast<uint8_t>(32.0f * (1.0f - vFrac) + 18.0f * vFrac);
                    fg = static_cast<uint8_t>(46.0f * (1.0f - vFrac) + 28.0f * vFrac);
                    fb = static_cast<uint8_t>(40.0f * (1.0f - vFrac) + 24.0f * vFrac);
                }
            } else {
                if (enabled) {
                    // Rich crimson red gradient for Remover
                    fr = static_cast<uint8_t>(196.0f * (1.0f - vFrac) + 114.0f * vFrac);
                    fg = static_cast<uint8_t>(42.0f * (1.0f - vFrac) + 16.0f * vFrac);
                    fb = static_cast<uint8_t>(46.0f * (1.0f - vFrac) + 22.0f * vFrac);
                } else if (neutralDisabled) {
                    fr = static_cast<uint8_t>(56.0f * (1.0f - vFrac) + 30.0f * vFrac);
                    fg = fr;
                    fb = fr;
                } else {
                    fr = static_cast<uint8_t>(48.0f * (1.0f - vFrac) + 28.0f * vFrac);
                    fg = static_cast<uint8_t>(32.0f * (1.0f - vFrac) + 20.0f * vFrac);
                    fb = static_cast<uint8_t>(34.0f * (1.0f - vFrac) + 22.0f * vFrac);
                }
            }
            if (enabled && vFrac < 0.38f) {
                const float gloss = (0.38f - vFrac) / 0.38f * 0.24f;
                fr = static_cast<uint8_t>(std::min(255.0f, fr + (255.0f - fr) * gloss));
                fg = static_cast<uint8_t>(std::min(255.0f, fg + (255.0f - fg) * gloss));
                fb = static_cast<uint8_t>(std::min(255.0f, fb + (255.0f - fb) * gloss));
            }
            if (dOuter < borderW + 2.0f) {
                fr = static_cast<uint8_t>(fr * 0.74f);
                fg = static_cast<uint8_t>(fg * 0.74f);
                fb = static_cast<uint8_t>(fb * 0.74f);
            }
            if (isFoc && (dOuter < borderW + 3.0f || divDist < divHalfW + 2.6f)) {
                const float gA = 0.75f + 0.25f * pulse;
                fr = static_cast<uint8_t>(fr * (1.0f - gA) + 253.0f * gA);
                fg = static_cast<uint8_t>(fg * (1.0f - gA) + 224.0f * gA);
                fb = static_cast<uint8_t>(fb * (1.0f - gA) + 71.0f * gA);
            }
            row[x / sDiv] = blendPx(row[x / sDiv], fr, fg, fb, cov);
        }
    }

    const int ty = fonts.bold.centeredY(r.y, r.h, fontSize);
    const int lCx = r.x + r.w / 4;
    const int rCx = r.x + (r.w * 3) / 4;
    const int lw = fonts.bold.measure(leftLbl, fontSize);
    const int rw = fonts.bold.measure(rightLbl, fontSize);
    fonts.bold.draw(canvas, leftLbl, lCx - lw / 2, ty, fontSize,
                    leftEnabled ? ui::rgba(255, 252, 240) : ui::rgba(148, 160, 156));
    fonts.bold.draw(canvas, rightLbl, rCx - rw / 2, ty, fontSize,
                    rightEnabled ? ui::rgba(255, 252, 240) :
                    (neutralDisabled ? ui::rgba(166, 166, 166) : ui::rgba(164, 148, 152)));

    const int cy = r.y + r.h / 2;
    canvas.fillCircle(static_cast<float>(r.x + 6), static_cast<float>(cy), 3.0f, ui::rgba(252, 232, 156, 245));
    canvas.fillCircle(static_cast<float>(r.x + r.w - 6), static_cast<float>(cy), 3.0f, ui::rgba(252, 232, 156, 245));
}

// Unified 70% / 30% Sculpted Split Ribbon for Album Inspector:
// Left 70% = "Inspecionar em Tela Cheia" (sapphire-navy), Right 30% = "Vender (+X [Coin])" (golden-yellow with 3s hold-fill!)
void drawAlbumInspectSellSplit(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect r,
                               const std::string& leftLbl, int sellGoldVal,
                               bool leftEnabled, bool rightEnabled,
                               int focusSide, float holdFrac, float nowSec) {
    if (r.w < 180 || r.h < 34) return;
    const float tipW = 8.0f;
    const float slant = 12.0f;
    const float halfH = static_cast<float>(r.h) * 0.5f;
    const float splitX = static_cast<float>(r.x) + static_cast<float>(r.w) * 0.70f;
    const float holdClamped = std::clamp(holdFrac, 0.0f, 1.0f);

    auto blendPx = [](uint32_t dst, uint8_t sr, uint8_t sg, uint8_t sb, float alpha) -> uint32_t {
        if (alpha <= 0.001f) return dst;
        if (alpha >= 0.999f) return (0xFFu << 24) | (uint32_t(sb) << 16) | (uint32_t(sg) << 8) | uint32_t(sr);
        const uint32_t dr = (dst >> 0) & 0xFFu;
        const uint32_t dg = (dst >> 8) & 0xFFu;
        const uint32_t db = (dst >> 16) & 0xFFu;
        const float inv = 1.0f - alpha;
        const uint32_t rr = static_cast<uint32_t>(sr * alpha + dr * inv);
        const uint32_t rg = static_cast<uint32_t>(sg * alpha + dg * inv);
        const uint32_t rb = static_cast<uint32_t>(sb * alpha + db * inv);
        return (0xFFu << 24) | (rb << 16) | (rg << 8) | rr;
    };

    const int sDiv = canvas.scaleDiv();
    const int bw = canvas.bufferWidth();
    const int bh = canvas.bufferHeight();
    const int cw = canvas.width();
    const int ch = canvas.height();
    uint32_t* px = canvas.data();
    const float borderW = 3.0f;
    const float divHalfW = 1.7f;
    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.0f);

    // Drop shadow
    const int shY0 = std::max(0, r.y + 3);
    const int shY1 = std::min(ch, r.y + r.h + 6);
    const int shX0 = std::max(0, r.x - 2);
    const int shX1 = std::min(cw, r.x + r.w + 4);
    for (int y = shY0; y < shY1; y += sDiv) {
        const float ly = static_cast<float>(y - (r.y + 3));
        const float tTip = std::clamp(std::abs(ly - halfH) / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);
        for (int x = shX0; x < shX1; x += sDiv) {
            const float fx = static_cast<float>(x);
            if (fx < leftEdge - 2.0f || fx > rightEdge + 2.0f) continue;
            const float edgeD = std::min({fx - (leftEdge - 2.0f), (rightEdge + 2.0f) - fx,
                                          static_cast<float>(shY1 - y), static_cast<float>(y - shY0 + 1)});
            row[x / sDiv] = blendPx(row[x / sDiv], 0, 0, 0, std::clamp(edgeD * 0.25f, 0.0f, 0.45f));
        }
    }

    const int y0 = std::max(0, r.y);
    const int y1 = std::min(ch, r.y + r.h);
    const int x0 = std::max(0, r.x);
    const int x1 = std::min(cw, r.x + r.w);
    for (int y = y0; y < y1; y += sDiv) {
        const float ly = static_cast<float>(y - r.y) + 0.5f;
        const float vFrac = ly / static_cast<float>(r.h);
        const float tTip = std::clamp(std::abs(ly - halfH) / halfH, 0.0f, 1.0f);
        const float leftEdge = static_cast<float>(r.x) + tTip * tipW;
        const float rightEdge = static_cast<float>(r.x + r.w) - tTip * tipW;
        const float divX = splitX + (0.5f - vFrac) * slant;
        const float rightSpan = std::max(1.0f, rightEdge - divX);
        const int by = y / sDiv;
        if (by < 0 || by >= bh) continue;
        uint32_t* row = px + static_cast<size_t>(by) * static_cast<size_t>(bw);

        for (int x = x0; x < x1; x += sDiv) {
            const float fx = static_cast<float>(x) + 0.5f;
            const float dOuter = std::min({(fx - leftEdge) * 0.80f, (rightEdge - fx) * 0.80f, ly, static_cast<float>(r.h) - ly});
            if (dOuter <= 0.0f) continue;
            const float cov = std::clamp(dOuter, 0.0f, 1.0f);
            const float divDist = std::abs(fx - divX) * 0.94f;
            const int side = (fx < divX) ? 1 : 2;
            const bool enabled = (side == 1) ? leftEnabled : rightEnabled;
            const bool isFoc = (focusSide == side);

            if (dOuter < borderW) {
                uint8_t br = 196, bg = 158, bb = 76;
                if (dOuter < 1.05f) { br = 54; bg = 38; bb = 18; }
                else if (vFrac < 0.45f) { br = 242; bg = 212; bb = 128; }
                else { br = 158; bg = 120; bb = 50; }
                if (isFoc || (side == 2 && holdClamped > 0.01f)) {
                    const float boost = 0.65f + 0.35f * pulse;
                    br = static_cast<uint8_t>(std::min(255.0f, br + 55.0f * boost));
                    bg = static_cast<uint8_t>(std::min(255.0f, bg + 55.0f * boost));
                    bb = static_cast<uint8_t>(std::min(255.0f, bb + 18.0f * boost));
                }
                row[x / sDiv] = blendPx(row[x / sDiv], br, bg, bb, cov);
                continue;
            }
            if (divDist < divHalfW) {
                const bool brightSide = (vFrac < 0.5f);
                uint8_t dr = brightSide ? 232 : 164;
                uint8_t dg = brightSide ? 198 : 130;
                uint8_t db = brightSide ? 110 : 58;
                if (divDist > divHalfW - 0.6f) { dr = 52; dg = 38; db = 18; }
                row[x / sDiv] = blendPx(row[x / sDiv], dr, dg, db, cov);
                continue;
            }

            uint8_t fr = 0, fg = 0, fb = 0;
            if (side == 1) {
                if (enabled) {
                    // Rich royal sapphire gradient for Inspect Fullscreen
                    fr = static_cast<uint8_t>(36.0f * (1.0f - vFrac) + 18.0f * vFrac);
                    fg = static_cast<uint8_t>(74.0f * (1.0f - vFrac) + 40.0f * vFrac);
                    fb = static_cast<uint8_t>(142.0f * (1.0f - vFrac) + 84.0f * vFrac);
                } else {
                    fr = static_cast<uint8_t>(34.0f * (1.0f - vFrac) + 20.0f * vFrac);
                    fg = static_cast<uint8_t>(38.0f * (1.0f - vFrac) + 24.0f * vFrac);
                    fb = static_cast<uint8_t>(48.0f * (1.0f - vFrac) + 30.0f * vFrac);
                }
            } else {
                if (enabled) {
                    const float rxFrac = (fx - divX) / rightSpan;
                    if (holdClamped > 0.005f && rxFrac <= holdClamped) {
                        // Vivid blazing molten-gold charge fill while holding for 3s!
                        fr = static_cast<uint8_t>(255.0f * (1.0f - vFrac) + 236.0f * vFrac);
                        fg = static_cast<uint8_t>(224.0f * (1.0f - vFrac) + 158.0f * vFrac);
                        fb = static_cast<uint8_t>(52.0f * (1.0f - vFrac) + 14.0f * vFrac);
                        if (std::abs(rxFrac - holdClamped) < 0.04f) {
                            fr = 255; fg = 250; fb = 190;
                        }
                    } else {
                        // Warm golden-amber base for Vender
                        fr = static_cast<uint8_t>(192.0f * (1.0f - vFrac) + 132.0f * vFrac);
                        fg = static_cast<uint8_t>(142.0f * (1.0f - vFrac) + 84.0f * vFrac);
                        fb = static_cast<uint8_t>(28.0f * (1.0f - vFrac) + 14.0f * vFrac);
                    }
                } else {
                    fr = static_cast<uint8_t>(44.0f * (1.0f - vFrac) + 26.0f * vFrac);
                    fg = static_cast<uint8_t>(40.0f * (1.0f - vFrac) + 24.0f * vFrac);
                    fb = static_cast<uint8_t>(34.0f * (1.0f - vFrac) + 20.0f * vFrac);
                }
            }
            if (enabled && vFrac < 0.38f) {
                const float gloss = (0.38f - vFrac) / 0.38f * 0.24f;
                fr = static_cast<uint8_t>(std::min(255.0f, fr + (255.0f - fr) * gloss));
                fg = static_cast<uint8_t>(std::min(255.0f, fg + (255.0f - fg) * gloss));
                fb = static_cast<uint8_t>(std::min(255.0f, fb + (255.0f - fb) * gloss));
            }
            if (dOuter < borderW + 2.0f) {
                fr = static_cast<uint8_t>(fr * 0.74f);
                fg = static_cast<uint8_t>(fg * 0.74f);
                fb = static_cast<uint8_t>(fb * 0.74f);
            }
            if (isFoc && (dOuter < borderW + 3.0f || divDist < divHalfW + 2.6f)) {
                const float gA = 0.75f + 0.25f * pulse;
                fr = static_cast<uint8_t>(fr * (1.0f - gA) + 253.0f * gA);
                fg = static_cast<uint8_t>(fg * (1.0f - gA) + 224.0f * gA);
                fb = static_cast<uint8_t>(fb * (1.0f - gA) + 71.0f * gA);
            }
            row[x / sDiv] = blendPx(row[x / sDiv], fr, fg, fb, cov);
        }
    }

    // Left 70% label
    const int leftW = static_cast<int>(splitX) - r.x;
    const int lCx = r.x + leftW / 2;
    const int lw = std::min(leftW - 24, fonts.bold.measure(leftLbl, 15));
    fonts.bold.drawTruncated(canvas, leftLbl, lCx - lw / 2, fonts.bold.centeredY(r.y, r.h, 15), 15, leftW - 24,
                             leftEnabled ? ui::rgba(255, 252, 240) : ui::rgba(148, 160, 174));

    // Right 30% label ("Vender" + "(+X [Gold Coin])" or hold countdown / locked)
    const int rightX0 = static_cast<int>(splitX) + 4;
    const int rightW = (r.x + r.w) - rightX0 - 6;
    const int rCx = rightX0 + rightW / 2;
    if (rightEnabled) {
        const ui::Color darkShadow = ui::rgba(36, 20, 4, 220);
        const ui::Color sellFg = (holdClamped > 0.35f) ? ui::rgba(32, 18, 4) : ui::rgba(255, 252, 236);
        const std::string topTxt = (holdClamped > 0.01f) ? std::string(tcgText("Segure...")) : std::string(tcgText("Vender"));
        const int tw1 = fonts.bold.measure(topTxt, 13);
        if (holdClamped <= 0.35f) {
            fonts.bold.draw(canvas, topTxt, rCx - tw1 / 2 + 1, r.y + 10, 13, darkShadow);
        }
        fonts.bold.draw(canvas, topTxt, rCx - tw1 / 2, r.y + 9, 13, sellFg);

        const std::string valTxt = "(+" + fmtDots(sellGoldVal);
        const std::string closeTxt = ")";
        const int valW = fonts.bold.measure(valTxt, 13);
        const int closeW = fonts.bold.measure(closeTxt, 13);
        const ui::Image* coin = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin18);
        const int coinW = (coin && coin->w > 0) ? coin->w : 0;
        const int totW = valW + (coinW > 0 ? 2 + coinW : 0) + closeW;
        const int sx = rCx - totW / 2;
        const int y2 = r.y + 29;
        if (holdClamped <= 0.35f) {
            fonts.bold.draw(canvas, valTxt, sx + 1, y2 + 1, 13, darkShadow);
        }
        fonts.bold.draw(canvas, valTxt, sx, y2, 13, sellFg);
        if (coin && coin->w > 0) {
            canvas.drawImage(*coin, sx + valW + 2, y2 - 1);
        }
        if (holdClamped <= 0.35f) {
            fonts.bold.draw(canvas, closeTxt, sx + valW + (coinW > 0 ? 2 + coinW : 0) + 1, y2 + 1, 13, darkShadow);
        }
        fonts.bold.draw(canvas, closeTxt, sx + valW + (coinW > 0 ? 2 + coinW : 0), y2, 13, sellFg);
    } else {
        const std::string lockTxt = tcgText("Vender");
        const int lw2 = fonts.bold.measure(lockTxt, 13);
        fonts.bold.draw(canvas, lockTxt, rCx - lw2 / 2, fonts.bold.centeredY(r.y, r.h, 13), 13, ui::rgba(142, 136, 128));
    }

    const int cy = r.y + r.h / 2;
    canvas.fillCircle(static_cast<float>(r.x + 6), static_cast<float>(cy), 3.0f, ui::rgba(252, 232, 156, 245));
    canvas.fillCircle(static_cast<float>(r.x + r.w - 6), static_cast<float>(cy), 3.0f, ui::rgba(252, 232, 156, 245));
}

// Quadratic Bezier point helper for Duel Targeting Arrows (never flips arrowhead upside-down!)
void duelArrowControlPoint(float sx, float sy, float tx, float ty, float& cpx, float& cpy) {
    const float dx = tx - sx;
    const float dy = ty - sy;
    const float bowX = (std::abs(dx) < 80.0f) ? ((sx <= 960.0f) ? -32.0f : 32.0f) : (-dx * 0.08f);
    cpx = (sx + tx) * 0.5f + bowX;
    cpy = (sy + ty) * 0.5f - std::clamp(std::abs(dx) * 0.08f, 0.0f, 34.0f);
    if (dy < -40.0f) {
        // Attacking upward toward enemy row/hero: keep control point BELOW target so arrowhead points cleanly UP!
        cpy = std::max(cpy, ty + 48.0f);
    }
}

bool pointNearDuelArrow(int px, int py, float sx, float sy, float tx, float ty, float maxDist = 26.0f) {
    float cpx = 0.0f, cpy = 0.0f;
    duelArrowControlPoint(sx, sy, tx, ty, cpx, cpy);
    const float maxD2 = maxDist * maxDist;
    for (int i = 0; i <= 18; ++i) {
        const float t = static_cast<float>(i) / 18.0f;
        const float u = 1.0f - t;
        const float bx = u * u * sx + 2.0f * u * t * cpx + t * t * tx;
        const float by = u * u * sy + 2.0f * u * t * cpy + t * t * ty;
        const float ddx = static_cast<float>(px) - bx;
        const float ddy = static_cast<float>(py) - by;
        if (ddx * ddx + ddy * ddy <= maxD2) return true;
    }
    return false;
}

void drawDuelTargetArrow(ui::Canvas& canvas, float sx, float sy, float tx, float ty,
                         bool selected, bool isAttack, float nowSec) {
    float cpx = 0.0f, cpy = 0.0f;
    duelArrowControlPoint(sx, sy, tx, ty, cpx, cpy);
    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 8.0f);

    const ui::Color shadowCol = ui::rgba(8, 10, 16, selected ? 185 : 135);
    const ui::Color outerCol = selected
                                   ? (isAttack ? ui::rgba(255, 58, 78, 245) : ui::rgba(56, 224, 255, 245))
                                   : ui::rgba(234, 179, 54, 175);
    const ui::Color coreCol = selected
                                  ? ui::rgba(255, 248, 186, 255)
                                  : ui::rgba(254, 240, 170, 195);
    const float shaftW = selected ? (7.5f + pulse * 1.5f) : 4.5f;

    constexpr int kSteps = 20;
    float prevX = sx, prevY = sy;
    // Stop shaft slightly before tip so arrowhead sits cleanly on target
    float tipDx = tx - cpx;
    float tipDy = ty - cpy;
    const float tipLen = std::max(1.0f, std::sqrt(tipDx * tipDx + tipDy * tipDy));
    tipDx /= tipLen;
    tipDy /= tipLen;
    const float headLen = selected ? 26.0f : 19.0f;
    const float headHalfW = selected ? 15.0f : 11.0f;

    for (int i = 1; i <= kSteps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSteps) * 0.94f;
        const float u = 1.0f - t;
        const float bx = u * u * sx + 2.0f * u * t * cpx + t * t * tx;
        const float by = u * u * sy + 2.0f * u * t * cpy + t * t * ty;
        canvas.line(prevX + 2.0f, prevY + 3.0f, bx + 2.0f, by + 3.0f, shaftW + 3.0f, shadowCol);
        canvas.line(prevX, prevY, bx, by, shaftW, outerCol);
        canvas.line(prevX, prevY, bx, by, shaftW * 0.42f, coreCol);
        prevX = bx;
        prevY = by;
    }

    // Crisp Arrowhead pointing into (tx, ty)
    const float perpX = -tipDy;
    const float perpY = tipDx;
    const float baseX = tx - tipDx * headLen;
    const float baseY = ty - tipDy * headLen;
    const float wing1X = baseX + perpX * headHalfW;
    const float wing1Y = baseY + perpY * headHalfW;
    const float wing2X = baseX - perpX * headHalfW;
    const float wing2Y = baseY - perpY * headHalfW;
    // Fill arrowhead with fan lines for crisp solid triangle on Canvas
    for (int f = 0; f <= 8; ++f) {
        const float k = static_cast<float>(f) / 8.0f;
        const float bx = wing1X * (1.0f - k) + wing2X * k;
        const float by = wing1Y * (1.0f - k) + wing2Y * k;
        canvas.line(tx + 2.0f, ty + 3.0f, bx + 2.0f, by + 3.0f, 3.5f, shadowCol);
    }
    for (int f = 0; f <= 8; ++f) {
        const float k = static_cast<float>(f) / 8.0f;
        const float bx = wing1X * (1.0f - k) + wing2X * k;
        const float by = wing1Y * (1.0f - k) + wing2Y * k;
        canvas.line(tx, ty, bx, by, 3.2f, outerCol);
    }
    canvas.line(tx, ty, wing1X, wing1Y, 2.2f, coreCol);
    canvas.line(tx, ty, wing2X, wing2Y, 2.2f, coreCol);

    // Source anchor dot & destination target reticle
    canvas.fillCircle(sx, sy, selected ? 7.5f : 5.5f, outerCol);
    canvas.fillCircle(sx, sy, selected ? 3.5f : 2.5f, coreCol);
    canvas.strokeCircle(tx, ty, selected ? (20.0f + pulse * 4.0f) : 14.0f, selected ? 3.0f : 2.0f, outerCol);
    if (selected) {
        canvas.strokeCircle(tx, ty, 11.0f, 1.8f, coreCol);
    }
}

void drawRarityGemBadge(ui::Canvas& canvas, const ui::Fonts& fonts, int x, int y, TcgRarity rarity) {
    const char* letter = "C";
    ui::Color bg = ui::rgba(164, 176, 194, 245);
    switch (rarity) {
        case TcgRarity::Legendary: letter = "L"; bg = ui::rgba(245, 158, 11, 248); break;
        case TcgRarity::Epic:      letter = "E"; bg = ui::rgba(176, 98, 255, 248); break;
        case TcgRarity::Rare:      letter = "R"; bg = ui::rgba(72, 148, 255, 248); break;
        case TcgRarity::Uncommon:  letter = "I"; bg = ui::rgba(46, 204, 113, 248); break;
        case TcgRarity::Common:    letter = "C"; bg = ui::rgba(164, 176, 194, 245); break;
    }
    const ui::Rect r{x, y, 20, 18};
    canvas.fillRect(r, bg, 5);
    canvas.strokeRect(r, ui::rgba(255, 255, 255, 175), 1, 5);
    fonts.bold.draw(canvas, letter, r.x + (r.w - fonts.bold.measure(letter, 11)) / 2,
                    fonts.bold.centeredY(r.y, r.h, 11), 11, ui::rgba(16, 14, 22));
}

struct KeywordExplanation {
    std::string title;
    std::string desc;
};

KeywordExplanation explainPrimaryKeyword(const TcgCardDef& def, uint32_t extraKw = 0) {
    const uint32_t kw = def.effectiveKeywords() | extraKw;
    const bool hasOnEnterExtra = (def.kind == TcgCardKind::Creature &&
                                  TcgEngine::isOnEnterEffect(def.effectId) &&
                                  def.effectId != TcgEffectId::OnEnterAttachFreeEnergy);
    if (kw == 0 && !hasOnEnterExtra) return {};
    std::string title;
    std::string desc;
    auto add = [&](const char* t, const char* d) {
        if (!title.empty()) title += " • ";
        title += t;
        if (!desc.empty()) desc += " ";
        desc += d;
    };
    if (kw & kKwGuard) {
        add(tcgText("GUARDIÃO"), tcgText("Obriga ataques inimigos (inclusive Furtivo) a atingirem este Guardião primeiro."));
    }
    if (kw & kKwRush) {
        add(tcgText("ÍMPETO"), tcgText("Pode atacar criaturas inimigas no mesmo turno em que entra em campo."));
    }
    if (kw & kKwPierce) {
        add(tcgText("PERFURAR"), tcgText("Ao destruir uma criatura em combate, o dano excedente atinge diretamente o PV do oponente."));
    }
    if (kw & kKwFreeze) {
        add(tcgText("CONGELAR"), tcgText("Congela por 1 turno qualquer criatura inimiga atingida em combate, impedindo-a de atacar."));
    }
    if (kw & kKwStealth) {
        add(tcgText("FURTIVO"), tcgText("Pode ignorar criaturas inimigas no campo e atacar diretamente o PV do oponente."));
    }
    if (kw & kKwLifesteal) {
        add(tcgText("DRENAR"), tcgText("Ao atacar, restaura o seu PV proporcionalmente ao dano causado."));
    }
    if (hasOnEnterExtra) {
        add(tcgText("AO ENTRAR (+1 ENERGIA)"),
            tcgText("Exige +1 Energia livre pronta na Reserva além do custo para ativar. Sem ela, entra sem o efeito."));
    }
    return {std::move(title), std::move(desc)};
}

void drawKeywordHintPopup(ui::Canvas& canvas,
                          const ui::Fonts& fonts,
                          ui::Rect pop,
                          const KeywordExplanation& kw,
                          uint32_t effKw,
                          bool compact43 = false) {
    if (kw.title.empty() || kw.desc.empty()) return;
    const int titlePx = compact43 ? 24 : 15;
    const int bodyPx = compact43 ? 21 : 13;
    const int lineStep = compact43 ? 27 : 19;
    const int maxLines = compact43 ? 5 : 3;
    const int footPx = compact43 ? 15 : 10;
    const int padX = compact43 ? 20 : 16;
    const auto wrapped = fonts.regular.wrap(kw.desc, bodyPx, pop.w - padX * 2, maxLines);
    const int headerH = compact43 ? 56 : 44;
    const int footerH = compact43 ? 30 : 22;
    const int neededH = headerH + static_cast<int>(wrapped.size()) * lineStep + footerH;
    if (neededH > pop.h) {
        pop.h = neededH;
        if (pop.y + pop.h > kH - 18) pop.y = std::max(18, kH - 18 - pop.h);
    }
    canvas.fillRect({pop.x + 6, pop.y + 8, pop.w, pop.h}, ui::rgba(0, 0, 0, 185), 14);
    canvas.fillRect(pop, ui::rgba(16, 22, 19, 250), 14);
    canvas.strokeRect(pop, ui::rgba(253, 224, 71, 240), 2, 14);
    if (effKw != 0) {
        const int tokSz = compact43 ? 38 : 28;
        drawTcgKeywordToken(canvas, pop.x + padX + tokSz / 2, pop.y + (compact43 ? 30 : 26), tokSz, effKw, false);
        fonts.bold.drawTruncated(canvas, kw.title, pop.x + padX + tokSz + 10, pop.y + (compact43 ? 18 : 17),
                                 titlePx, pop.w - padX * 2 - tokSz - 10, ui::rgba(253, 224, 71));
    } else {
        fonts.bold.drawTruncated(canvas, std::string("✦  ") + kw.title, pop.x + padX, pop.y + (compact43 ? 16 : 15),
                                 titlePx, pop.w - padX * 2, ui::rgba(253, 224, 71));
    }
    int ky = pop.y + headerH;
    for (const auto& ln : wrapped) {
        fonts.regular.draw(canvas, ln, pop.x + padX, ky, bodyPx, ui::rgba(248, 240, 220));
        ky += lineStep;
    }
    const char* togLbl = tcgText("L3: Ocultar dicas");
    const int tw = fonts.regular.measure(togLbl, footPx);
    fonts.regular.draw(canvas, togLbl, pop.x + pop.w - padX - tw, pop.y + pop.h - (compact43 ? 24 : 18),
                       footPx, ui::rgba(196, 178, 134, 215));
}

const char* cardKindFilterLabel(int kindFilter) {
    switch (kindFilter) {
        case 0: return tcgText("Tipo: Criaturas");
        case 1: return tcgText("Tipo: Magias");
        case 2: return tcgText("Tipo: Equip.");
        case 3: return tcgText("Tipo: Campos");
        case 4: return tcgText("Tipo: Armad.");
        case 5: return tcgText("Tipo: Energias");
        default: return tcgText("Tipo: Todos");
    }
}

const char* deckSortModeLabel(int sortMode) {
    switch (sortMode) {
        case 1: return tcgText("Ordem: ATK ↓");
        case 2: return tcgText("Ordem: Raridade");
        case 3: return tcgText("Ordem: A–Z");
        default: return tcgText("Ordem: Custo ↑");
    }
}

const char* albumSortModeLabel(int sortMode) {
    switch (sortMode) {
        case 1: return tcgText("Ordem: Raridade ↓");
        case 2: return tcgText("Ordem: ATK ↓");
        case 3: return tcgText("Ordem: Cópias ↓");
        default: return tcgText("Ordem: Set #01 ↑");
    }
}

struct GrimoireSceneArtCache {
    bool loaded = false;
    ui::Image strategistTable{};
    ui::Image openGrimoire{};
    ui::Image cardBackSmall{};
    ui::Image cardBackInsp{};
};

GrimoireSceneArtCache& grimoireSceneArtCache() {
    static GrimoireSceneArtCache cache;
    return cache;
}

const GrimoireSceneArtCache& grimoireSceneArt() {
    auto& cache = grimoireSceneArtCache();
    if (!cache.loaded) {
        cache.loaded = true;
        auto loadOne = [](const char* rel, ui::Image& dst, int tw = 0, int th = 0, bool forceOpaque = false) {
            std::string bytes;
            ui::Image tmp;
            if (fs::readFile(platform::assetDir() + "/" + rel, bytes) && ui::decodeImage(bytes, tmp)) {
                dst = (tw > 0 && th > 0 && (tmp.w != tw || tmp.h != th))
                          ? ui::coverResize(tmp, tw, th)
                          : std::move(tmp);
                if (forceOpaque) dst.opaque = true;
            }
        };
        loadOne("loft/tcg/deck_builder/scene_strategist_table.jpg", cache.strategistTable, 1920, 1080, true);
        loadOne("loft/tcg/album/scene_open_grimoire.jpg", cache.openGrimoire, 1920, 1080, true);
        loadOne("loft/tcg/card_back_astrolabe.png", cache.cardBackSmall, 180, 238);
        loadOne("loft/tcg/card_back_astrolabe.png", cache.cardBackInsp, 202, 278);
    }
    return cache;
}

ui::Rect resultButton(int choice) {
    if (kExpandedArena) return {kW / 2 + 22 + choice * 223, kH / 2 + 150, 223, 60};
    return {kW / 2 + (choice ? 20 : -250), 620, 230, 58};
}

ui::Rect trapChoiceButton(int count, int choice) {
    const bool single = kExpandedArena && count == 1;
    const int halfW = single ? 330 : (kExpandedArena ? 370 : 340);
    const int y = single ? 560 : (kExpandedArena ? 598 : 742);
    const int h = single ? 62 : 60;
    return {kW / 2 + (choice ? 0 : -halfW), y, halfW, h};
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
    supportOnly_ = false;
    boosterReturnToLoft_ = false;
    boosterReturnToTutorial_ = false;
    exitRequested_ = false;
    duelPaused_ = false;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    menuFocusIdx_ = 0;
    duelExpansion_ = {1, 0, 0};
    menuCarouselFocused_ = false;
    supportRequested_ = false;
    supportCheckoutUrl_.clear();
    supportCheckoutRef_.clear();
    supportAmountOpen_ = false;
    supportFocusItem_ = 8;
    supportHoverBtn_ = -1;
    lobbyCarouselIdx_ = 0;
    carouselSlideRemaining_ = 0.0f;
    lobbyCarouselTimer_ = 0.0f;
    unavailableModalKind_ = 0;
    isPracticeMatch_ = false;
    practiceReturnScreen_ = TcgScreen::MainMenu;
    aiTierHoverAction_ = -1;
    if (onlineState_ != OnlineLobbyState::SearchingQueue && onlineState_ != OnlineLobbyState::ReadyCheck) {
        cancelOnlineLobbyWait(false);
        localSeat_ = 0;
        onlineMatchId_.clear();
        onlineAppliedSeq_ = 0;
        onlinePendingOutbox_.clear();
        onlineSettleSent_ = false;
        onlineSettleDone_ = false;
        onlineSettleFailed_ = false;
        onlineRewardCapReason_.clear();
        onlineSettleRetries_ = 0;
        onlineSettleRetryTimer_ = 0.0f;
    }
    syncTutorialCompletedFromProfile();
    if (!p2pRoomCode_.empty()) {
        setOnlineRoomCodeInput(p2pRoomCode_);
    }
    screen_ = TcgScreen::MainMenu;

    const auto& cat = TcgCatalog::shared();
    previewAllMode_ = enableCollectionPreview(cat, profile_);
    if (previewAllMode_) {
        showNotice(tcgText("Modo Revisão Ativo (100/100 liberadas só em memória — save intacto)!"), 4.5f);
    } else if (!beginVerifiedDuel && cat.ensureStarterDeckGranted(profile_)) {
        markProfileDirty();
        showNotice(tcgText("Deck Inicial 'Chama da Aurora' (30 cartas) recebido gratuitamente!"), 4.0f);
    }
}

void TcgUi::openSupportOnly(int currentGold, const std::string& playerName) {
    gold_ = currentGold;
    playerName_ = playerName.empty() ? tcgText("Jogador") : playerName;
    quickAlbumOnly_ = false;
    supportOnly_ = true;
    exitRequested_ = false;
    duelPaused_ = false;
    zoomMode_ = CardZoomMode::Off;
    unavailableModalKind_ = 0;
    supportRequested_ = false;
    supportCheckoutUrl_.clear();
    supportCheckoutRef_.clear();
    supportOpenedInBrowser_ = false;
    supportConfirmed_ = false;
    supportConfirmedDelta_ = 0;
    supportPollAccumSec_ = 0.0f;
    supportPollElapsedSec_ = 0.0f;
    supportAmountOpen_ = true;
    supportAmountMinor_ = supportPilotCheckout_ ? 100 : 1000;
    supportStepIndex_ = 0;
    supportFocusItem_ = 8;
    supportHoverBtn_ = -1;
    screen_ = TcgScreen::MainMenu;
}

void TcgUi::openQuickAlbumAndDeck(const TcgProfile& profile,
                                  int currentGold,
                                  const std::string& playerName) {
    profile_ = profile;
    gold_ = currentGold;
    playerName_ = playerName.empty() ? tcgText("Jogador") : playerName;
    quickAlbumOnly_ = true;
    supportOnly_ = false;
    exitRequested_ = false;
    duelPaused_ = false;
    unavailableModalKind_ = 0;

    openDeckBuilderScreen();
    const auto& cat = TcgCatalog::shared();
    previewAllMode_ = enableCollectionPreview(cat, profile_);
    if (previewAllMode_) {
        showNotice(tcgText("Modo Revisão Ativo (100/100 no Álbum sem alterar seu save)!"), 4.5f);
    } else if (!beginVerifiedDuel && cat.ensureStarterDeckGranted(profile_)) {
        markProfileDirty();
        showNotice(tcgText("Deck Inicial 'Chama da Aurora' (30 cartas) recebido!"), 3.5f);
    }
}

void TcgUi::openAiTierSelectScreen() {
    if (quickAlbumOnly_) return;
    screen_ = TcgScreen::AiTierSelect;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    aiTierHoverAction_ = -1;
    noticeText_.clear();
    noticeTimer_ = 0.0f;
}

void TcgUi::openOpponentSelectScreen() {
    if (quickAlbumOnly_) return;
    practiceReturnScreen_ = (screen_ == TcgScreen::AiTierSelect) ? TcgScreen::AiTierSelect : TcgScreen::MainMenu;
    screen_ = TcgScreen::OpponentSelect;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    opponentTierFilter_ = 0;
    opponentHoverAction_ = -1;
    const int targetOpp = std::clamp(static_cast<int>(selectedAiTier_) * 3, 0, kAiOpponentCount - 1);
    opponentFocusIdx_ = targetOpp;
    selectedOpponentIdx_ = targetOpp;
    clampOpponentSelection(buildFilteredOpponentIndices());
    noticeText_.clear();
    noticeTimer_ = 0.0f;
}

void TcgUi::setOnlineRoomCodeInput(const std::string& code) {
    onlinePinPad_.setCode(code);
}

void TcgUi::openOnlineLobbyScreen() {
    if (quickAlbumOnly_) return;
    if (!beginVerifiedDuel) TcgCatalog::shared().ensureStarterDeckGranted(profile_);
    // Preserve active Background Queue when re-entering OnlineLobby!
    if (onlineState_ != OnlineLobbyState::SearchingQueue && onlineState_ != OnlineLobbyState::ReadyCheck) {
        cancelOnlineLobbyWait(false);
    }
    screen_ = TcgScreen::OnlineLobby;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    onlineFocusBtn_ = 0;
    onlineHoverBtn_ = -1;
    onlineRankedTab_ = false;
    onlinePinModalOpen_ = (onlineState_ == OnlineLobbyState::WaitingRoom);
    onlinePinPad_.cursor = 0;
    onlinePinPad_.numpadFocus = 0;
    onlinePinPad_.editing = false;
    if (onlineState_ == OnlineLobbyState::Idle) {
        onlineStatusMsg_.clear();
    }
    if (!p2pRoomCode_.empty() && onlinePinPad_.code == "0000") {
        setOnlineRoomCodeInput(p2pRoomCode_);
    }
    noticeText_.clear();
    noticeTimer_ = 0.0f;
    requestOnlineLobbyStatus();
}

void TcgUi::requestOnlineLobbyStatus() {
    if (!onlinePvpEnabled_ || !onlinePvpAsyncRequest || onlinePollInFlight_) return;
    onlineLobbyStatusTimer_ = 3.5f;
    const uint64_t gen = onlineSessionGen_;
    auto req = json::Value::object();
    req.set("op", "status");
    if (!p2pRoomCode_.empty()) req.set("loftRoom", p2pRoomCode_);
    onlinePvpAsyncRequest(std::move(req), [this, gen](json::Value reply) {
        if (gen != onlineSessionGen_ || reply.isNull() || reply.has("error")) return;
        onlineLiveDuelists_ = static_cast<int>(reply["onlineDuelists"].asInt(onlineLiveDuelists_));
        onlineLiveQueueCount_ = static_cast<int>(reply["queueCount"].asInt(onlineLiveQueueCount_));
        onlineDirectPeers_.clear();
        if (reply["directPeers"].isArray()) {
            for (const auto& item : reply["directPeers"].items()) {
                OnlineDirectPeer peer{};
                peer.xuid = item["xuid"].str();
                peer.gamertag = item["gamertag"].str("Duelist");
                peer.relation = item["relation"].str("recent");
                if (!peer.xuid.empty()) onlineDirectPeers_.push_back(std::move(peer));
            }
        }
        if (reply["incomingInvite"].isObject()) {
            const auto& inv = reply["incomingInvite"];
            const std::string newId = inv["inviteId"].str();
            const bool isNew = !newId.empty() && newId != onlineIncomingInvite_.inviteId;
            onlineIncomingInvite_.active = !newId.empty();
            onlineIncomingInvite_.inviteId = newId;
            onlineIncomingInvite_.fromXuid = inv["fromXuid"].str();
            onlineIncomingInvite_.fromGamertag = inv["fromGamertag"].str("Duelista");
            onlineIncomingInvite_.matchId = inv["matchId"].str();
            onlineIncomingInvite_.roomCode = inv["roomCode"].str();
            onlineIncomingInvite_.remainingSec = static_cast<int>(inv["remainingSec"].asInt(30));
            if (isNew && screen_ != TcgScreen::DuelArena) {
                pendingAudio_.place = true;
                showNotice(onlineIncomingInvite_.fromGamertag +
                               tcgText(" convidou você para um Duelo TCG! Pressione [△] no Lobby Online para aceitar."),
                           5.0f);
            }
        } else {
            onlineIncomingInvite_ = OnlineIncomingInvite{};
        }
        if (reply["activeMatch"].isObject() && screen_ != TcgScreen::DuelArena) {
            handleOnlineMatchReply(reply["activeMatch"]);
        }
    });
}

bool TcgUi::buildSerializedActiveDeck(json::Value& outDeckArray, std::string& outError) const {
    const auto& cat = TcgCatalog::shared();
    if (profile_.decks.empty()) {
        outError = tcgText("Nenhum baralho encontrado.");
        return false;
    }
    const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    const TcgDeck& playerDeck = profile_.decks[static_cast<size_t>(dIdx)];
    if (!cat.validateDeck(playerDeck, profile_, outError)) {
        return false;
    }
    outDeckArray = json::Value::array();
    for (const auto& card : playerDeck.cards) {
        outDeckArray.push(card.cardId + (card.fullArt ? "@fullart" : card.foil ? "@foil" : ""));
    }
    return true;
}

void TcgUi::cycleOnlineActiveDeck(int step) {
    if (profile_.decks.empty() || onlineState_ != OnlineLobbyState::Idle) return;
    const int n = static_cast<int>(profile_.decks.size());
    profile_.activeDeckIdx = (std::clamp(profile_.activeDeckIdx, 0, n - 1) + (step >= 0 ? 1 : n - 1)) % n;
    markProfileDirty();
}

void TcgUi::cancelOnlineLobbyWait(bool notifyServer) {
    const OnlineLobbyState prev = onlineState_;
    const std::string prevRoomMatch = (prev == OnlineLobbyState::WaitingRoom || prev == OnlineLobbyState::ReadyCheck)
                                          ? onlineMatchId_
                                          : std::string{};
    ++onlineSessionGen_;
    onlineState_ = OnlineLobbyState::Idle;
    onlinePollInFlight_ = false;
    onlineWaitElapsedSec_ = 0.0f;
    onlinePollTimer_ = 0.0f;
    onlineCreatedRoomCode_.clear();
    onlineStatusMsg_.clear();
    onlineReadyOverlay_.reset();
    if (notifyServer &&
        (prev == OnlineLobbyState::SearchingQueue || prev == OnlineLobbyState::WaitingRoom || prev == OnlineLobbyState::ReadyCheck) &&
        onlinePvpEnabled_ && onlinePvpAsyncRequest) {
        auto req = json::Value::object();
        if (prev == OnlineLobbyState::ReadyCheck && !prevRoomMatch.empty()) {
            req.set("op", "decline_ready");
            req.set("matchId", prevRoomMatch);
        } else {
            req.set("op", "cancel_queue");
            if (!prevRoomMatch.empty()) req.set("matchId", prevRoomMatch);
        }
        onlinePvpAsyncRequest(std::move(req), {});
    }
}

void TcgUi::startCasualQueueSearch() {
    if (!onlinePvpEnabled_ || !onlinePvpAsyncRequest) {
        showNotice(tcgText("Conecte-se online ao PSBox Loft para jogar Partidas Online."), 3.6f);
        return;
    }
    json::Value deckArr;
    std::string err;
    if (!buildSerializedActiveDeck(deckArr, err)) {
        showNotice(tcgText("Deck inválido: ") + err, 3.8f);
        return;
    }
    cancelOnlineLobbyWait(false);
    onlineState_ = OnlineLobbyState::SearchingQueue;
    onlineWaitElapsedSec_ = 0.0f;
    onlinePollTimer_ = 1.15f;
    onlinePollInFlight_ = true;
    onlineStatusMsg_ = tcgText("Buscando oponente na Fila Casual...");
    const uint64_t gen = onlineSessionGen_;
    auto req = json::Value::object();
    req.set("op", "queue");
    req.set("mode", "casual");
    req.set("readyCheck", true);
    if (!p2pRoomCode_.empty()) req.set("loftRoom", p2pRoomCode_);
    req.set("deck", std::move(deckArr));
    onlinePvpAsyncRequest(std::move(req), [this, gen](json::Value reply) {
        if (gen != onlineSessionGen_) return;
        onlinePollInFlight_ = false;
        handleOnlineMatchReply(reply);
    });
}

void TcgUi::createOnlinePrivateRoom(const std::string& targetXuid) {
    if (!onlinePvpEnabled_ || !onlinePvpAsyncRequest) {
        showNotice(tcgText("Conecte-se online ao PSBox Loft para criar uma Sala Privada."), 3.6f);
        return;
    }
    json::Value deckArr;
    std::string err;
    if (!buildSerializedActiveDeck(deckArr, err)) {
        showNotice(tcgText("Deck inválido: ") + err, 3.8f);
        return;
    }
    cancelOnlineLobbyWait(false);
    onlineState_ = OnlineLobbyState::WaitingRoom;
    onlineWaitElapsedSec_ = 0.0f;
    onlinePollTimer_ = 1.25f;
    onlinePollInFlight_ = true;
    onlineStatusMsg_ = tcgText("Criando sala privada (PIN 4 dígitos)...");
    const uint64_t gen = onlineSessionGen_;
    auto req = json::Value::object();
    req.set("op", "create_room");
    req.set("deck", std::move(deckArr));
    if (!p2pRoomCode_.empty()) req.set("loftRoom", p2pRoomCode_);
    if (!targetXuid.empty()) req.set("targetXuid", targetXuid);
    onlinePvpAsyncRequest(std::move(req), [this, gen, invited = !targetXuid.empty()](json::Value reply) {
        if (gen != onlineSessionGen_) return;
        onlinePollInFlight_ = false;
        handleOnlineMatchReply(reply);
        if (invited && onlineState_ == OnlineLobbyState::WaitingRoom) {
            showNotice(tcgText("Convite enviado! Aguardando seu amigo aceitar..."), 3.6f);
        }
    });
}

void TcgUi::joinOnlinePrivateRoom(const std::string& codeOverride) {
    if (!onlinePvpEnabled_ || !onlinePvpAsyncRequest) {
        showNotice(tcgText("Conecte-se online ao PSBox Loft para entrar em uma Sala Privada."), 3.6f);
        return;
    }
    const std::string targetCode = codeOverride.empty() ? onlinePinPad_.code : codeOverride;
    if (targetCode.size() != 4 && targetCode.size() != 6) {
        showNotice(tcgText("Informe o PIN de 4 dígitos da sala."), 3.0f);
        return;
    }
    json::Value deckArr;
    std::string err;
    if (!buildSerializedActiveDeck(deckArr, err)) {
        showNotice(tcgText("Deck inválido: ") + err, 3.8f);
        return;
    }
    cancelOnlineLobbyWait(false);
    onlineIncomingInvite_ = OnlineIncomingInvite{};
    onlineState_ = OnlineLobbyState::JoiningRoom;
    onlinePollInFlight_ = true;
    onlineStatusMsg_ = tcgText("Entrando na sala ") + targetCode + "...";
    const uint64_t gen = onlineSessionGen_;
    auto req = json::Value::object();
    req.set("op", "join_room");
    req.set("roomCode", targetCode);
    req.set("deck", std::move(deckArr));
    onlinePvpAsyncRequest(std::move(req), [this, gen](json::Value reply) {
        if (gen != onlineSessionGen_) return;
        onlinePollInFlight_ = false;
        handleOnlineMatchReply(reply);
    });
}

void TcgUi::respondOnlineReadyCheck(bool accept) {
    if (onlineState_ != OnlineLobbyState::ReadyCheck || onlineMatchId_.empty() || !onlinePvpAsyncRequest) {
        cancelOnlineLobbyWait(true);
        return;
    }
    if (!accept) {
        cancelOnlineLobbyWait(true);
        showNotice(tcgText("Partida recusada. Busca encerrada."), 2.8f);
        return;
    }
    if (onlineReadyOverlay_.myReady) return;
    onlineReadyOverlay_.myReady = true;
    pendingAudio_.place = true;
    const uint64_t gen = onlineSessionGen_;
    const std::string mid = onlineMatchId_;
    auto req = json::Value::object();
    req.set("op", "ready");
    req.set("matchId", mid);
    onlinePvpAsyncRequest(std::move(req), [this, gen, mid](json::Value reply) {
        if (gen != onlineSessionGen_ || mid != onlineMatchId_) return;
        handleOnlineMatchReply(reply);
    });
}

void TcgUi::toggleOnlineMuteTraps() {
    if (!engine_.isPvpDuel() || engine_.isGameOver()) return;
    onlineMuteTraps_ = !onlineMuteTraps_;
    showNotice(onlineMuteTraps_
                   ? tcgText("Armadilhas silenciadas [L2]: o jogo não pausará para esconder seu blefe.")
                   : tcgText("Armadilhas em modo Automático [L2]: você será perguntado ao ativar (15s)."),
               2.8f);
    if (!onlineMatchId_.empty() && onlinePvpAsyncRequest) {
        const uint64_t gen = onlineSessionGen_;
        const std::string mid = onlineMatchId_;
        auto req = json::Value::object();
        req.set("op", "set_trap_mode");
        req.set("matchId", mid);
        req.set("muteTraps", onlineMuteTraps_);
        req.set("afterSeq", onlineAppliedSeq_);
        onlinePvpAsyncRequest(std::move(req), [this, gen, mid](json::Value reply) {
            if (gen != onlineSessionGen_ || mid != onlineMatchId_) return;
            handleOnlineMatchReply(reply);
        });
    }
}

void TcgUi::requestOnlineRematch() {
    if (!engine_.isPvpDuel() || !engine_.isGameOver()) return;
    if (onlineMatchId_.empty() || !onlinePvpAsyncRequest) {
        openOnlineLobbyScreen();
        return;
    }
    if (onlineMyRematch_) return;
    json::Value deckArr;
    std::string err;
    if (!buildSerializedActiveDeck(deckArr, err)) {
        showNotice(tcgText("Deck inválido: ") + err, 3.4f);
        return;
    }
    onlineMyRematch_ = true;
    pendingAudio_.place = true;
    const uint64_t gen = onlineSessionGen_;
    const std::string mid = onlineMatchId_;
    auto req = json::Value::object();
    req.set("op", "rematch");
    req.set("matchId", mid);
    req.set("deck", std::move(deckArr));
    onlinePvpAsyncRequest(std::move(req), [this, gen, mid](json::Value reply) {
        if (gen != onlineSessionGen_ || mid != onlineMatchId_) return;
        handleOnlineMatchReply(reply);
    });
}

bool TcgUi::startOnlinePvpDuel(const TcgDeck& p0Deck,
                               const TcgDeck& p1Deck,
                               const std::string& p0Name,
                               const std::string& p1Name,
                               uint32_t seed,
                               int localSeat,
                               const std::string& matchId,
                               const std::string& roomCode) {
    if (quickAlbumOnly_) return false;
    const auto& cat = TcgCatalog::shared();
    const int clampedSeat = (localSeat == 1) ? 1 : 0;
    if (!engine_.startPvpDuel(cat, p0Deck, p1Deck, p0Name, p1Name, seed)) {
        showNotice(tcgText("Erro ao iniciar duelo online."), 3.2f);
        return false;
    }
    ++onlineSessionGen_;
    onlineState_ = OnlineLobbyState::Idle;
    onlineFogOfWar_ = false;
    localSeat_ = clampedSeat;
    onlineMatchId_ = matchId;
    onlineCreatedRoomCode_ = roomCode;
    onlineAppliedSeq_ = 0;
    onlineReadyOverlay_.reset();
    onlineClockHud_.reset(45.0f, 150);
    onlineMuteTraps_ = false;
    onlineMyRematch_ = false;
    onlineOppRematch_ = false;
    onlinePostMatchPollSec_ = 0.0f;
    onlinePollTimer_ = 0.85f;
    onlinePollInFlight_ = false;
    onlineActInFlight_ = false;
    onlinePendingOutbox_.clear();
    onlineSettleSent_ = false;
    onlineSettleDone_ = false;
    onlineSettleFailed_ = false;
    onlineRewardCapReason_.clear();
    onlineSettleRetries_ = 0;
    onlineSettleRetryTimer_ = 0.0f;
    isPracticeMatch_ = false;
    recordingDuel_ = false;
    duelGoldAwarded_ = 0;
    tutorialLesson_ = -1;
    tutorialSteps_.clear();
    tutorialStepIdx_ = 0;
    tutorialAiStepIdx_ = 0;
    tutorialBoosterGrantedThisDuel_ = false;
    tutorialBoosterAlreadyClaimed_ = false;
    tutorialClaimFailed_ = false;
    pendingTutorialBoosterPulls_.clear();
    showDuelHistory_ = false;
    screen_ = TcgScreen::DuelArena;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    duelMode_ = DuelInputMode::BrowseHand;
    duelHandIdx_ = 0;
    duelBoardSlot_ = 0;
    duelTargetSlot_ = 0;
    pendingHandCardIdx_ = -1;
    energyChoiceIdx_ = 0;
    mulliganChoiceIdx_ = 0;
    trapChoiceBtn_ = 0;
    trapSelectedEligibleIdx_ = 0;
    duelHoverKind_ = DuelHoverKind::None;
    duelHoverSlot_ = -1;
    dragPressHandIdx_ = -1;
    draggingHandCard_ = false;
    dragAttackerSlot_ = -1;
    draggingAttacker_ = false;
    freeEnergyAttachMask_ = 0;
    tutorialLesson_ = -1;
    duelPaused_ = false;
    duelPauseIdx_ = 0;
    duelResultIdx_ = 0;
    duelResultRecorded_ = false;
    resetDuelVisualState();
    consumeEngineVisualEvents(true);
    return true;
}

bool TcgUi::startOnlineFogOfWarDuel(int localSeat,
                                    const std::vector<TcgCardVariantKey>& localInitialHand,
                                    int p0DeckCount,
                                    int p1DeckCount,
                                    int p0HandCount,
                                    int p1HandCount,
                                    const std::string& p0Name,
                                    const std::string& p1Name,
                                    const std::string& matchId,
                                    const std::string& roomCode) {
    if (quickAlbumOnly_) return false;
    const auto& cat = TcgCatalog::shared();
    const int clampedSeat = (localSeat == 1) ? 1 : 0;
    if (!engine_.startFogOfWarPvpDuel(cat, clampedSeat, localInitialHand,
                                      p0DeckCount, p1DeckCount, p0HandCount, p1HandCount,
                                      p0Name, p1Name)) {
        showNotice(tcgText("Erro ao sincronizar duelo online."), 3.2f);
        return false;
    }
    ++onlineSessionGen_;
    onlineState_ = OnlineLobbyState::Idle;
    onlineFogOfWar_ = true;
    localSeat_ = clampedSeat;
    onlineMatchId_ = matchId;
    onlineCreatedRoomCode_ = roomCode;
    onlineAppliedSeq_ = 0;
    onlineReadyOverlay_.reset();
    onlineClockHud_.reset(30.0f, 150);
    onlineMuteTraps_ = false;
    onlineMyRematch_ = false;
    onlineOppRematch_ = false;
    onlinePostMatchPollSec_ = 0.0f;
    onlinePollTimer_ = 0.85f;
    onlinePollInFlight_ = false;
    onlineActInFlight_ = false;
    onlinePendingOutbox_.clear();
    onlineSettleSent_ = false;
    onlineSettleDone_ = false;
    onlineSettleFailed_ = false;
    onlineRewardCapReason_.clear();
    onlineSettleRetries_ = 0;
    onlineSettleRetryTimer_ = 0.0f;
    isPracticeMatch_ = false;
    recordingDuel_ = false;
    duelGoldAwarded_ = 0;
    tutorialLesson_ = -1;
    tutorialSteps_.clear();
    tutorialStepIdx_ = 0;
    tutorialAiStepIdx_ = 0;
    tutorialBoosterGrantedThisDuel_ = false;
    tutorialBoosterAlreadyClaimed_ = false;
    tutorialClaimFailed_ = false;
    pendingTutorialBoosterPulls_.clear();
    showDuelHistory_ = false;
    screen_ = TcgScreen::DuelArena;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    duelMode_ = DuelInputMode::BrowseHand;
    duelHandIdx_ = 0;
    duelBoardSlot_ = 0;
    duelTargetSlot_ = 0;
    pendingHandCardIdx_ = -1;
    energyChoiceIdx_ = 0;
    mulliganChoiceIdx_ = 0;
    trapChoiceBtn_ = 0;
    trapSelectedEligibleIdx_ = 0;
    duelHoverKind_ = DuelHoverKind::None;
    duelHoverSlot_ = -1;
    dragPressHandIdx_ = -1;
    draggingHandCard_ = false;
    dragAttackerSlot_ = -1;
    draggingAttacker_ = false;
    freeEnergyAttachMask_ = 0;
    tutorialLesson_ = -1;
    duelPaused_ = false;
    duelPauseIdx_ = 0;
    duelResultIdx_ = 0;
    duelResultRecorded_ = false;
    resetDuelVisualState();
    consumeEngineVisualEvents(true);
    return true;
}

void TcgUi::handleOnlineMatchReply(const json::Value& reply) {
    if (reply.isNull() || reply.has("error")) {
        const int httpSt = static_cast<int>(reply["httpStatus"].asInt(0));
        const std::string err = reply["error"].str();
        if (screen_ != TcgScreen::DuelArena &&
            (onlineState_ == OnlineLobbyState::JoiningRoom || httpSt == 404 || httpSt == 409 || httpSt == 403 || err == "offline")) {
            onlineState_ = OnlineLobbyState::Idle;
            if (httpSt == 404) {
                showNotice(tcgText("Sala não encontrada ou expirada."), 3.6f);
            } else if (httpSt == 409) {
                showNotice(tcgText("Conflito de baralho ou partida. Verifique seu Deck Ativo."), 3.8f);
            } else if (err == "ranked_disabled" || httpSt == 403) {
                showNotice(tcgText("Fila Ranqueada estará disponível na Temporada 1."), 3.6f);
            } else {
                showNotice(tcgText("Sem resposta do servidor do Loft. Tente novamente."), 3.4f);
            }
            onlineStatusMsg_.clear();
        }
        return;
    }

    if (reply["onlineDuelists"].isNumber()) {
        onlineLiveDuelists_ = static_cast<int>(reply["onlineDuelists"].asInt(onlineLiveDuelists_));
    }
    if (reply["queueCount"].isNumber()) {
        onlineLiveQueueCount_ = static_cast<int>(reply["queueCount"].asInt(onlineLiveQueueCount_));
    }

    // Automatic Rematch transition when both players accepted on the Result screen!
    if (reply["rematchMatch"].isObject()) {
        handleOnlineMatchReply(reply["rematchMatch"]);
        return;
    }
    const std::string replyMid = reply["matchId"].str();
    const std::string st = reply["status"].str();
    if (screen_ == TcgScreen::DuelArena && engine_.isPvpDuel() && engine_.isGameOver() &&
        st == "active" && !replyMid.empty() && replyMid != onlineMatchId_) {
        // Direct response from op="rematch" returning the new active match!
        screen_ = TcgScreen::OnlineLobby;
    }

    if (st == "searching") {
        onlineState_ = OnlineLobbyState::SearchingQueue;
        onlineStatusMsg_ = tcgText("Buscando oponente na Fila Casual...");
        return;
    }
    if (st == "ready_check") {
        const bool wasReadyCheck = (onlineState_ == OnlineLobbyState::ReadyCheck);
        onlineState_ = OnlineLobbyState::ReadyCheck;
        onlinePinModalOpen_ = false;
        onlinePinPad_.editing = false;
        onlineMatchId_ = replyMid;
        const int seat = static_cast<int>(reply["seat"].asInt(0));
        localSeat_ = (seat == 1) ? 1 : 0;
        onlineReadyOverlay_.active = true;
        onlineReadyOverlay_.matchId = replyMid;
        onlineReadyOverlay_.opponentName = (localSeat_ == 0)
                                               ? reply["p1"]["gamertag"].str("Duelista")
                                               : reply["p0"]["gamertag"].str("Duelista");
        onlineReadyOverlay_.remainingSec = static_cast<float>(std::max<int64_t>(0, reply["readyRemainingSec"].asInt(10)));
        onlineReadyOverlay_.myReady = reply["myReady"].asBool(onlineReadyOverlay_.myReady);
        onlineReadyOverlay_.oppReady = reply["oppReady"].asBool(false);
        if (!wasReadyCheck) {
            onlineReadyOverlay_.focusBtn = 0;
            pendingAudio_.draw = true;
            pendingAudio_.place = true;
        }
        return;
    }
    if (st == "waiting") {
        onlineState_ = OnlineLobbyState::WaitingRoom;
        onlinePinModalOpen_ = true;
        onlinePinPad_.editing = false;
        onlineMatchId_ = replyMid;
        onlineCreatedRoomCode_ = reply["roomCode"].str();
        onlineStatusMsg_ = tcgText("Aguardando amigo entrar com o PIN...");
        return;
    }
    if (st == "cancelled") {
        const std::string finReason = reply["finishReason"].str();
        if (finReason == "ready_timeout" && onlineReadyOverlay_.myReady) {
            // Opponent went AFK on Ready Check -> server kept us at front of queue!
            onlineState_ = OnlineLobbyState::SearchingQueue;
            onlineReadyOverlay_.reset();
            showNotice(tcgText("O oponente não confirmou a partida. Retornando ao topo da fila!"), 3.6f);
            return;
        }
        onlineState_ = OnlineLobbyState::Idle;
        onlineCreatedRoomCode_.clear();
        onlineStatusMsg_.clear();
        onlineReadyOverlay_.reset();
        if (finReason == "ready_declined") {
            showNotice(tcgText("O oponente recusou a partida."), 3.0f);
        } else if (finReason == "ready_timeout") {
            showNotice(tcgText("Tempo de confirmação (10s) esgotado."), 3.0f);
        }
        return;
    }

    // Active or finished match response (during lobby pairing, auto-resume, rematch, or active DuelArena!)
    if ((st == "active" || st == "finished") &&
        (screen_ != TcgScreen::DuelArena || (!replyMid.empty() && replyMid != onlineMatchId_))) {
        if (!reply["p0"].isObject() || !reply["p1"].isObject()) return;
        const std::string n0 = reply["p0"]["gamertag"].str("Duelist 1");
        const std::string n1 = reply["p1"]["gamertag"].str("Duelist 2");
        const int seat = static_cast<int>(reply["seat"].asInt(0));
        const std::string rcode = reply["roomCode"].str();
        if (reply["myInitialHand"].isArray()) {
            std::vector<TcgCardVariantKey> myHand;
            for (const auto& item : reply["myInitialHand"].items()) {
                const std::string raw = item.str();
                const size_t sep = raw.find('@');
                const std::string cid = raw.substr(0, sep);
                const std::string var = (sep == std::string::npos) ? std::string{} : raw.substr(sep + 1);
                myHand.push_back({cid, var == "foil", var == "fullart"});
            }
            const int d0Cnt = static_cast<int>(reply["p0"]["initialDeckCount"].asInt(25));
            const int d1Cnt = static_cast<int>(reply["p1"]["initialDeckCount"].asInt(25));
            const int h0Cnt = static_cast<int>(reply["p0"]["initialHandCount"].asInt(5));
            const int h1Cnt = static_cast<int>(reply["p1"]["initialHandCount"].asInt(5));
            if (!startOnlineFogOfWarDuel(seat, myHand, d0Cnt, d1Cnt, h0Cnt, h1Cnt, n0, n1, replyMid, rcode)) {
                return;
            }
        } else {
            const TcgDeck d0 = parseOnlineDeckJson(reply["p0"]["deck"]);
            const TcgDeck d1 = parseOnlineDeckJson(reply["p1"]["deck"]);
            const uint32_t seed = static_cast<uint32_t>(reply["seed"].asInt(0x54434744));
            if (!startOnlinePvpDuel(d0, d1, n0, n1, seed, seat, replyMid, rcode)) {
                return;
            }
        }
    }

    if (screen_ == TcgScreen::DuelArena && engine_.isPvpDuel()) {
        if (reply["turnRemainingSec"].isNumber()) {
            onlineClockHud_.turnRemainingSec = static_cast<float>(std::max<int64_t>(0, reply["turnRemainingSec"].asInt(45)));
        }
        if (reply["myBankSec"].isNumber()) {
            onlineClockHud_.myBankSec = static_cast<int>(std::max<int64_t>(0, reply["myBankSec"].asInt(150)));
        }
        if (reply["oppBankSec"].isNumber()) {
            onlineClockHud_.oppBankSec = static_cast<int>(std::max<int64_t>(0, reply["oppBankSec"].asInt(150)));
        }
        if (reply["myTimeouts"].isNumber()) {
            onlineClockHud_.myTimeouts = static_cast<int>(reply["myTimeouts"].asInt(0));
        }
        onlineClockHud_.usingBank = reply["usingBank"].asBool(false);
        onlineClockHud_.inReactionWindow = reply["inTrapPrompt"].asBool(false);
        if (reply.has("muteTraps")) {
            onlineMuteTraps_ = reply["muteTraps"].asBool(onlineMuteTraps_);
        }
        onlineClockHud_.opponentReconnecting = reply["opponentReconnecting"].asBool(false);
        onlineClockHud_.opponentDisconnectRemSec = static_cast<int>(reply["opponentDisconnectRemainingSec"].asInt(20));
        onlineMyRematch_ = reply["myRematch"].asBool(onlineMyRematch_);
        onlineOppRematch_ = reply["oppRematch"].asBool(onlineOppRematch_);

        if (reply["actions"].isArray()) {
            for (const auto& item : reply["actions"].items()) {
                const int seq = static_cast<int>(item["seq"].asInt(-1));
                if (seq < onlineAppliedSeq_) continue;
                if (seq == onlineAppliedSeq_) {
                    TcgNetAction netAct{};
                    netAct.kind = item["kind"].str();
                    netAct.actor = static_cast<int>(item["actor"].asInt(0));
                    netAct.a = static_cast<int>(item["a"].asInt(-1));
                    netAct.b = static_cast<int>(item["b"].asInt(-1));
                    netAct.c = static_cast<int>(item["c"].asInt(-1));
                    if (item["opensTrap"].isNumber()) {
                        netAct.opensTrapOverride = static_cast<int>(item["opensTrap"].asInt(0));
                    }
                    if (item["spentFreeMask"].isNumber()) {
                        netAct.spentFreeMask = static_cast<uint64_t>(item["spentFreeMask"].asInt(0));
                    }
                    netAct.revealedCardKey = item["card"].str();
                    if (item["draws"].isArray()) {
                        for (const auto& dr : item["draws"].items()) {
                            netAct.draws.push_back({
                                static_cast<int>(dr["p"].asInt(0)),
                                dr["card"].str(),
                                dr["milled"].asBool(false),
                            });
                        }
                    }
                    engine_.applyNetAction(netAct);
                    ++onlineAppliedSeq_;
                    consumeEngineVisualEvents();
                    clampDuelSelection();
                    if (engine_.hasPendingTrapPrompt() && engine_.pendingTrapPrompt().trapOwner == localSeat_) {
                        trapChoiceBtn_ = 0;
                        trapSelectedEligibleIdx_ = 0;
                    }
                    checkAndAwardDuelResult();
                }
            }
        }
        if (st == "finished" && !engine_.isGameOver()) {
            const int winSeat = static_cast<int>(reply["winnerSeat"].asInt(-1));
            if (winSeat == 0 || winSeat == 1) {
                engine_.concede(1 - winSeat);
                const std::string finReason = reply["finishReason"].str();
                if (finReason == "disconnect") {
                    showNotice(winSeat == localSeat_
                                   ? tcgText("Vitória! O oponente desconectou da partida.")
                                   : tcgText("Conexão perdida com a partida (20s)."),
                               4.2f);
                } else if (finReason == "timeout") {
                    showNotice(winSeat == localSeat_
                                   ? tcgText("Vitória! O tempo do oponente esgotou.")
                                   : tcgText("Tempo esgotado na partida."),
                               4.0f);
                }
                checkAndAwardDuelResult();
            }
        }
        if (reply["settled"].asBool(false)) {
            onlineSettleDone_ = true;
            onlineSettleFailed_ = false;
            duelGoldAwarded_ = static_cast<int>(reply["rewardGold"].asInt(duelGoldAwarded_));
            if (reply["rewardCapReason"].isString()) {
                onlineRewardCapReason_ = reply["rewardCapReason"].str();
            }
        }
        if (engine_.isGameOver()) {
            sendOnlineSettleIfNeeded();
        }
    }
}

void TcgUi::flushOnlinePvpOutbox() {
    if (onlineActInFlight_ || onlinePendingOutbox_.empty() || onlineMatchId_.empty() || !onlinePvpAsyncRequest) {
        if (!onlineActInFlight_ && onlinePendingOutbox_.empty() && engine_.isPvpDuel() && engine_.isGameOver()) {
            sendOnlineSettleIfNeeded();
        }
        return;
    }
    const OnlinePendingNetAction front = onlinePendingOutbox_.front();
    onlineActInFlight_ = true;
    const uint64_t gen = onlineSessionGen_;
    const std::string mid = onlineMatchId_;

    auto actJson = json::Value::object();
    actJson.set("kind", front.action.kind);
    actJson.set("actor", front.action.actor);
    actJson.set("a", front.action.a);
    actJson.set("b", front.action.b);
    actJson.set("c", front.action.c);

    auto req = json::Value::object();
    req.set("op", "act");
    req.set("matchId", mid);
    req.set("seq", front.seq);
    req.set("afterSeq", onlineAppliedSeq_);
    req.set("action", std::move(actJson));

    onlinePvpAsyncRequest(std::move(req), [this, gen, mid, sentSeq = front.seq](json::Value reply) {
        if (gen != onlineSessionGen_ || mid != onlineMatchId_) return;
        onlineActInFlight_ = false;
        if (!reply.isNull() && !reply.has("error")) {
            if (!onlinePendingOutbox_.empty() && onlinePendingOutbox_.front().seq == sentSeq) {
                onlinePendingOutbox_.erase(onlinePendingOutbox_.begin());
            }
            handleOnlineMatchReply(reply);
            flushOnlinePvpOutbox();
        } else {
            onlinePendingOutbox_.clear();
            onlinePollTimer_ = 0.0f;
        }
    });
}

void TcgUi::sendOnlineSettleIfNeeded() {
    if (!engine_.isPvpDuel() || !engine_.isGameOver() || onlineSettleSent_ || onlineSettleDone_ ||
        onlineSettleRetryTimer_ > 0.0f ||
        !onlinePendingOutbox_.empty() || onlineActInFlight_ ||
        onlineMatchId_.empty() || !onlinePvpAsyncRequest) {
        return;
    }
    onlineSettleSent_ = true;
    const uint64_t gen = onlineSessionGen_;
    const std::string mid = onlineMatchId_;
    auto req = json::Value::object();
    req.set("op", "settle");
    req.set("matchId", mid);
    onlinePvpAsyncRequest(std::move(req), [this, gen, mid](json::Value reply) {
        if (gen != onlineSessionGen_ || mid != onlineMatchId_) return;
        if (!reply.isNull() && !reply.has("error")) {
            onlineSettleDone_ = true;
            onlineSettleFailed_ = false;
            onlineSettleRetries_ = 0;
            onlineSettleRetryTimer_ = 0.0f;
            const int reward = static_cast<int>(reply["rewardGold"].asInt(0));
            duelGoldAwarded_ = reward;
            onlineRewardCapReason_ = reply["rewardCapReason"].isString() ? reply["rewardCapReason"].str() : "";
            const bool won = (engine_.winner() == duelMyPlayerIdx());
            if (reward > 0) {
                if (won) {
                    showNotice(tcgText("Vitória Online no PSBox TCG! +") + std::to_string(reward) + tcgText(" Gold!"), 4.2f);
                } else {
                    showNotice(tcgText("Recompensa Casual Online: +") + std::to_string(reward) + tcgText(" Gold!"), 4.0f);
                }
            } else if (onlineRewardCapReason_ == "pair_cap") {
                showNotice(tcgText("0 Gold: limite de 2 partidas pagas por hora contra este oponente."), 4.2f);
            } else if (onlineRewardCapReason_ == "hourly_cap") {
                showNotice(tcgText("0 Gold: limite de 60 Gold/hora em minigames atingido."), 4.2f);
            } else if (onlineRewardCapReason_ == "daily_cap") {
                showNotice(tcgText("0 Gold: limite diário de 120 Gold em minigames atingido."), 4.2f);
            } else if (onlineRewardCapReason_ == "room_short_match") {
                showNotice(tcgText("0 Gold: sala privada precisa de pelo menos 2 turnos."), 4.0f);
            }
        } else if (onlineSettleRetries_ < 3) {
            ++onlineSettleRetries_;
            onlineSettleSent_ = false;
            onlineSettleRetryTimer_ = 1.5f;
        } else {
            onlineSettleDone_ = true;
            onlineSettleFailed_ = true;
        }
    });
}

void TcgUi::pollOnlineLobbyOrDuel(float dtSeconds) {
    // 1. Background Queue, Ready Check & Private Room polling across ANY non-duel screen!
    if (screen_ != TcgScreen::DuelArena) {
        if (onlineState_ == OnlineLobbyState::ReadyCheck) {
            onlineReadyOverlay_.remainingSec = std::max(0.0f, onlineReadyOverlay_.remainingSec - dtSeconds);
        }
        if (onlineState_ == OnlineLobbyState::SearchingQueue ||
            onlineState_ == OnlineLobbyState::WaitingRoom ||
            onlineState_ == OnlineLobbyState::ReadyCheck) {
            onlineWaitElapsedSec_ += dtSeconds;
            onlinePollTimer_ -= dtSeconds;
            if (onlinePollTimer_ <= 0.0f && !onlinePollInFlight_ && onlinePvpEnabled_ && onlinePvpAsyncRequest) {
                onlinePollTimer_ = (onlineState_ == OnlineLobbyState::ReadyCheck) ? 0.75f : 1.15f;
                if (onlineState_ == OnlineLobbyState::SearchingQueue) {
                    json::Value deckArr;
                    std::string err;
                    if (buildSerializedActiveDeck(deckArr, err)) {
                        onlinePollInFlight_ = true;
                        const uint64_t gen = onlineSessionGen_;
                        auto req = json::Value::object();
                        req.set("op", "queue");
                        req.set("mode", "casual");
                        req.set("readyCheck", true);
                        if (!p2pRoomCode_.empty()) req.set("loftRoom", p2pRoomCode_);
                        req.set("deck", std::move(deckArr));
                        onlinePvpAsyncRequest(std::move(req), [this, gen](json::Value reply) {
                            if (gen != onlineSessionGen_) return;
                            onlinePollInFlight_ = false;
                            handleOnlineMatchReply(reply);
                        });
                    }
                } else if ((onlineState_ == OnlineLobbyState::WaitingRoom || onlineState_ == OnlineLobbyState::ReadyCheck) &&
                           !onlineMatchId_.empty()) {
                    onlinePollInFlight_ = true;
                    const uint64_t gen = onlineSessionGen_;
                    auto req = json::Value::object();
                    req.set("op", "poll");
                    req.set("matchId", onlineMatchId_);
                    req.set("afterSeq", 0);
                    onlinePvpAsyncRequest(std::move(req), [this, gen](json::Value reply) {
                        if (gen != onlineSessionGen_) return;
                        onlinePollInFlight_ = false;
                        handleOnlineMatchReply(reply);
                    });
                }
            }
            return;
        }
        if (screen_ == TcgScreen::OnlineLobby && onlineState_ == OnlineLobbyState::Idle && onlinePvpEnabled_) {
            onlineLobbyStatusTimer_ -= dtSeconds;
            if (onlineLobbyStatusTimer_ <= 0.0f) {
                requestOnlineLobbyStatus();
            }
        }
        return;
    }

    // 2. Active PvP DuelArena + Post-Match Rematch polling
    if (screen_ == TcgScreen::DuelArena && engine_.isPvpDuel() && engine_.isActive()) {
        if (engine_.isLocalVersus()) {
            if (!engine_.isGameOver()) {
                localRoomTurnRemaining_ = std::max(0.0f, localRoomTurnRemaining_ - dtSeconds);
            }
            return;
        }
        if (!engine_.isGameOver()) {
            onlineClockHud_.turnRemainingSec = std::max(0.0f, onlineClockHud_.turnRemainingSec - dtSeconds);
        } else {
            onlinePostMatchPollSec_ += dtSeconds;
        }
        if (!onlineMatchId_.empty() && onlinePvpAsyncRequest) {
            if (!onlinePendingOutbox_.empty() && !onlineActInFlight_) {
                flushOnlinePvpOutbox();
            }
            if (engine_.isGameOver()) {
                if (onlineSettleRetryTimer_ > 0.0f) {
                    onlineSettleRetryTimer_ = std::max(0.0f, onlineSettleRetryTimer_ - dtSeconds);
                }
                sendOnlineSettleIfNeeded();
                if (onlinePostMatchPollSec_ > 30.0f && onlineSettleDone_) return;
            }
            onlinePollTimer_ -= dtSeconds;
            if (onlinePollTimer_ <= 0.0f && !onlinePollInFlight_) {
                onlinePollTimer_ = engine_.isGameOver() ? 1.10f : 0.85f;
                onlinePollInFlight_ = true;
                const uint64_t gen = onlineSessionGen_;
                const std::string mid = onlineMatchId_;
                auto req = json::Value::object();
                req.set("op", "poll");
                req.set("matchId", mid);
                req.set("afterSeq", onlineAppliedSeq_);
                onlinePvpAsyncRequest(std::move(req), [this, gen, mid](json::Value reply) {
                    if (gen != onlineSessionGen_ || mid != onlineMatchId_) return;
                    onlinePollInFlight_ = false;
                    handleOnlineMatchReply(reply);
                });
            }
        }
    }
    // 3. Broadcast active Solo vs AI duel state so up to 9 Loft peers can spectate (strict Fog-of-War!)
    if (screen_ == TcgScreen::DuelArena && engine_.isActive() && !engine_.isPvpDuel() &&
        tutorialLesson_ < 0 && onPublishSoloState) {
        soloBroadcastAccum_ += dtSeconds;
        if (soloBroadcastAccum_ >= 0.45f) {
            soloBroadcastAccum_ = 0.0f;
            onPublishSoloState(TcgRoom::project(engine_, ++soloBroadcastSeq_, 0));
        }
    }
}

void TcgUi::openRewardBoosterReveal(const TcgProfile& profile,
                                    int currentGold,
                                    const std::string& playerName,
                                    uint32_t rngSeed,
                                    const std::string& p2pRoomCode,
                                    const std::vector<TcgBoosterPull>& pulls,
                                    bool returnToLoft) {
    openMainMenu(profile, currentGold, playerName, rngSeed, p2pRoomCode);
    if (pulls.empty()) return;
    screen_ = TcgScreen::BoosterShop;
    boosterReturnToLoft_ = returnToLoft;
    boosterReturnToTutorial_ = false;
    lastPack_ = pulls;
    sortLastPackRarestLast();
    revealedCards_.assign(lastPack_.size(), false);
    resetBoosterRevealEffects();
    boosterPhase_ = BoosterPhase::PackShake;
    zoomMode_ = CardZoomMode::Off;
    hasExplicitZoomCard_ = false;
    boosterAnimSec_ = 0.0f;
    boosterFocusBtn_ = returnToLoft ? 1 : 0;
    boosterRevealFocusIdx_ = 0;
}

void TcgUi::openBoosterShopScreen() {
    if (quickAlbumOnly_) return; // Start Menu quick access strictly forbids Booster Shop!
    screen_ = TcgScreen::BoosterShop;
    boosterReturnToLoft_ = false;
    boosterReturnToTutorial_ = false;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    boosterPhase_ = BoosterPhase::Idle;
    boosterFocusBtn_ = 0;
    boosterRevealFocusIdx_ = 0;
    boosterAnimSec_ = 0.0f;
    lastPack_.clear();
    revealedCards_.clear();
    resetBoosterRevealEffects();
    noticeText_.clear();
    noticeTimer_ = 0.0f;
}

void TcgUi::openDeckBuilderScreen() {
    screen_ = TcgScreen::DeckBuilder;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    albumDeckPickerMode_ = false;
    deckElementFilter_ = -1;
    deckElementMask_ = 0;
    deckKindFilter_ = -1;
    deckKindMask_ = 0;
    deckAvailableOnly_ = false;
    deckFocusIdx_ = 0;
    deckScrollRow_ = 0;
    deckColFocusIdx_ = 0;
    deckColScrollRow_ = 0;
    deckZone_ = DeckZone::DeckGrid;
    deckPopoverReturnZone_ = DeckZone::DeckGrid;
    deckTopFocus_ = 0;
    deckActionFocus_ = 0;
    deckElemTabFocus_ = 0;
    deckFilterFocus_ = 0;
    deckInspFocus_ = 1;
    deckKwHover_ = false;
    deckKwPinned_ = false;
    deckRenameModalOpen_ = false;
    deckRenameBuffer_.clear();
    activeScrollbarDrag_ = 0;
    deckPopoverFocus_ = 0;
    if (!profile_.decks.empty()) {
        const auto& cat = TcgCatalog::shared();
        const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
        auto& cards = profile_.decks[static_cast<size_t>(dIdx)].cards;
        std::stable_sort(cards.begin(), cards.end(), [&](const TcgCardVariantKey& a, const TcgCardVariantKey& b) {
            const TcgCardDef* da = cat.findCard(a.cardId);
            const TcgCardDef* db = cat.findCard(b.cardId);
            const int ga = !da ? 9 : (da->isBasicEnergy() ? 2 : (da->kind == TcgCardKind::Creature ? 0 : 1));
            const int gb = !db ? 9 : (db->isBasicEnergy() ? 2 : (db->kind == TcgCardKind::Creature ? 0 : 1));
            if (ga != gb) return ga < gb;
            return a.cardId < b.cardId;
        });
        sortDeckEnergiesToEnd(profile_.decks[static_cast<size_t>(dIdx)], false);
    }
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
    albumElementMask_ = 0;
    albumKindFilter_ = -1;
    albumKindMask_ = 0;
    albumFocusIdx_ = 0;
    albumScrollRow_ = 0;
    albumZone_ = AlbumZone::CardGrid;
    albumTopFocus_ = 0;
    albumElemFocus_ = 0;
    albumInspFocus_ = 1;
    albumCardSelected_ = false;
    albumSellPointerHeld_ = false;
    albumSellKeyHeld_ = false;
    albumSellHoldSec_ = 0.0f;
    albumKwHover_ = false;
    albumKwPinned_ = false;
    activeScrollbarDrag_ = 0;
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
    albumElementMask_ = 0;
    albumKindFilter_ = -1;
    albumKindMask_ = 0;
    albumFocusIdx_ = 0;
    albumScrollRow_ = 0;
    albumZone_ = AlbumZone::CardGrid;
    albumTopFocus_ = 0;
    albumElemFocus_ = 0;
    albumInspFocus_ = 0;
    albumCardSelected_ = true;
    albumSellPointerHeld_ = false;
    albumSellKeyHeld_ = false;
    albumSellHoldSec_ = 0.0f;
    showNotice(tcgText("Selecione cartas possuídas para adicionar ao Deck Ativo!"), 2.8f);
}

void TcgUi::openLocalRoomLobby() {
    if (quickAlbumOnly_) return;
    TcgCatalog::shared().ensureStarterDeckGranted(profile_);
    if (!profile_.decks.empty()) {
        localLobbyDeckIdx_ = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    }
    localLobbyFocus_ = 0;
    screen_ = TcgScreen::LocalRoomLobby;
    zoomMode_ = CardZoomMode::Off;
    noticeText_.clear();
    noticeTimer_ = 0.0f;
}

void TcgUi::setLocalRoomLobbyInfo(const TcgRoomLobbyInfo& info) {
    localRoomInfo_ = info;
    localRoomTurnRemaining_ = info.turnRemainingSec;
}

void TcgUi::setLocalRoomTurnRemaining(float sec) {
    localRoomTurnRemaining_ = std::max(0.0f, sec);
    localRoomInfo_.turnRemainingSec = localRoomTurnRemaining_;
}

bool TcgUi::startLocalVersusDuel(uint32_t seed) {
    if (quickAlbumOnly_) return false;
    const auto& cat = TcgCatalog::shared();
    cat.ensureStarterDeckGranted(profile_);
    if (profile_.decks.empty()) return false;
    const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    const TcgDeck& p0Deck = profile_.decks[static_cast<size_t>(dIdx)];
    if (!engine_.startLocalVersusDuel(cat, p0Deck, p0Deck, tcgText("Jogador 1"), tcgText("Jogador 2"), seed)) {
        showNotice(tcgText("Erro ao iniciar Versus Local."), 3.0f);
        return false;
    }
    localSeat_ = 0;
    roomViewerSeat_ = 0;
    localRoomTurnRemaining_ = 45.0f;
    localMulliganOffered_ = false;
    onlineMatchId_.clear();
    onlineFogOfWar_ = false;
    isPracticeMatch_ = true;
    recordingDuel_ = false;
    duelGoldAwarded_ = 0;
    tutorialLesson_ = -1;
    showDuelHistory_ = false;
    duelPaused_ = false;
    duelResultRecorded_ = false;
    duelMode_ = DuelInputMode::BrowseHand;
    duelHandIdx_ = 0;
    duelBoardSlot_ = 0;
    duelTargetSlot_ = 0;
    pendingHandCardIdx_ = -1;
    screen_ = TcgScreen::DuelArena;
    resetDuelVisualState();
    consumeEngineVisualEvents(true);
    if (engine_.canMulliganOpeningHand(0)) {
        duelMode_ = DuelInputMode::MulliganChoice;
        mulliganChoiceIdx_ = 0;
        localMulliganOffered_ = true;
    }
    return true;
}

void TcgUi::applyProjectedRoomDuel(const json::Value& proj, int viewerSeat) {
    const bool wasActive = engine_.isActive() && !engine_.isGameOver() && screen_ == TcgScreen::DuelArena;
    const uint32_t prevTurn = engine_.turnNumber();
    if (!TcgRoom::receive(engine_, TcgCatalog::shared(), proj)) return;
    roomViewerSeat_ = std::clamp(viewerSeat, -1, 1);
    localSeat_ = (roomViewerSeat_ >= 0) ? roomViewerSeat_ : 0;
    isPracticeMatch_ = true;
    recordingDuel_ = false;
    duelGoldAwarded_ = 0;
    tutorialLesson_ = -1;
    duelPaused_ = false;
    const uint32_t duelStamp = static_cast<uint32_t>(proj["rev"].asInt(0));
    const bool newMatchStarted = (!wasActive || (engine_.turnNumber() == 1 && prevTurn > 1) || (duelStamp < localDuelKey_));
    if (newMatchStarted) {
        localDuelKey_ = duelStamp;
        localMulliganOffered_ = false;
        duelResultRecorded_ = false;
        duelResultIdx_ = 0;
        localRoomTurnRemaining_ = localRoomInfo_.turnRemainingSec > 0.0f ? localRoomInfo_.turnRemainingSec : 45.0f;
    }
    if (screen_ != TcgScreen::DuelArena) {
        screen_ = TcgScreen::DuelArena;
        duelMode_ = DuelInputMode::BrowseHand;
        duelHandIdx_ = 0;
        duelBoardSlot_ = 0;
        duelTargetSlot_ = 0;
        pendingHandCardIdx_ = -1;
        resetDuelVisualState();
    }
    if (engine_.isLocalVersus() && roomViewerSeat_ >= 0 && !localMulliganOffered_ &&
        engine_.canMulliganOpeningHand(localSeat_)) {
        duelMode_ = DuelInputMode::MulliganChoice;
        mulliganChoiceIdx_ = 0;
        localMulliganOffered_ = true;
    }
    consumeEngineVisualEvents(true);
}

bool TcgUi::performDuelMove(DuelMove move, int first, int second, int third) {
    if (engine_.isPvpDuel()) {
        if (move == DuelMove::AiStep) return false;
        TcgNetAction act{};
        act.actor = localSeat_;
        act.a = first;
        act.b = second;
        act.c = (move == DuelMove::Summon) ? third : -1;
        switch (move) {
            case DuelMove::Stage:     act.kind = "advance_stage"; act.a = -1; act.b = -1; break;
            case DuelMove::EndTurn:   act.kind = "end_turn";      act.a = -1; act.b = -1; break;
            case DuelMove::Field:     act.kind = "field";         act.b = -1; break;
            case DuelMove::Spell:     act.kind = "spell";         break;
            case DuelMove::Reserve:   act.kind = "energy_free";   act.b = -1; break;
            case DuelMove::Attach:    act.kind = "energy_attach"; break;
            case DuelMove::Equipment: act.kind = "equip";         break;
            case DuelMove::Summon:    act.kind = "summon";        break;
            case DuelMove::Trap:      act.kind = "trap_set";      break;
            case DuelMove::Ability:   act.kind = "ability";       act.b = -1; break;
            case DuelMove::Attack:    act.kind = "attack";        break;
            case DuelMove::Respond:   act.kind = "trap_resp";     break;
            case DuelMove::Concede:   act.kind = "concede";       act.a = -1; act.b = -1; break;
            case DuelMove::AiStep:    return false;
            case DuelMove::Mulligan:  act.kind = "mulligan";      act.a = -1; act.b = -1; break;
        }
        if (engine_.isLocalVersus()) {
            if (roomViewerSeat_ == -1) return false;
            if (onRoomTcgAction) {
                onRoomTcgAction(act.kind, act.a, act.b, act.c);
                return true;
            }
            return engine_.isProjected() ? false : engine_.applyNetAction(act);
        }
        if (move == DuelMove::Mulligan) return false;
        if (onlineFogOfWar_ && !onlineMatchId_.empty() && onlinePvpAsyncRequest) {
            if (onlineActInFlight_) return false;
            TcgEngine dry = engine_;
            if (!dry.applyNetAction(act)) return false;
            OnlinePendingNetAction entry{};
            entry.seq = onlineAppliedSeq_;
            entry.action = std::move(act);
            onlinePendingOutbox_.clear();
            onlinePendingOutbox_.push_back(std::move(entry));
            flushOnlinePvpOutbox();
            return true;
        }
        const bool accepted = engine_.applyNetAction(act);
        if (accepted) {
            if (!onlineMatchId_.empty()) {
                OnlinePendingNetAction entry{};
                entry.seq = onlineAppliedSeq_++;
                entry.action = std::move(act);
                onlinePendingOutbox_.push_back(std::move(entry));
                flushOnlinePvpOutbox();
            } else {
                ++onlineAppliedSeq_;
            }
        }
        return accepted;
    }

    if (tutorialLesson_ >= 0 && move != DuelMove::AiStep && move != DuelMove::Concede) {
        if (!checkTutorialMoveAllowed(move, first, second, third)) {
            return false;
        }
    }

    const bool accepted = executeDuelMove(engine_, move, first, second, third);
    if (accepted) {
        if (tutorialLesson_ >= 0 && move != DuelMove::AiStep && move != DuelMove::Concede) {
            advanceTutorialAfterMove(move, first, second, third);
        }
        if (recordingDuel_ && duelReplay_.items().size() <= 4096) {
            auto row = json::Value::array();
            row.push(static_cast<int>(move));
            row.push(first);
            row.push(second);
            if (third != -2) row.push(third);
            duelReplay_.push(std::move(row));
        }
        if (!isPracticeMatch_ && !inAutoAdvance_ && move != DuelMove::AiStep && !humanActedInDuel_) {
            humanActedInDuel_ = true;
            if (onFirstHumanDuelAction) onFirstHumanDuelAction();
        }
    }
    return accepted;
}

bool TcgUi::launchPreparedDuel(const TcgCatalog& cat,
                               const TcgDeck& playerDeck,
                               int opponentIdx,
                               uint32_t useSeed,
                               bool practiceMatch) {
    if (onlineState_ != OnlineLobbyState::Idle) {
        cancelOnlineLobbyWait(true);
    }
    const auto& opp = TcgCatalog::aiOpponent(opponentIdx);
    const TcgAiTier tier = opp.tier;
    const TcgDeck aiDeck = cat.buildAiOpponentDeck(opp.id, useSeed);
    const std::string oppDisplay = std::string(tcgText(opp.name)) + " • " + tcgText(opp.title);
    if (!engine_.startDuel(cat, playerDeck, aiDeck, playerName_, tier, useSeed, oppDisplay)) {
        recordingDuel_ = false;
        showNotice(tcgText("Erro ao iniciar duelo TCG."), 3.0f);
        return false;
    }

    if (kExpandedArena) engine_.enableTurnStages();
    localSeat_ = 0;
    onlineMatchId_.clear();
    onlinePendingOutbox_.clear();
    onlineSettleSent_ = false;
    onlineSettleDone_ = false;
    onlineSettleFailed_ = false;
    onlineRewardCapReason_.clear();
    onlineSettleRetries_ = 0;
    onlineSettleRetryTimer_ = 0.0f;
    isPracticeMatch_ = practiceMatch;
    humanActedInDuel_ = false;
    inAutoAdvance_ = false;
    showDuelHistory_ = false;
    selectedAiTier_ = tier;
    selectedOpponentIdx_ = opp.id;
    screen_ = TcgScreen::DuelArena;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    duelMode_ = DuelInputMode::BrowseHand;
    duelHandIdx_ = 0;
    duelBoardSlot_ = 0;
    duelTargetSlot_ = 0;
    pendingHandCardIdx_ = -1;
    energyChoiceIdx_ = 0;
    mulliganChoiceIdx_ = 0;
    trapChoiceBtn_ = 0;
    trapSelectedEligibleIdx_ = 0;
    duelHoverKind_ = DuelHoverKind::None;
    duelHoverSlot_ = -1;
    dragPressHandIdx_ = -1;
    draggingHandCard_ = false;
    dragAttackerSlot_ = -1;
    draggingAttacker_ = false;
    freeEnergyAttachMask_ = 0;
    tutorialLesson_ = -1;
    tutorialSteps_.clear();
    tutorialStepIdx_ = 0;
    tutorialAiStepIdx_ = 0;
    tutorialBoosterGrantedThisDuel_ = false;
    tutorialBoosterAlreadyClaimed_ = false;
    tutorialClaimFailed_ = false;
    pendingTutorialBoosterPulls_.clear();
    duelPaused_ = false;
    duelPauseIdx_ = 0;
    duelResultIdx_ = 0;
    duelResultRecorded_ = false;
    aiThinkTimer_ = 0.55f;

    resetDuelVisualState();
    consumeEngineVisualEvents(true);
    const bool allowMulligan = practiceMatch || verifiedMulliganEnabled_ || !beginVerifiedDuel;
    if (allowMulligan && engine_.canMulliganOpeningHand(0)) {
        duelMode_ = DuelInputMode::MulliganChoice;
        mulliganChoiceIdx_ = 0;
    }
    return true;
}

const char* TcgUi::tutorialLessonId(int lessonIdx) {
    static constexpr std::array<const char*, kTutorialLessonCount> kIds = {{
        "tut_01_cost",
        "tut_02_reserve",
        "tut_03_on_enter",
        "tut_04_keywords",
        "tut_05_traps",
        "tut_06_equip_field",
    }};
    if (lessonIdx < 0 || lessonIdx >= kTutorialLessonCount) return "";
    return kIds[static_cast<size_t>(lessonIdx)];
}

void TcgUi::syncTutorialCompletedFromProfile() {
    tutorialCompleted_.fill(false);
    for (int i = 0; i < kTutorialLessonCount; ++i) {
        const char* id = tutorialLessonId(i);
        if (std::find(profile_.tutorialCompletedLessons.begin(),
                      profile_.tutorialCompletedLessons.end(), id) != profile_.tutorialCompletedLessons.end()) {
            tutorialCompleted_[static_cast<size_t>(i)] = true;
        }
    }
}

void TcgUi::markTutorialLessonCompletedLocal(int lessonIdx) {
    if (lessonIdx < 0 || lessonIdx >= kTutorialLessonCount) return;
    tutorialCompleted_[static_cast<size_t>(lessonIdx)] = true;
    const std::string lid = tutorialLessonId(lessonIdx);
    if (std::find(profile_.tutorialCompletedLessons.begin(),
                  profile_.tutorialCompletedLessons.end(), lid) == profile_.tutorialCompletedLessons.end()) {
        profile_.tutorialCompletedLessons.push_back(lid);
        markProfileDirty();
    }
}

bool TcgUi::isTutorialLessonCompleted(int lessonIdx) const {
    if (lessonIdx < 0 || lessonIdx >= kTutorialLessonCount) return false;
    return tutorialCompleted_[static_cast<size_t>(lessonIdx)];
}

int TcgUi::tutorialCompletedCount() const {
    int count = 0;
    for (bool done : tutorialCompleted_) {
        if (done) ++count;
    }
    return count;
}

bool TcgUi::openPendingTutorialBooster() {
    if (pendingTutorialBoosterPulls_.empty()) return false;
    lastPack_ = std::move(pendingTutorialBoosterPulls_);
    pendingTutorialBoosterPulls_.clear();
    tutorialLesson_ = -1;
    tutorialSteps_.clear();
    sortLastPackRarestLast();
    revealedCards_.assign(lastPack_.size(), false);
    resetBoosterRevealEffects();
    boosterReturnToLoft_ = false;
    boosterReturnToTutorial_ = true;
    boosterPhase_ = BoosterPhase::PackShake;
    boosterAnimSec_ = 0.0f;
    boosterFocusBtn_ = 1;
    boosterRevealFocusIdx_ = 0;
    zoomMode_ = CardZoomMode::Off;
    hasExplicitZoomCard_ = false;
    screen_ = TcgScreen::BoosterShop;
    return true;
}

int TcgUi::tutorialExpectedHandIndex() const {
    if (tutorialLesson_ < 0 || tutorialStepIdx_ < 0 ||
        tutorialStepIdx_ >= static_cast<int>(tutorialSteps_.size())) {
        return -1;
    }
    const auto& step = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
    if (step.cardId.empty()) return -1;
    const auto& hand = engine_.player(0).hand;
    for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
        if (hand[static_cast<size_t>(i)].cardId == step.cardId) return i;
    }
    return -1;
}

bool TcgUi::isTutorialExpectedAttacker(int slot) const {
    if (tutorialLesson_ < 0 || tutorialStepIdx_ < 0 ||
        tutorialStepIdx_ >= static_cast<int>(tutorialSteps_.size())) {
        return false;
    }
    const auto& step = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
    return step.action == TutorialExpectedAction::AttackTarget && (step.slot < 0 || step.slot == slot);
}

bool TcgUi::isTutorialExpectedAttackTarget(int targetSlot) const {
    if (tutorialLesson_ < 0 || tutorialStepIdx_ < 0 ||
        tutorialStepIdx_ >= static_cast<int>(tutorialSteps_.size())) {
        return false;
    }
    const auto& step = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
    return step.action == TutorialExpectedAction::AttackTarget && step.targetSlot == targetSlot;
}

bool TcgUi::isTutorialExpectedFriendlyTarget(int slot) const {
    if (tutorialLesson_ < 0 || tutorialStepIdx_ < 0 ||
        tutorialStepIdx_ >= static_cast<int>(tutorialSteps_.size())) {
        return false;
    }
    const auto& step = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
    const bool isFriendlyAction =
        step.action == TutorialExpectedAction::PlayEnergyAttach ||
        step.action == TutorialExpectedAction::EquipCard ||
        step.action == TutorialExpectedAction::PlaySpell;
    return isFriendlyAction && step.slot >= 0 && step.slot == slot;
}

bool TcgUi::isTutorialExpectedPhaseAction() const {
    if (tutorialLesson_ < 0 || tutorialStepIdx_ < 0 ||
        tutorialStepIdx_ >= static_cast<int>(tutorialSteps_.size())) {
        return false;
    }
    const auto& step = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
    return step.action == TutorialExpectedAction::AdvanceToCombat ||
           step.action == TutorialExpectedAction::EndTurn;
}

bool TcgUi::checkTutorialMoveAllowed(DuelMove move, int first, int second, int /*third*/) {
    if (tutorialLesson_ < 0 || tutorialStepIdx_ < 0 ||
        tutorialStepIdx_ >= static_cast<int>(tutorialSteps_.size())) {
        return true;
    }
    const auto& step = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
    const auto& hand = engine_.player(0).hand;
    auto handMatches = [&](int idx) {
        if (step.cardId.empty()) return true;
        return idx >= 0 && idx < static_cast<int>(hand.size()) &&
               hand[static_cast<size_t>(idx)].cardId == step.cardId;
    };

    bool ok = false;
    switch (step.action) {
        case TutorialExpectedAction::Any:
            ok = true;
            break;
        case TutorialExpectedAction::PlayEnergyReserve:
            ok = (move == DuelMove::Reserve && handMatches(first));
            break;
        case TutorialExpectedAction::PlayEnergyAttach:
            ok = (move == DuelMove::Attach && handMatches(first) && (step.slot < 0 || second == step.slot));
            break;
        case TutorialExpectedAction::SummonCard:
            ok = (move == DuelMove::Summon && handMatches(first));
            break;
        case TutorialExpectedAction::PlaySpell:
            ok = (move == DuelMove::Spell && handMatches(first) && (step.slot < 0 || second == step.slot));
            break;
        case TutorialExpectedAction::PlayField:
            ok = (move == DuelMove::Field && handMatches(first));
            break;
        case TutorialExpectedAction::EquipCard:
            ok = (move == DuelMove::Equipment && handMatches(first) && (step.slot < 0 || second == step.slot));
            break;
        case TutorialExpectedAction::SetTrap:
            ok = (move == DuelMove::Trap && handMatches(first));
            break;
        case TutorialExpectedAction::RespondTrapActivate:
            ok = (move == DuelMove::Respond && first != 0);
            break;
        case TutorialExpectedAction::AttackTarget:
            ok = (move == DuelMove::Attack &&
                  (step.slot < 0 || first == step.slot) &&
                  (step.targetSlot == -2 || second == step.targetSlot));
            break;
        case TutorialExpectedAction::AdvanceToCombat:
            ok = (move == DuelMove::Stage && engine_.stage() == TurnStage::Main);
            break;
        case TutorialExpectedAction::EndTurn:
            // Allow Main -> Final stage transition on the way to EndTurn!
            ok = (move == DuelMove::EndTurn) || (move == DuelMove::Stage && engine_.stage() != TurnStage::Final);
            break;
    }
    if (!ok) {
        const char* hint = (step.wrongMoveHint && step.wrongMoveHint[0])
                               ? step.wrongMoveHint
                               : step.instruction;
        if (hint && hint[0]) showNotice(tcgText(hint), 3.0f);
    }
    return ok;
}

bool TcgUi::checkTutorialHandCardAllowed(int handIdx) {
    if (tutorialLesson_ < 0 || tutorialStepIdx_ < 0 ||
        tutorialStepIdx_ >= static_cast<int>(tutorialSteps_.size())) {
        return true;
    }
    const auto& step = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
    const auto& hand = engine_.player(0).hand;
    const bool expectsHandCard =
        step.action == TutorialExpectedAction::Any ||
        step.action == TutorialExpectedAction::PlayEnergyReserve ||
        step.action == TutorialExpectedAction::PlayEnergyAttach ||
        step.action == TutorialExpectedAction::SummonCard ||
        step.action == TutorialExpectedAction::PlaySpell ||
        step.action == TutorialExpectedAction::PlayField ||
        step.action == TutorialExpectedAction::EquipCard ||
        step.action == TutorialExpectedAction::SetTrap;
    const bool cardMatches =
        step.cardId.empty() ||
        (handIdx >= 0 && handIdx < static_cast<int>(hand.size()) &&
         hand[static_cast<size_t>(handIdx)].cardId == step.cardId);
    if (expectsHandCard && cardMatches) return true;
    const char* hint = (step.wrongMoveHint && step.wrongMoveHint[0])
                           ? step.wrongMoveHint
                           : step.instruction;
    if (hint && hint[0]) showNotice(tcgText(hint), 3.0f);
    return false;
}

void TcgUi::advanceTutorialAfterMove(DuelMove move, int /*first*/, int /*second*/, int /*third*/) {
    if (tutorialLesson_ < 0 || tutorialStepIdx_ < 0 ||
        tutorialStepIdx_ >= static_cast<int>(tutorialSteps_.size())) {
        return;
    }
    const auto& step = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
    // For EndTurn steps, advancing Main->Final is only a sub-step; advance the lesson step on EndTurn itself.
    if (step.action == TutorialExpectedAction::EndTurn && move == DuelMove::Stage) {
        return;
    }
    ++tutorialStepIdx_;
    // Auto-focus the next expected hand card or board attacker so gamepad & mouse immediately see it!
    const int nextHand = tutorialExpectedHandIndex();
    if (nextHand >= 0) duelHandIdx_ = nextHand;
    if (tutorialStepIdx_ >= 0 && tutorialStepIdx_ < static_cast<int>(tutorialSteps_.size())) {
        const auto& nextStep = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
        if (nextStep.action == TutorialExpectedAction::AttackTarget && nextStep.slot >= 0 && nextStep.slot < 4) {
            duelBoardSlot_ = nextStep.slot;
        }
    }
}

bool TcgUi::stepTutorialAiAction() {
    if (!engine_.isActive() || engine_.isGameOver() || engine_.activePlayer() != 1 || engine_.hasPendingTrapPrompt()) {
        return false;
    }
    // Deterministic scripted opponent behavior per lesson!
    if (tutorialLesson_ == 4 && tutorialAiStepIdx_ == 0) {
        // Lesson 5 (Traps): opponent attacks directly with slot 0 to open the player's Trap modal!
        ++tutorialAiStepIdx_;
        if (engine_.canCreatureAttack(1, 0) && engine_.canAttackDirect(1, 0)) {
            return engine_.declareAttack(1, 0, -1);
        }
    }
    // All other tutorial AI turns pass cleanly so the player gets their scripted follow-up turn.
    if (engine_.turnStagesEnabled() && engine_.stage() != TurnStage::Final) {
        engine_.advanceStage();
        return true;
    }
    return engine_.endTurn(1);
}

void TcgUi::openTutorialSelectScreen() {
    if (quickAlbumOnly_) return;
    syncTutorialCompletedFromProfile();
    screen_ = TcgScreen::TutorialSelect;
    tutorialFocusIdx_ = 0;
    for (int i = 0; i < kTutorialLessonCount; ++i) {
        if (!tutorialCompleted_[static_cast<size_t>(i)]) {
            tutorialFocusIdx_ = i;
            break;
        }
    }
    tutorialHoverIdx_ = -1;
    zoomMode_ = CardZoomMode::Off;
}

bool TcgUi::startTutorialLesson(int lessonIdx) {
    if (quickAlbumOnly_) return false;
    const int lesson = std::clamp(lessonIdx, 0, kTutorialLessonCount - 1);
    const auto& cat = TcgCatalog::shared();
    if (!beginVerifiedDuel) cat.ensureStarterDeckGranted(profile_);
    if (profile_.decks.empty()) return false;
    syncTutorialCompletedFromProfile();
    const TcgDeck tutorialDeck = cat.buildAiDeck(TcgAiTier::Apprentice, 0x70700001u + static_cast<uint32_t>(lesson));
    const uint32_t seed = 0x70701000u + static_cast<uint32_t>(lesson) * 77u;

    isPracticeMatch_ = true;
    duelGoldAwarded_ = 0;
    recordingDuel_ = false;
    if (!launchPreparedDuel(cat, tutorialDeck, 0, seed, /*practiceMatch=*/true)) {
        return false;
    }
    tutorialLesson_ = lesson;
    tutorialSteps_.clear();
    tutorialStepIdx_ = 0;
    tutorialAiStepIdx_ = 0;
    tutorialBoosterGrantedThisDuel_ = false;
    tutorialBoosterAlreadyClaimed_ = false;
    tutorialClaimFailed_ = false;
    pendingTutorialBoosterPulls_.clear();
    duelMode_ = DuelInputMode::BrowseHand;

    // Clear random opening hands/boards and build exact deterministic scripted lesson states!
    auto& p0 = engine_.playerMut(0);
    auto& p1 = engine_.playerMut(1);
    p0.hand.clear();
    p1.hand.clear();
    p0.freeEnergies.clear();
    p1.freeEnergies.clear();
    for (auto& sl : p0.creatures) sl.reset();
    for (auto& sl : p1.creatures) sl.reset();
    for (auto& tr : p0.traps) tr.reset();
    for (auto& tr : p1.traps) tr.reset();
    p0.fieldCard.reset();
    p1.fieldCard.reset();

    uint32_t nextTutId = 90000u + static_cast<uint32_t>(lesson) * 100u;
    auto placeCreature = [&](int owner, int slot, const std::string& cid, bool ready) {
        const TcgCardDef* def = cat.findCard(cid);
        if (!def || slot < 0 || slot >= 4) return;
        TcgFieldCreature fc{};
        fc.card = TcgCardInstance{nextTutId++, cid, false, false};
        fc.baseAtk = def->atk;
        fc.maxHp = def->hp;
        fc.currentHp = def->hp;
        fc.summonedThisTurn = !ready;
        fc.attackedThisTurn = false;
        engine_.playerMut(owner).creatures[static_cast<size_t>(slot)] = std::move(fc);
    };

    if (lesson == 0) {
        // Lesson 1: Cost Composition (1 Element + 1 Generic), Permanent Reserve & Pierce/Rush
        p0.hp = 4000;
        p1.hp = 1200;
        engine_.conjureFreeEnergy(0, TcgElement::Fire, 1);
        engine_.injectCardToHandForTest(0, "s01_099"); // Energia da Luz
        engine_.injectCardToHandForTest(0, "s01_019"); // Berserker Rubro (cost 2 = 1 Fire + 1 Any, 2000 ATK, Rush+Pierce)
        placeCreature(1, 0, "s01_051", false);         // Goblin Saqueador (1100/800)
        tutorialSteps_ = {
            {TutorialExpectedAction::PlayEnergyReserve, "s01_099", -1, -2,
             "Passo 1/4: Baixe a Energia da Luz na Reserva Livre (custo 2 = 1 Fogo + 1 Qualquer!).",
             "Primeiro baixe a Energia da Luz na Reserva Livre para pagar o custo 2!"},
            {TutorialExpectedAction::SummonCard, "s01_019", -1, -2,
             "Passo 2/4: Invoque o Berserker Rubro! Ele gira 1 Fogo + 1 Luz (destravam no próximo turno).",
             "Agora invoque o Berserker Rubro usando as 2 Energias da reserva!"},
            {TutorialExpectedAction::AdvanceToCombat, "", -1, -2,
             "Passo 3/4: Entre em Combate! Com Ímpeto, o Berserker ataca criaturas no mesmo turno.",
             "Clique no botão de fase para entrar em Combate!"},
            {TutorialExpectedAction::AttackTarget, "", 0, 0,
             "Passo 4/4: Ataque o Goblin (800 HP)! Os 2000 ATK causam 1200 de Perfurar direto nos PV!",
             "Selecione o Berserker Rubro e ataque o Goblin inimigo para vencer com Perfurar!"}
        };
        triggerDuelBanner(tcgText("LIÇÃO 1 • CUSTO & ELEMENTOS"),
                          tcgText("CUSTO 2 = 1 DO ELEMENTO + 1 GENÉRICO"), kGold, 1.8f);
    } else if (lesson == 1) {
        // Lesson 2: Permanent Reserve vs Attaching Energy (+100/+100 + Attach Scaling + Spell Transfer)
        p0.hp = 4000;
        p1.hp = 2000;
        engine_.conjureFreeEnergy(0, TcgElement::Fire, 1);
        placeCreature(0, 0, "s01_041", true);          // Batedor Ígneo (1200/1000, +300 ATK on attach)
        engine_.injectCardToHandForTest(0, "s01_096"); // Energia de Fogo
        engine_.injectCardToHandForTest(0, "s01_061"); // Canalizar Brasas (cost 1 -> transfers spent energy!)
        tutorialSteps_ = {
            {TutorialExpectedAction::PlayEnergyAttach, "s01_096", 0, -2,
             "Passo 1/4: Ligue a Energia de Fogo no Batedor Ígneo (+100/+100 e +300 ATK = 1600 ATK!).",
             "Escolha a Energia de Fogo e ligue-a diretamente no Batedor Ígneo!"},
            {TutorialExpectedAction::PlaySpell, "s01_061", 0, -2,
             "Passo 2/4: Use Canalizar Brasas no Batedor para mover a Energia da reserva (2000 ATK!).",
             "Use a magia Canalizar Brasas mirando no seu Batedor Ígneo!"},
            {TutorialExpectedAction::AdvanceToCombat, "", -1, -2,
             "Passo 3/4: Entre em Combate com seu Batedor fortalecido (2000 ATK)!",
             "Avance para a Fase de Combate!"},
            {TutorialExpectedAction::AttackTarget, "", 0, -1,
             "Passo 4/4: Ataque direto os 2000 PV inimigos para concluir a lição!",
             "Ataque direto os PV do oponente com o Batedor Ígneo!"}
        };
        triggerDuelBanner(tcgText("LIÇÃO 2 • RESERVA & LIGAR ENERGIA"),
                          tcgText("RESERVA PAGA CUSTOS; LIGAR FORTALECE CRIATURAS"), kGold, 1.8f);
    } else if (lesson == 2) {
        // Lesson 3: On-Enter (+1 Extra Ready Energy) Contrast Lesson (§18.3.5 & §19.3 #3!)
        p0.hp = 3500;
        p1.hp = 800;
        engine_.injectCardToHandForTest(0, "s01_059"); // Acólito da Luz #1 (no reserve -> NO effect!)
        engine_.injectCardToHandForTest(0, "s01_099"); // Energia da Luz
        engine_.injectCardToHandForTest(0, "s01_059"); // Acólito da Luz #2 (with reserve -> +300 PV!)
        tutorialSteps_ = {
            {TutorialExpectedAction::SummonCard, "s01_059", -1, -2,
             "Passo 1/6 (Contraste): Invoque o Acólito SEM energia livre — veja o aviso âmbar (sem cura!).",
             "Primeiro invoque o Acólito da Luz com a reserva vazia para ver o efeito não ativar!"},
            {TutorialExpectedAction::PlayEnergyReserve, "s01_099", -1, -2,
             "Passo 2/6: Viu? Sem +1 energia extra pronta, não cura! Agora baixe a Energia da Luz na Reserva.",
             "Baixe a Energia da Luz na Reserva Livre para preparar o próximo turno!"},
            {TutorialExpectedAction::EndTurn, "", -1, -2,
             "Passo 3/6: Encerre o turno (limite de 1 criatura/turno; sua reserva ficará pronta!).",
             "Encerre o turno para invocar o 2º Acólito com energia extra pronta!"},
            {TutorialExpectedAction::SummonCard, "s01_059", -1, -2,
             "Passo 4/6 (Contraste): Agora com 1 Energia pronta, veja o selo verde ATIVO e invoque o 2º Acólito!",
             "Invoque o segundo Acólito da Luz agora que há 1 Energia pronta na reserva!"},
            {TutorialExpectedAction::AdvanceToCombat, "", -1, -2,
             "Passo 5/6: Ele curou +300 PV (3500 -> 3800)! Agora entre em Combate!",
             "Entre na Fase de Combate!"},
            {TutorialExpectedAction::AttackTarget, "", 0, -1,
             "Passo 6/6: Ataque direto com o 1º Acólito (800 ATK) para vencer a lição!",
             "Ataque direto os PV inimigos com o primeiro Acólito!"}
        };
        triggerDuelBanner(tcgText("LIÇÃO 3 • REGRA 'AO ENTRAR'"),
                          tcgText("ENERGIA PRIMEIRO, CRIATURA 'AO ENTRAR' DEPOIS"), kGold, 1.8f);
    } else if (lesson == 3) {
        // Lesson 4: Combat Keywords (Shield, Guard, Stealth) & Relink Synergy
        // Guard blocks ALL attacks (including Stealth!) until defeated; once Guard is gone, Stealth bypasses normal defenders!
        p0.hp = 4000;
        p1.hp = 1700;
        engine_.conjureFreeEnergy(0, TcgElement::Light, 3);
        engine_.conjureFreeEnergy(0, TcgElement::Nature, 2);
        placeCreature(0, 0, "s01_041", true);          // Batedor Ígneo (1200/1000, ready to break Guard)
        placeCreature(0, 1, "s01_028", true);          // Caçadora da Floresta (Stealth, 1700/1500)
        placeCreature(1, 0, "s01_054", false);         // Escudeiro do Reino (Guard, 800/1200)
        placeCreature(1, 1, "s01_051", false);         // Goblin Saqueador (1100/800, normal defender)
        engine_.injectCardToHandForTest(0, "s01_009"); // Valquíria Solar (relink -> Shield + Pierce)
        tutorialSteps_ = {
            {TutorialExpectedAction::SummonCard, "s01_009", -1, -2,
             "Passo 1/4: Invoque a Valquíria Solar e religue Energias para ativar Escudo e Perfurar!",
             "Invoque a Valquíria Solar da sua mão!"},
            {TutorialExpectedAction::AdvanceToCombat, "", -1, -2,
             "Passo 2/4: Entre em Combate! Guardião bloqueia até Furtivo — derrote o Escudeiro primeiro!",
             "Avance para a Fase de Combate!"},
            {TutorialExpectedAction::AttackTarget, "", 0, 0,
             "Passo 3/4: Ataque o Escudeiro (Guardião) com o Batedor Ígneo para abrir o caminho!",
             "Selecione o Batedor Ígneo e derrote o Escudeiro com Guardião primeiro!"},
            {TutorialExpectedAction::AttackTarget, "", 1, -1,
             "Passo 4/4: Sem Guardião, Furtivo passa pelo Goblin! Ataque os 1700 PV com a Caçadora!",
             "Selecione a Caçadora da Floresta (Furtivo) e ataque direto os PV inimigos!"}
        };
        triggerDuelBanner(tcgText("LIÇÃO 4 • COMBATE & KEYWORDS"),
                          tcgText("GUARDIÃO, ESCUDO E FURTIVO EM AÇÃO"), kGold, 1.8f);
    } else if (lesson == 4) {
        // Lesson 5: Traps, Decision Modal & Overheal (> 4000 PV)
        p0.hp = 3800;
        p1.hp = 700;
        engine_.conjureFreeEnergy(0, TcgElement::Light, 2);
        engine_.conjureFreeEnergy(0, TcgElement::Shadow, 1);
        placeCreature(1, 0, "s01_051", true);          // Goblin Saqueador inimigo pronto para atacar!
        engine_.injectCardToHandForTest(0, "s01_094"); // Escudo Divino (Trap cost 2: negate + heal 500 PV)
        engine_.injectCardToHandForTest(0, "s01_070"); // Toque Macabro (Spell cost 2: 700 direct PV dmg)
        tutorialSteps_ = {
            {TutorialExpectedAction::SetTrap, "s01_094", -1, -2,
             "Passo 1/4: Prepare a Armadilha Escudo Divino virada para baixo (gira 2 Energias).",
             "Jogue a Armadilha Escudo Divino virada para baixo primeiro!"},
            {TutorialExpectedAction::EndTurn, "", -1, -2,
             "Passo 2/4: Encerre o turno e aguarde o ataque inimigo disparar o modal da Armadilha!",
             "Encerre o turno para o inimigo atacar e acionar sua Armadilha!"},
            {TutorialExpectedAction::RespondTrapActivate, "", -1, -2,
             "Passo 3/4: Escolha ATIVAR! Anula o ataque e cura +500 PV (3800 -> 4300: overheal dourado!).",
             "Clique em ATIVAR ARMADILHA para anular o ataque e curar +500 PV!"},
            {TutorialExpectedAction::PlaySpell, "s01_070", -1, -2,
             "Passo 4/4: Reserva destravada! Lance Toque Macabro para causar 700 de dano direto e vencer!",
             "Lance a magia Toque Macabro para vencer o duelo!"}
        };
        triggerDuelBanner(tcgText("LIÇÃO 5 • ARMADILHAS & OVERHEAL"),
                          tcgText("PREPARE A ARMADILHA E DECIDA NO MODAL"), kGold, 1.8f);
    } else {
        // Lesson 6: Fields & Equipment Synergy (Cost Reduction + Stat Buffs + Pierce)
        p0.hp = 4000;
        p1.hp = 1300;
        engine_.conjureFreeEnergy(0, TcgElement::Fire, 3);
        placeCreature(0, 0, "s01_041", true);          // Batedor Ígneo (1200/1000, Fire)
        placeCreature(1, 0, "s01_051", false);         // Goblin Saqueador (1100/800)
        engine_.injectCardToHandForTest(0, "s01_086"); // Forja dos Anões (Field cost 2: Fire +300 ATK, Equip -1 cost!)
        engine_.injectCardToHandForTest(0, "s01_076"); // Lança Flamejante (Equip cost 2 -> 1! +600 ATK + Pierce)
        tutorialSteps_ = {
            {TutorialExpectedAction::PlayField, "s01_086", -1, -2,
             "Passo 1/4: Ative o Campo Forja dos Anões! Dá +300 ATK ao Fogo e reduz o custo de Equipamentos!",
             "Ative o Campo Forja dos Anões primeiro para reduzir o custo da Lança!"},
            {TutorialExpectedAction::EquipCard, "s01_076", 0, -2,
             "Passo 2/4: Equipe a Lança Flamejante (agora custa só 1!) no Batedor (2100 ATK + Perfurar!).",
             "Equipe a Lança Flamejante no seu Batedor Ígneo!"},
            {TutorialExpectedAction::AdvanceToCombat, "", -1, -2,
             "Passo 3/4: Entre em Combate com seu Batedor armado!",
             "Avance para a Fase de Combate!"},
            {TutorialExpectedAction::AttackTarget, "", 0, 0,
             "Passo 4/4: Ataque o Goblin (800 HP)! 2100 ATK + Perfurar = 1300 nos PV -> Vitória!",
             "Ataque o Goblin inimigo com o Batedor equipado!"}
        };
        triggerDuelBanner(tcgText("LIÇÃO 6 • CAMPOS & EQUIPAMENTOS"),
                          tcgText("COMBINANDO AURA DE CAMPO E ARMAS"), kGold, 1.8f);
    }

    duelHandIdx_ = std::max(0, tutorialExpectedHandIndex());
    consumeEngineVisualEvents(true);
    return true;
}

bool TcgUi::startDuelAgainstOpponent(int opponentIdx, uint32_t seed) {
    if (quickAlbumOnly_) return false; // Start Menu quick access strictly forbids Duels!
    const auto& cat = TcgCatalog::shared();
    if (!beginVerifiedDuel) cat.ensureStarterDeckGranted(profile_);
    if (profile_.decks.empty()) return false;
    const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    const TcgDeck& playerDeck = profile_.decks[static_cast<size_t>(dIdx)];

    std::string reason;
    if (!cat.validateDeck(playerDeck, profile_, reason)) {
        showNotice(tcgText("Deck inválido: ") + reason, 3.8f);
        return false;
    }

    // Practice Mode (0 Gold): never call beginVerifiedDuel or record Gold settlement!
    isPracticeMatch_ = true;
    duelGoldAwarded_ = 0;
    recordingDuel_ = false;
    duelReplay_ = json::Value::array();
    noticeText_.clear();
    noticeTimer_ = 0.0f;
    const uint32_t useSeed = seed != 0u ? seed : (rngState_ ^ 0x9E3779B9u);
    rngState_ = useSeed + 1013904223u;
    return launchPreparedDuel(cat, playerDeck, opponentIdx, useSeed, true);
}

bool TcgUi::startDuelNow(TcgAiTier tier, uint32_t seed) {
    if (quickAlbumOnly_) return false; // Start Menu quick access strictly forbids Duels!
    const auto& cat = TcgCatalog::shared();
    if (!beginVerifiedDuel) cat.ensureStarterDeckGranted(profile_);
    if (profile_.decks.empty()) return false;
    const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    const TcgDeck& playerDeck = profile_.decks[static_cast<size_t>(dIdx)];

    std::string reason;
    if (!cat.validateDeck(playerDeck, profile_, reason)) {
        showNotice(tcgText("Deck inválido: ") + reason, 3.8f);
        return false;
    }

    isPracticeMatch_ = false;
    duelGoldAwarded_ = 0;
    noticeText_.clear();
    noticeTimer_ = 0.0f;
    const uint32_t serverSeed = kExpandedArena && beginVerifiedDuel ? beginVerifiedDuel(tier, playerDeck) : 0;
    if (beginVerifiedDuel && !serverSeed) {
        showNotice(tcgText("O servidor não confirmou o duelo. Tente novamente ou escolha Prática."), 5.0f);
        return false;
    }
    recordingDuel_ = serverSeed != 0;
    duelReplay_ = json::Value::array();
    const uint32_t useSeed = recordingDuel_ ? serverSeed : (seed != 0u ? seed : (rngState_ ^ 0x9E3779B9u));
    rngState_ = useSeed + 1013904223u;
    const int pickedOpponent = TcgCatalog::pickAiOpponentForTier(tier, useSeed);
    return launchPreparedDuel(cat, playerDeck, pickedOpponent, useSeed, false);
}

media::CardAudioEvents TcgUi::takeAudioEvents() {
    auto events = std::exchange(pendingAudio_, {});
    events.active = screen_ == TcgScreen::DuelArena;
    return events.active ? events : media::CardAudioEvents{};
}

void TcgUi::resetDuelVisualState() {
    pendingAudio_ = {};
    duelAnims_.clear();
    duelFloatingTexts_.clear();
    duelImpactRings_.clear();
    duelBanner_ = DuelBannerAnim{};
    for (auto& arr : slotShakeSec_) arr.fill(0.0f);
    pvShakeSec_.fill(0.0f);
    duelPhase_ = DuelPhase::Draw;
    duelDrawPhaseTimer_ = 0.65f;
    duelAutoPassSec_ = 0.0f;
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
    if (!autoPassEnabled_) return false;
    const int myIdx = duelMyPlayerIdx();
    return screen_ == TcgScreen::DuelArena &&
           engine_.isActive() &&
           !engine_.isGameOver() &&
           !engine_.hasPendingTrapPrompt() &&
           !duelPaused_ &&
           engine_.activePlayer() == myIdx &&
           (duelMode_ == DuelInputMode::BrowseHand || duelMode_ == DuelInputMode::BrowseBoard) &&
           !engine_.hasAnyPossibleAction(myIdx);
}

bool TcgUi::hasActiveDuelAnimations() const {
    return !duelAnims_.empty() || !duelFloatingTexts_.empty() || !duelImpactRings_.empty();
}

void TcgUi::fastForwardDuelAnimations() {
    consumeEngineVisualEvents();
    pendingAudio_.place |= std::any_of(duelAnims_.begin(), duelAnims_.end(), [](const auto& anim) {
        return anim.kind == DuelAnimKind::PlayFlight && anim.elapsedSec < anim.durationSec;
    });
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

void TcgUi::advanceHumanPhase(bool showBanner) {
    const int myIdx = duelMyPlayerIdx();
    if (engine_.activePlayer() != myIdx || engine_.hasPendingTrapPrompt()) return;
    duelAutoPassSec_ = 0.0f;
    if (engine_.stage() == TurnStage::Final) {
        if (!performDuelMove(DuelMove::EndTurn)) return;
        aiThinkTimer_ = 0.55f;
        duelMode_ = DuelInputMode::BrowseHand;
        consumeEngineVisualEvents();
        checkAndAwardDuelResult();
        return;
    }
    if (!performDuelMove(DuelMove::Stage)) return;
    const bool combat = engine_.stage() == TurnStage::Combat;
    duelMode_ = combat ? DuelInputMode::BrowseBoard : DuelInputMode::BrowseHand;
    duelHoverKind_ = DuelHoverKind::None;
    setDuelPhase(combat ? DuelPhase::Combat : DuelPhase::End, showBanner);
}

void TcgUi::setDuelPhase(DuelPhase phase, bool showBanner) {
    if (duelPhase_ == phase) return;
    duelPhase_ = phase;
    if (!showBanner || !engine_.isActive() || engine_.isGameOver()) return;
    const int myIdx = duelMyPlayerIdx();
    const bool isMine = (engine_.activePlayer() == myIdx);
    std::string turnTxt;
    std::string subTxt = duelPhaseLabel();
    ui::Color acc = isMine ? kEmerald : kDanger;
    if (phase == DuelPhase::Combat && isMine) {
        turnTxt = tcgText("HORA DE ATACAR!");
        subTxt = tcgText("FASE DE COMBATE • ARRASTE OU CLIQUE PARA ATACAR");
        acc = kGold;
    } else if (phase == DuelPhase::End && isMine) {
        turnTxt = tcgText("FINALIZAÇÃO");
        subTxt = tcgText("PREPARE ARMADILHAS OU ENCERRE O TURNO");
        acc = ui::rgba(96, 165, 250);
    } else {
        turnTxt = isMine
                      ? (tcgText("SEU TURNO • TURNO ") + std::to_string(engine_.turnNumber()))
                      : (tcgText("VEZ DO OPONENTE • TURNO ") + std::to_string(engine_.turnNumber()));
        subTxt = isMine ? tcgText("FASE PRINCIPAL • INVOQUE & PREPARE") : tcgText("AGUARDE A JOGADA DO OPONENTE");
    }
    triggerDuelBanner(turnTxt, subTxt, acc, phase == DuelPhase::Combat ? 1.25f : 1.05f);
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

    const int myIdx = duelMyPlayerIdx();
    int drawStagger[2] = {0, 0};
    for (const auto& ev : events) {
        switch (ev.kind) {
            case TcgVisualEventKind::TurnStarted: {
                duelPhase_ = DuelPhase::Draw;
                duelDrawPhaseTimer_ = 0.65f;
                duelAutoPassSec_ = 0.0f;
                const bool isHuman = (ev.playerIdx == myIdx);
                if (kExpandedArena && isHuman) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    duelHoverKind_ = DuelHoverKind::None;
                    pendingHandCardIdx_ = -1;
                }
                const std::string turnTitle = isHuman
                                                  ? (tcgText("SEU TURNO • TURNO ") + std::to_string(std::max(1, ev.amount)))
                                                  : (tcgText("VEZ DO OPONENTE • TURNO ") + std::to_string(std::max(1, ev.amount)));
                const std::string phaseSub = isHuman
                                                 ? tcgText("FASE PRINCIPAL • INVOQUE & PREPARE")
                                                 : tcgText("AGUARDE A JOGADA DO OPONENTE");
                triggerDuelBanner(turnTitle, phaseSub, isHuman ? kEmerald : kDanger, 1.45f);
                break;
            }
            case TcgVisualEventKind::DrawCard: {
                if (!openingDeal) pendingAudio_.draw = true;
                const int p = (ev.playerIdx == 0) ? 0 : 1;
                DuelAnimItem item;
                if (kExpandedArena && openingDeal && p == myIdx) break;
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

                if (ev.playerIdx == myIdx) {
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
                if (ev.playerIdx == myIdx && duelPhase_ == DuelPhase::Draw) {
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

                if (ev.playerIdx == myIdx) {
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
                pendingAudio_.attack = true;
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
    if (kExpandedArena && !isTutorialMatch() && autoPassEnabled_ && engine_.stage() == TurnStage::Main && duelMode_ == DuelInputMode::BrowseHand && engine_.activePlayer() == myIdx &&
        !engine_.isGameOver() && !engine_.hasPendingTrapPrompt() &&
        std::any_of(events.begin(), events.end(), [myIdx](const auto& event) {
            using K = TcgVisualEventKind;
            return event.playerIdx == myIdx && (event.kind == K::PlayToBoard || event.kind == K::AttachEnergy ||
                   event.kind == K::AddFreeEnergy || event.kind == K::SpellCast);
        })) {
        if (!engine_.player(myIdx).hand.empty()) return;
        for (int i = 0; i < 4; ++i) {
            if (engine_.canCreatureAttack(myIdx, i) || engine_.canActivateCreatureAbility(myIdx, i)) {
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
    sortLastPackRarestLast();
    revealedCards_.assign(lastPack_.size(), false);
    resetBoosterRevealEffects();
    boosterPhase_ = BoosterPhase::PackShake;
    zoomMode_ = CardZoomMode::Off;
    boosterAnimSec_ = 0.0f;
    boosterFocusBtn_ = 0;
    boosterRevealFocusIdx_ = 0;
    return true;
}

void TcgUi::resetBoosterRevealEffects() {
    boosterSummaryShown_ = false;
    boosterFlipSec_ = -1.0f;
    boosterFlipMidDone_ = false;
    boosterDragging_ = false;
    boosterDragStartX_ = 0;
    boosterDragDx_ = 0.0f;
    boosterFlingSec_ = -1.0f;
    boosterFlingStartX_ = 0.0f;
    boosterFlingDir_ = 0;
    boosterFlingCardIdx_ = -1;
    boosterPendingSummary_ = false;
    boosterParticles_.clear();
}

void TcgUi::sortLastPackRarestLast() {
    const auto& cat = TcgCatalog::shared();
    std::stable_sort(lastPack_.begin(), lastPack_.end(), [&](const TcgBoosterPull& a, const TcgBoosterPull& b) {
        const TcgCardDef* da = cat.findCard(a.cardId);
        const TcgCardDef* db = cat.findCard(b.cardId);
        const int aBasic = (da && da->isBasicEnergy()) ? 0 : 1;
        const int bBasic = (db && db->isBasicEnergy()) ? 0 : 1;
        if (aBasic != bBasic) return aBasic < bBasic;
        if (a.rarity != b.rarity) return static_cast<int>(a.rarity) < static_cast<int>(b.rarity);
        if (a.fullArt != b.fullArt) return !a.fullArt && b.fullArt;
        if (a.foil != b.foil) return !a.foil && b.foil;
        return false;
    });
}

void TcgUi::spawnBoosterRarityParticles(const TcgBoosterPull& pull) {
    if (pull.rarity < TcgRarity::Rare && !pull.fullArt) return;
    const ui::Rect hero = BoosterLayout::heroCardRect();
    const float cx = static_cast<float>(hero.x + hero.w / 2);
    const float cy = static_cast<float>(hero.y + hero.h / 2);
    const bool isLeg = (pull.rarity >= TcgRarity::Legendary) || pull.fullArt;
    const bool isEpic = !isLeg && (pull.rarity == TcgRarity::Epic);
    const int count = isLeg ? 68 : (isEpic ? 46 : 32);

    const ui::Color palRare[3] = {ui::rgba(56, 189, 248), ui::rgba(125, 211, 252), ui::rgba(224, 242, 254)};
    const ui::Color palEpic[3] = {ui::rgba(192, 132, 252), ui::rgba(232, 121, 249), ui::rgba(245, 208, 254)};
    const ui::Color palLeg[3]  = {ui::rgba(250, 204, 21), ui::rgba(253, 224, 71), ui::rgba(255, 251, 235)};
    const ui::Color* pal = isLeg ? palLeg : (isEpic ? palEpic : palRare);

    uint32_t s = static_cast<uint32_t>(rngState_ ^ (static_cast<uint64_t>(boosterRevealFocusIdx_ + 1) * 2654435761u));
    auto nextF = [&]() -> float {
        s = s * 1664525u + 1013904223u;
        return static_cast<float>((s >> 8) & 0xFFFFu) / 65535.0f;
    };

    boosterParticles_.clear();
    boosterParticles_.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        const float angle = (static_cast<float>(i) / static_cast<float>(count)) * 6.2831853f + (nextF() - 0.5f) * 0.25f;
        const float edgeT = nextF();
        float px = cx;
        float py = cy;
        if (edgeT < 0.25f) {
            px = static_cast<float>(hero.x) + nextF() * static_cast<float>(hero.w);
            py = static_cast<float>(hero.y);
        } else if (edgeT < 0.50f) {
            px = static_cast<float>(hero.x) + nextF() * static_cast<float>(hero.w);
            py = static_cast<float>(hero.y + hero.h);
        } else if (edgeT < 0.75f) {
            px = static_cast<float>(hero.x);
            py = static_cast<float>(hero.y) + nextF() * static_cast<float>(hero.h);
        } else {
            px = static_cast<float>(hero.x + hero.w);
            py = static_cast<float>(hero.y) + nextF() * static_cast<float>(hero.h);
        }
        const float dirX = px - cx;
        const float dirY = py - cy;
        const float len = std::max(1.0f, std::hypot(dirX, dirY));
        const float spd = (isLeg ? 155.0f : (isEpic ? 120.0f : 90.0f)) + nextF() * (isLeg ? 210.0f : 140.0f);
        BoosterParticle p{};
        p.x = px;
        p.y = py;
        p.vx = (dirX / len) * spd + std::cos(angle) * 35.0f;
        p.vy = (dirY / len) * spd - 35.0f + std::sin(angle) * 35.0f;
        p.radius = (isLeg ? 4.5f : 3.5f) + nextF() * (isLeg ? 5.0f : 3.5f);
        p.age = 0.0f;
        p.maxAge = (isLeg ? 1.15f : (isEpic ? 0.95f : 0.80f)) + nextF() * 0.55f;
        p.color = pal[i % 3];
        p.star = (i % 2 == 0) || isLeg;
        boosterParticles_.push_back(p);
    }
    rngState_ ^= s;
}

void TcgUi::startBoosterCardFlip() {
    const int n = static_cast<int>(lastPack_.size());
    if (n <= 0 || boosterSummaryShown_ || boosterFlingSec_ >= 0.0f) return;
    const int f = std::clamp(boosterRevealFocusIdx_, 0, n - 1);
    if (static_cast<size_t>(f) >= revealedCards_.size() || revealedCards_[static_cast<size_t>(f)]) return;
    if (boosterFlipSec_ >= 0.0f) {
        finishBoosterCardFlipNow();
        return;
    }
    boosterFlipSec_ = 0.0f;
    boosterFlipMidDone_ = false;
    boosterDragging_ = false;
    boosterDragDx_ = 0.0f;
    pendingAudio_.draw = true;
}

void TcgUi::finishBoosterCardFlipNow() {
    const int n = static_cast<int>(lastPack_.size());
    if (n <= 0) {
        boosterFlipSec_ = -1.0f;
        boosterFlipMidDone_ = false;
        return;
    }
    const int f = std::clamp(boosterRevealFocusIdx_, 0, n - 1);
    if (static_cast<size_t>(f) < revealedCards_.size() && !revealedCards_[static_cast<size_t>(f)]) {
        revealedCards_[static_cast<size_t>(f)] = true;
        spawnBoosterRarityParticles(lastPack_[static_cast<size_t>(f)]);
    }
    boosterFlipSec_ = -1.0f;
    boosterFlipMidDone_ = false;
}

void TcgUi::startBoosterCardFling(int dir) {
    const int n = static_cast<int>(lastPack_.size());
    if (n <= 0 || boosterSummaryShown_) return;
    if (boosterFlipSec_ >= 0.0f) finishBoosterCardFlipNow();
    const int f = std::clamp(boosterRevealFocusIdx_, 0, n - 1);
    if (static_cast<size_t>(f) >= revealedCards_.size() || !revealedCards_[static_cast<size_t>(f)]) return;

    boosterFlingCardIdx_ = f;
    boosterFlingStartX_ = boosterDragDx_;
    boosterFlingDir_ = (dir < 0) ? -1 : 1;
    boosterFlingSec_ = 0.0f;
    boosterDragging_ = false;
    boosterDragDx_ = 0.0f;
    pendingAudio_.draw = true;

    // Find next unrevealed card; if none remain, transition to summary once fling finishes!
    int nextIdx = -1;
    for (int step = 1; step < n; ++step) {
        const int cand = (f + step) % n;
        if (!revealedCards_[static_cast<size_t>(cand)]) {
            nextIdx = cand;
            break;
        }
    }
    if (nextIdx >= 0) {
        boosterRevealFocusIdx_ = nextIdx;
        boosterPendingSummary_ = false;
    } else {
        boosterPendingSummary_ = true;
    }
}

TcgWeeklyShopState TcgUi::currentWeeklyShop() const {
    const int64_t nowEpoch = weeklyClockOverrideSec_ > 0
                                 ? weeklyClockOverrideSec_
                                 : static_cast<int64_t>(std::time(nullptr));
    if (hasServerWeeklyShop_ && !serverWeeklyShop_.weekKey.empty()) {
        TcgWeeklyShopState st = serverWeeklyShop_;
        const char* srcTitle = TcgCatalog::weeklyThemeSourceTitle(
            st.themeId, &st.themeElement, &st.themeAllElements);
        st.themeTitle = tcgText(srcTitle);
        return st;
    }
    return TcgCatalog::shared().buildWeeklyShop(nowEpoch, &profile_);
}

bool TcgUi::buyWeeklyCard(int slot) {
    if (quickAlbumOnly_ || slot < 0 || slot >= kWeeklyShopSlotCount) return false;
    const auto& cat = TcgCatalog::shared();
    const auto shop = currentWeeklyShop();
    const auto& item = shop.items[static_cast<size_t>(slot)];
    if (item.cardId.empty()) return false;
    if (item.bought) {
        showNotice(tcgText("Você já adquiriu esta carta nesta semana!"), 2.6f);
        return false;
    }
    if (gold_ < item.priceGold) {
        showNotice(tcgText("Gold insuficiente! Precisa de ") + fmtDots(item.priceGold) + tcgText(" Gold."), 3.0f);
        return false;
    }

    if (onlineWeeklyBuy) {
        if (!onlineWeeklyBuy(slot, shop.weekKey)) {
            showNotice(tcgText("Compra semanal não confirmada pelo servidor."), 3.0f);
            return false;
        }
    } else {
        gold_ -= item.priceGold;
        queueGoldDelta(-item.priceGold, tcgText("Carta da Vitrine Semanal TCG"));
        if (profile_.weeklyShopWeekKey != shop.weekKey) {
            profile_.weeklyShopWeekKey = shop.weekKey;
            profile_.weeklyShopBought = {false, false, false};
        }
        profile_.weeklyShopBought[static_cast<size_t>(slot)] = true;
        cat.addCardToCollection(profile_, TcgCardVariantKey{item.cardId, false, false}, 1);
        markProfileDirty();
    }

    pendingAudio_.place = true;
    const TcgCardDef* def = cat.findCard(item.cardId);
    const std::string cardName = def ? def->name : item.cardId;
    showNotice(tcgText("Carta adquirida: ") + cardName + " (-" + fmtDots(item.priceGold) + tcgText(" Gold)!"), 3.2f);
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
    boosterFlipSec_ = -1.0f;
    boosterFlipMidDone_ = false;
    boosterDragging_ = false;
    boosterDragDx_ = 0.0f;
    boosterFlingSec_ = -1.0f;
    boosterFlingCardIdx_ = -1;
    boosterPendingSummary_ = false;
    boosterParticles_.clear();
    boosterSummaryShown_ = true;
}

bool TcgUi::isRevelarTodasVisible() const {
    if (screen_ != TcgScreen::BoosterShop || boosterPhase_ != BoosterPhase::CardReveal) {
        return false;
    }
    return !boosterSummaryShown_;
}

bool TcgUi::consumeExitRequest() {
    const bool r = exitRequested_;
    exitRequested_ = false;
    if (r && onlineState_ != OnlineLobbyState::Idle &&
        onlineState_ != OnlineLobbyState::SearchingQueue &&
        onlineState_ != OnlineLobbyState::ReadyCheck) {
        cancelOnlineLobbyWait(true);
    }
    return r;
}

bool TcgUi::consumeProfileDirty(TcgProfile& outProfile) {
    if (!profileDirty_) return false;
    profileDirty_ = false;
    outProfile = profile_;
    return true;
}

bool TcgUi::consumeGoldDelta(int& outDelta, std::string& outDescription, bool& outDuelReward) {
    if (pendingGoldOps_.empty()) return false;
    outDelta = pendingGoldOps_.front().delta;
    outDescription = pendingGoldOps_.front().description;
    outDuelReward = pendingGoldOps_.front().duelReward;
    pendingGoldOps_.erase(pendingGoldOps_.begin());
    return true;
}

void TcgUi::showNotice(const std::string& msg, float seconds) {
    noticeText_ = msg;
    noticeTimer_ = seconds;
}

void TcgUi::queueGoldDelta(int delta, const std::string& desc, bool duelReward) {
    if (previewAllMode_) return;
    pendingGoldOps_.push_back(PendingGoldOp{delta, desc, duelReward});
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
        supportAmountMinor_ = supportPilotCheckout_ ? 100 : 1000;
        supportStepIndex_ = 0;
        supportFocusItem_ = 8;
        supportHoverBtn_ = -1;
        return;
    }
    openBoosterShopScreen();
}

void TcgUi::triggerMainMenuAction(int actionIdx) {
    switch (actionIdx) {
        case 0:
            openAiTierSelectScreen();
            break;
        case 1:
            if (onRoomStartLocalVersus) onRoomStartLocalVersus();
            else openLocalRoomLobby();
            break;
        case 2:
            openOnlineLobbyScreen();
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
        case 7:
            openTutorialSelectScreen();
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
    const int myIdx = duelMyPlayerIdx();
    const int oppIdx = duelOppPlayerIdx();
    const bool iWon = (engine_.winner() == myIdx);
    const bool isTie = (engine_.winner() < 0);
    if (tutorialLesson_ >= 0 && tutorialLesson_ < kTutorialLessonCount) {
        duelResultIdx_ = 0;
        pendingTutorialBoosterPulls_.clear();
        tutorialBoosterGrantedThisDuel_ = false;
        tutorialClaimFailed_ = false;
        if (iWon) {
            const std::string lid = tutorialLessonId(tutorialLesson_);
            const bool wasAlreadyCompleted = isTutorialLessonCompleted(tutorialLesson_);
            tutorialBoosterAlreadyClaimed_ = wasAlreadyCompleted;
            if (claimTutorialReward) {
                bool already = false;
                auto pulls = claimTutorialReward(lid, already);
                if (!already && !pulls.empty()) {
                    markTutorialLessonCompletedLocal(tutorialLesson_);
                    pendingTutorialBoosterPulls_ = std::move(pulls);
                    tutorialBoosterGrantedThisDuel_ = true;
                    tutorialBoosterAlreadyClaimed_ = false;
                    showNotice(tcgText("Lição concluída! +1 Pacote Booster S01 liberado!"), 4.2f);
                } else if (already || wasAlreadyCompleted) {
                    markTutorialLessonCompletedLocal(tutorialLesson_);
                    tutorialBoosterAlreadyClaimed_ = true;
                    showNotice(tcgText("Lição concluída! (Booster desta lição já foi resgatado)"), 3.4f);
                } else {
                    tutorialClaimFailed_ = true;
                    tutorialBoosterAlreadyClaimed_ = false;
                    showNotice(tcgText("Lição concluída! Erro ao confirmar booster no servidor — tente novamente."), 4.2f);
                }
            } else if (!wasAlreadyCompleted) {
                markTutorialLessonCompletedLocal(tutorialLesson_);
                auto pulls = TcgCatalog::shared().openBoosterPack(profile_, rngState_);
                if (!pulls.empty()) {
                    pendingTutorialBoosterPulls_ = std::move(pulls);
                    tutorialBoosterGrantedThisDuel_ = true;
                    markProfileDirty();
                    showNotice(tcgText("Lição concluída! +1 Pacote Booster S01 liberado!"), 4.2f);
                }
            } else {
                showNotice(tcgText("Lição concluída! (Booster desta lição já foi resgatado)"), 3.4f);
            }
        }
        duelGoldAwarded_ = 0;
        recordingDuel_ = false;
        return;
    }

    // Record persistent per-card performance stats (Abates / Mortes / Empates / Vitórias) for active deck cards
    if (!profile_.decks.empty()) {
        const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
        std::set<std::string> seenCards;
        for (const auto& ck : profile_.decks[static_cast<size_t>(dIdx)].cards) {
            if (!ck.cardId.empty() && seenCards.insert(ck.cardId).second) {
                auto& st = profile_.cardStats[ck.cardId];
                st.matches += 1;
                if (iWon) st.wins += 1;
                else if (isTie) st.ties += 1;
            }
        }
        const auto& myP = engine_.player(myIdx);
        for (const auto& g : myP.graveyard) {
            if (!g.cardId.empty()) profile_.cardStats[g.cardId].deaths += 1;
        }
        const int oppDead = static_cast<int>(engine_.player(oppIdx).graveyard.size());
        if (oppDead > 0) {
            // Credit kills to surviving creatures on our board (or first creature in deck)
            std::vector<std::string> killers;
            for (const auto& sl : myP.creatures) {
                if (sl.has_value() && !sl->card.cardId.empty()) killers.push_back(sl->card.cardId);
            }
            if (!killers.empty()) {
                for (int k = 0; k < oppDead; ++k) {
                    profile_.cardStats[killers[static_cast<size_t>(k) % killers.size()]].kills += 1;
                }
            }
        }
    }

    if (engine_.isLocalVersus()) {
        if (engine_.winner() == 0) {
            showNotice(tcgText("Vitória de ") + engine_.player(0).name + "!", 4.0f);
        } else if (engine_.winner() == 1) {
            showNotice(tcgText("Vitória de ") + engine_.player(1).name + "!", 4.0f);
        } else {
            showNotice(tcgText("Empate no Versus Local!"), 3.5f);
        }
        return;
    }
    if (engine_.isPvpDuel()) {
        if (engine_.winner() == myIdx) {
            profile_.wins += 1;
        } else {
            profile_.losses += 1;
        }
        markProfileDirty();
        sendOnlineSettleIfNeeded();
        return;
    }
    if (isPracticeMatch_) {
        duelGoldAwarded_ = 0;
        recordingDuel_ = false;
        if (engine_.winner() == 0) {
            showNotice(tcgText("Vitória no Modo Prática (0 Gold)."), 3.5f);
        }
        return;
    }
    const auto& cat = TcgCatalog::shared();
    const bool online = bool(finishVerifiedDuel);
    const int verified = online && recordingDuel_ ? finishVerifiedDuel(duelReplay_) : 0;
    if (engine_.winner() == 0) {
        profile_.wins += 1;
        const int reward = online ? verified : cat.balance().winGoldFor(engine_.aiTier());
        duelGoldAwarded_ = reward;
        if (!online) gold_ += reward;
        if (!online) queueGoldDelta(reward, tcgText("Vitória PSBox TCG (") + std::string(aiTierLabel(engine_.aiTier())) + ")", true);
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

    // Android / Touch long-press (>= 380ms stationary hold) opens Card Zoom Inspect
    if (touchHoldActive_ && !draggingHandCard_ && !draggingAttacker_ && zoomMode_ == CardZoomMode::Off) {
        touchHoldSec_ += dtSeconds;
        if (touchHoldSec_ >= 0.38f) {
            touchHoldActive_ = false;
            dragPressHandIdx_ = -1;
            dragAttackerSlot_ = -1;
            draggingHandCard_ = false;
            draggingAttacker_ = false;
            if (tryInspectCardAtPoint(touchHoldStartX_, touchHoldStartY_)) {
                touchHoldTriggered_ = true;
                secDirtyPending_ = true;
            }
        }
    }
    if (secTouchDown_ && !secTouchHoldTriggered_ && zoomMode_ == CardZoomMode::Off) {
        secTouchHoldSec_ += dtSeconds;
        if (secTouchHoldSec_ >= 0.38f) {
            secTouchHoldTriggered_ = true;
            if (tryInspectSecondaryCardAtPoint(secTouchStartX_, secTouchStartY_)) {
                secDirtyPending_ = true;
            }
        }
    }

    // Album 3-second Hold-to-Sell confirmation (Gamepad / Keyboard / Mouse / Touch)
    if (screen_ == TcgScreen::Album && albumCardSelected_ && !albumDeckPickerMode_ &&
        zoomMode_ == CardZoomMode::Off && (albumSellPointerHeld_ || albumSellKeyHeld_)) {
        albumSellHoldSec_ += dtSeconds;
        if (albumSellHoldSec_ >= kAlbumSellHoldDuration) {
            albumSellHoldSec_ = 0.0f;
            albumSellPointerHeld_ = false;
            albumSellKeyHeld_ = false;
            executeAlbumSellSelectedCard();
        }
    } else if (albumSellHoldSec_ > 0.0f) {
        albumSellHoldSec_ = 0.0f;
    }

    pollOnlineLobbyOrDuel(dtSeconds);

    if (supportQrOpen() && !supportConfirmed_ && onRequestSupportRefresh && supportPollElapsedSec_ < 600.0f) {
        supportPollElapsedSec_ += dtSeconds;
        supportPollAccumSec_ += dtSeconds;
        if (supportPollAccumSec_ >= 4.0f) {
            supportPollAccumSec_ -= 4.0f;
            onRequestSupportRefresh();
        }
    }

    if (deckRenameKeyboardOpen_) {
        std::string typed;
        const auto ks = platform::pollSystemKeyboard(typed);
        if (ks == platform::KeyboardStatus::Accepted) {
            deckRenameKeyboardOpen_ = false;
            if (!typed.empty() && !profile_.decks.empty()) {
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                profile_.decks[static_cast<size_t>(dIdx)].name = typed;
                markProfileDirty();
                showNotice(tcgText("Deck renomeado para: ") + typed, 2.2f);
            }
        } else if (ks == platform::KeyboardStatus::Cancelled || ks == platform::KeyboardStatus::Closed) {
            deckRenameKeyboardOpen_ = false;
        }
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
        if (!supportAmountOpen_ && !supportQrOpen()) {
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

    if (screen_ == TcgScreen::BoosterShop && boosterPhase_ == BoosterPhase::CardReveal) {
        constexpr float kBoosterFlipSec = 0.34f;
        constexpr float kBoosterFlingSec = 0.24f;
        if (boosterFlipSec_ >= 0.0f) {
            boosterFlipSec_ += dtSeconds;
            if (!boosterFlipMidDone_ && boosterFlipSec_ >= kBoosterFlipSec * 0.5f) {
                boosterFlipMidDone_ = true;
                const int n = static_cast<int>(lastPack_.size());
                const int f = n > 0 ? std::clamp(boosterRevealFocusIdx_, 0, n - 1) : -1;
                if (f >= 0 && static_cast<size_t>(f) < revealedCards_.size()) {
                    revealedCards_[static_cast<size_t>(f)] = true;
                    spawnBoosterRarityParticles(lastPack_[static_cast<size_t>(f)]);
                }
            }
            if (boosterFlipSec_ >= kBoosterFlipSec) {
                boosterFlipSec_ = -1.0f;
                boosterFlipMidDone_ = false;
            }
        }
        if (boosterFlingSec_ >= 0.0f) {
            boosterFlingSec_ += dtSeconds;
            if (boosterFlingSec_ >= kBoosterFlingSec) {
                boosterFlingSec_ = -1.0f;
                boosterFlingCardIdx_ = -1;
                if (boosterPendingSummary_) {
                    boosterPendingSummary_ = false;
                    boosterSummaryShown_ = true;
                    boosterParticles_.clear();
                }
            }
        }
        if (!boosterParticles_.empty()) {
            for (auto& p : boosterParticles_) {
                p.age += dtSeconds;
                p.x += p.vx * dtSeconds;
                p.y += p.vy * dtSeconds;
                p.vx *= std::max(0.0f, 1.0f - dtSeconds * 2.2f);
                p.vy = p.vy * std::max(0.0f, 1.0f - dtSeconds * 1.8f) + 42.0f * dtSeconds;
            }
            boosterParticles_.erase(
                std::remove_if(boosterParticles_.begin(), boosterParticles_.end(),
                               [](const BoosterParticle& p) { return p.age >= p.maxAge; }),
                boosterParticles_.end());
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
        for (const auto& item : duelAnims_) {
            if (item.kind == DuelAnimKind::PlayFlight && item.elapsedSec + dtSeconds - item.delaySec >= item.durationSec)
                pendingAudio_.place = true;
        }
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

        const int myIdx = duelMyPlayerIdx();
        if (duelPhase_ == DuelPhase::Draw && duelDrawPhaseTimer_ > 0.0f) {
            duelDrawPhaseTimer_ -= dtSeconds;
            if (duelDrawPhaseTimer_ <= 0.0f && !engine_.isGameOver()) {
                setDuelPhase(DuelPhase::Main, engine_.activePlayer() == myIdx);
            }
        }

        if (engine_.isGameOver()) {
            checkAndAwardDuelResult();
            return;
        }
        if (kExpandedArena && !engine_.isPvpDuel() && !isTutorialMatch()) {
            const bool canAutoPass = duelPhase_ != DuelPhase::Draw && zoomMode_ == CardZoomMode::Off &&
                !showDuelHistory_ && !touchHoldActive_ && !draggingHandCard_ && !draggingAttacker_ &&
                !hasActiveDuelAnimations() && isAutoPassPrimed();
            duelAutoPassSec_ = canAutoPass ? duelAutoPassSec_ + dtSeconds : 0.0f;
            if (canAutoPass && (engine_.stage() == TurnStage::Combat || duelAutoPassSec_ >= 0.25f)) {
                const bool wasCombat = engine_.stage() == TurnStage::Combat;
                const bool endTurn = engine_.stage() == TurnStage::Final;
                inAutoAdvance_ = true;
                advanceHumanPhase(false);
                inAutoAdvance_ = false;
                if (wasCombat && !endTurn && !engine_.isGameOver() && engine_.hasAnyPossibleAction(myIdx)) {
                    triggerDuelBanner(tcgText("FINALIZAÇÃO"),
                                      tcgText("PREPARE ARMADILHAS OU ENCERRE O TURNO"),
                                      ui::rgba(96, 165, 250), 1.05f);
                } else if (endTurn && !engine_.isGameOver()) {
                    triggerDuelBanner(tcgText("VEZ DO OPONENTE • TURNO ") + std::to_string(engine_.turnNumber()),
                                      tcgText("Sem ações possíveis — passando turno automaticamente."), kDanger, 1.05f);
                }
                return;
            }
        } else if (kExpandedArena && engine_.activePlayer() == myIdx && engine_.stage() == TurnStage::Combat &&
                   !engine_.hasPendingTrapPrompt() && !hasActiveDuelAnimations() && !engine_.hasReadyAttacker(myIdx)) {
            inAutoAdvance_ = true;
            advanceHumanPhase();
            inAutoAdvance_ = false;
        }
        // Never step AI during PvP or while a Human Trap prompt or Card Zoom inspection is active!
        if (!engine_.isPvpDuel() && engine_.activePlayer() == 1 && !engine_.hasPendingTrapPrompt() && zoomMode_ == CardZoomMode::Off) {
            aiThinkTimer_ -= dtSeconds;
            if (aiThinkTimer_ <= 0.0f) {
                if (isTutorialMatch()) {
                    stepTutorialAiAction();
                } else {
                    performDuelMove(DuelMove::AiStep);
                }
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

std::vector<int> TcgUi::buildFilteredOpponentIndices() const {
    std::vector<int> out;
    out.reserve(kAiOpponentCount);
    for (const auto& opp : TcgCatalog::aiOpponents()) {
        if (opponentTierFilter_ > 0 && static_cast<int>(opp.tier) != (opponentTierFilter_ - 1)) continue;
        out.push_back(opp.id);
    }
    return out;
}

void TcgUi::clampOpponentSelection(const std::vector<int>& oppIndices) {
    if (oppIndices.empty()) {
        opponentFocusIdx_ = 0;
        opponentScrollRow_ = 0;
        return;
    }
    opponentFocusIdx_ = std::clamp(opponentFocusIdx_, 0, static_cast<int>(oppIndices.size()) - 1);
    selectedOpponentIdx_ = oppIndices[static_cast<size_t>(opponentFocusIdx_)];
    selectedAiTier_ = TcgCatalog::aiOpponent(selectedOpponentIdx_).tier;
    const int row = opponentFocusIdx_ / OpponentSelectLayout::kCols;
    const int totalRows = (static_cast<int>(oppIndices.size()) + OpponentSelectLayout::kCols - 1) / OpponentSelectLayout::kCols;
    const int maxScroll = std::max(0, totalRows - OpponentSelectLayout::kVisRows);
    if (row < opponentScrollRow_) opponentScrollRow_ = row;
    if (row >= opponentScrollRow_ + OpponentSelectLayout::kVisRows) {
        opponentScrollRow_ = row - OpponentSelectLayout::kVisRows + 1;
    }
    opponentScrollRow_ = std::clamp(opponentScrollRow_, 0, maxScroll);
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
        if (!matchesDeckElementMask(deckElementMask_, def->element)) continue;
        const int owned = cat.ownedCount(profile_, vk);
        if (deckAvailableOnly_ && owned <= inDeck) continue;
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

void TcgUi::handleTouchDown(int x, int y) {
    touchHoldActive_ = true;
    touchHoldTriggered_ = false;
    touchHoldSec_ = 0.0f;
    touchHoldStartX_ = x;
    touchHoldStartY_ = y;
    handlePointer(x, y, true, 0, 1);
}

bool TcgUi::tryInspectCardAtPoint(int x, int y) {
    if (dualScreen_ && (screen_ == TcgScreen::Album || screen_ == TcgScreen::DeckBuilder)) return false;

    const auto& cat = TcgCatalog::shared();
    auto openExplicit = [&](const TcgCardVariantKey& vk, int atk = -1, int hp = -1, int maxHp = -1) -> bool {
        if (!cat.findCard(vk.cardId)) return false;
        hasExplicitZoomCard_ = true;
        explicitZoomCard_ = vk;
        explicitZoomAtk_ = atk;
        explicitZoomHp_ = hp;
        explicitZoomMaxHp_ = maxHp;
        zoomMode_ = CardZoomMode::Card80;
        zoomVariantIdx_ = 0;
        return true;
    };

    if (screen_ == TcgScreen::DuelArena && engine_.isActive() && !duelPaused_ && !engine_.isGameOver()) {
        DuelLayout L{offloadHandToSecondScreen_};
        const int myIdx = duelMyPlayerIdx();
        const int oppIdx = 1 - myIdx;
        const auto& hum = engine_.player(myIdx);
        const auto& opp = engine_.player(oppIdx);

        // 1. Hand cards (topmost first)
        if (!kExpandedArena || duelMode_ == DuelInputMode::BrowseHand) {
            const int hc = static_cast<int>(hum.hand.size());
            const bool tucked = (duelMode_ != DuelInputMode::BrowseHand);
            const int topIdx = (duelHoverKind_ == DuelHoverKind::HandCard && duelHoverSlot_ >= 0 && duelHoverSlot_ < hc)
                                   ? duelHoverSlot_
                                   : ((duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ >= 0 && duelHandIdx_ < hc) ? duelHandIdx_ : -1);
            if (topIdx >= 0 && ptIn(x, y, duelHandCardRect(L, hc, topIdx, !tucked, tucked))) {
                const auto& inst = hum.hand[static_cast<size_t>(topIdx)];
                return openExplicit({inst.cardId, inst.foil, inst.fullArt});
            }
            for (int i = hc - 1; i >= 0; --i) {
                if (i == topIdx) continue;
                if (ptIn(x, y, duelHandCardRect(L, hc, i, false, tucked))) {
                    const auto& inst = hum.hand[static_cast<size_t>(i)];
                    return openExplicit({inst.cardId, inst.foil, inst.fullArt});
                }
            }
        }
        // 2. Player & Enemy Creatures
        for (int s = 0; s < 4; ++s) {
            if (hum.creatures[static_cast<size_t>(s)].has_value() && ptIn(x, y, L.plyCreatures[static_cast<size_t>(s)])) {
                const auto& cr = *hum.creatures[static_cast<size_t>(s)];
                return openExplicit({cr.card.cardId, cr.card.foil, cr.card.fullArt},
                                    engine_.effectiveAtk(myIdx, s), cr.currentHp, cr.maxHp);
            }
            if (opp.creatures[static_cast<size_t>(s)].has_value() && ptIn(x, y, L.oppCreatures[static_cast<size_t>(s)])) {
                const auto& cr = *opp.creatures[static_cast<size_t>(s)];
                return openExplicit({cr.card.cardId, cr.card.foil, cr.card.fullArt},
                                    engine_.effectiveAtk(oppIdx, s), cr.currentHp, cr.maxHp);
            }
        }
        // 3. Player Traps (own traps can always be inspected!)
        for (int t = 0; t < 3; ++t) {
            if (hum.traps[static_cast<size_t>(t)].has_value() && ptIn(x, y, L.plyTraps[static_cast<size_t>(t)])) {
                const auto& tr = *hum.traps[static_cast<size_t>(t)];
                return openExplicit({tr.cardId, tr.foil, tr.fullArt});
            }
        }
        // 4. Field cards & Graveyard tops
        if (hum.fieldCard.has_value() && ptIn(x, y, L.plyField)) {
            return openExplicit({hum.fieldCard->cardId, hum.fieldCard->foil, hum.fieldCard->fullArt});
        }
        if (opp.fieldCard.has_value() && ptIn(x, y, L.oppField)) {
            return openExplicit({opp.fieldCard->cardId, opp.fieldCard->foil, opp.fieldCard->fullArt});
        }
        if (!hum.graveyard.empty() && ptIn(x, y, L.plyGrave)) {
            const auto& g = hum.graveyard.back();
            return openExplicit({g.cardId, g.foil, g.fullArt});
        }
        if (!opp.graveyard.empty() && ptIn(x, y, L.oppGrave)) {
            const auto& g = opp.graveyard.back();
            return openExplicit({g.cardId, g.foil, g.fullArt});
        }
        return false;
    }

    if (screen_ == TcgScreen::DeckBuilder && !deckRenameModalOpen_) {
        AlbumLayout AL{offloadHandToSecondScreen_};
        if (ptIn(x, y, AL.inspCardRect)) {
            hasExplicitZoomCard_ = false;
            return tryCycleOrOpenZoom();
        }
        const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
        const auto& dcards = profile_.decks.empty() ? std::vector<TcgCardVariantKey>{} : profile_.decks[static_cast<size_t>(dIdx)].cards;
        for (int r = 0; r <= AlbumLayout::kVisRows; ++r) {
            for (int c = 0; c < AlbumLayout::kCols; ++c) {
                const int idx = (deckScrollRow_ + r) * AlbumLayout::kCols + c;
                if (idx >= static_cast<int>(dcards.size())) continue;
                if (y < AL.gridArea.y + AL.gridArea.h && ptIn(x, y, AL.cellRect(r, c))) {
                    return openExplicit(dcards[static_cast<size_t>(idx)]);
                }
            }
        }
        auto colEntries = buildDeckCollectionEntries();
        for (int r = 0; r <= AlbumLayout::kColVisRows; ++r) {
            for (int c = 0; c < AlbumLayout::kColCols; ++c) {
                const int idx = (deckColScrollRow_ + r) * AlbumLayout::kColCols + c;
                if (idx >= static_cast<int>(colEntries.size())) continue;
                if (y < AL.collectionArea.y + AL.collectionArea.h && ptIn(x, y, AL.colCellRect(r, c))) {
                    const auto& ce = colEntries[static_cast<size_t>(idx)];
                    return openExplicit({ce.cardId, ce.foil, ce.fullArt});
                }
            }
        }
        return false;
    }

    if (screen_ == TcgScreen::Album) {
        AlbumCatalogLayout ACL{offloadHandToSecondScreen_};
        if (ptIn(x, y, ACL.inspCardRect)) {
            hasExplicitZoomCard_ = false;
            return tryCycleOrOpenZoom();
        }
        auto entries = buildAlbumCatalogEntries();
        for (int r = 0; r < AlbumCatalogLayout::kVisRows; ++r) {
            for (int c = 0; c < AlbumCatalogLayout::kCols; ++c) {
                const int idx = (albumScrollRow_ + r) * AlbumCatalogLayout::kCols + c;
                if (idx >= static_cast<int>(entries.size())) continue;
                if (ptIn(x, y, ACL.cellRect(r, c)) && entries[static_cast<size_t>(idx)].totalOwned() > 0) {
                    albumFocusIdx_ = idx;
                    hasExplicitZoomCard_ = false;
                    return tryCycleOrOpenZoom();
                }
            }
        }
    }
    return false;
}

void TcgUi::handlePointerUp(int x, int y) {
    activeScrollbarDrag_ = 0;
    touchHoldActive_ = false;
    touchHoldSec_ = 0.0f;
    albumSellPointerHeld_ = false;
    if (!albumSellKeyHeld_) albumSellHoldSec_ = 0.0f;
    if (boosterDragging_) {
        if (x >= 0) {
            boosterDragDx_ = static_cast<float>(x - boosterDragStartX_);
        }
        boosterDragging_ = false;
        if (std::abs(boosterDragDx_) >= 75.0f) {
            startBoosterCardFling(boosterDragDx_ < 0.0f ? -1 : 1);
        } else if (std::abs(boosterDragDx_) < 18.0f) {
            startBoosterCardFling(1);
        } else {
            boosterDragDx_ = 0.0f;
        }
        return;
    }
    if (touchHoldTriggered_) {
        touchHoldTriggered_ = false;
        dragAttackerSlot_ = -1;
        draggingAttacker_ = false;
        dragPressHandIdx_ = -1;
        draggingHandCard_ = false;
        return;
    }

    if (dragAttackerSlot_ >= 0 && screen_ == TcgScreen::DuelArena && engine_.isActive() &&
        !duelPaused_ && !engine_.isGameOver() && !engine_.hasPendingTrapPrompt()) {
        const int attSlot = dragAttackerSlot_;
        const bool wasDragging = draggingAttacker_;
        const int dropX = (x >= 0) ? x : dragCurX_;
        const int dropY = (y >= 0) ? y : dragCurY_;
        dragAttackerSlot_ = -1;
        draggingAttacker_ = false;

        const int myIdx = duelMyPlayerIdx();
        const int oppIdx = 1 - myIdx;
        if (engine_.activePlayer() != myIdx || !engine_.canCreatureAttack(myIdx, attSlot)) return;

        DuelLayout L{offloadHandToSecondScreen_};
        if (wasDragging) {
            const auto& opp = engine_.player(oppIdx);
            int targetSlot = -2;
            for (int os = 0; os < 4; ++os) {
                if (opp.creatures[static_cast<size_t>(os)].has_value() && ptIn(dropX, dropY, L.oppCreatures[static_cast<size_t>(os)])) {
                    targetSlot = os;
                    break;
                }
            }
            if (targetSlot == -2 && engine_.canAttackDirect(myIdx, attSlot) &&
                (ptIn(dropX, dropY, L.oppPvBox) || dropY < 110)) {
                targetSlot = -1;
            }
            if (targetSlot >= -1) {
                if (kExpandedArena && engine_.stage() == TurnStage::Main) {
                    advanceHumanPhase();
                    if (engine_.stage() != TurnStage::Combat) return;
                }
                if (performDuelMove(DuelMove::Attack, attSlot, targetSlot)) {
                    duelMode_ = DuelInputMode::BrowseBoard;
                    duelBoardSlot_ = attSlot;
                    clampDuelSelection();
                    consumeEngineVisualEvents();
                    checkAndAwardDuelResult();
                } else if (tutorialLesson_ < 0 && engine_.canCreatureAttack(myIdx, attSlot)) {
                    showNotice(engine_.hasEnemyGuardCreature(myIdx)
                                   ? tcgText("Você deve atacar o Guardião inimigo primeiro!")
                                   : tcgText("Alvo inválido para ataque."),
                               2.6f);
                }
            }
            return;
        }

        // Plain click/tap without drag -> pointer-down already toggled SelectAttackTarget / BrowseBoard!
        return;
    }

    if (dragPressHandIdx_ >= 0 && screen_ == TcgScreen::DuelArena && engine_.isActive() &&
        !duelPaused_ && !engine_.isGameOver() && !engine_.hasPendingTrapPrompt()) {
        const int idx = dragPressHandIdx_;
        const bool wasDragging = draggingHandCard_;
        const int dropX = (x >= 0) ? x : dragCurX_;
        const int dropY = (y >= 0) ? y : dragCurY_;
        dragPressHandIdx_ = -1;
        draggingHandCard_ = false;
        dragHoverFriendlySlot_ = -1;

        const int myIdx = duelMyPlayerIdx();
        const int oppIdx = 1 - myIdx;
        const auto& hum = engine_.player(myIdx);
        const auto& opp = engine_.player(oppIdx);
        if (idx < 0 || idx >= static_cast<int>(hum.hand.size()) || engine_.activePlayer() != myIdx) return;

        if (!wasDragging) {
            // Single click / tap on hand card -> play immediately!
            duelMode_ = DuelInputMode::BrowseHand;
            setDuelPhase(DuelPhase::Main, false);
            pendingHandCardIdx_ = -1;
            duelHandIdx_ = idx;
            beginPlayingHandCard(idx);
            consumeEngineVisualEvents();
            return;
        }

        // Drag-and-Drop release onto the arena!
        const TcgCardDef* def = TcgCatalog::shared().findCard(hum.hand[static_cast<size_t>(idx)].cardId);
        if (!def || !engine_.canPlayCardFromHand(myIdx, idx)) return;
        DuelLayout L{offloadHandToSecondScreen_};
        if (dropY >= 760) return; // Dropped back in hand area -> cancel drag cleanly

        if (def->kind == TcgCardKind::Energy) {
            for (int s = 0; s < 4; ++s) {
                if (hum.creatures[static_cast<size_t>(s)].has_value() && ptIn(dropX, dropY, L.plyCreatures[static_cast<size_t>(s)])) {
                    if (performDuelMove(DuelMove::Attach, idx, s)) {
                        duelMode_ = DuelInputMode::BrowseHand;
                        clampDuelSelection();
                        consumeEngineVisualEvents();
                        checkAndAwardDuelResult();
                    }
                    return;
                }
            }
            // Dropped on board outside any creature -> Free Reserve!
            if (performDuelMove(DuelMove::Reserve, idx)) {
                duelMode_ = DuelInputMode::BrowseHand;
                clampDuelSelection();
                consumeEngineVisualEvents();
                checkAndAwardDuelResult();
            }
            return;
        }
        if (def->kind == TcgCardKind::Equipment) {
            for (int s = 0; s < 4; ++s) {
                if (engine_.canEquipOnCreature(myIdx, idx, s) && ptIn(dropX, dropY, L.plyCreatures[static_cast<size_t>(s)])) {
                    if (performDuelMove(DuelMove::Equipment, idx, s)) {
                        duelMode_ = DuelInputMode::BrowseHand;
                        clampDuelSelection();
                        consumeEngineVisualEvents();
                        checkAndAwardDuelResult();
                    }
                    return;
                }
            }
            duelHandIdx_ = idx;
            beginPlayingHandCard(idx);
            consumeEngineVisualEvents();
            return;
        }
        if (def->kind == TcgCardKind::Spell) {
            if (def->effectId == TcgEffectId::SpellHealCreature ||
                def->effectId == TcgEffectId::SpellBuffCreature ||
                def->effectId == TcgEffectId::SpellTransferEnergy) {
                for (int s = 0; s < 4; ++s) {
                    if (hum.creatures[static_cast<size_t>(s)].has_value() && ptIn(dropX, dropY, L.plyCreatures[static_cast<size_t>(s)])) {
                        if (performDuelMove(DuelMove::Spell, idx, s)) {
                            duelMode_ = DuelInputMode::BrowseHand;
                            clampDuelSelection();
                            consumeEngineVisualEvents();
                            checkAndAwardDuelResult();
                        }
                        return;
                    }
                }
            } else if (def->effectId == TcgEffectId::SpellDamageCreature ||
                       def->effectId == TcgEffectId::SpellFreezeEnemy ||
                       def->effectId == TcgEffectId::SpellDestroyWeakCreature) {
                for (int s = 0; s < 4; ++s) {
                    if (opp.creatures[static_cast<size_t>(s)].has_value() && ptIn(dropX, dropY, L.oppCreatures[static_cast<size_t>(s)])) {
                        if (performDuelMove(DuelMove::Spell, idx, s)) {
                            duelMode_ = DuelInputMode::BrowseHand;
                            clampDuelSelection();
                            consumeEngineVisualEvents();
                            checkAndAwardDuelResult();
                        }
                        return;
                    }
                }
            }
            duelHandIdx_ = idx;
            beginPlayingHandCard(idx);
            consumeEngineVisualEvents();
            return;
        }
        // Creature, Field, Trap dropped onto board -> play immediately!
        duelHandIdx_ = idx;
        beginPlayingHandCard(idx);
        consumeEngineVisualEvents();
        return;
    }
    dragPressHandIdx_ = -1;
    draggingHandCard_ = false;
    dragHoverFriendlySlot_ = -1;
}

bool TcgUi::wantsTextInput() const {
    return screen_ == TcgScreen::DeckBuilder && deckRenameModalOpen_;
}

void TcgUi::typeText(std::string_view utf8) {
    if (!wantsTextInput()) return;
    for (char ch : utf8) {
        if (ch == '\b') {
            while (!deckRenameBuffer_.empty() && (static_cast<unsigned char>(deckRenameBuffer_.back()) & 0xC0) == 0x80) {
                deckRenameBuffer_.pop_back();
            }
            if (!deckRenameBuffer_.empty()) deckRenameBuffer_.pop_back();
        } else if (ch == '\n' || ch == '\r') {
            if (deckRenameFocus_ == 1) {
                deckRenameModalOpen_ = false;
                return;
            }
            if (!profile_.decks.empty()) {
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                std::string trimmed = deckRenameBuffer_;
                while (!trimmed.empty() && trimmed.front() == ' ') trimmed.erase(trimmed.begin());
                while (!trimmed.empty() && trimmed.back() == ' ') trimmed.pop_back();
                if (!trimmed.empty()) {
                    profile_.decks[static_cast<size_t>(dIdx)].name = trimmed;
                    markProfileDirty();
                    showNotice(tcgText("Deck renomeado!"), 1.8f);
                }
            }
            deckRenameModalOpen_ = false;
            return;
        } else if (static_cast<unsigned char>(ch) >= 0x20 && (deckRenameBuffer_.size() < 28 || (ch & 0xC0) == 0x80)) {
            if (ch == ' ' && deckRenameBuffer_.empty()) continue;
            deckRenameBuffer_ += ch;
        }
    }
}

void TcgUi::openDeckRenameFlow() {
    if (profile_.decks.empty()) return;
    const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    const auto& dk = profile_.decks[static_cast<size_t>(dIdx)];
    if (platform::openSystemKeyboard(tcgText("Renomear Deck"), deckDisplayName(dk.name), 28, platform::KeyboardKind::Text)) {
        deckRenameKeyboardOpen_ = true;
    } else {
        deckRenameModalOpen_ = true;
        deckRenameBuffer_ = std::string(deckDisplayName(dk.name));
        deckRenameFocus_ = 0;
    }
}

void TcgUi::sortDeckEnergiesToEnd(TcgDeck& deck, bool applySortMode) const {
    const auto& cat = TcgCatalog::shared();
    std::stable_sort(deck.cards.begin(), deck.cards.end(), [&](const TcgCardVariantKey& a, const TcgCardVariantKey& b) {
        const TcgCardDef* da = cat.findCard(a.cardId);
        const TcgCardDef* db = cat.findCard(b.cardId);
        const bool ea = da && da->isBasicEnergy();
        const bool eb = db && db->isBasicEnergy();
        if (ea != eb) return !ea; // Basic Energies ALWAYS grouped at the VERY END of the deck!
        if (ea && eb) {
            if (da->element != db->element) return static_cast<int>(da->element) < static_cast<int>(db->element);
            if (a.cardId != b.cardId) return a.cardId < b.cardId;
            return a.foil > b.foil;
        }
        if (applySortMode && da && db) {
            if (deckSortMode_ == 0 && da->cost != db->cost) return da->cost < db->cost;
            if (deckSortMode_ == 1 && da->atk != db->atk) return da->atk > db->atk;
            if (deckSortMode_ == 2 && da->rarity != db->rarity) return static_cast<int>(da->rarity) > static_cast<int>(db->rarity);
            if (deckSortMode_ == 3 && da->name != db->name) return da->name < db->name;
            if (a.cardId != b.cardId) return a.cardId < b.cardId;
            if (a.fullArt != b.fullArt) return a.fullArt > b.fullArt;
            return a.foil > b.foil;
        }
        return false;
    });
}

std::vector<TcgUi::AlbumRowEntry> TcgUi::buildDeckCollectionEntries() const {
    const auto& cat = TcgCatalog::shared();
    std::vector<AlbumRowEntry> colOut;
    const int dIdx = profile_.decks.empty()
                         ? 0
                         : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    std::map<TcgCardVariantKey, int> inDeckMap;
    if (!profile_.decks.empty()) {
        for (const auto& ck : profile_.decks[static_cast<size_t>(dIdx)].cards) inDeckMap[ck]++;
    }
    for (const auto& ce : profile_.collection) {
        if (ce.count <= 0) continue;
        const TcgCardVariantKey vk = ce.key();
        const TcgCardDef* def = cat.findCard(vk.cardId);
        if (!def) continue;
        if (!matchesDeckElementMask(deckElementMask_, def->element)) continue;
        if (!matchesDeckKindMask(deckKindMask_, def->kind)) continue;
        const int inDk = inDeckMap.count(vk) ? inDeckMap[vk] : 0;
        if (deckAvailableOnly_ && ce.count <= inDk) continue;
        colOut.push_back({vk.cardId, vk.foil, vk.fullArt, ce.count, inDk});
    }
    std::sort(colOut.begin(), colOut.end(), [&](const AlbumRowEntry& a, const AlbumRowEntry& b) {
        const TcgCardDef* da = cat.findCard(a.cardId);
        const TcgCardDef* db = cat.findCard(b.cardId);
        if (da && db) {
            if (deckSortMode_ == 0 && da->cost != db->cost) return da->cost < db->cost;
            if (deckSortMode_ == 1 && da->atk != db->atk) return da->atk > db->atk;
            if (deckSortMode_ == 2 && da->rarity != db->rarity) return static_cast<int>(da->rarity) > static_cast<int>(db->rarity);
            if (deckSortMode_ == 3 && da->name != db->name) return da->name < db->name;
        }
        if (a.cardId != b.cardId) return a.cardId < b.cardId;
        if (a.fullArt != b.fullArt) return a.fullArt > b.fullArt;
        return a.foil > b.foil;
    });
    return colOut;
}

bool TcgUi::resolveDeckInspectorCard(TcgCardVariantKey& outKey) const {
    const int dIdx = profile_.decks.empty()
                         ? 0
                         : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    const auto& dcards = profile_.decks.empty() ? std::vector<TcgCardVariantKey>{}
                                                : profile_.decks[static_cast<size_t>(dIdx)].cards;
    const int dFocus = dcards.empty() ? -1 : std::clamp(deckFocusIdx_, 0, static_cast<int>(dcards.size()) - 1);
    const auto colEntries = buildDeckCollectionEntries();
    const int cFocus = colEntries.empty() ? -1 : std::clamp(deckColFocusIdx_, 0, static_cast<int>(colEntries.size()) - 1);

    if ((deckZone_ == DeckZone::CollectionGrid || deckZone_ == DeckZone::ElemTabs || deckZone_ == DeckZone::FilterBar) && cFocus >= 0) {
        const auto& ce = colEntries[static_cast<size_t>(cFocus)];
        outKey = {ce.cardId, ce.foil, ce.fullArt};
        return true;
    }
    if (deckZone_ == DeckZone::Inspector && !deckPopoverCard_.cardId.empty()) {
        outKey = deckPopoverCard_;
        return true;
    }
    if (dFocus >= 0) {
        outKey = dcards[static_cast<size_t>(dFocus)];
        return true;
    }
    if (cFocus >= 0) {
        const auto& ce = colEntries[static_cast<size_t>(cFocus)];
        outKey = {ce.cardId, ce.foil, ce.fullArt};
        return true;
    }
    return false;
}

std::vector<TcgUi::AlbumCatalogEntry> TcgUi::buildAlbumCatalogEntries() const {
    const auto& cat = TcgCatalog::shared();
    std::vector<AlbumCatalogEntry> out;
    auto hasSellableCopy = [&](const AlbumCatalogEntry& row) {
        int av = 0;
        if (row.fullArtSlot) return cat.canSellVariant(profile_, {row.cardId, false, true}, av) && av > 0;
        return (cat.canSellVariant(profile_, {row.cardId, false, false}, av) && av > 0) ||
               (cat.canSellVariant(profile_, {row.cardId, true, false}, av) && av > 0);
    };
    auto pushIfMatches = [&](AlbumCatalogEntry row, const TcgCardDef& def) {
        if (!matchesDeckElementMask(albumElementMask_, def.element)) return;
        if (!matchesDeckKindMask(albumKindMask_, def.kind)) return;
        const int total = row.totalOwned();
        if (albumCatalogFilter_ == AlbumCatalogFilter::Missing && total > 0) return;
        if (albumCatalogFilter_ == AlbumCatalogFilter::Owned && total == 0) return;
        if (albumCatalogFilter_ == AlbumCatalogFilter::Sellable && !hasSellableCopy(row)) return;
        out.push_back(std::move(row));
    };

    // 1. Base / Foil non-energy slots (#001 .. #095)
    for (const auto& def : cat.cards()) {
        if (def.isBasicEnergy()) continue;
        AlbumCatalogEntry row;
        row.cardId = def.id;
        row.fullArtSlot = false;
        row.ownedNormal = cat.ownedCount(profile_, {def.id, false, false});
        row.ownedFoil = cat.ownedCount(profile_, {def.id, true, false});
        row.ownedFullArt = def.hasFullArt ? cat.ownedCount(profile_, {def.id, false, true}) : 0;
        pushIfMatches(std::move(row), def);
    }

    // 2. Separate Bonus Full-Art slots (never overwrite normal slots!)
    int bonusIdx = 0;
    for (const auto& def : cat.cards()) {
        if (def.isBasicEnergy() || !def.hasFullArt) continue;
        ++bonusIdx;
        AlbumCatalogEntry row;
        row.cardId = def.id;
        row.fullArtSlot = true;
        row.bonusIndex = bonusIdx;
        row.ownedNormal = cat.ownedCount(profile_, {def.id, false, false});
        row.ownedFoil = cat.ownedCount(profile_, {def.id, true, false});
        row.ownedFullArt = cat.ownedCount(profile_, {def.id, false, true});
        pushIfMatches(std::move(row), def);
    }

    // 3. Basic Energy slots — ALWAYS the final elements of the set's Album!
    for (const auto& def : cat.cards()) {
        if (!def.isBasicEnergy()) continue;
        AlbumCatalogEntry row;
        row.cardId = def.id;
        row.fullArtSlot = false;
        row.ownedNormal = cat.ownedCount(profile_, {def.id, false, false});
        row.ownedFoil = cat.ownedCount(profile_, {def.id, true, false});
        row.ownedFullArt = 0;
        pushIfMatches(std::move(row), def);
    }

    if (albumSortMode_ != 0) {
        std::stable_sort(out.begin(), out.end(), [&](const AlbumCatalogEntry& a, const AlbumCatalogEntry& b) {
            const TcgCardDef* da = cat.findCard(a.cardId);
            const TcgCardDef* db = cat.findCard(b.cardId);
            if (!da || !db) return a.cardId < b.cardId;
            if (albumSortMode_ == 1) { // Raridade ↓
                if (da->rarity != db->rarity) return static_cast<int>(da->rarity) > static_cast<int>(db->rarity);
            } else if (albumSortMode_ == 2) { // ATK ↓
                if (da->atk != db->atk) return da->atk > db->atk;
            } else if (albumSortMode_ == 3) { // Cópias ↓
                if (a.totalOwned() != b.totalOwned()) return a.totalOwned() > b.totalOwned();
            }
            return a.cardId < b.cardId;
        });
    }
    return out;
}

bool TcgUi::executeAlbumSellSelectedCard() {
    if (albumDeckPickerMode_ || !albumCardSelected_) return false;
    const auto& cat = TcgCatalog::shared();
    auto entries = buildAlbumCatalogEntries();
    if (entries.empty()) return false;
    const int idx = std::clamp(albumFocusIdx_, 0, static_cast<int>(entries.size()) - 1);
    const auto& sel = entries[static_cast<size_t>(idx)];
    if (sel.totalOwned() <= 0) return false;

    std::vector<TcgCardVariantKey> sellOrder;
    if (sel.fullArtSlot) {
        sellOrder.push_back({sel.cardId, false, true});
    } else {
        sellOrder.push_back({sel.cardId, false, false});
        sellOrder.push_back({sel.cardId, true,  false});
    }
    bool attempted = false;
    for (const auto& vk : sellOrder) {
        int available = 0;
        if (!cat.canSellVariant(profile_, vk, available) || available <= 0) continue;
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
            if (refreshed.empty()) {
                albumCardSelected_ = false;
                albumFocusIdx_ = 0;
                albumScrollRow_ = 0;
            } else {
                albumFocusIdx_ = std::clamp(albumFocusIdx_, 0, static_cast<int>(refreshed.size()) - 1);
            }
            showNotice(tcgText("Carta vendida por +") + fmtDots(earned) + tcgText(" Gold!"), 2.4f);
            return true;
        }
        showNotice(tcgText("Venda não confirmada."), 2.6f);
        return false;
    }
    if (!attempted) {
        showNotice(tcgText("Esta carta está em um deck ou sem cópias extras."), 2.6f);
    }
    return false;
}

int TcgUi::sellAllExtraCards() {
    const auto& cat = TcgCatalog::shared();
    int totalGold = 0;
    int totalSold = 0;
    std::vector<TcgCardVariantKey> keys;
    keys.reserve(profile_.collection.size());
    for (const auto& ce : profile_.collection) {
        if (ce.count > 0) keys.push_back(ce.key());
    }
    for (const auto& vk : keys) {
        int avail = 0;
        while (cat.canSellVariant(profile_, vk, avail) && avail > 0) {
            int earned = 0;
            if (onlineSale) {
                earned = onlineSale(vk);
                if (earned <= 0) break;
                int tmp = 0;
                cat.sellOneFromCollection(profile_, vk, tmp);
            } else if (cat.sellOneFromCollection(profile_, vk, earned)) {
                gold_ += earned;
                const TcgCardDef* def = cat.findCard(vk.cardId);
                queueGoldDelta(earned, tcgText("Venda TCG: ") + (def ? def->name : vk.cardId));
            } else {
                break;
            }
            totalGold += earned;
            ++totalSold;
        }
    }
    if (totalSold > 0) {
        markProfileDirty();
        showNotice(std::string(tcgText("Extras vendidas: ")) + std::to_string(totalSold) +
                   "  (+" + std::to_string(totalGold) + " Gold)");
    } else {
        showNotice(tcgText("Nenhuma cópia extra disponível para venda."));
    }
    return totalGold;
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
    const auto& hum = engine_.player(duelMyPlayerIdx());
    if (hum.hand.empty()) {
        duelHandIdx_ = 0;
    } else {
        duelHandIdx_ = std::clamp(duelHandIdx_, 0, static_cast<int>(hum.hand.size()) - 1);
    }
    duelBoardSlot_ = std::clamp(duelBoardSlot_, 0, 3);
}

void TcgUi::beginPlayingHandCard(int handIdx) {
    const auto& cat = TcgCatalog::shared();
    const int myIdx = duelMyPlayerIdx();
    const int oppIdx = 1 - myIdx;
    const auto& hum = engine_.player(myIdx);
    if (handIdx < 0 || handIdx >= static_cast<int>(hum.hand.size())) return;
    std::string reason;
    if (!engine_.canPlayCardFromHand(myIdx, handIdx, &reason)) {
        showNotice(reason.empty() ? tcgText("Não é possível jogar esta carta agora.") : reason, 2.6f);
        return;
    }
    const TcgCardDef* def = cat.findCard(hum.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def) return;
    if (tutorialLesson_ >= 0 && !checkTutorialHandCardAllowed(handIdx)) return;

    if (def->kind == TcgCardKind::Energy) {
        // When no friendly creature exists on board, add Energy directly to Free Reserve (skip modal!)
        if (!engine_.hasAnyFriendlyCreature(myIdx)) {
            performDuelMove(DuelMove::Reserve, handIdx);
            clampDuelSelection();
            consumeEngineVisualEvents();
            checkAndAwardDuelResult();
            return;
        }
        pendingHandCardIdx_ = handIdx;
        duelMode_ = DuelInputMode::EnergyChoice;
        energyChoiceIdx_ = 0;
        if (tutorialLesson_ >= 0 && tutorialStepIdx_ >= 0 &&
            tutorialStepIdx_ < static_cast<int>(tutorialSteps_.size()) &&
            tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)].action == TutorialExpectedAction::PlayEnergyReserve) {
            energyChoiceIdx_ = 1;
        }
        return;
    }
    if (def->kind == TcgCardKind::Creature) {
        if (engine_.canActivateEtbOnSummon(myIdx, handIdx)) {
            if (def->effectId == TcgEffectId::OnEnterAttachFreeEnergy && !hum.freeEnergies.empty()) {
                pendingHandCardIdx_ = handIdx;
                freeEnergyAttachMask_ = 0;
                freeEnergyAttachMax_ = std::max(1, def->effectParam);
                freeEnergyPickerFocus_ = 0;
                duelMode_ = DuelInputMode::SelectFreeEnergyAttach;
                return;
            }
            if (def->effectId == TcgEffectId::OnEnterDamageEnemy) {
                pendingHandCardIdx_ = handIdx;
                duelMode_ = DuelInputMode::SelectEnemySlot;
                duelTargetSlot_ = -1; // Default Opponent PV if no creatures, or first enemy creature
                for (int s = 0; s < 4; ++s) {
                    if (engine_.player(oppIdx).creatures[static_cast<size_t>(s)].has_value()) {
                        duelTargetSlot_ = s;
                        break;
                    }
                }
                return;
            }
            if (def->effectId == TcgEffectId::OnEnterFreezeEnemy ||
                def->effectId == TcgEffectId::OnEnterFreezeAndDrawAbility) {
                int firstEnemy = -1;
                for (int s = 0; s < 4; ++s) {
                    if (engine_.player(oppIdx).creatures[static_cast<size_t>(s)].has_value()) {
                        firstEnemy = s;
                        break;
                    }
                }
                if (firstEnemy >= 0) {
                    pendingHandCardIdx_ = handIdx;
                    duelMode_ = DuelInputMode::SelectEnemySlot;
                    duelTargetSlot_ = firstEnemy;
                    return;
                }
            }
            if (def->effectId == TcgEffectId::OnEnterReviveBase) {
                int emptySlots = 0;
                for (int s = 0; s < 4; ++s) {
                    if (!hum.creatures[static_cast<size_t>(s)].has_value()) ++emptySlots;
                }
                pendingGraveyardChoices_.clear();
                for (int gi = static_cast<int>(hum.graveyard.size()) - 1; gi >= 0; --gi) {
                    const TcgCardDef* gd = cat.findCard(hum.graveyard[static_cast<size_t>(gi)].cardId);
                    if (gd && gd->kind == TcgCardKind::Creature && gd->cost <= 1) {
                        pendingGraveyardChoices_.push_back(gi);
                    }
                }
                if (emptySlots >= 2 && !pendingGraveyardChoices_.empty()) {
                    pendingHandCardIdx_ = handIdx;
                    graveyardPickerFocusIdx_ = 0;
                    duelMode_ = DuelInputMode::SelectGraveyardCard;
                    return;
                }
            }
        }
        const bool hadOnEnter = TcgEngine::isOnEnterEffect(def->effectId) &&
                                def->effectId != TcgEffectId::OnEnterAttachFreeEnergy;
        const bool canEtb = engine_.canActivateEtbOnSummon(myIdx, handIdx);
        const std::string summonedName = def->name;
        if (performDuelMove(DuelMove::Summon, handIdx, -1, -2) && hadOnEnter && !canEtb) {
            showNotice(summonedName + tcgText(" entrou sem efeito: faltou 1 energia extra pronta!"), 3.4f);
        }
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
            if (engine_.canEquipOnCreature(myIdx, handIdx, s)) { duelTargetSlot_ = s; break; }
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
            const auto& opp = engine_.player(oppIdx);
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
    if (nav.up || nav.down || nav.left || nav.right || nav.accept || nav.back || nav.esc ||
        nav.l1 || nav.r1 || nav.l2 || nav.r2 || nav.l3 || nav.r3 || nav.triangle || nav.square || nav.options) {
        usingPointerInput_ = false;
    }
    if (screen_ == TcgScreen::DeckBuilder && deckRenameModalOpen_) {
        if (nav.back || nav.esc) {
            deckRenameModalOpen_ = false;
        } else if (nav.left || nav.right || nav.up || nav.down) {
            deckRenameFocus_ = 1 - deckRenameFocus_;
        } else if (nav.accept) {
            if (deckRenameFocus_ == 0) typeText("\n");
            else deckRenameModalOpen_ = false;
        }
        return;
    }
    if (supportQrOpen()) {
        if (nav.back || nav.esc || nav.accept) {
            supportCheckoutUrl_.clear();
            supportCheckoutRef_.clear();
            supportOpenedInBrowser_ = false;
            supportConfirmed_ = false;
            if (supportOnly_) exitRequested_ = true;
        }
        return;
    }
    if (supportOnly_ && !supportAmountOpen_) {
        if (nav.back || nav.esc || nav.accept || nav.options || nav.up || nav.down || nav.left || nav.right) {
            exitRequested_ = true;
        }
        return;
    }
    if (zoomMode_ != CardZoomMode::Off) {
        handleZoomInput(nav);
        return;
    }
    if (onlineState_ == OnlineLobbyState::ReadyCheck && screen_ != TcgScreen::DuelArena) {
        const auto act = onlineReadyOverlay_.handleInput(nav);
        if (act == online::ReadyCheckAction::Accepted) respondOnlineReadyCheck(true);
        else if (act == online::ReadyCheckAction::Declined) respondOnlineReadyCheck(false);
        return;
    }

    const auto& cat = TcgCatalog::shared();

    switch (screen_) {
        case TcgScreen::MainMenu: {
            if (supportAmountOpen_) {
                if (nav.back || nav.esc) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                    if (supportOnly_) exitRequested_ = true;
                } else if (supportPilotCheckout_) {
                    if (nav.left || nav.right) {
                        supportFocusItem_ = (supportFocusItem_ == 7) ? 8 : 7;
                    } else if (nav.accept) {
                        if (supportFocusItem_ == 7) {
                            supportAmountOpen_ = false;
                            supportHoverBtn_ = -1;
                            if (supportOnly_) exitRequested_ = true;
                        } else if (supportCheckoutEnabled_ && gold_ >= 0) {
                            supportAmountOpen_ = false;
                            supportHoverBtn_ = -1;
                            supportRequested_ = true;
                        }
                    }
                } else {
                    supportHoverBtn_ = -1;
                    if (nav.left) {
                        if (supportFocusItem_ >= 0 && supportFocusItem_ <= 3) {
                            supportFocusItem_ = (supportFocusItem_ + 3) % 4;
                        } else if (supportFocusItem_ >= 4 && supportFocusItem_ <= 6) {
                            supportFocusItem_ = (supportFocusItem_ == 4) ? 6 : (supportFocusItem_ - 1);
                        } else {
                            supportFocusItem_ = (supportFocusItem_ == 7) ? 8 : 7;
                        }
                    } else if (nav.right) {
                        if (supportFocusItem_ >= 0 && supportFocusItem_ <= 3) {
                            supportFocusItem_ = (supportFocusItem_ + 1) % 4;
                        } else if (supportFocusItem_ >= 4 && supportFocusItem_ <= 6) {
                            supportFocusItem_ = (supportFocusItem_ == 6) ? 4 : (supportFocusItem_ + 1);
                        } else {
                            supportFocusItem_ = (supportFocusItem_ == 7) ? 8 : 7;
                        }
                    } else if (nav.down) {
                        if (supportFocusItem_ <= 3) {
                            supportFocusItem_ = (supportFocusItem_ <= 1) ? 4 : (supportFocusItem_ == 2 ? 5 : 6);
                        } else if (supportFocusItem_ <= 6) {
                            supportFocusItem_ = (supportFocusItem_ == 4) ? 7 : 8;
                        } else {
                            supportFocusItem_ = (supportFocusItem_ == 7) ? 0 : 1;
                        }
                    } else if (nav.up) {
                        if (supportFocusItem_ <= 3) {
                            supportFocusItem_ = (supportFocusItem_ <= 1) ? 7 : 8;
                        } else if (supportFocusItem_ <= 6) {
                            supportFocusItem_ = (supportFocusItem_ == 4) ? 0 : (supportFocusItem_ == 5 ? 2 : 3);
                        } else {
                            supportFocusItem_ = (supportFocusItem_ == 7) ? 4 : 5;
                        }
                    } else if (nav.accept) {
                        if (supportFocusItem_ >= 0 && supportFocusItem_ <= 3) {
                            supportAmountMinor_ = kSupportPresetCents[static_cast<size_t>(supportFocusItem_)];
                            supportFocusItem_ = 8;
                        } else if (supportFocusItem_ == 4) {
                            supportAmountMinor_ = std::clamp(supportAmountMinor_ - kSupportSteps[supportStepIndex_], 100, 100000);
                        } else if (supportFocusItem_ == 5) {
                            supportAmountMinor_ = std::clamp(supportAmountMinor_ + kSupportSteps[supportStepIndex_], 100, 100000);
                        } else if (supportFocusItem_ == 6) {
                            supportStepIndex_ = (supportStepIndex_ + 1) % kSupportSteps.size();
                        } else if (supportFocusItem_ == 7) {
                            supportAmountOpen_ = false;
                            supportHoverBtn_ = -1;
                            if (supportOnly_) exitRequested_ = true;
                        } else if (supportFocusItem_ == 8 && supportCheckoutEnabled_ && gold_ >= 0) {
                            supportAmountOpen_ = false;
                            supportHoverBtn_ = -1;
                            supportRequested_ = true;
                        }
                    }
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
            } else if (nav.l2 || nav.r2) {
                const int step = nav.l2 ? (kAiTierCount - 1) : 1;
                selectedAiTier_ = static_cast<TcgAiTier>((static_cast<int>(selectedAiTier_) + step) % kAiTierCount);
            } else if (nav.triangle && !menuCarouselFocused_ && menuFocusIdx_ == 0) {
                openOpponentSelectScreen();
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
                    } else if (menuFocusIdx_ == 7) {
                        menuFocusIdx_ = 4;
                    } else {
                        menuFocusIdx_ -= 3;
                    }
                } else if (nav.down) {
                    if (menuFocusIdx_ < 3) menuFocusIdx_ += 3;
                    else if (menuFocusIdx_ <= 4) menuFocusIdx_ = 7;
                    else menuFocusIdx_ = 6;
                } else if (nav.left || nav.right) {
                    if (menuFocusIdx_ == 6 || menuFocusIdx_ == 7) {
                        menuFocusIdx_ = (menuFocusIdx_ == 6) ? 7 : 6;
                    } else {
                        const int row = menuFocusIdx_ < 3 ? 0 : 3;
                        const int count = 3;
                        menuFocusIdx_ = row + (menuFocusIdx_ - row + (nav.right ? 1 : count - 1)) % count;
                    }
                } else if (nav.accept) {
                    triggerMainMenuAction(menuFocusIdx_);
                }
            }
            break;
        }

        case TcgScreen::LocalRoomLobby: {
            if (nav.up || nav.left) {
                localLobbyFocus_ = (localLobbyFocus_ + 3) % 4;
            } else if (nav.down || nav.right) {
                localLobbyFocus_ = (localLobbyFocus_ + 1) % 4;
            } else if (nav.back || nav.esc) {
                if (onRoomLeave) onRoomLeave();
                screen_ = TcgScreen::MainMenu;
            } else if (nav.accept) {
                if (localLobbyFocus_ == 0) {
                    if (!profile_.decks.empty()) {
                        localLobbyDeckIdx_ = (localLobbyDeckIdx_ + 1) % static_cast<int>(profile_.decks.size());
                        profile_.activeDeckIdx = localLobbyDeckIdx_;
                        if (onRoomSelectDeck) onRoomSelectDeck(profile_.decks[static_cast<size_t>(localLobbyDeckIdx_)]);
                    }
                } else if (localLobbyFocus_ == 1) {
                    const int s = localRoomInfo_.localSeat;
                    const bool curReady = (s >= 0 && s <= 1) ? localRoomInfo_.seatReady[static_cast<size_t>(s)] : false;
                    if (onRoomToggleReady) onRoomToggleReady(!curReady);
                } else if (localLobbyFocus_ == 2) {
                    if (onRoomSpectate) onRoomSpectate();
                } else {
                    if (onRoomLeave) onRoomLeave();
                    screen_ = TcgScreen::MainMenu;
                }
            }
            break;
        }

        case TcgScreen::TutorialSelect: {
            if (nav.back || nav.esc) {
                screen_ = TcgScreen::MainMenu;
                break;
            }
            constexpr int kBackIdx = kTutorialLessonCount;
            if (nav.left) {
                if (tutorialFocusIdx_ == kBackIdx) tutorialFocusIdx_ = kTutorialLessonCount - 1;
                else {
                    const int row = tutorialFocusIdx_ / 3;
                    const int col = (tutorialFocusIdx_ % 3 + 2) % 3;
                    tutorialFocusIdx_ = row * 3 + col;
                }
            } else if (nav.right) {
                if (tutorialFocusIdx_ == kBackIdx) tutorialFocusIdx_ = 0;
                else {
                    const int row = tutorialFocusIdx_ / 3;
                    const int col = (tutorialFocusIdx_ % 3 + 1) % 3;
                    tutorialFocusIdx_ = row * 3 + col;
                }
            } else if (nav.up) {
                if (tutorialFocusIdx_ == kBackIdx) tutorialFocusIdx_ = 3;
                else if (tutorialFocusIdx_ < 3) tutorialFocusIdx_ = kBackIdx;
                else tutorialFocusIdx_ -= 3;
            } else if (nav.down) {
                if (tutorialFocusIdx_ == kBackIdx) tutorialFocusIdx_ = 0;
                else if (tutorialFocusIdx_ < 3) tutorialFocusIdx_ += 3;
                else tutorialFocusIdx_ = kBackIdx;
            } else if (nav.accept) {
                if (tutorialFocusIdx_ == kBackIdx) {
                    screen_ = TcgScreen::MainMenu;
                } else {
                    startTutorialLesson(tutorialFocusIdx_);
                }
            }
            break;
        }

        case TcgScreen::AiTierSelect: {
            if (nav.back || nav.esc) {
                screen_ = TcgScreen::MainMenu;
                break;
            }
            if (nav.left || nav.l2) {
                selectedAiTier_ = static_cast<TcgAiTier>((static_cast<int>(selectedAiTier_) + kAiTierCount - 1) % kAiTierCount);
                break;
            }
            if (nav.right || nav.r2) {
                selectedAiTier_ = static_cast<TcgAiTier>((static_cast<int>(selectedAiTier_) + 1) % kAiTierCount);
                break;
            }
            if (nav.triangle) {
                openOpponentSelectScreen();
                break;
            }
            if (nav.accept) {
                startDuelNow(selectedAiTier_);
                break;
            }
            break;
        }

        case TcgScreen::OnlineLobby: {
            if (onlinePinPad_.code.size() != 4 && onlinePinPad_.code.size() != 6) {
                onlinePinPad_.setCode(onlinePinPad_.code);
            }
            if (onlinePinPad_.editing) {
                if (onlinePinPad_.handleNumpadInput(nav) == online::PinPadAction::Confirmed) {
                    onlineFocusBtn_ = 3; // Auto-focus "× ENTRAR" inside Private Room Modal
                }
                break;
            }

            if (nav.l2 || nav.r2) {
                cycleOnlineActiveDeck(nav.r2 ? 1 : -1);
                break;
            }

            // Dedicated Private Room & 4-Digit PIN Modal (Progressive Disclosure)
            if (onlinePinModalOpen_ || onlineState_ == OnlineLobbyState::WaitingRoom) {
                onlinePinModalOpen_ = true;
                if (nav.square && onlineState_ == OnlineLobbyState::WaitingRoom) {
                    const bool hidden = onlinePinPad_.toggleStreamHidden();
                    showNotice(hidden
                                   ? tcgText("Modo Streamer ativo: PIN da sala oculto na tela (••••).")
                                   : tcgText("PIN da sala visível novamente."),
                               2.6f);
                    break;
                }
                if (nav.triangle && onlineState_ == OnlineLobbyState::WaitingRoom && !onlineCreatedRoomCode_.empty()) {
                    onlinePinPad_.requestCopy(onlineCreatedRoomCode_, copyToClipboard);
                    showNotice(tcgText("PIN ") + onlineCreatedRoomCode_ + tcgText(" copiado! Compartilhe com seu amigo."), 3.0f);
                    break;
                }
                if (nav.back || nav.esc) {
                    if (onlineState_ == OnlineLobbyState::WaitingRoom) {
                        cancelOnlineLobbyWait(true);
                    } else {
                        onlinePinModalOpen_ = false;
                        onlineFocusBtn_ = 1;
                    }
                    break;
                }

                const int maxSlot = static_cast<int>(onlinePinPad_.code.size()) - 1;
                if (onlineFocusBtn_ == 2 && (nav.left || nav.right)) {
                    if (nav.right && onlinePinPad_.cursor >= maxSlot) {
                        onlineFocusBtn_ = 3;
                    } else if (nav.left && onlinePinPad_.cursor <= 0) {
                        onlineFocusBtn_ = 1;
                    } else {
                        onlinePinPad_.cursor = std::clamp(onlinePinPad_.cursor + (nav.right ? 1 : -1), 0, maxSlot);
                    }
                    break;
                }
                if (onlineFocusBtn_ == 1 && nav.right) {
                    onlineFocusBtn_ = 2;
                    onlinePinPad_.cursor = 0;
                    break;
                }
                if (onlineFocusBtn_ == 3 && nav.left) {
                    onlineFocusBtn_ = 1;
                    break;
                }
                if (nav.up) {
                    if (onlineFocusBtn_ == 3) onlineFocusBtn_ = 2;
                    else if (onlineFocusBtn_ == 2) onlineFocusBtn_ = 1;
                    else if (onlineFocusBtn_ == 1) onlineFocusBtn_ = 4;
                    else onlineFocusBtn_ = 3;
                    break;
                }
                if (nav.down) {
                    if (onlineFocusBtn_ == 1) onlineFocusBtn_ = 2;
                    else if (onlineFocusBtn_ == 2) onlineFocusBtn_ = 3;
                    else if (onlineFocusBtn_ == 3) onlineFocusBtn_ = 4;
                    else onlineFocusBtn_ = 1;
                    break;
                }
                if (nav.accept) {
                    if (onlineFocusBtn_ == 1) {
                        if (onlineState_ == OnlineLobbyState::WaitingRoom) cancelOnlineLobbyWait(true);
                        else createOnlinePrivateRoom();
                    } else if (onlineFocusBtn_ == 2) {
                        if (onlineState_ == OnlineLobbyState::Idle) {
                            onlinePinPad_.openNumpad(onlinePinPad_.cursor);
                        }
                    } else if (onlineFocusBtn_ == 3) {
                        if (onlineState_ != OnlineLobbyState::WaitingRoom) {
                            joinOnlinePrivateRoom();
                        }
                    } else {
                        if (onlineState_ == OnlineLobbyState::WaitingRoom) cancelOnlineLobbyWait(true);
                        onlinePinModalOpen_ = false;
                        onlineFocusBtn_ = 1;
                    }
                    break;
                }
                break;
            }

            // Main Stage (Ranked is greyed out and non-selectable for now)
            if (nav.l1 || nav.r1) {
                onlineRankedTab_ = false;
                break;
            }
            if (nav.triangle) {
                if (onlineState_ == OnlineLobbyState::SearchingQueue && onlineWaitElapsedSec_ >= 30.0f) {
                    openAiTierSelectScreen();
                } else if (onlineState_ == OnlineLobbyState::Idle && onlineIncomingInvite_.active) {
                    joinOnlinePrivateRoom(onlineIncomingInvite_.roomCode);
                } else if (onlineState_ == OnlineLobbyState::Idle && !onlineDirectPeers_.empty()) {
                    onlinePinModalOpen_ = true;
                    onlineFocusBtn_ = 1;
                    createOnlinePrivateRoom(onlineDirectPeers_.front().xuid);
                }
                break;
            }
            if (nav.back || nav.esc) {
                if (onlineState_ == OnlineLobbyState::SearchingQueue) {
                    // Keep Background Queue alive while roaming the entire Loft!
                    screen_ = TcgScreen::MainMenu;
                    showNotice(tcgText("Busca Casual continua em segundo plano! Explore o Loft livremente."), 3.4f);
                } else {
                    screen_ = TcgScreen::MainMenu;
                }
                break;
            }
            if (dualScreen_ && (nav.left || nav.right || nav.up || nav.down)) {
                const bool idle = onlineState_ == OnlineLobbyState::Idle;
                const bool peerAvailable = onlineIncomingInvite_.active || !onlineDirectPeers_.empty();
                switch (onlineFocusBtn_) {
                    case 4:
                        if (nav.down || nav.right) onlineFocusBtn_ = idle ? 7 : 0;
                        break;
                    case 7:
                        if (nav.up) onlineFocusBtn_ = 4;
                        else if (nav.right) onlineFocusBtn_ = 1;
                        else if (nav.down) onlineFocusBtn_ = 0;
                        break;
                    case 1:
                        if (nav.up) onlineFocusBtn_ = peerAvailable ? 10 : 4;
                        else if (nav.left) onlineFocusBtn_ = 7;
                        else if (nav.down) onlineFocusBtn_ = 0;
                        break;
                    case 10:
                        if (nav.up) onlineFocusBtn_ = 4;
                        else if (nav.left) onlineFocusBtn_ = 7;
                        else if (nav.down) onlineFocusBtn_ = 1;
                        break;
                    default:
                        if (nav.up) onlineFocusBtn_ = idle ? 7 : 4;
                        break;
                }
                break;
            }
            if (nav.right) {
                if (onlineFocusBtn_ == 4) onlineFocusBtn_ = 0;
                else onlineFocusBtn_ = 1;
                break;
            }
            if (nav.left) {
                if (onlineFocusBtn_ == 1) onlineFocusBtn_ = 0;
                else onlineFocusBtn_ = 4;
                break;
            }
            if (nav.down) {
                if (onlineFocusBtn_ == 4) onlineFocusBtn_ = 0;
                else if (onlineFocusBtn_ == 0) onlineFocusBtn_ = 1;
                else onlineFocusBtn_ = 0;
                break;
            }
            if (nav.up) {
                if (onlineFocusBtn_ == 1) onlineFocusBtn_ = 0;
                else if (onlineFocusBtn_ == 0) onlineFocusBtn_ = 4;
                else onlineFocusBtn_ = 0;
                break;
            }
            if (nav.accept) {
                if (onlineFocusBtn_ == 0) {
                    if (onlineRankedTab_) {
                        showNotice(tcgText("Fila Ranqueada estará disponível na Temporada 1."), 3.0f);
                    } else if (onlineState_ == OnlineLobbyState::SearchingQueue) {
                        cancelOnlineLobbyWait(true);
                    } else {
                        startCasualQueueSearch();
                    }
                } else if (dualScreen_ && onlineFocusBtn_ == 7) {
                    cycleOnlineActiveDeck(1);
                } else if (dualScreen_ && onlineFocusBtn_ == 10) {
                    if (onlineState_ != OnlineLobbyState::Idle) break;
                    if (onlineIncomingInvite_.active) {
                        joinOnlinePrivateRoom(onlineIncomingInvite_.roomCode);
                    } else if (!onlineDirectPeers_.empty()) {
                        onlinePinModalOpen_ = true;
                        onlineFocusBtn_ = 1;
                        createOnlinePrivateRoom(onlineDirectPeers_.front().xuid);
                    }
                } else if (onlineFocusBtn_ == 1) {
                    if (onlineState_ == OnlineLobbyState::SearchingQueue) {
                        showNotice(tcgText("Cancele a fila atual antes de abrir uma Sala Privada."), 2.8f);
                    } else {
                        onlinePinModalOpen_ = true;
                        onlineFocusBtn_ = 1;
                    }
                } else {
                    screen_ = TcgScreen::MainMenu;
                }
                break;
            }
            break;
        }

        case TcgScreen::OpponentSelect: {
            auto opps = buildFilteredOpponentIndices();
            clampOpponentSelection(opps);
            if (nav.back || nav.esc) {
                screen_ = practiceReturnScreen_;
                break;
            }
            if (nav.l1 || nav.r1) {
                const int tabCount = kAiTierCount + 1;
                opponentTierFilter_ = (opponentTierFilter_ + (nav.r1 ? 1 : tabCount - 1)) % tabCount;
                opponentFocusIdx_ = 0;
                opponentScrollRow_ = 0;
                clampOpponentSelection(buildFilteredOpponentIndices());
                break;
            }
            if (nav.l2 || nav.r2) {
                const int nextTier = (static_cast<int>(selectedAiTier_) + (nav.r2 ? 1 : kAiTierCount - 1)) % kAiTierCount;
                selectedAiTier_ = static_cast<TcgAiTier>(nextTier);
                if (opponentTierFilter_ > 0) opponentTierFilter_ = nextTier + 1;
                auto updated = buildFilteredOpponentIndices();
                for (int i = 0; i < static_cast<int>(updated.size()); ++i) {
                    if (static_cast<int>(TcgCatalog::aiOpponent(updated[static_cast<size_t>(i)]).tier) == nextTier) {
                        opponentFocusIdx_ = i;
                        break;
                    }
                }
                clampOpponentSelection(updated);
                break;
            }
            if (nav.r3) {
                tryCycleOrOpenZoom();
                break;
            }
            if (nav.triangle && !opps.empty()) {
                rngState_ = rngState_ * 1664525u + 1013904223u;
                const int pick = opps[rngState_ % opps.size()];
                startDuelAgainstOpponent(pick);
                break;
            }
            if (nav.accept && !opps.empty()) {
                startDuelAgainstOpponent(opps[static_cast<size_t>(opponentFocusIdx_)]);
                break;
            }
            if (!opps.empty()) {
                const int n = static_cast<int>(opps.size());
                if (nav.left)  opponentFocusIdx_ = (opponentFocusIdx_ + n - 1) % n;
                if (nav.right) opponentFocusIdx_ = (opponentFocusIdx_ + 1) % n;
                if (nav.up)    opponentFocusIdx_ = std::max(0, opponentFocusIdx_ - OpponentSelectLayout::kCols);
                if (nav.down)  opponentFocusIdx_ = std::min(n - 1, opponentFocusIdx_ + OpponentSelectLayout::kCols);
                clampOpponentSelection(opps);
            }
            break;
        }

        case TcgScreen::BoosterShop: {
            if (boosterPhase_ == BoosterPhase::Idle) {
                // Spatial order Left -> Right: [1=Voltar, 2=Slot0(35G), 3=Slot1(90G), 4=Slot2(250G), 0=Booster(50G)]
                static constexpr std::array<int, 5> kOrder = {1, 2, 3, 4, 0};
                auto findPos = [&](int btn) {
                    for (int i = 0; i < 5; ++i) {
                        if (kOrder[static_cast<size_t>(i)] == btn) return i;
                    }
                    return 4;
                };
                if (nav.r3) {
                    if (boosterFocusBtn_ < 2 || boosterFocusBtn_ > 4) boosterFocusBtn_ = 2;
                    tryCycleOrOpenZoom();
                } else if (nav.left || nav.right) {
                    const int p = findPos(boosterFocusBtn_);
                    const int nextP = (p + (nav.right ? 1 : 4)) % 5;
                    boosterFocusBtn_ = kOrder[static_cast<size_t>(nextP)];
                } else if (nav.up) {
                    if (boosterFocusBtn_ == 1) boosterFocusBtn_ = 2;
                    else if (boosterFocusBtn_ == 0) boosterFocusBtn_ = 4;
                    else boosterFocusBtn_ = 0;
                } else if (nav.down) {
                    if (boosterFocusBtn_ >= 2 && boosterFocusBtn_ <= 4) boosterFocusBtn_ = 1;
                    else if (boosterFocusBtn_ == 0) boosterFocusBtn_ = 4;
                    else boosterFocusBtn_ = 2;
                } else if (nav.back || nav.esc) {
                    screen_ = TcgScreen::MainMenu;
                } else if (nav.accept) {
                    if (boosterFocusBtn_ == 0) buyAndOpenOneBooster();
                    else if (boosterFocusBtn_ == 1) screen_ = TcgScreen::MainMenu;
                    else if (boosterFocusBtn_ >= 2 && boosterFocusBtn_ <= 4) buyWeeklyCard(boosterFocusBtn_ - 2);
                }
            } else if (isBoosterAnimating()) {
                if (nav.accept || nav.triangle) {
                    fastForwardBoosterAnimations();
                } else if (nav.back || nav.esc) {
                    boosterPhase_ = BoosterPhase::Idle;
                    if (boosterReturnToLoft_) { boosterReturnToLoft_ = false; exitRequested_ = true; }
                    else if (boosterReturnToTutorial_) { boosterReturnToTutorial_ = false; openTutorialSelectScreen(); }
                    else screen_ = TcgScreen::MainMenu;
                }
            } else if (boosterPhase_ == BoosterPhase::CardReveal) {
                const int n = static_cast<int>(revealedCards_.size());
                if (nav.r3) {
                    tryCycleOrOpenZoom();
                } else if (nav.triangle && !boosterSummaryShown_) {
                    revealAllBoosterCards();
                } else if (nav.accept) {
                    if (!boosterSummaryShown_ && n > 0) {
                        const int f = std::clamp(boosterRevealFocusIdx_, 0, n - 1);
                        if (boosterFlipSec_ >= 0.0f) {
                            finishBoosterCardFlipNow();
                        } else if (!revealedCards_[static_cast<size_t>(f)]) {
                            startBoosterCardFlip();
                        } else {
                            startBoosterCardFling(1);
                        }
                    } else if (boosterReturnToLoft_) {
                        boosterPhase_ = BoosterPhase::Idle;
                        boosterReturnToLoft_ = false;
                        exitRequested_ = true;
                    } else if (boosterReturnToTutorial_) {
                        boosterPhase_ = BoosterPhase::Idle;
                        boosterReturnToTutorial_ = false;
                        openTutorialSelectScreen();
                    } else {
                        if (boosterFocusBtn_ == 0) buyAndOpenOneBooster();
                        else {
                            boosterPhase_ = BoosterPhase::Idle;
                            screen_ = TcgScreen::MainMenu;
                        }
                    }
                } else if (!boosterSummaryShown_ && n > 0 && (nav.left || nav.right)) {
                    const int f = std::clamp(boosterRevealFocusIdx_, 0, n - 1);
                    if (boosterFlipSec_ >= 0.0f) {
                        finishBoosterCardFlipNow();
                    } else if (revealedCards_[static_cast<size_t>(f)]) {
                        startBoosterCardFling(nav.left ? -1 : 1);
                    } else {
                        boosterRevealFocusIdx_ = (boosterRevealFocusIdx_ + (nav.right ? 1 : n - 1)) % n;
                    }
                } else if (boosterSummaryShown_ && n > 0 && (nav.up || nav.down)) {
                    boosterRevealFocusIdx_ = (boosterRevealFocusIdx_ + (nav.down ? 1 : n - 1)) % n;
                } else if (boosterSummaryShown_ && !boosterReturnToLoft_ && !boosterReturnToTutorial_ && (nav.left || nav.right)) {
                    boosterFocusBtn_ = 1 - boosterFocusBtn_;
                } else if (nav.back || nav.esc) {
                    boosterPhase_ = BoosterPhase::Idle;
                    if (boosterReturnToLoft_) { boosterReturnToLoft_ = false; exitRequested_ = true; }
                    else if (boosterReturnToTutorial_) { boosterReturnToTutorial_ = false; openTutorialSelectScreen(); }
                    else screen_ = TcgScreen::MainMenu;
                }
            }
            break;
        }

        case TcgScreen::DeckBuilder: {
            const bool anyDeckNav = nav.up || nav.down || nav.left || nav.right || nav.accept || nav.back || nav.esc ||
                                    nav.l1 || nav.r1 || nav.l2 || nav.r2 || nav.l3 || nav.r3 || nav.triangle || nav.square || nav.options;
            if (!anyDeckNav) break;
            auto buildCollectionEntries = [&]() {
                std::vector<AlbumRowEntry> colOut;
                const int dIdx = profile_.decks.empty()
                                     ? 0
                                     : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                std::map<TcgCardVariantKey, int> inDeckMap;
                if (!profile_.decks.empty()) {
                    for (const auto& ck : profile_.decks[static_cast<size_t>(dIdx)].cards) inDeckMap[ck]++;
                }
                for (const auto& ce : profile_.collection) {
                    if (ce.count <= 0) continue;
                    const TcgCardVariantKey vk = ce.key();
                    const TcgCardDef* def = cat.findCard(vk.cardId);
                    if (!def) continue;
                    if (!matchesDeckElementMask(deckElementMask_, def->element)) continue;
                    if (!matchesDeckKindMask(deckKindMask_, def->kind)) continue;
                    const int inDk = inDeckMap.count(vk) ? inDeckMap[vk] : 0;
                    if (deckAvailableOnly_ && ce.count <= inDk) continue;
                    colOut.push_back({vk.cardId, vk.foil, vk.fullArt, ce.count, inDk});
                }
                std::sort(colOut.begin(), colOut.end(), [&](const AlbumRowEntry& a, const AlbumRowEntry& b) {
                    const TcgCardDef* da = cat.findCard(a.cardId);
                    const TcgCardDef* db = cat.findCard(b.cardId);
                    if (da && db) {
                        if (deckSortMode_ == 0 && da->cost != db->cost) return da->cost < db->cost;
                        if (deckSortMode_ == 1 && da->atk != db->atk) return da->atk > db->atk;
                        if (deckSortMode_ == 2 && da->rarity != db->rarity) return static_cast<int>(da->rarity) > static_cast<int>(db->rarity);
                        if (deckSortMode_ == 3 && da->name != db->name) return da->name < db->name;
                    }
                    if (a.cardId != b.cardId) return a.cardId < b.cardId;
                    if (a.fullArt != b.fullArt) return a.fullArt > b.fullArt;
                    return a.foil > b.foil;
                });
                return colOut;
            };
            auto clampCol = [&](const std::vector<AlbumRowEntry>& col) {
                if (col.empty()) {
                    deckColFocusIdx_ = 0;
                    deckColScrollRow_ = 0;
                    return;
                }
                deckColFocusIdx_ = std::clamp(deckColFocusIdx_, 0, static_cast<int>(col.size()) - 1);
                const int row = deckColFocusIdx_ / AlbumLayout::kColCols;
                const int totalRows = (static_cast<int>(col.size()) + AlbumLayout::kColCols - 1) / AlbumLayout::kColCols;
                const int maxScroll = std::max(0, totalRows - AlbumLayout::kColVisRows);
                if (row < deckColScrollRow_) deckColScrollRow_ = row;
                if (row >= deckColScrollRow_ + AlbumLayout::kColVisRows) deckColScrollRow_ = row - AlbumLayout::kColVisRows + 1;
                deckColScrollRow_ = std::clamp(deckColScrollRow_, 0, maxScroll);
            };
            auto addCardToDeck = [&](const TcgCardVariantKey& vk) {
                if (profile_.decks.empty()) return;
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                std::string why;
                if (cat.canAddToDeck(profile_.decks[static_cast<size_t>(dIdx)], profile_, vk, &why)) {
                    auto& dk = profile_.decks[static_cast<size_t>(dIdx)];
                    dk.cards.push_back(vk);
                    sortDeckEnergiesToEnd(dk, false);
                    markProfileDirty();
                    const TcgCardDef* def = cat.findCard(vk.cardId);
                    showNotice(tcgText("Adicionada +1 cópia: ") + (def ? def->name : vk.cardId), 1.8f);
                } else if (!why.empty()) {
                    showNotice(why, 2.4f);
                }
            };
            auto removeCardFromDeck = [&](const TcgCardVariantKey& vk) {
                if (profile_.decks.empty()) return;
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                auto& dcards = profile_.decks[static_cast<size_t>(dIdx)].cards;
                auto it = std::find(dcards.begin(), dcards.end(), vk);
                if (it != dcards.end()) {
                    dcards.erase(it);
                    markProfileDirty();
                    showNotice(tcgText("Removida 1 cópia do deck."), 1.6f);
                }
            };
            auto sortActiveDeck = [&]() {
                if (profile_.decks.empty()) return;
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                sortDeckEnergiesToEnd(profile_.decks[static_cast<size_t>(dIdx)], true);
                markProfileDirty();
            };

            // Optional power-user shortcuts (always silent, never required!)
            if (nav.r3) { openAlbumScreen(); break; }
            if (nav.triangle) { openAlbumForDeckPicker(); break; }
            if (nav.l2 || nav.r2) {
                deckElementFilter_ = (deckElementFilter_ + 1 + (nav.r2 ? 1 : kElementCount)) % (kElementCount + 1) - 1;
                deckElementMask_ = (deckElementFilter_ >= 0) ? static_cast<uint8_t>(1u << deckElementFilter_) : 0u;
                deckElemTabFocus_ = std::max(0, deckElementFilter_);
                deckColFocusIdx_ = 0; deckColScrollRow_ = 0;
                break;
            }
            if (nav.l3) {
                profile_.showKeywordHints = !profile_.showKeywordHints;
                markProfileDirty();
                showNotice(profile_.showKeywordHints ? tcgText("Dicas de atributos: Ligadas")
                                                     : tcgText("Dicas de atributos: Desligadas"), 1.8f);
                break;
            }
            if (nav.options && !profile_.decks.empty()) {
                profile_.activeDeckIdx = (profile_.activeDeckIdx + 1) % static_cast<int>(profile_.decks.size());
                deckFocusIdx_ = 0; deckScrollRow_ = 0;
                markProfileDirty();
                break;
            }
            if (nav.square && !profile_.decks.empty()) {
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                auto& deck = profile_.decks[static_cast<size_t>(dIdx)];
                if (static_cast<int>(deck.cards.size()) < cat.balance().maxDeckSize) {
                    cat.autoCompleteDeck(deck, profile_, deckElementMask_);
                    sortDeckEnergiesToEnd(deck, false);
                    markProfileDirty();
                    showNotice(tcgText("Deck preenchido automaticamente!"), 2.2f);
                } else {
                    showNotice(tcgText("Deck já está completo!"), 1.8f);
                }
                break;
            }
            if (nav.back || nav.esc) {
                if (deckZone_ == DeckZone::Inspector) {
                    deckZone_ = deckPopoverReturnZone_;
                } else if (quickAlbumOnly_) {
                    exitRequested_ = true;
                } else {
                    screen_ = TcgScreen::MainMenu;
                }
                break;
            }

            const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
            const auto& dcards = profile_.decks.empty() ? std::vector<TcgCardVariantKey>{} : profile_.decks[static_cast<size_t>(dIdx)].cards;
            const int deckCount = static_cast<int>(dcards.size());
            if (deckCount > 0) deckFocusIdx_ = std::clamp(deckFocusIdx_, 0, deckCount - 1);
            else deckFocusIdx_ = 0;

            auto colEntries = buildCollectionEntries();
            clampCol(colEntries);

            // Resolve currently inspected card using shared single source of truth
            TcgCardVariantKey activeInspCard{};
            const bool hasActiveInsp = resolveDeckInspectorCard(activeInspCard);
            const TcgCardDef* inspDef = hasActiveInsp ? cat.findCard(activeInspCard.cardId) : nullptr;
            const bool inspHasKw = inspDef && (inspDef->effectiveKeywords() != 0);

            // Zone: Inspector (0=Keyword token if present, 1=Adicionar [left half], 2=Remover [right half], 3=Tela Cheia)
            if (deckZone_ == DeckZone::Inspector) {
                if (deckInspFocus_ == 0 && !inspHasKw) deckInspFocus_ = 1;
                if (nav.right) {
                    if (deckInspFocus_ == 1) {
                        deckInspFocus_ = 2;
                    } else if (deckCount > 0) {
                        // Land on left-most column of center Deck grid at sensible row matching inspector button height
                        const int targetVisRow = (deckInspFocus_ == 0) ? 0 : (deckInspFocus_ == 3 ? 2 : 1);
                        const int targetIdx = (deckScrollRow_ + targetVisRow) * AlbumLayout::kCols;
                        deckFocusIdx_ = std::clamp(targetIdx, 0, deckCount - 1);
                        deckZone_ = DeckZone::DeckGrid;
                    } else {
                        deckZone_ = DeckZone::DeckActions;
                        deckActionFocus_ = 0;
                    }
                } else if (nav.left) {
                    if (deckInspFocus_ == 2) deckInspFocus_ = 1;
                } else if (nav.up) {
                    if (deckInspFocus_ == 3) deckInspFocus_ = 1;
                    else if (deckInspFocus_ == 1 || deckInspFocus_ == 2) {
                        if (inspHasKw) deckInspFocus_ = 0;
                        else { deckZone_ = DeckZone::TopBar; deckTopFocus_ = 0; }
                    } else {
                        deckZone_ = DeckZone::TopBar;
                        deckTopFocus_ = 0;
                    }
                } else if (nav.down) {
                    if (deckInspFocus_ == 0) deckInspFocus_ = 1;
                    else if (deckInspFocus_ == 1 || deckInspFocus_ == 2) deckInspFocus_ = 3;
                } else if (nav.accept && hasActiveInsp) {
                    if (deckInspFocus_ == 1) addCardToDeck(activeInspCard);
                    else if (deckInspFocus_ == 2) removeCardFromDeck(activeInspCard);
                    else if (deckInspFocus_ == 3) tryCycleOrOpenZoom();
                }
                break;
            }

            // Zone: TopBar (ONLY 0=VOLTAR!)
            if (deckZone_ == DeckZone::TopBar) {
                deckTopFocus_ = 0;
                if (nav.right) {
                    deckZone_ = DeckZone::DeckActions;
                    deckActionFocus_ = 4; // Pencil Edit Deck Name sits right to the right/below!
                } else if (nav.down) {
                    if (hasActiveInsp) {
                        deckPopoverCard_ = activeInspCard;
                        deckPopoverReturnZone_ = DeckZone::TopBar;
                        deckInspFocus_ = inspHasKw ? 0 : 1;
                        deckZone_ = DeckZone::Inspector;
                    } else {
                        deckZone_ = DeckZone::DeckActions;
                        deckActionFocus_ = 4;
                    }
                } else if (nav.accept) {
                    if (quickAlbumOnly_) exitRequested_ = true;
                    else screen_ = TcgScreen::MainMenu;
                }
                break;
            }

            // Zone: DeckActions (0=Deck Ativo, 1=Ordem, 2=Auto-Completar, 3=Limpar Deck, 4=Edit Deck Name Pencil)
            if (deckZone_ == DeckZone::DeckActions) {
                if (deckActionFocus_ == 4) {
                    if (nav.up) { deckZone_ = DeckZone::TopBar; deckTopFocus_ = 0; }
                    else if (nav.down) deckActionFocus_ = 0;
                    else if (nav.left && hasActiveInsp) {
                        deckPopoverCard_ = activeInspCard;
                        deckPopoverReturnZone_ = DeckZone::DeckActions;
                        deckInspFocus_ = inspHasKw ? 0 : 1;
                        deckZone_ = DeckZone::Inspector;
                    } else if (nav.right) {
                        deckZone_ = DeckZone::ElemTabs;
                        deckElemTabFocus_ = 0;
                    } else if (nav.accept && !profile_.decks.empty()) {
                        openDeckRenameFlow();
                    }
                    break;
                }
                if (deckActionFocus_ == 0 && (nav.l1 || nav.r1) && !profile_.decks.empty()) {
                    const int nDecks = static_cast<int>(profile_.decks.size());
                    profile_.activeDeckIdx = (profile_.activeDeckIdx + (nav.r1 ? 1 : nDecks - 1)) % nDecks;
                    sortDeckEnergiesToEnd(profile_.decks[static_cast<size_t>(profile_.activeDeckIdx)], false);
                    deckFocusIdx_ = 0; deckScrollRow_ = 0;
                    markProfileDirty();
                    break;
                }
                if (nav.left) {
                    if (deckActionFocus_ == 0 && hasActiveInsp) {
                        deckPopoverCard_ = activeInspCard;
                        deckPopoverReturnZone_ = DeckZone::DeckActions;
                        deckInspFocus_ = inspHasKw ? 0 : 1;
                        deckZone_ = DeckZone::Inspector;
                    } else {
                        deckActionFocus_ = std::max(0, deckActionFocus_ - 1);
                    }
                } else if (nav.right) {
                    if (deckActionFocus_ == 3) {
                        // Card-Type Ribbon sits directly to the right of the action row!
                        deckZone_ = DeckZone::FilterBar;
                        deckFilterFocus_ = 0;
                    } else {
                        deckActionFocus_ = std::min(3, deckActionFocus_ + 1);
                    }
                } else if (nav.up) {
                    deckActionFocus_ = 4; // Move up to Pencil Edit Deck Name button!
                } else if (nav.down) {
                    if (deckCount > 0) {
                        // Land directly below the focused action button in the top visible row of DeckGrid!
                        static constexpr std::array<int, 4> kBtnToCol = {{0, 1, 3, 4}};
                        const int targetCol = kBtnToCol[static_cast<size_t>(std::clamp(deckActionFocus_, 0, 3))];
                        deckFocusIdx_ = std::clamp(deckScrollRow_ * AlbumLayout::kCols + targetCol, 0, deckCount - 1);
                        deckZone_ = DeckZone::DeckGrid;
                    } else if (!colEntries.empty()) {
                        deckZone_ = DeckZone::CollectionGrid;
                    }
                } else if (nav.accept && !profile_.decks.empty()) {
                    auto& deck = profile_.decks[static_cast<size_t>(dIdx)];
                    if (deckActionFocus_ == 0) {
                        profile_.activeDeckIdx = (profile_.activeDeckIdx + 1) % static_cast<int>(profile_.decks.size());
                        sortDeckEnergiesToEnd(profile_.decks[static_cast<size_t>(profile_.activeDeckIdx)], false);
                        deckFocusIdx_ = 0; deckScrollRow_ = 0;
                        markProfileDirty();
                    } else if (deckActionFocus_ == 1) {
                        deckSortMode_ = (deckSortMode_ + 1) % 4;
                        sortActiveDeck();
                    } else if (deckActionFocus_ == 2) {
                        if (static_cast<int>(deck.cards.size()) < cat.balance().maxDeckSize) {
                            cat.autoCompleteDeck(deck, profile_, deckElementMask_);
                            sortDeckEnergiesToEnd(deck, false);
                            markProfileDirty();
                            showNotice(tcgText("Deck preenchido automaticamente!"), 2.2f);
                        } else {
                            showNotice(tcgText("Deck já está completo!"), 1.8f);
                        }
                    } else if (deckActionFocus_ == 3) {
                        deck.cards.clear();
                        deckFocusIdx_ = 0;
                        markProfileDirty();
                        showNotice(tcgText("Deck limpo."), 1.8f);
                    }
                }
                break;
            }

            // Zone: Collection Element Tabs (5-Segment Multi-Toggle Elemental Ribbon: 0..4)
            if (deckZone_ == DeckZone::ElemTabs) {
                if (nav.left) {
                    if (deckElemTabFocus_ == 0) {
                        deckZone_ = DeckZone::DeckActions;
                        deckActionFocus_ = 4; // Pencil sits horizontally aligned to the left!
                    } else {
                        deckElemTabFocus_ = std::max(0, deckElemTabFocus_ - 1);
                    }
                } else if (nav.right) {
                    deckElemTabFocus_ = std::min(kElementCount - 1, deckElemTabFocus_ + 1);
                } else if (nav.up) {
                    deckZone_ = DeckZone::TopBar;
                    deckTopFocus_ = 0;
                } else if (nav.down) {
                    deckFilterFocus_ = std::clamp(deckElemTabFocus_, 0, 4);
                    deckZone_ = DeckZone::FilterBar;
                } else if (nav.accept) {
                    deckElementMask_ ^= static_cast<uint8_t>(1u << deckElemTabFocus_);
                    deckElementFilter_ = syncDeckElementFilterFromMask(deckElementMask_);
                    deckColFocusIdx_ = 0; deckColScrollRow_ = 0;
                }
                break;
            }

            // Zone: Collection Card-Type Toggle Ribbon (0=Creatures, 1=Spells, 2=Equipment, 3=Traps, 4=Fields)
            if (deckZone_ == DeckZone::FilterBar) {
                if (nav.left) {
                    if (deckFilterFocus_ == 0) {
                        deckZone_ = DeckZone::DeckActions;
                        deckActionFocus_ = 3; // Limpar Deck sits directly to the left!
                    } else {
                        deckFilterFocus_ = std::max(0, deckFilterFocus_ - 1);
                    }
                } else if (nav.right) {
                    deckFilterFocus_ = std::min(4, deckFilterFocus_ + 1);
                } else if (nav.up) {
                    deckElemTabFocus_ = std::clamp(deckFilterFocus_, 0, kElementCount - 1);
                    deckZone_ = DeckZone::ElemTabs;
                } else if (nav.down && !colEntries.empty()) {
                    const int targetCol = std::clamp((deckFilterFocus_ * AlbumLayout::kColCols) / 5, 0, AlbumLayout::kColCols - 1);
                    deckColFocusIdx_ = std::clamp(deckColScrollRow_ * AlbumLayout::kColCols + targetCol, 0, static_cast<int>(colEntries.size()) - 1);
                    deckZone_ = DeckZone::CollectionGrid;
                } else if (nav.accept) {
                    deckKindMask_ ^= static_cast<uint8_t>(1u << deckFilterFocus_);
                    deckKindFilter_ = syncDeckKindFilterFromMask(deckKindMask_);
                    deckColFocusIdx_ = 0; deckColScrollRow_ = 0;
                }
                break;
            }

            // Zone: Right Collection Grid (3x3 visible + scroll)
            if (deckZone_ == DeckZone::CollectionGrid) {
                if (colEntries.empty()) {
                    deckZone_ = DeckZone::FilterBar;
                    break;
                }
                const int col = deckColFocusIdx_ % AlbumLayout::kColCols;
                const int row = deckColFocusIdx_ / AlbumLayout::kColCols;
                const int visRow = std::clamp(row - deckColScrollRow_, 0, AlbumLayout::kColVisRows - 1);
                if (nav.left) {
                    if (col == 0) {
                        if (deckCount > 0) {
                            // Jump cleanly to the rightmost column (col=4) of the SAME visual row in Center DeckGrid!
                            const int targetRow = deckScrollRow_ + visRow;
                            const int targetIdx = targetRow * AlbumLayout::kCols + (AlbumLayout::kCols - 1);
                            deckFocusIdx_ = std::clamp(targetIdx, 0, deckCount - 1);
                            deckZone_ = DeckZone::DeckGrid;
                        } else {
                            deckZone_ = DeckZone::DeckActions;
                            deckActionFocus_ = 3;
                        }
                    } else {
                        deckColFocusIdx_ = std::max(0, deckColFocusIdx_ - 1);
                    }
                } else if (nav.right) {
                    deckColFocusIdx_ = std::min(static_cast<int>(colEntries.size()) - 1, deckColFocusIdx_ + 1);
                } else if (nav.up) {
                    if (row == 0) {
                        deckFilterFocus_ = (col == 0) ? 0 : (col == 1 ? 2 : 4);
                        deckZone_ = DeckZone::FilterBar;
                    } else {
                        deckColFocusIdx_ = std::max(0, deckColFocusIdx_ - AlbumLayout::kColCols);
                    }
                } else if (nav.down) {
                    deckColFocusIdx_ = std::min(static_cast<int>(colEntries.size()) - 1, deckColFocusIdx_ + AlbumLayout::kColCols);
                }
                clampCol(colEntries);
                const auto sel = colEntries[static_cast<size_t>(deckColFocusIdx_)];
                const TcgCardVariantKey vk{sel.cardId, sel.foil, sel.fullArt};
                // Spatial bumpers: L1 throws LEFT (Collection -> Deck), R1 throws RIGHT (removes 1 copy from Deck -> Collection)
                if (nav.l1) addCardToDeck(vk);
                else if (nav.r1) removeCardFromDeck(vk);
                else if (nav.accept) {
                    addCardToDeck(vk);
                }
                break;
            }

            // Zone: Center Deck Grid (5x3 visible + vertical scroll, full 5:7 normal-format cards!)
            if (deckCount == 0) {
                deckScrollRow_ = 0;
                if (nav.right && !colEntries.empty()) {
                    deckColFocusIdx_ = std::clamp(deckColScrollRow_ * AlbumLayout::kColCols, 0, static_cast<int>(colEntries.size()) - 1);
                    deckZone_ = DeckZone::CollectionGrid;
                } else if (nav.up) {
                    deckZone_ = DeckZone::DeckActions;
                    deckActionFocus_ = 0;
                } else if (nav.accept) {
                    deckZone_ = !colEntries.empty() ? DeckZone::CollectionGrid : DeckZone::DeckActions;
                }
            } else {
                const int col = deckFocusIdx_ % AlbumLayout::kCols;
                const int row = deckFocusIdx_ / AlbumLayout::kCols;
                const int visRow = std::clamp(row - deckScrollRow_, 0, AlbumLayout::kVisRows - 1);
                if (nav.left) {
                    if (col == 0) {
                        deckPopoverCard_ = dcards[static_cast<size_t>(deckFocusIdx_)];
                        deckPopoverReturnZone_ = DeckZone::DeckGrid;
                        const TcgCardDef* curD = cat.findCard(deckPopoverCard_.cardId);
                        deckInspFocus_ = (visRow == 0 && curD && curD->effectiveKeywords() != 0) ? 0 : (visRow >= 2 ? 3 : 2);
                        deckZone_ = DeckZone::Inspector;
                    } else {
                        deckFocusIdx_ = std::max(0, deckFocusIdx_ - 1);
                    }
                } else if (nav.right) {
                    if ((col == AlbumLayout::kCols - 1 || deckFocusIdx_ == deckCount - 1) && !colEntries.empty()) {
                        // Jump cleanly to col=0 of the SAME visual row in Right CollectionGrid!
                        const int targetRow = deckColScrollRow_ + visRow;
                        deckColFocusIdx_ = std::clamp(targetRow * AlbumLayout::kColCols, 0, static_cast<int>(colEntries.size()) - 1);
                        deckZone_ = DeckZone::CollectionGrid;
                    } else {
                        deckFocusIdx_ = std::min(deckCount - 1, deckFocusIdx_ + 1);
                    }
                } else if (nav.up) {
                    if (row == 0) {
                        static constexpr std::array<int, 5> kColToBtn = {{0, 1, 1, 2, 3}};
                        deckActionFocus_ = kColToBtn[static_cast<size_t>(std::clamp(col, 0, 4))];
                        deckZone_ = DeckZone::DeckActions;
                    } else {
                        deckFocusIdx_ = std::max(0, deckFocusIdx_ - AlbumLayout::kCols);
                    }
                } else if (nav.down) {
                    deckFocusIdx_ = std::min(deckCount - 1, deckFocusIdx_ + AlbumLayout::kCols);
                }
                // Keep deckScrollRow_ synced with focused card in the 5x3 scrollable Deck grid
                const int newRow = deckFocusIdx_ / AlbumLayout::kCols;
                const int deckTotalRows = (cat.balance().maxDeckSize + AlbumLayout::kCols - 1) / AlbumLayout::kCols;
                const int maxDeckScroll = std::max(0, deckTotalRows - AlbumLayout::kVisRows);
                if (newRow < deckScrollRow_) deckScrollRow_ = newRow;
                if (newRow >= deckScrollRow_ + AlbumLayout::kVisRows) deckScrollRow_ = newRow - AlbumLayout::kVisRows + 1;
                deckScrollRow_ = std::clamp(deckScrollRow_, 0, maxDeckScroll);

                const TcgCardVariantKey vk = dcards[static_cast<size_t>(std::clamp(deckFocusIdx_, 0, deckCount - 1))];
                // Spatial bumper: R1 throws RIGHT (Deck -> back to Collection!)
                if (nav.r1) removeCardFromDeck(vk);
                else if (nav.accept) {
                    // Confirm on Deck card -> jump focus to Inspector split Add/Remove button
                    deckPopoverCard_ = vk;
                    deckPopoverReturnZone_ = DeckZone::DeckGrid;
                    deckInspFocus_ = 1;
                    deckZone_ = DeckZone::Inspector;
                }
            }
            break;
        }

        case TcgScreen::Album: {
            albumSellKeyHeld_ = (!albumDeckPickerMode_ && albumCardSelected_ &&
                                 albumZone_ == AlbumZone::Inspector && albumInspFocus_ == 2 && nav.acceptHeld);
            const bool anyAlbumNav = nav.up || nav.down || nav.left || nav.right || nav.accept || nav.back || nav.esc ||
                                     nav.l1 || nav.r1 || nav.l2 || nav.r2 || nav.l3 || nav.r3 || nav.triangle || nav.square || nav.options;
            if (!anyAlbumNav) break;

            if (nav.r3) {
                openDeckBuilderScreen();
                break;
            }
            if (nav.l3) {
                profile_.showKeywordHints = !profile_.showKeywordHints;
                markProfileDirty();
                showNotice(profile_.showKeywordHints ? tcgText("Dicas de atributos: Ligadas")
                                                     : tcgText("Dicas de atributos: Desligadas"), 1.8f);
                break;
            } else if (nav.l2 || nav.r2) {
                albumElementFilter_ = (albumElementFilter_ + 1 + (nav.r2 ? 1 : kElementCount))
                                      % (kElementCount + 1) - 1;
                albumElementMask_ = (albumElementFilter_ >= 0) ? static_cast<uint8_t>(1u << albumElementFilter_) : 0u;
                albumElemFocus_ = std::max(0, albumElementFilter_);
                albumFocusIdx_ = 0;
                albumScrollRow_ = 0;
            } else if (nav.back || nav.esc) {
                if (albumDeckPickerMode_) {
                    openDeckBuilderScreen();
                } else if (albumCardSelected_) {
                    albumCardSelected_ = false;
                    albumSellPointerHeld_ = false;
                    albumSellKeyHeld_ = false;
                    albumSellHoldSec_ = 0.0f;
                    albumZone_ = AlbumZone::CardGrid;
                } else if (quickAlbumOnly_) {
                    exitRequested_ = true;
                } else {
                    screen_ = TcgScreen::MainMenu;
                }
                break;
            }

            auto entries = buildAlbumCatalogEntries();
            clampAlbumSelection(entries);

            // TopBar: 0=Voltar, 1=Todas, 2=Obtidas, 3=Faltando, 4=Vendaveis
            if (albumZone_ == AlbumZone::TopBar) {
                if (nav.left) albumTopFocus_ = std::max(0, albumTopFocus_ - 1);
                else if (nav.right) albumTopFocus_ = std::min(4, albumTopFocus_ + 1);
                else if (nav.down) {
                    static constexpr std::array<int, 5> kTopToElem = {{0, 5, 7, 9, 10}};
                    albumElemFocus_ = kTopToElem[static_cast<size_t>(std::clamp(albumTopFocus_, 0, 4))];
                    albumZone_ = AlbumZone::ElemTabs;
                } else if (nav.accept) {
                    if (albumTopFocus_ == 0) {
                        if (albumDeckPickerMode_) openDeckBuilderScreen();
                        else if (quickAlbumOnly_) exitRequested_ = true;
                        else screen_ = TcgScreen::MainMenu;
                    } else if (albumTopFocus_ == 1) {
                        albumCatalogFilter_ = AlbumCatalogFilter::All;
                        albumFocusIdx_ = 0; albumScrollRow_ = 0;
                    } else if (albumTopFocus_ == 2) {
                        albumCatalogFilter_ = AlbumCatalogFilter::Owned;
                        albumFocusIdx_ = 0; albumScrollRow_ = 0;
                    } else if (albumTopFocus_ == 3) {
                        albumCatalogFilter_ = AlbumCatalogFilter::Missing;
                        albumFocusIdx_ = 0; albumScrollRow_ = 0;
                    } else if (albumTopFocus_ == 4) {
                        albumCatalogFilter_ = AlbumCatalogFilter::Sellable;
                        albumFocusIdx_ = 0; albumScrollRow_ = 0;
                    }
                }
                break;
            }

            // ElemTabs: 0..4=Elemental Ribbon, 5..9=Card-Type Ribbon, 10=Sort Ribbon
            if (albumZone_ == AlbumZone::ElemTabs) {
                if (nav.left) albumElemFocus_ = std::max(0, albumElemFocus_ - 1);
                else if (nav.right) {
                    if (albumElemFocus_ == 10 && albumCardSelected_) { albumZone_ = AlbumZone::Inspector; albumInspFocus_ = 1; }
                    else albumElemFocus_ = std::min(10, albumElemFocus_ + 1);
                } else if (nav.up) {
                    albumTopFocus_ = (albumElemFocus_ <= 2) ? 0 : (albumElemFocus_ <= 5 ? 1 : (albumElemFocus_ <= 7 ? 2 : (albumElemFocus_ <= 9 ? 3 : 4)));
                    albumZone_ = AlbumZone::TopBar;
                } else if (nav.down && !entries.empty()) {
                    const int targetCol = std::clamp((albumElemFocus_ * AlbumCatalogLayout::kCols) / 11, 0, AlbumCatalogLayout::kCols - 1);
                    albumFocusIdx_ = std::clamp(albumScrollRow_ * AlbumCatalogLayout::kCols + targetCol, 0, static_cast<int>(entries.size()) - 1);
                    albumCardSelected_ = true;
                    albumZone_ = AlbumZone::CardGrid;
                } else if (nav.accept) {
                    if (albumElemFocus_ < 5) {
                        albumElementMask_ ^= static_cast<uint8_t>(1u << albumElemFocus_);
                        albumElementFilter_ = syncDeckElementFilterFromMask(albumElementMask_);
                    } else if (albumElemFocus_ < 10) {
                        albumKindMask_ ^= static_cast<uint8_t>(1u << (albumElemFocus_ - 5));
                        albumKindFilter_ = syncDeckKindFilterFromMask(albumKindMask_);
                    } else {
                        albumSortMode_ = (albumSortMode_ + 1) % 4;
                    }
                    albumFocusIdx_ = 0; albumScrollRow_ = 0;
                }
                break;
            }

            // Inspector: 0=Keyword chip popup (if present), 1=70% Tela Cheia, 2=30% Vender Extra (hold 3s)
            if (albumZone_ == AlbumZone::Inspector) {
                if (!albumCardSelected_) {
                    albumZone_ = AlbumZone::CardGrid;
                    break;
                }
                bool curHasKw = false;
                if (!entries.empty()) {
                    const auto& selE = entries[static_cast<size_t>(std::clamp(albumFocusIdx_, 0, static_cast<int>(entries.size()) - 1))];
                    if (const TcgCardDef* d = cat.findCard(selE.cardId)) curHasKw = (d->effectiveKeywords() != 0);
                }
                if (albumInspFocus_ == 0 && !curHasKw) albumInspFocus_ = 1;
                if (nav.left) {
                    if (albumInspFocus_ == 2) albumInspFocus_ = 1;
                    else albumZone_ = entries.empty() ? AlbumZone::ElemTabs : AlbumZone::CardGrid;
                    break;
                }
                if (nav.right) {
                    if (albumInspFocus_ == 1) albumInspFocus_ = 2;
                    break;
                }
                if (nav.up) {
                    if (albumInspFocus_ >= 1 && curHasKw) albumInspFocus_ = 0;
                    else { albumZone_ = AlbumZone::TopBar; albumTopFocus_ = 4; }
                    break;
                }
                if (nav.down) {
                    if (albumInspFocus_ == 0) albumInspFocus_ = 1;
                    break;
                }
                if (nav.accept) {
                    if (albumInspFocus_ == 1) {
                        tryCycleOrOpenZoom();
                    } else if (albumInspFocus_ == 2) {
                        showNotice(tcgText("Segure por 3 segundos para confirmar a venda."), 2.2f);
                    }
                    break;
                }
                break;
            }

            if (entries.empty()) {
                if (nav.up) albumZone_ = AlbumZone::ElemTabs;
                break;
            }

            if (!entries.empty()) {
                const int col = albumFocusIdx_ % AlbumCatalogLayout::kCols;
                const int row = albumFocusIdx_ / AlbumCatalogLayout::kCols;
                if (nav.left) {
                    albumCardSelected_ = true;
                    albumFocusIdx_ = std::max(0, albumFocusIdx_ - 1);
                } else if (nav.right) {
                    albumCardSelected_ = true;
                    if (col == AlbumCatalogLayout::kCols - 1 || albumFocusIdx_ == static_cast<int>(entries.size()) - 1) {
                        albumZone_ = AlbumZone::Inspector;
                        albumInspFocus_ = 1;
                        break;
                    }
                    albumFocusIdx_ = std::min(static_cast<int>(entries.size()) - 1, albumFocusIdx_ + 1);
                } else if (nav.up) {
                    if (row == 0) {
                        albumZone_ = AlbumZone::ElemTabs;
                        break;
                    }
                    albumCardSelected_ = true;
                    albumFocusIdx_ = std::max(0, albumFocusIdx_ - AlbumCatalogLayout::kCols);
                } else if (nav.down) {
                    albumCardSelected_ = true;
                    albumFocusIdx_ = std::min(static_cast<int>(entries.size()) - 1, albumFocusIdx_ + AlbumCatalogLayout::kCols);
                }
                clampAlbumSelection(entries);

                const auto& sel = entries[static_cast<size_t>(albumFocusIdx_)];
                const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);

                if (nav.r1 && albumDeckPickerMode_ && !profile_.decks.empty()) {
                    if (sel.totalOwned() <= 0) {
                        showNotice(tcgText("Carta misteriosa ainda não descoberta!"), 2.2f);
                    } else {
                        std::vector<TcgCardVariantKey> cands;
                        if (sel.fullArtSlot) {
                            cands.push_back({sel.cardId, false, true});
                        } else {
                            cands.push_back({sel.cardId, false, false});
                            cands.push_back({sel.cardId, true,  false});
                        }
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
                } else if (nav.l1 && albumDeckPickerMode_ && !profile_.decks.empty()) {
                    auto& dcards = profile_.decks[static_cast<size_t>(dIdx)].cards;
                    auto it = std::find_if(dcards.rbegin(), dcards.rend(),
                                           [&](const TcgCardVariantKey& k) {
                                               return k.cardId == sel.cardId && k.fullArt == sel.fullArtSlot;
                                           });
                    if (it != dcards.rend()) {
                        dcards.erase(std::next(it).base());
                        markProfileDirty();
                        showNotice(tcgText("Removida 1 cópia do deck."), 1.6f);
                    }
                } else if (nav.accept) {
                    if (!albumCardSelected_) {
                        albumCardSelected_ = true;
                    } else {
                        tryCycleOrOpenZoom();
                    }
                } else if (!albumDeckPickerMode_ && nav.triangle && sel.totalOwned() > 0) {
                    albumCardSelected_ = true;
                    executeAlbumSellSelectedCard();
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
            if (nav.l3) {
                profile_.showKeywordHints = !profile_.showKeywordHints;
                markProfileDirty();
                showNotice(profile_.showKeywordHints ? tcgText("Dicas de atributos: Ligadas")
                                                     : tcgText("Dicas de atributos: Desligadas"), 1.8f);
                break;
            }

            // 1. Game Over Result Modal
            if (engine_.isGameOver()) {
                checkAndAwardDuelResult();
                if (nav.left || nav.right || nav.up || nav.down) {
                    duelResultIdx_ = 1 - duelResultIdx_;
                } else if (nav.triangle && engine_.isPvpDuel() && !engine_.isLocalVersus()) {
                    requestOnlineRematch();
                } else if (nav.accept) {
                    if (duelResultIdx_ == 0) {
                        if (engine_.isLocalVersus()) {
                            if (onRoomRematch) onRoomRematch();
                            else startLocalVersusDuel(static_cast<uint32_t>(rngState_ + 17u));
                        } else if (engine_.isPvpDuel()) requestOnlineRematch();
                        else if (hasPendingTutorialBooster()) openPendingTutorialBooster();
                        else if (tutorialLesson_ >= 0) startTutorialLesson(tutorialLesson_);
                        else if (isPracticeMatch_) startDuelAgainstOpponent(selectedOpponentIdx_);
                        else startDuelNow(selectedAiTier_);
                    } else {
                        if (engine_.isLocalVersus()) {
                            if (onRoomLeave) onRoomLeave();
                            screen_ = TcgScreen::MainMenu;
                        } else if (engine_.isPvpDuel()) openOnlineLobbyScreen();
                        else if (hasPendingTutorialBooster()) openPendingTutorialBooster();
                        else if (tutorialLesson_ >= 0) { tutorialLesson_ = -1; openTutorialSelectScreen(); }
                        else screen_ = TcgScreen::MainMenu;
                    }
                } else if (nav.back || nav.esc) {
                    if (engine_.isLocalVersus()) {
                        if (onRoomLeave) onRoomLeave();
                        screen_ = TcgScreen::MainMenu;
                    } else if (engine_.isPvpDuel()) openOnlineLobbyScreen();
                    else if (hasPendingTutorialBooster()) openPendingTutorialBooster();
                    else if (tutorialLesson_ >= 0) { tutorialLesson_ = -1; openTutorialSelectScreen(); }
                    else screen_ = TcgScreen::MainMenu;
                }
                break;
            }

            // 2. Pause Overlay (0=Continuar, 1=Auto-Passar, 2=Render-se, 3=Sair)
            if (duelPaused_) {
                if (nav.up) duelPauseIdx_ = (duelPauseIdx_ + 3) % 4;
                else if (nav.down) duelPauseIdx_ = (duelPauseIdx_ + 1) % 4;
                else if (nav.back || nav.options || nav.esc) duelPaused_ = false;
                else if (nav.accept) {
                    if (duelPauseIdx_ == 0) duelPaused_ = false;
                    else if (duelPauseIdx_ == 1) {
                        autoPassEnabled_ = !autoPassEnabled_;
                        showNotice(autoPassEnabled_ ? tcgText("Auto-Passar: Ligado")
                                                    : tcgText("Auto-Passar: Desligado"), 2.0f);
                    } else if (duelPauseIdx_ == 2) {
                        duelPaused_ = false;
                        performDuelMove(DuelMove::Concede);
                        checkAndAwardDuelResult();
                    } else {
                        duelPaused_ = false;
                        if (engine_.isPvpDuel() && !engine_.isGameOver()) {
                            performDuelMove(DuelMove::Concede);
                            checkAndAwardDuelResult();
                        }
                        if (tutorialLesson_ >= 0) {
                            tutorialLesson_ = -1;
                            openTutorialSelectScreen();
                        } else {
                            screen_ = TcgScreen::MainMenu;
                        }
                    }
                }
                break;
            }

            if (roomViewerSeat_ == -1 && !engine_.isGameOver()) {
                if (nav.back || nav.esc) {
                    roomViewerSeat_ = 0;
                    screen_ = TcgScreen::MainMenu;
                }
                break;
            }
            if (kExpandedArena && nav.square) { showDuelHistory_ = !showDuelHistory_; break; }
            if (engine_.isPvpDuel() && !engine_.isLocalVersus() && nav.l2) { toggleOnlineMuteTraps(); break; }

            // Universal R3 Card Zoom in Duel Arena (works on Hand, Board, Hover, Energy Choice & Trap Prompt!)
            if (nav.r3) {
                tryCycleOrOpenZoom();
                break;
            }

            const int myIdx = duelMyPlayerIdx();
            const int oppIdx = 1 - myIdx;

            // 3. HIGHEST PRIORITY: Interactive Optional Trap Activation Prompt!
            if (engine_.hasPendingTrapPrompt()) {
                const auto& tp = engine_.pendingTrapPrompt();
                if (tp.trapOwner != myIdx) {
                    if (nav.options || nav.esc) {
                        duelPaused_ = true;
                        duelPauseIdx_ = 0;
                    }
                    break;
                }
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

            // During opponent's turn, only allow Pause
            if (engine_.activePlayer() != myIdx) {
                if (nav.options || nav.esc) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                }
                break;
            }

            clampDuelSelection();
            const auto& hum = engine_.player(myIdx);
            const auto& opp = engine_.player(oppIdx);

            // 3b. Optional Opening-Hand Mulligan Modal (Training vs AI only)
            if (duelMode_ == DuelInputMode::MulliganChoice) {
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.left || nav.right || nav.up || nav.down) {
                    mulliganChoiceIdx_ = 1 - mulliganChoiceIdx_;
                } else if (nav.back || nav.esc) {
                    duelMode_ = DuelInputMode::BrowseHand;
                } else if (nav.accept) {
                    if (mulliganChoiceIdx_ == 0 && performDuelMove(DuelMove::Mulligan)) {
                        duelHandIdx_ = 0;
                        duelMode_ = DuelInputMode::BrowseHand;
                        consumeEngineVisualEvents();
                        clampDuelSelection();
                        showNotice(tcgText("Mão inicial trocada!"), 2.2f);
                    } else {
                        duelMode_ = DuelInputMode::BrowseHand;
                    }
                }
                break;
            }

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
                        if (tutorialLesson_ >= 0 && tutorialStepIdx_ >= 0 &&
                            tutorialStepIdx_ < static_cast<int>(tutorialSteps_.size()) &&
                            tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)].action == TutorialExpectedAction::PlayEnergyReserve) {
                            const auto& step = tutorialSteps_[static_cast<size_t>(tutorialStepIdx_)];
                            const char* hint = (step.wrongMoveHint && step.wrongMoveHint[0]) ? step.wrongMoveHint : step.instruction;
                            if (hint && hint[0]) showNotice(tcgText(hint), 3.0f);
                            energyChoiceIdx_ = 1;
                        } else if (!engine_.hasAnyFriendlyCreature(myIdx)) {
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
                            if (engine_.canEquipOnCreature(myIdx, pendingHandCardIdx_, duelTargetSlot_, &why)) {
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
                                    if (engine_.canPlayCardFromHand(myIdx, pendingHandCardIdx_, &why)) {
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
                        } else if (tutorialLesson_ >= 0) {
                            duelMode_ = DuelInputMode::BrowseHand;
                            pendingHandCardIdx_ = -1;
                        }
                    }
                }
                break;
            }

            // 5b. Select Graveyard Creature (Cost 0 or 1) to Revive (Lich Necromante ETB!)
            if (duelMode_ == DuelInputMode::SelectGraveyardCard) {
                const int cnt = static_cast<int>(pendingGraveyardChoices_.size());
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.back || nav.esc || cnt <= 0) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                    pendingGraveyardChoices_.clear();
                } else if (nav.left || nav.up) {
                    graveyardPickerFocusIdx_ = (graveyardPickerFocusIdx_ + cnt - 1) % cnt;
                } else if (nav.right || nav.down) {
                    graveyardPickerFocusIdx_ = (graveyardPickerFocusIdx_ + 1) % cnt;
                } else if (nav.accept) {
                    const int gi = pendingGraveyardChoices_[static_cast<size_t>(std::clamp(graveyardPickerFocusIdx_, 0, cnt - 1))];
                    performDuelMove(DuelMove::Summon, pendingHandCardIdx_, -1, gi);
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                    pendingGraveyardChoices_.clear();
                    clampDuelSelection();
                    consumeEngineVisualEvents();
                    checkAndAwardDuelResult();
                }
                break;
            }

            // 5c. Interactive Free-Energy Relink Picker (Valquíria Solar / Cavaleiro Templário)
            if (duelMode_ == DuelInputMode::SelectFreeEnergyAttach) {
                const int cnt = std::min<int>(static_cast<int>(hum.freeEnergies.size()), 10);
                // Focus indices: 0..cnt-1 = free energy medallions, cnt = Confirm button, cnt+1 = Cancel button
                const int totalFocus = cnt + 2;
                auto countBits = [](uint32_t m) {
                    int n = 0;
                    for (int i = 0; i < 10; ++i) if (m & (1u << i)) ++n;
                    return n;
                };
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.back || nav.esc) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                    freeEnergyAttachMask_ = 0;
                } else if (nav.left) {
                    freeEnergyPickerFocus_ = (freeEnergyPickerFocus_ + totalFocus - 1) % totalFocus;
                } else if (nav.right) {
                    freeEnergyPickerFocus_ = (freeEnergyPickerFocus_ + 1) % totalFocus;
                } else if (nav.down) {
                    if (freeEnergyPickerFocus_ < cnt) freeEnergyPickerFocus_ = cnt;
                } else if (nav.up) {
                    if (freeEnergyPickerFocus_ >= cnt && cnt > 0) freeEnergyPickerFocus_ = 0;
                } else if (nav.accept) {
                    if (freeEnergyPickerFocus_ < cnt) {
                        const uint32_t bit = 1u << freeEnergyPickerFocus_;
                        if (freeEnergyAttachMask_ & bit) {
                            freeEnergyAttachMask_ &= ~bit;
                        } else if (countBits(freeEnergyAttachMask_) < freeEnergyAttachMax_) {
                            freeEnergyAttachMask_ |= bit;
                        } else {
                            showNotice(tcgText("Limite máximo de Energias para religar atingido."), 1.8f);
                        }
                    } else if (freeEnergyPickerFocus_ == cnt) {
                        const int maskArg = static_cast<int>(freeEnergyAttachMask_);
                        performDuelMove(DuelMove::Summon, pendingHandCardIdx_, -1, maskArg);
                        duelMode_ = DuelInputMode::BrowseHand;
                        pendingHandCardIdx_ = -1;
                        freeEnergyAttachMask_ = 0;
                        clampDuelSelection();
                        consumeEngineVisualEvents();
                        checkAndAwardDuelResult();
                    } else {
                        duelMode_ = DuelInputMode::BrowseHand;
                        pendingHandCardIdx_ = -1;
                        freeEnergyAttachMask_ = 0;
                    }
                }
                break;
            }

            // 6. Select Enemy Target (Enemy Creature 0..3 OR Opponent PV -1 for OnEnterDamageEnemy!)
            if (duelMode_ == DuelInputMode::SelectEnemySlot) {
                const TcgCardDef* sdef = (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size()))
                                             ? cat.findCard(hum.hand[static_cast<size_t>(pendingHandCardIdx_)].cardId)
                                             : nullptr;
                const bool isEtbSummon = (sdef && sdef->kind == TcgCardKind::Creature);
                const bool allowOppPv = (sdef && sdef->effectId == TcgEffectId::OnEnterDamageEnemy);
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.up && allowOppPv) {
                    duelTargetSlot_ = -1;
                } else if (nav.down && duelTargetSlot_ < 0) {
                    for (int s = 0; s < 4; ++s) {
                        if (opp.creatures[static_cast<size_t>(s)].has_value()) { duelTargetSlot_ = s; break; }
                    }
                } else if (nav.left) {
                    if (duelTargetSlot_ < 0) duelTargetSlot_ = 3;
                    else duelTargetSlot_ = (duelTargetSlot_ + 3) % 4;
                } else if (nav.right) {
                    if (duelTargetSlot_ < 0) duelTargetSlot_ = 0;
                    else duelTargetSlot_ = (duelTargetSlot_ + 1) % 4;
                } else if (nav.back || nav.esc) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                } else if (nav.accept) {
                    if (duelTargetSlot_ == -1 && allowOppPv) {
                        performDuelMove(DuelMove::Summon, pendingHandCardIdx_, -1, -1);
                        duelMode_ = DuelInputMode::BrowseHand;
                        pendingHandCardIdx_ = -1;
                        clampDuelSelection();
                        consumeEngineVisualEvents();
                        checkAndAwardDuelResult();
                    } else if (duelTargetSlot_ >= 0 && duelTargetSlot_ < 4 && opp.creatures[static_cast<size_t>(duelTargetSlot_)].has_value()) {
                        if (sdef && sdef->effectId == TcgEffectId::SpellDestroyWeakCreature &&
                            opp.creatures[static_cast<size_t>(duelTargetSlot_)]->currentHp > sdef->effectParam) {
                            showNotice(tcgText("Alvo precisa ter ") + std::to_string(sdef->effectParam) + tcgText(" HP ou menos."), 2.4f);
                        } else {
                            if (isEtbSummon) {
                                performDuelMove(DuelMove::Summon, pendingHandCardIdx_, -1, duelTargetSlot_);
                            } else {
                                performDuelMove(DuelMove::Spell, pendingHandCardIdx_, duelTargetSlot_);
                            }
                            duelMode_ = DuelInputMode::BrowseHand;
                            pendingHandCardIdx_ = -1;
                            clampDuelSelection();
                            consumeEngineVisualEvents();
                            checkAndAwardDuelResult();
                        }
                    } else {
                        showNotice(allowOppPv ? tcgText("Escolha uma criatura inimiga ou os PV do oponente.")
                                              : tcgText("Escolha uma criatura inimiga ocupada."), 2.0f);
                    }
                }
                break;
            }

            // 7. Select Attack Target (Enemy Creature Slot 0..3 OR Direct PV Target -1!)
            if (duelMode_ == DuelInputMode::SelectAttackTarget) {
                const bool directOk = engine_.canAttackDirect(myIdx, duelBoardSlot_);
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.up && directOk) {
                    duelTargetSlot_ = -1;
                } else if (nav.down && duelTargetSlot_ < 0 && engine_.hasAnyEnemyCreature(myIdx)) {
                    for (int s = 0; s < 4; ++s) {
                        if (engine_.canAttackTarget(myIdx, duelBoardSlot_, s)) { duelTargetSlot_ = s; break; }
                    }
                } else if (nav.left || nav.right) {
                    // Cycle through valid attack targets (occupied enemy creatures + direct PV if allowed)
                    std::vector<int> targets;
                    if (directOk) targets.push_back(-1);
                    for (int s = 0; s < 4; ++s) {
                        if (engine_.canAttackTarget(myIdx, duelBoardSlot_, s)) targets.push_back(s);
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
                    } else if (tutorialLesson_ < 0 && engine_.canCreatureAttack(myIdx, duelBoardSlot_)) {
                        showNotice(engine_.hasEnemyGuardCreature(myIdx)
                                       ? tcgText("Você deve atacar o Guardião inimigo primeiro!")
                                       : tcgText("Alvo inválido para ataque."),
                                   2.6f);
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
                else if (nav.up) {
                    duelMode_ = DuelInputMode::BrowseEnemyBoard;
                    duelTargetSlot_ = duelBoardSlot_;
                    if (duelTargetSlot_ < 0 || duelTargetSlot_ >= 4 ||
                        !opp.creatures[static_cast<size_t>(duelTargetSlot_)].has_value()) {
                        for (int s = 0; s < 4; ++s) {
                            if (opp.creatures[static_cast<size_t>(s)].has_value()) { duelTargetSlot_ = s; break; }
                        }
                    }
                } else if (nav.down || nav.back) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    setDuelPhase(DuelPhase::Main, false);
                } else if (nav.triangle) {
                    if (engine_.canActivateCreatureAbility(myIdx, duelBoardSlot_)) {
                        performDuelMove(DuelMove::Ability, duelBoardSlot_);
                        consumeEngineVisualEvents();
                    } else {
                        showNotice(tcgText("Esta criatura não possui habilidade ativável pronta."), 2.2f);
                    }
                } else if (nav.accept) {
                    if (tryAutoPassIfNoActions()) break;
                    std::string why;
                    if (engine_.canCreatureAttack(myIdx, duelBoardSlot_, &why)) {
                        if (kExpandedArena && engine_.stage() == TurnStage::Main) {
                            advanceHumanPhase();
                            if (engine_.stage() != TurnStage::Combat) {
                                duelMode_ = DuelInputMode::BrowseHand;
                                break;
                            }
                        }
                        duelMode_ = DuelInputMode::SelectAttackTarget;
                        if (engine_.canAttackDirect(myIdx, duelBoardSlot_) && !engine_.hasAnyEnemyCreature(myIdx)) {
                            duelTargetSlot_ = -1;
                        } else {
                            duelTargetSlot_ = -1;
                            for (int s = 0; s < 4; ++s) {
                                if (engine_.canAttackTarget(myIdx, duelBoardSlot_, s)) { duelTargetSlot_ = s; break; }
                            }
                            if (duelTargetSlot_ < 0 && engine_.canAttackDirect(myIdx, duelBoardSlot_)) {
                                duelTargetSlot_ = -1;
                            }
                        }
                    } else if (!why.empty()) {
                        showNotice(why, 2.4f);
                    }
                }
            } else if (duelMode_ == DuelInputMode::BrowseEnemyBoard) {
                if (nav.left) duelTargetSlot_ = (duelTargetSlot_ + 3) % 4;
                else if (nav.right) duelTargetSlot_ = (duelTargetSlot_ + 1) % 4;
                else if (nav.down || nav.back) {
                    duelMode_ = DuelInputMode::BrowseBoard;
                } else if (nav.accept) {
                    if (duelTargetSlot_ >= 0 && duelTargetSlot_ < 4 &&
                        opp.creatures[static_cast<size_t>(duelTargetSlot_)].has_value()) {
                        zoomMode_ = (zoomMode_ == CardZoomMode::Off) ? CardZoomMode::Card80 : CardZoomMode::Off;
                    }
                }
            }
            break;
        }
    }
}

bool TcgUi::handlePointer(int x, int y, bool clicked, int wheelDelta, int mouseButton) {
    usingPointerInput_ = true;
    if (screen_ == TcgScreen::DeckBuilder && deckRenameModalOpen_) {
        const ui::Rect box{kW / 2 - 260, kH / 2 - 120, 520, 240};
        const ui::Rect saveBtn{box.x + 36, box.y + box.h - 68, 210, 46};
        const ui::Rect cancelBtn{box.x + box.w - 246, box.y + box.h - 68, 210, 46};
        if (!clicked) {
            if (ptIn(x, y, saveBtn)) deckRenameFocus_ = 0;
            else if (ptIn(x, y, cancelBtn)) deckRenameFocus_ = 1;
            return true;
        }
        if (ptIn(x, y, saveBtn)) {
            deckRenameFocus_ = 0;
            typeText("\n");
        } else if (ptIn(x, y, cancelBtn) || !ptIn(x, y, box)) {
            deckRenameModalOpen_ = false;
        }
        return true;
    }
    if (supportQrOpen()) {
        const ui::Rect closeBtn = supportConfirmed_ ? kSupportConfirmedClose : kSupportQrClose;
        if (clicked && (ptIn(x, y, closeBtn) || !ptIn(x, y, kSupportQrPanel))) {
            supportCheckoutUrl_.clear();
            supportCheckoutRef_.clear();
            supportOpenedInBrowser_ = false;
            supportConfirmed_ = false;
            if (supportOnly_) exitRequested_ = true;
        }
        return true;
    }
    if (supportOnly_ && !supportAmountOpen_) {
        if (clicked) exitRequested_ = true;
        return true;
    }
    if (zoomMode_ != CardZoomMode::Off) {
        if (mouseButton == 3 && clicked) {
            zoomMode_ = CardZoomMode::Off;
            hasExplicitZoomCard_ = false;
            return true;
        }
        return handleZoomPointer(x, y, clicked, wheelDelta);
    }
    // Right-click on any card in DuelArena / DeckBuilder / Album inspects it directly;
    // right-click on empty space returns false so AppUi triggers Back/Cancel cleanly!
    if (mouseButton == 3 && clicked) {
        return tryInspectCardAtPoint(x, y);
    }
    if (onlineState_ == OnlineLobbyState::ReadyCheck && screen_ != TcgScreen::DuelArena) {
        const auto act = onlineReadyOverlay_.handlePointer(x, y, clicked, kW, kH);
        if (act == online::ReadyCheckAction::Accepted) respondOnlineReadyCheck(true);
        else if (act == online::ReadyCheckAction::Declined) respondOnlineReadyCheck(false);
        return true;
    }

    if (dualScreen_ && screen_ == TcgScreen::OnlineLobby &&
        (onlinePinModalOpen_ || onlineState_ == OnlineLobbyState::WaitingRoom)) {
        const ui::Rect regular = online::RoomPinPad::modalRect(kW, kH);
        const ui::Rect expanded = expandedPrivateRoomRect(regular);
        x = regular.x + static_cast<int>(std::floor((x - expanded.x) * static_cast<float>(regular.w) / expanded.w));
        y = regular.y + static_cast<int>(std::floor((y - expanded.y) * static_cast<float>(regular.h) / expanded.h));
    }

    if (screen_ == TcgScreen::OpponentSelect && wheelDelta != 0) {
        auto opps = buildFilteredOpponentIndices();
        const int totalRows = (static_cast<int>(opps.size()) + OpponentSelectLayout::kCols - 1) / OpponentSelectLayout::kCols;
        const int maxScroll = std::max(0, totalRows - OpponentSelectLayout::kVisRows);
        opponentScrollRow_ = std::clamp(opponentScrollRow_ - wheelDelta, 0, maxScroll);
        return true;
    }
    if (screen_ == TcgScreen::DeckBuilder && wheelDelta != 0) {
        AlbumLayout AL{offloadHandToSecondScreen_};
        if (ptIn(x, y, AL.rightDock) || x >= AL.rightDock.x - 24) {
            auto entries = buildDeckCollectionEntries();
            const int totalRows = (static_cast<int>(entries.size()) + AlbumLayout::kColCols - 1) / AlbumLayout::kColCols;
            const int maxScroll = std::max(0, totalRows - AlbumLayout::kColVisRows);
            deckColScrollRow_ = std::clamp(deckColScrollRow_ - wheelDelta, 0, maxScroll);
            if (!entries.empty()) {
                const int minIdx = deckColScrollRow_ * AlbumLayout::kColCols;
                const int maxIdx = std::min(static_cast<int>(entries.size()) - 1,
                                            (deckColScrollRow_ + AlbumLayout::kColVisRows) * AlbumLayout::kColCols - 1);
                deckColFocusIdx_ = std::clamp(deckColFocusIdx_, minIdx, std::max(minIdx, maxIdx));
            }
        } else {
            const int maxDeck = TcgCatalog::shared().balance().maxDeckSize;
            const int totalRows = (maxDeck + AlbumLayout::kCols - 1) / AlbumLayout::kCols;
            const int maxScroll = std::max(0, totalRows - AlbumLayout::kVisRows);
            deckScrollRow_ = std::clamp(deckScrollRow_ - wheelDelta, 0, maxScroll);
            if (!profile_.decks.empty()) {
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                const int cnt = static_cast<int>(profile_.decks[static_cast<size_t>(dIdx)].cards.size());
                if (cnt > 0) {
                    const int minIdx = std::min(cnt - 1, deckScrollRow_ * AlbumLayout::kCols);
                    const int maxIdx = std::min(cnt - 1, (deckScrollRow_ + AlbumLayout::kVisRows) * AlbumLayout::kCols - 1);
                    deckFocusIdx_ = std::clamp(deckFocusIdx_, minIdx, std::max(minIdx, maxIdx));
                }
            }
        }
        return true;
    }
    if (screen_ == TcgScreen::Album && wheelDelta != 0) {
        auto entries = buildAlbumCatalogEntries();
        const int totalRows = (static_cast<int>(entries.size()) + AlbumCatalogLayout::kCols - 1) / AlbumCatalogLayout::kCols;
        const int maxScroll = std::max(0, totalRows - AlbumCatalogLayout::kVisRows);
        albumScrollRow_ = std::clamp(albumScrollRow_ - wheelDelta, 0, maxScroll);
        return true;
    }

    if (screen_ == TcgScreen::OnlineLobby && wheelDelta != 0 && onlinePinModalOpen_) {
        if (onlinePinPad_.code.size() != 4 && onlinePinPad_.code.size() != 6) {
            onlinePinPad_.setCode(onlinePinPad_.code);
        }
        const int totalSlots = static_cast<int>(onlinePinPad_.code.size());
        for (int s = 0; s < totalSlots; ++s) {
            if (ptIn(x, y, online::RoomPinPad::modalPinSlotRect(s, totalSlots, kW, kH))) {
                onlineFocusBtn_ = 2;
                onlinePinPad_.cursor = s;
                const char cur = onlinePinPad_.code[static_cast<size_t>(s)];
                if (totalSlots <= 4 && cur >= '0' && cur <= '9') {
                    const int d = ((cur - '0') + (wheelDelta > 0 ? 1 : 9)) % 10;
                    onlinePinPad_.code[static_cast<size_t>(s)] = static_cast<char>('0' + d);
                } else {
                    constexpr int alphaLen = 32;
                    int idx = 0;
                    for (int i = 0; i < alphaLen; ++i) {
                        if (kOnlineRoomAlphabet[i] == cur) { idx = i; break; }
                    }
                    idx = (idx + (wheelDelta > 0 ? 1 : alphaLen - 1)) % alphaLen;
                    onlinePinPad_.code[static_cast<size_t>(s)] = kOnlineRoomAlphabet[idx];
                }
                return true;
            }
        }
    }

    // Hover & Scrollbar Drag handling
    if (!clicked) {
        if (screen_ == TcgScreen::DeckBuilder) {
            AlbumLayout AL{offloadHandToSecondScreen_};
            if (activeScrollbarDrag_ == 1) {
                const int maxDeck = TcgCatalog::shared().balance().maxDeckSize;
                const int totalRows = (maxDeck + AlbumLayout::kCols - 1) / AlbumLayout::kCols;
                const int maxScroll = std::max(0, totalRows - AlbumLayout::kVisRows);
                const float frac = std::clamp(static_cast<float>(y - AL.gridArea.y) / static_cast<float>(std::max(1, AL.gridArea.h)), 0.0f, 1.0f);
                deckScrollRow_ = std::clamp(static_cast<int>(std::lround(frac * maxScroll)), 0, maxScroll);
                if (!profile_.decks.empty()) {
                    const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                    const int cnt = static_cast<int>(profile_.decks[static_cast<size_t>(dIdx)].cards.size());
                    if (cnt > 0) {
                        const int minIdx = std::min(cnt - 1, deckScrollRow_ * AlbumLayout::kCols);
                        const int maxIdx = std::min(cnt - 1, (deckScrollRow_ + AlbumLayout::kVisRows) * AlbumLayout::kCols - 1);
                        deckFocusIdx_ = std::clamp(deckFocusIdx_, minIdx, std::max(minIdx, maxIdx));
                    }
                }
                return true;
            }
            if (activeScrollbarDrag_ == 2) {
                auto entries = buildDeckCollectionEntries();
                const int totalRows = (static_cast<int>(entries.size()) + AlbumLayout::kColCols - 1) / AlbumLayout::kColCols;
                const int maxScroll = std::max(0, totalRows - AlbumLayout::kColVisRows);
                const float frac = std::clamp(static_cast<float>(y - AL.collectionArea.y) / static_cast<float>(std::max(1, AL.collectionArea.h)), 0.0f, 1.0f);
                deckColScrollRow_ = std::clamp(static_cast<int>(std::lround(frac * maxScroll)), 0, maxScroll);
                if (!entries.empty()) {
                    const int minIdx = deckColScrollRow_ * AlbumLayout::kColCols;
                    const int maxIdx = std::min(static_cast<int>(entries.size()) - 1,
                                                (deckColScrollRow_ + AlbumLayout::kColVisRows) * AlbumLayout::kColCols - 1);
                    deckColFocusIdx_ = std::clamp(deckColFocusIdx_, minIdx, std::max(minIdx, maxIdx));
                }
                return true;
            }
            const bool prevKw = deckKwHover_;
            const DeckZone prevZone = deckZone_;
            const int prevTop = deckTopFocus_, prevAct = deckActionFocus_, prevElem = deckElemTabFocus_, prevInsp = deckInspFocus_;
            deckKwHover_ = ptIn(x, y, AL.kwLinkRect);
            if (ptIn(x, y, AL.backBtn)) {
                deckZone_ = DeckZone::TopBar; deckTopFocus_ = 0;
            } else {
                bool hitBtn = false;
                for (int i = 0; i <= 4 && !hitBtn; ++i) {
                    if (ptIn(x, y, AL.deckActionRect(i))) { deckZone_ = DeckZone::DeckActions; deckActionFocus_ = i; hitBtn = true; }
                }
                for (int i = 0; i < 5 && !hitBtn; ++i) {
                    if (ptIn(x, y, AL.elemTabRect(i))) { deckZone_ = DeckZone::ElemTabs; deckElemTabFocus_ = i; hitBtn = true; }
                }
                for (int k = 0; k < 5 && !hitBtn; ++k) {
                    if (ptIn(x, y, AL.colFilterRect(k))) { deckZone_ = DeckZone::ElemTabs; deckElemTabFocus_ = 5 + k; hitBtn = true; }
                }
                for (int b = 1; b <= 3 && !hitBtn; ++b) {
                    if (ptIn(x, y, AL.inspBtnRect(b))) { deckZone_ = DeckZone::Inspector; deckInspFocus_ = b; hitBtn = true; }
                }
            }
            return prevKw != deckKwHover_ || prevZone != deckZone_ || prevTop != deckTopFocus_ ||
                   prevAct != deckActionFocus_ || prevElem != deckElemTabFocus_ || prevInsp != deckInspFocus_;
        }
        if (screen_ == TcgScreen::Album) {
            AlbumCatalogLayout ACL{offloadHandToSecondScreen_};
            if (albumSellPointerHeld_ && !ptIn(x, y, ACL.inspBtnRect(2))) {
                albumSellPointerHeld_ = false;
                if (!albumSellKeyHeld_) albumSellHoldSec_ = 0.0f;
            }
            if (activeScrollbarDrag_ == 3) {
                auto entries = buildAlbumCatalogEntries();
                const int totalRows = (static_cast<int>(entries.size()) + AlbumCatalogLayout::kCols - 1) / AlbumCatalogLayout::kCols;
                const int maxScroll = std::max(0, totalRows - AlbumCatalogLayout::kVisRows);
                const float frac = std::clamp(static_cast<float>(y - ACL.gridArea.y) / static_cast<float>(std::max(1, ACL.gridArea.h)), 0.0f, 1.0f);
                albumScrollRow_ = std::clamp(static_cast<int>(std::lround(frac * maxScroll)), 0, maxScroll);
                return true;
            }
            const bool prevKw = albumKwHover_;
            const AlbumZone prevZone = albumZone_;
            const int prevTop = albumTopFocus_, prevElem = albumElemFocus_, prevInsp = albumInspFocus_;
            albumKwHover_ = albumCardSelected_ && ptIn(x, y, ACL.kwLinkRect);
            if (ptIn(x, y, ACL.backBtn)) {
                albumZone_ = AlbumZone::TopBar; albumTopFocus_ = 0;
            } else {
                bool hitBtn = false;
                for (int i = 0; i < 4 && !hitBtn; ++i) {
                    if (ptIn(x, y, ACL.filterTabRect(i))) { albumZone_ = AlbumZone::TopBar; albumTopFocus_ = 1 + i; hitBtn = true; }
                }
                for (int i = 0; i <= 10 && !hitBtn; ++i) {
                    if (ptIn(x, y, ACL.elemTabRect(i))) { albumZone_ = AlbumZone::ElemTabs; albumElemFocus_ = i; hitBtn = true; }
                }
                if (!hitBtn && albumCardSelected_) {
                    if (ptIn(x, y, ACL.inspBtnRect(1))) { albumZone_ = AlbumZone::Inspector; albumInspFocus_ = 1; }
                    else if (ptIn(x, y, ACL.inspBtnRect(2))) { albumZone_ = AlbumZone::Inspector; albumInspFocus_ = 2; }
                }
            }
            return prevKw != albumKwHover_ || prevZone != albumZone_ || prevTop != albumTopFocus_ ||
                   prevElem != albumElemFocus_ || prevInsp != albumInspFocus_;
        }
        if (screen_ == TcgScreen::MainMenu && !supportAmountOpen_ && unavailableModalKind_ == 0) {
            LobbyLayout LL{duelExpansion_, offloadHandToSecondScreen_};
            const bool prevCar = menuCarouselFocused_;
            const int prevIdx = menuFocusIdx_;
            if (ptIn(x, y, LL.carousel)) {
                menuCarouselFocused_ = true;
            } else {
                for (int i = 0; i < 8; ++i) {
                    if (ptIn(x, y, LL.actionCardRect(i))) {
                        menuCarouselFocused_ = false;
                        menuFocusIdx_ = i;
                        break;
                    }
                }
            }
            return (prevCar != menuCarouselFocused_ || prevIdx != menuFocusIdx_);
        }
        if (screen_ == TcgScreen::TutorialSelect) {
            const int prevH = tutorialHoverIdx_;
            const int prevF = tutorialFocusIdx_;
            tutorialHoverIdx_ = -1;
            const ui::Rect backBtn = offloadHandToSecondScreen_ ? ui::Rect{264, 28, 160, 46} : ui::Rect{44, 28, 176, 46};
            auto lessonRect = [&](int idx) -> ui::Rect {
                const int col = idx % 3;
                const int row = idx / 3;
                if (offloadHandToSecondScreen_) {
                    return {264 + col * 468, 152 + row * 442, 444, 418};
                }
                return {56 + col * 612, 152 + row * 442, 584, 418};
            };
            if (ptIn(x, y, backBtn)) {
                tutorialHoverIdx_ = kTutorialLessonCount;
                tutorialFocusIdx_ = kTutorialLessonCount;
            } else {
                for (int i = 0; i < kTutorialLessonCount; ++i) {
                    if (ptIn(x, y, lessonRect(i))) {
                        tutorialHoverIdx_ = i;
                        tutorialFocusIdx_ = i;
                        break;
                    }
                }
            }
            return prevH != tutorialHoverIdx_ || prevF != tutorialFocusIdx_;
        }
        if (screen_ == TcgScreen::OnlineLobby) {
            OnlineLobbyLayout OLL{offloadHandToSecondScreen_};
            const int prevHov = onlineHoverBtn_;
            onlineHoverBtn_ = -1;
            if (onlinePinModalOpen_ || onlineState_ == OnlineLobbyState::WaitingRoom) {
                if (ptIn(x, y, online::RoomPinPad::modalHostBtnRect(kW, kH))) onlineHoverBtn_ = 1;
                else if (ptIn(x, y, online::RoomPinPad::modalJoinBtnRect(kW, kH))) onlineHoverBtn_ = 3;
                else if (ptIn(x, y, online::RoomPinPad::modalCloseRect(kW, kH))) onlineHoverBtn_ = 4;
                else if (ptIn(x, y, online::RoomPinPad::modalStreamerBtnRect(kW, kH))) onlineHoverBtn_ = 5;
                else if (ptIn(x, y, online::RoomPinPad::modalCopyBtnRect(kW, kH))) onlineHoverBtn_ = 6;
                else {
                    const int totalSlots = static_cast<int>(onlinePinPad_.code.size());
                    for (int s = 0; s < totalSlots; ++s) {
                        if (ptIn(x, y, online::RoomPinPad::modalPinSlotRect(s, totalSlots, kW, kH))) {
                            onlineHoverBtn_ = 2;
                            break;
                        }
                    }
                }
            } else if (dualScreen_) {
                if (ptIn(x, y, OLL.backBtn)) onlineHoverBtn_ = 4;
            } else {
                if (ptIn(x, y, OLL.queueBtn)) { onlineHoverBtn_ = 0; onlineFocusBtn_ = 0; }
                else if (ptIn(x, y, OLL.friendRoomBtn)) { onlineHoverBtn_ = 1; onlineFocusBtn_ = 1; }
                else if (ptIn(x, y, OLL.backBtn)) onlineHoverBtn_ = 4;
                else if (ptIn(x, y, OLL.deckSwapBtn) || ptIn(x, y, OLL.deckArtHit)) onlineHoverBtn_ = 7;
                else if (ptIn(x, y, OLL.casualTab)) onlineHoverBtn_ = 8;
                else if (ptIn(x, y, OLL.rankedTab)) onlineHoverBtn_ = 9;
            }
            return prevHov != onlineHoverBtn_;
        }
        if (screen_ == TcgScreen::BoosterShop) {
            BoosterLayout BL{offloadHandToSecondScreen_};
            const int prevBtn = boosterFocusBtn_;
            if (boosterPhase_ == BoosterPhase::Idle) {
                if (ptIn(x, y, BL.buyBtn) || ptIn(x, y, BL.packIdle)) boosterFocusBtn_ = 0;
                else if (ptIn(x, y, BL.backBtn)) boosterFocusBtn_ = 1;
                else {
                    for (int s = 0; s < kWeeklyShopSlotCount; ++s) {
                        if (ptIn(x, y, BL.weeklyCard(s)) || ptIn(x, y, BL.weeklyBuyBtn(s))) {
                            boosterFocusBtn_ = 2 + s;
                            break;
                        }
                    }
                }
            } else if (boosterPhase_ == BoosterPhase::CardReveal && !boosterReturnToLoft_ && !boosterReturnToTutorial_) {
                if (ptIn(x, y, BL.buyAgainBtn)) boosterFocusBtn_ = 0;
                else if (ptIn(x, y, BL.backMenuBtn)) boosterFocusBtn_ = 1;
            }
            return prevBtn != boosterFocusBtn_;
        }
        if (screen_ == TcgScreen::AiTierSelect) {
            AiTierSelectLayout AL{offloadHandToSecondScreen_};
            const int prevHover = aiTierHoverAction_;
            const TcgAiTier prevTier = selectedAiTier_;
            aiTierHoverAction_ = -1;
            for (int t = 0; t < kAiTierCount; ++t) {
                if (ptIn(x, y, AL.tierCardRect(t))) {
                    aiTierHoverAction_ = t;
                    selectedAiTier_ = static_cast<TcgAiTier>(t);
                    break;
                }
            }
            if (aiTierHoverAction_ < 0) {
                if (ptIn(x, y, AL.practiceBtn)) aiTierHoverAction_ = 4;
                else if (ptIn(x, y, AL.backBtn)) aiTierHoverAction_ = 5;
            }
            return prevHover != aiTierHoverAction_ || prevTier != selectedAiTier_;
        }
        if (screen_ == TcgScreen::OpponentSelect) {
            OpponentSelectLayout OL{offloadHandToSecondScreen_};
            const int prevHover = opponentHoverAction_;
            opponentHoverAction_ = -1;
            if (ptIn(x, y, OL.startBtn)) opponentHoverAction_ = 0;
            else if (ptIn(x, y, OL.randomBtn)) opponentHoverAction_ = 1;
            else if (ptIn(x, y, OL.backBtn)) opponentHoverAction_ = 2;
            return prevHover != opponentHoverAction_;
        }
        if (screen_ == TcgScreen::DuelArena && engine_.isActive()) {
            if (engine_.isGameOver()) {
                const int prev = duelResultIdx_;
                if (ptIn(x, y, resultButton(0))) duelResultIdx_ = 0;
                else if (ptIn(x, y, resultButton(1))) duelResultIdx_ = 1;
                return prev != duelResultIdx_;
            }
            if (duelPaused_) {
                const int prev = duelPauseIdx_;
                for (int i = 0; i < 4; ++i) {
                    if (ptIn(x, y, {kW / 2 - 210, 396 + i * 70, 420, 56})) { duelPauseIdx_ = i; break; }
                }
                return prev != duelPauseIdx_;
            }
            if (engine_.hasPendingTrapPrompt()) {
                const auto& tp = engine_.pendingTrapPrompt();
                if (tp.trapOwner == duelMyPlayerIdx()) {
                    const int eligCount = static_cast<int>(tp.eligibleTrapSlots.size());
                    const int prev = trapChoiceBtn_;
                    if (ptIn(x, y, trapChoiceButton(eligCount, 0))) trapChoiceBtn_ = 0;
                    else if (ptIn(x, y, trapChoiceButton(eligCount, 1))) trapChoiceBtn_ = 1;
                    return prev != trapChoiceBtn_;
                }
            }
            if (duelMode_ == DuelInputMode::MulliganChoice) {
                const int prev = mulliganChoiceIdx_;
                if (ptIn(x, y, {kW / 2 - 330, 560, 310, 64})) mulliganChoiceIdx_ = 0;
                else if (ptIn(x, y, {kW / 2 + 20, 560, 310, 64})) mulliganChoiceIdx_ = 1;
                return prev != mulliganChoiceIdx_;
            }
            if (duelMode_ == DuelInputMode::EnergyChoice) {
                const int prev = energyChoiceIdx_;
                if (ptIn(x, y, {kW / 2 - 330, 560, 310, 64})) energyChoiceIdx_ = 0;
                else if (ptIn(x, y, {kW / 2 + 20, 560, 310, 64})) energyChoiceIdx_ = 1;
                return prev != energyChoiceIdx_;
            }
            if (duelMode_ == DuelInputMode::SelectFreeEnergyAttach) {
                const auto& hum = engine_.player(duelMyPlayerIdx());
                const int cnt = std::min<int>(static_cast<int>(hum.freeEnergies.size()), 10);
                const ui::Rect box{kW / 2 - 420, 260, 840, 440};
                const int medSpacing = 74;
                const int totalMedW = cnt * medSpacing;
                const int medStartX = box.x + (box.w - totalMedW) / 2 + medSpacing / 2;
                const int medY = box.y + 215;
                const int prev = freeEnergyPickerFocus_;
                for (int i = 0; i < cnt; ++i) {
                    const ui::Rect mr{medStartX + i * medSpacing - 32, medY - 32, 64, 64};
                    if (ptIn(x, y, mr)) { freeEnergyPickerFocus_ = i; break; }
                }
                const ui::Rect confirmBtn{box.x + box.w / 2 - 236, box.y + box.h - 82, 224, 52};
                const ui::Rect cancelBtn{box.x + box.w / 2 + 12, box.y + box.h - 82, 224, 52};
                if (ptIn(x, y, confirmBtn)) freeEnergyPickerFocus_ = cnt;
                else if (ptIn(x, y, cancelBtn)) freeEnergyPickerFocus_ = cnt + 1;
                return prev != freeEnergyPickerFocus_;
            }
            if (duelMode_ == DuelInputMode::SelectGraveyardCard) {
                const int cnt = std::min<int>(static_cast<int>(pendingGraveyardChoices_.size()), 5);
                const int cardW = 190, cardH = 266, gap = 22;
                const int totW = cnt * cardW + std::max(0, cnt - 1) * gap;
                const int boxW = std::max(640, totW + 84);
                const ui::Rect box{(kW - boxW) / 2, 270, boxW, 470};
                const int sx = box.x + (box.w - totW) / 2;
                const int prev = graveyardPickerFocusIdx_;
                for (int i = 0; i < cnt; ++i) {
                    if (ptIn(x, y, {sx + i * (cardW + gap), box.y + 92, cardW, cardH})) {
                        graveyardPickerFocusIdx_ = i;
                        break;
                    }
                }
                return prev != graveyardPickerFocusIdx_;
            }
        }
        if (screen_ == TcgScreen::BoosterShop && boosterPhase_ == BoosterPhase::CardReveal && boosterDragging_) {
            boosterDragDx_ = static_cast<float>(x - boosterDragStartX_);
            return true;
        }
        if (screen_ == TcgScreen::MainMenu && supportAmountOpen_) {
            const int prevHover = supportHoverBtn_;
            supportHoverBtn_ = -1;
            if (!supportPilotCheckout_) {
                for (int i = 0; i < 4; ++i) {
                    if (ptIn(x, y, supportPresetRect(i))) { supportHoverBtn_ = 10 + i; supportFocusItem_ = i; break; }
                }
                if (supportHoverBtn_ < 0 && ptIn(x, y, kSupportMinus)) { supportHoverBtn_ = 0; supportFocusItem_ = 4; }
                else if (supportHoverBtn_ < 0 && ptIn(x, y, kSupportPlus)) { supportHoverBtn_ = 1; supportFocusItem_ = 5; }
                else if (supportHoverBtn_ < 0 && ptIn(x, y, kSupportStep)) { supportHoverBtn_ = 2; supportFocusItem_ = 6; }
            }
            if (supportHoverBtn_ < 0 && ptIn(x, y, kSupportCancel)) { supportHoverBtn_ = 3; supportFocusItem_ = 7; }
            else if (supportHoverBtn_ < 0 && ptIn(x, y, kSupportConfirm)) { supportHoverBtn_ = 4; supportFocusItem_ = 8; }
            return prevHover != supportHoverBtn_;
        }
        const DuelHoverKind prevKind = duelHoverKind_;
        const int prevSlot = duelHoverSlot_;
        if (touchHoldActive_) {
            const int dx = x - touchHoldStartX_;
            const int dy = y - touchHoldStartY_;
            if (dx * dx + dy * dy > 18 * 18) {
                touchHoldActive_ = false;
                touchHoldSec_ = 0.0f;
            }
        }
        if (screen_ == TcgScreen::DuelArena && engine_.isActive() && !duelPaused_ && !engine_.isGameOver() &&
            !engine_.hasPendingTrapPrompt() && duelMode_ != DuelInputMode::EnergyChoice) {
            DuelLayout L{offloadHandToSecondScreen_};
            const int myIdx = duelMyPlayerIdx();
            const int oppIdx = 1 - myIdx;
            const auto& hum = engine_.player(myIdx);
            const auto& opp = engine_.player(oppIdx);

            // Live Click-and-Drag Attacker Aiming in Combat / Main Phase (Mouse & Touch!)
            if (dragAttackerSlot_ >= 0 && dragAttackerSlot_ < 4 && engine_.activePlayer() == myIdx &&
                engine_.canCreatureAttack(myIdx, dragAttackerSlot_)) {
                dragCurX_ = x;
                dragCurY_ = y;
                const int ddx = x - dragStartX_;
                const int ddy = y - dragStartY_;
                if (!draggingAttacker_ && (ddx * ddx + ddy * ddy >= 14 * 14)) {
                    draggingAttacker_ = true;
                    touchHoldActive_ = false;
                    duelBoardSlot_ = dragAttackerSlot_;
                    if (kExpandedArena && engine_.stage() == TurnStage::Main) advanceHumanPhase();
                }
                if (draggingAttacker_) {
                    duelTargetSlot_ = -2;
                    for (int os = 0; os < 4; ++os) {
                        if (opp.creatures[static_cast<size_t>(os)].has_value() && ptIn(x, y, L.oppCreatures[static_cast<size_t>(os)])) {
                            duelTargetSlot_ = os;
                            break;
                        }
                    }
                    if (duelTargetSlot_ == -2 && engine_.canAttackDirect(myIdx, dragAttackerSlot_) &&
                        (ptIn(x, y, L.oppPvBox) || y < 110)) {
                        duelTargetSlot_ = -1;
                    }
                    return true;
                }
            }

            // Live Drag-and-Drop tracking for playable hand cards (Mouse & Touch!)
            if (dragPressHandIdx_ >= 0 && dragPressHandIdx_ < static_cast<int>(hum.hand.size()) &&
                engine_.activePlayer() == myIdx) {
                dragCurX_ = x;
                dragCurY_ = y;
                const int ddx = x - dragStartX_;
                const int ddy = y - dragStartY_;
                if (!draggingHandCard_ && (ddx * ddx + ddy * ddy >= 14 * 14)) {
                    draggingHandCard_ = true;
                    touchHoldActive_ = false;
                }
                if (draggingHandCard_) {
                    dragHoverFriendlySlot_ = -1;
                    for (int s = 0; s < 4; ++s) {
                        if (hum.creatures[static_cast<size_t>(s)].has_value() && ptIn(x, y, L.plyCreatures[static_cast<size_t>(s)])) {
                            dragHoverFriendlySlot_ = s;
                            break;
                        }
                    }
                    return true;
                }
            }

            duelHoverKind_ = DuelHoverKind::None;
            duelHoverSlot_ = -1;

            // Hovering targets OR targeting arrows highlights the target arrow dynamically!
            if (engine_.activePlayer() == myIdx &&
                (duelMode_ == DuelInputMode::SelectAttackTarget ||
                 duelMode_ == DuelInputMode::SelectEnemySlot ||
                 duelMode_ == DuelInputMode::SelectFriendlySlot)) {
                const int prevTarget = duelTargetSlot_;
                float sx = static_cast<float>(kW / 2), sy = static_cast<float>(kH - 120);
                if (duelMode_ == DuelInputMode::SelectAttackTarget && duelBoardSlot_ >= 0 && duelBoardSlot_ < 4) {
                    const ui::Rect sr = L.plyCreatures[static_cast<size_t>(duelBoardSlot_)];
                    sx = static_cast<float>(sr.x + sr.w / 2);
                    sy = static_cast<float>(sr.y + 18);
                } else if (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size())) {
                    const ui::Rect hr = duelHandCardRect(L, static_cast<int>(hum.hand.size()), pendingHandCardIdx_, false, true);
                    sx = static_cast<float>(hr.x + hr.w / 2);
                    sy = static_cast<float>(hr.y + 18);
                }
                if (duelMode_ == DuelInputMode::SelectAttackTarget) {
                    const bool directOk = engine_.canAttackDirect(myIdx, duelBoardSlot_);
                    const float htx = static_cast<float>(L.oppPvBox.x + L.oppPvBox.w / 2);
                    const float hty = static_cast<float>(L.oppPvBox.y + L.oppPvBox.h / 2);
                    if (directOk && (ptIn(x, y, L.oppPvBox) || pointNearDuelArrow(x, y, sx, sy, htx, hty))) {
                        duelTargetSlot_ = -1;
                    } else {
                        for (int s = 0; s < 4; ++s) {
                            if (!opp.creatures[static_cast<size_t>(s)].has_value()) continue;
                            const ui::Rect tr = L.oppCreatures[static_cast<size_t>(s)];
                            if (ptIn(x, y, tr) || pointNearDuelArrow(x, y, sx, sy, static_cast<float>(tr.x + tr.w / 2), static_cast<float>(tr.y + tr.h / 2))) {
                                duelTargetSlot_ = s;
                                break;
                            }
                        }
                    }
                } else if (duelMode_ == DuelInputMode::SelectEnemySlot) {
                    const TcgCardDef* sdef = (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size()))
                                                 ? TcgCatalog::shared().findCard(hum.hand[static_cast<size_t>(pendingHandCardIdx_)].cardId)
                                                 : nullptr;
                    const bool allowOppPv = (sdef && sdef->effectId == TcgEffectId::OnEnterDamageEnemy);
                    const float htx = static_cast<float>(L.oppPvBox.x + L.oppPvBox.w / 2);
                    const float hty = static_cast<float>(L.oppPvBox.y + L.oppPvBox.h / 2);
                    if (allowOppPv && (ptIn(x, y, L.oppPvBox) || pointNearDuelArrow(x, y, sx, sy, htx, hty))) {
                        duelTargetSlot_ = -1;
                    } else {
                        for (int s = 0; s < 4; ++s) {
                            if (!opp.creatures[static_cast<size_t>(s)].has_value()) continue;
                            const ui::Rect tr = L.oppCreatures[static_cast<size_t>(s)];
                            if (ptIn(x, y, tr) || pointNearDuelArrow(x, y, sx, sy, static_cast<float>(tr.x + tr.w / 2), static_cast<float>(tr.y + tr.h / 2))) {
                                duelTargetSlot_ = s;
                                break;
                            }
                        }
                    }
                } else if (duelMode_ == DuelInputMode::SelectFriendlySlot) {
                    for (int s = 0; s < 4; ++s) {
                        if (!hum.creatures[static_cast<size_t>(s)].has_value()) continue;
                        const ui::Rect tr = L.plyCreatures[static_cast<size_t>(s)];
                        if (ptIn(x, y, tr) || pointNearDuelArrow(x, y, sx, sy, static_cast<float>(tr.x + tr.w / 2), static_cast<float>(tr.y + tr.h / 2))) {
                            duelTargetSlot_ = s;
                            break;
                        }
                    }
                }
                if (duelTargetSlot_ != prevTarget) return true;
            }

            if (kExpandedArena && duelMode_ == DuelInputMode::BrowseHand && engine_.activePlayer() == myIdx) {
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
            LobbyLayout LL{duelExpansion_, offloadHandToSecondScreen_};
            if (supportAmountOpen_) {
                if (!ptIn(x, y, kSupportPanel)) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                    if (supportOnly_) exitRequested_ = true;
                    return true;
                }
                if (!supportPilotCheckout_) {
                    for (int i = 0; i < 4; ++i) {
                        if (ptIn(x, y, supportPresetRect(i))) {
                            supportAmountMinor_ = kSupportPresetCents[static_cast<size_t>(i)];
                            supportHoverBtn_ = 10 + i;
                            supportFocusItem_ = i;
                            return true;
                        }
                    }
                    if (ptIn(x, y, kSupportMinus) || ptIn(x, y, kSupportPlus)) {
                        const bool isPlus = ptIn(x, y, kSupportPlus);
                        const int delta = kSupportSteps[supportStepIndex_] * (isPlus ? 1 : -1);
                        supportAmountMinor_ = std::clamp(supportAmountMinor_ + delta, 100, 100000);
                        supportFocusItem_ = isPlus ? 5 : 4;
                        return true;
                    }
                    if (ptIn(x, y, kSupportStep)) {
                        supportStepIndex_ = (supportStepIndex_ + 1) % kSupportSteps.size();
                        supportFocusItem_ = 6;
                        return true;
                    }
                }
                if (ptIn(x, y, kSupportConfirm) && supportCheckoutEnabled_ && gold_ >= 0) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                    supportRequested_ = true;
                } else if (ptIn(x, y, kSupportCancel)) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                    if (supportOnly_) exitRequested_ = true;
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
            for (int i = 0; i < 8; ++i) {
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

        case TcgScreen::TutorialSelect: {
            const ui::Rect backBtn = offloadHandToSecondScreen_ ? ui::Rect{264, 28, 160, 46} : ui::Rect{44, 28, 176, 46};
            if (ptIn(x, y, backBtn)) {
                screen_ = TcgScreen::MainMenu;
                return true;
            }
            for (int i = 0; i < kTutorialLessonCount; ++i) {
                const int col = i % 3;
                const int row = i / 3;
                const ui::Rect card = offloadHandToSecondScreen_
                                          ? ui::Rect{264 + col * 468, 152 + row * 442, 444, 418}
                                          : ui::Rect{56 + col * 612, 152 + row * 442, 584, 418};
                if (ptIn(x, y, card)) {
                    tutorialFocusIdx_ = i;
                    startTutorialLesson(i);
                    return true;
                }
            }
            return true;
        }

        case TcgScreen::AiTierSelect: {
            AiTierSelectLayout AL{offloadHandToSecondScreen_};
            if (ptIn(x, y, AL.backBtn)) {
                screen_ = TcgScreen::MainMenu;
                return true;
            }
            if (ptIn(x, y, AL.practiceBtn)) {
                openOpponentSelectScreen();
                return true;
            }
            for (int t = 0; t < kAiTierCount; ++t) {
                if (ptIn(x, y, AL.tierStartBtn(t))) {
                    selectedAiTier_ = static_cast<TcgAiTier>(t);
                    startDuelNow(selectedAiTier_);
                    return true;
                }
                if (ptIn(x, y, AL.tierCardRect(t))) {
                    const bool alreadySelected = (static_cast<int>(selectedAiTier_) == t);
                    selectedAiTier_ = static_cast<TcgAiTier>(t);
                    if (alreadySelected) {
                        startDuelNow(selectedAiTier_);
                    }
                    return true;
                }
            }
            return true;
        }

        case TcgScreen::LocalRoomLobby: {
            const ui::Rect panel{kW / 2 - 520, 150, 1040, 760};
            const ui::Rect btnDeck{panel.x + 60, panel.y + 490, 440, 68};
            const ui::Rect btnReady{panel.x + 540, panel.y + 490, 440, 68};
            const ui::Rect btnSpec{panel.x + 60, panel.y + 580, 440, 68};
            const ui::Rect btnBack{panel.x + 540, panel.y + 580, 440, 68};
            if (ptIn(x, y, btnDeck)) {
                localLobbyFocus_ = 0;
                if (!profile_.decks.empty()) {
                    localLobbyDeckIdx_ = (localLobbyDeckIdx_ + 1) % static_cast<int>(profile_.decks.size());
                    profile_.activeDeckIdx = localLobbyDeckIdx_;
                    if (onRoomSelectDeck) onRoomSelectDeck(profile_.decks[static_cast<size_t>(localLobbyDeckIdx_)]);
                }
            } else if (ptIn(x, y, btnReady)) {
                localLobbyFocus_ = 1;
                const int s = localRoomInfo_.localSeat;
                const bool curReady = (s >= 0 && s <= 1) ? localRoomInfo_.seatReady[static_cast<size_t>(s)] : false;
                if (onRoomToggleReady) onRoomToggleReady(!curReady);
            } else if (ptIn(x, y, btnSpec)) {
                localLobbyFocus_ = 2;
                if (onRoomSpectate) onRoomSpectate();
            } else if (ptIn(x, y, btnBack)) {
                localLobbyFocus_ = 3;
                if (onRoomLeave) onRoomLeave();
                screen_ = TcgScreen::MainMenu;
            }
            return true;
        }

        case TcgScreen::OnlineLobby: {
            OnlineLobbyLayout OLL{offloadHandToSecondScreen_};
            if (onlinePinPad_.code.size() != 4 && onlinePinPad_.code.size() != 6) {
                onlinePinPad_.setCode(onlinePinPad_.code);
            }
            if (onlinePinModalOpen_ || onlineState_ == OnlineLobbyState::WaitingRoom) {
                onlinePinModalOpen_ = true;
                const auto padAct = onlinePinPad_.handleModalNumpadClick(x, y, kW, kH);
                if (padAct != online::PinPadAction::None) {
                    if (padAct == online::PinPadAction::Confirmed) onlineFocusBtn_ = 3;
                    else onlineFocusBtn_ = 2;
                    return true;
                }
                if (ptIn(x, y, online::RoomPinPad::modalCloseRect(kW, kH)) ||
                    !ptIn(x, y, online::RoomPinPad::modalRect(kW, kH))) {
                    if (onlineState_ == OnlineLobbyState::WaitingRoom) cancelOnlineLobbyWait(true);
                    onlinePinPad_.editing = false;
                    onlinePinModalOpen_ = false;
                    onlineFocusBtn_ = 1;
                    return true;
                }
                if (ptIn(x, y, online::RoomPinPad::modalHostBtnRect(kW, kH))) {
                    onlineFocusBtn_ = 1;
                    onlinePinPad_.editing = false;
                    if (onlineState_ == OnlineLobbyState::WaitingRoom) cancelOnlineLobbyWait(true);
                    else createOnlinePrivateRoom();
                    return true;
                }
                if (onlineState_ == OnlineLobbyState::WaitingRoom &&
                    ptIn(x, y, online::RoomPinPad::modalStreamerBtnRect(kW, kH))) {
                    onlinePinPad_.toggleStreamHidden();
                    return true;
                }
                if (onlineState_ == OnlineLobbyState::WaitingRoom && !onlineCreatedRoomCode_.empty() &&
                    ptIn(x, y, online::RoomPinPad::modalCopyBtnRect(kW, kH))) {
                    onlinePinPad_.requestCopy(onlineCreatedRoomCode_, copyToClipboard);
                    showNotice(tcgText("PIN ") + onlineCreatedRoomCode_ + tcgText(" copiado! Compartilhe com seu amigo."), 3.0f);
                    return true;
                }
                const int totalSlots = static_cast<int>(onlinePinPad_.code.size());
                for (int s = 0; s < totalSlots; ++s) {
                    if (ptIn(x, y, online::RoomPinPad::modalPinSlotRect(s, totalSlots, kW, kH))) {
                        if (onlineState_ != OnlineLobbyState::Idle) return true;
                        onlineFocusBtn_ = 2;
                        onlinePinPad_.openNumpad(s);
                        return true;
                    }
                }
                if (ptIn(x, y, online::RoomPinPad::modalJoinBtnRect(kW, kH))) {
                    onlineFocusBtn_ = 3;
                    onlinePinPad_.editing = false;
                    if (onlineState_ != OnlineLobbyState::WaitingRoom) joinOnlinePrivateRoom();
                    return true;
                }
                return true;
            }

            // Main Stage clicks
            if (ptIn(x, y, OLL.backBtn)) {
                screen_ = TcgScreen::MainMenu;
                return true;
            }
            if (dualScreen_) return false;
            if (ptIn(x, y, OLL.casualTab)) {
                onlineRankedTab_ = false;
                return true;
            }
            if (ptIn(x, y, OLL.rankedTab)) {
                // Ranked is greyed out and non-selectable until Season 1
                return true;
            }
            if (ptIn(x, y, OLL.deckSwapBtn) || ptIn(x, y, OLL.deckArtHit)) {
                const bool prev = ptIn(x, y, OLL.deckSwapBtn) && (x < OLL.deckSwapBtn.x + OLL.deckSwapBtn.w / 2);
                cycleOnlineActiveDeck(prev ? -1 : 1);
                return true;
            }
            if (ptIn(x, y, OLL.queueBtn)) {
                onlineFocusBtn_ = 0;
                if (onlineRankedTab_) {
                    showNotice(tcgText("Fila Ranqueada estará disponível na Temporada 1."), 3.0f);
                } else if (onlineState_ == OnlineLobbyState::SearchingQueue) {
                    cancelOnlineLobbyWait(true);
                } else {
                    startCasualQueueSearch();
                }
                return true;
            }
            if (ptIn(x, y, OLL.friendRoomBtn)) {
                onlineFocusBtn_ = 1;
                if (onlineState_ == OnlineLobbyState::SearchingQueue) {
                    showNotice(tcgText("Cancele a fila atual antes de abrir uma Sala Privada."), 2.8f);
                } else {
                    onlinePinModalOpen_ = true;
                    onlineFocusBtn_ = 1;
                }
                return true;
            }
            if (onlineState_ == OnlineLobbyState::Idle &&
                ((onlineIncomingInvite_.active && (ptIn(x, y, OLL.peerAcceptBtn) || ptIn(x, y, OLL.peerCard))) ||
                 (!onlineIncomingInvite_.active && ptIn(x, y, OLL.peerChallengeBtn)))) {
                if (onlineIncomingInvite_.active) {
                    joinOnlinePrivateRoom(onlineIncomingInvite_.roomCode);
                } else if (!onlineDirectPeers_.empty()) {
                    onlinePinModalOpen_ = true;
                    onlineFocusBtn_ = 1;
                    createOnlinePrivateRoom(onlineDirectPeers_.front().xuid);
                }
                return true;
            }
            return true;
        }

        case TcgScreen::OpponentSelect: {
            OpponentSelectLayout OL{offloadHandToSecondScreen_};
            auto opps = buildFilteredOpponentIndices();
            clampOpponentSelection(opps);
            if (ptIn(x, y, OL.backBtn)) {
                screen_ = practiceReturnScreen_;
                return true;
            }
            for (int t = 0; t <= kAiTierCount; ++t) {
                if (ptIn(x, y, OL.tierTab(t))) {
                    opponentTierFilter_ = t;
                    opponentFocusIdx_ = 0;
                    opponentScrollRow_ = 0;
                    clampOpponentSelection(buildFilteredOpponentIndices());
                    return true;
                }
            }
            if ((ptIn(x, y, OL.inspCard) || ptIn(x, y, OL.zoomTag)) && !opps.empty()) {
                tryCycleOrOpenZoom();
                return true;
            }
            if (ptIn(x, y, OL.startBtn) && !opps.empty()) {
                startDuelAgainstOpponent(opps[static_cast<size_t>(opponentFocusIdx_)]);
                return true;
            }
            if (ptIn(x, y, OL.randomBtn) && !opps.empty()) {
                rngState_ = rngState_ * 1664525u + 1013904223u;
                const int pick = opps[rngState_ % opps.size()];
                startDuelAgainstOpponent(pick);
                return true;
            }
            for (int vr = 0; vr < OpponentSelectLayout::kVisRows; ++vr) {
                for (int vc = 0; vc < OpponentSelectLayout::kCols; ++vc) {
                    const int idx = (opponentScrollRow_ + vr) * OpponentSelectLayout::kCols + vc;
                    if (idx < 0 || idx >= static_cast<int>(opps.size())) continue;
                    if (ptIn(x, y, OL.cardRect(vc, vr))) {
                        const bool alreadyFocused = (opponentFocusIdx_ == idx);
                        opponentFocusIdx_ = idx;
                        clampOpponentSelection(opps);
                        if (alreadyFocused) {
                            startDuelAgainstOpponent(opps[static_cast<size_t>(idx)]);
                        }
                        return true;
                    }
                }
            }
            return true;
        }

        case TcgScreen::BoosterShop: {
            BoosterLayout BL{offloadHandToSecondScreen_};
            if (boosterPhase_ == BoosterPhase::Idle) {
                if (ptIn(x, y, BL.buyBtn) || ptIn(x, y, BL.packIdle)) { boosterFocusBtn_ = 0; buyAndOpenOneBooster(); return true; }
                if (ptIn(x, y, BL.backBtn)) { boosterFocusBtn_ = 1; screen_ = TcgScreen::MainMenu; return true; }
                for (int s = 0; s < kWeeklyShopSlotCount; ++s) {
                    if (ptIn(x, y, BL.weeklyBuyBtn(s))) {
                        boosterFocusBtn_ = 2 + s;
                        buyWeeklyCard(s);
                        return true;
                    }
                    if (ptIn(x, y, BL.weeklyCard(s)) || ptIn(x, y, BL.weeklyZoomTag(s))) {
                        boosterFocusBtn_ = 2 + s;
                        tryCycleOrOpenZoom();
                        return true;
                    }
                }
            } else if (isBoosterAnimating()) {
                fastForwardBoosterAnimations();
                return true;
            } else if (boosterPhase_ == BoosterPhase::CardReveal) {
                const int n = static_cast<int>(lastPack_.size());
                if (!boosterSummaryShown_) {
                    // Clicking top progress pips jumps straight to that card
                    for (int i = 0; i < n; ++i) {
                        if (ptIn(x, y, BoosterLayout::progressPipRect(i, n))) {
                            boosterRevealFocusIdx_ = i;
                            boosterDragging_ = false;
                            boosterDragDx_ = 0.0f;
                            boosterFlipSec_ = -1.0f;
                            boosterFlipMidDone_ = false;
                            return true;
                        }
                    }
                    // Clicking the hero card flips it (face-down) or starts a left/right drag swipe (face-up)
                    if (ptIn(x, y, BoosterLayout::heroCardRect()) && n > 0) {
                        const int f = std::clamp(boosterRevealFocusIdx_, 0, n - 1);
                        if (boosterFlipSec_ >= 0.0f) {
                            finishBoosterCardFlipNow();
                        } else if (!revealedCards_[static_cast<size_t>(f)]) {
                            startBoosterCardFlip();
                        } else {
                            boosterDragging_ = true;
                            boosterDragStartX_ = x;
                            boosterDragDx_ = 0.0f;
                        }
                        return true;
                    }
                    if (ptIn(x, y, BL.revealAllBtn)) { revealAllBoosterCards(); return true; }
                } else {
                    for (int i = 0; i < n; ++i) {
                        if (ptIn(x, y, BoosterLayout::summaryCardRect(i, n, offloadHandToSecondScreen_))) {
                            boosterRevealFocusIdx_ = i;
                            tryCycleOrOpenZoom();
                            return true;
                        }
                    }
                    if (boosterReturnToLoft_ || boosterReturnToTutorial_) {
                        const ui::Rect backLoftBtn{kW / 2 - 190, BL.backMenuBtn.y, 380, BL.backMenuBtn.h};
                        if (ptIn(x, y, backLoftBtn)) {
                            boosterPhase_ = BoosterPhase::Idle;
                            if (boosterReturnToLoft_) {
                                boosterReturnToLoft_ = false;
                                exitRequested_ = true;
                            } else {
                                boosterReturnToTutorial_ = false;
                                openTutorialSelectScreen();
                            }
                            return true;
                        }
                    } else {
                        if (ptIn(x, y, BL.buyAgainBtn)) { boosterFocusBtn_ = 0; buyAndOpenOneBooster(); return true; }
                        if (ptIn(x, y, BL.backMenuBtn)) { boosterFocusBtn_ = 1; boosterPhase_ = BoosterPhase::Idle; screen_ = TcgScreen::MainMenu; return true; }
                    }
                }
            }
            return true;
        }

        case TcgScreen::DeckBuilder: {
            AlbumLayout AL{offloadHandToSecondScreen_};
            if (ptIn(x, y, AL.backBtn)) {
                deckKwPinned_ = false;
                if (quickAlbumOnly_) exitRequested_ = true;
                else screen_ = TcgScreen::MainMenu;
                return true;
            }
            // Clickable + draggable scrollbars (generous 34px hit strip)
            const ui::Rect deckSbHit{1212, AL.gridArea.y, 34, AL.gridArea.h};
            if (ptIn(x, y, deckSbHit)) {
                activeScrollbarDrag_ = 1;
                const int maxDeck = TcgCatalog::shared().balance().maxDeckSize;
                const int totalRows = (maxDeck + AlbumLayout::kCols - 1) / AlbumLayout::kCols;
                const int maxScroll = std::max(0, totalRows - AlbumLayout::kVisRows);
                const float frac = std::clamp(static_cast<float>(y - AL.gridArea.y) / static_cast<float>(std::max(1, AL.gridArea.h)), 0.0f, 1.0f);
                deckScrollRow_ = std::clamp(static_cast<int>(std::lround(frac * maxScroll)), 0, maxScroll);
                if (!profile_.decks.empty()) {
                    const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                    const int cnt = static_cast<int>(profile_.decks[static_cast<size_t>(dIdx)].cards.size());
                    if (cnt > 0) {
                        const int minIdx = std::min(cnt - 1, deckScrollRow_ * AlbumLayout::kCols);
                        const int maxIdx = std::min(cnt - 1, (deckScrollRow_ + AlbumLayout::kVisRows) * AlbumLayout::kCols - 1);
                        deckFocusIdx_ = std::clamp(deckFocusIdx_, minIdx, std::max(minIdx, maxIdx));
                    }
                }
                return true;
            }
            const ui::Rect colSbHit{1846, AL.collectionArea.y, 34, AL.collectionArea.h};
            if (ptIn(x, y, colSbHit)) {
                activeScrollbarDrag_ = 2;
                auto entries = buildDeckCollectionEntries();
                const int totalRows = (static_cast<int>(entries.size()) + AlbumLayout::kColCols - 1) / AlbumLayout::kColCols;
                const int maxScroll = std::max(0, totalRows - AlbumLayout::kColVisRows);
                const float frac = std::clamp(static_cast<float>(y - AL.collectionArea.y) / static_cast<float>(std::max(1, AL.collectionArea.h)), 0.0f, 1.0f);
                deckColScrollRow_ = std::clamp(static_cast<int>(std::lround(frac * maxScroll)), 0, maxScroll);
                if (!entries.empty()) {
                    const int minIdx = deckColScrollRow_ * AlbumLayout::kColCols;
                    const int maxIdx = std::min(static_cast<int>(entries.size()) - 1,
                                                (deckColScrollRow_ + AlbumLayout::kColVisRows) * AlbumLayout::kColCols - 1);
                    deckColFocusIdx_ = std::clamp(deckColFocusIdx_, minIdx, std::max(minIdx, maxIdx));
                }
                return true;
            }
            for (int b = 0; b < 5; ++b) {
                if (ptIn(x, y, AL.deckActionRect(b))) {
                    deckKwPinned_ = false;
                    deckZone_ = DeckZone::DeckActions;
                    deckActionFocus_ = b;
                    const bool prevPtr = usingPointerInput_;
                    ui::NavInput n{}; n.accept = true;
                    handleInput(n);
                    usingPointerInput_ = prevPtr;
                    return true;
                }
            }
            for (int i = 0; i < kElementCount; ++i) {
                if (ptIn(x, y, AL.elemTabRect(i))) {
                    deckKwPinned_ = false;
                    deckElementMask_ ^= static_cast<uint8_t>(1u << i);
                    deckElementFilter_ = syncDeckElementFilterFromMask(deckElementMask_);
                    deckElemTabFocus_ = i;
                    deckColFocusIdx_ = 0; deckColScrollRow_ = 0;
                    deckZone_ = DeckZone::ElemTabs;
                    return true;
                }
            }
            for (int f = 0; f < 5; ++f) {
                if (ptIn(x, y, AL.colFilterRect(f))) {
                    deckKwPinned_ = false;
                    deckKindMask_ ^= static_cast<uint8_t>(1u << f);
                    deckKindFilter_ = syncDeckKindFilterFromMask(deckKindMask_);
                    deckFilterFocus_ = f;
                    deckColFocusIdx_ = 0; deckColScrollRow_ = 0;
                    deckZone_ = DeckZone::FilterBar;
                    return true;
                }
            }

            // Left Inspector clicks (check overlapping Keyword tab FIRST before Card Zoom!)
            deckKwHover_ = ptIn(x, y, AL.kwLinkRect);
            if (deckKwHover_) {
                deckKwPinned_ = !deckKwPinned_;
                deckZone_ = DeckZone::Inspector;
                deckInspFocus_ = 0;
                return true;
            }
            deckKwPinned_ = false;
            if (ptIn(x, y, AL.inspCardRect)) {
                tryCycleOrOpenZoom();
                return true;
            }
            for (int ib = 1; ib < 4; ++ib) {
                if (ptIn(x, y, AL.inspBtnRect(ib))) {
                    deckZone_ = DeckZone::Inspector;
                    deckInspFocus_ = ib;
                    const bool prevPtr = usingPointerInput_;
                    ui::NavInput n{}; n.accept = true;
                    handleInput(n);
                    usingPointerInput_ = prevPtr;
                    return true;
                }
            }

            // Center 5x3 Scrollable Deck Grid clicks (normal-format cards!)
            const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
            const auto& dcards = profile_.decks.empty() ? std::vector<TcgCardVariantKey>{} : profile_.decks[static_cast<size_t>(dIdx)].cards;
            const int dTotalRows = (TcgCatalog::shared().balance().maxDeckSize + AlbumLayout::kCols - 1) / AlbumLayout::kCols;
            deckScrollRow_ = std::clamp(deckScrollRow_, 0, std::max(0, dTotalRows - AlbumLayout::kVisRows));
            for (int r = 0; r <= AlbumLayout::kVisRows; ++r) {
                for (int c = 0; c < AlbumLayout::kCols; ++c) {
                    const int idx = (deckScrollRow_ + r) * AlbumLayout::kCols + c;
                    if (idx >= static_cast<int>(dcards.size())) continue;
                    if (y < AL.gridArea.y + AL.gridArea.h && ptIn(x, y, AL.cellRect(r, c))) {
                        const bool alreadyFoc = (deckZone_ == DeckZone::DeckGrid && deckFocusIdx_ == idx);
                        deckZone_ = DeckZone::DeckGrid;
                        deckFocusIdx_ = idx;
                        deckPopoverCard_ = dcards[static_cast<size_t>(idx)];
                        if (alreadyFoc) {
                            const bool prevPtr = usingPointerInput_;
                            ui::NavInput n{}; n.r1 = true; handleInput(n);
                            usingPointerInput_ = prevPtr;
                        }
                        return true;
                    }
                }
            }

            // Right Walnut Collection Tray 3x3 clicks (including 4th peek row)
            auto colEntries = buildDeckCollectionEntries();
            const int cTotalRows = (static_cast<int>(colEntries.size()) + AlbumLayout::kColCols - 1) / AlbumLayout::kColCols;
            deckColScrollRow_ = std::clamp(deckColScrollRow_, 0, std::max(0, cTotalRows - AlbumLayout::kColVisRows));
            for (int r = 0; r <= AlbumLayout::kColVisRows; ++r) {
                for (int c = 0; c < AlbumLayout::kColCols; ++c) {
                    const int idx = (deckColScrollRow_ + r) * AlbumLayout::kColCols + c;
                    if (idx >= static_cast<int>(colEntries.size())) continue;
                    if (y < AL.collectionArea.y + AL.collectionArea.h && ptIn(x, y, AL.colCellRect(r, c))) {
                        const bool alreadyFoc = (deckZone_ == DeckZone::CollectionGrid && deckColFocusIdx_ == idx);
                        deckZone_ = DeckZone::CollectionGrid;
                        deckColFocusIdx_ = idx;
                        const auto& sel = colEntries[static_cast<size_t>(idx)];
                        deckPopoverCard_ = {sel.cardId, sel.foil, sel.fullArt};
                        if (alreadyFoc) {
                            const bool prevPtr = usingPointerInput_;
                            ui::NavInput n{}; n.l1 = true; handleInput(n);
                            usingPointerInput_ = prevPtr;
                        }
                        return true;
                    }
                }
            }
            return true;
        }

        case TcgScreen::Album: {
            AlbumCatalogLayout ACL{offloadHandToSecondScreen_};
            if (ptIn(x, y, ACL.backBtn)) {
                if (albumDeckPickerMode_) openDeckBuilderScreen();
                else if (quickAlbumOnly_) exitRequested_ = true;
                else screen_ = TcgScreen::MainMenu;
                return true;
            }
            if (ptIn(x, y, ACL.filterTabRect(0))) {
                albumCatalogFilter_ = AlbumCatalogFilter::All;
                albumFocusIdx_ = 0; albumScrollRow_ = 0;
                return true;
            }
            if (ptIn(x, y, ACL.filterTabRect(1))) {
                albumCatalogFilter_ = AlbumCatalogFilter::Owned;
                albumFocusIdx_ = 0; albumScrollRow_ = 0;
                return true;
            }
            if (ptIn(x, y, ACL.filterTabRect(2))) {
                albumCatalogFilter_ = AlbumCatalogFilter::Missing;
                albumFocusIdx_ = 0; albumScrollRow_ = 0;
                return true;
            }
            if (ptIn(x, y, ACL.filterTabRect(3))) {
                albumCatalogFilter_ = AlbumCatalogFilter::Sellable;
                albumFocusIdx_ = 0; albumScrollRow_ = 0;
                return true;
            }
            for (int i = 0; i < 5; ++i) {
                if (ptIn(x, y, ACL.elemTabRect(i))) {
                    albumElementMask_ ^= static_cast<uint8_t>(1u << i);
                    albumElementFilter_ = syncDeckElementFilterFromMask(albumElementMask_);
                    albumElemFocus_ = i;
                    albumFocusIdx_ = 0; albumScrollRow_ = 0;
                    albumZone_ = AlbumZone::ElemTabs;
                    return true;
                }
            }
            for (int k = 0; k < 5; ++k) {
                if (ptIn(x, y, ACL.elemTabRect(5 + k))) {
                    albumKindMask_ ^= static_cast<uint8_t>(1u << k);
                    albumKindFilter_ = syncDeckKindFilterFromMask(albumKindMask_);
                    albumElemFocus_ = 5 + k;
                    albumFocusIdx_ = 0; albumScrollRow_ = 0;
                    albumZone_ = AlbumZone::ElemTabs;
                    return true;
                }
            }
            if (ptIn(x, y, ACL.elemTabRect(10))) {
                albumSortMode_ = (albumSortMode_ + 1) % 4;
                albumElemFocus_ = 10;
                albumFocusIdx_ = 0; albumScrollRow_ = 0;
                albumZone_ = AlbumZone::ElemTabs;
                return true;
            }

            auto entries = buildAlbumCatalogEntries();
            const int totalRows = (static_cast<int>(entries.size()) + AlbumCatalogLayout::kCols - 1) / AlbumCatalogLayout::kCols;
            const int maxScroll = std::max(0, totalRows - AlbumCatalogLayout::kVisRows);
            albumScrollRow_ = std::clamp(albumScrollRow_, 0, maxScroll);
            const ui::Rect albumSbHit{1234, ACL.gridArea.y, 34, ACL.gridArea.h};
            if (ptIn(x, y, albumSbHit)) {
                activeScrollbarDrag_ = 3;
                const float frac = std::clamp(static_cast<float>(y - ACL.gridArea.y) / static_cast<float>(std::max(1, ACL.gridArea.h)), 0.0f, 1.0f);
                albumScrollRow_ = std::clamp(static_cast<int>(std::lround(frac * maxScroll)), 0, maxScroll);
                return true;
            }
            for (int r = 0; r < AlbumCatalogLayout::kVisRows; ++r) {
                for (int c = 0; c < AlbumCatalogLayout::kCols; ++c) {
                    const int idx = (albumScrollRow_ + r) * AlbumCatalogLayout::kCols + c;
                    if (idx >= static_cast<int>(entries.size())) continue;
                    if (ptIn(x, y, ACL.cellRect(r, c))) {
                        albumKwPinned_ = false;
                        const bool wasFocused = (albumCardSelected_ && albumZone_ == AlbumZone::CardGrid && albumFocusIdx_ == idx);
                        albumCardSelected_ = true;
                        albumZone_ = AlbumZone::CardGrid;
                        albumFocusIdx_ = idx;
                        if (albumDeckPickerMode_) {
                            const bool prevPtr = usingPointerInput_;
                            ui::NavInput n{}; n.r1 = true; handleInput(n);
                            usingPointerInput_ = prevPtr;
                        } else if (wasFocused) {
                            tryCycleOrOpenZoom();
                        }
                        return true;
                    }
                }
            }

            if (albumCardSelected_ && !entries.empty()) {
                albumKwHover_ = ptIn(x, y, ACL.kwLinkRect);
                if (ptIn(x, y, ACL.inspBtnRect(0))) {
                    albumKwPinned_ = !albumKwPinned_;
                    albumZone_ = AlbumZone::Inspector;
                    albumInspFocus_ = 0;
                    return true;
                }
                albumKwPinned_ = false;
                if (ptIn(x, y, ACL.inspCardRect) || ptIn(x, y, ACL.inspBtnRect(1))) {
                    tryCycleOrOpenZoom();
                    return true;
                }
                if (ptIn(x, y, ACL.inspBtnRect(2))) {
                    const auto& sel = entries[static_cast<size_t>(std::clamp(albumFocusIdx_, 0, static_cast<int>(entries.size()) - 1))];
                    bool canAnySell = false;
                    std::vector<TcgCardVariantKey> sOrd;
                    if (sel.fullArtSlot) sOrd.push_back({sel.cardId, false, true});
                    else {
                        sOrd.push_back({sel.cardId, false, false});
                        sOrd.push_back({sel.cardId, true, false});
                    }
                    for (const auto& vk : sOrd) {
                        int av = 0;
                        if (cat.canSellVariant(profile_, vk, av) && av > 0) { canAnySell = true; break; }
                    }
                    albumZone_ = AlbumZone::Inspector;
                    albumInspFocus_ = 2;
                    if (canAnySell) {
                        albumSellPointerHeld_ = true;
                        albumSellHoldSec_ = 0.0f;
                    } else {
                        showNotice(tcgText("Esta carta está em um deck ou sem cópias extras."), 2.4f);
                    }
                    return true;
                }
            }
            // Clicking empty binder / folio background deselects the card to reveal Collection Statistics!
            if (!albumDeckPickerMode_) {
                albumCardSelected_ = false;
                albumKwPinned_ = false;
                albumSellPointerHeld_ = false;
                albumSellHoldSec_ = 0.0f;
            }
            return true;
        }

        case TcgScreen::DuelArena: {
            if (!engine_.isActive()) return true;
            const int myIdx = duelMyPlayerIdx();
            const int oppIdx = 1 - myIdx;
            if (engine_.isGameOver()) {
                checkAndAwardDuelResult();
                if (ptIn(x, y, resultButton(0))) {
                    if (engine_.isLocalVersus()) {
                        if (onRoomRematch) onRoomRematch();
                        else startLocalVersusDuel(static_cast<uint32_t>(rngState_ + 17u));
                    } else if (engine_.isPvpDuel()) requestOnlineRematch();
                    else if (hasPendingTutorialBooster()) openPendingTutorialBooster();
                    else if (tutorialLesson_ >= 0) startTutorialLesson(tutorialLesson_);
                    else if (isPracticeMatch_) startDuelAgainstOpponent(selectedOpponentIdx_);
                    else startDuelNow(selectedAiTier_);
                    return true;
                }
                if (ptIn(x, y, resultButton(1))) {
                    if (engine_.isLocalVersus()) {
                        if (onRoomLeave) onRoomLeave();
                        screen_ = TcgScreen::MainMenu;
                    } else if (engine_.isPvpDuel()) openOnlineLobbyScreen();
                    else if (hasPendingTutorialBooster()) openPendingTutorialBooster();
                    else if (tutorialLesson_ >= 0) { tutorialLesson_ = -1; openTutorialSelectScreen(); }
                    else screen_ = TcgScreen::MainMenu;
                    return true;
                }
                return true;
            }
            if (!duelPaused_ && engine_.isPvpDuel() && !engine_.isLocalVersus() && ptIn(x, y, onlineTrapModePillRect())) {
                toggleOnlineMuteTraps();
                return true;
            }
            if (duelPaused_) {
                for (int i = 0; i < 4; ++i) {
                    if (ptIn(x, y, {kW / 2 - 210, 396 + i * 70, 420, 56})) {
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
                if (tp.trapOwner != myIdx) return true;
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
            if (engine_.activePlayer() != myIdx) return true;

            if (duelMode_ == DuelInputMode::MulliganChoice) {
                const ui::Rect swapBtn{kW / 2 - 330, 560, 310, 64};
                const ui::Rect keepBtn{kW / 2 + 20, 560, 310, 64};
                if (ptIn(x, y, swapBtn)) { mulliganChoiceIdx_ = 0; ui::NavInput n{}; n.accept = true; handleInput(n); return true; }
                if (ptIn(x, y, keepBtn)) { mulliganChoiceIdx_ = 1; ui::NavInput n{}; n.accept = true; handleInput(n); return true; }
                return true;
            }
            if (duelMode_ == DuelInputMode::EnergyChoice) {
                const ui::Rect attBtn{kW / 2 - 330, 560, 310, 64};
                const ui::Rect resBtn{kW / 2 + 20, 560, 310, 64};
                if (ptIn(x, y, attBtn)) { energyChoiceIdx_ = 0; ui::NavInput n{}; n.accept = true; handleInput(n); return true; }
                if (ptIn(x, y, resBtn)) { energyChoiceIdx_ = 1; ui::NavInput n{}; n.accept = true; handleInput(n); return true; }
                duelMode_ = DuelInputMode::BrowseHand;
                pendingHandCardIdx_ = -1;
                return true;
            }

            DuelLayout L{offloadHandToSecondScreen_};
            if (kExpandedArena && ptIn(x, y, {1660, 1035, 232, 42})) {
                tryCycleOrOpenZoom();
                return true;
            }
            if (kExpandedArena &&
                (duelMode_ == DuelInputMode::BrowseBoard ||
                 duelMode_ == DuelInputMode::SelectFriendlySlot ||
                 duelMode_ == DuelInputMode::SelectEnemySlot) &&
                engine_.stage() != TurnStage::Combat &&
                ptIn(x, y, {360, 920, 1200, 160})) {
                duelMode_ = DuelInputMode::BrowseHand;
                pendingHandCardIdx_ = -1;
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
            if (duelMode_ == DuelInputMode::BrowseBoard && engine_.canActivateCreatureAbility(myIdx, duelBoardSlot_) &&
                ptIn(x, y, duelAbilityBtnRect(L))) {
                performDuelMove(DuelMove::Ability, duelBoardSlot_);
                clampDuelSelection();
                consumeEngineVisualEvents();
                return true;
            }
            // Interactive Free-Energy Relink Picker modal clicks (Valquíria Solar / Cavaleiro Templário!)
            if (duelMode_ == DuelInputMode::SelectFreeEnergyAttach) {
                const auto& hum = engine_.player(myIdx);
                const int cnt = std::min<int>(static_cast<int>(hum.freeEnergies.size()), 10);
                const ui::Rect box{kW / 2 - 420, 260, 840, 440};
                const int medSpacing = 74;
                const int totalMedW = cnt * medSpacing;
                const int medStartX = box.x + (box.w - totalMedW) / 2 + medSpacing / 2;
                const int medY = box.y + 215;
                auto countBits = [](uint32_t m) {
                    int n = 0;
                    for (int i = 0; i < 10; ++i) if (m & (1u << i)) ++n;
                    return n;
                };
                for (int i = 0; i < cnt; ++i) {
                    const ui::Rect mr{medStartX + i * medSpacing - 32, medY - 32, 64, 64};
                    if (ptIn(x, y, mr)) {
                        freeEnergyPickerFocus_ = i;
                        const uint32_t bit = 1u << i;
                        if (freeEnergyAttachMask_ & bit) {
                            freeEnergyAttachMask_ &= ~bit;
                        } else if (countBits(freeEnergyAttachMask_) < freeEnergyAttachMax_) {
                            freeEnergyAttachMask_ |= bit;
                        } else {
                            showNotice(tcgText("Limite máximo de Energias para religar atingido."), 1.8f);
                        }
                        return true;
                    }
                }
                const ui::Rect confirmBtn{box.x + box.w / 2 - 236, box.y + box.h - 82, 224, 52};
                const ui::Rect cancelBtn{box.x + box.w / 2 + 12, box.y + box.h - 82, 224, 52};
                if (ptIn(x, y, confirmBtn)) {
                    const int maskArg = static_cast<int>(freeEnergyAttachMask_);
                    performDuelMove(DuelMove::Summon, pendingHandCardIdx_, -1, maskArg);
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                    freeEnergyAttachMask_ = 0;
                    clampDuelSelection();
                    consumeEngineVisualEvents();
                    checkAndAwardDuelResult();
                    return true;
                }
                if (ptIn(x, y, cancelBtn) || !ptIn(x, y, box)) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                    freeEnergyAttachMask_ = 0;
                }
                return true;
            }
            // Graveyard Revive Picker modal clicks (Lich Necromante ETB!)
            if (duelMode_ == DuelInputMode::SelectGraveyardCard) {
                const int cnt = std::min<int>(static_cast<int>(pendingGraveyardChoices_.size()), 5);
                const int cardW = 190, cardH = 266, gap = 22;
                const int totW = cnt * cardW + std::max(0, cnt - 1) * gap;
                const int boxW = std::max(640, totW + 84);
                const ui::Rect box{(kW - boxW) / 2, 270, boxW, 470};
                const int sx = box.x + (box.w - totW) / 2;
                const int cy = box.y + 92;
                const ui::Rect cancelBtn{box.x + (box.w - 220) / 2, box.y + box.h - 68, 220, 46};
                for (int i = 0; i < cnt; ++i) {
                    if (ptIn(x, y, {sx + i * (cardW + gap), cy, cardW, cardH})) {
                        const int gi = pendingGraveyardChoices_[static_cast<size_t>(i)];
                        performDuelMove(DuelMove::Summon, pendingHandCardIdx_, -1, gi);
                        duelMode_ = DuelInputMode::BrowseHand;
                        pendingHandCardIdx_ = -1;
                        pendingGraveyardChoices_.clear();
                        clampDuelSelection();
                        consumeEngineVisualEvents();
                        checkAndAwardDuelResult();
                        return true;
                    }
                }
                if (ptIn(x, y, cancelBtn) || !ptIn(x, y, box)) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    pendingHandCardIdx_ = -1;
                    pendingGraveyardChoices_.clear();
                }
                return true;
            }
            if (!kExpandedArena || duelMode_ == DuelInputMode::BrowseHand) {
                // Click hand cards: start single-click / drag-and-drop immediately (zero double-click needed!)
                const int hc = static_cast<int>(engine_.player(myIdx).hand.size());
                const bool tucked = (duelMode_ != DuelInputMode::BrowseHand);
                const int topHandIdx = (duelHoverKind_ == DuelHoverKind::HandCard && duelHoverSlot_ >= 0 && duelHoverSlot_ < hc)
                                           ? duelHoverSlot_
                                           : ((duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ >= 0 && duelHandIdx_ < hc)
                                                  ? duelHandIdx_
                                                  : -1);
                int hitHand = -1;
                if (topHandIdx >= 0 && ptIn(x, y, duelHandCardRect(L, hc, topHandIdx, !tucked, tucked))) {
                    hitHand = topHandIdx;
                } else {
                    for (int i = hc - 1; i >= 0; --i) {
                        if (i == topHandIdx) continue;
                        if (ptIn(x, y, duelHandCardRect(L, hc, i, false, tucked))) { hitHand = i; break; }
                    }
                }
                if (hitHand >= 0) {
                    duelMode_ = DuelInputMode::BrowseHand;
                    setDuelPhase(DuelPhase::Main, false);
                    pendingHandCardIdx_ = -1;
                    duelHandIdx_ = hitHand;
                    std::string why;
                    if (engine_.canPlayCardFromHand(myIdx, hitHand, &why)) {
                        dragPressHandIdx_ = hitHand;
                        draggingHandCard_ = false;
                        dragStartX_ = dragCurX_ = x;
                        dragStartY_ = dragCurY_ = y;
                        dragHoverFriendlySlot_ = -1;
                    } else if (!why.empty()) {
                        showNotice(why, 2.4f);
                    }
                    return true;
                }
            }
            // Click own face-down trap -> open Zoom Inspect!
            for (int t = 0; t < 3; ++t) {
                if (engine_.player(myIdx).traps[static_cast<size_t>(t)].has_value() && ptIn(x, y, L.plyTraps[static_cast<size_t>(t)])) {
                    tryInspectCardAtPoint(x, y);
                    return true;
                }
            }
            // Click opponent PV box OR direct-attack / OnEnterDamageEnemy targeting arrow!
            {
                const TcgCardDef* pendingDef = (duelMode_ == DuelInputMode::SelectEnemySlot && pendingHandCardIdx_ >= 0 &&
                                                pendingHandCardIdx_ < static_cast<int>(engine_.player(myIdx).hand.size()))
                                                   ? TcgCatalog::shared().findCard(engine_.player(myIdx).hand[static_cast<size_t>(pendingHandCardIdx_)].cardId)
                                                   : nullptr;
                const bool allowPv = (duelMode_ == DuelInputMode::SelectAttackTarget && engine_.canAttackDirect(myIdx, duelBoardSlot_)) ||
                                     (pendingDef && pendingDef->effectId == TcgEffectId::OnEnterDamageEnemy);
                if (allowPv) {
                    float sx = static_cast<float>(kW / 2), sy = static_cast<float>(kH - 120);
                    if (duelMode_ == DuelInputMode::SelectAttackTarget && duelBoardSlot_ >= 0 && duelBoardSlot_ < 4) {
                        const ui::Rect sr = L.plyCreatures[static_cast<size_t>(duelBoardSlot_)];
                        sx = static_cast<float>(sr.x + sr.w / 2);
                        sy = static_cast<float>(sr.y + 18);
                    } else if (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(engine_.player(myIdx).hand.size())) {
                        const ui::Rect hr = duelHandCardRect(L, static_cast<int>(engine_.player(myIdx).hand.size()), pendingHandCardIdx_, false, true);
                        sx = static_cast<float>(hr.x + hr.w / 2);
                        sy = static_cast<float>(hr.y + 18);
                    }
                    const float htx = static_cast<float>(L.oppPvBox.x + L.oppPvBox.w / 2);
                    const float hty = static_cast<float>(L.oppPvBox.y + L.oppPvBox.h / 2);
                    if (ptIn(x, y, L.oppPvBox) || pointNearDuelArrow(x, y, sx, sy, htx, hty)) {
                        duelTargetSlot_ = -1;
                        const bool prevPtr = usingPointerInput_;
                        ui::NavInput n{}; n.accept = true; handleInput(n);
                        usingPointerInput_ = prevPtr;
                        return true;
                    }
                } else if (duelMode_ == DuelInputMode::SelectAttackTarget && ptIn(x, y, L.oppPvBox)) {
                    showNotice(engine_.hasEnemyGuardCreature(myIdx)
                                   ? tcgText("Um Guardião inimigo bloqueia ataques diretos!")
                                   : tcgText("Derrote as criaturas inimigas antes de atacar os PV diretamente!"),
                               2.6f);
                    return true;
                }
            }
            // Click opponent creatures OR their targeting arrows
            for (int s = 0; s < 4; ++s) {
                const ui::Rect tr = L.oppCreatures[static_cast<size_t>(s)];
                bool hitTarget = ptIn(x, y, tr);
                if (!hitTarget && (duelMode_ == DuelInputMode::SelectEnemySlot || duelMode_ == DuelInputMode::SelectAttackTarget) &&
                    engine_.player(oppIdx).creatures[static_cast<size_t>(s)].has_value()) {
                    float sx = static_cast<float>(kW / 2), sy = static_cast<float>(kH - 120);
                    if (duelMode_ == DuelInputMode::SelectAttackTarget && duelBoardSlot_ >= 0 && duelBoardSlot_ < 4) {
                        const ui::Rect sr = L.plyCreatures[static_cast<size_t>(duelBoardSlot_)];
                        sx = static_cast<float>(sr.x + sr.w / 2);
                        sy = static_cast<float>(sr.y + 18);
                    } else if (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(engine_.player(myIdx).hand.size())) {
                        const ui::Rect hr = duelHandCardRect(L, static_cast<int>(engine_.player(myIdx).hand.size()), pendingHandCardIdx_, false, true);
                        sx = static_cast<float>(hr.x + hr.w / 2);
                        sy = static_cast<float>(hr.y + 18);
                    }
                    hitTarget = pointNearDuelArrow(x, y, sx, sy, static_cast<float>(tr.x + tr.w / 2), static_cast<float>(tr.y + tr.h / 2));
                }
                if (hitTarget) {
                    if (duelMode_ == DuelInputMode::SelectAttackTarget &&
                        !engine_.canAttackTarget(myIdx, duelBoardSlot_, s)) {
                        showNotice(engine_.hasEnemyGuardCreature(myIdx)
                                       ? tcgText("Você deve atacar o Guardião inimigo primeiro!")
                                       : tcgText("Alvo inválido para ataque."),
                                   2.6f);
                        return true;
                    }
                    if (duelMode_ == DuelInputMode::SelectEnemySlot || duelMode_ == DuelInputMode::SelectAttackTarget) {
                        duelTargetSlot_ = s;
                        const bool prevPtr = usingPointerInput_;
                        ui::NavInput n{}; n.accept = true; handleInput(n);
                        usingPointerInput_ = prevPtr;
                        return true;
                    }
                }
            }
            // Click player creatures (or friendly-spell targeting arrows!)
            for (int s = 0; s < 4; ++s) {
                const ui::Rect tr = L.plyCreatures[static_cast<size_t>(s)];
                bool hitFriendly = ptIn(x, y, tr);
                if (!hitFriendly && duelMode_ == DuelInputMode::SelectFriendlySlot &&
                    engine_.player(myIdx).creatures[static_cast<size_t>(s)].has_value() &&
                    pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(engine_.player(myIdx).hand.size())) {
                    const ui::Rect hr = duelHandCardRect(L, static_cast<int>(engine_.player(myIdx).hand.size()), pendingHandCardIdx_, false, true);
                    hitFriendly = pointNearDuelArrow(x, y, static_cast<float>(hr.x + hr.w / 2), static_cast<float>(hr.y + 18),
                                                     static_cast<float>(tr.x + tr.w / 2), static_cast<float>(tr.y + tr.h / 2));
                }
                if (hitFriendly) {
                    if (duelMode_ == DuelInputMode::SelectFriendlySlot) {
                        duelTargetSlot_ = s;
                        const bool prevPtr = usingPointerInput_;
                        ui::NavInput n{}; n.accept = true; handleInput(n);
                        usingPointerInput_ = prevPtr;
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
                    if (engine_.canCreatureAttack(myIdx, duelBoardSlot_, &why)) {
                        // Immediately arm BOTH instant arrow-targeting AND drag-to-attack!
                        dragAttackerSlot_ = s;
                        draggingAttacker_ = false;
                        dragStartX_ = dragCurX_ = x;
                        dragStartY_ = dragCurY_ = y;
                        if (kExpandedArena && engine_.stage() == TurnStage::Main) {
                            advanceHumanPhase();
                            if (engine_.stage() != TurnStage::Combat) {
                                duelMode_ = DuelInputMode::BrowseHand;
                                dragAttackerSlot_ = -1;
                                return true;
                            }
                        }
                        duelMode_ = DuelInputMode::SelectAttackTarget;
                        const auto& opp = engine_.player(oppIdx);
                        if (engine_.canAttackDirect(myIdx, duelBoardSlot_) && !engine_.hasAnyEnemyCreature(myIdx)) {
                            duelTargetSlot_ = -1;
                        } else {
                            duelTargetSlot_ = -1;
                            for (int os = 0; os < 4; ++os) {
                                if (engine_.canAttackTarget(myIdx, duelBoardSlot_, os)) { duelTargetSlot_ = os; break; }
                            }
                            if (duelTargetSlot_ < 0 && engine_.canAttackDirect(myIdx, duelBoardSlot_)) {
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
            // Clicking empty board cancels active spell/equip/energy targeting / hidden-hand state cleanly and clears hover
            if (duelMode_ == DuelInputMode::SelectFriendlySlot || duelMode_ == DuelInputMode::SelectEnemySlot) {
                duelMode_ = DuelInputMode::BrowseHand;
                pendingHandCardIdx_ = -1;
            } else if (kExpandedArena && duelMode_ == DuelInputMode::BrowseBoard && engine_.stage() != TurnStage::Combat) {
                duelMode_ = DuelInputMode::BrowseHand;
                setDuelPhase(DuelPhase::Main, false);
            }
            duelHoverKind_ = DuelHoverKind::None;
            duelHoverSlot_ = -1;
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
    const int myIdx = duelMyPlayerIdx();
    const int oppIdx = 1 - myIdx;
    const auto& hum = engine_.player(myIdx);
    const auto& opp = engine_.player(oppIdx);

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
        outAtk = engine_.effectiveAtk(oppIdx, duelHoverSlot_);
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
        outAtk = engine_.effectiveAtk(myIdx, duelHoverSlot_);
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
        duelMode_ == DuelInputMode::BrowseEnemyBoard ||
        (duelMode_ == DuelInputMode::SelectAttackTarget && duelTargetSlot_ >= 0)) {
        if (duelTargetSlot_ >= 0 && duelTargetSlot_ < 4 && opp.creatures[static_cast<size_t>(duelTargetSlot_)].has_value()) {
            const auto& cr = *opp.creatures[static_cast<size_t>(duelTargetSlot_)];
            outDef = cat.findCard(cr.card.cardId);
            outFoil = cr.card.foil;
            outFullArt = cr.card.fullArt;
            outAtk = engine_.effectiveAtk(oppIdx, duelTargetSlot_);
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
            outAtk = engine_.effectiveAtk(myIdx, s);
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
    if (hasExplicitZoomCard_ && !explicitZoomCard_.cardId.empty()) {
        outDef = cat.findCard(explicitZoomCard_.cardId);
        if (outDef) {
            outFoil = explicitZoomCard_.foil;
            outFullArt = explicitZoomCard_.fullArt;
            outAtk = explicitZoomAtk_;
            outHp = explicitZoomHp_;
            outMaxHp = explicitZoomMaxHp_;
            return true;
        }
    }

    switch (screen_) {
        case TcgScreen::BoosterShop: {
            if (boosterPhase_ == BoosterPhase::Idle) {
                if (boosterFocusBtn_ < 2 || boosterFocusBtn_ >= 2 + kWeeklyShopSlotCount) return false;
                const auto shop = currentWeeklyShop();
                const auto& item = shop.items[static_cast<size_t>(boosterFocusBtn_ - 2)];
                outDef = cat.findCard(item.cardId);
                outFoil = false;
                outFullArt = false;
                return outDef != nullptr;
            }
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
            TcgCardVariantKey key{};
            if (!resolveDeckInspectorCard(key)) return false;
            outDef = cat.findCard(key.cardId);
            outFoil = key.foil;
            outFullArt = key.fullArt;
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
            if (sel.fullArtSlot) {
                if (sel.ownedFullArt > 0 && outDef->hasFullArt && !outDef->isBasicEnergy()) vars.push_back({false, true});
            } else {
                if (sel.ownedNormal > 0) vars.push_back({false, false});
                if (sel.ownedFoil > 0) vars.push_back({true, false});
            }
            if (vars.empty()) vars.push_back({false, sel.fullArtSlot});

            const int vi = std::clamp(zoomVariantIdx_, 0, static_cast<int>(vars.size()) - 1);
            outFoil = vars[static_cast<size_t>(vi)].first;
            outFullArt = vars[static_cast<size_t>(vi)].second;
            if (outAlbumVariants) *outAlbumVariants = std::move(vars);
            return true;
        }

        case TcgScreen::DuelArena: {
            if (!engine_.isActive() || duelPaused_ || engine_.isGameOver()) return false;
            if (engine_.hasPendingTrapPrompt() && engine_.pendingTrapPrompt().trapOwner == duelMyPlayerIdx()) {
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

        case TcgScreen::OpponentSelect: {
            auto opps = buildFilteredOpponentIndices();
            if (opps.empty()) return false;
            const int f = std::clamp(opponentFocusIdx_, 0, static_cast<int>(opps.size()) - 1);
            const auto& opp = TcgCatalog::aiOpponent(opps[static_cast<size_t>(f)]);
            outDef = cat.findCard(opp.iconCardId);
            if (!outDef) return false;
            outFullArt = opp.iconFullArt && !outDef->isBasicEnergy() && outDef->hasFullArt;
            outFoil = !outFullArt && opp.tier >= TcgAiTier::Knight;
            return true;
        }

        case TcgScreen::MainMenu:
        default:
            return false;
    }
}

bool TcgUi::tryCycleOrOpenZoom() {
    if (dualScreen_ && (screen_ == TcgScreen::Album || screen_ == TcgScreen::DeckBuilder)) return false;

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
    if (screen_ == TcgScreen::Album || screen_ == TcgScreen::DeckBuilder) {
        zoomMode_ = CardZoomMode::Off;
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
        hasExplicitZoomCard_ = false;
        return;
    }
    if (screen_ == TcgScreen::Album || screen_ == TcgScreen::DeckBuilder) {
        if (nav.r3) {
            zoomMode_ = CardZoomMode::Off;
            if (screen_ == TcgScreen::Album) openDeckBuilderScreen();
            else openAlbumScreen();
        } else if (nav.accept) {
            zoomMode_ = CardZoomMode::Off;
        }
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

    if (screen_ == TcgScreen::BoosterShop && boosterPhase_ == BoosterPhase::Idle &&
        boosterFocusBtn_ >= 2 && boosterFocusBtn_ < 2 + kWeeklyShopSlotCount) {
        if (nav.left || nav.right) {
            const int cur = boosterFocusBtn_ - 2;
            boosterFocusBtn_ = 2 + ((cur + (nav.right ? 1 : (kWeeklyShopSlotCount - 1))) % kWeeklyShopSlotCount);
        }
        return;
    }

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

    if (screen_ == TcgScreen::OpponentSelect) {
        auto opps = buildFilteredOpponentIndices();
        if (!opps.empty()) {
            const int n = static_cast<int>(opps.size());
            if (nav.left)  opponentFocusIdx_ = (opponentFocusIdx_ + n - 1) % n;
            if (nav.right) opponentFocusIdx_ = (opponentFocusIdx_ + 1) % n;
            if (nav.up)    opponentFocusIdx_ = std::max(0, opponentFocusIdx_ - OpponentSelectLayout::kCols);
            if (nav.down)  opponentFocusIdx_ = std::min(n - 1, opponentFocusIdx_ + OpponentSelectLayout::kCols);
            clampOpponentSelection(opps);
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

    if (dualScreen_) {
        zoomMode_ = CardZoomMode::Off;
        hasExplicitZoomCard_ = false;
        return true;
    }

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

        if (screen_ == TcgScreen::Album || screen_ == TcgScreen::DeckBuilder) {
            if (!ptIn(x, y, cardR)) { zoomMode_ = CardZoomMode::Off; hasExplicitZoomCard_ = false; }
            return true;
        }
        if (kExpandedArena && screen_ == TcgScreen::DuelArena) {
            if (!ptIn(x, y, cardR)) { zoomMode_ = CardZoomMode::Off; hasExplicitZoomCard_ = false; }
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
            hasExplicitZoomCard_ = false;
            return true;
        }
        // Clicking dimmed backdrop outside card closes zoom
        zoomMode_ = CardZoomMode::Off;
        hasExplicitZoomCard_ = false;
        return true;
    }

    // In FullScreenArt mode, any click closes zoom cleanly
    zoomMode_ = CardZoomMode::Off;
    hasExplicitZoomCard_ = false;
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
    const bool screenPaintsFullBg =
        (screen_ == TcgScreen::DuelArena && kExpandedArena) ||
        screen_ == TcgScreen::DeckBuilder ||
        screen_ == TcgScreen::Album ||
        screen_ == TcgScreen::AiTierSelect;
    if (!screenPaintsFullBg) {
        canvas.gradientV({0, 0, canvas.width(), canvas.height()}, kBgTop, kBgBot);
    }

    switch (screen_) {
        case TcgScreen::MainMenu:
            if (supportOnly_) {
                const int cw = canvas.width();
                const int ch = canvas.height();
                drawLobbyArt(canvas, 17, {0, 0, cw, ch});
                renderSupportOverlays(canvas, fonts);
            } else {
                renderMainMenu(canvas, fonts, nowSeconds);
            }
            break;
        case TcgScreen::AiTierSelect:
            renderAiTierSelect(canvas, fonts, nowSeconds);
            break;
        case TcgScreen::OpponentSelect:
            renderOpponentSelect(canvas, fonts, nowSeconds);
            break;
        case TcgScreen::OnlineLobby:
            renderOnlineLobby(canvas, fonts, nowSeconds);
            break;
        case TcgScreen::LocalRoomLobby:
            renderLocalRoomLobby(canvas, fonts, nowSeconds);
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
        case TcgScreen::TutorialSelect:
            renderTutorialSelect(canvas, fonts, nowSeconds);
            break;
    }

    if (zoomMode_ != CardZoomMode::Off && !dualScreen_) {
        renderCardZoomOverlay(canvas, fonts, nowSeconds);
    }

    if (onlineState_ == OnlineLobbyState::SearchingQueue &&
        screen_ != TcgScreen::OnlineLobby && screen_ != TcgScreen::DuelArena) {
        renderOnlineBackgroundQueuePill(canvas, fonts, nowSeconds);
    }
    if (onlineState_ == OnlineLobbyState::ReadyCheck && screen_ != TcgScreen::DuelArena) {
        renderOnlineReadyCheckModal(canvas, fonts, nowSeconds);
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

void TcgUi::renderMainMenu(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    using ui::Str;
    const LobbyLayout layout{duelExpansion_, offloadHandToSecondScreen_};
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
        online::drawOnlinePlaqueButton(canvas, fonts, {x, 327, std::max(240, fonts.bold.measure(shop, 18) + 64), 54},
                                       online::OnlineArtId::PlaqueHeroIdle, shop, menuCarouselFocused_, kGold, false, 18, nowSec, true);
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

    constexpr Str titles[] = {Str::TcgAI, Str::TcgLocal, Str::TcgOnline, Str::TcgBoosters, Str::TcgBuilder, Str::TcgAlbum};
    for (int i = 0; i < 6; ++i) {
        const auto r = layout.actionCardRect(i);
        const bool focus = !menuCarouselFocused_ && menuFocusIdx_ == i;
        drawLobbyArt(canvas, i, r);
        if (i != 4)
            canvas.gradientV({r.x, r.y + r.h / 2, r.w, r.h - r.h / 2}, ui::rgba(8, 12, 17, 0), ui::rgba(8, 12, 17, 215));
        canvas.strokeRect(r, focus ? kEmerald : kBorderMuted, focus ? 3 : 1, 14);
        const int titleY = r.y + r.h - (i == 0 || i == 1 || i == 2 ? 100 : 64);
        fonts.bold.drawTruncated(canvas, ui::tr(titles[i]), r.x + 22, titleY, focus ? 40 : 32, r.w - 44, kTextPrimary);
        if (i == 0) {
            fonts.semibold.draw(canvas, tcgText("4 Níveis  •  12 Duelistas"), r.x + 23, r.y + r.h - 44, 20, kGold);
        }
        if (i == 1)
            fonts.semibold.draw(canvas, tcgText("2P Loft · Sem Gold"), r.x + 23, r.y + r.h - 44, 20, ui::rgba(56, 189, 248));
        if (i == 2)
            fonts.semibold.draw(canvas, tcgText("Casual Ativo"), r.x + 23, r.y + r.h - 44, 20, kEmerald);
    }
    online::drawOnlinePlaqueButton(canvas, fonts, layout.actionCardRect(7),
                                   online::OnlineArtId::PlaqueTabIdle, tcgText("Tutorial"),
                                   !menuCarouselFocused_ && menuFocusIdx_ == 7, kGold, false, 16, nowSec);
    online::drawOnlinePlaqueButton(canvas, fonts, layout.actionCardRect(6),
                                   online::OnlineArtId::PlaqueModalCancel, tcgText("Voltar ao Loft"),
                                   !menuCarouselFocused_ && menuFocusIdx_ == 6, kDanger, false, 16, nowSec);

    renderSupportOverlays(canvas, fonts);
    if (unavailableModalKind_ != 0) {
        renderUnavailableModal(canvas, fonts);
    }
}

void TcgUi::renderLocalRoomLobby(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    (void)nowSec;
    canvas.gradientV({0, 0, kW, kH}, ui::rgba(11, 16, 28), ui::rgba(6, 9, 17));
    const ui::Rect panel{kW / 2 - 520, 150, 1040, 760};
    canvas.fillRect({panel.x + 8, panel.y + 12, panel.w, panel.h}, ui::rgba(0, 0, 0, 145), 24);
    canvas.fillRect(panel, kPanel, 24);
    canvas.strokeRect(panel, kGold, 2, 24);

    const char* title = tcgText("DUELO LOCAL · SALA DO LOFT");
    fonts.bold.draw(canvas, title, panel.x + (panel.w - fonts.bold.measure(title, 34)) / 2, panel.y + 38, 34, kGold);
    const std::string sub = std::string(tcgText("2 jogadores reais com seus próprios decks  •  0 Gold  •  Espectadores: ")) +
                            std::to_string(localRoomInfo_.spectatorCount);
    fonts.regular.draw(canvas, sub, panel.x + (panel.w - fonts.regular.measure(sub, 18)) / 2, panel.y + 88, 18, kTextSec);

    for (int s = 0; s < 2; ++s) {
        const ui::Rect card{panel.x + 60 + s * 480, panel.y + 150, 440, 290};
        const bool occ = localRoomInfo_.seatOccupied[static_cast<size_t>(s)];
        const bool rdy = localRoomInfo_.seatReady[static_cast<size_t>(s)];
        const bool isMe = (localRoomInfo_.localSeat == s);
        canvas.fillRect(card, ui::rgba(18, 28, 46, 235), 18);
        canvas.strokeRect(card, rdy ? kEmerald : (isMe ? ui::rgba(56, 189, 248) : kBorderMuted), (rdy || isMe) ? 3 : 1, 18);

        const std::string seatHdr = std::string(tcgText("DUELISTA ")) + std::to_string(s + 1) + (isMe ? tcgText(" (VOCÊ)") : "");
        fonts.semibold.draw(canvas, seatHdr, card.x + 28, card.y + 24, 17, isMe ? ui::rgba(56, 189, 248) : kTextSec);
        const std::string nm = occ ? (localRoomInfo_.seatNames[static_cast<size_t>(s)].empty()
                                          ? std::string(tcgText("Jogador"))
                                          : localRoomInfo_.seatNames[static_cast<size_t>(s)])
                                   : std::string(tcgText("Aguardando jogador..."));
        fonts.bold.drawTruncated(canvas, nm, card.x + 28, card.y + 68, 28, card.w - 56, occ ? kTextPrimary : kTextSec);

        const std::string dkLabel = std::string(tcgText("Deck: ")) +
                                    (occ && !localRoomInfo_.seatDeckNames[static_cast<size_t>(s)].empty()
                                         ? localRoomInfo_.seatDeckNames[static_cast<size_t>(s)]
                                         : (isMe && !profile_.decks.empty()
                                                ? profile_.decks[static_cast<size_t>(std::clamp(localLobbyDeckIdx_, 0, static_cast<int>(profile_.decks.size()) - 1))].name
                                                : std::string(tcgText("Nenhum"))));
        fonts.regular.drawTruncated(canvas, dkLabel, card.x + 28, card.y + 132, 19, card.w - 56, kGold);

        const ui::Rect pill{card.x + 28, card.y + 206, card.w - 56, 48};
        canvas.fillRect(pill, rdy ? ui::rgba(16, 185, 129, 50) : ui::rgba(30, 41, 59, 210), 12);
        canvas.strokeRect(pill, rdy ? kEmerald : kBorderMuted, 2, 12);
        const char* st = !occ ? tcgText("Vaga livre") : (rdy ? tcgText("PRONTO!") : tcgText("Escolhendo deck..."));
        fonts.bold.draw(canvas, st, pill.x + (pill.w - fonts.bold.measure(st, 19)) / 2,
                        fonts.bold.centeredY(pill.y, pill.h, 19), 19, rdy ? kEmerald : kTextSec);
    }

    const int s = localRoomInfo_.localSeat;
    const bool iAmReady = (s >= 0 && s <= 1) ? localRoomInfo_.seatReady[static_cast<size_t>(s)] : false;
    const ui::Rect btns[4] = {
        {panel.x + 60, panel.y + 490, 440, 68},
        {panel.x + 540, panel.y + 490, 440, 68},
        {panel.x + 60, panel.y + 580, 440, 68},
        {panel.x + 540, panel.y + 580, 440, 68},
    };
    const char* labels[4] = {
        tcgText("Trocar Deck"),
        iAmReady ? tcgText("Cancelar Pronto") : tcgText("Pronto para Duelar"),
        tcgText("Assistir Partida"),
        tcgText("Voltar"),
    };
    const ui::Color cols[4] = {kGold, kEmerald, ui::rgba(56, 189, 248), kDanger};
    for (int i = 0; i < 4; ++i) {
        const bool foc = (localLobbyFocus_ == i);
        canvas.fillRect(btns[i], foc ? ui::withAlpha(cols[i], 55) : ui::rgba(25, 34, 52, 220), 14);
        canvas.strokeRect(btns[i], foc ? cols[i] : kBorderMuted, foc ? 3 : 1, 14);
        fonts.bold.draw(canvas, labels[i], btns[i].x + (btns[i].w - fonts.bold.measure(labels[i], 21)) / 2,
                        fonts.bold.centeredY(btns[i].y, btns[i].h, 21), 21, foc ? kTextPrimary : cols[i]);
    }

    const char* hint = localRoomInfo_.duelActive
                           ? tcgText("Duelo em andamento! Clique em 'Assistir Partida' para entrar como espectador.")
                           : tcgText("Regras oficiais: 4000 PV · 45s/turno · Mulligan · Desconexão = vitória do oponente");
    fonts.regular.draw(canvas, hint, panel.x + (panel.w - fonts.regular.measure(hint, 17)) / 2, panel.y + 686, 17, kTextSec);
}

static void drawOnlineLobbyBackground(ui::Canvas& canvas) {
    const int width = canvas.width();
    const int height = canvas.height();
    if (const auto* art = online::loadOnlineUiArt(online::OnlineArtId::BgAstrolabeCloth)) {
        if (art->w == width && art->h == height) {
            canvas.drawImage(*art, 0, 0);
        } else {
            auto& resized = tcgMiscArtCache().lobbyBgResized;
            if (resized.w != width || resized.h != height) resized = ui::coverResize(*art, width, height);
            canvas.drawImage(resized, 0, 0);
        }
    } else {
        canvas.gradientV({0, 0, width, height}, ui::rgba(8, 17, 34), ui::rgba(5, 10, 22));
    }
    canvas.gradientV({0, 0, width, 130}, ui::rgba(3, 7, 16, 224), ui::rgba(3, 7, 16, 0));
    canvas.gradientV({0, height - 150, width, 150}, ui::rgba(3, 7, 16, 0), ui::rgba(3, 7, 16, 210));
}

static void drawOnlineNineSlicePanel(ui::Canvas& canvas, const ui::Image& img, ui::Rect dst, int corner = 64) {
    const int c = std::min({corner, img.w / 2, img.h / 2, dst.w / 2, dst.h / 2});
    if (c <= 0 || img.w <= 2 * c || img.h <= 2 * c) {
        LoftRenderer::drawScaledSubImage(canvas, img, {0, 0, img.w, img.h}, dst);
        return;
    }
    const int swMid = img.w - 2 * c;
    const int shMid = img.h - 2 * c;
    const int dwMid = dst.w - 2 * c;
    const int dhMid = dst.h - 2 * c;
    // Corners
    LoftRenderer::drawScaledSubImage(canvas, img, {0, 0, c, c}, {dst.x, dst.y, c, c});
    LoftRenderer::drawScaledSubImage(canvas, img, {img.w - c, 0, c, c}, {dst.x + dst.w - c, dst.y, c, c});
    LoftRenderer::drawScaledSubImage(canvas, img, {0, img.h - c, c, c}, {dst.x, dst.y + dst.h - c, c, c});
    LoftRenderer::drawScaledSubImage(canvas, img, {img.w - c, img.h - c, c, c}, {dst.x + dst.w - c, dst.y + dst.h - c, c, c});
    // Edges
    if (dwMid > 0) {
        LoftRenderer::drawScaledSubImage(canvas, img, {c, 0, swMid, c}, {dst.x + c, dst.y, dwMid, c});
        LoftRenderer::drawScaledSubImage(canvas, img, {c, img.h - c, swMid, c}, {dst.x + c, dst.y + dst.h - c, dwMid, c});
    }
    if (dhMid > 0) {
        LoftRenderer::drawScaledSubImage(canvas, img, {0, c, c, shMid}, {dst.x, dst.y + c, c, dhMid});
        LoftRenderer::drawScaledSubImage(canvas, img, {img.w - c, c, c, shMid}, {dst.x + dst.w - c, dst.y + c, c, dhMid});
    }
    // Center
    if (dwMid > 0 && dhMid > 0) {
        LoftRenderer::drawScaledSubImage(canvas, img, {c, c, swMid, shMid}, {dst.x + c, dst.y + c, dwMid, dhMid});
    }
}

static void drawTwoLineRewardPlaque(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect rwPill,
                                    int fontPx, int coinPx, ui::Color textCol, ui::Color borderCol) {
    const int rad = std::min(44, rwPill.h / 2);
    canvas.fillRect({rwPill.x + 2, rwPill.y + 4, rwPill.w, rwPill.h}, ui::rgba(0, 0, 0, 155), rad);
    canvas.fillRect(rwPill, ui::rgba(11, 24, 48, 246), rad);
    canvas.strokeRect(rwPill, borderCol, 2, rad);

    const char* winTxt = tcgText("VIT.: +20");
    const char* losTxt = tcgText("DER.: +5");
    const int winW = fonts.bold.measure(winTxt, fontPx);
    const int losW = fonts.bold.measure(losTxt, fontPx);
    const int maxTxtW = std::max(winW, losW);
    const int gap = 14;
    const int totalW = maxTxtW + gap + coinPx;
    const int startX = rwPill.x + std::max(18, (rwPill.w - totalW) / 2);
    const int coinX = std::min(rwPill.x + rwPill.w - coinPx - 18, startX + maxTxtW + gap);
    const int lineGap = std::max(4, (rwPill.h - 2 * fontPx) / 3);
    const int y1 = rwPill.y + lineGap;
    const int y2 = y1 + fontPx + lineGap;
    const ui::Image* coin = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin22);

    fonts.bold.drawTruncated(canvas, winTxt, startX + (maxTxtW - winW), y1, fontPx, maxTxtW + 6, textCol);
    fonts.bold.drawTruncated(canvas, losTxt, startX + (maxTxtW - losW), y2, fontPx, maxTxtW + 6, textCol);
    if (coin) {
        LoftRenderer::drawScaledSubImage(canvas, *coin, {0, 0, coin->w, coin->h},
                                         {coinX, y1 + (fontPx - coinPx) / 2 + 1, coinPx, coinPx});
        LoftRenderer::drawScaledSubImage(canvas, *coin, {0, 0, coin->w, coin->h},
                                         {coinX, y2 + (fontPx - coinPx) / 2 + 1, coinPx, coinPx});
    }
}

void TcgUi::renderOnlineLobbyDualScreenHeader(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const OnlineLobbyLayout layout{offloadHandToSecondScreen_};
    const bool searching = onlineState_ == OnlineLobbyState::SearchingQueue;
    const bool modalOpen = onlinePinModalOpen_ || onlineState_ == OnlineLobbyState::WaitingRoom ||
                          onlineState_ == OnlineLobbyState::ReadyCheck;
    const auto cream = ui::rgba(253, 241, 200);
    const auto gold = ui::rgba(216, 173, 78);
    constexpr int centerX = kW / 2;
    constexpr int headerPx = 31;
    const auto& back = layout.backBtn;
    online::drawOnlinePlaqueButton(canvas, fonts, back, online::OnlineArtId::PlaqueBackSec,
                                  tcgText("VOLTAR"), !modalOpen && (onlineFocusBtn_ == 4 || onlineHoverBtn_ == 4),
                                  gold, false, 24, nowSec);

    const int titleX = back.x + back.w + 36;
    const std::string presence = onlinePvpEnabled_
        ? std::to_string(std::max(1, onlineLiveDuelists_)) + tcgText(" no Loft  •  ") +
          std::to_string(onlineLiveQueueCount_) + tcgText(" na fila")
        : tcgText("Loft Offline");
    const int presenceW = std::min(515, fonts.semibold.measure(presence, headerPx));
    const int presenceX = layout.presencePill.x + layout.presencePill.w - presenceW;
    fonts.bold.drawTruncated(canvas, tcgText("ARENA DE DUELOS ONLINE"), titleX,
                             fonts.bold.centeredY(back.y, back.h, headerPx),
                             headerPx, presenceX - titleX - 30, cream);
    fonts.semibold.drawTruncated(canvas, presence, presenceX,
                                 fonts.semibold.centeredY(back.y, back.h, headerPx),
                                 headerPx, presenceW, onlinePvpEnabled_ ? kEmerald : gold);

    constexpr ui::Rect banner{centerX - 332, 105, 664, 889};
    if (const auto* art = online::loadOnlineUiArt(online::OnlineArtId::DuelistBanner)) {
        auto& scaledBanner = tcgMiscArtCache().scaledBanner;
        if (scaledBanner.w != banner.w || scaledBanner.h != banner.h) {
            scaledBanner = ui::coverResize(*art, banner.w, banner.h);
        }
        canvas.drawImage(scaledBanner, banner.x, banner.y);
    } else {
        canvas.fillRect({banner.x + 100, banner.y + 125, banner.w - 200, banner.h - 215},
                        ui::rgba(11, 22, 48, 245), 20);
    }
    auto centeredFit = [&](const auto& font, std::string_view text, int y, int maxSize, int maxWidth, ui::Color color) {
        int sz = maxSize;
        while (sz > 18 && font.measure(text, sz) > maxWidth) --sz;
        const int width = std::min(maxWidth, font.measure(text, sz));
        font.drawTruncated(canvas, text, centerX - width / 2, y, sz, maxWidth, color);
    };
    centeredFit(fonts.bold, tcgText("FILA CASUAL · 1V1"), banner.y + 148, 30, 352, cream);
    if (const auto* art = online::loadOnlineUiArt(online::OnlineArtId::InsigniaCasual168)) {
        auto& crest = tcgMiscArtCache().casualCrest;
        if (crest.w != 236 || crest.h != 236) {
            crest = ui::coverResize(*art, 236, 236);
        }
        const int offset = static_cast<int>(std::lround(std::sin(nowSec * (searching ? 3.4f : 1.8f)) * 5.0f));
        canvas.drawImage(crest, centerX - crest.w / 2, banner.y + 200 + offset);
    }
    if (searching) {
        const int elapsed = std::max(0, static_cast<int>(onlineWaitElapsedSec_));
        char timer[24];
        std::snprintf(timer, sizeof(timer), "%02d:%02d", elapsed / 60, elapsed % 60);
        centeredFit(fonts.bold, tcgText("BUSCANDO OPONENTE"), banner.y + 452, 28, 350, kEmerald);
        centeredFit(fonts.bold, timer, banner.y + 492, 56, 350, cream);
        centeredFit(fonts.semibold, elapsed >= 30 ? tcgText("Ou enfrente a IA") : tcgText("Explore o Loft livremente"),
                    banner.y + 564, 26, 350, cream);
    } else {
        centeredFit(fonts.bold, playerName_.empty() ? tcgText("Duelista") : playerName_, banner.y + 454, 40, 352, cream);
        drawTwoLineRewardPlaque(canvas, fonts, {centerX - 180, banner.y + 522, 360, 94},
                                28, 24, cream, ui::rgba(216, 173, 78, 200));
    }
}

void TcgUi::renderOnlineLobby(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    OnlineLobbyLayout OLL{offloadHandToSecondScreen_};

    const bool searching = (onlineState_ == OnlineLobbyState::SearchingQueue);
    const bool waitingRoom = (onlineState_ == OnlineLobbyState::WaitingRoom);
    const bool modalOpen = (onlinePinModalOpen_ || waitingRoom);
    const ui::Color kCreamGold = ui::rgba(253, 241, 200);
    const ui::Color kWarmBrass = ui::rgba(216, 173, 78);

    drawOnlineLobbyBackground(canvas);

    // LAYER 1: 60fps Studio Ghibli Celestial Astrolabe Ring & Floating Starlight Motes
    const online::AstrolabeStageMode astroMode =
        searching ? online::AstrolabeStageMode::Searching
                  : (onlineRankedTab_ ? online::AstrolabeStageMode::Ranked : online::AstrolabeStageMode::Idle);
    online::renderAstrolabeStage(canvas, nowSec, kW / 2, 474, astroMode);

    if (dualScreen_) {
        renderOnlineLobbyDualScreenHeader(canvas, fonts, nowSec);
    } else {

    // =========================================================================
    // TOP HEADER RIBBON
    // =========================================================================
    online::drawOnlinePlaqueButton(canvas, fonts, OLL.backBtn, online::OnlineArtId::PlaqueBackSec,
                                   tcgText("VOLTAR"),
                                   !modalOpen && (onlineFocusBtn_ == 4 || onlineHoverBtn_ == 4),
                                   kWarmBrass, false, 14, nowSec);

    canvas.fillRect({226, 24, 1, 42}, ui::rgba(216, 173, 78, 115));
    fonts.bold.drawTruncated(canvas, tcgText("CRÔNICAS DO REINO"), 244, 23, 12, 400, kWarmBrass);
    fonts.bold.drawTruncated(canvas, tcgText("ARENA DE DUELOS ONLINE"), 244, 41, 21, 410, kCreamGold);

    // Center Mode Tabs (Casual active; Ranked greyed out and non-selectable)
    online::drawOnlinePlaqueButton(canvas, fonts, OLL.casualTab,
                                   online::OnlineArtId::PlaqueTabIdle,
                                   tcgText("PARTIDA CASUAL"),
                                   !modalOpen && onlineHoverBtn_ == 8,
                                   kEmerald, false, 14, nowSec);
    online::drawOnlinePlaqueButton(canvas, fonts, OLL.rankedTab,
                                   online::OnlineArtId::PlaqueTabLocked,
                                   tcgText("RANQUEADA · T1"),
                                   false,
                                   kBorderMuted, true, 13, nowSec, false,
                                   online::loadOnlineUiArt(online::OnlineArtId::IconSeasonLock20));

    // Right Loft Presence Pill (wide, legible & horizontally centered)
    const int presRad = OLL.presencePill.h / 2;
    canvas.fillRect(OLL.presencePill, ui::rgba(9, 20, 39, 238), presRad);
    canvas.strokeRect(OLL.presencePill, ui::rgba(216, 173, 78, 138), 1, presRad);
    const std::string presTxt = onlinePvpEnabled_
                                    ? (std::to_string(std::max(1, onlineLiveDuelists_)) + std::string(tcgText(" no Loft  •  ")) +
                                       std::to_string(onlineLiveQueueCount_) + std::string(tcgText(" na fila")))
                                    : std::string(tcgText("Loft Offline"));
    const int presTxtMaxW = OLL.presencePill.w - 78;
    const int presTxtW = std::min(presTxtMaxW, fonts.bold.measure(presTxt, 18));
    const int presGroupW = 24 + 12 + presTxtW;
    const int presStartX = OLL.presencePill.x + std::max(18, (OLL.presencePill.w - presGroupW) / 2);
    if (const auto* lant = online::loadOnlineUiArt(online::OnlineArtId::IconLoftLantern24)) {
        canvas.drawImage(*lant, presStartX, OLL.presencePill.y + (OLL.presencePill.h - 24) / 2);
    } else {
        canvas.fillCircle(static_cast<float>(presStartX + 12),
                          static_cast<float>(OLL.presencePill.y + OLL.presencePill.h / 2), 5.0f, kEmerald);
    }
    fonts.bold.drawTruncated(canvas, presTxt,
                             presStartX + 36,
                             fonts.bold.centeredY(OLL.presencePill.y, OLL.presencePill.h, 18),
                             18, presTxtMaxW,
                             onlinePvpEnabled_ ? kEmerald : kWarmBrass);

    // =========================================================================
    // LEFT COLUMN: GRIMÓRIO ATIVO RELIQUARY (PHYSICAL DECK + ACE CARD + GEMS)
    // =========================================================================
    std::string activeDeckName = tcgText("Chama da Aurora");
    int activeDeckCards = 0;
    bool deckValid = false;
    const TcgCardDef* aceDef = nullptr;
    bool aceFoil = false;
    bool aceFullArt = false;
    std::array<int, kElementCount> elemCounts{};
    std::array<int, 5> costCurve{};
    int deckCreatureCnt = 0;
    int deckEnergyCnt = 0;
    int deckSupportCnt = 0;

    if (!profile_.decks.empty()) {
        const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
        const auto& dk = profile_.decks[static_cast<size_t>(dIdx)];
        activeDeckName = deckDisplayName(dk.name);
        activeDeckCards = static_cast<int>(dk.cards.size());
        std::string ignoreReason;
        deckValid = cat.validateDeck(dk, profile_, ignoreReason);

        int bestScore = -1;
        for (const auto& vk : dk.cards) {
            const auto* def = cat.findCard(vk.cardId);
            if (!def) continue;
            const int ei = static_cast<int>(def->element);
            if (ei >= 0 && ei < kElementCount) elemCounts[static_cast<size_t>(ei)]++;
            if (def->kind == TcgCardKind::Energy) {
                ++deckEnergyCnt;
            } else {
                const int bucket = std::clamp(def->cost, 0, 4);
                costCurve[static_cast<size_t>(bucket)]++;
                if (def->kind == TcgCardKind::Creature) ++deckCreatureCnt;
                else ++deckSupportCnt;
            }
            if (def->isBasicEnergy()) continue;
            const int score = static_cast<int>(def->rarity) * 100 + (def->hasFullArt ? 50 : 0) +
                              (vk.fullArt ? 30 : 0) + (def->cost * 10) + (def->atk / 100);
            if (score > bestScore) {
                bestScore = score;
                aceDef = def;
                aceFoil = vk.foil;
                aceFullArt = vk.fullArt || def->hasFullArt;
            }
        }
    }
    if (!aceDef && !cat.cards().empty()) {
        aceDef = &cat.cards().front();
        aceFullArt = aceDef->hasFullArt;
    }

    // Top 2 elements in deck
    std::vector<TcgElement> topElems;
    for (int pick = 0; pick < 2; ++pick) {
        int bestE = -1;
        int bestC = 0;
        for (int e = 0; e < kElementCount; ++e) {
            bool already = false;
            for (auto te : topElems) if (static_cast<int>(te) == e) already = true;
            if (!already && elemCounts[static_cast<size_t>(e)] > bestC) {
                bestC = elemCounts[static_cast<size_t>(e)];
                bestE = e;
            }
        }
        if (bestE >= 0) topElems.push_back(static_cast<TcgElement>(bestE));
    }
    if (topElems.empty()) {
        topElems.push_back(TcgElement::Fire);
        topElems.push_back(TcgElement::Light);
    }

    {
        const ui::Rect dp = OLL.deckPanel;
        canvas.fillRect({dp.x + 8, dp.y + 14, dp.w, dp.h}, ui::rgba(0, 0, 0, 175), 14);
        if (const auto* pnl = online::loadOnlineUiArt(online::OnlineArtId::PanelSideDock)) {
            drawOnlineNineSlicePanel(canvas, *pnl, dp, 64);
        } else {
            canvas.fillRect(dp, ui::rgba(11, 21, 40, 246), 14);
            canvas.strokeRect(dp, kWarmBrass, 2, 14);
        }

        fonts.bold.drawTruncated(canvas, tcgText("GRIMÓRIO ATIVO"), dp.x + 42, dp.y + 40, 18, 250, kWarmBrass);
        const std::string cntTxt = std::to_string(activeDeckCards) + " / 30";
        const int cntW = fonts.bold.measure(cntTxt, 16) + 28;
        const ui::Rect cntPill{dp.x + dp.w - 42 - cntW, dp.y + 34, cntW, 32};
        canvas.fillRect(cntPill, deckValid ? ui::rgba(6, 62, 49, 232) : ui::rgba(88, 18, 28, 232), 16);
        canvas.strokeRect(cntPill, deckValid ? kEmerald : kDanger, 1, 16);
        fonts.bold.draw(canvas, cntTxt, cntPill.x + 14, fonts.bold.centeredY(cntPill.y, cntPill.h, 16), 16,
                        deckValid ? kEmerald : kDanger);
        canvas.fillRect({dp.x + 42, dp.y + 78, dp.w - 84, 1}, ui::rgba(216, 173, 78, 78));

        // Physical 3-Card Deck Showcase centered in taller panel
        const int dMidX = dp.x + dp.w / 2;
        const ui::Rect backL{dMidX - 132, dp.y + 150, 134, 192};
        const ui::Rect backR{dMidX - 2, dp.y + 150, 134, 192};
        drawTcgCardBack(canvas, fonts, backL, nowSec, false, kWarmBrass);
        drawTcgCardBack(canvas, fonts, backR, nowSec, false, kWarmBrass);

        const ui::Rect aceFrame{dMidX - 88, dp.y + 118, 176, 252};
        canvas.fillRect({aceFrame.x + 4, aceFrame.y + 8, aceFrame.w, aceFrame.h}, ui::rgba(0, 0, 0, 180), 12);
        canvas.gradientV(aceFrame, ui::rgba(249, 223, 139), ui::rgba(138, 94, 24));
        if (aceDef) {
            TcgCardRenderOptions copt{};
            copt.foil = aceFoil;
            copt.fullArt = aceFullArt;
            copt.compact = true;
            copt.showGlow = false;
            copt.cornerRadius = 9;
            drawTcgCard(canvas, fonts, cat, *aceDef,
                        {aceFrame.x + 3, aceFrame.y + 3, aceFrame.w - 6, aceFrame.h - 6},
                        nowSec, copt);
        }
        canvas.strokeRect(aceFrame, kCreamGold, 1, 10);

        // Element Gems Badge on Bottom Rim of Ace Card
        const int gemCount = static_cast<int>(topElems.size());
        const int gemPitch = 36;
        const int gemStartX = dMidX - ((gemCount - 1) * gemPitch) / 2;
        for (int g = 0; g < gemCount; ++g) {
            const int gcx = gemStartX + g * gemPitch;
            const int gcy = aceFrame.y + aceFrame.h + 2;
            canvas.fillCircle(static_cast<float>(gcx), static_cast<float>(gcy), 17.0f, ui::rgba(9, 18, 36, 248));
            canvas.strokeCircle(static_cast<float>(gcx), static_cast<float>(gcy), 17.0f, 1.5f, kWarmBrass);
            drawTcgElementIcon(canvas, gcx, gcy, 13, topElems[static_cast<size_t>(g)]);
        }

        // Deck Title & Element Archetype Subtitle
        const int dnW = std::min(dp.w - 68, fonts.bold.measure(activeDeckName, 28));
        fonts.bold.drawTruncated(canvas, activeDeckName,
                                 dMidX - dnW / 2, dp.y + 412, 28, dp.w - 68, kCreamGold);

        auto elemLabel = [](TcgElement el) -> const char* {
            switch (el) {
                case TcgElement::Fire:   return ui::tr(ui::Str::TcgFire);
                case TcgElement::Frost:  return ui::tr(ui::Str::TcgFrost);
                case TcgElement::Nature: return ui::tr(ui::Str::TcgNature);
                case TcgElement::Light:  return ui::tr(ui::Str::TcgLight);
                case TcgElement::Shadow: return ui::tr(ui::Str::TcgShadow);
            }
            return "";
        };
        std::string archSub = elemLabel(topElems[0]);
        if (topElems.size() > 1) {
            archSub += std::string(" & ") + elemLabel(topElems[1]);
        }
        archSub += deckValid ? std::string(tcgText(" · Pronto para Duelo")) : std::string(tcgText(" · Deck Incompleto"));
        const int asW = std::min(dp.w - 68, fonts.semibold.measure(archSub, 18));
        fonts.semibold.drawTruncated(canvas, archSub,
                                     dMidX - asW / 2, dp.y + 454, 18, dp.w - 68,
                                     deckValid ? kTextSec : kDanger);

        // Compact Deck Cost Curve (0, 1, 2, 3, 4+) + Composition Summary (§21.2.9)
        {
            const ui::Rect cBox{dp.x + 38, dp.y + 492, dp.w - 76, 86};
            canvas.fillRect(cBox, ui::rgba(8, 15, 30, 215), 10);
            canvas.strokeRect(cBox, ui::rgba(216, 173, 78, 95), 1, 10);
            const std::string compStr = std::to_string(deckCreatureCnt) + tcgText(" Criat.") + "  •  " +
                                        std::to_string(deckEnergyCnt) + tcgText(" Energ.") + "  •  " +
                                        std::to_string(deckSupportCnt) + tcgText(" Sup.");
            const int compW = std::min(cBox.w - 16, fonts.semibold.measure(compStr, 13));
            fonts.semibold.drawTruncated(canvas, compStr, cBox.x + (cBox.w - compW) / 2, cBox.y + 7, 13, cBox.w - 16, kCreamGold);

            int maxBucket = 1;
            for (int c : costCurve) maxBucket = std::max(maxBucket, c);
            const int barAreaW = cBox.w - 28;
            const int colW = barAreaW / 5;
            const int barMaxH = 34;
            const int barBaseY = cBox.y + 64;
            static constexpr const char* kCurveLbl[5] = {"0", "1", "2", "3", "4+"};
            for (int b = 0; b < 5; ++b) {
                const int cx = cBox.x + 14 + b * colW + colW / 2;
                const int cnt = costCurve[static_cast<size_t>(b)];
                const int bw = std::max(16, colW - 18);
                const int bh = cnt > 0 ? std::max(4, (cnt * barMaxH) / maxBucket) : 2;
                canvas.fillRect({cx - bw / 2, barBaseY - bh, bw, bh},
                                cnt > 0 ? ui::rgba(234, 179, 8, 220) : ui::rgba(71, 85, 105, 110), 3);
                if (cnt > 0) {
                    const std::string nStr = std::to_string(cnt);
                    fonts.bold.draw(canvas, nStr, cx - fonts.bold.measure(nStr, 11) / 2, barBaseY - bh - 13, 11, kTextPrimary);
                }
                fonts.semibold.draw(canvas, kCurveLbl[b], cx - fonts.semibold.measure(kCurveLbl[b], 11) / 2, barBaseY + 3, 11, kTextSec);
            }
        }

        online::drawOnlinePlaqueButton(canvas, fonts, OLL.deckSwapBtn, online::OnlineArtId::PlaqueDockSec,
                                       tcgText("‹ TROCAR DECK ›"),
                                       !modalOpen && onlineHoverBtn_ == 7,
                                       kWarmBrass, onlineState_ != OnlineLobbyState::Idle, 15, nowSec);
    }

    // =========================================================================
    // CENTER STAGE: ROYAL HANGING VELVET BANNER & GHIBLI INSIGNIA CREST
    // =========================================================================
    {
        const ui::Rect cb = OLL.centerBanner;
        if (const auto* ban = online::loadOnlineUiArt(online::OnlineArtId::DuelistBanner)) {
            if (ban->w == cb.w && ban->h == cb.h) {
                canvas.drawImage(*ban, cb.x, cb.y);
            } else {
                LoftRenderer::drawScaledSubImage(canvas, *ban, {0, 0, ban->w, ban->h}, cb);
            }
        } else {
            canvas.fillRect({cb.x + 70, cb.y + 88, cb.w - 140, cb.h - 150}, ui::rgba(11, 22, 48, 245), 14);
            canvas.strokeRect({cb.x + 70, cb.y + 88, cb.w - 140, cb.h - 150}, kWarmBrass, 2, 14);
        }

        // Top Micro-Eyebrow Pill inside Banner
        const char* eyeTxt = onlineRankedTab_
                                 ? tcgText("LIGA COMPETITIVA · T1")
                                 : (searching ? tcgText("PAREAMENTO ATIVO · 1V1") : tcgText("FILA CASUAL · 1V1"));
        const int ew = std::min(300, fonts.bold.measure(eyeTxt, 18) + 32);
        const ui::Rect eyePill{kW / 2 - ew / 2, cb.y + 98, ew, 34};
        canvas.fillRect(eyePill, ui::rgba(8, 18, 38, 238), 17);
        canvas.strokeRect(eyePill, ui::rgba(227, 184, 87, 165), 1, 17);
        fonts.bold.drawTruncated(canvas, eyeTxt,
                                 eyePill.x + 16, fonts.bold.centeredY(eyePill.y, eyePill.h, 18),
                                 18, eyePill.w - 32, kCreamGold);

        // Floating Master Insignia Crest (168x168)
        const int floatDy = static_cast<int>(std::lround(std::sin(nowSec * (searching ? 3.4f : 1.8f)) * 4.0f));
        const auto crestId = onlineRankedTab_ ? online::OnlineArtId::InsigniaRanked168
                                              : online::OnlineArtId::InsigniaCasual168;
        if (const auto* crest = online::loadOnlineUiArt(crestId)) {
            canvas.drawImage(*crest, kW / 2 - crest->w / 2, cb.y + 144 + floatDy);
        }

        // Lower-Middle Velvet Info Block (Strictly bounded to 228px width above golden laurels!)
        if (onlineRankedTab_) {
            const ui::Rect rBox{kW / 2 - 114, cb.y + 324, 228, 92};
            canvas.fillRect(rBox, ui::rgba(7, 16, 36, 230), 10);
            canvas.strokeRect(rBox, ui::rgba(216, 173, 78, 105), 1, 10);
            const char* t1Hdr = tcgText("TEMPORADA 1");
            fonts.bold.draw(canvas, t1Hdr, kW / 2 - fonts.bold.measure(t1Hdr, 13) / 2, rBox.y + 10, 13, kCreamGold);

            // 6 Enamel Gem Pips (Bronze -> Prata -> Ouro -> Platina -> Diamante -> Grão-Mestre)
            static constexpr ui::Color kGemCols[6] = {
                ui::rgba(217, 155, 102),
                ui::rgba(226, 232, 240),
                ui::rgba(250, 204, 21),
                ui::rgba(103, 232, 249),
                ui::rgba(147, 197, 253),
                ui::rgba(232, 121, 249)
            };
            for (int g = 0; g < 6; ++g) {
                const float gx = static_cast<float>(kW / 2 - 65 + g * 26);
                const float gy = static_cast<float>(rBox.y + 44);
                canvas.fillCircle(gx, gy, 7.0f, kGemCols[g]);
                canvas.strokeCircle(gx, gy, 7.0f, 1.4f, ui::rgba(255, 250, 230, 190));
            }
            const char* t1Sub = tcgText("Bronze a Grão-Mestre");
            fonts.semibold.drawTruncated(canvas, t1Sub,
                                         kW / 2 - std::min(204, fonts.semibold.measure(t1Sub, 12)) / 2,
                                         rBox.y + 64, 12, 204, kWarmBrass);
        } else if (searching) {
            const ui::Rect sBox{kW / 2 - 116, cb.y + 322, 232, 96};
            canvas.fillRect(sBox, ui::rgba(6, 15, 34, 234), 10);
            canvas.strokeRect(sBox, ui::rgba(52, 211, 153, 120), 1, 10);

            const char* sHdr = tcgText("BUSCANDO OPONENTE");
            fonts.bold.drawTruncated(canvas, sHdr,
                                     kW / 2 - std::min(210, fonts.bold.measure(sHdr, 12)) / 2,
                                     sBox.y + 10, 12, 210, kEmerald);

            const int totSec = std::max(0, static_cast<int>(onlineWaitElapsedSec_));
            char mmss[16];
            std::snprintf(mmss, sizeof(mmss), "%02d:%02d", totSec / 60, totSec % 60);
            const std::string clkStr(mmss);
            fonts.bold.draw(canvas, clkStr, kW / 2 - fonts.bold.measure(clkStr, 26) / 2, sBox.y + 30, 26, kTextPrimary);

            const char* sHint = (onlineWaitElapsedSec_ >= 30.0f)
                                    ? tcgText("Ou enfrente a IA")
                                    : tcgText("Explore o Loft livremente");
            fonts.semibold.drawTruncated(canvas, sHint,
                                         kW / 2 - std::min(210, fonts.semibold.measure(sHint, 13)) / 2,
                                         sBox.y + 68, 13, 210,
                                         onlineWaitElapsedSec_ >= 30.0f ? kCreamGold : ui::rgba(186, 230, 253));
        } else {
            const std::string pName = playerName_.empty() ? std::string(tcgText("Duelista")) : playerName_;
            const int pnW = std::min(256, fonts.bold.measure(pName, 28));
            fonts.bold.drawTruncated(canvas, pName, kW / 2 - pnW / 2, cb.y + 340, 28, 256, kCreamGold);
        }
    }

    // Dedicated 2-line Reward Plaque centered cleanly between the banner and queue button
    if (!onlineRankedTab_ && !searching) {
        drawTwoLineRewardPlaque(canvas, fonts, {kW / 2 - 226, 774, 452, 108},
                                32, 26, kCreamGold, ui::rgba(216, 173, 78, 210));
    }

    // =========================================================================
    // RIGHT COLUMN: DUELO COM AMIGO & SALA PRIVADA DOCK (SWAPPED: LOFT TOP, PIN BOTTOM)
    // =========================================================================
    {
        const ui::Rect fp = OLL.friendPanel;
        canvas.fillRect({fp.x + 8, fp.y + 14, fp.w, fp.h}, ui::rgba(0, 0, 0, 175), 14);
        if (const auto* pnl = online::loadOnlineUiArt(online::OnlineArtId::PanelSideDock)) {
            drawOnlineNineSlicePanel(canvas, *pnl, fp, 64);
        } else {
            canvas.fillRect(fp, ui::rgba(11, 21, 40, 246), 14);
            canvas.strokeRect(fp, kWarmBrass, 2, 14);
        }

        fonts.bold.drawTruncated(canvas, tcgText("DUELO COM AMIGO"), fp.x + 42, fp.y + 40, 18, 240, kWarmBrass);
        const char* pinTag = tcgText("PIN 4 Dígitos");
        fonts.bold.draw(canvas, pinTag, fp.x + fp.w - 42 - fonts.bold.measure(pinTag, 16), fp.y + 42, 16, kBorderFocus);
        canvas.fillRect({fp.x + 42, fp.y + 78, fp.w - 84, 1}, ui::rgba(216, 173, 78, 78));

        // TOP SECTION: Live Loft Peer / Incoming Challenge
        fonts.bold.drawTruncated(canvas, tcgText("NA SUA SALA DO LOFT"), fp.x + 42, fp.y + 104, 16, 240, kTextSec);
        const char* oneClk = tcgText("Desafio 1-Clique");
        fonts.semibold.draw(canvas, oneClk, fp.x + fp.w - 42 - fonts.semibold.measure(oneClk, 15), fp.y + 105, 15, kEmerald);

        const ui::Rect peerCard = OLL.peerCard;
        canvas.fillRect(peerCard, ui::rgba(8, 17, 34, 232), 14);
        canvas.strokeRect(peerCard, onlineIncomingInvite_.active ? kCreamGold : ui::rgba(216, 173, 78, 105),
                          onlineIncomingInvite_.active ? 2 : 1, 14);

        if (onlineIncomingInvite_.active) {
            fonts.bold.drawTruncated(canvas, tcgText("CONVITE DE DUELO RECEBIDO!"),
                                     peerCard.x + 20, peerCard.y + 24, 15, peerCard.w - 40, kCreamGold);
            fonts.bold.drawTruncated(canvas, onlineIncomingInvite_.fromGamertag,
                                     peerCard.x + 20, peerCard.y + 58, 22, peerCard.w - 40, kTextPrimary);
            const ui::Rect accBtn = OLL.peerAcceptBtn;
            canvas.fillRect(accBtn, ui::rgba(14, 78, 60, 238), 10);
            canvas.strokeRect(accBtn, kEmerald, 1, 10);
            const char* accLbl = tcgText("Aceitar Desafio Agora");
            fonts.bold.drawTruncated(canvas, accLbl,
                                     accBtn.x + std::max(8, (accBtn.w - fonts.bold.measure(accLbl, 15)) / 2),
                                     fonts.bold.centeredY(accBtn.y, accBtn.h, 15), 15, accBtn.w - 16, kCreamGold);
        } else if (!onlineDirectPeers_.empty()) {
            const auto& peer = onlineDirectPeers_.front();
            canvas.fillCircle(static_cast<float>(peerCard.x + 26), static_cast<float>(peerCard.y + 54), 6.0f, kEmerald);
            fonts.bold.drawTruncated(canvas, peer.gamertag, peerCard.x + 42, peerCard.y + 40, 20, peerCard.w - 180, kTextPrimary);
            const char* relSub = (peer.relation == "loft") ? tcgText("Online no mesmo Loft") : tcgText("Oponente recente");
            fonts.regular.drawTruncated(canvas, relSub, peerCard.x + 42, peerCard.y + 72, 15, peerCard.w - 64, kTextSec);

            const ui::Rect chBtn = OLL.peerChallengeBtn;
            canvas.fillRect(chBtn, ui::rgba(24, 49, 89, 238), 8);
            canvas.strokeRect(chBtn, kWarmBrass, 1, 8);
            const char* chLbl = tcgText("Desafiar");
            fonts.bold.drawTruncated(canvas, chLbl,
                                     chBtn.x + std::max(6, (chBtn.w - fonts.bold.measure(chLbl, 13)) / 2),
                                     fonts.bold.centeredY(chBtn.y, chBtn.h, 13), 13, chBtn.w - 12, kCreamGold);

            fonts.regular.drawTruncated(canvas, tcgText("Envia convite direto sem precisar digitar PIN."),
                                        peerCard.x + 20, peerCard.y + 140, 14, peerCard.w - 40, kTextDim);
        } else {
            int emptyY = peerCard.y + 38;
            for (const auto& ln : fonts.regular.wrap(
                     onlinePvpEnabled_
                         ? tcgText("Nenhum outro duelista na sua sala do Loft agora. Use Sala Privada / PIN para convidar amigos.")
                         : tcgText("Conecte-se online ao PSBox Loft para desafiar amigos e entrar na fila."),
                     17, peerCard.w - 40, 5)) {
                fonts.regular.draw(canvas, ln, peerCard.x + 20, emptyY, 17, kTextSec);
                emptyY += 26;
            }
        }

        // Divider between Loft Peer & Private PIN Room
        canvas.fillRect({fp.x + 42, fp.y + 382, fp.w - 84, 1}, ui::rgba(216, 173, 78, 68));

        // BOTTOM SECTION: Enchanted Astrolabe Key Box + 3-line Description + SALA PRIVADA / PIN CTA
        const ui::Rect keyBox{fp.x + 42, fp.y + 420, 72, 72};
        canvas.fillRect(keyBox, ui::rgba(8, 17, 36, 236), 12);
        canvas.strokeRect(keyBox, ui::rgba(216, 173, 78, 140), 1, 12);
        if (const auto* k48 = online::loadOnlineUiArt(online::OnlineArtId::IconRoomKey48)) {
            canvas.drawImage(*k48, keyBox.x + 12, keyBox.y + 12);
        }
        int descY = fp.y + 416;
        for (const auto& ln : fonts.regular.wrap(
                 tcgText("Crie uma Sala Privada com código rápido de 4 dígitos ou entre com o PIN de um amigo."),
                 17, fp.w - 174, 4)) {
            fonts.regular.draw(canvas, ln, fp.x + 132, descY, 17, ui::rgba(214, 224, 240));
            descY += 26;
        }

        online::drawOnlinePlaqueButton(canvas, fonts, OLL.friendRoomBtn, online::OnlineArtId::PlaqueDockSec,
                                       tcgText("SALA PRIVADA / PIN"),
                                       !modalOpen && (onlineFocusBtn_ == 1 || onlineHoverBtn_ == 1),
                                       kWarmBrass, searching, 15, nowSec);
    }

    // =========================================================================
    // BOTTOM HERO CTA ANCHOR (LEAGUE OF LEGENDS ICONIC CENTER STAGE BUTTON)
    // =========================================================================
    {
        const bool focHero = (!modalOpen && (onlineFocusBtn_ == 0 || onlineHoverBtn_ == 0));
        if (searching) {
            const int totSec = std::max(0, static_cast<int>(onlineWaitElapsedSec_));
            char mmss[16];
            std::snprintf(mmss, sizeof(mmss), "%02d:%02d", totSec / 60, totSec % 60);
            const std::string cancelLbl = std::string(tcgText("CANCELAR FILA (")) + mmss + ")";
            online::drawOnlinePlaqueButton(canvas, fonts, OLL.queueBtn, online::OnlineArtId::PlaqueHeroCancel,
                                           cancelLbl, focHero, kDanger, false, 19, nowSec, false);
        } else {
            online::drawOnlinePlaqueButton(canvas, fonts, OLL.queueBtn, online::OnlineArtId::PlaqueHeroIdle,
                                           tcgText("ENCONTRAR PARTIDA"),
                                           focHero, kEmerald, false, 20, nowSec, true);
        }
    }

    }

    // =========================================================================
    // PROGRESSIVE DISCLOSURE OVERLAY: DEDICATED PRIVATE ROOM & 4-DIGIT PIN MODAL
    // =========================================================================
    if (modalOpen) {
        online::PrivateRoomModalLabels mLbl{};
        mLbl.eyebrow = tcgText("DUELO ENTRE AMIGOS");
        mLbl.title = tcgText("SALA PRIVADA & CÓDIGO PIN");
        mLbl.closeBtn = tcgText("FECHAR");
        mLbl.hostTitle = tcgText("1. HOSPEDAR SALA");
        mLbl.hostDesc = tcgText("Gere um PIN de 4 dígitos para seu amigo. Use Modo Streamer para ocultar na tela.");
        mLbl.hostPinHeader = tcgText("PIN DA SUA SALA");
        mLbl.hostCreateBtn = tcgText("Criar Sala (PIN)");
        mLbl.hostCancelBtn = tcgText("Cancelar Sala");
        mLbl.streamerBtn = tcgText("Streamer");
        mLbl.copyBtn = tcgText("Copiar PIN");
        mLbl.joinTitle = tcgText("2. ENTRAR COM PIN");
        mLbl.joinDesc = tcgText("Digite os 4 números no teclado ao lado:");
        mLbl.joinBtn = tcgText("ENTRAR");

        canvas.fillRect({0, 0, kW, kH}, ui::rgba(3, 7, 18, 206));
        if (dualScreen_) {
            const ui::Rect regular = online::RoomPinPad::modalRect(kW, kH);
            const ui::Rect expanded = expandedPrivateRoomRect(regular);
            static thread_local ui::Canvas modalCanvas(regular.w, regular.h);
            static thread_local ui::Image modalImage;
            modalCanvas.clearTransparent();
            onlinePinPad_.renderPrivateRoomModal(modalCanvas, fonts, nowSec, mLbl, waitingRoom,
                                                onlineCreatedRoomCode_, onlineFocusBtn_, onlineHoverBtn_,
                                                regular.w, regular.h);
            modalImage.w = regular.w;
            modalImage.h = regular.h;
            modalImage.px.assign(modalCanvas.data(), modalCanvas.data() + regular.w * regular.h);
            canvas.fillRect({expanded.x + 12, expanded.y + 21, expanded.w, expanded.h}, ui::rgba(0, 0, 0, 190), 24);
            LoftRenderer::drawScaledSubImage(canvas, modalImage, {0, 0, regular.w, regular.h}, expanded, 255);
        } else {
            onlinePinPad_.renderPrivateRoomModal(canvas, fonts, nowSec, mLbl, waitingRoom,
                                                onlineCreatedRoomCode_, onlineFocusBtn_, onlineHoverBtn_, kW, kH);
        }
    }
}


void TcgUi::renderSupportOverlays(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    const int cw = canvas.width();
    const int ch = canvas.height();
    const int dx = (cw - kW) / 2;
    const int dy = (ch - kH) / 2;
    auto shiftRect = [&](ui::Rect r) -> ui::Rect { return {r.x + dx, r.y + dy, r.w, r.h}; };
    constexpr ui::Color kBrass = ui::rgba(225, 179, 91);
    constexpr ui::Color kCream = ui::rgba(255, 246, 224);

    if (supportQrOpen()) {
        const ui::Rect qrPanel = (cw < 1400) ? ui::Rect{32, 108, cw - 64, ch - 140} : kSupportQrPanel;
        canvas.fillRect({0, 0, cw, ch}, ui::rgba(4, 8, 18, 200));
        canvas.fillRect({qrPanel.x + 8, qrPanel.y + 12, qrPanel.w, qrPanel.h}, ui::rgba(0, 0, 0, 180), 22);
        if (const auto* pnl = online::loadOnlineUiArt(online::OnlineArtId::PanelSideDock)) {
            drawOnlineNineSlicePanel(canvas, *pnl, qrPanel, 64);
        } else {
            canvas.fillRect(qrPanel, ui::rgba(11, 21, 40, 248), 22);
            canvas.strokeRect(qrPanel, kBrass, 2, 22);
        }

        if (supportConfirmed_) {
            const int qcx = qrPanel.x + qrPanel.w / 2;
            const int qcy = qrPanel.y + qrPanel.h / 2;
            canvas.fillCircle(static_cast<float>(qcx), static_cast<float>(qcy - 40), 250.0f, ui::rgba(250, 204, 21, 42));
            canvas.fillCircle(static_cast<float>(qcx), static_cast<float>(qcy - 40), 150.0f, ui::rgba(255, 248, 205, 40));
            if (const auto* coin = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin22)) {
                LoftRenderer::drawScaledSubImage(canvas, *coin, {0, 0, coin->w, coin->h}, {qcx - 48, qrPanel.y + 116, 96, 96});
            }
            const char* thx = tcgText("Obrigado pelo seu apoio!");
            fonts.bold.draw(canvas, thx, qcx - fonts.bold.measure(thx, 42) / 2, qrPanel.y + 248, 42, kGold);
            const std::string creditTxt = "+" + fmtDots(supportConfirmedDelta_) + " PSBox Gold";
            fonts.bold.draw(canvas, creditTxt, qcx - fonts.bold.measure(creditTxt, 52) / 2, qrPanel.y + 324, 52, kCream);
            const ui::Rect okBtn = (cw < 1400)
                ? ui::Rect{qcx - 170, qrPanel.y + qrPanel.h - 110, 340, 60}
                : kSupportConfirmedClose;
            online::drawOnlinePlaqueButton(canvas, fonts, okBtn, online::OnlineArtId::PlaqueHeroIdle,
                                           tcgText("Continuar"), true, kGold, false, 20, menuAnimSec_, true);
            return;
        }

        const int tx = qrPanel.x + 56;
        const int qrSz = (cw < 1400) ? 380 : 480;
        const int qrRight = qrPanel.x + qrPanel.w - 56;
        const int textW = std::max(280, qrRight - qrSz - 48 - tx);
        const char* head = supportOpenedInBrowser_ ? tcgText("Checkout aberto no navegador!") : tcgText("Pagamento pelo celular");
        fonts.bold.drawTruncated(canvas, head, tx, qrPanel.y + 72, 34, textW, kGold);
        int textY = qrPanel.y + 162;
        for (const auto& line : fonts.semibold.wrap(
                 tcgText("Ou escaneie o QR Code no celular para finalizar pelo Stripe."), 23, textW, 4)) {
            fonts.semibold.draw(canvas, line, tx, textY, 23, kCream);
            textY += 34;
        }
        textY += 24;
        const ui::Rect waitPill{tx, textY, std::min(textW, 560), 54};
        const float pulse = 0.5f + 0.5f * std::sin(menuAnimSec_ * 4.2f);
        canvas.fillRect(waitPill, ui::rgba(8, 28, 38, 236), 27);
        canvas.strokeRect(waitPill, ui::withAlpha(kEmerald, static_cast<uint8_t>(120 + 95 * pulse)), 1, 27);
        canvas.fillCircle(static_cast<float>(waitPill.x + 26), static_cast<float>(waitPill.y + 27), 7.0f,
                          ui::withAlpha(kEmerald, static_cast<uint8_t>(135 + 120 * pulse)));
        fonts.semibold.drawTruncated(canvas, tcgText("Aguardando confirmação do pagamento..."),
                                     waitPill.x + 46, fonts.semibold.centeredY(waitPill.y, waitPill.h, 18),
                                     18, waitPill.w - 60, kEmerald);

        const auto code = ui::drawQr(canvas, supportCheckoutUrl_, qrRight, qrPanel.y + (qrPanel.h - qrSz) / 2, qrSz, qrcodegen_Ecc_LOW);
        if (!code.w)
            fonts.semibold.drawTruncated(canvas, tcgText("Não foi possível gerar o QR Code."), qrRight - qrSz, qrPanel.y + qrPanel.h / 2, 24, qrSz, kTextSec);
        const ui::Rect closeBtn = (cw < 1400) ? ui::Rect{tx, qrPanel.y + qrPanel.h - 96, 280, 58} : kSupportQrClose;
        online::drawOnlinePlaqueButton(canvas, fonts, closeBtn, online::OnlineArtId::PlaqueModalCancel,
                                       tcgText("Voltar"), true, kBrass, false, 18, menuAnimSec_);
        return;
    }
    if (supportAmountOpen_) {
        const ui::Rect panel = shiftRect(kSupportPanel);
        canvas.fillRect({0, 0, cw, ch}, ui::rgba(4, 8, 18, 200));
        canvas.fillRect({panel.x + 8, panel.y + 12, panel.w, panel.h}, ui::rgba(0, 0, 0, 180), 22);
        if (const auto* pnl = online::loadOnlineUiArt(online::OnlineArtId::PanelSideDock)) {
            drawOnlineNineSlicePanel(canvas, *pnl, panel, 64);
        } else {
            canvas.fillRect(panel, ui::rgba(11, 21, 40, 248), 22);
            canvas.strokeRect(panel, kBrass, 2, 22);
        }
        canvas.fillCircle(static_cast<float>(panel.x + panel.w / 2), static_cast<float>(panel.y + 180),
                          260.0f, ui::rgba(250, 204, 21, 22));

        // Clean rounded local currency formatter (zero ugly cents like "$0.93"!)
        std::string curCode = "BRL";
        std::string curSym = "R$ ";
        double fxRate = 1.0;
        const auto lang = ui::language();
        if (lang != ui::Language::PortugueseBR) {
            if (supportCountryCode_ == "GB") { curCode = "GBP"; curSym = "£"; fxRate = 0.14; }
            else if (supportCountryCode_ == "MX") { curCode = "MXN"; curSym = "MX$"; fxRate = 3.55; }
            else if (supportCountryCode_ == "CA") { curCode = "CAD"; curSym = "CA$"; fxRate = 0.25; }
            else if (supportCountryCode_ == "JP") { curCode = "JPY"; curSym = "¥"; fxRate = 27.0; }
            else if (supportCountryCode_ == "US" || lang == ui::Language::English) { curCode = "USD"; curSym = "$"; fxRate = 0.18; }
            else { curCode = "EUR"; curSym = "€"; fxRate = 0.165; }
            auto it = supportFxRates_.find(curCode);
            if (it != supportFxRates_.end() && it->second > 0.0001) {
                fxRate = it->second;
            }
        }
        auto fmtCleanLocal = [&](int brlCents) -> std::string {
            if (curCode == "BRL") {
                if (brlCents % 100 == 0) return "R$ " + fmtDots(brlCents / 100);
                return "R$ " + fmtDots(brlCents / 100) + "," + (brlCents % 100 < 10 ? "0" : "") + std::to_string(brlCents % 100);
            }
            const double raw = (static_cast<double>(brlCents) / 100.0) * fxRate;
            if (curCode == "JPY") {
                const int rounded = std::max(50, static_cast<int>(std::round(raw / 50.0)) * 50);
                return "~" + curSym + fmtDots(rounded);
            }
            if (curCode == "MXN") {
                const int rounded = std::max(5, static_cast<int>(std::round(raw / 5.0)) * 5);
                return "~" + curSym + fmtDots(rounded);
            }
            const int rounded = std::max(1, static_cast<int>(std::round(raw)));
            return "~" + curSym + fmtDots(rounded);
        };

        const char* hdrTitle = tcgText("Apoiar o PSBox");
        fonts.bold.draw(canvas, hdrTitle, panel.x + (panel.w - fonts.bold.measure(hdrTitle, 34)) / 2, panel.y + 34, 34, kGold);
        const char* sub = tcgText("Ajude a manter os servidores e o desenvolvimento do PSBox!");
        fonts.semibold.drawTruncated(canvas, sub,
                                     panel.x + std::max(40, (panel.w - fonts.semibold.measure(sub, 18)) / 2),
                                     panel.y + 82, 18, panel.w - 80, kTextSec);

        // 4 Quick Preset Cards (R$ 5 / R$ 10 [POPULAR] / R$ 25 / R$ 50)
        const auto* coin18 = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin18);
        if (!supportPilotCheckout_) {
            for (int i = 0; i < 4; ++i) {
                const int cents = kSupportPresetCents[static_cast<size_t>(i)];
                const ui::Rect pr = shiftRect(supportPresetRect(i));
                const bool selected = (supportAmountMinor_ == cents);
                const bool focused = (supportFocusItem_ == i) || (supportHoverBtn_ == 10 + i);
                if (selected || focused) {
                    canvas.fillRect({pr.x - 4, pr.y - 4, pr.w + 8, pr.h + 8},
                                    focused ? ui::rgba(250, 204, 21, 52) : ui::rgba(250, 204, 21, 28), 18);
                }
                canvas.fillRect(pr, selected ? ui::rgba(36, 46, 78, 248) : (focused ? ui::rgba(22, 34, 62, 242) : ui::rgba(11, 20, 40, 236)), 14);
                canvas.strokeRect(pr, focused ? ui::rgba(255, 245, 190) : (selected ? kGold : ui::rgba(216, 173, 78, 110)), (focused || selected) ? 3 : 1, 14);

                if (i == 1) {
                    const char* pop = tcgText("POPULAR");
                    const int pw = fonts.bold.measure(pop, 12) + 20;
                    const ui::Rect badge{pr.x + (pr.w - pw) / 2, pr.y - 12, pw, 22};
                    canvas.fillRect(badge, kGold, 11);
                    fonts.bold.draw(canvas, pop, badge.x + 10, fonts.bold.centeredY(badge.y, badge.h, 12), 12, ui::rgba(20, 14, 6));
                }

                const std::string price = fmtCleanLocal(cents);
                fonts.bold.draw(canvas, price, pr.x + (pr.w - fonts.bold.measure(price, 32)) / 2, pr.y + 32, 32, selected ? kGold : kCream);

                const std::string gTxt = "+" + fmtDots(cents);
                const int gTotalW = (coin18 ? 22 : 0) + fonts.bold.measure(gTxt, 20);
                const int gx = pr.x + (pr.w - gTotalW) / 2;
                if (coin18) canvas.drawImage(*coin18, gx, pr.y + 88);
                fonts.bold.draw(canvas, gTxt, gx + (coin18 ? 22 : 0), pr.y + 84, 20, kEmerald);

                const char* gUnit = "PSBox Gold";
                fonts.semibold.draw(canvas, gUnit, pr.x + (pr.w - fonts.semibold.measure(gUnit, 13)) / 2, pr.y + 114, 13, kTextSec);
            }

            // Custom Amount Stepper Row
            const char* customLbl = tcgText("Valor personalizado");
            fonts.semibold.draw(canvas, customLbl, panel.x + 42, panel.y + 294, 16, kBrass);
            drawButton(canvas, fonts, shiftRect(kSupportMinus), "−", supportFocusItem_ == 4 || supportHoverBtn_ == 0, kGold);
            const ui::Rect valBox{641 + dx, 556 + dy, 464, 56};
            canvas.fillRect(valBox, ui::rgba(8, 16, 32, 240), 12);
            canvas.strokeRect(valBox, ui::withAlpha(kBrass, 145), 1, 12);
            const std::string value = fmtCleanLocal(supportAmountMinor_) + "  •  " + fmtDots(supportAmountMinor_) + " PSBox Gold";
            fonts.bold.drawTruncated(canvas, value,
                                     valBox.x + std::max(14, (valBox.w - fonts.bold.measure(value, 22)) / 2),
                                     fonts.bold.centeredY(valBox.y, valBox.h, 22), 22, valBox.w - 24, kCream);
            drawButton(canvas, fonts, shiftRect(kSupportPlus), "+", supportFocusItem_ == 5 || supportHoverBtn_ == 1, kGold);
            const std::string stepLbl = "+" + fmtCleanLocal(kSupportSteps[supportStepIndex_]);
            drawButton(canvas, fonts, shiftRect(kSupportStep), stepLbl, supportFocusItem_ == 6 || supportHoverBtn_ == 2, kBrass);
        } else {
            const std::string pilotVal = fmtCleanLocal(100) + "  •  100 PSBox Gold";
            fonts.bold.draw(canvas, pilotVal, panel.x + (panel.w - fonts.bold.measure(pilotVal, 30)) / 2, panel.y + 260, 30, kGold);
        }

        // Bottom Plaque Actions
        online::drawOnlinePlaqueButton(canvas, fonts, shiftRect(kSupportCancel), online::OnlineArtId::PlaqueModalCancel,
                                       tcgText("Voltar"), supportFocusItem_ == 7 || supportHoverBtn_ == 3, kBrass, false, 18, menuAnimSec_);
        const auto status = !supportCheckoutEnabled_ ? tcgText("Checkout desativado") :
                            gold_ < 0 ? tcgText("Conta com pendência") :
                            supportLiveCheckout_ ? tcgText("Continuar para pagar") : tcgText("Checkout de teste");
        online::drawOnlinePlaqueButton(canvas, fonts, shiftRect(kSupportConfirm), online::OnlineArtId::PlaqueHeroIdle,
                                       status, supportFocusItem_ == 8 || supportHoverBtn_ == 4, kGold,
                                       !supportCheckoutEnabled_ || gold_ < 0, 19, menuAnimSec_,
                                       supportCheckoutEnabled_ && gold_ >= 0);
    }
}

void TcgUi::renderUnavailableModal(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    LobbyLayout LL{duelExpansion_, offloadHandToSecondScreen_};
    const bool isOnline = (unavailableModalKind_ == 2);
    const bool isNoLoftPlayers = (unavailableModalKind_ == 3);
    const ui::Color accent = isNoLoftPlayers ? kGold : (isOnline ? ui::rgba(168, 85, 247) : ui::rgba(148, 163, 184));

    canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 185));
    const ui::Rect box{kW / 2 - 390, 310, 780, 420};
    canvas.fillRect({box.x + 8, box.y + 12, box.w, box.h}, ui::rgba(0, 0, 0, 155), 22);
    canvas.fillRect(box, kPanel, 22);
    canvas.strokeRect(box, accent, 3, 22);

    const char* badge = isNoLoftPlayers ? loftText("SALA VAZIA") : tcgText("MODO INDISPONÍVEL");
    const int bw = fonts.bold.measure(badge, 14) + 28;
    const ui::Rect bp{kW / 2 - bw / 2, box.y + 28, bw, 30};
    canvas.fillRect(bp, ui::withAlpha(accent, 48), 15);
    canvas.strokeRect(bp, accent, 1, 15);
    fonts.bold.draw(canvas, badge, bp.x + 14, fonts.bold.centeredY(bp.y, bp.h, 14), 14, accent);

    const char* title = isNoLoftPlayers ? loftText("Nenhum outro jogador no Loft")
                                        : (isOnline ? tcgText("Duelo Online (P2P)") : tcgText("Duelo Local (2 Jogadores)"));
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 30)) / 2, box.y + 78, 30, kTextPrimary);

    std::string msg;
    if (isNoLoftPlayers) {
        msg = loftText("Não há nenhum outro jogador no seu Loft no momento. Crie uma sala multiplayer no menu do Loft e convide seus amigos para jogar Versus Local!");
    } else if (isOnline) {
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

    online::drawOnlinePlaqueButton(canvas, fonts, LL.unavailCloseBtn, online::OnlineArtId::PlaqueHeroIdle,
                                   tcgText("Entendido"), true, accent, false, 18, menuAnimSec_);
}

namespace {
struct AiDuelArtCache {
    bool loaded = false;
    ui::Image bg{};
    ui::Image tierPanel{};
    std::array<ui::Image, 4> crests{};
};

AiDuelArtCache& aiDuelArtCache() {
    static AiDuelArtCache cache;
    return cache;
}

const AiDuelArtCache& aiDuelArt() {
    auto& cache = aiDuelArtCache();
    if (!cache.loaded) {
        cache.loaded = true;
        auto loadOne = [](const char* rel, ui::Image& dst, int targetW = 0, int targetH = 0, bool forceOpaque = false) {
            std::string bytes;
            ui::Image tmp;
            if (fs::readFile(platform::assetDir() + "/" + rel, bytes) && ui::decodeImage(bytes, tmp)) {
                dst = (targetW > 0 && targetH > 0 && (tmp.w != targetW || tmp.h != targetH))
                          ? ui::coverResize(tmp, targetW, targetH)
                          : std::move(tmp);
                if (forceOpaque) dst.opaque = true;
            }
        };
        loadOne("loft/tcg/ai_duel/bg_ai_arena.jpg", cache.bg, 1920, 1080, true);
        loadOne("loft/tcg/ai_duel/panel_tier_card.jpg", cache.tierPanel, 438, 796, true);
        loadOne("loft/tcg/ai_duel/crest_apprentice.png", cache.crests[0], 144, 144);
        loadOne("loft/tcg/ai_duel/crest_knight.png", cache.crests[1], 144, 144);
        loadOne("loft/tcg/ai_duel/crest_archmage.png", cache.crests[2], 144, 144);
        loadOne("loft/tcg/ai_duel/crest_dragon.png", cache.crests[3], 144, 144);
    }
    return cache;
}
} // namespace

void TcgUi::renderAiTierSelect(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    AiTierSelectLayout AL{offloadHandToSecondScreen_};
    const auto& art = aiDuelArt();
    const ui::Color kCreamGold = ui::rgba(253, 241, 200);
    const ui::Color kWarmBrass = ui::rgba(216, 173, 78);

    // LAYER 0: Painted Ghibli Duelists' Guild Hall backdrop + atmospheric vignette
    if (art.bg.w > 0 && art.bg.h > 0) {
        canvas.drawImage(art.bg, 0, 0);
        canvas.fillRect({0, 0, kW, kH}, ui::rgba(7, 12, 26, 146));
    } else {
        canvas.gradientV({0, 0, kW, kH}, ui::rgba(8, 17, 34), ui::rgba(5, 10, 22));
    }
    canvas.gradientV({0, 0, kW, 130}, ui::rgba(4, 8, 18, 228), ui::rgba(4, 8, 18, 0));
    canvas.gradientV({0, kH - 130, kW, 130}, ui::rgba(4, 8, 18, 0), ui::rgba(4, 8, 18, 224));

    // LAYER 1: Subtle celestial astrolabe ring behind the 4 challenge banners
    online::renderAstrolabeStage(canvas, nowSec, kW / 2, 540, online::AstrolabeStageMode::Idle);

    // 1. Top Header Ribbon (matching Arena de Duelos Online)
    online::drawOnlinePlaqueButton(canvas, fonts, AL.backBtn, online::OnlineArtId::PlaqueBackSec,
                                   tcgText("VOLTAR"),
                                   aiTierHoverAction_ == 5, kWarmBrass, false, 14, nowSec);

    const int titleX = AL.compact43 ? (AL.backBtn.x + AL.backBtn.w + 26) : 244;
    canvas.fillRect({titleX - 18, 24, 1, 42}, ui::rgba(216, 173, 78, 115));
    fonts.bold.drawTruncated(canvas, tcgText("CRÔNICAS DO REINO"), titleX, 21, 12, 420, kWarmBrass);
    fonts.bold.drawTruncated(canvas, tcgText("ARENA DOS DESAFIANTES"), titleX, 39, 22, 480, kCreamGold);

    std::string activeDeckName = tcgText("Chama da Aurora");
    if (!profile_.decks.empty()) {
        const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
        activeDeckName = deckDisplayName(profile_.decks[static_cast<size_t>(dIdx)].name);
    }
    const ui::Rect deckPill = AL.compact43 ? ui::Rect{1070, 20, 368, 48} : ui::Rect{1184, 20, 456, 48};
    canvas.fillRect(deckPill, ui::rgba(10, 19, 38, 222), 24);
    canvas.strokeRect(deckPill, ui::rgba(216, 173, 78, 128), 1, 24);
    fonts.semibold.drawTruncated(canvas, std::string(tcgText("Grimório: ")) + activeDeckName,
                                 deckPill.x + 20, fonts.semibold.centeredY(deckPill.y, deckPill.h, 15),
                                 15, deckPill.w - 40, kCreamGold);

    const ui::Rect recordPill = AL.compact43 ? ui::Rect{1450, 20, 206, 48} : ui::Rect{1656, 20, 224, 48};
    canvas.fillRect(recordPill, ui::rgba(10, 19, 38, 222), 24);
    canvas.strokeRect(recordPill, ui::rgba(216, 173, 78, 128), 1, 24);
    const std::string recTxt = std::string(tcgText("V: ")) + std::to_string(profile_.wins) + tcgText("  •  D: ") + std::to_string(profile_.losses);
    fonts.semibold.drawTruncated(canvas, recTxt,
                                 recordPill.x + std::max(14, (recordPill.w - fonts.semibold.measure(recTxt, 15)) / 2),
                                 fonts.semibold.centeredY(recordPill.y, recordPill.h, 15),
                                 15, recordPill.w - 28, kTextSec);

    // 2. Subtle Challenge Guidance Ribbon + Practice Mode Plaque Button (no Gold mention)
    canvas.fillRect(AL.infoBanner, ui::rgba(9, 17, 34, 196), 24);
    canvas.strokeRect(AL.infoBanner, ui::rgba(216, 173, 78, 105), 1, 24);
    const char* ruleMsg = tcgText("Escolha o nível de desafio — um dos 3 duelistas da ordem será sorteado ao iniciar.");
    fonts.semibold.drawTruncated(canvas, ruleMsg, AL.infoBanner.x + 24,
                                 fonts.semibold.centeredY(AL.infoBanner.y, AL.infoBanner.h, 15),
                                 15, AL.infoBanner.w - 48, kCreamGold);

    online::drawOnlinePlaqueButton(canvas, fonts, AL.practiceBtn, online::OnlineArtId::PlaqueDockSec,
                                   tcgText("MODO PRÁTICA"),
                                   aiTierHoverAction_ == 4, kWarmBrass, false, 15, nowSec);

    // 3. Four Ornate Difficulty Banner Cards (zero Gold reward labels!)
    static constexpr const char* kTierNumerals[kAiTierCount] = {"ORDEM I", "ORDEM II", "ORDEM III", "ORDEM IV"};
    static constexpr const char* kTierDescriptions[kAiTierCount] = {
        "Decks equilibrados de entrada e IA direta. Ideal para dominar combos iniciais.",
        "Sinergias elementais ofensivas, equipamentos de forja e controle tático.",
        "Grimórios avançados com congelamento contínuo, ramp acelerado e ressurreição.",
        "Chefes míticos com cartas Lendárias Full-Art, combos letais e IA implacável."
    };

    for (int t = 0; t < kAiTierCount; ++t) {
        const auto tier = static_cast<TcgAiTier>(t);
        const bool focused = (selectedAiTier_ == tier);
        ui::Rect r = AL.tierCardRect(t);
        if (focused) r.y -= 10;
        const ui::Color tierCol = aiTierAccentColor(tier);

        // Deep drop shadow + golden focus aura
        canvas.fillRect({r.x + 7, r.y + 12, r.w, r.h}, ui::rgba(0, 0, 0, focused ? 175 : 130), 16);
        if (focused) {
            canvas.strokeRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, ui::withAlpha(tierCol, 120), 4, 18);
        }

        if (!AL.compact43 && art.tierPanel.w > 0 && art.tierPanel.h > 0) {
            canvas.drawImage(art.tierPanel, r.x, r.y);
            if (!focused) {
                canvas.fillRect(r, ui::rgba(6, 10, 22, 82), 12);
            }
        } else {
            canvas.fillRect(r, focused ? ui::rgba(19, 29, 50, 248) : ui::rgba(12, 18, 32, 238), 16);
            canvas.strokeRect(r, focused ? tierCol : ui::rgba(216, 173, 78, 115), focused ? 3 : 1, 16);
        }

        // Top order eyebrow centered (safely below ornate top brass arch)
        const std::string orderTxt = tcgText(kTierNumerals[t]);
        const int ordW = fonts.bold.measure(orderTxt, 13);
        fonts.bold.draw(canvas, orderTxt, r.x + (r.w - ordW) / 2, r.y + 52, 13, tierCol);

        // Tier title centered
        const std::string tierName = aiTierFullName(tier);
        const int nameW = std::min(r.w - 68, fonts.bold.measure(tierName, 25));
        fonts.bold.drawTruncated(canvas, tierName, r.x + (r.w - nameW) / 2, r.y + 74, 25, r.w - 68,
                                 focused ? kCreamGold : kTextPrimary);

        // Subtle brass divider
        canvas.fillRect({r.x + 68, r.y + 114, r.w - 136, 1}, ui::rgba(216, 173, 78, focused ? 175 : 95));

        // PixelLab Hand-Painted Rank Crest Medallion (centered with gentle elemental halo)
        const float cx = static_cast<float>(r.x + r.w / 2);
        const float cy = static_cast<float>(r.y + 210);
        canvas.fillCircle(cx, cy, focused ? 84.0f : 74.0f, ui::withAlpha(tierCol, focused ? 46 : 22));
        canvas.fillCircle(cx, cy, focused ? 68.0f : 60.0f, ui::rgba(7, 13, 28, 185));
        const auto& crest = art.crests[static_cast<size_t>(t)];
        if (crest.w > 0 && crest.h > 0) {
            canvas.drawImage(crest, static_cast<int>(cx) - crest.w / 2, static_cast<int>(cy) - crest.h / 2);
        }

        // Pool of 3 secret duelists of this tier (names + elemental gems)
        const char* poolHdr = tcgText("DESAFIANTES DESTA ORDEM");
        const int phW = fonts.bold.measure(poolHdr, 12);
        fonts.bold.draw(canvas, poolHdr, r.x + (r.w - phW) / 2, r.y + 314, 12, kWarmBrass);

        for (int k = 0; k < 3; ++k) {
            const auto& poolOpp = TcgCatalog::aiOpponent(t * 3 + k);
            const auto pev = elementVisual(poolOpp.primaryElement);
            const ui::Rect rowR{r.x + 42, r.y + 340 + k * 42, r.w - 84, 34};
            canvas.fillRect(rowR, ui::rgba(8, 15, 30, 188), 10);
            canvas.strokeRect(rowR, ui::withAlpha(pev.color, focused ? 130 : 75), 1, 10);
            canvas.fillCircle(static_cast<float>(rowR.x + 18), static_cast<float>(rowR.y + 17), 6.0f, pev.color);
            fonts.semibold.drawTruncated(canvas, tcgText(poolOpp.name),
                                         rowR.x + 34, fonts.semibold.centeredY(rowR.y, rowR.h, 14),
                                         14, rowR.w - 46, kTextPrimary);
        }

        // Clean tactical description directly on the midnight tapestry
        int dy = r.y + 490;
        for (const auto& line : fonts.regular.wrap(tcgText(kTierDescriptions[t]), 15, r.w - 88, 4)) {
            const int lw = fonts.regular.measure(line, 15);
            fonts.regular.draw(canvas, line, r.x + (r.w - lw) / 2, dy, 15, ui::rgba(216, 224, 238));
            dy += 24;
        }

        const char* dynNote = tcgText("• Oponente e baralho sorteados a cada duelo");
        const int dnW = std::min(r.w - 72, fonts.semibold.measure(dynNote, 13));
        fonts.semibold.drawTruncated(canvas, dynNote, r.x + (r.w - dnW) / 2, r.y + 626, 13, r.w - 72, kEmerald);

        // Sculpted Hero / Secondary CTA Plaque at bottom of card
        ui::Rect btnR = AL.tierStartBtn(t);
        if (focused) btnR.y -= 10;
        const std::string btnLbl = focused
                                       ? std::string(tcgText("INICIAR DUELO"))
                                       : std::string(tcgText("SELECIONAR"));
        online::drawOnlinePlaqueButton(
            canvas, fonts, btnR,
            focused ? online::OnlineArtId::PlaqueHeroIdle : online::OnlineArtId::PlaqueDockSec,
            btnLbl, focused || aiTierHoverAction_ == t,
            focused ? tierCol : kWarmBrass, false, focused ? 17 : 15, nowSec, focused);
    }
}

void TcgUi::renderOpponentSelect(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    OpponentSelectLayout OL{offloadHandToSecondScreen_};

    // 1. Top Header Bar (Practice Mode — 0 Gold)
    canvas.fillRect({0, 0, kW, 84}, ui::rgba(10, 16, 30, 238));
    canvas.fillRect({0, 84, kW, 2}, ui::rgba(56, 189, 248, 125));
    fonts.bold.drawTruncated(canvas, tcgText("MODO PRÁTICA — ESCOLHER OPONENTE (0 GOLD)"),
                             OL.compact43 ? 264 : 40, 24, OL.compact43 ? 22 : 26, OL.compact43 ? 760 : 960, kBorderFocus);

    std::string activeDeckName = tcgText("Chama da Aurora");
    if (!profile_.decks.empty()) {
        const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
        activeDeckName = deckDisplayName(profile_.decks[static_cast<size_t>(dIdx)].name);
    }
    const ui::Rect deckPill = OL.compact43 ? ui::Rect{1060, 20, 380, 44} : ui::Rect{1204, 20, 444, 44};
    canvas.fillRect(deckPill, ui::rgba(18, 26, 44, 235), 10);
    canvas.strokeRect(deckPill, kBorderMuted, 1, 10);
    fonts.semibold.drawTruncated(canvas, std::string(tcgText("Deck: ")) + activeDeckName,
                                 deckPill.x + 16, fonts.semibold.centeredY(deckPill.y, deckPill.h, 16),
                                 16, deckPill.w - 32, kTextPrimary);

    const ui::Rect recordPill = OL.compact43 ? ui::Rect{1452, 20, 204, 44} : ui::Rect{1662, 20, 218, 44};
    canvas.fillRect(recordPill, ui::rgba(18, 26, 44, 235), 10);
    canvas.strokeRect(recordPill, kBorderMuted, 1, 10);
    const std::string recTxt = std::string(tcgText("V: ")) + std::to_string(profile_.wins) + tcgText("  •  D: ") + std::to_string(profile_.losses);
    fonts.semibold.drawTruncated(canvas, recTxt,
                                 recordPill.x + (recordPill.w - fonts.semibold.measure(recTxt, 16)) / 2,
                                 fonts.semibold.centeredY(recordPill.y, recordPill.h, 16),
                                 16, recordPill.w - 20, kTextSec);

    // 2. Tier Filter Tabs (0 = All, 1..4 = Apprentice..Grandmaster — strictly 0 Gold Practice labels!)
    for (int t = 0; t <= kAiTierCount; ++t) {
        const ui::Rect tr = OL.tierTab(t);
        const bool active = (opponentTierFilter_ == t);
        std::string label;
        ui::Color accent = kBorderFocus;
        if (t == 0) {
            label = std::string(tcgText("Todos")) + " (" + std::to_string(kAiOpponentCount) + ")";
        } else {
            const auto tier = static_cast<TcgAiTier>(t - 1);
            accent = aiTierAccentColor(tier);
            label = aiTierLabel(tier);
        }
        drawButton(canvas, fonts, tr, label, active, accent, false, 16);
    }

    const ui::Rect infoPill{OL.inspector.x, 98, OL.inspector.w, 48};
    canvas.fillRect(infoPill, ui::rgba(15, 23, 42, 225), 12);
    canvas.strokeRect(infoPill, kBorderFocus, 1, 12);
    const std::string filterHint = tcgText("Modo Prática • Escolha qualquer duelista para treinar");
    fonts.semibold.drawTruncated(canvas, filterHint,
                                 infoPill.x + std::max(14, (infoPill.w - fonts.semibold.measure(filterHint, 15)) / 2),
                                 fonts.semibold.centeredY(infoPill.y, infoPill.h, 15),
                                 15, infoPill.w - 28, kBorderFocus);

    // 3. Scrollable 3x2 Opponent Gallery Grid
    const auto opps = buildFilteredOpponentIndices();
    const int focusIdx = opps.empty() ? 0 : std::clamp(opponentFocusIdx_, 0, static_cast<int>(opps.size()) - 1);
    const int totalRows = (static_cast<int>(opps.size()) + OpponentSelectLayout::kCols - 1) / OpponentSelectLayout::kCols;
    const int maxScroll = std::max(0, totalRows - OpponentSelectLayout::kVisRows);
    const int scrollRow = std::clamp(opponentScrollRow_, 0, maxScroll);

    for (int vr = 0; vr < OpponentSelectLayout::kVisRows; ++vr) {
        for (int vc = 0; vc < OpponentSelectLayout::kCols; ++vc) {
            const int idx = (scrollRow + vr) * OpponentSelectLayout::kCols + vc;
            if (idx < 0 || idx >= static_cast<int>(opps.size())) continue;
            const auto& opp = TcgCatalog::aiOpponent(opps[static_cast<size_t>(idx)]);
            const bool focused = (idx == focusIdx);
            const ui::Rect r = OL.cardRect(vc, vr);
            const auto ev1 = elementVisual(opp.primaryElement);
            const auto ev2 = elementVisual(opp.secondaryElement);
            const ui::Color tierCol = aiTierAccentColor(opp.tier);

            canvas.fillRect({r.x + 4, r.y + 6, r.w, r.h}, ui::rgba(0, 0, 0, 120), 16);
            canvas.fillRect(r, focused ? ui::rgba(19, 28, 48, 250) : ui::rgba(12, 18, 32, 244), 16);
            canvas.gradientH({r.x + 2, r.y + 2, r.w - 4, 86},
                             ui::withAlpha(ev1.mid, focused ? 155 : 105),
                             ui::withAlpha(ev2.dark, focused ? 145 : 95));
            canvas.strokeRect(r, focused ? tierCol : kBorderMuted, focused ? 3 : 1, 16);

            // Top badges: Tier left, Prática · 0 Gold right
            const ui::Rect tierPill{r.x + 14, r.y + 12, 152, 28};
            canvas.fillRect(tierPill, ui::rgba(9, 14, 26, 225), 8);
            canvas.strokeRect(tierPill, tierCol, 1, 8);
            fonts.bold.drawTruncated(canvas, aiTierLabel(opp.tier), tierPill.x + 10,
                                     fonts.bold.centeredY(tierPill.y, tierPill.h, 13),
                                     13, tierPill.w - 20, tierCol);

            const char* rewardBadge = tcgText("Prática · 0 Gold");
            const ui::Rect rewPill{r.x + r.w - 170, r.y + 12, 156, 28};
            canvas.fillRect(rewPill, ui::rgba(14, 24, 42, 235), 8);
            canvas.strokeRect(rewPill, kBorderFocus, 1, 8);
            fonts.bold.drawTruncated(canvas, rewardBadge,
                                     rewPill.x + std::max(8, (rewPill.w - fonts.bold.measure(rewardBadge, 13)) / 2),
                                     fonts.bold.centeredY(rewPill.y, rewPill.h, 13),
                                     13, rewPill.w - 16, kBorderFocus);

            // Miniature signature card preview
            const ui::Rect miniRect{r.x + 16, r.y + 52, 126, 180};
            if (const TcgCardDef* iconDef = cat.findCard(opp.iconCardId)) {
                TcgCardRenderOptions opt{};
                opt.compact = true;
                opt.fullArt = opp.iconFullArt && !iconDef->isBasicEnergy() && iconDef->hasFullArt;
                opt.foil = !opt.fullArt && opp.tier >= TcgAiTier::Knight;
                opt.focused = focused;
                drawTcgCard(canvas, fonts, cat, *iconDef, miniRect, nowSec, opt);
            }

            // Duelist Identity & Archetype
            const int tx = r.x + 156;
            const int tw = r.w - 170;
            fonts.bold.drawTruncated(canvas, tcgText(opp.name), tx, r.y + 54, 24, tw, kTextPrimary);
            fonts.semibold.drawTruncated(canvas, tcgText(opp.title), tx, r.y + 86, 15, tw, kTextSec);

            std::string elemLine = ev1.name;
            if (opp.secondaryElement != opp.primaryElement) {
                elemLine += std::string(" + ") + ev2.name;
            }
            const ui::Rect elemBadge{tx, r.y + 116, tw, 26};
            canvas.fillRect(elemBadge, ui::rgba(15, 23, 42, 220), 7);
            canvas.strokeRect(elemBadge, ev1.color, 1, 7);
            fonts.semibold.drawTruncated(canvas, elemLine, elemBadge.x + 10,
                                         fonts.semibold.centeredY(elemBadge.y, elemBadge.h, 13),
                                         13, elemBadge.w - 20, ev1.light);

            fonts.semibold.drawTruncated(canvas, tcgText("Deck Temático:"), tx, r.y + 156, 13, tw, kTextDim);
            fonts.bold.drawTruncated(canvas, tcgText(opp.archetype), tx, r.y + 176, 16, tw, kGold);

            // Tactical summary box
            const ui::Rect descBox{r.x + 14, r.y + 246, r.w - 28, 140};
            canvas.fillRect(descBox, ui::rgba(8, 13, 24, 225), 10);
            canvas.strokeRect(descBox, ui::rgba(51, 65, 88, 150), 1, 10);
            int dy = descBox.y + 12;
            for (const auto& line : fonts.regular.wrap(tcgText(opp.description), 14, descBox.w - 24, 3)) {
                fonts.regular.draw(canvas, line, descBox.x + 12, dy, 14, kTextSec);
                dy += 21;
            }
            fonts.semibold.drawTruncated(canvas, tcgText("• Variações dinâmicas (30 cartas)"),
                                         descBox.x + 12, descBox.y + descBox.h - 28, 13, descBox.w - 24, kEmerald);
        }
    }

    // Scrollbar when more than 2 rows exist
    if (totalRows > OpponentSelectLayout::kVisRows) {
        canvas.fillRect(OL.scrollTrack, ui::rgba(15, 23, 42, 220), 5);
        const int thumbH = std::max(64, (OL.scrollTrack.h * OpponentSelectLayout::kVisRows) / totalRows);
        const int thumbY = OL.scrollTrack.y + ((OL.scrollTrack.h - thumbH) * scrollRow) / std::max(1, maxScroll);
        canvas.fillRect({OL.scrollTrack.x, thumbY, OL.scrollTrack.w, thumbH}, kBorderFocus, 5);
    }

    // 4. Right Matchup Inspector Panel
    canvas.fillRect(OL.inspector, kPanel, 18);
    canvas.strokeRect(OL.inspector, kBorderMuted, 2, 18);
    if (!opps.empty()) {
        const auto& opp = TcgCatalog::aiOpponent(opps[static_cast<size_t>(focusIdx)]);
        const ui::Color tierCol = aiTierAccentColor(opp.tier);
        const auto ev1 = elementVisual(opp.primaryElement);
        const auto ev2 = elementVisual(opp.secondaryElement);

        if (const TcgCardDef* iconDef = cat.findCard(opp.iconCardId)) {
            TcgCardRenderOptions io{};
            io.fullArt = opp.iconFullArt && !iconDef->isBasicEnergy() && iconDef->hasFullArt;
            io.foil = !io.fullArt && opp.tier >= TcgAiTier::Knight;
            drawTcgCard(canvas, fonts, cat, *iconDef, OL.inspCard, nowSec, io);

            canvas.fillRect(OL.zoomTag, ui::rgba(12, 19, 34, 235), 7);
            canvas.strokeRect(OL.zoomTag, kBorderFocus, 1, 7);
            const std::string zLbl = ui::formatPromptText(tcgText("[R3] Zoom"));
            fonts.bold.drawTruncated(canvas, zLbl,
                                     OL.zoomTag.x + std::max(6, (OL.zoomTag.w - fonts.bold.measure(zLbl, 11)) / 2),
                                     fonts.bold.centeredY(OL.zoomTag.y, OL.zoomTag.h, 11),
                                     11, OL.zoomTag.w - 12, kBorderFocus);
        }

        const int ix = 1554;
        const int iw = OL.inspector.x + OL.inspector.w - 22 - ix;
        fonts.bold.drawTruncated(canvas, aiTierFullName(opp.tier), ix, 184, 15, iw - 106, tierCol);
        fonts.bold.drawTruncated(canvas, tcgText(opp.name), ix, 218, 30, iw, kTextPrimary);
        fonts.semibold.drawTruncated(canvas, tcgText(opp.title), ix, 258, 17, iw, kTextSec);

        const ui::Rect rewBox{ix, 294, iw, 54};
        canvas.fillRect(rewBox, ui::rgba(14, 24, 42, 235), 12);
        canvas.strokeRect(rewBox, kBorderFocus, 1, 12);
        const char* rewLine = tcgText("Prática · 0 Gold");
        fonts.bold.drawTruncated(canvas, rewLine, rewBox.x + 14,
                                 fonts.bold.centeredY(rewBox.y, rewBox.h, 18),
                                 18, rewBox.w - 28, kBorderFocus);

        std::string elemFull = ev1.name;
        if (opp.secondaryElement != opp.primaryElement) elemFull += std::string(" • ") + ev2.name;
        fonts.semibold.drawTruncated(canvas, std::string(tcgText("Elementos: ")) + elemFull, ix, 366, 15, iw, ev1.light);
        fonts.semibold.drawTruncated(canvas, tcgText("Arquétipo Dinâmico:"), ix, 398, 14, iw, kTextDim);
        fonts.bold.drawTruncated(canvas, tcgText(opp.archetype), ix, 420, 18, iw, kEmerald);

        // Strategy & Signature Cards section
        const int sx = OL.inspector.x + 24;
        const int sw = OL.inspector.w - 48;
        canvas.fillRect({sx, 498, sw, 1}, ui::rgba(71, 85, 105, 140));
        fonts.bold.drawTruncated(canvas, tcgText("ESTRATÉGIA DO OPONENTE"), sx, 514, 15, sw, kGold);
        int sy = 540;
        for (const auto& line : fonts.regular.wrap(tcgText(opp.description), 16, sw, 3)) {
            fonts.regular.draw(canvas, line, sx, sy, 16, kTextPrimary);
            sy += 23;
        }

        fonts.bold.drawTruncated(canvas, tcgText("CARTAS-CHAVE & MÓDULOS SINÉRGICOS"), sx, 622, 15, sw, kBorderFocus);
        int cy = 650;
        for (const char* sigId : opp.signatureCardIds) {
            if (!sigId || !sigId[0]) continue;
            const TcgCardDef* sdef = cat.findCard(sigId);
            if (!sdef) continue;
            const auto sev = elementVisual(sdef->element);
            const auto srv = rarityVisual(sdef->rarity);
            const ui::Rect rowBox{sx, cy, sw, 34};
            canvas.fillRect(rowBox, ui::rgba(10, 16, 30, 225), 8);
            canvas.strokeRect(rowBox, ui::withAlpha(srv.border, 155), 1, 8);
            canvas.fillCircle(static_cast<float>(rowBox.x + 16), static_cast<float>(rowBox.y + 17), 6.0f, sev.color);
            fonts.semibold.drawTruncated(canvas, sdef->name, rowBox.x + 30,
                                         fonts.semibold.centeredY(rowBox.y, rowBox.h, 15),
                                         15, rowBox.w - 128, kTextPrimary);
            fonts.bold.drawTruncated(canvas, srv.name, rowBox.x + rowBox.w - 92,
                                     fonts.bold.centeredY(rowBox.y, rowBox.h, 13),
                                     13, 82, srv.border);
            cy += 40;
        }

        int ny = 778;
        for (const auto& line : fonts.regular.wrap(
                 tcgText("O baralho deste oponente alterna pacotes táticos a cada partida usando a seed do duelo."),
                 14, sw, 2)) {
            fonts.regular.draw(canvas, line, sx, ny, 14, kTextSec);
            ny += 20;
        }

        const std::string duelLbl = std::string(tcgText("Praticar contra ")) + tcgText(opp.name);
        drawButton(canvas, fonts, OL.startBtn, duelLbl, opponentHoverAction_ <= 0, kEmerald, false, 19);
        drawButton(canvas, fonts, OL.randomBtn, tcgText("Oponente Aleatório"), opponentHoverAction_ == 1, kBorderFocus, false, 18);
    }

    // 5. Back Button
    drawButton(canvas, fonts, OL.backBtn, tcgText("Voltar"), opponentHoverAction_ == 2, kBorderFocus, false, 18);
}

void TcgUi::renderBoosterShop(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const auto& bal = cat.balance();
    BoosterLayout BL{offloadHandToSecondScreen_};

    // Determine inner pack rarity aura color for opening spectacle
    ui::Color packRarityGlow = kGold;
    for (const auto& p : lastPack_) {
        if (p.rarity == TcgRarity::Legendary || p.fullArt) { packRarityGlow = kGold; break; }
        if (p.rarity == TcgRarity::Epic) packRarityGlow = ui::rgba(192, 132, 252);
        else if ((p.rarity == TcgRarity::Rare || p.foil) && packRarityGlow == kGold) packRarityGlow = kBorderFocus;
    }

    if (boosterPhase_ == BoosterPhase::Idle) {
        canvas.fillRect({0, 0, kW, 88}, ui::rgba(10, 16, 30, 235));
        canvas.fillRect({0, 88, kW, 2}, ui::rgba(250, 204, 21, 100));
        fonts.bold.draw(canvas, tcgText("LOJA DE BOOSTERS — SET #01: ") + bal.setName, BL.compact43 ? 274 : 54, 26, 28, kGold);
        const std::string pStr = tcgText("Pacotes Abertos: ") + std::to_string(profile_.packsOpened);
        const int pw = fonts.semibold.measure(pStr, 17);
        fonts.semibold.draw(canvas, pStr, (BL.compact43 ? 1646 : kW - 260) - pw, 33, 17, kTextSec);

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

        using ui::Str;
        if (BL.compact43) {
            drawLobbyArt(canvas, 18, {240, 0, 1440, kH});
            canvas.fillRect({240, 0, 1440, kH}, ui::rgba(10, 8, 16, 72));
            const ui::Rect statsCard{856, 560, 800, 412};
            canvas.fillRect(statsCard, ui::rgba(14, 18, 30, 232), 14);
            canvas.strokeRect(statsCard, ui::rgba(250, 204, 21, 145), 2, 14);
            const auto cream = ui::rgba(255, 246, 214);
            constexpr Str elements[] = {Str::TcgFire, Str::TcgFrost, Str::TcgNature, Str::TcgLight, Str::TcgShadow};
            constexpr Str rarities[] = {Str::TcgCommon, Str::TcgUncommon, Str::TcgRare, Str::TcgEpic, Str::TcgLegendary};
            fonts.bold.drawTruncated(canvas, ui::tr(Str::TcgCollection), 888, 586, 24, 340, kGold);
            fonts.bold.drawTruncated(canvas, ui::tr(Str::TcgOdds), 1284, 586, 24, 340, kGold);
            int ownedInSet = 0;
            for (int count : elemOwned) ownedInSet += count;
            fonts.bold.draw(canvas, std::to_string(ownedInSet) + "/" + std::to_string(totalCatalogCards),
                            888, 624, 32, cream);
            auto bookRow = [&](int x, int y, Str label, const std::string& value) {
                const int valueWidth = fonts.semibold.measure(value, 20);
                fonts.regular.drawTruncated(canvas, ui::tr(label), x, y, 20, 340 - valueWidth - 10, kTextPrimary);
                fonts.semibold.draw(canvas, value, x + 340 - valueWidth, y, 20, cream);
            };
            for (int i = 0; i < kElementCount; ++i)
                bookRow(888, 686 + i * 50, elements[i], std::to_string(elemOwned[i]) + "/" + std::to_string(elemTotal[i]));
            double totalWeight = 0;
            for (double weight : bal.rarityProbPct) totalWeight += std::max(0.0, weight);
            for (int i = 0; i < kRarityCount; ++i) {
                const double pct = totalWeight > 0 ? 100 * std::max(0.0, bal.rarityProbPct[i]) / totalWeight
                                                    : (i == 0 ? 100.0 : 0.0);
                auto rate = fmtPct(pct);
                if (ui::language() != ui::Language::English) std::replace(rate.begin(), rate.end(), '.', ',');
                bookRow(1284, 656 + i * 56, rarities[i], rate);
            }
        } else {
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
        }

        auto pack = BL.packIdle;
        pack.y += static_cast<int>(std::sin(nowSec * 2.1f) * 7.0f) - 14;
        if (auto image = loadBoosterPackArt(cat, bal.setCode, pack.w, pack.h))
            canvas.drawImage(*image, pack.x, pack.y);

        const auto plaque = ui::rgba(29, 24, 27, 247);
        if (BL.compact43) {
            canvas.fillRect({264, 18, 286, 54}, plaque, 12);
            fonts.bold.draw(canvas, ui::tr(Str::TcgBoosters), 282, 30, 28, kTextPrimary);
            canvas.fillRect({562, 22, 224, 46}, plaque, 12);
            fonts.semibold.drawTruncated(canvas, ui::trf(Str::TcgOpened, std::to_string(profile_.packsOpened)),
                                         580, 34, 18, 190, kGold);
            drawLobbyArt(canvas, 16, {264, 148, 560, 186});
        } else {
            canvas.fillRect({29, 19, 318, 64}, plaque, 12);
            fonts.bold.draw(canvas, ui::tr(Str::TcgBoosters), 49, 36, 31, kTextPrimary);
            drawLobbyArt(canvas, 16, {kW / 2 - 333, 10, 666, 222});
            canvas.fillRect({1570, 71, 318, 42}, plaque, 12);
            fonts.semibold.drawTruncated(canvas, ui::trf(Str::TcgOpened, std::to_string(profile_.packsOpened)),
                                         1590, 81, 18, 278, kTextPrimary);
        }

        // Weekly Showcase ("Vitrine Semanal"): 3 rotating non-energy cards (Common 35G, Uncommon 90G, Rare 250G)
        const auto shop = currentWeeklyShop();
        const int64_t nowEpoch = weeklyClockOverrideSec_ > 0
                                     ? weeklyClockOverrideSec_
                                     : static_cast<int64_t>(std::time(nullptr));
        const int64_t remSec = std::max<int64_t>(0, shop.renewsAt - nowEpoch);
        std::string renewTime;
        if (remSec >= 86400) {
            const int64_t d = remSec / 86400;
            const int64_t h = (remSec % 86400) / 3600;
            renewTime = std::to_string(d) + "d " + (h < 10 ? "0" : "") + std::to_string(h) + "h";
        } else {
            const int64_t h = remSec / 3600;
            const int64_t m = (remSec % 3600) / 60;
            renewTime = std::to_string(h) + "h " + (m < 10 ? "0" : "") + std::to_string(m) + "m";
        }

        const auto themeEv = elementVisual(shop.themeElement);
        const ui::Color themeAccent = shop.themeAllElements ? kGold : themeEv.color;
        const bool anyWeeklyFocused = (boosterFocusBtn_ >= 2 && boosterFocusBtn_ < 2 + kWeeklyShopSlotCount);

        canvas.fillRect(BL.weeklyPanel, ui::rgba(14, 18, 30, 238), 14);
        canvas.fillRect({BL.weeklyPanel.x + 2, BL.weeklyPanel.y + 2, BL.weeklyPanel.w - 4, 54},
                        ui::withAlpha(shop.themeAllElements ? ui::rgba(120, 83, 18) : themeEv.dark, 155), 12);
        canvas.strokeRect(BL.weeklyPanel, anyWeeklyFocused ? themeAccent : ui::withAlpha(themeAccent, 155),
                          anyWeeklyFocused ? 2 : 1, 14);

        // Header emblem + collection title + renewal countdown pill
        const int badgeCx = BL.weeklyPanel.x + 28;
        const int badgeCy = BL.weeklyPanel.y + 29;
        if (shop.themeAllElements) {
            canvas.fillCircle(static_cast<float>(badgeCx), static_cast<float>(badgeCy), 15.0f, ui::rgba(38, 28, 12, 240));
            canvas.strokeCircle(static_cast<float>(badgeCx), static_cast<float>(badgeCy), 15.0f, 2.0f, kGold);
            fonts.bold.draw(canvas, "★", badgeCx - 7, fonts.bold.centeredY(badgeCy - 15, 30, 15), 15, kGold);
        } else {
            drawElementHexBadge(canvas, fonts, badgeCx, badgeCy, 15, shop.themeElement, "");
        }

        const std::string eyebrow = std::string(tcgText("VITRINE SEMANAL")) + "  •  " + shop.setId;
        fonts.bold.drawTruncated(canvas, eyebrow, BL.weeklyPanel.x + 52, BL.weeklyPanel.y + 10, 11, 314, kGold);
        fonts.bold.drawTruncated(canvas, shop.themeTitle, BL.weeklyPanel.x + 52, BL.weeklyPanel.y + 26, 18, 314, kTextPrimary);

        const ui::Rect renewPill{BL.weeklyPanel.x + BL.weeklyPanel.w - 178, BL.weeklyPanel.y + 13, 164, 30};
        canvas.fillRect(renewPill, ui::rgba(8, 12, 22, 220), 9);
        canvas.strokeRect(renewPill, ui::withAlpha(themeAccent, 130), 1, 9);
        const std::string renewLbl = std::string(tcgText("Renova em ")) + renewTime;
        const int rw = fonts.semibold.measure(renewLbl, 12);
        fonts.semibold.drawTruncated(canvas, renewLbl,
                                     renewPill.x + std::max(8, (renewPill.w - rw) / 2),
                                     fonts.semibold.centeredY(renewPill.y, renewPill.h, 12),
                                     12, renewPill.w - 14, kTextPrimary);

        canvas.fillRect({BL.weeklyPanel.x + 16, BL.weeklyPanel.y + 56, BL.weeklyPanel.w - 32, 1},
                        ui::rgba(255, 255, 255, 26));

        constexpr Str slotRarityLabels[kWeeklyShopSlotCount] = {Str::TcgCommon, Str::TcgUncommon, Str::TcgRare};
        const ui::Color slotRarityColors[kWeeklyShopSlotCount] = {
            ui::rgba(203, 213, 225), // Common (Silver/Slate)
            ui::rgba(52, 211, 153),  // Uncommon (Emerald)
            ui::rgba(56, 189, 248)   // Rare (Sky Cyan)
        };

        for (int s = 0; s < kWeeklyShopSlotCount; ++s) {
            const auto& item = shop.items[static_cast<size_t>(s)];
            const bool slotFocused = (boosterFocusBtn_ == 2 + s);
            const ui::Color rCol = slotRarityColors[s];
            const ui::Rect baseCardR = BL.weeklyCard(s);
            const ui::Rect cardR{baseCardR.x, baseCardR.y - (slotFocused ? 4 : 0), baseCardR.w, baseCardR.h};
            const ui::Rect tierBar{baseCardR.x, baseCardR.y - 26, baseCardR.w, 22};

            // Rarity tier pill + owned count above card
            canvas.fillRect(tierBar, ui::rgba(19, 26, 42, 225), 6);
            canvas.strokeRect(tierBar, ui::withAlpha(rCol, slotFocused ? 220 : 110), 1, 6);
            canvas.fillCircle(static_cast<float>(tierBar.x + 10), static_cast<float>(tierBar.y + tierBar.h / 2), 4.0f, rCol);
            const int ownedCnt = cat.ownedTotalForCardId(profile_, item.cardId);
            const std::string ownStr = ownedCnt > 0 ? ("x" + std::to_string(ownedCnt)) : "";
            const int ownW = ownStr.empty() ? 0 : fonts.bold.measure(ownStr, 11);
            fonts.bold.drawTruncated(canvas, ui::tr(slotRarityLabels[s]),
                                     tierBar.x + 19, fonts.bold.centeredY(tierBar.y, tierBar.h, 11),
                                     11, tierBar.w - 26 - ownW, rCol);
            if (!ownStr.empty()) {
                fonts.bold.draw(canvas, ownStr, tierBar.x + tierBar.w - ownW - 7,
                                fonts.bold.centeredY(tierBar.y, tierBar.h, 11), 11, kTextSec);
            }

            if (const TcgCardDef* def = cat.findCard(item.cardId)) {
                TcgCardRenderOptions opt{};
                opt.foil = false;
                opt.fullArt = false;
                opt.compact = true;
                opt.focused = slotFocused;
                opt.dimmed = item.bought;
                drawTcgCard(canvas, fonts, cat, *def, cardR, nowSec, opt);
            }

            if (item.bought) {
                const ui::Rect ribbon{cardR.x + 10, cardR.y + cardR.h / 2 - 16, cardR.w - 20, 32};
                canvas.fillRect(ribbon, ui::rgba(6, 38, 28, 232), 8);
                canvas.strokeRect(ribbon, kEmerald, 1, 8);
                const std::string acq = std::string("✓ ") + tcgText("ADQUIRIDA");
                const int aw = fonts.bold.measure(acq, 12);
                fonts.bold.drawTruncated(canvas, acq,
                                         ribbon.x + std::max(6, (ribbon.w - aw) / 2),
                                         fonts.bold.centeredY(ribbon.y, ribbon.h, 12),
                                         12, ribbon.w - 12, kEmerald);
            } else if (slotFocused) {
                canvas.strokeRect({cardR.x - 3, cardR.y - 3, cardR.w + 6, cardR.h + 6}, ui::rgba(253, 224, 71), 2, 10);
            }

            // Sculpted Buy / Owned plaque button below weekly card (unified with project visual identity!)
            const ui::Rect buyR = BL.weeklyBuyBtn(s);
            if (item.bought) {
                const std::string bTxt = std::string("✓ ") + tcgText("Adquirida");
                online::drawOnlinePlaqueButton(canvas, fonts, buyR, online::OnlineArtId::PlaqueTabLocked,
                                               bTxt, slotFocused, kEmerald, true, 13, nowSec);
            } else {
                const bool canAfford = (gold_ >= item.priceGold);
                const std::string pTxt = fmtDots(item.priceGold) + tcgText(" Gold");
                online::drawOnlinePlaqueButton(canvas, fonts, buyR,
                                               canAfford ? online::OnlineArtId::PlaqueHeroIdle : online::OnlineArtId::PlaqueTabLocked,
                                               pTxt, slotFocused, canAfford ? kGold : kBorderMuted, !canAfford, 14, nowSec, false,
                                               online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin18));
            }
        }

        const std::string wkHint = tcgText("Limite: 1 cópia por semana");
        const int hw = fonts.semibold.measure(wkHint, 12);
        fonts.semibold.drawTruncated(canvas, wkHint,
                                     BL.weeklyPanel.x + std::max(14, (BL.weeklyPanel.w - hw) / 2),
                                     BL.weeklyPanel.y + BL.weeklyPanel.h - 24,
                                     12, BL.weeklyPanel.w - 28, kTextSec);

        online::drawOnlinePlaqueButton(canvas, fonts, BL.backBtn, online::OnlineArtId::PlaqueBackSec,
                                       ui::tr(Str::Back), boosterFocusBtn_ == 1, kBorderFocus, false, 17, nowSec);
        online::drawOnlinePlaqueButton(canvas, fonts, BL.buyBtn, online::OnlineArtId::PlaqueHeroIdle,
                                       ui::trf(Str::TcgBuyPack, std::to_string(bal.cardsPerPack), fmtDots(bal.boosterPriceGold)),
                                       boosterFocusBtn_ == 0, kGold, gold_ < bal.boosterPriceGold, 19, nowSec, true);
        return;
    }

    // Dedicated Celestial Pack Opening Stage (Pokémon TCG Pocket inspired — NEVER shows Booster Shop!)
    drawOnlineLobbyBackground(canvas);
    online::renderAstrolabeStage(canvas, nowSec, kW / 2, 480, online::AstrolabeStageMode::Idle);
    canvas.fillCircle(static_cast<float>(kW / 2), 452.0f, 340.0f, ui::withAlpha(packRarityGlow, 28));

    if (boosterPhase_ == BoosterPhase::PackShake) {
        const float t = std::clamp(boosterAnimSec_ / kBoosterShakeSec, 0.0f, 1.0f);
        const int pw2 = 330, ph2 = 472;
        const int shakeX = static_cast<int>(std::sin(boosterAnimSec_ * 68.0f) * (10.0f + 8.0f * t));
        const int shakeY = static_cast<int>(std::cos(boosterAnimSec_ * 56.0f) * 5.0f);
        const int px = kW / 2 - pw2 / 2 + shakeX;
        const int py = 236 + shakeY;
        const int seamY = py + 72;

        canvas.fillCircle(static_cast<float>(kW / 2), static_cast<float>(py + ph2 / 2),
                          220.0f + t * 90.0f, ui::withAlpha(packRarityGlow, static_cast<uint8_t>(38 + 44 * t)));
        if (auto packImg = loadBoosterPackArt(cat, bal.setCode, pw2, ph2)) {
            canvas.drawImage(*packImg, px, py);
        } else {
            canvas.fillRect({px, py, pw2, ph2}, ui::rgba(28, 22, 46, 244), 16);
            canvas.strokeRect({px, py, pw2, ph2}, kGold, 3, 16);
        }
        // Shimmering tear-guide laser line sweeping across top crimp
        const int sweepW = static_cast<int>(static_cast<float>(pw2 + 24) * t);
        canvas.fillRect({px - 12, seamY - 3, sweepW, 6}, ui::withAlpha(kGold, 210), 3);
        canvas.fillCircle(static_cast<float>(px - 12 + sweepW), static_cast<float>(seamY), 9.0f, ui::rgba(255, 255, 240, 245));
        const char* openMsg = tcgText("Abrindo pacote...");
        fonts.bold.draw(canvas, openMsg, (kW - fonts.bold.measure(openMsg, 24)) / 2, 760, 24, kGold);
    } else if (boosterPhase_ == BoosterPhase::PackOpen) {
        const float t = std::clamp(boosterAnimSec_ / kBoosterOpenSec, 0.0f, 1.0f);
        const float e = easeOutCubic(t);
        const int pw2 = 330, ph2 = 472;
        const int px = kW / 2 - pw2 / 2;
        const int py = 236;
        const int crimpH = 72;
        const int seamY = py + crimpH;

        canvas.fillCircle(static_cast<float>(kW / 2), static_cast<float>(seamY + 20),
                          125.0f + e * 180.0f, ui::withAlpha(packRarityGlow, static_cast<uint8_t>(78 * (1.0f - 0.25f * t))));
        canvas.fillCircle(static_cast<float>(kW / 2), static_cast<float>(seamY + 8),
                          70.0f + e * 85.0f, ui::rgba(255, 250, 224, static_cast<uint8_t>(104 * (1.0f - 0.35f * t))));

        // Dramatic upward light beams erupting from torn booster seam
        for (int ray = -2; ray <= 2; ++ray) {
            const float rx = static_cast<float>(kW / 2 + ray * 46);
            const float spread = static_cast<float>(ray) * (96.0f + e * 74.0f);
            const float topYRay = static_cast<float>(seamY) - (110.0f + e * 175.0f);
            const uint8_t rayA = static_cast<uint8_t>(std::clamp(50.0f * (1.0f - 0.32f * std::abs(ray)) * (1.0f - 0.30f * t), 0.0f, 68.0f));
            fillTriangleScan(canvas, rx - 15.0f, static_cast<float>(seamY + 24),
                             rx + spread - 38.0f, topYRay,
                             rx + spread + 38.0f, topYRay,
                             ui::withAlpha(packRarityGlow, rayA));
        }

        // Physical stack rising up from inside the opened pouch
        if (t > 0.16f) {
            const float peekT = easeOutCubic((t - 0.16f) / 0.84f);
            const int cardY = lerpInt(py + 116, py - 52, peekT);
            for (int depth = 3; depth >= 0; --depth) {
                drawTcgCardBack(canvas, fonts,
                                {kW / 2 - 110 + depth * 4, cardY + depth * 3, 220, 314},
                                nowSec, depth == 0, depth == 0 ? kGold : kBorderMuted);
            }
        }

        // Lower pouch body slides gently down while torn top foil cap lifts off cleanly right-upward
        const int pyBody = py + static_cast<int>(e * 38.0f);
        auto packImg = loadBoosterPackArt(cat, bal.setCode, pw2, ph2);
        if (packImg) {
            canvas.setClip({px, pyBody + crimpH, pw2, ph2 - crimpH});
            canvas.drawImage(*packImg, px, pyBody);
            canvas.resetClip();
            canvas.fillRect({px + 2, pyBody + crimpH, pw2 - 4, 3}, ui::withAlpha(kGold, 220), 1);

            const uint8_t topAlpha = static_cast<uint8_t>(std::clamp(255.0f * (1.0f - t * 0.90f), 0.0f, 255.0f));
            const int topY = py - static_cast<int>(e * 150.0f);
            const int topX = px + static_cast<int>(e * 48.0f);
            canvas.setClip({topX, std::max(0, topY), pw2, crimpH});
            canvas.drawImage(*packImg, topX, topY, topAlpha);
            canvas.resetClip();
        }

        // Horizontal foil tear flash + starburst sparks
        const float slashFade = std::clamp(1.0f - t * 0.82f, 0.0f, 1.0f);
        const int slashHalfW = static_cast<int>((pw2 / 2 + 78) * (0.45f + 0.55f * e));
        canvas.fillRect({kW / 2 - slashHalfW, seamY - 5, slashHalfW * 2, 10},
                        ui::withAlpha(packRarityGlow, static_cast<uint8_t>(185 * slashFade)), 5);
        canvas.fillRect({kW / 2 - slashHalfW + 18, seamY - 2, (slashHalfW - 18) * 2, 4},
                        ui::rgba(255, 255, 255, static_cast<uint8_t>(248 * slashFade)), 2);
        for (int sp = 0; sp < 16; ++sp) {
            const float ang = (static_cast<float>(sp) / 16.0f) * 6.28318f + 0.25f;
            const float dist = 28.0f + e * 235.0f;
            const float sx = static_cast<float>(kW / 2) + std::cos(ang) * dist;
            const float sy = static_cast<float>(seamY) + std::sin(ang) * dist * 0.52f - e * 30.0f;
            canvas.fillCircle(sx, sy, 5.5f * (1.0f - 0.5f * t),
                              ui::withAlpha((sp % 2 == 0) ? kGold : packRarityGlow, static_cast<uint8_t>(235 * (1.0f - t))));
        }
        const char* openMsg = tcgText("Abrindo pacote...");
        fonts.bold.draw(canvas, openMsg, (kW - fonts.bold.measure(openMsg, 24)) / 2, 770, 24, kGold);
    } else if (boosterPhase_ == BoosterPhase::PackDeal) {
        const float t = std::clamp(boosterAnimSec_ / kBoosterDealSec, 0.0f, 1.0f);
        const float ease = easeOutCubic(t);
        const ui::Rect hero = BoosterLayout::heroCardRect();

        if (auto packImg = loadBoosterPackArt(cat, bal.setCode, 330, 472)) {
            const uint8_t packA = static_cast<uint8_t>(std::clamp(220.0f * (1.0f - ease), 0.0f, 220.0f));
            if (packA > 8) {
                const int py = 274 + static_cast<int>(ease * 120.0f);
                canvas.setClip({kW / 2 - 165, py + 72, 330, 400});
                canvas.drawImage(*packImg, kW / 2 - 165, py, packA);
                canvas.resetClip();
            }
        }
        // Physical 8-card stack rising smoothly into the center hero spotlight
        const int curW = lerpInt(220, hero.w, ease);
        const int curH = lerpInt(314, hero.h, ease);
        const int curY = lerpInt(184, hero.y, ease);
        for (int depth = std::min(4, static_cast<int>(lastPack_.size()) - 1); depth >= 0; --depth) {
            drawTcgCardBack(canvas, fonts,
                            {kW / 2 - curW / 2 + depth * 6, curY + depth * 4, curW, curH},
                            nowSec, depth == 0, depth == 0 ? kGold : kBorderMuted);
        }
    } else {
        const int n = static_cast<int>(lastPack_.size());

        if (!boosterSummaryShown_ && n > 0) {
            // Sub-view 4a: Interactive Hero Card Stack (3D flip + drag left/right fling + rarity particles!)
            const int f = std::clamp(boosterRevealFocusIdx_, 0, n - 1);
            const auto& pull = lastPack_[static_cast<size_t>(f)];
            const bool rev = (static_cast<size_t>(f) < revealedCards_.size() && revealedCards_[static_cast<size_t>(f)]);
            const auto& rv = rarityVisual(pull.rarity);

            // Top progress pips (1..8)
            for (int i = 0; i < n; ++i) {
                const ui::Rect pip = BoosterLayout::progressPipRect(i, n);
                const bool pRev = (static_cast<size_t>(i) < revealedCards_.size() && revealedCards_[static_cast<size_t>(i)]);
                const auto& pRv = rarityVisual(lastPack_[static_cast<size_t>(i)].rarity);
                const ui::Color fill = pRev ? ui::withAlpha(pRv.border, 220) : ui::rgba(18, 26, 46, 225);
                const ui::Color border = (i == f) ? ui::rgba(255, 250, 225) : (pRev ? pRv.border : kBorderMuted);
                canvas.fillRect(pip, fill, 8);
                canvas.strokeRect(pip, border, (i == f) ? 2 : 1, 8);
                const std::string pLbl = std::to_string(i + 1);
                fonts.bold.draw(canvas, pLbl, pip.x + (pip.w - fonts.bold.measure(pLbl, 13)) / 2,
                                fonts.bold.centeredY(pip.y, pip.h, 13), 13,
                                (i == f || pRev) ? ui::rgba(255, 252, 235) : kTextSec);
            }

            const ui::Rect hero = BoosterLayout::heroCardRect();
            const float pulse = 0.5f + 0.5f * std::sin(nowSec * 4.5f);

            // 3D remaining stack peeking behind the hero card
            int remainBehind = 0;
            for (int i = 0; i < n; ++i) {
                if (i != f && !revealedCards_[static_cast<size_t>(i)]) ++remainBehind;
            }
            for (int d = std::min(4, remainBehind); d >= 1; --d) {
                drawTcgCardBack(canvas, fonts, {hero.x + d * 7, hero.y + d * 5, hero.w, hero.h},
                                nowSec, false, ui::rgba(160, 130, 72, 190));
            }

            // Compute 3D flip scaleX and live drag offset
            constexpr float kBoosterFlipSec = 0.34f;
            constexpr float kBoosterFlingSec = 0.24f;
            const bool isFlipping = (boosterFlipSec_ >= 0.0f);
            float flipScaleX = 1.0f;
            int flipLiftY = 0;
            if (isFlipping) {
                const float u = std::clamp(boosterFlipSec_ / kBoosterFlipSec, 0.0f, 1.0f);
                flipScaleX = std::abs(std::cos(u * 3.14159265f));
                flipLiftY = -static_cast<int>(std::sin(u * 3.14159265f) * 26.0f);
            }

            const int dragOffX = (!isFlipping && rev && boosterDragging_) ? static_cast<int>(boosterDragDx_) : 0;
            const int dragOffY = -static_cast<int>(std::abs(static_cast<float>(dragOffX)) * 0.07f);

            // Draw the active hero card (unless we're only finishing the final card's fling into summary)
            if (!boosterPendingSummary_) {
                const int cx = hero.x + hero.w / 2 + dragOffX;
                const int drawW = std::max(10, static_cast<int>(std::round(static_cast<float>(hero.w) * flipScaleX)));
                const ui::Rect curRect{cx - drawW / 2, hero.y + flipLiftY + dragOffY, drawW, hero.h};

                if (isFlipping && flipScaleX < 0.18f) {
                    // Thin glowing metallic card edge at the 90-degree flip midpoint
                    const ui::Color edgeCol = (pull.rarity >= TcgRarity::Rare || pull.fullArt) ? rv.border : kGold;
                    canvas.fillRect(curRect, ui::rgba(255, 250, 232, 245), 6);
                    canvas.strokeRect(curRect, edgeCol, 2, 6);
                } else if (!rev) {
                    drawTcgCardBack(canvas, fonts, curRect, nowSec, true, kBorderFocus);
                    if (!isFlipping) {
                        const char* prompt = tcgText("Clique para revelar");
                        fonts.bold.draw(canvas, prompt, (kW - fonts.bold.measure(prompt, 24)) / 2,
                                        hero.y + hero.h + 36, 24, ui::rgba(253, 241, 200));
                    }
                } else {
                    const ui::Color aura = pull.fullArt ? kGold : rv.border;
                    if (pull.rarity >= TcgRarity::Rare || pull.fullArt || pull.foil) {
                        const float auraR = (pull.rarity >= TcgRarity::Legendary || pull.fullArt ? 360.0f
                                            : pull.rarity == TcgRarity::Epic ? 320.0f : 275.0f) + 14.0f * pulse;
                        const uint8_t auraA = static_cast<uint8_t>(
                            (pull.rarity >= TcgRarity::Legendary || pull.fullArt ? 88 : pull.rarity == TcgRarity::Epic ? 72 : 56) +
                            18.0f * pulse);
                        canvas.fillCircle(static_cast<float>(cx), static_cast<float>(hero.y + hero.h / 2 + dragOffY), auraR,
                                          ui::withAlpha(aura, auraA));
                    } else {
                        canvas.fillCircle(static_cast<float>(cx), static_cast<float>(hero.y + hero.h / 2 + dragOffY),
                                          250.0f, ui::withAlpha(aura, 28));
                    }
                    if (const TcgCardDef* def = cat.findCard(pull.cardId)) {
                        TcgCardRenderOptions opt{};
                        opt.foil = pull.foil;
                        opt.fullArt = pull.fullArt;
                        opt.focused = true;
                        drawTcgCard(canvas, fonts, cat, *def, curRect, nowSec, opt);
                    }
                    if (isFlipping && flipScaleX >= 0.18f) {
                        const uint8_t flashA = static_cast<uint8_t>(std::clamp((1.0f - flipScaleX) * 180.0f, 0.0f, 180.0f));
                        canvas.fillRect(curRect, ui::rgba(255, 252, 235, flashA), 14);
                    }
                    if (!isFlipping) {
                        int bx = curRect.x;
                        auto drawTag = [&](const char* txt, ui::Color bg, ui::Color fg) {
                            const int tw = fonts.bold.measure(txt, 14) + 20;
                            canvas.fillRect({bx, curRect.y - 38, tw, 28}, bg, 8);
                            fonts.bold.draw(canvas, txt, bx + 10, fonts.bold.centeredY(curRect.y - 38, 28, 14), 14, fg);
                            bx += tw + 8;
                        };
                        if (pull.isNew)   drawTag(tcgText("NOVO!"), kEmeraldBg, kEmerald);
                        if (pull.fullArt) drawTag(tcgText("FULL ART"), kGoldBg, kGold);
                        if (pull.foil)    drawTag(tcgText("* FOIL"), ui::rgba(56, 189, 248, 56), kBorderFocus);

                        const std::string cardLbl = tcgText("Carta ") + std::to_string(f + 1) + "/" + std::to_string(n) + " • " + rv.name;
                        fonts.bold.draw(canvas, cardLbl, (kW - fonts.bold.measure(cardLbl, 24)) / 2, hero.y + hero.h + 28, 24, rv.border);
                        const bool hasMoreUnrevealed = std::any_of(revealedCards_.begin(), revealedCards_.end(), [](bool b) { return !b; });
                        const char* nextHint = hasMoreUnrevealed
                            ? tcgText("Arraste para os lados para a próxima carta")
                            : tcgText("Arraste para ver o resumo do pacote");
                        fonts.semibold.draw(canvas, nextHint, (kW - fonts.semibold.measure(nextHint, 18)) / 2,
                                            hero.y + hero.h + 62, 18, kTextSec);
                    }
                }
            }

            // Flying dismissed card sliding off to the left or right!
            if (boosterFlingSec_ >= 0.0f && boosterFlingCardIdx_ >= 0 && boosterFlingCardIdx_ < n) {
                const float ft = std::clamp(boosterFlingSec_ / kBoosterFlingSec, 0.0f, 1.0f);
                const float fe = easeOutCubic(ft);
                const float targetOffX = static_cast<float>(boosterFlingDir_) * 980.0f;
                const int fx = hero.x + static_cast<int>(boosterFlingStartX_ + (targetOffX - boosterFlingStartX_) * fe);
                const int fy = hero.y - static_cast<int>(std::sin(ft * 3.14159265f) * 48.0f);
                const auto& fPull = lastPack_[static_cast<size_t>(boosterFlingCardIdx_)];
                if (const TcgCardDef* fDef = cat.findCard(fPull.cardId)) {
                    TcgCardRenderOptions fOpt{};
                    fOpt.foil = fPull.foil;
                    fOpt.fullArt = fPull.fullArt;
                    fOpt.focused = false;
                    drawTcgCard(canvas, fonts, cat, *fDef, {fx, fy, hero.w, hero.h}, nowSec, fOpt);
                }
            }

            // Rarity-colored particles orbiting & bursting around Rare / Epic / Legendary reveals!
            for (const auto& p : boosterParticles_) {
                const float life = std::clamp(1.0f - (p.age / std::max(0.01f, p.maxAge)), 0.0f, 1.0f);
                const float twinkle = 0.65f + 0.35f * std::sin(p.age * 16.0f + p.x * 0.1f);
                const uint8_t alpha = static_cast<uint8_t>(std::clamp(life * twinkle * 255.0f, 0.0f, 255.0f));
                if (alpha < 6) continue;
                const ui::Color col = ui::withAlpha(p.color, alpha);
                const float r = std::max(1.5f, p.radius * (0.45f + 0.55f * life));
                canvas.fillCircle(p.x, p.y, r * 1.45f, ui::withAlpha(p.color, static_cast<uint8_t>(alpha / 3)));
                canvas.fillCircle(p.x, p.y, r, col);
                if (p.star && r >= 2.5f) {
                    const int arm = static_cast<int>(std::round(r * 2.4f));
                    const int ix = static_cast<int>(std::round(p.x));
                    const int iy = static_cast<int>(std::round(p.y));
                    canvas.fillRect({ix - arm, iy - 1, arm * 2 + 1, 2}, col);
                    canvas.fillRect({ix - 1, iy - arm, 2, arm * 2 + 1}, col);
                }
            }

            online::drawOnlinePlaqueButton(canvas, fonts, BL.revealAllBtn, online::OnlineArtId::PlaqueHeroIdle,
                                           tcgText("Revelar Todas"), true, kGold, false, 18, nowSec, true);
        } else {
            // Sub-view 4b: Full 4×2 8-card Summary Gallery (zero overflow!)
            const std::string heading = tcgText("SEU BOOSTER — SET #01: ") + bal.setName;
            fonts.bold.draw(canvas, heading, (kW - fonts.bold.measure(heading, 28)) / 2, 92, 28, ui::rgba(253, 241, 200));

            for (int i = 0; i < n; ++i) {
                const ui::Rect cr = BoosterLayout::summaryCardRect(i, n, offloadHandToSecondScreen_);
                const auto& pull = lastPack_[static_cast<size_t>(i)];
                const auto& rv = rarityVisual(pull.rarity);
                if (pull.rarity >= TcgRarity::Rare || pull.fullArt || pull.foil) {
                    const ui::Color aura = pull.fullArt ? kGold : rv.border;
                    canvas.fillCircle(static_cast<float>(cr.x + cr.w / 2), static_cast<float>(cr.y + cr.h / 2),
                                      static_cast<float>(cr.w) * 0.72f, ui::withAlpha(aura, 46));
                }
                if (const TcgCardDef* def = cat.findCard(pull.cardId)) {
                    TcgCardRenderOptions opt{};
                    opt.foil = pull.foil;
                    opt.fullArt = pull.fullArt;
                    opt.compact = (n > 5);
                    opt.focused = (i == boosterRevealFocusIdx_) || (pull.rarity >= TcgRarity::Epic || pull.fullArt);
                    drawTcgCard(canvas, fonts, cat, *def, cr, nowSec, opt);
                }
                int bx = cr.x;
                auto drawTag = [&](const char* txt, ui::Color bg, ui::Color fg) {
                    const int tw = fonts.bold.measure(txt, 11) + 12;
                    canvas.fillRect({bx, cr.y - 26, tw, 20}, bg, 5);
                    fonts.bold.draw(canvas, txt, bx + 6, fonts.bold.centeredY(cr.y - 26, 20, 11), 11, fg);
                    bx += tw + 5;
                };
                if (pull.isNew)   drawTag(tcgText("NOVO!"), kEmeraldBg, kEmerald);
                if (pull.fullArt) drawTag(tcgText("FULL ART"), kGoldBg, kGold);
                if (pull.foil)    drawTag(tcgText("* FOIL"), ui::rgba(56, 189, 248, 56), kBorderFocus);

                const std::string cardLbl = rv.name;
                fonts.semibold.draw(canvas, cardLbl, cr.x + (cr.w - fonts.semibold.measure(cardLbl, 14)) / 2,
                                    cr.y + cr.h + 8, 14, rv.border);
            }

            if (boosterReturnToLoft_ || boosterReturnToTutorial_) {
                const ui::Rect backLoftBtn{kW / 2 - 190, BL.backMenuBtn.y, 380, BL.backMenuBtn.h};
                online::drawOnlinePlaqueButton(canvas, fonts, backLoftBtn, online::OnlineArtId::PlaqueHeroIdle,
                                               boosterReturnToLoft_ ? tcgText("Voltar ao Loft") : tcgText("Voltar ao Tutorial"),
                                               true, kGold, false, 18, nowSec, true);
            } else {
                online::drawOnlinePlaqueButton(canvas, fonts, BL.buyAgainBtn, online::OnlineArtId::PlaqueHeroIdle,
                                               tcgText("Abrir Outro Booster (") + fmtDots(bal.boosterPriceGold) + tcgText("G)"),
                                               boosterFocusBtn_ == 0, kGold, gold_ < bal.boosterPriceGold, 17, nowSec, true);
                online::drawOnlinePlaqueButton(canvas, fonts, BL.backMenuBtn, online::OnlineArtId::PlaqueBackSec,
                                               tcgText("Voltar ao Menu"), boosterFocusBtn_ == 1, kBorderFocus, false, 17, nowSec);
            }
        }
    }
}

void TcgUi::renderDeckBuilder(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const auto& bal = cat.balance();
    const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
    const AlbumLayout AL{offloadHandToSecondScreen_};
    const auto& sceneArt = grimoireSceneArt();
    const ui::Color kCreamGold = ui::rgba(255, 246, 214);
    const ui::Color kWarmBrass = ui::rgba(232, 192, 102);

    // 0. Painted Studio Ghibli Maximized Unified Playmat Desk (v6)
    if (AL.compact43) {
        canvas.gradientV({0, 0, kW, kH}, ui::rgba(14, 22, 32), ui::rgba(9, 15, 24));
        canvas.fillRect({0, 0, kW, 58}, ui::rgba(22, 16, 12, 245));
        canvas.fillRect({0, 57, kW, 2}, ui::rgba(232, 192, 102, 120));
        canvas.fillRect({AL.gridArea.x - 6, 66, AL.gridArea.w + 12, 990}, ui::rgba(12, 32, 42, 225), 14);
        canvas.strokeRect({AL.gridArea.x - 6, 66, AL.gridArea.w + 12, 990}, ui::rgba(216, 178, 92, 110), 2, 14);
        canvas.fillRect(AL.rightDock, ui::rgba(24, 18, 15, 235), 14);
        canvas.strokeRect(AL.rightDock, ui::rgba(216, 178, 92, 110), 2, 14);
    } else if (sceneArt.strategistTable.w > 0 && sceneArt.strategistTable.h > 0) {
        canvas.drawImage(sceneArt.strategistTable, 0, 0);
    } else {
        canvas.fillRect({0, 0, kW, kH}, ui::rgba(14, 18, 28));
    }

    // 1. Slim Top Sculpted Wood Header Bar (y=0..57 — VOLTAR | Deck Builder | PSBox Gold)
    online::drawOnlinePlaqueButton(canvas, fonts, AL.backBtn, online::OnlineArtId::PlaqueBackSec,
                                   tcgText("VOLTAR"),
                                   deckZone_ == DeckZone::TopBar && deckTopFocus_ == 0,
                                   kWarmBrass, false, 14, nowSec);

    fonts.bold.draw(canvas, tcgText("Deck Builder"), AL.compact43 ? 420 : 204,
                    fonts.bold.centeredY(AL.backBtn.y, AL.backBtn.h, 24), 24, kCreamGold);

    // Prepare deck cards & collection entries
    const auto& dcards = profile_.decks.empty() ? std::vector<TcgCardVariantKey>{} : profile_.decks[static_cast<size_t>(dIdx)].cards;
    const int deckTotal = static_cast<int>(dcards.size());
    std::map<TcgCardVariantKey, int> inDeckMap;
    int cntCreatures = 0, cntSpells = 0, cntEquip = 0, cntTraps = 0, cntFields = 0, cntEnergies = 0;
    std::array<int, 5> costCurve{};
    std::array<int, kElementCount> energyElemCounts{};
    for (const auto& ck : dcards) {
        inDeckMap[ck]++;
        if (const TcgCardDef* d = cat.findCard(ck.cardId)) {
            switch (d->kind) {
                case TcgCardKind::Creature:  cntCreatures++; break;
                case TcgCardKind::Spell:     cntSpells++;    break;
                case TcgCardKind::Equipment: cntEquip++;     break;
                case TcgCardKind::Trap:      cntTraps++;     break;
                case TcgCardKind::Field:     cntFields++;    break;
                case TcgCardKind::Energy:
                    cntEnergies++;
                    energyElemCounts[static_cast<size_t>(d->element)]++;
                    break;
            }
            costCurve[static_cast<size_t>(std::clamp(d->cost, 0, 4))]++;
        }
    }
    TcgElement predominantEnergyElem = TcgElement::Fire;
    int maxElemCnt = -1;
    for (int ei = 0; ei < kElementCount; ++ei) {
        if (energyElemCounts[static_cast<size_t>(ei)] > maxElemCnt) {
            maxElemCnt = energyElemCounts[static_cast<size_t>(ei)];
            predominantEnergyElem = static_cast<TcgElement>(ei);
        }
    }

    struct DeckColCache {
        uint64_t sig = 0;
        bool valid = false;
        std::vector<AlbumRowEntry> entries;
    };
    static thread_local DeckColCache sDeckColCache;
    uint64_t colSig = 14695981039346656037ull;
    auto mixSig = [&](uint64_t v) { colSig = (colSig ^ v) * 1099511628211ull; };
    mixSig(reinterpret_cast<uintptr_t>(this));
    mixSig(static_cast<uint64_t>(deckElementMask_));
    mixSig(static_cast<uint64_t>(deckKindMask_));
    mixSig(static_cast<uint64_t>(deckSortMode_));
    mixSig(deckAvailableOnly_ ? 1ull : 0ull);
    mixSig(static_cast<uint64_t>(dIdx));
    mixSig(static_cast<uint64_t>(dcards.size()));
    for (const auto& ck : dcards) {
        mixSig(std::hash<std::string>{}(ck.cardId));
        mixSig((ck.foil ? 1ull : 0ull) | (ck.fullArt ? 2ull : 0ull));
    }
    mixSig(static_cast<uint64_t>(profile_.collection.size()));
    for (const auto& ce : profile_.collection) {
        mixSig(static_cast<uint64_t>(ce.count));
        if (ce.count > 0) {
            mixSig(std::hash<std::string>{}(ce.cardId));
            mixSig((ce.foil ? 1ull : 0ull) | (ce.fullArt ? 2ull : 0ull));
        }
    }
    if (!sDeckColCache.valid || sDeckColCache.sig != colSig) {
        sDeckColCache.entries.clear();
        for (const auto& ce : profile_.collection) {
            if (ce.count <= 0) continue;
            const TcgCardVariantKey vk = ce.key();
            const TcgCardDef* def = cat.findCard(vk.cardId);
            if (!def) continue;
            if (!matchesDeckElementMask(deckElementMask_, def->element)) continue;
            if (!matchesDeckKindMask(deckKindMask_, def->kind)) continue;
            const int inDk = inDeckMap.count(vk) ? inDeckMap[vk] : 0;
            if (deckAvailableOnly_ && ce.count <= inDk) continue;
            sDeckColCache.entries.push_back({vk.cardId, vk.foil, vk.fullArt, ce.count, inDk});
        }
        std::sort(sDeckColCache.entries.begin(), sDeckColCache.entries.end(), [&](const AlbumRowEntry& a, const AlbumRowEntry& b) {
            const TcgCardDef* da = cat.findCard(a.cardId);
            const TcgCardDef* db = cat.findCard(b.cardId);
            if (da && db) {
                if (deckSortMode_ == 0 && da->cost != db->cost) return da->cost < db->cost;
                if (deckSortMode_ == 1 && da->atk != db->atk) return da->atk > db->atk;
                if (deckSortMode_ == 2 && da->rarity != db->rarity) return static_cast<int>(da->rarity) > static_cast<int>(db->rarity);
                if (deckSortMode_ == 3 && da->name != db->name) return da->name < db->name;
            }
            if (a.cardId != b.cardId) return a.cardId < b.cardId;
            if (a.fullArt != b.fullArt) return a.fullArt > b.fullArt;
            return a.foil > b.foil;
        });
        sDeckColCache.sig = colSig;
        sDeckColCache.valid = true;
    }
    const auto& colEntries = sDeckColCache.entries;

    const int dFocus = deckTotal > 0 ? std::clamp(deckFocusIdx_, 0, deckTotal - 1) : -1;
    const int dTotalRows = (bal.maxDeckSize + AlbumLayout::kCols - 1) / AlbumLayout::kCols;
    const int dScroll = std::clamp(deckScrollRow_, 0, std::max(0, dTotalRows - AlbumLayout::kVisRows));
    const int cTotalRows = (static_cast<int>(colEntries.size()) + AlbumLayout::kColCols - 1) / AlbumLayout::kColCols;
    const int cScroll = std::clamp(deckColScrollRow_, 0, std::max(0, cTotalRows - AlbumLayout::kColVisRows));
    const int cFocus = colEntries.empty() ? -1 : std::clamp(deckColFocusIdx_, 0, static_cast<int>(colEntries.size()) - 1);

    TcgCardVariantKey inspKey{};
    bool hasInsp = false;
    if ((deckZone_ == DeckZone::CollectionGrid || deckZone_ == DeckZone::ElemTabs || deckZone_ == DeckZone::FilterBar) && cFocus >= 0) {
        const auto& ce = colEntries[static_cast<size_t>(cFocus)];
        inspKey = {ce.cardId, ce.foil, ce.fullArt};
        hasInsp = true;
    } else if (deckZone_ == DeckZone::Inspector && !deckPopoverCard_.cardId.empty()) {
        inspKey = deckPopoverCard_;
        hasInsp = true;
    } else if (dFocus >= 0) {
        inspKey = dcards[static_cast<size_t>(dFocus)];
        hasInsp = true;
    } else if (cFocus >= 0) {
        const auto& ce = colEntries[static_cast<size_t>(cFocus)];
        inspKey = {ce.cardId, ce.foil, ce.fullArt};
        hasInsp = true;
    }

    // 2. ZONE 1: UNIFIED PLAYMAT LEFT — STANDARDIZED CENTERED CARD INSPECTOR
    KeywordExplanation activeKwPopup{};
    uint32_t activeKwBits = 0;
    bool showKwPopup = false;
    if (hasInsp && !AL.compact43) {
        if (const TcgCardDef* def = cat.findCard(inspKey.cardId)) {
            const int inspCx = AL.inspPanel.x + AL.inspPanel.w / 2;

            // Card Name ABOVE the card: bold auto-fit up to 44px, dead-centered horizontally & vertically between top stitch (102) and card top!
            int titlePx = 44;
            while (titlePx > 24 && fonts.bold.measure(def->name, titlePx) > AL.inspCardRect.w) {
                titlePx -= 2;
            }
            const int nw = std::min(AL.inspCardRect.w, fonts.bold.measure(def->name, titlePx));
            const int titleY = fonts.bold.centeredY(102, AL.inspCardRect.y - 102, titlePx);
            fonts.bold.drawTruncated(canvas, def->name, inspCx - nw / 2, titleY, titlePx, AL.inspCardRect.w, kCreamGold);

            // Huge Centered 5:7 Card filling the column (physical keyword medallion drawn directly on card art!)
            canvas.fillRect({AL.inspCardRect.x + 6, AL.inspCardRect.y + 7, AL.inspCardRect.w, AL.inspCardRect.h}, ui::rgba(0, 0, 0, 145), 14);
            TcgCardRenderOptions iOpt{};
            iOpt.foil = inspKey.foil;
            iOpt.fullArt = inspKey.fullArt;
            iOpt.focused = true;
            drawTcgCard(canvas, fonts, cat, *def, AL.inspCardRect, nowSec, iOpt);

            // Physical circular Keyword medallion token highlight:
            // On mouse/keyboard (usingPointerInput_), ONLY show on hover or click-pin; on gamepad, respect L3 showKeywordHints!
            activeKwBits = def->effectiveKeywords();
            activeKwPopup = explainPrimaryKeyword(*def);
            if (!activeKwPopup.title.empty() && !activeKwPopup.desc.empty() && activeKwBits != 0) {
                const bool kwFoc = (deckZone_ == DeckZone::Inspector && deckInspFocus_ == 0) || deckKwHover_ || deckKwPinned_;
                showKwPopup = usingPointerInput_ ? (deckKwHover_ || deckKwPinned_) : (profile_.showKeywordHints || kwFoc);
                if (kwFoc) {
                    const int tokCx = AL.kwLinkRect.x + AL.kwLinkRect.w / 2;
                    const int tokCy = AL.kwLinkRect.y + AL.kwLinkRect.h / 2;
                    drawTcgKeywordToken(canvas, tokCx, tokCy, AL.kwLinkRect.w - 8, activeKwBits, true);
                }
            }

            // Ownership / Deck count pill cleanly BELOW the card (zero overlap on border capsules!)
            const int ownCnt = cat.ownedCount(profile_, inspKey);
            const int inDkCnt = inDeckMap.count(inspKey) ? inDeckMap[inspKey] : 0;
            const std::string cntLine = std::string(tcgText("Possuídas: ")) + std::to_string(ownCnt) +
                                        "   •   " + tcgText("No Deck: ") + std::to_string(inDkCnt) + " / " +
                                        std::to_string(def->isBasicEnergy() ? bal.maxDeckSize : bal.maxCopiesPerCard);
            const int clw = fonts.bold.measure(cntLine, 12);
            const ui::Rect cntPill{inspCx - (clw + 24) / 2, 707, clw + 24, 24};
            canvas.fillRect(cntPill, ui::rgba(12, 28, 38, 232), 7);
            canvas.strokeRect(cntPill, ui::rgba(216, 178, 92, 160), 1, 7);
            fonts.bold.draw(canvas, cntLine, cntPill.x + 12, fonts.bold.centeredY(cntPill.y, cntPill.h, 12), 12, kCreamGold);

            // Card Performance Stats Box (Abates / Mortes / Empates / Vitórias — zero duplicate Lore!)
            canvas.fillRect(AL.statsBoxRect, ui::rgba(8, 22, 32, 198), 9);
            canvas.strokeRect(AL.statsBoxRect, ui::rgba(216, 173, 78, 130), 1, 9);
            const char* stHdr = tcgText("DESEMPENHO DA CARTA");
            fonts.bold.draw(canvas, stHdr, AL.statsBoxRect.x + (AL.statsBoxRect.w - fonts.bold.measure(stHdr, 10)) / 2,
                            AL.statsBoxRect.y + 8, 10, kWarmBrass);
            TcgCardPerfStats perf{};
            if (auto it = profile_.cardStats.find(def->id); it != profile_.cardStats.end()) perf = it->second;
            const std::string winPct = perf.matches > 0
                                           ? (std::to_string((perf.wins * 100) / perf.matches) + "%")
                                           : std::string("--");
            const std::array<std::pair<const char*, std::string>, 4> cols = {{
                {tcgText("Abates"), std::to_string(perf.kills)},
                {tcgText("Mortes"), std::to_string(perf.deaths)},
                {tcgText("Empates"), std::to_string(perf.ties)},
                {tcgText("Vitórias"), winPct},
            }};
            const int colW = AL.statsBoxRect.w / 4;
            for (int ci = 0; ci < 4; ++ci) {
                const int cx = AL.statsBoxRect.x + ci * colW + colW / 2;
                if (ci > 0) {
                    canvas.fillRect({AL.statsBoxRect.x + ci * colW, AL.statsBoxRect.y + 28, 1, 44}, ui::rgba(216, 178, 92, 60));
                }
                const int vw = fonts.bold.measure(cols[static_cast<size_t>(ci)].second, 18);
                const ui::Color vCol = (ci == 0) ? ui::rgba(110, 231, 183)
                                     : (ci == 1) ? ui::rgba(252, 165, 165)
                                     : (ci == 3) ? ui::rgba(253, 224, 71)
                                                 : kCreamGold;
                fonts.bold.draw(canvas, cols[static_cast<size_t>(ci)].second, cx - vw / 2, AL.statsBoxRect.y + 27, 18, vCol);
                const int lw = fonts.regular.measure(cols[static_cast<size_t>(ci)].first, 11);
                fonts.regular.draw(canvas, cols[static_cast<size_t>(ci)].first, cx - lw / 2, AL.statsBoxRect.y + 54, 11, ui::rgba(188, 206, 220));
            }

            // Unified Sculpted Split Action Button (Left = Adicionar [green], Right = Remover [red] — always vibrant!)
            const int splitFocus = (deckZone_ == DeckZone::Inspector && (deckInspFocus_ == 1 || deckInspFocus_ == 2))
                                       ? deckInspFocus_
                                       : 0;
            drawSplitActionRibbon(canvas, fonts, AL.inspAddRemRect,
                                  tcgText("Adicionar"), tcgText("Remover"),
                                  true, true, splitFocus, nowSec);
            online::drawOnlinePlaqueButton(canvas, fonts, AL.inspBtnZoom, online::OnlineArtId::PlaqueDockSec,
                                           tcgText("Inspecionar em Tela Cheia"),
                                           deckZone_ == DeckZone::Inspector && deckInspFocus_ == 3,
                                           kWarmBrass, false, 13, nowSec);
        }
    }

    // 3. ZONE 2: UNIFIED PLAYMAT CENTER — CLEAN INFO BOX (VERTICALLY CENTERED PENCIL/NAME + 6 SEPARATED TYPES + CURVA)
    canvas.fillRect(AL.deckHeaderRect, ui::rgba(8, 22, 32, 188), 10);
    canvas.strokeRect(AL.deckHeaderRect, ui::rgba(224, 184, 96, 150), 1, 10);
    const int dhY = AL.deckHeaderRect.y;

    // Vertically centered PixelLab Pencil & Paper Edit Deck Name Button + Deck Name on the left of Info Box!
    {
        const bool editFoc = (deckZone_ == DeckZone::DeckActions && deckActionFocus_ == 4);
        if (editFoc) {
            canvas.fillRect({AL.editDeckBtn.x - 3, AL.editDeckBtn.y - 3, AL.editDeckBtn.w + 6, AL.editDeckBtn.h + 6},
                            ui::rgba(253, 224, 71, 64), 8);
            canvas.strokeRect({AL.editDeckBtn.x - 2, AL.editDeckBtn.y - 2, AL.editDeckBtn.w + 4, AL.editDeckBtn.h + 4},
                              ui::rgba(253, 224, 71, 255), 2, 7);
        }
        drawTcgUiIcon(canvas, "icon_edit_deck", AL.editDeckBtn.x + 1, AL.editDeckBtn.y + 1,
                      AL.editDeckBtn.w - 2, AL.editDeckBtn.h - 2);
    }

    const std::string dName = profile_.decks.empty() ? std::string("Deck") : std::string(deckDisplayName(profile_.decks[static_cast<size_t>(dIdx)].name));
    fonts.bold.drawTruncated(canvas, dName, AL.editDeckBtn.x + AL.editDeckBtn.w + 10,
                             fonts.bold.centeredY(AL.editDeckBtn.y, AL.editDeckBtn.h, 28), 28, 256, kCreamGold);

    // Middle of Info Box: All 6 Separated Card-Type Counters in crisp 2x3 grid with official PixelLab icons + predominant Energy icon!
    {
        const int r1y = dhY + 16;
        const int r2y = dhY + 70;
        const int c0x = AL.deckHeaderRect.x + 330, c1x = AL.deckHeaderRect.x + 422, c2x = AL.deckHeaderRect.x + 512;
        auto drawTypeStat = [&](int x, int y, const char* iconName, const char* lbl, int val) {
            drawTcgUiIcon(canvas, iconName, x, y + 4, 30, 30);
            fonts.regular.draw(canvas, lbl, x + 34, y + 1, 10, ui::rgba(194, 212, 224));
            fonts.bold.draw(canvas, std::to_string(val), x + 34, y + 14, 18, kCreamGold);
        };
        drawTypeStat(c0x, r1y, "icon_creatures", tcgText("Criaturas"), cntCreatures);
        drawTypeStat(c1x, r1y, "icon_spells",    tcgText("Magias"),    cntSpells);
        drawTypeStat(c2x, r1y, "icon_equipment", tcgText("Equip."),    cntEquip);
        drawTypeStat(c0x, r2y, "icon_traps",     tcgText("Armad."),    cntTraps);
        drawTypeStat(c1x, r2y, "icon_fields",    tcgText("Campos"),    cntFields);
        drawTcgElementIcon(canvas, c2x + 15, r2y + 19, 14, predominantEnergyElem);
        fonts.regular.draw(canvas, tcgText("Energias"), c2x + 34, r2y + 1, 10, ui::rgba(194, 212, 224));
        fonts.bold.draw(canvas, std::to_string(cntEnergies), c2x + 34, r2y + 14, 18, kCreamGold);
    }

    // Right of Info Box: Centered Energy Curve
    {
        const int curveX0 = AL.deckHeaderRect.x + AL.deckHeaderRect.w - 220;
        const int curveW = 212;
        const char* cTitle = tcgText("CURVA DE ENERGIA");
        const int ctw = fonts.bold.measure(cTitle, 11);
        fonts.bold.draw(canvas, cTitle, curveX0 + (curveW - ctw) / 2, dhY + 8, 11, kWarmBrass);
        const int maxCurve = std::max(1, *std::max_element(costCurve.begin(), costCurve.end()));
        const std::array<const char*, 5> cLabels = {"0", "1", "2", "3", "4+"};
        for (int i = 0; i < 5; ++i) {
            const int bx = curveX0 + 6 + i * 40;
            const int cv = costCurve[static_cast<size_t>(i)];
            const int bh = std::max(5, static_cast<int>((static_cast<float>(cv) / maxCurve) * 58.0f));
            canvas.fillRect({bx, dhY + 100 - bh, 30, bh}, ui::rgba(238, 192, 82, 235), 4);
            const std::string vs = std::to_string(cv);
            fonts.bold.draw(canvas, vs, bx + (30 - fonts.bold.measure(vs, 11)) / 2, dhY + 100 - bh - 14, 11, kCreamGold);
            fonts.bold.draw(canvas, cLabels[static_cast<size_t>(i)], bx + (30 - fonts.bold.measure(cLabels[static_cast<size_t>(i)], 11)) / 2, dhY + 104, 11, ui::rgba(190, 212, 224));
        }
    }

    // 4 Action Buttons in exact requested order: 1. Deck Ativo | 2. Ordem | 3. Auto-Completar | 4. Limpar Deck
    if (!profile_.decks.empty()) {
        const auto& dk = profile_.decks[static_cast<size_t>(dIdx)];
        const std::string dTitle = std::string("‹ ") + tcgText("DECK ATIVO: ") + std::string(deckDisplayName(dk.name)) + " ›";
        online::drawOnlinePlaqueButton(canvas, fonts, AL.deckSwitchBtn, online::OnlineArtId::PlaqueDockSec,
                                       dTitle, deckZone_ == DeckZone::DeckActions && deckActionFocus_ == 0,
                                       kWarmBrass, false, 11, nowSec);
    }
    online::drawOnlinePlaqueButton(canvas, fonts, AL.sortDeckBtn, online::OnlineArtId::PlaqueTabSec,
                                   deckSortModeLabel(deckSortMode_), deckZone_ == DeckZone::DeckActions && deckActionFocus_ == 1, kWarmBrass, false, 12, nowSec);
    online::drawOnlinePlaqueButton(canvas, fonts, AL.autoCompleteBtn, online::OnlineArtId::PlaqueHeroIdle,
                                   tcgText("Auto-Completar"), deckZone_ == DeckZone::DeckActions && deckActionFocus_ == 2, kEmerald, false, 12, nowSec);
    online::drawOnlinePlaqueButton(canvas, fonts, AL.clearDeckBtn, online::OnlineArtId::PlaqueModalCancel,
                                   tcgText("Limpar Deck"), deckZone_ == DeckZone::DeckActions && deckActionFocus_ == 3, kDanger, false, 12, nowSec);

    {
        const auto prevClip = canvas.clip();
        canvas.setClip({AL.gridArea.x - 4, AL.gridArea.y - 4, AL.gridArea.w + 8, AL.gridArea.h + 4});
        for (int r = 0; r <= AlbumLayout::kVisRows; ++r) {
            for (int c = 0; c < AlbumLayout::kCols; ++c) {
                const int idx = (dScroll + r) * AlbumLayout::kCols + c;
                if (idx >= bal.maxDeckSize) continue;
                const ui::Rect cell = AL.cellRect(r, c);
                if (idx < deckTotal) {
                    const auto& ck = dcards[static_cast<size_t>(idx)];
                    const TcgCardDef* def = cat.findCard(ck.cardId);
                    if (!def) continue;
                    const bool isFoc = (deckZone_ == DeckZone::DeckGrid && idx == dFocus);
                    canvas.fillRect({cell.x + 3, cell.y + 4, cell.w, cell.h}, ui::rgba(0, 0, 0, 140), 8);
                    TcgCardRenderOptions opt{};
                    opt.foil = ck.foil;
                    opt.fullArt = ck.fullArt;
                    opt.focused = isFoc;
                    opt.compact = false;
                    drawTcgCard(canvas, fonts, cat, *def, cell, nowSec, opt);
                    if (isFoc) {
                        canvas.strokeRect({cell.x - 3, cell.y - 3, cell.w + 6, cell.h + 6}, ui::rgba(253, 224, 71), 3, 9);
                    }
                } else {
                    canvas.fillRect(cell, ui::rgba(8, 24, 34, 165), 8);
                    canvas.strokeRect(cell, ui::rgba(216, 178, 92, 135), 2, 8);
                    const ui::Rect badge{cell.x + (cell.w - 48) / 2, cell.y + (cell.h - 48) / 2, 48, 48};
                    canvas.fillRect(badge, ui::rgba(14, 38, 52, 215), 24);
                    canvas.strokeRect(badge, ui::rgba(228, 188, 96, 165), 1, 24);
                    const std::string numStr = std::to_string(idx + 1);
                    fonts.bold.draw(canvas, numStr, cell.x + (cell.w - fonts.bold.measure(numStr, 17)) / 2,
                                    fonts.bold.centeredY(cell.y, cell.h, 17), 17, ui::rgba(226, 212, 178));
                }
            }
        }
        canvas.setClip(prevClip);
    }
    {
        const ui::Rect dSb{AL.compact43 ? (AL.gridArea.x + AL.gridArea.w + 4) : 1226, AL.gridArea.y, 7, AL.gridArea.h};
        canvas.fillRect(dSb, ui::rgba(12, 28, 38, 210), 3);
        if (dTotalRows > AlbumLayout::kVisRows) {
            const int thumbH = std::max(44, (dSb.h * AlbumLayout::kVisRows) / dTotalRows);
            const int maxSc = dTotalRows - AlbumLayout::kVisRows;
            const int thumbY = dSb.y + ((dSb.h - thumbH) * dScroll) / std::max(1, maxSc);
            canvas.fillRect({dSb.x, thumbY, dSb.w, thumbH}, ui::rgba(228, 184, 86, 240), 3);
        } else {
            canvas.fillRect(dSb, ui::rgba(228, 184, 86, 140), 3);
        }
    }

    // 4. ZONE 3: RIGHT WALNUT & FELT TRAY — DUAL SCULPTED 5-SEGMENT TOGGLE RIBBONS (ELEMENTS + CARD TYPES) ALIGNED WITH CENTER!
    drawElementalToggleRibbon(canvas, AL.elemRibbonRect, deckElementMask_,
                              deckZone_ == DeckZone::ElemTabs, deckElemTabFocus_, nowSec);
    drawCardTypeToggleRibbon(canvas, AL.kindRibbonRect, deckKindMask_,
                             deckZone_ == DeckZone::FilterBar, deckFilterFocus_, nowSec);

    {
        const auto prevClip = canvas.clip();
        canvas.setClip({AL.collectionArea.x - 4, AL.collectionArea.y - 4, AL.collectionArea.w + 8, AL.collectionArea.h + 4});
        for (int r = 0; r <= AlbumLayout::kColVisRows; ++r) {
            for (int c = 0; c < AlbumLayout::kColCols; ++c) {
                const int idx = (cScroll + r) * AlbumLayout::kColCols + c;
                if (idx >= static_cast<int>(colEntries.size())) continue;
                const auto& e = colEntries[static_cast<size_t>(idx)];
                const TcgCardDef* def = cat.findCard(e.cardId);
                if (!def) continue;
                const ui::Rect cell = AL.colCellRect(r, c);
                const bool isFoc = (deckZone_ == DeckZone::CollectionGrid && idx == cFocus);
                const bool exhausted = (e.inActiveDeck >= e.owned) ||
                                       (!def->isBasicEnergy() && e.inActiveDeck >= bal.maxCopiesPerCard);
                canvas.fillRect({cell.x + 3, cell.y + 4, cell.w, cell.h}, ui::rgba(0, 0, 0, 140), 8);
                TcgCardRenderOptions opt{};
                opt.foil = e.foil;
                opt.fullArt = e.fullArt;
                opt.focused = isFoc;
                opt.dimmed = exhausted;
                opt.compact = false;
                drawTcgCard(canvas, fonts, cat, *def, cell, nowSec, opt);
                if (exhausted) {
                    const ui::Rect tag{cell.x + 12, cell.y + (cell.h - 24) / 2, cell.w - 24, 24};
                    canvas.fillRect(tag, ui::rgba(16, 14, 20, 232), 6);
                    canvas.strokeRect(tag, ui::rgba(180, 170, 156, 195), 1, 6);
                    fonts.bold.draw(canvas, tcgText("NO DECK"), tag.x + (tag.w - fonts.bold.measure(tcgText("NO DECK"), 10)) / 2,
                                    fonts.bold.centeredY(tag.y, tag.h, 10), 10, ui::rgba(220, 212, 196));
                }
                const ui::Rect qBadge{cell.x + cell.w - 38, cell.y + cell.h - 21, 34, 17};
                canvas.fillRect(qBadge, ui::rgba(16, 14, 22, 242), 5);
                canvas.strokeRect(qBadge, exhausted ? ui::rgba(148, 160, 178, 180) : kWarmBrass, 1, 5);
                const std::string qTxt = std::to_string(e.inActiveDeck) + "/" + std::to_string(e.owned);
                fonts.bold.draw(canvas, qTxt, qBadge.x + (qBadge.w - fonts.bold.measure(qTxt, 10)) / 2,
                                fonts.bold.centeredY(qBadge.y, qBadge.h, 10), 10, exhausted ? ui::rgba(160, 170, 184) : kCreamGold);
                if (isFoc) {
                    canvas.strokeRect({cell.x - 3, cell.y - 3, cell.w + 6, cell.h + 6}, ui::rgba(253, 224, 71), 3, 9);
                }
            }
        }
        canvas.setClip(prevClip);
    }

    const ui::Rect sbTrack{AL.compact43 ? (AL.rightDock.x + AL.rightDock.w - 10) : 1860, AL.collectionArea.y, 7, AL.collectionArea.h};
    canvas.fillRect(sbTrack, ui::rgba(24, 20, 16, 210), 3);
    if (cTotalRows > AlbumLayout::kColVisRows) {
        const int thumbH = std::max(44, (sbTrack.h * AlbumLayout::kColVisRows) / cTotalRows);
        const int maxSc = cTotalRows - AlbumLayout::kColVisRows;
        const int thumbY = sbTrack.y + ((sbTrack.h - thumbH) * cScroll) / std::max(1, maxSc);
        canvas.fillRect({sbTrack.x, thumbY, sbTrack.w, thumbH}, ui::rgba(228, 184, 86, 240), 3);
    } else {
        canvas.fillRect(sbTrack, ui::rgba(228, 184, 86, 140), 3);
    }

    // Floating Keyword Explanation Popup BESIDE the card
    if (showKwPopup && !activeKwPopup.title.empty() && !activeKwPopup.desc.empty() && !deckRenameModalOpen_) {
        drawKeywordHintPopup(canvas, fonts, {AL.inspCardRect.x + AL.inspCardRect.w + 10, AL.kwLinkRect.y - 24, 360, 128}, activeKwPopup, activeKwBits);
    }

    // In-App Sculpted Deck Rename Modal (Desktop / Linux keyboard typing + clickable Salvar/Cancelar!)
    if (deckRenameModalOpen_) {
        canvas.fillRect({0, 0, kW, kH}, ui::rgba(6, 10, 18, 175));
        const ui::Rect box{kW / 2 - 260, kH / 2 - 120, 520, 240};
        canvas.fillRect({box.x + 5, box.y + 7, box.w, box.h}, ui::rgba(0, 0, 0, 165), 14);
        canvas.fillRect(box, ui::rgba(14, 24, 36, 248), 14);
        canvas.strokeRect(box, ui::rgba(232, 192, 102, 235), 2, 14);

        const char* hdr = tcgText("RENOMEAR DECK");
        fonts.bold.draw(canvas, hdr, box.x + (box.w - fonts.bold.measure(hdr, 20)) / 2, box.y + 22, 20, kCreamGold);

        const ui::Rect inputBox{box.x + 36, box.y + 74, box.w - 72, 54};
        canvas.fillRect(inputBox, ui::rgba(8, 14, 22, 245), 8);
        canvas.strokeRect(inputBox, ui::rgba(253, 224, 71, 210), 2, 8);
        const bool blink = (std::fmod(nowSec, 1.0f) < 0.55f);
        const std::string dispTxt = deckRenameBuffer_ + (blink ? "|" : "");
        fonts.bold.drawTruncated(canvas, dispTxt, inputBox.x + 16,
                                 fonts.bold.centeredY(inputBox.y, inputBox.h, 22), 22, inputBox.w - 32, kCreamGold);

        const char* subHint = tcgText("Digite no teclado e pressione Enter para salvar");
        fonts.regular.draw(canvas, subHint, box.x + (box.w - fonts.regular.measure(subHint, 12)) / 2,
                           box.y + 140, 12, ui::rgba(182, 200, 214));

        const ui::Rect saveBtn{box.x + 36, box.y + box.h - 68, 210, 46};
        const ui::Rect cancelBtn{box.x + box.w - 246, box.y + box.h - 68, 210, 46};
        online::drawOnlinePlaqueButton(canvas, fonts, saveBtn, online::OnlineArtId::PlaqueHeroIdle,
                                       tcgText("Salvar"), deckRenameFocus_ == 0, kEmerald, false, 14, nowSec);
        online::drawOnlinePlaqueButton(canvas, fonts, cancelBtn, online::OnlineArtId::PlaqueModalCancel,
                                       tcgText("Cancelar"), deckRenameFocus_ == 1, kDanger, false, 14, nowSec);
    }
}

void TcgUi::renderAlbum(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const AlbumCatalogLayout ACL{offloadHandToSecondScreen_};
    const auto& sceneArt = grimoireSceneArt();
    const ui::Color kCreamGold = ui::rgba(255, 246, 214);
    const ui::Color kWarmBrass = ui::rgba(232, 192, 102);

    // 0. Painted Studio Ghibli Maximized Collector Binder + Sepia Encyclopedia Folio (v6)
    if (ACL.compact43) {
        canvas.gradientV({0, 0, kW, kH}, ui::rgba(14, 18, 30), ui::rgba(9, 12, 22));
        canvas.fillRect({0, 0, kW, 72}, ui::rgba(22, 16, 12, 245));
        canvas.fillRect({0, 71, kW, 2}, ui::rgba(232, 192, 102, 120));
    } else if (sceneArt.openGrimoire.w > 0 && sceneArt.openGrimoire.h > 0) {
        canvas.drawImage(sceneArt.openGrimoire, 0, 0);
    } else {
        canvas.fillRect({0, 0, kW, kH}, ui::rgba(16, 14, 18));
    }

    struct AlbumSummaryCache {
        uint64_t sig = 0;
        bool valid = false;
        int uniqueDiscovered = 0;
        int normalUniqueOwned = 0, foilUniqueOwned = 0, foilPossible = 0;
        int faUniqueOwned = 0, faPossible = 0;
        int extraCopies = 0;
        std::array<int, kElementCount> elemOwned{};
        std::array<int, kElementCount> elemTotal{};
    };
    static thread_local AlbumSummaryCache sAlbSum;
    uint64_t sumSig = 14695981039346656037ull;
    auto mixSum = [&](uint64_t v) { sumSig = (sumSig ^ v) * 1099511628211ull; };
    mixSum(reinterpret_cast<uintptr_t>(this));
    mixSum(static_cast<uint64_t>(cat.cards().size()));
    mixSum(static_cast<uint64_t>(profile_.collection.size()));
    for (const auto& ce : profile_.collection) {
        mixSum(static_cast<uint64_t>(ce.count));
        if (ce.count > 0) {
            mixSum(std::hash<std::string>{}(ce.cardId));
            mixSum((ce.foil ? 1ull : 0ull) | (ce.fullArt ? 2ull : 0ull));
        }
    }
    mixSum(static_cast<uint64_t>(profile_.decks.size()));
    for (const auto& dk : profile_.decks) {
        mixSum(static_cast<uint64_t>(dk.cards.size()));
        for (const auto& ck : dk.cards) {
            mixSum(std::hash<std::string>{}(ck.cardId));
            mixSum((ck.foil ? 1ull : 0ull) | (ck.fullArt ? 2ull : 0ull));
        }
    }
    if (!sAlbSum.valid || sAlbSum.sig != sumSig) {
        sAlbSum = AlbumSummaryCache{};
        sAlbSum.sig = sumSig;
        sAlbSum.valid = true;
        for (const auto& c : cat.cards()) {
            const int n = cat.ownedCount(profile_, {c.id, false, false});
            const int f = cat.ownedCount(profile_, {c.id, true, false});
            const int fa = c.hasFullArt ? cat.ownedCount(profile_, {c.id, false, true}) : 0;
            const bool anyOwned = (n + f + fa > 0);
            if (anyOwned) sAlbSum.uniqueDiscovered++;
            if (n > 0) sAlbSum.normalUniqueOwned++;
            if (!c.isBasicEnergy()) {
                sAlbSum.foilPossible++;
                if (f > 0) sAlbSum.foilUniqueOwned++;
            }
            if (c.hasFullArt) {
                sAlbSum.faPossible++;
                if (fa > 0) sAlbSum.faUniqueOwned++;
            }
            const int ei = static_cast<int>(c.element);
            if (ei >= 0 && ei < kElementCount) {
                sAlbSum.elemTotal[static_cast<size_t>(ei)]++;
                if (anyOwned) sAlbSum.elemOwned[static_cast<size_t>(ei)]++;
            }
            for (const TcgCardVariantKey& vk : std::array<TcgCardVariantKey, 3>{{{c.id, false, false}, {c.id, true, false}, {c.id, false, true}}}) {
                int av = 0;
                if (cat.canSellVariant(profile_, vk, av) && av > 0) {
                    sAlbSum.extraCopies += av;
                }
            }
        }
    }
    const int uniqueDiscovered = sAlbSum.uniqueDiscovered;
    const int normalUniqueOwned = sAlbSum.normalUniqueOwned;
    const int foilUniqueOwned = sAlbSum.foilUniqueOwned;
    const int foilPossible = sAlbSum.foilPossible;
    const int faUniqueOwned = sAlbSum.faUniqueOwned;
    const int faPossible = sAlbSum.faPossible;
    const int extraCopies = sAlbSum.extraCopies;
    const auto& elemOwned = sAlbSum.elemOwned;
    const auto& elemTotal = sAlbSum.elemTotal;
    const int totalSet = static_cast<int>(cat.cards().size());
    const int missingCount = std::max(0, totalSet - uniqueDiscovered);

    // 1. Slim Top Sculpted Wood Header Bar (y=0..76)
    online::drawOnlinePlaqueButton(canvas, fonts, ACL.backBtn, online::OnlineArtId::PlaqueBackSec,
                                   tcgText("VOLTAR"),
                                   albumZone_ == AlbumZone::TopBar && albumTopFocus_ == 0,
                                   kWarmBrass, false, 14, nowSec);

    if (!ACL.compact43) {
        fonts.bold.draw(canvas, tcgText("ÁLBUM DA COLEÇÃO"), 200,
                        fonts.bold.centeredY(0, 76, 25), 25, kCreamGold);
    }

    const std::vector<std::string> filterLbls = {
        std::string(tcgText("Todas (")) + std::to_string(uniqueDiscovered) + "/" + std::to_string(totalSet) + ")",
        std::string(tcgText("Obtidas (")) + std::to_string(uniqueDiscovered) + ")",
        std::string(tcgText("Faltando (")) + std::to_string(missingCount) + ")",
        std::string(tcgText("Vendáveis (")) + std::to_string(extraCopies) + ")"
    };
    const int activeCatalogIdx = (albumCatalogFilter_ == AlbumCatalogFilter::Owned) ? 1
                               : (albumCatalogFilter_ == AlbumCatalogFilter::Missing) ? 2
                               : (albumCatalogFilter_ == AlbumCatalogFilter::Sellable) ? 3
                               : 0;
    drawTextToggleRibbon(canvas, fonts, ACL.catalogRibbonRect, filterLbls, activeCatalogIdx,
                         albumZone_ == AlbumZone::TopBar && albumTopFocus_ >= 1 && albumTopFocus_ <= 4,
                         albumTopFocus_ - 1, 13, nowSec);

    // 2. LEFT STITCHED NAVY BINDER: Unified Sculpted Toggle Ribbons (Elements + Card Types + Sort) + 6x3 Grid!
    drawElementalToggleRibbon(canvas, ACL.elemRibbonRect, albumElementMask_,
                              albumZone_ == AlbumZone::ElemTabs && albumElemFocus_ < 5,
                              albumElemFocus_, nowSec);
    drawCardTypeToggleRibbon(canvas, ACL.kindRibbonRect, albumKindMask_,
                             albumZone_ == AlbumZone::ElemTabs && albumElemFocus_ >= 5 && albumElemFocus_ < 10,
                             albumElemFocus_ - 5, nowSec);
    drawTextToggleRibbon(canvas, fonts, ACL.sortRibbonRect, {std::string(albumSortModeLabel(albumSortMode_))}, -1,
                         albumZone_ == AlbumZone::ElemTabs && albumElemFocus_ == 10, 0, 12, nowSec);

    struct AlbumEntriesCache {
        uint64_t sig = 0;
        bool valid = false;
        std::vector<AlbumCatalogEntry> entries;
    };
    static thread_local AlbumEntriesCache sAlbumEntriesCache;
    uint64_t albSig = 14695981039346656037ull;
    auto mixAlb = [&](uint64_t v) { albSig = (albSig ^ v) * 1099511628211ull; };
    mixAlb(reinterpret_cast<uintptr_t>(this));
    mixAlb(static_cast<uint64_t>(albumCatalogFilter_));
    mixAlb(static_cast<uint64_t>(albumElementMask_));
    mixAlb(static_cast<uint64_t>(albumKindMask_));
    mixAlb(static_cast<uint64_t>(albumSortMode_));
    mixAlb(static_cast<uint64_t>(uniqueDiscovered));
    mixAlb(static_cast<uint64_t>(extraCopies));
    mixAlb(static_cast<uint64_t>(profile_.collection.size()));
    for (const auto& ce : profile_.collection) {
        mixAlb(static_cast<uint64_t>(ce.count));
        if (ce.count > 0) {
            mixAlb(std::hash<std::string>{}(ce.cardId));
            mixAlb((ce.foil ? 1ull : 0ull) | (ce.fullArt ? 2ull : 0ull));
        }
    }
    if (!sAlbumEntriesCache.valid || sAlbumEntriesCache.sig != albSig) {
        sAlbumEntriesCache.entries = buildAlbumCatalogEntries();
        sAlbumEntriesCache.sig = albSig;
        sAlbumEntriesCache.valid = true;
    }
    const auto& entries = sAlbumEntriesCache.entries;
    const int totalRows = (static_cast<int>(entries.size()) + AlbumCatalogLayout::kCols - 1) / AlbumCatalogLayout::kCols;
    const int scroll = std::clamp(albumScrollRow_, 0, std::max(0, totalRows - AlbumCatalogLayout::kVisRows));
    const int focus = entries.empty() ? -1 : std::clamp(albumFocusIdx_, 0, static_cast<int>(entries.size()) - 1);

    if (entries.empty()) {
        const char* em = tcgText("Nenhuma carta encontrada neste filtro.");
        const int ew = fonts.semibold.measure(em, 17);
        fonts.semibold.draw(canvas, em, ACL.gridArea.x + (ACL.gridArea.w - ew) / 2,
                            ACL.gridArea.y + ACL.gridArea.h / 2, 17, kCreamGold);
    } else {
        for (int r = 0; r < AlbumCatalogLayout::kVisRows; ++r) {
            for (int c = 0; c < AlbumCatalogLayout::kCols; ++c) {
                const int idx = (scroll + r) * AlbumCatalogLayout::kCols + c;
                if (idx >= static_cast<int>(entries.size())) continue;
                const auto& e = entries[static_cast<size_t>(idx)];
                const TcgCardDef* def = cat.findCard(e.cardId);
                if (!def) continue;
                const ui::Rect cell = ACL.cellRect(r, c);
                const bool isFoc = (albumCardSelected_ && albumZone_ == AlbumZone::CardGrid && idx == focus);
                const int ownedCnt = e.totalOwned();

                canvas.fillRect({cell.x + 4, cell.y + 5, cell.w, cell.h}, ui::rgba(0, 0, 0, 130), 8);
                TcgCardRenderOptions opt{};
                opt.foil = (ownedCnt > 0) && (!e.fullArtSlot && e.ownedFoil > 0 && e.ownedNormal == 0);
                opt.fullArt = e.fullArtSlot;
                opt.focused = isFoc;
                opt.compact = false;
                drawTcgCard(canvas, fonts, cat, *def, cell, nowSec, opt);

                if (ownedCnt <= 0) {
                    desaturateCanvasRect(canvas, {cell.x + 2, cell.y + 2, cell.w - 4, cell.h - 4}, 0.52f);
                    canvas.strokeRect(cell, ui::rgba(96, 108, 126, 190), 2, 12);
                }

                const ui::Rect qBadge{cell.x + cell.w - 44, cell.y + cell.h - 24, 40, 20};
                canvas.fillRect(qBadge, ui::rgba(14, 16, 26, 240), 6);
                canvas.strokeRect(qBadge, ownedCnt > 0 ? kWarmBrass : ui::rgba(128, 138, 154, 180), 1, 6);
                const std::string qTxt = ownedCnt > 0
                                             ? ((e.fullArtSlot ? "FA×" : "×") + std::to_string(ownedCnt))
                                             : std::string("0");
                fonts.bold.draw(canvas, qTxt, qBadge.x + (qBadge.w - fonts.bold.measure(qTxt, 11)) / 2,
                                fonts.bold.centeredY(qBadge.y, qBadge.h, 11), 11,
                                ownedCnt > 0 ? kCreamGold : ui::rgba(148, 160, 178));

                if (isFoc) {
                    canvas.strokeRect({cell.x - 3, cell.y - 3, cell.w + 6, cell.h + 6}, ui::rgba(253, 224, 71), 3, 12);
                }
            }
        }
    }

    const ui::Rect sbTrack{ACL.compact43 ? (ACL.gridArea.x + ACL.gridArea.w + 4) : 1244, ACL.gridArea.y, 8, ACL.gridArea.h};
    canvas.fillRect(sbTrack, ui::rgba(24, 28, 36, 210), 4);
    if (totalRows > AlbumCatalogLayout::kVisRows) {
        const int thumbH = std::max(44, (sbTrack.h * AlbumCatalogLayout::kVisRows) / totalRows);
        const int maxSc = totalRows - AlbumCatalogLayout::kVisRows;
        const int thumbY = sbTrack.y + ((sbTrack.h - thumbH) * scroll) / std::max(1, maxSc);
        canvas.fillRect({sbTrack.x, thumbY, sbTrack.w, thumbH}, ui::rgba(228, 184, 86, 240), 4);
    } else {
        canvas.fillRect(sbTrack, ui::rgba(228, 184, 86, 140), 4);
    }

    // 3. RIGHT SEPIA ENCYCLOPEDIA FOLIO:
    //    - When NO card is selected: Full Collection Statistics (Overall + 5 Elements + Normais/Foil/Full-Art bars)
    //    - When a card IS selected: Enlarged 448x628 card (no Set Progress box!) + 70%/30% Split Inspect/Hold-Sell button
    KeywordExplanation activeKwPopup{};
    uint32_t activeKwBits = 0;
    bool showKwPopup = false;

    if (ACL.compact43) {
        return;
    }

    if (!albumCardSelected_ || focus < 0) {
        const ui::Rect statBox{1348, 152, 488, 860};
        canvas.fillRect(statBox, ui::rgba(20, 17, 15, 204), 16);
        canvas.strokeRect(statBox, ui::rgba(228, 184, 86, 175), 2, 16);

        const int cx = statBox.x + statBox.w / 2;
        const int bx = statBox.x + 28;
        const int bw = statBox.w - 56;
        // Total inner content height = 748px -> vertically centered inside statBox (860px)!
        constexpr int kContentH = 748;
        int curY = statBox.y + (statBox.h - kContentH) / 2;

        const char* hdr = tcgText("ESTATÍSTICAS DA COLEÇÃO");
        fonts.bold.draw(canvas, hdr, cx - fonts.bold.measure(hdr, 23) / 2, curY, 23, kCreamGold);
        curY += 32;
        const char* sub = tcgText("SET #01 • CRÔNICAS DO REINO");
        fonts.semibold.draw(canvas, sub, cx - fonts.semibold.measure(sub, 12) / 2, curY, 12, kWarmBrass);
        curY += 24;
        canvas.fillRect({bx, curY, bw, 1}, ui::rgba(228, 184, 86, 110));
        curY += 22;

        auto drawStatBar = [&](int by, const std::string& label, int cur, int tot, ui::Color fillCol, int iconElem = -1) {
            const int pctVal = tot > 0 ? (cur * 100) / tot : 0;
            int tx = bx;
            if (iconElem >= 0 && iconElem < kElementCount) {
                drawTcgElementIcon(canvas, bx + 13, by + 18, 12, static_cast<TcgElement>(iconElem));
                tx = bx + 34;
            }
            fonts.bold.draw(canvas, label, tx, by + 3, 14, kCreamGold);
            const std::string valStr = std::to_string(cur) + " / " + std::to_string(tot) + " (" + std::to_string(pctVal) + "%)";
            fonts.semibold.draw(canvas, valStr, bx + bw - fonts.semibold.measure(valStr, 13), by + 4, 13, ui::rgba(232, 222, 200));
            const ui::Rect track{tx, by + 26, (bx + bw) - tx, 11};
            canvas.fillRect(track, ui::rgba(12, 11, 12, 232), 5);
            canvas.strokeRect(track, ui::rgba(228, 184, 86, 85), 1, 5);
            if (cur > 0 && tot > 0) {
                const int fw = std::max(10, (track.w * std::min(cur, tot)) / tot);
                canvas.fillRect({track.x, track.y, fw, track.h}, fillCol, 5);
            }
        };

        // Overall Set Completion
        drawStatBar(curY, tcgText("Progresso Geral"), uniqueDiscovered, totalSet, ui::rgba(238, 192, 82, 245));
        curY += 66;

        // Per-Element Completion Section (horizontally centered header + official standardized circular medallions!)
        const char* elHdr = tcgText("POR ELEMENTO");
        fonts.bold.draw(canvas, elHdr, cx - fonts.bold.measure(elHdr, 12) / 2, curY, 12, kWarmBrass);
        curY += 24;
        static constexpr const char* kElemNames[kElementCount] = {"Fogo", "Gelo", "Natureza", "Luz", "Sombra"};
        for (int ei = 0; ei < kElementCount; ++ei) {
            const auto ev = elementVisual(static_cast<TcgElement>(ei));
            drawStatBar(curY, tcgText(kElemNames[ei]), elemOwned[static_cast<size_t>(ei)],
                        elemTotal[static_cast<size_t>(ei)], ev.color, ei);
            curY += 56;
        }

        curY += 8;
        canvas.fillRect({bx, curY, bw, 1}, ui::rgba(228, 184, 86, 95));
        curY += 20;

        // Variant Completion Section (Normais, Foil Únicas, Full-Art Únicas)
        const char* varHdr = tcgText("POR VARIANTE");
        fonts.bold.draw(canvas, varHdr, cx - fonts.bold.measure(varHdr, 12) / 2, curY, 12, kWarmBrass);
        curY += 24;
        drawStatBar(curY, tcgText("Normais Únicas"), normalUniqueOwned, totalSet, ui::rgba(148, 163, 184, 240));
        curY += 56;
        drawStatBar(curY, tcgText("Foil Únicas"), foilUniqueOwned, foilPossible, ui::rgba(56, 189, 248, 245));
        curY += 56;
        drawStatBar(curY, tcgText("Full-Art Únicas"), faUniqueOwned, faPossible, ui::rgba(250, 204, 21, 248));
        curY += 64;

        const char* pickHint = tcgText("Selecione uma carta para inspecionar ou vender extras.");
        const int phw = std::min(bw, fonts.regular.measure(pickHint, 13));
        fonts.regular.drawTruncated(canvas, pickHint, cx - phw / 2, curY, 13, bw, ui::rgba(216, 204, 182));
    } else {
        const auto& sel = entries[static_cast<size_t>(focus)];
        if (const TcgCardDef* def = cat.findCard(sel.cardId)) {
            const int pageCx = ACL.inspCardRect.x + ACL.inspCardRect.w / 2;
            const bool owned = (sel.totalOwned() > 0);

            // Giant Enlarged Card Name ABOVE the card (30px bold — NO Set Progress box!)
            const int nameW = std::min(480, fonts.bold.measure(def->name, 30));
            fonts.bold.drawTruncated(canvas, def->name, pageCx - nameW / 2, 146, 30, 480, kCreamGold);

            // Massive 448x628 5:7 Card filling the freed vertical space!
            canvas.fillRect({ACL.inspCardRect.x + 6, ACL.inspCardRect.y + 7, ACL.inspCardRect.w, ACL.inspCardRect.h}, ui::rgba(0, 0, 0, 140), 14);
            TcgCardRenderOptions iOpt{};
            iOpt.foil = owned && (!sel.fullArtSlot && sel.ownedFoil > 0 && sel.ownedNormal == 0);
            iOpt.fullArt = sel.fullArtSlot;
            iOpt.focused = true;
            drawTcgCard(canvas, fonts, cat, *def, ACL.inspCardRect, nowSec, iOpt);
            if (!owned) {
                desaturateCanvasRect(canvas, {ACL.inspCardRect.x + 2, ACL.inspCardRect.y + 2, ACL.inspCardRect.w - 4, ACL.inspCardRect.h - 4}, 0.56f);
                canvas.strokeRect(ACL.inspCardRect, ui::rgba(148, 138, 124, 190), 2, 12);
            }

            // Physical circular Keyword medallion token highlight:
            activeKwBits = def->effectiveKeywords();
            activeKwPopup = explainPrimaryKeyword(*def);
            if (!activeKwPopup.title.empty() && !activeKwPopup.desc.empty() && activeKwBits != 0) {
                const bool kwFoc = (albumZone_ == AlbumZone::Inspector && albumInspFocus_ == 0) || albumKwHover_ || albumKwPinned_;
                showKwPopup = usingPointerInput_ ? (albumKwHover_ || albumKwPinned_) : (profile_.showKeywordHints || kwFoc);
                if (kwFoc) {
                    const int tokCx = ACL.kwLinkRect.x + ACL.kwLinkRect.w / 2;
                    const int tokCy = ACL.kwLinkRect.y + ACL.kwLinkRect.h / 2;
                    drawTcgKeywordToken(canvas, tokCx, tokCy, ACL.kwLinkRect.w - 8, activeKwBits, true);
                }
            }

            // Compute sellability (all-decks protected via canSellVariant!)
            int sellVal = 0;
            bool canAnySell = false;
            if (!albumDeckPickerMode_) {
                std::vector<TcgCardVariantKey> sOrd;
                if (sel.fullArtSlot) sOrd.push_back({def->id, false, true});
                else {
                    sOrd.push_back({def->id, false, false});
                    sOrd.push_back({def->id, true, false});
                }
                for (const auto& vk : sOrd) {
                    int av = 0;
                    if (cat.canSellVariant(profile_, vk, av) && av > 0) {
                        sellVal = cat.sellValueGold(vk.cardId, vk.foil, vk.fullArt);
                        canAnySell = true;
                        break;
                    }
                }
            }
            const int splitFocus = (albumZone_ == AlbumZone::Inspector && (albumInspFocus_ == 1 || albumInspFocus_ == 2))
                                       ? albumInspFocus_
                                       : 0;
            const float holdFrac = canAnySell ? std::clamp(albumSellHoldSec_ / kAlbumSellHoldDuration, 0.0f, 1.0f) : 0.0f;
            drawAlbumInspectSellSplit(canvas, fonts, ACL.inspSplitRect,
                                      tcgText("Inspecionar em Tela Cheia"), sellVal,
                                      owned, canAnySell, splitFocus, holdFrac, nowSec);

            if (canAnySell) {
                const char* holdHint = tcgText("Segure 3s em Vender para confirmar");
                const int hw = fonts.regular.measure(holdHint, 12);
                fonts.regular.draw(canvas, holdHint, pageCx - hw / 2, ACL.inspSplitRect.y + ACL.inspSplitRect.h + 10, 12, ui::rgba(220, 206, 178));
            }
        }
    }

    // Floating Keyword Popup RIGHT NEXT TO the inspector card (snug 8px gap from card edge!)
    if (showKwPopup && !activeKwPopup.title.empty() && !activeKwPopup.desc.empty()) {
        drawKeywordHintPopup(canvas, fonts, {ACL.inspCardRect.x - 368, ACL.kwLinkRect.y - 24, 360, 128}, activeKwPopup, activeKwBits);
    }
}

void TcgUi::renderDuelArena(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const int myIdx = duelMyPlayerIdx();
    const int oppIdx = 1 - myIdx;
    const auto& hum = engine_.player(myIdx);
    const auto& opp = engine_.player(oppIdx);
    DuelLayout L{offloadHandToSecondScreen_};

    auto slotCenter = [&](int playerIdx, int slot, TcgCardKind kind = TcgCardKind::Creature) -> std::pair<float, float> {
        ui::Rect r{};
        if (kind == TcgCardKind::Field) {
            r = (playerIdx == myIdx) ? L.plyField : L.oppField;
        } else if (kind == TcgCardKind::Trap) {
            const int ts = std::clamp(slot, 0, 2);
            r = (playerIdx == myIdx) ? L.plyTraps[static_cast<size_t>(ts)] : L.oppTraps[static_cast<size_t>(ts)];
        } else if (slot >= 0 && slot < 4) {
            r = (playerIdx == myIdx) ? L.plyCreatures[static_cast<size_t>(slot)] : L.oppCreatures[static_cast<size_t>(slot)];
        } else {
            r = (playerIdx == myIdx) ? L.plyPvBox : L.oppPvBox;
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
    const int oppShakeX = (pvShakeSec_[static_cast<size_t>(oppIdx)] > 0.0f) ? static_cast<int>(std::sin(nowSec * 68.0f) * 6.0f) : 0;
    const ui::Rect oppPv{L.oppPvBox.x + oppShakeX, L.oppPvBox.y, L.oppPvBox.w, L.oppPvBox.h};
    const bool directSelected = (duelMode_ == DuelInputMode::SelectAttackTarget && duelTargetSlot_ < 0) ||
                                (draggingAttacker_ && duelTargetSlot_ == -1);
    const bool directAllowed  = (duelMode_ == DuelInputMode::SelectAttackTarget && engine_.canAttackDirect(myIdx, duelBoardSlot_)) ||
                                (draggingAttacker_ && dragAttackerSlot_ >= 0 && engine_.canAttackDirect(myIdx, dragAttackerSlot_));
        auto drawClothStatus = [&](const auto& player, ui::Rect bar, bool isEnemy, bool targeted) {
        drawSegmentedPvBar(canvas, fonts, bar, player.hp, cat.balance().startingPlayerHp, isEnemy, targeted, nowSec);
        const int iconDiam = std::max(50, bar.h);
        const int enStartX = bar.x + bar.w + iconDiam / 2 + 18;
        const int nameRight = L.compact43 ? 1656 : 1870;
        const int nameW = fonts.bold.measure(player.name, 21);
        const int nameX = nameRight - nameW;
        const int maxSpan = std::max(iconDiam, nameX - enStartX - iconDiam / 2 - 20);
        const int count = int(player.freeEnergies.size());
        const int step = count <= 1 ? (iconDiam + 10) : std::min(iconDiam + 10, maxSpan / (count - 1));
        for (int i = 0; i < count; ++i)
            drawFieldEnergyIcon(canvas, enStartX + i * step, bar.y + bar.h / 2, iconDiam,
                                player.freeEnergies[i].element, player.freeEnergies[i].spent);
        drawOutlinedText(canvas, fonts.bold, player.name, nameX,
                         bar.y + (bar.h - 24) / 2, 21, kTextPrimary, ui::rgba(28, 21, 22), 2);
    };
    if (kExpandedArena) drawClothStatus(opp, oppPv, true, directSelected);
    else {
        canvas.fillRect(oppPv, directSelected ? ui::rgba(220, 38, 38, 130) : kPanel, 12);
        canvas.strokeRect(oppPv, directSelected ? kGold : (directAllowed ? kDanger : (engine_.activePlayer() == oppIdx ? kDanger : kBorderMuted)),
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
        const char* dirTag = directSelected ? tcgText("ATACAR PV DIRETO") : tcgText("PV DIRETO ALVO");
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
                if (a.kind == DuelAnimKind::DrawFlight && a.playerIdx == oppIdx && a.dstSlot == i) {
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
        canvas.strokeRect(L.oppResBox, engine_.activePlayer() == oppIdx ? kDanger : kBorderMuted, 1, 12);
        fonts.semibold.draw(canvas, (engine_.isPvpDuel() ? tcgText("Reserva Op. (") : tcgText("Reserva IA (")) +
                                    std::to_string(engine_.readyFreeEnergyCount(oppIdx)) + "/" +
                                    std::to_string(opp.freeEnergies.size()) + ")",
                            L.oppResBox.x + 14, L.oppResBox.y + 8, 13, kTextSec);
        for (size_t i = 0; i < opp.freeEnergies.size() && i < 10; ++i) {
            drawFieldEnergyIcon(canvas, L.oppResBox.x + 26 + static_cast<int>(i) * 34, L.oppResBox.y + 38, 30,
                                opp.freeEnergies[i].element, opp.freeEnergies[i].spent);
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
        drawOutlinedText(canvas, fonts.bold, tag, r.x + (r.w - fonts.bold.measure(tag, 11)) / 2,
                         r.y - 16, 11, kTextPrimary, ui::rgba(10, 12, 20, 235), 1);
    };

    auto drawGraveyardPile = [&](int ownerIdx, ui::Rect r, const std::vector<TcgCardInstance>& grave, bool hovered, const char* tag) {
        drawOutlinedText(canvas, fonts.bold, tag, r.x + (r.w - fonts.bold.measure(tag, 11)) / 2,
                         r.y - 16, 11, ui::rgba(216, 180, 254), ui::rgba(10, 12, 20, 235), 1);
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

    drawDeckPile(L.oppDeck, opp.deck.size(), ui::rgba(248, 113, 113), engine_.isPvpDuel() ? tcgText("DECK OP.") : tcgText("DECK IA"));
    drawDeckPile(L.plyDeck, hum.deck.size(), kGold, "DECK");
    drawGraveyardPile(oppIdx, L.oppGrave, opp.graveyard, duelHoverKind_ == DuelHoverKind::EnemyGraveTop,
                      engine_.isPvpDuel() ? tcgText("CEM. OP.") : tcgText("CEM. IA"));
    drawGraveyardPile(myIdx, L.plyGrave, hum.graveyard, duelHoverKind_ == DuelHoverKind::PlayerGraveTop, tcgText("CEMITÉRIO"));

    // 4. FIELD CARDS
    auto drawFieldSlot = [&](int ownerIdx, ui::Rect r, const std::optional<TcgCardInstance>& fc, const char* emptyLbl, bool hovered) {
        drawOutlinedText(canvas, fonts.bold, emptyLbl, r.x + (r.w - fonts.bold.measure(emptyLbl, 11)) / 2,
                         r.y - 16, 11, ui::rgba(125, 211, 252), ui::rgba(10, 12, 20, 235), 1);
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
    drawFieldSlot(oppIdx, L.oppField, opp.fieldCard, engine_.isPvpDuel() ? tcgText("CAMPO OP.") : tcgText("CAMPO IA"),
                  duelHoverKind_ == DuelHoverKind::EnemyField);
    drawFieldSlot(myIdx, L.plyField, hum.fieldCard, tcgText("SEU CAMPO"), duelHoverKind_ == DuelHoverKind::PlayerField);

    // 5. PORTRAIT CREATURE SLOTS (with snapshot suppression, Ready-to-Attack pulsing aura, lunge & shake!)
    auto drawCreatureSlot = [&](int ownerIdx, int s, ui::Rect baseR) {
        const auto& p = engine_.player(ownerIdx);
        const bool isTargetMode = (ownerIdx == oppIdx && (duelMode_ == DuelInputMode::SelectEnemySlot || duelMode_ == DuelInputMode::SelectAttackTarget)) ||
                                  (ownerIdx == myIdx && duelMode_ == DuelInputMode::SelectFriendlySlot);
        const bool isBoardFoc = (ownerIdx == myIdx && duelMode_ == DuelInputMode::BrowseBoard && duelBoardSlot_ == s) ||
                                (ownerIdx == oppIdx && duelMode_ == DuelInputMode::BrowseEnemyBoard && duelTargetSlot_ == s);
        const bool isTargetFoc = (isTargetMode && duelTargetSlot_ == s);
        const bool isHovered = ((ownerIdx == oppIdx && duelHoverKind_ == DuelHoverKind::EnemyCreature && duelHoverSlot_ == s) ||
                                (ownerIdx == myIdx && duelHoverKind_ == DuelHoverKind::PlayerCreature && duelHoverSlot_ == s));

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
            const char* em = (ownerIdx == myIdx) ? tcgText("CRIATURA") : (engine_.isPvpDuel() ? tcgText("OPONENTE") : tcgText("SLOT IA"));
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

        const bool readyToAtk = (ownerIdx == myIdx && engine_.canCreatureAttack(myIdx, s));
        const bool readyAbility = (ownerIdx == myIdx && engine_.canActivateCreatureAbility(myIdx, s));

        // Ready-to-Attack pulsing golden/emerald aura behind the card
        if (readyToAtk && engine_.activePlayer() == myIdx) {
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
        o.extraKeywords = engine_.effectiveKeywords(ownerIdx, s);
        o.shielded = cr.shieldThisTurn;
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

        // Keep the larger energy chips inside the card edge, clear of the adjacent slot.
        for (size_t ei = 0; ei < cr.attachedEnergies.size() && ei < 6; ++ei) {
            const TcgCardDef* ed = cat.findCard(cr.attachedEnergies[ei].cardId);
            const TcgElement ee = ed ? ed->element : def->element;
            const auto ev = elementVisual(ee);
            const int chipCx = r.x + 21;
            const int chipCy = r.y + 48 + static_cast<int>(ei) * 37;
            canvas.fillCircle(static_cast<float>(chipCx + 1), static_cast<float>(chipCy + 2), 18.0f, ui::rgba(0, 0, 0, 165));
            canvas.fillCircle(static_cast<float>(chipCx), static_cast<float>(chipCy), 17.0f, ui::rgba(18, 22, 34, 245));
            canvas.strokeCircle(static_cast<float>(chipCx), static_cast<float>(chipCy), 17.0f, 2.0f, ev.color);
            canvas.strokeCircle(static_cast<float>(chipCx), static_cast<float>(chipCy), 18.0f, 1.2f, ui::rgba(232, 192, 102, 220));
            drawTcgElementIcon(canvas, chipCx, chipCy, 15, ee);
        }

        // Physical Equipment Chips stacked along the RIGHT EDGE of the creature card (1 chip per equipped item!)
        for (size_t qi = 0; qi < cr.equipments.size() && qi < 4; ++qi) {
            const int chipCx = r.x + r.w + 1;
            const int chipCy = r.y + 48 + static_cast<int>(qi) * 34;
            canvas.fillCircle(static_cast<float>(chipCx + 1), static_cast<float>(chipCy + 2), 16.0f, ui::rgba(0, 0, 0, 175));
            canvas.fillCircle(static_cast<float>(chipCx), static_cast<float>(chipCy), 15.0f, ui::rgba(44, 18, 72, 248));
            canvas.strokeCircle(static_cast<float>(chipCx), static_cast<float>(chipCy), 15.0f, 2.0f, ui::rgba(232, 192, 102, 245));
            canvas.strokeCircle(static_cast<float>(chipCx), static_cast<float>(chipCy), 12.5f, 1.2f, ui::rgba(192, 132, 252, 210));
            drawTcgUiIcon(canvas, "icon_equipment", chipCx - 10, chipCy - 10, 20, 20);
        }

        // Compact Status Badges (no stale "0 ENERG." or "EQ:" text tags!)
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
        else if (readyToAtk && engine_.activePlayer() == myIdx) drawRightTag(tcgText("PRONTO"), ui::rgba(6, 95, 70, 240), kGold);

        if (readyAbility && engine_.activePlayer() == myIdx) {
            const ui::Rect abPip{r.x + 6, r.y + r.h - 20, 44, 16};
            canvas.fillRect(abPip, ui::rgba(14, 116, 144, 235), 5);
            fonts.bold.draw(canvas, tcgText("HAB."), abPip.x + 8, fonts.bold.centeredY(abPip.y, abPip.h, 10), 10, ui::rgba(224, 242, 254));
        }

        // Scripted Tutorial highlight on expected board attacker / target creature
        if (isTutorialMatch() && engine_.activePlayer() == myIdx && !engine_.isGameOver()) {
            const bool tutAttacker = (ownerIdx == myIdx && engine_.stage() == TurnStage::Combat &&
                                      duelMode_ == DuelInputMode::BrowseBoard && isTutorialExpectedAttacker(s));
            const bool tutEnemyTarget = (ownerIdx == oppIdx && duelMode_ == DuelInputMode::SelectAttackTarget &&
                                         isTutorialExpectedAttackTarget(s));
            const bool tutFriendlyTarget = (ownerIdx == myIdx && duelMode_ == DuelInputMode::SelectFriendlySlot &&
                                            isTutorialExpectedFriendlyTarget(s));
            if (tutAttacker || tutEnemyTarget || tutFriendlyTarget) {
                const float tp = 0.5f + 0.5f * std::sin(nowSec * 6.5f);
                const uint8_t ta = static_cast<uint8_t>(125 + static_cast<int>(tp * 120.0f));
                canvas.strokeRect({r.x - 6, r.y - 6, r.w + 12, r.h + 12}, ui::rgba(250, 204, 21, ta), 4, 15);
                const char* tag = tutAttacker ? tcgText("ATAQUE!") : tcgText("ALVO!");
                const int tw = fonts.bold.measure(tag, 12) + 16;
                const ui::Rect pill{r.x + (r.w - tw) / 2, r.y - 32, tw, 20};
                canvas.fillRect(pill, ui::rgba(133, 77, 14, 246), 10);
                canvas.strokeRect(pill, ui::rgba(254, 240, 138, 255), 1, 10);
                fonts.bold.draw(canvas, tag, pill.x + 8, fonts.bold.centeredY(pill.y, pill.h, 12), 12, ui::rgba(254, 249, 195));
            }
        }
    };

    for (int s = 0; s < 4; ++s) {
        drawCreatureSlot(oppIdx, s, L.oppCreatures[static_cast<size_t>(s)]);
        drawCreatureSlot(myIdx, s, L.plyCreatures[static_cast<size_t>(s)]);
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
        if (opp.traps[static_cast<size_t>(t)].has_value() && !trapSuppressed(oppIdx, t)) {
            drawTcgCardBack(canvas, fonts, singleTrap(otr), nowSec, false, ui::rgba(168, 85, 247));
        } else {
            fonts.regular.draw(canvas, tcgText("ARM."), otr.x + 15, fonts.regular.centeredY(otr.y, otr.h, 10), 10, kTextDim);
        }

        const ui::Rect ptr = L.plyTraps[static_cast<size_t>(t)];
        if (hum.traps[static_cast<size_t>(t)].has_value() && !trapSuppressed(myIdx, t)) {
            const bool isElig = engine_.hasPendingTrapPrompt() &&
                                engine_.pendingTrapPrompt().trapOwner == myIdx &&
                                std::find(engine_.pendingTrapPrompt().eligibleTrapSlots.begin(),
                                          engine_.pendingTrapPrompt().eligibleTrapSlots.end(), t) !=
                                    engine_.pendingTrapPrompt().eligibleTrapSlots.end();
            const bool isTrapHov = (duelHoverKind_ == DuelHoverKind::PlayerTrap && duelHoverSlot_ == t);
            drawTcgCardBack(canvas, fonts, singleTrap(ptr), nowSec, isElig || isTrapHov, isElig ? kGold : (isTrapHov ? kBorderFocus : kEmerald));
            const char* armLbl = isElig ? tcgText("PRONTA!") : tcgText("ARMADA");
            drawOutlinedText(canvas, fonts.bold, armLbl, ptr.x + (ptr.w - fonts.bold.measure(armLbl, 11)) / 2,
                             ptr.y + ptr.h + 4, 11, isElig ? kGold : kEmerald, ui::rgba(10, 12, 20, 235), 1);
        } else {
            fonts.regular.draw(canvas, tcgText("ARM."), ptr.x + 15, fonts.regular.centeredY(ptr.y, ptr.h, 10), 10, kTextDim);
        }
    }

    // 7. CENTER CLASH STRIP (Turn & Stage/Phase Pill + Online 75s Timer + Log Ticker + Auto-Pass Action Button)
    const bool myTurn = (engine_.activePlayer() == myIdx);
    const bool inCombatPhase = (myTurn && engine_.stage() == TurnStage::Combat);
    canvas.fillRect(L.centerStrip, inCombatPhase ? ui::rgba(28, 12, 18, 234) : ui::rgba(8, 14, 28, 224), 12);
    if (inCombatPhase) {
        const float cp = 0.5f + 0.5f * std::sin(nowSec * 5.6f);
        canvas.fillRect({L.centerStrip.x + 2, L.centerStrip.y + 2, L.centerStrip.w - 4, 3},
                        ui::rgba(250, 204, 21, static_cast<uint8_t>(160 + int(cp * 85))), 2);
        canvas.fillRect({L.centerStrip.x + 2, L.centerStrip.y + L.centerStrip.h - 5, L.centerStrip.w - 4, 3},
                        ui::rgba(239, 68, 68, static_cast<uint8_t>(150 + int(cp * 85))), 2);
        canvas.strokeRect(L.centerStrip, ui::rgba(250, 204, 21, 235), 2, 12);
    } else {
        canvas.strokeRect(L.centerStrip, myTurn ? kEmeraldBd : kDanger, 1, 12);
    }

    const std::string opponentTurn = tcgText("Vez de ") + opp.name;
    const std::string turnPhaseTxt = "T" + std::to_string(engine_.turnNumber()) + " • " +
                                     (myTurn ? std::string(tcgText("SUA VEZ")) : opponentTurn) + " • " +
                                     duelPhaseLabel();
    const int tpW = std::clamp(fonts.bold.measure(turnPhaseTxt, 14) + 52, 236, 440);
    const ui::Rect turnPill{L.centerStrip.x + 8, L.centerStrip.y + 8, tpW, 44};
    online::drawOnlinePlaqueButton(canvas, fonts, turnPill,
                                   myTurn ? online::OnlineArtId::PlaqueHeroIdle : online::OnlineArtId::PlaqueModalCancel,
                                   turnPhaseTxt, false, myTurn ? kEmerald : kDanger, false, 13, nowSec);

    int logX = turnPill.x + turnPill.w + 16;
    if (engine_.isPvpDuel() && !engine_.isGameOver()) {
        online::TurnClockHudState hud = engine_.isLocalVersus() ? online::TurnClockHudState{} : onlineClockHud_;
        if (engine_.isLocalVersus()) {
            hud.turnRemainingSec = localRoomTurnRemaining_;
            hud.myBankSec = 0;
            hud.oppBankSec = 0;
        }
        hud.inReactionWindow = hud.inReactionWindow || engine_.hasPendingTrapPrompt();
        const int tw = hud.renderClockPill(canvas, fonts, turnPill.x + turnPill.w + 10, L.centerStrip.y + 11, 38,
                                           tcgText("TRAP "), tcgText("BANCO "));
        logX = turnPill.x + turnPill.w + 10 + tw + 14;

        if (!engine_.isLocalVersus()) {
            // Top-right [L2] Trap Response Toggle Pill (Auto vs Silenciar)
            const ui::Rect tmPill = onlineTrapModePillRect();
            canvas.fillRect(tmPill, onlineMuteTraps_ ? ui::rgba(38, 28, 16, 238) : ui::rgba(12, 32, 30, 238), 10);
            canvas.strokeRect(tmPill, onlineMuteTraps_ ? kGold : kEmerald, 1, 10);
            const char* tmLbl = onlineMuteTraps_ ? tcgText("Traps: Silenciar") : tcgText("Traps: Auto (15s)");
            fonts.bold.drawTruncated(canvas, tmLbl,
                                     tmPill.x + std::max(10, (tmPill.w - fonts.bold.measure(tmLbl, 13)) / 2),
                                     fonts.bold.centeredY(tmPill.y, tmPill.h, 13),
                                     13, tmPill.w - 16, onlineMuteTraps_ ? kGold : kEmerald);

            hud.renderReconnectBanner(canvas, fonts, kW / 2, 74, tcgText("Reconectando oponente ("));
        }
    }
    const int logRightEdge = (engine_.isPvpDuel() && !engine_.isLocalVersus() && !engine_.isGameOver())
                                 ? onlineTrapModePillRect().x
                                 : L.endTurnBtn.x;
    const int logMaxW = logRightEdge - logX - 16;
    if (logMaxW > 60) {
        fonts.semibold.drawTruncated(canvas, engine_.lastLogMessage(), logX,
                                     fonts.semibold.centeredY(L.centerStrip.y, L.centerStrip.h, 16),
                                     16, logMaxW, kTextPrimary);
    }

    const bool waitingOppTrap = engine_.hasPendingTrapPrompt() && engine_.pendingTrapPrompt().trapOwner == oppIdx;
    const bool autoPassReady = isAutoPassPrimed();
    const std::string endLbl = waitingOppTrap
                                   ? std::string(tcgText("Aguardando oponente..."))
                                   : autoPassReady
                                         ? tcgText("Sem Ações — Passar Turno")
                                         : (myTurn ? std::string(tcgText("Encerrar Turno")) : opponentTurn);
    const std::string phaseActionLbl =
        (kExpandedArena && myTurn && !waitingOppTrap)
            ? std::string(engine_.stage() == TurnStage::Main
                              ? tcgText("Entrar em combate")
                              : engine_.stage() == TurnStage::Combat ? tcgText("Ir para finalização") : tcgText("Encerrar turno"))
            : endLbl;
    const ui::Rect endPlaque{L.endTurnBtn.x - 4, L.endTurnBtn.y - 3, L.endTurnBtn.w + 8, L.endTurnBtn.h + 6};
    online::drawOnlinePlaqueButton(canvas, fonts, endPlaque,
                                   (!myTurn || waitingOppTrap) ? online::OnlineArtId::PlaqueHeroLocked
                                                               : (engine_.stage() == TurnStage::Combat ? online::OnlineArtId::PlaqueModalCancel : online::OnlineArtId::PlaqueHeroIdle),
                                   phaseActionLbl, autoPassReady,
                                   autoPassReady ? kGold : kEmerald, !myTurn || waitingOppTrap, 14, nowSec,
                                   myTurn && !waitingOppTrap && (autoPassReady || engine_.stage() == TurnStage::Main));
    if (isTutorialMatch() && myTurn && !waitingOppTrap && !engine_.isGameOver() && isTutorialExpectedPhaseAction()) {
        const float pp = 0.5f + 0.5f * std::sin(nowSec * 6.5f);
        const uint8_t pa = static_cast<uint8_t>(125 + static_cast<int>(pp * 120.0f));
        canvas.strokeRect({endPlaque.x - 4, endPlaque.y - 4, endPlaque.w + 8, endPlaque.h + 8},
                          ui::rgba(250, 204, 21, pa), 4, 14);
    }

    // 8. COMPACT PLAYER PV & FREE FIELD ENERGY RESERVE STRIP (integrated inside lower playmat)
    const int plyShakeX = (pvShakeSec_[static_cast<size_t>(myIdx)] > 0.0f) ? static_cast<int>(std::sin(nowSec * 68.0f) * 6.0f) : 0;
    if (kExpandedArena) {
        auto bar = L.plyPvBox;
        bar.x += plyShakeX;
        drawClothStatus(hum, bar, false, false);
    } else {
        canvas.fillRect(L.plyBar, ui::rgba(11, 18, 34, 224), 12);
        canvas.strokeRect(L.plyBar, myTurn ? kEmeraldBd : kBorderMuted, 1, 12);

        const ui::Rect plyPv{L.plyPvBox.x + plyShakeX, L.plyPvBox.y, L.plyPvBox.w, L.plyPvBox.h};
        canvas.fillRect(plyPv, kPanelSub, 10);
        const float plyRatio = std::clamp(static_cast<float>(hum.hp) / static_cast<float>(cat.balance().startingPlayerHp), 0.0f, 1.0f);
        canvas.fillRect({plyPv.x + 10, plyPv.y + 30, plyPv.w - 20, 10}, ui::rgba(10, 16, 30, 220), 5);
        canvas.fillRect({plyPv.x + 10, plyPv.y + 30, static_cast<int>((plyPv.w - 20) * plyRatio), 10}, kEmerald, 5);
        fonts.bold.drawTruncated(canvas, hum.name, plyPv.x + 12, plyPv.y + 5, 16, 220, kTextPrimary);
        const std::string plyPvTxt = std::to_string(hum.hp) + tcgText(" PV");
        fonts.bold.draw(canvas, plyPvTxt, plyPv.x + plyPv.w - 12 - fonts.bold.measure(plyPvTxt, 18), plyPv.y + 4, 18, kEmerald);

        const int resX = 432;
        fonts.bold.draw(canvas, tcgText("RESERVA LIVRE (") + std::to_string(engine_.readyFreeEnergyCount(myIdx)) + "/" +
                                std::to_string(hum.freeEnergies.size()) + ")",
                        resX, L.plyBar.y + 6, 13, kGold);
        if (hum.freeEnergies.empty()) {
            fonts.regular.draw(canvas, tcgText("Vazia — jogue 1 Energia/turno aqui ou em uma criatura"), resX, L.plyBar.y + 28, 13, kTextDim);
        } else {
            for (size_t i = 0; i < hum.freeEnergies.size() && i < 14; ++i) {
                drawFieldEnergyIcon(canvas, resX + 16 + static_cast<int>(i) * 34, L.plyBar.y + 37, 30,
                                    hum.freeEnergies[i].element, hum.freeEnergies[i].spent);
            }
        }
        const std::string energyTurnStr = tcgText("Energia/Turno: ") + std::to_string(engine_.canPlayEnergyThisTurn(myIdx) ? 1 : 0) + "/1";
        fonts.semibold.draw(canvas, energyTurnStr,
                            L.plyBar.x + L.plyBar.w - 16 - fonts.semibold.measure(energyTurnStr, 14),
                            fonts.semibold.centeredY(L.plyBar.y, L.plyBar.h, 14), 14,
                            engine_.canPlayEnergyThisTurn(myIdx) ? kGold : kTextDim);

    }
    // 9. FLOATING PLAYER HAND (Zero opaque dock! Hidden on top screen when offloaded to RG DS second screen.)
    if (!offloadHandToSecondScreen_ &&
        (!kExpandedArena || (duelMode_ == DuelInputMode::BrowseHand && (myTurn || !engine_.isPvpDuel() ? myTurn : true)))) {
        canvas.setClip({0, 0, kExpandedArena ? kW : L.sidebar.x, kExpandedArena ? kH : L.bottomHud.y});
        const int hc = static_cast<int>(hum.hand.size());
        const bool tucked = (duelMode_ != DuelInputMode::BrowseHand) || (kExpandedArena && !myTurn && !engine_.isPvpDuel());
        const int topHandIdx = (duelHoverKind_ == DuelHoverKind::HandCard && duelHoverSlot_ >= 0 && duelHoverSlot_ < hc)
                                   ? duelHoverSlot_
                                   : ((duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ >= 0 && duelHandIdx_ < hc)
                                          ? duelHandIdx_
                                          : -1);
        auto isHandCardInFlight = [&](int idx) {
            if (draggingHandCard_ && dragPressHandIdx_ == idx) return true;
            for (const auto& a : duelAnims_) {
                if (a.kind == DuelAnimKind::DrawFlight && a.playerIdx == myIdx &&
                    a.dstSlot == idx) {
                    return true;
                }
            }
            return false;
        };
        const int expectedTutHand = (isTutorialMatch() && myTurn) ? tutorialExpectedHandIndex() : -1;
        auto drawTutorialHandHighlight = [&](const ui::Rect& r) {
            const float p = 0.5f + 0.5f * std::sin(nowSec * 6.5f);
            const uint8_t haloA = static_cast<uint8_t>(110 + static_cast<int>(p * 115.0f));
            canvas.strokeRect({r.x - 5, r.y - 5, r.w + 10, r.h + 10}, ui::rgba(250, 204, 21, haloA), 4, 15);
            const char* tag = tcgText("JOGUE ESTA!");
            const int tw = fonts.bold.measure(tag, 13) + 18;
            const ui::Rect pill{r.x + (r.w - tw) / 2, r.y - 26, tw, 22};
            canvas.fillRect(pill, ui::rgba(133, 77, 14, 245), 11);
            canvas.strokeRect(pill, ui::rgba(254, 240, 138, 255), 1, 11);
            fonts.bold.draw(canvas, tag, pill.x + 9, fonts.bold.centeredY(pill.y, pill.h, 13), 13, ui::rgba(254, 249, 195));
        };
        for (int i = 0; i < hc; ++i) {
            if (i == topHandIdx) continue;
            const auto& inst = hum.hand[static_cast<size_t>(i)];
            if (isHandCardInFlight(i)) continue;
            if (const TcgCardDef* def = cat.findCard(inst.cardId)) {
                const ui::Rect r = duelHandCardRect(L, hc, i, false, tucked);
                const bool playable = engine_.canPlayCardFromHand(myIdx, i);
                TcgCardRenderOptions o{};
                o.foil = inst.foil;
                o.fullArt = inst.fullArt;
                o.compact = true;
                if (kExpandedArena) engine_.effectiveCost(myIdx, *def, &o.handElementCost, &o.handAnyCost);
                o.dimmed = (myTurn && !playable);
                canvas.fillRect({r.x + 4, r.y + 8, r.w, r.h}, ui::rgba(0, 0, 0, 125), 12);
                drawTcgCard(canvas, fonts, cat, *def, r, nowSec, o);
                if (i == expectedTutHand) {
                    drawTutorialHandHighlight(r);
                } else if (playable && myTurn) {
                    canvas.strokeRect({r.x - 2, r.y - 2, r.w + 4, r.h + 4}, kEmeraldBd, 2, 13);
                }
            }
        }
        if (topHandIdx >= 0 && topHandIdx < hc) {
            const auto& inst = hum.hand[static_cast<size_t>(topHandIdx)];
            if (!isHandCardInFlight(topHandIdx)) {
                if (const TcgCardDef* def = cat.findCard(inst.cardId)) {
                    const ui::Rect r = duelHandCardRect(L, hc, topHandIdx, !tucked, tucked);
                    const bool playable = engine_.canPlayCardFromHand(myIdx, topHandIdx);
                    TcgCardRenderOptions o{};
                    o.foil = inst.foil;
                    o.fullArt = inst.fullArt;
                    o.compact = true;
                    if (kExpandedArena) engine_.effectiveCost(myIdx, *def, &o.handElementCost, &o.handAnyCost);
                    o.dimmed = (myTurn && !playable);
                    o.focused = playable;
                    canvas.fillRect({r.x + 6, r.y + 12, r.w, r.h}, ui::rgba(0, 0, 0, 155), 13);
                    drawTcgCard(canvas, fonts, cat, *def, r, nowSec, o);
                    if (topHandIdx == expectedTutHand) {
                        drawTutorialHandHighlight(r);
                    }
                    if (playable && myTurn) {
                        if (topHandIdx != expectedTutHand) {
                            canvas.strokeRect({r.x - 2, r.y - 2, r.w + 4, r.h + 4}, kEmeraldBd, 2, 13);
                        }
                        if (def->kind == TcgCardKind::Creature && TcgEngine::isOnEnterEffect(def->effectId)) {
                            const bool etbReady = engine_.canActivateEtbOnSummon(myIdx, topHandIdx);
                            const bool isRelink = (def->effectId == TcgEffectId::OnEnterAttachFreeEnergy);
                            drawOnEnterPreviewPill(canvas, fonts, r, 0, kExpandedArena ? kW : L.sidebar.x,
                                                   etbReady, isRelink, /*largeSecondary=*/false, nowSec);
                        }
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
            const ui::Rect src = (a.playerIdx == myIdx) ? L.plyDeck : L.oppDeck;
            const ui::Rect dst = (a.playerIdx == myIdx)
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
            if (a.playerIdx == myIdx) {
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
                drawTcgCardBack(canvas, fonts, fr, nowSec, true, a.playerIdx == myIdx ? kGold : ui::rgba(248, 113, 113));
            }
        } else if (a.kind == DuelAnimKind::PlayFlight) {
            ui::Rect src{};
            if (a.srcSlot < 0) {
                src = (a.playerIdx == myIdx) ? L.plyGrave : L.oppGrave; // Revive from Graveyard!
            } else if (a.playerIdx == myIdx) {
                src = duelHandCardRect(L, std::max(1, static_cast<int>(hum.hand.size()) + 1), a.srcSlot, true, false);
            } else {
                src = oppHandCardRect(L, std::max(1, static_cast<int>(opp.hand.size()) + 1), std::clamp(a.srcSlot, 0, 9));
            }
            ui::Rect dst{};
            if (a.cardKind == TcgCardKind::Field) dst = (a.dstPlayerIdx == myIdx) ? L.plyField : L.oppField;
            else if (a.cardKind == TcgCardKind::Trap) dst = (a.dstPlayerIdx == myIdx) ? L.plyTraps[std::clamp(a.dstSlot, 0, 2)] : L.oppTraps[std::clamp(a.dstSlot, 0, 2)];
            else dst = (a.dstPlayerIdx == myIdx) ? L.plyCreatures[std::clamp(a.dstSlot, 0, 3)] : L.oppCreatures[std::clamp(a.dstSlot, 0, 3)];

            const float pop = 1.0f + 0.14f * std::sin(t * 3.1415926f);
            const int fw = static_cast<int>(std::lround(static_cast<float>(lerpInt(src.w, dst.w, u)) * pop));
            const int fh = static_cast<int>(std::lround(static_cast<float>(lerpInt(src.h, dst.h, u)) * pop));
            const int cx = lerpInt(src.x + src.w / 2, dst.x + dst.w / 2, u);
            const int cy = lerpInt(src.y + src.h / 2, dst.y + dst.h / 2, u) + static_cast<int>(arc);
            const ui::Rect fr{cx - fw / 2, cy - fh / 2, fw, fh};
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(fw) * 0.65f, ui::withAlpha(eCol, 42));
            if (a.cardKind == TcgCardKind::Trap) {
                drawTcgCardBack(canvas, fonts, fr, nowSec, true, a.playerIdx == myIdx ? kEmerald : ui::rgba(168, 85, 247));
            } else if (const TcgCardDef* def = cat.findCard(a.cardId)) {
                TcgCardRenderOptions fo{}; fo.foil = a.foil; fo.fullArt = a.fullArt; fo.compact = true; fo.focused = true;
                drawTcgCard(canvas, fonts, cat, *def, fr, nowSec, fo);
            }
        } else if (a.kind == DuelAnimKind::DestroyFlight) {
            const ui::Rect src = (a.playerIdx == myIdx) ? L.plyCreatures[std::clamp(a.srcSlot, 0, 3)]
                                                        : L.oppCreatures[std::clamp(a.srcSlot, 0, 3)];
            const ui::Rect dst = (a.playerIdx == myIdx) ? L.plyGrave : L.oppGrave;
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
            const ui::Rect sourceCard = a.playerIdx == myIdx ? duelHandCardRect(L, handCount, a.srcSlot, true)
                                                             : oppHandCardRect(L, handCount, a.srcSlot);
            const auto [sx, sy] = a.energyFromHand ? std::pair<float,float>{sourceCard.x + sourceCard.w * 0.5f, sourceCard.y + sourceCard.h * 0.5f} :
                                  (a.srcSlot >= 0 && a.srcSlot < 4)
                                      ? slotCenter(a.playerIdx, a.srcSlot)
                                      : std::pair<float, float>{static_cast<float>(L.playmat.x + L.playmat.w / 2),
                                                                static_cast<float>(a.playerIdx == myIdx ? 840 : 45)};
            const auto& reserve = engine_.player(a.dstPlayerIdx).freeEnergies;
            const ui::Rect dstPvBox = (a.dstPlayerIdx == myIdx ? L.plyPvBox : L.oppPvBox);
            const int enStartX = dstPvBox.x + dstPvBox.w + 26;
            const int step = std::min(34, 560 / std::max(1, int(reserve.size())));
            const auto [dx, dy] = kExpandedArena && a.reserveDestination ?
                                    std::pair<float,float>{float(enStartX + std::max(0, a.dstSlot) * step),
                                        float(dstPvBox.y + dstPvBox.h / 2)} :
                                  (!a.reserveDestination && a.dstSlot >= 0 && a.dstSlot < 4)
                                      ? slotCenter(a.dstPlayerIdx, a.dstSlot)
                                      : std::pair<float, float>{static_cast<float>(kExpandedArena ? enStartX : (a.dstPlayerIdx == myIdx ? 520 : 1080)),
                                                                static_cast<float>(a.dstPlayerIdx == myIdx ? L.plyBar.y + 34 : L.oppResBox.y + 36)};
            const float ox = sx + (dx - sx) * u;
            const float oy = sy + (dy - sy) * u + arc * 0.7f;
            canvas.fillCircle(ox, oy, 22.0f, ui::withAlpha(eHi, 75));
            drawElementHexBadge(canvas, fonts, static_cast<int>(ox), static_cast<int>(oy), 13, a.element, "");
        } else if (a.kind == DuelAnimKind::SpellRipple) {
            const float sx = static_cast<float>(L.playmat.x + L.playmat.w / 2);
            const float sy = static_cast<float>(a.playerIdx == myIdx ? 740 : 160);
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

    // Dramatic Animated Turn & Phase Heraldic Sweep Banner (High-Impact, Zero Menu Feel!)
    if (duelBanner_.active && duelBanner_.durationSec > 0.0f) {
        const float t = std::clamp(duelBanner_.elapsedSec / duelBanner_.durationSec, 0.0f, 1.0f);
        const float enter = (t < 0.16f) ? easeOutCubic(t / 0.16f) : 1.0f;
        const float exitFade = (t > 0.78f) ? std::clamp(1.0f - (t - 0.78f) / 0.22f, 0.0f, 1.0f) : 1.0f;
        const float alphaF = enter * exitFade;
        const uint8_t ba = static_cast<uint8_t>(std::lround(245.0f * alphaF));
        const int cy = L.centerStrip.y + L.centerStrip.h / 2;
        const int bandH = static_cast<int>(std::lround(118.0f * (0.45f + 0.55f * enter)));
        const int by = cy - bandH / 2;
        const bool isCombatBanner = (duelBanner_.accent == kGold);

        // Full-width sweeping dark-velvet cinematic backdrop with subtle top/bottom fades
        canvas.fillRect({0, by - 14, kW, bandH + 28}, ui::rgba(4, 7, 14, static_cast<uint8_t>(ba * 0.42f)));
        canvas.fillRect({0, by, kW, bandH},
                        isCombatBanner ? ui::rgba(28, 12, 16, static_cast<uint8_t>(ba * 0.90f))
                                       : ui::rgba(10, 16, 30, static_cast<uint8_t>(ba * 0.90f)));

        // Expanding antique-gold filigree top/bottom rails sweeping outward from center
        const int ruleW = static_cast<int>(std::lround(static_cast<float>(kW) * enter));
        const int ruleX = (kW - ruleW) / 2;
        canvas.fillRect({ruleX, by, ruleW, 4}, ui::withAlpha(duelBanner_.accent, ba));
        canvas.fillRect({ruleX, by + bandH - 4, ruleW, 4}, ui::withAlpha(duelBanner_.accent, ba));
        canvas.fillRect({ruleX, by + 7, ruleW, 1}, ui::rgba(254, 240, 138, static_cast<uint8_t>(ba * 0.65f)));
        canvas.fillRect({ruleX, by + bandH - 8, ruleW, 1}, ui::rgba(254, 240, 138, static_cast<uint8_t>(ba * 0.65f)));

        // Animated light glint sweeping left-to-right across the banner
        const int sweepX = static_cast<int>(std::lround(-240.0f + (static_cast<float>(kW) + 480.0f) * t));
        canvas.gradientH({sweepX, by + 4, 260, bandH - 8},
                         ui::withAlpha(duelBanner_.accent, 0),
                         ui::withAlpha(duelBanner_.accent, static_cast<uint8_t>(ba * 0.22f)));
        canvas.gradientH({sweepX + 260, by + 4, 260, bandH - 8},
                         ui::withAlpha(duelBanner_.accent, static_cast<uint8_t>(ba * 0.22f)),
                         ui::withAlpha(duelBanner_.accent, 0));

        // Central sculpted emblem diamond + heraldic wing flares behind title
        const int crestW = 760;
        const int crestX = (kW - crestW) / 2;
        fillTriangleScan(canvas, static_cast<float>(crestX - 64), static_cast<float>(cy),
                         static_cast<float>(crestX + 12), static_cast<float>(by + 6),
                         static_cast<float>(crestX + 12), static_cast<float>(by + bandH - 6),
                         ui::withAlpha(duelBanner_.accent, static_cast<uint8_t>(ba * 0.42f)));
        fillTriangleScan(canvas, static_cast<float>(crestX + crestW + 64), static_cast<float>(cy),
                         static_cast<float>(crestX + crestW - 12), static_cast<float>(by + 6),
                         static_cast<float>(crestX + crestW - 12), static_cast<float>(by + bandH - 6),
                         ui::withAlpha(duelBanner_.accent, static_cast<uint8_t>(ba * 0.42f)));

        // Impact icon emblem on the left & right flanks of the title
        const int titlePx = (t < 0.22f) ? (44 - static_cast<int>(std::lround((t / 0.22f) * 6.0f))) : 38;
        const int tw = fonts.bold.measure(duelBanner_.turnTitle, titlePx);
        const int tx = (kW - tw) / 2;
        const int ty = by + 16;
        if (isCombatBanner) {
            drawTcgUiIcon(canvas, "icon_atk", tx - 56, ty + 4, 40, 40);
            drawTcgUiIcon(canvas, "icon_atk", tx + tw + 16, ty + 4, 40, 40);
        } else {
            canvas.fillCircle(static_cast<float>(tx - 26), static_cast<float>(ty + 22), 7.0f, ui::withAlpha(duelBanner_.accent, ba));
            canvas.fillCircle(static_cast<float>(tx + tw + 26), static_cast<float>(ty + 22), 7.0f, ui::withAlpha(duelBanner_.accent, ba));
        }

        drawOutlinedText(canvas, fonts.bold, duelBanner_.turnTitle, tx, ty, titlePx,
                         ui::withAlpha(isCombatBanner ? ui::rgba(254, 240, 138) : kTextPrimary, ba),
                         ui::rgba(6, 10, 20, ba), 3);

        const int pw = fonts.bold.measure(duelBanner_.phaseLabel, 18);
        drawOutlinedText(canvas, fonts.bold, duelBanner_.phaseLabel,
                         (kW - pw) / 2, by + bandH - 36, 18,
                         ui::withAlpha(duelBanner_.accent, ba), ui::rgba(6, 10, 20, ba), 2);
    }

    if (kExpandedArena) {
        if (duelMode_ == DuelInputMode::BrowseBoard && engine_.canActivateCreatureAbility(myIdx, duelBoardSlot_))
            drawButton(canvas, fonts, duelAbilityBtnRect(L), tcgText("Ativar habilidade"), true, kBorderFocus, false, 16);
    } else {
        renderDuelInspector(canvas, fonts, nowSec);
    }
    // 12. ZERO BOTTOM CONTROL LEGEND BAR (strict UX rule: keep arena completely clean!)
    if (kExpandedArena) {
        if (myTurn && duelMode_ == DuelInputMode::BrowseBoard && engine_.stage() != TurnStage::Combat &&
            !duelPaused_ && !engine_.isGameOver() && !engine_.hasPendingTrapPrompt()) {
            const std::string label = tcgText("Mão escondida");
            const int y = 1018 + int(3 * std::sin(nowSec * 3));
            const int x = kW / 2;
            drawOutlinedText(canvas, fonts.semibold, label, x - fonts.semibold.measure(label, 16) / 2,
                             y - 26, 16, ui::rgba(184, 235, 255), ui::rgba(12, 30, 52), 2);
            for (int i = 0; i < 2; ++i) {
                const int top = y + i * 8;
                const auto glow = ui::rgba(82, 198, 255, i ? 230 : 115);
                canvas.line(x - 14, top, x, top + 9, 4, glow);
                canvas.line(x, top + 9, x + 14, top, 4, glow);
            }
        }
    }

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

    // 12a. Curved Targeting Arrows for ALL legal targets (Attack incl. Stealth Direct Attack, Enemy Spells, Friendly Spells/Equip/Energy!)
    if (myTurn && !duelPaused_ && !engine_.isGameOver() && !engine_.hasPendingTrapPrompt() &&
        (duelMode_ == DuelInputMode::SelectAttackTarget ||
         duelMode_ == DuelInputMode::SelectEnemySlot ||
         duelMode_ == DuelInputMode::SelectFriendlySlot)) {
        float sx = static_cast<float>(kW / 2), sy = static_cast<float>(kH - 120);
        if (duelMode_ == DuelInputMode::SelectAttackTarget && duelBoardSlot_ >= 0 && duelBoardSlot_ < 4) {
            const ui::Rect sr = L.plyCreatures[static_cast<size_t>(duelBoardSlot_)];
            sx = static_cast<float>(sr.x + sr.w / 2);
            sy = static_cast<float>(sr.y + 18);
        } else if (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size())) {
            const ui::Rect hr = duelHandCardRect(L, static_cast<int>(hum.hand.size()), pendingHandCardIdx_, false, true);
            sx = static_cast<float>(hr.x + hr.w / 2);
            sy = static_cast<float>(hr.y + 18);
        }

        if (duelMode_ == DuelInputMode::SelectAttackTarget) {
            const bool directOk = engine_.canAttackDirect(myIdx, duelBoardSlot_);
            // Draw unselected arrows first, then selected arrow ON TOP (only LEGAL attack targets — respects Guard!)
            for (int pass = 0; pass < 2; ++pass) {
                for (int s = 0; s < 4; ++s) {
                    if (!opp.creatures[static_cast<size_t>(s)].has_value()) continue;
                    if (!engine_.canAttackTarget(myIdx, duelBoardSlot_, s)) continue;
                    const bool isSel = (duelTargetSlot_ == s);
                    if ((pass == 0) == isSel) continue;
                    const ui::Rect tr = L.oppCreatures[static_cast<size_t>(s)];
                    drawDuelTargetArrow(canvas, sx, sy, static_cast<float>(tr.x + tr.w / 2), static_cast<float>(tr.y + tr.h / 2), isSel, true, nowSec);
                }
                if (directOk) {
                    const bool isSel = (duelTargetSlot_ == -1);
                    if ((pass == 0) != isSel) {
                        const float htx = static_cast<float>(L.oppPvBox.x + L.oppPvBox.w / 2);
                        const float hty = static_cast<float>(L.oppPvBox.y + L.oppPvBox.h / 2);
                        drawDuelTargetArrow(canvas, sx, sy, htx, hty, isSel, true, nowSec);
                        // Clear glowing Direct Attack badge on Enemy Hero bar so Stealth/Direct attack is 100% intuitive!
                        const ui::Rect badge{L.oppPvBox.x + L.oppPvBox.w / 2 - 84, L.oppPvBox.y + L.oppPvBox.h + 4, 168, 24};
                        canvas.fillRect(badge, isSel ? ui::rgba(185, 28, 42, 242) : ui::rgba(28, 20, 16, 225), 6);
                        canvas.strokeRect(badge, isSel ? ui::rgba(254, 240, 138, 255) : ui::rgba(234, 179, 54, 210), isSel ? 2 : 1, 6);
                        const char* daTxt = tcgText("ATAQUE DIRETO!");
                        fonts.bold.draw(canvas, daTxt, badge.x + (badge.w - fonts.bold.measure(daTxt, 12)) / 2,
                                        fonts.bold.centeredY(badge.y, badge.h, 12), 12,
                                        isSel ? ui::rgba(255, 252, 232) : ui::rgba(253, 224, 71));
                        if (isTutorialMatch() && isTutorialExpectedAttackTarget(-1)) {
                            const float tp = 0.5f + 0.5f * std::sin(nowSec * 6.5f);
                            const uint8_t ta = static_cast<uint8_t>(135 + static_cast<int>(tp * 115.0f));
                            canvas.strokeRect({L.oppPvBox.x - 5, L.oppPvBox.y - 5, L.oppPvBox.w + 10, L.oppPvBox.h + 10},
                                              ui::rgba(250, 204, 21, ta), 4, 14);
                        }
                    }
                }
            }
        } else if (duelMode_ == DuelInputMode::SelectEnemySlot) {
            const TcgCardDef* pendingDef = (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size()))
                                               ? cat.findCard(hum.hand[static_cast<size_t>(pendingHandCardIdx_)].cardId)
                                               : nullptr;
            const bool allowOppPv = (pendingDef && pendingDef->effectId == TcgEffectId::OnEnterDamageEnemy);
            for (int pass = 0; pass < 2; ++pass) {
                for (int s = 0; s < 4; ++s) {
                    if (!opp.creatures[static_cast<size_t>(s)].has_value()) continue;
                    const bool isSel = (duelTargetSlot_ == s);
                    if ((pass == 0) == isSel) continue;
                    const ui::Rect tr = L.oppCreatures[static_cast<size_t>(s)];
                    drawDuelTargetArrow(canvas, sx, sy, static_cast<float>(tr.x + tr.w / 2), static_cast<float>(tr.y + tr.h / 2), isSel, true, nowSec);
                }
                if (allowOppPv) {
                    const bool isSel = (duelTargetSlot_ == -1);
                    if ((pass == 0) != isSel) {
                        const float htx = static_cast<float>(L.oppPvBox.x + L.oppPvBox.w / 2);
                        const float hty = static_cast<float>(L.oppPvBox.y + L.oppPvBox.h / 2);
                        drawDuelTargetArrow(canvas, sx, sy, htx, hty, isSel, true, nowSec);
                        const ui::Rect badge{L.oppPvBox.x + L.oppPvBox.w / 2 - 84, L.oppPvBox.y + L.oppPvBox.h + 4, 168, 24};
                        canvas.fillRect(badge, isSel ? ui::rgba(185, 28, 42, 242) : ui::rgba(28, 20, 16, 225), 6);
                        canvas.strokeRect(badge, isSel ? ui::rgba(254, 240, 138, 255) : ui::rgba(234, 179, 54, 210), isSel ? 2 : 1, 6);
                        const char* daTxt = tcgText("PV DO OPONENTE!");
                        fonts.bold.draw(canvas, daTxt, badge.x + (badge.w - fonts.bold.measure(daTxt, 12)) / 2,
                                        fonts.bold.centeredY(badge.y, badge.h, 12), 12,
                                        isSel ? ui::rgba(255, 252, 232) : ui::rgba(253, 224, 71));
                    }
                }
            }
        } else if (duelMode_ == DuelInputMode::SelectFriendlySlot) {
            for (int pass = 0; pass < 2; ++pass) {
                for (int s = 0; s < 4; ++s) {
                    if (!hum.creatures[static_cast<size_t>(s)].has_value()) continue;
                    const bool isSel = (duelTargetSlot_ == s);
                    if ((pass == 0) == isSel) continue;
                    const ui::Rect tr = L.plyCreatures[static_cast<size_t>(s)];
                    drawDuelTargetArrow(canvas, sx, sy, static_cast<float>(tr.x + tr.w / 2), static_cast<float>(tr.y + tr.h / 2), isSel, false, nowSec);
                }
            }
        }
    }

    // 12a-drag-atk. Live Click-and-Drag Attack Aiming Arrow (Mouse & Touch!)
    if (draggingAttacker_ && dragAttackerSlot_ >= 0 && dragAttackerSlot_ < 4 &&
        myTurn && !duelPaused_ && !engine_.isGameOver() && !engine_.hasPendingTrapPrompt()) {
        const ui::Rect sr = L.plyCreatures[static_cast<size_t>(dragAttackerSlot_)];
        const float sx = static_cast<float>(sr.x + sr.w / 2);
        const float sy = static_cast<float>(sr.y + 18);
        const bool directOk = engine_.canAttackDirect(myIdx, dragAttackerSlot_);

        // Subtle guide arrows to all legal targets so player sees valid attacks immediately while dragging
        for (int s = 0; s < 4; ++s) {
            if (!opp.creatures[static_cast<size_t>(s)].has_value()) continue;
            if (duelTargetSlot_ == s) continue;
            const ui::Rect tr = L.oppCreatures[static_cast<size_t>(s)];
            drawDuelTargetArrow(canvas, sx, sy, static_cast<float>(tr.x + tr.w / 2), static_cast<float>(tr.y + tr.h / 2), false, true, nowSec);
        }
        if (directOk && duelTargetSlot_ != -1) {
            const float htx = static_cast<float>(L.oppPvBox.x + L.oppPvBox.w / 2);
            const float hty = static_cast<float>(L.oppPvBox.y + L.oppPvBox.h / 2);
            drawDuelTargetArrow(canvas, sx, sy, htx, hty, false, true, nowSec);
        }
        // Bold active aiming arrow snapping to hovered legal target OR following cursor!
        float tx = static_cast<float>(dragCurX_);
        float ty = static_cast<float>(dragCurY_);
        if (duelTargetSlot_ >= 0 && duelTargetSlot_ < 4 && opp.creatures[static_cast<size_t>(duelTargetSlot_)].has_value()) {
            const ui::Rect tr = L.oppCreatures[static_cast<size_t>(duelTargetSlot_)];
            tx = static_cast<float>(tr.x + tr.w / 2);
            ty = static_cast<float>(tr.y + tr.h / 2);
            canvas.strokeRect({tr.x - 5, tr.y - 5, tr.w + 10, tr.h + 10}, ui::rgba(254, 240, 138, 255), 4, 14);
        } else if (duelTargetSlot_ == -1 && directOk) {
            tx = static_cast<float>(L.oppPvBox.x + L.oppPvBox.w / 2);
            ty = static_cast<float>(L.oppPvBox.y + L.oppPvBox.h / 2);
        }
        drawDuelTargetArrow(canvas, sx, sy, tx, ty, true, true, nowSec);
    }

    // 12a-drag. Live Drag-and-Drop Card Visual + Friendly Creature Highlight (Mouse & Touch!)
    if (draggingHandCard_ && dragPressHandIdx_ >= 0 && dragPressHandIdx_ < static_cast<int>(hum.hand.size()) &&
        myTurn && !duelPaused_ && !engine_.isGameOver()) {
        const auto& dInst = hum.hand[static_cast<size_t>(dragPressHandIdx_)];
        if (const TcgCardDef* dDef = cat.findCard(dInst.cardId)) {
            if (dDef->kind == TcgCardKind::Energy && dragCurY_ < 760) {
                if (dragHoverFriendlySlot_ >= 0 && dragHoverFriendlySlot_ < 4 &&
                    hum.creatures[static_cast<size_t>(dragHoverFriendlySlot_)].has_value()) {
                    const ui::Rect hr = L.plyCreatures[static_cast<size_t>(dragHoverFriendlySlot_)];
                    canvas.fillRect({hr.x - 6, hr.y - 6, hr.w + 12, hr.h + 12}, ui::rgba(250, 204, 21, 56), 14);
                    canvas.strokeRect({hr.x - 4, hr.y - 4, hr.w + 8, hr.h + 8}, ui::rgba(253, 224, 71, 255), 4, 13);
                    const char* lbl = tcgText("LIGAR ENERGIA (+100/+100)");
                    const int lw = fonts.bold.measure(lbl, 13) + 20;
                    const ui::Rect tag{hr.x + (hr.w - lw) / 2, hr.y - 30, lw, 24};
                    canvas.fillRect(tag, ui::rgba(14, 48, 34, 242), 7);
                    canvas.strokeRect(tag, ui::rgba(253, 224, 71, 245), 2, 7);
                    fonts.bold.draw(canvas, lbl, tag.x + 10, fonts.bold.centeredY(tag.y, tag.h, 13), 13, ui::rgba(254, 243, 199));
                } else {
                    const char* lbl = tcgText("SOLTAR NA RESERVA LIVRE");
                    const int lw = fonts.bold.measure(lbl, 14) + 28;
                    const ui::Rect tag{dragCurX_ - lw / 2, dragCurY_ - 160, lw, 28};
                    canvas.fillRect(tag, ui::rgba(12, 24, 44, 238), 8);
                    canvas.strokeRect(tag, kGold, 2, 8);
                    fonts.bold.draw(canvas, lbl, tag.x + 14, fonts.bold.centeredY(tag.y, tag.h, 14), 14, kGold);
                }
            }
            const ui::Rect dr{dragCurX_ - 96, dragCurY_ - 134, 192, 268};
            canvas.fillRect({dr.x + 8, dr.y + 14, dr.w, dr.h}, ui::rgba(0, 0, 0, 150), 12);
            TcgCardRenderOptions dro{};
            dro.foil = dInst.foil;
            dro.fullArt = dInst.fullArt;
            dro.compact = true;
            dro.focused = true;
            drawTcgCard(canvas, fonts, cat, *dDef, dr, nowSec, dro);
        }
    }

    // 12b. Proximity Keyword & Equipped Items Tooltips during Duel Arena:
    // Positioned RIGHT BESIDE the hovered/selected card (never stuck in a distant corner!)
    if (!duelPaused_ && !engine_.isGameOver() && duelMode_ != DuelInputMode::EnergyChoice &&
        duelMode_ != DuelInputMode::MulliganChoice &&
        duelMode_ != DuelInputMode::SelectGraveyardCard && duelMode_ != DuelInputMode::SelectFreeEnergyAttach &&
        !draggingHandCard_ && !draggingAttacker_) {
        const TcgCardDef* selDef = nullptr;
        const TcgFieldCreature* selBoardCr = nullptr;
        int selBoardOwner = -1;
        int selBoardSlot = -1;
        ui::Rect selCardAnchor{kW - 386, 126, 226, 320};
        const int hc = static_cast<int>(hum.hand.size());
        const bool tucked = (duelMode_ != DuelInputMode::BrowseHand) || (kExpandedArena && !myTurn && !engine_.isPvpDuel());
        if (duelHoverKind_ == DuelHoverKind::PlayerCreature && duelHoverSlot_ >= 0 && duelHoverSlot_ < 4 && hum.creatures[duelHoverSlot_].has_value()) {
            selBoardCr = &*hum.creatures[duelHoverSlot_];
            selBoardOwner = myIdx; selBoardSlot = duelHoverSlot_;
            selDef = cat.findCard(selBoardCr->card.cardId);
            selCardAnchor = L.plyCreatures[static_cast<size_t>(duelHoverSlot_)];
        } else if (duelHoverKind_ == DuelHoverKind::EnemyCreature && duelHoverSlot_ >= 0 && duelHoverSlot_ < 4 && opp.creatures[duelHoverSlot_].has_value()) {
            selBoardCr = &*opp.creatures[duelHoverSlot_];
            selBoardOwner = oppIdx; selBoardSlot = duelHoverSlot_;
            selDef = cat.findCard(selBoardCr->card.cardId);
            selCardAnchor = L.oppCreatures[static_cast<size_t>(duelHoverSlot_)];
        } else if (duelHoverKind_ == DuelHoverKind::HandCard && duelHoverSlot_ >= 0 && duelHoverSlot_ < hc) {
            selDef = cat.findCard(hum.hand[static_cast<size_t>(duelHoverSlot_)].cardId);
            selCardAnchor = duelHandCardRect(L, hc, duelHoverSlot_, !tucked, tucked);
        } else if (!usingPointerInput_ && !offloadHandToSecondScreen_ && duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ >= 0 && duelHandIdx_ < hc) {
            if (profile_.showKeywordHints) {
                selDef = cat.findCard(hum.hand[static_cast<size_t>(duelHandIdx_)].cardId);
                selCardAnchor = duelHandCardRect(L, hc, duelHandIdx_, !tucked, tucked);
            }
        } else if (!usingPointerInput_ && duelMode_ == DuelInputMode::BrowseBoard && duelBoardSlot_ >= 0 && duelBoardSlot_ < 4 && hum.creatures[duelBoardSlot_].has_value()) {
            selBoardCr = &*hum.creatures[duelBoardSlot_];
            selBoardOwner = myIdx; selBoardSlot = duelBoardSlot_;
            selCardAnchor = L.plyCreatures[static_cast<size_t>(duelBoardSlot_)];
            if (profile_.showKeywordHints) selDef = cat.findCard(selBoardCr->card.cardId);
        } else if (!usingPointerInput_ && (duelMode_ == DuelInputMode::SelectAttackTarget || duelMode_ == DuelInputMode::SelectEnemySlot || duelMode_ == DuelInputMode::BrowseEnemyBoard) &&
                   duelTargetSlot_ >= 0 && duelTargetSlot_ < 4 && opp.creatures[duelTargetSlot_].has_value()) {
            selBoardCr = &*opp.creatures[duelTargetSlot_];
            selBoardOwner = oppIdx; selBoardSlot = duelTargetSlot_;
            selCardAnchor = L.oppCreatures[static_cast<size_t>(duelTargetSlot_)];
            if (profile_.showKeywordHints) selDef = cat.findCard(selBoardCr->card.cardId);
        } else if (!usingPointerInput_ && duelMode_ == DuelInputMode::SelectFriendlySlot &&
                   duelTargetSlot_ >= 0 && duelTargetSlot_ < 4 && hum.creatures[duelTargetSlot_].has_value()) {
            selBoardCr = &*hum.creatures[duelTargetSlot_];
            selBoardOwner = myIdx; selBoardSlot = duelTargetSlot_;
            selCardAnchor = L.plyCreatures[static_cast<size_t>(duelTargetSlot_)];
            if (profile_.showKeywordHints) selDef = cat.findCard(selBoardCr->card.cardId);
        }

        const bool dsCompact = offloadHandToSecondScreen_;
        const int safeMinX = dsCompact ? 264 : 16;
        const int safeMaxX = dsCompact ? 1656 : (kW - 16);
        int kwBottomY = -1;
        int kwSideX = -1;
        if (selDef) {
            const uint32_t dynKw = (selBoardOwner >= 0) ? engine_.effectiveKeywords(selBoardOwner, selBoardSlot) : 0u;
            const uint32_t kwBits = selDef->effectiveKeywords() | dynKw;
            const auto kwInfo = explainPrimaryKeyword(*selDef, dynKw);
            if (!kwInfo.title.empty() && !kwInfo.desc.empty()) {
                const int kwW = dsCompact ? 490 : 340;
                const int kwBodyPx = dsCompact ? 21 : 13;
                const int kwLineStep = dsCompact ? 27 : 19;
                const auto kwLines = fonts.regular.wrap(kwInfo.desc, kwBodyPx, kwW - (dsCompact ? 40 : 32), dsCompact ? 5 : 3);
                const int kwH = dsCompact
                    ? std::max(170, 56 + static_cast<int>(kwLines.size()) * kwLineStep + 34)
                    : 122;
                int kwX = (selCardAnchor.x + selCardAnchor.w + 14 + kwW <= safeMaxX)
                              ? (selCardAnchor.x + selCardAnchor.w + 14)
                              : (selCardAnchor.x - kwW - 14);
                kwX = std::clamp(kwX, safeMinX, safeMaxX - kwW);
                const int kwY = std::clamp(selCardAnchor.y + 8, 86, kH - kwH - 22);
                drawKeywordHintPopup(canvas, fonts, {kwX, kwY, kwW, kwH}, kwInfo, kwBits, dsCompact);
                kwSideX = kwX;
                kwBottomY = kwY + kwH + 10;
            }
        }
        // Equipment Effect Tooltip right beside the selected/hovered creature card (stacked neatly below keyword tooltip if both shown!)
        if (selBoardCr && !selBoardCr->equipments.empty()) {
            const int tipW = dsCompact ? 490 : 340;
            const int hdrPx = dsCompact ? 19 : 13;
            const int titlePx = dsCompact ? 22 : 14;
            const int bonusPx = dsCompact ? 18 : 12;
            const int bodyPx = dsCompact ? 20 : 13;
            const int bodyStep = dsCompact ? 26 : 17;
            const int hdrBarH = dsCompact ? 44 : 34;
            struct EqEntry { std::string title; std::string bonus; std::vector<std::string> lines; };
            std::vector<EqEntry> eqList;
            int contentH = hdrBarH + 12;
            for (const auto& eq : selBoardCr->equipments) {
                const TcgCardDef* ed = cat.findCard(eq.cardId);
                if (!ed) continue;
                EqEntry e;
                e.title = ed->name;
                if (ed->atk > 0 && ed->hp > 0) e.bonus = "+" + std::to_string(ed->atk) + " ATK  /  +" + std::to_string(ed->hp) + " HP";
                else if (ed->atk > 0) e.bonus = "+" + std::to_string(ed->atk) + " ATK";
                else if (ed->hp > 0) e.bonus = "+" + std::to_string(ed->hp) + " HP";
                e.lines = fonts.regular.wrap(ed->text, bodyPx, tipW - 36, dsCompact ? 4 : 3);
                contentH += (dsCompact ? 30 : 24) + (e.bonus.empty() ? 0 : (dsCompact ? 24 : 18)) +
                            static_cast<int>(e.lines.size()) * bodyStep + 14;
                eqList.push_back(std::move(e));
            }
            if (!eqList.empty()) {
                const int tipH = std::max(dsCompact ? 130 : 92, contentH + 8);
                int tipX = (kwSideX >= 0) ? kwSideX
                                          : ((selCardAnchor.x + selCardAnchor.w + 14 + tipW <= safeMaxX)
                                                 ? (selCardAnchor.x + selCardAnchor.w + 14)
                                                 : (selCardAnchor.x - tipW - 14));
                tipX = std::clamp(tipX, safeMinX, safeMaxX - tipW);
                const int desiredY = (kwBottomY > 0) ? kwBottomY : (selCardAnchor.y + 12);
                const int tipY = std::clamp(desiredY, 92, kH - tipH - 20);
                const ui::Rect tipR{tipX, tipY, tipW, tipH};
                canvas.fillRect({tipR.x + 5, tipR.y + 6, tipR.w, tipR.h}, ui::rgba(0, 0, 0, 175), 14);
                canvas.fillRect(tipR, ui::rgba(22, 16, 36, 250), 14);
                canvas.strokeRect(tipR, ui::rgba(232, 192, 102, 235), 2, 14);
                canvas.fillRect({tipR.x + 2, tipR.y + 2, tipR.w - 4, hdrBarH}, ui::rgba(56, 28, 92, 220), 12);
                drawTcgUiIcon(canvas, "icon_equipment", tipR.x + 12, tipR.y + (hdrBarH - 22) / 2, 22, 22);
                fonts.bold.draw(canvas, tcgText("EQUIPAMENTOS ATIVOS"), tipR.x + 42,
                                fonts.bold.centeredY(tipR.y + 2, hdrBarH, hdrPx), hdrPx, ui::rgba(253, 224, 71));
                int ey = tipR.y + hdrBarH + 10;
                for (size_t i = 0; i < eqList.size(); ++i) {
                    if (i > 0) {
                        canvas.fillRect({tipR.x + 18, ey - 6, tipR.w - 36, 1}, ui::rgba(232, 192, 102, 85));
                    }
                    fonts.bold.drawTruncated(canvas, eqList[i].title, tipR.x + 18, ey, titlePx, tipW - 36, ui::rgba(255, 246, 214));
                    ey += (dsCompact ? 28 : 20);
                    if (!eqList[i].bonus.empty()) {
                        fonts.bold.draw(canvas, eqList[i].bonus, tipR.x + 18, ey, bonusPx, ui::rgba(192, 132, 252));
                        ey += (dsCompact ? 24 : 18);
                    }
                    for (const auto& ln : eqList[i].lines) {
                        fonts.regular.draw(canvas, ln, tipR.x + 18, ey, bodyPx, ui::rgba(226, 232, 240));
                        ey += bodyStep;
                    }
                    ey += 12;
                }
            }
        }
    }

    // 13. SUB-MODALS (Tutorial Guide, Energy Choice, Free-Energy Relink, Graveyard Revive, Optional Trap Prompt, Pause, Result)
    if (tutorialLesson_ >= 0 && !duelPaused_ && !engine_.isGameOver()) {
        renderTutorialGuideBanner(canvas, fonts, nowSec);
    }
    if (duelMode_ == DuelInputMode::MulliganChoice) {
        renderMulliganChoiceOverlay(canvas, fonts, nowSec);
    }
    if (duelMode_ == DuelInputMode::EnergyChoice) {
        renderEnergyChoiceOverlay(canvas, fonts, nowSec);
    }
    if (duelMode_ == DuelInputMode::SelectFreeEnergyAttach) {
        renderFreeEnergyPickerOverlay(canvas, fonts, nowSec);
    }
    if (duelMode_ == DuelInputMode::SelectGraveyardCard) {
        renderGraveyardPickerOverlay(canvas, fonts, nowSec);
    }
    if (engine_.hasPendingTrapPrompt()) {
        renderTrapPromptOverlay(canvas, fonts, nowSec);
    }
    if (duelPaused_) {
        renderDuelPauseOverlay(canvas, fonts);
    }
    if (roomViewerSeat_ == -1 && !engine_.isGameOver()) {
        const std::string badge = std::string(tcgText("ESPECTADOR  •  ")) + engine_.player(0).name +
                                  " (" + std::to_string(engine_.player(0).hp) + ") vs " +
                                  engine_.player(1).name + " (" + std::to_string(engine_.player(1).hp) +
                                  ")  •  [O] Sair";
        const int bw = std::min(kW - 80, fonts.bold.measure(badge, 17) + 32);
        const ui::Rect r{kW / 2 - bw / 2, 16, bw, 38};
        canvas.fillRect(r, ui::rgba(10, 18, 32, 236), 19);
        canvas.strokeRect(r, ui::rgba(56, 189, 248), 2, 19);
        fonts.bold.drawTruncated(canvas, badge, r.x + 16, fonts.bold.centeredY(r.y, r.h, 17), 17, bw - 32, kTextPrimary);
    }
    if (engine_.isGameOver()) {
        renderDuelResultOverlay(canvas, fonts);
    }
}

void TcgUi::renderGraveyardPickerOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const int myIdx = duelMyPlayerIdx();
    const auto& hum = engine_.player(myIdx);
    const int cnt = std::min<int>(static_cast<int>(pendingGraveyardChoices_.size()), 5);
    if (cnt <= 0) return;

    canvas.fillRect({0, 0, kW, kH}, ui::rgba(6, 10, 18, 188));
    const int cardW = 190, cardH = 266, gap = 22;
    const int totW = cnt * cardW + std::max(0, cnt - 1) * gap;
    const int boxW = std::max(640, totW + 84);
    const ui::Rect box{(kW - boxW) / 2, 270, boxW, 470};
    canvas.fillRect({box.x + 6, box.y + 8, box.w, box.h}, ui::rgba(0, 0, 0, 165), 18);
    canvas.fillRect(box, ui::rgba(14, 22, 36, 248), 18);
    canvas.strokeRect(box, ui::rgba(232, 192, 102, 235), 2, 18);

    const char* title = tcgText("ESCOLHA 1 CRIATURA DO CEMITÉRIO PARA REVIVER");
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 20)) / 2, box.y + 28, 20, kGold);
    const char* sub = tcgText("Usa 1 Energia livre da reserva e invoca a criatura escolhida em campo.");
    fonts.regular.draw(canvas, sub, box.x + (box.w - fonts.regular.measure(sub, 14)) / 2, box.y + 58, 14, kTextSec);

    const int sx = box.x + (box.w - totW) / 2;
    const int cy = box.y + 92;
    const int selIdx = std::clamp(graveyardPickerFocusIdx_, 0, cnt - 1);
    for (int i = 0; i < cnt; ++i) {
        const int gi = pendingGraveyardChoices_[static_cast<size_t>(i)];
        if (gi < 0 || gi >= static_cast<int>(hum.graveyard.size())) continue;
        const auto& inst = hum.graveyard[static_cast<size_t>(gi)];
        const TcgCardDef* def = cat.findCard(inst.cardId);
        if (!def) continue;
        const ui::Rect cr{sx + i * (cardW + gap), cy, cardW, cardH};
        const bool isSel = (i == selIdx);
        canvas.fillRect({cr.x + 4, cr.y + 6, cr.w, cr.h}, ui::rgba(0, 0, 0, 150), 10);
        TcgCardRenderOptions co{};
        co.foil = inst.foil;
        co.fullArt = inst.fullArt;
        co.focused = isSel;
        co.compact = false;
        drawTcgCard(canvas, fonts, cat, *def, cr, nowSec, co);
        if (isSel) {
            canvas.strokeRect({cr.x - 4, cr.y - 4, cr.w + 8, cr.h + 8}, ui::rgba(253, 224, 71, 255), 3, 11);
        }
    }

    const ui::Rect cancelBtn{box.x + (box.w - 220) / 2, box.y + box.h - 68, 220, 46};
    online::drawOnlinePlaqueButton(canvas, fonts, cancelBtn, online::OnlineArtId::PlaqueModalCancel,
                                   tcgText("Cancelar"), false, kDanger, false, 15, nowSec);
}

void TcgUi::renderFreeEnergyPickerOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const int myIdx = duelMyPlayerIdx();
    const auto& hum = engine_.player(myIdx);
    const int cnt = std::min<int>(static_cast<int>(hum.freeEnergies.size()), 10);

    canvas.fillRect({0, 0, kW, kH}, ui::rgba(6, 10, 18, 185));
    const ui::Rect box{kW / 2 - 420, 260, 840, 440};
    canvas.fillRect({box.x + 6, box.y + 8, box.w, box.h}, ui::rgba(0, 0, 0, 170), 18);
    canvas.fillRect(box, ui::rgba(14, 22, 36, 248), 18);
    canvas.strokeRect(box, ui::rgba(232, 192, 102, 240), 2, 18);

    std::string cardName = tcgText("Criatura");
    if (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size())) {
        if (const TcgCardDef* def = cat.findCard(hum.hand[static_cast<size_t>(pendingHandCardIdx_)].cardId)) {
            cardName = def->name;
        }
    }
    int chosenCnt = 0;
    for (int i = 0; i < cnt; ++i) if (freeEnergyAttachMask_ & (1u << i)) ++chosenCnt;

    const std::string title = cardName + tcgText(" — RELIGAR ENERGIAS LIVRES (") +
                              std::to_string(chosenCnt) + "/" + std::to_string(freeEnergyAttachMax_) + ")";
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 22)) / 2, box.y + 30, 22, kGold);
    const char* sub = tcgText("Escolha 0 ou mais Energias do seu campo para ligar nesta criatura ao entrar.");
    fonts.regular.draw(canvas, sub, box.x + (box.w - fonts.regular.measure(sub, 15)) / 2, box.y + 64, 15, kTextSec);

    const int medSpacing = 74;
    const int totalMedW = cnt * medSpacing;
    const int medStartX = box.x + (box.w - totalMedW) / 2 + medSpacing / 2;
    const int medY = box.y + 215;

    for (int i = 0; i < cnt; ++i) {
        const int cx = medStartX + i * medSpacing;
        const bool selected = (freeEnergyAttachMask_ & (1u << i)) != 0;
        const bool focused = (freeEnergyPickerFocus_ == i);
        const auto& fe = hum.freeEnergies[static_cast<size_t>(i)];
        const auto ev = elementVisual(fe.element);

        if (selected) {
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(medY), 34.0f, ui::withAlpha(kGold, 85));
            canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(medY), 33.0f, 3.0f, ui::rgba(254, 240, 138, 255));
        } else if (focused) {
            canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(medY), 32.0f, 2.5f, kBorderFocus);
        }
        canvas.fillCircle(static_cast<float>(cx), static_cast<float>(medY), 26.0f,
                          selected ? ui::rgba(24, 34, 54, 252) : ui::rgba(16, 20, 32, 235));
        canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(medY), 26.0f, 2.0f, ev.color);
        drawTcgElementIcon(canvas, cx, medY, 19, fe.element);

        const char* st = selected ? tcgText("LIGAR") : (fe.spent ? tcgText("Gasta") : tcgText("Livre"));
        fonts.bold.draw(canvas, st, cx - fonts.bold.measure(st, 12) / 2, medY + 38, 12,
                        selected ? kGold : (fe.spent ? kTextDim : kEmerald));
    }

    const ui::Rect confirmBtn{box.x + box.w / 2 - 236, box.y + box.h - 82, 224, 52};
    const ui::Rect cancelBtn{box.x + box.w / 2 + 12, box.y + box.h - 82, 224, 52};
    const std::string confLbl = (chosenCnt == 0)
                                    ? std::string(tcgText("Invocar (0 Energias)"))
                                    : (tcgText("Invocar (+") + std::to_string(chosenCnt) + tcgText(" Energ.)"));
    online::drawOnlinePlaqueButton(canvas, fonts, confirmBtn, online::OnlineArtId::PlaqueHeroIdle,
                                   confLbl, freeEnergyPickerFocus_ == cnt, kEmerald, false, 15, nowSec, true);
    online::drawOnlinePlaqueButton(canvas, fonts, cancelBtn, online::OnlineArtId::PlaqueModalCancel,
                                   tcgText("Cancelar"), freeEnergyPickerFocus_ == cnt + 1, kDanger, false, 15, nowSec);
}

void TcgUi::renderTutorialSelect(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    if (const auto* bg = online::loadOnlineUiArt(online::OnlineArtId::BgAstrolabeCloth);
        bg && bg->w == kW && bg->h == kH) {
        canvas.drawImage(*bg, 0, 0);
    } else {
        canvas.gradientV({0, 0, kW, kH}, ui::rgba(10, 18, 36), ui::rgba(5, 10, 20));
    }
    canvas.gradientV({0, 0, kW, 130}, ui::rgba(4, 8, 18, 232), ui::rgba(4, 8, 18, 0));

    const ui::Rect backBtn = offloadHandToSecondScreen_ ? ui::Rect{264, 28, 160, 46} : ui::Rect{44, 28, 176, 46};
    online::drawOnlinePlaqueButton(canvas, fonts, backBtn, online::OnlineArtId::PlaqueBackSec,
                                   tcgText("VOLTAR"),
                                   tutorialFocusIdx_ == kTutorialLessonCount || tutorialHoverIdx_ == kTutorialLessonCount,
                                   kGold, false, 14, nowSec);

    const int tutTitleX = offloadHandToSecondScreen_ ? 446 : 256;
    canvas.fillRect({tutTitleX - 18, 28, 1, 46}, ui::rgba(216, 173, 78, 120));
    fonts.bold.draw(canvas, tcgText("ACADEMIA DO REINO • PARTIDAS GUIADAS ROTEIRIZADAS"), tutTitleX, 24, 13, kGold);
    fonts.bold.draw(canvas, tcgText("TUTORIAL INTERATIVO DE PSBOX TCG"), tutTitleX, 42, 24, ui::rgba(253, 241, 200));

    // Progress & finite booster reward counter pill at top-right
    {
        const int doneCnt = tutorialCompletedCount();
        const std::string prog = std::to_string(doneCnt) + "/" + std::to_string(kTutorialLessonCount) +
                                 tcgText(" Lições  •  1 Booster S01 na 1ª conclusão");
        const int pw = fonts.bold.measure(prog, 14) + 32;
        const int rightEdge = offloadHandToSecondScreen_ ? 1660 : 1872;
        const ui::Rect progPill{rightEdge - pw, 32, pw, 38};
        canvas.fillRect(progPill, ui::rgba(14, 26, 48, 235), 19);
        canvas.strokeRect(progPill, doneCnt == kTutorialLessonCount ? kEmerald : kGold, 1, 19);
        fonts.bold.draw(canvas, prog, progPill.x + 16, fonts.bold.centeredY(progPill.y, progPill.h, 14), 14,
                        doneCnt == kTutorialLessonCount ? kEmerald : ui::rgba(254, 240, 138));
    }

    struct LessonSpec {
        const char* tag;
        const char* title;
        const char* summary;
        const char* tip1;
        const char* tip2;
        TcgElement elem;
    };
    static constexpr LessonSpec kLessons[kTutorialLessonCount] = {
        {
            "LIÇÃO 1", "Custo & Elementos",
            "Aprenda a compor custos (1 do elemento + 1 genérico), usar a Reserva e atacar com Ímpeto/Perfurar.",
            "• Custo 2 = 1 Energia do elemento + 1 Qualquer",
            "• Reserva gira ao pagar e destrava no próximo turno",
            TcgElement::Fire
        },
        {
            "LIÇÃO 2", "Reserva & Ligar Energia",
            "Veja a diferença entre manter na Reserva Livre ou Ligar na criatura (+100/+100 e bônus).",
            "• Ligar fortalece a criatura e ativa efeitos de escala",
            "• Magias podem transferir Energias da Reserva Livre",
            TcgElement::Fire
        },
        {
            "LIÇÃO 3", "Regra 'Ao Entrar'",
            "Aprenda pelo contraste: efeitos 'Ao Entrar' exigem +1 Energia extra pronta na reserva.",
            "• Sem energia extra: criatura entra sem o efeito",
            "• Sequência certa: Energia primeiro, Criatura depois",
            TcgElement::Light
        },
        {
            "LIÇÃO 4", "Combate & Keywords",
            "Domine Guardião, Escudo (sobrevive a golpe letal), Furtivo e religação da Valquíria Solar.",
            "• Guardião bloqueia todos os ataques até ser derrotado",
            "• Furtivo ignora defensores comuns e ataca os PV direto",
            TcgElement::Nature
        },
        {
            "LIÇÃO 5", "Armadilhas & Overheal",
            "Prepare Armadilhas viradas para baixo, decida no modal e cure acima dos 4000 PV iniciais.",
            "• O modal permite Ativar agora ou Guardar a trap",
            "• Curar acima de 4000 PV (até 6000) é overheal!",
            TcgElement::Shadow
        },
        {
            "LIÇÃO 6", "Campos & Equipamentos",
            "Combine auras de Campo que reduzem custos com Equipamentos poderosos para virar o jogo.",
            "• Forja dos Anões: +300 ATK Fogo e Equip. -1 custo",
            "• Equipamentos concedem bônus e keywords extras",
            TcgElement::Frost
        }
    };

    for (int i = 0; i < kTutorialLessonCount; ++i) {
        const auto& L = kLessons[i];
        const auto ev = elementVisual(L.elem);
        const bool foc = (tutorialFocusIdx_ == i || tutorialHoverIdx_ == i);
        const bool done = tutorialCompleted_[static_cast<size_t>(i)];
        const int col = i % 3;
        const int row = i / 3;
        const ui::Rect card = offloadHandToSecondScreen_
                                  ? ui::Rect{264 + col * 468, 152 + row * 442, 444, 418}
                                  : ui::Rect{56 + col * 612, 152 + row * 442, 584, 418};

        canvas.fillRect({card.x + 5, card.y + 8, card.w, card.h}, ui::rgba(0, 0, 0, 165), 18);
        canvas.fillRect(card, foc ? ui::rgba(18, 30, 52, 248) : ui::rgba(11, 19, 36, 238), 18);
        canvas.strokeRect(card, foc ? ui::rgba(254, 240, 138, 255) : ui::rgba(216, 173, 78, 150), foc ? 3 : 2, 18);
        canvas.fillRect({card.x + 2, card.y + 2, card.w - 4, 7}, ev.color, 5);

        // Element medallion at top-left
        const int medX = card.x + 48;
        const int medY = card.y + 52;
        canvas.fillCircle(static_cast<float>(medX), static_cast<float>(medY), 28.0f, ui::withAlpha(ev.color, 55));
        canvas.fillCircle(static_cast<float>(medX), static_cast<float>(medY), 23.0f, ui::rgba(14, 20, 34, 248));
        canvas.strokeCircle(static_cast<float>(medX), static_cast<float>(medY), 23.0f, 2.0f, kGold);
        drawTcgElementIcon(canvas, medX, medY, 16, L.elem);

        // Lesson number + reward / completed badge
        const std::string tagStr = done
                                       ? (std::string(tcgText(L.tag)) + tcgText(" • CONCLUÍDA"))
                                       : (std::string(tcgText(L.tag)) + tcgText(" • +1 BOOSTER"));
        const int tw = fonts.bold.measure(tagStr, 13) + 22;
        const ui::Rect pill{card.x + 88, card.y + 24, std::min(card.w - 108, tw), 26};
        canvas.fillRect(pill, done ? ui::rgba(6, 78, 59, 230) : ui::rgba(113, 63, 18, 230), 13);
        canvas.strokeRect(pill, done ? kEmerald : kGold, 1, 13);
        fonts.bold.drawTruncated(canvas, tagStr, pill.x + 11, fonts.bold.centeredY(pill.y, pill.h, 13), 13, pill.w - 22,
                                 done ? kEmerald : ui::rgba(254, 240, 138));

        fonts.bold.drawTruncated(canvas, tcgText(L.title), card.x + 88, card.y + 58, 22, card.w - 108, kTextPrimary);

        int ty = card.y + 104;
        for (const auto& ln : fonts.regular.wrap(tcgText(L.summary), 15, card.w - 44, 3)) {
            fonts.regular.draw(canvas, ln, card.x + 22, ty, 15, kTextSec);
            ty += 21;
        }

        const ui::Rect tipBox{card.x + 20, card.y + 186, card.w - 40, 134};
        canvas.fillRect(tipBox, ui::rgba(8, 13, 24, 210), 12);
        canvas.strokeRect(tipBox, ui::rgba(216, 173, 78, 95), 1, 12);
        const char* tips[2] = {L.tip1, L.tip2};
        int by = tipBox.y + 18;
        for (int k = 0; k < 2; ++k) {
            for (const auto& ln : fonts.semibold.wrap(tcgText(tips[k]), 15, tipBox.w - 28, 2)) {
                fonts.semibold.draw(canvas, ln, tipBox.x + 14, by, 15, ui::rgba(235, 242, 250));
                by += 22;
            }
            by += 10;
        }

        const ui::Rect startBtn{card.x + 28, card.y + card.h - 72, card.w - 56, 50};
        online::drawOnlinePlaqueButton(canvas, fonts, startBtn, online::OnlineArtId::PlaqueHeroIdle,
                                       done ? tcgText("Rejogar Lição (sem booster extra)") : tcgText("Iniciar Lição (+1 Booster)"),
                                       foc, kGold, false, 15, nowSec, foc);
    }
}

void TcgUi::renderTutorialGuideBanner(ui::Canvas& canvas, const ui::Fonts& fonts, float /*nowSec*/) const {
    if (tutorialLesson_ < 0 || tutorialLesson_ >= kTutorialLessonCount) return;

    static constexpr const char* kHeaders[kTutorialLessonCount] = {
        "LIÇÃO 1 • CUSTO & ELEMENTOS",
        "LIÇÃO 2 • RESERVA & LIGAR ENERGIA",
        "LIÇÃO 3 • REGRA 'AO ENTRAR'",
        "LIÇÃO 4 • COMBATE & KEYWORDS",
        "LIÇÃO 5 • ARMADILHAS & OVERHEAL",
        "LIÇÃO 6 • CAMPOS & EQUIPAMENTOS",
    };

    const int totalSteps = static_cast<int>(tutorialSteps_.size());
    const int curStep = std::clamp(tutorialStepIdx_, 0, std::max(0, totalSteps - 1));
    const std::string header = tcgText(kHeaders[tutorialLesson_]);
    const std::string body = (tutorialStepIdx_ >= 0 && tutorialStepIdx_ < totalSteps &&
                              tutorialSteps_[static_cast<size_t>(curStep)].instruction)
                                 ? std::string(tcgText(tutorialSteps_[static_cast<size_t>(curStep)].instruction))
                                 : std::string(tcgText("Finalize a jogada para concluir a lição!"));

    // Centered, large high-readability panel inside the open battle midline
    // between opponent creatures (bottom <= 441) and player creatures (top >= 597),
    // keeping the end-turn/phase button (x >= 1548, or 1320 in compact 4:3) uncovered.
    const bool c43 = offloadHandToSecondScreen_;
    const int boxW = c43 ? 1020 : 1160;
    const int boxX = c43 ? 280 : 380;  // dead-center 960 on 1920x1080; right=1540 clear of endTurnBtn (1548)
    const int maxTextW = boxW - 68;

    int bodyPx = 27;
    int lineStep = 32;
    auto lines = fonts.semibold.wrap(body, bodyPx, maxTextW, 3);
    // Step down slightly only when the text would otherwise clip across >2 lines at 27px.
    auto twoLines27 = fonts.semibold.wrap(body, 27, maxTextW, 2);
    if (lines.size() >= 3 || (lines.size() == 2 && twoLines27.size() == 2 &&
                              fonts.semibold.measure(body, 27) > maxTextW * 2 - 40)) {
        bodyPx = 23;
        lineStep = 28;
        lines = fonts.semibold.wrap(body, bodyPx, maxTextW, 3);
    }

    const int headerBandH = 42;
    const int textBlockH = static_cast<int>(lines.size()) * lineStep;
    const int minH = c43 ? 136 : 126;
    const int maxH = c43 ? 172 : 138;
    const int boxH = std::clamp(headerBandH + 14 + textBlockH + 14, minH, maxH);
    const int midlineY = c43 ? 510 : 511;  // keeps opponent bottom (441) and player READY badges (582+) visible
    const int boxY = std::clamp(midlineY - boxH / 2, c43 ? 426 : 443, (c43 ? 600 : 581) - boxH);

    const ui::Rect r{boxX, boxY, boxW, boxH};
    canvas.fillRect({r.x + 6, r.y + 6, r.w, r.h}, ui::rgba(0, 0, 0, 178), 18);
    canvas.fillRect(r, ui::rgba(8, 15, 30, 246), 18);
    canvas.strokeRect(r, ui::rgba(245, 200, 96, 245), 3, 18);
    canvas.strokeRect({r.x + 4, r.y + 4, r.w - 8, r.h - 8}, ui::rgba(255, 232, 160, 68), 1, 14);
    canvas.fillRect({r.x + 6, r.y + 9, 7, r.h - 18}, kGold, 4);

    // Header row: lesson title on left, progress dots + step badge on right.
    const int hdrPx = 19;
    fonts.bold.drawTruncated(canvas, header, r.x + 28, r.y + 10, hdrPx, r.w - 280, kGold);
    if (totalSteps > 0) {
        const int shownStep = std::min(tutorialStepIdx_ + 1, totalSteps);
        const std::string stepBadge = std::to_string(shownStep) + " / " + std::to_string(totalSteps);
        const int badgeW = std::max(72, fonts.bold.measure(stepBadge, 15) + 22);
        const ui::Rect pill{r.x + r.w - 22 - badgeW, r.y + 8, badgeW, 26};
        canvas.fillRect(pill, ui::rgba(250, 204, 21, 40), 13);
        canvas.strokeRect(pill, kGold, 1, 13);
        const int sw = fonts.bold.measure(stepBadge, 15);
        fonts.bold.draw(canvas, stepBadge, pill.x + (pill.w - sw) / 2,
                        fonts.bold.centeredY(pill.y, pill.h, 15), 15, ui::rgba(254, 240, 138));

        const int dotSize = 9;
        const int dotGap = 7;
        const int dotsW = totalSteps * dotSize + std::max(0, totalSteps - 1) * dotGap;
        const int dotsX = pill.x - 14 - dotsW;
        const int dotY = r.y + 16;
        for (int i = 0; i < totalSteps; ++i) {
            const ui::Color dc = (i < shownStep) ? kGold : ui::rgba(148, 163, 184, 95);
            canvas.fillRect({dotsX + i * (dotSize + dotGap), dotY, dotSize, dotSize}, dc, 4);
        }
    }

    canvas.fillRect({r.x + 26, r.y + headerBandH, r.w - 52, 1}, ui::rgba(250, 204, 21, 90));

    // Centered, large instruction text inside the remaining vertical area.
    const int bodyAreaTop = r.y + headerBandH + 4;
    const int bodyAreaH = (r.y + r.h - 6) - bodyAreaTop;
    int ty = bodyAreaTop + std::max(0, (bodyAreaH - textBlockH) / 2);
    for (const auto& ln : lines) {
        const int lw = fonts.semibold.measure(ln, bodyPx);
        const int lx = r.x + 20 + std::max(0, (r.w - 40 - lw) / 2);
        fonts.semibold.draw(canvas, ln, lx, ty, bodyPx, kTextPrimary);
        ty += lineStep;
    }
}

void TcgUi::renderMulliganChoiceOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    if (!kExpandedArena) canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 175));
    const ui::Rect box{kW / 2 - 390, 232, 780, 444};
    if (kExpandedArena) {
        drawDecisionTray(canvas, box, 11);
    } else {
        canvas.fillRect(box, kPanel, 22);
        canvas.strokeRect(box, kGold, 3, 22);
    }
    const char* title = tcgText("Sem criatura para o 1º turno");
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 28)) / 2, box.y + 24, 28, kGold);
    const char* sub = isPracticeMatch_
                          ? tcgText("Treino: troque esta mão uma vez para comprar 5 novas cartas.")
                          : tcgText("Mulligan: troque esta mão uma vez para comprar 5 novas cartas.");
    fonts.regular.draw(canvas, sub, box.x + (box.w - fonts.regular.measure(sub, 16)) / 2, box.y + 62, 16, kTextSec);

    const auto& hum = engine_.player(duelMyPlayerIdx());
    const int n = std::min<int>(static_cast<int>(hum.hand.size()), 5);
    if (n > 0) {
        const int cardW = 128, cardH = 176, gap = 14;
        const int totalW = n * cardW + (n - 1) * gap;
        const int startX = box.x + (box.w - totalW) / 2;
        for (int i = 0; i < n; ++i) {
            const auto& inst = hum.hand[static_cast<size_t>(i)];
            if (const TcgCardDef* def = cat.findCard(inst.cardId)) {
                TcgCardRenderOptions o{};
                o.foil = inst.foil;
                o.fullArt = inst.fullArt;
                o.compact = true;
                drawTcgCard(canvas, fonts, cat, *def, {startX + i * (cardW + gap), box.y + 102, cardW, cardH}, nowSec, o);
            }
        }
    }

    drawButton(canvas, fonts, {kW / 2 - 330, 560, 310, 64},
               tcgText("Trocar mão (1×)"), mulliganChoiceIdx_ == 0, kGold, false, 19);
    drawButton(canvas, fonts, {kW / 2 + 20, 560, 310, 64},
               tcgText("Manter mão"), mulliganChoiceIdx_ == 1, kEmerald, false, 19);
}

void TcgUi::renderEnergyChoiceOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const int myIdx = duelMyPlayerIdx();
    const auto& hum = engine_.player(myIdx);
    const TcgCardDef* energyDef = nullptr;
    if (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size())) {
        energyDef = cat.findCard(hum.hand[static_cast<size_t>(pendingHandCardIdx_)].cardId);
    }

    // Contextual hint: compute what Reserve vs Attach unlocks right now
    std::string reserveUnlockFirst;
    int reserveUnlockCount = 0;
    bool hasAttachBonusCreature = false;
    for (int s = 0; s < 4; ++s) {
        if (!hum.creatures[static_cast<size_t>(s)].has_value()) continue;
        const TcgCardDef* crDef = cat.findCard(hum.creatures[static_cast<size_t>(s)]->card.cardId);
        if (crDef && crDef->effectId == TcgEffectId::OnAttachEnergyBuffAtk) {
            hasAttachBonusCreature = true;
            break;
        }
    }
    if (energyDef && energyDef->kind == TcgCardKind::Energy) {
        const int baseFree = engine_.readyFreeEnergyCount(myIdx);
        for (int i = 0; i < static_cast<int>(hum.hand.size()); ++i) {
            if (i == pendingHandCardIdx_) continue;
            const TcgCardDef* c = cat.findCard(hum.hand[static_cast<size_t>(i)].cardId);
            if (!c || c->kind == TcgCardKind::Energy) continue;
            if (engine_.canAffordCard(myIdx, *c)) continue;
            int el = 0, any = 0;
            engine_.effectiveCost(myIdx, *c, &el, &any);
            if (baseFree + 1 < el + any) continue;
            const int baseElem = engine_.readyFreeEnergyOfElement(myIdx, c->element);
            if (baseElem + (energyDef->element == c->element ? 1 : 0) >= el) {
                if (reserveUnlockFirst.empty()) reserveUnlockFirst = tcgText(c->name.c_str());
                ++reserveUnlockCount;
            }
        }
    }

    if (!kExpandedArena) canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 175));
    const ui::Rect box{kW / 2 - 380, 245, 760, 428};
    if (kExpandedArena) {
        drawDecisionTray(canvas, box, 11);
        fonts.bold.draw(canvas, tcgText("Onde jogar esta energia?"), box.x + 94, box.y + 25, 30, kTextPrimary);
        const int x = box.x + 332;
        const int colW = box.x + box.w - x - 34;
        fonts.bold.draw(canvas, tcgText("Ligar em criatura"), x, box.y + 104, 23, kTextPrimary);
        const char* attachDesc = hasAttachBonusCreature
            ? tcgText("+100/+100 e ativa bônus ao ligar (criaturas já atacam sem energia).")
            : tcgText("+100 ATK/+100 HP. Criaturas já atacam sem energia ligada.");
        int ay = box.y + 136;
        for (const auto& ln : fonts.regular.wrap(attachDesc, 15, colW, 2)) {
            fonts.regular.draw(canvas, ln, x, ay, 15, kTextSec);
            ay += 20;
        }
        canvas.fillRect({x, box.y + 190, colW, 1}, ui::rgba(70, 75, 90));
        fonts.bold.draw(canvas, tcgText("Reserva livre"), x, box.y + 206, 23, kTextPrimary);
        std::string reserveDesc;
        ui::Color reserveCol = kTextSec;
        if (reserveUnlockCount == 1) {
            reserveDesc = std::string(tcgText("Libera agora: ")) + reserveUnlockFirst;
            reserveCol = kGold;
        } else if (reserveUnlockCount > 1) {
            reserveDesc = std::string(tcgText("Libera agora: ")) + reserveUnlockFirst +
                          " (+" + std::to_string(reserveUnlockCount - 1) + ")";
            reserveCol = kGold;
        } else {
            reserveDesc = tcgText("Paga o custo de criaturas, magias e equipamentos.");
        }
        int ry = box.y + 238;
        for (const auto& ln : fonts.regular.wrap(reserveDesc, 15, colW, 2)) {
            fonts.regular.draw(canvas, ln, x, ry, 15, reserveCol);
            ry += 20;
        }
    } else {
        canvas.fillRect(box, kPanel, 22);
        canvas.strokeRect(box, kGold, 3, 22);

        fonts.bold.draw(canvas, tcgText("ONDE JOGAR ESTA ENERGIA? (1 POR TURNO)"),
                        box.x + (box.w - fonts.bold.measure(tcgText("ONDE JOGAR ESTA ENERGIA? (1 POR TURNO)"), 23)) / 2,
                        box.y + 24, 23, kGold);
        std::string subStr = (reserveUnlockCount > 0)
            ? (std::string(tcgText("Reserva Livre libera agora: ")) + reserveUnlockFirst +
               (reserveUnlockCount > 1 ? (" (+" + std::to_string(reserveUnlockCount - 1) + ")") : ""))
            : std::string(tcgText("Ligar dá +100/+100 (atacar não exige energia); Reserva paga custos."));
        fonts.regular.drawTruncated(canvas, subStr, box.x + 28, box.y + 60, 16, box.w - 56,
                                    reserveUnlockCount > 0 ? kGold : kTextSec);
    }
    if (pendingHandCardIdx_ >= 0 && pendingHandCardIdx_ < static_cast<int>(hum.hand.size())) {
        const auto& inst = hum.hand[static_cast<size_t>(pendingHandCardIdx_)];
        if (const TcgCardDef* def = cat.findCard(inst.cardId)) {
            TcgCardRenderOptions o{}; o.foil = inst.foil; o.fullArt = inst.fullArt; o.compact = true;
            drawTcgCard(canvas, fonts, cat, *def, {kExpandedArena ? box.x + 129 : kW / 2 - 76, box.y + 98, 152, 200}, nowSec, o);
        }
    }

    drawButton(canvas, fonts, {kW / 2 - 330, 560, 310, 64},
               tcgText("Ligar em Criatura"), energyChoiceIdx_ == 0, kEmerald, !engine_.hasAnyFriendlyCreature(duelMyPlayerIdx()), 19);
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
    const int myIdx = duelMyPlayerIdx();
    if (tp.trapOwner != myIdx) {
        const ui::Rect waitBox{kW / 2 - 330, 396, 660, 138};
        canvas.fillRect({0, 0, kW, kH}, ui::rgba(6, 10, 20, 105));
        canvas.fillRect({waitBox.x + 4, waitBox.y + 8, waitBox.w, waitBox.h}, ui::rgba(0, 0, 0, 160), 18);
        canvas.fillRect(waitBox, ui::rgba(14, 22, 38, 246), 18);
        canvas.strokeRect(waitBox, kGold, 2, 18);
        const char* waitTitle = tcgText("Aguardando resposta do oponente...");
        fonts.bold.draw(canvas, waitTitle,
                        waitBox.x + (waitBox.w - fonts.bold.measure(waitTitle, 24)) / 2,
                        waitBox.y + 30, 24, kGold);
        fonts.regular.drawTruncated(canvas, tp.eventSummary,
                                    waitBox.x + 28, waitBox.y + 82, 16, waitBox.w - 56, kTextSec);
        return;
    }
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

    // Unified Sculpted Split Action Ribbon: Left = Ativar Armadilha (emerald), Right = Guardar (crimson)
    const ui::Rect bLeft = trapChoiceButton(eligCount, 0);
    const ui::Rect bRight = trapChoiceButton(eligCount, 1);
    const ui::Rect splitR{bLeft.x, bLeft.y, bLeft.w + bRight.w, bLeft.h};
    drawSplitActionRibbon(canvas, fonts, splitR,
                          tcgText("Ativar Armadilha"), tcgText("Guardar"),
                          true, true, trapChoiceBtn_ == 0 ? 1 : 2, nowSec);
}

void TcgUi::renderDuelPauseOverlay(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 185));
    const ui::Rect box{kW / 2 - 260, 300, 520, 412};
    canvas.fillRect(box, kPanel, 20);
    canvas.strokeRect(box, kBorderFocus, 2, 20);
    const char* title = tcgText("PAUSA — PSBOX TCG");
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 26)) / 2, box.y + 28, 26, kTextPrimary);

    drawButton(canvas, fonts, {kW / 2 - 210, 396, 420, 56}, tcgText("Continuar Duelo"), duelPauseIdx_ == 0, kEmerald, false, 19);
    drawButton(canvas, fonts, {kW / 2 - 210, 466, 420, 56},
               autoPassEnabled_ ? tcgText("Auto-Passar: Ligado") : tcgText("Auto-Passar: Desligado"),
               duelPauseIdx_ == 1, kGold, false, 19);
    drawButton(canvas, fonts, {kW / 2 - 210, 536, 420, 56}, tcgText("Render-se"), duelPauseIdx_ == 2, kDanger, false, 19);
    drawButton(canvas, fonts, {kW / 2 - 210, 606, 420, 56},
               tutorialLesson_ >= 0 ? tcgText("Voltar ao Tutorial") : tcgText("Sair ao Menu TCG"),
               duelPauseIdx_ == 3, kBorderFocus, false, 19);
}

void TcgUi::renderDuelResultOverlay(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    const int myIdx = duelMyPlayerIdx();
    const int oppIdx = 1 - myIdx;
    const bool won = (engine_.winner() == myIdx);
    const auto& st = engine_.stats();
    auto onlineZeroReasonLabel = [&]() -> const char* {
        if (onlineSettleFailed_) return tcgText("0 Gold (erro ao confirmar)");
        if (onlineRewardCapReason_ == "pair_cap") return tcgText("0 Gold (limite 2/h vs oponente)");
        if (onlineRewardCapReason_ == "hourly_cap") return tcgText("0 Gold (teto 60G/h atingido)");
        if (onlineRewardCapReason_ == "daily_cap") return tcgText("0 Gold (teto 120G/dia atingido)");
        if (onlineRewardCapReason_ == "room_short_match") return tcgText("0 Gold (sala < 2 turnos)");
        return tcgText("Casual Online · 0 Gold");
    };
    if (kExpandedArena) {
        const ui::Rect panel{(kW - 1080) / 2, (kH - 530) / 2, 1080, 530};
        canvas.fillRect({0, 0, kW, kH}, ui::rgba(6, 9, 16, 130));
        drawLobbyArt(canvas, won ? 9 : 10, panel);
        drawLobbyArt(canvas, 14, panel);
        // Cleanly mask the left-clipped icons baked into result-victory.jpg / result-defeat.jpg
        // and draw crisp unclipped PixelLab / official icons in their place!
        canvas.fillRect({panel.x + 560, panel.y + 158, 60, 198}, ui::rgba(14, 22, 39));
        drawTcgUiIcon(canvas, "icon_atk", panel.x + 572, panel.y + 168, 34, 34);
        // Crisp golden hourglass/turn emblem
        {
            const int hx = panel.x + 589;
            const int hy = panel.y + 250;
            canvas.fillRect({hx - 11, hy - 14, 22, 3}, kGold, 1);
            canvas.fillRect({hx - 11, hy + 11, 22, 3}, kGold, 1);
            canvas.line(static_cast<float>(hx - 9), static_cast<float>(hy - 11), static_cast<float>(hx + 9), static_cast<float>(hy + 11), 2.5f, kGold);
            canvas.line(static_cast<float>(hx + 9), static_cast<float>(hy - 11), static_cast<float>(hx - 9), static_cast<float>(hy + 11), 2.5f, kGold);
            canvas.fillCircle(static_cast<float>(hx), static_cast<float>(hy), 3.0f, ui::rgba(254, 243, 199));
        }
        const bool showCoinIcon =
            (!isPracticeMatch_ &&
             ((engine_.isPvpDuel() && ((!onlineMatchId_.empty() && !onlineSettleDone_) || duelGoldAwarded_ > 0)) ||
              (!engine_.isPvpDuel() && won && duelGoldAwarded_ > 0)));
        if (showCoinIcon) {
            if (const ui::Image* coin = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin22)) {
                canvas.drawImage(*coin, panel.x + 577, panel.y + 305);
            }
        }
        const int x = panel.x + 628;
        const auto accent = won ? kGold : ui::rgba(201, 226, 253);
        const char* title = won ? tcgText("Vitória") : tcgText("Derrota");
        fonts.bold.draw(canvas, title, panel.x + 793 - fonts.bold.measure(title, 64) / 2, panel.y + 44, 64, accent);
        canvas.fillRect({panel.x + 564, panel.y + 137, 446, 1}, ui::rgba(170, 139, 87));
        fonts.semibold.drawTruncated(canvas, engine_.player(oppIdx).name, x, panel.y + 171, 27, 394, kTextPrimary);
        fonts.regular.draw(canvas, std::to_string(st.turnsPlayed) + (st.turnsPlayed == 1 ? tcgText(" turno") : tcgText(" turnos")),
                           x, panel.y + 237, 25, kTextPrimary);
        if (tutorialLesson_ >= 0) {
            if (won && tutorialBoosterGrantedThisDuel_) {
                fonts.bold.drawTruncated(canvas, tcgText("+1 Pacote Booster S01!"), x, panel.y + 303, 25, 394, kGold);
            } else if (won && tutorialClaimFailed_) {
                fonts.bold.drawTruncated(canvas, tcgText("Erro ao confirmar booster — tente novamente"), x, panel.y + 305, 18, 394, kDanger);
            } else if (won) {
                fonts.bold.drawTruncated(canvas, tcgText("Lição concluída · Booster já resgatado"), x, panel.y + 305, 19, 394, kEmerald);
            } else {
                fonts.bold.drawTruncated(canvas, tcgText("Tutorial · Tente novamente!"), x, panel.y + 303, 22, 394, kBorderFocus);
            }
        } else if (isPracticeMatch_) {
            fonts.bold.draw(canvas, tcgText("Prática · 0 Gold"), x, panel.y + 303, 25, kBorderFocus);
        } else if (engine_.isPvpDuel()) {
            if (duelGoldAwarded_ > 0) {
                const std::string rewStr = "+" + std::to_string(duelGoldAwarded_) + tcgText(" PSBox Gold") +
                                           (!onlineRewardCapReason_.empty() ? tcgText(" (teto parcial)") : "");
                fonts.bold.drawTruncated(canvas, rewStr, x, panel.y + 303, 25, 394, kGold);
            } else if (!onlineMatchId_.empty() && !onlineSettleDone_) {
                fonts.bold.drawTruncated(canvas, won ? tcgText("Confirmando +20 Gold...") : tcgText("Confirmando +5 Gold..."),
                                         x, panel.y + 303, 24, 394, kGold);
            } else if (!onlineMatchId_.empty()) {
                fonts.bold.drawTruncated(canvas, onlineZeroReasonLabel(), x, panel.y + 305, 20, 394,
                                         onlineSettleFailed_ ? kDanger : kBorderFocus);
            } else {
                fonts.bold.draw(canvas, tcgText("Duelo Online Casual"), x, panel.y + 303, 24, won ? kEmerald : kTextSec);
            }
        } else if (won) {
            if (duelGoldAwarded_ > 0) {
                fonts.bold.draw(canvas, "+" + std::to_string(duelGoldAwarded_) + tcgText(" PSBox Gold"), x, panel.y + 303, 27, kGold);
            } else {
                fonts.semibold.draw(canvas, tcgText("0 Gold (não confirmado pelo servidor)"), x, panel.y + 305, 21, kTextSec);
            }
        }
        const bool localMyRem = (localRoomInfo_.localSeat >= 0 && localRoomInfo_.localSeat <= 1) &&
                                localRoomInfo_.seatRematch[static_cast<size_t>(localRoomInfo_.localSeat)];
        const bool localOppRem = (localRoomInfo_.localSeat >= 0 && localRoomInfo_.localSeat <= 1) &&
                                 localRoomInfo_.seatRematch[static_cast<size_t>(1 - localRoomInfo_.localSeat)];
        const char* localRemLbl = localMyRem
                                      ? tcgText("Aguardando...")
                                      : (localOppRem ? tcgText("Aceitar Revanche!") : tcgText("Revanche"));
        const char* pvpRemLbl = onlineMyRematch_
                                    ? tcgText("Aguardando...")
                                    : (onlineOppRematch_ ? tcgText("Aceitar Revanche!") : tcgText("Revanche"));
        const char* primaryLbl = engine_.isLocalVersus()
                                     ? localRemLbl
                                     : (engine_.isPvpDuel()
                                            ? pvpRemLbl
                                            : (hasPendingTutorialBooster()
                                                   ? tcgText("Abrir Booster!")
                                                   : (tutorialLesson_ >= 0 ? tcgText("Rejogar Lição") : tcgText("Revanche"))));
        const char* secondaryLbl = engine_.isLocalVersus()
                                       ? tcgText("Menu TCG")
                                       : (engine_.isPvpDuel()
                                              ? tcgText("Lobby Online")
                                              : (tutorialLesson_ >= 0 ? tcgText("Lições") : tcgText("Menu TCG")));
        const ui::Rect splitR{resultButton(0).x, resultButton(0).y, resultButton(0).w + resultButton(1).w, resultButton(0).h};
        drawSplitActionRibbon(canvas, fonts, splitR,
                              primaryLbl,
                              secondaryLbl,
                              engine_.isLocalVersus() ? !localMyRem : !onlineMyRematch_, true, duelResultIdx_ == 0 ? 1 : 2, menuAnimSec_);
        return;
    }
    canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 196));

    const ui::Rect box{kW / 2 - 340, 260, 680, 460};
    canvas.fillRect(box, kExpandedArena ? ui::rgba(12, 21, 32, 210) : kPanel, 24);
    canvas.strokeRect(box, won ? kGold : kDanger, 3, 24);

    const char* title = won ? tcgText("VITÓRIA NO DUELO!") : tcgText("DERROTA NO DUELO");
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 36)) / 2, box.y + 38, 36,
                    won ? kGold : kDanger);

    if (tutorialLesson_ >= 0) {
        const char* tutRes = (won && tutorialBoosterGrantedThisDuel_)
                                 ? tcgText("+1 Pacote Booster S01!")
                                 : (won && tutorialClaimFailed_
                                        ? tcgText("Erro ao confirmar booster — tente novamente")
                                        : (won ? tcgText("Lição concluída · Booster já resgatado")
                                               : tcgText("Tutorial · Tente novamente!")));
        fonts.bold.draw(canvas, tutRes, box.x + (box.w - fonts.bold.measure(tutRes, 20)) / 2, box.y + 96, 20,
                        (won && tutorialBoosterGrantedThisDuel_) ? kGold : (tutorialClaimFailed_ ? kDanger : kEmerald));
    } else if (isPracticeMatch_) {
        const char* prac = tcgText("Prática · 0 Gold");
        fonts.bold.draw(canvas, prac, box.x + (box.w - fonts.bold.measure(prac, 20)) / 2, box.y + 96, 20, kBorderFocus);
    } else if (engine_.isPvpDuel()) {
        if (duelGoldAwarded_ > 0) {
            const std::string rew = "+" + std::to_string(duelGoldAwarded_) + tcgText(" Gold adicionado à carteira do Loft!");
            fonts.bold.draw(canvas, rew, box.x + (box.w - fonts.bold.measure(rew, 20)) / 2, box.y + 96, 20, kEmerald);
        } else if (!onlineMatchId_.empty() && !onlineSettleDone_) {
            const char* pend = won ? tcgText("Confirmando +20 Gold...") : tcgText("Confirmando +5 Gold...");
            fonts.bold.draw(canvas, pend, box.x + (box.w - fonts.bold.measure(pend, 20)) / 2, box.y + 96, 20, kGold);
        } else if (!onlineMatchId_.empty()) {
            const char* capLbl = onlineZeroReasonLabel();
            fonts.bold.draw(canvas, capLbl, box.x + (box.w - fonts.bold.measure(capLbl, 19)) / 2, box.y + 96, 19,
                            onlineSettleFailed_ ? kDanger : kBorderFocus);
        }
    } else if (won && duelGoldAwarded_ > 0) {
        const std::string rew = "+" + std::to_string(duelGoldAwarded_) + tcgText(" Gold adicionado à carteira do Loft!");
        fonts.bold.draw(canvas, rew, box.x + (box.w - fonts.bold.measure(rew, 20)) / 2, box.y + 96, 20, kEmerald);
    }

    const ui::Rect statBox{box.x + 48, box.y + 148, box.w - 96, 174};
    canvas.fillRect(statBox, kPanelSub, 14);
    fonts.semibold.draw(canvas, tcgText("Oponente: ") + engine_.player(oppIdx).name, statBox.x + 24, statBox.y + 20, 18, kTextPrimary);
    fonts.regular.draw(canvas, tcgText("Turnos jogados: ") + std::to_string(st.turnsPlayed), statBox.x + 24, statBox.y + 58, 17, kTextSec);
    fonts.regular.draw(canvas, tcgText("Dano direto causado: ") + std::to_string(st.damageDealtByPlayer[static_cast<size_t>(myIdx)]) + tcgText(" PV"), statBox.x + 24, statBox.y + 92, 17, kTextSec);
    fonts.regular.draw(canvas, tcgText("Criaturas abatidas: ") + std::to_string(st.creaturesDestroyedByPlayer[static_cast<size_t>(myIdx)]) +
                               tcgText("   •   Armadilhas ativadas: ") + std::to_string(st.trapsActivatedByPlayer[static_cast<size_t>(myIdx)]),
                       statBox.x + 24, statBox.y + 126, 17, kTextSec);

    drawButton(canvas, fonts, {kW / 2 - 250, 620, 230, 58},
               engine_.isPvpDuel() ? tcgText("Lobby Online")
                                   : (hasPendingTutorialBooster() ? tcgText("Abrir Booster!") : tcgText("Revanche")),
               duelResultIdx_ == 0, kEmerald, false, 20);
    drawButton(canvas, fonts, {kW / 2 + 20, 620, 230, 58},
               tutorialLesson_ >= 0 ? tcgText("Lições") : tcgText("Menu TCG"),
               duelResultIdx_ == 1, kBorderFocus, false, 20);
}

void TcgUi::renderDuelInspector(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const DuelLayout L{offloadHandToSecondScreen_};
    const auto& cat = TcgCatalog::shared();
    const int myIdx = duelMyPlayerIdx();
    const auto& hum = engine_.player(myIdx);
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
                engine_.canActivateCreatureAbility(myIdx, duelBoardSlot_)) {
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
                              ? tcgText("Invocação grátis. Ataca a partir do próximo turno (sem exigir Energia).")
                              : tcgText("Invoque pagando da Reserva Livre. Ataca a partir do próximo turno.");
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
        const ui::Color col = ev.important ? (ev.actorPlayer == myIdx ? kGold : ui::rgba(252, 165, 165)) : kTextSec;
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

        // Ultra-discreet exit hint pill tucked into bottom-right corner (clamped safely on 4:3)
        const char* exitHint = tcgText("[R3 / X / O] Sair   •   [△] Carta");
        const int hintPx = offloadHandToSecondScreen_ ? 18 : 13;
        const int hw = fonts.semibold.measure(exitHint, hintPx) + 28;
        const int rightBound = offloadHandToSecondScreen_ ? 1656 : (kW - 22);
        const ui::Rect pill{rightBound - hw, kH - 46, hw, offloadHandToSecondScreen_ ? 34 : 28};
        canvas.fillRect(pill, ui::rgba(6, 10, 22, 178), 14);
        canvas.strokeRect(pill, ui::rgba(255, 255, 255, 55), 1, 14);
        fonts.semibold.draw(canvas, exitHint, pill.x + 14, fonts.semibold.centeredY(pill.y, pill.h, hintPx),
                            hintPx, ui::rgba(226, 232, 240, 225));
        return;
    }

    // Stage 1: Full Card Inspection Zoom!
    canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 234));

    const bool dsCompact = offloadHandToSecondScreen_;
    const int zh = dsCompact ? 800 : ((kH * 80) / 100);
    const int zw = (zh * 280) / 400;
    const ui::Rect cardR = dsCompact
        ? ui::Rect{284, (kH - 56 - zh) / 2 + 8, zw, zh}
        : ui::Rect{(kW - zw) / 2, (kH - 52 - zh) / 2 + 8, zw, zh};

    // Fast crisp rectangular golden/elemental glow
    const ui::Color aura = def->isBasicEnergy() ? ev.color : (fa ? kGold : rv.border);
    canvas.strokeRect({cardR.x - 10, cardR.y - 10, cardR.w + 20, cardR.h + 20}, ui::withAlpha(aura, 45), 6, 28);
    canvas.strokeRect({cardR.x - 5, cardR.y - 5, cardR.w + 10, cardR.h + 10}, ui::withAlpha(aura, 115), 3, 24);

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

    const uint32_t kwBits = def->effectiveKeywords();
    const auto kwInfo = explainPrimaryKeyword(*def);

    if (dsCompact) {
        // Large high-readability Side Inspector Panel strictly inside the 4:3 safe crop [264..1656]
        const ui::Rect infoBox{cardR.x + cardR.w + 24, cardR.y + 18, 1644 - (cardR.x + cardR.w + 24), cardR.h - 36};
        canvas.fillRect({infoBox.x + 6, infoBox.y + 8, infoBox.w, infoBox.h}, ui::rgba(0, 0, 0, 175), 16);
        canvas.fillRect(infoBox, ui::rgba(14, 22, 19, 250), 16);
        canvas.strokeRect(infoBox, ui::withAlpha(aura, 210), 2, 16);

        int cy = infoBox.y + 24;
        const int padX = 24;
        const int innerW = infoBox.w - padX * 2;
        fonts.bold.drawTruncated(canvas, def->name, infoBox.x + padX, cy, 30, innerW, ui::rgba(248, 250, 252));
        cy += 42;

        const std::string meta = std::string(ev.name) + " • " +
            (def->subtype.empty() ? cardKindLabel(def->kind) : tcgText(def->subtype.c_str()));
        fonts.semibold.drawTruncated(canvas, meta, infoBox.x + padX, cy, 21, innerW, ev.color);
        cy += 34;

        if (def->kind == TcgCardKind::Creature) {
            const int showAtk = (atk >= 0) ? atk : def->atk;
            const int showHp = (hp >= 0) ? hp : def->hp;
            const std::string stats = "ATK " + std::to_string(showAtk) + "   •   HP " + std::to_string(showHp) +
                                      "   •   " + tcgText("Custo") + " " + std::to_string(def->cost);
            fonts.bold.draw(canvas, stats, infoBox.x + padX, cy, 22, kGold);
            cy += 36;
        }

        canvas.fillRect({infoBox.x + padX, cy, innerW, 2}, ui::rgba(167, 243, 208, 60));
        cy += 18;

        if (!def->text.empty()) {
            for (const auto& ln : fonts.regular.wrap(def->text, 24, innerW, 8)) {
                fonts.regular.draw(canvas, ln, infoBox.x + padX, cy, 24, ui::rgba(240, 248, 244));
                cy += 32;
            }
            cy += 14;
        }

        if (kwBits != 0 && !kwInfo.title.empty() && !kwInfo.desc.empty()) {
            const auto kwLines = fonts.regular.wrap(kwInfo.desc, 22, innerW - 32, 5);
            const int kwH = 60 + static_cast<int>(kwLines.size()) * 28 + 14;
            if (cy + kwH <= infoBox.y + infoBox.h - 20) {
                const ui::Rect kwR{infoBox.x + padX, cy, innerW, kwH};
                canvas.fillRect(kwR, ui::rgba(24, 34, 28, 245), 12);
                canvas.strokeRect(kwR, ui::rgba(253, 224, 71, 210), 2, 12);
                drawTcgKeywordToken(canvas, kwR.x + 28, kwR.y + 30, 38, kwBits, false);
                fonts.bold.drawTruncated(canvas, kwInfo.title, kwR.x + 58, kwR.y + 18, 24, kwR.w - 72, kGold);
                int ky = kwR.y + 56;
                for (const auto& l : kwLines) {
                    fonts.regular.draw(canvas, l, kwR.x + 16, ky, 22, ui::rgba(248, 242, 224));
                    ky += 28;
                }
                cy += kwH + 14;
            }
        }

        if (!def->flavor.empty() && cy + 56 <= infoBox.y + infoBox.h - 14) {
            for (const auto& ln : fonts.regular.wrap("\"" + def->flavor + "\"", 19, innerW, 3)) {
                fonts.regular.draw(canvas, ln, infoBox.x + padX, cy, 19, ui::rgba(168, 190, 178, 210));
                cy += 25;
            }
        }
    } else if (kwBits != 0 && !kwInfo.title.empty() && !kwInfo.desc.empty()) {
        // 16:9 widescreen Keyword Explanation Popup beside the inspected card
        const auto kwLines = fonts.regular.wrap(kwInfo.desc, 17, 400, 5);
        const int kwH = std::max(178, 96 + static_cast<int>(kwLines.size()) * 22 + 12);
        const ui::Rect kwBox{cardR.x + cardR.w + 26, cardR.y + 210, 440, kwH};
        canvas.fillRect({kwBox.x + 5, kwBox.y + 7, kwBox.w, kwBox.h}, ui::rgba(0, 0, 0, 165), 14);
        canvas.fillRect(kwBox, ui::rgba(14, 24, 38, 248), 14);
        canvas.strokeRect(kwBox, ui::rgba(232, 192, 102, 245), 2, 14);
        drawTcgKeywordToken(canvas, kwBox.x + 42, kwBox.y + 42, 46, kwBits, false);
        fonts.bold.draw(canvas, kwInfo.title, kwBox.x + 76, kwBox.y + 28, 22, kGold);
        canvas.fillRect({kwBox.x + 20, kwBox.y + 74, kwBox.w - 40, 1}, ui::rgba(216, 178, 92, 110));
        int ky = kwBox.y + 88;
        for (const auto& l : kwLines) {
            fonts.regular.draw(canvas, l, kwBox.x + 20, ky, 17, ui::rgba(232, 240, 248));
            ky += 22;
        }
    }

    if (kExpandedArena && screen_ == TcgScreen::DuelArena) {
        online::drawOnlinePlaqueButton(canvas, fonts, {kW / 2 - 110, kH - 56, 220, 44},
                                       online::OnlineArtId::PlaqueBackSec,
                                       tcgText("Fechar"), true, kGold, false, 16, nowSec);
        return;
    }

    if (screen_ == TcgScreen::Album || screen_ == TcgScreen::DeckBuilder) return;

    // Sleek bottom clickable buttons (zero [Esc]/[O]/[X] bracket prefixes!)
    online::drawOnlinePlaqueButton(canvas, fonts, {kW / 2 - 270, kH - 56, 286, 44},
                                   online::OnlineArtId::PlaqueHeroIdle,
                                   tcgText("Arte em Tela Cheia"), true, kGold, false, 15, nowSec);
    online::drawOnlinePlaqueButton(canvas, fonts, {kW / 2 + 30, kH - 56, 220, 44},
                                   online::OnlineArtId::PlaqueBackSec,
                                   tcgText("Fechar"), false, kBorderFocus, false, 15, nowSec);
}

void TcgUi::renderNoticeBanner(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    if (noticeText_.empty() || noticeTimer_ <= 0.0f) return;
    if (zoomMode_ == CardZoomMode::Off && screen_ == TcgScreen::DuelArena &&
        (duelPaused_ || engine_.isGameOver() || engine_.hasPendingTrapPrompt() ||
         duelMode_ == DuelInputMode::EnergyChoice || duelMode_ == DuelInputMode::MulliganChoice)) {
        return;
    }
    const int px = 15;
    const int w = std::min(820, fonts.bold.measure(noticeText_, px) + 40);
    ui::Rect pill{kW - 24 - w, kH - 46, w, 38};
    if (screen_ == TcgScreen::BoosterShop && (boosterPhase_ == BoosterPhase::Idle || boosterPhase_ == BoosterPhase::PackShake))
        pill.y = BoosterLayout{}.buyBtn.y - pill.h - 10;
    canvas.fillRect(pill, ui::rgba(22, 30, 52, 248), 19);
    canvas.strokeRect(pill, kGoldBorder, 2, 19);
    fonts.bold.drawTruncated(canvas, noticeText_, pill.x + 20,
                             fonts.bold.centeredY(pill.y, pill.h, px), px, pill.w - 40, kGold);
}

void TcgUi::renderOnlineBackgroundQueuePill(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const std::string txt = std::string(tcgText("Buscando Duelo Online Casual (")) +
                            std::to_string(static_cast<int>(onlineWaitElapsedSec_)) + "s)...";
    const bool rightAlign = (screen_ == TcgScreen::Album || screen_ == TcgScreen::DeckBuilder);
    online::renderBackgroundQueuePill(canvas, fonts, nowSec, txt, kW, 18, rightAlign);
}

void TcgUi::renderOnlineReadyCheckModal(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    online::ReadyCheckLabels labels{};
    labels.eyebrow = tcgText("FILA CASUAL · OPONENTE ENCONTRADO");
    labels.title = tcgText("DUELO PRONTO!");
    labels.challengerLine = std::string(tcgText("Desafiante: ")) +
                            (onlineReadyOverlay_.opponentName.empty() ? std::string("Duelista") : onlineReadyOverlay_.opponentName);
    labels.oppReadyBadge = tcgText("✓ Oponente Pronto");
    labels.oppWaitBadge = tcgText("• Oponente");
    labels.youReadyBadge = tcgText("✓ Você Pronto");
    labels.youWaitPrefix = tcgText("• Você (");
    labels.promptSubtitle = tcgText("Confirme presença para iniciar a partida");
    labels.waitingSubtitle = tcgText("Confirmado! Aguardando resposta do oponente...");
    labels.acceptBtn = tcgText("ACEITAR");
    labels.readyBtn = tcgText("PRONTO!");
    labels.declineBtn = tcgText("RECUSAR");
    onlineReadyOverlay_.renderModal(canvas, fonts, nowSec, labels, kW, kH);
}

void TcgUi::renderGlobalOnlineOverlays(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    if (onlineState_ == OnlineLobbyState::SearchingQueue) {
        const int totSec = std::max(0, static_cast<int>(onlineWaitElapsedSec_));
        char mmss[16];
        std::snprintf(mmss, sizeof(mmss), "%02d:%02d", totSec / 60, totSec % 60);
        const std::string txt = std::string(tcgText("FILA CASUAL TCG · ")) + mmss;
        online::renderBackgroundQueuePill(canvas, fonts, nowSec, txt, kW, 84, false);
    }
    if (onlineState_ == OnlineLobbyState::ReadyCheck) {
        renderOnlineReadyCheckModal(canvas, fonts, nowSec);
    }
}

bool TcgUi::handleGlobalOnlinePointer(int x, int y, bool clicked) {
    if (onlineState_ == OnlineLobbyState::ReadyCheck) {
        const auto act = onlineReadyOverlay_.handlePointer(x, y, clicked, kW, kH);
        if (act == online::ReadyCheckAction::Accepted) {
            respondOnlineReadyCheck(true);
            return true;
        }
        if (act == online::ReadyCheckAction::Declined) {
            respondOnlineReadyCheck(false);
            return true;
        }
        return true;
    }
    return false;
}

void TcgUi::fillCompanionJson(json::Value& out) const {
    const auto& cat = TcgCatalog::shared();
    auto colorHex = [](ui::Color c) -> std::string {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "#%02x%02x%02x",
                      static_cast<unsigned>(c & 0xFFu),
                      static_cast<unsigned>((c >> 8) & 0xFFu),
                      static_cast<unsigned>((c >> 16) & 0xFFu));
        return buf;
    };
    auto cardToJson = [&](const TcgCardDef& def, bool foil = false, bool fullArt = false,
                          int liveAtk = -1, int liveHp = -1, int liveMaxHp = -1) -> json::Value {
        const auto& ev = elementVisual(def.element);
        const auto& rv = rarityVisual(def.rarity);
        json::Value c = json::Value::object();
        c.set("id", def.id);
        c.set("name", tcgText(def.name.c_str()));
        c.set("foil", foil);
        c.set("fullArt", fullArt);
        c.set("element", ev.name);
        c.set("elementColor", colorHex(ev.color));
        c.set("kind", cardKindLabel(def.kind));
        c.set("rarity", rv.name);
        c.set("rarityColor", colorHex(rv.border));
        c.set("cost", def.cost);
        c.set("isEnergy", def.isBasicEnergy());
        c.set("isCreature", def.kind == TcgCardKind::Creature);
        c.set("atk", liveAtk >= 0 ? liveAtk : def.atk);
        c.set("hp", liveHp >= 0 ? liveHp : def.hp);
        c.set("maxHp", liveMaxHp >= 0 ? liveMaxHp : def.hp);
        return c;
    };

    const char* scr = "menu";
    switch (screen_) {
        case TcgScreen::DuelArena: scr = "duel"; break;
        case TcgScreen::DeckBuilder: scr = "deck"; break;
        case TcgScreen::Album: scr = "album"; break;
        case TcgScreen::BoosterShop: scr = "shop"; break;
        default: scr = "menu"; break;
    }
    out.set("screen", scr);

    // Resolve currently focused card across ALL TCG screens (Duel hand/board/enemy, DeckBuilder, Album, BoosterShop).
    const TcgCardDef* inspDef = nullptr;
    bool inspFoil = false, inspFA = false;
    int inspAtk = -1, inspHp = -1, inspMaxHp = -1;
    if (resolveZoomCard(inspDef, inspFoil, inspFA, inspAtk, inspHp, inspMaxHp) && inspDef) {
        out.set("focusedCard", cardToJson(*inspDef, inspFoil, inspFA, inspAtk, inspHp, inspMaxHp));
    }

    if (screen_ == TcgScreen::DuelArena) {
        const int myIdx = duelMyPlayerIdx();
        const int oppIdx = 1 - myIdx;
        const auto& hum = engine_.player(myIdx);
        const auto& opp = engine_.player(oppIdx);

        json::Value duel = json::Value::object();
        duel.set("myName", hum.name);
        duel.set("oppName", opp.name);
        duel.set("myHp", hum.hp);
        duel.set("oppHp", opp.hp);
        duel.set("maxHp", cat.balance().startingPlayerHp);
        duel.set("turn", engine_.turnNumber());
        duel.set("myTurn", engine_.activePlayer() == myIdx && !engine_.isGameOver());
        duel.set("over", engine_.isGameOver());
        duel.set("handIdx", duelHandIdx_);
        duel.set("boardSlot", duelBoardSlot_);
        duel.set("mode", duelMode_ == DuelInputMode::BrowseHand ? "hand"
                         : duelMode_ == DuelInputMode::BrowseBoard ? "board"
                         : duelMode_ == DuelInputMode::BrowseEnemyBoard ? "enemy"
                         : duelMode_ == DuelInputMode::SelectAttackTarget ? "target"
                         : duelMode_ == DuelInputMode::SelectFriendlySlot ? "slot" : "other");

        json::Value handArr = json::Value::array();
        const bool isMyTurn = (engine_.activePlayer() == myIdx && !engine_.isGameOver());
        for (size_t i = 0; i < hum.hand.size(); ++i) {
            const auto& inst = hum.hand[i];
            const TcgCardDef* def = cat.findCard(inst.cardId);
            if (!def) continue;
            json::Value hc = cardToJson(*def, inst.foil, inst.fullArt);
            hc.set("index", static_cast<int>(i));
            hc.set("selected", duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ == static_cast<int>(i));
            hc.set("playable", isMyTurn && engine_.canPlayCardFromHand(myIdx, static_cast<int>(i)));
            handArr.push(std::move(hc));
        }
        duel.set("hand", std::move(handArr));

        out.set("duel", std::move(duel));
    }
}

bool TcgUi::handleCompanionAction(const json::Value& body) {
    if (!body.has("action") || !body["action"].isString()) return false;
    const std::string act = body["action"].str();
    if (act == "toggle_zoom") {
        ui::NavInput nav{};
        nav.r3 = true;
        handleInput(nav);
        return true;
    }
    if (screen_ != TcgScreen::DuelArena) return false;
    const int myIdx = duelMyPlayerIdx();
    const auto& hum = engine_.player(myIdx);

    if (act == "select_hand") {
        int idx = static_cast<int>(body["index"].asInt(-1));
        bool play = body.has("play") && body["play"].asBool(false);
        if (idx < 0 || idx >= static_cast<int>(hum.hand.size())) return false;
        duelMode_ = DuelInputMode::BrowseHand;
        duelHandIdx_ = idx;
        if (play) {
            ui::NavInput nav{};
            nav.accept = true;
            handleInput(nav);
        }
        return true;
    }
    if (act == "select_board") {
        int slot = static_cast<int>(body["slot"].asInt(-1));
        bool trigger = body.has("trigger") && body["trigger"].asBool(false);
        if (slot < 0 || slot >= 4 || !hum.creatures[static_cast<size_t>(slot)].has_value()) return false;
        duelMode_ = DuelInputMode::BrowseBoard;
        duelBoardSlot_ = slot;
        if (trigger) {
            ui::NavInput nav{};
            nav.accept = true;
            handleInput(nav);
        }
        return true;
    }
    if (act == "end_turn") {
        ui::NavInput nav{};
        nav.r1 = true;
        handleInput(nav);
        return true;
    }
    if (act == "toggle_zone") {
        ui::NavInput nav{};
        nav.viewPressed = true;
        handleInput(nav);
        return true;
    }
    return false;
}

namespace {
struct TcgPngCache {
    std::mutex mu;
    std::unordered_map<std::string, std::string> entries;
    std::deque<std::string> order;
};
TcgPngCache& tcgPngCache() {
    static TcgPngCache cache;
    return cache;
}
void pngWriteToString(void* ctx, void* data, int size) {
    if (ctx && data && size > 0) {
        static_cast<std::string*>(ctx)->append(static_cast<const char*>(data), static_cast<size_t>(size));
    }
}
} // namespace

bool TcgUi::renderCardPng(const ui::Fonts& fonts, const std::string& cardId, bool foil, bool fullArt,
                          int atk, int hp, int maxHp, std::string& outPng) const {
    const auto& cat = TcgCatalog::shared();
    const TcgCardDef* def = cat.findCard(cardId);
    if (!def) return false;

    const std::string key = cardId + "|" + (foil ? "1" : "0") + "|" + (fullArt ? "1" : "0") + "|" +
                            std::to_string(atk) + "|" + std::to_string(hp) + "|" + std::to_string(maxHp);
    {
        auto& cache = tcgPngCache();
        std::lock_guard<std::mutex> lock(cache.mu);
        auto it = cache.entries.find(key);
        if (it != cache.entries.end()) {
            outPng = it->second;
            return true;
        }
    }

    constexpr int kW = 320;
    constexpr int kH = 448;
    ui::Canvas canvas(kW, kH, ui::rgba(0, 0, 0, 0));
    TcgCardRenderOptions opt{};
    opt.foil = foil;
    opt.fullArt = fullArt;
    opt.overrideAtk = atk;
    opt.overrideHp = hp;
    opt.overrideMaxHp = maxHp;
    drawTcgCard(canvas, fonts, cat, *def, {0, 0, kW, kH}, 0.0f, opt);

    outPng.clear();
    outPng.reserve(64 * 1024);
    stbi_write_png_compression_level = 1; // fast encode for <5ms localhost delivery
    if (!stbi_write_png_to_func(pngWriteToString, &outPng, kW, kH, 4, canvas.data(), kW * 4)) {
        return false;
    }

    {
        auto& cache = tcgPngCache();
        std::lock_guard<std::mutex> lock(cache.mu);
        if (cache.entries.find(key) == cache.entries.end()) {
            if (cache.order.size() >= 96) {
                cache.entries.erase(cache.order.front());
                cache.order.pop_front();
            }
            cache.order.push_back(key);
            cache.entries[key] = outPng;
        }
    }
    return true;
}

namespace {
struct TcgWoodTableCache {
    bool loaded = false;
    ui::Image img;
};
TcgWoodTableCache& tcgWoodTableCache() {
    static TcgWoodTableCache cache;
    return cache;
}
const ui::Image* getWoodTableBg() {
    auto& c = tcgWoodTableCache();
    if (!c.loaded) {
        c.loaded = true;
        std::string bytes;
        if (!fs::readFile(platform::assetDir() + "/loft/tcg/arena/wood_table.jpg", bytes)) {
            fs::readFile(platform::assetDir() + "/loft/tcg/arena/tavern.jpg", bytes);
        }
        if (!bytes.empty()) {
            ui::Image decoded;
            if (ui::decodeImage(bytes, decoded) && decoded.w > 0 && decoded.h > 0) {
                c.img = ui::coverResize(decoded, 1280, 960);
            }
        }
    }
    return (c.img.w > 0 && c.img.h > 0) ? &c.img : nullptr;
}

struct TcgHandLayout {
    int startIdx = 0;
    int endIdx = 0;
    int cardW = 180;
    int cardH = 252;
    int gap = 12;
    int startX = 0;
    int baseY = 640;
};

TcgHandLayout computeSecondaryHandLayout(int cw, int ch, int totalCards, int selectedIdx) {
    TcgHandLayout L{};
    if (totalCards <= 0) return L;
    constexpr int kMaxVisible = 7;
    const int vis = std::min(totalCards, kMaxVisible);
    if (totalCards > kMaxVisible) {
        int center = std::clamp(selectedIdx, 0, totalCards - 1);
        L.startIdx = std::clamp(center - kMaxVisible / 2, 0, totalCards - kMaxVisible);
        L.endIdx = L.startIdx + kMaxVisible;
    } else {
        L.startIdx = 0;
        L.endIdx = totalCards;
    }
    L.gap = (vis >= 6) ? 10 : 14;
    const int availW = cw - 48;
    L.cardW = std::min(200, std::max(132, (availW - (vis - 1) * L.gap) / vis));
    L.cardH = std::min(310, static_cast<int>(L.cardW * 1.4f));
    L.cardW = static_cast<int>(L.cardH / 1.4f);
    const int totalW = vis * L.cardW + (vis - 1) * L.gap;
    L.startX = (cw - totalW) / 2;
    L.baseY = ch - L.cardH - 22;
    return L;
}
} // namespace

void TcgUi::renderOnlineLobbySecondary(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const OnlineLobbySecondaryLayout layout(canvas.width(), canvas.height());
    const bool searching = onlineState_ == OnlineLobbyState::SearchingQueue;
    const bool idle = onlineState_ == OnlineLobbyState::Idle;
    const bool modal = onlinePinModalOpen_ || onlineState_ == OnlineLobbyState::WaitingRoom ||
                       onlineState_ == OnlineLobbyState::ReadyCheck;
    constexpr ui::Color brass = ui::rgba(216, 173, 78);
    constexpr ui::Color cream = ui::rgba(253, 241, 200);
    drawOnlineLobbyBackground(canvas);

    const char* casual = tcgText("Partida Casual");
    const char* ranked = tcgText("RANQUEADA · T1");
    const int halfMaxText = std::max(140, layout.modes.w / 2 - 58);
    int modeFont = 28;
    while (modeFont > 18 &&
           (fonts.bold.measure(casual, modeFont) > halfMaxText ||
            fonts.bold.measure(ranked, modeFont) + 32 > halfMaxText)) {
        --modeFont;
    }
    drawSplitActionRibbon(canvas, fonts, layout.modes, casual, ranked,
                          true, false, 1, nowSec, modeFont, true);
    if (const auto* lock = online::loadOnlineUiArt(online::OnlineArtId::IconSeasonLock20)) {
        const int lockX = std::max(layout.modes.x + layout.modes.w / 2 + 16,
                                   layout.modes.x + layout.modes.w * 3 / 4 -
                                       fonts.bold.measure(ranked, modeFont) / 2 - lock->w - 10);
        const int lockY = layout.modes.y + (layout.modes.h - lock->h) / 2;
        canvas.drawImage(*lock, lockX, lockY, 180);
    }

    auto drawPanel = [&](ui::Rect panel, const char* title) {
        canvas.fillRect({panel.x + 5, panel.y + 7, panel.w, panel.h}, ui::rgba(0, 0, 0, 150), 18);
        canvas.fillRect(panel, ui::rgba(10, 21, 41, 235), 18);
        canvas.strokeRect(panel, brass, 2, 18);
        int tPx = 30;
        while (tPx > 20 && fonts.bold.measure(title, tPx) > panel.w - 60) --tPx;
        fonts.bold.drawTruncated(canvas, title, panel.x + 30, panel.y + 27, tPx, panel.w - 60, brass);
        canvas.fillRect({panel.x + 30, panel.y + 76, panel.w - 60, 2}, ui::rgba(216, 173, 78, 85));
    };

    const auto& cat = TcgCatalog::shared();
    const auto& deckPanel = layout.deckPanel;
    drawPanel(deckPanel, tcgText("GRIMÓRIO ATIVO"));
    const TcgDeck* deck = profile_.decks.empty() ? nullptr :
        &profile_.decks[static_cast<size_t>(std::clamp(profile_.activeDeckIdx, 0,
                                                      static_cast<int>(profile_.decks.size()) - 1))];
    std::string invalidReason;
    const bool deckValid = deck && cat.validateDeck(*deck, profile_, invalidReason);
    const TcgCardDef* cover = nullptr;
    TcgCardRenderOptions coverOptions{};
    coverOptions.compact = true;
    coverOptions.showGlow = false;
    if (deck) {
        int bestScore = -1;
        for (const auto& variant : deck->cards) {
            const auto* card = cat.findCard(variant.cardId);
            if (!card || card->isBasicEnergy()) continue;
            const int score = static_cast<int>(card->rarity) * 100 +
                              (card->hasFullArt ? 50 : 0) + (variant.fullArt ? 30 : 0) +
                              card->cost * 10 + card->atk / 100;
            if (score <= bestScore) continue;
            bestScore = score;
            cover = card;
            coverOptions.foil = variant.foil;
            coverOptions.fullArt = variant.fullArt || card->hasFullArt;
        }
    }

    const int deckCenter = deckPanel.x + deckPanel.w / 2;
    const int coverY = deckPanel.y + 101;
    const int coverHeight = layout.deckSwapBtn.y - coverY - 117;
    const int coverWidth = coverHeight * 7 / 10;
    const ui::Rect coverBox{deckCenter - coverWidth / 2, coverY, coverWidth, coverHeight};
    const int cardFan = coverWidth * 3 / 5;
    drawTcgCardBack(canvas, fonts, {coverBox.x - cardFan, coverY + 20, coverWidth, coverHeight - 40},
                    nowSec, false, brass);
    drawTcgCardBack(canvas, fonts, {coverBox.x + cardFan, coverY + 20, coverWidth, coverHeight - 40},
                    nowSec, false, brass);
    if (cover) {
        drawTcgCard(canvas, fonts, cat, *cover, coverBox, nowSec, coverOptions);
        canvas.strokeRect(coverBox, cream, 2, 12);
    } else {
        drawTcgCardBack(canvas, fonts, coverBox, nowSec, false, brass);
    }
    const std::string deckName = deck ? deckDisplayName(deck->name) : tcgText("Chama da Aurora");
    const int nameW = std::min(deckPanel.w - 60, fonts.bold.measure(deckName, 32));
    fonts.bold.drawTruncated(canvas, deckName, deckCenter - nameW / 2,
                             layout.deckSwapBtn.y - 96, 32, nameW, cream);
    const std::string deckStatus = std::to_string(deck ? deck->cards.size() : 0) + " / 30" +
        tcgText(deckValid ? " · Pronto para Duelo" : " · Deck Incompleto");
    const int statusW = std::min(deckPanel.w - 60, fonts.semibold.measure(deckStatus, 26));
    fonts.semibold.drawTruncated(canvas, deckStatus, deckCenter - statusW / 2,
                                 layout.deckSwapBtn.y - 53, 26, statusW, deckValid ? kEmerald : kDanger);
    online::drawOnlinePlaqueButton(canvas, fonts, layout.deckSwapBtn, online::OnlineArtId::PlaqueDockSec,
                                   tcgText("‹ TROCAR DECK ›"), onlineFocusBtn_ == 7 && !modal,
                                   brass, !idle || modal, 29, nowSec);

    const auto& friendPanel = layout.friendPanel;
    drawPanel(friendPanel, tcgText("DUELO COM AMIGO"));
    // TOP: Loft Peer / Direct Challenge Card
    const auto& peer = layout.peerCard;
    const char* peerTitle = onlineIncomingInvite_.active ? tcgText("CONVITE DE DUELO RECEBIDO!") :
                                                          tcgText("NA SUA SALA DO LOFT");
    fonts.bold.drawTruncated(canvas, peerTitle, friendPanel.x + 30, friendPanel.y + 92, 22, friendPanel.w - 60, cream);
    canvas.fillRect(peer, ui::rgba(8, 17, 35, 228), 13);
    canvas.strokeRect(peer, onlineIncomingInvite_.active ? cream : ui::rgba(216, 173, 78, 105), 2, 13);
    const int peerTextX = peer.x + 22;
    const int peerTextW = peer.w - 44;
    if (onlineIncomingInvite_.active || !onlineDirectPeers_.empty()) {
        const std::string& name = onlineIncomingInvite_.active ? onlineIncomingInvite_.fromGamertag :
                                                                 onlineDirectPeers_.front().gamertag;
        fonts.bold.drawTruncated(canvas, name, peerTextX, peer.y + 20, 28, peerTextW, kTextPrimary);
        if (!onlineIncomingInvite_.active) {
            const char* relation = onlineDirectPeers_.front().relation == "loft" ?
                tcgText("Online no mesmo Loft") : tcgText("Oponente recente");
            fonts.regular.drawTruncated(canvas, relation, peerTextX, peer.y + 58, 22, peerTextW, kTextSec);
        }
        const char* action = onlineIncomingInvite_.active ? tcgText("Aceitar Desafio Agora") : tcgText("Desafiar");
        online::drawOnlinePlaqueButton(canvas, fonts, layout.peerChallengeBtn, online::OnlineArtId::PlaqueDockSec,
                                       action, onlineFocusBtn_ == 10 && !modal, brass, !idle || modal, 24, nowSec);
    } else {
        int y = peer.y + 24;
        for (const auto& line : fonts.regular.wrap(onlinePvpEnabled_ ?
                 tcgText("Nenhum outro duelista na sua sala do Loft agora. Use Sala Privada / PIN para convidar amigos.") :
                 tcgText("Conecte-se online ao PSBox Loft para desafiar amigos e entrar na fila."), 23, peerTextW, 5)) {
            fonts.regular.draw(canvas, line, peerTextX, y, 23, kTextSec);
            y += 30;
        }
    }

    // BOTTOM: Room Key + Description + SALA PRIVADA / PIN CTA
    const int pinDescY = peer.y + peer.h + 18;
    if (const auto* key = online::loadOnlineUiArt(online::OnlineArtId::IconRoomKey48)) {
        canvas.drawImage(*key, friendPanel.x + 30, pinDescY + 6);
    }
    int descY = pinDescY;
    for (const auto& line : fonts.regular.wrap(
             tcgText("Crie uma Sala Privada com código rápido de 4 dígitos ou entre com o PIN de um amigo."),
             21, friendPanel.w - 122, 3)) {
        if (descY + 22 <= layout.friendRoomBtn.y - 8) {
            fonts.regular.draw(canvas, line, friendPanel.x + 92, descY, 21, kTextPrimary);
        }
        descY += 26;
    }

    online::drawOnlinePlaqueButton(canvas, fonts, layout.friendRoomBtn, online::OnlineArtId::PlaqueDockSec,
                                   tcgText("SALA PRIVADA / PIN"), onlineFocusBtn_ == 1 && !modal,
                                   brass, !idle || modal, 27, nowSec);

    online::drawOnlinePlaqueButton(canvas, fonts, layout.queueBtn,
                                   searching ? online::OnlineArtId::PlaqueHeroCancel : online::OnlineArtId::PlaqueHeroIdle,
                                   tcgText(searching ? "CANCELAR FILA" : "ENCONTRAR PARTIDA"),
                                   onlineFocusBtn_ == 0 && !modal, searching ? kDanger : kEmerald,
                                   modal, 36, nowSec, !searching);
}

void TcgUi::renderSecondary(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const int cw = canvas.width();
    const int ch = canvas.height();

    if (dualScreen_ && screen_ == TcgScreen::OnlineLobby) {
        renderOnlineLobbySecondary(canvas, fonts, nowSec);
        return;
    }

    if (const ui::Image* bg = getWoodTableBg()) {
        canvas.drawImage(*bg, 0, 0, 255, 0);
        canvas.fillRect({0, 0, cw, ch}, ui::rgba(8, 5, 3, 72));
    } else {
        canvas.gradientV({0, 0, cw, ch}, ui::rgba(52, 34, 22), ui::rgba(28, 18, 12));
    }

    const auto& cat = TcgCatalog::shared();
    const TcgCardDef* inspDef = nullptr;
    bool inspFoil = false, inspFA = false;
    int inspAtk = -1, inspHp = -1, inspMaxHp = -1;
    const bool hasFocus = resolveZoomCard(inspDef, inspFoil, inspFA, inspAtk, inspHp, inspMaxHp) && inspDef;

    auto drawSecondaryInfoPanel = [&](ui::Rect panel, const TcgCardDef& def, int effAtk, int effHp, bool compactMode) {
        const auto& ev = elementVisual(def.element);
        const auto& rv = rarityVisual(def.rarity);
        const uint32_t kwBits = def.effectiveKeywords();
        const auto kwInfo = explainPrimaryKeyword(def);

        canvas.fillRect({panel.x + 5, panel.y + 7, panel.w, panel.h}, ui::rgba(0, 0, 0, 165), 18);
        canvas.fillRect(panel, ui::rgba(14, 20, 17, 244), 18);
        canvas.strokeRect(panel, ui::withAlpha(rv.border, 210), 2, 18);

        const int padX = 24;
        const int innerW = panel.w - padX * 2;
        int cy = panel.y + 20;

        const int titlePx = compactMode ? 30 : 34;
        const int metaPx = compactMode ? 22 : 24;
        const int bodyPx = compactMode ? 25 : 27;
        const int bodyStep = compactMode ? 32 : 35;

        fonts.bold.drawTruncated(canvas, def.name, panel.x + padX, cy, titlePx, innerW, ui::rgba(248, 252, 250));
        cy += titlePx + 10;

        const std::string meta = std::string(ev.name) + " • " +
            (def.subtype.empty() ? cardKindLabel(def.kind) : tcgText(def.subtype.c_str()));
        fonts.semibold.drawTruncated(canvas, meta, panel.x + padX, cy, metaPx, innerW, ev.color);
        cy += metaPx + 10;

        if (def.kind == TcgCardKind::Creature) {
            const int sAtk = (effAtk >= 0) ? effAtk : def.atk;
            const int sHp = (effHp >= 0) ? effHp : def.hp;
            const std::string stats = "ATK " + std::to_string(sAtk) + "  •  HP " + std::to_string(sHp) +
                                      "  •  " + tcgText("Custo") + " " + std::to_string(def.cost);
            fonts.bold.draw(canvas, stats, panel.x + padX, cy, metaPx, kGold);
            cy += metaPx + 12;
        }

        canvas.fillRect({panel.x + padX, cy, innerW, 2}, ui::rgba(167, 243, 208, 65));
        cy += 14;

        if (!def.text.empty()) {
            const int maxL = compactMode ? 5 : 7;
            for (const auto& ln : fonts.regular.wrap(def.text, bodyPx, innerW, maxL)) {
                if (cy + bodyStep > panel.y + panel.h - 46) break;
                fonts.regular.draw(canvas, ln, panel.x + padX, cy, bodyPx, ui::rgba(242, 248, 244));
                cy += bodyStep;
            }
            cy += 10;
        }

        if (kwBits != 0 && !kwInfo.title.empty() && !kwInfo.desc.empty()) {
            const int kwTitlePx = compactMode ? 24 : 26;
            const int kwBodyPx = compactMode ? 22 : 24;
            const int kwStep = compactMode ? 28 : 30;
            const auto kwLines = fonts.regular.wrap(kwInfo.desc, kwBodyPx, innerW - 28, 4);
            const int kwH = 52 + static_cast<int>(kwLines.size()) * kwStep + 10;
            if (cy + kwH <= panel.y + panel.h - 38) {
                const ui::Rect kwR{panel.x + padX, cy, innerW, kwH};
                canvas.fillRect(kwR, ui::rgba(22, 34, 27, 245), 14);
                canvas.strokeRect(kwR, ui::rgba(253, 224, 71, 215), 2, 14);
                drawTcgKeywordToken(canvas, kwR.x + 26, kwR.y + 28, 36, kwBits, false);
                fonts.bold.drawTruncated(canvas, kwInfo.title, kwR.x + 54, kwR.y + 15, kwTitlePx, kwR.w - 66, kGold);
                int ky = kwR.y + 50;
                for (const auto& l : kwLines) {
                    fonts.regular.draw(canvas, l, kwR.x + 14, ky, kwBodyPx, ui::rgba(248, 242, 224));
                    ky += kwStep;
                }
                cy += kwH + 10;
            }
        }

        if (!compactMode && !def.flavor.empty() && cy + 44 <= panel.y + panel.h - 40) {
            for (const auto& ln : fonts.regular.wrap("\"" + def.flavor + "\"", 20, innerW, 2)) {
                fonts.regular.draw(canvas, ln, panel.x + padX, cy, 20, ui::rgba(168, 190, 178, 210));
                cy += 26;
            }
        }

        if (zoomMode_ == CardZoomMode::Off &&
            screen_ != TcgScreen::Album && screen_ != TcgScreen::DeckBuilder) {
            const char* hint = tcgText("Segure uma carta para ampliar");
            const int hw = fonts.semibold.measure(hint, 19);
            fonts.semibold.draw(canvas, hint, panel.x + panel.w - padX - hw, panel.y + panel.h - 32,
                                19, ui::rgba(134, 239, 172, 210));
        }
    };

    if (zoomMode_ == CardZoomMode::FullScreenArt && hasFocus) {
        drawTcgCardArtworkShowcase(canvas, fonts, cat, *inspDef, inspFA, inspFoil,
                                   {0, 0, cw, ch}, nowSec);
        return;
    }

    // Full-screen Card Inspection mode on Secondary Screen when Hold-to-Inspect Zoom is active!
    if (zoomMode_ != CardZoomMode::Off && hasFocus) {
        canvas.fillRect({0, 0, cw, ch}, ui::rgba(4, 9, 7, 226));
        const ui::Rect inspRect{36, 54, 560, 800};
        canvas.fillRect({inspRect.x + 8, inspRect.y + 10, inspRect.w, inspRect.h}, ui::rgba(0, 0, 0, 175), 22);
        TcgCardRenderOptions opt{};
        opt.foil = inspFoil;
        opt.fullArt = inspFA;
        opt.focused = true;
        opt.overrideAtk = inspAtk;
        opt.overrideHp = inspHp;
        opt.overrideMaxHp = inspMaxHp;
        drawTcgCard(canvas, fonts, cat, *inspDef, inspRect, nowSec, opt);
        drawSecondaryInfoPanel({620, 54, cw - 656, 800}, *inspDef, inspAtk, inspHp, false);
        const ui::Rect closeBtn{cw / 2 - 140, ch - 76, 280, 52};
        canvas.fillRect(closeBtn, ui::rgba(22, 101, 52, 235), 14);
        canvas.strokeRect(closeBtn, ui::rgba(74, 222, 128, 240), 2, 14);
        const std::string cLbl = tcgText("Fechar");
        const int clw = fonts.bold.measure(cLbl, 24);
        fonts.bold.draw(canvas, cLbl, closeBtn.x + (closeBtn.w - clw) / 2,
                        fonts.bold.centeredY(closeBtn.y, closeBtn.h, 24), 24, ui::rgba(240, 253, 244));
        return;
    }

    if (screen_ == TcgScreen::DuelArena) {
        const int myIdx = duelMyPlayerIdx();
        const auto& hum = engine_.player(myIdx);
        const bool isMyTurn = (engine_.activePlayer() == myIdx && !engine_.isGameOver());

        // Top region: Focused Card Inspector + Enlarged Readable Tooltip Panel
        if (hasFocus) {
            constexpr int kInspH = 540;
            constexpr int kInspW = 386;
            const ui::Rect inspRect{36, 22, kInspW, kInspH};
            canvas.fillRect({inspRect.x + 6, inspRect.y + 8, inspRect.w, inspRect.h}, ui::rgba(0, 0, 0, 140), 16);
            TcgCardRenderOptions opt{};
            opt.foil = inspFoil;
            opt.fullArt = inspFA;
            opt.overrideAtk = inspAtk;
            opt.overrideHp = inspHp;
            opt.overrideMaxHp = inspMaxHp;
            drawTcgCard(canvas, fonts, cat, *inspDef, inspRect, nowSec, opt);
            drawSecondaryInfoPanel({inspRect.x + inspRect.w + 22, 22, cw - (inspRect.x + inspRect.w + 54), kInspH},
                                   *inspDef, inspAtk, inspHp, true);
        }

        // Bottom region: Player Hand (full cards, side-by-side, touch to select/play, hold to zoom)
        const int handCount = static_cast<int>(hum.hand.size());
        canvas.fillRect({12, ch - 356, cw - 24, 344}, ui::rgba(10, 7, 5, 115), 18);
        canvas.strokeRect({12, ch - 356, cw - 24, 344}, ui::rgba(212, 175, 55, 70), 1, 18);

        if (handCount == 0) {
            const std::string emptyTxt = tcgText("Mão vazia");
            const int ew = fonts.semibold.measure(emptyTxt, 22);
            fonts.semibold.draw(canvas, emptyTxt, (cw - ew) / 2, ch - 196, 22, ui::rgba(200, 190, 170, 180));
        } else {
            const TcgHandLayout L = computeSecondaryHandLayout(cw, ch, handCount, duelHandIdx_);
            for (int i = L.startIdx; i < L.endIdx; ++i) {
                const auto& inst = hum.hand[static_cast<size_t>(i)];
                const TcgCardDef* def = cat.findCard(inst.cardId);
                if (!def) continue;
                const bool selected = (duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ == i);
                const bool playable = isMyTurn && engine_.canPlayCardFromHand(myIdx, i);
                const int cx = L.startX + (i - L.startIdx) * (L.cardW + L.gap);
                const int cy = L.baseY - (selected ? 22 : 0);
                const ui::Rect r{cx, cy, L.cardW, L.cardH};

                if (selected) {
                    canvas.fillRect({r.x - 5, r.y - 5, r.w + 10, r.h + 10}, ui::rgba(251, 191, 36, 230), 14);
                } else if (playable) {
                    canvas.fillRect({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, ui::rgba(52, 211, 153, 185), 12);
                }
                TcgCardRenderOptions opt{};
                opt.foil = inst.foil;
                opt.fullArt = inst.fullArt;
                drawTcgCard(canvas, fonts, cat, *def, r, nowSec, opt);
                if (selected && playable && def->kind == TcgCardKind::Creature && TcgEngine::isOnEnterEffect(def->effectId)) {
                    const bool etbReady = engine_.canActivateEtbOnSummon(myIdx, i);
                    const bool isRelink = (def->effectId == TcgEffectId::OnEnterAttachFreeEnergy);
                    drawOnEnterPreviewPill(canvas, fonts, r, 0, cw,
                                           etbReady, isRelink, /*largeSecondary=*/true, nowSec);
                }
                if (isMyTurn && !playable && !selected) {
                    canvas.fillRect(r, ui::rgba(0, 0, 0, 95), 10);
                }
            }
        }
    } else {
        // Non-duel TCG screens (DeckBuilder, Album, BoosterShop, Home): huge inspector + readable tooltip panel
        if (hasFocus) {
            constexpr int kInspH = 780;
            constexpr int kInspW = 546;
            const ui::Rect inspRect{38, (ch - kInspH) / 2, kInspW, kInspH};
            canvas.fillRect({inspRect.x + 8, inspRect.y + 10, inspRect.w, inspRect.h}, ui::rgba(0, 0, 0, 155), 20);
            TcgCardRenderOptions opt{};
            opt.foil = inspFoil;
            opt.fullArt = inspFA;
            opt.overrideAtk = inspAtk;
            opt.overrideHp = inspHp;
            opt.overrideMaxHp = inspMaxHp;
            drawTcgCard(canvas, fonts, cat, *inspDef, inspRect, nowSec, opt);
            drawSecondaryInfoPanel({inspRect.x + inspRect.w + 24, inspRect.y, cw - (inspRect.x + inspRect.w + 60), kInspH},
                                   *inspDef, inspAtk, inspHp, false);
        } else {
            const ui::Rect pill{cw / 2 - 360, ch / 2 - 52, 720, 104};
            canvas.fillRect(pill, ui::rgba(14, 10, 8, 175), 20);
            canvas.strokeRect(pill, ui::rgba(212, 175, 55, 110), 2, 20);
            const std::string title = "PSBox TCG";
            const int tw = fonts.bold.measure(title, 30);
            fonts.bold.draw(canvas, title, (cw - tw) / 2, pill.y + 18, 30, ui::rgba(251, 191, 36));
            const std::string hint = tcgText("Passe o cursor sobre uma carta para inspecionar");
            const int hw = fonts.regular.measure(hint, 21);
            fonts.regular.draw(canvas, hint, (cw - hw) / 2, pill.y + 60, 21, ui::rgba(220, 212, 198));
        }
    }
}

bool TcgUi::tryInspectSecondaryCardAtPoint(int x, int y) {
    if (dualScreen_ && (screen_ == TcgScreen::Album || screen_ == TcgScreen::DeckBuilder)) return false;

    const auto& cat = TcgCatalog::shared();
    auto openExplicit = [&](const TcgCardVariantKey& vk, int atk = -1, int hp = -1, int maxHp = -1) -> bool {
        if (!cat.findCard(vk.cardId)) return false;
        hasExplicitZoomCard_ = true;
        explicitZoomCard_ = vk;
        explicitZoomAtk_ = atk;
        explicitZoomHp_ = hp;
        explicitZoomMaxHp_ = maxHp;
        zoomMode_ = CardZoomMode::Card80;
        zoomVariantIdx_ = 0;
        return true;
    };

    if (screen_ == TcgScreen::DuelArena) {
        const int myIdx = duelMyPlayerIdx();
        const auto& hum = engine_.player(myIdx);
        const int handCount = static_cast<int>(hum.hand.size());
        if (handCount > 0) {
            const TcgHandLayout L = computeSecondaryHandLayout(1280, 960, handCount, duelHandIdx_);
            for (int i = L.startIdx; i < L.endIdx; ++i) {
                const bool selected = (duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ == i);
                const int cx = L.startX + (i - L.startIdx) * (L.cardW + L.gap);
                const int cy = L.baseY - (selected ? 22 : 0);
                if (x >= cx && x < cx + L.cardW && y >= cy && y < cy + L.cardH) {
                    const auto& inst = hum.hand[static_cast<size_t>(i)];
                    return openExplicit({inst.cardId, inst.foil, inst.fullArt});
                }
            }
        }
        // Holding on the top inspector card in DuelArena also opens full-screen inspection
        if (x >= 36 && x < 36 + 386 && y >= 22 && y < 22 + 540) {
            const TcgCardDef* def = nullptr;
            bool foil = false, fa = false;
            int atk = -1, hp = -1, maxHp = -1;
            if (resolveZoomCard(def, foil, fa, atk, hp, maxHp) && def) {
                return openExplicit({def->id, foil, fa}, atk, hp, maxHp);
            }
        }
        return false;
    }

    // Non-duel screens: holding on the secondary inspector card opens full-screen inspection
    if (x >= 38 && x < 38 + 546 && y >= 90 && y < 90 + 780) {
        const TcgCardDef* def = nullptr;
        bool foil = false, fa = false;
        int atk = -1, hp = -1, maxHp = -1;
        if (resolveZoomCard(def, foil, fa, atk, hp, maxHp) && def) {
            return openExplicit({def->id, foil, fa}, atk, hp, maxHp);
        }
    }
    return false;
}

bool TcgUi::handleSecondaryTouchEvent(int action, int x, int y) {
    // action: 0 = Down, 1 = Move, 2 = Up/Cancel
    if (zoomMode_ != CardZoomMode::Off) {
        if (action == 0) {
            secTouchDown_ = true;
            return true;
        }
        if (action == 2) {
            secTouchDown_ = false;
            if (secTouchHoldTriggered_) {
                // Lifting the finger right after triggering long-press keeps zoom open for reading
                secTouchHoldTriggered_ = false;
                return true;
            }
            zoomMode_ = CardZoomMode::Off;
            hasExplicitZoomCard_ = false;
            secDirtyPending_ = true;
            return true;
        }
        return true;
    }

    if (action == 0) {
        secTouchDown_ = true;
        secTouchHoldTriggered_ = false;
        secTouchHoldSec_ = 0.0f;
        secTouchStartX_ = x;
        secTouchStartY_ = y;
        return false;
    }
    if (action == 1) {
        if (secTouchDown_ && (std::abs(x - secTouchStartX_) > 24 || std::abs(y - secTouchStartY_) > 24)) {
            secTouchDown_ = false;
            secTouchHoldSec_ = 0.0f;
        }
        return false;
    }
    // Up / Cancel
    const bool wasHold = secTouchHoldTriggered_;
    secTouchDown_ = false;
    secTouchHoldTriggered_ = false;
    secTouchHoldSec_ = 0.0f;
    if (wasHold) return true;
    return handleSecondaryTouch(x, y, true);
}

bool TcgUi::handleSecondaryTouch(int x, int y, bool down) {
    if (!down) return false;
    if (dualScreen_ && screen_ == TcgScreen::OnlineLobby) {
        if (onlinePinModalOpen_ || onlineState_ == OnlineLobbyState::WaitingRoom ||
            onlineState_ == OnlineLobbyState::ReadyCheck) return false;
        const OnlineLobbySecondaryLayout layout{1280, 960};
        if (ptIn(x, y, layout.modes)) return true;
        if (ptIn(x, y, layout.deckSwapBtn)) {
            if (onlineState_ != OnlineLobbyState::Idle) return true;
            onlineFocusBtn_ = 7;
            cycleOnlineActiveDeck(x < layout.deckSwapBtn.x + layout.deckSwapBtn.w / 2 ? -1 : 1);
            return true;
        }
        if (ptIn(x, y, layout.queueBtn)) onlineFocusBtn_ = 0;
        else if (onlineState_ == OnlineLobbyState::Idle && ptIn(x, y, layout.friendRoomBtn)) onlineFocusBtn_ = 1;
        else if (onlineState_ == OnlineLobbyState::Idle && ptIn(x, y, layout.peerChallengeBtn) &&
                 (onlineIncomingInvite_.active || !onlineDirectPeers_.empty())) onlineFocusBtn_ = 10;
        else return false;
        ui::NavInput nav{};
        nav.accept = true;
        handleInput(nav);
        return true;
    }
    if (screen_ != TcgScreen::DuelArena) return false;
    const int myIdx = duelMyPlayerIdx();
    const auto& hum = engine_.player(myIdx);
    const int handCount = static_cast<int>(hum.hand.size());
    if (handCount <= 0) return false;

    const TcgHandLayout L = computeSecondaryHandLayout(1280, 960, handCount, duelHandIdx_);
    for (int i = L.startIdx; i < L.endIdx; ++i) {
        const bool selected = (duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ == i);
        const int cx = L.startX + (i - L.startIdx) * (L.cardW + L.gap);
        const int cy = L.baseY - (selected ? 22 : 0);
        if (x >= cx && x < cx + L.cardW && y >= cy && y < cy + L.cardH) {
            if (selected) {
                ui::NavInput nav{};
                nav.accept = true;
                handleInput(nav);
            } else {
                duelMode_ = DuelInputMode::BrowseHand;
                duelHandIdx_ = i;
            }
            return true;
        }
    }
    return false;
}

void TcgUi::releaseCaches() {
    {
        auto& cache = tcgPngCache();
        std::lock_guard<std::mutex> lock(cache.mu);
        cache.entries.clear();
        cache.order.clear();
    }
    auto& wood = tcgWoodTableCache();
    wood.img = ui::Image{};
    wood.loaded = false;
    {
        auto& pc = playmatCache();
        std::lock_guard<std::mutex> lock(pc.mutex);
        pc.mat.reset();
        pc.fields = {};
    }
    {
        auto& bc = boosterArtCache();
        std::lock_guard<std::mutex> lock(bc.mutex);
        bc.raw.clear();
        bc.sized.clear();
    }
    {
        auto& gr = grimoireSceneArtCache();
        gr.strategistTable = ui::Image{};
        gr.openGrimoire = ui::Image{};
        gr.cardBackSmall = ui::Image{};
        gr.cardBackInsp = ui::Image{};
        gr.loaded = false;
    }
    {
        auto& ai = aiDuelArtCache();
        ai.bg = ui::Image{};
        ai.tierPanel = ui::Image{};
        for (auto& cr : ai.crests) cr = ui::Image{};
        ai.loaded = false;
    }
    {
        auto& misc = tcgMiscArtCache();
        misc.tavernLoaded = false;
        misc.tavernTable = ui::Image{};
        misc.tavernEdge = ui::Image{};
        misc.lobbyBgResized = ui::Image{};
        misc.scaledBanner = ui::Image{};
        misc.casualCrest = ui::Image{};
    }
    clearTcgArtCache();
}

} // namespace xc::loft::tcg
