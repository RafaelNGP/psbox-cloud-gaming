// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "stream/video_repair.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <limits>
#include <sstream>

namespace xc::stream {

namespace {

struct LineView {
    size_t start = 0;
    size_t contentLen = 0;
    size_t end = 0;
};

LineView nextLine(const std::string& s, size_t pos) {
    LineView lv;
    lv.start = pos;
    size_t nl = s.find('\n', pos);
    if (nl == std::string::npos) {
        lv.end = s.size();
        lv.contentLen = s.size() - pos;
    } else {
        lv.end = nl + 1;
        lv.contentLen = nl - pos;
    }
    if (lv.contentLen > 0 && s[pos + lv.contentLen - 1] == '\r') --lv.contentLen;
    return lv;
}

bool startsWith(std::string_view sv, std::string_view prefix) {
    return sv.size() >= prefix.size() && sv.substr(0, prefix.size()) == prefix;
}

bool isVideoMediaLine(std::string_view sv) {
    return startsWith(sv, "m=video") && (sv.size() == 7 || sv[7] == ' ' || sv[7] == '\t');
}

std::string_view nextToken(std::string_view& sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    size_t n = 0;
    while (n < sv.size() && sv[n] != ' ' && sv[n] != '\t' && sv[n] != ';') ++n;
    std::string_view tok = sv.substr(0, n);
    sv.remove_prefix(n);
    return tok;
}

bool parseU32(std::string_view sv, uint32_t maxVal, uint32_t& out) {
    if (sv.empty()) return false;
    uint32_t v = 0;
    for (char ch : sv) {
        if (ch < '0' || ch > '9') return false;
        uint32_t d = static_cast<uint32_t>(ch - '0');
        if (v > (maxVal - d) / 10u) return false;
        v = v * 10u + d;
    }
    out = v;
    return true;
}

bool iequal(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool icontains(std::string_view hay, std::string_view needle) {
    if (needle.empty() || needle.size() > hay.size()) return false;
    for (size_t i = 0; i <= hay.size() - needle.size(); ++i) {
        if (iequal(hay.substr(i, needle.size()), needle)) return true;
    }
    return false;
}

uint16_t readBe16(const uint8_t* p) {
    return static_cast<uint16_t>((uint16_t(p[0]) << 8) | p[1]);
}

uint32_t readBe32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

void writeBe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v);
}

void writeBe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}

size_t rtpHeaderLength(const uint8_t* p, size_t n) {
    if (!p || n < 12 || (p[0] >> 6) != 2) return 0;
    size_t h = 12u + 4u * (p[0] & 0x0Fu);
    if (h > n) return 0;
    if (p[0] & 0x10u) {
        if (n - h < 4) return 0;
        size_t words = readBe16(p + h + 2);
        if (words > (n - h - 4) / 4) return 0;
        h += 4 + words * 4;
    }
    return h;
}

size_t rtpPayloadEnd(const uint8_t* p, size_t n, size_t hdrLen) {
    size_t end = n;
    if (p[0] & 0x20u) {
        if (n <= hdrLen) return 0;
        size_t pad = p[n - 1];
        if (pad == 0 || pad > n - hdrLen) return 0;
        end -= pad;
    }
    return end;
}

int allocFreePt(bool used[128], int preferred) {
    if (preferred >= 0 && preferred < 128 && !used[preferred]) {
        used[preferred] = true;
        return preferred;
    }
    for (int pt = 96; pt < 128; ++pt) {
        if (!used[pt]) {
            used[pt] = true;
            return pt;
        }
    }
    for (int pt = 35; pt < 96; ++pt) {
        if (!used[pt]) {
            used[pt] = true;
            return pt;
        }
    }
    return -1;
}

struct VideoBounds {
    bool found = false;
    bool active = false;
    size_t start = 0;
    size_t lineEnd = 0;
    size_t body = 0;
    size_t end = 0;
    std::string newline = "\r\n";
};

