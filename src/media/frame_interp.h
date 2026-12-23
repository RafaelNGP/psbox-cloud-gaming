// SPDX-License-Identifier: GPL-3.0-or-later
// Prototype: shows a 30 fps stream at 60 fps on macOS 26+ by putting one
// synthesized picture (VideoToolbox low-latency frame interpolation) between
// each two decoded ones. Off unless the setting (or XC_FRAME_INTERP=1) asks and
// the display gave a VideoSink, which then gets every picture of the stream.
#pragma once

#include <cstdint>
#include <memory>

namespace xc::media {

class FrameInterpolator {
public:
    // This Mac and macOS can do it.
    static bool supported();
    // Null when not supported here or the display gave no sink.
    static std::unique_ptr<FrameInterpolator> create();
    ~FrameInterpolator();

    // Takes a copy of a decoded picture (NV12, even size). `rtp` is its 90 kHz
    // timestamp. False: not taken, the caller shows it itself.
    bool push(const uint8_t* y, const uint8_t* uv, int strideY, int strideUV, int width, int height, uint32_t rtp);

private:
    struct Impl;
    explicit FrameInterpolator(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace xc::media
