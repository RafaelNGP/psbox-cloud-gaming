// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "test_harness.h"

#include "app/auto_deband.h"
#include "app/crash_guard.h"
#include "app/gyro_calibration.h"
#include "app/library.h"
#include "app/report.h"
#include "app/settings.h"
#include "app/settings_manager.h"
#include "app/shell.h"
#include "app/stream_player.h"
#include "app/update_check.h"
#include "app/updater.h"
#include "app/web_server.h"
#include "media/ps4_hwdec_policy.h"
#include "auth/account_seal.h"
#include "auth/auth_manager.h"
#include "auth/msa.h"
#include "auth/xbox_live.h"
#include "display/display.h"
#include "display/gpu.h"
#include "display/overlay_pool.h"
#include "ui/canvas.h"
#include "input/controller.h"
#include "input/gyro.h"
#include "input/kbm.h"
#include "input/keyboard_nav.h"
#include "input/pad_map.h"
#include "input/pad_usb.h"
#include "input/pad_usb_hid.h"
#include "input/sdl_mapping.h"
#include "input/tuning.h"
#include "input/usb_xray.h"
#include "media/audio_encoder.h"
#include "media/audio_in.h"
#include "media/audio_in_common.h"
#include "display/ps4_video_filter.h"
#include "media/audio_out.h"
#include "media/audio_out_common.h"
#include "media/audio_queue.h"
#include "media/decoder.h"
#include "media/h264_loop_player.h"
#include "media/hw_decoder.h"
#include "media/loft_music.h"
#include "net/http.h"
#include "net/socket.h"
#include "platform/handheld.h"
#include "platform/platform.h"
#include "platform/toasts.h"
#include "stream/h264_receiver.h"
#include "stream/input_packet.h"
#include "stream/stream_session.h"
#include "trophy/trophy_backend.h"
#include "trophy/trophy_registry.h"
#include "trophy/trophy_sync.h"
#include "ui/accent_color.h"
#include "ui/app_ui.h"
#include "ui/app_ui_internal.h"
#include "ui/cloud_time.h"
#include "ui/image_cache.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "ui/stream_menu.h"
#include "ui/strings.h"
#include "ui/touch_pad_overlay.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"
#include "xcloud/achievements.h"
#include "xcloud/catalog.h"
#include "xcloud/gssv.h"
#include "xcloud/prices.h"
#include "xcloud/purchase.h"
#include "xcloud/regions.h"
#include "xcloud/titlehub.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif

using namespace xc;

static void testAutoDeband() {
    using xc::app::debandForMbps;
    CHECK(debandForMbps(0.3, 1) == -1);  // starting or standing still: no measure
    CHECK(debandForMbps(3, 0) == 2 && debandForMbps(7, 0) == 1 && debandForMbps(12, 0) == 1);
    // A 1 Mbps margin each way: near a limit the level in use stays.
    CHECK(debandForMbps(5.5, 2) == 2 && debandForMbps(4.5, 1) == 1 && debandForMbps(10.5, 1) == 1);
    CHECK(debandForMbps(9.5, 0) == 1 && debandForMbps(6.5, 2) == 1);

    xc::app::AutoDeband a;
    CHECK(a.level() == 1);
    int changedAt = 0;
    for (int s = 1; s <= 10 && !changedAt; ++s)
        if (a.update(1.5)) changedAt = s;
    CHECK(changedAt == 8);  // the first 5 s ignored, then 3 s in a row
    CHECK(a.level() == 2);
    // A one-second spike doesn't count; 3 s of a high bitrate do.
    CHECK(!a.update(20) && !a.update(1.5) && !a.update(20) && !a.update(20));
    CHECK(a.update(20) && a.level() == 1);
    CHECK(!a.update(0.2) && a.level() == 1);  // no measure: kept
    a.reset();
    CHECK(a.level() == 1);
    for (int s = 1; s <= 5; ++s) CHECK(!a.update(1.0));  // a new stream: the first 5 s again
}

static void testAudioEncoder() {
    xc::media::AudioEncoder enc;
    CHECK(enc.init(24000));
    CHECK(xc::media::AudioEncoder::kFrameSize == 960);

    // 960 samples of 440 Hz tone
    std::vector<int16_t> pcm(960);
    for (size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] = static_cast<int16_t>(10000.0 * std::sin(2.0 * M_PI * 440.0 * i / 48000.0));
    }
    for (int frame = 0; frame < 10; ++frame) {
        std::vector<uint8_t> opus;
        CHECK(enc.encode(pcm.data(), pcm.size(), opus));
        CHECK(!opus.empty());
        CHECK(opus.size() > 5 && opus.size() < 1000);
    }
}

// A burst of loss: a frame lost for good, then a frame with a hole of its
// own, then a complete key frame. The receiver must resume at that key frame
// (it used to stop at the frame with the hole: a freeze of seconds).
// The wait for a retransmission follows the round trip: none known keeps
// the default; a slow connection gets time for a NACK and a second try.

static void testAudioDecoderEmptyPacket() {
    xc::media::AudioEncoder enc;
    xc::media::AudioDecoder dec;
    CHECK(enc.init(24000));
    CHECK(dec.init());
    std::vector<int16_t> pcm(960);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = static_cast<int16_t>(8000.0 * std::sin(i * 0.05));
    std::vector<uint8_t> opus;
    std::vector<float> out;
    CHECK(enc.encode(pcm.data(), pcm.size(), opus));
    CHECK(dec.decode(opus.data(), opus.size(), out));
    CHECK(!dec.decode(nullptr, 0, out));
    out.clear();
    CHECK(enc.encode(pcm.data(), pcm.size(), opus));
    CHECK(dec.decode(opus.data(), opus.size(), out));
    CHECK(!out.empty());
}

static void testAudioDecoderPlc() {
    xc::media::AudioEncoder enc;
    xc::media::AudioDecoder dec;
    CHECK(enc.init(24000));
    CHECK(dec.init());

    // 1. Concealment without history produces silence (zeros)
    std::vector<float> pcm;
    dec.conceal(pcm, 960);
    CHECK(pcm.size() == 960 * 2);
    for (float sample : pcm) {
        CHECK(sample == 0.0f);
    }

    // 2. Decode a known tone
    std::vector<int16_t> tone(960);
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = static_cast<int16_t>(10000.0 * std::sin(i * 0.1));
    std::vector<uint8_t> opus;
    CHECK(enc.encode(tone.data(), tone.size(), opus));
    pcm.clear();
    CHECK(dec.decode(opus.data(), opus.size(), pcm));
    CHECK(pcm.size() == 960 * 2);

    // 3. Concealment after valid frame extrapolates non-zero samples
    std::vector<float> concealed1;
    dec.conceal(concealed1, 960);
    CHECK(concealed1.size() == 960 * 2);
    bool nonZero = false;
    for (float sample : concealed1) {
        if (std::abs(sample) > 0.001f) nonZero = true;
    }
    CHECK(nonZero);

    // 4. Consecutive concealments decay amplitude
    std::vector<float> concealed2;
    dec.conceal(concealed2, 960);
    CHECK(concealed2.size() == 960 * 2);
    float max1 = 0.0f, max2 = 0.0f;
    for (float s : concealed1) max1 = std::max(max1, std::abs(s));
    for (float s : concealed2) max2 = std::max(max2, std::abs(s));
    CHECK(max2 < max1);

    // 5. Subsequent decode applies smooth ramp-in
    pcm.clear();
    CHECK(dec.decode(opus.data(), opus.size(), pcm));
    CHECK(pcm.size() == 960 * 2);
    CHECK(pcm[0] == 0.0f && pcm[1] == 0.0f);  // Ramped from 0 at sample 0

    // 6. Reset PLC clears history
    dec.resetPlc();
    pcm.clear();
    dec.conceal(pcm, 960);
    CHECK(pcm.size() == 960 * 2);
    for (float sample : pcm) {
        CHECK(sample == 0.0f);
    }
}

static void testAudioGapLossConcealment() {
    constexpr uint32_t kOpusFrameSamples = 960;
    auto detectLoss = [](uint32_t lastTs, uint32_t newTs) -> int {
        int32_t diff = static_cast<int32_t>(newTs - lastTs);
        if (diff <= 0) return -1; // duplicate or late out-of-order
        if (diff > static_cast<int32_t>(kOpusFrameSamples) && diff <= static_cast<int32_t>(kOpusFrameSamples * 6)) {
            return static_cast<int>((static_cast<uint32_t>(diff) + kOpusFrameSamples / 2) / kOpusFrameSamples - 1);
        }
        return 0; // normal step or huge stall
    };

    CHECK(detectLoss(1000, 1960) == 0);   // in-order 20ms step
    CHECK(detectLoss(1960, 1960) == -1);  // duplicate packet
    CHECK(detectLoss(2920, 1960) == -1);  // late packet from past
    CHECK(detectLoss(1000, 2920) == 1);   // 1 lost packet
    CHECK(detectLoss(1000, 3880) == 2);   // 2 lost packets
    CHECK(detectLoss(1000, 6760) == 5);   // 5 lost packets
    CHECK(detectLoss(1000, 100000) == 0); // huge stall: resync without concealing 100 frames
}

// Native mouse and keyboard reports: header, counts and fields.

