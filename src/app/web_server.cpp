// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "app/web_server.h"
#include "qrcodegen.h"
#include "app/web_server_gamepad.h"
#include "app/report.h"
#include "app/settings.h"
#include "input/key_map.h"
#include "input/pad_map.h"
#include "platform/platform.h"
#include "ui/app_ui.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"
#include "xcloud/achievements.h"

#include "net/http.h"
#include "net/socket.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mbedtls/base64.h>
#include <mbedtls/sha1.h>
#include <mbedtls/sha256.h>
#include <mutex>
#include <thread>

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace xc::app {

static WebServerHooks s_hooks;

namespace {

std::string extractJsonField(const std::string& body, const std::string& field) {
    auto j = json::parse(body);
    if (j && j->isObject()) {
        auto val = (*j)[field];
        if (val.isString()) return val.str();
    }
    // Fallback: simple urlencoded or key=value
    std::string needle = field + "=";
    auto pos = body.find(needle);
    if (pos != std::string::npos) {
        auto end = body.find('&', pos);
        if (end == std::string::npos) end = body.size();
        return body.substr(pos + needle.size(), end - (pos + needle.size()));
    }
    return "";
}

std::string urlDecode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out.push_back(' ');
        } else if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hex(s[i + 1]), lo = hex(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                out.push_back(s[i]);
            }
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string queryParam(const std::string& path, std::string_view key) {
    size_t qpos = path.find('?');
    if (qpos == std::string::npos) return "";
    std::string_view qs(path.data() + qpos + 1, path.size() - qpos - 1);
    while (!qs.empty()) {
        size_t amp = qs.find('&');
        std::string_view part = (amp == std::string_view::npos) ? qs : qs.substr(0, amp);
        size_t eq = part.find('=');
        std::string_view k = (eq == std::string_view::npos) ? part : part.substr(0, eq);
        if (k == key) {
            return eq == std::string_view::npos ? std::string() : urlDecode(part.substr(eq + 1));
        }
        if (amp == std::string_view::npos) break;
        qs.remove_prefix(amp + 1);
    }
    return "";
}

std::string stripHtmlTags(std::string_view html) {
    std::string out;
    out.reserve(html.size());
    bool inTag = false;
    bool lastSpace = true;
    for (char c : html) {
        if (c == '<') { inTag = true; continue; }
        if (c == '>') { inTag = false; continue; }
        if (inTag) continue;
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc <= ' ') {
            if (!lastSpace) { out.push_back(' '); lastSpace = true; }
        } else {
            out.push_back(c);
            lastSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

json::Value parseTaSearchHtml(const std::string& html) {
    json::Value results = json::Value::array();
    size_t pos = 0;
    while (results.size() < 10) {
        size_t hrefPos = html.find("href=\"/a", pos);
        if (hrefPos == std::string::npos) break;
        size_t urlStart = hrefPos + 6;
        size_t urlEnd = html.find('"', urlStart);
        if (urlEnd == std::string::npos) break;
        std::string rel = html.substr(urlStart, urlEnd - urlStart);
        pos = urlEnd + 1;
        if (rel.size() < 4 || rel.find("/a") != 0 || rel.find('/') == std::string::npos) continue;
        // Verify /a<digits>/ pattern (TrueAchievements achievement pages)
        if (rel.size() < 3 || rel[2] < '0' || rel[2] > '9') continue;
        size_t tagEnd = html.find('>', urlEnd);
        if (tagEnd == std::string::npos) break;
        size_t closeA = html.find("</a>", tagEnd);
        if (closeA == std::string::npos) break;
        std::string title = stripHtmlTags(std::string_view(html.data() + tagEnd + 1, closeA - (tagEnd + 1)));
        pos = closeA + 4;
        if (title.empty()) continue;
        std::string fullUrl = "https://www.trueachievements.com" + rel;
        bool dup = false;
        for (size_t i = 0; i < results.size(); ++i) {
            if (results[i]["url"].asString() == fullUrl) { dup = true; break; }
        }
        if (dup) continue;
        json::Value item = json::Value::object();
        item.set("title", title);
        item.set("snippet", "");
        item.set("url", fullUrl);
        results.push(std::move(item));
    }
    return results;
}

constexpr char kTokenAlphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ"; // 32 unambiguous chars (5 bits each)

std::string generateSessionToken() {
    uint8_t raw[10] = {};
    if (!platform::randomBytes(raw, sizeof(raw))) {
        XC_LOGE("web server: CSPRNG unavailable (platform::randomBytes failed); refusing weak token fallback");
        return {};
    }
    // 10 bytes = 80 bits -> 16 Base32 characters
    std::string token;
    token.reserve(16);
    uint32_t acc = 0;
    int bits = 0;
    for (uint8_t byte : raw) {
        acc = (acc << 8) | byte;
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            token.push_back(kTokenAlphabet[(acc >> bits) & 0x1F]);
        }
    }
    return token;
}

constexpr const char* kHtmlCspHeader =
    "Content-Security-Policy: default-src 'self'; script-src 'self' 'unsafe-inline'; "
    "style-src 'self' 'unsafe-inline'; img-src 'self' data: blob: https:; "
    "connect-src 'self' ws: wss:; object-src 'none'; base-uri 'self'; "
    "frame-ancestors 'none'; form-action 'self'\r\n";

std::string gzipCompress(std::string_view input) {
    if (input.empty()) return {};
    int zlen = 0;
    unsigned char* zbuf = stbi_zlib_compress(
        reinterpret_cast<unsigned char*>(const_cast<char*>(input.data())),
        static_cast<int>(input.size()), &zlen, 8);
    if (!zbuf || zlen < 6) {
        if (zbuf) std::free(zbuf);
        return {};
    }
    const size_t rawDeflateLen = static_cast<size_t>(zlen - 6);
    std::string gz;
    gz.reserve(10 + rawDeflateLen + 8);
    static const unsigned char kGzHeader[10] = {0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff};
    gz.append(reinterpret_cast<const char*>(kGzHeader), sizeof(kGzHeader));
    gz.append(reinterpret_cast<const char*>(zbuf + 2), rawDeflateLen);
    std::free(zbuf);
    const uint32_t crc = stbiw__crc32(
        reinterpret_cast<unsigned char*>(const_cast<char*>(input.data())),
        static_cast<int>(input.size()));
    const uint32_t isize = static_cast<uint32_t>(input.size());
    for (int i = 0; i < 4; ++i) gz.push_back(static_cast<char>((crc >> (i * 8)) & 0xFFu));
    for (int i = 0; i < 4; ++i) gz.push_back(static_cast<char>((isize >> (i * 8)) & 0xFFu));
    return gz;
}

std::string computeWeakEtag(std::string_view data) {
    unsigned char hash[32] = {};
    mbedtls_sha256(reinterpret_cast<const unsigned char*>(data.data()), data.size(), hash, 0);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string etag;
    etag.reserve(22);
    etag += "W/\"";
    for (int i = 0; i < 8; ++i) {
        etag.push_back(kHex[(hash[i] >> 4) & 0xF]);
        etag.push_back(kHex[hash[i] & 0xF]);
    }
    etag.push_back('"');
    return etag;
}

struct CachedHtmlAsset {
    std::string_view raw;
    std::string etag;
    std::string gzipBody;
};

const CachedHtmlAsset& cachedIndexHtml() {
    static CachedHtmlAsset asset;
    static std::once_flag once;
    std::call_once(once, [] {
        const char* p = webServerIndexHtml();
        asset.raw = p ? std::string_view(p) : std::string_view{};
        asset.etag = computeWeakEtag(asset.raw);
        std::string gz = gzipCompress(asset.raw);
        if (!gz.empty() && gz.size() < asset.raw.size()) asset.gzipBody = std::move(gz);
    });
    return asset;
}

const CachedHtmlAsset& cachedGenerativeUiHtml() {
    static CachedHtmlAsset asset;
    static std::once_flag once;
    std::call_once(once, [] {
        const char* p = webServerGenerativeUiHtml();
        asset.raw = p ? std::string_view(p) : std::string_view{};
        asset.etag = computeWeakEtag(asset.raw);
        std::string gz = gzipCompress(asset.raw);
        if (!gz.empty() && gz.size() < asset.raw.size()) asset.gzipBody = std::move(gz);
    });
    return asset;
}

bool acceptsGzipEncoding(std::string_view acceptEnc) {
    size_t pos = 0;
    while (pos < acceptEnc.size()) {
        size_t comma = acceptEnc.find(',', pos);
        std::string_view part = (comma == std::string_view::npos) ? acceptEnc.substr(pos)
                                                                  : acceptEnc.substr(pos, comma - pos);
        size_t semi = part.find(';');
        std::string_view coding = part.substr(0, semi);
        while (!coding.empty() && std::isspace(static_cast<unsigned char>(coding.front()))) coding.remove_prefix(1);
        while (!coding.empty() && std::isspace(static_cast<unsigned char>(coding.back()))) coding.remove_suffix(1);
        std::string low;
        low.reserve(coding.size());
        for (char c : coding) low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        if (low == "gzip" || low == "x-gzip") {
            if (semi != std::string_view::npos) {
                std::string_view params = part.substr(semi + 1);
                size_t p = 0;
                while (p < params.size()) {
                    size_t next = params.find(';', p);
                    std::string_view kv = (next == std::string_view::npos) ? params.substr(p)
                                                                           : params.substr(p, next - p);
                    size_t eq = kv.find('=');
                    if (eq != std::string_view::npos) {
                        std::string_view k = kv.substr(0, eq);
                        std::string_view v = kv.substr(eq + 1);
                        while (!k.empty() && std::isspace(static_cast<unsigned char>(k.front()))) k.remove_prefix(1);
                        while (!k.empty() && std::isspace(static_cast<unsigned char>(k.back()))) k.remove_suffix(1);
                        while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front()))) v.remove_prefix(1);
                        while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.remove_suffix(1);
                        if (k.size() == 1 && (k[0] == 'q' || k[0] == 'Q')) {
                            std::string vs(v);
                            char* endp = nullptr;
                            const double qv = std::strtod(vs.c_str(), &endp);
                            if (endp != vs.c_str() && qv <= 0.0) return false;
                        }
                    }
                    if (next == std::string_view::npos) break;
                    p = next + 1;
                }
            }
            return true;
        }
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return false;
}

bool ifNoneMatchMatches(std::string_view hdr, std::string_view etag) {
    if (hdr.empty() || etag.empty()) return false;
    auto stripWeak = [](std::string_view s) {
        if (s.size() >= 2 && s[0] == 'W' && s[1] == '/') s.remove_prefix(2);
        return s;
    };
    const std::string_view normEtag = stripWeak(etag);
    size_t pos = 0;
    while (pos < hdr.size()) {
        size_t comma = hdr.find(',', pos);
        std::string_view tok = (comma == std::string_view::npos) ? hdr.substr(pos)
                                                                 : hdr.substr(pos, comma - pos);
        while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.front()))) tok.remove_prefix(1);
        while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.back()))) tok.remove_suffix(1);
        if (tok == "*") return true;
        if (stripWeak(tok) == normEtag) return true;
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return false;
}

