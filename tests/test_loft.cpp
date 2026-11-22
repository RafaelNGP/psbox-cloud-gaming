// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "test_harness.h"

#include "loft/loft_avatar.h"
#include "loft/loft_map.h"
#include "loft/loft_renderer.h"
#include "loft/loft_screen.h"
#include "loft/loft_types.h"
#include "loft/minigames/cards/uno_engine.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "ui/image_cache.h"
#include "ui/strings.h"

#include <cmath>
#include <cstring>
#include <string>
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
    const int startPts = map.wallet().points;
    const int startGold = map.wallet().gold;

    // Economy: +10 Points per full minute of playtime
    map.awardPlaytimeSeconds(59, "Halo Infinite");
    CHECK(map.wallet().points == startPts);
    CHECK(map.wallet().transactions.empty());

    map.awardPlaytimeSeconds(1, "Halo Infinite"); // reaches 60s
    CHECK(map.wallet().points == startPts + 10);
    CHECK(map.wallet().transactions.size() == 1);
    CHECK(map.wallet().transactions[0].delta == 10);
    CHECK(map.wallet().transactions[0].currency == loft::Currency::Points);

    map.awardPlaytimeSeconds(120, "Forza Horizon 5"); // +2 min -> +20 Points
    CHECK(map.wallet().points == startPts + 30);

    // Unowned room style & avatar config detection + checkoutCart
    loft::RoomStyle draftStyle = map.roomStyle();
    draftStyle.floorPattern = "checker";    // 250 Points
    draftStyle.wallPattern = "cyberGrid";   // 150 Gold
    draftStyle.windowDecor = "blinds";      // 180 Points
    auto styleCart = map.unownedInRoomStyle(draftStyle);
    CHECK(styleCart.size() == 3);

    loft::AvatarConfig draftAvatar = map.avatarConfig();
    draftAvatar.hairStyle = "long";         // 180 Points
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
    const int ptsBeforeFail = map.wallet().points;
    CHECK(!map.checkoutCart(tooExpensive));
    CHECK(map.wallet().points == ptsBeforeFail);
    CHECK(map.wallet().gold == startGold);

    // Checkout style + avatar carts (total: 250+180+180 = 610 Points, 150+80+60+75 = 365 Gold)
    std::vector<loft::CartEntry> combined = styleCart;
    combined.insert(combined.end(), avatarCart.begin(), avatarCart.end());
    CHECK(map.checkoutCart(combined));
    CHECK(map.wallet().points == ptsBeforeFail - 610);
    CHECK(map.wallet().gold == startGold - 365);
    CHECK(map.unownedInRoomStyle(draftStyle).empty());
    CHECK(map.unownedInAvatarConfig(draftAvatar).empty());

    // Furniture purchase goes to inventory
    const int plantsBefore = map.inventoryCount("plant");
    CHECK(map.checkoutCart({{"furn", "plant", "Planta Monstera", loft::Currency::Points, 120, 2}}));
    CHECK(map.inventoryCount("plant") == plantsBefore + 2);

    // JSON roundtrip
    map.roomStyle() = draftStyle;
    map.avatarConfig() = draftAvatar;
    map.wallet().roomLightOn = true;
    map.wallet().p2pRoomCode = "PSBX-9A7K";
    const std::string dumped = map.saveToJson();
    CHECK(!dumped.empty());

    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromJson(dumped));
    CHECK(reloaded.wallet().points == map.wallet().points);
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
    map.wallet().points = 5000;
    map.wallet().gold = 2000;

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

    // Shop mode (2) + all 3 tabs (Móveis, Comidas, Minigames)
    openStartMenuAndPick(2);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Shop);
    for (int tabIdx = 0; tabIdx < 3; ++tabIdx) {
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

} // namespace

void runLoftTests() {
    testLoftMapCore();
    testLoftEconomyAndPersistence();
    testLoftPerColorOutfitEconomy();
    testLoftAvatarMechanics();
    testUnoEngine();
    testLoftAppUiAndRendering();
    testLoftWalkAnimationCyclesContinuously();
}
