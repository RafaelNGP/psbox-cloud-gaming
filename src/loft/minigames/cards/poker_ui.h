// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "loft/loft_types.h"
#include "loft/minigames/cards/poker_engine.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"

namespace xc::loft::cards {

class PokerUi {
public:
    PokerUi() = default;

    void startNewMatch(const AvatarConfig& humanAvatar,
                       const std::string& humanName,
                       uint32_t seed = 0x504F4B52u);

    void update(float dtSeconds);
    void handleInput(const ui::NavInput& nav);
    bool handlePointer(int x, int y, bool clicked, int wheelDelta = 0);
    void render(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const;

    bool hasActiveMatch() const { return started_; }
    bool consumeExitRequest();
    bool consumePendingWinGold(int& outGold); // Returns true once when human wins match (outGold = kMinigameWinGold)

    PokerEngine& engine() { return engine_; }
    const PokerEngine& engine() const { return engine_; }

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
        NextHandOrMatch = 9,
        ExitToLoft = 10
    };

    void syncTurnDefaults();
    void adjustRaiseTarget(int delta);
    bool executeFocusedAction();
    void rebuildAvatarCache();

    PokerEngine engine_;
    std::array<AvatarConfig, 6> seatAvatars_{};
    std::array<ui::Image, 6> cachedAvatars_{};
    bool started_ = false;
    bool exitRequested_ = false;

    int focusIdx_ = 1; // Default safe focus: Check/Call
    int raiseTarget_ = 20;
    int lastSyncedSeat_ = -1;
    int lastSyncedHand_ = -1;
    PokerStreet lastSyncedStreet_ = PokerStreet::MatchOver;
    float botThinkTimer_ = 0.0f;
    uint32_t rematchCounter_ = 0;
    static constexpr float kBotStepIntervalSec = 0.55f;
};

} // namespace xc::loft::cards
