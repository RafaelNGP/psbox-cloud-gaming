// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "test_harness.h"

#include "app/auto_deband.h"
#include "app/catalog_composer.h"
#include "app/crash_guard.h"
#include "app/gyro_calibration.h"
#include "app/library.h"
#include "app/price_loop.h"
#include "app/report.h"
#include "app/settings.h"
#include "app/settings_manager.h"
#include "app/shell.h"
#include "app/stream_player.h"
#include "app/update_check.h"
#include "app/updater.h"
#include "app/web_server.h"
#include "app/worker_internal.h"
#include "auth/account_seal.h"
#include "auth/auth_manager.h"
#include "auth/msa.h"
#include "auth/xbox_live.h"
#include "display/display.h"
#include "display/gpu.h"
#include "gfn/gfn_client.h"
#include "input/controller.h"
#include "input/gyro.h"
#include "input/kbm.h"
#include "input/keyboard_nav.h"
#include "input/pad_map.h"
#include "input/pad_usb.h"
#include "input/pad_usb_hid.h"
#include "input/sdl_mapping.h"
#include "input/tuning.h"
#include "input/usb_xray.h"
#include "media/audio_encoder.h"
#include "media/audio_in.h"
#include "media/audio_in_common.h"
#include "media/audio_out.h"
#include "media/audio_queue.h"
#include "media/decoder.h"
#include "media/hw_decoder.h"
#include "net/http.h"
#include "net/socket.h"
#include "platform/handheld.h"
#include "platform/platform.h"
#include "platform/toasts.h"
#include "stream/h264_receiver.h"
#include "stream/input_packet.h"
#include "stream/stream_session.h"
#include "trophy/trophy_backend.h"
#include "trophy/trophy_registry.h"
#include "trophy/trophy_sync.h"
#include "ui/accent_color.h"
#include "ui/app_ui.h"
#include "ui/app_ui_internal.h"
#include "ui/cloud_time.h"
#include "ui/image_cache.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "ui/stream_menu.h"
#include "ui/strings.h"
#include "ui/touch_pad_overlay.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"
#include "xcloud/achievements.h"
#include "xcloud/catalog.h"
#include "xcloud/gssv.h"
#include "xcloud/prices.h"
#include "xcloud/provider.h"
#include "xcloud/purchase.h"
#include "xcloud/regions.h"
#include "xcloud/titlehub.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>
#if defined(__linux__)
#include <unistd.h>
#endif

using namespace xc;

static void testRegions() {
    using xc::xcloud::regionsByExpectedRtt;
    std::vector<std::string> all = {"BRAZILSOUTH", "EASTUS", "WESTEUROPE", "CHILECENTRAL", "JAPANEAST", "UNKNOWN"};
    // Nothing measured: by distance, the unknown region last.
    auto order = regionsByExpectedRtt("BRAZILSOUTH", all, {});
    CHECK(order.size() == 5);
    CHECK(order.front() == "CHILECENTRAL");
    CHECK(order[1] == "EASTUS");
    CHECK(order.back() == "UNKNOWN");
    // A measured round trip beats an estimate.
    order = regionsByExpectedRtt("BRAZILSOUTH", all, {{"BRAZILSOUTH", 15}, {"EASTUS", 40}});
    CHECK(order.front() == "EASTUS");
    double km = xc::xcloud::regionDistanceKm("brazilsouth", "CHILECENTRAL");
    CHECK(km > 2500 && km < 3000);
}

static void testPrices() {
    using xc::xcloud::formatPrice;
    CHECK(formatPrice(78.82, "BRL") == "R$ 78,82");
    CHECK(formatPrice(1299.9, "BRL") == "R$ 1.299,90");
    CHECK(formatPrice(59.99, "USD") == "$59.99");
    CHECK(formatPrice(69.99, "EUR") == "69,99 \xE2\x82\xAC");
    CHECK(formatPrice(4, "XYZ") == "XYZ 4.00");

    // A bundle is a valid regional offer; failure to inspect it is not proof
    // that the base game cannot be bought.
    bool failBundle = false, malformed = false;
    xc::net::setTestTransport([&](const xc::net::Request& req) {
        xc::net::Response r;
        r.status = 200;
        CHECK(req.url.find("market=BR") != std::string::npos);
        if (malformed) { r.body = "{}"; return r; }
        if (req.url.find("bigIds=SELLER") != std::string::npos) {
            if (failBundle) { r.status = 503; r.body = "{}"; return r; }
            r.body = R"({"Products":[{"ProductId":"SELLER","DisplaySkuAvailabilities":[{"Availabilities":[{"Actions":["Purchase","Browse"],"OrderManagementData":{"Price":{"ListPrice":7.8,"MSRP":39,"CurrencyCode":"BRL"}}}]}]}]})";
        } else {
            r.body = R"({"Products":[{"ProductId":"BASE","MarketProperties":[{"RelatedProducts":[{"RelationshipType":"Bundle","RelatedProductId":"SELLER"}]}]},{"ProductId":"UNAVAILABLE"}]})";
        }
        return r;
    });
    std::map<std::string, xc::xcloud::Price> offers;
    std::string err;
    CHECK(xc::xcloud::fetchPrices({"BASE", "UNAVAILABLE"}, "BR", "pt-br", offers, err));
    CHECK(offers.count("BASE") && offers["BASE"].list == 7.8 && !offers.count("UNAVAILABLE"));
    offers.clear();
    failBundle = true;
    CHECK(!xc::xcloud::fetchPrices({"BASE"}, "BR", "pt-br", offers, err));
    malformed = true;
    CHECK(!xc::xcloud::fetchPrices({"BASE"}, "BR", "pt-br", offers, err));
    xc::net::setTestTransport({});

    xc::ui::Fonts fonts;
    xc::ui::ImageCache images([] {});
    xc::ui::AppUi ui(fonts, images);
    xc::ui::GameTile candidate, owned;
    candidate.productId = "REGIONAL";
    candidate.titleId = "REGIONAL_TITLE";
    candidate.name = "Regional Game";
    candidate.purchasable = true;
    candidate.playable = false;
    owned = candidate;
    owned.productId = "OWNED";
    owned.titleId = "OWNED_TITLE";
    owned.name = "Owned Game";
    owned.playable = true;
    owned.purchasable = false;
    ui.setOwned({owned}, {candidate}, true);
    ui.setSearchPools({}, {candidate, owned});
    ui.showHome();
    CHECK(ui.pricesWanted(20, true).size() == 1);
    ui.pricesFailed({"REGIONAL"});
    xc::ui::GameTile tile;
    CHECK(ui.purchasableAt(0, tile)); // offline does not remove the candidate
    ui.pricesNone({"REGIONAL", "OWNED"});
    CHECK(!ui.purchasableAt(0, tile));
    CHECK(ui.isAcquired(owned));
    ui.setSearchTab(xc::ui::Tab::Library);
    ui.setSearchQuery("Game");
    CHECK(ui.searchResults(10).size() == 1);
    // Switching from BR (not sold) to JP rechecks the original source.
    ui.resetStorePrices();
    CHECK(ui.pricesWanted(20, true).size() == 1);
    ui.setPrices({{"REGIONAL", {"JPY 1990", "", 1990, 1990}}});
    CHECK(ui.purchasableAt(0, tile));
    CHECK(ui.searchResults(10).size() == 2);

}

static void testTitleListRetriesAndIncompleteLibrary() {
    int page1 = 0, page2 = 0, failuresLeft = 1;
    bool down = false;
    net::setTestTransport([&](const net::Request& req) {
        net::Response r;
        r.status = 200;
        r.body = "{}";
        if (req.url.find("/v2/titles") == std::string::npos) return r;
        if (down) {
            r.status = 500;
            r.body = "Internal Server Error";
            return r;
        }
        if (req.url.find("ct=t2") == std::string::npos) {
            ++page1;
            r.body = R"({"results":[{"titleId":"GAME1","details":{"productId":"P1"}}],"continuationToken":"t2"})";
        } else {
            ++page2;
            if (failuresLeft > 0) {
                --failuresLeft;
                r.status = 500;
                r.body = "Internal Server Error";
            } else {
                r.body = R"({"results":[{"titleId":"GAME2","details":{"productId":"P2"}}]})";
            }
        }
        return r;
    });
    xcloud::GssvClient gssv;
    std::vector<xcloud::Title> titles;
    std::string err;
    CHECK(gssv.listTitles(titles, err));
    CHECK(titles.size() == 2 && page1 == 1 && page2 == 2);  // the second page asked twice, the first not again

    failuresLeft = 99;  // the second page never answers: the list fails, after three tries
    page1 = page2 = 0;
    CHECK(!gssv.listTitles(titles, err) && page2 == 3);
    CHECK(err.find("title list failed") != std::string::npos);

    app::Library lib;
    CHECK(!lib.incomplete());
    down = true;
    CHECK(lib.syncDelta(gssv, [] {}, err) == 0 && lib.incomplete());
    down = false;
    failuresLeft = 0;
    lib.syncDelta(gssv, [] {}, err);
    CHECK(!lib.incomplete());
    net::setTestTransport({});
}

// The fonts' folder out of reach, or a font cut short by a transfer: the copies inside the binary
// stand in, so the screens always have text.

static void testDetailsHydrationAndPlaytimeBadge() {
    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setSubscription("GamePass");
    CHECK(!app.isFreeAccount());

    // Tile on home row with only titleId and productId (no description, no rating)
    ui::GameTile lightTile;
    lightTile.titleId = "GAME_WITH_FULL_DATA";
    lightTile.productId = "PROD_FULL_DATA";
    lightTile.name = "My Full Game";
    lightTile.playable = true;

    // Detailed tile in gamePassPool
    ui::GameTile fullTile = lightTile;
    fullTile.description = "Full detailed description of the game.";
    fullTile.heroUrl = "https://example.com/hero.jpg";
    fullTile.publisher = "Awesome Studio";
    fullTile.categories = {"Action", "Adventure"};
    fullTile.ratingAge = "14+";
    fullTile.ratingSystem = "ClassInd";
    fullTile.ratingDescriptors = {"Violência"};

    app.setSearchPools({fullTile}, {});

    ui::GameRow row;
    row.title = "Jump Back In";
    row.tiles = {lightTile};
    app.setRows({row});
    app.showHome();

    // Set playtime in settings
    ui::SettingsChoice c = app.settings();
    c.titlePlaytime[lightTile.productId] = 3600; // 1 hour
    app.setSettings(c);

    // Open details
    ui::NavInput in;
    in.accept = true;
    app.handle(in); // Opens Details

    // Detail tile must have description, rating, publisher, categories, heroUrl hydrated!
    // And since description is < 80 chars (static fallback length), detailWanted() must still request full Store hydration!
    CHECK(app.detailWanted(1000) == "PROD_FULL_DATA");

    // Once setDetailInfo delivers a full description (>= 80 chars), detailWanted() returns empty and Detail tile upgrades to the full description
    const std::string longDesc =
        "This is the full localized Store API description of the game with more than eighty characters of detailed text.";
    app.setDetailInfo("PROD_FULL_DATA", longDesc, "Awesome Studio", {"Action", "Adventure"},
                      "https://example.com/hero.jpg", "14+", "ClassInd", {"Violência"});
    CHECK(app.detailWanted(7000).empty());

    ui::NavInput acceptInDetails;
    acceptInDetails.accept = true;
    ui::UiEvent ev = app.handle(acceptInDetails);
    CHECK(ev.action == ui::Action::Play);
    CHECK(ev.game.description == longDesc);
    CHECK(ev.game.publisher == "Awesome Studio");
    CHECK(ev.game.ratingAge == "14+");
    CHECK(ev.game.ratingSystem == "ClassInd");
    CHECK(ev.game.heroUrl == "https://example.com/hero.jpg");
    CHECK(!ev.game.ratingDescriptors.empty());
    CHECK(ev.game.ratingDescriptors[0] == "Violência");
}

static void testLibraryRowsOnce() {
    std::string dir = "/tmp/xcloud-library-test";
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);
    std::string cache = dir + "/library.json";
    net::setTestTransport([](const net::Request& req) {
        net::Response r;
        r.status = 200;
        if (req.url.find("/sigls/") != std::string::npos) {
            std::string id = req.url.substr(req.url.find("id=") + 3);
            id = id.substr(0, id.find('&'));
            r.body = R"([{"siglId":")" + id + R"(","title":"List )" + id + R"("},{"id":"P1"},{"id":"P2"}])";
        } else if (req.url.find("/v3/products") != std::string::npos) {
            r.body = R"({"Products":{"P1":{"XCloudTitleId":"T1","ProductTitle":"Game One"},)"
                     R"("P2":{"XCloudTitleId":"T2","ProductTitle":"Game Two"}}})";
        } else {
            r.status = 503;  // the account's titles: not needed here
        }
        return r;
    });
    auto titlesOf = [](const std::vector<ui::GameRow>& rows) {
        std::vector<std::string> t;
        for (const auto& r : rows) t.push_back(r.title);
        return t;
    };
    auto unique = [](std::vector<std::string> t) {
        std::sort(t.begin(), t.end());
        return std::adjacent_find(t.begin(), t.end()) == t.end();
    };
    auto layoutSize = [&] {
        std::string text;
        if (!xc::platform::readFile(cache, text)) return size_t(0);
        auto j = json::parse(text);
        return j ? (*j)["layout"].size() : size_t(0);
    };
    xcloud::GssvClient gssv;
    std::string err;
    size_t fresh = 0;
    {
        app::Library lib;
        lib.setCachePath(cache);
        CHECK(lib.load(gssv, "en-US", [] {}, err));
        fresh = lib.rows().size();
        CHECK(fresh >= 4 && unique(titlesOf(lib.rows())));
        lib.saveCache();
        CHECK(layoutSize() == fresh);
    }
    {
        // The next start: the cache has rows, load() still shows each once.
        app::Library lib;
        lib.setCachePath(cache);
        CHECK(lib.load(gssv, "en-US", [] {}, err));
        CHECK(lib.rows().size() == fresh && unique(titlesOf(lib.rows())));
        lib.saveCache();
        CHECK(layoutSize() == fresh);
    }
    {
        // A cache written with every row twice (the old bug).
        std::string text;
        CHECK(xc::platform::readFile(cache, text));
        auto j = json::parse(text);
        CHECK(j.has_value());
        if (j) {
            json::Value doubled = json::Value::array();
            for (int k = 0; k < 2; ++k)
                for (const auto& row : (*j)["layout"].items()) doubled.push(row);
            j->set("layout", doubled);
            xc::platform::writeFileAtomic(cache, j->dump());
        }
        CHECK(layoutSize() == 2 * fresh);
        app::Library instant;  // the instant start: each row once
        instant.setCachePath(cache);
        CHECK(instant.loadCache(true));
        CHECK(instant.rows().size() == fresh && unique(titlesOf(instant.rows())));
        app::Library lib;
        lib.setCachePath(cache);
        CHECK(lib.load(gssv, "en-US", [] {}, err));
        CHECK(lib.rows().size() == fresh);
        lib.saveCache();
        CHECK(layoutSize() == fresh);  // healed
    }
    net::setTestTransport({});
    xc::fs::removeTree(dir);
}

static void testStoreLeftovers() {
    // ProsperoStore replaced the app folder and kept the old one: the
    // sign-in and settings come back from it, once.
    std::string dir = "/tmp/xcloud-store-test/app", prev = "/tmp/xcloud-store-test/previous";
    xc::fs::removeTree("/tmp/xcloud-store-test");
    xc::fs::makeDirs("/tmp/xcloud-store-test/app");
    xc::fs::makeDirs("/tmp/xcloud-store-test/previous");
    xc::platform::writeFileAtomic(prev + "/account.json", "{\"a\":1}");
    xc::platform::writeFileAtomic(prev + "/settings.json", "{\"language\":\"pt-BR\"}");
    xc::platform::writeFileAtomic(prev + "/xcloud.log", "old log");
    std::string text;
    CHECK(app::importStoreLeftovers(dir, prev));
    CHECK(xc::platform::readFile(dir + "/account.json", text) && text == "{\"a\":1}");
    CHECK(xc::platform::readFile(dir + "/settings.json", text) && text.find("pt-BR") != std::string::npos);
    CHECK(!xc::platform::readFile(dir + "/xcloud.log", text));             // only the user's settings and sign-in
    CHECK(xc::platform::readFile(prev + "/account.json", text));           // the store's folder stays
    // Signed out later: the old account doesn't come back.
    std::remove((dir + "/account.json").c_str());
    CHECK(!app::importStoreLeftovers(dir, prev) && !xc::platform::readFile(dir + "/account.json", text));
    // Already signed in when the store's folder is found: never imported.
    xc::fs::removeTree("/tmp/xcloud-store-test/app");
    xc::fs::makeDirs("/tmp/xcloud-store-test/app");
    xc::platform::writeFileAtomic(dir + "/account.json", "{\"b\":2}");
    CHECK(!app::importStoreLeftovers(dir, prev));
    std::remove((dir + "/account.json").c_str());
    CHECK(!app::importStoreLeftovers(dir, prev));
    // No store folder: nothing.
    xc::fs::removeTree("/tmp/xcloud-store-test/app");
    xc::fs::makeDirs("/tmp/xcloud-store-test/app");
    CHECK(!app::importStoreLeftovers(dir, "/tmp/xcloud-store-test/none"));
    CHECK(!app::updatablePath("store_import.done"));
    xc::fs::removeTree("/tmp/xcloud-store-test");
}

