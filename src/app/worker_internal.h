// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#pragma once

#include "app/app_state.h"
#include "app/library.h"
#include "auth/auth_manager.h"
#include "platform/platform.h"
#include "ui/strings.h"
#include "xcloud/gssv.h"
#include "xcloud/provider.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace xc::app {

extern std::atomic<bool> g_stopHydration;
extern platform::Thread g_hydrationThread;
void stopHydration();

extern bool g_probing;
extern std::string g_afterProbeAlias;
extern bool g_gameClosedOnServer;
extern std::map<std::string, std::string> g_regionFallback;
extern std::shared_ptr<app::Library> s_library;
extern std::mutex s_libraryMutex;
extern int64_t s_playtimeRemainingSeconds;
extern std::string g_xblAuth;
extern std::string g_xuid;
extern std::string g_subscription;

bool keepSignedIn(auth::AuthManager& am, xcloud::GssvClient& gssv, std::string& err, bool force = false);

constexpr uint32_t gfnMaxBitrateBps(int mbps, uint32_t deviceCapBps = 0) {
    if (mbps == -1 || mbps >= 100) return 75000000u;
    if (mbps > 0) return static_cast<uint32_t>(std::clamp(mbps, 5, 75)) * 1000000u;
    return (deviceCapBps > 0) ? std::min(40000000u, deviceCapBps) : 40000000u;
}

constexpr uint32_t gfnAutoBitrateForMode(int height, int fps, bool isHq = false) {
    if (height >= 2160) return fps >= 120 ? 75000000u : 60000000u;
    if (height >= 1440) return fps >= 120 ? 55000000u : 45000000u;
    if (height <= 720) return 15000000u;
    if (fps >= 120) return 50000000u;
    return isHq ? 45000000u : 40000000u;
}

constexpr uint32_t gfnMaxBitrateBpsForMode(int mbps, uint32_t deviceCapBps, int height, int fps, bool isHq = false) {
    if (mbps == -1 || mbps >= 100) return 75000000u;
    if (mbps > 0) return static_cast<uint32_t>(std::clamp(mbps, 5, 75)) * 1000000u;
    const uint32_t autoBps = gfnAutoBitrateForMode(height, fps, isHq);
    return (deviceCapBps > 0) ? std::min(autoBps, deviceCapBps) : autoBps;
}

struct GfnStreamTarget {
    int width = 1920;
    int height = 1080;
    int fps = 60;
    uint32_t maxBitrateBps = 40000000u;
};

inline GfnStreamTarget resolveGfnStreamTarget(std::string_view res, int fpsLimit, int bitrateMbps,
                                              provider::GfnTier tier, uint32_t deviceCapBps = 0,
                                              bool supportsHighRes = true, int physH = 0) {
    const auto policy = provider::policyForTier(tier);
    const bool isHq = (res == "1080p-hq");
    int w = 1920;
    int h = 1080;
    if (res == "720p") {
        w = 1280;
        h = 720;
    } else if (res == "1440p") {
        w = 2560;
        h = 1440;
    } else if (res == "4k" || res == "2160p") {
        w = 3840;
        h = 2160;
    } else if (res == "best") {
        if (physH > 0 && physH <= 540) {
            w = 1280;
            h = 720;
        } else {
            w = policy.maxWidth;
            h = policy.maxHeight;
        }
    }
    if (!supportsHighRes && h > 1080) {
        w = 1920;
        h = 1080;
    }
    w = std::min(w, policy.maxWidth);
    h = std::min(h, policy.maxHeight);
    // Unlimited (fpsLimit <= 0) unlocks the tier's full maxFps (120 on Ultimate, 60 on Free/Priority).
    const int fps = (fpsLimit > 0) ? std::clamp(fpsLimit, 30, policy.maxFps) : policy.maxFps;
    const uint32_t maxBitrate = gfnMaxBitrateBpsForMode(bitrateMbps, deviceCapBps, h, fps, isHq);
    return GfnStreamTarget{w, h, fps, maxBitrate};
}

inline bool gfnAccountLinked(const ui::GameTile& game) {
    // A purchase on another store does not imply ownership of the selected app.
    for (const auto& variant : game.storeVariants) {
        if (variant.appId == game.titleId) return variant.owned;
    }
    return !game.purchasable && !game.freeToPlay;
}

inline std::string formatAbnormalStreamEnd(bool startedPlayback, const std::string& reason) {
    return "ERROR: " + ui::trf(startedPlayback ? ui::Str::StreamDisconnected : ui::Str::StreamFailed, reason);
}

std::string play(auth::AuthManager& am, xcloud::GssvClient& gssv, const ui::GameTile& game, bool& failed,
                 const std::string& overrideRegion = {});
void loadLibrary(auth::AuthManager& am, xcloud::GssvClient& gssv, bool forceRefresh = false);
bool checkForUpdate(bool quiet = false);
void runUpdate();
void skipOfferedUpdate();
void runSignInCheck(auth::AuthManager& am, xcloud::GssvClient& gssv, bool enablePreview);
void runNetworkTest(xcloud::GssvClient& gssv);
void runTrophySync(auth::AuthManager& am, xcloud::GssvClient& gssv, bool forceFetchIcons = false);
void runRemoveTrophies();

}  // namespace xc::app
