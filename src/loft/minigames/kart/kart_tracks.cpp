// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/kart/kart_tracks.h"
#include "loft/minigames/kart/kart_math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace xc::loft::kart {
namespace {

constexpr int kSpineSamples = 384;
constexpr int kGridCells = 48;

Vec2 catmullRom(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, float t) {
    const float t2 = t * t;
    const float t3 = t2 * t;
    return {
        0.5f * ((2.0f * p1.x) + (-p0.x + p2.x) * t +
                (2.0f * p0.x - 5.0f * p1.x + 4.0f * p2.x - p3.x) * t2 +
                (-p0.x + 3.0f * p1.x - 3.0f * p2.x + p3.x) * t3),
        0.5f * ((2.0f * p1.y) + (-p0.y + p2.y) * t +
                (2.0f * p0.y - 5.0f * p1.y + 4.0f * p2.y - p3.y) * t2 +
                (-p0.y + 3.0f * p1.y - 3.0f * p2.y + p3.y) * t3)
    };
}

std::vector<SpineSample> buildClosedSpline(const std::vector<Vec2>& ctrl, int sampleCount) {
    const int n = static_cast<int>(ctrl.size());
    std::vector<Vec2> dense;
    const int subPerSeg = 24;
    dense.reserve(static_cast<size_t>(n * subPerSeg));
    for (int i = 0; i < n; ++i) {
        const Vec2 p0 = ctrl[static_cast<size_t>((i + n - 1) % n)];
        const Vec2 p1 = ctrl[static_cast<size_t>(i)];
        const Vec2 p2 = ctrl[static_cast<size_t>((i + 1) % n)];
        const Vec2 p3 = ctrl[static_cast<size_t>((i + 2) % n)];
        for (int s = 0; s < subPerSeg; ++s) {
            dense.push_back(catmullRom(p0, p1, p2, p3, static_cast<float>(s) / static_cast<float>(subPerSeg)));
        }
    }

    // Arc-length table for uniform resampling
    const int dn = static_cast<int>(dense.size());
    std::vector<float> cum(static_cast<size_t>(dn + 1), 0.0f);
    for (int i = 0; i < dn; ++i) {
        const Vec2 a = dense[static_cast<size_t>(i)];
        const Vec2 b = dense[static_cast<size_t>((i + 1) % dn)];
        cum[static_cast<size_t>(i + 1)] = cum[static_cast<size_t>(i)] + std::hypot(b.x - a.x, b.y - a.y);
    }
    const float totalLen = std::max(1.0f, cum[static_cast<size_t>(dn)]);

    std::vector<SpineSample> out(static_cast<size_t>(sampleCount));
    int cursor = 0;
    for (int i = 0; i < sampleCount; ++i) {
        const float target = (static_cast<float>(i) / static_cast<float>(sampleCount)) * totalLen;
        while (cursor + 1 < dn && cum[static_cast<size_t>(cursor + 1)] < target) {
            ++cursor;
        }
        const float s0 = cum[static_cast<size_t>(cursor)];
        const float s1 = cum[static_cast<size_t>(cursor + 1)];
        const float f = (s1 > s0 + 1e-5f) ? std::clamp((target - s0) / (s1 - s0), 0.0f, 1.0f) : 0.0f;
        const Vec2 a = dense[static_cast<size_t>(cursor)];
        const Vec2 b = dense[static_cast<size_t>((cursor + 1) % dn)];
        out[static_cast<size_t>(i)].x = a.x + (b.x - a.x) * f;
        out[static_cast<size_t>(i)].y = a.y + (b.y - a.y) * f;
        out[static_cast<size_t>(i)].arcLen = target;
        out[static_cast<size_t>(i)].normT = static_cast<float>(i) / static_cast<float>(sampleCount);
    }

    for (int i = 0; i < sampleCount; ++i) {
        const SpineSample& prev = out[static_cast<size_t>((i + sampleCount - 1) % sampleCount)];
        const SpineSample& next = out[static_cast<size_t>((i + 1) % sampleCount)];
        const float dx = next.x - prev.x;
        const float dy = next.y - prev.y;
        const float len = std::max(1e-4f, std::hypot(dx, dy));
        out[static_cast<size_t>(i)].tx = dx / len;
        out[static_cast<size_t>(i)].ty = dy / len;
        // Right normal in +X right, +Y down screen/world coords: (-ty, tx)
        out[static_cast<size_t>(i)].nx = -out[static_cast<size_t>(i)].ty;
        out[static_cast<size_t>(i)].ny = out[static_cast<size_t>(i)].tx;
    }
    return out;
}

ui::Color neonTerrainColor(const TrackTheme& theme, int ix, int iy) {
    if ((ix & 7) == 0 || (iy & 7) == 0) return ui::rgba(36, 48, 92);
    return ((ix >> 3 ^ iy >> 3) & 1) ? theme.farTerrainA : theme.farTerrainB;
}

float wrapNormDelta(float a, float b) {
    float d = a - b;
    while (d > 0.5f) d -= 1.0f;
    while (d < -0.5f) d += 1.0f;
    return d;
}

} // namespace

