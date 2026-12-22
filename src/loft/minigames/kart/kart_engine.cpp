// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/kart/kart_engine.h"
#include "loft/minigames/kart/kart_math.h"
#include "loft/minigames/bot_names.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace xc::loft::kart {
namespace {

constexpr float kMaxSubstepSec = 1.0f / 60.0f;
constexpr float kSpinoutDurationSec = 1.15f;
constexpr float kPostHitInvulnSec = 1.65f;

float wrapNormTDelta(float cur, float prev) {
    float d = cur - prev;
    if (d > 0.5f) d -= 1.0f;
    if (d < -0.5f) d += 1.0f;
    return d;
}

} // namespace

KartEngine::KartEngine(uint32_t seed, KartRules rules) : rules_(rules) {
    reseed(seed);
    track_ = bakeTrack(TrackId::CircuitoPsbox, rules_);
}

void KartEngine::reseed(uint32_t seed) {
    rngState_ = (seed != 0u) ? seed : 0x50534258u;
}

uint32_t KartEngine::nextRand() {
    uint32_t x = rngState_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rngState_ = x;
    return x;
}

float KartEngine::normalizeAngle0To2Pi(float a) {
    float r = std::fmod(a, kTwoPi);
    if (r < 0.0f) r += kTwoPi;
    return r;
}

float KartEngine::wrapAnglePi(float a) {
    float r = std::fmod(a + kPi, kTwoPi);
    if (r < 0.0f) r += kTwoPi;
    return r - kPi;
}

int KartEngine::quadrantForAngle(float angle0To2Pi) {
    const float a = normalizeAngle0To2Pi(angle0To2Pi);
    const int q = static_cast<int>(std::floor(a / (kPi * 0.5f)));
    return std::clamp(q, 0, 3);
}

AvatarConfig KartEngine::makeRandomOpponentAvatar(int botIdx, uint32_t raceSeed) {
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
    static constexpr std::array<const char*, 4> kAccessories = {{
        "none", "glasses", "headset", "cap"
    }};
    static constexpr std::array<ui::Color, 6> kSkins = {{
        ui::rgba(0xf7, 0xd4, 0xb8), ui::rgba(0xf0, 0xbf, 0xa0), ui::rgba(0xd9, 0x9b, 0x72),
        ui::rgba(0xb6, 0x78, 0x52), ui::rgba(0x8c, 0x55, 0x35), ui::rgba(0x63, 0x3b, 0x24)
    }};
    static constexpr std::array<ui::Color, 8> kHairColors = {{
        ui::rgba(0x1e, 0x24, 0x30), ui::rgba(0x52, 0x33, 0x22), ui::rgba(0x9a, 0x5d, 0x2a),
        ui::rgba(0xe8, 0xc3, 0x5a), ui::rgba(0xc8, 0x3e, 0x3e), ui::rgba(0x38, 0x89, 0xe8),
        ui::rgba(0x98, 0x4b, 0xe8), ui::rgba(0xd8, 0xe2, 0xef)
    }};
    static constexpr std::array<ui::Color, 8> kOutfitColors = {{
        ui::rgba(0x25, 0x63, 0xeb), ui::rgba(0x10, 0xb9, 0x81), ui::rgba(0xf5, 0x9e, 0x0b),
        ui::rgba(0xec, 0x48, 0x99), ui::rgba(0x7c, 0x3a, 0xed), ui::rgba(0x06, 0xb6, 0xd4),
        ui::rgba(0xef, 0x44, 0x44), ui::rgba(0x33, 0x41, 0x55)
    }};

    uint32_t h = raceSeed ^ (static_cast<uint32_t>(botIdx + 1) * 0x9E3779B9u);
    auto pick = [&](size_t mod) -> size_t {
        h ^= h << 13;
        h ^= h >> 17;
        h ^= h << 5;
        return static_cast<size_t>(h % static_cast<uint32_t>(mod));
    };

    AvatarConfig cfg;
    cfg.bodyType = (pick(2) == 0) ? "male" : "female";
    cfg.skinColor = kSkins[pick(kSkins.size())];
    cfg.hairStyle = kHairStyles[pick(kHairStyles.size())];
    cfg.hairColor = kHairColors[pick(kHairColors.size())];
    cfg.eyeStyle = kEyeStyles[pick(kEyeStyles.size())];
    cfg.eyeColor = kOutfitColors[pick(kOutfitColors.size())];
    cfg.mouthStyle = kMouthStyles[pick(kMouthStyles.size())];
    cfg.outfitStyle = kOutfitStyles[pick(kOutfitStyles.size())];
    cfg.outfitColor = kOutfitColors[pick(kOutfitColors.size())];
    cfg.pantsStyle = "jeans";
    cfg.pantsColor = ui::rgba(0x2d, 0x3a, 0x52);
    cfg.shoeStyle = "sneakers";
    cfg.shoeColor = ui::rgba(0xe2, 0xe8, 0xf0);
    cfg.accessoryStyle = kAccessories[pick(kAccessories.size())];
    cfg.accessoryColor = kOutfitColors[pick(kOutfitColors.size())];
    return cfg;
}

void KartEngine::startNewRace(const KartRaceConfig& config) {
    completedCupRaces_ = 0;
    beginRace(config);
}

void KartEngine::beginRace(const KartRaceConfig& config) {
    lastRaceConfig_ = config;
    difficulty_ = config.difficulty;
    if (config.seed != 0u) {
        reseed(config.seed);
    }
    if (!config.isCupRace) {
        isCupMode_ = false;
        cupRaceIndex_ = 0;
    } else {
        isCupMode_ = true;
        cupRaceIndex_ = std::clamp(config.cupRaceIndex, 0, kCupTrackCount - 1);
    }

    if (track_.spine.empty() || track_.id != config.trackId) {
        track_ = bakeTrack(config.trackId, rules_);
    }

    totalLaps_ = std::clamp(config.totalLaps, 1, 9);
    introDuration_ = std::max(0.0f, config.introSeconds);
    introTimer_ = introDuration_;
    countdownTimer_ = std::max(0.0f, config.countdownSeconds);
    if (introTimer_ > 0.0f) {
        phase_ = RacePhase::Intro;
    } else if (countdownTimer_ > 0.0f) {
        phase_ = RacePhase::Countdown;
    } else {
        phase_ = RacePhase::Racing;
    }
    raceElapsedSec_ = 0.0f;
    finishedCount_ = 0;
    nextEntityId_ = 1;
    prevPlayerUseItem_ = false;
    pendingWinGold_ = 0;
    winGoldAwarded_ = false;
    cupPointsFinalized_ = false;
    statusBanner_ = (phase_ == RacePhase::Intro) ? track_.name
                  : (phase_ == RacePhase::Countdown) ? "Preparar..."
                                                     : "GO!";

    bananas_.clear();
    shells_.clear();
    spawnGrid(config, /*preserveCupRoster=*/config.isCupRace && config.cupRaceIndex > 0 && !karts_.empty());
    spawnItemBoxes();
    updateStandings();
}

void KartEngine::startNewRace(const AvatarConfig& playerAvatar,
                              const std::string& playerName,
                              uint32_t seed,
                              int totalLaps,
                              int numRacers) {
    KartRaceConfig cfg;
    cfg.trackId = TrackId::CircuitoPsbox;
    cfg.playerAvatar = playerAvatar;
    cfg.playerName = playerName.empty() ? "Player" : playerName;
    cfg.seed = (seed != 0u) ? seed : 0x50534258u;
    cfg.totalLaps = totalLaps;
    cfg.numRacers = numRacers;
    cfg.isCupRace = false;
    startNewRace(cfg);
}

void KartEngine::startChampionship(const AvatarConfig& playerAvatar,
                                   const std::string& playerName,
                                   const KartStyle& playerKartStyle,
                                   uint32_t seed,
                                   int totalLapsPerRace,
                                   KartDifficulty difficulty,
                                   float introSeconds) {
    difficulty_ = difficulty;
    isCupMode_ = true;
    cupRaceIndex_ = 0;
    cupLapsPerRace_ = std::clamp(totalLapsPerRace, 1, 5);
    cupSeed_ = (seed != 0u) ? seed : 0x50534258u;
    karts_.clear();

    KartRaceConfig cfg;
    cfg.trackId = static_cast<TrackId>(0);
    cfg.difficulty = difficulty_;
    cfg.totalLaps = cupLapsPerRace_;
    cfg.numRacers = kDefaultRacers;
    cfg.introSeconds = std::max(0.0f, introSeconds);
    cfg.countdownSeconds = 3.0f;
    cfg.playerName = playerName.empty() ? "Player" : playerName;
    cfg.playerAvatar = playerAvatar;
    cfg.playerKartStyle = playerKartStyle;
    cfg.seed = cupSeed_;
    cfg.isCupRace = true;
    cfg.cupRaceIndex = 0;
    startNewRace(cfg);
}

