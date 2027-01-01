// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Plays a provisioned xCloud session on the console: WebRTC session, H.264
// decode thread drawing to the screen, Opus to the audio output, and the
// DualSense state forwarded as an Xbox controller.
#pragma once

#include "input/controller.h"
#include "input/kbm.h"
#include "stream/stream_session.h"
#include "stream/stream_transport.h"
#include "xcloud/gssv.h"

#include <functional>
#include <cstddef>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace xc::media {
class AudioQueue;
}

namespace xc::app {

#ifdef __APPLE__
// Last presentation on the video thread, used during the macOS launch transition.
extern std::atomic<uint64_t> g_lastVideoPresentMs;
#endif

struct AudioLatency {
    uint64_t nextMs = 0, calmSinceMs = 0;
    int targetMs = 40;
    int packetMs = 20;
    bool warm = false;  // past the first 3 s, while the queue fills
    size_t lows[5] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};  // each second's lowest
    size_t lowNext = 0;
    // A network hold: no packet for longer than any target, then all of them at once (a Wi-Fi
    // link holding them). Its dry grains say nothing about the jitter, so until holdUntilMs they
    // don't raise the target, and what the burst left queued past the target is cut at once.
    // `holdAware` false: as before 2026-11-13 (A/B, netdiag's abaudio=).
    bool holdAware = true;
    uint64_t holdUntilMs = 0, holds = 0;
    static constexpr uint64_t kHoldMs = 120;  // a gap this long between packets is one
    void noteHold(uint64_t now, uint64_t gapMs);
    void setPacketMs(int ms);
    int minTargetMs() const;
    int maxTargetMs() const;
    void reset();
    void update(uint64_t now, media::AudioQueue* queue = nullptr);
};

// Drift-free presentation frame pacer for fpsLimit: tolerates single-frame
// Wi-Fi arrival jitter (+/-25% of interval) without falsely dropping frames
// from a native 30/60 FPS stream while still capping higher-rate sources.
struct FpsPacer {
    int activeLimit = 0;
    uint64_t nextSlotUs = 0;

    void reset() {
        activeLimit = 0;
        nextSlotUs = 0;
    }

    bool allow(uint64_t nowUs, int limit) {
        if (limit <= 0) {
            reset();
            return true;
        }
        const uint64_t intervalUs = 1000000ull / static_cast<uint32_t>(limit);
        const uint64_t slackUs = intervalUs / 4;
        if (limit != activeLimit || nextSlotUs == 0) {
            activeLimit = limit;
            nextSlotUs = nowUs + intervalUs;
            return true;
        }
        if (nowUs + slackUs < nextSlotUs) {
            return false;
        }
        uint64_t next = nextSlotUs + intervalUs;
        if (next < nowUs || next > nowUs + intervalUs + slackUs) {
            next = nowUs + intervalUs;
        }
        nextSlotUs = next;
        return true;
    }
};

// Tracks the incoming audio RTP timestamp timeline per WebRTC session epoch.
// Prevents permanent mute after silent WebRTC reconnects (resolution upshift)
// or server-side RTP timestamp jumps/wraps.
struct AudioRtpTimeline {
    enum class Action { Play, Skip, Resync };

    uint64_t epoch = 0;
    bool haveLast = false;
    uint32_t lastTs = 0;
    int consecutiveBackward = 0;

    void reset() {
        epoch = 0;
        haveLast = false;
        lastTs = 0;
        consecutiveBackward = 0;
    }

    Action observe(uint64_t pktEpoch, uint32_t rtpTs, uint32_t frameSamples, int32_t* outDiff = nullptr) {
        if (outDiff) *outDiff = 0;
        if (!haveLast || pktEpoch != epoch) {
            const bool changed = haveLast && pktEpoch != epoch;
            epoch = pktEpoch;
            haveLast = true;
            lastTs = rtpTs;
            consecutiveBackward = 0;
            return changed ? Action::Resync : Action::Play;
        }
        const int32_t diff = static_cast<int32_t>(rtpTs - lastTs);
        if (outDiff) *outDiff = diff;
        if (diff <= 0) {
            const int32_t backwardJumpLimit = -static_cast<int32_t>(std::max<uint32_t>(frameSamples, 480u) * 50u);
            if (diff < backwardJumpLimit || ++consecutiveBackward >= 5) {
                lastTs = rtpTs;
                consecutiveBackward = 0;
                return Action::Resync;
            }
            return Action::Skip;
        }
        consecutiveBackward = 0;
        lastTs = rtpTs;
        return Action::Play;
    }
};

class StreamPlayer {
public:
    explicit StreamPlayer(stream::IStreamSignaling& signaling);
    explicit StreamPlayer(xcloud::GssvClient& gssv);
    ~StreamPlayer();

