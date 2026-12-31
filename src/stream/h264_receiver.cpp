// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "stream/h264_receiver.h"

#include "stream/net_diag.h"
#include "stream/rtcp_reporter.h"

#include "platform/platform.h"
#include "util/log.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace xc::stream {

namespace {
void raiseMax(std::atomic<uint64_t>& a, uint64_t v) {
    uint64_t cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {
    }
}
}  // namespace

namespace {

// How long a hole may wait for its retransmission (a couple of RTTs), how
// often a NACK is repeated, and how many times.
constexpr uint64_t kRenackMs = 50;
constexpr int kMaxNacks = 5;
constexpr size_t kMaxBuffered = 1800;      // packets (within 2048-slot ring)

constexpr uint8_t kStartCode[] = {0, 0, 0, 1};

// NAL types that begin a decodable access unit after loss.
bool isKeyNal(uint8_t type) { return type == 5 || type == 7; }

// RFC 7798 HEVC NAL types: VPS (32), SPS (33), PPS (34), BLA/IDR/CRA IRAP (16..21).
bool isHevcKeyNal(uint8_t type) {
    return type == 32 || type == 33 || type == 34 || (type >= 16 && type <= 21);
}

// Whether an HEVC (RFC 7798) RTP payload is the first of a decodable access unit.
bool startsHevcKeyAccessUnit(const uint8_t* p, size_t n, bool paramSetsSeen) {
    if (n < 2) return false;
    const uint8_t type = (p[0] >> 1) & 0x3F;
    auto firstNal = [&](uint8_t t, const uint8_t* body, size_t bodyLen) {
        if (t == 32 || t == 33 || t == 35) return true;  // VPS, SPS, AUD
        return (t >= 16 && t <= 21) && paramSetsSeen && bodyLen >= 1 && (body[0] & 0x80) != 0;
    };
    if (type <= 47) return firstNal(type, p + 2, n - 2);
    if (type == 48) {  // AP (RFC 7798 §4.4.2)
        if (n < 6) return false;
        const size_t len = (static_cast<size_t>(p[2]) << 8) | p[3];
        if (len < 2 || 4 + len > n) return false;
        return firstNal((p[4] >> 1) & 0x3F, p + 6, len - 2);
    }
    if (type == 49 && n > 3 && (p[2] & 0x80) != 0) {  // FU start (RFC 7798 §4.4.3)
        return firstNal(p[2] & 0x3F, p + 3, n - 3);
    }
    return false;
}

// Whether an RTP payload is the first of an access unit a decoder can start at, told from the
// payload alone: parameter sets or an access unit delimiter come first in a frame, and so does
// the key slice whose first macroblock is 0 (first_mb_in_slice, ue(v): one set bit). A key
// slice by itself is taken only once the parameter sets it needs have been through.
bool startsKeyAccessUnit(const uint8_t* p, size_t n, bool paramSetsSeen) {
    if (n < 2) return false;
    const uint8_t type = p[0] & 0x1F;
    auto firstNal = [&](uint8_t t, const uint8_t* body, size_t bodyLen) {
        if (t == 7 || t == 9) return true;
        return t == 5 && paramSetsSeen && bodyLen >= 1 && (body[0] & 0x80) != 0;
    };
    if (type >= 1 && type <= 23) return firstNal(type, p + 1, n - 1);
    if (type == 24) {  // STAP-A: its first unit
        if (n < 4) return false;
        const size_t len = (static_cast<size_t>(p[1]) << 8) | p[2];
        if (len == 0 || 3 + len > n) return false;
        return firstNal(p[3] & 0x1F, p + 4, len - 1);
    }
    if (type == 28 && n > 2 && (p[1] & 0x80)) return firstNal(p[1] & 0x1F, p + 2, n - 2);  // FU-A, its start
    return false;
}

void put16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v >> 8));
    b.push_back(static_cast<uint8_t>(v));
}
void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(v >> s));
}

const std::byte* asBytes(const std::vector<uint8_t>& v) { return reinterpret_cast<const std::byte*>(v.data()); }

}  // namespace

H264Receiver::H264Receiver(std::function<void()> onKeyframeNeeded, VideoReceiveStats& stats, uint64_t waitMs,
                           media::VideoCodec codec)
    : onKeyframeNeeded_(std::move(onKeyframeNeeded)),
      stats_(stats),
      waitMs_(waitMs),
      codec_(codec),
      ring_(std::make_unique<PacketSlot[]>(kRingSize)) {
    assembleScratch_.reserve(64u << 10);
    clearRing();
}

void H264Receiver::setPrimaryFilter(const std::vector<uint8_t>& mediaPts, uint32_t expectedSsrc) {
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
    expectedSsrc_.store(expectedSsrc, std::memory_order_release);
}

bool H264Receiver::isAllowedMediaPt(uint8_t pt) const {
    const uint64_t lo = allowedPtMaskLo_.load(std::memory_order_acquire);
    const uint64_t hi = allowedPtMaskHi_.load(std::memory_order_acquire);
    if (lo == 0 && hi == 0) return true;
    if (pt < 64) return (lo & (uint64_t(1) << pt)) != 0;
    if (pt < 128) return (hi & (uint64_t(1) << (pt - 64))) != 0;
    return false;
}

void H264Receiver::putPacket(int64_t s, uint32_t ts, bool marker, const uint8_t* data, size_t len) {
    size_t idx = static_cast<size_t>(s) & kRingMask;
    if (ring_[idx].seq == -1) {
        ++packetCount_;
    }
    ring_[idx].seq = s;
    ring_[idx].timestamp = ts;
    ring_[idx].marker = marker;
    ring_[idx].length = static_cast<uint16_t>(std::min(len, kMaxPayload));  // accept() refuses larger ones
    if (ring_[idx].length > 0 && data) {
        std::memcpy(ring_[idx].payload, data, ring_[idx].length);
    }
}

