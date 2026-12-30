// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// GeForce NOW GraphQL catalog client, tile mapper, and isolated library cache.
#pragma once

#include "auth/gfn_auth.h"
#include "ui/app_ui.h"
#include "xcloud/provider.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace xc::gfn {

struct GfnVariant {
    std::string appId;  // variant.id (numeric GFN appId passed to CloudMatch)
    std::string appStore;
    std::string osType;
    std::vector<std::string> supportedControls;
    bool owned = false;
    bool freeToPlay = false;
    std::string storeUrl;
    bool selected = false;
};

struct GfnGame {
    std::string cmsId;
    std::string appId;
    std::string title;
    std::string sortName;
    std::string publisherName;
    std::string description;
    std::vector<std::string> genres;

    std::string boxArtUrl;
    std::string heroUrl;
    std::string keyArtUrl;
    std::string tvBannerUrl;

    std::string storePlatform;
    std::string playType;
    std::string catalogType;
    bool freeToPlay = false;
    bool owned = false;
    bool selected = false;
    bool mouseKeyboard = false;

    std::vector<GfnVariant> variants;
};

std::string canonicalProductId(const std::string& cmsIdOrProductId);
std::string stripProductIdPrefix(const std::string& productId);
bool isGfnProductId(const std::string& productId);
bool matchesStoreFilter(const GfnGame& game, const std::string& storeFilter);
ui::GameTile toGameTile(const GfnGame& game, const provider::GfnTierPolicy& tierPolicy,
                        const std::string& storeFilter = {}, bool stripColdDetails = false);

struct GfnFreeThisWeekEntry {
    std::string cmsId;
    std::string store;         // "EPIC" | "STEAM" | "GOG"
    std::string variantAppId;
    std::string claimUrl;
};

struct GfnPriceResult {
    double list = 0.0;
    double msrp = 0.0;
    std::string currency;
    std::string storeUrl;
};

struct GfnAlsChallenge {
    std::string alsPlatform;              // "STEAM", "EPIC", "UPLAY", "XBOX", "GOG", "BATTLENET", "GAIJIN"
    std::string store;                    // lowercase canonical slug ("steam", "ubisoft", "gaijin", ...)
    std::string mode;                     // "loopback" | "device_code"
    std::string loginUrl;
    std::string deviceCode;
    std::string userCode;
    std::string verificationUri;
    std::string verificationUriComplete;
    int expiresIn = 0;
    int interval = 5;
    uint16_t loopbackPort = 0;
};

std::string storeToAlsPlatform(const std::string& store);
std::string alsPlatformToStore(const std::string& alsPlatform);
bool isStoreLinkingSupported(const std::string& storeOrPlatform);
bool isStoreSyncSupported(const std::string& storeOrPlatform);

// Queries public regional PC storefront APIs (Steam / GOG) with strict title matching
// to resolve live prices and direct store links for purchasable GFN titles.
// Returns true if the request completed without transport/network error; sets `found`
// to true when a matching priced listing was found.
bool fetchGfnPrice(const std::string& title, const std::string& storePlatform,
                   const std::string& market, GfnPriceResult& out, bool& found, std::string& err,
                   const std::string& storeUrl = {});

// Builds a clean store purchase/search URL for QR codes & desktop browser launch.
std::string buildGfnStorePurchaseUrl(const std::string& title, const std::string& storePlatform,
                                     const std::string& storeCountry = {});

class GfnClient {
public:
    explicit GfnClient(auth::GfnEndpoints endpoints = {});
    GfnClient(auth::GfnEndpoints endpoints, const auth::GfnProfile& profile);

    void setEndpoints(auth::GfnEndpoints endpoints) { endpoints_ = std::move(endpoints); }
    const auth::GfnEndpoints& endpoints() const { return endpoints_; }

    bool fetchCatalog(std::vector<GfnGame>& out, std::string& err,
                      const std::string& accessToken = {},
                      const std::string& vpcId = {},
                      const std::string& language = {},
                      const std::atomic<bool>* cancel = nullptr,
                      int pageSize = 200) const;

    bool fetchCatalog(const std::string& accessToken,
                      const std::string& vpcId,
                      const std::string& language,
                      std::vector<GfnGame>& out,
                      std::string& err,
                      const std::atomic<bool>* cancel = nullptr,
                      int pageSize = 200) const;

    bool fetchOwnedOverlay(const std::string& accessToken,
                           const std::string& vpcId,
                           const std::string& language,
                           std::vector<GfnGame>& games,
                           std::string& err,
                           const std::atomic<bool>* cancel = nullptr,
                           int pageSize = 200,
                           bool resetExistingOwnership = true) const;

