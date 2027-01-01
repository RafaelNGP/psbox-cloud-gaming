// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "gfn/gfn_session.h"

#include "net/http.h"
#include "platform/platform.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace xc::gfn {

int gfnBitstreamFormatForSdp(const std::string& answerSdp) {
    bool inVideo = false;
    size_t pos = 0;
    while (pos < answerSdp.size()) {
        size_t end = answerSdp.find('\n', pos);
        if (end == std::string::npos) end = answerSdp.size();
        size_t len = end - pos;
        if (len > 0 && answerSdp[pos + len - 1] == '\r') --len;
        const std::string_view line(answerSdp.data() + pos, len);
        pos = (end < answerSdp.size()) ? end + 1 : answerSdp.size();

        if (line.rfind("m=", 0) == 0) {
            inVideo = (line.rfind("m=video", 0) == 0);
            continue;
        }
        if (inVideo && line.rfind("a=rtpmap:", 0) == 0) {
            std::string upper;
            upper.reserve(line.size());
            for (char ch : line) upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
            if (upper.find(" H265/") != std::string::npos || upper.find(" HEVC/") != std::string::npos) {
                return 1;
            }
        }
    }
    return 0;
}

namespace {

struct GfnBitrateBoundsKbps {
    uint32_t minKbps;
    uint32_t startKbps;
    uint32_t maxKbps;
};

GfnBitrateBoundsKbps computeGfnBitrateBoundsKbps(uint32_t requestedMaxKbps) {
    const uint32_t maxKbps = std::max(1000u, requestedMaxKbps);
    const uint32_t floorMinKbps = std::min(4000u, maxKbps / 2u);
    const uint32_t minKbps = std::max(1000u, std::max(floorMinKbps, maxKbps / 4u));
    const uint32_t startKbps = std::clamp((maxKbps * 3u) / 4u, minKbps, maxKbps);
    return {minKbps, startKbps, maxKbps};
}

}  // namespace

std::string patchGfnVideoAnswerSdp(const std::string& answerSdp, uint32_t maxBitrateKbps) {
    const auto bounds = computeGfnBitrateBoundsKbps(maxBitrateKbps);
    maxBitrateKbps = bounds.maxKbps;
    const std::string xGoogleParams =
        "x-google-min-bitrate=" + std::to_string(bounds.minKbps) +
        ";x-google-start-bitrate=" + std::to_string(bounds.startKbps) +
        ";x-google-max-bitrate=" + std::to_string(bounds.maxKbps);

    auto upperCopy = [](std::string_view sv) {
        std::string u;
        u.reserve(sv.size());
        for (char c : sv) u.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        return u;
    };
    auto trimAscii = [](std::string_view sv) {
        while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
        while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t')) sv.remove_suffix(1);
        return sv;
    };
    auto rewriteVideoFmtp = [&](std::string_view params, bool appendXGoogle) {
        std::string rebuilt;
        rebuilt.reserve(params.size() + (appendXGoogle ? xGoogleParams.size() + 2 : 0));
        size_t p = 0;
        while (p < params.size()) {
            size_t semi = params.find(';', p);
            const size_t end = (semi == std::string_view::npos) ? params.size() : semi;
            const std::string_view tok = trimAscii(params.substr(p, end - p));
            p = (semi == std::string_view::npos) ? params.size() : semi + 1;
            if (tok.empty()) continue;
            const size_t eq = tok.find('=');
            const std::string key = upperCopy(trimAscii(eq == std::string_view::npos ? tok : tok.substr(0, eq)));
            if (key == "X-GOOGLE-MIN-BITRATE" || key == "X-GOOGLE-START-BITRATE" ||
                key == "X-GOOGLE-MAX-BITRATE") {
                continue;
            }
            if (!rebuilt.empty()) rebuilt.push_back(';');
            rebuilt.append(tok);
        }
        if (appendXGoogle) {
            if (!rebuilt.empty()) rebuilt.push_back(';');
            rebuilt.append(xGoogleParams);
        }
        return rebuilt;
    };

    // Pre-scan the first m=video section so a=fmtp lines are recognized regardless of order.
    std::vector<int> videoPts;
    {
        bool scanInVideo = false;
        size_t sp = 0;
        while (sp < answerSdp.size()) {
            const size_t nl = answerSdp.find('\n', sp);
            const size_t next = (nl == std::string::npos) ? answerSdp.size() : nl + 1;
            size_t len = (nl == std::string::npos) ? (answerSdp.size() - sp) : (nl - sp);
            if (len > 0 && answerSdp[sp + len - 1] == '\r') --len;
            const std::string_view line(answerSdp.data() + sp, len);
            sp = next;
            if (line.rfind("m=", 0) == 0) {
                if (scanInVideo) break;
                if (line.rfind("m=video ", 0) == 0) scanInVideo = true;
                continue;
            }
            if (scanInVideo && line.rfind("a=rtpmap:", 0) == 0) {
                const std::string up = upperCopy(line);
                if (up.find(" H264/") != std::string::npos ||
                    up.find(" H265/") != std::string::npos ||
                    up.find(" HEVC/") != std::string::npos ||
                    up.find(" AV1/") != std::string::npos) {
                    int pt = -1;
                    const char* b = line.data() + 9;
                    const char* e = line.data() + line.size();
                    const auto [ptr, ec] = std::from_chars(b, e, pt);
                    if (ec == std::errc{} && ptr > b && (ptr == e || *ptr == ' ' || *ptr == '\t') && pt >= 0 &&
                        std::find(videoPts.begin(), videoPts.end(), pt) == videoPts.end()) {
                        videoPts.push_back(pt);
                    }
                }
            }
        }
    }

    std::string out;
    out.reserve(answerSdp.size() + 256);
    bool inVideo = false;
    bool videoHandled = false;
    bool bandwidthEmitted = false;
    std::vector<int> rembPts;
    std::vector<int> twccPts;
    std::vector<int> fmtpPatchedPts;

    auto ensureLineBreak = [&] {
        if (!out.empty() && out.back() != '\n') out += "\r\n";
    };
    auto emitBandwidthIfPending = [&] {
        if (!bandwidthEmitted) {
            ensureLineBreak();
            out += "b=AS:" + std::to_string(maxBitrateKbps) + "\r\n";
            bandwidthEmitted = true;
        }
    };
    auto flushMissingVideoAttrs = [&] {
        emitBandwidthIfPending();
        for (int pt : videoPts) {
            const bool hasRemb = std::find(rembPts.begin(), rembPts.end(), pt) != rembPts.end();
            const bool hasTwcc = std::find(twccPts.begin(), twccPts.end(), pt) != twccPts.end();
            if (!hasRemb && !hasTwcc) {
                ensureLineBreak();
                out += "a=rtcp-fb:" + std::to_string(pt) + " goog-remb\r\n";
                rembPts.push_back(pt);
            }
            if (std::find(fmtpPatchedPts.begin(), fmtpPatchedPts.end(), pt) == fmtpPatchedPts.end()) {
                ensureLineBreak();
                out += "a=fmtp:" + std::to_string(pt) + " " + xGoogleParams + "\r\n";
                fmtpPatchedPts.push_back(pt);
            }
        }
    };

    size_t pos = 0;
    while (pos < answerSdp.size()) {
        const size_t nl = answerSdp.find('\n', pos);
        const size_t nextPos = (nl == std::string::npos) ? answerSdp.size() : nl + 1;
        size_t len = (nl == std::string::npos) ? (answerSdp.size() - pos) : (nl - pos);
        const bool hadCr = (len > 0 && answerSdp[pos + len - 1] == '\r');
        if (hadCr) --len;
        const std::string_view content(answerSdp.data() + pos, len);
        const std::string_view lineEnding =
            (nl == std::string::npos) ? std::string_view{} : (hadCr ? std::string_view{"\r\n"} : std::string_view{"\n"});
        pos = nextPos;

        if (content.rfind("m=", 0) == 0) {
            if (inVideo) {
                flushMissingVideoAttrs();
                inVideo = false;
            }
            if (content.rfind("m=video ", 0) == 0 && !videoHandled) {
                inVideo = true;
                videoHandled = true;
                bandwidthEmitted = false;
                out.append(content);
                if (lineEnding.empty()) out += "\r\n";
                else out.append(lineEnding);
                continue;
            }
        }

        if (inVideo) {
            // Always replace any server-echoed b=AS: or b=TIAS: with our requested bitrate cap.
            if (content.rfind("b=AS:", 0) == 0 || content.rfind("b=TIAS:", 0) == 0) {
                continue;
            }
            // RFC 4566 §5 order inside a media section: m=, i=, c=, b=, k=, a=.
            // Defer b=AS: until after any i= / c= lines.
            if (content.rfind("i=", 0) == 0 || content.rfind("c=", 0) == 0) {
                out.append(content);
                if (lineEnding.empty()) out += "\r\n";
                else out.append(lineEnding);
                continue;
            }
            emitBandwidthIfPending();
            // Preserve TWCC / transport-cc when offered so servers that only
            // negotiate transport-cc (e.g. GeForce NOW) receive native RTCP
            // PT=205/FMT=15 feedback from TwccTracker; fall back to goog-remb
            // only for codecs without transport-cc. Inject x-google-{min,start,max}-bitrate
            // so libwebrtc does not cap streams at ~2.5 Mbps.
            if (content.rfind("a=rtcp-fb:", 0) == 0) {
                const std::string up = upperCopy(content);
                if (up.find(" TRANSPORT-CC") != std::string::npos) {
                    int pt = -1;
                    const char* b = content.data() + 10;
                    const char* e = content.data() + content.size();
                    const auto [p, ec] = std::from_chars(b, e, pt);
                    if (ec == std::errc{} && p > b && (p == e || *p == ' ' || *p == '\t') && pt >= 0) {
                        twccPts.push_back(pt);
                    }
                } else if (up.find(" GOOG-REMB") != std::string::npos) {
                    int pt = -1;
                    const char* b = content.data() + 10;
                    const char* e = content.data() + content.size();
                    const auto [p, ec] = std::from_chars(b, e, pt);
                    if (ec == std::errc{} && p > b && (p == e || *p == ' ' || *p == '\t') && pt >= 0) {
                        rembPts.push_back(pt);
                    }
                }
            } else if (content.rfind("a=fmtp:", 0) == 0) {
                int pt = -1;
                const char* b = content.data() + 7;
                const char* e = content.data() + content.size();
                const auto [p, ec] = std::from_chars(b, e, pt);
                if (ec == std::errc{} && p > b && (p == e || *p == ' ' || *p == '\t') && pt >= 0 &&
                    std::find(videoPts.begin(), videoPts.end(), pt) != videoPts.end()) {
                    const size_t restOff = static_cast<size_t>(p - content.data());
                    const std::string_view rest = trimAscii(content.substr(restOff));
                    const bool firstForPt =
                        std::find(fmtpPatchedPts.begin(), fmtpPatchedPts.end(), pt) == fmtpPatchedPts.end();
                    const std::string rewritten = rewriteVideoFmtp(rest, firstForPt);
                    if (firstForPt) {
                        fmtpPatchedPts.push_back(pt);
                    }
                    if (!rewritten.empty()) {
                        out += "a=fmtp:" + std::to_string(pt) + " " + rewritten;
                        if (lineEnding.empty()) out += "\r\n";
                        else out.append(lineEnding);
                    }
                    continue;
                }
            }
        }

        out.append(content);
        out.append(lineEnding);
    }
    if (inVideo) {
        flushMissingVideoAttrs();
    }
    return out;
}

