// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "util/json.h"

#include <cctype>
#include <string>
#include <string_view>

namespace xc::app {

struct LoftPresenceMeta {
    std::string platform;
    std::string subscription;
    bool streaming = false;
    std::string streamGame;
    std::string screen;
    std::string appVersion;

    bool operator==(const LoftPresenceMeta& o) const {
        return platform == o.platform && subscription == o.subscription &&
               streaming == o.streaming && streamGame == o.streamGame && screen == o.screen && appVersion == o.appVersion;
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

inline std::string detectLoftPlatform(std::string_view rawPlatform, bool handheld) {
    std::string key;
    key.reserve(rawPlatform.size());
    for (unsigned char ch : rawPlatform) key.push_back(static_cast<char>(std::tolower(ch)));
    if (key == "playstation 5" || key == "ps5") return "PS5";
    if (key == "playstation 4" || key == "ps4") return "PS4";
    if (key == "steam deck" || key == "steamdeck" || key == "steam_deck") return "Steam Deck";
    if (key == "linux") return handheld ? "Steam Deck" : "Linux";
    if (key == "macos") return "macOS";
    if (key == "windows" || key == "win32") return "Windows";
    if (key == "android") return "Android";
    return {};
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
    if (meta.streaming) {
        payload.set("activity", "streaming");
        if (!meta.streamGame.empty()) payload.set("streamGame", meta.streamGame);
    }
    return payload;
}

void pollLoftPresence();
void pauseLoftPresence();
void nudgeLoftPresencePoll();
void stopLoftPresence();

}  // namespace xc::app