static void testPurchase() {
    using namespace xcloud;
    std::string err;
    int status = 200;
    std::string body;
    net::Request lastReq;

    net::setTestTransport([&](const net::Request& req) {
        lastReq = req;
        net::Response r;
        r.status = status;
        r.body = body;
        return r;
    });

    // 1. fetchPurchaseOffer for a free product
    body = R"({
        "Products": [
            {
                "ProductId": "FREE123",
                "DisplaySkuAvailabilities": [
                    {
                        "Sku": {"SkuId": "0001"},
                        "Availabilities": [
                            {
                                "AvailabilityId": "AVAIL_FREE",
                                "Actions": ["Details", "Purchase"],
                                "OrderManagementData": {
                                    "Price": {
                                        "ListPrice": 0.0,
                                        "MSRP": 0.0,
                                        "CurrencyCode": "USD"
                                    }
                                }
                            }
                        ]
                    }
                ]
            }
        ]
    })";

    PurchaseOffer offer;
    CHECK(fetchPurchaseOffer("FREE123", "US", "en-us", offer, err));
    CHECK(offer.productId == "FREE123");
    CHECK(offer.skuId == "0001");
    CHECK(offer.availabilityId == "AVAIL_FREE");
    CHECK(offer.isFree);
    CHECK(offer.listPrice == 0.0);
    CHECK(lastReq.url.find("displaycatalog.mp.microsoft.com") != std::string::npos);

    // 2. fetchPurchaseOffer for a paid product: isFree must be false
    body = R"({
        "Products": [
            {
                "ProductId": "PAID123",
                "DisplaySkuAvailabilities": [
                    {
                        "Sku": {"SkuId": "0002"},
                        "Availabilities": [
                            {
                                "AvailabilityId": "AVAIL_PAID",
                                "Actions": ["Purchase"],
                                "OrderManagementData": {
                                    "Price": {
                                        "ListPrice": 69.99,
                                        "MSRP": 69.99,
                                        "CurrencyCode": "USD"
                                    }
                                }
                            }
                        ]
                    }
                ]
            }
        ]
    })";
    PurchaseOffer paidOffer;
    CHECK(fetchPurchaseOffer("PAID123", "US", "en-us", paidOffer, err));
    CHECK(!paidOffer.isFree);
    CHECK(paidOffer.listPrice == 69.99);

    // 3. Safety check: claimFreeProduct MUST refuse paid products
    CHECK(!claimFreeProduct("XBL3.0 x=test;token", paidOffer, "US", "en-US", err));
    CHECK(err.find("safety block") != std::string::npos);

    // 4. claimFreeProduct with empty auth or incomplete offer
    PurchaseOffer invalidOffer = offer;
    invalidOffer.availabilityId.clear();
    CHECK(!claimFreeProduct("XBL3.0 x=test;token", invalidOffer, "US", "en-US", err));
    CHECK(!claimFreeProduct("", offer, "US", "en-US", err));

    // 5. Successful claim of free product (2-step POST create and PUT finalize)
    net::Request lastPostReq, lastPutReq;
    net::setTestTransport([&](const net::Request& req) {
        net::Response r;
        if (req.method == "POST") {
            lastPostReq = req;
            r.status = 201;
            r.body = R"({"orderId":"ORDER-12345","orderState":"Editing"})";
        } else if (req.method == "PUT") {
            lastPutReq = req;
            r.status = 200;
            r.body = R"({"orderId":"ORDER-12345","orderState":"Purchased"})";
        }
        return r;
    });

    CHECK(claimFreeProduct("XBL3.0 x=test;token", offer, "US", "en-US", err));
    CHECK(lastPostReq.url.find("purchase.mp.microsoft.com/v7.0/users/me/orders") != std::string::npos);
    std::string authVal;
    for (const auto& h : lastPostReq.headers) {
        if (h.first == "Authorization") authVal = h.second;
    }
    CHECK(authVal == "XBL3.0 x=test;token");
    auto postJson = json::parse(lastPostReq.body);
    CHECK(postJson && (*postJson)["items"].isArray());
    CHECK((*postJson)["items"][0]["productId"].str() == "FREE123");
    CHECK((*postJson)["items"][0]["skuId"].str() == "0001");
    CHECK((*postJson)["items"][0]["availabilityId"].str() == "AVAIL_FREE");
    CHECK((*postJson)["items"][0]["price"].asNumber() == 0.0);
    CHECK((*postJson)["clientContext"]["client"].str() == "Xbox");
    CHECK(!(*postJson)["orderId"].str().empty());

    CHECK(lastPutReq.method == "PUT");
    auto putJson = json::parse(lastPutReq.body);
    CHECK(putJson && (*putJson)["orderState"].str() == "Purchased");

    // 6. claimFreeProduct error handling (must extract innererror code/message, not innererror.data[0] productId)
    net::setTestTransport([&](const net::Request&) {
        net::Response r;
        r.status = 400;
        r.body = R"({"code":"PaymentRequired","innererror":{"code":"MissingPaymentInstrument","data":["FREE123"],"message":"Payment method needed"}})";
        return r;
    });
    CHECK(!claimFreeProduct("XBL3.0 x=test;token", offer, "US", "en-US", err));
    CHECK(err.find("Payment method needed") != std::string::npos);
    CHECK(err != "FREE123");

    // 7. UserAlreadyOwnsContent on finalize (HTTP 403, Issue #104) is treated as already acquired
    net::setTestTransport([&](const net::Request& req) {
        net::Response r;
        if (req.method == "POST") {
            r.status = 201;
            r.body = R"({"orderId":"ORDER-12345","orderState":"Editing"})";
        } else {
            r.status = 403;
            r.body = R"({"code":"Forbidden","innererror":{"code":"UserAlreadyOwnsContent","data":["9P22THR57FV7"],"message":"Purchase policy restricts user from purchasing certain content multiple times"}})";
        }
        return r;
    });
    CHECK(claimFreeProduct("XBL3.0 x=test;token", offer, "US", "en-US", err));

    // 8. fetchPurchaseOffer skips RemediationRequired upsells and picks the non-remediated free availability
    net::setTestTransport([&](const net::Request&) {
        net::Response r;
        r.status = 200;
        r.body = R"({
            "Products": [{
                "DisplaySkuAvailabilities": [{
                    "Sku": {"SkuId": "0001"},
                    "Availabilities": [
                        {
                            "AvailabilityId": "AVAIL_UPSELL_REMEDIATION",
                            "Actions": ["Purchase"],
                            "RemediationRequired": true,
                            "OrderManagementData": {"Price": {"ListPrice": 0.0, "MSRP": 0.0, "CurrencyCode": "USD"}}
                        },
                        {
                            "AvailabilityId": "AVAIL_DIRECT_FREE",
                            "Actions": ["Purchase"],
                            "RemediationRequired": false,
                            "OrderManagementData": {"Price": {"ListPrice": 0.0, "MSRP": 0.0, "CurrencyCode": "USD"}}
                        }
                    ]
                }]
            }]
        })";
        return r;
    });
    PurchaseOffer directOffer;
    CHECK(fetchPurchaseOffer("FREE123", "US", "en-us", directOffer, err));
    CHECK(directOffer.isFree);
    CHECK(directOffer.availabilityId == "AVAIL_DIRECT_FREE");

    // 9. fetchPurchaseOffer rejects non-purchaseable actions like "Browse" or "License"
    net::setTestTransport([](const net::Request&) {
        net::Response r;
        r.status = 200;
        r.body = R"({
            "Products": [{
                "ProductId": "JUSTDANCE",
                "DisplaySkuAvailabilities": [{
                    "Sku": { "SkuId": "0001" },
                    "Availabilities": [{
                        "AvailabilityId": "AVAIL_JUSTDANCE",
                        "Actions": ["Browse", "License"],
                        "OrderManagementData": {
                            "Price": { "ListPrice": 0.0, "MSRP": 0.0, "CurrencyCode": "BRL" }
                        }
                    }]
                }]
            }]
        })";
        return r;
    });
    PurchaseOffer trialOffer;
    CHECK(!fetchPurchaseOffer("JUSTDANCE", "BR", "pt-br", trialOffer, err));

    net::setTestTransport({});
}

static void testWishlist() {
    using namespace xc::app;
    std::string tmp = "/tmp/xcloud-tests-wishlist.json";
    Settings s;
    s.wishlist = {"PROD_A", "PROD_B"};
    CHECK(s.save(tmp));

    Settings loaded;
    CHECK(loaded.load(tmp));
    CHECK(loaded.wishlist.size() == 2);
    if (loaded.wishlist.size() == 2) {
        CHECK(loaded.wishlist[0] == "PROD_A");
        CHECK(loaded.wishlist[1] == "PROD_B");
    }
    ::unlink(tmp.c_str());

    Library lib;
    lib.setWishlist({"PROD_WISH"});
    auto rows = lib.rows();
    // Standalone wishlist shelf must not exist in Game Pass home rows
    for (const auto& r : rows) {
        CHECK(r.title != ui::tr(ui::Str::Wishlist));
    }

    // AppUi Wishlist tests
    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);

    ui::GameTile ownedTile, unownedTileA, unownedTileB;
    ownedTile.productId = "OWNED_1";
    ownedTile.titleId = "TITLE_OWNED_1";
    ownedTile.name = "Owned Game";

    unownedTileA.productId = "UNOWNED_A";
    unownedTileA.titleId = "TITLE_UNOWNED_A";
    unownedTileA.name = "Game A";

    unownedTileB.productId = "UNOWNED_B";
    unownedTileB.titleId = "TITLE_UNOWNED_B";
    unownedTileB.name = "Game B";

    // Set owned and purchasable: unownedTileB is wishlisted initially.
    // Also include ownedTile in wishlist initially to verify rebuild() prunes acquired games!
    app.setPrefs({}, ui::LibrarySort::AZ, {}, {"OWNED_1", "UNOWNED_B"});
    app.setOwned({ownedTile}, {unownedTileA, unownedTileB}, true);

    // In purchasable_, UNOWNED_B should be at index 0 because it's wishlisted, even though Game A precedes Game B alphabetically!
    ui::GameTile firstPurchasable;
    CHECK(app.purchasableAt(0, firstPurchasable));
    CHECK(firstPurchasable.productId == "UNOWNED_B");

    // Search filtering with Wishlist
    app.setSearchPools({}, {unownedTileA, unownedTileB});
    app.showFilteredSearch(ui::Tab::Library, false, 0, "", 0, -1);
    app.chooseFilter(ui::AppUi::Filter::Wishlist, 1);
    auto res = app.searchResults(10);
    // Only UNOWNED_B should be returned because it's in the wishlist
    CHECK(res.size() == 1);
    if (!res.empty()) {
        CHECK(res[0].first == "Game B");
    }

    // Test details screen: open details for ownedTile, press R3 -> should NOT add to wishlist!
    app.showDetails(ownedTile);
    ui::NavInput r3Press;
    r3Press.r3 = true;
    app.handle(r3Press);

    // Verify search with wishlist filter again: ownedTile was NOT added!
    app.showFilteredSearch(ui::Tab::Library, false, 0, "", 0, -1);
    app.chooseFilter(ui::AppUi::Filter::Wishlist, 1);
    res = app.searchResults(10);
    CHECK(res.size() == 1);
    if (!res.empty()) {
        CHECK(res[0].first == "Game B");
    }

    // Open details for unownedTileA, press R3 -> should be added to wishlist!
    app.showDetails(unownedTileA);
    app.handle(r3Press);

    app.showFilteredSearch(ui::Tab::Library, false, 0, "", 0, -1);
    app.chooseFilter(ui::AppUi::Filter::Wishlist, 1);
    res = app.searchResults(10);
    // Now both UNOWNED_B and UNOWNED_A are wishlisted!
    CHECK(res.size() == 2);

    // Press R3 again on unownedTileA -> toggles off!
    app.showDetails(unownedTileA);
    app.handle(r3Press);

    app.showFilteredSearch(ui::Tab::Library, false, 0, "", 0, -1);
    app.chooseFilter(ui::AppUi::Filter::Wishlist, 1);
    res = app.searchResults(10);
    CHECK(res.size() == 1);

    // Test price updating via setPrices while wishlist filter is active
    ui::PriceInfo pi;
    pi.list = 49.99;
    pi.msrp = 49.99;
    pi.now = "R$ 49,99";
    app.setPrices({{"UNOWNED_B", pi}});
    res = app.searchResults(10);
    CHECK(res.size() == 1);
    CHECK(res[0].second.now == "R$ 49,99");

    // Add UNOWNED_A to wishlist
    app.showDetails(unownedTileA);
    app.handle(r3Press);

    // Test pruning of acquired game matching titleId
    ui::GameTile newlyOwned;
    newlyOwned.productId = "DIFF_PID";
    newlyOwned.titleId = "TITLE_UNOWNED_A";
    newlyOwned.name = "Game A";
    app.setOwned({ownedTile, newlyOwned}, {unownedTileA, unownedTileB}, true);

    app.showFilteredSearch(ui::Tab::Library, false, 0, "", 0, -1);
    app.chooseFilter(ui::AppUi::Filter::Wishlist, 1);
    res = app.searchResults(10);
    // UNOWNED_A must be pruned because newlyOwned has matching titleId
    CHECK(res.size() == 1);
    CHECK(res[0].first == "Game B");

    // Unwishlist UNOWNED_B to test empty state
    app.showDetails(unownedTileB);
    app.handle(r3Press);

    app.showFilteredSearch(ui::Tab::Library, false, 0, "", 0, -1);
    app.chooseFilter(ui::AppUi::Filter::Wishlist, 1);
    res = app.searchResults(10);
    CHECK(res.empty());

    // Empty wishlist string test
    CHECK(std::string(ui::tr(ui::Str::WishlistEmpty)).find("vazia") != std::string::npos ||
          std::string(ui::tr(ui::Str::WishlistEmpty)).find("empty") != std::string::npos);
}

static void testAchievements() {
    using namespace xc::xcloud;
    TitleAchievements ach;
    std::string err;
    CHECK(!fetchTitleAchievements("", "123", "TITLE1", ach, err));
    CHECK(err == "xblAuth empty");
    CHECK(!fetchTitleAchievements("XBL3.0 x=test;tok", "123", "", ach, err));
    CHECK(err == "xboxTitleId empty");
}

static void testLibraryOfflineCache() {
    std::string cacheFile = "/tmp/test_library_cache.json";
    ::unlink(cacheFile.c_str());

    // 1. Populate a library instance and save cache
    {
        app::Library lib;
        lib.setCachePath(cacheFile);
        lib.markAsOwned("PROD_1001", "TITLE_1001");
        lib.markAsOwned("PROD_1002", "TITLE_1002");
        CHECK(lib.ownedKnown());
        CHECK(lib.owned().size() == 2);
        lib.saveCache();
    }

    // 2. Instant-resume load from library_cache.json without network
    {
        app::Library libResume;
        libResume.setCachePath(cacheFile);
        CHECK(libResume.loadCache(true));
        CHECK(libResume.ownedKnown());
        CHECK(libResume.owned().size() == 2);
    }

    // 3. Fallback to library.json when cachePath doesn't exist
    std::string legacyFile = "/tmp/library.json";
    ::rename(cacheFile.c_str(), legacyFile.c_str());
    {
        app::Library libFallback;
        libFallback.setCachePath(cacheFile); // pointing to non-existent library_cache.json
        CHECK(libFallback.loadCache(true));  // should successfully fall back to library.json
        CHECK(libFallback.ownedKnown());
        CHECK(libFallback.owned().size() == 2);
    }
    ::unlink(legacyFile.c_str());

    // 4. Empty cache robustness test
    std::string emptyCacheFile = "/tmp/test_empty_cache.json";
    ::unlink(emptyCacheFile.c_str());
    {
        app::Library libEmpty;
        libEmpty.setCachePath(emptyCacheFile);
        CHECK(!libEmpty.loadCache(true)); // no file
        platform::writeFileAtomic(emptyCacheFile, "{}");
        CHECK(!libEmpty.loadCache(true)); // version mismatch
    }
    ::unlink(emptyCacheFile.c_str());
}

static void testCodSearchRomanAndSettingsReset() {
    // 1. Search matching: Call of Duty MW4, acronyms, Roman numerals
    {
        ui::Fonts fonts;
        ui::ImageCache images([] {});
        ui::AppUi app(fonts, images);

        ui::GameTile mw3, mw4, bo6, gta5, fn;
        mw3.productId = "COD_MW3";
        mw3.name = "Call of Duty: Modern Warfare III";
        mw3.playable = true;

        mw4.productId = "9NCPSQQD1Z66";
        mw4.name = "Call of Duty: Modern Warfare 4";
        mw4.playable = true;

        bo6.productId = "COD_BO6";
        bo6.name = "Call of Duty: Black Ops 6";
        bo6.playable = true;

        gta5.productId = "GTA_V";
        gta5.name = "Grand Theft Auto V";
        gta5.playable = true;

        fn.productId = "FN";
        fn.name = "Fortnite";
        fn.playable = true;

        app.setSearchPools({mw3, mw4, bo6, gta5, fn}, {});

        // Search "mw4" -> should match Call of Duty: Modern Warfare 4
        app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
        app.typeText("mw4");
        auto res = app.searchResults(10);
        CHECK(res.size() == 1 && res[0].first == "Call of Duty: Modern Warfare 4");

        // Search "cod 4" -> should match Call of Duty: Modern Warfare 4
        app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
        app.typeText("cod 4");
        res = app.searchResults(10);
        CHECK(!res.empty() && res[0].first == "Call of Duty: Modern Warfare 4");

        // Search "call of duty 4" -> should match Call of Duty: Modern Warfare 4
        app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
        app.typeText("call of duty 4");
        res = app.searchResults(10);
        CHECK(!res.empty() && res[0].first == "Call of Duty: Modern Warfare 4");

        // Search "mw 3" -> Roman numeral 3 <-> iii
        app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
        app.typeText("mw 3");
        res = app.searchResults(10);
        CHECK(!res.empty() && res[0].first == "Call of Duty: Modern Warfare III");

        // Search "gta 5" -> Roman numeral 5 <-> v
        app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
        app.typeText("gta 5");
        res = app.searchResults(10);
        CHECK(res.size() == 1 && res[0].first == "Grand Theft Auto V");

        // Search "bo 6" -> Black Ops 6
        app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
        app.typeText("bo 6");
        res = app.searchResults(10);
        CHECK(res.size() == 1 && res[0].first == "Call of Duty: Black Ops 6");

        // Search "cod" -> all 3 COD games
        app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
        app.typeText("cod");
        res = app.searchResults(10);
        CHECK(res.size() == 3);
    }

    // 2. WebControl strings
    {
        for (int lang = 0; lang < 6; ++lang) {
            ui::setLanguage(static_cast<ui::Language>(lang));
            std::string desc = ui::tr(ui::Str::WebControlDesc);
            CHECK(!desc.empty());
            std::string title = ui::tr(ui::Str::WebControlTitle);
            CHECK(!title.empty());
            std::string resetDesc = ui::tr(ui::Str::SettingDescResetSettings);
            CHECK(!resetDesc.empty());
        }
        ui::setLanguage(ui::Language::English);
    }

    // 3. Settings Reset
    {
        app::Settings s{};
        s.queueReadyAlert = false;
        s.resolution = "720p";
        s.language = "fr-FR";
        s.padSpeakerVolume = 50;

        app::Settings def{};
        s = app::Settings{};
        CHECK(s.queueReadyAlert == def.queueReadyAlert);
        CHECK(s.resolution == def.resolution);
        CHECK(s.language == def.language);
        CHECK(s.padSpeakerVolume == def.padSpeakerVolume);
    }
}