namespace {

std::string upperAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string trimTrailingSlash(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

std::string hostFromBaseUrl(const std::string& base) {
    net::Url u;
    return net::Url::parse(base, u) ? u.host : base;
}

bool responseMatchesHost(const std::string& polledHost, const std::string& serverId) {
    if (polledHost.empty() || serverId.empty()) return true;
    const auto dot = polledHost.find('.');
    const std::string hostLabel = (dot == std::string::npos) ? polledHost : polledHost.substr(0, dot);
    auto normalize = [](const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c != '-') out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        return out;
    };
    return normalize(hostLabel) == normalize(serverId);
}

// Only follow control hosts issued by CloudMatch under the NVIDIA grid
// domain. Session queries carry the service token.
bool trustedGridHost(const std::string& host) {
    const std::string suffix = ".NVIDIAGRID.NET";
    if (host.size() <= suffix.size() || host.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::string::npos) return false;
    return upperAscii(host.substr(host.size() - suffix.size())) == suffix;
}

std::string sanitizeTrustedSessionBase(const std::string& candidate, const std::string& cfgBase) {
    if (candidate.empty()) return {};
    net::Url u;
    if (!net::Url::parse(trimTrailingSlash(candidate), u)) return {};
    if (u.scheme != "https" || (u.port != 443 && u.port != 0) || u.host.empty()) return {};
    const bool matchesCfg = !cfgBase.empty() && upperAscii(u.host) == upperAscii(hostFromBaseUrl(cfgBase));
    if (!trustedGridHost(u.host) && !matchesCfg) return {};
    return "https://" + u.host;
}

std::string generateDeviceId() {
    uint8_t b[16] = {};
    if (!platform::randomBytes(b, sizeof b)) {
        uint64_t seed = platform::nowUs() ^ (static_cast<uint64_t>(platform::currentProcessId()) << 32);
        for (size_t i = 0; i < sizeof b; ++i) {
            seed ^= seed >> 12;
            seed ^= seed << 25;
            seed ^= seed >> 27;
            b[i] = static_cast<uint8_t>((seed * 0x2545F4914F6CDD1DULL) >> 56);
        }
    }
    b[6] = static_cast<uint8_t>((b[6] & 0x0Fu) | 0x40u);
    b[8] = static_cast<uint8_t>((b[8] & 0x3Fu) | 0x80u);
    char buf[37];
    std::snprintf(buf, sizeof buf,
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                  b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return std::string(buf);
}

std::string describeError(const net::Response& r) {
    if (r.status == 0) return r.error.empty() ? "network error" : r.error;
    std::string msg = "HTTP " + std::to_string(r.status);
    if (auto j = json::parse(r.body); j && j->isObject()) {
        std::string detail = (*j)["errorMessage"].str();
        if (detail.empty()) detail = (*j)["message"].str();
        if (detail.empty()) detail = (*j)["requestStatus"]["statusDescription"].str();
        if (detail.empty()) detail = (*j)["session"]["errorMessage"].str();
        if (!detail.empty()) msg += ": " + detail;
    }
    return msg;
}

void parseIceServerArray(const json::Value& arr, std::vector<stream::IceServerConfig>& out) {
    if (!arr.isArray()) return;
    for (const auto& item : arr.items()) {
        if (!item.isObject()) continue;
        stream::IceServerConfig cfg;
        if (item["urls"].isArray()) {
            for (const auto& u : item["urls"].items()) {
                if (u.isString() && !u.str().empty()) cfg.urls.push_back(u.str());
            }
        } else if (item["urls"].isString() && !item["urls"].str().empty()) {
            cfg.urls.push_back(item["urls"].str());
        } else if (item["url"].isString() && !item["url"].str().empty()) {
            cfg.urls.push_back(item["url"].str());
        }
        cfg.username = item["username"].str();
        cfg.credential = item["credential"].str();
        if (!cfg.urls.empty()) out.push_back(std::move(cfg));
    }
}

void parseCandidateValue(const json::Value& v, std::vector<xcloud::IceCandidate>& out) {
    if (v.isArray()) {
        for (const auto& item : v.items()) parseCandidateValue(item, out);
        return;
    }
    if (!v.isObject()) return;
    std::string cand = v["candidate"].str();
    if (cand.empty()) return;
    xcloud::IceCandidate ic;
    ic.candidate = std::move(cand);
    ic.sdpMid = v["sdpMid"].str();
    ic.sdpMLineIndex = static_cast<int>(v["sdpMLineIndex"].asInt(0));
    out.push_back(std::move(ic));
}

// Strips scheme host/IP/credentials and query strings so diagnostic logs never
// contain server IPs, session IDs, or tokens.
std::string sanitizeResourcePath(const std::string& raw) {
    if (raw.empty()) return "(empty)";
    std::string s = raw;
    if (const auto q = s.find_first_of("?#"); q != std::string::npos) s.resize(q);
    if (const auto schemeEnd = s.find("://"); schemeEnd != std::string::npos) {
        const std::string scheme = s.substr(0, schemeEnd);
        const auto slash = s.find('/', schemeEnd + 3);
        const std::string path = (slash != std::string::npos) ? s.substr(slash) : "/";
        std::string out = scheme + "://<host>" + path;
        if (out.size() > 72) out.resize(72);
        return out;
    }
    if (!s.empty() && s.front() == '/') {
        if (s.size() > 64) s.resize(64);
        return s;
    }
    return "(custom)";
}

int parseWsUrlPort(const std::string& url) {
    const auto schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) return 443;
    const size_t hostStart = schemeEnd + 3;
    const size_t pathStart = url.find_first_of("/?#", hostStart);
    const std::string authority = url.substr(hostStart, pathStart == std::string::npos ? std::string::npos : pathStart - hostStart);
    size_t colon = std::string::npos;
    if (!authority.empty() && authority.front() == '[') {
        const auto rb = authority.find(']');
        if (rb != std::string::npos && rb + 1 < authority.size() && authority[rb + 1] == ':') colon = rb + 1;
    } else {
        colon = authority.rfind(':');
    }
    if (colon == std::string::npos) return 443;
    int port = 443;
    const char* begin = authority.data() + colon + 1;
    const char* end = authority.data() + authority.size();
    const auto [ptr, ec] = std::from_chars(begin, end, port);
    if (ec != std::errc{} || ptr != end || port <= 0 || port > 65535) return 443;
    return port;
}

const char* jsonTypeShort(json::Value::Type t) {
    switch (t) {
        case json::Value::Type::Null:   return "null";
        case json::Value::Type::Bool:   return "bool";
        case json::Value::Type::Number: return "num";
        case json::Value::Type::String: return "str";
        case json::Value::Type::Array:  return "arr";
        case json::Value::Type::Object: return "obj";
    }
    return "?";
}

// Summarizes top-level JSON object keys and value types without printing any values.
std::string summarizeJsonKeys(const json::Value& obj) {
    if (!obj.isObject()) return jsonTypeShort(obj.type());
    std::string out;
    size_t count = 0;
    for (const auto& [k, v] : obj.members()) {
        if (count > 0) out += ',';
        if (count >= 12) {
            out += "...";
            break;
        }
        out += k;
        out += ':';
        out += jsonTypeShort(v.type());
        ++count;
    }
    return out.empty() ? "(empty)" : out;
}

// Prefer NVST attributes, falling back independently to the WebRTC offer.
uint32_t remoteInputValue(std::string_view nvst, std::string_view sdp, std::string_view key,
                          uint32_t fallback, uint32_t min = 0, uint32_t max = UINT32_MAX) {
    for (const auto text : {nvst, sdp}) {
        const auto pos = text.find(key);
        if (pos == std::string_view::npos || (pos && text[pos - 1] != '\n')) continue;
        auto value = text.substr(pos + key.size());
        value = value.substr(0, value.find_first_of("\r\n"));
        if (value == "-1" && max == UINT32_MAX) return UINT32_MAX;
        const bool hex = value.substr(0, 2) == "0x" || value.substr(0, 2) == "0X";
        if (hex) value.remove_prefix(2);
        uint32_t number = 0;
        const char* end = value.data() + value.size();
        const auto [ptr, ec] = std::from_chars(value.data(), end, number, hex ? 16 : 10);
        if (ec == std::errc{} && ptr == end && number >= min && number <= max) return number;
    }
    return fallback;
}

bool isTruthyJsonError(const json::Value& v) {
    switch (v.type()) {
        case json::Value::Type::Null:   return false;
        case json::Value::Type::Bool:   return v.asBool();
        case json::Value::Type::Number: return v.asInt() != 0;
        case json::Value::Type::String: return !v.str().empty();
        case json::Value::Type::Array:  return !v.items().empty();
        case json::Value::Type::Object: return !v.members().empty();
    }
    return false;
}

// Sanitized one-line summary of m=video bandwidth/feedback attributes (no IPs/tokens/SSRCs).
std::string summarizeVideoSdpForLog(const std::string& sdp) {
    bool inVideo = false;
    int64_t bAs = -1;
    int64_t bTias = -1;
    int remb = 0;
    int twcc = 0;
    int xGoogleMax = -1;
    size_t pos = 0;
    while (pos < sdp.size()) {
        const size_t nl = sdp.find('\n', pos);
        const size_t next = (nl == std::string::npos) ? sdp.size() : nl + 1;
        size_t len = (nl == std::string::npos) ? (sdp.size() - pos) : (nl - pos);
        if (len > 0 && sdp[pos + len - 1] == '\r') --len;
        const std::string_view line(sdp.data() + pos, len);
        pos = next;
        if (line.rfind("m=", 0) == 0) {
            if (inVideo) break;
            if (line.rfind("m=video ", 0) == 0) inVideo = true;
            continue;
        }
        if (!inVideo) continue;
        if (line.rfind("b=AS:", 0) == 0) {
            int64_t v = -1;
            const auto [p, ec] = std::from_chars(line.data() + 5, line.data() + line.size(), v);
            if (ec == std::errc{} && p > line.data() + 5) bAs = v;
        } else if (line.rfind("b=TIAS:", 0) == 0) {
            int64_t v = -1;
            const auto [p, ec] = std::from_chars(line.data() + 7, line.data() + line.size(), v);
            if (ec == std::errc{} && p > line.data() + 7) bTias = v;
        } else if (line.rfind("a=rtcp-fb:", 0) == 0) {
            const std::string up = upperAscii(std::string(line));
            if (up.find(" GOOG-REMB") != std::string::npos) ++remb;
            if (up.find(" TRANSPORT-CC") != std::string::npos) ++twcc;
        } else if (line.rfind("a=fmtp:", 0) == 0) {
            const std::string up = upperAscii(std::string(line));
            const auto at = up.find("X-GOOGLE-MAX-BITRATE=");
            if (at != std::string::npos) {
                int v = -1;
                const char* b = up.data() + at + 21;
                const auto [p, ec] = std::from_chars(b, up.data() + up.size(), v);
                if (ec == std::errc{} && p > b) xGoogleMax = v;
            }
        }
    }
    char buf[160];
    std::snprintf(buf, sizeof buf, "bAS=%lld bTIAS=%lld remb=%d twcc=%d xGoogleMax=%d",
                  static_cast<long long>(bAs), static_cast<long long>(bTias), remb, twcc, xGoogleMax);
    return std::string(buf);
}

// Sanitized numeric-only summary of known bitrate/BWE keys inside server nvstSdp /
// nvstServerOverrides blobs (never logs IPs, tokens, session IDs, or arbitrary strings).
std::string summarizeNvstBitrateForLog(std::string_view nvstSdp, std::string_view overrides) {
    auto extractInt = [](std::string_view text, std::string_view key, int64_t& outVal) {
        size_t pos = 0;
        while ((pos = text.find(key, pos)) != std::string_view::npos) {
            const size_t valPos = pos + key.size();
            pos = valPos;
            size_t i = valPos;
            while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '"')) ++i;
            int64_t v = -1;
            const auto [p, ec] = std::from_chars(text.data() + i, text.data() + text.size(), v);
            if (ec == std::errc{} && p > text.data() + i) {
                outVal = v;
                return true;
            }
        }
        return false;
    };
    int64_t maxKbps = -1, minKbps = -1, initKbps = -1, peakKbps = -1, bwe = -1, drc = -1;
    for (std::string_view src : {nvstSdp, overrides}) {
        if (src.empty()) continue;
        extractInt(src, "vqos.bw.maximumBitrateKbps:", maxKbps);
        extractInt(src, "vqos.bw.minimumBitrateKbps:", minKbps);
        extractInt(src, "video.initialBitrateKbps:", initKbps);
        extractInt(src, "vqos.bw.serverPeakBitrateKbps:", peakKbps);
        extractInt(src, "vqos.bw.enableBandwidthEstimation:", bwe);
        extractInt(src, "vqos.drc.enable:", drc);
    }
    char buf[160];
    std::snprintf(buf, sizeof buf, "min=%lld init=%lld max=%lld peak=%lld bwe=%lld drc=%lld",
                  static_cast<long long>(minKbps), static_cast<long long>(initKbps),
                  static_cast<long long>(maxKbps), static_cast<long long>(peakKbps),
                  static_cast<long long>(bwe), static_cast<long long>(drc));
    return std::string(buf);
}

}  // namespace

GfnSessionClient::GfnSessionClient(GfnSessionConfig cfg) : cfg_(std::move(cfg)) {
    cfg_.streamingBaseUrl = trimTrailingSlash(cfg_.streamingBaseUrl);
    if (cfg_.streamingBaseUrl.empty()) {
        cfg_.streamingBaseUrl = "https://prod.cloudmatchbeta.nvidiagrid.net";
    }
    if (cfg_.clientType.empty()) cfg_.clientType = "BROWSER";
    if (cfg_.authScheme.empty()) cfg_.authScheme = "GFNJWT";
    if (cfg_.deviceId.empty()) cfg_.deviceId = generateDeviceId();
    setResolution(cfg_.requestedWidth, cfg_.requestedHeight, cfg_.requestedFps);
}

GfnSessionClient::GfnSessionClient(const auth::GfnProfile& profile, const auth::GfnEndpoints& endpoints,
                                   std::string regionOverride) {
    cfg_.accessToken = profile.streamingToken();
    userInfoUrl_ = endpoints.userInfoUrl;
    userInfoToken_ = profile.accessToken;
    cfg_.authScheme = endpoints.authScheme.empty() ? "GFNJWT" : endpoints.authScheme;
    cfg_.streamingBaseUrl = trimTrailingSlash(
        !profile.streamingBaseUrl.empty() ? profile.streamingBaseUrl : endpoints.cloudMatchBase);
    if (cfg_.streamingBaseUrl.empty()) {
        cfg_.streamingBaseUrl = "https://prod.cloudmatchbeta.nvidiagrid.net";
    }
    cfg_.clientType = "BROWSER";
    cfg_.vpcId = !regionOverride.empty() ? std::move(regionOverride) : profile.vpcId;
    cfg_.tier = profile.tier;
    const auto policy = provider::policyForTier(cfg_.tier);
    cfg_.requestedWidth = policy.maxWidth;
    cfg_.requestedHeight = policy.maxHeight;
    cfg_.requestedFps = policy.maxFps;
    cfg_.deviceId = profile.deviceId.empty() ? generateDeviceId() : profile.deviceId;
    setResolution(cfg_.requestedWidth, cfg_.requestedHeight, cfg_.requestedFps);
}

GfnSessionClient::~GfnSessionClient() {
    stopSession();
}

void GfnSessionClient::updateCredentials(const auth::GfnProfile& profile) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.accessToken = profile.streamingToken();
    userInfoToken_ = profile.accessToken;
}

void GfnSessionClient::setResolution(int width, int height, int fps) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto policy = provider::policyForTier(cfg_.tier);
    cfg_.requestedWidth = std::clamp(width > 0 ? width : policy.maxWidth, 640, policy.maxWidth);
    cfg_.requestedHeight = std::clamp(height > 0 ? height : policy.maxHeight, 360, policy.maxHeight);
    cfg_.requestedFps = std::clamp(fps > 0 ? fps : policy.maxFps, 30, policy.maxFps);
    if (cfg_.requestedHeight >= 2160 && cfg_.requestedMaxBitrate < 45000000u) {
        cfg_.requestedMaxBitrate = 50000000u;
    } else if (cfg_.requestedHeight >= 1440 && cfg_.requestedMaxBitrate < 35000000u) {
        cfg_.requestedMaxBitrate = 40000000u;
    } else if (cfg_.requestedHeight <= 720) {
        cfg_.requestedMaxBitrate = std::min(cfg_.requestedMaxBitrate, 15000000u);
    }
}

