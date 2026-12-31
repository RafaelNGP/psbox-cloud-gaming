// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/loft_presence.h"
#include "app/updater.h"
#include "app/app_state.h"
#include "app/autoplay.h"
#include "app/shell.h"
#include "app/web_server.h"
#include "app/worker_internal.h"
#include "input/pad_usb.h"
#include "net/http.h"
#include "platform/platform.h"
#include "platform/secondary_display.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"
#include "util/poll_policy.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace xc::app {
namespace {
std::mutex g_presenceMutex;
platform::Thread pending;
std::atomic<bool> replyReady{false};
bool discardPending = false;
LoftPresenceReply pendingReply;

struct LoftLogin {
    std::string accountId;
    std::string authorization;
};

LoftLogin gfnLogin; // guarded by g_argMutex alongside the Xbox session

LoftLogin activeLoftLogin() {
    std::lock_guard<std::mutex> lock(g_argMutex);
    if (!g_xuid.empty()) return {g_xuid, g_xblAuth};
    return gfnLogin;
}

std::string owner;
std::string token;
LoftPresenceSyncCache syncCache;
uint64_t nextPoll = 0;
uint64_t lastMetaCheckMs = 0;
int consecutiveFailures = 0;
bool configured = false;
bool hasLastMeta = false;
LoftPresenceMeta lastSentMeta{};

const std::string& loftClientSessionId() {
    static const std::string id = [] {
        unsigned char raw[16]{};
        if (!platform::randomBytes(raw, sizeof(raw))) {
            uint64_t a = platform::nowUs() ^ 0x9E3779B97F4A7C15ULL;
            uint64_t b = reinterpret_cast<std::uintptr_t>(&raw) ^ 0xBF58476D1CE4E5B9ULL;
            for (int i = 0; i < 8; ++i) {
                a ^= a << 13; a ^= a >> 7; a ^= a << 17;
                b ^= b << 7; b ^= b >> 9;
                raw[i] = static_cast<unsigned char>((a >> (i * 8)) & 0xFFu);
                raw[8 + i] = static_cast<unsigned char>((b >> (i * 8)) & 0xFFu);
            }
        }
        static constexpr char kHex[] = "0123456789abcdef";
        std::string out;
        out.reserve(sizeof(raw) * 2);
        for (unsigned char byte : raw) {
            out.push_back(kHex[byte >> 4]);
            out.push_back(kHex[byte & 0x0Fu]);
        }
        return out;
    }();
    return id;
}

std::string effectiveLoftPlatformHeader(const LoftPresenceMeta& meta) {
    if (!meta.platform.empty()) return meta.platform;
    const bool dual = platform::isSecondaryDisplayAttached() || platform::hadSecondaryDisplay();
    std::string p = detectLoftPlatform(platform::platformName(), platform::isHandheld(), dual);
    return !p.empty() ? p : platform::reportPlatformName();
}

std::string loftUserAgent(const std::string& plat) {
    return std::string("PSBox-Cloud-Gaming/") + XC_APP_VERSION + " (" + plat + ")";
}

LoftPresenceMeta collectPresenceMeta() {
    LoftPresenceMeta meta;
    const bool handheld = platform::isHandheld();
    const bool dualScreen = platform::isSecondaryDisplayAttached() || platform::hadSecondaryDisplay();
    meta.dualScreen = dualScreen;
    meta.platform = detectLoftPlatform(platform::platformName(), handheld, dualScreen);
    meta.clientSessionId = loftClientSessionId();

    std::string rawSub;
    ui::GameTile playTile;
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        rawSub = g_subscription;
        playTile = g_playTile;
    }
    if (rawSub.empty() && g_ui) {
        rawSub = g_ui->subscription();
    }
    meta.subscription = normalizeLoftSubscription(rawSub);
    meta.appVersion = XC_APP_VERSION;
    meta.language = ui::languageCode(ui::language());
    if (g_ui) {
        switch (g_ui->screen()) {
            case ui::Screen::Loft:
                meta.screen = "loft";
                meta.objectActivity = g_ui->loftObjectActivity();
                break;
            case ui::Screen::Home: meta.screen = "dashboard"; break;
            case ui::Screen::Streaming: meta.screen = "streaming"; break;
            default: meta.screen = "other"; break;
        }
    }
    meta.streaming = (g_ui && g_ui->screen() == ui::Screen::Streaming);
    if (meta.streaming) {
        const bool remotePlay = playTile.homeConsole || g_playingHome.load(std::memory_order_relaxed);
        meta.streamGame = formatLoftStreamGame(playTile.name, playTile.titleId, remotePlay);
    }

