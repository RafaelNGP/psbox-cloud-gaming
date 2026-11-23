// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "test_harness.h"

#include "loft/loft_avatar.h"
#include "loft/loft_map.h"
#include "loft/loft_renderer.h"
#include "loft/loft_screen.h"
#include "loft/loft_types.h"
#include "loft/minigames/cards/poker_engine.h"
#include "loft/minigames/cards/poker_ui.h"
#include "loft/minigames/cards/uno_engine.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "ui/image_cache.h"
#include "ui/strings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using namespace xc;

namespace {

bool canvasVaried(const ui::Canvas& c) {
    const uint32_t* px = c.data();
    const size_t n = static_cast<size_t>(c.width()) * static_cast<size_t>(c.height());
    if (!px || n == 0) return false;
    const uint32_t first = px[0];
    size_t diff = 0;
    for (size_t i = 0; i < n; i += 97) {
        if (px[i] != first) ++diff;
    }
    return diff > 100;
}

void testLoftMapCore() {
    loft::LoftMap map;
    CHECK(map.width() == loft::kMapWidth);
    CHECK(map.height() == loft::kMapHeight);

    // Outer walls and back wall (ty < 3) are non-walkable; spawn at (13.6, 8.4) is walkable
    CHECK(!map.isTileWalkable(0, 10));
    CHECK(!map.isTileWalkable(loft::kMapWidth - 1, 10));
    CHECK(!map.isTileWalkable(12, 2));
    CHECK(!map.isTileWalkable(12, loft::kMapHeight - 1));
    CHECK(map.isWorldFootWalkable(13.6f * loft::kTileSize, 8.4f * loft::kTileSize));

    // All new refined catalog variants exist
    CHECK(loft::findFurnitureSpec("tv_cinema") != nullptr);
    CHECK(loft::findFurnitureSpec("tv_frame") != nullptr);
    CHECK(loft::findFurnitureSpec("sofa_leather") != nullptr);
    CHECK(loft::findFurnitureSpec("sofa_cream") != nullptr);
    CHECK(loft::findFurnitureSpec("plant_snake") != nullptr);
    CHECK(loft::findFurnitureSpec("plant_bonsai") != nullptr);
    // Retired fused card tables must be completely removed
    CHECK(loft::findFurnitureSpec("uno_table") == nullptr);
    CHECK(loft::findFurnitureSpec("uno_table_casino") == nullptr);
    CHECK(loft::findFurnitureSpec("uno_table_neon") == nullptr);
    // New modular round tables (3x3), stools (1x1), card games (3x3), fridge_slim (1x2), and wall trophy_wall
    CHECK(loft::findFurnitureSpec("table_wood") != nullptr);
    CHECK(loft::findFurnitureSpec("table_casino") != nullptr);
    CHECK(loft::findFurnitureSpec("table_neon") != nullptr);
    CHECK(loft::findFurnitureSpec("stool_wood") != nullptr);
    CHECK(loft::findFurnitureSpec("stool_casino") != nullptr);
    CHECK(loft::findFurnitureSpec("stool_neon") != nullptr);
    CHECK(loft::findFurnitureSpec("game_uno") != nullptr);
    CHECK(loft::findFurnitureSpec("game_poker") != nullptr);
    CHECK(loft::findFurnitureSpec("game_tcg") != nullptr);
    CHECK(loft::findFurnitureSpec("fridge_slim") != nullptr);
    CHECK(loft::findFurnitureSpec("trophy_wall")->placement == loft::PlacementType::Window);

    // 4-direction rotation dimensions for sofa (5x2 rotatable, matching 5-grid TVs)
    CHECK((loft::rotatedItemDims("sofa", 0) == std::pair<int, int>{5, 2}));
    CHECK((loft::rotatedItemDims("sofa", 1) == std::pair<int, int>{2, 5}));
    CHECK((loft::rotatedItemDims("sofa", 2) == std::pair<int, int>{5, 2}));
    CHECK((loft::rotatedItemDims("sofa", 3) == std::pair<int, int>{2, 5}));

    // Placement & collision
    map.addInventory("sofa", 1);
    // Out-of-bounds or wall tile should fail
    CHECK(!map.canPlaceItem("sofa", 0, 10, 0).ok);
    CHECK(!map.canPlaceItem("sofa", 12, 2, 0).ok);
    // Overlapping default sofa at (2, 9) 5x2 should fail
    CHECK(!map.canPlaceItem("sofa", 2, 9, 0).ok);
    // Empty floor area at (13, 5) with rot=1 (2x5 -> ty 5..9; max interior ty is 11 since height=13 and ty=12 is wall)
    CHECK(map.canPlaceItem("sofa", 13, 5, 1).ok);
    CHECK(map.placeFromInventory("sofa", 13, 5, 1));
    CHECK(map.inventoryCount("sofa") == 0);
    // Vertical sofa top row (dy=0 -> ty=5) is walkable behind the headrest; body rows (ty=6..9) are solid
    CHECK(map.isTileWalkable(13, 5));
    CHECK(!map.isTileWalkable(13, 6));
    CHECK(!map.isTileWalkable(14, 9));
    // Overlapping newly placed sofa fails
    map.addInventory("plant", 1);
    CHECK(!map.canPlaceItem("plant", 13, 6, 0).ok);

    // Tall furniture at ty=2 (back wall/floor) and ty>=3, but NOT at ty=1
    map.addInventory("bookshelf", 2);
    CHECK(!map.canPlaceItem("bookshelf", 8, 1, 0).ok);
    CHECK(map.canPlaceItem("bookshelf", 8, 2, 0).ok);
    CHECK(map.placeFromInventory("bookshelf", 8, 2, 0));
    CHECK(map.canPlaceItem("bookshelf", 4, 5, 0).ok);
    CHECK(map.placeFromInventory("bookshelf", 4, 5, 0));

    // Tabletop placement on counter + removePlacedToInventory returns counter AND items on top
    map.addInventory("counter", 1);
    map.addInventory("lamp", 1);
    map.addInventory("food_cake", 1);
    CHECK(map.placeFromInventory("counter", 13, 10, 0));
    const loft::PlacedItem* placedCounter = nullptr;
    for (const auto& pi : map.placedItems()) {
        if (pi.catalogId == "counter" && pi.tx == 13 && pi.ty == 10) {
            placedCounter = &pi;
            break;
        }
    }
    CHECK(placedCounter != nullptr);
    const std::string counterUid = placedCounter ? placedCounter->uid : "";

    auto resLamp = map.canPlaceItem("lamp", 13, 10, 0);
    CHECK(resLamp.ok && resLamp.onSurface && resLamp.parentUid == counterUid);
    CHECK(map.placeFromInventory("lamp", 13, 10, 0));
    // Second tabletop on the exact same left slot on top of counter fails
    CHECK(!map.canPlaceItem("food_cake", 13, 10, 0).ok);
    // Right middle slot on the same 4x2 counter succeeds
    auto resCake = map.canPlaceItem("food_cake", 15, 10, 0);
    CHECK(resCake.ok && resCake.onSurface && resCake.parentUid == counterUid);
    CHECK(map.placeFromInventory("food_cake", 15, 10, 0));

    const int invCounterBefore = map.inventoryCount("counter");
    const int invLampBefore = map.inventoryCount("lamp");
    const int invCakeBefore = map.inventoryCount("food_cake");
    CHECK(map.removePlacedToInventory(counterUid));
    CHECK(map.findPlacedByUid(counterUid) == nullptr);
    CHECK(map.inventoryCount("counter") == invCounterBefore + 1);
    CHECK(map.inventoryCount("lamp") == invLampBefore + 1);
    CHECK(map.inventoryCount("food_cake") == invCakeBefore + 1);
    CHECK(map.isTileWalkable(13, 10));
    CHECK(map.isTileWalkable(14, 10));

    // Verify new lamp variants are registered with light emitters
    const auto* tripodSpec = loft::findFurnitureSpec("lamp_tripod");
    const auto* neonSpec = loft::findFurnitureSpec("lamp_neon");
    CHECK(tripodSpec != nullptr && tripodSpec->light.enabled && loft::isLampId(tripodSpec->id));
    CHECK(neonSpec != nullptr && neonSpec->light.enabled && loft::isLampId(neonSpec->id));
}

void testLoftEconomyAndPersistence() {
    loft::LoftMap map;
    const int startGold = map.wallet().gold;
    CHECK(startGold == 2100);

    // Economy: +1 Gold per full minute of active usage
    CHECK(!map.recordActiveUsageSeconds(0, "Menus"));
    CHECK(!map.recordActiveUsageSeconds(59, "Halo Infinite"));
    CHECK(map.wallet().gold == startGold);
    CHECK(map.wallet().transactions.empty());

    CHECK(map.recordActiveUsageSeconds(1, "Halo Infinite")); // reaches 60s
    CHECK(map.wallet().gold == startGold + 1);
    CHECK(map.wallet().transactions.size() == 1);
    CHECK(map.wallet().transactions[0].delta == 1);
    CHECK(map.wallet().transactions[0].currency == loft::Currency::Gold);

    CHECK(map.recordActiveUsageSeconds(120, "Forza Horizon 5")); // +2 min -> +2 Gold
    CHECK(map.wallet().gold == startGold + 3);

    // Minigame win reward: +5 Gold
    CHECK(!map.awardMinigameWinGold(0, "PSBox Cards (UNO)"));
    CHECK(!map.awardMinigameWinGold(-5, "PSBox Cards (UNO)"));
    CHECK(map.awardMinigameWinGold(loft::kMinigameWinGold, "PSBox Cards (UNO)"));
    CHECK(map.wallet().gold == startGold + 8);
    CHECK(map.wallet().transactions.back().delta == 5);
    CHECK(map.wallet().transactions.back().currency == loft::Currency::Gold);

    // Unowned room style & avatar config detection + checkoutCart
    loft::RoomStyle draftStyle = map.roomStyle();
    draftStyle.floorPattern = "checker";    // 250 Gold
    draftStyle.wallPattern = "cyberGrid";   // 150 Gold
    draftStyle.windowDecor = "blinds";      // 180 Gold
    auto styleCart = map.unownedInRoomStyle(draftStyle);
    CHECK(styleCart.size() == 3);

    loft::AvatarConfig draftAvatar = map.avatarConfig();
    draftAvatar.hairStyle = "long";         // 180 Gold
    draftAvatar.eyeStyle = "wide";          // Free (independent of mouth & accessories!)
    draftAvatar.mouthStyle = "happy";       // Free (mix-and-match mouth!)
    draftAvatar.accessoryStyle = "glasses"; // 80 Gold (moved to independent Accessories layer)
    draftAvatar.outfitStyle = "cyber";      // 60 Gold (per preset color!)
    draftAvatar.outfitColor = ui::rgba(0x3b, 0x82, 0xf6); // Azul Royal preset
    draftAvatar.shoeStyle = "boots";        // 75 Gold
    auto avatarCart = map.unownedInAvatarConfig(draftAvatar);
    CHECK(avatarCart.size() == 4);

    // Insufficient funds check leaves wallet untouched
    std::vector<loft::CartEntry> tooExpensive = {
        {"furn", "arcade_kart", "Fliperama Kart", loft::Currency::Gold, 999999, 1}
    };
    const int goldBeforeFail = map.wallet().gold;
    CHECK(!map.checkoutCart(tooExpensive));
    CHECK(map.wallet().gold == goldBeforeFail);

    // Checkout style + avatar carts (total: 250+150+180 + 180+80+60+75 = 975 Gold)
    std::vector<loft::CartEntry> combined = styleCart;
    combined.insert(combined.end(), avatarCart.begin(), avatarCart.end());
    CHECK(map.checkoutCart(combined));
    CHECK(map.wallet().gold == goldBeforeFail - 975);
    CHECK(map.unownedInRoomStyle(draftStyle).empty());
    CHECK(map.unownedInAvatarConfig(draftAvatar).empty());

    // Furniture purchase goes to inventory
    const int plantsBefore = map.inventoryCount("plant");
    CHECK(map.checkoutCart({{"furn", "plant", "Planta Monstera", loft::Currency::Gold, 120, 2}}));
    CHECK(map.inventoryCount("plant") == plantsBefore + 2);

    // JSON roundtrip (omits legacy "points" key)
    map.roomStyle() = draftStyle;
    map.avatarConfig() = draftAvatar;
    map.wallet().roomLightOn = true;
    map.wallet().p2pRoomCode = "PSBX-9A7K";
    const std::string dumped = map.saveToJson();
    CHECK(!dumped.empty());
    CHECK(dumped.find("\"points\"") == std::string::npos);

    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromJson(dumped));
    CHECK(reloaded.wallet().gold == map.wallet().gold);
    CHECK(reloaded.wallet().totalPlaySeconds == map.wallet().totalPlaySeconds);
    CHECK(reloaded.wallet().roomLightOn == true);
    CHECK(reloaded.wallet().p2pRoomCode == "PSBX-9A7K");
    CHECK(reloaded.wallet().transactions.size() == map.wallet().transactions.size());
    CHECK(reloaded.roomStyle() == draftStyle);
    CHECK(reloaded.avatarConfig() == draftAvatar);
    CHECK(reloaded.placedItems().size() == map.placedItems().size());
    CHECK(reloaded.inventoryCount("plant") == plantsBefore + 2);
    CHECK(reloaded.isOptionUnlocked("floor", "checker"));
    CHECK(reloaded.isOutfitColorUnlocked("cyber", ui::rgba(0x3b, 0x82, 0xf6)));
    CHECK(!reloaded.isOutfitColorUnlocked("cyber", ui::rgba(0x10, 0xb9, 0x81))); // Other colors remain locked!
}

void testLoftPerColorOutfitEconomy() {
    loft::LoftMap map;
    map.wallet().gold = 7000;

    // 1. Hoodie is 100% FREE across all 16 presets AND any arbitrary custom HSL RGB color
    loft::AvatarConfig cfg = map.avatarConfig();
    cfg.outfitStyle = "hoodie";
    cfg.outfitColor = ui::rgba(0x12, 0xAB, 0x34); // Arbitrary custom HSL green
    CHECK(map.isOutfitAllColorsUnlocked("hoodie"));
    CHECK(map.isOutfitColorUnlocked("hoodie", cfg.outfitColor));
    CHECK(map.unownedInAvatarConfig(cfg).empty());

    // 2. Paid outfit (e.g. "jacket" = 150P/color) unlocks STRICTLY per purchased color
    const ui::Color blue = ui::rgba(0x3b, 0x82, 0xf6);
    const ui::Color green = ui::rgba(0x10, 0xb9, 0x81);
    const ui::Color customHsl = ui::rgba(0x99, 0x22, 0xee);

    cfg.outfitStyle = "jacket";
    cfg.outfitColor = blue;
    auto cartBlue = map.unownedInAvatarConfig(cfg);
    CHECK(cartBlue.size() == 1);
    CHECK(cartBlue[0].kind == "outfit_color");
    CHECK(cartBlue[0].unitPrice == 150);
    CHECK(map.checkoutCart(cartBlue));

    CHECK(map.isOutfitColorUnlocked("jacket", blue));
    CHECK(!map.isOutfitColorUnlocked("jacket", green));
    CHECK(!map.isOutfitColorUnlocked("jacket", customHsl));
    CHECK(!map.isOutfitAllColorsUnlocked("jacket"));
    CHECK(map.countOwnedOutfitPresetColors("jacket") == 1);

    // 3. Picking a custom HSL special color charges the discounted All-Colors Bundle (50% off 16 colors = 8x = 1200P)
    //    and unlocks ALL 16 preset colors + ALL 16.7M HSL colors forever!
    cfg.outfitColor = customHsl;
    auto cartAll = map.unownedInAvatarConfig(cfg);
    CHECK(cartAll.size() == 1);
    CHECK(cartAll[0].kind == "outfit_all");
    CHECK(cartAll[0].unitPrice == 150 * 8);
    CHECK(map.checkoutCart(cartAll));

    CHECK(map.isOutfitAllColorsUnlocked("jacket"));
    CHECK(map.isOutfitColorUnlocked("jacket", blue));
    CHECK(map.isOutfitColorUnlocked("jacket", green));
    CHECK(map.isOutfitColorUnlocked("jacket", customHsl));
    CHECK(map.isOutfitColorUnlocked("jacket", ui::rgba(0x77, 0x88, 0x11)));
    CHECK(map.countOwnedOutfitPresetColors("jacket") == 16);
    CHECK(map.unownedInAvatarConfig(cfg).empty());

    // 4. Persists cleanly across JSON save/reload
    const std::string saved = map.saveToJson();
    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromJson(saved));
    CHECK(reloaded.isOutfitAllColorsUnlocked("jacket"));
    CHECK(reloaded.isOutfitColorUnlocked("jacket", customHsl));
    CHECK(!reloaded.isOutfitAllColorsUnlocked("tee"));
}

void testLoftAvatarMechanics() {
    loft::LoftMap map;
    loft::LoftAvatar av;

    // 1. Sliding collision against top wall (ty < 3 is solid, so min foot Y is 3*32 + 6 = 102)
    av.resetPosition(8.5f * loft::kTileSize, 3.0f * loft::kTileSize + 8.0f, loft::Facing::Up);
    const float startX = av.x();
    ui::NavInput diagWall;
    diagWall.stickX = 0.7f;
    diagWall.stickY = -0.7f;
    for (int i = 0; i < 20; ++i) {
        av.update(1.0f / 60.0f, diagWall, map);
    }
    CHECK(av.x() > startX + 10.0f);                 // slid along X!
    CHECK(av.y() >= 3.0f * loft::kTileSize + 6.0f - 0.01f); // stayed out of top wall

    // Sliding collision against left wall (tx == 0 is solid, min foot X is 1*32 + 10 = 42)
    av.resetPosition(1.0f * loft::kTileSize + 12.0f, 5.5f * loft::kTileSize, loft::Facing::Left);
    const float startY = av.y();
    ui::NavInput diagLeft;
    diagLeft.stickX = -0.7f;
    diagLeft.stickY = 0.7f;
    for (int i = 0; i < 20; ++i) {
        av.update(1.0f / 60.0f, diagLeft, map);
    }
    CHECK(av.y() > startY + 10.0f);                 // slid along Y!
    CHECK(av.x() >= 1.0f * loft::kTileSize + 10.0f - 0.01f);

    // 2. Sitting on all 3 sofa slots across all 4 rotations aligns facing()
    for (int rot = 0; rot < 4; ++rot) {
        loft::PlacedItem sofa{"test_sofa", "sofa", 8, 10, rot, false, "", -1};
        const auto p0 = loft::sofaSeatWorldPos(sofa, 0);
        const auto p1 = loft::sofaSeatWorldPos(sofa, 1);
        const auto p2 = loft::sofaSeatWorldPos(sofa, 2);

        // Sit near slot 0 -> picks slot 0
        av.resetPosition(p0.x, p0.y + 12.0f, loft::Facing::Up);
        CHECK(av.sitOnSofa(sofa));
        CHECK(av.isSitting());
        CHECK(av.seatSlot() == 0);
        CHECK(av.facing() == static_cast<loft::Facing>(rot));
        CHECK(std::fabs(av.x() - p0.x) < 0.01f && std::fabs(av.y() - p0.y) < 0.01f);

        // Sit near slot 1 while slot 1 is occupied by peer? Try sit near slot 1 unoccupied first
        av.standUp();
        av.resetPosition(p1.x, p1.y + 12.0f, loft::Facing::Down);
        CHECK(av.sitOnSofa(sofa));
        CHECK(av.seatSlot() == 1);
        CHECK(av.facing() == static_cast<loft::Facing>(rot));
        CHECK(std::fabs(av.x() - p1.x) < 0.01f && std::fabs(av.y() - p1.y) < 0.01f);

        // Sit near slot 2 while peer occupies slot 1
        av.standUp();
        av.resetPosition(p2.x, p2.y + 12.0f, loft::Facing::Left);
        CHECK(av.sitOnSofa(sofa, sofa.uid, 1));
        CHECK(av.seatSlot() == 2);
        CHECK(av.facing() == static_cast<loft::Facing>(rot));
        CHECK(std::fabs(av.x() - p2.x) < 0.01f && std::fabs(av.y() - p2.y) < 0.01f);

        // Moving automatically stands the avatar up
        ui::NavInput moveOut;
        moveOut.down = true;
        av.update(1.0f / 60.0f, moveOut, map);
        CHECK(!av.isSitting());
    }

    // 3. tryHoldConsumable blocks duplicate same item, allows different item
    av.clearConsumable();
    CHECK(!av.heldConsumable().active());
    CHECK(av.tryHoldConsumable("food_pizza", "food", ui::rgba(245, 158, 11)));
    CHECK(av.heldConsumable().active());
    CHECK(!av.tryHoldConsumable("food_pizza", "food", ui::rgba(245, 158, 11))); // same blocked
    CHECK(av.tryHoldConsumable("fridge_drink", "drink", ui::rgba(56, 189, 248))); // different allowed
    CHECK(av.heldConsumable().catalogId == "fridge_drink");

    // Expiration clears hold
    ui::NavInput idle;
    av.update(loft::kConsumableHoldSeconds + 1.0f, idle, map);
    CHECK(!av.heldConsumable().active());
    CHECK(av.tryHoldConsumable("fridge_drink", "drink", ui::rgba(56, 189, 248)));
}

void testUnoEngine() {
    loft::cards::UnoEngine uno(0x12345678u);
    uno.startNewGame(4);
    CHECK(uno.numPlayers() == 4);
    CHECK(uno.currentPlayer() == 0);
    CHECK(!uno.isGameOver());
    CHECK(uno.winner() == -1);
    for (int p = 0; p < 4; ++p) {
        CHECK(uno.getHand(p).size() == 7);
    }

    // Verify invalid play check and valid play progression
    const auto& p0Hand = uno.getHand(0);
    int firstPlayable = -1;
    int firstUnplayable = -1;
    for (int i = 0; i < static_cast<int>(p0Hand.size()); ++i) {
        if (uno.canPlayCard(0, i)) {
            if (firstPlayable < 0) firstPlayable = i;
        } else {
            if (firstUnplayable < 0) firstUnplayable = i;
        }
    }
    if (firstUnplayable >= 0) {
        CHECK(!uno.playCard(0, firstUnplayable));
    }
    if (firstPlayable >= 0) {
        CHECK(uno.playCard(0, firstPlayable, loft::cards::CardColor::Blue));
        CHECK(uno.getHand(0).size() == 6);
    } else {
        uno.drawCard(0);
        CHECK(uno.getHand(0).size() == 8);
    }

    // Step bots until back to Player 0 or game over
    if (!uno.isGameOver() && uno.currentPlayer() > 0) {
        CHECK(uno.stepBotTurn());
        uno.updateBots();
        CHECK(uno.isGameOver() || uno.currentPlayer() == 0);
    }

    // Play out full match until a winner is reached
    int safetyTurns = 0;
    while (!uno.isGameOver() && safetyTurns < 1000) {
        ++safetyTurns;
        if (uno.currentPlayer() == 0) {
            const auto& hand = uno.getHand(0);
            int pick = -1;
            for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
                if (uno.canPlayCard(0, i)) {
                    pick = i;
                    break;
                }
            }
            if (pick >= 0) {
                CHECK(uno.playCard(0, pick, loft::cards::CardColor::Green));
            } else {
                uno.drawCard(0);
            }
        }
        uno.updateBots();
    }
    CHECK(uno.isGameOver());
    CHECK(uno.winner() >= 0 && uno.winner() < 4);
    CHECK(uno.getHand(uno.winner()).empty());
}