static void testVideoDecoder() {
    media::VideoDecoder dec;
    CHECK(dec.init(1, false));
    CHECK(!dec.isHardware());
    CHECK(dec.hwPixFmt() == -1);
    CHECK(dec.needsKeyframe());

    media::Picture pic;
    CHECK(!dec.decode(nullptr, 0, pic));
    CHECK(!dec.decode(nullptr, 100, pic));
    uint8_t garbage[16] = {0, 0, 0, 1, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(!dec.decode(garbage, 0, pic));
    CHECK(!dec.decode(garbage, sizeof garbage, pic));
    CHECK(dec.needsKeyframe());

    // Hardware init preference test (probes VA-API / Vulkan Video / D3D11VA and
    // gracefully falls back to software when unavailable or unsupported).
    media::VideoDecoder hwDec;
    CHECK(hwDec.init(1, true));
    if (!hwDec.isHardware()) {
        CHECK(hwDec.hwPixFmt() == -1);
    } else {
        CHECK(hwDec.hwPixFmt() >= 0);
    }

    // splitAccessUnits tests
    std::vector<uint8_t> stream = {0, 0, 0, 1, 9, 0x10, 0, 0, 0, 1, 7, 0x42, 0, 0, 0, 1, 8, 0xCE, 0, 0, 0, 1, 5, 0x88};
    auto aus = media::splitAccessUnits(stream.data(), stream.size());
    CHECK(!aus.empty());

    // H264 Slice QP Bitstream Parser tests
    media::H264BitstreamParser parser;
    CHECK(parser.parseAccessUnitQp(nullptr, 0) < 0);
    CHECK(parser.parseAccessUnitQp(garbage, sizeof garbage) < 0);

    // Real Annex-B Keyframe AU (SPS + PPS + IDR Slice)
    // SPS: 1280x720 Baseline, poc_type 2
    // PPS: id 0, pic_init_qp_minus26 = -3
    // IDR slice: delta = +4 -> QP = 26 - 3 + 4 = 27
    std::vector<uint8_t> keyframeAu = {
        0, 0, 0, 1, 0x67, 0x42, 0xc0, 0x1f, 0xd9, 0x80, 0x50, 0x05, 0xbb, 0x01, 0x10, 0x00, 0x00, 0x03, 0x00, 0x10, 0x00, 0x00, 0x03, 0x03, 0xc0, 0xf1, 0x83, 0x26, 0x80,
        0, 0, 0, 1, 0x68, 0xc9, 0x60, 0xf2, 0xc8,
        0, 0, 0, 1, 0x65, 0x88, 0x84, 0x11, 0xfc, 0x9c, 0x4e, 0x4f, 0x77, 0x8e, 0xa0, 0xc2, 0x00, 0x02, 0x02, 0xbe, 0x15, 0xa8, 0xb5, 0x9e, 0xf7, 0x1f, 0x7c, 0x98, 0x0f, 0xb3, 0x9c, 0x48, 0x2f, 0x6c, 0x66, 0xfb
    };

    double idrQp = parser.parseAccessUnitQp(keyframeAu.data(), keyframeAu.size());
    CHECK(idrQp == 27.0);

    // Verify SPS and PPS states cached in parser
    const auto* sps = parser.getSps(0);
    CHECK(sps != nullptr);
    CHECK(sps->valid);
    CHECK(sps->profileIdc == 66);
    CHECK(sps->levelIdc == 31);
    CHECK(sps->codedWidth == 1280 && sps->codedHeight == 720);
    CHECK(sps->picOrderCntType == 2);
    CHECK(sps->frameMbsOnly);

    // Real Xbox Series X xhome 1440p60 Main Level 5.1 SPS (2560x1440, 1 ref frame)
    {
        media::H264BitstreamParser p1440;
        const uint8_t sps1440[] = {
            0x4d, 0x00, 0x33, 0x91, 0xa0, 0x0a, 0x00, 0x2d, 0x68, 0x40, 0x00,
            0x00, 0xfa, 0x40, 0x00, 0x75, 0x30, 0x23, 0x68, 0x22, 0x11, 0xa8
        };
        CHECK(p1440.parseSps(sps1440, sizeof sps1440));
        const auto* s1440 = p1440.lastSps();
        CHECK(s1440 != nullptr && s1440->valid);
        CHECK(s1440->profileIdc == 77);
        CHECK(s1440->levelIdc == 51);
        CHECK(s1440->maxNumRefFrames == 1);
        CHECK(s1440->codedWidth == 2560 && s1440->codedHeight == 1440);
    }

    const auto* pps = parser.getPps(0);
    CHECK(pps != nullptr);
    CHECK(pps->valid);
    CHECK(pps->picInitQpMinus26 == -3);

    // Real P-frame AU referencing PPS 0 (without repeating SPS/PPS in packet)
    // P-slice: delta = +5 -> QP = 26 - 3 + 5 = 28
    std::vector<uint8_t> pFrameAu = {
        0, 0, 0, 1, 0x41, 0x9a, 0x38, 0x2b, 0xbd, 0x98, 0xa1, 0xe8, 0xb0, 0xe3, 0xf2, 0xf9, 0x84, 0x53, 0xcf, 0xe9, 0x5f, 0x2f, 0xe1, 0x3e, 0xd2, 0xbc, 0x21, 0x54, 0x76, 0x97, 0xa2, 0xb5, 0x74, 0x47, 0xfa, 0x2d
    };

    double pQp = parser.parseAccessUnitQp(pFrameAu.data(), pFrameAu.size());
    CHECK(pQp == 28.0);

    // VideoDecoder integration test: lastQp() is updated on parse
    media::VideoDecoder testDec;
    CHECK(testDec.init(1, false));
    CHECK(testDec.lastQp() == -1.0);
    double decIdrQp = testDec.parseAccessUnitQp(keyframeAu.data(), keyframeAu.size());
    CHECK(decIdrQp == 27.0);
    double decPQp = testDec.parseAccessUnitQp(pFrameAu.data(), pFrameAu.size());
    CHECK(decPQp == 28.0);
}

static void testDrawNv12() {
    // Boundary and parameter checks
    CHECK(!display::drawNv12(nullptr, nullptr, 0, 0, 0, 0, false));
    CHECK(!display::drawNv12(nullptr, nullptr, 1920, 1920, 1920, 1080, false));
    uint8_t dummy[16] = {};
    CHECK(!display::drawNv12(dummy, dummy, 10, 10, -1, 1080, false));
    CHECK(!display::drawNv12(dummy, dummy, 10, 10, 1920, -1, false));
    CHECK(!display::drawNv12(dummy, dummy, 100, 100, 1920, 1080, false));  // stride < width

    // Valid dummy frame in null display backend
    std::vector<uint8_t> y(1920 * 1080, 128);
    std::vector<uint8_t> uv(1920 * 540, 128);
    CHECK(display::drawNv12(y.data(), uv.data(), 1920, 1920, 1920, 1080, false));
}

// --- M1 input / audio backends (pure parts, null backends) ----------------

// The audio queue: bounded at ~250 ms (cut back to 140 ms, oldest first),
// silence past its end, the volume, and what the periodic log counts.

static void testAudioQueueLatency() {
    media::AudioQueue q;
    q.open();
    CHECK(q.takeLowWater() == SIZE_MAX && q.takeUnderruns() == 0);
    std::vector<float> out(512);
    q.pull(out.data(), 256);  // before any sound: not a dry pull
    CHECK(q.takeUnderruns() == 0);
    std::vector<float> tone(4800 * 2, 0.5f);  // 100 ms, constant
    q.push(tone.data(), 4800);
    q.pull(out.data(), 256);
    q.pull(out.data(), 256);
    CHECK(q.takeLowWater() == 4800 - 256);  // the lowest seen at a pull
    CHECK(q.takeLowWater() == SIZE_MAX);
    const size_t before = q.queuedFrames();
    CHECK(q.cutAhead(960));
    CHECK(q.queuedFrames() == before - 960);
    // Both sides of the cut were 0.5: the crossfade keeps it 0.5, no click.
    std::vector<float> rest(before * 2);
    q.pull(rest.data(), q.queuedFrames());
    bool flat = true;
    for (size_t i = 0; i < (before - 960) * 2; ++i) flat &= std::abs(rest[i] - 0.5f) < 1e-4f;
    CHECK(flat);
    CHECK(!q.cutAhead(960));  // nothing queued
    q.pull(out.data(), 256);  // dry, after sound
    CHECK(q.takeUnderruns() == 1);
    q.clear();
    q.pull(out.data(), 256);
    CHECK(q.takeUnderruns() == 0);  // cleared: not started again

    // A refill level: after running dry the sound waits for 40 ms queued.
    q.setRefill(1920);
    q.push(tone.data(), 300);  // 6 ms: plays out, then dry
    q.pull(out.data(), 256);
    q.pull(out.data(), 256);   // dry: refilling (one event, not one per grain)
    CHECK(q.takeUnderruns() == 1);
    q.push(tone.data(), 960);  // 20 ms: under the level, still silent
    q.pull(out.data(), 256);
    CHECK(out[100] == 0.0f && q.queuedFrames() == 960 && q.takeUnderruns() == 0);
    q.push(tone.data(), 1200);  // 45 ms queued: resumes, ramping in
    q.pull(out.data(), 256);
    CHECK(out[0] == 0.0f && std::abs(out[400] - 0.5f) < 1e-4f && q.queuedFrames() == 2160 - 256);
}

static void testAudioQueue() {
    media::AudioQueue q;
    std::vector<float> in(48 * 2 * 10, 0.25f);  // 10 ms
    q.push(in.data(), 480);
    CHECK(q.queuedFrames() == 0);  // closed: ignored
    q.open();
    for (int i = 0; i < 24; ++i) q.push(in.data(), 480);  // 240 ms: under the bound
    CHECK(q.queuedFrames() == 11520 && q.stats().trimmed == 0);
    q.push(in.data(), 480);  // 250 ms
    q.push(in.data(), 480);  // 260 ms: past 250, back to 140
    CHECK(q.queuedFrames() == media::AudioQueue::kTrimTo && q.stats().trimmed == 12480 - 6720);
    // The oldest go first: mark the newest frame and find it last.
    float mark[2] = {0.5f, -0.5f};
    q.push(mark, 1);
    std::vector<float> out(6721 * 2);
    q.pull(out.data(), 6721);
    CHECK(out[6720 * 2] == 0.5f && out[6720 * 2 + 1] == -0.5f && out[100 * 2] == 0.25f);
    CHECK(q.queuedFrames() == 0);
    q.pull(out.data(), 256);  // empty: silence, counted
    CHECK(out[0] == 0.0f && out[511] == 0.0f);
    media::AudioQueue::Stats st = q.stats();
    CHECK(st.pulls == 2 && st.empty == 1 && st.frames == 6721 + 256 && st.depthMax == 6721);
    // Volume: clamped to 0..2, applied and clipped at full scale.
    q.setVolume(5.0f);
    CHECK(q.volume() == 2.0f);
    float loud[4] = {0.75f, -0.25f, 0.1f, -0.9f};
    q.push(loud, 2);
    q.pull(out.data(), 2);
    CHECK(out[0] == 1.0f && out[1] == -0.5f && std::abs(out[2] - 0.2f) < 1e-6f && out[3] == -1.0f);
    q.setVolume(-1.0f);
    CHECK(q.volume() == 0.0f);
    q.setVolume(1.0f);
    // ~10 s of sound pulled (480000 frames): logged, and the counts start
    // again. 6979 frames so far, so the 1848th grain of 256 crosses it.
    for (int i = 0; i < 1875; ++i) q.pull(out.data(), 256);
    CHECK(q.stats().pulls == 27 && q.stats().frames == 27 * 256 && q.stats().trimmed == 0);
    q.close();
    q.push(loud, 2);
    CHECK(q.queuedFrames() == 0);
}

// The microphone's pipeline: gain (clipped), mute, the meter, 20 ms frames.

static void testMicPipeline() {
    media::MicPipeline mic;
    std::atomic<float> level{0.0f};
    std::vector<std::vector<int16_t>> frames;
    media::AudioIn::AudioCallback cb = [&](const int16_t* pcm, size_t n) { frames.emplace_back(pcm, pcm + n); };
    std::vector<int16_t> grain(media::MicPipeline::kGrain, 1000);
    for (int i = 0; i < 3; ++i) mic.process(grain.data(), grain.size(), false, 1.0f, level, cb);
    CHECK(frames.empty() && level.load() > 0.3f);  // 768 samples: not a frame yet
    mic.process(grain.data(), grain.size(), false, 1.0f, level, cb);
    CHECK(frames.size() == 1 && frames[0].size() == media::AudioIn::kFrameSize && frames[0][959] == 1000);
    std::vector<int16_t> loud(media::MicPipeline::kGrain, 30000);
    mic.process(loud.data(), loud.size(), false, 1.5f, level, cb);
    CHECK(loud[0] == 32767 && level.load() == 1.0f);  // clipped at full scale
    std::vector<int16_t> half(media::MicPipeline::kGrain, 1000);
    mic.process(half.data(), half.size(), false, 0.5f, level, cb);
    CHECK(half[0] == 500);
    // Muted: immediate zeroing of level meter and suppression of frames
    mic.process(grain.data(), grain.size(), true, 1.0f, level, cb);
    CHECK(level.load() == 0.0f);
    CHECK(frames.size() == 1);  // No frames dispatched while muted
    mic.process(grain.data(), grain.size(), true, 1.0f, level, cb);
    CHECK(frames.size() == 1);  // Still no frames dispatched while muted
    // Unmuted: resumes fresh accumulation
    mic.process(grain.data(), grain.size(), false, 1.0f, level, cb);
    CHECK(level.load() > 0.0f);
    CHECK(frames.size() == 1);
}

// The DualSense's trigger effects through SDL: the bytes for off, feedback
// (resistance) and vibration, and where each trigger's block sits.

static void testVoiceRouting() {
    // Default should be 0 (All Audio to TV / Main)
    media::audioSetVoiceRouting(0);
    CHECK(media::audioVoiceRouting() == 0);

    // Test routing switching: 1 = Pad Voice / Speaker
    media::audioSetVoiceRouting(1);
    CHECK(media::audioVoiceRouting() == 1);

    // Values > 1 clamp to 1, < 0 clamp to 0
    media::audioSetVoiceRouting(5);
    CHECK(media::audioVoiceRouting() == 1);

    media::audioSetVoiceRouting(-1);
    CHECK(media::audioVoiceRouting() == 0);

    // Test Settings JSON persistence
    std::string testPath = "/tmp/xcloud-tests-voice.json";
    app::Settings s;
    s.voiceRouting = 1;
    CHECK(s.save(testPath));

    app::Settings loaded;
    CHECK(loaded.load(testPath));
    CHECK(loaded.voiceRouting == 1);
    std::remove(testPath.c_str());

    // Test playVoiceAudio fallback on platforms without pad speaker
    std::vector<float> samplePcm(480 * 2, 0.1f);
    CHECK(media::playVoiceAudio(samplePcm.data(), 480));

    // Test SettingsChoice round-trip
    app::Settings st;
    st.voiceRouting = 1;
    ui::SettingsChoice ch = ui::choiceFromSettings(st);
    CHECK(ch.voiceRouting == 1);
    ch.voiceRouting = 0;
    ui::applyChoice(ch, st);
    CHECK(st.voiceRouting == 0);
}

static void testAudioToHaptics() {
    media::AudioToHaptics filter;
    filter.init(48000.0f, 120.0f);

    // 1. Frequency response: 50 Hz sine wave (sub-bass in passband)
    constexpr size_t kSamples = 960; // 20 ms
    std::vector<float> sine50(kSamples * 2);
    for (size_t i = 0; i < kSamples; ++i) {
        float s = std::sin(2.0f * 3.14159265f * 50.0f * i / 48000.0f);
        sine50[i * 2] = s;
        sine50[i * 2 + 1] = s;
    }
    float energyPass = 0.0f;
    for (size_t i = 0; i < kSamples; ++i) {
        float filtered = filter.processSample(sine50[i * 2]);
        if (i >= 480) energyPass += filtered * filtered;
    }
    energyPass /= 480.0f;
    CHECK(energyPass > 0.35f); // High passband transmission

    // 2. Frequency response: 1000 Hz sine wave (treble in stopband)
    filter.reset();
    std::vector<float> sine1000(kSamples * 2);
    for (size_t i = 0; i < kSamples; ++i) {
        float s = std::sin(2.0f * 3.14159265f * 1000.0f * i / 48000.0f);
        sine1000[i * 2] = s;
        sine1000[i * 2 + 1] = s;
    }
    float energyStop = 0.0f;
    for (size_t i = 0; i < kSamples; ++i) {
        float filtered = filter.processSample(sine1000[i * 2]);
        if (i >= 480) energyStop += filtered * filtered;
    }
    energyStop /= 480.0f;
    CHECK(energyStop < 0.005f); // > 20 dB strong high-frequency attenuation

    // 3. Envelope decay (~100 ms decay test)
    filter.reset();
    constexpr size_t kBurstSamples = 2400; // 50 ms of 50 Hz sub-bass burst
    std::vector<float> burst(kBurstSamples * 2);
    for (size_t i = 0; i < kBurstSamples; ++i) {
        float s = std::sin(2.0f * 3.14159265f * 50.0f * i / 48000.0f);
        burst[i * 2] = s;
        burst[i * 2 + 1] = s;
    }
    filter.process(burst.data(), kBurstSamples, 2);
    float envPeak = filter.envelope();
    CHECK(envPeak > 0.0f);
    std::vector<float> silence(4800 * 2, 0.0f); // 100 ms of silence
    filter.process(silence.data(), 4800, 2);
    float envDecayed = filter.envelope();
    CHECK(envDecayed < envPeak * 0.40f); // Decayed significantly over ~100 ms

    // 4. Sensitivity levels & kick activation
    media::setAudioHapticsLevel(0);
    CHECK(media::audioHapticsLevel() == 0);
    CHECK(!input::audioHapticsEnabled());

    media::setAudioHapticsLevel(2); // Medium
    CHECK(media::audioHapticsLevel() == 2);
    CHECK(input::audioHapticsEnabled());

    // 5. Settings and GameProfile serialization roundtrip
    app::Settings s;
    s.audioHaptics = 3; // Alto
    app::GameProfile gp = s.defaultProfile();
    CHECK(gp.audioHaptics == 3);
    gp.audioHaptics = 1; // Baixo
    s.perGame["TEST_GAME"] = gp;

    std::string testPath = "/tmp/test_haptics_settings.json";
    CHECK(s.save(testPath));

    app::Settings sLoaded;
    CHECK(sLoaded.load(testPath));
    CHECK(sLoaded.audioHaptics == 3);
    CHECK(sLoaded.perGame["TEST_GAME"].audioHaptics == 1);
    ::unlink(testPath.c_str());
}

static void testPs4VideoPipelineAndSse2Converter() {
    using namespace xc;
    // 1. HwDecoder::Picture default state including pending flag
    media::HwDecoder::Picture hp;
    CHECK(!hp.error);
    CHECK(!hp.pending);
    CHECK(hp.data == nullptr);

    // 1b. Verify PS4 HW decoder ring buffer slot progression during decode and flush
    constexpr size_t kOutputSlots = 6;
    auto simulateSlotAdvance = [](size_t currentSlot, bool decodeAccepted, bool needsFlush, bool flushAccepted) -> size_t {
        size_t slot = currentSlot;
        size_t outSlotUsed = slot;
        if (decodeAccepted) {
            slot = (outSlotUsed + 1) % kOutputSlots;
        }
        if (needsFlush) {
            size_t flushSlot = slot;
            if (flushAccepted) {
                slot = (flushSlot + 1) % kOutputSlots;
            }
        }
        return slot;
    };
    // Case A: decode accepted buffer, valid frame immediately (no flush needed) -> advances 1
    CHECK(simulateSlotAdvance(0, true, false, false) == 1);
    // Case B: decode accepted buffer, !valid -> flush accepts next slot -> advances 2
    CHECK(simulateSlotAdvance(0, true, true, true) == 2);
    // Case C: decode accepted buffer, !valid -> flush flushes without accepting new buffer -> advances 1
    CHECK(simulateSlotAdvance(0, true, true, false) == 1);
    // Case D: decode did not accept buffer, !valid -> flush accepts buffer -> advances 1
    CHECK(simulateSlotAdvance(0, false, true, true) == 1);
    // Case E: neither accepts buffer -> advances 0
    CHECK(simulateSlotAdvance(0, false, true, false) == 0);
    // Case F: wrap-around at ring boundary (slot 5 + 2 -> slot 1)
    CHECK(simulateSlotAdvance(5, true, true, true) == 1);

    // 2. ImageCache::stop() idempotency (called in coreShutdown before destructor)
    {
        ui::ImageCache cache([] {}, 4u << 20);
        cache.stop();
        cache.stop();
    }

#if defined(__x86_64__) || defined(_M_X64)
    // 3. Verify 8-pixel 16-bit SSE2 BT.709 Limited Range kernel and 3/2 (720p->1080p) shuffle
    auto colorRgbEightTest = [](__m128i y16, __m128i u16, __m128i v16, __m128i& p_lo, __m128i& p_hi) {
        const __m128i y_bias = _mm_set1_epi16(16);
        const __m128i uv_bias = _mm_set1_epi16(128);
        const __m128i zero16 = _mm_setzero_si128();
        const __m128i round = _mm_set1_epi32(128);
        const __m128i k_y_r  = _mm_set1_epi32((403 << 16) | (298 & 0xFFFF));
        const __m128i k_y_b  = _mm_set1_epi32((541 << 16) | (298 & 0xFFFF));
        const __m128i k_y_gu = _mm_set1_epi32(((-55 & 0xFFFF) << 16) | (298 & 0xFFFF));
        const __m128i k_gv_0 = _mm_set1_epi32(-137 & 0xFFFF);
        const __m128i alpha  = _mm_set1_epi16(static_cast<short>(0xFF00));

        __m128i c = _mm_max_epi16(_mm_sub_epi16(y16, y_bias), zero16);
        __m128i d = _mm_sub_epi16(u16, uv_bias);
        __m128i e = _mm_sub_epi16(v16, uv_bias);

        __m128i ce_lo = _mm_unpacklo_epi16(c, e);
        __m128i ce_hi = _mm_unpackhi_epi16(c, e);
        __m128i cd_lo = _mm_unpacklo_epi16(c, d);
        __m128i cd_hi = _mm_unpackhi_epi16(c, d);
        __m128i e0_lo = _mm_unpacklo_epi16(e, zero16);
        __m128i e0_hi = _mm_unpackhi_epi16(e, zero16);

        __m128i r_lo = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(ce_lo, k_y_r), round), 8);
        __m128i r_hi = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(ce_hi, k_y_r), round), 8);

        __m128i g_lo = _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(cd_lo, k_y_gu), _mm_madd_epi16(e0_lo, k_gv_0)), round), 8);
        __m128i g_hi = _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(cd_hi, k_y_gu), _mm_madd_epi16(e0_hi, k_gv_0)), round), 8);

        __m128i b_lo = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(cd_lo, k_y_b), round), 8);
        __m128i b_hi = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(cd_hi, k_y_b), round), 8);

        __m128i r16 = _mm_packs_epi32(r_lo, r_hi);
        __m128i g16 = _mm_packs_epi32(g_lo, g_hi);
        __m128i b16 = _mm_packs_epi32(b_lo, b_hi);

        __m128i r8 = _mm_packus_epi16(r16, r16);
        __m128i g8 = _mm_packus_epi16(g16, g16);
        __m128i b8 = _mm_packus_epi16(b16, b16);

        __m128i rg = _mm_unpacklo_epi8(r8, g8);
        __m128i ba = _mm_or_si128(_mm_unpacklo_epi8(b8, zero16), alpha);
        p_lo = _mm_unpacklo_epi16(rg, ba);
        p_hi = _mm_unpackhi_epi16(rg, ba);
    };

    // Test boundary Y values: Y=0 (sub-black), Y=16 (black), Y=235 (white), Y=255 (super-white) with neutral UV=128
    __m128i y16 = _mm_setr_epi16(0, 16, 235, 255, 16, 235, 0, 255);
    __m128i u16 = _mm_set1_epi16(128);
    __m128i v16 = _mm_set1_epi16(128);
    __m128i p_lo, p_hi;
    colorRgbEightTest(y16, u16, v16, p_lo, p_hi);
    alignas(16) uint32_t px[8] = {};
    _mm_store_si128(reinterpret_cast<__m128i*>(px), p_lo);
    _mm_store_si128(reinterpret_cast<__m128i*>(px + 4), p_hi);
    CHECK(px[0] == 0xFF000000u); // Y=0 clamped to black
    CHECK(px[1] == 0xFF000000u); // Y=16 -> black
    CHECK(px[2] == 0xFFFFFFFFu); // Y=235 -> white
    CHECK(px[3] == 0xFFFFFFFFu); // Y=255 clamped to white

    // Test 3/2 horizontal register shuffle ([0, 0, 1, 2], [2, 3, 4, 4], [5, 6, 6, 7])
    __m128i s_lo = _mm_setr_epi32(10, 20, 30, 40);
    __m128i s_hi = _mm_setr_epi32(50, 60, 70, 80);
    __m128i out0 = _mm_shuffle_epi32(s_lo, _MM_SHUFFLE(2, 1, 0, 0));
    __m128i p23  = _mm_srli_si128(s_lo, 8);
    __m128i p44  = _mm_shuffle_epi32(s_hi, _MM_SHUFFLE(0, 0, 0, 0));
    __m128i out1 = _mm_unpacklo_epi64(p23, p44);
    __m128i out2 = _mm_shuffle_epi32(s_hi, _MM_SHUFFLE(3, 2, 2, 1));
    alignas(16) uint32_t scaled[12] = {};
    _mm_store_si128(reinterpret_cast<__m128i*>(scaled + 0), out0);
    _mm_store_si128(reinterpret_cast<__m128i*>(scaled + 4), out1);
    _mm_store_si128(reinterpret_cast<__m128i*>(scaled + 8), out2);
    const uint32_t expected[12] = {10, 10, 20, 30, 30, 40, 50, 50, 60, 70, 70, 80};
    for (int i = 0; i < 12; ++i) {
        CHECK(scaled[i] == expected[i]);
    }

    // Test unpackNv12UvEight and red conversion (verifying V channel is preserved, not zeroed)
    auto unpackNv12UvEightTest = [](const uint8_t* uvPtr, __m128i& u16, __m128i& v16) {
        const __m128i mask_low = _mm_set1_epi16(0x00FF);
        __m128i uv_bytes = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(uvPtr));
        __m128i uv_dup = _mm_unpacklo_epi16(uv_bytes, uv_bytes);
        u16 = _mm_and_si128(uv_dup, mask_low);
        v16 = _mm_srli_epi16(uv_dup, 8);
    };

    alignas(16) const uint8_t sampleUv[8] = {10, 20, 30, 40, 50, 60, 70, 80};
    __m128i testU16, testV16;
    unpackNv12UvEightTest(sampleUv, testU16, testV16);
    alignas(16) uint16_t uArr[8] = {};
    alignas(16) uint16_t vArr[8] = {};
    _mm_store_si128(reinterpret_cast<__m128i*>(uArr), testU16);
    _mm_store_si128(reinterpret_cast<__m128i*>(vArr), testV16);
    const uint16_t expectedU[8] = {10, 10, 30, 30, 50, 50, 70, 70};
    const uint16_t expectedV[8] = {20, 20, 40, 40, 60, 60, 80, 80};
    for (int i = 0; i < 8; ++i) {
        CHECK(uArr[i] == expectedU[i]);
        CHECK(vArr[i] == expectedV[i]);
    }

    // Pure Red (BT.709): Y=54, U=100, V=239. Must convert to vibrant red (R > 200), not green/cyan (R=0)!
    alignas(16) const uint8_t redUv[8] = {100, 239, 100, 239, 100, 239, 100, 239};
    __m128i redY16 = _mm_set1_epi16(54);
    __m128i redU16, redV16, redP_lo, redP_hi;
    unpackNv12UvEightTest(redUv, redU16, redV16);
    colorRgbEightTest(redY16, redU16, redV16, redP_lo, redP_hi);
    alignas(16) uint32_t redPx[8] = {};
    _mm_store_si128(reinterpret_cast<__m128i*>(redPx), redP_lo);
    _mm_store_si128(reinterpret_cast<__m128i*>(redPx + 4), redP_hi);
    uint32_t rVal = redPx[0] & 0xFF;
    uint32_t gVal = (redPx[0] >> 8) & 0xFF;
    uint32_t bVal = (redPx[0] >> 16) & 0xFF;
    CHECK(rVal > 200);
    CHECK(gVal < 40);
    CHECK(bVal < 40);
