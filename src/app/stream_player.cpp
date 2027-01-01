// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "app/crash_guard.h"
#include "app/loft_rtc.h"
#include <cstdint>
#include "app/stream_player.h"
#include "app/stream_player_diag.h"

#include "display/display.h"
#include "input/controller.h"
#include "media/audio_out.h"
#include "media/audio_queue.h"
#include "media/audio_in.h"
#include "media/audio_encoder.h"
#include "media/decoder.h"
#include "media/hw_decoder.h"
#include "platform/platform.h"
#include "stream/net_diag.h"
#include "stream/stream_session.h"
#include "ui/strings.h"
#include "util/log.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef __APPLE__
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#include "media/frame_interp.h"
#include "media/interp_hooks.h"
#include <cmath>
#define XC_FRAME_INTERP_BUILT 1
#endif
#endif

namespace xc::app {

#ifdef __APPLE__
std::atomic<uint64_t> g_lastVideoPresentMs{0};
#endif

namespace {
// Beyond this, start over from a key frame. Generous: the jitter buffer
// hands over several frames at once after waiting for a retransmission, and
// decoding without drawing catches up with those in a few milliseconds.
#if defined(XC_LOW_POWER_GPU)
constexpr size_t kMaxQueuedFrames = 24;
#else
constexpr size_t kMaxQueuedFrames = 90;
#endif
constexpr size_t kMaxQueuedVideoBytes = 16u << 20;
constexpr size_t kVideoFramePoolLimit = 8;

// True when an Annex B access unit holds an IDR slice (NAL type 5).
bool hasIdrSlice(const std::vector<uint8_t>& au) {
    for (size_t i = 0; i + 3 < au.size(); ++i)
        if (au[i] == 0 && au[i + 1] == 0 && au[i + 2] == 1) {
            if ((au[i + 3] & 0x1F) == 5) return true;
            i += 2;
        }
    return false;
}

uint32_t defaultBitrateForAlias(const std::string& alias, const stream::StreamTransportConfig& tcfg) {
    uint32_t bps = 0;
    if (tcfg.clientOpensInput && tcfg.defaultMaxBitrate > 0) {
        bps = tcfg.defaultMaxBitrate;
    } else if (alias == "1440") {
        bps = 40000000u;
    } else if (alias == "1080HQ") {
        bps = 30000000u;
    } else if (alias == "1080") {
        bps = 20000000u;
    } else if (alias == "720" || alias == "720HQ") {
        bps = 10000000u;
    } else {
        bps = tcfg.defaultMaxBitrate > 0 ? tcfg.defaultMaxBitrate : 25000000u;
    }
    if (uint32_t deviceCap = display::caps().defaultMaxBitrate; deviceCap > 0 && alias != "1080HQ") {
        bps = std::min(bps, deviceCap);
    }
    return bps;
}
}  // namespace

int AudioLatency::minTargetMs() const {
    return std::clamp(std::max(50, packetMs + 20), 50, 90);
}

int AudioLatency::maxTargetMs() const {
    return std::max(100, packetMs * 2 + 20);
}

void AudioLatency::setPacketMs(int ms) {
    const int clamped = std::clamp(ms, 5, 120);
    if (clamped == packetMs) return;
    packetMs = clamped;
    targetMs = std::clamp(targetMs, minTargetMs(), maxTargetMs());
}

void AudioLatency::reset() {
    nextMs = 0, packetMs = 20, targetMs = 50, warm = false, lowNext = 0, holdUntilMs = 0, holds = 0;
    for (size_t& l : lows) l = SIZE_MAX;
    media::audioQueue().setRefill(0);
}

void AudioLatency::noteHold(uint64_t now, uint64_t gapMs) {
    holdUntilMs = now + 2000;
    if (++holds <= 5 || holds % 20 == 0)
        XC_LOGI("audio: network hold of %llu ms (%llu so far)%s", static_cast<unsigned long long>(gapMs),
                static_cast<unsigned long long>(holds), holdAware ? "" : ", counted as jitter (A/B: old)");
}

void AudioLatency::update(uint64_t now, media::AudioQueue* queue) {
    auto& q = queue ? *queue : media::audioQueue();
    if (!nextMs) nextMs = now + 3000;
    q.setRefill(static_cast<size_t>(targetMs) * 48);  // what a dry queue fills back to
    if (now < nextMs) return;
    nextMs = now + 1000;
    if (!warm) {
        warm = true, calmSinceMs = now;
        q.takeUnderruns(), q.takeLowWater();  // the start's own
        return;
    }
    const uint64_t dry = q.takeUnderruns();
    lows[lowNext++ % 5] = q.takeLowWater();
    if (holdAware && now <= holdUntilMs) {
        // After a hold: the burst's excess goes now, rather than 20 ms a second over the next
        // seconds; its dry grains leave the target (and the calm) as they were.
        const size_t queued = q.queuedFrames(), target = static_cast<size_t>(targetMs) * 48;
        if (queued > target + 960 && q.cutAhead(queued - target))
            for (size_t& l : lows) l = SIZE_MAX;  // the seconds before the cut say nothing now
        if (dry) return;
    }
    if (dry) {
        const int maxT = maxTargetMs();
        if (targetMs < maxT) {
            targetMs = std::min(targetMs + (dry == 1 ? 5 : 10), maxT);
            XC_LOGI("audio: ran dry (%llu grains), target %d ms", static_cast<unsigned long long>(dry), targetMs);
        }
        calmSinceMs = now;
        return;
    }
    if (now - calmSinceMs >= 30000 && targetMs > minTargetMs()) {
        targetMs = std::max(minTargetMs(), targetMs - 5);
        calmSinceMs = now;
        XC_LOGI("audio: steady for 30s, target %d ms", targetMs);
    }
    if (lowNext < 5) return;  // 5 s seen first
    size_t low = SIZE_MAX;
    for (size_t l : lows) low = std::min(low, l);
    const size_t target = static_cast<size_t>(targetMs) * 48;
    if (low != SIZE_MAX && low > target + 480) {
        const size_t cut = std::min<size_t>(low - target, 960);
        if (q.cutAhead(cut))
            for (size_t& l : lows) l = l == SIZE_MAX ? l : l - std::min(l, cut);  // the queue is that much shorter
    }
}

namespace {
}  // namespace

struct StreamPlayer::Impl {
    stream::IStreamSignaling& signaling;
    // The WebRTC session: replaced when the connection drops and the stream
    // reconnects (worker thread), read by the video, input and main threads.
    mutable std::mutex sessionMutex;
    std::shared_ptr<stream::StreamSession> session;
    std::atomic<uint64_t> sessionEpoch{0};
    std::shared_ptr<stream::StreamSession> current() const {
        std::lock_guard<std::mutex> lock(sessionMutex);
        return session;
    }
    stream::StreamCallbacks callbacks;
    stream::StreamCallbacks sessionCallbacks(uint64_t epoch) {
        stream::StreamCallbacks cb = callbacks;
        cb.closed = [this, epoch](const std::string& reason, bool recoverable, stream::SessionEndCause cause) {
            if (epoch != sessionEpoch.load(std::memory_order_acquire)) {
                return;
            }
            if (std::string res = platform::diagnostics(); !res.empty())
                XC_LOGI("resources at stream close: %s", res.c_str());
            // A lost connection: the worker's tick() reconnects when supported. The server
            // ending the session (or no game left) ends the stream.
            if (recoverable && running && signaling.transportConfig().supportsReconnect) {
                if (!reconnecting.exchange(true)) XC_LOGW("connection lost (%s): reconnecting", reason.c_str());
            } else {
                end(reason, cause);
            }
        };
        if (auto prevAudio = cb.audio) {
            cb.audio = [this, epoch, prevAudio = std::move(prevAudio)](const uint8_t* d, size_t n, uint32_t ts) {
                if (epoch != sessionEpoch.load(std::memory_order_acquire)) return;
                prevAudio(d, n, ts);
            };
        }
        return cb;
    }
    stream::StreamOptions options;
    // Reconnecting after a lost connection, as the xbox.com client does: up
    // to 20 attempts a second apart while the cloud session is still there.
    std::atomic<bool> reconnecting{false};
    std::atomic<media::VideoCodec> activeVideoCodec{media::VideoCodec::H264};
    bool spsProfileLogged = false;
    enum class TitleFocus { Unknown, Unfocused, Focused };
    std::atomic<TitleFocus> titleFocus{TitleFocus::Unknown};
    std::atomic<bool> remoteCursorVisible{false};
    int reconnectAttempts = 0;
    std::atomic<uint32_t> reconnects{0};
    uint64_t lastRtpPackets = 0, lastAudioPackets = 0;
    int silentTicks = 0;
    // Snapshot of the final StreamSession's RTP counters preserved across stop()
    // so end-of-session summaries read real loss/recovery/drop totals.
    bool hasFinalRtpStats = false;
    uint64_t finalRtpPackets = 0;
    uint64_t finalRtpLost = 0;
    uint64_t finalRtpRecovered = 0;
    uint64_t finalRtpNacks = 0;
    uint64_t finalRtpDroppedFrames = 0;
    uint64_t finalRtpHolds = 0;
    uint64_t finalKeyframeRequests = 0;

    std::mutex mutex;
    std::condition_variable cv;
    // An access unit, with what the server wants to hear about it.
    struct VideoFrame {
        std::vector<uint8_t> data;
        uint32_t rtpTimestamp = 0;
        double arrivalMs = 0;  // StreamSession::clockMs()
        uint64_t arrivalUs = 0;  // platform::nowUs(), for the display latency
        uint64_t firstPacketUs = 0;  // its first packet came (before the retransmission wait), 0 unknown
    };
    std::deque<VideoFrame> frames;
    size_t queuedBytes = 0;
    std::vector<std::vector<uint8_t>> videoBufferPool_;
    std::atomic<size_t> queuedFrames{0};
    void recycleVideoBufferLocked(std::vector<uint8_t>&& buf) {
        buf.clear();
        if (videoBufferPool_.size() < kVideoFramePoolLimit && buf.capacity() > 0 &&
            buf.capacity() <= (4u << 20)) {
            videoBufferPool_.push_back(std::move(buf));
        }
    }
    std::vector<uint8_t> acquireVideoBufferLocked(const uint8_t* d, size_t n) {
        if (!videoBufferPool_.empty()) {
            std::vector<uint8_t> buf = std::move(videoBufferPool_.back());
            videoBufferPool_.pop_back();
            buf.assign(d, d + n);
            return buf;
        }
        return std::vector<uint8_t>(d, d + n);
    }
    void clearQueuedFramesLocked() {
        for (auto& f : frames) {
            recycleVideoBufferLocked(std::move(f.data));
        }
        frames.clear();
        queuedBytes = 0;
        queuedFrames.store(0, std::memory_order_relaxed);
    }
    std::atomic<bool> running{false};
    std::string endReason;
    stream::SessionEndCause endCause = stream::SessionEndCause::Other;
    platform::Thread videoThread, audioThread;
    struct QueuedAudioPacket {
        std::vector<uint8_t> data;
        uint32_t rtpTimestamp = 0;
        uint64_t sessionEpoch = 0;
    };
    std::mutex audioMutex_;
    std::deque<QueuedAudioPacket> audioPackets_;
    uint64_t lastAudioArrivalMs_ = 0, pendingHoldMs_ = 0;  // under audioMutex_: AudioLatency::noteHold
    std::atomic<int> audioPacketMs_{20};
    std::condition_variable audioCv;

    media::AudioDecoder audioDecoder;
    std::vector<float> pcm;
    std::atomic<uint64_t> videoFrames{0}, decodedFrames{0}, droppedFrames{0}, audioPackets{0};
    std::atomic<uint64_t> decodeFailures{0}, queueResets{0}, keyframeRequests{0};
    std::atomic<bool> keyframeWanted{false};
    std::atomic<uint32_t> pictureSize{0};  // width << 16 | height
    std::atomic<bool> silentReconnect{false};
    enum class ResSwitchPhase { None, Downshift720, Upshift1080, HqReconnect, Done };
    static constexpr uint64_t kDownshiftTimeoutMs = 10000;
    static constexpr uint64_t kInbandUpshiftTimeoutMs = 20000;
    static constexpr uint64_t kPostReconnectUpshiftTimeoutMs = 22000;
    static constexpr uint64_t kUpshiftNoReconnectTimeoutMs = 30000;
    static constexpr uint64_t kHqReconnectTimeoutMs = 15000;
    static constexpr uint64_t k1440GraceWindowMs = 5000;
    uint64_t inbandUpshiftTimeoutMs = kInbandUpshiftTimeoutMs;
    uint64_t postReconnectUpshiftTimeoutMs = kPostReconnectUpshiftTimeoutMs;
    mutable std::mutex resMutex;
    std::string pendingResolutionTier;  // deferred HQ/1440 upgrade waiting for 720p -> 1080p arrival
    std::string desiredResolutionAlias; // user's latest requested alias (preserved across staged "1080" & aborts)
    ResSwitchPhase resPhase = ResSwitchPhase::None;
    uint64_t resPhaseStartMs = 0;
    uint64_t resDoneUntilMs = 0;
    uint64_t res1080ArrivedMs = 0;
    uint64_t resDecodedBaseline = 0;
    std::string resTargetAlias;
    uint32_t resReconnectsAtStart = 0;
    int upshiftFallbackReconnects = 0;
    bool resWasTwoStage = false;
    bool plainTierPinned = false;
    bool reconnectInFlight = false;
    std::string reconnectInFlightAlias;
    std::atomic<uint64_t> vibrations{0}, lateFrames{0};
    std::atomic<uint64_t> triggerVibrations{0};
    std::atomic<uint64_t> displayUs{0}, displayCount{0}, displayMaxUs{0};
    std::atomic<uint64_t> glassUs{0}, glassCount{0}, glassMaxUs{0};  // first packet to the screen
    std::atomic<uint64_t> decodeUs{0}, decodeCalls{0}, decodeMaxUs{0}, drawUs{0}, drawCalls{0}, drawMaxUs{0};
    std::atomic<uint64_t> qpSumX100{0}, qpCount{0};  // pictures' quantiser since the last stats()
    int decodeThreads = 1;
    int simulatedLoss = 0;
    int maxBitrateMbps = 0;
    uint32_t sdpVideoBitrateKbps = 0;
    bool hwProbe = false;
    bool preferHwDecode = true;
    std::string tierSequence;  // setTierSequence() (measurements)
    std::atomic<bool> isHwDecode{false};

    static void atomicMax(std::atomic<uint64_t>& a, uint64_t v) {
        uint64_t cur = a;
        while (v > cur && !a.compare_exchange_weak(cur, v)) {
        }
    }

    StreamBenchTracker bench;
    bool loggedFirstDecode = false;
    FILE* dumpFile = nullptr;
    uint64_t dumpUntilMs = 0;
    StreamSnapshotter snapshotter;
    StreamRecorder recorder;  // rec.req: the game's picture to a file (diagnosis)
    StreamMotionRecorder motion;
    uint64_t lastKeyframeRequestMs = 0;
    // The game's text requests not yet taken, and those it withdrew (textMutex).
    std::mutex textMutex;
    std::atomic<bool> hasPendingTextRequests{false};
    std::deque<stream::TextInputRequest> textRequests;
    std::set<std::string> textWithdrawn;

    void enqueueTextInput(const stream::TextInputRequest& req) {
        std::lock_guard<std::mutex> lock(textMutex);
        textRequests.push_back(req);
        hasPendingTextRequests.store(true, std::memory_order_release);
    }

    void cancelTextInput(const std::string& id) {
        std::lock_guard<std::mutex> lock(textMutex);
        textWithdrawn.insert(id);
    }

