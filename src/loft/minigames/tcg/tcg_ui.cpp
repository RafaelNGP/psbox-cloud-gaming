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
#include <cstdlib>
#include <ctime>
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
constexpr std::array<int, 3> kSupportSteps{100, 1000, 10000};
constexpr ui::Rect kSupportMinus{640, 510, 100, 56};
constexpr ui::Rect kSupportPlus{1180, 510, 100, 56};
constexpr ui::Rect kSupportStep{840, 585, 240, 46};
constexpr ui::Rect kSupportConfirm{970, 660, 310, 56};
constexpr ui::Rect kSupportCancel{640, 660, 310, 56};
constexpr ui::Rect kSupportQrPanel{300, 170, 1320, 740};
constexpr ui::Rect kSupportQrClose{380, 768, 310, 58};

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
        return {r.x + 22, r.y + r.h - 50, 412, 38};
    }
};

struct AiTierSelectLayout {
    ui::Rect infoBanner{40, 98, 1344, 48};
    ui::Rect practiceBtn{1400, 98, 480, 48};
    ui::Rect backBtn{40, 1004, 224, 54};

    ui::Rect tierCardRect(int tierIdx) const {
        return {40 + tierIdx * 466, 166, 442, 816};
    }
    ui::Rect tierStartBtn(int tierIdx) const {
        const ui::Rect r = tierCardRect(tierIdx);
        return {r.x + 22, r.y + r.h - 74, r.w - 44, 54};
    }
};

struct OpponentSelectLayout {
    static constexpr int kCols = 3;
    static constexpr int kVisRows = 2;
    static constexpr int kCardW = 396;
    static constexpr int kCardH = 400;
    static constexpr int kGapX = 20;
    static constexpr int kGapY = 24;

    ui::Rect gridArea{40, 162, 1228, 824};
    ui::Rect scrollTrack{1278, 162, 10, 824};
    ui::Rect inspector{1306, 162, 574, 824};
    ui::Rect inspCard{1330, 186, 208, 294};
    ui::Rect zoomTag{1760, 178, 98, 26};
    ui::Rect startBtn{1330, 840, 526, 58};
    ui::Rect randomBtn{1330, 910, 526, 52};
    ui::Rect backBtn{40, 1004, 224, 54};

    ui::Rect tierTab(int idx) const {
        return {40 + idx * 249, 98, 238, 48};
    }
    ui::Rect cardRect(int visCol, int visRow) const {
        return {gridArea.x + visCol * (kCardW + kGapX),
                gridArea.y + visRow * (kCardH + kGapY),
                kCardW, kCardH};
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
        "lobby/booster_counter.jpg", "arena/result-victory.jpg", "arena/result-defeat.jpg", "arena/energy-frame.jpg", "arena/trap-frame-2.jpg", "arena/trap-frame-3.jpg", "arena/result-frame.png", "lobby/support.jpg", "lobby/collection-s01.png", "lobby/support_bg.jpg"};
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
    ui::Rect packIdle{806, 384, 308, 440};
    ui::Rect buyBtn{1128, 989, 764, 68};
    ui::Rect backBtn{29, 996, 176, 58};
    ui::Rect weeklyPanel{220, 656, 548, 404};
    static constexpr int kWeeklyCardW = 156;
    static constexpr int kWeeklyCardH = 222;
    static constexpr int kWeeklyGap = 18;
    static constexpr int kWeeklyStartX = 220 + (548 - (3 * 156 + 2 * 18)) / 2; // 242
    ui::Rect weeklyCard(int slot) const {
        return {kWeeklyStartX + slot * (kWeeklyCardW + kWeeklyGap), 746, kWeeklyCardW, kWeeklyCardH};
    }
    ui::Rect weeklyBuyBtn(int slot) const {
        return {kWeeklyStartX + slot * (kWeeklyCardW + kWeeklyGap), 974, kWeeklyCardW, 38};
    }
    ui::Rect weeklyZoomTag(int slot) const {
        const auto cr = weeklyCard(slot);
        return {cr.x + cr.w - 62, cr.y + cr.h - 24, 56, 20};
    }
    ui::Rect revealAllBtn{kW / 2 - 170, 790, 340, 62};
    ui::Rect buyAgainBtn{kW / 2 - 310, 790, 340, 62};
    ui::Rect backMenuBtn{kW / 2 + 54, 790, 256, 62};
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
    ui::Rect backBtn{38, 22, 172, 46};
    ui::Rect casualTab{710, 20, 240, 50};
    ui::Rect rankedTab{962, 20, 240, 50};
    ui::Rect presencePill{1352, 22, 306, 46};
    ui::Rect goldPill{1670, 22, 212, 46};

    ui::Rect deckPanel{64, 196, 412, 540};
    ui::Rect deckArtHit{158, 286, 224, 232};
    ui::Rect deckSwapBtn{104, 624, 332, 52};

    ui::Rect centerBanner{730, 142, 460, 616};

    ui::Rect friendPanel{1444, 196, 412, 540};
    ui::Rect friendRoomBtn{1484, 392, 332, 52};
    ui::Rect peerChallengeBtn{1696, 566, 112, 36};

