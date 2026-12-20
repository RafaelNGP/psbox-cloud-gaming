// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <string>

#include "loft/loft_map.h"
#include "loft/loft_types.h"
#include "ui/nav_input.h"
#include "ui/canvas.h"

namespace xc::loft {

class LoftAvatar {
public:
    LoftAvatar();

    void resetPosition(float worldX, float worldY, Facing f = Facing::Up);

    // 60 FPS update: movement with sliding collision, sitting auto-stand on move,
    // 90s consumable hold timer + periodic sipping animation, and emote expiration.
    void update(float dtSeconds, const ui::NavInput& input, const LoftMap& map);

    // Passive frame timer tick (consumables, emotes, and brief idle-stop grace)
    // without wiping active walk animation phase between handleInput() and render().
    void tickPassive(float dtSeconds);

    // Sit on a multi-slot sofa (chooses closest free slot and faces sofa's orientation)
    bool sitOnSofa(const PlacedItem& sofa, const std::string& occupiedByPeerUid = "", int occupiedPeerSlot = -1, unsigned occupiedSlots = 0);
    void standUp();

    // Pick up food/drink consumable:
    // - If already holding the SAME catalogId, returns false (blocked: must finish first!)
    // - If empty-handed or holding a DIFFERENT catalogId, switches and returns true.
    bool tryHoldConsumable(const std::string& catalogId, const std::string& kind, ui::Color color);
    void clearConsumable() { held_ = HeldConsumable{}; }

    void triggerEmote(const std::string& emoteId, float durationSec = 3.5f);

    // Probe point in front of avatar for interaction / physical removal
    std::pair<float, float> interactionProbePoint() const;
    const PlacedItem* checkInteraction(const LoftMap& map, bool onlyInteractive = true) const;

    // Accessors
    float x() const { return x_; }
    float y() const { return y_; }
    Facing facing() const { return facing_; }
    void setFacing(Facing f) { facing_ = f; }
    bool isMoving() const { return isMoving_; }
    float animPhase() const { return animPhase_; }

    bool isSitting() const { return !sittingOnUid_.empty(); }
    const std::string& sittingOnUid() const { return sittingOnUid_; }
    int seatSlot() const { return seatSlot_; }

    const HeldConsumable& heldConsumable() const { return held_; }
    const std::string& activeEmote() const { return activeEmote_; }
    float emoteRemainingSec() const { return emoteRemainSec_; }

private:
    float x_ = 12.5f * kTileSize;
    float y_ = 12.5f * kTileSize;
    float prevStandX_ = 12.5f * kTileSize;
    float prevStandY_ = 12.5f * kTileSize;
    float speed_ = 128.0f;
    Facing facing_ = Facing::Up;
    bool isMoving_ = false;
    float animPhase_ = 0.0f;
    float moveHoldSec_ = 0.0f;

    std::string sittingOnUid_;
    int seatSlot_ = -1;

    HeldConsumable held_;
    std::string activeEmote_;
    float emoteRemainSec_ = 0.0f;
};

} // namespace xc::loft
