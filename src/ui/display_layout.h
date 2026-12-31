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

// Whether the viewport should fill the safe area instead of letterboxing to 16:9:
// - Compact non-16:9 handhelds fill in UI/Loft (with 4:3 centered crop -> 1:1 square pixels).
// - streamAspect (1=Stretch, 2=Zoom) applies ONLY while streaming video, never leaking into
//   16:9 full-frame minigames (Kart/UNO/Poker/TCG) where it would crop/distort the HUD.
inline bool shouldFillFullDisplay(int safeW, int safeH, bool streaming, bool uiFull, int streamAspect) {
    const bool compactNon16x9 = (safeW > 0 && safeH > 0 && safeW <= 960 && safeW * 9 < safeH * 16);
    return (!streaming && !uiFull && compactNon16x9) || (streaming && streamAspect != 0);
}

// Maps window pixel coordinates (winX, winY) into logical canvas coordinates (logX, logY),
// matching gpu.cpp's compact 4:3 centered horizontal crop when `!streaming && !uiFull`.
inline bool windowToLogicalCoords(float winX, float winY, int winW, int winH, SafeAreaPixels safe,
                                  int logW, int logH, bool streaming, bool uiFull,
                                  float& logX, float& logY) {
    if (winW <= 0 || winH <= 0 || logW <= 0 || logH <= 0) return false;
    const float safeX = static_cast<float>(safe.left);
    const float safeY = static_cast<float>(safe.top);
    const float safeW = (winW > (safe.left + safe.right))
                            ? static_cast<float>(winW - safe.left - safe.right)
                            : static_cast<float>(winW);
    const float safeH = (winH > (safe.top + safe.bottom))
                            ? static_cast<float>(winH - safe.top - safe.bottom)
                            : static_cast<float>(winH);
    const bool topOnly = (winH > winW);
    const float targetH = topOnly ? (safeH * 0.5f) : safeH;
    if (safeW <= 0.0f || targetH <= 0.0f) return false;

    const int iSafeW = static_cast<int>(safeW);
    const int iTargetH = static_cast<int>(targetH);
    const bool compactCrop = (!streaming && !uiFull && iSafeW <= 960 && iSafeW * 9 < iTargetH * 16);
    const float srcAspect = static_cast<float>(logW) / static_cast<float>(logH);
    const float dstAspect = safeW / targetH;
    if (compactCrop && srcAspect > dstAspect + 0.01f) {
        const float cropW = static_cast<float>(logH) * dstAspect;
        const float cropLeft = (static_cast<float>(logW) - cropW) * 0.5f;
        const float u = (winX - safeX) / safeW;
        const float v = (winY - safeY) / targetH;
        if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) return false;
        logX = cropLeft + u * cropW;
        logY = v * static_cast<float>(logH);
        return (logX >= 0.0f && logX <= static_cast<float>(logW) &&
                logY >= 0.0f && logY <= static_cast<float>(logH));
    }

    const float scale = std::min(safeW / static_cast<float>(logW), targetH / static_cast<float>(logH));
    if (scale <= 0.0f) return false;
    const float viewW = static_cast<float>(logW) * scale;
    const float viewH = static_cast<float>(logH) * scale;
    const float offsetX = safeX + (safeW - viewW) * 0.5f;
    const float offsetY = safeY + (targetH - viewH) * 0.5f;
    logX = (winX - offsetX) / scale;
    logY = (winY - offsetY) / scale;
    return (logX >= 0.0f && logX <= static_cast<float>(logW) &&
            logY >= 0.0f && logY <= static_cast<float>(logH));
}

}  // namespace xc::ui
