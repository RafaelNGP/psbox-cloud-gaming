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
#include "app/worker_internal.h"
#include "auth/account_seal.h"
#include "auth/auth_manager.h"
#include "auth/msa.h"
#include "auth/xbox_live.h"
#include "display/display.h"
#include "display/gpu.h"
#include "gfn/gfn_session.h"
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
#include "media/audio_out.h"
#include "media/audio_queue.h"
#include "media/decoder.h"
#include "media/hw_decoder.h"
#include "net/http.h"
#include "net/socket.h"
#include "net/websocket.h"
#include "platform/handheld.h"
#include "platform/platform.h"
#include "util/poll_policy.h"
#include "platform/toasts.h"
#include "stream/gfn_input.h"
#include "stream/h264_receiver.h"
#include "stream/input_packet.h"
#include "stream/rtcp_reporter.h"
#include "stream/stream_session.h"
#include "stream/stream_transport.h"
#include "stream/video_repair.h"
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

#include <rtc/rtc.hpp>

#include <algorithm>
#include <atomic>
#include <cfenv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace xc::app::testing {
void setStreamPlayerTestHooksEnabled(bool enabled);
bool attachSessionForTest(StreamPlayer& player, std::shared_ptr<xc::stream::StreamSession> session);
bool setResolutionTimeoutsForTest(StreamPlayer& player, uint64_t inbandMs, uint64_t postReconnectMs);
}  // namespace xc::app::testing

using namespace xc;

static void testInputPacket() {
    using namespace stream;
    auto meta = clientMetadataReport(0, 0.0, 1);
    CHECK(meta.size() == 15 && meta[0] == 8 && meta[1] == 0 && meta[14] == 1);

    GamepadFrame f;
    f.buttons = kA | kDPadUp;
    f.leftX = 1.0f;
    f.leftY = -1.0f;
    f.rightTrigger = 1.0f;
    auto p = gamepadReport(7, 1.5, f);
    CHECK(p.size() == 38);
    CHECK(p[0] == 2 && p[2] == 7 && p[3] == 0);
    CHECK(p[13] == 0x3f && p[12] == 0xf8);  // 1.5 as little-endian float64
    CHECK(p[14] == 1 && p[15] == 0);        // one frame, gamepad 0
    CHECK(p[16] == 0x10 && p[17] == 0x01);  // A | DPadUp
    CHECK(p[18] == 0xff && p[19] == 0x7f);  // left X = 32767
    CHECK(p[20] == 0x01 && p[21] == 0x80);  // left Y = -32767
    CHECK(p[28] == 0xff && p[29] == 0xff);  // right trigger
    CHECK(gamepadPhysicality(f) == 0x000e1001);
    CHECK(p[30] == 0x01 && p[31] == 0x10 && p[32] == 0x0e && p[33] == 0x00);  // physicality LE
    CHECK(p[34] == 0 && p[35] == 0 && p[36] == 0 && p[37] == 0);              // virtual physicality LE = 0

    GamepadFrame idle;
    CHECK(gamepadPhysicality(idle) == 0);
    auto pIdle = gamepadReport(8, 2.0, idle);
    CHECK(pIdle[30] == 0 && pIdle[31] == 0 && pIdle[32] == 0 && pIdle[33] == 0);
    CHECK(pIdle[34] == 0 && pIdle[35] == 0 && pIdle[36] == 0 && pIdle[37] == 0);

    FrameMetadata fm;
    fm.serverDataKey = 0x01020304;
    fm.firstPacketArrivalMs = 100.0;
    fm.submittedMs = 100.05;
    fm.decodedMs = 102.5;
    fm.renderedMs = 110.0;
    auto md = metadataReport(9, 111.0, {fm});
    CHECK(md.size() == 14 + 1 + 28);
    CHECK(md[0] == 1 && md[1] == 0 && md[2] == 9 && md[14] == 1);
    CHECK(md[15] == 0x04 && md[18] == 0x01);                  // RTP timestamp, little-endian
    CHECK(md[19] == 0xE8 && md[20] == 0x03);                  // 100 ms = 1000 tenths
    CHECK(md[27] == 0x01 && md[28] == 0x04);                  // 102.5 ms = 1025
    CHECK(md[39] == 0x56 && md[40] == 0x04);                  // report time 111 ms = 1110

    uint8_t vib[13] = {128, 0, 0, 0, 50, 25, 0, 0, 0x10, 0x00, 0, 0, 1};
    Vibration v;
    CHECK(parseVibration(vib, sizeof vib, v) && v.leftMotor == 50 && v.rightMotor == 25 && v.durationMs == 16);
    uint8_t sm[10] = {16, 0, 0x38, 0x04, 0, 0, 0x80, 0x07, 0, 0};
    uint32_t w = 0, h = 0;
    CHECK(parseServerMetadata(sm, sizeof sm, w, h) && w == 1920 && h == 1080);
}

static void testTeredo() {
    std::string ip;
    int port = 0;
    // RFC 4380 example: server 65.54.227.120, client 192.0.2.45:40000.
    CHECK(stream::decodeTeredo("2001:0:4136:e378:8000:63bf:3fff:fdd2", ip, port));
    CHECK(ip == "192.0.2.45" && port == 40000);
    CHECK(!stream::decodeTeredo("2a01::1", ip, port));
    CHECK(!stream::decodeTeredo("10.0.0.1", ip, port));
}

static void testHostPacer() {
    // Five a second per Microsoft host; other hosts never wait; a 429 holds
    // the host for its Retry-After (30 s at most).
    net::HostPacer p;
    CHECK(p.reserve("xgpuweb.gssv-play-prod.xboxlive.com", 1000) == 0);
    CHECK(p.reserve("xgpuweb.gssv-play-prod.xboxlive.com", 1000) == 200);
    CHECK(p.reserve("xgpuweb.gssv-play-prod.xboxlive.com", 1100) == 300);
    CHECK(p.reserve("titlehub.xboxlive.com", 1100) == 0);  // its own slots
    CHECK(p.reserve("login.live.com", 5000) == 0 && p.reserve("login.live.com", 5000) == 200);
    for (int i = 0; i < 10; ++i) CHECK(p.reserve("store-images.s-microsoft.com", 1000) == 0);
    CHECK(!net::HostPacer::paced("evilxboxlive.com") && net::HostPacer::paced("a.xboxlive.com"));
    p.throttled("peoplehub.xboxlive.com", 7, 10000);
    CHECK(p.reserve("peoplehub.xboxlive.com", 10000) == 7000);
    p.throttled("peoplehub.xboxlive.com", 3600, 20000);
    CHECK(p.reserve("peoplehub.xboxlive.com", 20000) == 30000);
    p.throttled("store-images.s-microsoft.com", 60, 0);
    CHECK(p.reserve("store-images.s-microsoft.com", 0) == 0);
}

static void testH264LossWaitFollowsRtt() {
    xc::stream::VideoReceiveStats stats;
    xc::stream::H264Receiver rx([] {}, stats);
    CHECK(rx.lossWaitMs() == 90 && rx.renackMs() == 50);
    rx.setRttMs(15);  // dynamic low-RTT adaptation (< 30 ms): lossWait 60 ms, renack 25 ms
    CHECK(rx.lossWaitMs() == 60 && rx.renackMs() == 25);
    rx.setRttMs(68);  // issue #317 (PS4): 166 ms, a second NACK after 78
    CHECK(rx.lossWaitMs() == 166 && rx.renackMs() == 78);
    rx.setRttMs(141);  // issue #342: 300 ms at most
    CHECK(rx.lossWaitMs() == 300 && rx.renackMs() == 151);
    rx.setRttMs(-1);  // not measured any more: the default again
    CHECK(rx.lossWaitMs() == 90);
}

// The motors of a USB pad: each kind's own packet, strengths in its own scale.

static void testH264Resync() {
    xc::stream::VideoReceiveStats stats;
    int keyframeAsks = 0;
    xc::stream::H264Receiver rx([&] { ++keyframeAsks; }, stats, 150);
    auto packet = [](uint16_t seq, uint32_t ts, bool marker, uint8_t nal) {
        std::vector<uint8_t> b = {0x80, static_cast<uint8_t>((marker ? 0x80 : 0) | 102),
                                  static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq),
                                  static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                                  static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts), 0, 0, 0, 7,
                                  nal, 0xAA, 0xBB};
        return rtc::make_message(reinterpret_cast<const std::byte*>(b.data()),
                                 reinterpret_cast<const std::byte*>(b.data()) + b.size());
    };
    size_t keyframesOut = 0, framesOut = 0;
    auto feed = [&](rtc::message_vector in) {
        rx.incoming(in, [](rtc::message_ptr) { return true; });
        for (const auto& m : in) {
            ++framesOut;
            if (m->size() > 4 && (static_cast<uint8_t>((*m)[4]) & 0x1F) == 5) ++keyframesOut;
        }
    };
    // The end of a frame from before (a boundary to start at), a key frame, a P frame.
    feed({packet(0, 0, true, 0x41), packet(1, 1500, true, 0x65), packet(2, 3000, true, 0x41)});
    CHECK(framesOut == 2 && keyframesOut == 1);
    // seq 4 never comes; seq 7 never comes; 9-10 a key frame.
    feed({packet(3, 4500, false, 0x41), packet(5, 6000, true, 0x41), packet(6, 7500, false, 0x41),
          packet(8, 7500, true, 0x41), packet(9, 9000, false, 0x65), packet(10, 9000, true, 0x65)});
    CHECK(framesOut == 2);  // waiting for the retransmission
    xc::platform::sleepMs(200);
    feed({});
    CHECK(keyframesOut == 2);  // resumed at the key frame
    CHECK(framesOut == 3);
    CHECK(stats.framesDropped >= 1);
    CHECK(keyframeAsks >= 1);

    // A session's first packets are its key frame (parameter sets first): nothing came before
    // them, and it goes out at once, with no key frame asked for.
    {
        xc::stream::VideoReceiveStats st;
        int asks = 0;
        xc::stream::H264Receiver first([&] { ++asks; }, st, 150);
        rtc::message_vector in = {packet(100, 0, false, 0x67), packet(101, 0, true, 0x65)};
        first.incoming(in, [](rtc::message_ptr) { return true; });
        CHECK(in.size() == 1 && asks == 0 && st.keyframeRequests == 0);
    }
    // The last packet of a frame is lost for good and a key frame follows it: resumed at that
    // key frame, though the packet before it never came. A key slice that isn't the first of
    // its picture (its first macroblock isn't 0) is no place to start.
    {
        xc::stream::VideoReceiveStats st;
        xc::stream::H264Receiver lossy([] {}, st, 60);
        size_t out = 0;
        auto give = [&](rtc::message_vector in) {
            lossy.incoming(in, [](rtc::message_ptr) { return true; });
            out += in.size();
        };
        give({packet(0, 0, false, 0x67), packet(1, 0, true, 0x65), packet(2, 1500, false, 0x41)});
        CHECK(out == 1);
        // seq 3 (the end of that P frame) never comes; 4-5 a key frame; 6 a P frame.
        give({packet(4, 3000, false, 0x65), packet(5, 3000, true, 0x65), packet(6, 4500, true, 0x41)});
        CHECK(out == 1);
        xc::platform::sleepMs(100);
        give({});
        CHECK(out == 3);  // the key frame and the P frame after it
        // Now seq 7 is lost and what follows is the second slice of a key picture (0x25: first_mb != 0).
        auto slice2 = [&](uint16_t seq, uint32_t ts) {
            auto m = packet(seq, ts, true, 0x65);
            (*m)[13] = std::byte{0x25};
            return m;
        };
        give({slice2(8, 6000)});
        xc::platform::sleepMs(100);
        give({});
        CHECK(out == 3);
    }
}

// A padding-only RTP packet (payload all padding) inside a frame is skipped,
// not a reason to fail that frame; a payload larger than a buffer slot is a
// lost packet (NACKed, then the frame dropped), never a cut NAL unit.

static void testH264PaddingPacket() {
    xc::stream::VideoReceiveStats stats;
    int keyframeAsks = 0;
    xc::stream::H264Receiver rx([&] { ++keyframeAsks; }, stats, 60);
    auto packet = [](uint16_t seq, uint32_t ts, bool marker, std::vector<uint8_t> payload, uint8_t padding = 0) {
        std::vector<uint8_t> b = {static_cast<uint8_t>(0x80 | (padding ? 0x20 : 0)),
                                  static_cast<uint8_t>((marker ? 0x80 : 0) | 102),
                                  static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq),
                                  static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                                  static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts), 0, 0, 0, 7};
        b.insert(b.end(), payload.begin(), payload.end());
        for (uint8_t i = 1; i <= padding; ++i) b.push_back(i == padding ? padding : 0);
        return rtc::make_message(reinterpret_cast<const std::byte*>(b.data()),
                                 reinterpret_cast<const std::byte*>(b.data()) + b.size());
    };
    auto nal = [](uint8_t type) { return std::vector<uint8_t>{type, 0xAA, 0xBB}; };
    size_t framesOut = 0;
    auto feed = [&](rtc::message_vector in) {
        rx.incoming(in, [](rtc::message_ptr) { return true; });
        framesOut += in.size();
    };
    // A boundary, a key frame, a P frame, then a padding-only packet opening
    // the next P frame (same timestamp, no marker), that P frame and another.
    feed({packet(0, 0, true, nal(0x41)), packet(1, 1500, true, nal(0x65)), packet(2, 3000, true, nal(0x41)),
          packet(3, 4500, false, {}, 4), packet(4, 4500, true, nal(0x41)), packet(5, 6000, true, nal(0x41))});
    CHECK(framesOut == 4);
    CHECK(stats.framesDropped == 0 && keyframeAsks == 0);
    // A payload too large for a slot: a hole (NACKed), then the frame dropped.
    std::vector<uint8_t> big(2000, 0xCC);
    big[0] = 0x41;
    uint64_t nacksBefore = stats.nacks;
    feed({packet(6, 7500, true, big), packet(7, 9000, true, nal(0x41))});
    CHECK(framesOut == 4);  // waiting for the retransmission
    CHECK(stats.nacks > nacksBefore && stats.lost >= 1);
    xc::platform::sleepMs(100);
    feed({});
    CHECK(framesOut == 4 && stats.framesDropped >= 1 && keyframeAsks >= 1);
    // The key frame asked for resumes the picture.
    feed({packet(8, 10500, true, nal(0x65)), packet(9, 12000, true, nal(0x41))});
    CHECK(framesOut == 6);
}

// An empty audio packet (seen after loss) must not end the sound.

static void testMouseKeyboardReports() {
    using namespace xc::stream;
    auto m = mouseReport(7, 1.0, {MouseFrame{-3, 5, 0, 1, 1}});
    CHECK(m.size() == 14 + 1 + 18);
    CHECK(m[0] == 32 && m[1] == 0 && m[2] == 7);  // type 32 (mouse), sequence 7
    CHECK(m[14] == 1);                              // one frame
    CHECK(m[15] == 0xFD && m[16] == 0xFF && m[17] == 0xFF && m[18] == 0xFF);  // dx -3, little-endian
    CHECK(m[19] == 5 && m[27] == 1 && m[31] == 1 && m[32] == 0);              // dy, wheel Y, buttons, relative
    auto k = keyboardReport(8, 1.0, {KeyFrame{0x41, true}, KeyFrame{0x41, false}});
    CHECK(k.size() == 14 + 1 + 6);
    CHECK(k[0] == 64 && k[14] == 2);
    CHECK(k[15] == 2 && k[16] == 1 && k[17] == 0x41);
    CHECK(k[18] == 2 && k[19] == 0 && k[20] == 0x41);
}

// USB keyboard: HID usages and modifier bits to Windows virtual keys.

static void testMilestone5TransmissionQualityAndStreamReload() {
    // 1. Dynamic Low-RTT Jitter Buffer Adaptation in H264Receiver
    {
        xc::stream::VideoReceiveStats stats;
        xc::stream::H264Receiver rx([] {}, stats, 90);

        // Low RTT (RTT = 14 ms):
        // lossWaitMs: dynamicMin = max(40, 14*2 + 15) = 43. 14*2 + 30 = 58. Clamp(58, 43, 300) = 58 ms.
        // renackMs: dynamicMin = max(20, 14 + 6) = 20. 14 + 10 = 24. Clamp(24, 20, 250) = 24 ms.
        rx.setRttMs(14);
        CHECK(rx.lossWaitMs() == 58);
        CHECK(rx.renackMs() == 24);

        // Boundary low RTT (RTT = 2 ms):
        // lossWaitMs: dynamicMin = max(40, 4 + 15) = 40. 2*2 + 30 = 34. Clamp(34, 40, 300) = 40 ms.
        // renackMs: dynamicMin = max(20, 2 + 6) = 20. 2 + 10 = 12. Clamp(12, 20, 250) = 20 ms.
        rx.setRttMs(2);
        CHECK(rx.lossWaitMs() == 40);
        CHECK(rx.renackMs() == 20);

        // Intermediate low RTT (RTT = 25 ms):
        // lossWaitMs: dynamicMin = max(40, 50 + 15) = 65. 25*2 + 30 = 80. Clamp(80, 65, 300) = 80 ms.
        // renackMs: dynamicMin = max(20, 25 + 6) = 31. 25 + 10 = 35. Clamp(35, 31, 250) = 35 ms.
        rx.setRttMs(25);
        CHECK(rx.lossWaitMs() == 80);
        CHECK(rx.renackMs() == 35);

        // High RTT (RTT = 60 ms):
        // lossWaitMs: dynamicMin = 90. 60*2 + 30 = 150. Clamp(150, 90, 300) = 150 ms.
        // renackMs: dynamicMin = 50. 60 + 10 = 70. Clamp(70, 50, 250) = 70 ms.
        rx.setRttMs(60);
        CHECK(rx.lossWaitMs() == 150);
        CHECK(rx.renackMs() == 70);

        // Boundary RTT (RTT = 30 ms):
        // lossWaitMs: dynamicMin = 90. 30*2 + 30 = 90. Clamp(90, 90, 300) = 90 ms.
        // renackMs: dynamicMin = 50. 30 + 10 = 40. Clamp(40, 50, 250) = 50 ms.
        rx.setRttMs(30);
        CHECK(rx.lossWaitMs() == 90);
        CHECK(rx.renackMs() == 50);

        // Unmeasured / negative RTT
        rx.setRttMs(-1);
        CHECK(rx.lossWaitMs() == 90);
        CHECK(rx.renackMs() == 50);
    }

    // 2. Accelerated Downward Audio Latency Recovery
    {
        xc::app::AudioLatency lat;
        xc::media::AudioQueue q;
        q.open();
        lat.reset();
        CHECK(lat.targetMs == 50);
        CHECK(!lat.warm);

        // Warm-up phase
        lat.update(1000, &q);
        CHECK(!lat.warm);
        lat.update(4000, &q);
        CHECK(lat.warm);
        CHECK(lat.calmSinceMs == 4000);

        // Step up on single dry grain (dry == 1): +5 ms step
        float sample[2] = {0.0f, 0.0f};
        q.push(sample, 1);
        float buf[256 * 2];
        q.pull(buf, 256);  // 1 underrun
        lat.update(5000, &q);
        CHECK(lat.targetMs == 55);
        CHECK(lat.calmSinceMs == 5000);

        // Step up on multi-dry grain (dry == 2): +10 ms step
        q.setRefill(0);
        q.pull(buf, 256);
        q.pull(buf, 256);  // 2 underruns
        lat.update(6000, &q);
        CHECK(lat.targetMs == 65);
        CHECK(lat.calmSinceMs == 6000);

        // Downward recovery: 30s calm -> -5 ms step down to 60 ms
        lat.update(36000, &q);
        CHECK(lat.targetMs == 60);
        CHECK(lat.calmSinceMs == 36000);

        // Another 30s calm -> -5 ms step down to 55 ms
        lat.update(66000, &q);
        CHECK(lat.targetMs == 55);
        CHECK(lat.calmSinceMs == 66000);

        // Another 30s calm -> -5 ms step down to 50 ms floor
        lat.update(96000, &q);
        CHECK(lat.targetMs == 50);
        CHECK(lat.calmSinceMs == 96000);

        // Another 30s calm: at 50 ms floor, must NOT decrease further
        lat.update(126000, &q);
        CHECK(lat.targetMs == 50);

        // Reset check
        lat.reset();
        CHECK(lat.targetMs == 50);
        CHECK(!lat.warm);
    }

    // 2b. A network hold (no packet for longer than any target, then all at once): its dry
    //     grains leave the target and the calm as they were, and the burst's excess is cut at
    //     once; counted as jitter (holdAware off, the A/B's old side), as before.
    for (bool aware : {true, false}) {
        xc::app::AudioLatency lat;
        xc::media::AudioQueue q;
        q.open();
        lat.reset();
        lat.holdAware = aware;
        lat.update(1000, &q);
        lat.update(4000, &q);  // warm
        float sample[2] = {0.0f, 0.0f}, buf[256 * 2];
        q.push(sample, 1);
        q.pull(buf, 256);  // ran dry during the hold
        lat.noteHold(4500, 350);
        std::vector<float> burst(48 * 200 * 2, 0.0f);  // then 200 ms at once
        q.push(burst.data(), 48 * 200);
        lat.update(5000, &q);
        if (aware) {
            CHECK(lat.targetMs == 50 && lat.calmSinceMs == 4000);
            CHECK(q.queuedFrames() <= 50 * 48 + 48);  // down to the target
        } else {
            CHECK(lat.targetMs == 55 && lat.calmSinceMs == 5000);
            CHECK(q.queuedFrames() > 150 * 48);  // left to the slow trim
        }
        CHECK(lat.holds == 1);
    }

    // 3. StreamPlayer::requestReconnect() sets reconnecting state
    {
        xc::xcloud::GssvClient gssv;
        xc::app::StreamPlayer player(gssv);
        CHECK(!player.isReconnecting());
        player.requestReconnect();
        CHECK(player.isReconnecting());
    }

    // 4. StreamMenu returns MenuAction::ReloadStream on reload item accept
    {
        using xc::ui::MenuAction;
        xc::ui::Fonts fonts;
        xc::ui::StreamMenu menu(fonts);
        menu.open(0, false);
        CHECK(menu.isOpen());

        // Navigating Up twice from XboxButton:
        // Up 1: wraps to Leave
        // Up 2: moves to ReloadStreamItem
        xc::ui::NavInput navUp;
        navUp.up = true;
        menu.handle(navUp);
        menu.handle(navUp);

        xc::ui::NavInput navAccept;
        navAccept.accept = true;
        MenuAction action = menu.handle(navAccept);
        CHECK(action == MenuAction::ReloadStream);
        CHECK(!menu.isOpen());
    }
}

static void testMicMuteStateTransitions() {
    // 1. StreamPlayer mute state and transitions
    {
        xcloud::GssvClient gssv;
        app::StreamPlayer player(gssv);
        CHECK(player.micEnabled());
        CHECK(!player.micMuted());

        // Mute
        player.setMicMuted(true);
        CHECK(player.micMuted());

        // Unmute
        player.setMicMuted(false);
        CHECK(!player.micMuted());

        // Toggle micEnabled
        player.setMicEnabled(false);
        CHECK(!player.micEnabled());
        player.setMicEnabled(true);
        CHECK(player.micEnabled());
    }

    // 2. AudioIn mute state and isRecording state
    {
        media::AudioIn audioIn;
        CHECK(!audioIn.isMuted());
        CHECK(!audioIn.isRecording());

        audioIn.setMuted(true);
        CHECK(audioIn.isMuted());

        audioIn.setMuted(false);
        CHECK(!audioIn.isMuted());
    }

    // 3. MicPipeline mute cutoff: drops VU level to 0, drops buffer, produces NO frames
    {
        media::MicPipeline mic;
        std::atomic<float> level{0.0f};
        int framesReceived = 0;
        size_t totalSamples = 0;
        media::AudioIn::AudioCallback cb = [&](const int16_t*, size_t n) {
            framesReceived++;
            totalSamples += n;
        };

        std::vector<int16_t> grain(media::MicPipeline::kGrain, 1500);

        // When active (unmuted): 4 grains of 256 = 1024 samples -> 1 frame of 960
        for (int i = 0; i < 4; ++i) {
            mic.process(grain.data(), grain.size(), false, 1.0f, level, cb);
        }
        CHECK(framesReceived == 1);
        CHECK(totalSamples == media::AudioIn::kFrameSize);
        CHECK(level.load() > 0.0f);

        // Transition to muted: immediately drops level to 0.0f, clears accumulated
        mic.process(grain.data(), grain.size(), true, 1.0f, level, cb);
        CHECK(level.load() == 0.0f);
        CHECK(framesReceived == 1); // No new frames dispatched

        // Subsequent muted grains continue to produce 0 frames and level 0.0f
        for (int i = 0; i < 10; ++i) {
            mic.process(grain.data(), grain.size(), true, 1.0f, level, cb);
        }
        CHECK(framesReceived == 1); // Still exactly 1 frame
        CHECK(level.load() == 0.0f);

        // Transition back to unmuted: starts accumulation from fresh empty buffer
        for (int i = 0; i < 3; ++i) {
            mic.process(grain.data(), grain.size(), false, 1.0f, level, cb);
        }
        CHECK(framesReceived == 1); // 768 samples: not a frame yet
        mic.process(grain.data(), grain.size(), false, 1.0f, level, cb);
        CHECK(framesReceived == 2); // 1024 samples: second frame dispatched
        CHECK(level.load() > 0.0f);
    }
}

static void testNetworkHoldAnd21FrameBurstStress() {
    // 1. Multi-hold sequence matching #802/#584 (204/906/1290/1753 ms) + AudioQueue overflow trim & cutAhead
    {
        xc::app::AudioLatency lat;
        xc::media::AudioQueue q;
        q.open();
        lat.reset();
        lat.holdAware = true;
        lat.update(1000, &q);
        lat.update(4000, &q);
        CHECK(lat.warm);

        const uint64_t holdGaps[] = {204, 906, 1290, 1753};
        const float silence[2] = {0.0f, 0.0f};
        std::vector<float> pullBuf(256 * 2, 0.0f);
        std::vector<float> chunk20ms(48 * 20 * 2, 0.25f);  // 20 ms stereo at 48 kHz
        uint64_t now = 5000;

        for (size_t idx = 0; idx < 4; ++idx) {
            // Queue drains dry during the hold
            q.push(silence, 1);
            q.pull(pullBuf.data(), 256);
            lat.noteHold(now, holdGaps[idx]);

            // Burst arrives all at once (> 250 ms triggers kMaxQueued overflow trim to kTrimTo)
            for (int c = 0; c < 15; ++c) {
                q.push(chunk20ms.data(), 48 * 20);
            }
            CHECK(q.queuedFrames() <= xc::media::AudioQueue::kMaxQueued);

            // Next tick inside hold window cuts excess back down to targetMs without inflating targetMs
            lat.update(now + 50, &q);
            CHECK(lat.holds == idx + 1);
            CHECK(lat.targetMs == 50);
            CHECK(q.queuedFrames() <= 50 * 48 + 48);

            // Playback drains queued audio cleanly
            while (q.queuedFrames() > 0) {
                q.pull(pullBuf.data(), 256);
            }
            now += 2500;
        }
        CHECK(q.stats().trimmed > 0);
        q.close();
    }

    // AudioLatency scaling for 10 ms / 20 ms (Xbox) and 60 ms (GFN) Opus packets
    {
        xc::app::AudioLatency lat;
        lat.reset();
        CHECK(lat.minTargetMs() == 50);
        CHECK(lat.maxTargetMs() == 100);
        lat.setPacketMs(10);
        CHECK(lat.minTargetMs() == 50);
        CHECK(lat.maxTargetMs() == 100);
        lat.setPacketMs(60);
        CHECK(lat.minTargetMs() == 80);
        CHECK(lat.maxTargetMs() == 140);
        CHECK(lat.targetMs == 80);
    }

    // 2. H264Receiver hold + 21-frame burst stress (matching #802 21 queued / #584 19 queued)
    {
        xc::stream::VideoReceiveStats stats;
        int keyframeAsks = 0;
        xc::stream::H264Receiver rx([&] { ++keyframeAsks; }, stats, 150);
        auto makePkt = [](uint16_t seq, uint32_t ts, uint8_t nal) {
            std::vector<uint8_t> b = {0x80, static_cast<uint8_t>(0x80 | 102),
                                      static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq),
                                      static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                                      static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts),
                                      0, 0, 0, 7, nal, 0xAA, 0xBB};
            return rtc::make_message(reinterpret_cast<const std::byte*>(b.data()),
                                     reinterpret_cast<const std::byte*>(b.data()) + b.size());
        };
        size_t framesOut = 0;
        auto feed = [&](rtc::message_vector in) {
            rx.incoming(in, [](rtc::message_ptr) { return true; });
            framesOut += in.size();
        };

        feed({makePkt(0, 0, 0x41), makePkt(1, 1500, 0x65), makePkt(2, 3000, 0x41)});
        CHECK(framesOut == 2);

        // Simulate a network hold (> kHoldGapMs = 150 ms) followed by a 21-frame burst at once
        xc::platform::sleepMs(170);
        rtc::message_vector burst;
        burst.reserve(21);
        for (uint16_t i = 0; i < 21; ++i) {
            burst.push_back(makePkt(static_cast<uint16_t>(3 + i), static_cast<uint32_t>(4500 + i * 1500), 0x41));
        }
        feed(std::move(burst));
        CHECK(framesOut == 23);
        CHECK(stats.holds >= 1);
        CHECK(stats.holdMs >= 150);
        CHECK(stats.maxBurst >= 21);
        CHECK(stats.framesDropped == 0);
        CHECK(keyframeAsks == 0);
    }
}

static void testIssue767NonBlockingRttAndTeardown() {
    struct TestHooksGuard {
        TestHooksGuard() { xc::app::testing::setStreamPlayerTestHooksEnabled(true); }
        ~TestHooksGuard() { xc::app::testing::setStreamPlayerTestHooksEnabled(false); }
    } hooksGuard;

    struct ProbeSync {
        std::mutex mtx;
        std::condition_variable cv;
        bool entered = false;
        bool allowReturn = false;
        bool exited = false;
        std::atomic<int> calls{0};
        std::optional<int> result = 42;
    };

    // Test 1: Blocking RTT probe does not stall StreamSession::rttMs() or StreamPlayer::stats(checkpoint),
    // and unblocking updates cached RTT & H264Receiver (lossWaitMs/renackMs), while weak_ptr<H264Receiver>
    // avoids UAF if the receiver is destroyed before a subsequent RTT update.
    {
        xcloud::GssvClient gssv;
        auto rxStats = std::make_shared<stream::VideoReceiveStats>();
        auto rx = std::make_shared<stream::H264Receiver>([] {}, *rxStats);
        CHECK(rx->lossWaitMs() == 90 && rx->renackMs() == 50);

        auto session = std::make_shared<stream::StreamSession>(gssv, stream::StreamCallbacks{});
        session->setVideoReceiverForTest(rx);

        auto sync = std::make_shared<ProbeSync>();
        session->setRttProbeForTest([sync]() -> std::optional<int> {
            sync->calls.fetch_add(1, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lk(sync->mtx);
                sync->entered = true;
            }
            sync->cv.notify_all();
            {
                std::unique_lock<std::mutex> lk(sync->mtx);
                sync->cv.wait(lk, [&] { return sync->allowReturn; });
            }
            {
                std::lock_guard<std::mutex> lk(sync->mtx);
                sync->exited = true;
            }
            sync->cv.notify_all();
            return sync->result;
        });

        app::StreamPlayer player(gssv);
        CHECK(xc::app::testing::attachSessionForTest(player, session));

        session->tick();
        {
            std::unique_lock<std::mutex> lk(sync->mtx);
            CHECK(sync->cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return sync->entered; }));
        }

        // Calling tick() again while a probe is in flight must not spawn a second probe.
        session->tick();

        std::vector<std::string> checkpoints;
        auto t0 = std::chrono::steady_clock::now();
        int rtt = session->rttMs();
        auto st = player.stats([&](const char* cp) { checkpoints.emplace_back(cp); });
        auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();

        CHECK(elapsedMs < 50);
        CHECK(rtt == -1);
        CHECK(st.rttMs == -1);
        CHECK(sync->calls.load() == 1);
        CHECK(checkpoints.size() == 4);
        if (checkpoints.size() == 4) {
            CHECK(checkpoints[0] == "player.stats: session lock");
            CHECK(checkpoints[1] == "player.stats: video counters");
            CHECK(checkpoints[2] == "player.stats: WebRTC round-trip time");
            CHECK(checkpoints[3] == "player.stats: video queue lock");
        }

        {
            std::lock_guard<std::mutex> lk(sync->mtx);
            sync->allowReturn = true;
        }
        sync->cv.notify_all();

        for (int i = 0; i < 200 && session->rttMs() != 42; ++i) {
            platform::sleepMs(5);
        }
        CHECK(session->rttMs() == 42);
        CHECK(player.stats().rttMs == 42);
        // For RTT = 42 ms: lossWaitMs = clamp(42*2 + 30, 90, 300) = 114; renackMs = clamp(42 + 10, 50, 250) = 52.
        CHECK(rx->lossWaitMs() == 114);
        CHECK(rx->renackMs() == 52);

        // Wait for the first probe to finish exiting before launching the next test probe.
        {
            std::unique_lock<std::mutex> lk(sync->mtx);
            CHECK(sync->cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return sync->exited; }));
        }

        // Destroy H264Receiver (simulating Track::close()) and update RTT again: must not UAF.
        rx.reset();
        session->setRttProbeForTest([]() -> std::optional<int> { return 75; });
        for (int i = 0; i < 200 && session->rttMs() != 75; ++i) {
            session->tick();
            platform::sleepMs(5);
        }
        CHECK(session->rttMs() == 75);
        CHECK(player.stats().rttMs == 75);

        // Sequential RTT probes must reuse a single worker thread (avoiding 1 Hz thread/stack churn on PS4).
        auto idsMutex = std::make_shared<std::mutex>();
        auto threadIds = std::make_shared<std::vector<std::thread::id>>();
        auto probeCount = std::make_shared<std::atomic<int>>(0);
        session->setRttProbeForTest([idsMutex, threadIds, probeCount]() -> std::optional<int> {
            {
                std::lock_guard<std::mutex> lk(*idsMutex);
                threadIds->push_back(std::this_thread::get_id());
            }
            return 80 + probeCount->fetch_add(1, std::memory_order_relaxed);
        });
        for (int i = 0; i < 200 && probeCount->load() < 1; ++i) {
            session->tick();
            platform::sleepMs(5);
        }
        session->setRttProbeForTest([idsMutex, threadIds, probeCount]() -> std::optional<int> {
            {
                std::lock_guard<std::mutex> lk(*idsMutex);
                threadIds->push_back(std::this_thread::get_id());
            }
            return 80 + probeCount->fetch_add(1, std::memory_order_relaxed);
        });
        for (int i = 0; i < 200 && probeCount->load() < 2; ++i) {
            session->tick();
            platform::sleepMs(5);
        }
        CHECK(probeCount->load() == 2);
        {
            std::lock_guard<std::mutex> lk(*idsMutex);
            CHECK(threadIds->size() == 2 && (*threadIds)[0] == (*threadIds)[1]);
        }
    }

    // Test 2: With RTT probe blocked, StreamSession::close() and destruction return promptly without deadlock or UAF,
    // and releasing the blocked probe afterward completes cleanly.
    {
        xcloud::GssvClient gssv;
        auto sync = std::make_shared<ProbeSync>();
        {
            auto session = std::make_shared<stream::StreamSession>(gssv, stream::StreamCallbacks{});
            session->setRttProbeForTest([sync]() -> std::optional<int> {
                {
                    std::lock_guard<std::mutex> lk(sync->mtx);
                    sync->entered = true;
                }
                sync->cv.notify_all();
                {
                    std::unique_lock<std::mutex> lk(sync->mtx);
                    sync->cv.wait(lk, [&] { return sync->allowReturn; });
                }
                {
                    std::lock_guard<std::mutex> lk(sync->mtx);
                    sync->exited = true;
                }
                sync->cv.notify_all();
                return 99;
            });

            session->tick();
            {
                std::unique_lock<std::mutex> lk(sync->mtx);
                CHECK(sync->cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return sync->entered; }));
            }

            auto t0 = std::chrono::steady_clock::now();
            session->close();
            session.reset();
            auto teardownMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count();
            CHECK(teardownMs < 50);
        }

        {
            std::lock_guard<std::mutex> lk(sync->mtx);
            sync->allowReturn = true;
        }
        sync->cv.notify_all();
        {
            std::unique_lock<std::mutex> lk(sync->mtx);
            CHECK(sync->cv.wait_for(lk, std::chrono::milliseconds(1000), [&] { return sync->exited; }));
        }
    }
}

namespace {

uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t readLe64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
    return v;
}

void writeLe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void writeLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

std::vector<uint8_t> buildServerWsFrame(uint8_t opcode, const uint8_t* payload, size_t len, bool fin = true) {
    std::vector<uint8_t> out;
    out.push_back(static_cast<uint8_t>((fin ? 0x80u : 0x00u) | (opcode & 0x0Fu)));
    if (len < 126) {
        out.push_back(static_cast<uint8_t>(len));
    } else if (len <= 0xFFFFu) {
        out.push_back(126u);
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>(len & 0xFFu));
    } else {
        out.push_back(127u);
        uint64_t l64 = static_cast<uint64_t>(len);
        for (int s = 56; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>((l64 >> s) & 0xFFu));
    }
    out.insert(out.end(), payload, payload + len);
    return out;
}