    bool gyroOn = false;
    bool trophySyncOn = false;
    bool micOn = false;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        gyroOn = g_settings.gyroMode != 0;
        trophySyncOn = shell::caps().trophies && g_settings.syncTrophies;
        micOn = g_settings.micEnabled;
    }
    bool usbPadOn = false;
    for (int p = 0; p < input::kMaxPads; ++p) {
        if (!input::usbPadNameFor(p).empty()) {
            usbPadOn = true;
            break;
        }
    }
    const bool smartglassOn = g_webServer && g_webServer->isRunning();
    const bool loftMusicOn = g_ui && g_ui->loftEnabled() && meta.screen == "loft";

    if (gyroOn) meta.features.emplace_back("gyro");
    if (platform::hasTouchscreen()) meta.features.emplace_back("touch");
    if (usbPadOn) meta.features.emplace_back("usbPad");
    if (trophySyncOn) meta.features.emplace_back("trophySync");
    if (smartglassOn) meta.features.emplace_back("smartglass");
    if (handheld) meta.features.emplace_back("handheld");
    if (dualScreen) meta.features.emplace_back("dualScreen");
    if (micOn) meta.features.emplace_back("mic");
    if (loftMusicOn) meta.features.emplace_back("loftMusic");
    if (meta.features.size() > 16) meta.features.resize(16);
    return meta;
}

void configureTransport(net::Request& request) {
    static std::once_flag s_regNasHost;
    std::call_once(s_regNasHost, [] {
        net::Url u;
        if (net::Url::parse(PSBOX_LOFT_ECONOMY_ORIGIN, u) && !u.host.empty()) {
            net::registerPacedNasHost(u.host);
        }
    });
    // With no optional PEM file on this device, the HTTPS client uses its
    // normal verified roots. The origin hostname still governs SNI and TLS.
    const std::string caPath = PSBOX_LOFT_CA_FILE;
    if (!caPath.empty() && fs::isFile(caPath)) request.privateCaPath = caPath;
    request.connectAddress = PSBOX_LOFT_CONNECT_ADDRESS;
}

std::string refreshSessionToken(const std::string& expectedXuid, const std::string& providerAuth,
                                const LoftPresenceMeta& meta) {
    if (expectedXuid.empty() || providerAuth.empty()) return {};
    net::Request request;
    request.method = "POST";
    request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + "/v1/session";
    const std::string plat = effectiveLoftPlatformHeader(meta);
    request.headers = {{"Authorization", providerAuth},
                       {"Content-Type", "application/json"},
                       {"Accept-Encoding", "gzip"},
                       {"User-Agent", loftUserAgent(plat)},
                       {"X-PSBox-Platform", plat}};
    request.body = buildLoftPresencePayload(meta).dump();
    configureTransport(request);
    request.timeoutMs = 5000;
    auto reply = net::perform(request);
    if (!reply.ok()) return {};
    auto body = json::parse(reply.body);
    if (!body || (*body)["xuid"].str() != expectedXuid) return {};
    std::string fresh = (*body)["token"].str();
    if (fresh.empty()) return {};
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (owner == expectedXuid) {
            token = fresh;
        }
    }
    return fresh;
}