#endif

    // 4. Verify per-flip ptime timestamp resolution & stale observation rejection after >1s stall
    auto resolveFlipShownUs = [](int64_t flipArg, uint64_t ptime, uint64_t nowUs, uint64_t procNowUs,
                                 int64_t subMarker, uint64_t subUs, uint64_t subProcUs) -> uint64_t {
        uint64_t shownUs = 0;
        if (subMarker == flipArg && subUs > 0) {
            if (ptime > 0 && ptime >= subProcUs && ptime <= procNowUs) {
                shownUs = subUs + (ptime - subProcUs);
            } else if (nowUs >= subUs && (nowUs - subUs) <= 50000ULL) {
                shownUs = nowUs;
            }
        }
        return shownUs;
    };
    // Case A: Flip submitted at t=100,000 us, flipped at ptime=108,333 us (+8.33ms), but observed 2.05s later
    // after a network stall (t=2,156,400 us). Must resolve to 108,333 us (8.33ms), NOT 2,156,400 us!
    CHECK(resolveFlipShownUs(42, 108333ULL, 2156400ULL, 2156400ULL, 42, 100000ULL, 100000ULL) == 108333ULL);
    // Case B: Emulator/invalid ptime (0) observed 2.05s later after a stall -> must be rejected (0), never 2,156,400 us!
    CHECK(resolveFlipShownUs(42, 0ULL, 2156400ULL, 2156400ULL, 42, 100000ULL, 100000ULL) == 0ULL);
    // Case C: Emulator/invalid ptime (0) observed promptly within 8ms -> accepted as nowUs
    CHECK(resolveFlipShownUs(42, 0ULL, 108000ULL, 108000ULL, 42, 100000ULL, 100000ULL) == 108000ULL);

    // 5. Verify 1080p coded height (1920x1088) framebuffer sizing covers full 1088 luma + 540 chroma rows
    const size_t minCoded1088 = static_cast<size_t>(1920) * 1088 * 3 / 2 + 64;
    const size_t underSized1080 = static_cast<size_t>(1920) * 1080 * 3 / 2;
    const size_t rawFrameSize = std::max<size_t>(underSized1080, minCoded1088);
    const size_t alignedFrameSize = (rawFrameSize + 0x4000 - 1) & ~(static_cast<size_t>(0x4000) - 1);
    const size_t requiredNv12OffsetEnd = static_cast<size_t>(1920) * 1088 + static_cast<size_t>(1920) * (1080 / 2);
    CHECK(alignedFrameSize >= requiredNv12OffsetEnd);

    // 6. Verify SWAR Canvas::gradientV and opaque Canvas::drawImage alpha blending
    {
        ui::Canvas c(32, 16);
        c.clear(ui::rgba(20, 40, 60, 255));
        c.gradientV({0, 0, 32, 16}, ui::rgba(0, 0, 0, 0), ui::rgba(10, 20, 30, 200));
        CHECK((c.data()[0] & 0x00FFFFFFu) == (ui::rgba(20, 40, 60, 255) & 0x00FFFFFFu));
        ui::Image img;
        img.w = 16;
        img.h = 16;
        img.opaque = true;
        img.px.assign(16 * 16, ui::rgba(200, 100, 50, 255));
        c.drawImage(img, 0, 0, 128, 0);
        uint32_t blended = c.data()[0];
        CHECK(((blended >> 24) & 0xFF) == 0xFF);
        CHECK((blended & 0xFF) > 100 && (blended & 0xFF) < 120);
    }
}

static void testAndroidLifecycleAndMedia() {
    // 1. Android virtual key constant & SDL scancode mapping
    CHECK(xc::input::kVkAndroidBack == 0xA6);
    CHECK(xc::input::scancodeToVk(270) == xc::input::kVkAndroidBack);
    CHECK(xc::input::scancodeToVk(0x10E) == xc::input::kVkAndroidBack);

    // 2. Audio pause / resume API on null backend
    xc::media::audioPause();
    CHECK(!xc::media::audioIsPaused());
    xc::media::audioResume();
    CHECK(!xc::media::audioIsPaused());

    // 3. ImageCache shrink
    xc::ui::ImageCache cache([] {}, 10u << 20);
    cache.shrink();

    // 4. GPU DisplayPresentationMode enumeration
    CHECK(static_cast<int>(xc::display::gpu::DisplayPresentationMode::Standard) == 0);
    CHECK(static_cast<int>(xc::display::gpu::DisplayPresentationMode::TopScreenOnly) == 1);
}

static void testHwPictureContract() {
    using namespace xc::media;

    // 1. Verify default values ensure 100% backward compatibility
    Picture pic;
    CHECK(pic.uv == nullptr);
    CHECK(pic.uvPitchBytes == 0);
    CHECK(!pic.nv21);
    CHECK(pic.visibleHeight == 0);

    HwDecoder::Picture hp;
    CHECK(hp.uv == nullptr);
    CHECK(hp.uvPitchBytes == 0);
    CHECK(!hp.nv21);
    CHECK(hp.visibleHeight == 0);

    // 2. Simulate PS5/PS4 mapping: default fields yield standard NV12 layout
    std::vector<uint8_t> dummy(1920u * 1088u + 1u, 0);
    hp.data = dummy.data();
    hp.pitchBytes = 1920;
    hp.height = 1088;
    hp.width = 1920;
    hp.pts = 12345;

    Picture out;
    out.format = Picture::Format::Nv12;
    out.width = hp.width;
    out.height = hp.visibleHeight ? hp.visibleHeight : ((hp.height == 1088) ? 1080 : hp.height);
    out.strideY = hp.pitchBytes;
    out.strideU = hp.uvPitchBytes ? hp.uvPitchBytes : hp.pitchBytes;
    out.u = hp.uv ? hp.uv : (hp.data + hp.pitchBytes * hp.height);
    out.tag = static_cast<uint32_t>(hp.pts);
    out.nv21 = hp.nv21;

    CHECK(out.height == 1080);
    CHECK(out.strideU == 1920);
    CHECK(out.u == dummy.data() + 1920 * 1088);
    CHECK(!out.nv21);

    // 3. Simulate Android NV21 mapping
    uint8_t uvDummy[100];
    hp.uv = uvDummy;
    hp.uvPitchBytes = 1920;
    hp.nv21 = true;
    hp.visibleHeight = 1080;

    Picture outNv21;
    outNv21.format = Picture::Format::Nv12;
    outNv21.width = hp.width;
    outNv21.height = hp.visibleHeight ? hp.visibleHeight : ((hp.height == 1088) ? 1080 : hp.height);
    outNv21.strideY = hp.pitchBytes;
    outNv21.strideU = hp.uvPitchBytes ? hp.uvPitchBytes : hp.pitchBytes;
    outNv21.u = hp.uv ? hp.uv : (hp.data + hp.pitchBytes * hp.height);
    outNv21.uv = hp.uv;
    outNv21.uvPitchBytes = hp.uvPitchBytes;
    outNv21.nv21 = hp.nv21;

    CHECK(outNv21.height == 1080);
    CHECK(outNv21.strideU == 1920);
    CHECK(outNv21.u == uvDummy);
    CHECK(outNv21.nv21);

    // 4. Test drawNv12 NV21 flag parameter
    std::vector<uint8_t> y(1920 * 1080, 128);
    std::vector<uint8_t> uv(1920 * 540, 128);
    CHECK(display::drawNv12(y.data(), uv.data(), 1920, 1920, 1920, 1080, false, true));
}

static void testPreIdrHwKeyframeGate() {
    using namespace xc::media;

    bool hasParamSet = false;
    bool hasIdr = false;

    const uint8_t h264P[] = {0x00, 0x00, 0x00, 0x01, 0x41, 0x9A, 0x01};
    CHECK(VideoDecoder::classifyAnnexBAccessUnit(VideoCodec::H264, h264P, sizeof h264P, hasParamSet, hasIdr));
    CHECK(!hasParamSet && !hasIdr);

    const uint8_t h264AudP[] = {0x00, 0x00, 0x00, 0x01, 0x09, 0x10,
                                0x00, 0x00, 0x00, 0x01, 0x41, 0x9A};
    CHECK(VideoDecoder::classifyAnnexBAccessUnit(VideoCodec::H264, h264AudP, sizeof h264AudP, hasParamSet, hasIdr));
    CHECK(!hasParamSet && !hasIdr);

    const uint8_t h264Key[] = {0x00, 0x00, 0x00, 0x01, 0x09, 0x10,
                               0x00, 0x00, 0x00, 0x01, 0x67, 0x64,
                               0x00, 0x00, 0x00, 0x01, 0x68, 0xEE,
                               0x00, 0x00, 0x00, 0x01, 0x65, 0x88};
    CHECK(VideoDecoder::classifyAnnexBAccessUnit(VideoCodec::H264, h264Key, sizeof h264Key, hasParamSet, hasIdr));
    CHECK(hasParamSet && hasIdr);

    const uint8_t h264SpsOnly[] = {0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x1F};
    CHECK(VideoDecoder::classifyAnnexBAccessUnit(VideoCodec::H264, h264SpsOnly, sizeof h264SpsOnly, hasParamSet, hasIdr));
    CHECK(hasParamSet && !hasIdr);

    const uint8_t hevcNonIdr[] = {0x00, 0x00, 0x00, 0x01, 0x02, 0x01, 0xAA};
    CHECK(VideoDecoder::classifyAnnexBAccessUnit(VideoCodec::Hevc, hevcNonIdr, sizeof hevcNonIdr, hasParamSet, hasIdr));
    CHECK(!hasParamSet && !hasIdr);

    const uint8_t hevcKey[] = {0x00, 0x00, 0x00, 0x01, 0x40, 0x01,
                               0x00, 0x00, 0x00, 0x01, 0x26, 0x01};
    CHECK(VideoDecoder::classifyAnnexBAccessUnit(VideoCodec::Hevc, hevcKey, sizeof hevcKey, hasParamSet, hasIdr));
    CHECK(hasParamSet && hasIdr);

    const uint8_t garbage[] = {0xAA, 0xBB, 0xCC, 0xDD};
    CHECK(!VideoDecoder::classifyAnnexBAccessUnit(VideoCodec::H264, garbage, sizeof garbage, hasParamSet, hasIdr));

    VideoDecoder dec;
    CHECK(dec.init(1, false, VideoCodec::H264));
    dec.setHardware(true);
    Picture pic;
    for (int i = 0; i < 40; ++i) {
        CHECK(!dec.decode(h264P, sizeof h264P, pic, static_cast<uint32_t>(i)));
        CHECK(dec.pending());
        CHECK(dec.needsKeyframe());
        CHECK(dec.isHardware());
    }
}

