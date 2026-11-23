// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/kart/kart_engine.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace xc::loft::kart {
namespace {

constexpr float kMaxSubstepSec = 1.0f / 60.0f;
constexpr float kSpinoutDurationSec = 1.15f;
constexpr float kPostHitInvulnSec = 1.60f;

uint32_t xorshift32(uint32_t& state) {
    uint32_t x = (state != 0u) ? state : 0x50534258u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = (x != 0u) ? x : 0x50534258u;
    return state;
}

} // namespace

KartEngine::KartEngine(uint32_t seed)
    : rngState_(seed != 0u ? seed : 0x50534258u) {
    startNewRace(KartRaceConfig{});
}

void KartEngine::reseed(uint32_t seed) {
    rngState_ = (seed != 0u) ? seed : 0x50534258u;
}

uint32_t KartEngine::nextRng() {
    return xorshift32(rngState_);
}

float KartEngine::normalizeAngle0To2Pi(float a) {
    float r = std::fmod(a, kTwoPi);
    if (r < 0.0f) r += kTwoPi;
    if (r >= kTwoPi) r -= kTwoPi;
    return r;
}

float KartEngine::wrapAnglePi(float a) {
    float r = std::fmod(a + kPi, kTwoPi);
    if (r < 0.0f) r += kTwoPi;
    return r - kPi;
}

int KartEngine::quadrantForAngle(float angle0To2Pi) {
    const float a = normalizeAngle0To2Pi(angle0To2Pi);
    if (a < kPi * 0.5f) return 0;
    if (a < kPi) return 1;
    if (a < kPi * 1.5f) return 2;
    return 3;
}

bool KartEngine::isOnRoad(float x, float y) {
    const float r = std::hypot(x, y);
    return r >= kInnerRoadRadius && r <= kOuterRoadRadius;
}

