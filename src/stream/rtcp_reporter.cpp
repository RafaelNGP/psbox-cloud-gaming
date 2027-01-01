// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstddef>
#include <cstdint>
#include "stream/rtcp_reporter.h"
#include "util/log.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <vector>

namespace xc::stream {

namespace {

constexpr uint64_t kReportIntervalUs = 500000;
constexpr uint64_t kRembIntervalUs = 1000000;
constexpr uint64_t kTwccIntervalUs = 50000;
constexpr size_t kTwccMaxTrackedPackets = 512;
constexpr uint32_t kTwccBatchTrigger = 64;
constexpr int64_t kTwccMaxBatchSize = 128;
constexpr uint32_t kMinBitrate = 3000000;
constexpr int32_t kMaxDelayUs = 30000;

std::string upperCopy(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return out;
}

uint64_t nowUs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t get32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
void put16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v >> 8));
    b.push_back(static_cast<uint8_t>(v));
}
void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(v >> s));
}

}  // namespace

int parseTwccExtIdForMedia(const std::string& sdp, std::string_view mediaType, bool requireRtcpFb) {
    if (mediaType.empty()) return 0;
    const std::string targetMedia = "m=" + std::string(mediaType) + " ";
    bool inMedia = false;
    int extId = 0;
    bool hasRtcpFb = false;
    size_t pos = 0;
    while (pos < sdp.size()) {
        const size_t nl = sdp.find('\n', pos);
        const size_t next = (nl == std::string::npos) ? sdp.size() : nl + 1;
        size_t len = (nl == std::string::npos) ? (sdp.size() - pos) : (nl - pos);
        if (len > 0 && sdp[pos + len - 1] == '\r') --len;
        const std::string_view line(sdp.data() + pos, len);
        pos = next;

        if (line.rfind("m=", 0) == 0) {
            if (inMedia) break;
            if (line.rfind(targetMedia, 0) == 0) inMedia = true;
            continue;
        }
        if (!inMedia) continue;

        if (line.rfind("a=extmap:", 0) == 0) {
            const std::string up = upperCopy(line);
            if (up.find("TRANSPORT-WIDE-CC-EXTENSIONS-01") != std::string::npos) {
                const char* b = line.data() + 9;
                const char* e = line.data() + line.size();
                int parsed = 0;
                const auto [ptr, ec] = std::from_chars(b, e, parsed);
                if (ec == std::errc{} && ptr > b &&
                    (ptr == e || *ptr == ' ' || *ptr == '\t' || *ptr == '/') &&
                    parsed >= 1 && parsed <= 255) {
                    extId = parsed;
                }
            }
        } else if (line.rfind("a=rtcp-fb:", 0) == 0) {
            const std::string up = upperCopy(line);
            if (up.find(" TRANSPORT-CC") != std::string::npos) {
                hasRtcpFb = true;
            }
        }
    }
    if (extId <= 0) return 0;
    if (requireRtcpFb && !hasRtcpFb) return 0;
    return extId;
}

bool extractTwccSeq(const uint8_t* rtp, size_t len, int extId, uint16_t& outSeq) {
    if (!rtp || len < 12 || extId <= 0 || extId > 255) return false;
    if ((rtp[0] >> 6) != 2) return false;
    if ((rtp[0] & 0x10) == 0) return false;  // X bit not set
    const size_t cc = static_cast<size_t>(rtp[0] & 0x0F);
    const size_t off = 12 + cc * 4;
    if (off + 4 > len) return false;
    const uint16_t profile = get16(rtp + off);
    const size_t extWords = static_cast<size_t>(get16(rtp + off + 2));
    const size_t extStart = off + 4;
    const size_t extEnd = extStart + extWords * 4;
    if (extEnd > len) return false;

    size_t p = extStart;
    if (profile == 0xBEDE) {
        // RFC 5285 one-byte header extension
        if (extId > 14) return false;
        while (p < extEnd) {
            const uint8_t b = rtp[p++];
            const uint8_t id = static_cast<uint8_t>(b >> 4);
            if (id == 0) continue;   // padding byte
            if (id == 15) break;     // reserved stop
            const size_t dataLen = static_cast<size_t>(b & 0x0F) + 1;
            if (p + dataLen > extEnd) return false;
            if (static_cast<int>(id) == extId) {
                if (dataLen < 2) return false;
                outSeq = get16(rtp + p);
                return true;
            }
            p += dataLen;
        }
    } else if ((profile & 0xFFF0u) == 0x1000u) {
        // RFC 5285 two-byte header extension
        while (p < extEnd) {
            const uint8_t id = rtp[p++];
            if (id == 0) continue;   // padding byte
            if (p >= extEnd) return false;
            const size_t dataLen = static_cast<size_t>(rtp[p++]);
            if (p + dataLen > extEnd) return false;
            if (static_cast<int>(id) == extId) {
                if (dataLen < 2) return false;
                outSeq = get16(rtp + p);
                return true;
            }
            p += dataLen;
        }
    }
    return false;
}