std::vector<uint8_t> buildServerWsText(const std::string& text) {
    return buildServerWsFrame(0x1u, reinterpret_cast<const uint8_t*>(text.data()), text.size(), true);
}

struct CapturedWsFrame {
    uint8_t opcode = 0;
    bool fin = false;
    bool masked = false;
    std::vector<uint8_t> payload;
};

struct FakeWsShared {
    std::mutex mutex;
    std::condition_variable cv;
    bool connected = false;
    std::string connectedHost;
    int connectedPort = 0;
    bool connectedTls = false;
    std::string handshakeRequest;
    std::vector<CapturedWsFrame> sentFrames;
    std::deque<uint8_t> rxQueue;
    std::vector<std::vector<uint8_t>> postHandshakeFrames;
    std::function<void(const std::string& text, FakeWsShared& self)> onClientText;

    void queueServerFrame(const std::vector<uint8_t>& raw) {
        std::lock_guard<std::mutex> lock(mutex);
        rxQueue.insert(rxQueue.end(), raw.begin(), raw.end());
        cv.notify_all();
    }
};

class FakeWsTransport final : public net::IWebSocketTransport {
public:
    explicit FakeWsTransport(std::shared_ptr<FakeWsShared> shared) : shared_(std::move(shared)) {}

    bool connect(const std::string& host, int port, bool useTls, int, std::string&) override {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->connected = true;
        shared_->connectedHost = host;
        shared_->connectedPort = port;
        shared_->connectedTls = useTls;
        handshakeDone_ = false;
        txAccum_.clear();
        return true;
    }

    int write(const uint8_t* data, size_t len, std::string& err) override {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        if (!shared_->connected) {
            err = "disconnected";
            return -1;
        }
        txAccum_.insert(txAccum_.end(), data, data + len);
        if (!handshakeDone_) {
            std::string raw(reinterpret_cast<const char*>(txAccum_.data()), txAccum_.size());
            const size_t hdrEnd = raw.find("\r\n\r\n");
            if (hdrEnd != std::string::npos) {
                shared_->handshakeRequest = raw.substr(0, hdrEnd + 4);
                txAccum_.erase(txAccum_.begin(), txAccum_.begin() + static_cast<std::ptrdiff_t>(hdrEnd + 4));
                std::string key;
                const std::string needle = "Sec-WebSocket-Key:";
                size_t kpos = raw.find(needle);
                if (kpos != std::string::npos) {
                    kpos += needle.size();
                    while (kpos < hdrEnd && (raw[kpos] == ' ' || raw[kpos] == '\t')) ++kpos;
                    size_t kend = raw.find("\r\n", kpos);
                    if (kend != std::string::npos) key = raw.substr(kpos, kend - kpos);
                }
                const std::string accept = net::WebSocketClient::computeAcceptKey(key);
                const std::string resp =
                    "HTTP/1.1 101 Switching Protocols\r\n"
                    "Upgrade: websocket\r\n"
                    "Connection: Upgrade\r\n"
                    "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
                shared_->rxQueue.insert(shared_->rxQueue.end(), resp.begin(), resp.end());
                for (const auto& f : shared_->postHandshakeFrames) {
                    shared_->rxQueue.insert(shared_->rxQueue.end(), f.begin(), f.end());
                }
                shared_->postHandshakeFrames.clear();
                handshakeDone_ = true;
                shared_->cv.notify_all();
            }
            return static_cast<int>(len);
        }

        // Decode masked client frames
        while (txAccum_.size() >= 2) {
            const uint8_t b0 = txAccum_[0];
            const uint8_t b1 = txAccum_[1];
            const bool masked = (b1 & 0x80u) != 0;
            uint64_t plen = b1 & 0x7Fu;
            size_t off = 2;
            if (plen == 126u) {
                if (txAccum_.size() < off + 2) break;
                plen = (static_cast<uint64_t>(txAccum_[off]) << 8) | txAccum_[off + 1];
                off += 2;
            } else if (plen == 127u) {
                if (txAccum_.size() < off + 8) break;
                plen = 0;
                for (int i = 0; i < 8; ++i) plen = (plen << 8) | txAccum_[off + i];
                off += 8;
            }
            if (masked && txAccum_.size() < off + 4) break;
            uint8_t mask[4]{};
            if (masked) {
                std::memcpy(mask, txAccum_.data() + off, 4);
                off += 4;
            }
            if (txAccum_.size() < off + plen) break;
            CapturedWsFrame cf;
            cf.opcode = b0 & 0x0Fu;
            cf.fin = (b0 & 0x80u) != 0;
            cf.masked = masked;
            cf.payload.assign(txAccum_.begin() + static_cast<std::ptrdiff_t>(off),
                              txAccum_.begin() + static_cast<std::ptrdiff_t>(off + plen));
            if (masked) {
                for (size_t i = 0; i < cf.payload.size(); ++i) cf.payload[i] ^= mask[i & 3u];
            }
            txAccum_.erase(txAccum_.begin(), txAccum_.begin() + static_cast<std::ptrdiff_t>(off + plen));
            shared_->sentFrames.push_back(cf);
            if (cf.opcode == 0x1u && shared_->onClientText) {
                std::string text(reinterpret_cast<const char*>(cf.payload.data()), cf.payload.size());
                shared_->onClientText(text, *shared_);
            }
        }
        return static_cast<int>(len);
    }

    int read(uint8_t* out, size_t cap, int timeoutMs, std::string&) override {
        std::unique_lock<std::mutex> lock(shared_->mutex);
        if (shared_->rxQueue.empty()) {
            if (!shared_->connected) return -1;
            if (timeoutMs > 0) {
                shared_->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                     [&] { return !shared_->rxQueue.empty() || !shared_->connected; });
            }
            if (shared_->rxQueue.empty()) return shared_->connected ? 0 : -1;
        }
        size_t n = std::min(cap, shared_->rxQueue.size());
        for (size_t i = 0; i < n; ++i) {
            out[i] = shared_->rxQueue.front();
            shared_->rxQueue.pop_front();
        }
        return static_cast<int>(n);
    }

    void close() override {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->connected = false;
        shared_->cv.notify_all();
    }

    bool isConnected() const override {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        return shared_->connected;
    }

private:
    std::shared_ptr<FakeWsShared> shared_;
    bool handshakeDone_ = false;
    std::vector<uint8_t> txAccum_;
};

}  // namespace

