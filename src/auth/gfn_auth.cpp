// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "auth/gfn_auth.h"

#include "auth/account_seal.h"
#include "net/http.h"
#include "net/socket.h"
#include "platform/platform.h"
#include "util/json.h"
#include "util/log.h"

#include <mbedtls/base64.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

namespace xc::auth {

namespace {

constexpr int64_t kGfnRefreshMarginSec = 300;
constexpr uint64_t kLoopbackWaitMs = 300000;  // 5 minutes

int64_t gfnUnixNow() {
    return static_cast<int64_t>(std::time(nullptr));
}

std::string toUpperAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string base64UrlEncode(const uint8_t* data, size_t len) {
    std::vector<unsigned char> buf(len * 4 / 3 + 8);
    size_t outLen = 0;
    if (mbedtls_base64_encode(buf.data(), buf.size(), &outLen, data, len) != 0) return {};
    std::string s(reinterpret_cast<const char*>(buf.data()), outLen);
    for (char& c : s) {
        if (c == '+') c = '-';
        else if (c == '/') c = '_';
    }
    while (!s.empty() && s.back() == '=') s.pop_back();
    return s;
}

bool base64UrlDecode(std::string_view in, std::string& out) {
    std::string b64(in);
    for (char& c : b64) {
        if (c == '-') c = '+';
        else if (c == '_') c = '/';
    }
    while (b64.size() % 4 != 0) b64.push_back('=');
    std::vector<unsigned char> raw(b64.size(), 0);
    size_t outLen = 0;
    if (mbedtls_base64_decode(raw.data(), raw.size(), &outLen,
                              reinterpret_cast<const unsigned char*>(b64.data()), b64.size()) != 0) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(raw.data()), outLen);
    return true;
}

bool fillRandomBytes(uint8_t* dst, size_t len) {
    return platform::randomBytes(dst, len);
}

int64_t tryDecodeJwtExp(const std::string& jwt) {
    const size_t dot1 = jwt.find('.');
    if (dot1 == std::string::npos) return 0;
    const size_t dot2 = jwt.find('.', dot1 + 1);
    if (dot2 == std::string::npos || dot2 <= dot1 + 1) return 0;
    std::string payload;
    if (!base64UrlDecode(std::string_view(jwt).substr(dot1 + 1, dot2 - dot1 - 1), payload)) return 0;
    auto j = json::parse(payload);
    if (!j || !j->isObject()) return 0;
    return (*j)["exp"].asInt(0);
}

std::string tryDecodeJwtProviderName(const std::string& jwt) {
    auto dot1 = jwt.find('.');
    if (dot1 == std::string::npos) return {};
    auto dot2 = jwt.find('.', dot1 + 1);
    if (dot2 == std::string::npos) return {};
    std::string decoded;
    if (!base64UrlDecode(jwt.substr(dot1 + 1, dot2 - dot1 - 1), decoded)) return {};
    auto j = json::parse(decoded);
    if (!j || !j->isObject()) return {};
    return toUpperAscii((*j)["idp_name"].str());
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
            const int hi = hex(s[i + 1]);
            const int lo = hex(s[i + 2]);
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

std::string queryParam(std::string_view target, std::string_view key) {
    const size_t qpos = target.find('?');
    if (qpos == std::string_view::npos) return {};
    std::string_view qs = target.substr(qpos + 1);
    while (!qs.empty()) {
        const size_t amp = qs.find('&');
        const std::string_view part = (amp == std::string_view::npos) ? qs : qs.substr(0, amp);
        const size_t eq = part.find('=');
        const std::string_view k = (eq == std::string_view::npos) ? part : part.substr(0, eq);
        if (k == key) {
            return eq == std::string_view::npos ? std::string() : urlDecode(part.substr(eq + 1));
        }
        if (amp == std::string_view::npos) break;
        qs.remove_prefix(amp + 1);
    }
    return {};
}

std::string describeHttpError(const net::Response& r) {
    if (r.status == 0) return r.error.empty() ? "network error" : r.error;
    std::string msg = "HTTP " + std::to_string(r.status);
    if (auto j = json::parse(r.body); j && j->isObject()) {
        if (auto e = (*j)["error"].str(); !e.empty()) msg += " " + e;
        if (auto d = (*j)["error_description"].str(); !d.empty()) msg += ": " + d;
        else if (auto m = (*j)["message"].str(); !m.empty()) msg += ": " + m;
    }
    return msg;
}

provider::GfnTier parseTierString(const std::string& raw, std::string& outName) {
    const std::string u = toUpperAscii(raw);
    if (u.find("ULTIMATE") != std::string::npos || u.find("RTX4080") != std::string::npos ||
        u.find("RTX_4080") != std::string::npos || u.find("RTX 4080") != std::string::npos) {
        outName = "Ultimate";
        return provider::GfnTier::Ultimate;
    }
    if (u.find("PRIORITY") != std::string::npos || u.find("PERFORMANCE") != std::string::npos ||
        u.find("FOUNDERS") != std::string::npos || u.find("RTX3060") != std::string::npos ||
        u.find("RTX_3060") != std::string::npos) {
        if (u.find("PERFORMANCE") != std::string::npos) outName = "Performance";
        else if (u.find("FOUNDERS") != std::string::npos) outName = "Founders";
        else outName = "Priority";
        return provider::GfnTier::Priority;
    }
    if (u.find("FREE") != std::string::npos || u.find("BASIC") != std::string::npos) {
        outName = "Free";
        return provider::GfnTier::Free;
    }
    return provider::GfnTier::Unknown;
}

const char* tierDefaultName(provider::GfnTier tier) {
    switch (tier) {
        case provider::GfnTier::Ultimate: return "Ultimate";
        case provider::GfnTier::Priority: return "Priority";
        case provider::GfnTier::Free:
        case provider::GfnTier::Unknown:
        default:                          return "Free";
    }
}

void sendHttpResponse(net::Socket client, int code, const char* statusText, const std::string& htmlBody) {
    if (!client.valid()) return;
    std::string resp = "HTTP/1.1 " + std::to_string(code) + " " + statusText +
                       "\r\nContent-Type: text/html; charset=utf-8"
                       "\r\nConnection: close"
                       "\r\nContent-Length: " +
                       std::to_string(htmlBody.size()) + "\r\n\r\n" + htmlBody;
    size_t sent = 0;
    while (sent < resp.size()) {
        ssize_t n = net::sendNoSignal(client, resp.data() + sent, resp.size() - sent);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

}  // namespace

GfnAuthManager::GfnAuthManager(std::string filePath, GfnEndpoints endpoints)
    : filePath_(std::move(filePath)), endpoints_(std::move(endpoints)) {
    const char* envClient = std::getenv("XC_GFN_CLIENT_ID");
    if (envClient && *envClient && (endpoints_.clientId.empty() || endpoints_.clientId == GfnEndpoints{}.clientId)) {
        endpoints_.clientId = envClient;
    }
    if (profile_.streamingBaseUrl.empty()) {
        profile_.streamingBaseUrl = endpoints_.cloudMatchBase;
    }
    load();
}

GfnAuthManager::~GfnAuthManager() {
    clearPendingSubmission();
    secureZero(profile_.accessToken);
    secureZero(profile_.refreshToken);
    secureZero(profile_.idToken);
    secureZero(profile_.clientToken);
}

bool GfnAuthManager::load() {
    std::string text;
    if (!platform::readFile(filePath_, text)) {
        return false;
    }
    const bool sealed = isSealedAccount(text);
    const bool legacySealed = isLegacySealedAccount(text);
    if (sealed) {
        std::string plain;
        if (!unsealAccount(text, plain)) {
            XC_LOGW("gfn auth: saved sign-in was sealed on another device (or altered)");
            return false;
        }
        text = std::move(plain);
    }
    auto j = json::parse(text);
    secureZero(text);
    if (!j || !j->isObject()) {
        XC_LOGW("gfn auth: ignoring unreadable token store %s", filePath_.c_str());
        return false;
    }

    GfnProfile loaded;
    loaded.userId = (*j)["userId"].str();
    loaded.displayName = (*j)["displayName"].str();
    // A partner may supply an email address as preferred_username.
    // Never publish that as the user's Loft name or WebUI profile.
    if (loaded.displayName.find('@') != std::string::npos) loaded.displayName.clear();
    loaded.accessToken = (*j)["accessToken"].str();
    loaded.refreshToken = (*j)["refreshToken"].str();
    loaded.idToken = (*j)["idToken"].str();
    loaded.clientToken = (*j)["clientToken"].str();
    loaded.deviceId = (*j)["deviceId"].str();
    loaded.clientId = (*j)["clientId"].str();
    if (loaded.deviceId.empty()) platform::readFile(filePath_ + ".device", loaded.deviceId);
    if (loaded.deviceId.size() != 64 || loaded.deviceId.find_first_not_of("0123456789abcdef") != std::string::npos)
        loaded.deviceId.clear();
    loaded.expiresAt = (*j)["expiresAt"].asInt(0);

    int rawTier = static_cast<int>((*j)["tier"].asInt(static_cast<int>(provider::GfnTier::Free)));
    if (rawTier < static_cast<int>(provider::GfnTier::Unknown) ||
        rawTier > static_cast<int>(provider::GfnTier::Ultimate)) {
        rawTier = static_cast<int>(provider::GfnTier::Free);
    }
    loaded.tier = static_cast<provider::GfnTier>(rawTier);
    if (loaded.tier == provider::GfnTier::Unknown) loaded.tier = provider::GfnTier::Free;
    loaded.subscriptionName = (*j)["subscriptionName"].str(tierDefaultName(loaded.tier));
    loaded.streamingBaseUrl = (*j)["streamingBaseUrl"].str(endpoints_.cloudMatchBase);
    if (loaded.streamingBaseUrl.empty()) loaded.streamingBaseUrl = endpoints_.cloudMatchBase;
    loaded.vpcId = (*j)["vpcId"].str();
    const int policyMax = provider::policyForTier(loaded.tier).maxSessionSeconds;
    const int storedMax = static_cast<int>((*j)["maxSessionSeconds"].asInt(policyMax));
    loaded.maxSessionSeconds = storedMax > 0 ? storedMax : policyMax;
    loaded.providerName = toUpperAscii((*j)["providerName"].str());
    if (loaded.providerName.empty() && !loaded.idToken.empty()) {
        loaded.providerName = tryDecodeJwtProviderName(loaded.idToken);
    }

    for (const auto& item : (*j)["linkedStores"].items()) {
        if (!item.str().empty()) loaded.linkedStores.push_back(item.str());
    }
    for (const auto& item : (*j)["linkedStoreDetails"].items()) {
        if (!item.isObject()) continue;
        provider::GfnLinkedStoreInfo info;
        info.store = item["store"].str();
        info.alsPlatform = item["alsPlatform"].str();
        info.displayName = item["displayName"].str();
        info.linked = item["linked"].asBool(false);
        info.linkingSupported = item["linkingSupported"].asBool(true);
        info.userDisplayName = item["userDisplayName"].str();
        info.userIdentifier = item["userIdentifier"].str();
        info.syncState = item["syncState"].str();
        info.syncedGames = static_cast<int>(std::max<int64_t>(0, item["syncedGames"].asInt(0)));
        info.syncDate = item["syncDate"].str();
        info.expiresIn = item["expiresIn"].asInt(0);
        if (!info.store.empty()) loaded.linkedStoreDetails.push_back(std::move(info));
    }

    profile_ = std::move(loaded);
    if ((!sealed || legacySealed) && hasStoredAccount() && save()) {
        XC_LOGI("%s", legacySealed ? "gfn auth: upgraded stored sign-in to seal v3 for this device"
                                   : "gfn auth: sealed stored sign-in for this device");
    }
    return hasStoredAccount();
}

bool GfnAuthManager::save() const {
    json::Value v = json::Value::object();
    v.set("version", 1);
    v.set("clientId", effectiveClientId());
    v.set("userId", profile_.userId);
    v.set("displayName", profile_.displayName);
    v.set("accessToken", profile_.accessToken);
    v.set("refreshToken", profile_.refreshToken);
    v.set("idToken", profile_.idToken);
    v.set("clientToken", profile_.clientToken);
    v.set("deviceId", profile_.deviceId);
    v.set("expiresAt", profile_.expiresAt);
    v.set("tier", static_cast<int>(profile_.tier));
    v.set("subscriptionName", profile_.subscriptionName);
    v.set("streamingBaseUrl", profile_.streamingBaseUrl);
    v.set("vpcId", profile_.vpcId);
    v.set("maxSessionSeconds", profile_.maxSessionSeconds);
    v.set("providerName", profile_.providerName);
    json::Value stores = json::Value::array();
    for (const auto& s : profile_.linkedStores) stores.push(s);
    v.set("linkedStores", stores);
    json::Value storeDetails = json::Value::array();
    for (const auto& d : profile_.linkedStoreDetails) {
        json::Value obj = json::Value::object();
        obj.set("store", d.store);
        obj.set("alsPlatform", d.alsPlatform);
        obj.set("displayName", d.displayName);
        obj.set("linked", d.linked);
        obj.set("linkingSupported", d.linkingSupported);
        obj.set("userDisplayName", d.userDisplayName);
        obj.set("userIdentifier", d.userIdentifier);
        obj.set("syncState", d.syncState);
        obj.set("syncedGames", d.syncedGames);
        obj.set("syncDate", d.syncDate);
        obj.set("expiresIn", d.expiresIn);
        storeDetails.push(std::move(obj));
    }
    v.set("linkedStoreDetails", std::move(storeDetails));

    std::string plain = v.dump();
    std::string stored;
#if !defined(NDEBUG)
    const char* plainWanted = std::getenv("XC_ACCOUNT_PLAIN");
    if (plainWanted && *plainWanted == '1') {
        stored = plain;
    } else {
        stored = sealAccount(plain);
    }
#else
    stored = sealAccount(plain);
#endif
    secureZero(plain);
    if (stored.empty()) {
        XC_LOGE("gfn auth: could not seal token store %s (refusing plaintext fallback)", filePath_.c_str());
        saved_ = false;
        return false;
    }
    if (!platform::writeFileAtomic(filePath_, stored)) {
        XC_LOGE("gfn auth: could not write token store %s (errno %d)", filePath_.c_str(), errno);
        saved_ = false;
        return false;
    }
    platform::makePrivate(filePath_);
    saved_ = true;
    return true;
}

bool GfnAuthManager::hasStoredAccount() const {
    return !profile_.refreshToken.empty() || !profile_.accessToken.empty() || !profile_.idToken.empty();
}

std::string GfnAuthManager::effectiveClientId() const {
    return !profile_.clientId.empty() ? profile_.clientId : endpoints_.clientId;
}

bool GfnAuthManager::hasValidIdToken(int64_t now) const {
    if (profile_.idToken.empty()) return false;
    const int64_t exp = tryDecodeJwtExp(profile_.idToken);
    return exp > 0 && now < exp;
}

bool GfnAuthManager::signedIn() const {
    return signedIn_;
}

bool GfnAuthManager::hasValidToken(int64_t now) const {
    if (profile_.accessToken.empty()) return false;
    if (profile_.expiresAt <= 0) return true;
    return now < profile_.expiresAt;
}

void GfnAuthManager::submitPendingCode(const std::string& authCode) {
    std::lock_guard<std::mutex> lock(pendingMutex_);
    pendingCode_ = authCode;
}

void GfnAuthManager::submitPendingTokens(const std::string& accessToken, const std::string& refreshToken) {
    std::lock_guard<std::mutex> lock(pendingMutex_);
    pendingAccessToken_ = accessToken;
    pendingRefreshToken_ = refreshToken;
}

void GfnAuthManager::clearPendingSubmission() {
    std::lock_guard<std::mutex> lock(pendingMutex_);
    secureZero(pendingCode_);
    secureZero(pendingAccessToken_);
    secureZero(pendingRefreshToken_);
}

bool isDiscontinuedGfnPartnerCode(std::string_view codeOrName) {
    const std::string up = toUpperAscii(std::string(codeOrName));
    return up == "ZAI" || up == "ZAIN" ||
           up == "STR" || up == "STARHUB" ||
           up == "KDD" || up == "KDDI" || up == "AU";
}

bool isDiscontinuedGfnPartnerHost(std::string_view urlOrHost) {
    const std::string up = toUpperAscii(std::string(urlOrHost));
    return up.find(".ZAI.GEFORCENOW.") != std::string::npos ||
           up.find(".STR.GEFORCENOW.") != std::string::npos ||
           up.find(".KDD.GEFORCENOW.") != std::string::npos;
}

bool isSameGfnPartnerHost(std::string_view urlOrHostA, std::string_view urlOrHostB) {
    auto extractHostUpper = [](std::string_view raw) -> std::string {
        std::string s(raw);
        while (!s.empty() && s.back() == '/') s.pop_back();
        if (s.empty()) return {};
        net::Url parsed;
        if (s.find("://") != std::string::npos && net::Url::parse(s, parsed) && !parsed.host.empty()) {
            return toUpperAscii(parsed.host);
        }
        return toUpperAscii(s);
    };
    auto partnerKey = [](const std::string& hostUpper) -> std::string {
        if (hostUpper.empty()) return {};
        constexpr std::string_view kGlobalSuffix = "CLOUDMATCHBETA.NVIDIAGRID.NET";
        if (hostUpper == kGlobalSuffix ||
            (hostUpper.size() > kGlobalSuffix.size() &&
             hostUpper[hostUpper.size() - kGlobalSuffix.size() - 1] == '.' &&
             hostUpper.compare(hostUpper.size() - kGlobalSuffix.size(), kGlobalSuffix.size(), kGlobalSuffix) == 0)) {
            return "NVIDIA";
        }
        constexpr std::string_view kPartnerSuffix = ".GEFORCENOW.NVIDIAGRID.NET";
        if (hostUpper.size() > kPartnerSuffix.size() &&
            hostUpper.compare(hostUpper.size() - kPartnerSuffix.size(), kPartnerSuffix.size(), kPartnerSuffix) == 0) {
            const size_t prefixLen = hostUpper.size() - kPartnerSuffix.size();
            const size_t dot = hostUpper.rfind('.', prefixLen - 1);
            const size_t start = (dot == std::string::npos) ? 0 : (dot + 1);
            return "PARTNER:" + hostUpper.substr(start, prefixLen - start);
        }
        return "HOST:" + hostUpper;
    };
    const std::string ha = extractHostUpper(urlOrHostA);
    const std::string hb = extractHostUpper(urlOrHostB);
    if (ha.empty() || hb.empty()) return false;
    if (ha == hb) return true;
    return partnerKey(ha) == partnerKey(hb);
}

std::vector<std::string> gfnCloudMatchCandidates(const std::string& primaryUrl,
                                                 const std::string& globalFallback) {
    auto trimSlash = [](std::string s) {
        while (!s.empty() && s.back() == '/') s.pop_back();
        return s;
    };
    std::vector<std::string> out;
    auto pushUnique = [&](std::string url) {
        url = trimSlash(std::move(url));
        if (url.empty()) return;
        for (const auto& existing : out) {
            if (toUpperAscii(existing) == toUpperAscii(url)) return;
        }
        out.push_back(std::move(url));
    };

    const std::string primary = trimSlash(primaryUrl);
    if (!primary.empty()) pushUnique(primary);

    net::Url parsed;
    if (!primary.empty() && net::Url::parse(primary, parsed) && parsed.scheme == "https") {
        const std::string hostUpper = toUpperAscii(parsed.host);
        if (hostUpper == "PROD.DIG.GEFORCENOW.NVIDIAGRID.NET" ||
            hostUpper == "LATAM-WEST.DIG.GEFORCENOW.NVIDIAGRID.NET" ||
            hostUpper == "LATAM-NORTH.DIG.GEFORCENOW.NVIDIAGRID.NET") {
            // NVIDIA PCS advertises prod.DIG.geforcenow.nvidiagrid.net which has no A/CNAME record;
            // Digevo's live CloudMatch endpoints are regional (Santiago & Bogota).
            pushUnique("https://latam-west.dig.geforcenow.nvidiagrid.net");
            pushUnique("https://latam-north.dig.geforcenow.nvidiagrid.net");
        }
        constexpr std::string_view kPartnerSuffix = ".GEFORCENOW.NVIDIAGRID.NET";
        if (hostUpper.size() > kPartnerSuffix.size() &&
            hostUpper.compare(hostUpper.size() - kPartnerSuffix.size(), kPartnerSuffix.size(), kPartnerSuffix) == 0) {
            pushUnique(globalFallback);
        }
    } else if (out.empty()) {
        pushUnique(globalFallback);
    }
    return out;
}

bool GfnAuthManager::profileMatchesProvider(const std::string& preferredProvider) const {
    const std::string want = toUpperAscii(preferredProvider);
    if (want.empty() || want == "AUTO") {
        // Never keep a discontinued Alliance Partner (Zain / StarHub / KDDI) when Auto is selected.
        if (isDiscontinuedGfnPartnerHost(profile_.streamingBaseUrl) ||
            isDiscontinuedGfnPartnerCode(profile_.providerName)) {
            return false;
        }
        return true;
    }
    const std::string cur = toUpperAscii(profile_.providerName);
    const std::string url = toUpperAscii(profile_.streamingBaseUrl);
    if (!cur.empty() && cur == want) return true;
    struct Alias { const char* code; const char* alt1; const char* alt2; const char* host; };
    static constexpr Alias kAliases[] = {
        {"NVIDIA", "NVIDIA", "", "CLOUDMATCHBETA.NVIDIAGRID.NET"},
        {"ABYA", "ABY", "", ".ABY.GEFORCENOW."},
        {"DIG", "DIGEVO", "", ".DIG.GEFORCENOW."},
        {"GKR", "GFN KOREA", "", ".GKR.GEFORCENOW."},
        {"KDD", "KDDI", "AU", ".KDD.GEFORCENOW."},
        {"TWM", "TAIWAN MOBILE", "", ".TWM.GEFORCENOW."},
        {"STR", "STARHUB", "", ".STR.GEFORCENOW."},
        {"PNT", "PENTANET", "CLOUD.GG", ".PNT.GEFORCENOW."},
        {"TKC", "TURKCELL", "GAME+", ".TKC.GEFORCENOW."},
        {"YES", "YES", "", ".YES.GEFORCENOW."},
        {"ZAI", "ZAIN", "", ".ZAI.GEFORCENOW."},
        {"GCS", "GFN.AM", "", ".GCS.GEFORCENOW."},
        {"RAN", "RAIN", "", ".RAN.GEFORCENOW."},
        {"BPC", "BROTHERS PICTURES", "", ".BPC.GEFORCENOW."},
    };
    for (const auto& a : kAliases) {
        if (want == a.code || want == a.alt1 || (*a.alt2 && want == a.alt2)) {
            if (!cur.empty()) {
                return cur == a.code || cur == a.alt1 || (*a.alt2 && cur == a.alt2);
            }
            return url.find(a.host) != std::string::npos;
        }
    }
    return false;
}

// Resolve the partner at login time. A cached account always keeps the service
// it was issued for, even if the device has since changed countries.
bool GfnAuthManager::signInDevice(const std::function<void(const std::string&, const std::string&)>& onCode,
                                  std::string& err, const std::atomic<bool>* cancel,
                                  const std::string& preferredProvider) {
    auto cancelled = [&] { return cancel && cancel->load(); };
    net::Request req;
    req.url = endpoints_.providersUrl;
    req.headers = {{"Accept", "application/json"}};
    req.timeoutMs = 12000;
    auto discovery = net::perform(req);
    auto response = json::parse(discovery.body);
    if (!discovery.ok() || !response || !(*response)["gfnServiceInfo"].isObject()) {
        err = "GFN provider discovery failed: " + describeHttpError(discovery);
        return false;
    }
    const auto& info = (*response)["gfnServiceInfo"];
    const std::string forced = toUpperAscii(preferredProvider);
    const bool autoMode = forced.empty() || forced == "AUTO";
    std::vector<std::string> choices;
    if (!autoMode) {
        choices.push_back(forced);
    } else {
        if (info["clientCountryCode"].str() == "BR") choices.emplace_back("ABYA");
        for (const auto& choice : info["loginPreferredProviders"].items()) choices.push_back(toUpperAscii(choice.str()));
        choices.push_back(toUpperAscii(info["defaultProvider"].str("NVIDIA")));
        choices.emplace_back("NVIDIA");
    }
    std::string idp, base, resolvedProviderName;
    for (const auto& choice : choices) {
        if (choice.empty()) continue;
        for (const auto& entry : info["gfnServiceEndpoints"].items()) {
            const std::string code = toUpperAscii(entry["loginProviderCode"].str());
            const std::string prov = toUpperAscii(entry["loginProvider"].str());
            const std::string disp = toUpperAscii(entry["loginProviderDisplayName"].str());
            if (choice != code && choice != prov && choice != disp) continue;
            auto url = entry["streamingServiceUrl"].str();
            net::Url parsed;
            if (entry["idpId"].str().empty() || !net::Url::parse(url, parsed) || parsed.scheme != "https") continue;
            if (autoMode && isDiscontinuedGfnPartnerHost(parsed.host) &&
                (isDiscontinuedGfnPartnerCode(code) || isDiscontinuedGfnPartnerCode(prov) || isDiscontinuedGfnPartnerCode(disp))) {
                XC_LOGW("gfn auth: skipping discontinued partner %s (%s) in Auto mode",
                        code.empty() ? prov.c_str() : code.c_str(), parsed.host.c_str());
                continue;
            }
            while (!url.empty() && url.back() == '/') url.pop_back();
            idp = entry["idpId"].str();
            base = url;
            resolvedProviderName = toUpperAscii(
                entry["loginProviderDisplayName"].str(
                    entry["loginProvider"].str(entry["loginProviderCode"].str())));
            break;
        }
        if (!idp.empty()) break;
    }
    if (idp.empty()) {
        err = (!forced.empty() && forced != "AUTO")
                  ? ("Selected GeForce NOW provider is unavailable: " + forced)
                  : "No GeForce NOW provider available for this region";
        return false;
    }
    if (cancelled()) { err = "sign-in cancelled"; return false; }
    // Random installation ID, independent of the user's Xbox or NVIDIA identity.
    std::string device;
    const std::string path = filePath_ + ".device";
    if (!platform::readFile(path, device) || device.size() != 64 ||
        device.find_first_not_of("0123456789abcdef") != std::string::npos) {
        unsigned char bytes[32];
        if (!platform::randomBytes(bytes, sizeof(bytes))) {
            err = "Cannot generate GeForce NOW device ID";
            return false;
        }
        device.clear();
        constexpr char hex[] = "0123456789abcdef";
        for (unsigned char b : bytes) {
            device += hex[b >> 4];
            device += hex[b & 15];
        }
        if (!platform::writeFileAtomic(path, device)) {
            err = "Cannot store GeForce NOW device ID";
            return false;
        }
        platform::makePrivate(path);
    }
    req.url = endpoints_.deviceUrl;
    req.method = "POST";
    req.reuseConnection = false;
    req.headers = {{"Content-Type", "application/x-www-form-urlencoded"}, {"Accept", "application/json"},
                   {"Origin", "https://play.geforcenow.com"}, {"Referer", "https://play.geforcenow.com/"},
                   {"x-device-id", device}, {"nv-client-id", endpoints_.clientId},
                   {"nv-client-type", "BROWSER"}, {"nv-client-streamer", "WEBRTC"}};
    req.body = net::formEncode({{"client_id", endpoints_.clientId}, {"scope", endpoints_.scopes},
                                {"device_id", device}, {"display_name", "PSBox Cloud Gaming"}, {"idp_id", idp}});
    auto challenge = net::perform(req);
    lastStatus_ = challenge.status;
    auto j = json::parse(challenge.body);
    if (!challenge.ok() || !j || !j->isObject()) {
        err = "GFN device authorization failed: " + describeHttpError(challenge);
        return false;
    }
    const std::string code = (*j)["device_code"].str();
    const std::string display = (*j)["user_code"].str();
    std::string url = (*j)["verification_uri_complete"].str();
    if (url.empty()) url = (*j)["verification_uri"].str();
    if (code.empty() || display.empty() || url.rfind("https://", 0) != 0) {
        err = "Incomplete GeForce NOW device authorization";
        return false;
    }
    if (cancelled()) { err = "sign-in cancelled"; return false; }
    const uint64_t deadline = platform::nowMs() + 1000 * std::clamp<int64_t>((*j)["expires_in"].asInt(600), 1, 3600);
    int interval = static_cast<int>(std::clamp<int64_t>((*j)["interval"].asInt(5), 1, 3600));
    XC_LOGI("gfn auth: device code ready (%s)", url.c_str());
    if (onCode) onCode(display, url);
    while (!cancelled()) {
        const auto next = std::min(deadline, platform::nowMs() + 1000 * interval);
        while (!cancelled() && platform::nowMs() < next) platform::sleepMs(100);
        if (cancelled()) break;
        if (platform::nowMs() >= deadline) { err = "GeForce NOW sign-in timed out"; return false; }
        std::string reason;
        const auto previous = profile_;
        if (!exchangeTokenForm({{"grant_type", "urn:ietf:params:oauth:grant-type:device_code"},
                                {"device_code", code}, {"client_id", endpoints_.clientId}},
                               err, false, &reason, cancel, false)) {
            if (lastStatus_ == 0 || lastStatus_ == 408 || lastStatus_ == 429 || lastStatus_ >= 500) {
                XC_LOGW("gfn auth: device poll transient error (%s), continuing", err.c_str());
                continue;
            }
            if (reason == "slow_down") interval += 5;
            else if (reason != "authorization_pending") return false;
            continue;
        }
        profile_.streamingBaseUrl = base;
        profile_.deviceId = device;
        profile_.clientId = endpoints_.clientId;
        if (profile_.providerName.empty() && !resolvedProviderName.empty()) {
            profile_.providerName = resolvedProviderName;
        }
        if (cancelled() || !fetchEntitlements(err) || profile_.userId.empty() || cancelled()) {
            profile_ = previous;
            if (err.empty()) err = cancelled() ? "sign-in cancelled" : "Missing NVIDIA user ID";
            return false;
        }
        if (profile_.clientToken.empty() && profile_.refreshToken.empty()) acquireClientToken();
        if (cancelled() || !save()) {
            profile_ = previous;
            err = "Cannot save GeForce NOW account";
            return false;
        }
        signedIn_ = true;
        err.clear();
        return true;
    }
    err = "sign-in cancelled";
    return false;
}

bool GfnAuthManager::signIn(const std::function<void(const std::string& code, const std::string& url)>& onCode,
                            std::string& err, const std::atomic<bool>* cancel, bool allowLoopback,
                            const std::string& preferredProvider) {
    clearPendingSubmission();
    lastStatus_ = 0;
    lastAuthRejected_ = false;

    if (cancel && cancel->load()) { err = "sign-in cancelled"; return false; }
    if (endpoints_.authUrl.empty()) return signInDevice(onCode, err, cancel, preferredProvider);
    uint8_t verifierBytes[32]{};
    uint8_t stateBytes[16]{};
    if (!fillRandomBytes(verifierBytes, sizeof(verifierBytes)) ||
        !fillRandomBytes(stateBytes, sizeof(stateBytes))) {
        mbedtls_platform_zeroize(verifierBytes, sizeof(verifierBytes));
        mbedtls_platform_zeroize(stateBytes, sizeof(stateBytes));
        err = "secure random generator unavailable";
        XC_LOGE("gfn auth: CSPRNG unavailable for PKCE sign-in");
        return false;
    }
    std::string codeVerifier = base64UrlEncode(verifierBytes, sizeof(verifierBytes));
    mbedtls_platform_zeroize(verifierBytes, sizeof(verifierBytes));
    struct StringWiper {
        std::string& s;
        ~StringWiper() { secureZero(s); }
    } verifierWiper{codeVerifier};

    uint8_t challengeHash[32]{};
    mbedtls_sha256(reinterpret_cast<const unsigned char*>(codeVerifier.data()), codeVerifier.size(), challengeHash, 0);
    const std::string codeChallenge = base64UrlEncode(challengeHash, sizeof(challengeHash));

    const std::string state = base64UrlEncode(stateBytes, sizeof(stateBytes));

    std::string pairingHint;
    for (size_t i = 0; i < 4; ++i) {
        char buf[3];
        std::snprintf(buf, sizeof(buf), "%02X", stateBytes[i]);
        pairingHint += buf;
    }
    mbedtls_platform_zeroize(stateBytes, sizeof(stateBytes));

    net::Socket listenSock = net::kInvalidSocket;
    std::string redirectUri = endpoints_.consoleRedirectUri;
    if (allowLoopback) {
        net::socketsInit();
        net::Socket sock = net::createTcpSocket();
        if (sock.valid()) {
            net::setReuseOrExclusiveAddr(sock);
            net::setNonBlocking(sock, true);
            int boundPort = 0;
            if (net::bindSocket(sock, "127.0.0.1", 0) && net::listenSocket(sock, 4) &&
                net::getSocketPort(sock, boundPort) && boundPort > 0) {
                listenSock = sock;
                redirectUri = "http://127.0.0.1:" + std::to_string(boundPort) + "/callback";
                XC_LOGI("gfn auth: loopback callback listening on 127.0.0.1:%d", boundPort);
            } else {
                XC_LOGW("gfn auth: loopback bind failed (%s); falling back to pairing/manual flow",
                        net::formatSocketError(net::lastSocketError()).c_str());
                net::closeSocket(sock);
            }
        }
    }

    const char sep = endpoints_.authUrl.find('?') == std::string::npos ? '?' : '&';
    std::string authorizeUrl = endpoints_.authUrl + sep +
                               "response_type=code"
                               "&client_id=" + net::urlEncode(endpoints_.clientId) +
                               "&redirect_uri=" + net::urlEncode(redirectUri) +
                               "&scope=" + net::urlEncode(endpoints_.scopes) +
                               "&code_challenge=" + net::urlEncode(codeChallenge) +
                               "&code_challenge_method=S256"
                               "&state=" + net::urlEncode(state);

    if (onCode) onCode(pairingHint, authorizeUrl);

    const uint64_t deadline = platform::nowMs() + kLoopbackWaitMs;
    while (platform::nowMs() < deadline) {
        if (cancel && cancel->load()) {
            net::closeSocket(listenSock);
            err = "sign-in cancelled";
            return false;
        }

        // Check WebUI / OSK submitted code or tokens first
        std::string subCode, subAccess, subRefresh;
        {
            std::lock_guard<std::mutex> lock(pendingMutex_);
            if (!pendingAccessToken_.empty() || !pendingRefreshToken_.empty()) {
                subAccess = std::move(pendingAccessToken_);
                subRefresh = std::move(pendingRefreshToken_);
                pendingAccessToken_.clear();
                pendingRefreshToken_.clear();
            } else if (!pendingCode_.empty()) {
                subCode = std::move(pendingCode_);
                pendingCode_.clear();
            }
        }
        if (!subAccess.empty() || !subRefresh.empty()) {
            net::closeSocket(listenSock);
            return signInWithTokens(subAccess, subRefresh, err);
        }
        if (!subCode.empty()) {
            net::closeSocket(listenSock);
            return signInWithCode(subCode, codeVerifier, redirectUri, err);
        }

        if (listenSock.valid()) {
            net::Socket readArr[1] = {listenSock};
            const int ready = net::pollSockets(readArr, 1, nullptr, 0, 100);
            if (ready > 0) {
                net::Socket client = net::acceptSocket(listenSock);
                if (client.valid()) {
                    net::setNonBlocking(client, false);
                    net::setRecvTimeout(client, 1000);
                    char buf[8192];
                    std::string reqData;
                    for (int chunk = 0; chunk < 4; ++chunk) {
                        const ssize_t n = net::recvSocket(client, buf, sizeof(buf));
                        if (n <= 0) break;
                        reqData.append(buf, static_cast<size_t>(n));
                        if (reqData.find("\r\n\r\n") != std::string::npos || reqData.size() >= sizeof(buf)) break;
                    }
                    const size_t sp1 = reqData.find(' ');
                    const size_t sp2 = (sp1 != std::string::npos) ? reqData.find(' ', sp1 + 1) : std::string::npos;
                    const std::string target = (sp1 != std::string::npos && sp2 != std::string::npos && sp2 > sp1 + 1)
                                                   ? reqData.substr(sp1 + 1, sp2 - sp1 - 1)
                                                   : std::string();

                    const std::string cbErr = queryParam(target, "error");
                    const std::string cbCode = queryParam(target, "code");
                    const std::string cbState = queryParam(target, "state");

                    if (!cbErr.empty()) {
                        const std::string desc = queryParam(target, "error_description");
                        sendHttpResponse(client, 200, "OK",
                                         "<html><body><h2>GeForce NOW sign-in cancelled</h2>"
                                         "<p>You can close this window and return to PSBox.</p></body></html>");
                        net::closeSocket(client);
                        net::closeSocket(listenSock);
                        err = desc.empty() ? ("sign-in declined: " + cbErr) : (cbErr + ": " + desc);
                        return false;
                    }

                    if (!cbCode.empty()) {
                        if (cbState != state) {
                            sendHttpResponse(client, 400, "Bad Request",
                                             "<html><body><h2>Invalid OAuth state</h2></body></html>");
                            net::closeSocket(client);
                            continue;
                        }
                        sendHttpResponse(client, 200, "OK",
#if defined(__ANDROID__)
                                         "<html><head>"
                                         "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                                         "<meta http-equiv=\"refresh\" content=\"0;url=psbox://auth-complete\">"
                                         "</head><body style=\"font-family:sans-serif;text-align:center;padding:32px;background:#111;color:#fff\">"
                                         "<h2>GeForce NOW sign-in complete</h2>"
                                         "<p>Returning to PSBox...</p>"
                                         "<p><a href=\"psbox://auth-complete\" style=\"display:inline-block;padding:14px 28px;"
                                         "background:#107c10;color:#fff;text-decoration:none;border-radius:8px;font-weight:bold\">"
                                         "Return to PSBox</a></p>"
                                         "<script>try{window.location.href='psbox://auth-complete';}catch(e){}</script>"
                                         "</body></html>"
#else
                                         "<html><body><h2>GeForce NOW sign-in complete</h2>"
                                         "<p>You can close this window and return to PSBox.</p></body></html>"
#endif
                        );
                        net::closeSocket(client);
                        net::closeSocket(listenSock);
                        // On Android 15+, background apps have outbound DNS/network blocked by netd
                        // while the browser is in the foreground. Wait for PSBox to return to the
                        // foreground before exchanging the single-use authorization code.
                        if (!platform::isAppInForeground()) {
                            XC_LOGI("gfn auth: loopback callback received in background; waiting for foreground before token exchange");
                            const uint64_t fgDeadline = platform::nowMs() + 120000;
                            while (!platform::isAppInForeground() && platform::nowMs() < fgDeadline) {
                                if (cancel && cancel->load()) {
                                    err = "sign-in cancelled";
                                    return false;
                                }
                                platform::sleepMs(100);
                            }
                            if (platform::isAppInForeground()) {
                                platform::sleepMs(250);  // allow netd BPF chain to unblock UID
                            }
                        }
                        return signInWithCode(cbCode, codeVerifier, redirectUri, err, cancel);
                    }

                    sendHttpResponse(client, 404, "Not Found",
                                     "<html><body><p>Waiting for OAuth callback.</p></body></html>");
                    net::closeSocket(client);
                }
            }
        } else {
            platform::sleepMs(100);
        }
    }

    net::closeSocket(listenSock);
    err = "GeForce NOW sign-in timed out";
    return false;
}

bool GfnAuthManager::exchangeTokenForm(const std::vector<std::pair<std::string, std::string>>& fields,
                                       std::string& err, bool preserveRefreshIfOmitted, std::string* oauthErrorOut,
                                       const std::atomic<bool>* cancel, bool retryTransient) {
    err.clear();
    lastStatus_ = 0;
    lastAuthRejected_ = false;

    std::vector<std::pair<std::string, std::string>> reqFields = fields;
    const bool hasClientId = std::any_of(reqFields.begin(), reqFields.end(), [](const auto& kv) {
        return kv.first == "client_id";
    });
    const std::string preservedClientId = effectiveClientId();
    if (!hasClientId && !preservedClientId.empty()) {
        reqFields.emplace_back("client_id", preservedClientId);
    }

    net::Request req;
    req.method = "POST";
    req.url = endpoints_.tokenUrl;
    req.headers = {
        {"Content-Type", "application/x-www-form-urlencoded"},
        {"Accept", "application/json"},
    };
    req.headers.emplace_back("Origin", "https://play.geforcenow.com");
    req.headers.emplace_back("Referer", "https://play.geforcenow.com/");
    req.body = net::formEncode(reqFields);

    static constexpr uint32_t kRetryDelaysMs[] = {350, 700, 1200, 2000, 3000};
    const int maxAttempts = retryTransient ? 6 : 1;
    net::Response r;
    for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
        if (retryTransient && !platform::isAppInForeground()) {
            XC_LOGI("gfn auth: waiting for foreground before token exchange attempt %d/%d", attempt, maxAttempts);
            const uint64_t fgWaitEnd = platform::nowMs() + 60000;
            while (!platform::isAppInForeground() && platform::nowMs() < fgWaitEnd) {
                if (cancel && cancel->load()) {
                    err = "sign-in cancelled";
                    return false;
                }
                platform::sleepMs(100);
            }
            if (platform::isAppInForeground()) platform::sleepMs(250);
        }

        r = net::perform(req);
        lastStatus_ = r.status;
        const bool transient = (r.status == 0 || r.status == 408 || r.status == 429 || r.status >= 500);
        if (!transient || attempt == maxAttempts) break;
        if (cancel && cancel->load()) {
            err = "sign-in cancelled";
            return false;
        }
        XC_LOGW("gfn auth: token exchange transient failure (%s), retrying (%d/%d)",
                describeHttpError(r).c_str(), attempt + 1, maxAttempts);
        const uint32_t delayMs = kRetryDelaysMs[std::min(attempt - 1, 4)];
        const uint64_t waitEnd = platform::nowMs() + delayMs;
        while (platform::nowMs() < waitEnd) {
            if (cancel && cancel->load()) {
                err = "sign-in cancelled";
                return false;
            }
            platform::sleepMs(50);
        }
    }

    auto j = json::parse(r.body);
    const std::string oauthError = (j && j->isObject()) ? (*j)["error"].str() : std::string();

    if (oauthErrorOut) *oauthErrorOut = oauthError;
    if (r.status == 401 || (r.status == 400 && (oauthError == "invalid_grant" || oauthError == "unauthorized_client"))) {
        lastAuthRejected_ = true;
    }

    if (!r.ok() || !j || !j->isObject()) {
        err = "GFN token exchange failed: " + describeHttpError(r);
        return false;
    }

    const std::string accessToken = (*j)["access_token"].str();
    if (accessToken.empty()) {
        err = "GFN token response missing access_token";
        return false;
    }

    const std::string refreshToken = (*j)["refresh_token"].str();
    const std::string idToken = (*j)["id_token"].str();
    const int64_t expiresIn = (*j)["expires_in"].asInt(3600);

    if (!preserveRefreshIfOmitted) {
        profile_ = GfnProfile{};
        profile_.clientId = endpoints_.clientId;
    } else if (profile_.clientId.empty()) {
        profile_.clientId = preservedClientId;
    }
    profile_.accessToken = accessToken;
    if (!refreshToken.empty()) profile_.refreshToken = refreshToken;
    if (!idToken.empty() || !preserveRefreshIfOmitted) {
        profile_.idToken = idToken;
        if (!idToken.empty()) {
            const std::string prov = tryDecodeJwtProviderName(idToken);
            if (!prov.empty()) profile_.providerName = prov;
        } else if (!preserveRefreshIfOmitted) {
            profile_.providerName.clear();
        }
    }
    if (auto clientToken = (*j)["client_token"].str(); !clientToken.empty()) profile_.clientToken = clientToken;
    profile_.expiresAt = gfnUnixNow() + (expiresIn > 0 ? expiresIn : 3600);

    if (auto uid = (*j)["sub"].str((*j)["user_id"].str()); !uid.empty()) {
        profile_.userId = uid;
    }
    if (profile_.streamingBaseUrl.empty()) {
        profile_.streamingBaseUrl = endpoints_.cloudMatchBase;
    }
    return true;
}

bool GfnAuthManager::signInWithCode(const std::string& authCode, const std::string& codeVerifier,
                                    const std::string& redirectUri, std::string& err,
                                    const std::atomic<bool>* cancel) {
    if (authCode.empty()) {
        err = "authorization code is empty";
        return false;
    }

    std::vector<std::pair<std::string, std::string>> fields = {
        {"grant_type", "authorization_code"},
        {"client_id", endpoints_.clientId},
        {"code", authCode},
        {"redirect_uri", redirectUri.empty() ? endpoints_.consoleRedirectUri : redirectUri},
    };
    if (!codeVerifier.empty()) {
        fields.emplace_back("code_verifier", codeVerifier);
    }

    if (!exchangeTokenForm(fields, err, false, nullptr, cancel, true)) {
        return false;
    }

    const int tokenStatus = lastStatus_;
    const bool tokenRejected = lastAuthRejected_;
    std::string entErr;
    if (!fetchEntitlements(entErr)) {
        XC_LOGW("gfn auth: entitlements fetch after code exchange failed: %s", entErr.c_str());
        lastStatus_ = tokenStatus;
        lastAuthRejected_ = tokenRejected;
        if (profile_.tier == provider::GfnTier::Unknown) profile_.tier = provider::GfnTier::Free;
        if (profile_.subscriptionName.empty()) profile_.subscriptionName = tierDefaultName(profile_.tier);
        profile_.maxSessionSeconds = provider::policyForTier(profile_.tier).maxSessionSeconds;
    }

    signedIn_ = true;
    save();
    return true;
}

bool GfnAuthManager::signInWithTokens(const std::string& accessToken, const std::string& refreshToken,
                                      std::string& err) {
    if (accessToken.empty() && refreshToken.empty()) {
        err = "GeForce NOW access_token or refresh_token required";
        return false;
    }

    lastStatus_ = 0;
    lastAuthRejected_ = false;

    if (accessToken.empty()) {
        profile_.refreshToken = refreshToken;
        return ensureFresh(err, true);
    }

    const int64_t now = gfnUnixNow();
    const int64_t jwtExp = tryDecodeJwtExp(accessToken);
    const int64_t resolvedExp = jwtExp > 0 ? jwtExp : (now + 3600);
    if (refreshToken.empty() && resolvedExp > 0 && resolvedExp <= now) {
        lastAuthRejected_ = true;
        err = "GFN access token is expired and no refresh token was provided";
        return false;
    }

    profile_.accessToken = accessToken;
    if (!refreshToken.empty()) profile_.refreshToken = refreshToken;
    if (profile_.clientId.empty()) profile_.clientId = endpoints_.clientId;
    profile_.expiresAt = resolvedExp;
    if (profile_.streamingBaseUrl.empty()) profile_.streamingBaseUrl = endpoints_.cloudMatchBase;

    std::string entErr;
    if (!fetchEntitlements(entErr)) {
        XC_LOGW("gfn auth: entitlements fetch after token import failed: %s", entErr.c_str());
        if (lastAuthRejected_) {
            signedIn_ = false;
            err = entErr;
            return false;
        }
        lastStatus_ = 200;
        lastAuthRejected_ = false;
        if (profile_.tier == provider::GfnTier::Unknown) profile_.tier = provider::GfnTier::Free;
        if (profile_.subscriptionName.empty()) profile_.subscriptionName = tierDefaultName(profile_.tier);
        profile_.maxSessionSeconds = provider::policyForTier(profile_.tier).maxSessionSeconds;
    }

    signedIn_ = true;
    save();
    return true;
}

// The device grant may return no refresh_token. In that case NVIDIA
// offers a client token that can be exchanged only with the account subject.
bool GfnAuthManager::acquireClientToken() {
    if (profile_.accessToken.empty() || profile_.userId.empty() || profile_.deviceId.empty() ||
        endpoints_.clientTokenUrl.empty()) return false;
    net::Request req;
    req.url = endpoints_.clientTokenUrl;
    req.timeoutMs = 5000;
    req.headers = {{"Authorization", "Bearer " + profile_.accessToken}, {"Accept", "application/json"},
                   {"Origin", "https://play.geforcenow.com"}, {"Referer", "https://play.geforcenow.com/"}};
    const std::string cid = effectiveClientId();
    if (!cid.empty()) req.headers.emplace_back("nv-client-id", cid);
    auto response = net::perform(req);
    if (!response.ok()) return false;
    auto data = json::parse(response.body);
    if (!data || (*data)["client_token"].str().empty()) return false;
    profile_.clientToken = (*data)["client_token"].str();
    return true;
}

bool GfnAuthManager::ensureFresh(std::string& err, bool forceRefresh) {
    lastStatus_ = 0;
    lastAuthRejected_ = false;

    if (!hasStoredAccount()) {
        err = "not signed in to GeForce NOW";
        signedIn_ = false;
        return false;
    }

    const int64_t now = gfnUnixNow();
    const std::string clientId = effectiveClientId();
    const bool due = forceRefresh || profile_.accessToken.empty() ||
                     (profile_.expiresAt > 0 && profile_.expiresAt - now <= kGfnRefreshMarginSec);
    if (profile_.clientToken.empty() && profile_.refreshToken.empty() && hasValidToken(now) && acquireClientToken())
        save();
    if (!due) {
        signedIn_ = true;
        return true;
    }

    if (!profile_.clientToken.empty() && !profile_.userId.empty()) {
        if (exchangeTokenForm({{"grant_type", "urn:ietf:params:oauth:grant-type:client_token"},
                               {"client_token", profile_.clientToken}, {"client_id", clientId},
                               {"sub", profile_.userId}}, err, true)) {
            acquireClientToken();
            signedIn_ = true;
            save();
            return true;
        }
        if (profile_.refreshToken.empty()) {
            if (!forceRefresh && !lastAuthRejected_ && (hasValidToken(now) || hasValidIdToken(now))) {
                signedIn_ = true;
                err.clear();
                return true;
            }
            if (lastAuthRejected_ && !hasValidIdToken(now)) signedIn_ = false;
            return false;
        }
    }
    if (profile_.refreshToken.empty()) {
        if (!forceRefresh && (hasValidToken(now) || hasValidIdToken(now))) {
            signedIn_ = true;
            err.clear();
            return true;
        }
        if (hasValidIdToken(now)) {
            // Unexpired idToken remains valid for streaming/ALS even when forceRefresh cannot renew without refreshToken.
            signedIn_ = true;
            err = "GeForce NOW refresh token unavailable";
            return false;
        }
        lastAuthRejected_ = true;
        signedIn_ = false;
        err = "GeForce NOW session expired and no refresh token is available";
        return false;
    }

    std::vector<std::pair<std::string, std::string>> fields = {
        {"grant_type", "refresh_token"},
        {"client_id", clientId},
        {"refresh_token", profile_.refreshToken},
        {"scope", endpoints_.scopes},
    };
    if (!exchangeTokenForm(fields, err, true)) {
        if (lastAuthRejected_) {
            signedIn_ = false;
        }
        return false;
    }

    signedIn_ = true;
    save();
    return true;
}

// NVIDIA userinfo is the identity endpoint. The regional membership
// service is authoritative for the plan. Retain the cached tier on outage.
bool GfnAuthManager::refreshMembership(const std::string& vpcId) {
    if (profile_.streamingToken().empty() || profile_.userId.empty() ||
        vpcId.empty() || endpoints_.subscriptionUrl.empty()) return false;
    net::Request request;
    request.url = endpoints_.subscriptionUrl + "?serviceName=gfn_pc&languageCode=en_US&vpcId=" +
                  net::urlEncode(vpcId) + "&userId=" + net::urlEncode(profile_.userId);
    request.headers = {{"Authorization", endpoints_.authScheme + " " + profile_.streamingToken()},
                       {"nv-client-id", "ec7e38d4-03af-4b58-b131-cfb0495903ab"},
                       {"nv-client-type", "NATIVE"}, {"nv-client-streamer", "NVIDIA-CLASSIC"},
                       {"nv-device-type", "DESKTOP"}, {"nv-client-version", "2.0.87.131"}};
    request.timeoutMs = 5000;
    const auto response = net::perform(request);
    if (!response.ok()) return false;
    auto data = json::parse(response.body);
    if (!data) return false;
    std::string label;
    auto tier = parseTierString((*data)["membershipTier"].str((*data)["type"].str()), label);
    if (tier == provider::GfnTier::Unknown) return false;
    if (profile_.tier != tier || profile_.subscriptionName != label) {
        profile_.tier = tier;
        profile_.subscriptionName = label;
        profile_.maxSessionSeconds = provider::policyForTier(tier).maxSessionSeconds;
        return save();
    }
    return true;
}

void GfnAuthManager::setStreamingBaseUrl(std::string baseUrl) {
    while (!baseUrl.empty() && baseUrl.back() == '/') baseUrl.pop_back();
    if (baseUrl.empty() || profile_.streamingBaseUrl == baseUrl) return;
    profile_.streamingBaseUrl = std::move(baseUrl);
    if (hasStoredAccount()) save();
}

void GfnAuthManager::setVpcId(std::string vpcId) {
    if (vpcId.empty() || profile_.vpcId == vpcId) return;
    profile_.vpcId = std::move(vpcId);
    if (hasStoredAccount()) save();
}

void GfnAuthManager::setLinkedStores(std::vector<std::string> stores) {
    if (profile_.linkedStores == stores) return;
    profile_.linkedStores = std::move(stores);
    save();
}

void GfnAuthManager::setLinkedStoreDetails(std::vector<provider::GfnLinkedStoreInfo> details) {
    std::vector<std::string> linked;
    for (const auto& d : details) {
        if (d.linked && !d.store.empty() &&
            std::find(linked.begin(), linked.end(), d.store) == linked.end()) {
            linked.push_back(d.store);
        }
    }
    if (profile_.linkedStoreDetails == details && profile_.linkedStores == linked) return;
    profile_.linkedStoreDetails = std::move(details);
    profile_.linkedStores = std::move(linked);
    save();
}

bool GfnAuthManager::fetchEntitlements(std::string& err) {
    lastStatus_ = 0;
    lastAuthRejected_ = false;

    if (profile_.accessToken.empty()) {
        err = "no GeForce NOW access token";
        return false;
    }

    net::Request req;
    req.method = "GET";
    req.url = endpoints_.userInfoUrl;
    req.headers = {
        {"Authorization", "Bearer " + profile_.accessToken},
        {"Origin", "https://nvfile"},
        {"Accept", "application/json"},
    };

    const net::Response r = net::perform(req);
    lastStatus_ = r.status;
    if (r.status == 401) {
        lastAuthRejected_ = true;
        err = "GFN entitlements rejected: HTTP 401";
        return false;
    }
    auto j = json::parse(r.body);
    if (!r.ok() || !j || !j->isObject()) {
        err = "GFN entitlements request failed: " + describeHttpError(r);
        return false;
    }

    const auto& root = *j;
    const auto& userObj = root["user"];
    const auto& subObj = root["subscription"];

    if (auto uid = root["sub"].str(root["userId"].str(root["id"].str(userObj["id"].str()))); !uid.empty()) {
        profile_.userId = uid;
    }
    if (auto name = root["displayName"].str(root["preferred_username"].str(
            root["name"].str(root["username"].str(userObj["displayName"].str()))));
        !name.empty()) {
        profile_.displayName = name.find('@') == std::string::npos ? name : std::string{};
    }
    if (auto vpc = root["vpcId"].str(root["vpc"]["id"].str(root["streaming"]["vpcId"].str())); !vpc.empty()) {
        profile_.vpcId = vpc;
    }
    if (auto base = root["streamingBaseUrl"].str(
            root["streaming"]["baseUrl"].str(root["endpoints"]["cloudMatch"].str()));
        !base.empty()) {
        profile_.streamingBaseUrl = base;
    } else if (profile_.streamingBaseUrl.empty()) {
        profile_.streamingBaseUrl = endpoints_.cloudMatchBase;
    }

    if (root["linkedStores"].isArray() || root["stores"].isArray()) {
        const auto& arr = root["linkedStores"].isArray() ? root["linkedStores"].items() : root["stores"].items();
        profile_.linkedStores.clear();
        for (const auto& item : arr) {
            std::string store = item.isObject()
                                    ? item["name"].str(item["platform"].str(item["id"].str()))
                                    : item.str();
            if (!store.empty()) profile_.linkedStores.push_back(store);
        }
    }

    provider::GfnTier bestTier = provider::GfnTier::Unknown;
    std::string bestName;
    auto considerTier = [&](const std::string& candidate) {
        if (candidate.empty()) return;
        std::string parsedName;
        const provider::GfnTier t = parseTierString(candidate, parsedName);
        if (static_cast<int>(t) > static_cast<int>(bestTier)) {
            bestTier = t;
            bestName = parsedName;
        }
    };

    considerTier(root["membershipTier"].str());
    considerTier(root["tier"].str());
    considerTier(root["subscriptionTier"].str());
    considerTier(root["subscriptionName"].str());
    considerTier(root["plan"].str());
    considerTier(subObj["tier"].str());
    considerTier(subObj["name"].str());
    considerTier(subObj["plan"].str());

    for (const auto& ent : root["entitlements"].items()) {
        if (ent.isString()) {
            considerTier(ent.str());
        } else if (ent.isObject()) {
            const std::string status = toUpperAscii(ent["status"].str());
            if (!status.empty() && status != "ACTIVE" && status != "VALID" && status != "ENTITLED") continue;
            considerTier(ent["tier"].str());
            considerTier(ent["name"].str());
            considerTier(ent["type"].str());
            considerTier(ent["productName"].str());
        }
    }

    if (bestTier == provider::GfnTier::Unknown) {
        bestTier = provider::GfnTier::Free;
        bestName = "Free";
    }
    profile_.tier = bestTier;
    profile_.subscriptionName = bestName.empty() ? tierDefaultName(bestTier) : bestName;
    profile_.maxSessionSeconds = provider::policyForTier(bestTier).maxSessionSeconds;
    return true;
}

void GfnAuthManager::signOut() {
    clearPendingSubmission();
    signedIn_ = false;
    lastStatus_ = 0;
    lastAuthRejected_ = false;
    secureZero(profile_.accessToken);
    secureZero(profile_.refreshToken);
    secureZero(profile_.idToken);
    secureZero(profile_.clientToken);
    profile_ = GfnProfile{};
    profile_.streamingBaseUrl = endpoints_.cloudMatchBase;
    std::remove(filePath_.c_str());
}

}  // namespace xc::auth
