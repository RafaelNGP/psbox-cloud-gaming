// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "gfn/store_sync.h"

#include "auth/account_seal.h"
#include "net/http.h"
#include "platform/platform.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace xc::gfn {

namespace {

// Public Epic Games OAuth client credentials (same public constants used by
// official Epic launchers and open-source launchers such as Legendary/Heroic).
constexpr const char* kEpicOAuthBase = "https://account-public-service-prod03.ol.epicgames.com/account/api";
constexpr const char* kEpicLibraryServiceBase = "https://library-service.live.use1a.on.epicgames.com/library/api/public/items";
constexpr const char* kEpicUserAgent = "UELauncher/14.0.8-22004686+++Portal+Release-Live Windows/10.0.19041.1.256.64bit";

constexpr const char* kEpicSwitchClientId = "98f7e42c2e3a4f86a74eb43fbb41ed39";
constexpr const char* kEpicSwitchClientSecret = "0a2449a2-001a-451e-afec-3e812901c4d7";
constexpr const char* kEpicIosClientId = "3446cd72694c4a4485d81b77adbb2141";
constexpr const char* kEpicIosClientSecret = "9209d4a5e25a457fb9b07489d313b41a";
constexpr const char* kEpicLauncherClientId = "34a02cf8f4414e29b15921876da36f9a";
constexpr const char* kEpicLauncherClientSecret = "daafbccc737745039dffe53d94fc76cf";

// Public GOG Galaxy OAuth client credentials.
constexpr const char* kGogClientId = "46899977096215655";
constexpr const char* kGogClientSecret = "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9";
constexpr const char* kGogAuthBase = "https://auth.gog.com";
constexpr const char* kGogEmbedBase = "https://embed.gog.com";
constexpr const char* kGogApiBase = "https://api.gog.com";

// Public free-giveaway endpoints.
constexpr const char* kEpicFreePromotionsUrl =
    "https://store-site-backend-static-ipv4.ak.epicgames.com/freeGamesPromotions?locale=en-US&country=US&allowCountries=US";
constexpr const char* kSteamFreeSpecialsUrl =
    "https://store.steampowered.com/search/results/?query&maxprice=free&specials=1&json=1";
constexpr const char* kGogFreeCatalogUrl =
    "https://catalog.gog.com/v1/catalog?limit=20&price=between:0,0&discounted=true&productType=in:game,pack&locale=en-US";

constexpr const char* kBrowserUserAgent =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

std::string toLowerAsciiLocal(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::string toUpperAsciiLocal(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::toupper(c)));
    return out;
}

std::string base64Encode(const std::string& input) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((input.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 2 < input.size()) {
        const uint32_t v = (static_cast<uint32_t>(static_cast<unsigned char>(input[i])) << 16) |
                           (static_cast<uint32_t>(static_cast<unsigned char>(input[i + 1])) << 8) |
                           static_cast<uint32_t>(static_cast<unsigned char>(input[i + 2]));
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back(kTable[v & 0x3F]);
        i += 3;
    }
    if (i < input.size()) {
        uint32_t v = static_cast<uint32_t>(static_cast<unsigned char>(input[i])) << 16;
        if (i + 1 < input.size()) {
            v |= static_cast<uint32_t>(static_cast<unsigned char>(input[i + 1])) << 8;
        }
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < input.size()) ? kTable[(v >> 6) & 0x3F] : '=');
        out.push_back('=');
    }
    return out;
}

std::string basicAuthHeader(const char* clientId, const char* clientSecret) {
    return "Basic " + base64Encode(std::string(clientId) + ":" + std::string(clientSecret));
}

std::string trimSlug(std::string_view raw) {
    size_t end = raw.size();
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '?' || raw[i] == '#' || raw[i] == '/') {
            end = i;
            break;
        }
    }
    std::string out = toLowerAsciiLocal(raw.substr(0, end));
    // Normalize underscores/hyphens consistently for cross-URL slug comparisons.
    for (char& c : out) {
        if (c == '_') c = '-';
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    while (!out.empty() && out.front() == '-') out.erase(out.begin());
    return out;
}

std::string describeHttp(const net::Response& resp) {
    if (resp.status > 0) return "HTTP " + std::to_string(resp.status);
    return resp.error.empty() ? "network error" : resp.error;
}

void sleepWithCancel(uint64_t ms, const std::atomic<bool>* cancel) {
    const uint64_t deadline = platform::nowMs() + ms;
    while ((!cancel || !cancel->load()) && platform::nowMs() < deadline) {
        platform::sleepMs(100);
    }
}

void epicKillSession(std::string& token) {
    if (token.empty()) return;
    net::Request req;
    req.method = "DELETE";
    req.url = std::string(kEpicOAuthBase) + "/oauth/sessions/kill/" + net::urlEncode(token);
    req.headers.emplace_back("Authorization", "Bearer " + token);
    req.headers.emplace_back("User-Agent", kEpicUserAgent);
    req.timeoutMs = 5000;
    (void)net::perform(req);
    auth::secureZero(token);
}

bool epicExchangeCode(const std::string& fromToken, std::string& outCode, std::string& err) {
    outCode.clear();
    net::Request req;
    req.method = "GET";
    req.url = std::string(kEpicOAuthBase) + "/oauth/exchange";
    req.headers.emplace_back("Authorization", "Bearer " + fromToken);
    req.headers.emplace_back("User-Agent", kEpicUserAgent);
    req.timeoutMs = 10000;
    const net::Response resp = net::perform(req);
    if (!resp.ok()) {
        err = "Epic exchange failed: " + describeHttp(resp);
        return false;
    }
    auto j = json::parse(resp.body);
    if (!j || !j->isObject()) {
        err = "Epic exchange returned invalid JSON";
        return false;
    }
    outCode = (*j)["code"].str();
    if (outCode.empty()) {
        err = "Epic exchange missing code";
        return false;
    }
    return true;
}

