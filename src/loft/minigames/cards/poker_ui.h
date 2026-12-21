// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include "media/loft_music.h"
#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "loft/loft_types.h"
#include "loft/minigames/cards/poker_engine.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "util/json.h"

namespace xc::loft::cards {

class PokerUi {
public:
    PokerUi() = default;

    void startNewMatch(const AvatarConfig& humanAvatar,
                       const std::string& humanName,
                       uint32_t seed = 0x504F4B52u);

    // The session owns turns, bot timing, and dealing. This UI sees only its seat's view.
    bool setCasualView(const json::Value& view, std::function<void(PokerAction)> submit);
    void clearCasualView();
    bool isCasual() const { return casual_; }
    int nextHandSeconds = 0;
    bool ready = false;
    std::string spectators;
    std::array<bool, 6> absent{};
    bool stakesMode = false;
    int availableCashout = 0;
    int committedInPot = 0;
    bool bustedOptions = false;
    std::array<int, 4> pendingRebuys{};
    std::function<void()> onRequestRebuy;
    std::function<void(const char*)> onBustedChoice;

    void update(float dtSeconds);
    media::CardAudioEvents takeAudioEvents();
    void handleInput(const ui::NavInput& nav);
    bool handlePointer(int x, int y, bool clicked, int wheelDelta = 0);
    void render(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const;
    void renderSecondary(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const;
    bool handleSecondaryTouch(int x, int y, bool down);
    void setCompact43(bool on) { compact43_ = on; }
    void setDualScreen(bool on) { dualScreen_ = on; }
    void releaseCaches();

    bool hasActiveMatch() const { return started_; }
    bool consumeExitRequest();
    bool consumePendingWinGold(int& outGold); // Returns true once when human wins match (outGold = kPokerWinGold)

    std::function<uint32_t()> beginVerifiedMatch;
    std::function<void()> onFirstHumanAction;
    void setOnlineRewards(bool enabled) { onlineRewards_ = enabled; }
    void setVerifiedReward(int reward) { verifiedReward_ = reward; }
    const std::vector<PokerAction>& replayMoves() const { return replayMoves_; }

    PokerEngine& engine() { return engine_; }
    const PokerEngine& engine() const { return engine_; }
    bool isBetDrawerOpen() const { return betDrawerOpen_; }
    void setBetDrawerOpen(bool open);

private:
    enum class FocusTarget {
        Fold = 0,
        CheckCall = 1,
        BetRaise = 2,
        StepMinus = 3,
        StepPlus = 4,
        PresetMin = 5,
        PresetHalfPot = 6,
        PresetPot = 7,
        PresetAllIn = 8,
        ConfirmBet = 9,
        CancelDrawer = 10,
        NextHandOrMatch = 11,
        ExitToLoft = 12
    };

    void startRematchFromCurrentSeats();
    void recordAction(int seat, PokerAction action);
    void syncTurnDefaults();
    void adjustRaiseTarget(int delta);
    bool submitCurrentBetOrRaise();
    bool executeFocusedAction();
    void rebuildAvatarCache();

    bool canAct() const;
    bool watching() const;
    void requestExit();
    void drawDialog(ui::Canvas& canvas, const ui::Fonts& fonts) const;
    bool dialogPointer(int x, int y, int width, int height);
    enum class Dialog { None, Exit, Eliminated, BustedStakes };
    Dialog dialog_ = Dialog::None;
    bool exitSelected_ = false;
    int bustedFocus_ = 0; // 0=Recomprar, 1=Assistir, 2=Sair
    std::array<int,4> ranks_{};
    bool casual_ = false;
    std::function<void(PokerAction)> submit_;
    std::array<bool, 6> greyed_{};

    PokerEngine engine_;
    std::vector<PokerAction> replayMoves_;
    bool recording_ = false;
    bool onlineRewards_ = false;
    int verifiedReward_ = 0;
    std::array<AvatarConfig, 6> seatAvatars_{};
    std::array<ui::Image, 6> cachedAvatars_{};
    bool started_ = false;
    bool humanActedInMatch_ = false;
    bool exitRequested_ = false;
    bool betDrawerOpen_ = false;
    bool compact43_ = false;
    bool dualScreen_ = false;

    int focusIdx_ = 2; // Default contextual prompt focus
    int raiseTarget_ = 20;
    int lastSyncedSeat_ = -1;
    int lastSyncedHand_ = -1;
    int chipHand_ = -1;
    std::array<int, 6> committed_{};
    struct PotChip {
        int seat, x, y, tierIndex;
        float remaining;
    };
    std::vector<PotChip> potChips_;
    void updatePotChips(float dt);
    float pulse_ = 0;
    int audioHand_ = 0;
    size_t audioBoardSize_ = 0;
    PokerStreet lastSyncedStreet_ = PokerStreet::MatchOver;
    float botThinkTimer_ = 0.0f;
    uint32_t rematchCounter_ = 0;
    static constexpr float kBotStepIntervalSec = 0.55f;
};

} // namespace xc::loft::cards