static void testCallOfDutyModernWarfare4CatalogAndRefresh() {
    std::string testDir = "/tmp/test-cod-mw4";
    xc::fs::removeTree(testDir);
    xc::fs::makeDirs(testDir);
    std::string cacheFile = testDir + "/library_cache.json";

    net::setTestTransport([](const net::Request& req) {
        net::Response r;
        r.status = 200;
        if (req.url.find("/sigls/") != std::string::npos) {
            std::string id = req.url.substr(req.url.find("id=") + 3);
            id = id.substr(0, id.find('&'));
            r.body = R"([{"siglId":")" + id + R"(","title":"List )" + id + R"("},{"id":"P1"}])";
        } else if (req.url.find("/v3/products") != std::string::npos) {
            r.body = R"({"Products":{"P1":{"XCloudTitleId":"T1","ProductTitle":"Game One"}}})";
        } else {
            r.status = 503;
        }
        return r;
    });

    xcloud::GssvClient gssv;
    std::string err;

    // 1. Verify load() seeds Modern Warfare 4 and Call of Duty franchise
    {
        app::Library lib;
        lib.setCachePath(cacheFile);
        CHECK(lib.load(gssv, "en-US", [] {}, err));

        auto gpPool = lib.gamePassSearchPool();
        bool foundMw4 = false, foundCodHq = false, foundWarzone = false;
        for (const auto& t : gpPool) {
            if (t.productId == "9NCPSQQD1Z66" && t.name == "Call of Duty®: Modern Warfare® 4") foundMw4 = true;
            if (t.productId == "9N201KQXS5BM" && t.name == "Call of Duty®") foundCodHq = true;
            if (t.productId == "9NNFG8BQRCXL" && t.name == "Call of Duty®: Warzone™") foundWarzone = true;
        }
        CHECK(foundMw4);
        CHECK(foundCodHq);
        CHECK(foundWarzone);

        // Check tile details
        ui::GameTile mw4Tile;
        for (const auto& t : gpPool) {
            if (t.productId == "9NCPSQQD1Z66") {
                mw4Tile = t;
                break;
            }
        }
        CHECK(mw4Tile.productId == "9NCPSQQD1Z66");
        CHECK(mw4Tile.titleId == "CALLOFDUTYHQ");
        CHECK(mw4Tile.xboxTitleId == "2001700854");
        CHECK(mw4Tile.name == "Call of Duty®: Modern Warfare® 4");
        CHECK(!mw4Tile.tileUrl.empty());
        CHECK(!mw4Tile.heroUrl.empty());

        // Check All Games row has MW4
        bool mw4InRows = false;
        for (const auto& row : lib.rows()) {
            for (const auto& t : row.tiles) {
                if (t.productId == "9NCPSQQD1Z66") mw4InRows = true;
            }
        }
        CHECK(mw4InRows);

        // Save cache for offline test
        lib.saveCache();
    }

    // 2. Test offline cache / instant-resume withLayout retains MW4
    {
        app::Library libResume;
        libResume.setCachePath(cacheFile);
        CHECK(libResume.loadCache(true));
        auto gpPool = libResume.gamePassSearchPool();
        bool foundMw4 = false;
        for (const auto& t : gpPool) {
            if (t.productId == "9NCPSQQD1Z66") foundMw4 = true;
        }
        CHECK(foundMw4);
    }

    // 3. Test CALLOFDUTYHQ multi-experience deduplication and search
    {
        app::Library lib;
        lib.setCachePath(cacheFile);
        CHECK(lib.load(gssv, "en-US", [] {}, err));

        ui::Fonts fonts;
        ui::ImageCache images([] {});
        ui::AppUi app(fonts, images);
        app.setSearchPools(lib.gamePassSearchPool(), {});

        // Search "Modern Warfare 4"
        app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
        app.typeText("Modern Warfare 4");
        auto res = app.searchResults(10);
        CHECK(!res.empty());
        CHECK(res[0].first == "Call of Duty®: Modern Warfare® 4");

        // Search "Warzone"
        app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
        app.typeText("Warzone");
        res = app.searchResults(10);
        CHECK(!res.empty());
        CHECK(res[0].first == "Call of Duty®: Warzone™");
    }

    // 4. HQ is launchable with a reported entitlement, without granting other titles
    {
        app::Library lib;
        lib.setCachePath(cacheFile);
        CHECK(lib.load(gssv, "en-US", [] {}, err));

        // Modern Warfare 4 is present in rows
        bool foundInShelf = false;
        for (const auto& row : lib.rows()) {
            for (const auto& t : row.tiles) {
                if (t.productId == "9NCPSQQD1Z66") foundInShelf = true;
            }
        }
        CHECK(foundInShelf);

        // Simulate loadOwned with Game Pass entitlement
        net::setTestTransport([](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url.find("/v2/titles") != std::string::npos) {
                r.body = R"({"results":[{"titleId":"CALLOFDUTYHQ","details":{"productId":"9N201KQXS5BM","hasEntitlement":true,"isFreeInStore":false,"userPrograms":["CALLISTO"]}}]})";
            } else if (req.url.find("/v3/products") != std::string::npos) {
                r.body = R"({"Products":{"9NCPSQQD1Z66":{"XCloudTitleId":"CALLOFDUTYHQ","ProductTitle":"Call of Duty®: Modern Warfare® 4"}}})";
            } else {
                r.status = 503;
            }
            return r;
        });

        std::atomic<bool> stop{false};
        lib.loadOwned(gssv, [] {}, &stop);

        const auto mw4 = lib.tile("9NCPSQQD1Z66", "CALLOFDUTYHQ");
        CHECK(mw4.playable);
        ui::Fonts fonts;
        ui::ImageCache images([] {});
        ui::AppUi app(fonts, images);
        app.setOwned(lib.owned(), {}, true);
        CHECK(app.isEffectivePlayable(mw4));
        CHECK(!app.isAcquired(mw4));
        CHECK(!lib.tile("9N1N0NQNGK9W", "CALLOFDUTYBLACKOPS6").playable);
        CHECK(!lib.tile("9NLZZ74TFD7P", "CALLOFDUTYMODERNWARFAREIII").playable);

        xcloud::Title unrelatedSubscriptionTitle;
        unrelatedSubscriptionTitle.productId = "TESTPASS";
        unrelatedSubscriptionTitle.titleId = "TESTPASS";
        unrelatedSubscriptionTitle.hasEntitlement = true;
        unrelatedSubscriptionTitle.viaSubscription = true;
        const std::vector<xcloud::Title> unrelatedTitles{unrelatedSubscriptionTitle};
        lib.loadOwned(gssv, [] {}, &stop, &unrelatedTitles);
        CHECK(!lib.tile("9NCPSQQD1Z66", "CALLOFDUTYHQ").playable);
    }

    // 5. Neither Essential nor Ultimate alone grants access to the HQ launcher
    {
        net::setTestTransport([](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url.find("/sigls/") != std::string::npos) {
                std::string id = req.url.substr(req.url.find("id=") + 3);
                id = id.substr(0, id.find('&'));
                r.body = R"([{"siglId":")" + id + R"(","title":"List )" + id + R"("},{"id":"P1"}])";
            } else if (req.url.find("/v3/products") != std::string::npos) {
                r.body = R"({"Products":{"P1":{"XCloudTitleId":"T1","ProductTitle":"Game One"},"9NCPSQQD1Z66":{"XCloudTitleId":"CALLOFDUTYHQ","ProductTitle":"Call of Duty®: Modern Warfare® 4"}}})";
            } else {
                r.status = 503;
            }
            return r;
        });

        std::string planCache = testDir + "/plan_cache.json";
        platform::writeFileAtomic(planCache, R"({"version":2,"market":"US","language":"en-US","products":{},"owned":[],"purchasable":[],"ownedTitles":[],"ownedProducts":[],"gamePass":[]})");
        app::Library libPlan;
        libPlan.setCachePath(planCache);
        libPlan.setSubscription("Essential");
        CHECK(libPlan.load(gssv, "en-US", [] {}, err));
        for (const auto& t : libPlan.gamePassSearchPool()) {
            if (t.productId == "9NCPSQQD1Z66") {
                // Not playable on Essential plan without ownership
                CHECK(!t.playable);
            }
        }

        libPlan.setSubscription("Ultimate");
        for (const auto& t : libPlan.gamePassSearchPool()) {
            if (t.productId == "9NCPSQQD1Z66") {
                // The service did not report an HQ entitlement.
                CHECK(!t.playable);
            }
        }
    }

    // 6. Test forceRefresh: force-refresh reloads without dropping offline cache
    {
        app::Library libRefresh;
        libRefresh.setCachePath(cacheFile);
        CHECK(libRefresh.load(gssv, "en-US", [] {}, err, true));
        bool foundMw4 = false;
        for (const auto& row : libRefresh.rows()) {
            for (const auto& t : row.tiles) {
                if (t.productId == "9NCPSQQD1Z66") foundMw4 = true;
            }
        }
        CHECK(foundMw4);
    }

    // 7. Test loadOwned populates all owned and streamable titles, not just COD and Fortnite
    {
        net::setTestTransport([](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url.find("/v2/titles") != std::string::npos) {
                r.body = R"({"results":[
                    {"titleId":"FORTNITE","details":{"productId":"BT5P2X999VH2","hasEntitlement":true,"isFreeInStore":true,"userPrograms":["F2P"]}},
                    {"titleId":"CYBERPUNK2077","details":{"productId":"BX3M8L83BBRW","hasEntitlement":true,"isFreeInStore":false,"userPrograms":[]}},
                    {"titleId":"HALOINFINITE","details":{"productId":"9PP5G1F0C2B6","hasEntitlement":true,"isFreeInStore":true,"userPrograms":["F2P"]}},
                    {"titleId":"CALLOFDUTYHQ","details":{"productId":"9N201KQXS5BM","hasEntitlement":true,"isFreeInStore":false,"userPrograms":["CALLISTO"]}}
                ]})";
            } else if (req.url.find("/v3/products") != std::string::npos) {
                r.body = R"({"Products":{
                    "BT5P2X999VH2":{"XCloudTitleId":"FORTNITE","ProductTitle":"Fortnite"},
                    "BX3M8L83BBRW":{"XCloudTitleId":"CYBERPUNK2077","ProductTitle":"Cyberpunk 2077"},
                    "9PP5G1F0C2B6":{"XCloudTitleId":"HALOINFINITE","ProductTitle":"Halo Infinite"},
                    "9N201KQXS5BM":{"XCloudTitleId":"CALLOFDUTYHQ","ProductTitle":"Call of Duty®"},
                    "9NCPSQQD1Z66":{"XCloudTitleId":"CALLOFDUTYHQ","ProductTitle":"Call of Duty®: Modern Warfare® 4"}
                }})";
            } else {
                r.status = 503;
            }
            return r;
        });

        app::Library libOwnedAll;
        std::string allCache = testDir + "/all_cache.json";
        libOwnedAll.setCachePath(allCache);
        std::atomic<bool> stop{false};
        libOwnedAll.loadOwned(gssv, [] {}, &stop);

        // Verify all 4 titles are in owned (Fortnite, Cyberpunk, Halo Infinite, Call of Duty)
        std::set<std::string> ownedPids;
        for (const auto& t : libOwnedAll.owned()) {
            ownedPids.insert(t.productId);
        }
        CHECK(ownedPids.count("BT5P2X999VH2")); // Fortnite
        CHECK(ownedPids.count("BX3M8L83BBRW")); // Cyberpunk 2077
        CHECK(ownedPids.count("9PP5G1F0C2B6")); // Halo Infinite
        CHECK(ownedPids.count("9NCPSQQD1Z66") || ownedPids.count("9N201KQXS5BM")); // COD
        CHECK(libOwnedAll.owned().size() >= 4);
    }

    // 8. Test loadCache auto-healing of contaminated gamePass and duplicate COD entries
    {
        std::string badCache = testDir + "/bad_cache.json";
        std::string gpItems = "";
        for (int i = 0; i < 1100; ++i) {
            if (i > 0) gpItems += ",";
            gpItems += "\"P_FAKE_" + std::to_string(i) + "\"";
        }
        std::string otItems = "";
        for (int i = 0; i < 150; ++i) {
            if (i > 0) otItems += ",";
            otItems += "\"T_FAKE_" + std::to_string(i) + "\"";
        }
        std::string codItems = "";
        for (int i = 0; i < 25; ++i) {
            if (i > 0) codItems += ",";
            codItems += "{\"p\":\"COD_" + std::to_string(i) + "\",\"t\":\"CALLOFDUTYHQ\"}";
        }
        std::string badJson = "{\"version\":2,\"market\":\"US\",\"language\":\"en-US\",\"products\":{},"
                              "\"owned\":[" + codItems + ",{\"p\":\"FORTNITE\",\"t\":\"FORTNITE\"}],"
                              "\"purchasable\":[],\"ownedTitles\":[" + otItems + "],\"ownedProducts\":[],\"gamePass\":[" + gpItems + "]}";
        platform::writeFileAtomic(badCache, badJson);

        app::Library healLib;
        healLib.setCachePath(badCache);
        CHECK(healLib.loadCache(false));
        // Verify ownership was invalidated due to duplicate COD entries from v1.5.0 bug
        CHECK(!healLib.ownedKnown());
        // Verify contaminated gamePass was discarded
        CHECK(healLib.gamePassSearchPool().empty());
    }

    // 9. Test loadCache preserves legitimate cache for users with few owned games (<= 37) and Game Pass
    {
        std::string legitCache = testDir + "/legit_cache.json";
        std::string otItems = "";
        for (int i = 0; i < 200; ++i) {
            if (i > 0) otItems += ",";
            otItems += "\"T_FAKE_" + std::to_string(i) + "\"";
        }
        std::string legitJson = "{\"version\":2,\"market\":\"US\",\"language\":\"en-US\",\"products\":{},"
                                "\"owned\":[{\"p\":\"FORTNITE\",\"t\":\"FORTNITE\"},{\"p\":\"CYBERPUNK\",\"t\":\"CYBERPUNK2077\"}],"
                                "\"purchasable\":[],\"ownedTitles\":[" + otItems + "],\"ownedProducts\":[\"FORTNITE\",\"CYBERPUNK\"],"
                                "\"gamePass\":[\"GP_GAME1\",\"GP_GAME2\"]}";
        platform::writeFileAtomic(legitCache, legitJson);

        app::Library legitLib;
        legitLib.setCachePath(legitCache);
        CHECK(legitLib.loadCache(false));
        // Verify legitimate ownership with <= 37 games is PRESERVED, not discarded!
        CHECK(legitLib.ownedKnown());
    }

    net::setTestTransport({});
    xc::fs::removeTree(testDir);
}

static void testBlock4OwnershipAndRecents() {
    using namespace xc;
    std::string testDir = "/tmp/test_bloco4_" + std::to_string(platform::nowMs());
    xc::fs::removeTree(testDir);
    xc::fs::makeDirs(testDir);
    std::string cacheFile = testDir + "/library_cache.json";

    // 1. Universal License Acquisition (markAsOwned) with 12-character Store BigId and cross-gen purging
    {
        app::Library lib;
        lib.setCachePath(cacheFile);

        // Preload catalog games including real 12-character Microsoft Store BigID (Just Dance)
        // and an alternate edition sharing the same titleId (TID_JD)
        CHECK(app::isStoreBigId("9P368QBR2C5S"));
        std::string jsonText = "{\"version\":2,\"market\":\"US\",\"language\":\"en-US\",\"products\":{"
                               "\"9P368QBR2C5S\":{\"title\":\"Just Dance 2026\",\"xt\":\"TID_JD\"},"
                               "\"9P368QBRALT0\":{\"title\":\"Just Dance 2026 Deluxe\",\"xt\":\"TID_JD\"},"
                               "\"PROD_STORE1\":{\"title\":\"Store Game 1\",\"xt\":\"TID_SG1\"},"
                               "\"PROD_OWNED1\":{\"title\":\"Owned Game 1\",\"xt\":\"TID_OG1\"}},"
                               "\"owned\":[{\"p\":\"PROD_OWNED1\",\"t\":\"TID_OG1\"}],"
                               "\"purchasable\":[{\"p\":\"9P368QBR2C5S\",\"t\":\"TID_JD\"},{\"p\":\"9P368QBRALT0\",\"t\":\"TID_JD\"},{\"p\":\"PROD_STORE1\",\"t\":\"TID_SG1\"}],"
                               "\"freeInStore\":[\"9P368QBR2C5S\"],"
                               "\"ownedTitles\":[\"TID_OG1\"],\"ownedProducts\":[\"PROD_OWNED1\"]}";
        platform::writeFileAtomic(cacheFile, jsonText);
        CHECK(lib.loadCache(false));

        CHECK(lib.owned().size() == 1);
        CHECK(lib.purchasable().size() == 2); // 9P368QBR2C5S and 9P368QBRALT0 deduplicate to 1 Just Dance tile, + Store Game 1 = 2

        // User acquires 12-character Store BigID Just Dance (9P368QBR2C5S)
        lib.markAsOwned("9P368QBR2C5S", "TID_JD", "Just Dance 2026");

        // Verify it is immediately added to owned, removed from purchasable, and freeInStore
        CHECK(lib.owned().size() == 2);
        // Both the acquired edition AND alternate cross-gen edition sharing TID_JD must be purged from purchasable
        CHECK(lib.purchasable().size() == 1);
        CHECK(lib.purchasable().front().productId == "PROD_STORE1");

        bool jdFound = false;
        for (const auto& t : lib.owned()) {
            if (t.productId == "9P368QBR2C5S") {
                jdFound = true;
                CHECK(t.name == "Just Dance 2026");
                CHECK(t.playable);
                CHECK(!t.purchasable);
                CHECK(t.freeInStore);
                break;
            }
        }
        CHECK(jdFound);

        // Verify 9P368QBR2C5S is placed at front of recent_ (first in owned)
        CHECK(lib.owned().front().productId == "9P368QBR2C5S");
    }

    // 2. Resilience against slow GSSV entitlement propagation during loadOwned & loading bar dismissal
    {
        net::setTestTransport([](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url.find("/v2/titles") != std::string::npos) {
                // Microsoft has NOT propagated entitlement for 9P368QBR2C5S yet! hasEntitlement is false
                r.body = R"({"results":[
                    {"titleId":"TID_OG1","details":{"productId":"PROD_OWNED1","hasEntitlement":true,"isFreeInStore":false,"userPrograms":[]}},
                    {"titleId":"TID_JD","details":{"productId":"9P368QBR2C5S","hasEntitlement":false,"isFreeInStore":true,"userPrograms":[]}},
                    {"titleId":"TID_SG1","details":{"productId":"PROD_STORE1","hasEntitlement":false,"isFreeInStore":false,"userPrograms":[]}}
                ]})";
            } else if (req.url.find("/v3/products") != std::string::npos) {
                r.body = R"({"Products":{
                    "9P368QBR2C5S":{"XCloudTitleId":"TID_JD","ProductTitle":"Just Dance 2026"},
                    "PROD_STORE1":{"XCloudTitleId":"TID_SG1","ProductTitle":"Store Game 1"},
                    "PROD_OWNED1":{"XCloudTitleId":"TID_OG1","ProductTitle":"Owned Game 1"}
                }})";
            } else {
                r.status = 503;
            }
            return r;
        });

        app::Library lib;
        lib.setCachePath(cacheFile);
        CHECK(lib.loadCache(false));

        // Before loadOwned, 9P368QBR2C5S was marked as owned
        CHECK(lib.owned().size() == 2);

        xcloud::GssvClient gssv;
        std::atomic<bool> stop{false};
        bool progressSawActive = false;
        lib.loadOwned(gssv, [&]() {
            if (lib.progress().active) progressSawActive = true;
        }, &stop);

        // Verify progress is cleared to inactive after loadOwned completes (no infinite spinner!)
        CHECK(progressSawActive);
        CHECK(!lib.progress().active);

        // Verify loadCatalogNames also guarantees clearing progress even when missing is empty
        lib.loadCatalogNames([&]() {}, &stop);
        CHECK(!lib.progress().active);

        // Verify 9P368QBR2C5S is STILL retained in owned, NOT dropped to purchasable!
        CHECK(lib.owned().size() == 2);
        bool foundStore1 = false;
        bool foundJdInPurchasable = false;
        for (const auto& t : lib.purchasable()) {
            if (t.productId == "PROD_STORE1") foundStore1 = true;
            if (t.productId == "9P368QBR2C5S" || t.productId == "9P368QBRALT0") foundJdInPurchasable = true;
        }
        CHECK(foundStore1);
        CHECK(!foundJdInPurchasable);

        bool jdFound = false;
        for (const auto& t : lib.owned()) {
            if (t.productId == "9P368QBR2C5S") {
                jdFound = true;
                CHECK(t.playable);
                CHECK(!t.purchasable);
                CHECK(t.freeInStore);
                break;
            }
        }
        CHECK(jdFound);

        net::setTestTransport({});
    }

    // 3. Cache roundtrip and instant-resume recency ordering on boot
    {
        // Fresh library instance loading from cache
        app::Library bootLib;
        bootLib.setCachePath(cacheFile);
        std::map<std::string, uint64_t> playtime = {
            {"PROD_OWNED1", 1200}
        };
        bootLib.setPlaytime(playtime);
        CHECK(bootLib.loadCache(true));

        // 9P368QBR2C5S was acquired and at front of recent; PROD_OWNED1 has playtime
        auto owned = bootLib.owned();
        CHECK(owned.size() == 2);
        CHECK(owned[0].productId == "9P368QBR2C5S");
        CHECK(owned[0].freeInStore);
        CHECK(owned[1].productId == "PROD_OWNED1");
        bool bootFoundStore1 = false;
        bool bootFoundJdInPurchasable = false;
        for (const auto& t : bootLib.purchasable()) {
            if (t.productId == "PROD_STORE1") bootFoundStore1 = true;
            if (t.productId == "9P368QBR2C5S" || t.productId == "9P368QBRALT0") bootFoundJdInPurchasable = true;
        }
        CHECK(bootFoundStore1);
        CHECK(!bootFoundJdInPurchasable);

        // 4. L3 Refresh in-memory continuity across Library instances (setAcquired)
        app::Library l3Lib;
        l3Lib.setAcquired(bootLib.acquiredProducts(), bootLib.acquiredTitles());
        CHECK(l3Lib.acquiredProducts().count("9P368QBR2C5S") == 1);
        CHECK(l3Lib.acquiredTitles().count("TID_JD") == 1);
    }

    // 5. "Recentes primeiro" sorting with playtime tie-breaking
    {
        app::Library sortLib;
        sortLib.setCachePath(testDir + "/sort_cache.json");
        std::string sortJson = "{\"version\":2,\"market\":\"US\",\"language\":\"en-US\",\"products\":{"
                               "\"PID_A\":{\"title\":\"Alpha Game\",\"xt\":\"TID_A\"},"
                               "\"PID_B\":{\"title\":\"Beta Game\",\"xt\":\"TID_B\"},"
                               "\"PID_C\":{\"title\":\"Charlie Game\",\"xt\":\"TID_C\"},"
                               "\"PID_D\":{\"title\":\"Delta Game\",\"xt\":\"TID_D\"}},"
                               "\"owned\":[{\"p\":\"PID_A\",\"t\":\"TID_A\"},{\"p\":\"PID_B\",\"t\":\"TID_B\"},"
                               "{\"p\":\"PID_C\",\"t\":\"TID_C\"},{\"p\":\"PID_D\",\"t\":\"TID_D\"}],"
                               "\"purchasable\":[],\"ownedTitles\":[\"TID_A\",\"TID_B\",\"TID_C\",\"TID_D\"],"
                               "\"ownedProducts\":[\"PID_A\",\"PID_B\",\"PID_C\",\"PID_D\"]}";
        platform::writeFileAtomic(testDir + "/sort_cache.json", sortJson);
        CHECK(sortLib.loadCache(false));

        // Without recents or playtime: strictly alphabetical A -> B -> C -> D
        auto initialOwned = sortLib.owned();
        CHECK(initialOwned.size() == 4);
        CHECK(initialOwned[0].productId == "PID_A");
        CHECK(initialOwned[1].productId == "PID_B");
        CHECK(initialOwned[2].productId == "PID_C");
        CHECK(initialOwned[3].productId == "PID_D");

        // Now set playtime for Charlie (7200s) and Delta (3600s)
        sortLib.setPlaytime({{"PID_C", 7200}, {"PID_D", 3600}});
        auto ptOwned = sortLib.owned();
        // Charlie (7200) > Delta (3600) > Alpha (0, alphabetical) > Beta (0, alphabetical)
        CHECK(ptOwned[0].productId == "PID_C");
        CHECK(ptOwned[1].productId == "PID_D");
        CHECK(ptOwned[2].productId == "PID_A");
        CHECK(ptOwned[3].productId == "PID_B");

        // Now record Beta as most recently played
        sortLib.recordRecent("PID_B");
        auto recentOwned = sortLib.owned();
        // Beta (recent) > Charlie (played 7200) > Delta (played 3600) > Alpha (unplayed)
        CHECK(recentOwned[0].productId == "PID_B");
        CHECK(recentOwned[1].productId == "PID_C");
        CHECK(recentOwned[2].productId == "PID_D");
        CHECK(recentOwned[3].productId == "PID_A");
    }

    // 6. AppUi::markTileOwned moves 12-character Store BigID tile from allPurchasable_ to allOwned_ and rebuilds
    {
        ui::Fonts dummyFonts;
        ui::ImageCache images([] {});
        ui::AppUi appUi(dummyFonts, images);
        appUi.setSubscription("Free");
        appUi.setMembership(false);

        ui::GameTile t1, t2;
        t1.productId = "PID_OWNED";
        t1.titleId = "TID_OWNED";
        t1.name = "Owned Title";
        t1.playable = true;

        t2.productId = "9P368QBR2C5S";
        t2.titleId = "TID_JD";
        t2.name = "Just Dance 2026";
        t2.playable = false;
        t2.purchasable = true;
        t2.freeInStore = true;

        appUi.setOwned({t1}, {t2}, true);
        ui::GameTile out;
        CHECK(appUi.firstTile(out));
        CHECK(out.productId == "PID_OWNED");

        // Before claim, 9P368QBR2C5S is purchasable
        CHECK(appUi.purchasableAt(0, out));
        CHECK(out.productId == "9P368QBR2C5S");

        // Claim 9P368QBR2C5S
        appUi.markTileOwned("9P368QBR2C5S", "TID_JD");

        // Now 9P368QBR2C5S should be in owned, playable, not purchasable, and still freeInStore so Free accounts can play it!
        CHECK(!appUi.purchasableAt(0, out)); // purchasable is now empty!
        CHECK(appUi.findTile("TID_JD", out));
        CHECK(out.productId == "9P368QBR2C5S");
        CHECK(out.playable);
        CHECK(!out.purchasable);
        CHECK(out.freeInStore);
        CHECK(appUi.isEffectivePlayable(out));
    }

    xc::fs::removeTree(testDir);
}