    mutable std::mutex frametimesMutex;
    static constexpr size_t kFrametimeRing = 60;
    std::array<float, kFrametimeRing> frametimesRing{};
    size_t frametimesCount = 0;
    size_t frametimesHead = 0;

    mutable std::mutex networkJitterMutex;
    static constexpr size_t kJitterRing = 60;
    std::array<float, kJitterRing> networkJitterRing{};
    size_t networkJitterCount = 0;
    size_t networkJitterHead = 0;
    bool haveTransit = false;
    uint64_t lastArrivalUs = 0;
    uint32_t lastRtpTimestamp = 0;

    media::AudioIn audioIn;
    media::AudioEncoder audioEncoder;
    std::atomic<bool> highRefreshOutput{false};  // setHighRefreshOutput()
    std::atomic<int> fpsLimit{0};                // setFpsLimit()
    std::atomic<bool> legacy{false};             // setLegacyTuning()
    std::atomic<int> decoderSwitch{-1};          // switchDecoder(): 0 software, 1 hardware
    std::atomic<bool> hwRecreate{false};         // recreateHwDecoder() (measurements)
    std::atomic<bool> micEnabled{true};
    std::atomic<bool> micMuted{false};
    std::atomic<float> micGain{1.0f};
    std::atomic<uint32_t> audioSendTimestamp{0};
    // The microphone's packets, every 10 s (issue #187, a mic heard late):
    // how many went out, the longest encode + send, and how far the RTP
    // clock (48 kHz, from the samples sent) is from the real one since the
    // first packet: a receiver's jitter buffer grows with that gap.
    struct MicStats {
        uint64_t firstUs = 0, windowUs = 0, maxWorkUs = 0;
        uint32_t firstTs = 0, packets = 0, skips = 0;
        void skipped() { ++skips; }
        void sent(uint64_t startUs, uint64_t endUs, uint32_t tsAfter, uint32_t frame) {
            if (!firstUs) firstUs = windowUs = startUs, firstTs = tsAfter - frame;
            ++packets;
            maxWorkUs = std::max(maxWorkUs, endUs - startUs);
            if (endUs - windowUs < 10000000) return;
            const double realMs = static_cast<double>(endUs - firstUs) / 1000.0;
            const double rtpMs = static_cast<double>(tsAfter - firstTs) / 48.0;
            XC_LOGI("mic: %u packets in %.1f s (%u without one), encode + send up to %.2f ms, RTP clock %+.0f ms from real time",
                    packets, static_cast<double>(endUs - windowUs) / 1e6, skips, static_cast<double>(maxWorkUs) / 1000.0,
                    rtpMs - realMs);
            windowUs = endUs, packets = skips = 0, maxWorkUs = 0;
        }
    } micStats;
    std::atomic<bool> outputEnabled{true};
    bool encoderInitialized = false;
    platform::Thread inputThread;
    struct LatestPicture {
        media::Picture pic;
        std::vector<uint8_t> yPlane;
        std::vector<uint8_t> uPlane;
        std::vector<uint8_t> vPlane;
        stream::FrameMetadata meta;
        bool known = false;
        bool isHw = false;
        uint64_t arrivalUs = 0;
        uint64_t seq = 0;
    };
    std::mutex presentMutex;
    std::condition_variable presentCv;
    std::condition_variable presentIdleCv;
    LatestPicture latestPic;
    uint64_t consumedPicSeq = 0;
    bool presentDrawing = false;
    bool presentStop = false;

    void quiescePresent() {
        std::unique_lock<std::mutex> lock(presentMutex);
        if (latestPic.seq > consumedPicSeq) {
            if (latestPic.isHw && latestPic.pic.y) {
                media::HwDecoder::releasePicture(latestPic.pic.y);
            }
            consumedPicSeq = latestPic.seq;
            latestPic.pic = {};
        }
        presentIdleCv.wait(lock, [&] { return !presentDrawing || presentStop; });
    }
    std::mutex inputMutex;
    std::condition_variable inputCv;
    std::array<stream::GamepadFrame, input::kMaxPads> pendingPads{};
    std::array<bool, input::kMaxPads> pendingPadDirty{};
    struct PendingMouseAbs {
        int x = 0, y = 0, width = 0, height = 0;
    };
    std::vector<stream::KeyFrame> pendingKeys;
    std::function<void(const input::KbmInput&)> kbmTestHook;
    std::vector<stream::MouseFrame> pendingMouse;
    std::vector<PendingMouseAbs> pendingMouseAbs;

    // Opening and closing the microphone happen on several threads (start,
    // reconnect, the end of the stream): one at a time.
    std::mutex micMutex;

    void closeMic() {
        std::lock_guard<std::mutex> lock(micMutex);
        audioIn.close();
        input::setEmbeddedMicActive(false);
    }

    void updateMicState() {
        std::lock_guard<std::mutex> lock(micMutex);
        if (!running) return;
        bool shouldRecord = outputEnabled && micEnabled && !micMuted.load();
        if (!shouldRecord) {
            if (audioIn.isRecording()) {
                audioIn.close();
                input::setEmbeddedMicActive(false);
            }
            return;
        }
        if (!audioIn.isRecording()) {
            if (!encoderInitialized) {
                // 10 ms packets: the voice waits half as long to go out
                // (20 ms before 2026-11-04, the legacy A/B baseline).
                encoderInitialized = audioEncoder.init(24000, legacy ? 20 : 10);
                if (!encoderInitialized) {
                    XC_LOGW("audio encoder: Opus init failed, mic input & meter will still operate");
                }
            }
            audioIn.setMuted(micMuted.load());
            audioIn.setGain(micGain.load());
            audioIn.setFrameSize(audioEncoder.frameSamples());
            audioIn.open([this](const int16_t* pcmFrames, size_t samples) {
                if (!running || micMuted.load()) return;
                if (!encoderInitialized) return;
                auto s = current();
                if (!s || !s->isOpen()) return;
                const uint64_t t0 = platform::nowUs();
                std::vector<uint8_t> opus;
                if (audioEncoder.encode(pcmFrames, samples, opus)) {
                    uint32_t ts = audioSendTimestamp.fetch_add(static_cast<uint32_t>(samples));
                    s->sendAudio(opus.data(), opus.size(), ts);
                    micStats.sent(t0, platform::nowUs(), ts + static_cast<uint32_t>(samples), static_cast<uint32_t>(samples));
                } else {
                    micStats.skipped();
                }
            });
            input::setEmbeddedMicActive(true);
        } else {
            audioIn.setMuted(micMuted.load());
            audioIn.setGain(micGain.load());
        }
    }

    explicit Impl(stream::IStreamSignaling& s) : signaling(s) {}

    void end(const std::string& reason, stream::SessionEndCause cause = stream::SessionEndCause::Other) {
        closeMic();
        silentReconnect.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(resMutex);
            pendingResolutionTier.clear();
            resPhase = ResSwitchPhase::None;
            res1080ArrivedMs = 0;
            upshiftFallbackReconnects = 0;
            resTargetAlias.clear();
            reconnectInFlight = false;
            reconnectInFlightAlias.clear();
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (endReason.empty()) {
                endReason = reason;
                endCause = cause;
            }
        }
        running = false;
        cv.notify_all();
        {
            std::lock_guard<std::mutex> lock(presentMutex);
            presentStop = true;
        }
        presentCv.notify_all();
        {
            std::lock_guard<std::mutex> lock(audioMutex_);
        }
        audioCv.notify_all();
        {
            std::lock_guard<std::mutex> lock(inputMutex);
        }
        inputCv.notify_all();
    }

    void inputLoop() {
        platform::setThreadAffinity(platform::ThreadRole::Network, "xcloud_in");
        // The worker ticks once per second. NVST needs feedback every 50 ms,
        // including when no controller, keyboard or mouse events are queued.
        const bool sendQos = signaling.transportConfig().clientOpensInput;
        constexpr auto qosInterval = std::chrono::milliseconds(50);
        auto nextQos = std::chrono::steady_clock::now() + qosInterval;
        while (running) {
            std::array<stream::GamepadFrame, input::kMaxPads> pads;
            std::array<bool, input::kMaxPads> dirty{};
            std::vector<stream::KeyFrame> keys;
            std::vector<stream::MouseFrame> mouse;
            std::vector<PendingMouseAbs> mouseAbs;
            {
                std::unique_lock<std::mutex> lock(inputMutex);
                auto inputReady = [&] {
                    if (!running) return true;
                    if (!pendingKeys.empty() || !pendingMouse.empty() || !pendingMouseAbs.empty()) return true;
                    for (bool d : pendingPadDirty) if (d) return true;
                    return false;
                };
                if (sendQos) inputCv.wait_until(lock, nextQos, inputReady);
                else inputCv.wait(lock, inputReady);
                if (!running) break;
                pads = pendingPads;
                dirty = pendingPadDirty;
                pendingPadDirty.fill(false);
                keys = std::move(pendingKeys);
                pendingKeys.clear();
                mouse = std::move(pendingMouse);
                pendingMouse.clear();
                mouseAbs = std::move(pendingMouseAbs);
                pendingMouseAbs.clear();
            }
            auto s = current();
            if (sendQos && std::chrono::steady_clock::now() >= nextQos) {
                nextQos = std::chrono::steady_clock::now() + qosInterval;
                if (s && running) s->sendGfnQos();
            }
            if (s && running) {
                for (int i = 0; i < input::kMaxPads; ++i) {
                    if (dirty[i]) s->sendGamepad(pads[i]);
                }
                if (!keys.empty()) s->sendKeys(keys);
                for (const auto& ma : mouseAbs) s->sendMouseAbsolute(ma.x, ma.y, ma.width, ma.height);
                for (const auto& m : mouse) s->sendMouse(m);
            }
        }
    }

    // The sound's delay: what waits in the audio queue. Once a second, if
    // even its lowest point over the last 5 s stayed above the target, up to
    // 20 ms is cut out (crossfaded); a pull that found it dry raises the
    // target 5 ms (1 dry grain) or 10 ms (multi-grain, up to 100), 30 s
    // without one lowers it 5 (down to 45).
    AudioLatency audioLatency;

    void audioLoop() {
        platform::setThreadAffinity(platform::ThreadRole::Audio, "xcloud_adec");
        platform::setThreadRealtimePriority();
        audioDecoder.resetPlc();
        audioLatency.reset();
        audioPacketMs_.store(audioLatency.packetMs, std::memory_order_relaxed);
        media::audioQueue().setRefill(static_cast<size_t>(audioLatency.targetMs) * 48);
        QueuedAudioPacket packet;
        bool first = true;
        AudioRtpTimeline rtpTimeline;
        uint64_t concealedPackets = 0;
        uint32_t opusFrameSamples = 960;  // 20 ms at 48 kHz; updated from decoded packets
        while (running) {
            size_t remainingPackets = 0;
            uint64_t holdMs = 0;
            {
                std::unique_lock<std::mutex> lock(audioMutex_);
                audioCv.wait(lock, [&] { return !running || !audioPackets_.empty(); });
                if (!running) break;

                // When an RTP timestamp gap appears, if the audio queue has comfortable headroom
                // (>= 40 ms), wait briefly (up to 12 ms) to allow network jitter or reordering to
                // deliver the missing packet before assuming it lost and synthesizing PLC.
                if (rtpTimeline.haveLast && !audioPackets_.empty() &&
                    audioPackets_.front().sessionEpoch == rtpTimeline.epoch) {
                    int32_t frontDiff = static_cast<int32_t>(audioPackets_.front().rtpTimestamp - rtpTimeline.lastTs);
                    if (frontDiff > static_cast<int32_t>(opusFrameSamples) &&
                        frontDiff <= static_cast<int32_t>(opusFrameSamples * 5)) {
                        size_t queued = media::audioQueue().queuedFrames();
                        if (queued >= opusFrameSamples * 2) {
                            audioCv.wait_for(lock, std::chrono::milliseconds(12), [&] {
                                if (!running || audioPackets_.empty()) return true;
                                if (audioPackets_.front().sessionEpoch != rtpTimeline.epoch) return true;
                                int32_t d = static_cast<int32_t>(audioPackets_.front().rtpTimestamp - rtpTimeline.lastTs);
                                return d <= static_cast<int32_t>(opusFrameSamples);
                            });
                            if (!running) break;
                        }
                    }
                }

                packet = std::move(audioPackets_.front());
                audioPackets_.pop_front();
                remainingPackets = audioPackets_.size();
                holdMs = std::exchange(pendingHoldMs_, 0);
            }
            if (!outputEnabled) continue;
            if (holdMs) audioLatency.noteHold(platform::nowMs(), holdMs);
            if (stream::netdiag::enabled() && stream::netdiag::abAudioSeconds() > 0) {
                const uint64_t half = static_cast<uint64_t>(stream::netdiag::abAudioSeconds()) * 1000;
                const bool aware = (platform::nowMs() / half) % 2 == 0;
                if (aware != audioLatency.holdAware) {
                    audioLatency.holdAware = aware;
                    XC_LOGI("audio A/B: %s", aware ? "audio-new (holds ignored)" : "audio-old (holds counted)");
                }
            }
            int32_t diff = 0;
            const auto act = rtpTimeline.observe(packet.sessionEpoch, packet.rtpTimestamp, opusFrameSamples, &diff);
            if (act == AudioRtpTimeline::Action::Skip) {
                // Late or duplicate packet: skip to preserve timeline and prevent timestamp drift
                continue;
            }
            if (act == AudioRtpTimeline::Action::Resync) {
                XC_LOGI("audio: RTP timeline resynced (epoch=%llu ts=%u diff=%d)",
                        static_cast<unsigned long long>(packet.sessionEpoch), packet.rtpTimestamp, diff);
                audioDecoder.resetPlc();
                audioLatency.reset();
                audioPacketMs_.store(audioLatency.packetMs, std::memory_order_relaxed);
                media::audioQueue().setRefill(static_cast<size_t>(audioLatency.targetMs) * 48);
            } else if (remainingPackets == 0 && diff > static_cast<int32_t>(opusFrameSamples) &&
                       diff <= static_cast<int32_t>(opusFrameSamples * 10)) {
                // Detect packet loss from RTP timestamp gap.
                // Only synthesize PLC if we do not already have pending real packets in the backlog
                // and the hardware output queue is running low (< 60 ms / 3 packets).
                uint32_t lostCount = (static_cast<uint32_t>(diff) + opusFrameSamples / 2) / opusFrameSamples - 1;
                size_t queued = media::audioQueue().queuedFrames();
                const size_t targetHeadroom = std::max<size_t>(2880, static_cast<size_t>(opusFrameSamples) * 3);
                size_t maxPlcCanFit = (targetHeadroom > queued + opusFrameSamples)
                                          ? (targetHeadroom - queued - opusFrameSamples) / opusFrameSamples
                                          : 0;
                uint32_t plcToPush = std::min<uint32_t>({lostCount, static_cast<uint32_t>(maxPlcCanFit), 2u});
                for (uint32_t i = 0; i < plcToPush; ++i) {
                    pcm.clear();
                    audioDecoder.conceal(pcm, opusFrameSamples);
                    if (!pcm.empty()) media::audioPush(pcm.data(), pcm.size() / 2);
                    ++concealedPackets;
                }
                if (plcToPush > 0 && (concealedPackets <= 5 || concealedPackets % 50 == 0)) {
                    XC_LOGI("audio plc: concealed %u/%u lost packet(s) (%llu total concealed)",
                            plcToPush, lostCount, static_cast<unsigned long long>(concealedPackets));
                }
            }

            pcm.clear();
            bool decoded = audioDecoder.decode(packet.data.data(), packet.data.size(), pcm);
            if (first && decoded) {
                first = false;
                XC_LOGI("first audio packet decoded: %zu samples", pcm.size() / 2);
            }
            if (decoded) {
                const size_t decodedFrames = pcm.size() / 2;
                if (decodedFrames == 120 || decodedFrames == 240 || decodedFrames == 480 ||
                    decodedFrames == 960 || decodedFrames == 1920 || decodedFrames == 2880) {
                    opusFrameSamples = static_cast<uint32_t>(decodedFrames);
                    const int pktMs = static_cast<int>(decodedFrames * 1000 / 48000);
                    audioLatency.setPacketMs(pktMs);
                    audioPacketMs_.store(audioLatency.packetMs, std::memory_order_relaxed);
                    if (first) media::audioQueue().setRefill(static_cast<size_t>(audioLatency.targetMs) * 48);
                }
                if (legacy) {
                    // Before 2026-11-04 (A/B baseline): a packet dropped whole
                    // past 100 ms queued, which left the queue at ~100 ms.
                    const size_t legacyCap = std::max<size_t>(4800, static_cast<size_t>(opusFrameSamples) * 5);
                    if (media::audioQueue().queuedFrames() >= legacyCap) continue;
                    media::audioPush(pcm.data(), decodedFrames);
                } else {
                    media::audioPush(pcm.data(), decodedFrames);
                    audioLatency.update(platform::nowMs());
                }
            }
        }
    }