AvatarConfig KartEngine::makeRandomOpponentAvatar(int botIndex, uint32_t seed) {
    // Verified sprite keys matching src/loft/loft_sprites_data.inc & loft_map.cpp
    static constexpr std::array<const char*, 6> kHairStyles = {{
        "short", "spiky", "bob", "long", "ponytail", "bald"
    }};
    static constexpr std::array<const char*, 5> kEyeStyles = {{
        "classic", "wide", "determined", "relaxed", "happy"
    }};
    static constexpr std::array<const char*, 5> kMouthStyles = {{
        "calm", "smile", "happy", "smirk", "surprised"
    }};
    static constexpr std::array<const char*, 6> kOutfitStyles = {{
        "hoodie", "tee", "jacket", "dress", "cyber", "kimono"
    }};
    static constexpr std::array<const char*, 3> kPantsStyles = {{
        "jeans", "shorts", "cargo"
    }};
    static constexpr std::array<const char*, 3> kShoeStyles = {{
        "sneakers", "highTops", "boots"
    }};
    static constexpr std::array<const char*, 4> kAccessoryStyles = {{
        "none", "glasses", "headset", "cap"
    }};
    static constexpr std::array<ui::Color, 6> kSkinColors = {{
        ui::rgba(0xf4, 0xc9, 0xa8),
        ui::rgba(0xe8, 0xb2, 0x89),
        ui::rgba(0xd1, 0x91, 0x62),
        ui::rgba(0xa8, 0x6b, 0x43),
        ui::rgba(0x7a, 0x49, 0x2c),
        ui::rgba(0xf8, 0xd8, 0xc2)
    }};
    static constexpr std::array<ui::Color, 8> kHairColors = {{
        ui::rgba(0x28, 0x22, 0x1e),
        ui::rgba(0x63, 0x3b, 0x20),
        ui::rgba(0xd9, 0x9b, 0x38),
        ui::rgba(0xb9, 0x1c, 0x1c),
        ui::rgba(0x25, 0x63, 0xeb),
        ui::rgba(0x93, 0x33, 0xea),
        ui::rgba(0x10, 0xb9, 0x81),
        ui::rgba(0xe2, 0xe8, 0xf0)
    }};
    static constexpr std::array<ui::Color, 8> kOutfitColors = {{
        ui::rgba(0x25, 0x63, 0xeb),
        ui::rgba(0x10, 0xb9, 0x81),
        ui::rgba(0xf5, 0x9e, 0x0b),
        ui::rgba(0xa8, 0x55, 0xf7),
        ui::rgba(0x06, 0xb6, 0xd4),
        ui::rgba(0xef, 0x44, 0x44),
        ui::rgba(0xec, 0x48, 0x99),
        ui::rgba(0x47, 0x55, 0x69)
    }};

    uint32_t st = seed ^ (static_cast<uint32_t>(botIndex + 1) * 0x9E3779B9u);
    if (st == 0u) st = 0x13579BDFu;
    auto pick = [&](size_t count) -> size_t {
        return static_cast<size_t>(xorshift32(st) % static_cast<uint32_t>(count));
    };

    AvatarConfig cfg{};
    cfg.bodyType = (botIndex % 2 == 0) ? "masculine" : "feminine";
    cfg.skinColor = kSkinColors[pick(kSkinColors.size())];
    cfg.hairStyle = kHairStyles[(pick(kHairStyles.size()) + static_cast<size_t>(botIndex)) % kHairStyles.size()];
    cfg.hairColor = kHairColors[pick(kHairColors.size())];
    cfg.eyeStyle = kEyeStyles[pick(kEyeStyles.size())];
    cfg.eyeColor = ui::rgba(0x1e, 0x29, 0x3b);
    cfg.mouthStyle = kMouthStyles[pick(kMouthStyles.size())];
    cfg.outfitStyle = kOutfitStyles[(pick(kOutfitStyles.size()) + static_cast<size_t>(botIndex)) % kOutfitStyles.size()];
    cfg.outfitColor = kOutfitColors[(static_cast<size_t>(botIndex) + pick(kOutfitColors.size())) % kOutfitColors.size()];
    cfg.pantsStyle = kPantsStyles[pick(kPantsStyles.size())];
    cfg.pantsColor = ui::rgba(0x1e, 0x3a, 0x5f);
    cfg.shoeStyle = kShoeStyles[pick(kShoeStyles.size())];
    cfg.shoeColor = ui::rgba(0xf1, 0xf5, 0xf9);
    cfg.accessoryStyle = kAccessoryStyles[(pick(kAccessoryStyles.size()) + static_cast<size_t>(botIndex)) % kAccessoryStyles.size()];
    cfg.accessoryColor = kOutfitColors[pick(kOutfitColors.size())];
    return cfg;
}

void KartEngine::startNewRace(const KartRaceConfig& config) {
    if (config.seed != 0u) {
        reseed(config.seed);
    }
    totalLaps_ = std::clamp(config.totalLaps, 1, 9);
    countdownTimer_ = std::max(0.0f, config.countdownSeconds);
    phase_ = (countdownTimer_ > 0.0f) ? RacePhase::Countdown : RacePhase::Racing;
    raceElapsedSec_ = 0.0f;
    finishedCount_ = 0;
    nextEntityId_ = 1;
    prevPlayerUseItem_ = false;
    pendingWinGold_ = 0;
    winGoldAwarded_ = false;
    statusBanner_ = (phase_ == RacePhase::Countdown) ? "Preparar..." : "GO!";

    bananas_.clear();
    shells_.clear();
    spawnGrid(config);
    spawnItemBoxes();
    updateStandings();
}

void KartEngine::startNewRace(const AvatarConfig& playerAvatar,
                              const std::string& playerName,
                              uint32_t seed,
                              int totalLaps,
                              int numRacers) {
    KartRaceConfig cfg;
    cfg.playerAvatar = playerAvatar;
    cfg.playerName = playerName.empty() ? "Player" : playerName;
    cfg.seed = (seed != 0u) ? seed : 0x50534258u;
    cfg.totalLaps = totalLaps;
    cfg.numRacers = numRacers;
    startNewRace(cfg);
}