void H264Receiver::erasePacket(int64_t s) {
    size_t idx = static_cast<size_t>(s) & kRingMask;
    if (ring_[idx].seq == s) {
        ring_[idx].seq = -1;
        ring_[idx].length = 0;
        if (packetCount_ > 0) --packetCount_;
    }
}

void H264Receiver::clearRing() {
    for (size_t i = 0; i < kRingSize; ++i) {
        ring_[i].seq = -1;
        ring_[i].length = 0;
    }
    packetCount_ = 0;
}

void H264Receiver::resetRingStateLocked(uint64_t now, const rtc::message_callback& send, bool& keyframeCb) {
    clearRing();
    missing_.clear();
    nextSeq_ = -1;
    highest_ = -1;
    lastSeq_ = -1;
    pendingJumpCount_ = 0;
    pendingJumpSeq_ = -1;
    pendingJumpNow_ = 0;
    pendingJumpArrivalUs_ = 0;
    pendingJumpPacket_.clear();
    waitingKeyframe_ = true;
    askKeyframe(now, send, keyframeCb);
}

int64_t H264Receiver::unwrap(uint16_t seq) {
    if (highest_ < 0) return seq;
    int64_t base = highest_ & ~int64_t(0xFFFF);
    int64_t candidate = base | seq;
    // Pick the value closest to the highest seen (handles both wrap directions).
    if (candidate - highest_ > 0x8000) candidate -= 0x10000;
    else if (highest_ - candidate > 0x8000) candidate += 0x10000;
    return candidate;
}

void H264Receiver::sendNack(const std::vector<int64_t>& seqs, const rtc::message_callback& send) {
    if (seqs.empty() || !mediaSsrc_) return;
    // Generic NACK (RFC 4585 6.2.1): FCI = PID + bitmask of the next 16.
    std::vector<std::pair<uint16_t, uint16_t>> fci;
    for (size_t i = 0; i < seqs.size();) {
        int64_t pid = seqs[i];
        uint16_t blp = 0;
        size_t j = i + 1;
        while (j < seqs.size() && seqs[j] - pid <= 16) {
            blp |= static_cast<uint16_t>(1u << (seqs[j] - pid - 1));
            ++j;
        }
        fci.emplace_back(static_cast<uint16_t>(pid), blp);
        i = j;
    }
    std::vector<uint8_t> b;
    b.push_back(0x81);  // V=2, FMT=1
    b.push_back(205);   // RTPFB
    put16(b, static_cast<uint16_t>(2 + fci.size()));
    put32(b, kReceiverSsrc);
    put32(b, mediaSsrc_);
    for (auto [pid, blp] : fci) {
        put16(b, pid);
        put16(b, blp);
    }
    send(rtc::make_message(asBytes(b), asBytes(b) + b.size(), rtc::Message::Control));
    ++stats_.nacks;
    if (simulatedLoss_ > 0)
        for (int64_t s : seqs) {
            auto h = held_.find(static_cast<uint16_t>(s));
            if (h == held_.end()) continue;
            redeliver_.emplace_back(platform::nowMs() + 30, std::move(h->second));
            held_.erase(h);
        }
}

void H264Receiver::sendPli(const rtc::message_callback& send) {
    if (!mediaSsrc_) return;
    std::vector<uint8_t> b;
    b.push_back(0x81);  // V=2, FMT=1
    b.push_back(206);   // PSFB
    put16(b, 2);
    put32(b, kReceiverSsrc);
    put32(b, mediaSsrc_);
    send(rtc::make_message(asBytes(b), asBytes(b) + b.size(), rtc::Message::Control));
}

void H264Receiver::askKeyframe(uint64_t now, const rtc::message_callback& send, bool& keyframeCb, bool dropUntilKey) {
    if (dropUntilKey) waitingKeyframe_ = true;
    if (!keyframeLimiter_.allowRequest(now)) return;
    lastKeyframeRequestMs_ = now;
    ++stats_.keyframeRequests;
    sendPli(send);
    if (onKeyframeNeeded_) keyframeCb = true;
}

bool H264Receiver::requestKeyframe(const rtc::message_callback& send) {
    rtc::message_ptr pli;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!mediaSsrc_) return false;
        // Proactive PLI: do not flip waitingKeyframe_ so valid P-frames keep decoding
        // if no packets were actually lost.
        sendPli([&](rtc::message_ptr m) { pli = std::move(m); });
    }
    if (pli && send) {
        try {
            send(std::move(pli));
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }
    return false;
}

void H264Receiver::clearSendCallback() {
    std::lock_guard<std::mutex> lock(stateMutex_);
    cachedSend_ = nullptr;
}

void H264Receiver::noteGap(int64_t from, int64_t to, uint64_t now, const rtc::message_callback& send,
                           bool& keyframeCb) {
    if (to - from > 512) {  // a huge jump: not worth NACKing, resynchronise
        stats_.lost += static_cast<uint64_t>(to - from);
        return;
    }
    const size_t gapCount = to > from ? static_cast<size_t>(to - from) : 0;
    if (missing_.size() >= kMaxMissingEntries || gapCount > kMaxMissingEntries - missing_.size()) {
        stats_.lost += gapCount;
        resetRingStateLocked(now, send, keyframeCb);
        return;
    }
    if (pause_.active && pause_.holes.size() < 8) {
        pause_.holes.emplace_back(from, to);
        if (!pause_.holeFoundUs) pause_.holeFoundUs = platform::nowUs();
    }
    std::vector<int64_t> seqs;
    seqs.reserve(gapCount);
    for (int64_t s = from; s < to; ++s) {
        missing_[s] = Missing{now, now, 1};
        seqs.push_back(s);
    }
    keyframeLimiter_.observeGap();
    stats_.lost += seqs.size();
    sendNack(seqs, send);
}

