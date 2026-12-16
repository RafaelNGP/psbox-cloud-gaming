// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/loft_presence.h"
#include "app/app_state.h"
#include "app/autoplay.h"
#include "app/worker_internal.h"
#include "net/http.h"
#include "platform/platform.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"
#include <atomic>
#include <cstdlib>
#include <mutex>

namespace xc::app {
namespace {
struct PresenceReply {
    std::string xuid;
    std::string sentBearer;
    std::string token;
    json::Value snapshot{};
};
std::mutex g_presenceMutex;
platform::Thread pending;
std::atomic<bool> replyReady{false};
bool discardPending = false;
PresenceReply pendingReply;

std::string owner;
std::string token;
uint64_t nextPoll = 0;
bool configured = false;
bool hasLastMeta = false;
LoftPresenceMeta lastSentMeta{};

LoftPresenceMeta collectPresenceMeta() {
    LoftPresenceMeta meta;
    meta.platform = detectLoftPlatform(platform::platformName(), platform::isHandheld());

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
    if (g_ui) {
        switch (g_ui->screen()) {
            case ui::Screen::Loft: meta.screen = "loft"; break;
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
    return meta;
}

void configureTransport(net::Request& request) {
    // With no optional PEM file on this device, the HTTPS client uses its
    // normal verified roots. The origin hostname still governs SNI and TLS.
    const std::string caPath = PSBOX_LOFT_CA_FILE;
    if (!caPath.empty() && fs::isFile(caPath)) request.privateCaPath = caPath;
    request.connectAddress = PSBOX_LOFT_CONNECT_ADDRESS;
}

std::string refreshSessionToken(const std::string& expectedXuid, const std::string& xblAuth,
                                const LoftPresenceMeta& meta) {
    if (expectedXuid.empty() || xblAuth.empty()) return {};
    net::Request request;
    request.method = "POST";
    request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + "/v1/session";
    request.headers = {{"Authorization", xblAuth}, {"Content-Type", "application/json"}};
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
    std::string xuid, xblAuth;
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        xuid = g_xuid;
        xblAuth = g_xblAuth;
    }
    if (xuid.empty() || xblAuth.empty()) return {};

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
        bearer = refreshSessionToken(currentOwner, xblAuth, meta);
        if (bearer.empty()) return {};
    }

    unsigned char nonce[16];
    if (!platform::randomBytes(nonce, sizeof(nonce))) return {};
    std::string id;
    constexpr char hex[] = "0123456789abcdef";
    for (auto byte : nonce) {
        id += hex[byte >> 4];
        id += hex[byte & 15];
    }
    const bool liveCheckout = edit["stripeLiveCheckout"].asBool();
    const bool checkout = liveCheckout || edit["stripeTestCheckout"].asBool();
    const bool dailySpin = edit.has("dailySpin");
    const bool uno = edit.has("uno");
    const bool poker = edit.has("poker");
    const bool kart = edit.has("kart");
    const bool tcg = edit.has("tcg");
    const bool tcgOnline = edit.has("tcgOnline");
    if (uno || poker || kart || tcg || tcgOnline) {
        edit = json::Value(edit[uno ? "uno" : poker ? "poker" : kart ? "kart" : tcg ? "tcg" : "tcgOnline"]);
    } else {
        edit.set("request_id", id);
    }

    net::Request request;
    request.method = "POST";
    request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) +
                  (liveCheckout ? "/v1/stripe/checkout"
                   : checkout   ? "/v1/stripe/test-checkout"
                   : dailySpin  ? "/v1/daily-spin"
                   : uno        ? "/v1/uno"
                   : poker      ? "/v1/poker"
                   : kart       ? "/v1/kart"
                   : tcg        ? "/v1/tcg"
                   : tcgOnline  ? "/v1/tcg/online"
                                : "/v1/edit");
    request.headers = {{"Authorization", "Bearer " + bearer}, {"Content-Type", "application/json"}};
    configureTransport(request);
    const bool kartFinish = kart && edit.has("replay");
    request.timeoutMs = (checkout || kartFinish) ? 10000 : 2500;
    request.body = edit.dump();

