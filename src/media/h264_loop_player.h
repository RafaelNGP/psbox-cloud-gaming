// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Software Annex-B H.264 looping video player using libavcodec (no libavformat /
// no libswscale / no hardware decoder contention). Used for animated UI
// onboarding backgrounds across all platforms.
#pragma once

#include "ui/canvas.h"
#include "ui/loop_video_source.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct AVCodecContext;
struct AVCodecParserContext;
struct AVFrame;
struct AVPacket;

namespace xc::media {

class H264LoopPlayer final : public xc::ui::LoopVideoSource {
public:
    static constexpr size_t kMaxBitstreamBytes = 16u << 20;  // 16 MiB safety cap
    static constexpr int kMaxWidth = 1920;
    static constexpr int kMaxHeight = 1080;

    H264LoopPlayer() = default;
    ~H264LoopPlayer() override;

    H264LoopPlayer(const H264LoopPlayer&) = delete;
    H264LoopPlayer& operator=(const H264LoopPlayer&) = delete;

    // Opens a raw Annex-B `.h264` elementary stream from disk and eagerly
    // decodes the first frame so invalid/corrupt files fail immediately.
    bool openFile(const std::string& path, double targetFps = 24.0);

    // Opens a raw Annex-B `.h264` elementary stream from memory.
    bool openMemory(const uint8_t* data, size_t size, double targetFps = 24.0);

    bool advance(uint64_t nowMs, xc::ui::Image& out) override;
    void onPause() override;
    void release() override;

    int width() const override { return width_; }
    int height() const override { return height_; }
    double fps() const override { return fps_; }
    uint64_t decodedFrameCount() const override { return decodedFrames_; }
    uint64_t loopCount() const override { return loopCount_; }
    size_t bitstreamBytes() const { return bitstreamSize_; }

private:
    bool initCodec();
    bool resetParser();
    bool decodeNextFrame(xc::ui::Image& dst);
    bool convertFrameToRgba(const AVFrame* frame, xc::ui::Image& dst);

    std::vector<uint8_t> bitstream_;
    size_t bitstreamSize_ = 0;
    size_t cursor_ = 0;
    std::vector<uint8_t> pendingPacket_;
    size_t pendingPacketSize_ = 0;
    bool parserFlushed_ = false;
    bool draining_ = false;

    AVCodecContext* ctx_ = nullptr;
    AVCodecParserContext* parser_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVPacket* packet_ = nullptr;

    xc::ui::Image firstFrame_;
    bool haveFirstFrame_ = false;
    bool deliveredFirst_ = false;
    bool paused_ = false;
    bool haveLastStep_ = false;
    uint64_t lastStepMs_ = 0;

    int width_ = 0;
    int height_ = 0;
    double fps_ = 24.0;
    uint64_t decodedFrames_ = 0;
    uint64_t loopCount_ = 0;
};

// Registers H264LoopPlayer as the onboarding `.h264` video factory for AppUi.
void registerOnboardingH264VideoFactory();

}  // namespace xc::media
