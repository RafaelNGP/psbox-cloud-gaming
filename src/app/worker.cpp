// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The worker thread: sign-in, the library, the account's consoles, and
// playing a title (queue -> /connect -> Provisioned -> StreamPlayer). It
// owns AuthManager and the GssvClients and does all the network work.
#include <cstdint>
#include "app/worker_internal.h"

#include "app/autoplay.h"
#include "app/catalog_composer.h"
#include "app/crash_guard.h"
#include "app/loft_presence.h"
#include "app/price_loop.h"
#include "app/shell.h"
#include "app/stream_player.h"
#include "app/update_check.h"
#include "app/web_server.h"
#include "auth/account_seal.h"
#include "auth/gfn_auth.h"
#include "gfn/gfn_client.h"
#include "gfn/gfn_session.h"
#include "gfn/store_sync.h"
#include "net/http.h"
#include "platform/platform.h"
#include "ui/cloud_time.h"
#include "ui/strings.h"
#include "util/log.h"
#include "xcloud/catalog.h"
#include "xcloud/purchase.h"
#include "xcloud/regions.h"
#include "trophy/trophy_registry.h"
#include "trophy/trophy_rules.h"
#include "trophy/trophy_sync.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <map>
#include <memory>
#include <random>
#include <thread>
#include <unordered_set>
#include "util/fs.h"
#include <vector>

namespace xc::app {

// Background catalog hydration (hero art, descriptions).
std::atomic<bool> g_stopHydration{false};
platform::Thread g_hydrationThread;

namespace {
platform::Thread s_updateThread;
std::atomic<bool> s_updateCheckRunning{false};
std::atomic<uint64_t> s_lastUpdateAttemptMs{0};
std::atomic<bool> s_lastUpdateSucceeded{false};
std::atomic<int> s_updateFailures{0};

void maybeScheduleUpdateCheck(bool quiet) {
    if (!g_autoplay.title.empty() && g_autoplay.title != "UPDATE" && g_autoplay.updateFeed.empty()) return;
    if (s_updateCheckRunning.load(std::memory_order_acquire)) return;
    const uint64_t now = platform::nowMs();
    if (!shouldRecheckUpdate(now, s_lastUpdateAttemptMs.load(std::memory_order_relaxed),
                             s_lastUpdateSucceeded.load(std::memory_order_relaxed),
                             s_updateFailures.load(std::memory_order_relaxed))) {
        return;
    }
    s_updateThread.join();
    s_updateCheckRunning.store(true, std::memory_order_release);
    s_lastUpdateAttemptMs.store(now, std::memory_order_relaxed);
    if (!platform::startThread(s_updateThread, [quiet] {
        platform::setThreadAffinity(platform::ThreadRole::Worker, "xcloud_upd");
        const bool ok = checkForUpdate(quiet);
        s_lastUpdateSucceeded.store(ok, std::memory_order_relaxed);
        if (ok) {
            s_updateFailures.store(0, std::memory_order_relaxed);
        } else {
            s_updateFailures.fetch_add(1, std::memory_order_relaxed);
        }
        s_lastUpdateAttemptMs.store(platform::nowMs(), std::memory_order_relaxed);
        s_updateCheckRunning.store(false, std::memory_order_release);
    }, 512u << 10)) {
        s_updateCheckRunning.store(false, std::memory_order_release);
    }
}
}  // namespace

void stopHydration() {
    g_stopHydration = true;
    if (g_hydrationThread.joinable()) g_hydrationThread.join();
}

// This stream measures the tallest picture its kind delivers (asked for the
// top tier), then asks for g_afterProbeAlias if not empty.
bool g_probing = false;
std::string g_afterProbeAlias;

// Set by stream(): the game quit on the server before its first frame.
bool g_gameClosedOnServer = false;
// Titles that would not start in the automatic region, and where they did
// (for the rest of this run).
std::map<std::string, std::string> g_regionFallback;
std::shared_ptr<app::Library> s_library;
std::shared_ptr<gfn::GfnCatalog> s_gfnCatalog;
std::mutex s_libraryMutex;

std::string playGfn(auth::GfnAuthManager& gfnAm, const ui::GameTile& game, bool& failed);
void publishCurrentCatalog();

std::string g_gfnStoreArg;
GfnProviderRollback g_gfnProviderRollback;
std::atomic<bool> g_gfnLinkCancel{false};

namespace {

bool isNoInternetError(const std::string& err) {
    return err.find("No internet connection") != std::string::npos ||
           !platform::hasInternetConnection();
}

const char* networkLookupMessage(const std::string& err) {
    if (!platform::isPS5() && !platform::isPS4() && isNoInternetError(err)) {
        return ui::tr(ui::Str::NoInternetConnection);
    }
    if (platform::isPS5()) return ui::tr(ui::Str::DnsBlockedNanoDns);
    if (platform::isPS4()) return ui::tr(ui::Str::DnsLookupFailedPs4);
    return ui::tr(ui::Str::DnsLookupFailedGeneric);
}

bool isDnsOrSinkholeError(const std::string& err) {
    return err.find("DNS lookup failed") != std::string::npos ||
           err.find("0x8041013d") != std::string::npos ||
           err.find("0x804101e1") != std::string::npos;
}

std::string gfnTierLabel(provider::GfnTier tier) {
    switch (tier) {
    case provider::GfnTier::Ultimate: return "Ultimate";
    case provider::GfnTier::Priority: return "Priority";
    case provider::GfnTier::Free: return "Free";
    default: return "Free";
    }
}

void computeGfnCatalogOwnedCounts(const gfn::GfnCatalog* cat, int& outOwnedTotal,
                                  std::map<std::string, int>& outByStore) {
    outOwnedTotal = 0;
    outByStore.clear();
    if (!cat) return;
    for (const auto& g : cat->games()) {
        bool anyVariantOwned = false;
        std::unordered_set<std::string> gameStores;
        for (const auto& v : g.variants) {
            if (!v.owned) continue;
            anyVariantOwned = true;
            const std::string slug = normalizeGfnStore(v.appStore);
            if (!slug.empty()) gameStores.insert(slug);
        }
        const bool isOwned = anyVariantOwned || g.owned;
        if (!isOwned) continue;
        ++outOwnedTotal;
        if (!anyVariantOwned && !g.storePlatform.empty()) {
            const std::string slug = normalizeGfnStore(g.storePlatform);
            if (!slug.empty()) gameStores.insert(slug);
        }
        for (const auto& slug : gameStores) {
            ++outByStore[slug];
        }
    }
}

std::vector<provider::GfnLinkedStoreInfo> fallbackStoreDetailsFromSlugs(
    const std::vector<std::string>& linkedSlugs) {
    struct Meta { const char* store; const char* als; const char* label; };
    static constexpr Meta kStores[] = {
        {"steam",     "STEAM",     "Steam"},
        {"epic",      "EPIC",      "Epic Games"},
        {"ubisoft",   "UPLAY",     "Ubisoft"},
        {"xbox",      "XBOX",      "Xbox"},
        {"gog",       "GOG",       "GOG"},
        {"battlenet", "BATTLENET", "Battle.net"},
        {"gaijin",    "GAIJIN",    "Gaijin"},
    };
    std::vector<provider::GfnLinkedStoreInfo> out;
    out.reserve(sizeof(kStores) / sizeof(kStores[0]));
    for (const auto& m : kStores) {
        provider::GfnLinkedStoreInfo info;
        info.store = m.store;
        info.alsPlatform = m.als;
        info.displayName = m.label;
        info.linkingSupported = true;
        info.syncSupported = gfn::isStoreSyncSupported(m.store);
        info.linked = std::find(linkedSlugs.begin(), linkedSlugs.end(), m.store) != linkedSlugs.end();
        out.push_back(std::move(info));
    }
    return out;
}

void syncUiAccountStatus() {
    if (!g_ui) return;
    const AccountStatusSnapshot snap = accountStatusSnapshot();
    ui::AccountUiStatus st;
    st.xboxConnected = snap.xboxConnected;
    st.xboxNeedsReauth = snap.xboxNeedsReauth;
    st.xboxGamertag = snap.xboxGamertag;
    st.xboxXuid = snap.xboxXuid;
    st.xboxSubscription = snap.xboxSubscription;
    st.gfnConnected = snap.gfnConnected;
    st.gfnConnecting = snap.gfnConnecting;
    st.gfnNeedsReauth = snap.gfnNeedsReauth;
    st.gfnDisplayName = snap.gfnDisplayName;
    st.gfnUserId = snap.gfnUserId;
    st.gfnTier = snap.gfnTier;
    st.gfnMaxSessionSeconds = snap.gfnMaxSessionSeconds;
    st.gfnProviderName = snap.gfnProviderName;
    st.gfnLinkedStores = snap.gfnLinkedStores;
    st.gfnLinkedStoreDetails = snap.gfnLinkedStoreDetails;
    st.gfnSyncedGamesTotal = snap.gfnSyncedGamesTotal;
    st.gfnLinkableStoreCount = snap.gfnLinkableStoreCount;
    st.gfnStoreLink = snap.gfnStoreLink;
    st.psboxDisplayName = snap.psboxDisplayName;
    st.psboxUserId = snap.psboxUserId;
    g_ui->setAccountStatus(st);
}

void publishComposed(const app::Library* libPtr, const gfn::GfnCatalog* gfnPtr,
                     bool loadingActive = false, size_t loadingDone = 0, size_t loadingTotal = 0) {
    if (!g_ui) return;
    const AccountStatusSnapshot snap = accountStatusSnapshot();
    // Xbox can publish the offline library during a transient network failure.
    // A rejected credential must never re-enable either provider via its cache.
    const bool xboxConn = !snap.xboxNeedsReauth && (snap.xboxConnected || libPtr != nullptr);
    CatalogComposer composer(libPtr, gfnPtr, xboxConn, snap.gfnConnected && !snap.gfnNeedsReauth);
    g_ui->setCatalogState(composer.rows(), composer.owned(), composer.purchasable(),
                          composer.ownedKnown(), composer.gamePassMember(),
                          composer.gamePassSearchPool(),
                          composer.librarySearchPool(/*includeGfn=*/!composer.hasGfn()),
                          loadingActive, loadingDone, loadingTotal);
    g_ui->setFreeTierSession(composer.hasXbox() ? libPtr->freeTierSessionSeconds() : 0);
}

std::mutex s_externalOwnedMutex;
std::vector<gfn::FreeGiveawayItem> s_cachedGiveaways;
uint64_t s_lastGiveawayFetchMs = 0;
constexpr uint64_t kGiveawayRefreshMs = 3600ull * 1000ull;
constexpr uint64_t kStoreBgResyncMs = 6ull * 3600ull * 1000ull;

std::string makeOAuthStateToken() {
    static constexpr char kHex[] = "0123456789abcdef";
    std::random_device rd;
    std::string out;
    out.reserve(32);
    for (int i = 0; i < 16; ++i) {
        const unsigned b = rd() & 0xFFu;
        out.push_back(kHex[(b >> 4) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

void applyExternalOwnedAndGiveaways(gfn::GfnCatalog* cat) {
    if (!cat) return;
    gfn::ExternalOwnedCache extCache;
    gfn::loadExternalOwnedCache(gfnSyncedOwnedPath(), extCache);
    if (!extCache.cmsIdsByStore.empty()) {
        cat->setExternalOwned(extCache.cmsIdsByStore);
    }
    std::vector<gfn::FreeGiveawayItem> giveaways;
    {
        std::lock_guard<std::mutex> lock(s_externalOwnedMutex);
        giveaways = s_cachedGiveaways;
    }
    if (!giveaways.empty() && !cat->games().empty()) {
        cat->setFreeThisWeek(gfn::matchFreeGiveawaysToGfn(cat->games(), giveaways));
    }
}

void persistAndApplyStoreOwned(const std::string& rawStore,
                               const std::set<std::string>& matchedCmsIds,
                               uint64_t syncedAtMs,
                               bool mergeWithExisting) {
    const std::string storeKey = gfn::normalizeStoreKey(rawStore);
    if (storeKey.empty()) return;
    gfn::ExternalOwnedCache extCache;
    {
        std::lock_guard<std::mutex> lock(s_externalOwnedMutex);
        gfn::loadExternalOwnedCache(gfnSyncedOwnedPath(), extCache);
        if (mergeWithExisting) {
            auto& dst = extCache.cmsIdsByStore[storeKey];
            dst.insert(matchedCmsIds.begin(), matchedCmsIds.end());
        } else {
            extCache.cmsIdsByStore[storeKey] = matchedCmsIds;
        }
        extCache.lastSyncMsByStore[storeKey] = syncedAtMs;
        gfn::saveExternalOwnedCache(gfnSyncedOwnedPath(), extCache);
    }
    std::shared_ptr<gfn::GfnCatalog> updated;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        if (s_gfnCatalog) {
            updated = std::make_shared<gfn::GfnCatalog>(*s_gfnCatalog);
            updated->setExternalOwned(extCache.cmsIdsByStore);
            s_gfnCatalog = updated;
        }
    }
    if (updated) publishCurrentCatalog();
}

void clearDirectStoreData(const std::string& rawStore) {
    const std::string storeKey = gfn::normalizeStoreKey(rawStore);
    if (storeKey == "EPIC") gfn::clearEpicSyncCreds(epicSyncCredsPath());
    else if (storeKey == "GOG") gfn::clearGogSyncCreds(gogSyncCredsPath());
    std::lock_guard<std::mutex> lock(s_externalOwnedMutex);
    gfn::ExternalOwnedCache extCache;
    if (gfn::loadExternalOwnedCache(gfnSyncedOwnedPath(), extCache)) {
        extCache.cmsIdsByStore.erase(storeKey);
        extCache.lastSyncMsByStore.erase(storeKey);
        gfn::saveExternalOwnedCache(gfnSyncedOwnedPath(), extCache);
    }
}

void refreshGiveawaysIfNeeded(const std::atomic<bool>* cancel) {
    const uint64_t now = platform::nowMs();
    bool needFetch = false;
    {
        std::lock_guard<std::mutex> lock(s_externalOwnedMutex);
        needFetch = (s_lastGiveawayFetchMs == 0 || now - s_lastGiveawayFetchMs >= kGiveawayRefreshMs);
    }
    if (!needFetch) return;
    if (cancel && cancel->load()) return;

    std::vector<gfn::FreeGiveawayItem> fetched;
    const bool ok = gfn::fetchFreeThisWeekGiveaways(fetched, cancel);
    {
        std::lock_guard<std::mutex> lock(s_externalOwnedMutex);
        s_lastGiveawayFetchMs = platform::nowMs();
        if (ok) s_cachedGiveaways = fetched;
    }
    if (!ok) return;

    std::shared_ptr<gfn::GfnCatalog> updated;
    size_t matchedCount = 0;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        if (s_gfnCatalog && !s_gfnCatalog->games().empty()) {
            auto matched = gfn::matchFreeGiveawaysToGfn(s_gfnCatalog->games(), fetched);
            matchedCount = matched.size();
            updated = std::make_shared<gfn::GfnCatalog>(*s_gfnCatalog);
            updated->setFreeThisWeek(std::move(matched));
            s_gfnCatalog = updated;
        }
    }
    XC_LOGI("gfn giveaways: fetched %zu free items, matched %zu in GFN catalog",
            fetched.size(), matchedCount);
    if (updated) publishCurrentCatalog();
}

void updateGfnStatusFromAuth(const auth::GfnAuthManager& gfnAm, bool connected, bool needsReauth,
                             const gfn::GfnCatalog* catalogOverride = nullptr);

bool runEpicDirectSync(auth::GfnAuthManager& gfnAm,
                       bool interactiveAllowed,
                       const std::function<void(const gfn::GfnAlsChallenge&)>& onChallenge,
                       const std::atomic<bool>* cancel,
                       int& outMatchedCount,
                       std::string& err) {
    outMatchedCount = 0;
    err.clear();
    std::shared_ptr<gfn::GfnCatalog> cat;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        cat = s_gfnCatalog;
    }
    if (!cat || cat->games().empty()) {
        err = "GFN catalog not loaded yet";
        return false;
    }

    gfn::EpicSyncCreds creds;
    const bool hadSaved = gfn::loadEpicSyncCreds(epicSyncCredsPath(), creds);
    std::vector<gfn::StoreOwnedEntry> owned;
    bool ok = false;
    bool credsUpdated = false;
    bool authRejected = false;

    if (hadSaved) {
        ok = gfn::syncEpicWithCreds(creds, owned, credsUpdated, authRejected, err, cancel);
        if (ok && credsUpdated) {
            gfn::saveEpicSyncCreds(epicSyncCredsPath(), creds);
        } else if (!ok && authRejected) {
            XC_LOGW("epic sync: saved credentials rejected (%s); clearing", err.c_str());
            gfn::clearEpicSyncCreds(epicSyncCredsPath());
        }
    }

    if (!ok && interactiveAllowed && (!cancel || !cancel->load()) && (!hadSaved || authRejected)) {
        const std::string plat = platform::platformName();
        const bool isMobile = (plat == "Android" || plat == "iOS");
        const bool allowOpenBrowser = shell::caps().openUrl && !shell::caps().console && !isMobile;
        auto openUrlCb = [](const std::string& url) { return shell::openUrl(url); };
        ok = gfn::authenticateEpicDeviceCode(allowOpenBrowser, onChallenge, openUrlCb,
                                             creds, owned, err, cancel);
        if (ok) {
            gfn::saveEpicSyncCreds(epicSyncCredsPath(), creds);
        }
    }

    creds.wipe();
    if (!ok) return false;

    const auto matched = gfn::matchOwnedGamesToGfn(cat->games(), "EPIC", owned);
    outMatchedCount = static_cast<int>(matched.size());
    persistAndApplyStoreOwned("EPIC", matched, gfn::wallClockMs(), /*mergeWithExisting=*/false);

    auto details = gfnAm.profile().linkedStoreDetails;
    bool found = false;
    for (auto& d : details) {
        if (gfn::normalizeStoreKey(d.store) == "EPIC") {
            d.syncedGames = outMatchedCount;
            d.syncState = "SYNC_SUCCESS";
            d.syncSupported = true;
            found = true;
        }
    }
    if (found) gfnAm.setLinkedStoreDetails(details);
    XC_LOGI("epic sync: fetched %zu owned items, matched %d in GFN catalog", owned.size(), outMatchedCount);
    return true;
}

bool runGogDirectSync(auth::GfnAuthManager& gfnAm,
                      bool interactiveAllowed,
                      const std::function<void(const gfn::GfnAlsChallenge&)>& onChallenge,
                      const std::atomic<bool>* cancel,
                      int& outMatchedCount,
                      std::string& err) {
    outMatchedCount = 0;
    err.clear();
    std::shared_ptr<gfn::GfnCatalog> cat;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        cat = s_gfnCatalog;
    }
    if (!cat || cat->games().empty()) {
        err = "GFN catalog not loaded yet";
        return false;
    }

    gfn::GogSyncCreds creds;
    const bool hadSaved = gfn::loadGogSyncCreds(gogSyncCredsPath(), creds);
    std::string accessToken;
    bool authRejected = false;
    bool authed = false;

    if (hadSaved) {
        authed = gfn::refreshGogToken(creds, accessToken, authRejected, err);
        if (!authed && authRejected) {
            XC_LOGW("gog sync: saved token rejected (%s); clearing", err.c_str());
            gfn::clearGogSyncCreds(gogSyncCredsPath());
        }
    }

    if (!authed && interactiveAllowed && (!cancel || !cancel->load()) && (!hadSaved || authRejected)) {
        if (!g_webServer || !g_webServer->isRunning()) {
            err = "Enable SmartGlass Web Control to complete automatic GOG sign-in";
            return false;
        }
        const std::string state = makeOAuthStateToken();
        const std::string redirectUri = g_webServer->gogOAuthRedirectUri();
        const std::string authUrl = gfn::buildGogAuthUrl(redirectUri, state);

        std::mutex cbMutex;
        std::condition_variable cbCv;
        bool cbDone = false;
        std::string cbCode, cbErr;

        g_webServer->registerGogOAuthCallback(state, [&](const std::string& code, const std::string& oauthErr) {
            std::lock_guard<std::mutex> lock(cbMutex);
            cbCode = code;
            cbErr = oauthErr;
            cbDone = true;
            cbCv.notify_all();
        });

        gfn::GfnAlsChallenge ch;
        ch.alsPlatform = "GOG";
        ch.store = "gog";
        ch.mode = "device_code";
        ch.loginUrl = authUrl;
        ch.verificationUri = redirectUri;
        ch.verificationUriComplete = authUrl;
        if (onChallenge) onChallenge(ch);

        const std::string plat = platform::platformName();
        const bool isMobile = (plat == "Android" || plat == "iOS");
        if (shell::caps().openUrl && !shell::caps().console && !isMobile) {
            (void)shell::openUrl(authUrl);
        }

        const uint64_t deadline = platform::nowMs() + 180000u;
        {
            std::unique_lock<std::mutex> lock(cbMutex);
            while (!cbDone && (!cancel || !cancel->load()) && platform::nowMs() < deadline) {
                cbCv.wait_for(lock, std::chrono::milliseconds(150));
            }
        }
        g_webServer->clearGogOAuthCallback();

        if (!cbDone) {
            err = (cancel && cancel->load()) ? "GOG sync cancelled" : "GOG sign-in timed out";
            return false;
        }
        if (!cbErr.empty() || cbCode.empty()) {
            err = cbErr.empty() ? "GOG sign-in declined" : ("GOG sign-in failed: " + cbErr);
            return false;
        }
        authed = gfn::exchangeGogCode(cbCode, redirectUri, creds, accessToken, err);
    }

    if (!authed) {
        auth::secureZero(accessToken);
        creds.wipe();
        return false;
    }

    std::vector<gfn::StoreOwnedEntry> owned;
    const bool ok = gfn::fetchGogOwnedLibrary(accessToken, owned, err, cancel);
    auth::secureZero(accessToken);
    if (ok) {
        creds.lastSyncMs = gfn::wallClockMs();
        gfn::saveGogSyncCreds(gogSyncCredsPath(), creds);
    }
    creds.wipe();
    if (!ok) return false;

    const auto matched = gfn::matchOwnedGamesToGfn(cat->games(), "GOG", owned);
    outMatchedCount = static_cast<int>(matched.size());
    persistAndApplyStoreOwned("GOG", matched, gfn::wallClockMs(), /*mergeWithExisting=*/false);

    auto details = gfnAm.profile().linkedStoreDetails;
    bool found = false;
    for (auto& d : details) {
        if (gfn::normalizeStoreKey(d.store) == "GOG") {
            d.syncedGames = outMatchedCount;
            d.syncState = "SYNC_SUCCESS";
            found = true;
        }
    }
    if (found) gfnAm.setLinkedStoreDetails(details);
    XC_LOGI("gog sync: fetched %zu owned items, matched %d in GFN catalog", owned.size(), outMatchedCount);
    return true;
}

void maybeBackgroundResyncExternalStores(auth::GfnAuthManager& gfnAm,
                                         const std::atomic<bool>* cancel,
                                         bool force = false) {
    if (cancel && cancel->load()) return;
    const uint64_t now = gfn::wallClockMs();
    constexpr uint64_t kMinValidEpochMs = 1700000000000ull;  // Nov 2023; filters legacy monotonic values
    auto isStale = [&](uint64_t last) {
        return force || now == 0 || last < kMinValidEpochMs || last > now || (now - last) >= kStoreBgResyncMs;
    };
    gfn::ExternalOwnedCache extCache;
    gfn::loadExternalOwnedCache(gfnSyncedOwnedPath(), extCache);

    gfn::EpicSyncCreds epicCreds;
    if (gfn::loadEpicSyncCreds(epicSyncCredsPath(), epicCreds)) {
        const uint64_t last = std::max(epicCreds.lastSyncMs, extCache.lastSyncMsByStore["EPIC"]);
        epicCreds.wipe();
        if (isStale(last)) {
            int matched = 0;
            std::string e;
            if (runEpicDirectSync(gfnAm, /*interactiveAllowed=*/false, nullptr, cancel, matched, e)) {
                updateGfnStatusFromAuth(gfnAm, true, false);
            }
        }
    }

    if (cancel && cancel->load()) return;
    gfn::GogSyncCreds gogCreds;
    if (gfn::loadGogSyncCreds(gogSyncCredsPath(), gogCreds)) {
        const uint64_t last = std::max(gogCreds.lastSyncMs, extCache.lastSyncMsByStore["GOG"]);
        gogCreds.wipe();
        if (isStale(last)) {
            int matched = 0;
            std::string e;
            if (runGogDirectSync(gfnAm, /*interactiveAllowed=*/false, nullptr, cancel, matched, e)) {
                updateGfnStatusFromAuth(gfnAm, true, false);
            }
        }
    }
}

void updateGfnStatusFromAuth(const auth::GfnAuthManager& gfnAm, bool connected, bool needsReauth,
                             const gfn::GfnCatalog* catalogOverride) {
    const auto& p = gfnAm.profile();
    setLoftGfnAccount(connected && !needsReauth ? p.userId : std::string{}, p.accessToken);
    int catalogOwnedTotal = 0;
    std::map<std::string, int> catalogOwnedByStore;
    if (connected) {
        if (catalogOverride) {
            computeGfnCatalogOwnedCounts(catalogOverride, catalogOwnedTotal, catalogOwnedByStore);
        } else {
            std::shared_ptr<gfn::GfnCatalog> cat;
            {
                std::lock_guard<std::mutex> lock(s_libraryMutex);
                cat = s_gfnCatalog;
            }
            computeGfnCatalogOwnedCounts(cat.get(), catalogOwnedTotal, catalogOwnedByStore);
        }
    }
    updateAccountStatus([&](AccountStatusSnapshot& s) {
        s.gfnConnected = connected;
        s.gfnConnecting = false;
        s.gfnNeedsReauth = needsReauth;
        if (connected) {
            s.gfnDisplayName = p.displayName;
            s.gfnUserId = p.userId;
            s.gfnTier = gfnTierLabel(p.tier);
            s.gfnMaxSessionSeconds = p.maxSessionSeconds;
            s.gfnProviderName = p.providerName;
            s.gfnLinkedStores = p.linkedStores;
            s.gfnLinkedStoreDetails = p.linkedStoreDetails.empty()
                                          ? fallbackStoreDetailsFromSlugs(p.linkedStores)
                                          : p.linkedStoreDetails;
            int linkableCount = 0;
            int apiSynced = 0;
            for (auto& d : s.gfnLinkedStoreDetails) {
                if (d.linkingSupported) ++linkableCount;
                if (d.linked) {
                    if (d.syncedGames <= 0) {
                        auto it = catalogOwnedByStore.find(d.store);
                        if (it != catalogOwnedByStore.end()) d.syncedGames = it->second;
                    }
                    if (d.syncedGames > 0) apiSynced += d.syncedGames;
                }
            }
            s.gfnLinkableStoreCount = linkableCount > 0 ? linkableCount : 7;
            s.gfnSyncedGamesTotal = std::max(apiSynced, catalogOwnedTotal);
        } else {
            s.gfnDisplayName.clear();
            s.gfnUserId.clear();
            s.gfnTier.clear();
            s.gfnMaxSessionSeconds = 3600;
            s.gfnProviderName.clear();
            s.gfnLinkedStores.clear();
            s.gfnLinkedStoreDetails.clear();
            s.gfnSyncedGamesTotal = 0;
            s.gfnLinkableStoreCount = 7;
            if (!needsReauth) {
                s.gfnStoreLink = provider::GfnStoreLinkStatus{};
            }
        }
    });
    syncUiAccountStatus();
}

bool loadGfnCatalog(auth::GfnAuthManager& gfnAm, bool forceRefresh, bool silentOffline,
                    bool waitForXbox = false) {
    // Keep the published catalog stable while the Xbox hydration thread and
    // UI read it. Only exchange the snapshot once the new catalog is ready.
    std::shared_ptr<gfn::GfnCatalog> existing;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        existing = s_gfnCatalog;
    }
    const bool existingWasShared = (existing != nullptr);
    if (!existing) {
        existing = std::make_shared<gfn::GfnCatalog>();
        existing->setCachePath(gfnLibraryCachePath());
        existing->loadCache();
    }
    auto publishExistingCache = [&]() {
        if (!existing->loaded()) return;
        std::shared_ptr<gfn::GfnCatalog> toPublish = existing;
        if (!existingWasShared) {
            std::string storeFilter;
            std::vector<std::string> favorites;
            std::map<std::string, uint64_t> playtime;
            {
                std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                storeFilter = g_settings.gfnPreferredStore;
                favorites = g_settings.favorites;
                playtime = g_settings.titlePlaytime;
            }
            toPublish->setTier(gfnAm.profile().tier);
            toPublish->setStoreFilter(storeFilter);
            toPublish->setFavorites(favorites);
            toPublish->setPlaytime(playtime);
            applyExternalOwnedAndGiveaways(toPublish.get());
            std::lock_guard<std::mutex> libraryLock(s_libraryMutex);
            s_gfnCatalog = toPublish;
        }
        publishCurrentCatalog();
    };
    auto finish = [&](const std::string& notice = {}) {
        publishCurrentCatalog();
        g_ui->setLoading(false, 0, 0);
        if (!waitForXbox && !g_cancel && (g_ui->screen() == ui::Screen::Splash ||
                                          g_ui->screen() == ui::Screen::SignIn)) {
            g_ui->showHome(notice);
        }
    };