bool epicTokenFromExchange(const std::string& exchangeCode,
                           const char* clientId,
                           const char* clientSecret,
                           std::string& outAccessToken,
                           std::string& outRefreshToken,
                           std::string& err) {
    outAccessToken.clear();
    outRefreshToken.clear();
    net::Request req;
    req.method = "POST";
    req.url = std::string(kEpicOAuthBase) + "/oauth/token";
    req.headers.emplace_back("Authorization", basicAuthHeader(clientId, clientSecret));
    req.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
    req.headers.emplace_back("User-Agent", kEpicUserAgent);
    req.body = "grant_type=exchange_code&exchange_code=" + net::urlEncode(exchangeCode);
    req.timeoutMs = 10000;
    const net::Response resp = net::perform(req);
    if (!resp.ok()) {
        err = "Epic token exchange failed: " + describeHttp(resp);
        return false;
    }
    auto j = json::parse(resp.body);
    if (!j || !j->isObject()) {
        err = "Epic token response invalid JSON";
        return false;
    }
    outAccessToken = (*j)["access_token"].str();
    outRefreshToken = (*j)["refresh_token"].str();
    if (outAccessToken.empty()) {
        err = "Epic token response missing access_token";
        return false;
    }
    return true;
}

bool epicFetchAllLibraryPages(const std::string& launcherToken,
                              std::vector<StoreOwnedEntry>& outEntries,
                              std::string& err,
                              const std::atomic<bool>* cancel) {
    outEntries.clear();
    std::set<std::string> seenNamespaces;
    std::set<std::string> seenCursors;
    std::string cursor;
    for (int page = 0; page < 30; ++page) {
        if (cancel && cancel->load()) {
            err = "Epic sync cancelled";
            return false;
        }
        std::string url = std::string(kEpicLibraryServiceBase) + "?includeMetadata=true";
        if (!cursor.empty()) url += "&cursor=" + net::urlEncode(cursor);
        net::Request req;
        req.method = "GET";
        req.url = url;
        req.headers.emplace_back("Authorization", "Bearer " + launcherToken);
        req.headers.emplace_back("User-Agent", kEpicUserAgent);
        req.timeoutMs = 12000;
        const net::Response resp = net::perform(req);
        if (!resp.ok()) {
            err = "Epic library fetch failed: " + describeHttp(resp);
            return false;
        }
        std::string nextCursor;
        if (!parseEpicLibraryPage(resp.body, outEntries, nextCursor, &seenNamespaces)) {
            err = "Epic library returned invalid JSON";
            return false;
        }
        if (nextCursor.empty() || !seenCursors.insert(nextCursor).second) break;
        cursor = std::move(nextCursor);
    }
    return true;
}

bool variantMatchesStoreKey(const std::string& appStore, const std::string& storeKey) {
    return normalizeStoreKey(appStore) == storeKey;
}

}  // namespace

void EpicSyncCreds::wipe() {
    auth::secureZero(deviceId);
    auth::secureZero(secret);
    auth::secureZero(refreshToken);
    accountId.clear();
    displayName.clear();
    lastSyncMs = 0;
}

void GogSyncCreds::wipe() {
    auth::secureZero(refreshToken);
    userId.clear();
    lastSyncMs = 0;
}

std::string normalizeStoreKey(std::string_view raw) {
    std::string u = toUpperAsciiLocal(raw);
    if (u == "EPIC" || u == "EGS" || u.find("EPIC") != std::string::npos) return "EPIC";
    if (u == "STEAM" || u.find("STEAM") != std::string::npos) return "STEAM";
    if (u == "GOG" || u == "GOG_COM") return "GOG";
    if (u == "UBISOFT" || u == "UPLAY" || u == "UBISOFT_CONNECT" || u.find("UBISOFT") != std::string::npos) return "UPLAY";
    if (u == "XBOX" || u == "MS_STORE" || u == "MICROSOFT" || u == "MICROSOFT_STORE" ||
        u == "GAME_PASS" || u.find("XBOX") != std::string::npos) return "XBOX";
    if (u == "EA" || u == "EA_APP" || u == "ORIGIN" || u.find("ELECTRONIC") != std::string::npos) return "EA";
    if (u == "BATTLENET" || u == "BATTLE.NET" || u == "BNET" || u == "BLIZZARD") return "BATTLENET";
    if (u == "GAIJIN") return "GAIJIN";
    return u;
}

