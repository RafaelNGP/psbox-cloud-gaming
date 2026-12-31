// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// H.264 RTP receiver: a small jitter buffer that hands the decoder only
// complete access units, in order.
//
// libdatachannel's H264RtpDepacketizer emits a frame as soon as its marker
// packet arrives, holes and all; the decoder then smears the damage over every
// following frame until the next key frame (macroblocks, pink/green blocks).
// Here a hole is answered with an RTCP NACK (the xCloud server retransmits on
// the same SSRC), the frame waits briefly for the retransmission, and if it
// never comes the frame is dropped, a key frame is requested (PLI plus the
// caller's callback) and nothing is shown until that key frame: a short
// freeze instead of corruption.
#pragma once
#include <cstddef>
#include <atomic>

#include "media/video_codec.h"
#include "stream/video_repair.h"
#include "stream/video_stats.h"

#include <rtc/rtc.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace xc::stream {

class H264Receiver final : public rtc::MediaHandler {
public:
    // `onKeyframeNeeded` runs on libdatachannel's thread.
    H264Receiver(std::function<void()> onKeyframeNeeded, VideoReceiveStats& stats, uint64_t waitMs = 90,
                 media::VideoCodec codec = media::VideoCodec::H264);
    media::VideoCodec codec() const { return codec_; }

    void incoming(rtc::message_vector& messages, const rtc::message_callback& send) override;
    bool requestKeyframe(const rtc::message_callback& send) override;

    // Periodic stall-recovery timer (callable from a timer/video loop every
    // 25-50 ms or directly in unit tests). Re-NACKs aged holes, drops expired
    // incomplete frames, and emits RTCP PLI + onKeyframeNeeded when RTP stalls.
    void onTimer(uint64_t nowMs, const rtc::message_callback& send);
    void onTimer(uint64_t nowMs);
    void clearSendCallback();

    // Test hook: hold back this percentage of incoming RTP packets and
    // deliver each one 30 ms after it is NACKed, like a retransmission (a real
    // retransmission cannot be tested this way: SRTP drops it as a replay).
    void setSimulatedLoss(int percent) { simulatedLoss_ = percent; }

    // When the first packet of the frame with this RTP timestamp came
    // (platform::nowUs()), 0 when not known: for the latency up to the
    // screen. On libdatachannel's thread (the frame's onFrame callback).
    uint64_t firstPacketUs(uint32_t rtpTimestamp) const;

    // The connection's round trip (ms; any thread, once a second): how long
    // a retransmission takes to come. A frame waits for its lost packets
    // 2 RTT + 30 ms (90..300 ms) and NACKs again after an RTT (50..250 ms):
    // with a fixed 90 ms, a 68 ms connection had no time for a second try
    // and a 141 ms one none for the first (the frame dropped, the picture
    // frozen until the next key frame).
    void setRttMs(int rttMs) { rttMs_ = rttMs; }
    void configureRepair(const RtxFecNegotiation& neg) { repair_.configure(neg); }
    void setPrimaryFilter(const std::vector<uint8_t>& mediaPts, uint32_t expectedSsrc = 0);
    uint64_t lossWaitMs() const;
    uint64_t renackMs() const;
    uint64_t p95NackReturnMs() const;

private:
    static constexpr size_t kMaxPayload = 1536;  // a larger payload is treated as lost (accept())
    struct PacketSlot {
        int64_t seq = -1;
        uint32_t timestamp = 0;
        bool marker = false;
        uint16_t length = 0;  // 0: padding only (kept: it fills its sequence number)
        uint8_t payload[kMaxPayload];
    };
    static constexpr size_t kRingSize = 2048;
    static constexpr size_t kRingMask = kRingSize - 1;
    static constexpr size_t kMaxAccessUnitBytes = 4u << 20;
    static constexpr size_t kMaxMissingEntries = 2048;

    struct Missing {
        uint64_t sinceMs = 0, lastNackMs = 0;
        int nacks = 0;
    };

    bool hasPacket(int64_t s) const { return s >= 0 && ring_[static_cast<size_t>(s) & kRingMask].seq == s; }
    const PacketSlot* getPacket(int64_t s) const {
        if (s >= 0 && ring_[static_cast<size_t>(s) & kRingMask].seq == s)
            return &ring_[static_cast<size_t>(s) & kRingMask];
        return nullptr;
    }
    void putPacket(int64_t s, uint32_t ts, bool marker, const uint8_t* data, size_t len);
    void erasePacket(int64_t s);
    void clearRing();