static void testAudioOutputPortController() {
    using namespace xc::media;

    AudioPortRecoveryConfig fastCfg;
    fastCfg.grainFrames = 256;
    fastCfg.failureThreshold = 10;
    fastCfg.minBackoffMs = 5;
    fastCfg.maxBackoffMs = 20;
    fastCfg.failureRetrySleepMs = 1;
    fastCfg.waitSliceMs = 5;

    // 1. Initial open failure, thread spawn failure cleanup, and stopped pause/resume idempotency
    {
        AudioQueue queue;
        AudioOutputPortController ctrl;
        int closeCount = 0;
        AudioPortOps ops;
        ops.openPort = []() { return -1; };
        ops.writePort = [](int, const float*) { return 0; };
        ops.closePort = [&](int) { ++closeCount; };
        CHECK(!ctrl.start(queue, ops, fastCfg));
        CHECK(!ctrl.isRunning());
        CHECK(!ctrl.isPaused());
        CHECK(!queue.isOpen());
        CHECK(closeCount == 0);
        CHECK(!ctrl.pause());
        CHECK(!ctrl.resume());
        CHECK(!ctrl.isPaused());

        // Thread spawn failure cleans up opened handle and closes queue
        int closedHandle = -1;
        ops.openPort = []() { return 7; };
        ops.closePort = [&](int h) {
            ++closeCount;
            closedHandle = h;
        };
        ops.startThread = [](platform::Thread&, std::function<void()>, size_t) { return false; };
        CHECK(!ctrl.start(queue, ops, fastCfg));
        CHECK(!ctrl.isRunning());
        CHECK(!queue.isOpen());
        CHECK(closeCount == 1 && closedHandle == 7);
    }

    // 2. Transient failure reset (< 10 failures) vs 10-failure threshold reopen + normal stop drain
    {
        AudioQueue queue;
        AudioOutputPortController ctrl;
        std::mutex m;
        std::condition_variable cv;
        int nextHandle = 1;
        int openCount = 0;
        int closeCount = 0;
        std::vector<int> closedHandles;
        int writeStep = 0;
        int writesOnHandle2 = 0;
        bool sawDrainNull = false;

        AudioPortOps ops;
        ops.openPort = [&]() {
            std::lock_guard<std::mutex> lk(m);
            ++openCount;
            int h = nextHandle++;
            cv.notify_all();
            return h;
        };
        ops.writePort = [&](int h, const float* buf) {
            std::lock_guard<std::mutex> lk(m);
            if (!buf) {
                sawDrainNull = true;
                return 0;
            }
            ++writeStep;
            // Calls 1..9 fail (-2), call 10 succeeds (resets counter), calls 11..19 fail (-2) -> still < 10!
            // Call 20 succeeds (resets again), calls 21..30 fail 10 consecutive times -> triggers reopen!
            if (h == 1) {
                if ((writeStep >= 1 && writeStep <= 9) ||
                    (writeStep >= 11 && writeStep <= 19) ||
                    (writeStep >= 21 && writeStep <= 30)) {
                    return -2;
                }
                return 0;
            }
            if (h == 2) {
                ++writesOnHandle2;
                cv.notify_all();
            }
            return 0;
        };
        ops.closePort = [&](int h) {
            std::lock_guard<std::mutex> lk(m);
            ++closeCount;
            closedHandles.push_back(h);
            cv.notify_all();
        };

        CHECK(ctrl.start(queue, ops, fastCfg));
        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return writesOnHandle2 >= 1; }));
            CHECK(openCount == 2);
            CHECK(closeCount == 1);
            CHECK(closedHandles.size() == 1 && closedHandles[0] == 1);
        }
        ctrl.stop();
        CHECK(!ctrl.isRunning());
        CHECK(sawDrainNull);
        CHECK(closeCount == 2 && closedHandles[1] == 2);
        CHECK(!queue.isOpen());
    }

    // 3. Fatal error immediate reopen (without waiting for 10 failures)
    {
        AudioQueue queue;
        AudioOutputPortController ctrl;
        std::mutex m;
        std::condition_variable cv;
        int nextHandle = 10;
        int writesOnHandle10 = 0;
        int writesOnHandle11 = 0;
        int closeCount = 0;

        AudioPortOps ops;
        ops.openPort = [&]() {
            std::lock_guard<std::mutex> lk(m);
            return nextHandle++;
        };
        ops.writePort = [&](int h, const float* buf) {
            std::lock_guard<std::mutex> lk(m);
            if (!buf) return 0;
            if (h == 10) {
                ++writesOnHandle10;
                return static_cast<int>(0x80260001u);  // ORBIS_AUDIO_OUT_ERROR_NOT_OPENED
            }
            if (h == 11) {
                ++writesOnHandle11;
                cv.notify_all();
            }
            return 0;
        };
        ops.closePort = [&](int) {
            std::lock_guard<std::mutex> lk(m);
            ++closeCount;
        };
        ops.isFatalPortError = [](int rc) {
            return static_cast<uint32_t>(rc) == 0x80260001u;
        };

        CHECK(ctrl.start(queue, ops, fastCfg));
        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return writesOnHandle11 >= 1; }));
            CHECK(writesOnHandle10 == 1);
            CHECK(closeCount == 1);
        }
        ctrl.stop();
        CHECK(closeCount == 2);
    }

    // 4. Open failure exponential backoff and immediate wakeup on stop() during long backoff
    {
        AudioQueue queue;
        AudioOutputPortController ctrl;
        std::mutex m;
        std::condition_variable cv;
        int openAttempt = 0;
        std::vector<uint64_t> openTimes;
        int writesOnRecovered = 0;

        AudioPortOps ops;
        ops.openPort = [&]() {
            std::lock_guard<std::mutex> lk(m);
            ++openAttempt;
            openTimes.push_back(platform::nowMs());
            cv.notify_all();
            if (openAttempt == 1) return 1;
            if (openAttempt <= 4) return -1;  // fail immediate + 2 backoff retries
            return 2;
        };
        ops.writePort = [&](int h, const float* buf) {
            std::lock_guard<std::mutex> lk(m);
            if (!buf) return 0;
            if (h == 1) return -99;
            ++writesOnRecovered;
            cv.notify_all();
            return 0;
        };
        ops.closePort = [](int) {};
        ops.isFatalPortError = [](int rc) { return rc == -99; };

        CHECK(ctrl.start(queue, ops, fastCfg));
        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return writesOnRecovered >= 1; }));
            CHECK(openAttempt == 5);
            // Attempt 2 was immediate; attempt 3 waited >= 5ms; attempt 4 waited >= 10ms; attempt 5 waited >= 20ms
            CHECK(openTimes[2] >= openTimes[1] + 4);
            CHECK(openTimes[3] >= openTimes[2] + 8);
            CHECK(openTimes[4] >= openTimes[3] + 15);
        }
        ctrl.stop();
    }

    {
        AudioQueue queue;
        AudioOutputPortController ctrl;
        std::mutex m;
        std::condition_variable cv;
        int openAttempt = 0;
        int closeCount = 0;
        bool sawDrainNull = false;

        AudioPortRecoveryConfig longBackoffCfg = fastCfg;
        longBackoffCfg.minBackoffMs = 5000;
        longBackoffCfg.maxBackoffMs = 5000;
        longBackoffCfg.waitSliceMs = 20;

        AudioPortOps ops;
        ops.openPort = [&]() {
            std::lock_guard<std::mutex> lk(m);
            ++openAttempt;
            cv.notify_all();
            return openAttempt == 1 ? 1 : -1;
        };
        ops.writePort = [&](int, const float* buf) {
            std::lock_guard<std::mutex> lk(m);
            if (!buf) {
                sawDrainNull = true;
                return 0;
            }
            return -99;
        };
        ops.closePort = [&](int) {
            std::lock_guard<std::mutex> lk(m);
            ++closeCount;
        };
        ops.isFatalPortError = [](int rc) { return rc == -99; };

        CHECK(ctrl.start(queue, ops, longBackoffCfg));
        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return openAttempt >= 2; }));
        }
        const uint64_t t0 = platform::nowMs();
        ctrl.stop();
        const uint64_t elapsed = platform::nowMs() - t0;
        CHECK(elapsed < 1000);
        CHECK(!sawDrainNull);       // inFailureEpisode skips drain
        CHECK(closeCount == 1);     // handle already closed before backoff wait, no double-close
    }

    // 5. pause() / resume() / AudioQueue clearing / stop() while paused without double-close
    {
        AudioQueue queue;
        AudioOutputPortController ctrl;
        std::mutex m;
        std::condition_variable cv;
        int nextHandle = 100;
        int closeCount = 0;
        int totalWrites = 0;
        int writesOn101 = 0;
        bool sawDrainNull = false;
        bool sawInitialMarker = false;
        bool sawStaleMarker = false;
        bool sawFreshMarker = false;

        AudioPortOps ops;
        ops.openPort = [&]() {
            std::lock_guard<std::mutex> lk(m);
            return nextHandle++;
        };
        ops.writePort = [&](int h, const float* buf) {
            std::lock_guard<std::mutex> lk(m);
            if (!buf) {
                sawDrainNull = true;
                return 0;
            }
            ++totalWrites;
            if (std::fabs(buf[0] - 0.25f) < 1e-4f) sawInitialMarker = true;
            if (std::fabs(buf[0] - 0.77f) < 1e-4f) sawStaleMarker = true;
            if (std::fabs(buf[0] - 0.55f) < 1e-4f) sawFreshMarker = true;
            if (h == 101) ++writesOn101;
            cv.notify_all();
            return 0;
        };
        ops.closePort = [&](int) {
            std::lock_guard<std::mutex> lk(m);
            ++closeCount;
            cv.notify_all();
        };

        CHECK(ctrl.start(queue, ops, fastCfg));
        std::vector<float> initialFrame(256 * 2, 0.25f);
        queue.push(initialFrame.data(), 256);
        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return sawInitialMarker; }));
        }

        CHECK(ctrl.pause());
        CHECK(ctrl.isPaused());
        CHECK(!ctrl.pause());  // idempotent
        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return closeCount == 1; }));
        }
        CHECK(!sawDrainNull);  // pause closes port without draining on potentially stalled port

        int writesAtPause = 0;
        {
            std::lock_guard<std::mutex> lk(m);
            writesAtPause = totalWrites;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        {
            std::lock_guard<std::mutex> lk(m);
            CHECK(totalWrites == writesAtPause);
            CHECK(nextHandle == 101);  // no reopen while paused
        }

        // Queue stays open while paused; push stale audio that resume() must clear
        CHECK(queue.isOpen());
        std::vector<float> staleFrame(256 * 2, 0.77f);
        queue.push(staleFrame.data(), 256);
        CHECK(queue.queuedFrames() == 256);

        CHECK(ctrl.resume());
        CHECK(!ctrl.isPaused());
        CHECK(!ctrl.resume());  // idempotent
        CHECK(queue.isOpen());

        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return writesOn101 >= 1; }));
            CHECK(!sawStaleMarker);
        }

        std::vector<float> freshFrame(256 * 2, 0.55f);
        queue.push(freshFrame.data(), 256);
        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return sawFreshMarker; }));
        }

        // Pause again and stop while paused -> must NOT double-close handle
        CHECK(ctrl.pause());
        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return closeCount == 2; }));
        }
        ctrl.stop();
        CHECK(!ctrl.isRunning());
        CHECK(!ctrl.isPaused());
        CHECK(closeCount == 2);
        CHECK(!queue.isOpen());
        CHECK(queue.queuedFrames() == 0);
    }
}

static void testBurstDecodeAndAudioCutAheadStress() {
    // 1. 21-frame burst VideoDecoder stress (software and preferHw fallback path)
    //    simulating videoLoop() burst catch-up after a ~1s network hold.
    std::vector<uint8_t> keyframeAu = {
        0, 0, 0, 1, 0x67, 0x42, 0xc0, 0x1f, 0xd9, 0x80, 0x50, 0x05, 0xbb, 0x01, 0x10, 0x00, 0x00, 0x03, 0x00, 0x10, 0x00, 0x00, 0x03, 0x03, 0xc0, 0xf1, 0x83, 0x26, 0x80,
        0, 0, 0, 1, 0x68, 0xc9, 0x60, 0xf2, 0xc8,
        0, 0, 0, 1, 0x65, 0x88, 0x84, 0x11, 0xfc, 0x9c, 0x4e, 0x4f, 0x77, 0x8e, 0xa0, 0xc2, 0x00, 0x02, 0x02, 0xbe, 0x15, 0xa8, 0xb5, 0x9e, 0xf7, 0x1f, 0x7c, 0x98, 0x0f, 0xb3, 0x9c, 0x48, 0x2f, 0x6c, 0x66, 0xfb
    };
    std::vector<uint8_t> pFrameAu = {
        0, 0, 0, 1, 0x41, 0x9a, 0x38, 0x2b, 0xbd, 0x98, 0xa1, 0xe8, 0xb0, 0xe3, 0xf2, 0xf9, 0x84, 0x53, 0xcf, 0xe9, 0x5f, 0x2f, 0xe1, 0x3e, 0xd2, 0xbc, 0x21, 0x54, 0x76, 0x97, 0xa2, 0xb5, 0x74, 0x47, 0xfa, 0x2d
    };

    for (bool preferHw : {false, true}) {
        media::VideoDecoder dec;
        CHECK(dec.init(1, preferHw));
        media::Picture pic;
        dec.parseAccessUnitQp(keyframeAu.data(), keyframeAu.size());
        if (dec.decode(keyframeAu.data(), keyframeAu.size(), pic, 1)) {
            CHECK(pic.width == 1280 && pic.height == 720);
        }
        for (int i = 0; i < 21; ++i) {
            dec.parseAccessUnitQp(pFrameAu.data(), pFrameAu.size());
            if (dec.decode(pFrameAu.data(), pFrameAu.size(), pic, static_cast<uint32_t>(i + 2))) {
                CHECK(pic.width == 1280 && pic.height == 720);
            }
        }
    }

    // 2. AudioQueue overflow trim (> 250 ms -> 140 ms) + cutAhead edge cases across repeated holds
    media::AudioQueue q;
    q.open();
    std::vector<float> burst20ms(48 * 20 * 2, 0.3f);
    std::vector<float> out(256 * 2, 0.0f);

    for (int cycle = 0; cycle < 4; ++cycle) {
        for (int c = 0; c < 14; ++c) {  // 280 ms > kMaxQueued (250 ms)
            q.push(burst20ms.data(), 48 * 20);
        }
        CHECK(q.queuedFrames() <= media::AudioQueue::kMaxQueued);
        CHECK(q.stats().trimmed > 0);

        // Excessively large cutAhead must fail safely without corrupting queue
        CHECK(!q.cutAhead(q.queuedFrames() + 100));

        // Cut down to ~50 ms target when above it
        const size_t targetFrames = 50 * 48;
        if (q.queuedFrames() > targetFrames + 960) {
            CHECK(q.cutAhead(q.queuedFrames() - targetFrames));
            CHECK(q.queuedFrames() == targetFrames);
        }

        // Pull and verify output remains finite and bounded
        q.pull(out.data(), 256);
        for (float s : out) {
            CHECK(std::isfinite(s) && s >= -1.0f && s <= 1.0f);
        }
        q.clear();
    }
    q.close();
}

static void testVideoDecoderHevc() {
    // Must never crash on any platform/build.
    (void)media::VideoDecoder::supportsHardwareHevc();
    media::VideoDecoder h264;
    CHECK(h264.init(1, false, media::VideoCodec::H264));
    CHECK(h264.codec() == media::VideoCodec::H264);
#if (defined(__linux__) && !defined(__ANDROID__) && !defined(XC_TARGET_WEBOS)) || defined(_WIN32)
    media::VideoDecoder hevc;
    CHECK(hevc.init(1, false, media::VideoCodec::Hevc));
    CHECK(hevc.codec() == media::VideoCodec::Hevc);
#endif
}

