// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/loft_avatar.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace xc::loft {

LoftAvatar::LoftAvatar() = default;

void LoftAvatar::resetPosition(float worldX, float worldY, Facing f) {
    x_ = worldX;
    y_ = worldY;
    prevStandX_ = worldX;
    prevStandY_ = worldY;
    facing_ = f;
    isMoving_ = false;
    animPhase_ = 0.0f;
    moveHoldSec_ = 0.0f;
    sittingOnUid_.clear();
    seatSlot_ = -1;
}

void LoftAvatar::tickPassive(float dtSeconds) {
    const float dt = std::max(0.0f, dtSeconds);
    if (dt <= 0.0f) return;

    // Update consumable hold timer and alternating sip/bite animation (0.8s active / 4.0s pause).
    if (held_.active()) {
        held_.remainSec -= dt;
        if (held_.remainSec <= 0.0f) {
            clearConsumable();
        } else {
            held_.sipTimer -= dt;
            while (held_.sipTimer <= 0.0f) {
                held_.sipping = !held_.sipping;
                held_.sipTimer += held_.sipping ? 0.8f : 4.0f;
            }
        }
    }

    // Update emote expiration.
    if (emoteRemainSec_ > 0.0f) {
        emoteRemainSec_ -= dt;
        if (emoteRemainSec_ <= 0.0f) {
            emoteRemainSec_ = 0.0f;
            activeEmote_.clear();
        }
    }

    // Brief grace window so render()-time update() calls never reset walk animPhase_
    // between consecutive input ticks, while releasing movement stops cleanly.
    if (moveHoldSec_ > 0.0f) {
        moveHoldSec_ -= dt;
        if (moveHoldSec_ <= 0.0f) {
            moveHoldSec_ = 0.0f;
            isMoving_ = false;
            animPhase_ = 0.0f;
        }
    }
}

void LoftAvatar::update(float dtSeconds, const ui::NavInput& input, const LoftMap& map) {
    const float dt = std::max(0.0f, dtSeconds);

    // Update consumable hold timer and alternating sip/bite animation (0.8s active / 4.0s pause).
    if (held_.active()) {
        held_.remainSec -= dt;
        if (held_.remainSec <= 0.0f) {
            clearConsumable();
        } else {
            held_.sipTimer -= dt;
            while (held_.sipTimer <= 0.0f) {
                held_.sipping = !held_.sipping;
                held_.sipTimer += held_.sipping ? 0.8f : 4.0f;
            }
        }
    }

    // Update emote expiration.
    if (emoteRemainSec_ > 0.0f) {
        emoteRemainSec_ -= dt;
        if (emoteRemainSec_ <= 0.0f) {
            emoteRemainSec_ = 0.0f;
            activeEmote_.clear();
        }
    }

    // Read movement from stickX/stickY, rawLX/rawLY fallback, and directional buttons.
    float ax = input.stickX;
    float ay = input.stickY;
    if (std::abs(ax) < 0.05f && std::abs(ay) < 0.05f) {
        ax = (std::abs(input.rawLX) >= 0.25f) ? input.rawLX : 0.0f;
        ay = (std::abs(input.rawLY) >= 0.25f) ? input.rawLY : 0.0f;
    }
    if (input.left) ax -= 1.0f;
    if (input.right) ax += 1.0f;
    if (input.up) ay -= 1.0f;
    if (input.down) ay += 1.0f;

    ax = std::clamp(ax, -1.0f, 1.0f);
    ay = std::clamp(ay, -1.0f, 1.0f);

    const bool hasMoveInput = (std::abs(ax) > 0.01f || std::abs(ay) > 0.01f);
    if (!hasMoveInput) {
        isMoving_ = false;
        animPhase_ = 0.0f;
        moveHoldSec_ = 0.0f;
        return;
    }

    const float mag = std::hypot(ax, ay);
    if (mag > 1.0f) {
        ax /= mag;
        ay /= mag;
    }

    // Automatically stand up from a sofa when the player moves.
    if (isSitting()) {
        standUp();
    }

    // Diagonal steps face sideways. Keep that facing through small stick
    // variations until the vertical component clearly dominates.
    const bool facingSideways = facing_ == Facing::Left || facing_ == Facing::Right;
    const float sidewaysThreshold = facingSideways ? 0.50f : 0.65f;
    if (std::abs(ax) >= std::abs(ay) * sidewaysThreshold) {
        facing_ = (ax > 0.0f) ? Facing::Right : Facing::Left;
    } else {
        facing_ = (ay > 0.0f) ? Facing::Down : Facing::Up;
    }

    // Independent X/Y sliding collision against the map's 20x12 foot hitbox.
    const float oldX = x_;
    const float oldY = y_;
    const float moveX = ax * speed_ * dt;
    const float moveY = ay * speed_ * dt;
    const float maxDisp = std::max(std::abs(moveX), std::abs(moveY));
    const int steps = std::max(1, static_cast<int>(std::ceil(maxDisp / 8.0f)));
    const float stepX = moveX / static_cast<float>(steps);
    const float stepY = moveY / static_cast<float>(steps);

    // Gently push out if avatar spawned or loaded slightly inside a side-wall or tightened furniture collider
    const float tw = static_cast<float>(map.tileWidth() > 0 ? map.tileWidth() : kTileSize);
    if (map.width() > 2) {
        x_ = std::clamp(x_, 1.0f * tw + 18.5f, static_cast<float>(map.width() - 1) * tw - 18.5f);
    }
    if (!map.isWorldFootWalkable(x_, y_)) {
        bool nudged = false;
        for (int rad = 2; rad <= 36 && !nudged; rad += 2) {
            const float r = static_cast<float>(rad);
            const std::pair<float, float> dirs[] = {
                {0.0f, r}, {-r, 0.0f}, {r, 0.0f}, {0.0f, -r},
                {-r * 0.707f, r * 0.707f}, {r * 0.707f, r * 0.707f},
                {-r * 0.707f, -r * 0.707f}, {r * 0.707f, -r * 0.707f}
            };
            for (const auto& [dx, dy] : dirs) {
                if (map.isWorldFootWalkable(x_ + dx, y_ + dy)) {
                    x_ += dx;
                    y_ += dy;
                    nudged = true;
                    break;
                }
            }
        }
    }

    for (int i = 0; i < steps; ++i) {
        if (stepX != 0.0f) {
            const float nx = x_ + stepX;
            if (map.isWorldFootWalkable(nx, y_)) {
                x_ = nx;
            }
        }
        if (stepY != 0.0f) {
            const float ny = y_ + stepY;
            if (map.isWorldFootWalkable(x_, ny)) {
                y_ = ny;
            }
        }
    }

    const bool moved = (x_ != oldX || y_ != oldY);
    if (moved) {
        isMoving_ = true;
        moveHoldSec_ = 0.09f;
        constexpr float kTwoPi = 6.2831853f;
        animPhase_ += dt * 8.0f;
        if (animPhase_ >= kTwoPi) {
            animPhase_ = std::fmod(animPhase_, kTwoPi);
        }
    } else if (dt > 0.0f) {
        isMoving_ = false;
        animPhase_ = 0.0f;
        moveHoldSec_ = 0.0f;
    }
}