json::Value sendEdit(json::Value edit) {
    auto login = activeLoftLogin();
    std::string xuid = std::move(login.accountId);
    std::string providerAuth = std::move(login.authorization);
    if (xuid.empty() || providerAuth.empty()) return {};

    // UI callbacks can already hold AppUi::mutex_. Use the presence snapshot
    // for token refresh instead of reading the screen again inside an edit.
    LoftPresenceMeta meta;
    std::string currentOwner, bearer;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        currentOwner = owner;
        bearer = token;
        meta = lastSentMeta;
    }
    if (currentOwner != xuid) return {};
    if (bearer.empty()) {
        bearer = refreshSessionToken(currentOwner, providerAuth, meta);
        if (bearer.empty()) return {};
    }

    if (edit.has("arcadeAsset") || edit.has("arcadeCatalog")) {
        net::Request request;
        request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + "/v1/arcade";
        request.headers = {{"Authorization", "Bearer " + bearer}};
        request.timeoutMs = 8000;
        configureTransport(request);
        if (edit.has("arcadeCatalog")) {
            const auto tag = edit["arcadeCatalog"].str();
            if (!tag.empty()) request.headers.emplace_back("If-None-Match", tag);
            auto response = net::perform(request);
            if (!response.ok()) return {};
            auto catalog = json::parse(response.body);
            if (!catalog || !catalog->isObject()) return {};
            auto result = json::Value::object();
            result.set("items", *catalog);
            result.set("etag", response.header("etag"));
            return result;
        }
        const auto hash = edit["arcadeAsset"].str();
        if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdef") != std::string::npos) return {};
        // Fixed cache slots cap disk use at 6 MiB. Verify even on a cache hit.
        const auto path = platform::dataDir() + "/cabinet-" + hash.substr(0, 2) + ".rgba";
        std::string bytes;
        if (!platform::readFile(path, bytes) || sha256Hex(bytes) != hash) {
            request.url += "/" + hash;
            bytes.clear();
            request.onBody = [&](const char* data, size_t len) {
                if (bytes.size() + len > 64 * 96 * 4) return false;
                bytes.append(data, len);
                return true;
            };
            auto response = net::perform(request);
            if (!response.ok()) return {};
            // Chunked transfers are decoded into the response instead of onBody.
            if (bytes.empty()) bytes = std::move(response.body);
            if (bytes.size() > 64 * 96 * 4 || sha256Hex(bytes) != hash) return {};
            platform::writeFileAtomic(path, bytes);
        }
        return json::Value(std::move(bytes));
    }

    if (edit.has("dynamicCatalog") || edit.has("dynamicAsset")) {
        net::Request request;
        request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + "/v1/catalog/dynamic";
        request.headers = {{"Authorization", "Bearer " + bearer}};
        request.timeoutMs = 8000;
        configureTransport(request);
        if (edit.has("dynamicCatalog")) {
            const auto tag = edit["dynamicCatalog"].str();
            if (!tag.empty()) request.headers.emplace_back("If-None-Match", tag);
            auto response = net::perform(request);
            if (!response.ok()) return {};
            auto payload = json::parse(response.body);
            if (!payload || !payload->isObject()) return {};
            auto result = json::Value::object();
            if ((*payload)["items"].isArray()) {
                result.set("items", (*payload)["items"]);
            }
            if ((*payload)["version"].isNumber()) {
                result.set("version", (*payload)["version"]);
            }
            result.set("etag", response.header("etag"));
            return result;
        }
        const auto hash = edit["dynamicAsset"].str();
        if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdef") != std::string::npos) return {};
        const auto path = platform::dataDir() + "/loft-dyn-" + hash.substr(0, 16) + ".png";
        std::string bytes;
        if (!platform::readFile(path, bytes) || sha256Hex(bytes) != hash) {
            request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + "/v1/catalog/asset/" + hash;
            bytes.clear();
            request.onBody = [&](const char* data, size_t len) {
                if (bytes.size() + len > 262144) return false;
                bytes.append(data, len);
                return true;
            };
            auto response = net::perform(request);
            if (!response.ok()) return {};
            if (bytes.empty()) bytes = std::move(response.body);
            if (bytes.size() > 262144 || sha256Hex(bytes) != hash) return {};
            platform::writeFileAtomic(path, bytes);
        }
        return json::Value(std::move(bytes));
    }

    if (edit.has("faq")) {
        net::Request request;
        request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + "/v1/faq";
        if (!bearer.empty()) {
            request.headers.emplace_back("Authorization", "Bearer " + bearer);
        }
        const auto tag = edit["faq"].str();
        if (!tag.empty()) {
            request.headers.emplace_back("If-None-Match", tag);
        }
        request.timeoutMs = 8000;
        configureTransport(request);
        auto response = net::perform(request);
        if (response.status == 304) {
            auto nm = json::Value::object();
            nm.set("notModified", true);
            return nm;
        }
        if (!response.ok()) return {};
        auto payload = json::parse(response.body);
        if (!payload || !payload->isObject()) return {};
        auto result = json::Value::object();
        if ((*payload)["entries"].isArray()) result.set("entries", (*payload)["entries"]);
        if ((*payload)["version"].isNumber()) result.set("version", (*payload)["version"]);
        if ((*payload)["updated"].isNumber()) result.set("updated", (*payload)["updated"]);
        result.set("etag", response.header("etag"));
        return result;
    }

    unsigned char nonce[16];
    if (!platform::randomBytes(nonce, sizeof(nonce))) return {};
    std::string id;
    constexpr char hex[] = "0123456789abcdef";
    for (auto byte : nonce) {
        id += hex[byte >> 4];
        id += hex[byte & 15];
    }
    const bool refreshMe = edit["refreshSnapshot"].asBool();
    const bool profileName = edit.has("profileName");
    const bool stripeOrder = edit.has("stripeOrder");
    const bool giftConsumable = edit.has("giftConsumable");
    const bool liveCheckout = edit["stripeLiveCheckout"].asBool();
    const bool checkout = liveCheckout || edit["stripeTestCheckout"].asBool();
    const bool dailySpin = edit.has("dailySpin");
    const bool uno = edit.has("uno");
    const bool poker = edit.has("poker");
    const bool pokerWallet = edit.has("pokerWallet");
    const bool pokerStakes = edit.has("pokerStakes");
    const bool giftClaim = edit.has("giftClaim");
    const bool kart = edit.has("kart");
    const bool kartOnline = edit.has("kartOnline");
    const bool tcg = edit.has("tcg");
    const bool tcgOnline = edit.has("tcgOnline");
    const bool tcgTutorialClaim = edit.has("tcgTutorialClaim");
    if (refreshMe) {
        edit = json::Value{};
    } else if (profileName || stripeOrder || giftConsumable || uno || poker || pokerWallet || pokerStakes || giftClaim || kart || kartOnline || tcg || tcgOnline || tcgTutorialClaim) {
        edit = json::Value(edit[profileName         ? "profileName"
                                : stripeOrder       ? "stripeOrder"
                                : giftConsumable  ? "giftConsumable"
                                : uno             ? "uno"
                                : poker           ? "poker"
                                : pokerWallet     ? "pokerWallet"
                                : pokerStakes     ? "pokerStakes"
                                : giftClaim       ? "giftClaim"
                                : kart            ? "kart"
                                : kartOnline      ? "kartOnline"
                                : tcg             ? "tcg"
                                : tcgTutorialClaim ? "tcgTutorialClaim"
                                                  : "tcgOnline"]);
        if ((giftConsumable || uno || poker || pokerWallet || pokerStakes || giftClaim || kart || tcg || tcgTutorialClaim) && !edit.has("match") && !edit.has("request_id")) {
            edit.set("request_id", id);
        }
    } else {
        edit.set("request_id", id);
    }

    net::Request request;
    request.method = refreshMe ? "GET" : "POST";
    request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) +
                  (refreshMe       ? "/v1/me"
                   : profileName   ? "/v1/profile/name"
                   : stripeOrder   ? "/v1/stripe/order"
                   : giftConsumable ? "/v1/room/gift-consumable"
                   : liveCheckout  ? "/v1/stripe/checkout"
                   : checkout      ? "/v1/stripe/test-checkout"
                   : dailySpin     ? "/v1/daily-spin"
                   : uno           ? "/v1/uno"
                   : poker         ? "/v1/poker"
                   : pokerWallet   ? "/v1/poker/wallet"
                   : pokerStakes   ? "/v1/poker/stakes"
                   : giftClaim     ? "/v1/gifts/claim"
                   : kart          ? "/v1/kart"
                   : kartOnline    ? "/v1/kart/online"
                   : tcg           ? "/v1/tcg"
                   : tcgTutorialClaim ? "/v1/tcg/tutorial/claim"
                   : tcgOnline     ? "/v1/tcg/online"
                                   : "/v1/edit");
    const std::string plat = effectiveLoftPlatformHeader(meta);
    request.headers = {{"Authorization", "Bearer " + bearer},
                       {"Content-Type", "application/json"},
                       {"Accept-Encoding", "gzip"},
                       {"User-Agent", loftUserAgent(plat)},
                       {"X-PSBox-Platform", plat}, {"X-PSBox-Arcade", "1"}};
    configureTransport(request);
    const bool kartFinish = kart && edit.has("replay");
    const bool tcgFinish = tcg && edit.has("moves");
    const bool tcgOnlineSettle = tcgOnline && edit["op"].str() == "settle";
    request.timeoutMs = kartFinish ? 15000 : ((checkout || tcgFinish || tcgOnlineSettle || tcgTutorialClaim) ? 10000 : 2500);
    request.body = refreshMe ? std::string() : edit.dump();

    auto reply = net::perform(request);
    // Starting a cup replaces the account's unfinished cup. Repeating a
    // settlement or tutorial claim is safe because the server credits once.
    // Never retry deterministic TLS certificate or URL failures.
    const bool deterministicNetErr =
        !reply.status && !net::isRetryableGetFailure("GET", 0, reply.error, false);
    if (!deterministicNetErr &&
        ((!kart && !kartOnline && !tcgOnline && !reply.status) ||
         ((kartFinish || tcgFinish || tcgOnlineSettle || tcgTutorialClaim) &&
          (!reply.status || reply.status == 502 || reply.status == 503 || reply.status == 504)))) {
        reply = net::perform(request);
    }
    if (reply.status == 401) {
        {
            std::lock_guard<std::mutex> lock(g_presenceMutex);
            if (owner == currentOwner && token == bearer) token.clear();
        }
        {
            auto login = activeLoftLogin();
            if (login.accountId != currentOwner || login.authorization.empty()) return {};
            providerAuth = std::move(login.authorization);
        }
        bearer = refreshSessionToken(currentOwner, providerAuth, meta);
        if (!bearer.empty()) {
            request.headers = {{"Authorization", "Bearer " + bearer},
                               {"Content-Type", "application/json"},
                               {"Accept-Encoding", "gzip"},
                               {"User-Agent", loftUserAgent(plat)},
                               {"X-PSBox-Platform", plat}, {"X-PSBox-Arcade", "1"}};
            reply = net::perform(request);
        }
    }

    if (tcg) XC_LOGI("TCG %s HTTP=%d", tcgFinish ? "settlement" : edit.has("engage") ? "engage" : "start", reply.status);
    if (dailySpin) XC_LOGI("Loft daily spin: HTTP=%d", reply.status);
    if (kart) {
        if (kartFinish) {
            XC_LOGI("Kart settlement: match=%.8s HTTP=%d", edit["match"].str().c_str(), reply.status);
        } else {
            XC_LOGI("Kart start: class=%lld HTTP=%d", static_cast<long long>(edit["difficulty"].asInt()), reply.status);
        }
    }
    bool ownerStillMatches = false;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if ((!tcgOnline && !kartOnline) || edit["op"].str() == "settle") {
            nextPoll = 0;
            lastMetaCheckMs = 0;
            if (reply.ok() && owner == currentOwner) syncCache.reset();
        }
        if (reply.status == 401 && owner == currentOwner && token == bearer) token.clear();
        ownerStillMatches = (owner == currentOwner);
    }
    if (!ownerStillMatches) return {};
    if (!reply.ok()) {
        if ((profileName || tcgOnline || kartOnline || pokerWallet || pokerStakes || giftClaim || kart) && reply.status > 0) {
            auto errObj = json::Value::object();
            errObj.set("xuid", currentOwner);
            errObj.set("httpStatus", reply.status);
            const int retryAfterSec = net::parseRetryAfterSeconds(reply.header("retry-after"));
            if (retryAfterSec > 0) errObj.set("retryAfterSec", retryAfterSec);
            auto parsed = json::parse(reply.body);
            if (parsed && parsed->isObject()) {
                if ((*parsed)["error"].isString()) errObj.set("error", (*parsed)["error"].str());
                if ((*parsed)["suggestion"].isString()) errObj.set("suggestion", (*parsed)["suggestion"].str());
                if ((*parsed)["suggestions"].isArray()) errObj.set("suggestions", (*parsed)["suggestions"]);
            }
            if (!errObj.has("error")) {
                errObj.set("error", "http_" + std::to_string(reply.status));
            }
            return errObj;
        }
        return {};
    }
    auto state = json::parse(reply.body);
    if (!state || (*state)["xuid"].str() != currentOwner) return {};
    return *state;
}

