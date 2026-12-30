// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Hybrid animated background controller for the Onboarding screen:
//   - Plays looping Annex-B `.h264` videos (`assets/ui/onboarding_xbox.h264` /
//     `onboarding_gfn.h264`) when present via the registered LoopVideoFactory.
//   - Falls back immediately to real-time procedural animation directly over
//     the exact `onboarding_xbox.jpg` and `onboarding_gfn.jpg` artwork.
//   - Animates only the currently focused side (inactive side paused/static),
//     paces updates at ~24-25 fps with over-budget frame skipping, and frees
//     100% of decoder/frame/mask buffers upon leaving Screen::Onboarding.
#pragma once

#include "ui/canvas.h"
#include "ui/loop_video_source.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace xc::ui {

class OnboardingAnimator {
public:
    static constexpr int kProcW = 960;
    static constexpr int kProcH = 540;
#if defined(XC_TARGET_WEBOS)
    static constexpr uint32_t kBaseIntervalMs = 66;
#else
    static constexpr uint32_t kBaseIntervalMs = 40;  // 25 fps target
#endif

    OnboardingAnimator() = default;
    ~OnboardingAnimator() { release(); }

    OnboardingAnimator(const OnboardingAnimator&) = delete;
    OnboardingAnimator& operator=(const OnboardingAnimator&) = delete;

    // Loads static artwork, grayscale pairs, optional `.h264` loop videos, and
    // procedural masks once while on Screen::Onboarding.
    void ensureLoaded();

    // Advances only the focused side (0 = Xbox, 1 = GFN) when due.
    // Returns true if a new background frame was produced on this call.
    bool step(int focusedSide, uint64_t nowMs);

    // True when enough time has elapsed for the next animated background frame.
    bool needsStep(uint64_t nowMs) const;
    uint32_t recommendedIntervalMs() const;

    // Releases 100% of art, grayscale, video decoders, video frames, and masks.
    void release();

    // Active images ready for Canvas::drawDiagonalSplit.
    // Grayscale is computed live from the active color/video frame inside
    // Canvas::drawDiagonalSplit (avoiding 4+ MB of stale static gray buffers
    // and eliminating video/procedural-vs-static ghosting during focus fades).
    const Image& leftColor() const;
    const Image& leftGray() const { return emptyGray_; }
    const Image& rightColor() const;
    const Image& rightGray() const { return emptyGray_; }

    // Continuous elapsed animation phase in seconds for subtle divider glow sync.
    float phaseSeconds() const { return phaseSec_; }
    float sidePhaseSeconds(int side) const {
        return (side == 0 || side == 1) ? sidePhaseSec_[side] : 0.0f;
    }

    // Introspection helpers for diagnostics and unit tests.
    bool isLoaded() const { return loaded_; }
    bool hasVideo(int side) const {
        return (side == 0) ? (xboxVideo_ != nullptr) : (side == 1 ? (gfnVideo_ != nullptr) : false);
    }
    bool isProceduralActive(int side) const {
        if (!loaded_) return false;
        return (side == 0) ? (xboxVideo_ == nullptr) : (side == 1 ? (gfnVideo_ == nullptr) : false);
    }
    uint64_t frameStepCount(int side) const {
        return (side == 0 || side == 1) ? stepCount_[side] : 0u;
    }
    size_t estimatedBytes() const;

    // Direct initialization from caller-supplied images and optional videos (unit tests).
    void initFromImagesForTest(Image xboxArt, Image gfnArt,
                               std::unique_ptr<LoopVideoSource> xboxVideo = nullptr,
                               std::unique_ptr<LoopVideoSource> gfnVideo = nullptr);

private:
    void prepareXboxProcedural();
    void prepareGfnProcedural();
    void renderXboxProcedural(float tSec);
    void renderGfnProcedural(float tSec);

    bool loaded_ = false;
    bool haveLastStep_ = false;
    bool haveLastPhase_ = false;
    int lastFocusedSide_ = -1;
    uint64_t lastStepMs_ = 0;
    uint64_t lastPhaseMs_ = 0;
    uint32_t adaptiveIntervalMs_ = kBaseIntervalMs;
    float phaseSec_ = 0.0f;
    float sidePhaseSec_[2] = {0.0f, 0.0f};
    uint64_t stepCount_[2] = {0, 0};

    Image xboxColor_;
    Image gfnColor_;
    Image emptyGray_;

    std::unique_ptr<LoopVideoSource> xboxVideo_;
    std::unique_ptr<LoopVideoSource> gfnVideo_;
    Image xboxVideoFrame_;
    Image gfnVideoFrame_;
    bool xboxVideoReady_ = false;
    bool gfnVideoReady_ = false;

    // Procedural fallback working buffers (allocated only when video is absent).
    Image xboxProcFrame_;
    std::vector<uint8_t> xboxCloudMask_;
    std::vector<uint8_t> xboxMistGlow_;

    Image gfnProcFrame_;
    std::vector<uint8_t> gfnTraceMask_;
    std::vector<uint8_t> gfnDistMap_;
    std::vector<uint8_t> gfnAngleMap_;
    std::vector<uint8_t> gfnHexSheen_;
};

}  // namespace xc::ui
