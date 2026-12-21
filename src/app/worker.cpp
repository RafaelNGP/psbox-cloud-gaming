// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The worker thread: sign-in, the library, the account's consoles, and
// playing a title (queue -> /connect -> Provisioned -> StreamPlayer). It
// owns AuthManager and the GssvClients and does all the network work.
#include <cstdint>
#include "app/worker_internal.h"

#include "app/autoplay.h"
#include "app/crash_guard.h"
#include "app/price_loop.h"
#include "app/shell.h"
#include "app/stream_player.h"
#include "app/update_check.h"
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
#include <map>
#include <memory>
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
std::mutex s_libraryMutex;
// Cloud playtime telemetry in seconds (-1 unknown/uncapped).
// STRICTLY INFORMATIVE: The client never blocks gameplay, streams, or launches
// based on playtime telemetry, as Microsoft does not enforce client-side blocking.
int64_t s_playtimeRemainingSeconds = -1;

void updateLibraryFavorites(const std::vector<std::string>& favorites) {
    std::shared_ptr<app::Library> lib;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        lib = s_library;
    }
    if (lib) {
        lib->setFavorites(favorites);
        g_ui->setRows(lib->rows());
    }
}

void updateLibraryWishlist(const std::vector<std::string>& wishlist) {
    std::shared_ptr<app::Library> lib;
    {
        std::lock_guard<std::mutex> lock(s_libraryMutex);
        lib = s_library;
    }
    if (lib) {
        lib->setWishlist(wishlist);
        g_ui->setRows(lib->rows());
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

const char* dnsLookupMessage() {
    return ui::tr(platform::isPS4() ? ui::Str::DnsLookupFailedPs4 : ui::Str::DnsBlockedNanoDns);
}

bool isDnsOrSinkholeError(const std::string& err) {
    return err.find("DNS lookup failed") != std::string::npos ||
           err.find("0x8041013d") != std::string::npos ||
           err.find("0x804101e1") != std::string::npos;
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
    auto onCode = [](const auth::DeviceCode& dc) { g_ui->showSignIn(dc.userCode, dc.verificationUri); };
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
        std::string loginMessage;
        if (gssv.invalidCountry()) {
            loginMessage = country.empty() ? ui::tr(ui::Str::RegionRefused)
                                           : ui::trf(ui::Str::RegionRefusedAs, ui::loginCountryName(country));
        } else if (gssv.loginStatus() == 429) {
            loginMessage = ui::tr(ui::Str::LoginRateLimited);
        }
        const auto currentScreen = g_ui->screen();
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
        } else if (isDnsOrSinkholeError(err)) {
            g_ui->showError(dnsLookupMessage());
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
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            const Settings::ListsSwitch sw = g_settings.useListsOf(am.profile().xuid);
            if (sw != Settings::ListsSwitch::Same) {
                g_settings.save(settingsPath());  // warns itself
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
                               g_settings.favorites, g_settings.wishlist);
            }
        }
        if (changed) updateLibraryFavorites(favorites);
    }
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
            auto p = lib.progress();
            g_ui->setCatalogState(lib.rows(), lib.owned(), lib.purchasable(), lib.ownedKnown(),
                                  lib.gamePassMember(), lib.gamePassSearchPool(), lib.librarySearchPool(),
                                  p.active, p.done, p.total);
            g_ui->setFreeTierSession(lib.freeTierSessionSeconds());
        };
        struct PriceSyncPauseGuard {
            PriceSyncPauseGuard() { setPriceSyncPaused(true); }
            ~PriceSyncPauseGuard() { setPriceSyncPaused(false); }
        };
        size_t newCount = 0;
        {
            PriceSyncPauseGuard pricePause;
            newCount = existingLib->syncDelta(gssv, [&] { publish(*existingLib); }, err, ui::catalogLanguage(), storeMarket);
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
        auto p = lib.progress();
        g_ui->setCatalogState(lib.rows(), lib.owned(), lib.purchasable(), lib.ownedKnown(),
                              lib.gamePassMember(), lib.gamePassSearchPool(), lib.librarySearchPool(),
                              p.active, p.done, p.total);
        g_ui->setFreeTierSession(lib.freeTierSessionSeconds());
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
        if (isDnsOrSinkholeError(err)) {
            g_ui->showError(dnsLookupMessage());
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
    xcloud::GssvClient gssv, home("xhome");
    for (;;) {
        int cmd = g_command.exchange(kNone);
        g_cancel = false;
        if (g_quit) break;  // closing (desktop): the command before it was cancelled
        switch (cmd) {
            case kSignIn:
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
            case kConsoles: loadConsoles(am, home); break;
            case kUpdate: runUpdate(); break;
            case kCheckSignIn: runSignInCheck(am, gssv, false); break;
            case kEnablePreview: runSignInCheck(am, gssv, true); break;
            case kNetworkTest: runNetworkTest(gssv); break;
            case kSyncTrophies: trophy::requestTrophySync(true); break;
            case kRemoveTrophies: trophy::requestRemoveTrophies(); break;
            case kReloadLibrary:
                if (am.signedIn()) loadLibrary(am, gssv, true);
                else signInAndLoad(am, gssv);
                break;
            case kSignOut:
                // Nothing of this account stays for the next one: its library
                // stops loading, its cache goes, the lists empty.
                trophy::cancelTrophySync();
                stopHydration();
                setQueueClient(nullptr);
                am.signOut();
                g_ui->setSignInCheckState({});
                gssv = xcloud::GssvClient{};
                home = xcloud::GssvClient{"xhome"};
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    g_settings.sessionClock = {};
                    g_settings.previewRetryAt = 0;
                    g_settings.save(settingsPath());
                }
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
                g_ui->setRows({});
                g_ui->setOwned({}, {}, false);
                g_ui->setSearchPools({}, {});
                g_ui->setSubscription("");
                s_playtimeRemainingSeconds = -1;
                g_ui->setPlaytime(-1, -1);
                XC_LOGI("signed out: library and its cache cleared");
                signInAndLoad(am, gssv);
                if (!g_quit && am.signedIn()) loadConsoles(am, home);
                break;
            case kPlay: {
                g_playPending = false;  // taken: a cancel from here on stops the launch itself
                stopHydration();
                ui::GameTile tile;
                {
                    std::lock_guard<std::mutex> lock(g_argMutex);
                    tile = g_playTile;
                }
                bool failed = false;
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
                    if (tile.titleId == "FORTNITE" && result.find("code=NoEntitlement") != std::string::npos) {
                        g_ui->showPlayError(ui::tr(ui::Str::FortniteAccessDenied), tile,
                                            "https://play.xbox.com/products/BT5P2X999VH2/fortnite");
                    } else if (isFreeUser && isF2P) {
                        if (!previewActive) {
                            g_ui->showPlayError(ui::tr(ui::Str::F2pPreviewRequiredDesc), tile, "https://www.xbox.com/play");
                        } else {
                            g_ui->showPlayError(ui::tr(ui::Str::F2pPreviewAccountNeededDesc), tile, "https://www.xbox.com/play");
                        }
                    } else if (static std::string claimedFor; tile.freeInStore && !tile.productId.empty() && claimedFor != tile.productId) {
                        // Free in the store and not on the account yet: got here and now (once per
                        // game; a second refusal is shown as it is).
                        claimedFor = tile.productId;
                        XC_LOGI("play: %s is free and not on the account yet; getting it", tile.titleId.c_str());
                        {
                            std::lock_guard<std::mutex> lock(g_argMutex);
                            g_playTile = tile;
                        }
                        g_command = kClaimFree;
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
                    } else if (isDnsOrSinkholeError(result)) {
                        g_ui->showError(dnsLookupMessage());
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
                        auto p = lib->progress();
                        g_ui->setCatalogState(lib->rows(), lib->owned(), lib->purchasable(), lib->ownedKnown(),
                                              lib->gamePassMember(), lib->gamePassSearchPool(), lib->librarySearchPool(),
                                              p.active, p.done, p.total);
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
                if (am.signedIn()) {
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