void GfnSessionClient::setMaxBitrate(uint32_t bps) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.requestedMaxBitrate = bps;
}

void GfnSessionClient::setAccountLinked(bool linked) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.accountLinked = linked;
}

std::string gfnLanguageCodeForUi(const std::string& uiLang) {
    std::string norm;
    norm.reserve(uiLang.size());
    for (char c : uiLang) {
        if (c == '_') c = '-';
        norm += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (norm.rfind("ko", 0) == 0) return "ko_KR";
    if (norm.rfind("pt", 0) == 0) return "pt_BR";
    if (norm.rfind("es", 0) == 0) return "es_ES";
    if (norm.rfind("fr", 0) == 0) return "fr_FR";
    if (norm.rfind("de", 0) == 0) return "de_DE";
    if (norm.rfind("it", 0) == 0) return "it_IT";
    return "en_US";
}

std::string gfnKeyboardLayoutForUi(const std::string& uiLang) {
    std::string code = gfnLanguageCodeForUi(uiLang);
    for (char& c : code) {
        if (c == '_') c = '-';
    }
    return code;
}

void GfnSessionClient::setLanguage(const std::string& uiLang) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.languageCode = gfnLanguageCodeForUi(uiLang);
    cfg_.keyboardLayout = gfnKeyboardLayoutForUi(uiLang);
}

void GfnSessionClient::setWsTransportFactory(net::WebSocketClient::TransportFactory factory) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.wsTransportFactory = std::move(factory);
}

std::vector<std::pair<std::string, std::string>> GfnSessionClient::buildHeaders(bool includeContentType,
                                                                              bool serverInfo) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::pair<std::string, std::string>> headers;
    if (!cfg_.accessToken.empty()) {
        headers.emplace_back("Authorization", cfg_.authScheme + " " + cfg_.accessToken);
    }
    const auto agent = "PSBoxCloudGaming/2.0.0 GFN-PC/" + cfg_.clientVersion;
    headers.emplace_back("User-Agent", agent);
    headers.emplace_back("X-NV-Client-Identity", agent);
    headers.emplace_back("X-Device-Id", cfg_.deviceId);
    headers.emplace_back("NV-Client-Id", cfg_.clientId);
    // Discovery (/v2/serverInfo) uses NATIVE/NVIDIA-CLASSIC to match catalog
    // region discovery on Alliance Partners; /v2/session uses BROWSER/WEBRTC
    // so CloudMatch allocates WebRTC signaling endpoints.
    const std::string effectiveClientType = serverInfo
                                                ? std::string("NATIVE")
                                                : (cfg_.clientType.empty() ? std::string("BROWSER") : cfg_.clientType);
    const bool browser = !serverInfo && effectiveClientType == "BROWSER";
    headers.emplace_back("NV-Client-Streamer", browser ? "WEBRTC" : "NVIDIA-CLASSIC");
    headers.emplace_back("NV-Device-Make", "UNKNOWN");
    headers.emplace_back("NV-Device-Model", "UNKNOWN");
    headers.emplace_back("NV-Device-Type", "DESKTOP");
    headers.emplace_back("NV-Browser-Type", "CHROME");
    headers.emplace_back("Origin", "https://play.geforcenow.com");
    headers.emplace_back("NV-Device-OS", cfg_.deviceOs);
    headers.emplace_back("Referer", "https://play.geforcenow.com/");
    headers.emplace_back("NV-Client-Version", cfg_.clientVersion);
    headers.emplace_back("NV-Client-Type", effectiveClientType);
    if (includeContentType) {
        headers.emplace_back("Content-Type", browser ? "application/json" : "text/plain");
    }
    return headers;
}

std::string GfnSessionClient::sessionUrl() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return (controlBase_.empty() ? cfg_.streamingBaseUrl : controlBase_) + "/v2/session/" + net::urlEncode(sessionId_);
}

void GfnSessionClient::applySessionJson(const std::string& body, const std::string& polledHost) {
    auto parsed = json::parse(body);
    if (!parsed || !parsed->isObject()) return;

    const json::Value& root = *parsed;
    const json::Value& sess = root["session"].isObject() ? root["session"] : root;

    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto sid = sess["sessionId"].str(); !sid.empty()) {
        sessionId_ = sid;
    }
    if (sess["sessionRequestData"].isObject()) {
        if (const auto dev = sess["sessionRequestData"]["deviceHashId"].str(); !dev.empty()) {
            remoteDeviceId_ = dev;
        }
    }

    // After allocation, the region load balancer may return an old queue
    // position. Always follow sessionControlInfo to the host that owns the queue,
    // even when the response's queuePosition looks stale — staying on the old
    // host causes CloudMatch to reply 503 SESSION_REQUEST_IN_QUEUE_ABANDONED.
    const auto& control = sess["sessionControlInfo"];
    const auto host = control["ip"].isArray() ? control["ip"][0].str() : control["ip"].str();
    const int64_t ctrlPort = control["port"].asInt(443);
    if (!sessionId_.empty() && (ctrlPort == 443 || ctrlPort <= 0) && trustedGridHost(host)) {
        const std::string nextBase = "https://" + host;
        if (!controlBase_.empty() && controlBase_ != nextBase) {
            XC_LOGI("GFN control host changed: %s -> %s",
                    hostFromBaseUrl(controlBase_).c_str(), host.c_str());
        }
        controlBase_ = nextBase;
    }

    const std::string serverId = root["requestStatus"]["serverId"].str();
    const bool replicaHostMismatch = !polledHost.empty() && !responseMatchesHost(polledHost, serverId);

    // ABYA's seatSetupEta stays at 30000 throughout long queues. Never
    // display that provisioning value or a previous poll's ETA as wait time.
    queueEtaSeconds_ = -1;
    int rawQueuePos = -1;
    auto considerQueuePos = [&](int v) {
        if (v > 0) {
            if (rawQueuePos <= 0 || v < rawQueuePos) rawQueuePos = v;
        } else if (v == 0) {
            if (rawQueuePos < 0) rawQueuePos = 0;
        }
    };
    if (sess["sessionProgress"]["queuePosition"].isNumber())
        considerQueuePos(static_cast<int>(sess["sessionProgress"]["queuePosition"].asInt(-1)));
    if (sess["queuePosition"].isNumber())
        considerQueuePos(static_cast<int>(sess["queuePosition"].asInt(-1)));
    if (sess["seatSetupInfo"].isObject()) {
        const auto& seat = sess["seatSetupInfo"];
        if (seat["queuePosition"].isNumber()) {
            considerQueuePos(static_cast<int>(seat["queuePosition"].asInt(-1)));
        }
        if (seat["seatSetupEtaSeconds"].isNumber()) {
            queueEtaSeconds_ = static_cast<int>(seat["seatSetupEtaSeconds"].asInt(-1));
        } else if (seat["seatSetupEtaMs"].isNumber()) {
            queueEtaSeconds_ = static_cast<int>(seat["seatSetupEtaMs"].asInt(0) / 1000);
        }
    }

    // Filter stale load-balancer snapshots (e.g. ABYA nodes stuck on the t=0 queuePosition).
    // Once the queue has advanced at least 3 positions below initialQueuePosition_, never snap
    // back to the initial position (even for repeated stale polls). Non-initial upward jumps
    // >= 20 require 5 consecutive consistent polls; smaller legitimate shifts apply immediately.
    bool staleQueueJump = false;
    if (replicaHostMismatch && queuePosition_ > 0 && rawQueuePos > 0) {
        staleQueueJump = true;
    } else if (rawQueuePos > 0) {
        if (initialQueuePosition_ <= 0) {
            initialQueuePosition_ = rawQueuePos;
            lowestQueuePosition_ = rawQueuePos;
            queuePosition_ = rawQueuePos;
            pendingSpikeCount_ = 0;
            pendingSpikePosition_ = -1;
        } else if (queuePosition_ <= 0 || rawQueuePos <= queuePosition_) {
            queuePosition_ = rawQueuePos;
            lowestQueuePosition_ = (lowestQueuePosition_ <= 0) ? rawQueuePos : std::min(lowestQueuePosition_, rawQueuePos);
            pendingSpikeCount_ = 0;
            pendingSpikePosition_ = -1;
        } else {
            const int delta = rawQueuePos - queuePosition_;
            const bool backToInitial = (initialQueuePosition_ > 0 && lowestQueuePosition_ > 0 &&
                                        lowestQueuePosition_ <= initialQueuePosition_ - 3 &&
                                        rawQueuePos >= initialQueuePosition_ - 2);
            if (backToInitial) {
                staleQueueJump = true;
            } else if (delta >= 20) {
                if (pendingSpikePosition_ > 0 && std::abs(rawQueuePos - pendingSpikePosition_) <= 10) {
                    ++pendingSpikeCount_;
                } else {
                    pendingSpikeCount_ = 1;
                }
                pendingSpikePosition_ = rawQueuePos;
                if (pendingSpikeCount_ < 5) {
                    staleQueueJump = true;
                } else {
                    queuePosition_ = rawQueuePos;
                    pendingSpikeCount_ = 0;
                    pendingSpikePosition_ = -1;
                }
            } else {
                queuePosition_ = rawQueuePos;
                pendingSpikeCount_ = 0;
                pendingSpikePosition_ = -1;
            }
        }
    } else if (rawQueuePos == 0) {
        queuePosition_ = 0;
        pendingSpikeCount_ = 0;
        pendingSpikePosition_ = -1;
    }

    // CloudMatch may return several endpoints. Usage 14 is signaling, while
    // usage 2/17 is the UDP endpoint for ICE-lite (no trickle candidate).
    const auto& connections = sess["connectionInfo"];
    const json::Value* signal = connections.isObject() ? &connections : nullptr;
    const json::Value* media = nullptr;
    auto hostOf = [](const json::Value& conn) {
        return conn["ip"].isArray() ? conn["ip"][0].str() : conn["ip"].str(conn["host"].str());
    };
    int priority = 0;
    for (const auto& c : connections.items()) {
        const int usage = static_cast<int>(c["usage"].asInt());
        if (usage == 2 || usage == 17) {
            if (!media || usage == 2) media = &c;
        } else if (usage == 14 || usage == 16 || usage == 0) {
            const auto path = c["resourcePath"].str();
            int score = usage == 14 ? 2 : 1;
            if (path.rfind("wss://", 0) == 0 || path.rfind("https://", 0) == 0) score = 4;
            else if (usage == 14 && c["appLevelProtocol"].asInt() == 4) score = 3;
            if (score > priority) {
                signal = &c;
                priority = score;
            }
        }
    }
    if (sess["mediaConnectionInfo"].isObject()) media = &sess["mediaConnectionInfo"];
    int sigUsage = -1;
    int sigProto = -1;
    int sigPort = 0;
    std::string sigPathLog = "(none)";
    if (signal) {
        const auto& c = *signal;
        wsHost_ = hostOf(c);
        std::string path = c["resourcePath"].str();
        const auto protocol = c["appLevelProtocol"].asInt();
        const bool rtsp = path.rfind("rtsps://", 0) == 0 || path.rfind("rtsp://", 0) == 0;
        const bool native = rtsp || protocol == 1 || protocol == 6 || c["usage"].asInt() == 16;
        int64_t port = native ? 443 : c["port"].asInt(443);
        if (port <= 0) port = 443;
        sigUsage = static_cast<int>(c["usage"].asInt(-1));
        sigProto = static_cast<int>(protocol);
        sigPort = static_cast<int>(port);
        sigPathLog = sanitizeResourcePath(path);
        if (path.rfind("https://", 0) == 0) path.replace(0, 5, "wss");
        if (rtsp) {
            const auto start = path.find("://") + 3;
            wsHost_ = path.substr(start, path.find_first_of(":/", start) - start);
            if (path.find('@') != std::string::npos) wsHost_.clear();
            path.clear();
        }
        if (path.rfind("wss://", 0) == 0) {
            wsUrl_ = path;
        } else if (!wsHost_.empty() && wsHost_ != "0.0.0.0" && wsHost_ != "::" && port > 0 && port <= 65535) {
            if (path.empty()) path = "/nvst/";
            else if (path.front() != '/' && path.find("://") == std::string::npos) path.insert(path.begin(), '/');
            const auto host = wsHost_.find(':') == std::string::npos ? wsHost_ : "[" + wsHost_ + "]";
            if (path.front() == '/') wsUrl_ = "wss://" + host + ":" + std::to_string(port) + path;
        }
    }
    if (sess["signalingUrl"].str().rfind("wss://", 0) == 0) {
        wsUrl_ = sess["signalingUrl"].str();
        sigPathLog = sanitizeResourcePath(wsUrl_);
        sigPort = parseWsUrlPort(wsUrl_);
    }
    if (media) {
        const auto ip = hostOf(*media);
        const auto port = (*media)["port"].asInt();
        if (!ip.empty() && ip.find_first_not_of("0123456789abcdefABCDEF:.") == std::string::npos &&
            port > 0 && port <= 65535) {
            mediaIp_ = ip;
            mediaPort_ = static_cast<int>(port);
        }
    }

    std::vector<stream::IceServerConfig> parsedIce;
    if (sess["iceServerConfiguration"].isObject()) {
        parseIceServerArray(sess["iceServerConfiguration"]["iceServers"], parsedIce);
        if (parsedIce.empty() && sess["iceServerConfiguration"]["urls"].isArray()) {
            parseIceServerArray(json::Value(json::Value::Array{sess["iceServerConfiguration"]}), parsedIce);
        }
    } else if (sess["iceServerConfiguration"].isArray()) {
        parseIceServerArray(sess["iceServerConfiguration"], parsedIce);
    }
    if (parsedIce.empty() && sess["iceServers"].isArray()) {
        parseIceServerArray(sess["iceServers"], parsedIce);
    }
    if (parsedIce.empty() && root["iceServers"].isArray()) {
        parseIceServerArray(root["iceServers"], parsedIce);
    }
    if (!parsedIce.empty()) {
        iceServers_ = std::move(parsedIce);
    }

    const auto& statusVal = sess["status"];
    if (statusVal.isNumber()) {
        const int st = static_cast<int>(statusVal.asInt(0));
        sessionStatus_ = st;
        if (st == 2 || st == 3) {
            ready_ = true;
            failed_ = false;
        } else if (st == 1 || st == 4 || st == 5 || st == 6) {
            ready_ = false;
            failed_ = false;
        } else if (st < 0 || st >= 7) {
            ready_ = false;
            failed_ = true;
        }
    } else if (statusVal.isString()) {
        const std::string st = upperAscii(statusVal.str());
        if (st == "READY" || st == "RUNNING" || st == "PROVISIONED" || st == "ACTIVE" ||
            st == "STREAMING" || st == "CONNECTED" || st == "SEAT_READY") {
            sessionStatus_ = 2;
            ready_ = true;
            failed_ = false;
        } else if (st == "PAUSED") {
            sessionStatus_ = 4;
            ready_ = false;
            failed_ = false;
        } else if (st == "RESUMING") {
            sessionStatus_ = 6;
            ready_ = false;
            failed_ = false;
        } else if (st == "FAILED" || st == "ERROR" || st == "TERMINATED" || st == "CLOSED" ||
                   st == "CANCELLED" || st == "EXPIRED" || st == "REJECTED" || st == "FINISHED") {
            sessionStatus_ = 7;
            ready_ = false;
            failed_ = true;
        } else {
            ready_ = false;
            failed_ = false;
        }
    }

    // An optional ad flag is not a failure. Stop only when the service
    // actually pauses this queue for an ad that the player cannot display.
    const bool needsAd = sess["sessionAdsRequired"].asBool() || sess["isAdsRequired"].asBool() ||
                         sess["sessionProgress"]["isAdsRequired"].asBool() || sess["sessionAds"].size() > 0;
    if (!ready_ && !failed_ && needsAd && sess["opportunity"]["queuePaused"].asBool()) {
        failed_ = true;
        errorMessage_ = "GeForce NOW paused the queue for an ad. Ad playback is unavailable in PSBox.";
        return;
    }
    if (const std::string errText = sess["errorMessage"].str(); !errText.empty()) {
        errorMessage_ = errText;
    } else if (const std::string topErr = root["errorMessage"].str(); !topErr.empty()) {
        errorMessage_ = topErr;
    }
    if (root["requestStatus"].isObject() && root["requestStatus"]["statusCode"].isNumber() &&
        root["requestStatus"]["statusCode"].asInt(1) != 1) {
        const int64_t code = root["requestStatus"]["statusCode"].asInt(1);
        const std::string reqErr = root["requestStatus"]["statusDescription"].str();
        if (errorMessage_.empty()) {
            errorMessage_ = !reqErr.empty()
                                ? reqErr
                                : ("GeForce NOW request failed (statusCode=" + std::to_string(code) + ")");
        }
        failed_ = true;
        ready_ = false;
    }

    if ((!staleQueueJump || ready_ || failed_) && (signal || media || ready_ || failed_)) {
        const size_t connCount = connections.isArray() ? connections.size() : (connections.isObject() ? 1u : 0u);
        char keyBuf[256];
        std::snprintf(keyBuf, sizeof keyBuf, "%d|%d|%d|%zu|%d|%d|%d|%s|%d|%zu|%d",
                      ready_ ? 1 : 0, failed_ ? 1 : 0, queuePosition_, connCount,
                      sigUsage, sigProto, sigPort, sigPathLog.c_str(),
                      mediaPort_, iceServers_.size(), wsUrl_.empty() ? 0 : 1);
        const std::string stateKey(keyBuf);
        if (stateKey != lastLoggedStateKey_) {
            lastLoggedStateKey_ = stateKey;
            XC_LOGI("GFN session state: ready=%d failed=%d queue=%d conns=%zu sig(usage=%d proto=%d port=%d path=%s) "
                    "media(port=%d) ice=%zu hasWs=%d",
                    ready_ ? 1 : 0, failed_ ? 1 : 0, queuePosition_, connCount,
                    sigUsage, sigProto, sigPort, sigPathLog.c_str(),
                    mediaPort_, iceServers_.size(), wsUrl_.empty() ? 0 : 1);
        }
    }

    const std::string activeHost =
        hostFromBaseUrl(!controlBase_.empty() ? controlBase_ : (!regionalBase_.empty() ? regionalBase_ : cfg_.streamingBaseUrl));
    if (!staleQueueJump && queuePosition_ > 0) {
        const bool shouldLog = (lastLoggedQueuePos_ < 0) || (activeHost != lastLoggedControlHost_) ||
                               (queuePosition_ <= 15 && queuePosition_ != lastLoggedQueuePos_) ||
                               (std::abs(queuePosition_ - lastLoggedQueuePos_) >= 25);
        if (shouldLog) {
            lastLoggedQueuePos_ = queuePosition_;
            lastLoggedControlHost_ = activeHost;
            XC_LOGI("GFN queue progress: pos=%d host=%s", queuePosition_, activeHost.c_str());
        }
    } else if (!staleQueueJump && queuePosition_ == 0 && lastLoggedQueuePos_ > 0) {
        lastLoggedQueuePos_ = 0;
        lastLoggedControlHost_ = activeHost;
        XC_LOGI("GFN queue progress: pos=0 (allocating) host=%s", activeHost.c_str());
    }
}