void KartEngine::spawnGrid(const KartRaceConfig& config) {
    static constexpr std::array<ui::Color, 6> kKartPalette = {{
        ui::rgba(239, 68, 68),   // Player: Crimson Red
        ui::rgba(59, 130, 246),  // Bot 1: Cobalt Blue
        ui::rgba(16, 185, 129),  // Bot 2: Emerald
        ui::rgba(245, 158, 11),  // Bot 3: Amber Gold
        ui::rgba(168, 85, 247),  // Bot 4: Violet
        ui::rgba(6, 182, 212)    // Bot 5: Cyan
    }};
    static constexpr std::array<const char*, 5> kBotNames = {{
        "Rival Blue", "Turbo Green", "Spark Gold", "Nova Violet", "Drift Cyan"
    }};
    static constexpr std::array<float, 6> kStartRawAngles = {{
        -0.24f, -0.18f, -0.12f, -0.06f, -0.30f, -0.36f
    }};
    static constexpr std::array<float, 6> kStartRadialOffsets = {{
        -22.0f, +22.0f, -22.0f, +22.0f, -22.0f, +22.0f
    }};
    static constexpr std::array<float, 5> kAiSpeedFactors = {{
        0.91f, 0.88f, 0.85f, 0.83f, 0.80f
    }};

    const int n = std::clamp(config.numRacers, 2, 6);
    karts_.clear();
    karts_.reserve(static_cast<size_t>(n));

    const uint32_t raceSeed = (config.seed != 0u) ? config.seed : rngState_;
    for (int i = 0; i < n; ++i) {
        KartState k;
        k.index = i;
        k.isPlayer = (i == 0);
        k.name = (i == 0)
                     ? (config.playerName.empty() ? "Player" : config.playerName)
                     : kBotNames[static_cast<size_t>((i - 1) % static_cast<int>(kBotNames.size()))];
        k.avatar = (i == 0) ? config.playerAvatar : makeRandomOpponentAvatar(i, raceSeed);
        k.kartColor = kKartPalette[static_cast<size_t>(i)];

        const float rawAngle = kStartRawAngles[static_cast<size_t>(i)];
        const float normAngle = normalizeAngle0To2Pi(rawAngle);
        const float r = kTrackCenterRadius + kStartRadialOffsets[static_cast<size_t>(i)];
        k.x = std::cos(rawAngle) * r;
        k.y = std::sin(rawAngle) * r;
        k.heading = wrapAnglePi(rawAngle + kPi * 0.5f);
        k.prevAngle = normAngle;
        k.unwrappedAngle = rawAngle; // Negative behind finish line theta = 0
        k.checkpointStage = 0;
        k.completedLaps = 0;
        k.place = n - i;
        k.aiLaneOffset = kStartRadialOffsets[static_cast<size_t>(i)] * 0.9f;
        if (i > 0) {
            k.aiSkillSpeedFactor = kAiSpeedFactors[static_cast<size_t>((i - 1) % static_cast<int>(kAiSpeedFactors.size()))];
        }
        karts_.push_back(std::move(k));
    }
}

void KartEngine::spawnItemBoxes() {
    static constexpr std::array<float, 6> kBoxRadialOffsets = {{
        -24.0f, 0.0f, 24.0f, -20.0f, 20.0f, 0.0f
    }};
    itemBoxes_.clear();
    itemBoxes_.reserve(6);
    for (int i = 0; i < 6; ++i) {
        TrackItemBox box;
        box.id = i + 1;
        box.angle = (static_cast<float>(i) + 0.5f) * (kTwoPi / 6.0f);
        const float r = kTrackCenterRadius + kBoxRadialOffsets[static_cast<size_t>(i)];
        box.x = std::cos(box.angle) * r;
        box.y = std::sin(box.angle) * r;
        box.active = true;
        box.respawnTimer = 0.0f;
        box.spinPhase = static_cast<float>(i) * 0.9f;
        itemBoxes_.push_back(box);
    }
}

int KartEngine::countdownNumber() const {
    if (phase_ != RacePhase::Countdown) return 0;
    const int n = static_cast<int>(std::ceil(countdownTimer_));
    return std::clamp(n, 1, 3);
}