    bool resolveRegion(const std::string& token, std::string& region, std::string& err,
                       std::vector<std::string>* streamingRegions = nullptr,
                       std::string* resolvedBaseUrl = nullptr) const;
    bool fetchUserAccountStores(const std::string& accessToken,
                                std::vector<std::string>& outStores,
                                std::string& err,
                                int* outSyncedGames = nullptr,
                                std::vector<provider::GfnLinkedStoreInfo>* outDetails = nullptr) const;
    static bool parseUserAccountStores(const std::string& responseBody,
                                       std::vector<std::string>& outStores,
                                       std::string& err,
                                       int* outSyncedGames = nullptr,
                                       std::vector<provider::GfnLinkedStoreInfo>* outDetails = nullptr);
    static bool parseAlsLinkedStores(const std::string& responseBody,
                                     std::vector<provider::GfnLinkedStoreInfo>& outDetails,
                                     std::string& err);
    bool fetchAlsLinkedStores(const std::string& alsToken,
                              std::vector<provider::GfnLinkedStoreInfo>& outDetails,
                              std::string& err) const;
    bool fetchAlsLinkedStore(const std::string& alsToken,
                             const std::string& storeOrPlatform,
                             provider::GfnLinkedStoreInfo& outInfo,
                             bool& outLinked,
                             std::string& err) const;
    bool linkStore(const std::string& alsToken,
                   const std::string& storeOrPlatform,
                   bool allowLoopback,
                   const std::function<void(const GfnAlsChallenge&)>& onChallenge,
                   const std::function<bool(const std::string& url)>& openUrl,
                   std::string& err,
                   const std::atomic<bool>* cancel = nullptr,
                   uint64_t loopbackTimeoutMs = 180000) const;
    bool syncStoreLibrary(const std::string& alsToken,
                          const std::string& storeOrPlatform,
                          std::string& err,
                          const std::atomic<bool>* cancel = nullptr,
                          uint64_t pollTimeoutMs = 15000) const;
    bool unlinkStore(const std::string& alsToken,
                     const std::string& storeOrPlatform,
                     std::string& err) const;
    static bool parseLibraryPanelIds(const std::string& responseBody,
                                     std::set<std::string>& outCmsIds,
                                     std::set<std::string>& outVariantIds);
    static bool parseCatalogPage(const std::string& responseBody,
                                 std::vector<GfnGame>& outGames,
                                 bool& outHasNextPage,
                                 std::string& outEndCursor,
                                 std::string& err);

private:
    bool fetchOwnedOverlayInternal(const std::string& preferredGraphqlUrl,
                                   bool allowFallback,
                                   const std::string& accessToken,
                                   const std::string& vpcId,
                                   const std::string& language,
                                   std::vector<GfnGame>& games,
                                   std::string& err,
                                   const std::atomic<bool>* cancel,
                                   int pageSize,
                                   bool resetExistingOwnership) const;
    bool shouldUseCatalogFallback() const;
    auth::GfnEndpoints endpoints_;
    std::string deviceId_;
};

class GfnCatalog {
public:
    void setCachePath(std::string path) { cachePath_ = std::move(path); }
    const std::string& cachePath() const { return cachePath_; }

    void setTierPolicy(provider::GfnTierPolicy policy);
    void setTier(provider::GfnTier tier);
    const provider::GfnTierPolicy& tierPolicy() const { return tierPolicy_; }

    void setStoreFilter(std::string storeFilter);
    const std::string& storeFilter() const { return storeFilter_; }

    void setFavorites(std::vector<std::string> favs) { favorites_ = std::move(favs); }
    void setPlaytime(const std::map<std::string, uint64_t>& playtime) { playtime_ = playtime; }
    void setExternalOwned(std::map<std::string, std::set<std::string>> ownedByStore);
    void setFreeThisWeek(std::vector<GfnFreeThisWeekEntry> items);
    void setPs4ForTest(int ps4) { ps4Override_ = ps4; }
    bool isPs4() const;

    // Copies cache path, tier, store filter, recents, favorites and playtime without duplicating games_.
    void copyMetadataFrom(const GfnCatalog& other);

    bool load(const GfnClient& client,
              const std::string& accessToken,
              const std::string& vpcId,
              const std::string& language,
              std::string& err,
              const std::atomic<bool>* cancel = nullptr,
              bool saveCacheNow = true);

    bool refreshOwned(const GfnClient& client,
                      const std::string& accessToken,
                      const std::string& vpcId,
                      const std::string& language,
                      std::string& err,
                      const std::atomic<bool>* cancel = nullptr,
                      bool saveCacheNow = true);

    void setGames(std::vector<GfnGame> games);
    void clear();

    bool loadCache();
    bool saveCache() const;

    int64_t cacheSavedAt() const { return cacheSavedAt_; }
    const std::string& cacheVpcId() const { return cacheVpcId_; }
    const std::string& cacheLanguage() const { return cacheLanguage_; }

    bool loaded() const { return loaded_; }
    bool empty() const { return games_.empty(); }
    size_t size() const { return games_.size(); }
    const std::vector<GfnGame>& games() const { return games_; }
    const std::vector<std::string>& recent() const { return recent_; }

    const GfnGame* findGame(const std::string& productIdOrCmsId, const std::string& titleId = {}) const;

    std::vector<ui::GameRow> rows() const;
    std::vector<ui::GameTile> owned() const;
    std::vector<ui::GameTile> purchasable() const;
    std::vector<ui::GameTile> searchPool() const;
    ui::GameTile tile(const std::string& productId, const std::string& titleId = {}) const;
    void recordRecent(const std::string& productIdOrTitleId);

private:
    void applyExternalOwnedLocked();

    std::string cachePath_;
    provider::GfnTierPolicy tierPolicy_ = provider::policyForTier(provider::GfnTier::Free);
    bool tierSetExplicitly_ = false;
    std::string storeFilter_;
    bool storeFilterSetExplicitly_ = false;

    std::vector<GfnGame> games_;
    std::vector<std::string> recent_;      // canonical "gfn:<cmsId>", newest first
    std::vector<std::string> favorites_;   // productIds (may include Xbox + GFN IDs)
    std::map<std::string, uint64_t> playtime_;
    std::map<std::string, std::set<std::string>> externalOwnedByStore_;
    std::vector<GfnFreeThisWeekEntry> freeThisWeek_;
    bool loaded_ = false;
    int64_t cacheSavedAt_ = 0;
    std::string cacheVpcId_;
    std::string cacheLanguage_;
    int ps4Override_ = -1;  // -1 = use platform::isPS4(), 0/1 = test override
};

}  // namespace xc::gfn