    void asyncPresentLoop() {
        platform::setThreadAffinity(platform::ThreadRole::Worker, "ps4_present");
        constexpr uint64_t kShownRing = 8;
        std::pair<uint64_t, uint64_t> inScreenQueue[kShownRing] = {};  // present id, arrival us
        uint64_t lastShownId = 0;
        uint64_t lastFramePresentUs = 0;
        FpsPacer fpsPacer;
        bool loggedFirstPresent = false;
        LatestPicture cur;

        while (running) {
            {
                std::unique_lock<std::mutex> lock(presentMutex);
                presentCv.wait(lock, [&] { return !running || presentStop || latestPic.seq > consumedPicSeq; });
                if (!running || presentStop) break;
                consumedPicSeq = latestPic.seq;
                cur.pic = latestPic.pic;
                cur.meta = latestPic.meta;
                cur.known = latestPic.known;
                cur.isHw = latestPic.isHw;
                cur.arrivalUs = latestPic.arrivalUs;
                cur.seq = latestPic.seq;
                latestPic.pic = {};
                presentDrawing = true;
                if (!cur.isHw && cur.pic.format != media::Picture::Format::Direct) {
                    cur.yPlane.swap(latestPic.yPlane);
                    cur.uPlane.swap(latestPic.uPlane);
                    cur.vPlane.swap(latestPic.vPlane);
                    cur.pic.y = cur.yPlane.data();
                    cur.pic.u = cur.uPlane.data();
                    cur.pic.v = cur.pic.format == media::Picture::Format::Nv12 ? nullptr : cur.vPlane.data();
                }
            }

            struct PresentFrameGuard {
                Impl* self;
                bool isHw;
                const uint8_t* picY;
                ~PresentFrameGuard() {
                    if (isHw && picY) {
                        media::HwDecoder::releasePicture(picY);
                    }
                    {
                        std::lock_guard<std::mutex> lock(self->presentMutex);
                        self->presentDrawing = false;
                    }
                    self->presentIdleCv.notify_all();
                }
            } frameGuard{this, cur.isHw, cur.pic.y};

            bool screenshot = cur.pic.format != media::Picture::Format::Direct &&
                              snapshotter.saveSnapshotIfAsked(cur.pic);
            std::unique_lock<std::recursive_mutex> lock(display::frameMutex());
            if (!loggedFirstPresent) {
                XC_LOGI("first draw %dx%d (%s, %s)", cur.pic.width, cur.pic.height,
                        cur.pic.format == media::Picture::Format::Direct ? "DIRECT"
                            : (cur.pic.format == media::Picture::Format::Nv12 ? "NV12" : "YUV420P"),
                        cur.isHw ? "hardware" : "software");
            }
            uint64_t t2 = platform::nowUs();
            int limit = fpsLimit.load(std::memory_order_relaxed);
            if (!fpsPacer.allow(t2, limit)) {
                ++droppedFrames;
                lock.unlock();
                if (auto s = current(); s && cur.known) {
                    cur.meta.renderedMs = stream::clockMs();
                    s->reportFrame(cur.meta);
                }
                continue;
            }
            auto drawPic = [](const media::Picture& p, bool wait) {
                if (p.format == media::Picture::Format::Direct) {
                    return display::drawDirectVideo(p.width, p.height);
                }
                if (p.format == media::Picture::Format::Nv12) {
                    return display::drawNv12(p.y, p.u, p.strideY, p.strideU, p.width, p.height, wait, p.nv21);
                }
                return display::drawYuv420(p.y, p.u, p.v, p.strideY, p.strideU, p.strideV, p.width, p.height, wait);
            };
            bool drawn = drawPic(cur.pic, false);
            if (!drawn) {
                drawn = drawPic(cur.pic, true);
            }
            if (!drawn) {
                ++lateFrames;
                continue;
            }
            uint64_t tDrawDone = platform::nowUs();
            display::present();
#ifdef __APPLE__
            g_lastVideoPresentMs.store(platform::nowMs(), std::memory_order_relaxed);
#endif
            uint64_t t3 = platform::nowUs();
            if (lastFramePresentUs > 0) {
                float dt = static_cast<float>(t3 - lastFramePresentUs) / 1000.0f;
                if (dt > 0.0f && dt < 250.0f) {
                    std::lock_guard<std::mutex> lk(frametimesMutex);
                    frametimesRing[frametimesHead % kFrametimeRing] = dt;
                    ++frametimesHead;
                    if (frametimesCount < kFrametimeRing) ++frametimesCount;
                }
            }
            lastFramePresentUs = t3;
            if (uint64_t id = display::lastPresentId()) {
                inScreenQueue[id % kShownRing] = {id, cur.arrivalUs};
                uint64_t shownId = 0, shownAt = 0;
                if (display::lastShown(shownId, shownAt) && shownId != lastShownId) {
                    lastShownId = shownId;
                    const auto& q = inScreenQueue[shownId % kShownRing];
                    if (q.first == shownId && shownAt > q.second) {
                        uint64_t lat = shownAt - q.second;
                        displayUs += lat;
                        ++displayCount;
                        atomicMax(displayMaxUs, lat);
                        bench.record(&StreamBenchTracker::Window::onScreen, lat);
                    }
                }
            }
            // Capture while the frame is current, then release the display
            // before reporting it over the potentially blocked data channel.
            cur.meta.renderedMs = stream::clockMs();
            if (screenshot) snapshotter.saveScreen();
            lock.unlock();
            if (auto s = current(); s && cur.known) s->reportFrame(cur.meta);
            if (!loggedFirstPresent || (drawCalls % 600 == 0))
                XC_LOGI("frame %u: queued %.1f, decoded %.1f, shown %.1f ms after arrival", cur.meta.serverDataKey,
                        cur.meta.submittedMs - cur.meta.firstPacketArrivalMs,
                        cur.meta.decodedMs - cur.meta.firstPacketArrivalMs,
                        cur.meta.renderedMs - cur.meta.firstPacketArrivalMs);
            drawUs += tDrawDone - t2;
            ++drawCalls;
            atomicMax(drawMaxUs, tDrawDone - t2);
            bench.record(&StreamBenchTracker::Window::draw, tDrawDone - t2);
            if (!loggedFirstPresent) {
                loggedFirstPresent = true;
                XC_LOGI("first frame presented");
            }
        }
    }

    void videoLoop() {
        platform::setThreadAffinity(platform::ThreadRole::VideoDecode, "xcloud_vdec");
        // The hardware decoder's pictures straight into two of the display's
        // buffers (the PS5's): drawn from there without a CPU copy. Asked once
        // here, on the thread that draws; the buffers live as long as the app.
        static bool slotsAsked = false;
        if (!slotsAsked) {
            slotsAsked = true;
            constexpr size_t kSlotBytes = size_t{8} << 20;  // up to 2560x1440 NV12 zero-copy with aligned pitch
            uint8_t* slots[2] = {nullptr, nullptr};
            if (display::videoSlots(kSlotBytes, slots)) {
                media::HwDecoder::Output& o = media::HwDecoder::output();
                o.buffers[0] = slots[0];
                o.buffers[1] = slots[1];
                o.size = kSlotBytes;
                o.beforeWrite = &display::waitVideoSlot;
            }
        }
        const bool deferDecoderInit = signaling.transportConfig().remoteOffersFirst;
        std::unique_ptr<media::VideoDecoder> decoder;
        if (!deferDecoderInit) {
            decoder = std::make_unique<media::VideoDecoder>();
            if (!decoder->init(decodeThreads, preferHwDecode, activeVideoCodec.load(std::memory_order_acquire))) {
                end(std::string("could not start the ") +
                    media::videoCodecName(activeVideoCodec.load(std::memory_order_acquire)) + " decoder");
                return;
            }
            isHwDecode = decoder->isHardware();
        } else {
            isHwDecode = false;
        }
        const bool useAsyncPresent = display::caps().asyncPresent;
        platform::Thread presentThread;
        if (useAsyncPresent) {
            {
                std::lock_guard<std::mutex> lock(presentMutex);
                latestPic.seq = 0;
                consumedPicSeq = 0;
                presentStop = false;
            }
            platform::startThread(presentThread, [this] { asyncPresentLoop(); }, 512u << 10);
        }
        struct PresentJoinGuard {
            Impl* self;
            platform::Thread& t;
            bool active;
            ~PresentJoinGuard() {
                if (!active) return;
                {
                    std::lock_guard<std::mutex> lock(self->presentMutex);
                    self->presentStop = true;
                }
                self->presentCv.notify_all();
                if (t.joinable()) t.join();
            }
        } presentGuard{this, presentThread, useAsyncPresent};
#ifdef XC_FRAME_INTERP_BUILT
        // With interpolation on, it hands every picture to the display's video layer.
        auto interpolator = media::FrameInterpolator::create();
#endif
        VideoFrame frame;
        std::vector<uint8_t>& au = frame.data;
        // Timings of the frames handed to the decoder, by RTP timestamp:
        // pictures can come out later than their input.
        std::deque<stream::FrameMetadata> inFlight;
        media::HwDecoder hw;
        bool hwOk = hwProbe && (!decoder || !decoder->isHardware()) && hw.init(1920, 1088);
        if (hwProbe && (!decoder || !decoder->isHardware())) XC_LOGI("hwdec: probe %s", hwOk ? "running" : "failed to start");
        uint64_t hwUs = 0, hwMaxUs = 0, hwPictures = 0, hwCalls = 0, hwLogAt = platform::nowMs() + 1000;
        constexpr uint64_t kShownRing = 8;
        struct OnItsWay {
            uint64_t id = 0, arrivalUs = 0, firstPacketUs = 0;
        };
        OnItsWay inScreenQueue[kShownRing] = {};  // presented, not yet known on the screen
        uint64_t lastShownId = 0, lastPresentedId = 0;
        uint64_t lastFramePresentUs = 0;
        FpsPacer fpsPacer;
        const uint64_t maxLagUs = uint64_t{display::caps().maxVideoLagMs} * 1000;
        bool lagAwaitingIdr = false;
        uint64_t lastResumeCount = crash::resumeCount();
        // Display latency: from the frame's arrival (and from its first
        // packet) to the TV, once the GPU says it is on the screen.
        auto noteShown = [&] {
            uint64_t shownId = 0, shownAt = 0;
            if (!display::lastShown(shownId, shownAt) || shownId == lastShownId) return;
            lastShownId = shownId;
            const auto& q = inScreenQueue[shownId % kShownRing];
            if (q.id != shownId) return;
            if (shownAt > q.arrivalUs) {
                uint64_t lat = shownAt - q.arrivalUs;
                displayUs += lat;
                ++displayCount;
                atomicMax(displayMaxUs, lat);
                bench.record(&StreamBenchTracker::Window::onScreen, lat);
            }
            if (q.firstPacketUs && shownAt > q.firstPacketUs) {
                uint64_t lat = shownAt - q.firstPacketUs;
                glassUs += lat;
                ++glassCount;
                atomicMax(glassMaxUs, lat);
                bench.record(&StreamBenchTracker::Window::glass, lat);
            }
        };
        while (running) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                // While a frame is on its way to the screen, look every 2 ms
                // (the GPU is asked without waiting) so its time is known
                // within 2 ms instead of at the next frame.
                while (running && frames.empty() && lastPresentedId > lastShownId) {
                    if (cv.wait_for(lock, std::chrono::milliseconds(2)) == std::cv_status::no_timeout) continue;
                    lock.unlock();
                    {
                        std::lock_guard<std::recursive_mutex> displayLock(display::frameMutex());
                        noteShown();
                    }
                    lock.lock();
                }
                while (running && frames.empty()) {
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
                    if (cv.wait_until(lock, deadline, [&] { return !running || !frames.empty(); })) break;
                    lock.unlock();
                    if (auto s = current()) s->tickVideoReceiver();
                    lock.lock();
                }
                if (!running) break;
                const uint64_t curResume = crash::resumeCount();
                if (curResume != lastResumeCount) {
                    lastResumeCount = curResume;
                    clearQueuedFramesLocked();
                    lagAwaitingIdr = true;
                    keyframeWanted = true;
                    lock.unlock();
                    inFlight.clear();
                    if (decoder && decoder->isHardware()) {
                        hwRecreate.store(true, std::memory_order_release);
                    }
                    XC_LOGI("stream: resumed from suspend; draining queue and recreating hardware decoder");
                    requestKeyframeIfWanted();
                    continue;
                }
                if (frame.data.capacity() > 0) {
                    recycleVideoBufferLocked(std::move(frame.data));
                }
                frame = std::move(frames.front());
                frames.pop_front();
                queuedBytes -= std::min(queuedBytes, frame.data.size());
                bool lagReset = false;
                if (maxLagUs && !lagAwaitingIdr && platform::nowUs() - frame.arrivalUs > maxLagUs) {
                    // Too far behind for this device: the backlog would only add delay.
                    const uint64_t lagMs = (platform::nowUs() - frame.arrivalUs) / 1000u;
                    const uint64_t resets = ++queueResets;
                    if (resets <= 5 || (resets % 10 == 0)) {
                        XC_LOGW("video: lag reset #%llu (age=%llu ms > maxLag=%llu ms, dropped=%zu queued)",
                                static_cast<unsigned long long>(resets),
                                static_cast<unsigned long long>(lagMs),
                                static_cast<unsigned long long>(maxLagUs / 1000u),
                                frames.size());
                    }
                    clearQueuedFramesLocked();
                    keyframeWanted = true;
                    lagAwaitingIdr = true;
                    lagReset = true;
                }
                queuedFrames.store(frames.size(), std::memory_order_relaxed);
                if (lagReset && decoder && decoder->isVulkanHw()) {
                    hwRecreate.store(true, std::memory_order_release);
                }
            }
            if (lagAwaitingIdr) {
                // Frames before the next IDR reference pictures that were dropped.
                if (!hasIdrSlice(au)) {
                    keyframeWanted = true;
                    requestKeyframeIfWanted();
                    continue;
                }
                lagAwaitingIdr = false;
            }
            if (dumpFile) {
                // 4-byte little-endian length, then the access unit as received.
                uint32_t n = static_cast<uint32_t>(au.size());
                std::fwrite(&n, 4, 1, dumpFile);
                std::fwrite(au.data(), 1, au.size(), dumpFile);
                if (platform::nowMs() >= dumpUntilMs) {
                    std::fclose(dumpFile);
                    dumpFile = nullptr;
                    XC_LOGI("video dump complete");
                }
            }
            media::Picture pic;
            const bool first = decodedFrames == 0 && !loggedFirstDecode;
            if (first) XC_LOGI("first video decode: %zu bytes", au.size());
            if (hwOk) {
                media::HwDecoder::Picture hp;
                uint64_t h0 = platform::nowUs();
                if (hw.decode(au.data(), au.size(), frame.rtpTimestamp, hp)) ++hwPictures;
                uint64_t took = platform::nowUs() - h0;
                hwUs += took;
                hwMaxUs = std::max(hwMaxUs, took);
                ++hwCalls;
                if (platform::nowMs() >= hwLogAt) {
                    hwLogAt += 1000;
                    XC_LOGI("hwdec: %llu calls, %llu pictures, %.2f/%.2f ms", static_cast<unsigned long long>(hwCalls),
                            static_cast<unsigned long long>(hwPictures), hwCalls ? hwUs / 1000.0 / hwCalls : 0.0,
                            hwMaxUs / 1000.0);
                    hwUs = hwMaxUs = hwCalls = hwPictures = 0;
                }
            }
            stream::FrameMetadata meta;
            meta.serverDataKey = frame.rtpTimestamp;
            meta.firstPacketArrivalMs = frame.arrivalMs;
            meta.submittedMs = stream::clockMs();
            inFlight.push_back(meta);
            if (inFlight.size() > 16) inFlight.pop_front();
            // A/B tests: another decoder while streaming, from the next key
            // frame (autoplay "abcycle").
            // Measurements (autoplay "bench", hwcfg.req): the hardware decoder
            // made again with HwDecoder::tuning(), the old one gone first so
            // the new one can take the same compute pipe.
            const media::VideoCodec wantCodec = activeVideoCodec.load(std::memory_order_acquire);
            if (!decoder || decoder->codec() != wantCodec) {
                const bool wasReinit = (decoder != nullptr);
                if (useAsyncPresent) quiescePresent();
                decoder.reset();
                auto next = std::make_unique<media::VideoDecoder>();
                if (!next->init(decodeThreads, preferHwDecode, wantCodec)) {
                    end(std::string("could not start the ") + media::videoCodecName(wantCodec) + " decoder");
                    return;
                }
                decoder = std::move(next);
                isHwDecode = decoder->isHardware();
                if (wasReinit) {
                    keyframeWanted = true;
                    requestKeyframeIfWanted();
                }
                XC_LOGI("stream: decoder %s for %s (%s)", wasReinit ? "reinitialized" : "initialized",
                        media::videoCodecName(wantCodec), decoder->isHardware() ? "hardware" : "software");
            }
            if (hwRecreate.exchange(false)) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    clearQueuedFramesLocked();
                }
                inFlight.clear();
                if (useAsyncPresent) quiescePresent();
                decoder.reset();
                auto next = std::make_unique<media::VideoDecoder>();
                next->init(decodeThreads, preferHwDecode, wantCodec);
                decoder = std::move(next);
                isHwDecode = decoder->isHardware();
                keyframeWanted = true;
                requestKeyframeIfWanted();
                XC_LOGI("stream: decoder made again: %s", decoder->isHardware() ? "hardware" : "software (hardware failed)");
                if (!hasIdrSlice(au)) {
                    lagAwaitingIdr = true;
                    continue;
                }
            }
            if (int want = decoderSwitch.exchange(-1); want == 1 && decoder->isHardware()) {
                // Already the hardware one: a second one made beside it would
                // need memory of its own (the kept memory is this one's).
                XC_LOGI("stream: decoder already hardware");
            } else if (want >= 0) {
                auto next = std::make_unique<media::VideoDecoder>();
                if (next->init(decodeThreads, want == 1, wantCodec)) {
                    if (useAsyncPresent) quiescePresent();
                    decoder = std::move(next);
                    isHwDecode = decoder->isHardware();
                    keyframeWanted = true;
                    requestKeyframeIfWanted();
                    XC_LOGI("stream: decoder switched to %s", decoder->isHardware() ? "hardware" : "software");
                    if (wantCodec == media::VideoCodec::H264 && !hasIdrSlice(au)) {
                        lagAwaitingIdr = true;
                        continue;
                    }
                }
            }
            uint64_t t0 = platform::nowUs();
            bool ok = decoder->decode(au.data(), au.size(), pic, frame.rtpTimestamp);
            isHwDecode = decoder->isHardware();
            uint64_t t1 = platform::nowUs();
            bool known = false;
            if (ok) {
                for (auto it = inFlight.begin(); it != inFlight.end(); ++it)
                    if (it->serverDataKey == pic.tag) {
                        meta = *it;
                        inFlight.erase(inFlight.begin(), it + 1);  // and anything older: never coming
                        known = true;
                        break;
                    }
                meta.decodedMs = stream::clockMs();
            }
            decodeUs += t1 - t0;
            ++decodeCalls;
            atomicMax(decodeMaxUs, t1 - t0);
            bench.recordDecode(t1 - t0, *decoder);
            if (first) {
                loggedFirstDecode = true;
                XC_LOGI("first video decode done: ok=%d", ok);
            }
            if (decoder->needsKeyframe()) keyframeWanted = true;
            requestKeyframeIfWanted();
            if (!ok) {
                if (!decoder->pending()) ++decodeFailures;
                continue;
            }
            if (decoder->lastQp() >= 0) {
                qpSumX100 += static_cast<uint64_t>(decoder->lastQp() * 100);
                ++qpCount;
            }
            pictureSize.store((static_cast<uint32_t>(pic.width) << 16) | static_cast<uint32_t>(pic.height),
                              std::memory_order_release);
            ++decodedFrames;
            struct HwOutGuard {
                media::VideoDecoder* dec;
                const uint8_t* picY;
                bool isHw;
                bool active;
                ~HwOutGuard() {
                    if (!active) return;
                    if (isHw && picY) media::HwDecoder::releasePicture(picY);
                    if (dec) dec->releaseHwOutput();
                }
            } hwOutGuard{decoder.get(), pic.y, decoder->isHardware(), true};
            if (!outputEnabled) continue;
            if (useAsyncPresent) {
                hwOutGuard.active = false;  // ownership transfers to latestPic / asyncPresentLoop
                {
                    std::lock_guard<std::mutex> lock(presentMutex);
                    if (latestPic.seq > consumedPicSeq) {
                        if (latestPic.isHw && latestPic.pic.y) {
                            media::HwDecoder::releasePicture(latestPic.pic.y);
                        }
                        ++droppedFrames;
                    }
                    latestPic.pic = pic;
                    latestPic.meta = meta;
                    latestPic.known = known;
                    latestPic.isHw = decoder->isHardware();
                    latestPic.arrivalUs = frame.arrivalUs;
                    ++latestPic.seq;
                    if (!latestPic.isHw && pic.format != media::Picture::Format::Direct) {
                        size_t yBytes = static_cast<size_t>(pic.strideY) * pic.height;
                        size_t uvH = (pic.height + 1) / 2;
                        size_t uBytes = static_cast<size_t>(pic.strideU) * uvH;
                        latestPic.yPlane.assign(pic.y, pic.y + yBytes);
                        latestPic.uPlane.assign(pic.u, pic.u + uBytes);
                        if (pic.format != media::Picture::Format::Nv12 && pic.v) {
                            size_t vBytes = static_cast<size_t>(pic.strideV) * uvH;
                            latestPic.vPlane.assign(pic.v, pic.v + vBytes);
                        }
                    }
                }
                presentCv.notify_one();
                continue;
            }
            // Behind the live edge (frames that came at once after a pause in
            // delivery or a retransmission): the frame is decoded, keeping the
            // references, but not shown. At 120 Hz a couple of frames are shown
            // instead (a refresh or two drains them); a longer backlog, or a
            // frame already over 35 ms old with others waiting, is skipped. At
            // 60 Hz a second frame waiting is skipped: showing it would hold
            // the next ones back a refresh.
            size_t pendingFrames = queuedFrames.load(std::memory_order_relaxed);