void testLoftAppUiAndRendering() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::Canvas canvas(1920, 1080);

    // 1. Direct openLoft() + close via Circle
    app.setProfile("TesterTag", "", "1000");
    app.showHome();
    CHECK(app.screen() == ui::Screen::Home);

    app.openLoft();
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.loftScreen() != nullptr);
    CHECK(app.loftScreen()->map().wallet().gamertag == "TesterTag");
    app.render(canvas, 1000);
    CHECK(canvasVaried(canvas));

    ui::NavInput back;
    back.back = true;
    back.nowMs = 1100;
    app.handle(back);
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(!app.loftScreen()->isOpened());

    // 2. R1 navigation: GamePass -> Library -> Consoles -> Loft
    ui::NavInput r1;
    r1.r1 = true;
    r1.nowMs = 1200;
    app.handle(r1);
    CHECK(app.screen() == ui::Screen::Home && app.tab() == ui::Tab::Library);
    app.handle(r1);
    CHECK(app.screen() == ui::Screen::Home && app.tab() == ui::Tab::Consoles);
    app.handle(r1);
    CHECK(app.screen() == ui::Screen::Loft);

    // Exit back to Home, then test L1 from GamePass -> Loft
    app.handle(back);
    CHECK(app.screen() == ui::Screen::Home);
    app.showTab(ui::Tab::GamePass);
    ui::NavInput l1;
    l1.l1 = true;
    l1.nowMs = 1300;
    app.handle(l1);
    CHECK(app.screen() == ui::Screen::Loft);
    app.handle(back);
    CHECK(app.screen() == ui::Screen::Home);

    // 3. Top-bar 4th tab ("Loft") mouse click opens Loft
    {
        const char* labels[4] = {
            ui::tr(ui::Str::TabGamePass),
            ui::tr(ui::Str::YourGames),
            ui::tr(ui::Str::TabConsoles),
            "Loft",
        };
        constexpr int kPx = 22, kPad = 26, kGap = 12;
        int widths[4], total = 0;
        for (int i = 0; i < 4; ++i) {
            widths[i] = fonts.semibold.measure(labels[i], kPx) + 2 * kPad;
            total += widths[i] + (i ? kGap : 0);
        }
        int tabX = (1920 - total) / 2;
        for (int i = 0; i < 3; ++i) tabX += widths[i] + kGap;
        const float loftCenterX = static_cast<float>(tabX + widths[3] / 2);
        app.onMouseDown(loftCenterX, 72.0f, 1);
        CHECK(app.screen() == ui::Screen::Loft);
    }

    // 4. Exercise every LoftScreen mode through AppUi::handle + AppUi::render
    auto* loft = app.loftScreen();
    CHECK(loft != nullptr);

    auto openStartMenuAndPick = [&](int downSteps) {
        loft->setMode(loft::LoftScreen::Mode::Explore);
        ui::NavInput opt;
        opt.options = true;
        opt.nowMs = 2000;
        app.handle(opt);
        CHECK(loft->mode() == loft::LoftScreen::Mode::StartMenu);
        app.render(canvas, 2050);
        CHECK(canvasVaried(canvas));

        ui::NavInput down;
        down.down = true;
        for (int i = 0; i < downSteps; ++i) app.handle(down);
        ui::NavInput acc;
        acc.accept = true;
        app.handle(acc);
    };

    // Inventory mode (0)
    openStartMenuAndPick(0);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Inventory);
    app.render(canvas, 2100);
    CHECK(canvasVaried(canvas));

    // Design mode (1) + zoom-out render
    openStartMenuAndPick(1);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Design);
    for (uint64_t t = 2200; t <= 2700; t += 50) {
        app.render(canvas, t);
    }
    CHECK(canvasVaried(canvas));

    // Shop mode (2) + all kShopTabCount (10) category tabs
    openStartMenuAndPick(2);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Shop);
    for (int tabIdx = 0; tabIdx < loft::kShopTabCount; ++tabIdx) {
        CHECK(loft->shopTab() == tabIdx);
        app.render(canvas, static_cast<uint64_t>(2800 + tabIdx * 50));
        CHECK(canvasVaried(canvas));
        ui::NavInput nextTab;
        nextTab.r1 = true;
        app.handle(nextTab);
    }

    // AvatarEditor mode (3)
    openStartMenuAndPick(3);
    CHECK(loft->mode() == loft::LoftScreen::Mode::AvatarEditor);
    app.render(canvas, 3000);
    CHECK(canvasVaried(canvas));

    // Multiplayer mode (4)
    openStartMenuAndPick(4);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Multiplayer);
    app.render(canvas, 3100);
    CHECK(canvasVaried(canvas));

    // Settings mode (5)
    openStartMenuAndPick(5);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Settings);
    const bool lightBefore = loft->map().wallet().roomLightOn;
    ui::NavInput acc;
    acc.accept = true;
    app.handle(acc);
    CHECK(loft->map().wallet().roomLightOn != lightBefore);
    app.render(canvas, 3200);
    CHECK(canvasVaried(canvas));

    // TrophyWall & UnoGame render checks
    loft->setMode(loft::LoftScreen::Mode::TrophyWall);
    app.render(canvas, 3300);
    CHECK(canvasVaried(canvas));

    loft->setMode(loft::LoftScreen::Mode::UnoGame);
    app.render(canvas, 3400);
    CHECK(canvasVaried(canvas));

    // StartMenu -> Sair do Loft (6) exits back to Home
    openStartMenuAndPick(6);
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(!app.loftScreen()->isOpened());
}

void testLoftWalkAnimationCyclesContinuously() {
    ui::Fonts fonts;
    loft::LoftScreen screen(fonts);
    screen.open("/tmp/psbox_loft_walk_anim_test.json", "WalkTester");
    // Place avatar in open walkable floor area
    screen.avatar().resetPosition(13.5f * loft::kTileSize, 8.5f * loft::kTileSize, loft::Facing::Down);

    uint8_t seenBeats = 0;
    uint64_t t = 1000;
    // Simulate real 60 FPS game loop: handleInput(t) interleaved with render-time update(t + 2)
    for (int f = 0; f < 60; ++f) {
        ui::NavInput moveNav{};
        moveNav.nowMs = t;
        moveNav.stickX = 1.0f;  // walk right across open floor
        if (f >= 30) {
            moveNav.stickX = -1.0f;  // walk back left so we never hit a wall
        }
        screen.handleInput(moveNav);
        screen.update(t + 2);  // render-time update must NOT reset walk animPhase_!
        CHECK(screen.avatar().isMoving());
        constexpr float kTwoPi = 6.2831853f;
        const int beat = static_cast<int>(std::floor((screen.avatar().animPhase() / kTwoPi) * 8.0f)) & 7;
        seenBeats |= static_cast<uint8_t>(1u << beat);
        t += 16;
    }
    // All 8 walk frames (0..7) must have been reached during ~1 second of walking!
    CHECK(seenBeats == 0xFFu);

    // Releasing movement input must cleanly return to idle after the brief grace window
    ui::NavInput idleNav{};
    idleNav.nowMs = t;
    screen.handleInput(idleNav);
    for (int f = 0; f < 10; ++f) {
        t += 20;
        screen.update(t);
    }
    CHECK(!screen.avatar().isMoving());
    CHECK(screen.avatar().animPhase() == 0.0f);
}

void writeCanvasPpm(const ui::Canvas& c, const std::string& path) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return;
    f << "P6\n" << c.width() << " " << c.height() << "\n255\n";
    const uint32_t* px = c.data();
    const size_t n = static_cast<size_t>(c.width()) * static_cast<size_t>(c.height());
    std::vector<uint8_t> rgb(n * 3);
    for (size_t i = 0; i < n; ++i) {
        const uint32_t p = px[i];
        rgb[i * 3 + 0] = static_cast<uint8_t>(p & 0xFFu);
        rgb[i * 3 + 1] = static_cast<uint8_t>((p >> 8) & 0xFFu);
        rgb[i * 3 + 2] = static_cast<uint8_t>((p >> 16) & 0xFFu);
    }
    f.write(reinterpret_cast<const char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
}

void testLoftStoolSeatingFourSides() {
    ui::Fonts fonts;
    loft::LoftMap map;
    map.wallet().roomLightOn = true;  // Full bright for clean inspection
    loft::LoftRenderer renderer;

    // Match default gamer avatar look (spiky hair + headset + dark hoodie + shorts + sneakers)
    loft::AvatarConfig cfg = map.avatarConfig();
    cfg.hairStyle = "spiky";
    cfg.hairColor = ui::rgba(30, 58, 138);
    cfg.accessoryStyle = "headset";
    cfg.outfitStyle = "hoodie";
    cfg.outfitColor = ui::rgba(38, 42, 54);
    cfg.pantsStyle = "shorts";
    cfg.pantsColor = ui::rgba(34, 38, 48);
    cfg.shoeStyle = "sneakers";
    cfg.shoeColor = ui::rgba(46, 52, 66);

    // Find starter table_wood and its 4 surrounding stools (N, S, W, E)
    const loft::PlacedItem* table = nullptr;
    const loft::PlacedItem* stoolN = nullptr;
    const loft::PlacedItem* stoolS = nullptr;
    const loft::PlacedItem* stoolW = nullptr;
    const loft::PlacedItem* stoolE = nullptr;
    for (const auto& it : map.placedItems()) {
        if (it.catalogId == "table_wood") table = &it;
    }
    CHECK(table != nullptr);
    for (const auto& it : map.placedItems()) {
        if (it.catalogId != "stool_wood") continue;
        if (it.ty == table->ty - 1) stoolN = &it;
        else if (it.ty == table->ty + 2) stoolS = &it;
        else if (it.tx == table->tx - 1) stoolW = &it;
        else if (it.tx == table->tx + 3) stoolE = &it;
    }
    CHECK(stoolN != nullptr && stoolS != nullptr && stoolW != nullptr && stoolE != nullptr);

    const char* qaDir = std::getenv("PSBOX_LOFT_SEAT_QA_DIR");
    ui::Canvas canvas(640, 480, ui::rgba(14, 18, 28));
    constexpr float kQaZoom = 2.0f;
    const float focusX = (static_cast<float>(table->tx) + 1.5f) * loft::kTileSize;
    const float focusY = (static_cast<float>(table->ty) + 1.0f) * loft::kTileSize;
    const float camX = focusX - (static_cast<float>(canvas.width()) * 0.5f) / kQaZoom;
    const float camY = focusY - (static_cast<float>(canvas.height()) * 0.5f) / kQaZoom;

    auto renderShot = [&](const std::string& tag, const loft::LoftAvatar& av) {
        std::unordered_map<std::string, uint8_t> sides;
        if (av.isSitting()) {
            const auto adj = map.findAdjacentRoundTableSide(av.x(), av.y());
            if (!adj.tableUid.empty()) sides[adj.tableUid] |= adj.sideBit;
        }
        canvas.clear(ui::rgba(14, 18, 28));
        renderer.renderRoom(canvas, fonts, map, av, map.roomStyle(), cfg, camX, camY, kQaZoom, 1.0f, false, {}, &sides);
        CHECK(canvasVaried(canvas));
        if (qaDir && qaDir[0] != '\0') {
            writeCanvasPpm(canvas, std::string(qaDir) + "/" + tag + ".ppm");
        }
    };

    // 1. Empty table + 4 stools
    {
        loft::LoftAvatar av;
        av.resetPosition(20.0f * loft::kTileSize, 10.0f * loft::kTileSize, loft::Facing::Down);
        renderShot("0_empty", av);
    }

    // 2. Sit on North, South, West (row tbl.ty), East (row tbl.ty)
    struct Case {
        const char* name;
        const loft::PlacedItem* stool;
        loft::Facing expectedFacing;
    };
    const Case cases[] = {
        {"1_north", stoolN, loft::Facing::Down},
        {"2_south", stoolS, loft::Facing::Up},
        {"3_west_row0", stoolW, loft::Facing::Right},
        {"4_east_row0", stoolE, loft::Facing::Left},
    };
    for (const auto& c : cases) {
        loft::LoftAvatar av;
        av.resetPosition(camX, camY, loft::Facing::Down);
        CHECK(av.sitOnSofa(*c.stool));
        const auto adj = map.findAdjacentRoundTableSide(av.x(), av.y());
        CHECK(adj.tableUid == table->uid);
        CHECK(adj.faceTable == c.expectedFacing);
        av.setFacing(adj.faceTable);
        renderShot(c.name, av);
    }

    // 3. Also move East stool to row tbl.ty + 1 (like user's layout) and add a standalone stool to test all 3 standalone facings
    for (auto& it : map.placedItems()) {
        if (it.uid == stoolE->uid) {
            it.ty = table->ty + 1;
        }
    }
    const loft::PlacedItem* stoolE2 = map.findPlacedByUid(stoolE->uid);
    CHECK(stoolE2 != nullptr);
    {
        loft::LoftAvatar av;
        CHECK(av.sitOnSofa(*stoolE2));
        const auto adj = map.findAdjacentRoundTableSide(av.x(), av.y());
        CHECK(adj.tableUid == table->uid && adj.faceTable == loft::Facing::Left);
        av.setFacing(adj.faceTable);
        renderShot("5_east_row1", av);
    }

    // Standalone stool away from round tables
    loft::PlacedItem solo{"qa_solo_stool", "stool_wood", 15, 9, 0, false, "", -1};
    map.placedItems().push_back(solo);
    const loft::PlacedItem* soloPtr = map.findPlacedByUid("qa_solo_stool");
    CHECK(soloPtr != nullptr);
    const float soloCamX = 15.5f * loft::kTileSize - (static_cast<float>(canvas.width()) * 0.5f) / kQaZoom;
    const float soloCamY = 9.0f * loft::kTileSize - (static_cast<float>(canvas.height()) * 0.5f) / kQaZoom;
    for (const auto& sf : {std::pair<const char*, loft::Facing>{"6_solo_front", loft::Facing::Down},
                           std::pair<const char*, loft::Facing>{"7_solo_back", loft::Facing::Up},
                           std::pair<const char*, loft::Facing>{"8_solo_side", loft::Facing::Left}}) {
        loft::LoftAvatar av;
        CHECK(av.sitOnSofa(*soloPtr));
        av.setFacing(sf.second);
        canvas.clear(ui::rgba(14, 18, 28));
        renderer.renderRoom(canvas, fonts, map, av, map.roomStyle(), cfg, soloCamX, soloCamY, kQaZoom, 1.0f, false);
        CHECK(canvasVaried(canvas));
        if (qaDir && qaDir[0] != '\0') {
            writeCanvasPpm(canvas, std::string(qaDir) + "/" + sf.first + ".ppm");
        }
    }
}