    std::string err;
    const bool fresh = gfnAm.ensureFresh(err);
    if (!fresh && (gfnAm.lastAuthRejected() || !gfnAm.hasStoredAccount())) {
        updateGfnStatusFromAuth(gfnAm, false, true);
        platform::notify(ui::tr(ui::Str::GfnAuthExpired));
        finish(ui::tr(ui::Str::GfnAuthExpired));
        return false;
    }
    updateGfnStatusFromAuth(gfnAm, true, false, existing.get());
    if (existing->loaded() && !g_cancel) {
        // Publish cached catalog immediately on ANY screen (including Home!) so the
        // GFN tab never flashes empty while network metadata/catalog refreshes.
        publishExistingCache();
        if (!waitForXbox && (g_ui->screen() == ui::Screen::Splash ||
                             g_ui->screen() == ui::Screen::SignIn)) {
            g_ui->showHome();
        }
    }

    auto next = std::make_shared<gfn::GfnCatalog>();
    next->copyMetadataFrom(*existing);
    if (next->cachePath().empty()) next->setCachePath(gfnLibraryCachePath());
    next->setTier(gfnAm.profile().tier);
    std::string gfnPriceMarket;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        next->setStoreFilter(g_settings.gfnPreferredStore);
        gfnPriceMarket = !g_settings.storeCountry.empty() ? g_settings.storeCountry
                       : !g_settings.loginCountry.empty() ? g_settings.loginCountry
                       : (ui::language() == ui::Language::PortugueseBR ? "BR" : "US");
        for (char& ch : gfnPriceMarket) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    if (!gfnPriceMarket.empty()) {
        setPriceMarketIfUnset(gfnPriceMarket, ui::catalogLanguage());
    }
    // Apply external owned BEFORE fetch so logged owned counts include synced stores immediately.
    applyExternalOwnedAndGiveaways(next.get());

    const std::string savedVpc = gfnAm.profile().vpcId;
    const std::string streamingTok = gfnAm.profile().streamingToken();
    const std::string alsTok = gfnAm.profile().alsToken();
    const std::string rawLocale = ui::catalogLanguage();
    std::string normLocale = rawLocale.empty() ? std::string("en_US") : rawLocale;
    std::replace(normLocale.begin(), normLocale.end(), '-', '_');

    constexpr int64_t kGfnFullCatalogTtlSec = 6 * 3600;
    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    const bool cacheFreshForFastPath =
        !forceRefresh && existing->loaded() && !savedVpc.empty() &&
        existing->cacheSavedAt() > 0 && nowSec >= existing->cacheSavedAt() &&
        (nowSec - existing->cacheSavedAt()) < kGfnFullCatalogTtlSec &&
        existing->cacheVpcId() == savedVpc &&
        existing->cacheLanguage() == normLocale;

