// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "loft/loft_types.h"
#include "loft/minigames/kart/kart_tracks.h"

namespace xc::loft::kart {

// ============================================================================
// Track & Physics Constants (SNES Mode-7 Multi-Track Engine)
// ============================================================================
inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 2.0f * kPi;
inline constexpr int   kMaxRacers = 8;
inline constexpr int   kDefaultRacers = 8;

// Legacy ring reference constants (approximate radius/width of Circuito PSBox)
inline constexpr float kTrackCenterRadius = 420.0f;
inline constexpr float kTrackHalfWidth = 72.0f;
inline constexpr float kInnerRoadRadius = kTrackCenterRadius - kTrackHalfWidth;
inline constexpr float kOuterRoadRadius = kTrackCenterRadius + kTrackHalfWidth;
inline constexpr float kInnerBarrierRadius = 300.0f;
inline constexpr float kOuterBarrierRadius = 548.0f;

inline constexpr float kKartRadius = 8.5f;        // Snug pixel-accurate tire footprint collider (~17u wide!)
inline constexpr float kMaxRoadSpeed = 265.0f;    // Default road speed at 100cc
inline constexpr float kMaxGrassSpeed = 118.0f;   // Heavy off-road drag so understeering wide punishes!
inline constexpr float kReverseMaxSpeed = -105.0f;
inline constexpr float kShellSpeed = 460.0f;

inline constexpr float kBananaHitRadius = 5.5f;   // Snug collider flush with banana peel
inline constexpr float kShellRadius = 5.5f;       // Snug collider flush with green shell
inline constexpr float kItemBoxRadius = 10.5f;    // Fair item box pickup radius
inline constexpr float kItemBoxRespawnSec = 8.0f; // Lower power-up respawn cadence
inline constexpr int   kShellMaxBounces = 5;
inline constexpr float kShellTtlSec = 8.0f;

inline constexpr std::array<int, 8> kCupPointsByPlace = {{15, 12, 10, 8, 6, 4, 2, 1}};

enum class KartDifficulty : uint8_t {
    Cc50 = 0,  // Standard
    Cc100 = 1, // Expert (default)
    Cc150 = 2  // Professional
};

int cupPodiumGold(KartDifficulty difficulty, int rank);

inline const char* difficultyLabel(KartDifficulty d) {
    switch (d) {
        case KartDifficulty::Cc50:  return "50cc";
        case KartDifficulty::Cc100: return "100cc";
        case KartDifficulty::Cc150: return "150cc";
    }
    return "100cc";
}

inline const char* difficultyDesc(KartDifficulty d) {
    switch (d) {
        case KartDifficulty::Cc50:  return "Normal • Use freio e drift";
        case KartDifficulty::Cc100: return "Expert • Rivais velozes";
        case KartDifficulty::Cc150: return "Profissional • Pressão máxima";
    }
    return "Expert • Rivais velozes";
}

// ============================================================================
// 4 Classic Power-Ups: Banana, Forward Shell, Nitro Boost & Protective Shield
// ============================================================================
enum class KartItem : uint8_t {
    None = 0,
    Banana = 1,       // Drops hazard right behind kart
    ForwardShell = 2, // Fires bouncing green shell ahead
    NitroBoost = 3,   // High-power Nitro Turbo burst (+38% speed, overrides off-road!)
    Shield = 4        // Energy bubble that absorbs the NEXT hit (Banana, Shell, or Obstacle!)
};

enum class RacePhase : uint8_t {
    Intro = 0,     // Scenic Track Presentation Flyover -> smooth camera lock-in behind player!
    Countdown = 1, // 3..2..1..GO! (Rocket Start window on 1 -> GO!)
    Racing = 2,    // Active race
    Finished = 3   // Player finished all laps
};

struct KartInput {
    float steer = 0.0f;          // -1.0 (left) .. +1.0 (right)
    bool accelerate = false;     // Forward throttle
    bool brakeOrReverse = false; // Decelerates when speed > 0; reverses ("dar re") when speed <= 0
    bool useItem = false;        // Fires item (Banana / Shell / NitroBoost / Shield)
    bool drift = false;          // SNES Hop (tap) + Power-Slide Drift (hold + steer)
};

struct KartRaceConfig {
    TrackId trackId = TrackId::CircuitoPsbox;
    KartDifficulty difficulty = KartDifficulty::Cc100;
    int totalLaps = 3;
    int numRacers = kDefaultRacers; // 1 Player + 7 AI Avatars (clamped 2..8)
    float introSeconds = 0.0f;      // >0 plays Track Presentation Flyover before Countdown (3.6s in gameplay!)
    float countdownSeconds = 3.0f;
    std::string playerName = "Player";
    AvatarConfig playerAvatar{};
    KartStyle playerKartStyle{};
    uint32_t seed = 0x50534258u;
    bool isCupRace = false;
    int cupRaceIndex = 0; // 0..3 within 4-race Campeonato
    bool allCpu = false; // Spectator race: all slots use the regular racing AI.
};

struct KartState {
    int index = 0;
    bool isPlayer = false;
    std::string name;
    AvatarConfig avatar{};
    ui::Color kartColor = ui::rgba(230, 32, 32);           // Channel 1 (Main bodywork)
    ui::Color kartSecondaryColor = ui::rgba(28, 168, 255); // Channel 2 (Stripe & bumper trim)
    bool matchDriverSuit = true;