void H264Receiver::resendNacks(uint64_t now, const rtc::message_callback& send) {
    std::vector<int64_t> seqs;
    for (auto& [s, m] : missing_)
        if (m.nacks < kMaxNacks && now - m.lastNackMs >= renackMs()) {
            m.lastNackMs = now;
            ++m.nacks;
            seqs.push_back(s);
        }
    sendNack(seqs, send);
}

bool H264Receiver::assemble(int64_t first, int64_t last, std::vector<uint8_t>& out, bool& keyframe,
                            bool* tooLarge) const {
    out.clear();
    keyframe = false;
    if (tooLarge) *tooLarge = false;
    auto appendBytes = [&](const uint8_t* ptr, size_t len) -> bool {
        if (len > kMaxAccessUnitBytes || out.size() > kMaxAccessUnitBytes - len) {
            out.clear();
            keyframe = false;
            if (tooLarge) *tooLarge = true;
            return false;
        }
        out.insert(out.end(), ptr, ptr + len);
        return true;
    };
    auto appendByte = [&](uint8_t b) -> bool {
        if (out.size() >= kMaxAccessUnitBytes) {
            out.clear();
            keyframe = false;
            if (tooLarge) *tooLarge = true;
            return false;
        }
        out.push_back(b);
        return true;
    };
    for (int64_t s = first; s <= last; ++s) {
        const auto* slot = getPacket(s);
        if (!slot) return false;
        if (slot->length == 0) continue;  // padding only: nothing to add, the frame goes on
        const uint8_t* p = slot->payload;
        size_t pLen = slot->length;
        if (codec_ == media::VideoCodec::Hevc) {
            if (pLen < 2) continue;
            uint8_t type = (p[0] >> 1) & 0x3F;
            if (type <= 47) {  // Single NAL unit
                if (!appendBytes(kStartCode, 4) || !appendBytes(p, pLen)) return false;
                keyframe |= isHevcKeyNal(type);
            } else if (type == 48) {  // Aggregation Packet (AP, RFC 7798 §4.4.2)
                size_t i = 2;
                while (i + 2 <= pLen) {
                    size_t n = (static_cast<size_t>(p[i]) << 8) | p[i + 1];
                    i += 2;
                    if (n == 0 || i + n > pLen) break;
                    if (!appendBytes(kStartCode, 4) || !appendBytes(p + i, n)) return false;
                    if (n >= 2) keyframe |= isHevcKeyNal((p[i] >> 1) & 0x3F);
                    i += n;
                }
            } else if (type == 49 && pLen > 3) {  // Fragmentation Unit (FU, RFC 7798 §4.4.3)
                bool start = (p[2] & 0x80) != 0;
                uint8_t fuType = p[2] & 0x3F;
                if (start) {
                    if (!appendBytes(kStartCode, 4) ||
                        !appendByte(static_cast<uint8_t>((p[0] & 0x81) | (fuType << 1))) ||
                        !appendByte(p[1])) {
                        return false;
                    }
                    keyframe |= isHevcKeyNal(fuType);
                }
                if (!appendBytes(p + 3, pLen - 3)) return false;
            }
            continue;
        }
        uint8_t type = p[0] & 0x1F;
        if (type >= 1 && type <= 23) {  // single NAL unit
            if (!appendBytes(kStartCode, 4) || !appendBytes(p, pLen)) return false;
            keyframe |= isKeyNal(type);
        } else if (type == 24) {  // STAP-A
            size_t i = 1;
            while (i + 2 <= pLen) {
                size_t n = (static_cast<size_t>(p[i]) << 8) | p[i + 1];
                i += 2;
                if (n == 0 || i + n > pLen) break;
                if (!appendBytes(kStartCode, 4) || !appendBytes(p + i, n)) return false;
                keyframe |= isKeyNal(p[i] & 0x1F);
                i += n;
            }
        } else if (type == 28 && pLen > 2) {  // FU-A
            bool start = (p[1] & 0x80) != 0;
            if (start) {
                if (!appendBytes(kStartCode, 4) ||
                    !appendByte(static_cast<uint8_t>((p[0] & 0xE0) | (p[1] & 0x1F)))) {
                    return false;
                }
                keyframe |= isKeyNal(p[1] & 0x1F);
            }
            if (!appendBytes(p + 2, pLen - 2)) return false;
        }
    }
    return !out.empty();
}

bool H264Receiver::resync(rtc::message_vector& out) {
    // Find a frame boundary (the packet before is present and is a marker, or
    // carries another timestamp; or it is missing and this packet shows by itself
    // that it begins a key frame) followed by a complete key frame. Without the
    // second case a key frame right after a packet lost for good, and the first
    // one of a session (nothing came before it), could never be resumed at: the
    // picture stayed frozen until another key frame was asked for and sent.
    if (highest_ < 0) return false;
    int64_t startSeq = std::max<int64_t>(0, highest_ - static_cast<int64_t>(kRingSize - 1));
    for (int64_t s = startSeq; s <= highest_; ++s) {
        const auto* cur = getPacket(s);
        if (!cur) continue;
        const auto* prev = getPacket(s - 1);
        if (!prev) {
            const bool isStart = (codec_ == media::VideoCodec::Hevc)
                                     ? startsHevcKeyAccessUnit(cur->payload, cur->length, paramSetsSeen_)
                                     : startsKeyAccessUnit(cur->payload, cur->length, paramSetsSeen_);
            if (!isStart) continue;
        } else if (!prev->marker && prev->timestamp == cur->timestamp) {
            continue;
        }

        // Walk to the marker of this frame.
        int64_t end = s;
        bool complete = false;
        while (end <= highest_) {
            const auto* p = getPacket(end);
            if (!p) break;
            if (p->marker) {
                complete = true;
                break;
            }
            ++end;
        }
        if (!complete) continue;

        bool key = false;
        if (assemble(s, end, assembleScratch_, key) && key) {
            nextSeq_ = s;
            for (int64_t e = startSeq; e < nextSeq_; ++e) erasePacket(e);
            for (auto e = missing_.begin(); e != missing_.end() && e->first < nextSeq_;) {
                e = missing_.erase(e);
            }
            (void)out;
            return true;
        }
    }
    return false;
}

