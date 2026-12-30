// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#pragma once

#include "app/app_state.h"
#include "app/library.h"
#include "auth/auth_manager.h"
#include "platform/platform.h"
#include "ui/strings.h"
#include "xcloud/gssv.h"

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