    // Blocking: connects the stream and starts playback.
    bool start(std::string& err);
    bool running() const;
    void setOutputEnabled(bool enabled);
    bool hasDecodedVideo() const;
    std::string endReason() const;
    stream::SessionEndCause endCause() const;
    // From the input thread, once per polled pad state; `index` 0..3 is the
    // controller's slot (input::pollPad).
    void sendInput(const input::ControllerState& pad, int index = 0);
    // USB mouse and keyboard (input/kbm.h), for the games that take them.
    void sendKbm(const input::KbmInput& in);
    // Absolute pointer coordinates (e.g. GFN touch-as-pointer / Magic Remote).
    void sendMouseAbsolute(int x, int y, int width, int height);
    // True when GFN cursor_channel reported a visible remote cursor (e.g. launcher login).
    bool remoteCursorVisible() const;
    // Last decoded stream dimensions (0, 0 before first frame).
    void videoSize(int& width, int& height) const;
    // False while another window has the focus on the cloud console (the
    // account picker, a publisher's page).
    bool titleFocused() const;
    bool titleFocusConfirmed() const;
    // Touch input announced on or off (off at the start).
    void setTouchEnabled(bool on);
    // Controllers 1..3 coming and going (0 is there from the start).
    void setPadConnected(int index, bool connected);
    // The game's requests for text, oldest first (main thread): false when
    // none. Each one is answered once with answerTextInput() (accepted false
    // = cancelled); textInputWithdrawn() turns true when the game gave up
    // waiting, and the answer is then dropped.
    bool takeTextInput(stream::TextInputRequest& out);
    bool textInputWithdrawn(const std::string& id);
    void answerTextInput(const std::string& id, bool accepted, const std::string& text);
    // A new key frame (a clean picture), as after packet loss.
    void requestKeyframe();
    // How many times the stream reconnected after losing the connection (a
    // new session: controllers 1..3 must be announced again).
    uint32_t reconnects() const;
    // Triggers a seamless WebRTC/ICE session reconnection via reconnect() without leaving the game.
    void requestReconnect();
    bool isReconnecting() const;
    // Test hook: drops the connection as a network outage would.
    void simulateDrop();
    // Another stream tier mid-session: "720", "720HQ", "1080", "1080HQ", "1440".
    void requestResolution(const std::string& alias);
    struct ResolutionSwitchStatus {
        bool active = false;
        bool completed = false;
        bool reloading = false;
        bool waitingServer = false;
        float progress = 0.0f;       // 0.0..1.0
        std::string targetAlias;     // "720", "1080", "1080HQ", "1440"
    };
    ResolutionSwitchStatus resolutionSwitchStatus() const;
    static bool needsSilentHqReconnect(const std::string& requestedAlias, bool plainTierPinned,
                                       bool isHome, bool supportsReconnect);
    // Two-stage upshift policy: while live video is <= 720p on cloud xCloud,
    // requesting 1080HQ/1440 first requests plain "1080" and defers the target
    // tier in `pendingTier` until 1080p frames actually arrive.
    static std::string stageResolutionUpshift(int currentHeight, const std::string& requestedAlias,
                                              bool isHome, std::string& pendingTier);
    // Media stall watchdog decision for StreamPlayer::tick (pure, unit-tested).
    // - supportsReconnect=true (Xbox): reconnect after 3s (15s while audio is alive).
    // - supportsReconnect=false (GFN): proactively request keyframes during stalls,
    //   then cleanly end the stream if media stays dead past the watchdog limit.
    enum class MediaWatchdogAction { None, RequestKeyframe, Reconnect, EndStream };
    static MediaWatchdogAction evaluateMediaWatchdog(bool supportsReconnect, bool audioAlive,
                                                     uint64_t totalPackets, int silentTicks);
    // Keepalives etc.; about once a second from the thread owning `gssv`.
    void tick(const std::function<void(const char*)>& checkpoint = {});
    void stop();
    // Appends every received access unit to `path` for `seconds` (diagnostics).
    void dumpVideo(const std::string& path, int seconds);
    // Writes the next decoded picture, half size, as a binary PPM.
    void requestSnapshot(const std::string& path);
    // The game's picture as it arrives, to <dataDir>/rec.h264 (+ rec.idx: each frame's time), for
    // `seconds` or until stopRecording(): for diagnosis, asked for with rec.req (worker_stream).
    bool startRecording(int seconds);
    void stopRecording();
    bool recordingExpired() const;
    // Measurements: the next picture drawn with each look, crops saved (autoplay "imgtest").
    void requestImageTest();
    // Voice chat / microphone controls
    // Measurements only (autoplay "legacy"): the stream as it was tuned
    // before 2026-11-04, to compare against. Before start().
    void setLegacyTuning(bool on);
    // The screen shows this stream at 119.88 Hz: a couple of frames that
    // came at once are shown instead of skipped (a refresh drains them).
    void setHighRefreshOutput(bool on);
    // Measurements only (autoplay "abcycle"): the hardware or the software
    // decoder from the next frame on, while streaming.
    void switchDecoder(bool hardware);
    // Measurements only (autoplay "bench", the file mark.req): logs the
    // window since the last mark (every frame's decode, draw and on-screen
    // times as percentiles; the counters' increase) and starts a new one.
    void markBenchWindow(const std::string& name);
    // Measurements only (autoplay "bench", hwcfg.req): the hardware decoder
    // made again from the next frame, with media::HwDecoder::tuning().
    void recreateHwDecoder();
    // Measurements only (autoplay "tierseq="): StreamOptions::tierSequence. Before start().
    void setTierSequence(const std::string& seq);
    // Measurements only (autoplay "bench", gyro.req): how far the picture moved
    // from each frame to the next (the camera's turn), for `seconds`; then
    // motionTake() gives the samples once.
    struct MotionSample {
        uint64_t us;      // platform::nowUs() when the frame was presented
        float dx, dy;     // picture pixels, sub-pixel; + = the content moved right / down
        float fitX, fitY; // best match error / mean error (0 = certain, 1 = no match)
        float stickX, stickY;  // the sweep's right stick then (setMotionStick)
    };
    void startMotionRecording(int seconds);
    bool motionTake(std::vector<MotionSample>& out);
    using MotionStick = bool (*)(uint64_t nowUs, float& x, float& y);
    void setMotionStick(MotionStick fn);
    // Each picture shown, its luma plane, on the video thread (gyro aiming's
    // calibration keeps small copies). Empty: none. Returns once no call is running.
    using FrameTap = std::function<void(const uint8_t* luma, int stride, int width, int height, uint64_t us)>;
    void setFrameTap(FrameTap tap);
    // Measurements: with the samples, each frame's column averages (576 floats)
    // and a 128x72 luma thumbnail, to study the meter itself. Taken once.
    void setMotionRawDump(bool on);
    bool motionRawTake(std::string& out);
    void setMicEnabled(bool enabled);
    bool micEnabled() const;
    void setMicMuted(bool muted);
    bool micMuted() const;
    bool isMicHardwareMuted() const;
    void setMicGain(float gain);
    float micGain() const;
    float micLevel() const;