void H264Receiver::drain(uint64_t now, rtc::message_vector& out, const rtc::message_callback& send, bool& keyframeCb) {
    for (;;) {
        if (nextSeq_ < 0) {
            if (!resync(out)) return;
        }
        // Collect the frame starting at nextSeq_.
        int64_t s = nextSeq_;
        const auto* it = getPacket(s);
        int64_t hole = -1;
        if (!it) {
            hole = s;
        } else {
            while (true) {
                const auto* p = getPacket(s);
                if (!p) {
                    hole = s;
                    break;
                }
                if (p->marker) break;
                ++s;
            }
        }
        if (hole >= 0) {
            if (hole > highest_) return;  // just not here yet
            auto m = missing_.find(hole);
            uint64_t since = m != missing_.end() ? m->second.sinceMs : now;
            if (m == missing_.end()) {
                if (missing_.size() >= kMaxMissingEntries) {
                    ++stats_.framesDropped;
                    resetRingStateLocked(now, send, keyframeCb);
                    return;
                }
                missing_[hole] = Missing{now, now, 0};
            }
            if (now < since || now - since < lossWaitMsLocked()) return;  // give the retransmission time
            // Lost for good: drop what we have of this frame and resync on
            // the next key frame.
            ++stats_.framesDropped;
            for (int64_t e = nextSeq_; e <= hole; ++e) erasePacket(e);
            for (auto e = missing_.begin(); e != missing_.end() && e->first <= hole;) e = missing_.erase(e);
            nextSeq_ = -1;
            askKeyframe(now, send, keyframeCb);
            continue;
        }
        bool key = false;
        bool tooLarge = false;
        bool ok = assemble(nextSeq_, s, assembleScratch_, key, &tooLarge);
        const auto* markerPkt = getPacket(s);
        uint32_t ts = markerPkt ? markerPkt->timestamp : 0;
        for (int64_t e = nextSeq_; e <= s; ++e) erasePacket(e);
        for (auto e = missing_.begin(); e != missing_.end() && e->first <= s;) e = missing_.erase(e);
        nextSeq_ = s + 1;
        if (!ok) {
            if (tooLarge) {
                ++stats_.framesDropped;
                nextSeq_ = -1;
                askKeyframe(now, send, keyframeCb);
            }
            continue;
        }
        if (waitingKeyframe_ && !key) {
            ++stats_.framesDropped;  // would decode against lost references
            continue;
        }
        if (key) {
            waitingKeyframe_ = false;
            paramSetsSeen_ = true;
            keyframeLimiter_.observeIdr();
        }
        ++stats_.framesOut;
        if (lastFrameMs_) {
            const int64_t late = static_cast<int64_t>(now - lastFrameMs_) - static_cast<int32_t>(ts - lastFrameTs_) / 90;
            if (late > 0) raiseMax(stats_.maxLateMs, static_cast<uint64_t>(late));
        }
        lastFrameMs_ = now, lastFrameTs_ = ts;
        out.push_back(rtc::make_message(asBytes(assembleScratch_), asBytes(assembleScratch_) + assembleScratch_.size(),
                                        std::make_shared<rtc::FrameInfo>(ts)));
    }
}