static void testWebSocketClient() {
    using namespace xc::net;

    // 1. URL parsing
    bool tls = false;
    std::string host, path;
    int port = 0;
    CHECK(WebSocketClient::parseWsUrl("wss://play.nvidiagrid.net/nvst/signaling?x=1", tls, host, port, path));
    CHECK(tls && host == "play.nvidiagrid.net" && port == 443 && path == "/nvst/signaling?x=1");
    CHECK(WebSocketClient::parseWsUrl("ws://127.0.0.1:8080/ws", tls, host, port, path));
    CHECK(!tls && host == "127.0.0.1" && port == 8080 && path == "/ws");
    CHECK(WebSocketClient::parseWsUrl("wss://[::1]:9443/sig", tls, host, port, path));
    CHECK(tls && host == "::1" && port == 9443 && path == "/sig");
    CHECK(!WebSocketClient::parseWsUrl("https://example.com/ws", tls, host, port, path));

    // 2. RFC 6455 Sec-WebSocket-Accept canonical vector
    CHECK(WebSocketClient::computeAcceptKey("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    // 3. encodeClientFrame masking
    const uint8_t mask[4] = {0x37, 0xFA, 0x21, 0x3D};
    const uint8_t hello[] = {'H', 'e', 'l', 'l', 'o'};
    const auto maskedFrame = WebSocketClient::encodeClientFrame(0x1u, hello, sizeof(hello), mask, true);
    CHECK(maskedFrame.size() == 2 + 4 + 5);
    CHECK(maskedFrame[0] == 0x81u && maskedFrame[1] == (0x80u | 5u));
    for (size_t i = 0; i < 5; ++i) {
        CHECK(static_cast<uint8_t>(maskedFrame[6 + i] ^ mask[i & 3u]) == hello[i]);
    }

    // 4. Full handshake + text/binary/ping-pong/close frame exchange via IWebSocketTransport
    auto shared = std::make_shared<FakeWsShared>();
    const uint8_t binPayload[3] = {0xDE, 0xAD, 0xBE};
    const uint8_t pingPayload[4] = {'P', 'I', 'N', 'G'};
    const uint8_t closePayload[2] = {0x03, 0xE8};  // 1000
    shared->postHandshakeFrames.push_back(buildServerWsText(R"({"type":"hello"})"));
    shared->postHandshakeFrames.push_back(buildServerWsFrame(0x2u, binPayload, sizeof(binPayload)));
    shared->postHandshakeFrames.push_back(buildServerWsFrame(0x9u, pingPayload, sizeof(pingPayload)));
    shared->postHandshakeFrames.push_back(buildServerWsFrame(0x8u, closePayload, sizeof(closePayload)));

    WebSocketClient ws(std::make_unique<FakeWsTransport>(shared));
    WebSocketOptions opts;
    opts.headers = {{"Authorization", "GFNAccessToken tok"}};
    std::string err;
    CHECK(ws.connect("wss://198.51.100.5:8443/nvst/signaling", opts, err));
    CHECK(ws.isOpen());
    CHECK(shared->connectedHost == "198.51.100.5" && shared->connectedPort == 8443 && shared->connectedTls);
    CHECK(shared->handshakeRequest.find("Authorization: GFNAccessToken tok\r\n") != std::string::npos);

    CHECK(ws.sendText("client-msg", err));
    CHECK(ws.sendBinary(std::vector<uint8_t>{1, 2, 3}, err));
    CHECK(ws.sendPing(std::vector<uint8_t>{'A'}, err));

    WebSocketFrame f;
    CHECK(ws.poll(f, 200, err));
    CHECK(f.type == WebSocketFrame::Type::Text && f.text == R"({"type":"hello"})");
    CHECK(ws.poll(f, 200, err));
    CHECK(f.type == WebSocketFrame::Type::Binary && f.data == (std::vector<uint8_t>{0xDE, 0xAD, 0xBE}));
    // Ping is answered automatically with masked Pong, then Close is returned
    CHECK(ws.poll(f, 200, err));
    CHECK(f.type == WebSocketFrame::Type::Close && f.closeCode == 1000);
    CHECK(!ws.isOpen());

    bool sawText = false, sawBinary = false, sawPing = false, sawAutoPong = false, sawClose = false;
    {
        std::lock_guard<std::mutex> lock(shared->mutex);
        for (const auto& sf : shared->sentFrames) {
            CHECK(sf.masked);
            if (sf.opcode == 0x1u && std::string(sf.payload.begin(), sf.payload.end()) == "client-msg") sawText = true;
            if (sf.opcode == 0x2u && sf.payload == (std::vector<uint8_t>{1, 2, 3})) sawBinary = true;
            if (sf.opcode == 0x9u && sf.payload == (std::vector<uint8_t>{'A'})) sawPing = true;
            if (sf.opcode == 0xAu && sf.payload == (std::vector<uint8_t>{'P', 'I', 'N', 'G'})) sawAutoPong = true;
            if (sf.opcode == 0x8u) sawClose = true;
        }
    }
    CHECK(sawText && sawBinary && sawPing && sawAutoPong && sawClose);

    // 5. Gate 2 WebSocket protocol hardening regressions
    auto connectMalformed = [&](const std::vector<std::vector<uint8_t>>& frames, std::string& outErr) {
        auto s2 = std::make_shared<FakeWsShared>();
        s2->postHandshakeFrames = frames;
        WebSocketClient client(std::make_unique<FakeWsTransport>(s2));
        std::string cerr;
        CHECK(client.connect("wss://198.51.100.5/ws", {}, cerr));
        WebSocketFrame outF;
        bool ok = client.poll(outF, 5000, outErr);
        CHECK(!ok);
        CHECK(!client.isOpen());
    };
    {
        // 5a. Fragmented message exceeding kMaxWsFrameBytes (two 9 MiB fragments)
        const std::vector<uint8_t> nineMib(9u * 1024u * 1024u, 0x41u);
        std::string e;
        connectMalformed({
                             buildServerWsFrame(0x2u, nineMib.data(), nineMib.size(), /*fin=*/false),
                             buildServerWsFrame(0x0u, nineMib.data(), nineMib.size(), /*fin=*/true),
                         },
                         e);
        CHECK(e.find("maximum size") != std::string::npos);

        // 5b. Interleaved non-continuation data frame during fragmentation
        const uint8_t part1[3] = {'a', 'b', 'c'};
        const uint8_t intr[3] = {'x', 'y', 'z'};
        e.clear();
        connectMalformed({
                             buildServerWsFrame(0x1u, part1, sizeof(part1), /*fin=*/false),
                             buildServerWsFrame(0x1u, intr, sizeof(intr), /*fin=*/true),
                         },
                         e);
        CHECK(e.find("interleaved") != std::string::npos);

        // 5c. Fragmented PING (!fin)
        const uint8_t p1[2] = {'P', '1'};
        e.clear();
        connectMalformed({buildServerWsFrame(0x9u, p1, sizeof(p1), /*fin=*/false)}, e);
        CHECK(e.find("fragmented") != std::string::npos);

        // 5d. Oversized PING (> 125 bytes)
        const std::vector<uint8_t> bigPing(126, 0x42u);
        e.clear();
        connectMalformed({buildServerWsFrame(0x9u, bigPing.data(), bigPing.size(), /*fin=*/true)}, e);
        CHECK(e.find("oversized") != std::string::npos);

        // 5e. Masked server-to-client frame
        std::vector<uint8_t> maskedSrv = {0x81u, 0x82u, 0x01u, 0x02u, 0x03u, 0x04u, 0x41u, 0x42u};
        e.clear();
        connectMalformed({maskedSrv}, e);
        CHECK(e.find("masked") != std::string::npos);
    }
}

static void testGfnControl() {
    using namespace xc::stream;
    std::array<uint8_t, 56> expected{};
    writeLe16(expected.data(), 0x0207);
    writeLe16(expected.data() + 2, 52);
    writeLe32(expected.data() + 4, 7);
    writeLe16(expected.data() + 34, 1000);
    writeLe16(expected.data() + 36, 1000);
    for (uint32_t sequence : {1u, 2u, 0x12345678u}) {
        writeLe32(expected.data() + 12, sequence);
        writeLe32(expected.data() + 40, 1234567u * 90u);
        CHECK(nvstQosPacket(sequence, 1234567) == expected);
    }

    const uint8_t commands[] = {
        0x04, 1, 4, 0, 60, 0, 0, 0,
        0x0b, 1, 22, 0, 1, 0, 18, 0,
            2, 0, 0xff, 0xff, 0, 0x80,
            4, 0, 0xff, 0xff, 0, 0x80, // invalid pad
            2, 0, 0, 0, 0, 0,           // stop
        0x99, 1, 1, 0, 0,              // unknown command
        0x0b, 1, 20, 0, 2, 0, 0xff, 0xff, // clamp to payload length
            1, 0, 0, 0, 0, 0x40, 0x2c, 1,
            3, 0, 0, 0x80, 0, 0, 0, 0,
        0x05, 1, 4, 0, 10, 0, 0, 0,
        0x09, 1, 4, 0, 0x78, 0x56, 0x34, 0x12,
    };
    std::vector<Vibration> vibrations;
    std::vector<std::pair<uint16_t, uint32_t>> session;
    auto vibrate = [&](const Vibration& v) { vibrations.push_back(v); };
    forEachControlEvent(commands, sizeof commands, vibrate,
                        [&](uint16_t code, uint32_t value) { session.emplace_back(code, value); });
    CHECK((session == std::vector<std::pair<uint16_t, uint32_t>>{
                          {0x0104, 60}, {0x0105, 10}, {0x0109, 0x12345678}}));
    CHECK(vibrations.size() == 4);
    if (vibrations.size() == 4) {
        CHECK(vibrations[0].gamepadIndex == 2 && vibrations[0].leftMotor == 100 &&
              vibrations[0].rightMotor == 50 && vibrations[0].durationMs == 1000);
        CHECK(vibrations[1].gamepadIndex == 2 && vibrations[1].leftMotor == 0 &&
              vibrations[1].rightMotor == 0 && vibrations[1].durationMs == 0);
        CHECK(vibrations[2].gamepadIndex == 1 && vibrations[2].leftMotor == 0 &&
              vibrations[2].rightMotor == 25 && vibrations[2].durationMs == 300);
        CHECK(vibrations[3].gamepadIndex == 3 && vibrations[3].leftMotor == 50 &&
              vibrations[3].rightMotor == 0 && vibrations[3].durationMs == 1000);
    }
    vibrations.clear();
    const uint8_t malformed[] = {
        0x0b, 1, 10, 0, 3, 0, 6, 0, 0, 0, 1, 0, 2, 0, // unknown kind
        0x0b, 1, 10, 0, 1, 0, 5, 0, 0, 0, 1, 0, 2, 0, // incomplete record
        0x0b, 1, 12, 0, 1, 0, 6, 0, 0, 0, 1, 0, 2, 0, // truncated TLV
    };
    forEachControlEvent(malformed, sizeof malformed, vibrate, {});
    CHECK(vibrations.empty());
}

static void testGfnInputEncoder() {
    using namespace xc::stream;
    GfnInputEncoder enc;
    CHECK(!enc.acceptHandshake(nullptr, 0));
    CHECK(enc.connectedMask() == 0x0001u);

    enc.setGamepadConnected(1, true);
    CHECK(enc.connectedMask() == 0x0003u);
    enc.setGamepadConnected(0, false);
    CHECK(enc.connectedMask() == 0x0002u);
    enc.setGamepadConnected(0, true);

    // ControllerState -> NVST Controller packet
    input::ControllerState pad;
    pad.btnA = true;
    pad.btnB = true;
    pad.dpadUp = true;
    pad.leftStickX = 1.0f;
    pad.leftStickY = -1.0f;  // pad -1.0 (up) -> wire +1.0 (+32767)
    pad.triggerR2 = 1.0f;
    const auto ctrlPkt = enc.encodeControllerState(pad, 0, 1234567ULL);
    CHECK(ctrlPkt.size() == kNvstControllerPacketSize);
    CHECK(readLe32(ctrlPkt.data() + 0) == static_cast<uint32_t>(NvstEventType::Controller));
    CHECK(readLe16(ctrlPkt.data() + 4) == 26);
    CHECK(readLe16(ctrlPkt.data() + 6) == 0);
    // Low nibble = connected slots (0|1 -> 0x03), high nibble = Xbox/XInput identity (0x0300).
    CHECK(readLe16(ctrlPkt.data() + 8) == 0x0303u);
    CHECK(enc.wireConnectedMask(0) == 0x0303u);
    CHECK(readLe16(ctrlPkt.data() + 10) == 20);
    CHECK(readLe16(ctrlPkt.data() + 12) == (0x1000u | 0x2000u | 0x0001u));
    CHECK(ctrlPkt[15] == 255u);
    CHECK(readLe16(ctrlPkt.data() + 16) == 32767);
    CHECK(readLe16(ctrlPkt.data() + 18) == 32767);
    CHECK(readLe16(ctrlPkt.data() + 26) == 0x55);
    CHECK(readLe64(ctrlPkt.data() + 30) == 1234567ULL);

    // Mouse: Move + ButtonDown + Wheel, then ButtonUp
    const auto mouseDown = enc.encodeMouse(MouseFrame{12, -4, 120, -30, 1}, 2000ULL);
    CHECK(mouseDown.size() == 3);
    CHECK(mouseDown[0].size() == kNvstMouseMovePacketSize &&
          readLe32(mouseDown[0].data()) == static_cast<uint32_t>(NvstEventType::MouseMove));
    CHECK(mouseDown[0][4] == 0 && mouseDown[0][5] == 12);
    CHECK(mouseDown[0][6] == 0xff && mouseDown[0][7] == 0xfc);
    CHECK(mouseDown[1].size() == kNvstMouseBtnPacketSize &&
          readLe32(mouseDown[1].data()) == static_cast<uint32_t>(NvstEventType::MouseButtonDown));
    CHECK(mouseDown[1][4] == 1u);
    CHECK(mouseDown[2].size() == kNvstMouseWheelPacketSize &&
          readLe32(mouseDown[2].data()) == static_cast<uint32_t>(NvstEventType::MouseWheel));
    CHECK(mouseDown[2][6] == 0xff && mouseDown[2][7] == 0xe2);
    CHECK(mouseDown[2][4] == 0 && mouseDown[2][5] == 120);

    const auto mouseUp = enc.encodeMouse(MouseFrame{0, 0, 0, 0, 0}, 3000ULL);
    CHECK(mouseUp.size() == 1);
    CHECK(readLe32(mouseUp[0].data()) == static_cast<uint32_t>(NvstEventType::MouseButtonUp));
    CHECK(mouseUp[0][4] == 1u);

    // Keyboard: Shift + 'A' down/up modifier tracking
    const auto keyPkts = enc.encodeKeys({{0x10, true}, {0x41, true}, {0x41, false}, {0x10, false}}, 4000ULL);
    CHECK(keyPkts.size() == 4);
    CHECK(keyPkts[1].size() == kNvstKeyPacketSize);
    CHECK(readLe32(keyPkts[1].data()) == static_cast<uint32_t>(NvstEventType::KeyDown));
    CHECK(keyPkts[1][5] == 0x41u && keyPkts[1][7] == 0x01u);
    CHECK(readLe32(keyPkts[3].data()) == static_cast<uint32_t>(NvstEventType::KeyUp));
    CHECK(keyPkts[3][5] == 0x10u && keyPkts[3][7] == 0x00u);

    // Rumble decoder
    std::vector<uint8_t> rumble(24, 0);
    writeLe32(rumble.data() + 0, static_cast<uint32_t>(NvstEventType::Rumble));
    writeLe16(rumble.data() + 16, 1);       // padIndex
    writeLe16(rumble.data() + 18, 32768);   // ~50%
    writeLe16(rumble.data() + 20, 65535);   // 100%
    writeLe16(rumble.data() + 22, 250);     // durationMs
    Vibration vib;
    CHECK(GfnInputEncoder::decodeVibration(rumble.data(), rumble.size(), vib));
    CHECK(vib.gamepadIndex == 1 && vib.leftMotor == 50 && vib.rightMotor == 100 && vib.durationMs == 250);
    CHECK(!GfnInputEncoder::decodeVibration(ctrlPkt.data(), ctrlPkt.size(), vib));
    CHECK(!GfnInputEncoder::decodeVibration(rumble.data(), 10, vib));

    // Gate 2: NaN/Inf axes & triggers must encode cleanly without FE_INVALID
    {
        std::feclearexcept(FE_ALL_EXCEPT);
        GamepadFrame bad;
        bad.leftX = std::numeric_limits<float>::quiet_NaN();
        bad.leftY = std::numeric_limits<float>::infinity();
        bad.rightX = -std::numeric_limits<float>::infinity();
        bad.rightY = std::numeric_limits<float>::quiet_NaN();
        bad.leftTrigger = std::numeric_limits<float>::quiet_NaN();
        bad.rightTrigger = std::numeric_limits<float>::infinity();
        const auto badPkt = enc.encodeGamepad(bad, 5000ULL);
        CHECK(std::fetestexcept(FE_INVALID) == 0);
        CHECK(badPkt.size() == kNvstControllerPacketSize);
        CHECK(badPkt[14] == 0u && badPkt[15] == 0u);
        CHECK(static_cast<int16_t>(readLe16(badPkt.data() + 16)) == 0);
        CHECK(static_cast<int16_t>(readLe16(badPkt.data() + 18)) == 0);
        CHECK(static_cast<int16_t>(readLe16(badPkt.data() + 20)) == 0);
        CHECK(static_cast<int16_t>(readLe16(badPkt.data() + 22)) == 0);
    }

    // Gate 2: Left/Right modifier keys (VK_LSHIFT + VK_RSHIFT) reference-counted properly
    {
        const auto modPkts = enc.encodeKeys({{0xA0, true}, {0xA1, true}, {0xA0, false}, {0xA1, false}}, 6000ULL);
        CHECK(modPkts.size() == 4);
        CHECK(modPkts[0][7] == 0x01u);  // LSHIFT down -> Shift active
        CHECK(modPkts[1][7] == 0x01u);  // RSHIFT down -> Shift still active
        CHECK(modPkts[2][7] == 0x01u);  // LSHIFT up -> RSHIFT still keeps 0x01
        CHECK(modPkts[3][7] == 0x00u);  // RSHIFT up -> clears to 0x00
    }
    {
        GfnInputEncoder hsEnc;
        const uint8_t v2Flags[] = {0x0e, 0x02, 0x02, 0x01};
        CHECK(hsEnc.acceptHandshake(v2Flags, sizeof v2Flags));
        CHECK(hsEnc.protocolVersion() == 2);
        CHECK(hsEnc.encodeControllerState(pad, 0, 1234567).size() == kNvstControllerPacketSize);

        hsEnc.reset();
        const uint8_t v3Short[] = {0x0e, 0x02, 0x03};
        CHECK(hsEnc.acceptHandshake(v3Short, sizeof v3Short));
        CHECK(hsEnc.protocolVersion() == 3);

        hsEnc.reset();
        const uint8_t v3Flags[] = {0x0e, 0x02, 0x03, 0x01};
        CHECK(hsEnc.acceptHandshake(v3Flags, sizeof v3Flags));
        CHECK(hsEnc.protocolVersion() == 3);

        hsEnc.reset();
        const uint8_t v3Major[] = {0x0e, 0x03, 0x00, 0x00};
        CHECK(hsEnc.acceptHandshake(v3Major, sizeof v3Major));
        CHECK(hsEnc.protocolVersion() == 3);
    }

    const uint8_t v3[] = {0x0e, 0x02, 0x03, 0x00};
    CHECK(enc.acceptHandshake(v3, sizeof v3));
    CHECK(enc.protocolVersion() == 3);
    auto p = enc.encodeControllerState(pad, 0, 1234567);
    CHECK(p.size() == 54 && p[0] == 0x23 && p[9] == 0x26 && p[10] == 0 && p[12] == 1);
    CHECK(p[13] == 0x21 && p[14] == 0 && p[15] == 38);
    CHECK(std::equal(ctrlPkt.begin(), ctrlPkt.end(), p.begin() + 16));
    CHECK(enc.encodeControllerState(pad, 1)[12] == 1);
    CHECK(enc.encodeControllerState(pad, 0)[12] == 2);
    auto k = enc.encodeKey({0x41, true}, 100);
    CHECK(k.size() == 28 && k[8] == 100 && k[9] == 0x22 && k[10] == 3 && k[15] == 0x41);
    auto m = enc.encodeMouse(MouseFrame{1, 0, 0, 0, 2}, 100);
    CHECK(m.size() == 2 && m[0][9] == 0x21 && m[0][11] == 22 && m[1][14] == 3);

    // PS/2 scancode verification in encodeKey (v3 offset 10 + 8 = 18..19)
    CHECK(GfnInputEncoder::vkToPs2Scancode('A') == 0x1Eu);
    CHECK(GfnInputEncoder::vkToPs2Scancode(0x0D) == 0x1Cu);
    CHECK(GfnInputEncoder::vkToPs2Scancode(0x1B) == 0x01u);
    CHECK(GfnInputEncoder::vkToPs2Scancode(0x09) == 0x0Fu);
    CHECK(GfnInputEncoder::vkToPs2Scancode(0x20) == 0x39u);
    CHECK(k[18] == 0x00u && k[19] == 0x1Eu);

    // Routed mouse encoding: MouseMove -> partiallyReliable, buttons/wheel -> reliable
    (void)enc.encodeMouse(MouseFrame{0, 0, 0, 0, 0}, 150);  // release button 2 from prior check
    auto routed = enc.encodeMouseRouted(MouseFrame{5, -3, 0, 120, 1}, 200);
    CHECK(routed.size() == 3);
    CHECK(routed[0].partiallyReliable);
    CHECK(!routed[1].partiallyReliable);
    CHECK(!routed[2].partiallyReliable);

    // Absolute mouse (v3: 12-byte header + 26-byte payload = 38 bytes, sized 0x21)
    auto absPkt = enc.encodeMouseAbsolute(960, 540, 1920, 1080, 300);
    CHECK(absPkt.size() == 12 + kNvstMouseAbsPacketSize);
    CHECK(absPkt[0] == 0x23u && absPkt[9] == 0x21u && absPkt[11] == kNvstMouseAbsPacketSize);
    CHECK(readLe32(absPkt.data() + 12) == static_cast<uint32_t>(NvstEventType::MouseAbsolute));
    CHECK(((absPkt[16] << 8) | absPkt[17]) == 960);
    CHECK(((absPkt[18] << 8) | absPkt[19]) == 540);
    CHECK(((absPkt[22] << 8) | absPkt[23]) == 1920);
    CHECK(((absPkt[24] << 8) | absPkt[25]) == 1080);

    // Edge cases: negative/overflow absolute mouse coordinates clamp safely
    auto absClamp = enc.encodeMouseAbsolute(-50, 9999, 1920, 1080, 400);
    CHECK(((absClamp[16] << 8) | absClamp[17]) == 0);
    CHECK(((absClamp[18] << 8) | absClamp[19]) == 1080);

    // Heartbeat (4 B raw), Haptics (v3 wrapped), Cursor capture command (5 B)
    const auto hb = GfnInputEncoder::encodeHeartbeat();
    CHECK(hb.size() == 4 && readLe32(hb.data()) == 2u);
    const auto hap = enc.encodeHapticsEnabled(true, 500);
    CHECK(hap.size() == 10 + kNvstHapticsPacketSize && hap[9] == 0x22u &&
          readLe32(hap.data() + 10) == static_cast<uint32_t>(NvstEventType::Haptics) && hap[15] == 1u);
    const auto cap = nvstCursorCaptureCommand(true);
    CHECK(cap[0] == 0x08u && cap[1] == 0x03u && cap[2] == 0x01u && cap[3] == 0x00u && cap[4] == 0x01u);

    // Handshake variants: 0x020e LE 2-byte, BE defensive, and invalid rejection
    {
        GfnInputEncoder h;
        const uint8_t le2[] = {0x0eu, 0x02u};
        CHECK(h.acceptHandshake(le2, sizeof le2) && h.protocolVersion() == 2);
        h.reset();
        CHECK(h.wireConnectedMask(0) == 0x0101u);
        const uint8_t be4[] = {0x02u, 0x0eu, 0x00u, 0x03u};
        CHECK(h.acceptHandshake(be4, sizeof be4) && h.protocolVersion() == 3);
        const uint8_t bad1[] = {0x0eu};
        const uint8_t bad2[] = {0x11u, 0x22u, 0x33u};
        CHECK(!h.acceptHandshake(bad1, sizeof bad1));
        CHECK(!h.acceptHandshake(bad2, sizeof bad2));
    }

}

static void testGfnSessionClient() {
    using namespace xc::gfn;
    using namespace xc::provider;

    struct TransportGuard {
        ~TransportGuard() { net::setTestTransport({}); }
    } guard;

    // 1. Free-tier monitor cap + 401 capture + queue polling + keepalive + stopSession
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "gfn_access_tok";
        cfg.streamingBaseUrl = "https://cm.test";
        cfg.vpcId = "NP-SAO-01";
        cfg.tier = GfnTier::Free;
        cfg.requestedWidth = 3840;   // must clamp to 1920
        cfg.requestedHeight = 2160;  // must clamp to 1080
        cfg.requestedFps = 120;      // must clamp to 60

        int getCalls = 0, putCalls = 0, deleteCalls = 0;
        std::string seenAuthHeader;
        std::string seenStartBody;
        int startStatus = 401;

        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            if (req.method == "POST" && req.url.find("https://cm.test/v2/session?") == 0) {
                for (const auto& h : req.headers) {
                    if (h.first == "Authorization") seenAuthHeader = h.second;
                }
                seenStartBody = req.body;
                r.status = startStatus;
                if (startStatus == 401) {
                    r.body = R"({"errorMessage":"unauthorized"})";
                } else {
                    r.body = R"({
                        "session": {
                            "sessionId": "sess-gfn-1",
                            "status": 1,
                            "seatSetupInfo": {"queuePosition": 4, "seatSetupEtaSeconds": 90}
                        }
                    })";
                }
            } else if (req.method == "GET" && req.url.find("https://cm.test/v2/session/sess-gfn-1") == 0) {
                for (const auto& h : req.headers)
                    if (h.first == "Authorization") seenAuthHeader = h.second;
                ++getCalls;
                r.status = 200;
                r.body = R"({
                    "session": {
                        "sessionId": "sess-gfn-1",
                        "status": "READY",
                        "seatSetupInfo": {"queuePosition": 0, "seatSetupEtaSeconds": 0},
                        "connectionInfo": {"ip": "198.51.100.10", "port": 443, "resourcePath": "/nvst/signaling"},
                        "iceServerConfiguration": {
                            "iceServers": [{"urls": ["stun:stun.test:3478"], "username": "u", "credential": "p"}]
                        }
                    }
                })";
            } else if (req.method == "PUT" && req.url == "https://cm.test/v2/session/sess-gfn-1") {
                ++putCalls;
                r.status = 200;
                r.body = "{}";
            } else if (req.method == "DELETE" && req.url == "https://cm.test/v2/session/sess-gfn-1") {
                ++deleteCalls;
                r.status = 200;
                r.body = "{}";
            } else {
                r.status = 404;
            }
            return r;
        });

        GfnSessionClient sess(cfg);
        std::string err;
        CHECK(!sess.startSession("5001", err));
        CHECK(sess.lastStatus() == 401 && sess.isFailed());

        const auto unlinked = json::parse(seenStartBody);
        CHECK(unlinked && (*unlinked)["sessionRequestData"]["accountLinked"].isBool());
        CHECK(unlinked && !(*unlinked)["sessionRequestData"]["accountLinked"].asBool(true));

        startStatus = 200;
        sess.setAccountLinked(true);
        sess.setMaxBitrate(75000000u);
        CHECK(sess.startSession("5001", err));
        CHECK(seenAuthHeader == "GFNJWT gfn_access_tok");
        CHECK(sess.activeSessionId() == "sess-gfn-1");
        CHECK(!sess.isReady() && !sess.isFailed());
        CHECK(sess.queuePosition() == 4 && sess.queueEtaSeconds() == 90);

        auto reqJson = json::parse(seenStartBody);
        CHECK(reqJson && (*reqJson)["sessionRequestData"].isObject());
        CHECK(reqJson && (*reqJson)["sessionRequestData"]["accountLinked"].asBool());
        CHECK(reqJson && (*reqJson)["sessionRequestData"]["appLaunchMode"].asInt() == 1);
        CHECK(seenStartBody.find("GSStreamerType") != std::string::npos);
        CHECK(seenStartBody.find("WebRTC") != std::string::npos);
        const auto& mon = (*reqJson)["sessionRequestData"]["clientRequestMonitorSettings"][0];
        CHECK(mon["widthInPixels"].asInt() == 1920);
        CHECK(mon["heightInPixels"].asInt() == 1080);
        CHECK(mon["framesPerSecond"].asInt() == 60);

        auth::GfnProfile renewed;
        renewed.accessToken = "new-user-token";
        renewed.idToken = "new-streaming-token";
        sess.updateCredentials(renewed);
        bool shouldWait = false;
        CHECK(sess.pollSessionAlive(shouldWait, err));
        CHECK(getCalls == 1 && !shouldWait && sess.isReady());
        CHECK(seenAuthHeader == "GFNJWT new-streaming-token");
        CHECK(sess.activeSessionId() == "sess-gfn-1");
        CHECK(sess.wsUrl() == "wss://198.51.100.10:443/nvst/signaling");
        CHECK(sess.iceServers().size() == 1 && sess.iceServers()[0].urls[0] == "stun:stun.test:3478");

        const auto tc = sess.transportConfig();
        CHECK(tc.remoteOffersFirst && tc.clientOpensInput && !tc.requiresXboxHandshake && !tc.supportsReconnect);
        CHECK(tc.resolutionAlias == "1080HQ" && tc.regionName == "NP-SAO-01");
        CHECK(tc.iceServers.size() == 1);

        CHECK(sess.keepalive(err) && putCalls == 1);

        // WSS signaling roundtrip via fake transport factory
        auto wsShared = std::make_shared<FakeWsShared>();
        wsShared->postHandshakeFrames.push_back(buildServerWsText(
            R"({"ackid":17,"peer_msg":{"from":1,"to":2,"msg":"{\"type\":\"offer\",\"sdp\":\"v=0\\r\\na=ri.partialReliableThresholdMs:150\\r\\na=ri.hidDeviceMask:-1\\r\\na=ri.enablePartiallyReliableTransferGamepad:0x0A\\r\\n\"}"}})"));
        wsShared->postHandshakeFrames.push_back(buildServerWsText(
            R"({"peer_msg":{"msg":"{\"candidate\":\"candidate:1 1 UDP 1 127.0.0.1 9000 typ host\",\"sdpMid\":\"0\",\"sdpMLineIndex\":0}"}})"));
        sess.setWsTransportFactory([wsShared] { return std::make_unique<FakeWsTransport>(wsShared); });

        std::string dummyOffer;
        CHECK(!sess.sendSdpOffer("v=0", err));  // server-offer only

        std::string remoteOffer;
        CHECK(sess.pollSdpAnswer(remoteOffer, err));
        CHECK(remoteOffer.find("v=0") == 0);
        CHECK(sess.sendSdpAnswer("v=0\r\na=ice-pwd:pwd\r\na=ice-ufrag:uf\r\na=fingerprint:sha-256 AA:BB\r\n"
                                  "m=audio 9 RTP/AVP 111\r\nb=AS:128\r\n"
                                  "m=video 9 RTP/AVP 96\r\na=recvonly\r\n"
                                  "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\nb=TIAS:5000\r\n", err));
        CHECK(sess.sendIceCandidates({{"a=candidate:2 1 UDP 1 127.0.0.1 9001 typ host", "0", 0}}, err));
        std::vector<xcloud::IceCandidate> remoteIce;
        CHECK(sess.pollIceCandidates(remoteIce, err) && remoteIce.size() == 1);
        CHECK(remoteIce[0].candidate.find("9000") != std::string::npos);
        CHECK(sess.sendKeyframeRequest());

        {
            std::lock_guard<std::mutex> lock(wsShared->mutex);
            CHECK(wsShared->handshakeRequest.find("/sign_in?peer_id=peer-") != std::string::npos);
            CHECK(wsShared->handshakeRequest.find("Sec-WebSocket-Protocol: x-nv-sessionid.sess-gfn-1") != std::string::npos);
            CHECK(wsShared->handshakeRequest.find("gfn_access_tok") == std::string::npos);
            bool sawPeerInfo = false, sawAnswer = false, sawCand = false, sawKf = false, sawAck = false;
            for (const auto& sf : wsShared->sentFrames) {
                if (sf.opcode != 0x1u) continue;
                auto j = json::parse(std::string(sf.payload.begin(), sf.payload.end()));
                CHECK(j);
                if (!j) continue;
                if ((*j)["peer_info"]["signalingVersion"].str() == "3.0") sawPeerInfo = true;
                if ((*j)["ack"].asInt() == 17) sawAck = true;
                if (!(*j)["peer_msg"].isObject()) continue;
                CHECK((*j)["peer_msg"]["from"].asInt() == 2 && (*j)["peer_msg"]["to"].asInt() == 1);
                auto message = json::parse((*j)["peer_msg"]["msg"].str());
                CHECK(message);
                if (!message) continue;
                if ((*message)["type"].str() == "answer") {
                    sawAnswer = true;
                    const auto nvst = (*message)["nvstSdp"].str();
                    CHECK(nvst.find("a=general.icePassword:pwd") != std::string::npos);
                    CHECK(nvst.find("a=general.dtlsFingerprint:AA:BB") != std::string::npos);
                    CHECK(nvst.find("a=ri.partialReliableThresholdMs:150") != std::string::npos);
                    CHECK(nvst.find("a=vqos.adjustStreamingFpsDuringOutOfFocus:1") != std::string::npos);
                    CHECK(nvst.find("a=video.clientViewportWd:1920") != std::string::npos);
                    CHECK((*message)["sdp"].str().find("m=video 9 RTP/AVP 96\r\nb=AS:75000\r\na=recvonly\r\n")
                          != std::string::npos);
                    CHECK(nvst.find("a=vqos.bw.minimumBitrateKbps:18750\r\n") != std::string::npos);
                    CHECK(nvst.find("a=video.initialBitrateKbps:56250\r\n") != std::string::npos);
                    CHECK(nvst.find("a=vqos.bw.maximumBitrateKbps:75000\r\n") != std::string::npos);
                    CHECK(nvst.find("a=video.framePacing.pid.minTargetFrameTimeUs:15833\r\n") != std::string::npos);
                    CHECK(nvst.find("a=vqos.resControl.cpmRtc.enable:0\r\n") != std::string::npos);
                    CHECK(nvst.find("a=ri.hidDeviceMask:4294967295\r\n") != std::string::npos);
                    CHECK(nvst.find("a=ri.enablePartiallyReliableTransferGamepad:10\r\n") != std::string::npos);
                    CHECK(nvst.find("a=ri.enablePartiallyReliableTransferHid:4294967295\r\n") != std::string::npos);
                    CHECK(nvst.find("a=vqos.maxStreamFpsEstimate:") == std::string::npos);
                }
                if ((*message)["candidate"].str().find("candidate:2 ") == 0) sawCand = true;
                if ((*message)["type"].str() == "request_keyframe") sawKf = true;
            }
            CHECK(sawAck && sawPeerInfo && sawAnswer && sawCand && sawKf);
        }

        sess.stopSession();
        CHECK(deleteCalls == 1 && sess.activeSessionId().empty());
    }

    // Regional routing, dual native/WebRTC descriptors and a real queue
    // pause are distinct from an optional advertising flag.
    {
        auth::GfnProfile profile;
        profile.streamingBaseUrl = "https://prod.aby.geforcenow.nvidiagrid.net/";
        profile.idToken = "seat-token";
        profile.accessToken = "other-token";
        auto ws = std::make_shared<FakeWsShared>();
        ws->postHandshakeFrames.push_back(buildServerWsText(R"({"type":"offer","sdp":"v=0"})"));
        int stops = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response response;
            response.status = 200;
            if (req.url == auth::GfnEndpoints{}.userInfoUrl) {
                response.body = R"({"age":27})";
                return response;
            }
            if (req.url.find("/v2/serverInfo") != std::string::npos) {
                const auto hasInfoHdr = [&](const std::string& k, const std::string& v) {
                    return std::find(req.headers.begin(), req.headers.end(), std::make_pair(k, v)) != req.headers.end();
                };
                CHECK(hasInfoHdr("NV-Client-Type", "NATIVE"));
                CHECK(hasInfoHdr("NV-Client-Streamer", "NVIDIA-CLASSIC"));
                response.body = R"({"metaData":[{"key":"local-region","value":"LATAM North"},
                    {"key":"gfn-regions","value":"LATAM North,LATAM South"},
                    {"key":"LATAM North","value":"https://north.aby.geforcenow.nvidiagrid.net/"},
                    {"key":"LATAM South","value":"https://latam.aby.geforcenow.nvidiagrid.net/"}]})";
                return response;
            }
            const auto base = req.method == "POST" ? "https://latam.aby.geforcenow.nvidiagrid.net/v2/session"
                                                   : "https://control.aby.geforcenow.nvidiagrid.net/v2/session/partner";
            CHECK(req.url.rfind(base, 0) == 0);
            const auto hasHeader = [&](const std::string& k, const std::string& v) {
                return std::find(req.headers.begin(), req.headers.end(), std::make_pair(k, v)) != req.headers.end();
            };
            CHECK(hasHeader("Authorization", "GFNJWT seat-token"));
            CHECK(hasHeader("NV-Client-Type", "BROWSER"));
            CHECK(hasHeader("NV-Client-Streamer", "WEBRTC"));
            if (req.method == "POST") {
                CHECK(hasHeader("Content-Type", "application/json"));
                auto body = json::parse(req.body);
                CHECK(body && (*body)["sessionRequestData"]["userAge"].asInt() == 27);
                CHECK(body && (*body)["sessionRequestData"]["clientPlatformName"].str() == "browser");
                CHECK(body && !(*body)["sessionRequestData"].has("zone"));
                response.body = R"({"session":{"sessionId":"partner","status":1,"queuePosition":3,
                    "sessionControlInfo":{"ip":"control.aby.geforcenow.nvidiagrid.net","port":443},
                    "seatSetupInfo":{"seatSetupEta":30000},
                    "sessionAdsRequired":true,"opportunity":{"queuePaused":false}}})";
            } else if (req.method == "GET" && !stops) {
                response.body = R"({"session":{"sessionId":"partner","status":2,"connectionInfo":[
                    {"usage":14,"appLevelProtocol":4,"ip":"seat.example","port":8443,"resourcePath":"/nvst/"},
                    {"usage":14,"appLevelProtocol":1,"ip":"native.example","port":322},
                    {"usage":17,"ip":["203.0.113.17"],"port":49017}]}})";
            } else if (req.method == "GET") {
                response.body = R"({"session":{"sessionId":"partner","status":1,
                    "sessionAdsRequired":true,"opportunity":{"queuePaused":true}}})";
            } else if (req.method == "DELETE") {
                ++stops;
            }
            return response;
        });
        GfnSessionClient regional(profile, auth::GfnEndpoints{}, "LATAM South");
        regional.setWsTransportFactory([ws] { return std::make_unique<FakeWsTransport>(ws); });
        std::string err, offer;
        CHECK(regional.startSession("111", err) && regional.queuePosition() == 3);
        CHECK(regional.queueEtaSeconds() == -1);
        CHECK(regional.pollSessionStatus(err) && regional.isReady());
        CHECK(regional.pollSdpAnswer(offer, err) && offer == "v=0");
        CHECK(ws->connectedHost == "seat.example" && ws->connectedPort == 8443 && ws->connectedTls);
        CHECK(ws->handshakeRequest.find("version=3.0&peer_role=1&pairing_id=partner") != std::string::npos);
        std::vector<xcloud::IceCandidate> remote;
        CHECK(regional.pollIceCandidates(remote, err) && remote.size() == 1);
        CHECK(!remote.empty() && remote[0].candidate.find("203.0.113.17 49017") != std::string::npos);
        regional.stopSession();
        CHECK(regional.startSession("111", err));
        CHECK(regional.pollSessionStatus(err) && regional.isFailed());
        CHECK(regional.errorMessage().find("paused") != std::string::npos);
        regional.stopSession();
        CHECK(stops == 2);
    }

    // 2. Ultimate tier allows 4K120
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "ult_tok";
        cfg.streamingBaseUrl = "https://cm.test";
        cfg.tier = GfnTier::Ultimate;
        cfg.requestedWidth = 3840;
        cfg.requestedHeight = 2160;
        cfg.requestedFps = 120;
        std::string seenBody;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            seenBody = req.body;
            r.status = 200;
            r.body = R"({"session":{"sessionId":"ult-1","status":"READY"}})";
            return r;
        });
        GfnSessionClient ult(cfg);
        std::string err;
        CHECK(ult.startSession("777", err));
        auto j = json::parse(seenBody);
        const auto& mon = (*j)["sessionRequestData"]["clientRequestMonitorSettings"][0];
        CHECK(mon["widthInPixels"].asInt() == 3840);
        CHECK(mon["heightInPixels"].asInt() == 2160);
        CHECK(mon["framesPerSecond"].asInt() == 120);
        CHECK(ult.transportConfig().resolutionAlias == "1440");
        ult.stopSession();

        // Gate 2: huge/non-uint64 gameId string must not throw std::out_of_range
        CHECK(ult.startSession("99999999999999999999999", err));
        ult.stopSession();
    }

    // 3. P0/P1 regressions: positive statusCode failure, self peer_info ackid,
    //    object peer_msg.msg with nvstSdp partialReliableThresholdMs, and WS BYE keepalive termination
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://cm.test";
        cfg.deviceId = "dev-p0";

        int putCalls = 0;
        int phase = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.method == "POST") {
                if (phase == 0) {
                    r.body = R"({"requestStatus":{"statusCode":2,"statusDescription":"Seat allocation denied"},"session":{"sessionId":"bad-1","status":1}})";
                } else {
                    r.body = R"({"requestStatus":{"statusCode":1,"statusDescription":"Success"},"session":{"sessionId":"s-p0","status":2,"connectionInfo":[{"usage":14,"appLevelProtocol":4,"ip":"198.51.100.20","port":443,"resourcePath":"/nvst/"}]}})";
                }
            } else if (req.method == "PUT") {
                ++putCalls;
                r.body = "{}";
            } else {
                r.body = "{}";
            }
            return r;
        });

        GfnSessionClient sess(cfg);
        std::string err;
        // Positive requestStatus.statusCode != 1 must fail the session
        CHECK(!sess.startSession("100", err));
        CHECK(sess.isFailed() && err.find("Seat allocation denied") != std::string::npos);

        // Next session: WS self peer_info ACK + object peer_msg.msg + nvstSdp threshold + BYE keepalive
        phase = 1;
        auto wsShared = std::make_shared<FakeWsShared>();
        wsShared->postHandshakeFrames.push_back(buildServerWsText(
            R"({"ackid":42,"peer_info":{"name":"peer-dev-p0","id":7,"connected":true}})"));
        wsShared->postHandshakeFrames.push_back(buildServerWsText(
            R"({"ackid":43,"peer_msg":{"from":9,"to":7,"msg":{"type":"offer","sdp":"v=0\r\n","nvstSdp":"v=0\r\na=ri.partialReliableThresholdMs:180\r\na=ri.hidDeviceMask:0x0F\r\na=ri.enablePartiallyReliableTransferHid:0\r\na=ri.enablePartiallyReliableTransferGamepad:invalid\r\n"}}})"));
        sess.setWsTransportFactory([wsShared] { return std::make_unique<FakeWsTransport>(wsShared); });

        CHECK(sess.startSession("100", err) && sess.isReady());
        std::string offer;
        CHECK(sess.pollSdpAnswer(offer, err) && offer == "v=0\r\n");
        CHECK(sess.partialReliableThresholdMs() == 180);
        const std::string limitedAnswer = "v=0\r\na=ice-pwd:p\r\na=ice-ufrag:u\r\na=fingerprint:sha-256 11:22\r\n"
                                          "m=video 9 RTP/AVP 96\r\nb=TIAS:6000000\r\n";
        const std::string expectedPatchedAnswer = "v=0\r\na=ice-pwd:p\r\na=ice-ufrag:u\r\na=fingerprint:sha-256 11:22\r\n"
                                                  "m=video 9 RTP/AVP 96\r\nb=AS:4000\r\n";
        sess.setMaxBitrate(2000000u);
        CHECK(sess.sendSdpAnswer(limitedAnswer, err));

        // Server sends BYE -> keepalive must return false and must NOT fall back to HTTP PUT
        {
            std::lock_guard<std::mutex> lock(wsShared->mutex);
            const auto bye = buildServerWsText(R"({"peer_msg":{"from":9,"to":7,"msg":"BYE"}})");
            wsShared->rxQueue.insert(wsShared->rxQueue.end(), bye.begin(), bye.end());
            wsShared->cv.notify_all();
        }
        err.clear();
        CHECK(!sess.keepalive(err));
        CHECK(err.find("ended") != std::string::npos);
        CHECK(putCalls == 0);
        // Second keepalive after WS termination must still fail without hitting HTTP PUT
        err.clear();
        CHECK(!sess.keepalive(err));
        CHECK(putCalls == 0);

        {
            std::lock_guard<std::mutex> lock(wsShared->mutex);
            bool ackedSelfPeerInfo = false, ackedOffer = false, sawNvst180 = false, sawIds = false;
            for (const auto& sf : wsShared->sentFrames) {
                if (sf.opcode != 0x1u) continue;
                auto j = json::parse(std::string(sf.payload.begin(), sf.payload.end()));
                if (!j) continue;
                if ((*j)["ack"].asInt() == 42) ackedSelfPeerInfo = true;
                if ((*j)["ack"].asInt() == 43) ackedOffer = true;
                if ((*j)["peer_msg"].isObject()) {
                    if ((*j)["peer_msg"]["from"].asInt() == 7 && (*j)["peer_msg"]["to"].asInt() == 9) sawIds = true;
                    auto inner = json::parse((*j)["peer_msg"]["msg"].str());
                    if (inner && (*inner)["nvstSdp"].str().find("a=ri.partialReliableThresholdMs:180") != std::string::npos) {
                        sawNvst180 = true;
                        CHECK((*inner)["sdp"].str() == expectedPatchedAnswer);
                        const auto nvst = (*inner)["nvstSdp"].str();
                        CHECK(nvst.find("a=ri.hidDeviceMask:15\r\n") != std::string::npos);
                        CHECK(nvst.find("a=ri.enablePartiallyReliableTransferGamepad:1\r\n") != std::string::npos);
                        CHECK(nvst.find("a=ri.enablePartiallyReliableTransferHid:0\r\n") != std::string::npos);
                        CHECK(nvst.find("a=vqos.bw.minimumBitrateKbps:4000\r\n") != std::string::npos);
                        CHECK(nvst.find("a=video.initialBitrateKbps:4000\r\n") != std::string::npos);
                        CHECK(nvst.find("a=vqos.bw.maximumBitrateKbps:4000\r\n") != std::string::npos);
                    }
                }
            }
            CHECK(ackedSelfPeerInfo && ackedOffer && sawIds && sawNvst180);
        }
        sess.stopSession();
    }

    // 3b. PS4 Auto bitrate (13 Mbps) NVST SDP alignment (75% initial = 9750 kbps)
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://cm.test";
        net::setTestTransport([](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.method == "POST") {
                r.body = R"({"requestStatus":{"statusCode":1,"statusDescription":"Success"},"session":{"sessionId":"ps4-13m","status":2,"connectionInfo":[{"usage":14,"appLevelProtocol":4,"ip":"198.51.100.20","port":443,"resourcePath":"/nvst/"}]}})";
            } else {
                r.body = "{}";
            }
            return r;
        });
        GfnSessionClient sess(cfg);
        auto wsShared = std::make_shared<FakeWsShared>();
        wsShared->postHandshakeFrames.push_back(buildServerWsText(
            R"({"ackid":1,"peer_info":{"name":"peer-dev-p0","id":7,"connected":true}})"));
        wsShared->postHandshakeFrames.push_back(buildServerWsText(
            R"({"ackid":2,"peer_msg":{"from":9,"to":7,"msg":{"type":"offer","sdp":"v=0\r\n","nvstSdp":"v=0\r\na=ri.partialReliableThresholdMs:150\r\n"}}})"));
        sess.setWsTransportFactory([wsShared] { return std::make_unique<FakeWsTransport>(wsShared); });
        sess.setMaxBitrate(13000000u);
        sess.setResolution(1920, 1080, 60);
        std::string err;
        CHECK(sess.startSession("100028911", err) && sess.isReady());
        std::string offer;
        CHECK(sess.pollSdpAnswer(offer, err));
        const std::string ps4Answer =
            "v=0\r\na=ice-pwd:p\r\na=ice-ufrag:u\r\na=fingerprint:sha-256 AA:BB\r\n"
            "m=video 9 RTP/AVP 96\r\na=recvonly\r\n";
        CHECK(sess.sendSdpAnswer(ps4Answer, err));
        bool saw13m = false;
        {
            std::lock_guard<std::mutex> lock(wsShared->mutex);
            for (const auto& sf : wsShared->sentFrames) {
                if (sf.opcode != 0x1u) continue;
                auto j = json::parse(std::string(sf.payload.begin(), sf.payload.end()));
                if (!j) continue;
                auto inner = json::parse((*j)["peer_msg"]["msg"].str());
                if (inner && (*inner)["nvstSdp"].str().find("a=vqos.bw.maximumBitrateKbps:13000\r\n") != std::string::npos) {
                    const auto nvst = (*inner)["nvstSdp"].str();
                    CHECK(nvst.find("a=video.initialBitrateKbps:9750\r\n") != std::string::npos);
                    CHECK(nvst.find("a=vqos.bw.minimumBitrateKbps:4000\r\n") != std::string::npos);
                    CHECK((*inner)["sdp"].str().find("b=AS:13000\r\n") != std::string::npos);
                    saw13m = true;
                }
            }
        }
        CHECK(saw13m);
        sess.stopSession();
    }

    // 4. Hardening regressions: statusCode!=1 + session.errorMessage, port==0 + relative resourcePath,
    //    heartbeat echo suppression, falsy error fields (0/""/false), and remote peer_info connected:false
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://cm.test";
        cfg.deviceId = "dev-hard";

        int putCalls = 0;
        int phase = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.method == "POST") {
                if (phase == 0) {
                    // Both session.errorMessage and requestStatus.statusCode != 1 present while session.status == 1
                    r.body = R"({"requestStatus":{"statusCode":2,"statusDescription":"Denied"},
                        "session":{"sessionId":"bad-2","status":1,"errorMessage":"Quota exceeded"}})";
                } else {
                    // port == 0 and relative resourcePath without leading slash
                    r.body = R"({"requestStatus":{"statusCode":1},
                        "session":{"sessionId":"s-hard","status":2,
                        "sessionControlInfo":{"ip":"ctrl.aby.geforcenow.nvidiagrid.net","port":0},
                        "connectionInfo":[{"usage":14,"appLevelProtocol":4,"ip":"198.51.100.30","port":0,"resourcePath":"nvst/"}]}})";
                }
            } else if (req.method == "PUT") {
                ++putCalls;
                r.body = "{}";
            } else {
                r.body = "{}";
            }
            return r;
        });

        GfnSessionClient sess(cfg);
        std::string err;
        CHECK(!sess.startSession("100", err));
        CHECK(sess.isFailed() && err == "Quota exceeded");

        phase = 1;
        auto wsShared = std::make_shared<FakeWsShared>();
        // Falsy error fields must NOT kill signaling; offer must still be extracted
        wsShared->postHandshakeFrames.push_back(buildServerWsText(R"({"error":0,"ackid":50})"));
        wsShared->postHandshakeFrames.push_back(buildServerWsText(R"({"error":""})"));
        wsShared->postHandshakeFrames.push_back(buildServerWsText(R"({"error":false,"type":"offer","sdp":"v=0\r\n"})"));
        sess.setWsTransportFactory([wsShared] { return std::make_unique<FakeWsTransport>(wsShared); });

        CHECK(sess.startSession("100", err) && sess.isReady());
        CHECK(sess.wsUrl() == "wss://198.51.100.30:443/nvst/");

        std::string offer;
        CHECK(sess.pollSdpAnswer(offer, err) && offer == "v=0\r\n");

        // Server immediately echoes {"hb":1} -> keepalive must NOT bounce another {"hb":1} back
        {
            std::lock_guard<std::mutex> lock(wsShared->mutex);
            const auto hb = buildServerWsText(R"({"hb":1})");
            wsShared->rxQueue.insert(wsShared->rxQueue.end(), hb.begin(), hb.end());
            wsShared->cv.notify_all();
        }
        CHECK(sess.keepalive(err));
        {
            std::lock_guard<std::mutex> lock(wsShared->mutex);
            int hbSentCount = 0;
            for (const auto& sf : wsShared->sentFrames) {
                if (sf.opcode != 0x1u) continue;
                auto j = json::parse(std::string(sf.payload.begin(), sf.payload.end()));
                if (j && (*j)["hb"].asInt() == 1) ++hbSentCount;
            }
            CHECK(hbSentCount == 1);
        }

        // Remote peer_info connected:false must terminate signaling without falling back to HTTP PUT
        {
            std::lock_guard<std::mutex> lock(wsShared->mutex);
            const auto dc = buildServerWsText(R"({"ackid":51,"peer_info":{"name":"server","id":1,"connected":false}})");
            wsShared->rxQueue.insert(wsShared->rxQueue.end(), dc.begin(), dc.end());
            wsShared->cv.notify_all();
        }
        err.clear();
        CHECK(!sess.keepalive(err));
        CHECK(putCalls == 0);
        sess.stopSession();
    }

    // Stale load-balancer queue snapshot filter (e.g. ABYA replica stuck at initial queuePosition=579)
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";
        int step = 0;
        std::string lastPollUrl;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.method == "POST") {
                r.body = R"({"session":{"sessionId":"abya-q","status":1,
                    "sessionControlInfo":{"ip":"npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net","port":443},
                    "seatSetupInfo":{"queuePosition":579}}})";
                return r;
            }
            if (req.method == "GET" && req.url.find("/v2/session/") != std::string::npos) {
                lastPollUrl = req.url;
                ++step;
                switch (step) {
                    case 1:
                        r.body = R"({"session":{"sessionId":"abya-q","status":1,
                            "sessionControlInfo":{"ip":"npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net","port":443},
                            "seatSetupInfo":{"queuePosition":96}}})";
                        break;
                    case 2:
                    case 3:
                    case 4:
                    case 5:
                        // Repeated stale replica returning t=0 position (579) and old control host
                        r.body = R"({"session":{"sessionId":"abya-q","status":1,
                            "sessionControlInfo":{"ip":"npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net","port":443},
                            "seatSetupInfo":{"queuePosition":579}}})";
                        break;
                    case 6:
                    case 7:
                        // Near-initial stale snapshots (578) must also never revert
                        r.body = R"({"session":{"sessionId":"abya-q","status":1,
                            "sessionControlInfo":{"ip":"npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net","port":443},
                            "seatSetupInfo":{"queuePosition":578}}})";
                        break;
                    case 8:
                        // Small legitimate upward shift (Priority users entering ahead)
                        r.body = R"({"session":{"sessionId":"abya-q","status":1,
                            "sessionControlInfo":{"ip":"npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net","port":443},
                            "seatSetupInfo":{"queuePosition":101}}})";
                        break;
                    case 9:
                    case 10:
                    case 11:
                    case 12:
                    case 13:
                        // 5 consecutive polls confirming genuine non-initial jump (101 -> 180, < 2x)
                        r.body = R"({"session":{"sessionId":"abya-q","status":1,
                            "sessionControlInfo":{"ip":"npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net","port":443},
                            "seatSetupInfo":{"queuePosition":180}}})";
                        break;
                    case 14:
                        // Mixed stale seatSetupInfo (579) and fresh sessionProgress (41) -> picks 41
                        r.body = R"({"session":{"sessionId":"abya-q","status":1,
                            "sessionControlInfo":{"ip":"npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net","port":443},
                            "sessionProgress":{"queuePosition":41},
                            "seatSetupInfo":{"queuePosition":579}}})";
                        break;
                    default:
                        r.body = R"({"session":{"sessionId":"abya-q","status":2,
                            "sessionControlInfo":{"ip":"npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net","port":443},
                            "seatSetupInfo":{"queuePosition":0}}})";
                        break;
                }
                return r;
            }
            r.body = "{}";
            return r;
        });

        GfnSessionClient sess(cfg);
        std::string err;
        CHECK(sess.startSession("100", err) && sess.queuePosition() == 579);
        CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 96);
        // 6 consecutive stale polls returning 579/578 never revert queuePosition,
        // while controlBase_ still follows trusted sessionControlInfo.ip migrations.
        for (int i = 0; i < 6; ++i) {
            CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 96);
            if (i == 0) {
                CHECK(lastPollUrl.find("npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net") != std::string::npos);
            } else {
                CHECK(lastPollUrl.find("npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net") != std::string::npos);
            }
        }
        // Small legitimate upward shift applies immediately
        CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 101);
        // Non-initial upward jump (101 -> 180) requires 5 consecutive consistent polls
        for (int i = 0; i < 4; ++i) {
            CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 101);
        }
        CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 180);
        // Fresher sessionProgress (41) wins over stale seatSetupInfo (579)
        CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 41);
        CHECK(sess.pollSessionStatus(err) && sess.isReady() && sess.queuePosition() == 0);
        sess.stopSession();
    }

    // requestStatus.serverId mismatch keeps queuePosition unchanged while still following sessionControlInfo.ip
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";
        std::vector<std::string> hitUrls;
        int pollStep = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.method == "POST") {
                r.body = R"({"session":{"sessionId":"abya-srv","status":1,
                    "sessionControlInfo":{"ip":"npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net","port":443},
                    "seatSetupInfo":{"queuePosition":120}}})";
                return r;
            }
            if (req.method == "GET" && req.url.find("/v2/session/") != std::string::npos) {
                hitUrls.push_back(req.url);
                ++pollStep;
                if (pollStep == 1) {
                    r.body = R"({"requestStatus":{"statusCode":1,"serverId":"npa-aby-mvd-01"},
                        "session":{"sessionId":"abya-srv","status":1,
                        "sessionControlInfo":{"ip":"npa-aby-mvd-03.aby.geforcenow.nvidiagrid.net","port":443},
                        "seatSetupInfo":{"queuePosition":300}}})";
                    return r;
                }
                r.body = R"({"requestStatus":{"statusCode":1,"serverId":"npa-aby-mvd-03"},
                    "session":{"sessionId":"abya-srv","status":1,
                    "sessionControlInfo":{"ip":"npa-aby-mvd-03.aby.geforcenow.nvidiagrid.net","port":443},
                    "seatSetupInfo":{"queuePosition":110}}})";
                return r;
            }
            r.body = "{}";
            return r;
        });

        GfnSessionClient sess(cfg);
        std::string err;
        CHECK(sess.startSession("100", err) && sess.queuePosition() == 120);
        CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 120);
        CHECK(hitUrls.size() == 1 && hitUrls[0].find("npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net") != std::string::npos);
        CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 110);
        CHECK(hitUrls.size() == 2 && hitUrls[1].find("npa-aby-mvd-03.aby.geforcenow.nvidiagrid.net") != std::string::npos);
        sess.stopSession();
        net::setTestTransport({});
    }

    // HTTP 503 on assigned control node falls back once to regional endpoint and recovers
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";

        std::vector<std::string> hitUrls;
        int pollStep = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url.find("/v2/serverInfo") != std::string::npos) {
                r.body = R"({"metaData":[]})";
                return r;
            }
            if (req.method == "POST" && req.url.find("/v2/session") != std::string::npos) {
                r.body = R"({"session":{"sessionId":"abya-503","status":1,
                    "sessionControlInfo":{"ip":"npa-aby-mvd-03.aby.geforcenow.nvidiagrid.net","port":443},
                    "seatSetupInfo":{"queuePosition":242}}})";
                return r;
            }
            if (req.method == "GET" && req.url.find("/v2/session/") != std::string::npos) {
                hitUrls.push_back(req.url);
                ++pollStep;
                if (pollStep == 1) {
                    r.status = 503;
                    r.body = R"({"requestStatus":{"statusCode":503,"statusDescription":"SESSION_REQUEST_IN_QUEUE_ABANDONED 4A8C300F"}})";
                    return r;
                }
                if (pollStep == 2) {
                    r.body = R"({"session":{"sessionId":"abya-503","status":1,
                        "sessionControlInfo":{"ip":"npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net","port":443},
                        "seatSetupInfo":{"queuePosition":12}}})";
                    return r;
                }
                r.body = R"({"session":{"sessionId":"abya-503","status":1,
                    "sessionControlInfo":{"ip":"npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net","port":443},
                    "seatSetupInfo":{"queuePosition":10}}})";
                return r;
            }
            r.body = "{}";
            return r;
        });

        GfnSessionClient sess(cfg);
        std::string err;
        CHECK(sess.startSession("100", err) && sess.queuePosition() == 242);
        CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 12);
        CHECK(hitUrls.size() == 2);
        CHECK(hitUrls[0] == "https://npa-aby-mvd-03.aby.geforcenow.nvidiagrid.net/v2/session/abya-503");
        CHECK(hitUrls[1] == "https://latam-south.aby.geforcenow.nvidiagrid.net/v2/session/abya-503");
        CHECK(sess.pollSessionStatus(err) && sess.queuePosition() == 10);
        CHECK(hitUrls.size() == 3);
        CHECK(hitUrls[2] == "https://npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net/v2/session/abya-503");
        sess.stopSession();
        net::setTestTransport({});
    }

    // HTTP 503 on both control node and regional endpoint returns false with primary error details
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";

        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url.find("/v2/serverInfo") != std::string::npos) {
                r.body = R"({"metaData":[]})";
                return r;
            }
            if (req.method == "POST" && req.url.find("/v2/session") != std::string::npos) {
                r.body = R"({"session":{"sessionId":"abya-503-fail","status":1,
                    "sessionControlInfo":{"ip":"npa-aby-mvd-03.aby.geforcenow.nvidiagrid.net","port":443},
                    "seatSetupInfo":{"queuePosition":242}}})";
                return r;
            }
            if (req.method == "GET" && req.url.find("/v2/session/") != std::string::npos) {
                hitUrls.push_back(req.url);
                r.status = 503;
                r.body = R"({"requestStatus":{"statusCode":503,"statusDescription":"SESSION_REQUEST_IN_QUEUE_ABANDONED 4A8C300F"}})";
                return r;
            }
            r.body = "{}";
            return r;
        });

        GfnSessionClient sess(cfg);
        std::string err;
        CHECK(sess.startSession("100", err) && sess.queuePosition() == 242);
        CHECK(!sess.pollSessionStatus(err));
        CHECK(hitUrls.size() == 2);
        CHECK(hitUrls[0] == "https://npa-aby-mvd-03.aby.geforcenow.nvidiagrid.net/v2/session/abya-503-fail");
        CHECK(hitUrls[1] == "https://latam-south.aby.geforcenow.nvidiagrid.net/v2/session/abya-503-fail");
        CHECK(err.find("SESSION_REQUEST_IN_QUEUE_ABANDONED 4A8C300F") != std::string::npos);
        sess.stopSession();
        net::setTestTransport({});
    }

    // Digevo DNS fallback in startSession(): prod.DIG fails DNS -> recovers via latam-west.dig
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://prod.DIG.geforcenow.nvidiagrid.net";

        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.url);
            net::Response r;
            if (req.url == "https://prod.DIG.geforcenow.nvidiagrid.net/v2/serverInfo") {
                r.status = 0;
                r.error = "DNS lookup failed for prod.DIG.geforcenow.nvidiagrid.net (0x804101e9)";
                return r;
            }
            if (req.url == "https://latam-west.dig.geforcenow.nvidiagrid.net/v2/serverInfo") {
                r.status = 200;
                r.body = R"({"metaData":[{"key":"local-region","value":"LATAM West"},{"key":"LATAM West","value":"https://latam-west.dig.geforcenow.nvidiagrid.net"}]})";
                return r;
            }
            if (req.method == "POST" && req.url.find("https://latam-west.dig.geforcenow.nvidiagrid.net/v2/session") == 0) {
                r.status = 200;
                r.body = R"({"session":{"sessionId":"dig-ok-1","status":1,"seatSetupInfo":{"queuePosition":5}}})";
                return r;
            }
            r.status = 200;
            r.body = "{}";
            return r;
        });

        GfnSessionClient sess(cfg);
        std::string err;
        CHECK(sess.startSession("100", err) && sess.queuePosition() == 5);
        CHECK(hitUrls.size() >= 3);
        CHECK(hitUrls[0] == "https://prod.DIG.geforcenow.nvidiagrid.net/v2/serverInfo");
        CHECK(hitUrls[1] == "https://latam-west.dig.geforcenow.nvidiagrid.net/v2/serverInfo");
        CHECK(hitUrls[2].rfind("https://latam-west.dig.geforcenow.nvidiagrid.net/v2/session", 0) == 0);
        sess.stopSession();
        net::setTestTransport({});
    }
}

namespace {

class MockGfnLoopbackSignaling final : public stream::IStreamSignaling {
public:
    MockGfnLoopbackSignaling(std::shared_ptr<rtc::PeerConnection> serverPc,
                             std::string offer,
                             std::vector<xcloud::IceCandidate> serverCands)
        : serverPc_(std::move(serverPc)),
          offer_(std::move(offer)),
          serverCands_(std::move(serverCands)) {}

    provider::ProviderKind provider() const override { return provider::ProviderKind::GeForceNow; }
    const std::string& activeSessionId() const override { return sid_; }
    stream::StreamTransportConfig transportConfig() const override {
        stream::StreamTransportConfig tc;
        tc.resolutionAlias = "1080HQ";
        tc.defaultMaxBitrate = 25000000u;
        tc.remoteOffersFirst = true;
        tc.clientOpensInput = openInputLocally;
        tc.requiresXboxHandshake = false;
        tc.supportsReconnect = false;
        return tc;
    }
    bool sendSdpOffer(const std::string&, std::string&) override { return false; }
    bool pollSdpAnswer(std::string& answer, std::string&) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (delayedOfferReadyAtMs > 0 && platform::nowMs() < delayedOfferReadyAtMs) {
            return true;
        }
        answer = std::move(offer_);
        offer_.clear();
        return true;
    }
    bool sendSdpAnswer(const std::string& answer, std::string&) override {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lastAnswer = answer;
        }
        if (serverPc_) {
            serverPc_->setRemoteDescription(rtc::Description(answer, rtc::Description::Type::Answer));
        }
        return true;
    }
    bool sendIceCandidates(const std::vector<xcloud::IceCandidate>& cands, std::string&) override {
        if (serverPc_) {
            for (const auto& c : cands) {
                if (!c.candidate.empty()) {
                    serverPc_->addRemoteCandidate(rtc::Candidate(c.candidate, c.sdpMid));
                }
            }
        }
        return true;
    }
    bool pollIceCandidates(std::vector<xcloud::IceCandidate>& out, std::string&) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (delayedIceReadyAtMs > 0 && platform::nowMs() < delayedIceReadyAtMs) {
            return true;
        }
        out.swap(serverCands_);
        return true;
    }
    bool pollSessionAlive(bool& shouldWait, std::string&) override {
        ++pollAliveCount;
        shouldWait = false;
        return true;
    }
    bool keepalive(std::string& err) override {
        ++keepaliveCount;
        if (recordKeepaliveThreads.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lock(mutex_);
            keepaliveThreadIds.push_back(std::this_thread::get_id());
        }
        if (failKeepalive.load(std::memory_order_acquire)) {
            err = "GeForce NOW signaling session ended";
            return false;
        }
        return true;
    }
    int partialReliableThresholdMs() const override { return partialReliableMs; }
    bool sendKeyframeRequest() override {
        ++keyframeCount;
        return true;
    }
    void stopSession() override { ++stopCount; }
    std::vector<std::thread::id> snapshotKeepaliveThreadIds() {
        std::lock_guard<std::mutex> lock(mutex_);
        return keepaliveThreadIds;
    }

    bool openInputLocally = false;
    int partialReliableMs = 300;
    uint64_t delayedOfferReadyAtMs = 0;
    uint64_t delayedIceReadyAtMs = 0;
    std::string lastAnswer;
    std::atomic<bool> failKeepalive{false};
    std::atomic<bool> recordKeepaliveThreads{false};
    std::vector<std::thread::id> keepaliveThreadIds;
    std::atomic<int> keepaliveCount{0};
    std::atomic<int> keyframeCount{0};
    std::atomic<int> pollAliveCount{0};
    std::atomic<int> stopCount{0};