void testLoftFurnitureColorEconomyAndChairs() {
    // 1. Verify all new chubby stools and rotatable backrest chairs in catalog
    for (const char* sid : {"stool_wood", "stool_casino", "stool_leather", "stool_classic", "stool_scandi", "stool_neon", "stool_cyber"}) {
        const auto* sp = loft::findFurnitureSpec(sid);
        CHECK(sp != nullptr && loft::isStoolId(sid) && sp->seatCount == 1 && sp->colorChannels >= 1);
    }
    for (const char* cid : {"chair_cafe", "chair_lounge", "chair_gamer"}) {
        const auto* sp = loft::findFurnitureSpec(cid);
        CHECK(sp != nullptr && loft::isChairId(cid) && sp->rotatable && sp->seatCount == 1 && sp->colorChannels >= 1);
    }
    const auto* tCas = loft::findFurnitureSpec("table_casino");
    const auto* tNeo = loft::findFurnitureSpec("table_neon");
    CHECK(tCas != nullptr && tCas->colorChannels == 1);
    CHECK(tNeo != nullptr && tNeo->colorChannels == 2);

    // 2. Variant key roundtrip & pricing (standard preset = 1x, custom HSL = 1.5x)
    const ui::Color winePreset = ui::rgba(0xdc, 0x26, 0x26); // Vermelho Rubi preset
    const ui::Color whitePreset = ui::rgba(0xe2, 0xe8, 0xf0); // Branco Neve preset
    const ui::Color customPink = ui::rgba(0xff, 0x37, 0xa5);  // Custom HSL pink
    CHECK(loft::furnitureCustomColorPrice(*tCas, 0, 0) == tCas->price);
    CHECK(loft::furnitureCustomColorPrice(*tCas, winePreset, 0) == tCas->price);
    CHECK(loft::furnitureCustomColorPrice(*tCas, customPink, 0) == tCas->price + tCas->price / 2);
    CHECK(loft::furnitureCustomColorPrice(*tNeo, whitePreset, customPink) == tNeo->price + tNeo->price / 2);

    const std::string k1 = loft::encodeFurnitureVariantKey("table_casino", winePreset, 0);
    const std::string k2 = loft::encodeFurnitureVariantKey("table_neon", whitePreset, customPink);
    std::string outId;
    ui::Color oc1 = 0, oc2 = 0;
    CHECK(loft::decodeFurnitureVariantKey(k1, outId, oc1, oc2) && outId == "table_casino" && oc1 == winePreset && oc2 == 0);
    CHECK(loft::decodeFurnitureVariantKey(k2, outId, oc1, oc2) && outId == "table_neon" && oc1 == whitePreset && oc2 == customPink);

    // 3. Purchase colored variants -> place -> JSON roundtrip -> pickup back preserving exact variant key!
    loft::LoftMap map;
    map.wallet().gold = 7000;
    CHECK(map.checkoutCart({
        {"furn", "table_casino", "Mesa Cassino (Rubi)", loft::Currency::Gold, tCas->price, 1, winePreset, 0},
        {"furn", "table_neon", "Mesa Neon (Branco+Rosa)", loft::Currency::Gold,
         loft::furnitureCustomColorPrice(*tNeo, whitePreset, customPink), 1, whitePreset, customPink},
        {"furn", "chair_gamer", "Cadeira Gamer", loft::Currency::Gold, 95, 1, whitePreset, ui::rgba(0xdc, 0x26, 0x26)},
    }));
    CHECK(map.inventoryCount(k1) == 1);
    CHECK(map.inventoryCount(k2) == 1);
    const std::string kGamer = loft::encodeFurnitureVariantKey("chair_gamer", whitePreset, ui::rgba(0xdc, 0x26, 0x26));
    CHECK(map.inventoryCount(kGamer) == 1);

    CHECK(map.placeFromInventory(k1, 16, 4, 0));
    CHECK(map.placeFromInventory(kGamer, 15, 5, 1));
    CHECK(map.inventoryCount(k1) == 0);
    CHECK(map.inventoryCount(kGamer) == 0);

    // JSON persistence roundtrip
    const std::string saved = map.saveToJson();
    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromJson(saved));
    const loft::PlacedItem* placedCas = nullptr;
    const loft::PlacedItem* placedGamer = nullptr;
    for (const auto& it : reloaded.placedItems()) {
        if (it.catalogId == "table_casino") placedCas = &it;
        if (it.catalogId == "chair_gamer") placedGamer = &it;
    }
    CHECK(placedCas != nullptr && placedCas->primaryColor == winePreset && placedCas->secondaryColor == 0);
    CHECK(placedGamer != nullptr && placedGamer->primaryColor == whitePreset && placedGamer->secondaryColor == ui::rgba(0xdc, 0x26, 0x26));
    CHECK(placedGamer->rot == 1);
    CHECK(reloaded.inventoryCount(k2) == 1);

    // Pickup returns exact color variant key to inventory!
    CHECK(reloaded.removePlacedToInventory(placedCas->uid));
    CHECK(reloaded.inventoryCount(k1) == 1);

    // 4. Optional live visual QA screenshots of colored tables, chubby stools, 4-dir backrest chairs & ShopPreview UI!
    const char* qaDir = std::getenv("PSBOX_LOFT_FURN_QA_DIR");
    if (qaDir && qaDir[0] != '\0') {
        ui::Fonts fonts;
        fonts.load("assets/fonts");
        loft::LoftRenderer renderer;
        loft::AvatarConfig cfg = map.avatarConfig();
        cfg.hairStyle = "spiky";
        cfg.hairColor = ui::rgba(30, 58, 138);
        cfg.accessoryStyle = "headset";
        cfg.outfitStyle = "hoodie";
        cfg.outfitColor = ui::rgba(38, 42, 54);
        cfg.pantsStyle = "shorts";
        cfg.pantsColor = ui::rgba(34, 38, 48);
        cfg.shoeStyle = "sneakers";
        cfg.shoeColor = ui::rgba(46, 52, 66);

        // Build clean showcase room with colored tables, chubby stools, and 4-dir backrest chairs!
        loft::LoftMap qaMap;
        qaMap.wallet().roomLightOn = true;
        qaMap.placedItems().clear();
        // Table 1 (left): Wine Casino Table + 4 Emerald/Wine chubby stools + Poker
        qaMap.placedItems().push_back({"t_cas", "table_casino", 4, 6, 0, false, "", -1, winePreset, 0});
        qaMap.placedItems().push_back({"g_pkr", "game_poker", 4, 6, 0, true, "t_cas", -1});
        qaMap.placedItems().push_back({"s_cas_n", "stool_casino", 5, 5, 0, false, "", -1, winePreset, 0});
        qaMap.placedItems().push_back({"s_cas_s", "stool_leather", 5, 8, 0, false, "", -1, 0, 0});
        qaMap.placedItems().push_back({"s_cas_w", "stool_classic", 3, 7, 0, false, "", -1, 0, 0});
        qaMap.placedItems().push_back({"s_cas_e", "stool_scandi", 7, 7, 0, false, "", -1, ui::rgba(0x10, 0xb9, 0x81), 0});

        // Table 2 (center): White+HotPink Neon Table + 4 Rotatable Gamer Chairs (N=Down, S=Up, W=Right, E=Left)!
        qaMap.placedItems().push_back({"t_neo", "table_neon", 11, 6, 0, false, "", -1, whitePreset, customPink});
        qaMap.placedItems().push_back({"g_tcg", "game_tcg", 11, 6, 0, true, "t_neo", -1});
        qaMap.placedItems().push_back({"c_gam_n", "chair_gamer", 12, 5, 2, false, "", -1, whitePreset, customPink});
        qaMap.placedItems().push_back({"c_gam_s", "chair_gamer", 12, 8, 0, false, "", -1, whitePreset, customPink});
        qaMap.placedItems().push_back({"c_gam_w", "chair_gamer", 10, 7, 1, false, "", -1, 0, ui::rgba(0x8b, 0x5c, 0xf6)});
        qaMap.placedItems().push_back({"c_gam_e", "chair_gamer", 14, 7, 3, false, "", -1, 0, 0});

        // Table 3 (right): Classic Wood Table + Cafe & Lounge 4-dir Backrest Chairs!
        qaMap.placedItems().push_back({"t_wd", "table_wood", 18, 6, 0, false, "", -1});
        qaMap.placedItems().push_back({"g_uno", "game_uno", 18, 6, 0, true, "t_wd", -1});
        qaMap.placedItems().push_back({"c_caf_n", "chair_cafe", 19, 5, 2, false, "", -1, ui::rgba(0x3b, 0x82, 0xf6), 0});
        qaMap.placedItems().push_back({"c_caf_s", "chair_cafe", 19, 8, 0, false, "", -1, ui::rgba(0x3b, 0x82, 0xf6), 0});
        qaMap.placedItems().push_back({"c_lng_w", "chair_lounge", 17, 7, 1, false, "", -1, ui::rgba(0x10, 0xb9, 0x81), 0});
        qaMap.placedItems().push_back({"c_lng_e", "chair_lounge", 21, 7, 3, false, "", -1, 0, 0});

        qaMap.rebuildColliders();

        ui::Canvas cFull(1280, 720, ui::rgba(14, 18, 28));
        loft::LoftAvatar av;
        av.resetPosition(12.5f * loft::kTileSize, 11.0f * loft::kTileSize, loft::Facing::Up);
        // Full panorama shot (room light ON)
        {
            const float z = 1.55f;
            const float cx = 12.5f * loft::kTileSize - (1280.0f * 0.5f) / z;
            const float cy = 7.0f * loft::kTileSize - (720.0f * 0.5f) / z;
            renderer.renderRoom(cFull, fonts, qaMap, av, qaMap.roomStyle(), cfg, cx, cy, z, 1.0f, false);
            writeCanvasPpm(cFull, std::string(qaDir) + "/0_panorama_bright.ppm");
        }
        // Dynamic lighting shot showing pink floor glow from White+Pink Neon Table!
        {
            qaMap.wallet().roomLightOn = false;
            const float z = 1.55f;
            const float cx = 12.5f * loft::kTileSize - (1280.0f * 0.5f) / z;
            const float cy = 7.0f * loft::kTileSize - (720.0f * 0.5f) / z;
            renderer.renderRoom(cFull, fonts, qaMap, av, qaMap.roomStyle(), cfg, cx, cy, z, 1.0f, false);
            writeCanvasPpm(cFull, std::string(qaDir) + "/1_panorama_neon_glow.ppm");
            qaMap.wallet().roomLightOn = true;
        }

        // Sit on every 4-direction chair (Gamer N/S/W/E, Cafe N/S, Lounge W/E)
        ui::Canvas cSeat(640, 480, ui::rgba(14, 18, 28));
        constexpr float kz = 2.0f;
        auto snapChair = [&](const char* fname, const char* uid, float ftx, float fty) {
            const auto* it = qaMap.findPlacedByUid(uid);
            CHECK(it != nullptr);
            loft::LoftAvatar a;
            CHECK(a.sitOnSofa(*it));
            const float cx = ftx * loft::kTileSize - (640.0f * 0.5f) / kz;
            const float cy = fty * loft::kTileSize - (480.0f * 0.5f) / kz;
            renderer.renderRoom(cSeat, fonts, qaMap, a, qaMap.roomStyle(), cfg, cx, cy, kz, 1.0f, false);
            writeCanvasPpm(cSeat, std::string(qaDir) + "/" + fname + ".ppm");
        };
        snapChair("2_gamer_n", "c_gam_n", 12.5f, 7.0f);
        snapChair("3_gamer_s", "c_gam_s", 12.5f, 7.0f);
        snapChair("4_gamer_w", "c_gam_w", 12.5f, 7.0f);
        snapChair("5_gamer_e", "c_gam_e", 12.5f, 7.0f);
        snapChair("6_cafe_n",  "c_caf_n", 19.5f, 7.0f);
        snapChair("7_cafe_s",  "c_caf_s", 19.5f, 7.0f);
        snapChair("8_lounge_w","c_lng_w", 19.5f, 7.0f);
        snapChair("9_lounge_e","c_lng_e", 19.5f, 7.0f);

        // Capture live ShopPreview UI modal for table_neon (2 color channels!) and chair_gamer (2 channels + Girar!)
        loft::LoftScreen scr(fonts);
        scr.open("/tmp/psbox_loft_furn_qa_profile.json", "ColorQA");
        scr.setMode(loft::LoftScreen::Mode::Shop);
        // Navigate to table_neon and chair_gamer in Shop tab 0 (Todos, 3-column grid)
        auto shopItems = loft::furnitureCatalog();
        int idxNeon = -1, idxGamer = -1;
        int mobIdx = 0;
        for (const auto& s : shopItems) {
            if (s.id == "table_neon") idxNeon = mobIdx;
            if (s.id == "chair_gamer") idxGamer = mobIdx;
            ++mobIdx;
        }
        auto captureShopItem = [&](int targetIdx, const char* fname, int right1, int right2, bool spin) {
            scr.setMode(loft::LoftScreen::Mode::Shop);
            const int targetRow = targetIdx / 3;
            const int targetCol = targetIdx % 3;
            for (int r = 0; r < targetRow; ++r) {
                ui::NavInput n{}; n.down = true; n.nowMs = 1000 + r * 20;
                scr.handleInput(n);
            }
            for (int c = 0; c < targetCol; ++c) {
                ui::NavInput n{}; n.right = true; n.nowMs = 2000 + c * 20;
                scr.handleInput(n);
            }
            ui::NavInput openN{}; openN.accept = true; openN.nowMs = 3000;
            scr.handleInput(openN);
            // Pick color on channel 1
            for (int i = 0; i < right1; ++i) {
                ui::NavInput n{}; n.right = true; n.nowMs = 3100 + i * 20;
                scr.handleInput(n);
            }
            // Move down to channel 2 & pick color
            if (right2 > 0) {
                ui::NavInput dwn{}; dwn.down = true; dwn.nowMs = 3500;
                scr.handleInput(dwn);
                for (int i = 0; i < right2; ++i) {
                    ui::NavInput n{}; n.right = true; n.nowMs = 3600 + i * 20;
                    scr.handleInput(n);
                }
            }
            if (spin) {
                ui::NavInput sp{}; sp.r1 = true; sp.nowMs = 4000;
                scr.handleInput(sp);
            }
            ui::Canvas cUi(1920, 1080, ui::rgba(14, 18, 28));
            scr.render(cUi, 4100);
            writeCanvasPpm(cUi, std::string(qaDir) + "/" + fname + ".ppm");
        };
        if (idxNeon >= 0) captureShopItem(idxNeon, "10_shop_table_neon", 7, 16, false);
        if (idxGamer >= 0) captureShopItem(idxGamer, "11_shop_chair_gamer", 7, 13, false);
    }
}

void testLoftDrinkSixPacksAndAtlases() {
    static const char* kDrinkIds[12] = {
        "drink_soda_cola", "drink_soda_orange", "drink_soda_lime", "drink_soda_blue",
        "drink_juice_orange", "drink_juice_grape", "drink_juice_strawberry", "drink_juice_tropical",
        "drink_energy_neon", "drink_energy_silver", "drink_energy_volt", "drink_energy_blaze",
    };

    for (const char* id : kDrinkIds) {
        CHECK(loft::isDrinkSixPackId(id));
        const loft::FurnitureSpec* spec = loft::findFurnitureSpec(id);
        CHECK(spec != nullptr);
        CHECK(spec->currency == loft::Currency::Gold);
        CHECK(spec->price == 50);
        CHECK(spec->consumable.enabled);
        CHECK(spec->consumable.maxUses == 6);
        CHECK(spec->consumable.kind == "drink");
        CHECK(spec->tabletop);
        CHECK(spec->interactive);
        CHECK(!spec->collides);
    }
    CHECK(!loft::isDrinkSixPackId("drink_pack"));
    CHECK(!loft::isDrinkSixPackId("food_pizza"));

    // Verify visual depletion: usesLeft 6 -> 5 -> 4 -> 3 -> 2 -> 1 each produce distinct rendered frames
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftRenderer renderer;
    loft::LoftMap map;
    const loft::RoomStyle style = map.roomStyle();

    auto renderSinglePack = [&](const std::string& id, int usesLeft) {
        ui::Canvas c(160, 160, ui::rgba(36, 44, 62));
        loft::PlacedItem it;
        it.uid = "qa_pack";
        it.catalogId = id;
        it.tx = 6;
        it.ty = 6;
        it.onSurface = false;
        it.usesLeft = usesLeft;
        renderer.drawPlacedFurniture(c, &fonts, it, map, style, 44, 64, 64, 0.0f, 255);
        return c;
    };
    auto diffPixels = [](const ui::Canvas& a, const ui::Canvas& b) -> int {
        int diff = 0;
        const size_t n = static_cast<size_t>(a.width()) * static_cast<size_t>(a.height());
        for (size_t i = 0; i < n; ++i) {
            if (a.data()[i] != b.data()[i]) ++diff;
        }
        return diff;
    };

    ui::Canvas prev = renderSinglePack("drink_soda_cola", 6);
    for (int u = 5; u >= 1; --u) {
        ui::Canvas cur = renderSinglePack("drink_soda_cola", u);
        CHECK(diffPixels(prev, cur) > 30);
        prev = std::move(cur);
    }

    // All 3 drink categories render distinctly from the multi-atlas spritesheet
    ui::Canvas cCola = renderSinglePack("drink_soda_cola", 6);
    ui::Canvas cJuice = renderSinglePack("drink_juice_strawberry", 6);
    ui::Canvas cEnergy = renderSinglePack("drink_energy_neon", 6);
    CHECK(diffPixels(cCola, cJuice) > 80);
    CHECK(diffPixels(cCola, cEnergy) > 80);
    CHECK(diffPixels(cJuice, cEnergy) > 80);

    // Verify hold & eat arm animations render distinct frames across standing, sitting, and walking
    {
        loft::AvatarConfig acfg;
        acfg.outfitStyle = "hoodie";
        acfg.outfitColor = ui::rgba(59, 130, 246);
        auto renderAv = [&](loft::Facing f, bool moving, bool sitting, const loft::HeldConsumable* hc) {
            ui::Canvas c(160, 220, ui::rgba(28, 34, 48));
            renderer.drawModularAvatar(c, &fonts, 80, 176, 1.8f, acfg, f, moving ? 1.5f : 0.0f, moving, sitting, hc, "", false);
            return c;
        };
        loft::HeldConsumable hcHold;
        hcHold.catalogId = "drink_soda_cola";
        hcHold.kind = "drink";
        hcHold.remainSec = 60.0f;
        hcHold.sipping = false;
        loft::HeldConsumable hcEat = hcHold;
        hcEat.sipping = true;

        for (loft::Facing f : {loft::Facing::Down, loft::Facing::Left, loft::Facing::Right, loft::Facing::Up}) {
            CHECK(diffPixels(renderAv(f, false, false, nullptr), renderAv(f, false, false, &hcHold)) > 15);
            CHECK(diffPixels(renderAv(f, false, false, &hcHold), renderAv(f, false, false, &hcEat)) > 15);
            CHECK(diffPixels(renderAv(f, false, true,  &hcHold), renderAv(f, false, true,  &hcEat)) > 15);
            CHECK(diffPixels(renderAv(f, true,  false, &hcHold), renderAv(f, true,  false, &hcEat)) > 15);
        }
    }

    // Optional live visual QA dump
    if (const char* qaDir = std::getenv("PSBOX_LOFT_DRINKS_QA_DIR"); qaDir && qaDir[0] != '\0') {
        loft::LoftMap qaMap;
        qaMap.placedItems().clear();
        qaMap.wallet().roomLightOn = true;

        auto addItem = [&](const char* uid, const char* cat, int tx, int ty,
                           bool onSurface = false, const char* parentUid = "", int usesLeft = -1) {
            loft::PlacedItem it;
            it.uid = uid;
            it.catalogId = cat;
            it.tx = tx;
            it.ty = ty;
            it.onSurface = onSurface;
            it.parentUid = parentUid;
            it.usesLeft = usesLeft;
            qaMap.placedItems().push_back(it);
        };

        // Top row: 3 counters displaying drink_soda_cola depleting 6 -> 5 -> 4 -> 3 -> 2 -> 1
        addItem("cnt1", "counter", 3, 4);
        addItem("cnt2", "counter", 8, 4);
        addItem("cnt3", "counter", 13, 4);
        addItem("cola6", "drink_soda_cola", 4, 4, true, "cnt1", 6);
        addItem("cola5", "drink_soda_cola", 6, 4, true, "cnt1", 5);
        addItem("cola4", "drink_soda_cola", 9, 4, true, "cnt2", 4);
        addItem("cola3", "drink_soda_cola", 11, 4, true, "cnt2", 3);
        addItem("cola2", "drink_soda_cola", 14, 4, true, "cnt3", 2);
        addItem("cola1", "drink_soda_cola", 16, 4, true, "cnt3", 1);

        // Bottom row: round tables & counters with juices, sodas, and energy drinks at varied counts
        addItem("tbl1", "table_wood", 3, 7);
        addItem("jstr6", "drink_juice_strawberry", 4, 8, true, "tbl1", 6);

        addItem("tbl2", "table_neon", 7, 7);
        addItem("eneo6", "drink_energy_neon", 8, 8, true, "tbl2", 6);

        addItem("cnt4", "counter", 11, 7);
        addItem("jora3", "drink_juice_orange", 12, 7, true, "cnt4", 3);
        addItem("eslv4", "drink_energy_silver", 14, 7, true, "cnt4", 4);

        addItem("tbl3", "table_casino", 16, 7);
        addItem("sblu5", "drink_soda_blue", 17, 8, true, "tbl3", 5);
        qaMap.rebuildColliders();

        loft::AvatarConfig cfg;
        cfg.hairStyle = "bob";
        cfg.hairColor = ui::rgba(32, 48, 86);
        cfg.outfitStyle = "hoodie";
        cfg.outfitColor = ui::rgba(36, 44, 62);
        cfg.pantsStyle = "jeans";
        cfg.pantsColor = ui::rgba(30, 41, 59);
        cfg.shoeStyle = "sneakers";
        cfg.shoeColor = ui::rgba(226, 232, 240);

        loft::LoftAvatar av;
        av.resetPosition(10.5f * loft::kTileSize, 11.4f * loft::kTileSize, loft::Facing::Down);
        av.tryHoldConsumable("drink_soda_cola", "drink", ui::rgba(220, 38, 38));

        ui::Canvas cRoom(1280, 720, ui::rgba(14, 18, 28));
        const float z = 1.95f;
        const float cx = 10.8f * loft::kTileSize - (1280.0f * 0.5f) / z;
        const float cy = 7.4f * loft::kTileSize - (720.0f * 0.5f) / z;
        renderer.renderRoom(cRoom, fonts, qaMap, av, qaMap.roomStyle(), cfg, cx, cy, z, 1.0f, false);
        writeCanvasPpm(cRoom, std::string(qaDir) + "/0_sixpack_depletion_room.ppm");

        // Close-up grid of avatar holding & sipping soda, juice, energy, and pizza across outfits/poses
        ui::Canvas cHeld(1280, 520, ui::rgba(28, 34, 48));
        struct HeldPose {
            const char* itemId;
            const char* kind;
            const char* outfit;
            ui::Color outfitCol;
            const char* hair;
            loft::Facing facing;
            bool sipping;
            bool sitting;
            bool walking;
        };
        const HeldPose poses[16] = {
            // Row 1: Hoodie across all 4 directions (Hold vs Eat)
            {"drink_soda_cola",        "drink", "hoodie", ui::rgba(36, 44, 62),   "bob",    loft::Facing::Down,  false, false, false},
            {"drink_soda_cola",        "drink", "hoodie", ui::rgba(36, 44, 62),   "bob",    loft::Facing::Down,  true,  false, false},
            {"drink_juice_strawberry", "drink", "hoodie", ui::rgba(36, 44, 62),   "bob",    loft::Facing::Right, false, false, false},
            {"drink_juice_strawberry", "drink", "hoodie", ui::rgba(36, 44, 62),   "bob",    loft::Facing::Right, true,  false, false},
            {"drink_energy_neon",      "drink", "hoodie", ui::rgba(36, 44, 62),   "bob",    loft::Facing::Left,  false, false, false},
            {"drink_energy_neon",      "drink", "hoodie", ui::rgba(36, 44, 62),   "bob",    loft::Facing::Left,  true,  false, false},
            {"drink_soda_cola",        "drink", "hoodie", ui::rgba(36, 44, 62),   "bob",    loft::Facing::Up,    false, false, false},
            {"drink_soda_cola",        "drink", "hoodie", ui::rgba(36, 44, 62),   "bob",    loft::Facing::Up,    true,  false, false},
            // Row 2: Tee+Pizza, Kimono+Juice, LongHair+Dress+Energy, Cyber Sit Hold/Eat, Jacket Walk Eat
            {"food_pizza",             "food",  "tee",    ui::rgba(220, 38, 38),  "spiky",  loft::Facing::Down,  false, false, false},
            {"food_pizza",             "food",  "tee",    ui::rgba(220, 38, 38),  "spiky",  loft::Facing::Down,  true,  false, false},
            {"drink_juice_orange",     "drink", "kimono", ui::rgba(124, 58, 237), "ponytail", loft::Facing::Right, false, false, false},
            {"drink_juice_orange",     "drink", "kimono", ui::rgba(124, 58, 237), "ponytail", loft::Facing::Right, true,  false, false},
            {"drink_energy_volt",      "drink", "dress",  ui::rgba(16, 185, 129), "long",   loft::Facing::Down,  true,  false, false},
            {"drink_soda_blue",        "drink", "cyber",  ui::rgba(59, 130, 246), "spiky",  loft::Facing::Right, false, true,  false},
            {"drink_soda_blue",        "drink", "cyber",  ui::rgba(59, 130, 246), "spiky",  loft::Facing::Right, true,  true,  false},
            {"drink_soda_cola",        "drink", "jacket", ui::rgba(217, 119, 6),  "spiky",  loft::Facing::Left,  true,  false, true},
        };
        for (int i = 0; i < 16; ++i) {
            const int col = i % 8;
            const int row = i / 8;
            const int cellX = col * 160;
            const int cellY = row * 260;
            cHeld.fillRect({cellX + 8, cellY + 12, 144, 236}, ui::rgba(42, 52, 70), 10);
            loft::AvatarConfig pcfg = cfg;
            pcfg.outfitStyle = poses[i].outfit;
            pcfg.outfitColor = poses[i].outfitCol;
            pcfg.hairStyle = poses[i].hair;
            loft::HeldConsumable hc;
            hc.catalogId = poses[i].itemId;
            hc.kind = poses[i].kind;
            hc.remainSec = 60.0f;
            hc.sipping = poses[i].sipping;
            renderer.drawModularAvatar(cHeld, &fonts, cellX + 80, cellY + 200, 2.0f, pcfg,
                                       poses[i].facing, poses[i].walking ? 1.6f : 0.0f,
                                       poses[i].walking, poses[i].sitting, &hc, "", false);
        }
        writeCanvasPpm(cHeld, std::string(qaDir) + "/1_held_drinks_chibi.ppm");

        // ShopPreview strip for 3 drink types (Cola, Strawberry Juice, Neon Energy)
        ui::Canvas cShop(1080, 360, ui::rgba(18, 22, 34));
        renderer.drawShopItemPreview(cShop, fonts, {0, 0, 360, 360}, qaMap, "furniture", "drink_soda_cola", 1.0f);
        renderer.drawShopItemPreview(cShop, fonts, {360, 0, 360, 360}, qaMap, "furniture", "drink_juice_strawberry", 1.0f);
        renderer.drawShopItemPreview(cShop, fonts, {720, 0, 360, 360}, qaMap, "furniture", "drink_energy_neon", 1.0f);
        writeCanvasPpm(cShop, std::string(qaDir) + "/2_shop_preview_drinks.ppm");

        // 32-frame walking audit across ALL 4 directions & all 8 walk frames (hold + eat)
        ui::Canvas cWalk(1280, 960, ui::rgba(28, 34, 48));
        constexpr float kTwoPi = 6.2831853f;
        struct WalkRow { loft::Facing facing; const char* itemId; };
        const WalkRow wrows[4] = {
            {loft::Facing::Up,    "drink_soda_cola"},
            {loft::Facing::Down,  "drink_soda_cola"},
            {loft::Facing::Left,  "drink_energy_neon"},
            {loft::Facing::Right, "drink_juice_strawberry"},
        };
        for (int r = 0; r < 4; ++r) {
            for (int fIdx = 0; fIdx < 8; ++fIdx) {
                const int cx = fIdx * 160;
                const int cy = r * 240;
                cWalk.fillRect({cx + 6, cy + 8, 148, 224}, ui::rgba(40, 50, 68), 8);
                loft::HeldConsumable hc;
                hc.catalogId = wrows[r].itemId;
                hc.kind = "drink";
                hc.remainSec = 60.0f;
                hc.sipping = (fIdx >= 4);
                const float phase = (static_cast<float>(fIdx) + 0.25f) * (kTwoPi / 8.0f);
                renderer.drawModularAvatar(cWalk, &fonts, cx + 80, cy + 190, 1.9f, cfg,
                                           wrows[r].facing, phase, true, false, &hc, "", false);
            }
        }
        writeCanvasPpm(cWalk, std::string(qaDir) + "/3_walk_all_dirs_hold_eat.ppm");

        // Seated-at-table drinking QA (North, West, East, South — Hold & Eat) proving drink renders ABOVE the table!
        loft::LoftMap tblMap;
        tblMap.placedItems().clear();
        tblMap.wallet().roomLightOn = true;
        tblMap.placedItems().push_back({"tbl", "table_neon", 6, 6, 0, false, "", -1, 0, 0});
        tblMap.placedItems().push_back({"pack", "drink_soda_cola", 7, 7, 0, true, "tbl", 5});
        tblMap.placedItems().push_back({"s_n", "chair_gamer", 7, 5, 2, false, "", -1}); // rot 2 = facing Down
        tblMap.placedItems().push_back({"s_w", "chair_gamer", 5, 7, 1, false, "", -1}); // rot 1 = facing Right
        tblMap.placedItems().push_back({"s_e", "chair_gamer", 9, 7, 3, false, "", -1}); // rot 3 = facing Left
        tblMap.placedItems().push_back({"s_s", "stool_neon",  7, 8, 0, false, "", -1}); // facing Up
        tblMap.rebuildColliders();

        struct SeatShot { const char* uid; const char* drink; bool sip; };
        const SeatShot shots[8] = {
            {"s_n", "drink_soda_cola",        false},
            {"s_n", "drink_soda_cola",        true},
            {"s_w", "drink_juice_strawberry", false},
            {"s_w", "drink_juice_strawberry", true},
            {"s_e", "drink_energy_neon",      false},
            {"s_e", "drink_energy_neon",      true},
            {"s_s", "drink_soda_cola",        false},
            {"s_s", "drink_soda_cola",        true},
        };
        ui::Canvas cSeated(1280, 640, ui::rgba(14, 18, 28));
        constexpr float sz = 2.0f;
        for (int i = 0; i < 8; ++i) {
            const int col = i % 4;
            const int row = i / 4;
            const auto* seat = tblMap.findPlacedByUid(shots[i].uid);
            CHECK(seat != nullptr);
            loft::LoftAvatar a;
            CHECK(a.sitOnSofa(*seat));
            if (std::string(shots[i].uid) == "s_s") a.setFacing(loft::Facing::Up);
            a.tryHoldConsumable(shots[i].drink, "drink", ui::rgba(220, 38, 38));
            if (!shots[i].sip) {
                // Advance past initial 0.8s sip into steady hold phase
                a.tickPassive(0.95f);
            }
            ui::Canvas cell(320, 320, ui::rgba(14, 18, 28));
            const float scx = 7.5f * loft::kTileSize - (320.0f * 0.5f) / sz;
            const float scy = 7.1f * loft::kTileSize - (320.0f * 0.5f) / sz;
            renderer.renderRoom(cell, fonts, tblMap, a, tblMap.roomStyle(), cfg, scx, scy, sz, 1.0f, false);
            for (int y = 0; y < 320; ++y) {
                std::copy(cell.data() + static_cast<size_t>(y) * 320,
                          cell.data() + static_cast<size_t>(y + 1) * 320,
                          cSeated.data() + static_cast<size_t>(row * 320 + y) * 1280 + col * 320);
            }
        }
        writeCanvasPpm(cSeated, std::string(qaDir) + "/4_seated_at_table_drinking.ppm");
    }
}