static void testPs4HwDecoderPolicy() {
    // 1. DPB reservation: covers GFN 4-ref (DPB 5) upfront and clamps cleanly.
    CHECK(media::kPs4VdecDefaultDpb >= 5);
    CHECK(media::kPs4VdecCpuPriority <= 500);
    CHECK(media::computePs4DpbFrames(4, 0) == 5);
    CHECK(media::computePs4DpbFrames(2, 0) == 4);
    CHECK(media::computePs4DpbFrames(4, 8) == 8);
    CHECK(media::computePs4DpbFrames(20, 30) == 16);

    // 2. Output surface validation against 6 allocated slots.
    uint8_t fakeSlots[media::kPs4VdecOutputSlots]{};
    const void* slotAddrs[media::kPs4VdecOutputSlots]{};
    size_t slotSizes[media::kPs4VdecOutputSlots]{};
    constexpr size_t kSlotCap = 1920u * 1088u * 3u / 2u;
    for (size_t i = 0; i < media::kPs4VdecOutputSlots; ++i) {
        slotAddrs[i] = &fakeSlots[i];
        slotSizes[i] = kSlotCap;
    }
    size_t matched = SIZE_MAX;
    media::Ps4VdecOutputSurface ok1080{slotAddrs[2], kSlotCap, 0, 1920, 1088, 1920};
    CHECK(media::validatePs4OutputSurface(ok1080, slotAddrs, slotSizes, media::kPs4VdecOutputSlots, matched));
    CHECK(matched == 2);

    media::Ps4VdecOutputSurface ok720{slotAddrs[4], 1280u * 720u * 3u / 2u, 0, 1280, 720, 1280};
    CHECK(media::validatePs4OutputSurface(ok720, slotAddrs, slotSizes, media::kPs4VdecOutputSlots, matched));
    CHECK(matched == 4);

    // Null frameBuffer falls back to caller's candidate slot if in bounds.
    matched = 1;
    media::Ps4VdecOutputSurface nullBuf{nullptr, kSlotCap, 0, 1920, 1080, 1920};
    CHECK(media::validatePs4OutputSurface(nullBuf, slotAddrs, slotSizes, media::kPs4VdecOutputSlots, matched));
    CHECK(matched == 1);

    // Reject tiled/non-linear format, unknown pointer, bad pitch, truncated size, tiny dims.
    uint8_t foreignByte = 0;
    CHECK(!media::validatePs4OutputSurface({slotAddrs[0], kSlotCap, 1, 1920, 1080, 1920},
                                           slotAddrs, slotSizes, media::kPs4VdecOutputSlots, matched));
    CHECK(!media::validatePs4OutputSurface({&foreignByte, kSlotCap, 0, 1920, 1080, 1920},
                                           slotAddrs, slotSizes, media::kPs4VdecOutputSlots, matched));
    CHECK(!media::validatePs4OutputSurface({slotAddrs[0], kSlotCap, 0, 1920, 1080, 1918},
                                           slotAddrs, slotSizes, media::kPs4VdecOutputSlots, matched));
    CHECK(!media::validatePs4OutputSurface({slotAddrs[0], kSlotCap, 0, 1920, 1080, 1921},
                                           slotAddrs, slotSizes, media::kPs4VdecOutputSlots, matched));
    CHECK(!media::validatePs4OutputSurface({slotAddrs[0], 1000, 0, 1920, 1080, 1920},
                                           slotAddrs, slotSizes, media::kPs4VdecOutputSlots, matched));
    CHECK(!media::validatePs4OutputSurface({slotAddrs[0], kSlotCap, 0, 8, 8, 16},
                                           slotAddrs, slotSizes, media::kPs4VdecOutputSlots, matched));

    // 3. Strict depth-2 slot lease ledger.
    media::Ps4VdecSlotLedger ledger;
    CHECK(ledger.freeCount() == media::kPs4VdecOutputSlots);
    const size_t s0 = ledger.acquireFreeSlot();
    ledger.markOffered(s0, 100);
    const size_t s1 = ledger.acquireFreeSlot();
    ledger.markOffered(s1, 200);
    CHECK(s0 != s1);
    CHECK(ledger.oldestInDecoderSlot() == s0);

    // Completing s1 MUST NOT drop s0 (still InDecoder!).
    uint64_t pts = 0;
    CHECK(ledger.markPresented(s1, pts));
    CHECK(pts == 200);
    CHECK(ledger.inDecoderCount() == 1);
    CHECK(ledger.oldestInDecoderSlot() == s0);
    CHECK(ledger.presentedCount() == 1);
    CHECK(ledger.anyPresented());

    // Rollback unaccepted slot returns it cleanly to Free.
    const size_t s2 = ledger.acquireFreeSlot();
    ledger.markOffered(s2, 300);
    ledger.rollbackUnaccepted(s2);
    CHECK(ledger.slot(s2).state == media::Ps4VdecSlotLedger::State::Free);

    // Exhaust remaining free slots; acquiring must return SIZE_MAX (never overwrite busy slots).
    std::vector<size_t> held;
    while (true) {
        size_t s = ledger.acquireFreeSlot();
        if (s == SIZE_MAX) break;
        ledger.markOffered(s, 1000 + s);
        held.push_back(s);
    }
    CHECK(ledger.acquireFreeSlot() == SIZE_MAX);

    // releaseDecoderOwned() frees InDecoder slots while protecting Presented s1.
    ledger.releaseDecoderOwned();
    CHECK(ledger.inDecoderCount() == 0);
    CHECK(ledger.anyPresented());
    CHECK(ledger.slot(s1).state == media::Ps4VdecSlotLedger::State::Presented);

    // Releasing Presented s1 frees the last slot.
    CHECK(ledger.releasePresented(s1));
    CHECK(!ledger.anyPresented());
    CHECK(ledger.freeCount() == media::kPs4VdecOutputSlots);

    // 4. Initial-IDR & error-recovery gate (live SW -> HW switch mid-GOP).
    media::Ps4IdrGate gate;
    CHECK(gate.awaitingIdr);
    CHECK(!gate.needRecreateOnIdr);
    CHECK(!gate.hasStarted);
    // Orphaned P-frames before the first IDR must be skipped without calling decode or recreate.
    CHECK(gate.evaluate(false) == media::Ps4IdrGate::Action::SkipNonIdr);
    CHECK(gate.evaluate(false) == media::Ps4IdrGate::Action::SkipNonIdr);
    // First IDR decodes directly without recreating the freshly created decoder.
    CHECK(gate.evaluate(true) == media::Ps4IdrGate::Action::Decode);
    gate.markIdrAccepted();
    CHECK(!gate.awaitingIdr);
    CHECK(gate.hasStarted);
    CHECK(gate.evaluate(false) == media::Ps4IdrGate::Action::Decode);
    // Soft error frame waits for IDR without scheduling a decoder recreate.
    gate.onErrorFrame();
    CHECK(gate.awaitingIdr && !gate.needRecreateOnIdr);
    CHECK(gate.evaluate(false) == media::Ps4IdrGate::Action::SkipNonIdr);
    CHECK(gate.evaluate(true) == media::Ps4IdrGate::Action::Decode);
    gate.markIdrAccepted();
    // Hard decode error schedules DeleteDecoder + CreateDecoder on next IDR.
    gate.onHardError();
    CHECK(gate.awaitingIdr && gate.needRecreateOnIdr);
    CHECK(gate.evaluate(false) == media::Ps4IdrGate::Action::SkipNonIdr);
    CHECK(gate.evaluate(true) == media::Ps4IdrGate::Action::RecreateThenDecode);
    // Recreating decoder (e.g. SPS change or RecreateThenDecode before slot acquire)
    // clears needRecreateOnIdr while keeping awaitingIdr armed until an IDR is accepted.
    gate.onRecreated();
    CHECK(gate.awaitingIdr && !gate.needRecreateOnIdr);
    CHECK(gate.evaluate(false) == media::Ps4IdrGate::Action::SkipNonIdr);
    CHECK(gate.evaluate(true) == media::Ps4IdrGate::Action::Decode);
    gate.markIdrAccepted();
    CHECK(!gate.awaitingIdr && !gate.needRecreateOnIdr);
    // SPS-driven recreate while actively decoding must re-arm awaitingIdr.
    gate.onRecreated();
    CHECK(gate.awaitingIdr && !gate.needRecreateOnIdr);
    CHECK(gate.evaluate(false) == media::Ps4IdrGate::Action::SkipNonIdr);
    gate.markIdrAccepted();
    CHECK(!gate.awaitingIdr);
}

static void testPs4OverlayPoolAndCanvasReuse() {
    // 1. Triple-buffered OverlayPool: zero reallocation once warm and presenter never owns last ref.
    display::OverlayPool pool;
    CHECK(!pool.snapshot());
    CHECK(pool.allocatedSlotCount() == 0);

    std::vector<uint32_t> smallBuf(400 * 64, 0xFF112233u);
    std::vector<uint32_t> bigBuf(1200 * 1064, 0xFF445566u);

    CHECK(pool.update(smallBuf.data(), 32, 28, 400, 64, 200));
    CHECK(pool.allocatedSlotCount() == 1);
    auto s0 = pool.snapshot();
    CHECK(s0 && s0->w == 400 && s0->h == 64 && s0->alpha == 200 && s0->px[0] == 0xFF112233u);
    // Pool holds 1 ref, active_ holds 1 ref, s0 holds 1 ref => use_count == 3.
    CHECK(s0.use_count() == 3);

    // While presenter holds s0, writer updates twice -> uses slot 1 and slot 2 (no overwrite of s0!).
    CHECK(pool.update(bigBuf.data(), 80, 8, 1200, 1064, 235));
    CHECK(pool.allocatedSlotCount() == 2);
    auto s1 = pool.snapshot();
    CHECK(s1 && s1.get() != s0.get() && s1->w == 1200 && s1->h == 1064 && s0->px[0] == 0xFF112233u);

    CHECK(pool.update(bigBuf.data(), 80, 8, 1200, 1064, 235));
    CHECK(pool.allocatedSlotCount() == 3);
    auto s2 = pool.snapshot();
    CHECK(s2 && s2.get() != s0.get() && s2.get() != s1.get());

    // Dropping presenter's s0 and s1 must NOT destroy their buffers (pool retains 1 ref each).
    s0.reset();
    s1.reset();
    s2.reset();

    // Warm up all 3 slots at bigBuf size, then record their exact backing pointers.
    // Holding a snapshot across 2 updates forces the 3rd slot (slot 0) to grow once too.
    CHECK(pool.update(bigBuf.data(), 80, 8, 1200, 1064, 235));
    auto holdA = pool.snapshot();
    CHECK(pool.update(bigBuf.data(), 80, 8, 1200, 1064, 235));
    auto holdB = pool.snapshot();
    CHECK(pool.update(bigBuf.data(), 80, 8, 1200, 1064, 235));
    auto holdC = pool.snapshot();
    CHECK(holdA && holdB && holdC);
    CHECK(holdA.get() != holdB.get() && holdB.get() != holdC.get() && holdA.get() != holdC.get());
    const uint32_t* ptrA = holdA->px.data();
    const uint32_t* ptrB = holdB->px.data();
    const uint32_t* ptrC = holdC->px.data();
    holdA.reset();
    holdB.reset();
    holdC.reset();

    // Across 50 alternating big/small updates (with a live presenter holding the previous snapshot),
    // EVERY update must reuse one of the 3 warm backing buffers with ZERO reallocations.
    for (int i = 0; i < 50; ++i) {
        auto held = pool.snapshot();
        const bool big = (i % 2 == 0);
        CHECK(pool.update(big ? bigBuf.data() : smallBuf.data(), 0, 0,
                          big ? 1200 : 400, big ? 1064 : 64, 235));
        CHECK(pool.allocatedSlotCount() == 3);
        auto next = pool.snapshot();
        CHECK(next && next.get() != held.get());
        const uint32_t* p = next->px.data();
        CHECK(p == ptrA || p == ptrB || p == ptrC);
        CHECK(next->px.capacity() >= bigBuf.size());
    }

    // Concurrent writer + presenter stress: reader must never observe a torn frame
    // and backing pointers must remain within the 3 warm slots (zero reallocs).
    {
        std::atomic<bool> done{false};
        std::atomic<int> tornReads{0};
        std::atomic<int> readCount{0};
        std::thread reader([&]() {
            while (!done.load(std::memory_order_acquire)) {
                auto snap = pool.snapshot();
                if (!snap || snap->px.empty()) continue;
                const uint32_t expected = snap->px.front();
                if (snap->px.back() != expected || snap->px[snap->px.size() / 2] != expected) {
                    tornReads.fetch_add(1, std::memory_order_relaxed);
                }
                readCount.fetch_add(1, std::memory_order_relaxed);
            }
        });
        std::vector<uint32_t> frameA(400 * 64, 0xFF010203u);
        std::vector<uint32_t> frameB(800 * 120, 0xFF040506u);
        for (int i = 0; i < 300; ++i) {
            const uint32_t fill = 0xFF000000u | static_cast<uint32_t>(i + 1);
            if (i % 2 == 0) {
                std::fill(frameA.begin(), frameA.end(), fill);
                CHECK(pool.update(frameA.data(), 0, 0, 400, 64, 235));
            } else {
                std::fill(frameB.begin(), frameB.end(), fill);
                CHECK(pool.update(frameB.data(), 0, 0, 800, 120, 235));
            }
            auto cur = pool.snapshot();
            CHECK(cur != nullptr);
            const uint32_t* p = cur->px.data();
            CHECK(p == ptrA || p == ptrB || p == ptrC);
        }
        done.store(true, std::memory_order_release);
        reader.join();
        CHECK(tornReads.load() == 0);
        CHECK(readCount.load() > 0);
    }

    // clear() hides active overlay while keeping pooled slots warm.
    pool.clear();
    CHECK(!pool.snapshot());
    CHECK(pool.allocatedSlotCount() == 3);
    CHECK(pool.update(nullptr, 0, 0, 100, 100, 255));
    CHECK(!pool.snapshot());
    CHECK(pool.update(smallBuf.data(), 0, 0, 100, 100, 0));
    CHECK(!pool.snapshot());

    // releaseUnused() preserves a slot currently held by a presenter and frees idle slots.
    CHECK(pool.update(smallBuf.data(), 0, 0, 400, 64, 200));
    auto inFlight = pool.snapshot();
    pool.releaseUnused();
    CHECK(!pool.snapshot());
    CHECK(pool.allocatedSlotCount() == 1);
    CHECK(inFlight.use_count() == 2);  // still retained by pool so presenter won't munmap
    inFlight.reset();
    pool.releaseUnused();
    CHECK(pool.allocatedSlotCount() == 0);

    // 2. Canvas::reset(), drawCanvas(), and release() reuse backing storage without reallocation.
    ui::Canvas c(0, 0);
    CHECK(c.capacityPixels() == 0);
    c.reset(1200, 1064);
    const uint32_t* basePtr = c.data();
    const size_t baseCap = c.capacityPixels();
    CHECK(basePtr != nullptr && baseCap >= 1200u * 1064u);
    for (int i = 0; i < 20; ++i) {
        c.reset(i % 2 == 0 ? 1200 : 600, i % 2 == 0 ? 1064 : 100);
        CHECK(c.data() == basePtr);
        CHECK(c.capacityPixels() == baseCap);
    }

    // drawCanvas matches drawImage pixel-for-pixel.
    ui::Canvas src(8, 8);
    src.fillRect({0, 0, 8, 8}, ui::rgba(200, 100, 50, 180));
    ui::Canvas dstCanvas(16, 16, ui::rgba(10, 20, 30, 255));
    ui::Canvas dstImage(16, 16, ui::rgba(10, 20, 30, 255));
    dstCanvas.drawCanvas(src, 4, 4, 200);
    ui::Image img{src.width(), src.height(), false,
                  std::vector<uint32_t>(src.data(), src.data() + 64)};
    dstImage.drawImage(img, 4, 4, 200);
    CHECK(std::memcmp(dstCanvas.data(), dstImage.data(), 16u * 16u * sizeof(uint32_t)) == 0);

    c.release();
    CHECK(c.width() == 0 && c.height() == 0 && c.capacityPixels() == 0);
}