private:
    std::string sid_ = "mock-gfn-loopback";
    std::shared_ptr<rtc::PeerConnection> serverPc_;
    std::mutex mutex_;
    std::string offer_;
    std::vector<xcloud::IceCandidate> serverCands_;
};

}  // namespace

static void testServerOfferWebRtcAndIStreamSignaling() {
    using namespace xc::stream;

    // 1. GssvClient IStreamSignaling contract regression check
    {
        xcloud::GssvClient gssvCloud("xgpuweb");
        gssvCloud.setResolution(xcloud::Resolution::P720);
        auto tc720 = gssvCloud.transportConfig();
        CHECK(!tc720.remoteOffersFirst && tc720.requiresXboxHandshake && tc720.supportsReconnect);
        CHECK(tc720.resolutionAlias == "720HQ");

        gssvCloud.setResolution(xcloud::Resolution::P1440);
        CHECK(gssvCloud.transportConfig().resolutionAlias == "1440");

        xcloud::GssvClient gssvHome("xhome");
        CHECK(gssvHome.isHome() && gssvHome.provider() == provider::ProviderKind::XboxHome);
        CHECK(gssvHome.transportConfig().supportsReconnect);
    }

    // Helper to build a local server-offer PeerConnection with H.264, Opus, and NVST input channel
    auto makeServerOfferPeer = [](std::shared_ptr<rtc::PeerConnection>& outPc,
                                  std::shared_ptr<rtc::DataChannel>& outDc,
                                  std::shared_ptr<std::atomic<bool>>& outDcOpen,
                                  std::string& outOffer,
                                  std::vector<xcloud::IceCandidate>& outCands,
                                  std::function<void(const std::vector<uint8_t>&)> onServerInput,
                                  std::shared_ptr<rtc::Track>* videoOut = nullptr) {
        rtc::Configuration cfg;
        // Create a single offer after adding both tracks. Auto-negotiation
        // on createDataChannel would otherwise race the media setup.
        cfg.disableAutoNegotiation = true;
        outPc = std::make_shared<rtc::PeerConnection>(cfg);
        outDcOpen = std::make_shared<std::atomic<bool>>(false);
        std::mutex m;
        std::condition_variable cv;
        bool gathered = false;
        outPc->onLocalCandidate([&](rtc::Candidate c) {
            std::lock_guard<std::mutex> lock(m);
            xcloud::IceCandidate ic;
            ic.candidate = std::string(c);
            ic.sdpMid = c.mid();
            outCands.push_back(std::move(ic));
        });
        outPc->onGatheringStateChange([&](rtc::PeerConnection::GatheringState s) {
            if (s == rtc::PeerConnection::GatheringState::Complete) {
                {
                    std::lock_guard<std::mutex> lock(m);
                    gathered = true;
                }
                cv.notify_all();
            }
        });

        outDc = outPc->createDataChannel("input_channel_partially_reliable");
        outDc->onOpen([outDcOpen] { outDcOpen->store(true, std::memory_order_release); });
        outDc->onMessage([onServerInput = std::move(onServerInput)](rtc::message_variant msg) {
            if (auto b = std::get_if<rtc::binary>(&msg)) {
                std::vector<uint8_t> raw(b->size());
                std::memcpy(raw.data(), b->data(), b->size());
                if (onServerInput) onServerInput(raw);
            }
        });
        rtc::Description::Video v("video", rtc::Description::Direction::SendOnly);
        v.addH264Codec(96);
        v.addSSRC(7, "video");
        auto video = outPc->addTrack(v);
        if (videoOut) *videoOut = video;
        rtc::Description::Audio a("audio", rtc::Description::Direction::SendOnly);
        a.addOpusCodec(111);
        auto audio = outPc->addTrack(a);

        outPc->setLocalDescription(rtc::Description::Type::Offer);
        {
            std::unique_lock<std::mutex> lock(m);
            CHECK(cv.wait_for(lock, std::chrono::seconds(5), [&] { return gathered; }));
        }
        outPc->onLocalCandidate(nullptr);
        outPc->onGatheringStateChange(nullptr);
        auto desc = outPc->localDescription();
        CHECK(desc.has_value());
        if (desc) outOffer = std::string(*desc);
        CHECK(outOffer.find("m=video") != std::string::npos);
        CHECK(outOffer.find("m=audio") != std::string::npos);
    };

    // 2. StreamSession server-offer WebRTC + NVST input + NVST rumble + keyframe request
    {
        std::mutex rxMtx;
        std::condition_variable rxCv;
        std::vector<std::vector<uint8_t>> serverReceived;
        std::vector<Vibration> vibrations;

        std::shared_ptr<rtc::PeerConnection> serverPc;
        std::shared_ptr<rtc::Track> serverVideo;
        std::vector<uint8_t> receivedVideo;
        std::shared_ptr<rtc::DataChannel> serverDc;
        std::shared_ptr<std::atomic<bool>> serverDcOpen;
        std::string offer;
        std::vector<xcloud::IceCandidate> cands;
        makeServerOfferPeer(serverPc, serverDc, serverDcOpen, offer, cands, [&](const std::vector<uint8_t>& pkt) {
            std::lock_guard<std::mutex> lock(rxMtx);
            serverReceived.push_back(pkt);
            rxCv.notify_all();
        }, &serverVideo);

        MockGfnLoopbackSignaling sig(serverPc, offer, cands);
        StreamCallbacks cb;
        cb.video = [&](const uint8_t* data, size_t len, uint32_t, uint64_t) {
            std::lock_guard<std::mutex> lock(rxMtx);
            receivedVideo.assign(data, data + len);
            rxCv.notify_all();
        };
        cb.vibration = [&](const Vibration& v) {
            std::lock_guard<std::mutex> lock(rxMtx);
            vibrations.push_back(v);
            rxCv.notify_all();
        };

        StreamSession session(sig, cb, StreamOptions{});
        std::string err;
        CHECK(session.start(err));
        CHECK(session.isOpen());

        // One synthetic 32x32 black IDR encoded with x264 baseline, split
        // into SPS, PPS and IDR NALs. Exercise SRTP, reassembly and decoding.
        CHECK(serverVideo && serverVideo->isOpen());
        if (serverVideo && serverVideo->isOpen()) {
            uint8_t seq = 1;
            auto sendNal = [&](bool marker, std::initializer_list<uint8_t> nal) {
                std::vector<uint8_t> packet = {0x80, static_cast<uint8_t>(marker ? 0xe0 : 0x60),
                                               0, seq++, 0, 0, 0, 1, 0, 0, 0, 7};
                packet.insert(packet.end(), nal.begin(), nal.end());
                serverVideo->send(reinterpret_cast<const rtc::byte*>(packet.data()), packet.size());
            };
            sendNal(false, {0x67,0x42,0xc0,0x0a,0xd9,0x09,0x6c,0x04,0x40,0,0,3,0,0x40,0,0,0x1e,0x23,0xc4,0x89,0x92});
            sendNal(false, {0x68,0xcb,0x83,0xcb,0x20});
            sendNal(true, {0x65,0x88,0x84,0x04,0xbc,0x98,0xa0,0,0x38,0xa3,0x27,0x5d,0x78});
        }
        {
            std::unique_lock<std::mutex> lock(rxMtx);
            CHECK(rxCv.wait_for(lock, std::chrono::seconds(3), [&] { return !receivedVideo.empty(); }));
            media::VideoDecoder decoder;
            media::Picture picture;
            CHECK(decoder.init(1, false));
            CHECK(decoder.decode(receivedVideo.data(), receivedVideo.size(), picture, 1));
            CHECK(picture.width == 32 && picture.height == 32);
        }

        GamepadFrame gf;
        gf.buttons = kA;
        session.sendGamepad(gf);
        session.sendMouse(MouseFrame{5, -7, 0, 0, 0});
        session.sendKeys({KeyFrame{0x41, true}});
        // The receiver can also request an IDR while waiting for the first frame.
        const int beforeRequest = sig.keyframeCount.load();
        session.requestKeyframe();
        CHECK(sig.keyframeCount.load() == beforeRequest + 1);

        {
            std::unique_lock<std::mutex> lock(rxMtx);
            CHECK(rxCv.wait_for(lock, std::chrono::seconds(3), [&] { return serverReceived.size() >= 3; }));
            CHECK(readLe32(serverReceived[0].data()) == static_cast<uint32_t>(NvstEventType::Controller));
            CHECK(readLe32(serverReceived[1].data()) == static_cast<uint32_t>(NvstEventType::MouseMove));
            CHECK(readLe32(serverReceived[2].data()) == static_cast<uint32_t>(NvstEventType::KeyDown));
        }

        // Send NVST rumble packet from server to client
        for (int i = 0; i < 100 && !serverDcOpen->load(std::memory_order_acquire); ++i) {
            platform::sleepMs(10);
        }
        CHECK(serverDcOpen->load(std::memory_order_acquire));
        std::vector<uint8_t> rumble(24, 0);
        writeLe32(rumble.data() + 0, static_cast<uint32_t>(NvstEventType::Rumble));
        writeLe16(rumble.data() + 16, 0);
        writeLe16(rumble.data() + 18, 65535);
        writeLe16(rumble.data() + 20, 32768);
        writeLe16(rumble.data() + 22, 120);
        serverDc->send(reinterpret_cast<const rtc::byte*>(rumble.data()), rumble.size());

        {
            std::unique_lock<std::mutex> lock(rxMtx);
            CHECK(rxCv.wait_for(lock, std::chrono::seconds(3), [&] { return !vibrations.empty(); }));
            CHECK(vibrations[0].leftMotor == 100 && vibrations[0].rightMotor == 50 && vibrations[0].durationMs == 120);
        }

        session.close();
        serverPc->close();
    }

    // 3. StreamPlayer with GFN IStreamSignaling (supportsReconnect = false)
    {
        std::mutex rxMtx;
        std::condition_variable rxCv;
        std::vector<std::vector<uint8_t>> serverReceived;
        std::vector<std::vector<uint8_t>> qosReceived;

        std::shared_ptr<rtc::PeerConnection> serverPc;
        std::shared_ptr<rtc::DataChannel> serverDc;
        std::shared_ptr<std::atomic<bool>> serverDcOpen;
        std::string offer;
        std::vector<xcloud::IceCandidate> cands;
        makeServerOfferPeer(serverPc, serverDc, serverDcOpen, offer, cands, {});
        std::vector<std::shared_ptr<rtc::DataChannel>> channels;
        serverPc->onDataChannel([&](std::shared_ptr<rtc::DataChannel> ch) {
            {
                std::lock_guard<std::mutex> lock(rxMtx);
                channels.push_back(ch);
            }
            const bool qos = ch->label() == "control_channel_partially_reliable";
            ch->onMessage([&, qos](rtc::message_variant msg) {
                auto b = std::get_if<rtc::binary>(&msg);
                if (!b || b->size() < 10) return;
                const auto* data = reinterpret_cast<const uint8_t*>(b->data());
                std::lock_guard<std::mutex> lock(rxMtx);
                (qos ? qosReceived : serverReceived).emplace_back(data, data + b->size());
                rxCv.notify_all();
            });
            if (ch->label() == "input_channel_v1") {
                auto handshake = [weak = std::weak_ptr<rtc::DataChannel>(ch)] {
                    const uint8_t version[] = {0x0e, 2, 3, 0};
                    if (auto c = weak.lock()) c->send(reinterpret_cast<const rtc::byte*>(version), sizeof version);
                };
                ch->onOpen(handshake);
                if (ch->isOpen()) handshake();
            }
        });
        MockGfnLoopbackSignaling sig(serverPc, offer, cands);
        sig.openInputLocally = true;
        app::StreamPlayer player(sig);
        std::string err;
        CHECK(player.start(err));
        CHECK(player.running());

        // The first two reports must arrive even without input or a worker tick.
        {
            std::unique_lock<std::mutex> lock(rxMtx);
            CHECK(rxCv.wait_for(lock, std::chrono::seconds(2), [&] { return qosReceived.size() >= 2; }));
            if (qosReceived.size() >= 2 && qosReceived[0].size() == 56 && qosReceived[1].size() == 56) {
                CHECK(readLe16(qosReceived[0].data()) == 0x0207);
                CHECK(readLe32(qosReceived[0].data() + 12) == 1);
                CHECK(readLe32(qosReceived[1].data() + 12) == 2);
                CHECK(readLe32(qosReceived[1].data() + 40) > readLe32(qosReceived[0].data() + 40));
            } else {
                CHECK(false);
            }
        }

        input::ControllerState pad;
        pad.btnX = true;
        player.sendInput(pad, 0);
        input::KbmInput kbm;
        kbm.moved = true;
        kbm.dx = 3;
        kbm.dy = 4;
        player.sendKbm(kbm);
        player.requestKeyframe();

        {
            std::unique_lock<std::mutex> lock(rxMtx);
            auto checkPackets = [&](bool& hasPad, bool& hasMouse, bool& hasHaptics) {
                hasPad = hasMouse = hasHaptics = false;
                for (const auto& packet : serverReceived) {
                    if (packet[0] != 0x23) continue;
                    const size_t offset = packet[9] == 0x26 ? 16 : (packet[9] == 0x21 ? 12 : 10);
                    if (packet.size() <= offset) continue;
                    if (packet[offset] == 12) hasPad = true;
                    if (packet[offset] == 7) hasMouse = true;
                    if (packet[offset] == 13) hasHaptics = true;
                }
            };
            bool hasPad = false, hasMouse = false, hasHaptics = false;
            CHECK(rxCv.wait_for(lock, std::chrono::seconds(3), [&] {
                checkPackets(hasPad, hasMouse, hasHaptics);
                return hasPad && hasMouse && hasHaptics;
            }));
            for (const auto& packet : serverReceived) CHECK(packet[0] == 0x23);
            CHECK(hasPad && hasMouse && hasHaptics);
        }

        // Verify supportsReconnect == false prevents Xbox reconnect loop, and a dropped peer ends immediately
        player.requestReconnect();
        player.tick();
        CHECK(!player.isReconnecting());
        CHECK(player.running());

        serverPc->resetCallbacks();
        serverPc->close();
        for (int i = 0; i < 300 && player.running(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(!player.isReconnecting());
        CHECK(!player.running());
        CHECK(player.endCause() == SessionEndCause::ConnectionLost || player.endCause() == SessionEndCause::Other);
        CHECK(!player.endReason().empty());
        CHECK(sig.pollAliveCount.load() == 0);

        player.stop();
        for (auto& ch : channels) ch->resetCallbacks();
    }

    // 3b. Live GFN media watchdog: 15 silent ticks with 0 RTP ends stream cleanly without Xbox reconnect
    {
        std::shared_ptr<rtc::PeerConnection> serverPc;
        std::shared_ptr<rtc::DataChannel> serverDc;
        std::shared_ptr<std::atomic<bool>> serverDcOpen;
        std::string offer;
        std::vector<xcloud::IceCandidate> cands;
        makeServerOfferPeer(serverPc, serverDc, serverDcOpen, offer, cands, {});
        std::vector<std::shared_ptr<rtc::DataChannel>> channels;
        std::mutex chMtx;
        serverPc->onDataChannel([&](std::shared_ptr<rtc::DataChannel> ch) {
            {
                std::lock_guard<std::mutex> lock(chMtx);
                channels.push_back(ch);
            }
            if (ch->label() == "input_channel_v1") {
                auto handshake = [weak = std::weak_ptr<rtc::DataChannel>(ch)] {
                    const uint8_t version[] = {0x0e, 2, 3, 0};
                    if (auto c = weak.lock()) c->send(reinterpret_cast<const rtc::byte*>(version), sizeof version);
                };
                ch->onOpen(handshake);
                if (ch->isOpen()) handshake();
            }
        });
        MockGfnLoopbackSignaling sig(serverPc, offer, cands);
        sig.openInputLocally = true;
        app::StreamPlayer player(sig);
        std::string err;
        CHECK(player.start(err));
        CHECK(player.running());
        for (int i = 0; i < 14; ++i) {
            player.tick();
            CHECK(player.running());
            CHECK(!player.isReconnecting());
        }
        player.tick();  // 15th silent tick (0 packets, 0 audio): watchdog trips
        CHECK(!player.running());
        CHECK(!player.isReconnecting());
        CHECK(player.endCause() == SessionEndCause::ConnectionLost);
        player.stop();
        serverPc->resetCallbacks();
        serverPc->close();
        for (auto& ch : channels) ch->resetCallbacks();
    }

    // 4. Gate 2: server-offer multi-channel arrival + concurrent input/detach safety
    {
        rtc::Configuration cfg;
        auto serverPc = std::make_shared<rtc::PeerConnection>(cfg);
        std::mutex m;
        std::condition_variable cv;
        bool gathered = false;
        std::vector<xcloud::IceCandidate> cands;
        serverPc->onLocalCandidate([&](rtc::Candidate c) {
            std::lock_guard<std::mutex> lock(m);
            cands.push_back({std::string(c), c.mid(), 0});
        });
        serverPc->onGatheringStateChange([&](rtc::PeerConnection::GatheringState s) {
            if (s == rtc::PeerConnection::GatheringState::Complete) {
                {
                    std::lock_guard<std::mutex> lock(m);
                    gathered = true;
                }
                cv.notify_all();
            }
        });

        auto dcRel = serverPc->createDataChannel("input_channel_v1");
        auto dcUnrel = serverPc->createDataChannel("input_channel_partially_reliable");
        auto dcCtrl = serverPc->createDataChannel("control");
        auto dcMsg = serverPc->createDataChannel("message");
        (void)dcCtrl;
        (void)dcMsg;
        std::atomic<int> receivedPackets{0};
        auto hookRx = [&](const std::shared_ptr<rtc::DataChannel>& dc) {
            dc->onMessage([&](rtc::message_variant) { ++receivedPackets; });
        };
        hookRx(dcRel);
        hookRx(dcUnrel);

        rtc::Description::Video v("video", rtc::Description::Direction::SendOnly);
        v.addH264Codec(96);
        auto vTrack = serverPc->addTrack(v);
        rtc::Description::Audio a("audio", rtc::Description::Direction::SendOnly);
        a.addOpusCodec(111);
        auto aTrack = serverPc->addTrack(a);
        (void)vTrack;
        (void)aTrack;

        serverPc->setLocalDescription(rtc::Description::Type::Offer);
        {
            std::unique_lock<std::mutex> lock(m);
            CHECK(cv.wait_for(lock, std::chrono::seconds(5), [&] {
                return gathered || serverPc->gatheringState() == rtc::PeerConnection::GatheringState::Complete;
            }));
        }
        const std::string offer = std::string(*serverPc->localDescription());
        MockGfnLoopbackSignaling sig(serverPc, offer, cands);
        StreamCallbacks cb;
        StreamSession session(sig, cb, StreamOptions{});
        std::string err;
        CHECK(session.start(err));
        CHECK(session.isOpen());

        std::atomic<bool> stopSend{false};
        std::thread writer([&] {
            uint32_t seq = 0;
            while (!stopSend.load(std::memory_order_acquire)) {
                GamepadFrame gf;
                gf.buttons = (seq++ & 1u) ? kA : kB;
                session.sendGamepad(gf);
                session.sendMouse(MouseFrame{1, 1, 0, 0, 0});
                session.sendKeys({KeyFrame{0x41, true}, KeyFrame{0x41, false}});
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        session.close();
        stopSend.store(true, std::memory_order_release);
        writer.join();
        CHECK(receivedPackets.load() >= 1);
        serverPc->close();
    }

    // 5. P0: 0x0e handshake echo, delayed trickle ICE (>150 ms), orphaned RTX stripping,
    //    and rumble + lifecycle callbacks on input_channel_partially_reliable
    {
        rtc::Configuration cfg;
        cfg.disableAutoNegotiation = true;
        auto serverPc = std::make_shared<rtc::PeerConnection>(cfg);
        std::mutex m;
        std::condition_variable cv;
        bool gathered = false;
        std::vector<xcloud::IceCandidate> cands;
        serverPc->onLocalCandidate([&](rtc::Candidate c) {
            std::lock_guard<std::mutex> lock(m);
            cands.push_back({std::string(c), c.mid(), 0});
        });
        serverPc->onGatheringStateChange([&](rtc::PeerConnection::GatheringState s) {
            if (s == rtc::PeerConnection::GatheringState::Complete) {
                {
                    std::lock_guard<std::mutex> lock(m);
                    gathered = true;
                }
                cv.notify_all();
            }
        });

        // Offer H.264 + H.264-RTX + H.265 + orphaned H.265-RTX + AV1 + orphaned AV1-RTX (with rtx-time)
        auto dummyDc = serverPc->createDataChannel("bootstrap");
        (void)dummyDc;
        auto ctrlDc = serverPc->createDataChannel("control_channel");
        auto traceDc = serverPc->createDataChannel("remote_trace_channel");
        rtc::Description::Video v("video", rtc::Description::Direction::SendOnly);
        v.addH264Codec(96);
        v.addRtxCodec(97, 96, 90000);
        v.addH265Codec(98);
        v.addRtxCodec(99, 98, 90000);
        v.addAV1Codec(100);
        rtc::Description::Media::RtpMap av1Rtx("101 rtx/90000");
        av1Rtx.fmtps.emplace_back("apt=100;rtx-time=3000");
        v.addRtpMap(av1Rtx);
        auto vTrack = serverPc->addTrack(v);
        (void)vTrack;
        rtc::Description::Audio a("audio", rtc::Description::Direction::SendOnly);
        a.addOpusCodec(111);
        a.addRtpMap(rtc::Description::Media::RtpMap("112 red/48000/2"));
        a.addRtpMap(rtc::Description::Media::RtpMap("113 multiopus/48000/6"));
        a.addRtpMap(rtc::Description::Media::RtpMap("114 CN/48000"));
        auto aTrack = serverPc->addTrack(a);
        (void)aTrack;

        std::vector<uint8_t> echoedHandshake;
        bool sawHapticsEnable = false;
        bool sawCursorCaptureCmd = false;
        std::vector<uint8_t> seenMouseAbs;
        std::shared_ptr<rtc::DataChannel> srvPartial, srvControlPartial, srvCursor;
        std::vector<std::shared_ptr<rtc::DataChannel>> srvChans;
        serverPc->onDataChannel([&](std::shared_ptr<rtc::DataChannel> ch) {
            {
                std::lock_guard<std::mutex> lock(m);
                srvChans.push_back(ch);
                if (ch->label() == "input_channel_partially_reliable") srvPartial = ch;
                if (ch->label() == "control_channel_partially_reliable") srvControlPartial = ch;
                if (ch->label() == "cursor_channel") srvCursor = ch;
            }
            if (ch->label() == "input_channel_partially_reliable") {
                ch->onMessage([&](rtc::message_variant msg) {
                    if (auto b = std::get_if<rtc::binary>(&msg)) {
                        if (b->size() == 12 + kNvstMouseAbsPacketSize &&
                            static_cast<uint8_t>((*b)[0]) == 0x23u &&
                            readLe32(reinterpret_cast<const uint8_t*>(b->data()) + 12) ==
                                static_cast<uint32_t>(NvstEventType::MouseAbsolute)) {
                            std::lock_guard<std::mutex> lock(m);
                            seenMouseAbs.assign(reinterpret_cast<const uint8_t*>(b->data()),
                                                reinterpret_cast<const uint8_t*>(b->data()) + b->size());
                            cv.notify_all();
                        }
                    }
                });
            }
            if (ch->label() == "control_channel_partially_reliable") {
                ch->onMessage([&](rtc::message_variant msg) {
                    if (auto b = std::get_if<rtc::binary>(&msg); b && b->size() == 5) {
                        const auto* d = reinterpret_cast<const uint8_t*>(b->data());
                        if (d[0] == 0x08u && d[1] == 0x03u && d[2] == 0x01u && d[3] == 0x00u && d[4] == 0x01u) {
                            std::lock_guard<std::mutex> lock(m);
                            sawCursorCaptureCmd = true;
                            cv.notify_all();
                        }
                    }
                });
            }
            if (ch->label() == "input_channel_v1") {
                ch->onMessage([&](rtc::message_variant msg) {
                    if (auto b = std::get_if<rtc::binary>(&msg)) {
                        if (b->size() == 4 && static_cast<uint8_t>((*b)[0]) == 0x0eu) {
                            std::lock_guard<std::mutex> lock(m);
                            echoedHandshake.assign(reinterpret_cast<const uint8_t*>(b->data()),
                                                   reinterpret_cast<const uint8_t*>(b->data()) + b->size());
                            cv.notify_all();
                        } else if (b->size() == 10 + kNvstHapticsPacketSize &&
                                   static_cast<uint8_t>((*b)[0]) == 0x23u &&
                                   static_cast<uint8_t>((*b)[9]) == 0x22u &&
                                   readLe32(reinterpret_cast<const uint8_t*>(b->data()) + 10) ==
                                       static_cast<uint32_t>(NvstEventType::Haptics) &&
                                   static_cast<uint8_t>((*b)[15]) == 1u) {
                            std::lock_guard<std::mutex> lock(m);
                            sawHapticsEnable = true;
                            cv.notify_all();
                        }
                    }
                });
                auto sendHs = [weak = std::weak_ptr<rtc::DataChannel>(ch)] {
                    const uint8_t hs[] = {0x0eu, 0x02u, 0x03u, 0x01u};
                    if (auto c = weak.lock()) c->send(reinterpret_cast<const rtc::byte*>(hs), sizeof hs);
                };
                ch->onOpen(sendHs);
                if (ch->isOpen()) sendHs();
            }
        });

        serverPc->setLocalDescription(rtc::Description::Type::Offer);
        {
            std::unique_lock<std::mutex> lock(m);
            CHECK(cv.wait_for(lock, std::chrono::seconds(5), [&] {
                return gathered || serverPc->gatheringState() == rtc::PeerConnection::GatheringState::Complete;
            }));
        }
        // Strip inline candidates from offer so trickle ICE is strictly required,
        // and delay trickle candidates by 250 ms to verify no 50 ms early break.
        std::string rawOffer = std::string(*serverPc->localDescription());
        std::string trickleOffer;
        {
            std::istringstream iss(rawOffer);
            std::string line;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.rfind("a=candidate:", 0) == 0 || line == "a=end-of-candidates") continue;
                trickleOffer += line + "\r\n";
            }
        }

        MockGfnLoopbackSignaling sig(serverPc, trickleOffer, cands);
        sig.openInputLocally = true;
        sig.partialReliableMs = 175;
        sig.delayedIceReadyAtMs = platform::nowMs() + 250u;

        std::vector<Vibration> partialRumbles;
        std::vector<bool> remoteCursorEvents;
        std::atomic<bool> closedFired{false};
        StreamCallbacks cb;
        cb.vibration = [&](const Vibration& vib) {
            std::lock_guard<std::mutex> lock(m);
            partialRumbles.push_back(vib);
            cv.notify_all();
        };
        cb.remoteCursor = [&](bool vis) {
            std::lock_guard<std::mutex> lock(m);
            remoteCursorEvents.push_back(vis);
            cv.notify_all();
        };
        cb.closed = [&](const std::string&, bool, SessionEndCause) {
            closedFired.store(true, std::memory_order_release);
            cv.notify_all();
        };

        StreamSession session(sig, cb, StreamOptions{});
        std::string err;
        CHECK(session.start(err));
        CHECK(session.isOpen());

        // Verify orphaned RTX payload types (99, 101) and non-H.264 codecs (98, 100) were stripped,
        // while H.264 (96) and its RTX (97) remain in the SDP answer.
        CHECK(sig.lastAnswer.find("a=rtpmap:96 H264/90000") != std::string::npos);
        CHECK(sig.lastAnswer.find("a=rtpmap:97 RTX/90000") != std::string::npos ||
              sig.lastAnswer.find("a=rtpmap:97 rtx/90000") != std::string::npos);
        CHECK(sig.lastAnswer.find("a=rtpmap:98 ") == std::string::npos);
        CHECK(sig.lastAnswer.find("a=rtpmap:99 ") == std::string::npos);
        CHECK(sig.lastAnswer.find("a=rtpmap:100 ") == std::string::npos);
        CHECK(sig.lastAnswer.find("a=rtpmap:101 ") == std::string::npos);
        // Verify non-Opus audio payload types (RED, multiopus, CN) were stripped, keeping Opus (111).
        CHECK(sig.lastAnswer.find("a=rtpmap:111 opus/48000") != std::string::npos ||
              sig.lastAnswer.find("a=rtpmap:111 OPUS/48000") != std::string::npos);
        CHECK(sig.lastAnswer.find("a=rtpmap:112 ") == std::string::npos);
        CHECK(sig.lastAnswer.find("a=rtpmap:113 ") == std::string::npos);
        CHECK(sig.lastAnswer.find("a=rtpmap:114 ") == std::string::npos);

        // Verify server-opened control_channel and remote_trace_channel stay alive when receiving messages.
        for (int i = 0; i < 100 && (!ctrlDc->isOpen() || !traceDc->isOpen()); ++i) platform::sleepMs(10);
        CHECK(ctrlDc->isOpen());
        CHECK(traceDc->isOpen());
        if (ctrlDc->isOpen()) ctrlDc->send("{\"ping\":1}");
        if (traceDc->isOpen()) traceDc->send("{\"trace\":1}");
        platform::sleepMs(50);
        CHECK(ctrlDc->isOpen());
        CHECK(traceDc->isOpen());
        CHECK(!closedFired.load(std::memory_order_acquire));

        // Verify exact 0x0e handshake echo and haptics=1 arrived on input_channel_v1
        {
            std::unique_lock<std::mutex> lock(m);
            CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] {
                return echoedHandshake.size() == 4 && sawHapticsEnable;
            }));
            CHECK((echoedHandshake == std::vector<uint8_t>{0x0eu, 0x02u, 0x03u, 0x01u}));
            CHECK(sawHapticsEnable);
        }

        // Verify rumble delivered over input_channel_partially_reliable invokes cb.vibration
        std::shared_ptr<rtc::DataChannel> partialSnap, controlSnap, cursorSnap;
        for (int i = 0; i < 100; ++i) {
            {
                std::lock_guard<std::mutex> lock(m);
                partialSnap = srvPartial;
                controlSnap = srvControlPartial;
                cursorSnap = srvCursor;
            }
            if (partialSnap && partialSnap->isOpen() && controlSnap && controlSnap->isOpen()) break;
            platform::sleepMs(10);
        }
        // Verify 0x0308=1 cursor capture command arrived on control_channel_partially_reliable
        {
            std::unique_lock<std::mutex> lock(m);
            CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return sawCursorCaptureCmd; }));
            CHECK(sawCursorCaptureCmd);
        }
        // cursor_channel is intentionally NOT opened (so GFN composites the cursor in video);
        // verify 0x010f cursor visibility events on control_channel_partially_reliable still parse.
        CHECK(!cursorSnap);
        CHECK(controlSnap && controlSnap->isOpen());
        if (controlSnap && controlSnap->isOpen()) {
            const uint8_t curShow[] = {0x0fu, 0x01u, 0x04u, 0x00u, 0x07u, 0x00u, 0x00u, 0x00u};
            const uint8_t curHide6[] = {0x0fu, 0x01u, 0x02u, 0x00u, 0x00u, 0x00u};
            controlSnap->send(reinterpret_cast<const rtc::byte*>(curShow), sizeof curShow);
            controlSnap->send(reinterpret_cast<const rtc::byte*>(curHide6), sizeof curHide6);
            std::unique_lock<std::mutex> lock(m);
            CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return remoteCursorEvents.size() >= 2; }));
            CHECK(remoteCursorEvents.size() == 2 &&
                  remoteCursorEvents[0] == true &&
                  remoteCursorEvents[1] == false);
        }
        // Verify sendMouseAbsolute routes over input_channel_partially_reliable
        session.sendMouseAbsolute(960, 540, 1920, 1080);
        {
            std::unique_lock<std::mutex> lock(m);
            CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return !seenMouseAbs.empty(); }));
            CHECK(seenMouseAbs.size() == 12 + kNvstMouseAbsPacketSize);
            if (seenMouseAbs.size() == 12 + kNvstMouseAbsPacketSize) {
                CHECK(((seenMouseAbs[16] << 8) | seenMouseAbs[17]) == 960);
                CHECK(((seenMouseAbs[18] << 8) | seenMouseAbs[19]) == 540);
            }
        }
        CHECK(partialSnap && partialSnap->isOpen());
        if (partialSnap && partialSnap->isOpen()) {
            std::vector<uint8_t> rumble(24, 0);
            writeLe32(rumble.data() + 0, static_cast<uint32_t>(NvstEventType::Rumble));
            writeLe16(rumble.data() + 16, 0);
            writeLe16(rumble.data() + 18, 65535);
            writeLe16(rumble.data() + 20, 0);
            writeLe16(rumble.data() + 22, 90);
            partialSnap->send(reinterpret_cast<const rtc::byte*>(rumble.data()), rumble.size());
            std::unique_lock<std::mutex> lock(m);
            CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return !partialRumbles.empty(); }));
            CHECK(!partialRumbles.empty() && partialRumbles[0].leftMotor == 100 && partialRumbles[0].durationMs == 90);
            lock.unlock();

            // Both server- and client-opened control channels carry TLV rumble.
            CHECK(controlSnap && controlSnap->isOpen());
            if (controlSnap && controlSnap->isOpen()) {
                CHECK(controlSnap->reliability().unordered);
                CHECK(controlSnap->reliability().maxPacketLifeTime == std::chrono::milliseconds(175));
                const uint8_t tlv[] = {0x0b, 1, 10, 0, 1, 0, 6, 0, 1, 0, 0, 0, 0xff, 0xff};
                for (const auto& channel : {ctrlDc, controlSnap}) {
                    channel->send(reinterpret_cast<const rtc::byte*>(tlv), sizeof tlv);
                }
                lock.lock();
                CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return partialRumbles.size() == 3; }));
                if (partialRumbles.size() == 3) {
                    CHECK(partialRumbles[1].rightMotor == 100 && partialRumbles[2].durationMs == 1000);
                }
                lock.unlock();
                controlSnap->close();
                platform::sleepMs(50);
                CHECK(session.isOpen() && !closedFired.load(std::memory_order_acquire));
            }

            // Closing input_channel_partially_reliable must tear down the stream cleanly
            partialSnap->close();
            lock.lock();
            CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return closedFired.load(std::memory_order_acquire); }));
        }

        session.close();
        for (auto& ch : srvChans) ch->resetCallbacks();
        serverPc->resetCallbacks();
        serverPc->close();
    }

    // 6. P0: startServerOffer() periodic keepalive during delayed SDP offer +
    //    StreamSession::tick() tearing down an active GFN stream on keepalive() failure
    {
        rtc::Configuration cfg;
        cfg.disableAutoNegotiation = true;
        auto serverPc = std::make_shared<rtc::PeerConnection>(cfg);
        std::mutex m;
        std::condition_variable cv;
        bool gathered = false;
        std::vector<xcloud::IceCandidate> cands;
        serverPc->onLocalCandidate([&](rtc::Candidate c) {
            std::lock_guard<std::mutex> lock(m);
            cands.push_back({std::string(c), c.mid(), 0});
        });
        serverPc->onGatheringStateChange([&](rtc::PeerConnection::GatheringState s) {
            if (s == rtc::PeerConnection::GatheringState::Complete) {
                {
                    std::lock_guard<std::mutex> lock(m);
                    gathered = true;
                }
                cv.notify_all();
            }
        });
        auto dummyDc = serverPc->createDataChannel("bootstrap");
        (void)dummyDc;
        rtc::Description::Video v("video", rtc::Description::Direction::SendOnly);
        v.addH264Codec(96);
        auto vTrack = serverPc->addTrack(v);
        (void)vTrack;
        rtc::Description::Audio a("audio", rtc::Description::Direction::SendOnly);
        a.addOpusCodec(111);
        auto aTrack = serverPc->addTrack(a);
        (void)aTrack;

        std::vector<std::shared_ptr<rtc::DataChannel>> srvChans;
        serverPc->onDataChannel([&](std::shared_ptr<rtc::DataChannel> ch) {
            {
                std::lock_guard<std::mutex> lock(m);
                srvChans.push_back(ch);
            }
            if (ch->label() == "input_channel_v1") {
                auto sendHs = [weak = std::weak_ptr<rtc::DataChannel>(ch)] {
                    const uint8_t hs[] = {0x0eu, 0x02u, 0x03u, 0x00u};
                    if (auto c = weak.lock()) c->send(reinterpret_cast<const rtc::byte*>(hs), sizeof hs);
                };
                ch->onOpen(sendHs);
                if (ch->isOpen()) sendHs();
            }
        });
        serverPc->setLocalDescription(rtc::Description::Type::Offer);
        {
            std::unique_lock<std::mutex> lock(m);
            CHECK(cv.wait_for(lock, std::chrono::seconds(5), [&] {
                return gathered || serverPc->gatheringState() == rtc::PeerConnection::GatheringState::Complete;
            }));
        }
        const std::string offer = std::string(*serverPc->localDescription());

        MockGfnLoopbackSignaling sig(serverPc, offer, cands);
        sig.openInputLocally = true;
        sig.delayedOfferReadyAtMs = platform::nowMs() + 140u;

        std::atomic<bool> closedFired{false};
        std::atomic<bool> closedRecoverable{true};
        StreamCallbacks cb;
        cb.closed = [&](const std::string&, bool recoverable, SessionEndCause) {
            closedRecoverable.store(recoverable, std::memory_order_release);
            closedFired.store(true, std::memory_order_release);
            cv.notify_all();
        };

        StreamOptions opt;
        opt.keepaliveIntervalMs = 40;
        StreamSession session(sig, cb, opt);
        std::string err;
        CHECK(session.start(err));
        CHECK(session.isOpen());
        // Periodic keepalive must have fired while waiting for the delayed SDP offer
        CHECK(sig.keepaliveCount.load() >= 2);

        // Sequential tick() keepalives must reuse a single worker thread (avoiding thread churn on PS4)
        sig.recordKeepaliveThreads.store(true, std::memory_order_release);
        const int beforeReuseCheck = sig.keepaliveCount.load();
        for (int i = 0; i < 60 && sig.keepaliveCount.load() < beforeReuseCheck + 3; ++i) {
            session.tick();
            platform::sleepMs(25);
        }
        sig.recordKeepaliveThreads.store(false, std::memory_order_release);
        const auto threadIds = sig.snapshotKeepaliveThreadIds();
        CHECK(threadIds.size() >= 2);
        for (size_t i = 1; i < threadIds.size(); ++i) {
            CHECK(threadIds[i] == threadIds[0]);
        }

        // Now fail keepalive -> tick() must close the stream cleanly with recoverable == false
        sig.failKeepalive.store(true, std::memory_order_release);
        for (int i = 0; i < 60 && !closedFired.load(std::memory_order_acquire); ++i) {
            session.tick();
            platform::sleepMs(20);
        }
        CHECK(closedFired.load(std::memory_order_acquire));
        CHECK(!closedRecoverable.load(std::memory_order_acquire));
        CHECK(!session.isOpen());

        session.close();
        for (auto& ch : srvChans) ch->resetCallbacks();
        serverPc->resetCallbacks();
        serverPc->close();
    }
}