void testLoftGoldMigrationFromLegacyProfile() {
    // 1. Legacy profile fixture matching loft_profile.json (gold + points -> 1:1 sum, transactions -> Gold)
    const std::string legacyProfileJson = R"json({
        "width": 25,
        "height": 13,
        "tileWidth": 32,
        "tileHeight": 32,
        "nextUidCounter": 120,
        "wallet": {
            "gamertag": "RafaelNGP",
            "gold": 9650,
            "points": 48630,
            "totalPlaySeconds": 47,
            "roomLightOn": false,
            "p2pRoomCode": "",
            "transactions": [
                {"date": "2026-11-20", "description": "Tempo de jogo: UNO (2 min)", "delta": 20, "currency": "points"},
                {"date": "2026-11-21", "description": "Compra: Cadeira Gamer", "delta": -95, "currency": "gold"}
            ]
        }
    })json";
    loft::LoftMap migrated;
    CHECK(migrated.loadFromJson(legacyProfileJson));
    CHECK(migrated.wallet().gamertag == "RafaelNGP");
    CHECK(migrated.wallet().gold == 9650 + 48630);
    CHECK(migrated.wallet().totalPlaySeconds == 47);
    CHECK(migrated.wallet().transactions.size() == 2);
    CHECK(migrated.wallet().transactions[0].currency == loft::Currency::Gold);
    CHECK(migrated.wallet().transactions[1].currency == loft::Currency::Gold);

    // Omission on save & idempotent reload
    const std::string savedJson = migrated.saveToJson();
    CHECK(savedJson.find("\"points\"") == std::string::npos);
    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromJson(savedJson));
    CHECK(reloaded.wallet().gold == 58280);

    // 2. Ultra-legacy profile with only "points" (no "gold" key) must NOT add default 2100
    loft::LoftMap pointsOnly;
    CHECK(pointsOnly.loadFromJson(R"({"wallet":{"points":1200}})"));
    CHECK(pointsOnly.wallet().gold == 1200);

    // 3. Modern Gold-only, empty wallet, and negative clamping
    loft::LoftMap goldOnly;
    CHECK(goldOnly.loadFromJson(R"({"wallet":{"gold":350}})"));
    CHECK(goldOnly.wallet().gold == 350);

    loft::LoftMap emptyWallet;
    CHECK(emptyWallet.loadFromJson(R"({"wallet":{"gamertag":"Min"}})"));
    CHECK(emptyWallet.wallet().gold == 2100);

    loft::LoftMap clampedNeg;
    CHECK(clampedNeg.loadFromJson(R"({"wallet":{"gold":-50,"points":-200}})"));
    CHECK(clampedNeg.wallet().gold == 0);

    // Extreme values (> INT64_MAX/2 each) must clamp pre-addition without signed int64_t overflow UB
    loft::LoftMap clampedExtremeBoth;
    CHECK(clampedExtremeBoth.loadFromJson(R"({"wallet":{"gold":5e18,"points":5e18}})"));
    CHECK(clampedExtremeBoth.wallet().gold == std::numeric_limits<int>::max());

    loft::LoftMap clampedExtremeGold;
    CHECK(clampedExtremeGold.loadFromJson(R"({"wallet":{"gold":5e18}})"));
    CHECK(clampedExtremeGold.wallet().gold == std::numeric_limits<int>::max());

    loft::LoftMap clampedIntBoundary;
    CHECK(clampedIntBoundary.loadFromJson(R"({"wallet":{"gold":2147483647,"points":1}})"));
    CHECK(clampedIntBoundary.wallet().gold == std::numeric_limits<int>::max());

    // 4. Every catalog entry across all catalogs uses Currency::Gold
    for (const auto& f : loft::furnitureCatalog()) CHECK(f.currency == loft::Currency::Gold);
    for (const auto& s : loft::floorPatternsCatalog()) CHECK(s.currency == loft::Currency::Gold);
    for (const auto& s : loft::wallPatternsCatalog()) CHECK(s.currency == loft::Currency::Gold);
    for (const auto& s : loft::windowDecorsCatalog()) CHECK(s.currency == loft::Currency::Gold);
    for (const auto& a : loft::avatarOptionsCatalog()) CHECK(a.currency == loft::Currency::Gold);

    // 5. addActiveUsageMinutes credits 1 Gold/min
    int earned = 0;
    CHECK(!emptyWallet.addActiveUsageMinutes(0, "Streaming", &earned) && earned == 0);
    CHECK(emptyWallet.addActiveUsageMinutes(3, "Streaming", &earned) && earned == 3);
    CHECK(emptyWallet.wallet().gold == 2103);
}

void testActiveUsageGoldAcrossAllScreens() {
    const std::string tmpPath = "/tmp/psbox_test_active_usage_m1.json";
    std::remove(tmpPath.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setLoftProfilePath(tmpPath);
    app.setProfile("ActiveTester", "", "500");

    // 1. Inactive screens (Splash, SignIn, Error, Updating) earn 0 Gold
    app.showSplash("Carregando...");
    CHECK(app.recordActiveUsageMs(60000) == 0);
    app.showSignIn("CODE", "https://example.com");
    CHECK(app.recordActiveUsageMs(60000) == 0);
    app.showError("Erro de rede");
    CHECK(app.recordActiveUsageMs(60000) == 0);
    app.showUpdating("1.8.0");
    CHECK(app.recordActiveUsageMs(60000) == 0);
    CHECK(app.activeUsageTotalSeconds() == 0);
    CHECK(app.activeUsageGold() == 2100);

    // 2. Unfocused, suspended, and Rest Mode (>5000 ms) jumps earn 0 Gold and reset anchor
    app.showHome();
    CHECK(app.stepActiveUsage(1000, true, false) == 0);
    CHECK(app.stepActiveUsage(2000, false, false) == 0); // unfocused
    CHECK(app.stepActiveUsage(62000, true, false) == 0); // regaining focus does not credit gap
    CHECK(app.stepActiveUsage(63000, true, true) == 0);  // suspended
    CHECK(app.stepActiveUsage(123000, true, false) == 0); // resuming from suspend does not credit gap
    CHECK(app.stepActiveUsage(135000, true, false) == 0); // >5000ms Rest Mode jump discarded
    CHECK(app.activeUsageTotalSeconds() == 0);
    CHECK(app.activeUsageGold() == 2100);

    // 3. Active screens before Loft is opened: Home + Details + Settings + Launching (15s each = 60s -> +1 Gold)
    ui::GameTile sampleGame;
    sampleGame.productId = "PROD1";
    sampleGame.titleId = "TEST1";
    sampleGame.name = "Test Game";
    sampleGame.playable = true;
    app.setRows({{"Destaque", {sampleGame}}});
    app.showHome();
    CHECK(app.recordActiveUsageMs(15000) == 0);
    {
        ui::NavInput nav;
        nav.accept = true;
        nav.nowMs = 200000;
        app.handle(nav);
        CHECK(app.screen() == ui::Screen::Details);
        CHECK(app.recordActiveUsageMs(15000) == 0);

        ui::NavInput back;
        back.back = true;
        back.nowMs = 200010;
        app.handle(back);
        CHECK(app.screen() == ui::Screen::Home);

        // Open Settings via options, earn 15s, return to Home
        ui::NavInput opt;
        opt.options = true;
        opt.nowMs = 200020;
        app.handle(opt);
        CHECK(app.screen() == ui::Screen::Settings);
        CHECK(app.recordActiveUsageMs(15000) == 0);
        back.nowMs = 200030;
        app.handle(back);
        CHECK(app.screen() == ui::Screen::Home);
    }
    app.showLaunching(sampleGame, "Iniciando...");
    CHECK(app.screen() == ui::Screen::Launching);
    CHECK(app.recordActiveUsageMs(15000) == 1); // 4 * 15s = 60s -> +1 Gold persisted to tmpPath!
    CHECK(app.activeUsageTotalSeconds() == 60);
    CHECK(app.activeUsageGold() == 2101);

    // 4. Streaming (120s -> +2 Gold) before Loft is ever opened
    app.showStreaming();
    CHECK(app.screen() == ui::Screen::Streaming);
    CHECK(app.recordActiveUsageMs(120000) == 2);
    CHECK(app.activeUsageTotalSeconds() == 180);
    CHECK(app.activeUsageGold() == 2103);

    // 5. Partial minute (35s in Home) -> openLoft merges seamlessly -> 25s in Loft earns +1 Gold
    app.showHome();
    CHECK(app.recordActiveUsageMs(35000) == 0);
    CHECK(app.activeUsageTotalSeconds() == 215);
    app.openLoft(tmpPath);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.loftScreen() != nullptr && app.loftScreen()->isOpened());
    CHECK(app.loftScreen()->map().wallet().totalPlaySeconds == 215);
    CHECK(app.loftScreen()->map().wallet().gold == 2103);
    CHECK(app.recordActiveUsageMs(25000) == 1); // 215 + 25 = 240s -> +1 Gold
    CHECK(app.loftScreen()->map().wallet().gold == 2104);

    // 6. Mode::UnoGame for 60s earns exactly +1 Gold (zero double-counting!)
    app.loftScreen()->setMode(loft::LoftScreen::Mode::UnoGame);
    app.loftScreen()->update(500000);
    app.loftScreen()->update(560000);
    CHECK(app.recordActiveUsageMs(60000) == 1);
    CHECK(app.loftScreen()->map().wallet().gold == 2105);

    // 7. Close Loft -> 60s in Streaming -> 15s residual stays pending until flush -> re-open preserves all
    app.closeLoft();
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(app.loftScreen() != nullptr && !app.loftScreen()->isOpened());
    app.showStreaming();
    CHECK(app.recordActiveUsageMs(60000) == 1);
    CHECK(app.recordActiveUsageMs(15000) == 0); // 15s residual in pendingActiveSeconds_
    CHECK(app.activeUsageTotalSeconds() == 375);
    CHECK(app.loftScreen()->map().wallet().totalPlaySeconds == 300); // closed Loft map not mutated
    {
        loft::LoftMap preFlush;
        CHECK(preFlush.loadFromFile(tmpPath));
        CHECK(preFlush.wallet().totalPlaySeconds == 360);
        CHECK(preFlush.wallet().gold == 2106);
    }
    app.flushActiveUsage();
    app.openLoft(tmpPath);
    CHECK(app.loftScreen()->isOpened());
    CHECK(app.loftScreen()->map().wallet().gold == 2106);
    CHECK(app.loftScreen()->map().wallet().totalPlaySeconds == 375);

    // 8. Profile isolation: openLoft(pathA) -> closeLoft() -> setLoftProfilePath(pathB) writes only to pathB
    const std::string pathB = "/tmp/psbox_test_active_usage_m1_b.json";
    std::remove(pathB.c_str());
    app.closeLoft();
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(!app.loftScreen()->isOpened());

    app.setLoftProfilePath(pathB);
    CHECK(app.activeUsageTotalSeconds() == 0);
    CHECK(app.activeUsageGold() == 2100);
    CHECK(app.recordActiveUsageMs(60000) == 1);
    CHECK(app.recordActiveUsageMs(15000) == 0);
    CHECK(app.activeUsageTotalSeconds() == 75);
    CHECK(app.activeUsageGold() == 2101);
    app.flushActiveUsage();

    loft::LoftMap mapB;
    CHECK(mapB.loadFromFile(pathB));
    CHECK(mapB.wallet().gold == 2101);
    CHECK(mapB.wallet().totalPlaySeconds == 75);

    loft::LoftMap mapA;
    CHECK(mapA.loadFromFile(tmpPath));
    CHECK(mapA.wallet().gold == 2106);
    CHECK(mapA.wallet().totalPlaySeconds == 375);

    std::remove(pathB.c_str());
    std::remove(tmpPath.c_str());
}

void testLoftLifecycleCloseAndWorkerTransitions() {
    const std::string pid = std::to_string(getpid());
    const std::string pathA = "/tmp/psbox_test_loft_lifecycle_a_" + pid + ".json";
    const std::string pathB = "/tmp/psbox_test_loft_lifecycle_b_" + pid + ".json";
    std::remove(pathA.c_str());
    std::remove(pathB.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setProfile("LifecycleTester", "", "100");

    // 1. Open Loft on pathA, verify isLoftExploreMode(), earn +1 Gold (60s), then closeLoft()
    CHECK(!app.isLoftExploreMode());
    app.setLoftProfilePath(pathA);
    app.openLoft(pathA);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.loftScreen() != nullptr && app.loftScreen()->isOpened());
    CHECK(app.isLoftExploreMode());
    app.loftScreen()->setMode(loft::LoftScreen::Mode::StartMenu);
    CHECK(!app.isLoftExploreMode());
    app.loftScreen()->setMode(loft::LoftScreen::Mode::Explore);
    CHECK(app.isLoftExploreMode());
    CHECK(app.recordActiveUsageMs(60000) == 1);
    app.closeLoft();
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(app.loftScreen() != nullptr && !app.loftScreen()->isOpened());
    CHECK(!app.isLoftExploreMode());

    loft::LoftMap checkA;
    CHECK(checkA.loadFromFile(pathA));
    CHECK(checkA.wallet().totalPlaySeconds == 60);
    CHECK(checkA.wallet().gold == 2101);

    // 2. Switching profile via setLoftProfilePath(pathB) after closeLoft() isolates usage & Gold to pathB
    app.setLoftProfilePath(pathB);
    CHECK(app.activeUsageTotalSeconds() == 0);
    CHECK(app.activeUsageGold() == 2100);
    app.showHome();
    CHECK(app.recordActiveUsageMs(60000) == 1);
    CHECK(app.activeUsageTotalSeconds() == 60);
    CHECK(app.activeUsageGold() == 2101);
    app.flushActiveUsage();

    loft::LoftMap checkAAfter;
    CHECK(checkAAfter.loadFromFile(pathA));
    CHECK(checkAAfter.wallet().totalPlaySeconds == 60);
    CHECK(checkAAfter.wallet().gold == 2101);

    loft::LoftMap checkB;
    CHECK(checkB.loadFromFile(pathB));
    CHECK(checkB.wallet().totalPlaySeconds == 60);
    CHECK(checkB.wallet().gold == 2101);

    // 3. Overlay calls (showReport, showToast) must NOT leave Loft
    app.openLoft(pathB);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.loftScreen()->isOpened());
    app.showToast("Toast while in Loft");
    app.showReport("https://example.com", "Report", "Detail");
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.loftScreen()->isOpened());

    // 4. Worker-thread showError() while Screen::Loft saves unsaved in-memory state and closes Loft
    app.loftScreen()->map().wallet().roomLightOn = true;
    CHECK(app.recordActiveUsageMs(30000) == 0); // <60s -> unsaved in memory until leave/close
    app.showError("Simulated worker error");
    CHECK(app.screen() == ui::Screen::Error);
    CHECK(!app.loftScreen()->isOpened());
    CHECK(!app.isLoftExploreMode());

    loft::LoftMap afterError;
    CHECK(afterError.loadFromFile(pathB));
    CHECK(afterError.wallet().totalPlaySeconds == 90);
    CHECK(afterError.wallet().roomLightOn == true);
    CHECK(afterError.wallet().gold == 2101);

    // 5. All other Screen-changing show*() transitions close Loft cleanly
    ui::GameTile g;
    g.productId = "P_LIFE";
    g.titleId = "T_LIFE";
    g.name = "Life Game";
    g.playable = true;

    app.openLoft(pathB);
    CHECK(app.loftScreen()->isOpened());
    app.showSplash("Reloading...");
    CHECK(app.screen() == ui::Screen::Splash && !app.loftScreen()->isOpened());

    app.openLoft(pathB);
    app.showSignIn("CODE1", "https://example.com");
    CHECK(app.screen() == ui::Screen::SignIn && !app.loftScreen()->isOpened());

    app.openLoft(pathB);
    app.showUpdating("1.9.0");
    CHECK(app.screen() == ui::Screen::Updating && !app.loftScreen()->isOpened());

    app.openLoft(pathB);
    app.showDetails(g);
    CHECK(app.screen() == ui::Screen::Details && !app.loftScreen()->isOpened());

    app.openLoft(pathB);
    app.showLaunching(g, "Launching...");
    CHECK(app.screen() == ui::Screen::Launching && !app.loftScreen()->isOpened());

    app.openLoft(pathB);
    app.showStreaming();
    CHECK(app.screen() == ui::Screen::Streaming && !app.loftScreen()->isOpened());

    app.openLoft(pathB);
    app.showRegionRefused("Region blocked");
    CHECK(app.screen() == ui::Screen::Error && !app.loftScreen()->isOpened());

    app.openLoft(pathB);
    app.showPlayError("Play failed", g);
    CHECK(app.screen() == ui::Screen::Error && !app.loftScreen()->isOpened());

    app.openLoft(pathB);
    app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0);
    CHECK(app.screen() == ui::Screen::Home && !app.loftScreen()->isOpened());

    app.openLoft(pathB);
    app.showHome();
    CHECK(app.screen() == ui::Screen::Home && !app.loftScreen()->isOpened());

    std::remove(pathA.c_str());
    std::remove(pathB.c_str());
}

void testLoftConsumablePartialUsesPersistence() {
    const std::string path = "/tmp/psbox_test_m2_f1_uses.json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen screen(fonts);
    screen.open(path, "UsesTester");

    // Place a counter at open tiles (8, 4) and full 6-use food_pizza + drink_soda_cola on top
    auto& map = screen.map();
    map.addInventory("counter", 1);
    map.addInventory("food_pizza", 2);
    map.addInventory("drink_soda_cola", 1);
    CHECK(map.placeFromInventory("counter", 8, 4, 0));
    std::string counterUid;
    for (const auto& p : map.placedItems()) {
        if (p.catalogId == "counter" && p.tx == 8 && p.ty == 4) {
            counterUid = p.uid;
            break;
        }
    }
    CHECK(!counterUid.empty());
    CHECK(map.placeFromInventory("food_pizza", 9, 4, 0));
    CHECK(map.placeFromInventory("drink_soda_cola", 10, 4, 0));

    std::string pizzaUid;
    std::string sodaUid;
    for (const auto& p : map.placedItems()) {
        if (p.catalogId == "food_pizza" && p.tx == 9 && p.ty == 4) pizzaUid = p.uid;
        if (p.catalogId == "drink_soda_cola" && p.tx == 10 && p.ty == 4) sodaUid = p.uid;
    }
    CHECK(!pizzaUid.empty() && !sodaUid.empty());

    // Position avatar facing pizza (9, 4) from north side and consume 2 slices -> usesLeft == 4
    screen.avatar().resetPosition(9.5f * loft::kTileSize, 3.7f * loft::kTileSize, loft::Facing::Down);
    CHECK(screen.interactNearest());
    screen.avatar().clearConsumable();
    CHECK(screen.interactNearest());
    screen.avatar().clearConsumable();

    const loft::PlacedItem* pizza = map.findPlacedByUid(pizzaUid);
    CHECK(pizza != nullptr && pizza->usesLeft == 4);

    // Also decrement soda 3 times -> usesLeft == 3
    screen.avatar().resetPosition(10.5f * loft::kTileSize, 3.7f * loft::kTileSize, loft::Facing::Down);
    for (int i = 0; i < 3; ++i) {
        CHECK(screen.interactNearest());
        screen.avatar().clearConsumable();
    }
    const loft::PlacedItem* soda = map.findPlacedByUid(sodaUid);
    CHECK(soda != nullptr && soda->usesLeft == 3);

    // Remove pizza to inventory -> stored separately as food_pizza@u4 (full food_pizza remains x1)
    CHECK(map.removePlacedToInventory(pizzaUid));
    CHECK(map.findPlacedByUid(pizzaUid) == nullptr);
    CHECK(map.inventoryCount("food_pizza@u4") == 1);
    CHECK(map.inventoryCount("food_pizza") == 1);

    // Removing parent counter must preserve onSurface child soda's usesLeft == 3
    CHECK(map.removePlacedToInventory(counterUid));
    CHECK(map.findPlacedByUid(sodaUid) == nullptr);
    CHECK(map.inventoryCount("drink_soda_cola@u3") == 1);
    CHECK(map.inventoryCount("drink_soda_cola") == 0);

    // JSON save/load roundtrip preserves partial-use keys cleanly
    const std::string savedJson = map.saveToJson();
    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromJson(savedJson));
    CHECK(reloaded.inventoryCount("food_pizza@u4") == 1);
    CHECK(reloaded.inventoryCount("drink_soda_cola@u3") == 1);

    // Re-place partial food_pizza@u4 on open floor tile (7, 6) -> PlacedItem retains usesLeft == 4 (NOT 6)
    CHECK(reloaded.placeFromInventory("food_pizza@u4", 7, 6, 0));
    bool foundPartial = false;
    for (const auto& p : reloaded.placedItems()) {
        if (p.catalogId == "food_pizza" && p.tx == 7 && p.ty == 6) {
            CHECK(p.usesLeft == 4);
            foundPartial = true;
        }
    }
    CHECK(foundPartial);
    CHECK(reloaded.inventoryCount("food_pizza@u4") == 0);

    std::remove(path.c_str());
}