void H264Receiver::accept(const uint8_t* d, size_t n, uint64_t now, const rtc::message_callback& send,
                          bool& keyframeCb, bool fromRepair) {
    if (n < 12 || (d[0] >> 6) != 2) return;
    size_t off = 12 + 4u * (d[0] & 0x0F);
    if (d[0] & 0x10) {  // header extension
        if (off + 4 > n) return;
        off += 4 + 4u * ((static_cast<size_t>(d[off + 2]) << 8) | d[off + 3]);
    }
    size_t end = n;
    if (d[0] & 0x20) {  // padding
        if (d[n - 1] > n) return;
        end -= d[n - 1];
    }
    if (off > end) return;

    const uint8_t pt = d[1] & 0x7Fu;
    const uint32_t ssrc = (uint32_t(d[8]) << 24) | (uint32_t(d[9]) << 16) | (uint32_t(d[10]) << 8) | d[11];
    const uint16_t rawSeq = static_cast<uint16_t>((d[2] << 8) | d[3]);
    const uint32_t expSsrc = expectedSsrc_.load(std::memory_order_acquire);

    if (!fromRepair) {
        if (!isAllowedMediaPt(pt)) return;
        if (expSsrc != 0) {
            if (ssrc != expSsrc) return;
        } else {
            if (lockedSsrc_ == 0) {
                lockedSsrc_ = ssrc;
                candidateSsrc_ = 0;
                candidateStreak_ = 0;
                if (repair_.enabled()) repair_.setMediaSsrc(lockedSsrc_);
            } else if (ssrc != lockedSsrc_) {
                if (ssrc != candidateSsrc_) {
                    candidateSsrc_ = ssrc;
                    candidateLastRawSeq_ = rawSeq;
                    candidateStreak_ = 1;
                    return;
                }
                const int16_t seqDiff = static_cast<int16_t>(rawSeq - candidateLastRawSeq_);
                if (seqDiff != 0 && seqDiff >= -8 && seqDiff <= 32) {
                    candidateLastRawSeq_ = rawSeq;
                    ++candidateStreak_;
                } else {
                    candidateLastRawSeq_ = rawSeq;
                    candidateStreak_ = 1;
                    return;
                }
                if (candidateStreak_ < 3) return;
                XC_LOGW("video: switching locked SSRC %u -> %u after %d consecutive packets",
                        lockedSsrc_, ssrc, candidateStreak_);
                clearRing();
                missing_.clear();
                nextSeq_ = -1;
                highest_ = -1;
                lastSeq_ = -1;
                pendingJumpCount_ = 0;
                pendingJumpSeq_ = -1;
                pendingJumpNow_ = 0;
                pendingJumpArrivalUs_ = 0;
                pendingJumpPacket_.clear();
                waitingKeyframe_ = true;
                lockedSsrc_ = ssrc;
                candidateSsrc_ = 0;
                candidateStreak_ = 0;
                if (repair_.enabled()) repair_.setMediaSsrc(lockedSsrc_);
                askKeyframe(now, send, keyframeCb);
            } else {
                candidateSsrc_ = 0;
                candidateStreak_ = 0;
            }
        }
    }

    if (simulatedLoss_ > 0) {
        lossState_ = lossState_ * 1103515245u + 12345u;
        if ((lossState_ >> 16) % 100 < static_cast<uint32_t>(simulatedLoss_) && !held_.count(rawSeq)) {
            held_[rawSeq].assign(d, d + n);
            if (held_.size() > 2000) held_.erase(held_.begin());
            return;
        }
    }

    if (!fromRepair) {
        mediaSsrc_ = ssrc;
    } else if (expSsrc != 0) {
        mediaSsrc_ = expSsrc;
    } else if (lockedSsrc_ != 0) {
        mediaSsrc_ = lockedSsrc_;
    } else if (mediaSsrc_ == 0) {
        mediaSsrc_ = ssrc;
    }

    const int64_t seq = unwrap(rawSeq);
    if (highest_ >= 0 && seq > highest_ + 512) {
        const int64_t diff = seq - pendingJumpSeq_;
        const int64_t absDiff = diff < 0 ? -diff : diff;
        const bool confirmsPending = (pendingJumpCount_ > 0 && seq != pendingJumpSeq_ && absDiff <= 32);
        if (!confirmsPending) {
            pendingJumpSeq_ = seq;
            pendingJumpNow_ = now;
            pendingJumpArrivalUs_ = platform::nowUs();
            pendingJumpPacket_.assign(d, d + n);
            pendingJumpCount_ = 1;
            return;
        }
        const int64_t jumpSeq1 = pendingJumpSeq_;
        const uint64_t jumpArrivalUs1 = pendingJumpArrivalUs_;
        std::vector<uint8_t> jumpPkt1 = std::move(pendingJumpPacket_);
        pendingJumpCount_ = 0;
        pendingJumpSeq_ = -1;
        pendingJumpNow_ = 0;
        pendingJumpArrivalUs_ = 0;
        pendingJumpPacket_.clear();

        clearRing();
        missing_.clear();
        nextSeq_ = -1;
        highest_ = std::max(seq, jumpSeq1);
        waitingKeyframe_ = true;

        auto insertStashedOrCurrent = [&](int64_t pktSeq, const uint8_t* pktData, size_t pktLen, uint64_t pktArrivalUs) {
            if (pktLen < 12 || (pktData[0] >> 6) != 2) return;
            size_t pktOff = 12 + 4u * (pktData[0] & 0x0F);
            if (pktData[0] & 0x10) {
                if (pktOff + 4 > pktLen) return;
                pktOff += 4 + 4u * ((static_cast<size_t>(pktData[pktOff + 2]) << 8) | pktData[pktOff + 3]);
            }
            size_t pktEnd = pktLen;
            if (pktData[0] & 0x20) {
                if (pktData[pktLen - 1] > pktLen) return;
                pktEnd -= pktData[pktLen - 1];
            }
            if (pktOff > pktEnd) return;
            const uint32_t pktTs = (uint32_t(pktData[4]) << 24) | (uint32_t(pktData[5]) << 16) |
                                   (uint32_t(pktData[6]) << 8) | pktData[7];
            if (!anyTs_ || pktTs != lastNewTs_) {
                bool known = false;
                for (const auto& f : firstPacket_) known |= f.second && f.first == pktTs;
                if (!known) {
                    firstPacket_[firstPacketNext_++ % kFirstPacketRing] = {pktTs, pktArrivalUs};
                    lastNewTs_ = pktTs;
                    anyTs_ = true;
                }
            }
            if (pktEnd - pktOff > kMaxPayload) {
                if (oversized_++ == 0)
                    XC_LOGW("video: RTP payload of %zu bytes is larger than %zu, treated as lost",
                            pktEnd - pktOff, kMaxPayload);
                return;
            }
            const bool pktMarker = (pktData[1] & 0x80) != 0;
            putPacket(pktSeq, pktTs, pktMarker, pktData + pktOff, pktEnd - pktOff);
        };

        stats_.packets += 2;
        if (highest_ - jumpSeq1 < static_cast<int64_t>(kRingSize)) {
            insertStashedOrCurrent(jumpSeq1, jumpPkt1.data(), jumpPkt1.size(), jumpArrivalUs1);
        }
        insertStashedOrCurrent(seq, d, n, platform::nowUs());
        const int64_t loSeq = std::min(jumpSeq1, seq);
        const int64_t hiSeq = std::max(jumpSeq1, seq);
        if (hiSeq > loSeq + 1) {
            noteGap(loSeq + 1, hiSeq, now, send, keyframeCb);
        }
        lastSeq_ = highest_;
        askKeyframe(now, send, keyframeCb);
        return;
    }
    if (pendingJumpCount_ > 0) {
        pendingJumpCount_ = 0;
        pendingJumpSeq_ = -1;
        pendingJumpNow_ = 0;
        pendingJumpArrivalUs_ = 0;
        pendingJumpPacket_.clear();
    }

    ++stats_.packets;
    lastSeq_ = seq;
    if (nextSeq_ >= 0 && seq < nextSeq_) return;  // too late or duplicate
    if (hasPacket(seq)) return;
    // A frame's first packet (the first with its timestamp): when it came.
    const uint32_t ts = (uint32_t(d[4]) << 24) | (uint32_t(d[5]) << 16) | (uint32_t(d[6]) << 8) | d[7];
    if (!anyTs_ || ts != lastNewTs_) {
        bool known = false;
        for (const auto& f : firstPacket_) known |= f.second && f.first == ts;
        if (!known) {
            firstPacket_[firstPacketNext_++ % kFirstPacketRing] = {ts, platform::nowUs()};
            lastNewTs_ = ts, anyTs_ = true;
        }
    }
    if (end - off > kMaxPayload) {
        // Larger than a slot: cut short it would corrupt the NAL unit. Left
        // as a hole instead, NACKed when the next packet shows it (and
        // still missing if it was), then the frame dropped and a key frame
        // asked for, like any loss.
        if (oversized_++ == 0)
            XC_LOGW("video: RTP payload of %zu bytes is larger than %zu, treated as lost", end - off,
                    kMaxPayload);
        return;
    }
    if (auto mit = missing_.find(seq); mit != missing_.end()) {
        if (now >= mit->second.sinceMs) recordNackReturn(now - mit->second.sinceMs);
        missing_.erase(mit);
        ++stats_.recovered;
        if (pause_.active)
            for (const auto& h : pause_.holes)
                if (seq >= h.first && seq < h.second) {
                    ++pause_.recovered;
                    pause_.lastRecoverUs = platform::nowUs();
                    break;
                }
    }

    bool marker = (d[1] & 0x80) != 0;
    putPacket(seq, ts, marker, d + off, end - off);

    if (highest_ >= 0 && seq > highest_ + 1) noteGap(highest_ + 1, seq, now, send, keyframeCb);
    if (seq > highest_) highest_ = seq;
}