bool LoftAvatar::sitOnSofa(const PlacedItem& sofa, const std::string& occupiedByPeerUid, int occupiedPeerSlot, unsigned occupiedSlots) {
    const FurnitureSpec* spec = findFurnitureSpec(sofa.catalogId);
    if (spec && spec->seatCount <= 0) {
        return false;
    }
    const int seatCount = (spec && spec->seatCount > 0) ? spec->seatCount : 3;

    const float refX = isSitting() ? prevStandX_ : x_;
    const float refY = isSitting() ? prevStandY_ : y_;

    int bestSlot = -1;
    SeatWorldPos bestPos{};
    float bestDist2 = std::numeric_limits<float>::max();

    for (int i = 0; i < seatCount; ++i) {
        const bool peerBlocking = !occupiedByPeerUid.empty() &&
                                  (occupiedByPeerUid == sofa.uid || sofa.uid.empty()) &&
                                  (i == occupiedPeerSlot);
        if (peerBlocking || (occupiedSlots & (1u << i))) {
            continue;
        }
        const SeatWorldPos pos = sofaSeatWorldPos(sofa, i);
        const float dx = pos.x - refX;
        const float dy = pos.y - refY;
        const float dist2 = dx * dx + dy * dy;
        if (dist2 < bestDist2) {
            bestDist2 = dist2;
            bestSlot = i;
            bestPos = pos;
        }
    }

    if (bestSlot < 0) {
        return false;
    }

    if (!isSitting()) {
        prevStandX_ = x_;
        prevStandY_ = y_;
    }
    x_ = bestPos.x;
    y_ = bestPos.y;
    facing_ = bestPos.facing;
    isMoving_ = false;
    animPhase_ = 0.0f;
    sittingOnUid_ = sofa.uid.empty() ? std::string("__sofa__") : sofa.uid;
    seatSlot_ = bestSlot;
    return true;
}

void LoftAvatar::standUp() {
    if (!isSitting()) {
        return;
    }
    x_ = prevStandX_;
    y_ = prevStandY_;
    sittingOnUid_.clear();
    seatSlot_ = -1;
}

bool LoftAvatar::tryHoldConsumable(const std::string& catalogId, const std::string& kind, ui::Color color) {
    if (catalogId.empty()) {
        return false;
    }
    if (held_.active() && held_.catalogId == catalogId) {
        return false;
    }
    held_.catalogId = catalogId;
    held_.kind = kind;
    held_.color = color;
    held_.remainSec = kConsumableHoldSeconds;
    held_.sipping = true;
    held_.sipTimer = 0.8f;
    return true;
}

void LoftAvatar::triggerEmote(const std::string& emoteId, float durationSec) {
    if (emoteId.empty() || durationSec <= 0.0f) {
        activeEmote_.clear();
        emoteRemainSec_ = 0.0f;
        return;
    }
    activeEmote_ = emoteId;
    emoteRemainSec_ = durationSec;
}

std::pair<float, float> LoftAvatar::interactionProbePoint() const {
    constexpr float kProbeDist = 30.0f;
    switch (facing_) {
        case Facing::Up:    return {x_, y_ - kProbeDist};
        case Facing::Right: return {x_ + kProbeDist, y_};
        case Facing::Down:  return {x_, y_ + kProbeDist};
        case Facing::Left:  return {x_ - kProbeDist, y_};
    }
    return {x_, y_ - kProbeDist};
}

const PlacedItem* LoftAvatar::checkInteraction(const LoftMap& map, bool onlyInteractive) const {
    auto [px, py] = interactionProbePoint();
    return map.findNearbyItem(px, py, onlyInteractive);
}

} // namespace xc::loft