static void testSizedUrl() {
    // Protocol-relative URLs
    CHECK(ui::sizedUrl("//store-images.s-microsoft.com/image.png", 300, 450) ==
          "https://store-images.s-microsoft.com/image.png?w=300&h=450&mode=scale&q=75&format=jpg");
    // store-images q=75
    CHECK(ui::sizedUrl("https://store-images.s-microsoft.com/image.png", 1920, 1080) ==
          "https://store-images.s-microsoft.com/image.png?w=1920&h=1080&mode=scale&q=75&format=jpg");
    CHECK(ui::sizedUrl("https://store-images.s-microsoft.com/image.png?param=1", 100, 100) ==
          "https://store-images.s-microsoft.com/image.png?param=1&w=100&h=100&mode=scale&q=75&format=jpg");
    // images-eds-ssl.xboxlive.com format=jpg without quality
    CHECK(ui::sizedUrl("https://images-eds-ssl.xboxlive.com/image.png", 400, 600) ==
          "https://images-eds-ssl.xboxlive.com/image.png?w=400&h=600&format=jpg");
    CHECK(ui::sizedUrl("https://images-eds-ssl.xboxlive.com/image.png?foo=bar", 200, 300) ==
          "https://images-eds-ssl.xboxlive.com/image.png?foo=bar&w=200&h=300&format=jpg");
    // an EDS URL that already names a format keeps it (a second format= is HTTP 400),
    // and dimensions below 64 are clamped to 64x64 to avoid EDS HTTP 400 rejection
    CHECK(ui::sizedUrl("https://images-eds-ssl.xboxlive.com/image?url=abc&format=png", 20, 20) ==
          "https://images-eds-ssl.xboxlive.com/image?url=abc&format=png&w=64&h=64");
    // other URLs untouched
    CHECK(ui::sizedUrl("https://assets.xbox.com/img.png", 100, 100) == "https://assets.xbox.com/img.png");
    // invalid dimensions or empty string untouched
    CHECK(ui::sizedUrl("", 100, 100).empty());
    CHECK(ui::sizedUrl("https://store-images.s-microsoft.com/image.png", 0, 100) ==
          "https://store-images.s-microsoft.com/image.png");
    CHECK(ui::sizedUrl("https://images-eds-ssl.xboxlive.com/image.png", 100, -1) ==
          "https://images-eds-ssl.xboxlive.com/image.png");
}

static size_t readLinuxRssBytes() {
#if defined(__linux__)
    FILE* f = std::fopen("/proc/self/statm", "r");
    if (!f) return 0;
    unsigned long sizePages = 0, rssPages = 0;
    int scanned = std::fscanf(f, "%lu %lu", &sizePages, &rssPages);
    std::fclose(f);
    if (scanned == 2) return static_cast<size_t>(rssPages) * static_cast<size_t>(::sysconf(_SC_PAGESIZE));
#endif
    return 0;
}

static void testCatalog3300SyntheticScale() {
    constexpr int kTotalTitles = 3300;
    constexpr int kPageSize = 200;
    constexpr int kOwnedCount = 10;
    constexpr int kGamePassCount = 590;  // indices 10..599; 600..3299 = 2700 purchasable
    const std::string longDesc(380, 'x');
    const std::string quotedDesc = "Desc \"quoted\"\tline: " + longDesc;
    const std::string cacheFile = "/tmp/xc_test_3300_scale_" + std::to_string(platform::currentProcessId()) + ".json";
    xc::fs::removeFile(cacheFile);

    auto makeProductId = [](int i) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "9P%010d", i);
        return std::string(buf);
    };
    auto makeTitleId = [](int i) {
        char buf[24];
        std::snprintf(buf, sizeof buf, "SYNTHTITLE%04d", i);
        return std::string(buf);
    };

    int titlePagesServed = 0;
    net::setTestTransport([&](const net::Request& req) -> net::Response {
        net::Response r;
        r.status = 200;
        if (req.url.find("/v2/titles") != std::string::npos) {
            if (req.url.find("/v2/titles/mru") != std::string::npos) {
                r.body = R"({"results":[{"titleId":"SYNTHTITLE0000","details":{"productId":"9P0000000000","xboxTitleId":"10000000","hasEntitlement":true,"isFreeInStore":false,"supportedInputTypes":["Controller"],"allowedDeviceTypes":["Console"]}}]})";
                return r;
            }
            int page = 0;
            auto ctPos = req.url.find("ct=p");
            if (ctPos != std::string::npos) page = std::atoi(req.url.c_str() + ctPos + 4);
            ++titlePagesServed;
            int start = page * kPageSize;
            int end = std::min(kTotalTitles, start + kPageSize);
            std::string body;
            body.reserve(static_cast<size_t>(end - start) * 220 + 64);
            body += "{\"results\":[";
            for (int i = start; i < end; ++i) {
                if (i > start) body += ',';
                bool entitled = i < kOwnedCount;
                bool viaSub = (i >= kOwnedCount && i < kOwnedCount + kGamePassCount);
                body += "{\"titleId\":\"" + makeTitleId(i) + "\",\"details\":{\"productId\":\"" + makeProductId(i) +
                        "\",\"xboxTitleId\":\"" + std::to_string(20000000 + i) +
                        "\",\"hasEntitlement\":" + (entitled ? "true" : "false") +
                        ",\"viaSubscription\":" + (viaSub ? "true" : "false") +
                        ",\"isFreeInStore\":false,\"supportedInputTypes\":[\"Controller\"],\"allowedDeviceTypes\":[\"Console\"]}}";
            }
            body += "]";
            if (end < kTotalTitles) body += ",\"continuationToken\":\"p" + std::to_string(page + 1) + "\"";
            body += "}";
            r.body = std::move(body);
            return r;
        }
        if (req.url.find("sigls/v2") != std::string::npos) {
            std::string body;
            if (req.url.find(xcloud::sigl::kAllGames) != std::string::npos) {
                body.reserve(kGamePassCount * 24 + 64);
                body += R"([{"siglId":"all","title":"All games"})";
                for (int i = kOwnedCount; i < kOwnedCount + kGamePassCount; ++i) {
                    body += ",{\"id\":\"" + makeProductId(i) + "\"}";
                }
                body += "]";
            } else {
                body = R"([{"siglId":"shelf","title":"Shelf"})";
                for (int i = kOwnedCount; i < kOwnedCount + 20; ++i) {
                    body += ",{\"id\":\"" + makeProductId(i) + "\"}";
                }
                body += "]";
            }
            r.body = std::move(body);
            return r;
        }
        if (req.url.find("v3/products") != std::string::npos) {
            auto parsed = json::parse(req.body);
            std::string body = "{\"Products\":{";
            bool first = true;
            if (parsed) {
                for (const auto& pidVal : (*parsed)["Products"].items()) {
                    std::string pid = pidVal.str();
                    int idx = std::atoi(pid.c_str() + 2);
                    if (!first) body += ',';
                    first = false;
                    body += "\"" + pid + "\":{\"XCloudTitleId\":\"" + makeTitleId(idx) +
                            "\",\"XboxTitleId\":\"" + std::to_string(20000000 + idx) +
                            "\",\"ProductTitle\":\"Synthetic Game Alpha " + std::to_string(idx) +
                            "\",\"PublisherName\":\"SynthPub\",\"ProductDescription\":\"";
                    body += json::escape(quotedDesc);
                    body += "\",\"Image_Tile\":{\"URL\":\"https://example.com/t" + std::to_string(idx) +
                            ".jpg\"},\"Image_Poster\":{\"URL\":\"https://example.com/p" + std::to_string(idx) +
                            ".jpg\"},\"Image_Hero\":{\"URL\":\"https://example.com/h" + std::to_string(idx) +
                            ".jpg\"},\"LocalizedCategories\":[\"Action\"],\"Platforms\":[\"XboxSeriesX\"]}";
                }
            }
            body += "}}";
            r.body = std::move(body);
            return r;
        }
        r.status = 404;
        return r;
    });

    const size_t rssBefore = readLinuxRssBytes();
    {
        xcloud::GssvClient gssv;
        app::Library lib;
        lib.setCachePath(cacheFile);
        lib.setSubscription("");  // Free / subscription: none (2700 purchasables)
        std::string err;
        std::atomic<bool> stop{false};
        CHECK(lib.load(gssv, "en-US", [] {}, err, false, "US"));
        lib.loadOwned(gssv, [] {}, &stop);
        CHECK(titlePagesServed == 17);  // 3300 titles across 17 pages of 200
        lib.loadCatalogNames([] {}, &stop);

        CHECK(lib.owned().size() == static_cast<size_t>(kOwnedCount));
        const size_t initialPurchCount = lib.purchasable().size();
        CHECK(initialPurchCount >= static_cast<size_t>(kTotalTitles - kOwnedCount - kGamePassCount));
        CHECK(lib.librarySearchPool().size() >= static_cast<size_t>(kTotalTitles));
        CHECK(!lib.rows().empty());

        // Verify syncDelta across all 17 pages keeps exact counts and frees temporary state.
        titlePagesServed = 0;
        lib.syncDelta(gssv, [] {}, err, "en-US", "US");
        CHECK(titlePagesServed == 17);
        CHECK(lib.owned().size() == static_cast<size_t>(kOwnedCount));
        CHECK(lib.purchasable().size() == initialPurchCount);

        // Streaming saveCache -> incremental loadCache round-trip across all 3,300 products.
        lib.saveCache();
        app::Library reloaded;
        reloaded.setCachePath(cacheFile);
        CHECK(reloaded.loadCache(true));
        CHECK(reloaded.owned().size() == static_cast<size_t>(kOwnedCount));
        CHECK(reloaded.purchasable().size() == initialPurchCount);
        CHECK(reloaded.librarySearchPool().size() >= static_cast<size_t>(kTotalTitles));
        for (int probe : {0, 599, 1650, 3299}) {
            ui::GameTile t = reloaded.tile(makeProductId(probe), makeTitleId(probe));
            CHECK(t.name == "Synthetic Game Alpha " + std::to_string(probe));
            CHECK(t.description == quotedDesc);
        }

        // Feed full 3,300-product catalog into AppUi and render Home into a 1080p Canvas.
        ui::Fonts fonts;
        fonts.load("assets/fonts");
        ui::ImageCache images([] {});
        ui::AppUi ui(fonts, images);
        auto p = reloaded.progress();
        ui.setCatalogState(reloaded.rows(), reloaded.owned(), reloaded.purchasable(), reloaded.ownedKnown(),
                           reloaded.gamePassMember(), reloaded.gamePassSearchPool(), reloaded.librarySearchPool(),
                           p.active, p.done, p.total);
        ui.showHome();
        ui::Canvas canvas(1920, 1080);
        ui.render(canvas, 1000);
        ui::GameTile sample;
        CHECK(ui.purchasableAt(0, sample));
        CHECK(ui.purchasableAt(2699, sample));
    }
    const size_t rssAfter = readLinuxRssBytes();
#if defined(__SANITIZE_ADDRESS__)
    constexpr bool kAsanActive = true;
#elif defined(__has_feature)
    constexpr bool kAsanActive = __has_feature(address_sanitizer);
#else
    constexpr bool kAsanActive = false;
#endif
    if (!kAsanActive && rssBefore > 0 && rssAfter > rssBefore) {
        // Peak retained delta across 3,300 products + AppUi + 1080p Canvas stays well below PS4 limits.
        CHECK((rssAfter - rssBefore) < (180ull << 20));
    }
    net::setTestTransport({});
    xc::fs::removeFile(cacheFile);
}

