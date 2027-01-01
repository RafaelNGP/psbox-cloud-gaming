// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// RTCP receiver side of a track: RFC 3550 receiver reports (loss, jitter,
// LSR/DLSR for the sender's RTT) and, for video, REMB bandwidth estimates.
//
// The xCloud server negotiates only goog-remb for congestion control, like
// Chrome receiving from it; it sizes the stream from these reports.
// libdatachannel's RtcpReceivingSession reports a highest sequence number of
// 0, no loss and no jitter, and sends REMB only if asked: the server then
// shows the "slow connection" icon and keeps the bitrate low.
#pragma once

#include <cstddef>
#include <rtc/rtc.hpp>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace xc::stream {

// SSRC of our RTCP packets (receiver reports, NACK, PLI, REMB, TWCC).
constexpr uint32_t kReceiverSsrc = 0x50534278;  // "PSBx"
// SSRC of the microphone's RTP stream (stream_session.cpp's audio packetizer).
constexpr uint32_t kMicSsrc = 1;

// Parses the negotiated transport-wide-cc RFC 5285 extension ID from the first
// m=<mediaType> section of `sdp`. When `requireRtcpFb` is true, also requires
// at least one `a=rtcp-fb:<pt> transport-cc` line in that section.
int parseTwccExtIdForMedia(const std::string& sdp, std::string_view mediaType, bool requireRtcpFb = true);

// Extracts the 16-bit transport-wide sequence number from an RTP packet's
// RFC 5285 1-byte (0xBEDE) or 2-byte (0x1000) header extension.
bool extractTwccSeq(const uint8_t* rtp, size_t len, int extId, uint16_t& outSeq);

// Thread-safe tracker that aggregates transport-wide sequence numbers across
// bundled media tracks (e.g. primary video, RTX, FlexFEC, and audio) and
// builds RTCP Transport-Wide Congestion Control feedback packets
// (draft-holmer-rmcat-transport-wide-cc-extensions-01, PT=205, FMT=15).
class TwccTracker {
public:
    void recordPacket(uint16_t seq, uint64_t arrivalUs, uint32_t ssrc);
    std::vector<uint8_t> buildFeedbackPacket(uint64_t nowUs, uint32_t preferredMediaSsrc, bool force = false);

private:
    std::mutex mutex_;
    bool started_ = false;
    bool firstSentLogged_ = false;
    int64_t maxExtSeq_ = 0;
    int64_t nextReportSeq_ = 0;
    std::map<int64_t, uint64_t> arrivals_;
    uint32_t lastMediaSsrc_ = 0;
    uint32_t unreportedCount_ = 0;
    uint64_t lastSendUs_ = 0;
    uint8_t fbPktCount_ = 0;
};

class RtcpReporter final : public rtc::MediaHandler {
public:
    // `clockRate`: RTP clock of the track (90000 video, 48000 Opus).
    // `maxBitrate`: bits/s offered with REMB; 0 = no REMB (audio).
    RtcpReporter(uint32_t clockRate, uint32_t maxBitrate);

    void incoming(rtc::message_vector& messages, const rtc::message_callback& send) override;

    // Last REMB estimate and the measured receive rate, bits/s.
    uint32_t estimate() const { return estimate_; }
    uint32_t receiveRate() const { return receiveRate_; }
    void setMaxBitrate(uint32_t maxBitrate);
    uint32_t maxBitrate() const { return maxBitrate_.load(std::memory_order_relaxed); }
    // Filters out RTX / FlexFEC-03 packets on the same video track so they
    // never reset sequence tracking, loss stats, or jitter calculations.
    void setPrimaryFilter(uint32_t ssrc, uint8_t mediaPt = 0);
    void setPrimaryFilter(uint32_t ssrc, const std::vector<uint8_t>& mediaPts);
    // Attaches a shared TWCC tracker for transport-wide sequence recording.
    // When `emitFeedback` is true, this reporter emits PT=205/FMT=15 feedback
    // packets and suppresses unsolicited REMB on the same track.
    void setTwcc(std::shared_ptr<TwccTracker> tracker, int extId, bool emitFeedback);

private:
    bool isAllowedPt(uint8_t pt) const;
    void onRtp(const uint8_t* d, size_t n, uint64_t nowUs);
    void onRtcp(const uint8_t* d, size_t n, uint64_t nowUs);
    void report(uint64_t nowUs, const rtc::message_callback& send);

    const uint32_t clockRate_;
    std::atomic<uint32_t> maxBitrate_{0};
    std::atomic<uint32_t> expectedSsrc_{0};
    std::atomic<uint64_t> allowedPtMaskLo_{0};
    std::atomic<uint64_t> allowedPtMaskHi_{0};
    std::mutex twccMutex_;
    std::shared_ptr<TwccTracker> twccTracker_;
    int twccExtId_ = 0;
    bool twccEmitFeedback_ = false;
    uint32_t mediaSsrc_ = 0;
    bool started_ = false;
    uint16_t maxSeq_ = 0;
    uint32_t cycles_ = 0, baseSeq_ = 0;
    uint32_t received_ = 0, expectedPrior_ = 0, receivedPrior_ = 0;
    double jitter_ = 0;
    int64_t lastTransit_ = 0;
    uint32_t lastTimestamp_ = 0;
    bool haveTransit_ = false;
    uint32_t lastSr_ = 0;          // middle 32 bits of the last SR's NTP time
    uint64_t lastSrArrivalUs_ = 0;
    uint64_t startUs_ = 0;
    uint64_t lastReportUs_ = 0;
    uint64_t lastRembUpdateUs_ = 0;
    uint64_t lastRembSendUs_ = 0;
    uint32_t lastSentRemb_ = 0;
    uint64_t lastSendReportLogUs_ = 0;  // the server's report on the microphone, last logged
    uint64_t bytesSinceReport_ = 0;
    uint64_t bytesSinceRemb_ = 0;
    uint32_t rembExpectedPrior_ = 0, rembReceivedPrior_ = 0;
    int32_t filteredDelayUs_ = 0;
    uint8_t stableSeconds_ = 0;
    std::atomic<uint32_t> estimate_{0}, receiveRate_{0};
};

}  // namespace xc::stream