VideoBounds findVideoSection(const std::string& sdp) {
    VideoBounds vb;
    size_t pos = 0;
    while (pos < sdp.size()) {
        LineView lv = nextLine(sdp, pos);
        std::string_view line(sdp.data() + lv.start, lv.contentLen);
        if (startsWith(line, "m=")) {
            if (vb.found && vb.end == sdp.size()) {
                vb.end = lv.start;
            }
            if (isVideoMediaLine(line)) {
                vb.found = true;
                std::string_view rest = line.substr(7);
                uint32_t port = 0;
                vb.active = parseU32(nextToken(rest), 65535, port) && port != 0;
                vb.start = lv.start;
                vb.lineEnd = lv.start + lv.contentLen;
                vb.body = lv.end;
                vb.end = sdp.size();
                vb.newline = (lv.end >= 2 && sdp[lv.end - 2] == '\r') ? "\r\n" : "\n";
            }
        }
        pos = lv.end;
    }
    return vb;
}

}  // namespace

bool patchSdpVideoBandwidth(std::string& sdp, uint32_t kbps) {
    if (sdp.empty() || kbps == 0) return false;
    const std::string nl = (sdp.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
    const std::string bwLine = "b=AS:" + std::to_string(kbps) + nl;

    std::string out;
    out.reserve(sdp.size() + bwLine.size() + 16);
    size_t pos = 0;
    bool inVideo = false;
    bool wrote = false;
    uint32_t sections = 0;

    while (pos < sdp.size()) {
        LineView lv = nextLine(sdp, pos);
        std::string_view content(sdp.data() + lv.start, lv.contentLen);
        if (startsWith(content, "m=")) {
            if (inVideo && !wrote) out += bwLine;
            inVideo = isVideoMediaLine(content);
            wrote = false;
            if (inVideo) ++sections;
        } else if (inVideo && startsWith(content, "b=AS:")) {
            if (!wrote) {
                out += bwLine;
                wrote = true;
            }
            pos = lv.end;
            continue;
        } else if (inVideo && !wrote && !startsWith(content, "i=") && !startsWith(content, "c=")) {
            out += bwLine;
            wrote = true;
        }
        out.append(sdp, lv.start, lv.end - lv.start);
        pos = lv.end;
    }
    if (inVideo && !wrote) {
        if (!out.empty() && out.back() != '\n') out += nl;
        out += bwLine;
    }
    if (sections == 0) return false;
    sdp = std::move(out);
    return true;
}

SdpVideoBandwidthInfo inspectSdpVideoBandwidth(const std::string& sdp) {
    SdpVideoBandwidthInfo info;
    size_t pos = 0;
    bool inVideo = false;
    while (pos < sdp.size()) {
        LineView lv = nextLine(sdp, pos);
        std::string_view content(sdp.data() + lv.start, lv.contentLen);
        if (startsWith(content, "m=")) {
            inVideo = isVideoMediaLine(content);
            if (inVideo) ++info.videoSections;
        } else if (inVideo && startsWith(content, "b=AS:")) {
            uint32_t kbps = 0;
            if (parseU32(content.substr(5), std::numeric_limits<uint32_t>::max(), kbps)) {
                if (info.asLines == 0) info.firstAsKbps = kbps;
                ++info.asLines;
            } else {
                ++info.malformedAsLines;
            }
        }
        pos = lv.end;
    }
    return info;
}

bool patchOfferWithRtxAndFlexFec(std::string& sdp, RtxFecOffer& outOffer) {
    outOffer = {};
    VideoBounds vb = findVideoSection(sdp);
    if (!vb.found || !vb.active) return false;

    bool used[128]{};
    bool hasRtx = false;
    bool hasFec = false;
    std::vector<uint8_t> h264Pts;

    // Collect payload types on m=video
    {
        LineView mlv = nextLine(sdp, vb.start);
        std::string_view rest(sdp.data() + mlv.start, mlv.contentLen);
        (void)nextToken(rest);  // m=video
        (void)nextToken(rest);  // port
        (void)nextToken(rest);  // proto
        while (!rest.empty()) {
            std::string_view tok = nextToken(rest);
            if (tok.empty()) break;
            uint32_t pt = 0;
            if (parseU32(tok, 127, pt)) used[pt] = true;
        }
    }

    size_t pos = vb.body;
    while (pos < vb.end) {
        LineView lv = nextLine(sdp, pos);
        std::string_view line(sdp.data() + lv.start, lv.contentLen);
        if (startsWith(line, "a=rtpmap:")) {
            std::string_view rest = line.substr(9);
            uint32_t pt = 0;
            if (parseU32(nextToken(rest), 127, pt)) {
                used[pt] = true;
                std::string_view codec = nextToken(rest);
                if (iequal(codec, "H264/90000")) h264Pts.push_back(static_cast<uint8_t>(pt));
                else if (iequal(codec, "rtx/90000")) hasRtx = true;
                else if (iequal(codec, "flexfec-03/90000")) hasFec = true;
            }
        }
        pos = lv.end;
    }

    if (h264Pts.empty()) return false;
    outOffer.mediaPt = h264Pts.front();

    std::string extraPts;
    std::string extraAttrs;

    if (!hasRtx) {
        // Pair each offered H.264 payload type with a dedicated RTX payload type
        // so the server can accept whichever H.264 profile it picks (High/Main/CB).
        for (size_t i = 0; i < h264Pts.size(); ++i) {
            const uint8_t mpt = h264Pts[i];
            int preferred = (i == 0 && mpt == 102) ? 103 : (mpt + 1 < 128 ? mpt + 1 : 96);
            int rtxPt = allocFreePt(used, preferred);
            if (rtxPt < 0) break;
            extraPts += " " + std::to_string(rtxPt);
            extraAttrs += "a=rtpmap:" + std::to_string(rtxPt) + " rtx/90000" + vb.newline;
            extraAttrs += "a=fmtp:" + std::to_string(rtxPt) + " apt=" + std::to_string(mpt) + vb.newline;
            outOffer.rtxPairs.emplace_back(mpt, static_cast<uint8_t>(rtxPt));
            if (outOffer.rtxPt == 0) outOffer.rtxPt = static_cast<uint8_t>(rtxPt);
        }
    }

    if (!hasFec) {
        int fecPt = allocFreePt(used, 49);
        if (fecPt >= 0) {
            extraPts += " " + std::to_string(fecPt);
            extraAttrs += "a=rtpmap:" + std::to_string(fecPt) + " flexfec-03/90000" + vb.newline;
            extraAttrs += "a=fmtp:" + std::to_string(fecPt) + " repair-window=10000000" + vb.newline;
            outOffer.fecPt = static_cast<uint8_t>(fecPt);
        }
    }

    if (extraPts.empty() && extraAttrs.empty()) return true;

    std::string out;
    out.reserve(sdp.size() + extraPts.size() + extraAttrs.size() + 8);
    out.append(sdp, 0, vb.lineEnd);
    out += extraPts;
    out.append(sdp, vb.lineEnd, vb.end - vb.lineEnd);
    if (vb.end > 0 && sdp[vb.end - 1] != '\n') out += vb.newline;
    out += extraAttrs;
    out.append(sdp, vb.end, sdp.size() - vb.end);
    sdp = std::move(out);
    return true;
}

RtxFecNegotiation parseAnswerRtxAndFlexFec(const std::string& answerSdp,
                                           media::VideoCodec codec,
                                           bool requireFidSsrc) {
    RtxFecNegotiation neg;
    VideoBounds vb = findVideoSection(answerSdp);
    if (!vb.found || !vb.active) return neg;
    neg.videoFound = true;

    enum class Codec : uint8_t { Unknown = 0, H264 = 1, H265 = 2, Rtx = 3, FlexFec = 4, Other = 5 };
    const Codec targetCodec = (codec == media::VideoCodec::Hevc) ? Codec::H265 : Codec::H264;
    struct PtMap {
        Codec codec = Codec::Unknown;
        bool aptSeen = false;
        uint8_t apt = 0;
    };
    PtMap maps[128]{};
    bool listed[128]{};
    std::vector<uint8_t> listedOrder;
    struct SsrcTag {
        uint32_t ssrc = 0;
        bool mentionsH264 = false;
        bool mentionsH265 = false;
        bool mentionsOther = false;
    };
    std::vector<SsrcTag> declaredSsrcs;
    struct SsrcPair {
        uint32_t media = 0;
        uint32_t aux = 0;
    };
    std::vector<SsrcPair> fidGroups;
    std::vector<SsrcPair> fecGroups;

    auto findSsrcTag = [&](uint32_t id) -> SsrcTag* {
        for (auto& t : declaredSsrcs) {
            if (t.ssrc == id) return &t;
        }
        return nullptr;
    };
    auto ssrcDeclared = [&](uint32_t id) {
        return findSsrcTag(id) != nullptr;
    };

    {
        LineView mlv = nextLine(answerSdp, vb.start);
        std::string_view rest(answerSdp.data() + mlv.start, mlv.contentLen);
        (void)nextToken(rest);
        (void)nextToken(rest);
        (void)nextToken(rest);
        while (!rest.empty()) {
            std::string_view tok = nextToken(rest);
            if (tok.empty()) break;
            uint32_t pt = 0;
            if (parseU32(tok, 127, pt)) {
                if (!listed[pt]) listedOrder.push_back(static_cast<uint8_t>(pt));
                listed[pt] = true;
            }
        }
    }

    size_t pos = vb.body;
    while (pos < vb.end) {
        LineView lv = nextLine(answerSdp, pos);
        std::string_view line(answerSdp.data() + lv.start, lv.contentLen);
        if (startsWith(line, "a=rtpmap:")) {
            std::string_view rest = line.substr(9);
            uint32_t pt = 0;
            if (parseU32(nextToken(rest), 127, pt)) {
                std::string_view c = nextToken(rest);
                if (iequal(c, "H264/90000")) maps[pt].codec = Codec::H264;
                else if (iequal(c, "H265/90000") || iequal(c, "HEVC/90000")) maps[pt].codec = Codec::H265;
                else if (iequal(c, "rtx/90000")) maps[pt].codec = Codec::Rtx;
                else if (iequal(c, "flexfec-03/90000")) maps[pt].codec = Codec::FlexFec;
                else maps[pt].codec = Codec::Other;
            }
        } else if (startsWith(line, "a=fmtp:")) {
            std::string_view rest = line.substr(7);
            uint32_t pt = 0;
            if (parseU32(nextToken(rest), 127, pt)) {
                while (!rest.empty()) {
                    while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t' || rest.front() == ';')) {
                        rest.remove_prefix(1);
                    }
                    size_t semi = rest.find(';');
                    std::string_view field = (semi == std::string_view::npos) ? rest : rest.substr(0, semi);
                    while (!field.empty() && (field.back() == ' ' || field.back() == '\t')) field.remove_suffix(1);
                    if (startsWith(field, "apt=")) {
                        uint32_t apt = 0;
                        if (parseU32(field.substr(4), 127, apt)) {
                            maps[pt].apt = static_cast<uint8_t>(apt);
                            maps[pt].aptSeen = true;
                        }
                    }
                    if (semi == std::string_view::npos) break;
                    rest.remove_prefix(semi + 1);
                }
            }
        } else if (startsWith(line, "a=ssrc:")) {
            std::string_view rest = line.substr(7);
            uint32_t ssrc = 0;
            if (parseU32(nextToken(rest), std::numeric_limits<uint32_t>::max(), ssrc) && ssrc != 0) {
                SsrcTag* tag = findSsrcTag(ssrc);
                if (!tag && declaredSsrcs.size() < 64) {
                    declaredSsrcs.push_back(SsrcTag{ssrc});
                    tag = &declaredSsrcs.back();
                }
                if (tag) {
                    if (icontains(rest, "h264")) tag->mentionsH264 = true;
                    if (icontains(rest, "h265") || icontains(rest, "hevc")) tag->mentionsH265 = true;
                    if (icontains(rest, "av1") || icontains(rest, "vp8") || icontains(rest, "vp9")) {
                        tag->mentionsOther = true;
                    }
                }
            }
        } else if (startsWith(line, "a=ssrc-group:FID ")) {
            std::string_view rest = line.substr(17);
            uint32_t a = 0, b = 0;
            if (parseU32(nextToken(rest), std::numeric_limits<uint32_t>::max(), a) &&
                parseU32(nextToken(rest), std::numeric_limits<uint32_t>::max(), b) &&
                a != 0 && b != 0 && a != b) {
                fidGroups.push_back(SsrcPair{a, b});
            }
        } else if (startsWith(line, "a=ssrc-group:FEC-FR ")) {
            std::string_view rest = line.substr(20);
            uint32_t a = 0, b = 0;
            if (parseU32(nextToken(rest), std::numeric_limits<uint32_t>::max(), a) &&
                parseU32(nextToken(rest), std::numeric_limits<uint32_t>::max(), b) &&
                a != 0 && b != 0 && a != b) {
                fecGroups.push_back(SsrcPair{a, b});
            }
        } else if (startsWith(line, "a=extmap:") &&
                   (icontains(line, "abs-send-time") || icontains(line, "transport-wide-cc") ||
                    icontains(line, "toffset") || icontains(line, "video-timing"))) {
            neg.mutableExtensions = true;
        }
        pos = lv.end;
    }

    for (uint8_t pt : listedOrder) {
        if (maps[pt].codec == targetCodec) {
            neg.mediaPts.push_back(pt);
            if (neg.mediaPt == 0) neg.mediaPt = pt;
        }
        if (maps[pt].codec == Codec::Rtx && maps[pt].aptSeen &&
            listed[maps[pt].apt] && maps[maps[pt].apt].codec == targetCodec) {
            neg.rtxPtToApt.emplace_back(pt, maps[pt].apt);
            if (neg.rtxPt == 0) {
                neg.rtxPt = pt;
                if (neg.mediaPt == 0) neg.mediaPt = maps[pt].apt;
            }
        }
        if (maps[pt].codec == Codec::FlexFec && neg.fecPt == 0) {
            neg.fecPt = pt;
        }
    }

    std::vector<SsrcPair> validFids;
    for (const auto& g : fidGroups) {
        if (ssrcDeclared(g.media) && ssrcDeclared(g.aux)) {
            validFids.push_back(g);
        }
    }

    bool hasSelectedFid = false;
    SsrcPair selectedFid{};
    if (validFids.size() == 1) {
        selectedFid = validFids.front();
        hasSelectedFid = true;
    } else if (validFids.size() > 1) {
        auto matchesCodec = [&](const SsrcPair& g) {
            const SsrcTag* tm = findSsrcTag(g.media);
            const SsrcTag* tr = findSsrcTag(g.aux);
            const bool h264 = (tm && tm->mentionsH264) || (tr && tr->mentionsH264);
            const bool h265 = (tm && tm->mentionsH265) || (tr && tr->mentionsH265);
            const bool other = (tm && tm->mentionsOther) || (tr && tr->mentionsOther);
            if (targetCodec == Codec::H265) return h265 && !h264 && !other;
            return h264 && !h265 && !other;
        };
        for (const auto& g : validFids) {
            if (matchesCodec(g)) {
                selectedFid = g;
                hasSelectedFid = true;
                break;
            }
        }
        if (!hasSelectedFid && requireFidSsrc) {
            selectedFid = validFids.front();
            hasSelectedFid = true;
        }
    }

    if (hasSelectedFid) {
        neg.mediaSsrc = selectedFid.media;
    }
    if (neg.mediaPt != 0 && !neg.rtxPtToApt.empty()) {
        if (hasSelectedFid) {
            neg.rtxAccepted = true;
            neg.mediaSsrc = selectedFid.media;
            neg.rtxSsrc = selectedFid.aux;
        } else if (!requireFidSsrc) {
            neg.rtxAccepted = true;
        }
    }

    if (neg.fecPt != 0) {
        SsrcPair selectedFec{};
        bool hasSelectedFec = false;
        for (const auto& g : fecGroups) {
            if (!ssrcDeclared(g.media) || !ssrcDeclared(g.aux) || g.aux == neg.rtxSsrc) continue;
            if (neg.mediaSsrc != 0 && g.media == neg.mediaSsrc) {
                selectedFec = g;
                hasSelectedFec = true;
                break;
            }
            if (!hasSelectedFec) {
                selectedFec = g;
                hasSelectedFec = true;
            }
        }
        if (hasSelectedFec) {
            neg.fecAccepted = true;
            if (neg.mediaSsrc == 0) neg.mediaSsrc = selectedFec.media;
            neg.fecSsrc = selectedFec.aux;
        }
    }
    return neg;
}