static void testPriceLoopLargeCatalogAndBodyFree() {
    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi ui(fonts, images);

    std::vector<ui::GameTile> purchasables;
    purchasables.reserve(3300);
    for (int i = 0; i < 3300; ++i) {
        ui::GameTile t;
        t.productId = "P_PRICE_" + std::to_string(i);
        t.titleId = "T_PRICE_" + std::to_string(i);
        t.name = "Priced Game " + std::to_string(i);
        t.playable = false;
        t.purchasable = true;
        purchasables.push_back(std::move(t));
    }
    ui.setCatalogState({}, {}, purchasables, true, false, {}, purchasables, false, 0, 0);
    ui.showHome();
    CHECK(ui.tab() == ui::Tab::GamePass);

    // On Tab::GamePass with a large catalog (3,300 titles), background price fetching stays idle.
    CHECK(ui.pricesWanted(20, true).empty());

    // Switching to Tab::Library yields bounded on-screen price batches.
    ui.showTab(ui::Tab::Library);
    auto batch = ui.pricesWanted(8, true);
    CHECK(batch.size() == 8);

    net::setTestTransport([](const net::Request& req) -> net::Response {
        net::Response r;
        r.status = 200;
        if (req.url.find("bigIds=BUNDLE_") != std::string::npos) {
            r.body = R"({"Products":[{"ProductId":"BUNDLE_1","DisplaySkuAvailabilities":[{"Availabilities":[{"Actions":["Purchase","Browse"],"OrderManagementData":{"Price":{"ListPrice":29.9,"MSRP":59.9,"CurrencyCode":"BRL"}}}]}]}]})";
            return r;
        }
        const bool isFull = req.url.find("fieldsTemplate=browse") == std::string::npos;
        std::string body = "{\"Products\":[";
        auto q = req.url.find("bigIds=");
        auto amp = req.url.find('&', q);
        std::string ids = req.url.substr(q + 7, amp == std::string::npos ? std::string::npos : amp - (q + 7));
        size_t pos = 0;
        int idx = 0;
        bool first = true;
        while (pos < ids.size()) {
            size_t comma = ids.find(',', pos);
            std::string id = ids.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
            if (!first) body += ',';
            first = false;
            if (!isFull && idx < 4) {
                body += "{\"ProductId\":\"" + id +
                        "\",\"DisplaySkuAvailabilities\":[{\"Availabilities\":[{\"Actions\":[\"Purchase\",\"Browse\"],\"OrderManagementData\":{\"Price\":{\"ListPrice\":19.9,\"MSRP\":39.9,\"CurrencyCode\":\"BRL\"}}}]}]}";
            } else if (isFull && idx < 2) {
                body += "{\"ProductId\":\"" + id +
                        "\",\"MarketProperties\":[{\"RelatedProducts\":[{\"RelationshipType\":\"Bundle\",\"RelatedProductId\":\"BUNDLE_1\"}]}]}";
            } else {
                body += "{\"ProductId\":\"" + id + "\"}";
            }
            ++idx;
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        body += "]}";
        r.body = std::move(body);
        return r;
    });

    std::map<std::string, xcloud::Price> got;
    std::string err;
    CHECK(xcloud::fetchPrices(batch, "BR", "pt-br", got, err));
    CHECK(got.size() == 6);
    net::setTestTransport({});

    std::vector<std::string> none;
    for (const auto& id : batch) {
        if (!got.count(id)) none.push_back(id);
    }
    CHECK(none.size() == 2);
    ui.pricesNone(none);
    ui.pricesNone({"NOT_IN_CATALOG_ID"});

    ui::GameTile probe;
    CHECK(ui.purchasableAt(3297, probe));
    CHECK(!ui.purchasableAt(3298, probe));  // exactly the 2 unavailable titles removed

    // Flat prices.json cache round-trip + TTL + market/language validation.
    const std::string priceFile = "/tmp/xc_test_prices_" + std::to_string(platform::currentProcessId()) + ".json";
    xc::fs::removeFile(priceFile);
    const int64_t now = 1700000000;
    std::map<std::string, app::CachedPriceEntry> cacheIn;
    cacheIn["P_PRICE_0"] = {19.9, 39.9, "BRL", now - 60};
    cacheIn["P_PRICE_1"] = {29.9, 59.9, "BRL", now - 10};
    cacheIn["P_EXPIRED"] = {9.9, 19.9, "BRL", now - (48 * 3600)};
    CHECK(app::writePricesCacheFile(priceFile, "BR", "pt-br", cacheIn));

    std::map<std::string, app::CachedPriceEntry> cacheOut;
    CHECK(!app::readPricesCacheFile(priceFile, "US", "en-us", now, cacheOut));
    CHECK(app::readPricesCacheFile(priceFile, "BR", "pt-br", now, cacheOut));
    CHECK(cacheOut.size() == 2);
    CHECK(cacheOut.count("P_PRICE_0") && cacheOut["P_PRICE_0"].cur == "BRL" && cacheOut["P_PRICE_0"].list == 19.9);
    CHECK(cacheOut.count("P_PRICE_1") && !cacheOut.count("P_EXPIRED"));
    xc::fs::removeFile(priceFile);
}

static void testSetCatalogStatePreservesFocusAndScroll() {
    ui::Fonts fonts;
    CHECK(fonts.load("assets/fonts"));
    ui::ImageCache images([] {});
    ui::AppUi ui(fonts, images);
    ui::Canvas canvas(1920, 1080);

    auto makeTile = [](const std::string& pid, const std::string& tid, const std::string& name, bool playable) {
        ui::GameTile t;
        t.productId = pid;
        t.titleId = tid;
        t.name = name;
        t.playable = playable;
        t.purchasable = !playable;
        return t;
    };

    ui::GameRow row0;
    row0.title = "Jump back in";
    row0.tiles = {makeTile("JB_0", "TID_JB0", "Jump 0", true), makeTile("JB_1", "TID_JB1", "Jump 1", true)};

    ui::GameRow row1;
    row1.title = "All games";
    for (int i = 0; i < 10; ++i) {
        row1.tiles.push_back(makeTile("GP_" + std::to_string(i), "TID_GP" + std::to_string(i),
                                      "Game Pass " + std::to_string(i), true));
    }

    std::vector<ui::GameTile> gpPool = row1.tiles;
    gpPool.push_back(makeTile("ALPHA_1", "TID_A1", "Alpha 1", true));
    gpPool.push_back(makeTile("ALPHA_2", "TID_A2", "Alpha 2", true));

    std::vector<ui::GameTile> owned;
    for (int i = 0; i < 5; ++i) {
        owned.push_back(makeTile("OWNED_" + std::to_string(i), "TID_OWNED_" + std::to_string(i),
                                 "Owned " + std::to_string(i), true));
    }
    std::vector<ui::GameTile> purchasable;
    for (int i = 0; i < 5; ++i) {
        purchasable.push_back(makeTile("PURCH_" + std::to_string(i), "TID_PURCH_" + std::to_string(i),
                                       "Purchasable " + std::to_string(i), false));
    }

    // 1. Initial empty-library Tab::Library starts on owned_[0] (oldSection == 0 guard, not purchasable_[0]).
    ui.setCatalogState({row0, row1}, owned, purchasable, true, true, gpPool, owned, false, 0, 0);
    ui.showHome();
    ui.showTab(ui::Tab::Library);
    CHECK(ui.tab() == ui::Tab::Library);
    CHECK(ui.focusDescription() == "My games tile 0 (row 0)");
    ui.handle(ui::NavInput{.accept = true});
    CHECK(ui.detailTile().productId == "OWNED_0");
    CHECK(!ui.detailTile().purchasable);

    // 2. Home (Tab::GamePass): preserve focusRow_ > 0, focusCol_ > 0, rowY_, and rowScroll_ across setCatalogState().
    ui.showHome();
    ui.showTab(ui::Tab::GamePass);
    CHECK(ui.tab() == ui::Tab::GamePass);
    ui.render(canvas, 1000);  // seed lastRender_

    // Move to row 1, col 8 (rowY_.target = 1.0f, rowScroll_[1].target = 8*264 - 1488 = 624.0f).
    ui.handle(ui::NavInput{.down = true});
    for (int i = 0; i < 8; ++i) ui.handle(ui::NavInput{.right = true});
    ui.render(canvas, 1100);
    ui.render(canvas, 1200);
    CHECK(ui.focusDescription() == "Game Pass row 1 card 8");

    // Background catalog refresh updates row1 and purchasable.
    ui::GameRow row1Refreshed = row1;
    row1Refreshed.tiles.push_back(makeTile("GP_10", "TID_GP10", "Game Pass 10", true));
    std::vector<ui::GameTile> purchasableRefreshed = purchasable;
    purchasableRefreshed.push_back(makeTile("PURCH_5", "TID_PURCH_5", "Purchasable 5", false));

    ui.setCatalogState({row0, row1Refreshed}, owned, purchasableRefreshed, true, true,
                       gpPool, owned, false, 0, 0);

    // Focus row & column stay on GP_8 immediately after refresh.
    CHECK(ui.focusDescription() == "Game Pass row 1 card 8");
    ui.handle(ui::NavInput{.accept = true});
    CHECK(ui.detailTile().productId == "GP_8");
    ui.showHome();

    // Pointer hit-testing before any render() verifies both rowY_.value (1.0f) and rowScroll_[1].value (624.0f)
    // survived setCatalogState(): at y=550, row 1 col 6 spans x=[1056,1296), whereas un-scrolled row 0/1 hits col 3.
    ui.onMouseMove(1100.0f, 550.0f);
    CHECK(ui.focusDescription() == "Game Pass row 1 card 6");

    // Move back to col 8 and insert a new row at index 0 -> focus follows "All games" to row 2 card 8.
    ui.handle(ui::NavInput{.right = true});
    ui.handle(ui::NavInput{.right = true});
    CHECK(ui.focusDescription() == "Game Pass row 1 card 8");
    ui::GameRow friendsRow;
    friendsRow.title = "Play with friends";
    friendsRow.tiles = {makeTile("FR_0", "TID_FR0", "Friend 0", true)};
    ui.setCatalogState({friendsRow, row0, row1Refreshed}, owned, purchasableRefreshed, true, true,
                       gpPool, owned, false, 0, 0);
    CHECK(ui.focusDescription() == "Game Pass row 2 card 8");
    ui.handle(ui::NavInput{.accept = true});
    CHECK(ui.detailTile().productId == "GP_8");
    ui.showHome();

    // 3. Tab::Library: preserve gridFocus_ inside owned_ (hiddenTiles_ empty; must not teleport into purchasable_).
    ui.showTab(ui::Tab::Library);
    ui.handle(ui::NavInput{.right = true});
    ui.handle(ui::NavInput{.right = true});
    CHECK(ui.tab() == ui::Tab::Library);
    CHECK(ui.focusDescription() == "My games tile 2 (row 0)");

    purchasableRefreshed.push_back(makeTile("PURCH_6", "TID_PURCH_6", "Purchasable 6", false));
    ui.setCatalogState({friendsRow, row0, row1Refreshed}, owned, purchasableRefreshed, true, true,
                       gpPool, owned, false, 0, 0);

    CHECK(ui.tab() == ui::Tab::Library);
    CHECK(ui.focusDescription() == "My games tile 2 (row 0)");
    ui.handle(ui::NavInput{.accept = true});
    CHECK(ui.detailTile().productId == "OWNED_2");
    CHECK(!ui.detailTile().purchasable);
    ui.showHome();

    // 4. Tab::Library: preserve gridFocus_ section & offset inside purchasable_ when owned_ grows.
    ui.handle(ui::NavInput{.r2 = true});
    CHECK(ui.focusDescription() == "My games tile 5 (row 1)");
    std::vector<ui::GameTile> ownedGrown = owned;
    ownedGrown.push_back(makeTile("OWNED_5", "TID_OWNED_5", "Owned 5", true));
    ui.setCatalogState({friendsRow, row0, row1Refreshed}, ownedGrown, purchasableRefreshed, true, true,
                       gpPool, ownedGrown, false, 0, 0);
    CHECK(ui.focusDescription() == "My games tile 6 (row 1)");
    ui.handle(ui::NavInput{.accept = true});
    CHECK(ui.detailTile().productId == "PURCH_0");
    CHECK(ui.detailTile().purchasable);
    ui.showHome();

    // 5. Active Search (searching_ == true): preserve searchResultFocus() by productId/titleId across setCatalogState().
    ui.showTab(ui::Tab::GamePass);
    ui.setSearchQuery("Alpha");
    ui.typeText("\n");
    ui.handle(ui::NavInput{.right = true});
    CHECK(!ui.isSearchOnKeys());
    CHECK(ui.searchResultFocus() == 1);
    auto beforeResults = ui.searchResults(10);
    CHECK(beforeResults.size() == 2);
    CHECK(beforeResults[1].first == "Alpha 2");

    std::vector<ui::GameTile> gpPoolRefreshed = gpPool;
    gpPoolRefreshed.push_back(makeTile("ALPHA_00", "TID_A00", "Alpha 00", true));
    ui.setCatalogState({friendsRow, row0, row1Refreshed}, ownedGrown, purchasableRefreshed, true, true,
                       gpPoolRefreshed, ownedGrown, false, 0, 0);
    auto afterResults = ui.searchResults(10);
    CHECK(afterResults.size() == 3);
    CHECK(ui.searchResultFocus() == 2);
    CHECK(afterResults[static_cast<size_t>(ui.searchResultFocus())].first == "Alpha 2");
}

static void testLoadCacheRejectsTrailingCommaInProducts() {
    const std::string cacheFile =
        "/tmp/xc_test_trailing_comma_" + std::to_string(platform::currentProcessId()) + ".json";
    xc::fs::removeFile(cacheFile);

    const std::string badJson =
        R"({"version":4,"market":"US","language":"en-US","products":{"9N0000000001":{"title":"Game One","xt":"T1"},},)"
        R"("owned":[{"p":"9N0000000001","t":"T1"}],"purchasable":[],"ownedTitles":["T1"],"ownedProducts":["9N0000000001"],"gamePass":[]})";
    CHECK(platform::writeFileAtomic(cacheFile, badJson));

    app::Library lib;
    lib.setCachePath(cacheFile);
    CHECK(!lib.loadCache(true));
    CHECK(lib.tile("9N0000000001", "T1").name.empty());
    CHECK(lib.owned().empty());

    const std::string emptyProductsJson =
        R"({"version":4,"market":"US","language":"en-US","products":{  },)"
        R"("owned":[],"purchasable":[],"ownedTitles":[],"ownedProducts":[],"gamePass":[]})";
    CHECK(platform::writeFileAtomic(cacheFile, emptyProductsJson));

    app::Library emptyLib;
    emptyLib.setCachePath(cacheFile);
    CHECK(emptyLib.loadCache(true));
    CHECK(emptyLib.owned().empty());

    xc::fs::removeFile(cacheFile);
}

static void testFetchFullPs4DirtyPublishFlushesOnPass2Failure() {
    const std::string cacheFile =
        "/tmp/xc_test_ps4_dirty_publish_" + std::to_string(platform::currentProcessId()) + ".json";
    xc::fs::removeFile(cacheFile);

    // 45 owned products => 3 fetchFull batches: [0..19], [20..39], [40..44].
    std::string productsJson = "{";
    std::string ownedJson = "[";
    std::string ownedTitlesJson = "[";
    std::string ownedProdsJson = "[";
    for (int i = 0; i < 45; ++i) {
        char idBuf[8], tidBuf[8], nameBuf[24];
        std::snprintf(idBuf, sizeof idBuf, "P%02d", i);
        std::snprintf(tidBuf, sizeof tidBuf, "T%02d", i);
        std::snprintf(nameBuf, sizeof nameBuf, "Game %02d", i);
        if (i > 0) {
            productsJson += ',';
            ownedJson += ',';
            ownedTitlesJson += ',';
            ownedProdsJson += ',';
        }
        productsJson += std::string("\"") + idBuf + "\":{\"title\":\"" + nameBuf + "\",\"xt\":\"" + tidBuf + "\"}";
        ownedJson += std::string("{\"p\":\"") + idBuf + "\",\"t\":\"" + tidBuf + "\"}";
        ownedTitlesJson += std::string("\"") + tidBuf + "\"";
        ownedProdsJson += std::string("\"") + idBuf + "\"";
    }
    productsJson += "}";
    ownedJson += "]";
    ownedTitlesJson += "]";
    ownedProdsJson += "]";

    const std::string cacheJson =
        std::string(R"({"version":4,"market":"US","language":"en-US","products":)") + productsJson +
        R"(,"owned":)" + ownedJson +
        R"(,"purchasable":[],"ownedTitles":)" + ownedTitlesJson +
        R"(,"ownedProducts":)" + ownedProdsJson +
        R"(,"gamePass":[]})";
    CHECK(platform::writeFileAtomic(cacheFile, cacheJson));

    app::Library lib;
    lib.setCachePath(cacheFile);
    CHECK(lib.loadCache(false));
    lib.setPs4ForTesting(true);

    const std::string longDesc(120, 'd');
    net::setTestTransport([&](const net::Request& req) -> net::Response {
        net::Response r;
        if (req.url.find("v3/products") == std::string::npos) {
            r.status = 404;
            return r;
        }
        // Fail batch 0 (P00..P19) in both Pass 1 and Pass 2 so later != empty and Pass 2 fails.
        if (req.body.find("\"P00\"") != std::string::npos) {
            r.status = 500;
            return r;
        }
        r.status = 200;
        auto parsed = json::parse(req.body);
        std::string body = "{\"Products\":{";
        bool first = true;
        if (parsed) {
            for (const auto& pidVal : (*parsed)["Products"].items()) {
                const std::string pid = pidVal.str();
                const int idx = std::atoi(pid.c_str() + 1);
                char tidBuf[8];
                std::snprintf(tidBuf, sizeof tidBuf, "T%02d", idx);
                if (!first) body += ',';
                first = false;
                body += "\"" + pid + "\":{\"XCloudTitleId\":\"" + tidBuf +
                        "\",\"ProductTitle\":\"Game " + pid.substr(1) +
                        "\",\"ProductDescription\":\"" + longDesc +
                        "\",\"Image_Hero\":{\"URL\":\"https://example.com/hero_" + pid + ".jpg\"}}";
            }
        }
        body += "}}";
        r.body = std::move(body);
        return r;
    });

    int changedCount = 0;
    bool sawP40HydratedOnLastChanged = false;
    std::atomic<bool> stop{false};
    lib.hydrate([&]() {
        ++changedCount;
        ui::GameTile t40 = lib.tile("P40", "T40");
        if (t40.description.size() >= 80 && t40.heroUrl == "https://example.com/hero_P40.jpg") {
            sawP40HydratedOnLastChanged = true;
        }
    }, &stop);

    // Batch 1 (batches==1) fires changed() #1; Batch 2 (batches==2, isLast==false) sets dirtyPublish;
    // Pass 2 fails on Batch 0, so dirtyPublish must flush changed() #2 at the end of fetchFull().
    CHECK(changedCount == 2);
    CHECK(sawP40HydratedOnLastChanged);
    CHECK(lib.incomplete());

    // On PS4, owned() strips cold details (description, ratingDescriptors) while tile() retains them.
    auto ps4Owned = lib.owned();
    CHECK(!ps4Owned.empty());
    bool checkedP40 = false;
    for (const auto& t : ps4Owned) {
        CHECK(t.description.empty());
        CHECK(t.ratingDescriptors.empty());
        if (t.productId == "P40") checkedP40 = true;
    }
    CHECK(checkedP40);
    lib.setPs4ForTesting(false);
    auto nonPs4Owned = lib.owned();
    bool sawP40Desc = false;
    for (const auto& t : nonPs4Owned) {
        if (t.productId == "P40" && t.description.size() >= 80) sawP40Desc = true;
    }
    CHECK(sawP40Desc);

    net::setTestTransport({});
    xc::fs::removeFile(cacheFile);
}

static void testIssue820CaseMismatchAndOwnedGamePassTitle() {
    // 1. normalizeProductId canonical uppercase for 12-char alphanumeric Store BigIds only
    CHECK(xcloud::normalizeProductId("c0n22p73qz60") == "C0N22P73QZ60");
    CHECK(xcloud::normalizeProductId("C0N22P73QZ60") == "C0N22P73QZ60");
    CHECK(xcloud::normalizeProductId("bt5p2x999vh2") == "BT5P2X999VH2");
    CHECK(xcloud::normalizeProductId("") == "");
    CHECK(xcloud::normalizeProductId("P1") == "P1");
    CHECK(xcloud::normalizeProductId("PROD_OWNED1") == "PROD_OWNED1");
    CHECK(xcloud::normalizeProductId("test_game_01") == "test_game_01");

    const std::string testDir =
        "/tmp/xc_test_issue820_" + std::to_string(platform::currentProcessId());
    xc::fs::removeTree(testDir);
    xc::fs::makeDirs(testDir);
    const std::string cacheFile = testDir + "/library_cache.json";

    // 2. Cache migration + blank placeholder guard:
    // Simulate a legacy cache containing BOTH uppercase "C0N22P73QZ60" (resolved)
    // and lowercase "c0n22p73qz60" (blank placeholder from old syncDelta) in Game Pass.
    const std::string legacyCache = R"({
        "version": 4,
        "market": "MA",
        "language": "en-US",
        "freeTierSession": 0,
        "gamePassMember": false,
        "cloudTitles": {"c0n22p73qz60": "DEADBYDEADLIGHT", "C0N22P73QZ60": "DEADBYDEADLIGHT"},
        "products": {
            "C0N22P73QZ60": {
                "xt": "DEADBYDEADLIGHT",
                "xbox": "123456",
                "title": "Dead by Daylight",
                "tile": "https://example.com/dbd_tile.jpg",
                "hero": "https://example.com/dbd_hero.jpg",
                "d": true,
                "plan": 3
            },
            "c0n22p73qz60": {
                "xt": "",
                "title": ""
            }
        },
        "owned": [{"p": "c0n22p73qz60", "t": "DEADBYDEADLIGHT"}],
        "ownedTitles": ["DEADBYDEADLIGHT"],
        "ownedProducts": ["c0n22p73qz60"],
        "gamePass": ["C0N22P73QZ60"],
        "purchasable": [],
        "layout": [
            {"title": "All games", "badges": true, "isGrid": true, "recent": false,
             "siglId": "af206485-e87d-4624-9007-cb7f6d0cc42e",
             "items": [{"p": "C0N22P73QZ60", "t": "DEADBYDEADLIGHT"}]}
        ]
    })";
    CHECK(platform::writeFileAtomic(cacheFile, legacyCache));

    app::Library lib;
    lib.setCachePath(cacheFile);
    lib.setSubscription("");  // Free account (no Game Pass)
    CHECK(lib.loadCache(true));
    auto cachedOwned = lib.owned();
    CHECK(cachedOwned.size() == 1);
    CHECK(cachedOwned[0].productId == "C0N22P73QZ60");
    CHECK(cachedOwned[0].name == "Dead by Daylight");
    CHECK(cachedOwned[0].playable);

    // Open Dead by Daylight Details page before syncDelta runs
    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi appUi(fonts, images);
    appUi.setSubscription("");
    appUi.setCatalogState(lib.rows(), lib.owned(), lib.purchasable(), lib.ownedKnown(),
                          lib.gamePassMember(), lib.gamePassSearchPool(), lib.librarySearchPool(),
                          false, 0, 0);
    appUi.showDetails(cachedOwned[0]);
    CHECK(appUi.isEffectivePlayable(appUi.detailTile()));

    // 3. syncDelta with lowercase /v2/titles ("c0n22p73qz60", BYOG) + uppercase Game Pass catalog
    std::string userProgramsJson = R"(["BYOG"])";
    bool includeCodHq = false;
    net::setTestTransport([&](const net::Request& req) -> net::Response {
        net::Response r;
        r.status = 200;
        if (req.url.find("/v2/titles") != std::string::npos) {
            r.body = std::string(R"({"results":[)") +
                     R"({"titleId":"DEADBYDEADLIGHT","details":{"productId":"c0n22p73qz60","alternateProductIds":["c0n22p73qz60"],"hasEntitlement":true,"isFreeInStore":false,"userPrograms":)" +
                     userProgramsJson + R"(}})";
            if (includeCodHq) {
                r.body += R"(,{"titleId":"CALLOFDUTYHQ","details":{"productId":"9n201kqxs5bm","hasEntitlement":true,"isFreeInStore":false,"userPrograms":["CALLISTO"]}})";
            }
            r.body += R"(]})";
            return r;
        }
        if (req.url.find("/sigls/v2") != std::string::npos) {
            r.body = R"([{"siglId":"list","title":"All games"},{"id":"C0N22P73QZ60"},{"id":"9N201KQXS5BM"}])";
            return r;
        }
        if (req.url.find("/v3/products") != std::string::npos) {
            r.body = R"({"Products":{
                "C0N22P73QZ60":{"XCloudTitleId":"DEADBYDEADLIGHT","ProductTitle":"Dead by Daylight","Image_Tile":{"URL":"https://example.com/dbd_tile.jpg"},"PassMetadataByPassProductId":{"CFQ7TTC0K5DJ":{}}},
                "9N201KQXS5BM":{"XCloudTitleId":"CALLOFDUTYHQ","ProductTitle":"Call of Duty®"}
            }})";
            return r;
        }
        r.status = 404;
        return r;
    });

    xcloud::GssvClient gssv;
    std::string err;
    lib.syncDelta(gssv, [] {}, err, "en-US", "MA");

    // BYOG must not mark free account as Game Pass member
    CHECK(!lib.gamePassMember());

    // Dead by Daylight must stay in owned() with resolved title, normalized BigId, playable=true
    auto ownedAfterByog = lib.owned();
    bool foundDbd = false;
    for (const auto& t : ownedAfterByog) {
        if (t.productId == "C0N22P73QZ60" && t.titleId == "DEADBYDEADLIGHT") {
            foundDbd = true;
            CHECK(t.name == "Dead by Daylight");
            CHECK(t.playable);
            CHECK(!t.purchasable);
        }
    }
    CHECK(foundDbd);

    // Now also include CALLOFDUTYHQ with CALLISTO on the same free account:
    // DEADBYDEADLIGHT stays owned, while CALLOFDUTYHQ via CALLISTO must NOT enter owned().
    includeCodHq = true;
    lib.syncDelta(gssv, [] {}, err, "en-US", "MA");
    bool foundCodHq = false;
    for (const auto& t : lib.owned()) {
        if (t.titleId == "CALLOFDUTYHQ") foundCodHq = true;
    }
    CHECK(!foundCodHq);  // CALLOFDUTYHQ via CALLISTO must NOT enter owned()

    // AppUi catalog publish while Details is open keeps Play button active
    appUi.setCatalogState(lib.rows(), lib.owned(), lib.purchasable(), lib.ownedKnown(),
                          lib.gamePassMember(), lib.gamePassSearchPool(), lib.librarySearchPool(),
                          false, 0, 0);
    CHECK(appUi.detailTile().productId == "C0N22P73QZ60");
    CHECK(appUi.detailTile().playable);
    CHECK(!appUi.detailTile().purchasable);
    CHECK(appUi.isEffectivePlayable(appUi.detailTile()));

    // CALLOFDUTYHQ still playable via entitlement, but !isAcquired
    const auto mw4 = lib.tile("9NCPSQQD1Z66", "CALLOFDUTYHQ");
    CHECK(mw4.playable);
    CHECK(appUi.isEffectivePlayable(mw4));
    CHECK(!appUi.isAcquired(mw4));

    // 4. Variant: /v2/titles includes ["CALLISTO","BYOG"] on free account with hasEntitlement=true -> still retained!
    userProgramsJson = R"(["CALLISTO","BYOG"])";
    lib.syncDelta(gssv, [] {}, err, "en-US", "MA");
    bool foundDbdCallisto = false;
    bool foundCodHqCallisto = false;
    for (const auto& t : lib.owned()) {
        if (t.productId == "C0N22P73QZ60" && t.name == "Dead by Daylight") foundDbdCallisto = true;
        if (t.titleId == "CALLOFDUTYHQ") foundCodHqCallisto = true;
    }
    CHECK(foundDbdCallisto);
    CHECK(!foundCodHqCallisto);

    // 5. Library::tile() blank-placeholder fallback via xcloudTitleId sibling
    {
        const std::string fallbackCache = testDir + "/fallback_cache.json";
        const std::string fallbackJson = R"({
            "version": 4,
            "market": "US",
            "language": "en-US",
            "cloudTitles": {"c0n22p73qz60": "DEADBYDEADLIGHT", "9P_DBD_SIBLING": "DEADBYDEADLIGHT"},
            "products": {
                "C0N22P73QZ60": {"xt": "DEADBYDEADLIGHT", "title": ""},
                "9P_DBD_SIBLING": {"xt": "DEADBYDEADLIGHT", "title": "Dead by Daylight", "tile": "https://example.com/dbd.jpg"}
            },
            "owned": [{"p": "c0n22p73qz60", "t": "DEADBYDEADLIGHT"}],
            "ownedTitles": ["DEADBYDEADLIGHT"],
            "ownedProducts": ["c0n22p73qz60"],
            "gamePass": []
        })";
        CHECK(platform::writeFileAtomic(fallbackCache, fallbackJson));
        app::Library fbLib;
        fbLib.setCachePath(fallbackCache);
        CHECK(fbLib.loadCache(false));
        auto fbOwned = fbLib.owned();
        CHECK(fbOwned.size() == 1);
        CHECK(fbOwned[0].productId == "C0N22P73QZ60");
        CHECK(fbOwned[0].name == "Dead by Daylight");
    }

    net::setTestTransport({});
    xc::fs::removeTree(testDir);
}