#if defined(__ANDROID__)
            // Mobile Wi-Fi often delivers 2 frames together in a short burst; let a fresh
            // 2-frame burst drain while keeping live-edge age tight (20 ms) to cut latency.
            const bool behind = highRefreshOutput && !legacy
                                    ? pendingFrames > 2 || (pendingFrames > 0 && platform::nowUs() - frame.arrivalUs > 35000)
                                    : pendingFrames > 2 || (pendingFrames > 1 && platform::nowUs() - frame.arrivalUs > 20000);
#else
            const bool behind = highRefreshOutput && !legacy
                                    ? pendingFrames > 2 || (pendingFrames > 0 && platform::nowUs() - frame.arrivalUs > 35000)
                                    : pendingFrames > 1;
#endif
            if (behind) {
                ++droppedFrames;
                continue;
            }
            bool screenshot = pic.format != media::Picture::Format::Direct &&
                              snapshotter.saveSnapshotIfAsked(pic);
#ifdef XC_FRAME_INTERP_BUILT
            // A screenshot takes the usual path: it saves what was just drawn.
            if (interpolator && !screenshot && pic.format == media::Picture::Format::Nv12 && !pic.nv21 &&
                interpolator->push(pic.y, pic.u, pic.strideY, pic.strideU, pic.width, pic.height,
                                   static_cast<uint32_t>(pic.tag))) {
                g_lastVideoPresentMs.store(platform::nowMs(), std::memory_order_relaxed);
                if (auto s = current(); s && known) {
                    meta.renderedMs = stream::clockMs();
                    s->reportFrame(meta);
                }
                continue;
            }
#endif
            std::unique_lock<std::recursive_mutex> lock(display::frameMutex());
            if (decodedFrames == 1) {
                XC_LOGI("first draw %dx%d (%s, %s)", pic.width, pic.height,
                        pic.format == media::Picture::Format::Direct ? "DIRECT"
                            : (pic.format == media::Picture::Format::Nv12 ? "NV12" : "YUV420P"),
                        decoder->isHardware() ? "hardware" : "software");
            }
            uint64_t t2 = platform::nowUs();
            int limit = fpsLimit.load(std::memory_order_relaxed);
            if (!fpsPacer.allow(t2, limit)) {
                ++droppedFrames;
                lock.unlock();
                if (auto s = current(); s && known) {
                    meta.renderedMs = stream::clockMs();
                    s->reportFrame(meta);
                }
                continue;
            }
            // Try acquire with zero wait first; if not ready, wait for swapchain image.
            auto drawPic = [](const media::Picture& p, bool wait) {
                if (p.format == media::Picture::Format::Direct) {
                    return display::drawDirectVideo(p.width, p.height);
                }
                if (p.format == media::Picture::Format::Nv12) {
                    return display::drawNv12(p.y, p.u, p.strideY, p.strideU, p.width, p.height, wait, p.nv21);
                }
                return display::drawYuv420(p.y, p.u, p.v, p.strideY, p.strideU, p.strideV, p.width, p.height, wait);
            };
            bool drawn = drawPic(pic, false);
            if (!drawn) {
                drawn = drawPic(pic, true);
            }
            if (!drawn) {
                ++lateFrames;
                continue;
            }
            display::present();
#ifdef __APPLE__
            g_lastVideoPresentMs.store(platform::nowMs(), std::memory_order_relaxed);
