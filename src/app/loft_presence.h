// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "app/updater.h"
#include "util/json.h"

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xc::app {

// The service derives this same key from the verified NVIDIA /userinfo sub.
// It is only an expected response key and profile filename, never proof of identity.
inline std::string loftGfnAccountId(const std::string& subject) {
    if (subject.empty() || subject.size() > 255) return {};
    for (unsigned char c : subject) if (c < 33 || c > 126) return {};
    return "gfn-" + sha256Hex(subject);
}

inline bool trustedLoftGfnOrigin(std::string_view origin, std::string_view privateCa,
                                 std::string_view addressOverride) {
    return origin == "https://psboxcloudgaming.duckdns.org:10443" &&
           privateCa.empty() && addressOverride.empty();
}

void setLoftGfnAccount(const std::string& subject, const std::string& accessToken);
std::string activeLoftAccountId();

struct LoftPresenceMeta {
    std::string platform;
    std::string subscription;
    bool streaming = false;
    std::string streamGame;
    std::string screen;
    std::string appVersion;
    std::string clientSessionId;
    bool dualScreen = false;
    std::vector<std::string> features;
    std::string objectActivity;
    std::string psboxDisplayName;
    std::string language;

    bool operator==(const LoftPresenceMeta& o) const {
        return platform == o.platform && subscription == o.subscription &&
               streaming == o.streaming && streamGame == o.streamGame &&
               screen == o.screen && appVersion == o.appVersion &&
               clientSessionId == o.clientSessionId && dualScreen == o.dualScreen &&
               features == o.features && objectActivity == o.objectActivity &&
               psboxDisplayName == o.psboxDisplayName && language == o.language;
    }
    bool operator!=(const LoftPresenceMeta& o) const { return !(*this == o); }
};

inline std::string loftTrimCollapsed(std::string_view raw, size_t maxBytes) {
    std::string out;
    out.reserve(raw.size() < maxBytes ? raw.size() : maxBytes);
    bool pendingSpace = false;
    for (unsigned char ch : raw) {
        if (ch <= 0x20 || ch == 0x7f) {
            if (!out.empty()) pendingSpace = true;
            continue;
        }
        if (pendingSpace) {
            out.push_back(' ');
            pendingSpace = false;
        }
        out.push_back(static_cast<char>(ch));
    }
    if (out.size() > maxBytes) {
        size_t cut = maxBytes;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
        out.resize(cut);
        while (!out.empty() && out.back() == ' ') out.pop_back();
    }
    return out;
}

inline std::string detectLoftPlatform(std::string_view rawPlatform, bool handheld, bool dualScreen = false) {
    std::string key;
    key.reserve(rawPlatform.size());
    for (unsigned char ch : rawPlatform) key.push_back(static_cast<char>(std::tolower(ch)));
    if (key == "playstation 5" || key == "ps5") return "PS5";
    if (key == "playstation 4" || key == "ps4") return "PS4";
    if (key == "steam deck" || key == "steamdeck" || key == "steam_deck") return "Steam Deck";
    if (key == "linux") return handheld ? "Steam Deck" : "Linux";
    if (key == "macos") return "macOS";
    if (key == "windows" || key == "win32") return "Windows";
    if (key == "android ds" || key == "android_ds" || key == "android-ds") return "Android DS";
    if (key == "android") return dualScreen ? "Android DS" : "Android";
    if (key == "ios" || key == "iphoneos" || key == "ipados") return "iOS";
    if (key == "nintendo switch" || key == "nintendo_switch" || key == "switch" || key == "nx") return "Nintendo Switch";
    if (key == "webos" || key == "lg webos" || key == "lg-webos" || key == "lg_webos") return "webOS";
    return {};
}

inline bool isAllowedLoftFeature(std::string_view feature) {
    static constexpr std::string_view kAllowed[] = {
        "gyro", "touch", "usbPad", "trophySync", "smartglass",
        "handheld", "dualScreen", "hdr", "hevc", "mic", "loftMusic",
    };
    for (auto allowed : kAllowed) {
        if (feature == allowed) return true;
    }
    return false;
}

inline std::string normalizeLoftSubscription(std::string_view rawSubscription) {
    std::string key;
    key.reserve(rawSubscription.size());
    for (unsigned char ch : rawSubscription) {
        if (ch == ' ' || ch == '-') key.push_back('_');
        else key.push_back(static_cast<char>(std::tolower(ch)));
    }
    while (!key.empty() && key.front() == '_') key.erase(key.begin());
    while (!key.empty() && key.back() == '_') key.pop_back();
    if (key == "ultimate") return "ultimate";
    if (key == "premium") return "premium";
    if (key == "standard") return "standard";
    if (key == "essential" || key == "core") return "essential";
    if (key == "pc") return "pc";
    if (key == "gamepass" || key == "game_pass") return "gamepass";
    if (key == "console") return "console";
    if (key == "remote_play") return "remote_play";
    return "free";
}

inline std::string formatLoftStreamGame(std::string_view titleName, std::string_view titleId, bool remotePlay) {
    const std::string cleanName = loftTrimCollapsed(titleName, 80);
    if (remotePlay) {
        if (cleanName.empty() || cleanName == "Xbox" || cleanName == "Remote Play") return "Remote Play";
        return loftTrimCollapsed("Remote Play · " + cleanName, 80);
    }
    if (!cleanName.empty()) return cleanName;
    const std::string cleanId = loftTrimCollapsed(titleId, 80);
    return cleanId.empty() ? "Cloud Gaming" : cleanId;
}

inline json::Value buildLoftPresencePayload(const LoftPresenceMeta& meta) {
    json::Value payload = json::Value::object();
    if (!meta.screen.empty()) payload.set("screen", meta.screen);
    if (!meta.appVersion.empty()) payload.set("appVersion", meta.appVersion);
    if (!meta.platform.empty()) payload.set("platform", meta.platform);
    if (!meta.subscription.empty()) payload.set("subscription", meta.subscription);
    if (!meta.clientSessionId.empty()) payload.set("clientSessionId", meta.clientSessionId);
    payload.set("dualScreen", meta.dualScreen);
    payload.set("objectActivity", meta.objectActivity);
    if (!meta.psboxDisplayName.empty()) payload.set("psboxDisplayName", meta.psboxDisplayName);
    if (!meta.language.empty()) payload.set("language", meta.language);
    if (!meta.features.empty()) {
        auto featuresArr = json::Value::array();
        for (const auto& f : meta.features) {
            if (!isAllowedLoftFeature(f)) continue;
            bool dup = false;
            for (const auto& existing : featuresArr.items()) {
                if (existing.str() == f) { dup = true; break; }
            }
            if (!dup) {
                featuresArr.push(f);
                if (featuresArr.size() >= 16) break;
            }
        }
        if (!featuresArr.items().empty()) payload.set("features", std::move(featuresArr));
    }
    if (meta.streaming) {
        payload.set("activity", "streaming");
        if (!meta.streamGame.empty()) payload.set("streamGame", meta.streamGame);
    }
    return payload;
}

struct LoftPresenceReply {
    std::string xuid;
    std::string sentBearer;
    std::string token;
    std::string etag;
    std::string staticEtag;
    uint64_t generation = 0;
    int httpStatus = 0;
    int retryAfterSec = 0;
    bool notModified = false;
    bool isDelta = false;
    json::Value snapshot{};
};

inline void appendLoftPresenceHeaders(std::vector<std::pair<std::string, std::string>>& headers,
                                      const std::string& bearer, const std::string& knownEtag,
                                      const std::string& knownStaticEtag) {
    headers.emplace_back("Accept-Encoding", "gzip");
    if (!bearer.empty() && !knownEtag.empty()) {
        headers.emplace_back("If-None-Match", knownEtag);
        if (!knownStaticEtag.empty()) {
            headers.emplace_back("X-PSBox-Presence-Delta", "1");
            headers.emplace_back("X-PSBox-Static-ETag", knownStaticEtag);
        }
    }
}

inline LoftPresenceReply parseLoftPresenceReply(const std::string& xuid, const std::string& bearer,
                                                int status, const std::string& bodyText,
                                                const std::string& respEtag, const std::string& respStaticEtag,
                                                const std::string& knownEtag, const std::string& knownStaticEtag,
                                                uint64_t generation = 0) {
    if (status == 401) {
        LoftPresenceReply unauth;
        unauth.xuid = xuid;
        unauth.sentBearer = bearer;
        unauth.generation = generation;
        unauth.httpStatus = status;
        return unauth;
    }
    if (status == 304 && !bearer.empty()) {
        LoftPresenceReply nm;
        nm.xuid = xuid;
        nm.sentBearer = bearer;
        nm.token = bearer;
        nm.etag = respEtag.empty() ? knownEtag : respEtag;
        nm.staticEtag = respStaticEtag.empty() ? knownStaticEtag : respStaticEtag;
        nm.generation = generation;
        nm.httpStatus = status;
        nm.notModified = true;
        return nm;
    }
    if (status >= 200 && status < 300) {
        auto body = json::parse(bodyText);
        if (body && (*body)["delta"].asBool() && (*body)["xuid"].str() == xuid && !bearer.empty()) {
            LoftPresenceReply dr;
            dr.xuid = xuid;
            dr.sentBearer = bearer;
            dr.token = bearer;
            dr.etag = respEtag;
            dr.staticEtag = respStaticEtag.empty() ? knownStaticEtag : respStaticEtag;
            dr.generation = generation;
            dr.httpStatus = status;
            dr.isDelta = true;
            dr.snapshot = std::move(*body);
            return dr;
        }
        if (body && (*body)["xuid"].str() == xuid && (*body)["gold"].isNumber() &&
            (*body)["placements"].isArray() && (*body)["inventory"].isObject() &&
            (*body)["collection"].isObject() && (*body)["decks"].isArray()) {
            auto session = bearer.empty() ? (*body)["token"].str() : bearer;
            body->set("token", {});
            LoftPresenceReply full;
            full.xuid = xuid;
            full.sentBearer = bearer;
            full.token = std::move(session);
            full.etag = respEtag;
            full.staticEtag = respStaticEtag;
            full.generation = generation;
            full.httpStatus = status;
            full.snapshot = std::move(*body);
            return full;
        }
    }
    LoftPresenceReply failed;
    failed.xuid = xuid;
    failed.sentBearer = bearer;
    failed.token = bearer;
    failed.generation = generation;
    failed.httpStatus = status;
    return failed;
}

struct LoftPresenceSyncCache {
    enum class Outcome {
        Failed,
        NotModified,
        SnapshotReady,
        NeedRefetch,
    };

    std::string etag;
    std::string staticEtag;
    json::Value snapshot{};
    uint64_t generation = 0;

    void reset() {
        etag.clear();
        staticEtag.clear();
        snapshot = {};
        ++generation;
    }

    Outcome apply(const std::string& ownerXuid, LoftPresenceReply& response) {
        if (response.notModified) {
            if (response.generation != generation) return Outcome::NeedRefetch;
            if (!response.etag.empty()) etag = std::move(response.etag);
            if (!response.staticEtag.empty()) staticEtag = std::move(response.staticEtag);
            return Outcome::NotModified;
        }
        if (response.isDelta) {
            if (response.generation == generation && !snapshot.isNull() &&
                snapshot["xuid"].str() == ownerXuid) {
                for (const auto& [k, v] : response.snapshot.members()) {
                    if (k == "delta") continue;
                    snapshot.set(k, v);
                }
                etag = std::move(response.etag);
                if (!response.staticEtag.empty()) staticEtag = std::move(response.staticEtag);
                response.snapshot = snapshot;
                return Outcome::SnapshotReady;
            }
            reset();
            return Outcome::NeedRefetch;
        }
        if (!response.snapshot.isNull()) {
            if (response.generation != generation) return Outcome::NeedRefetch;
            etag = std::move(response.etag);
            staticEtag = std::move(response.staticEtag);
            snapshot = response.snapshot;
            return Outcome::SnapshotReady;
        }
        return Outcome::Failed;
    }
};

// Blocking signaling request. Call from a worker, never the UI or media threads.
bool loftRtcAccountReady();
json::Value requestLoftRtc(const json::Value& payload);
void pollLoftPresence();
void pauseLoftPresence();
void nudgeLoftPresencePoll();
void stopLoftPresence();

}  // namespace xc::app