void H264Receiver::incoming(rtc::message_vector& messages, const rtc::message_callback& send) {
    rtc::message_vector out;
    std::vector<rtc::message_ptr> outControl;
    bool callKeyframeCb = false;
    auto captureSend = [&](rtc::message_ptr m) { outControl.push_back(std::move(m)); };
    try {
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (send) cachedSend_ = send;
            uint64_t now = platform::nowMs();
            const bool diag = netdiag::enabled();
            const uint64_t callUs = diag ? platform::nowUs() : 0;
            if (diag && pause_.active && callUs - pause_.t1Us > 600000) finishPause();
            for (auto it = redeliver_.begin(); it != redeliver_.end();) {
                if (it->first > now) {
                    ++it;
                    continue;
                }
                std::vector<uint8_t> packet = std::move(it->second);
                it = redeliver_.erase(it);
                accept(packet.data(), packet.size(), now, captureSend, callKeyframeCb, false);
            }
            for (auto& message : messages) {
                if (message->type == rtc::Message::Control) continue;  // RTCP: handled down the chain
                if (lastPacketMs_) raiseMax(stats_.maxGapMs, now - lastPacketMs_);
                // Held and then handed over at once: the pause, then a burst right after it.
                if (lastPacketMs_ && now - lastPacketMs_ >= kHoldGapMs) holdStartMs_ = now, holdGapMs_ = now - lastPacketMs_, holdBurst_ = 0;
                if (holdStartMs_ && now - holdStartMs_ < kHoldWindowMs && ++holdBurst_ == kHoldBurst) {
                    ++stats_.holds;
                    raiseMax(stats_.holdMs, holdGapMs_);
                }
                if (diag) {
                    if (lastPacketUs_ && callUs - lastPacketUs_ >= 120000 && !pause_.active) {
                        pause_ = PauseTrace{};
                        pause_.active = true;
                        pause_.t0Us = lastPacketUs_, pause_.t1Us = callUs;
                        pause_.prevCallUs = lastCallUs_;
                        pause_.idleUs = lastCallEndUs_ ? callUs - lastCallEndUs_ : 0;
                        pause_.highestBefore = highest_;
                        pause_.missingBefore = missing_.size();
                        for (const auto& [s, m] : missing_)
                            pause_.oldestMissingMs = std::max(pause_.oldestMissingMs, now - m.sinceMs);
                    }
                    if (pause_.active && callUs - pause_.t1Us < 50000) ++pause_.burstPackets, pause_.burstLastUs = callUs;
                    lastPacketUs_ = callUs;
                }
                lastPacketMs_ = now;
                const auto* pktData = reinterpret_cast<const uint8_t*>(message->data());
                const size_t pktSize = message->size();
                if (repair_.enabled()) {
                    std::vector<std::vector<uint8_t>> recovered;
                    if (repair_.isRtxPacket(pktData, pktSize)) {
                        std::vector<uint8_t> unwrapped;
                        if (repair_.unwrapRtx(pktData, pktSize, unwrapped)) {
                            ++stats_.rtxRecovered;
                            accept(unwrapped.data(), unwrapped.size(), now, captureSend, callKeyframeCb, /*fromRepair=*/true);
                            repair_.onMediaPacket(unwrapped.data(), unwrapped.size(), now, recovered);
                        }
                    } else if (repair_.isFecPacket(pktData, pktSize)) {
                        repair_.onFecPacket(pktData, pktSize, now, recovered);
                    } else {
                        accept(pktData, pktSize, now, captureSend, callKeyframeCb, /*fromRepair=*/false);
                        repair_.onMediaPacket(pktData, pktSize, now, recovered);
                    }
                    for (const auto& rec : recovered) {
                        ++stats_.fecRecovered;
                        accept(rec.data(), rec.size(), now, captureSend, callKeyframeCb, /*fromRepair=*/true);
                    }
                } else {
                    accept(pktData, pktSize, now, captureSend, callKeyframeCb, /*fromRepair=*/false);
                }
                if (diag && pause_.active && pause_.firstAfter < 0) pause_.firstAfter = lastSeq_;
            }
            resendNacks(now, captureSend);
            drain(now, out, captureSend, callKeyframeCb);
            raiseMax(stats_.maxBurst, out.size());
            // Still without a key frame: ask again (askKeyframe allows one every
            // 300 ms), as the request or the key frame itself may have been lost;
            // otherwise the picture stays frozen until the buffer overflows (seconds).
            if (nextSeq_ < 0 && packetCount_ > 0) askKeyframe(now, captureSend, callKeyframeCb);
            if (packetCount_ > kMaxBuffered || (nextSeq_ >= 0 && highest_ - nextSeq_ > static_cast<int64_t>(kMaxBuffered))) {  // stuck: start over
                resetRingStateLocked(now, captureSend, callKeyframeCb);
            }
            if (diag) {
                const uint64_t endUs = platform::nowUs();
                lastCallUs_ = endUs - callUs, lastCallEndUs_ = endUs;
            }
        }
    } catch (const std::bad_alloc&) {
        out.clear();
        outControl.clear();
        callKeyframeCb = false;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            clearRing();
            missing_.clear();
            held_.clear();
            redeliver_.clear();
            assembleScratch_.clear();
            nextSeq_ = -1;
            highest_ = -1;
            lastSeq_ = -1;
            pendingJumpCount_ = 0;
            pendingJumpSeq_ = -1;
            pendingJumpNow_ = 0;
            pendingJumpArrivalUs_ = 0;
            pendingJumpPacket_.clear();
            waitingKeyframe_ = true;
            ++stats_.framesDropped;
            const uint64_t now = platform::nowMs();
            if (keyframeLimiter_.allowRequest(now)) {
                lastKeyframeRequestMs_ = now;
                ++stats_.keyframeRequests;
                try {
                    sendPli(captureSend);
                } catch (const std::bad_alloc&) {
                }
                if (onKeyframeNeeded_) callKeyframeCb = true;
            }
        }
    }
    // Emit RTCP control messages and keyframe callbacks outside stateMutex_ to
    // prevent ABBA deadlocks against libdatachannel transport locks.
    if (send) {
        try {
            for (auto& ctrl : outControl) send(std::move(ctrl));
        } catch (const std::exception&) {
        }
    }
    if (callKeyframeCb && onKeyframeNeeded_) onKeyframeNeeded_();
    messages.swap(out);
}