    bool fetched = false;
    bool usedFastPath = false;
    std::string vpc = savedVpc;
    if (fresh && !g_cancel) {
        g_ui->setLoading(true, 0, 0);
        const gfn::GfnClient baseClient(gfnAm.endpoints(), gfnAm.profile());

        bool regionOk = false;
        std::string resolvedVpc = savedVpc;
        std::vector<std::string> regions;
        std::string resolvedBaseUrl;
        std::string regionErr;

        bool storesOk = false;
        std::vector<std::string> linkedStores;
        std::vector<provider::GfnLinkedStoreInfo> linkedDetails;
        int syncedGames = 0;
        std::string storesErr;

        bool membershipOk = false;
        bool fastOverlayOk = false;
        std::string fastOverlayErr;
        std::shared_ptr<gfn::GfnCatalog> fastCandidate;
        if (!platform::isPS4() && cacheFreshForFastPath) {
            fastCandidate = std::make_shared<gfn::GfnCatalog>(*existing);
            applyExternalOwnedAndGiveaways(fastCandidate.get());
        }

        if (!platform::isPS4()) {
            // Run independent metadata calls (region, linked stores, membership) and
            // fast owned overlay in parallel on platforms with ample RAM.
            platform::Thread regionThread;
            const gfn::GfnClient regionClient(gfnAm.endpoints(), gfnAm.profile());
            const bool regionAsync = platform::startThread(regionThread, [&] {
                regionOk = regionClient.resolveRegion(streamingTok, resolvedVpc, regionErr,
                                                      &regions, &resolvedBaseUrl);
            }, 256u << 10);
            if (!regionAsync) {
                regionOk = regionClient.resolveRegion(streamingTok, resolvedVpc, regionErr,
                                                      &regions, &resolvedBaseUrl);
            }

            platform::Thread storesThread;
            const gfn::GfnClient storesClient(gfnAm.endpoints(), gfnAm.profile());
            const bool storesAsync = platform::startThread(storesThread, [&] {
                storesOk = storesClient.fetchUserAccountStores(alsTok, linkedStores, storesErr,
                                                               &syncedGames, &linkedDetails);
            }, 256u << 10);
            if (!storesAsync) {
                storesOk = storesClient.fetchUserAccountStores(alsTok, linkedStores, storesErr,
                                                               &syncedGames, &linkedDetails);
            }

            if (cacheFreshForFastPath && fastCandidate && !g_cancel) {
                // Worker keeps exclusive access to gfnAm on a separate thread only via join before reuse.
                platform::Thread membershipThread;
                const bool memAsync = platform::startThread(membershipThread, [&] {
                    membershipOk = gfnAm.refreshMembership(savedVpc);
                }, 256u << 10);
                const gfn::GfnClient overlayClient(gfnAm.endpoints(), gfnAm.profile());
                fastOverlayOk = fastCandidate->refreshOwned(overlayClient, streamingTok, savedVpc,
                                                            rawLocale, fastOverlayErr, &g_cancel,
                                                            /*saveCacheNow=*/false);
                if (!memAsync) membershipOk = gfnAm.refreshMembership(savedVpc);
                else membershipThread.join();
            } else if (!savedVpc.empty() && !g_cancel) {
                membershipOk = gfnAm.refreshMembership(savedVpc);
            }

            if (regionAsync) regionThread.join();
            if (storesAsync) storesThread.join();
        } else {
            // PS4: sequential execution preserves RAM budget while still using gzip & fast path.
            regionOk = baseClient.resolveRegion(streamingTok, resolvedVpc, regionErr,
                                                &regions, &resolvedBaseUrl);
            if (!g_cancel) {
                storesOk = baseClient.fetchUserAccountStores(alsTok, linkedStores, storesErr,
                                                             &syncedGames, &linkedDetails);
            }
            if (!g_cancel && regionOk) {
                membershipOk = gfnAm.refreshMembership(resolvedVpc);
            }
            if (!g_cancel && regionOk && cacheFreshForFastPath && resolvedVpc == savedVpc) {
                fastCandidate = std::make_shared<gfn::GfnCatalog>(*existing);
                applyExternalOwnedAndGiveaways(fastCandidate.get());
                fastOverlayOk = fastCandidate->refreshOwned(baseClient, streamingTok, savedVpc,
                                                            rawLocale, fastOverlayErr, &g_cancel,
                                                            /*saveCacheNow=*/false);
                if (!fastOverlayOk) fastCandidate.reset();
            }
        }

        if (!g_cancel && regionOk) {
            vpc = resolvedVpc;
            gfnAm.setVpcId(vpc);
            if (!resolvedBaseUrl.empty() && resolvedBaseUrl != gfnAm.profile().streamingBaseUrl &&
                auth::isSameGfnPartnerHost(gfnAm.profile().streamingBaseUrl, resolvedBaseUrl)) {
                gfnAm.setStreamingBaseUrl(resolvedBaseUrl);
            }
            g_ui->setGfnRegions(regions);
            if (!membershipOk && (savedVpc.empty() || vpc != savedVpc)) {
                membershipOk = gfnAm.refreshMembership(vpc);
            }
            if (membershipOk) {
                next->setTier(gfnAm.profile().tier);
                if (fastCandidate) fastCandidate->setTier(gfnAm.profile().tier);
            }
            if (storesOk) {
                gfnAm.setLinkedStoreDetails(linkedDetails);
                XC_LOGI("gfn account: provider=%s linkedStores=%zu syncedGames=%d",
                        gfnAm.profile().providerName.empty() ? "UNKNOWN" : gfnAm.profile().providerName.c_str(),
                        linkedStores.size(), syncedGames);
            } else if (!storesErr.empty()) {
                XC_LOGW("gfn account: userAccount unavailable (%s)", storesErr.c_str());
            }
            updateGfnStatusFromAuth(gfnAm, true, false, existing.get());

            if (cacheFreshForFastPath && vpc == savedVpc && fastOverlayOk && fastCandidate) {
                next = std::move(fastCandidate);
                fetched = true;
                usedFastPath = true;
            } else if (!g_cancel) {
                if (cacheFreshForFastPath && !fastOverlayErr.empty()) {
                    XC_LOGW("gfn catalog: fast owned refresh unavailable (%s); falling back to full load",
                            fastOverlayErr.c_str());
                }
                fastCandidate.reset();
                const gfn::GfnClient activeClient(gfnAm.endpoints(), gfnAm.profile());
                fetched = next->load(activeClient, gfnAm.profile().streamingToken(), vpc,
                                     rawLocale, err, &g_cancel, /*saveCacheNow=*/false);
            }
        } else if (!regionOk) {
            err = regionErr;
        }
    }
    std::shared_ptr<gfn::GfnCatalog> published = fetched ? next : existing;
    if (!fetched && !g_cancel) {
        XC_LOGW("gfn: catalog unavailable (%s)", err.c_str());
        if (!published->loaded()) platform::notify(ui::trf(ui::Str::LibraryFailed, err));
        else if (!silentOffline || forceRefresh) platform::notify(ui::tr(ui::Str::GfnOfflineCached));
    }
    if (fetched || !existingWasShared) {
        std::string storeFilter;
        std::vector<std::string> favorites;
        std::map<std::string, uint64_t> playtime;
        {
            std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
            storeFilter = g_settings.gfnPreferredStore;
            favorites = g_settings.favorites;
            playtime = g_settings.titlePlaytime;
        }
        published->setTier(gfnAm.profile().tier);
        published->setStoreFilter(storeFilter);
        published->setFavorites(favorites);
        published->setPlaytime(playtime);
        applyExternalOwnedAndGiveaways(published.get());
        std::lock_guard<std::mutex> libraryLock(s_libraryMutex);
        s_gfnCatalog = published;
    }
    updateGfnStatusFromAuth(gfnAm, true, false, published.get());
    // Release the unused snapshot before publishCurrentCatalog() builds UI tiles.
    if (fetched) existing.reset();
    else next.reset();
    finish();
    // Defer disk write and background feeds until AFTER the UI already shows the catalog.
    if (fetched && !g_cancel && !g_quit && !published->cachePath().empty()) {
        (void)published->saveCache();
        if (usedFastPath) {
            XC_LOGI("gfn catalog: fast-path complete (full catalog TTL active)");
        }
    }
    if (!g_cancel && !g_quit && published->loaded()) {
        refreshGiveawaysIfNeeded(&g_cancel);
        maybeBackgroundResyncExternalStores(gfnAm, &g_cancel);
    }
    return published->loaded();
}

bool signInGfnInteractive(auth::GfnAuthManager& gfnAm, bool forceInteractive = false) {
    updateAccountStatus([](AccountStatusSnapshot& s) { s.gfnConnecting = false; });
    syncUiAccountStatus();
    const std::string previousUserId = gfnAm.profile().userId;
    const std::string previousProvider = gfnAm.profile().providerName;
    const std::string previousBaseUrl = gfnAm.profile().streamingBaseUrl;
    std::string preferredProvider;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        preferredProvider = g_settings.gfnProvider;
    }
    std::string err;

    // Try silent token refresh first so "Reconnect" renews an existing session
    // instead of immediately kicking the user out to the interactive login screen,
    // unless the user switched to a different login provider.
    const bool hasStored = gfnAm.signedIn() || gfnAm.hasStoredAccount();
    if (!forceInteractive && hasStored && gfnAm.profileMatchesProvider(preferredProvider)) {
        std::string refreshErr;
        if (gfnAm.ensureFresh(refreshErr, /*forceRefresh=*/true)) {
            std::string entErr;
            gfnAm.fetchEntitlements(entErr);
            updateGfnStatusFromAuth(gfnAm, true, false);
            loadGfnCatalog(gfnAm, true, false);
            const std::string label = gfnAm.profile().displayName.empty()
                                          ? g_ui->effectiveLoftDisplayName()
                                          : gfnAm.profile().displayName;
            platform::notify(ui::trf(ui::Str::SignedInGfnAs, label));
            XC_LOGI("gfn auth: silent reconnect succeeded");
            return true;
        }
        XC_LOGW("gfn auth: silent reconnect failed (%s); falling back to interactive login",
                refreshErr.c_str());
    } else if (hasStored) {
        XC_LOGI("gfn auth: provider changed (%s -> %s); starting interactive sign-in",
                previousProvider.c_str(), preferredProvider.c_str());
    }

    auto onCode = [](const std::string& code, const std::string& url) {
        if (g_cancel.load()) return;
        g_ui->showSignInProvider(provider::ProviderKind::GeForceNow, code, url);
    };
    const bool ok = gfnAm.signIn(onCode, err, &g_cancel, !shell::caps().console, preferredProvider);

    if (!ok) {
        XC_LOGW("gfn sign-in failed: %s", err.c_str());
        if (g_cancel) {
            if (g_ui->screen() == ui::Screen::Splash || g_ui->screen() == ui::Screen::SignIn) {
                const auto snap = accountStatusSnapshot();
                if (snap.xboxConnected || snap.gfnConnected) g_ui->showAccountCenter();
                else g_ui->showOnboarding();
            }
            return false;
        }
        std::string gfnErrMsg;
        if (net::lastTlsProblem() == net::TlsProblem::Clock) {
            gfnErrMsg = ui::clockWarning(shell::caps().console, false, net::todayText());
        } else if (isNoInternetError(err) || isDnsOrSinkholeError(err)) {
            gfnErrMsg = networkLookupMessage(err);
        } else {
            gfnErrMsg = ui::trf(ui::Str::SignInFailed, err);
        }
        const auto snap = accountStatusSnapshot();
        if (snap.xboxConnected || snap.gfnConnected) {
            g_ui->showAccountCenter();
            platform::notify(gfnErrMsg);
        } else if (g_ui->screen() == ui::Screen::Home || g_ui->screen() == ui::Screen::AccountCenter ||
                   g_ui->screen() == ui::Screen::Loft) {
            platform::notify(gfnErrMsg);
        } else {
            g_ui->showError(gfnErrMsg);
        }
        return false;
    }

    {
        Settings snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            g_settings.onboardingCompleted = true;
            g_settings.ensurePsboxUserId();
            if (g_settings.listsAccount.empty()) {
                g_settings.useListsOf(g_settings.psboxUserId);
            }
            if (!previousBaseUrl.empty() && previousBaseUrl != gfnAm.profile().streamingBaseUrl) {
                g_settings.gfnRegion.clear();
                g_ui->setGfnSettings(g_settings.gfnRegion, g_settings.gfnPreferredStore, g_settings.gfnProvider);
            }
            snapshot = g_settings;
        }
        snapshot.save(settingsPath());
    }
    // Never reuse ownership or recents from a different NVIDIA account or partner.
    if (previousUserId.empty() || previousUserId != gfnAm.profile().userId ||
        previousProvider != gfnAm.profile().providerName ||
        previousBaseUrl != gfnAm.profile().streamingBaseUrl) {
        fs::removeFile(gfnLibraryCachePath());
        gfn::clearPersistedGfnSession(gfnActiveSessionPath());
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        s_gfnCatalog.reset();
    }
    updateGfnStatusFromAuth(gfnAm, true, false);
    if (g_ui->screen() == ui::Screen::SignIn) {
        g_ui->showSplash(ui::tr(ui::Str::LoadingGames));
    }
    loadGfnCatalog(gfnAm, true, false);
    platform::notify(ui::trf(ui::Str::SignedInGfnAs, gfnAm.profile().displayName.empty() ? g_ui->effectiveLoftDisplayName() : gfnAm.profile().displayName));
    return true;
}

void signOutGfn(auth::GfnAuthManager& gfnAm) {
    updateAccountStatus([](AccountStatusSnapshot& s) { s.gfnConnecting = false; });
    gfnAm.signOut();
    fs::removeFile(gfnLibraryCachePath());
    gfn::clearPersistedGfnSession(gfnActiveSessionPath());
    clearDirectStoreData("EPIC");
    clearDirectStoreData("GOG");
    fs::removeFile(gfnSyncedOwnedPath());
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        s_gfnCatalog.reset();
    }
    updateGfnStatusFromAuth(gfnAm, false, false);
    publishCurrentCatalog();
    XC_LOGI("signed out of GeForce NOW");
}

void signOutXbox(auth::AuthManager& am, xcloud::GssvClient& gssv, xcloud::GssvClient& home) {
    trophy::cancelTrophySync();
    stopHydration();
    setQueueClient(nullptr);
    am.signOut();
    g_ui->setSignInCheckState({});
    gssv = xcloud::GssvClient{};
    home = xcloud::GssvClient{"xhome"};
    std::string psboxId;
    Settings snapshot;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        g_settings.sessionClock = {};
        g_settings.previewRetryAt = 0;
        g_settings.ensurePsboxUserId();
        psboxId = g_settings.psboxUserId;
        if (!psboxId.empty() && g_settings.listsAccount != psboxId) {
            g_settings.useListsOf(psboxId);
        }
        snapshot = g_settings;
        g_ui->setSettings(ui::choiceFromSettings(g_settings));
        g_ui->setPrefs(g_settings.hidden, g_settings.librarySort == "az"        ? ui::LibrarySort::AZ
                                          : g_settings.librarySort == "console" ? ui::LibrarySort::Console
                                                                                : ui::LibrarySort::Recent,
                       g_settings.favorites, g_settings.wishlist, g_settings.gfnOwned);
    }
    snapshot.save(settingsPath());
    fs::removeFile(platform::dataDir() + "/library.json");
    fs::removeFile(libraryCachePath());
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        s_library.reset();
    }
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        g_subscription.clear();
        g_xblAuth.clear();
        g_xuid.clear();
    }
    setPriceAuth({}, {});
    g_ui->setProfile({}, {});
    g_ui->setConsoles({}, false);
    g_ui->setSubscription("");
    s_playtimeRemainingSeconds = -1;
    g_ui->setPlaytime(-1, -1);
    g_ui->setOnlineLoftEnabled(false);
    updateAccountStatus([](AccountStatusSnapshot& s) {
        s.xboxConnected = false;
        s.xboxNeedsReauth = false;
        s.xboxGamertag.clear();
        s.xboxXuid.clear();
        s.xboxSubscription.clear();
    });
    syncUiAccountStatus();
    publishCurrentCatalog();
    XC_LOGI("signed out of Xbox: library and its cache cleared");
}

}  // namespace

void publishCurrentCatalog() {
    std::shared_ptr<app::Library> lib;
    std::shared_ptr<gfn::GfnCatalog> gfnCat;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        lib = s_library;
        gfnCat = s_gfnCatalog;
    }
    if (lib) {
        auto p = lib->progress();
        publishComposed(lib.get(), gfnCat.get(), p.active, p.done, p.total);
    } else {
        publishComposed(nullptr, gfnCat.get(), false, 0, 0);
    }
}
// Cloud playtime telemetry in seconds (-1 unknown/uncapped).
// STRICTLY INFORMATIVE: The client never blocks gameplay, streams, or launches
// based on playtime telemetry, as Microsoft does not enforce client-side blocking.
int64_t s_playtimeRemainingSeconds = -1;

void updateLibraryFavorites(const std::vector<std::string>& favorites) {
    std::shared_ptr<app::Library> lib;
    std::shared_ptr<gfn::GfnCatalog> gfnCat;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        lib = s_library;
        gfnCat = s_gfnCatalog;
    }
    if (lib) lib->setFavorites(favorites);
    if (gfnCat) {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        if (s_gfnCatalog) {
            auto updated = std::make_shared<gfn::GfnCatalog>(*s_gfnCatalog);
            updated->setFavorites(favorites);
            s_gfnCatalog = std::move(updated);
        }
    }
    if (lib || gfnCat) publishCurrentCatalog();
}

void updateLibraryWishlist(const std::vector<std::string>& wishlist) {
    std::shared_ptr<app::Library> lib;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        lib = s_library;
    }
    if (lib) {
        lib->setWishlist(wishlist);
        publishCurrentCatalog();
    }
}

void updateGfnStoreFilter(const std::string& storeFilter) {
    bool updatedAny = false;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        if (s_gfnCatalog) {
            auto updated = std::make_shared<gfn::GfnCatalog>(*s_gfnCatalog);
            updated->setStoreFilter(storeFilter);
            s_gfnCatalog = std::move(updated);
            updatedAny = true;
        }
    }
    if (updatedAny) publishCurrentCatalog();
}

void recordGfnAutoOwned(const std::string& productId, const std::string& variantAppIdOrStore) {
    const std::string cmsId = gfn::stripProductIdPrefix(productId);
    if (cmsId.empty()) return;
    std::string storeKey;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        if (s_gfnCatalog) {
            if (const auto* g = s_gfnCatalog->findGame(productId, variantAppIdOrStore)) {
                for (const auto& v : g->variants) {
                    if (!variantAppIdOrStore.empty() && v.appId == variantAppIdOrStore) {
                        storeKey = gfn::normalizeStoreKey(v.appStore);
                        break;
                    }
                }
                if (storeKey.empty()) storeKey = gfn::normalizeStoreKey(g->storePlatform);
            }
        }
    }
    if (storeKey.empty() && !variantAppIdOrStore.empty()) {
        storeKey = gfn::normalizeStoreKey(variantAppIdOrStore);
    }
    if (storeKey.empty()) storeKey = "PLAYED";
    XC_LOGI("gfn auto-own: promoting %s (store=%s) after sustained gameplay", cmsId.c_str(), storeKey.c_str());
    persistAndApplyStoreOwned(storeKey, {cmsId}, gfn::wallClockMs(), /*mergeWithExisting=*/true);
}