LoftPresenceReply fetchPresence(const std::string& xuid, const std::string& bearer, const std::string& providerAuth,
                                const LoftPresenceMeta& meta, const std::string& knownEtag,
                                const std::string& knownStaticEtag, uint64_t generation) {
    net::Request request;
    request.method = "POST";
    request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + (bearer.empty() ? "/v1/session" : "/v1/presence");
    const std::string plat = effectiveLoftPlatformHeader(meta);
    request.headers = {{"Authorization", bearer.empty() ? providerAuth : "Bearer " + bearer},
                       {"Content-Type", "application/json"},
                       {"User-Agent", loftUserAgent(plat)},
                       {"X-PSBox-Platform", plat}};
    appendLoftPresenceHeaders(request.headers, bearer, knownEtag, knownStaticEtag);
    request.body = buildLoftPresencePayload(meta).dump();
    configureTransport(request);
    request.timeoutMs = 6000;
    auto response = net::perform(request);
    auto parsed = parseLoftPresenceReply(xuid, bearer, response.status, response.body,
                                         response.header("etag"), response.header("x-psbox-static-etag"),
                                         knownEtag, knownStaticEtag, generation);
    parsed.retryAfterSec = net::parseRetryAfterSeconds(response.header("retry-after"));
    if (!parsed.isDelta && !parsed.notModified && !parsed.snapshot.isNull()) {
        const auto& deck = parsed.snapshot["decks"][0];
        long long cards = 0;
        for (const auto& entry : deck["cards"].members()) cards += entry.second.asInt();
        XC_LOGI("Loft online: Gold=%lld, placements=%zu, deck=%s (%lld cards)",
                static_cast<long long>(parsed.snapshot["gold"].asInt()),
                parsed.snapshot["placements"].size(), deck["name"].str().c_str(), cards);
    }
    return parsed;
}

}