void testLoftFridgeRandomDrinkFree() {
    const std::string path = "/tmp/psbox_test_m2_f2_fridge.json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen screen(fonts);
    screen.open(path, "FridgeTester");

    auto& map = screen.map();
    const int goldBefore = map.wallet().gold;
    const auto invBefore = map.inventory();

    // Default fridge is 2x2 at (21, 2); stand directly in front facing Up
    screen.avatar().resetPosition(21.5f * loft::kTileSize, 4.3f * loft::kTileSize, loft::Facing::Up);

    std::set<std::string> seenDrinks;
    for (int i = 0; i < 16; ++i) {
        CHECK(screen.interactNearest());
        const auto& held = screen.avatar().heldConsumable();
        CHECK(held.active());
        CHECK(held.kind == "drink");
        CHECK(loft::isDrinkSixPackId(held.catalogId));
        CHECK(held.catalogId != "fridge_drink");
        seenDrinks.insert(held.catalogId);
        CHECK(map.wallet().gold == goldBefore);
        CHECK(map.inventory() == invBefore);
        if (i == 0) {
            // Duplicate-hold guard while already holding a drink
            CHECK(screen.interactNearest());
            CHECK(screen.activeToast().find("Termine primeiro") != std::string::npos);
            CHECK(map.wallet().gold == goldBefore);
            CHECK(map.inventory() == invBefore);
        }
        screen.avatar().clearConsumable();
    }
    CHECK(seenDrinks.size() >= 2);

    // Also verify fridge_slim delivers a random drink for free
    map.addInventory("fridge_slim", 1);
    CHECK(map.placeFromInventory("fridge_slim", 14, 2, 0));
    screen.avatar().resetPosition(14.5f * loft::kTileSize, 4.3f * loft::kTileSize, loft::Facing::Up);
    CHECK(screen.interactNearest());
    CHECK(screen.avatar().heldConsumable().active());
    CHECK(loft::isDrinkSixPackId(screen.avatar().heldConsumable().catalogId));
    CHECK(map.wallet().gold == goldBefore);

    std::remove(path.c_str());
}

void testLoftDesignZoomStabilityAndPicker() {
    const std::string path = "/tmp/psbox_test_m2_f3_f4_design.json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");

    // F3: Render across zoom steps from 1.88f down to 1.18f and verify room pixel width/height
    // decrease monotonically without discrete tilePx snapping jitter.
    loft::LoftMap map;
    map.wallet().roomLightOn = true;
    loft::LoftAvatar av;
    av.resetPosition(12.5f * loft::kTileSize, 7.5f * loft::kTileSize, loft::Facing::Down);
    loft::LoftRenderer renderer;
    ui::Canvas canvas(1920, 1080, ui::rgba(0x14, 0x18, 0x22));

    auto measureRoomBounds = [&](float zoom) {
        const float camX = 12.5f * loft::kTileSize - 508.0f / zoom;
        const float camY = 5.4f * loft::kTileSize - 538.0f / zoom;
        renderer.renderRoom(canvas, fonts, map, av, map.roomStyle(), map.avatarConfig(),
                            camX, camY, zoom, 1.0f, true);
        CHECK(canvasVaried(canvas));
        const uint32_t bg = ui::rgba(0x14, 0x18, 0x22);
        const uint32_t* px = canvas.data();
        int minX = canvas.width(), maxX = -1, minY = canvas.height(), maxY = -1;
        for (int y = 0; y < canvas.height(); ++y) {
            for (int x = 0; x < canvas.width(); ++x) {
                if (px[static_cast<size_t>(y) * canvas.width() + x] != bg) {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            }
        }
        return std::pair<int, int>{maxX - minX + 1, maxY - minY + 1};
    };

    int prevW = std::numeric_limits<int>::max();
    int prevH = std::numeric_limits<int>::max();
    for (int step = 0; step <= 14; ++step) {
        const float z = 1.88f - (1.88f - 1.18f) * (static_cast<float>(step) / 14.0f);
        const auto [rw, rh] = measureRoomBounds(z);
        CHECK(rw > 100 && rh > 100);
        CHECK(rw <= prevW && rh <= prevH);
        prevW = rw;
        prevH = rh;
    }

    // F4: Design mode uses Avatar-style thumbnails + swatches + inline HSL picker
    loft::LoftScreen screen(fonts);
    screen.open(path, "DesignTester");
    const int goldBefore = screen.map().wallet().gold;
    const auto savedBefore = screen.map().roomStyle();
    screen.setMode(loft::LoftScreen::Mode::Design);
    for (uint64_t t = 100; t <= 1600; t += 50) {
        screen.update(t);
    }
    screen.render(canvas, 1650);
    CHECK(canvasVaried(canvas));

    // Step right to select unowned floor pattern ("checker") and verify live draft preview
    ui::NavInput nav{};
    nav.right = true;
    screen.handleInput(nav);
    CHECK(screen.map().roomStyle().floorPattern == savedBefore.floorPattern); // Draft only

    // Open inline HSL picker with Square, adjust Hue, confirm
    nav = {};
    nav.square = true;
    screen.handleInput(nav);
    nav = {};
    nav.right = true;
    screen.handleInput(nav);
    screen.render(canvas, 1700);
    CHECK(canvasVaried(canvas));
    nav = {};
    nav.accept = true;
    screen.handleInput(nav);

    // Cancel via back -> restores savedRoomStyle_ without deducting Gold
    nav = {};
    nav.back = true;
    screen.handleInput(nav);
    CHECK(screen.mode() == loft::LoftScreen::Mode::Explore);
    CHECK(screen.map().roomStyle() == savedBefore);
    CHECK(screen.map().wallet().gold == goldBefore);

    // Re-enter Design, select "checker" (index 2 in floorPatternsCatalog), press Options -> ShopPreview -> buy
    screen.setMode(loft::LoftScreen::Mode::Design);
    nav = {};
    nav.right = true; // planks (0) -> herringbone (1) -> checker (2)
    screen.handleInput(nav);
    screen.handleInput(nav);
    nav = {};
    nav.options = true;
    screen.handleInput(nav);
    CHECK(screen.mode() == loft::LoftScreen::Mode::ShopPreview);
    nav = {};
    nav.accept = true;
    screen.handleInput(nav);
    CHECK(screen.map().isOptionUnlocked("floor", "checker"));
    CHECK(screen.map().wallet().gold < goldBefore);

    std::remove(path.c_str());
}

void testLoftShopGridCategoriesAndNavigation() {
    const std::string path = "/tmp/psbox_test_m2_f5_shop.json";
    std::remove(path.c_str());

    // Partition check: every catalog item belongs to one of ShopCategory 1..9
    const auto& cat = loft::furnitureCatalog();
    CHECK(cat.size() == 59);
    std::array<int, loft::kShopTabCount> counts{};
    for (const auto& s : cat) {
        const int c = static_cast<int>(loft::furnitureShopCategory(s));
        CHECK(c >= 1 && c < loft::kShopTabCount);
        counts[static_cast<size_t>(c)]++;
        counts[0]++;
    }
    CHECK(counts[0] == static_cast<int>(cat.size()));
    for (int t = 1; t < loft::kShopTabCount; ++t) {
        CHECK(counts[static_cast<size_t>(t)] > 0);
    }

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen screen(fonts);
    screen.open(path, "ShopTester");
    screen.setMode(loft::LoftScreen::Mode::Shop);

    ui::Canvas canvas(1920, 1080, ui::rgba(10, 14, 22));
    for (int t = 0; t < loft::kShopTabCount; ++t) {
        CHECK(screen.shopTab() == t);
        screen.render(canvas, static_cast<uint64_t>(500 + t * 50));
        CHECK(canvasVaried(canvas));
        ui::NavInput r1{};
        r1.r1 = true;
        screen.handleInput(r1);
    }
    CHECK(screen.shopTab() == 0);

    // 2D grid nav in tab 0 (3 columns): down skips 3 items, right advances 1 -> item index 4
    ui::NavInput down{};
    down.down = true;
    screen.handleInput(down);
    ui::NavInput right{};
    right.right = true;
    screen.handleInput(right);
    ui::NavInput acc{};
    acc.accept = true;
    screen.handleInput(acc);
    CHECK(screen.mode() == loft::LoftScreen::Mode::ShopPreview);

    // Back to Shop, test pointer click on tab 1 (Cadeiras) and card in column 2
    ui::NavInput back{};
    back.back = true;
    screen.handleInput(back);
    CHECK(screen.mode() == loft::LoftScreen::Mode::Shop);
    // Click tab 1 ("Cadeiras") around x=365, y=204 (box={240,130,1440,820}, tab 0 starts x=268 y=188)
    CHECK(screen.handlePointer(365, 204, true, 0));
    CHECK(screen.shopTab() == 1);
    screen.render(canvas, 1000);
    // Click 2nd card in first row of Cadeiras (col 1 -> x ~ 800, y ~ 320)
    CHECK(screen.handlePointer(800, 320, true, 0));
    CHECK(screen.mode() == loft::LoftScreen::Mode::ShopPreview);

    std::remove(path.c_str());
}

void testLoftInventorySellConfirmationAndRules() {
    const std::string path = "/tmp/psbox_test_m2_f6_sell.json";
    std::remove(path.c_str());

    // Unit rules on LoftMap
    loft::LoftMap map;
    map.addInventory("chair_gamer", 1);          // price 95 -> refund 47
    map.addInventory("food_pizza", 1);           // price 60, 6/6 -> refund 30
    map.addInventory("food_pizza@u3", 1);        // price 60, 3/6 -> proportional 50% = 15
    map.addInventory("food_pizza@u0", 1);        // 0 uses -> 0 (non-sellable)
    map.addInventory("nonexistent_free_item", 1);

    CHECK(map.sellRefundForInventoryKey("chair_gamer") == 47);
    CHECK(map.sellRefundForInventoryKey("food_pizza") == 30);
    CHECK(map.sellRefundForInventoryKey("food_pizza@u3") == 15);
    CHECK(map.sellRefundForInventoryKey("food_pizza@u0") == 0);
    CHECK(map.sellRefundForInventoryKey("nonexistent_free_item") == 0);

    int earned = 0;
    CHECK(!map.sellInventoryItem("nonexistent_free_item", earned) && earned == 0);
    CHECK(!map.sellInventoryItem("food_pizza@u0", earned) && earned == 0);
    const int g0 = map.wallet().gold;
    CHECK(map.sellInventoryItem("food_pizza@u3", earned));
    CHECK(earned == 15);
    CHECK(map.wallet().gold == g0 + 15);
    CHECK(map.inventoryCount("food_pizza@u3") == 0);
    CHECK(map.inventoryTotalCountForCatalog("food_pizza") == 2); // full pack + empty pack

    // Integration test with LoftScreen confirmation modal
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen screen(fonts);
    screen.open(path, "SellTester");
    screen.map().addInventory("chair_gamer", 1);
    screen.setMode(loft::LoftScreen::Mode::Inventory);

    // Focus chair_gamer (alphabetical: chair_gamer comes before food_choco and plant)
    const int invGoldBefore = screen.map().wallet().gold;
    const int qtyBefore = screen.map().inventoryCount("chair_gamer");
    CHECK(qtyBefore == 1);

    // Trigger Sell (Square) -> opens confirmation modal; default focus is Cancelar (0)
    ui::NavInput sq{};
    sq.square = true;
    screen.handleInput(sq);
    CHECK(!screen.isInventoryWalkActive()); // Walking blocked while Sell modal is open!

    ui::Canvas canvas(1920, 1080, ui::rgba(10, 14, 22));
    screen.render(canvas, 500);
    CHECK(canvasVaried(canvas));

    // Pressing Accept immediately (on safe default Cancelar) or Back MUST preserve item & Gold
    ui::NavInput acc{};
    acc.accept = true;
    screen.handleInput(acc);
    CHECK(screen.isInventoryWalkActive());
    CHECK(screen.map().inventoryCount("chair_gamer") == qtyBefore);
    CHECK(screen.map().wallet().gold == invGoldBefore);

    // Open Sell again -> Cancel via Back -> still preserved
    screen.handleInput(sq);
    ui::NavInput back{};
    back.back = true;
    screen.handleInput(back);
    CHECK(screen.map().inventoryCount("chair_gamer") == qtyBefore);
    CHECK(screen.map().wallet().gold == invGoldBefore);

    // Open Sell again -> move right to Confirmar Venda (1) -> Accept -> removes item & credits 47 Gold
    screen.handleInput(sq);
    ui::NavInput right{};
    right.right = true;
    screen.handleInput(right);
    screen.handleInput(acc);
    CHECK(screen.isInventoryWalkActive());
    CHECK(screen.map().inventoryCount("chair_gamer") == 0);
    CHECK(screen.map().wallet().gold == invGoldBefore + 47);

    std::remove(path.c_str());
}

void testLoftPcControlsEscAndInventoryWalk() {
    const std::string path = "/tmp/psbox_test_m2_f7_pc.json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setLoftProfilePath(path);
    app.showHome();
    app.openLoft(path);
    CHECK(app.screen() == ui::Screen::Loft);
    auto* loft = app.loftScreen();
    CHECK(loft != nullptr);

    // F7a: Esc (nav.back + nav.esc) in Explore opens StartMenu without closing Loft
    ui::NavInput esc{};
    esc.back = true;
    esc.esc = true;
    esc.nowMs = 100;
    app.handle(esc);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(loft->mode() == loft::LoftScreen::Mode::StartMenu);
    CHECK(!loft->wantsClose());

    // Second Esc in StartMenu returns to Explore
    esc.nowMs = 200;
    app.handle(esc);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Explore);

    // Circle/(B) (nav.back = true, nav.esc = false) in Explore still exits Loft to Home
    ui::NavInput circle{};
    circle.back = true;
    circle.esc = false;
    circle.nowMs = 300;
    app.handle(circle);
    CHECK(app.screen() == ui::Screen::Home);

    // Re-open Loft, enter Inventory (F7b)
    app.openLoft(path);
    loft = app.loftScreen();
    loft->setMode(loft::LoftScreen::Mode::Inventory);
    CHECK(app.isLoftInventoryMode());

    // Move avatar with stickX (+1.0f right into open floor) while !carryingActive_
    const float startX = loft->avatar().x();
    uint64_t t = 1000;
    for (int f = 0; f < 16; ++f) {
        ui::NavInput walk{};
        walk.stickX = 1.0f;
        walk.nowMs = t;
        app.handle(walk);
        t += 33;
    }
    CHECK(loft->avatar().x() > startX + 20.0f);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Inventory);

    // Start carrying an inventory item -> stickX walks avatar, while D-pad arrows step carrying tile
    ui::NavInput acc{};
    acc.accept = true;
    acc.nowMs = t;
    app.handle(acc);
    t += 33;
    const float carryStartX = loft->avatar().x();
    for (int f = 0; f < 10; ++f) {
        ui::NavInput walk{};
        walk.stickX = -1.0f;
        walk.nowMs = t;
        app.handle(walk);
        t += 33;
    }
    CHECK(loft->avatar().x() < carryStartX - 10.0f);

    // Esc while carrying cancels carry and stays in Inventory; second Esc exits to Explore
    esc.nowMs = t;
    app.handle(esc);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Inventory);
    esc.nowMs = t + 50;
    app.handle(esc);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Explore);

    std::remove(path.c_str());
}

void testUnoBotTurnEventsAndAnimations() {
    // 1. UnoEngine stepBotTurn(UnoTurnEvent&) & lastEvent() verification
    {
        loft::cards::UnoEngine uno(0x12345678u);
        uno.startNewGame(4);
        const auto& p0Hand = uno.getHand(0);
        int playable = -1;
        for (int i = 0; i < static_cast<int>(p0Hand.size()); ++i) {
            if (uno.canPlayCard(0, i)) {
                playable = i;
                break;
            }
        }
        loft::cards::UnoTurnEvent p0Ev{};
        if (playable >= 0) {
            CHECK(uno.playCard(0, playable, loft::cards::CardColor::Blue, &p0Ev));
            CHECK(p0Ev.valid);
            CHECK(p0Ev.actingPlayer == 0);
            CHECK(p0Ev.action == loft::cards::UnoTurnAction::PlayCard);
        } else {
            uno.drawCard(0, &p0Ev);
            CHECK(p0Ev.valid);
            CHECK(p0Ev.actingPlayer == 0);
            CHECK(p0Ev.action == loft::cards::UnoTurnAction::DrawAndPass);
        }
        CHECK(uno.lastEvent().valid && uno.lastEvent().actingPlayer == 0);

        int botSteps = 0;
        while (!uno.isGameOver() && uno.currentPlayer() > 0 && botSteps < 32) {
            const int expectedBot = uno.currentPlayer();
            loft::cards::UnoTurnEvent ev{};
            CHECK(uno.stepBotTurn(ev));
            CHECK(ev.valid);
            CHECK(ev.actingPlayer == expectedBot);
            CHECK(ev.action != loft::cards::UnoTurnAction::None);
            CHECK(ev.activeColorAfter == uno.activeColor());
            CHECK(uno.lastEvent().actingPlayer == ev.actingPlayer);
            if (ev.drawPenaltyCount > 0) {
                CHECK(ev.skipped);
                CHECK(ev.affectedPlayer >= 0 && ev.affectedPlayer < 4);
            }
            ++botSteps;
        }
        CHECK(botSteps >= 1);
        CHECK(uno.isGameOver() || uno.currentPlayer() == 0);
    }

    // 2. LoftScreen sequential Uno animation state machine & snapshot sync
    {
        ui::Fonts fonts;
        fonts.load("assets/fonts");
        const std::string path = "/tmp/psbox_loft_uno_anim_test.json";
        std::remove(path.c_str());

        loft::LoftScreen loft(fonts);
        loft.open(path, "UnoTester");
        loft.setMode(loft::LoftScreen::Mode::UnoGame);
        CHECK(loft.unoAnimPhase() == loft::LoftScreen::UnoAnimPhase::Idle);
        CHECK(loft.uno().currentPlayer() == 0);

        const auto& hand = loft.uno().getHand(0);
        int pick = static_cast<int>(hand.size());
        for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
            if (loft.uno().canPlayCard(0, i)) {
                pick = i;
                break;
            }
        }
        ui::NavInput nav;
        uint64_t t = 1000;
        for (int i = 0; i < pick; ++i) {
            nav = {};
            nav.right = true;
            nav.nowMs = t;
            loft.handleInput(nav);
            t += 16;
        }
        nav = {};
        nav.accept = true;
        nav.nowMs = t;
        loft.handleInput(nav);

        // Must NOT resolve all bots synchronously in 1 frame
        CHECK(loft.unoAnimPhase() == loft::LoftScreen::UnoAnimPhase::CardFlight);

        bool sawLeadIn = false;
        bool sawBotFlight = false;
        bool sawBotBanner = false;
        bool verifiedSnapshotDelay = false;
        bool renderedMidFlight = false;
        bool renderedBanner = false;
        ui::Canvas canvas(1920, 1080);

        for (int step = 0; step < 300; ++step) {
            t += 33;
            loft.update(t);
            const auto phase = loft.unoAnimPhase();
            if (phase == loft::LoftScreen::UnoAnimPhase::TurnLeadIn) {
                sawLeadIn = true;
            } else if (phase == loft::LoftScreen::UnoAnimPhase::CardFlight &&
                       loft.unoLastAnimEvent().actingPlayer > 0) {
                sawBotFlight = true;
                if (loft.unoLastAnimEvent().action != loft::cards::UnoTurnAction::DrawAndPass) {
                    const auto snap = loft.unoDisplayTopCard();
                    const auto actual = loft.uno().topCard();
                    if (snap.color != actual.color || snap.type != actual.type || snap.value != actual.value) {
                        verifiedSnapshotDelay = true;
                    }
                }
                if (!renderedMidFlight) {
                    loft.render(canvas, t);
                    CHECK(canvasVaried(canvas));
                    renderedMidFlight = true;
                }
            } else if (phase == loft::LoftScreen::UnoAnimPhase::TurnBanner) {
                if (loft.unoLastAnimEvent().actingPlayer > 0) {
                    sawBotBanner = true;
                    CHECK(!loft.unoBannerTitle().empty());
                    CHECK(!loft.unoBannerSubtitle().empty());
                }
                if (!renderedBanner) {
                    loft.render(canvas, t);
                    CHECK(canvasVaried(canvas));
                    renderedBanner = true;
                }
            }
            if (phase == loft::LoftScreen::UnoAnimPhase::Idle && loft.uno().currentPlayer() == 0) {
                break;
            }
            if (loft.uno().isGameOver() && phase == loft::LoftScreen::UnoAnimPhase::Idle) {
                break;
            }
        }
        CHECK(sawLeadIn);
        CHECK(sawBotFlight);
        CHECK(sawBotBanner);
        CHECK(renderedMidFlight);
        CHECK(renderedBanner);
        (void)verifiedSnapshotDelay;

        // 3. Verify +5 Gold victory reward once on Player 0 win
        const int goldBefore = loft.map().wallet().gold;
        // Find a seeded game where we play to Player 0 victory or drive a match until Player 0 wins
        for (uint32_t seed = 1u; seed <= 64u; ++seed) {
            loft.uno() = loft::cards::UnoEngine(seed);
            loft.setMode(loft::LoftScreen::Mode::UnoGame);
            int guard = 0;
            while (!loft.uno().isGameOver() && guard < 400) {
                ++guard;
                if (loft.uno().currentPlayer() == 0) {
                    const auto& h = loft.uno().getHand(0);
                    int p = -1;
                    for (int i = 0; i < static_cast<int>(h.size()); ++i) {
                        if (loft.uno().canPlayCard(0, i)) { p = i; break; }
                    }
                    if (p >= 0) loft.uno().playCard(0, p, loft::cards::CardColor::Red);
                    else loft.uno().drawCard(0);
                } else {
                    loft.uno().updateBots();
                }
            }
            if (loft.uno().isGameOver() && loft.uno().winner() == 0) {
                break;
            }
        }
        CHECK(loft.uno().isGameOver() && loft.uno().winner() == 0);
        t += 33;
        loft.update(t);
        t += 33;
        loft.update(t);
        CHECK(loft.map().wallet().gold == goldBefore + loft::kMinigameWinGold);
        bool hasUnoTx = false;
        for (const auto& tx : loft.map().wallet().transactions) {
            if (tx.description.find("PSBox Cards (UNO)") != std::string::npos && tx.delta == 5) {
                hasUnoTx = true;
            }
        }
        CHECK(hasUnoTx);

        // 4. Verify Player 0 PassNoCards enters TurnBanner (never CardFlight)
        {
            loft.uno() = loft::cards::UnoEngine(1u);
            loft.setMode(loft::LoftScreen::Mode::UnoGame);
            for (int i = 0; i < 120; ++i) {
                loft.uno().drawCard(1);
            }
            CHECK(loft.uno().currentPlayer() == 0);
            ui::NavInput unoNav;
            unoNav.left = true;
            unoNav.nowMs = t + 33;
            loft.handleInput(unoNav);
            unoNav = {};
            unoNav.accept = true;
            unoNav.nowMs = t + 66;
            loft.handleInput(unoNav);
            CHECK(loft.unoLastAnimEvent().valid);
            CHECK(loft.unoLastAnimEvent().action == loft::cards::UnoTurnAction::PassNoCards);
            CHECK(loft.unoAnimPhase() == loft::LoftScreen::UnoAnimPhase::TurnBanner);
        }

        std::remove(path.c_str());
    }
}