void KartEngine::skipIntro() {
    if (phase_ != RacePhase::Intro) return;
    introTimer_ = 0.0f;
    phase_ = (countdownTimer_ > 0.0f) ? RacePhase::Countdown : RacePhase::Racing;
    statusBanner_ = (phase_ == RacePhase::Countdown) ? "Preparar..." : "GO!";
}

float KartEngine::introProgress() const {
    if (introDuration_ <= 1e-4f) return 1.0f;
    return std::clamp(1.0f - (introTimer_ / introDuration_), 0.0f, 1.0f);
}

float KartEngine::classMaxRoadSpeed() const {
    switch (difficulty_) {
        case KartDifficulty::Cc50:  return 235.0f;
        case KartDifficulty::Cc100: return kMaxRoadSpeed;
        case KartDifficulty::Cc150: return 295.0f;
    }
    return kMaxRoadSpeed;
}

bool KartEngine::advanceToNextCupRace() {
    if (!isCupMode_ || !isFinished() || cupRaceIndex_ + 1 >= kCupTrackCount) return false;
    ++cupRaceIndex_;
    KartRaceConfig next = lastRaceConfig_;
    next.trackId = static_cast<TrackId>(cupRaceIndex_);
    next.totalLaps = cupLapsPerRace_;
    next.countdownSeconds = 3.0f;
    next.seed = cupSeed_ + static_cast<uint32_t>(cupRaceIndex_) * 0x9E3779B9u;
    next.isCupRace = true;
    next.cupRaceIndex = cupRaceIndex_;
    beginRace(next);
    return true;
}

void KartEngine::spawnGrid(const KartRaceConfig& config, bool preserveCupRoster) {
    static constexpr std::array<ui::Color, 8> kKartPrimaryPalette = {{
        ui::rgba(230, 32, 32),   // 0: Player default: Racing Red
        ui::rgba(37, 99, 235),   // 1: Rival Blue
        ui::rgba(22, 163, 74),   // 2: Turbo Green
        ui::rgba(245, 158, 11),  // 3: Spark Gold
        ui::rgba(147, 51, 234),  // 4: Nova Violet
        ui::rgba(6, 182, 212),   // 5: Drift Cyan
        ui::rgba(249, 115, 22),  // 6: Blaze Orange
        ui::rgba(236, 72, 153)   // 7: Shadow Pink
    }};
    static constexpr std::array<ui::Color, 8> kKartSecondaryPalette = {{
        ui::rgba(28, 168, 255),  // 0: Electric Cyan
        ui::rgba(249, 115, 22),  // 1: Racing Orange
        ui::rgba(250, 204, 21),  // 2: Sun Gold
        ui::rgba(239, 68, 68),   // 3: Crimson
        ui::rgba(244, 114, 182), // 4: Pink Neon
        ui::rgba(248, 250, 252), // 5: Pure White
        ui::rgba(56, 189, 248),  // 6: Sky Blue
        ui::rgba(250, 204, 21)   // 7: Gold
    }};
    static constexpr std::array<float, 7> kAiSpeed50cc = {{
        1.015f, 0.995f, 0.975f, 0.955f, 0.935f, 0.915f, 0.895f
    }};
    static constexpr std::array<float, 7> kAiSpeed100cc = {{
        1.055f, 1.035f, 1.015f, 0.995f, 0.975f, 0.955f, 0.935f
    }};
    static constexpr std::array<float, 7> kAiSpeed150cc = {{
        1.085f, 1.073f, 1.061f, 1.049f, 1.037f, 1.025f, 1.013f
    }};
    const auto& kAiSpeedFactors = (difficulty_ == KartDifficulty::Cc50)  ? kAiSpeed50cc
                                : (difficulty_ == KartDifficulty::Cc150) ? kAiSpeed150cc
                                                                         : kAiSpeed100cc;

    const int n = std::clamp(config.numRacers, 2, kMaxRacers);
    std::vector<KartState> oldRoster;
    if (preserveCupRoster && static_cast<int>(karts_.size()) == n) {
        oldRoster = karts_;
    }

    karts_.clear();
    karts_.reserve(static_cast<size_t>(n));

    // Determine starting grid slots: in Cup races > 0, start ordered by previous cup rank (leader in front!)
    // Otherwise Player starts at the back slot (index 0 -> back row, classic Mario Kart GP!)
    std::vector<int> gridSlotForRacer(static_cast<size_t>(n), 0);
    if (!oldRoster.empty()) {
        std::vector<int> order(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) order[static_cast<size_t>(i)] = i;
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            if (oldRoster[static_cast<size_t>(a)].cupPoints != oldRoster[static_cast<size_t>(b)].cupPoints) {
                return oldRoster[static_cast<size_t>(a)].cupPoints > oldRoster[static_cast<size_t>(b)].cupPoints;
            }
            return a > b;
        });
        // order[0] = front-most grid slot (slot n-1)
        for (int rank = 0; rank < n; ++rank) {
            gridSlotForRacer[static_cast<size_t>(order[static_cast<size_t>(rank)])] = (n - 1) - rank;
        }
    } else {
        // Default: racer 0 (player) starts in back slot 0, bots ahead in slots 1..n-1
        for (int i = 0; i < n; ++i) gridSlotForRacer[static_cast<size_t>(i)] = i;
        if (config.allCpu) {
            for (int i = n - 1; i > 0; --i) {
                const int j = static_cast<int>(nextRand() % static_cast<uint32_t>(i + 1));
                std::swap(gridSlotForRacer[i], gridSlotForRacer[j]);
            }
        }
    }

    const uint32_t raceSeed = (config.seed != 0u) ? config.seed : rngState_;
    const auto botNames = shuffledBotNames(raceSeed);
    auto nextName = botNames.begin();
    for (int i = 0; i < n; ++i) {
        KartState k;
        k.index = i;
        k.isPlayer = (i == 0 && !config.allCpu);
        if (!oldRoster.empty()) {
            k.name = oldRoster[static_cast<size_t>(i)].name;
            k.avatar = oldRoster[static_cast<size_t>(i)].avatar;
            k.kartColor = oldRoster[static_cast<size_t>(i)].kartColor;
            k.kartSecondaryColor = oldRoster[static_cast<size_t>(i)].kartSecondaryColor;
            k.matchDriverSuit = oldRoster[static_cast<size_t>(i)].matchDriverSuit;
            k.cupPoints = oldRoster[static_cast<size_t>(i)].cupPoints;
            k.cupRank = oldRoster[static_cast<size_t>(i)].cupRank;
            if (k.isPlayer) {
                k.kartColor = config.playerKartStyle.primaryColor;
                k.kartSecondaryColor = config.playerKartStyle.effectiveSecondary();
                k.matchDriverSuit = config.playerKartStyle.matchDriverSuit;
            }
        } else {
            if (k.isPlayer) {
                k.name = config.playerName.empty() ? "Player" : config.playerName;
            } else {
                if (*nextName == config.playerName) ++nextName;
                k.name = *nextName++;
            }
            k.avatar = k.isPlayer ? config.playerAvatar : makeRandomOpponentAvatar(i, raceSeed);
            if (k.isPlayer) {
                k.kartColor = config.playerKartStyle.primaryColor;
                k.kartSecondaryColor = config.playerKartStyle.effectiveSecondary();
                k.matchDriverSuit = config.playerKartStyle.matchDriverSuit;
            } else {
                k.kartColor = kKartPrimaryPalette[static_cast<size_t>(i)];
                k.kartSecondaryColor = kKartSecondaryPalette[static_cast<size_t>(i)];
                k.matchDriverSuit = true;
            }
        }

        // Staggered 2-by-2 Mario Kart starting grid behind Start/Finish (normT = 0)
        // Higher slot = closer to the start line!
        const int slotFromFront = (n - 1) - gridSlotForRacer[static_cast<size_t>(i)];
        const float behindArc = 26.0f + static_cast<float>(slotFromFront) * 20.0f;
        const float startNormDelta = -behindArc / std::max(1.0f, track_.totalLength);
        const float normT = std::fmod(1.0f + startNormDelta, 1.0f);
        const float latOff = ((slotFromFront & 1) == 0) ? -22.0f : +22.0f;

        track_.worldPosAt(normT, latOff, k.x, k.y, k.heading);
        k.prevNormT = normT;
        k.progressLaps = startNormDelta; // Negative slightly behind finish line
        k.checkpointStage = 0;
        k.completedLaps = 0;
        k.place = slotFromFront + 1;
        k.aiLaneOffset = latOff * 0.85f;
        if (!k.isPlayer) {
            const int skill = std::max(0, i - 1);
            k.aiSkillSpeedFactor = kAiSpeedFactors[static_cast<size_t>(skill)];
        }
        karts_.push_back(std::move(k));
    }
}