void recordGfnSessionPlayed(const std::string& productOrTitleId,
                            const std::map<std::string, uint64_t>& playtime) {
    std::shared_ptr<gfn::GfnCatalog> base;
    std::shared_ptr<gfn::GfnCatalog> updated;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        base = s_gfnCatalog;
        if (base) updated = std::make_shared<gfn::GfnCatalog>(*base);
    }
    if (!updated) return;
    updated->setPlaytime(playtime);
    if (!productOrTitleId.empty()) updated->recordRecent(productOrTitleId);
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        // Never resurrect a signed-out catalog, and never clobber concurrent
        // favorites/store-filter updates applied while disk save ran unlocked.
        if (!s_gfnCatalog) return;
        if (s_gfnCatalog != base) {
            auto merged = std::make_shared<gfn::GfnCatalog>(*s_gfnCatalog);
            merged->setPlaytime(playtime);
            if (!productOrTitleId.empty()) {
                merged->setCachePath({});
                merged->recordRecent(productOrTitleId);
                merged->setCachePath(s_gfnCatalog->cachePath());
            }
            s_gfnCatalog = std::move(merged);
            return;
        }
        s_gfnCatalog = std::move(updated);
    }
}

void setInitialLibrary(std::shared_ptr<Library> lib) {
    std::lock_guard<std::mutex> lock(s_libraryMutex);
    s_library = std::move(lib);
}

std::shared_ptr<Library> currentLibrary() {
    std::lock_guard<std::mutex> lock(s_libraryMutex);
    return s_library;
}

void setInitialGfnCatalog(std::shared_ptr<gfn::GfnCatalog> cat) {
    std::lock_guard<std::mutex> lock(s_libraryMutex);
    s_gfnCatalog = std::move(cat);
}

std::shared_ptr<gfn::GfnCatalog> currentGfnCatalog() {
    std::lock_guard<std::mutex> lock(s_libraryMutex);
    return s_gfnCatalog;
}

std::string g_xblAuth;
std::string g_xuid;

// The sign-in renewed when it is about to expire (AuthManager::ensureFresh;
// `force`: a request was refused), before the xCloud calls. What other
// threads hold follows a renewal: titlehub's token, and the copy of the
// cloud client the queue estimates use.
bool keepSignedIn(auth::AuthManager& am, xcloud::GssvClient& gssv, std::string& err, bool force) {
    bool renewed = false;
    if (!am.ensureFresh(&gssv, err, force, &renewed)) return false;
    if (renewed) {
        {
            std::lock_guard<std::mutex> lock(g_argMutex);
            g_xblAuth = am.profile().xblAuthorization;
            g_xuid = am.profile().xuid;
        }
        setPriceAuth(g_xblAuth, g_xuid);
        if (!gssv.isHome()) setQueueClient(&gssv);
    }
    return true;
}

namespace {

// The note on the home screen after a stream: who ended it, when known.
std::string endedToast(const std::string& result) {
    if (result == "Free session time limit reached") return ui::tr(ui::Str::FreeSessionEnded);
    if (result.find("KickForStopCommand") != std::string::npos) return ui::tr(ui::Str::EndedOnXbox);
    if (result.find("KickByNewSession") != std::string::npos) return ui::tr(ui::Str::EndedByOtherDevice);
    if (result.find("KickForServerShutdown") != std::string::npos) return ui::tr(ui::Str::EndedXboxOff);
    if (result.find("KickForBeingIdle") != std::string::npos) return ui::tr(ui::Str::EndedIdle);
    return {};
}

// "My consoles": the account's own Xbox consoles (Remote Play, the xhome
// offering, logged in with the same Xbox token).
void loadConsoles(auth::AuthManager& am, xcloud::GssvClient& home) {
    std::string err;
    std::vector<xcloud::Console> consoles;
    // Logged in to the xhome offering with the same Xbox token (renewed
    // first when it is about to expire).
    if (!keepSignedIn(am, home, err) || !home.listConsoles(consoles, err)) {
        XC_LOGW("consoles: %s", err.c_str());
        g_ui->setConsoles({}, true);
        return;
    }
    std::vector<ui::ConsoleTile> tiles;
    for (const auto& c : consoles) tiles.push_back({c.serverId, c.deviceName, c.consoleType, c.powerState});
    std::string states;
    for (const auto& c : consoles) states += (states.empty() ? "" : ", ") + c.powerState;
    XC_LOGI("consoles: %zu (%s)", tiles.size(), states.c_str());  // not their names or ids
    g_ui->setConsoles(std::move(tiles), true);
}

}  // namespace

std::string g_subscription;

namespace {

// Device-kind tokens (details.allowedDeviceTypes) as names a person recognises, joined with " / ".
std::string friendlyDeviceList(const std::vector<std::string>& kinds) {
    auto name = [](const std::string& k) -> std::string {
        if (k == "XBOXONE") return "Xbox One";
        if (k == "SCARLETT" || k == "XBOXSERIES") return "Xbox Series X|S";
        if (k == "SAMSUNGTV") return "Samsung TV";
        if (k == "AMAZONFIRETV" || k == "FIRETV" || k == "AMAZONTV") return "Amazon Fire TV";
        if (k == "ANDROID") return "Android";
        if (k == "IOS") return "iOS";
        if (k == "WIN32" || k == "WINDOWS" || k == "WINPC") return "Windows PC";
        if (k.empty()) return k;
        std::string s = k;  // unknown token: Capitalised, the rest lower case
        for (size_t i = 1; i < s.size(); ++i) s[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
        return s;
    };
    std::string out;
    for (const auto& k : kinds) {
        std::string n = name(k);
        if (n.empty()) continue;
        if (!out.empty()) out += " / ";
        out += n;
    }
    return out;
}

void signInAndLoad(auth::AuthManager& am, xcloud::GssvClient& gssv) {
    if (!platform::dataDirWritable()) {
        std::string pathAndErr = platform::dataDir() + " (errno " + std::to_string(platform::dataDirErrno()) + ")";
        platform::notify(ui::trf(ui::Str::StorageNotWritable, pathAndErr),
                         "storage not writable (notification)");
    }
    if (g_installIncomplete.exchange(false))
        platform::notify(ui::trf(ui::Str::InstallIncomplete, platform::assetDir()), "install incomplete (notification)");
    const auto screen = g_ui->screen();
    if (screen != ui::Screen::Home && screen != ui::Screen::Loft) {
        g_ui->showSplash(ui::tr(am.hasStoredAccount() ? ui::Str::SigningIn : ui::Str::RequestingCode));
    } else {
        g_ui->setLoading(true, 0, 0);
    }
    std::string err;
    auto onCode = [](const auth::DeviceCode& dc) {
        if (g_cancel.load()) return;
        g_ui->showSignInProvider(provider::ProviderKind::XboxCloud, dc.userCode, dc.verificationUri);
    };
    std::string country;
    bool preview = false;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        country = g_settings.loginCountry;
        preview = g_settings.previewFeatures;
    }
    gssv.setLoginCountry(country);
    gssv.setPreviewFeatures(preview);
    if (!am.signIn(gssv, onCode, err, &g_cancel)) {
        XC_LOGE("sign-in failed: %s", err.c_str());
        const bool rejected = err.find("user interaction is required") != std::string::npos ||
                              err.find("invalid_grant") != std::string::npos ||
                              err.find("authorization_declined") != std::string::npos;
        updateAccountStatus([&](AccountStatusSnapshot& s) {
            s.xboxConnected = false;
            if (rejected) s.xboxNeedsReauth = true;
        });
        syncUiAccountStatus();
        if (g_cancel) {
            if (g_ui->screen() == ui::Screen::Splash || g_ui->screen() == ui::Screen::SignIn) {
                const auto snap = accountStatusSnapshot();
                if (snap.gfnConnected) g_ui->showHome();
                else g_ui->showOnboarding();
            }
            return;
        }
        std::string loginMessage;
        if (gssv.invalidCountry()) {
            loginMessage = country.empty() ? ui::tr(ui::Str::RegionRefused)
                                           : ui::trf(ui::Str::RegionRefusedAs, ui::loginCountryName(country));
        } else if (gssv.loginStatus() == 429) {
            loginMessage = ui::tr(ui::Str::LoginRateLimited);
        }
        const auto currentScreen = g_ui->screen();
        if (accountStatusSnapshot().gfnConnected) {
            publishCurrentCatalog();
            if (currentScreen == ui::Screen::Splash || currentScreen == ui::Screen::SignIn)
                g_ui->showHome(loginMessage.empty() ? ui::trf(ui::Str::SignInFailed, err) : loginMessage);
            g_ui->setLoading(false, 0, 0);
            return;
        }
        if (currentScreen == ui::Screen::Home || currentScreen == ui::Screen::Loft) {
            platform::notify(loginMessage.empty() ? ui::tr(ui::Str::OfflineMode) : loginMessage);
            g_ui->setLoading(false, 0, 0);
            if (!g_autoplay.title.empty()) XC_LOGI("AUTOPLAY END: sign-in failed");
            return;
        }
        if (gssv.invalidCountry()) {
            g_ui->showRegionRefused(loginMessage);
        } else if (gssv.loginStatus() == 429) {
            g_ui->showError(loginMessage);
        } else if (net::lastTlsProblem() == net::TlsProblem::Clock) {
            // The console's clock: a certificate isn't valid at its date (the
            // log line above has the details).
            g_ui->showError(ui::clockWarning(shell::caps().console, false, net::todayText()));
        } else if (net::lastTlsProblem() == net::TlsProblem::Untrusted ||
                   net::lastTlsProblem() == net::TlsProblem::NameMismatch) {
            g_ui->showError(ui::tr(ui::Str::ConnectionIntercepted));
        } else if (isNoInternetError(err) || isDnsOrSinkholeError(err)) {
            g_ui->showError(networkLookupMessage(err));
        } else if (err.find("2148916227") != std::string::npos ||
                   err.find("suspended or banned") != std::string::npos) {
            g_ui->showError(ui::tr(ui::Str::XboxAccountBanned),
                            am.redirectUrl().empty() ? "https://enforcement.xbox.com" : am.redirectUrl());
        } else if (err.find("2148916233") != std::string::npos ||
                   err.find("no Xbox profile") != std::string::npos) {
            g_ui->showError(ui::tr(ui::Str::XboxProfileMissing),
                            am.redirectUrl().empty() ? "https://www.xbox.com" : am.redirectUrl());
        } else if (err.find("2148916235") != std::string::npos) {
            g_ui->showError(ui::tr(ui::Str::XboxRegionNotSupported), am.redirectUrl());
        } else if (err.find("2148916236") != std::string::npos ||
                   err.find("2148916237") != std::string::npos) {
            g_ui->showError(ui::tr(ui::Str::XboxAdultVerificationRequired),
                            am.redirectUrl().empty() ? "https://www.xbox.com" : am.redirectUrl());
        } else if (err.find("2148916238") != std::string::npos) {
            g_ui->showError(ui::tr(ui::Str::XboxChildAccountFamily),
                            am.redirectUrl().empty() ? "https://account.microsoft.com/family" : am.redirectUrl());
        } else if (err.find("user interaction is required") != std::string::npos ||
                   err.find("invalid_grant") != std::string::npos ||
                   err.find("authorization_declined") != std::string::npos) {
            g_ui->showError(ui::tr(ui::Str::SignInInteractionRequired), am.redirectUrl());
        } else {
            g_ui->showError(ui::trf(ui::Str::SignInFailed, err), am.redirectUrl());
        }
        if (!g_autoplay.title.empty()) XC_LOGI("AUTOPLAY END: sign-in failed");
        return;
    }
    if (g_autoplay.consoles || g_autoplay.title == "XHOME") {
        // Remote Play probe: the user's own consoles. Not their names nor
        // full ids in the log.
        xcloud::GssvClient home("xhome");
        std::vector<xcloud::Console> consoles;
        if (!am.loginOffering(home, err) || !home.listConsoles(consoles, err)) {
            XC_LOGI("AUTOPLAY END: consoles: %s", err.c_str());
        } else {
            XC_LOGI("xhome: %zu console(s), region %s", consoles.size(), home.region().name.c_str());
            for (const auto& c : consoles)
                XC_LOGI("xhome console %.4s...: %s, power %s, path %s%s%s", c.serverId.c_str(), c.consoleType.c_str(),
                        c.powerState.c_str(), c.playPath.c_str(), c.outOfHomeWarning ? ", out-of-home warning" : "",
                        c.wirelessWarning ? ", wireless warning" : "");
            if (g_autoplay.title == "XHOME" && !consoles.empty()) {
                // Remote Play: the first console, as "My consoles" plays it.
                std::lock_guard<std::mutex> lock(g_argMutex);
                g_playTile = {};
                g_playTile.titleId = consoles.front().serverId;
                g_playTile.name = "Xbox";
                g_playTile.homeConsole = true;
                g_command = kPlay;
                return;
            }
            XC_LOGI("AUTOPLAY END: consoles listed");
        }
        // Listing consoles is diagnostic only. Finish normal sign-in so
        // the splash and its loading state are cleared.
    }
    if (!am.saved())  // the next start would ask for a code again: said now, not then
        platform::notify(ui::tr(ui::Str::SignInNotSaved), "the sign-in couldn't be saved (notification)");
    if (g_ui->screen() == ui::Screen::SignIn) {
        g_ui->showSplash(ui::tr(ui::Str::LoadingGames));
    }
    g_ui->setProfile(am.profile().gamertag, am.profile().gamerpicUrl, am.profile().gamerscore, am.profile().xuid);
    const std::string signedInSub = am.profile().subscription;
    g_ui->setSubscription(signedInSub);
    s_playtimeRemainingSeconds = am.profile().playtimeRemainingSeconds;
    g_ui->setPlaytime(am.profile().playtimeRemainingSeconds, am.profile().playtimeMaxSeconds,
                      am.profile().playtimeUnlimited);
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        g_subscription = signedInSub;
        g_xblAuth = am.profile().xblAuthorization;
        g_xuid = am.profile().xuid;
    }
    setPriceAuth(g_xblAuth, g_xuid);
    // Hidden games, favourites and play time are this Xbox account's: another account signed in
    // on the same console user gets its own, and the one before finds its own when it returns.
    {
        std::vector<std::string> favorites;
        bool changed = false;
        bool listSwitched = false;
        Settings snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            const Settings::ListsSwitch sw = g_settings.useListsOf(am.profile().xuid);
            if (sw != Settings::ListsSwitch::Same) {
                listSwitched = true;
                XC_LOGI("lists: %s for this Xbox account (%zu hidden, %zu favorites, %zu games with play time)",
                        sw == Settings::ListsSwitch::Changed ? "switched" : "kept", g_settings.hidden.size(),
                        g_settings.favorites.size(), g_settings.titlePlaytime.size());
            }
            if (sw == Settings::ListsSwitch::Changed) {
                changed = true;
                favorites = g_settings.favorites;
                g_ui->setSettings(ui::choiceFromSettings(g_settings));
                g_ui->setPrefs(g_settings.hidden, g_settings.librarySort == "az"        ? ui::LibrarySort::AZ
                                                  : g_settings.librarySort == "console" ? ui::LibrarySort::Console
                                                                                        : ui::LibrarySort::Recent,
                               g_settings.favorites, g_settings.wishlist, g_settings.gfnOwned);
            }
            snapshot = g_settings;
        }
        if (listSwitched) snapshot.save(settingsPath());  // warns itself
        if (changed) updateLibraryFavorites(favorites);
    }
    {
        Settings snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            g_settings.onboardingCompleted = true;
            g_settings.ensurePsboxUserId();
            snapshot = g_settings;
        }
        snapshot.save(settingsPath());
    }
    updateAccountStatus([&](AccountStatusSnapshot& s) {
        s.xboxConnected = true;
        s.xboxNeedsReauth = false;
        s.xboxGamertag = am.profile().gamertag;
        s.xboxXuid = am.profile().xuid;
        s.xboxSubscription = signedInSub;
    });
    syncUiAccountStatus();
    platform::notify(ui::trf(ui::Str::SignedInAs, am.profile().gamertag), "signed in (notification)");
    maybeScheduleUpdateCheck(false);
    std::vector<std::string> regions;
    for (const auto& r : gssv.session().regions) regions.push_back(r.name);
    const xcloud::Region* def = gssv.session().defaultRegion();
    g_ui->setRegions(regions, def ? def->name : std::string());
    loadLibrary(am, gssv);
}

}  // namespace