    auto reply = net::perform(request);
    // Starting a cup replaces the account's unfinished cup. Repeating a
    // settlement is safe because the server credits the same match only once.
    if ((!kart && !tcgOnline && !reply.status) ||
        (tcgOnline && edit["op"].str() == "settle" && !reply.status) ||
        (kartFinish && (!reply.status || reply.status == 502 || reply.status == 503 || reply.status == 504))) {
        reply = net::perform(request);
    }
    if (reply.status == 401) {
        {
            std::lock_guard<std::mutex> lock(g_presenceMutex);
            if (owner == currentOwner && token == bearer) token.clear();
        }
        {
            std::lock_guard<std::mutex> lock(g_argMutex);
            if (g_xuid != currentOwner || g_xblAuth.empty()) return {};
            xblAuth = g_xblAuth;
        }
        bearer = refreshSessionToken(currentOwner, xblAuth, meta);
        if (!bearer.empty()) {
            request.headers = {{"Authorization", "Bearer " + bearer}, {"Content-Type", "application/json"}};
            reply = net::perform(request);
        }
    }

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
        if (!tcgOnline || edit["op"].str() == "settle") nextPoll = 0;
        if (reply.status == 401 && owner == currentOwner && token == bearer) token.clear();
        ownerStillMatches = (owner == currentOwner);
    }
    if (!ownerStillMatches) return {};
    if (!reply.ok()) {
        if (tcgOnline && reply.status > 0) {
            auto errObj = json::Value::object();
            errObj.set("xuid", currentOwner);
            errObj.set("httpStatus", reply.status);
            auto parsed = json::parse(reply.body);
            if (parsed && (*parsed)["error"].isString()) {
                errObj.set("error", (*parsed)["error"].str());
            } else {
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

PresenceReply fetchPresence(const std::string& xuid, const std::string& bearer, const std::string& xbox,
                            const LoftPresenceMeta& meta) {
    net::Request request;
    request.method = "POST";
    request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + (bearer.empty() ? "/v1/session" : "/v1/presence");
    request.headers = {{"Authorization", bearer.empty() ? xbox : "Bearer " + bearer},
                       {"Content-Type", "application/json"}};
    request.body = buildLoftPresencePayload(meta).dump();
    configureTransport(request);
    request.timeoutMs = 6000;
    auto response = net::perform(request);
    if (response.status == 401) return PresenceReply{xuid, bearer, {}};
    if (response.ok()) {
        auto body = json::parse(response.body);
        if (body && (*body)["xuid"].str() == xuid && (*body)["gold"].isNumber() &&
            (*body)["placements"].isArray() && (*body)["inventory"].isObject() &&
            (*body)["collection"].isObject() && (*body)["decks"].isArray()) {
            const auto& deck = (*body)["decks"][0];
            long long cards = 0;
            for (const auto& entry : deck["cards"].members()) cards += entry.second.asInt();
            XC_LOGI("Loft online: Gold=%lld, placements=%zu, deck=%s (%lld cards)",
                    static_cast<long long>((*body)["gold"].asInt()),
                    (*body)["placements"].size(), deck["name"].str().c_str(), cards);
            auto session = bearer.empty() ? (*body)["token"].str() : bearer;
            body->set("token", {});
            return PresenceReply{xuid, bearer, std::move(session), std::move(*body)};
        }
    }
    return PresenceReply{xuid, bearer, bearer};
}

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
        configured = false;
        nextPoll = 0;
        hasLastMeta = false;
        lastSentMeta = {};
        return;
    }
    std::string activeXuid, xbox;
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        if (!g_autoplay.title.empty() && std::getenv("PSBOX_LOFT_AUTOTEST_ONLINE") == nullptr) return;
        activeXuid = g_xuid;
        xbox = g_xblAuth;
    }

    bool shouldInitUi = false;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        const bool changed = (owner != activeXuid);
        if (changed) {
            owner = activeXuid;
            token.clear();
            nextPoll = 0;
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
        g_ui->setOnlineLoftSnapshot({});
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
                        // session requests keep the regular polling interval.
                        token.clear();
                        nextPoll = 0;
                    }
                    wipeToWaiting = owner.empty() || xbox.empty();
                } else {
                    if (token.empty() || token == response.sentBearer) {
                        token = std::move(response.token);
                    }
                    deliverSnapshot = !response.snapshot.isNull();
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

    const LoftPresenceMeta currentMeta = collectPresenceMeta();
    const uint64_t now = platform::nowMs();
    std::string launchXuid, launchBearer;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (hasLastMeta && currentMeta != lastSentMeta) {
            nextPoll = 0;
        }
        if (now < nextPoll) return;
        nextPoll = now + 20000;
        if (owner.empty() || (token.empty() && xbox.empty())) return;
        launchXuid = owner;
        launchBearer = token;
        hasLastMeta = true;
        lastSentMeta = currentMeta;
    }

    discardPending = false;
    replyReady.store(false);
    platform::startThread(pending, [xuid = std::move(launchXuid), bearer = std::move(launchBearer),
                                    xbox = std::move(xbox), meta = currentMeta] {
        pendingReply = fetchPresence(xuid, bearer, xbox, meta);
        replyReady.store(true, std::memory_order_release);
    });
}

void nudgeLoftPresencePoll() {
    std::lock_guard<std::mutex> lock(g_presenceMutex);
    nextPoll = 0;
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
            return;
        }
        // Still blocked in network/DNS: never stall the main thread (watchdog-stall).
        discardPending = true;
    }
    std::lock_guard<std::mutex> lock(g_presenceMutex);
    nextPoll = 0;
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
    configured = false;
    owner.clear();
    nextPoll = 0;
    hasLastMeta = false;
    lastSentMeta = {};
}
}