void TwccTracker::recordPacket(uint16_t seq, uint64_t arrivalUs, uint32_t ssrc) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ssrc != 0) lastMediaSsrc_ = ssrc;
    if (!started_) {
        started_ = true;
        maxExtSeq_ = static_cast<int64_t>(seq);
        nextReportSeq_ = maxExtSeq_;
        arrivals_[maxExtSeq_] = arrivalUs;
        unreportedCount_ = 1;
        return;
    }

    const uint16_t maxLow = static_cast<uint16_t>(maxExtSeq_ & 0xFFFF);
    const int16_t diff = static_cast<int16_t>(seq - maxLow);
    const int64_t extSeq = maxExtSeq_ + static_cast<int64_t>(diff);
    if (extSeq < nextReportSeq_) {
        return;  // already reported or too old
    }
    if (extSeq > maxExtSeq_) {
        maxExtSeq_ = extSeq;
    }
    auto [it, inserted] = arrivals_.emplace(extSeq, arrivalUs);
    (void)it;
    if (inserted) {
        ++unreportedCount_;
    }
    while (arrivals_.size() > kTwccMaxTrackedPackets) {
        const auto oldest = arrivals_.begin();
        const int64_t oldestSeq = oldest->first;
        arrivals_.erase(oldest);
        if (oldestSeq >= nextReportSeq_) {
            nextReportSeq_ = oldestSeq + 1;
            if (unreportedCount_ > 0) --unreportedCount_;
        }
    }
}