#endif
            uint64_t t3 = platform::nowUs();
            if (lastFramePresentUs > 0) {
                float dt = static_cast<float>(t3 - lastFramePresentUs) / 1000.0f;
                if (dt > 0.0f && dt < 250.0f) {
                    std::lock_guard<std::mutex> lk(frametimesMutex);
                    frametimesRing[frametimesHead % kFrametimeRing] = dt;
                    ++frametimesHead;
                    if (frametimesCount < kFrametimeRing) ++frametimesCount;
                }
            }
            lastFramePresentUs = t3;
            if (uint64_t id = display::lastPresentId()) {
                inScreenQueue[id % kShownRing] = {id, frame.arrivalUs, frame.firstPacketUs};
                lastPresentedId = id;
                noteShown();
            }
            meta.renderedMs = stream::clockMs();
            if (screenshot) snapshotter.saveScreen();
            lock.unlock();
            if (auto s = current(); s && known) s->reportFrame(meta);
            if (decodedFrames % 600 == 1)
                XC_LOGI("frame %u: queued %.1f, decoded %.1f, shown %.1f ms after arrival", meta.serverDataKey,
                        meta.submittedMs - meta.firstPacketArrivalMs, meta.decodedMs - meta.firstPacketArrivalMs,
                        meta.renderedMs - meta.firstPacketArrivalMs);
            drawUs += t3 - t2;
            ++drawCalls;
            atomicMax(drawMaxUs, t3 - t2);
            bench.record(&StreamBenchTracker::Window::draw, t3 - t2);
            if (decodedFrames == 1) XC_LOGI("first frame presented");
            motion.measure(pic, t3);
            if (hasFrameTap.load(std::memory_order_relaxed)) {
                std::lock_guard<std::mutex> tapLock(frameTapMutex);
                if (frameTap && pic.y) frameTap(pic.y, pic.strideY, pic.width, pic.height, t3);
            }
            if (imageTestWanted.exchange(false)) runStreamImageTest(pic, drawPic);
        }
    }

    bool start(std::string& err) {
        if (!audioDecoder.init()) XC_LOGW("no audio decoder: playing without sound");
        if (!media::audioStart()) XC_LOGW("no audio output: playing without sound");

        activeVideoCodec.store(media::VideoCodec::H264, std::memory_order_release);
        spsProfileLogged = false;
        stream::StreamCallbacks cb;
        cb.videoCodec = [this](media::VideoCodec codec) {
            activeVideoCodec.store(codec, std::memory_order_release);
            XC_LOGI("stream: negotiated video codec: %s", media::videoCodecName(codec));
        };
        cb.video = [this](const uint8_t* d, size_t n, uint32_t rtpTimestamp, uint64_t firstPacketUs) {
            if (n == 0) {  // the depacketizer emits these after loss
                keyframeWanted = true;
                return;
            }
            try {
                if (++videoFrames == 1) XC_LOGI("first video frame received: %zu bytes", n);
                recorder.frame(d, n);
                const bool isH264 = (activeVideoCodec.load(std::memory_order_relaxed) == media::VideoCodec::H264);
                if (isH264) shareLoftVideo(d, n, rtpTimestamp);
                if (!spsProfileLogged && isH264) {
                    // The H.264 profile the server encodes with (from the first SPS).
                    for (size_t i = 0; i + 6 < n; ++i)
                        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1 && (d[i + 3] & 0x1F) == 7) {
                            int profile = d[i + 4], level = d[i + 6];
                            spsProfileLogged = true;
                            XC_LOGI("video: H.264 profile %d (%s), level %d.%d", profile,
                                    profile == 66 ? "Baseline" : profile == 77 ? "Main" : profile == 100 ? "High" : "?",
                                    level / 10, level % 10);
                            break;
                        }
                }
                std::lock_guard<std::mutex> lock(mutex);
                if (frames.size() >= kMaxQueuedFrames || queuedBytes + n > kMaxQueuedVideoBytes) {
                    // Hopelessly behind: start over from the next key frame.
                    const uint64_t resets = ++queueResets;
                    if (resets <= 5 || (resets % 10 == 0)) {
                        XC_LOGW("video: queue overflow reset #%llu (queued=%zu/%zu, bytes=%zu/%zu)",
                                static_cast<unsigned long long>(resets), frames.size(), kMaxQueuedFrames,
                                queuedBytes, kMaxQueuedVideoBytes);
                    }
                    clearQueuedFramesLocked();
                    keyframeWanted = true;
                    if (n > kMaxQueuedVideoBytes) {
                        return;
                    }
                }
                uint64_t nowUs = platform::nowUs();
                uint64_t nowArrivalUs = firstPacketUs > 0 ? firstPacketUs : nowUs;
                if (haveTransit && rtpTimestamp != lastRtpTimestamp) {
                    int64_t dArrivalUs = static_cast<int64_t>(nowArrivalUs) - static_cast<int64_t>(lastArrivalUs);
                    int64_t dArrival = (dArrivalUs * 90) / 1000;  // 90 kHz RTP clock units
                    int64_t dRtp = static_cast<int32_t>(rtpTimestamp - lastRtpTimestamp);
                    int64_t dt = std::abs(dArrival - dRtp);
                    float jitterMs = static_cast<float>(dt) / 90.0f;
                    if (jitterMs >= 0.0f && jitterMs <= 250.0f) {
                        std::lock_guard<std::mutex> lk(networkJitterMutex);
                        networkJitterRing[networkJitterHead % kJitterRing] = jitterMs;
                        ++networkJitterHead;
                        if (networkJitterCount < kJitterRing) ++networkJitterCount;
                    }
                }
                lastArrivalUs = nowArrivalUs;
                lastRtpTimestamp = rtpTimestamp;
                haveTransit = true;

                std::vector<uint8_t> buf = acquireVideoBufferLocked(d, n);
                queuedBytes += buf.size();
                frames.push_back(
                    {std::move(buf), rtpTimestamp, stream::clockMs(), nowUs, firstPacketUs});
                queuedFrames.store(frames.size(), std::memory_order_relaxed);
                cv.notify_one();
            } catch (const std::bad_alloc&) {
                std::lock_guard<std::mutex> lock(mutex);
                clearQueuedFramesLocked();
                videoBufferPool_.clear();
                keyframeWanted = true;
                ++queueResets;
                XC_LOGW("video: dropped queued frames after OOM in video callback");
            }
        };
        cb.audio = [this](const uint8_t* d, size_t n, uint32_t rtpTimestamp) {
            const uint64_t pktEpoch = sessionEpoch.load(std::memory_order_acquire);
            shareLoftAudio(d, n, rtpTimestamp);
            if (++audioPackets == 1) XC_LOGI("first audio packet: %zu bytes (timestamp %u)", n, rtpTimestamp);
            std::lock_guard<std::mutex> lock(audioMutex_);
            const uint64_t arrival = platform::nowMs();
            const uint64_t holdThreshMs =
                (audioPacketMs_.load(std::memory_order_relaxed) <= 10) ? 80u : AudioLatency::kHoldMs;
            if (lastAudioArrivalMs_ && arrival - lastAudioArrivalMs_ >= holdThreshMs)
                pendingHoldMs_ = std::max(pendingHoldMs_, arrival - lastAudioArrivalMs_);
            lastAudioArrivalMs_ = arrival;
            if (audioPackets_.size() < 50) {
                auto it = audioPackets_.end();
                while (it != audioPackets_.begin()) {
                    auto prev = it - 1;
                    if (prev->sessionEpoch != pktEpoch) break;
                    int32_t diff = static_cast<int32_t>(rtpTimestamp - prev->rtpTimestamp);
                    if (diff >= 0) break;
                    it = prev;
                }
                audioPackets_.insert(it, {std::vector<uint8_t>(d, d + n), rtpTimestamp, pktEpoch});
            }
            audioCv.notify_one();
        };
        // xCloud's motors are 0..100 percent, like the web client's
        // dual-rumble effect (left = strong, right = weak). The trigger
        // motors (impulse triggers) become the adaptive triggers vibrating.
        cb.vibration = [this](const stream::Vibration& v) {
            // The first few, and the first few with the triggers (rarer: does
            // the service send them at all for a game?).
            bool triggers = v.leftTrigger || v.rightTrigger;
            if (++vibrations <= 5 || (triggers && ++triggerVibrations <= 5))
                XC_LOGI("vibration %u/%u/%u/%u for %ums (pad %u)", v.leftMotor, v.rightMotor, v.leftTrigger,
                        v.rightTrigger, v.durationMs, v.gamepadIndex);
            auto scale = [](uint8_t pct) { return static_cast<uint8_t>(std::min<int>(pct, 100) * 255 / 100); };
            input::setRumble(scale(v.leftMotor), scale(v.rightMotor), v.durationMs, v.gamepadIndex);
            input::setTriggerRumble(scale(v.leftTrigger), scale(v.rightTrigger), v.durationMs, v.gamepadIndex);
        };
        cb.titleFocus = [this](bool focused) {
            const auto next = focused ? TitleFocus::Focused : TitleFocus::Unfocused;
            if (titleFocus.exchange(next) != next) XC_LOGI("title %s the focus", focused ? "has" : "lost");
        };
        cb.remoteCursor = [this](bool visible) {
            remoteCursorVisible.store(visible, std::memory_order_release);
        };
        cb.idleWarning = [](int seconds) {
            platform::notify(ui::trf(ui::Str::IdleWarning, std::to_string(seconds)));
        };
        cb.closed = [this](const std::string& reason, bool recoverable, stream::SessionEndCause cause) {
            if (std::string res = platform::diagnostics(); !res.empty())
                XC_LOGI("resources at stream close: %s", res.c_str());
            // A lost connection: the worker's tick() reconnects when supported. The server
            // ending the session (or no game left) ends the stream.
            if (recoverable && running && signaling.transportConfig().supportsReconnect) {
                if (!reconnecting.exchange(true)) XC_LOGW("connection lost (%s): reconnecting", reason.c_str());
            } else {
                end(reason, cause);
            }
        };
        // With the console's keyboard, the game's text fields use it;
        // otherwise the server draws the Xbox keyboard into the picture.
        if (platform::systemKeyboardAvailable()) {
            cb.textInput = [this](const stream::TextInputRequest& req) { enqueueTextInput(req); };
            cb.textInputCancelled = [this](const std::string& id) { cancelTextInput(id); };
        }

        const stream::StreamTransportConfig tcfg = signaling.transportConfig();
        stream::StreamOptions opts;
        // Each setting asks for the best tier of its resolution, like the
        // xbox.com client: the HQ tiers (higher bitrate) and 1440p need Game
        // Pass Ultimate and a market where Microsoft enabled them; elsewhere
        // the plain tier the session asks for first holds.
        opts.resolutionAlias = tcfg.resolutionAlias;
        opts.tierSequence = tierSequence;
        opts.maxBitrate = defaultBitrateForAlias(opts.resolutionAlias, tcfg);
        opts.sdpVideoBitrateKbps = sdpVideoBitrateKbps;
        if (maxBitrateMbps > 0 && maxBitrateMbps < 100) {  // the user's 5..75 Mbps cap: REMB + SDP b=AS
            opts.maxBitrate = static_cast<uint32_t>(std::clamp(maxBitrateMbps, 5, 75)) * 1000000u;
            if (!tcfg.clientOpensInput) {
                opts.sdpVideoBitrateKbps = (sdpVideoBitrateKbps > 0)
                    ? sdpVideoBitrateKbps
                    : (static_cast<uint32_t>(std::clamp(maxBitrateMbps, 5, 75)) * 1000u);
            }
        } else if (sdpVideoBitrateKbps > 0 && !tcfg.clientOpensInput) {
            // Profile 1080p (8 Mbps): SDP b=AS:8000 with 12 Mbps REMB ceiling (matches XCloud4 1080p-G8).
            opts.maxBitrate = std::min(opts.maxBitrate, std::max<uint32_t>(sdpVideoBitrateKbps * 1000u + 4000000u, 12000000u));
        }
        if (legacy) opts.keyframeIntervalSec = 5;
        opts.allowHevc = tcfg.remoteOffersFirst && !tcfg.requiresXboxHandshake && preferHwDecode &&
                         !isLoftRtcHostActive() && media::VideoDecoder::supportsHardwareHevc();
        opts.simulatedVideoLoss = simulatedLoss;
        if (const char* loss = std::getenv("XC_SIM_LOSS")) opts.simulatedVideoLoss = std::atoi(loss);
        callbacks = cb;
        {
            std::lock_guard<std::mutex> lock(resMutex);
            options = opts;
            desiredResolutionAlias = opts.resolutionAlias;
            plainTierPinned = (!signaling.isHome() &&
                               (opts.resolutionAlias == "720" || opts.resolutionAlias == "1080"));
            resPhase = ResSwitchPhase::None;
            pendingResolutionTier.clear();
            resTargetAlias.clear();
            res1080ArrivedMs = 0;
            resDecodedBaseline = 0;
            upshiftFallbackReconnects = 0;
            resWasTwoStage = false;
        }
        silentReconnect.store(false, std::memory_order_release);
        const uint64_t initialEpoch = sessionEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
        {
            std::lock_guard<std::mutex> lock(sessionMutex);
            session = std::make_shared<stream::StreamSession>(signaling, sessionCallbacks(initialEpoch), opts);
        }
        running = true;
        if (!platform::startThread(videoThread, [this] { videoLoop(); }) ||
            !platform::startThread(audioThread, [this] { audioLoop(); }, 1u << 20) ||
            !platform::startThread(inputThread, [this] { inputLoop(); }, 256u << 10)) {
            err = "could not start the media threads";
            end(err);
            return false;
        }
        if (!current()->start(err)) {
            end(err);
            return false;
        }
        updateMicState();
        return true;
    }

    // One reconnection attempt (worker thread, from tick()).
    void reconnect(const std::function<void(const char*)>& checkpoint) {
        if (!signaling.transportConfig().supportsReconnect) {
            reconnecting = false;
            end("the connection was lost and couldn't be restored", stream::SessionEndCause::ConnectionLost);
            return;
        }
        if (reconnectAttempts == 0 && !silentReconnect.load(std::memory_order_acquire))
            platform::notify(ui::tr(ui::Str::Reconnecting));
        if (++reconnectAttempts > 20) {
            end("the connection was lost and couldn't be restored", stream::SessionEndCause::ConnectionLost);
            return;
        }
        // Only while the cloud session is still there to connect to.
        bool shouldWait = false;
        std::string err;
        if (checkpoint) checkpoint("player.reconnect: session state");
        if (!signaling.pollSessionAlive(shouldWait, err)) {
            if (err.rfind("the session ended on the server", 0) == 0) {
                const auto cause = err.find("KickForOutOfStreamingTime") != std::string::npos
                                       ? stream::SessionEndCause::StreamingTimeExpired
                                       : stream::SessionEndCause::Other;
                end(err, cause);
                return;
            }
            XC_LOGW("reconnect %d: no session state (%s)", reconnectAttempts, err.c_str());
            return;  // the network may not be back yet
        }
        if (shouldWait) {
            // Being set up again: wait. A home Xbox's session that dropped
            // stays there for good: a new session is started instead (the
            // caller does it; the game goes on on the console meanwhile).
            XC_LOGI("reconnect %d: session %s, waiting", reconnectAttempts, err.c_str());
            if (signaling.isHome() && reconnectAttempts >= 4) end("the connection was lost and couldn't be restored");
            return;
        }
        const uint64_t nextEpoch = sessionEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
        std::shared_ptr<stream::StreamSession> old;
        {
            std::lock_guard<std::mutex> lock(sessionMutex);
            old.swap(session);
        }
        if (checkpoint) checkpoint("player.reconnect: close old session");
        if (old) old->close();
        if (checkpoint) checkpoint("player.reconnect: release old session");
        old.reset();
        stream::StreamOptions opts;
        std::string optsPending;
        {
            std::lock_guard<std::mutex> lock(resMutex);
            opts = options;
            optsPending = pendingResolutionTier;
            reconnectInFlight = true;
            reconnectInFlightAlias = opts.resolutionAlias;
        }
        opts.connectTimeoutMs = 8000;
        signaling.setReconnectResolutionAlias(opts.resolutionAlias);
        auto next = std::make_shared<stream::StreamSession>(signaling, sessionCallbacks(nextEpoch), opts);
        // Cleared first: the new session's own failure must count again.
        reconnecting = false;
        if (checkpoint) checkpoint("player.reconnect: start new session");
        if (!next->start(err)) {
            XC_LOGW("reconnect %d failed: %s", reconnectAttempts, err.c_str());
            {
                std::lock_guard<std::mutex> lock(resMutex);
                // Re-arm reconnecting BEFORE clearing reconnectInFlight so
                // concurrent requestResolution() never observes both false.
                reconnecting.store(true, std::memory_order_release);
                reconnectInFlight = false;
                reconnectInFlightAlias.clear();
            }
            return;
        }
        {
            std::lock_guard<std::mutex> lock(sessionMutex);
            session = next;
        }
        updateMicState();
        XC_LOGI("reconnected after %d attempt(s)", reconnectAttempts);
        reconnectAttempts = 0;
        silentTicks = 0;
        lastRtpPackets = 0;
        lastAudioPackets = 0;
        ++reconnects;
        keyframeWanted = true;
        const uint64_t now = platform::nowMs();
        const uint64_t decodedNow = decodedFrames.load(std::memory_order_relaxed);
        bool wasSilent = false;
        std::string liveAlias;
        std::string livePending;
        uint32_t liveMaxBitrate = 0;
        bool needSendResolution = false;
        bool needSendMaxBitrate = false;
        {
            std::lock_guard<std::mutex> lock(resMutex);
            const bool pendingAnotherReconnect = reconnecting.load(std::memory_order_acquire);
            wasSilent = pendingAnotherReconnect
                            ? silentReconnect.load(std::memory_order_acquire)
                            : silentReconnect.exchange(false, std::memory_order_acq_rel);
            reconnectInFlight = false;
            reconnectInFlightAlias.clear();
            liveAlias = options.resolutionAlias;
            livePending = pendingResolutionTier;
            liveMaxBitrate = options.maxBitrate;
            const std::string& connectedAlias = pendingAnotherReconnect ? opts.resolutionAlias : liveAlias;
            plainTierPinned = (!signaling.isHome() &&
                               (connectedAlias == "720" || connectedAlias == "1080"));
            resDecodedBaseline = decodedNow;
            if (resPhase == ResSwitchPhase::Upshift1080 || resPhase == ResSwitchPhase::HqReconnect) {
                resPhaseStartMs = now;
                res1080ArrivedMs = 0;
            }
            if (!pendingAnotherReconnect) {
                needSendResolution = (liveAlias != opts.resolutionAlias) || (livePending != optsPending);
                needSendMaxBitrate = (liveMaxBitrate != opts.maxBitrate);
            }
        }
        if (needSendMaxBitrate) {
            next->setMaxBitrate(liveMaxBitrate);
        }
        if (needSendResolution) {
            const std::string wireAlias = livePending.empty() ? liveAlias : std::string("1080");
            XC_LOGI("reconnect: forwarding mid-reconnect resolution change (%s -> %s)",
                    opts.resolutionAlias.c_str(), wireAlias.c_str());
            next->requestResolution(wireAlias);
        }
        if (!wasSilent) platform::notify(ui::tr(ui::Str::Reconnected));
    }

    // Measurements (autoplay "imgtest"): this picture drawn again with each
    // look (upscaler, sharpening), a 1280x720 crop of the 4K output
    // saved for each (img_<name>.ppm). The stream is left with the defaults.
    std::atomic<bool> imageTestWanted{false};
    std::mutex frameTapMutex;
    StreamPlayer::FrameTap frameTap;
    std::atomic<bool> hasFrameTap{false};

    // Video thread only (data channel sends are thread-safe).
    void requestKeyframeIfWanted() {
        uint64_t now = platform::nowMs();
        if (keyframeWanted && now - lastKeyframeRequestMs > 500) {
            auto s = current();
            if (!s) return;
            keyframeWanted = false;
            lastKeyframeRequestMs = now;
            ++keyframeRequests;
            s->requestKeyframe();
        }
    }

    // About once a second (worker thread).
    void tick(const std::function<void(const char*)>& checkpoint) {
        if (!running) return;
        if (reconnecting) return reconnect(checkpoint);
        auto s = current();
        if (!s) return;
        {
            const uint64_t now = platform::nowMs();
            const uint32_t sz = pictureSize.load(std::memory_order_acquire);
            const int curW = static_cast<int>(sz >> 16);
            const int curH = static_cast<int>(sz & 0xFFFFu);
            const uint64_t curDecoded = decodedFrames.load(std::memory_order_relaxed);
            const uint32_t curReconnects = reconnects.load(std::memory_order_relaxed);
            const bool isHome = signaling.isHome();
            const bool supportsReconnect = signaling.transportConfig().supportsReconnect;

            std::string upgradeTarget;
            bool triggerSilentHq = false;
            bool triggerSilent1080Fallback = false;
            {
                std::lock_guard<std::mutex> lock(resMutex);
                const uint64_t elapsed = now >= resPhaseStartMs ? (now - resPhaseStartMs) : 0;
                const bool hasFreshFrame = curDecoded > resDecodedBaseline;

                switch (resPhase) {
                case ResSwitchPhase::None:
                    // Safety net: if 1920x1080 arrived late (e.g. after a previous timeout abort)
                    // while the user's desired tier is still HQ/1440 on a plain-tier-pinned xCloud
                    // session, run the silent HQ reconnect now to unlock 18-19 Mbps.
                    if (hasFreshFrame && curW >= 1920 && curH >= 1080 && plainTierPinned &&
                        StreamPlayer::needsSilentHqReconnect(desiredResolutionAlias, true, isHome, supportsReconnect)) {
                        upgradeTarget = desiredResolutionAlias;
                        options.resolutionAlias = upgradeTarget;
                        resTargetAlias = upgradeTarget;
                        res1080ArrivedMs = 0;
                        resDecodedBaseline = curDecoded;
                        resPhase = ResSwitchPhase::HqReconnect;
                        resPhaseStartMs = now;
                        resWasTwoStage = false;
                        resReconnectsAtStart = curReconnects;
                        triggerSilentHq = true;
                    }
                    break;

                case ResSwitchPhase::Downshift720:
                    if (hasFreshFrame && curH > 0 && curH <= 720) {
                        resPhase = ResSwitchPhase::Done;
                        resDoneUntilMs = now + 1200;
                    } else if (elapsed >= kDownshiftTimeoutMs) {
                        resPhase = ResSwitchPhase::None;
                    }
                    break;

                case ResSwitchPhase::Upshift1080:
                    if (hasFreshFrame && curW >= 1920 && curH >= 1080) {
                        if (!pendingResolutionTier.empty()) {
                            upgradeTarget = std::move(pendingResolutionTier);
                            pendingResolutionTier.clear();
                            options.resolutionAlias = upgradeTarget;
                            resTargetAlias = upgradeTarget;
                            res1080ArrivedMs = 0;
                            resDecodedBaseline = curDecoded;
                            if (supportsReconnect && !isHome) {
                                resPhase = ResSwitchPhase::HqReconnect;
                                resPhaseStartMs = now;
                                resWasTwoStage = true;
                                resReconnectsAtStart = curReconnects;
                                triggerSilentHq = true;
                            } else if (upgradeTarget == "1440") {
                                resPhase = ResSwitchPhase::Upshift1080;
                                resPhaseStartMs = now;
                                res1080ArrivedMs = now;
                            } else {
                                resPhase = ResSwitchPhase::Done;
                                resDoneUntilMs = now + 1200;
                            }
                        } else if (resTargetAlias == "1440") {
                            if (curH >= 1440) {
                                resPhase = ResSwitchPhase::Done;
                                resDoneUntilMs = now + 1200;
                            } else {
                                if (res1080ArrivedMs == 0) res1080ArrivedMs = now;
                                if (now - res1080ArrivedMs >= k1440GraceWindowMs ||
                                    elapsed >= kUpshiftNoReconnectTimeoutMs) {
                                    resPhase = ResSwitchPhase::Done;
                                    resDoneUntilMs = now + 1200;
                                }
                            }
                        } else {
                            resPhase = ResSwitchPhase::Done;
                            resDoneUntilMs = now + 1200;
                        }
                    } else if (curH > 0 && curH <= 720 && supportsReconnect && !isHome) {
                        if (upshiftFallbackReconnects == 0 && elapsed >= inbandUpshiftTimeoutMs) {
                            ++upshiftFallbackReconnects;
                            // Keep options.resolutionAlias = "1080" and preserve pendingResolutionTier
                            // so "1080HQ"/"1440" is never sent directly while still at <= 720p.
                            options.resolutionAlias = "1080";
                            plainTierPinned = true;
                            resPhaseStartMs = now;
                            resReconnectsAtStart = curReconnects;
                            resDecodedBaseline = curDecoded;
                            triggerSilent1080Fallback = true;
                        } else if (upshiftFallbackReconnects >= 1 &&
                                   curReconnects > resReconnectsAtStart &&
                                   elapsed >= postReconnectUpshiftTimeoutMs) {
                            XC_LOGW("resolution upshift to %s stayed at %dp after silent 1080 reconnect; aborting",
                                    resTargetAlias.c_str(), curH);
                            pendingResolutionTier.clear();
                            resPhase = ResSwitchPhase::None;
                        }
                    } else if (elapsed >= kUpshiftNoReconnectTimeoutMs) {
                        pendingResolutionTier.clear();
                        resPhase = ResSwitchPhase::None;
                    }
                    break;

                case ResSwitchPhase::HqReconnect: {
                    const int targetH = (resTargetAlias == "1440") ? 1440 : 1080;
                    const bool reconnected = curReconnects > resReconnectsAtStart;
                    if (reconnected && hasFreshFrame && curH >= targetH) {
                        resPhase = ResSwitchPhase::Done;
                        resDoneUntilMs = now + 1400;
                    } else if (reconnected && hasFreshFrame && resTargetAlias == "1440" && curH >= 1080) {
                        if (res1080ArrivedMs == 0) res1080ArrivedMs = now;
                        if (now - res1080ArrivedMs >= k1440GraceWindowMs) {
                            XC_LOGI("resolution switch to 1440 settled at %dx%d after grace window", curW, curH);
                            resPhase = ResSwitchPhase::Done;
                            resDoneUntilMs = now + 1400;
                        }
                    } else if (elapsed >= kHqReconnectTimeoutMs) {
                        XC_LOGW("resolution switch to %s timed out in HqReconnect at %dx%d",
                                resTargetAlias.c_str(), curW, curH);
                        resPhase = ResSwitchPhase::None;
                    }
                    break;
                }

                case ResSwitchPhase::Done:
                    if (now >= resDoneUntilMs) {
                        resPhase = ResSwitchPhase::None;
                    }
                    break;
                }
            }
            if (triggerSilentHq) {
                XC_LOGI("resolution upshift reached %dx%d: triggering silent WebRTC reconnect for %s",
                        curW, curH, upgradeTarget.c_str());
                s.reset();
                silentReconnect.store(true, std::memory_order_release);
                reconnecting.store(true, std::memory_order_release);
                return reconnect(checkpoint);
            }
            if (triggerSilent1080Fallback) {
                XC_LOGW("resolution upshift in-band 1080 timed out at %dx%d: triggering silent WebRTC reconnect with 1080 (pending=%s)",
                        curW, curH, resTargetAlias.c_str());
                s.reset();
                silentReconnect.store(true, std::memory_order_release);
                reconnecting.store(true, std::memory_order_release);
                return reconnect(checkpoint);
            }
            if (!upgradeTarget.empty()) {
                XC_LOGI("resolution upshift reached %dx%d: upgrading tier to %s",
                        curW, curH, upgradeTarget.c_str());
                s->requestResolution(upgradeTarget);
            }
        }
        s->tick(checkpoint);
        // xCloud sends video all the time, even for a still picture: three
        // seconds without a packet is a dead connection, long before WebRTC
        // notices. With the sound still coming, the connection is alive and
        // the picture only paused (a home Xbox does it while a game starts
        // and switches display modes): up to 15 s then.
        uint64_t packets = s->videoStats().packets;
        uint64_t audio = audioPackets;
        bool audioAlive = audio != lastAudioPackets;
        lastAudioPackets = audio;
        silentTicks = packets == lastRtpPackets ? silentTicks + 1 : 0;
        lastRtpPackets = packets;
        const bool canReconnect = signaling.transportConfig().supportsReconnect;
        switch (StreamPlayer::evaluateMediaWatchdog(canReconnect, audioAlive, packets, silentTicks)) {
            case StreamPlayer::MediaWatchdogAction::Reconnect:
                if (!reconnecting.exchange(true))
                    XC_LOGW("no video for %d s%s: reconnecting", silentTicks, audioAlive ? " (sound still coming)" : "");
                break;
            case StreamPlayer::MediaWatchdogAction::RequestKeyframe:
                XC_LOGW("gfn media watchdog: no video for %d s%s; requesting keyframe",
                        silentTicks, audioAlive ? " (sound still coming)" : "");
                s->requestKeyframe();
                break;
            case StreamPlayer::MediaWatchdogAction::EndStream:
                XC_LOGW("gfn media watchdog: no video for %d s%s; ending stream",
                        silentTicks, audioAlive ? " (sound still coming)" : "");
                end(audioAlive ? "video stream stalled (no video packets received)"
                               : "connection lost (no media received)",
                    stream::SessionEndCause::ConnectionLost);
                break;
            case StreamPlayer::MediaWatchdogAction::None:
                break;
        }
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(resMutex);
            pendingResolutionTier.clear();
        }
        end("stopped");
        if (auto s = current()) s->close();
        if (inputThread.joinable()) inputThread.join();
        if (videoThread.joinable()) videoThread.join();
        if (audioThread.joinable()) audioThread.join();
        snapshotter.stop();
        std::shared_ptr<stream::StreamSession> last;
        {
            std::lock_guard<std::mutex> lock(sessionMutex);
            if (session) {
                const auto& v = session->videoStats();
                finalRtpPackets = v.packets;
                finalRtpLost = v.lost;
                finalRtpRecovered = v.recovered;
                finalRtpNacks = v.nacks;
                finalRtpDroppedFrames = v.framesDropped;
                finalRtpHolds = v.holds;
                finalKeyframeRequests = v.keyframeRequests;
                hasFinalRtpStats = true;
            }
            last = std::move(session);
        }
        last.reset();  // its teardown waits for libdatachannel's callbacks: not under the lock
        closeMic();
        media::audioStop();
        for (int i = 0; i < input::kMaxPads; ++i) {
            input::setRumble(0, 0, 0, i);
            input::setTriggerRumble(0, 0, 0, i);
        }
    }
};