void testPokerEngine() {
    using namespace loft::cards;

    auto mk = [](int r, PokerSuit s) -> PokerCard {
        return PokerCard{static_cast<PokerRank>(r), s};
    };

    // T1: 7-card evaluator covering all 10 categories + wheel + kicker tiebreaks
    {
        const auto royal = PokerEngine::evaluateFive({
            mk(14, PokerSuit::Spades), mk(13, PokerSuit::Spades), mk(12, PokerSuit::Spades),
            mk(11, PokerSuit::Spades), mk(10, PokerSuit::Spades)});
        const auto sfKing = PokerEngine::evaluateFive({
            mk(13, PokerSuit::Hearts), mk(12, PokerSuit::Hearts), mk(11, PokerSuit::Hearts),
            mk(10, PokerSuit::Hearts), mk(9, PokerSuit::Hearts)});
        const auto sfSix = PokerEngine::evaluateFive({
            mk(6, PokerSuit::Clubs), mk(5, PokerSuit::Clubs), mk(4, PokerSuit::Clubs),
            mk(3, PokerSuit::Clubs), mk(2, PokerSuit::Clubs)});
        const auto sfWheel = PokerEngine::evaluateFive({
            mk(14, PokerSuit::Diamonds), mk(2, PokerSuit::Diamonds), mk(3, PokerSuit::Diamonds),
            mk(4, PokerSuit::Diamonds), mk(5, PokerSuit::Diamonds)});
        const auto quadsHi = PokerEngine::evaluateFive({
            mk(9, PokerSuit::Spades), mk(9, PokerSuit::Hearts), mk(9, PokerSuit::Diamonds),
            mk(9, PokerSuit::Clubs), mk(14, PokerSuit::Spades)});
        const auto quadsLo = PokerEngine::evaluateFive({
            mk(9, PokerSuit::Spades), mk(9, PokerSuit::Hearts), mk(9, PokerSuit::Diamonds),
            mk(9, PokerSuit::Clubs), mk(13, PokerSuit::Spades)});
        const auto fhHi = PokerEngine::evaluateFive({
            mk(11, PokerSuit::Spades), mk(11, PokerSuit::Hearts), mk(11, PokerSuit::Clubs),
            mk(4, PokerSuit::Diamonds), mk(4, PokerSuit::Spades)});
        const auto fhLo = PokerEngine::evaluateFive({
            mk(10, PokerSuit::Spades), mk(10, PokerSuit::Hearts), mk(10, PokerSuit::Clubs),
            mk(14, PokerSuit::Diamonds), mk(14, PokerSuit::Spades)});
        const auto flushHi = PokerEngine::evaluateFive({
            mk(14, PokerSuit::Clubs), mk(11, PokerSuit::Clubs), mk(9, PokerSuit::Clubs),
            mk(6, PokerSuit::Clubs), mk(4, PokerSuit::Clubs)});
        const auto flushLo = PokerEngine::evaluateFive({
            mk(14, PokerSuit::Clubs), mk(11, PokerSuit::Clubs), mk(9, PokerSuit::Clubs),
            mk(6, PokerSuit::Clubs), mk(3, PokerSuit::Clubs)});
        const auto stSix = PokerEngine::evaluateFive({
            mk(6, PokerSuit::Spades), mk(5, PokerSuit::Hearts), mk(4, PokerSuit::Diamonds),
            mk(3, PokerSuit::Clubs), mk(2, PokerSuit::Spades)});
        const auto stWheel = PokerEngine::evaluateFive({
            mk(14, PokerSuit::Spades), mk(5, PokerSuit::Hearts), mk(4, PokerSuit::Diamonds),
            mk(3, PokerSuit::Clubs), mk(2, PokerSuit::Spades)});
        const auto trips = PokerEngine::evaluateFive({
            mk(8, PokerSuit::Spades), mk(8, PokerSuit::Hearts), mk(8, PokerSuit::Clubs),
            mk(14, PokerSuit::Diamonds), mk(2, PokerSuit::Spades)});
        const auto twoPairHi = PokerEngine::evaluateFive({
            mk(13, PokerSuit::Spades), mk(13, PokerSuit::Hearts), mk(5, PokerSuit::Clubs),
            mk(5, PokerSuit::Diamonds), mk(14, PokerSuit::Spades)});
        const auto twoPairLo = PokerEngine::evaluateFive({
            mk(13, PokerSuit::Spades), mk(13, PokerSuit::Hearts), mk(5, PokerSuit::Clubs),
            mk(5, PokerSuit::Diamonds), mk(12, PokerSuit::Spades)});
        const auto onePair = PokerEngine::evaluateFive({
            mk(12, PokerSuit::Spades), mk(12, PokerSuit::Hearts), mk(14, PokerSuit::Clubs),
            mk(8, PokerSuit::Diamonds), mk(3, PokerSuit::Spades)});
        const auto highCard = PokerEngine::evaluateFive({
            mk(14, PokerSuit::Spades), mk(11, PokerSuit::Hearts), mk(9, PokerSuit::Clubs),
            mk(6, PokerSuit::Diamonds), mk(2, PokerSuit::Spades)});

        CHECK(royal.category == HandCategory::RoyalFlush);
        CHECK(sfKing.category == HandCategory::StraightFlush);
        CHECK(sfWheel.category == HandCategory::StraightFlush);
        CHECK(quadsHi.category == HandCategory::FourOfAKind);
        CHECK(fhHi.category == HandCategory::FullHouse);
        CHECK(flushHi.category == HandCategory::Flush);
        CHECK(stWheel.category == HandCategory::Straight);
        CHECK(trips.category == HandCategory::ThreeOfAKind);
        CHECK(twoPairHi.category == HandCategory::TwoPair);
        CHECK(onePair.category == HandCategory::OnePair);
        CHECK(highCard.category == HandCategory::HighCard);

        CHECK(royal.score > sfKing.score);
        CHECK(sfKing.score > sfSix.score);
        CHECK(sfSix.score > sfWheel.score);
        CHECK(sfWheel.score > quadsHi.score);
        CHECK(quadsHi.score > quadsLo.score);
        CHECK(quadsLo.score > fhHi.score);
        CHECK(fhHi.score > fhLo.score);
        CHECK(fhLo.score > flushHi.score);
        CHECK(flushHi.score > flushLo.score);
        CHECK(flushLo.score > stSix.score);
        CHECK(stSix.score > stWheel.score);
        CHECK(stWheel.score > trips.score);
        CHECK(trips.score > twoPairHi.score);
        CHECK(twoPairHi.score > twoPairLo.score);
        CHECK(twoPairLo.score > onePair.score);
        CHECK(onePair.score > highCard.score);

        // 7-card board plays tie
        const auto p1 = PokerEngine::evaluateBest({
            mk(2, PokerSuit::Clubs), mk(3, PokerSuit::Diamonds),
            mk(14, PokerSuit::Spades), mk(13, PokerSuit::Spades), mk(12, PokerSuit::Spades),
            mk(11, PokerSuit::Spades), mk(10, PokerSuit::Spades)});
        const auto p2 = PokerEngine::evaluateBest({
            mk(7, PokerSuit::Hearts), mk(8, PokerSuit::Clubs),
            mk(14, PokerSuit::Spades), mk(13, PokerSuit::Spades), mk(12, PokerSuit::Spades),
            mk(11, PokerSuit::Spades), mk(10, PokerSuit::Spades)});
        CHECK(p1.category == HandCategory::RoyalFlush);
        CHECK(p1.score == p2.score);
    }

    // T2: Dealer rotation & Heads-Up blind rules
    {
        PokerTableConfig huCfg;
        huCfg.smallBlind = 10;
        huCfg.bigBlind = 20;
        huCfg.seats = {
            {0, PokerSeatType::Human, "p0", "H0", 1000},
            {1, PokerSeatType::Human, "p1", "H1", 1000},
        };
        PokerEngine hu;
        hu.startCustomMatch(huCfg);
        CHECK(hu.dealerSeat() == 0);
        CHECK(hu.smallBlindSeat() == 0);
        CHECK(hu.bigBlindSeat() == 1);
        CHECK(hu.currentSeat() == 0); // SB/Dealer acts first preflop in Heads-Up
        CHECK(!hu.legalActions(0).canCheck);
        CHECK(hu.submitAction(0, {PokerActionType::Call, 0}));
        CHECK(hu.currentSeat() == 1);
        CHECK(hu.submitAction(1, {PokerActionType::Check, 0}));
        CHECK(hu.street() == PokerStreet::Flop);
        CHECK(hu.communityCards().size() == 3);
        CHECK(hu.currentSeat() == 1); // BB acts first postflop in Heads-Up
    }

    // T3: Incomplete short all-in does NOT re-open raising for players who already acted in epoch
    {
        PokerTableConfig cfg;
        cfg.smallBlind = 10;
        cfg.bigBlind = 20;
        cfg.seats = {
            {0, PokerSeatType::Human, "s0", "A", 1000},
            {1, PokerSeatType::Human, "s1", "B", 1000},
            {2, PokerSeatType::Human, "s2", "C", 75},
        };
        PokerEngine eng;
        eng.startCustomMatch(cfg);
        CHECK(eng.dealerSeat() == 0);
        CHECK(eng.smallBlindSeat() == 1);
        CHECK(eng.bigBlindSeat() == 2);
        CHECK(eng.currentSeat() == 0);

        CHECK(eng.submitAction(0, {PokerActionType::Call, 0}));    // A calls 20
        CHECK(eng.currentSeat() == 1);
        CHECK(eng.submitAction(1, {PokerActionType::Raise, 60}));   // B raises to 60 (fullRaiseEpoch=1, minRaiseDelta=40)
        CHECK(eng.currentSeat() == 2);
        CHECK(eng.submitAction(2, {PokerActionType::AllIn, 0}));    // C all-in 75 (inc 15 < 40 -> incomplete!)

        // A hasn't acted against B's 60 raise yet -> can still raise (min 75 + 40 = 115)
        CHECK(eng.currentSeat() == 0);
        const auto laA = eng.legalActions(0);
        CHECK(laA.canRaise);
        CHECK(laA.minBetOrRaiseTo == 115);
        CHECK(eng.submitAction(0, {PokerActionType::Call, 0}));    // A calls 75

        // B already acted in epoch 1 -> CANNOT re-raise C's incomplete 15-chip all-in!
        CHECK(eng.currentSeat() == 1);
        const auto laB = eng.legalActions(1);
        CHECK(!laB.canRaise);
        CHECK(!laB.canAllIn);
        CHECK(laB.canCall && laB.callAmount == 15);
        CHECK(eng.minRaiseDelta() == 40);
    }

    // T4: Multi-way side pots, uncalled excess refund & odd-chip split left of dealer
    {
        // Case A: 3-way side pot + uncalled excess
        PokerTableConfig cfg;
        cfg.smallBlind = 10;
        cfg.bigBlind = 20;
        cfg.seats = {
            {0, PokerSeatType::Human, "s0", "Short", 100},
            {1, PokerSeatType::Human, "s1", "Mid", 300},
            {2, PokerSeatType::Human, "s2", "Deep", 500},
        };
        // Deal order (back = drawn first):
        // Deal starts at seat 1, then 2, then 0 (round 1 & round 2):
        // Seat 1 gets KK, Seat 2 gets QQ, Seat 0 gets AA.
        // Then burn + Flop(2C,4D,7H) + burn + Turn(9S) + burn + River(3C)
        std::vector<PokerCard> drawSeq = {
            // Round 1: s1, s2, s0
            mk(13, PokerSuit::Spades), mk(12, PokerSuit::Spades), mk(14, PokerSuit::Spades),
            // Round 2: s1, s2, s0
            mk(13, PokerSuit::Hearts), mk(12, PokerSuit::Hearts), mk(14, PokerSuit::Hearts),
            // Burn + Flop (3) + Burn + Turn (1) + Burn + River (1)
            mk(5, PokerSuit::Clubs),
            mk(2, PokerSuit::Clubs), mk(4, PokerSuit::Diamonds), mk(7, PokerSuit::Hearts),
            mk(6, PokerSuit::Clubs),
            mk(9, PokerSuit::Spades),
            mk(8, PokerSuit::Diamonds),
            mk(3, PokerSuit::Clubs),
        };
        std::reverse(drawSeq.begin(), drawSeq.end());
        PokerEngine eng;
        eng.setForcedDeckForNextHand(drawSeq);
        eng.startCustomMatch(cfg);

        // Seat 0 all-in 100, Seat 1 all-in 300, Seat 2 all-in 500
        CHECK(eng.submitAction(0, {PokerActionType::AllIn, 0}));
        CHECK(eng.submitAction(1, {PokerActionType::AllIn, 0}));
        CHECK(eng.submitAction(2, {PokerActionType::AllIn, 0}));
        CHECK(eng.isHandOver());
        CHECK(eng.seat(0).chips == 300); // Main pot 300 -> AA
        CHECK(eng.seat(1).chips == 400); // Side pot 400 -> KK
        CHECK(eng.seat(2).chips == 200); // Uncalled excess 200 refunded -> QQ
        CHECK(eng.seat(0).chips + eng.seat(1).chips + eng.seat(2).chips == 900);

        // Case B: Odd-chip split (dealer=0, pot=25 split between seat 2 & seat 3 -> seat 2 gets 13, seat 3 gets 12)
        PokerTableConfig oddCfg;
        oddCfg.smallBlind = 5;
        oddCfg.bigBlind = 10;
        oddCfg.seats = {
            {0, PokerSeatType::Human, "s0", "D", 100},
            {1, PokerSeatType::Human, "s1", "SB", 100},
            {2, PokerSeatType::Human, "s2", "BB", 100},
            {3, PokerSeatType::Human, "s3", "UTG", 100},
        };
        // Board = Royal Flush so Seat 2 & Seat 3 tie cleanly
        std::vector<PokerCard> oddDeck = {
            // R1: s1, s2, s3, s0
            mk(2, PokerSuit::Clubs), mk(3, PokerSuit::Clubs), mk(4, PokerSuit::Clubs), mk(5, PokerSuit::Clubs),
            // R2: s1, s2, s3, s0
            mk(2, PokerSuit::Diamonds), mk(3, PokerSuit::Diamonds), mk(4, PokerSuit::Diamonds), mk(5, PokerSuit::Diamonds),
            // Burn + Flop + Burn + Turn + Burn + River (Royal Flush on board)
            mk(6, PokerSuit::Hearts),
            mk(14, PokerSuit::Spades), mk(13, PokerSuit::Spades), mk(12, PokerSuit::Spades),
            mk(7, PokerSuit::Hearts),
            mk(11, PokerSuit::Spades),
            mk(8, PokerSuit::Hearts),
            mk(10, PokerSuit::Spades),
        };
        std::reverse(oddDeck.begin(), oddDeck.end());
        PokerEngine oddEng;
        oddEng.setForcedDeckForNextHand(oddDeck);
        oddEng.startCustomMatch(oddCfg);
        // Preflop: s3 calls 10, s0 folds, s1 (SB 5) folds, s2 checks -> pot = 5 + 10 + 10 = 25
        CHECK(oddEng.submitAction(3, {PokerActionType::Call, 0}));
        CHECK(oddEng.submitAction(0, {PokerActionType::Fold, 0}));
        CHECK(oddEng.submitAction(1, {PokerActionType::Fold, 0}));
        CHECK(oddEng.submitAction(2, {PokerActionType::Check, 0}));
        while (!oddEng.isHandOver()) {
            const int cs = oddEng.currentSeat();
            CHECK(oddEng.submitAction(cs, {PokerActionType::Check, 0}));
        }
        CHECK(oddEng.seat(1).chips == 95);
        CHECK(oddEng.seat(2).chips == 103); // 90 + 13 (odd chip goes to seat 2, left of dealer 0!)
        CHECK(oddEng.seat(3).chips == 102); // 90 + 12
        CHECK(oddEng.seat(0).chips + oddEng.seat(1).chips + oddEng.seat(2).chips + oddEng.seat(3).chips == 400);
    }

    // T5: Extensible multiplayer Human + Bot seat mixing
    {
        PokerTableConfig mixCfg;
        mixCfg.smallBlind = 10;
        mixCfg.bigBlind = 20;
        mixCfg.seats = {
            {0, PokerSeatType::Human, "h0", "Alice", 1000},
            {1, PokerSeatType::Bot, "b1", "Bot 1", 1000},
            {2, PokerSeatType::Human, "h2", "Bob", 1000},
            {3, PokerSeatType::Bot, "b3", "Bot 3", 1000},
            {4, PokerSeatType::Bot, "b4", "Bot 4", 1000},
        };
        PokerEngine mix;
        mix.startCustomMatch(mixCfg);
        // Dealer=0, SB=1, BB=2, UTG=3 (Bot)
        CHECK(mix.currentSeat() == 3);
        CHECK(!mix.submitAction(0, {PokerActionType::Call, 0})); // out of turn rejected
        CHECK(!mix.submitAction(3, {PokerActionType::Call, 0})); // bot seat rejected
        CHECK(mix.stepBotTurn()); // Bot 3
        CHECK(mix.currentSeat() == 4);
        CHECK(mix.stepBotTurn()); // Bot 4
        CHECK(mix.currentSeat() == 0);
        CHECK(mix.isWaitingForHuman());
        CHECK(mix.submitAction(0, {PokerActionType::Call, 0})); // Human Alice
        if (!mix.isHandOver() && mix.currentSeat() == 1) {
            CHECK(mix.stepBotTurn()); // Bot 1
        }
        if (!mix.isHandOver() && mix.currentSeat() == 2) {
            CHECK(mix.isWaitingForHuman());
            const auto la2 = mix.legalActions(2);
            CHECK(mix.submitAction(2, {la2.canCheck ? PokerActionType::Check : PokerActionType::Call, 0})); // Human Bob
        }
    }

    // T6: Full match win awards +5 Gold once via consumePendingWinGold
    {
        PokerTableConfig winCfg;
        winCfg.smallBlind = 25;
        winCfg.bigBlind = 50;
        winCfg.localHumanSeatIndex = 0;
        winCfg.seats = {
            {0, PokerSeatType::Human, "local", "Hero", 1900},
            {1, PokerSeatType::Bot, "bot1", "ShortBot", 100},
        };
        PokerEngine winEng(0xBEEF1234u);
        winEng.startCustomMatch(winCfg);
        int guard = 0;
        while (!winEng.isMatchOver() && guard < 40) {
            ++guard;
            if (winEng.isHandOver()) {
                CHECK(winEng.startNextHand());
            } else if (winEng.isWaitingForHuman()) {
                const auto la = winEng.legalActions(winEng.currentSeat());
                if (la.canAllIn) {
                    CHECK(winEng.submitAction(winEng.currentSeat(), {PokerActionType::AllIn, 0}));
                } else if (la.canCall) {
                    CHECK(winEng.submitAction(winEng.currentSeat(), {PokerActionType::Call, 0}));
                } else {
                    CHECK(winEng.submitAction(winEng.currentSeat(), {PokerActionType::Check, 0}));
                }
            } else {
                winEng.updateBots();
            }
        }
        CHECK(winEng.isMatchOver());
        CHECK(winEng.matchWinnerSeat() == 0);
        CHECK(winEng.hasPendingWinGold());
        CHECK(winEng.consumePendingWinGold() == loft::kMinigameWinGold);
        CHECK(winEng.consumePendingWinGold() == 0);
    }

    // T7: 3-seat pot where Dealer goes all-in preflop -> Flop/Turn/River act sbSeat first (not bbSeat)
    {
        PokerTableConfig threeCfg;
        threeCfg.smallBlind = 10;
        threeCfg.bigBlind = 20;
        threeCfg.seats = {
            {0, PokerSeatType::Human, "s0", "Dealer", 100},
            {1, PokerSeatType::Human, "s1", "SB", 1000},
            {2, PokerSeatType::Human, "s2", "BB", 1000},
        };
        PokerEngine eng;
        eng.startCustomMatch(threeCfg);
        CHECK(eng.dealerSeat() == 0);
        CHECK(eng.smallBlindSeat() == 1);
        CHECK(eng.bigBlindSeat() == 2);
        CHECK(eng.currentSeat() == 0);

        CHECK(eng.submitAction(0, {PokerActionType::AllIn, 0})); // Dealer all-in 100 -> chips == 0
        CHECK(eng.seat(0).allIn && eng.seat(0).chips == 0);
        CHECK(eng.currentSeat() == 1);
        CHECK(eng.submitAction(1, {PokerActionType::Call, 0}));  // SB calls 100
        CHECK(eng.currentSeat() == 2);
        CHECK(eng.submitAction(2, {PokerActionType::Call, 0}));  // BB calls 100

        CHECK(eng.street() == PokerStreet::Flop);
        CHECK(eng.currentSeat() == eng.smallBlindSeat());        // Must be SB (1), NOT BB (2)
        CHECK(eng.submitAction(1, {PokerActionType::Check, 0}));
        CHECK(eng.currentSeat() == eng.bigBlindSeat());
        CHECK(eng.submitAction(2, {PokerActionType::Check, 0}));
        CHECK(eng.street() == PokerStreet::Turn);
        CHECK(eng.currentSeat() == eng.smallBlindSeat());
        CHECK(eng.submitAction(1, {PokerActionType::Check, 0}));
        CHECK(eng.submitAction(2, {PokerActionType::Check, 0}));
        CHECK(eng.street() == PokerStreet::River);
        CHECK(eng.currentSeat() == eng.smallBlindSeat());
    }

    // T8: Heads-Up short-SB all-in (< BB) runs out immediately without giving BB a fold option,
    //     plus short-SB shove preflop & canFold == false when toCall == 0
    {
        // Case A: SB posts 5 (all-in < BB=20), BB posts 20 -> immediate runout & 15 refund to BB
        PokerTableConfig shortHuCfg;
        shortHuCfg.smallBlind = 10;
        shortHuCfg.bigBlind = 20;
        shortHuCfg.stopOnHumanBust = false;
        shortHuCfg.seats = {
            {0, PokerSeatType::Human, "s0", "ShortSB", 5},
            {1, PokerSeatType::Human, "s1", "DeepBB", 1000},
        };
        // Deal order (R1, R2): bbSeat(1), sbSeat(0), bbSeat(1), sbSeat(0), then Burn+Flop+Burn+Turn+Burn+River
        std::vector<PokerCard> huDeck = {
            mk(13, PokerSuit::Spades), mk(14, PokerSuit::Spades),
            mk(13, PokerSuit::Hearts), mk(14, PokerSuit::Hearts),
            mk(5, PokerSuit::Clubs),
            mk(2, PokerSuit::Clubs), mk(4, PokerSuit::Diamonds), mk(7, PokerSuit::Hearts),
            mk(6, PokerSuit::Clubs),
            mk(9, PokerSuit::Spades),
            mk(8, PokerSuit::Diamonds),
            mk(3, PokerSuit::Clubs),
        };
        std::reverse(huDeck.begin(), huDeck.end());
        PokerEngine huEng;
        huEng.setForcedDeckForNextHand(huDeck);
        huEng.startCustomMatch(shortHuCfg);

        CHECK(huEng.isHandOver());
        CHECK(huEng.street() == PokerStreet::Showdown);
        CHECK(huEng.communityCards().size() == 5);
        CHECK(huEng.currentSeat() == -1);
        CHECK(huEng.lastHandResult().wentToShowdown);
        CHECK(huEng.lastHandResult().uncalledRefundSeat == 1);
        CHECK(huEng.lastHandResult().uncalledRefundAmount == 15);
        CHECK(huEng.seat(0).chips == 10);
        CHECK(huEng.seat(1).chips == 995);

        // Case B: SB starts with 15 (> SB=10, < BB=20), shoves remaining 5 -> immediate runout
        PokerTableConfig shoveHuCfg = shortHuCfg;
        shoveHuCfg.seats[0].startingChips = 15;
        PokerEngine shoveEng;
        shoveEng.setForcedDeckForNextHand(huDeck);
        shoveEng.startCustomMatch(shoveHuCfg);
        CHECK(!shoveEng.isHandOver());
        CHECK(shoveEng.currentSeat() == 0);
        CHECK(shoveEng.submitAction(0, {PokerActionType::AllIn, 0}));
        CHECK(shoveEng.isHandOver());
        CHECK(shoveEng.communityCards().size() == 5);
        CHECK(shoveEng.lastHandResult().uncalledRefundSeat == 1);
        CHECK(shoveEng.lastHandResult().uncalledRefundAmount == 5);
        CHECK(shoveEng.seat(0).chips == 30);
        CHECK(shoveEng.seat(1).chips == 985);

        // Case C: Normal HU preflop limp -> BB has toCall == 0 so canFold == false and Fold is rejected
        PokerTableConfig limpCfg = shortHuCfg;
        limpCfg.seats[0].startingChips = 1000;
        PokerEngine limpEng;
        limpEng.startCustomMatch(limpCfg);
        CHECK(limpEng.submitAction(0, {PokerActionType::Call, 0}));
        CHECK(limpEng.currentSeat() == 1);
        const auto laBB = limpEng.legalActions(1);
        CHECK(!laBB.canFold);
        CHECK(laBB.canCheck);
        CHECK(!limpEng.submitAction(1, {PokerActionType::Fold, 0}));
    }
}

