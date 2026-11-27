// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/cards/poker_ui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

#include "loft/loft_renderer.h"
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
    c.fillRect({r.x + 3, r.y + 5, r.w, r.h}, ui::rgba(0, 0, 0, 120), 10);
    c.fillRect(r, ui::rgba(248, 250, 252), 10);
    c.strokeRect(r, ui::rgba(203, 213, 225), 1, 10);

    const bool red = (card.suit == PokerSuit::Hearts || card.suit == PokerSuit::Diamonds);
    const ui::Color ink = red ? ui::rgba(220, 38, 38) : ui::rgba(15, 23, 42);
    const std::string rank = card.rankStr();

    const int cornerPx = (r.w >= 86) ? 20 : 15;
    fonts.bold.draw(c, rank, r.x + 8, r.y + 6, cornerPx, ink);
    drawSuitIcon(c, card.suit, r.x + 15, r.y + 6 + cornerPx + 7, (r.w >= 86) ? 6 : 4, ink);

    // Center suit emblem
    const int centerSz = (r.w >= 86) ? 17 : 12;
    drawSuitIcon(c, card.suit, r.x + r.w / 2, r.y + r.h / 2 + 8, centerSz, ink);

    if (dimmed) {
        c.fillRect(r, ui::rgba(10, 15, 25, 130), 10);
    }
}

void drawPokerCardBack(ui::Canvas& c, ui::Rect r, bool dimmed) {
    c.fillRect({r.x + 2, r.y + 4, r.w, r.h}, ui::rgba(0, 0, 0, 110), 8);
    c.fillRect(r, ui::rgba(248, 250, 252), 8);
    ui::Rect inner{r.x + 4, r.y + 4, std::max(4, r.w - 8), std::max(4, r.h - 8)};
    c.fillRect(inner, ui::rgba(30, 41, 59), 6);
    c.strokeRect(inner, ui::rgba(220, 38, 38, 190), 2, 6);
    c.strokeRect({inner.x + 5, inner.y + 5, std::max(2, inner.w - 10), std::max(2, inner.h - 10)},
                 ui::rgba(250, 204, 21, 115), 1, 4);
    if (dimmed) {
        c.fillRect(r, ui::rgba(8, 12, 20, 145), 8);
    }
}

struct PokerLayout {
    ui::Rect box;
    ui::Rect tableRect;
    std::array<ui::Rect, 5> communityCards;

    // Action bar controls (when waiting for human)
    ui::Rect foldBtn;
    ui::Rect checkCallBtn;
    ui::Rect betRaiseBtn;
    ui::Rect minusBtn;
    ui::Rect readoutBox;
    ui::Rect plusBtn;
    ui::Rect presetMinBtn;
    ui::Rect presetHalfPotBtn;
    ui::Rect presetPotBtn;
    ui::Rect presetAllInBtn;

    // End-of-hand / match-over controls
    ui::Rect nextHandBtn;
    ui::Rect exitBtn;

    // Header New Match button
    ui::Rect newMatchBtn;

    explicit PokerLayout(int cw, int ch) {
        const int w = std::min(1700, cw - 80);
        const int h = std::min(904, ch - 160);
        box = {(cw - w) / 2, 88 + std::max(0, (ch - 160 - h) / 2), w, h};

        tableRect = {box.x + (box.w - 1160) / 2, box.y + 188, 1160, 420};

        const int ccW = 94;
        const int ccH = 132;
        const int ccGap = 16;
        const int ccTotalW = 5 * ccW + 4 * ccGap;
        const int ccStartX = box.x + (box.w - ccTotalW) / 2;
        const int ccY = tableRect.y + 86;
        for (int i = 0; i < 5; ++i) {
            communityCards[static_cast<std::size_t>(i)] = {ccStartX + i * (ccW + ccGap), ccY, ccW, ccH};
        }

        const int barX = box.x + (box.w - 1440) / 2;
        const int row1Y = box.y + box.h - 128;
        int curX = barX + 18;
        foldBtn = {curX, row1Y, 210, 48};       curX += 226;
        checkCallBtn = {curX, row1Y, 280, 48};  curX += 296;
        betRaiseBtn = {curX, row1Y, 320, 48};   curX += 336;
        minusBtn = {curX, row1Y, 54, 48};       curX += 64;
        readoutBox = {curX, row1Y, 174, 48};    curX += 184;
        plusBtn = {curX, row1Y, 54, 48};

        const int row2Y = row1Y + 58;
        int pX = barX + 18;
        presetMinBtn = {pX, row2Y, 116, 38};     pX += 128;
        presetHalfPotBtn = {pX, row2Y, 128, 38}; pX += 140;
        presetPotBtn = {pX, row2Y, 116, 38};     pX += 128;
        presetAllInBtn = {pX, row2Y, 122, 38};

        nextHandBtn = {box.x + box.w / 2 - 270, row1Y + 18, 280, 52};
        exitBtn = {box.x + box.w / 2 + 26, row1Y + 18, 240, 52};
        newMatchBtn = {box.x + box.w - 208, box.y + 14, 184, 34};
    }