    ui::Rect queueBtn{700, 916, 520, 86};
};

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
    supportOnly_ = false;
    exitRequested_ = false;
    duelPaused_ = false;
    zoomMode_ = CardZoomMode::Off;
    zoomVariantIdx_ = 0;
    menuFocusIdx_ = 0;
    duelExpansion_ = {1, 0, 0};
    menuCarouselFocused_ = false;
    supportRequested_ = false;
    supportCheckoutUrl_.clear();
    supportAmountOpen_ = false;
    supportHoverBtn_ = -1;
    lobbyCarouselIdx_ = 0;
    carouselSlideRemaining_ = 0.0f;
    lobbyCarouselTimer_ = 0.0f;
    unavailableModalKind_ = 0;
    isPracticeMatch_ = false;
    practiceReturnScreen_ = TcgScreen::MainMenu;
    aiTierHoverAction_ = -1;
    cancelOnlineLobbyWait(false);
    localSeat_ = 0;
    onlineMatchId_.clear();
    onlineAppliedSeq_ = 0;
    onlinePendingOutbox_.clear();
    onlineSettleSent_ = false;
    onlineSettleDone_ = false;
    if (!p2pRoomCode_.empty()) {
        setOnlineRoomCodeInput(p2pRoomCode_);
    }
    screen_ = TcgScreen::MainMenu;

    const auto& cat = TcgCatalog::shared();
    previewAllMode_ = enableCollectionPreview(cat, profile_);
    if (previewAllMode_) {
        showNotice(tcgText("Modo Revisão Ativo (100/100 liberadas só em memória — save intacto)!"), 4.5f);
    } else if (cat.ensureStarterDeckGranted(profile_)) {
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
    supportAmountOpen_ = true;
    supportAmountMinor_ = 100;
    supportStepIndex_ = 0;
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
    } else if (cat.ensureStarterDeckGranted(profile_)) {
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
    TcgCatalog::shared().ensureStarterDeckGranted(profile_);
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
    isPracticeMatch_ = false;
    recordingDuel_ = false;
    duelGoldAwarded_ = 0;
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
    trapChoiceBtn_ = 0;
    trapSelectedEligibleIdx_ = 0;
    duelHoverKind_ = DuelHoverKind::None;
    duelHoverSlot_ = -1;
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
    isPracticeMatch_ = false;
    recordingDuel_ = false;
    duelGoldAwarded_ = 0;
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
    trapChoiceBtn_ = 0;
    trapSelectedEligibleIdx_ = 0;
    duelHoverKind_ = DuelHoverKind::None;
    duelHoverSlot_ = -1;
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
    if (!engine_.isPvpDuel() || !engine_.isGameOver() || onlineSettleSent_ ||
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
        onlineSettleDone_ = true;
        if (!reply.isNull() && !reply.has("error")) {
            const int reward = static_cast<int>(reply["rewardGold"].asInt(0));
            duelGoldAwarded_ = reward;
            if (reward > 0) {
                showNotice(tcgText("Vitória Online no PSBox TCG! +") + std::to_string(reward) + tcgText(" Gold!"), 4.2f);
            }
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
                sendOnlineSettleIfNeeded();
                if (onlinePostMatchPollSec_ > 30.0f) return;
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
    deckAvailableOnly_ = false;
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
    if (engine_.isPvpDuel()) {
        if (move == DuelMove::AiStep) return false;
        TcgNetAction act{};
        act.actor = localSeat_;
        act.a = first;
        act.b = second;
        act.c = -1;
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
        }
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
    isPracticeMatch_ = practiceMatch;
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
    trapChoiceBtn_ = 0;
    trapSelectedEligibleIdx_ = 0;
    duelHoverKind_ = DuelHoverKind::None;
    duelHoverSlot_ = -1;
    duelPaused_ = false;
    duelPauseIdx_ = 0;
    duelResultIdx_ = 0;
    duelResultRecorded_ = false;
    aiThinkTimer_ = 0.55f;

    resetDuelVisualState();
    consumeEngineVisualEvents(true);
    return true;
}

bool TcgUi::startDuelAgainstOpponent(int opponentIdx, uint32_t seed) {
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
    cat.ensureStarterDeckGranted(profile_);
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

void TcgUi::advanceHumanPhase() {
    const int myIdx = duelMyPlayerIdx();
    if (engine_.activePlayer() != myIdx || engine_.hasPendingTrapPrompt()) return;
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
    const int myIdx = duelMyPlayerIdx();
    const std::string turnTxt = (engine_.activePlayer() == myIdx)
                                    ? (tcgText("SEU TURNO • TURNO ") + std::to_string(engine_.turnNumber()))
                                    : (tcgText("TURNO DO OPONENTE • TURNO ") + std::to_string(engine_.turnNumber()));
    const ui::Color acc = (phase == DuelPhase::Combat)
                              ? kGold
                              : ((engine_.activePlayer() == myIdx) ? kEmerald : kDanger);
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

    const int myIdx = duelMyPlayerIdx();
    int drawStagger[2] = {0, 0};
    for (const auto& ev : events) {
        switch (ev.kind) {
            case TcgVisualEventKind::TurnStarted: {
                duelPhase_ = DuelPhase::Draw;
                duelDrawPhaseTimer_ = 0.65f;
                const bool isHuman = (ev.playerIdx == myIdx);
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
    if (kExpandedArena && engine_.stage() == TurnStage::Main && duelMode_ == DuelInputMode::BrowseHand && engine_.activePlayer() == myIdx &&
        !engine_.isGameOver() && !engine_.hasPendingTrapPrompt() &&
        std::any_of(events.begin(), events.end(), [myIdx](const auto& event) {
            using K = TcgVisualEventKind;
            return event.playerIdx == myIdx && (event.kind == K::PlayToBoard || event.kind == K::AttachEnergy ||
                   event.kind == K::AddFreeEnergy || event.kind == K::SpellCast);
        })) {
        for (int i = 0; i < static_cast<int>(engine_.player(myIdx).hand.size()); ++i)
            if (engine_.canPlayCardFromHand(myIdx, i)) return;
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
    revealedCards_.assign(lastPack_.size(), false);
    boosterPhase_ = BoosterPhase::PackShake;
    zoomMode_ = CardZoomMode::Off;
    boosterAnimSec_ = 0.0f;
    boosterFocusBtn_ = 0;
    boosterRevealFocusIdx_ = 0;
    return true;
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
    if (r && onlineState_ != OnlineLobbyState::Idle) {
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
            openAiTierSelectScreen();
            break;
        case 1:
            unavailableModalKind_ = 1;
            showNotice(tcgText("Duelo Local (2 jogadores) indisponível nesta versão."), 3.2f);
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

    pollOnlineLobbyOrDuel(dtSeconds);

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
        if (kExpandedArena && engine_.activePlayer() == myIdx && engine_.stage() == TurnStage::Combat &&
            !engine_.hasPendingTrapPrompt() && !hasActiveDuelAnimations() && !engine_.hasReadyAttacker(myIdx)) {
            advanceHumanPhase();
        }
        // Never step AI during PvP or while a Human Trap prompt or Card Zoom inspection is active!
        if (!engine_.isPvpDuel() && engine_.activePlayer() == 1 && !engine_.hasPendingTrapPrompt() && zoomMode_ == CardZoomMode::Off) {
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
        if (deckElementFilter_ >= 0 && static_cast<int>(def->element) != deckElementFilter_) continue;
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

std::vector<TcgUi::AlbumCatalogEntry> TcgUi::buildAlbumCatalogEntries() const {
    const auto& cat = TcgCatalog::shared();
    std::vector<AlbumCatalogEntry> out;
    auto pushIfMatches = [&](AlbumCatalogEntry row, TcgElement elem) {
        if (albumElementFilter_ >= 0 && static_cast<int>(elem) != albumElementFilter_) return;
        const int total = row.totalOwned();
        if (albumCatalogFilter_ == AlbumCatalogFilter::Missing && total > 0) return;
        if (albumCatalogFilter_ == AlbumCatalogFilter::Owned && total == 0) return;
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
        pushIfMatches(std::move(row), def.element);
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
        pushIfMatches(std::move(row), def.element);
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
        pushIfMatches(std::move(row), def.element);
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

    if (def->kind == TcgCardKind::Energy) {
        pendingHandCardIdx_ = handIdx;
        duelMode_ = DuelInputMode::EnergyChoice;
        energyChoiceIdx_ = engine_.hasAnyFriendlyCreature(myIdx) ? 0 : 1;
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
    if (supportQrOpen()) {
        if (nav.back || nav.esc || nav.accept) {
            supportCheckoutUrl_.clear();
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

            // Main Stage (Concept A Refined: [L1/R1] Casual/Ranked, [0] Hero Find Match, [1] Friend Room Dock, [4] Back)
            if (nav.l1 || nav.r1) {
                if (onlineState_ != OnlineLobbyState::SearchingQueue) {
                    onlineRankedTab_ = !onlineRankedTab_;
                }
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
                    // Keep Background Queue alive while browsing Album / Deck Builder / MainMenu!
                    screen_ = TcgScreen::MainMenu;
                    showNotice(tcgText("Busca Casual continua em segundo plano! Navegue livremente no TCG."), 3.4f);
                } else {
                    screen_ = TcgScreen::MainMenu;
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
                openAlbumScreen();
                break;
            }
            if (nav.triangle) {
                openAlbumForDeckPicker();
                break;
            }
            if (nav.l2 || nav.r2) {
                deckElementFilter_ = (deckElementFilter_ + 1 + (nav.r2 ? 1 : kElementCount))
                                     % (kElementCount + 1) - 1;
                deckFocusIdx_ = 0;
                deckScrollRow_ = 0;
            } else if (nav.l3) {
                deckAvailableOnly_ = !deckAvailableOnly_;
                deckFocusIdx_ = 0;
                deckScrollRow_ = 0;
            } else if (nav.options && !profile_.decks.empty()) {
                const int n = static_cast<int>(profile_.decks.size());
                profile_.activeDeckIdx = (profile_.activeDeckIdx + 1) % n;
                deckFocusIdx_ = 0;
                deckScrollRow_ = 0;
                markProfileDirty();
            } else if (nav.square && !profile_.decks.empty()) {
                const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
                auto& deck = profile_.decks[static_cast<size_t>(dIdx)];
                if (static_cast<int>(deck.cards.size()) < cat.balance().maxDeckSize) {
                    cat.autoCompleteDeck(deck, profile_);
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

                const auto sel = entries[static_cast<size_t>(deckFocusIdx_)];
                const TcgCardVariantKey vk{sel.cardId, sel.foil, sel.fullArt};
                const int dIdx = profile_.decks.empty() ? 0 : std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);

                if (nav.r1 && !profile_.decks.empty()) {
                    std::string why;
                    if (cat.canAddToDeck(profile_.decks[static_cast<size_t>(dIdx)], profile_, vk, &why)) {
                        profile_.decks[static_cast<size_t>(dIdx)].cards.push_back(vk);
                        markProfileDirty();
                        const TcgCardDef* def = cat.findCard(sel.cardId);
                        showNotice(tcgText("Adicionada +1 cópia: ") + (def ? def->name : sel.cardId), 1.8f);
                    } else if (!why.empty()) {
                        showNotice(why, 2.4f);
                    }
                } else if (nav.l1 && !profile_.decks.empty()) {
                    auto& dcards = profile_.decks[static_cast<size_t>(dIdx)].cards;
                    auto it = std::find(dcards.begin(), dcards.end(), vk);
                    if (it != dcards.end()) {
                        dcards.erase(it);
                        markProfileDirty();
                        auto refreshed = buildDeckOwnedEntries();
                        clampDeckSelection(refreshed);
                        showNotice(tcgText("Removida 1 cópia do deck."), 1.6f);
                    }
                } else if (nav.accept) {
                    tryCycleOrOpenZoom();
                }
            }
            break;
        }

        case TcgScreen::Album: {
            if (nav.r3) {
                openDeckBuilderScreen();
                break;
            }
            if (nav.l3) {
                const int f = (static_cast<int>(albumCatalogFilter_) + 1) % 3;
                albumCatalogFilter_ = static_cast<AlbumCatalogFilter>(f);
                albumFocusIdx_ = 0;
                albumScrollRow_ = 0;
            } else if (nav.l2 || nav.r2) {
                albumElementFilter_ = (albumElementFilter_ + 1 + (nav.r2 ? 1 : kElementCount))
                                      % (kElementCount + 1) - 1;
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

                if (nav.r1 && !profile_.decks.empty()) {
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
                } else if (nav.l1 && !profile_.decks.empty()) {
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
                    tryCycleOrOpenZoom();
                } else if (!albumDeckPickerMode_ && nav.triangle && sel.totalOwned() > 0) {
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
                } else if (nav.triangle && engine_.isPvpDuel()) {
                    requestOnlineRematch();
                } else if (nav.accept) {
                    if (duelResultIdx_ == 0) {
                        if (engine_.isPvpDuel()) requestOnlineRematch();
                        else if (isPracticeMatch_) startDuelAgainstOpponent(selectedOpponentIdx_);
                        else startDuelNow(selectedAiTier_);
                    } else {
                        if (engine_.isPvpDuel()) openOnlineLobbyScreen();
                        else screen_ = TcgScreen::MainMenu;
                    }
                } else if (nav.back || nav.esc) {
                    if (engine_.isPvpDuel()) openOnlineLobbyScreen();
                    else screen_ = TcgScreen::MainMenu;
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
                        if (engine_.isPvpDuel() && !engine_.isGameOver()) {
                            performDuelMove(DuelMove::Concede);
                            checkAndAwardDuelResult();
                        }
                        screen_ = TcgScreen::MainMenu;
                    }
                }
                break;
            }

            if (kExpandedArena && nav.square) { showDuelHistory_ = !showDuelHistory_; break; }
            if (engine_.isPvpDuel() && nav.l2) { toggleOnlineMuteTraps(); break; }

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
                        if (!engine_.hasAnyFriendlyCreature(myIdx)) {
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
                const bool directOk = engine_.canAttackDirect(myIdx, duelBoardSlot_);
                if (nav.options) {
                    duelPaused_ = true;
                    duelPauseIdx_ = 0;
                } else if (nav.up && directOk) {
                    duelTargetSlot_ = -1;
                } else if (nav.down && duelTargetSlot_ < 0 && engine_.hasAnyEnemyCreature(myIdx)) {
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
                        if (kExpandedArena && engine_.stage() == TurnStage::Main) advanceHumanPhase();
                        duelMode_ = DuelInputMode::SelectAttackTarget;
                        if (engine_.canAttackDirect(myIdx, duelBoardSlot_) && !engine_.hasAnyEnemyCreature(myIdx)) {
                            duelTargetSlot_ = -1;
                        } else {
                            duelTargetSlot_ = -1;
                            for (int s = 0; s < 4; ++s) {
                                if (opp.creatures[static_cast<size_t>(s)].has_value()) { duelTargetSlot_ = s; break; }
                            }
                            if (duelTargetSlot_ < 0 && engine_.canAttackDirect(myIdx, duelBoardSlot_)) {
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
    if (supportQrOpen()) {
        if (clicked && (ptIn(x, y, kSupportQrClose) || !ptIn(x, y, kSupportQrPanel))) {
            supportCheckoutUrl_.clear();
            if (supportOnly_) exitRequested_ = true;
        }
        return true;
    }
    if (supportOnly_ && !supportAmountOpen_) {
        if (clicked) exitRequested_ = true;
        return true;
    }
    if (zoomMode_ != CardZoomMode::Off) {
        return handleZoomPointer(x, y, clicked, wheelDelta);
    }
    if (onlineState_ == OnlineLobbyState::ReadyCheck && screen_ != TcgScreen::DuelArena) {
        const auto act = onlineReadyOverlay_.handlePointer(x, y, clicked, kW, kH);
        if (act == online::ReadyCheckAction::Accepted) respondOnlineReadyCheck(true);
        else if (act == online::ReadyCheckAction::Declined) respondOnlineReadyCheck(false);
        return true;
    }

    if (screen_ == TcgScreen::OpponentSelect && wheelDelta != 0) {
        auto opps = buildFilteredOpponentIndices();
        const int totalRows = (static_cast<int>(opps.size()) + OpponentSelectLayout::kCols - 1) / OpponentSelectLayout::kCols;
        const int maxScroll = std::max(0, totalRows - OpponentSelectLayout::kVisRows);
        opponentScrollRow_ = std::clamp(opponentScrollRow_ - wheelDelta, 0, maxScroll);
        return true;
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

    // Hover inspection inside Duel Arena (allows peeking at enemy creatures, Field cards, Graveyards, Traps & floating hand!)
    if (!clicked) {
        if (screen_ == TcgScreen::OnlineLobby) {
            OnlineLobbyLayout OLL;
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
            } else {
                if (ptIn(x, y, OLL.queueBtn)) onlineHoverBtn_ = 0;
                else if (ptIn(x, y, OLL.friendRoomBtn)) onlineHoverBtn_ = 1;
                else if (ptIn(x, y, OLL.backBtn)) onlineHoverBtn_ = 4;
                else if (ptIn(x, y, OLL.deckSwapBtn) || ptIn(x, y, OLL.deckArtHit)) onlineHoverBtn_ = 7;
                else if (ptIn(x, y, OLL.casualTab)) onlineHoverBtn_ = 8;
                else if (ptIn(x, y, OLL.rankedTab)) onlineHoverBtn_ = 9;
            }
            return prevHov != onlineHoverBtn_;
        }
        if (screen_ == TcgScreen::BoosterShop && boosterPhase_ == BoosterPhase::Idle) {
            BoosterLayout BL;
            const int prevBtn = boosterFocusBtn_;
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
            return prevBtn != boosterFocusBtn_;
        }
        if (screen_ == TcgScreen::AiTierSelect) {
            AiTierSelectLayout AL;
            const int prevHover = aiTierHoverAction_;
            aiTierHoverAction_ = -1;
            for (int t = 0; t < kAiTierCount; ++t) {
                if (ptIn(x, y, AL.tierCardRect(t))) {
                    aiTierHoverAction_ = t;
                    break;
                }
            }
            if (aiTierHoverAction_ < 0) {
                if (ptIn(x, y, AL.practiceBtn)) aiTierHoverAction_ = 4;
                else if (ptIn(x, y, AL.backBtn)) aiTierHoverAction_ = 5;
            }
            return prevHover != aiTierHoverAction_;
        }
        if (screen_ == TcgScreen::OpponentSelect) {
            OpponentSelectLayout OL;
            const int prevHover = opponentHoverAction_;
            opponentHoverAction_ = -1;
            if (ptIn(x, y, OL.startBtn)) opponentHoverAction_ = 0;
            else if (ptIn(x, y, OL.randomBtn)) opponentHoverAction_ = 1;
            else if (ptIn(x, y, OL.backBtn)) opponentHoverAction_ = 2;
            return prevHover != opponentHoverAction_;
        }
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
            const int myIdx = duelMyPlayerIdx();
            const int oppIdx = 1 - myIdx;
            const auto& hum = engine_.player(myIdx);
            const auto& opp = engine_.player(oppIdx);
            duelHoverKind_ = DuelHoverKind::None;
            duelHoverSlot_ = -1;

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
            LobbyLayout LL{duelExpansion_};
            if (supportAmountOpen_) {
                const ui::Rect panel{580, 338, 760, 428};
                if (!ptIn(x, y, panel)) {
                    supportAmountOpen_ = false;
                    supportHoverBtn_ = -1;
                    if (supportOnly_) exitRequested_ = true;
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
            if (menuFocusIdx_ == 0 && ptIn(x, y, LL.aiTierPill())) {
                const bool goPrev = x < (LL.aiTierPill().x + LL.aiTierPill().w / 2);
                const int step = goPrev ? (kAiTierCount - 1) : 1;
                selectedAiTier_ = static_cast<TcgAiTier>((static_cast<int>(selectedAiTier_) + step) % kAiTierCount);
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

        case TcgScreen::AiTierSelect: {
            AiTierSelectLayout AL;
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

        case TcgScreen::OnlineLobby: {
            OnlineLobbyLayout OLL;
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
            if (ptIn(x, y, OLL.casualTab)) {
                if (onlineState_ != OnlineLobbyState::SearchingQueue) onlineRankedTab_ = false;
                return true;
            }
            if (ptIn(x, y, OLL.rankedTab)) {
                if (onlineState_ != OnlineLobbyState::SearchingQueue) onlineRankedTab_ = true;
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
            if (ptIn(x, y, OLL.peerChallengeBtn) && onlineState_ == OnlineLobbyState::Idle) {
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
            OpponentSelectLayout OL;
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
            BoosterLayout BL;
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
            if (ptIn(x, y, {727, 92, 189, 38})) {
                ui::NavInput n{};
                n.l3 = true;
                handleInput(n);
                return true;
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
            if (ptIn(x, y, addBtn)) { ui::NavInput n{}; n.r1 = true; handleInput(n); return true; }
            if (ptIn(x, y, remBtn)) { ui::NavInput n{}; n.l1 = true; handleInput(n); return true; }
            if (ptIn(x, y, albumAddBtn)) { openAlbumForDeckPicker(); return true; }
            if (ptIn(x, y, autoBtn)) {
                ui::NavInput n{};
                n.square = true;
                handleInput(n);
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
                            ui::NavInput n{}; n.r1 = true; handleInput(n);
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
                    ui::NavInput n{}; n.r1 = true; handleInput(n);
                    return true;
                }
                if (ptIn(x, y, {dock.x + 370, dock.y + 668, 166, 46})) {
                    ui::NavInput n{}; n.l1 = true; handleInput(n);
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
            const int myIdx = duelMyPlayerIdx();
            const int oppIdx = 1 - myIdx;
            if (engine_.isGameOver()) {
                if (ptIn(x, y, resultButton(0))) {
                    if (engine_.isPvpDuel()) requestOnlineRematch();
                    else if (isPracticeMatch_) startDuelAgainstOpponent(selectedOpponentIdx_);
                    else startDuelNow(selectedAiTier_);
                    return true;
                }
                if (ptIn(x, y, resultButton(1))) {
                    if (engine_.isPvpDuel()) openOnlineLobbyScreen();
                    else screen_ = TcgScreen::MainMenu;
                    return true;
                }
                return true;
            }
            if (!duelPaused_ && engine_.isPvpDuel() && ptIn(x, y, onlineTrapModePillRect())) {
                toggleOnlineMuteTraps();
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
            if (duelMode_ == DuelInputMode::BrowseBoard && engine_.canActivateCreatureAbility(myIdx, duelBoardSlot_) &&
                ptIn(x, y, duelAbilityBtnRect(L))) {
                performDuelMove(DuelMove::Ability, duelBoardSlot_);
                clampDuelSelection();
                consumeEngineVisualEvents();
                return true;
            }
            if (!kExpandedArena || duelMode_ == DuelInputMode::BrowseHand) {
                // Click hand cards: test visually topmost hovered/focused card first, then right-to-left
                const int hc = static_cast<int>(engine_.player(myIdx).hand.size());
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
                if (engine_.canAttackDirect(myIdx, duelBoardSlot_)) {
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
                    if (engine_.canCreatureAttack(myIdx, duelBoardSlot_, &why)) {
                        if (kExpandedArena && engine_.stage() == TurnStage::Main) advanceHumanPhase();
                        duelMode_ = DuelInputMode::SelectAttackTarget;
                        const auto& opp = engine_.player(oppIdx);
                        if (engine_.canAttackDirect(myIdx, duelBoardSlot_) && !engine_.hasAnyEnemyCreature(myIdx)) {
                            duelTargetSlot_ = -1;
                        } else {
                            duelTargetSlot_ = -1;
                            for (int os = 0; os < 4; ++os) {
                                if (opp.creatures[static_cast<size_t>(os)].has_value()) { duelTargetSlot_ = os; break; }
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
            if (!ptIn(x, y, cardR)) zoomMode_ = CardZoomMode::Off;
            return true;
        }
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
            if (supportOnly_) {
                drawLobbyArt(canvas, 17, {0, 0, kW, kH});
                renderSupportOverlays(canvas, fonts);
                if (!supportQrOpen()) {
                    const char* title = tcgText("Apoiar o Projeto");
                    const char* sub = tcgText("Obrigado por manter o PSBox vivo! Cada apoio vira PSBox Gold extra na sua conta.");
                    const auto subLines = fonts.semibold.wrap(sub, 21, 884, 2);
                    const int boxH = subLines.size() > 1 ? 142 : 118;
                    const ui::Rect hdr{490, 318 - boxH, 940, boxH};
                    canvas.fillRect({hdr.x + 2, hdr.y + 5, hdr.w, hdr.h}, ui::rgba(6, 8, 14, 130), 16);
                    canvas.fillRect(hdr, ui::rgba(16, 19, 30, 192), 16);
                    canvas.strokeRect(hdr, ui::withAlpha(kGold, 135), 1, 16);
                    fonts.bold.draw(canvas, title, kW / 2 - fonts.bold.measure(title, 36) / 2, hdr.y + 18, 36, kGold);
                    int sy = hdr.y + 68;
                    for (const auto& ln : subLines) {
                        fonts.semibold.draw(canvas, ln, kW / 2 - fonts.semibold.measure(ln, 21) / 2, sy, 21, kTextPrimary);
                        sy += 26;
                    }
                }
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

    const auto& bal = TcgCatalog::shared().balance();
    constexpr Str titles[] = {Str::TcgAI, Str::TcgLocal, Str::TcgOnline, Str::TcgBoosters, Str::TcgBuilder, Str::TcgAlbum};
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
            const int winGold = bal.winGoldFor(selectedAiTier_);
            const std::string text = std::string(ui::tr(Str::TcgDifficulty)) + tcgText(" [L2/R2]  ‹ ") +
                                     aiTierLabel(selectedAiTier_) + " (+" + std::to_string(winGold) + "G) ›";
            drawButton(canvas, fonts, pill, text, false, aiTierAccentColor(selectedAiTier_), false, 15);
        }
        if (i == 0) drawLobbyArt(canvas, 7, {r.x + r.w - 77, r.y + r.h - 77, 61, 66});
        if (i == 1)
            fonts.semibold.draw(canvas, ui::tr(Str::TcgUnavailable), r.x + 23, r.y + r.h - 44, 20, kTextSec);
        if (i == 2)
            fonts.semibold.draw(canvas, tcgText("Casual Ativo"), r.x + 23, r.y + r.h - 44, 20, kEmerald);
    }
    drawButton(canvas, fonts, layout.actionCardRect(6), tcgText("Voltar ao Loft"), !menuCarouselFocused_ && menuFocusIdx_ == 6, kDanger, false, 18);

    renderSupportOverlays(canvas, fonts);
    if (unavailableModalKind_ != 0) {
        renderUnavailableModal(canvas, fonts);
    }
}

void TcgUi::renderOnlineLobby(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    OnlineLobbyLayout OLL;

    const bool searching = (onlineState_ == OnlineLobbyState::SearchingQueue);
    const bool waitingRoom = (onlineState_ == OnlineLobbyState::WaitingRoom);
    const bool modalOpen = (onlinePinModalOpen_ || waitingRoom);
    const ui::Color kCreamGold = ui::rgba(253, 241, 200);
    const ui::Color kWarmBrass = ui::rgba(216, 173, 78);

    // LAYER 0: Woven Royal Lapis-Velvet & Golden Astrolabe Cloth UI Backdrop
    if (const auto* bg = online::loadOnlineUiArt(online::OnlineArtId::BgAstrolabeCloth);
        bg && bg->w == kW && bg->h == kH) {
        canvas.drawImage(*bg, 0, 0);
    } else {
        canvas.gradientV({0, 0, kW, kH}, ui::rgba(8, 17, 34), ui::rgba(5, 10, 22));
    }
    // Atmospheric top/bottom vignette for high-contrast HUD readability
    canvas.gradientV({0, 0, kW, 130}, ui::rgba(3, 7, 16, 224), ui::rgba(3, 7, 16, 0));
    canvas.gradientV({0, kH - 150, kW, 150}, ui::rgba(3, 7, 16, 0), ui::rgba(3, 7, 16, 210));

    // LAYER 1: 60fps Studio Ghibli Celestial Astrolabe Ring & Floating Starlight Motes
    const online::AstrolabeStageMode astroMode =
        searching ? online::AstrolabeStageMode::Searching
                  : (onlineRankedTab_ ? online::AstrolabeStageMode::Ranked : online::AstrolabeStageMode::Idle);
    online::renderAstrolabeStage(canvas, nowSec, kW / 2, 474, astroMode);

    // =========================================================================
    // TOP HEADER RIBBON
    // =========================================================================
    online::drawOnlinePlaqueButton(canvas, fonts, OLL.backBtn, online::OnlineArtId::PlaqueBackSec,
                                   tcgText("[○] VOLTAR"),
                                   !modalOpen && (onlineFocusBtn_ == 4 || onlineHoverBtn_ == 4),
                                   kWarmBrass, false, 14, nowSec);

    canvas.fillRect({226, 24, 1, 42}, ui::rgba(216, 173, 78, 115));
    fonts.bold.drawTruncated(canvas, tcgText("CRÔNICAS DO REINO"), 244, 23, 12, 400, kWarmBrass);
    fonts.bold.drawTruncated(canvas, tcgText("ARENA DE DUELOS ONLINE"), 244, 41, 21, 410, kCreamGold);

    // Center Mode Switcher ([L1] Partida Casual | Ranqueada · T1 [R1])
    auto drawShoulderChip = [&](int bx, const char* lbl) {
        const ui::Rect r{bx, 31, 40, 28};
        canvas.fillRect(r, ui::rgba(11, 22, 42, 232), 6);
        canvas.strokeRect(r, ui::rgba(216, 173, 78, 120), 1, 6);
        const int tw = fonts.bold.measure(lbl, 12);
        fonts.bold.draw(canvas, lbl, r.x + (r.w - tw) / 2, fonts.bold.centeredY(r.y, r.h, 12), 12, kWarmBrass);
    };
    drawShoulderChip(660, tcgText("[L1]"));
    online::drawOnlinePlaqueButton(canvas, fonts, OLL.casualTab,
                                   !onlineRankedTab_ ? online::OnlineArtId::PlaqueTabIdle : online::OnlineArtId::PlaqueTabSec,
                                   tcgText("PARTIDA CASUAL"),
                                   !modalOpen && onlineHoverBtn_ == 8,
                                   kEmerald, searching && onlineRankedTab_, 14, nowSec);
    online::drawOnlinePlaqueButton(canvas, fonts, OLL.rankedTab,
                                   onlineRankedTab_ ? online::OnlineArtId::PlaqueTabLocked : online::OnlineArtId::PlaqueTabSec,
                                   tcgText("RANQUEADA · T1"),
                                   !modalOpen && onlineHoverBtn_ == 9,
                                   kWarmBrass, searching && !onlineRankedTab_, 13, nowSec, false,
                                   online::loadOnlineUiArt(online::OnlineArtId::IconSeasonLock20));
    drawShoulderChip(1212, tcgText("[R1]"));

    // Right Loft Presence Pill + Gold Coin Pill
    canvas.fillRect(OLL.presencePill, ui::rgba(9, 20, 39, 234), 23);
    canvas.strokeRect(OLL.presencePill, ui::rgba(216, 173, 78, 125), 1, 23);
    if (const auto* lant = online::loadOnlineUiArt(online::OnlineArtId::IconLoftLantern24)) {
        canvas.drawImage(*lant, OLL.presencePill.x + 14, OLL.presencePill.y + 11);
    } else {
        canvas.fillCircle(static_cast<float>(OLL.presencePill.x + 24), static_cast<float>(OLL.presencePill.y + 23), 5.0f, kEmerald);
    }
    const std::string presTxt = onlinePvpEnabled_
                                    ? (std::to_string(std::max(1, onlineLiveDuelists_)) + std::string(tcgText(" no Loft  •  ")) +
                                       std::to_string(onlineLiveQueueCount_) + std::string(tcgText(" na fila")))
                                    : std::string(tcgText("Loft Offline"));
    fonts.bold.drawTruncated(canvas, presTxt,
                             OLL.presencePill.x + 46,
                             fonts.bold.centeredY(OLL.presencePill.y, OLL.presencePill.h, 14),
                             14, OLL.presencePill.w - 60,
                             onlinePvpEnabled_ ? kEmerald : kWarmBrass);

    canvas.fillRect(OLL.goldPill, ui::rgba(26, 20, 10, 238), 23);
    canvas.strokeRect(OLL.goldPill, ui::rgba(234, 188, 84, 175), 1, 23);
    if (const auto* coin = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin22)) {
        canvas.drawImage(*coin, OLL.goldPill.x + 16, OLL.goldPill.y + 12);
    }
    const std::string goldTxt = fmtDots(gold_) + " Gold";
    fonts.bold.drawTruncated(canvas, goldTxt,
                             OLL.goldPill.x + 46,
                             fonts.bold.centeredY(OLL.goldPill.y, OLL.goldPill.h, 16),
                             16, OLL.goldPill.w - 60, kCreamGold);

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
        if (const auto* pnl = online::loadOnlineUiArt(online::OnlineArtId::PanelSideDock);
            pnl && pnl->w == dp.w && pnl->h == dp.h) {
            canvas.drawImage(*pnl, dp.x, dp.y, 255, 8);
        } else {
            canvas.fillRect(dp, ui::rgba(11, 21, 40, 246), 14);
            canvas.strokeRect(dp, kWarmBrass, 2, 14);
        }

        fonts.bold.drawTruncated(canvas, tcgText("GRIMÓRIO ATIVO"), dp.x + 42, dp.y + 42, 14, 220, kWarmBrass);
        const std::string cntTxt = std::to_string(activeDeckCards) + " / 30";
        const int cntW = fonts.bold.measure(cntTxt, 13) + 22;
        const ui::Rect cntPill{dp.x + dp.w - 42 - cntW, dp.y + 37, cntW, 26};
        canvas.fillRect(cntPill, deckValid ? ui::rgba(6, 62, 49, 232) : ui::rgba(88, 18, 28, 232), 13);
        canvas.strokeRect(cntPill, deckValid ? kEmerald : kDanger, 1, 13);
        fonts.bold.draw(canvas, cntTxt, cntPill.x + 11, fonts.bold.centeredY(cntPill.y, cntPill.h, 13), 13,
                        deckValid ? kEmerald : kDanger);
        canvas.fillRect({dp.x + 42, dp.y + 74, dp.w - 84, 1}, ui::rgba(216, 173, 78, 78));

        // Physical 3-Card Deck Showcase (2 Astrolabe Card Backs + Gold-Rimmed Ace Cover Card)
        const ui::Rect backL{dp.x + 98, dp.y + 116, 120, 172};
        const ui::Rect backR{dp.x + 194, dp.y + 116, 120, 172};
        drawTcgCardBack(canvas, fonts, backL, nowSec, false, kWarmBrass);
        drawTcgCardBack(canvas, fonts, backR, nowSec, false, kWarmBrass);

        const ui::Rect aceFrame{dp.x + 134, dp.y + 96, 144, 204};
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
        const int gemPitch = 30;
        const int gemStartX = dp.x + dp.w / 2 - ((gemCount - 1) * gemPitch) / 2;
        for (int g = 0; g < gemCount; ++g) {
            const int gcx = gemStartX + g * gemPitch;
            const int gcy = aceFrame.y + aceFrame.h - 2;
            canvas.fillCircle(static_cast<float>(gcx), static_cast<float>(gcy), 15.0f, ui::rgba(9, 18, 36, 248));
            canvas.strokeCircle(static_cast<float>(gcx), static_cast<float>(gcy), 15.0f, 1.5f, kWarmBrass);
            drawTcgElementIcon(canvas, gcx, gcy, 12, topElems[static_cast<size_t>(g)]);
        }

        // Deck Title & Element Archetype Subtitle
        const int dnW = std::min(dp.w - 76, fonts.bold.measure(activeDeckName, 22));
        fonts.bold.drawTruncated(canvas, activeDeckName,
                                 dp.x + (dp.w - dnW) / 2, dp.y + 326, 22, dp.w - 76, kCreamGold);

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
        const int asW = std::min(dp.w - 76, fonts.semibold.measure(archSub, 14));
        fonts.semibold.drawTruncated(canvas, archSub,
                                     dp.x + (dp.w - asW) / 2, dp.y + 358, 14, dp.w - 76,
                                     deckValid ? kTextSec : kDanger);

        online::drawOnlinePlaqueButton(canvas, fonts, OLL.deckSwapBtn, online::OnlineArtId::PlaqueDockSec,
                                       tcgText("‹ [L2/R2] · TROCAR DECK ›"),
                                       !modalOpen && onlineHoverBtn_ == 7,
                                       kWarmBrass, onlineState_ != OnlineLobbyState::Idle, 14, nowSec);
    }

    // =========================================================================
    // CENTER STAGE: ROYAL HANGING VELVET BANNER & GHIBLI INSIGNIA CREST
    // =========================================================================
    {
        const ui::Rect cb = OLL.centerBanner;
        if (const auto* ban = online::loadOnlineUiArt(online::OnlineArtId::DuelistBanner);
            ban && ban->w == cb.w && ban->h == cb.h) {
            canvas.drawImage(*ban, cb.x, cb.y);
        } else {
            canvas.fillRect({cb.x + 70, cb.y + 88, cb.w - 140, cb.h - 150}, ui::rgba(11, 22, 48, 245), 14);
            canvas.strokeRect({cb.x + 70, cb.y + 88, cb.w - 140, cb.h - 150}, kWarmBrass, 2, 14);
        }

        // Top Micro-Eyebrow Pill inside Banner
        const char* eyeTxt = onlineRankedTab_
                                 ? tcgText("LIGA COMPETITIVA · T1")
                                 : (searching ? tcgText("PAREAMENTO ATIVO · 1V1") : tcgText("FILA CASUAL · 1V1"));
        const int ew = std::min(246, fonts.bold.measure(eyeTxt, 12) + 26);
        const ui::Rect eyePill{kW / 2 - ew / 2, cb.y + 102, ew, 26};
        canvas.fillRect(eyePill, ui::rgba(8, 18, 38, 232), 13);
        canvas.strokeRect(eyePill, ui::rgba(227, 184, 87, 130), 1, 13);
        fonts.bold.drawTruncated(canvas, eyeTxt,
                                 eyePill.x + 13, fonts.bold.centeredY(eyePill.y, eyePill.h, 12),
                                 12, eyePill.w - 26, kCreamGold);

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
                                    ? tcgText("[△] Duelo IA (+Gold)")
                                    : tcgText("[○] Álbum Livre");
            fonts.semibold.drawTruncated(canvas, sHint,
                                         kW / 2 - std::min(210, fonts.semibold.measure(sHint, 13)) / 2,
                                         sBox.y + 68, 13, 210,
                                         onlineWaitElapsedSec_ >= 30.0f ? kCreamGold : ui::rgba(186, 230, 253));
        } else {
            const std::string pName = playerName_.empty() ? std::string(tcgText("Duelista")) : playerName_;
            const int pnW = std::min(226, fonts.bold.measure(pName, 21));
            fonts.bold.drawTruncated(canvas, pName, kW / 2 - pnW / 2, cb.y + 334, 21, 226, kCreamGold);

            const char* rwLbl = tcgText("Vitória: +4 Gold");
            const int rwTxtW = std::min(176, fonts.bold.measure(rwLbl, 13));
            const int pillW = rwTxtW + 44;
            const ui::Rect rwPill{kW / 2 - pillW / 2, cb.y + 368, pillW, 30};
            canvas.fillRect(rwPill, ui::rgba(11, 24, 48, 238), 15);
            canvas.strokeRect(rwPill, ui::rgba(216, 173, 78, 135), 1, 15);
            if (const auto* c18 = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin18)) {
                canvas.drawImage(*c18, rwPill.x + 12, rwPill.y + 6);
            }
            fonts.bold.drawTruncated(canvas, rwLbl,
                                     rwPill.x + 34, fonts.bold.centeredY(rwPill.y, rwPill.h, 13),
                                     13, rwTxtW, kCreamGold);
        }
    }

    // =========================================================================
    // RIGHT COLUMN: DUELO COM AMIGO & SALA PRIVADA DOCK
    // =========================================================================
    {
        const ui::Rect fp = OLL.friendPanel;
        canvas.fillRect({fp.x + 8, fp.y + 14, fp.w, fp.h}, ui::rgba(0, 0, 0, 175), 14);
        if (const auto* pnl = online::loadOnlineUiArt(online::OnlineArtId::PanelSideDock);
            pnl && pnl->w == fp.w && pnl->h == fp.h) {
            canvas.drawImage(*pnl, fp.x, fp.y, 255, 8);
        } else {
            canvas.fillRect(fp, ui::rgba(11, 21, 40, 246), 14);
            canvas.strokeRect(fp, kWarmBrass, 2, 14);
        }

        fonts.bold.drawTruncated(canvas, tcgText("DUELO COM AMIGO"), fp.x + 42, fp.y + 42, 14, 210, kWarmBrass);
        const char* pinTag = tcgText("PIN 4 Dígitos");
        fonts.bold.draw(canvas, pinTag, fp.x + fp.w - 42 - fonts.bold.measure(pinTag, 13), fp.y + 43, 13, kBorderFocus);
        canvas.fillRect({fp.x + 42, fp.y + 74, fp.w - 84, 1}, ui::rgba(216, 173, 78, 78));

        // Enchanted Astrolabe Key Box + 3-line Clean Description
        const ui::Rect keyBox{fp.x + 42, fp.y + 98, 68, 68};
        canvas.fillRect(keyBox, ui::rgba(8, 17, 36, 236), 12);
        canvas.strokeRect(keyBox, ui::rgba(216, 173, 78, 140), 1, 12);
        if (const auto* k48 = online::loadOnlineUiArt(online::OnlineArtId::IconRoomKey48)) {
            canvas.drawImage(*k48, keyBox.x + 10, keyBox.y + 10);
        }
        int descY = fp.y + 98;
        for (const auto& ln : fonts.regular.wrap(
                 tcgText("Crie uma Sala Privada com código rápido de 4 dígitos ou entre com o PIN de um amigo."),
                 14, fp.w - 166, 3)) {
            fonts.regular.draw(canvas, ln, fp.x + 124, descY, 14, ui::rgba(214, 224, 240));
            descY += 22;
        }

        online::drawOnlinePlaqueButton(canvas, fonts, OLL.friendRoomBtn, online::OnlineArtId::PlaqueDockSec,
                                       tcgText("SALA PRIVADA / PIN"),
                                       !modalOpen && (onlineFocusBtn_ == 1 || onlineHoverBtn_ == 1),
                                       kWarmBrass, searching, 14, nowSec);

        // Live Loft Peer / Incoming Challenge Section
        canvas.fillRect({fp.x + 42, fp.y + 276, fp.w - 84, 1}, ui::rgba(216, 173, 78, 64));
        fonts.bold.drawTruncated(canvas, tcgText("NA SUA SALA DO LOFT"), fp.x + 42, fp.y + 296, 12, 200, kTextSec);
        const char* oneClk = tcgText("Desafio 1-Clique");
        fonts.semibold.draw(canvas, oneClk, fp.x + fp.w - 42 - fonts.semibold.measure(oneClk, 12), fp.y + 296, 12, kEmerald);

        const ui::Rect peerCard{fp.x + 42, fp.y + 332, fp.w - 84, 134};
        canvas.fillRect(peerCard, ui::rgba(8, 17, 34, 228), 12);
        canvas.strokeRect(peerCard, onlineIncomingInvite_.active ? kCreamGold : ui::rgba(216, 173, 78, 95),
                          onlineIncomingInvite_.active ? 2 : 1, 12);

        if (onlineIncomingInvite_.active) {
            fonts.bold.drawTruncated(canvas, tcgText("CONVITE DE DUELO RECEBIDO!"),
                                     peerCard.x + 16, peerCard.y + 16, 13, peerCard.w - 32, kCreamGold);
            fonts.bold.drawTruncated(canvas, onlineIncomingInvite_.fromGamertag,
                                     peerCard.x + 16, peerCard.y + 42, 18, peerCard.w - 32, kTextPrimary);
            const ui::Rect accBtn{peerCard.x + 16, peerCard.y + 82, peerCard.w - 32, 36};
            canvas.fillRect(accBtn, ui::rgba(14, 78, 60, 236), 8);
            canvas.strokeRect(accBtn, kEmerald, 1, 8);
            const char* accLbl = tcgText("[△] Aceitar Desafio Agora");
            fonts.bold.drawTruncated(canvas, accLbl,
                                     accBtn.x + std::max(8, (accBtn.w - fonts.bold.measure(accLbl, 13)) / 2),
                                     fonts.bold.centeredY(accBtn.y, accBtn.h, 13), 13, accBtn.w - 16, kCreamGold);
        } else if (!onlineDirectPeers_.empty()) {
            const auto& peer = onlineDirectPeers_.front();
            canvas.fillCircle(static_cast<float>(peerCard.x + 22), static_cast<float>(peerCard.y + 36), 5.0f, kEmerald);
            fonts.bold.drawTruncated(canvas, peer.gamertag, peerCard.x + 36, peerCard.y + 24, 17, 168, kTextPrimary);
            const char* relSub = (peer.relation == "loft") ? tcgText("Online no mesmo Loft") : tcgText("Oponente recente");
            fonts.regular.drawTruncated(canvas, relSub, peerCard.x + 36, peerCard.y + 50, 13, 190, kTextSec);

            const ui::Rect chBtn = OLL.peerChallengeBtn;
            canvas.fillRect(chBtn, ui::rgba(24, 49, 89, 238), 8);
            canvas.strokeRect(chBtn, kWarmBrass, 1, 8);
            const char* chLbl = tcgText("[△] Desafiar");
            fonts.bold.drawTruncated(canvas, chLbl,
                                     chBtn.x + std::max(6, (chBtn.w - fonts.bold.measure(chLbl, 12)) / 2),
                                     fonts.bold.centeredY(chBtn.y, chBtn.h, 12), 12, chBtn.w - 12, kCreamGold);

            fonts.regular.drawTruncated(canvas, tcgText("Envia convite direto sem precisar digitar PIN."),
                                        peerCard.x + 16, peerCard.y + 98, 12, peerCard.w - 32, kTextDim);
        } else {
            int emptyY = peerCard.y + 26;
            for (const auto& ln : fonts.regular.wrap(
                     onlinePvpEnabled_
                         ? tcgText("Nenhum outro duelista na sua sala do Loft agora. Use Sala Privada / PIN para convidar amigos.")
                         : tcgText("Conecte-se online ao PSBox Loft para desafiar amigos e entrar na fila."),
                     13, peerCard.w - 32, 4)) {
                fonts.regular.draw(canvas, ln, peerCard.x + 16, emptyY, 13, kTextSec);
                emptyY += 20;
            }
        }
    }

    // =========================================================================
    // BOTTOM HERO CTA ANCHOR (LEAGUE OF LEGENDS ICONIC CENTER STAGE BUTTON)
    // =========================================================================
    {
        const bool focHero = (!modalOpen && (onlineFocusBtn_ == 0 || onlineHoverBtn_ == 0));
        if (onlineRankedTab_) {
            online::drawOnlinePlaqueButton(canvas, fonts, OLL.queueBtn, online::OnlineArtId::PlaqueHeroLocked,
                                           tcgText("ABRE NA TEMPORADA 1"),
                                           focHero, kWarmBrass, true, 19, nowSec, false,
                                           online::loadOnlineUiArt(online::OnlineArtId::IconSeasonLock20));
        } else if (searching) {
            const int totSec = std::max(0, static_cast<int>(onlineWaitElapsedSec_));
            char mmss[16];
            std::snprintf(mmss, sizeof(mmss), "%02d:%02d", totSec / 60, totSec % 60);
            const std::string cancelLbl = std::string(tcgText("[○] CANCELAR FILA (")) + mmss + ")";
            online::drawOnlinePlaqueButton(canvas, fonts, OLL.queueBtn, online::OnlineArtId::PlaqueHeroCancel,
                                           cancelLbl, focHero, kDanger, false, 19, nowSec, false);
        } else {
            online::drawOnlinePlaqueButton(canvas, fonts, OLL.queueBtn, online::OnlineArtId::PlaqueHeroIdle,
                                           tcgText("[×] ENCONTRAR PARTIDA"),
                                           focHero, kEmerald, false, 20, nowSec, true);
        }
    }

    // =========================================================================
    // PROGRESSIVE DISCLOSURE OVERLAY: DEDICATED PRIVATE ROOM & 4-DIGIT PIN MODAL
    // =========================================================================
    if (modalOpen) {
        online::PrivateRoomModalLabels mLbl{};
        mLbl.eyebrow = tcgText("DUELO ENTRE AMIGOS");
        mLbl.title = tcgText("SALA PRIVADA & CÓDIGO PIN");
        mLbl.closeBtn = tcgText("[○] FECHAR");
        mLbl.hostTitle = tcgText("1. HOSPEDAR SALA");
        mLbl.hostDesc = tcgText("Gere um PIN de 4 dígitos para seu amigo. Use Modo Streamer para ocultar na tela.");
        mLbl.hostPinHeader = tcgText("PIN DA SUA SALA");
        mLbl.hostCreateBtn = tcgText("Criar Sala (PIN)");
        mLbl.hostCancelBtn = tcgText("Cancelar Sala");
        mLbl.streamerBtn = tcgText("[□] Streamer");
        mLbl.copyBtn = tcgText("[△] Copiar PIN");
        mLbl.joinTitle = tcgText("2. ENTRAR COM PIN");
        mLbl.joinDesc = tcgText("Digite os 4 números no teclado ao lado:");
        mLbl.joinBtn = tcgText("[×] ENTRAR");

        onlinePinPad_.renderPrivateRoomModal(canvas, fonts, nowSec, mLbl, waitingRoom,
                                             onlineCreatedRoomCode_, onlineFocusBtn_, onlineHoverBtn_, kW, kH);
    }
}


void TcgUi::renderSupportOverlays(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    if (supportQrOpen()) {
        drawDecisionTray(canvas, kSupportQrPanel, 11);
        fonts.bold.drawTruncated(canvas, tcgText("Pagamento pelo celular"), 380, 286, 40, 570, kTextPrimary);
        int textY = 398;
        for (const char* message : {"Escaneie o QR Code com a câmera do celular para abrir o checkout.",
                                    "Após a confirmação do pagamento, o Gold será creditado automaticamente na sua carteira."}) {
            for (const auto& line : fonts.semibold.wrap(tcgText(message), 27, 545, 5)) {
                fonts.semibold.draw(canvas, line, 380, textY, 27, kTextSec);
                textY += 39;
            }
            textY += 30;
        }
        const auto code = ui::drawQr(canvas, supportCheckoutUrl_, 1542, 254, 520, qrcodegen_Ecc_LOW);
        if (!code.w)
            fonts.semibold.drawTruncated(canvas, tcgText("Não foi possível gerar o QR Code."), 980, 514, 25, 560, kTextSec);
        drawButton(canvas, fonts, kSupportQrClose, tcgText("Voltar"), true, kGold);
        return;
    }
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

void TcgUi::renderAiTierSelect(ui::Canvas& canvas, const ui::Fonts& fonts, float /*nowSec*/) const {
    const auto& cat = TcgCatalog::shared();
    const auto& bal = cat.balance();
    AiTierSelectLayout AL;

    // 1. Top Header Bar
    canvas.fillRect({0, 0, kW, 84}, ui::rgba(10, 16, 30, 238));
    canvas.fillRect({0, 84, kW, 2}, ui::rgba(250, 204, 21, 110));
    fonts.bold.drawTruncated(canvas, tcgText("DUELAR CONTRA IA — SORTEIO POR DIFICULDADE"), 40, 24, 27, 960, kGold);

    std::string activeDeckName = tcgText("Chama da Aurora");
    if (!profile_.decks.empty()) {
        const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
        activeDeckName = deckDisplayName(profile_.decks[static_cast<size_t>(dIdx)].name);
    }
    const ui::Rect deckPill{1020, 20, 420, 44};
    canvas.fillRect(deckPill, ui::rgba(18, 26, 44, 235), 10);
    canvas.strokeRect(deckPill, kBorderMuted, 1, 10);
    fonts.semibold.drawTruncated(canvas, std::string(tcgText("Deck: ")) + activeDeckName,
                                 deckPill.x + 16, fonts.semibold.centeredY(deckPill.y, deckPill.h, 16),
                                 16, deckPill.w - 32, kTextPrimary);

    const ui::Rect recordPill{1454, 20, 198, 44};
    canvas.fillRect(recordPill, ui::rgba(18, 26, 44, 235), 10);
    canvas.strokeRect(recordPill, kBorderMuted, 1, 10);
    const std::string recTxt = std::string("V: ") + std::to_string(profile_.wins) + "  •  D: " + std::to_string(profile_.losses);
    fonts.semibold.drawTruncated(canvas, recTxt,
                                 recordPill.x + (recordPill.w - fonts.semibold.measure(recTxt, 16)) / 2,
                                 fonts.semibold.centeredY(recordPill.y, recordPill.h, 16),
                                 16, recordPill.w - 20, kTextSec);

    const ui::Rect goldPill{1666, 20, 214, 44};
    canvas.fillRect(goldPill, ui::rgba(42, 32, 12, 235), 10);
    canvas.strokeRect(goldPill, kGold, 1, 10);
    const std::string goldTxt = fmtDots(gold_) + " Gold";
    fonts.bold.drawTruncated(canvas, goldTxt,
                             goldPill.x + std::max(12, (goldPill.w - fonts.bold.measure(goldTxt, 18)) / 2),
                             fonts.bold.centeredY(goldPill.y, goldPill.h, 18),
                             18, goldPill.w - 24, kGold);

    // 2. Random Draw Rule Banner + Practice Mode (0 Gold) Button
    canvas.fillRect(AL.infoBanner, ui::rgba(15, 23, 42, 230), 12);
    canvas.strokeRect(AL.infoBanner, ui::rgba(250, 204, 21, 95), 1, 12);
    const char* ruleMsg = tcgText("O duelista adversário é sorteado aleatoriamente no início do duelo! Escolha apenas a dificuldade.");
    fonts.semibold.drawTruncated(canvas, ruleMsg, AL.infoBanner.x + 18,
                                 fonts.semibold.centeredY(AL.infoBanner.y, AL.infoBanner.h, 16),
                                 16, AL.infoBanner.w - 36, kTextPrimary);

    drawButton(canvas, fonts, AL.practiceBtn, ui::formatPromptText(tcgText("[△] Modo Prática · 0 Gold")),
               aiTierHoverAction_ == 4, kBorderFocus, false, 17);

    // 3. Four Difficulty Tier Cards (Ranked Gold Rewards, Random Opponent Draw)
    static constexpr const char* kTierDescriptions[kAiTierCount] = {
        "Decks equilibrados de entrada e IA direta. Ideal para aprender combos com o Deck Inicial.",
        "Sinergias elementais agressivas, equipamentos de forja e controle tático de recursos.",
        "Grimórios avançados com congelamento contínuo, ramp acelerado e ressurreição.",
        "Chefes míticos com cartas Lendárias Full-Art, combos letais e decisões implacáveis."
    };

    for (int t = 0; t < kAiTierCount; ++t) {
        const auto tier = static_cast<TcgAiTier>(t);
        const bool focused = (selectedAiTier_ == tier);
        const ui::Rect r = AL.tierCardRect(t);
        const ui::Color tierCol = aiTierAccentColor(tier);
        const int winGold = bal.winGoldFor(tier);

        canvas.fillRect({r.x + 5, r.y + 8, r.w, r.h}, ui::rgba(0, 0, 0, 135), 18);
        canvas.fillRect(r, focused ? ui::rgba(19, 29, 50, 252) : ui::rgba(12, 18, 32, 244), 18);
        canvas.gradientV({r.x + 2, r.y + 2, r.w - 4, 108},
                         ui::withAlpha(tierCol, focused ? 88 : 44),
                         ui::rgba(12, 18, 32, 0));
        canvas.strokeRect(r, focused ? tierCol : kBorderMuted, focused ? 3 : 1, 18);

        // Tier label left + Gold reward right
        const ui::Rect tierPill{r.x + 20, r.y + 18, 190, 32};
        canvas.fillRect(tierPill, ui::rgba(9, 14, 26, 230), 9);
        canvas.strokeRect(tierPill, tierCol, 1, 9);
        fonts.bold.drawTruncated(canvas, aiTierLabel(tier), tierPill.x + 12,
                                 fonts.bold.centeredY(tierPill.y, tierPill.h, 14),
                                 14, tierPill.w - 24, tierCol);

        const std::string rewBadge = "+" + std::to_string(winGold) + " Gold";
        const ui::Rect rewPill{r.x + r.w - 138, r.y + 18, 118, 32};
        canvas.fillRect(rewPill, ui::rgba(42, 32, 12, 240), 9);
        canvas.strokeRect(rewPill, kGold, 1, 9);
        fonts.bold.drawTruncated(canvas, rewBadge,
                                 rewPill.x + std::max(8, (rewPill.w - fonts.bold.measure(rewBadge, 15)) / 2),
                                 fonts.bold.centeredY(rewPill.y, rewPill.h, 15),
                                 15, rewPill.w - 16, kGold);

        fonts.bold.drawTruncated(canvas, aiTierFullName(tier), r.x + 22, r.y + 66, 24, r.w - 44, kTextPrimary);

        // Mystery Random Opponent Vault
        const ui::Rect mysBox{r.x + 22, r.y + 112, r.w - 44, 272};
        canvas.fillRect(mysBox, ui::rgba(8, 13, 24, 232), 14);
        canvas.strokeRect(mysBox, ui::withAlpha(tierCol, focused ? 175 : 90), 1, 14);

        const float cx = static_cast<float>(mysBox.x + mysBox.w / 2);
        const float cy = static_cast<float>(mysBox.y + 92);
        canvas.fillCircle(cx, cy, 62.0f, ui::withAlpha(tierCol, focused ? 46 : 24));
        canvas.fillCircle(cx, cy, 46.0f, ui::rgba(14, 22, 40, 235));
        canvas.strokeRect({static_cast<int>(cx) - 46, static_cast<int>(cy) - 46, 92, 92},
                          ui::withAlpha(tierCol, focused ? 210 : 120), 2, 46);
        const char* qMark = "?";
        fonts.bold.draw(canvas, qMark,
                        static_cast<int>(cx) - fonts.bold.measure(qMark, 54) / 2,
                        static_cast<int>(cy) - 34, 54, focused ? tierCol : kGold);

        // 3 elemental crests of the tier's secret duelist pool
        for (int k = 0; k < 3; ++k) {
            const auto& poolOpp = TcgCatalog::aiOpponent(t * 3 + k);
            const auto pev = elementVisual(poolOpp.primaryElement);
            const float ox = cx + static_cast<float>((k - 1) * 34);
            const float oy = static_cast<float>(mysBox.y + 172);
            canvas.fillCircle(ox, oy, 9.0f, ui::rgba(9, 14, 26, 240));
            canvas.fillCircle(ox, oy, 6.5f, pev.color);
        }

        const char* drawnBadge = tcgText("OPONENTE SORTEADO");
        fonts.bold.drawTruncated(canvas, drawnBadge,
                                 mysBox.x + std::max(12, (mysBox.w - fonts.bold.measure(drawnBadge, 15)) / 2),
                                 mysBox.y + 194, 15, mysBox.w - 24, tierCol);
        const char* sub1 = tcgText("1 de 3 duelistas aleatórios");
        fonts.semibold.drawTruncated(canvas, sub1,
                                     mysBox.x + std::max(12, (mysBox.w - fonts.semibold.measure(sub1, 14)) / 2),
                                     mysBox.y + 219, 14, mysBox.w - 24, kTextPrimary);
        const char* sub2 = tcgText("Sorteio determinístico pela seed");
        fonts.regular.drawTruncated(canvas, sub2,
                                    mysBox.x + std::max(12, (mysBox.w - fonts.regular.measure(sub2, 13)) / 2),
                                    mysBox.y + 243, 13, mysBox.w - 24, kTextSec);

        // Challenge description box
        const ui::Rect descBox{r.x + 22, r.y + 402, r.w - 44, 212};
        canvas.fillRect(descBox, ui::rgba(8, 13, 24, 225), 12);
        canvas.strokeRect(descBox, ui::rgba(51, 65, 88, 150), 1, 12);
        fonts.bold.drawTruncated(canvas, tcgText("DESAFIO DA DIFICULDADE"),
                                 descBox.x + 16, descBox.y + 14, 14, descBox.w - 32, kGold);
        int dy = descBox.y + 42;
        for (const auto& line : fonts.regular.wrap(tcgText(kTierDescriptions[t]), 15, descBox.w - 32, 4)) {
            fonts.regular.draw(canvas, line, descBox.x + 16, dy, 15, kTextPrimary);
            dy += 23;
        }
        fonts.semibold.drawTruncated(canvas, tcgText("• Baralho dinâmico sorteado a cada duelo"),
                                     descBox.x + 16, descBox.y + descBox.h - 32, 13, descBox.w - 32, kEmerald);

        // Victory reward highlight box
        const ui::Rect rewBox{r.x + 22, r.y + 632, r.w - 44, 72};
        canvas.fillRect(rewBox, ui::rgba(42, 32, 12, 235), 12);
        canvas.strokeRect(rewBox, focused ? kGold : ui::withAlpha(kGold, 140), focused ? 2 : 1, 12);
        const std::string rewLine = std::string(tcgText("Vitória: +")) + std::to_string(winGold) + " Gold";
        fonts.bold.drawTruncated(canvas, rewLine,
                                 rewBox.x + std::max(14, (rewBox.w - fonts.bold.measure(rewLine, 21)) / 2),
                                 fonts.bold.centeredY(rewBox.y, rewBox.h, 21),
                                 21, rewBox.w - 28, kGold);

        const std::string btnLbl = focused
                                       ? ui::formatPromptText(tcgText("[×] Sortear & Duelar"))
                                       : std::string(tcgText("Selecionar"));
        drawButton(canvas, fonts, AL.tierStartBtn(t), btnLbl, focused || aiTierHoverAction_ == t,
                   focused ? tierCol : kBorderMuted, false, 18);
    }

    // 4. Bottom Bar
    drawButton(canvas, fonts, AL.backBtn, tcgText("[○] Voltar"), aiTierHoverAction_ == 5, kBorderFocus, false, 18);
    const std::string bottomHint = ui::formatPromptText(
        tcgText("[Esq/Dir] Escolher Dificuldade   •   [×] Sortear Oponente & Duelar   •   [△] Modo Prática (0 Gold)"));
    fonts.semibold.drawTruncated(canvas, bottomHint, 284, 1020, 17, kW - 316, kTextSec);
}

void TcgUi::renderOpponentSelect(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    OpponentSelectLayout OL;

    // 1. Top Header Bar (Practice Mode — 0 Gold)
    canvas.fillRect({0, 0, kW, 84}, ui::rgba(10, 16, 30, 238));
    canvas.fillRect({0, 84, kW, 2}, ui::rgba(56, 189, 248, 125));
    fonts.bold.drawTruncated(canvas, tcgText("MODO PRÁTICA — ESCOLHER OPONENTE (0 GOLD)"), 40, 24, 26, 960, kBorderFocus);

    std::string activeDeckName = tcgText("Chama da Aurora");
    if (!profile_.decks.empty()) {
        const int dIdx = std::clamp(profile_.activeDeckIdx, 0, static_cast<int>(profile_.decks.size()) - 1);
        activeDeckName = deckDisplayName(profile_.decks[static_cast<size_t>(dIdx)].name);
    }
    const ui::Rect deckPill{1020, 20, 420, 44};
    canvas.fillRect(deckPill, ui::rgba(18, 26, 44, 235), 10);
    canvas.strokeRect(deckPill, kBorderMuted, 1, 10);
    fonts.semibold.drawTruncated(canvas, std::string(tcgText("Deck: ")) + activeDeckName,
                                 deckPill.x + 16, fonts.semibold.centeredY(deckPill.y, deckPill.h, 16),
                                 16, deckPill.w - 32, kTextPrimary);

    const ui::Rect recordPill{1454, 20, 198, 44};
    canvas.fillRect(recordPill, ui::rgba(18, 26, 44, 235), 10);
    canvas.strokeRect(recordPill, kBorderMuted, 1, 10);
    const std::string recTxt = std::string("V: ") + std::to_string(profile_.wins) + "  •  D: " + std::to_string(profile_.losses);
    fonts.semibold.drawTruncated(canvas, recTxt,
                                 recordPill.x + (recordPill.w - fonts.semibold.measure(recTxt, 16)) / 2,
                                 fonts.semibold.centeredY(recordPill.y, recordPill.h, 16),
                                 16, recordPill.w - 20, kTextSec);

    const ui::Rect goldPill{1666, 20, 214, 44};
    canvas.fillRect(goldPill, ui::rgba(14, 24, 42, 235), 10);
    canvas.strokeRect(goldPill, kBorderFocus, 1, 10);
    const char* zeroGoldPill = tcgText("Prática · 0 Gold");
    fonts.bold.drawTruncated(canvas, zeroGoldPill,
                             goldPill.x + std::max(10, (goldPill.w - fonts.bold.measure(zeroGoldPill, 16)) / 2),
                             fonts.bold.centeredY(goldPill.y, goldPill.h, 16),
                             16, goldPill.w - 20, kBorderFocus);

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

    const ui::Rect infoPill{1306, 98, 574, 48};
    canvas.fillRect(infoPill, ui::rgba(15, 23, 42, 225), 12);
    canvas.strokeRect(infoPill, kBorderFocus, 1, 12);
    const std::string filterHint = ui::formatPromptText(tcgText("Prática · 0 Gold   •   [L1/R1] Filtrar Dificuldade"));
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

        const std::string duelLbl = std::string(tcgText("[×] Praticar contra ")) + tcgText(opp.name);
        drawButton(canvas, fonts, OL.startBtn, duelLbl, opponentHoverAction_ <= 0, kEmerald, false, 19);
        drawButton(canvas, fonts, OL.randomBtn, tcgText("[△] Oponente Aleatório (0 Gold)"), opponentHoverAction_ == 1, kBorderFocus, false, 18);
    }

    // 5. Bottom Bar
    drawButton(canvas, fonts, OL.backBtn, tcgText("[○] Voltar"), opponentHoverAction_ == 2, kBorderFocus, false, 18);
    const std::string bottomHint = ui::formatPromptText(
        tcgText("[Setas / Roda] Navegar   •   [L1/R1] Filtrar Tier   •   [×] Iniciar Prática (0G)   •   [△] Aleatório   •   [R3] Zoom"));
    fonts.semibold.drawTruncated(canvas, bottomHint, 284, 1020, 17, kW - 316, kTextSec);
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
        canvas.fillRect({29, 19, 318, 64}, plaque, 12);
        fonts.bold.draw(canvas, ui::tr(Str::TcgBoosters), 49, 36, 31, kTextPrimary);
        drawLobbyArt(canvas, 16, {kW / 2 - 333, 10, 666, 222});
        canvas.fillRect({1570, 69, 318, 44}, plaque, 12);
        fonts.semibold.drawTruncated(canvas, ui::trf(Str::TcgOpened, std::to_string(profile_.packsOpened)),
                                     1590, 80, 18, 278, kTextPrimary);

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
        const bool anyWeeklyFocused = (!shaking && boosterFocusBtn_ >= 2 && boosterFocusBtn_ < 2 + kWeeklyShopSlotCount);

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
            const bool slotFocused = (!shaking && boosterFocusBtn_ == 2 + s);
            const ui::Color rCol = slotRarityColors[s];
            const ui::Rect baseCardR = BL.weeklyCard(s);
            const ui::Rect cardR{baseCardR.x, baseCardR.y - (slotFocused ? 4 : 0), baseCardR.w, baseCardR.h};
            const ui::Rect tierBar{baseCardR.x, 719, baseCardR.w, 22};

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
                const ui::Rect zTag{cardR.x + cardR.w - 62, cardR.y + cardR.h - 24, 56, 20};
                canvas.fillRect(zTag, ui::rgba(10, 16, 30, 235), 6);
                canvas.strokeRect(zTag, kBorderFocus, 1, 6);
                const std::string zPrompt = ui::formatPromptText("[R3]");
                const int zw = fonts.bold.measure(zPrompt, 10);
                fonts.bold.drawTruncated(canvas, zPrompt,
                                         zTag.x + std::max(4, (zTag.w - zw) / 2),
                                         fonts.bold.centeredY(zTag.y, zTag.h, 10),
                                         10, zTag.w - 8, kBorderFocus);
            }

            // Buy / Owned button below card
            const ui::Rect buyR = BL.weeklyBuyBtn(s);
            if (item.bought) {
                canvas.fillRect(buyR, slotFocused ? ui::rgba(16, 56, 42, 235) : ui::rgba(12, 36, 28, 215), 9);
                canvas.strokeRect(buyR, slotFocused ? kEmerald : ui::withAlpha(kEmerald, 145), slotFocused ? 2 : 1, 9);
                const std::string bTxt = std::string("✓ ") + tcgText("Adquirida") + " (1/1)";
                const int bw = fonts.bold.measure(bTxt, 13);
                fonts.bold.drawTruncated(canvas, bTxt,
                                         buyR.x + std::max(8, (buyR.w - bw) / 2),
                                         fonts.bold.centeredY(buyR.y, buyR.h, 13),
                                         13, buyR.w - 16, kEmerald);
            } else {
                const bool canAfford = (gold_ >= item.priceGold);
                const ui::Color bg = slotFocused
                                         ? (canAfford ? ui::rgba(58, 44, 14, 245) : ui::rgba(44, 24, 28, 235))
                                         : ui::rgba(22, 28, 44, 232);
                const ui::Color brd = slotFocused
                                          ? (canAfford ? kGold : ui::rgba(248, 113, 113))
                                          : (canAfford ? ui::withAlpha(kGold, 150) : kBorderMuted);
                canvas.fillRect(buyR, bg, 9);
                canvas.strokeRect(buyR, brd, slotFocused ? 2 : 1, 9);
                const std::string pTxt = fmtDots(item.priceGold) + tcgText(" Gold");
                const int pw2 = fonts.bold.measure(pTxt, 15);
                const int totalW2 = 22 + pw2;
                const int startX2 = buyR.x + std::max(8, (buyR.w - totalW2) / 2);
                const float coinCx = static_cast<float>(startX2 + 8);
                const float coinCy = static_cast<float>(buyR.y + buyR.h / 2);
                canvas.fillCircle(coinCx, coinCy, 8.0f, canAfford ? kGold : ui::rgba(148, 163, 184));
                fonts.bold.draw(canvas, "G", startX2 + 4, fonts.bold.centeredY(buyR.y, buyR.h, 11), 11, ui::rgba(15, 23, 42));
                fonts.bold.drawTruncated(canvas, pTxt, startX2 + 21,
                                         fonts.bold.centeredY(buyR.y, buyR.h, 15),
                                         15, buyR.w - 30,
                                         canAfford ? kGold : ui::rgba(248, 113, 113));
            }
        }

        const std::string wkHint = ui::formatPromptText(tcgText("[×] Comprar   •   [R3] Zoom   •   1 cópia/semana"));
        const int hw = fonts.semibold.measure(wkHint, 13);
        fonts.semibold.drawTruncated(canvas, wkHint,
                                     BL.weeklyPanel.x + std::max(14, (BL.weeklyPanel.w - hw) / 2),
                                     BL.weeklyPanel.y + BL.weeklyPanel.h - 24,
                                     13, BL.weeklyPanel.w - 28, kTextSec);

        drawButton(canvas, fonts, BL.backBtn, ui::tr(Str::Back),
                   boosterFocusBtn_ == 1, kBorderFocus, shaking, 19);
        drawButton(canvas, fonts, BL.buyBtn, ui::trf(Str::TcgBuyPack, std::to_string(bal.cardsPerPack),
                   fmtDots(bal.boosterPriceGold)), boosterFocusBtn_ == 0, kGold, shaking || gold_ < bal.boosterPriceGold, 22);
        return;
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

    // Contextual Footer Hint Bar (shown only during active pack opening / card reveal)
    if (isBoosterAnimating() || boosterPhase_ == BoosterPhase::CardReveal) {
        canvas.fillRect({0, kH - 54, kW, 54}, ui::rgba(8, 13, 24, 238));
        std::string footerHint = isBoosterAnimating()
                                     ? tcgText("[X] Pular Animação   •   [O / Esc] Voltar")
                                     : (isRevelarTodasVisible()
                                            ? tcgText("[Esq/Dir] Escolher   •   [X] Revelar Carta   •   [△] Revelar Todas   •   [R3] Zoom   •   [O / Esc] Voltar")
                                            : tcgText("[Esq/Dir] Botões   •   [Cima/Baixo] Carta   •   [R3 / Clique] Zoom Carta   •   [X] Confirmar   •   [O] Voltar"));
        fonts.semibold.draw(canvas, footerHint, 54, kH - 36, 16, kTextSec);
    }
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

    drawButton(canvas, fonts, {1090, 20, 218, 42}, std::string("[R3] ") + tcgText("Álbum"), false, ui::rgba(192, 132, 252), false, 15);

    if (!profile_.decks.empty()) {
        const auto& dk = profile_.decks[static_cast<size_t>(dIdx)];
        const std::string dTitle = tcgText("< Deck ") + std::to_string(dIdx + 1) + ": " + std::string(deckDisplayName(dk.name)) + " (" +
                                   std::to_string(dk.cards.size()) + "/" + std::to_string(bal.maxDeckSize) + ") >";
        const ui::Rect dBtn{1332, 20, 340, 42};
        const bool okDeck = (static_cast<int>(dk.cards.size()) == bal.maxDeckSize);
        drawButton(canvas, fonts, dBtn, dTitle, false, okDeck ? kEmerald : kGold, false, 15);
    }

    // Toolbar (y=92): Element filters for active deck + prominent "Adicionar Carta do Álbum" CTA button!
    const std::array<const char*, 6> kElemLabels = {tcgText("Todos"), tcgText("Fogo"), tcgText("Gelo"), tcgText("Natureza"), tcgText("Luz"), tcgText("Sombra")};
    for (int i = 0; i < 6; ++i) {
        const ui::Color ec = (i == 0) ? kGold : elementVisual(static_cast<TcgElement>(i - 1)).color;
        drawButton(canvas, fonts, {28 + i * 116, 92, 108, 38}, kElemLabels[static_cast<size_t>(i)],
                   deckElementFilter_ == (i - 1), ec, false, 14);
        if (i > 0) drawTcgElementIcon(canvas, 28 + i * 116 + 14, 92 + 19, 9, static_cast<TcgElement>(i - 1));
    }

    drawButton(canvas, fonts, {727, 92, 189, 38},
               std::string("[L3] ") + tcgText(deckAvailableOnly_ ? "Disponíveis" : "Todos"),
               deckAvailableOnly_, kGold, false, 14);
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
            const auto inspectPrompt = ui::formatPromptText("[X]");
            fonts.bold.draw(canvas, inspectPrompt, zTag.x + (zTag.w - fonts.bold.measure(inspectPrompt, 11)) / 2,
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
                fonts.regular.draw(canvas, tcgText("Energia (1 por turno)"), ix, dock.y + 84, 14, kTextSec);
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
            drawButton(canvas, fonts, {dock.x + 20, dock.y + 422, 122, 44}, "[R1] +1", canAdd, kEmerald, !canAdd, 15);
            drawButton(canvas, fonts, {dock.x + 150, dock.y + 422, 134, 44}, "[L1] −1", false, kDanger, sel.inActiveDeck <= 0, 15);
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
                   std::string("[□] ") + tcgText("Auto-Completar Deck (") + std::to_string(bal.maxDeckSize) + tcgText(" cartas)"),
                   false, kBorderFocus, sz >= bal.maxDeckSize, 15);
    }

    canvas.fillRect({0, kH - 54, kW, 54}, ui::rgba(8, 13, 24, 238));
    fonts.semibold.draw(canvas, ui::formatPromptText(std::string("[X] ") + tcgText("Ver carta") +
                        "  •  [R1] +1  •  [L1] −1  •  [L2/R2] " + tcgText("Elemento") +
                        "  •  [L3] " + tcgText("Filtro") + "  •  [R3] " + tcgText("Álbum")),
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
               albumDeckPickerMode_ ? tcgText("Concluir Deck [O]") : std::string("[R3] ") + tcgText("Deck Builder"),
               albumDeckPickerMode_, kEmerald, false, 15);

    // Collection Summary Banner
    canvas.fillRect(ACL.summaryBanner, kPanel, 14);
    canvas.strokeRect(ACL.summaryBanner, albumDeckPickerMode_ ? kEmeraldBd : kBorderMuted, 1, 14);
    const std::string colTitle = tcgText("Set #01 (") + bal.setCode + "): " + std::to_string(ownedUnique) + "/" +
                                 std::to_string(totalCards) + tcgText(" descobertas");
    fonts.bold.draw(canvas, colTitle, ACL.summaryBanner.x + 22, ACL.summaryBanner.y + 12, 18, kTextPrimary);
    const std::string subBanner = albumDeckPickerMode_
                                      ? ui::formatPromptText(std::string("[R1] ") + tcgText("Adicionar ao Deck"))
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

    int totalSlots = 0, ownedSlots = 0, totalFullArtSlots = 0, ownedFullArtSlots = 0;
    for (const auto& c : cat.cards()) {
        if (albumElementFilter_ >= 0 && static_cast<int>(c.element) != albumElementFilter_) continue;
        ++totalSlots;
        if (cat.ownedCount(profile_, {c.id, false, false}) + cat.ownedCount(profile_, {c.id, true, false}) > 0) {
            ++ownedSlots;
        }
        if (c.hasFullArt && !c.isBasicEnergy()) {
            ++totalFullArtSlots;
            ++totalSlots;
            if (cat.ownedCount(profile_, {c.id, false, true}) > 0) {
                ++ownedFullArtSlots;
                ++ownedSlots;
            }
        }
    }
    const int missingSlots = std::max(0, totalSlots - ownedSlots);

    std::string filtName = tcgText("Exibir: Todas (") + std::to_string(totalSlots) + ")";
    ui::Color filtCol = kBorderFocus;
    if (albumCatalogFilter_ == AlbumCatalogFilter::Missing) {
        filtName = tcgText("Filtro: Misteriosas (") + std::to_string(missingSlots) + ")";
        filtCol = kGold;
    } else if (albumCatalogFilter_ == AlbumCatalogFilter::Owned) {
        filtName = tcgText("Filtro: Possuídas (") + std::to_string(ownedSlots) + ")";
        filtCol = kEmerald;
    }
    drawButton(canvas, fonts, {236, 172, 304, 38}, filtName + " [L3]",
               albumCatalogFilter_ != AlbumCatalogFilter::All, filtCol, false, 13);

    const std::array<const char*, 6> kElemLabels = {tcgText("Todos"), tcgText("Fogo"), tcgText("Gelo"), tcgText("Natureza"), tcgText("Luz"), tcgText("Sombra")};
    for (int i = 0; i < 6; ++i) {
        const ui::Color ec = (i == 0) ? kGold : elementVisual(static_cast<TcgElement>(i - 1)).color;
        drawButton(canvas, fonts, {564 + i * 110, 172, 102, 38}, kElemLabels[static_cast<size_t>(i)],
                   albumElementFilter_ == (i - 1), ec, false, 13);
        if (i > 0) drawTcgElementIcon(canvas, 564 + i * 110 + 14, 172 + 19, 9, static_cast<TcgElement>(i - 1));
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
                const std::string slotBadge = e.fullArtSlot
                                                  ? (tot > 0 ? ("FA " + shortNum) : ("FA-" + std::to_string(e.bonusIndex)))
                                                  : shortNum;

                if (tot == 0) {
                    // Empty Mystery Binder Slot — NEVER reveals unowned card or spoils which # is Full-Art!
                    drawMysteryAlbumSlot(canvas, fonts, cardR,
                                         e.fullArtSlot ? std::to_string(e.bonusIndex) : def->num,
                                         isFoc, false, e.fullArtSlot);
                } else {
                    TcgCardRenderOptions opt{};
                    opt.fullArt = e.fullArtSlot;
                    opt.foil = !e.fullArtSlot && (e.ownedNormal == 0 && e.ownedFoil > 0);
                    opt.focused = isFoc;
                    opt.dimmed = false;
                    opt.compact = true;
                    drawTcgCard(canvas, fonts, cat, *def, cardR, nowSec, opt);
                }

                const ui::Rect metaR{cell.x + 4, cardR.y + cardR.h + 6, cell.w - 8, 30};
                canvas.fillRect(metaR, isFoc ? kRowFocus : kPanelSub, 8);
                canvas.strokeRect(metaR, isFoc ? kGold : (e.fullArtSlot ? ui::rgba(250, 204, 21, 130) : kBorderMuted), 1, 8);
                fonts.bold.draw(canvas, slotBadge, metaR.x + 10, fonts.bold.centeredY(metaR.y, metaR.h, 13), 13,
                                e.fullArtSlot ? kGold : kTextDim);

                if (tot == 0) {
                    const char* mysTxt = "???";
                    const int mw = fonts.bold.measure(mysTxt, 13);
                    fonts.bold.draw(canvas, mysTxt, metaR.x + metaR.w - mw - 10,
                                    fonts.bold.centeredY(metaR.y, metaR.h, 13), 13, ui::rgba(100, 116, 144));
                } else {
                    int deckUsed = 0;
                    if (!profile_.decks.empty()) {
                        for (const auto& ck : profile_.decks[static_cast<size_t>(dIdx)].cards) {
                            if (ck.cardId == def->id && ck.fullArt == e.fullArtSlot) ++deckUsed;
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
            const std::string mysteryNum = sel.fullArtSlot ? ("FA-" + std::to_string(sel.bonusIndex)) : shortNum;
            const int ix = dock.x + 292;
            const int iw = dock.w - 310;

            if (tot == 0) {
                drawMysteryAlbumSlot(canvas, fonts, {dock.x + 20, dock.y + 18, 256, 368},
                                     sel.fullArtSlot ? std::to_string(sel.bonusIndex) : def->num,
                                     true, true, sel.fullArtSlot);

                fonts.bold.draw(canvas, mysteryNum + "  •  ???", ix, dock.y + 26, 22, kTextPrimary);
                fonts.semibold.draw(canvas, sel.fullArtSlot ? "Full-Art • ???" : tcgText("Carta Misteriosa"), ix, dock.y + 60, 16, kGold);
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
                fonts.regular.draw(canvas, sel.fullArtSlot ? ("Full-Art: " + mysteryNum)
                                                           : (tcgText("Número no Set: ") + shortNum + tcgText(" de ") + std::to_string(totalCards)),
                                   tipBox.x + 16, tipBox.y + 48, 14, kTextSec);
            } else {
                TcgCardRenderOptions iOpt{};
                iOpt.fullArt = sel.fullArtSlot;
                iOpt.foil = !sel.fullArtSlot && (sel.ownedNormal == 0 && sel.ownedFoil > 0);
                iOpt.focused = true;
                iOpt.dimmed = false;
                drawTcgCard(canvas, fonts, cat, *def, {dock.x + 20, dock.y + 18, 256, 368}, nowSec, iOpt);
                const auto zLbl = ui::formatPromptText("[X]");
                const int zw = fonts.bold.measure(zLbl, 11) + 18;
                const ui::Rect zTag{dock.x + 276 - zw, dock.y + 387, zw, 20};
                canvas.fillRect(zTag, ui::rgba(15, 23, 42, 235), 6);
                canvas.strokeRect(zTag, kBorderFocus, 1, 6);
                fonts.bold.draw(canvas, zLbl, zTag.x + 9, fonts.bold.centeredY(zTag.y, zTag.h, 11), 11, kBorderFocus);

                const std::string titlePrefix = sel.fullArtSlot ? ("FA " + shortNum) : shortNum;
                fonts.bold.drawTruncated(canvas, titlePrefix + " • " + def->name, ix, dock.y + 22, 19, iw, kTextPrimary);
                const auto& ev = elementVisual(def->element);
                const auto& rv = rarityVisual(def->rarity);
                fonts.semibold.draw(canvas, std::string(ev.name) + " • " + rv.name + (sel.fullArtSlot ? " • Full-Art" : ""), ix, dock.y + 52, 15,
                                    sel.fullArtSlot ? kGold : rv.border);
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
                } else if (def->isBasicEnergy()) {
                    fonts.regular.draw(canvas, tcgText("Energia do elemento ") + std::string(ev.name) + ".", ix, dock.y + 186, 13, kTextSec);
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
                               std::string("[R1] +1 (") + std::to_string(deckCopies) + ")", true, kEmerald, false, 15);
                    drawButton(canvas, fonts, {dock.x + 370, dock.y + 668, 166, 46},
                               "[L1] -1", false, kDanger, deckCopies <= 0, 15);
                } else {
                    int sellVal = cat.sellValueGold(def->id, false, sel.fullArtSlot);
                    int availTotal = 0;
                    std::vector<TcgCardVariantKey> sOrd;
                    if (sel.fullArtSlot) {
                        sOrd.push_back({def->id, false, true});
                    } else {
                        sOrd.push_back({def->id, false, false});
                        sOrd.push_back({def->id, true, false});
                    }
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
    fonts.semibold.draw(canvas, ui::formatPromptText(std::string("[X] ") + tcgText("Ver carta") +
                        "  •  [R1] +1  •  [L1] −1  •  [L2/R2] " + tcgText("Elemento") +
                        "  •  [L3] " + tcgText("Filtro") + "  •  [R3] " + tcgText("Deck Builder")),
                        34, kH - 36, 14, kTextSec);
}

void TcgUi::renderDuelArena(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const auto& cat = TcgCatalog::shared();
    const int myIdx = duelMyPlayerIdx();
    const int oppIdx = 1 - myIdx;
    const auto& hum = engine_.player(myIdx);
    const auto& opp = engine_.player(oppIdx);
    DuelLayout L;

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
    const bool directSelected = (duelMode_ == DuelInputMode::SelectAttackTarget && duelTargetSlot_ < 0);
    const bool directAllowed  = (duelMode_ == DuelInputMode::SelectAttackTarget && engine_.canAttackDirect(myIdx, duelBoardSlot_));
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

    drawDeckPile(L.oppDeck, opp.deck.size(), ui::rgba(248, 113, 113), engine_.isPvpDuel() ? tcgText("DECK OP.") : tcgText("DECK IA"));
    drawDeckPile(L.plyDeck, hum.deck.size(), kGold, "DECK");
    drawGraveyardPile(oppIdx, L.oppGrave, opp.graveyard, duelHoverKind_ == DuelHoverKind::EnemyGraveTop,
                      engine_.isPvpDuel() ? tcgText("CEM. OP.") : tcgText("CEM. IA"));
    drawGraveyardPile(myIdx, L.plyGrave, hum.graveyard, duelHoverKind_ == DuelHoverKind::PlayerGraveTop, tcgText("CEMITÉRIO"));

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
    drawFieldSlot(oppIdx, L.oppField, opp.fieldCard, engine_.isPvpDuel() ? tcgText("CAMPO OP.") : tcgText("CAMPO IA"),
                  duelHoverKind_ == DuelHoverKind::EnemyField);
    drawFieldSlot(myIdx, L.plyField, hum.fieldCard, tcgText("SEU CAMPO"), duelHoverKind_ == DuelHoverKind::PlayerField);

    // 5. PORTRAIT CREATURE SLOTS (with snapshot suppression, Ready-to-Attack pulsing aura, lunge & shake!)
    auto drawCreatureSlot = [&](int ownerIdx, int s, ui::Rect baseR) {
        const auto& p = engine_.player(ownerIdx);
        const bool isTargetMode = (ownerIdx == oppIdx && (duelMode_ == DuelInputMode::SelectEnemySlot || duelMode_ == DuelInputMode::SelectAttackTarget)) ||
                                  (ownerIdx == myIdx && duelMode_ == DuelInputMode::SelectFriendlySlot);
        const bool isBoardFoc = (ownerIdx == myIdx && duelMode_ == DuelInputMode::BrowseBoard && duelBoardSlot_ == s);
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
        else if (readyToAtk && engine_.activePlayer() == myIdx) drawRightTag(tcgText("PRONTO"), ui::rgba(6, 95, 70, 240), kGold);

        if (!cr.equipments.empty()) {
            const std::string eqTxt = tcgText("EQ:") + std::to_string(cr.equipments.size()) + "/2";
            drawRightTag(eqTxt.c_str(), ui::rgba(88, 28, 135, 235), ui::rgba(233, 213, 255));
        }
        if (readyAbility && engine_.activePlayer() == myIdx) {
            const ui::Rect abPip{r.x + 6, r.y + r.h - 20, 44, 16};
            canvas.fillRect(abPip, ui::rgba(14, 116, 144, 235), 5);
            fonts.bold.draw(canvas, "HAB.", abPip.x + 8, fonts.bold.centeredY(abPip.y, abPip.h, 10), 10, ui::rgba(224, 242, 254));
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
            fonts.regular.draw(canvas, "ARM.", otr.x + 15, fonts.regular.centeredY(otr.y, otr.h, 10), 10, kTextDim);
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
            fonts.bold.draw(canvas, armLbl, ptr.x + (ptr.w - fonts.bold.measure(armLbl, 11)) / 2,
                            ptr.y + ptr.h + 4, 11, isElig ? kGold : kEmerald);
        } else {
            fonts.regular.draw(canvas, "ARM.", ptr.x + 15, fonts.regular.centeredY(ptr.y, ptr.h, 10), 10, kTextDim);
        }
    }

    // 7. CENTER CLASH STRIP (Turn & Stage/Phase Pill + Online 75s Timer + Log Ticker + Auto-Pass Action Button)
    const bool myTurn = (engine_.activePlayer() == myIdx);
    canvas.fillRect(L.centerStrip, ui::rgba(8, 14, 28, 224), 12);
    canvas.strokeRect(L.centerStrip, myTurn ? kEmeraldBd : kDanger, 1, 12);

    const std::string opponentTurn = tcgText("Vez de ") + opp.name;
    const std::string turnPhaseTxt = "T" + std::to_string(engine_.turnNumber()) + " • " +
                                     (myTurn ? std::string(tcgText("SUA VEZ")) : opponentTurn) + " • " +
                                     duelPhaseLabel();
    const int tpW = std::min(430, fonts.bold.measure(turnPhaseTxt, 14) + 28);
    const ui::Rect turnPill{L.centerStrip.x + 10, L.centerStrip.y + 11, tpW, 38};
    canvas.fillRect(turnPill, myTurn ? kEmeraldBg : kDangerBg, 8);
    canvas.strokeRect(turnPill, myTurn ? kEmeraldBd : kDanger, 1, 8);
    fonts.bold.drawTruncated(canvas, turnPhaseTxt, turnPill.x + 14, fonts.bold.centeredY(turnPill.y, turnPill.h, 14),
                             14, tpW - 24, myTurn ? kEmerald : kDanger);

    int logX = turnPill.x + turnPill.w + 16;
    if (engine_.isPvpDuel() && !engine_.isGameOver()) {
        online::TurnClockHudState hud = onlineClockHud_;
        hud.inReactionWindow = hud.inReactionWindow || engine_.hasPendingTrapPrompt();
        const int tw = hud.renderClockPill(canvas, fonts, turnPill.x + turnPill.w + 10, L.centerStrip.y + 11, 38,
                                           tcgText("TRAP "), tcgText("BANCO "));
        logX = turnPill.x + turnPill.w + 10 + tw + 14;

        // Top-right [L2] Trap Response Toggle Pill (Auto vs Silenciar)
        const ui::Rect tmPill = onlineTrapModePillRect();
        canvas.fillRect(tmPill, onlineMuteTraps_ ? ui::rgba(38, 28, 16, 238) : ui::rgba(12, 32, 30, 238), 10);
        canvas.strokeRect(tmPill, onlineMuteTraps_ ? kGold : kEmerald, 1, 10);
        const char* tmLbl = onlineMuteTraps_ ? tcgText("[L2] Traps: Silenciar") : tcgText("[L2] Traps: Auto (15s)");
        fonts.bold.drawTruncated(canvas, tmLbl,
                                 tmPill.x + std::max(10, (tmPill.w - fonts.bold.measure(tmLbl, 13)) / 2),
                                 fonts.bold.centeredY(tmPill.y, tmPill.h, 13),
                                 13, tmPill.w - 16, onlineMuteTraps_ ? kGold : kEmerald);

        hud.renderReconnectBanner(canvas, fonts, kW / 2, 74, tcgText("Reconectando oponente ("));
    }
    const int logRightEdge = (engine_.isPvpDuel() && !engine_.isGameOver())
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
    if (autoPassReady) {
        const float pulse = 0.5f + 0.5f * std::sin(nowSec * 6.0f);
        canvas.fillRect({L.endTurnBtn.x - 4, L.endTurnBtn.y - 4, L.endTurnBtn.w + 8, L.endTurnBtn.h + 8},
                        ui::withAlpha(kGold, static_cast<uint8_t>(40 + pulse * 48)), 14);
    }
    const std::string endLbl = waitingOppTrap
                                   ? std::string(tcgText("Aguardando oponente..."))
                                   : autoPassReady
                                         ? tcgText("Sem Ações — Passar Turno [X/R1]")
                                         : (myTurn ? std::string(tcgText("Encerrar Turno [R1]")) : opponentTurn);
    drawButton(canvas, fonts, L.endTurnBtn,
               (kExpandedArena && myTurn && !waitingOppTrap)
                   ? (engine_.stage() == TurnStage::Main
                          ? tcgText("Entrar em combate")
                          : engine_.stage() == TurnStage::Combat ? tcgText("Ir para finalização") : tcgText("Encerrar turno"))
                   : endLbl,
               myTurn && !waitingOppTrap,
               autoPassReady ? kGold : kEmerald, !myTurn || waitingOppTrap, autoPassReady ? 14 : 15);

    // 8. COMPACT PLAYER PV & FREE FIELD ENERGY RESERVE STRIP (integrated inside lower playmat)
    const int plyShakeX = (pvShakeSec_[static_cast<size_t>(myIdx)] > 0.0f) ? static_cast<int>(std::sin(nowSec * 68.0f) * 6.0f) : 0;
    if (kExpandedArena) {
        auto bar = L.plyPvBox;
        bar.x += plyShakeX;
        drawClothStatus(hum, bar, kEmerald, false);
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
                drawElementHexBadge(canvas, fonts, resX + 14 + static_cast<int>(i) * 30, L.plyBar.y + 37, 11,
                                    hum.freeEnergies[i].element, "", hum.freeEnergies[i].spent);
            }
        }
        const std::string energyTurnStr = tcgText("Energia/Turno: ") + std::to_string(engine_.canPlayEnergyThisTurn(myIdx) ? 1 : 0) + "/1";
        fonts.semibold.draw(canvas, energyTurnStr,
                            L.plyBar.x + L.plyBar.w - 16 - fonts.semibold.measure(energyTurnStr, 14),
                            fonts.semibold.centeredY(L.plyBar.y, L.plyBar.h, 14), 14,
                            engine_.canPlayEnergyThisTurn(myIdx) ? kGold : kTextDim);

    }
    // 9. FLOATING PLAYER HAND (Zero opaque dock! Tucks smoothly during Board/Target modes)
    if (!kExpandedArena || (duelMode_ == DuelInputMode::BrowseHand && (myTurn || !engine_.isPvpDuel() ? myTurn : true))) {
        canvas.setClip({0, 0, kExpandedArena ? kW : L.sidebar.x, L.bottomHud.y});
        const int hc = static_cast<int>(hum.hand.size());
        const bool tucked = (duelMode_ != DuelInputMode::BrowseHand) || (kExpandedArena && !myTurn && !engine_.isPvpDuel());
        const int topHandIdx = (duelHoverKind_ == DuelHoverKind::HandCard && duelHoverSlot_ >= 0 && duelHoverSlot_ < hc)
                                   ? duelHoverSlot_
                                   : ((duelMode_ == DuelInputMode::BrowseHand && duelHandIdx_ >= 0 && duelHandIdx_ < hc)
                                          ? duelHandIdx_
                                          : -1);
        auto isHandCardInFlight = [&](int idx) {
            for (const auto& a : duelAnims_) {
                if (a.kind == DuelAnimKind::DrawFlight && a.playerIdx == myIdx &&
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
                const bool playable = engine_.canPlayCardFromHand(myIdx, i);
                TcgCardRenderOptions o{};
                o.foil = inst.foil;
                o.fullArt = inst.fullArt;
                o.compact = true;
                if (kExpandedArena) engine_.effectiveCost(myIdx, *def, &o.handElementCost, &o.handAnyCost);
                o.dimmed = (myTurn && !playable);
                canvas.fillRect({r.x + 4, r.y + 8, r.w, r.h}, ui::rgba(0, 0, 0, 125), 12);
                drawTcgCard(canvas, fonts, cat, *def, r, nowSec, o);
                if (playable && myTurn) {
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
                    o.focused = true;
                    canvas.fillRect({r.x + 6, r.y + 12, r.w, r.h}, ui::rgba(0, 0, 0, 155), 13);
                    drawTcgCard(canvas, fonts, cat, *def, r, nowSec, o);
                    if (playable && myTurn) {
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
            const int step = std::min(31, 314 / std::max(1, int(reserve.size())));
            const auto [dx, dy] = kExpandedArena && a.reserveDestination ?
                                    std::pair<float,float>{float(807 + std::max(0, a.dstSlot) * step),
                                        float((a.dstPlayerIdx == myIdx ? L.plyPvBox : L.oppPvBox).y + 16)} :
                                  (!a.reserveDestination && a.dstSlot >= 0 && a.dstSlot < 4)
                                      ? slotCenter(a.dstPlayerIdx, a.dstSlot)
                                      : std::pair<float, float>{static_cast<float>(kExpandedArena ? 807 : (a.dstPlayerIdx == myIdx ? 520 : 1080)),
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
        if (duelMode_ == DuelInputMode::BrowseBoard && engine_.canActivateCreatureAbility(myIdx, duelBoardSlot_))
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
        if (myTurn) {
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
    const int myIdx = duelMyPlayerIdx();
    const int oppIdx = 1 - myIdx;
    const bool won = (engine_.winner() == myIdx);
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
        fonts.semibold.drawTruncated(canvas, engine_.player(oppIdx).name, x, panel.y + 171, 27, 394, kTextPrimary);
        fonts.regular.draw(canvas, std::to_string(st.turnsPlayed) + (st.turnsPlayed == 1 ? tcgText(" turno") : tcgText(" turnos")),
                           x, panel.y + 237, 25, kTextPrimary);
        if (isPracticeMatch_) {
            fonts.bold.draw(canvas, tcgText("Prática · 0 Gold"), x, panel.y + 303, 25, kBorderFocus);
        } else if (engine_.isPvpDuel()) {
            if (won) {
                if (!onlineMatchId_.empty() && !onlineSettleDone_) {
                    fonts.bold.draw(canvas, tcgText("Confirmando +4 Gold..."), x, panel.y + 303, 24, kGold);
                } else if (duelGoldAwarded_ > 0) {
                    fonts.bold.draw(canvas, "+" + std::to_string(duelGoldAwarded_) + tcgText(" Gold"), x, panel.y + 303, 27, kGold);
                } else if (!onlineMatchId_.empty()) {
                    fonts.bold.draw(canvas, tcgText("Casual Online · 0 Gold"), x, panel.y + 303, 24, kBorderFocus);
                } else {
                    fonts.bold.draw(canvas, tcgText("Duelo Online Casual"), x, panel.y + 303, 24, kEmerald);
                }
            } else {
                fonts.bold.draw(canvas, tcgText("Duelo Online Casual"), x, panel.y + 303, 24, kTextSec);
            }
        } else if (won && duelGoldAwarded_ > 0) {
            const int reward = duelGoldAwarded_;
            fonts.bold.draw(canvas, "+" + std::to_string(reward) + tcgText(" Gold"), x, panel.y + 303, 27, kGold);
        }
        const char* pvpRemLbl = onlineMyRematch_
                                    ? tcgText("Aguardando...")
                                    : (onlineOppRematch_ ? tcgText("Aceitar Revanche!") : tcgText("Revanche"));
        drawButton(canvas, fonts, resultButton(0),
                   engine_.isPvpDuel() ? pvpRemLbl : tcgText("Revanche"),
                   duelResultIdx_ == 0, onlineOppRematch_ ? kGold : kEmerald, onlineMyRematch_, 19);
        drawButton(canvas, fonts, resultButton(1),
                   engine_.isPvpDuel() ? tcgText("Lobby Online") : tcgText("Menu TCG"),
                   duelResultIdx_ == 1, kGold, false, 20);
        return;
    }
    canvas.fillRect({0, 0, kW, kH}, ui::rgba(4, 8, 18, 196));

    const ui::Rect box{kW / 2 - 340, 260, 680, 460};
    canvas.fillRect(box, kExpandedArena ? ui::rgba(12, 21, 32, 210) : kPanel, 24);
    canvas.strokeRect(box, won ? kGold : kDanger, 3, 24);

    const char* title = won ? tcgText("VITÓRIA NO DUELO!") : tcgText("DERROTA NO DUELO");
    fonts.bold.draw(canvas, title, box.x + (box.w - fonts.bold.measure(title, 36)) / 2, box.y + 38, 36,
                    won ? kGold : kDanger);

    if (isPracticeMatch_) {
        const char* prac = tcgText("Prática · 0 Gold");
        fonts.bold.draw(canvas, prac, box.x + (box.w - fonts.bold.measure(prac, 20)) / 2, box.y + 96, 20, kBorderFocus);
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
               engine_.isPvpDuel() ? tcgText("Lobby Online") : tcgText("Revanche"),
               duelResultIdx_ == 0, kEmerald, false, 20);
    drawButton(canvas, fonts, {kW / 2 + 20, 620, 230, 58}, tcgText("Menu TCG"), duelResultIdx_ == 1, kBorderFocus, false, 20);
}

void TcgUi::renderDuelInspector(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const {
    const DuelLayout L;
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
                              ? tcgText("Invocação grátis. Requer 1+ Energia para atacar.")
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

    if (screen_ == TcgScreen::Album || screen_ == TcgScreen::DeckBuilder) return;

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
    labels.acceptBtn = tcgText("[×] ACEITAR!");
    labels.readyBtn = tcgText("PRONTO!");
    labels.declineBtn = tcgText("[○] RECUSAR");
    onlineReadyOverlay_.renderModal(canvas, fonts, nowSec, labels, kW, kH);
}

} // namespace xc::loft::tcg