void setLoftGfnAccount(const std::string& subject, const std::string& accessToken) {
    LoftLogin next;
    if (trustedLoftGfnOrigin(PSBOX_LOFT_ECONOMY_ORIGIN, PSBOX_LOFT_CA_FILE, PSBOX_LOFT_CONNECT_ADDRESS) &&
        !accessToken.empty() && accessToken.size() <= 32761 &&
        accessToken.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._~+/=-") ==
            std::string::npos) {
        next.accountId = loftGfnAccountId(subject);
        if (!next.accountId.empty()) next.authorization = "NVIDIA " + accessToken;
    }
    std::lock_guard<std::mutex> lock(g_argMutex);
    gfnLogin = std::move(next);
}

std::string activeLoftAccountId() {
    std::lock_guard<std::mutex> lock(g_argMutex);
    return g_xuid.empty() ? gfnLogin.accountId : g_xuid;
}

bool loftRtcAccountReady() {
    std::lock_guard<std::mutex> lock(g_presenceMutex);
    return !owner.empty() && !token.empty();
}

json::Value requestLoftRtc(const json::Value& payload) {
    auto login = activeLoftLogin();
    std::string xuid = std::move(login.accountId);
    std::string providerAuth = std::move(login.authorization);
    const auto action = payload["action"].asString();
    const bool needsXbox = action == "friends" || action == "join_friend" ||
                           (action == "visit_preference" && payload["allow"].asBool());
    const bool isGfnOnly = xuid.rfind("gfn-", 0) == 0;
    if (action == "visit_preference" && payload["allow"].asBool() && isGfnOnly) return {};
    if (xuid.empty() || providerAuth.empty() || !*PSBOX_LOFT_ECONOMY_ORIGIN) return {};

    std::string bearer;
    LoftPresenceMeta meta;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (owner != xuid) return {};
        bearer = token;
        meta = lastSentMeta;
    }

    net::Request request;
    request.method = "POST";
    request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + "/v1/loft-rtc";
    request.timeoutMs = 6000;
    request.body = payload.dump();
    configureTransport(request);
    const auto send = [&](const std::string& sessionToken) {
        request.headers = {{"Authorization", "Bearer " + sessionToken},
                           {"Content-Type", "application/json"},
                           {"User-Agent", loftUserAgent(effectiveLoftPlatformHeader(meta))},
                           {"X-PSBox-Platform", effectiveLoftPlatformHeader(meta)},
                           {"X-PSBox-RTC-Metrics", "1"}};
        if (needsXbox && !isGfnOnly) {
            request.headers.emplace_back("X-PSBox-Xbox-Authorization", providerAuth);
        }
        return net::perform(request);
    };
    if (bearer.empty()) bearer = refreshSessionToken(xuid, providerAuth, meta);
    if (bearer.empty()) return {};
    auto response = send(bearer);
    if (response.status == 401) {
        bearer = refreshSessionToken(xuid, providerAuth, meta);
        if (bearer.empty()) return {};
        response = send(bearer);
    }

    if (activeLoftAccountId() != xuid) return {};
    auto result = json::parse(response.body);
    if (response.ok() && result && result->isObject()) return std::move(*result);
    auto failure = json::Value::object();
    failure.set("httpStatus", response.status);
    const int retryAfterSec = net::parseRetryAfterSeconds(response.header("retry-after"));
    if (retryAfterSec > 0) failure.set("retryAfterSec", retryAfterSec);
    if (result && (*result)["error"].isString()) failure.set("error", (*result)["error"].str());
    return failure;
}