void testLoftPokerIntegrationAndMiniConsoleMenu() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    const std::string path = "/tmp/psbox_loft_poker_int_test.json";
    std::remove(path.c_str());

    loft::LoftScreen loft(fonts);
    loft.open(path, "PokerTester");
    ui::Canvas canvas(1920, 1080);

    // Verify LoftRenderer::renderAvatarSprite & drawScaledSubImage
    {
        ui::Image avImg = loft::LoftRenderer::renderAvatarSprite(loft.map().avatarConfig(), loft::Facing::Down, 64);
        CHECK(avImg.w == 64 && avImg.h == 64 && avImg.px.size() == 64u * 64u);
        canvas.clear(ui::rgba(0, 0, 0, 255));
        loft::LoftRenderer::drawScaledSubImage(canvas, avImg, {14, 6, 36, 36}, {40, 40, 256, 256});
        CHECK(canvasVaried(canvas));
    }

    // 1. Place mini_console adjacent to avatar -> interactNearest() -> Mode::MiniConsoleMenu -> Uno & Poker
    loft.map().addInventory("mini_console", 1);
    loft.map().placeFromInventory("mini_console", 13, 7, 0, loft.avatar().x(), loft.avatar().y());
    loft.avatar().resetPosition(13.5f * loft::kTileSize, 8.3f * loft::kTileSize, loft::Facing::Up);

    CHECK(loft.interactNearest());
    CHECK(loft.mode() == loft::LoftScreen::Mode::MiniConsoleMenu);
    loft.render(canvas, 1000);
    CHECK(canvasVaried(canvas));

    ui::NavInput nav;
    nav.accept = true;
    nav.nowMs = 1050;
    loft.handleInput(nav);
    CHECK(loft.mode() == loft::LoftScreen::Mode::UnoGame);

    nav = {};
    nav.back = true;
    nav.nowMs = 1100;
    loft.handleInput(nav);
    CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);

    // Reopen MiniConsoleMenu and select Poker (index 1)
    CHECK(loft.interactNearest());
    CHECK(loft.mode() == loft::LoftScreen::Mode::MiniConsoleMenu);
    nav = {};
    nav.down = true;
    nav.nowMs = 1150;
    loft.handleInput(nav);
    nav = {};
    nav.accept = true;
    nav.nowMs = 1200;
    loft.handleInput(nav);
    CHECK(loft.mode() == loft::LoftScreen::Mode::PokerGame);
    loft.render(canvas, 1250);
    CHECK(canvasVaried(canvas));

    // Step PokerUi through bots until human turn & perform a Check/Call
    uint64_t t = 1300;
    for (int f = 0; f < 30 && !loft.poker().isWaitingForHuman(); ++f) {
        t += 100;
        loft.update(t);
    }
    CHECK(loft.poker().isWaitingForHuman() || loft.poker().isHandOver());
    nav = {};
    nav.square = true; // Check/Call shortcut
    nav.nowMs = t + 33;
    loft.handleInput(nav);
    loft.render(canvas, t + 66);
    CHECK(canvasVaried(canvas));

    // Exit Poker back to Explore
    nav = {};
    nav.back = true;
    nav.nowMs = t + 100;
    loft.handleInput(nav);
    CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);

    // 2. Place game_poker on a round table and verify interactNearest() opens Mode::PokerGame directly
    loft.map().addInventory("table_casino", 1);
    loft.map().addInventory("game_poker", 1);
    CHECK(loft.map().placeFromInventory("table_casino", 13, 3, 0, loft.avatar().x(), loft.avatar().y()));
    CHECK(loft.map().placeFromInventory("game_poker", 14, 4, 0, loft.avatar().x(), loft.avatar().y()));
    loft.avatar().resetPosition(14.5f * loft::kTileSize, 6.2f * loft::kTileSize, loft::Facing::Up);
    CHECK(loft.interactNearest());
    CHECK(loft.mode() == loft::LoftScreen::Mode::PokerGame);

    // 3. Regression: Two consecutive Poker match wins via PokerUi rematch inside Mode::PokerGame award +10 Gold total
    {
        using namespace loft::cards;
        auto mk = [](int r, PokerSuit s) -> PokerCard {
            return PokerCard{static_cast<PokerRank>(r), s};
        };

        // Verify PokerUi::startNewMatch respects distinct seeds
        {
            PokerUi uiA;
            PokerUi uiB;
            uiA.startNewMatch(loft.map().avatarConfig(), "SeedTester", 0x11111111u);
            uiB.startNewMatch(loft.map().avatarConfig(), "SeedTester", 0x22222222u);
            const bool diffHands = !(uiA.engine().seat(0).hand == uiB.engine().seat(0).hand) ||
                                   !(uiA.engine().seat(1).hand == uiB.engine().seat(1).hand);
            CHECK(diffHands);
        }

        // 2-seat deal order: R1(s1, s0), R2(s1, s0), then burn+flop(3)+burn+turn+burn+river (14 cards keeps >=8 for flop burn)
        // Board: 4C, 8D, 10H, KC, 9D -> s1 (2C, 7D) has K-high; s0 (AS, AH) wins cleanly with Pair of Aces.
        std::vector<PokerCard> winDeck = {
            mk(2, PokerSuit::Clubs), mk(14, PokerSuit::Spades),
            mk(7, PokerSuit::Diamonds), mk(14, PokerSuit::Hearts),
            mk(3, PokerSuit::Hearts),
            mk(4, PokerSuit::Clubs), mk(8, PokerSuit::Diamonds), mk(10, PokerSuit::Hearts),
            mk(5, PokerSuit::Hearts),
            mk(13, PokerSuit::Clubs),
            mk(6, PokerSuit::Hearts),
            mk(9, PokerSuit::Diamonds),
            mk(12, PokerSuit::Clubs),
            mk(11, PokerSuit::Clubs),
        };
        std::reverse(winDeck.begin(), winDeck.end());

        PokerTableConfig winCfg;
        winCfg.smallBlind = 25;
        winCfg.bigBlind = 50;
        winCfg.localHumanSeatIndex = 0;
        winCfg.seats = {
            {0, PokerSeatType::Human, "local", "PokerTester", 1900},
            {1, PokerSeatType::Bot, "bot1", "ShortBot", 40},
        };

        const int goldBefore = loft.map().wallet().gold;
        const size_t txBefore = loft.map().wallet().transactions.size();
        uint64_t pt = t + 200;

        // Match 1 win -> +5 Gold
        loft.poker().setForcedDeckForNextHand(winDeck);
        loft.poker().startCustomMatch(winCfg);
        CHECK(loft.mode() == loft::LoftScreen::Mode::PokerGame);
        CHECK(loft.poker().currentSeat() == 0);

        nav = {};
        nav.square = true; // Call short BB all-in -> immediate runout & MatchOver win
        nav.nowMs = pt;
        loft.handleInput(nav);
        CHECK(loft.poker().isMatchOver());
        CHECK(loft.poker().matchWinnerSeat() == 0);

        pt += 50;
        loft.update(pt);
        CHECK(loft.map().wallet().gold == goldBefore + loft::kMinigameWinGold);

        // Rematch inside Mode::PokerGame via Match Over "Nova Mesa [X]" (nav.accept)
        nav = {};
        nav.accept = true;
        nav.nowMs = pt + 50;
        loft.handleInput(nav);
        CHECK(loft.mode() == loft::LoftScreen::Mode::PokerGame);
        CHECK(!loft.poker().isMatchOver());
        CHECK(loft.poker().handNumber() == 1);
        CHECK(loft.poker().numSeats() == 4);

        // Also confirm header pointer click on "Nova Mesa" stays in Mode::PokerGame & starts a fresh match
        // PokerLayout(1920, 1080): box={110, 88, 1700, 904}, newMatchBtn={box.x+box.w-208, box.y+14, 184, 34} -> {1602, 102, 184, 34}
        CHECK(loft.handlePointer(1620, 118, true, 0));
        CHECK(loft.mode() == loft::LoftScreen::Mode::PokerGame);
        CHECK(!loft.poker().isMatchOver());
        CHECK(loft.poker().handNumber() == 1);

        // Match 2 win -> another +5 Gold (+10 Gold total)
        loft.poker().setForcedDeckForNextHand(winDeck);
        loft.poker().startCustomMatch(winCfg);
        nav = {};
        nav.square = true;
        nav.nowMs = pt + 100;
        loft.handleInput(nav);
        CHECK(loft.poker().isMatchOver());
        CHECK(loft.poker().matchWinnerSeat() == 0);

        pt += 150;
        loft.update(pt);
        pt += 50;
        loft.update(pt); // Idempotent across repeat updates
        CHECK(loft.map().wallet().gold == goldBefore + 2 * loft::kMinigameWinGold);

        int pokerWinTxCount = 0;
        for (size_t i = txBefore; i < loft.map().wallet().transactions.size(); ++i) {
            const auto& tx = loft.map().wallet().transactions[i];
            if (tx.description.find("PSBox Poker") != std::string::npos && tx.delta == loft::kMinigameWinGold) {
                ++pokerWinTxCount;
            }
        }
        CHECK(pokerWinTxCount == 2);
    }

    std::remove(path.c_str());
}

