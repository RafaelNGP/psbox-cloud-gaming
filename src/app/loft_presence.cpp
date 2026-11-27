// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/loft_presence.h"
#include "app/app_state.h"
#include "app/worker_internal.h"
#include "net/http.h"
#include "platform/platform.h"
#include "util/json.h"
#include "util/log.h"
#include <chrono>
#include <future>
#include <mutex>

namespace xc::app {
namespace {
struct PresenceReply {
    std::string xuid;
    std::string token;
    json::Value snapshot{};
};
std::future<PresenceReply> pending;
std::string owner;
std::string token;
uint64_t nextPoll = 0;
bool configured = false;

json::Value sendEdit(json::Value edit) {
    if (token.empty()) return {};
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        if (owner != g_xuid || g_xblAuth.empty()) return {};
    }
    unsigned char nonce[16];
    if (!platform::randomBytes(nonce,sizeof(nonce))) return {};
    std::string id;
    constexpr char hex[] = "0123456789abcdef";
    for (auto byte : nonce) {
        id += hex[byte>>4];
        id += hex[byte&15];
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
    request.headers = {{"Authorization","Bearer "+token},{"Content-Type","application/json"}};
    request.privateCaPath = PSBOX_LOFT_CA_FILE;
    request.connectAddress = PSBOX_LOFT_CONNECT_ADDRESS;
    request.timeoutMs = checkout ? 10000 : 3500;
    request.body = edit.dump();
    auto reply = net::perform(request);
    if (!reply.status) reply = net::perform(request); // Same receipt if the first response was lost.
    nextPoll = 0;
    if (reply.status == 401) token.clear();
    if (!reply.ok()) return {};
    auto state = json::parse(reply.body);
    if (!state || (*state)["xuid"].str() != owner) return {};
    return *state;
}
}

void pollLoftPresence() {
    if (!*PSBOX_LOFT_ECONOMY_ORIGIN) return;
    const uint64_t now = platform::nowMs();
    std::string xbox;
    bool changed;
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        changed = owner != g_xuid;
        if (changed) {
            owner = g_xuid;
            token.clear();
            nextPoll = 0;
        }
        if (token.empty()) xbox = g_xblAuth;
    }
    if (g_ui && (!configured || changed)) {
        configured = true;
        g_ui->setOnlineLoftSnapshot({});
    }
    if (pending.valid()) {
        if (pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        auto response = pending.get();
        if (response.xuid == owner) {
            token = std::move(response.token);
            if (g_ui && (!response.snapshot.isNull() || token.empty()))
                g_ui->setOnlineLoftSnapshot(std::move(response.snapshot),sendEdit);
        }
    }
    if (now < nextPoll) return;
    nextPoll = now + 20000;
    if (owner.empty() || (token.empty() && xbox.empty())) return;
    pending = std::async(std::launch::async, [xuid = owner, bearer = token, xbox = std::move(xbox)] {
        net::Request request;
        request.method = "POST";
        request.url = std::string(PSBOX_LOFT_ECONOMY_ORIGIN) + (bearer.empty() ? "/v1/session" : "/v1/presence");
        request.headers = {{"Authorization", bearer.empty() ? xbox : "Bearer " + bearer}};
        request.privateCaPath = PSBOX_LOFT_CA_FILE;
        request.connectAddress = PSBOX_LOFT_CONNECT_ADDRESS;
        request.timeoutMs = 6000;
        auto response = net::perform(request);
        if (response.status == 401) return PresenceReply{xuid, {}};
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
                return PresenceReply{xuid, std::move(session), std::move(*body)};
            }
        }
        return PresenceReply{xuid, bearer};
    });
}

void stopLoftPresence() {
    if (pending.valid()) pending.get();
    token.clear();
    configured = false;
    owner.clear();
    nextPoll = 0;
}
}
