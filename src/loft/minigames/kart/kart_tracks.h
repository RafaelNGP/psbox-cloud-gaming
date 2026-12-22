// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "ui/canvas.h"

namespace xc::loft::kart {

inline constexpr int kCupTrackCount = 4;
inline constexpr int kTrackTexSize = 768;
inline constexpr float kTrackWorldHalf = 1280.0f; // World bounds [-1280 .. +1280] on X and Y

enum class TrackId : uint8_t {
    CircuitoPsbox = 0,
    PraiaDoSol = 1,
    ValeDoPorDoSol = 2,
    CircuitoNeon = 3
};

enum class KartRules : uint8_t { Original, Coastal, Desert, EqualPace, NeonTunnel, TwinTunnels, NeonItems, Balanced50cc };

struct TrackRamp {
    float startT;
    float lipT;
    float lateral;
    float halfWidth;
    float height;
};

struct TrackTunnel {
    float entryT;
    float exitT;
    float landingT;
};

enum class SurfaceType : uint8_t {
    OutOfBounds = 0, // Beyond barrier wall
    OffRoad = 1,     // Grass / Sand / Canyon / Dark Grid (slows kart)
    Curb = 2,        // Red-white / Cyan-white / Amber-white / Neon curb
    Asphalt = 3,     // Main racing tarmac
    BoostPad = 4,    // Turbo zipper chevrons on road!
    FinishLine = 5,  // Checkered start/finish band
    ShallowWater,
    JumpRamp,
    TunnelBoost,
    Gap
};

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct SpineSample {
    float x = 0.0f;
    float y = 0.0f;
    float tx = 0.0f; // Unit forward tangent
    float ty = 1.0f;
    float nx = 1.0f; // Unit outward right normal (-ty, tx)
    float ny = 0.0f;
    float arcLen = 0.0f;
    float normT = 0.0f; // [0..1) along lap
};

struct TrackTheme {
    ui::Color skyTop = ui::rgba(36, 108, 214);
    ui::Color skyBot = ui::rgba(176, 226, 252);
    ui::Color farHill = ui::rgba(74, 126, 156);
    ui::Color nearHill = ui::rgba(46, 136, 70);
    ui::Color horizonLine = ui::rgba(198, 238, 254);
    ui::Color asphaltGrooveA = ui::rgba(60, 66, 78);
    ui::Color asphaltGrooveB = ui::rgba(55, 61, 73);
    ui::Color asphaltOuterA = ui::rgba(72, 78, 92);
    ui::Color asphaltOuterB = ui::rgba(67, 73, 86);
    ui::Color curbA = ui::rgba(222, 46, 46);
    ui::Color curbB = ui::rgba(244, 246, 250);
    ui::Color offRoadA = ui::rgba(44, 158, 66);
    ui::Color offRoadB = ui::rgba(54, 174, 76);
    ui::Color farTerrainA = ui::rgba(36, 130, 54);
    ui::Color farTerrainB = ui::rgba(43, 144, 62);
    ui::Color barrierA = ui::rgba(245, 196, 24);
    ui::Color barrierB = ui::rgba(32, 38, 52);
    ui::Color accentColor = ui::rgba(56, 189, 248);
    bool isNight = false;
    bool hasWaterOuter = false;
};

struct TrackBoostPad {
    float normT = 0.0f;       // Center progress along lap [0..1)
    float lateralOffset = 0.0f; // Offset from centerline (-roadHalfWidth..+roadHalfWidth)
    float halfLength = 22.0f;
    float halfWidth = 17.0f;
};

struct TrackItemRow {
    float normT = 0.0f; // Lap progress [0..1) where a 4-box horizontal row spans the road
    int count = 4;      // Number of evenly spaced boxes across road width
};

enum class ObstacleKind : uint8_t {
    TrafficCone = 0,  // Striped orange/white racing pylon
    BarrierCrate = 1, // Beach striped hazard block / wooden barrier
    CanyonRock = 2,   // Desert canyon boulder pillar
    NeonPylon = 3,    // Cyber glowing magenta/cyan lane bollard
    Cactus,
    Palm
};

struct TrackObstacle {
    int id = 0;
    ObstacleKind kind = ObstacleKind::TrafficCone;
    float x = 0.0f;
    float y = 0.0f;
    float normT = 0.0f;
    float lateralOffset = 0.0f;
    float radius = 15.0f;
};

struct TrackQuery {
    SurfaceType surface = SurfaceType::OutOfBounds;
    int spineIndex = 0;
    float normT = 0.0f;       // [0..1) lap progress
    float signedLat = 0.0f;   // Signed lateral distance from centerline along normal
    float absLat = 0.0f;
    float centerX = 0.0f;
    float centerY = 0.0f;
    float tx = 0.0f;          // Forward unit tangent
    float ty = 1.0f;
    float nx = 1.0f;          // Right unit normal
    float ny = 0.0f;
};

struct BakedTrackMap {
    TrackId id = TrackId::CircuitoPsbox;
    std::string name;
    std::string subtitle;
    TrackTheme theme{};
    float roadHalfWidth = 70.0f;
    float barrierMargin = 54.0f; // Total wall distance from centerline = roadHalfWidth + barrierMargin
    float totalLength = 2600.0f;

    std::vector<SpineSample> spine;
    std::vector<TrackBoostPad> boostPads;
    std::vector<TrackItemRow> itemRows;
    std::vector<TrackObstacle> obstacles;

    std::vector<TrackRamp> ramps;
    std::vector<TrackTunnel> tunnels;
    int textureSize = kTrackTexSize;
    float worldHalf = kTrackWorldHalf;

    // Pre-baked Mode-7 textures covering [-worldHalf .. +worldHalf]^2
    std::vector<uint32_t> colorTex;
    std::vector<uint8_t> surfaceTex;
    std::vector<int16_t> nearestSpineTex;

    // Fast O(1) world-coordinate queries
    inline uint32_t sampleColor(float wx, float wy) const {
        const float u = (wx + worldHalf) * (static_cast<float>(textureSize) / (2.0f * worldHalf));
        const float v = (wy + worldHalf) * (static_cast<float>(textureSize) / (2.0f * worldHalf));
        const int ix = static_cast<int>(u);
        const int iy = static_cast<int>(v);
        if (ix >= 0 && ix < textureSize && iy >= 0 && iy < textureSize) {
            return colorTex[static_cast<size_t>(iy) * static_cast<size_t>(textureSize) + static_cast<size_t>(ix)];
        }
        const int gx = static_cast<int>(wx * 0.045f);
        const int gy = static_cast<int>(wy * 0.045f);
        return ((gx ^ gy) & 1) ? theme.farTerrainA : theme.farTerrainB;
    }

    SurfaceType sampleSurface(float wx, float wy) const;
    TrackQuery queryPoint(float wx, float wy) const;
    SpineSample sampleAtNormT(float normT) const;
    void worldPosAt(float normT, float lateralOffset, float& outX, float& outY, float& outHeading) const;
};

const char* trackName(TrackId id);
const char* trackSubtitle(TrackId id);
TrackTheme trackTheme(TrackId id);
BakedTrackMap bakeTrack(TrackId id, KartRules rules = KartRules::Balanced50cc);

} // namespace xc::loft::kart
