// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Zero-friction third-party storefront library sync (Epic Games, GOG) and
// weekly free-giveaway feeds (Epic, Steam, GOG) for GeForce NOW.
#pragma once

#include "gfn/gfn_client.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace xc::gfn {

struct StoreOwnedEntry {
    std::string title;
    std::string slug;
    std::string storeAppId;
};

struct FreeGiveawayItem {
    std::string store;       // "EPIC" | "STEAM" | "GOG"
    std::string title;
    std::string slug;
    std::string storeAppId;
    std::string claimUrl;
};

struct EpicSyncCreds {
    std::string accountId;
    std::string displayName;
    std::string deviceId;
    std::string secret;
    std::string refreshToken;
    uint64_t lastSyncMs = 0;

    bool hasAnyCredential() const {
        return (!accountId.empty() && !deviceId.empty() && !secret.empty()) ||
               !refreshToken.empty();
    }
    void wipe();
};

struct GogSyncCreds {
    std::string userId;
    std::string refreshToken;
    uint64_t lastSyncMs = 0;

    bool hasAnyCredential() const { return !refreshToken.empty(); }
    void wipe();
};

struct ExternalOwnedCache {
    // Keyed by normalized uppercase store token (e.g. "EPIC", "GOG", "EA", "UPLAY", "STEAM", "XBOX").
    std::map<std::string, std::set<std::string>> cmsIdsByStore;
    std::map<std::string, uint64_t> lastSyncMsByStore;
};

// --- Normalization & matching helpers ---------------------------------------
std::string normalizeTitleForMatch(std::string_view raw);
std::string normalizeStoreKey(std::string_view raw);
std::string extractSteamAppIdFromUrl(const std::string& url);
std::string extractGogSlugFromUrl(const std::string& url);
std::string extractEpicSlugFromUrl(const std::string& url);

// Matches owned entries strictly against GFN games that have a variant in `targetStore`.
std::set<std::string> matchOwnedGamesToGfn(const std::vector<GfnGame>& catalog,
                                           const std::string& targetStore,
                                           const std::vector<StoreOwnedEntry>& owned);

// Matches free giveaway items strictly against GFN games that have a variant in `item.store`.
std::vector<GfnFreeThisWeekEntry> matchFreeGiveawaysToGfn(const std::vector<GfnGame>& catalog,
                                                          const std::vector<FreeGiveawayItem>& giveaways);

// --- Epic Games sync (deviceAuthorization -> permanent device_auth -> library-service) ---
bool parseEpicLibraryPage(const std::string& responseBody,
                          std::vector<StoreOwnedEntry>& outEntries,
                          std::string& outNextCursor,
                          std::set<std::string>* seenNamespaces = nullptr);

bool authenticateEpicDeviceCode(bool allowOpenBrowser,
                                const std::function<void(const GfnAlsChallenge&)>& onChallenge,
                                const std::function<bool(const std::string& url)>& openUrl,
                                EpicSyncCreds& outCreds,
                                std::vector<StoreOwnedEntry>& outOwned,
                                std::string& err,
                                const std::atomic<bool>* cancel = nullptr,
                                uint64_t maxWaitMs = 600000);

bool syncEpicWithCreds(EpicSyncCreds& creds,
                       std::vector<StoreOwnedEntry>& outOwned,
                       bool& outCredsUpdated,
                       bool& outAuthRejected,
                       std::string& err,
                       const std::atomic<bool>* cancel = nullptr);

bool loadEpicSyncCreds(const std::string& path, EpicSyncCreds& out);
bool saveEpicSyncCreds(const std::string& path, const EpicSyncCreds& creds);
bool clearEpicSyncCreds(const std::string& path);

// --- GOG sync (OAuth auto-callback -> refresh_token -> embed/api.gog.com) ---
std::string buildGogAuthUrl(const std::string& redirectUri, const std::string& state);
bool exchangeGogCode(const std::string& code,
                     const std::string& redirectUri,
                     GogSyncCreds& outCreds,
                     std::string& outAccessToken,
                     std::string& err);
bool refreshGogToken(GogSyncCreds& creds,
                     std::string& outAccessToken,
                     bool& outAuthRejected,
                     std::string& err);
bool parseGogOwnedIds(const std::string& responseBody, std::vector<std::string>& outIds);
bool parseGogProductsBatch(const std::string& responseBody, std::vector<StoreOwnedEntry>& outEntries);
bool fetchGogOwnedLibrary(const std::string& accessToken,
                          std::vector<StoreOwnedEntry>& outEntries,
                          std::string& err,
                          const std::atomic<bool>* cancel = nullptr);

bool loadGogSyncCreds(const std::string& path, GogSyncCreds& out);
bool saveGogSyncCreds(const std::string& path, const GogSyncCreds& creds);
bool clearGogSyncCreds(const std::string& path);

// --- Free This Week giveaway feeds (Epic, Steam, GOG) -----------------------
bool parseEpicFreePromotions(const std::string& responseBody, std::vector<FreeGiveawayItem>& outItems);
bool parseSteamFreeSpecials(const std::string& responseBody, std::vector<FreeGiveawayItem>& outItems);
bool parseGogFreeCatalog(const std::string& responseBody, std::vector<FreeGiveawayItem>& outItems);
bool fetchFreeThisWeekGiveaways(std::vector<FreeGiveawayItem>& outItems,
                                const std::atomic<bool>* cancel = nullptr);

// --- External owned cache persistence (gfn_synced_owned.json) ---------------
uint64_t wallClockMs();
bool loadExternalOwnedCache(const std::string& path, ExternalOwnedCache& out);
bool saveExternalOwnedCache(const std::string& path, const ExternalOwnedCache& cache);

}  // namespace xc::gfn