static void testXCloud4StreamQualityAndRepair() {
    using namespace xc::stream;
    // 1. SDP b=AS video bandwidth injection (insert, replace, audio untouched)
    {
        std::string sdp =
            "v=0\r\n"
            "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
            "c=IN IP4 0.0.0.0\r\n"
            "a=rtpmap:111 opus/48000/2\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 100 101\r\n"
            "c=IN IP4 0.0.0.0\r\n"
            "a=rtpmap:100 H264/90000\r\n"
            "a=rtpmap:101 H264/90000\r\n";
        CHECK(patchSdpVideoBandwidth(sdp, 8000));
        auto info = inspectSdpVideoBandwidth(sdp);
        CHECK(info.videoSections == 1 && info.asLines == 1 && info.firstAsKbps == 8000);
        // Audio section must remain untouched
        const size_t audioPos = sdp.find("m=audio");
        const size_t videoPos = sdp.find("m=video");
        CHECK(sdp.substr(audioPos, videoPos - audioPos).find("b=AS:") == std::string::npos);
        // Replace existing b=AS without duplicating lines
        CHECK(patchSdpVideoBandwidth(sdp, 12000));
        info = inspectSdpVideoBandwidth(sdp);
        CHECK(info.asLines == 1 && info.firstAsKbps == 12000);
    }

    // 2. Offer RTX + FlexFEC-03 & Answer negotiation parser
    {
        std::string offer =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 102\r\n"
            "a=rtpmap:102 H264/90000\r\n"
            "a=fmtp:102 profile-level-id=42e02a\r\n";
        RtxFecOffer off;
        CHECK(patchOfferWithRtxAndFlexFec(offer, off));
        CHECK(off.mediaPt == 102 && off.rtxPt == 103 && off.fecPt == 49);
        CHECK(offer.find("a=rtpmap:103 rtx/90000") != std::string::npos);
        CHECK(offer.find("a=fmtp:103 apt=102") != std::string::npos);
        CHECK(offer.find("a=rtpmap:49 flexfec-03/90000") != std::string::npos);

        const std::string answer =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 102 103 49\r\n"
            "a=rtpmap:102 H264/90000\r\n"
            "a=rtpmap:103 rtx/90000\r\n"
            "a=fmtp:103 apt=102\r\n"
            "a=rtpmap:49 flexfec-03/90000\r\n"
            "a=ssrc:1111 cname:v\r\n"
            "a=ssrc:2222 cname:v\r\n"
            "a=ssrc:3333 cname:v\r\n"
            "a=ssrc-group:FID 1111 2222\r\n"
            "a=ssrc-group:FEC-FR 1111 3333\r\n";
        const auto neg = parseAnswerRtxAndFlexFec(answer);
        CHECK(neg.rtxAccepted && neg.fecAccepted);
        CHECK(neg.mediaPt == 102 && neg.rtxPt == 103 && neg.fecPt == 49);
        CHECK(neg.mediaSsrc == 1111 && neg.rtxSsrc == 2222 && neg.fecSsrc == 3333);

        // 3. RTX unwrap (RFC 4588)
        VideoRepair repair;
        repair.configure(neg);
        CHECK(repair.enabled());
        const uint8_t rtxPkt[] = {
            0x80, 0xE7, 0x00, 0x55,  // M=1, PT=103 (rtx), rtxSeq=85
            0x00, 0x01, 0x02, 0x03,  // timestamp
            0x00, 0x00, 0x08, 0xAE,  // ssrc=2222
            0x12, 0x34,              // OSN = 0x1234
            0x65, 0x88, 0x99, 0xAA   // original H.264 payload
        };
        std::vector<uint8_t> unwrapped;
        CHECK(repair.isRtxPacket(rtxPkt, sizeof(rtxPkt)));
        CHECK(repair.unwrapRtx(rtxPkt, sizeof(rtxPkt), unwrapped));
        CHECK(unwrapped.size() == 16);
        CHECK((unwrapped[1] & 0x7Fu) == 102 && (unwrapped[1] & 0x80u) != 0);
        CHECK(unwrapped[2] == 0x12 && unwrapped[3] == 0x34);
        CHECK(unwrapped[11] == static_cast<uint8_t>(1111 & 0xFF));
        CHECK(unwrapped[12] == 0x65 && unwrapped[15] == 0xAA);

        // 4. FlexFEC-03 1-packet XOR recovery (draft-03, K=1 15-bit mask)
        auto makeMedia = [](uint16_t seq, uint32_t ts, uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3) {
            return std::vector<uint8_t>{
                0x80, 102, static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq),
                static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts),
                0x00, 0x00, 0x04, 0x57,  // ssrc = 1111 (0x0457)
                b0, b1, b2, b3
            };
        };
        const auto p10 = makeMedia(10, 90000, 0x11, 0x22, 0x33, 0x44);
        const auto p11 = makeMedia(11, 90000, 0x55, 0x66, 0x77, 0x88);  // dropped!
        std::vector<uint8_t> fecPkt(12 + 20 + 4, 0);
        fecPkt[0] = 0x80;
        fecPkt[1] = 49;  // fecPt
        fecPkt[2] = 0x00; fecPkt[3] = 0x01;
        fecPkt[8] = 0x00; fecPkt[9] = 0x00; fecPkt[10] = 0x0D; fecPkt[11] = 0x05;  // ssrc = 3333
        // FlexFEC header (20 bytes) starting at offset 12
        fecPkt[12] = 0x00;  // R=0, F=0, P/X/CC=0
        fecPkt[13] = static_cast<uint8_t>(p10[1] ^ p11[1]);
        fecPkt[14] = 0x00; fecPkt[15] = 0x00;  // lenRecovery = 4 ^ 4 = 0
        for (int i = 0; i < 4; ++i) fecPkt[16 + i] = static_cast<uint8_t>(p10[4 + i] ^ p11[4 + i]);
        fecPkt[20] = 0x00; fecPkt[21] = 0x00; fecPkt[22] = 0x04; fecPkt[23] = 0x57;  // protected ssrc = 1111
        fecPkt[24] = 0x00; fecPkt[25] = 10;  // SN base = 10
        fecPkt[26] = 0xE0; fecPkt[27] = 0x00;  // K=1, bits for offset 0 (seq 10) and offset 1 (seq 11)
        for (int i = 0; i < 4; ++i) fecPkt[32 + i] = static_cast<uint8_t>(p10[12 + i] ^ p11[12 + i]);

        std::vector<std::vector<uint8_t>> recovered;
        repair.onMediaPacket(p10.data(), p10.size(), 100, recovered);
        CHECK(recovered.empty());
        CHECK(repair.isFecPacket(fecPkt.data(), fecPkt.size()));
        CHECK(repair.onFecPacket(fecPkt.data(), fecPkt.size(), 105, recovered));
        CHECK(recovered.size() == 1);
        CHECK(recovered[0] == p11);
        CHECK(repair.fecRecovered() == 1);
    }

    // 5. KeyframeLimiter coalescing and 4-per-5s sliding cap
    {
        KeyframeLimiter lim;
        CHECK(lim.allowRequest(1000));
        CHECK(!lim.allowRequest(1100));  // suppressed within 500 ms without new gap
        lim.observeGap();
        CHECK(lim.allowRequest(1200));   // allowed because a fresh gap occurred
        CHECK(lim.allowRequest(2000));
        CHECK(lim.allowRequest(2600));
        CHECK(!lim.allowRequest(3000));  // 5s sliding cap of 4 reached
        CHECK(lim.allowRequest(6100));   // oldest grant expired (>5000 ms)
    }
}

static void testHevcReceiverAndGfnBitstreamFormat() {
    using namespace xc::stream;
    using xc::media::VideoCodec;

    // 1. GFN nvstSdp bitStreamFormat helper
    {
        const std::string h264Sdp =
            "v=0\r\nm=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=rtpmap:111 opus/48000/2\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96 97\r\n"
            "a=rtpmap:96 H264/90000\r\na=rtpmap:97 rtx/90000\r\n";
        const std::string h265Sdp =
            "v=0\r\nm=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=rtpmap:111 opus/48000/2\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 102 103\r\n"
            "a=rtpmap:102 H265/90000\r\na=rtpmap:103 rtx/90000\r\n";
        const std::string hevcLowerSdp =
            "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 104\r\na=rtpmap:104 hevc/90000\r\n";
        const std::string audioOnlySdp =
            "v=0\r\nm=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=rtpmap:111 H265/90000\r\n";
        CHECK(xc::gfn::gfnBitstreamFormatForSdp(h264Sdp) == 0);
        CHECK(xc::gfn::gfnBitstreamFormatForSdp(h265Sdp) == 1);
        CHECK(xc::gfn::gfnBitstreamFormatForSdp(hevcLowerSdp) == 1);
        CHECK(xc::gfn::gfnBitstreamFormatForSdp(audioOnlySdp) == 0);
        CHECK(xc::gfn::gfnBitstreamFormatForSdp("") == 0);
    }

    auto makeRtp = [](uint16_t seq, uint32_t ts, bool marker, const std::vector<uint8_t>& payload) {
        std::vector<uint8_t> b = {0x80, static_cast<uint8_t>((marker ? 0x80 : 0) | 102),
                                  static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq),
                                  static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                                  static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts), 0, 0, 0, 42};
        b.insert(b.end(), payload.begin(), payload.end());
        return rtc::make_message(reinterpret_cast<const std::byte*>(b.data()),
                                 reinterpret_cast<const std::byte*>(b.data()) + b.size());
    };
    auto hevcHdr = [](uint8_t nalType) -> std::vector<uint8_t> {
        return {static_cast<uint8_t>((nalType & 0x3F) << 1), 0x01};
    };
    auto countStartCodes = [](const rtc::message_ptr& m) {
        size_t cnt = 0;
        const auto* d = reinterpret_cast<const uint8_t*>(m->data());
        for (size_t i = 0; i + 4 <= m->size(); ++i) {
            if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 0 && d[i + 3] == 1) ++cnt;
        }
        return cnt;
    };

    // 2. Single NAL VPS(32), SPS(33), PPS(34), IDR_W_RADL(19)
    {
        VideoReceiveStats stats;
        int kf = 0;
        H264Receiver rx([&] { ++kf; }, stats, 60, VideoCodec::Hevc);
        CHECK(rx.codec() == VideoCodec::Hevc);
        auto vps = hevcHdr(32); vps.push_back(0xAA);
        auto sps = hevcHdr(33); sps.push_back(0xBB);
        auto pps = hevcHdr(34); pps.push_back(0xCC);
        auto idr = hevcHdr(19); idr.push_back(0x80); idr.push_back(0xDD);
        rtc::message_vector mv{makeRtp(0, 1000, false, vps), makeRtp(1, 1000, false, sps),
                              makeRtp(2, 1000, false, pps), makeRtp(3, 1000, true, idr)};
        rx.incoming(mv, [](rtc::message_ptr) { return true; });
        CHECK(mv.size() == 1);
        CHECK(stats.framesOut == 1);
        if (!mv.empty()) CHECK(countStartCodes(mv[0]) == 4);
    }

    // 3. AP (type 48, RFC 7798 §4.4.2) packing VPS + SPS + PPS
    {
        VideoReceiveStats stats;
        H264Receiver rx([] {}, stats, 60, VideoCodec::Hevc);
        std::vector<uint8_t> ap = hevcHdr(48);
        auto appendNal = [&](uint8_t nalType, uint8_t b) {
            auto n = hevcHdr(nalType);
            n.push_back(b);
            ap.push_back(0);
            ap.push_back(static_cast<uint8_t>(n.size()));
            ap.insert(ap.end(), n.begin(), n.end());
        };
        appendNal(32, 0x11);
        appendNal(33, 0x22);
        appendNal(34, 0x33);
        rtc::message_vector mv{makeRtp(10, 2000, true, ap)};
        rx.incoming(mv, [](rtc::message_ptr) { return true; });
        CHECK(mv.size() == 1);
        if (!mv.empty()) CHECK(countStartCodes(mv[0]) == 3);
    }

    // 4. FU (type 49, RFC 7798 §4.4.3) 3-packet fragmented IDR_W_RADL (19)
    {
        VideoReceiveStats stats;
        H264Receiver rx([] {}, stats, 60, VideoCodec::Hevc);
        // Prime parameter-set state with a preceding VPS frame (seq 19) so FU IDR starts cleanly.
        auto vps = hevcHdr(32); vps.push_back(0x01);
        rtc::message_vector prime{makeRtp(19, 2500, true, vps)};
        rx.incoming(prime, [](rtc::message_ptr) { return true; });
        CHECK(prime.size() == 1);

        std::vector<uint8_t> fu1 = hevcHdr(49);
        fu1[0] = static_cast<uint8_t>((49 << 1) | 0x01);  // preserve layerId MSB bit
        fu1[1] = 0x05;                                    // layerId/tid
        fu1.push_back(static_cast<uint8_t>(0x80 | 19));   // S=1, fuType=19
        fu1.push_back(0xDE);
        fu1.push_back(0xAD);

        std::vector<uint8_t> fu2 = {fu1[0], fu1[1], 19, 0xBE, 0xEF};
        std::vector<uint8_t> fu3 = {fu1[0], fu1[1], static_cast<uint8_t>(0x40 | 19), 0xCA, 0xFE};

        rtc::message_vector mv{makeRtp(20, 3000, false, fu1), makeRtp(21, 3000, false, fu2),
                              makeRtp(22, 3000, true, fu3)};
        rx.incoming(mv, [](rtc::message_ptr) { return true; });
        CHECK(mv.size() == 1);
        const std::vector<uint8_t> expected = {0x00, 0x00, 0x00, 0x01,
                                               static_cast<uint8_t>((fu1[0] & 0x81) | (19 << 1)), 0x05,
                                               0xDE, 0xAD, 0xBE, 0xEF, 0xCA, 0xFE};
        if (mv.size() == 1) {
            const auto* out = reinterpret_cast<const uint8_t*>(mv[0]->data());
            CHECK(mv[0]->size() == expected.size());
            if (mv[0]->size() == expected.size()) {
                CHECK(std::memcmp(out, expected.data(), expected.size()) == 0);
            }
        }
    }

    // 5. Loss + resync on HEVC keyframe after missing predecessor
    {
        VideoReceiveStats stats;
        int kf = 0;
        H264Receiver rx([&] { ++kf; }, stats, 60, VideoCodec::Hevc);
        auto vps = hevcHdr(32); vps.push_back(0x01);
        auto idr = hevcHdr(19); idr.push_back(0x80); idr.push_back(0x02);
        auto pSlice = hevcHdr(1); pSlice.push_back(0x80); pSlice.push_back(0x03);
        rtc::message_vector mv{makeRtp(0, 0, false, vps), makeRtp(1, 0, true, idr), makeRtp(2, 1500, false, pSlice)};
        rx.incoming(mv, [](rtc::message_ptr) { return true; });
        CHECK(mv.size() == 1);
        // Drop seq 3; next packets are a complete IDR (first_slice_segment_in_pic_flag=1) + trailing P slice
        rtc::message_vector mv2{makeRtp(4, 3000, true, idr), makeRtp(5, 4500, true, pSlice)};
        rx.incoming(mv2, [](rtc::message_ptr) { return true; });
        CHECK(mv2.empty());
        xc::platform::sleepMs(100);
        rtc::message_vector mv3;
        rx.incoming(mv3, [](rtc::message_ptr) { return true; });
        CHECK(mv3.size() == 2);
        CHECK(kf >= 1);
    }
}

static void testResolutionTwoStageUpshiftAndRembRecovery() {
    using xc::app::StreamPlayer;
    using xc::stream::RtcpReporter;

    // 1. Two-stage upshift policy: leaving <= 720p on cloud xCloud stages plain "1080" first,
    //    deferring "1080HQ" / "1440" until 1080p frames actually arrive.
    std::string pending;
    CHECK(StreamPlayer::stageResolutionUpshift(720, "1080HQ", false, pending) == "1080");
    CHECK(pending == "1080HQ");

    CHECK(StreamPlayer::stageResolutionUpshift(720, "1440", false, pending) == "1080");
    CHECK(pending == "1440");

    // Plain 1080 or 720 clears any deferred upgrade.
    CHECK(StreamPlayer::stageResolutionUpshift(720, "1080", false, pending) == "1080");
    CHECK(pending.empty());
    CHECK(StreamPlayer::stageResolutionUpshift(720, "720", false, pending) == "720");
    CHECK(pending.empty());

    // Already at 1080p (or Home console): request target tier directly with no deferral.
    CHECK(StreamPlayer::stageResolutionUpshift(1080, "1080HQ", false, pending) == "1080HQ");
    CHECK(pending.empty());
    CHECK(StreamPlayer::stageResolutionUpshift(720, "1440", true, pending) == "1440");
    CHECK(pending.empty());

    // 1b. Silent WebRTC HQ reconnect policy: only on cloud xCloud with reconnect support
    //     when leaving a plain-tier-pinned session for 1080HQ / 1440.
    CHECK(StreamPlayer::needsSilentHqReconnect("1080HQ", true, false, true));
    CHECK(StreamPlayer::needsSilentHqReconnect("1440", true, false, true));
    CHECK(!StreamPlayer::needsSilentHqReconnect("1080HQ", false, false, true));
    CHECK(!StreamPlayer::needsSilentHqReconnect("1080", true, false, true));
    CHECK(!StreamPlayer::needsSilentHqReconnect("720", true, false, true));
    CHECK(!StreamPlayer::needsSilentHqReconnect("1080HQ", true, true, true));
    CHECK(!StreamPlayer::needsSilentHqReconnect("1080HQ", true, false, false));

    // 2. RtcpReporter::setMaxBitrate restores estimate immediately when raised after a cap clamp.
    RtcpReporter rep(90000, 20000000u);
    CHECK(rep.estimate() == 20000000u);
    rep.setMaxBitrate(12000000u);
    CHECK(rep.estimate() == 12000000u);
    rep.setMaxBitrate(20000000u);
    CHECK(rep.estimate() == 20000000u);

    // 3. Startup warmup grace period: simulated initial burst loss inside first 2 s
    //    must NOT crash REMB estimate down to 3 Mbps, while loss after >= 2 s backs off.
    {
        RtcpReporter warmupRep(90000, 30000000u);
        rtc::message_callback sink = [](rtc::message_ptr) {};
        auto makeRtp = [](uint16_t seq, uint32_t ts) {
            std::vector<uint8_t> pkt(1200, 0);
            pkt[0] = 0x80;
            pkt[1] = 102;
            pkt[2] = static_cast<uint8_t>(seq >> 8);
            pkt[3] = static_cast<uint8_t>(seq & 0xFF);
            pkt[4] = static_cast<uint8_t>(ts >> 24);
            pkt[5] = static_cast<uint8_t>((ts >> 16) & 0xFF);
            pkt[6] = static_cast<uint8_t>((ts >> 8) & 0xFF);
            pkt[7] = static_cast<uint8_t>(ts & 0xFF);
            pkt[8] = 0x11; pkt[9] = 0x22; pkt[10] = 0x33; pkt[11] = 0x44;
            auto* p = reinterpret_cast<const std::byte*>(pkt.data());
            return rtc::make_message(p, p + pkt.size(), rtc::Message::Binary);
        };
        rtc::message_vector v1;
        v1.push_back(makeRtp(1, 0));
        warmupRep.incoming(v1, sink);
        platform::sleepMs(1050);
        // Simulate 50% loss during warmup (< 2 s)
        rtc::message_vector v2;
        v2.push_back(makeRtp(100, 90000));
        warmupRep.incoming(v2, sink);
        CHECK(warmupRep.estimate() == 30000000u);
        platform::sleepMs(1050);
        // Now past 2 s warmup: heavy loss must trigger congestion backoff.
        rtc::message_vector v3;
        v3.push_back(makeRtp(200, 180000));
        warmupRep.incoming(v3, sink);
        CHECK(warmupRep.estimate() < 30000000u);
    }
}

namespace {

class MockXboxLoopbackSignaling final : public stream::IStreamSignaling {
public:
    ~MockXboxLoopbackSignaling() override { closePeers(); }

    provider::ProviderKind provider() const override { return provider::ProviderKind::XboxCloud; }
    const std::string& activeSessionId() const override { return sid_; }
    stream::StreamTransportConfig transportConfig() const override {
        stream::StreamTransportConfig tc;
        tc.resolutionAlias = initialAlias;
        tc.defaultMaxBitrate = initialBitrate;
        tc.remoteOffersFirst = false;
        tc.clientOpensInput = false;
        tc.requiresXboxHandshake = true;
        tc.supportsReconnect = true;
        return tc;
    }

    bool sendSdpOffer(const std::string& sdp, std::string& err) override {
        std::function<void()> hook;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            hook = std::move(onNextSdpOffer);
            onNextSdpOffer = nullptr;
        }
        if (hook) hook();

        auto pc = std::make_shared<rtc::PeerConnection>([] {
            rtc::Configuration cfg;
            cfg.disableAutoNegotiation = true;
            return cfg;
        }());
        std::vector<xcloud::IceCandidate> localCands;
        bool gathered = false;
        std::mutex gatherMtx;
        std::condition_variable gatherCv;

        pc->onLocalCandidate([&](rtc::Candidate c) {
            std::lock_guard<std::mutex> lk(gatherMtx);
            localCands.push_back({std::string(c), c.mid(), 0});
        });
        pc->onGatheringStateChange([&](rtc::PeerConnection::GatheringState s) {
            if (s == rtc::PeerConnection::GatheringState::Complete) {
                {
                    std::lock_guard<std::mutex> lk(gatherMtx);
                    gathered = true;
                }
                gatherCv.notify_all();
            }
        });

        std::shared_ptr<rtc::Track> srvVideo;
        pc->onTrack([&](std::shared_ptr<rtc::Track> track) {
            if (!track) return;
            auto desc = track->description();
            if (desc.type() == "video" || desc.mid() == "1") {
                desc.addSSRC(7777, "video");
                track->setDescription(std::move(desc));
                std::lock_guard<std::mutex> lk(mtx_);
                srvVideo = track;
            }
        });

        pc->onDataChannel([this](std::shared_ptr<rtc::DataChannel> ch) {
            if (!ch) return;
            {
                std::lock_guard<std::mutex> lk(mtx_);
                serverChannels_.push_back(ch);
            }
            const std::string label = ch->label();
            auto msgText = [](const rtc::message_variant& m) -> std::string {
                if (const auto* s = std::get_if<std::string>(&m)) return *s;
                if (const auto* b = std::get_if<rtc::binary>(&m)) {
                    return std::string(reinterpret_cast<const char*>(b->data()), b->size());
                }
                return {};
            };
            if (label == "message") {
                ch->onMessage([weak = std::weak_ptr<rtc::DataChannel>(ch), msgText](rtc::message_variant m) {
                    const std::string text = msgText(m);
                    if (text.empty()) return;
                    auto j = json::parse(text);
                    if (!j) return;
                    if ((*j)["type"].str() == "Handshake") {
                        if (auto c = weak.lock()) {
                            const std::string ack = R"({"type":"HandshakeAck","version":"messageV1"})";
                            c->send(reinterpret_cast<const rtc::byte*>(ack.data()), ack.size());
                        }
                    }
                });
            } else if (label == "control") {
                ch->onMessage([this, msgText](rtc::message_variant m) {
                    const std::string text = msgText(m);
                    if (text.empty()) return;
                    auto j = json::parse(text);
                    if (!j) return;
                    if ((*j)["message"].str() == "userRequestedResolutionUpdate") {
                        std::lock_guard<std::mutex> lk(mtx_);
                        requestedResolutions.push_back((*j)["resolutionAlias"].str());
                    }
                });
            }
        });

        try {
            pc->setRemoteDescription(rtc::Description(sdp, rtc::Description::Type::Offer));
            pc->setLocalDescription(rtc::Description::Type::Answer);
        } catch (const std::exception& e) {
            err = e.what();
            return false;
        }
        {
            std::unique_lock<std::mutex> lk(gatherMtx);
            gatherCv.wait_for(lk, std::chrono::seconds(5), [&] { return gathered; });
        }
        pc->onLocalCandidate(nullptr);
        pc->onGatheringStateChange(nullptr);
        auto ans = pc->localDescription();
        if (!ans) {
            err = "no local answer";
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(mtx_);
            sdpOffers.push_back(sdp);
            serverPcs_.push_back(pc);
            activeVideo_ = srvVideo;
            pendingAnswer_ = std::string(*ans);
            pendingCands_ = std::move(localCands);
        }
        return true;
    }

    bool pollSdpAnswer(std::string& answer, std::string&) override {
        std::lock_guard<std::mutex> lk(mtx_);
        answer = std::move(pendingAnswer_);
        pendingAnswer_.clear();
        return true;
    }

    bool sendSdpAnswer(const std::string&, std::string&) override { return false; }

    bool sendIceCandidates(const std::vector<xcloud::IceCandidate>& cands, std::string&) override {
        std::shared_ptr<rtc::PeerConnection> pc;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (!serverPcs_.empty()) pc = serverPcs_.back();
        }
        if (pc) {
            for (const auto& c : cands) {
                if (!c.candidate.empty()) pc->addRemoteCandidate(rtc::Candidate(c.candidate, c.sdpMid));
            }
        }
        return true;
    }

    bool pollIceCandidates(std::vector<xcloud::IceCandidate>& out, std::string&) override {
        std::lock_guard<std::mutex> lk(mtx_);
        out.swap(pendingCands_);
        return true;
    }

    bool pollSessionAlive(bool& shouldWait, std::string&) override {
        shouldWait = false;
        return true;
    }
    bool keepalive(std::string&) override { return true; }
    void stopSession() override {}

    bool sendH264Frame(bool is1080p) {
        std::shared_ptr<rtc::Track> track;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            track = activeVideo_;
        }
        for (int i = 0; i < 100 && (!track || !track->isOpen()); ++i) {
            platform::sleepMs(10);
            std::lock_guard<std::mutex> lk(mtx_);
            track = activeVideo_;
        }
        if (!track || !track->isOpen()) return false;

        // 720p SPS/PPS/IDR from test_media.cpp; 1080p baseline QP=51 black IDR.
        static const uint8_t kSps720[] = {
            0x67, 0x42, 0xc0, 0x1f, 0xd9, 0x80, 0x50, 0x05, 0xbb, 0x01, 0x10, 0x00, 0x00,
            0x03, 0x00, 0x10, 0x00, 0x00, 0x03, 0x03, 0xc0, 0xf1, 0x83, 0x26, 0x80};
        static const uint8_t kPps720[] = {0x68, 0xc9, 0x60, 0xf2, 0xc8};
        static const uint8_t kIdr720[] = {
            0x65, 0x88, 0x84, 0x11, 0xfc, 0x9c, 0x4e, 0x4f, 0x77, 0x8e, 0xa0, 0xc2,
            0x00, 0x02, 0x02, 0xbe, 0x15, 0xa8, 0xb5, 0x9e, 0xf7, 0x1f, 0x7c, 0x98,
            0x0f, 0xb3, 0x9c, 0x48, 0x2f, 0x6c, 0x66, 0xfb};
        static const uint8_t kSps1080[] = {
            0x67, 0x42, 0xc0, 0x28, 0xda, 0x01, 0xe0, 0x08, 0x9f, 0x97, 0x01, 0x10, 0x00,
            0x00, 0x03, 0x00, 0x10, 0x00, 0x00, 0x03, 0x00, 0x20, 0xf1, 0x83, 0x2a};
        static const uint8_t kPps1080[] = {0x68, 0xce, 0x01, 0x94, 0xb2};

        const uint32_t ts = (rtpTs_ += 1500);
        auto sendNal = [&](const uint8_t* nal, size_t len, bool marker) {
            constexpr size_t kMaxChunk = 1000;
            if (len <= kMaxChunk) {
                std::vector<uint8_t> pkt = {
                    0x80, static_cast<uint8_t>((marker ? 0x80u : 0u) | 100u),
                    static_cast<uint8_t>(rtpSeq_ >> 8), static_cast<uint8_t>(rtpSeq_ & 0xFFu),
                    static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                    static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts & 0xFFu),
                    0x00, 0x00, 0x1e, 0x61};
                ++rtpSeq_;
                pkt.insert(pkt.end(), nal, nal + len);
                track->send(reinterpret_cast<const rtc::byte*>(pkt.data()), pkt.size());
                return;
            }
            const uint8_t nri = nal[0] & 0x60u;
            const uint8_t type = nal[0] & 0x1Fu;
            size_t off = 1;
            bool first = true;
            while (off < len) {
                const size_t chunk = std::min(kMaxChunk, len - off);
                const bool last = (off + chunk == len);
                std::vector<uint8_t> pkt = {
                    0x80, static_cast<uint8_t>((marker && last ? 0x80u : 0u) | 100u),
                    static_cast<uint8_t>(rtpSeq_ >> 8), static_cast<uint8_t>(rtpSeq_ & 0xFFu),
                    static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                    static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts & 0xFFu),
                    0x00, 0x00, 0x1e, 0x61,
                    static_cast<uint8_t>(nri | 28u),
                    static_cast<uint8_t>((first ? 0x80u : 0u) | (last ? 0x40u : 0u) | type)};
                ++rtpSeq_;
                pkt.insert(pkt.end(), nal + off, nal + off + chunk);
                track->send(reinterpret_cast<const rtc::byte*>(pkt.data()), pkt.size());
                off += chunk;
                first = false;
            }
        };

        if (is1080p) {
            std::vector<uint8_t> idr1080 = {0x65, 0x88, 0x84, 0x3f, 0x26, 0x28, 0x00, 0x15};
            idr1080.insert(idr1080.end(), 119, 0x93);
            for (int i = 0; i < 2010; ++i) {
                idr1080.push_back(0xae);
                idr1080.push_back(0xba);
                idr1080.push_back(0xeb);
            }
            idr1080.push_back(0xc0);
            sendNal(kSps1080, sizeof(kSps1080), false);
            sendNal(kPps1080, sizeof(kPps1080), false);
            sendNal(idr1080.data(), idr1080.size(), true);
        } else {
            sendNal(kSps720, sizeof(kSps720), false);
            sendNal(kPps720, sizeof(kPps720), false);
            sendNal(kIdr720, sizeof(kIdr720), true);
        }
        return true;
    }

    std::vector<std::string> snapshotResolutions() {
        std::lock_guard<std::mutex> lk(mtx_);
        return requestedResolutions;
    }

    std::vector<std::string> snapshotOffers() {
        std::lock_guard<std::mutex> lk(mtx_);
        return sdpOffers;
    }

    void closePeers() {
        std::vector<std::shared_ptr<rtc::DataChannel>> chs;
        std::vector<std::shared_ptr<rtc::PeerConnection>> pcs;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            chs.swap(serverChannels_);
            pcs.swap(serverPcs_);
            activeVideo_.reset();
        }
        for (auto& c : chs) c->resetCallbacks();
        for (auto& p : pcs) {
            p->resetCallbacks();
            p->close();
        }
    }

    std::string initialAlias = "720";
    uint32_t initialBitrate = 10000000u;
    std::function<void()> onNextSdpOffer;
    std::vector<std::string> requestedResolutions;
    std::vector<std::string> sdpOffers;

private:
    std::string sid_ = "mock-xbox-loopback";
    std::mutex mtx_;
    std::vector<std::shared_ptr<rtc::PeerConnection>> serverPcs_;
    std::vector<std::shared_ptr<rtc::DataChannel>> serverChannels_;
    std::shared_ptr<rtc::Track> activeVideo_;
    std::string pendingAnswer_;
    std::vector<xcloud::IceCandidate> pendingCands_;
    uint16_t rtpSeq_ = 1;
    uint32_t rtpTs_ = 0;
};

}  // namespace