const char* trackName(TrackId id) {
    switch (id) {
        case TrackId::CircuitoPsbox:  return "Circuito PSBox";
        case TrackId::PraiaDoSol:     return "Praia das Palmeiras";
        case TrackId::ValeDoPorDoSol: return "Canion das Curvas";
        case TrackId::CircuitoNeon:   return "Autodromo Neon";
    }
    return "Circuito PSBox";
}

const char* trackSubtitle(TrackId id) {
    switch (id) {
        case TrackId::CircuitoPsbox:  return "Copa 1/4 • Estadio Classico";
        case TrackId::PraiaDoSol:     return "Copa 2/4 • Palmeiras, Mar e Rampa";
        case TrackId::ValeDoPorDoSol: return "Copa 3/4 • Curvas Fechadas & Drift";
        case TrackId::CircuitoNeon:   return "Copa 4/4 • Circuito Longo (Alta Vel.)";
    }
    return "Copa PSBox Kart";
}

TrackTheme trackTheme(TrackId id) {
    TrackTheme t{};
    switch (id) {
        case TrackId::CircuitoPsbox:
            // Classic bright SNES Mario Circuit palette
            return t;

        case TrackId::PraiaDoSol:
            t.skyTop = ui::rgba(22, 138, 224);
            t.skyBot = ui::rgba(190, 240, 255);
            t.farHill = ui::rgba(62, 168, 186);
            t.nearHill = ui::rgba(52, 152, 92);
            t.horizonLine = ui::rgba(218, 248, 255);
            t.asphaltGrooveA = ui::rgba(82, 86, 94);
            t.asphaltGrooveB = ui::rgba(76, 80, 88);
            t.asphaltOuterA = ui::rgba(98, 100, 106);
            t.asphaltOuterB = ui::rgba(92, 94, 100);
            t.curbA = ui::rgba(14, 165, 233);
            t.curbB = ui::rgba(254, 249, 195);
            t.offRoadA = ui::rgba(224, 192, 118); // Golden beach sand
            t.offRoadB = ui::rgba(234, 204, 132);
            t.farTerrainA = ui::rgba(20, 148, 184); // Turquoise tropical lagoon
            t.farTerrainB = ui::rgba(28, 166, 202);
            t.barrierA = ui::rgba(251, 146, 60);
            t.barrierB = ui::rgba(248, 250, 252);
            t.accentColor = ui::rgba(250, 204, 21);
            t.hasWaterOuter = true;
            return t;

        case TrackId::ValeDoPorDoSol:
            t.skyTop = ui::rgba(74, 34, 104);
            t.skyBot = ui::rgba(248, 154, 78);
            t.farHill = ui::rgba(132, 64, 78);
            t.nearHill = ui::rgba(166, 78, 52);
            t.horizonLine = ui::rgba(254, 208, 128);
            t.asphaltGrooveA = ui::rgba(66, 58, 62);
            t.asphaltGrooveB = ui::rgba(60, 52, 56);
            t.asphaltOuterA = ui::rgba(82, 70, 72);
            t.asphaltOuterB = ui::rgba(76, 65, 67);
            t.curbA = ui::rgba(245, 158, 11);
            t.curbB = ui::rgba(254, 243, 199);
            t.offRoadA = ui::rgba(182, 96, 54); // Canyon terracotta dirt
            t.offRoadB = ui::rgba(196, 108, 62);
            t.farTerrainA = ui::rgba(146, 70, 44);
            t.farTerrainB = ui::rgba(158, 78, 50);
            t.barrierA = ui::rgba(251, 191, 36);
            t.barrierB = ui::rgba(56, 32, 30);
            t.accentColor = ui::rgba(249, 115, 22);
            return t;

        case TrackId::CircuitoNeon:
            t.skyTop = ui::rgba(8, 12, 32);
            t.skyBot = ui::rgba(36, 22, 74);
            t.farHill = ui::rgba(28, 32, 68);
            t.nearHill = ui::rgba(18, 22, 46);
            t.horizonLine = ui::rgba(236, 72, 153);
            t.asphaltGrooveA = ui::rgba(48, 56, 82);
            t.asphaltGrooveB = ui::rgba(42, 49, 72);
            t.asphaltOuterA = ui::rgba(60, 70, 100);
            t.asphaltOuterB = ui::rgba(54, 64, 92);
            t.curbA = ui::rgba(236, 72, 153); // Glowing Neon Magenta
            t.curbB = ui::rgba(34, 211, 238); // Glowing Neon Cyan
            t.offRoadA = ui::rgba(14, 18, 36);
            t.offRoadB = ui::rgba(18, 24, 46);
            t.farTerrainA = ui::rgba(10, 14, 28);
            t.farTerrainB = ui::rgba(14, 18, 36);
            t.barrierA = ui::rgba(124, 58, 237); // Deep Neon Violet outer rail (distinct from road curb)
            t.barrierB = ui::rgba(30, 41, 59);
            t.accentColor = ui::rgba(236, 72, 153);
            t.isNight = true;
            return t;
    }
    return t;
}