std::string normalizeToken(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '-' || c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        if (c >= 'a' && c <= 'z') out.push_back(static_cast<char>(c - 'a' + 'A'));
        else out.push_back(c);
    }
    return out;
}

std::string formatPairingCode(const std::string& token) {
    if (token.size() != 16) return token;
    return token.substr(0, 4) + "-" + token.substr(4, 4) + "-" + token.substr(8, 4) + "-" + token.substr(12, 4);
}

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string trimAscii(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) ++start;
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) --end;
    return std::string(s.substr(start, end - start));
}

std::string headerValue(const std::vector<std::pair<std::string, std::string>>& headers, std::string_view lowerName) {
    for (const auto& kv : headers) {
        if (kv.first.size() == lowerName.size()) {
            bool eq = true;
            for (size_t i = 0; i < lowerName.size(); ++i) {
                if (static_cast<char>(std::tolower(static_cast<unsigned char>(kv.first[i]))) != lowerName[i]) {
                    eq = false;
                    break;
                }
            }
            if (eq) return kv.second;
        }
    }
    return {};
}

int countHeader(const std::vector<std::pair<std::string, std::string>>& headers, std::string_view lowerName) {
    int count = 0;
    for (const auto& kv : headers) {
        if (kv.first.size() == lowerName.size()) {
            bool eq = true;
            for (size_t i = 0; i < lowerName.size(); ++i) {
                if (static_cast<char>(std::tolower(static_cast<unsigned char>(kv.first[i]))) != lowerName[i]) {
                    eq = false;
                    break;
                }
            }
            if (eq) ++count;
        }
    }
    return count;
}

std::string extractCookie(std::string_view cookieHdr, std::string_view key) {
    while (!cookieHdr.empty()) {
        size_t semi = cookieHdr.find(';');
        std::string_view part = (semi == std::string_view::npos) ? cookieHdr : cookieHdr.substr(0, semi);
        size_t eq = part.find('=');
        if (eq != std::string_view::npos) {
            std::string k = trimAscii(part.substr(0, eq));
            if (k == key) {
                return trimAscii(part.substr(eq + 1));
            }
        }
        if (semi == std::string_view::npos) break;
        cookieHdr.remove_prefix(semi + 1);
    }
    return {};
}

bool parseHostPort(std::string_view authority, std::string& outHost, uint16_t& outPort, bool& hasPort) {
    std::string s = trimAscii(authority);
    if (s.empty()) return false;
    hasPort = false;
    outPort = 0;
    if (s.front() == '[') {
        size_t close = s.find(']');
        if (close == std::string::npos) return false;
        outHost = toLowerAscii(std::string_view(s.data() + 1, close - 1));
        if (close + 1 < s.size()) {
            if (s[close + 1] != ':') return false;
            std::string portStr = s.substr(close + 2);
            if (portStr.empty() || portStr.size() > 5) return false;
            uint32_t p = 0;
            for (char c : portStr) {
                if (c < '0' || c > '9') return false;
                p = p * 10 + static_cast<uint32_t>(c - '0');
            }
            if (p == 0 || p > 65535) return false;
            outPort = static_cast<uint16_t>(p);
            hasPort = true;
        }
        return !outHost.empty();
    }
    size_t colon = s.find(':');
    if (colon != std::string::npos) {
        if (s.find(':', colon + 1) != std::string::npos) return false; // unbracketed IPv6
        outHost = toLowerAscii(std::string_view(s.data(), colon));
        std::string portStr = s.substr(colon + 1);
        if (portStr.empty() || portStr.size() > 5) return false;
        uint32_t p = 0;
        for (char c : portStr) {
            if (c < '0' || c > '9') return false;
            p = p * 10 + static_cast<uint32_t>(c - '0');
        }
        if (p == 0 || p > 65535) return false;
        outPort = static_cast<uint16_t>(p);
        hasPort = true;
    } else {
        outHost = toLowerAscii(s);
    }
    return !outHost.empty();
}

bool parseIpv4Octets(std::string_view host, uint8_t out[4]) {
    size_t start = 0;
    for (int i = 0; i < 4; ++i) {
        size_t dot = (i < 3) ? host.find('.', start) : std::string_view::npos;
        if (i < 3 && dot == std::string_view::npos) return false;
        if (i == 3 && host.find('.', start) != std::string_view::npos) return false;
        std::string_view part = (dot == std::string_view::npos) ? host.substr(start) : host.substr(start, dot - start);
        if (part.empty() || part.size() > 3) return false;
        uint32_t v = 0;
        for (char c : part) {
            if (c < '0' || c > '9') return false;
            v = v * 10 + static_cast<uint32_t>(c - '0');
        }
        if (v > 255) return false;
        out[i] = static_cast<uint8_t>(v);
        start = dot + 1;
    }
    return true;
}

bool isLocalOrLanHost(const std::string& lowerHost, const std::string& localIp) {
    if (lowerHost.empty()) return false;
    if (lowerHost == "localhost" || lowerHost == "127.0.0.1" || lowerHost == "::1") return true;
    if (!localIp.empty() && lowerHost == toLowerAscii(localIp)) return true;

    uint8_t ip[4] = {};
    if (parseIpv4Octets(lowerHost, ip)) {
        if (ip[0] == 127) return true;                                  // 127.0.0.0/8 loopback
        if (ip[0] == 10) return true;                                   // 10.0.0.0/8 RFC1918
        if (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) return true;    // 172.16.0.0/12 RFC1918
        if (ip[0] == 192 && ip[1] == 168) return true;                  // 192.168.0.0/16 RFC1918
        if (ip[0] == 169 && ip[1] == 254) return true;                  // 169.254.0.0/16 link-local
        return false;
    }

    // Allow mDNS .local hostnames with strict hostname characters only
    if (lowerHost.size() > 6 && lowerHost.compare(lowerHost.size() - 6, 6, ".local") == 0 &&
        lowerHost.front() != '.' && lowerHost.find("..") == std::string::npos) {
        for (char c : lowerHost) {
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) {
                return false;
            }
        }
        return true;
    }
    return false;
}

bool isAllowedHostHeader(std::string_view hostHdr, const std::string& localIp) {
    std::string host;
    uint16_t port = 0;
    bool hasPort = false;
    if (!parseHostPort(hostHdr, host, port, hasPort)) return false;
    return isLocalOrLanHost(host, localIp);
}

bool isSameOrigin(std::string_view originHdr, std::string_view hostHdr, uint16_t serverPort, const std::string& localIp) {
    std::string origin = trimAscii(originHdr);
    if (origin.empty()) return true;
    std::string lowerOrigin = toLowerAscii(origin);
    if (lowerOrigin == "null") return false;

    uint16_t defaultOriginPort = 0;
    size_t schemeLen = 0;
    if (lowerOrigin.rfind("http://", 0) == 0) {
        schemeLen = 7;
        defaultOriginPort = 80;
    } else if (lowerOrigin.rfind("https://", 0) == 0) {
        schemeLen = 8;
        defaultOriginPort = 443;
    } else {
        return false;
    }

    std::string_view authority(origin.data() + schemeLen, origin.size() - schemeLen);
    if (authority.find('/') != std::string_view::npos || authority.find('@') != std::string_view::npos ||
        authority.find('?') != std::string_view::npos || authority.find('#') != std::string_view::npos) {
        return false;
    }

    std::string oHost;
    uint16_t oPort = 0;
    bool oHasPort = false;
    if (!parseHostPort(authority, oHost, oPort, oHasPort)) return false;
    if (!oHasPort) oPort = defaultOriginPort;
    if (!isLocalOrLanHost(oHost, localIp)) return false;

    std::string trimmedHost = trimAscii(hostHdr);
    if (!trimmedHost.empty()) {
        std::string hHost;
        uint16_t hPort = 0;
        bool hHasPort = false;
        if (!parseHostPort(trimmedHost, hHost, hPort, hHasPort)) return false;
        if (!hHasPort) hPort = 80;
        return oHost == hHost && oPort == hPort;
    }

    return oPort == serverPort;
}

bool extractExplicitRequestToken(const WebServer::HttpRequest& req, std::string& outToken) {
    std::string hdrTok = trimAscii(headerValue(req.headers, "x-psbox-token"));
    if (!hdrTok.empty()) {
        outToken = std::move(hdrTok);
        return true;
    }
    std::string auth = trimAscii(headerValue(req.headers, "authorization"));
    if (auth.size() > 7) {
        std::string prefix = toLowerAscii(std::string_view(auth.data(), 7));
        if (prefix == "bearer ") {
            std::string bearer = trimAscii(std::string_view(auth.data() + 7, auth.size() - 7));
            if (!bearer.empty()) {
                outToken = std::move(bearer);
                return true;
            }
        }
    }
    std::string qTok = trimAscii(queryParam(req.path, "token"));
    if (!qTok.empty()) {
        outToken = std::move(qTok);
        return true;
    }
    return false;
}

bool extractRequestToken(const WebServer::HttpRequest& req, std::string& outToken) {
    if (extractExplicitRequestToken(req, outToken)) {
        return true;
    }
    std::string cookieHdr = headerValue(req.headers, "cookie");
    if (!cookieHdr.empty()) {
        std::string cTok = extractCookie(cookieHdr, "psbox_token");
        if (!cTok.empty()) {
            outToken = std::move(cTok);
            return true;
        }
    }
    return false;
}

std::vector<std::string> collectLogPrivWords(const std::string& sessionToken) {
    std::vector<std::string> privWords;
    for (int i = 0; i < input::kMaxPads; ++i) {
        std::string u = input::padUserName(i);
        if (!u.empty()) privWords.push_back(std::move(u));
    }
    if (s_hooks.getPrivateWords) {
        for (auto& w : s_hooks.getPrivateWords()) {
            if (!w.empty()) privWords.push_back(std::move(w));
        }
    }
    if (!sessionToken.empty()) {
        privWords.push_back(sessionToken);
        std::string grouped = formatPairingCode(sessionToken);
        if (grouped != sessionToken) privWords.push_back(std::move(grouped));
    }
    return privWords;
}

const char* httpStatusText(int status) {
    switch (status) {
    case 200: return "200 OK";
    case 204: return "204 No Content";
    case 304: return "304 Not Modified";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 408: return "408 Request Timeout";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 429: return "429 Too Many Requests";
    case 503: return "503 Service Unavailable";
    default:  return "500 Internal Server Error";
    }
}