static void testR1ResolutionUpshiftStateAndBitrate() {
    using xc::app::StreamPlayer;

    xc::app::testing::setStreamPlayerTestHooksEnabled(true);
    MockXboxLoopbackSignaling sig;
    StreamPlayer player(sig);
    CHECK(xc::app::testing::setResolutionTimeoutsForTest(player, 2000, 2500));
    player.setPreferHwDecode(false);
    std::string err;
    CHECK(player.start(err));
    CHECK(player.running());
    if (!player.running()) {
        player.stop();
        sig.closePeers();
        return;
    }
    CHECK(player.stats().rembKbps == 10000);

    // 1. Deliver initial 1280x720 frame and verify decoded videoSize().
    CHECK(sig.sendH264Frame(false));
    int w = 0, h = 0;
    for (int i = 0; i < 200; ++i) {
        player.videoSize(w, h);
        if (w == 1280 && h == 720) break;
        platform::sleepMs(10);
    }
    CHECK(w == 1280 && h == 720);

    // 2. Auto bitrate derivation from target alias (not stale 720p launch cap)
    //    + explicit SDP b=AS:8000 preservation across setMaxBitrate(12).
    player.requestResolution("1440");
    player.setMaxBitrate(0);
    CHECK(player.stats().rembKbps == 40000);

    player.requestResolution("1080");
    player.setMaxBitrate(0);
    CHECK(player.stats().rembKbps == 20000);

    player.requestResolution("720");
    player.setMaxBitrate(0);
    CHECK(player.stats().rembKbps == 10000);

    player.requestResolution("1080HQ");
    player.setMaxBitrate(0);
    CHECK(player.stats().rembKbps == 30000);

    // Explicit 1080p (8M) profile: setSdpVideoBitrateKbps(8000) + setMaxBitrate(12)
    // must keep 8000 kbps in SDP offers while raising REMB ceiling to 12000 kbps.
    player.setSdpVideoBitrateKbps(8000u);
    player.setMaxBitrate(12);
    CHECK(player.stats().rembKbps == 12000);
    player.requestReconnect();
    player.tick();
    CHECK(player.reconnects() == 1);
    {
        const auto offers = sig.snapshotOffers();
        CHECK(offers.size() == 2);
        if (offers.size() >= 2) {
            const auto bw = stream::inspectSdpVideoBandwidth(offers.back());
            CHECK(bw.asLines == 1 && bw.firstAsKbps == 8000);
        }
    }
    // Restore Auto bitrate for the upshift tests.
    player.setSdpVideoBitrateKbps(0);
    player.setMaxBitrate(0);
    CHECK(player.stats().rembKbps == 30000);

    // 3. Two-stage upshift from 720p -> 1080HQ:
    //    - sends plain "1080" first (never "1080HQ" directly at 720p),
    //    - repeated const resolutionSwitchStatus() calls do NOT mutate phase or drop pendingResolutionTier,
    //    - when 1920x1080 arrives, silent reconnect fires for "1080HQ",
    //    - reconnect() leaves status in HqReconnect (not prematurely Done) until post-reconnect 1080p frame arrives.
    const size_t resCountBefore = sig.snapshotResolutions().size();
    player.requestResolution("1080HQ");
    for (int i = 0; i < 40 && sig.snapshotResolutions().size() == resCountBefore; ++i) {
        platform::sleepMs(10);
    }
    {
        const auto res = sig.snapshotResolutions();
        CHECK(res.size() > resCountBefore);
        if (res.size() > resCountBefore) CHECK(res.back() == "1080");
    }

    for (int i = 0; i < 10; ++i) {
        const auto st = player.resolutionSwitchStatus();
        CHECK(st.active);
        CHECK(!st.completed);
        CHECK(st.waitingServer);
        CHECK(!st.reloading);
        CHECK(st.targetAlias == "1080HQ");
    }

    // Deliver 1920x1080 frame -> tick() pops deferred "1080HQ" and runs silent WebRTC reconnect.
    CHECK(sig.sendH264Frame(true));
    for (int i = 0; i < 200; ++i) {
        player.videoSize(w, h);
        if (w == 1920 && h == 1080) break;
        platform::sleepMs(10);
    }
    CHECK(w == 1920 && h == 1080);

    player.tick();
    CHECK(player.reconnects() == 2);
    for (int i = 0; i < 50; ++i) {
        const auto res = sig.snapshotResolutions();
        if (!res.empty() && res.back() == "1080HQ") break;
        platform::sleepMs(10);
    }
    {
        const auto res = sig.snapshotResolutions();
        CHECK(!res.empty() && res.back() == "1080HQ");
    }

    // Must still be active & incomplete in HqReconnect until a fresh post-reconnect frame arrives.
    {
        const auto st = player.resolutionSwitchStatus();
        CHECK(st.active);
        CHECK(!st.completed);
        CHECK(st.targetAlias == "1080HQ");
    }

    const uint64_t decodedBeforePostFrame = player.stats().decodedFrames;
    CHECK(sig.sendH264Frame(true));
    for (int i = 0; i < 200 && player.stats().decodedFrames == decodedBeforePostFrame; ++i) {
        platform::sleepMs(10);
    }
    CHECK(player.stats().decodedFrames > decodedBeforePostFrame);
    player.tick();
    {
        const auto st = player.resolutionSwitchStatus();
        CHECK(st.active && st.completed && st.progress == 1.0f && st.targetAlias == "1080HQ");
    }

    // 4. In-band 1080 upshift timeout fallback (2000 ms via test hook; 20000 ms in production):
    //    Downshift back to 720p, request 1080HQ, keep sending only 720p frames so in-band "1080" stalls.
    //    After >= 2000 ms, Impl::tick() must trigger a silent reconnect keeping "1080" (not "1080HQ" at 720p),
    //    and only promote to "1080HQ" once 1920x1080 arrives on the fresh PeerConnection.
    player.requestResolution("720");
    CHECK(sig.sendH264Frame(false));
    for (int i = 0; i < 200; ++i) {
        player.videoSize(w, h);
        if (w == 1280 && h == 720) break;
        platform::sleepMs(10);
    }
    CHECK(w == 1280 && h == 720);
    player.tick();

    const size_t resBeforeFallback = sig.snapshotResolutions().size();
    player.requestResolution("1080HQ");
    const uint32_t recBeforeFallback = player.reconnects();
    for (int i = 0; i < 5; ++i) {
        platform::sleepMs(600);
        CHECK(sig.sendH264Frame(false));
        player.tick();
        if (player.reconnects() > recBeforeFallback) break;
    }
    CHECK(player.reconnects() == recBeforeFallback + 1);
    for (int i = 0; i < 50 && sig.snapshotResolutions().size() == resBeforeFallback + 1; ++i) {
        platform::sleepMs(10);
    }
    {
        const auto res = sig.snapshotResolutions();
        // Both initial stage and fallback reconnect must request "1080" while still at 720p.
        CHECK(res.size() >= resBeforeFallback + 2);
        if (res.size() >= 2) {
            CHECK(res[res.size() - 2] == "1080");
            CHECK(res[res.size() - 1] == "1080");
        }
    }
    // Pending target "1080HQ" must still be preserved across the fallback reconnect.
    {
        const auto st = player.resolutionSwitchStatus();
        CHECK(st.active && !st.completed && st.targetAlias == "1080HQ");
    }

    // 4b. Simulate post-reconnect timeout abort (2500 ms via test hook; 22000 ms in production):
    //     even after the progress bar aborts in 720p, desiredResolutionAlias remains "1080HQ",
    //     so a LATE 1920x1080 frame STILL triggers silent HQ reconnect!
    for (int i = 0; i < 6; ++i) {
        platform::sleepMs(600);
        CHECK(sig.sendH264Frame(false));
        player.tick();
        if (!player.resolutionSwitchStatus().active) break;
    }
    CHECK(!player.resolutionSwitchStatus().active);

    // Late 1080p arrives after abort -> safety net promotes desired "1080HQ" silently!
    CHECK(sig.sendH264Frame(true));
    for (int i = 0; i < 200; ++i) {
        player.videoSize(w, h);
        if (w == 1920 && h == 1080) break;
        platform::sleepMs(10);
    }
    CHECK(w == 1920 && h == 1080);
    player.tick();
    CHECK(player.reconnects() == recBeforeFallback + 2);
    for (int i = 0; i < 50; ++i) {
        const auto res = sig.snapshotResolutions();
        if (!res.empty() && res.back() == "1080HQ") break;
        platform::sleepMs(10);
    }
    {
        const auto res = sig.snapshotResolutions();
        CHECK(!res.empty() && res.back() == "1080HQ");
    }

    const uint64_t decodedFinal = player.stats().decodedFrames;
    CHECK(sig.sendH264Frame(true));
    for (int i = 0; i < 200 && player.stats().decodedFrames == decodedFinal; ++i) {
        platform::sleepMs(10);
    }
    player.tick();
    CHECK(player.resolutionSwitchStatus().completed);

    // 4c. Manual reload after being pinned in plain "1080" while desired is "1080HQ"
    //     restores "1080HQ" immediately.
    player.requestReconnect();
    player.tick();
    CHECK(player.reconnects() == recBeforeFallback + 3);
    for (int i = 0; i < 50; ++i) {
        const auto res = sig.snapshotResolutions();
        if (!res.empty() && res.back() == "1080HQ") break;
        platform::sleepMs(10);
    }
    {
        const auto res = sig.snapshotResolutions();
        CHECK(!res.empty() && res.back() == "1080HQ");
    }

    // 5. Bug R1-1 regression: mid-reconnect resolution/bitrate override preserves plainTierPinned
    //    and forwards the new tier ("720") and bitrate (12 Mbps) onto the new session instead of
    //    letting stale pre-reconnect opts ("1080HQ", 30 Mbps) clobber plainTierPinned to false.
    {
        const size_t resBefore1080 = sig.snapshotResolutions().size();
        player.requestResolution("1080");
        player.setMaxBitrate(0);
        CHECK(player.stats().rembKbps == 20000);
        for (int i = 0; i < 50 && sig.snapshotResolutions().size() == resBefore1080; ++i) {
            platform::sleepMs(10);
        }

        player.requestResolution("1080HQ");
        player.setMaxBitrate(0);
        CHECK(player.stats().rembKbps == 30000);
        {
            const auto stHq = player.resolutionSwitchStatus();
            CHECK(stHq.active && stHq.reloading && stHq.targetAlias == "1080HQ");
        }

        const uint32_t recBeforeMid = player.reconnects();
        const size_t resBeforeMid = sig.snapshotResolutions().size();
        sig.onNextSdpOffer = [&]() {
            player.requestResolution("720");
            player.setMaxBitrate(12);
        };
        player.tick();
        CHECK(player.reconnects() == recBeforeMid + 1);
        CHECK(player.stats().rembKbps == 12000);
        for (int i = 0; i < 100; ++i) {
            const auto res = sig.snapshotResolutions();
            if (res.size() >= resBeforeMid + 2 && res.back() == "720") break;
            platform::sleepMs(10);
        }
        {
            const auto res = sig.snapshotResolutions();
            CHECK(res.size() >= resBeforeMid + 2);
            if (!res.empty()) CHECK(res.back() == "720");
        }
        {
            const auto stMid = player.resolutionSwitchStatus();
            CHECK(stMid.targetAlias == "720");
        }
        // pictureSize is still 1920x1080: requesting "1080HQ" must still trigger silent HqReconnect
        // (proving plainTierPinned remained true for "720" instead of being overwritten by stale "1080HQ").
        player.requestResolution("1080HQ");
        {
            const auto stReHq = player.resolutionSwitchStatus();
            CHECK(stReHq.active && stReHq.reloading && stReHq.targetAlias == "1080HQ");
        }
        player.tick();
        CHECK(player.reconnects() == recBeforeMid + 2);
    }

    // 6. Bug R1-2 underlying StreamPlayer contract: explicit bitrate (20 Mbps) survives
    //    subsequent resolution switches & reconnects instead of snapping back to Auto defaults.
    //    (StreamScreen::applyPendingResolution_() reads g_settings.maxBitrateMbps at apply-time
    //    after the 600 ms debounce; StreamScreen itself depends on app_state globals and is not
    //    linked into xcloud-tests.)
    {
        player.setSdpVideoBitrateKbps(0);
        player.setMaxBitrate(20);
        CHECK(player.stats().rembKbps == 20000);

        player.requestResolution("720");
        CHECK(player.stats().rembKbps == 20000);

        player.requestResolution("1080");
        CHECK(player.stats().rembKbps == 20000);

        player.requestResolution("1080HQ");
        CHECK(player.stats().rembKbps == 20000);
        player.tick();
        CHECK(player.stats().rembKbps == 20000);

        player.requestResolution("1440");
        CHECK(player.stats().rembKbps == 20000);

        // Restoring Auto (0) derives full alias bitrate again.
        player.setMaxBitrate(0);
        CHECK(player.stats().rembKbps == 40000);
    }

    // 7. Double-reconnect regression on 1080HQ promotion:
    //    Reproduces the endurance test where a second requestResolution("1080HQ")
    //    arrives before tick() or while reconnect() is mid-SDP offer (after
    //    reconnecting was cleared to false). Must coalesce onto the single
    //    in-flight HQ reconnect and NEVER trigger a back-to-back second reconnect.
    {
        // Pin back to plain "1080" at 1920x1080.
        const size_t resBeforePlain = sig.snapshotResolutions().size();
        player.requestResolution("1080");
        for (int i = 0; i < 50 && sig.snapshotResolutions().size() == resBeforePlain; ++i) {
            platform::sleepMs(10);
        }

        // Duplicate pre-tick requestResolution("1080HQ") + mid-SDP-offer duplicate.
        const uint32_t recBeforeDup = player.reconnects();
        player.requestResolution("1080HQ");
        CHECK(player.isReconnecting());
        player.requestResolution("1080HQ");  // must stay coalesced
        CHECK(player.isReconnecting());

        sig.onNextSdpOffer = [&]() {
            CHECK(player.resolutionSwitchStatus().reloading);
            player.requestResolution("1080HQ");  // exact 21:13:45 mid-reconnect duplicate
            CHECK(player.resolutionSwitchStatus().reloading);
        };
        player.tick();
        CHECK(player.reconnects() == recBeforeDup + 1);
        CHECK(!player.isReconnecting());

        // Subsequent tick 1 second later must NOT start a second WebRTC reconnect!
        player.tick();
        CHECK(player.reconnects() == recBeforeDup + 1);
        CHECK(!player.isReconnecting());
    }

    // 8. Sibling HQ alias (1080HQ -> 1440) and mid-reconnect flip-flop (1080HQ -> 720 -> 1080HQ):
    //    Must complete in a single WebRTC reconnect and forward "1440" in-band onto the new HQ peer.
    {
        const size_t resBeforePlain = sig.snapshotResolutions().size();
        player.requestResolution("1080");
        for (int i = 0; i < 50 && sig.snapshotResolutions().size() == resBeforePlain; ++i) {
            platform::sleepMs(10);
        }

        const uint32_t recBeforeSib = player.reconnects();
        const size_t resBeforeSib = sig.snapshotResolutions().size();
        player.requestResolution("1080HQ");
        sig.onNextSdpOffer = [&]() {
            player.requestResolution("1440");
        };
        player.tick();
        CHECK(player.reconnects() == recBeforeSib + 1);
        CHECK(!player.isReconnecting());
        for (int i = 0; i < 100; ++i) {
            const auto res = sig.snapshotResolutions();
            if (res.size() >= resBeforeSib + 2 && res.back() == "1440") break;
            platform::sleepMs(10);
        }
        {
            const auto res = sig.snapshotResolutions();
            CHECK(res.size() >= resBeforeSib + 2);
            if (!res.empty()) CHECK(res.back() == "1440");
        }
        player.tick();
        CHECK(player.reconnects() == recBeforeSib + 1);

        // Mid-reconnect flip-flop: 1080HQ -> 720 -> 1080HQ while 1080HQ reconnect is in flight.
        const size_t resBeforeFlip = sig.snapshotResolutions().size();
        player.requestResolution("1080");
        for (int i = 0; i < 50 && sig.snapshotResolutions().size() == resBeforeFlip; ++i) {
            platform::sleepMs(10);
        }
        const uint32_t recBeforeFlip = player.reconnects();
        player.requestResolution("1080HQ");
        sig.onNextSdpOffer = [&]() {
            player.requestResolution("720");
            player.requestResolution("1080HQ");
            const auto midSt = player.resolutionSwitchStatus();
            CHECK(midSt.active && midSt.reloading && midSt.targetAlias == "1080HQ");
            CHECK(midSt.progress < 0.8f);
        };
        player.tick();
        CHECK(player.reconnects() == recBeforeFlip + 1);
        CHECK(!player.isReconnecting());
        CHECK(player.resolutionSwitchStatus().targetAlias == "1080HQ");
        player.tick();
        CHECK(player.reconnects() == recBeforeFlip + 1);
    }

    // 9. Coalescing HQ change onto an active non-resolution reconnect (resPhase was None):
    //    Must initialize HqReconnect phase start/reconnect baseline cleanly (no stale timeout)
    //    and forward "1440" in-band in a single reconnect.
    {
        // Let any previous Done/HqReconnect phase settle by sending an HQ frame & completing,
        // or trigger a fresh connection-loss reconnect while already on 1080HQ.
        const uint32_t recBeforeLoss = player.reconnects();
        const size_t resBeforeLoss = sig.snapshotResolutions().size();
        player.requestReconnect();
        CHECK(player.isReconnecting());
        bool sawMidReloading = false;
        float midProgress = 1.0f;
        sig.onNextSdpOffer = [&]() {
            player.requestResolution("1440");
            const auto midSt = player.resolutionSwitchStatus();
            sawMidReloading = midSt.active && midSt.reloading && midSt.targetAlias == "1440";
            midProgress = midSt.progress;
        };
        player.tick();
        CHECK(sawMidReloading);
        CHECK(midProgress < 0.8f);
        CHECK(player.reconnects() == recBeforeLoss + 1);
        CHECK(!player.isReconnecting());
        for (int i = 0; i < 100; ++i) {
            const auto res = sig.snapshotResolutions();
            if (res.size() >= resBeforeLoss + 2 && res.back() == "1440") break;
            platform::sleepMs(10);
        }
        {
            const auto res = sig.snapshotResolutions();
            CHECK(res.size() >= resBeforeLoss + 2);
            if (!res.empty()) CHECK(res.back() == "1440");
        }
        player.tick();
        CHECK(player.reconnects() == recBeforeLoss + 1);
    }

    player.stop();
    sig.closePeers();
}

static void testR2Issue937GfnRepairAndReceiverHardening() {
    using namespace xc::stream;
    using xc::media::VideoCodec;

    auto makeRtp = [](uint8_t pt, uint16_t seq, uint32_t ts, uint32_t ssrc, bool marker,
                      const std::vector<uint8_t>& payload) {
        std::vector<uint8_t> b = {
            0x80,
            static_cast<uint8_t>((marker ? 0x80u : 0u) | (pt & 0x7Fu)),
            static_cast<uint8_t>(seq >> 8),
            static_cast<uint8_t>(seq & 0xFFu),
            static_cast<uint8_t>(ts >> 24),
            static_cast<uint8_t>(ts >> 16),
            static_cast<uint8_t>(ts >> 8),
            static_cast<uint8_t>(ts & 0xFFu),
            static_cast<uint8_t>(ssrc >> 24),
            static_cast<uint8_t>(ssrc >> 16),
            static_cast<uint8_t>(ssrc >> 8),
            static_cast<uint8_t>(ssrc & 0xFFu),
        };
        b.insert(b.end(), payload.begin(), payload.end());
        return rtc::make_message(reinterpret_cast<const std::byte*>(b.data()),
                                 reinterpret_cast<const std::byte*>(b.data()) + b.size());
    };

    // 1. parseAnswerRtxAndFlexFec(): codec scoping (H264 vs HEVC), ignoring RED/ULPFEC/unselected RTX,
    //    multi-PT collection, and GFN server-offer mode without a=ssrc-group:FID.
    {
        const std::string multiCodecWithFids =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96 97 98 99 100 101 102 103 104 105 106 107 49\r\n"
            "a=rtpmap:96 H264/90000\r\n"
            "a=rtpmap:97 H264/90000\r\n"
            "a=rtpmap:98 rtx/90000\r\n"
            "a=fmtp:98 apt=96\r\n"
            "a=rtpmap:99 rtx/90000\r\n"
            "a=fmtp:99 apt=97\r\n"
            "a=rtpmap:100 H265/90000\r\n"
            "a=rtpmap:101 rtx/90000\r\n"
            "a=fmtp:101 apt=100\r\n"
            "a=rtpmap:102 HEVC/90000\r\n"
            "a=rtpmap:103 rtx/90000\r\n"
            "a=fmtp:103 apt=102\r\n"
            "a=rtpmap:104 AV1/90000\r\n"
            "a=rtpmap:105 rtx/90000\r\n"
            "a=fmtp:105 apt=104\r\n"
            "a=rtpmap:106 red/90000\r\n"
            "a=rtpmap:107 ulpfec/90000\r\n"
            "a=rtpmap:49 flexfec-03/90000\r\n"
            "a=ssrc:1111 cname:h264-primary\r\n"
            "a=ssrc:2222 cname:h264-rtx\r\n"
            "a=ssrc:3333 cname:hevc-primary\r\n"
            "a=ssrc:4444 cname:hevc-rtx\r\n"
            "a=ssrc:5555 cname:av1-primary\r\n"
            "a=ssrc:6666 cname:av1-rtx\r\n"
            "a=ssrc-group:FID 5555 6666\r\n"
            "a=ssrc-group:FID 3333 4444\r\n"
            "a=ssrc-group:FID 1111 2222\r\n";

        const auto h264Neg = parseAnswerRtxAndFlexFec(multiCodecWithFids, VideoCodec::H264, true);
        CHECK(h264Neg.rtxAccepted);
        CHECK(h264Neg.mediaPt == 96);
        CHECK((h264Neg.mediaPts == std::vector<uint8_t>{96, 97}));
        CHECK((h264Neg.rtxPtToApt == std::vector<std::pair<uint8_t, uint8_t>>{{98, 96}, {99, 97}}));
        CHECK(h264Neg.mediaSsrc == 1111 && h264Neg.rtxSsrc == 2222);

        const auto hevcNeg = parseAnswerRtxAndFlexFec(multiCodecWithFids, VideoCodec::Hevc, true);
        CHECK(hevcNeg.rtxAccepted);
        CHECK(hevcNeg.mediaPt == 100);
        CHECK((hevcNeg.mediaPts == std::vector<uint8_t>{100, 102}));
        CHECK((hevcNeg.rtxPtToApt == std::vector<std::pair<uint8_t, uint8_t>>{{101, 100}, {103, 102}}));
        CHECK(hevcNeg.mediaSsrc == 3333 && hevcNeg.rtxSsrc == 4444);

        // GFN server-offer without a=ssrc-group:FID
        const std::string gfnNoFidOffer =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96 97 98 100 101 104 105 106 107\r\n"
            "a=rtpmap:96 H264/90000\r\n"
            "a=rtpmap:97 H264/90000\r\n"
            "a=rtpmap:98 rtx/90000\r\n"
            "a=fmtp:98 apt=96\r\n"
            "a=rtpmap:100 H265/90000\r\n"
            "a=rtpmap:101 rtx/90000\r\n"
            "a=fmtp:101 apt=100\r\n"
            "a=rtpmap:104 AV1/90000\r\n"
            "a=rtpmap:105 rtx/90000\r\n"
            "a=fmtp:105 apt=104\r\n"
            "a=rtpmap:106 red/90000\r\n"
            "a=rtpmap:107 ulpfec/90000\r\n";

        CHECK(!parseAnswerRtxAndFlexFec(gfnNoFidOffer, VideoCodec::H264, true).rtxAccepted);
        const auto gfnH264 = parseAnswerRtxAndFlexFec(gfnNoFidOffer, VideoCodec::H264, false);
        CHECK(gfnH264.rtxAccepted && gfnH264.mediaSsrc == 0 && gfnH264.rtxSsrc == 0);
        CHECK((gfnH264.mediaPts == std::vector<uint8_t>{96, 97}));
        CHECK((gfnH264.rtxPtToApt == std::vector<std::pair<uint8_t, uint8_t>>{{98, 96}}));

        const auto gfnHevc = parseAnswerRtxAndFlexFec(gfnNoFidOffer, VideoCodec::Hevc, false);
        CHECK(gfnHevc.rtxAccepted && gfnHevc.mediaSsrc == 0 && gfnHevc.rtxSsrc == 0);
        CHECK((gfnHevc.mediaPts == std::vector<uint8_t>{100}));
        CHECK((gfnHevc.rtxPtToApt == std::vector<std::pair<uint8_t, uint8_t>>{{101, 100}}));
    }

    // 2. RtcpReporter::setPrimaryFilter(ssrc, mediaPts) accepts all negotiated primary PTs
    //    while rejecting RTX / FEC / unknown PTs and foreign SSRCs.
    {
        RtcpReporter rep(90000, 20000000u);
        rep.setPrimaryFilter(1111u, std::vector<uint8_t>{102, 104, 106});
        rtc::message_vector mv{
            makeRtp(102, 10, 1000, 1111u, true, {0x65, 0x01}),
            makeRtp(104, 11, 2500, 1111u, true, {0x41, 0x02}),
            makeRtp(106, 12, 4000, 1111u, true, {0x41, 0x03}),
            makeRtp(103, 26000, 4000, 1111u, true, {0x00, 0x0A, 0x41}),  // RTX PT on same SSRC
            makeRtp(49, 27000, 4000, 1111u, true, {0x00, 0x00}),          // FlexFEC PT
            makeRtp(99, 28000, 4000, 1111u, true, {0x41, 0x04}),          // unknown PT
            makeRtp(102, 29000, 4000, 9999u, true, {0x41, 0x05}),         // wrong SSRC
        };
        std::vector<std::vector<uint8_t>> rtcpSent;
        auto sendCb = [&](rtc::message_ptr m) {
            const auto* p = reinterpret_cast<const uint8_t*>(m->data());
            rtcpSent.emplace_back(p, p + m->size());
            return true;
        };
        rep.incoming(mv, sendCb);
        platform::sleepMs(520);
        rtc::message_vector mv2{makeRtp(106, 13, 5500, 1111u, true, {0x41, 0x06})};
        rep.incoming(mv2, sendCb);
        CHECK(!rtcpSent.empty());
        if (!rtcpSent.empty() && rtcpSent.back().size() >= 20) {
            const auto& rr = rtcpSent.back();
            const uint32_t rrMediaSsrc =
                (uint32_t(rr[8]) << 24) | (uint32_t(rr[9]) << 16) | (uint32_t(rr[10]) << 8) | rr[11];
            const uint32_t cumLost = (uint32_t(rr[13]) << 16) | (uint32_t(rr[14]) << 8) | rr[15];
            const uint32_t extMax =
                (uint32_t(rr[16]) << 24) | (uint32_t(rr[17]) << 16) | (uint32_t(rr[18]) << 8) | rr[19];
            CHECK(rrMediaSsrc == 1111u);
            CHECK(cumLost == 0u);
            CHECK(extMax == 13u);
        }
    }

    // 3. H264Receiver multi-PT acceptance (102, 104, 106) + issue #937 foreign RTX SSRC / +26k seq injection.
    {
        VideoReceiveStats stats;
        int kf = 0;
        H264Receiver rx([&] { ++kf; }, stats, 90);
        rx.setPrimaryFilter({102, 104, 106}, 0);

        rtc::message_vector mv{
            makeRtp(102, 100, 1000, 1111u, true, {0x67, 0x42, 0x00, 0x1f}),
            makeRtp(102, 101, 2500, 1111u, true, {0x65, 0x88, 0x84}),
            makeRtp(104, 102, 4000, 1111u, true, {0x41, 0x9a, 0x01}),
            makeRtp(106, 103, 5500, 1111u, true, {0x41, 0x9a, 0x02}),
        };
        rx.incoming(mv, [](rtc::message_ptr) { return true; });
        CHECK(mv.size() == 4);
        CHECK(stats.lost == 0);

        // Exact issue_937.log failure signature: foreign RTX SSRC (2222) and non-media PT (97/103/107)
        // at +26,000 seq must be completely rejected with stats.lost == 0 and zero freeze.
        rtc::message_vector poison{
            makeRtp(103, 26103, 5500, 2222u, true, {0x00, 0x67, 0x41, 0x01}),
            makeRtp(97, 26104, 5500, 2222u, true, {0x41, 0x02}),
            makeRtp(107, 26105, 5500, 2222u, true, {0x41, 0x03}),
            // Even 2 packets on a foreign SSRC with primary PT (below 3-packet lock-switch threshold) are ignored.
            makeRtp(102, 26106, 5500, 2222u, true, {0x41, 0x04}),
            makeRtp(102, 26107, 5500, 2222u, true, {0x41, 0x05}),
            // Normal primary stream resumes uninterrupted on SSRC 1111.
            makeRtp(104, 104, 7000, 1111u, true, {0x41, 0x9a, 0x03}),
            makeRtp(106, 105, 8500, 1111u, true, {0x41, 0x9a, 0x04}),
        };
        rx.incoming(poison, [](rtc::message_ptr) { return true; });
        CHECK(poison.size() == 2);
        CHECK(stats.lost == 0);
        CHECK(stats.framesDropped == 0);
        CHECK(kf == 0);
    }

    // 4. H264Receiver 2-packet forward jump (> 512) stashes candidate #1 (SPS/PPS) and recovers on packet #2.
    {
        VideoReceiveStats stats;
        int kf = 0;
        H264Receiver rx([&] { ++kf; }, stats, 90);
        rx.setPrimaryFilter({96}, 1111u);

        rtc::message_vector init{
            makeRtp(96, 100, 1000, 1111u, false, {0x67, 0x42, 0xc0, 0x1f}),
            makeRtp(96, 101, 1000, 1111u, true, {0x65, 0x88, 0x84}),
            makeRtp(96, 102, 2500, 1111u, true, {0x41, 0x9a, 0x01}),
        };
        rx.incoming(init, [](rtc::message_ptr) { return true; });
        CHECK(init.size() == 2);

        // Single stray jump packet (> +512) does NOT poison highest_ or drop normal seq 103.
        rtc::message_vector stray{
            makeRtp(96, 26100, 3000, 1111u, true, {0x41, 0x9a}),
            makeRtp(96, 103, 4000, 1111u, true, {0x41, 0x9a, 0x02}),
        };
        rx.incoming(stray, [](rtc::message_ptr) { return true; });
        CHECK(stray.size() == 1);
        CHECK(stats.lost == 0);

        // Real 2-packet forward discontinuity (> 512): packet #1 carries SPS (0x67, marker=false),
        // packet #2 carries IDR (0x65, marker=true). Candidate #1 must be stashed & assembled with #2.
        rtc::message_vector jump2{
            makeRtp(96, 10000, 90000, 1111u, false, {0x67, 0x42, 0xc0, 0x1f}),
            makeRtp(96, 10001, 90000, 1111u, true, {0x65, 0x88, 0x84}),
        };
        rx.incoming(jump2, [](rtc::message_ptr) { return true; });
        CHECK(jump2.size() == 1);
        if (jump2.size() == 1) {
            const auto* out = reinterpret_cast<const uint8_t*>(jump2[0]->data());
            const size_t outLen = jump2[0]->size();
            bool hasSps = false, hasIdr = false;
            for (size_t i = 0; i + 4 < outLen; ++i) {
                if (out[i] == 0 && out[i + 1] == 0 && out[i + 2] == 0 && out[i + 3] == 1) {
                    const uint8_t nt = out[i + 4] & 0x1Fu;
                    if (nt == 7) hasSps = true;
                    if (nt == 5) hasIdr = true;
                }
            }
            CHECK(hasSps && hasIdr);
        }
        CHECK(kf >= 1);
    }

    // 5. H264Receiver overflow reset clears highest_ = -1 so a new keyframe recovers immediately.
    {
        VideoReceiveStats stats;
        int kf = 0;
        H264Receiver rx([&] { ++kf; }, stats, 90);
        rx.setPrimaryFilter({96}, 1111u);

        // Prime at seq 1, then overflow (> kMaxBuffered = 1800 packets without completing a frame).
        rtc::message_vector stall;
        stall.push_back(makeRtp(96, 1, 1000, 1111u, false, {0x67, 0x42, 0xc0, 0x1f}));
        for (uint16_t s = 2; s <= 1850; ++s) {
            stall.push_back(makeRtp(96, s, 2000, 1111u, false, {0x41, 0x01}));
        }
        rx.incoming(stall, [](rtc::message_ptr) { return true; });
        CHECK(stall.empty());

        // Now send a fresh keyframe at seq 10 (far below the pre-overflow seq 1850).
        // Because overflow reset highest_ = -1, this recovers immediately on the first keyframe.
        rtc::message_vector recover{
            makeRtp(96, 10, 5000, 1111u, false, {0x67, 0x42, 0xc0, 0x1f}),
            makeRtp(96, 11, 5000, 1111u, true, {0x65, 0x88, 0x84}),
        };
        rx.incoming(recover, [](rtc::message_ptr) { return true; });
        CHECK(recover.size() == 1);
    }

    // 6. VideoRepair fromRepair = true bypass in H264Receiver (GFN RTX without FID SSRC).
    {
        const std::string gfnOfferNoFid =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96 98\r\n"
            "a=rtpmap:96 H264/90000\r\n"
            "a=rtpmap:98 rtx/90000\r\n"
            "a=fmtp:98 apt=96\r\n";
        const auto neg = parseAnswerRtxAndFlexFec(gfnOfferNoFid, VideoCodec::H264, false);
        CHECK(neg.rtxAccepted && neg.rtxSsrc == 0 && neg.mediaSsrc == 0);

        VideoReceiveStats stats;
        H264Receiver rx([] {}, stats, 90);
        rx.configureRepair(neg);
        rx.setPrimaryFilter(neg.mediaPts, neg.mediaSsrc);

        // Frame 1 (seq 1..2: SPS + IDR), Frame 2 split across seq 3 (arrives) and seq 4 (retransmitted via RTX from SSRC 8888).
        rtc::message_vector mv1{
            makeRtp(96, 1, 1000, 1111u, false, {0x67, 0x42, 0xc0, 0x1f}),
            makeRtp(96, 2, 1000, 1111u, true, {0x65, 0x88, 0x84}),
            makeRtp(96, 3, 2500, 1111u, false, {0x41, 0x9a, 0x01}),
        };
        rx.incoming(mv1, [](rtc::message_ptr) { return true; });
        CHECK(mv1.size() == 1);

        // RTX packet carrying OSN=4 (bytes 0..1 of payload = 0x00, 0x04) on separate SSRC 8888.
        rtc::message_vector mv2{
            makeRtp(98, 500, 2500, 8888u, true, {0x00, 0x04, 0x41, 0x9a, 0x02}),
            makeRtp(96, 5, 4000, 1111u, true, {0x41, 0x9a, 0x03}),
        };
        rx.incoming(mv2, [](rtc::message_ptr) { return true; });
        CHECK(stats.rtxRecovered == 1);
        CHECK(mv2.size() == 2);
        CHECK(stats.framesDropped == 0);
    }
}

static void testGfnAnswerSdpPatchAndNvstV3Rumble() {
    using namespace xc::gfn;
    using namespace xc::stream;

    // 1. patchGfnVideoAnswerSdp replaces low b=AS / b=TIAS, enforces RFC 4566 §5 order
    //    (m= -> c= -> b= -> a=), preserves transport-cc/TWCC without injecting
    //    unsolicited goog-remb for TWCC codecs, and leaves m=audio untouched.
    {
        const std::string raw =
            "v=0\r\n"
            "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
            "c=IN IP4 0.0.0.0\r\n"
            "b=AS:128\r\n"
            "a=rtpmap:111 opus/48000/2\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96 97\r\n"
            "c=IN IP4 0.0.0.0\r\n"
            "b=AS:8000\r\n"
            "b=TIAS:8000000\r\n"
            "a=extmap:5 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
            "a=rtpmap:96 H264/90000\r\n"
            "a=rtcp-fb:96 nack\r\n"
            "a=rtcp-fb:96 transport-cc\r\n"
            "a=rtpmap:97 rtx/90000\r\n"
            "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n";
        const std::string patched = patchGfnVideoAnswerSdp(raw, 40000);
        CHECK(patched.find("m=audio 9 UDP/TLS/RTP/SAVPF 111\r\nc=IN IP4 0.0.0.0\r\nb=AS:128\r\n") != std::string::npos);
        CHECK(patched.find("m=video 9 UDP/TLS/RTP/SAVPF 96 97\r\nc=IN IP4 0.0.0.0\r\nb=AS:40000\r\n") != std::string::npos);
        CHECK(patched.find("b=AS:8000") == std::string::npos);
        CHECK(patched.find("b=TIAS:") == std::string::npos);
        CHECK(patched.find("a=rtcp-fb:96 transport-cc\r\n") != std::string::npos);
        CHECK(patched.find("a=extmap:5 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n") != std::string::npos);
        CHECK(patched.find("a=rtcp-fb:96 goog-remb\r\n") == std::string::npos);
        CHECK(patched.find("a=rtcp-fb:96 nack\r\n") != std::string::npos);
        CHECK(patched.find("a=fmtp:96 x-google-min-bitrate=10000;x-google-start-bitrate=30000;x-google-max-bitrate=40000\r\n") != std::string::npos);
        // RTX and audio must never get x-google video bitrate hints.
        CHECK(patched.find("a=fmtp:97") == std::string::npos);
        CHECK(patched.find("a=fmtp:111") == std::string::npos);
    }

    // 1c. Existing video a=fmtp keeps codec parameters, replaces stale low x-google caps,
    //     injects goog-remb when transport-cc is absent, and leaves rtx/audio a=fmtp untouched.
    {
        const std::string raw =
            "v=0\r\n"
            "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
            "a=rtpmap:111 opus/48000/2\r\n"
            "a=fmtp:111 minptime=10;useinbandfec=1\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96 97\r\n"
            "c=IN IP4 0.0.0.0\r\n"
            "a=rtpmap:96 H264/90000\r\n"
            "a=fmtp:96 level-asymmetry-allowed=1;profile-level-id=42e01f;x-google-max-bitrate=2000;x-google-start-bitrate=1500\r\n"
            "a=rtpmap:97 rtx/90000\r\n"
            "a=fmtp:97 apt=96\r\n";
        const std::string patched = patchGfnVideoAnswerSdp(raw, 10000);
        CHECK(patched.find("a=fmtp:111 minptime=10;useinbandfec=1\r\n") != std::string::npos);
        CHECK(patched.find("a=fmtp:97 apt=96\r\n") != std::string::npos);
        CHECK(patched.find("x-google-max-bitrate=2000") == std::string::npos);
        CHECK(patched.find("x-google-start-bitrate=1500") == std::string::npos);
        CHECK(patched.find("a=rtcp-fb:96 goog-remb\r\n") != std::string::npos);
        CHECK(patched.find(
            "a=fmtp:96 level-asymmetry-allowed=1;profile-level-id=42e01f;"
            "x-google-min-bitrate=4000;x-google-start-bitrate=7500;x-google-max-bitrate=10000\r\n") != std::string::npos);
    }

    // 1b. m=video ending right after c= (no trailing newline or a= lines) still emits b=AS: after c=
    {
        const std::string raw =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "c=IN IP4 0.0.0.0";
        const std::string patched = patchGfnVideoAnswerSdp(raw, 35000);
        CHECK(patched.find("m=video 9 UDP/TLS/RTP/SAVPF 96\r\nc=IN IP4 0.0.0.0\r\nb=AS:35000\r\n") != std::string::npos);
    }

    // 2. Does not duplicate goog-remb if already present
    {
        const std::string raw =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=rtpmap:96 H265/90000\r\n"
            "a=rtcp-fb:96 goog-remb\r\n";
        const std::string patched = patchGfnVideoAnswerSdp(raw, 50000);
        const auto first = patched.find("a=rtcp-fb:96 goog-remb");
        CHECK(first != std::string::npos);
        CHECK(patched.find("a=rtcp-fb:96 goog-remb", first + 1) == std::string::npos);
    }

    // 2b. Defensive bitrate floor, low-cap proportionality, case-variant replacement,
    //     a=fmtp before a=rtpmap, and malformed PT token safety.
    {
        const std::string raw =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 98\r\n"
            "a=rtpmap:98 AV1/90000\r\n";
        const std::string patched = patchGfnVideoAnswerSdp(raw, 0);
        CHECK(patched.find("b=AS:1000\r\n") != std::string::npos);
        CHECK(patched.find("a=rtcp-fb:98 goog-remb\r\n") != std::string::npos);
        CHECK(patched.find("a=fmtp:98 x-google-min-bitrate=1000;x-google-start-bitrate=1000;x-google-max-bitrate=1000\r\n") != std::string::npos);

        const std::string lowCap =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=fmtp:96 X-Google-Max-Bitrate=999;profile-level-id=42e01f\r\n"
            "a=fmtp:96x bogus=1\r\n"
            "a=rtpmap:96 H264/90000\r\n";
        const std::string patchedLow = patchGfnVideoAnswerSdp(lowCap, 2000);
        CHECK(patchedLow.find("X-Google-Max-Bitrate=999") == std::string::npos);
        CHECK(patchedLow.find(
            "a=fmtp:96 profile-level-id=42e01f;x-google-min-bitrate=1000;x-google-start-bitrate=1500;x-google-max-bitrate=2000\r\n") != std::string::npos);
        CHECK(patchedLow.find("a=fmtp:96x bogus=1\r\n") != std::string::npos);

        // Multiple a=fmtp lines for the same PT: inject x-google-* once, strip stale hints
        // from secondary lines, and drop empty leftover a=fmtp lines.
        const std::string multiFmtp =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=rtpmap:96 H264/90000\r\n"
            "a=fmtp:96 level-asymmetry-allowed=1;profile-level-id=42e01f\r\n"
            "a=fmtp:96 x-google-max-bitrate=2000;x-google-start-bitrate=1500\r\n"
            "a=fmtp:96 packetization-mode=1;x-google-min-bitrate=500\r\n";
        const std::string patchedMulti = patchGfnVideoAnswerSdp(multiFmtp, 10000);
        const auto firstXMax = patchedMulti.find("x-google-max-bitrate=10000");
        CHECK(firstXMax != std::string::npos);
        CHECK(patchedMulti.find("x-google-max-bitrate=", firstXMax + 1) == std::string::npos);
        CHECK(patchedMulti.find("x-google-max-bitrate=2000") == std::string::npos);
        CHECK(patchedMulti.find("x-google-min-bitrate=500") == std::string::npos);
        CHECK(patchedMulti.find("a=fmtp:96 packetization-mode=1\r\n") != std::string::npos);
        CHECK(patchedMulti.find("a=fmtp:96 \r\n") == std::string::npos);
    }

    // 3. NVST v3-wrapped 0x010b rumble TLV & kind=4 impulse-trigger rumble decoding
    {
        // v3 envelope (0x23 + 8 B timestamp + 0x22) + TLV 0x010b kind=4 (12 B record)
        const uint8_t v3Tlv[] = {
            0x23, 0, 0, 0, 0, 0, 0, 0x01, 0x00, 0x22,
            0x0b, 0x01, 16, 0,
            4, 0, 12, 0,
            0, 0,          // pad 0
            0xff, 0xff,    // left 100%
            0x00, 0x80,    // right 50%
            0x00, 0x40,    // leftTrigger 25%
            0xff, 0xff,    // rightTrigger 100%
            0xf4, 0x01,    // 500 ms
        };
        std::vector<Vibration> out;
        forEachControlEvent(v3Tlv, sizeof v3Tlv, [&](const Vibration& v) { out.push_back(v); }, {});
        CHECK(out.size() == 1);
        if (out.size() == 1) {
            CHECK(out[0].gamepadIndex == 0);
            CHECK(out[0].leftMotor == 100);
            CHECK(out[0].rightMotor == 50);
            CHECK(out[0].leftTrigger == 25);
            CHECK(out[0].rightTrigger == 100);
            CHECK(out[0].durationMs == 500);
        }

        // v3 sized envelope (0x23 + 8 B ts + 0x21 + len=24) + legacy NvstEventType::Rumble
        std::vector<uint8_t> v3Legacy(12 + 24, 0);
        v3Legacy[0] = 0x23;
        v3Legacy[9] = 0x21;
        v3Legacy[10] = 0x00;
        v3Legacy[11] = 24;
        writeLe32(v3Legacy.data() + 12, static_cast<uint32_t>(NvstEventType::Rumble));
        writeLe16(v3Legacy.data() + 12 + 16, 1);       // pad 1
        writeLe16(v3Legacy.data() + 12 + 18, 0x8000);  // left 50%
        writeLe16(v3Legacy.data() + 12 + 20, 0xffff);  // right 100%
        writeLe16(v3Legacy.data() + 12 + 22, 250);     // 250 ms
        out.clear();
        forEachControlEvent(v3Legacy.data(), v3Legacy.size(), [&](const Vibration& v) { out.push_back(v); }, {});
        CHECK(out.size() == 1);
        if (out.size() == 1) {
            CHECK(out[0].gamepadIndex == 1);
            CHECK(out[0].leftMotor == 50);
            CHECK(out[0].rightMotor == 100);
            CHECK(out[0].durationMs == 250);
        }

        // Truncated malformed v3 envelope must not crash, emit rumble, or misparse
        // timestamp bytes containing 0x0109 as a session-ended command!
        const uint8_t trunc[] = {0x23, 0, 0, 0, 0x09, 0x01, 0x04, 0x00, 0x01, 0x00, 0x00, 0x00, 0x21};
        out.clear();
        int sessionCmds = 0;
        forEachControlEvent(trunc, sizeof trunc,
                            [&](const Vibration& v) { out.push_back(v); },
                            [&](uint16_t, uint32_t) { ++sessionCmds; });
        CHECK(out.empty());
        CHECK(sessionCmds == 0);
    }
}

