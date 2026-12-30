// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "media/h264_loop_player.h"

#include "platform/platform.h"
#include "util/fs.h"
#include "util/log.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>

namespace xc::media {

namespace {

inline uint8_t clampU8(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

// Fast fixed-point YUV420P / YUVJ420P / NV12 -> RGBA (0xAABBGGRR, opaque).
bool yuvFrameToRgba(const AVFrame* f, xc::ui::Image& dst) {
    if (!f || f->width <= 0 || f->height <= 0) return false;
    if (f->width > H264LoopPlayer::kMaxWidth || f->height > H264LoopPlayer::kMaxHeight) return false;

    const bool isPlanar = (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P);
    const bool isNv12 = (f->format == AV_PIX_FMT_NV12);
    if (!isPlanar && !isNv12) return false;
    if (!f->data[0] || !f->data[1] || (isPlanar && !f->data[2])) return false;

    const int w = f->width;
    const int h = f->height;
    dst.w = w;
    dst.h = h;
    dst.opaque = true;
    dst.px.resize(static_cast<size_t>(w) * static_cast<size_t>(h));

    const bool fullRange = (f->format == AV_PIX_FMT_YUVJ420P || f->color_range == AVCOL_RANGE_JPEG);
    const bool bt709 = (f->colorspace == AVCOL_SPC_BT709) ||
                       (f->colorspace == AVCOL_SPC_UNSPECIFIED && h >= 720);

    // 8-bit fixed point matrix coefficients (scaled by 256):
    //   Limited BT.709: R = 1.164*(Y-16) + 1.793*V, G = 1.164*(Y-16) - 0.213*U - 0.533*V, B = 1.164*(Y-16) + 2.112*U
    //   Limited BT.601: R = 1.164*(Y-16) + 1.596*V, G = 1.164*(Y-16) - 0.392*U - 0.813*V, B = 1.164*(Y-16) + 2.017*U
    //   Full    BT.709: R = Y + 1.575*V,            G = Y - 0.187*U - 0.468*V,            B = Y + 1.856*U
    //   Full    BT.601: R = Y + 1.402*V,            G = Y - 0.344*U - 0.714*V,            B = Y + 1.772*U
    const int yOff = fullRange ? 0 : 16;
    const int cY = fullRange ? 256 : 298;
    const int cRv = fullRange ? (bt709 ? 403 : 359) : (bt709 ? 459 : 409);
    const int cGu = fullRange ? (bt709 ? 48 : 88) : (bt709 ? 55 : 100);
    const int cGv = fullRange ? (bt709 ? 120 : 183) : (bt709 ? 136 : 208);
    const int cBu = fullRange ? (bt709 ? 475 : 454) : (bt709 ? 541 : 516);

    const uint8_t* yPlane = f->data[0];
    const uint8_t* uPlane = f->data[1];
    const uint8_t* vPlane = isPlanar ? f->data[2] : nullptr;
    const int yStride = f->linesize[0];
    const int uStride = f->linesize[1];
    const int vStride = isPlanar ? f->linesize[2] : 0;

    for (int y = 0; y < h; ++y) {
        const uint8_t* yRow = yPlane + static_cast<ptrdiff_t>(y) * yStride;
        const int cy = y >> 1;
        const uint8_t* uRow = uPlane + static_cast<ptrdiff_t>(cy) * uStride;
        const uint8_t* vRow = isPlanar ? (vPlane + static_cast<ptrdiff_t>(cy) * vStride) : nullptr;
        uint32_t* outRow = dst.px.data() + static_cast<size_t>(y) * static_cast<size_t>(w);

        for (int x = 0; x < w; ++x) {
            const int cx = x >> 1;
            const int yVal = (static_cast<int>(yRow[x]) - yOff) * cY + 128;
            const int uVal = isPlanar ? (static_cast<int>(uRow[cx]) - 128)
                                      : (static_cast<int>(uRow[cx * 2]) - 128);
            const int vVal = isPlanar ? (static_cast<int>(vRow[cx]) - 128)
                                      : (static_cast<int>(uRow[cx * 2 + 1]) - 128);

            const uint8_t r = clampU8((yVal + cRv * vVal) >> 8);
            const uint8_t g = clampU8((yVal - cGu * uVal - cGv * vVal) >> 8);
            const uint8_t b = clampU8((yVal + cBu * uVal) >> 8);
            outRow[x] = 0xFF000000u | (static_cast<uint32_t>(b) << 16) |
                        (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(r);
        }
    }
    return true;
}

}  // namespace

H264LoopPlayer::~H264LoopPlayer() { release(); }

bool H264LoopPlayer::initCodec() {
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec) {
        XC_LOGW("onboarding video: H.264 decoder unavailable in FFmpeg build");
        return false;
    }
    ctx_ = avcodec_alloc_context3(codec);
    frame_ = av_frame_alloc();
    packet_ = av_packet_alloc();
    if (!ctx_ || !frame_ || !packet_) return false;

    // Single-threaded software decode: tiny RAM footprint, zero contention with
    // console hardware decoders (SceVideodec2 / MediaCodec / Starfish).
    ctx_->thread_count = 1;
    ctx_->flags2 |= AV_CODEC_FLAG2_FAST;
    if (avcodec_open2(ctx_, codec, nullptr) < 0) return false;
    return resetParser();
}

bool H264LoopPlayer::resetParser() {
    if (parser_) {
        av_parser_close(parser_);
        parser_ = nullptr;
    }
    parser_ = av_parser_init(AV_CODEC_ID_H264);
    return parser_ != nullptr;
}

bool H264LoopPlayer::openFile(const std::string& path, double targetFps) {
    uint64_t diskBytes = 0;
    if (fs::fileSize(path, diskBytes)) {
        if (diskBytes == 0) return false;
        if (diskBytes > kMaxBitstreamBytes) {
            XC_LOGW("onboarding video: %s exceeds %zu MB cap (%llu bytes)", path.c_str(),
                    kMaxBitstreamBytes >> 20, static_cast<unsigned long long>(diskBytes));
            return false;
        }
    }
    std::string bytes;
    if (!platform::readFile(path, bytes) || bytes.empty()) return false;
    if (bytes.size() > kMaxBitstreamBytes) {
        XC_LOGW("onboarding video: %s exceeds %zu MB cap (%zu bytes)", path.c_str(),
                kMaxBitstreamBytes >> 20, bytes.size());
        return false;
    }
    return openMemory(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), targetFps);
}

bool H264LoopPlayer::openMemory(const uint8_t* data, size_t size, double targetFps) {
    release();
    if (!data || size < 8 || size > kMaxBitstreamBytes) return false;

    fps_ = std::clamp(std::isfinite(targetFps) ? targetFps : 24.0, 12.0, 30.0);
    // FFmpeg's parser and H.264 SIMD decoders require AV_INPUT_BUFFER_PADDING_SIZE
    // zero bytes past the end of the input buffer to prevent heap over-reads.
    bitstream_.assign(size + AV_INPUT_BUFFER_PADDING_SIZE, 0);
    std::memcpy(bitstream_.data(), data, size);
    bitstreamSize_ = size;
    cursor_ = 0;
    pendingPacket_.clear();
    pendingPacketSize_ = 0;
    parserFlushed_ = false;
    draining_ = false;

    if (!initCodec()) {
        release();
        return false;
    }

    // Eagerly decode frame 0 so invalid/corrupt streams fail cleanly up front.
    if (!decodeNextFrame(firstFrame_)) {
        release();
        return false;
    }

    // Adopt stream VUI framerate if present and sensible, clamped to 12..30 fps.
    if (ctx_ && ctx_->framerate.num > 0 && ctx_->framerate.den > 0) {
        const double vuiFps = static_cast<double>(ctx_->framerate.num) / static_cast<double>(ctx_->framerate.den);
        if (vuiFps >= 12.0 && vuiFps <= 60.0) {
            fps_ = std::clamp(vuiFps, 12.0, 30.0);
        }
    }
    haveFirstFrame_ = true;
    deliveredFirst_ = false;
    paused_ = false;
    haveLastStep_ = false;
    lastStepMs_ = 0;
    return true;
}

bool H264LoopPlayer::convertFrameToRgba(const AVFrame* frame, xc::ui::Image& dst) {
    if (!yuvFrameToRgba(frame, dst)) return false;
    width_ = dst.w;
    height_ = dst.h;
    ++decodedFrames_;
    return true;
}

bool H264LoopPlayer::decodeNextFrame(xc::ui::Image& dst) {
    if (!ctx_ || !parser_ || !frame_ || !packet_ || bitstreamSize_ == 0) return false;

    auto sendOrQueue = [&](const uint8_t* pktData, int pktSize, int& sendErrors) -> bool {
        av_packet_unref(packet_);
        packet_->data = const_cast<uint8_t*>(pktData);
        packet_->size = pktSize;
        const int sendRc = avcodec_send_packet(ctx_, packet_);
        if (sendRc == 0) return true;
        if (sendRc == AVERROR(EAGAIN)) {
            // Decoder output buffer is full (e.g. B-frame reordering): preserve this
            // packet with FFmpeg padding and resend after draining a decoded picture.
            pendingPacket_.assign(static_cast<size_t>(pktSize) + AV_INPUT_BUFFER_PADDING_SIZE, 0);
            std::memcpy(pendingPacket_.data(), pktData, static_cast<size_t>(pktSize));
            pendingPacketSize_ = static_cast<size_t>(pktSize);
            return true;
        }
        ++sendErrors;
        return sendErrors <= 32;
    };

    // Allow at most one seamless wrap back to byte 0 per call and bound total
    // iterations so corrupt / 0-frame files never infinite-loop.
    int wraps = 0;
    int sendErrors = 0;
    for (int iter = 0; iter < 4096; ++iter) {
        // 1. Pull any frame already buffered inside the decoder.
        int rc = avcodec_receive_frame(ctx_, frame_);
        if (rc == 0) {
            const bool ok = convertFrameToRgba(frame_, dst);
            av_frame_unref(frame_);
            return ok;
        }
        if (rc == AVERROR_EOF) {
            if (wraps >= 1) return false;
            ++wraps;
            ++loopCount_;
            avcodec_flush_buffers(ctx_);
            if (!resetParser()) return false;
            cursor_ = 0;
            pendingPacketSize_ = 0;
            parserFlushed_ = false;
            draining_ = false;
            continue;
        }
        if (rc != AVERROR(EAGAIN)) {
            return false;
        }

        // 1b. Retry a packet previously deferred by AVERROR(EAGAIN).
        if (pendingPacketSize_ > 0) {
            av_packet_unref(packet_);
            packet_->data = pendingPacket_.data();
            packet_->size = static_cast<int>(pendingPacketSize_);
            const int resendRc = avcodec_send_packet(ctx_, packet_);
            if (resendRc == 0) {
                pendingPacketSize_ = 0;
                continue;
            }
            if (resendRc == AVERROR(EAGAIN)) {
                return false;  // Both receive and send returned EAGAIN -> unrecoverable
            }
            pendingPacketSize_ = 0;
            if (++sendErrors > 32) return false;
            continue;
        }

        // 2. Feed Annex-B bytes through the H.264 parser into packets.
        if (cursor_ < bitstreamSize_) {
            uint8_t* outData = nullptr;
            int outSize = 0;
            const int chunk = static_cast<int>(std::min<size_t>(bitstreamSize_ - cursor_, 65536u));
            const int consumed = av_parser_parse2(
                parser_, ctx_, &outData, &outSize,
                bitstream_.data() + cursor_, chunk,
                AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
            if (consumed < 0 || (consumed == 0 && outSize == 0)) return false;
            cursor_ += static_cast<size_t>(consumed);

            if (outSize > 0 && outData) {
                if (!sendOrQueue(outData, outSize, sendErrors)) return false;
            }
            continue;
        }

        // 3. Flush the final trailing access unit from the parser once per loop.
        if (!parserFlushed_) {
            parserFlushed_ = true;
            uint8_t* outData = nullptr;
            int outSize = 0;
            av_parser_parse2(parser_, ctx_, &outData, &outSize,
                             nullptr, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
            if (outSize > 0 && outData) {
                if (!sendOrQueue(outData, outSize, sendErrors)) return false;
                continue;
            }
        }

        // 4. Drain any remaining buffered pictures before wrapping to byte 0.
        if (!draining_) {
            draining_ = true;
            avcodec_send_packet(ctx_, nullptr);
            continue;
        }

        // Decoder drained without yielding EOF (e.g. truncated stream): wrap once.
        if (wraps >= 1) return false;
        ++wraps;
        ++loopCount_;
        avcodec_flush_buffers(ctx_);
        if (!resetParser()) return false;
        cursor_ = 0;
        pendingPacketSize_ = 0;
        parserFlushed_ = false;
        draining_ = false;
    }
    return false;
}

bool H264LoopPlayer::advance(uint64_t nowMs, xc::ui::Image& out) {
    if (!haveFirstFrame_) return false;

    if (!deliveredFirst_) {
        out = std::move(firstFrame_);
        firstFrame_ = {};
        deliveredFirst_ = true;
        paused_ = false;
        haveLastStep_ = true;
        lastStepMs_ = nowMs;
        return out.w > 0 && out.h > 0;
    }

    if (paused_ || !haveLastStep_ || nowMs <= lastStepMs_) {
        paused_ = false;
        haveLastStep_ = true;
        lastStepMs_ = nowMs;
        return out.w > 0 && out.h > 0;
    }

    const uint64_t intervalMs = static_cast<uint64_t>(std::max(33.0, std::round(1000.0 / fps_)));
    const uint64_t elapsed = nowMs - lastStepMs_;
    if (elapsed < intervalMs) {
        return out.w > 0 && out.h > 0;
    }

    // Pace to at most 1 decode per UI frame so slow CPUs skip smoothly instead
    // of falling into a decode backlog spiral. On runtime decode failure, return
    // false so OnboardingAnimator can fall back cleanly to procedural animation.
    if (!decodeNextFrame(out)) {
        return false;
    }
    if (elapsed <= intervalMs * 2u) {
        lastStepMs_ += intervalMs;
    } else {
        lastStepMs_ = nowMs;
    }
    return out.w > 0 && out.h > 0;
}

void H264LoopPlayer::onPause() { paused_ = true; }

void H264LoopPlayer::release() {
    if (parser_) {
        av_parser_close(parser_);
        parser_ = nullptr;
    }
    if (ctx_) {
        avcodec_free_context(&ctx_);
        ctx_ = nullptr;
    }
    if (frame_) {
        av_frame_free(&frame_);
        frame_ = nullptr;
    }
    if (packet_) {
        av_packet_free(&packet_);
        packet_ = nullptr;
    }
    std::vector<uint8_t>().swap(bitstream_);
    std::vector<uint8_t>().swap(pendingPacket_);
    bitstreamSize_ = 0;
    pendingPacketSize_ = 0;
    firstFrame_ = {};
    cursor_ = 0;
    parserFlushed_ = false;
    draining_ = false;
    haveFirstFrame_ = false;
    deliveredFirst_ = false;
    paused_ = false;
    haveLastStep_ = false;
    lastStepMs_ = 0;
    width_ = 0;
    height_ = 0;
    decodedFrames_ = 0;
    loopCount_ = 0;
}

void registerOnboardingH264VideoFactory() {
    xc::ui::setOnboardingVideoFactory(
        [](const std::string& path, double targetFps) -> std::unique_ptr<xc::ui::LoopVideoSource> {
            auto player = std::make_unique<H264LoopPlayer>();
            if (!player->openFile(path, targetFps)) return nullptr;
            return player;
        });
}

}  // namespace xc::media