static void testGfnClientCatalogAndTile() {
    using namespace xc::gfn;
    using namespace xc::provider;

    CHECK(app::gfnMaxBitrateBps(-1) == 75000000u);
    CHECK(app::gfnMaxBitrateBps(100) == 75000000u);
    CHECK(app::gfnMaxBitrateBps(0) == 40000000u);
    CHECK(app::gfnMaxBitrateBps(0, 13000000u) == 13000000u);
    CHECK(app::gfnMaxBitrateBps(0, 60000000u) == 40000000u);
    CHECK(app::gfnMaxBitrateBps(25) == 25000000u);
    CHECK(app::gfnMaxBitrateBps(80) == 75000000u);

    // 1. Canonical ID helpers & isolation
    CHECK(canonicalProductId("101234567") == "gfn:101234567");
    CHECK(canonicalProductId("gfn:101234567") == "gfn:101234567");
    CHECK(canonicalProductId("").empty());
    CHECK(stripProductIdPrefix("gfn:101234567") == "101234567");
    CHECK(stripProductIdPrefix("9NBLGGH4R315") == "9NBLGGH4R315");
    CHECK(isGfnProductId("gfn:101234567"));
    CHECK(!isGfnProductId("9NBLGGH4R315"));

    // 2. parseCatalogPage: error paths and multi-format payload parsing
    {
        std::vector<GfnGame> games;
        bool hasNext = false;
        std::string cursor, err;
        CHECK(!GfnClient::parseCatalogPage("not-json", games, hasNext, cursor, err));
        CHECK(!GfnClient::parseCatalogPage(R"({"errors":[{"message":"bad query"}]})", games, hasNext, cursor, err));
        CHECK(err.find("bad query") != std::string::npos);

        const std::string pageJson = R"({
            "data": {
                "apps": {
                    "pageInfo": {"hasNextPage": true, "endCursor": "cur_1"},
                    "items": [
                        {
                            "id": "1001",
                            "title": "Fortnite",
                            "sortName": "Fortnite",
                            "publisherName": "Epic Games",
                            "description": "Battle Royale",
                            "genres": ["Action", "Shooter"],
                            "images": {"GAME_BOX_ART": "//img.test/fn_box.jpg", "HERO_IMAGE": "https://img.test/fn_hero.jpg"},
                            "gfn": {"playType": "FREE_TO_PLAY", "catalogType": "F2P", "library": {"status": "NONE", "selected": false}},
                            "variants": [
                                {"id": "5001", "appStore": "EPIC", "osType": "WINDOWS", "supportedControls": ["GAMEPAD", "KEYBOARD_MOUSE"]}
                            ]
                        },
                        {
                            "id": "1002",
                            "title": "Cyberpunk 2077",
                            "publisherName": "CD PROJEKT RED",
                            "genres": ["RPG"],
                            "images": [{"imageType": "KEY_ART", "url": "https://img.test/cp_key.jpg"}],
                            "gfn": {"playType": "PURCHASE", "library": {"status": "NONE", "selected": false}},
                            "variants": [
                                {"id": "6001", "appStore": "STEAM", "supportedControls": ["GAMEPAD"], "gfn": {"library": {"status": "OWNED", "selected": true}}},
                                {"id": "6002", "appStore": "EPIC", "supportedControls": ["KEYBOARD_MOUSE"], "gfn": {"library": {"status": "NONE", "selected": false}}}
                            ]
                        },
                        {
                            "id": "1003",
                            "title": "Alan Wake 2",
                            "genres": ["Horror"],
                            "gfn": {"playType": "PURCHASE", "library": {"status": "NONE", "selected": false}},
                            "variants": [
                                {"id": "7001", "appStore": "EPIC", "supportedControls": ["GAMEPAD"]}
                            ]
                        }
                    ]
                }
            }
        })";
        CHECK(GfnClient::parseCatalogPage(pageJson, games, hasNext, cursor, err));
        CHECK(hasNext && cursor == "cur_1");
        CHECK(games.size() == 3);
        CHECK(games[0].cmsId == "1001" && games[0].freeToPlay && !games[0].owned);
        CHECK(games[0].boxArtUrl == "https://img.test/fn_box.jpg");
        CHECK(games[0].mouseKeyboard);
        CHECK(games[1].cmsId == "1002" && games[1].owned && !games[1].freeToPlay);
        CHECK(games[2].cmsId == "1003" && !games[2].owned && !games[2].freeToPlay);

        // storeFilter matching and toGameTile mapping across tiers
        CHECK(matchesStoreFilter(games[1], ""));
        CHECK(matchesStoreFilter(games[1], "all"));
        CHECK(matchesStoreFilter(games[1], "steam"));
        CHECK(matchesStoreFilter(games[1], "epic"));
        CHECK(matchesStoreFilter(games[1], "gog,epic"));
        CHECK(!matchesStoreFilter(games[1], "gog,ubisoft"));
        CHECK(!matchesStoreFilter(games[1], "ubisoft"));
        const auto savedGenreLang = ui::language();
        ui::setLanguage(ui::Language::English);
        CHECK(ui::localizeGenre("FIRST_PERSON_SHOOTER") == "First-Person Shooter");
        ui::setLanguage(ui::Language::PortugueseBR);
        CHECK(ui::localizeGenre("FIRST_PERSON_SHOOTER") == "Tiro em primeira pessoa");
        CHECK(ui::localizeGenre("CUSTOM_NEW_GENRE") == "Custom New Genre");
        ui::setLanguage(savedGenreLang);

        const ui::GameTile f2pFree = toGameTile(games[0], policyForTier(GfnTier::Free));
        CHECK(f2pFree.productId == "gfn:1001");
        CHECK(f2pFree.provider == ProviderKind::GeForceNow);
        CHECK(f2pFree.providerGameId == "1001");
        CHECK(f2pFree.titleId == "5001");
        CHECK(f2pFree.freeToPlay && f2pFree.freeInStore && f2pFree.playable && !f2pFree.purchasable);
        CHECK(f2pFree.sessionLimitSeconds == 3600);

        const ui::GameTile ownedPriority = toGameTile(games[1], policyForTier(GfnTier::Priority), "epic");
        CHECK(ownedPriority.titleId == "6002");  // Epic variant selected by storeFilter
        CHECK(ownedPriority.storePlatform == "EPIC");
        // P1: non-F2P unsynced PC-store variants remain launchable on GFN while flagged purchasable
        CHECK(ownedPriority.playable && ownedPriority.purchasable);
        const ui::GameTile ownedSteam = toGameTile(games[1], policyForTier(GfnTier::Priority), "steam");
        CHECK(ownedSteam.playable && !ownedSteam.purchasable);
        CHECK(app::gfnAccountLinked(ownedSteam));
        CHECK(!app::gfnAccountLinked(ownedPriority));
        CHECK(!app::gfnAccountLinked(f2pFree));
        auto switched = ownedSteam;
        switched.titleId = ownedPriority.titleId;
        CHECK(!app::gfnAccountLinked(switched));
        auto withoutVariants = ownedSteam;
        withoutVariants.storeVariants.clear();
        CHECK(app::gfnAccountLinked(withoutVariants));
        withoutVariants.freeToPlay = true;
        CHECK(!app::gfnAccountLinked(withoutVariants));
        CHECK(ownedPriority.sessionLimitSeconds == 21600);

        const ui::GameTile catOnlyUlt = toGameTile(games[2], policyForTier(GfnTier::Ultimate));
        CHECK(catOnlyUlt.playable && catOnlyUlt.purchasable);
        CHECK(catOnlyUlt.sessionLimitSeconds == 28800);

        GfnGame unlaunchable;
        unlaunchable.title = "No ID";
        CHECK(!toGameTile(unlaunchable, policyForTier(GfnTier::Free)).playable);
    }

    // 3. GfnClient::fetchCatalog paginated GraphQL + GFNJWT header + cancel
    {
        struct TransportGuard {
            ~TransportGuard() { net::setTestTransport({}); }
        } guard;

        auth::GfnEndpoints ep;
        ep.catalogGraphql = "https://gfn.test/graphql";
        GfnClient client(ep);

        int infoCalls = 0;
        int pageCalls = 0;
        std::vector<std::string> seenAfter;
        std::string seenBearer;
        std::string seenVpc;
        std::string seenLang;

        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            if (req.url == ep.cloudMatchBase + "/v2/serverInfo") {
                ++infoCalls;
                r.status = 200;
                r.body = R"({"requestStatus":{"serverId":"NP-SAO-01","statusCode":1},
                    "metaData":[{"key":"gfn-regions","value":"LATAM South, LATAM North"}]})";
                return r;
            }
            if (req.url != ep.catalogGraphql || req.method != "POST") {
                r.status = 404;
                return r;
            }
            for (const auto& h : req.headers) {
                if (h.first == "Authorization") seenBearer = h.second;
            }
            auto body = json::parse(req.body);
            if ((*body)["query"].str().find("panels(") != std::string::npos) {
                r.status = 200;
                r.body = R"({"data":{"panels":[]}})";
                return r;
            }
            if ((*body)["query"].str().find("AppFilterFields") != std::string::npos) {
                const auto& vars = (*body)["variables"];
                CHECK(vars["cursor"].isString());
                CHECK(vars["filters"]["variants"]["gfn"]["library"]["status"]["notEquals"].str() == "NOT_OWNED");
                r.status = 200;
                r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[]}}})";
                return r;
            }
            const auto& vars = (*body)["variables"];
            seenVpc = vars["vpcId"].str();
            seenLang = vars["language"].str();
            seenAfter.push_back(vars["after"].str());

            ++pageCalls;
            r.status = 200;
            if (pageCalls == 1) {
                r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"cursor-p2"},"items":[
                    {"id":"1001","title":"Fortnite","gfn":{"playType":"READY_TO_PLAY"},"variants":[{"id":"5001","appStore":"EPIC","paymentModels":[{"__typename":"FreeToPlayPaymentModel"}]}]},
                    {"id":"1002","title":"Owned Game","gfn":{"library":{"status":"OWNED"}},"variants":[{"id":"6001","appStore":"STEAM"}]}
                ]}}})";
            } else {
                r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[
                    {"id":"1002","title":"Duplicate Should Dedupe","gfn":{"library":{"status":"OWNED"}},"variants":[{"id":"6001","appStore":"STEAM"}]},
                    {"id":"1003","title":"Purchasable Game","gfn":{"playType":"PURCHASE"},"variants":[{"id":"7001","appStore":"EPIC"}]}
                ]}}})";
            }
            return r;
        });

        std::vector<GfnGame> out;
        std::string err;
        CHECK(client.fetchCatalog("gfn-tok-123", "", "en-US", out, err, nullptr, 50));
        CHECK(infoCalls == 1);
        CHECK(pageCalls == 2);
        CHECK(seenBearer == "GFNJWT gfn-tok-123");
        CHECK(seenVpc == "NP-SAO-01");
        std::vector<std::string> regions;
        std::string server;
        CHECK(client.resolveRegion("gfn-tok-123", server, err, &regions));
        CHECK(server == "NP-SAO-01");
        CHECK((regions == std::vector<std::string>{"LATAM South", "LATAM North"}));
        CHECK(seenLang == "en_US");
        CHECK(seenAfter == (std::vector<std::string>{"", "cursor-p2"}));
        CHECK(out.size() == 3);
        CHECK(out[0].cmsId == "1001" && out[1].cmsId == "1002" && out[2].cmsId == "1003");
        CHECK(out[0].freeToPlay && toGameTile(out[0], policyForTier(GfnTier::Free)).playable);

        std::atomic<bool> cancel{true};
        CHECK(!client.fetchCatalog("gfn-tok-123", "NP-SAO-01", "en-US", out, err, &cancel));
    }

    // DNS fallback for Digevo (prod.DIG -> latam-west.dig / latam-north.dig) and discontinued partners (prod.zai -> cloudmatchbeta)
    {
        auth::GfnEndpoints digEp;
        digEp.cloudMatchBase = "https://prod.DIG.geforcenow.nvidiagrid.net";
        GfnClient digClient(digEp);
        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.url);
            net::Response r;
            if (req.url == "https://prod.DIG.geforcenow.nvidiagrid.net/v2/serverInfo") {
                r.status = 0;
                r.error = "DNS lookup failed for prod.DIG.geforcenow.nvidiagrid.net (0x804101e9)";
                return r;
            }
            if (req.url == "https://latam-west.dig.geforcenow.nvidiagrid.net/v2/serverInfo") {
                r.status = 200;
                r.body = R"({"requestStatus":{"statusCode":1,"serverId":"NPA-DIG-SCL-01"},"metaData":[{"key":"local-region","value":"LATAM West"},{"key":"gfn-regions","value":"LATAM West"}]})";
                return r;
            }
            r.status = 404;
            return r;
        });
        std::string server, err, resolvedBase;
        std::vector<std::string> regions;
        CHECK(digClient.resolveRegion("gfn-tok", server, err, &regions, &resolvedBase));
        CHECK(server == "NPA-DIG-SCL-01");
        CHECK((regions == std::vector<std::string>{"LATAM West"}));
        CHECK(resolvedBase == "https://latam-west.dig.geforcenow.nvidiagrid.net");
        CHECK(hitUrls.size() == 2);

        // Second fallback (latam-north.dig) + local-region fallback when gfn-regions is omitted
        hitUrls.clear();
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.url);
            net::Response r;
            if (req.url == "https://latam-north.dig.geforcenow.nvidiagrid.net/v2/serverInfo") {
                r.status = 200;
                r.body = R"({"requestStatus":{"statusCode":1,"serverId":"NPA-DIG-BOG-01"},"metaData":[{"key":"local-region","value":"LATAM North"}]})";
                return r;
            }
            r.status = 0;
            r.error = "DNS lookup failed";
            return r;
        });
        server.clear();
        regions.clear();
        resolvedBase.clear();
        CHECK(digClient.resolveRegion("gfn-tok", server, err, &regions, &resolvedBase));
        CHECK(server == "NPA-DIG-BOG-01");
        CHECK((regions == std::vector<std::string>{"LATAM North"}));
        CHECK(resolvedBase == "https://latam-north.dig.geforcenow.nvidiagrid.net");
        CHECK(hitUrls.size() == 3);

        // Discontinued Zain host recovers via prod.cloudmatchbeta.nvidiagrid.net
        auth::GfnEndpoints zaiEp;
        zaiEp.cloudMatchBase = "https://prod.zai.geforcenow.nvidiagrid.net";
        GfnClient zaiClient(zaiEp);
        hitUrls.clear();
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.url);
            net::Response r;
            if (req.url == "https://prod.zai.geforcenow.nvidiagrid.net/v2/serverInfo") {
                r.status = 0;
                r.error = "DNS lookup failed for prod.zai.geforcenow.nvidiagrid.net (0x804101e6)";
                return r;
            }
            if (req.url == "https://prod.cloudmatchbeta.nvidiagrid.net/v2/serverInfo") {
                r.status = 200;
                r.body = R"({"requestStatus":{"statusCode":1,"serverId":"NP-FRK-05"},"metaData":[{"key":"gfn-regions","value":"EU Central, EU Southeast"}]})";
                return r;
            }
            r.status = 404;
            return r;
        });
        server.clear();
        regions.clear();
        resolvedBase.clear();
        CHECK(zaiClient.resolveRegion("gfn-tok", server, err, &regions, &resolvedBase));
        CHECK(server == "NP-FRK-05");
        CHECK((regions == std::vector<std::string>{"EU Central", "EU Southeast"}));
        CHECK(resolvedBase == "https://prod.cloudmatchbeta.nvidiagrid.net");
        CHECK(hitUrls.size() == 2);

        // HTTP 401 auth error must NOT silently fall back to another host
        hitUrls.clear();
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.url);
            net::Response r;
            r.status = 401;
            return r;
        });
        server.clear();
        CHECK(!digClient.resolveRegion("gfn-tok", server, err, &regions, &resolvedBase));
        CHECK(hitUrls.size() == 1);

        // Regression: PS4 clamps pageSize=100; pagination limit MUST scale beyond 50 pages so 6,505+ games
        // (66 pages at pageSize=100) never fail with "GFN catalog pagination limit reached".
        auth::GfnEndpoints pageEp;
        pageEp.catalogGraphql = "https://gfn.test/graphql";
        pageEp.catalogGraphqlFallback = pageEp.catalogGraphql;
        GfnClient pageClient(pageEp);
        int gqlCalls = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url == "https://gfn.test/graphql") {
                if (req.body.find("panels(") != std::string::npos) {
                    r.body = R"({"data":{"panels":[]}})";
                    return r;
                }
                if (req.body.find("AppFilterFields") != std::string::npos) {
                    r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[]}}})";
                    return r;
                }
                ++gqlCalls;
                const bool more = (gqlCalls < 66);
                r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":)" + std::string(more ? "true" : "false") +
                         R"(,"endCursor":"c)" + std::to_string(gqlCalls) +
                         R"("},"items":[{"id":")" + std::to_string(500000 + gqlCalls) +
                         R"(","title":"Page Game )" + std::to_string(gqlCalls) +
                         R"(","variants":[{"id":")" + std::to_string(600000 + gqlCalls) +
                         R"(","appStore":"STEAM"}]}]}}})";
                return r;
            }
            r.status = 404;
            return r;
        });
        std::vector<GfnGame> pagedOut;
        err.clear();
        CHECK(pageClient.fetchCatalog("gfn-tok", "NP-SAO-01", "en-US", pagedOut, err, nullptr, 100));
        CHECK(gqlCalls == 66);
        CHECK(pagedOut.size() == 66);
    }
}

static void testGfnCatalogAndCache() {
    using namespace xc::gfn;
    using namespace xc::provider;

    struct TransportGuard {
        ~TransportGuard() { net::setTestTransport({}); }
    } guard;

    const std::string dir = "/tmp/xcloud-gfn-catalog-test-" + std::to_string(platform::currentProcessId());
    struct DirGuard {
        std::string path;
        ~DirGuard() { xc::fs::removeTree(path); }
    } dirGuard{dir};
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);

    auth::GfnEndpoints ep;
    ep.catalogGraphql = "https://gfn.test/graphql";
    GfnClient client(ep);

    net::setTestTransport([&](const net::Request&) {
        net::Response r;
        r.status = 200;
        r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[
            {"id":"101","title":"Apex Legends","genres":["Action","Shooter"],"gfn":{"playType":"FREE_TO_PLAY"},"variants":[{"id":"1101","appStore":"STEAM"}]},
            {"id":"102","title":"Witcher 3","genres":["RPG"],"gfn":{"library":{"status":"OWNED"}},"variants":[{"id":"1102","appStore":"STEAM"}]},
            {"id":"103","title":"Alan Wake 2","genres":["Horror"],"gfn":{"playType":"PURCHASE"},"variants":[{"id":"1103","appStore":"EPIC"}]}
        ]}}})";
        return r;
    });

    const std::string cacheFile = dir + "/gfn_library.json";
    {
        GfnCatalog cat;
        cat.setCachePath(cacheFile);
        cat.setTier(GfnTier::Free);
        cat.setFavorites({"gfn:102"});
        std::string err;
        CHECK(cat.load(client, "tok", "NP-US-1", "en-US", err));
        CHECK(cat.loaded() && cat.size() == 3);
        CHECK(fs::exists(cacheFile));

        cat.recordRecent("gfn:101");
        CHECK(cat.recent() == (std::vector<std::string>{"gfn:101"}));

        const auto rows = cat.rows();
        auto hasRow = [&](const std::string& title) {
            return std::any_of(rows.begin(), rows.end(), [&](const ui::GameRow& r) { return r.title == title; });
        };
        CHECK(hasRow("Favorites"));
        CHECK(hasRow("Recently Played"));
        CHECK(hasRow("GeForce NOW • Free to Play"));
        CHECK(hasRow("GeForce NOW • Popular"));
        CHECK(hasRow("Action"));

        const auto owned = cat.owned();
        CHECK(owned.size() == 1 && owned[0].productId == "gfn:102" && owned[0].playable);
        const auto purch = cat.purchasable();
        CHECK(purch.size() == 1 && purch[0].productId == "gfn:103" && purch[0].playable && purch[0].purchasable);
        const auto pool = cat.searchPool();
        CHECK(pool.size() == 3);
        CHECK(cat.tile("gfn:101").sessionLimitSeconds == 3600);

        cat.setTier(GfnTier::Ultimate);
        CHECK(cat.tile("gfn:101").sessionLimitSeconds == 28800);
        cat.setTier(GfnTier::Free);

        cat.setStoreFilter("steam");
        CHECK(cat.searchPool().size() == 2);
        CHECK(cat.purchasable().empty());  // Alan Wake 2 is Epic-only
        cat.setStoreFilter("");
        CHECK(cat.saveCache());
    }

    // Isolated offline loadCache() into fresh GfnCatalog
    {
        net::setTestTransport([](const net::Request&) {
            net::Response r;
            r.status = 500;
            return r;
        });
        GfnCatalog restored;
        restored.setCachePath(cacheFile);
        CHECK(restored.loadCache());
        CHECK(restored.loaded() && restored.size() == 3);
        CHECK(restored.recent() == (std::vector<std::string>{"gfn:101"}));
        CHECK(restored.tierPolicy().tier == GfnTier::Free);
        CHECK(restored.tierPolicy().maxSessionSeconds == 3600);
        CHECK(restored.owned().size() == 1 && restored.owned()[0].productId == "gfn:102");
    }

    // PS4 large-catalog (6,505 games) memory cap, cold-detail stripping, streaming saveCache & incremental loadCache
    {
        const std::string bigCacheFile = dir + "/gfn_ps4_6505.json";
        static constexpr const char* kGenres[] = {
            "ACTION", "ADVENTURE", "ROLE_PLAYING", "STRATEGY", "INDIE", "SIMULATION",
            "SHOOTER", "SPORTS", "RACING", "PUZZLE", "HORROR", "CASUAL", "SURVIVAL", "PLATFORMER"
        };
        std::vector<GfnGame> bigGames;
        bigGames.reserve(6505);
        const std::string longDesc(320, 'D');
        for (int i = 0; i < 6505; ++i) {
            GfnGame g;
            g.cmsId = std::to_string(100000 + i);
            g.appId = std::to_string(200000 + i);
            g.title = "GFN Stress Game " + std::to_string(i);
            g.sortName = g.title;
            g.publisherName = "Publisher " + std::to_string(i % 20);
            g.description = longDesc;
            g.genres = {
                kGenres[static_cast<size_t>(i % 14)],
                kGenres[static_cast<size_t>((i + 3) % 14)],
                kGenres[static_cast<size_t>((i + 7) % 14)],
                kGenres[static_cast<size_t>((i + 11) % 14)]
            };
            g.boxArtUrl = "https://img.test/box/" + g.cmsId + ".jpg";
            g.heroUrl = "https://img.test/hero/" + g.cmsId + ".jpg";
            g.keyArtUrl = "https://img.test/key/" + g.cmsId + ".jpg";
            g.tvBannerUrl = "https://img.test/tv/" + g.cmsId + ".jpg";
            g.storePlatform = "STEAM";
            g.freeToPlay = (i < 300);
            g.owned = (i >= 300 && i < 320);
            g.mouseKeyboard = (i % 2 == 0);
            GfnVariant v;
            v.appId = g.appId;
            v.appStore = "STEAM";
            v.owned = g.owned;
            v.freeToPlay = g.freeToPlay;
            v.supportedControls = {"GAMEPAD", "KEYBOARD_MOUSE"};
            g.variants.push_back(std::move(v));
            bigGames.push_back(std::move(g));
        }

        GfnCatalog ps4Cat;
        ps4Cat.setPs4ForTest(1);
        ps4Cat.setCachePath(bigCacheFile);
        ps4Cat.setGames(std::move(bigGames));
        CHECK(ps4Cat.saveCache());

        GfnCatalog restoredPs4;
        restoredPs4.setPs4ForTest(1);
        restoredPs4.setCachePath(bigCacheFile);
        CHECK(restoredPs4.loadCache());
        CHECK(restoredPs4.size() == 6505);
        // Compact PS4 load preserves mouseKeyboard & descriptions in GfnGame (for on-demand Details)
        // while dropping redundant keyArtUrl/tvBannerUrl/supportedControls.
        const GfnGame* sample = restoredPs4.findGame("gfn:100000");
        CHECK(sample != nullptr);
        CHECK(sample->mouseKeyboard);
        CHECK(sample->description.size() == 320);
        CHECK(sample->keyArtUrl.empty() && sample->tvBannerUrl.empty());
        CHECK(!sample->variants.empty() && sample->variants[0].supportedControls.empty());

        // PS4 rows() caps shelves to <= 60 tiles per row & <= 10 genre rows (preventing 25,000-tile OOM)
        const auto ps4Rows = restoredPs4.rows();
        size_t totalRowTiles = 0;
        for (const auto& r : ps4Rows) {
            CHECK(r.tiles.size() <= 60);
            totalRowTiles += r.tiles.size();
            for (const auto& t : r.tiles) {
                CHECK(t.description.empty());  // cold descriptions stripped on PS4
            }
        }
        CHECK(ps4Rows.size() <= 12);  // F2P + Popular + up to 10 genre rows
        CHECK(totalRowTiles <= 720);

        const auto ps4Owned = restoredPs4.owned();
        CHECK(ps4Owned.size() == 20);
        CHECK(ps4Owned[0].description.empty());

        const auto ps4Purch = restoredPs4.purchasable();
        CHECK(ps4Purch.size() == 6505 - 320);
        CHECK(ps4Purch[0].description.empty());

        const auto ps4Pool = restoredPs4.searchPool();
        CHECK(ps4Pool.size() == 6505);
        CHECK(ps4Pool[0].description.empty());
    }
}

