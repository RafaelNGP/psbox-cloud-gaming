// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "loft/loft_types.h"
#include "loft/minigames/kart/kart_engine.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"

namespace xc::loft::kart {

class KartUi {
public:
    KartUi() = default;

    void startNewRace(const AvatarConfig& playerAvatar,
                      const std::string& playerName,
                      uint32_t seed = 0x4B415254u);

    void update(float dtSeconds);
    void handleInput(const ui::NavInput& nav);
    bool handlePointer(int x, int y, bool clicked, int wheelDelta = 0);
    void render(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const;

    bool hasActiveRace() const { return started_; }
    bool isPaused() const { return paused_; }
    bool consumeExitRequest();
    bool consumePendingWinGold(int& outGold); // Returns true once when Player wins 1st place (outGold = kMinigameWinGold)

    KartEngine& engine() { return engine_; }
    const KartEngine& engine() const { return engine_; }

private:
    void rebuildAvatarCache();
    void triggerRematch();

    KartEngine engine_;
    AvatarConfig playerAvatar_{};
    std::string playerName_ = "Player";
    uint32_t baseSeed_ = 0x4B415254u;
    uint32_t rematchCounter_ = 0;

    bool started_ = false;
    bool paused_ = false;
    bool exitRequested_ = false;
    int pauseFocusBtn_ = 0;      // 0 = Continuar, 1 = Reiniciar, 2 = Sair ao Loft
    int finishFocusBtn_ = 0;     // 0 = Nova Corrida, 1 = Sair ao Loft
    float postFinishLockSec_ = 0.0f;
    float goBannerTimer_ = 0.0f;
    float rouletteTimer_ = 0.0f;
    KartInput pendingInput_{};

    std::array<std::array<ui::Image, 4>, 6> cachedAvatarFacings_{};
    mutable std::vector<uint32_t> mode7Fb_;
};

} // namespace xc::loft::kart