// --- KeyframeLimiter ---

void KeyframeLimiter::reset() {
    history_.fill(0);
    head_ = 0;
    count_ = 0;
    lastGrantedMs_ = 0;
    gapGen_ = grantedGapGen_ = 0;
    idrGen_ = grantedIdrGen_ = 0;
    deferred_ = granted_ = 0;
    hasGrant_ = false;
}

void KeyframeLimiter::observeGap() {
    ++gapGen_;
}

void KeyframeLimiter::observeIdr() {
    ++idrGen_;
}

bool KeyframeLimiter::allowRequest(uint64_t nowMs) {
    while (count_ > 0) {
        uint64_t oldest = history_[head_];
        if (nowMs < oldest || nowMs - oldest < kWindowMs) break;
        head_ = (head_ + 1) % kWindowCap;
        --count_;
    }
    if (count_ >= kWindowCap) {
        ++deferred_;
        return false;
    }
    const bool fresh = (gapGen_ > grantedGapGen_) || (idrGen_ > grantedIdrGen_);
    if (hasGrant_ && nowMs >= lastGrantedMs_ && nowMs - lastGrantedMs_ < kMinIntervalMs && !fresh) {
        ++deferred_;
        return false;
    }
    history_[(head_ + count_) % kWindowCap] = nowMs;
    ++count_;
    lastGrantedMs_ = nowMs;
    grantedGapGen_ = gapGen_;
    grantedIdrGen_ = idrGen_;
    hasGrant_ = true;
    ++granted_;
    return true;
}