namespace {
struct StreamPlayerTestOps {
    std::function<void(std::shared_ptr<stream::StreamSession>)> attachSession;
    std::function<void(const std::function<void()>&)> lockMutex;
    std::function<void()> pushFrame;
    std::function<void()> popFrame;
    std::function<void(const stream::TextInputRequest&)> pushText;
    std::function<void(const std::string&)> cancelText;
    std::function<void(uint64_t, uint64_t)> setResTimeouts;
};

std::atomic<bool> g_streamPlayerTestHooksEnabled{false};
std::mutex g_streamPlayerTestMutex;
std::unordered_map<const StreamPlayer*, StreamPlayerTestOps> g_streamPlayerTestOps;

StreamPlayerTestOps findTestOps(const StreamPlayer& player) {
    std::lock_guard<std::mutex> lock(g_streamPlayerTestMutex);
    auto it = g_streamPlayerTestOps.find(&player);
    return it != g_streamPlayerTestOps.end() ? it->second : StreamPlayerTestOps{};
}
}  // namespace

StreamPlayer::StreamPlayer(stream::IStreamSignaling& signaling) : impl_(std::make_unique<Impl>(signaling)) {
    if (g_streamPlayerTestHooksEnabled.load(std::memory_order_acquire)) {
        Impl* raw = impl_.get();
        StreamPlayerTestOps ops;
        ops.attachSession = [raw](std::shared_ptr<stream::StreamSession> s) {
            std::lock_guard<std::mutex> lock(raw->sessionMutex);
            raw->session = std::move(s);
        };
        ops.lockMutex = [raw](const std::function<void()>& fn) {
            std::lock_guard<std::mutex> lock(raw->mutex);
            if (fn) fn();
        };
        ops.pushFrame = [raw]() {
            std::lock_guard<std::mutex> lock(raw->mutex);
            raw->frames.push_back({{0x00, 0x00, 0x00, 0x01, 0x65}, 1, 0.0, 0, 0});
            raw->queuedBytes += raw->frames.back().data.size();
            raw->queuedFrames.store(raw->frames.size(), std::memory_order_relaxed);
        };
        ops.popFrame = [raw]() {
            std::lock_guard<std::mutex> lock(raw->mutex);
            if (!raw->frames.empty()) {
                raw->queuedBytes -= std::min(raw->queuedBytes, raw->frames.front().data.size());
                raw->frames.pop_front();
            }
            raw->queuedFrames.store(raw->frames.size(), std::memory_order_relaxed);
        };
        ops.pushText = [raw](const stream::TextInputRequest& req) { raw->enqueueTextInput(req); };
        ops.cancelText = [raw](const std::string& id) { raw->cancelTextInput(id); };
        ops.setResTimeouts = [raw](uint64_t inbandMs, uint64_t postReconnectMs) {
            std::lock_guard<std::mutex> lock(raw->resMutex);
            raw->inbandUpshiftTimeoutMs = inbandMs;
            raw->postReconnectUpshiftTimeoutMs = postReconnectMs;
        };
        std::lock_guard<std::mutex> lock(g_streamPlayerTestMutex);
        g_streamPlayerTestOps[this] = std::move(ops);
    }
}

StreamPlayer::StreamPlayer(xcloud::GssvClient& gssv)
    : StreamPlayer(static_cast<stream::IStreamSignaling&>(gssv)) {}
StreamPlayer::~StreamPlayer() {
    if (g_streamPlayerTestHooksEnabled.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_streamPlayerTestMutex);
        g_streamPlayerTestOps.erase(this);
    }
    impl_->stop();
}

bool StreamPlayer::start(std::string& err) { return impl_->start(err); }
void StreamPlayer::setOutputEnabled(bool enabled) {
    if (impl_->outputEnabled.exchange(enabled) != enabled && enabled)
        impl_->updateMicState();
}
bool StreamPlayer::running() const { return impl_->running; }
bool StreamPlayer::hasDecodedVideo() const { return impl_->decodedFrames.load() != 0; }

std::string StreamPlayer::endReason() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->endReason;
}

stream::SessionEndCause StreamPlayer::endCause() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->endCause;
}

void StreamPlayer::sendInput(const input::ControllerState& p, int index) {
    if (!impl_->running || index < 0 || index >= input::kMaxPads) return;
    stream::GamepadFrame f;
    f.index = static_cast<uint8_t>(index);
    auto set = [&](bool on, uint16_t bit) {
        if (on) f.buttons |= bit;
    };
    set(p.btnA, stream::kA);
    set(p.btnB, stream::kB);
    set(p.btnX, stream::kX);
    set(p.btnY, stream::kY);
    set(p.dpadUp, stream::kDPadUp);
    set(p.dpadDown, stream::kDPadDown);
    set(p.dpadLeft, stream::kDPadLeft);
    set(p.dpadRight, stream::kDPadRight);
    set(p.btnL1, stream::kLeftShoulder);
    set(p.btnR1, stream::kRightShoulder);
    set(p.btnL3, stream::kLeftThumb);
    set(p.btnR3, stream::kRightThumb);
    set(p.btnOptions, stream::kMenu);
    set(p.btnTouchpad, stream::kView);
    set(p.btnNexus, stream::kNexus);
    f.leftX = p.leftStickX;
    f.leftY = -p.leftStickY;  // pad: +down; wire: +up
    f.rightX = p.rightStickX;
    f.rightY = -p.rightStickY;
    f.leftTrigger = p.triggerL2;
    f.rightTrigger = p.triggerR2;
#ifdef XC_FRAME_INTERP_BUILT
    if (media::g_interpWanted.load(std::memory_order_relaxed) && index >= 0 && index < input::kMaxPads) {
        static media::InputWatch watch[input::kMaxPads];
        media::InputWatch& w = watch[index];
        const uint64_t now = media::interpNowMs();
        const bool moving = std::hypot(f.leftX, f.leftY) > 0.3f || std::hypot(f.rightX, f.rightY) > 0.3f ||
                            f.leftTrigger > 0.3f || f.rightTrigger > 0.3f || f.buttons != 0;
        const bool backLeft = w.turned(w.left, f.leftX, f.leftY, 0.5f, now);
        const bool back = w.turned(w.right, f.rightX, f.rightY, 0.5f, now) || backLeft;
        w.note(moving, back, now);
    }
#endif

    {
        std::lock_guard<std::mutex> lock(impl_->inputMutex);
        impl_->pendingPads[index] = f;
        impl_->pendingPadDirty[index] = true;
    }
    impl_->inputCv.notify_one();
}