void KartEngine::step(float dtSeconds, const KartInput& playerInput) {
    const float clampedDt = std::clamp(dtSeconds, 0.0f, 0.50f);
    if (clampedDt <= 0.0f) return;

    const bool useItemEdge = playerInput.useItem && !prevPlayerUseItem_;
    prevPlayerUseItem_ = playerInput.useItem;

    const int substeps = std::max(1, static_cast<int>(std::ceil(clampedDt / kMaxSubstepSec)));
    const float subDt = clampedDt / static_cast<float>(substeps);

    for (int s = 0; s < substeps; ++s) {
        stepSubstep(subDt, playerInput, (s == 0) && useItemEdge);
    }
}

void KartEngine::stepSubstep(float dt, const KartInput& playerInput, bool allowPlayerUseItem) {
    for (auto& box : itemBoxes_) {
        box.spinPhase += dt * 3.0f;
    }

    if (phase_ == RacePhase::Countdown) {
        countdownTimer_ -= dt;
        if (countdownTimer_ <= 0.0f) {
            countdownTimer_ = 0.0f;
            phase_ = RacePhase::Racing;
            statusBanner_ = "GO!";
        }
        return;
    }

    if (phase_ == RacePhase::Finished) {
        // Still advance projectiles/spinouts mildly or keep podium stable
        return;
    }

    raceElapsedSec_ += dt;

    // 1. Step each kart
    for (int i = 0; i < static_cast<int>(karts_.size()); ++i) {
        KartInput in{};
        if (i == 0) {
            in = playerInput;
            in.useItem = allowPlayerUseItem;
        } else {
            in = computeBotInput(i, dt);
        }

        if (in.useItem && karts_[static_cast<size_t>(i)].spinTimer <= 0.0f) {
            useKartItem(i);
        }
        stepKartPhysics(i, dt, in);
    }

    // 2. Kart-to-kart collisions
    resolveKartToKartCollisions();

    // 3. Re-clamp barriers & update lap/anti-cheat progress after collision push
    for (auto& k : karts_) {
        const float r = std::hypot(k.x, k.y);
        const float minR = kInnerBarrierRadius + kKartRadius;
        const float maxR = kOuterBarrierRadius - kKartRadius;
        if (r < minR && r > 1e-4f) {
            k.x = (k.x / r) * minR;
            k.y = (k.y / r) * minR;
        } else if (r > maxR) {
            k.x = (k.x / r) * maxR;
            k.y = (k.y / r) * maxR;
        }
        updateLapAndProgress(k);
    }

    // 4. Item boxes, bananas, forward shells
    updateItemBoxes(dt);
    updateBananas(dt);
    updateShells(dt);

    // 5. Standings & player race completion
    updateStandings();

    if (!karts_.empty() && karts_[0].finished && phase_ != RacePhase::Finished) {
        phase_ = RacePhase::Finished;
        if (karts_[0].place == 1) {
            statusBanner_ = "1o Lugar! (+5 Gold)";
            if (!winGoldAwarded_) {
                pendingWinGold_ = kMinigameWinGold;
            }
        } else {
            statusBanner_ = std::to_string(karts_[0].place) + "o Lugar!";
        }
    }
}