// --- VideoRepair (RTX + FlexFEC-03) ---

void VideoRepair::configure(const RtxFecNegotiation& neg) {
    reset();
    rtxEnabled_ = neg.rtxAccepted;
    fecEnabled_ = neg.fecAccepted;
    defaultMediaPt_ = neg.mediaPt;
    rtxPt_ = neg.rtxPt;
    fecPt_ = neg.fecPt;
    mediaSsrc_ = neg.mediaSsrc;
    rtxSsrc_ = neg.rtxSsrc;
    fecSsrc_ = neg.fecSsrc;
    rtxPtToApt_ = neg.rtxPtToApt;
}

void VideoRepair::reset() {
    for (auto& m : media_) m.valid = false;
    for (auto& f : fec_) {
        f.valid = false;
        f.protectedSeqs.clear();
    }
    fecWrite_ = 0;
    rtxRecovered_ = 0;
    fecRecovered_ = 0;
}

bool VideoRepair::isRtxPacket(const uint8_t* rtp, size_t len) const {
    if (!rtxEnabled_ || len < 14 || (rtp[0] >> 6) != 2) return false;
    const uint8_t pt = rtp[1] & 0x7Fu;
    const uint32_t ssrc = readBe32(rtp + 8);
    if (rtxSsrc_ != 0 && ssrc != rtxSsrc_) return false;
    for (const auto& [rpt, apt] : rtxPtToApt_) {
        (void)apt;
        if (rpt == pt) return true;
    }
    return false;
}