void H264Receiver::onTimer(uint64_t nowMs, const rtc::message_callback& send) {
    std::vector<rtc::message_ptr> outControl;
    bool callKeyframeCb = false;
    auto captureSend = [&](rtc::message_ptr m) { outControl.push_back(std::move(m)); };
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (mediaSsrc_ == 0) return;
        if (!missing_.empty()) {
            resendNacks(nowMs, captureSend);
            // If the head frame is blocked on a hole older than lossWaitMs(), drop it
            // and trigger PLI even while no new RTP packets are arriving.
            if (nextSeq_ >= 0) {
                int64_t s = nextSeq_;
                int64_t hole = -1;
                const auto* it = getPacket(s);
                if (!it) {
                    hole = s;
                } else {
                    while (true) {
                        const auto* p = getPacket(s);
                        if (!p) {
                            hole = s;
                            break;
                        }
                        if (p->marker) break;
                        ++s;
                    }
                }
                if (hole >= 0 && hole <= highest_) {
                    auto m = missing_.find(hole);
                    const uint64_t since = m != missing_.end() ? m->second.sinceMs : nowMs;
                    if (nowMs >= since && nowMs - since >= lossWaitMsLocked()) {
                        ++stats_.framesDropped;
                        for (int64_t e = nextSeq_; e <= hole; ++e) erasePacket(e);
                        for (auto e = missing_.begin(); e != missing_.end() && e->first <= hole;) e = missing_.erase(e);
                        nextSeq_ = -1;
                        askKeyframe(nowMs, captureSend, callKeyframeCb);
                    }
                }
            }
        }
        // Complete RTP stall (or waiting for a keyframe with no packets arriving):
        // fire PLI + onKeyframeNeeded on a rate-limited cadence.
        if (lastPacketMs_ != 0 && nowMs >= lastPacketMs_) {
            const uint64_t idleMs = nowMs - lastPacketMs_;
            const uint64_t waitLimit = lossWaitMsLocked();
            if ((nextSeq_ < 0 && packetCount_ > 0) || (waitingKeyframe_ && idleMs >= waitLimit)) {
                askKeyframe(nowMs, captureSend, callKeyframeCb, /*dropUntilKey=*/true);
            } else if (idleMs >= 1000ULL) {
                // Proactive PLI on a silent stream with no recorded packet loss:
                // keep waitingKeyframe_ untouched so VFR/static-menu P-frames still decode.
                askKeyframe(nowMs, captureSend, callKeyframeCb, /*dropUntilKey=*/false);
            }
        }
    }
    if (send) {
        try {
            for (auto& ctrl : outControl) send(std::move(ctrl));
        } catch (const std::exception&) {
            // Transport may close concurrently while emitting RTCP NACK/PLI.
        }
    }
    if (callKeyframeCb && onKeyframeNeeded_) onKeyframeNeeded_();
}