void StreamPlayer::setKbmTestHook(std::function<void(const input::KbmInput&)> cb) {
    std::lock_guard<std::mutex> lock(impl_->inputMutex);
    impl_->kbmTestHook = std::move(cb);
}

void StreamPlayer::sendKbm(const input::KbmInput& in) {
    {
        std::function<void(const input::KbmInput&)> hook;
        {
            std::lock_guard<std::mutex> lock(impl_->inputMutex);
            hook = impl_->kbmTestHook;
        }
        if (hook) hook(in);
    }
    if (!impl_->running) return;
    {
        std::lock_guard<std::mutex> lock(impl_->inputMutex);
        if (!in.keys.empty()) {
            for (const auto& k : in.keys) {
                if (impl_->pendingKeys.size() < 128) impl_->pendingKeys.push_back({k.vk, k.pressed});
            }
        }
        if (in.moved) {
#ifdef XC_FRAME_INTERP_BUILT
            if (media::g_interpWanted.load(std::memory_order_relaxed)) {
                static media::InputWatch watch;
                const uint64_t now = media::interpNowMs();
                const bool back = watch.turned(watch.mouse, static_cast<float>(in.dx), static_cast<float>(in.dy), 3.f, now);
                watch.note(in.dx || in.dy || in.buttons, back, now);
            }
#endif
            stream::MouseFrame m;
            m.dx = in.dx * 2;  // as the web client: twice the pointer's movement
            m.dy = in.dy * 2;
            m.wheelY = in.wheel * 120;  // one notch = WHEEL_DELTA (120), as Windows (and the game) count it
            m.buttons = in.buttons;
            if (impl_->pendingMouse.size() < 128) impl_->pendingMouse.push_back(m);
        }
    }
    impl_->inputCv.notify_one();
}

void StreamPlayer::sendMouseAbsolute(int x, int y, int width, int height) {
    if (!impl_->running || width <= 0 || height <= 0) return;
    {
        std::lock_guard<std::mutex> lock(impl_->inputMutex);
        // Coalesce consecutive absolute pointer moves to keep the live cursor crisp.
        if (!impl_->pendingMouseAbs.empty()) {
            impl_->pendingMouseAbs.back() = {x, y, width, height};
        } else {
            impl_->pendingMouseAbs.push_back({x, y, width, height});
        }
    }
    impl_->inputCv.notify_one();
}

bool StreamPlayer::remoteCursorVisible() const {
    return impl_->remoteCursorVisible.load(std::memory_order_acquire);
}

void StreamPlayer::videoSize(int& width, int& height) const {
    const uint32_t sz = impl_->pictureSize.load(std::memory_order_relaxed);
    width = static_cast<int>(sz >> 16);
    height = static_cast<int>(sz & 0xFFFFu);
}

bool StreamPlayer::titleFocused() const { return impl_->titleFocus != Impl::TitleFocus::Unfocused; }

bool StreamPlayer::titleFocusConfirmed() const { return impl_->titleFocus == Impl::TitleFocus::Focused; }

void StreamPlayer::setTouchEnabled(bool on) {
    if (auto s = impl_->current(); s && impl_->running) s->setTouchEnabled(on);
}

void StreamPlayer::setPadConnected(int index, bool connected) {
    if (auto s = impl_->current(); s && impl_->running) s->setGamepadConnected(index, connected);
}