bool VideoRepair::isFecPacket(const uint8_t* rtp, size_t len) const {
    if (!fecEnabled_ || len < 32 || (rtp[0] >> 6) != 2) return false;
    const uint8_t pt = rtp[1] & 0x7Fu;
    if (pt != fecPt_) return false;
    const uint32_t ssrc = readBe32(rtp + 8);
    return fecSsrc_ == 0 || ssrc == fecSsrc_;
}

bool VideoRepair::unwrapRtx(const uint8_t* in, size_t inLen, std::vector<uint8_t>& out) const {
    if (!isRtxPacket(in, inLen)) return false;
    const size_t hdrLen = rtpHeaderLength(in, inLen);
    if (hdrLen == 0) return false;
    const size_t end = rtpPayloadEnd(in, inLen, hdrLen);
    if (end < hdrLen + 2) return false;  // need 2-byte Original Sequence Number (OSN)

    const uint8_t rtxPt = in[1] & 0x7Fu;
    uint8_t apt = defaultMediaPt_;
    for (const auto& [rpt, a] : rtxPtToApt_) {
        if (rpt == rtxPt) {
            apt = a;
            break;
        }
    }
    const uint16_t osn = readBe16(in + hdrLen);
    const size_t payloadLen = end - hdrLen - 2;
    out.resize(hdrLen + payloadLen);
    std::memcpy(out.data(), in, hdrLen);
    out[1] = static_cast<uint8_t>((in[1] & 0x80u) | (apt & 0x7Fu));  // restore marker + original PT
    writeBe16(out.data() + 2, osn);
    writeBe32(out.data() + 8, mediaSsrc_ != 0 ? mediaSsrc_ : readBe32(in + 8));
    if (payloadLen > 0) std::memcpy(out.data() + hdrLen, in + hdrLen + 2, payloadLen);
    return true;
}

