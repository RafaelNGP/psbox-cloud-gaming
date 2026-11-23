// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "loft/loft_types.h"

namespace xc::loft::kart {

// ============================================================================
// Track & Physics Constants (Circular SNES Mode-7 Ring Track)
// ============================================================================
inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 2.0f * kPi;

inline constexpr float kTrackCenterRadius = 420.0f;   // Centerline radius R
inline constexpr float kTrackHalfWidth = 72.0f;       // Asphalt road half-width W -> road [348..492]
inline constexpr float kInnerRoadRadius = kTrackCenterRadius - kTrackHalfWidth;  // 348.0f
inline constexpr float kOuterRoadRadius = kTrackCenterRadius + kTrackHalfWidth;  // 492.0f
inline constexpr float kInnerBarrierRadius = 300.0f;  // Inner grass curb + barrier wall
inline constexpr float kOuterBarrierRadius = 548.0f;  // Outer grass curb + barrier wall

inline constexpr float kKartRadius = 15.0f;
inline constexpr float kMaxRoadSpeed = 300.0f;
inline constexpr float kMaxGrassSpeed = 145.0f;
inline constexpr float kReverseMaxSpeed = -115.0f;
inline constexpr float kShellSpeed = 480.0f;          // Strictly > kMaxRoadSpeed

inline constexpr float kBananaHitRadius = 18.0f;
inline constexpr float kShellRadius = 11.0f;
inline constexpr float kItemBoxRadius = 24.0f;
inline constexpr float kItemBoxRespawnSec = 4.0f;
inline constexpr int   kShellMaxBounces = 5;
inline constexpr float kShellTtlSec = 8.0f;

// ============================================================================
// Strictly ONLY Two Items (Per R5: Banana & Forward Shell)
// ============================================================================
enum class KartItem : uint8_t {
    None = 0,
    Banana = 1,
    ForwardShell = 2
};

enum class RacePhase : uint8_t {
    Countdown = 0, // 3..2..1..GO!
    Racing = 1,    // Active race
    Finished = 2   // Player finished all laps
};

struct KartInput {
    float steer = 0.0f;          // -1.0 (left) .. +1.0 (right)
    bool accelerate = false;     // Forward throttle
    bool brakeOrReverse = false; // Decelerates when speed > 0; reverses ("dar re") when speed <= 0
    bool useItem = false;        // Fires ForwardShell or drops Banana
};

struct KartRaceConfig {
    int totalLaps = 3;
    int numRacers = 4;               // 1 Player + (numRacers - 1) AI Avatars (clamped 2..6)
    float countdownSeconds = 3.0f;   // 3..2..1 countdown (0.0f skips directly to Racing)
    std::string playerName = "Player";
    AvatarConfig playerAvatar{};
    uint32_t seed = 0x50534258u;
};

struct KartState {
    int index = 0;
    bool isPlayer = false;
    std::string name;
    AvatarConfig avatar{};
    ui::Color kartColor = ui::rgba(239, 68, 68);

    // 2D World kinematics (+X right, +Y down; increasing theta = clockwise)
    float x = 0.0f;
    float y = 0.0f;
    float heading = 0.0f;         // radians: 0 = +X, +PI/2 = +Y
    float speed = 0.0f;           // signed longitudinal speed (+forward, -reverse)
    float steerVisual = 0.0f;     // smoothed [-1..1] for SNES kart lean sprite
    bool offRoad = false;

    // Spinout & Hit invulnerability
    float spinTimer = 0.0f;       // > 0 while spinning out
    float invulnTimer = 0.0f;     // post-hit grace against chain hits
    float spinVisualAngle = 0.0f; // 0..4*PI visual spin rotation during spinout

    // Item slot (strictly None, Banana, or ForwardShell)
    KartItem heldItem = KartItem::None;

    // Lap & Anti-Cheat Checkpoint State
    int completedLaps = 0;        // 0 .. totalLaps
    int checkpointStage = 0;      // Sequential: 0->Q0(1)->Q1(2)->Q2(3)->Q3(4)->lap++
    float prevAngle = 0.0f;       // normalized [0, 2*PI)
    float unwrappedAngle = 0.0f;  // continuous progress in radians (0 = start line)
    int place = 1;                // 1..numRacers
    bool finished = false;
    int finishOrder = 0;          // 1..numRacers once finished
    float finishTimeSec = 0.0f;