void testLoftKartEngineAndIntegration() {
    using namespace loft::kart;

    // 1. Core physics: countdown -> racing, acceleration, braking, reverse, steering, off-road & barriers
    KartEngine eng(0x4B415254u);
    KartRaceConfig cfg;
    cfg.totalLaps = 2;
    cfg.numRacers = 8;
    cfg.countdownSeconds = 3.0f;
    cfg.playerName = "KartTester";
    cfg.seed = 0x12345678u;
    eng.startNewRace(cfg);

    CHECK(eng.isCountdown());
    CHECK(eng.countdownNumber() == 3);
    CHECK(eng.numRacers() == 8);
    CHECK(eng.itemBoxes().size() == 4); // Reduced power-up frequency: 1 strategic 4-box row per lap on Track 1!
    CHECK(eng.track().totalLength >= 5000.0f); // Longer realistic lap length (~23s/lap on 100cc)

    // Rival avatars must be distinct randomized avatars (not identical blanks)
    CHECK(eng.kart(1).avatar != eng.kart(2).avatar || eng.kart(1).kartColor != eng.kart(2).kartColor);

    // Step through 3s countdown -> Racing
    for (int i = 0; i < 190; ++i) {
        eng.step(1.0f / 60.0f, KartInput{});
    }
    CHECK(eng.isRacing());

    // Snug pixel-accurate colliders check
    CHECK(kKartRadius <= 9.0f);
    CHECK(kBananaHitRadius <= 6.0f);
    CHECK(kShellRadius <= 6.0f);

    // Authentic 3-gear diminishing-returns acceleration curve (~2.9s to top speed, NOT instant 1s!)
    KartInput gas{};
    gas.accelerate = true;
    for (int i = 0; i < 60; ++i) eng.step(1.0f / 60.0f, gas);
    const float spd1s = eng.playerKart().speed;
    CHECK(spd1s > 95.0f && spd1s < eng.classMaxRoadSpeed() * 0.78f); // Gradual ramp at 1s!
    for (int i = 0; i < 160; ++i) eng.step(1.0f / 60.0f, gas);
    CHECK(eng.playerKart().speed >= eng.classMaxRoadSpeed() * 0.94f); // Reaches top speed by ~3.5s!

    // Gradual steering verification: ramps progressively & NEVER jumps to 45 deg drift during normal steering!
    const float hBefore = eng.playerKart().heading;
    KartInput steerR{};
    steerR.accelerate = true;
    steerR.steer = 1.0f;
    eng.step(1.0f / 60.0f, steerR);
    CHECK(eng.playerKart().steerRamp > 0.0f && eng.playerKart().steerRamp < 0.35f); // Gradual turn-in!
    for (int i = 0; i < 20; ++i) eng.step(1.0f / 60.0f, steerR);
    const float normalYawTurned = std::fabs(KartEngine::wrapAnglePi(eng.playerKart().heading - hBefore));
    CHECK(normalYawTurned > 0.14f);
    CHECK(std::fabs(eng.playerKart().visualYawDeg) <= 26.0f); // Normal turn stays in Turn1/Turn2, NEVER 45-deg drift!
    CHECK(!eng.playerKart().drifting);

    // High-speed understeer vs Drift cornering authority check: active Drift turns much sharper than plain steering!
    {
        const float hd0 = eng.playerKart().heading;
        KartInput drR{};
        drR.accelerate = true;
        drR.steer = 1.0f;
        drR.drift = true;
        for (int i = 0; i < 20; ++i) eng.step(1.0f / 60.0f, drR);
        const float driftYawTurned = std::fabs(KartEngine::wrapAnglePi(eng.playerKart().heading - hd0));
        CHECK(driftYawTurned > normalYawTurned * 1.45f);
    }

    // Brake to zero then reverse ("dar re")
    KartInput rev{};
    rev.brakeOrReverse = true;
    for (int i = 0; i < 120; ++i) eng.step(1.0f / 60.0f, rev);
    CHECK(eng.playerKart().speed < -50.0f);

    // 2. All 4 Power-Ups: Banana, ForwardShell, NitroBoost & Protective Shield!
    CHECK(eng.grantItemForTest(0, KartItem::Banana));
    CHECK(eng.playerKart().heldItem == KartItem::Banana);
    const size_t banBefore = eng.bananas().size();
    KartInput useIn{};
    useIn.useItem = true;
    eng.step(1.0f / 60.0f, useIn);
    CHECK(eng.playerKart().heldItem == KartItem::None);
    CHECK(eng.bananas().size() >= banBefore + 1);

    // Reset useItem edge and fire ForwardShell
    eng.step(1.0f / 60.0f, KartInput{});
    CHECK(eng.grantItemForTest(0, KartItem::ForwardShell));
    const size_t shBefore = eng.shells().size();
    eng.step(1.0f / 60.0f, useIn);
    CHECK(eng.playerKart().heldItem == KartItem::None);
    CHECK(eng.shells().size() >= shBefore + 1);
    const float shX0 = eng.shells().back().x;
    const float shY0 = eng.shells().back().y;
    eng.step(0.1f, KartInput{});
    if (!eng.shells().empty()) {
        CHECK(std::hypot(eng.shells().back().x - shX0, eng.shells().back().y - shY0) > 30.0f);
    }

    // 2b. NitroBoost power-up surges well past normal top speed!
    {
        KartEngine pwrEng(0xA1720001u);
        KartRaceConfig pcfg = cfg;
        pcfg.countdownSeconds = 0.0f;
        pcfg.numRacers = 2;
        pwrEng.startNewRace(pcfg);
        CHECK(pwrEng.grantItemForTest(0, KartItem::NitroBoost));
        KartInput fire{};
        fire.accelerate = true;
        fire.useItem = true;
        pwrEng.step(1.0f / 60.0f, fire);
        CHECK(pwrEng.playerKart().nitroTimer > 1.2f);
        for (int i = 0; i < 65; ++i) pwrEng.step(1.0f / 60.0f, KartInput{0.0f, true, false, false, false});
        CHECK(pwrEng.playerKart().speed > pwrEng.classMaxRoadSpeed() * 1.20f);
    }

    // 2c. Protective Shield power-up activates bubble and absorbs NEXT damage hit (ZERO spinout!)
    {
        KartEngine shEng(0x541E1D01u);
        KartRaceConfig scfg = cfg;
        scfg.countdownSeconds = 0.0f;
        scfg.numRacers = 2;
        shEng.startNewRace(scfg);
        // Drop banana right behind us, then activate Shield, then back up over the banana -> Shield absorbs hit cleanly!
        CHECK(shEng.grantItemForTest(0, KartItem::Banana));
        shEng.step(1.0f / 60.0f, KartInput{0.0f, false, false, true, false});
        shEng.step(1.0f / 60.0f, KartInput{});
        CHECK(shEng.grantItemForTest(0, KartItem::Shield));
        shEng.step(1.0f / 60.0f, KartInput{0.0f, false, false, true, false});
        CHECK(shEng.playerKart().shieldActive);
        // Wait past 0.28s armGraceTimer & reverse over our own banana!
        for (int i = 0; i < 20; ++i) shEng.step(1.0f / 60.0f, KartInput{});
        for (int i = 0; i < 45 && shEng.playerKart().shieldActive; ++i) {
            shEng.step(1.0f / 60.0f, KartInput{0.0f, false, true, false, false});
        }
        CHECK(!shEng.playerKart().shieldActive);      // Shield absorbed the banana hit!
        CHECK(shEng.playerKart().spinTimer <= 0.0f);  // ZERO spinout!
        CHECK(shEng.playerKart().shieldBreakFlash > 0.0f);
    }

    // 2d. Pre-Race Track Presentation Intro Flyover -> Smooth Camera Lock-In -> Countdown (+ Skip!)
    {
        KartEngine introEng(0x14720001u);
        KartRaceConfig icfg = cfg;
        icfg.introSeconds = 3.6f;
        icfg.countdownSeconds = 3.0f;
        introEng.startNewRace(icfg);
        CHECK(introEng.isIntro());
        CHECK(introEng.introProgress() < 0.05f);
        for (int i = 0; i < 120; ++i) introEng.step(1.0f / 60.0f, KartInput{});
        CHECK(introEng.isIntro());
        CHECK(introEng.introProgress() > 0.50f && introEng.introProgress() < 0.70f);
        for (int i = 0; i < 110; ++i) introEng.step(1.0f / 60.0f, KartInput{});
        CHECK(introEng.isCountdown()); // Automatically transitions into 3..2..1 Countdown!
        // Also verify skipIntro()
        introEng.startNewRace(icfg);
        CHECK(introEng.isIntro());
        introEng.skipIntro();
        CHECK(introEng.isCountdown());
    }

    // 3. Anti-cheat lap check: reversing across start line does NOT grant a lap
    {
        KartRaceConfig acCfg = cfg;
        acCfg.countdownSeconds = 0.0f;
        acCfg.totalLaps = 1;
        eng.startNewRace(acCfg);
        CHECK(eng.isRacing());
        for (int i = 0; i < 120; ++i) {
            eng.step(1.0f / 60.0f, rev);
        }
        CHECK(eng.playerKart().completedLaps == 0);
        CHECK(!eng.isFinished());
    }

    auto driveSplineSteer = [](const KartEngine& e, float latOffset) -> float {
        const KartState& pk = e.playerKart();
        const TrackQuery q = e.track().queryPoint(pk.x, pk.y);
        float tx = 0.0f, ty = 0.0f, dh = 0.0f;
        e.track().worldPosAt(std::fmod(q.normT + 0.025f, 1.0f), latOffset, tx, ty, dh);
        const float err = KartEngine::wrapAnglePi(std::atan2(ty - pk.y, tx - pk.x) - pk.heading);
        return std::clamp(err * 2.8f, -1.0f, 1.0f);
    };

    // Smart autopilot helper that brakes/drifts sharp corners (necessary now with real high-speed understeer!)
    auto driveSmartInput = [&](const KartEngine& e, float latOffset) -> KartInput {
        KartInput in{};
        in.accelerate = true;
        const KartState& pk = e.playerKart();
        const TrackQuery q = e.track().queryPoint(pk.x, pk.y);
        float tx = 0.0f, ty = 0.0f, nh = 0.0f, fx = 0.0f, fy = 0.0f, fh = 0.0f;
        e.track().worldPosAt(std::fmod(q.normT + 0.024f, 1.0f), latOffset, tx, ty, nh);
        e.track().worldPosAt(std::fmod(q.normT + 0.055f, 1.0f), latOffset, fx, fy, fh);
        const float err = KartEngine::wrapAnglePi(std::atan2(ty - pk.y, tx - pk.x) - pk.heading);
        const float curv = KartEngine::wrapAnglePi(fh - nh);
        in.steer = std::clamp(err * 2.8f, -1.0f, 1.0f);
        if (!pk.offRoad && pk.speed > 130.0f &&
            (std::fabs(err) > 0.24f || std::fabs(curv) > 0.34f || (pk.drifting && pk.driftChargeSec < 0.72f && std::fabs(curv) > 0.14f))) {
            in.drift = true;
            if (!pk.drifting && std::fabs(in.steer) < 0.25f) in.steer = (curv >= 0.0f) ? 0.85f : -0.85f;
        }
        return in;
    };

    // 4. Full simulated 8-racer race (50cc, 1 lap) using smart drift lines -> finishes 1st -> earns 5 Gold once
    {
        KartRaceConfig winCfg = cfg;
        winCfg.difficulty = KartDifficulty::Cc50;
        winCfg.countdownSeconds = 0.0f;
        winCfg.totalLaps = 1;
        winCfg.numRacers = 8;
        eng.startNewRace(winCfg);

        for (int stepIdx = 0; stepIdx < 2400 && !eng.isFinished(); ++stepIdx) {
            eng.step(1.0f / 60.0f, driveSmartInput(eng, +24.0f));
        }
        CHECK(eng.isFinished());
        CHECK(eng.playerKart().place == 1);
        CHECK(eng.hasPendingWinGold());
        CHECK(eng.consumePendingWinGold() == loft::kMinigameWinGold);
        CHECK(eng.consumePendingWinGold() == 0);
    }

    // 4b. 4-Track Championship Grand Prix variety, lengths, fixed obstacles & 3 difficulty classes!
    {
        KartEngine cupEng(0xC09A0001u);
        cupEng.startChampionship(loft::AvatarConfig{}, "CupHero", loft::KartStyle{}, 0xC09A0001u, 1, KartDifficulty::Cc50);
        const float spd50 = cupEng.classMaxRoadSpeed();
        const float bot50 = cupEng.kart(1).aiSkillSpeedFactor;
        cupEng.startChampionship(loft::AvatarConfig{}, "CupHero", loft::KartStyle{}, 0xC09A0001u, 1, KartDifficulty::Cc100);
        const float spd100 = cupEng.classMaxRoadSpeed();
        const float bot100 = cupEng.kart(1).aiSkillSpeedFactor;
        cupEng.startChampionship(loft::AvatarConfig{}, "CupHero", loft::KartStyle{}, 0xC09A0001u, 1, KartDifficulty::Cc150);
        const float spd150 = cupEng.classMaxRoadSpeed();
        const float bot150 = cupEng.kart(1).aiSkillSpeedFactor;
        CHECK(spd50 < spd100 && spd100 < spd150);
        CHECK(bot50 < bot100 && bot100 < bot150);

        CHECK(cupEng.isCupMode());
        CHECK(cupEng.cupRaceIndex() == 0);
        CHECK(cupEng.trackId() == TrackId::CircuitoPsbox);
        const float lenTrack1 = cupEng.track().totalLength;
        CHECK(lenTrack1 >= 5000.0f);
        CHECK(cupEng.numRacers() == 8);
        CHECK(cupEng.advanceToNextCupRace());
        CHECK(cupEng.cupRaceIndex() == 1);
        CHECK(cupEng.trackId() == TrackId::PraiaDoSol);
        CHECK(cupEng.track().obstacles.size() >= 12); // Fixed-obstacle themed track!
        CHECK(cupEng.advanceToNextCupRace());
        CHECK(cupEng.cupRaceIndex() == 2);
        CHECK(cupEng.trackId() == TrackId::ValeDoPorDoSol);
        CHECK(cupEng.track().totalLength >= 6500.0f); // Technical Big-Curves Canyon!
        CHECK(cupEng.advanceToNextCupRace());
        CHECK(cupEng.cupRaceIndex() == 3);
        CHECK(cupEng.trackId() == TrackId::CircuitoNeon);
        CHECK(cupEng.track().totalLength >= lenTrack1 * 1.45f); // Simple & MUCH longer endurance finale!
        CHECK(!cupEng.advanceToNextCupRace()); // Exactly 4 races!
    }

    // 5. LoftScreen integration: arcade_kart opens Main Menu, Campeonato launches 8-racer race, Esc pause, +5 Gold
    const std::string path = "/tmp/psbox_loft_kart_integration_test.json";
    std::remove(path.c_str());
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen loft(fonts);
    loft.open(path, "KartHero");

    // 5a. Interacting directly with arcade_kart in default Loft opens Mode::KartGame on MainMenu
    const loft::PlacedItem* arcade = nullptr;
    for (const auto& it : loft.map().placedItems()) {
        if (it.catalogId == "arcade_kart") { arcade = &it; break; }
    }
    CHECK(arcade != nullptr);
    loft.avatar().resetPosition((arcade->tx + 0.5f) * loft::kTileSize,
                                (arcade->ty + 2.3f) * loft::kTileSize,
                                loft::Facing::Up);
    CHECK(loft.interactNearest());
    CHECK(loft.mode() == loft::LoftScreen::Mode::KartGame);
    CHECK(loft.kartUi().screen() == KartScreen::MainMenu);

    // 5b. Accepting index 0 (Campeonato) enters Racing; Esc toggles Pause; Esc resumes
    {
        ui::NavInput acc{};
        acc.accept = true;
        acc.nowMs = 900;
        loft.handleInput(acc);
        CHECK(loft.kartUi().screen() == KartScreen::Racing);
        CHECK(loft.kart().isCupMode());
        CHECK(loft.kart().numRacers() == 8);

        ui::NavInput escN{};
        escN.esc = true;
        escN.nowMs = 1000;
        loft.handleInput(escN);
        CHECK(loft.mode() == loft::LoftScreen::Mode::KartGame);
        CHECK(loft.kartUi().isPaused());

        escN.nowMs = 1100;
        loft.handleInput(escN);
        CHECK(!loft.kartUi().isPaused());
    }

    // 5c. MiniConsoleMenu index 2 launches Mode::KartGame (preserving 0=UNO, 1=Poker)
    loft.setMode(loft::LoftScreen::Mode::MiniConsoleMenu);
    {
        ui::NavInput n{};
        n.down = true;
        n.nowMs = 1300;
        loft.handleInput(n);
        n.nowMs = 1350;
        loft.handleInput(n);
        ui::NavInput acc{};
        acc.accept = true;
        acc.nowMs = 1400;
        loft.handleInput(acc);
        CHECK(loft.mode() == loft::LoftScreen::Mode::KartGame);
        CHECK(loft.kartUi().screen() == KartScreen::MainMenu);
    }

    // 5d. Winning a race through LoftScreen awards +5 Gold & enters RaceStandings (Podium ONLY after Cup Finale!)
    const int goldBefore = loft.map().wallet().gold;
    {
        loft.kartUi().setDifficulty(KartDifficulty::Cc50);
        loft.kartUi().startChampionship();
        KartRaceConfig fastWin;
        fastWin.trackId = TrackId::CircuitoPsbox;
        fastWin.difficulty = KartDifficulty::Cc50;
        fastWin.countdownSeconds = 0.0f;
        fastWin.totalLaps = 1;
        fastWin.numRacers = 8;
        fastWin.playerName = "KartHero";
        fastWin.playerAvatar = loft.map().avatarConfig();
        fastWin.playerKartStyle = loft.map().kartStyle();
        fastWin.seed = 0x4B415254u;
        fastWin.isCupRace = true;
        fastWin.cupRaceIndex = 0; // Race 1/4!
        loft.kart().startNewRace(fastWin);

        uint64_t tMs = 2000;
        for (int s = 0; s < 2400 && !loft.kart().isFinished(); ++s) {
            const KartInput smart = driveSmartInput(loft.kart(), +24.0f);
            ui::NavInput drv{};
            tMs += 17;
            drv.nowMs = tMs;
            drv.upHeld = smart.accelerate;
            drv.driftHeld = smart.drift;
            drv.stickX = smart.steer;
            loft.handleInput(drv);
        }
        CHECK(loft.kart().isFinished());
        CHECK(loft.kart().playerKart().place == 1);
        // CRITICAL: After Race 1/4, MUST show RaceStandings scoreboard (NO Podium between races!)
        CHECK(loft.kartUi().screen() == KartScreen::RaceStandings);
        CHECK(loft.map().wallet().gold == goldBefore + loft::kMinigameWinGold);
        loft.kartUi().setDifficulty(KartDifficulty::Cc100);
    }

    // 5e. Embedded PixelLab kart (8 dirs) & power-up sprites must all exist in atlas
    for (const char* key : {"kart_n", "kart_ne", "kart_e", "kart_se", "kart_s", "kart_sw", "kart_w", "kart_nw",
                            "kart_item_banana", "kart_item_shell", "kart_item_box"}) {
        const ui::Image* spr = loft::LoftRenderer::embeddedSprite(key);
        CHECK(spr != nullptr && spr->w > 0 && spr->h > 0);
    }

    // 5f. Independent Hop, Power-Slide Drift Speed Retention Penalty & Blue Mini-Turbo Release
    {
        KartEngine driftEng;
        KartRaceConfig dcfg;
        dcfg.trackId = TrackId::CircuitoPsbox;
        dcfg.countdownSeconds = 0.0f;
        dcfg.totalLaps = 3;
        dcfg.numRacers = 2;
        dcfg.seed = 0xD21F7001u;
        driftEng.startNewRace(dcfg);
        // Climb all the way up to full top cruise speed (~3.3s with authentic 3-gear curve!)
        for (int i = 0; i < 200; ++i) {
            driftEng.step(1.0f / 60.0f, KartInput{driveSplineSteer(driftEng, 0.0f), true, false, false, false});
        }
        CHECK(driftEng.playerKart().accelerating);
        CHECK(!driftEng.playerKart().offRoad);
        const float topCruiseSpd = driftEng.playerKart().speed;
        CHECK(topCruiseSpd > 215.0f);
        // Trigger hop + right drift and hold past Mini-Turbo threshold (0.55s)
        driftEng.step(1.0f / 60.0f, KartInput{0.75f, true, false, false, true});
        CHECK(driftEng.playerKart().hopOffset > 0.0f);
        CHECK(driftEng.playerKart().drifting);
        CHECK(driftEng.playerKart().driftDir == 1);
        for (int i = 0; i < 50; ++i) {
            const TrackQuery q = driftEng.track().queryPoint(driftEng.playerKart().x, driftEng.playerKart().y);
            const float modSteer = (q.signedLat > 16.0f) ? -0.85f : 0.45f;
            driftEng.step(1.0f / 60.0f, KartInput{modSteer, true, false, false, true});
        }
        CHECK(driftEng.playerKart().drifting);
        CHECK(driftEng.playerKart().driftChargeSec >= 0.55f);
        CHECK(driftEng.playerKart().visualYawDeg > 32.0f);
        // Authentic Kart Physics: drifting scrubs speed below top straight-line speed (~84%-90%)!
        CHECK(driftEng.playerKart().speed < topCruiseSpd * 0.94f);
        // Releasing drift launches Mini-Turbo burst!
        driftEng.step(1.0f / 60.0f, KartInput{0.0f, true, false, false, false});
        CHECK(!driftEng.playerKart().drifting);
        CHECK(driftEng.playerKart().boostTimer > 0.30f);
    }

    // 5g. Kart Garage 1-channel / 2-channel color customization + LoftMap persistence
    {
        loft.setMode(loft::LoftScreen::Mode::KartGame);
        loft.kartUi().openGarage();
        CHECK(loft.kartUi().isGarageOpen());
        ui::NavInput nav{};
        nav.right = true;
        nav.nowMs = 65000;
        loft.handleInput(nav);
        CHECK(!loft.map().kartStyle().twoChannel);
        CHECK(loft.kart().playerKart().kartSecondaryColor == loft.kart().playerKart().kartColor);
        nav.nowMs = 65020;
        loft.handleInput(nav);
        CHECK(loft.map().kartStyle().twoChannel);
        ui::NavInput dn{};
        dn.down = true;
        dn.nowMs = 65040;
        loft.handleInput(dn);
        for (int k = 0; k < 3; ++k) {
            nav.nowMs += 20;
            loft.handleInput(nav);
        }
        const ui::Color customPrim = loft.map().kartStyle().primaryColor;
        CHECK(customPrim != ui::rgba(230, 32, 32));
        loft::LoftMap reloaded;
        CHECK(reloaded.loadFromFile(path));
        CHECK(reloaded.kartStyle().primaryColor == customPrim);
        CHECK(reloaded.kartStyle().twoChannel == true);
        // Verify Retro CRT Shader toggle persists cleanly too!
        loft.kartUi().setRetroShaderEnabled(false);
        loft.update(65100);
        loft::LoftMap reloadedCrt;
        CHECK(reloadedCrt.loadFromFile(path));
        CHECK(reloadedCrt.kartStyle().retroShader == false);
        ui::NavInput esc{};
        esc.esc = true;
        esc.nowMs = 65150;
        loft.handleInput(esc);
        CHECK(!loft.kartUi().isGarageOpen());
        loft::KartStyle defStyle;
        loft.map().kartStyle() = defStyle;
        loft.kartUi().setPlayerKartStyle(defStyle);
    }

    // Optional live visual QA captures for PSBox Kart v6 (Full-Screen, CRT Shader, Track Intro, Rear View, Nitro & Shield!)
    if (const char* qaDir = std::getenv("PSBOX_LOFT_KART_QA_DIR"); qaDir && qaDir[0] != '\0') {
        ui::Canvas c(1920, 1080, ui::rgba(14, 18, 28));

        // 0: Full-Screen 1920x1080 Main Menu (Retro CRT Shader ON + Toggle Pill + Class Selector + 5 Options!)
        loft.setMode(loft::LoftScreen::Mode::KartGame);
        loft.kartUi().openMainMenu(loft.map().avatarConfig(), "RafaelNGP", 0x50534258u, loft.map().kartStyle());
        loft.kartUi().setDifficulty(KartDifficulty::Cc100);
        loft.kartUi().setRetroShaderEnabled(true);
        loft.render(c, 70000);
        writeCanvasPpm(c, std::string(qaDir) + "/0_kart_v6_main_menu_fs.ppm");

        // 1: Pre-Race Track Presentation Intro Flyover (Praia dos Obstaculos + Track Title Card + CRT ON!)
        loft.kartUi().startNewRace(loft.map().avatarConfig(), "RafaelNGP", 0x50534258u, loft.map().kartStyle(),
                                   TrackId::PraiaDoSol, 8, KartDifficulty::Cc100, 3.6f);
        for (int s = 0; s < 90; ++s) loft.kartUi().update(1.0f / 60.0f); // Mid-flyover (1.5s)!
        CHECK(loft.kart().isIntro());
        loft.render(c, 71000);
        writeCanvasPpm(c, std::string(qaDir) + "/1_kart_v6_intro_flyover.ppm");

        // 2: Full-Screen Rear Visibility (Dropped Banana VISIBLE right behind Kart + Protective Shield Energy Bubble!)
        loft.kartUi().startNewRace(loft.map().avatarConfig(), "RafaelNGP", 0x50534258u, loft.map().kartStyle(),
                                   TrackId::CircuitoPsbox, 8, KartDifficulty::Cc100, 0.0f);
        for (int s = 0; s < 190; ++s) loft.kartUi().update(1.0f / 60.0f);
        // Accelerate smoothly for 1.8s, activate Protective Shield, then drop a Banana right behind our rear tires!
        for (int s = 0; s < 105; ++s) {
            ui::NavInput drv{};
            drv.upHeld = true;
            drv.stickX = driveSplineSteer(loft.kart(), 0.0f);
            loft.kartUi().handleInput(drv);
            loft.kartUi().update(1.0f / 60.0f);
        }
        loft.kart().grantItemForTest(0, KartItem::Shield);
        {
            ui::NavInput useSh{};
            useSh.upHeld = true;
            useSh.r1 = true;
            loft.kartUi().handleInput(useSh);
            loft.kartUi().update(1.0f / 60.0f);
            ui::NavInput rel{};
            rel.upHeld = true;
            loft.kartUi().handleInput(rel);
            loft.kartUi().update(1.0f / 60.0f);
        }
        CHECK(loft.kart().playerKart().shieldActive);
        // Now drop a Banana right behind us (spawns -16u behind, cleanly visible on the 33u rear asphalt!)
        loft.kart().grantItemForTest(0, KartItem::Banana);
        {
            ui::NavInput dropB{};
            dropB.upHeld = true;
            dropB.r1 = true;
            loft.kartUi().handleInput(dropB);
            loft.kartUi().update(1.0f / 60.0f);
        }
        // Grant Shield icon to slot so HUD displays Shield icon too while active bubble glows around kart!
        loft.kart().grantItemForTest(0, KartItem::Shield);
        loft.render(c, 72000);
        writeCanvasPpm(c, std::string(qaDir) + "/2_kart_v6_rear_banana_shield.ppm");

        // 3: Nitro Boost Active (Twin Afterburner Flames + Edge Speed Lines + NITRO! Badge + Nitro Icon!)
        loft.kart().grantItemForTest(0, KartItem::NitroBoost);
        {
            ui::NavInput rel{};
            rel.upHeld = true;
            loft.kartUi().handleInput(rel);
            loft.kartUi().update(1.0f / 60.0f);
            ui::NavInput fireN{};
            fireN.upHeld = true;
            fireN.r1 = true;
            loft.kartUi().handleInput(fireN);
            loft.kartUi().update(1.0f / 60.0f);
        }
        for (int s = 0; s < 20; ++s) {
            ui::NavInput drv{};
            drv.upHeld = true;
            drv.stickX = driveSplineSteer(loft.kart(), 0.0f);
            loft.kartUi().handleInput(drv);
            loft.kartUi().update(1.0f / 60.0f);
        }
        CHECK(loft.kart().playerKart().nitroTimer > 0.5f);
        loft.kart().grantItemForTest(0, KartItem::NitroBoost);
        loft.render(c, 73000);
        writeCanvasPpm(c, std::string(qaDir) + "/3_kart_v6_nitro_speedlines.ppm");

        // 4: Pause Modal with Retro CRT Shader OFF (Clean comparison showing user-toggleable CRT OFF!)
        loft.kartUi().setRetroShaderEnabled(false);
        {
            ui::NavInput escP{};
            escP.esc = true;
            loft.kartUi().handleInput(escP);
            ui::NavInput downP{};
            downP.down = true;
            loft.kartUi().handleInput(downP); // Focus row 1: Shader Retro CRT: DESLIGADO
        }
        loft.render(c, 74000);
        writeCanvasPpm(c, std::string(qaDir) + "/4_kart_v6_pause_crt_off.ppm");
        loft.kartUi().setRetroShaderEnabled(true);
    }

    std::remove(path.c_str());
}

} // namespace

void runLoftTests() {
    testLoftMapCore();
    testLoftEconomyAndPersistence();
    testLoftPerColorOutfitEconomy();
    testLoftAvatarMechanics();
    testUnoEngine();
    testLoftAppUiAndRendering();
    testLoftWalkAnimationCyclesContinuously();
    testLoftStoolSeatingFourSides();
    testLoftFurnitureColorEconomyAndChairs();
    testLoftDrinkSixPacksAndAtlases();
    testLoftGoldMigrationFromLegacyProfile();
    testActiveUsageGoldAcrossAllScreens();
    testLoftLifecycleCloseAndWorkerTransitions();
    testLoftConsumablePartialUsesPersistence();
    testLoftFridgeRandomDrinkFree();
    testLoftDesignZoomStabilityAndPicker();
    testLoftShopGridCategoriesAndNavigation();
    testLoftInventorySellConfirmationAndRules();
    testLoftPcControlsEscAndInventoryWalk();
    testUnoBotTurnEventsAndAnimations();
    testPokerEngine();
    testLoftPokerIntegrationAndMiniConsoleMenu();
    testLoftKartEngineAndIntegration();
}