void H264Receiver::onTimer(uint64_t nowMs) {
    rtc::message_callback sendCopy;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        sendCopy = cachedSend_;
    }
    onTimer(nowMs, sendCopy);
}

void H264Receiver::finishPause() {
    PauseTrace p = std::move(pause_);
    pause_ = PauseTrace{};
    const netdiag::Window w = netdiag::describeWindow(p.t0Us, p.t1Us);
    const uint64_t pauseMs = (p.t1Us - p.t0Us) / 1000;
    char holes[160] = "none";
    if (!p.holes.empty()) {
        int o = 0;
        int count = 0;
        for (const auto& h : p.holes) count += static_cast<int>(h.second - h.first);
        o += std::snprintf(holes + o, sizeof holes - o, "%d packet(s) from %lld", count, static_cast<long long>(p.holes[0].first));
        if (p.holes[0].first == p.highestBefore + 1) o += std::snprintf(holes + o, sizeof holes - o, " (right after the last one before)");
        o += std::snprintf(holes + o, sizeof holes - o, ", seen at +%.1f ms, %d recovered", (p.holeFoundUs - p.t1Us) / 1000.0, p.recovered);
        if (p.recovered) std::snprintf(holes + o, sizeof holes - o, " at +%.1f ms", (p.lastRecoverUs - p.t1Us) / 1000.0);
    }
    // Where the packets were: waiting in the console's socket (the app did
    // not read them), or nowhere yet while the PC's beacons kept coming (held
    // before the console's Wi-Fi), or nothing at all arrived.
    const char* verdict;
    uint64_t bestBeaconWait = UINT64_MAX;
    for (int c = 0; c < 4; ++c)
        if (w.beaconWaitMs[c]) bestBeaconWait = std::min(bestBeaconWait, w.beaconWaitMs[c]);
    if (!w.samples)
        verdict = "unknown (socket not watched)";
    else if (w.withData * 2 > w.samples)
        verdict = "APP: the packets were in the console and the app did not read them";
    else if (!w.anyBeacons)
        verdict = "OUTSIDE THE APP: nothing reached the console (no beacons to tell Wi-Fi from internet)";
    else if (bestBeaconWait != UINT64_MAX && bestBeaconWait * 2 < pauseMs)
        verdict = "BEFORE THE CONSOLE: nothing reached it for the stream while the PC's beacons kept coming";
    else
        verdict = "CONSOLE WI-FI OR ALL TRAFFIC: the PC's beacons stopped too";
    XC_LOGI("netdiag: pause %llu ms, packets %lld then %lld; missing before it %zu (oldest %llu ms); holes after it: %s; "
            "%d packets in the first 50 ms (%.1f ms); app: the packet before took %.2f ms, idle %.1f ms after it; %s; verdict %s",
            static_cast<unsigned long long>(pauseMs), static_cast<long long>(p.highestBefore),
            static_cast<long long>(p.firstAfter), p.missingBefore, static_cast<unsigned long long>(p.oldestMissingMs), holes,
            p.burstPackets, (p.burstLastUs - p.t1Us) / 1000.0, p.prevCallUs / 1000.0, p.idleUs / 1000.0, w.text.c_str(), verdict);
}

uint64_t H264Receiver::firstPacketUs(uint32_t rtpTimestamp) const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    for (const auto& f : firstPacket_)
        if (f.second && f.first == rtpTimestamp) return f.second;
    return 0;
}

void H264Receiver::recordNackReturn(uint64_t delayMs) {
    const size_t bin = std::min<size_t>(kNackHistBins - 1, static_cast<size_t>(delayMs));
    if (nackReturnSamples_ >= 2000) {
        nackReturnHist_.fill(0);
        nackReturnSamples_ = 0;
    }
    ++nackReturnHist_[bin];
    ++nackReturnSamples_;
}

uint64_t H264Receiver::p95NackReturnMsLocked() const {
    if (nackReturnSamples_ < 4) return 0;
    const uint32_t target = (nackReturnSamples_ * 95u + 99u) / 100u;
    uint32_t acc = 0;
    for (size_t i = 0; i < kNackHistBins; ++i) {
        acc += nackReturnHist_[i];
        if (acc >= target) return static_cast<uint64_t>(i + 1);
    }
    return static_cast<uint64_t>(kNackHistBins);
}

uint64_t H264Receiver::p95NackReturnMs() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return p95NackReturnMsLocked();
}

uint64_t H264Receiver::lossWaitMsLocked() const {
    const int rtt = rttMs_;
    const uint64_t p95 = p95NackReturnMsLocked();
    uint64_t target = waitMs_;
    uint64_t dynamicMin = waitMs_;
    if (rtt > 0) {
        dynamicMin = (rtt < 30) ? std::max<uint64_t>(40, static_cast<uint64_t>(rtt) * 2 + 15) : waitMs_;
        target = std::clamp<uint64_t>(static_cast<uint64_t>(rtt) * 2 + 30, dynamicMin, 300);
    }
    if (p95 > 0) {
        target = std::clamp<uint64_t>(std::max(target, p95 + 15), std::min<uint64_t>(dynamicMin, 45), 300);
    }
    return target;
}

uint64_t H264Receiver::lossWaitMs() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return lossWaitMsLocked();
}

uint64_t H264Receiver::renackMs() const {
    const int rtt = rttMs_;
    if (rtt <= 0) return kRenackMs;
    const uint64_t dynamicMin = (rtt < 30) ? std::max<uint64_t>(20, static_cast<uint64_t>(rtt) + 6) : kRenackMs;
    return std::clamp<uint64_t>(static_cast<uint64_t>(rtt) + 10, dynamicMin, 250);
}

}  // namespace xc::stream
