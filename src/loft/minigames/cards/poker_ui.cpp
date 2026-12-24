// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/cards/poker_ui.h"
#include "loft/loft_text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <random>
#include <cstddef>
#include <string>
#include <vector>

#include "loft/loft_renderer.h"
#include "loft/minigames/cards/card_assets.h"
#include "platform/platform.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"

namespace xc::loft::cards {
namespace {

constexpr ui::Color kTextPrimary = ui::rgba(248, 250, 252);
constexpr ui::Color kTextSecondary = ui::rgba(203, 213, 225);
constexpr ui::Color kTextDim = ui::rgba(148, 163, 184);
constexpr ui::Color kGold = ui::rgba(250, 204, 21);
constexpr ui::Color kGoldBg = ui::rgba(250, 204, 21, 34);
constexpr ui::Color kGoldBorder = ui::rgba(250, 204, 21, 175);
constexpr ui::Color kEmerald = ui::rgba(16, 185, 129);
constexpr ui::Color kEmeraldBg = ui::rgba(16, 185, 129, 38);
constexpr ui::Color kEmeraldBorder = ui::rgba(16, 185, 129, 185);
constexpr ui::Color kBlue = ui::rgba(59, 130, 246);
constexpr ui::Color kDanger = ui::rgba(239, 68, 68);
constexpr ui::Color kBorderMuted = ui::rgba(71, 85, 105, 190);
constexpr ui::Color kScrim = ui::rgba(6, 10, 18, 176);

std::string formatChips(int value) {
    bool neg = value < 0;
    uint64_t v = static_cast<uint64_t>(neg ? -static_cast<int64_t>(value) : static_cast<int64_t>(value));
    std::string raw = std::to_string(v);
    std::string out;
    int cnt = 0;
    for (int i = static_cast<int>(raw.size()) - 1; i >= 0; --i) {
        if (cnt > 0 && (cnt % 3) == 0) out.push_back('.');
        out.push_back(raw[static_cast<std::size_t>(i)]);
        ++cnt;
    }
    std::reverse(out.begin(), out.end());
    return neg ? ("-" + out) : out;
}

bool pointInRect(int x, int y, ui::Rect r) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

struct PokerTableBackdropCache {
    std::mutex mu;
    int boxW = 0, boxH = 0;
    int trRelX = 0, trRelY = 0, trW = 0, trH = 0;
    std::shared_ptr<ui::Image> img;
};

PokerTableBackdropCache& pokerTableBackdropCache() {
    static PokerTableBackdropCache s;
    return s;
}

std::shared_ptr<const ui::Image> getCachedPokerTableBackdrop(ui::Rect box, ui::Rect tr) {
    auto& cache = pokerTableBackdropCache();
    const int relX = tr.x - box.x;
    const int relY = tr.y - box.y;
    std::lock_guard<std::mutex> lock(cache.mu);
    if (cache.img && cache.img->w == box.w && cache.img->h == box.h &&
        cache.trRelX == relX && cache.trRelY == relY &&
        cache.trW == tr.w && cache.trH == tr.h && !cache.img->px.empty()) {
        return cache.img;
    }

    ui::Canvas bg(box.w, box.h, ui::rgba(12, 9, 8, 255));
    const ui::Rect localBox{0, 0, box.w, box.h};
    if (auto woodBg = getCardAssetScaled("poker/table_backdrop.png", box.w, box.h)) {
        bg.drawImage(*woodBg, 0, 0, 255, 0);
        bg.fillRect(localBox, ui::rgba(10, 8, 7, 76), 0);
    } else {
        bg.gradientV(localBox, ui::rgba(22, 15, 11, 255), ui::rgba(12, 9, 8, 255));
    }
    bg.gradientV({0, 0, box.w, 96}, ui::rgba(6, 5, 4, 138), ui::rgba(6, 5, 4, 0));
    bg.gradientV({0, box.h - 170, box.w, 170}, ui::rgba(6, 5, 4, 0), ui::rgba(6, 5, 4, 156));

    // Luxury Padded Oxblood/Mahogany Leather Rail + Brass Studs + Woven Emerald Baize Felt
    const ui::Rect ltr{relX, relY, tr.w, tr.h};
    bg.fillRect({ltr.x - 16, ltr.y - 10, ltr.w + 32, ltr.h + 32}, ui::rgba(0, 0, 0, 175), 240);
    bg.fillRect({ltr.x - 4, ltr.y - 4, ltr.w + 8, ltr.h + 8}, ui::rgba(44, 22, 14), 234);
    bg.fillRect(ltr, ui::rgba(82, 42, 24), 230);
    bg.strokeRect({ltr.x + 6, ltr.y + 6, ltr.w - 12, ltr.h - 12}, ui::rgba(46, 24, 14, 210), 2, 224);

    const ui::Rect felt{ltr.x + 24, ltr.y + 24, ltr.w - 48, ltr.h - 48};
    if (auto feltImg = getCardAssetScaled("poker/felt_mat.png", felt.w, felt.h)) {
        bg.drawImage(*feltImg, felt.x, felt.y, 255, 206);
    } else {
        bg.fillRect(felt, ui::rgba(14, 78, 54), 206);
    }
    bg.strokeRect(felt, ui::rgba(12, 32, 22, 235), 3, 206);

    for (int sIdx = 0; sIdx < 5; ++sIdx) {
        const float studX = static_cast<float>(ltr.x + 280 + sIdx * ((ltr.w - 560) / 4));
        for (float studY : {static_cast<float>(ltr.y + 12), static_cast<float>(ltr.y + ltr.h - 12)}) {
            bg.fillCircle(studX + 1.0f, studY + 1.0f, 3.2f, ui::rgba(20, 10, 6, 190));
            bg.fillCircle(studX, studY, 3.0f, ui::rgba(236, 194, 96));
            bg.fillCircle(studX - 0.8f, studY - 0.8f, 1.2f, ui::rgba(255, 245, 205));
        }
    }

    auto out = std::make_shared<ui::Image>();
    out->w = box.w;
    out->h = box.h;
    out->opaque = true;
    out->px.assign(bg.data(), bg.data() + static_cast<size_t>(box.w) * static_cast<size_t>(box.h));
    cache.boxW = box.w;
    cache.boxH = box.h;
    cache.trRelX = relX;
    cache.trRelY = relY;
    cache.trW = tr.w;
    cache.trH = tr.h;
    cache.img = out;
    return out;
}

void fillTriangleScan(ui::Canvas& c, int x0, int y0, int x1, int y1, int x2, int y2, ui::Color col) {
    if (y0 > y1) { std::swap(x0, x1); std::swap(y0, y1); }
    if (y0 > y2) { std::swap(x0, x2); std::swap(y0, y2); }
    if (y1 > y2) { std::swap(x1, x2); std::swap(y1, y2); }
    if (y0 == y2) return;

    for (int y = y0; y <= y2; ++y) {
        const bool secondHalf = (y > y1) || (y1 == y0);
        const int segH = secondHalf ? (y2 - y1) : (y1 - y0);
        const float alpha = static_cast<float>(y - y0) / static_cast<float>(std::max(1, y2 - y0));
        const float beta = secondHalf
                               ? static_cast<float>(y - y1) / static_cast<float>(std::max(1, segH))
                               : static_cast<float>(y - y0) / static_cast<float>(std::max(1, segH));
        int ax = x0 + static_cast<int>(std::lround(static_cast<float>(x2 - x0) * alpha));
        int bx = secondHalf
                     ? (x1 + static_cast<int>(std::lround(static_cast<float>(x2 - x1) * beta)))
                     : (x0 + static_cast<int>(std::lround(static_cast<float>(x1 - x0) * beta)));
        if (ax > bx) std::swap(ax, bx);
        c.fillRect({ax, y, std::max(1, bx - ax + 1), 1}, col);
    }
}

void drawSuitIcon(ui::Canvas& c, PokerSuit suit, int cx, int cy, int halfSize, ui::Color col) {
    const int s = std::max(4, halfSize);
    switch (suit) {
        case PokerSuit::Diamonds:
            fillTriangleScan(c, cx, cy - s, cx - s, cy, cx + s, cy, col);
            fillTriangleScan(c, cx - s, cy, cx + s, cy, cx, cy + s, col);
            break;

        case PokerSuit::Hearts: {
            const float r = static_cast<float>(s) * 0.48f;
            const float ox = static_cast<float>(s) * 0.42f;
            const float oy = static_cast<float>(cy) - static_cast<float>(s) * 0.22f;
            c.fillCircle(static_cast<float>(cx) - ox, oy, r, col);
            c.fillCircle(static_cast<float>(cx) + ox, oy, r, col);
            fillTriangleScan(c,
                             cx - static_cast<int>(std::lround(static_cast<float>(s) * 0.90f)),
                             cy - static_cast<int>(std::lround(static_cast<float>(s) * 0.10f)),
                             cx + static_cast<int>(std::lround(static_cast<float>(s) * 0.90f)),
                             cy - static_cast<int>(std::lround(static_cast<float>(s) * 0.10f)),
                             cx, cy + s, col);
            break;
        }

        case PokerSuit::Spades: {
            const float r = static_cast<float>(s) * 0.44f;
            const float ox = static_cast<float>(s) * 0.42f;
            const float oy = static_cast<float>(cy) + static_cast<float>(s) * 0.18f;
            fillTriangleScan(c,
                             cx, cy - s,
                             cx - static_cast<int>(std::lround(static_cast<float>(s) * 0.88f)),
                             cy + static_cast<int>(std::lround(static_cast<float>(s) * 0.15f)),
                             cx + static_cast<int>(std::lround(static_cast<float>(s) * 0.88f)),
                             cy + static_cast<int>(std::lround(static_cast<float>(s) * 0.15f)),
                             col);
            c.fillCircle(static_cast<float>(cx) - ox, oy, r, col);
            c.fillCircle(static_cast<float>(cx) + ox, oy, r, col);
            // Stem
            fillTriangleScan(c, cx, cy + s / 8, cx - s / 3, cy + s, cx + s / 3, cy + s, col);
            break;
        }

        case PokerSuit::Clubs: {
            const float r = static_cast<float>(s) * 0.42f;
            const float ox = static_cast<float>(s) * 0.44f;
            const float topY = static_cast<float>(cy) - static_cast<float>(s) * 0.36f;
            const float sideY = static_cast<float>(cy) + static_cast<float>(s) * 0.18f;
            c.fillCircle(static_cast<float>(cx), topY, r, col);
            c.fillCircle(static_cast<float>(cx) - ox, sideY, r, col);
            c.fillCircle(static_cast<float>(cx) + ox, sideY, r, col);
            c.fillCircle(static_cast<float>(cx), static_cast<float>(cy), r * 0.55f, col);
            fillTriangleScan(c, cx, cy + s / 8, cx - s / 3, cy + s, cx + s / 3, cy + s, col);
            break;
        }
    }
}

void drawPokerCardFace(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect r, const PokerCard& card, bool dimmed) {
    const int rad = (r.w >= 70) ? 10 : 7;
    c.fillRect({r.x + 3, r.y + 6, r.w, r.h}, ui::rgba(0, 0, 0, 145), rad);
    // Warm ivory-linen card stock + subtle inner gold/parchment frame
    c.fillRect(r, ui::rgba(251, 249, 242), rad);
    c.strokeRect(r, ui::rgba(196, 188, 168), 1, rad);
    if (r.w >= 70) {
        c.strokeRect({r.x + 4, r.y + 4, r.w - 8, r.h - 8}, ui::rgba(218, 198, 156, 110), 1, rad - 2);
    }

    const bool red = (card.suit == PokerSuit::Hearts || card.suit == PokerSuit::Diamonds);
    const ui::Color ink = red ? ui::rgba(208, 32, 38) : ui::rgba(20, 28, 44);
    const std::string rank = card.rankStr();

    const int cornerPx = (r.w >= 86) ? 19 : ((r.w >= 68) ? 16 : 13);
    const int padX = (r.w >= 70) ? 7 : 5;
    const int padY = (r.w >= 70) ? 5 : 3;

    // Illustrated Royal Court portrait (J / Q / K) in the center box!
    const bool isCourt = (card.rank == PokerRank::Jack || card.rank == PokerRank::Queen || card.rank == PokerRank::King);
    if (isCourt && r.w >= 64) {
        const char* courtAsset = (card.rank == PokerRank::Jack) ? "poker/court_jack.png"
                               : (card.rank == PokerRank::Queen ? "poker/court_queen.png" : "poker/court_king.png");
        const int insetX = (r.w >= 86) ? 20 : 16;
        const int insetY = (r.w >= 86) ? 16 : 13;
        ui::Rect artR{r.x + insetX, r.y + insetY, std::max(16, r.w - insetX * 2), std::max(20, r.h - insetY * 2)};
        if (!drawCardSpriteFit(c, courtAsset, artR, 255)) {
            drawSuitIcon(c, card.suit, r.x + r.w / 2, r.y + r.h / 2, 14, ink);
        }
        c.strokeRect(artR, ui::rgba(182, 142, 54, 190), 1, 3);
    } else if (card.rank == PokerRank::Ace && r.w >= 68) {
        // Ornate golden medallion framing oversized Ace pip
        const float acx = static_cast<float>(r.x + r.w / 2);
        const float acy = static_cast<float>(r.y + r.h / 2 + 2);
        const float ar = static_cast<float>(std::min(r.w, r.h)) * 0.27f;
        c.fillCircle(acx, acy, ar + 3.0f, ui::rgba(232, 192, 92, 65));
        c.fillCircle(acx, acy, ar, ui::rgba(251, 249, 242));
        drawSuitIcon(c, card.suit, static_cast<int>(acx), static_cast<int>(acy), (r.w >= 86) ? 20 : 15, ink);
    } else {
        const int centerSz = (r.w >= 86) ? 18 : ((r.w >= 68) ? 14 : 10);
        drawSuitIcon(c, card.suit, r.x + r.w / 2, r.y + r.h / 2 + ((r.w >= 68) ? 3 : 5), centerSz, ink);
    }

    // Top-left index
    fonts.bold.draw(c, rank, r.x + padX, r.y + padY, cornerPx, ink);
    const int miniSuit = (r.w >= 86) ? 6 : 4;
    drawSuitIcon(c, card.suit, r.x + padX + std::max(5, fonts.bold.measure(rank, cornerPx) / 2),
                 r.y + padY + cornerPx + miniSuit + 2, miniSuit, ink);

    // Bottom-right mirrored index on medium/large cards
    if (r.w >= 68) {
        const int rw = fonts.bold.measure(rank, cornerPx);
        const int bx = r.x + r.w - padX - rw;
        const int by = r.y + r.h - padY - cornerPx;
        fonts.bold.draw(c, rank, bx, by, cornerPx, ink);
        drawSuitIcon(c, card.suit, bx + rw / 2, by - miniSuit - 3, miniSuit, ink);
    }

    if (dimmed) {
        c.fillRect(r, ui::rgba(10, 15, 25, 138), rad);
    }
}

void drawPokerCardBack(ui::Canvas& c, ui::Rect r, bool dimmed, int stackLayers = 0) {
    const int rad = (r.w >= 70) ? 9 : 6;
    for (int s = stackLayers; s >= 1; --s) {
        ui::Rect layer{r.x - s * 2, r.y + s * 2, r.w, r.h};
        c.fillRect(layer, (s % 2 == 0) ? ui::rgba(226, 220, 204) : ui::rgba(168, 158, 138), rad);
        c.strokeRect(layer, ui::rgba(20, 24, 34, 175), 1, rad);
    }
    c.fillRect({r.x + 2, r.y + 5, r.w, r.h}, ui::rgba(0, 0, 0, 135), rad);
    if (auto backImg = getCardAssetScaled("poker/card_back.png", r.w, r.h)) {
        c.drawImage(*backImg, r.x, r.y, 255, rad);
        c.strokeRect(r, ui::rgba(238, 224, 186, 220), 1, rad);
    } else {
        c.fillRect(r, ui::rgba(248, 250, 252), rad);
        ui::Rect inner{r.x + 4, r.y + 4, std::max(4, r.w - 8), std::max(4, r.h - 8)};
        c.fillRect(inner, ui::rgba(30, 41, 59), std::max(3, rad - 2));
        c.strokeRect(inner, ui::rgba(220, 38, 38, 190), 2, std::max(3, rad - 2));
    }
    if (dimmed) {
        c.fillRect(r, ui::rgba(8, 12, 20, 148), rad);
    }
}

struct PokerLayout {
    ui::Rect box;
    ui::Rect tableRect;
    ui::Rect deckShoe;
    std::array<ui::Rect, 5> communityCards;

    // Contextual direct triggers (when waiting for human & drawer closed)
    ui::Rect foldBtn;
    ui::Rect checkCallBtn;
    ui::Rect betRaiseBtn;