BakedTrackMap bakeTrack(TrackId id, KartRules rules) {
    const bool legacyLayout = rules == KartRules::Original;
    const bool current = rules >= KartRules::Desert;
    BakedTrackMap m;
    m.id = id;
    m.name = trackName(id);
    m.subtitle = trackSubtitle(id);
    m.theme = trackTheme(id);

    struct ObsSpec {
        float normT;
        float lat;
        ObstacleKind kind;
        float radius;
    };
    std::vector<ObsSpec> obsSpecs;

    std::vector<Vec2> ctrl;
    switch (id) {
        case TrackId::CircuitoPsbox:
            // Classic balanced GP (~5274 units, ~23s/lap on 100cc): sweeping turns + 1 signature hairpin
            m.roadHalfWidth = 74.0f;
            m.barrierMargin = 54.0f;
            ctrl = {
                { 790.0f,    0.0f},
                { 790.0f,  390.0f},
                { 560.0f,  710.0f},
                { 120.0f,  730.0f},
                {-160.0f,  490.0f},
                {-350.0f,  370.0f},
                {-620.0f,  440.0f},
                {-820.0f,  220.0f},
                {-790.0f, -260.0f},
                {-510.0f, -680.0f},
                {  40.0f, -730.0f},
                { 530.0f, -680.0f},
                { 780.0f, -370.0f}
            };
            // Low power-up frequency: 1 strategic 4-box row per lap!
            m.itemRows = {{0.48f, 4}};
            m.boostPads = {
                {0.31f, -18.0f, 32.0f, 18.0f},
                {0.86f, +16.0f, 32.0f, 18.0f}
            };
            obsSpecs = {
                {0.26f, +46.0f, ObstacleKind::TrafficCone, 7.5f},
                {0.66f, -44.0f, ObstacleKind::TrafficCone, 7.5f}
            };
            break;

        case TrackId::PraiaDoSol:
            m.roadHalfWidth = 76.0f;
            m.barrierMargin = 54.0f;
            ctrl = {
                { 850.0f,    0.0f},
                { 850.0f,  440.0f},
                { 600.0f,  790.0f},
                { 110.0f,  830.0f},
                {-400.0f,  800.0f},
                {-800.0f,  530.0f},
                {-860.0f,  120.0f},
                {-710.0f, -160.0f},
                {-830.0f, -510.0f},
                {-530.0f, -820.0f},
                {  30.0f, -800.0f},
                { 550.0f, -790.0f},
                { 840.0f, -430.0f}
            };
            m.itemRows = {{0.53f, 4}};
            m.boostPads = {
                {0.24f, +26.0f, 32.0f, 18.0f},
                {0.73f, -24.0f, 32.0f, 18.0f}
            };
            if (legacyLayout) {
                m.boostPads[1].normT = 0.78f;
                obsSpecs = {
                    {0.08f, -26.0f, ObstacleKind::TrafficCone,   7.5f},
                    {0.11f, +26.0f, ObstacleKind::TrafficCone,   7.5f},
                    {0.14f, -24.0f, ObstacleKind::TrafficCone,   7.5f},
                    {0.21f,   0.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.29f, -36.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.33f, +36.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.40f,  -4.0f, ObstacleKind::TrafficCone,   7.5f},
                    {0.44f, +38.0f, ObstacleKind::TrafficCone,   7.5f},
                    {0.47f, -38.0f, ObstacleKind::TrafficCone,   7.5f},
                    {0.60f,   0.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.64f, +34.0f, ObstacleKind::TrafficCone,   7.5f},
                    {0.68f, -32.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.75f, +28.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.82f,   0.0f, ObstacleKind::TrafficCone,   7.5f},
                    {0.87f, -32.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.91f, +32.0f, ObstacleKind::TrafficCone,   7.5f}
                };
            } else {
                obsSpecs = {
                    {0.08f, -42.0f, ObstacleKind::TrafficCone, 7.5f},
                    {0.33f, +44.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.49f, +49.0f, ObstacleKind::TrafficCone, 7.5f},
                    {0.68f, -42.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.87f, -45.0f, ObstacleKind::BarrierCrate, 10.0f},
                    {0.91f, +42.0f, ObstacleKind::TrafficCone, 7.5f}
                };
            }
            break;

        case TrackId::ValeDoPorDoSol: {
            const auto canyonObstacle = legacyLayout ? ObstacleKind::CanyonRock : ObstacleKind::Cactus;
            // Big-Curves & Tight Hairpin Drift Canyon (~7179 units, ~31s/lap): forces real braking or power-slide drift!
            m.roadHalfWidth = 70.0f;
            m.barrierMargin = 54.0f;
            ctrl = {
                { 890.0f,    0.0f},
                { 890.0f,  460.0f},
                { 660.0f,  810.0f},
                { 330.0f,  790.0f},
                { 170.0f,  500.0f},
                { -40.0f,  370.0f},
                {-260.0f,  500.0f},
                {-430.0f,  820.0f},
                {-770.0f,  770.0f},
                {-910.0f,  400.0f},
                {-700.0f,   60.0f},
                {-900.0f, -330.0f},
                {-730.0f, -770.0f},
                {-350.0f, -810.0f},
                {-140.0f, -490.0f},
                { 140.0f, -400.0f},
                { 370.0f, -680.0f},
                { 710.0f, -750.0f},
                { 890.0f, -420.0f}
            };
            m.itemRows = {{0.51f, 4}};
            m.boostPads = {
                {0.21f, -14.0f, 32.0f, 17.0f},
                {0.88f, +14.0f, 32.0f, 17.0f}
            };
            obsSpecs = {
                {0.17f, +46.0f, canyonObstacle, 10.5f},
                {0.44f, -44.0f, canyonObstacle, 10.5f},
                {0.71f, +44.0f, canyonObstacle, 10.5f},
                {0.84f, -44.0f, canyonObstacle, 10.5f}
            };
            break;

        }

        case TrackId::CircuitoNeon:
            // Simpler, MUCH Longer High-Speed Cyber Endurance Circuit (~8232 units, ~36s/lap -> ~108s Grand Finale!)
            m.roadHalfWidth = 76.0f;
            m.barrierMargin = 54.0f;
            ctrl = {
                {1120.0f,     0.0f},
                {1120.0f,   620.0f},
                { 970.0f,  1020.0f},
                { 440.0f,  1110.0f},
                {-160.0f,  1100.0f},
                {-780.0f,  1090.0f},
                {-1110.0f,  810.0f},
                {-1120.0f,  240.0f},
                {-960.0f,  -160.0f},
                {-1120.0f, -620.0f},
                {-930.0f, -1060.0f},
                {-380.0f, -1120.0f},
                { 240.0f, -1100.0f},
                { 840.0f, -1080.0f},
                {1110.0f,  -640.0f}
            };
            // 2 widely spaced rows across the giant 8232-unit lap (~18s apart!)
            m.itemRows = {{0.29f, 4}, {0.74f, 4}};
            m.boostPads = {
                {0.12f, +18.0f, 36.0f, 19.0f},
                {0.39f, -18.0f, 36.0f, 19.0f},
                {0.63f,   0.0f, 36.0f, 19.0f},
                {0.91f,   0.0f, 38.0f, 19.0f}
            };
            obsSpecs = {
                {0.20f,   0.0f, ObstacleKind::NeonPylon, 6.5f},
                {0.51f,   0.0f, ObstacleKind::NeonPylon, 6.5f},
                {0.69f, -30.0f, ObstacleKind::NeonPylon, 6.5f},
                {0.83f, +30.0f, ObstacleKind::NeonPylon, 6.5f}
            };
            break;
    }

    const bool extendedNeon = id == TrackId::CircuitoNeon && rules >= KartRules::NeonTunnel;
    if (extendedNeon) {
        for (auto& point : ctrl) {
            point.x *= 3.0f;
            point.y *= 3.0f;
        }
        m.worldHalf *= 3.0f;
        m.textureSize *= 2;
        m.itemRows.insert(m.itemRows.end(), {{0.16f, 4}, {0.47f, 4}, {0.58f, 4}, {0.86f, 4}});
    }
    m.spine = buildClosedSpline(ctrl, extendedNeon ? kSpineSamples * 3 : kSpineSamples);
    const SpineSample& last = m.spine.back();
    const SpineSample& first = m.spine.front();
    m.totalLength = last.arcLen + std::hypot(first.x - last.x, first.y - last.y);

    if (extendedNeon) {
        const auto addTunnel = [&](float entry, float exit) {
            m.tunnels.push_back({entry, exit, exit + 230.0f / m.totalLength});
            m.ramps.push_back({exit - 72.0f / m.totalLength, exit, 0.0f, m.roadHalfWidth, 19.0f});
        };
        addTunnel(0.028f, 0.058f);
        if (rules >= KartRules::TwinTunnels) {
            addTunnel(0.675f, 0.705f);
            obsSpecs[2].normT = 0.726f;
            if (rules >= KartRules::NeonItems) {
                m.itemRows.insert(m.itemRows.end(), {
                    {0.09f, 4}, {0.185f, 4}, {0.24f, 4}, {0.34f, 4}, {0.42f, 4},
                    {0.55f, 4}, {0.62f, 4}, {0.79f, 4}, {0.94f, 4}
                });
                std::sort(m.itemRows.begin(), m.itemRows.end(), [](const auto& a, const auto& b) {
                    return a.normT < b.normT;
                });
            }
        }
    }

    // Populate exact world positions of fixed track obstacles along the baked spline
    m.obstacles.reserve(obsSpecs.size());
    int nextObsId = 1;
    for (const auto& sp : obsSpecs) {
        TrackObstacle ob;
        ob.id = nextObsId++;
        ob.kind = sp.kind;
        ob.normT = sp.normT;
        ob.lateralOffset = sp.lat;
        ob.radius = sp.radius;
        float dummyH = 0.0f;
        m.worldPosAt(sp.normT, sp.lat, ob.x, ob.y, dummyH);
        m.obstacles.push_back(ob);
    }

    const bool beach = !legacyLayout && id == TrackId::PraiaDoSol;
    const float firstWaterEnd = current ? 0.164f : 0.22f;
    const float secondWaterEnd = rules >= KartRules::NeonTunnel ? 0.794f : 0.84f;
    const auto shallowWater = [firstWaterEnd, secondWaterEnd](float t) {
        return (t >= 0.13f && t <= firstWaterEnd) || (t >= 0.76f && t <= secondWaterEnd);
    };
    auto addScenery = [&](float t, float lateral, ObstacleKind kind) {
        TrackObstacle prop;
        prop.kind = kind;
        prop.normT = t;
        prop.lateralOffset = lateral;
        prop.radius = kind == ObstacleKind::Palm ? 9.0f : 10.5f;
        float heading;
        m.worldPosAt(t, lateral, prop.x, prop.y, heading);
        prop.id = nextObsId++;
        m.obstacles.push_back(prop);
    };
    if (current && beach) {
        m.ramps.push_back({0.121f, 0.133f, -26.0f, m.roadHalfWidth / 3.0f, 17.0f});
        if (rules >= KartRules::NeonTunnel) {
            m.ramps.push_back({0.751f, 0.763f, 26.0f, m.roadHalfWidth / 3.0f, 17.0f});
        }
        for (int i = 0; i < 32; ++i) {
            const float t = (static_cast<float>(i) + 0.5f) / 32.0f;
            if (shallowWater(t)) continue;
            const float offset = m.roadHalfWidth + 22.0f + 6.0f * static_cast<float>(i % 4);
            addScenery(t, i % 2 ? offset : -offset, ObstacleKind::Palm);
            if (i % 3 == 0) addScenery(t, i % 2 ? -offset : offset, ObstacleKind::Palm);
        }
    } else if (current && id == TrackId::ValeDoPorDoSol) {
        for (int i = 0; i < 20; ++i) {
            const float t = (static_cast<float>(i) + 0.5f) / 20.0f;
            const float offset = m.roadHalfWidth + 18.0f + 7.0f * static_cast<float>(i % 5);
            addScenery(t, i % 2 ? offset : -offset, ObstacleKind::Cactus);
        }
    }

    // Build 32x32 spatial bucket grid of spine indices within corridor radius for <3ms exact baking!
    const float maxCorridor = m.roadHalfWidth + m.barrierMargin + 24.0f;
    const float cellWorld = (2.0f * m.worldHalf) / static_cast<float>(kGridCells);
    std::array<std::vector<int16_t>, kGridCells * kGridCells> buckets;
    for (int i = 0; i < static_cast<int>(m.spine.size()); ++i) {
        const auto& sp = m.spine[static_cast<size_t>(i)];
        const int gx0 = std::clamp(static_cast<int>(std::floor((sp.x - maxCorridor + m.worldHalf) / cellWorld)), 0, kGridCells - 1);
        const int gx1 = std::clamp(static_cast<int>(std::floor((sp.x + maxCorridor + m.worldHalf) / cellWorld)), 0, kGridCells - 1);
        const int gy0 = std::clamp(static_cast<int>(std::floor((sp.y - maxCorridor + m.worldHalf) / cellWorld)), 0, kGridCells - 1);
        const int gy1 = std::clamp(static_cast<int>(std::floor((sp.y + maxCorridor + m.worldHalf) / cellWorld)), 0, kGridCells - 1);
        for (int gy = gy0; gy <= gy1; ++gy) {
            for (int gx = gx0; gx <= gx1; ++gx) {
                buckets[static_cast<size_t>(gy * kGridCells + gx)].push_back(static_cast<int16_t>(i));
            }
        }
    }

    const size_t totalTexels = static_cast<size_t>(m.textureSize) * static_cast<size_t>(m.textureSize);
    m.colorTex.resize(totalTexels);
    m.surfaceTex.resize(totalTexels, static_cast<uint8_t>(SurfaceType::OutOfBounds));
    m.nearestSpineTex.resize(totalTexels, 0);

    const float texelWorld = (2.0f * m.worldHalf) / static_cast<float>(m.textureSize);
    const float W = m.roadHalfWidth;
    const float wallDist = W + m.barrierMargin;
    const uint32_t colEdgeWhite = m.theme.isNight ? ui::rgba(56, 189, 248) : ui::rgba(224, 230, 240);
    const uint32_t colCenterDash = m.theme.isNight ? ui::rgba(244, 114, 182) : ui::rgba(234, 238, 244);
    const uint32_t colCheckWhite = ui::rgba(248, 250, 252);
    const uint32_t colCheckDark = ui::rgba(20, 24, 34);
    const uint32_t colBoostA = ui::rgba(250, 204, 21);
    const uint32_t colBoostB = ui::rgba(56, 189, 248);
    const uint32_t colBoostEdge = ui::rgba(248, 250, 252);

    for (int iy = 0; iy < m.textureSize; ++iy) {
        const float wy = -m.worldHalf + (static_cast<float>(iy) + 0.5f) * texelWorld;
        const int gy = std::clamp((iy * kGridCells) / m.textureSize, 0, kGridCells - 1);

        for (int ix = 0; ix < m.textureSize; ++ix) {
            const float wx = -m.worldHalf + (static_cast<float>(ix) + 0.5f) * texelWorld;
            const int gx = std::clamp((ix * kGridCells) / m.textureSize, 0, kGridCells - 1);
            const size_t tidx = static_cast<size_t>(iy) * static_cast<size_t>(m.textureSize) + static_cast<size_t>(ix);

            const auto& cand = buckets[static_cast<size_t>(gy * kGridCells + gx)];
            float bestD2 = std::numeric_limits<float>::max();
            int bestIdx = -1;
            for (int16_t si : cand) {
                const auto& sp = m.spine[static_cast<size_t>(si)];
                const float dx = wx - sp.x;
                const float dy = wy - sp.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestIdx = si;
                }
            }

            // Default far terrain outside track corridor
            if (bestIdx < 0 || bestD2 > (wallDist + 10.0f) * (wallDist + 10.0f)) {
                m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::OutOfBounds);
                m.nearestSpineTex[tidx] = static_cast<int16_t>(bestIdx >= 0 ? bestIdx : 0);
                if (m.theme.isNight) {
                    m.colorTex[tidx] = neonTerrainColor(m.theme, ix, iy);
                } else {
                    const int tx = static_cast<int>(std::floor(wx / 18.0f));
                    const int ty = static_cast<int>(std::floor(wy / 18.0f));
                    m.colorTex[tidx] = ((tx ^ ty) & 1) ? m.theme.farTerrainA : m.theme.farTerrainB;
                }
                continue;
            }

            // Refine exact projection onto nearest segment [bestIdx, bestIdx+1]
            const int nSp = static_cast<int>(m.spine.size());
            const SpineSample& sp = m.spine[static_cast<size_t>(bestIdx)];
            const float relX = wx - sp.x;
            const float relY = wy - sp.y;
            const float along = relX * sp.tx + relY * sp.ty;
            const float signedLat = relX * sp.nx + relY * sp.ny;
            const float d = std::fabs(signedLat);
            const float exactArc = std::fmod(sp.arcLen + along + m.totalLength, m.totalLength);
            const float normT = exactArc / m.totalLength;

            m.nearestSpineTex[tidx] = static_cast<int16_t>(bestIdx);

            // Check Start/Finish line near normT == 0 (arcLen in [-9.5 .. +9.5])
            const float distFromFinish = std::fabs(wrapNormDelta(normT, 0.0f)) * m.totalLength;

            const bool currentRampLip = std::any_of(m.ramps.begin(), m.ramps.end(), [&](const TrackRamp& ramp) {
                const float lipWidth = extendedNeon ? 15.0f / m.totalLength : 0.0015f;
                return normT >= ramp.lipT - lipWidth && normT <= ramp.lipT &&
                       std::fabs(signedLat - ramp.lateral) <= ramp.halfWidth;
            });
            const auto tunnel = std::find_if(m.tunnels.begin(), m.tunnels.end(), [&](const TrackTunnel& t) {
                return normT >= t.entryT && normT < t.landingT;
            });
            if (tunnel != m.tunnels.end() && normT > tunnel->exitT) {
                m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::Gap);
                const float edge = std::min(normT - tunnel->exitT, tunnel->landingT - normT) * m.totalLength;
                const auto terrain = rules >= KartRules::TwinTunnels ? neonTerrainColor(m.theme, ix, iy)
                                                                    : ui::rgba(5, 5, 16);
                m.colorTex[tidx] = edge < 9.0f && d <= W ? ui::rgba(244, 114, 182) : terrain;
            } else if (currentRampLip) {
                m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::JumpRamp);
                m.colorTex[tidx] = extendedNeon ? ui::rgba(248, 83, 182) : ui::rgba(41, 164, 182);
            } else if (tunnel != m.tunnels.end() && d <= W) {
                m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::TunnelBoost);
                const int chevron = static_cast<int>(std::floor((exactArc + d) / 12.0f)) & 3;
                m.colorTex[tidx] = chevron < 2 ? ui::rgba(32, 164, 238) : ui::rgba(98, 248, 255);
            } else if (beach && shallowWater(normT) && d < wallDist - 6.0f) {
                const bool ramp = !current && normT >= 0.175f && normT <= 0.182f &&
                                  signedLat >= -46.0f && signedLat <= -8.0f;
                const int ripple = static_cast<int>(std::floor((wx + wy * 0.37f) / 10.0f));
                const bool shore = (normT < 0.133f || (normT > firstWaterEnd - 0.003f && normT <= firstWaterEnd) ||
                                    (normT > 0.758f && normT < 0.763f) || normT > secondWaterEnd - 0.003f);
                if (ramp) {
                    m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::JumpRamp);
                    const int plank = static_cast<int>(exactArc / 4.0f);
                    m.colorTex[tidx] = (signedLat < -42.0f || signedLat > -12.0f) ? ui::rgba(254, 223, 141)
                                      : (plank & 1) ? ui::rgba(214, 147, 77) : ui::rgba(158, 97, 49);
                } else {
                    m.surfaceTex[tidx] = static_cast<uint8_t>(d < W + 7.5f ? SurfaceType::ShallowWater
                                                                                 : SurfaceType::OffRoad);
                    m.colorTex[tidx] = shore || (d > W - 4.0f && d < W + 1.0f)
                                         ? ui::rgba(181, 240, 228)
                                         : (ripple & 3) == 0 ? ui::rgba(72, 194, 199) : ui::rgba(39, 166, 189);
                }
            } else if (d <= W - 6.0f) {
                // Check Boost Pads first!
                bool onBoost = false;
                float boostPhase = 0.0f;
                for (const auto& bp : m.boostPads) {
                    const float da = wrapNormDelta(normT, bp.normT) * m.totalLength;
                    const float dl = signedLat - bp.lateralOffset;
                    if (std::fabs(da) <= bp.halfLength && std::fabs(dl) <= bp.halfWidth) {
                        onBoost = true;
                        boostPhase = da + std::fabs(dl) * 0.85f;
                        break;
                    }
                }

                if (distFromFinish <= 12.0f) {
                    m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::FinishLine);
                    if (distFromFinish > 9.4f) {
                        m.colorTex[tidx] = colCheckWhite;
                    } else {
                        const int cx = static_cast<int>(std::floor(exactArc * 0.24f));
                        const int cy = static_cast<int>(std::floor((signedLat + W) * 0.24f));
                        m.colorTex[tidx] = ((cx ^ cy) & 1) ? colCheckWhite : colCheckDark;
                    }
                } else if (onBoost) {
                    m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::BoostPad);
                    const int stripe = static_cast<int>(std::floor(boostPhase * 0.24f)) & 3;
                    m.colorTex[tidx] = (stripe == 0) ? colBoostEdge : ((stripe == 1 || stripe == 2) ? colBoostA : colBoostB);
                } else {
                    m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::Asphalt);
                    if (d >= W - 9.4f) {
                        m.colorTex[tidx] = colEdgeWhite;
                    } else if (d < 3.0f && ((static_cast<int>(std::floor(exactArc * 0.045f)) & 1) == 0)) {
                        m.colorTex[tidx] = colCenterDash;
                    } else {
                        const uint32_t hx = static_cast<uint32_t>(static_cast<int>(std::floor(wx * 0.35f)));
                        const uint32_t hy = static_cast<uint32_t>(static_cast<int>(std::floor(wy * 0.35f)));
                        const bool grain = (((hx * 73856093u) ^ (hy * 19349663u)) >> 3) & 1u;
                        if (d < W * 0.56f) {
                            m.colorTex[tidx] = grain ? m.theme.asphaltGrooveA : m.theme.asphaltGrooveB;
                        } else {
                            m.colorTex[tidx] = grain ? m.theme.asphaltOuterA : m.theme.asphaltOuterB;
                        }
                    }
                }
            } else if (d <= W + 7.5f) {
                m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::Curb);
                const int stripe = static_cast<int>(std::floor(exactArc * 0.065f)) & 1;
                m.colorTex[tidx] = stripe ? m.theme.curbA : m.theme.curbB;
            } else if (d <= wallDist - 6.0f) {
                m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::OffRoad);
                if (m.theme.isNight) {
                    const bool gridLine = ((ix & 7) == 0) || ((iy & 7) == 0);
                    m.colorTex[tidx] = gridLine ? ui::rgba(44, 62, 118) : (((ix >> 3 ^ iy >> 3) & 1) ? m.theme.offRoadA : m.theme.offRoadB);
                } else {
                    const int tx = static_cast<int>(std::floor(wx / 14.0f));
                    const int ty = static_cast<int>(std::floor(wy / 14.0f));
                    m.colorTex[tidx] = ((tx ^ ty) & 1) ? m.theme.offRoadA : m.theme.offRoadB;
                }
            } else if (d <= wallDist + 8.0f) {
                m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::OutOfBounds);
                const int stripe = static_cast<int>(std::floor(exactArc * 0.09f)) & 1;
                m.colorTex[tidx] = stripe ? m.theme.barrierA : m.theme.barrierB;
            } else {
                m.surfaceTex[tidx] = static_cast<uint8_t>(SurfaceType::OutOfBounds);
                const int tx = static_cast<int>(std::floor(wx / 18.0f));
                const int ty = static_cast<int>(std::floor(wy / 18.0f));
                m.colorTex[tidx] = ((tx ^ ty) & 1) ? m.theme.farTerrainA : m.theme.farTerrainB;
            }
            (void)nSp;
        }
    }

    return m;
}