bool GfnSessionClient::discoverActiveSessions(std::vector<DiscoveredGfnSession>& out, std::string& err) {
    out.clear();
    err.clear();

    std::string cfgBase;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfgBase = trimTrailingSlash(cfg_.streamingBaseUrl);
    }
    if (cfgBase.empty()) {
        err = "GFN streaming base URL is empty";
        return false;
    }

    const auto candidates = auth::gfnCloudMatchCandidates(cfgBase);
    for (size_t idx = 0; idx < candidates.size(); ++idx) {
        const std::string cand = trimTrailingSlash(candidates[idx]);
        net::Request req;
        req.method = "GET";
        req.url = cand + "/v2/session";
        req.headers = buildHeaders(/*includeContentType=*/false, /*serverInfo=*/false);
        req.timeoutMs = 12000;

        net::Response r = net::perform(req);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lastStatus_ = r.status;
        }
        if (!r.ok()) {
            err = "GFN active session discovery failed: " + describeError(r);
            if (r.status == 0 || r.status >= 500) {
                continue;
            }
            return false;
        }

        auto parsed = json::parse(r.body);
        if (!parsed || !parsed->isObject()) {
            err = "GFN active session discovery returned invalid JSON";
            return false;
        }
        const json::Value& root = *parsed;
        if (root["requestStatus"].isObject() && root["requestStatus"]["statusCode"].isNumber() &&
            root["requestStatus"]["statusCode"].asInt(1) != 1) {
            err = describeError(r);
            return false;
        }

        std::vector<const json::Value*> sessionObjs;
        if (root["sessions"].isArray()) {
            for (const auto& item : root["sessions"].items()) {
                if (item.isObject()) sessionObjs.push_back(&item);
            }
        } else if (root["session"].isObject()) {
            sessionObjs.push_back(&root["session"]);
        }

        for (const json::Value* sessPtr : sessionObjs) {
            const json::Value& sess = *sessPtr;
            const std::string sid = sess["sessionId"].str();
            if (sid.empty()) continue;

            int parsedStatus = -1;
            bool isReady = false;
            const auto& statusVal = sess["status"];
            if (statusVal.isNumber()) {
                const int st = static_cast<int>(statusVal.asInt(-1));
                if (st < 0 || st >= 7) continue;
                parsedStatus = st;
                isReady = (st == 2 || st == 3);
            } else if (statusVal.isString()) {
                const std::string st = upperAscii(statusVal.str());
                if (st == "READY" || st == "RUNNING" || st == "PROVISIONED" || st == "ACTIVE" ||
                    st == "STREAMING" || st == "CONNECTED" || st == "SEAT_READY") {
                    parsedStatus = 2;
                    isReady = true;
                } else if (st == "PAUSED") {
                    parsedStatus = 4;
                } else if (st == "RESUMING") {
                    parsedStatus = 6;
                } else if (st == "QUEUED" || st == "PENDING" || st == "SETUP" || st == "SETTING_UP") {
                    parsedStatus = 1;
                } else if (st == "FAILED" || st == "ERROR" || st == "TERMINATED" || st == "CLOSED" ||
                           st == "CANCELLED" || st == "EXPIRED" || st == "REJECTED" || st == "FINISHED") {
                    continue;
                } else {
                    continue;
                }
            } else {
                continue;
            }

            std::string appId;
            auto extractAppId = [&](const json::Value& v) {
                if (!appId.empty()) return;
                if (v.isNumber()) {
                    const int64_t n = v.asInt(0);
                    if (n > 0) appId = std::to_string(n);
                } else if (v.isString()) {
                    appId = v.str();
                }
            };
            if (sess["sessionRequestData"].isObject()) {
                extractAppId(sess["sessionRequestData"]["appId"]);
            }
            extractAppId(sess["appId"]);
            if (appId.empty()) continue;

            std::string title;
            if (sess["sessionRequestData"].isObject()) {
                title = sess["sessionRequestData"]["internalTitle"].str();
            }

            int queuePos = -1;
            if (sess["seatSetupInfo"].isObject() && sess["seatSetupInfo"]["queuePosition"].isNumber()) {
                queuePos = static_cast<int>(sess["seatSetupInfo"]["queuePosition"].asInt(-1));
            } else if (sess["sessionProgress"].isObject() && sess["sessionProgress"]["queuePosition"].isNumber()) {
                queuePos = static_cast<int>(sess["sessionProgress"]["queuePosition"].asInt(-1));
            } else if (sess["queuePosition"].isNumber()) {
                queuePos = static_cast<int>(sess["queuePosition"].asInt(-1));
            }

            std::string controlBase;
            if (sess["sessionControlInfo"].isObject()) {
                const auto& control = sess["sessionControlInfo"];
                const std::string host = control["ip"].isArray() ? control["ip"][0].str() : control["ip"].str();
                const int64_t ctrlPort = control["port"].asInt(443);
                if (!host.empty() && (ctrlPort == 443 || ctrlPort <= 0)) {
                    controlBase = sanitizeTrustedSessionBase("https://" + host, cfgBase);
                }
            }

            DiscoveredGfnSession d;
            d.sessionId = sid;
            d.appId = std::move(appId);
            d.title = std::move(title);
            d.controlBase = std::move(controlBase);
            d.regionalBase = cand;
            d.status = parsedStatus;
            d.queuePosition = queuePos;
            d.ready = isReady;
            out.push_back(std::move(d));
        }

        XC_LOGI("GFN active session discovery: found=%zu host=%s",
                out.size(), hostFromBaseUrl(cand).c_str());
        return true;
    }

    return false;
}