    // Tactile Chip Tray Drawer ("Gaveta de Fichas") controls
    ui::Rect drawerTray;
    ui::Rect minusBtn;
    ui::Rect readoutBox;
    ui::Rect plusBtn;
    ui::Rect presetMinBtn;
    ui::Rect presetHalfPotBtn;
    ui::Rect presetPotBtn;
    ui::Rect presetAllInBtn;
    ui::Rect confirmBetBtn;
    ui::Rect closeDrawerBtn;

    // End-of-hand / match-over controls
    ui::Rect nextHandBtn;
    ui::Rect exitBtn;

    // Top-right diegetic corner controls
    ui::Rect newMatchBtn;
    ui::Rect exitCornerBtn;

    bool corners;
    explicit PokerLayout(int cw, int ch, bool compact43 = false, bool dualScreen = false, bool casual = false) : corners(casual) {
        if (compact43 && cw >= 1920) {
            box = {240, 0, 1440, ch};
        } else {
            box = {0, 0, cw, ch};
        }

        const int tw = compact43 ? std::min(dualScreen ? 1140 : 1080, box.w - (dualScreen ? 280 : 340))
                                 : std::min(1700, box.w - 180);
        const int th = (compact43 && dualScreen) ? 682 : (compact43 ? 564 : 572);
        tableRect = {box.x + (box.w - tw) / 2, compact43 ? 190 : 176, tw, th};


        if (casual) {
            tableRect = {box.x + 24, 108, box.w - 48, dualScreen ? ch - 138 : 636};
        }
        const int tableCy = tableRect.y + tableRect.h / 2 - (casual && !dualScreen ? 24 : 0);
        const int ccW = compact43 ? (dualScreen ? 162 : 132) : 164;
        const int ccH = ccW * 7 / 5;
        const int ccGap = 12;
        const int shoeW = compact43 ? 98 : 116;
        const int shoeH = compact43 ? 138 : 162;
        const int shoeGap = compact43 ? 22 : 34;
        const int ccCardsW = 5 * ccW + 4 * ccGap;
        const int centerGroupW = shoeW + shoeGap + ccCardsW;
        const int ccStartX = box.x + (box.w - centerGroupW) / 2 + shoeW + shoeGap;
        const int ccY = tableCy - ccH / 2;
        deckShoe = {ccStartX - shoeW - shoeGap, tableCy - shoeH / 2, shoeW, shoeH};
        for (int i = 0; i < 5; ++i) {
            communityCards[static_cast<std::size_t>(i)] = {ccStartX + i * (ccW + ccGap), ccY, ccW, ccH};
        }

        // Symmetrical floating contextual triggers centered at cx = box.x + box.w / 2
        const int trigSpan = 300 + 24 + 340 + 24 + 300; // 988
        const int trigX0 = box.x + (box.w - trigSpan) / 2;
        foldBtn = {trigX0, ch - 116, 300, 62};
        checkCallBtn = {trigX0 + 324, ch - 116, 340, 62};
        betRaiseBtn = {trigX0 + 688, ch - 116, 300, 62};

        // Carved mahogany Chip Tray Drawer ("Gaveta de Fichas") — sleek without footer clutter
        drawerTray = {box.x + box.w / 2 - 636, ch - 128, 1272, 86};
        const int dy = drawerTray.y + 19;
        minusBtn = {drawerTray.x + 86, dy, 46, 48};
        readoutBox = {drawerTray.x + 138, dy, 148, 48};
        plusBtn = {drawerTray.x + 292, dy, 46, 48};
        presetMinBtn = {drawerTray.x + 358, dy, 114, 48};
        presetHalfPotBtn = {drawerTray.x + 480, dy, 134, 48};
        presetPotBtn = {drawerTray.x + 622, dy, 114, 48};
        presetAllInBtn = {drawerTray.x + 744, dy, 120, 48};
        confirmBetBtn = {drawerTray.x + 882, dy - 3, 246, 54};
        closeDrawerBtn = {drawerTray.x + 1136, dy - 3, 118, 54};

        nextHandBtn = {box.x + box.w / 2 - 316, ch - 116, 320, 62};
        exitBtn = {box.x + box.w / 2 + 24, ch - 116, 288, 62};

        newMatchBtn = {box.x + box.w - 352, 22, 196, 38};
        exitCornerBtn = {box.x + box.w - 144, 22, 114, 38};
    }

    ui::Rect seatPod(int seatIdx, int numSeats) const {
        if (corners) {
            const int w = box.w < 1600 ? 256 : 282;
            const int margin = box.w < 1600 ? 32 : 116;
            return {seatIdx == 1 || seatIdx == 2 ? box.x + margin : box.x + box.w - margin - w,
                    seatIdx == 2 || seatIdx == 3 ? tableRect.y - 50 : tableRect.y + tableRect.h - 104, w, 156};
        }
        const int sideY = tableRect.y + (tableRect.h - 156) / 2;
        const int topY = tableRect.y - 128;
        const int sideW = (box.w < 1600) ? 236 : 256;
        if (seatIdx == 0) {
            const int hW = (box.w < 1600) ? 580 : 642;
            return {box.x + (box.w - hW) / 2, tableRect.y + tableRect.h + 12, hW, 177};
        }
        if (numSeats <= 2) {
            return {box.x + (box.w - 340) / 2, topY, 340, 106};
        }
        if (numSeats == 3) {
            if (seatIdx == 1) return {box.x + 18, sideY, sideW, 156};
            return {box.x + box.w - sideW - 18, sideY, sideW, 156};
        }
        if (numSeats == 4) {
            switch (seatIdx) {
                case 1: return {box.x + 18, sideY, sideW, 156};
                case 2: return {box.x + (box.w - 336) / 2, topY, 336, 106};
                case 3: return {box.x + box.w - sideW - 18, sideY, sideW, 156};
            }
        }
        // 5 or 6 seats
        if (seatIdx == 1) return {box.x + 18, sideY, sideW, 156};
        if (seatIdx == numSeats - 1) return {box.x + box.w - sideW - 18, sideY, sideW, 156};
        const int topCount = std::max(1, numSeats - 3);
        const int topIdx = seatIdx - 2;
        const int podW = (box.w < 1600) ? 286 : 316;
        const int podGap = (box.w < 1600) ? 16 : 24;
        const int topSpan = topCount * podW + (topCount - 1) * podGap;
        const int topStartX = box.x + (box.w - topSpan) / 2;
        return {topStartX + topIdx * (podW + podGap), topY, podW, 106};
    }