SurfaceType BakedTrackMap::sampleSurface(float wx, float wy) const {
    const float u = (wx + worldHalf) * (static_cast<float>(textureSize) / (2.0f * worldHalf));
    const float v = (wy + worldHalf) * (static_cast<float>(textureSize) / (2.0f * worldHalf));
    const int ix = static_cast<int>(u);
    const int iy = static_cast<int>(v);
    if (ix < 0 || ix >= textureSize || iy < 0 || iy >= textureSize) {
        return SurfaceType::OutOfBounds;
    }
    return static_cast<SurfaceType>(surfaceTex[static_cast<size_t>(iy) * static_cast<size_t>(textureSize) + static_cast<size_t>(ix)]);
}

TrackQuery BakedTrackMap::queryPoint(float wx, float wy) const {
    TrackQuery q;
    if (spine.empty()) return q;
    const int n = static_cast<int>(spine.size());

    // Start from pre-baked nearest spine seed if inside texture bounds, else full search
    int bestIdx = 0;
    float bestD2 = std::numeric_limits<float>::max();
    const float u = (wx + worldHalf) * (static_cast<float>(textureSize) / (2.0f * worldHalf));
    const float v = (wy + worldHalf) * (static_cast<float>(textureSize) / (2.0f * worldHalf));
    const int ix = static_cast<int>(u);
    const int iy = static_cast<int>(v);
    if (ix >= 0 && ix < textureSize && iy >= 0 && iy < textureSize) {
        const size_t tidx = static_cast<size_t>(iy) * static_cast<size_t>(textureSize) + static_cast<size_t>(ix);
        q.surface = static_cast<SurfaceType>(surfaceTex[tidx]);
        const int seed = static_cast<int>(nearestSpineTex[tidx]);
        if (q.surface != SurfaceType::OutOfBounds) {
            for (int off = -8; off <= 8; ++off) {
                const int idx = (seed + off + n) % n;
                const float dx = wx - spine[static_cast<size_t>(idx)].x;
                const float dy = wy - spine[static_cast<size_t>(idx)].y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestIdx = idx;
                }
            }
        } else {
            for (int idx = 0; idx < n; ++idx) {
                const float dx = wx - spine[static_cast<size_t>(idx)].x;
                const float dy = wy - spine[static_cast<size_t>(idx)].y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestIdx = idx;
                }
            }
        }
    } else {
        for (int idx = 0; idx < n; ++idx) {
            const float dx = wx - spine[static_cast<size_t>(idx)].x;
            const float dy = wy - spine[static_cast<size_t>(idx)].y;
            const float d2 = dx * dx + dy * dy;
            if (d2 < bestD2) {
                bestD2 = d2;
                bestIdx = idx;
            }
        }
    }

    const SpineSample& sp = spine[static_cast<size_t>(bestIdx)];
    const float rx = wx - sp.x;
    const float ry = wy - sp.y;
    const float along = rx * sp.tx + ry * sp.ty;
    const float lat = rx * sp.nx + ry * sp.ny;
    const float arc = std::fmod(sp.arcLen + along + totalLength, totalLength);

    q.spineIndex = bestIdx;
    q.normT = arc / std::max(1.0f, totalLength);
    q.signedLat = lat;
    q.absLat = std::fabs(lat);
    q.centerX = sp.x + sp.tx * along;
    q.centerY = sp.y + sp.ty * along;
    q.tx = sp.tx;
    q.ty = sp.ty;
    q.nx = sp.nx;
    q.ny = sp.ny;
    return q;
}