void KartEngine::spawnItemBoxes() {
    itemBoxes_.clear();
    int nextId = 1;
    const float span = track_.roadHalfWidth * 0.68f;
    for (const auto& row : track_.itemRows) {
        const int cnt = std::clamp(row.count, 1, 5);
        for (int j = 0; j < cnt; ++j) {
            const float u = (cnt == 1) ? 0.0f : (-1.0f + 2.0f * (static_cast<float>(j) / static_cast<float>(cnt - 1)));
            TrackItemBox box;
            box.id = nextId++;
            box.normT = row.normT;
            float dummyHeading = 0.0f;
            track_.worldPosAt(row.normT, u * span, box.x, box.y, dummyHeading);
            box.active = true;
            box.respawnTimer = 0.0f;
            box.spinPhase = static_cast<float>(nextId) * 0.7f;
            itemBoxes_.push_back(box);
        }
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

    if (phase_ == RacePhase::Intro) {
        introTimer_ -= dt;
        if (introTimer_ <= 0.0f) {
            introTimer_ = 0.0f;
            phase_ = (countdownTimer_ > 0.0f) ? RacePhase::Countdown : RacePhase::Racing;
            statusBanner_ = (phase_ == RacePhase::Countdown) ? "Preparar..." : "GO!";
        }
        return;
    }

    if (phase_ == RacePhase::Countdown) {
        if (!karts_.empty() && karts_[0].isPlayer) {
            KartState& p = karts_[0];
            p.accelerating = playerInput.accelerate;
            if (playerInput.accelerate) {
                p.engineVibPhase += dt * 26.0f;
                if (countdownTimer_ <= 1.20f) {
                    p.countdownRevSec += dt;
                }
            } else {
                p.countdownRevSec = 0.0f;
            }
        }
        countdownTimer_ -= dt;
        if (countdownTimer_ <= 0.0f) {
            countdownTimer_ = 0.0f;
            phase_ = RacePhase::Racing;
            if (!karts_.empty() && karts_[0].countdownRevSec >= 0.25f && karts_[0].countdownRevSec <= 1.15f) {
                karts_[0].boostTimer = 0.65f;
                karts_[0].boostSpeedBonus = 0.28f;
                statusBanner_ = "LARGADA TURBO!";
            } else {
                statusBanner_ = "GO!";
            }
        }
        return;
    }

    if (phase_ == RacePhase::Finished) {
        return;
    }

    raceElapsedSec_ += dt;

    // 1. Step each kart
    for (int i = 0; i < static_cast<int>(karts_.size()); ++i) {
        auto& kart = karts_[static_cast<size_t>(i)];
        if (!track_.tunnels.empty() && recoverFromGap(kart, dt)) continue;
        KartInput in{};
        if (kart.isPlayer) {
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

    // 2. Kart-to-kart & Fixed Track Obstacle collisions
    resolveKartToKartCollisions();
    resolveObstacleCollisions();

    // 3. Re-clamp barriers & update lap/anti-cheat progress after collision push
    const float maxLat = track_.roadHalfWidth + track_.barrierMargin - kKartRadius;
    for (auto& k : karts_) {
        if (k.gapRecoverySec > 0.0f) continue;
        const TrackQuery q = track_.queryPoint(k.x, k.y);
        if (q.absLat > maxLat) {
            const float sign = (q.signedLat >= 0.0f) ? 1.0f : -1.0f;
            k.x = q.centerX + q.nx * (sign * maxLat);
            k.y = q.centerY + q.ny * (sign * maxLat);
        }
        updateLapAndProgress(k);
    }

    // 4. Item boxes, bananas, forward shells
    updateItemBoxes(dt);
    updateBananas(dt);
    updateShells(dt);

    // 5. Standings & player race completion
    updateStandings();

    if (lastRaceConfig_.allCpu) {
        if (finishedCount_ == numRacers()) {
            phase_ = RacePhase::Finished;
            finalizeRaceCupPoints();
        }
        return;
    }
    if (!karts_.empty() && karts_[0].finished) {
        phase_ = RacePhase::Finished;
        finalizeRaceCupPoints();
        statusBanner_ = std::to_string(karts_[0].place) + "º Lugar!";
        pendingWinGold_ = championshipGold();
    }
}

void KartEngine::setPlayerKartStyle(const KartStyle& style) {
    lastRaceConfig_.playerKartStyle = style;
    if (karts_.empty() || !karts_[0].isPlayer) return;
    karts_[0].kartColor = style.primaryColor;
    karts_[0].kartSecondaryColor = style.effectiveSecondary();
    karts_[0].matchDriverSuit = style.matchDriverSuit;
}

bool KartEngine::recoverFromGap(KartState& k, float dt) {
    if (k.gapRecoverySec <= 0.0f) {
        if (k.rampAirborne || track_.sampleSurface(k.x, k.y) != SurfaceType::Gap) return false;
        const float t = track_.queryPoint(k.x, k.y).normT;
        const auto nearest = std::min_element(track_.tunnels.begin(), track_.tunnels.end(),
            [t](const TrackTunnel& a, const TrackTunnel& b) {
                return std::fabs(wrapNormTDelta((a.exitT + a.landingT) * 0.5f, t)) <
                       std::fabs(wrapNormTDelta((b.exitT + b.landingT) * 0.5f, t));
            });
        k.gapRecoveryEntryT = nearest->entryT;
        k.gapRecoverySec = KartState::kGapFadeSec * 2.0f;
        k.speed = 0.0f;
        k.accelerating = false;
        k.drifting = false;
        k.driftDir = 0;
        k.driftChargeSec = 0.0f;
        k.boostTimer = k.nitroTimer = 0.0f;
        k.spinTimer = k.spinVisualAngle = 0.0f;
        k.hopVel = k.hopOffset = 0.0f;
        k.steerRamp = k.steerVisual = 0.0f;
        k.onJumpRamp = k.prevDriftHeld = false;
        return true;
    }
    const float previous = k.gapRecoverySec;
    k.gapRecoverySec = std::max(0.0f, previous - dt);
    if (previous > KartState::kGapFadeSec && k.gapRecoverySec <= KartState::kGapFadeSec) {
        const float t = k.gapRecoveryEntryT;
        const float lane = k.isPlayer ? 0.0f : k.aiLaneOffset * 0.5f;
        track_.worldPosAt(t, lane, k.x, k.y, k.heading);
        k.prevNormT = t;
        k.invulnTimer = 0.7f;
        k.boostPadCooldown = 0.0f;
    }
    return true;
}

void KartEngine::stepKartPhysics(int index, float dt, const KartInput& input) {
    KartState& k = karts_[static_cast<size_t>(index)];

    k.invulnTimer = std::max(0.0f, k.invulnTimer - dt);
    k.boostTimer = std::max(0.0f, k.boostTimer - dt);
    k.nitroTimer = std::max(0.0f, k.nitroTimer - dt);
    k.shieldBreakFlash = std::max(0.0f, k.shieldBreakFlash - dt);
    k.boostPadCooldown = std::max(0.0f, k.boostPadCooldown - dt);

    if (k.spinTimer > 0.0f) {
        k.spinTimer = std::max(0.0f, k.spinTimer - dt);
        k.spinVisualAngle += (4.0f * kPi / kSpinoutDurationSec) * dt;
        k.speed *= std::max(0.0f, 1.0f - 2.2f * dt);
        k.steerRamp *= std::max(0.0f, 1.0f - 8.0f * dt);
        k.steerVisual = k.steerRamp;
        k.visualYawDeg *= std::max(0.0f, 1.0f - 8.0f * dt);
        k.accelerating = false;
        k.drifting = false;
        k.driftDir = 0;
        k.driftChargeSec = 0.0f;
        k.driftYawVisual *= std::max(0.0f, 1.0f - 10.0f * dt);
        k.hopOffset = 0.0f;
        k.hopVel = 0.0f;
        k.onJumpRamp = false;
        k.rampAirborne = false;
        k.inWater = false;
        k.prevDriftHeld = false;
        k.x += kartCos(k.heading) * k.speed * dt;
        k.y += kartSin(k.heading) * k.speed * dt;
        if (k.spinTimer <= 0.0f) {
            k.spinVisualAngle = 0.0f;
        }
    } else {
        const SurfaceType surf = track_.sampleSurface(k.x, k.y);
        k.offRoad = (surf == SurfaceType::OffRoad || surf == SurfaceType::OutOfBounds);

        const bool current = rules_ >= KartRules::Desert;
        const TrackRamp* ramp = nullptr;
        if (current && (surf == SurfaceType::JumpRamp || surf == SurfaceType::ShallowWater)) {
            const auto q = track_.queryPoint(k.x, k.y);
            for (const auto& candidate : track_.ramps) {
                if (rules_ < KartRules::NeonTunnel ||
                    (q.normT >= candidate.startT && q.normT <= candidate.lipT + 0.0004f &&
                     std::fabs(q.signedLat - candidate.lateral) <= candidate.halfWidth + 2.5f)) {
                    ramp = &candidate;
                    break;
                }
            }
        }
        const bool onDeck = ramp && (rules_ >= KartRules::NeonTunnel || surf == SurfaceType::JumpRamp || [&] {
            const auto q = track_.queryPoint(k.x, k.y);
            return q.normT <= ramp->lipT && std::fabs(q.signedLat - ramp->lateral) <= ramp->halfWidth;
        }());
        k.inWater = current && surf == SurfaceType::ShallowWater && !onDeck && !k.rampAirborne;
        if (surf == SurfaceType::JumpRamp && !k.onJumpRamp && k.hopOffset <= 0.01f &&
            k.speed > (current ? 100.0f : 55.0f) && (!current || (ramp && [&] {
                const auto tangent = track_.sampleAtNormT(ramp->lipT);
                return kartCos(k.heading) * tangent.tx + kartSin(k.heading) * tangent.ty > 0.75f;
            }()))) {
            k.hopVel = current ? 355.0f : 220.0f;
            if (k.isPlayer) ++k.jumpSounds;
            k.rampAirborne = current;
            if (current) k.hopOffset = ramp->height;
        }
        k.onJumpRamp = surf == SurfaceType::JumpRamp;

        if (surf == SurfaceType::TunnelBoost && input.accelerate && !input.brakeOrReverse) {
            k.boostTimer = std::max(k.boostTimer, 0.15f);
            k.boostSpeedBonus = std::max(k.boostSpeedBonus, 0.28f);
        } else if (surf == SurfaceType::BoostPad && k.boostPadCooldown <= 0.0f && k.speed > 40.0f) {
            k.boostTimer = std::max(k.boostTimer, 0.62f);
            k.boostSpeedBonus = std::max(k.boostSpeedBonus, 0.28f);
            k.boostPadCooldown = 0.75f;
            if (k.isPlayer) statusBanner_ = "TURBO PAD!";
        }
        if (k.rampAirborne && surf == SurfaceType::Gap) k.offRoad = false;

        const bool tunedBot = !k.isPlayer &&
                              !(rules_ >= KartRules::EqualPace && difficulty_ == KartDifficulty::Cc150);
        // Keep the original speed modifiers for lower classes and their recorded replays.
        float capScale = tunedBot ? k.aiSkillSpeedFactor : 1.0f;
        if (tunedBot && rules_ >= KartRules::Balanced50cc && difficulty_ == KartDifficulty::Cc50 &&
            surf != SurfaceType::TunnelBoost && !k.rampAirborne) {
            capScale *= 0.92f;
        }
        if (tunedBot && karts_[0].isPlayer) {
            const float deltaLaps = k.progressLaps - karts_[0].progressLaps;
            if (difficulty_ == KartDifficulty::Cc50) {
                if (deltaLaps > 0.14f) capScale *= 0.96f;
                else if (deltaLaps < -0.09f) capScale *= 1.06f;
            } else if (difficulty_ == KartDifficulty::Cc100) {
                if (deltaLaps > 0.18f) capScale *= 0.98f;
                else if (deltaLaps < -0.07f) capScale *= 1.08f;
            } else if (deltaLaps < -0.06f) {
                capScale *= 1.08f;
            }
        }

        const bool legacyExpertBoost = rules_ == KartRules::Desert && !k.isPlayer && difficulty_ == KartDifficulty::Cc150;
        if (legacyExpertBoost) capScale *= 1.14f;
        const float steerClamped = std::clamp(input.steer, -1.0f, 1.0f);
        const bool driftBtnEdge = input.drift && !k.prevDriftHeld;
        k.prevDriftHeld = input.drift;

        const float maxClassSpd = classMaxRoadSpeed();
        const bool nitroActive = (k.nitroTimer > 0.0f);
        const bool boostActive = (k.boostTimer > 0.0f || nitroActive);
        const float boostScale = boostActive ? (1.0f + k.boostSpeedBonus) : 1.0f;
        // Authentic Mario Kart / CTR Speed Retention:
        // - Normal hard full-lock steering scrubs ~4.5% speed
        // - Active Drift scrubs speed to ~84%..90% (lateral tire slip!), rewarding the Mini-Turbo burst on exit!
        // - NitroBoost ignores off-road drag cleanly so you can blast across grass/sand shortcuts!
        const float intoApexNow = (k.drifting && k.driftDir != 0)
                                      ? std::max(0.0f, steerClamped * static_cast<float>(k.driftDir))
                                      : 0.0f;
        const float driftScrub = (k.drifting && !boostActive) ? (0.90f - 0.06f * intoApexNow) : 1.0f;
        const float normalScrub = (!k.drifting && !k.offRoad && !boostActive && std::fabs(k.steerRamp) > 0.72f) ? 0.955f : 1.0f;
        const float baseSurfSpd = (k.offRoad && !nitroActive) ? kMaxGrassSpeed : maxClassSpd;
        const float maxFwd = baseSurfSpd * capScale * boostScale * driftScrub * normalScrub *
                             (k.inWater ? 0.62f : 1.0f);

        // Smooth Analog-to-Digital Steering Momentum Accumulator (SNES / MK64 feel — gradual turn-in!)
        if (std::fabs(steerClamped) > 0.04f) {
            const bool reversingSteer = (steerClamped * k.steerRamp < 0.0f);
            const float rampRate = reversingSteer ? 7.8f : 4.4f; // ~0.23s progressive ramp-in!
            const float diff = steerClamped - k.steerRamp;
            const float stepVal = rampRate * dt;
            if (std::fabs(diff) <= stepVal) k.steerRamp = steerClamped;
            else k.steerRamp += (diff > 0.0f ? stepVal : -stepVal);
        } else {
            const float recenterStep = 7.2f * dt;
            if (std::fabs(k.steerRamp) <= recenterStep) k.steerRamp = 0.0f;
            else k.steerRamp += (k.steerRamp > 0.0f ? -recenterStep : recenterStep);
        }
        k.steerVisual = k.steerRamp;

        // Longitudinal speed with authentic 3-gear diminishing-returns Mario Kart acceleration curve (~2.9s 0->100%)!
        if (input.brakeOrReverse) {
            if (k.speed > 4.0f) {
                k.speed = std::max(0.0f, k.speed - 360.0f * dt);
            } else {
                k.speed = std::max(kReverseMaxSpeed, k.speed - 150.0f * dt);
            }
            k.accelerating = false;
        } else if (input.accelerate || boostActive) {
            float accelRate = 0.0f;
            if (boostActive) {
                accelRate = 430.0f; // Explosive Rocket Start / Mini-Turbo / Boost Pad / Nitro surge!
            } else {
                const float spdFrac = std::clamp(k.speed / std::max(1.0f, maxClassSpd), 0.0f, 1.0f);
                if (spdFrac < 0.45f)      accelRate = 135.0f; // Gear 1: crisp launch off the line (~0.78s)
                else if (spdFrac < 0.80f) accelRate = 82.0f;  // Gear 2: steady mid-range pull (~1.00s)
                else                      accelRate = 44.0f;  // Gear 3: gradual top-end climb (~1.10s) -> ~2.9s total!
                if (k.offRoad) accelRate *= 0.65f;
            }
            if (k.inWater) accelRate *= 0.67f;
            if (legacyExpertBoost) accelRate *= 1.20f;
            if (k.speed < maxFwd) {
                k.speed = std::min(maxFwd, k.speed + accelRate * dt);
            } else {
                // Smooth drag down when entering drift (gradual scrub) or off-road (heavier drag)
                const float dragRate = k.inWater ? 310.0f : k.offRoad ? 245.0f : (k.drifting ? 115.0f : 185.0f);
                k.speed = std::max(maxFwd, k.speed - dragRate * dt);
            }
            k.accelerating = (k.speed > 18.0f);
        } else {
            const float coastDecel = k.inWater ? 255.0f : k.offRoad ? 220.0f : 105.0f;
            if (k.speed > 0.0f) {
                k.speed = std::max(0.0f, k.speed - coastDecel * dt);
            } else if (k.speed < 0.0f) {
                k.speed = std::min(0.0f, k.speed + coastDecel * dt);
            }
            k.accelerating = false;
        }

        // Engine & tire rumble phase
        k.engineVibPhase += dt * (6.0f + std::fabs(k.speed) * 0.11f + (k.boostTimer > 0.0f ? 14.0f : 0.0f));

        // Real SNES Hop (independent tap jump!) + Power-Slide Drift (hold Shift/L1 + steer!)
        if (driftBtnEdge && k.hopOffset <= 0.01f && (rules_ == KartRules::Original || k.hopVel <= 0.0f) && k.speed > 25.0f) {
            k.hopVel = 128.0f; // Crisp Mario Kart hop!
            if (k.isPlayer) ++k.jumpSounds;
        }
        if (k.hopOffset > 0.0f || k.hopVel != 0.0f) {
            k.hopOffset += k.hopVel * dt;
            k.hopVel -= 690.0f * dt;
            if (k.hopOffset <= 0.0f) {
                k.hopOffset = 0.0f;
                k.hopVel = 0.0f;
                k.rampAirborne = false;
            }
        }

        if (!k.drifting) {
            // Explicit manual hop-drift only! Normal steering NEVER snaps into 45-deg drift automatically!
            const bool manualStart = input.drift && !k.offRoad && k.speed > 100.0f && std::fabs(steerClamped) > 0.16f;
            if (manualStart) {
                k.drifting = true;
                k.driftDir = (steerClamped > 0.0f) ? 1 : -1;
                k.driftChargeSec = 0.0f;
            }
        } else {
            const bool keepManual = input.drift && !k.offRoad && k.speed > 80.0f;
            if (keepManual) {
                // Steering into the apex charges Mini-Turbo faster (just like Mario Kart!)
                const float intoApex = std::max(0.0f, steerClamped * static_cast<float>(k.driftDir));
                k.driftChargeSec += dt * (0.85f + 0.45f * intoApex);
            } else {
                // Release 3-tier Mini-Turbo boost!
                if (k.driftChargeSec >= 2.05f) {
                    k.boostTimer = std::max(k.boostTimer, 1.15f);
                    k.boostSpeedBonus = 0.32f;
                    if (k.isPlayer) statusBanner_ = "ULTRA TURBO!";
                } else if (k.driftChargeSec >= 1.25f) {
                    k.boostTimer = std::max(k.boostTimer, 0.85f);
                    k.boostSpeedBonus = 0.26f;
                    if (k.isPlayer) statusBanner_ = "SUPER TURBO!";
                } else if (k.driftChargeSec >= 0.55f) {
                    k.boostTimer = std::max(k.boostTimer, 0.55f);
                    k.boostSpeedBonus = 0.19f;
                    if (k.isPlayer) statusBanner_ = "MINI-TURBO!";
                }
                k.drifting = false;
                k.driftDir = 0;
                k.driftChargeSec = 0.0f;
            }
        }

        // Progressive visual yaw angle (degrees):
        // Normal steering smoothly glides 0 -> 10 -> 22 deg (NEVER 45 deg!)
        // Active Drift slides smoothly out to 42..46 deg (NW / NE!)
        const float targetDriftYaw = k.drifting ? static_cast<float>(k.driftDir) : 0.0f;
        k.driftYawVisual += (targetDriftYaw - k.driftYawVisual) * std::min(1.0f, dt * 10.0f);

        const float targetVisualYawDeg = k.drifting
                                             ? (static_cast<float>(k.driftDir) * 43.0f + steerClamped * 4.0f)
                                             : (k.steerRamp * 23.0f);
        k.visualYawDeg += (targetVisualYawDeg - k.visualYawDeg) * std::min(1.0f, dt * 11.5f);

        const float absSpd = std::fabs(k.speed);
        const float reverseSign = (k.speed < -4.0f) ? -1.0f : 1.0f;
        float yawRateRadPerSec = 0.0f;
        if (absSpd >= 4.0f) {
            if (k.drifting && k.driftDir != 0) {
                // Power-slide Drift unlocks sharp apex carving AT FULL SPEED!
                // Steer into apex -> ~2.22 rad/s (R~106); neutral -> 1.28 rad/s; counter-steer -> 0.34 rad/s!
                const float dSign = static_cast<float>(k.driftDir);
                const float into = steerClamped * dSign; // [-1..+1]
                const float driftTurnRate = 1.28f + 0.94f * into;
                yawRateRadPerSec = dSign * driftTurnRate;
            } else {
                // True Arcade Speed-Dependent Understeer:
                // Slow/braking (~90-120): crisp ~1.88 rad/s (tight corners clear easily after braking!)
                // Full top speed (~235+): drops to ~1.08 rad/s (R~218 -> tight hairpins require Braking OR Drift!)
                const float lowAuthority = std::clamp(0.45f + 0.55f * (absSpd / 95.0f), 0.0f, 1.0f);
                const float hiSpeedRatio = std::clamp((absSpd - 85.0f) / std::max(1.0f, maxClassSpd - 85.0f), 0.0f, 1.0f);
                const float normalTurnRate = (1.98f - 0.90f * hiSpeedRatio) * lowAuthority;
                yawRateRadPerSec = k.steerRamp * normalTurnRate;
            }
        }
        k.heading = wrapAnglePi(k.heading + yawRateRadPerSec * reverseSign * dt);

        // Travel velocity with subtle outward drift slip vector during active power-slide
        const float travelAngle = k.drifting
                                      ? wrapAnglePi(k.heading - static_cast<float>(k.driftDir) * 0.14f)
                                      : k.heading;
        k.x += kartCos(travelAngle) * k.speed * dt;
        k.y += kartSin(travelAngle) * k.speed * dt;
    }

    // Spline Barrier Wall Clamp & Smooth Tangent Deflection
    const TrackQuery q = track_.queryPoint(k.x, k.y);
    const float maxLat = track_.roadHalfWidth + track_.barrierMargin - kKartRadius;
    const float fwdX = kartCos(k.heading);
    const float fwdY = kartSin(k.heading);
    k.wrongWay = (fwdX * q.tx + fwdY * q.ty) < -0.45f;

    if (q.absLat > maxLat) {
        const float sign = (q.signedLat >= 0.0f) ? 1.0f : -1.0f;
        k.x = q.centerX + q.nx * (sign * maxLat);
        k.y = q.centerY + q.ny * (sign * maxLat);
        const float radialDot = (fwdX * q.nx + fwdY * q.ny) * sign;
        if (k.speed > 10.0f && radialDot > 0.1f) {
            if (k.isPlayer && k.speed * radialDot > 22.0f) ++k.impactSounds;
            k.speed *= 0.75f;
            const float tangHeading = kartHeading(q.ty, q.tx);
            k.heading = wrapAnglePi(k.heading + wrapAnglePi(tangHeading - k.heading) * 0.28f);
        } else if (k.speed < -10.0f && radialDot < -0.1f) {
            if (k.isPlayer && k.speed * radialDot > 12.0f) ++k.impactSounds;
            k.speed *= 0.75f;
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
    const TrackQuery q = track_.queryPoint(self.x, self.y);
    const float W = track_.roadHalfWidth;
    float targetLat = std::clamp(self.aiLaneOffset, -W * 0.58f, W * 0.58f);
    const bool expert = rules_ >= KartRules::Desert && difficulty_ == KartDifficulty::Cc150;
    const bool racecraft = rules_ >= KartRules::TwinTunnels && expert;
    const bool balanced50 = rules_ >= KartRules::Balanced50cc && difficulty_ == KartDifficulty::Cc50;
    const bool smartSteer = racecraft || balanced50;
    float approachCurve = 0.0f;
    if (smartSteer) {
        const auto bend = track_.sampleAtNormT(q.normT + (95.0f + self.speed * 0.25f) / track_.totalLength);
        approachCurve = kartHeading(q.tx * bend.ty - q.ty * bend.tx, q.tx * bend.tx + q.ty * bend.ty);
        // Aim for the inside of a sustained bend. Keep a smaller driver-specific lane bias.
        const float laneWeight = racecraft ? 0.45f : 0.55f;
        const float curveWeight = racecraft ? 0.85f : 0.65f;
        targetLat = std::clamp(self.aiLaneOffset * laneWeight + approachCurve * W * curveWeight, -W * 0.47f, W * 0.47f);
    }

    for (const auto& bp : track_.boostPads) {
        const float dn = wrapNormTDelta(bp.normT, q.normT);
        if (smartSteer ? (dn * track_.totalLength > 5.0f && dn * track_.totalLength < 163.0f)
                       : (dn > 0.004f && dn < 0.042f)) {
            targetLat = std::clamp(bp.lateralOffset, -W * 0.60f, W * 0.60f);
            break;
        }
    }

    if (expert || balanced50) {
        for (const auto& ramp : track_.ramps) {
            const float toLip = wrapNormTDelta(ramp.lipT, q.normT);
            if (toLip > 0.0f && (smartSteer ? toLip * track_.totalLength < 175.0f : toLip < 0.032f)) {
                targetLat = ramp.lateral;
                break;
            }
        }
    }
    const bool longTrack = !track_.tunnels.empty();
    const float lapScale = longTrack ? 1.0f / 3.0f : 1.0f;
    const bool inTunnelLine = std::any_of(track_.tunnels.begin(), track_.tunnels.end(), [&](const TrackTunnel& t) {
        return q.normT >= t.entryT - 0.005f && q.normT <= t.landingT + 0.003f;
    });
    if (inTunnelLine) targetLat = self.aiLaneOffset * 0.4f;

    // 2. Smart multi-lane avoidance for Fixed Track Obstacles & Bananas!
    static constexpr std::array<float, 5> kLaneFracs = {{-0.62f, -0.32f, 0.0f, +0.32f, +0.62f}};
    auto hazardPenaltyForLane = [&](float laneLat) -> float {
        float pen = 0.0f;
        for (const auto& ob : track_.obstacles) {
            const float dn = wrapNormTDelta(ob.normT, q.normT);
            if (dn > 0.001f && dn < 0.046f) {
                const float dLat = std::fabs(laneLat - ob.lateralOffset);
                const float clearance = ob.radius + kKartRadius + 10.0f;
                if (dLat < clearance) {
                    pen += (clearance - dLat) * (2.5f / std::max(0.004f, dn));
                }
            }
        }
        for (const auto& b : bananas_) {
            const TrackQuery bq = track_.queryPoint(b.x, b.y);
            const float dn = wrapNormTDelta(bq.normT, q.normT);
            if (dn > 0.002f && dn < 0.040f) {
                const float dLat = std::fabs(laneLat - bq.signedLat);
                if (dLat < 30.0f) {
                    pen += (30.0f - dLat) * (2.0f / std::max(0.004f, dn));
                }
            }
        }
        return pen;
    };

    auto trafficPenalty = [&](float laneLat) {
        if (!racecraft || inTunnelLine) return 0.0f;
        float penalty = 0.0f;
        for (const auto& rival : karts_) {
            if (rival.index == index || rival.speed >= self.speed - 12.0f) continue;
            const float dx = rival.x - self.x, dy = rival.y - self.y;
            const float forward = dx * q.tx + dy * q.ty;
            if (forward < 13.0f || forward > 94.0f) continue;
            const float rivalLane = q.signedLat + dx * q.nx + dy * q.ny;
            const float clearance = std::fabs(laneLat - rivalLane);
            if (clearance < 23.0f) penalty += (23.0f - clearance) * (94.0f - forward) * 0.035f;
        }
        return penalty;
    };
    if (hazardPenaltyForLane(targetLat) + trafficPenalty(targetLat) > 1.0f) {
        float bestLat = targetLat;
        float bestScore = 1e9f;
        for (float frac : kLaneFracs) {
            const float cand = frac * W;
            const float score = hazardPenaltyForLane(cand) + trafficPenalty(cand) + std::fabs(cand - q.signedLat) * 0.15f;
            if (score < bestScore) {
                bestScore = score;
                bestLat = cand;
            }
        }
        targetLat = bestLat;
    }

    // 3. Look ahead for steering + upcoming curve curvature (for real apex drifting & hairpin braking!)
    const float lookAhead = (expert || balanced50) ? std::clamp((55.0f + self.speed * 0.25f) / track_.totalLength,
                                                                0.012f, 0.024f) : 0.024f;
    const float lookT = std::fmod(q.normT + ((expert || balanced50) && longTrack ? 0.009f : lookAhead * lapScale), 1.0f);
    const float farT = std::fmod(q.normT + ((expert || balanced50) ? 0.035f : 0.056f) * lapScale, 1.0f);
    float tx = 0.0f, ty = 0.0f, nearH = 0.0f;
    float fx = 0.0f, fy = 0.0f, farH = 0.0f;
    track_.worldPosAt(lookT, targetLat, tx, ty, nearH);
    track_.worldPosAt(farT,  targetLat, fx, fy, farH);

    const float desiredHeading = kartHeading(ty - self.y, tx - self.x);
    const float err = wrapAnglePi(desiredHeading - self.heading);
    const float upcomingCurve = wrapAnglePi(farH - nearH);
    in.steer = std::clamp(err * 2.6f, -1.0f, 1.0f);

    // Bots actively power-slide drift hairpins & RELEASE exiting the corner to earn real Mini-Turbos!
    const bool sharpTurnNow = (std::fabs(err) > 0.28f || std::fabs(upcomingCurve) > 0.38f);
    const float chargeLimit = difficulty_ == KartDifficulty::Cc50 ? 1.05f
                            : difficulty_ == KartDifficulty::Cc100 ? 1.45f : 2.15f;
    const bool shouldContinueDrift = self.drifting &&
                                     (std::fabs(upcomingCurve) > 0.18f || std::fabs(err) > 0.16f) &&
                                     self.driftChargeSec < chargeLimit;
    if (!self.offRoad && self.speed > 135.0f && (sharpTurnNow || shouldContinueDrift)) {
        in.drift = true;
        if (!self.drifting && std::fabs(in.steer) < 0.25f) {
            in.steer = (upcomingCurve >= 0.0f) ? 0.85f : -0.85f;
        }
    } else {
        in.drift = false; // Releasing triggers Mini-Turbo!
    }

    // Brake briefly if entering an extreme hairpin off-line (prevents bots plowing into barriers!)
    if (smartSteer) {
        const float bend = std::max(std::fabs(upcomingCurve), std::fabs(approachCurve));
        const bool sameDirection = (self.driftDir * err > 0.02f);
        const bool startDrift = std::fabs(err) > 0.19f && bend > 0.25f && !self.rampAirborne;
        const float maxHoldCharge = racecraft ? 2.1f : 0.85f;
        const bool holdDrift = self.drifting && sameDirection && self.driftChargeSec < maxHoldCharge;
        in.drift = !inTunnelLine && !self.offRoad && !self.inWater && self.speed > 125.0f &&
                   (self.drifting ? holdDrift : startDrift);
        if (in.drift && self.drifting) {
            const float rate = std::clamp(std::fabs(err) * 3.4f, 0.36f, 2.22f);
            in.steer = self.driftDir * (rate - 1.28f) / 0.94f;
        } else if (in.drift) {
            in.steer = std::copysign(std::max(0.24f, std::fabs(in.steer)), err);
        }
    }
    if (!in.drift && std::fabs(err) > (smartSteer ? 0.69f : 0.85f) && self.speed > 140.0f) {
        in.accelerate = false;
        in.brakeOrReverse = true;
    }

    // 4. Lower, realistic item usage cadence
    if (self.heldItem != KartItem::None) {
        selfMut.aiItemHoldTimer += dt;
        const float minWait = expert ? 0.32f : (difficulty_ == KartDifficulty::Cc150) ? 0.65f : 1.8f;
        const float maxWait = expert ? 2.3f : (difficulty_ == KartDifficulty::Cc150) ? 3.75f : 6.5f;
        if (selfMut.aiItemHoldTimer >= minWait) {
            if (self.heldItem == KartItem::Shield) {
                if (!self.shieldActive) in.useItem = true;
            } else if (self.heldItem == KartItem::NitroBoost) {
                // Fire Nitro on straightaways or right after slowing down!
                if (std::fabs(upcomingCurve) < 0.24f || self.speed < 140.0f) {
                    in.useItem = true;
                }
            } else if (self.heldItem == KartItem::ForwardShell) {
                for (const auto& other : karts_) {
                    if (other.index == self.index) continue;
                    const TrackQuery oq = track_.queryPoint(other.x, other.y);
                    const float dn = wrapNormTDelta(oq.normT, q.normT);
                    if (dn > 0.005f && dn < 0.055f && std::fabs(oq.signedLat - q.signedLat) < 28.0f) {
                        in.useItem = true;
                        break;
                    }
                }
            } else if (self.heldItem == KartItem::Banana) {
                for (const auto& other : karts_) {
                    if (other.index == self.index) continue;
                    const TrackQuery oq = track_.queryPoint(other.x, other.y);
                    const float dn = wrapNormTDelta(q.normT, oq.normT);
                    if (dn > 0.004f && dn < 0.040f && std::fabs(oq.signedLat - q.signedLat) < 28.0f) {
                        in.useItem = true;
                        break;
                    }
                }
            }
            if (!in.useItem && selfMut.aiItemHoldTimer > maxWait) {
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

    const float fx = kartCos(k.heading);
    const float fy = kartSin(k.heading);

    if (k.heldItem == KartItem::Banana) {
        HazardBanana b;
        b.id = nextEntityId_++;
        b.ownerIndex = k.index;
        // Spawns snugly right behind the rear bumper (clearly visible in full-screen viewport!)
        b.x = k.x - fx * 16.0f;
        b.y = k.y - fy * 16.0f;
        b.armGraceTimer = 0.28f;
        bananas_.push_back(b);
        if (k.isPlayer) statusBanner_ = "Banana solta!";
    } else if (k.heldItem == KartItem::ForwardShell) {
        ProjectileShell s;
        s.id = nextEntityId_++;
        s.ownerIndex = k.index;
        s.x = k.x + fx * 17.0f;
        s.y = k.y + fy * 17.0f;
        s.vx = fx * kShellSpeed;
        s.vy = fy * kShellSpeed;
        s.ttl = kShellTtlSec;
        s.bouncesLeft = kShellMaxBounces;
        s.ownerGraceTimer = 0.18f;
        shells_.push_back(s);
        if (k.isPlayer) statusBanner_ = "Casco lancado!";
    } else if (k.heldItem == KartItem::NitroBoost) {
        k.nitroTimer = std::max(k.nitroTimer, 1.65f);
        k.boostTimer = std::max(k.boostTimer, 1.65f);
        k.boostSpeedBonus = std::max(k.boostSpeedBonus, 0.38f);
        if (k.isPlayer) statusBanner_ = "NITRO TURBO!";
    } else if (k.heldItem == KartItem::Shield) {
        k.shieldActive = true;
        k.shieldBreakFlash = 0.0f;
        if (k.isPlayer) statusBanner_ = "ESCUDO ATIVADO!";
    }

    k.heldItem = KartItem::None;
    k.aiItemHoldTimer = 0.0f;
}

void KartEngine::resolveKartToKartCollisions() {
    const float minDist = kKartRadius * 2.0f;
    const float minDist2 = minDist * minDist;
    const int n = static_cast<int>(karts_.size());
    for (int i = 0; i < n; ++i) {
        for (int j = i + 1; j < n; ++j) {
            KartState& a = karts_[static_cast<size_t>(i)];
            KartState& b = karts_[static_cast<size_t>(j)];
            if (a.gapRecoverySec > 0.0f || b.gapRecoverySec > 0.0f) continue;
            const float dx = b.x - a.x;
            const float dy = b.y - a.y;
            const float d2 = dx * dx + dy * dy;
            if (d2 < minDist2 && d2 > 1e-5f) {
                const float d = std::sqrt(d2);
                const float overlap = (minDist - d) * 0.5f;
                const float nx = dx / d;
                const float ny = dy / d;
                a.x -= nx * overlap;
                a.y -= ny * overlap;
                b.x += nx * overlap;
                b.y += ny * overlap;
                if ((a.isPlayer || b.isPlayer) && std::fabs(a.speed - b.speed) > 20.0f) {
                    ++(a.isPlayer ? a : b).impactSounds;
                }
                const float avgSpd = (a.speed + b.speed) * 0.5f;
                a.speed = a.speed * 0.72f + avgSpd * 0.28f;
                b.speed = b.speed * 0.72f + avgSpd * 0.28f;
            }
        }
    }
}

void KartEngine::resolveObstacleCollisions() {
    if (track_.obstacles.empty()) return;
    for (auto& k : karts_) {
        if (k.gapRecoverySec > 0.0f) continue;
        for (const auto& ob : track_.obstacles) {
            const float minDist = ob.radius + kKartRadius;
            const float dx = k.x - ob.x;
            const float dy = k.y - ob.y;
            const float d2 = dx * dx + dy * dy;
            if (d2 < minDist * minDist) {
                const float d = std::max(0.01f, std::sqrt(d2));
                float nx = dx / d;
                float ny = dy / d;
                if (rules_ >= KartRules::Desert && d2 < 0.0001f) {
                    nx = -kartCos(k.heading);
                    ny = -kartSin(k.heading);
                }
                if (k.isPlayer && std::fabs(k.speed) > 26.0f) ++k.impactSounds;
                // Push cleanly outside obstacle collider
                k.x = ob.x + nx * (minDist + 1.5f);
                k.y = ob.y + ny * (minDist + 1.5f);
                if (k.invulnTimer <= 0.0f && k.spinTimer <= 0.0f && std::fabs(k.speed) > 45.0f) {
                    if (k.shieldActive) {
                        k.shieldActive = false;
                        k.shieldBreakFlash = 0.55f;
                        k.invulnTimer = 0.85f;
                        k.speed *= 0.85f;
                        if (k.isPlayer) statusBanner_ = "ESCUDO PROTEGEU!";
                    } else {
                        k.spinTimer = 0.65f;
                        k.invulnTimer = 1.25f;
                        k.spinVisualAngle = 0.0f;
                        k.speed *= 0.30f;
                        k.drifting = false;
                        k.driftDir = 0;
                        k.driftChargeSec = 0.0f;
                        if (k.isPlayer) statusBanner_ = "Bateu no obstaculo!";
                    }
                } else {
                    k.speed *= 0.65f;
                }
            }
        }
    }
}

void KartEngine::updateLapAndProgress(KartState& k) {
    const TrackQuery q = track_.queryPoint(k.x, k.y);
    const float curT = q.normT;
    const float deltaT = wrapNormTDelta(curT, k.prevNormT);
    k.progressLaps += deltaT;

    const int curQuarter = std::clamp(static_cast<int>(std::floor(curT * 4.0f)), 0, 3);
    const bool crossedStartFwd = (k.prevNormT > 0.75f && curT < 0.25f && deltaT > 0.0f);

    if (k.checkpointStage == 0 && curQuarter == 0 && k.progressLaps >= 0.0f) {
        k.checkpointStage = 1;
    } else if (k.checkpointStage == 1 && curQuarter == 1) {
        k.checkpointStage = 2;
    } else if (k.checkpointStage == 2 && curQuarter == 2) {
        k.checkpointStage = 3;
    } else if (k.checkpointStage == 3 && curQuarter == 3) {
        k.checkpointStage = 4;
    } else if (k.checkpointStage == 4 && crossedStartFwd) {
        ++k.completedLaps;
        k.checkpointStage = 1;
        if (k.completedLaps >= totalLaps_ && !k.finished) {
            k.finished = true;
            k.finishOrder = ++finishedCount_;
            k.finishTimeSec = raceElapsedSec_;
        }
    }

    k.prevNormT = curT;
}

void KartEngine::updateItemBoxes(float dt) {
    const float hitR2 = (kItemBoxRadius + kKartRadius) * (kItemBoxRadius + kKartRadius);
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
            const float dx = k.x - box.x;
            const float dy = k.y - box.y;
            if (dx * dx + dy * dy <= hitR2) {
                box.active = false;
                box.respawnTimer = kItemBoxRespawnSec;
                if (k.heldItem == KartItem::None) {
                    const uint32_t roll = nextRand() % 100u;
                    if (k.place == 1) {
                        // Leader: defensive (40% Banana, 30% Shield, 20% Shell, 10% Nitro)
                        if (roll < 40u)      k.heldItem = KartItem::Banana;
                        else if (roll < 70u) k.heldItem = KartItem::Shield;
                        else if (roll < 90u) k.heldItem = KartItem::ForwardShell;
                        else                 k.heldItem = KartItem::NitroBoost;
                    } else if (k.place <= 4) {
                        // Mid-pack: balanced 25% each
                        if (roll < 25u)      k.heldItem = KartItem::ForwardShell;
                        else if (roll < 50u) k.heldItem = KartItem::NitroBoost;
                        else if (roll < 75u) k.heldItem = KartItem::Shield;
                        else                 k.heldItem = KartItem::Banana;
                    } else {
                        // Back of pack: comeback power (45% Nitro, 30% Shell, 20% Shield, 5% Banana)
                        if (roll < 45u)      k.heldItem = KartItem::NitroBoost;
                        else if (roll < 75u) k.heldItem = KartItem::ForwardShell;
                        else if (roll < 95u) k.heldItem = KartItem::Shield;
                        else                 k.heldItem = KartItem::Banana;
                    }
                    if (k.isPlayer) {
                        switch (k.heldItem) {
                            case KartItem::Banana:       statusBanner_ = "Item: Banana!"; break;
                            case KartItem::ForwardShell: statusBanner_ = "Item: Casco Verde!"; break;
                            case KartItem::NitroBoost:   statusBanner_ = "Item: Nitro Boost!"; break;
                            case KartItem::Shield:       statusBanner_ = "Item: Escudo!"; break;
                            default: break;
                        }
                    }
                }
                break;
            }
        }
    }
}

void KartEngine::updateBananas(float dt) {
    const float hitR2 = (kBananaHitRadius + kKartRadius * 0.7f) * (kBananaHitRadius + kKartRadius * 0.7f);
    for (size_t i = 0; i < bananas_.size();) {
        auto& b = bananas_[i];
        b.armGraceTimer = std::max(0.0f, b.armGraceTimer - dt);
        bool triggered = false;
        for (auto& k : karts_) {
            if (k.index == b.ownerIndex && b.armGraceTimer > 0.0f) continue;
            if (k.invulnTimer > 0.0f || k.spinTimer > 0.0f) continue;
            const float dx = k.x - b.x;
            const float dy = k.y - b.y;
            if (dx * dx + dy * dy <= hitR2) {
                if (k.shieldActive) {
                    k.shieldActive = false;
                    k.shieldBreakFlash = 0.55f;
                    k.invulnTimer = 0.85f;
                    if (k.isPlayer) statusBanner_ = "ESCUDO PROTEGEU!";
                } else {
                    k.spinTimer = kSpinoutDurationSec;
                    k.invulnTimer = kPostHitInvulnSec;
                    k.spinVisualAngle = 0.0f;
                    k.speed *= 0.35f;
                    k.drifting = false;
                    k.driftDir = 0;
                    k.driftChargeSec = 0.0f;
                    if (k.isPlayer) statusBanner_ = "Escorregou na Banana!";
                }
                triggered = true;
                break;
            }
        }
        if (triggered) {
            bananas_.erase(bananas_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void KartEngine::updateShells(float dt) {
    const float hitR2 = (kShellRadius + kKartRadius) * (kShellRadius + kKartRadius);
    const float maxLat = track_.roadHalfWidth + track_.barrierMargin - kShellRadius;

    for (size_t i = 0; i < shells_.size();) {
        auto& s = shells_[i];
        s.ttl -= dt;
        s.ownerGraceTimer = std::max(0.0f, s.ownerGraceTimer - dt);
        if (s.ttl <= 0.0f) {
            shells_.erase(shells_.begin() + static_cast<ptrdiff_t>(i));
            continue;
        }

        s.x += s.vx * dt;
        s.y += s.vy * dt;

        // Barrier wall bounce along spline normal
        const TrackQuery q = track_.queryPoint(s.x, s.y);
        bool wallHit = false;
        if (q.absLat > maxLat) {
            const float sign = (q.signedLat >= 0.0f) ? 1.0f : -1.0f;
            s.x = q.centerX + q.nx * (sign * maxLat);
            s.y = q.centerY + q.ny * (sign * maxLat);
            const float nx = q.nx * sign;
            const float ny = q.ny * sign;
            const float dot = s.vx * nx + s.vy * ny;
            if (dot > 0.0f) {
                s.vx -= 2.0f * dot * nx;
                s.vy -= 2.0f * dot * ny;
                wallHit = true;
            }
        }
        // Bounce off Fixed Track Obstacles too!
        if (!wallHit) {
            for (const auto& ob : track_.obstacles) {
                const float rSum = ob.radius + kShellRadius;
                const float dx = s.x - ob.x;
                const float dy = s.y - ob.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < rSum * rSum && d2 > 1e-5f) {
                    const float d = std::sqrt(d2);
                    const float nx = dx / d;
                    const float ny = dy / d;
                    s.x = ob.x + nx * (rSum + 1.0f);
                    s.y = ob.y + ny * (rSum + 1.0f);
                    const float dot = s.vx * nx + s.vy * ny;
                    if (dot < 0.0f) {
                        s.vx -= 2.0f * dot * nx;
                        s.vy -= 2.0f * dot * ny;
                    }
                    wallHit = true;
                    break;
                }
            }
        }
        if (wallHit) {
            if (--s.bouncesLeft < 0) {
                shells_.erase(shells_.begin() + static_cast<ptrdiff_t>(i));
                continue;
            }
        }

        bool hitKart = false;
        for (auto& k : karts_) {
            if (k.index == s.ownerIndex && s.ownerGraceTimer > 0.0f) continue;
            if (k.invulnTimer > 0.0f || k.spinTimer > 0.0f) continue;
            const float dx = k.x - s.x;
            const float dy = k.y - s.y;
            if (dx * dx + dy * dy <= hitR2) {
                if (k.isPlayer) ++k.impactSounds;
                if (k.shieldActive) {
                    k.shieldActive = false;
                    k.shieldBreakFlash = 0.55f;
                    k.invulnTimer = 0.85f;
                    if (k.isPlayer) statusBanner_ = "ESCUDO PROTEGEU!";
                } else {
                    k.spinTimer = kSpinoutDurationSec;
                    k.invulnTimer = kPostHitInvulnSec;
                    k.spinVisualAngle = 0.0f;
                    k.speed *= 0.25f;
                    k.drifting = false;
                    k.driftDir = 0;
                    k.driftChargeSec = 0.0f;
                    if (k.isPlayer) statusBanner_ = "Acertado por Casco!";
                    else if (s.ownerIndex == 0) statusBanner_ = "Casco acertou rival!";
                }
                hitKart = true;
                break;
            }
        }
        if (hitKart) {
            shells_.erase(shells_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void KartEngine::updateStandings() {
    const int n = static_cast<int>(karts_.size());
    std::vector<int> order(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) order[static_cast<size_t>(i)] = i;

    std::sort(order.begin(), order.end(), [&](int a, int b) {
        const KartState& ka = karts_[static_cast<size_t>(a)];
        const KartState& kb = karts_[static_cast<size_t>(b)];
        if (ka.finished != kb.finished) return ka.finished;
        if (ka.finished && kb.finished) return ka.finishOrder < kb.finishOrder;
        if (ka.completedLaps != kb.completedLaps) return ka.completedLaps > kb.completedLaps;
        return ka.progressLaps > kb.progressLaps;
    });

    for (int rank = 0; rank < n; ++rank) {
        karts_[static_cast<size_t>(order[static_cast<size_t>(rank)])].place = rank + 1;
    }
}

void KartEngine::finalizeRaceCupPoints() {
    if (cupPointsFinalized_) return;
    cupPointsFinalized_ = true;
    if (isCupMode_) ++completedCupRaces_;
    for (auto& k : karts_) {
        k.prevCupPoints = (isCupMode_ && cupRaceIndex_ > 0) ? k.cupPoints : 0;
        k.prevCupRank = (isCupMode_ && cupRaceIndex_ > 0) ? k.cupRank : k.place;
        const int pIdx = std::clamp(k.place - 1, 0, static_cast<int>(kCupPointsByPlace.size()) - 1);
        k.lastRacePoints = kCupPointsByPlace[static_cast<size_t>(pIdx)];
        if (isCupMode_) {
            k.cupPoints += k.lastRacePoints;
        } else {
            k.cupPoints = k.lastRacePoints;
        }
    }

    const int n = static_cast<int>(karts_.size());
    std::vector<int> cupOrder(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) cupOrder[static_cast<size_t>(i)] = i;
    std::sort(cupOrder.begin(), cupOrder.end(), [&](int a, int b) {
        const KartState& ka = karts_[static_cast<size_t>(a)];
        const KartState& kb = karts_[static_cast<size_t>(b)];
        if (ka.cupPoints != kb.cupPoints) return ka.cupPoints > kb.cupPoints;
        return ka.place < kb.place;
    });
    for (int r = 0; r < n; ++r) {
        karts_[static_cast<size_t>(cupOrder[static_cast<size_t>(r)])].cupRank = r + 1;
    }
}

int KartEngine::championshipGold() const {
    if (!isCupComplete() || completedCupRaces_ != kCupTrackCount || !playerKart().isPlayer) return 0;
    return cupPodiumGold(difficulty_, playerKart().cupRank);
}

int cupPodiumGold(KartDifficulty difficulty, int rank) {
    if (rank < 1 || rank > 3) return 0;
    constexpr std::array<int, 3> standard = {2, 1, 1};
    constexpr std::array<int, 3> expert = {4, 3, 2};
    constexpr std::array<int, 3> professional = {9, 7, 5};
    switch (difficulty) {
        case KartDifficulty::Cc50:  return standard[rank - 1];
        case KartDifficulty::Cc100: return expert[rank - 1];
        case KartDifficulty::Cc150: return professional[rank - 1];
    }
    return 0;
}

int KartEngine::consumePendingWinGold() {
    if (pendingWinGold_ <= 0 || winGoldAwarded_) return 0;
    const int g = pendingWinGold_;
    pendingWinGold_ = 0;
    winGoldAwarded_ = true;
    return g;
}

bool KartEngine::grantItemForTest(int racerIndex, KartItem item) {
    if (racerIndex < 0 || racerIndex >= static_cast<int>(karts_.size())) return false;
    if (item != KartItem::None && item != KartItem::Banana && item != KartItem::ForwardShell &&
        item != KartItem::NitroBoost && item != KartItem::Shield) {
        return false;
    }
    karts_[static_cast<size_t>(racerIndex)].heldItem = item;
    return true;
}

} // namespace xc::loft::kart