void KartEngine::stepKartPhysics(int index, float dt, const KartInput& input) {
    KartState& k = karts_[static_cast<size_t>(index)];

    k.invulnTimer = std::max(0.0f, k.invulnTimer - dt);

    if (k.spinTimer > 0.0f) {
        k.spinTimer = std::max(0.0f, k.spinTimer - dt);
        k.spinVisualAngle += (4.0f * kPi / kSpinoutDurationSec) * dt;
        k.speed *= std::max(0.0f, 1.0f - 2.2f * dt);
        k.steerVisual *= std::max(0.0f, 1.0f - 8.0f * dt);
        k.x += std::cos(k.heading) * k.speed * dt;
        k.y += std::sin(k.heading) * k.speed * dt;
        if (k.spinTimer <= 0.0f) {
            k.spinVisualAngle = 0.0f;
        }
    } else {
        const float rCur = std::hypot(k.x, k.y);
        k.offRoad = (rCur < kInnerRoadRadius || rCur > kOuterRoadRadius);
        const float capScale = k.isPlayer ? 1.0f : k.aiSkillSpeedFactor;
        const float maxFwd = (k.offRoad ? kMaxGrassSpeed : kMaxRoadSpeed) * capScale;

        // Longitudinal speed (Brake/Reverse takes priority when held, enabling clean stopping & "dar re")
        if (input.brakeOrReverse) {
            if (k.speed > 4.0f) {
                k.speed = std::max(0.0f, k.speed - 380.0f * dt);
            } else {
                k.speed = std::max(kReverseMaxSpeed, k.speed - 160.0f * dt);
            }
        } else if (input.accelerate) {
            if (k.speed < maxFwd) {
                k.speed = std::min(maxFwd, k.speed + 240.0f * dt);
            } else {
                k.speed = std::max(maxFwd, k.speed - 260.0f * dt);
            }
        } else {
            const float coastDecel = k.offRoad ? 220.0f : 110.0f;
            if (k.speed > 0.0f) {
                k.speed = std::max(0.0f, k.speed - coastDecel * dt);
            } else if (k.speed < 0.0f) {
                k.speed = std::min(0.0f, k.speed + coastDecel * dt);
            }
        }

        // Steering (reverse steering inverted when speed < -4.0f)
        const float steerClamped = std::clamp(input.steer, -1.0f, 1.0f);
        k.steerVisual += (steerClamped - k.steerVisual) * std::min(1.0f, dt * 12.0f);
        const float absSpd = std::fabs(k.speed);
        const float turnAuthority = (absSpd < 4.0f)
                                        ? 0.0f
                                        : std::clamp(0.45f + 0.55f * (absSpd / kMaxRoadSpeed), 0.0f, 1.0f);
        const float reverseSign = (k.speed < -4.0f) ? -1.0f : 1.0f;
        k.heading = wrapAnglePi(k.heading + steerClamped * 2.35f * turnAuthority * reverseSign * dt);

        k.x += std::cos(k.heading) * k.speed * dt;
        k.y += std::sin(k.heading) * k.speed * dt;
    }

    // Barrier wall clamp & gentle tangent slide
    float r = std::hypot(k.x, k.y);
    const float minR = kInnerBarrierRadius + kKartRadius;
    const float maxR = kOuterBarrierRadius - kKartRadius;
    if (r < 1e-4f) {
        k.x = minR;
        k.y = 0.0f;
        r = minR;
    }
    const float nx = k.x / r;
    const float ny = k.y / r;
    const float fwdX = std::cos(k.heading);
    const float fwdY = std::sin(k.heading);
    const float radialDot = fwdX * nx + fwdY * ny;

    if (r < minR) {
        k.x = nx * minR;
        k.y = ny * minR;
        if (k.speed > 10.0f && radialDot < -0.1f) {
            k.speed *= 0.72f;
            const float tx = -ny;
            const float ty = nx;
            const float tangSign = (fwdX * tx + fwdY * ty >= 0.0f) ? 1.0f : -1.0f;
            const float tangHeading = std::atan2(ty * tangSign, tx * tangSign);
            k.heading = wrapAnglePi(k.heading + wrapAnglePi(tangHeading - k.heading) * 0.25f);
        } else if (k.speed < -10.0f && radialDot > 0.1f) {
            k.speed *= 0.72f;
        }
    } else if (r > maxR) {
        k.x = nx * maxR;
        k.y = ny * maxR;
        if (k.speed > 10.0f && radialDot > 0.1f) {
            k.speed *= 0.72f;
            const float tx = -ny;
            const float ty = nx;
            const float tangSign = (fwdX * tx + fwdY * ty >= 0.0f) ? 1.0f : -1.0f;
            const float tangHeading = std::atan2(ty * tangSign, tx * tangSign);
            k.heading = wrapAnglePi(k.heading + wrapAnglePi(tangHeading - k.heading) * 0.25f);
        } else if (k.speed < -10.0f && radialDot < -0.1f) {
            k.speed *= 0.72f;
        }
    }
}