SpineSample BakedTrackMap::sampleAtNormT(float normT) const {
    if (spine.empty()) return SpineSample{};
    float t = std::fmod(normT, 1.0f);
    if (t < 0.0f) t += 1.0f;
    const int n = static_cast<int>(spine.size());
    const float fidx = t * static_cast<float>(n);
    const int i0 = static_cast<int>(std::floor(fidx)) % n;
    const int i1 = (i0 + 1) % n;
    const float frac = fidx - std::floor(fidx);
    const SpineSample& a = spine[static_cast<size_t>(i0)];
    const SpineSample& b = spine[static_cast<size_t>(i1)];
    SpineSample s;
    s.x = a.x + (b.x - a.x) * frac;
    s.y = a.y + (b.y - a.y) * frac;
    const float tx = a.tx + (b.tx - a.tx) * frac;
    const float ty = a.ty + (b.ty - a.ty) * frac;
    const float tl = std::max(1e-4f, std::hypot(tx, ty));
    s.tx = tx / tl;
    s.ty = ty / tl;
    s.nx = -s.ty;
    s.ny = s.tx;
    s.normT = t;
    s.arcLen = t * totalLength;
    return s;
}

void BakedTrackMap::worldPosAt(float normT, float lateralOffset, float& outX, float& outY, float& outHeading) const {
    const SpineSample sp = sampleAtNormT(normT);
    outX = sp.x + sp.nx * lateralOffset;
    outY = sp.y + sp.ny * lateralOffset;
    outHeading = kartHeading(sp.ty, sp.tx);
}

} // namespace xc::loft::kart