bool GfnSessionClient::startSession(const std::string& appId, std::string& err, const std::string& title) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sessionId_.clear();
        controlBase_.clear();
        regionalBase_.clear();
        lastStatus_ = 0;
        sessionStatus_ = -1;
        queuePosition_ = -1;
        initialQueuePosition_ = -1;
        lowestQueuePosition_ = -1;
        pendingSpikePosition_ = -1;
        pendingSpikeCount_ = 0;
        queueEtaSeconds_ = -1;
        lastLoggedQueuePos_ = -1;
        lastLoggedControlHost_.clear();
        lastLoggedStateKey_.clear();
        ready_ = false;
        failed_ = false;
        errorMessage_.clear();
        wsHost_.clear();
        mediaIp_.clear();
        mediaPort_ = 0;
        remoteDeviceId_.clear();
        wsUrl_.clear();
        iceServers_.clear();
    }
    {
        std::lock_guard<std::mutex> wsLock(wsMutex_);
        if (ws_) ws_->close();
        ws_.reset();
        wsTerminated_ = false;
        lastHbSentMs_ = 0;
        ackId_ = 0;
        remoteInput_ = {};
        pendingRemoteOffer_.clear();
        pendingRemoteIce_.clear();
    }

    GfnSessionConfig cfgCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfgCopy = cfg_;
    }

    // CloudMatch's discovery host may accept catalog requests but cannot
    // allocate a seat. Resolve the advertised regional allocation host first,
    // falling back across known partner regional/global hosts on DNS or 5xx errors.
    if (cfgCopy.streamingBaseUrl.find(".nvidiagrid.net") != std::string::npos) {
        const auto candidates = auth::gfnCloudMatchCandidates(cfgCopy.streamingBaseUrl);
        for (size_t idx = 0; idx < candidates.size(); ++idx) {
            const std::string& cand = candidates[idx];
            net::Request info;
            info.url = cand + "/v2/serverInfo";
            info.headers = buildHeaders(false, /*serverInfo=*/true);
            auto response = net::perform(info);
            auto data = json::parse(response.body);
            if (response.ok() && data) {
                if (idx > 0) {
                    XC_LOGW("GFN serverInfo recovered via fallback host %s (from %s)",
                            hostFromBaseUrl(cand).c_str(), hostFromBaseUrl(cfgCopy.streamingBaseUrl).c_str());
                }
                cfgCopy.streamingBaseUrl = cand;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    controlBase_ = cand;
                }
                const auto& metadata = (*data)["metaData"].items();
                auto valueFor = [&](const std::string& key) {
                    for (const auto& m : metadata)
                        if (m["key"].str() == key) return m["value"].str();
                    return std::string{};
                };
                auto region = valueFor("local-region");
                if (!cfgCopy.vpcId.empty() && !valueFor(cfgCopy.vpcId).empty())
                    region = cfgCopy.vpcId;
                if (region.empty()) region = valueFor("gfn-regions").substr(0, valueFor("gfn-regions").find(','));
                const std::string raw = valueFor(region);
                net::Url url;
                if (!region.empty() && net::Url::parse(raw, url) && url.scheme == "https" &&
                    url.port == 443 && trustedGridHost(url.host)) {
                    cfgCopy.streamingBaseUrl = "https://" + url.host;
                    // The region name selects the endpoint. It is not a zone ID.
                    cfgCopy.vpcId.clear();
                    std::lock_guard<std::mutex> lock(mutex_);
                    controlBase_ = cfgCopy.streamingBaseUrl;
                }
                XC_LOGI("GFN regional allocation: %s", cfgCopy.streamingBaseUrl.c_str());
                break;
            }
            if (response.status != 0 && response.status < 500) break;
        }
    }
    const auto policy = provider::policyForTier(cfgCopy.tier);
    const int width = std::clamp(cfgCopy.requestedWidth, 640, policy.maxWidth);
    const int height = std::clamp(cfgCopy.requestedHeight, 360, policy.maxHeight);
    const int fps = std::clamp(cfgCopy.requestedFps, 30, policy.maxFps);

    json::Value monitor = json::Value::object();
    monitor.set("monitorId", 0);
    monitor.set("positionX", 0);
    monitor.set("positionY", 0);
    monitor.set("dpi", 96);
    monitor.set("displayData", nullptr);
    monitor.set("hdr10PlusGamingData", nullptr);
    monitor.set("widthInPixels", width);
    monitor.set("heightInPixels", height);
    monitor.set("framesPerSecond", fps);
    monitor.set("sdrHdrMode", 0);

    json::Value monitors = json::Value::array();
    monitors.push(std::move(monitor));

    json::Value ctrls = json::Value::array();
    ctrls.push(2);

    json::Value srd = json::Value::object();
    int64_t numericAppId = 0;
    const bool startsWithDigit = !appId.empty() && appId.front() >= '0' && appId.front() <= '9';
    if (startsWithDigit) {
        const char* begin = appId.data();
        const char* end = begin + appId.size();
        const auto [ptr, ec] = std::from_chars(begin, end, numericAppId);
        if (ec == std::errc{} && ptr == end) {
            srd.set("appId", numericAppId);
        } else {
            srd.set("appId", appId);
        }
    } else {
        srd.set("appId", appId);
    }
    json::Value metadata = json::Value::array();
    auto addMeta = [&](const char* key, const std::string& value) {
        auto field = json::Value::object();
        field.set("key", key);
        field.set("value", value);
        metadata.push(std::move(field));
    };
    addMeta("SubSessionId", generateDeviceId());
    addMeta("wssignaling", "1");
    addMeta("GSStreamerType", "WebRTC");
    addMeta("surroundAudioInfo", "2");
    srd.set("metaData", std::move(metadata));
    srd.set("sdkVersion", "1.0");
    srd.set("streamerVersion", 1);
    srd.set("audioMode", 2);
    srd.set("useOps", true);
    srd.set("preferredController", 2);
    srd.set("remoteControllersBitmap", 1);
    srd.set("enhancedStreamMode", 1);
    srd.set("appLaunchMode", 1);
    srd.set("secureRTSPSupported", false);
    srd.set("clientRequestMonitorSettings", std::move(monitors));
    srd.set("availableSupportedControllers", std::move(ctrls));
    // CloudMatch uses the account's age for launch eligibility. Never
    // guess it or persist it in the library, settings or diagnostic log.
    bool hasUserAge = false;
    if (!userInfoToken_.empty() && !userInfoUrl_.empty()) {
        net::Request user;
        user.url = userInfoUrl_;
        user.headers = {{"Authorization", "Bearer " + userInfoToken_}, {"Origin", "https://nvfile"},
                        {"Accept", "application/json"}};
        auto response = net::perform(user);
        if (response.status == 401) {
            std::lock_guard<std::mutex> lock(mutex_);
            lastStatus_ = response.status;
            err = "GeForce NOW account authorization expired";
            return false;
        }
        auto data = json::parse(response.body);
        if (response.ok() && data && (*data)["age"].isNumber()) {
            const auto age = (*data)["age"].asInt(-1);
            if (age >= 0 && age <= 130) {
                srd.set("userAge", age);
                hasUserAge = true;
            }
        }
        if (!hasUserAge) {
            XC_LOGW("GFN userinfo age unavailable (http=%d)", response.status);
        }
    }
    srd.set("internalTitle", title.empty() ? json::Value{} : json::Value(title));
    srd.set("clientTimezoneOffset", 0);
    srd.set("partnerCustomData", nullptr);
    srd.set("parentSessionId", nullptr);
    srd.set("networkTestSessionId", nullptr);
    srd.set("sdrHdrMode", 0);
    srd.set("clientDisplayHdrCapabilities", nullptr);
    srd.set("surroundAudioInfo", 0);
    srd.set("accountLinked", cfgCopy.accountLinked);
    srd.set("enablePersistingInGameSettings", true);
    auto features = json::Value::object();
    features.set("bitDepth", 0);
    features.set("chromaFormat", 0);
    features.set("reflex", false);
    features.set("cloudGsync", false);
    features.set("enabledL4S", false);
    features.set("trueHdr", false);
    features.set("supportedHidDevices", 0);
    features.set("profile", 0);
    features.set("fallbackToLogicalResolution", false);
    features.set("mouseMovementFlags", 0);
    features.set("hidDevices", nullptr);
    features.set("prefilterMode", 0);
    features.set("prefilterSharpness", 0);
    features.set("prefilterNoiseReduction", 0);
    features.set("hudStreamingMode", 0);
    srd.set("requestedStreamingFeatures", std::move(features));
    srd.set("deviceHashId", cfgCopy.deviceId);
    srd.set("clientVersion", "30.0");
    srd.set("clientPlatformName", cfgCopy.clientType == "BROWSER" ? "browser" : cfgCopy.deviceOs == "LINUX" ? "Linux" : cfgCopy.deviceOs);
    srd.set("clientIdentification", "GFN-PC");
    if (!cfgCopy.vpcId.empty()) {
        srd.set("zone", cfgCopy.vpcId);
    }

    json::Value root = json::Value::object();
    root.set("sessionRequestData", std::move(srd));

    {
        std::lock_guard<std::mutex> lock(mutex_);
        regionalBase_ = cfgCopy.streamingBaseUrl;
    }

    net::Request req;
    req.method = "POST";
    const std::string langCode = cfgCopy.languageCode.empty() ? std::string("en_US") : cfgCopy.languageCode;
    const std::string kbdLayout = cfgCopy.keyboardLayout.empty() ? std::string("en-US") : cfgCopy.keyboardLayout;
    req.url = cfgCopy.streamingBaseUrl + "/v2/session?keyboardLayout=" + kbdLayout + "&languageCode=" + langCode;
    req.headers = buildHeaders(true);
    req.body = root.dump();
    req.timeoutMs = 20000;

    XC_LOGI("GFN session start: app=%s host=%s tier=%d linked=%d userAge=%d",
            appId.c_str(), hostFromBaseUrl(cfgCopy.streamingBaseUrl).c_str(),
            static_cast<int>(cfgCopy.tier), cfgCopy.accountLinked ? 1 : 0, hasUserAge ? 1 : 0);
    net::Response r = net::perform(req);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        lastStatus_ = r.status;
    }
    if (!r.ok()) {
        err = "GFN session start failed: " + describeError(r);
        std::lock_guard<std::mutex> lock(mutex_);
        failed_ = true;
        errorMessage_ = err;
        return false;
    }

    applySessionJson(r.body);
    std::lock_guard<std::mutex> lock(mutex_);
    if (sessionId_.empty()) {
        err = "GFN session start response missing sessionId";
        failed_ = true;
        errorMessage_ = err;
        return false;
    }
    if (failed_) {
        err = errorMessage_.empty() ? "GFN session failed to start" : errorMessage_;
        return false;
    }
    XC_LOGI("GFN session created: queuePos=%d eta=%ds ready=%d", queuePosition_, queueEtaSeconds_, ready_ ? 1 : 0);
    return true;
}

bool GfnSessionClient::pollSessionStatus(std::string& err) {
    std::string sid;
    std::string activeControl;
    std::string regionalBase;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sid = sessionId_;
        activeControl = controlBase_;
        regionalBase = !regionalBase_.empty() ? regionalBase_ : cfg_.streamingBaseUrl;
    }
    if (sid.empty()) {
        err = "GFN session is not active";
        return false;
    }

    const std::string encodedSid = net::urlEncode(sid);
    std::string url = (activeControl.empty() ? regionalBase : activeControl) + "/v2/session/" + encodedSid;
    std::string fallbackUrl;
    if (!activeControl.empty() && !regionalBase.empty() && activeControl != regionalBase) {
        fallbackUrl = regionalBase + "/v2/session/" + encodedSid;
    }

    net::Request req;
    req.method = "GET";
    req.url = std::move(url);
    req.headers = buildHeaders(false);
    req.timeoutMs = 15000;

    net::Response r = net::perform(req);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        lastStatus_ = r.status;
    }
    if (!r.ok() && (r.status == 503 || r.status == 502 || r.status == 504 || r.status == 0) && !fallbackUrl.empty()) {
        const std::string primaryErr = describeError(r);
        XC_LOGW("GFN session poll %d on %s (%s); retrying via regional host %s",
                r.status, hostFromBaseUrl(activeControl).c_str(), primaryErr.c_str(),
                hostFromBaseUrl(regionalBase).c_str());
        net::Request fallbackReq;
        fallbackReq.method = "GET";
        fallbackReq.url = std::move(fallbackUrl);
        fallbackReq.headers = buildHeaders(false);
        fallbackReq.timeoutMs = 15000;

        net::Response r2 = net::perform(fallbackReq);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lastStatus_ = r2.status;
        }
        if (r2.ok()) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                controlBase_ = regionalBase;
            }
            XC_LOGI("GFN session poll recovered via regional host %s", hostFromBaseUrl(regionalBase).c_str());
            applySessionJson(r2.body, hostFromBaseUrl(regionalBase));
            std::lock_guard<std::mutex> lock(mutex_);
            if (failed_ && !errorMessage_.empty()) {
                err = errorMessage_;
            }
            return true;
        }
        XC_LOGW("GFN regional fallback poll failed on %s: %s",
                hostFromBaseUrl(regionalBase).c_str(), describeError(r2).c_str());
        err = "GFN session poll failed: " + (!primaryErr.empty() ? primaryErr : describeError(r2));
        return false;
    }
    if (!r.ok()) {
        err = "GFN session poll failed: " + describeError(r);
        return false;
    }

    applySessionJson(r.body, hostFromBaseUrl(activeControl.empty() ? regionalBase : activeControl));
    std::lock_guard<std::mutex> lock(mutex_);
    if (failed_ && !errorMessage_.empty()) {
        err = errorMessage_;
    }
    return true;
}

stream::StreamTransportConfig GfnSessionClient::transportConfig() const {
    std::lock_guard<std::mutex> lock(mutex_);
    stream::StreamTransportConfig tc;
    if (cfg_.requestedHeight >= 1440) tc.resolutionAlias = "1440";
    else if (cfg_.requestedHeight <= 720) tc.resolutionAlias = "720HQ";
    else tc.resolutionAlias = "1080HQ";

    tc.defaultMaxBitrate = cfg_.requestedMaxBitrate;
    tc.remoteOffersFirst = true;
    tc.clientOpensInput = true;
    tc.requiresXboxHandshake = false;
    tc.supportsReconnect = false;
    tc.regionName = cfg_.vpcId;
    tc.iceServers = iceServers_;
    return tc;
}

bool GfnSessionClient::ensureWsConnected(std::string& err) {
    std::lock_guard<std::mutex> wsLock(wsMutex_);
    if (ws_ && ws_->isOpen()) return true;
    if (wsTerminated_) {
        err = "GeForce NOW signaling session ended";
        return false;
    }

    std::string url, sid, mediaIp;
    int mediaPort = 0;
    GfnSessionConfig cfgCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        url = wsUrl_;
        sid = sessionId_;
        mediaIp = mediaIp_;
        mediaPort = mediaPort_;
        cfgCopy = cfg_;
    }
    if (url.empty()) {
        err = "GFN signaling WebSocket URL is empty";
        return false;
    }

    if (cfgCopy.wsTransportFactory) {
        ws_ = std::make_unique<net::WebSocketClient>(cfgCopy.wsTransportFactory());
    } else {
        ws_ = std::make_unique<net::WebSocketClient>();
    }

    net::WebSocketOptions opts;
    opts.connectTimeoutMs = 15000;
    if (sid.empty() || sid.find_first_of("\r\n ") != std::string::npos ||
        url.rfind("wss://", 0) != 0 || url.find_first_of("\r\n @#") != std::string::npos) {
        err = "Invalid GFN signaling endpoint";
        return false;
    }
    peerName_ = "peer-" + cfgCopy.deviceId;
    peerId_ = 0;
    remoteId_ = 1;
    url = trimTrailingSlash(url.substr(0, url.find('?')));
    if (url.size() < 8 || url.compare(url.size() - 8, 8, "/sign_in") != 0) url += "/sign_in";
    const int wsPort = parseWsUrlPort(url);
    const std::string sanitizedPath = sanitizeResourcePath(url);
    url += "?peer_id=" + net::urlEncode(peerName_) + "&version=3.0&peer_role=1&pairing_id=" + net::urlEncode(sid);
    // Signaling uses the seat ID, never forward the OAuth token to the media host.
    opts.headers.emplace_back("Sec-WebSocket-Protocol", "x-nv-sessionid." + sid);
    opts.headers.emplace_back("Origin", "https://play.geforcenow.com");

    if (!ws_->connect(url, opts, err)) {
        XC_LOGW("GFN signaling WS upgrade failed (port=%d path=%s): %s", wsPort, sanitizedPath.c_str(), err.c_str());
        ws_.reset();
        return false;
    }
    wsTerminated_ = false;

    json::Value peer = json::Value::object();
    peer.set("name", peerName_);
    peer.set("browser", "Chrome");
    peer.set("browserVersion", "131");
    peer.set("version", 3);
    peer.set("signalingVersion", "3.0");
    peer.set("connected", true);
    peer.set("id", peerId_);
    peer.set("peer_role", 1);
    peer.set("resolution", std::to_string(cfgCopy.requestedWidth) + "x" + std::to_string(cfgCopy.requestedHeight));

    json::Value msg = json::Value::object();
    msg.set("ackid", ++ackId_);
    msg.set("peer_info", std::move(peer));

    if (!ws_->sendText(msg.dump(), err)) {
        XC_LOGW("GFN signaling peer_info send failed (port=%d path=%s): %s", wsPort, sanitizedPath.c_str(), err.c_str());
        ws_->close();
        ws_.reset();
        ackId_ = 0;
        return false;
    }
    lastHbSentMs_ = 0;
    if (!mediaIp.empty() && mediaPort > 0) {
        const std::string synthCand = "candidate:1 1 UDP 2130706431 " + mediaIp +
                                      " " + std::to_string(mediaPort) + " typ host";
        const bool alreadyQueued = std::any_of(
            pendingRemoteIce_.begin(), pendingRemoteIce_.end(),
            [&](const xcloud::IceCandidate& c) { return c.candidate == synthCand; });
        if (!alreadyQueued) {
            pendingRemoteIce_.push_back({synthCand, "", 0});
        }
    }
    XC_LOGI("GFN signaling WS connected (port=%d path=%s)", wsPort, sanitizedPath.c_str());
    return true;
}

