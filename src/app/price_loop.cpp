// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Store prices for the games to buy as they come on screen, kept a day in
// <dataDir>/prices.json; the same thread fetches the description of an
// opened game that has none yet.
#include <cstdint>
#include "app/price_loop.h"
#include "app/app_state.h"
#include "app/settings.h"
#include "platform/toasts.h"
#include "ui/strings.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"
#include "gfn/gfn_client.h"
#include "xcloud/achievements.h"
#include "xcloud/catalog.h"
#include "xcloud/prices.h"
#include "xcloud/purchase.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <map>
#include <memory>
#include <set>
#include <thread>

namespace xc::app {

namespace {

std::mutex g_priceMutex;
uint64_t g_priceGeneration = 0;
std::string g_priceMarket, g_priceLanguage;  // set by setPriceMarket() (empty: not yet)
std::string g_priceXblAuth, g_priceXuid;      // g_priceMutex
std::set<std::string> g_notifiedSale;
std::unique_ptr<xcloud::GssvClient> g_queueClient;  // g_priceMutex
platform::Thread g_priceThread;
platform::Thread g_achPrefetchThread;
std::atomic<bool> g_achPrefetchDone{true};
std::atomic<uint64_t> g_achPrefetchGen{0};
std::atomic<bool> g_stopPrices{false};
std::atomic<bool> g_pricesEnded{false};  // the loop returned: joining won't wait
std::atomic<bool> g_priceSyncPaused{false};

std::string pricesPath() { return platform::dataDir() + "/prices.json"; }

ui::PriceInfo priceTexts(const xcloud::Price& p) {
    ui::PriceInfo info;
    info.now = p.list < 0.005 ? ui::tr(ui::Str::Free) : xcloud::formatPrice(p.list, p.currency);
    info.was = p.msrp > p.list + 0.005 ? xcloud::formatPrice(p.msrp, p.currency) : std::string();
    info.list = p.list;
    info.msrp = p.msrp;
    return info;
}

void priceLoop();

}  // namespace

void setPriceSyncPaused(bool paused) {
    g_priceSyncPaused.store(paused, std::memory_order_release);
}

void startPriceLoop() {
    platform::startThread(g_priceThread, [] {
        priceLoop();
        g_pricesEnded = true;
    });
}

bool stopPriceLoop(uint32_t ms) {
    g_stopPrices = true;
    ++g_achPrefetchGen;
    const uint64_t start = platform::nowMs();
    if (g_priceThread.joinable()) {
        // Its pauses check the flag every 300 ms; a request may take longer.
        for (; !g_pricesEnded && platform::nowMs() - start < ms;) platform::sleepMs(20);
        if (!g_pricesEnded) return false;
        g_priceThread.join();
    }
    if (g_achPrefetchThread.joinable()) {
        for (; !g_achPrefetchDone.load(std::memory_order_acquire) && platform::nowMs() - start < ms;)
            platform::sleepMs(20);
        if (!g_achPrefetchDone.load(std::memory_order_acquire)) return false;
        g_achPrefetchThread.join();
    }
    return true;
}

void setPriceMarket(const std::string& market, const std::string& language) {
    std::lock_guard<std::mutex> lock(g_priceMutex);
    if (g_priceMarket == market && g_priceLanguage == language) return;
    if (g_priceMarket != market) xcloud::resetUnclaimableProducts();
    g_priceMarket = market;
    g_priceLanguage = language;
    ++g_priceGeneration;
    g_notifiedSale.clear();
    if (g_ui) g_ui->resetStorePrices();
}

void setPriceMarketIfUnset(const std::string& market, const std::string& language) {
    std::lock_guard<std::mutex> lock(g_priceMutex);
    if (!g_priceMarket.empty() || market.empty()) return;
    g_priceMarket = market;
    g_priceLanguage = language;
    ++g_priceGeneration;
    g_notifiedSale.clear();
}

void setPriceAuth(const std::string& xblAuth, const std::string& xuid) {
    std::lock_guard<std::mutex> lock(g_priceMutex);
    g_priceXblAuth = xblAuth;
    g_priceXuid = xuid;
}

void setQueueClient(const xcloud::GssvClient* gssv) {
    std::lock_guard<std::mutex> lock(g_priceMutex);
    g_queueClient = gssv ? std::make_unique<xcloud::GssvClient>(*gssv) : nullptr;
}

namespace {

void priceLoop() {
    platform::setThreadAffinity(platform::ThreadRole::Worker, "xcloud_price");
    std::map<std::string, CachedPriceEntry> cache;
    std::string cacheMarket, cacheLanguage;
    bool cacheDirty = false;
    int dirtyBatches = 0;
    uint64_t lastSaveMs = platform::nowMs();
    int64_t now = 0;
    uint64_t activeGeneration = 0;
    uint64_t pauseMs = 0;  // after failed requests: 2 s, doubling to a minute
    auto flushCache = [&] {
        if (!cacheDirty || cacheMarket.empty()) return;
        if (!writePricesCacheFile(pricesPath(), cacheMarket, cacheLanguage, cache))
            XC_LOGW("prices: could not save the cache");
        cacheDirty = false;
        dirtyBatches = 0;
        lastSaveMs = platform::nowMs();
    };
    while (!g_stopPrices) {
        for (uint64_t slept = 0; slept < pauseMs && !g_stopPrices; slept += 300) platform::sleepMs(300);
        std::string market, language;
        uint64_t generation;
        {
            std::lock_guard<std::mutex> lock(g_priceMutex);
            market = g_priceMarket;
            language = g_priceLanguage;
            generation = g_priceGeneration;
        }
        if (market.empty()) {
            platform::sleepMs(300);
            continue;
        }
        if (generation != activeGeneration) {
            flushCache();
            cache.clear();
            cacheDirty = false;
            dirtyBatches = 0;
            cacheMarket = market;
            cacheLanguage = language;
            now = static_cast<int64_t>(std::time(nullptr));
            std::map<std::string, ui::PriceInfo> shown;
            if (readPricesCacheFile(pricesPath(), market, language, now, cache)) {
                std::map<std::string, CachedPriceEntry> normalized;
                for (const auto& [rawId, cp] : cache) {
                    const std::string id = xcloud::normalizeProductId(rawId);
                    normalized[id] = cp;
                    shown[id] = priceTexts({cp.list, cp.msrp, cp.cur});
                }
                cache = std::move(normalized);
            }
            std::lock_guard<std::mutex> lock(g_priceMutex);
            if (generation != g_priceGeneration) continue;
            activeGeneration = generation;
            pauseMs = 0;
            lastSaveMs = platform::nowMs();
            if (!shown.empty()) g_ui->setPrices(shown);
        }
        // Open GFN Details page whose cold description was stripped (e.g. on PS4 / search):
        // hydrate instantaneously from the in-memory GfnCatalog without any network request.
        if (std::string gfnId = g_ui->gfnDetailWanted(); !gfnId.empty()) {
            if (auto gfnCat = currentGfnCatalog()) {
                if (const auto* g = gfnCat->findGame(gfnId)) {
                    if (!g->description.empty() || !g->heroUrl.empty() || !g->publisherName.empty()) {
                        g_ui->setDetailInfo(gfnId, g->description, g->publisherName, g->genres,
                                            g->heroUrl, {}, {}, {});
                    }
                }
            }
        }
        // The open page's description, for games that only have the light
        // catalog data (games to buy, search results).
        if (std::string rawId = market.empty() ? std::string() : g_ui->detailWanted(platform::nowMs());
            !rawId.empty() && rawId.rfind("gfn:", 0) != 0) {
            const std::string id = xcloud::normalizeProductId(rawId);
            std::map<std::string, xcloud::Product> full;
            std::string err;
            bool ok = xcloud::fetchProducts({id}, market, language, full, err, true) && full.count(id);
            if (ok) {
                const auto& p = full[id];
                g_ui->setDetailInfo(id, p.description, p.publisher, p.categories, p.heroUrl,
                                    p.ratingAge, p.ratingSystem, p.ratingDescriptors);
            }
            XC_LOGI("details of %s: %s", id.c_str(), ok ? "ok" : err.empty() ? "not in the catalog" : err.c_str());
        }
        // Focused game on Home whose hero art is missing.
        if (std::string rawId = market.empty() ? std::string() : g_ui->heroWanted(platform::nowMs());
            !rawId.empty() && rawId.rfind("gfn:", 0) != 0) {
            const std::string id = xcloud::normalizeProductId(rawId);
            std::map<std::string, xcloud::Product> full;
            std::string err;
            bool ok = xcloud::fetchProducts({id}, market, language, full, err, true) && full.count(id);
            if (ok) {
                const auto& p = full[id];
                g_ui->setDetailInfo(id, p.description, p.publisher, p.categories, p.heroUrl,
                                    p.ratingAge, p.ratingSystem, p.ratingDescriptors);
            }
            XC_LOGI("hero of %s: %s", id.c_str(), ok ? "ok" : err.empty() ? "not in the catalog" : err.c_str());
        }
        // The open page's queue estimate (a game the account can play).
        if (std::string title = g_ui->queueWanted(platform::nowMs());
            !title.empty() && title.rfind("gfn:", 0) != 0) {
            std::unique_ptr<xcloud::GssvClient> client;
            {
                std::lock_guard<std::mutex> lock(g_priceMutex);
                if (g_queueClient) client = std::make_unique<xcloud::GssvClient>(*g_queueClient);
            }
            int seconds = client ? client->titleWaitSeconds(title) : -1;
            XC_LOGI("queue estimate for %s: %d s", title.c_str(), seconds);
            g_ui->setQueueTime(title, seconds);
        }
        // The open page's achievements (if it has an xboxTitleId).
        const ui::Screen curScreen = g_ui->screen();
        if (!g_priceSyncPaused.load(std::memory_order_acquire) &&
            curScreen != ui::Screen::Streaming && curScreen != ui::Screen::Launching)
        if (std::string achTitle = g_ui->achievementsWanted(platform::nowMs()); !achTitle.empty()) {
            std::string xblAuth, xuid, lang;
            {
                std::lock_guard<std::mutex> lock(g_priceMutex);
                xblAuth = g_priceXblAuth;
                xuid = g_priceXuid;
                lang = g_priceLanguage;
            }
            const std::string achCacheDir = platform::dataDir() + "/cache/achievements";
            auto spawnIconPrefetch = [achCacheDir](std::string titleId, xcloud::TitleAchievements snapshot) {
                bool hasMissing = false;
                for (const auto& item : snapshot.items) {
                    if (item.iconUrl.empty() || !xcloud::isSafeAchievementCacheToken(item.id)) continue;
                    const std::string path = xcloud::achievementIconCachePath(achCacheDir, titleId, item.id);
                    if (!path.empty() && !fs::isFile(path)) {
                        hasMissing = true;
                        break;
                    }
                }
                if (!hasMissing) return;

                const uint64_t myGen = ++g_achPrefetchGen;
                if (g_achPrefetchThread.joinable()) {
                    if (!g_achPrefetchDone.load(std::memory_order_acquire)) return;
                    g_achPrefetchThread.join();
                }
                g_achPrefetchDone.store(false, std::memory_order_release);
                if (!platform::startThread(g_achPrefetchThread,
                                           [achCacheDir, titleId = std::move(titleId), snapshot = std::move(snapshot), myGen]() {
                                               size_t downloaded = 0;
                                               for (const auto& item : snapshot.items) {
                                                   if (g_quit.load(std::memory_order_relaxed) ||
                                                       g_stopPrices.load(std::memory_order_relaxed) ||
                                                       g_achPrefetchGen.load(std::memory_order_relaxed) != myGen)
                                                       break;
                                                   if (item.iconUrl.empty() || !xcloud::isSafeAchievementCacheToken(item.id)) continue;
                                                   const std::string path = xcloud::achievementIconCachePath(achCacheDir, titleId, item.id);
                                                   if (path.empty() || fs::isFile(path)) continue;
                                                   std::string bytes;
                                                   if (xcloud::fetchAndCacheAchievementIcon(achCacheDir, titleId, item.id, item.iconUrl, bytes)) {
                                                       ++downloaded;
                                                   }
                                               }
                                               if (downloaded > 0) {
                                                   XC_LOGI("achievements cache: prefetched %zu icon(s) for %s", downloaded, titleId.c_str());
                                               }
                                               g_achPrefetchDone.store(true, std::memory_order_release);
                                           }, 512u << 10)) {
                    g_achPrefetchDone.store(true, std::memory_order_release);
                    XC_LOGW("achievements cache: failed to start icon prefetch thread");
                }
            };

            // Instant persistent disk cache hit (zero wait on repeat launches / while in queue!)
            if (!g_ui->hasTitleAchievements(achTitle)) {
                xcloud::TitleAchievements cached;
                if (xcloud::loadCachedTitleAchievements(achCacheDir, achTitle, lang, cached)) {
                    g_ui->setTitleAchievements(achTitle, cached);
                    XC_LOGI("achievements for %s loaded from disk cache (%d/%d)", achTitle.c_str(),
                            cached.unlockedCount, cached.totalCount);
                    spawnIconPrefetch(achTitle, cached);
                }
            }

            if (!xblAuth.empty()) {
                xcloud::TitleAchievements ach;
                std::string err;
                if (xcloud::fetchTitleAchievements(xblAuth, xuid, achTitle, ach, err, lang)) {
                    g_ui->setTitleAchievements(achTitle, ach);
                    xcloud::saveCachedTitleAchievements(achCacheDir, achTitle, lang, ach);
                    spawnIconPrefetch(achTitle, ach);
                    XC_LOGI("achievements for %s: %d/%d (%d/%d G)", achTitle.c_str(), ach.unlockedCount,
                            ach.totalCount, ach.unlockedGamerscore, ach.totalGamerscore);
                } else {
                    if (!g_ui->hasTitleAchievements(achTitle)) {
                        g_ui->setTitleAchievementsError(achTitle, err);
                    }
                    XC_LOGW("achievements for %s: %s", achTitle.c_str(), err.c_str());
                }
            } else if (!g_ui->hasTitleAchievements(achTitle)) {
                g_ui->setTitleAchievementsError(achTitle, "xblAuth empty");
            }
        }
        if (g_priceSyncPaused.load(std::memory_order_acquire)) {
            flushCache();
            platform::sleepMs(200);
            continue;
        }
        // GeForce NOW regional store prices (Steam / GOG) for visible Library, Search, or Details cards.
        {
            std::vector<ui::AppUi::GfnPriceRequest> gfnReqs;
            {
                std::lock_guard<std::mutex> lock(g_priceMutex);
                if (generation != g_priceGeneration) continue;
                gfnReqs = g_ui->gfnPricesWanted(platform::isPS4() ? 2 : 4);
            }
            if (!gfnReqs.empty()) {
                std::map<std::string, ui::PriceInfo> gfnTexts;
                std::vector<std::string> gfnNone, gfnFail;
                now = static_cast<int64_t>(std::time(nullptr));
                for (const auto& req : gfnReqs) {
                    if (g_stopPrices) break;
                    if (auto cit = cache.find(req.productId); cit != cache.end()) {
                        gfnTexts[req.productId] = priceTexts({cit->second.list, cit->second.msrp, cit->second.cur});
                        continue;
                    }
                    gfn::GfnPriceResult pr;
                    bool found = false;
                    std::string gErr;
                    const bool ok = gfn::fetchGfnPrice(req.name, req.storePlatform, market, pr, found, gErr, req.storeUrl);
                    if (!ok) {
                        gfnFail.push_back(req.productId);
                    } else if (found && !pr.currency.empty()) {
                        gfnTexts[req.productId] = priceTexts({pr.list, pr.msrp, pr.currency});
                        cache[req.productId] = {pr.list, pr.msrp, pr.currency, now};
                        if (!pr.storeUrl.empty()) g_ui->setGfnStoreUrl(req.productId, req.storePlatform, pr.storeUrl);
                    } else {
                        gfnNone.push_back(req.productId);
                    }
                    if (!g_stopPrices) platform::sleepMs(80);
                }
                std::lock_guard<std::mutex> lock(g_priceMutex);
                if (generation == g_priceGeneration) {
                    if (!gfnNone.empty()) g_ui->pricesNone(gfnNone);
                    if (!gfnFail.empty()) g_ui->pricesFailed(gfnFail);
                    if (!gfnTexts.empty()) {
                        g_ui->setPrices(gfnTexts);
                        cacheDirty = true;
                        ++dirtyBatches;
                        if (dirtyBatches >= 3 || platform::nowMs() - lastSaveMs >= 15000) {
                            flushCache();
                        }
                    }
                }
            }
        }
        std::vector<std::string> ids;
        {
            std::lock_guard<std::mutex> lock(g_priceMutex);
            if (generation != g_priceGeneration) continue;
            ids = g_ui->pricesWanted(platform::isPS4() ? 8 : 20, true);
        }
        if (ids.empty()) {
            flushCache();
            platform::sleepMs(300);
            continue;
        }
        std::vector<std::string> xboxIds;
        xboxIds.reserve(ids.size());
        for (const auto& raw : ids) {
            if (raw.rfind("gfn:", 0) == 0) continue;
            std::string norm = xcloud::normalizeProductId(raw);
            if (!norm.empty()) xboxIds.push_back(std::move(norm));
        }
        if (xboxIds.empty()) {
            flushCache();
            platform::sleepMs(300);
            continue;
        }
        std::map<std::string, xcloud::Price> rawGot;
        std::string err;
        bool fetched = xcloud::fetchPrices(xboxIds, market, language, rawGot, err);
        std::map<std::string, xcloud::Price> got;
        for (const auto& [rawId, pr] : rawGot) got[xcloud::normalizeProductId(rawId)] = pr;
        // A region can change while the request is in flight (including BR -> JP -> BR).
        // Publish/reset under the same lock so a stale reply never restores old prices.
        std::lock_guard<std::mutex> lock(g_priceMutex);
        if (generation != g_priceGeneration) continue;
        if (fetched) {
            pauseMs = 0;
            // All regional product and bundle lookups succeeded: absence is confirmed.
            std::vector<std::string> none;
            for (const auto& id : ids)
                if (!got.count(id)) none.push_back(id);
            g_ui->pricesNone(none);
        } else {
            // Those without a price are asked for again, after a pause (not
            // every game to buy marked asked in seconds while offline).
            std::vector<std::string> again;
            for (const auto& id : ids)
                if (!got.count(id)) again.push_back(id);
            g_ui->pricesFailed(again);
            pauseMs = pauseMs ? std::min<uint64_t>(pauseMs * 2, 60000) : 2000;
            XC_LOGW("%s (next try in %llu s)", err.c_str(), static_cast<unsigned long long>(pauseMs / 1000));
        }
        std::map<std::string, ui::PriceInfo> texts;
        now = static_cast<int64_t>(std::time(nullptr));
        for (const auto& [id, p] : got) {
            texts[id] = priceTexts(p);
            cache[id] = {p.list, p.msrp, p.currency, now};
            if (p.msrp > p.list + 0.005) {
                bool isWish = false;
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    isWish = std::find(g_settings.wishlist.begin(), g_settings.wishlist.end(), id) != g_settings.wishlist.end();
                }
                if (isWish && !g_notifiedSale.count(id)) {
                    g_notifiedSale.insert(id);
                    std::string name = g_ui->tileName(id);
                    if (!name.empty()) {
                        platform::notify(ui::trf(ui::Str::WishlistOnSale, name));
                    }
                }
            }
        }
        if (!texts.empty()) {
            g_ui->setPrices(texts);
            cacheDirty = true;
            ++dirtyBatches;
            if (dirtyBatches >= 5 || platform::nowMs() - lastSaveMs >= 15000) {
                flushCache();
            }
        }
    }
    flushCache();
}

}  // namespace
}  // namespace xc::app