bool StreamPlayer::takeTextInput(stream::TextInputRequest& out) {
    if (!impl_->hasPendingTextRequests.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lock(impl_->textMutex);
    while (!impl_->textRequests.empty()) {
        out = std::move(impl_->textRequests.front());
        impl_->textRequests.pop_front();
        if (!impl_->textWithdrawn.count(out.id)) {
            impl_->hasPendingTextRequests.store(!impl_->textRequests.empty(), std::memory_order_release);
            return true;
        }
    }
    impl_->hasPendingTextRequests.store(false, std::memory_order_release);
    return false;
}

bool StreamPlayer::textInputWithdrawn(const std::string& id) {
    std::lock_guard<std::mutex> lock(impl_->textMutex);
    return impl_->textWithdrawn.count(id) != 0;
}

void StreamPlayer::answerTextInput(const std::string& id, bool accepted, const std::string& text) {
    auto s = impl_->current();
    if (textInputWithdrawn(id) || !s) return;
    XC_LOGI("text input %s", accepted ? "sent" : "cancelled");
    if (accepted)
        s->completeTextInput(id, text);
    else
        s->cancelTextInput(id);
}

void StreamPlayer::requestKeyframe() { impl_->keyframeWanted = true; }

uint32_t StreamPlayer::reconnects() const { return impl_->reconnects; }

void StreamPlayer::requestReconnect() {
    if (!impl_->signaling.transportConfig().supportsReconnect) return;
    const int curH = static_cast<int>(impl_->pictureSize.load(std::memory_order_relaxed) & 0xFFFFu);
    {
        std::lock_guard<std::mutex> lock(impl_->resMutex);
        if (!impl_->desiredResolutionAlias.empty() && (curH == 0 || curH > 720)) {
            impl_->options.resolutionAlias = impl_->desiredResolutionAlias;
            impl_->pendingResolutionTier.clear();
            if (impl_->maxBitrateMbps == 0 && impl_->sdpVideoBitrateKbps == 0) {
                impl_->options.maxBitrate =
                    defaultBitrateForAlias(impl_->desiredResolutionAlias, impl_->signaling.transportConfig());
            }
        }
    }
    if (!impl_->reconnecting.exchange(true)) {
        XC_LOGI("user requested stream reload / reconnect");
    }
}

bool StreamPlayer::isReconnecting() const {
    return impl_->reconnecting.load();
}

void StreamPlayer::simulateDrop() {
    if (auto s = impl_->current()) s->simulateDrop();
}

bool StreamPlayer::needsSilentHqReconnect(const std::string& requestedAlias, bool plainTierPinned,
                                          bool isHome, bool supportsReconnect) {
    return !isHome && supportsReconnect && plainTierPinned &&
           (requestedAlias == "1080HQ" || requestedAlias == "1440");
}

std::string StreamPlayer::stageResolutionUpshift(int currentHeight, const std::string& requestedAlias,
                                                 bool isHome, std::string& pendingTier) {
    if (!isHome && currentHeight > 0 && currentHeight <= 720 &&
        (requestedAlias == "1080HQ" || requestedAlias == "1440")) {
        pendingTier = requestedAlias;
        return "1080";
    }
    pendingTier.clear();
    return requestedAlias;
}

StreamPlayer::ResolutionSwitchStatus StreamPlayer::resolutionSwitchStatus() const {
    ResolutionSwitchStatus st;
    const uint64_t now = platform::nowMs();
    const uint32_t curReconnects = impl_->reconnects.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(impl_->resMutex);
    const bool isReconnectingNow = impl_->reconnecting.load(std::memory_order_acquire) || impl_->reconnectInFlight;
    switch (impl_->resPhase) {
    case Impl::ResSwitchPhase::None:
        return st;
    case Impl::ResSwitchPhase::Downshift720: {
        const uint64_t elapsed = now >= impl_->resPhaseStartMs ? (now - impl_->resPhaseStartMs) : 0;
        st.active = true;
        st.progress = std::clamp(static_cast<float>(0.10 + 0.82 * (1.0 - std::exp(-2.2 * static_cast<double>(elapsed) / 2200.0))),
                                 0.10f, 0.92f);
        st.targetAlias = impl_->resTargetAlias;
        return st;
    }
    case Impl::ResSwitchPhase::Upshift1080: {
        const uint64_t elapsed = now >= impl_->resPhaseStartMs ? (now - impl_->resPhaseStartMs) : 0;
        st.active = true;
        st.reloading = isReconnectingNow;
        st.waitingServer = !st.reloading;
        if (!impl_->pendingResolutionTier.empty()) {
            const double base = impl_->upshiftFallbackReconnects > 0 ? 0.38 : 0.06;
            const double span = 0.72 - base;
            st.progress = std::clamp(static_cast<float>(base + span * (1.0 - std::exp(-2.0 * static_cast<double>(elapsed) / 15000.0))),
                                     0.06f, 0.72f);
        } else {
            st.progress = std::clamp(static_cast<float>(0.06 + 0.86 * (1.0 - std::exp(-2.0 * static_cast<double>(elapsed) / 15000.0))),
                                     0.06f, 0.92f);
        }
        st.targetAlias = impl_->resTargetAlias;
        return st;
    }
    case Impl::ResSwitchPhase::HqReconnect: {
        const uint64_t elapsed = now >= impl_->resPhaseStartMs ? (now - impl_->resPhaseStartMs) : 0;
        st.active = true;
        st.reloading = isReconnectingNow || curReconnects <= impl_->resReconnectsAtStart;
        st.waitingServer = !st.reloading;
        st.targetAlias = impl_->resTargetAlias;
        if (impl_->resWasTwoStage) {
            st.progress = std::clamp(static_cast<float>(0.72 + 0.24 * (1.0 - std::exp(-2.2 * static_cast<double>(elapsed) / 3500.0))),
                                     0.72f, 0.96f);
        } else {
            st.progress = std::clamp(static_cast<float>(0.12 + 0.83 * (1.0 - std::exp(-2.2 * static_cast<double>(elapsed) / 3500.0))),
                                     0.12f, 0.95f);
        }
        return st;
    }
    case Impl::ResSwitchPhase::Done:
        if (now < impl_->resDoneUntilMs) {
            st.active = true;
            st.completed = true;
            st.progress = 1.0f;
            st.targetAlias = impl_->resTargetAlias;
        }
        return st;
    }
    return st;
}

void StreamPlayer::requestResolution(const std::string& alias) {
    const int curH = static_cast<int>(impl_->pictureSize.load(std::memory_order_relaxed) & 0xFFFFu);
    const uint64_t curDecoded = impl_->decodedFrames.load(std::memory_order_relaxed);
    const uint64_t now = platform::nowMs();
    const bool isHome = impl_->signaling.isHome();
    const auto tcfg = impl_->signaling.transportConfig();
    const bool canReconnect = tcfg.supportsReconnect;
    const auto isHqAlias = [](const std::string& a) { return a == "1080HQ" || a == "1440"; };
    std::string deferred;
    std::string immediate;
    bool triggerSilentReconnect = false;
    {
        std::lock_guard<std::mutex> lock(impl_->resMutex);
        // If an HQ WebRTC reconnect is already queued or in flight (e.g. repeated
        // 1080HQ request while next->start() is still completing, or switching
        // 1080HQ <-> 1440 mid-reconnect), coalesce onto that reconnect instead of
        // setting reconnecting=true again and causing a back-to-back double reconnect.
        const bool reconnectActive = impl_->reconnecting.load(std::memory_order_acquire) || impl_->reconnectInFlight;
        const std::string& activeAlias =
            impl_->reconnectInFlight ? impl_->reconnectInFlightAlias : impl_->options.resolutionAlias;
        if (reconnectActive && !isHome && isHqAlias(alias) && isHqAlias(activeAlias) &&
            impl_->pendingResolutionTier.empty()) {
            impl_->desiredResolutionAlias = alias;
            impl_->options.resolutionAlias = alias;
            impl_->resTargetAlias = alias;
            if (impl_->resPhase != Impl::ResSwitchPhase::HqReconnect) {
                impl_->resPhase = Impl::ResSwitchPhase::HqReconnect;
                impl_->resPhaseStartMs = now;
                impl_->res1080ArrivedMs = 0;
                impl_->resDecodedBaseline = curDecoded;
                impl_->resWasTwoStage = false;
                impl_->resReconnectsAtStart = impl_->reconnects.load(std::memory_order_relaxed);
            }
            if (impl_->maxBitrateMbps == 0 && impl_->sdpVideoBitrateKbps == 0) {
                impl_->options.maxBitrate = defaultBitrateForAlias(alias, tcfg);
            }
            return;
        }
        impl_->desiredResolutionAlias = alias;
        immediate = stageResolutionUpshift(curH, alias, isHome, impl_->pendingResolutionTier);
        deferred = impl_->pendingResolutionTier;
        impl_->res1080ArrivedMs = 0;
        impl_->resDecodedBaseline = curDecoded;
        impl_->upshiftFallbackReconnects = 0;
        impl_->resTargetAlias = alias;
        if (impl_->maxBitrateMbps == 0 && impl_->sdpVideoBitrateKbps == 0) {
            impl_->options.maxBitrate = defaultBitrateForAlias(alias, tcfg);
        }
        if (!deferred.empty()) {
            // Case A: <= 720p on cloud xCloud requesting 1080HQ/1440 -> stage plain "1080" first.
            impl_->plainTierPinned = true;
            impl_->options.resolutionAlias = "1080";
            impl_->resPhase = Impl::ResSwitchPhase::Upshift1080;
            impl_->resPhaseStartMs = now;
            impl_->resWasTwoStage = true;
            impl_->resReconnectsAtStart = impl_->reconnects.load(std::memory_order_relaxed);
        } else if (needsSilentHqReconnect(alias, impl_->plainTierPinned, isHome, canReconnect)) {
            // Case B: already > 720p (or unknown) on plain-tier-pinned xCloud -> silent WebRTC reconnect.
            impl_->options.resolutionAlias = alias;
            impl_->resPhase = Impl::ResSwitchPhase::HqReconnect;
            impl_->resPhaseStartMs = now;
            impl_->resWasTwoStage = false;
            impl_->resReconnectsAtStart = impl_->reconnects.load(std::memory_order_relaxed);
            impl_->silentReconnect.store(true, std::memory_order_release);
            impl_->reconnecting.store(true, std::memory_order_release);
            triggerSilentReconnect = true;
        } else if (alias == "720") {
            // Case C: downshift to 720p.
            if (!isHome) impl_->plainTierPinned = true;
            impl_->options.resolutionAlias = "720";
            if (curH == 0 || curH > 720) {
                impl_->resPhase = Impl::ResSwitchPhase::Downshift720;
                impl_->resPhaseStartMs = now;
                impl_->resWasTwoStage = false;
            } else if (impl_->resPhase != Impl::ResSwitchPhase::None) {
                impl_->resPhase = Impl::ResSwitchPhase::Done;
                impl_->resDoneUntilMs = now + 900;
            }
        } else if (alias == "1080") {
            // Case D: plain 1080p.
            if (!isHome) impl_->plainTierPinned = true;
            impl_->options.resolutionAlias = "1080";
            if (curH > 0 && curH <= 720) {
                impl_->resPhase = Impl::ResSwitchPhase::Upshift1080;
                impl_->resPhaseStartMs = now;
                impl_->resWasTwoStage = false;
                impl_->resReconnectsAtStart = impl_->reconnects.load(std::memory_order_relaxed);
            } else {
                impl_->resPhase = Impl::ResSwitchPhase::Done;
                impl_->resDoneUntilMs = now + 1000;
            }
        } else {
            // Case E: already on HQ or Home console requesting 1080HQ/1440.
            impl_->options.resolutionAlias = alias;
            if ((alias == "1440" && curH > 0 && curH < 1440) || (curH > 0 && curH <= 720)) {
                impl_->resPhase = Impl::ResSwitchPhase::Upshift1080;
                impl_->resPhaseStartMs = now;
                impl_->resWasTwoStage = false;
                impl_->resReconnectsAtStart = impl_->reconnects.load(std::memory_order_relaxed);
            } else {
                impl_->resPhase = Impl::ResSwitchPhase::Done;
                impl_->resDoneUntilMs = now + 1000;
            }
        }
    }
    if (triggerSilentReconnect) {
        XC_LOGI("resolution promotion to %s from plain tier (%dp): triggering silent WebRTC reconnect",
                alias.c_str(), curH);
        return;
    }
    if (!deferred.empty()) {
        XC_LOGI("resolution upshift from %dp: requesting %s first, deferring %s until 1080p arrives",
                curH, immediate.c_str(), deferred.c_str());
    }
    if (auto s = impl_->current()) s->requestResolution(immediate);
}

StreamPlayer::MediaWatchdogAction StreamPlayer::evaluateMediaWatchdog(
    bool supportsReconnect, bool audioAlive, uint64_t totalPackets, int silentTicks) {
    if (silentTicks <= 0) return MediaWatchdogAction::None;
    if (supportsReconnect) {
        const int limit = audioAlive ? 15 : 3;
        return silentTicks >= limit ? MediaWatchdogAction::Reconnect : MediaWatchdogAction::None;
    }
    const int endLimit = (totalPackets > 0) ? (audioAlive ? 20 : 10) : (audioAlive ? 25 : 15);
    if (silentTicks >= endLimit) return MediaWatchdogAction::EndStream;
    const int firstKfTick = (totalPackets > 0) ? 2 : 4;
    if (silentTicks >= firstKfTick && (silentTicks % 2 == 0)) return MediaWatchdogAction::RequestKeyframe;
    return MediaWatchdogAction::None;
}

void StreamPlayer::tick(const std::function<void(const char*)>& checkpoint) { impl_->tick(checkpoint); }

void StreamPlayer::dumpVideo(const std::string& path, int seconds) {
    // Before start(): only the video thread touches the file afterwards.
    impl_->dumpFile = std::fopen(path.c_str(), "wb");
    impl_->dumpUntilMs = platform::nowMs() + static_cast<uint64_t>(seconds) * 1000u;
    XC_LOGI("dumping video to %s: %s", path.c_str(), impl_->dumpFile ? "ok" : "failed");
}

void StreamPlayer::requestImageTest() { impl_->imageTestWanted = true; }

bool StreamPlayer::startRecording(int seconds) {
    if (!impl_->recorder.start(platform::dataDir(), std::clamp(seconds, 5, 3600))) return false;
    impl_->keyframeWanted = true;  // the file starts at a picture that decodes on its own
    return true;
}
void StreamPlayer::stopRecording() { impl_->recorder.stop(); }
bool StreamPlayer::recordingExpired() const { return impl_->recorder.expired(); }

void StreamPlayer::requestSnapshot(const std::string& path) {
    impl_->snapshotter.request(path);
}
void StreamPlayer::stop() {
    endLoftHostStream();
    impl_->stop();
}

void StreamPlayer::setDecodeThreads(int threads) { impl_->decodeThreads = std::max(1, threads); }
void StreamPlayer::setHwDecodeProbe(bool on) { impl_->hwProbe = on; }
void StreamPlayer::setPreferHwDecode(bool on) { impl_->preferHwDecode = on; }
bool StreamPlayer::preferHwDecode() const { return impl_->preferHwDecode; }

void StreamPlayer::setSdpVideoBitrateKbps(uint32_t kbps) {
    std::lock_guard<std::mutex> lock(impl_->resMutex);
    impl_->sdpVideoBitrateKbps = kbps;
    impl_->options.sdpVideoBitrateKbps = kbps;
}

void StreamPlayer::setMaxBitrate(int mbps) {
    if (mbps <= 0 || mbps >= 100) {
        impl_->maxBitrateMbps = 0;
    } else {
        impl_->maxBitrateMbps = std::clamp(mbps, 5, 75);
    }
    const auto tcfg = impl_->signaling.transportConfig();
    uint32_t bps = 0;
    {
        std::lock_guard<std::mutex> lock(impl_->resMutex);
        const std::string activeAlias = !impl_->resTargetAlias.empty()
                                            ? impl_->resTargetAlias
                                            : (!impl_->options.resolutionAlias.empty() ? impl_->options.resolutionAlias
                                                                                       : tcfg.resolutionAlias);
        if (impl_->maxBitrateMbps > 0) {
            bps = static_cast<uint32_t>(impl_->maxBitrateMbps) * 1000000u;
        } else {
            bps = defaultBitrateForAlias(activeAlias, tcfg);
        }
        impl_->options.maxBitrate = bps;
        if (!tcfg.clientOpensInput) {
            if (impl_->maxBitrateMbps > 0) {
                impl_->options.sdpVideoBitrateKbps = (impl_->sdpVideoBitrateKbps > 0)
                    ? impl_->sdpVideoBitrateKbps
                    : (static_cast<uint32_t>(impl_->maxBitrateMbps) * 1000u);
            } else {
                impl_->options.sdpVideoBitrateKbps = impl_->sdpVideoBitrateKbps;
            }
        }
    }
    if (auto s = impl_->current()) {
        s->setMaxBitrate(bps);
    }
}

void StreamPlayer::setFpsLimit(int fps) {
    impl_->fpsLimit.store((fps == 30 || fps == 60 || fps == 120) ? fps : 0, std::memory_order_relaxed);
}

int StreamPlayer::fpsLimit() const {
    return impl_->fpsLimit.load(std::memory_order_relaxed);
}
void StreamPlayer::setSimulatedLoss(int percent) { impl_->simulatedLoss = std::clamp(percent, 0, 50); }

StreamPlayer::Stats StreamPlayer::stats(const std::function<void(const char*)>& checkpoint) const {
    Stats st;
    st.videoFrames = impl_->videoFrames;
    st.decodedFrames = impl_->decodedFrames;
    st.droppedFrames = impl_->droppedFrames;
    st.audioPackets = impl_->audioPackets;
    st.decodeFailures = impl_->decodeFailures;
    st.queueResets = impl_->queueResets;
    st.keyframeRequests = impl_->keyframeRequests;
    st.vibrations = impl_->vibrations;
    st.lateFrames = impl_->lateFrames;
    st.width = static_cast<int>(impl_->pictureSize >> 16);
    st.height = static_cast<int>(impl_->pictureSize & 0xFFFF);
    st.isHwDecode = impl_->isHwDecode.load();
    // Timings since the previous call.
    uint64_t dc = impl_->decodeCalls.exchange(0), du = impl_->decodeUs.exchange(0);
    uint64_t rc = impl_->drawCalls.exchange(0), ru = impl_->drawUs.exchange(0);
    st.decodeAvgUs = dc ? du / dc : 0;
    st.decodeMaxUs = impl_->decodeMaxUs.exchange(0);
    uint64_t qn = impl_->qpCount.exchange(0), qs = impl_->qpSumX100.exchange(0);
    st.qpAvg = qn ? qs / 100.0 / static_cast<double>(qn) : -1;
    st.drawAvgUs = rc ? ru / rc : 0;
    st.drawMaxUs = impl_->drawMaxUs.exchange(0);
    uint64_t dn = impl_->displayCount.exchange(0), du2 = impl_->displayUs.exchange(0);
    st.displayAvgUs = dn ? du2 / dn : 0;
    st.displayMaxUs = impl_->displayMaxUs.exchange(0);
    uint64_t gn = impl_->glassCount.exchange(0), gu = impl_->glassUs.exchange(0);
    st.glassAvgUs = gn ? gu / gn : 0;
    st.glassMaxUs = impl_->glassMaxUs.exchange(0);
    if (checkpoint) checkpoint("player.stats: session lock");
    if (auto s = impl_->current()) {
        if (checkpoint) checkpoint("player.stats: video counters");
        const auto& v = s->videoStats();
        st.rtpPackets = v.packets;
        st.rtpLost = v.lost;
        st.rtpRecovered = v.recovered;
        st.rtpNacks = v.nacks;
        st.rtpDroppedFrames = v.framesDropped;
        st.rtpGapMs = v.maxGapMs.exchange(0), st.rtpBurst = v.maxBurst.exchange(0), st.rtpLateMs = v.maxLateMs.exchange(0);
        st.rtpHolds = v.holds, st.rtpHoldMs = v.holdMs.exchange(0);
        st.keyframeRequests += v.keyframeRequests;
        st.rtpKbps = v.receiveRate / 1000;
        if (checkpoint) checkpoint("player.stats: WebRTC round-trip time");
        st.rttMs = s->rttMs();
        st.rembKbps = v.estimate / 1000;
    } else if (impl_->hasFinalRtpStats) {
        st.rtpPackets = impl_->finalRtpPackets;
        st.rtpLost = impl_->finalRtpLost;
        st.rtpRecovered = impl_->finalRtpRecovered;
        st.rtpNacks = impl_->finalRtpNacks;
        st.rtpDroppedFrames = impl_->finalRtpDroppedFrames;
        st.rtpHolds = impl_->finalRtpHolds;
        st.keyframeRequests += impl_->finalKeyframeRequests;
    }
    if (checkpoint) checkpoint("player.stats: video queue lock");
    st.queued = impl_->queuedFrames.load(std::memory_order_relaxed);
    return st;
}

void StreamPlayer::switchDecoder(bool hardware) { impl_->decoderSwitch = hardware ? 1 : 0; }

void StreamPlayer::recreateHwDecoder() { impl_->hwRecreate = true; }

void StreamPlayer::setTierSequence(const std::string& seq) { impl_->tierSequence = seq; }
void StreamPlayer::setMotionStick(MotionStick fn) { impl_->motion.setStick(fn); }
void StreamPlayer::setFrameTap(FrameTap tap) {
    std::lock_guard<std::mutex> lock(impl_->frameTapMutex);
    impl_->frameTap = std::move(tap);
    impl_->hasFrameTap = static_cast<bool>(impl_->frameTap);
}
void StreamPlayer::setMotionRawDump(bool on) { impl_->motion.setRawDump(on); }
bool StreamPlayer::motionRawTake(std::string& out) { return impl_->motion.rawTake(out); }
void StreamPlayer::startMotionRecording(int seconds) { impl_->motion.start(seconds); }
bool StreamPlayer::motionTake(std::vector<MotionSample>& out) { return impl_->motion.take(out); }

void StreamPlayer::markBenchWindow(const std::string& name) {
    Impl& m = *impl_;
    StreamBenchTracker::Counters c;
    c.decoded = m.decodedFrames;
    c.dropped = m.droppedFrames;
    c.late = m.lateFrames;
    c.failures = m.decodeFailures;
    if (auto s = m.current()) {
        const auto& v = s->videoStats();
        c.rtpLost = v.lost;
        c.rtpRecovered = v.recovered;
        c.rtpDropped = v.framesDropped;
    }
    m.bench.markWindow(name, c);
}

void StreamPlayer::setLegacyTuning(bool on) {
    impl_->legacy = on;
    if (on) XC_LOGI("stream: legacy tuning (measurement baseline)");
}

void StreamPlayer::setHighRefreshOutput(bool on) {
    impl_->highRefreshOutput = on;
    XC_LOGI("video: %s output, frames that come at once %s", on ? "120 Hz" : "60 Hz",
            on ? "shown up to 2 behind" : "skipped from the second one waiting");
}

void StreamPlayer::setMicEnabled(bool enabled) {
    impl_->micEnabled = enabled;
    impl_->updateMicState();
}

bool StreamPlayer::micEnabled() const {
    return impl_->micEnabled;
}

void StreamPlayer::setMicMuted(bool muted) {
    impl_->micMuted = muted;
    impl_->audioIn.setMuted(muted);
    impl_->updateMicState();
}

bool StreamPlayer::micMuted() const {
    return impl_->micMuted;
}

bool StreamPlayer::isMicHardwareMuted() const {
    return impl_ ? impl_->audioIn.isHardwareMuted() : false;
}

void StreamPlayer::setMicGain(float gain) {
    impl_->micGain = gain;
    impl_->audioIn.setGain(gain);
}

float StreamPlayer::micGain() const {
    return impl_->micGain;
}

float StreamPlayer::micLevel() const {
    return impl_ ? impl_->audioIn.level() : 0.0f;
}

void StreamPlayer::getRecentFrametimes(std::vector<float>& out) const {
    if (!impl_) {
        out.clear();
        return;
    }
    std::lock_guard<std::mutex> lk(impl_->frametimesMutex);
    out.clear();
    out.reserve(impl_->frametimesCount);
    size_t count = impl_->frametimesCount;
    size_t head = impl_->frametimesHead;
    size_t start = head >= count ? head - count : 0;
    for (size_t i = 0; i < count; ++i) {
        out.push_back(impl_->frametimesRing[(start + i) % Impl::kFrametimeRing]);
    }
}

void StreamPlayer::getRecentNetworkJitter(std::vector<float>& out) const {
    if (!impl_) {
        out.clear();
        return;
    }
    std::lock_guard<std::mutex> lk(impl_->networkJitterMutex);
    out.clear();
    out.reserve(impl_->networkJitterCount);
    size_t count = impl_->networkJitterCount;
    size_t head = impl_->networkJitterHead;
    size_t start = head >= count ? head - count : 0;
    for (size_t i = 0; i < count; ++i) {
        out.push_back(impl_->networkJitterRing[(start + i) % Impl::kJitterRing]);
    }
}

namespace testing {

void setStreamPlayerTestHooksEnabled(bool enabled) {
    g_streamPlayerTestHooksEnabled.store(enabled, std::memory_order_release);
    if (!enabled) {
        std::lock_guard<std::mutex> lock(g_streamPlayerTestMutex);
        g_streamPlayerTestOps.clear();
    }
}

bool attachSessionForTest(StreamPlayer& player, std::shared_ptr<stream::StreamSession> session) {
    auto ops = findTestOps(player);
    if (!ops.attachSession) return false;
    ops.attachSession(std::move(session));
    return true;
}

bool lockImplMutexForTest(StreamPlayer& player, const std::function<void()>& fn) {
    auto ops = findTestOps(player);
    if (!ops.lockMutex) return false;
    ops.lockMutex(fn);
    return true;
}

bool pushQueuedFrameForTest(StreamPlayer& player) {
    auto ops = findTestOps(player);
    if (!ops.pushFrame) return false;
    ops.pushFrame();
    return true;
}

bool popQueuedFrameForTest(StreamPlayer& player) {
    auto ops = findTestOps(player);
    if (!ops.popFrame) return false;
    ops.popFrame();
    return true;
}

bool pushTextInputForTest(StreamPlayer& player, const stream::TextInputRequest& req) {
    auto ops = findTestOps(player);
    if (!ops.pushText) return false;
    ops.pushText(req);
    return true;
}

bool cancelTextInputForTest(StreamPlayer& player, const std::string& id) {
    auto ops = findTestOps(player);
    if (!ops.cancelText) return false;
    ops.cancelText(id);
    return true;
}

bool setResolutionTimeoutsForTest(StreamPlayer& player, uint64_t inbandMs, uint64_t postReconnectMs) {
    auto ops = findTestOps(player);
    if (!ops.setResTimeouts) return false;
    ops.setResTimeouts(inbandMs, postReconnectMs);
    return true;
}

}  // namespace testing

}  // namespace xc::app