static void testH264LoopPlayer() {
    // 4-frame 64x64 24fps Baseline Annex-B H.264 bitstream (repeat-headers=1:aud=1, -bf 0).
    static constexpr uint8_t kTinyH264[] = {
        0x00, 0x00, 0x00, 0x01, 0x09, 0x10, 0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xc0, 0x1e, 0xd9, 0x04,
        0x26, 0xc0, 0x44, 0x00, 0x00, 0x03, 0x00, 0x04, 0x00, 0x00, 0x03, 0x00, 0xc0, 0x3c, 0x58, 0xb9,
        0x20, 0x00, 0x00, 0x00, 0x01, 0x68, 0xcb, 0x80, 0xc4, 0xb2, 0x00, 0x00, 0x01, 0x06, 0x05, 0xff,
        0xff, 0x69, 0xdc, 0x45, 0xe9, 0xbd, 0xe6, 0xd9, 0x48, 0xb7, 0x96, 0x2c, 0xd8, 0x20, 0xd9, 0x23,
        0xee, 0xef, 0x78, 0x32, 0x36, 0x34, 0x20, 0x2d, 0x20, 0x63, 0x6f, 0x72, 0x65, 0x20, 0x31, 0x36,
        0x35, 0x20, 0x72, 0x33, 0x32, 0x32, 0x32, 0x20, 0x62, 0x33, 0x35, 0x36, 0x30, 0x35, 0x61, 0x20,
        0x2d, 0x20, 0x48, 0x2e, 0x32, 0x36, 0x34, 0x2f, 0x4d, 0x50, 0x45, 0x47, 0x2d, 0x34, 0x20, 0x41,
        0x56, 0x43, 0x20, 0x63, 0x6f, 0x64, 0x65, 0x63, 0x20, 0x2d, 0x20, 0x43, 0x6f, 0x70, 0x79, 0x6c,
        0x65, 0x66, 0x74, 0x20, 0x32, 0x30, 0x30, 0x33, 0x2d, 0x32, 0x30, 0x32, 0x35, 0x20, 0x2d, 0x20,
        0x68, 0x74, 0x74, 0x70, 0x3a, 0x2f, 0x2f, 0x77, 0x77, 0x77, 0x2e, 0x76, 0x69, 0x64, 0x65, 0x6f,
        0x6c, 0x61, 0x6e, 0x2e, 0x6f, 0x72, 0x67, 0x2f, 0x78, 0x32, 0x36, 0x34, 0x2e, 0x68, 0x74, 0x6d,
        0x6c, 0x20, 0x2d, 0x20, 0x6f, 0x70, 0x74, 0x69, 0x6f, 0x6e, 0x73, 0x3a, 0x20, 0x63, 0x61, 0x62,
        0x61, 0x63, 0x3d, 0x30, 0x20, 0x72, 0x65, 0x66, 0x3d, 0x33, 0x20, 0x64, 0x65, 0x62, 0x6c, 0x6f,
        0x63, 0x6b, 0x3d, 0x31, 0x3a, 0x30, 0x3a, 0x30, 0x20, 0x61, 0x6e, 0x61, 0x6c, 0x79, 0x73, 0x65,
        0x3d, 0x30, 0x78, 0x31, 0x3a, 0x30, 0x78, 0x31, 0x31, 0x31, 0x20, 0x6d, 0x65, 0x3d, 0x68, 0x65,
        0x78, 0x20, 0x73, 0x75, 0x62, 0x6d, 0x65, 0x3d, 0x37, 0x20, 0x70, 0x73, 0x79, 0x3d, 0x31, 0x20,
        0x70, 0x73, 0x79, 0x5f, 0x72, 0x64, 0x3d, 0x31, 0x2e, 0x30, 0x30, 0x3a, 0x30, 0x2e, 0x30, 0x30,
        0x20, 0x6d, 0x69, 0x78, 0x65, 0x64, 0x5f, 0x72, 0x65, 0x66, 0x3d, 0x31, 0x20, 0x6d, 0x65, 0x5f,
        0x72, 0x61, 0x6e, 0x67, 0x65, 0x3d, 0x31, 0x36, 0x20, 0x63, 0x68, 0x72, 0x6f, 0x6d, 0x61, 0x5f,
        0x6d, 0x65, 0x3d, 0x31, 0x20, 0x74, 0x72, 0x65, 0x6c, 0x6c, 0x69, 0x73, 0x3d, 0x31, 0x20, 0x38,
        0x78, 0x38, 0x64, 0x63, 0x74, 0x3d, 0x30, 0x20, 0x63, 0x71, 0x6d, 0x3d, 0x30, 0x20, 0x64, 0x65,
        0x61, 0x64, 0x7a, 0x6f, 0x6e, 0x65, 0x3d, 0x32, 0x31, 0x2c, 0x31, 0x31, 0x20, 0x66, 0x61, 0x73,
        0x74, 0x5f, 0x70, 0x73, 0x6b, 0x69, 0x70, 0x3d, 0x31, 0x20, 0x63, 0x68, 0x72, 0x6f, 0x6d, 0x61,
        0x5f, 0x71, 0x70, 0x5f, 0x6f, 0x66, 0x66, 0x73, 0x65, 0x74, 0x3d, 0x2d, 0x32, 0x20, 0x74, 0x68,
        0x72, 0x65, 0x61, 0x64, 0x73, 0x3d, 0x32, 0x20, 0x6c, 0x6f, 0x6f, 0x6b, 0x61, 0x68, 0x65, 0x61,
        0x64, 0x5f, 0x74, 0x68, 0x72, 0x65, 0x61, 0x64, 0x73, 0x3d, 0x31, 0x20, 0x73, 0x6c, 0x69, 0x63,
        0x65, 0x64, 0x5f, 0x74, 0x68, 0x72, 0x65, 0x61, 0x64, 0x73, 0x3d, 0x30, 0x20, 0x6e, 0x72, 0x3d,
        0x30, 0x20, 0x64, 0x65, 0x63, 0x69, 0x6d, 0x61, 0x74, 0x65, 0x3d, 0x31, 0x20, 0x69, 0x6e, 0x74,
        0x65, 0x72, 0x6c, 0x61, 0x63, 0x65, 0x64, 0x3d, 0x30, 0x20, 0x62, 0x6c, 0x75, 0x72, 0x61, 0x79,
        0x5f, 0x63, 0x6f, 0x6d, 0x70, 0x61, 0x74, 0x3d, 0x30, 0x20, 0x63, 0x6f, 0x6e, 0x73, 0x74, 0x72,
        0x61, 0x69, 0x6e, 0x65, 0x64, 0x5f, 0x69, 0x6e, 0x74, 0x72, 0x61, 0x3d, 0x30, 0x20, 0x62, 0x66,
        0x72, 0x61, 0x6d, 0x65, 0x73, 0x3d, 0x30, 0x20, 0x77, 0x65, 0x69, 0x67, 0x68, 0x74, 0x70, 0x3d,
        0x30, 0x20, 0x6b, 0x65, 0x79, 0x69, 0x6e, 0x74, 0x3d, 0x34, 0x20, 0x6b, 0x65, 0x79, 0x69, 0x6e,
        0x74, 0x5f, 0x6d, 0x69, 0x6e, 0x3d, 0x31, 0x20, 0x73, 0x63, 0x65, 0x6e, 0x65, 0x63, 0x75, 0x74,
        0x3d, 0x34, 0x30, 0x20, 0x69, 0x6e, 0x74, 0x72, 0x61, 0x5f, 0x72, 0x65, 0x66, 0x72, 0x65, 0x73,
        0x68, 0x3d, 0x30, 0x20, 0x72, 0x63, 0x5f, 0x6c, 0x6f, 0x6f, 0x6b, 0x61, 0x68, 0x65, 0x61, 0x64,
        0x3d, 0x34, 0x20, 0x72, 0x63, 0x3d, 0x63, 0x72, 0x66, 0x20, 0x6d, 0x62, 0x74, 0x72, 0x65, 0x65,
        0x3d, 0x31, 0x20, 0x63, 0x72, 0x66, 0x3d, 0x33, 0x38, 0x2e, 0x30, 0x20, 0x71, 0x63, 0x6f, 0x6d,
        0x70, 0x3d, 0x30, 0x2e, 0x36, 0x30, 0x20, 0x71, 0x70, 0x6d, 0x69, 0x6e, 0x3d, 0x30, 0x20, 0x71,
        0x70, 0x6d, 0x61, 0x78, 0x3d, 0x36, 0x39, 0x20, 0x71, 0x70, 0x73, 0x74, 0x65, 0x70, 0x3d, 0x34,
        0x20, 0x69, 0x70, 0x5f, 0x72, 0x61, 0x74, 0x69, 0x6f, 0x3d, 0x31, 0x2e, 0x34, 0x30, 0x20, 0x61,
        0x71, 0x3d, 0x31, 0x3a, 0x31, 0x2e, 0x30, 0x30, 0x00, 0x80, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84,
        0x1d, 0xff, 0x11, 0xc2, 0xdb, 0x0f, 0x15, 0x97, 0x0b, 0xcf, 0xe4, 0x42, 0xfe, 0x37, 0x29, 0x4d,
        0xcf, 0x6d, 0x3a, 0x48, 0x82, 0x21, 0x33, 0x86, 0x30, 0x28, 0x04, 0xdb, 0x92, 0x1c, 0x06, 0x86,
        0x98, 0x50, 0x09, 0x92, 0x01, 0x22, 0x56, 0x5d, 0x20, 0x3e, 0x57, 0x33, 0x82, 0x68, 0x8c, 0x44,
        0x61, 0x8c, 0x74, 0xf2, 0xef, 0xea, 0x55, 0x26, 0xf4, 0xb9, 0x3e, 0x74, 0x0e, 0x5b, 0x05, 0x9e,
        0x9d, 0x95, 0xcb, 0xd5, 0x87, 0x30, 0xfb, 0xfb, 0xdf, 0x81, 0xae, 0x67, 0xd8, 0x40, 0x9b, 0x39,
        0xbf, 0xc4, 0x7f, 0xc5, 0x07, 0xe2, 0x38, 0xd6, 0x10, 0x8c, 0x78, 0xe5, 0x2f, 0x84, 0x25, 0x48,
        0x2e, 0x93, 0x88, 0x04, 0x22, 0x11, 0x88, 0x3e, 0x85, 0x63, 0xb0, 0x1a, 0x70, 0x7e, 0x90, 0xac,
        0x96, 0x77, 0xa0, 0x6c, 0x25, 0xba, 0x99, 0x2a, 0x2b, 0x2d, 0x98, 0x88, 0xe2, 0x3c, 0x29, 0x88,
        0xff, 0x36, 0x13, 0x3f, 0x32, 0x99, 0x22, 0x55, 0x26, 0x53, 0x4a, 0x10, 0x6a, 0x70, 0x88, 0x3c,
        0xf4, 0x0d, 0xb0, 0xf4, 0xca, 0xf6, 0x7a, 0x04, 0x44, 0x56, 0x4d, 0x36, 0xa5, 0xcf, 0x88, 0x71,
        0xcb, 0x90, 0xd9, 0x99, 0xf5, 0xcb, 0x15, 0x97, 0x01, 0x1c, 0x02, 0x1f, 0x61, 0xa2, 0x93, 0xdf,
        0x5e, 0x0b, 0x00, 0xc4, 0x21, 0xc9, 0x5b, 0x90, 0x8f, 0x61, 0x09, 0xcf, 0x74, 0x1c, 0xf2, 0x7d,
        0xc1, 0x68, 0xae, 0x09, 0xc6, 0xab, 0xdf, 0xf3, 0x71, 0x6a, 0x10, 0xc7, 0xe8, 0x00, 0x81, 0x07,
        0x4b, 0xcf, 0x7c, 0x69, 0x8b, 0x50, 0xbd, 0x40, 0xfb, 0x0d, 0x5f, 0xf4, 0xbe, 0xf5, 0xc9, 0x66,
        0xc3, 0x49, 0xfc, 0x03, 0xe3, 0xc3, 0x46, 0x4f, 0x36, 0x73, 0x60, 0x02, 0x21, 0x83, 0x8d, 0xc7,
        0x17, 0x62, 0x4c, 0xd5, 0x0d, 0x7b, 0x13, 0x15, 0x1e, 0x3a, 0x13, 0x1c, 0x03, 0x00, 0x86, 0x3e,
        0x1b, 0x27, 0x5b, 0x78, 0x48, 0x98, 0x28, 0x32, 0x82, 0x5c, 0xb2, 0x8a, 0x96, 0x78, 0x61, 0x98,
        0xf5, 0xf2, 0x04, 0xab, 0x9f, 0xff, 0xfd, 0x87, 0x3c, 0xd8, 0x2f, 0x38, 0x42, 0x61, 0x08, 0x0f,
        0x99, 0x59, 0xcb, 0x2b, 0x72, 0xf9, 0xbc, 0x28, 0x93, 0x01, 0x7c, 0x26, 0xd4, 0xff, 0xff, 0xea,
        0x87, 0x64, 0x13, 0x32, 0xe6, 0x31, 0x74, 0xad, 0x0c, 0xdc, 0xb3, 0x19, 0x5e, 0xa0, 0x3c, 0x0b,
        0xe5, 0xdb, 0x26, 0x12, 0xab, 0xb0, 0xa6, 0x44, 0x30, 0x2b, 0x84, 0xab, 0xe2, 0xfc, 0x49, 0x60,
        0x53, 0x2c, 0x2a, 0x6c, 0x2a, 0x67, 0x8a, 0x3f, 0x10, 0x0b, 0x11, 0x4e, 0x1c, 0x78, 0x2b, 0x64,
        0x11, 0x36, 0x5f, 0xa5, 0x12, 0x30, 0xfc, 0x7e, 0x1f, 0x05, 0xf5, 0xf6, 0xf0, 0x7e, 0xc0, 0xe0,
        0x13, 0x03, 0xe6, 0x84, 0x7c, 0xf4, 0xb0, 0x30, 0xe4, 0x33, 0x5c, 0xe0, 0x00, 0x00, 0x00, 0x01,
        0x09, 0x30, 0x00, 0x00, 0x01, 0x41, 0x9a, 0x38, 0x10, 0xe2, 0x24, 0xa1, 0x2f, 0xf3, 0x9b, 0x20,
        0x23, 0xfc, 0x0e, 0x53, 0xb9, 0x9e, 0x89, 0x20, 0x37, 0x25, 0x52, 0xf2, 0x4f, 0x77, 0xf0, 0x0c,
        0x6e, 0x66, 0xc6, 0x88, 0xfd, 0x8e, 0xf1, 0x1f, 0x3c, 0x5a, 0xc0, 0x27, 0xe1, 0xca, 0x77, 0x3d,
        0x6e, 0x7a, 0x00, 0x7c, 0xe5, 0x8e, 0xe0, 0x00, 0x00, 0x00, 0x01, 0x09, 0x30, 0x00, 0x00, 0x01,
        0x41, 0x9a, 0x54, 0x04, 0xbf, 0xcf, 0x0d, 0x7b, 0x14, 0x30, 0x68, 0x9c, 0xbc, 0xc3, 0x69, 0xf0,
        0xa6, 0x5f, 0xc5, 0xe4, 0x9e, 0x94, 0x7f, 0x03, 0xea, 0x14, 0x82, 0xfb, 0x5d, 0x7a, 0x82, 0x4b,
        0xdf, 0x02, 0xe8, 0x96, 0x43, 0xdb, 0xf2, 0xd5, 0xeb, 0x6d, 0xf8, 0x00, 0x00, 0x00, 0x01, 0x09,
        0x30, 0x00, 0x00, 0x01, 0x41, 0x9a, 0x60, 0x2d, 0xfe, 0x79, 0xf4, 0x01, 0x83, 0xba, 0x98, 0x20,
        0x51, 0xb7, 0x61, 0xce, 0xb3, 0xfe, 0x7f, 0x42, 0xd1, 0x63, 0xaf, 0x08, 0x72, 0xff, 0x86, 0xfd,
        0x64, 0x9c, 0x43, 0x9f, 0xc1, 0x23, 0xc6, 0x42, 0x0f, 0xb9, 0xf0, 0xd5, 0x6b, 0x40, 0x27, 0xe0,
        0xd5, 0xdc, 0xf2, 0xf8, 0x77, 0xef, 0x4f, 0xc9, 0x3d, 0xc7, 0xe9, 0x73, 0x4f, 0x80,
    };

    media::H264LoopPlayer player;

    // 1. Rejects null, empty, missing file, corrupt data, and oversized buffers.
    CHECK(!player.openMemory(nullptr, 0));
    CHECK(!player.openMemory(kTinyH264, 0));
    CHECK(!player.openFile("/nonexistent/onboarding_missing.h264"));
    const uint8_t garbage[32] = {0xde, 0xad, 0xbe, 0xef, 0x00, 0x00, 0x00, 0x01, 0xff};
    CHECK(!player.openMemory(garbage, sizeof(garbage)));
    CHECK(!player.openMemory(kTinyH264, media::H264LoopPlayer::kMaxBitstreamBytes + 1));
    CHECK(player.width() == 0 && player.height() == 0 && player.bitstreamBytes() == 0);

    // 2. Opens valid Annex-B stream and eagerly validates frame 0.
    CHECK(player.openMemory(kTinyH264, sizeof(kTinyH264), 24.0));
    CHECK(player.width() == 64 && player.height() == 64);
    CHECK(player.fps() == 24.0);
    CHECK(player.bitstreamBytes() == sizeof(kTinyH264));

    ui::Image frame;
    CHECK(player.advance(1000, frame));
    CHECK(frame.w == 64 && frame.h == 64 && frame.opaque);
    CHECK(frame.px.size() == 64u * 64u);
    CHECK((frame.px[0] >> 24) == 0xFFu);
    const std::vector<uint32_t> frame0Px = frame.px;
    const uint64_t afterFirst = player.decodedFrameCount();
    CHECK(afterFirst >= 1);

    // 3. Frame pacing: calling advance before 1/24s (~41.6ms) returns true without decoding.
    CHECK(player.advance(1015, frame));
    CHECK(player.decodedFrameCount() == afterFirst);

    // 4. Stepping through >4 frames wraps seamlessly across EOF and produces changing pixels.
    bool sawPixelDiff = false;
    uint64_t t = 1000;
    for (int i = 0; i < 8; ++i) {
        t += 50;
        CHECK(player.advance(t, frame));
        CHECK(frame.w == 64 && frame.h == 64);
        if (frame.px != frame0Px) sawPixelDiff = true;
    }
    CHECK(sawPixelDiff);
    CHECK(player.loopCount() >= 1);
    CHECK(player.decodedFrameCount() >= 6);

    // 5. onPause() + large time jump decodes at most 1 frame (no catch-up burst).
    player.onPause();
    const uint64_t beforeJump = player.decodedFrameCount();
    CHECK(player.advance(t + 5000, frame));
    CHECK(player.decodedFrameCount() <= beforeJump + 1);

    // 6. Factory registration round-trip via temp file.
    const std::string tmpH264 = xc::platform::dataDir() + "/test_onboarding_loop.h264";
    CHECK(xc::platform::writeFileAtomic(
        tmpH264, std::string(reinterpret_cast<const char*>(kTinyH264), sizeof(kTinyH264))));
    media::registerOnboardingH264VideoFactory();
    auto viaFactory = ui::createOnboardingVideo(tmpH264, 24.0);
    CHECK(viaFactory != nullptr);
    if (viaFactory) {
        CHECK(viaFactory->width() == 64 && viaFactory->height() == 64);
        viaFactory->release();
    }
    std::remove(tmpH264.c_str());

    // 7. release() frees decoder & bitstream buffers completely.
    player.release();
    CHECK(player.width() == 0 && player.height() == 0 && player.bitstreamBytes() == 0);
    CHECK(!player.advance(t + 6000, frame));

    // 8. B-frame Annex-B stream (has_b_frames=2, 6 frames 64x64) decodes and wraps across
    //    multiple loops without dropping packets on AVERROR(EAGAIN) or stalling.
    static constexpr uint8_t kTinyBFramesH264[] = {
        0x00, 0x00, 0x00, 0x01, 0x09, 0x10, 0x00, 0x00, 0x00, 0x01, 0x67, 0x4d, 0x40, 0x0a, 0xec, 0xa2,
        0x13, 0x60, 0x22, 0x00, 0x00, 0x03, 0x00, 0x02, 0x00, 0x00, 0x03, 0x00, 0x78, 0x1e, 0x24, 0x4b,
        0x2c, 0x00, 0x00, 0x00, 0x01, 0x68, 0xeb, 0xe3, 0xcb, 0x20, 0x00, 0x00, 0x01, 0x06, 0x05, 0xff,
        0xff, 0xa6, 0xdc, 0x45, 0xe9, 0xbd, 0xe6, 0xd9, 0x48, 0xb7, 0x96, 0x2c, 0xd8, 0x20, 0xd9, 0x23,
        0xee, 0xef, 0x78, 0x32, 0x36, 0x34, 0x20, 0x2d, 0x20, 0x63, 0x6f, 0x72, 0x65, 0x20, 0x31, 0x36,
        0x35, 0x20, 0x72, 0x33, 0x32, 0x32, 0x32, 0x20, 0x62, 0x33, 0x35, 0x36, 0x30, 0x35, 0x61, 0x20,
        0x2d, 0x20, 0x48, 0x2e, 0x32, 0x36, 0x34, 0x2f, 0x4d, 0x50, 0x45, 0x47, 0x2d, 0x34, 0x20, 0x41,
        0x56, 0x43, 0x20, 0x63, 0x6f, 0x64, 0x65, 0x63, 0x20, 0x2d, 0x20, 0x43, 0x6f, 0x70, 0x79, 0x6c,
        0x65, 0x66, 0x74, 0x20, 0x32, 0x30, 0x30, 0x33, 0x2d, 0x32, 0x30, 0x32, 0x35, 0x20, 0x2d, 0x20,
        0x68, 0x74, 0x74, 0x70, 0x3a, 0x2f, 0x2f, 0x77, 0x77, 0x77, 0x2e, 0x76, 0x69, 0x64, 0x65, 0x6f,
        0x6c, 0x61, 0x6e, 0x2e, 0x6f, 0x72, 0x67, 0x2f, 0x78, 0x32, 0x36, 0x34, 0x2e, 0x68, 0x74, 0x6d,
        0x6c, 0x20, 0x2d, 0x20, 0x6f, 0x70, 0x74, 0x69, 0x6f, 0x6e, 0x73, 0x3a, 0x20, 0x63, 0x61, 0x62,
        0x61, 0x63, 0x3d, 0x31, 0x20, 0x72, 0x65, 0x66, 0x3d, 0x33, 0x20, 0x64, 0x65, 0x62, 0x6c, 0x6f,
        0x63, 0x6b, 0x3d, 0x31, 0x3a, 0x30, 0x3a, 0x30, 0x20, 0x61, 0x6e, 0x61, 0x6c, 0x79, 0x73, 0x65,
        0x3d, 0x30, 0x78, 0x31, 0x3a, 0x30, 0x78, 0x31, 0x31, 0x31, 0x20, 0x6d, 0x65, 0x3d, 0x68, 0x65,
        0x78, 0x20, 0x73, 0x75, 0x62, 0x6d, 0x65, 0x3d, 0x37, 0x20, 0x70, 0x73, 0x79, 0x3d, 0x31, 0x20,
        0x70, 0x73, 0x79, 0x5f, 0x72, 0x64, 0x3d, 0x31, 0x2e, 0x30, 0x30, 0x3a, 0x30, 0x2e, 0x30, 0x30,
        0x20, 0x6d, 0x69, 0x78, 0x65, 0x64, 0x5f, 0x72, 0x65, 0x66, 0x3d, 0x31, 0x20, 0x6d, 0x65, 0x5f,
        0x72, 0x61, 0x6e, 0x67, 0x65, 0x3d, 0x31, 0x36, 0x20, 0x63, 0x68, 0x72, 0x6f, 0x6d, 0x61, 0x5f,
        0x6d, 0x65, 0x3d, 0x31, 0x20, 0x74, 0x72, 0x65, 0x6c, 0x6c, 0x69, 0x73, 0x3d, 0x31, 0x20, 0x38,
        0x78, 0x38, 0x64, 0x63, 0x74, 0x3d, 0x30, 0x20, 0x63, 0x71, 0x6d, 0x3d, 0x30, 0x20, 0x64, 0x65,
        0x61, 0x64, 0x7a, 0x6f, 0x6e, 0x65, 0x3d, 0x32, 0x31, 0x2c, 0x31, 0x31, 0x20, 0x66, 0x61, 0x73,
        0x74, 0x5f, 0x70, 0x73, 0x6b, 0x69, 0x70, 0x3d, 0x31, 0x20, 0x63, 0x68, 0x72, 0x6f, 0x6d, 0x61,
        0x5f, 0x71, 0x70, 0x5f, 0x6f, 0x66, 0x66, 0x73, 0x65, 0x74, 0x3d, 0x2d, 0x32, 0x20, 0x74, 0x68,
        0x72, 0x65, 0x61, 0x64, 0x73, 0x3d, 0x32, 0x20, 0x6c, 0x6f, 0x6f, 0x6b, 0x61, 0x68, 0x65, 0x61,
        0x64, 0x5f, 0x74, 0x68, 0x72, 0x65, 0x61, 0x64, 0x73, 0x3d, 0x31, 0x20, 0x73, 0x6c, 0x69, 0x63,
        0x65, 0x64, 0x5f, 0x74, 0x68, 0x72, 0x65, 0x61, 0x64, 0x73, 0x3d, 0x30, 0x20, 0x6e, 0x72, 0x3d,
        0x30, 0x20, 0x64, 0x65, 0x63, 0x69, 0x6d, 0x61, 0x74, 0x65, 0x3d, 0x31, 0x20, 0x69, 0x6e, 0x74,
        0x65, 0x72, 0x6c, 0x61, 0x63, 0x65, 0x64, 0x3d, 0x30, 0x20, 0x62, 0x6c, 0x75, 0x72, 0x61, 0x79,
        0x5f, 0x63, 0x6f, 0x6d, 0x70, 0x61, 0x74, 0x3d, 0x30, 0x20, 0x63, 0x6f, 0x6e, 0x73, 0x74, 0x72,
        0x61, 0x69, 0x6e, 0x65, 0x64, 0x5f, 0x69, 0x6e, 0x74, 0x72, 0x61, 0x3d, 0x30, 0x20, 0x62, 0x66,
        0x72, 0x61, 0x6d, 0x65, 0x73, 0x3d, 0x32, 0x20, 0x62, 0x5f, 0x70, 0x79, 0x72, 0x61, 0x6d, 0x69,
        0x64, 0x3d, 0x32, 0x20, 0x62, 0x5f, 0x61, 0x64, 0x61, 0x70, 0x74, 0x3d, 0x31, 0x20, 0x62, 0x5f,
        0x62, 0x69, 0x61, 0x73, 0x3d, 0x30, 0x20, 0x64, 0x69, 0x72, 0x65, 0x63, 0x74, 0x3d, 0x31, 0x20,
        0x77, 0x65, 0x69, 0x67, 0x68, 0x74, 0x62, 0x3d, 0x31, 0x20, 0x6f, 0x70, 0x65, 0x6e, 0x5f, 0x67,
        0x6f, 0x70, 0x3d, 0x30, 0x20, 0x77, 0x65, 0x69, 0x67, 0x68, 0x74, 0x70, 0x3d, 0x32, 0x20, 0x6b,
        0x65, 0x79, 0x69, 0x6e, 0x74, 0x3d, 0x36, 0x20, 0x6b, 0x65, 0x79, 0x69, 0x6e, 0x74, 0x5f, 0x6d,
        0x69, 0x6e, 0x3d, 0x31, 0x20, 0x73, 0x63, 0x65, 0x6e, 0x65, 0x63, 0x75, 0x74, 0x3d, 0x34, 0x30,
        0x20, 0x69, 0x6e, 0x74, 0x72, 0x61, 0x5f, 0x72, 0x65, 0x66, 0x72, 0x65, 0x73, 0x68, 0x3d, 0x30,
        0x20, 0x72, 0x63, 0x5f, 0x6c, 0x6f, 0x6f, 0x6b, 0x61, 0x68, 0x65, 0x61, 0x64, 0x3d, 0x36, 0x20,
        0x72, 0x63, 0x3d, 0x63, 0x72, 0x66, 0x20, 0x6d, 0x62, 0x74, 0x72, 0x65, 0x65, 0x3d, 0x31, 0x20,
        0x63, 0x72, 0x66, 0x3d, 0x32, 0x33, 0x2e, 0x30, 0x20, 0x71, 0x63, 0x6f, 0x6d, 0x70, 0x3d, 0x30,
        0x2e, 0x36, 0x30, 0x20, 0x71, 0x70, 0x6d, 0x69, 0x6e, 0x3d, 0x30, 0x20, 0x71, 0x70, 0x6d, 0x61,
        0x78, 0x3d, 0x36, 0x39, 0x20, 0x71, 0x70, 0x73, 0x74, 0x65, 0x70, 0x3d, 0x34, 0x20, 0x69, 0x70,
        0x5f, 0x72, 0x61, 0x74, 0x69, 0x6f, 0x3d, 0x31, 0x2e, 0x34, 0x30, 0x20, 0x61, 0x71, 0x3d, 0x31,
        0x3a, 0x31, 0x2e, 0x30, 0x30, 0x00, 0x80, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x00, 0x77, 0x09,
        0x4f, 0x15, 0xe1, 0x87, 0xff, 0x87, 0x56, 0x4c, 0x6c, 0x45, 0xb1, 0x1c, 0x0d, 0xf0, 0xbd, 0x58,
        0x63, 0xc1, 0x5e, 0x0a, 0x55, 0x0d, 0x66, 0xf6, 0x2d, 0x3d, 0x2f, 0x3b, 0x4c, 0xdd, 0x75, 0xde,
        0x70, 0xe3, 0x8d, 0x05, 0x7d, 0x03, 0x09, 0x5a, 0xd8, 0x9c, 0x0a, 0xfc, 0x95, 0x42, 0xa2, 0x65,
        0xf4, 0x62, 0x82, 0x6a, 0x62, 0x1d, 0xaa, 0xe5, 0x6e, 0x04, 0x25, 0x7d, 0x83, 0xe8, 0x53, 0xc9,
        0x54, 0xbb, 0x15, 0x18, 0xad, 0x9f, 0xa3, 0x96, 0xbe, 0x88, 0x97, 0xc3, 0xe7, 0x76, 0xb5, 0xfa,
        0xb2, 0x8c, 0xa3, 0xd1, 0x3c, 0x0f, 0xd0, 0x2c, 0x88, 0x61, 0x0b, 0x51, 0x10, 0x05, 0x4d, 0x91,
        0x45, 0xb6, 0x06, 0xb3, 0x5b, 0x28, 0x36, 0x82, 0x4a, 0xdb, 0x95, 0xdd, 0x9a, 0x5d, 0xd6, 0xb3,
        0xbe, 0xab, 0xcb, 0x19, 0xda, 0x86, 0xfe, 0x6f, 0xfc, 0x7e, 0xa0, 0xf4, 0x86, 0x52, 0xd1, 0x49,
        0x4f, 0x6b, 0x9c, 0xef, 0x10, 0xdb, 0x16, 0x08, 0xf9, 0xe7, 0x01, 0x23, 0xa4, 0xf3, 0xaa, 0xc5,
        0xef, 0x90, 0x82, 0x31, 0x1e, 0x87, 0x8d, 0x67, 0xe4, 0xd2, 0xfa, 0xb1, 0xdf, 0x79, 0x9e, 0x3e,
        0x46, 0x39, 0x5b, 0x2e, 0x11, 0xe9, 0x28, 0x08, 0x71, 0x9f, 0xba, 0xe1, 0x5a, 0xcd, 0xc8, 0xb3,
        0x0e, 0xd0, 0xa8, 0x68, 0xdc, 0xe2, 0x90, 0x04, 0x78, 0xfe, 0x51, 0x21, 0xc1, 0x21, 0xa7, 0x82,
        0xe6, 0xe2, 0x64, 0x8b, 0x53, 0xc0, 0xde, 0x9f, 0xfd, 0x86, 0x00, 0x03, 0x97, 0x7e, 0xf8, 0x76,
        0x04, 0xd5, 0x57, 0xce, 0xef, 0x86, 0x64, 0xee, 0x57, 0x6d, 0x56, 0xcf, 0x70, 0x62, 0x2a, 0x62,
        0xaf, 0xa1, 0xdd, 0x82, 0x68, 0x96, 0x87, 0x25, 0x92, 0x53, 0x50, 0x91, 0x8f, 0x60, 0xf2, 0xf3,
        0x8f, 0x6b, 0x18, 0x8a, 0x56, 0xfb, 0x91, 0x82, 0x77, 0x6e, 0xcc, 0x04, 0xe7, 0x79, 0xd8, 0x6f,
        0x73, 0xe2, 0xe6, 0xa9, 0x15, 0xd1, 0xdc, 0x1f, 0xd8, 0x8e, 0x46, 0x7b, 0x78, 0x0b, 0x12, 0x9a,
        0x41, 0x8f, 0x4b, 0x1d, 0x84, 0xc2, 0xe7, 0x78, 0xba, 0xc9, 0xca, 0xe5, 0xfc, 0x1f, 0x89, 0x08,
        0xa0, 0xed, 0xa2, 0x87, 0x4d, 0xfb, 0xb9, 0xd0, 0xf8, 0x28, 0x91, 0x03, 0x0c, 0xf6, 0xf5, 0xd1,
        0x44, 0x63, 0x88, 0x61, 0x1f, 0x74, 0x56, 0x9a, 0x65, 0x9b, 0x07, 0xe2, 0xd6, 0xed, 0xeb, 0x68,
        0x10, 0xc1, 0x05, 0x0b, 0xfe, 0xec, 0x5d, 0x78, 0x57, 0xe9, 0xb9, 0x01, 0xf1, 0xd0, 0xce, 0x56,
        0xc0, 0x51, 0x00, 0x48, 0x65, 0xec, 0xef, 0xfe, 0x2a, 0xd2, 0xd2, 0xc4, 0x47, 0x9d, 0x0e, 0x6d,
        0x4f, 0x7d, 0x99, 0x87, 0x56, 0x6b, 0x99, 0x62, 0x0c, 0x9b, 0x59, 0x04, 0xfc, 0x63, 0x5c, 0xe0,
        0x5e, 0x3d, 0x3b, 0x8a, 0xbe, 0x4a, 0xd6, 0x59, 0xb6, 0x24, 0xa3, 0x73, 0xc4, 0xbe, 0x95, 0x4f,
        0xa5, 0x27, 0x19, 0x7e, 0x8a, 0x9a, 0xc0, 0xcf, 0xdd, 0xb1, 0x28, 0x97, 0x00, 0xa1, 0x7d, 0x44,
        0xcf, 0xb0, 0x42, 0xcc, 0x24, 0x13, 0x6f, 0x96, 0x2b, 0xb7, 0x0b, 0x0f, 0x0f, 0x54, 0xdd, 0xd8,
        0x12, 0xeb, 0xda, 0x4e, 0x61, 0xa7, 0x81, 0x63, 0xb3, 0xbc, 0x3c, 0x9f, 0x40, 0xed, 0x4c, 0xec,
        0x0c, 0x38, 0xa6, 0x01, 0x2e, 0xa6, 0x4e, 0xfd, 0xf0, 0x7f, 0x82, 0x38, 0x2c, 0x7d, 0xe3, 0xfa,
        0x5a, 0x39, 0x77, 0xa0, 0xf0, 0xf1, 0x31, 0x56, 0x14, 0x59, 0x70, 0xbf, 0x44, 0x66, 0x8c, 0xaf,
        0x87, 0x1b, 0xae, 0x66, 0x8b, 0x47, 0x7a, 0x8b, 0x72, 0xfd, 0x80, 0x26, 0xf4, 0x10, 0xa5, 0x21,
        0xe0, 0x47, 0x35, 0xe6, 0x09, 0x4e, 0x79, 0xce, 0x65, 0xf4, 0x31, 0xd9, 0xd7, 0xab, 0x1c, 0xfa,
        0xad, 0xfe, 0x28, 0x1c, 0x37, 0x6b, 0xf3, 0xc6, 0x25, 0x04, 0x1f, 0x1a, 0xf6, 0x6f, 0x34, 0x00,
        0x3d, 0x52, 0xee, 0xd7, 0x78, 0x7c, 0x54, 0x5d, 0xc5, 0xff, 0x70, 0xdb, 0x8d, 0xf6, 0xc7, 0x2a,
        0x8e, 0x14, 0xa4, 0xa4, 0x37, 0x60, 0xa4, 0xd9, 0x3b, 0x9c, 0xc4, 0x6b, 0xf5, 0x08, 0xe0, 0xa0,
        0xc0, 0x29, 0x56, 0xe8, 0x53, 0x33, 0xcd, 0x4c, 0xcc, 0xc3, 0xdd, 0xc3, 0x02, 0x0a, 0x61, 0xe5,
        0xf3, 0xc2, 0x3e, 0x72, 0x89, 0xed, 0xcb, 0x9b, 0x20, 0x2d, 0x8c, 0xdc, 0x01, 0xf3, 0xeb, 0x06,
        0xe9, 0xba, 0x5f, 0xa5, 0x3b, 0x45, 0x1c, 0xe6, 0x55, 0xbd, 0xe1, 0xc2, 0xbf, 0x6b, 0x68, 0xb1,
        0x0b, 0x38, 0x36, 0x35, 0x3b, 0xea, 0x15, 0x3c, 0x70, 0xe5, 0x91, 0x50, 0xf9, 0x2e, 0x96, 0x96,
        0x2e, 0x29, 0xbd, 0xfb, 0x6b, 0xf0, 0x41, 0xc8, 0xd9, 0x57, 0xb4, 0x40, 0x00, 0x0d, 0x09, 0x6e,
        0xe6, 0xc2, 0xec, 0x8d, 0xd0, 0x87, 0x97, 0x97, 0xfc, 0x37, 0xb2, 0x23, 0x07, 0x08, 0x82, 0xd5,
        0x59, 0x49, 0x81, 0x00, 0x00, 0x00, 0x01, 0x09, 0x30, 0x00, 0x00, 0x01, 0x41, 0x9a, 0x23, 0x6c,
        0x42, 0x5f, 0x17, 0x66, 0xbf, 0xfe, 0x21, 0x9f, 0xdb, 0x30, 0xa9, 0x58, 0xc4, 0xc0, 0x00, 0x00,
        0x00, 0x01, 0x09, 0x50, 0x00, 0x00, 0x01, 0x41, 0x9e, 0x41, 0x78, 0x85, 0xbf, 0x69, 0xc1, 0x00,
        0x00, 0x00, 0x01, 0x09, 0x50, 0x00, 0x00, 0x01, 0x01, 0x9e, 0x62, 0x6a, 0x43, 0x1f, 0x6e, 0xc0,
        0x00, 0x00, 0x00, 0x01, 0x09, 0x30, 0x00, 0x00, 0x01, 0x41, 0x9a, 0x65, 0x49, 0xa8, 0x41, 0x68,
        0x99, 0x4c, 0x14, 0xf0, 0xc7, 0x24, 0xf2, 0xcb, 0x61, 0x79, 0x84, 0x14, 0xac, 0x04, 0xe9, 0x00,
        0x00, 0x00, 0x01, 0x09, 0x50, 0x00, 0x00, 0x01, 0x01, 0x9e, 0x84, 0x6a, 0x43, 0x1f, 0x6e, 0xc1,
    };
    {
        media::H264LoopPlayer bPlayer;
        CHECK(bPlayer.openMemory(kTinyBFramesH264, sizeof(kTinyBFramesH264), 30.0));
        CHECK(bPlayer.width() == 64 && bPlayer.height() == 64);
        CHECK(bPlayer.fps() == 30.0);
        ui::Image bFrame;
        uint64_t bt = 1000;
        CHECK(bPlayer.advance(bt, bFrame));
        for (int i = 0; i < 14; ++i) {
            bt += 40;
            CHECK(bPlayer.advance(bt, bFrame));
            CHECK(bFrame.w == 64 && bFrame.h == 64);
        }
        CHECK(bPlayer.loopCount() >= 2);
        CHECK(bPlayer.decodedFrameCount() >= 14);
        bPlayer.release();
    }

    // 9. Leading malformed bytes before SPS/PPS/IDR still wrap cleanly across EOF.
    {
        std::vector<uint8_t> prefixed = {0x00, 0x00, 0x00, 0x01, 0x41, 0xff, 0xee, 0xdd};
        prefixed.insert(prefixed.end(), kTinyH264, kTinyH264 + sizeof(kTinyH264));
        media::H264LoopPlayer pPlayer;
        CHECK(pPlayer.openMemory(prefixed.data(), prefixed.size(), 24.0));
        ui::Image pFrame;
        uint64_t pt = 1000;
        CHECK(pPlayer.advance(pt, pFrame));
        for (int i = 0; i < 8; ++i) {
            pt += 50;
            CHECK(pPlayer.advance(pt, pFrame));
        }
        CHECK(pPlayer.loopCount() >= 1);
        pPlayer.release();
    }

    // 10. Timestamp nowMs == 0 must not trigger an uninitialized sentinel stall on the next frame.
    {
        media::H264LoopPlayer zPlayer;
        CHECK(zPlayer.openMemory(kTinyH264, sizeof(kTinyH264), 24.0));
        ui::Image zFrame;
        CHECK(zPlayer.advance(0, zFrame));
        CHECK(zPlayer.decodedFrameCount() == 1);
        CHECK(zPlayer.advance(50, zFrame));
        CHECK(zPlayer.decodedFrameCount() == 2);
        zPlayer.release();
    }

    // 11. Real H264LoopPlayer wired inside OnboardingAnimator: focus-switch pause/resume,
    //     no double-pacing frame drop when polled at 40 ms vs 42 ms, and 0-byte release.
    {
        auto realVid = std::make_unique<media::H264LoopPlayer>();
        CHECK(realVid->openMemory(kTinyH264, sizeof(kTinyH264), 24.0));
        const media::H264LoopPlayer* vidPtr = realVid.get();

        ui::OnboardingAnimator anim;
        anim.initFromImagesForTest(ui::Image{}, ui::Image{}, std::move(realVid), nullptr);
        CHECK(anim.hasVideo(0));
        CHECK(anim.isProceduralActive(1));

        // Initial delivery at t=0 + early poll at t=40 (before 42 ms 24fps cadence) must NOT
        // consume the next window; t=42 immediately decodes frame 2.
        CHECK(anim.step(0, 0));
        CHECK(vidPtr->decodedFrameCount() == 1);
        CHECK(!anim.step(0, 40));
        CHECK(vidPtr->decodedFrameCount() == 1);
        CHECK(anim.step(0, 42));
        CHECK(vidPtr->decodedFrameCount() == 2);

        // Switching to procedural GFN side pauses Xbox video; stepping GFN leaves Xbox frozen.
        CHECK(anim.step(1, 90));
        CHECK(anim.step(1, 140));
        CHECK(vidPtr->decodedFrameCount() == 2);

        // Returning to Xbox resumes without jumping, then loops smoothly and frees 100% on release.
        CHECK(anim.step(0, 200));
        uint64_t t = 200;
        for (int i = 0; i < 6; ++i) {
            t += 45;
            CHECK(anim.step(0, t));
        }
        CHECK(vidPtr->loopCount() >= 1);
        anim.release();
        CHECK(anim.estimatedBytes() == 0);
        CHECK(!anim.isLoaded());
    }
}

