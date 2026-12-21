// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Self-contained Loft solo doorstep Gift Box module (§22).
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "util/json.h"

namespace xc::loft {

class LoftScreen;

struct PendingGift {
    int id = 0;
    std::string campaignId;
    std::string sender;
    std::string kind;    // "gold", "furniture", "card", "booster"
    std::string itemKey; // furniture id or card id (@foil / @fullart optional)
    int amount = 1;
    std::string message;
    std::unordered_map<std::string, std::string> messages;
    int64_t createdAt = 0;
};

struct ClaimedGiftReveal {
    PendingGift gift;
    std::string rewardKind;
    int goldAmount = 0;
    std::string itemKey;
    int itemQty = 0;
    bool alreadyClaimed = false;
};

class LoftGifts {
public:
    void reset();
    void syncOnlineSnapshot(const json::Value& snapshot);
    void update(float dt);
    bool isAnimating() const { return revealOpen_ && revealAnimSec_ < 1.25f; }
    int pendingCount() const { return static_cast<int>(pending_.size()); }
    bool hasOverlay() const { return revealOpen_; }

    bool atSoloDoorGift(const LoftScreen& s) const;
    std::string prompt(const LoftScreen& s) const;
    bool claimNext(LoftScreen& s);

    void handleOverlayInput(LoftScreen& s, const ui::NavInput& nav);
    bool handleOverlayPointer(LoftScreen& s, int x, int y, bool clicked, int cw, int ch);
    void renderOverlay(const LoftScreen& s, ui::Canvas& canvas, const ui::Fonts& fonts) const;

private:
    std::vector<PendingGift> pending_;
    bool revealOpen_ = false;
    float revealAnimSec_ = 0.0f;
    bool claiming_ = false;
    int focusBtn_ = 0; // 0 = Primary (Próximo/Fechar), 1 = Fechar
    ClaimedGiftReveal reveal_{};
};

} // namespace xc::loft