void loadLibrary(auth::AuthManager& am, xcloud::GssvClient& gssv, bool forceRefresh) {
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        gssv.setPreviewFeatures(g_settings.previewFeatures);
    }
    std::string err;
    if (!keepSignedIn(am, gssv, err)) XC_LOGW("sign-in renewal: %s", err.c_str());
    err.clear();

    std::shared_ptr<app::Library> existingLib;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        existingLib = s_library;
    }

    std::string storeMarket;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        storeMarket = g_settings.storeMarket(gssv.session().market);
    }
    stopHydration();
    if (existingLib && existingLib->market() != storeMarket) forceRefresh = true;
    if (!forceRefresh && existingLib && (existingLib->ownedKnown() || !existingLib->rows().empty())) {
        existingLib->setSubscription(g_subscription);
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            existingLib->setPlaytime(g_settings.titlePlaytime);
        }
        setPriceMarket(storeMarket, ui::catalogLanguage());
        setQueueClient(&gssv);
        XC_LOGI("library: delta-sync against active library (forceRefresh=%d)", forceRefresh);
        if (g_ui->screen() == ui::Screen::Splash || g_ui->screen() == ui::Screen::SignIn) {
            g_ui->showHome();
        }
        g_ui->setLoading(true, 0, 0);
        auto publish = [](const app::Library& lib) {
            std::shared_ptr<gfn::GfnCatalog> gfnCat;
            {
                std::lock_guard<std::mutex> lock(s_libraryMutex);
                gfnCat = s_gfnCatalog;
            }
            auto p = lib.progress();
            publishComposed(&lib, gfnCat.get(), p.active, p.done, p.total);
            g_ui->setFreeTierSession(lib.freeTierSessionSeconds());
        };
        struct PriceSyncPauseGuard {
            PriceSyncPauseGuard() { setPriceSyncPaused(true); }
            ~PriceSyncPauseGuard() { setPriceSyncPaused(false); }
        };
        size_t newCount = 0;
        {
            PriceSyncPauseGuard pricePause;
            newCount = existingLib->syncDelta(gssv, [&] { publish(*existingLib); }, err, ui::catalogLanguage(), storeMarket, &g_cancel);
        }
        if (g_cancel || g_quit) {
            g_ui->setLoading(false, 0, 0);
            return;
        }
        g_ui->setLoading(false, 0, 0);
        publish(*existingLib);

        if (newCount > 0) {
            std::string msg = ui::trf(ui::Str::LibraryUpdatedCount, std::to_string(newCount));
            if (!shell::caps().console) g_ui->showToast(msg);
            platform::notify(msg);
        } else if (existingLib->incomplete()) {
            libraryRefreshEnded(true);  // "Library incomplete, trying again", not "already up to date"
        } else if (forceRefresh) {
            std::string msg = ui::tr(ui::Str::LibraryUpToDate);
            if (!shell::caps().console) g_ui->showToast(msg);
            platform::notify(msg);
        }

        g_stopHydration = false;
        std::string xblAuth;
        {
            std::lock_guard<std::mutex> lock(g_argMutex);
            xblAuth = g_xblAuth;
        }
        platform::startThread(g_hydrationThread, [existingLib, publish, xblAuth] {
            platform::setThreadAffinity(platform::ThreadRole::Worker, "xcloud_hydr");
            auto changed = [&] { publish(*existingLib); };
            existingLib->loadFirstScreen(xblAuth, changed, &g_stopHydration);
            existingLib->loadFriends(xblAuth, changed, &g_stopHydration);
            existingLib->loadPlatforms(xblAuth, changed, &g_stopHydration);
            existingLib->hydrate(changed, &g_stopHydration);
            existingLib->loadFriends(xblAuth, changed, &g_stopHydration);
            g_ui->setLoading(false, 0, 0);
            if (!g_stopHydration) libraryRefreshEnded(existingLib->incomplete());
        });
        if (!g_autoplay.title.empty() && g_autoplay.title != "BENCH" && g_autoplay.title != "UPDATE" && g_autoplay.title != "AUTOTEST" &&
            g_autoplay.title != "XHOME" && !g_autoplay.consoles &&
            !g_autoplay.detailTest && !g_autoplay.libraryTest &&
            !g_autoplay.consolesTab && !g_autoplay.settingsTest && !g_autoplay.keysTest && !g_autoplay.padMapTest &&
            !g_autoplay.imeTest && !g_autoplay.vibeTest && !g_autoplay.searchTest && !g_autoplay.quickTest && !g_autoplay.crashTest && !g_autoplay.scrollTest &&
            !g_autoplay.gridTest && !g_autoplay.gameSettingsTest && !g_autoplay.publisherTest && !g_autoplay.friendsTest &&
            !g_autoplay.regionTest && !g_autoplay.mw4Test && !g_autoplay.v150Test && !g_autoplay.claimTest) {
            std::vector<ui::GameRow> rows = existingLib->rows();
            platform::sleepMs(6000);
            auto matchTile = [](const ui::GameTile& t, const std::string& target) {
                auto eq = [](std::string_view a, std::string_view b) {
                    if (a.size() != b.size()) return false;
                    for (size_t i = 0; i < a.size(); ++i)
                        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                            return false;
                    return true;
                };
                return eq(t.titleId, target) || eq(t.productId, target) || eq(t.name, target);
            };
            ui::GameTile tile;
            tile.titleId = g_autoplay.title;
            tile.name = g_autoplay.title;
            for (const auto& row : rows)
                for (const auto& t : row.tiles)
                    if (matchTile(t, g_autoplay.title) && tile.productId.empty()) tile = t;
            std::lock_guard<std::mutex> lock(g_argMutex);
            g_playTile = tile;
            g_command = kPlay;
        }
        return;
    }

    bool onSplash = (g_ui->screen() == ui::Screen::Splash || g_ui->screen() == ui::Screen::SignIn);
    if (onSplash) {
        g_ui->showSplash(ui::tr(ui::Str::LoadingGames));
    } else {
        g_ui->setLoading(true, 0, 0);
    }
    const bool keepCatalogVisible = existingLib && !onSplash;
    auto library = std::make_shared<app::Library>();
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        if (existingLib) {
            library->setAcquired(existingLib->acquiredProducts(), existingLib->acquiredTitles());
        }
        s_library = library;
    }
    existingLib.reset();
    library->setCachePath(libraryCachePath());
    library->setSubscription(g_subscription);
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        library->setFavorites(g_settings.favorites);
        library->setWishlist(g_settings.wishlist);
        library->setPlaytime(g_settings.titlePlaytime);
    }
    setPriceMarket(storeMarket, ui::catalogLanguage());
    setQueueClient(&gssv);
    bool shown = !onSplash;
    // Hands the library's current state to the UI (coalesced into a single rebuild).
    auto publish = [](const app::Library& lib) {
        std::shared_ptr<gfn::GfnCatalog> gfnCat;
        {
            std::lock_guard<std::mutex> lock(s_libraryMutex);
            gfnCat = s_gfnCatalog;
        }
        auto p = lib.progress();
        publishComposed(&lib, gfnCat.get(), p.active, p.done, p.total);
    };
    bool ok = false;
    {
        struct PriceSyncPauseGuard {
            PriceSyncPauseGuard() { setPriceSyncPaused(true); }
            ~PriceSyncPauseGuard() { setPriceSyncPaused(false); }
        } pricePause;
        ok = library->load(gssv, ui::catalogLanguage(),
                           [&] {
                               // A refresh keeps the published catalog usable while the shelves arrive.
                               if (keepCatalogVisible) return;
                               publish(*library);
                               if (!shown) {
                                   shown = true;
                                   if (g_ui->screen() == ui::Screen::Splash || g_ui->screen() == ui::Screen::SignIn) {
                                       g_ui->showHome();
                                   }
                               }
                           },
                           err,
                           forceRefresh, storeMarket);
    }
    if (!ok) {
        ui::GameTile dummy;
        if (g_ui->screen() == ui::Screen::Home || g_ui->screen() == ui::Screen::Loft || g_ui->firstTile(dummy)) {
            if (g_ui->screen() == ui::Screen::Splash || g_ui->screen() == ui::Screen::SignIn) {
                g_ui->showHome();
            }
            platform::notify(ui::tr(ui::Str::OfflineMode));
            g_ui->setLoading(false, 0, 0);
            return;
        }
        if (isNoInternetError(err) || isDnsOrSinkholeError(err)) {
            g_ui->showError(networkLookupMessage(err));
        } else {
            g_ui->showError(ui::trf(ui::Str::LibraryFailed, err));
        }
        return;
    }
    if (keepCatalogVisible) publish(*library);
    if (forceRefresh) {
        std::string msg = ui::tr(ui::Str::LibraryUpToDate);
        if (!shell::caps().console) g_ui->showToast(msg);
        platform::notify(msg);
    }
    if (g_ui->screen() == ui::Screen::Splash || g_ui->screen() == ui::Screen::SignIn) {
        g_ui->showHome();
    }
    {
        std::set<std::string> wishSet;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            wishSet.insert(g_settings.wishlist.begin(), g_settings.wishlist.end());
        }
        if (!wishSet.empty()) {
            static std::set<std::string> notifiedGp;
            for (const auto& tile : library->gamePassSearchPool()) {
                if (wishSet.count(tile.productId) && !notifiedGp.count(tile.productId)) {
                    notifiedGp.insert(tile.productId);
                    platform::notify(ui::trf(ui::Str::WishlistInGamePass, tile.name));
                }
            }
        }
    }
    // The account's own games, the catalog names for the search, then hero
    // art and descriptions keep arriving while the user browses/plays. The
    // thread gets its own GssvClient copy.
    g_stopHydration = false;
    std::string xblAuth;
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        xblAuth = g_xblAuth;
    }
    platform::startThread(g_hydrationThread, [library, publish, owned = gssv, xblAuth] {
        platform::setThreadAffinity(platform::ThreadRole::Worker, "xcloud_hydr");
        auto changed = [&] { publish(*library); };
        library->loadFirstScreen(xblAuth, changed, &g_stopHydration);
        library->loadFriends(xblAuth, changed, &g_stopHydration);
        library->loadOwned(owned, changed, &g_stopHydration);
        library->loadCatalogNames(changed, &g_stopHydration);
        library->loadPlatforms(xblAuth, changed, &g_stopHydration);
        library->hydrate(changed, &g_stopHydration);
        library->loadFriends(xblAuth, changed, &g_stopHydration);
        g_ui->setLoading(false, 0, 0);
        if (!g_stopHydration) libraryRefreshEnded(library->incomplete());
    });
    if (!g_autoplay.title.empty() && g_autoplay.title != "BENCH" && g_autoplay.title != "UPDATE" && g_autoplay.title != "AUTOTEST" &&
        g_autoplay.title != "XHOME" && !g_autoplay.consoles &&
        !g_autoplay.detailTest && !g_autoplay.libraryTest &&
        !g_autoplay.consolesTab && !g_autoplay.settingsTest && !g_autoplay.keysTest && !g_autoplay.padMapTest &&
        !g_autoplay.imeTest && !g_autoplay.vibeTest && !g_autoplay.searchTest && !g_autoplay.quickTest && !g_autoplay.crashTest && !g_autoplay.scrollTest &&
        !g_autoplay.gridTest && !g_autoplay.gameSettingsTest && !g_autoplay.publisherTest && !g_autoplay.friendsTest &&
        !g_autoplay.regionTest && !g_autoplay.mw4Test && !g_autoplay.v150Test && !g_autoplay.claimTest) {
        std::vector<ui::GameRow> rows = library->rows();
        platform::sleepMs(6000);  // leave the home screen up for ui.ppm
        ui::GameTile tile;
        tile.titleId = g_autoplay.title;
        tile.name = g_autoplay.title;
        auto matchTile = [](const ui::GameTile& t, const std::string& target) {
            auto eq = [](std::string_view a, std::string_view b) {
                if (a.size() != b.size()) return false;
                for (size_t i = 0; i < a.size(); ++i)
                    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                        return false;
                return true;
            };
            return eq(t.titleId, target) || eq(t.productId, target) || eq(t.name, target);
        };
        for (const auto& row : rows)
            for (const auto& t : row.tiles)
                if (matchTile(t, g_autoplay.title) && tile.productId.empty()) tile = t;
        std::lock_guard<std::mutex> lock(g_argMutex);
        g_playTile = tile;
        g_command = kPlay;
    }
}

namespace {

// The worker's life, for closing: 0 not started, 1 running, 2 left its loop.
std::mutex g_workerStateMutex;
std::condition_variable g_workerStateCv;
int g_workerState = 0;
platform::Thread g_workerThread;

void setWorkerState(int state) {
    {
        std::lock_guard<std::mutex> lock(g_workerStateMutex);
        g_workerState = state;
    }
    g_workerStateCv.notify_all();
}

}  // namespace

void startWorker() {
    setWorkerState(1);
    platform::startThread(g_workerThread, [] {
        worker();
        setWorkerState(2);
    }, 2u << 20);
}

void requestQuit() {
    g_quit = true;
    g_cancel = true;  // what the worker is doing (a stream, a sign-in waiting) ends
    g_gfnLinkCancel.store(true);
}

bool waitForWorker(uint32_t ms) {
    bool done = false;
    {
        std::unique_lock<std::mutex> lock(g_workerStateMutex);
        done = g_workerStateCv.wait_for(lock, std::chrono::milliseconds(ms), [] { return g_workerState != 1; });
    }
    if (done && g_workerThread.joinable()) {
        g_workerThread.join();
    }
    return done;
}

void runTrophySync(auth::AuthManager& am, xcloud::GssvClient& gssv, bool forceFetchIcons) {
    (void)am;
    (void)gssv;
    trophy::requestTrophySync(forceFetchIcons);
}

void runRemoveTrophies() {
    trophy::requestRemoveTrophies();
}