static void testLote1NetworkGfnAndWatchdog() {
    // 1. HTTP retry safety: never retry after streaming started or on TLS cert refusal
    {
        CHECK(net::isRetryableGetFailure("GET", 0, "TLS read: connection reset", false));
        CHECK(net::isRetryableGetFailure("", 0, "connect failed", false));
        CHECK(!net::isRetryableGetFailure("GET", 0, "TLS read: connection reset", true));
        CHECK(!net::isRetryableGetFailure("GET", 0, "download cut short", true));
        CHECK(!net::isRetryableGetFailure("GET", 0, "download stopped", false));
        CHECK(!net::isRetryableGetFailure("GET", 0,
            "TLS handshake with example.com: certificate refused (cert expired; console date 2026-12-30)", false));
        CHECK(!net::isRetryableGetFailure("GET", 0, "cannot load private service CA", false));
        CHECK(!net::isRetryableGetFailure("GET", 0, "bad URL: foo", false));
        CHECK(!net::isRetryableGetFailure("GET", 0, "only https is supported", false));
        CHECK(!net::isRetryableGetFailure("GET", 0, "TLS not initialised", false));
        CHECK(!net::isRetryableGetFailure("POST", 0, "connect failed", false));
        CHECK(!net::isRetryableGetFailure("GET", 200, "", false));
        CHECK(!net::isRetryableGetFailure("GET", 429, "", false));

        CHECK(net::parseRetryAfterSeconds("") == 0);
        CHECK(net::parseRetryAfterSeconds("0") == 0);
        CHECK(net::parseRetryAfterSeconds(" 17 ") == 17);
        CHECK(net::parseRetryAfterSeconds("abc") == 0);
        CHECK(net::parseRetryAfterSeconds("Wed, 21 Oct 2026 07:28:00 GMT") == 0);
        CHECK(net::parseRetryAfterSeconds("9999999") == 86400);

        CHECK(net::connectionIdleTimeoutMs("psboxcloudgaming.duckdns.org") == 75000ULL);
        CHECK(net::connectionIdleTimeoutMs("login.live.com") == 15000ULL);
        net::registerPacedNasHost("custom-nas.local");
        CHECK(net::connectionIdleTimeoutMs("custom-nas.local") == 75000ULL);
        CHECK(net::HostPacer::paced("custom-nas.local"));
        net::registerPacedNasHost("");
    }

    // 2. NAS HostPacer + Retry-After + jitter + adaptive room poll + Kart P2P deadline
    {
        CHECK(net::HostPacer::paced("psboxcloudgaming.duckdns.org"));
        CHECK(net::HostPacer::paced("PSBOXCLOUDGAMING.DUCKDNS.ORG"));
        net::HostPacer p;
        CHECK(p.reserve("psboxcloudgaming.duckdns.org", 1000) == 0);
        CHECK(p.reserve("PSBOXCLOUDGAMING.DUCKDNS.ORG", 1000) == 200);
        p.throttled("PSBOXCLOUDGAMING.DUCKDNS.ORG", 12, 2000);
        CHECK(p.reserve("psboxcloudgaming.duckdns.org", 2000) == 12000);

        CHECK(util::applyJitterMs(0, 150) == 0);
        CHECK(util::applyJitterMs(1000, 0) == 850);
        CHECK(util::applyJitterMs(1000, 150) == 1000);
        CHECK(util::applyJitterMs(1000, 300) == 1150);
        CHECK(util::applyJitterMs(50, 0) == 100);  // floor 100 ms
        CHECK(util::applyJitterSec(10.0f, 0) > 8.4f && util::applyJitterSec(10.0f, 0) < 8.6f);
        CHECK(util::applyJitterSec(10.0f, 300) > 11.4f && util::applyJitterSec(10.0f, 300) < 11.6f);

        CHECK(util::errorBackoffMs(1, 2000, 60000, 500, 0) == 2000);
        CHECK(util::errorBackoffMs(2, 2000, 60000, 500, 0) == 4000);
        CHECK(util::errorBackoffMs(3, 2000, 60000, 500, 0) == 8000);
        CHECK(util::errorBackoffMs(6, 2000, 60000, 500, 0) == 60000);
        CHECK(util::errorBackoffMs(1, 2000, 60000, 429, 0) == 5000);
        CHECK(util::errorBackoffMs(1, 2000, 60000, 429, 45) == 45000);
        CHECK(util::errorBackoffMs(1, 2000, 60000, 429, 999) == 120000);

        CHECK(util::roomPollBaseMs(9, 9, false, 0) == 5000);
        CHECK(util::roomPollBaseMs(1, 9, false, 12) == 1000);
        CHECK(util::roomPollBaseMs(0, 9, true, 12) == 1000);
        CHECK(util::roomPollBaseMs(0, 9, false, 0) == 1000);
        CHECK(util::roomPollBaseMs(0, 9, false, 3) == 3000);
        CHECK(util::roomPollBaseMs(0, 9, false, 6) == 5000);
        CHECK(util::roomPollBaseMs(0, 9, false, 9) == 12000);

        CHECK(!util::kartP2pSignalExpired(1000, 20999));
        CHECK(util::kartP2pSignalExpired(1000, 21000));
        CHECK(util::kartP2pSignalIntervalMs(0) == 750);
        CHECK(util::kartP2pSignalIntervalMs(4) == 1500);
        CHECK(util::kartP2pSignalIntervalMs(8) == 3000);
    }

    // 3. Canonical resolution helpers, per-game 1080p-hq clamp fix, and GFN Best/4K/120/Auto bitrate
    {
        CHECK(app::normalizeResolutionInt(0) == 0);
        CHECK(app::normalizeResolutionInt(1) == 1);
        CHECK(app::normalizeResolutionInt(2) == 2);
        CHECK(app::normalizeResolutionInt(3) == 0);
        CHECK(app::normalizeResolutionInt(4) == 4);
        CHECK(app::normalizeResolutionInt(99) == 0);
        CHECK(app::resolutionStringToInt("720p") == 1);
        CHECK(app::resolutionStringToInt("1080p") == 0);
        CHECK(app::resolutionStringToInt("1080p-hq") == 4);
        CHECK(app::resolutionStringToInt("best") == 2);
        CHECK(app::resolutionStringToInt("1440p") == 2);
        CHECK(std::string(app::resolutionIntToString(4)) == "1080p-hq");
        CHECK(std::string(app::resolutionIntToGfnLabel(4)) == "1080p HQ");
        CHECK(std::string(app::resolutionIntToGfnLabel(2)) == "Best");

        // SettingsManager::updateGameProfileFromJson must accept resolution=4 (1080p-hq) without clamping to 2
        {
            app::Settings prev = app::SettingsManager::instance().get();
            std::string prevPath = app::SettingsManager::instance().path();
            app::Settings base;
            app::SettingsManager::instance().adoptUser("/tmp/psbox_test_lote1_prof.json", base);
            auto patchInt = json::parse(R"({"resolution":4})");
            CHECK(patchInt && app::SettingsManager::instance().updateGameProfileFromJson("gfn:1001", *patchInt));
            CHECK(app::SettingsManager::instance().get().perGame.at("gfn:1001").resolution == 4);
            auto patchStr = json::parse(R"({"resolution":"1080p-hq"})");
            CHECK(patchStr && app::SettingsManager::instance().updateGameProfileFromJson("gfn:1002", *patchStr));
            CHECK(app::SettingsManager::instance().get().perGame.at("gfn:1002").resolution == 4);
            app::SettingsManager::instance().adoptUser(prevPath, prev);
            std::remove("/tmp/psbox_test_lote1_prof.json");

            // Settings::load per-game resolution normalizes both string and legacy/invalid int values
            const std::string cfgPath = "/tmp/psbox_test_lote1_load.json";
            fs::writeFile(cfgPath, R"({"resolution":"best","perGame":{"g1":{"resolution":"1080p-hq"},"g2":{"resolution":3},"g3":{"resolution":99}}})");
            app::Settings loaded;
            CHECK(loaded.load(cfgPath));
            CHECK(loaded.perGame.at("g1").resolution == 4);
            CHECK(loaded.perGame.at("g2").resolution == 0);
            CHECK(loaded.perGame.at("g3").resolution == 0);
            std::remove(cfgPath.c_str());
        }

        // GFN Ultimate + Best + Unlimited FPS + Auto bitrate -> 4K @ 120 FPS, 75 Mbps
        {
            const auto t = app::resolveGfnStreamTarget("best", 0, 0, provider::GfnTier::Ultimate);
            CHECK(t.width == 3840 && t.height == 2160 && t.fps == 120 && t.maxBitrateBps == 75000000u);
        }
        // GFN Ultimate + Best + 60 FPS + Auto bitrate -> 4K @ 60 FPS, 60 Mbps
        {
            const auto t = app::resolveGfnStreamTarget("best", 60, 0, provider::GfnTier::Ultimate);
            CHECK(t.width == 3840 && t.height == 2160 && t.fps == 60 && t.maxBitrateBps == 60000000u);
        }
        // GFN Priority + Best + Unlimited FPS + Auto bitrate -> 1440p @ 60 FPS, 45 Mbps
        {
            const auto t = app::resolveGfnStreamTarget("best", 0, 0, provider::GfnTier::Priority);
            CHECK(t.width == 2560 && t.height == 1440 && t.fps == 60 && t.maxBitrateBps == 45000000u);
        }
        // GFN Free + Best + Unlimited FPS -> 1080p @ 60 FPS, 40 Mbps
        {
            const auto t = app::resolveGfnStreamTarget("best", 0, 0, provider::GfnTier::Free);
            CHECK(t.width == 1920 && t.height == 1080 && t.fps == 60 && t.maxBitrateBps == 40000000u);
        }
        // GFN Ultimate + 1080p-hq + 60 FPS + Auto -> 1080p @ 60 FPS, 45 Mbps
        {
            const auto t = app::resolveGfnStreamTarget("1080p-hq", 60, 0, provider::GfnTier::Ultimate);
            CHECK(t.width == 1920 && t.height == 1080 && t.fps == 60 && t.maxBitrateBps == 45000000u);
        }
        // GFN PS4 cap (!supportsHighRes, deviceCapBps=13M) + Best -> 1080p, 13 Mbps
        {
            const auto t = app::resolveGfnStreamTarget("best", 0, 0, provider::GfnTier::Ultimate, 13000000u, false, 1080);
            CHECK(t.width == 1920 && t.height == 1080 && t.maxBitrateBps == 13000000u);
        }
        // GFN small screen (physH=480) + Best -> 720p, 15 Mbps
        {
            const auto t = app::resolveGfnStreamTarget("best", 0, 0, provider::GfnTier::Ultimate, 0, true, 480);
            CHECK(t.width == 1280 && t.height == 720 && t.maxBitrateBps == 15000000u);
        }
        // GFN manual bitrate & unlimited (-1)
        {
            const auto t = app::resolveGfnStreamTarget("1440p", 0, 35, provider::GfnTier::Ultimate);
            CHECK(t.width == 2560 && t.height == 1440 && t.fps == 120 && t.maxBitrateBps == 35000000u);
            const auto u = app::resolveGfnStreamTarget("1080p", 60, -1, provider::GfnTier::Free);
            CHECK(u.maxBitrateBps == 75000000u);
        }
    }

    // 4a. GFN media watchdog state machine
    {
        using Act = app::StreamPlayer::MediaWatchdogAction;
        // Xbox (supportsReconnect=true): unchanged thresholds
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(true, false, 100, 2) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(true, false, 100, 3) == Act::Reconnect);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(true, true, 100, 14) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(true, true, 100, 15) == Act::Reconnect);
        // GFN (supportsReconnect=false): requests keyframes at 2/4/6/8s then ends stream at 10s (or 20s with audio)
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 100, 1) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 100, 2) == Act::RequestKeyframe);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 100, 3) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 100, 4) == Act::RequestKeyframe);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 100, 9) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 100, 10) == Act::EndStream);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, true, 100, 19) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, true, 100, 20) == Act::EndStream);
        // GFN startup with 0 packets: grace period 15s (audio dead) / 25s (audio alive),
        // sending proactive keyframe requests starting at 4s to rescue stalled startups.
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 0, 1) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 0, 2) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 0, 4) == Act::RequestKeyframe);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 0, 13) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 0, 14) == Act::RequestKeyframe);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, false, 0, 15) == Act::EndStream);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, true, 0, 23) == Act::None);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, true, 0, 24) == Act::RequestKeyframe);
        CHECK(app::StreamPlayer::evaluateMediaWatchdog(false, true, 0, 25) == Act::EndStream);
    }

    // 4b. H264Receiver periodic timer (onTimer) re-NACKs, expires holes, and sends PLI without new RTP packets
    {
        stream::VideoReceiveStats stats;
        int kfCallbacks = 0;
        stream::H264Receiver rx([&] { ++kfCallbacks; }, stats, 90);
        auto makeRtp = [](uint16_t seq, uint32_t ts, bool marker, uint8_t nal) {
            std::vector<uint8_t> b = {0x80, static_cast<uint8_t>((marker ? 0x80 : 0) | 102),
                                      static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq & 0xFF),
                                      static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                                      static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts & 0xFF),
                                      0x12, 0x34, 0x56, 0x78, nal, 0x80, 0x01, 0x02};
            return rtc::make_message(reinterpret_cast<const std::byte*>(b.data()),
                                     reinterpret_cast<const std::byte*>(b.data() + b.size()));
        };
        int nacksOut = 0;
        int plisOut = 0;
        auto countCtrl = [&](rtc::message_ptr m) {
            if (!m || m->type != rtc::Message::Control || m->size() < 2) return;
            const uint8_t pt = static_cast<uint8_t>((*m)[1]);
            if (pt == 205) ++nacksOut;
            if (pt == 206) ++plisOut;
        };

        // Deliver complete IDR (seq 100), then seq 102 (hole at seq 101)
        rtc::message_vector msgs;
        msgs.push_back(makeRtp(100, 90000, true, 0x67));  // SPS/keyframe
        msgs.push_back(makeRtp(102, 93000, true, 0x41));  // P-frame after missing seq 101
        rx.incoming(msgs, countCtrl);
        CHECK(msgs.size() == 1);      // IDR emitted
        CHECK(nacksOut == 1);         // initial NACK for seq 101
        CHECK(plisOut == 0);
        const uint64_t t0 = platform::nowMs();

        // Advance timer by 60 ms (> renackMs=50) with ZERO incoming packets: must re-NACK
        rx.onTimer(t0 + 60, countCtrl);
        CHECK(nacksOut == 2);
        CHECK(stats.framesDropped == 0);

        // Advance timer by 120 ms (> lossWaitMs=90) with ZERO incoming packets: must drop hole & send PLI
        rx.onTimer(t0 + 120, countCtrl);
        CHECK(stats.framesDropped == 1);
        CHECK(plisOut == 1);
        CHECK(kfCallbacks == 1);

        // Total stall at t0 + 1000 ms with ZERO incoming packets: periodic PLI fires again
        rx.onTimer(t0 + 1000, countCtrl);
        CHECK(plisOut == 2);
        CHECK(kfCallbacks == 2);

        // Direct MediaHandler::requestKeyframe override emits RTCP PLI on mediaSsrc_
        CHECK(rx.requestKeyframe(countCtrl));
        CHECK(plisOut == 3);

        // No-loss static-screen pause (1000 ms) + proactive requestKeyframe must NOT drop next valid P-frame
        {
            stream::VideoReceiveStats vfrStats;
            int vfrKf = 0;
            stream::H264Receiver vfrRx([&] { ++vfrKf; }, vfrStats, 90);
            int vfrPlis = 0;
            auto vfrCtrl = [&](rtc::message_ptr m) {
                if (m && m->type == rtc::Message::Control && m->size() >= 2 && static_cast<uint8_t>((*m)[1]) == 206) {
                    ++vfrPlis;
                }
            };
            rtc::message_vector b0;
            b0.push_back(makeRtp(10, 90000, true, 0x67));  // IDR
            vfrRx.incoming(b0, vfrCtrl);
            CHECK(b0.size() == 1);
            const uint64_t tVfr = platform::nowMs();
            // 400 ms pause: below 1000 ms stall threshold -> no PLI spam on static menu
            vfrRx.onTimer(tVfr + 400, vfrCtrl);
            CHECK(vfrPlis == 0);
            // 1100 ms silent pause: proactive PLI fires, but does NOT enter drop-until-key mode
            vfrRx.onTimer(tVfr + 1100, vfrCtrl);
            CHECK(vfrPlis == 1);
            CHECK(vfrKf == 1);
            // Direct requestKeyframe also stays proactive
            CHECK(vfrRx.requestKeyframe(vfrCtrl));
            CHECK(vfrPlis == 2);
            // Next contiguous P-frame MUST decode without being dropped
            rtc::message_vector b1;
            b1.push_back(makeRtp(11, 189000, true, 0x41));
            vfrRx.incoming(b1, vfrCtrl);
            CHECK(b1.size() == 1);
            CHECK(vfrStats.framesDropped == 0);
            // Exception thrown by transportSend during concurrent track close must be caught cleanly
            auto throwingSend = [](rtc::message_ptr) { throw std::runtime_error("Track is not open"); };
            vfrRx.onTimer(tVfr + 3000, throwingSend);
            CHECK(!vfrRx.requestKeyframe(throwingSend));
        }

        // Concurrent incoming() + onTimer() stress: must never deadlock or crash
        std::atomic<bool> stopTimer{false};
        std::atomic<int> timerCalls{0};
        std::thread timerThread([&] {
            uint64_t t = platform::nowMs() + 2000;
            while (!stopTimer.load(std::memory_order_acquire)) {
                rx.onTimer(t, countCtrl);
                t += 40;
                ++timerCalls;
            }
        });
        for (uint16_t seq = 200; seq < 320; ++seq) {
            if (seq % 11 == 0) continue;  // inject periodic holes
            rtc::message_vector batch;
            batch.push_back(makeRtp(seq, 90000u + static_cast<uint32_t>(seq) * 3000u, true, seq == 200 ? 0x67 : 0x41));
            rx.incoming(batch, countCtrl);
        }
        for (int wait = 0; wait < 200 && timerCalls.load(std::memory_order_acquire) == 0; ++wait) {
            platform::sleepMs(5);
        }
        stopTimer.store(true, std::memory_order_release);
        timerThread.join();
        CHECK(timerCalls.load() > 0);
    }
}

static void testIssue956H264ReceiverCapsAndOom() {
    using namespace xc;
    // 1. Oversized Access Unit (> 4 MiB) must be aborted & resynced cleanly without throwing
    {
        stream::VideoReceiveStats stats;
        int kfRequests = 0;
        stream::H264Receiver rx([&] { ++kfRequests; }, stats, 90);

        auto makeRtpPayload = [](uint16_t seq, uint32_t ts, bool marker, const std::vector<uint8_t>& payload) {
            std::vector<uint8_t> b = {0x80, static_cast<uint8_t>((marker ? 0x80 : 0) | 102),
                                      static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq),
                                      static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                                      static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts), 0, 0, 0, 7};
            b.insert(b.end(), payload.begin(), payload.end());
            return rtc::make_message(reinterpret_cast<const std::byte*>(b.data()),
                                     reinterpret_cast<const std::byte*>(b.data()) + b.size());
        };

        // Prime receiver with a valid SPS+IDR at seq 1
        {
            rtc::message_vector init;
            init.push_back(makeRtpPayload(1, 90000, true, {0x67, 0x64, 0x00, 0x28}));
            rx.incoming(init, [](rtc::message_ptr) {});
            CHECK(init.size() == 1);
        }

        // Build a STAP-A payload (type 24) containing 499 tiny 1-byte NALs (1498 B -> expands to 2495 B).
        // 1700 packets (< kMaxBuffered=1800) assemble to ~4.24 MiB > kMaxAccessUnitBytes (4 MiB).
        std::vector<uint8_t> stap(1, 24);
        for (int i = 0; i < 499; ++i) {
            stap.push_back(0x00);
            stap.push_back(0x01);
            stap.push_back(0x41);
        }
        const uint64_t dropsBefore = stats.framesDropped;
        for (uint16_t seq = 2; seq <= 1701; ++seq) {
            rtc::message_vector batch;
            batch.push_back(makeRtpPayload(seq, 93000, seq == 1701, stap));
            rx.incoming(batch, [](rtc::message_ptr) {});
            CHECK(batch.empty());
        }
        CHECK(stats.framesDropped > dropsBefore);
        CHECK(kfRequests >= 1);

        // Subsequent valid IDR must emit cleanly after oversized AU abort
        rtc::message_vector recover;
        recover.push_back(makeRtpPayload(1702, 96000, true, {0x65, 0x88, 0x02}));
        rx.incoming(recover, [](rtc::message_ptr) {});
        CHECK(recover.size() == 1);
    }

    // 2. Bounded missing_ map growth across repeated gaps <= 512 must trigger clean reset
    {
        stream::VideoReceiveStats stats;
        int kfRequests = 0;
        stream::H264Receiver rx([&] { ++kfRequests; }, stats, 5000);
        auto makeRtp = [](uint16_t seq, uint32_t ts, uint8_t nal) {
            std::vector<uint8_t> b = {0x80, static_cast<uint8_t>(0x80 | 102),
                                      static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq),
                                      static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                                      static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts), 0, 0, 0, 7,
                                      nal, 0x88, 0x01};
            return rtc::make_message(reinterpret_cast<const std::byte*>(b.data()),
                                     reinterpret_cast<const std::byte*>(b.data()) + b.size());
        };
        rtc::message_vector b0;
        b0.push_back(makeRtp(1, 90000, 0x67));
        rx.incoming(b0, [](rtc::message_ptr) {});
        CHECK(b0.size() == 1);

        // Feed gaps of 450 packets repeated 6 times (6 * 449 = 2694 > 2048 cap)
        uint16_t seq = 1;
        uint32_t ts = 90000;
        for (int g = 0; g < 6; ++g) {
            seq = static_cast<uint16_t>(seq + 450);
            ts += 3000;
            rtc::message_vector batch;
            batch.push_back(makeRtp(seq, ts, 0x41));
            rx.incoming(batch, [](rtc::message_ptr) {});
            CHECK(batch.empty());
        }
        // After cap reset, receiver waits for keyframe and recovers cleanly on next IDR
        rtc::message_vector idr;
        idr.push_back(makeRtp(static_cast<uint16_t>(seq + 1), ts + 3000, 0x65));
        rx.incoming(idr, [](rtc::message_ptr) {});
        CHECK(idr.size() == 1);
    }
}

static void testIssue950GfnKeepaliveTlsCloseVsBye() {
    using namespace xc;
    struct TlsCloseWsTransport final : public net::IWebSocketTransport {
        explicit TlsCloseWsTransport(std::shared_ptr<FakeWsShared> shared, std::string readErrText)
            : inner_(std::move(shared)), readErrText_(std::move(readErrText)) {}
        bool connect(const std::string& host, int port, bool tls, int timeoutMs, std::string& err) override {
            return inner_.connect(host, port, tls, timeoutMs, err);
        }
        int write(const uint8_t* data, size_t len, std::string& err) override {
            return inner_.write(data, len, err);
        }
        int read(uint8_t* out, size_t cap, int timeoutMs, std::string& err) override {
            if (failReadWithTlsClose) {
                err = readErrText_;
                return -1;
            }
            int rc = inner_.read(out, cap, timeoutMs, err);
            if (rc < 0 && err.empty()) {
                err = readErrText_;
            }
            return rc;
        }
        void close() override { inner_.close(); }
        bool isConnected() const override { return inner_.isConnected(); }
        FakeWsTransport inner_;
        std::string readErrText_;
        bool failReadWithTlsClose = false;
    };

    // (a) Bare WS TLS close ("peer closed TLS connection") + active GET /v2/session/{sid} -> stays alive (true)
    // (b) Subsequent GET /v2/session/{sid} returning TERMINATED -> returns false and stops polling
    {
        gfn::GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://cm.test";
        cfg.deviceId = "dev-950";

        int getCalls = 0;
        int putCalls = 0;
        std::string sessionStatus = "READY";
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.method == "POST") {
                r.body = R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"s-950","status":2,"connectionInfo":[{"usage":14,"appLevelProtocol":4,"ip":"198.51.100.50","port":443,"resourcePath":"/nvst/"}]}})";
            } else if (req.method == "GET") {
                ++getCalls;
                r.body = std::string(R"({"session":{"sessionId":"s-950","status":")") + sessionStatus + "\"}}";
            } else if (req.method == "PUT") {
                ++putCalls;
                r.body = "{}";
            } else {
                r.body = "{}";
            }
            return r;
        });

        gfn::GfnSessionClient sess(cfg);
        auto wsShared = std::make_shared<FakeWsShared>();
        wsShared->postHandshakeFrames.push_back(buildServerWsText(
            R"({"ackid":1,"peer_info":{"name":"peer-dev-950","id":7,"connected":true}})"));
        wsShared->postHandshakeFrames.push_back(buildServerWsText(
            R"({"ackid":2,"peer_msg":{"from":9,"to":7,"msg":{"type":"offer","sdp":"v=0\r\n"}}})"));
        TlsCloseWsTransport* rawTransport = nullptr;
        sess.setWsTransportFactory([wsShared, &rawTransport] {
            auto t = std::make_unique<TlsCloseWsTransport>(wsShared, "peer closed TLS connection");
            rawTransport = t.get();
            return t;
        });

        std::string err;
        CHECK(sess.startSession("100", err) && sess.isReady());
        std::string offer;
        CHECK(sess.pollSdpAnswer(offer, err) && offer == "v=0\r\n");
        CHECK(rawTransport != nullptr);

        // Trigger bare TLS close on the signaling WS read path ("peer closed TLS connection")
        rawTransport->failReadWithTlsClose = true;

        // First keepalive detects bare TLS close, verifies active status via GET -> stays alive
        err.clear();
        CHECK(sess.keepalive(err));
        CHECK(getCalls == 1 && putCalls == 0);

        // Second keepalive avoids closed ws_ and continues polling GET while still READY
        CHECK(sess.keepalive(err));
        CHECK(getCalls == 2 && putCalls == 0);

        // Now server reports TERMINATED -> keepalive returns false
        sessionStatus = "TERMINATED";
        err.clear();
        CHECK(!sess.keepalive(err));
        CHECK(getCalls == 3 && putCalls == 0);

        // Subsequent keepalive stays terminated without additional HTTP requests
        CHECK(!sess.keepalive(err));
        CHECK(getCalls == 3 && putCalls == 0);

        sess.stopSession();
    }

    // (b2) Bare WS TLS close + HTTP 404 on pollSessionStatus -> returns false
    {
        gfn::GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://cm.test";
        cfg.deviceId = "dev-950-404";

        int getCalls = 0;
        int putCalls = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            if (req.method == "POST") {
                r.status = 200;
                r.body = R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"s-950-404","status":2,"connectionInfo":[{"usage":14,"appLevelProtocol":4,"ip":"198.51.100.51","port":443,"resourcePath":"/nvst/"}]}})";
            } else if (req.method == "GET") {
                ++getCalls;
                r.status = 404;
                r.body = R"({"error":"not found"})";
            } else if (req.method == "PUT") {
                ++putCalls;
                r.status = 200;
                r.body = "{}";
            } else {
                r.status = 200;
                r.body = "{}";
            }
            return r;
        });

        gfn::GfnSessionClient sess(cfg);
        auto wsShared = std::make_shared<FakeWsShared>();
        wsShared->postHandshakeFrames.push_back(buildServerWsText(
            R"({"type":"offer","sdp":"v=0\r\n"})"));
        sess.setWsTransportFactory([wsShared] {
            return std::make_unique<TlsCloseWsTransport>(wsShared, "WebSocket read failed");
        });

        std::string err, offer;
        CHECK(sess.startSession("100", err) && sess.isReady());
        CHECK(sess.pollSdpAnswer(offer, err));

        {
            std::lock_guard<std::mutex> lock(wsShared->mutex);
            wsShared->connected = false;
            wsShared->cv.notify_all();
        }
        CHECK(!sess.keepalive(err));
        CHECK(getCalls == 1 && putCalls == 0);
        sess.stopSession();
    }

    // (c) Explicit BYE / remotePeerDisconnected -> returns false immediately without GET or PUT
    {
        gfn::GfnSessionConfig cfg;
        cfg.accessToken = "tok";
        cfg.streamingBaseUrl = "https://cm.test";
        cfg.deviceId = "dev-950-bye";

        int getCalls = 0;
        int putCalls = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.method == "POST") {
                r.body = R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"s-950-bye","status":2,"connectionInfo":[{"usage":14,"appLevelProtocol":4,"ip":"198.51.100.52","port":443,"resourcePath":"/nvst/"}]}})";
            } else if (req.method == "GET") {
                ++getCalls;
                r.body = R"({"session":{"sessionId":"s-950-bye","status":"READY"}})";
            } else if (req.method == "PUT") {
                ++putCalls;
                r.body = "{}";
            } else {
                r.body = "{}";
            }
            return r;
        });

        gfn::GfnSessionClient sess(cfg);
        auto wsShared = std::make_shared<FakeWsShared>();
        wsShared->postHandshakeFrames.push_back(buildServerWsText(R"({"type":"offer","sdp":"v=0\r\n"})"));
        sess.setWsTransportFactory([wsShared] { return std::make_unique<FakeWsTransport>(wsShared); });

        std::string err, offer;
        CHECK(sess.startSession("100", err) && sess.isReady());
        CHECK(sess.pollSdpAnswer(offer, err));

        {
            std::lock_guard<std::mutex> lock(wsShared->mutex);
            const auto bye = buildServerWsText(R"({"peer_msg":{"from":1,"to":0,"msg":"BYE"}})");
            wsShared->rxQueue.insert(wsShared->rxQueue.end(), bye.begin(), bye.end());
            wsShared->cv.notify_all();
        }
        err.clear();
        CHECK(!sess.keepalive(err));
        CHECK(err.find("ended") != std::string::npos);
        CHECK(getCalls == 0 && putCalls == 0);
        sess.stopSession();
    }

    net::setTestTransport({});
}