void pollLoftPresence() {
    if (!*PSBOX_LOFT_ECONOMY_ORIGIN) return;
    if (g_ui && !g_ui->loftEnabled()) {
        // The transport is blocking. Retire an in-flight request without waiting on the UI thread.
        if (pending.joinable()) discardPending = true;
        if (pending.joinable() && replyReady.load(std::memory_order_acquire)) {
            pending.join();
            pendingReply = {};
        }
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (!configured) return;
        owner.clear();
        token.clear();
        syncCache.reset();
        configured = false;
        nextPoll = 0;
        lastMetaCheckMs = 0;
        consecutiveFailures = 0;
        hasLastMeta = false;
        lastSentMeta = {};
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        if (!g_autoplay.title.empty() && std::getenv("PSBOX_LOFT_AUTOTEST_ONLINE") == nullptr) return;
    }
    auto login = activeLoftLogin();
    std::string activeXuid = std::move(login.accountId);
    std::string providerAuth = std::move(login.authorization);
    const bool gfn = activeXuid.rfind("gfn-", 0) == 0;
    if (activeXuid.empty() || providerAuth.empty()) {
        if (pending.joinable()) discardPending = true;
        if (pending.joinable() && replyReady.load(std::memory_order_acquire)) {
            pending.join();
            pendingReply = {};
        }
        {
            std::lock_guard<std::mutex> lock(g_presenceMutex);
            owner.clear();
            token.clear();
            syncCache.reset();
            configured = false;
            nextPoll = 0;
            lastMetaCheckMs = 0;
            consecutiveFailures = 0;
            hasLastMeta = false;
            lastSentMeta = {};
        }
        if (g_ui) g_ui->setOnlineLoftEnabled(false);
        return;
    }

    bool shouldInitUi = false;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        const bool changed = (owner != activeXuid);
        if (changed) {
            owner = activeXuid;
            token.clear();
            syncCache.reset();
            nextPoll = 0;
            lastMetaCheckMs = 0;
            consecutiveFailures = 0;
            hasLastMeta = false;
            lastSentMeta = {};
        }
        if (g_ui && (!configured || changed)) {
            configured = true;
            shouldInitUi = true;
        }
    }
    if (shouldInitUi && g_ui) {
        g_ui->setLoftPresenceNudge(nudgeLoftPresencePoll);
        // Older Loft servers only support Xbox. Keep the local profile usable
        // until we receive a valid snapshot for the signed-in NVIDIA account.
        if (!gfn) g_ui->setOnlineLoftSnapshot({});
    }
    // A first login may complete while the user is playing offline. Defer
    // binding the online wallet until they leave that local room.
    if (gfn && g_ui && (g_ui->screen() == ui::Screen::Loft || g_ui->isLoftTvActive())) {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (syncCache.snapshot.isNull() && token.empty()) return;
    }

    if (pending.joinable()) {
        if (!replyReady.load(std::memory_order_acquire)) return;
        pending.join();
        auto response = std::move(pendingReply);
        if (discardPending) response = {};
        discardPending = false;
        bool deliverSnapshot = false;
        bool wipeToWaiting = false;
        {
            std::lock_guard<std::mutex> lock(g_presenceMutex);
            if (response.xuid == owner) {
                if (response.token.empty()) {
                    if (!response.sentBearer.empty() && token == response.sentBearer) {
                        // An expired bearer can be replaced immediately. Failed initial
                        // session requests apply exponential backoff.
                        token.clear();
                        nextPoll = 0;
                        lastMetaCheckMs = 0;
                    } else if (!discardPending) {
                        consecutiveFailures = std::min(consecutiveFailures + 1, 4);
                        const uint64_t backoffMs = util::errorBackoffMs(
                            consecutiveFailures, 20000ULL, 120000ULL, response.httpStatus, response.retryAfterSec);
                        nextPoll = platform::nowMs() + util::jitteredMs(backoffMs);
                    }
                    wipeToWaiting = owner.empty() || providerAuth.empty();
                } else {
                    if (token.empty() || token == response.sentBearer) {
                        token = std::move(response.token);
                    }
                    switch (syncCache.apply(owner, response)) {
                        case LoftPresenceSyncCache::Outcome::NotModified:
                            consecutiveFailures = 0;
                            break;
                        case LoftPresenceSyncCache::Outcome::SnapshotReady:
                            consecutiveFailures = 0;
                            deliverSnapshot = true;
                            break;
                        case LoftPresenceSyncCache::Outcome::NeedRefetch:
                            nextPoll = 0;
                            lastMetaCheckMs = 0;
                            break;
                        case LoftPresenceSyncCache::Outcome::Failed:
                            if (!discardPending) {
                                consecutiveFailures = std::min(consecutiveFailures + 1, 4);
                                const uint64_t backoffMs = util::errorBackoffMs(
                                    consecutiveFailures, 20000ULL, 120000ULL, response.httpStatus, response.retryAfterSec);
                                nextPoll = platform::nowMs() + util::jitteredMs(backoffMs);
                            }
                            break;
                    }
                }
            }
        }
        if (g_ui) {
            if (deliverSnapshot) {
                g_ui->setOnlineLoftSnapshot(std::move(response.snapshot), sendEdit);
            } else if (wipeToWaiting) {
                g_ui->setOnlineLoftSnapshot({});
            }
        }
    }

    const uint64_t now = platform::nowMs();
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (hasLastMeta && now < nextPoll && lastMetaCheckMs != 0 && now - lastMetaCheckMs < 1000ULL) {
            return;
        }
        lastMetaCheckMs = now;
    }
    LoftPresenceMeta currentMeta = collectPresenceMeta();
    if (gfn && g_ui) currentMeta.psboxDisplayName = loftTrimCollapsed(g_ui->effectiveLoftDisplayName(), 64);
    std::string launchXuid, launchBearer, launchEtag, launchStaticEtag;
    uint64_t launchGen = 0;
    LoftPresenceMeta prevSentMeta;
    bool prevHasLastMeta = false;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (hasLastMeta && currentMeta != lastSentMeta) {
            nextPoll = 0;
        }
        if (now < nextPoll) return;
        const uint64_t intervalMs = (currentMeta.screen == "loft") ? 20000ULL : 60000ULL;
        nextPoll = now + util::jitteredMs(intervalMs);
        if (owner.empty() || (token.empty() && providerAuth.empty())) return;
        launchXuid = owner;
        launchBearer = token;
        launchEtag = syncCache.etag;
        launchStaticEtag = syncCache.staticEtag;
        launchGen = syncCache.generation;
        prevHasLastMeta = hasLastMeta;
        prevSentMeta = lastSentMeta;
        hasLastMeta = true;
        lastSentMeta = currentMeta;
    }

    discardPending = false;
    replyReady.store(false);
    if (!platform::startThread(pending, [xuid = std::move(launchXuid), bearer = std::move(launchBearer),
                                         providerAuth = std::move(providerAuth), meta = currentMeta,
                                         etag = std::move(launchEtag), staticEtag = std::move(launchStaticEtag),
                                         gen = launchGen] {
            pendingReply = fetchPresence(xuid, bearer, providerAuth, meta, etag, staticEtag, gen);
            replyReady.store(true, std::memory_order_release);
        }, 512u << 10)) {
        XC_LOGW("loft presence: failed to start poll thread");
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        hasLastMeta = prevHasLastMeta;
        lastSentMeta = prevSentMeta;
    }
}