    ui::Rect betChipPos(int seatIdx, int numSeats) const {
        const int cx = box.x + box.w / 2;
        const int cardsY = communityCards[0].y;
        if (corners) {
            const auto pod = seatPod(seatIdx, numSeats);
            return {pod.x < cx ? pod.x + pod.w + 24 : pod.x - 164,
                    pod.y + (pod.y < tableRect.y ? 113 : 10), 140, 34};
        }
        if (seatIdx == 0) return {cx - 70, tableRect.y + tableRect.h - 55, 140, 34};
        const auto pod = seatPod(seatIdx, numSeats);
        if (pod.y < tableRect.y)
            return {pod.x + pod.w / 2 - 70, tableRect.y + 47, 140, 34};
        const bool left = pod.x < cx;
        return {left ? deckShoe.x - 160 : communityCards.back().x + communityCards.back().w + 28,
                cardsY + 76, 140, 34};
    }
};

void drawStepperKey(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect r,
                    const std::string& symbol, bool enabled, bool focused) {
    const int rad = 12;
    c.fillRect({r.x + 2, r.y + 4, r.w, r.h}, ui::rgba(0, 0, 0, enabled ? 130 : 70), rad);
    if (enabled && focused) {
        c.fillRect({r.x - 2, r.y - 2, r.w + 4, r.h + 4}, ui::withAlpha(kGold, 72), rad + 2);
    }
    c.fillRect(r, !enabled ? ui::rgba(18, 16, 15, 130)
                           : (focused ? ui::rgba(46, 34, 16, 244) : ui::rgba(18, 14, 12, 226)), rad);
    c.strokeRect(r, !enabled ? ui::rgba(100, 116, 139, 90)
                             : (focused ? kGold : ui::rgba(217, 169, 78, 165)),
                 (enabled && focused) ? 2 : 1, rad);
    const int w = fonts.bold.measure(symbol, 22);
    fonts.bold.draw(c, symbol, r.x + (r.w - w) / 2, fonts.bold.centeredY(r.y, r.h, 22), 22,
                    !enabled ? ui::rgba(148, 163, 184, 125) : kGold);
}

} // namespace

namespace {

const char* checkLabel() {
    return loftContextText("Mesa (Poker)", "Mesa");
}

// Action tokens are part of the shared table snapshot. Translate only for display.
std::string actionLabel(std::string_view action) {
    std::string result;
    while (!action.empty()) {
        const auto space = action.find(' ');
        const auto token = action.substr(0, space);
        if (!result.empty()) result += ' ';
        if (token == "Check") result += checkLabel();
        else if (token == "Fold") result += loftText("Desistir");
        else if (token == "Call") result += loftText("Pagar");
        else if (token == "Bet") result += loftText("Apostar");
        else if (token == "Raise") result += loftText("Aumentar");
        else result += loftText(std::string(token));
        if (space == std::string_view::npos) break;
        action.remove_prefix(space + 1);
    }
    return result;
}

std::string pokerStatusText(const PokerEngine& engine, std::string text = {}) {
    if (text.empty()) text = engine.statusMessage();
    size_t start = 0;
    for (const auto& seat : engine.seats()) {
        if (text.starts_with(seat.displayName + " "))
            start = std::max(start, seat.displayName.size());
    }

    for (const char* prefix : {"Mesa encerrada.", "Mao #", "Voce venceu a mesa de Poker! (+",
                               "Empate no Pote Principal (", " deu Fold.", " deu Check.",
                               " foi All-In (", " foi All-In para ", " pagou All-In (", " pagou ",
                               " apostou ", " aumentou para ", " venceu o torneio!", " venceu +",
                               " venceu com ", " recebeu aposta nao paga."}) {
        const std::string_view token(prefix);
        // Older entries may refer to a player who has left this seat.
        if (!start && token.starts_with(' ')) {
            const auto pos = text.rfind(token);
            if (pos == std::string::npos) continue;
            start = pos;
        }
        if (!std::string_view(text).substr(start).starts_with(token)) continue;
        text.replace(start, token.size(), loftText(prefix));
        break;
    }
    for (const char* fragment : {" • Blinds ", " (todos desistiram).", "Carta Alta", "Um Par",
                                 "Dois Pares", "Trinca", "Sequencia", "Quadra", "Royal Flush", "Straight Flush", "Flush", "Full House"}) {
        if (const auto pos = text.find(fragment, start); pos != std::string::npos) {
            text.replace(pos, std::char_traits<char>::length(fragment), loftText(fragment));
            break;
        }
    }
    return text;
}

} // namespace

bool PokerUi::canAct() const {
    return engine_.isWaitingForHuman() && (!casual_ ||
           engine_.currentSeat() == engine_.tableConfig().localHumanSeatIndex);
}

bool PokerUi::watching() const {
    return casual_ && engine_.tableConfig().localHumanSeatIndex < 0;
}

bool PokerUi::setCasualView(const json::Value& view, std::function<void(PokerAction)> submit) {
    const int previous = casual_ ? engine_.tableConfig().localHumanSeatIndex : -1;
    if (!engine_.loadCasualView(view)) return false;
    for (int i=0; i<4; ++i) ranks_[i] = int(view["ranks"][i].asInt());
    const int local = engine_.tableConfig().localHumanSeatIndex;
    if (!casual_) chipHand_ = -1;
    if (!casual_ || previous != local) {
        audioHand_ = 0;
        audioBoardSize_ = 0;
        lastSyncedSeat_ = lastSyncedHand_ = -1;
        exitRequested_ = betDrawerOpen_ = exitSelected_ = false;
        bustedFocus_ = 0;
        dialog_ = previous >= 0 && local < 0 && !engine_.isMatchOver() &&
                  previous < engine_.numSeats() && engine_.seat(previous).eliminated
                    ? Dialog::Eliminated : Dialog::None;
    }
    stakesMode = view["stakes"].asBool();
    if (stakesMode && bustedOptions && !engine_.isMatchOver() && dialog_ != Dialog::Exit) {
        dialog_ = Dialog::BustedStakes;
    } else if (dialog_ == Dialog::BustedStakes && !bustedOptions) {
        dialog_ = Dialog::None;
    }
    started_ = casual_ = true;
    recording_ = false;
    submit_ = std::move(submit);
    rebuildAvatarCache();
    syncTurnDefaults();
    return true;
}

void PokerUi::clearCasualView() {
    if (!casual_) return;
    casual_ = started_ = exitRequested_ = betDrawerOpen_ = ready = false;
    stakesMode = bustedOptions = false;
    availableCashout = committedInPot = 0;
    pendingRebuys.fill(0);
    submit_ = {};
    onRequestRebuy = {};
    onBustedChoice = {};
    dialog_ = Dialog::None;
    bustedFocus_ = 0;
    nextHandSeconds = 0;
    spectators.clear();
    absent.fill(false);
    engine_ = PokerEngine{};
}

void PokerUi::requestExit() {
    if (!casual_ || watching() || engine_.isMatchOver()) {
        exitRequested_ = true;
        return;
    }
    dialog_ = Dialog::Exit;
    exitSelected_ = false;
}

static ui::Rect pokerDialogButton(int width, int height, bool exit, bool stakesExit = false) {
    const int y = stakesExit ? (height / 2 + 54) : (height / 2 + 12);
    return {width / 2 + (exit ? 12 : -256), y, 244, 62};
}

static ui::Rect pokerBustedButton(int width, int height, int idx) {
    const int bw = 200, gap = 16;
    const int startX = width / 2 - (3 * bw + 2 * gap) / 2;
    return {startX + idx * (bw + gap), height / 2 + 32, bw, 62};
}

bool PokerUi::dialogPointer(int x, int y, int width, int height) {
    if (dialog_ == Dialog::BustedStakes) {
        for (int i = 0; i < 3; ++i) {
            if (pointInRect(x, y, pokerBustedButton(width, height, i))) {
                bustedFocus_ = i;
                dialog_ = Dialog::None;
                if (auto cb = onBustedChoice) cb(i == 0 ? "rebuy" : (i == 1 ? "spectate" : "leave"));
                else if (i == 2) exitRequested_ = true;
                return true;
            }
        }
        return true;
    }
    const bool stakesExit = (dialog_ == Dialog::Exit && stakesMode);
    if (pointInRect(x, y, pokerDialogButton(width, height, true, stakesExit))) {
        exitRequested_ = true;
        dialog_ = Dialog::None;
    } else if (pointInRect(x, y, pokerDialogButton(width, height, false, stakesExit))) {
        dialog_ = Dialog::None;
    }
    return true;
}

void PokerUi::drawDialog(ui::Canvas& canvas, const ui::Fonts& fonts) const {
    const int w = canvas.width(), h = canvas.height();
    canvas.fillRect({0, 0, w, h}, ui::rgba(6, 5, 8, 190));

    auto drawSalonDialogFrame = [&](ui::Rect panel) {
        constexpr ui::Color kBrass = ui::rgba(225, 179, 91, 225);
        constexpr ui::Color kBrassSoft = ui::rgba(225, 179, 91, 130);
        const ui::Rect inner{panel.x + 12, panel.y + 12, panel.w - 24, panel.h - 24};
        canvas.fillRect({panel.x, panel.y + 10, panel.w, panel.h}, ui::rgba(0, 0, 0, 182), 24);
        if (auto wood = getCardAssetScaled("poker/table_backdrop.png", panel.w, panel.h)) {
            canvas.drawImage(*wood, panel.x, panel.y, 255, 24);
        } else {
            canvas.fillRect(panel, ui::rgba(62, 34, 21), 24);
        }
        canvas.fillRect(panel, ui::rgba(14, 7, 4, 88), 24);
        canvas.strokeRect(panel, kBrass, 2, 24);

        if (auto felt = getCardAssetScaled("poker/felt_mat.png", inner.w, inner.h)) {
            canvas.drawImage(*felt, inner.x, inner.y, 255, 16);
        } else {
            canvas.fillRect(inner, ui::rgba(17, 69, 48), 16);
        }
        canvas.fillRect(inner, ui::rgba(3, 14, 10, 132), 16);
        canvas.strokeRect(inner, kBrassSoft, 1, 16);
    };

    if (dialog_ == Dialog::BustedStakes) {
        const ui::Rect panel{w / 2 - 360, h / 2 - 134, 720, 272};
        drawSalonDialogFrame(panel);
        drawCardSpriteFit(canvas, "poker/chip_black.png", {panel.x + 34, panel.y + 30, 32, 32}, 230);
        drawCardSpriteFit(canvas, "poker/chip_black.png", {panel.x + panel.w - 66, panel.y + 30, 32, 32}, 230);
        const std::string title = loftText("Sem fichas na mesa");
        fonts.bold.draw(canvas, title, (w - fonts.bold.measure(title, 32)) / 2, panel.y + 30, 32, kGold);
        canvas.fillRect({panel.x + 48, panel.y + 76, panel.w - 96, 1}, ui::withAlpha(kGold, 110));
        const std::string sub = loftText("Escolha recomprar para a próxima mão, assistir ou sair.");
        const int sw = fonts.semibold.measure(sub, 19);
        fonts.semibold.drawTruncated(canvas, sub, panel.x + std::max(28, (panel.w - sw) / 2),
                                     panel.y + 92, 19, panel.w - 56, kTextSecondary);
        drawStepperKey(canvas, fonts, pokerBustedButton(w, h, 0), loftText("Recomprar"), true, bustedFocus_ == 0);
        drawStepperKey(canvas, fonts, pokerBustedButton(w, h, 1), loftText("Assistir"), true, bustedFocus_ == 1);
        drawStepperKey(canvas, fonts, pokerBustedButton(w, h, 2), loftText("Sair"), true, bustedFocus_ == 2);
        return;
    }
    const bool stakesExit = (dialog_ == Dialog::Exit && stakesMode);
    const ui::Rect panel = stakesExit
        ? ui::Rect{w / 2 - 356, h / 2 - 166, 712, 326}
        : ui::Rect{w / 2 - 304, h / 2 - 122, 608, 240};
    drawSalonDialogFrame(panel);
    const bool eliminated = dialog_ == Dialog::Eliminated;
    const auto title = loftText(eliminated ? "Eliminado"
                                : (stakesExit ? "Saída definitiva?" : "Sair da partida?"));
    fonts.bold.draw(canvas, title, (w - fonts.bold.measure(title, 32)) / 2, panel.y + 28, 32, stakesExit ? kGold : kTextPrimary);
    if (stakesExit) {
        const ui::Rect box{panel.x + 34, panel.y + 78, panel.w - 68, 122};
        canvas.fillRect(box, ui::rgba(6, 15, 13, 224), 14);
        canvas.strokeRect(box, ui::rgba(225, 179, 91, 130), 1, 14);
        const int tx = box.x + 22;
        const int tw = box.w - 204;
        const std::string availTxt = loftFormatText("Disponíveis (voltam à carteira): $%1", formatChips(availableCashout));
        const std::string potTxt = loftFormatText("Comprometidas no pote: $%1", formatChips(committedInPot));
        const std::string noteTxt = loftText("Apostas All-In continuam elegíveis ao pote.");
        fonts.semibold.drawTruncated(canvas, availTxt, tx, box.y + 16, 20, tw, kEmerald);
        fonts.semibold.drawTruncated(canvas, potTxt, tx, box.y + 50, 20, tw, kGold);
        fonts.semibold.drawTruncated(canvas, noteTxt, tx, box.y + 84, 16, tw, kTextDim);
        const ui::Rect chipRect{box.x + box.w - 172, box.y + 12, 156, box.h - 24};
        if (availableCashout > 0) {
            drawCasinoChipStackInRect(canvas, chipRect, availableCashout, 30);
        } else {
            drawCardSpriteFit(canvas, "poker/chip_black.png",
                              {chipRect.x + (chipRect.w - 32) / 2, chipRect.y + (chipRect.h - 32) / 2, 32, 32}, 190);
        }
    }
    drawStepperKey(canvas, fonts, pokerDialogButton(w, h, false, stakesExit),
                   loftText(eliminated ? "Assistir" : "Cancelar"), true, !exitSelected_);
    drawStepperKey(canvas, fonts, pokerDialogButton(w, h, true, stakesExit), loftText("Sair"), true, exitSelected_);
}

void PokerUi::setBetDrawerOpen(bool open) {
    if (!open) {
        betDrawerOpen_ = false;
        focusIdx_ = static_cast<int>(FocusTarget::BetRaise);
        return;
    }
    if (!canAct()) return;
    const LegalPokerActions la = engine_.legalActions(engine_.currentSeat());
    if (la.canBet || la.canRaise) {
        betDrawerOpen_ = true;
        raiseTarget_ = std::clamp(raiseTarget_, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
        focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
    }
}

void PokerUi::startRematchFromCurrentSeats() {
    const auto& seats = engine_.seats();
    const AvatarConfig av = seats.empty() ? AvatarConfig{} : seats[0].avatarConfig;
    const std::string name = seats.empty() ? loftText("Jogador") : seats[0].displayName;
    const uint32_t nextSeed = 0x504F4B52u ^
                              static_cast<uint32_t>(engine_.handNumber() * 977u) ^
                              (++rematchCounter_ * 0x9E3779B9u);
    startNewMatch(av, name, nextSeed);
}

void PokerUi::startNewMatch(const AvatarConfig& humanAvatar,
                            const std::string& humanName,
                            uint32_t seed) {
    clearCasualView();
    const uint32_t serverSeed = beginVerifiedMatch ? beginVerifiedMatch() : 0;
    recording_ = serverSeed != 0;
    humanActedInMatch_ = false;
    replayMoves_.clear();
    verifiedReward_ = 0;
    engine_.reseed(recording_ ? serverSeed : seed);
    engine_.startNewMatch(4, 1000, 10, 20, humanName, &humanAvatar);
    audioHand_ = 0;
    audioBoardSize_ = 0;
    started_ = true;
    exitRequested_ = false;
    betDrawerOpen_ = false;
    botThinkTimer_ = 0.0f;
    lastSyncedSeat_ = -1;
    lastSyncedHand_ = -1;
    lastSyncedStreet_ = PokerStreet::MatchOver;
    rebuildAvatarCache();
    syncTurnDefaults();
}

void PokerUi::recordAction(int seat, PokerAction action) {
    if (casual_) {
        if (canAct()) {
            if (auto cb = submit_) cb(action);
        }
        return;
    }
    if (engine_.submitAction(seat, action)) {
        if (recording_) {
            replayMoves_.push_back(action);
        }
        if (seat == 0 && !humanActedInMatch_) {
            humanActedInMatch_ = true;
            if (onFirstHumanAction) onFirstHumanAction();
        }
    }
}

void PokerUi::rebuildAvatarCache() {
    const int n = std::min<int>(engine_.numSeats(), static_cast<int>(seatAvatars_.size()));
    for (int i = 0; i < n; ++i) {
        if (cachedAvatars_[i].w > 0 && seatAvatars_[i] == engine_.seat(i).avatarConfig &&
            greyed_[i] == absent[i]) continue;
        greyed_[i] = absent[i];
        seatAvatars_[i] = engine_.seat(i).avatarConfig;
        cachedAvatars_[static_cast<std::size_t>(i)] =
            LoftRenderer::renderAvatarSprite(seatAvatars_[static_cast<std::size_t>(i)], Facing::Down, 64);
        if (greyed_[i]) {
            for (auto& px : cachedAvatars_[i].px) {
                const uint8_t tone = ((px & 255u) + ((px >> 8) & 255u) + ((px >> 16) & 255u)) / 3u;
                px = ui::rgba(tone, tone, tone, ui::alphaOf(px));
            }
        }
    }
}

void PokerUi::syncTurnDefaults() {
    if (engine_.isHandOver()) {
        betDrawerOpen_ = false;
        if (focusIdx_ != static_cast<int>(FocusTarget::NextHandOrMatch) &&
            focusIdx_ != static_cast<int>(FocusTarget::ExitToLoft)) {
            focusIdx_ = static_cast<int>(FocusTarget::NextHandOrMatch);
        }
        lastSyncedSeat_ = -1;
        lastSyncedHand_ = engine_.handNumber();
        lastSyncedStreet_ = engine_.street();
        return;
    }

    if (!canAct()) {
        lastSyncedSeat_ = -1;
        betDrawerOpen_ = false;
        return;
    }

    const int seat = engine_.currentSeat();
    const LegalPokerActions la = engine_.legalActions(seat);
    const bool turnChanged = (seat != lastSyncedSeat_) ||
                             (engine_.handNumber() != lastSyncedHand_) ||
                             (engine_.street() != lastSyncedStreet_);
    if (turnChanged) {
        lastSyncedSeat_ = seat;
        lastSyncedHand_ = engine_.handNumber();
        lastSyncedStreet_ = engine_.street();
        betDrawerOpen_ = false;
        raiseTarget_ = la.minBetOrRaiseTo;
        focusIdx_ = (la.canBet || la.canRaise || la.canAllIn)
                        ? static_cast<int>(FocusTarget::BetRaise)
                        : static_cast<int>(FocusTarget::CheckCall);
    } else if (la.canBet || la.canRaise) {
        raiseTarget_ = std::clamp(raiseTarget_, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
    } else {
        betDrawerOpen_ = false;
        raiseTarget_ = la.maxBetOrRaiseTo;
    }
}

void PokerUi::adjustRaiseTarget(int delta) {
    if (!canAct()) return;
    const LegalPokerActions la = engine_.legalActions(engine_.currentSeat());
    if (!la.canBet && !la.canRaise) return;
    raiseTarget_ = std::clamp(raiseTarget_ + delta, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
}

bool PokerUi::submitCurrentBetOrRaise() {
    if (!canAct()) return false;
    const int seat = engine_.currentSeat();
    const LegalPokerActions la = engine_.legalActions(seat);
    if (la.canBet) {
        const int amt = std::clamp(raiseTarget_, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
        betDrawerOpen_ = false;
        recordAction(seat, PokerAction{PokerActionType::Bet, amt});
        syncTurnDefaults();
        return true;
    }
    if (la.canRaise) {
        const int amt = std::clamp(raiseTarget_, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
        betDrawerOpen_ = false;
        recordAction(seat, PokerAction{PokerActionType::Raise, amt});
        syncTurnDefaults();
        return true;
    }
    if (la.canAllIn) {
        betDrawerOpen_ = false;
        recordAction(seat, PokerAction{PokerActionType::AllIn, 0});
        syncTurnDefaults();
        return true;
    }
    return false;
}

bool PokerUi::executeFocusedAction() {
    if (engine_.isHandOver()) {
        if (focusIdx_ == static_cast<int>(FocusTarget::ExitToLoft)) {
            requestExit();
            return true;
        }
        if (casual_) {
            if (!ready && !watching()) {
                if (auto cb = submit_) cb({PokerActionType::NextHand, 0});
            }
        } else if (engine_.isMatchOver()) {
            startRematchFromCurrentSeats();
        } else {
            if (engine_.startNextHand() && recording_) {
                replayMoves_.push_back({PokerActionType::NextHand, 0});
            }
            botThinkTimer_ = 0.0f;
            syncTurnDefaults();
        }
        return true;
    }

    if (!canAct()) {
        return false;
    }

    const int seat = engine_.currentSeat();
    const LegalPokerActions la = engine_.legalActions(seat);
    const auto target = static_cast<FocusTarget>(focusIdx_);

    switch (target) {
        case FocusTarget::Fold:
            if (la.canFold) {
                betDrawerOpen_ = false;
                recordAction(seat, PokerAction{PokerActionType::Fold, 0});
                syncTurnDefaults();
                return true;
            }
            break;

        case FocusTarget::CheckCall:
            if (la.canCheck) {
                betDrawerOpen_ = false;
                recordAction(seat, PokerAction{PokerActionType::Check, 0});
                syncTurnDefaults();
                return true;
            }
            if (la.canCall) {
                betDrawerOpen_ = false;
                recordAction(seat, PokerAction{PokerActionType::Call, 0});
                syncTurnDefaults();
                return true;
            }
            break;

        case FocusTarget::BetRaise:
            if (la.canBet || la.canRaise) {
                betDrawerOpen_ = true;
                raiseTarget_ = std::clamp(raiseTarget_, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
                focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
                return true;
            }
            if (la.canAllIn) {
                return submitCurrentBetOrRaise();
            }
            break;

        case FocusTarget::ConfirmBet:
            return submitCurrentBetOrRaise();

        case FocusTarget::CancelDrawer:
            betDrawerOpen_ = false;
            focusIdx_ = static_cast<int>(FocusTarget::BetRaise);
            return true;

        case FocusTarget::StepMinus:
            adjustRaiseTarget(-engine_.currentBigBlind());
            return true;

        case FocusTarget::StepPlus:
            adjustRaiseTarget(engine_.currentBigBlind());
            return true;

        case FocusTarget::PresetMin:
            if (la.canBet || la.canRaise) {
                raiseTarget_ = la.minBetOrRaiseTo;
                focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
            }
            return true;

        case FocusTarget::PresetHalfPot:
            if (la.canBet || la.canRaise) {
                const int sBet = engine_.seat(seat).currentBet;
                const int want = std::max(la.minBetOrRaiseTo,
                                          std::max(engine_.currentHighestBet(), sBet) +
                                              std::max(engine_.currentBigBlind(), engine_.potTotal() / 2));
                raiseTarget_ = std::clamp(want, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
                focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
            }
            return true;

        case FocusTarget::PresetPot:
            if (la.canBet || la.canRaise) {
                const int sBet = engine_.seat(seat).currentBet;
                const int want = std::max(la.minBetOrRaiseTo,
                                          std::max(engine_.currentHighestBet(), sBet) +
                                              std::max(engine_.currentBigBlind(), engine_.potTotal()));
                raiseTarget_ = std::clamp(want, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
                focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
            }
            return true;

        case FocusTarget::PresetAllIn:
            if (la.canBet || la.canRaise) {
                raiseTarget_ = la.maxBetOrRaiseTo;
                focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
            } else if (la.canAllIn) {
                return submitCurrentBetOrRaise();
            }
            return true;

        case FocusTarget::NextHandOrMatch:
        case FocusTarget::ExitToLoft:
            break;
    }

    return false;
}

media::CardAudioEvents PokerUi::takeAudioEvents() {
    if (!started_) return {};
    const int hand = engine_.handNumber();
    const size_t boardSize = engine_.communityCards().size();
    const bool dealt = hand != audioHand_;
    const bool placed = boardSize > (dealt ? 0 : audioBoardSize_);
    audioHand_ = hand;
    audioBoardSize_ = boardSize;
    return {.active = true, .draw = dealt, .place = placed};
}

void PokerUi::updatePotChips(float dt) {
    // Cosmetic randomness stays independent of the deck and bot decisions.
    // Avoid std::random_device (throws std::system_error on PS4 where /dev/urandom
    // is unavailable) and avoid thread_local TLS bloat for UI-thread-only state.
    static std::mt19937 rng{[]() {
        uint32_t seed = static_cast<uint32_t>(platform::nowUs());
        uint32_t randSeed = 0;
        if (platform::randomBytes(&randSeed, sizeof(randSeed))) seed ^= randSeed;
        return seed;
    }()};
    const bool newHand = chipHand_ != engine_.handNumber();
    if (newHand) {
        potChips_.clear();
        committed_.fill(0);
        chipHand_ = engine_.handNumber();
    }
    for (auto& chip : potChips_) chip.remaining = std::max(0.f, chip.remaining - dt);
    for (int seat = 0; seat < engine_.numSeats(); ++seat) {
        const int paid = engine_.seat(seat).totalCommittedThisHand;
        const int added = paid - committed_[seat];
        committed_[seat] = paid;
        if (added <= 0) continue;
        const auto parts = decomposeCasinoChips(added);
        int spawnIdx = 0;
        for (const auto& part : parts) {
            const int spawnCount = std::min(12, part.count);
            for (int j = 0; j < spawnCount; ++j, ++spawnIdx) {
                PotChip chip{seat, 0, 0, part.tierIndex, casual_ ? 0.33f + static_cast<float>(spawnIdx) * 0.035f : 0.f};
                // A few random candidates keep stacks spread out even on a busy table.
                int best = -1;
                for (int attempt = 0; attempt < 10; ++attempt) {
                    const int x = std::uniform_int_distribution<int>(-228, 228)(rng);
                    const int y = std::uniform_int_distribution<int>(-42, 42)(rng);
                    int distance = 44 * 44;
                    for (const auto& other : potChips_) {
                        const int dx = x - other.x, dy = y - other.y;
                        distance = std::min(distance, dx * dx + dy * dy);
                    }
                    if (distance > best) {
                        best = distance;
                        chip.x = x;
                        chip.y = y;
                    }
                    if (best == 44 * 44) break;
                }
                potChips_.push_back(chip);
            }
        }
    }
}

void PokerUi::update(float dtSeconds) {
    if (!started_) return;
    const float dt = std::max(0.f, dtSeconds);
    pulse_ = std::fmod(pulse_ + dt * 5.f, 6.283185f);
    updatePotChips(dt);
    if (cachedAvatars_[0].w == 0) rebuildAvatarCache();
    if (!casual_ && !engine_.isHandOver() && engine_.isWaitingForBot()) {
        botThinkTimer_ += std::max(0.0f, dtSeconds);
        while (botThinkTimer_ >= kBotStepIntervalSec && !engine_.isHandOver() && engine_.isWaitingForBot()) {
            botThinkTimer_ -= kBotStepIntervalSec;
            if (!engine_.stepBotTurn()) {
                break;
            }
        }
        syncTurnDefaults();
    } else {
        botThinkTimer_ = 0.0f;
        syncTurnDefaults();
    }
}

void PokerUi::handleInput(const ui::NavInput& nav) {
    if (!started_) return;

    if (dialog_ != Dialog::None) {
        if (dialog_ == Dialog::BustedStakes) {
            if (nav.left || nav.up) bustedFocus_ = (bustedFocus_ + 2) % 3;
            else if (nav.right || nav.down) bustedFocus_ = (bustedFocus_ + 1) % 3;
            else if (nav.accept) {
                dialog_ = Dialog::None;
                if (auto cb = onBustedChoice) cb(bustedFocus_ == 0 ? "rebuy" : (bustedFocus_ == 1 ? "spectate" : "leave"));
                else if (bustedFocus_ == 2) exitRequested_ = true;
            } else if (nav.back || nav.esc) {
                dialog_ = Dialog::None;
                if (auto cb = onBustedChoice) cb("leave");
                else exitRequested_ = true;
            }
            return;
        }
        if (nav.back || nav.esc) dialog_ = Dialog::None;
        else if (nav.left || nav.right || nav.up || nav.down) exitSelected_ = !exitSelected_;
        else if (nav.accept) {
            exitRequested_ = exitSelected_;
            dialog_ = Dialog::None;
        }
        return;
    }
    if (stakesMode && !watching() && !engine_.isMatchOver() && (nav.options || nav.r3) && !betDrawerOpen_ && onRequestRebuy) {
        onRequestRebuy();
        return;
    }
    if (nav.back || nav.esc) {
        if (betDrawerOpen_) {
            betDrawerOpen_ = false;
            focusIdx_ = static_cast<int>(FocusTarget::BetRaise);
            return;
        }
        requestExit();
        return;
    }

    if (watching()) return;
    if (!casual_ && (nav.options || nav.r3)) {
        startRematchFromCurrentSeats();
        return;
    }

    if (engine_.isHandOver()) {
        if (!casual_ && nav.triangle) {
            startRematchFromCurrentSeats();
            return;
        }
        if (nav.left || nav.right || nav.up || nav.down) {
            focusIdx_ = (focusIdx_ == static_cast<int>(FocusTarget::NextHandOrMatch))
                            ? static_cast<int>(FocusTarget::ExitToLoft)
                            : static_cast<int>(FocusTarget::NextHandOrMatch);
        } else if (nav.accept) {
            executeFocusedAction();
        }
        return;
    }

    // Allow speeding up bot wait with accept when bots are thinking
    if (!canAct()) {
        if (nav.accept && engine_.isWaitingForBot()) {
            botThinkTimer_ = kBotStepIntervalSec;
            update(0.0f);
        }
        return;
    }

    syncTurnDefaults();
    const int seat = engine_.currentSeat();
    const LegalPokerActions la = engine_.legalActions(seat);

    // Direct RDR2 / Prominence face-button actions: [Square] = Check/Call, [Triangle] = Fold
    if (nav.square) {
        betDrawerOpen_ = false;
        if (la.canCheck) {
            recordAction(seat, PokerAction{PokerActionType::Check, 0});
        } else if (la.canCall) {
            recordAction(seat, PokerAction{PokerActionType::Call, 0});
        }
        syncTurnDefaults();
        return;
    }

    if (nav.triangle) {
        if (la.canFold) {
            betDrawerOpen_ = false;
            recordAction(seat, PokerAction{PokerActionType::Fold, 0});
            syncTurnDefaults();
        }
        return;
    }

    if (nav.l1) {
        if (la.canBet || la.canRaise) {
            if (!dualScreen_ && !betDrawerOpen_) {
                betDrawerOpen_ = true;
                focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
            }
            adjustRaiseTarget(-engine_.currentBigBlind());
        }
        return;
    }
    if (nav.r1) {
        if (la.canBet || la.canRaise) {
            if (!dualScreen_ && !betDrawerOpen_) {
                betDrawerOpen_ = true;
                focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
            }
            adjustRaiseTarget(engine_.currentBigBlind());
        }
        return;
    }

    // Dual-screen D-Pad navigation matches the exact 5-row vertical layout on the bottom screen (no hidden drawer!)
    if (dualScreen_) {
        betDrawerOpen_ = false;
        const bool canAggro = la.canBet || la.canRaise;
        const int bb = std::max(1, engine_.currentBigBlind());

        auto rowOf = [](int f) -> int {
            switch (static_cast<FocusTarget>(f)) {
                case FocusTarget::Fold: return 0;
                case FocusTarget::CheckCall: return 1;
                case FocusTarget::BetRaise:
                case FocusTarget::ConfirmBet: return 2;
                case FocusTarget::StepMinus:
                case FocusTarget::StepPlus: return 3;
                case FocusTarget::PresetMin:
                case FocusTarget::PresetHalfPot:
                case FocusTarget::PresetPot:
                case FocusTarget::PresetAllIn: return 4;
                default: return 1;
            }
        };
        auto rowValid = [&](int r) -> bool {
            if (r == 0) return la.canFold;
            if (r == 1) return la.canCheck || la.canCall;
            if (r == 2) return canAggro || la.canAllIn;
            if (r == 3) return canAggro;
            if (r == 4) return canAggro || la.canAllIn;
            return false;
        };
        auto defaultForRow = [&](int r) -> int {
            if (r == 0) return static_cast<int>(FocusTarget::Fold);
            if (r == 1) return static_cast<int>(FocusTarget::CheckCall);
            if (r == 2) return static_cast<int>(FocusTarget::BetRaise);
            if (r == 3) return static_cast<int>(FocusTarget::StepPlus);
            return canAggro ? static_cast<int>(FocusTarget::PresetMin)
                            : static_cast<int>(FocusTarget::PresetAllIn);
        };

        int curRow = rowOf(focusIdx_);
        if (!rowValid(curRow)) {
            for (int r = 0; r < 5; ++r) {
                if (rowValid(r)) {
                    curRow = r;
                    focusIdx_ = defaultForRow(r);
                    break;
                }
            }
        }

        if (nav.up || nav.down) {
            const int dir = nav.down ? 1 : -1;
            for (int step = 1; step <= 5; ++step) {
                const int nr = (curRow + dir * step + 5) % 5;
                if (rowValid(nr)) {
                    focusIdx_ = defaultForRow(nr);
                    break;
                }
            }
            return;
        }
        if (nav.left || nav.right) {
            if (curRow == 2 && canAggro) {
                adjustRaiseTarget(nav.right ? +bb : -bb);
            } else if (curRow == 3 && canAggro) {
                focusIdx_ = (focusIdx_ == static_cast<int>(FocusTarget::StepMinus))
                                ? static_cast<int>(FocusTarget::StepPlus)
                                : static_cast<int>(FocusTarget::StepMinus);
            } else if (curRow == 4) {
                static constexpr std::array<int, 4> kPresets = {
                    static_cast<int>(FocusTarget::PresetMin),
                    static_cast<int>(FocusTarget::PresetHalfPot),
                    static_cast<int>(FocusTarget::PresetPot),
                    static_cast<int>(FocusTarget::PresetAllIn),
                };
                int pi = 0;
                for (int i = 0; i < 4; ++i) {
                    if (kPresets[static_cast<std::size_t>(i)] == focusIdx_) { pi = i; break; }
                }
                if (canAggro) {
                    pi = (pi + (nav.right ? 1 : 3)) % 4;
                    focusIdx_ = kPresets[static_cast<std::size_t>(pi)];
                } else {
                    focusIdx_ = static_cast<int>(FocusTarget::PresetAllIn);
                }
            }
            return;
        }
        if (nav.accept) {
            switch (static_cast<FocusTarget>(focusIdx_)) {
                case FocusTarget::Fold:
                case FocusTarget::CheckCall:
                    executeFocusedAction();
                    break;
                case FocusTarget::BetRaise:
                case FocusTarget::ConfirmBet:
                    submitCurrentBetOrRaise();
                    break;
                case FocusTarget::StepMinus:
                    if (canAggro) adjustRaiseTarget(-bb);
                    break;
                case FocusTarget::StepPlus:
                    if (canAggro) adjustRaiseTarget(+bb);
                    break;
                case FocusTarget::PresetMin:
                    if (canAggro) {
                        raiseTarget_ = la.minBetOrRaiseTo;
                        focusIdx_ = static_cast<int>(FocusTarget::BetRaise);
                    }
                    break;
                case FocusTarget::PresetHalfPot:
                    if (canAggro) {
                        raiseTarget_ = std::clamp(std::max(la.minBetOrRaiseTo, engine_.potTotal() / 2),
                                                  la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
                        focusIdx_ = static_cast<int>(FocusTarget::BetRaise);
                    }
                    break;
                case FocusTarget::PresetPot:
                    if (canAggro) {
                        raiseTarget_ = std::clamp(std::max(la.minBetOrRaiseTo, engine_.potTotal()),
                                                  la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
                        focusIdx_ = static_cast<int>(FocusTarget::BetRaise);
                    }
                    break;
                case FocusTarget::PresetAllIn:
                    if (canAggro || la.canAllIn) {
                        raiseTarget_ = la.maxBetOrRaiseTo;
                        focusIdx_ = static_cast<int>(FocusTarget::BetRaise);
                    }
                    break;
                default:
                    executeFocusedAction();
                    break;
            }
            return;
        }
        return;
    }

    if (!betDrawerOpen_) {
        static constexpr std::array<int, 3> kDirectRow = {
            static_cast<int>(FocusTarget::Fold),
            static_cast<int>(FocusTarget::CheckCall),
            static_cast<int>(FocusTarget::BetRaise),
        };
        if (nav.up && (la.canBet || la.canRaise)) {
            betDrawerOpen_ = true;
            focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
            return;
        }
        if (nav.left || nav.right) {
            int cur = 2;
            for (int i = 0; i < 3; ++i) {
                if (kDirectRow[static_cast<std::size_t>(i)] == focusIdx_) {
                    cur = i;
                    break;
                }
            }
            const int dir = nav.right ? 1 : -1;
            cur = (cur + dir + 3) % 3;
            focusIdx_ = kDirectRow[static_cast<std::size_t>(cur)];
            return;
        }
        if (nav.accept) {
            executeFocusedAction();
        }
        return;
    }

    // Inside Chip Tray Drawer ("Gaveta de Fichas")
    static constexpr std::array<int, 8> kDrawerRow = {
        static_cast<int>(FocusTarget::StepMinus),
        static_cast<int>(FocusTarget::StepPlus),
        static_cast<int>(FocusTarget::PresetMin),
        static_cast<int>(FocusTarget::PresetHalfPot),
        static_cast<int>(FocusTarget::PresetPot),
        static_cast<int>(FocusTarget::PresetAllIn),
        static_cast<int>(FocusTarget::ConfirmBet),
        static_cast<int>(FocusTarget::CancelDrawer),
    };

    if (nav.up) {
        adjustRaiseTarget(engine_.currentBigBlind());
        return;
    }
    if (nav.down) {
        adjustRaiseTarget(-engine_.currentBigBlind());
        return;
    }
    if (nav.left || nav.right) {
        int cur = 6; // ConfirmBet default
        for (int i = 0; i < static_cast<int>(kDrawerRow.size()); ++i) {
            if (kDrawerRow[static_cast<std::size_t>(i)] == focusIdx_) {
                cur = i;
                break;
            }
        }
        const int dir = nav.right ? 1 : -1;
        cur = (cur + dir + static_cast<int>(kDrawerRow.size())) % static_cast<int>(kDrawerRow.size());
        focusIdx_ = kDrawerRow[static_cast<std::size_t>(cur)];
        return;
    }
    if (nav.accept) {
        executeFocusedAction();
    }
}

bool PokerUi::handlePointer(int x, int y, bool clicked, int wheelDelta) {
    if (!started_) return false;
    if (dialog_ != Dialog::None) return !dualScreen_ && clicked && dialogPointer(x, y, 1920, 1080);
    const PokerLayout layout(1920, 1080, compact43_, dualScreen_, casual_);

    if (wheelDelta != 0 && canAct()) {
        const LegalPokerActions la = engine_.legalActions(engine_.currentSeat());
        if (la.canBet || la.canRaise) {
            if (!betDrawerOpen_) {
                betDrawerOpen_ = true;
                focusIdx_ = static_cast<int>(FocusTarget::ConfirmBet);
            }
            adjustRaiseTarget(wheelDelta > 0 ? engine_.currentBigBlind() : -engine_.currentBigBlind());
            return true;
        }
    }

    if (!clicked) {
        return false;
    }

    if (!casual_ && engine_.isMatchOver()) {
        if (pointInRect(x, y, cardResultButton(layout.box.w, layout.box.h, false)))
            startRematchFromCurrentSeats();
        else if (pointInRect(x, y, cardResultButton(layout.box.w, layout.box.h, true)))
            requestExit();
        return true;
    }

    if (!casual_ && pointInRect(x, y, layout.newMatchBtn)) {
        startRematchFromCurrentSeats();
        return true;
    }
    if (stakesMode && !watching() && !engine_.isMatchOver() && pointInRect(x, y, layout.newMatchBtn) && onRequestRebuy) {
        onRequestRebuy();
        return true;
    }

    if (pointInRect(x, y, layout.exitCornerBtn)) {
        requestExit();
        return true;
    }

    if (watching()) return true;
    if (engine_.isHandOver()) {
        if (pointInRect(x, y, layout.nextHandBtn)) {
            focusIdx_ = static_cast<int>(FocusTarget::NextHandOrMatch);
            executeFocusedAction();
            return true;
        }
        if (pointInRect(x, y, layout.exitBtn)) {
            focusIdx_ = static_cast<int>(FocusTarget::ExitToLoft);
            executeFocusedAction();
            return true;
        }
        return true;
    }

    if (!canAct()) {
        if (engine_.isWaitingForBot()) {
            botThinkTimer_ = kBotStepIntervalSec;
            update(0.0f);
        }
        return true;
    }

    if (!betDrawerOpen_) {
        const std::array<std::pair<ui::Rect, FocusTarget>, 3> directTargets = {{
            {layout.foldBtn, FocusTarget::Fold},
            {layout.checkCallBtn, FocusTarget::CheckCall},
            {layout.betRaiseBtn, FocusTarget::BetRaise},
        }};
        for (const auto& [rect, target] : directTargets) {
            if (pointInRect(x, y, rect)) {
                focusIdx_ = static_cast<int>(target);
                executeFocusedAction();
                return true;
            }
        }
        return true;
    }

    const std::array<std::pair<ui::Rect, FocusTarget>, 8> drawerTargets = {{
        {layout.minusBtn, FocusTarget::StepMinus},
        {layout.plusBtn, FocusTarget::StepPlus},
        {layout.presetMinBtn, FocusTarget::PresetMin},
        {layout.presetHalfPotBtn, FocusTarget::PresetHalfPot},
        {layout.presetPotBtn, FocusTarget::PresetPot},
        {layout.presetAllInBtn, FocusTarget::PresetAllIn},
        {layout.confirmBetBtn, FocusTarget::ConfirmBet},
        {layout.closeDrawerBtn, FocusTarget::CancelDrawer},
    }};
    for (const auto& [rect, target] : drawerTargets) {
        if (pointInRect(x, y, rect)) {
            focusIdx_ = static_cast<int>(target);
            executeFocusedAction();
            return true;
        }
    }
    // Clicking outside the chip tray closes the drawer cleanly
    if (!pointInRect(x, y, layout.drawerTray)) {
        betDrawerOpen_ = false;
        focusIdx_ = static_cast<int>(FocusTarget::BetRaise);
    }
    return true;
}

bool PokerUi::consumeExitRequest() {
    const bool r = exitRequested_;
    exitRequested_ = false;
    return r;
}

bool PokerUi::consumePendingWinGold(int& outGold) {
    outGold = engine_.consumePendingWinGold();
    return outGold > 0;
}

void PokerUi::render(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const {
    if (!started_) return;

    const PokerLayout layout(canvas.width(), canvas.height(), compact43_, dualScreen_, casual_);
    const ui::Rect box = layout.box;

    // Pre-baked edge-to-edge casino parquet floor + ambient vignette + padded leather rail + felt + studs
    const ui::Rect tr = layout.tableRect;
    if (auto tableBg = getCachedPokerTableBackdrop(box, tr)) {
        canvas.drawImage(*tableBg, box.x, box.y, 255, 0);
    }

    if (!dualScreen_) {
        const std::string handLabel = std::string(loftText("Mao #")) + std::to_string(engine_.handNumber());
        const std::string blindLabel = std::string(loftText("Blinds")) + "  " + formatChips(engine_.currentSmallBlind()) + " / " +
                                       formatChips(engine_.currentBigBlind());
        const int summaryWidth = std::max(fonts.bold.measure(handLabel, 24),
                                          fonts.semibold.measure(blindLabel, 17)) + 48;
        const ui::Rect summary{box.x + 28, 22, summaryWidth, 76};
        canvas.fillRect(summary, ui::rgba(24, 17, 13, 240), 14);
        canvas.strokeRect(summary, kGoldBorder, 1, 14);
        fonts.bold.draw(canvas, handLabel, summary.x + 24, summary.y + 10, 24, kTextPrimary);
        fonts.semibold.draw(canvas, blindLabel, summary.x + 24, summary.y + 44, 17, kGold);
        if (!casual_) drawDiegeticPromptTrigger(canvas, fonts, layout.newMatchBtn, ui::PadButton::Options, false,
                                  loftText("Nova Mesa"), "", true, false, kGold);
        else if (stakesMode && !watching() && !engine_.isMatchOver())
            drawDiegeticPromptTrigger(canvas, fonts, layout.newMatchBtn, ui::PadButton::Options, false,
                                      loftText("Recomprar"), "", true, false, kGold);
        drawDiegeticPromptTrigger(canvas, fonts, layout.exitCornerBtn, ui::PadButton::Circle, true,
                                  loftText("Sair"), "", true, false, kDanger);
    }

    if (casual_) {
        const int center = box.x + box.w/2;
        std::string title;
        if (!engine_.isHandOver()) {
            title = canAct() ? loftText("Sua Vez") :
                loftFormatText("Vez de %1",engine_.seat(engine_.currentSeat()).displayName);
        } else if (engine_.isMatchOver()) {
            title = loftFormatText("%1 venceu!",engine_.seat(engine_.matchWinnerSeat()).displayName);
        } else title = loftFormatText("Próxima mão  %1s", std::to_string(nextHandSeconds));
        const int width = std::min(620, fonts.bold.measure(title, 34));
        fonts.bold.drawTruncated(canvas,title,center-width/2,25,34,620,kGold);
        if (!spectators.empty()) {
            const auto label = spectators + " · " + loftText("assistindo");
            fonts.semibold.drawTruncated(canvas,label,center-std::min(650, fonts.semibold.measure(label,18))/2,
                                          76,18,650,kTextSecondary);
        }
    }
    // Table rail, felt and studs are pre-baked into tableBg above.

    const auto& sidePots = engine_.liveSidePots();
    const int totalPot = engine_.potTotal();
    const auto& middle = layout.communityCards[2];
    const int cx = tr.x + tr.w / 2;
    const int cardsBottom = middle.y + middle.h;
    const int chipY = cardsBottom + 68;
    const int bannerY = cardsBottom + (dualScreen_ ? 176 : 138);
    const std::string potValue = "$" + formatChips(totalPot);
    const int size = dualScreen_ ? 70 : 58;
    const int px = cx - fonts.bold.measure(potValue, size) / 2;
    const int py = fonts.bold.centeredY(tr.y, middle.y - tr.y, size);
    fonts.bold.draw(canvas, potValue, px+2, py+3, size, ui::rgba(0,0,0,190));
    fonts.bold.draw(canvas, potValue, px, py, size, kGold);
    auto chipAt = [&](int x, int y, int tierIndex) {
        if (auto img = getCardAssetScaled(casinoChipAssetForTier(tierIndex), 44, 44))
            canvas.drawImage(*img, x - 22, y - 22, 255, 0);
    };
    for (const auto& chip : potChips_) {
        if (chip.remaining <= 0) chipAt(cx + chip.x, chipY + chip.y, chip.tierIndex);
    }
    {
        const int mainAmount = sidePots.empty() ? totalPot : sidePots.front().amount;
        std::string detail = std::string(loftText("Principal: ")) + formatChips(mainAmount);
        for (std::size_t i = 1; i < sidePots.size(); ++i) {
            detail += "  •  " + std::string(loftText("Lateral ")) + std::to_string(i) +
                      ": " + formatChips(sidePots[i].amount);
        }
        const int limit = tr.w - 640;
        int fs = dualScreen_ ? 32 : 26;
        while (fs > 18 && fonts.semibold.measure(detail, fs) > limit) --fs;
        const int dx = cx - std::min(limit, fonts.semibold.measure(detail, fs)) / 2;
        const int dy = tr.y + (middle.y - tr.y + size) / 2 + 5;
        fonts.semibold.drawTruncated(canvas, detail, dx + 1, dy + 2, fs, limit, ui::rgba(0,0,0,210));
        fonts.semibold.drawTruncated(canvas, detail, dx, dy, fs, limit, kGold);
    }

    drawPokerCardBack(canvas, layout.deckShoe, false, 4);

    // 5 Community Cards + Subtle Gold Slot Guides
    const auto& cc = engine_.communityCards();
    static constexpr std::array<const char*, 5> kSlotHints = {"FLOP", "FLOP", "FLOP", "TURN", "RIVER"};
    for (int i = 0; i < 5; ++i) {
        const ui::Rect cr = layout.communityCards[static_cast<std::size_t>(i)];
        if (i < static_cast<int>(cc.size())) {
            drawPokerCardFace(canvas, fonts, cr, cc[static_cast<std::size_t>(i)], false);
        } else {
            canvas.fillRect(cr, ui::rgba(6, 32, 22, 135), 10);
            canvas.strokeRect(cr, ui::rgba(232, 190, 92, 82), 1, 10);
            canvas.strokeRect({cr.x + 5, cr.y + 5, cr.w - 10, cr.h - 10}, ui::rgba(255, 255, 255, 22), 1, 7);
            const int hwHint = fonts.bold.measure(loftText(kSlotHints[static_cast<std::size_t>(i)]), 16);
            fonts.bold.draw(canvas, loftText(kSlotHints[static_cast<std::size_t>(i)]),
                            cr.x + (cr.w - hwHint) / 2, fonts.bold.centeredY(cr.y, cr.h, 16),
                            16, ui::rgba(232, 198, 112, 145));
        }
    }

    // Hand Evaluation / Showdown Callout below community cards on the baize
    std::string tableBanner;
    bool handStrength = false;
    ui::Color tableBannerCol = kTextSecondary;
    if (engine_.isHandOver()) {
        tableBanner = pokerStatusText(engine_);
        tableBannerCol = kGold;
    } else if (!cc.empty()) {
        const int humanIdx = engine_.tableConfig().localHumanSeatIndex;
        if (humanIdx >= 0 && humanIdx < engine_.numSeats()) {
            const auto& hs = engine_.seat(humanIdx);
            if (!hs.folded && !hs.eliminated && hs.hasCards) {
                std::vector<PokerCard> cards = {hs.hand[0], hs.hand[1]};
                for (const auto& c : cc) cards.push_back(c);
                const EvaluatedHand eval = PokerEngine::evaluateBest(cards);
                handStrength = true;
                tableBanner = std::string(loftText("Mão: ")) + loftText(eval.categoryNamePt());
                tableBannerCol = kGold;
            } else if (!dualScreen_) {
                tableBanner = pokerStatusText(engine_);
            }
        }
    } else if (!dualScreen_) {
        tableBanner = pokerStatusText(engine_);
    }

    if (handStrength) {
        constexpr int fontSize = 32;
        const int maxWidth = std::min(780, tr.w - 580);
        const int x = cx - std::min(maxWidth, fonts.bold.measure(tableBanner, fontSize)) / 2;
        fonts.bold.drawTruncated(canvas, tableBanner, x + 2, bannerY + 3, fontSize, maxWidth, ui::rgba(0, 0, 0, 225));
        fonts.bold.drawTruncated(canvas, tableBanner, x, bannerY, fontSize, maxWidth, tableBannerCol);
    } else if (!tableBanner.empty()) {
        const int tbW = std::min(780, fonts.bold.measure(tableBanner, 21) + 44);
        const int tbY = bannerY;
        ui::Rect tbPill{tr.x + (tr.w - tbW) / 2, tbY, tbW, 42};
        canvas.fillRect(tbPill, ui::rgba(8, 22, 16, 244), 17);
        canvas.strokeRect(tbPill, ui::withAlpha(tableBannerCol, 165), 1, 17);
        fonts.bold.drawTruncated(canvas, tableBanner, tbPill.x + 22,
                                 fonts.bold.centeredY(tbPill.y, tbPill.h, 21), 21, tbW - 44, tableBannerCol);
    }

    // Render Seats (0..N-1)
    const int nSeats = engine_.numSeats();
    const bool revealShowdown = (engine_.street() == PokerStreet::Showdown) ||
                                (engine_.street() == PokerStreet::MatchOver &&
                                 engine_.lastHandResult().wentToShowdown);
    for (int i = 0; i < nSeats; ++i) {
        const PokerSeat& s = engine_.seat(i);
        const ui::Rect pod = layout.seatPod(i, nSeats);
        const bool isTurn = !engine_.isHandOver() && (engine_.currentSeat() == i);
        const bool isHumanLocal = i == engine_.tableConfig().localHumanSeatIndex;

        if (casual_) {
            const bool left = i == 1 || i == 2;
            const bool top = i == 2 || i == 3;
            const int d = dualScreen_ ? 152 : 138;
            const int x = left ? tr.x + 168 : tr.x + tr.w - 168;
            const int y = top ? tr.y + 56 : tr.y + tr.h - d - 132;
            const int cardW = dualScreen_ ? 56 : 54;
            const int cardH = cardW * 7 / 5;
            const int cards = left ? x+d/2+16 : x-d/2-22-2*cardW;
            const int mid = cards + cardW + 3;
            ui::Rect ring{x-d/2,y,d,d};
            if (isTurn) {
                const int glow = 9 + int(4 * std::sin(pulse_));
                canvas.fillRect({ring.x-glow,y-glow,d+2*glow,d+2*glow},
                                ui::rgba(255,190,30,95),d/2+glow);
            }
            canvas.fillRect(ring, ui::rgba(22,15,10), d/2);
            if (cachedAvatars_[i].w > 0)
                LoftRenderer::drawScaledSubImage(canvas,cachedAvatars_[i],{14,6,36,36},
                    {ring.x+8,y+8,d-16,d-16},s.eliminated ? 120 : 255);
            canvas.strokeRect(ring,isTurn ? kGold : kGoldBorder,isTurn ? 6 : 3,d/2);
            auto centered = [&](const std::string& text,int center,int ty,int fs,int maxW,ui::Color color) {
                const int width = std::min(maxW,fonts.bold.measure(text,fs));
                fonts.bold.drawTruncated(canvas,text,center-width/2,ty,fs,maxW,color);
            };
            std::string name = (absent[i] ? loftText("IA · ") : "") + s.displayName;
            if (engine_.isMatchOver()) name = "#" + std::to_string(ranks_[i]) + "  " + name;
            centered(name,x,y+d+3,dualScreen_ ? 29 : 27,210,kTextPrimary);
            centered(s.eliminated ? loftText("Eliminado") : "$" + formatChips(s.chips),
                     x,y+d+36,dualScreen_ ? 30 : 28,200,s.eliminated ? kDanger : kGold);
            if (stakesMode && i < 4 && pendingRebuys[static_cast<std::size_t>(i)] > 0) {
                centered("+$" + formatChips(pendingRebuys[static_cast<std::size_t>(i)]),
                         x, y + d + 66, 18, 200, kEmerald);
            }
            const int cy = y + (d-cardH)/2;
            if (s.hasCards && (!s.eliminated || revealShowdown)) {
                for (int j=0;j<2;++j) {
                    ui::Rect r{cards+j*(cardW+6),cy,cardW,cardH};
                    if (revealShowdown && !s.folded) drawPokerCardFace(canvas,fonts,r,s.hand[j],false);
                    else drawPokerCardBack(canvas,r,s.folded);
                }
            }
            const bool blind = !s.eliminated && (i == engine_.smallBlindSeat() || i == engine_.bigBlindSeat());
            const bool dealer = i == engine_.dealerSeat();
            const int badgeY = cy - 27;
            if (dealer) drawDealerPuck(canvas, fonts, mid - (blind ? 34 : 0), badgeY, 42);
            if (blind) {
                const int badgeX = mid + (dealer ? 24 : 0);
                const bool small = i == engine_.smallBlindSeat();
                const ui::Rect badge{badgeX-34,badgeY-21,68,42};
                canvas.fillRect(badge, small ? ui::rgba(24,68,145) : ui::rgba(124,43,24), 15);
                canvas.strokeRect(badge,kGoldBorder,2,15);
                centered(small ? loftText("SB") : loftText("BB"),badgeX,fonts.bold.centeredY(badge.y,badge.h,29),29,64,kTextPrimary);
            }
            centered(actionLabel(s.lastActionLabel),mid,cy+cardH+3,18,132,s.folded ? kDanger : kTextSecondary);
            if (s.currentBet>0 && !engine_.isHandOver())
                centered("$"+formatChips(s.currentBet),mid,cy+cardH+25,20,110,kGold);
            for (const auto& chip : potChips_) {
                if (chip.seat != i || chip.remaining <= 0 || chip.remaining > 0.33f) continue;
                const float t = 1.f - chip.remaining / 0.33f;
                const float u = t*t*(3-2*t);
                const int start = mid + (left ? 90 : -90);
                chipAt(start + int(std::round((cx + chip.x - start)*u)),
                       cy + int(std::round((chipY + chip.y - cy)*u)), chip.tierIndex);
            }
            continue;
        }
        // Street Bet Chip Stack + Plaque on felt
        if (s.currentBet > 0 && !engine_.isHandOver()) {
            const ui::Rect bp = layout.betChipPos(i, nSeats);
            const std::string betTxt = "$ " + formatChips(s.currentBet);
            const int bwChip = std::min(bp.w + 10, fonts.bold.measure(betTxt, 18) + 26);
            ui::Rect chip{bp.x + (bp.w - bwChip) / 2 + 12, bp.y, bwChip, bp.h};
            canvas.fillRect({chip.x + 1, chip.y + 3, chip.w, chip.h}, ui::rgba(0, 0, 0, 120), 14);
            canvas.fillRect(chip, ui::rgba(14, 18, 16, 232), 14);
            canvas.strokeRect(chip, kGoldBorder, 1, 14);
            fonts.bold.drawTruncated(canvas, betTxt, chip.x + 11,
                                     fonts.bold.centeredY(chip.y, chip.h, 18), 18, bwChip - 20, kGold);
            drawCasinoChipStack(canvas, chip.x - 16, chip.y + chip.h - 1, s.currentBet, 32);
        }

        if (i == 0 && !casual_) {
            // Diegetic Local Player Station: in dual-screen mode, Hole Cards live exclusively on the bottom screen,
            // so center a sleek compact player medallion cleanly under the expanded table!
            const int cwCard = 126;
            const int chCard = pod.h;
            ui::Rect medal = dualScreen_
                ? ui::Rect{box.x + (box.w - 360) / 2, layout.tableRect.y + layout.tableRect.h + 24, 360, 104}
                : ui::Rect{pod.x, pod.y + (chCard - 104) / 2, 344, 104};
            if (isTurn) {
                const float pulse = 0.65f + 0.35f * std::sin(nowSeconds * 6.0f);
                canvas.fillRect({medal.x - 4, medal.y - 4, medal.w + 8, medal.h + 8},
                                ui::withAlpha(kGold, static_cast<uint8_t>(60.0f * pulse)), 22);
            }
            canvas.fillRect({medal.x + 3, medal.y + 6, medal.w, medal.h}, ui::rgba(0, 0, 0, 155), 20);
            canvas.fillRect(medal, isTurn ? ui::rgba(28, 22, 16, 238) : ui::rgba(20, 15, 12, 224), 20);
            canvas.strokeRect(medal, isTurn ? kGold : ui::rgba(217, 169, 78, 155), isTurn ? 2 : 1, 20);

            ui::Rect avBox{medal.x + 12, medal.y + 14, 76, 76};
            canvas.fillRect(avBox, ui::rgba(32, 22, 16), 14);
            canvas.strokeRect(avBox, isTurn ? kGold : ui::rgba(217, 169, 78, 140), 1, 14);
            if (cachedAvatars_[0].w > 0) {
                LoftRenderer::drawScaledSubImage(canvas, cachedAvatars_[0], {14, 6, 36, 36},
                                                 {avBox.x + 2, avBox.y + 2, avBox.w - 4, avBox.h - 4},
                                                 s.eliminated ? 120 : 255);
            }

            const int tx = avBox.x + avBox.w + 14;
            fonts.bold.drawTruncated(canvas, s.displayName, tx, medal.y + 11, 21, 180,
                                     s.eliminated ? kTextDim : ui::rgba(252, 246, 232));
            const std::string stackTxt = s.eliminated ? loftText("Eliminado") : ("$ " + formatChips(s.chips));
            fonts.bold.draw(canvas, stackTxt, tx, medal.y + 39, 24, s.eliminated ? kDanger : kGold);

            int badgeX = tx;
            const int badgeY = medal.y + 68;
            if (i == engine_.dealerSeat()) {
                drawDealerPuck(canvas, fonts, badgeX + 12, badgeY + 11, 24);
                badgeX += 30;
            }
            if (i == engine_.smallBlindSeat() && !s.eliminated) {
                ui::Rect sb{badgeX, badgeY + 1, 34, 20};
                canvas.fillRect(sb, ui::rgba(37, 99, 235, 110), 10);
                canvas.strokeRect(sb, ui::rgba(147, 197, 253, 185), 1, 10);
                fonts.bold.draw(canvas, loftText("SB"), sb.x + 7, fonts.bold.centeredY(sb.y, sb.h, 11), 11, kTextPrimary);
                badgeX += 40;
            } else if (i == engine_.bigBlindSeat() && !s.eliminated) {
                ui::Rect bb{badgeX, badgeY + 1, 34, 20};
                canvas.fillRect(bb, ui::rgba(180, 130, 14, 120), 10);
                canvas.strokeRect(bb, kGoldBorder, 1, 10);
                fonts.bold.draw(canvas, loftText("BB"), bb.x + 7, fonts.bold.centeredY(bb.y, bb.h, 11), 11, kGold);
                badgeX += 40;
            }

            if (!s.lastActionLabel.empty()) {
                ui::Color actCol = s.folded ? kDanger : (s.allIn ? kGold : kEmerald);
                fonts.semibold.drawTruncated(canvas, actionLabel(s.lastActionLabel), badgeX + 4, badgeY + 3, 13,
                                             std::max(40, (medal.x + medal.w - 108) - (badgeX + 4)), actCol);
            } else if (isTurn) {
                fonts.bold.draw(canvas, loftText("Sua Vez"), badgeX + 4, badgeY + 3, 13, kGold);
            }

            if (s.chips > 0 && !s.eliminated) {
                drawCasinoChipStack(canvas, medal.x + medal.w - 56, medal.y + medal.h - 14, s.chips, 36);
            }

            // Two Oversized Hero Hole Cards (hidden on top table in dual-screen mode to avoid duplication!)
            if (!dualScreen_ && s.hasCards && !s.eliminated) {
                const int cx0 = medal.x + medal.w + 28;
                const int cy0 = pod.y;
                for (int cIdx = 0; cIdx < 2; ++cIdx) {
                    ui::Rect cr{cx0 + cIdx * (cwCard + 14), cy0, cwCard, chCard};
                    if (isTurn && !s.folded) {
                        canvas.fillRect({cr.x - 3, cr.y - 3, cr.w + 6, cr.h + 6}, ui::rgba(250, 204, 21, 52), 12);
                    }
                    if (isHumanLocal || (revealShowdown && !s.folded)) {
                        drawPokerCardFace(canvas, fonts, cr, s.hand[static_cast<std::size_t>(cIdx)], s.folded);
                    } else {
                        drawPokerCardBack(canvas, cr, s.folded);
                    }
                }
            }
            continue;
        }

        // Warm Mahogany & Antique-Brass Opponent Medallions (Seats 1..N-1)
        ui::Color bg = isTurn ? ui::rgba(28, 22, 16, 240) : ui::rgba(19, 14, 12, 224);
        ui::Color border = isTurn ? kGold
                                  : (s.eliminated ? ui::rgba(100, 90, 80, 95) : ui::rgba(196, 154, 72, 140));
        if (isTurn) {
            const float pulse = 0.65f + 0.35f * std::sin(nowSeconds * 6.0f);
            canvas.fillRect({pod.x - 4, pod.y - 4, pod.w + 8, pod.h + 8},
                            ui::withAlpha(kGold, static_cast<uint8_t>(58.0f * pulse)), 18);
        }
        canvas.fillRect({pod.x + 2, pod.y + 5, pod.w, pod.h}, ui::rgba(0, 0, 0, 145), 16);
        canvas.fillRect(pod, bg, 16);
        canvas.strokeRect(pod, border, isTurn ? 2 : 1, 16);

        const int avSz = (pod.h >= 125) ? 54 : 46;
        ui::Rect avBox{pod.x + 12, pod.y + 12, avSz, avSz};
        canvas.fillRect(avBox, ui::rgba(30, 22, 16), 10);
        canvas.strokeRect(avBox, ui::rgba(217, 169, 78, 125), 1, 10);
        if (i < static_cast<int>(cachedAvatars_.size()) && cachedAvatars_[static_cast<std::size_t>(i)].w > 0) {
            LoftRenderer::drawScaledSubImage(canvas,
                                             cachedAvatars_[static_cast<std::size_t>(i)],
                                             {14, 6, 36, 36},
                                             {avBox.x + 2, avBox.y + 2, avBox.w - 4, avBox.h - 4},
                                             s.eliminated ? 120 : 255);
        }

        const int textX = avBox.x + avBox.w + 12;
        const int maxNameW = std::max(70, pod.w - (textX - pod.x) - 16);
        std::string label = (absent[i] ? loftText("IA · ") : "") + s.displayName;
        if (casual_ && engine_.isMatchOver()) label = "#" + std::to_string(ranks_[i]) + "  " + label;
        fonts.bold.drawTruncated(canvas, label, textX, pod.y + 10, 19, maxNameW,
                                 s.eliminated ? kTextDim : ui::rgba(252, 246, 232));

        const std::string stackTxt = s.eliminated ? loftText("Eliminado") : ("$ " + formatChips(s.chips));
        fonts.bold.draw(canvas, stackTxt, textX, pod.y + 36, 19, s.eliminated ? kDanger : kGold);

        const bool compactTopPod = (pod.h < 122);
        int badgeX = compactTopPod ? (textX + fonts.bold.measure(stackTxt, 19) + 10) : textX;
        const int badgeY = compactTopPod ? (pod.y + 33) : (pod.y + 62);
        if (i == engine_.dealerSeat()) {
            drawDealerPuck(canvas, fonts, badgeX + 12, badgeY + 12, 24);
            badgeX += 29;
        }
        if (i == engine_.smallBlindSeat() && !s.eliminated) {
            ui::Rect sb{badgeX, badgeY + 2, 32, 20};
            canvas.fillRect(sb, ui::rgba(37, 99, 235, 95), 10);
            canvas.strokeRect(sb, ui::rgba(147, 197, 253, 185), 1, 10);
            fonts.bold.draw(canvas, loftText("SB"), sb.x + 6, fonts.bold.centeredY(sb.y, sb.h, 11), 11, kTextPrimary);
            badgeX += 36;
        } else if (i == engine_.bigBlindSeat() && !s.eliminated) {
            ui::Rect bb{badgeX, badgeY + 2, 32, 20};
            canvas.fillRect(bb, ui::rgba(180, 130, 14, 110), 10);
            canvas.strokeRect(bb, kGoldBorder, 1, 10);
            fonts.bold.draw(canvas, loftText("BB"), bb.x + 6, fonts.bold.centeredY(bb.y, bb.h, 11), 11, kGold);
            badgeX += 36;
        }

        const int maxActW = (pod.w < 300) ? 114 : 142;
        if (!s.lastActionLabel.empty()) {
            const int lw = std::min(maxActW, fonts.semibold.measure(actionLabel(s.lastActionLabel), 12) + 16);
            ui::Rect actPill{pod.x + 12, pod.y + pod.h - 30, lw, 22};
            ui::Color actCol = kTextSecondary;
            if (s.folded) actCol = kDanger;
            else if (s.allIn) actCol = kGold;
            else if (s.lastActionLabel.rfind("Bet", 0) == 0 || s.lastActionLabel.rfind("Raise", 0) == 0) actCol = kEmerald;
            canvas.fillRect(actPill, ui::rgba(12, 10, 9, 210), 11);
            canvas.strokeRect(actPill, ui::withAlpha(actCol, 170), 1, 11);
            fonts.semibold.drawTruncated(canvas, actionLabel(s.lastActionLabel), actPill.x + 8,
                                         fonts.semibold.centeredY(actPill.y, actPill.h, 12), 12, lw - 16, actCol);
        } else if (isTurn) {
            ui::Rect turnPill{pod.x + 12, pod.y + pod.h - 30, 96, 22};
            canvas.fillRect(turnPill, kGoldBg, 11);
            canvas.strokeRect(turnPill, kGoldBorder, 1, 11);
            fonts.bold.draw(canvas, loftText("Pensando..."), turnPill.x + 9,
                            fonts.bold.centeredY(turnPill.y, turnPill.h, 12), 12, kGold);
        }

        if (s.hasCards && (!s.eliminated || revealShowdown)) {
            const bool faceUp = revealShowdown && !s.folded;
            const int cwCard = (pod.w < 300) ? 53 : 48;
            const int chCard = (pod.w < 300) ? 74 : 67;
            const int gap = (pod.w < 300) ? 5 : 6;
            const int cx0 = pod.x + pod.w - cwCard * 2 - gap - 12;
            const int cy0 = pod.y + pod.h - chCard - 8;
            for (int cIdx = 0; cIdx < 2; ++cIdx) {
                ui::Rect cr{cx0 + cIdx * (cwCard + gap), cy0, cwCard, chCard};
                if (faceUp) drawPokerCardFace(canvas, fonts, cr, s.hand[static_cast<std::size_t>(cIdx)], s.folded);
                else drawPokerCardBack(canvas, cr, s.folded);
            }
        }
    }

    if (casual_ && !dualScreen_ && !watching()) {
        const auto& local = engine_.seat(engine_.tableConfig().localHumanSeatIndex);
        if (local.hasCards) {
            const ui::Rect handFrame{box.x + box.w / 2 - 142, 744, 284, 184};
            canvas.fillRect({handFrame.x + 3, handFrame.y + 6, handFrame.w, handFrame.h}, ui::rgba(0, 0, 0, 140), 22);
            canvas.fillRect(handFrame, ui::rgba(22, 14, 10, 224), 22);
            canvas.strokeRect(handFrame, canAct() ? kGold : kGoldBorder, canAct() ? 2 : 1, 22);
            for (int i = 0; i < 2; ++i) {
                const ui::Rect cr{box.x + box.w / 2 - 122 + i * 126, 754, 118, 164};
                canvas.fillRect({cr.x + 3, cr.y + 5, cr.w, cr.h}, ui::rgba(0, 0, 0, 135), 11);
                drawPokerCardFace(canvas, fonts, cr, local.hand[i], local.folded);
            }
        }
    }
    if (!dualScreen_ && dialog_ != Dialog::None) { drawDialog(canvas,fonts); return; }
    if (watching()) return;
    if (!casual_ && engine_.isMatchOver()) {
        const int winner = engine_.matchWinnerSeat();
        const bool won = winner >= 0 && winner == engine_.tableConfig().localHumanSeatIndex;
        const std::string name = winner >= 0 && winner < nSeats ? engine_.seat(winner).displayName : "";
        const int reward = won ? (onlineRewards_ ? verifiedReward_ : engine_.tableConfig().targetWinGold) : 0;
        drawCardMatchResult(canvas, fonts, true, won, name, reward,
                            focusIdx_ == static_cast<int>(FocusTarget::ExitToLoft));
        return;
    }

    // Bottom Diegetic Contextual Zone (moved to bottom screen in DS mode!)
    if (dualScreen_) return;
    if (engine_.isHandOver()) {
        const std::string nextLbl = engine_.isMatchOver()
            ? loftText("Nova Mesa")
            : ((casual_ && nextHandSeconds > 0)
                ? loftFormatText("Próxima mão  %1s", std::to_string(nextHandSeconds))
                : loftText("Proxima Mao"));
        drawDiegeticPromptTrigger(canvas, fonts, layout.nextHandBtn, ui::PadButton::Cross, true,
                                  nextLbl, "", !casual_ || !ready,
                                  focusIdx_ == static_cast<int>(FocusTarget::NextHandOrMatch), kEmerald);
        drawDiegeticPromptTrigger(canvas, fonts, layout.exitBtn, ui::PadButton::Circle, true,
                                  loftText("Sair ao Loft"), "", true,
                                  focusIdx_ == static_cast<int>(FocusTarget::ExitToLoft), kDanger);
    } else if (canAct()) {
        const int seat = engine_.currentSeat();
        const LegalPokerActions la = engine_.legalActions(seat);
        const bool canAggro = la.canBet || la.canRaise;

        if (!betDrawerOpen_) {
            // 3 Frameless Floating Triggers directly over the warm parquet!
            drawDiegeticPromptTrigger(canvas, fonts, layout.foldBtn, ui::PadButton::Triangle, true,
                                      loftText("Desistir"), "", la.canFold,
                                      focusIdx_ == static_cast<int>(FocusTarget::Fold), kDanger);

            const std::string ccVerb = la.canCheck ? checkLabel() : loftText("Pagar");
            const std::string ccVal = la.canCheck ? "" : ("$ " + formatChips(la.callAmount));
            drawDiegeticPromptTrigger(canvas, fonts, layout.checkCallBtn, ui::PadButton::Square, true,
                                      ccVerb, ccVal, la.canCheck || la.canCall,
                                      focusIdx_ == static_cast<int>(FocusTarget::CheckCall), kBlue);

            const std::string aggVerb = la.canBet
                                            ? loftText("Apostar...")
                                            : (la.canRaise ? loftText("Aumentar...") : (la.canAllIn ? loftText("All-In") : loftText("Aumentar")));
            const std::string aggVal = (!canAggro && la.canAllIn) ? ("$ " + formatChips(la.maxBetOrRaiseTo)) : "";
            drawDiegeticPromptTrigger(canvas, fonts, layout.betRaiseBtn, ui::PadButton::Cross, true,
                                      aggVerb, aggVal, canAggro || la.canAllIn,
                                      focusIdx_ == static_cast<int>(FocusTarget::BetRaise), kEmerald,
                                      "poker/chip_red.png");
        } else {
            // Carved Mahogany & Baize "Gaveta de Fichas" (Chip Tray Drawer)
            const ui::Rect dt = layout.drawerTray;
            canvas.fillRect({dt.x + 3, dt.y + 6, dt.w, dt.h}, ui::rgba(0, 0, 0, 175), 24);
            canvas.fillRect(dt, ui::rgba(32, 17, 11, 244), 24);
            canvas.strokeRect(dt, ui::rgba(226, 180, 82, 210), 2, 24);
            ui::Rect groove{dt.x + 8, dt.y + 8, dt.w - 16, dt.h - 16};
            canvas.fillRect(groove, ui::rgba(11, 40, 28, 226), 18);
            canvas.strokeRect(groove, ui::rgba(217, 169, 78, 95), 1, 18);

            // Live 3D Chip Stack inside left socket of the tray!
            drawCasinoChipStack(canvas, dt.x + 48, dt.y + 62, std::max(10, raiseTarget_), 26);

            drawStepperKey(canvas, fonts, layout.minusBtn, "-", canAggro,
                           focusIdx_ == static_cast<int>(FocusTarget::StepMinus));
            canvas.fillRect(layout.readoutBox, ui::rgba(12, 10, 9, 236), 14);
            canvas.strokeRect(layout.readoutBox, kGoldBorder, 1, 14);
            const std::string roTxt = "$ " + formatChips(raiseTarget_);
            const int rowW = fonts.bold.measure(roTxt, 18);
            fonts.bold.drawTruncated(canvas, roTxt,
                                     layout.readoutBox.x + std::max(8, (layout.readoutBox.w - rowW) / 2),
                                     fonts.bold.centeredY(layout.readoutBox.y, layout.readoutBox.h, 18),
                                     18, layout.readoutBox.w - 16, kGold);
            drawStepperKey(canvas, fonts, layout.plusBtn, "+", canAggro,
                           focusIdx_ == static_cast<int>(FocusTarget::StepPlus));

            drawCasinoChipMedallion(canvas, fonts, layout.presetMinBtn, "poker/chip_blue.png", loftText("Min"), canAggro,
                                    focusIdx_ == static_cast<int>(FocusTarget::PresetMin), kBlue);
            drawCasinoChipMedallion(canvas, fonts, layout.presetHalfPotBtn, "poker/chip_green.png", loftText("1/2 Pote"), canAggro,
                                    focusIdx_ == static_cast<int>(FocusTarget::PresetHalfPot), kEmerald);
            drawCasinoChipMedallion(canvas, fonts, layout.presetPotBtn, "poker/chip_red.png", loftText("Pote"), canAggro,
                                    focusIdx_ == static_cast<int>(FocusTarget::PresetPot), kDanger);
            drawCasinoChipMedallion(canvas, fonts, layout.presetAllInBtn, "poker/chip_black.png", loftText("All-In"),
                                    canAggro || la.canAllIn,
                                    focusIdx_ == static_cast<int>(FocusTarget::PresetAllIn), kGold);

            const std::string confVerb = la.canBet ? loftText("Apostar") : loftText("Aumentar");
            drawDiegeticPromptTrigger(canvas, fonts, layout.confirmBetBtn, ui::PadButton::Cross, true,
                                      confVerb, "$ " + formatChips(raiseTarget_), true,
                                      focusIdx_ == static_cast<int>(FocusTarget::ConfirmBet), kEmerald);
            drawDiegeticPromptTrigger(canvas, fonts, layout.closeDrawerBtn, ui::PadButton::Circle, true,
                                      loftText("Voltar"), "", true,
                                      focusIdx_ == static_cast<int>(FocusTarget::CancelDrawer), kBorderMuted);
        }
    } else if (!casual_) {
        const std::string waitTxt = (engine_.currentSeat() >= 0 && engine_.currentSeat() < engine_.numSeats())
                                        ? loftFormatText("Vez de %1...", engine_.seat(engine_.currentSeat()).displayName)
                                        : loftText("Distribuindo cartas...");
        const int ww = fonts.bold.measure(waitTxt, 16) + 46;
        ui::Rect waitPill{(box.w - ww) / 2, box.h - 122, ww, 42};
        canvas.fillRect({waitPill.x + 2, waitPill.y + 4, waitPill.w, waitPill.h}, ui::rgba(0, 0, 0, 130), 21);
        canvas.fillRect(waitPill, ui::rgba(18, 14, 11, 214), 21);
        canvas.strokeRect(waitPill, ui::rgba(217, 169, 78, 155), 1, 21);
        canvas.fillCircle(static_cast<float>(waitPill.x + 19), static_cast<float>(waitPill.y + 21), 5.0f, kGold);
        fonts.bold.draw(canvas, waitTxt, waitPill.x + 32, fonts.bold.centeredY(waitPill.y, waitPill.h, 16), 16,
                        ui::rgba(252, 236, 190));
    }
}

namespace {
struct PokerSecondaryRects {
    ui::Rect exitTopBtn{20, 13, 140, 46};
    ui::Rect newMatchTopBtn{1074, 13, 186, 46};
    // Right mahogany betting console (full height 90..936, ZERO empty gaps!)
    ui::Rect foldBtn{644, 114, 594, 112};
    ui::Rect checkCallBtn{644, 246, 594, 112};
    ui::Rect betRaiseBtn{644, 378, 594, 120};
    // Carved mahogany Chip Tray filling bottom half (522..918)
    ui::Rect chipTray{644, 522, 594, 396};
    ui::Rect readoutBox{chipTray.x + (chipTray.w - 276) / 2, 566, 276, 92};
    ui::Rect minusBtn{readoutBox.x - 14 - 98, readoutBox.y, 98, readoutBox.h};
    ui::Rect plusBtn{readoutBox.x + readoutBox.w + 14, readoutBox.y, 98, readoutBox.h};
    ui::Rect presetMin{664, 692, 132, 198};
    ui::Rect presetHalf{806, 692, 132, 198};
    ui::Rect presetPot{948, 692, 132, 198};
    ui::Rect presetAllIn{1090, 692, 132, 198};
    // HandOver / MatchOver buttons
    ui::Rect nextHandBtn{644, 290, 594, 146};
    ui::Rect exitGameBtn{644, 474, 594, 136};
    // MatchOver casual standings + buttons (fills full 114..904 console cleanly)
    ui::Rect standingsCard{644, 114, 594, 478};
    ui::Rect matchRematchBtn{644, 612, 594, 136};
    ui::Rect matchExitBtn{644, 768, 594, 136};
    // Spectator right console (fills full 114..908 console cleanly)
    ui::Rect spectateStatusCard{644, 114, 594, 182};
    ui::Rect spectateSeatsCard{644, 314, 594, 444};
    ui::Rect spectateExitBtn{644, 776, 594, 132};
};

bool ptIn(int x, int y, const ui::Rect& r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}
} // namespace

void PokerUi::renderSecondary(ui::Canvas& canvas, const ui::Fonts& fonts, float /*nowSeconds*/) const {
    if (!started_) return;
    const int cw = canvas.width();
    const int ch = canvas.height();
    const PokerSecondaryRects R{};

    // Real casino parquet floor backdrop matching top screen!
    if (auto woodBg = getCardAssetScaled("poker/table_backdrop.png", cw, ch)) {
        canvas.drawImage(*woodBg, 0, 0, 255, 0);
        canvas.fillRect({0, 0, cw, ch}, ui::rgba(10, 7, 5, 92));
    } else {
        canvas.gradientV({0, 0, cw, ch}, ui::rgba(28, 18, 12), ui::rgba(12, 8, 6));
    }

    // Top mahogany bar
    constexpr int kBarH = 72;
    canvas.fillRect({0, 0, cw, kBarH}, ui::rgba(18, 11, 8, 246));
    canvas.fillRect({0, kBarH - 2, cw, 2}, ui::rgba(226, 180, 82, 150));

    // Clean Exit button (NO '<' prefix!)
    canvas.fillRect(R.exitTopBtn, ui::rgba(64, 20, 22, 238), 12);
    canvas.strokeRect(R.exitTopBtn, ui::rgba(239, 68, 68, 185), 2, 12);
    {
        const std::string lbl = loftText("Sair");
        const int lw = fonts.bold.measure(lbl, 19);
        fonts.bold.draw(canvas, lbl, R.exitTopBtn.x + (R.exitTopBtn.w - lw) / 2,
                        fonts.bold.centeredY(R.exitTopBtn.y, R.exitTopBtn.h, 19), 19, kTextPrimary);
    }

    // Title & Blinds
    const std::string title = std::string(loftText("PSBox Poker")) + "  •  " + loftText("Mao #") +
                              std::to_string(engine_.handNumber()) + "  •  " + loftText("Blinds") + " " +
                              formatChips(engine_.currentSmallBlind()) + "/" +
                              formatChips(engine_.currentBigBlind());
    fonts.bold.drawTruncated(canvas, title, R.exitTopBtn.x + R.exitTopBtn.w + 22,
                             fonts.bold.centeredY(0, kBarH, 22), 22,
                             R.newMatchTopBtn.x - (R.exitTopBtn.x + R.exitTopBtn.w + 44), kGold);

    if (!casual_ || (stakesMode && !watching() && !engine_.isMatchOver())) {
        canvas.fillRect(R.newMatchTopBtn, ui::rgba(44, 28, 14, 238), 12);
        canvas.strokeRect(R.newMatchTopBtn, kGoldBorder, 2, 12);
        const std::string lbl = loftText(stakesMode ? "Recomprar" : "Nova Mesa");
        const int lw = fonts.bold.measure(lbl, 18);
        fonts.bold.draw(canvas, lbl, R.newMatchTopBtn.x + (R.newMatchTopBtn.w - lw) / 2,
                        fonts.bold.centeredY(R.newMatchTopBtn.y, R.newMatchTopBtn.h, 18), 18, kGold);
    }

    // Left Panel: Luxury Mahogany Rail + Real Emerald Baize Felt holding Your 2 Giant Hole Cards + Pot + Status!
    const ui::Rect leftRail{22, 92, 582, ch - 114};
    canvas.fillRect({leftRail.x + 4, leftRail.y + 8, leftRail.w, leftRail.h}, ui::rgba(0, 0, 0, 165), 28);
    canvas.fillRect(leftRail, ui::rgba(74, 38, 22, 248), 26);

    const ui::Rect leftFelt{leftRail.x + 14, leftRail.y + 14, leftRail.w - 28, leftRail.h - 28};
    if (auto feltImg = getCardAssetScaled("poker/felt_mat.png", leftFelt.w, leftFelt.h)) {
        canvas.drawImage(*feltImg, leftFelt.x, leftFelt.y, 255, 18);
    } else {
        canvas.fillRect(leftFelt, ui::rgba(14, 72, 50), 18);
    }

    // Brass corner studs on mahogany rail
    for (int sx : {leftRail.x + 28, leftRail.x + leftRail.w - 28}) {
        for (int sy : {leftRail.y + 7, leftRail.y + leftRail.h - 7}) {
            canvas.fillCircle(static_cast<float>(sx), static_cast<float>(sy), 3.5f, ui::rgba(236, 194, 96));
        }
    }

    const int humSeat = engine_.tableConfig().localHumanSeatIndex;
    if (humSeat >= 0 && humSeat < engine_.numSeats()) {
        const auto& hs = engine_.seat(humSeat);

        // Keep the widest three-stack balance icon clear of the right-aligned amount.
        const std::string stackStr = "$ " + formatChips(hs.chips);
        const int sw = fonts.bold.measure(stackStr, 28);
        fonts.bold.draw(canvas, stackStr, leftFelt.x + leftFelt.w - sw - 24, leftFelt.y + 14, 28, kTextPrimary);
        if (hs.chips > 0) {
            drawCasinoChipStack(canvas, leftFelt.x + 56, leftFelt.y + 48, hs.chips, 24);
        }

        // Two GIANT Hole Cards (248x348) centered cleanly!
        constexpr int kCardW = 248;
        constexpr int kCardH = 348;
        constexpr int kGap = 20;
        const int cx0 = leftFelt.x + (leftFelt.w - (2 * kCardW + kGap)) / 2;
        const int cy0 = leftFelt.y + 68;
        for (int cIdx = 0; cIdx < 2; ++cIdx) {
            const ui::Rect cr{cx0 + cIdx * (kCardW + kGap), cy0, kCardW, kCardH};
            canvas.fillRect({cr.x + 5, cr.y + 8, cr.w, cr.h}, ui::rgba(0, 0, 0, 145), 14);
            if (hs.hasCards && !hs.eliminated) {
                drawPokerCardFace(canvas, fonts, cr, hs.hand[static_cast<std::size_t>(cIdx)], hs.folded);
            } else {
                drawPokerCardBack(canvas, cr, true);
            }
        }

    }

    // The same public feed is available to spectators and seated players.
    {
        const int stY = leftFelt.y + (watching() ? 132 : 442);
        const ui::Rect stBox{leftFelt.x + 20, stY, leftFelt.w - 40, leftFelt.y + leftFelt.h - 20 - stY};
        canvas.fillRect(stBox, ui::rgba(16, 11, 9, 226), 18);
        canvas.strokeRect(stBox, ui::rgba(217, 169, 78, 120), 1, 18);
        fonts.semibold.draw(canvas, loftText("HISTÓRICO DE JOGADAS"), stBox.x + 20, stY + 14, 22, kGold);
        const auto& actions = engine_.recentActions();
        const int step = std::min(58, (stBox.h - 68) / 5);
        int y = stY + 52;
        for (auto it = actions.rbegin(); it != actions.rend(); ++it) {
            fonts.bold.drawTruncated(canvas, pokerStatusText(engine_, *it), stBox.x + 20, y,
                                     24, stBox.w - 40, it == actions.rbegin() ? kTextPrimary : kTextSecondary);
            y += step;
        }
        if (actions.empty())
            fonts.bold.drawTruncated(canvas,pokerStatusText(engine_),stBox.x+20,y,23,stBox.w-40,kTextPrimary);
    }

    // Right Panel: Carved Mahogany & Brass Casino Betting Console (full height 92..938!)
    const ui::Rect rightConsole{624, 92, cw - 646, ch - 114};
    canvas.fillRect({rightConsole.x + 4, rightConsole.y + 8, rightConsole.w, rightConsole.h}, ui::rgba(0, 0, 0, 165), 28);
    canvas.fillRect(rightConsole, ui::rgba(40, 22, 14, 244), 26);
    canvas.strokeRect(rightConsole, ui::rgba(226, 180, 82, 205), 3, 26);

    auto drawCasinoActionBtn = [&](const ui::Rect& r, const std::string& label, const std::string& val,
                                   ui::Color fillTint, ui::Color accent, bool enabled, bool focused,
                                   const char* chipIcon = nullptr) {
        canvas.fillRect({r.x + 3, r.y + 6, r.w, r.h}, ui::rgba(0, 0, 0, enabled ? 160 : 65), 20);
        if (enabled && focused) {
            canvas.fillRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, ui::withAlpha(kGold, 115), 24);
        }
        const ui::Color bg = !enabled ? ui::rgba(24, 18, 15, 165)
                                      : (focused ? ui::rgba(58, 40, 18, 248) : fillTint);
        const ui::Color br = !enabled ? ui::rgba(96, 86, 78, 95) : (focused ? kGold : accent);
        canvas.fillRect(r, bg, 20);
        canvas.strokeRect(r, br, focused ? 3 : 2, 20);
        // Subtle brass inner highlight line
        canvas.fillRect({r.x + 18, r.y + 8, r.w - 36, 2},
                        enabled ? ui::withAlpha(focused ? kGold : accent, 140) : ui::rgba(255, 255, 255, 20));

        if (chipIcon && enabled) {
            if (auto chipImg = getCardAssetScaled(chipIcon, 56, 56)) {
                canvas.drawImage(*chipImg, r.x + 26, r.y + (r.h - 56) / 2, 255, 0);
            }
        }
        const std::string full = val.empty() ? label : (label + "   " + val);
        const int tw = fonts.bold.measure(full, 28);
        fonts.bold.drawTruncated(canvas, full, r.x + std::max(24, (r.w - tw) / 2),
                                 fonts.bold.centeredY(r.y, r.h, 28), 28, r.w - 48,
                                 enabled ? kTextPrimary : kTextDim);
    };

    auto drawStandingsCard = [&](const ui::Rect& card) {
        canvas.fillRect(card, ui::rgba(18, 13, 10, 236), 22);
        canvas.strokeRect(card, kGoldBorder, 2, 22);
        const int winner = engine_.matchWinnerSeat();
        const int nSeats = engine_.numSeats();
        const std::string hdr = (winner >= 0 && winner < nSeats)
            ? loftFormatText("%1 venceu!", engine_.seat(winner).displayName)
            : loftText("Resultado");
        const int hw = std::min(card.w - 40, fonts.bold.measure(hdr, 32));
        fonts.bold.drawTruncated(canvas, hdr, card.x + (card.w - hw) / 2, card.y + 22, 32, card.w - 40, kGold);
        canvas.fillRect({card.x + 24, card.y + 74, card.w - 48, 2}, ui::rgba(226, 180, 82, 120));
        std::array<int, 4> order{0, 1, 2, 3};
        const int count = std::min(4, nSeats);
        std::sort(order.begin(), order.begin() + count, [&](int a, int b) {
            return ranks_[static_cast<std::size_t>(a)] < ranks_[static_cast<std::size_t>(b)];
        });
        const int availH = card.h - 104;
        const int rowStep = availH / std::max(1, count);
        const int rowH = std::max(56, rowStep - 12);
        for (int idx = 0; idx < count; ++idx) {
            const int seatIdx = order[static_cast<std::size_t>(idx)];
            const auto& s = engine_.seat(seatIdx);
            const int rowY = card.y + 92 + idx * rowStep;
            const ui::Rect row{card.x + 20, rowY, card.w - 40, rowH};
            canvas.fillRect(row, idx == 0 ? ui::rgba(56, 40, 16, 230) : ui::rgba(26, 19, 15, 200), 14);
            canvas.strokeRect(row, idx == 0 ? kGold : ui::rgba(217, 169, 78, 75), idx == 0 ? 2 : 1, 14);
            const std::string rankLbl = "#" + std::to_string(ranks_[static_cast<std::size_t>(seatIdx)]);
            fonts.bold.draw(canvas, rankLbl, row.x + 18, fonts.bold.centeredY(row.y, row.h, 28), 28,
                            idx == 0 ? kGold : kTextSecondary);
            const std::string nameLbl = (absent[static_cast<std::size_t>(seatIdx)] ? loftText("IA · ") : "") + s.displayName;
            const std::string stackLbl = s.eliminated ? loftText("Eliminado") : ("$ " + formatChips(s.chips));
            const int sw = fonts.bold.measure(stackLbl, 26);
            fonts.bold.drawTruncated(canvas, nameLbl, row.x + 84, fonts.bold.centeredY(row.y, row.h, 26), 26,
                                     std::max(100, row.w - 118 - sw), kTextPrimary);
            fonts.bold.draw(canvas, stackLbl, row.x + row.w - sw - 18, fonts.bold.centeredY(row.y, row.h, 26), 26,
                            s.eliminated ? kDanger : kGold);
        }
    };

    if (dialog_ != Dialog::None) { drawDialog(canvas,fonts); return; }
    if (watching()) {
        const std::string watchLbl = loftText("Assistindo à partida");
        const int ww = std::min(leftFelt.w - 40, fonts.bold.measure(watchLbl, 30));
        fonts.bold.drawTruncated(canvas, watchLbl, leftFelt.x + (leftFelt.w - ww) / 2,
                                 leftFelt.y + 44, 30, leftFelt.w - 40, kGold);
        if (engine_.isMatchOver()) {
            drawStandingsCard({644, 114, 594, 644});
        } else {
            const ui::Rect& card = R.spectateStatusCard;
            canvas.fillRect(card, ui::rgba(18, 13, 10, 236), 22);
            canvas.strokeRect(card, kGoldBorder, 2, 22);
            drawCasinoChipStack(canvas, card.x + 64, card.y + 94, std::max(20, engine_.potTotal()), 40);
            const std::string potTxt = std::string(loftText("Pote")) + ": $ " + formatChips(engine_.potTotal());
            fonts.bold.drawTruncated(canvas, potTxt, card.x + 124, card.y + 24, 30, card.w - 144, kGold);
            const std::string turnTxt = engine_.isHandOver()
                ? (nextHandSeconds > 0
                    ? loftFormatText("Próxima mão  %1s", std::to_string(nextHandSeconds))
                    : loftText("Proxima Mao"))
                : ((engine_.currentSeat() >= 0 && engine_.currentSeat() < engine_.numSeats())
                    ? loftFormatText("Vez de %1...", engine_.seat(engine_.currentSeat()).displayName)
                    : loftText("Distribuindo cartas..."));
            fonts.bold.drawTruncated(canvas, turnTxt, card.x + 124, card.y + 76, 24, card.w - 144, kTextPrimary);
            const std::string blindTxt = std::string(loftText("Blinds")) + " " +
                                         formatChips(engine_.currentSmallBlind()) + "/" +
                                         formatChips(engine_.currentBigBlind());
            fonts.semibold.drawTruncated(canvas, blindTxt, card.x + 124, card.y + 124, 21, card.w - 144, kTextSecondary);

            // Live 4-seat table overview filling middle of spectator console
            const ui::Rect& seatsCard = R.spectateSeatsCard;
            canvas.fillRect(seatsCard, ui::rgba(18, 13, 10, 236), 22);
            canvas.strokeRect(seatsCard, ui::rgba(217, 169, 78, 135), 2, 22);
            const int count = std::min(4, engine_.numSeats());
            const int rowStep = (seatsCard.h - 28) / std::max(1, count);
            const int rowH = std::max(68, rowStep - 10);
            for (int i = 0; i < count; ++i) {
                const auto& s = engine_.seat(i);
                const bool isTurn = !engine_.isHandOver() && (i == engine_.currentSeat());
                const ui::Rect row{seatsCard.x + 18, seatsCard.y + 18 + i * rowStep, seatsCard.w - 36, rowH};
                canvas.fillRect(row, isTurn ? ui::rgba(52, 36, 14, 235) : ui::rgba(26, 19, 15, 200), 14);
                canvas.strokeRect(row, isTurn ? kGold : ui::rgba(217, 169, 78, 65), isTurn ? 2 : 1, 14);

                std::string roleTag;
                if (i == engine_.dealerSeat()) roleTag = "D";
                if (!s.eliminated && i == engine_.smallBlindSeat()) roleTag += (roleTag.empty() ? "SB" : "·SB");
                else if (!s.eliminated && i == engine_.bigBlindSeat()) roleTag += (roleTag.empty() ? "BB" : "·BB");

                const std::string nameLbl = (absent[static_cast<std::size_t>(i)] ? loftText("IA · ") : "") +
                                            s.displayName + (roleTag.empty() ? "" : ("  [" + roleTag + "]"));
                const std::string stackLbl = s.eliminated ? loftText("Eliminado") : ("$ " + formatChips(s.chips));
                const int sw = fonts.bold.measure(stackLbl, 25);
                fonts.bold.drawTruncated(canvas, nameLbl, row.x + 18, row.y + 12, 24,
                                         std::max(120, row.w - 48 - sw),
                                         s.eliminated ? kTextDim : (isTurn ? kGold : kTextPrimary));
                fonts.bold.draw(canvas, stackLbl, row.x + row.w - sw - 18, row.y + 12, 25,
                                s.eliminated ? kDanger : kGold);

                std::string subTxt = s.lastActionLabel.empty()
                    ? (isTurn ? loftText("Pensando...") : (s.folded ? loftText("Desistiu") : ""))
                    : actionLabel(s.lastActionLabel);
                if (s.currentBet > 0 && !s.eliminated) {
                    const std::string betStr = std::string(loftText("Aposta")) + ": $" + formatChips(s.currentBet);
                    subTxt = subTxt.empty() ? betStr : (subTxt + "   •   " + betStr);
                }
                if (!subTxt.empty()) {
                    const ui::Color subCol = s.folded ? kDanger : (s.allIn ? kGold : kTextSecondary);
                    fonts.semibold.drawTruncated(canvas, subTxt, row.x + 18, row.y + row.h - 34, 19,
                                                 row.w - 36, subCol);
                }
            }
        }
        drawCasinoActionBtn(R.spectateExitBtn, loftText("Sair ao Loft"), "", ui::rgba(68, 22, 24, 240), kDanger,
                            true, false);
        return;
    }
    if (engine_.isMatchOver()) {
        if (casual_) {
            drawStandingsCard(R.standingsCard);
            drawCasinoActionBtn(R.matchRematchBtn, loftText("Nova Mesa"), "", ui::rgba(18, 66, 46, 240), kEmerald,
                                !ready, focusIdx_ == static_cast<int>(FocusTarget::NextHandOrMatch), "poker/chip_green.png");
            drawCasinoActionBtn(R.matchExitBtn, loftText("Sair ao Loft"), "", ui::rgba(68, 22, 24, 240), kDanger,
                                true, focusIdx_ == static_cast<int>(FocusTarget::ExitToLoft));
        } else {
            drawCasinoActionBtn(R.nextHandBtn, loftText("Nova Mesa"), "", ui::rgba(18, 66, 46, 240), kEmerald, true,
                                focusIdx_ == static_cast<int>(FocusTarget::NextHandOrMatch), "poker/chip_green.png");
            drawCasinoActionBtn(R.exitGameBtn, loftText("Sair ao Loft"), "", ui::rgba(68, 22, 24, 240), kDanger, true,
                                focusIdx_ == static_cast<int>(FocusTarget::ExitToLoft));
        }
    } else if (engine_.isHandOver()) {
        const std::string nextLbl = (casual_ && nextHandSeconds > 0)
            ? loftFormatText("Próxima mão  %1s", std::to_string(nextHandSeconds))
            : loftText("Proxima Mao");
        drawCasinoActionBtn(R.nextHandBtn, nextLbl, "", ui::rgba(18, 66, 46, 240), kEmerald,
                            !casual_ || !ready,
                            focusIdx_ == static_cast<int>(FocusTarget::NextHandOrMatch), "poker/chip_green.png");
        drawCasinoActionBtn(R.exitGameBtn, loftText("Sair ao Loft"), "", ui::rgba(68, 22, 24, 240), kDanger, true,
                            focusIdx_ == static_cast<int>(FocusTarget::ExitToLoft));
    } else if (canAct()) {
        const int seat = engine_.currentSeat();
        const LegalPokerActions la = engine_.legalActions(seat);
        const bool canAggro = la.canBet || la.canRaise;

        drawCasinoActionBtn(R.foldBtn, loftText("Desistir"), "", ui::rgba(62, 20, 22, 238), kDanger, la.canFold,
                            focusIdx_ == static_cast<int>(FocusTarget::Fold));

        const std::string ccVerb = la.canCheck
            ? checkLabel()
            : loftText("Pagar");
        const std::string ccVal = la.canCheck ? "" : ("$ " + formatChips(la.callAmount));
        drawCasinoActionBtn(R.checkCallBtn, ccVerb, ccVal, ui::rgba(20, 44, 78, 238), kBlue, la.canCheck || la.canCall,
                            focusIdx_ == static_cast<int>(FocusTarget::CheckCall), "poker/chip_blue.png");

        const std::string aggVerb = la.canBet ? loftText("Apostar")
                                              : (la.canRaise ? loftText("Aumentar") : loftText("All-In"));
        const int aggAmt = (canAggro ? raiseTarget_ : la.maxBetOrRaiseTo);
        const std::string aggVal = (canAggro || la.canAllIn) ? ("$ " + formatChips(aggAmt)) : "";
        drawCasinoActionBtn(R.betRaiseBtn, aggVerb, aggVal, ui::rgba(16, 68, 48, 242), kEmerald, canAggro || la.canAllIn,
                            focusIdx_ == static_cast<int>(FocusTarget::BetRaise) ||
                            focusIdx_ == static_cast<int>(FocusTarget::ConfirmBet), "poker/chip_red.png");

        // Carved Mahogany & Baize Chip Tray ("Gaveta de Fichas") filling bottom half!
        canvas.fillRect(R.chipTray, ui::rgba(28, 15, 10, 244), 22);
        canvas.strokeRect(R.chipTray, ui::rgba(226, 180, 82, 185), 2, 22);
        const ui::Rect groove{R.chipTray.x + 10, R.chipTray.y + 10, R.chipTray.w - 20, R.chipTray.h - 20};
        canvas.fillRect(groove, ui::rgba(12, 46, 32, 236), 16);
        canvas.strokeRect(groove, ui::rgba(217, 169, 78, 95), 1, 16);

        drawStepperKey(canvas, fonts, R.minusBtn, "-", canAggro,
                       focusIdx_ == static_cast<int>(FocusTarget::StepMinus));
        canvas.fillRect(R.readoutBox, ui::rgba(14, 10, 8, 244), 16);
        canvas.strokeRect(R.readoutBox, kGoldBorder, 2, 16);
        {
            const std::string ro = "$ " + formatChips(raiseTarget_);
            const int rw = fonts.bold.measure(ro, 30);
            fonts.bold.draw(canvas, ro, R.readoutBox.x + (R.readoutBox.w - rw) / 2,
                            fonts.bold.centeredY(R.readoutBox.y, R.readoutBox.h, 30), 30, kGold);
        }
        drawStepperKey(canvas, fonts, R.plusBtn, "+", canAggro,
                       focusIdx_ == static_cast<int>(FocusTarget::StepPlus));

        // 4 Tall Casino Chip Preset Cards with real poker chip art!
        auto drawChipPreset = [&](const ui::Rect& r, const char* chipAsset, const std::string& lbl,
                                  ui::Color accent, bool enabled, bool focused) {
            canvas.fillRect({r.x + 2, r.y + 5, r.w, r.h}, ui::rgba(0, 0, 0, enabled ? 140 : 60), 18);
            if (enabled && focused) {
                canvas.fillRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, ui::withAlpha(kGold, 115), 22);
            }
            canvas.fillRect(r, !enabled ? ui::rgba(18, 16, 15, 145)
                                        : (focused ? ui::rgba(56, 40, 16, 246) : ui::rgba(20, 14, 11, 232)), 18);
            canvas.strokeRect(r, !enabled ? ui::rgba(90, 96, 108, 85) : (focused ? kGold : accent),
                              focused ? 3 : 2, 18);
            if (auto img = getCardAssetScaled(chipAsset, 84, 84)) {
                canvas.drawImage(*img, r.x + (r.w - 84) / 2, r.y + 24, enabled ? 255 : 100, 0);
            }
            const int lw = fonts.bold.measure(lbl, 22);
            fonts.bold.drawTruncated(canvas, lbl, r.x + std::max(8, (r.w - lw) / 2), r.y + 132, 22, r.w - 16,
                                     enabled ? (focused ? kGold : kTextPrimary) : kTextDim);
        };

        drawChipPreset(R.presetMin, "poker/chip_blue.png", loftText("Min"), kBlue, canAggro,
                       focusIdx_ == static_cast<int>(FocusTarget::PresetMin));
        drawChipPreset(R.presetHalf, "poker/chip_green.png", loftText("1/2 Pote"), kEmerald, canAggro,
                       focusIdx_ == static_cast<int>(FocusTarget::PresetHalfPot));
        drawChipPreset(R.presetPot, "poker/chip_red.png", loftText("Pote"), kDanger, canAggro,
                       focusIdx_ == static_cast<int>(FocusTarget::PresetPot));
        drawChipPreset(R.presetAllIn, "poker/chip_black.png", loftText("All-In"), kGold, canAggro || la.canAllIn,
                       focusIdx_ == static_cast<int>(FocusTarget::PresetAllIn));
    } else {
        const ui::Rect waitCard{644, 390, 594, 180};
        canvas.fillRect(waitCard, ui::rgba(18, 13, 10, 236), 22);
        canvas.strokeRect(waitCard, kGoldBorder, 2, 22);
        drawCasinoChipStack(canvas, waitCard.x + 64, waitCard.y + 124, std::max(20, engine_.potTotal()), 42);
        const std::string waitTxt = (engine_.currentSeat() >= 0 && engine_.currentSeat() < engine_.numSeats())
            ? loftFormatText("Vez de %1...", engine_.seat(engine_.currentSeat()).displayName)
            : loftText("Distribuindo cartas...");
        fonts.bold.drawTruncated(canvas, waitTxt, waitCard.x + 126,
                                 fonts.bold.centeredY(waitCard.y, waitCard.h, 28), 28, waitCard.w - 148, kGold);
    }
}

bool PokerUi::handleSecondaryTouch(int x, int y, bool down) {
    if (!started_ || !down) return false;
    const PokerSecondaryRects R{};

    if (dialog_ != Dialog::None) return dialogPointer(x, y, 1280, 960);
    if (ptIn(x, y, R.exitTopBtn)) {
        requestExit();
        return true;
    }
    if (watching()) {
        if (ptIn(x, y, R.spectateExitBtn)) {
            requestExit();
        }
        return true;
    }
    if (!casual_ && ptIn(x, y, R.newMatchTopBtn)) {
        startRematchFromCurrentSeats();
        return true;
    }
    if (stakesMode && !watching() && !engine_.isMatchOver() && ptIn(x, y, R.newMatchTopBtn) && onRequestRebuy) {
        onRequestRebuy();
        return true;
    }

    if (engine_.isMatchOver()) {
        const ui::Rect& nextBtn = casual_ ? R.matchRematchBtn : R.nextHandBtn;
        const ui::Rect& exitBtn = casual_ ? R.matchExitBtn : R.exitGameBtn;
        if ((!casual_ || !ready) && ptIn(x, y, nextBtn)) {
            focusIdx_ = static_cast<int>(FocusTarget::NextHandOrMatch);
            return executeFocusedAction();
        }
        if (ptIn(x, y, exitBtn)) {
            requestExit();
            return true;
        }
        return false;
    }
    if (engine_.isHandOver()) {
        if ((!casual_ || !ready) && ptIn(x, y, R.nextHandBtn)) {
            focusIdx_ = static_cast<int>(FocusTarget::NextHandOrMatch);
            return executeFocusedAction();
        }
        if (ptIn(x, y, R.exitGameBtn)) {
            requestExit();
            return true;
        }
        return false;
    }

    if (!canAct()) return false;
    const int seat = engine_.currentSeat();
    const LegalPokerActions la = engine_.legalActions(seat);
    const bool canAggro = la.canBet || la.canRaise;
    const int bb = std::max(1, engine_.currentBigBlind());

    if (ptIn(x, y, R.foldBtn) && la.canFold) {
        betDrawerOpen_ = false;
        focusIdx_ = static_cast<int>(FocusTarget::Fold);
        return executeFocusedAction();
    }
    if (ptIn(x, y, R.checkCallBtn) && (la.canCheck || la.canCall)) {
        betDrawerOpen_ = false;
        focusIdx_ = static_cast<int>(FocusTarget::CheckCall);
        return executeFocusedAction();
    }
    if (ptIn(x, y, R.betRaiseBtn) && (canAggro || la.canAllIn)) {
        betDrawerOpen_ = false;
        return submitCurrentBetOrRaise();
    }
    if (canAggro && ptIn(x, y, R.minusBtn)) {
        adjustRaiseTarget(-bb);
        return true;
    }
    if (canAggro && ptIn(x, y, R.plusBtn)) {
        adjustRaiseTarget(+bb);
        return true;
    }
    if (canAggro && ptIn(x, y, R.presetMin)) {
        raiseTarget_ = la.minBetOrRaiseTo;
        return true;
    }
    if (canAggro && ptIn(x, y, R.presetHalf)) {
        raiseTarget_ = std::clamp(std::max(la.minBetOrRaiseTo, engine_.potTotal() / 2),
                                  la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
        return true;
    }
    if (canAggro && ptIn(x, y, R.presetPot)) {
        raiseTarget_ = std::clamp(std::max(la.minBetOrRaiseTo, engine_.potTotal()),
                                  la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
        return true;
    }
    if ((canAggro || la.canAllIn) && ptIn(x, y, R.presetAllIn)) {
        raiseTarget_ = la.maxBetOrRaiseTo;
        return true;
    }
    return false;
}

void PokerUi::releaseCaches() {
    for (auto& img : cachedAvatars_) img = ui::Image{};
    {
        auto& cache = pokerTableBackdropCache();
        std::lock_guard<std::mutex> lock(cache.mu);
        cache.img.reset();
        cache.boxW = cache.boxH = 0;
    }
    releaseCardAssetCaches();
}

} // namespace xc::loft::cards
