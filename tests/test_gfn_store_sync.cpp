// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "test_harness.h"

#include "gfn/gfn_client.h"
#include "gfn/store_sync.h"
#include "platform/platform.h"
#include "ui/app_ui.h"
#include "ui/strings.h"
#include "util/fs.h"

#include <string>
#include <vector>

using namespace xc;
using namespace xc::gfn;

static GfnGame makeGame(const std::string& cmsId, const std::string& title,
                        std::vector<GfnVariant> variants) {
    GfnGame g;
    g.cmsId = cmsId;
    g.title = title;
    g.variants = std::move(variants);
    if (!g.variants.empty()) {
        g.appId = g.variants.front().appId;
        g.storePlatform = g.variants.front().appStore;
    }
    return g;
}

static GfnVariant makeVar(const std::string& appId, const std::string& store,
                          const std::string& url, bool owned = false) {
    GfnVariant v;
    v.appId = appId;
    v.appStore = store;
    v.storeUrl = url;
    v.owned = owned;
    return v;
}

void runGfnStoreSyncTests() {
    // 1. URL extractors & title normalization
    {
        CHECK(normalizeTitleForMatch("Layers of Fear® (TM)™") == "layers of fear tm");
        CHECK(normalizeTitleForMatch("Another Crab's Treasure") == "another crab s treasure");
        CHECK(extractSteamAppIdFromUrl("https://store.steampowered.com/app/24010/Train_Simulator/") == "24010");
        CHECK(extractGogSlugFromUrl("https://www.gog.com/en/game/the_witcher_3_wild_hunt") == "the-witcher-3-wild-hunt");
        CHECK(extractEpicSlugFromUrl("https://store.epicgames.com/en-US/p/another-crabs-treasure-643c46?lang=en") == "another-crabs-treasure-643c46");
        CHECK(normalizeStoreKey("epic_games") == "EPIC");
        CHECK(normalizeStoreKey("ubisoft") == "UPLAY");
        CHECK(normalizeStoreKey("microsoft_store") == "XBOX");
    }

    // 2. Epic library-service parser: skips "ue", deduplicates by namespace, reads sandboxName
    {
        const std::string body = R"({
            "records": [
                {"namespace": "ue", "catalogItemId": "1", "appName": "UE_5.4", "sandboxName": "Unreal Engine"},
                {"namespace": "fn", "catalogItemId": "2", "appName": "Fortnite", "sandboxName": "Fortnite"},
                {"namespace": "fn", "catalogItemId": "3", "appName": "sub-id", "sandboxName": "Fortnite"},
                {"namespace": "04467b70", "catalogItemId": "4", "appName": "Cilantro", "sandboxName": "Layers of Fear"},
                {"namespace": "4b5f1eb3", "catalogItemId": "5", "appName": "Q.U.B.E. 2", "sandboxName": ""}
            ],
            "responseMetadata": {"nextCursor": "abc123"}
        })";
        std::vector<StoreOwnedEntry> entries;
        std::string nextCursor;
        std::set<std::string> seen;
        CHECK(parseEpicLibraryPage(body, entries, nextCursor, &seen));
        CHECK(nextCursor == "abc123");
        CHECK(entries.size() == 3);
        CHECK(entries[0].title == "Fortnite");
        CHECK(entries[1].title == "Layers of Fear");
        CHECK(entries[2].title == "Q.U.B.E. 2");
    }

    // 3. GOG owned IDs + products batch parser
    {
        std::vector<std::string> ids;
        CHECK(parseGogOwnedIds(R"({"owned":[1207658695,"1458058109"]})", ids));
        CHECK(ids.size() == 2 && ids[0] == "1207658695" && ids[1] == "1458058109");

        std::vector<StoreOwnedEntry> prods;
        CHECK(parseGogProductsBatch(R"([{"id":1207658695,"title":"Cyberpunk 2077","slug":"cyberpunk_2077"}])", prods));
        CHECK(prods.size() == 1);
        CHECK(prods[0].storeAppId == "1207658695");
        CHECK(prods[0].slug == "cyberpunk_2077");
        CHECK(prods[0].title == "Cyberpunk 2077");
    }

    // 4. Free-this-week parsers (Epic skips mystery game & non-zero discount; Steam extracts appId; GOG parses products)
    {
        const std::string epicBody = R"({
            "data": {"Catalog": {"searchStore": {"elements": [
                {"title": "Mystery Game 16 - Holiday Sale 2026", "productSlug": "[]",
                 "promotions": {"promotionalOffers": [{"promotionalOffers": [{"discountSetting": {"discountPercentage": 0}}]}]}},
                {"title": "Another Crab's Treasure", "productSlug": "another-crabs-treasure-643c46",
                 "promotions": {"promotionalOffers": [{"promotionalOffers": [{"discountSetting": {"discountPercentage": 0}}]}]}},
                {"title": "Paid Game", "productSlug": "paid-game",
                 "promotions": {"promotionalOffers": [{"promotionalOffers": [{"discountSetting": {"discountPercentage": 50}}]}]}}
            ]}}}
        })";
        std::vector<FreeGiveawayItem> items;
        CHECK(parseEpicFreePromotions(epicBody, items));
        CHECK(items.size() == 1);
        CHECK(items[0].store == "EPIC");
        CHECK(items[0].slug == "another-crabs-treasure-643c46");
        CHECK(items[0].claimUrl == "https://store.epicgames.com/p/another-crabs-treasure-643c46");

        const std::string steamBody = R"({
            "items": [
                {"name": "Train Simulator Classic", "logo": "https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/24010/capsule.jpg"}
            ]
        })";
        CHECK(parseSteamFreeSpecials(steamBody, items));
        CHECK(items.size() == 2);
        CHECK(items[1].store == "STEAM" && items[1].storeAppId == "24010");

        const std::string gogBody = R"({"products":[{"id":999,"title":"Hollow Knight","slug":"hollow_knight"}]})";
        CHECK(parseGogFreeCatalog(gogBody, items));
        CHECK(items.size() == 3);
        CHECK(items[2].store == "GOG" && items[2].slug == "hollow-knight");
    }

    // 5. Store-exact matching & Free This Week row-0 + auto-removal when acquired
    {
        std::vector<GfnGame> games;
        games.push_back(makeGame("1001", "Another Crab's Treasure", {
            makeVar("111", "STEAM", "https://store.steampowered.com/app/1887840/"),
            makeVar("222", "EPIC", "https://store.epicgames.com/p/another-crabs-treasure-643c46")
        }));
        games.push_back(makeGame("1002", "Cyberpunk 2077", {
            makeVar("333", "GOG", "https://www.gog.com/en/game/cyberpunk_2077"),
            makeVar("444", "STEAM", "https://store.steampowered.com/app/1091500/")
        }));
        games.push_back(makeGame("1003", "Train Simulator Classic", {
            makeVar("555", "STEAM", "https://store.steampowered.com/app/24010/")
        }));

        // Match Epic owned game: marks ONLY EPIC variant, NOT STEAM variant
        std::vector<StoreOwnedEntry> epicOwned = {{"", "another-crabs-treasure-643c46", "ns1"}};
        const auto epicMatched = matchOwnedGamesToGfn(games, "EPIC", epicOwned);
        CHECK(epicMatched.size() == 1 && epicMatched.count("1001") == 1);

        // Giveaways: Epic Crab + Steam Train
        std::vector<FreeGiveawayItem> giveaways = {
            {"EPIC", "Another Crab's Treasure", "another-crabs-treasure-643c46", "", "https://store.epicgames.com/p/another-crabs-treasure-643c46"},
            {"STEAM", "Train Simulator Classic", "", "24010", "https://store.steampowered.com/app/24010/"},
        };
        const auto matchedGiveaways = matchFreeGiveawaysToGfn(games, giveaways);
        CHECK(matchedGiveaways.size() == 2);

        GfnCatalog cat;
        cat.setGames(games);
        cat.setFreeThisWeek(matchedGiveaways);

        // Before owning: Free This Week MUST be row 0 with 2 tiles
        auto rowsBefore = cat.rows();
        CHECK(!rowsBefore.empty());
        CHECK(rowsBefore[0].title == "GeForce NOW • Free This Week");
        CHECK(rowsBefore[0].tiles.size() == 2);

        // Acquire Epic Crab via external owned cache
        cat.setExternalOwned({{"EPIC", {"1001"}}});
        auto rowsAfter = cat.rows();
        CHECK(!rowsAfter.empty());
        CHECK(rowsAfter[0].title == "GeForce NOW • Free This Week");
        CHECK(rowsAfter[0].tiles.size() == 1);
        CHECK(rowsAfter[0].tiles[0].productId == "gfn:1003");

        // Verify EPIC variant is owned while STEAM variant of 1001 stays unowned
        const GfnGame* crab = cat.findGame("1001");
        CHECK(crab != nullptr);
        CHECK(!crab->variants[0].owned); // STEAM
        CHECK(crab->variants[1].owned);  // EPIC

        // Owned list includes 1001
        auto ownedList = cat.owned();
        CHECK(ownedList.size() == 1 && ownedList[0].productId == "gfn:1001");

        // Acquire remaining giveaway -> Free This Week row disappears completely
        cat.setExternalOwned({{"EPIC", {"1001"}}, {"STEAM", {"1003"}}});
        auto rowsNone = cat.rows();
        CHECK(!rowsNone.empty());
        CHECK(rowsNone[0].title != "GeForce NOW • Free This Week");
        CHECK(cat.owned().size() == 2);
    }

    // 6. Sealed creds & ExternalOwnedCache persistence round-trip
    {
        const std::string dir = platform::dataDir();
        const std::string epicPath = dir + "/test_epic_sync.json";
        EpicSyncCreds ec;
        ec.accountId = "acct123";
        ec.displayName = "TestUser";
        ec.deviceId = "dev456";
        ec.secret = "sec789";
        ec.lastSyncMs = 123456;
        CHECK(saveEpicSyncCreds(epicPath, ec));
        std::string diskRaw;
        CHECK(fs::readFile(epicPath, diskRaw));
        CHECK(diskRaw.find("sec789") == std::string::npos); // sealed!
        EpicSyncCreds ecOut;
        CHECK(loadEpicSyncCreds(epicPath, ecOut));
        CHECK(ecOut.accountId == "acct123" && ecOut.deviceId == "dev456" && ecOut.secret == "sec789");
        CHECK(ecOut.lastSyncMs == 123456);
        CHECK(clearEpicSyncCreds(epicPath));
        CHECK(!loadEpicSyncCreds(epicPath, ecOut));

        const std::string gogPath = dir + "/test_gog_sync.json";
        GogSyncCreds gc;
        gc.userId = "gog99";
        gc.refreshToken = "gog_refresh_secret";
        gc.lastSyncMs = 654321;
        CHECK(saveGogSyncCreds(gogPath, gc));
        CHECK(fs::readFile(gogPath, diskRaw));
        CHECK(diskRaw.find("gog_refresh_secret") == std::string::npos); // sealed!
        GogSyncCreds gcOut;
        CHECK(loadGogSyncCreds(gogPath, gcOut));
        CHECK(gcOut.userId == "gog99" && gcOut.refreshToken == "gog_refresh_secret");
        CHECK(clearGogSyncCreds(gogPath));

        const std::string cachePath = dir + "/test_gfn_synced_owned.json";
        ExternalOwnedCache oc;
        oc.cmsIdsByStore["EPIC"] = {"1001", "1002"};
        oc.lastSyncMsByStore["EPIC"] = 777;
        CHECK(saveExternalOwnedCache(cachePath, oc));
        ExternalOwnedCache ocOut;
        CHECK(loadExternalOwnedCache(cachePath, ocOut));
        CHECK(ocOut.cmsIdsByStore["EPIC"].size() == 2);
        CHECK(ocOut.lastSyncMsByStore["EPIC"] == 777);
        fs::removeFile(cachePath);
    }

    // 7. wallClockMs returns a valid Unix epoch millisecond timestamp (> Nov 2023)
    CHECK(wallClockMs() > 1700000000000ull);
}