KartInput KartEngine::computeBotInput(int index, float dt) {
    KartInput in;
    const KartState& self = karts_[static_cast<size_t>(index)];
    KartState& selfMut = karts_[static_cast<size_t>(index)];

    if (self.finished) {
        in.accelerate = false;
        return in;
    }

    in.accelerate = true;

    const float curAngle = normalizeAngle0To2Pi(std::atan2(self.y, self.x));
    float targetRadius = kTrackCenterRadius + self.aiLaneOffset;

    // Dodge nearby bananas ahead
    for (const auto& b : bananas_) {
        const float bAng = normalizeAngle0To2Pi(std::atan2(b.y, b.x));
        const float dAng = wrapAnglePi(bAng - curAngle);
        if (dAng > 0.02f && dAng < 0.28f) {
            const float br = std::hypot(b.x, b.y);
            if (std::fabs(br - targetRadius) < 28.0f) {
                targetRadius = (br >= kTrackCenterRadius) ? (kTrackCenterRadius - 36.0f)
                                                          : (kTrackCenterRadius + 36.0f);
                break;
            }
        }
    }

    const float lookAheadAngle = curAngle + 0.30f;
    const float tx = std::cos(lookAheadAngle) * targetRadius;
    const float ty = std::sin(lookAheadAngle) * targetRadius;
    const float desiredHeading = std::atan2(ty - self.y, tx - self.x);
    const float err = wrapAnglePi(desiredHeading - self.heading);
    in.steer = std::clamp(err * 2.2f, -1.0f, 1.0f);

    if (self.heldItem != KartItem::None) {
        selfMut.aiItemHoldTimer += dt;
        if (self.heldItem == KartItem::ForwardShell) {
            for (const auto& other : karts_) {
                if (other.index == self.index) continue;
                const float oAng = normalizeAngle0To2Pi(std::atan2(other.y, other.x));
                const float dAng = wrapAnglePi(oAng - curAngle);
                const float oRad = std::hypot(other.x, other.y);
                if (dAng > 0.03f && dAng < 0.45f && std::fabs(oRad - std::hypot(self.x, self.y)) < 36.0f) {
                    in.useItem = true;
                    break;
                }
            }
            if (!in.useItem && selfMut.aiItemHoldTimer > 5.0f) {
                in.useItem = true;
            }
        } else if (self.heldItem == KartItem::Banana) {
            for (const auto& other : karts_) {
                if (other.index == self.index) continue;
                const float oAng = normalizeAngle0To2Pi(std::atan2(other.y, other.x));
                const float dAng = wrapAnglePi(curAngle - oAng);
                const float oRad = std::hypot(other.x, other.y);
                if (dAng > 0.02f && dAng < 0.25f && std::fabs(oRad - std::hypot(self.x, self.y)) < 32.0f) {
                    in.useItem = true;
                    break;
                }
            }
            if (!in.useItem && selfMut.aiItemHoldTimer > 4.2f) {
                in.useItem = true;
            }
        }
    } else {
        selfMut.aiItemHoldTimer = 0.0f;
    }

    return in;
}

void KartEngine::useKartItem(int index) {
    KartState& k = karts_[static_cast<size_t>(index)];
    if (k.heldItem == KartItem::None) return;

    const float fwdX = std::cos(k.heading);
    const float fwdY = std::sin(k.heading);

    if (k.heldItem == KartItem::Banana) {
        HazardBanana b;
        b.id = nextEntityId_++;
        b.ownerIndex = index;
        b.x = k.x - fwdX * (kKartRadius + 14.0f);
        b.y = k.y - fwdY * (kKartRadius + 14.0f);
        const float r = std::hypot(b.x, b.y);
        if (r > 1e-4f) {
            const float clampedR = std::clamp(r, kInnerBarrierRadius + 12.0f, kOuterBarrierRadius - 12.0f);
            b.x = (b.x / r) * clampedR;
            b.y = (b.y / r) * clampedR;
        }
        b.armGraceTimer = 0.25f;
        bananas_.push_back(b);
    } else if (k.heldItem == KartItem::ForwardShell) {
        ProjectileShell s;
        s.id = nextEntityId_++;
        s.ownerIndex = index;
        s.x = k.x + fwdX * (kKartRadius + 14.0f);
        s.y = k.y + fwdY * (kKartRadius + 14.0f);
        s.vx = fwdX * kShellSpeed;
        s.vy = fwdY * kShellSpeed;
        s.ttl = kShellTtlSec;
        s.bouncesLeft = kShellMaxBounces;
        s.ownerGraceTimer = 0.15f;
        shells_.push_back(s);
    }

    k.heldItem = KartItem::None;
    k.aiItemHoldTimer = 0.0f;
}