void sendHttpResponseWire(net::Socket clientFd, const std::string& method, const WebServer::HttpResponse& res) {
    std::string response = "HTTP/1.1 ";
    response += httpStatusText(res.status);
    response += "\r\n";
    if (res.status != 304 && res.status != 204) {
        response += "Content-Type: " + (res.contentType.empty() ? std::string("text/plain") : res.contentType) + "\r\n";
        response += "Content-Length: " + std::to_string(res.body.size()) + "\r\n";
    }
    response += "X-Content-Type-Options: nosniff\r\n";
    response += "Referrer-Policy: no-referrer\r\n";
    response += "X-Frame-Options: DENY\r\n";
    if (res.extraHeaders.find("Content-Security-Policy:") == std::string::npos) {
        response += kHtmlCspHeader;
    }
    if (!res.extraHeaders.empty()) response += res.extraHeaders;
    response += "Connection: close\r\n\r\n";
    if (method != "HEAD" && res.status != 304 && res.status != 204) {
        response += res.body;
    }

    const uint64_t sendDeadlineMs = platform::nowMs() + WebServer::kSendTimeoutMs;
    size_t sent = 0;
    while (sent < response.size()) {
        const uint64_t now = platform::nowMs();
        if (now >= sendDeadlineMs) break;
        const int waitMs = static_cast<int>(std::min<uint64_t>(sendDeadlineMs - now, 1000));
        int pr = net::pollSockets(nullptr, 0, &clientFd, 1, waitMs);
        if (pr < 0) {
            if (net::wasInterrupted(net::lastSocketError())) continue;
            break;
        }
        if (pr == 0) continue;
        ssize_t w = net::sendNoSignal(clientFd, response.data() + sent, response.size() - sent);
        if (w < 0) {
            int err = net::lastSocketError();
            if (net::wasInterrupted(err) || net::wouldBlock(err)) continue;
            break;
        }
        if (w == 0) break;
        sent += static_cast<size_t>(w);
    }
}

std::string formatIpv4(uint32_t netOrderAddr) {
    uint32_t ip = ntohl(netOrderAddr);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                  (ip >> 24) & 0xFFu, (ip >> 16) & 0xFFu, (ip >> 8) & 0xFFu, ip & 0xFFu);
    return buf;
}

}  // namespace

static std::mutex g_webServerMutex;
std::unique_ptr<WebServer> g_webServer;

WebServer::WebServer() : sessionToken_(generateSessionToken()) {}

WebServer::~WebServer() {
    stop();
}

std::string WebServer::localIp() const {
    return platform::localIPv4();
}

std::string WebServer::url() const {
    return "http://" + localIp() + ":" + std::to_string(port_);
}

std::string WebServer::qrUrl(const std::string& path) const {
    std::string base = url();
    if (path.empty()) {
        base += "/";
    } else if (path.front() == '/') {
        base += path;
    } else {
        base += "/";
        base += path;
    }
    const std::string tok = sessionToken();
    if (tok.empty()) return base;
    base += (base.find('?') == std::string::npos) ? "?token=" : "&token=";
    base += tok;
    return base;
}

std::string WebServer::sessionToken() const {
    std::lock_guard<std::mutex> lock(tokenMutex_);
    return sessionToken_;
}

std::string WebServer::pairingCode() const {
    return formatPairingCode(sessionToken());
}

bool WebServer::rotateSessionToken() {
    std::string fresh = generateSessionToken();
    if (fresh.empty()) return false;
    std::lock_guard<std::mutex> lock(tokenMutex_);
    sessionToken_ = std::move(fresh);
    return true;
}

bool WebServer::isValidToken(std::string_view candidate) const {
    const std::string tok = sessionToken();
    if (tok.empty()) return false;
    const std::string norm = normalizeToken(candidate);
    if (norm.size() != tok.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < tok.size(); ++i) {
        diff |= static_cast<unsigned char>(norm[i] ^ tok[i]);
    }
    return diff == 0;
}

bool WebServer::checkRateLimit(std::map<std::string, RateBucket>& table, const std::string& key,
                               int maxCount, uint64_t windowMs) {
    std::lock_guard<std::mutex> lock(rateMutex_);
    const uint64_t now = platform::nowMs();
    if (table.size() >= 64) {
        for (auto it = table.begin(); it != table.end(); ) {
            if (now - it->second.windowStartMs >= windowMs) it = table.erase(it);
            else ++it;
        }
        if (table.size() >= 64) table.erase(table.begin());
    }
    auto& b = table[key.empty() ? std::string("direct") : key];
    if (b.windowStartMs == 0 || now - b.windowStartMs >= windowMs) {
        b.windowStartMs = now;
        b.count = 0;
    }
    if (b.count >= maxCount) return false;
    ++b.count;
    return true;
}

bool WebServer::isAuthRateLimited(const std::string& remoteIp) {
    std::lock_guard<std::mutex> lock(rateMutex_);
    const std::string key = remoteIp.empty() ? std::string("direct") : remoteIp;
    auto it = authFailBuckets_.find(key);
    if (it == authFailBuckets_.end()) return false;
    const uint64_t now = platform::nowMs();
    if (now - it->second.windowStartMs >= 10000) {
        authFailBuckets_.erase(it);
        return false;
    }
    return it->second.count >= 20;
}

void WebServer::recordAuthFailure(const std::string& remoteIp) {
    std::lock_guard<std::mutex> lock(rateMutex_);
    const uint64_t now = platform::nowMs();
    if (authFailBuckets_.size() >= 64) {
        for (auto it = authFailBuckets_.begin(); it != authFailBuckets_.end(); ) {
            if (now - it->second.windowStartMs >= 10000) it = authFailBuckets_.erase(it);
            else ++it;
        }
        if (authFailBuckets_.size() >= 64) authFailBuckets_.erase(authFailBuckets_.begin());
    }
    auto& b = authFailBuckets_[remoteIp.empty() ? std::string("direct") : remoteIp];
    if (b.windowStartMs == 0 || now - b.windowStartMs >= 10000) {
        b.windowStartMs = now;
        b.count = 0;
    }
    ++b.count;
}

bool WebServer::start(uint16_t port) {
#ifdef SIGPIPE
    ::signal(SIGPIPE, SIG_IGN);
#endif
    if (running_.load()) return true;
    if (sessionToken().empty() && !rotateSessionToken()) {
        XC_LOGE("web server: refusing to start without cryptographically random session token");
        return false;
    }
    port_ = port;

    listenFd_ = net::socketCreate(AF_INET, SOCK_STREAM, 0);
    if (!listenFd_.valid()) {
        XC_LOGW("web server: socket() failed (errno %d)", net::lastSocketError());
        return false;
    }

    net::setReuseOrExclusiveAddr(listenFd_);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port_);

    if (!net::bindSocket(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr))) {
        XC_LOGW("web server: bind(%u) failed (errno %d)", port_, net::lastSocketError());
        net::closeSocket(listenFd_);
        return false;
    }

    if (port_ == 0) {
        int boundPort = 0;
        if (net::getSocketPort(listenFd_, boundPort) && boundPort > 0 && boundPort <= 65535) {
            port_ = static_cast<uint16_t>(boundPort);
        }
    }

    if (!net::listenSocket(listenFd_, 8)) {
        XC_LOGW("web server: listen() failed (errno %d)", net::lastSocketError());
        net::closeSocket(listenFd_);
        return false;
    }

    running_.store(true);
    if (!platform::startThread(thread_, [this] { threadLoop(); })) {
        XC_LOGW("web server: failed to start thread");
        running_.store(false);
        net::closeSocket(listenFd_);
        return false;
    }

    XC_LOGI("web server: running at %s", url().c_str());
    return true;
}