const VideoRepair::MediaEntry* VideoRepair::findMedia(uint16_t seq, uint32_t ssrc) const {
    const MediaEntry& e = media_[seq % kMediaSlots];
    if (e.valid && e.seq == seq && (ssrc == 0 || e.ssrc == ssrc)) return &e;
    return nullptr;
}

void VideoRepair::storeMedia(const uint8_t* rtp, size_t len, uint64_t nowMs) {
    if (len < 12 || len > kMaxPacketBytes || (rtp[0] >> 6) != 2) return;
    const uint16_t seq = readBe16(rtp + 2);
    const uint32_t ssrc = readBe32(rtp + 8);
    MediaEntry& e = media_[seq % kMediaSlots];
    e.valid = true;
    e.seq = seq;
    e.ssrc = ssrc;
    e.arrivalMs = nowMs;
    e.len = len;
    std::memcpy(e.data.data(), rtp, len);
}

void VideoRepair::expireOld(uint64_t nowMs) {
    for (auto& f : fec_) {
        if (f.valid && nowMs > f.arrivalMs && nowMs - f.arrivalMs > kMaxAgeMs) {
            f.valid = false;
            f.protectedSeqs.clear();
        }
    }
}

bool VideoRepair::tryRecover(FecEntry& fec, uint64_t /*nowMs*/, std::vector<uint8_t>& out) {
    if (!fec.valid || fec.protectedSeqs.empty()) return false;
    int missingCount = 0;
    uint16_t missingSeq = 0;
    for (uint16_t s : fec.protectedSeqs) {
        if (!findMedia(s, fec.protectedSsrc)) {
            ++missingCount;
            missingSeq = s;
            if (missingCount > 1) return false;
        }
    }
    if (missingCount == 0) {
        fec.valid = false;
        fec.protectedSeqs.clear();
        return false;
    }

    // Reconstruct the single missing media packet via XOR of the FEC recovery
    // fields and all present protected media packets (draft-03 / RFC 5109 rules).
    std::array<uint8_t, 12> hdr = fec.headerRecovery;
    uint16_t lenRec = fec.lengthRecovery;
    std::array<uint8_t, kMaxPacketBytes> body = fec.payloadRecovery;
    const size_t maxBody = fec.payloadLen;

    for (uint16_t s : fec.protectedSeqs) {
        if (s == missingSeq) continue;
        const MediaEntry* m = findMedia(s, fec.protectedSsrc);
        if (!m) return false;
        const size_t mHdr = rtpHeaderLength(m->data.data(), m->len);
        const size_t mEnd = mHdr ? rtpPayloadEnd(m->data.data(), m->len, mHdr) : 0;
        if (mHdr == 0 || mEnd < mHdr) return false;
        const size_t mBodyLen = mEnd - mHdr;
        const size_t mRtpLen = mEnd - 12;

        for (size_t i = 0; i < 8; ++i) hdr[i] ^= m->data[i];
        lenRec ^= static_cast<uint16_t>(mRtpLen);
        const size_t xorLen = std::min(mBodyLen, maxBody);
        for (size_t i = 0; i < xorLen; ++i) body[i] ^= m->data[mHdr + i];
    }

    const size_t recTotal = 12u + static_cast<size_t>(lenRec);
    if (recTotal < 12 || recTotal > kMaxPacketBytes) {
        fec.valid = false;
        fec.protectedSeqs.clear();
        return false;
    }
    out.resize(recTotal);
    out[0] = static_cast<uint8_t>(0x80u | (hdr[0] & 0x3Fu));  // RTP version 2
    out[1] = hdr[1];
    writeBe16(out.data() + 2, missingSeq);
    std::memcpy(out.data() + 4, hdr.data() + 4, 4);  // timestamp
    writeBe32(out.data() + 8, fec.protectedSsrc);
    if (lenRec > 0) {
        const size_t copyLen = std::min<size_t>(lenRec, maxBody);
        std::memcpy(out.data() + 12, body.data(), copyLen);
        if (copyLen < lenRec) std::memset(out.data() + 12 + copyLen, 0, lenRec - copyLen);
    }

    fec.valid = false;
    fec.protectedSeqs.clear();
    ++fecRecovered_;
    return true;
}