void KartEngine::updateItemBoxes(float dt) {
    for (auto& box : itemBoxes_) {
        if (!box.active) {
            box.respawnTimer -= dt;
            if (box.respawnTimer <= 0.0f) {
                box.active = true;
                box.respawnTimer = 0.0f;
            }
            continue;
        }

        for (auto& k : karts_) {
            const float d = std::hypot(k.x - box.x, k.y - box.y);
            if (d <= kItemBoxRadius + kKartRadius) {
                box.active = false;
                box.respawnTimer = kItemBoxRespawnSec;
                if (k.heldItem == KartItem::None) {
                    // Strictly ONLY Banana or ForwardShell
                    k.heldItem = ((nextRng() & 1u) != 0u) ? KartItem::Banana : KartItem::ForwardShell;
                }
                break;
            }
        }
    }
}

void KartEngine::updateBananas(float dt) {
    for (size_t i = 0; i < bananas_.size();) {
        auto& b = bananas_[i];
        b.armGraceTimer = std::max(0.0f, b.armGraceTimer - dt);

        bool consumed = false;
        for (auto& k : karts_) {
            if (b.armGraceTimer > 0.0f && k.index == b.ownerIndex) continue;
            if (k.invulnTimer > 0.0f || k.spinTimer > 0.0f) continue;

            if (std::hypot(k.x - b.x, k.y - b.y) <= kBananaHitRadius + kKartRadius * 0.55f) {
                triggerSpinout(k);
                consumed = true;
                break;
            }
        }

        if (consumed) {
            bananas_.erase(bananas_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void KartEngine::updateShells(float dt) {
    const float minR = kInnerBarrierRadius + kShellRadius;
    const float maxR = kOuterBarrierRadius - kShellRadius;

    for (size_t i = 0; i < shells_.size();) {
        auto& s = shells_[i];
        s.ttl -= dt;
        s.ownerGraceTimer = std::max(0.0f, s.ownerGraceTimer - dt);
        s.x += s.vx * dt;
        s.y += s.vy * dt;

        // Barrier reflection
        float r = std::hypot(s.x, s.y);
        if (r > 1e-4f) {
            const float nx = s.x / r;
            const float ny = s.y / r;
            const float vn = s.vx * nx + s.vy * ny;
            if (r < minR && vn < 0.0f) {
                s.x = nx * minR;
                s.y = ny * minR;
                s.vx -= 2.0f * vn * nx;
                s.vy -= 2.0f * vn * ny;
                --s.bouncesLeft;
            } else if (r > maxR && vn > 0.0f) {
                s.x = nx * maxR;
                s.y = ny * maxR;
                s.vx -= 2.0f * vn * nx;
                s.vy -= 2.0f * vn * ny;
                --s.bouncesLeft;
            }
        }

        bool consumed = (s.bouncesLeft <= 0 || s.ttl <= 0.0f);
        if (!consumed) {
            for (auto& k : karts_) {
                if (s.ownerGraceTimer > 0.0f && k.index == s.ownerIndex) continue;
                if (k.invulnTimer > 0.0f || k.spinTimer > 0.0f) continue;

                if (std::hypot(k.x - s.x, k.y - s.y) <= kShellRadius + kKartRadius) {
                    triggerSpinout(k);
                    consumed = true;
                    break;
                }
            }
        }

        if (consumed) {
            shells_.erase(shells_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void KartEngine::resolveKartToKartCollisions() {
    const float minDist = kKartRadius * 2.0f;
    const size_t n = karts_.size();
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1; j < n; ++j) {
            KartState& a = karts_[i];
            KartState& b = karts_[j];
            const float dx = b.x - a.x;
            const float dy = b.y - a.y;
            const float dist = std::hypot(dx, dy);
            if (dist >= minDist) continue;

            float nx = 1.0f;
            float ny = 0.0f;
            if (dist > 1e-4f) {
                nx = dx / dist;
                ny = dy / dist;
            }
            const float push = (minDist - dist) * 0.5f;
            a.x -= nx * push;
            a.y -= ny * push;
            b.x += nx * push;
            b.y += ny * push;
        }
    }
}

void KartEngine::updateLapAndProgress(KartState& k) {
    const float currAngle = normalizeAngle0To2Pi(std::atan2(k.y, k.x));
    const float dTheta = wrapAnglePi(currAngle - k.prevAngle);
    k.unwrappedAngle += dTheta;

    const int prevQ = quadrantForAngle(k.prevAngle);
    const int currQ = quadrantForAngle(currAngle);

    if (k.checkpointStage == 0 && prevQ == 3 && currQ == 0 && dTheta > 0.0f) {
        k.checkpointStage = 1; // Initial crossing from starting grid
    } else if (k.checkpointStage == 1 && currQ == 1) {
        k.checkpointStage = 2;
    } else if (k.checkpointStage == 2 && currQ == 2) {
        k.checkpointStage = 3;
    } else if (k.checkpointStage == 3 && currQ == 3) {
        k.checkpointStage = 4;
    } else if (k.checkpointStage == 4 && prevQ == 3 && currQ == 0 && dTheta > 0.0f) {
        ++k.completedLaps;
        k.checkpointStage = 1;
        if (k.completedLaps >= totalLaps_ && !k.finished) {
            k.finished = true;
            k.finishOrder = ++finishedCount_;
            k.finishTimeSec = raceElapsedSec_;
        }
    }
    k.prevAngle = currAngle;
}

void KartEngine::updateStandings() {
    std::vector<int> order;
    order.reserve(karts_.size());
    for (int i = 0; i < static_cast<int>(karts_.size()); ++i) {
        order.push_back(i);
    }

    std::sort(order.begin(), order.end(), [&](int a, int b) {
        const KartState& ka = karts_[static_cast<size_t>(a)];
        const KartState& kb = karts_[static_cast<size_t>(b)];
        if (ka.finished != kb.finished) return ka.finished;
        if (ka.finished) return ka.finishOrder < kb.finishOrder;
        if (std::fabs(ka.unwrappedAngle - kb.unwrappedAngle) > 1e-4f) {
            return ka.unwrappedAngle > kb.unwrappedAngle;
        }
        return ka.index < kb.index;
    });

    for (size_t rank = 0; rank < order.size(); ++rank) {
        karts_[static_cast<size_t>(order[rank])].place = static_cast<int>(rank) + 1;
    }
}

void KartEngine::triggerSpinout(KartState& k) {
    k.spinTimer = kSpinoutDurationSec;
    k.invulnTimer = kPostHitInvulnSec;
    k.spinVisualAngle = 0.0f;
    k.speed = std::min(k.speed * 0.25f, 80.0f);
    if (k.speed < -60.0f) k.speed = -60.0f;
}

int KartEngine::consumePendingWinGold() {
    if (pendingWinGold_ <= 0 || winGoldAwarded_) return 0;
    const int gold = pendingWinGold_;
    pendingWinGold_ = 0;
    winGoldAwarded_ = true;
    return gold;
}

bool KartEngine::grantItemForTest(int kartIndex, KartItem item) {
    if (kartIndex < 0 || kartIndex >= static_cast<int>(karts_.size())) return false;
    karts_[static_cast<size_t>(kartIndex)].heldItem = item;
    return true;
}

} // namespace xc::loft::kart