void nudgeLoftPresencePoll() {
    std::lock_guard<std::mutex> lock(g_presenceMutex);
    nextPoll = 0;
    lastMetaCheckMs = 0;
}

void pauseLoftPresence() {
    if (pending.joinable()) {
        if (replyReady.load(std::memory_order_acquire)) {
            pending.join();
            auto response = std::move(pendingReply);
            std::lock_guard<std::mutex> lock(g_presenceMutex);
            if (response.xuid == owner && !response.token.empty() && (token.empty() || token == response.sentBearer)) {
                token = std::move(response.token);
            }
            nextPoll = 0;
            lastMetaCheckMs = 0;
            return;
        }
        // Still blocked in network/DNS: never stall the main thread (watchdog-stall).
        discardPending = true;
    }
    std::lock_guard<std::mutex> lock(g_presenceMutex);
    nextPoll = 0;
    lastMetaCheckMs = 0;
}

void stopLoftPresence() {
    if (pending.joinable()) {
        if (replyReady.load(std::memory_order_acquire)) {
            pending.join();
            pendingReply = {};
        } else {
            // Avoid blocking shutdown up to 20-30s on unreachable DNS; caller exits via _exit().
            discardPending = true;
        }
    } else {
        pendingReply = {};
    }
    std::lock_guard<std::mutex> lock(g_presenceMutex);
    token.clear();
    syncCache.reset();
    configured = false;
    owner.clear();
    nextPoll = 0;
    lastMetaCheckMs = 0;
    consecutiveFailures = 0;
    hasLastMeta = false;
    lastSentMeta = {};
}
}