void VideoRepair::onMediaPacket(const uint8_t* rtp, size_t len, uint64_t nowMs,
                                std::vector<std::vector<uint8_t>>& recoveredOut) {
    if (!fecEnabled_) return;
    expireOld(nowMs);
    storeMedia(rtp, len, nowMs);
    if (len < 12) return;
    const uint16_t seq = readBe16(rtp + 2);
    const uint32_t ssrc = readBe32(rtp + 8);
    for (auto& f : fec_) {
        if (!f.valid || f.protectedSsrc != ssrc) continue;
        bool relevant = false;
        for (uint16_t ps : f.protectedSeqs) {
            if (ps == seq) {
                relevant = true;
                break;
            }
        }
        if (!relevant) continue;
        std::vector<uint8_t> rec;
        if (tryRecover(f, nowMs, rec)) {
            storeMedia(rec.data(), rec.size(), nowMs);
            recoveredOut.push_back(std::move(rec));
        }
    }
}

bool VideoRepair::onFecPacket(const uint8_t* rtp, size_t len, uint64_t nowMs,
                              std::vector<std::vector<uint8_t>>& recoveredOut) {
    if (!isFecPacket(rtp, len)) return false;
    const size_t hdrLen = rtpHeaderLength(rtp, len);
    if (hdrLen == 0) return false;
    const size_t end = rtpPayloadEnd(rtp, len, hdrLen);
    if (end < hdrLen + 20) return false;

    const uint8_t* p = rtp + hdrLen;
    const size_t pLen = end - hdrLen;
    // FlexFEC-03 (draft-03 section 5.1.1) with R=0, F=0 (retransmission mask bit layout):
    //   Bytes 0..1: R(1), F(1), P(1), X(1), CC(4), M(1), PT_recovery(7)
    //   Bytes 2..3: Length recovery (16 bits)
    //   Bytes 4..7: Timestamp recovery (32 bits)
    //   Bytes 8..11: Protected SSRC (32 bits)
    //   Bytes 12..13: SN base (16 bits)
    //   Bytes 14..15: K=0 + 15-bit mask (20-byte header)
    //                 K=0 continues to bytes 16..19 (+31 bits -> 46-bit mask, 24-byte header)
    //                 K=0 continues to bytes 20..27 (+63 bits -> 109-bit mask, 32-byte header)
    const bool rBit = (p[0] & 0x80u) != 0;
    const bool fBit = (p[0] & 0x40u) != 0;
    if (rBit || fBit) return false;  // only flexible mask (R=0, F=0)

    FecEntry entry;
    entry.arrivalMs = nowMs;
    entry.headerRecovery[0] = static_cast<uint8_t>(p[0] & 0x3Fu);
    entry.headerRecovery[1] = p[1];
    entry.lengthRecovery = readBe16(p + 2);
    std::memcpy(entry.headerRecovery.data() + 4, p + 4, 4);
    entry.protectedSsrc = readBe32(p + 8);
    entry.seqBase = readBe16(p + 12);

    auto addMaskBits = [&](uint64_t bits, int count, int baseOffset) {
        for (int i = 0; i < count; ++i) {
            if (bits & (uint64_t(1) << (count - 1 - i))) {
                entry.protectedSeqs.push_back(static_cast<uint16_t>(entry.seqBase + baseOffset + i));
            }
        }
    };

    size_t fecHdrBytes = 20;
    const uint16_t m0 = readBe16(p + 14);
    const bool k0 = (m0 & 0x8000u) != 0;
    addMaskBits(m0 & 0x7FFFu, 15, 0);
    if (!k0) {
        if (pLen < 24) return false;
        fecHdrBytes = 24;
        const uint32_t m1 = readBe32(p + 16);
        const bool k1 = (m1 & 0x80000000u) != 0;
        addMaskBits(m1 & 0x7FFFFFFFu, 31, 15);
        if (!k1) {
            if (pLen < 32) return false;
            fecHdrBytes = 32;
            const uint64_t m2 = (uint64_t(readBe32(p + 20)) << 32) | uint64_t(readBe32(p + 24));
            const bool k2 = (m2 & (uint64_t(1) << 63)) != 0;
            if (!k2) return false;  // unsupported extended mask
            addMaskBits(m2 & ((uint64_t(1) << 63) - 1), 63, 46);
        }
    }

    if (entry.protectedSeqs.empty() || fecHdrBytes > pLen) return false;
    entry.payloadLen = std::min<size_t>(pLen - fecHdrBytes, kMaxPacketBytes);
    std::memcpy(entry.payloadRecovery.data(), p + fecHdrBytes, entry.payloadLen);
    entry.valid = true;

    std::vector<uint8_t> rec;
    if (tryRecover(entry, nowMs, rec)) {
        storeMedia(rec.data(), rec.size(), nowMs);
        recoveredOut.push_back(std::move(rec));
    } else if (entry.valid) {
        fec_[fecWrite_ % kFecSlots] = std::move(entry);
        ++fecWrite_;
    }
    return true;
}

}  // namespace xc::stream
