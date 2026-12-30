// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Abstract looping video frame source for UI backgrounds. Kept free of FFmpeg
// headers so xcloud_ui remains decoupled from libavcodec.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace xc::ui {

struct Image;

class LoopVideoSource {
public:
    virtual ~LoopVideoSource() = default;

    // Advances playback to `nowMs`. When a new frame is due (or on the very first
    // call), writes opaque RGBA pixels (`0xAABBGGRR`) into `out`. Returns true
    // whenever `out` holds a valid frame (either freshly decoded or retained).
    virtual bool advance(uint64_t nowMs, Image& out) = 0;

    // Notifies the source that its side lost focus / became inactive so the next
    // advance() resumes smoothly without attempting to fast-forward.
    virtual void onPause() = 0;

    // Releases all decoder, bitstream, and temporary frame memory immediately.
    virtual void release() = 0;

    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual double fps() const = 0;
    virtual uint64_t decodedFrameCount() const = 0;
    virtual uint64_t loopCount() const = 0;
};

using LoopVideoFactory =
    std::function<std::unique_ptr<LoopVideoSource>(const std::string& path, double targetFps)>;

// Registers the factory used by OnboardingAnimator to open `.h264` loop assets.
// Passing an empty function unregisters the factory (procedural fallback only).
void setOnboardingVideoFactory(LoopVideoFactory factory);

// Invokes the currently registered factory, or returns nullptr if none is set.
std::unique_ptr<LoopVideoSource> createOnboardingVideo(const std::string& path, double targetFps = 24.0);

}  // namespace xc::ui