static void testCatalogComposer() {
    using namespace xc::app;
    using namespace xc::gfn;
    using namespace xc::provider;

    struct TransportGuard {
        ~TransportGuard() { net::setTestTransport({}); }
    } guard;

    const std::string dir = "/tmp/xcloud-composer-test-" + std::to_string(platform::currentProcessId());
    struct DirGuard {
        std::string path;
        ~DirGuard() { xc::fs::removeTree(path); }
    } dirGuard{dir};
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);

    // Build an Xbox Library offline via mocked GSSV + catalog + displaycatalog
    net::setTestTransport([](const net::Request& req) {
        net::Response r;
        r.status = 200;
        if (req.url.find("/v2/titles") != std::string::npos) {
            r.body = R"({"results":[{"titleId":"XBOX_T1","details":{"productId":"XBOX_P1","hasEntitlement":true}}]})";
        } else if (req.url.find("/sigls/") != std::string::npos) {
            std::string id = req.url.substr(req.url.find("id=") + 3);
            id = id.substr(0, id.find('&'));
            r.body = R"([{"siglId":")" + id + R"(","title":"Xbox Shelf"},{"id":"XBOX_P1"}])";
        } else if (req.url.find("/v3/products") != std::string::npos) {
            r.body = R"({"Products":{"XBOX_P1":{"XCloudTitleId":"XBOX_T1","ProductTitle":"Halo Infinite"}}})";
        } else {
            r.status = 404;
        }
        return r;
    });

    Library xbox;
    xbox.setCachePath(dir + "/library.json");
    xbox.setFavorites({"XBOX_P1"});
    xcloud::GssvClient gssv;
    std::string err;
    CHECK(xbox.load(gssv, "en-US", [] {}, err));
    xbox.markAsOwned("XBOX_P1", "XBOX_T1", "Halo Infinite");

    // Build a GfnCatalog offline
    GfnCatalog gfn;
    gfn.setTier(GfnTier::Free);
    gfn.setFavorites({"gfn:2001"});
    GfnGame f2p;
    f2p.cmsId = "2001";
    f2p.appId = "9001";
    f2p.title = "Fortnite";
    f2p.freeToPlay = true;
    f2p.playType = "FREE_TO_PLAY";
    f2p.genres = {"Action"};
    GfnGame ownedGfn;
    ownedGfn.cmsId = "2002";
    ownedGfn.appId = "9002";
    ownedGfn.title = "Cyberpunk 2077";
    ownedGfn.owned = true;
    ownedGfn.storePlatform = "STEAM";
    ownedGfn.genres = {"RPG"};
    GfnGame purchGfn;
    purchGfn.cmsId = "2003";
    purchGfn.appId = "9003";
    purchGfn.title = "Starfield GFN";
    purchGfn.storePlatform = "STEAM";
    gfn.setGames({f2p, ownedGfn, purchGfn});

    // 1. Neither connected
    {
        CatalogComposer comp(&xbox, &gfn, false, false);
        CHECK(!comp.hasXbox() && !comp.hasGfn());
        CHECK(comp.rows().empty());
        CHECK(comp.owned().empty());
        CHECK(comp.purchasable().empty());
        CHECK(comp.gamePassSearchPool().empty());
        CHECK(comp.librarySearchPool().empty());
        CHECK(!comp.ownedKnown() && !comp.gamePassMember() && !comp.incomplete());
    }

    // 2. Xbox-only matches Library identically
    {
        CatalogComposer comp(&xbox, &gfn, true, false);
        CHECK(comp.hasXbox() && !comp.hasGfn());
        CHECK(comp.rows().size() == xbox.rows().size());
        CHECK(comp.owned().size() == xbox.owned().size());
        CHECK(comp.gamePassSearchPool().size() == xbox.gamePassSearchPool().size());
        CHECK(comp.tile("XBOX_P1").name == "Halo Infinite");
        CHECK(!comp.tile("gfn:2001").playable);
    }

    // 3. GFN-only matches GfnCatalog identically
    {
        CatalogComposer comp(&xbox, &gfn, false, true);
        CHECK(!comp.hasXbox() && comp.hasGfn());
        CHECK(comp.rows().size() == gfn.rows().size());
        CHECK(comp.owned().size() == 1 && comp.owned()[0].productId == "gfn:2002");
        CHECK(comp.purchasable().size() == 1 && comp.purchasable()[0].productId == "gfn:2003");
        CHECK(comp.gamePassSearchPool().size() == 3);
        CHECK(comp.librarySearchPool().size() == 3);
        CHECK(comp.ownedKnown());
        CHECK(!comp.gamePassMember());
        CHECK(comp.tile("gfn:2001").playable && comp.tile("gfn:2001").sessionLimitSeconds == 3600);
    }

    // 4. Both connected: merged rows, deduped pools, and providerFilter switching
    {
        ui::setLanguage(ui::Language::English);
        CatalogComposer comp(&xbox, &gfn, true, true, "all");
        CHECK(comp.hasXbox() && comp.hasGfn());
        const auto rows = comp.rows();
        const auto favIt = std::find_if(rows.begin(), rows.end(), [](const ui::GameRow& r) {
            return r.title == "Favorites" || r.title == ui::tr(ui::Str::Favorites);
        });
        CHECK(favIt != rows.end());
        if (favIt != rows.end()) {
            bool hasXboxFav = false, hasGfnFav = false;
            for (const auto& t : favIt->tiles) {
                if (t.productId == "XBOX_P1" && t.provider == ProviderKind::XboxCloud) hasXboxFav = true;
                if (t.productId == "gfn:2001" && t.provider == ProviderKind::GeForceNow) hasGfnFav = true;
            }
            CHECK(hasXboxFav && hasGfnFav);
        }

        const auto owned = comp.owned();
        bool hasXboxOwned = false, hasGfnOwned = false;
        for (const auto& t : owned) {
            if (t.productId == "XBOX_P1" && t.provider == ProviderKind::XboxCloud) hasXboxOwned = true;
            if (t.productId == "gfn:2002" && t.provider == ProviderKind::GeForceNow) hasGfnOwned = true;
        }
        CHECK(hasXboxOwned && hasGfnOwned);
        CHECK(comp.gamePassSearchPool().size() == xbox.gamePassSearchPool().size() + gfn.searchPool().size());
        CHECK(comp.librarySearchPool().size() == xbox.librarySearchPool().size() + gfn.searchPool().size());
        CHECK(comp.librarySearchPool(/*includeGfn=*/false).size() == xbox.librarySearchPool().size());
        CHECK(comp.tile("gfn:2001").provider == ProviderKind::GeForceNow);
        CHECK(comp.tile("XBOX_P1").provider == ProviderKind::XboxCloud);

        comp.setProviderFilter("gfn");
        CHECK(!comp.hasXbox() && comp.hasGfn());
        CHECK(comp.owned().size() == 1 && comp.owned()[0].productId == "gfn:2002");

        comp.setProviderFilter("xcloud");
        CHECK(comp.hasXbox() && !comp.hasGfn());
        CHECK(comp.owned().size() == xbox.owned().size());
    }
}

static void testGfnInLibraryGenresCrossOwnedAndPrices() {
    using namespace xc::gfn;
    using namespace xc::app;
    using namespace xc::provider;

    struct TransportGuard {
        ~TransportGuard() { net::setTestTransport({}); }
    } guard;

    // 1. IN_LIBRARY / SYNCED / ADDED statuses must be recognized as owned, NOT_IN_LIBRARY must not.
    {
        const std::string page = R"({
            "data": {"apps": {
                "pageInfo": {"hasNextPage": false, "endCursor": ""},
                "items": [
                    {"id":"301","title":"Synced Game","genres":["FIRST_PERSON_SHOOTER","FREE_TO_PLAY"],"variants":[
                        {"id":"3001","appStore":"STEAM","gfn":{"library":{"status":"IN_LIBRARY","selected":false}}}
                    ]},
                    {"id":"302","title":"Not Owned Game","genres":["ROLE_PLAYING","MASSIVELY_MULTIPLAYER_ONLINE"],"variants":[
                        {"id":"3002","appStore":"STEAM","gfn":{"library":{"status":"NOT_IN_LIBRARY","selected":false}}}
                    ]}
                ]
            }}
        })";
        std::vector<GfnGame> games;
        bool hasNext = false;
        std::string cursor, err;
        CHECK(GfnClient::parseCatalogPage(page, games, hasNext, cursor, err));
        CHECK(games.size() == 2);
        CHECK(games[0].owned);
        CHECK(!games[1].owned);

        GfnCatalog gfn;
        gfn.setGames(games);
        CHECK(gfn.owned().size() == 1 && gfn.owned()[0].productId == "gfn:301");
        CHECK(gfn.purchasable().size() == 1 && gfn.purchasable()[0].productId == "gfn:302");

        // CatalogComposer must localize genre row titles (no raw FIRST_PERSON_SHOOTER / ROLE_PLAYING / FREE_TO_PLAY)
        const auto savedLang = ui::language();
        ui::setLanguage(ui::Language::PortugueseBR);
        CatalogComposer comp(nullptr, &gfn, false, true);
        const auto rows = comp.rows();
        bool hasFpsPt = false, hasRpgPt = false, hasRaw = false;
        for (const auto& r : rows) {
            if (r.title == "Tiro em primeira pessoa") hasFpsPt = true;
            if (r.title == "RPG") hasRpgPt = true;
            if (r.title == "FIRST_PERSON_SHOOTER" || r.title == "ROLE_PLAYING" || r.title == "FREE_TO_PLAY") hasRaw = true;
        }
        CHECK(hasFpsPt && hasRpgPt && !hasRaw);
        ui::setLanguage(savedLang);
    }

    // 2. fetchGfnPrice: Steam exact match + sale price, GOG match, and strict rejection of unrelated DLC
    {
        net::setTestTransport([](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url.find("store.steampowered.com") != std::string::npos) {
                if (req.url.find("Cyberpunk") != std::string::npos) {
                    r.body = R"({"items":[{"id":1091500,"name":"Cyberpunk 2077","price":{"currency":"BRL","initial":19990,"final":5997}}]})";
                } else {
                    // Unrelated Beat Saber DLC returned for an Epic-only game must be rejected!
                    r.body = R"({"items":[{"id":3274290,"name":"Beat Saber - Alan Walker","price":{"currency":"BRL","initial":1099,"final":1099}}]})";
                }
            } else if (req.url.find("catalog.gog.com") != std::string::npos) {
                r.body = R"({"products":[{"title":"The Witcher 3: Wild Hunt","slug":"the_witcher_3_wild_hunt","price":{"finalMoney":{"amount":"63.99","currency":"BRL"},"baseMoney":{"amount":"159.99","currency":"BRL"}}}]})";
            } else {
                r.status = 404;
            }
            return r;
        });

        GfnPriceResult pr;
        bool found = false;
        std::string err;
        CHECK(fetchGfnPrice("Cyberpunk 2077", "STEAM", "BR", pr, found, err));
        CHECK(found && pr.currency == "BRL" && std::abs(pr.list - 59.97) < 0.01 && std::abs(pr.msrp - 199.90) < 0.01);
        CHECK(pr.storeUrl == "https://store.steampowered.com/app/1091500/");

        // Non-Steam storefront must NOT receive a Steam storeUrl in QR fallback
        CHECK(fetchGfnPrice("Cyberpunk 2077", "EPIC", "BR", pr, found, err));
        CHECK(found && pr.currency == "BRL" && pr.storeUrl.empty());

        CHECK(fetchGfnPrice("Alan Wake 2", "EPIC", "BR", pr, found, err));
        CHECK(!found);

        CHECK(fetchGfnPrice("The Witcher 3: Wild Hunt", "GOG", "BR", pr, found, err));
        CHECK(found && pr.currency == "BRL" && std::abs(pr.list - 63.99) < 0.01 && std::abs(pr.msrp - 159.99) < 0.01);
        CHECK(pr.storeUrl == "https://www.gog.com/en/game/the_witcher_3_wild_hunt");

        CHECK(xcloud::formatPrice(49000.0, "KRW") == "\xE2\x82\xA9" "49,000");

        // Stale v1 gfn_library.json caches must be invalidated so IN_LIBRARY statuses are refreshed.
        const std::string stalePath = "/tmp/xcloud-gfn-v1-stale-" + std::to_string(platform::currentProcessId()) + ".json";
        CHECK(fs::writeFileAtomic(stalePath, R"({"version":1,"games":[{"cmsId":"1","title":"Old"}]})"));
        GfnCatalog staleCat;
        staleCat.setCachePath(stalePath);
        CHECK(!staleCat.loadCache());
        fs::removeFile(stalePath);
    }

    // 4. parseUserAccountStores: null/{} accountLinkingData counts as linked unless expiresIn < -1
    {
        const std::string body = R"({
            "data": {
                "appStoreDefinitions": [
                    {"appStore":"STEAM","AccountLinkingSso":{"supported":true},"AccountGamesSyncing":{"supported":true},"accountLinkingMetadata":{"isSupported":false}},
                    {"appStore":"EA_APP","AccountLinkingSso":{"supported":false},"AccountGamesSyncing":{"supported":false}},
                    {"appStore":"GAIJIN","AccountLinkingSso":{"supported":false},"AccountGamesSyncing":{"supported":true}}
                ],
                "userAccount": {
                    "subscriptions": [],
                    "storesData": [
                        {"store": "STEAM", "accountLinkingData": {"userDisplayName": "RafaelNGP", "userIdentifier": "7656", "expiresIn": 0, "accountSyncingData": {"totalNumberOfSyncedGfnGames": 41, "syncState": "SYNC_SUCCESS"}}},
                        {"store": "EPIC", "accountLinkingData": null},
                        {"store": "UPLAY", "accountLinkingData": {"userDisplayName": "UbiUser", "expiresIn": -1}},
                        {"store": "GOG", "accountLinkingData": {"userIdentifier": "g123", "accountSyncingData": {"totalNumberOfSyncedGfnGames": 5}}},
                        {"store": "XBOX", "accountLinkingData": {}},
                        {"store": "GAIJIN", "accountLinkingData": {"userDisplayName": "ExpiredGaijin", "expiresIn": -5, "accountSyncingData": {"totalNumberOfSyncedGfnGames": 9}}}
                    ]
                }
            }
        })";
        std::vector<std::string> stores;
        std::vector<provider::GfnLinkedStoreInfo> details;
        std::string err;
        int synced = 0;
        CHECK(GfnClient::parseUserAccountStores(body, stores, err, &synced, &details));
        CHECK(stores.size() == 5);
        CHECK(std::find(stores.begin(), stores.end(), "steam") != stores.end());
        CHECK(std::find(stores.begin(), stores.end(), "epic") != stores.end());
        CHECK(std::find(stores.begin(), stores.end(), "ubisoft") != stores.end());
        CHECK(std::find(stores.begin(), stores.end(), "gog") != stores.end());
        CHECK(std::find(stores.begin(), stores.end(), "xbox") != stores.end());
        CHECK(std::find(stores.begin(), stores.end(), "gaijin") == stores.end());
        CHECK(synced == 46);

        // Verify STEAM linkingSupported is true even with accountLinkingMetadata.isSupported == false,
        // and GAIJIN linkingSupported is true while EA_APP is false.
        bool sawSteam = false, sawGaijin = false, sawBattlenet = false;
        for (const auto& d : details) {
            if (d.store == "steam") {
                sawSteam = true;
                CHECK(d.linked && d.linkingSupported && d.alsPlatform == "STEAM");
            } else if (d.store == "gaijin") {
                sawGaijin = true;
                CHECK(!d.linked && d.linkingSupported && d.expiresIn == -5);
            } else if (d.store == "battlenet") {
                sawBattlenet = true;
                CHECK(!d.linked && d.linkingSupported);
            }
        }
        CHECK(sawSteam && sawGaijin && sawBattlenet);
    }

    // 5. parseLibraryPanelIds merges LIBRARY panel game/variant IDs
    {
        const std::string body = R"({
            "data": {
                "panels": [{
                    "name": "LIBRARY",
                    "sections": [{
                        "title": "My Library",
                        "items": [{
                            "__typename": "GameItem",
                            "app": {"id": "cms-forest", "title": "The Forest", "variants": [{"id": "100028911", "appStore": "STEAM"}]}
                        }]
                    }]
                }]
            }
        })";
        std::set<std::string> cmsIds, varIds;
        CHECK(GfnClient::parseLibraryPanelIds(body, cmsIds, varIds));
        CHECK(cmsIds.count("cms-forest") == 1);
        CHECK(varIds.count("100028911") == 1);
    }

    // 6. v4 cache round-trip preserves variant storeUrl & selected, and invalidates stale v3 caches
    {
        const std::string staleV3Path = "/tmp/xcloud-gfn-v3-stale-" + std::to_string(platform::currentProcessId()) + ".json";
        CHECK(fs::writeFileAtomic(staleV3Path, R"({"version":3,"games":[{"cmsId":"1","title":"OldV3"}]})"));
        GfnCatalog staleV3Cat;
        staleV3Cat.setCachePath(staleV3Path);
        CHECK(!staleV3Cat.loadCache());
        fs::removeFile(staleV3Path);

        const std::string path = "/tmp/xcloud-gfn-v4-storeurl-" + std::to_string(platform::currentProcessId()) + ".json";
        GfnGame g;
        g.cmsId = "forest-cms";
        g.title = "The Forest";
        GfnVariant v1;
        v1.appId = "100028910";
        v1.appStore = "EPIC";
        v1.owned = true;
        v1.selected = false;
        GfnVariant v2;
        v2.appId = "100028911";
        v2.appStore = "STEAM";
        v2.owned = true;
        v2.selected = true;
        v2.storeUrl = "https://store.steampowered.com/app/242760/";
        g.variants.push_back(v1);
        g.variants.push_back(v2);

        GfnCatalog cat;
        cat.setCachePath(path);
        cat.setGames({g});
        CHECK(cat.saveCache());

        GfnCatalog loaded;
        loaded.setCachePath(path);
        CHECK(loaded.loadCache());
        CHECK(loaded.games().size() == 1);
        CHECK(loaded.games()[0].variants.size() == 2);
        CHECK(!loaded.games()[0].variants[0].selected);
        CHECK(loaded.games()[0].variants[1].selected);
        CHECK(loaded.games()[0].variants[1].storeUrl == "https://store.steampowered.com/app/242760/");
        const ui::GameTile tile = toGameTile(loaded.games()[0], policyForTier(GfnTier::Free));
        CHECK(tile.titleId == "100028911");
        CHECK(tile.storePlatform == "STEAM");
        fs::removeFile(path);
    }
}