void worker() {
    platform::setThreadAffinity(platform::ThreadRole::Worker, "xcloud_worker");
    if (g_autoplay.title == "BENCH") {
        platform::Thread t;  // same big stack as the stream's video thread
        platform::startThread(t, runDecodeBench);
        t.join();
        for (;;) platform::sleepMs(1000);
    }
    if (g_autoplay.tlsCheck) {
        // How refused certificates are told apart, on the console's own TLS.
        static const char* kNames[] = {"none", "clock", "untrusted", "name mismatch", "other"};
        for (const char* url : {"https://login.live.com/", "https://CIA.core.gssv-play-prod.xboxlive.com/",
                                "https://expired.badssl.com/", "https://self-signed.badssl.com/",
                                "https://wrong.host.badssl.com/"}) {
            net::Request req;
            req.url = url;
            auto r = net::perform(req);
            XC_LOGI("tlscheck %s: status %d, problem %s; %s", url, r.status,
                    kNames[static_cast<int>(net::lastTlsProblem())], r.error.c_str());
        }
        XC_LOGI("AUTOPLAY END: tls check (date %s)", net::todayText().c_str());
        return;
    }
    auth::AuthManager am(accountPath());  // this console user's own sign-in
    auth::GfnAuthManager gfnAm(gfnAccountPath());
    xcloud::GssvClient gssv, home("xhome");
    for (;;) {
        int cmd = g_command.exchange(kNone);
        g_cancel = false;
        if (g_quit) break;  // closing (desktop): the command before it was cancelled
        switch (cmd) {
            case kSignIn: {
                const bool hasXbox = am.hasStoredAccount();
                const bool hasGfn = gfnAm.hasStoredAccount();
                bool onboarded = false;
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    onboarded = g_settings.onboardingCompleted;
                }
                if (!hasXbox) setInitialLibrary(nullptr);
                if (!hasGfn) setInitialGfnCatalog(nullptr);
                if (g_autoplay.provider == provider::ProviderKind::GeForceNow &&
                    !g_autoplay.title.empty() && g_autoplay.title != "AUTOTEST" &&
                    g_autoplay.title != "UPDATE" && g_autoplay.title != "XHOME") {
                    if (hasGfn) loadGfnCatalog(gfnAm, false, true);
                    else signInGfnInteractive(gfnAm);
                    if (g_cancel || g_quit) break;
                    std::shared_ptr<gfn::GfnCatalog> catalog;
                    {
                        std::lock_guard<std::mutex> lock(s_libraryMutex);
                        catalog = s_gfnCatalog;
                    }
                    if (!catalog || !accountStatusSnapshot().gfnConnected) {
                        XC_LOGI("AUTOPLAY END: GFN account unavailable");
                        break;
                    }
                    const auto tile = CatalogComposer(nullptr, catalog.get(), false, true).gfnAutoplayTile(g_autoplay.title);
                    if (!tile.playable) {
                        XC_LOGI("AUTOPLAY END: GFN title missing or unavailable");
                        break;
                    }
                    g_ui->showLaunching(tile, ui::tr(ui::Str::Connecting));
                    std::lock_guard<std::mutex> lock(g_argMutex);
                    g_playTile = tile;
                    g_command = kPlay;
                    break;
                }
                if (!hasXbox && !hasGfn) {
                    publishCurrentCatalog();
                    if (g_autoplay.provider == provider::ProviderKind::GeForceNow) {
                        signInGfnInteractive(gfnAm);
                    } else if (!g_autoplay.title.empty()) {
                        signInAndLoad(am, gssv);
                        if (!g_quit && am.signedIn()) loadConsoles(am, home);
                    } else if (!onboarded) {
                        g_ui->showOnboarding();
                    } else {
                        syncUiAccountStatus();
                        g_ui->showHome();
                    }
                    break;
                }
                if (hasGfn) {
                    updateAccountStatus([](AccountStatusSnapshot& s) { s.gfnConnecting = true; });
                    syncUiAccountStatus();
                }
                struct GfnConnectingGuard {
                    bool active = false;
                    ~GfnConnectingGuard() {
                        if (!active) return;
                        bool cleared = false;
                        updateAccountStatus([&](AccountStatusSnapshot& s) {
                            if (s.gfnConnecting) {
                                s.gfnConnecting = false;
                                cleared = true;
                            }
                        });
                        if (cleared) syncUiAccountStatus();
                    }
                } gfnConnectingGuard{hasGfn};
                platform::Thread gfnEarlyAuthThread;
                struct ThreadJoinGuard {
                    platform::Thread& t;
                    bool started = false;
                    ~ThreadJoinGuard() {
                        if (started) t.join();
                    }
                } gfnEarlyAuthGuard{gfnEarlyAuthThread, false};
                if (!platform::isPS4() && hasXbox && hasGfn && !g_quit && !g_cancel) {
                    // Authenticate/refresh GFN token in parallel with Xbox boot so the GFN
                    // tab unlocks with its cached catalog as soon as Home opens.
                    gfnEarlyAuthGuard.started = platform::startThread(gfnEarlyAuthThread, [&] {
                        std::string earlyErr;
                        const bool fresh = gfnAm.ensureFresh(earlyErr);
                        if (!fresh && (gfnAm.lastAuthRejected() || !gfnAm.hasStoredAccount())) {
                            updateGfnStatusFromAuth(gfnAm, false, true);
                            return;
                        }
                        std::shared_ptr<gfn::GfnCatalog> cached;
                        {
                            std::lock_guard<std::mutex> lock(s_libraryMutex);
                            cached = s_gfnCatalog;
                        }
                        const bool wasShared = (cached != nullptr);
                        if (!cached) {
                            cached = std::make_shared<gfn::GfnCatalog>();
                            cached->setCachePath(gfnLibraryCachePath());
                            cached->loadCache();
                        }
                        if (!wasShared && cached->loaded()) {
                            std::string storeFilter;
                            std::vector<std::string> favorites;
                            std::map<std::string, uint64_t> playtime;
                            {
                                std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                                storeFilter = g_settings.gfnPreferredStore;
                                favorites = g_settings.favorites;
                                playtime = g_settings.titlePlaytime;
                            }
                            cached->setTier(gfnAm.profile().tier);
                            cached->setStoreFilter(storeFilter);
                            cached->setFavorites(favorites);
                            cached->setPlaytime(playtime);
                            applyExternalOwnedAndGiveaways(cached.get());
                            std::lock_guard<std::mutex> libraryLock(s_libraryMutex);
                            s_gfnCatalog = cached;
                        }
                        updateGfnStatusFromAuth(gfnAm, true, false, cached.get());
                        if (cached->loaded()) {
                            publishCurrentCatalog();
                        }
                    }, 256u << 10);
                }
                if (hasXbox && !g_quit && !g_cancel) {
                    signInAndLoad(am, gssv);
                    if (!g_quit && !g_cancel && am.signedIn()) {
                        loadConsoles(am, home);
                        bool syncTrophies = false;
                        {
                            std::lock_guard<std::mutex> lock(g_settingsMutex);
                            syncTrophies = g_settings.syncTrophies;
                        }
                        if (syncTrophies && !g_cancel && !g_quit) {
                            trophy::requestTrophySync(true);
                        }
                    }
                }
                if (gfnEarlyAuthGuard.started) {
                    gfnEarlyAuthGuard.t.join();
                    gfnEarlyAuthGuard.started = false;
                }
                if (hasGfn && !g_quit && !g_cancel) {
                    loadGfnCatalog(gfnAm, false, true, false);
                    if (!g_quit && !g_cancel && g_autoplay.title.empty() && gfnAm.signedIn()) {
                        const std::string sessionPath = gfnActiveSessionPath();
                        bool resumedFromLocal = false;
                        gfn::PersistedGfnSession saved;
                        if (gfn::loadPersistedGfnSession(sessionPath, saved)) {
                            const auto& prof = gfnAm.profile();
                            const bool userMismatch = !saved.userId.empty() && !prof.userId.empty() &&
                                                      saved.userId != prof.userId;
                            const bool providerMismatch = !saved.providerName.empty() && !prof.providerName.empty() &&
                                                          saved.providerName != prof.providerName;
                            const bool expired = gfn::isPersistedGfnSessionExpired(saved, gfn::gfnCurrentEpochMs());
                            if (userMismatch || providerMismatch || expired) {
                                gfn::clearPersistedGfnSession(sessionPath);
                            } else if (!g_playPending.load() && g_command.load() == kNone) {
                                std::string gfnRegion;
                                {
                                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                                    gfnRegion = g_settings.gfnRegion;
                                }
                                gfn::GfnSessionClient probe(prof, gfnAm.endpoints(), gfnRegion);
                                probe.attachSession(saved.sessionId, saved.controlBase, saved.regionalBase);
                                std::string probeErr;
                                bool polled = probe.pollSessionStatus(probeErr);
                                if (!polled && probe.lastStatus() == 401 && !g_quit && !g_cancel) {
                                    std::string refreshErr;
                                    if (gfnAm.ensureFresh(refreshErr, true)) {
                                        probe.updateCredentials(gfnAm.profile());
                                        probeErr.clear();
                                        polled = probe.pollSessionStatus(probeErr);
                                    }
                                }
                                const bool alive = polled && !probe.isFailed();
                                const int st = probe.lastStatus();
                                const bool srvFailed = probe.isFailed();
                                const int qPos = probe.queuePosition();
                                const bool isReady = probe.isReady();
                                const std::string newCtrl = probe.activeControlBase();
                                probe.detachSession();

                                if (!alive) {
                                    if (srvFailed || st == 404 || st == 410) {
                                        gfn::clearPersistedGfnSession(sessionPath);
                                    }
                                    XC_LOGI("gfn: persisted session not resumed (app=%s status=%d failed=%d err=%s)",
                                            saved.appId.c_str(), st, srvFailed ? 1 : 0, probeErr.c_str());
                                } else {
                                    if (!newCtrl.empty() && newCtrl != saved.controlBase) {
                                        saved.controlBase = newCtrl;
                                        saved.savedAtEpochMs = gfn::gfnCurrentEpochMs();
                                        gfn::savePersistedGfnSession(sessionPath, saved);
                                    }
                                    ui::GameTile tile;
                                    {
                                        std::shared_ptr<gfn::GfnCatalog> catalog;
                                        {
                                            std::lock_guard<std::mutex> lock(s_libraryMutex);
                                            catalog = s_gfnCatalog;
                                        }
                                        if (catalog) {
                                            CatalogComposer composer(nullptr, catalog.get(), false, true);
                                            tile = composer.gfnAutoplayTile(saved.appId);
                                            if (tile.titleId.empty() && !saved.productId.empty()) {
                                                tile = composer.tile(saved.productId, saved.appId);
                                            }
                                        }
                                    }
                                    if (!tile.playable || tile.titleId.empty()) {
                                        tile.provider = provider::ProviderKind::GeForceNow;
                                        tile.titleId = saved.appId;
                                        tile.productId = saved.productId;
                                        tile.name = saved.gameName.empty() ? saved.appId : saved.gameName;
                                        tile.tileUrl = saved.tileUrl;
                                        tile.playable = true;
                                    }
                                    bool queuedResume = false;
                                    {
                                        std::lock_guard<std::mutex> lock(g_argMutex);
                                        if (!g_quit && !g_cancel && !g_playPending.load() && g_command.load() == kNone) {
                                            g_playTile = tile;
                                            g_playPending = true;
                                            g_command = kPlay;
                                            queuedResume = true;
                                        }
                                    }
                                    if (queuedResume) {
                                        resumedFromLocal = true;
                                        g_ui->showLaunching(tile, ui::tr(ui::Str::GfnResumingSession));
                                        XC_LOGI("gfn: auto-resuming persisted session for %s (queuePos=%d ready=%d)",
                                                saved.appId.c_str(), qPos, isReady ? 1 : 0);
                                    }
                                }
                            }
                        }
                        if (!resumedFromLocal && !g_quit && !g_cancel && !g_playPending.load() && g_command.load() == kNone) {
                            std::string gfnRegion;
                            {
                                std::lock_guard<std::mutex> lock(g_settingsMutex);
                                gfnRegion = g_settings.gfnRegion;
                            }
                            gfn::GfnSessionClient disc(gfnAm.profile(), gfnAm.endpoints(), gfnRegion);
                            std::vector<gfn::DiscoveredGfnSession> found;
                            std::string discErr;
                            bool discOk = disc.discoverActiveSessions(found, discErr);
                            if (!discOk && disc.lastStatus() == 401 && !g_quit && !g_cancel) {
                                std::string refreshErr;
                                if (gfnAm.ensureFresh(refreshErr, true)) {
                                    disc.updateCredentials(gfnAm.profile());
                                    discErr.clear();
                                    discOk = disc.discoverActiveSessions(found, discErr);
                                }
                            }
                            if (discOk && !found.empty()) {
                                const auto& d = found.front();
                                if (d.status == 1 || d.status == 4 || d.status == 5 || d.status == 6) {
                                    ui::GameTile tile;
                                    {
                                        std::shared_ptr<gfn::GfnCatalog> catalog;
                                        {
                                            std::lock_guard<std::mutex> lock(s_libraryMutex);
                                            catalog = s_gfnCatalog;
                                        }
                                        if (catalog) {
                                            CatalogComposer composer(nullptr, catalog.get(), false, true);
                                            tile = composer.gfnAutoplayTile(d.appId);
                                        }
                                    }
                                    if (!tile.playable || tile.titleId.empty()) {
                                        tile.provider = provider::ProviderKind::GeForceNow;
                                        tile.titleId = d.appId;
                                        tile.name = d.title.empty() ? d.appId : d.title;
                                        tile.playable = true;
                                    }
                                    gfn::PersistedGfnSession persisted;
                                    persisted.sessionId = d.sessionId;
                                    persisted.appId = d.appId;
                                    persisted.productId = tile.productId;
                                    persisted.gameName = tile.name;
                                    persisted.tileUrl = tile.tileUrl;
                                    persisted.userId = gfnAm.profile().userId;
                                    persisted.providerName = gfnAm.profile().providerName;
                                    persisted.controlBase = d.controlBase;
                                    persisted.regionalBase = d.regionalBase;
                                    persisted.savedAtEpochMs = gfn::gfnCurrentEpochMs();
                                    gfn::savePersistedGfnSession(sessionPath, persisted);

                                    bool queuedResume = false;
                                    {
                                        std::lock_guard<std::mutex> lock(g_argMutex);
                                        if (!g_quit && !g_cancel && !g_playPending.load() && g_command.load() == kNone) {
                                            g_playTile = tile;
                                            g_playPending = true;
                                            g_command = kPlay;
                                            queuedResume = true;
                                        }
                                    }
                                    if (queuedResume) {
                                        g_ui->showLaunching(tile, ui::tr(ui::Str::GfnResumingSession));
                                        XC_LOGI("gfn: auto-resuming discovered CloudMatch session for %s (status=%d queuePos=%d)",
                                                d.appId.c_str(), d.status, d.queuePosition);
                                    }
                                } else if (d.status == 2 || d.status == 3) {
                                    XC_LOGI("gfn: CloudMatch session active on another device (app=%s status=%d); skipping boot hijack (click Play to take over)",
                                            d.appId.c_str(), d.status);
                                }
                            }
                        }
                    }
                }
                break;
            }
            case kSignInXbox:
                signInAndLoad(am, gssv);
                if (!g_quit && am.signedIn()) {
                    loadConsoles(am, home);
                    bool syncTrophies = false;
                    {
                        std::lock_guard<std::mutex> lock(g_settingsMutex);
                        syncTrophies = g_settings.syncTrophies;
                    }
                    if (syncTrophies && !g_cancel && !g_quit) {
                        trophy::requestTrophySync(true);
                    }
                }
                break;
            case kSignOutXbox:
                signOutXbox(am, gssv, home);
                if (!am.signedIn() && !am.hasStoredAccount() && !gfnAm.signedIn() && !gfnAm.hasStoredAccount()) {
                    g_ui->showOnboarding();
                }
                break;
            case kSignInGfn:
                signInGfnInteractive(gfnAm);
                break;
            case kSwitchGfnProvider: {
                std::string preferredProvider;
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    preferredProvider = g_settings.gfnProvider;
                }
                GfnProviderRollback rollback;
                {
                    std::lock_guard<std::mutex> lock(g_argMutex);
                    rollback = std::move(g_gfnProviderRollback);
                    g_gfnProviderRollback = {};
                }
                if (gfnAm.signedIn() || gfnAm.hasStoredAccount()) {
                    const bool alreadyOnTarget =
                        !preferredProvider.empty() &&
                        gfnAm.profileMatchesProvider(preferredProvider) &&
                        !auth::isDiscontinuedGfnPartnerHost(gfnAm.profile().streamingBaseUrl) &&
                        !auth::isDiscontinuedGfnPartnerCode(gfnAm.profile().providerName);
                    if (alreadyOnTarget) {
                        loadGfnCatalog(gfnAm, true, false);
                    } else if (!signInGfnInteractive(gfnAm, /*forceInteractive=*/true)) {
                        // Sign-in cancelled or failed while previous GFN account is still active:
                        // restore previous provider/region/zones so Account Center & Server Region stay consistent.
                        if (rollback.valid && (gfnAm.signedIn() || gfnAm.hasStoredAccount())) {
                            std::string store;
                            Settings snapshot;
                            {
                                std::lock_guard<std::mutex> lock(g_settingsMutex);
                                g_settings.gfnProvider = rollback.provider;
                                g_settings.gfnRegion = rollback.region;
                                g_settingsVersion.fetch_add(1);
                                store = g_settings.gfnPreferredStore;
                                snapshot = g_settings;
                            }
                            snapshot.save(settingsPath());
                            if (g_ui) {
                                g_ui->setGfnRegions(rollback.regions);
                                g_ui->setGfnSettings(rollback.region, store, rollback.provider);
                            }
                        }
                    }
                } else if (g_ui && g_ui->screen() == ui::Screen::Splash) {
                    g_ui->showAccountCenter();
                }
                break;
            }
            case kSignOutGfn:
                signOutGfn(gfnAm);
                if (!am.signedIn() && !am.hasStoredAccount() && !gfnAm.signedIn() && !gfnAm.hasStoredAccount()) {
                    g_ui->showOnboarding();
                }
                break;
            case kReloadGfnLibrary:
                if (gfnAm.signedIn() || gfnAm.hasStoredAccount()) {
                    std::string err;
                    if (gfnAm.ensureFresh(err) && !g_cancel && !g_quit && !gfnAm.profile().alsToken().empty()) {
                        gfn::GfnClient client(gfnAm.endpoints(), gfnAm.profile());
                        std::vector<std::string> linkedStores;
                        std::vector<provider::GfnLinkedStoreInfo> linkedDetails;
                        std::string storesErr;
                        int syncedGames = 0;
                        if (client.fetchUserAccountStores(gfnAm.profile().alsToken(), linkedStores, storesErr,
                                                          &syncedGames, &linkedDetails)) {
                            gfnAm.setLinkedStoreDetails(linkedDetails);
                            updateGfnStatusFromAuth(gfnAm, true, false);
                        }
                        const auto storesToSync = gfnAm.profile().linkedStores;
                        for (const auto& st : storesToSync) {
                            if (g_cancel || g_quit) break;
                            if (!gfn::isStoreSyncSupported(st)) continue;
                            std::string syncErr;
                            client.syncStoreLibrary(gfnAm.profile().alsToken(), st, syncErr, &g_cancel, 5000);
                        }
                    }
                    loadGfnCatalog(gfnAm, true, false);
                } else {
                    g_ui->setLoading(false, 0, 0);
                }
                break;
            case kLinkGfnStore: {
                g_gfnLinkCancel.store(false);
                std::string targetStore;
                {
                    std::lock_guard<std::mutex> lock(g_argMutex);
                    targetStore = g_gfnStoreArg;
                    g_gfnStoreArg.clear();
                }
                targetStore = normalizeGfnStore(targetStore);
                if (targetStore.empty() || !gfn::isStoreLinkingSupported(targetStore)) {
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        s.gfnStoreLink.error = "Store linking is not supported for this storefront";
                    });
                    syncUiAccountStatus();
                    break;
                }
                if (!(gfnAm.signedIn() || gfnAm.hasStoredAccount())) {
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        s.gfnStoreLink.error = ui::tr(ui::Str::GfnStoreSignInRequired);
                    });
                    syncUiAccountStatus();
                    break;
                }
                std::string err;
                const bool fresh = gfnAm.ensureFresh(err);
                const std::string alsTok = gfnAm.profile().alsToken();
                if (!fresh || alsTok.empty()) {
                    if (gfnAm.lastAuthRejected()) {
                        updateGfnStatusFromAuth(gfnAm, false, true);
                    }
                    const std::string msg = err.empty() ? ui::tr(ui::Str::GfnStoreSignInRequired) : err;
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        s.gfnStoreLink.error = msg;
                    });
                    syncUiAccountStatus();
                    break;
                }

                const std::string plat = platform::platformName();
                const bool isMobile = (plat == "Android" || plat == "iOS");
                const bool allowLoopback = shell::caps().openUrl && !shell::caps().console && !isMobile;

                updateAccountStatus([&](AccountStatusSnapshot& s) {
                    s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                    s.gfnStoreLink.active = true;
                    s.gfnStoreLink.busy = true;
                    s.gfnStoreLink.store = targetStore;
                    s.gfnStoreLink.mode = allowLoopback ? "loopback" : "device_code";
                    s.gfnStoreLink.statusText = ui::tr(ui::Str::GfnStoreLinkingWait);
                });
                syncUiAccountStatus();

                std::atomic<bool> combinedCancel{false};
                std::atomic<bool> monitorDone{false};
                platform::Thread cancelMonitor;
                const bool monitorStarted = platform::startThread(cancelMonitor, [&] {
                    while (!monitorDone.load(std::memory_order_acquire)) {
                        if (g_gfnLinkCancel.load() || g_cancel.load() || g_quit.load()) {
                            combinedCancel.store(true);
                            break;
                        }
                        platform::sleepMs(50);
                    }
                }, 128u << 10);

                auto onChallenge = [&](const gfn::GfnAlsChallenge& ch) {
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        s.gfnStoreLink.active = true;
                        s.gfnStoreLink.busy = true;
                        s.gfnStoreLink.cancelling = g_gfnLinkCancel.load();
                        s.gfnStoreLink.store = ch.store.empty() ? targetStore : ch.store;
                        s.gfnStoreLink.mode = ch.mode;
                        s.gfnStoreLink.userCode = ch.userCode;
                        s.gfnStoreLink.verificationUri = ch.verificationUri;
                        s.gfnStoreLink.verificationUriComplete = !ch.verificationUriComplete.empty()
                                                                     ? ch.verificationUriComplete
                                                                     : ch.loginUrl;
                        s.gfnStoreLink.statusText = (ch.mode == "loopback")
                            ? ui::tr(ui::Str::GfnStoreLinkingWait)
                            : ui::trf(ui::Str::GfnStoreLinkCodeHint,
                                      ch.verificationUri.empty() ? std::string("geforcenow.com/connect") : ch.verificationUri);
                        s.gfnStoreLink.error.clear();
                    });
                    syncUiAccountStatus();
                };
                auto openUrlCb = [](const std::string& url) { return shell::openUrl(url); };

                gfn::GfnClient client(gfnAm.endpoints(), gfnAm.profile());
                const std::atomic<bool>* cancelPtr = monitorStarted ? &combinedCancel : &g_gfnLinkCancel;
                const bool ok = client.linkStore(alsTok, targetStore, allowLoopback, onChallenge, openUrlCb,
                                                 err, cancelPtr);

                monitorDone.store(true, std::memory_order_release);
                if (monitorStarted) cancelMonitor.join();

                const bool wasCancelled = g_gfnLinkCancel.load() || g_cancel.load() || g_quit.load();
                g_gfnLinkCancel.store(false);

                if (ok) {
                    std::vector<std::string> linkedStores;
                    std::vector<provider::GfnLinkedStoreInfo> linkedDetails;
                    std::string storesErr;
                    int syncedGames = 0;
                    if (client.fetchUserAccountStores(alsTok, linkedStores, storesErr, &syncedGames, &linkedDetails)) {
                        gfnAm.setLinkedStoreDetails(linkedDetails);
                    }
                    updateAccountStatus([](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                    });
                    loadGfnCatalog(gfnAm, true, false);
                    platform::notify(ui::tr(ui::Str::GfnStoreLinked));
                    if (g_ui && !shell::caps().console) {
                        g_ui->showToast(ui::tr(ui::Str::GfnStoreLinked));
                    }
                } else {
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        if (!wasCancelled && !err.empty()) {
                            s.gfnStoreLink.error = err;
                        }
                    });
                    syncUiAccountStatus();
                    if (!wasCancelled && !err.empty()) {
                        XC_LOGW("gfn store link failed (%s): %s", targetStore.c_str(), err.c_str());
                        platform::notify(err);
                    }
                }
                break;
            }
            case kSyncGfnStore: {
                std::string targetStore;
                {
                    std::lock_guard<std::mutex> lock(g_argMutex);
                    targetStore = g_gfnStoreArg;
                    g_gfnStoreArg.clear();
                }
                targetStore = normalizeGfnStore(targetStore);
                if (!(gfnAm.signedIn() || gfnAm.hasStoredAccount())) {
                    updateAccountStatus([](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        s.gfnStoreLink.error = ui::tr(ui::Str::GfnStoreSignInRequired);
                    });
                    syncUiAccountStatus();
                    break;
                }
                std::string err;
                const bool fresh = gfnAm.ensureFresh(err);
                const std::string alsTok = gfnAm.profile().alsToken();
                if (!fresh || alsTok.empty()) {
                    if (gfnAm.lastAuthRejected()) updateGfnStatusFromAuth(gfnAm, false, true);
                    const std::string msg = err.empty() ? ui::tr(ui::Str::GfnStoreSignInRequired) : err;
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        s.gfnStoreLink.error = msg;
                    });
                    syncUiAccountStatus();
                    break;
                }
                updateAccountStatus([&](AccountStatusSnapshot& s) {
                    s.gfnStoreLink.busy = true;
                    s.gfnStoreLink.store = targetStore;
                    std::string storeLabel;
                    if (!targetStore.empty()) {
                        for (const auto& d : s.gfnLinkedStoreDetails) {
                            if (gfn::normalizeStoreKey(d.store) == gfn::normalizeStoreKey(targetStore)) {
                                storeLabel = d.displayName;
                                break;
                            }
                        }
                        if (storeLabel.empty()) storeLabel = targetStore;
                    }
                    s.gfnStoreLink.statusText = storeLabel.empty()
                        ? std::string(ui::tr(ui::Str::GfnStoreSyncing))
                        : (storeLabel + ": " + ui::tr(ui::Str::GfnStoreSyncing));
                    s.gfnStoreLink.error.clear();
                });
                syncUiAccountStatus();

                gfn::GfnClient client(gfnAm.endpoints(), gfnAm.profile());
                if (targetStore == "epic") {
                    g_gfnLinkCancel.store(false);
                    std::atomic<bool> combinedCancel{false};
                    std::atomic<bool> monitorDone{false};
                    platform::Thread cancelMonitor;
                    const bool monitorStarted = platform::startThread(cancelMonitor, [&] {
                        while (!monitorDone.load(std::memory_order_acquire)) {
                            if (g_gfnLinkCancel.load() || g_cancel.load() || g_quit.load()) {
                                combinedCancel.store(true);
                                break;
                            }
                            platform::sleepMs(50);
                        }
                    }, 128u << 10);
                    auto onChallenge = [&](const gfn::GfnAlsChallenge& ch) {
                        updateAccountStatus([&](AccountStatusSnapshot& s) {
                            s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                            s.gfnStoreLink.active = true;
                            s.gfnStoreLink.busy = true;
                            s.gfnStoreLink.cancelling = g_gfnLinkCancel.load();
                            s.gfnStoreLink.store = ch.store.empty() ? targetStore : ch.store;
                            s.gfnStoreLink.mode = ch.mode;
                            s.gfnStoreLink.userCode = ch.userCode;
                            s.gfnStoreLink.verificationUri = ch.verificationUri;
                            s.gfnStoreLink.verificationUriComplete = !ch.verificationUriComplete.empty()
                                                                         ? ch.verificationUriComplete
                                                                         : ch.loginUrl;
                            s.gfnStoreLink.statusText = ch.userCode.empty()
                                ? ui::tr(ui::Str::GfnStoreLinkingWait)
                                : ui::trf(ui::Str::GfnStoreLinkCodeHint, ch.verificationUri);
                            s.gfnStoreLink.error.clear();
                        });
                        syncUiAccountStatus();
                    };
                    const std::atomic<bool>* cancelPtr = monitorStarted ? &combinedCancel : &g_gfnLinkCancel;
                    int matchedCount = 0;
                    std::string syncErr;
                    bool ok = false;
                    if (targetStore == "epic") {
                        ok = runEpicDirectSync(gfnAm, true, onChallenge, cancelPtr, matchedCount, syncErr);
                    }
                    monitorDone.store(true, std::memory_order_release);
                    if (monitorStarted) cancelMonitor.join();
                    const bool wasCancelled = g_gfnLinkCancel.load() || g_cancel.load() || g_quit.load();
                    g_gfnLinkCancel.store(false);
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        if (!ok && !wasCancelled && !syncErr.empty()) {
                            s.gfnStoreLink.error = syncErr;
                        }
                    });
                    updateGfnStatusFromAuth(gfnAm, true, false);
                    if (ok) {
                        std::string okMsg = (targetStore == "epic" ? std::string("Epic Games: ") : std::string("GOG: ")) +
                                            ui::trf(ui::Str::GfnStoreSyncedCount, std::to_string(matchedCount));
                        platform::notify(okMsg);
                        if (g_ui && !shell::caps().console) g_ui->showToast(okMsg);
                    } else if (!wasCancelled && !syncErr.empty()) {
                        XC_LOGW("gfn direct store sync failed (%s): %s", targetStore.c_str(), syncErr.c_str());
                        platform::notify(syncErr);
                    }
                    break;
                }
                std::vector<std::string> storesToSync;
                std::string unsupportedMsg;
                if (!targetStore.empty()) {
                    if (!gfn::isStoreSyncSupported(targetStore)) {
                        unsupportedMsg = ui::tr(ui::Str::GfnStoreSyncUnsupported);
                    } else {
                        storesToSync.push_back(targetStore);
                    }
                } else {
                    std::vector<std::string> fetchedStores;
                    std::vector<provider::GfnLinkedStoreInfo> fetchedDetails;
                    std::string storesErr;
                    int syncedGames = 0;
                    if (client.fetchUserAccountStores(alsTok, fetchedStores, storesErr, &syncedGames, &fetchedDetails)) {
                        gfnAm.setLinkedStoreDetails(fetchedDetails);
                    }
                    for (const auto& st : gfnAm.profile().linkedStores) {
                        if (gfn::isStoreSyncSupported(st)) {
                            storesToSync.push_back(st);
                        }
                    }
                }

                if (!unsupportedMsg.empty()) {
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        s.gfnStoreLink.error = unsupportedMsg;
                    });
                    syncUiAccountStatus();
                    platform::notify(unsupportedMsg);
                    break;
                }

                std::string lastErr;
                bool anyOk = storesToSync.empty();
                for (const auto& st : storesToSync) {
                    if (g_cancel || g_quit) break;
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        for (auto& d : s.gfnLinkedStoreDetails) {
                            if (d.store == st) d.syncState = "SYNC_IN_PROGRESS";
                        }
                    });
                    syncUiAccountStatus();
                    std::string syncErr;
                    if (client.syncStoreLibrary(alsTok, st, syncErr, &g_cancel)) {
                        anyOk = true;
                    } else if (!syncErr.empty()) {
                        lastErr = syncErr;
                    }
                }

                std::vector<std::string> linkedStores;
                std::vector<provider::GfnLinkedStoreInfo> linkedDetails;
                std::string storesErr;
                int syncedGames = 0;
                if (client.fetchUserAccountStores(alsTok, linkedStores, storesErr, &syncedGames, &linkedDetails)) {
                    gfnAm.setLinkedStoreDetails(linkedDetails);
                }
                loadGfnCatalog(gfnAm, true, false);
                if (targetStore.empty() && !g_cancel && !g_quit) {
                    maybeBackgroundResyncExternalStores(gfnAm, &g_cancel, /*force=*/true);
                }
                updateAccountStatus([&](AccountStatusSnapshot& s) {
                    s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                    if (!anyOk && !g_cancel && !lastErr.empty()) {
                        s.gfnStoreLink.error = lastErr;
                    }
                });
                syncUiAccountStatus();
                if (anyOk && !g_cancel) {
                    const auto snap = accountStatusSnapshot();
                    if (!targetStore.empty()) {
                        std::string label = targetStore;
                        int storeSynced = 0;
                        std::string syncState;
                        for (const auto& d : snap.gfnLinkedStoreDetails) {
                            if (gfn::normalizeStoreKey(d.store) == gfn::normalizeStoreKey(targetStore)) {
                                if (!d.displayName.empty()) label = d.displayName;
                                storeSynced = d.syncedGames;
                                syncState = d.syncState;
                                break;
                            }
                        }
                        XC_LOGI("gfn store sync [%s]: ok=1 syncedGames=%d syncState=%s",
                                targetStore.c_str(), storeSynced, syncState.c_str());
                        const std::string okMsg = label + ": " + ui::trf(ui::Str::GfnStoreSyncedCount, std::to_string(storeSynced));
                        platform::notify(okMsg);
                        if (g_ui && !shell::caps().console) g_ui->showToast(okMsg);
                    } else {
                        const std::string okMsg = "GeForce NOW: " + ui::trf(ui::Str::GfnStoreSyncedCount, std::to_string(snap.gfnSyncedGamesTotal));
                        XC_LOGI("gfn store sync [ALL]: ok=1 totalSyncedGames=%d", snap.gfnSyncedGamesTotal);
                        platform::notify(okMsg);
                        if (g_ui && !shell::caps().console) g_ui->showToast(okMsg);
                    }
                } else if (!anyOk && !g_cancel && !lastErr.empty()) {
                    XC_LOGW("gfn store sync failed: %s", lastErr.c_str());
                    platform::notify(lastErr);
                }
                break;
            }
            case kUnlinkGfnStore: {
                std::string targetStore;
                {
                    std::lock_guard<std::mutex> lock(g_argMutex);
                    targetStore = g_gfnStoreArg;
                    g_gfnStoreArg.clear();
                }
                targetStore = normalizeGfnStore(targetStore);
                if (targetStore.empty() || !gfn::isStoreLinkingSupported(targetStore)) {
                    updateAccountStatus([](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        s.gfnStoreLink.error = "Store unlinking is not supported for this storefront";
                    });
                    syncUiAccountStatus();
                    break;
                }
                if (!(gfnAm.signedIn() || gfnAm.hasStoredAccount())) {
                    updateAccountStatus([](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        s.gfnStoreLink.error = ui::tr(ui::Str::GfnStoreSignInRequired);
                    });
                    syncUiAccountStatus();
                    break;
                }
                std::string err;
                const bool fresh = gfnAm.ensureFresh(err);
                const std::string alsTok = gfnAm.profile().alsToken();
                if (!fresh || alsTok.empty()) {
                    if (gfnAm.lastAuthRejected()) updateGfnStatusFromAuth(gfnAm, false, true);
                    const std::string msg = err.empty() ? ui::tr(ui::Str::GfnStoreSignInRequired) : err;
                    updateAccountStatus([&](AccountStatusSnapshot& s) {
                        s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                        s.gfnStoreLink.error = msg;
                    });
                    syncUiAccountStatus();
                    break;
                }
                updateAccountStatus([&](AccountStatusSnapshot& s) {
                    s.gfnStoreLink.busy = true;
                    s.gfnStoreLink.store = targetStore;
                    s.gfnStoreLink.error.clear();
                });
                syncUiAccountStatus();

                gfn::GfnClient client(gfnAm.endpoints(), gfnAm.profile());
                std::string unlinkErr;
                const bool ok = client.unlinkStore(alsTok, targetStore, unlinkErr);
                if (targetStore == "epic" || targetStore == "gog") {
                    clearDirectStoreData(targetStore);
                }

                std::vector<std::string> linkedStores;
                std::vector<provider::GfnLinkedStoreInfo> linkedDetails;
                std::string storesErr;
                int syncedGames = 0;
                if (client.fetchUserAccountStores(alsTok, linkedStores, storesErr, &syncedGames, &linkedDetails)) {
                    gfnAm.setLinkedStoreDetails(linkedDetails);
                } else if (ok) {
                    auto details = gfnAm.profile().linkedStoreDetails;
                    for (auto& d : details) {
                        if (d.store == targetStore) {
                            d.linked = false;
                            d.syncedGames = 0;
                            d.syncState.clear();
                            d.userDisplayName.clear();
                        }
                    }
                    gfnAm.setLinkedStoreDetails(details);
                }
                updateAccountStatus([&](AccountStatusSnapshot& s) {
                    s.gfnStoreLink = provider::GfnStoreLinkStatus{};
                    if (!ok && !unlinkErr.empty()) {
                        s.gfnStoreLink.error = unlinkErr;
                    }
                });
                loadGfnCatalog(gfnAm, true, false);
                if (!ok && !unlinkErr.empty()) {
                    XC_LOGW("gfn store unlink failed (%s): %s", targetStore.c_str(), unlinkErr.c_str());
                    platform::notify(unlinkErr);
                }
                break;
            }
            case kConsoles: loadConsoles(am, home); break;
            case kUpdate: runUpdate(); break;
            case kCheckSignIn: runSignInCheck(am, gssv, false); break;
            case kEnablePreview: runSignInCheck(am, gssv, true); break;
            case kNetworkTest: runNetworkTest(gssv); break;
            case kSyncTrophies: trophy::requestTrophySync(true); break;
            case kRemoveTrophies: trophy::requestRemoveTrophies(); break;
            case kReloadLibrary:
                if (am.signedIn()) {
                    loadLibrary(am, gssv, true);
                    if ((gfnAm.signedIn() || gfnAm.hasStoredAccount()) && !g_quit && !g_cancel) {
                        loadGfnCatalog(gfnAm, true, false);
                    }
                } else if (gfnAm.signedIn() || gfnAm.hasStoredAccount()) {
                    loadGfnCatalog(gfnAm, true, false);
                } else if (am.hasStoredAccount()) {
                    signInAndLoad(am, gssv);
                    if ((gfnAm.signedIn() || gfnAm.hasStoredAccount()) && !g_quit && !g_cancel) {
                        loadGfnCatalog(gfnAm, true, false);
                    }
                } else {
                    g_ui->setLoading(false, 0, 0);
                }
                break;
            case kSignOut: {
                const bool xboxActive = am.signedIn() || am.hasStoredAccount();
                const bool gfnActive = gfnAm.signedIn() || gfnAm.hasStoredAccount();
                if (xboxActive && gfnActive) {
                    g_ui->showAccountCenter();
                } else if (!xboxActive && gfnActive) {
                    signOutGfn(gfnAm);
                    g_ui->showOnboarding();
                } else if (xboxActive) {
                    signOutXbox(am, gssv, home);
                    signInAndLoad(am, gssv);
                    if (!g_quit && am.signedIn()) loadConsoles(am, home);
                } else {
                    g_ui->showOnboarding();
                }
                break;
            }
            case kPlay: {
                g_playPending = false;  // taken: a cancel from here on stops the launch itself
                stopHydration();
                ui::GameTile tile;
                {
                    std::lock_guard<std::mutex> lock(g_argMutex);
                    tile = g_playTile;
                }
                bool failed = false;
                if (tile.provider == provider::ProviderKind::GeForceNow) {
                    std::string result = playGfn(gfnAm, tile, failed);
                    XC_LOGI("gfn play result: %s", result.c_str());
                    if (gfnAm.lastAuthRejected()) updateGfnStatusFromAuth(gfnAm, false, true);
                    else if (gfnAm.signedIn()) updateGfnStatusFromAuth(gfnAm, true, false);
                    publishCurrentCatalog();
                    if (failed) {
                        if (isNoInternetError(result) || isDnsOrSinkholeError(result)) {
                            g_ui->showPlayError(networkLookupMessage(result), tile);
                        } else if (std::string gfnMsg = ui::formatGfnServicePlayError(result); !gfnMsg.empty()) {
                            g_ui->showPlayError(gfnMsg, tile);
                        } else {
                            g_ui->showPlayError(result.rfind("ERROR: ", 0) == 0 ? result.substr(7) : result, tile);
                        }
                    } else {
                        g_ui->showHome(endedToast(result));
                    }
                    autoplayFinished(result);
                    break;
                }
                if (tile.homeConsole) {
                    // The user's own Xbox. One that sleeps too deeply fails
                    // at once ("... State WaitingForServerToRegister"): asked
                    // again, it often wakes.
                    std::string result;
                    g_playingHome = true;
                    int rejoins = 0;
                    for (int attempt = 0; attempt < 3 && !g_cancel; ++attempt) {
                        if (attempt) {
                            g_ui->setLaunchStatus(ui::tr(ui::Str::WakingConsole));
                            platform::sleepMs(5000);
                        }
                        result = play(am, home, tile, failed);
                        XC_LOGI("%s", result.c_str());
                        // The connection dropped mid-stream: a new session on
                        // the same Xbox picks up where it was (twice at most).
                        if (!failed && !g_cancel && result.find("couldn't be restored") != std::string::npos &&
                            rejoins < 2) {
                            ++rejoins;
                            XC_LOGI("own Xbox: connection lost, new session (%d)", rejoins);
                            platform::notify(ui::tr(ui::Str::Reconnecting));
                            attempt = -1;  // a new start, not a wake-up retry
                            continue;
                        }
                        if (!failed || result.find("WaitingForServerToRegister") == std::string::npos) break;
                    }
                    if (failed && result.find("Cloud Streaming Service to be ready") != std::string::npos)
                        // Reached the Xbox, but its streaming service is stuck
                        // (after "Turn off" mid-stream, it stayed on and never
                        // streamed again until restarted).
                        g_ui->showPlayError(ui::trf(ui::Str::StreamingStuck, tile.name), tile);
                    else if (failed && (result.find("WaitingForServerToRegister") != std::string::npos ||
                                        result.find("ConsoleDidNotWake") != std::string::npos))
                        g_ui->showPlayError(ui::trf(ui::Str::WakeFailed, tile.name), tile);
                    else if (failed)
                        g_ui->showPlayError(result.rfind("ERROR: ", 0) == 0 ? result.substr(7) : result, tile);
                    else
                        g_ui->showHome(endedToast(result));
                    g_playingHome = false;
                    autoplayFinished(result);
                    trophy::resumeTrophySync();
                    if (!g_quit && am.signedIn()) loadConsoles(am, home);  // its state changed
                    break;
                }
                bool automatic;
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    automatic = g_settings.region.empty();
                }
                std::string region = automatic && g_regionFallback.count(tile.titleId) ? g_regionFallback[tile.titleId] : "";
                const int64_t cloudTimeBefore = s_playtimeRemainingSeconds;
                std::string result = play(am, gssv, tile, failed, region);
                XC_LOGI("%s", result.c_str());
                // Some games fail to start in one region only (Dead Cells in
                // Brazil South quit at once with 0x8027025B, now and then, and
                // ran in East US): with the region on automatic, try the
                // nearest other one once.
                if (failed && g_gameClosedOnServer && automatic && !g_cancel) {
                    // The nearest other region: measured in past sessions, or
                    // estimated from the distance (xcloud/regions.h).
                    std::string tried = gssv.region().name, next;
                    std::vector<std::string> names;
                    for (const auto& r : gssv.session().regions) names.push_back(r.name);
                    std::map<std::string, int> measured;
                    {
                        std::lock_guard<std::mutex> lock(g_settingsMutex);
                        measured = g_settings.regionRtt;
                    }
                    auto order = xcloud::regionsByExpectedRtt(tried, names, measured);
                    if (!order.empty()) next = order.front();
                    if (!next.empty()) {
                        XC_LOGI("%s closed on the server in %s; trying %s", tile.titleId.c_str(), tried.c_str(),
                                next.c_str());
                        result = play(am, gssv, tile, failed, next);
                        XC_LOGI("%s", result.c_str());
                        if (!failed) g_regionFallback[tile.titleId] = next;
                    }
                }
                // A limited account's cloud time after the stream: the service
                // asked again, against what the stream counted down (the
                // service may not have counted the session yet).
                if (cloudTimeBefore >= 0) {
                    const int64_t counted = s_playtimeRemainingSeconds;
                    am.refreshCloudTime();
                    const auto& p = am.profile();
                    s_playtimeRemainingSeconds =
                        p.playtimeUnlimited ? -1 : ui::CloudTimeClock::reconcile(counted, p.playtimeRemainingSeconds, cloudTimeBefore);
                    g_ui->setPlaytime(s_playtimeRemainingSeconds, p.playtimeMaxSeconds, p.playtimeUnlimited);
                    XC_LOGI("cloud time after the stream: %s left (counted %s)",
                            ui::formatCloudTime(s_playtimeRemainingSeconds).c_str(), ui::formatCloudTime(counted).c_str());
                }
                bool isEntitlementErr = result.find("NoEntitlement") != std::string::npos ||
                                        result.find("NotEntitled") != std::string::npos ||
                                        result.find("PurchasableProductRequired") != std::string::npos ||
                                        result.find("LicenseRequired") != std::string::npos;
                if (failed && isEntitlementErr) {
                    bool isFreeUser = g_ui->isFreeAccount();
                    bool isF2P = g_ui->isFreeGame(tile) || tile.freeInStore;
                    bool previewActive = false;
                    {
                        std::lock_guard<std::mutex> lock(g_settingsMutex);
                        previewActive = g_settings.previewFeatures;
                    }
                    static std::string claimedFor;
                    if (tile.titleId == "FORTNITE" && result.find("code=NoEntitlement") != std::string::npos) {
                        g_ui->showPlayError(ui::tr(ui::Str::FortniteAccessDenied), tile,
                                            "https://play.xbox.com/products/BT5P2X999VH2/fortnite");
                    } else if (tile.freeInStore && !tile.productId.empty() && claimedFor != tile.productId) {
                        // Free in the store and not on the account yet: claim it once before
                        // falling back to Preview/entitlement guidance (#944).
                        claimedFor = tile.productId;
                        XC_LOGI("play: %s is free and not on the account yet; getting it", tile.titleId.c_str());
                        {
                            std::lock_guard<std::mutex> lock(g_argMutex);
                            g_playTile = tile;
                        }
                        g_command = kClaimFree;
                    } else if (isFreeUser && isF2P) {
                        if (!previewActive) {
                            g_ui->showPlayError(ui::tr(ui::Str::F2pPreviewRequiredDesc), tile, "https://www.xbox.com/play");
                        } else {
                            g_ui->showPlayError(ui::tr(ui::Str::F2pPreviewAccountNeededDesc), tile, "https://www.xbox.com/play");
                        }
                    } else {
                        g_ui->showPlayError(ui::trf(tile.freeInStore ? ui::Str::NoEntitlementFree : ui::Str::NoEntitlement,
                                                    tile.name),
                                            tile);
                    }
                } else if (failed && xcloud::isDeviceTypeRefusal(result)) {
                    // Entitled, but Xbox licenses the title only for some device kinds, fixed by the
                    // signed-in client, which we can't change: name the kinds so the user knows where.
                    std::string devices = friendlyDeviceList(tile.allowedDeviceTypes);
                    if (devices.empty())
                        g_ui->showPlayError(ui::trf(ui::Str::DeviceTypeRestricted, tile.name), tile);
                    else
                        g_ui->showPlayError(ui::trf(ui::Str::DeviceTypeRestrictedOn, tile.name, devices), tile);
                } else if (failed) {
                    if (result.find("code=CloudHoursExhausted") != std::string::npos ||
                        result.find("OutOfStreamingTime") != std::string::npos ||
                        result == ui::tr(ui::Str::MonthlyLimitExceeded)) {
                        // The cloud time ran out (Xbox's monthly limits since
                        // November 2026), the stream ended for it or refused
                        // at the start: what it is and where to see the
                        // options (xbox.com: no hours to buy in the app), not
                        // "could not start". The hours asked for again when
                        // the account had no limit known (asked above if so).
                        g_ui->showPlayError(ui::tr(ui::Str::CloudTimeUp), tile, "https://www.xbox.com/play");
                        if (cloudTimeBefore < 0) {
                            am.refreshCloudTime();
                            const auto& p = am.profile();
                            s_playtimeRemainingSeconds = p.playtimeUnlimited ? -1 : p.playtimeRemainingSeconds;
                            g_ui->setPlaytime(p.playtimeRemainingSeconds, p.playtimeMaxSeconds, p.playtimeUnlimited);
                        }
                    } else if (net::lastTlsProblem() == net::TlsProblem::Clock) {
                        g_ui->showError(ui::clockWarning(shell::caps().console, false, net::todayText()));
                    } else if (net::lastTlsProblem() == net::TlsProblem::Untrusted ||
                               net::lastTlsProblem() == net::TlsProblem::NameMismatch) {
                        g_ui->showError(ui::tr(ui::Str::ConnectionIntercepted));
                    } else if (isNoInternetError(result) || isDnsOrSinkholeError(result)) {
                        g_ui->showError(networkLookupMessage(result));
                    } else if (std::string serviceMsg = ui::formatXboxServicePlayError(result); !serviceMsg.empty()) {
                        g_ui->showPlayError(serviceMsg, tile);
                    } else {
                        g_ui->showPlayError(result.rfind("ERROR: ", 0) == 0 ? result.substr(7) : result, tile);
                    }
                }
                else
                    g_ui->showHome(endedToast(result));
                autoplayFinished(result);
                trophy::resumeTrophySync();
                break;
            }
            case kClaimFree: {
                stopHydration();
                ui::GameTile tile;
                {
                    std::lock_guard<std::mutex> lock(g_argMutex);
                    tile = g_playTile;
                }
                if (!shell::caps().console) {
                    g_ui->showToast(ui::tr(ui::Str::Claiming));
                }
                platform::notify(ui::tr(ui::Str::Claiming));
                XC_LOGI("claiming free game: %s (productId=%s, titleId=%s)",
                        tile.name.c_str(), tile.productId.c_str(), tile.titleId.c_str());

                std::string err;
                if (!keepSignedIn(am, gssv, err)) {
                    XC_LOGW("claim: sign-in renewal: %s", err.c_str());
                    err.clear();
                }
                xcloud::PurchaseOffer offer;
                std::string market;
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    market = g_settings.storeMarket(gssv.session().market);
                }
                std::string lang = ui::catalogLanguage();
                if (!xcloud::fetchPurchaseOffer(tile.productId, market, lang, offer, err)) {
                    XC_LOGW("claim: fetch offer failed: %s", err.c_str());
                    g_ui->showPlayError(ui::trf(ui::Str::ClaimFailed, err), tile);
                    break;
                }
                if (!offer.isFree) {
                    XC_LOGW("claim refused: product %s is not free (list=%.2f, msrp=%.2f)",
                            tile.productId.c_str(), offer.listPrice, offer.msrp);
                    std::shared_ptr<app::Library> lib;
                    {
                        std::lock_guard<std::mutex> lock(s_libraryMutex);
                        lib = s_library;
                    }
                    if (lib) {
                        lib->markUnclaimable(tile.productId);
                    }
                    g_ui->markUnclaimable(tile.productId);
                    tile.freeInStore = false;
                    g_ui->showPlayError(ui::tr(ui::Str::ProductNotFree), tile);
                    break;
                }
                std::string authHeader;
                if (!am.marketplaceAuthorization(authHeader, err)) {
                    XC_LOGW("claim: marketplace auth failed: %s", err.c_str());
                    if (err == "not signed in") {
                        g_ui->showError(ui::trf(ui::Str::ClaimFailed, err));
                    } else {
                        g_ui->showPlayError(ui::trf(ui::Str::ClaimFailed, err), tile);
                    }
                    break;
                }
                if (!xcloud::claimFreeProduct(authHeader, offer, market, ui::catalogLanguage(), err)) {
                    XC_LOGW("claim: order failed: %s", err.c_str());
                    g_ui->showPlayError(ui::trf(ui::Str::ClaimFailed, err), tile);
                    break;
                }
                XC_LOGI("claim: successfully acquired %s (%s)", tile.productId.c_str(), tile.name.c_str());
                std::shared_ptr<app::Library> lib;
                {
                    std::lock_guard<std::mutex> lock(s_libraryMutex);
                    lib = s_library;
                }
                if (lib) {
                    g_ui->setLoading(true, 0, 0);
                    lib->markAsOwned(tile.productId, tile.titleId, tile.name);
                    g_ui->markTileOwned(tile.productId, tile.titleId);
                    if (!shell::caps().console) {
                        g_ui->showToast(ui::tr(ui::Str::ClaimSuccess));
                    }
                    platform::notify(ui::tr(ui::Str::ClaimSuccess));

                    // The game is on the account's list already (markAsOwned): the screen is told now.
                    // The whole title list is not asked for again here: that took about 10 s with
                    // the worker unable to start the game meanwhile; the next refresh brings the
                    // service's own word.
                    {
                        std::shared_ptr<gfn::GfnCatalog> gfnCat;
                        {
                            std::lock_guard<std::mutex> lockGfn(s_libraryMutex);
                            gfnCat = s_gfnCatalog;
                        }
                        auto p = lib->progress();
                        publishComposed(lib.get(), gfnCat.get(), p.active, p.done, p.total);
                        g_ui->setFreeTierSession(lib->freeTierSessionSeconds());
                    }
                    g_ui->setLoading(false, 0, 0);
                }
                tile.playable = true;
                tile.purchasable = false;
                if (g_ui->screen() == ui::Screen::Details || g_ui->screen() == ui::Screen::Error) {
                    g_ui->showDetails(tile);
                }
                break;
            }
            default: {
                // Idle and signed in: the sign-in renewed before it expires
                // (a clock check once a minute, the network only when due),
                // so the queue estimates and titlehub keep working.
                static uint64_t nextCheckAt = 0;
                uint64_t now = platform::nowMs();
                if (am.signedIn() && now >= nextCheckAt) {
                    std::string err;
                    bool ok = keepSignedIn(am, gssv, err);
                    if (!ok) XC_LOGW("sign-in renewal: %s", err.c_str());
                    nextCheckAt = now + (ok ? 60000 : 300000);  // offline: not every minute
                }
                static uint64_t nextGfnCheckAt = 0;
                if (now >= nextGfnCheckAt && gfnAm.hasStoredAccount() && accountStatusSnapshot().gfnConnected) {
                    std::string err;
                    const bool ok = gfnAm.ensureFresh(err);
                    if (ok) {
                        const auto& profile = gfnAm.profile();
                        setLoftGfnAccount(profile.userId, profile.accessToken);
                    } else if (gfnAm.lastAuthRejected()) {
                        updateGfnStatusFromAuth(gfnAm, false, true);
                        publishCurrentCatalog();
                        platform::notify(ui::tr(ui::Str::GfnAuthExpired));
                    }
                    nextGfnCheckAt = now + (ok ? 60000 : 300000);
                }
                if (am.signedIn() || gfnAm.signedIn()) {
                    maybeScheduleUpdateCheck(true);
                }
                platform::sleepMs(50);
                break;
            }
        }
    }
    // Closing: the stream (if any) was stopped and its session closed by
    // play() as it returned; the library's background loading ends too.
    stopHydration();
    s_updateThread.join();
    XC_LOGI("worker: stopped");
}

}  // namespace xc::app
