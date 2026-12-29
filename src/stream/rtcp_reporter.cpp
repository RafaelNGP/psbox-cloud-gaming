// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstddef>
#include <cstdint>
#include "stream/rtcp_reporter.h"
#include "util/log.h"

#include <algorithm>
#include <chrono>
#include <vector>

namespace xc::stream {

namespace {

constexpr uint64_t kReportIntervalUs = 500000;
constexpr uint64_t kRembIntervalUs = 1000000;
constexpr uint32_t kMinBitrate = 3000000;
constexpr int32_t kMaxDelayUs = 30000;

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
    if (curMax) {
        // Track instantaneous receive rate every RR interval for stats.
        uint32_t instRate = intervalUs ? static_cast<uint32_t>(bytesSinceReport_ * 8 * 1000000 / intervalUs) : 0;
        receiveRate_ = instRate;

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
    if (started_ && now - lastReportUs_ >= kReportIntervalUs) report(now, send);
}

}  // namespace xc::stream