static void testGfnM1LibraryAndStoreReconciliation() {
    using namespace xc::gfn;
    using namespace xc::app;
    using namespace xc::provider;

    struct TransportGuard {
        ~TransportGuard() { net::setTestTransport({}); }
    } guard;

    // 1. PLATFORM_SYNC / MANUAL / NOT_OWNED status parsing & selected preference without false cross-store ownership
    {
        const std::string page = R"({
            "data": {"apps": {
                "pageInfo": {"hasNextPage": false, "endCursor": ""},
                "items": [
                    {"id":"501","title":"The Forest","variants":[
                        {"id":"5001","appStore":"STEAM","gfn":{"library":{"status":"PLATFORM_SYNC","selected":true,"playStatus":"READY"}}},
                        {"id":"5002","appStore":"EPIC","gfn":{"library":{"status":"NOT_OWNED","selected":false,"playStatus":"NOT_READY"}}}
                    ]},
                    {"id":"502","title":"DOOM Eternal","variants":[
                        {"id":"5003","appStore":"STEAM","gfn":{"library":{"status":"NOT_OWNED","selected":true}}},
                        {"id":"5004","appStore":"XBOX","gfn":{"library":{"status":"MANUAL","selected":false}}}
                    ]},
                    {"id":"503","title":"007 First Light","variants":[
                        {"id":"5005","appStore":"STEAM","gfn":{"library":{"status":"NOT_OWNED","selected":false}}}
                    ]}
                ]
            }}
        })";
        std::vector<GfnGame> games;
        bool hasNext = false;
        std::string cursor, err;
        CHECK(GfnClient::parseCatalogPage(page, games, hasNext, cursor, err));
        CHECK(games.size() == 3);
        CHECK(games[0].owned && games[0].variants[0].owned && games[0].variants[0].selected);
        CHECK(!games[0].variants[1].owned);
        // Variant 5003 has NOT_OWNED + selected:true -> must remain unowned; variant 5004 has MANUAL -> owned.
        CHECK(!games[1].variants[0].owned && games[1].variants[0].selected);
        CHECK(games[1].variants[1].owned && games[1].owned);
        const ui::GameTile doomXbox = toGameTile(games[1], policyForTier(GfnTier::Free));
        CHECK(doomXbox.titleId == "5004" && doomXbox.storePlatform == "XBOX" && !doomXbox.purchasable);
        const ui::GameTile doomSteam = toGameTile(games[1], policyForTier(GfnTier::Free), "steam");
        CHECK(doomSteam.titleId == "5003" && doomSteam.storePlatform == "STEAM" && doomSteam.purchasable);
        CHECK(!games[2].owned);
    }

    // 2. kGfnMyLibraryQuery ($filters: AppFilterFields!) pagination + per-variant ownership merge
    {
        auth::GfnEndpoints ep;
        ep.catalogGraphql = "https://gfn.test/graphql";
        ep.cloudMatchBase = "https://cloud.test";
        GfnClient client(ep);

        int myLibPages = 0;
        bool sawNotEqualsNotOwned = false;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url == ep.cloudMatchBase + "/v2/serverInfo") {
                r.body = R"({"requestStatus":{"serverId":"NP-ABY-01","statusCode":1}})";
                return r;
            }
            if (req.url != ep.catalogGraphql) {
                r.status = 404;
                return r;
            }
            auto body = json::parse(req.body);
            const std::string q = (*body)["query"].str();
            const auto& vars = (*body)["variables"];
            if (q.find("AppFilterFields!") != std::string::npos) {
                sawNotEqualsNotOwned =
                    vars["filters"]["variants"]["gfn"]["library"]["status"]["notEquals"].str() == "NOT_OWNED";
                ++myLibPages;
                if (myLibPages == 1) {
                    CHECK(vars["cursor"].isString() && vars["cursor"].str().empty());
                    r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"mylib-p2"},"items":[
                        {"id":"601","title":"MultiStore Game","variants":[
                            {"id":"6001","appStore":"STEAM","gfn":{"library":{"status":"PLATFORM_SYNC","selected":true}}}
                        ]}
                    ]}}})";
                } else {
                    CHECK(vars["cursor"].str() == "mylib-p2");
                    r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[
                        {"id":"602","title":"Gaijin Title","variants":[
                            {"id":"6003","appStore":"GAIJIN","gfn":{"library":{"status":"MANUAL","selected":true}}}
                        ]}
                    ]}}})";
                }
                return r;
            }
            if (q.find("panels(") != std::string::npos) {
                r.body = R"({"data":{"panels":[{"name":"LIBRARY","sections":[{"items":[
                    {"__typename":"GameItem","app":{"id":"601","title":"MultiStore Game","variants":[
                        {"id":"6002","appStore":"EPIC","gfn":{"library":{"status":"NOT_OWNED","selected":false}}}
                    ]}}
                ]}]}]}})";
                return r;
            }
            // Main catalog returns 601 with both STEAM & EPIC unowned initially.
            r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[
                {"id":"601","title":"MultiStore Game","variants":[
                    {"id":"6001","appStore":"STEAM","gfn":{"library":{"status":"NOT_OWNED","selected":false}}},
                    {"id":"6002","appStore":"EPIC","gfn":{"library":{"status":"NOT_OWNED","selected":false}}}
                ]}
            ]}}})";
            return r;
        });

        std::vector<GfnGame> out;
        std::string err;
        CHECK(client.fetchCatalog("id-jwt", "NP-ABY-01", "en-US", out, err, nullptr, 50));
        CHECK(sawNotEqualsNotOwned);
        CHECK(myLibPages == 2);
        CHECK(out.size() == 2);
        // 601: STEAM is owned+selected, EPIC remains unowned (no false cross-store ownership).
        CHECK(out[0].cmsId == "601" && out[0].owned);
        CHECK(out[0].variants[0].appStore == "STEAM" && out[0].variants[0].owned && out[0].variants[0].selected);
        CHECK(out[0].variants[1].appStore == "EPIC" && !out[0].variants[1].owned);
        CHECK(toGameTile(out[0], policyForTier(GfnTier::Free), "epic").purchasable);
        CHECK(!toGameTile(out[0], policyForTier(GfnTier::Free), "steam").purchasable);
        // 602: added from kGfnMyLibraryQuery page 2.
        CHECK(out[1].cmsId == "602" && out[1].owned && out[1].variants[0].appStore == "GAIJIN");
    }

    // 3. Store normalization aliases & ALS + GraphQL fetchUserAccountStores reconciliation
    {
        CHECK(normalizeGfnStore("gaijin_entertainment") == "gaijin");
        CHECK(normalizeGfnStore("gaijin_net") == "gaijin");
        CHECK(normalizeGfnStore("gaijin.net") == "gaijin");
        CHECK(normalizeGfnStore("battle_net,blizzard,battlenet_app") == "battlenet");
        CHECK(normalizeGfnStore("ubisoft_connect") == "ubisoft");
        CHECK(normalizeGfnStore("gog_com") == "gog");
        CHECK(storeToAlsPlatform("ubisoft") == "UPLAY");
        CHECK(storeToAlsPlatform("gaijin") == "GAIJIN");
        CHECK(storeToAlsPlatform("battlenet") == "BATTLENET");
        CHECK(storeToAlsPlatform("ea").empty());
        CHECK(isStoreLinkingSupported("steam") && isStoreLinkingSupported("epic") &&
              isStoreLinkingSupported("gaijin") && isStoreLinkingSupported("battlenet"));
        CHECK(!isStoreLinkingSupported("ea") && !isStoreLinkingSupported("nvidia"));
        CHECK(isStoreSyncSupported("steam") && isStoreSyncSupported("ubisoft") && isStoreSyncSupported("xbox") &&
              isStoreSyncSupported("epic"));
        CHECK(!isStoreSyncSupported("ea") && !isStoreSyncSupported("nvidia"));

        auth::GfnEndpoints ep;
        ep.catalogGraphql = "https://gfn.test/graphql";
        ep.alsBase = "https://als.test";
        GfnClient client(ep);

        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            if (req.url == ep.catalogGraphql) {
                r.status = 200;
                r.body = R"({"data":{"userAccount":{"subscriptions":[],"storesData":[
                    {"store":"STEAM","accountLinkingData":{"userDisplayName":"SUser","expiresIn":0,"accountSyncingData":{"totalNumberOfSyncedGfnGames":100,"syncState":"SYNC_SUCCESS"}}},
                    {"store":"EPIC","accountLinkingData":null}
                ]}}})";
            } else if (req.url == ep.alsBase + "/v1/linking") {
                bool bearerOk = false;
                for (const auto& h : req.headers) {
                    if (h.first == "Authorization") bearerOk = (h.second == "Bearer id-tok-als");
                }
                if (!bearerOk) {
                    r.status = 401;
                    return r;
                }
                r.status = 200;
                r.body = R"([
                    {"platform":"GAIJIN","display_name":"Pilot","expires_in":-1,"synced_games":12,"sync_state":"SYNC_SUCCESS"},
                    {"platform":"BATTLENET","display_name":"OldBnet","expires_in":-2,"synced_games":5}
                ])";
            } else {
                r.status = 404;
            }
            return r;
        });

        std::vector<std::string> stores;
        std::vector<GfnLinkedStoreInfo> details;
        int synced = 0;
        std::string err;
        CHECK(client.fetchUserAccountStores("id-tok-als", stores, err, &synced, &details));
        CHECK(stores.size() == 3);  // steam, epic, gaijin (battlenet expires_in == -2 < -1 is unlinked)
        CHECK(std::find(stores.begin(), stores.end(), "steam") != stores.end());
        CHECK(std::find(stores.begin(), stores.end(), "epic") != stores.end());
        CHECK(std::find(stores.begin(), stores.end(), "gaijin") != stores.end());
        CHECK(std::find(stores.begin(), stores.end(), "battlenet") == stores.end());
        CHECK(synced == 112);
        CHECK(details.size() == 7);

        // Epic Games is SSO-only on GFN: syncStoreLibrary must refuse locally without sending HTTP POST /v1/sync/EPIC.
        int epicHttpCalls = 0;
        net::setTestTransport([&](const net::Request&) {
            ++epicHttpCalls;
            net::Response r;
            r.status = 400;
            return r;
        });
        std::string epicErr;
        CHECK(!client.syncStoreLibrary("id-tok-als", "epic", epicErr));
        CHECK(epicHttpCalls == 0);
        CHECK(epicErr.find("not supported") != std::string::npos);
        net::setTestTransport({});
    }
}

static void testGfnFastBootGzipAndOwnedOverlay() {
    using namespace xc;
    // 1. GfnAuthManager::setVpcId persists across reload
    {
        const std::string authPath = "/tmp/xcloud-gfn-vpc-persist-" + std::to_string(getpid()) + ".json";
        std::remove(authPath.c_str());
        auth::GfnAuthManager am(authPath);
        std::string err;
        net::setTestTransport([](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url.find("/userinfo") != std::string::npos) {
                r.body = R"({"sub":"u-vpc","preferred_username":"Tester"})";
            } else if (req.url.find("/subscriptions") != std::string::npos) {
                r.body = R"({"tier":"FREE"})";
            } else {
                r.body = "{}";
            }
            return r;
        });
        CHECK(am.signInWithTokens("tok-vpc", "ref-vpc", err));
        am.setVpcId("NP-ABY-01");
        auth::GfnAuthManager reloaded(authPath);
        CHECK(reloaded.load());
        CHECK(reloaded.profile().vpcId == "NP-ABY-01");
        net::setTestTransport({});
        std::remove(authPath.c_str());
    }

    // 2. Accept-Encoding: gzip header sent + cache metadata round-trip + refreshOwned overlay semantics
    {
        auth::GfnEndpoints ep;
        ep.catalogGraphql = "https://mock-fast.gfn.local/graphql";
        ep.catalogGraphqlFallback = ep.catalogGraphql;
        ep.cloudMatchBase = "https://mock-fast.gfn.local";
        gfn::GfnClient client(ep);

        bool sawGzip = false;
        bool failOverlay = false;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            for (const auto& h : req.headers) {
                if (h.first == "Accept-Encoding" && h.second == "gzip") sawGzip = true;
            }
            if (failOverlay) {
                r.status = 503;
                return r;
            }
            r.status = 200;
            if (req.body.find("GetStorePanels") != std::string::npos) {
                r.body = R"({"data":{"panels":[{"name":"LIBRARY","sections":[{"items":[
                    {"app":{"id":"100","variants":[{"id":"v100","appStore":"STEAM","gfn":{"library":{"status":"IN_LIBRARY","selected":true}}}]}}
                ]}]}]}})";
            } else if (req.body.find("AppFilterFields") != std::string::npos) {
                r.body = R"({"data":{"apps":{"numberReturned":2,"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[
                    {"id":"100","title":"Game A","variants":[{"id":"v100","appStore":"STEAM","gfn":{"library":{"status":"PLATFORM_SYNC","selected":false}}}]},
                    {"id":"300","title":"Game C","variants":[{"id":"v300","appStore":"STEAM","gfn":{"library":{"status":"MANUAL","selected":false}}}]}
                ]}}})";
            } else {
                r.body = R"({"data":{"apps":{"numberReturned":2,"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[
                    {"id":"100","title":"Game A","variants":[{"id":"v100","appStore":"STEAM","gfn":{"library":{"status":"NOT_OWNED","selected":false}}}]},
                    {"id":"200","title":"Game B","variants":[{"id":"v200","appStore":"STEAM","gfn":{"library":{"status":"PLATFORM_SYNC","selected":false}}}]}
                ]}}})";
            }
            return r;
        });

        const std::string cachePath = "/tmp/xcloud-gfn-fast-cache-" + std::to_string(getpid()) + ".json";
        std::remove(cachePath.c_str());

        gfn::GfnCatalog cat;
        cat.setCachePath(cachePath);
        std::string err;
        CHECK(cat.load(client, "tok-fast", "NP-ABY-01", "pt-BR", err, nullptr, /*saveCacheNow=*/true));
        CHECK(sawGzip);
        CHECK(cat.cacheSavedAt() > 0);
        CHECK(cat.cacheVpcId() == "NP-ABY-01");
        CHECK(cat.cacheLanguage() == "pt_BR");

        // Reload cache and confirm metadata round-trips cleanly
        gfn::GfnCatalog loaded;
        loaded.setCachePath(cachePath);
        CHECK(loaded.loadCache());
        CHECK(loaded.cacheSavedAt() == cat.cacheSavedAt());
        CHECK(loaded.cacheVpcId() == "NP-ABY-01");
        CHECK(loaded.cacheLanguage() == "pt_BR");

        // Mark Game B as previously owned and Game A as externally owned on EPIC
        gfn::GfnGame staleB;
        staleB.cmsId = "200";
        staleB.title = "Game B";
        staleB.owned = true;
        gfn::GfnVariant vb;
        vb.appId = "v200";
        vb.appStore = "STEAM";
        vb.owned = true;
        staleB.variants.push_back(vb);

        gfn::GfnGame gameA;
        gameA.cmsId = "100";
        gameA.title = "Game A";
        gfn::GfnVariant vaSteam, vaEpic;
        vaSteam.appId = "v100";
        vaSteam.appStore = "STEAM";
        vaEpic.appId = "v100e";
        vaEpic.appStore = "EPIC";
        gameA.variants = {vaSteam, vaEpic};

        loaded.setGames({gameA, staleB});
        loaded.setExternalOwned({{"EPIC", {"100"}}});

        // On network failure, cached ownership remains completely intact
        failOverlay = true;
        CHECK(!loaded.refreshOwned(client, "tok-fast", "NP-ABY-01", "pt-BR", err, nullptr, false));
        CHECK(loaded.findGame("200") != nullptr && loaded.findGame("200")->owned);

        // On success: stale Game B cleared, Game A STEAM owned via my_library/LIBRARY,
        // Game A EPIC preserved via externalOwned, and new Game C appended!
        failOverlay = false;
        sawGzip = false;
        CHECK(loaded.refreshOwned(client, "tok-fast", "NP-ABY-01", "pt-BR", err, nullptr, false));
        CHECK(sawGzip);
        CHECK(loaded.findGame("200") != nullptr && !loaded.findGame("200")->owned);
        CHECK(loaded.findGame("100") != nullptr && loaded.findGame("100")->owned);
        CHECK(loaded.findGame("100")->variants[0].owned);  // STEAM
        CHECK(loaded.findGame("100")->variants[1].owned);  // EPIC external
        CHECK(loaded.findGame("300") != nullptr && loaded.findGame("300")->owned);

        net::setTestTransport({});
        std::remove(cachePath.c_str());
    }
}

static void testReconnectResolutionAliasSync() {
    xcloud::GssvClient gssv;
    gssv.setResolution(xcloud::Resolution::P1080);
    gssv.setReconnectResolutionAlias("1080HQ");
    CHECK(gssv.resolution() == xcloud::Resolution::P1080HQ);
    gssv.setReconnectResolutionAlias("1440");
    CHECK(gssv.resolution() == xcloud::Resolution::P1440);
    gssv.setReconnectResolutionAlias("720");
    CHECK(gssv.resolution() == xcloud::Resolution::P720);
    gssv.setReconnectResolutionAlias("720HQ");
    CHECK(gssv.resolution() == xcloud::Resolution::P720);
    gssv.setReconnectResolutionAlias("1080");
    CHECK(gssv.resolution() == xcloud::Resolution::P1080);
    gssv.setReconnectResolutionAlias("unknown");
    CHECK(gssv.resolution() == xcloud::Resolution::P1080);
}

static void testGfnShowAllShelves() {
    using namespace xc::gfn;
    using namespace xc::ui;

    GfnCatalog cat;
    std::vector<GfnGame> games;
    games.reserve(35);
    for (int i = 0; i < 35; ++i) {
        GfnGame g;
        g.cmsId = "sa_" + std::to_string(i);
        g.appId = "app_" + std::to_string(i);
        g.title = "Action Game " + std::to_string(i);
        g.genres = {"ACTION"};
        g.freeToPlay = (i < 32);
        GfnVariant v;
        v.appId = g.appId;
        v.appStore = "STEAM";
        v.freeToPlay = g.freeToPlay;
        g.variants.push_back(std::move(v));
        games.push_back(std::move(g));
    }
    cat.setGames(std::move(games));

    auto rows = cat.rows();
    const GameRow* f2p = nullptr;
    const GameRow* pop = nullptr;
    const GameRow* action = nullptr;
    for (const auto& r : rows) {
        if (r.title == "GeForce NOW \xE2\x80\xA2 Free to Play") f2p = &r;
        else if (r.title == "GeForce NOW \xE2\x80\xA2 Popular") pop = &r;
        else if (r.title == "ACTION") action = &r;
    }
    CHECK(f2p != nullptr && f2p->tiles.size() == 31);
    CHECK(f2p->tiles.back().isShowAllTile);
    CHECK(f2p->tiles.back().showAllCategoryKey == "__GFN_F2P__");
    CHECK(f2p->tiles.back().showAllTotalCount == 32);

    CHECK(pop != nullptr && pop->tiles.size() == 31);
    CHECK(pop->tiles.back().isShowAllTile);
    CHECK(pop->tiles.back().showAllCategoryKey == "__GFN_POPULAR__");
    CHECK(pop->tiles.back().showAllTotalCount == 35);

    CHECK(action != nullptr && action->tiles.size() == 31);
    CHECK(action->tiles.back().isShowAllTile);
    CHECK(action->tiles.back().showAllCategoryKey == "ACTION");
    CHECK(action->tiles.back().showAllTotalCount == 35);

    // Verify no ShowAll tile when <= 30 items.
    GfnCatalog smallCat;
    std::vector<GfnGame> smallGames;
    for (int i = 0; i < 30; ++i) {
        GfnGame g;
        g.cmsId = "sm_" + std::to_string(i);
        g.appId = "sa_" + std::to_string(i);
        g.title = "Small Game " + std::to_string(i);
        g.genres = {"INDIE"};
        GfnVariant v;
        v.appId = g.appId;
        v.appStore = "STEAM";
        g.variants.push_back(std::move(v));
        smallGames.push_back(std::move(g));
    }
    smallCat.setGames(std::move(smallGames));
    auto smallRows = smallCat.rows();
    for (const auto& r : smallRows) {
        CHECK(r.tiles.size() == 30);
        for (const auto& t : r.tiles) CHECK(!t.isShowAllTile);
    }
}

void runXcloudTests() {
    testRegions();
    testPrices();
    testTitleListRetriesAndIncompleteLibrary();
    testDetailsHydrationAndPlaytimeBadge();
    testLibraryRowsOnce();
    testStoreLeftovers();
    testPurchase();
    testWishlist();
    testAchievements();
    testLibraryOfflineCache();
    testCodSearchRomanAndSettingsReset();
    testCallOfDutyModernWarfare4CatalogAndRefresh();
    testBlock4OwnershipAndRecents();
    testSizedUrl();
    testCatalog3300SyntheticScale();
    testPriceLoopLargeCatalogAndBodyFree();
    testSetCatalogStatePreservesFocusAndScroll();
    testLoadCacheRejectsTrailingCommaInProducts();
    testFetchFullPs4DirtyPublishFlushesOnPass2Failure();
    testIssue820CaseMismatchAndOwnedGamePassTitle();
    testGfnClientCatalogAndTile();
    testGfnCatalogAndCache();
    testCatalogComposer();
    testGfnInLibraryGenresCrossOwnedAndPrices();
    testGfnM1LibraryAndStoreReconciliation();
    testGfnFastBootGzipAndOwnedOverlay();
    testReconnectResolutionAliasSync();
    testGfnShowAllShelves();
}