static void testLoftAudioToggleAndLoudnessAndSfxResilience() {
    using namespace xc::media;

    // 1. LoftAudioScene audio/music/SFX intent separation
    LoftAudioScene quietApt{};
    quietApt.track = LoftTrack::Apartment;
    quietApt.musicEnabled = false;
    CHECK(!quietApt.wantsMusic());
    CHECK(!quietApt.wantsSfx());
    CHECK(!quietApt.wantsAudio());

    LoftAudioScene mutedKart{};
    mutedKart.track = LoftTrack::KartPsbox;
    mutedKart.musicEnabled = false;
    mutedKart.kart.inRace = true;
    mutedKart.kart.active = true;
    mutedKart.kart.throttle = true;
    mutedKart.kart.speed = 0.8f;
    CHECK(!mutedKart.wantsMusic());
    CHECK(mutedKart.wantsSfx());
    CHECK(mutedKart.wantsAudio());

    LoftAudioScene mutedCards{};
    mutedCards.track = LoftTrack::Poker;
    mutedCards.musicEnabled = false;
    mutedCards.cards.active = true;
    mutedCards.cards.draw = true;
    CHECK(!mutedCards.wantsMusic());
    CHECK(mutedCards.wantsSfx());
    CHECK(mutedCards.wantsAudio());

    // 2. Loudness normalization: Poker must be attenuated well below Apartment gain
    //    (compensating its +7.85 dB raw level) and Kart throttle ducking must reduce gain.
    KartAudioState idleKart{};
    KartAudioState throttleKart{};
    throttleKart.active = true;
    throttleKart.throttle = true;
    const float loftG = loftMusicSceneGain(LoftTrack::Apartment, idleKart);
    const float pokerG = loftMusicSceneGain(LoftTrack::Poker, idleKart);
    const float canionIdleG = loftMusicSceneGain(LoftTrack::KartCanion, idleKart);
    const float canionThrottleG = loftMusicSceneGain(LoftTrack::KartCanion, throttleKart);
    CHECK(loftG > 0.25f && loftG <= 0.35f);
    CHECK(pokerG > 0.08f && pokerG < 0.16f);
    CHECK(pokerG < loftG * 0.5f);
    CHECK(canionIdleG > 0.25f);
    CHECK(canionThrottleG < canionIdleG);

    // 3. Runtime verification: muted music with active Kart SFX still starts audio
    //    and pushes frames into audioQueue() (music toggle never kills SFX).
    audioStop();
    audioQueue().clear();
    updateLoftMusic(mutedKart);
    bool pushed = false;
    for (int i = 0; i < 60; ++i) {
        if (audioQueue().queuedFrames() > 0) {
            pushed = true;
            break;
        }
        platform::sleepMs(10);
    }
    CHECK(pushed);

    // Cleanly stop Loft audio and verify worker can restart cleanly afterward.
    updateLoftMusic(LoftAudioScene{});
    for (int i = 0; i < 50 && audioQueue().isOpen(); ++i) {
        platform::sleepMs(10);
    }
    stopLoftMusic();

    audioQueue().clear();
    updateLoftMusic(mutedKart);
    bool restarted = false;
    for (int i = 0; i < 60; ++i) {
        if (audioQueue().queuedFrames() > 0) {
            restarted = true;
            break;
        }
        platform::sleepMs(10);
    }
    CHECK(restarted);
    updateLoftMusic(LoftAudioScene{});
    for (int i = 0; i < 50 && audioQueue().isOpen(); ++i) {
        platform::sleepMs(10);
    }
    stopLoftMusic();
    audioStop();
}