    ui::Rect seatPod(int seatIdx, int numSeats) const {
        if (numSeats <= 2) {
            if (seatIdx == 0) return {box.x + (box.w - 680) / 2, tableRect.y + tableRect.h + 12, 680, 132};
            return {box.x + (box.w - 360) / 2, box.y + 68, 360, 110};
        }
        if (numSeats == 3) {
            if (seatIdx == 0) return {box.x + (box.w - 680) / 2, tableRect.y + tableRect.h + 12, 680, 132};
            if (seatIdx == 1) return {box.x + 18, tableRect.y + 132, 240, 154};
            return {box.x + box.w - 258, tableRect.y + 132, 240, 154};
        }
        if (numSeats == 4) {
            switch (seatIdx) {
                case 0: return {box.x + (box.w - 680) / 2, tableRect.y + tableRect.h + 12, 680, 132};
                case 1: return {box.x + 18, tableRect.y + 132, 236, 154};
                case 2: return {box.x + (box.w - 340) / 2, box.y + 68, 340, 110};
                case 3: return {box.x + box.w - 254, tableRect.y + 132, 236, 154};
            }
        }
        // 5 or 6 seats
        if (seatIdx == 0) return {box.x + (box.w - 680) / 2, tableRect.y + tableRect.h + 12, 680, 132};
        if (seatIdx == 1) return {box.x + 18, tableRect.y + 132, 236, 154};
        if (seatIdx == numSeats - 1) return {box.x + box.w - 254, tableRect.y + 132, 236, 154};
        const int topCount = std::max(1, numSeats - 3);
        const int topIdx = seatIdx - 2;
        const int topSpan = topCount * 320 + (topCount - 1) * 32;
        const int topStartX = box.x + (box.w - topSpan) / 2;
        return {topStartX + topIdx * 352, box.y + 68, 320, 110};
    }

    ui::Rect betChipPos(int seatIdx, int numSeats) const {
        if (numSeats == 4) {
            switch (seatIdx) {
                case 0: return {box.x + box.w / 2 - 70, tableRect.y + tableRect.h - 58, 140, 28};
                case 1: return {tableRect.x + 34, tableRect.y + 192, 136, 28};
                case 2: return {box.x + box.w / 2 - 70, tableRect.y + 10, 140, 28};
                case 3: return {tableRect.x + tableRect.w - 170, tableRect.y + 192, 136, 28};
            }
        }
        const ui::Rect pod = seatPod(seatIdx, numSeats);
        const int cx = pod.x + pod.w / 2;
        const int cy = pod.y + pod.h / 2;
        const int tcx = tableRect.x + tableRect.w / 2;
        const int tcy = tableRect.y + tableRect.h / 2;
        const int bx = std::clamp(cx + (tcx - cx) / 3, tableRect.x + 28, tableRect.x + tableRect.w - 164);
        const int by = std::clamp(cy + (tcy - cy) / 3, tableRect.y + 12, tableRect.y + tableRect.h - 40);
        return {bx - 68, by - 14, 136, 28};
    }
};

void drawActionButton(ui::Canvas& c, const ui::Fonts& fonts, ui::Rect r,
                      const std::string& label, bool enabled, bool focused, ui::Color accent) {
    if (!enabled) {
        c.fillRect(r, ui::rgba(15, 23, 42, 175), 10);
        c.strokeRect(r, ui::rgba(51, 65, 85, 130), 1, 10);
        const int w = fonts.semibold.measure(label, 17);
        fonts.semibold.drawTruncated(c, label, r.x + std::max(8, (r.w - w) / 2),
                                     fonts.semibold.centeredY(r.y, r.h, 17), 17, r.w - 16, ui::rgba(100, 116, 139));
        return;
    }

    if (focused) {
        c.fillRect({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, ui::withAlpha(kGold, 80), 12);
    }
    c.fillRect(r, focused ? ui::withAlpha(accent, 70) : ui::rgba(20, 30, 48, 236), 10);
    c.strokeRect(r, focused ? kGold : ui::withAlpha(accent, 195), focused ? 2 : 1, 10);

    const int px = (r.w <= 70) ? 22 : 17;
    const int w = fonts.bold.measure(label, px);
    fonts.bold.drawTruncated(c, label, r.x + std::max(8, (r.w - w) / 2),
                             fonts.bold.centeredY(r.y, r.h, px), px, r.w - 16, kTextPrimary);
}

} // namespace

void PokerUi::startNewMatch(const AvatarConfig& humanAvatar,
                            const std::string& humanName,
                            uint32_t seed) {
    const uint32_t serverSeed = beginVerifiedMatch ? beginVerifiedMatch() : 0;
    recording_ = serverSeed != 0;
    replayMoves_.clear();
    verifiedReward_ = 0;
    engine_.reseed(recording_ ? serverSeed : seed);
    engine_.startNewMatch(4, 1000, 10, 20, humanName, &humanAvatar);
    started_ = true;
    exitRequested_ = false;
    botThinkTimer_ = 0.0f;
    lastSyncedSeat_ = -1;
    lastSyncedHand_ = -1;
    lastSyncedStreet_ = PokerStreet::MatchOver;
    rebuildAvatarCache();
    syncTurnDefaults();
}

void PokerUi::recordAction(int seat, PokerAction action) {
    if (engine_.submitAction(seat, action) && recording_) {
        replayMoves_.push_back(action);
    }
}

void PokerUi::rebuildAvatarCache() {
    const int n = std::min<int>(engine_.numSeats(), static_cast<int>(seatAvatars_.size()));
    for (int i = 0; i < n; ++i) {
        seatAvatars_[static_cast<std::size_t>(i)] = engine_.seat(i).avatarConfig;
        cachedAvatars_[static_cast<std::size_t>(i)] =
            LoftRenderer::renderAvatarSprite(seatAvatars_[static_cast<std::size_t>(i)], Facing::Down, 64);
    }
}