std::vector<uint8_t> TwccTracker::buildFeedbackPacket(uint64_t nowUs, uint32_t preferredMediaSsrc, bool force) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!started_ || unreportedCount_ == 0 || nextReportSeq_ > maxExtSeq_) return {};
    const bool intervalDue = (lastSendUs_ == 0) || (nowUs >= lastSendUs_ && (nowUs - lastSendUs_) >= kTwccIntervalUs);
    if (!force && !intervalDue && unreportedCount_ < kTwccBatchTrigger) {
        return {};
    }

    int64_t startSeq = nextReportSeq_;
    int64_t maxEndSeq = std::min(maxExtSeq_, startSeq + kTwccMaxBatchSize - 1);

    // Find the first received packet at or after startSeq to anchor referenceTime.
    // If a burst loss exceeds kTwccMaxBatchSize, jump forward leaving up to half a
    // batch of leading "not received" symbols so TWCC keeps reporting immediately
    // instead of going dark across the gap.
    const auto firstIt = arrivals_.lower_bound(startSeq);
    if (firstIt == arrivals_.end()) {
        nextReportSeq_ = maxExtSeq_ + 1;
        unreportedCount_ = 0;
        lastSendUs_ = nowUs;
        return {};
    }
    if (firstIt->first > maxEndSeq) {
        const int64_t leadMissing = std::min<int64_t>(firstIt->first - startSeq, kTwccMaxBatchSize / 2);
        startSeq = firstIt->first - leadMissing;
        maxEndSeq = std::min(maxExtSeq_, startSeq + kTwccMaxBatchSize - 1);
    }
    const uint64_t firstArrivalUs = firstIt->second;

    const uint64_t refTimeTicks = firstArrivalUs / 64000u;
    int64_t prevTimeUs = static_cast<int64_t>(refTimeTicks * 64000u);

    std::vector<uint8_t> statuses;
    statuses.reserve(static_cast<size_t>(maxEndSeq - startSeq + 1));
    std::vector<uint8_t> deltas;
    deltas.reserve(static_cast<size_t>(maxEndSeq - startSeq + 1) * 2);

    int64_t actualEndSeq = startSeq - 1;
    uint32_t reportedReceived = 0;
    for (int64_t s = startSeq; s <= maxEndSeq; ++s) {
        const auto it = arrivals_.find(s);
        if (it == arrivals_.end()) {
            statuses.push_back(0);
            actualEndSeq = s;
            continue;
        }
        const int64_t diffUs = static_cast<int64_t>(it->second) - prevTimeUs;
        const int64_t delta250 = (diffUs >= 0) ? ((diffUs + 125) / 250) : -((-diffUs + 125) / 250);
        if (delta250 < -32768 || delta250 > 32767) {
            // Stop before overflow so every emitted delta stays within int16_t.
            break;
        }
        if (delta250 >= 0 && delta250 <= 255) {
            statuses.push_back(1);
            deltas.push_back(static_cast<uint8_t>(delta250));
        } else {
            statuses.push_back(2);
            const uint16_t d16 = static_cast<uint16_t>(static_cast<int16_t>(delta250));
            deltas.push_back(static_cast<uint8_t>(d16 >> 8));
            deltas.push_back(static_cast<uint8_t>(d16 & 0xFF));
        }
        prevTimeUs += delta250 * 250;
        actualEndSeq = s;
        ++reportedReceived;
    }

    if (statuses.empty() || reportedReceived == 0) return {};

    const uint32_t mediaSsrc = (preferredMediaSsrc != 0) ? preferredMediaSsrc : lastMediaSsrc_;
    const uint16_t baseSeq = static_cast<uint16_t>(startSeq & 0xFFFF);
    const uint16_t packetStatusCount = static_cast<uint16_t>(statuses.size());
    const uint32_t refTime24 = static_cast<uint32_t>(refTimeTicks & 0xFFFFFFu);
    const uint8_t fbCount = fbPktCount_++;

    std::vector<uint8_t> b;
    b.reserve(20 + ((statuses.size() + 6) / 7) * 2 + deltas.size() + 4);
    b.push_back(0x8F);  // V=2, P=0, FMT=15 (transport-cc)
    b.push_back(205);   // RTPFB
    put16(b, 0);        // placeholder length
    put32(b, kReceiverSsrc);
    put32(b, mediaSsrc);
    put16(b, baseSeq);
    put16(b, packetStatusCount);
    b.push_back(static_cast<uint8_t>((refTime24 >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((refTime24 >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>(refTime24 & 0xFFu));
    b.push_back(fbCount);

    // Encode 2-bit status vector chunks (T=1, S=1 -> 0xC000, 7 statuses per 16-bit word).
    for (size_t i = 0; i < statuses.size(); i += 7) {
        uint16_t chunk = 0xC000u;
        for (size_t j = 0; j < 7 && (i + j) < statuses.size(); ++j) {
            chunk |= static_cast<uint16_t>(statuses[i + j] & 0x03u) << static_cast<unsigned>(12 - j * 2);
        }
        put16(b, chunk);
    }

    b.insert(b.end(), deltas.begin(), deltas.end());

    const size_t rem = b.size() % 4;
    if (rem != 0) {
        const size_t pad = 4 - rem;
        b.insert(b.end(), pad, 0);
        b.back() = static_cast<uint8_t>(pad);
        b[0] |= 0x20u;  // P bit
    }
    const uint16_t wordsMinus1 = static_cast<uint16_t>((b.size() / 4) - 1);
    b[2] = static_cast<uint8_t>(wordsMinus1 >> 8);
    b[3] = static_cast<uint8_t>(wordsMinus1 & 0xFFu);

    nextReportSeq_ = actualEndSeq + 1;
    const int64_t pruneBefore = nextReportSeq_ - 64;
    while (!arrivals_.empty() && arrivals_.begin()->first < pruneBefore) {
        arrivals_.erase(arrivals_.begin());
    }
    unreportedCount_ = static_cast<uint32_t>(std::distance(arrivals_.lower_bound(nextReportSeq_), arrivals_.end()));
    lastSendUs_ = nowUs;

    if (!firstSentLogged_) {
        firstSentLogged_ = true;
        XC_LOGI("rtcp: TWCC first feedback sent (mediaSsrc=%u base=%u count=%u bytes=%zu)",
                mediaSsrc, static_cast<unsigned>(baseSeq), static_cast<unsigned>(packetStatusCount), b.size());
    }
    return b;
}

RtcpReporter::RtcpReporter(uint32_t clockRate, uint32_t maxBitrate)
    : clockRate_(clockRate), maxBitrate_(maxBitrate) {
    estimate_ = maxBitrate;
}

void RtcpReporter::setMaxBitrate(uint32_t maxBitrate) {
    const uint32_t prev = maxBitrate_.exchange(maxBitrate, std::memory_order_relaxed);
    const uint32_t est = estimate_.load(std::memory_order_relaxed);
    if (maxBitrate > 0 && (est > maxBitrate || (prev > 0 && maxBitrate > prev && est >= prev))) {
        estimate_.store(maxBitrate, std::memory_order_relaxed);
    }
}

void RtcpReporter::setPrimaryFilter(uint32_t ssrc, uint8_t mediaPt) {
    uint64_t lo = 0;
    uint64_t hi = 0;
    if (mediaPt > 0 && mediaPt < 64) {
        lo = uint64_t(1) << mediaPt;
    } else if (mediaPt >= 64 && mediaPt < 128) {
        hi = uint64_t(1) << (mediaPt - 64);
    }
    allowedPtMaskLo_.store(lo, std::memory_order_release);
    allowedPtMaskHi_.store(hi, std::memory_order_release);
    expectedSsrc_.store(ssrc, std::memory_order_release);
}

void RtcpReporter::setPrimaryFilter(uint32_t ssrc, const std::vector<uint8_t>& mediaPts) {
    uint64_t lo = 0;
    uint64_t hi = 0;
    for (uint8_t pt : mediaPts) {
        if (pt < 64) {
            lo |= (uint64_t(1) << pt);
        } else if (pt < 128) {
            hi |= (uint64_t(1) << (pt - 64));
        }
    }
    allowedPtMaskLo_.store(lo, std::memory_order_release);
    allowedPtMaskHi_.store(hi, std::memory_order_release);
    expectedSsrc_.store(ssrc, std::memory_order_release);
}

void RtcpReporter::setTwcc(std::shared_ptr<TwccTracker> tracker, int extId, bool emitFeedback) {
    std::lock_guard<std::mutex> lock(twccMutex_);
    twccTracker_ = std::move(tracker);
    twccExtId_ = extId;
    twccEmitFeedback_ = emitFeedback;
}

bool RtcpReporter::isAllowedPt(uint8_t pt) const {
    const uint64_t lo = allowedPtMaskLo_.load(std::memory_order_acquire);
    const uint64_t hi = allowedPtMaskHi_.load(std::memory_order_acquire);
    if (lo == 0 && hi == 0) return true;
    if (pt < 64) return (lo & (uint64_t(1) << pt)) != 0;
    if (pt < 128) return (hi & (uint64_t(1) << (pt - 64))) != 0;
    return false;
}

void RtcpReporter::onRtp(const uint8_t* d, size_t n, uint64_t now) {
    uint32_t ssrc = get32(d + 8);
    {
        std::shared_ptr<TwccTracker> tracker;
        int extId = 0;
        {
            std::lock_guard<std::mutex> lock(twccMutex_);
            tracker = twccTracker_;
            extId = twccExtId_;
        }
        if (tracker && extId > 0) {
            uint16_t twccSeq = 0;
            if (extractTwccSeq(d, n, extId, twccSeq)) {
                tracker->recordPacket(twccSeq, now, ssrc);
            }
        }
    }
    const uint32_t expSsrc = expectedSsrc_.load(std::memory_order_acquire);
    if ((expSsrc != 0 && ssrc != expSsrc) || !isAllowedPt(d[1] & 0x7Fu)) return;
    uint16_t seq = get16(d + 2);
    if (!started_ || ssrc != mediaSsrc_) {  // RFC 3550 A.1, without probation
        started_ = true;
        mediaSsrc_ = ssrc;
        startUs_ = now;
        baseSeq_ = seq;
        maxSeq_ = seq;
        cycles_ = 0;
        received_ = expectedPrior_ = receivedPrior_ = 0;
        rembExpectedPrior_ = rembReceivedPrior_ = 0;
        bytesSinceRemb_ = 0;
        filteredDelayUs_ = 0;
        stableSeconds_ = 0;
        haveTransit_ = false;
        jitter_ = 0;
    } else {
        uint16_t delta = static_cast<uint16_t>(seq - maxSeq_);
        if (delta < 0x8000) {  // in order, maybe with a gap
            if (seq < maxSeq_) cycles_ += 0x10000;
            maxSeq_ = seq;
        }
        // Older packets (reordered, retransmitted) only count as received.
    }
    ++received_;
    bytesSinceReport_ += n;
    bytesSinceRemb_ += n;

    // Interarrival jitter (A.8), in RTP clock units. Like libwebrtc, only
    // the first packet of each frame counts: the packets of one frame share a
    // timestamp but are sent over several milliseconds.
    uint32_t ts = get32(d + 4);
    if (haveTransit_ && ts == lastTimestamp_) return;
    int64_t arrival = static_cast<int64_t>(now * clockRate_ / 1000000u);
    int64_t transit = arrival - static_cast<int64_t>(ts);
    if (haveTransit_) {
        int64_t dt = transit - lastTransit_;
        const int64_t absDt = dt < 0 ? -dt : dt;
        if (absDt < static_cast<int64_t>(clockRate_)) {
            jitter_ += (static_cast<double>(absDt) - jitter_) / 16.0;
            // Signed delay trend in microseconds for congestion backoff (XCloud4 remb_estimator).
            const int32_t sampleDelayUs = static_cast<int32_t>(dt * 1000000 / static_cast<int64_t>(clockRate_));
            filteredDelayUs_ = static_cast<int32_t>((int64_t(filteredDelayUs_) * 7 + sampleDelayUs) / 8);
        }
    }
    lastTransit_ = transit;
    lastTimestamp_ = ts;
    haveTransit_ = true;
}

void RtcpReporter::onRtcp(const uint8_t* d, size_t n, uint64_t now) {
    // A compound packet: walk it for the sender report.
    for (size_t off = 0; off + 4 <= n;) {
        uint8_t pt = d[off + 1];
        size_t len = (static_cast<size_t>(get16(d + off + 2)) + 1) * 4;
        if (off + len > n) break;
        if (pt == 200 && len >= 28) {
            lastSr_ = (get32(d + off + 8) << 16) | (get32(d + off + 12) >> 16);
            lastSrArrivalUs_ = now;
        }
        // The server's report on what we send it (the microphone), every
        // 10 s in the log (issue #187): its loss and jitter as it sees them.
        if ((pt == 200 || pt == 201) && clockRate_ == 48000 && now - lastSendReportLogUs_ >= 10000000) {
            const size_t blocks = d[off] & 0x1F, first = pt == 200 ? 28 : 8;
            for (size_t b = 0; b < blocks && first + (b + 1) * 24 <= len; ++b) {
                const uint8_t* r = d + off + first + b * 24;
                if (get32(r) != kMicSsrc) continue;
                const uint32_t cumulative = get32(r + 4) & 0xFFFFFF;
                XC_LOGI("mic, as the server gets it: %.1f%% lost lately, %u in all, jitter %.1f ms",
                        r[4] * 100.0 / 256.0, cumulative, get32(r + 12) / 48.0);
                lastSendReportLogUs_ = now;
            }
        }
        off += len;
    }
}

void RtcpReporter::report(uint64_t now, const rtc::message_callback& send) {
    uint64_t intervalUs = lastReportUs_ ? now - lastReportUs_ : kReportIntervalUs;
    lastReportUs_ = now;

    uint32_t extMax = cycles_ + maxSeq_;
    uint32_t expected = extMax - baseSeq_ + 1;
    int64_t lost = static_cast<int64_t>(expected) - received_;
    lost = std::clamp<int64_t>(lost, -0x800000, 0x7FFFFF);
    uint32_t expectedInterval = expected - expectedPrior_;
    uint32_t receivedInterval = received_ - receivedPrior_;
    expectedPrior_ = expected;
    receivedPrior_ = received_;
    int64_t lostInterval = static_cast<int64_t>(expectedInterval) - receivedInterval;
    uint8_t fraction = 0;
    if (expectedInterval > 0 && lostInterval > 0)
        fraction = static_cast<uint8_t>(std::min<int64_t>(255, (lostInterval << 8) / expectedInterval));
    uint32_t dlsr = 0;
    if (lastSrArrivalUs_) dlsr = static_cast<uint32_t>((now - lastSrArrivalUs_) * 65536 / 1000000);

    std::vector<uint8_t> b;
    b.reserve(64);
    b.push_back(0x81);  // V=2, one report block
    b.push_back(201);   // RR
    put16(b, 7);
    put32(b, kReceiverSsrc);
    put32(b, mediaSsrc_);
    put32(b, (uint32_t(fraction) << 24) | (static_cast<uint32_t>(lost) & 0xFFFFFF));
    put32(b, extMax);
    put32(b, static_cast<uint32_t>(jitter_));
    put32(b, lastSr_);
    put32(b, lastSr_ ? dlsr : 0);

    uint32_t curMax = maxBitrate_.load(std::memory_order_relaxed);
    bool twccActive = false;
    {
        std::lock_guard<std::mutex> lock(twccMutex_);
        twccActive = (twccTracker_ != nullptr && twccEmitFeedback_);
    }
    if (curMax) {
        // Track instantaneous receive rate every RR interval for stats.
        uint32_t instRate = intervalUs ? static_cast<uint32_t>(bytesSinceReport_ * 8 * 1000000 / intervalUs) : 0;
        receiveRate_ = instRate;
        if (!twccActive) {
            // XCloud4 adaptive REMB estimator:
            //   - Evaluate every 1 s window.
            //   - Back off on loss > 2% OR filtered interarrival delay > 30 ms -> 85% of received rate (floor 3 Mbps).
            //   - Require 3 consecutive stable seconds before ramping gently (+8%/s) back up to curMax.
            //   - Send REMB immediately on >5% drop, otherwise every 1 s.
            if (lastRembUpdateUs_ == 0) {
                lastRembUpdateUs_ = now;
                rembExpectedPrior_ = expected;
                rembReceivedPrior_ = received_;
                bytesSinceRemb_ = 0;
            } else if (now >= lastRembUpdateUs_ && now - lastRembUpdateUs_ >= kRembIntervalUs) {
                const uint64_t rembElapsedUs = now - lastRembUpdateUs_;
                lastRembUpdateUs_ = now;
                if (rembElapsedUs >= 2 * kRembIntervalUs) stableSeconds_ = 0;

                const uint32_t rExp = expected - rembExpectedPrior_;
                const uint32_t rRec = received_ - rembReceivedPrior_;
                rembExpectedPrior_ = expected;
                rembReceivedPrior_ = received_;
                const int64_t rLost = static_cast<int64_t>(rExp) - static_cast<int64_t>(rRec);
                const uint32_t lossPpm = (rExp > 0 && rLost > 0)
                                           ? static_cast<uint32_t>(std::min<int64_t>(1000000, (rLost * 1000000) / rExp))
                                           : 0u;
                const uint32_t recBps = rembElapsedUs ? static_cast<uint32_t>(bytesSinceRemb_ * 8 * 1000000 / rembElapsedUs) : 0u;
                bytesSinceRemb_ = 0;

                uint32_t est = estimate_.load(std::memory_order_relaxed);
                if (est == 0) est = curMax;
                const bool warmup = (startUs_ != 0 && now >= startUs_ && (now - startUs_) < 2000000u);
                if (lossPpm > 20000u || filteredDelayUs_ > kMaxDelayUs) {
                    stableSeconds_ = 0;
                    if (!warmup) {
                        const uint32_t reduced = static_cast<uint32_t>(uint64_t(recBps) * 85 / 100);
                        est = std::clamp<uint32_t>(reduced, kMinBitrate, curMax);
                    }
                } else if (recBps == 0) {
                    stableSeconds_ = 0;
                } else {
                    if (stableSeconds_ < 3) ++stableSeconds_;
                    if (stableSeconds_ == 3) {
                        const uint64_t raised = uint64_t(est) * 108 / 100;
                        est = static_cast<uint32_t>(std::min<uint64_t>(raised, curMax));
                    }
                }
                estimate_.store(est, std::memory_order_relaxed);
            }

            const uint32_t est = std::min<uint32_t>(estimate_.load(std::memory_order_relaxed), curMax);
            const bool sendDue = (lastSentRemb_ == 0)
                              || (uint64_t(est) * 100 < uint64_t(lastSentRemb_) * 95)
                              || (now >= lastRembSendUs_ && now - lastRembSendUs_ >= kRembIntervalUs);
            if (sendDue) {
                lastSentRemb_ = est;
                lastRembSendUs_ = now;
                uint8_t exp = 0;
                uint32_t mantissa = est;
                while (mantissa >= (1u << 18)) {
                    mantissa >>= 1;
                    ++exp;
                }
                b.push_back(0x8F);  // V=2, FMT=15 (application layer feedback)
                b.push_back(206);   // PSFB
                put16(b, 5);
                put32(b, kReceiverSsrc);
                put32(b, 0);
                b.insert(b.end(), {'R', 'E', 'M', 'B'});
                put32(b, (1u << 24) | (uint32_t(exp) << 18) | mantissa);
                put32(b, mediaSsrc_);
            }
        }
    }
    bytesSinceReport_ = 0;

    auto* p = reinterpret_cast<const std::byte*>(b.data());
    send(rtc::make_message(p, p + b.size(), rtc::Message::Control));
}

void RtcpReporter::incoming(rtc::message_vector& messages, const rtc::message_callback& send) {
    uint64_t now = nowUs();
    rtc::message_vector rtp;
    for (auto& message : messages) {
        const auto* d = reinterpret_cast<const uint8_t*>(message->data());
        size_t n = message->size();
        if (message->type == rtc::Message::Control) {
            onRtcp(d, n, now);
        } else if (message->type == rtc::Message::Binary && n >= 12 && (d[0] >> 6) == 2) {
            onRtp(d, n, now);
            rtp.push_back(std::move(message));
        }
    }
    messages.swap(rtp);
    {
        std::shared_ptr<TwccTracker> tracker;
        bool emit = false;
        {
            std::lock_guard<std::mutex> lock(twccMutex_);
            tracker = twccTracker_;
            emit = twccEmitFeedback_;
        }
        if (tracker && emit) {
            auto fb = tracker->buildFeedbackPacket(now, mediaSsrc_);
            if (!fb.empty()) {
                auto* p = reinterpret_cast<const std::byte*>(fb.data());
                send(rtc::make_message(p, p + fb.size(), rtc::Message::Control));
            }
        }
    }
    if (started_ && now - lastReportUs_ >= kReportIntervalUs) report(now, send);
}

}  // namespace xc::stream