static void testPs4VideoQualityFilters() {
#if defined(__SSE2__)
    using namespace xc::display::ps4;
    auto red = [](uint32_t px) { return static_cast<int>(px & 0xFFu); };
    auto green = [](uint32_t px) { return static_cast<int>((px >> 8) & 0xFFu); };
    auto blue = [](uint32_t px) { return static_cast<int>((px >> 16) & 0xFFu); };
    auto alpha = [](uint32_t px) { return static_cast<int>((px >> 24) & 0xFFu); };
    const ColorK k = makeColorK(0);  // BT.709 limited

    // 1. Bilinear chroma upsampling (1080p 1:1) smoothly blends across a chroma step
    //    and handles x==0 and x==1912 boundaries with alpha == 0xFF everywhere.
    {
        constexpr int W = 1920;
        constexpr int H = 4;
        std::vector<uint8_t> yPlane(W * H, 128);
        std::vector<uint8_t> uvPlane(W * (H / 2), 128);
        for (int r = 0; r < H / 2; ++r) {
            for (int x = 960; x < W; x += 2) {
                uvPlane[r * W + x + 0] = 128;  // U
                uvPlane[r * W + x + 1] = 180;  // V (moderate red, unclipped at Y=128)
            }
        }
        std::vector<uint32_t> dst(W, 0);
        convertNv12Row1080<false>(k, yPlane.data(), uvPlane.data(), W, W, 1, 0, dst.data());
        for (int x = 0; x < W; ++x) CHECK(alpha(dst[x]) == 0xFF);
        // Pixel 958 is neutral even pair; 960 is red even pair;
        // odd pixel 959 must sit near the exact midpoint (not duplicated nearest-neighbor).
        const int rLeft = red(dst[958]);
        const int rMid = red(dst[959]);
        const int rRight = red(dst[960]);
        CHECK(rRight > rLeft + 80);
        CHECK(rMid > rLeft + 30 && rMid < rRight - 30);
        (void)green;
        (void)blue;
    }

    // 2. CAS-lite luma sharpening boosts edge contrast and clamps extreme overshoot safely.
    {
        constexpr int W = 1920;
        constexpr int H = 4;
        std::vector<uint8_t> yPlane(W * H, 60);
        std::vector<uint8_t> uvPlane(W * (H / 2), 128);
        for (int r = 0; r < H; ++r) {
            for (int x = 960; x < W; ++x) yPlane[r * W + x] = 180;
        }
        std::vector<uint32_t> base(W, 0), med(W, 0), high(W, 0);
        convertNv12Row1080<false>(k, yPlane.data(), uvPlane.data(), W, W, 1, 0, base.data());
        convertNv12Row1080<false>(k, yPlane.data(), uvPlane.data(), W, W, 1, 128, med.data());
        convertNv12Row1080<false>(k, yPlane.data(), uvPlane.data(), W, W, 1, 256, high.data());
        // Edge contrast strictly increases with sharpness (dark side darker, bright side brighter).
        CHECK(red(med[959]) < red(base[959]));
        CHECK(red(med[960]) > red(base[960]));
        CHECK(red(high[959]) <= red(med[959]));
        CHECK(red(high[960]) >= red(med[960]));

        // Pure 0 -> 255 edge must never wrap around or overflow int16.
        for (int r = 0; r < H; ++r) {
            for (int x = 0; x < 960; ++x) yPlane[r * W + x] = 0;
            for (int x = 960; x < W; ++x) yPlane[r * W + x] = 255;
        }
        convertNv12Row1080<false>(k, yPlane.data(), uvPlane.data(), W, W, 1, 256, high.data());
        CHECK(red(high[959]) == 0);
        CHECK(red(high[960]) == 255);
    }

    // 3. Bilinear 720p -> 1080p triple-row emits true vertical & horizontal midpoints.
    {
        constexpr int W = 1280;
        constexpr int H = 4;
        std::vector<uint8_t> yPlane(W * H, 0);
        std::vector<uint8_t> uvPlane(W * (H / 2), 128);
        for (int x = 0; x < W; ++x) {
            yPlane[0 * W + x] = (x % 2 == 0) ? 40 : 120;   // sy0 alternating dark/mid
            yPlane[1 * W + x] = (x % 2 == 0) ? 160 : 220;  // sy1 brighter alternating
        }
        std::vector<uint32_t> row0(1920, 0), row1(1920, 0), row2(1920, 0);
        convertNv12TripleRow720to1080<false>(k, yPlane.data(), uvPlane.data(), W, W, 0, 1, 0,
                                             row0.data(), row1.data(), row2.data());
        for (int x = 0; x < 1920; ++x) {
            CHECK(alpha(row0[x]) == 0xFF);
            CHECK(alpha(row1[x]) == 0xFF);
            CHECK(alpha(row2[x]) == 0xFF);
        }
        // Horizontal midpoint at dx=1 must lie strictly between dx=0 (p0) and dx=2 (p1).
        CHECK(red(row0[1]) > red(row0[0]) + 20 && red(row0[1]) < red(row0[2]) - 20);
        // Vertical midpoint row1[0] must lie strictly between row0[0] and row2[0].
        CHECK(red(row1[0]) > red(row0[0]) + 40 && red(row1[0]) < red(row2[0]) - 40);
    }
#endif
}

void runMediaTests() {
    testAutoDeband();
    testAudioEncoder();
    testAudioDecoderEmptyPacket();
    testAudioDecoderPlc();
    testAudioGapLossConcealment();
    testVideoDecoder();
    testDrawNv12();
    testAudioQueueLatency();
    testAudioQueue();
    testMicPipeline();
    testVoiceRouting();
    testAudioToHaptics();
    testPs4VideoPipelineAndSse2Converter();
    testAndroidLifecycleAndMedia();
    testHwPictureContract();
    testPreIdrHwKeyframeGate();
    testAudioOutputPortController();
    testBurstDecodeAndAudioCutAheadStress();
    testPs4HwDecoderPolicy();
    testPs4OverlayPoolAndCanvasReuse();
    testVideoDecoderHevc();
    testH264LoopPlayer();
    testLoftAudioToggleAndLoudnessAndSfxResilience();
    testPs4VideoQualityFilters();
}