    // AI internal state
    float aiLaneOffset = 0.0f;
    float aiSkillSpeedFactor = 0.94f;
    float aiItemHoldTimer = 0.0f;
};

struct TrackItemBox {
    int id = 0;
    float x = 0.0f;
    float y = 0.0f;
    float angle = 0.0f;
    bool active = true;
    float respawnTimer = 0.0f;
    float spinPhase = 0.0f;
};

struct HazardBanana {
    int id = 0;
    int ownerIndex = -1;
    float x = 0.0f;
    float y = 0.0f;
    float armGraceTimer = 0.25f;
};

struct ProjectileShell {
    int id = 0;
    int ownerIndex = -1;
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float ttl = kShellTtlSec;
    int bouncesLeft = kShellMaxBounces;
    float ownerGraceTimer = 0.15f;
};

class KartEngine {
public:
    explicit KartEngine(uint32_t seed = 0x50534258u);

    void reseed(uint32_t seed);
    void startNewRace(const KartRaceConfig& config = KartRaceConfig{});
    void startNewRace(const AvatarConfig& playerAvatar,
                      const std::string& playerName = "Player",
                      uint32_t seed = 0x50534258u,
                      int totalLaps = 3,
                      int numRacers = 4);

    // Fixed-timestep simulation step (subdivides steps > 1/60s)
    void step(float dtSeconds, const KartInput& playerInput);

    // Race status & queries
    RacePhase phase() const { return phase_; }
    bool isCountdown() const { return phase_ == RacePhase::Countdown; }
    bool isRacing() const { return phase_ == RacePhase::Racing; }
    bool isFinished() const { return phase_ == RacePhase::Finished; }

    float countdownRemaining() const { return countdownTimer_; }
    int countdownNumber() const; // 3, 2, 1 during Countdown; 0 once Racing ("GO!")
    float raceElapsedSec() const { return raceElapsedSec_; }
    int totalLaps() const { return totalLaps_; }
    int numRacers() const { return static_cast<int>(karts_.size()); }

    static constexpr float trackCenterRadius() { return kTrackCenterRadius; }
    static constexpr float trackHalfWidth() { return kTrackHalfWidth; }
    static constexpr float trackInnerBarrierRadius() { return kInnerBarrierRadius; }
    static constexpr float trackOuterBarrierRadius() { return kOuterBarrierRadius; }

    const std::vector<KartState>& karts() const { return karts_; }
    const KartState& playerKart() const { return karts_.at(0); }
    const KartState& kart(int index) const { return karts_.at(static_cast<size_t>(index)); }

    const std::vector<TrackItemBox>& itemBoxes() const { return itemBoxes_; }
    const std::vector<HazardBanana>& bananas() const { return bananas_; }
    const std::vector<ProjectileShell>& shells() const { return shells_; }

    const std::string& statusBanner() const { return statusBanner_; }

    // Gold win reward query (returns kMinigameWinGold = 5 once when Player finishes 1st)
    bool hasPendingWinGold() const { return pendingWinGold_ > 0 && !winGoldAwarded_; }
    int consumePendingWinGold();

    // Pure geometry helpers (shared with KartUi minimap / Mode-7 track sampler)
    static float normalizeAngle0To2Pi(float a);
    static float wrapAnglePi(float a);
    static int quadrantForAngle(float angle0To2Pi); // 0..3
    static bool isOnRoad(float x, float y);
    static AvatarConfig makeRandomOpponentAvatar(int botIndex, uint32_t seed);

    // Deterministic test helper
    bool grantItemForTest(int kartIndex, KartItem item);

private:
    void spawnGrid(const KartRaceConfig& config);
    void spawnItemBoxes();
    void stepSubstep(float dt, const KartInput& playerInput, bool allowPlayerUseItem);
    void stepKartPhysics(int index, float dt, const KartInput& input);
    KartInput computeBotInput(int index, float dt);
    void useKartItem(int index);
    void updateItemBoxes(float dt);
    void updateBananas(float dt);
    void updateShells(float dt);
    void resolveKartToKartCollisions();
    void updateLapAndProgress(KartState& k);
    void updateStandings();
    void triggerSpinout(KartState& k);
    uint32_t nextRng();

    uint32_t rngState_ = 0x50534258u;
    RacePhase phase_ = RacePhase::Countdown;
    int totalLaps_ = 3;
    float countdownTimer_ = 3.0f;
    float raceElapsedSec_ = 0.0f;
    int finishedCount_ = 0;
    int nextEntityId_ = 1;
    bool prevPlayerUseItem_ = false;

    std::vector<KartState> karts_;
    std::vector<TrackItemBox> itemBoxes_;
    std::vector<HazardBanana> bananas_;
    std::vector<ProjectileShell> shells_;

    std::string statusBanner_;
    int pendingWinGold_ = 0;
    bool winGoldAwarded_ = false;
};

} // namespace xc::loft::kart