    struct Stats {
        uint64_t videoFrames = 0, decodedFrames = 0, droppedFrames = 0, audioPackets = 0;
        uint64_t decodeFailures = 0, queueResets = 0, keyframeRequests = 0, queued = 0;
        // RTP: packets lost, recovered by NACK, frames the jitter buffer dropped.
        uint64_t rtpPackets = 0, rtpLost = 0, rtpRecovered = 0, rtpNacks = 0, rtpDroppedFrames = 0;
        uint64_t rtpGapMs = 0, rtpBurst = 0, rtpLateMs = 0;  // VideoReceiveStats::maxGapMs..., this interval
        uint64_t rtpHolds = 0, rtpHoldMs = 0;  // VideoReceiveStats::holds (this session), holdMs (this interval)
        uint64_t rtpKbps = 0, rembKbps = 0, vibrations = 0;
        uint64_t lateFrames = 0;  // decoded, not drawn: both flips still queued
        int rttMs = -1;  // to the stream server
        int width = 0, height = 0;  // of the last decoded picture
        // Since the previous stats() call (so call it from one place only).
        uint64_t decodeAvgUs = 0, decodeMaxUs = 0, drawAvgUs = 0, drawMaxUs = 0;
        // Network arrival to on the screen (GPU path), since the last call.
        uint64_t displayAvgUs = 0, displayMaxUs = 0;
        uint64_t glassAvgUs = 0, glassMaxUs = 0;  // from the frame's first packet to the screen
        // The pictures' average quantiser since the last call (lower: finer); -1 none.
        double qpAvg = -1;
        bool isHwDecode = false;
    };
    // Optional watchdog checkpoint before each potentially blocking read.
    Stats stats(const std::function<void(const char*)>& checkpoint = {}) const;
    // Before start(): H.264 decoder threads (more than 1 = frame threading).
    void setDecodeThreads(int threads);
    // Before start(): the video bitrate offered to the server, in Mbps (0: the tier's).
    void setMaxBitrate(int mbps);
    // Before start(): media-level SDP `b=AS:<kbps>` cap for xCloud client-offer streams (0: omit).
    void setSdpVideoBitrateKbps(uint32_t kbps);
    // Test: hold back this percentage of the video packets (see H264Receiver).
    void setSimulatedLoss(int percent);
    // Before start(): also run every frame through the PS5's hardware
    // decoder and log how it does (the picture still comes from FFmpeg).
    void setHwDecodeProbe(bool on);
    // Before start(): prefer hardware video decoding (libSceVideodec2 on PS5,
    // FFmpeg HWAccel on Desktop) with automatic software CPU fallback.
    void setPreferHwDecode(bool on);
    bool preferHwDecode() const;
    // Presentation pacing FPS limit: 0 unlimited, 30, 60, 120.
    void setFpsLimit(int fps);
    int fpsLimit() const;
    // Recent presentation frametimes (ms, up to 60 frames)
    void getRecentFrametimes(std::vector<float>& out) const;
    // Recent network packet arrival jitter (ms, up to 60 samples)
    void getRecentNetworkJitter(std::vector<float>& out) const;
    // Test hook: observes KbmInput passed to sendKbm() even without a live WebRTC session.
    void setKbmTestHook(std::function<void(const input::KbmInput&)> cb);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace xc::app