    // 2D World kinematics (+X right, +Y down; clockwise around closed spline track)
    float x = 0.0f;
    float y = 0.0f;
    float heading = 0.0f;         // radians: 0 = +X, +PI/2 = +Y
    float speed = 0.0f;           // signed longitudinal speed (+forward, -reverse)
    float steerRamp = 0.0f;       // Smooth analog-to-digital steering accumulator [-1..+1]
    float steerVisual = 0.0f;     // Smoothed [-1..+1] normalized steering feel
    float visualYawDeg = 0.0f;    // Progressive visual turn angle [-46..+46 deg]: normal <= 24 deg, drift -> 45 deg!
    bool offRoad = false;
    bool wrongWay = false;

    // Animation states: Acelerando, Virando, Pulando, Derrapando & 3-Tier Mini-Turbo
    bool accelerating = false;
    float engineVibPhase = 0.0f;
    bool drifting = false;
    int driftDir = 0;             // -1 left drift, +1 right drift, 0 none
    float driftChargeSec = 0.0f;  // >=0.55s Blue, >=1.25s Orange, >=2.05s Purple
    float driftYawVisual = 0.0f;  // smoothed [-1..+1] tail-out drift slip
    float hopOffset = 0.0f;       // vertical hop arc height (SNES jump)
    float hopVel = 0.0f;
    bool onJumpRamp = false;
    bool rampAirborne = false;
    bool inWater = false;
    uint32_t impactSounds = 0;
    uint32_t jumpSounds = 0;
    float gapRecoverySec = 0.0f;
    float gapRecoveryEntryT = 0.0f;
    static constexpr float kGapFadeSec = 0.36f;
    float boostTimer = 0.0f;      // >0 during Mini-Turbo / Boost Pad / Rocket Start / Nitro
    float boostSpeedBonus = 0.20f;// active boost multiplier bonus (+0.18..+0.38)
    float nitroTimer = 0.0f;      // >0 during NitroBoost power-up (also ignores off-road drag!)
    float boostPadCooldown = 0.0f;
    bool prevDriftHeld = false;
    float countdownRevSec = 0.0f; // tracks Rocket Start timing during countdown

    // Protective Shield, Spinout & Hit invulnerability
    bool shieldActive = false;    // Blocks the NEXT damage hit (Banana, Shell, or Obstacle!)
    float shieldBreakFlash = 0.0f;// Brief flash feedback when shield absorbs a hit
    float spinTimer = 0.0f;
    float invulnTimer = 0.0f;
    float spinVisualAngle = 0.0f;

    // Item slot (None, Banana, ForwardShell, NitroBoost, or Shield)
    KartItem heldItem = KartItem::None;

    // Spline Lap & Anti-Cheat Checkpoint State
    int completedLaps = 0;
    int checkpointStage = 0;      // Sequential quarters: 0->Q0(1)->Q1(2)->Q2(3)->Q3(4)->lap++
    float prevNormT = 0.0f;       // [0..1)
    float progressLaps = 0.0f;    // Continuous total progress in laps (starts slightly < 0 behind line)
    int place = 1;                // 1..numRacers
    bool finished = false;
    int finishOrder = 0;
    float finishTimeSec = 0.0f;

    // Championship Grand Prix scoring (prevCupPoints/prevCupRank power the animated between-race tally!)
    int lastRacePoints = 0;
    int prevCupPoints = 0;
    int prevCupRank = 1;
    int cupPoints = 0;
    int cupRank = 1;

    // AI internal state
    float aiLaneOffset = 0.0f;
    float aiSkillSpeedFactor = 0.94f;
    float aiItemHoldTimer = 0.0f;
};

struct TrackItemBox {
    int id = 0;
    float x = 0.0f;
    float y = 0.0f;
    float normT = 0.0f;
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
    KartRules rules_;
public:
    explicit KartEngine(uint32_t seed = 0x50534258u, KartRules rules = KartRules::Balanced50cc);
    KartRules rules() const { return rules_; }

