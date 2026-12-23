// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Pure display layout classification and TV safe-area inset math shared across
// display backends, dynamic window resize reclassification, and unit tests.
#pragma once

#include <algorithm>
#include <cmath>

namespace xc::ui {

struct DisplayLayoutMetrics {
    int uiScaleDiv = 1;            // 1 = 1920x1080, 2 = 960x540, 3 = 640x360
    bool compact43 = false;        // <= 960 wide and narrower than 16:9 (e.g. 640x480 handheld)
    bool ultrawide = false;        // aspect > 2:1 (e.g. 3440x1440)
    bool mobileLandscape = false;  // compact landscape (<= 960x540, aspect >= 16:9)
};

struct SafeAreaPixels {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

constexpr float safeAreaPercent(int level) {
    return level == 2 ? 0.05f : (level == 1 ? 0.025f : 0.0f);
}

inline DisplayLayoutMetrics classifyDisplayLayout(int physW, int physH) {
    DisplayLayoutMetrics m;
    if (physW <= 0 || physH <= 0) return m;
    if (physW <= 640 && physH <= 360) m.uiScaleDiv = 3;
    else if (physW <= 960 && physH <= 540) m.uiScaleDiv = 2;
    else m.uiScaleDiv = 1;
    m.compact43 = (physW <= 960 && physW * 9 < physH * 16);
    m.ultrawide = (physW > physH * 2);
    m.mobileLandscape = (!m.compact43 && physW > physH && physW <= 960 && physH <= 540);
    return m;
}

inline SafeAreaPixels computeSafeAreaInsets(int physW, int physH, int safeAreaLevel) {
    if (physW <= 0 || physH <= 0) return {};
    const float pct = safeAreaPercent(std::clamp(safeAreaLevel, 0, 2));
    if (pct <= 0.0f) return {};
    const int hx = static_cast<int>(std::lround(static_cast<float>(physW) * pct));
    const int vy = static_cast<int>(std::lround(static_cast<float>(physH) * pct));
    return {hx, vy, hx, vy};
}

}  // namespace xc::ui