// Called with wsMutex_ held. NVST embeds JSON text inside the peer envelope.
bool GfnSessionClient::sendPeerMessage(const std::string& payload, std::string& err) {
    json::Value peer = json::Value::object();
    peer.set("from", peerId_);
    peer.set("to", remoteId_);
    peer.set("msg", payload);
    json::Value envelope = json::Value::object();
    envelope.set("peer_msg", std::move(peer));
    envelope.set("ackid", ++ackId_);
    if (!ws_->sendText(envelope.dump(), err)) {
        ws_->close();
        ws_.reset();
        wsTerminated_ = true;
        return false;
    }
    return true;
}

bool GfnSessionClient::pumpWsMessage(int timeoutMs, std::string& err) {
    net::WebSocketFrame frame;
    if (!ws_ || !ws_->poll(frame, timeoutMs, err)) {
        return false;
    }
    if (frame.type == net::WebSocketFrame::Type::Close) {
        err = "GFN signaling WebSocket closed";
        return false;
    }

    std::string payload;
    if (frame.type == net::WebSocketFrame::Type::Text) {
        payload = frame.text;
    } else if (frame.type == net::WebSocketFrame::Type::Binary) {
        payload.assign(reinterpret_cast<const char*>(frame.data.data()), frame.data.size());
    } else {
        return true;
    }

    auto j = json::parse(payload);
    if (!j || !j->isObject()) return true;

    const bool isHeartbeat = (*j)["hb"].asInt() != 0 || (*j)["hb"].asBool();
    if (isHeartbeat) {
        XC_LOGD("GFN signaling rx: keys=[%s]", summarizeJsonKeys(*j).c_str());
    } else {
        XC_LOGI("GFN signaling rx: keys=[%s]", summarizeJsonKeys(*j).c_str());
    }

    bool remotePeerDisconnected = false;
    if ((*j)["peer_info"].isObject()) {
        const auto& pi = (*j)["peer_info"];
        if (pi["name"].str() == peerName_) {
            peerId_ = pi["id"].asInt(peerId_);
        } else {
            if (pi["id"].isNumber()) {
                remoteId_ = pi["id"].asInt(remoteId_);
            }
            if (pi["connected"].isBool() && !pi["connected"].asBool()) {
                remotePeerDisconnected = true;
            }
        }
    }
    if ((*j)["ackid"].isNumber()) {
        auto ack = json::Value::object();
        ack.set("ack", (*j)["ackid"]);
        if (!ws_->sendText(ack.dump(), err)) return false;
    }
    if (remotePeerDisconnected) {
        XC_LOGW("GFN signaling remote peer disconnected");
        err = "GeForce NOW signaling session ended";
        return false;
    }
    if (isHeartbeat) {
        const uint64_t now = platform::nowMs();
        if (lastHbSentMs_ == 0 || now < lastHbSentMs_ || now - lastHbSentMs_ >= 2000u) {
            lastHbSentMs_ = now;
            return ws_->sendText(R"({"hb":1})", err);
        }
        return true;
    }
    const bool hasError = isTruthyJsonError((*j)["error"]);
    if (hasError || (*j)["peer_msg"]["msg"].str() == "BYE") {
        XC_LOGW("GFN signaling terminated by server (error=%d bye=%d)",
                hasError ? 1 : 0,
                (*j)["peer_msg"]["msg"].str() == "BYE" ? 1 : 0);
        err = "GeForce NOW signaling session ended";
        return false;
    }
    if ((*j)["peer_msg"].isObject()) {
        const auto& pm = (*j)["peer_msg"];
        if (pm["from"].isNumber()) remoteId_ = pm["from"].asInt(remoteId_);
        if (pm["to"].isNumber()) peerId_ = pm["to"].asInt(peerId_);
        if (pm["msg"].isString()) {
            j = json::parse(pm["msg"].asString());
            if (!j || !j->isObject()) return true;
        } else if (pm["msg"].isObject()) {
            json::Value inner = pm["msg"];
            j = std::move(inner);
        }
        XC_LOGI("GFN signaling peer_msg inner: keys=[%s] type=%s",
                summarizeJsonKeys(*j).c_str(),
                (*j)["type"].str((*j)["message"].str()).c_str());
        if ((*j)["type"].str() == "BYE") {
            err = "GeForce NOW signaling session ended";
            return false;
        }
    }
    const json::Value& root = *j;
    const std::string topType = root["type"].str();
    const std::string msgType = root["message"].str();

    // Extract remote SDP offer and companion nvstSdp if present
    std::string sdpText;
    std::string nvstSdpText = root["nvstSdp"].str();
    if (root["sdp"].isObject()) {
        const std::string sdpType = root["sdp"]["type"].str();
        if (sdpType.empty() || sdpType == "offer") {
            sdpText = root["sdp"]["sdp"].str();
        }
        if (nvstSdpText.empty()) nvstSdpText = root["sdp"]["nvstSdp"].str();
    } else if (root["sdp"].isString() && (topType == "offer" || msgType == "offer" || topType.empty())) {
        sdpText = root["sdp"].str();
    } else if (root["data"].isObject() && root["data"]["sdp"].isString()) {
        const std::string sdpType = root["data"]["type"].str();
        if (sdpType.empty() || sdpType == "offer") {
            sdpText = root["data"]["sdp"].str();
        }
        if (nvstSdpText.empty()) nvstSdpText = root["data"]["nvstSdp"].str();
    }
    if (!sdpText.empty() || !nvstSdpText.empty()) {
        remoteInput_.partialReliableMs = static_cast<int>(remoteInputValue(
            nvstSdpText, sdpText, "a=ri.partialReliableThresholdMs:", 300, 1, 65535));
        remoteInput_.hidDeviceMask = remoteInputValue(nvstSdpText, sdpText, "a=ri.hidDeviceMask:", 0);
        remoteInput_.gamepadMask = remoteInputValue(
            nvstSdpText, sdpText, "a=ri.enablePartiallyReliableTransferGamepad:", 1);
        remoteInput_.hidMask = remoteInputValue(
            nvstSdpText, sdpText, "a=ri.enablePartiallyReliableTransferHid:", remoteInput_.hidDeviceMask);
    }
    if (!sdpText.empty()) {
        const std::string vidSummary = summarizeVideoSdpForLog(sdpText);
        const std::string overridesText = root["nvstServerOverrides"].str();
        if (!nvstSdpText.empty() || !overridesText.empty()) {
            const std::string nvstSummary = summarizeNvstBitrateForLog(nvstSdpText, overridesText);
            XC_LOGI("GFN signaling received SDP offer (bytes=%zu hasNvstSdp=%d partialReliableMs=%d video[%s] nvst[%s])",
                    sdpText.size(), nvstSdpText.empty() ? 0 : 1, remoteInput_.partialReliableMs,
                    vidSummary.c_str(), nvstSummary.c_str());
        } else {
            XC_LOGI("GFN signaling received SDP offer (bytes=%zu hasNvstSdp=0 partialReliableMs=%d video[%s])",
                    sdpText.size(), remoteInput_.partialReliableMs, vidSummary.c_str());
        }
        pendingRemoteOffer_ = std::move(sdpText);
    }

    // Extract trickle ICE candidates if present
    if (root["candidate"].isString() || topType == "candidate" || topType == "ice_candidate" || topType == "iceCandidate") {
        if (root.has("candidate") && root["candidate"].isString()) {
            parseCandidateValue(root, pendingRemoteIce_);
        } else if (root.has("candidate")) {
            parseCandidateValue(root["candidate"], pendingRemoteIce_);
        } else if (root.has("ice_candidate")) {
            parseCandidateValue(root["ice_candidate"], pendingRemoteIce_);
        } else if (root.has("data")) {
            parseCandidateValue(root["data"], pendingRemoteIce_);
        }
    } else {
        if (root.has("candidate") && (root["candidate"].isObject() || root["candidate"].isArray())) {
            parseCandidateValue(root["candidate"], pendingRemoteIce_);
        }
        if (root.has("ice_candidate")) {
            parseCandidateValue(root["ice_candidate"], pendingRemoteIce_);
        }
    }
    return true;
}

bool GfnSessionClient::sendSdpOffer(const std::string&, std::string& err) {
    err = "GFN uses server-offer WebRTC signaling";
    return false;
}

bool GfnSessionClient::pollSdpAnswer(std::string& answer, std::string& err) {
    answer.clear();
    if (!ensureWsConnected(err)) return false;

    std::lock_guard<std::mutex> wsLock(wsMutex_);
    if (!pendingRemoteOffer_.empty()) {
        answer = std::move(pendingRemoteOffer_);
        pendingRemoteOffer_.clear();
        return true;
    }

    for (int i = 0; i < 8; ++i) {
        std::string perr;
        if (!pumpWsMessage(50, perr)) {
            if (!perr.empty()) {
                err = perr;
                if (ws_) {
                    ws_->close();
                    ws_.reset();
                }
                wsTerminated_ = true;
                return false;
            }
            break;
        }
        if (!pendingRemoteOffer_.empty()) {
            answer = std::move(pendingRemoteOffer_);
            pendingRemoteOffer_.clear();
            return true;
        }
    }
    return true;
}