std::string normalizeTitleForMatch(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool lastSpace = true;
    for (size_t i = 0; i < raw.size();) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        // Strip UTF-8 ® (C2 AE), © (C2 A9), ™ (E2 84 A2)
        if (c == 0xC2 && i + 1 < raw.size()) {
            const unsigned char c2 = static_cast<unsigned char>(raw[i + 1]);
            if (c2 == 0xAE || c2 == 0xA9) {
                i += 2;
                continue;
            }
        }
        if (c == 0xE2 && i + 2 < raw.size() &&
            static_cast<unsigned char>(raw[i + 1]) == 0x84 &&
            static_cast<unsigned char>(raw[i + 2]) == 0xA2) {
            i += 3;
            continue;
        }
        ++i;
        if (c < 0x80 && std::isalnum(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
            lastSpace = false;
        } else if (!lastSpace) {
            out.push_back(' ');
            lastSpace = true;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string extractSteamAppIdFromUrl(const std::string& url) {
    const std::string low = toLowerAsciiLocal(url);
    const size_t pos = low.find("/app/");
    if (pos == std::string::npos) return {};
    size_t i = pos + 5;
    std::string id;
    while (i < low.size() && std::isdigit(static_cast<unsigned char>(low[i]))) {
        id.push_back(low[i++]);
    }
    return id;
}

std::string extractGogSlugFromUrl(const std::string& url) {
    const std::string low = toLowerAsciiLocal(url);
    const size_t pos = low.find("/game/");
    if (pos == std::string::npos) return {};
    return trimSlug(std::string_view(low).substr(pos + 6));
}

std::string extractEpicSlugFromUrl(const std::string& url) {
    const std::string low = toLowerAsciiLocal(url);
    size_t pos = low.find("/p/");
    size_t offset = 3;
    if (pos == std::string::npos) {
        pos = low.find("/product/");
        offset = 9;
    }
    if (pos == std::string::npos) return {};
    return trimSlug(std::string_view(low).substr(pos + offset));
}

static bool matchesEntryToVariant(const std::string& storeKey,
                                  const GfnGame& g,
                                  const GfnVariant& v,
                                  const std::set<std::string>& ownedAppIds,
                                  const std::set<std::string>& ownedSlugs,
                                  const std::set<std::string>& ownedTitles) {
    if (!variantMatchesStoreKey(v.appStore, storeKey)) return false;
    if (storeKey == "STEAM" && !ownedAppIds.empty()) {
        const std::string sid = extractSteamAppIdFromUrl(v.storeUrl);
        if (!sid.empty() && ownedAppIds.count(sid) > 0) return true;
    }
    if (storeKey == "GOG" && !ownedSlugs.empty()) {
        const std::string gs = extractGogSlugFromUrl(v.storeUrl);
        if (!gs.empty() && ownedSlugs.count(gs) > 0) return true;
    }
    if (storeKey == "EPIC" && !ownedSlugs.empty()) {
        const std::string es = extractEpicSlugFromUrl(v.storeUrl);
        if (!es.empty() && ownedSlugs.count(es) > 0) return true;
    }
    if (!ownedTitles.empty()) {
        const std::string norm = normalizeTitleForMatch(g.title);
        if (!norm.empty() && ownedTitles.count(norm) > 0) return true;
    }
    return false;
}

std::set<std::string> matchOwnedGamesToGfn(const std::vector<GfnGame>& catalog,
                                           const std::string& targetStore,
                                           const std::vector<StoreOwnedEntry>& owned) {
    std::set<std::string> result;
    const std::string storeKey = normalizeStoreKey(targetStore);
    if (storeKey.empty() || owned.empty()) return result;

    std::set<std::string> appIds, slugs, titles;
    for (const auto& e : owned) {
        if (!e.storeAppId.empty()) appIds.insert(e.storeAppId);
        if (!e.slug.empty()) slugs.insert(trimSlug(e.slug));
        std::string nt = normalizeTitleForMatch(e.title);
        if (!nt.empty()) titles.insert(std::move(nt));
    }

    for (const auto& g : catalog) {
        if (g.cmsId.empty()) continue;
        for (const auto& v : g.variants) {
            if (matchesEntryToVariant(storeKey, g, v, appIds, slugs, titles)) {
                result.insert(g.cmsId);
                break;
            }
        }
    }
    return result;
}

std::vector<GfnFreeThisWeekEntry> matchFreeGiveawaysToGfn(const std::vector<GfnGame>& catalog,
                                                          const std::vector<FreeGiveawayItem>& giveaways) {
    std::vector<GfnFreeThisWeekEntry> out;
    std::set<std::string> seenCms;
    for (const auto& item : giveaways) {
        const std::string storeKey = normalizeStoreKey(item.store);
        if (storeKey.empty()) continue;
        std::set<std::string> appIds, slugs, titles;
        if (!item.storeAppId.empty()) appIds.insert(item.storeAppId);
        if (!item.slug.empty()) slugs.insert(trimSlug(item.slug));
        std::string nt = normalizeTitleForMatch(item.title);
        if (!nt.empty()) titles.insert(std::move(nt));

        for (const auto& g : catalog) {
            if (g.cmsId.empty() || seenCms.count(g.cmsId) > 0) continue;
            for (const auto& v : g.variants) {
                if (matchesEntryToVariant(storeKey, g, v, appIds, slugs, titles)) {
                    seenCms.insert(g.cmsId);
                    GfnFreeThisWeekEntry e;
                    e.cmsId = g.cmsId;
                    e.store = storeKey;
                    e.variantAppId = v.appId;
                    e.claimUrl = item.claimUrl;
                    out.push_back(std::move(e));
                    break;
                }
            }
        }
    }
    return out;
}

bool parseEpicLibraryPage(const std::string& responseBody,
                          std::vector<StoreOwnedEntry>& outEntries,
                          std::string& outNextCursor,
                          std::set<std::string>* seenNamespaces) {
    outNextCursor.clear();
    auto j = json::parse(responseBody);
    if (!j || !j->isObject()) return false;
    const auto& recs = (*j)["records"];
    if (recs.isArray()) {
        for (const auto& r : recs.items()) {
            if (!r.isObject()) continue;
            const std::string ns = r["namespace"].str();
            if (ns.empty() || ns == "ue") continue;
            if (seenNamespaces && !seenNamespaces->insert(ns).second) continue;
            std::string title = r["sandboxName"].str();
            if (title.empty()) title = r["appName"].str();
            if (title.empty()) continue;
            StoreOwnedEntry entry;
            entry.title = std::move(title);
            entry.storeAppId = ns;
            outEntries.push_back(std::move(entry));
        }
    }
    if (j->has("responseMetadata") && (*j)["responseMetadata"].isObject()) {
        outNextCursor = (*j)["responseMetadata"]["nextCursor"].str();
    }
    return true;
}

bool authenticateEpicDeviceCode(bool allowOpenBrowser,
                                const std::function<void(const GfnAlsChallenge&)>& onChallenge,
                                const std::function<bool(const std::string& url)>& openUrl,
                                EpicSyncCreds& outCreds,
                                std::vector<StoreOwnedEntry>& outOwned,
                                std::string& err,
                                const std::atomic<bool>* cancel,
                                uint64_t maxWaitMs) {
    err.clear();
    outCreds.wipe();
    outOwned.clear();

    // 1. Client credentials for Switch client
    net::Request ccReq;
    ccReq.method = "POST";
    ccReq.url = std::string(kEpicOAuthBase) + "/oauth/token";
    ccReq.headers.emplace_back("Authorization", basicAuthHeader(kEpicSwitchClientId, kEpicSwitchClientSecret));
    ccReq.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
    ccReq.headers.emplace_back("User-Agent", kEpicUserAgent);
    ccReq.body = "grant_type=client_credentials";
    ccReq.timeoutMs = 10000;
    const net::Response ccResp = net::perform(ccReq);
    if (!ccResp.ok()) {
        err = "Epic client auth failed: " + describeHttp(ccResp);
        return false;
    }
    auto ccJson = json::parse(ccResp.body);
    std::string clientTok = (ccJson && ccJson->isObject()) ? (*ccJson)["access_token"].str() : std::string();
    if (clientTok.empty()) {
        err = "Epic client auth missing token";
        return false;
    }

    // 2. Device authorization
    net::Request daReq;
    daReq.method = "POST";
    daReq.url = std::string(kEpicOAuthBase) + "/oauth/deviceAuthorization";
    daReq.headers.emplace_back("Authorization", "Bearer " + clientTok);
    daReq.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
    daReq.headers.emplace_back("User-Agent", kEpicUserAgent);
    daReq.body = "prompt=login";
    daReq.timeoutMs = 10000;
    const net::Response daResp = net::perform(daReq);
    auth::secureZero(clientTok);
    if (!daResp.ok()) {
        err = "Epic device authorization failed: " + describeHttp(daResp);
        return false;
    }
    auto daJson = json::parse(daResp.body);
    if (!daJson || !daJson->isObject()) {
        err = "Epic device authorization returned invalid JSON";
        return false;
    }
    std::string deviceCode = (*daJson)["device_code"].str();
    const std::string userCode = (*daJson)["user_code"].str();
    const std::string verifyUri = (*daJson)["verification_uri"].str("https://www.epicgames.com/activate");
    const std::string verifyComplete = (*daJson)["verification_uri_complete"].str(
        !userCode.empty() ? (verifyUri + "?userCode=" + net::urlEncode(userCode)) : verifyUri);
    int intervalSec = std::max(3, static_cast<int>((*daJson)["interval"].asInt(5)));
    int expiresIn = std::max(60, static_cast<int>((*daJson)["expires_in"].asInt(600)));
    if (deviceCode.empty()) {
        err = "Epic device authorization missing device_code";
        return false;
    }

    GfnAlsChallenge ch;
    ch.alsPlatform = "EPIC";
    ch.store = "epic";
    ch.mode = "device_code";
    ch.userCode = userCode;
    ch.verificationUri = verifyUri;
    ch.verificationUriComplete = verifyComplete;
    ch.loginUrl = verifyComplete;
    ch.interval = intervalSec;
    ch.expiresIn = expiresIn;
    if (onChallenge) onChallenge(ch);
    if (allowOpenBrowser && openUrl) (void)openUrl(verifyComplete);

    // 3. Poll for approval
    const uint64_t deadline = platform::nowMs() +
                              std::min<uint64_t>(maxWaitMs, static_cast<uint64_t>(expiresIn) * 1000u);
    std::string switchTok;
    while (platform::nowMs() < deadline) {
        sleepWithCancel(static_cast<uint64_t>(intervalSec) * 1000u, cancel);
        if (cancel && cancel->load()) {
            auth::secureZero(deviceCode);
            err = "Epic sync cancelled";
            return false;
        }
        net::Request pollReq;
        pollReq.method = "POST";
        pollReq.url = std::string(kEpicOAuthBase) + "/oauth/token";
        pollReq.headers.emplace_back("Authorization", basicAuthHeader(kEpicSwitchClientId, kEpicSwitchClientSecret));
        pollReq.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
        pollReq.headers.emplace_back("User-Agent", kEpicUserAgent);
        pollReq.body = "grant_type=device_code&device_code=" + net::urlEncode(deviceCode);
        pollReq.timeoutMs = 10000;
        const net::Response pollResp = net::perform(pollReq);
        auto pj = json::parse(pollResp.body);
        if (pollResp.ok() && pj && pj->isObject() && !(*pj)["access_token"].str().empty()) {
            switchTok = (*pj)["access_token"].str();
            outCreds.accountId = (*pj)["account_id"].str();
            outCreds.displayName = (*pj)["displayName"].str();
            break;
        }
        const std::string ec = (pj && pj->isObject()) ? toLowerAsciiLocal((*pj)["errorCode"].str()) : std::string();
        if (ec.find("authorization_pending") != std::string::npos) continue;
        if (ec.find("slow_down") != std::string::npos) {
            intervalSec = std::min(15, intervalSec + 2);
            continue;
        }
        if (pollResp.status == 0) continue; // transient network drop
        auth::secureZero(deviceCode);
        err = "Epic sign-in failed: " + describeHttp(pollResp);
        return false;
    }
    auth::secureZero(deviceCode);
    if (switchTok.empty()) {
        err = "Epic sign-in timed out";
        return false;
    }

    // 4. Best-effort: create permanent device_auth via iOS client so user never logs in again.
    if (!outCreds.accountId.empty()) {
        std::string iosExCode, iosErr;
        if (epicExchangeCode(switchTok, iosExCode, iosErr)) {
            std::string iosTok, iosRefresh;
            if (epicTokenFromExchange(iosExCode, kEpicIosClientId, kEpicIosClientSecret, iosTok, iosRefresh, iosErr)) {
                net::Request daCreate;
                daCreate.method = "POST";
                daCreate.url = std::string(kEpicOAuthBase) + "/public/account/" +
                               net::urlEncode(outCreds.accountId) + "/deviceAuth";
                daCreate.headers.emplace_back("Authorization", "Bearer " + iosTok);
                daCreate.headers.emplace_back("Content-Type", "application/json");
                daCreate.headers.emplace_back("User-Agent", kEpicUserAgent);
                daCreate.body = "{}";
                daCreate.timeoutMs = 10000;
                const net::Response dResp = net::perform(daCreate);
                if (dResp.ok()) {
                    if (auto dj = json::parse(dResp.body); dj && dj->isObject()) {
                        outCreds.deviceId = (*dj)["deviceId"].str();
                        outCreds.secret = (*dj)["secret"].str();
                    }
                }
                XC_LOGI("epic sync: deviceAuth create HTTP %d (saved=%d)",
                        dResp.status, !outCreds.deviceId.empty() ? 1 : 0);
                auth::secureZero(iosRefresh);
                epicKillSession(iosTok);
            }
            auth::secureZero(iosExCode);
        }
    }

    // 5. Exchange to Launcher client and fetch full owned library.
    std::string exCode;
    bool ok = epicExchangeCode(switchTok, exCode, err);
    std::string launcherTok, launcherRefresh;
    if (ok) {
        ok = epicTokenFromExchange(exCode, kEpicLauncherClientId, kEpicLauncherClientSecret,
                                   launcherTok, launcherRefresh, err);
        auth::secureZero(exCode);
    }
    if (ok) {
        outCreds.refreshToken = launcherRefresh;
        ok = epicFetchAllLibraryPages(launcherTok, outOwned, err, cancel);
    }
    auth::secureZero(launcherRefresh);
    auth::secureZero(launcherTok);
    epicKillSession(switchTok);

    if (!ok) {
        outCreds.wipe();
        return false;
    }
    outCreds.lastSyncMs = wallClockMs();
    return true;
}

bool syncEpicWithCreds(EpicSyncCreds& creds,
                       std::vector<StoreOwnedEntry>& outOwned,
                       bool& outCredsUpdated,
                       bool& outAuthRejected,
                       std::string& err,
                       const std::atomic<bool>* cancel) {
    outOwned.clear();
    outCredsUpdated = false;
    outAuthRejected = false;
    err.clear();

    if (!creds.hasAnyCredential()) {
        outAuthRejected = true;
        err = "No saved Epic credentials";
        return false;
    }

    std::string launcherTok;
    std::string tempIosTok;

    if (!creds.accountId.empty() && !creds.deviceId.empty() && !creds.secret.empty()) {
        net::Request req;
        req.method = "POST";
        req.url = std::string(kEpicOAuthBase) + "/oauth/token";
        req.headers.emplace_back("Authorization", basicAuthHeader(kEpicIosClientId, kEpicIosClientSecret));
        req.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
        req.headers.emplace_back("User-Agent", kEpicUserAgent);
        req.body = "grant_type=device_auth&account_id=" + net::urlEncode(creds.accountId) +
                   "&device_id=" + net::urlEncode(creds.deviceId) +
                   "&secret=" + net::urlEncode(creds.secret);
        req.timeoutMs = 10000;
        const net::Response resp = net::perform(req);
        if (!resp.ok()) {
            if (resp.status == 400 || resp.status == 401 || resp.status == 403) outAuthRejected = true;
            err = "Epic device_auth failed: " + describeHttp(resp);
            // Fall through only if we have a backup refresh_token.
            if (creds.refreshToken.empty()) return false;
        } else {
            auto j = json::parse(resp.body);
            tempIosTok = (j && j->isObject()) ? (*j)["access_token"].str() : std::string();
            if (!tempIosTok.empty()) {
                outAuthRejected = false;
                std::string exCode;
                std::string newRefresh;
                if (epicExchangeCode(tempIosTok, exCode, err) &&
                    epicTokenFromExchange(exCode, kEpicLauncherClientId, kEpicLauncherClientSecret,
                                          launcherTok, newRefresh, err)) {
                    if (!newRefresh.empty()) {
                        creds.refreshToken = newRefresh;
                        outCredsUpdated = true;
                    }
                    auth::secureZero(newRefresh);
                }
                auth::secureZero(exCode);
            }
        }
    }

    if (launcherTok.empty() && !creds.refreshToken.empty()) {
        net::Request req;
        req.method = "POST";
        req.url = std::string(kEpicOAuthBase) + "/oauth/token";
        req.headers.emplace_back("Authorization", basicAuthHeader(kEpicLauncherClientId, kEpicLauncherClientSecret));
        req.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
        req.headers.emplace_back("User-Agent", kEpicUserAgent);
        req.body = "grant_type=refresh_token&refresh_token=" + net::urlEncode(creds.refreshToken);
        req.timeoutMs = 10000;
        const net::Response resp = net::perform(req);
        if (!resp.ok()) {
            if (resp.status == 400 || resp.status == 401 || resp.status == 403) outAuthRejected = true;
            err = "Epic token refresh failed: " + describeHttp(resp);
            epicKillSession(tempIosTok);
            return false;
        }
        auto j = json::parse(resp.body);
        if (j && j->isObject()) {
            launcherTok = (*j)["access_token"].str();
            const std::string nr = (*j)["refresh_token"].str();
            if (!nr.empty()) {
                creds.refreshToken = nr;
                outCredsUpdated = true;
            }
            outAuthRejected = false;
        }
    }

    if (launcherTok.empty()) {
        epicKillSession(tempIosTok);
        if (err.empty()) err = "Epic authentication failed";
        return false;
    }

    const bool ok = epicFetchAllLibraryPages(launcherTok, outOwned, err, cancel);
    auth::secureZero(launcherTok);
    epicKillSession(tempIosTok);
    if (ok) {
        creds.lastSyncMs = wallClockMs();
        outCredsUpdated = true;
    }
    return ok;
}

bool loadEpicSyncCreds(const std::string& path, EpicSyncCreds& out) {
    out.wipe();
    if (path.empty()) return false;
    std::string raw;
    if (!fs::readFile(path, raw) || raw.empty()) return false;
    std::string plain;
    if (!auth::unsealAccount(raw, plain)) return false;
    auto j = json::parse(plain);
    auth::secureZero(plain);
    if (!j || !j->isObject()) return false;
    out.accountId = (*j)["accountId"].str();
    out.displayName = (*j)["displayName"].str();
    out.deviceId = (*j)["deviceId"].str();
    out.secret = (*j)["secret"].str();
    out.refreshToken = (*j)["refreshToken"].str();
    out.lastSyncMs = static_cast<uint64_t>((*j)["lastSyncMs"].asInt(0));
    return out.hasAnyCredential();
}

bool saveEpicSyncCreds(const std::string& path, const EpicSyncCreds& creds) {
    if (path.empty() || !creds.hasAnyCredential()) return false;
    json::Value v = json::Value::object();
    v.set("accountId", creds.accountId);
    v.set("displayName", creds.displayName);
    v.set("deviceId", creds.deviceId);
    v.set("secret", creds.secret);
    v.set("refreshToken", creds.refreshToken);
    v.set("lastSyncMs", static_cast<int64_t>(creds.lastSyncMs));
    std::string plain = v.dump();
    std::string sealed = auth::sealAccount(plain);
    auth::secureZero(plain);
    if (sealed.empty()) return false;
    return fs::writeFileAtomicPrivate(path, sealed);
}

bool clearEpicSyncCreds(const std::string& path) {
    if (path.empty()) return false;
    return fs::removeFile(path);
}

// --- GOG sync ---------------------------------------------------------------

std::string buildGogAuthUrl(const std::string& redirectUri, const std::string& state) {
    std::string url = std::string(kGogAuthBase) + "/auth?client_id=" + kGogClientId +
                      "&redirect_uri=" + net::urlEncode(redirectUri) +
                      "&response_type=code&layout=client2";
    if (!state.empty()) {
        url += "&state=" + net::urlEncode(state);
    }
    return url;
}

bool exchangeGogCode(const std::string& code,
                     const std::string& redirectUri,
                     GogSyncCreds& outCreds,
                     std::string& outAccessToken,
                     std::string& err) {
    err.clear();
    outCreds.wipe();
    outAccessToken.clear();
    if (code.empty()) {
        err = "Missing GOG authorization code";
        return false;
    }
    net::Request req;
    req.method = "GET";
    req.url = std::string(kGogAuthBase) + "/token?client_id=" + kGogClientId +
              "&client_secret=" + kGogClientSecret +
              "&grant_type=authorization_code&code=" + net::urlEncode(code) +
              "&redirect_uri=" + net::urlEncode(redirectUri);
    req.headers.emplace_back("User-Agent", kBrowserUserAgent);
    req.timeoutMs = 10000;
    const net::Response resp = net::perform(req);
    if (!resp.ok()) {
        err = "GOG token exchange failed: " + describeHttp(resp);
        return false;
    }
    auto j = json::parse(resp.body);
    if (!j || !j->isObject()) {
        err = "GOG token response invalid JSON";
        return false;
    }
    outAccessToken = (*j)["access_token"].str();
    outCreds.refreshToken = (*j)["refresh_token"].str();
    outCreds.userId = (*j)["user_id"].str();
    if (outAccessToken.empty() || outCreds.refreshToken.empty()) {
        auth::secureZero(outAccessToken);
        outCreds.wipe();
        err = "GOG token response missing tokens";
        return false;
    }
    return true;
}

bool refreshGogToken(GogSyncCreds& creds,
                     std::string& outAccessToken,
                     bool& outAuthRejected,
                     std::string& err) {
    err.clear();
    outAccessToken.clear();
    outAuthRejected = false;
    if (!creds.hasAnyCredential()) {
        outAuthRejected = true;
        err = "No saved GOG credentials";
        return false;
    }
    net::Request req;
    req.method = "GET";
    req.url = std::string(kGogAuthBase) + "/token?client_id=" + kGogClientId +
              "&client_secret=" + kGogClientSecret +
              "&grant_type=refresh_token&refresh_token=" + net::urlEncode(creds.refreshToken);
    req.headers.emplace_back("User-Agent", kBrowserUserAgent);
    req.timeoutMs = 10000;
    const net::Response resp = net::perform(req);
    if (!resp.ok()) {
        if (resp.status == 400 || resp.status == 401 || resp.status == 403) outAuthRejected = true;
        err = "GOG token refresh failed: " + describeHttp(resp);
        return false;
    }
    auto j = json::parse(resp.body);
    if (!j || !j->isObject()) {
        err = "GOG refresh response invalid JSON";
        return false;
    }
    outAccessToken = (*j)["access_token"].str();
    const std::string nr = (*j)["refresh_token"].str();
    if (!nr.empty()) creds.refreshToken = nr;
    const std::string uid = (*j)["user_id"].str();
    if (!uid.empty()) creds.userId = uid;
    if (outAccessToken.empty()) {
        err = "GOG refresh response missing access_token";
        return false;
    }
    return true;
}

bool parseGogOwnedIds(const std::string& responseBody, std::vector<std::string>& outIds) {
    outIds.clear();
    auto j = json::parse(responseBody);
    if (!j || !j->isObject() || !(*j)["owned"].isArray()) return false;
    for (const auto& item : (*j)["owned"].items()) {
        if (item.isString()) {
            const std::string s = item.str();
            if (!s.empty()) outIds.push_back(s);
        } else if (item.isNumber()) {
            const int64_t id = item.asInt(0);
            if (id > 0) outIds.push_back(std::to_string(id));
        }
    }
    return true;
}

bool parseGogProductsBatch(const std::string& responseBody, std::vector<StoreOwnedEntry>& outEntries) {
    auto j = json::parse(responseBody);
    if (!j) return false;
    if (j->isArray()) {
        for (const auto& item : j->items()) {
            if (!item.isObject()) continue;
            const std::string title = item["title"].str();
            const std::string slug = item["slug"].str();
            if (title.empty() && slug.empty()) continue;
            StoreOwnedEntry e;
            e.title = title;
            e.slug = slug;
            const int64_t id = item["id"].asInt(0);
            if (id > 0) e.storeAppId = std::to_string(id);
            else e.storeAppId = item["id"].str();
            outEntries.push_back(std::move(e));
        }
        return true;
    }
    return false;
}

bool fetchGogOwnedLibrary(const std::string& accessToken,
                          std::vector<StoreOwnedEntry>& outEntries,
                          std::string& err,
                          const std::atomic<bool>* cancel) {
    outEntries.clear();
    err.clear();
    if (accessToken.empty()) {
        err = "Missing GOG access token";
        return false;
    }

    net::Request idsReq;
    idsReq.method = "GET";
    idsReq.url = std::string(kGogEmbedBase) + "/user/data/games";
    idsReq.headers.emplace_back("Authorization", "Bearer " + accessToken);
    idsReq.headers.emplace_back("User-Agent", kBrowserUserAgent);
    idsReq.timeoutMs = 12000;
    const net::Response idsResp = net::perform(idsReq);
    if (!idsResp.ok()) {
        err = "GOG library fetch failed: " + describeHttp(idsResp);
        return false;
    }
    std::vector<std::string> ids;
    if (!parseGogOwnedIds(idsResp.body, ids)) {
        err = "GOG library returned invalid JSON";
        return false;
    }
    if (ids.empty()) return true;

    constexpr size_t kBatchSize = 40;
    for (size_t i = 0; i < ids.size(); i += kBatchSize) {
        if (cancel && cancel->load()) {
            err = "GOG sync cancelled";
            return false;
        }
        std::string joined;
        const size_t end = std::min(ids.size(), i + kBatchSize);
        for (size_t k = i; k < end; ++k) {
            if (!joined.empty()) joined.push_back(',');
            joined += ids[k];
        }
        net::Request bReq;
        bReq.method = "GET";
        bReq.url = std::string(kGogApiBase) + "/products?ids=" + joined;
        bReq.headers.emplace_back("Authorization", "Bearer " + accessToken);
        bReq.headers.emplace_back("User-Agent", kBrowserUserAgent);
        bReq.timeoutMs = 12000;
        const net::Response bResp = net::perform(bReq);
        if (!bResp.ok()) continue; // best-effort batch
        (void)parseGogProductsBatch(bResp.body, outEntries);
    }
    return true;
}

bool loadGogSyncCreds(const std::string& path, GogSyncCreds& out) {
    out.wipe();
    if (path.empty()) return false;
    std::string raw;
    if (!fs::readFile(path, raw) || raw.empty()) return false;
    std::string plain;
    if (!auth::unsealAccount(raw, plain)) return false;
    auto j = json::parse(plain);
    auth::secureZero(plain);
    if (!j || !j->isObject()) return false;
    out.userId = (*j)["userId"].str();
    out.refreshToken = (*j)["refreshToken"].str();
    out.lastSyncMs = static_cast<uint64_t>((*j)["lastSyncMs"].asInt(0));
    return out.hasAnyCredential();
}

bool saveGogSyncCreds(const std::string& path, const GogSyncCreds& creds) {
    if (path.empty() || !creds.hasAnyCredential()) return false;
    json::Value v = json::Value::object();
    v.set("userId", creds.userId);
    v.set("refreshToken", creds.refreshToken);
    v.set("lastSyncMs", static_cast<int64_t>(creds.lastSyncMs));
    std::string plain = v.dump();
    std::string sealed = auth::sealAccount(plain);
    auth::secureZero(plain);
    if (sealed.empty()) return false;
    return fs::writeFileAtomicPrivate(path, sealed);
}

bool clearGogSyncCreds(const std::string& path) {
    if (path.empty()) return false;
    return fs::removeFile(path);
}

// --- Free This Week giveaway feeds ------------------------------------------

bool parseEpicFreePromotions(const std::string& responseBody, std::vector<FreeGiveawayItem>& outItems) {
    auto j = json::parse(responseBody);
    if (!j || !j->isObject()) return false;
    const auto& elems = (*j)["data"]["Catalog"]["searchStore"]["elements"];
    if (!elems.isArray()) return false;

    for (const auto& el : elems.items()) {
        if (!el.isObject()) continue;
        const std::string title = el["title"].str();
        if (title.empty()) continue;
        if (toLowerAsciiLocal(title).rfind("mystery game", 0) == 0) continue;

        bool isFreeNow = false;
        const auto& promoGroups = el["promotions"]["promotionalOffers"];
        if (promoGroups.isArray()) {
            for (const auto& grp : promoGroups.items()) {
                if (!grp.isObject() || !grp["promotionalOffers"].isArray()) continue;
                for (const auto& offer : grp["promotionalOffers"].items()) {
                    if (!offer.isObject()) continue;
                    const auto& ds = offer["discountSetting"];
                    if (ds.isObject() && ds.has("discountPercentage") && ds["discountPercentage"].asInt(-1) == 0) {
                        isFreeNow = true;
                        break;
                    }
                }
                if (isFreeNow) break;
            }
        }
        if (!isFreeNow) continue;

        std::string slug = el["productSlug"].str();
        if (slug.empty() || slug == "[]") {
            const auto& mappings = el["catalogNs"]["mappings"];
            if (mappings.isArray()) {
                for (const auto& m : mappings.items()) {
                    if (!m.isObject()) continue;
                    const std::string ps = m["pageSlug"].str();
                    if (!ps.empty() && ps != "[]") {
                        slug = ps;
                        break;
                    }
                }
            }
        }
        if (slug == "[]") slug.clear();
        slug = trimSlug(slug);
        if (slug.empty()) continue;

        FreeGiveawayItem item;
        item.store = "EPIC";
        item.title = title;
        item.slug = slug;
        item.claimUrl = "https://store.epicgames.com/p/" + slug;
        outItems.push_back(std::move(item));
    }
    return true;
}

bool parseSteamFreeSpecials(const std::string& responseBody, std::vector<FreeGiveawayItem>& outItems) {
    auto j = json::parse(responseBody);
    if (!j || !j->isObject() || !(*j)["items"].isArray()) return false;
    for (const auto& it : (*j)["items"].items()) {
        if (!it.isObject()) continue;
        const std::string name = it["name"].str();
        const std::string logo = it["logo"].str();
        if (name.empty()) continue;
        std::string appId;
        const size_t pos = logo.find("/apps/");
        if (pos != std::string::npos) {
            size_t i = pos + 6;
            while (i < logo.size() && std::isdigit(static_cast<unsigned char>(logo[i]))) {
                appId.push_back(logo[i++]);
            }
        }
        if (appId.empty()) continue;
        FreeGiveawayItem item;
        item.store = "STEAM";
        item.title = name;
        item.storeAppId = appId;
        item.claimUrl = "https://store.steampowered.com/app/" + appId + "/";
        outItems.push_back(std::move(item));
    }
    return true;
}

bool parseGogFreeCatalog(const std::string& responseBody, std::vector<FreeGiveawayItem>& outItems) {
    auto j = json::parse(responseBody);
    if (!j || !j->isObject() || !(*j)["products"].isArray()) return false;
    for (const auto& p : (*j)["products"].items()) {
        if (!p.isObject()) continue;
        const std::string title = p["title"].str();
        const std::string slug = trimSlug(p["slug"].str());
        if (title.empty() && slug.empty()) continue;
        FreeGiveawayItem item;
        item.store = "GOG";
        item.title = title;
        item.slug = slug;
        const int64_t id = p["id"].asInt(0);
        if (id > 0) item.storeAppId = std::to_string(id);
        else item.storeAppId = p["id"].str();
        if (!slug.empty()) item.claimUrl = "https://www.gog.com/en/game/" + slug;
        outItems.push_back(std::move(item));
    }
    return true;
}

bool fetchFreeThisWeekGiveaways(std::vector<FreeGiveawayItem>& outItems,
                                const std::atomic<bool>* cancel) {
    outItems.clear();
    bool anyOk = false;

    auto fetchOne = [&](const char* url, auto parser) {
        if (cancel && cancel->load()) return;
        net::Request req;
        req.method = "GET";
        req.url = url;
        req.headers.emplace_back("User-Agent", kBrowserUserAgent);
        req.headers.emplace_back("Accept", "application/json");
        req.headers.emplace_back("Accept-Encoding", "gzip");
        req.timeoutMs = 7000;
        const net::Response resp = net::perform(req);
        if (resp.ok() && parser(resp.body, outItems)) {
            anyOk = true;
        }
    };

    fetchOne(kEpicFreePromotionsUrl, parseEpicFreePromotions);
    fetchOne(kSteamFreeSpecialsUrl, parseSteamFreeSpecials);
    fetchOne(kGogFreeCatalogUrl, parseGogFreeCatalog);
    return anyOk;
}

// --- External owned cache persistence ---------------------------------------

uint64_t wallClockMs() {
    const std::time_t now = std::time(nullptr);
    if (now <= 0) return 0;
    return static_cast<uint64_t>(now) * 1000ull;
}

bool loadExternalOwnedCache(const std::string& path, ExternalOwnedCache& out) {
    out = ExternalOwnedCache{};
    if (path.empty()) return false;
    std::string raw;
    if (!fs::readFile(path, raw) || raw.empty()) return false;
    auto j = json::parse(raw);
    if (!j || !j->isObject() || !(*j)["stores"].isObject()) return false;
    const auto& stores = (*j)["stores"];
    for (const auto& [key, val] : stores.members()) {
        if (!val.isObject()) continue;
        const std::string sk = normalizeStoreKey(key);
        if (sk.empty()) continue;
        out.lastSyncMsByStore[sk] = static_cast<uint64_t>(val["lastSyncMs"].asInt(0));
        auto& set = out.cmsIdsByStore[sk];
        if (val["cmsIds"].isArray()) {
            for (const auto& idVal : val["cmsIds"].items()) {
                const std::string cid = idVal.str();
                if (!cid.empty()) set.insert(cid);
            }
        }
    }
    return true;
}

bool saveExternalOwnedCache(const std::string& path, const ExternalOwnedCache& cache) {
    if (path.empty()) return false;
    json::Value root = json::Value::object();
    root.set("version", 1);
    json::Value stores = json::Value::object();
    std::set<std::string> keys;
    for (const auto& [k, _] : cache.cmsIdsByStore) keys.insert(k);
    for (const auto& [k, _] : cache.lastSyncMsByStore) keys.insert(k);
    for (const auto& k : keys) {
        json::Value sObj = json::Value::object();
        auto tsIt = cache.lastSyncMsByStore.find(k);
        sObj.set("lastSyncMs", static_cast<int64_t>(tsIt != cache.lastSyncMsByStore.end() ? tsIt->second : 0));
        json::Value arr = json::Value::array();
        if (auto idsIt = cache.cmsIdsByStore.find(k); idsIt != cache.cmsIdsByStore.end()) {
            for (const auto& cid : idsIt->second) arr.push(cid);
        }
        sObj.set("cmsIds", std::move(arr));
        stores.set(k, std::move(sObj));
    }
    root.set("stores", std::move(stores));
    return fs::writeFileAtomic(path, root.dump());
}

}  // namespace xc::gfn