void WebServer::stop() {
    if (!running_.exchange(false)) return;
    if (listenFd_.valid()) {
        net::shutdownSocket(listenFd_);
        net::closeSocket(listenFd_);
    }
    {
        std::lock_guard<std::mutex> lock(clientTrack_->httpClientsMutex);
        for (net::Socket& fd : clientTrack_->httpClients) {
            net::shutdownSocket(fd);
        }
    }
    {
        std::lock_guard<std::mutex> lock(wsMutex_);
        for (net::Socket& fd : wsClients_) {
            net::shutdownSocket(fd);
        }
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    // Wait for detached client threads to finish unwinding (longer than 2000ms socket timeout).
    const uint64_t waitStart = platform::nowMs();
    while (clientTrack_->activeClientThreads.load() > 0 && (platform::nowMs() - waitStart) < 2500) {
        platform::sleepMs(5);
    }
    {
        std::lock_guard<std::mutex> lock(clientTrack_->httpClientsMutex);
        clientTrack_->httpClients.clear();
    }
    {
        std::lock_guard<std::mutex> lock(wsMutex_);
        wsClients_.clear();
    }
    XC_LOGI("web server: stopped");
}

void WebServer::threadLoop() {
    platform::setThreadAffinity(platform::ThreadRole::Worker, "xcloud_web");
    while (running_.load()) {
        int pr = net::pollSockets(&listenFd_, 1, nullptr, 0, 250);
        if (pr <= 0) continue;
        sockaddr_in clientAddr{};
        socklen_t clientLen = sizeof(clientAddr);
        net::Socket clientFd = net::acceptSocket(listenFd_, reinterpret_cast<sockaddr*>(&clientAddr), &clientLen);
        if (!clientFd.valid()) continue;

        const std::string remoteIp = formatIpv4(clientAddr.sin_addr.s_addr);
        auto track = clientTrack_;
        int cur = track->activeHttpClients.fetch_add(1) + 1;
        if (cur > kMaxHttpClients) {
            track->activeHttpClients.fetch_sub(1);
            net::setSendTimeout(clientFd, 500);
            net::setNoSigpipe(clientFd);
            sendHttpResponseWire(clientFd, "GET", {503, "application/json", "Retry-After: 2\r\n", "{\"ok\":false,\"error\":\"too_busy\"}"});
            net::closeSocket(clientFd);
            continue;
        }
        const bool trackPerIp = (remoteIp != "127.0.0.1") || enforcePerIpOnLoopback_;
        bool ipLimitHit = false;
        {
            std::lock_guard<std::mutex> lock(track->httpClientsMutex);
            if (trackPerIp) {
                int& ipCount = track->activeByIp[remoteIp];
                if (ipCount >= kMaxHttpClientsPerIp) {
                    ipLimitHit = true;
                } else {
                    ++ipCount;
                    track->httpClients.push_back(clientFd);
                }
            } else {
                track->httpClients.push_back(clientFd);
            }
        }
        if (ipLimitHit) {
            track->activeHttpClients.fetch_sub(1);
            net::setSendTimeout(clientFd, 500);
            net::setNoSigpipe(clientFd);
            sendHttpResponseWire(clientFd, "GET", {429, "application/json", "Retry-After: 2\r\n", "{\"ok\":false,\"error\":\"too_many_connections\"}"});
            net::closeSocket(clientFd);
            continue;
        }
        track->activeClientThreads.fetch_add(1);
        try {
            std::thread([this, track, clientFd, remoteIp, trackPerIp]() mutable {
                struct ThreadExitGuard {
                    std::shared_ptr<ClientTrackState> state;
                    net::Socket fd;
                    std::string ip;
                    bool trackedPerIp;
                    ~ThreadExitGuard() {
                        {
                            std::lock_guard<std::mutex> lock(state->httpClientsMutex);
                            auto it = std::find(state->httpClients.begin(), state->httpClients.end(), fd);
                            if (it != state->httpClients.end()) {
                                state->httpClients.erase(it);
                                if (trackedPerIp) {
                                    auto ipIt = state->activeByIp.find(ip);
                                    if (ipIt != state->activeByIp.end()) {
                                        if (--ipIt->second <= 0) state->activeByIp.erase(ipIt);
                                    }
                                }
                            }
                        }
                        state->activeHttpClients.fetch_sub(1);
                        net::closeSocket(fd);
                        state->activeClientThreads.fetch_sub(1);
                    }
                } exitGuard{track, clientFd, remoteIp, trackPerIp};
                if (!running_.load()) return;
                handleClient(clientFd, std::move(remoteIp));
            }).detach();
        } catch (const std::exception& e) {
            {
                std::lock_guard<std::mutex> lock(track->httpClientsMutex);
                auto it = std::find(track->httpClients.begin(), track->httpClients.end(), clientFd);
                if (it != track->httpClients.end()) track->httpClients.erase(it);
                if (trackPerIp) {
                    auto ipIt = track->activeByIp.find(remoteIp);
                    if (ipIt != track->activeByIp.end()) {
                        if (--ipIt->second <= 0) track->activeByIp.erase(ipIt);
                    }
                }
            }
            track->activeClientThreads.fetch_sub(1);
            track->activeHttpClients.fetch_sub(1);
            XC_LOGW("web server: failed to spawn client thread (%s)", e.what());
            net::closeSocket(clientFd);
        }
    }
}

void WebServer::handleClient(net::Socket clientFd, std::string remoteIp) {
    auto track = clientTrack_;
    const bool trackedPerIp = (remoteIp != "127.0.0.1") || enforcePerIpOnLoopback_;
    struct ClientSlotGuard {
        std::shared_ptr<ClientTrackState> state;
        net::Socket fd;
        std::string ip;
        bool trackedPerIp;
        bool active = true;
        void release() {
            if (active) {
                active = false;
                std::lock_guard<std::mutex> lock(state->httpClientsMutex);
                auto it = std::find(state->httpClients.begin(), state->httpClients.end(), fd);
                if (it != state->httpClients.end()) {
                    state->httpClients.erase(it);
                    if (trackedPerIp) {
                        auto ipIt = state->activeByIp.find(ip);
                        if (ipIt != state->activeByIp.end()) {
                            if (--ipIt->second <= 0) state->activeByIp.erase(ipIt);
                        }
                    }
                }
            }
        }
        ~ClientSlotGuard() { release(); }
    } slotGuard{track, clientFd, remoteIp, trackedPerIp};

    net::setRecvTimeout(clientFd, 2000);
    net::setSendTimeout(clientFd, 2000);
    net::setNoSigpipe(clientFd);

    const uint64_t deadlineMs = platform::nowMs() + requestTimeoutMs_;
    std::string req;
    char buf[8192];
    size_t contentLength = 0;
    size_t hdrEnd = std::string::npos;
    bool headersComplete = false;
    bool timedOut = false;

    while (running_.load()) {
        const uint64_t now = platform::nowMs();
        if (now >= deadlineMs) {
            timedOut = true;
            break;
        }
        const int waitMs = static_cast<int>(std::min<uint64_t>(deadlineMs - now, 1000));
        int pr = net::pollSockets(&clientFd, 1, nullptr, 0, waitMs);
        if (pr < 0) {
            if (net::wasInterrupted(net::lastSocketError())) continue;
            break;
        }
        if (pr == 0) {
            if (platform::nowMs() >= deadlineMs) {
                timedOut = true;
                break;
            }
            continue;
        }

        ssize_t n = net::recvSocket(clientFd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));

        if (!headersComplete) {
            hdrEnd = req.find("\r\n\r\n");
            if (hdrEnd == std::string::npos) {
                if (req.size() > kMaxHeaderBytes) {
                    sendHttpResponseWire(clientFd, "GET",
                                         {413, "application/json", "", "{\"ok\":false,\"error\":\"headers_too_large\"}"});
                    return;
                }
                continue;
            }
            if (hdrEnd > kMaxHeaderBytes) {
                sendHttpResponseWire(clientFd, "GET",
                                     {413, "application/json", "", "{\"ok\":false,\"error\":\"headers_too_large\"}"});
                return;
            }
            headersComplete = true;

            // Parse Content-Length strictly before reading body
            bool seenContentLength = false;
            size_t linePos = req.find("\r\n");
            while (linePos != std::string::npos && linePos < hdrEnd) {
                size_t nextLine = req.find("\r\n", linePos + 2);
                if (nextLine == std::string::npos || nextLine > hdrEnd) nextLine = hdrEnd;
                std::string_view line(req.data() + linePos + 2, nextLine - (linePos + 2));
                size_t colon = line.find(':');
                if (colon != std::string_view::npos) {
                    std::string key = toLowerAscii(trimAscii(line.substr(0, colon)));
                    if (key == "transfer-encoding") {
                        sendHttpResponseWire(clientFd, "POST",
                                             {400, "application/json", "", "{\"ok\":false,\"error\":\"unsupported_transfer_encoding\"}"});
                        return;
                    }
                    if (key == "content-length") {
                        if (seenContentLength) {
                            sendHttpResponseWire(clientFd, "POST",
                                                 {400, "application/json", "", "{\"ok\":false,\"error\":\"duplicate_content_length\"}"});
                            return;
                        }
                        seenContentLength = true;
                        std::string val = trimAscii(line.substr(colon + 1));
                        if (val.empty() || val.size() > 10) {
                            sendHttpResponseWire(clientFd, "POST",
                                                 {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid_content_length\"}"});
                            return;
                        }
                        uint64_t parsed = 0;
                        for (char c : val) {
                            if (c < '0' || c > '9') {
                                sendHttpResponseWire(clientFd, "POST",
                                                     {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid_content_length\"}"});
                                return;
                            }
                            parsed = parsed * 10 + static_cast<uint64_t>(c - '0');
                        }
                        if (parsed > kMaxBodyBytes) {
                            sendHttpResponseWire(clientFd, "POST",
                                                 {413, "application/json", "", "{\"ok\":false,\"error\":\"payload_too_large\"}"});
                            return;
                        }
                        contentLength = static_cast<size_t>(parsed);
                    }
                }
                if (nextLine >= hdrEnd) break;
                linePos = nextLine;
            }
        }

        if (headersComplete) {
            size_t bodyReceived = req.size() - (hdrEnd + 4);
            if (bodyReceived > kMaxBodyBytes) {
                sendHttpResponseWire(clientFd, "POST",
                                     {413, "application/json", "", "{\"ok\":false,\"error\":\"payload_too_large\"}"});
                return;
            }
            if (bodyReceived >= contentLength) {
                break;
            }
        }
    }

    if (timedOut) {
        sendHttpResponseWire(clientFd, "GET", {408, "application/json", "", "{\"ok\":false,\"error\":\"request_timeout\"}"});
        return;
    }
    if (req.empty() || !headersComplete || hdrEnd == std::string::npos) return;

    auto lineEnd = req.find("\r\n");
    if (lineEnd == std::string::npos || lineEnd > hdrEnd) return;

    std::string firstLine = req.substr(0, lineEnd);
    auto sp1 = firstLine.find(' ');
    auto sp2 = firstLine.rfind(' ');
    if (sp1 == std::string::npos || sp2 == std::string::npos || sp1 >= sp2) return;

    HttpRequest httpReq;
    httpReq.method = firstLine.substr(0, sp1);
    httpReq.path = firstLine.substr(sp1 + 1, sp2 - (sp1 + 1));
    httpReq.remoteIp = remoteIp;

    // Parse all HTTP headers
    size_t pos = lineEnd + 2;
    while (pos < hdrEnd) {
        size_t next = req.find("\r\n", pos);
        if (next == std::string::npos || next > hdrEnd) next = hdrEnd;
        std::string_view line(req.data() + pos, next - pos);
        size_t colon = line.find(':');
        if (colon != std::string_view::npos) {
            std::string name = toLowerAscii(trimAscii(line.substr(0, colon)));
            std::string val = trimAscii(line.substr(colon + 1));
            if (!name.empty()) {
                httpReq.headers.emplace_back(std::move(name), std::move(val));
            }
        }
        if (next >= hdrEnd) break;
        pos = next + 2;
    }

    std::string pathOnly = httpReq.path;
    auto qpos = pathOnly.find('?');
    if (qpos != std::string::npos) pathOnly.resize(qpos);

    // WebSocket upgrade check (authenticated + same-origin + client cap)
    std::string upgradeHdr = toLowerAscii(headerValue(httpReq.headers, "upgrade"));
    if (upgradeHdr.find("websocket") != std::string::npos && (pathOnly == "/ws" || pathOnly == "/api/ws")) {
        if (countHeader(httpReq.headers, "host") > 1) {
            sendHttpResponseWire(clientFd, "GET", {400, "application/json", "", "{\"ok\":false,\"error\":\"duplicate_host\"}"});
            return;
        }
        if (countHeader(httpReq.headers, "origin") > 1) {
            sendHttpResponseWire(clientFd, "GET", {403, "application/json", "", "{\"ok\":false,\"error\":\"cross_origin_forbidden\"}"});
            return;
        }
        const std::string hostHdr = headerValue(httpReq.headers, "host");
        const std::string originHdr = headerValue(httpReq.headers, "origin");
        const std::string myIp = localIp();
        if (!hostHdr.empty() && !isAllowedHostHeader(hostHdr, myIp)) {
            sendHttpResponseWire(clientFd, "GET", {403, "application/json", "", "{\"ok\":false,\"error\":\"forbidden_host\"}"});
            return;
        }
        if (!originHdr.empty() && !isSameOrigin(originHdr, hostHdr, port_, myIp)) {
            sendHttpResponseWire(clientFd, "GET", {403, "application/json", "", "{\"ok\":false,\"error\":\"cross_origin_forbidden\"}"});
            return;
        }
        if (isAuthRateLimited(httpReq.remoteIp)) {
            sendHttpResponseWire(clientFd, "GET", {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"});
            return;
        }
        std::string tok;
        if (!extractRequestToken(httpReq, tok) || !isValidToken(tok)) {
            recordAuthFailure(httpReq.remoteIp);
            sendHttpResponseWire(clientFd, "GET",
                                 {401, "application/json", "WWW-Authenticate: Bearer realm=\"PSBox SmartGlass\"\r\n",
                                  "{\"ok\":false,\"error\":\"unauthorized\"}"});
            return;
        }
        std::string secKey = headerValue(httpReq.headers, "sec-websocket-key");
        if (secKey.empty()) {
            sendHttpResponseWire(clientFd, "GET", {400, "application/json", "", "{\"ok\":false,\"error\":\"missing_ws_key\"}"});
            return;
        }
        {
            std::lock_guard<std::mutex> lock(wsMutex_);
            if (static_cast<int>(wsClients_.size()) >= kMaxWsClients) {
                sendHttpResponseWire(clientFd, "GET",
                                     {503, "application/json", "Retry-After: 2\r\n", "{\"ok\":false,\"error\":\"ws_limit_reached\"}"});
                return;
            }
            wsClients_.push_back(clientFd);
        }
        slotGuard.release(); // Transition from HTTP slot to WS slot
        std::string accept = ws::computeAccept(secKey);
        std::string resp = "HTTP/1.1 101 Switching Protocols\r\n"
                           "Upgrade: websocket\r\n"
                           "Connection: Upgrade\r\n"
                           "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
        size_t sent = 0;
        bool sendOk = true;
        while (sent < resp.size()) {
            ssize_t w = net::sendNoSignal(clientFd, resp.data() + sent, resp.size() - sent);
            if (w <= 0) {
                sendOk = false;
                break;
            }
            sent += static_cast<size_t>(w);
        }
        if (!sendOk) {
            std::lock_guard<std::mutex> lock(wsMutex_);
            auto it = std::find(wsClients_.begin(), wsClients_.end(), clientFd);
            if (it != wsClients_.end()) wsClients_.erase(it);
            return;
        }
        handleWebSocket(clientFd);
        return;
    }

    // Body
    httpReq.body = req.substr(hdrEnd + 4);
    if (contentLength > 0 && httpReq.body.size() > contentLength) {
        httpReq.body.resize(contentLength);
    }

    HttpResponse res = handleRequest(httpReq);
    sendHttpResponseWire(clientFd, httpReq.method, res);
}

void WebServer::handleWebSocket(net::Socket wsFd) {
    net::setTcpNoDelay(wsFd, true);

    std::vector<uint8_t> inBuf;
    ws::FrameAssembler assembler;
    uint8_t recvBuf[4096];
    uint64_t lastTelMs = 0;
    uint64_t lastActivityMs = platform::nowMs();

    while (running_.load()) {
        const bool streaming = s_hooks.isStreaming ? s_hooks.isStreaming() : false;
        const uint64_t nowBeforePoll = platform::nowMs();
        const bool recentInput = (nowBeforePoll - lastActivityMs) < 2000;
        const int pollMs = (streaming || recentInput) ? 30 : 250;

        int pr = net::pollSockets(&wsFd, 1, nullptr, 0, pollMs);
        if (pr < 0) {
            if (net::wasInterrupted(net::lastSocketError())) continue;
            break;
        }
        if (pr > 0) {
            ssize_t n = net::recvSocket(wsFd, recvBuf, sizeof(recvBuf), 0);
            if (n <= 0) break;
            lastActivityMs = platform::nowMs();
            if (inBuf.size() + static_cast<size_t>(n) > 65536) {
                auto closeResp = ws::makeCloseFrame(1009);
                net::sendNoSignal(wsFd, closeResp.data(), closeResp.size());
                goto done;
            }
            inBuf.insert(inBuf.end(), recvBuf, recvBuf + n);

            ws::Frame rawFrame;
            size_t consumed = 0;
            while (ws::parseFrame(inBuf.data(), inBuf.size(), rawFrame, consumed)) {
                inBuf.erase(inBuf.begin(), inBuf.begin() + static_cast<std::ptrdiff_t>(consumed));
                ws::Frame frame;
                const auto res = assembler.push(std::move(rawFrame), frame);
                if (res == ws::FrameAssembler::Result::ProtocolError ||
                    res == ws::FrameAssembler::Result::MessageTooBig) {
                    const uint16_t code = (res == ws::FrameAssembler::Result::MessageTooBig) ? 1009 : 1002;
                    auto closeResp = ws::makeCloseFrame(code);
                    net::sendNoSignal(wsFd, closeResp.data(), closeResp.size());
                    goto done;
                }
                if (res == ws::FrameAssembler::Result::NeedMore) {
                    continue;
                }
                if (frame.opcode == ws::Opcode::Close) {
                    auto closeResp = ws::makeCloseFrame();
                    net::sendNoSignal(wsFd, closeResp.data(), closeResp.size());
                    goto done;
                } else if (frame.opcode == ws::Opcode::Ping) {
                    auto pong = ws::makePongFrame(frame.payload);
                    net::sendNoSignal(wsFd, pong.data(), pong.size());
                } else if (frame.opcode == ws::Opcode::Text) {
                    std::string jsonStr(reinterpret_cast<const char*>(frame.payload.data()), frame.payload.size());
                    auto j = json::parse(jsonStr);
                    if (j && j->isObject()) {
                        int slot = 0;
                        input::ControllerState s{};
                        if (parseGamepadJson(*j, slot, s)) {
                            int prevPlayer = -1;
                            if ((*j).has("prevPlayer")) {
                                prevPlayer = static_cast<int>((*j)["prevPlayer"].asInt(-1));
                            } else if ((*j).has("prevPlayerIndex")) {
                                prevPlayer = static_cast<int>((*j)["prevPlayerIndex"].asInt(-1));
                            }
                            if (prevPlayer >= 0 && prevPlayer < 4 && prevPlayer != slot) {
                                releaseVirtualGamepadSlot(prevPlayer);
                            }
                            if ((*j).has("activeSwitch") && (*j)["activeSwitch"].asBool()) {
                                switchVirtualGamepadSlot(slot);
                            }
                            setVirtualGamepad(slot, s);
                            if (s_hooks.injectGamepad) s_hooks.injectGamepad(slot, s);
                        }
                    }
                } else if (frame.opcode == ws::Opcode::Binary) {
                    if (frame.payload.size() >= 13) {
                        int slot = frame.payload[0] & 0x03;
                        uint16_t btns = static_cast<uint16_t>(frame.payload[1]) | (static_cast<uint16_t>(frame.payload[2]) << 8);
                        input::ControllerState s{};
                        s.connected = true;
                        s.btnA = (btns & 0x0001) != 0;
                        s.btnB = (btns & 0x0002) != 0;
                        s.btnX = (btns & 0x0004) != 0;
                        s.btnY = (btns & 0x0008) != 0;
                        s.dpadUp = (btns & 0x0010) != 0;
                        s.dpadDown = (btns & 0x0020) != 0;
                        s.dpadLeft = (btns & 0x0040) != 0;
                        s.dpadRight = (btns & 0x0080) != 0;
                        s.btnL1 = (btns & 0x0100) != 0;
                        s.btnR1 = (btns & 0x0200) != 0;
                        s.btnL3 = (btns & 0x0400) != 0;
                        s.btnR3 = (btns & 0x0800) != 0;
                        s.btnTouchpad = (btns & 0x1000) != 0;
                        s.btnOptions = (btns & 0x2000) != 0;
                        s.btnNexus = (btns & 0x4000) != 0;
                        s.triggerL2 = static_cast<float>(frame.payload[3]) / 255.0f;
                        s.triggerR2 = static_cast<float>(frame.payload[4]) / 255.0f;
                        int16_t lx = static_cast<int16_t>(frame.payload[5] | (frame.payload[6] << 8));
                        int16_t ly = static_cast<int16_t>(frame.payload[7] | (frame.payload[8] << 8));
                        int16_t rx = static_cast<int16_t>(frame.payload[9] | (frame.payload[10] << 8));
                        int16_t ry = static_cast<int16_t>(frame.payload[11] | (frame.payload[12] << 8));
                        s.leftStickX = std::clamp(static_cast<float>(lx) / 32768.0f, -1.0f, 1.0f);
                        s.leftStickY = std::clamp(static_cast<float>(ly) / 32768.0f, -1.0f, 1.0f);
                        s.rightStickX = std::clamp(static_cast<float>(rx) / 32768.0f, -1.0f, 1.0f);
                        s.rightStickY = std::clamp(static_cast<float>(ry) / 32768.0f, -1.0f, 1.0f);
                        s.rawLeftX = s.leftStickX;
                        s.rawLeftY = s.leftStickY;
                        s.rawRightX = s.rightStickX;
                        s.rawRightY = s.rightStickY;
                        setVirtualGamepad(slot, s);
                        if (s_hooks.injectGamepad) s_hooks.injectGamepad(slot, s);
                    }
                }
            }
        }

        uint64_t now = platform::nowMs();
        if (!streaming && (now - lastActivityMs) >= kWsIdleTimeoutMs) {
            auto closeResp = ws::makeCloseFrame();
            net::sendNoSignal(wsFd, closeResp.data(), closeResp.size());
            break;
        }
        // Backend telemetry refreshes at 1 Hz; pushing at 33 Hz flooded SmartGlass WebView
        // (burning >1 full core on mobile SoCs via JSON parse + DOM MutationObserver + Chromium GPU).
        if (now - lastTelMs >= 1000) {
            lastTelMs = now;
            if (streaming) {
                json::Value tel = json::Value::object();
                tel.set("type", "telemetry");
                json::Value stats = json::Value::object();
                if (s_hooks.getTelemetry) s_hooks.getTelemetry(stats);
                tel.set("stats", stats);
                auto f = ws::makeTextFrame(tel.dump());
                ssize_t sent = net::sendNoSignal(wsFd, f.data(), f.size());
                if (sent < 0 && !net::wouldBlock(net::lastSocketError())) {
                    break;
                }
            }
        }
    }

done:
    {
        std::lock_guard<std::mutex> lock(wsMutex_);
        auto it = std::find(wsClients_.begin(), wsClients_.end(), wsFd);
        if (it != wsClients_.end()) wsClients_.erase(it);
    }
}

void setWebServerHooks(WebServerHooks hooks) {
    s_hooks = std::move(hooks);
}

WebServer::HttpResponse WebServer::handleRequest(const std::string& method, const std::string& rawPath,
                                                 const std::string& body) {
    HttpRequest req;
    req.method = method;
    req.path = rawPath;
    req.body = body;
    return handleRequest(req);
}

WebServer::HttpResponse WebServer::handleRequest(const HttpRequest& req) {
    const std::string& method = req.method;
    const std::string& rawPath = req.path;
    const std::string& body = req.body;

    if (body.size() > kMaxBodyBytes) {
        return {413, "application/json", "", "{\"ok\":false,\"error\":\"payload_too_large\"}"};
    }

    if (countHeader(req.headers, "host") > 1) {
        return {400, "application/json", "", "{\"ok\":false,\"error\":\"duplicate_host\"}"};
    }
    if (countHeader(req.headers, "origin") > 1) {
        return {403, "application/json", "", "{\"ok\":false,\"error\":\"cross_origin_forbidden\"}"};
    }

    const std::string hostHdr = headerValue(req.headers, "host");
    const std::string originHdr = headerValue(req.headers, "origin");
    const std::string myIp = localIp();

    if (!hostHdr.empty() && !isAllowedHostHeader(hostHdr, myIp)) {
        return {403, "application/json", "", "{\"ok\":false,\"error\":\"forbidden_host\"}"};
    }
    if (!originHdr.empty() && !isSameOrigin(originHdr, hostHdr, port_, myIp)) {
        return {403, "application/json", "", "{\"ok\":false,\"error\":\"cross_origin_forbidden\"}"};
    }

    if (method == "OPTIONS") {
        return {204, "text/plain", "", ""};
    }
    const size_t qpos = rawPath.find('?');
    const std::string path = (qpos == std::string::npos) ? rawPath : rawPath.substr(0, qpos);

    // Public shell / pairing endpoints (contain no user data or secrets)
    if (method == "GET" || method == "HEAD") {
        auto serveHtmlShell = [&](const CachedHtmlAsset& asset) -> HttpResponse {
            if (!checkRateLimit(expensiveBuckets_, "html:" + req.remoteIp, 60, 10000)) {
                return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            std::string extra = kHtmlCspHeader;
            std::string qTok = queryParam(rawPath, "token");
            const bool hasTokenQuery = !qTok.empty();
            if (hasTokenQuery) {
                if (isAuthRateLimited(req.remoteIp)) {
                    return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
                }
                if (isValidToken(qTok)) {
                    extra += "Set-Cookie: psbox_token=" + sessionToken() + "; Path=/; SameSite=Strict; HttpOnly\r\n";
                } else {
                    recordAuthFailure(req.remoteIp);
                }
                extra += "Cache-Control: no-store\r\n";
            }
            extra += "Vary: Accept-Encoding\r\n";
            if (!hasTokenQuery && !asset.etag.empty()) {
                extra += "ETag: " + asset.etag + "\r\n"
                         "Cache-Control: no-cache\r\n";
                const std::string inm = headerValue(req.headers, "if-none-match");
                if (ifNoneMatchMatches(inm, asset.etag)) {
                    return {304, "text/html; charset=utf-8", std::move(extra), ""};
                }
            }
            const std::string acceptEnc = headerValue(req.headers, "accept-encoding");
            if (!asset.gzipBody.empty() && acceptsGzipEncoding(acceptEnc)) {
                extra += "Content-Encoding: gzip\r\n";
                return {200, "text/html; charset=utf-8", std::move(extra), asset.gzipBody};
            }
            return {200, "text/html; charset=utf-8", std::move(extra), std::string(asset.raw)};
        };
        if (path == "/" || path == "/index.html" || path == "/boost" || path == "/boost/" || path == "/gamepad" || path == "/gamepad/") {
            return serveHtmlShell(cachedIndexHtml());
        }
        if (path == "/generative_ui" || path == "/generative_ui/" || path == "/generative_ui.html") {
            return serveHtmlShell(cachedGenerativeUiHtml());
        }
        if (path == "/api/auth/status") {
            if (isAuthRateLimited(req.remoteIp)) {
                return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            std::string explicitTok;
            const bool hasExplicit = extractExplicitRequestToken(req, explicitTok);
            std::string tok;
            const bool hasAny = hasExplicit ? (tok = explicitTok, true) : extractRequestToken(req, tok);
            const bool authed = hasAny && isValidToken(tok);
            std::string extra = "Cache-Control: no-store\r\n";
            if (!authed) {
                if (hasExplicit) {
                    recordAuthFailure(req.remoteIp);
                } else if (hasAny) {
                    // Clear stale HttpOnly cookie from a prior PSBox session so the browser doesn't keep sending it.
                    extra += "Set-Cookie: psbox_token=; Path=/; Max-Age=0; SameSite=Strict; HttpOnly\r\n";
                }
            }
            json::Value out = json::Value::object();
            out.set("ok", true);
            out.set("authenticated", authed);
            return {200, "application/json", std::move(extra), out.dump()};
        }
        if (path == "/api/gog/callback") {
            const std::string state = queryParam(rawPath, "state");
            const std::string code = queryParam(rawPath, "code");
            const std::string oauthErr = queryParam(rawPath, "error");
            std::function<void(const std::string&, const std::string&)> cb;
            {
                std::lock_guard<std::mutex> lock(gogOAuthMutex_);
                if (!gogCallback_ || gogExpectedState_.empty() || state != gogExpectedState_) {
                    return {400, "text/html; charset=utf-8", "Cache-Control: no-store\r\n",
                            "<html><body style='font-family:sans-serif;background:#111;color:#eee;text-align:center;padding:3rem'>"
                            "<h2>Invalid or expired GOG callback</h2>"
                            "<p>Please try syncing GOG again in PSBox.</p></body></html>"};
                }
                cb = std::move(gogCallback_);
                gogCallback_ = nullptr;
                gogExpectedState_.clear();
            }
            if (cb) cb(code, oauthErr);
            if (!oauthErr.empty() || code.empty()) {
                return {200, "text/html; charset=utf-8", "Cache-Control: no-store\r\n",
                        "<html><body style='font-family:sans-serif;background:#111;color:#eee;text-align:center;padding:3rem'>"
                        "<h2>GOG authorization cancelled</h2>"
                        "<p>You can close this tab and return to PSBox.</p></body></html>"};
            }
            return {200, "text/html; charset=utf-8", "Cache-Control: no-store\r\n",
                    "<html><body style='font-family:sans-serif;background:#111;color:#e8ffe8;text-align:center;padding:3rem'>"
                    "<h2>&#10003; GOG connected to PSBox!</h2>"
                    "<p>Your GOG library is syncing automatically. You can close this tab.</p></body></html>"};
        }
        if (path == "/api/tcg/table.jpg") {
            static std::string s_tableJpg;
            static bool s_tableLoaded = false;
            if (!s_tableLoaded) {
                s_tableLoaded = true;
                if (!fs::readFile(platform::assetDir() + "/loft/tcg/arena/wood_table.jpg", s_tableJpg)) {
                    fs::readFile(platform::assetDir() + "/loft/tcg/arena/tavern.jpg", s_tableJpg);
                }
            }
            if (s_tableJpg.empty()) {
                return {404, "text/plain", "", "Table texture not found"};
            }
            return {200, "image/jpeg", "Cache-Control: public, max-age=86400\r\n", s_tableJpg};
        }
    }

    if (method == "POST" && path == "/api/auth/pair") {
        if (isAuthRateLimited(req.remoteIp)) {
            return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
        }
        // Prefer explicitly submitted body token over headers/cookies so a stale HttpOnly cookie
        // from an earlier PSBox session never shadows a freshly typed PIN.
        std::string candidate;
        if (!body.empty()) {
            candidate = trimAscii(extractJsonField(body, "token"));
        }
        if (candidate.empty()) {
            extractExplicitRequestToken(req, candidate);
        }
        if (candidate.empty()) {
            extractRequestToken(req, candidate);
        }
        if (!isValidToken(candidate)) {
            recordAuthFailure(req.remoteIp);
            return {401, "application/json",
                    "WWW-Authenticate: Bearer realm=\"PSBox SmartGlass\"\r\n"
                    "Set-Cookie: psbox_token=; Path=/; Max-Age=0; SameSite=Strict; HttpOnly\r\n",
                    "{\"ok\":false,\"error\":\"unauthorized\"}"};
        }
        std::string extra = "Set-Cookie: psbox_token=" + sessionToken() + "; Path=/; SameSite=Strict; HttpOnly\r\n"
                            "Cache-Control: no-store\r\n";
        return {200, "application/json", std::move(extra), "{\"ok\":true,\"authenticated\":true}"};
    }

    // All remaining API / WebSocket routes require a valid per-session pairing token
    const bool isProtectedRoute = (path.rfind("/api/", 0) == 0 || path == "/ws");
    if (isProtectedRoute) {
        if (isAuthRateLimited(req.remoteIp)) {
            return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
        }
        std::string tok;
        if (!extractRequestToken(req, tok) || !isValidToken(tok)) {
            recordAuthFailure(req.remoteIp);
            return {401, "application/json", "WWW-Authenticate: Bearer realm=\"PSBox SmartGlass\"\r\n",
                    "{\"ok\":false,\"error\":\"unauthorized\"}"};
        }
    }

    if (method == "GET" || method == "HEAD") {
        if (path == "/api/settings" || path == "/api/status" || path == "/api/state") {
            json::Value root = json::Value::object();
            root.set("ok", true);
            bool streaming = s_hooks.isStreaming ? s_hooks.isStreaming() : false;
            root.set("streaming", streaming);
            if (s_hooks.getSettings) {
                s_hooks.getSettings(root);
            } else {
                root.set("language", "en");
                root.set("uiScale", 0);
                root.set("resolution", "1080p");
                root.set("padMap", input::padMapJson(input::defaultPadMap()));
                root.set("keyMap", keyMapToJson(input::defaultKeyMap()));
                root.set("touchpadShortcuts", input::touchpadShortcutsJson(input::defaultTouchpadShortcuts()));
            }
            if (!root.has("platform")) root.set("platform", platform::reportPlatformName());
            if (!root.has("isPS4")) root.set("isPS4", platform::isPS4());
            if (!root.has("isPS5")) root.set("isPS5", platform::isPS5());
            if (s_hooks.getSearchParams) {
                std::string q, tab;
                json::Value filters = json::Value::object();
                s_hooks.getSearchParams(q, tab, filters);
                root.set("query", q);
                root.set("tab", tab);
                root.set("filters", filters);
            } else if (s_hooks.getSearchQuery) {
                root.set("query", s_hooks.getSearchQuery());
                root.set("tab", "gamepass");
                root.set("filters", json::Value::object());
            } else {
                root.set("query", "");
                root.set("tab", "gamepass");
                root.set("filters", json::Value::object());
            }
            return {200, "application/json", "", root.dump()};
        }
        if (path == "/api/qr/gamepad.svg") {
            if (!checkRateLimit(expensiveBuckets_, "qr:" + req.remoteIp, 20, 10000)) {
                return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            std::string target = qrUrl("/?tab=gamepad");
            uint8_t qr[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
            if (!qrcodegen_encodeText(target.c_str(), tmp, qr, qrcodegen_Ecc_LOW,
                                      qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true)) {
                return {500, "text/plain", "", "QR encode failed"};
            }
            const int n = qrcodegen_getSize(qr);
            const int quiet = 2;
            const int total = n + quiet * 2;
            std::string svg;
            svg.reserve(static_cast<size_t>(n * n) * 8 + 256);
            svg += "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + std::to_string(total) + " " +
                   std::to_string(total) + "\" shape-rendering=\"crispEdges\">"
                   "<rect width=\"100%\" height=\"100%\" fill=\"#ffffff\"/><path fill=\"#0b0d14\" d=\"";
            for (int y = 0; y < n; ++y) {
                for (int x = 0; x < n; ++x) {
                    if (qrcodegen_getModule(qr, x, y)) {
                        svg += "M" + std::to_string(x + quiet) + " " + std::to_string(y + quiet) + "h1v1h-1z";
                    }
                }
            }
            svg += "\"/></svg>";
            return {200, "image/svg+xml", "Cache-Control: no-store\r\n", std::move(svg)};
        }
        if (path.rfind("/api/tcg/card/", 0) == 0) {
            if (!checkRateLimit(expensiveBuckets_, "tcg:" + req.remoteIp, 60, 10000)) {
                return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            if (!s_hooks.renderTcgCardPng) {
                return {404, "text/plain", "", "Not available"};
            }
            // Path format: /api/tcg/card/<id>/<foil>/<fullArt>/<atk>/<hp>/<maxHp>.png
            std::string rest = path.substr(14);
            if (rest.size() > 4 && rest.compare(rest.size() - 4, 4, ".png") == 0) {
                rest.resize(rest.size() - 4);
            }
            std::vector<std::string> parts;
            size_t start = 0;
            while (start <= rest.size()) {
                size_t slash = rest.find('/', start);
                if (slash == std::string::npos) {
                    parts.push_back(rest.substr(start));
                    break;
                }
                parts.push_back(rest.substr(start, slash - start));
                start = slash + 1;
            }
            if (parts.empty() || parts[0].empty()) {
                return {400, "text/plain", "", "Missing card id"};
            }
            auto parseIntAt = [&](size_t idx, int defVal) -> int {
                if (idx >= parts.size() || parts[idx].empty()) return defVal;
                try { return std::stoi(parts[idx]); } catch (...) { return defVal; }
            };
            const std::string& id = parts[0];
            bool foil = parseIntAt(1, 0) != 0;
            bool fullArt = parseIntAt(2, 0) != 0;
            int atk = parseIntAt(3, -1);
            int hp = parseIntAt(4, -1);
            int maxHp = parseIntAt(5, -1);
            std::string png;
            if (!s_hooks.renderTcgCardPng(id, foil, fullArt, atk, hp, maxHp, png)) {
                return {404, "text/plain", "", "Card not found"};
            }
            return {200, "image/png", "Cache-Control: private, max-age=3600\r\n", std::move(png)};
        }
        if (path == "/api/minigame") {
            json::Value root = json::Value::object();
            root.set("ok", true);
            root.set("mode", "none");
            if (s_hooks.getMinigameState) {
                s_hooks.getMinigameState(root);
            }
            return {200, "application/json", "", root.dump()};
        }
        if (path == "/api/log" || path == "/api/log/prev") {
            if (!checkRateLimit(expensiveBuckets_, "log:" + req.remoteIp, 10, 10000)) {
                return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            bool prev = (path == "/api/log/prev");
            std::string filename = prev ? "xcloud.prev.log" : "xcloud.log";
            std::string rawLog;
            platform::readFile(platform::dataDir() + "/" + filename, rawLog);
            if (rawLog.empty() && prev) {
                platform::readFile(platform::dataDir() + "/xcloud.log", rawLog);
            }
            std::vector<std::string> privWords = collectLogPrivWords(sessionToken());
            std::string clean = report::sanitize(rawLog, privWords);
            return {200, "text/plain; charset=utf-8", "Content-Disposition: attachment; filename=\"" + filename + "\"\r\n", clean};
        }
        if (path == "/api/report-issue" || path.rfind("/api/report-issue?", 0) == 0) {
            if (!checkRateLimit(expensiveBuckets_, "report:" + req.remoteIp, 10, 10000)) {
                return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            std::string rawLog;
            platform::readFile(platform::dataDir() + "/xcloud.log", rawLog);
            std::vector<std::string> privWords = collectLogPrivWords(sessionToken());

            report::Info info;
            info.title = "Relatório via WebUI";
            info.what = "Enviado através do painel WebUI do PSBox";
            info.release = XC_APP_VERSION;
            info.firmware = platform::firmwareVersion();
            info.platform = platform::reportPlatformName();
            std::string platHeader = "[Platform: " + info.platform + "]\n";
            info.log = platHeader + report::sanitize(report::logExcerpt(rawLog, false), privWords);
            std::string url = report::issueUrl(info);

            json::Value resp = json::Value::object();
            resp.set("ok", true);
            resp.set("url", url);
            resp.set("title", info.title);
            resp.set("platform", info.platform);
            resp.set("release", info.release);
            resp.set("firmware", info.firmware);
            resp.set("excerpt", info.log);
            return {200, "application/json; charset=utf-8", "", resp.dump()};
        }
        if (path == "/api/stats") {
            json::Value stats = json::Value::object();
            if (s_hooks.getTelemetry) {
                s_hooks.getTelemetry(stats);
            }
            return {200, "application/json", "", stats.dump()};
        }
        if (path == "/api/achievements") {
            if (!checkRateLimit(expensiveBuckets_, "ach:" + req.remoteIp, 20, 10000)) {
                return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            bool forceRefresh = (queryParam(rawPath, "refresh") == "1" || queryParam(rawPath, "refresh") == "true");
            json::Value out = json::Value::object();
            out.set("ok", true);
            out.set("streaming", s_hooks.isStreaming ? s_hooks.isStreaming() : false);
            out.set("available", false);
            out.set("loading", false);
            out.set("error", "");
            out.set("items", json::Value::array());
            if (s_hooks.getAchievements) {
                s_hooks.getAchievements(out, forceRefresh);
            }
            return {200, "application/json; charset=utf-8", "", out.dump()};
        }
        if (path == "/api/achievements/icon") {
            if (!checkRateLimit(expensiveBuckets_, "achicon:" + req.remoteIp, 120, 10000)) {
                return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            const std::string titleId = queryParam(rawPath, "title");
            const std::string achId = queryParam(rawPath, "id");
            if (!xcloud::isSafeAchievementCacheToken(titleId) || !xcloud::isSafeAchievementCacheToken(achId)) {
                return {400, "text/plain", "", "Invalid icon parameters"};
            }
            const std::string cacheDir = platform::dataDir() + "/cache/achievements";
            std::string remoteUrl;
            if (s_hooks.getAchievementIconUrl) {
                remoteUrl = s_hooks.getAchievementIconUrl(titleId, achId);
            }
            std::string bytes;
            if (!xcloud::fetchAndCacheAchievementIcon(cacheDir, titleId, achId, remoteUrl, bytes) || bytes.empty()) {
                return {404, "text/plain", "", "Icon not found"};
            }
            std::string mime = "image/jpeg";
            if (bytes.size() >= 8 &&
                static_cast<unsigned char>(bytes[0]) == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G') {
                mime = "image/png";
            } else if (bytes.size() >= 12 &&
                       bytes.compare(0, 4, "RIFF") == 0 && bytes.compare(8, 4, "WEBP") == 0) {
                mime = "image/webp";
            }
            return {200, mime, "Cache-Control: private, max-age=31536000, immutable\r\n", std::move(bytes)};
        }
        if (path == "/api/achievements/ta-search") {
            if (!checkRateLimit(taSearchBuckets_, req.remoteIp, 10, 10000)) {
                return {429, "application/json; charset=utf-8", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            std::string q = queryParam(rawPath, "q");
            while (!q.empty() && static_cast<unsigned char>(q.front()) <= ' ') q.erase(q.begin());
            while (!q.empty() && static_cast<unsigned char>(q.back()) <= ' ') q.pop_back();
            if (q.empty()) {
                return {400, "application/json; charset=utf-8", "", "{\"ok\":false,\"error\":\"missing query\"}"};
            }
            if (q.size() > 160) q.resize(160);
            const std::string taUrl = "https://www.trueachievements.com/searchresults.aspx?search=" + net::urlEncode(q);
            net::Request req;
            req.method = "GET";
            req.url = taUrl;
            req.timeoutMs = 3000;
            req.followRedirects = true;
            req.trackTlsProblem = false;
            req.reuseConnection = false;
            req.headers = {
                {"User-Agent", "Mozilla/5.0 (Linux; Android 14) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126.0 Mobile Safari/537.36"},
                {"Accept", "text/html,application/xhtml+xml"},
                {"Accept-Language", "en-US,en;q=0.9"},
            };
            net::Response res = net::perform(req);
            bool blocked = false;
            json::Value results = json::Value::array();
            if (res.status == 403 || res.status == 503 || !res.header("cf-mitigated").empty() ||
                res.body.find("cf-browser-verification") != std::string::npos ||
                res.body.find("Just a moment...") != std::string::npos) {
                blocked = true;
            } else if (res.ok() && !res.body.empty()) {
                results = parseTaSearchHtml(res.body);
            }
            json::Value out = json::Value::object();
            out.set("ok", true);
            out.set("query", q);
            out.set("url", taUrl);
            out.set("blocked", blocked);
            out.set("results", std::move(results));
            return {200, "application/json; charset=utf-8", "", out.dump()};
        }
        if (path == "/api/accounts") {
            json::Value out = json::Value::object();
            out.set("ok", true);
            if (s_hooks.getAccounts) {
                s_hooks.getAccounts(out);
            }
            return {200, "application/json", "", out.dump()};
        }
        if (path == "/api/stream") {
            json::Value menu = json::Value::object();
            if (s_hooks.getStreamMenuState) {
                s_hooks.getStreamMenuState(menu);
            }
            return {200, "application/json", "", menu.dump()};
        }
        if (path == "/ws" || path == "/api/ws") {
            return {101, "application/json", "", "{\"ok\":true,\"endpoint\":\"websocket\"}"};
        }
    }

    if (method == "POST") {
        if (path == "/api/report-issue") {
            if (!checkRateLimit(expensiveBuckets_, "report:" + req.remoteIp, 10, 10000)) {
                return {429, "application/json", "Retry-After: 10\r\n", "{\"ok\":false,\"error\":\"rate_limited\"}"};
            }
            std::string title = "Relatório via WebUI";
            std::string what = "Enviado através do painel WebUI do PSBox";
            auto j = json::parse(body);
            if (j && j->isObject()) {
                if ((*j).has("title") && (*j)["title"].isString() && !(*j)["title"].asString().empty()) {
                    title = (*j)["title"].asString();
                }
                if ((*j).has("what") && (*j)["what"].isString() && !(*j)["what"].asString().empty()) {
                    what = (*j)["what"].asString();
                }
            }
            std::string rawLog;
            platform::readFile(platform::dataDir() + "/xcloud.log", rawLog);

            std::vector<std::string> privWords = collectLogPrivWords(sessionToken());

            report::Info info;
            info.title = report::shorten(report::sanitize(title, privWords), 70);
            info.what = report::sanitize(what, privWords);
            info.release = XC_APP_VERSION;
            info.firmware = platform::firmwareVersion();
            info.platform = platform::reportPlatformName();
            std::string platHeader = "[Platform: " + info.platform + "]\n";
            info.log = platHeader + report::sanitize(report::logExcerpt(rawLog, false), privWords);
            std::string url = report::issueUrl(info);

            json::Value resp = json::Value::object();
            resp.set("ok", true);
            resp.set("url", url);
            resp.set("title", info.title);
            resp.set("platform", info.platform);
            resp.set("release", info.release);
            resp.set("firmware", info.firmware);
            resp.set("excerpt", info.log);
            return {200, "application/json; charset=utf-8", "", resp.dump()};
        }
        if (path == "/api/gamepad" || path == "/api/input") {
            auto j = json::parse(body);
            if (!j || !j->isObject()) {
                return {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid json\"}"};
            }
            int slot = 0;
            input::ControllerState s{};
            if (!parseGamepadJson(*j, slot, s)) {
                return {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid state\"}"};
            }

            int prevPlayer = -1;
            if ((*j).has("prevPlayer")) {
                prevPlayer = static_cast<int>((*j)["prevPlayer"].asInt(-1));
            } else if ((*j).has("prevPlayerIndex")) {
                prevPlayer = static_cast<int>((*j)["prevPlayerIndex"].asInt(-1));
            }
            if (prevPlayer >= 0 && prevPlayer < 4 && prevPlayer != slot) {
                releaseVirtualGamepadSlot(prevPlayer);
            }

            if ((*j).has("activeSwitch") && (*j)["activeSwitch"].asBool()) {
                switchVirtualGamepadSlot(slot);
            }
            setVirtualGamepad(slot, s);
            if (s_hooks.injectGamepad) {
                s_hooks.injectGamepad(slot, s);
            }

            json::Value res = json::Value::object();
            res.set("ok", true);
            res.set("player", slot + 1);
            return {200, "application/json", "", res.dump()};
        }
        if (path == "/api/search") {
            bool streaming = s_hooks.isStreaming ? s_hooks.isStreaming() : false;
            if (streaming) {
                json::Value res = json::Value::object();
                res.set("ok", false);
                res.set("error", "streaming_active");
                res.set("message", "Desativado enquanto jogando");
                return {409, "application/json", "", res.dump()};
            }
            auto j = json::parse(body);
            std::string q;
            std::string tab = "gamepass";
            json::Value filtersObj = json::Value::object();
            bool hasQuery = false;
            bool hasTab = false;
            bool hasFilters = false;

            if (j && j->isObject()) {
                if ((*j).has("query") && (*j)["query"].isString()) {
                    q = (*j)["query"].str();
                    hasQuery = true;
                }
                if ((*j).has("tab") && (*j)["tab"].isString()) {
                    tab = (*j)["tab"].str();
                    if (tab == "cloud") tab = "gamepass";
                    else if (tab == "own") tab = "library";
                    hasTab = true;
                }
                if ((*j).has("filters") && (*j)["filters"].isObject()) {
                    filtersObj = (*j)["filters"];
                    hasFilters = true;
                }
                for (const char* k : {"wishlist", "free", "cheapest", "mouseKeyboard", "plan", "console", "mode", "language",
                                      "filterWishlist", "filterFree", "filterCheapest", "filterMouseKeyboard", "filterPlan", "filterConsole",
                                      "filterMode", "filterLanguage"}) {
                    if ((*j).has(k)) {
                        filtersObj.set(k, (*j)[k]);
                        hasFilters = true;
                    }
                }
            } else {
                q = extractJsonField(body, "query");
                hasQuery = !q.empty() || body.find("query=") != std::string::npos;
                std::string t = extractJsonField(body, "tab");
                if (!t.empty()) {
                    if (t == "cloud") t = "gamepass";
                    else if (t == "own") t = "library";
                    tab = t;
                    hasTab = true;
                }
            }

            if (s_hooks.setSearchParams) {
                s_hooks.setSearchParams(hasQuery ? &q : nullptr, hasTab ? &tab : nullptr, hasFilters ? &filtersObj : nullptr);
            } else if (s_hooks.setSearchQuery && hasQuery) {
                s_hooks.setSearchQuery(q);
            }

            if (!hasTab && s_hooks.getSearchParams) {
                std::string curQ, curTab;
                json::Value curF = json::Value::object();
                s_hooks.getSearchParams(curQ, curTab, curF);
                if (!curTab.empty()) tab = curTab;
            }

            json::Value res = json::Value::object();
            res.set("ok", true);
            res.set("query", q);
            res.set("tab", tab);
            res.set("filters", filtersObj);
            return {200, "application/json", "", res.dump()};
        }
        if (path == "/api/settings") {
            auto j = json::parse(body);
            if (!j || !j->isObject()) {
                return {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid json\"}"};
            }
            bool ok = true;
            if (s_hooks.updateSettings) {
                ok = s_hooks.updateSettings(*j);
            }
            return {ok ? 200 : 400, "application/json", "", ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"update failed\"}"};
        }
        if (path == "/api/minigame/action") {
            auto j = json::parse(body);
            if (!j || !j->isObject()) {
                return {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid json\"}"};
            }
            bool ok = s_hooks.minigameAction ? s_hooks.minigameAction(*j) : false;
            return {ok ? 200 : 400, "application/json", "", ok ? "{\"ok\":true}" : "{\"ok\":false}"};
        }
        if (path == "/api/companion/action") {
            auto j = json::parse(body);
            if (!j || !j->isObject() || !(*j).has("action") || !(*j)["action"].isString()) {
                return {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid action\"}"};
            }
            const std::string action = (*j)["action"].str();
            if (action.empty() || !s_hooks.companionAction) {
                return {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid action\"}"};
            }
            const int rc = s_hooks.companionAction(action);
            if (rc == 0) {
                return {200, "application/json", "", "{\"ok\":true}"};
            }
            if (rc == 1) {
                return {409, "application/json", "", "{\"ok\":false,\"error\":\"busy\"}"};
            }
            return {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid action\"}"};
        }
        if (path == "/api/accounts/xbox/signin" || path == "/api/accounts/xbox/signout" ||
            path == "/api/accounts/gfn/signin" ||
            path == "/api/accounts/gfn/signout" || path == "/api/accounts/psbox-profile" ||
            path == "/api/accounts/gfn/settings" ||
            path == "/api/accounts/gfn/stores/link" ||
            path == "/api/accounts/gfn/stores/sync" ||
            path == "/api/accounts/gfn/stores/unlink" ||
            path == "/api/accounts/gfn/stores/cancel" ||
            path == "/api/accounts/gfn/refresh") {
            json::Value payload = json::Value::object();
            if (!body.empty()) {
                auto j = json::parse(body);
                if (!j || !j->isObject()) {
                    return {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid json\"}"};
                }
                payload = std::move(*j);
            }
            std::string action;
            if (path == "/api/accounts/xbox/signin") action = "xbox_signin";
            else if (path == "/api/accounts/xbox/signout") action = "xbox_signout";
            else if (path == "/api/accounts/gfn/signin") action = "gfn_signin";
            else if (path == "/api/accounts/gfn/signout") action = "gfn_signout";
            else if (path == "/api/accounts/gfn/settings") action = "gfn_settings";
            else if (path == "/api/accounts/gfn/stores/link") action = "gfn_store_link";
            else if (path == "/api/accounts/gfn/stores/sync") action = "gfn_store_sync";
            else if (path == "/api/accounts/gfn/stores/unlink") action = "gfn_store_unlink";
            else if (path == "/api/accounts/gfn/stores/cancel") action = "gfn_store_cancel";
            else if (path == "/api/accounts/gfn/refresh") action = "gfn_refresh";
            else if (path == "/api/accounts/psbox-profile") action = "psbox_profile";
            if (!s_hooks.accountAction) {
                return {501, "application/json", "", "{\"ok\":false,\"error\":\"not configured\"}"};
            }
            std::string err;
            if (!s_hooks.accountAction(action, payload, err)) {
                json::Value res = json::Value::object();
                res.set("ok", false);
                res.set("error", err.empty() ? std::string("action failed") : err);
                return {400, "application/json", "", res.dump()};
            }
            json::Value out = json::Value::object();
            out.set("ok", true);
            if (s_hooks.getAccounts) s_hooks.getAccounts(out);
            return {200, "application/json", "", out.dump()};
        }
        if (path == "/api/stream") {
            auto j = json::parse(body);
            if (!j || !j->isObject()) {
                return {400, "application/json", "", "{\"ok\":false,\"error\":\"invalid json\"}"};
            }
            if ((*j).has("action") && (*j)["action"].isString()) {
                std::string act = (*j)["action"].str();
                if (s_hooks.streamAction) {
                    s_hooks.streamAction(act);
                }
            }
            bool ok = true;
            if (s_hooks.updateStreamMenu) {
                ok = s_hooks.updateStreamMenu(*j);
            }
            json::Value res = json::Value::object();
            res.set("ok", ok);
            return {ok ? 200 : 400, "application/json", "", res.dump()};
        }
    }

    return {404, "text/plain", "", "404 Not Found\n"};
}

void WebServer::registerGogOAuthCallback(std::string expectedState,
                                         std::function<void(const std::string& code, const std::string& error)> cb) {
    std::lock_guard<std::mutex> lock(gogOAuthMutex_);
    gogExpectedState_ = std::move(expectedState);
    gogCallback_ = std::move(cb);
}

void WebServer::clearGogOAuthCallback() {
    std::lock_guard<std::mutex> lock(gogOAuthMutex_);
    gogExpectedState_.clear();
    gogCallback_ = nullptr;
}

std::string WebServer::gogOAuthRedirectUri() const {
    const std::string ip = localIp();
    const std::string host = (!ip.empty() && ip != "0.0.0.0" && ip != "127.0.0.1") ? ip : "127.0.0.1";
    return "http://" + host + ":" + std::to_string(port_) + "/api/gog/callback";
}

bool startWebServer(uint16_t port) {
    std::lock_guard<std::mutex> lock(g_webServerMutex);
    if (!g_webServer) {
        g_webServer = std::make_unique<WebServer>();
    } else if (!g_webServer->isRunning()) {
        // Off -> On rotates the per-session pairing token so prior tokens are invalidated.
        if (!g_webServer->rotateSessionToken()) return false;
    }
    return g_webServer->start(port);
}

void stopWebServer() {
    std::lock_guard<std::mutex> lock(g_webServerMutex);
    if (g_webServer) {
        g_webServer->stop();
    }
}

bool isWebServerRunning() {
    std::lock_guard<std::mutex> lock(g_webServerMutex);
    return g_webServer && g_webServer->isRunning();
}

std::string webServerUrl() {
    std::lock_guard<std::mutex> lock(g_webServerMutex);
    return (g_webServer && g_webServer->isRunning()) ? g_webServer->url() : std::string();
}

std::string webServerQrUrl(const std::string& path) {
    std::lock_guard<std::mutex> lock(g_webServerMutex);
    return (g_webServer && g_webServer->isRunning()) ? g_webServer->qrUrl(path) : std::string();
}

std::string webServerToken() {
    std::lock_guard<std::mutex> lock(g_webServerMutex);
    return g_webServer ? g_webServer->sessionToken() : std::string();
}

std::string webServerPairingCode() {
    std::lock_guard<std::mutex> lock(g_webServerMutex);
    return g_webServer ? g_webServer->pairingCode() : std::string();
}

std::string appendWebServerToken(const std::string& baseUrl) {
    if (baseUrl.empty()) return baseUrl;
    if (baseUrl.find("token=") != std::string::npos) return baseUrl;
    const std::string tok = webServerToken();
    if (tok.empty()) return baseUrl;
    std::string out = baseUrl;
    if (out.find('?') == std::string::npos) {
        if (out.back() != '/') out += '/';
        out += "?token=";
    } else {
        out += "&token=";
    }
    out += tok;
    return out;
}

}  // namespace xc::app
