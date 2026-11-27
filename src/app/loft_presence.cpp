// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/loft_presence.h"
#include "app/app_state.h"
#include "app/autoplay.h"
#include "app/worker_internal.h"
#include "net/http.h"
#include "platform/platform.h"
#include "util/json.h"
#include "util/log.h"
#include <chrono>
#include <cstdlib>
#include <future>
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
std::future<PresenceReply> pending;
std::string owner;
std::string token;
uint64_t nextPoll = 0;
bool configured = false;

std::string refreshSessionToken(const std::string& expectedXuid, const std::string& xblAuth) {
    if (expectedXuid.empty() || xblAuth.empty()) return {};
    net::Request request;
    request.method = "POST";
    request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + "/v1/session";
    request.headers = {{"Authorization", xblAuth}};
    request.privateCaPath = PSBOX_LOFT_CA_FILE;
    request.connectAddress = PSBOX_LOFT_CONNECT_ADDRESS;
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

    std::string currentOwner, bearer;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        currentOwner = owner;
        bearer = token;
    }
    if (currentOwner != xuid) return {};
    if (bearer.empty()) {
        bearer = refreshSessionToken(currentOwner, xblAuth);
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
    const bool uno = edit.has("uno");
    const bool poker = edit.has("poker");
    const bool kart = edit.has("kart");
    const bool tcg = edit.has("tcg");
    if (uno || poker || kart || tcg) edit = json::Value(edit[uno ? "uno" : poker ? "poker" : kart ? "kart" : "tcg"]);
    else edit.set("request_id", id);

    net::Request request;
    request.method = "POST";
    request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + (liveCheckout ? "/v1/stripe/checkout" : checkout ? "/v1/stripe/test-checkout" : uno ? "/v1/uno" : poker ? "/v1/poker" : kart ? "/v1/kart" : tcg ? "/v1/tcg" : "/v1/edit");
    request.headers = {{"Authorization", "Bearer " + bearer}, {"Content-Type", "application/json"}};
    request.privateCaPath = PSBOX_LOFT_CA_FILE;
    request.connectAddress = PSBOX_LOFT_CONNECT_ADDRESS;
    request.timeoutMs = checkout ? 10000 : 2500;
    request.body = edit.dump();

    auto reply = net::perform(request);
    if (!reply.status) reply = net::perform(request); // Same receipt if the first response was lost.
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
        bearer = refreshSessionToken(currentOwner, xblAuth);
        if (!bearer.empty()) {
            request.headers = {{"Authorization", "Bearer " + bearer}, {"Content-Type", "application/json"}};
            reply = net::perform(request);
        }
    }

    bool ownerStillMatches = false;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        nextPoll = 0;
        if (reply.status == 401 && owner == currentOwner && token == bearer) token.clear();
        ownerStillMatches = (owner == currentOwner);
    }
    if (!ownerStillMatches || !reply.ok()) return {};
    auto state = json::parse(reply.body);
    if (!state || (*state)["xuid"].str() != currentOwner) return {};
    return *state;
}
}

void pollLoftPresence() {
    if (!*PSBOX_LOFT_ECONOMY_ORIGIN) return;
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

    if (pending.valid()) {
        if (pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        auto response = pending.get();
        bool deliverSnapshot = false;
        bool wipeToWaiting = false;
        {
            std::lock_guard<std::mutex> lock(g_presenceMutex);
            if (response.xuid == owner) {
                if (response.token.empty()) {
                    if (token == response.sentBearer) token.clear();
                    nextPoll = 0;
                    // Do not wipe an active session/duel/race when signed in; re-run /v1/session immediately.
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

    const uint64_t now = platform::nowMs();
    std::string launchXuid, launchBearer;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (now < nextPoll) return;
        nextPoll = now + 20000;
        if (owner.empty() || (token.empty() && xbox.empty())) return;
        launchXuid = owner;
        launchBearer = token;
    }

    pending = std::async(std::launch::async, [xuid = std::move(launchXuid), bearer = std::move(launchBearer), xbox = std::move(xbox)] {
        net::Request request;
        request.method = "POST";
        request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + (bearer.empty() ? "/v1/session" : "/v1/presence");
        request.headers = {{"Authorization", bearer.empty() ? xbox : "Bearer " + bearer}};
        request.privateCaPath = PSBOX_LOFT_CA_FILE;
        request.connectAddress = PSBOX_LOFT_CONNECT_ADDRESS;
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
    });
}

void nudgeLoftPresencePoll() {
    std::lock_guard<std::mutex> lock(g_presenceMutex);
    nextPoll = 0;
}

void pauseLoftPresence() {
    if (pending.valid()) {
        auto response = pending.get();
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (response.xuid == owner && !response.token.empty() && (token.empty() || token == response.sentBearer)) {
            token = std::move(response.token);
        }
        nextPoll = 0;
        return;
    }
    std::lock_guard<std::mutex> lock(g_presenceMutex);
    nextPoll = 0;
}

void stopLoftPresence() {
    if (pending.valid()) pending.get();
    std::lock_guard<std::mutex> lock(g_presenceMutex);
    token.clear();
    configured = false;
    owner.clear();
    nextPoll = 0;
}
}