    bool isAllowedMediaPt(uint8_t pt) const;
    void accept(const uint8_t* d, size_t n, uint64_t now, const rtc::message_callback& send, bool& keyframeCb,
                bool fromRepair = false);
    int64_t unwrap(uint16_t seq);
    void noteGap(int64_t from, int64_t to, uint64_t now, const rtc::message_callback& send, bool& keyframeCb);
    void resendNacks(uint64_t now, const rtc::message_callback& send);
    void sendNack(const std::vector<int64_t>& seqs, const rtc::message_callback& send);
    void sendPli(const rtc::message_callback& send);
    void askKeyframe(uint64_t now, const rtc::message_callback& send, bool& keyframeCb, bool dropUntilKey = true);
    void recordNackReturn(uint64_t delayMs);
    uint64_t lossWaitMsLocked() const;
    uint64_t p95NackReturnMsLocked() const;
    // Emits every complete frame from nextSeq_ on; gives up on holes older
    // than the retransmission wait.
    void drain(uint64_t now, rtc::message_vector& out, const rtc::message_callback& send, bool& keyframeCb);
    bool resync(rtc::message_vector& out);
    bool assemble(int64_t first, int64_t last, std::vector<uint8_t>& annexB, bool& keyframe,
                  bool* tooLarge = nullptr) const;
    void resetRingStateLocked(uint64_t now, const rtc::message_callback& send, bool& keyframeCb);

    mutable std::mutex stateMutex_;
    rtc::message_callback cachedSend_;
    std::function<void()> onKeyframeNeeded_;
    VideoReceiveStats& stats_;
    VideoRepair repair_;
    KeyframeLimiter keyframeLimiter_;
    static constexpr size_t kNackHistBins = 100;
    std::array<uint32_t, kNackHistBins> nackReturnHist_{};
    uint32_t nackReturnSamples_ = 0;
    uint64_t waitMs_ = 300;
    media::VideoCodec codec_ = media::VideoCodec::H264;
    std::atomic<int> rttMs_{-1};
    std::unique_ptr<PacketSlot[]> ring_;
    size_t packetCount_ = 0;
    std::map<int64_t, Missing> missing_;
    std::vector<uint8_t> assembleScratch_;
    int64_t highest_ = -1;    // highest extended sequence number seen
    uint64_t lastPacketMs_ = 0;           // VideoReceiveStats::maxGapMs
    // VideoReceiveStats::holds: a pause this long, then this many packets within this time.
    static constexpr uint64_t kHoldGapMs = 150, kHoldWindowMs = 50;
    static constexpr int kHoldBurst = 5;
    uint64_t holdStartMs_ = 0, holdGapMs_ = 0;
    int holdBurst_ = 0;
    static constexpr size_t kFirstPacketRing = 64;
    std::pair<uint32_t, uint64_t> firstPacket_[kFirstPacketRing] = {};  // RTP timestamp, its first packet (us)
    size_t firstPacketNext_ = 0;
    uint32_t lastNewTs_ = 0;
    bool anyTs_ = false;
    uint64_t lastFrameMs_ = 0;            // ...maxLateMs: the previous frame handed on
    uint32_t lastFrameTs_ = 0;
    int64_t nextSeq_ = -1;    // first packet of the next frame to emit; -1 = resync
    bool waitingKeyframe_ = true;
    bool paramSetsSeen_ = false;  // a key frame has gone to the decoder: it holds the parameter sets
    std::atomic<uint64_t> allowedPtMaskLo_{0};
    std::atomic<uint64_t> allowedPtMaskHi_{0};
    std::atomic<uint32_t> expectedSsrc_{0};
    uint32_t lockedSsrc_ = 0;
    uint32_t candidateSsrc_ = 0;
    uint16_t candidateLastRawSeq_ = 0;
    int candidateStreak_ = 0;
    int pendingJumpCount_ = 0;
    int64_t pendingJumpSeq_ = -1;
    uint64_t pendingJumpNow_ = 0;
    uint64_t pendingJumpArrivalUs_ = 0;
    std::vector<uint8_t> pendingJumpPacket_;
    uint32_t mediaSsrc_ = 0;
    uint64_t lastKeyframeRequestMs_ = 0;
    uint64_t oversized_ = 0;  // payloads too large for a slot, dropped
    // netdiag (stream/net_diag.h): one pause of the packets, followed until
    // its holes are recovered or 600 ms have passed, then logged.
    struct PauseTrace {
        bool active = false;
        uint64_t t0Us = 0, t1Us = 0;        // last packet before, first after
        uint64_t prevCallUs = 0, idleUs = 0;  // the app: the call before the pause, and since it ended
        int64_t highestBefore = -1, firstAfter = -1;
        size_t missingBefore = 0;
        uint64_t oldestMissingMs = 0;
        int burstPackets = 0;
        uint64_t burstLastUs = 0;
        std::vector<std::pair<int64_t, int64_t>> holes;  // [from, to) found after it
        uint64_t holeFoundUs = 0;
        int recovered = 0;
        uint64_t lastRecoverUs = 0;
    };
    void finishPause();
    PauseTrace pause_;
    uint64_t lastPacketUs_ = 0, lastCallEndUs_ = 0, lastCallUs_ = 0;
    int64_t lastSeq_ = -1;
    int simulatedLoss_ = 0;
    uint32_t lossState_ = 12345;
    std::map<uint16_t, std::vector<uint8_t>> held_;                     // simulated loss
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> redeliver_;  // (due, packet)
};

}  // namespace xc::stream