bool GfnSessionClient::sendSdpAnswer(const std::string& answer, std::string& err) {
    if (!ensureWsConnected(err)) return false;

    json::Value msg = json::Value::object();
    msg.set("type", "answer");
    int width, height, fps;
    uint32_t maxBitrateKbps;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        width = cfg_.requestedWidth;
        height = cfg_.requestedHeight;
        fps = cfg_.requestedFps;
        maxBitrateKbps = std::max(4000u, cfg_.requestedMaxBitrate / 1000u);
    }
    const uint32_t minBitrateKbps = std::max(4000u, maxBitrateKbps / 4u);
    const uint32_t initialBitrateKbps = std::max(minBitrateKbps, (maxBitrateKbps * 3u) / 4u);
    const int minTargetFrameTimeUs = std::max(1000, 950000 / std::max(1, fps));
    const std::string patchedAnswer = patchGfnVideoAnswerSdp(answer, maxBitrateKbps);
    const std::string ansSummary = summarizeVideoSdpForLog(patchedAnswer);
    XC_LOGI("GFN signaling answer video[%s] nvstBitrate[min=%u init=%u max=%u]",
            ansSummary.c_str(), minBitrateKbps, initialBitrateKbps, maxBitrateKbps);
    msg.set("sdp", patchedAnswer);

    std::lock_guard<std::mutex> wsLock(wsMutex_);
    if (!ws_ || !ws_->isOpen()) {
        err = "GFN signaling WebSocket not connected";
        return false;
    }
    auto attribute = [&](const std::string& prefix) {
        auto pos = answer.find(prefix);
        if (pos == std::string::npos) return std::string();
        pos += prefix.size();
        return answer.substr(pos, answer.find_first_of("\r\n", pos) - pos);
    };
    // The NVST configuration accompanies the standard WebRTC SDP, with the
    // very same local ICE credentials and DTLS fingerprint.
    std::string nvst;
    nvst.reserve(3072);
    auto line = [&](const std::string& text) { nvst += text; nvst += "\r\n"; };
    line("v=0");
    line("o=SdpTest test_id_13 14 IN IPv4 127.0.0.1");
    line("s=-");
    line("t=0 0");
    line("a=general.icePassword:" + attribute("a=ice-pwd:"));
    line("a=general.iceUserNameFragment:" + attribute("a=ice-ufrag:"));
    line("a=general.dtlsFingerprint:" + attribute("a=fingerprint:sha-256 "));
    line("m=video 0 RTP/AVP");
    line("a=msid:fbc-video-0");
    line("a=vqos.fec.rateDropWindow:10");
    line("a=vqos.fec.minRequiredFecPackets:2");
    line("a=vqos.fec.repairMinPercent:5");
    line("a=vqos.fec.repairPercent:5");
    line("a=vqos.fec.repairMaxPercent:35");
    line("a=vqos.drc.minRequiredBitrateCheckEnabled:0");
    line("a=vqos.dynamicStreamingMode:0");
    line("a=vqos.bllFec.enable:0");
    line("a=vqos.drc.enable:0");
    line("a=vqos.dfc.enable:0");
    line("a=vqos.dfc.adjustResAndFps:0");
    line("a=vqos.grc.enable:0");
    line("a=vqos.qpg.enable:1");
    line("a=vqos.resControl.qp.qpg.featureSetting:7");
    line("a=vqos.resControl.cpmRtc.enable:0");
    line("a=vqos.resControl.cpmRtc.featureMask:0");
    line("a=vqos.resControl.cpmRtc.minResolutionPercent:100");
    line("a=vqos.resControl.cpmRtc.resolutionChangeHoldonMs:999999");
    line("a=vqos.resControl.cpmRtc.ignoreOutOfFocusWindowState:1");
    line("a=vqos.resControl.perfHistory.rtcIgnoreOutOfFocusWindowState:1");
    line("a=vqos.adjustStreamingFpsDuringOutOfFocus:1");
    line("a=bwe.useOwdCongestionControl:0");
    line("a=vqos.bw.enableBandwidthEstimation:1");
    line("a=vqos.bw.disableBitrateLimit:0");
    line("a=vqos.bw.txRxLag.minFeedbackTxDeltaMs:200");
    line("a=vqos.drc.bitrateIirFilterFactor:18");
    line("a=video.dx9EnableNv12:1");
    line("a=video.dx9EnableHdr:0");
    line("a=video.enableRtpNack:1");
    line("a=video.packetSize:1140");
    line("a=packetPacing.minNumPacketsPerGroup:15");
    line("a=packetPacing.numGroups:4");
    line("a=packetPacing.maxDelayUs:1000");
    line("a=packetPacing.minNumPacketsFrame:10");
    line("a=video.rtpNackQueueLength:1024");
    line("a=video.rtpNackQueueMaxPackets:512");
    line("a=video.rtpNackMaxPacketCount:25");
    line("a=video.clientViewportWd:" + std::to_string(width));
    line("a=video.clientViewportHt:" + std::to_string(height));
    line("a=video.maxFPS:" + std::to_string(fps));
    line("a=video.framePacing.pid.minTargetFrameTimeUs:" + std::to_string(minTargetFrameTimeUs));
    line("a=video.initialBitrateKbps:" + std::to_string(initialBitrateKbps));
    line("a=video.initialPeakBitrateKbps:" + std::to_string(maxBitrateKbps));
    line("a=vqos.bw.maximumBitrateKbps:" + std::to_string(maxBitrateKbps));
    line("a=vqos.bw.minimumBitrateKbps:" + std::to_string(minBitrateKbps));
    line("a=vqos.bw.peakBitrateKbps:" + std::to_string(maxBitrateKbps));
    line("a=vqos.bw.serverPeakBitrateKbps:" + std::to_string(maxBitrateKbps));
    line("a=vqos.grc.maximumBitrateKbps:" + std::to_string(maxBitrateKbps));
    line("a=video.maxNumReferenceFrames:4");
    line("a=video.mapRtpTimestampsToFrames:1");
    line("a=video.encoderCscMode:3");
    line("a=video.encoderHdrCscMode:4");
    line("a=video.dynamicRangeMode:0");
    line("a=video.bitDepth:8");
    line("a=video.chromaFormat:1");
    const int bitStreamFormat = gfnBitstreamFormatForSdp(answer);
    line("a=video.bitStreamFormat:" + std::to_string(bitStreamFormat));
    XC_LOGI("GFN signaling answer: bitStreamFormat=%d (%s)", bitStreamFormat,
            bitStreamFormat == 1 ? "H.265/HEVC" : "H.264");
    line("a=video.scalingFeature1:0");
    line("a=video.prefilterParams.prefilterMode:0");
    line("a=video.prefilterParams.prefilterModel:0");
    line("a=video.prefilterParams.denoiseLevel:0");
    line("a=video.prefilterParams.sharpnessLevel:0");
    if (fps > 60 && fps <= 120) {
        line("a=vqos.resControl.dfc.useClientFpsPerf:0");
        line("a=bwe.iirFilterFactor:8");
        line("a=video.encoderFeatureSetting:47");
        line("a=video.encoderPreset:6");
        line("a=vqos.maxStreamFpsEstimate:" + std::to_string(fps));
        if (fps == 90 || fps == 120) {
            line(fps == 90 ? "a=video.fbcDynamicFpsGrabTimeoutMs:9" : "a=video.fbcDynamicFpsGrabTimeoutMs:6");
            line(fps == 90 ? "a=vqos.resControl.cpmRtc.decodeTimeThresholdMs:11"
                           : "a=vqos.resControl.cpmRtc.decodeTimeThresholdMs:9");
        }
    }
    line("m=audio 0 RTP/AVP");
    line("a=msid:audio");
    line("m=application 0 RTP/AVP");
    line("a=msid:input_1");
    line("a=ri.partialReliableThresholdMs:" + std::to_string(remoteInput_.partialReliableMs));
    line("a=ri.hidDeviceMask:" + std::to_string(remoteInput_.hidDeviceMask));
    line("a=ri.enablePartiallyReliableTransferGamepad:" + std::to_string(remoteInput_.gamepadMask));
    line("a=ri.enablePartiallyReliableTransferHid:" + std::to_string(remoteInput_.hidMask));
    msg.set("nvstSdp", nvst);
    return sendPeerMessage(msg.dump(), err);
}

bool GfnSessionClient::sendIceCandidates(const std::vector<xcloud::IceCandidate>& cands, std::string& err) {
    if (cands.empty()) return true;
    if (!ensureWsConnected(err)) return false;

    std::lock_guard<std::mutex> wsLock(wsMutex_);
    if (!ws_ || !ws_->isOpen()) {
        err = "GFN signaling WebSocket not connected";
        return false;
    }
    for (const auto& c : cands) {
        if (c.candidate.empty()) continue;
        json::Value msg = json::Value::object();
        msg.set("candidate", c.candidate.rfind("a=", 0) == 0 ? c.candidate.substr(2) : c.candidate);
        msg.set("sdpMid", c.sdpMid);
        msg.set("sdpMLineIndex", c.sdpMLineIndex);
        if (!sendPeerMessage(msg.dump(), err)) return false;
    }
    return true;
}

bool GfnSessionClient::pollIceCandidates(std::vector<xcloud::IceCandidate>& out, std::string& err) {
    out.clear();
    if (!ensureWsConnected(err)) return false;

    std::lock_guard<std::mutex> wsLock(wsMutex_);
    if (!pendingRemoteIce_.empty()) {
        // Also drain any immediately-buffered trickle frames before returning.
        for (int i = 0; i < 4; ++i) {
            std::string perr;
            if (!pumpWsMessage(5, perr)) {
                if (!perr.empty()) {
                    err = perr;
                    ws_->close();
                    ws_.reset();
                    wsTerminated_ = true;
                    return false;
                }
                break;
            }
        }
        out.swap(pendingRemoteIce_);
        return true;
    }

    for (int i = 0; i < 6; ++i) {
        std::string perr;
        const int waitMs = pendingRemoteIce_.empty() ? 50 : 5;
        if (!pumpWsMessage(waitMs, perr)) {
            if (!perr.empty()) {
                err = perr;
                ws_->close();
                ws_.reset();
                wsTerminated_ = true;
                return false;
            }
            break;
        }
    }
    if (!pendingRemoteIce_.empty()) {
        out.swap(pendingRemoteIce_);
    }
    return true;
}

int GfnSessionClient::partialReliableThresholdMs() const {
    std::lock_guard<std::mutex> wsLock(wsMutex_);
    return remoteInput_.partialReliableMs;
}

bool GfnSessionClient::pollSessionAlive(bool& shouldWait, std::string& err) {
    shouldWait = false;
    if (!pollSessionStatus(err)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (failed_) {
        if (err.empty()) err = errorMessage_.empty() ? "GFN session failed" : errorMessage_;
        return false;
    }
    shouldWait = !ready_;
    return true;
}

namespace {
bool isBareTransportCloseError(const std::string& err) {
    return err == "peer closed TLS connection" ||
           err == "WebSocket closed" ||
           err == "WebSocket read failed" ||
           err == "peer closed connection" ||
           err == "WebSocket transport closed" ||
           err == "WebSocket is not open" ||
           err == "GFN signaling WebSocket closed" ||
           err == "GFN signaling WebSocket disconnected" ||
           err == "disconnected" ||
           err == "socket send returned 0" ||
           err.rfind("TLS read failed", 0) == 0 ||
           err.rfind("TLS write failed", 0) == 0 ||
           err.rfind("socket send failed", 0) == 0 ||
           err.rfind("socket poll failed", 0) == 0;
}
}  // namespace

bool GfnSessionClient::keepalive(std::string& err) {
    bool verifyViaStatus = false;
    bool firstFallbackNotice = false;
    std::string transportCloseErr;
    {
        std::lock_guard<std::mutex> wsLock(wsMutex_);
        if (ws_) {
            lastHbSentMs_ = platform::nowMs();
            bool wsClosed = false;
            std::string wsErr;
            if (!ws_->sendText(R"({"hb":1})", wsErr)) {
                if (wsErr.empty()) wsErr = "GFN signaling WebSocket disconnected";
                wsClosed = true;
            } else {
                for (int i = 0; i < 8; ++i) {
                    std::string perr;
                    if (!pumpWsMessage(5, perr)) {
                        if (!perr.empty()) {
                            wsErr = std::move(perr);
                            wsClosed = true;
                        }
                        break;
                    }
                }
            }
            if (!wsClosed) {
                return true;
            }
            ws_->close();
            ws_.reset();
            const bool bareTransportClose =
                (wsErr != "GeForce NOW signaling session ended") && isBareTransportCloseError(wsErr);
            bool sessionReady = false;
            bool sessionFailed = false;
            bool hasSessionId = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                sessionReady = ready_;
                sessionFailed = failed_;
                hasSessionId = !sessionId_.empty();
            }
            if (bareTransportClose && sessionReady && !sessionFailed && hasSessionId && ackId_ > 0) {
                wsTerminated_ = false;
                verifyViaStatus = true;
                firstFallbackNotice = true;
                transportCloseErr = std::move(wsErr);
            } else {
                wsTerminated_ = true;
                err = std::move(wsErr);
                return false;
            }
        } else if (wsTerminated_) {
            err = "GeForce NOW signaling session ended";
            return false;
        } else if (ackId_ > 0) {
            verifyViaStatus = true;
        }
    }

    if (verifyViaStatus) {
        std::string statusErr;
        const bool polled = pollSessionStatus(statusErr);
        bool stillReady = false;
        bool isFailedNow = false;
        bool hasSid = false;
        int httpStatus = 0;
        std::string errMsg;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stillReady = ready_;
            isFailedNow = failed_;
            hasSid = !sessionId_.empty();
            httpStatus = lastStatus_;
            errMsg = errorMessage_;
        }
        if (!hasSid || (polled && (!stillReady || isFailedNow)) ||
            (!polled && httpStatus >= 400 && httpStatus < 500)) {
            {
                std::lock_guard<std::mutex> wsLock(wsMutex_);
                wsTerminated_ = true;
            }
            if (!statusErr.empty()) err = statusErr;
            else if (!errMsg.empty()) err = errMsg;
            else err = "GeForce NOW signaling session ended";
            return false;
        }
        if (firstFallbackNotice) {
            XC_LOGW("GFN signaling WS transport closed (%s); session still active via GET /v2/session",
                    transportCloseErr.c_str());
        }
        return true;
    }
    std::string url = sessionUrl();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (sessionId_.empty()) {
            err = "GFN session is not active";
            return false;
        }
    }
    net::Request req;
    req.method = "PUT";
    req.url = std::move(url);
    req.headers = buildHeaders(true);
    req.body = "{}";
    req.timeoutMs = 5000;

    net::Response r = net::perform(req);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        lastStatus_ = r.status;
    }
    if (!r.ok()) {
        err = "GFN keepalive failed: " + describeError(r);
        return false;
    }
    return true;
}

bool GfnSessionClient::sendKeyframeRequest() {
    std::lock_guard<std::mutex> wsLock(wsMutex_);
    if (!ws_ || !ws_->isOpen()) return false;
    json::Value msg = json::Value::object();
    msg.set("type", "request_keyframe");
    msg.set("reason", "packet_loss");
    std::string err;
    return sendPeerMessage(msg.dump(), err);
}

void GfnSessionClient::stopSession() {
    {
        std::lock_guard<std::mutex> wsLock(wsMutex_);
        if (ws_) {
            ws_->close();
            ws_.reset();
        }
        wsTerminated_ = false;
        lastHbSentMs_ = 0;
        ackId_ = 0;
        remoteInput_ = {};
        pendingRemoteOffer_.clear();
        pendingRemoteIce_.clear();
    }

    std::string primaryBase;
    std::string regionalBase;
    std::string sid;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (sessionId_.empty()) return;
        sid = sessionId_;
        regionalBase = trimTrailingSlash(!regionalBase_.empty() ? regionalBase_ : cfg_.streamingBaseUrl);
        primaryBase = trimTrailingSlash(controlBase_.empty() ? regionalBase : controlBase_);
        sessionId_.clear();
        ready_ = false;
        remoteDeviceId_.clear();
    }

    const std::string encodedSid = net::urlEncode(sid);
    net::Request req;
    req.method = "DELETE";
    req.url = primaryBase + "/v2/session/" + encodedSid;
    req.headers = buildHeaders(false);
    req.timeoutMs = 3000;

    net::Response r = net::perform(req);
    if (!r.ok() && r.status != 404 && !regionalBase.empty() && regionalBase != primaryBase) {
        net::Request fallbackReq;
        fallbackReq.method = "DELETE";
        fallbackReq.url = regionalBase + "/v2/session/" + encodedSid;
        fallbackReq.headers = buildHeaders(false);
        fallbackReq.timeoutMs = 3000;
        net::Response r2 = net::perform(fallbackReq);
        XC_LOGI("GFN session stopped via fallback (%s)", r2.ok() ? "ok" : describeError(r2).c_str());
        return;
    }
    XC_LOGI("GFN session stopped (%s)", r.ok() ? "ok" : describeError(r).c_str());
}