    void reseed(uint32_t seed);
    void startNewRace(const KartRaceConfig& config = KartRaceConfig{});
    void startNewRace(const AvatarConfig& playerAvatar,
                      const std::string& playerName = "Player",
                      uint32_t seed = 0x50534258u,
                      int totalLaps = 3,
                      int numRacers = kDefaultRacers);

    // 4-race Grand Prix Championship (Circuito PSBox -> Praia das Palmeiras -> Canion das Curvas -> Autodromo Neon)
    void startChampionship(const AvatarConfig& playerAvatar,
                           const std::string& playerName,
                           const KartStyle& playerKartStyle,
                           uint32_t seed = 0x50534258u,
                           int totalLapsPerRace = 3,
                           KartDifficulty difficulty = KartDifficulty::Cc100,
                           float introSeconds = 0.0f);
    bool advanceToNextCupRace(); // Returns true if next race started; false if all 4 races complete
    bool isCupMode() const { return isCupMode_; }
    uint32_t cupSeed() const { return cupSeed_; }
    int cupRaceIndex() const { return cupRaceIndex_; } // 0..3
    bool isCupComplete() const { return isCupMode_ && phase_ == RacePhase::Finished && cupRaceIndex_ >= kCupTrackCount - 1; }
    KartDifficulty difficulty() const { return difficulty_; }
    float classMaxRoadSpeed() const;

    // Fixed-timestep simulation step (subdivides steps > 1/60s)
    void step(float dtSeconds, const KartInput& playerInput);
    void skipIntro();

    // Track & race queries
    const BakedTrackMap& track() const { return track_; }
    TrackId trackId() const { return track_.id; }
    RacePhase phase() const { return phase_; }
    bool isIntro() const { return phase_ == RacePhase::Intro; }
    bool isCountdown() const { return phase_ == RacePhase::Countdown; }
    bool isRacing() const { return phase_ == RacePhase::Racing; }
    bool isFinished() const { return phase_ == RacePhase::Finished; }

    float introRemaining() const { return introTimer_; }
    float introProgress() const; // 0.0 -> 1.0 across Track Presentation Flyover
    float countdownRemaining() const { return countdownTimer_; }
    int countdownNumber() const;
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

    void setPlayerKartStyle(const KartStyle& style);

    // The final podium keeps showing its prize after the wallet claims it.
    int championshipGold() const;
    bool hasPendingWinGold() const { return pendingWinGold_ > 0 && !winGoldAwarded_; }
    int consumePendingWinGold();

    // Pure geometry helpers
    static float normalizeAngle0To2Pi(float a);
    static float wrapAnglePi(float a);
    static int quadrantForAngle(float angle0To2Pi);

    // Deterministic test helper
    bool grantItemForTest(int racerIndex, KartItem item);

private:
    void beginRace(const KartRaceConfig& config);
    uint32_t nextRand();
    AvatarConfig makeRandomOpponentAvatar(int botIdx, uint32_t raceSeed);
    void spawnGrid(const KartRaceConfig& config, bool preserveCupRoster);
    void spawnItemBoxes();
    void stepSubstep(float dt, const KartInput& playerInput, bool allowPlayerUseItem);
    void stepKartPhysics(int index, float dt, const KartInput& input);
    KartInput computeBotInput(int index, float dt);
    void useKartItem(int index);
    void resolveKartToKartCollisions();
    void resolveObstacleCollisions();
    bool recoverFromGap(KartState& kart, float dt);
    void updateLapAndProgress(KartState& k);
    void updateItemBoxes(float dt);
    void updateBananas(float dt);
    void updateShells(float dt);
    void updateStandings();
    void finalizeRaceCupPoints();

    uint32_t rngState_ = 0x50534258u;
    BakedTrackMap track_{};
    RacePhase phase_ = RacePhase::Countdown;
    float introDuration_ = 0.0f;
    float introTimer_ = 0.0f;
    float countdownTimer_ = 3.0f;
    float raceElapsedSec_ = 0.0f;
    int totalLaps_ = 3;
    int finishedCount_ = 0;
    int nextEntityId_ = 1;
    bool prevPlayerUseItem_ = false;
    int pendingWinGold_ = 0;
    bool winGoldAwarded_ = false;
    bool cupPointsFinalized_ = false;
    std::string statusBanner_;

    // 4-Race Grand Prix Cup state
    KartDifficulty difficulty_ = KartDifficulty::Cc100;
    bool isCupMode_ = false;
    int cupRaceIndex_ = 0;
    int completedCupRaces_ = 0;
    int cupLapsPerRace_ = 3;
    uint32_t cupSeed_ = 0x50534258u;
    KartRaceConfig lastRaceConfig_{};

    std::vector<KartState> karts_;
    std::vector<TrackItemBox> itemBoxes_;
    std::vector<HazardBanana> bananas_;
    std::vector<ProjectileShell> shells_;
};

} // namespace xc::loft::kart