void PokerUi::syncTurnDefaults() {
    if (engine_.isHandOver()) {
        if (focusIdx_ != static_cast<int>(FocusTarget::NextHandOrMatch) &&
            focusIdx_ != static_cast<int>(FocusTarget::ExitToLoft)) {
            focusIdx_ = static_cast<int>(FocusTarget::NextHandOrMatch);
        }
        lastSyncedSeat_ = -1;
        lastSyncedHand_ = engine_.handNumber();
        lastSyncedStreet_ = engine_.street();
        return;
    }

    if (!engine_.isWaitingForHuman()) {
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
        raiseTarget_ = la.minBetOrRaiseTo;
        focusIdx_ = static_cast<int>(FocusTarget::CheckCall);
    } else if (la.canBet || la.canRaise) {
        raiseTarget_ = std::clamp(raiseTarget_, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
    } else {
        raiseTarget_ = la.maxBetOrRaiseTo;
    }
}

void PokerUi::adjustRaiseTarget(int delta) {
    if (!engine_.isWaitingForHuman()) return;
    const LegalPokerActions la = engine_.legalActions(engine_.currentSeat());
    if (!la.canBet && !la.canRaise) return;
    raiseTarget_ = std::clamp(raiseTarget_ + delta, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
}

bool PokerUi::executeFocusedAction() {
    if (engine_.isHandOver()) {
        if (focusIdx_ == static_cast<int>(FocusTarget::ExitToLoft)) {
            exitRequested_ = true;
            return true;
        }
        if (engine_.isMatchOver()) {
            const auto& seats = engine_.seats();
            const AvatarConfig av = seats.empty() ? AvatarConfig{} : seats[0].avatarConfig;
            const std::string name = seats.empty() ? "Player" : seats[0].displayName;
            const uint32_t nextSeed = 0x504F4B52u ^
                                      static_cast<uint32_t>(engine_.handNumber() * 977u) ^
                                      (++rematchCounter_ * 0x9E3779B9u);
            startNewMatch(av, name, nextSeed);
        } else {
            if (engine_.startNextHand() && recording_) {
                replayMoves_.push_back({PokerActionType::NextHand, 0});
            }
            botThinkTimer_ = 0.0f;
            syncTurnDefaults();
        }
        return true;
    }

    if (!engine_.isWaitingForHuman()) {
        return false;
    }

    const int seat = engine_.currentSeat();
    const LegalPokerActions la = engine_.legalActions(seat);
    const auto target = static_cast<FocusTarget>(focusIdx_);

    switch (target) {
        case FocusTarget::Fold:
            if (la.canFold) {
                recordAction(seat, PokerAction{PokerActionType::Fold, 0});
                syncTurnDefaults();
                return true;
            }
            break;

        case FocusTarget::CheckCall:
            if (la.canCheck) {
                recordAction(seat, PokerAction{PokerActionType::Check, 0});
                syncTurnDefaults();
                return true;
            }
            if (la.canCall) {
                recordAction(seat, PokerAction{PokerActionType::Call, 0});
                syncTurnDefaults();
                return true;
            }
            break;

        case FocusTarget::BetRaise:
            if (la.canBet) {
                const int amt = std::clamp(raiseTarget_, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
                recordAction(seat, PokerAction{PokerActionType::Bet, amt});
                syncTurnDefaults();
                return true;
            }
            if (la.canRaise) {
                const int amt = std::clamp(raiseTarget_, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
                recordAction(seat, PokerAction{PokerActionType::Raise, amt});
                syncTurnDefaults();
                return true;
            }
            if (la.canAllIn && !la.canBet && !la.canRaise) {
                recordAction(seat, PokerAction{PokerActionType::AllIn, 0});
                syncTurnDefaults();
                return true;
            }
            break;

        case FocusTarget::StepMinus:
            adjustRaiseTarget(-engine_.currentBigBlind());
            return true;

        case FocusTarget::StepPlus:
            adjustRaiseTarget(engine_.currentBigBlind());
            return true;

        case FocusTarget::PresetMin:
            if (la.canBet || la.canRaise) {
                raiseTarget_ = la.minBetOrRaiseTo;
            }
            return true;

        case FocusTarget::PresetHalfPot:
            if (la.canBet || la.canRaise) {
                const int sBet = engine_.seat(seat).currentBet;
                const int want = std::max(la.minBetOrRaiseTo,
                                          std::max(engine_.currentHighestBet(), sBet) + std::max(engine_.currentBigBlind(), engine_.potTotal() / 2));
                raiseTarget_ = std::clamp(want, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
            }
            return true;

        case FocusTarget::PresetPot:
            if (la.canBet || la.canRaise) {
                const int sBet = engine_.seat(seat).currentBet;
                const int want = std::max(la.minBetOrRaiseTo,
                                          std::max(engine_.currentHighestBet(), sBet) + std::max(engine_.currentBigBlind(), engine_.potTotal()));
                raiseTarget_ = std::clamp(want, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
            }
            return true;

        case FocusTarget::PresetAllIn:
            if (la.canBet || la.canRaise) {
                raiseTarget_ = la.maxBetOrRaiseTo;
            } else if (la.canAllIn) {
                recordAction(seat, PokerAction{PokerActionType::AllIn, 0});
                syncTurnDefaults();
            }
            return true;

        case FocusTarget::NextHandOrMatch:
        case FocusTarget::ExitToLoft:
            break;
    }

    return false;
}

void PokerUi::update(float dtSeconds) {
    if (!started_) return;
    if (!engine_.isHandOver() && engine_.isWaitingForBot()) {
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

    if (nav.back || nav.esc) {
        exitRequested_ = true;
        return;
    }

    if (nav.triangle) {
        const auto& seats = engine_.seats();
        const AvatarConfig av = seats.empty() ? AvatarConfig{} : seats[0].avatarConfig;
        const std::string name = seats.empty() ? "Player" : seats[0].displayName;
        const uint32_t nextSeed = 0x504F4B52u ^
                                  static_cast<uint32_t>(engine_.handNumber() * 977u) ^
                                  (++rematchCounter_ * 0x9E3779B9u);
        startNewMatch(av, name, nextSeed);
        return;
    }

    if (engine_.isHandOver()) {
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
    if (!engine_.isWaitingForHuman()) {
        if (nav.accept && engine_.isWaitingForBot()) {
            botThinkTimer_ = kBotStepIntervalSec;
            update(0.0f);
        }
        return;
    }

    syncTurnDefaults();
    const int seat = engine_.currentSeat();
    const LegalPokerActions la = engine_.legalActions(seat);

    if (nav.square) {
        if (la.canCheck) {
            recordAction(seat, PokerAction{PokerActionType::Check, 0});
        } else if (la.canCall) {
            recordAction(seat, PokerAction{PokerActionType::Call, 0});
        }
        syncTurnDefaults();
        return;
    }

    if (nav.l1) {
        adjustRaiseTarget(-engine_.currentBigBlind());
        return;
    }
    if (nav.r1) {
        adjustRaiseTarget(engine_.currentBigBlind());
        return;
    }

    static constexpr std::array<int, 5> kRow1 = {
        static_cast<int>(FocusTarget::Fold),
        static_cast<int>(FocusTarget::CheckCall),
        static_cast<int>(FocusTarget::BetRaise),
        static_cast<int>(FocusTarget::StepMinus),
        static_cast<int>(FocusTarget::StepPlus),
    };
    static constexpr std::array<int, 4> kRow2 = {
        static_cast<int>(FocusTarget::PresetMin),
        static_cast<int>(FocusTarget::PresetHalfPot),
        static_cast<int>(FocusTarget::PresetPot),
        static_cast<int>(FocusTarget::PresetAllIn),
    };

    auto findInRow = [](const auto& row, int val) -> int {
        for (int i = 0; i < static_cast<int>(row.size()); ++i) {
            if (row[static_cast<std::size_t>(i)] == val) return i;
        }
        return -1;
    };

    if (nav.up || nav.down) {
        const int r1 = findInRow(kRow1, focusIdx_);
        const int r2 = findInRow(kRow2, focusIdx_);
        if (r1 >= 0) {
            focusIdx_ = kRow2[static_cast<std::size_t>(std::min(r1, 3))];
        } else if (r2 >= 0) {
            focusIdx_ = kRow1[static_cast<std::size_t>(r2)];
        } else {
            focusIdx_ = static_cast<int>(FocusTarget::CheckCall);
        }
        return;
    }

    if (nav.left || nav.right) {
        const int dir = nav.right ? 1 : -1;
        const int r1 = findInRow(kRow1, focusIdx_);
        if (r1 >= 0) {
            const int next = (r1 + dir + static_cast<int>(kRow1.size())) % static_cast<int>(kRow1.size());
            focusIdx_ = kRow1[static_cast<std::size_t>(next)];
            return;
        }
        const int r2 = findInRow(kRow2, focusIdx_);
        if (r2 >= 0) {
            const int next = (r2 + dir + static_cast<int>(kRow2.size())) % static_cast<int>(kRow2.size());
            focusIdx_ = kRow2[static_cast<std::size_t>(next)];
            return;
        }
        focusIdx_ = static_cast<int>(FocusTarget::CheckCall);
        return;
    }

    if (nav.accept) {
        executeFocusedAction();
    }
}

bool PokerUi::handlePointer(int x, int y, bool clicked, int wheelDelta) {
    if (!started_) return false;
    const PokerLayout layout(1920, 1080);

    if (wheelDelta != 0 && engine_.isWaitingForHuman()) {
        adjustRaiseTarget(wheelDelta > 0 ? engine_.currentBigBlind() : -engine_.currentBigBlind());
        return true;
    }

    if (!clicked) {
        return false;
    }

    if (!pointInRect(x, y, layout.box)) {
        return false;
    }

    if (pointInRect(x, y, layout.newMatchBtn)) {
        const auto& seats = engine_.seats();
        const AvatarConfig av = seats.empty() ? AvatarConfig{} : seats[0].avatarConfig;
        const std::string name = seats.empty() ? "Player" : seats[0].displayName;
        const uint32_t nextSeed = 0x504F4B52u ^
                                  static_cast<uint32_t>(engine_.handNumber() * 977u) ^
                                  (++rematchCounter_ * 0x9E3779B9u);
        startNewMatch(av, name, nextSeed);
        return true;
    }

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

    if (!engine_.isWaitingForHuman()) {
        if (engine_.isWaitingForBot()) {
            botThinkTimer_ = kBotStepIntervalSec;
            update(0.0f);
        }
        return true;
    }

    const std::array<std::pair<ui::Rect, FocusTarget>, 9> targets = {{
        {layout.foldBtn, FocusTarget::Fold},
        {layout.checkCallBtn, FocusTarget::CheckCall},
        {layout.betRaiseBtn, FocusTarget::BetRaise},
        {layout.minusBtn, FocusTarget::StepMinus},
        {layout.plusBtn, FocusTarget::StepPlus},
        {layout.presetMinBtn, FocusTarget::PresetMin},
        {layout.presetHalfPotBtn, FocusTarget::PresetHalfPot},
        {layout.presetPotBtn, FocusTarget::PresetPot},
        {layout.presetAllInBtn, FocusTarget::PresetAllIn},
    }};
    for (const auto& [rect, target] : targets) {
        if (rect.w > 0 && pointInRect(x, y, rect)) {
            focusIdx_ = static_cast<int>(target);
            executeFocusedAction();
            return true;
        }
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

    const PokerLayout layout(canvas.width(), canvas.height());
    const ui::Rect box = layout.box;

    canvas.fillRect({0, 0, canvas.width(), canvas.height()}, kScrim);
    canvas.fillRect({box.x + 5, box.y + 8, box.w, box.h}, ui::rgba(0, 0, 0, 150), 22);
    canvas.gradientV(box, ui::rgba(13, 21, 35, 250), ui::rgba(8, 13, 24, 252));
    canvas.strokeRect(box, kEmeraldBorder, 2, 22);

    // Header bar (y = box.y + 12 .. box.y + 52)
    fonts.bold.draw(canvas, "PSBox Poker — Texas Hold'em", box.x + 28, box.y + 16, 23, kTextPrimary);

    const std::string handTxt = "Mao #" + std::to_string(engine_.handNumber());
    const int hw = fonts.bold.measure(handTxt, 14) + 24;
    ui::Rect handPill{box.x + 390, box.y + 16, hw, 30};
    canvas.fillRect(handPill, ui::rgba(255, 255, 255, 18), 15);
    canvas.strokeRect(handPill, kBorderMuted, 1, 15);
    fonts.bold.draw(canvas, handTxt, handPill.x + 12, fonts.bold.centeredY(handPill.y, handPill.h, 14), 14, kTextPrimary);

    const std::string blindTxt = "Blinds " + std::to_string(engine_.currentSmallBlind()) + " / " +
                                 std::to_string(engine_.currentBigBlind());
    const int bw = fonts.semibold.measure(blindTxt, 14) + 24;
    ui::Rect blindPill{handPill.x + handPill.w + 10, box.y + 16, bw, 30};
    canvas.fillRect(blindPill, kGoldBg, 15);
    canvas.strokeRect(blindPill, kGoldBorder, 1, 15);
    fonts.semibold.draw(canvas, blindTxt, blindPill.x + 12, fonts.semibold.centeredY(blindPill.y, blindPill.h, 14), 14, kGold);

    // 5-step Street Indicator
    static constexpr std::array<const char*, 5> kStreetLabels = {"Preflop", "Flop", "Turn", "River", "Showdown"};
    const int activeStreetIdx = std::min(4, static_cast<int>(engine_.street()));
    int sx = box.x + 770;
    for (int i = 0; i < 5; ++i) {
        const bool active = (i == activeStreetIdx);
        const int sw = fonts.semibold.measure(kStreetLabels[static_cast<std::size_t>(i)], 13) + 20;
        ui::Rect sp{sx, box.y + 17, sw, 28};
        canvas.fillRect(sp, active ? kEmeraldBg : ui::rgba(255, 255, 255, 10), 14);
        canvas.strokeRect(sp, active ? kEmerald : ui::rgba(71, 85, 105, 110), 1, 14);
        fonts.semibold.draw(canvas, kStreetLabels[static_cast<std::size_t>(i)], sp.x + 10,
                            fonts.semibold.centeredY(sp.y, sp.h, 13), 13,
                            active ? kEmerald : kTextDim);
        sx += sw + 8;
    }

    // Header New Match pill
    canvas.fillRect(layout.newMatchBtn, ui::rgba(59, 130, 246, 36), 15);
    canvas.strokeRect(layout.newMatchBtn, ui::rgba(59, 130, 246, 175), 1, 15);
    const std::string nmTxt = ui::formatPromptText("[Triangulo] Nova Mesa");
    const int nmW = fonts.semibold.measure(nmTxt, 13);
    fonts.semibold.draw(canvas, nmTxt, layout.newMatchBtn.x + (layout.newMatchBtn.w - nmW) / 2,
                        fonts.semibold.centeredY(layout.newMatchBtn.y, layout.newMatchBtn.h, 13), 13, kTextPrimary);

    // Oval Mahogany & Emerald Felt Table
    const ui::Rect tr = layout.tableRect;
    canvas.fillRect({tr.x - 10, tr.y - 10, tr.w + 20, tr.h + 20}, ui::rgba(0, 0, 0, 120), 215);
    canvas.fillRect(tr, ui::rgba(74, 42, 24), 210); // Mahogany rail
    canvas.strokeRect(tr, ui::rgba(217, 169, 78), 3, 210); // Brass trim
    ui::Rect felt{tr.x + 18, tr.y + 18, tr.w - 36, tr.h - 36};
    canvas.fillRect(felt, ui::rgba(14, 78, 54), 192);
    canvas.strokeRect({felt.x + 12, felt.y + 12, felt.w - 24, felt.h - 24}, ui::rgba(255, 255, 255, 36), 1, 180);

    // Pot & Side-Pot Pills (y = tr.y + 42)
    const auto& sidePots = engine_.liveSidePots();
    const std::string potTxt = "Pote Total: $ " + formatChips(engine_.potTotal());
    const int potW = fonts.bold.measure(potTxt, 16) + 32;
    ui::Rect potPill{tr.x + (tr.w - potW) / 2, tr.y + 42, potW, 32};
    canvas.fillRect(potPill, ui::rgba(8, 15, 26, 225), 16);
    canvas.strokeRect(potPill, kGoldBorder, 2, 16);
    fonts.bold.draw(canvas, potTxt, potPill.x + 16, fonts.bold.centeredY(potPill.y, potPill.h, 16), 16, kGold);

    if (sidePots.size() > 1) {
        std::string spTxt;
        for (std::size_t i = 0; i < sidePots.size(); ++i) {
            if (i > 0) spTxt += "  •  ";
            spTxt += (i == 0 ? "Principal: " : ("Lateral " + std::to_string(i) + ": ")) +
                     formatChips(sidePots[i].amount);
        }
        const int spW = std::min(tr.w - 140, fonts.semibold.measure(spTxt, 13) + 24);
        ui::Rect spPill{tr.x + (tr.w - spW) / 2, tr.y + 390, spW, 24};
        canvas.fillRect(spPill, ui::rgba(8, 15, 26, 200), 12);
        fonts.semibold.drawTruncated(canvas, spTxt, spPill.x + 12, fonts.semibold.centeredY(spPill.y, spPill.h, 13),
                                     13, spW - 24, kTextSecondary);
    }

    // 5 Community Cards
    const auto& cc = engine_.communityCards();
    for (int i = 0; i < 5; ++i) {
        const ui::Rect cr = layout.communityCards[static_cast<std::size_t>(i)];
        if (i < static_cast<int>(cc.size())) {
            drawPokerCardFace(canvas, fonts, cr, cc[static_cast<std::size_t>(i)], false);
        } else {
            canvas.fillRect(cr, ui::rgba(8, 36, 26, 155), 10);
            canvas.strokeRect(cr, ui::rgba(255, 255, 255, 38), 1, 10);
        }
    }

    // Hand Evaluation / Showdown Banner below community cards
    std::string tableBanner;
    ui::Color tableBannerCol = kTextSecondary;
    if (engine_.isHandOver()) {
        if (onlineRewards_ && engine_.isMatchOver() && engine_.matchWinnerSeat() == 0) {
            tableBanner = "Voce venceu a mesa de Poker!";
            if (verifiedReward_ > 0) tableBanner += " (+" + std::to_string(verifiedReward_) + " Gold)";
        } else {
            tableBanner = engine_.statusMessage();
        }
        tableBannerCol = kGold;
    } else if (!cc.empty()) {
        const int humanIdx = engine_.tableConfig().localHumanSeatIndex;
        if (humanIdx >= 0 && humanIdx < engine_.numSeats()) {
            const auto& hs = engine_.seat(humanIdx);
            if (!hs.folded && !hs.eliminated && hs.hasCards) {
                std::vector<PokerCard> cards = {hs.hand[0], hs.hand[1]};
                for (const auto& c : cc) cards.push_back(c);
                const EvaluatedHand eval = PokerEngine::evaluateBest(cards);
                tableBanner = "Sua mao: " + eval.categoryNamePt();
                tableBannerCol = kEmerald;
            } else {
                tableBanner = engine_.statusMessage();
            }
        }
    } else {
        tableBanner = engine_.statusMessage();
    }

    if (!tableBanner.empty()) {
        const int tbW = std::min(760, fonts.bold.measure(tableBanner, 16) + 34);
        ui::Rect tbPill{tr.x + (tr.w - tbW) / 2, tr.y + 236, tbW, 34};
        canvas.fillRect(tbPill, ui::rgba(8, 14, 24, 224), 17);
        canvas.strokeRect(tbPill, ui::withAlpha(tableBannerCol, 175), 1, 17);
        fonts.bold.drawTruncated(canvas, tableBanner, tbPill.x + 17,
                                 fonts.bold.centeredY(tbPill.y, tbPill.h, 16), 16, tbW - 34, tableBannerCol);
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
        const bool isHumanLocal = (i == engine_.tableConfig().localHumanSeatIndex) ||
                                  (s.type == PokerSeatType::Human && isTurn);

        ui::Color bg = isTurn ? ui::rgba(18, 42, 46, 240) : ui::rgba(14, 22, 36, 228);
        ui::Color border = isTurn ? kGold : (s.eliminated ? ui::rgba(71, 85, 105, 100) : kBorderMuted);
        if (isTurn) {
            const float pulse = 0.65f + 0.35f * std::sin(nowSeconds * 6.0f);
            canvas.fillRect({pod.x - 4, pod.y - 4, pod.w + 8, pod.h + 8},
                            ui::withAlpha(kGold, static_cast<uint8_t>(55.0f * pulse)), 16);
        }
        canvas.fillRect(pod, bg, 14);
        canvas.strokeRect(pod, border, isTurn ? 2 : 1, 14);

        // Avatar Bust
        const int avSz = (pod.h >= 125) ? 54 : 46;
        ui::Rect avBox{pod.x + 12, pod.y + 12, avSz, avSz};
        canvas.fillRect(avBox, ui::rgba(22, 32, 50), 10);
        canvas.strokeRect(avBox, ui::rgba(148, 163, 184, 120), 1, 10);
        if (i < static_cast<int>(cachedAvatars_.size()) && cachedAvatars_[static_cast<std::size_t>(i)].w > 0) {
            LoftRenderer::drawScaledSubImage(canvas,
                                             cachedAvatars_[static_cast<std::size_t>(i)],
                                             {14, 6, 36, 36},
                                             {avBox.x + 2, avBox.y + 2, avBox.w - 4, avBox.h - 4},
                                             s.eliminated ? 120 : 255);
        }

        // Name & SeatType badge ("Human" / "Bot")
        const int textX = avBox.x + avBox.w + 12;
        const char* kindLabel = (s.type == PokerSeatType::Human) ? "Human" : "Bot";
        const ui::Color kindCol = (s.type == PokerSeatType::Human) ? kEmerald : kBlue;
        const int kw = fonts.bold.measure(kindLabel, 11) + 14;
        const int maxNameW = std::max(60, pod.w - (textX - pod.x) - kw - 22);
        fonts.bold.drawTruncated(canvas, s.displayName, textX, pod.y + 12, 16, maxNameW,
                                 s.eliminated ? kTextDim : kTextPrimary);

        ui::Rect kindPill{textX + std::min(maxNameW, fonts.bold.measure(s.displayName, 16)) + 8,
                          pod.y + 11, kw, 20};
        canvas.fillRect(kindPill, ui::withAlpha(kindCol, 45), 10);
        canvas.strokeRect(kindPill, ui::withAlpha(kindCol, 180), 1, 10);
        fonts.bold.draw(canvas, kindLabel, kindPill.x + 7, fonts.bold.centeredY(kindPill.y, kindPill.h, 11), 11, kindCol);

        // Stack
        const std::string stackTxt = s.eliminated ? "Eliminado" : ("$ " + formatChips(s.chips));
        fonts.bold.draw(canvas, stackTxt, textX, pod.y + 36, 16, s.eliminated ? kDanger : kGold);

        // Dealer / Blind badges
        int badgeX = textX;
        const int badgeY = pod.y + 62;
        if (i == engine_.dealerSeat()) {
            ui::Rect dChip{badgeX, badgeY, 24, 24};
            canvas.fillCircle(static_cast<float>(dChip.x + 12), static_cast<float>(dChip.y + 12), 11.5f, kGold);
            fonts.bold.draw(canvas, "D", dChip.x + 7, fonts.bold.centeredY(dChip.y, dChip.h, 13), 13, ui::rgba(15, 23, 42));
            badgeX += 30;
        }
        if (i == engine_.smallBlindSeat() && !s.eliminated) {
            ui::Rect sb{badgeX, badgeY + 2, 30, 20};
            canvas.fillRect(sb, ui::rgba(59, 130, 246, 55), 8);
            fonts.bold.draw(canvas, "SB", sb.x + 5, fonts.bold.centeredY(sb.y, sb.h, 11), 11, kTextPrimary);
            badgeX += 35;
        } else if (i == engine_.bigBlindSeat() && !s.eliminated) {
            ui::Rect bb{badgeX, badgeY + 2, 30, 20};
            canvas.fillRect(bb, ui::rgba(234, 179, 8, 55), 8);
            fonts.bold.draw(canvas, "BB", bb.x + 5, fonts.bold.centeredY(bb.y, bb.h, 11), 11, kGold);
            badgeX += 35;
        }

        // Last Action Pill
        const int maxActW = (pod.w < 300) ? 112 : 140;
        if (!s.lastActionLabel.empty()) {
            const int lw = std::min(maxActW, fonts.semibold.measure(s.lastActionLabel, 12) + 16);
            ui::Rect actPill{pod.x + 12, pod.y + pod.h - 32, lw, 22};
            ui::Color actCol = kTextSecondary;
            if (s.folded) actCol = kDanger;
            else if (s.allIn) actCol = kGold;
            else if (s.lastActionLabel.rfind("Bet", 0) == 0 || s.lastActionLabel.rfind("Raise", 0) == 0) actCol = kEmerald;
            canvas.fillRect(actPill, ui::rgba(10, 15, 26, 215), 10);
            canvas.strokeRect(actPill, ui::withAlpha(actCol, 170), 1, 10);
            fonts.semibold.drawTruncated(canvas, s.lastActionLabel, actPill.x + 8,
                                         fonts.semibold.centeredY(actPill.y, actPill.h, 12), 12, lw - 16, actCol);
        } else if (isTurn) {
            ui::Rect turnPill{pod.x + 12, pod.y + pod.h - 32, 96, 22};
            canvas.fillRect(turnPill, kGoldBg, 10);
            canvas.strokeRect(turnPill, kGoldBorder, 1, 10);
            fonts.bold.draw(canvas, "A Jogar...", turnPill.x + 10,
                            fonts.bold.centeredY(turnPill.y, turnPill.h, 12), 12, kGold);
        }

        // Hole cards
        if (s.hasCards && !s.eliminated) {
            const bool faceUp = isHumanLocal || (revealShowdown && !s.folded);
            if (pod.w >= 500) {
                // Bottom Human large hole cards on right side of pod
                const int cwCard = 74;
                const int chCard = 104;
                const int cx0 = pod.x + pod.w - cwCard * 2 - 28;
                const int cy0 = pod.y + (pod.h - chCard) / 2;
                for (int cIdx = 0; cIdx < 2; ++cIdx) {
                    ui::Rect cr{cx0 + cIdx * (cwCard + 10), cy0, cwCard, chCard};
                    if (faceUp) drawPokerCardFace(canvas, fonts, cr, s.hand[static_cast<std::size_t>(cIdx)], s.folded);
                    else drawPokerCardBack(canvas, cr, s.folded);
                }
            } else {
                // Compact cards for side/top pods
                const int cwCard = (pod.w < 300) ? 40 : 46;
                const int chCard = (pod.w < 300) ? 58 : 64;
                const int gap = (pod.w < 300) ? 4 : 6;
                const int cx0 = pod.x + pod.w - cwCard * 2 - gap - 12;
                const int cy0 = pod.y + pod.h - chCard - 8;
                for (int cIdx = 0; cIdx < 2; ++cIdx) {
                    ui::Rect cr{cx0 + cIdx * (cwCard + gap), cy0, cwCard, chCard};
                    if (faceUp) drawPokerCardFace(canvas, fonts, cr, s.hand[static_cast<std::size_t>(cIdx)], s.folded);
                    else drawPokerCardBack(canvas, cr, s.folded);
                }
            }
        }

        // Street Bet Chip on felt
        if (s.currentBet > 0 && !engine_.isHandOver()) {
            const ui::Rect bp = layout.betChipPos(i, nSeats);
            const std::string betTxt = "Aposta: " + formatChips(s.currentBet);
            const int bwChip = std::min(bp.w + 20, fonts.bold.measure(betTxt, 13) + 20);
            ui::Rect chip{bp.x + (bp.w - bwChip) / 2, bp.y, bwChip, bp.h};
            canvas.fillRect(chip, ui::rgba(15, 23, 42, 232), 14);
            canvas.strokeRect(chip, kGoldBorder, 1, 14);
            fonts.bold.drawTruncated(canvas, betTxt, chip.x + 10,
                                     fonts.bold.centeredY(chip.y, chip.h, 13), 13, bwChip - 20, kGold);
        }
    }

    // Bottom Action Bar
    ui::Rect actionBar{box.x + (box.w - 1440) / 2, box.y + box.h - 140, 1440, 122};
    canvas.fillRect(actionBar, ui::rgba(12, 19, 32, 235), 14);
    canvas.strokeRect(actionBar, kBorderMuted, 1, 14);

    if (engine_.isHandOver()) {
        const std::string nextLbl = ui::formatPromptText(engine_.isMatchOver() ? "Nova Mesa [X]" : "Proxima Mao [X]");
        drawActionButton(canvas, fonts, layout.nextHandBtn, nextLbl, true,
                         focusIdx_ == static_cast<int>(FocusTarget::NextHandOrMatch), kEmerald);
        drawActionButton(canvas, fonts, layout.exitBtn, ui::formatPromptText("Sair ao Loft [O]"), true,
                         focusIdx_ == static_cast<int>(FocusTarget::ExitToLoft), kDanger);
    } else if (engine_.isWaitingForHuman()) {
        const int seat = engine_.currentSeat();
        const LegalPokerActions la = engine_.legalActions(seat);

        drawActionButton(canvas, fonts, layout.foldBtn, "Fold", la.canFold,
                         focusIdx_ == static_cast<int>(FocusTarget::Fold), kDanger);

        const std::string ccLbl = la.canCheck ? "Check" : ("Call " + formatChips(la.callAmount));
        drawActionButton(canvas, fonts, layout.checkCallBtn, ccLbl, la.canCheck || la.canCall,
                         focusIdx_ == static_cast<int>(FocusTarget::CheckCall), kBlue);

        const bool canAggro = la.canBet || la.canRaise;
        const std::string aggLbl = la.canBet
                                       ? ("Bet " + formatChips(raiseTarget_))
                                       : (la.canRaise ? ("Raise to " + formatChips(raiseTarget_))
                                                      : (la.canAllIn ? ("All-In " + formatChips(la.maxBetOrRaiseTo)) : "Raise"));
        drawActionButton(canvas, fonts, layout.betRaiseBtn, aggLbl, canAggro || la.canAllIn,
                         focusIdx_ == static_cast<int>(FocusTarget::BetRaise), kEmerald);

        drawActionButton(canvas, fonts, layout.minusBtn, "-", canAggro,
                         focusIdx_ == static_cast<int>(FocusTarget::StepMinus), kGold);
        canvas.fillRect(layout.readoutBox, ui::rgba(8, 13, 24, 240), 10);
        canvas.strokeRect(layout.readoutBox, kGoldBorder, 1, 10);
        const std::string roTxt = canAggro ? ("$ " + formatChips(raiseTarget_)) : "-";
        const int rowW = fonts.bold.measure(roTxt, 16);
        fonts.bold.drawTruncated(canvas, roTxt,
                                 layout.readoutBox.x + std::max(8, (layout.readoutBox.w - rowW) / 2),
                                 fonts.bold.centeredY(layout.readoutBox.y, layout.readoutBox.h, 16),
                                 16, layout.readoutBox.w - 16, kGold);
        drawActionButton(canvas, fonts, layout.plusBtn, "+", canAggro,
                         focusIdx_ == static_cast<int>(FocusTarget::StepPlus), kGold);

        drawActionButton(canvas, fonts, layout.presetMinBtn, "Min", canAggro,
                         focusIdx_ == static_cast<int>(FocusTarget::PresetMin), kBlue);
        drawActionButton(canvas, fonts, layout.presetHalfPotBtn, "1/2 Pot", canAggro,
                         focusIdx_ == static_cast<int>(FocusTarget::PresetHalfPot), kBlue);
        drawActionButton(canvas, fonts, layout.presetPotBtn, "Pot", canAggro,
                         focusIdx_ == static_cast<int>(FocusTarget::PresetPot), kBlue);
        drawActionButton(canvas, fonts, layout.presetAllInBtn, "All-In", canAggro || la.canAllIn,
                         focusIdx_ == static_cast<int>(FocusTarget::PresetAllIn), kGold);

        const std::string legend = ui::formatPromptText(
            "[</>] Escolher  •  [L1/R1] Aposta  •  [X] Confirmar  •  [Quadrado] Call/Check  •  [O] Sair");
        fonts.regular.drawTruncated(canvas, legend, layout.presetAllInBtn.x + layout.presetAllInBtn.w + 22,
                                    fonts.regular.centeredY(layout.presetAllInBtn.y, layout.presetAllInBtn.h, 14),
                                    14, actionBar.x + actionBar.w - (layout.presetAllInBtn.x + layout.presetAllInBtn.w + 38),
                                    kTextDim);
    } else {
        const std::string waitTxt = (engine_.currentSeat() >= 0 && engine_.currentSeat() < engine_.numSeats())
                                        ? ("Aguardando " + engine_.seat(engine_.currentSeat()).displayName + "...")
                                        : "Processando rodada...";
        const int ww = fonts.bold.measure(waitTxt, 18);
        fonts.bold.draw(canvas, waitTxt, actionBar.x + (actionBar.w - ww) / 2,
                        fonts.bold.centeredY(actionBar.y, actionBar.h, 18), 18, kGold);
    }
}

} // namespace xc::loft::cards
