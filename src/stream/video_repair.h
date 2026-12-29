// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Video stream SDP bandwidth limiter, RTX (RFC 4588), FlexFEC-03 (draft-03)
// XOR recovery, and keyframe/PLI rate limiter.
//
// Protocol logic follows XCloud4 (asp11edgr/XCloud4, GPL-3.0) and standard
// RFC 4588 / draft-ietf-payload-flexible-fec-scheme-03 wire formats.
#pragma once

#include "media/video_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xc::stream {

struct SdpVideoBandwidthInfo {
    uint32_t videoSections = 0;
    uint32_t asLines = 0;
    uint32_t firstAsKbps = 0;
    uint32_t malformedAsLines = 0;
};

// Inserts or replaces a media-level `b=AS:<kbps>` line strictly inside the
// `m=video` section of an SDP description. Audio/application/session lines are
// left untouched. Returns true on success.
bool patchSdpVideoBandwidth(std::string& sdp, uint32_t kbps);

// Parses `m=video` `b=AS:` lines for logging and verification.
SdpVideoBandwidthInfo inspectSdpVideoBandwidth(const std::string& sdp);

struct RtxFecOffer {
    uint8_t mediaPt = 0;
    uint8_t rtxPt = 0;
    uint8_t fecPt = 0;
    std::vector<std::pair<uint8_t, uint8_t>> rtxPairs;  // (mediaPt, rtxPt)
};

// Appends `rtx/90000` (RFC 4588) for offered H.264 payload types and
// `flexfec-03/90000` (draft-03) to the `m=video` section of an SDP offer.
bool patchOfferWithRtxAndFlexFec(std::string& sdp, RtxFecOffer& outOffer);

struct RtxFecNegotiation {
    bool videoFound = false;
    bool rtxAccepted = false;
    bool fecAccepted = false;
    bool mutableExtensions = false;
    uint8_t mediaPt = 0;
    std::vector<uint8_t> mediaPts;
    uint8_t rtxPt = 0;
    uint8_t fecPt = 0;
    uint32_t mediaSsrc = 0;
    uint32_t rtxSsrc = 0;
    uint32_t fecSsrc = 0;
    std::vector<std::pair<uint8_t, uint8_t>> rtxPtToApt;  // (rtxPt, mediaPt)
};

// Strictly checks negotiated payload types and SSRC groups (`FID`, `FEC-FR`)
// inside the `m=video` section of an SDP answer (or server offer when
// `requireFidSsrc` is false).
RtxFecNegotiation parseAnswerRtxAndFlexFec(const std::string& answerSdp,
                                           media::VideoCodec codec = media::VideoCodec::H264,
                                           bool requireFidSsrc = true);

// Rate-limits and coalesces PLI / keyframe requests so packet loss bursts do
// not trigger keyframe storms that worsen congestion.
class KeyframeLimiter {
public:
    static constexpr uint64_t kMinIntervalMs = 500;
    static constexpr uint64_t kWindowMs = 5000;
    static constexpr size_t kWindowCap = 4;

    void reset();
    void observeGap();
    void observeIdr();
    // Returns true if a keyframe request should be sent right now.
    bool allowRequest(uint64_t nowMs);
    uint64_t deferredCount() const { return deferred_; }
    uint64_t grantedCount() const { return granted_; }

private:
    std::array<uint64_t, kWindowCap> history_{};
    size_t head_ = 0;
    size_t count_ = 0;
    uint64_t lastGrantedMs_ = 0;
    uint64_t gapGen_ = 0;
    uint64_t grantedGapGen_ = 0;
    uint64_t idrGen_ = 0;
    uint64_t grantedIdrGen_ = 0;
    uint64_t deferred_ = 0;
    uint64_t granted_ = 0;
    bool hasGrant_ = false;
};

// Unwraps RFC 4588 RTX packets and recovers single-packet losses via
// FlexFEC-03 (draft-03) XOR parity packets in 0 RTT before the jitter buffer.
class VideoRepair {
public:
    static constexpr size_t kMaxPacketBytes = 1500;
    static constexpr size_t kMediaSlots = 256;
    static constexpr size_t kFecSlots = 64;
    static constexpr uint64_t kMaxAgeMs = 300;

    void configure(const RtxFecNegotiation& neg);
    void setMediaSsrc(uint32_t ssrc) {
        if (ssrc != 0) mediaSsrc_ = ssrc;
    }
    void reset();
    bool enabled() const { return rtxEnabled_ || fecEnabled_; }

    // Unwraps an RTX packet (RFC 4588) into a reconstructed media RTP packet.
    // Returns true if `in` matched an RTX PT/SSRC and `out` holds the restored
    // RTP packet (with original sequence number, payload type, and SSRC).
    bool unwrapRtx(const uint8_t* in, size_t inLen, std::vector<uint8_t>& out) const;

    // Records a primary (or RTX-restored) media RTP packet in the FEC ring and
    // checks whether any buffered FlexFEC-03 packet can now recover a missing
    // neighbor. Recovered packets (if any) are appended to `recoveredOut`.
    void onMediaPacket(const uint8_t* rtp, size_t len, uint64_t nowMs,
                       std::vector<std::vector<uint8_t>>& recoveredOut);

    // Processes an incoming FlexFEC-03 RTP packet (draft-03). If all but one
    // protected media packet have been received, XOR-reconstructs the missing
    // RTP packet into `recoveredOut`.
    bool onFecPacket(const uint8_t* rtp, size_t len, uint64_t nowMs,
                     std::vector<std::vector<uint8_t>>& recoveredOut);

    bool isRtxPacket(const uint8_t* rtp, size_t len) const;
    bool isFecPacket(const uint8_t* rtp, size_t len) const;

    uint64_t rtxRecovered() const { return rtxRecovered_; }
    uint64_t fecRecovered() const { return fecRecovered_; }

private:
    struct MediaEntry {
        bool valid = false;
        uint16_t seq = 0;
        uint32_t ssrc = 0;
        uint64_t arrivalMs = 0;
        size_t len = 0;
        std::array<uint8_t, kMaxPacketBytes> data{};
    };

    struct FecEntry {
        bool valid = false;
        uint32_t protectedSsrc = 0;
        uint16_t seqBase = 0;
        uint64_t arrivalMs = 0;
        size_t payloadLen = 0;
        uint16_t lengthRecovery = 0;
        std::array<uint8_t, 12> headerRecovery{};
        std::array<uint8_t, kMaxPacketBytes> payloadRecovery{};
        std::vector<uint16_t> protectedSeqs;
    };

    const MediaEntry* findMedia(uint16_t seq, uint32_t ssrc) const;
    void storeMedia(const uint8_t* rtp, size_t len, uint64_t nowMs);
    bool tryRecover(FecEntry& fec, uint64_t nowMs, std::vector<uint8_t>& out);
    void expireOld(uint64_t nowMs);

    bool rtxEnabled_ = false;
    bool fecEnabled_ = false;
    uint8_t defaultMediaPt_ = 0;
    uint8_t rtxPt_ = 0;
    uint8_t fecPt_ = 0;
    uint32_t mediaSsrc_ = 0;
    uint32_t rtxSsrc_ = 0;
    uint32_t fecSsrc_ = 0;
    std::vector<std::pair<uint8_t, uint8_t>> rtxPtToApt_;

    std::array<MediaEntry, kMediaSlots> media_{};
    std::array<FecEntry, kFecSlots> fec_{};
    size_t fecWrite_ = 0;
    uint64_t rtxRecovered_ = 0;
    uint64_t fecRecovered_ = 0;
};

}  // namespace xc::stream