static void testGfnSessionPersistenceAndResume() {
    using namespace xc::gfn;

    const std::string path = "/tmp/psbox_test_gfn_active_session.json";
    clearPersistedGfnSession(path);

    PersistedGfnSession s;
    s.sessionId = "sess-persist-49";
    s.appId = "100234";
    s.productId = "gfn:100234";
    s.gameName = "Fortnite";
    s.tileUrl = "https://img.test/fn.jpg";
    s.userId = "user-abya-1";
    s.providerName = "ABYA";
    s.controlBase = "https://npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net";
    s.regionalBase = "https://latam-south.aby.geforcenow.nvidiagrid.net";
    s.savedAtEpochMs = 1000000ULL;

    CHECK(savePersistedGfnSession(path, s));
    PersistedGfnSession loaded;
    CHECK(loadPersistedGfnSession(path, loaded));
    CHECK(loaded.sessionId == s.sessionId);
    CHECK(loaded.appId == s.appId);
    CHECK(loaded.productId == s.productId);
    CHECK(loaded.gameName == s.gameName);
    CHECK(loaded.tileUrl == s.tileUrl);
    CHECK(loaded.userId == s.userId);
    CHECK(loaded.providerName == s.providerName);
    CHECK(loaded.controlBase == s.controlBase);
    CHECK(loaded.regionalBase == s.regionalBase);
    CHECK(loaded.savedAtEpochMs == s.savedAtEpochMs);

    CHECK(!isPersistedGfnSessionExpired(loaded, loaded.savedAtEpochMs + 1000ULL));
    CHECK(!isPersistedGfnSessionExpired(loaded, loaded.savedAtEpochMs - 500000ULL)); // tolerant of backward clock jump
    CHECK(isPersistedGfnSessionExpired(loaded, loaded.savedAtEpochMs + kPersistedGfnSessionMaxAgeMs + 1ULL));

    clearPersistedGfnSession(path);
    PersistedGfnSession missing;
    CHECK(!loadPersistedGfnSession(path, missing));

    CHECK(isGfnSessionLimitExceededError("GFN session start failed: HTTP 403: SESSION_LIMIT_EXCEEDED_STATUS 4AF1201A"));
    CHECK(isGfnSessionLimitExceededError("error 4AF1201A"));
    CHECK(!isGfnSessionLimitExceededError("GFN session start failed: HTTP 403: ENTITLEMENT_FAILURE_STATUS 8A910006"));

    // 1) Resume queued session -> follows control host -> READY -> detachSession sends ZERO DELETEs
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-resume";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";

        int deleteCalls = 0;
        int pollStep = 0;
        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.method + " " + req.url);
            net::Response r;
            r.status = 200;
            if (req.method == "DELETE") {
                ++deleteCalls;
                r.body = "{}";
                return r;
            }
            if (req.method == "GET") {
                if (pollStep++ == 0) {
                    r.body = R"({"session":{"sessionId":"sess-persist-49","status":1,
                        "sessionControlInfo":{"ip":"npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net","port":443},
                        "seatSetupInfo":{"queuePosition":49}}})";
                } else {
                    r.body = R"({"session":{"sessionId":"sess-persist-49","status":2,
                        "sessionControlInfo":{"ip":"npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net","port":443},
                        "connectionInfo":[{"ip":"198.51.100.10","port":443,"usage":14,"appLevelProtocol":5,"resourcePath":"/nvst/"}]}})";
                }
                return r;
            }
            r.body = "{}";
            return r;
        });

        {
            GfnSessionClient sess(cfg);
            sess.attachSession("sess-persist-49",
                               "https://npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net",
                               "https://latam-south.aby.geforcenow.nvidiagrid.net");
            std::string err;
            CHECK(sess.pollSessionStatus(err));
            CHECK(sess.queuePosition() == 49);
            CHECK(sess.activeControlBase() == "https://npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net");
            CHECK(sess.pollSessionStatus(err));
            CHECK(sess.isReady());
            sess.detachSession();
            CHECK(sess.activeSessionId().empty());
        } // destructor must NOT send DELETE after detachSession()

        CHECK(deleteCalls == 0);
        CHECK(hitUrls.size() == 2);
        CHECK(hitUrls[0] == "GET https://npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net/v2/session/sess-persist-49");
        CHECK(hitUrls[1] == "GET https://npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net/v2/session/sess-persist-49");
        net::setTestTransport({});
    }

    // 2) Fallback from 503/502/504/0 controlBase to regionalBase + untrusted controlBase rejection
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-fallback";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";

        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.method + " " + req.url);
            net::Response r;
            if (req.url.find("npa-aby-mvd-01") != std::string::npos) {
                r.status = 502;
                r.body = R"({"errorMessage":"bad gateway"})";
                return r;
            }
            r.status = 200;
            r.body = R"({"session":{"sessionId":"sess-fb","status":1,"seatSetupInfo":{"queuePosition":12}}})";
            return r;
        });

        GfnSessionClient sess(cfg);
        sess.attachSession("sess-fb",
                           "https://npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net",
                           "https://latam-south.aby.geforcenow.nvidiagrid.net");
        std::string err;
        CHECK(sess.pollSessionStatus(err));
        CHECK(sess.queuePosition() == 12);
        CHECK(hitUrls.size() == 2);
        CHECK(hitUrls[0] == "GET https://npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net/v2/session/sess-fb");
        CHECK(hitUrls[1] == "GET https://latam-south.aby.geforcenow.nvidiagrid.net/v2/session/sess-fb");

        hitUrls.clear();
        sess.attachSession("sess-evil",
                           "https://evil.example.com",
                           "https://evil-region.example.com");
        CHECK(sess.activeControlBase().empty());
        CHECK(sess.activeRegionalBase() == "https://latam-south.aby.geforcenow.nvidiagrid.net");
        CHECK(sess.pollSessionStatus(err));
        CHECK(hitUrls.size() == 1);
        CHECK(hitUrls[0] == "GET https://latam-south.aby.geforcenow.nvidiagrid.net/v2/session/sess-evil");
        sess.detachSession();
        net::setTestTransport({});
    }

    // 3) terminateRemoteSession deletes on controlBase and falls back to regionalBase on 503
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-term";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";

        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.method + " " + req.url);
            net::Response r;
            if (req.url.find("npa-aby-mvd-01") != std::string::npos) {
                r.status = 503;
                r.body = R"({"errorMessage":"unavailable"})";
                return r;
            }
            r.status = 200;
            r.body = "{}";
            return r;
        });

        GfnSessionClient sess(cfg);
        std::string err;
        CHECK(sess.terminateRemoteSession("sess-orphan",
                                          "https://npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net",
                                          "https://latam-south.aby.geforcenow.nvidiagrid.net",
                                          err));
        CHECK(hitUrls.size() == 2);
        CHECK(hitUrls[0] == "DELETE https://npa-aby-mvd-01.aby.geforcenow.nvidiagrid.net/v2/session/sess-orphan");
        CHECK(hitUrls[1] == "DELETE https://latam-south.aby.geforcenow.nvidiagrid.net/v2/session/sess-orphan");
        net::setTestTransport({});
    }

    // 4) CloudMatch status 4/5 (PAUSED), 6 (RESUMING), 7 (FINISHED) + PUT action=2 RESUME claim
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-claim";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";
        cfg.languageCode = "pt_BR";
        cfg.keyboardLayout = "pt-BR";

        std::string capturedPutUrl;
        std::string capturedPutBody;
        int phase = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.method == "PUT") {
                capturedPutUrl = req.url;
                capturedPutBody = req.body;
                r.body = R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"sess-resume","status":2}})";
                return r;
            }
            if (phase == 0) {
                r.body = R"({"session":{"sessionId":"sess-resume","status":4}})";
            } else if (phase == 1) {
                r.body = R"({"session":{"sessionId":"sess-resume","status":5}})";
            } else if (phase == 2) {
                r.body = R"({"session":{"sessionId":"sess-resume","status":6}})";
            } else if (phase == 3) {
                r.body = R"({"session":{"sessionId":"sess-resume","status":7}})";
            } else {
                r.body = R"({"session":{"sessionId":"sess-resume","status":2,
                    "connectionInfo":[{"ip":"198.51.100.11","port":443,"usage":14,"appLevelProtocol":5,"resourcePath":"/nvst/"}]}})";
            }
            return r;
        });

        GfnSessionClient sess(cfg);
        sess.attachSession("sess-resume",
                           "https://npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net",
                           "https://latam-south.aby.geforcenow.nvidiagrid.net");
        std::string err;
        phase = 0;
        CHECK(sess.pollSessionStatus(err));
        CHECK(!sess.isReady() && !sess.isFailed() && sess.requiresResumeClaim());
        phase = 1;
        CHECK(sess.pollSessionStatus(err));
        CHECK(!sess.isReady() && !sess.isFailed() && sess.requiresResumeClaim());
        phase = 2;
        CHECK(sess.pollSessionStatus(err));
        CHECK(!sess.isReady() && !sess.isFailed() && !sess.requiresResumeClaim());
        phase = 3;
        CHECK(sess.pollSessionStatus(err));
        CHECK(!sess.isReady() && sess.isFailed());

        // Claim resume on paused/live seat sends PUT action=2 RESUME without monitor renegotiation
        CHECK(sess.claimResumeSession("103892770", err, "Balatro"));
        CHECK(capturedPutUrl ==
              "https://npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net/v2/session/sess-resume?keyboardLayout=pt-BR&languageCode=pt_BR");
        auto pj = json::parse(capturedPutBody);
        CHECK(pj && pj->isObject());
        CHECK((*pj)["action"].asInt() == 2);
        CHECK((*pj)["data"].str() == "RESUME");
        CHECK((*pj)["sessionRequestData"]["appId"].asInt() == 103892770);
        CHECK(!(*pj)["sessionRequestData"].has("clientRequestMonitorSettings"));
        CHECK(!sess.isReady());  // Must await fresh GET /v2/session/{sid}

        phase = 4;
        CHECK(sess.pollSessionStatus(err));
        CHECK(sess.isReady());
        sess.detachSession();
        net::setTestTransport({});
    }

    // 5) claimResumeSession treats SESSION_NOT_PAUSED (code 34) as success and falls back on 503
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-np";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";

        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.method + " " + req.url);
            net::Response r;
            if (req.url.find("npa-aby-mvd-02") != std::string::npos) {
                r.status = 503;
                r.body = R"({"errorMessage":"unavailable"})";
                return r;
            }
            r.status = 400;
            r.body = R"({"requestStatus":{"statusCode":34,"statusDescription":"SESSION_NOT_PAUSED"}})";
            return r;
        });

        GfnSessionClient sess(cfg);
        sess.attachSession("sess-live",
                           "https://npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net",
                           "https://latam-south.aby.geforcenow.nvidiagrid.net");
        std::string err;
        CHECK(sess.claimResumeSession("103892770", err, "Balatro"));
        CHECK(!sess.isReady());
        CHECK(hitUrls.size() == 2);
        CHECK(hitUrls[0].rfind("PUT https://npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net/v2/session/sess-live?", 0) == 0);
        CHECK(hitUrls[1].rfind("PUT https://latam-south.aby.geforcenow.nvidiagrid.net/v2/session/sess-live?", 0) == 0);
        sess.detachSession();
        net::setTestTransport({});
    }
}

static void testGfnGamepadBurstLimiterAndSeqWrap() {
    using namespace xc::stream;
    using D = GfnGamepadBurstLimiter::Decision;

    GfnGamepadBurstLimiter limiter;
    GamepadFrame f;
    f.index = 0;

    // First report is always an edge send.
    CHECK(limiter.evaluate(0, f, 1000) == D::SendEdge);

    // Steady neutral skips until idle keepalive (200 ms).
    CHECK(limiter.evaluate(0, f, 1004) == D::Skip);
    CHECK(limiter.evaluate(0, f, 1199) == D::Skip);
    CHECK(limiter.evaluate(0, f, 1200) == D::SendKeepalive);
    CHECK(limiter.evaluate(0, f, 1205) == D::Skip);

    // Moving right stick off-center is an edge (bypasses throttle), then continuous analog
    // deltas within < 16 ms are throttled and allowed at >= 16 ms.
    f.rightX = 0.25f;
    CHECK(limiter.evaluate(0, f, 1206) == D::SendEdge);
    f.rightX = 0.30f;
    CHECK(limiter.evaluate(0, f, 1210) == D::Throttle);
    CHECK(limiter.evaluate(0, f, 1221) == D::Throttle);
    CHECK(limiter.evaluate(0, f, 1222) == D::Send);
    f.rightX = 0.35f;
    CHECK(limiter.evaluate(0, f, 1230) == D::Throttle);

    // Sign flip bypasses throttle immediately and schedules a single reinforce 20 ms later.
    f.rightX = -0.20f;
    CHECK(limiter.evaluate(0, f, 1232) == D::SendEdge);
    CHECK(limiter.evaluate(0, f, 1251) == D::Skip);
    CHECK(limiter.evaluate(0, f, 1252) == D::SendReinforce);
    CHECK(limiter.evaluate(0, f, 1272) == D::Skip);
    CHECK(limiter.evaluate(0, f, 1301) == D::Skip);
    CHECK(limiter.evaluate(0, f, 1302) == D::SendKeepalive);  // 50 ms active keepalive

    // Return-to-neutral bypasses throttle immediately (even 2 ms after previous send).
    f.rightX = 0.0f;
    f.rightY = 0.0f;
    CHECK(limiter.evaluate(0, f, 1304) == D::SendEdge);
    // Single reinforce 20 ms later, then idle keepalive at 200 ms.
    CHECK(limiter.evaluate(0, f, 1323) == D::Skip);
    CHECK(limiter.evaluate(0, f, 1324) == D::SendReinforce);
    CHECK(limiter.evaluate(0, f, 1374) == D::Skip);
    CHECK(limiter.evaluate(0, f, 1524) == D::SendKeepalive);

    // Button press/release and trigger zero-crossing bypass throttle immediately.
    f.buttons = kA;
    CHECK(limiter.evaluate(0, f, 1526) == D::SendEdge);
    f.buttons = 0;
    CHECK(limiter.evaluate(0, f, 1528) == D::SendEdge);
    f.rightTrigger = 0.5f;
    CHECK(limiter.evaluate(0, f, 1530) == D::SendEdge);
    f.rightTrigger = 0.8f;
    CHECK(limiter.evaluate(0, f, 1534) == D::Throttle);
    f.rightTrigger = 0.0f;
    CHECK(limiter.evaluate(0, f, 1536) == D::SendEdge);

    // Invalid slot safely skipped.
    CHECK(limiter.evaluate(-1, f, 1600) == D::Skip);
    CHECK(limiter.evaluate(4, f, 1600) == D::Skip);

    // v3 0x26 sequence wrap: must never emit 0 (wraps 0xFFFF -> 1).
    GfnInputEncoder enc;
    const uint8_t v3Hs[] = {0x0e, 0x02, 0x03, 0x00};
    CHECK(enc.acceptHandshake(v3Hs, sizeof v3Hs));
    CHECK(enc.padSequence(0) == 1u);
    uint16_t lastSeq = 0;
    uint16_t nextAfterFFFF = 0;
    for (uint32_t i = 0; i < 65537u; ++i) {
        const auto pkt = enc.encodeGamepad(f, i * 1000ULL, true);
        CHECK(pkt.size() == 54);
        CHECK(pkt[9] == 0x26u && pkt[10] == 0u);
        const uint16_t seq = static_cast<uint16_t>((static_cast<uint16_t>(pkt[11]) << 8) | pkt[12]);
        CHECK(seq != 0u);
        if (lastSeq == 0xFFFFu) nextAfterFFFF = seq;
        lastSeq = seq;
    }
    CHECK(nextAfterFFFF == 1u);
}

static void testFpsPacer() {
    using xc::app::FpsPacer;

    // Unlimited always allows.
    FpsPacer p;
    for (uint64_t t = 0; t < 100000; t += 1000) {
        CHECK(p.allow(t, 0));
    }

    // 60 FPS input under 30 FPS limit allows exactly 30 of 60 frames.
    p.reset();
    int allowed60 = 0;
    for (int i = 0; i < 60; ++i) {
        const uint64_t t = static_cast<uint64_t>(i) * 16667ull;
        if (p.allow(t, 30)) ++allowed60;
    }
    CHECK(allowed60 == 30);

    // Native 30 FPS input with alternating jitter (late +12 ms, then early -12 ms)
    // must allow 100% of frames with zero false drops.
    p.reset();
    int allowed30 = 0;
    for (int i = 0; i < 30; ++i) {
        const uint64_t base = static_cast<uint64_t>(i) * 33333ull;
        const uint64_t t = (i % 2 == 1) ? (base + 12000ull) : base;
        if (p.allow(t, 30)) ++allowed30;
    }
    CHECK(allowed30 == 30);

    // Post-stall burst: first frame after a 500 ms stall is allowed, +2 ms burst frame is dropped.
    p.reset();
    CHECK(p.allow(0, 30));
    CHECK(p.allow(500000ull, 30));
    CHECK(!p.allow(502000ull, 30));
    CHECK(p.allow(533333ull, 30));
}

static void testAudioRtpTimeline() {
    using Action = app::AudioRtpTimeline::Action;
    app::AudioRtpTimeline tl;
    int32_t diff = 0;

    // First packet plays; in-order packets report exact diff.
    CHECK(tl.observe(1, 100000u, 960, &diff) == Action::Play);
    CHECK(tl.observe(1, 100960u, 960, &diff) == Action::Play);
    CHECK(diff == 960);

    // Duplicate and small out-of-order packets skip.
    CHECK(tl.observe(1, 100960u, 960, &diff) == Action::Skip);
    CHECK(diff == 0);
    CHECK(tl.observe(1, 100000u, 960, &diff) == Action::Skip);
    CHECK(diff == -960);

    // New WebRTC session epoch with a completely different / backward RTP timestamp resyncs immediately.
    CHECK(tl.observe(2, 0x10000000u, 960, &diff) == Action::Resync);
    CHECK(tl.observe(2, 0x100003C0u, 960, &diff) == Action::Play);
    CHECK(diff == 960);

    // Same-epoch huge backward jump (> 50 frames) resyncs instead of permanently muting.
    CHECK(tl.observe(2, 0x100003C0u - 96000u, 960, &diff) == Action::Resync);
    CHECK(tl.observe(2, 0x100003C0u - 96000u + 960u, 960, &diff) == Action::Play);
    CHECK(diff == 960);

    // Five consecutive backward/duplicate packets in the same epoch also trigger Resync.
    tl.reset();
    CHECK(tl.observe(3, 50000u, 960, &diff) == Action::Play);
    for (int i = 0; i < 4; ++i) {
        CHECK(tl.observe(3, 49040u, 960, &diff) == Action::Skip);
    }
    CHECK(tl.observe(3, 49040u, 960, &diff) == Action::Resync);
}

static void testTwccFeedbackGeneration() {
    using namespace xc::stream;

    // 1. parseTwccExtIdForMedia parses video (requiring rtcp-fb) and audio (optional rtcp-fb),
    //    supports direction suffix and 2-byte extmap IDs, and rejects non-TWCC SDPs.
    const std::string gfnSdp =
        "v=0\r\n"
        "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
        "a=extmap:3/sendonly http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
        "a=rtpmap:111 opus/48000/2\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
        "a=extmap:5 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
        "a=rtpmap:96 H264/90000\r\n"
        "a=rtcp-fb:96 transport-cc\r\n";
    CHECK(parseTwccExtIdForMedia(gfnSdp, "video", true) == 5);
    CHECK(parseTwccExtIdForMedia(gfnSdp, "audio", false) == 3);
    CHECK(parseTwccExtIdForMedia(gfnSdp, "audio", true) == 0);

    const std::string xcloudSdp =
        "v=0\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 102\r\n"
        "a=extmap:5 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
        "a=rtcp-fb:102 goog-remb\r\n";
    CHECK(parseTwccExtIdForMedia(xcloudSdp, "video", true) == 0);
    CHECK(parseTwccExtIdForMedia(xcloudSdp, "video", false) == 5);

    // 2-byte extmap ID (> 14)
    const std::string twoByteSdp =
        "v=0\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
        "a=extmap:20 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
        "a=rtcp-fb:96 transport-cc\r\n";
    CHECK(parseTwccExtIdForMedia(twoByteSdp, "video", true) == 20);

    // 2. extractTwccSeq supports RFC 5285 1-byte (0xBEDE) with padding & CSRC, and 2-byte (0x1000).
    auto makeRtp1Byte = [](uint8_t pt, uint16_t rtpSeq, uint32_t ssrc, uint8_t extId, uint16_t twccSeq,
                           bool withCsrc = false) {
        std::vector<uint8_t> pkt(12 + (withCsrc ? 4 : 0), 0);
        pkt[0] = static_cast<uint8_t>(0x90u | (withCsrc ? 1u : 0u));  // V=2, X=1
        pkt[1] = pt;
        pkt[2] = static_cast<uint8_t>(rtpSeq >> 8);
        pkt[3] = static_cast<uint8_t>(rtpSeq & 0xFF);
        pkt[8] = static_cast<uint8_t>(ssrc >> 24);
        pkt[9] = static_cast<uint8_t>(ssrc >> 16);
        pkt[10] = static_cast<uint8_t>(ssrc >> 8);
        pkt[11] = static_cast<uint8_t>(ssrc & 0xFF);
        // Extension header: 0xBEDE, length = 2 words (8 bytes)
        pkt.insert(pkt.end(), {0xBE, 0xDE, 0x00, 0x02});
        pkt.push_back(0x00);  // padding byte
        pkt.push_back(static_cast<uint8_t>((extId << 4) | 0x01u));  // len = 2 bytes
        pkt.push_back(static_cast<uint8_t>(twccSeq >> 8));
        pkt.push_back(static_cast<uint8_t>(twccSeq & 0xFF));
        pkt.insert(pkt.end(), {0x00, 0x00, 0x00, 0x00});  // trailing padding
        pkt.push_back(0x80);  // dummy payload
        return pkt;
    };
    auto makeRtp2Byte = [](uint8_t extId, uint16_t twccSeq) {
        std::vector<uint8_t> pkt(12, 0);
        pkt[0] = 0x90u;
        pkt[1] = 96;
        pkt.insert(pkt.end(), {0x10, 0x00, 0x00, 0x01});  // 2-byte header, 1 word
        pkt.push_back(extId);
        pkt.push_back(0x02);
        pkt.push_back(static_cast<uint8_t>(twccSeq >> 8));
        pkt.push_back(static_cast<uint8_t>(twccSeq & 0xFF));
        return pkt;
    };

    uint16_t seqOut = 0;
    const auto p1 = makeRtp1Byte(96, 1, 0x11223344u, 5, 0xABCDu, true);
    CHECK(extractTwccSeq(p1.data(), p1.size(), 5, seqOut));
    CHECK(seqOut == 0xABCDu);
    CHECK(!extractTwccSeq(p1.data(), p1.size(), 6, seqOut));

    const auto p2 = makeRtp2Byte(20, 0x1234u);
    CHECK(extractTwccSeq(p2.data(), p2.size(), 20, seqOut));
    CHECK(seqOut == 0x1234u);

    // 3. TwccTracker handles gaps, negative (out-of-order) deltas, and 16-bit wraparound.
    {
        TwccTracker tracker;
        tracker.recordPacket(65534, 1000000, 0xCAFEBABEu);
        // 65535 intentionally missing (gap)
        tracker.recordPacket(1, 1004000, 0xCAFEBABEu);  // out-of-order arrives before 0
        tracker.recordPacket(0, 1002000, 0xCAFEBABEu);  // negative delta relative to 1
        auto fb = tracker.buildFeedbackPacket(1060000, 0xCAFEBABEu, /*force=*/true);
        CHECK(!fb.empty());
        CHECK(fb.size() % 4 == 0);
        CHECK((fb[0] >> 6) == 2);       // V=2
        CHECK((fb[0] & 0x1Fu) == 15);   // FMT=15
        CHECK(fb[1] == 205);            // PT=RTPFB
        const uint16_t lenWords = static_cast<uint16_t>((fb[2] << 8) | fb[3]);
        CHECK(static_cast<size_t>(lenWords + 1) * 4 == fb.size());
        const uint32_t mediaSsrc = (uint32_t(fb[8]) << 24) | (uint32_t(fb[9]) << 16) |
                                   (uint32_t(fb[10]) << 8) | fb[11];
        CHECK(mediaSsrc == 0xCAFEBABEu);
        const uint16_t baseSeq = static_cast<uint16_t>((fb[12] << 8) | fb[13]);
        const uint16_t statusCount = static_cast<uint16_t>((fb[14] << 8) | fb[15]);
        CHECK(baseSeq == 65534);
        CHECK(statusCount == 4);
        CHECK(fb[19] == 0);  // fbPktCount starts at 0
        // Status vector chunk: T=1,S=1 (0xC000) | 65534=1, 65535=0, 0=1, 1=1
        const uint16_t chunk = static_cast<uint16_t>((fb[20] << 8) | fb[21]);
        CHECK((chunk & 0xC000u) == 0xC000u);
        CHECK(((chunk >> 12) & 0x03u) == 1u);
        CHECK(((chunk >> 10) & 0x03u) == 0u);
        CHECK(((chunk >> 8) & 0x03u) == 1u);
        CHECK(((chunk >> 6) & 0x03u) == 1u);

        // Second packet increments fbPktCount and starts at seq 2.
        tracker.recordPacket(2, 1120000, 0xCAFEBABEu);
        auto fb2 = tracker.buildFeedbackPacket(1120000, 0xCAFEBABEu, /*force=*/true);
        CHECK(!fb2.empty());
        CHECK(static_cast<uint16_t>((fb2[12] << 8) | fb2[13]) == 2);
        CHECK(fb2[19] == 1);
    }

    // 4. Shared TwccTracker across video + audio RtcpReporters emits TWCC (PT=205)
    //    without suppressing RTX/audio packets, and suppresses unsolicited REMB (PT=206)
    //    while still emitting RFC 3550 RR (PT=201).
    {
        auto tracker = std::make_shared<TwccTracker>();
        RtcpReporter videoRep(90000, 20000000u);
        RtcpReporter audioRep(48000, 0u);
        videoRep.setPrimaryFilter(0x1111u, uint8_t(96));
        videoRep.setTwcc(tracker, 5, /*emitFeedback=*/true);
        audioRep.setTwcc(tracker, 3, /*emitFeedback=*/false);

        std::vector<std::vector<uint8_t>> sent;
        auto sink = [&](rtc::message_ptr m) {
            const auto* p = reinterpret_cast<const uint8_t*>(m->data());
            sent.emplace_back(p, p + m->size());
        };

        auto audioPkt = makeRtp1Byte(111, 1, 0x2222u, 3, 10);
        auto videoPrimary = makeRtp1Byte(96, 1, 0x1111u, 5, 11);
        auto videoRtx = makeRtp1Byte(97, 500, 0x3333u, 5, 12);

        auto toMsg = [](const std::vector<uint8_t>& v) {
            auto* p = reinterpret_cast<const std::byte*>(v.data());
            return rtc::make_message(p, p + v.size(), rtc::Message::Binary);
        };
        rtc::message_vector amv{toMsg(audioPkt)};
        audioRep.incoming(amv, sink);
        rtc::message_vector vmv{toMsg(videoPrimary), toMsg(videoRtx)};
        videoRep.incoming(vmv, sink);

        bool sawTwcc = false;
        bool sawRemb = false;
        for (const auto& pkt : sent) {
            if (pkt.size() >= 20 && pkt[1] == 205 && (pkt[0] & 0x1Fu) == 15) {
                sawTwcc = true;
                CHECK(static_cast<uint16_t>((pkt[12] << 8) | pkt[13]) == 10);
                CHECK(static_cast<uint16_t>((pkt[14] << 8) | pkt[15]) == 3);
            }
            if (pkt.size() >= 12 && pkt[1] == 206) {
                sawRemb = true;
            }
        }
        CHECK(sawTwcc);
        CHECK(!sawRemb);
    }
}

static void testGfnDiscoverActiveSessions() {
    using namespace xc::gfn;

    // 1) Real ABYA GET /v2/session schema: active session, numeric appId, trusted controlBase,
    //    terminated/failed sessions filtered out, untrusted controlBase sanitized to empty.
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-disc-1";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";
        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.method + " " + req.url);
            net::Response r;
            r.status = 200;
            r.body = R"({
                "requestStatus": {"statusCode": 1, "serverId": "NPA-ABY-MVD-01"},
                "sessions": [
                    {
                        "sessionId": "sid-active-1",
                        "status": 3,
                        "sessionControlInfo": {"ip": "npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net", "port": 443},
                        "seatSetupInfo": {"queuePosition": 0, "seatSetupEta": 0, "seatSetupStep": 4},
                        "sessionRequestData": {"appId": 102427311, "internalTitle": "PAYDAY 3"}
                    },
                    {
                        "sessionId": "sid-queued-evil",
                        "status": 1,
                        "sessionControlInfo": {"ip": "evil.example.com", "port": 443},
                        "seatSetupInfo": {"queuePosition": 42},
                        "sessionRequestData": {"appId": 999999}
                    },
                    {
                        "sessionId": "sid-dead-num",
                        "status": 7,
                        "sessionRequestData": {"appId": 111111}
                    },
                    {
                        "sessionId": "sid-dead-str",
                        "status": "TERMINATED",
                        "sessionRequestData": {"appId": 222222}
                    }
                ]
            })";
            return r;
        });

        GfnSessionClient client(cfg);
        std::vector<DiscoveredGfnSession> found;
        std::string err;
        CHECK(client.discoverActiveSessions(found, err));
        CHECK(hitUrls.size() == 1);
        CHECK(hitUrls[0] == "GET https://latam-south.aby.geforcenow.nvidiagrid.net/v2/session");
        CHECK(found.size() == 2);
        CHECK(found[0].sessionId == "sid-active-1");
        CHECK(found[0].appId == "102427311");
        CHECK(found[0].title == "PAYDAY 3");
        CHECK(found[0].status == 3);
        CHECK(found[0].ready);
        CHECK(found[0].queuePosition == 0);
        CHECK(found[0].controlBase == "https://npa-aby-mvd-02.aby.geforcenow.nvidiagrid.net");
        CHECK(found[0].regionalBase == "https://latam-south.aby.geforcenow.nvidiagrid.net");

        CHECK(found[1].sessionId == "sid-queued-evil");
        CHECK(found[1].appId == "999999");
        CHECK(found[1].status == 1);
        CHECK(!found[1].ready);
        CHECK(found[1].queuePosition == 42);
        CHECK(found[1].controlBase.empty());  // untrusted host rejected
        net::setTestTransport({});
    }

    // 2) Empty sessions array returns true with empty vector.
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-disc-empty";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";
        net::setTestTransport([](const net::Request&) {
            net::Response r;
            r.status = 200;
            r.body = R"({"requestStatus":{"statusCode":1},"sessions":[]})";
            return r;
        });
        GfnSessionClient client(cfg);
        std::vector<DiscoveredGfnSession> found;
        std::string err;
        CHECK(client.discoverActiveSessions(found, err));
        CHECK(found.empty());
        net::setTestTransport({});
    }

    // 3) 401 returns false immediately with lastStatus() == 401 (no fallback).
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-disc-401";
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";
        int calls = 0;
        net::setTestTransport([&](const net::Request&) {
            ++calls;
            net::Response r;
            r.status = 401;
            r.body = R"({"errorMessage":"unauthorized"})";
            return r;
        });
        GfnSessionClient client(cfg);
        std::vector<DiscoveredGfnSession> found;
        std::string err;
        CHECK(!client.discoverActiveSessions(found, err));
        CHECK(client.lastStatus() == 401);
        CHECK(calls == 1);
        net::setTestTransport({});
    }

    // 4) 503 on partner primary falls back to next candidate host.
    {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-disc-503";
        cfg.streamingBaseUrl = "https://prod.aby.geforcenow.nvidiagrid.net";
        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.url);
            net::Response r;
            if (hitUrls.size() == 1) {
                r.status = 503;
                r.body = R"({"errorMessage":"unavailable"})";
            } else {
                r.status = 200;
                r.body = R"({"requestStatus":{"statusCode":1},"sessions":[
                    {"sessionId":"sid-fb","status":4,"sessionRequestData":{"appId":"55555"}}
                ]})";
            }
            return r;
        });
        GfnSessionClient client(cfg);
        std::vector<DiscoveredGfnSession> found;
        std::string err;
        CHECK(client.discoverActiveSessions(found, err));
        CHECK(hitUrls.size() == 2);
        CHECK(found.size() == 1);
        CHECK(found[0].sessionId == "sid-fb");
        CHECK(found[0].status == 4);
        CHECK(!found[0].ready);
        net::setTestTransport({});
    }

    // 5) 4AF1201B error code recognized as session limit exceeded.
    CHECK(isGfnSessionLimitExceededError("HTTP 403: SESSION_LIMIT_EXCEEDED_STATUS 4AF1201B"));
    CHECK(isGfnSessionLimitExceededError("HTTP 403: 4AF1201B"));
}

static void testTwccLargeGapBurstLoss() {
    using namespace xc::stream;

    TwccTracker tracker;
    // Initial healthy burst (seqs 0..10)
    for (uint16_t s = 0; s <= 10; ++s) {
        tracker.recordPacket(s, 1000000ULL + s * 1000ULL, 0x2222u);
    }
    auto fb1 = tracker.buildFeedbackPacket(1060000ULL, 0x2222u, /*force=*/true);
    CHECK(!fb1.empty());
    CHECK(static_cast<uint16_t>((fb1[12] << 8) | fb1[13]) == 0);
    CHECK(static_cast<uint16_t>((fb1[14] << 8) | fb1[15]) == 11);

    // Simulate a 400-packet Wi-Fi stall/burst loss (next packet is 411..425)
    for (uint16_t s = 411; s <= 425; ++s) {
        tracker.recordPacket(s, 1400000ULL + (s - 411) * 1000ULL, 0x2222u);
    }
    // Must immediately emit a valid TWCC feedback packet covering the gap tail + received packets
    auto fb2 = tracker.buildFeedbackPacket(1460000ULL, 0x2222u, /*force=*/true);
    CHECK(!fb2.empty());
    CHECK(fb2.size() % 4 == 0);
    CHECK(fb2[1] == 205);
    CHECK((fb2[0] & 0x1Fu) == 15);
    const uint16_t base2 = static_cast<uint16_t>((fb2[12] << 8) | fb2[13]);
    const uint16_t count2 = static_cast<uint16_t>((fb2[14] << 8) | fb2[15]);
    // Should jump ahead to 411 - 64 = 347 so both leading loss and 411..425 are reported
    CHECK(base2 == 347);
    CHECK(count2 == 79);
    CHECK(fb2[19] == 1);

    // Subsequent packets continue emitting feedback cleanly with accurate unreported count
    for (uint16_t s = 426; s <= 500; ++s) {
        tracker.recordPacket(s, 1500000ULL + (s - 426) * 500ULL, 0x2222u);
    }
    auto fb3 = tracker.buildFeedbackPacket(1560000ULL, 0x2222u, /*force=*/false);
    CHECK(!fb3.empty());
    CHECK(static_cast<uint16_t>((fb3[12] << 8) | fb3[13]) == 426);
    CHECK(fb3[19] == 2);
}

static void testGfnSessionTakenOverDetection() {
    using namespace xc::gfn;

    auto makeClient = [](const std::string& deviceId) {
        GfnSessionConfig cfg;
        cfg.accessToken = "tok-takeover";
        cfg.deviceId = deviceId;
        cfg.streamingBaseUrl = "https://latam-south.aby.geforcenow.nvidiagrid.net";
        return GfnSessionClient(cfg);
    };

    // 1) Normal pause (status=4, same deviceHashId, same mediaPort) -> false
    {
        net::setTestTransport([](const net::Request&) {
            net::Response r;
            r.status = 200;
            r.body = R"({"session":{"sessionId":"sid-t1","status":4,
                "connectionInfo":[{"ip":"198.51.100.10","port":11022,"usage":2}],
                "sessionRequestData":{"deviceHashId":"dev-A"}}})";
            return r;
        });
        auto c = makeClient("dev-A");
        c.attachSession("sid-t1", "", "https://latam-south.aby.geforcenow.nvidiagrid.net");
        std::string err;
        CHECK(c.pollSessionStatus(err));
        CHECK(c.mediaPort() == 11022);
        CHECK(c.remoteDeviceId() == "dev-A");
        CHECK(!c.isTakenOverByOtherDevice(11022));
        c.detachSession();
        CHECK(c.remoteDeviceId().empty());
        net::setTestTransport({});
    }

    // 2) Different deviceHashId + status=3 -> true
    {
        net::setTestTransport([](const net::Request&) {
            net::Response r;
            r.status = 200;
            r.body = R"({"session":{"sessionId":"sid-t2","status":3,
                "connectionInfo":[{"ip":"198.51.100.10","port":11022,"usage":2}],
                "sessionRequestData":{"deviceHashId":"dev-B"}}})";
            return r;
        });
        auto c = makeClient("dev-A");
        c.attachSession("sid-t2", "", "https://latam-south.aby.geforcenow.nvidiagrid.net");
        std::string err;
        CHECK(c.pollSessionStatus(err));
        CHECK(c.isTakenOverByOtherDevice(11022));
        c.detachSession();
        net::setTestTransport({});
    }

    // 3) Same deviceHashId + changed mediaPort (11022 -> 13150) + status=6/3 -> true
    for (int st : {6, 3}) {
        net::setTestTransport([st](const net::Request&) {
            net::Response r;
            r.status = 200;
            r.body = "{\"session\":{\"sessionId\":\"sid-t3\",\"status\":" + std::to_string(st) +
                     R"(,"connectionInfo":[{"ip":"198.51.100.10","port":13150,"usage":2}],
                        "sessionRequestData":{"deviceHashId":"dev-A"}}})";
            return r;
        });
        auto c = makeClient("dev-A");
        c.attachSession("sid-t3", "", "https://latam-south.aby.geforcenow.nvidiagrid.net");
        std::string err;
        CHECK(c.pollSessionStatus(err));
        CHECK(c.mediaPort() == 13150);
        CHECK(c.isTakenOverByOtherDevice(11022));
        c.detachSession();
        net::setTestTransport({});
    }

    // 4) Terminated (status=7) -> false even if deviceHashId and mediaPort differ
    {
        net::setTestTransport([](const net::Request&) {
            net::Response r;
            r.status = 200;
            r.body = R"({"session":{"sessionId":"sid-t4","status":7,
                "connectionInfo":[{"ip":"198.51.100.10","port":13150,"usage":2}],
                "sessionRequestData":{"deviceHashId":"dev-B"}}})";
            return r;
        });
        auto c = makeClient("dev-A");
        c.attachSession("sid-t4", "", "https://latam-south.aby.geforcenow.nvidiagrid.net");
        std::string err;
        CHECK(c.pollSessionStatus(err));
        CHECK(!c.isTakenOverByOtherDevice(11022));
        c.detachSession();
        net::setTestTransport({});
    }
}

void runStreamTests() {
    testInputPacket();
    testTeredo();
    testHostPacer();
    testH264LossWaitFollowsRtt();
    testH264Resync();
    testH264PaddingPacket();
    testMouseKeyboardReports();
    testMilestone5TransmissionQualityAndStreamReload();
    testMicMuteStateTransitions();
    testNetworkHoldAnd21FrameBurstStress();
    testIssue767NonBlockingRttAndTeardown();
    testWebSocketClient();
    testGfnControl();
    testGfnInputEncoder();
    testGfnSessionClient();
    testGfnAnswerSdpPatchAndNvstV3Rumble();
    testServerOfferWebRtcAndIStreamSignaling();
    testXCloud4StreamQualityAndRepair();
    testHevcReceiverAndGfnBitstreamFormat();
    testResolutionTwoStageUpshiftAndRembRecovery();
    testR1ResolutionUpshiftStateAndBitrate();
    testR2Issue937GfnRepairAndReceiverHardening();
    testLote1NetworkGfnAndWatchdog();
    testIssue956H264ReceiverCapsAndOom();
    testIssue950GfnKeepaliveTlsCloseVsBye();
    testGfnSessionPersistenceAndResume();
    testGfnGamepadBurstLimiterAndSeqWrap();
    testFpsPacer();
    testAudioRtpTimeline();
    testTwccFeedbackGeneration();
    testGfnDiscoverActiveSessions();
    testTwccLargeGapBurstLoss();
    testGfnSessionTakenOverDetection();
}