void GfnSessionClient::attachSession(const std::string& sessionId, const std::string& controlBase,
                                     const std::string& regionalBase) {
    {
        std::lock_guard<std::mutex> wsLock(wsMutex_);
        if (ws_) {
            ws_->close();
            ws_.reset();
        }
        wsTerminated_ = false;
        lastHbSentMs_ = 0;
        ackId_ = 0;
        remoteInput_ = {};
        pendingRemoteOffer_.clear();
        pendingRemoteIce_.clear();
    }

    std::lock_guard<std::mutex> lock(mutex_);
    sessionId_ = sessionId;
    const std::string fallbackBase = trimTrailingSlash(cfg_.streamingBaseUrl);
    const std::string safeRegional = sanitizeTrustedSessionBase(regionalBase, fallbackBase);
    regionalBase_ = safeRegional.empty() ? fallbackBase : safeRegional;
    controlBase_ = sanitizeTrustedSessionBase(controlBase, fallbackBase);
    lastStatus_ = 0;
    sessionStatus_ = -1;
    queuePosition_ = -1;
    initialQueuePosition_ = -1;
    lowestQueuePosition_ = -1;
    pendingSpikePosition_ = -1;
    pendingSpikeCount_ = 0;
    queueEtaSeconds_ = -1;
    lastLoggedQueuePos_ = -1;
    lastLoggedControlHost_.clear();
    lastLoggedStateKey_.clear();
    ready_ = false;
    failed_ = false;
    errorMessage_.clear();
    wsHost_.clear();
    wsUrl_.clear();
    iceServers_.clear();
    mediaIp_.clear();
    mediaPort_ = 0;
    remoteDeviceId_.clear();
}

bool GfnSessionClient::claimResumeSession(const std::string& appId, std::string& err, const std::string& title) {
    err.clear();
    std::string sid;
    std::string activeControl;
    std::string regionalBase;
    GfnSessionConfig cfgCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sid = sessionId_;
        activeControl = controlBase_;
        regionalBase = !regionalBase_.empty() ? regionalBase_ : cfg_.streamingBaseUrl;
        cfgCopy = cfg_;
    }
    if (sid.empty()) {
        err = "GFN session is not active";
        return false;
    }

    json::Value ctrls = json::Value::array();
    ctrls.push(2);

    json::Value srd = json::Value::object();
    int64_t numericAppId = 0;
    const bool startsWithDigit = !appId.empty() && appId.front() >= '0' && appId.front() <= '9';
    if (startsWithDigit) {
        const char* begin = appId.data();
        const char* end = begin + appId.size();
        const auto [ptr, ec] = std::from_chars(begin, end, numericAppId);
        if (ec == std::errc{} && ptr == end) {
            srd.set("appId", numericAppId);
        } else {
            srd.set("appId", appId);
        }
    } else {
        srd.set("appId", appId);
    }

    json::Value metadata = json::Value::array();
    auto addMeta = [&](const char* key, const std::string& value) {
        auto field = json::Value::object();
        field.set("key", key);
        field.set("value", value);
        metadata.push(std::move(field));
    };
    addMeta("SubSessionId", generateDeviceId());
    addMeta("wssignaling", "1");
    addMeta("GSStreamerType", "WebRTC");
    addMeta("surroundAudioInfo", "2");
    srd.set("metaData", std::move(metadata));
    srd.set("audioMode", 2);
    srd.set("remoteControllersBitmap", 1);
    srd.set("sdrHdrMode", 0);
    srd.set("networkTestSessionId", nullptr);
    srd.set("availableSupportedControllers", std::move(ctrls));
    srd.set("preferredController", 2);
    srd.set("clientVersion", "30.0");
    srd.set("deviceHashId", cfgCopy.deviceId);
    srd.set("internalTitle", title.empty() ? json::Value{} : json::Value(title));
    srd.set("clientPlatformName", cfgCopy.clientType == "BROWSER" ? "browser" : cfgCopy.deviceOs == "LINUX" ? "Linux" : cfgCopy.deviceOs);
    srd.set("surroundAudioInfo", 0);
    srd.set("clientTimezoneOffset", 0);
    srd.set("clientIdentification", "GFN-PC");
    srd.set("parentSessionId", nullptr);
    srd.set("streamerVersion", 1);
    srd.set("secureRTSPSupported", false);
    srd.set("sdkVersion", "1.0");
    srd.set("enhancedStreamMode", 1);
    srd.set("appLaunchMode", 1);
    srd.set("enablePersistingInGameSettings", true);

    json::Value root = json::Value::object();
    root.set("action", 2);
    root.set("data", "RESUME");
    root.set("sessionRequestData", std::move(srd));
    root.set("metaData", nullptr);
    root.set("adUpdates", nullptr);

    const std::string encodedSid = net::urlEncode(sid);
    const std::string langCode = cfgCopy.languageCode.empty() ? std::string("en_US") : cfgCopy.languageCode;
    const std::string kbdLayout = cfgCopy.keyboardLayout.empty() ? std::string("en-US") : cfgCopy.keyboardLayout;
    const std::string query = "?keyboardLayout=" + kbdLayout + "&languageCode=" + langCode;
    const std::string primaryBase = trimTrailingSlash(activeControl.empty() ? regionalBase : activeControl);
    const std::string safeRegional = trimTrailingSlash(regionalBase);
    std::string fallbackUrl;
    if (!activeControl.empty() && !safeRegional.empty() && primaryBase != safeRegional) {
        fallbackUrl = safeRegional + "/v2/session/" + encodedSid + query;
    }

    const std::string body = root.dump();
    net::Request req;
    req.method = "PUT";
    req.url = primaryBase + "/v2/session/" + encodedSid + query;
    req.headers = buildHeaders(true);
    req.body = body;
    req.timeoutMs = 15000;

    std::string usedBase = primaryBase;
    net::Response resp = net::perform(req);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        lastStatus_ = resp.status;
    }
    if (!resp.ok() && (resp.status == 503 || resp.status == 502 || resp.status == 504 || resp.status == 0) &&
        !fallbackUrl.empty()) {
        XC_LOGW("GFN resume claim %d on %s; retrying via regional host %s",
                resp.status, hostFromBaseUrl(primaryBase).c_str(), hostFromBaseUrl(safeRegional).c_str());
        net::Request fallbackReq;
        fallbackReq.method = "PUT";
        fallbackReq.url = std::move(fallbackUrl);
        fallbackReq.headers = buildHeaders(true);
        fallbackReq.body = body;
        fallbackReq.timeoutMs = 15000;
        net::Response r2 = net::perform(fallbackReq);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lastStatus_ = r2.status;
            if (r2.ok()) controlBase_ = safeRegional;
        }
        resp = std::move(r2);
        usedBase = safeRegional;
    }

    auto parsed = json::parse(resp.body);
    const bool isNotPaused = parsed && parsed->isObject() &&
                             resp.status != 401 && resp.status != 403 &&
                             ((*parsed)["requestStatus"]["statusCode"].asInt(0) == 34 ||
                              (*parsed)["requestStatus"]["statusDescription"].str().find("SESSION_NOT_PAUSED") !=
                                  std::string::npos);
    if (isNotPaused) {
        XC_LOGI("GFN resume claim: seat already live (SESSION_NOT_PAUSED); polling fresh state");
        std::lock_guard<std::mutex> lock(mutex_);
        ready_ = false;
        return true;
    }
    if (!resp.ok()) {
        err = "GFN session resume failed: " + describeError(resp);
        return false;
    }
    if (parsed && parsed->isObject() &&
        (*parsed)["requestStatus"].isObject() &&
        (*parsed)["requestStatus"]["statusCode"].isNumber()) {
        const int64_t code = (*parsed)["requestStatus"]["statusCode"].asInt(1);
        if (code != 1 && code != 34) {
            err = "GFN session resume failed: " + describeError(resp);
            return false;
        }
    }

    applySessionJson(resp.body, hostFromBaseUrl(usedBase));
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ready_ = false;  // Require a fresh GET /v2/session/{sid} before connecting WebSocket.
    }
    XC_LOGI("GFN resume claim accepted (PUT action=2 RESUME); polling for fresh ready status");
    return true;
}

void GfnSessionClient::detachSession() {
    {
        std::lock_guard<std::mutex> wsLock(wsMutex_);
        if (ws_) {
            ws_->close();
            ws_.reset();
        }
        wsTerminated_ = false;
        lastHbSentMs_ = 0;
        ackId_ = 0;
        remoteInput_ = {};
        pendingRemoteOffer_.clear();
        pendingRemoteIce_.clear();
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (sessionId_.empty()) return;
    sessionId_.clear();
    ready_ = false;
    remoteDeviceId_.clear();
    XC_LOGI("GFN session detached (kept active on server for resume)");
}

bool GfnSessionClient::terminateRemoteSession(const std::string& sessionId, const std::string& controlBase,
                                              const std::string& regionalBase, std::string& err) {
    err.clear();
    if (sessionId.empty()) return true;

    std::string cfgBase;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfgBase = trimTrailingSlash(cfg_.streamingBaseUrl);
    }
    const std::string safeControl = sanitizeTrustedSessionBase(controlBase, cfgBase);
    std::string safeRegional = sanitizeTrustedSessionBase(regionalBase, cfgBase);
    if (safeRegional.empty()) safeRegional = cfgBase;
    const std::string primaryBase = safeControl.empty() ? safeRegional : safeControl;
    const std::string encodedSid = net::urlEncode(sessionId);

    net::Request req;
    req.method = "DELETE";
    req.url = primaryBase + "/v2/session/" + encodedSid;
    req.headers = buildHeaders(false);
    req.timeoutMs = 5000;

    net::Response r = net::perform(req);
    if (r.ok() || r.status == 404) return true;

    if (!safeControl.empty() && !safeRegional.empty() && safeControl != safeRegional) {
        net::Request fallbackReq;
        fallbackReq.method = "DELETE";
        fallbackReq.url = safeRegional + "/v2/session/" + encodedSid;
        fallbackReq.headers = buildHeaders(false);
        fallbackReq.timeoutMs = 5000;
        net::Response r2 = net::perform(fallbackReq);
        if (r2.ok() || r2.status == 404) return true;
        err = describeError(r2);
        return false;
    }
    err = describeError(r);
    return false;
}

std::string GfnSessionClient::activeControlBase() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return controlBase_;
}

std::string GfnSessionClient::activeRegionalBase() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return !regionalBase_.empty() ? regionalBase_ : cfg_.streamingBaseUrl;
}

int GfnSessionClient::mediaPort() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mediaPort_;
}

std::string GfnSessionClient::remoteDeviceId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return remoteDeviceId_;
}

bool GfnSessionClient::isTakenOverByOtherDevice(int prevMediaPort) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (failed_) return false;
    const bool activeOrResuming = ready_ || sessionStatus_ == 2 || sessionStatus_ == 3 || sessionStatus_ == 6;
    if (!activeOrResuming) return false;
    const bool deviceChanged =
        !remoteDeviceId_.empty() && !cfg_.deviceId.empty() && remoteDeviceId_ != cfg_.deviceId;
    const bool mediaPortChanged =
        prevMediaPort > 0 && mediaPort_ > 0 && mediaPort_ != prevMediaPort;
    return deviceChanged || mediaPortChanged;
}

uint64_t gfnCurrentEpochMs() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

bool isPersistedGfnSessionExpired(const PersistedGfnSession& s, uint64_t nowEpochMs, uint64_t maxAgeMs) {
    return s.savedAtEpochMs > 0 && nowEpochMs > s.savedAtEpochMs &&
           (nowEpochMs - s.savedAtEpochMs) > maxAgeMs;
}

bool savePersistedGfnSession(const std::string& path, const PersistedGfnSession& s) {
    if (path.empty() || s.sessionId.empty() || s.appId.empty()) return false;
    json::Value root = json::Value::object();
    root.set("version", 1);
    root.set("sessionId", s.sessionId);
    root.set("appId", s.appId);
    root.set("productId", s.productId);
    root.set("gameName", s.gameName);
    root.set("tileUrl", s.tileUrl);
    root.set("userId", s.userId);
    root.set("providerName", s.providerName);
    root.set("controlBase", s.controlBase);
    root.set("regionalBase", s.regionalBase);
    root.set("savedAtEpochMs", static_cast<double>(s.savedAtEpochMs));
    return fs::writeFileAtomicPrivate(path, root.dump());
}

bool loadPersistedGfnSession(const std::string& path, PersistedGfnSession& out) {
    out = {};
    if (path.empty()) return false;
    std::string raw;
    if (!fs::readFile(path, raw) || raw.empty()) return false;
    auto parsed = json::parse(raw);
    if (!parsed || !parsed->isObject()) return false;
    const json::Value& root = *parsed;
    out.sessionId = root["sessionId"].str();
    out.appId = root["appId"].str();
    out.productId = root["productId"].str();
    out.gameName = root["gameName"].str();
    out.tileUrl = root["tileUrl"].str();
    out.userId = root["userId"].str();
    out.providerName = root["providerName"].str();
    out.controlBase = root["controlBase"].str();
    out.regionalBase = root["regionalBase"].str();
    const double saved = root["savedAtEpochMs"].asNumber(0.0);
    out.savedAtEpochMs = saved > 0.0 ? static_cast<uint64_t>(saved) : 0ULL;
    if (out.sessionId.empty() || out.appId.empty()) {
        out = {};
        return false;
    }
    return true;
}

void clearPersistedGfnSession(const std::string& path) {
    if (!path.empty()) fs::removeFile(path);
}

bool isGfnSessionLimitExceededError(const std::string& rawError) {
    return rawError.find("SESSION_LIMIT_EXCEEDED_STATUS") != std::string::npos ||
           rawError.find("4AF1201A") != std::string::npos ||
           rawError.find("4AF1201B") != std::string::npos;
}

}  // namespace xc::gfn
