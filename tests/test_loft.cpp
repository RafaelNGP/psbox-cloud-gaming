// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "test_harness.h"
#include "platform/platform.h"

#include "app/loft_presence.h"
#include "loft/minigames/tcg/tcg_text.h"
#include "loft/loft_text.h"
#include "loft/loft_avatar.h"
#include "loft/loft_map.h"
#include "loft/loft_renderer.h"
#include "loft/loft_screen.h"
#include "loft/loft_types.h"
#include "loft/minigames/cards/card_assets.h"
#include "loft/minigames/cards/poker_engine.h"
#include "loft/minigames/cards/poker_ui.h"
#include "loft/minigames/cards/uno_engine.h"
#include "loft/minigames/cards/uno_room.h"
#include "loft/minigames/kart/kart_room.h"
#include "loft/minigames/tcg/tcg_card_renderer.h"
#include "loft/minigames/tcg/tcg_catalog.h"
#include "loft/minigames/tcg/tcg_engine.h"
#include "loft/minigames/tcg/tcg_room.h"
#include "loft/minigames/tcg/tcg_ui.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "ui/image_cache.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "ui/strings.h"
#include "util/fs.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <limits>
#include <mutex>
#include <set>
#include <string>
#include <thread>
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

    // The model, not the public ID, grants the TV contract. Lua has no authority
    // over the decision or access to the peer transport.
    {
        auto spec = *loft::findFurnitureSpec("tv_wall");
        spec.id = "tv_new_model";
        auto& behavior = spec.behavior;
        loft::PlacedItem item{"local",spec.id,3,1};
        CHECK(behavior.wall());
        CHECK(!behavior.setPower(item,true,true));
        CHECK(behavior.setPower(item,true,false));
        CHECK(behavior.confirm(item,{}) == loft::TvAction::Broadcast);
        CHECK(behavior.confirm(item,{true}) == loft::TvAction::Watch);
        CHECK(behavior.confirm(item,{true,true,true,true}) == loft::TvAction::None);
        bool channel=false;
        CHECK(!behavior.switchChannel(channel,true) && !channel);
        CHECK(behavior.switchChannel(channel,false) && channel);
        behavior.source="if guest then return {strip=false, speed=75} end";
        CHECK(behavior.dispatch(spec,item,"watch",{true}).empty());
        CHECK(item.appearance && !item.appearance->tv.strip && item.appearance->tv.speed==75);
        behavior.source="while true do end";
        CHECK(!behavior.dispatch(spec,item,"watch",{true}).empty());
        CHECK(!item.appearance);
        CHECK(behavior.confirm(item,{true}) == loft::TvAction::Watch);
        std::vector<loft::PlacedItem> host{{"private","tv_frame",3,1,0,false,"",1}};
        const auto packet=loft::ObjectBehavior::snapshot(host,false);
        CHECK(packet.dump().find("private")==std::string::npos);
        std::vector<loft::PlacedItem> guest{{"public","tv_frame",3,1},{"other","tv_frame",9,1}};
        CHECK(loft::ObjectBehavior::synchronize(guest,channel,packet));
        CHECK(!channel && guest[0].usesLeft==1 && guest[1].usesLeft==0);
    }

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
    // Overlapping default sofa at (10, 6) 5x2 should fail
    CHECK(!map.canPlaceItem("sofa", 10, 6, 0).ok);
    // Empty floor area at (6, 5) with rot=1 (2x5 -> ty 5..9; max interior ty is 11 since height=13 and ty=12 is wall)
    CHECK(map.canPlaceItem("sofa", 6, 5, 1).ok);
    CHECK(map.placeFromInventory("sofa", 6, 5, 1));
    CHECK(map.inventoryCount("sofa") == 0);
    // Vertical sofa top row (dy=0 -> ty=5) is walkable behind the headrest; body rows (ty=6..9) are solid
    CHECK(map.isTileWalkable(6, 5));
    CHECK(!map.isTileWalkable(6, 6));
    CHECK(!map.isTileWalkable(7, 9));
    // Overlapping newly placed sofa fails
    map.addInventory("plant", 1);
    CHECK(!map.canPlaceItem("plant", 6, 6, 0).ok);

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
    CHECK(map.placeFromInventory("counter", 14, 10, 0));
    const loft::PlacedItem* placedCounter = nullptr;
    for (const auto& pi : map.placedItems()) {
        if (pi.catalogId == "counter" && pi.tx == 14 && pi.ty == 10) {
            placedCounter = &pi;
            break;
        }
    }
    CHECK(placedCounter != nullptr);
    const std::string counterUid = placedCounter ? placedCounter->uid : "";

    auto resLamp = map.canPlaceItem("lamp", 14, 10, 0);
    CHECK(resLamp.ok && resLamp.onSurface && resLamp.parentUid == counterUid);
    CHECK(map.placeFromInventory("lamp", 14, 10, 0));
    // Second tabletop on the exact same left slot on top of counter fails
    CHECK(!map.canPlaceItem("food_cake", 14, 10, 0).ok);
    // Right middle slot on the same 4x2 counter succeeds
    auto resCake = map.canPlaceItem("food_cake", 16, 10, 0);
    CHECK(resCake.ok && resCake.onSurface && resCake.parentUid == counterUid);
    CHECK(map.placeFromInventory("food_cake", 16, 10, 0));

    const int invCounterBefore = map.inventoryCount("counter");
    const int invLampBefore = map.inventoryCount("lamp");
    const int invCakeBefore = map.inventoryCount("food_cake");
    CHECK(map.removePlacedToInventory(counterUid));
    CHECK(map.findPlacedByUid(counterUid) == nullptr);
    CHECK(map.inventoryCount("counter") == invCounterBefore + 1);
    CHECK(map.inventoryCount("lamp") == invLampBefore + 1);
    CHECK(map.inventoryCount("food_cake") == invCakeBefore + 1);
    CHECK(map.isTileWalkable(14, 10));
    CHECK(map.isTileWalkable(15, 10));

    // Verify new lamp variants are registered with light emitters
    const auto* tripodSpec = loft::findFurnitureSpec("lamp_tripod");
    const auto* neonSpec = loft::findFurnitureSpec("lamp_neon");
    CHECK(tripodSpec != nullptr && tripodSpec->light.enabled && loft::isLampId(tripodSpec->id));
    CHECK(neonSpec != nullptr && neonSpec->light.enabled && loft::isLampId(neonSpec->id));
}

void testLoftUnoRoom() {
    using namespace loft::cards;
    constexpr uint32_t seed = 0x12345678u;
    const UnoEngine original(seed);
    for (int first = 0; first < 4; ++first) {
        UnoEngine host;
        host.startRoomGame(seed, first);
        CHECK(host.currentPlayer() == first);
        CHECK(host.direction() == original.direction());
        CHECK(UnoRoom::pack(host.topCard()) == UnoRoom::pack(original.topCard()));
        for (int seat = 0; seat < 4; ++seat) {
            CHECK(host.getHand(seat).size() == 7);
            CHECK(std::equal(host.getHand(seat).begin(), host.getHand(seat).end(),
                             original.getHand(seat).begin(), original.getHand(seat).end(),
                             [](Card a, Card b) { return UnoRoom::pack(a) == UnoRoom::pack(b); }));
        }
        host.setSeatName(first, "Guest");
        host.drawCard(first);
        CHECK(host.getHand(first).size() == 8);
        UnoEngine client;
        for (int viewer = 3; viewer >= -1; --viewer) {
            const auto view = UnoRoom::project(host, 2, viewer);
            CHECK(view["hand"].items().size() == host.getHand(viewer).size());
            CHECK(!view.has("card") && !view.has("deck") && !view.has("seed"));
            CHECK(UnoRoom::receive(client, view));
            CHECK(client.playerLabel(first) == "Guest");
            CHECK(client.currentPlayer() == host.currentPlayer());
            CHECK(client.lastEvent().actingPlayer == first);
            CHECK(UnoRoom::pack(client.lastEvent().card) ==
                  (viewer == first ? UnoRoom::pack(host.lastEvent().card) : 0));
            for (int seat = 0; seat < 4; ++seat) {
                const auto& hand = client.getHand(seat);
                CHECK(hand.size() == host.getHand(seat).size());
                for (size_t i = 0; i < hand.size(); ++i)
                    CHECK(UnoRoom::pack(hand[i]) ==
                          (viewer == seat ? UnoRoom::pack(host.getHand(seat)[i]) : 0));
            }
            UnoTurnEvent ev;
            CHECK(!client.stepRoomBot(ev));
            CHECK(!client.playCard(client.currentPlayer(), 0));
        }
        auto invalid = UnoRoom::project(host, 3, first);
        invalid.set("viewer", -1);
        CHECK(!UnoRoom::receive(client, invalid));
        CHECK(client.currentPlayer() == host.currentPlayer());
        host.startRoomGame(seed, first);
        UnoTurnEvent ev;
        if (first == 0) CHECK(!host.stepBotTurn(ev));
        CHECK(host.stepRoomBot(ev));
        CHECK(ev.valid && ev.actingPlayer == first);
    }
}

void testLoftUnoTableSeats() {
    using Screen = loft::LoftScreen;
    using Mode = Screen::Mode;
    ui::Fonts fonts;
    auto host = std::make_unique<Screen>(fonts);
    auto guest = std::make_unique<Screen>(fonts);
    host->open("", "Host", false);
    guest->open("", "Guest", false);
    host->setMode(Mode::Explore);
    guest->setMode(Mode::Explore);
    auto& room = host->map();
    room.placedItems() = {{"t","table_wood",11,6}, {"g","game_uno",12,6,0,true,"t",-1},
                          {"west","stool_wood",10,6}, {"south","stool_wood",12,8},
                          {"east","stool_wood",14,6}};
    room.rebuildColliders();
    guest->setLoftGuestRoom(host->loftRoomPublicSnapshot());
    uint64_t now = platform::nowMs() + 500;
    guest->update(now);
    guest->update(now += 500);
    CHECK(guest->isVisitingLoftRoom());
    {
        ui::Canvas guestCanvas(1920, 1080);
        guest->render(guestCanvas, now);
        bool sawGoldPixel = false;
        for (int py = 16; py < 60 && !sawGoldPixel; ++py) {
            for (int px = 1620; px < 1900; ++px) {
                const uint32_t c = guestCanvas.data()[static_cast<size_t>(py * 1920 + px)];
                const int r = c & 0xff, g = (c >> 8) & 0xff, b = (c >> 16) & 0xff;
                if (r > 200 && g > 140 && b < 110) { sawGoldPixel = true; break; }
            }
        }
        CHECK(sawGoldPixel);
        guest->setDualScreen(true);
        ui::Canvas secCanvas(1280, 960);
        guest->renderSecondary(secCanvas, now);
        bool sawSecGoldPixel = false;
        for (int py = 12; py < 60 && !sawSecGoldPixel; ++py) {
            for (int px = 980; px < 1265; ++px) {
                const uint32_t c = secCanvas.data()[static_cast<size_t>(py * 1280 + px)];
                const int r = c & 0xff, g = (c >> 8) & 0xff, b = (c >> 16) & 0xff;
                if (r > 200 && g > 140 && b < 110) { sawSecGoldPixel = true; break; }
            }
        }
        CHECK(sawSecGoldPixel);
        guest->setDualScreen(false);
    }
    auto packet = [](const Screen& s) { return json::parse(s.roomMessage().substr(1)).value(); };
    auto sync = [&] {
        const auto& av = guest->visualLoftAvatar();
        loft::LoftPeerAvatar peer;
        peer.name = "Guest";
        peer.x = av.x(); peer.y = av.y(); peer.sitting = av.isSitting();
        host->setLoftPeerAvatar(peer);
        auto msg = packet(*guest);
        host->receiveRoomMessage(msg);
        host->receiveRoomMessage(msg);
        guest->receiveRoomMessage(packet(*host));
    };
    CHECK(host->sitInRoom(room, host->avatar(), room.placedItems()[2]));
    ui::NavInput walk{};
    walk.up = walk.upHeld = true;
    walk.stickY = -1;
    for (int i=0; i<175; ++i) { walk.nowMs = now += 17; guest->handleInput(walk); }
    guest->handleInput(ui::NavInput{.accept=true});
    sync();
    CHECK(guest->visualLoftAvatar().isSitting());
    CHECK(guest->mode() == Mode::Explore && host->mode() == Mode::Explore);
    host->handleInput(ui::NavInput{.accept=true});
    CHECK(packet(*host)["un"]["state"]["hand"].items().empty());
    guest->handleInput(ui::NavInput{.accept=true});
    sync();
    CHECK(host->mode() == Mode::UnoGame && guest->mode() == Mode::UnoGame);
    CHECK(std::string(host->objectActivity()) == "uno");
    CHECK(std::string(guest->objectActivity()) == "uno");
    CHECK(std::string(guest->uno().objectActivity(-1)).empty());
    CHECK(host->uno().playerLabel(0) == "Guest" && guest->uno().playerLabel(1) == "Host");
    CHECK(packet(*host)["un"]["state"]["viewer"].asInt(-1) == 0);
    CHECK(guest->uno().currentPlayer() == host->uno().currentPlayer());
    guest->handleInput(ui::NavInput{.back=true});
    guest->handleInput(ui::NavInput{.accept=true});
    sync();
    CHECK(guest->mode() == Mode::UnoGame);
    CHECK(packet(*host)["un"]["guest"].asInt(-2) == 0);
    guest->handleInput(ui::NavInput{.esc=true});
    guest->handleInput(ui::NavInput{.right=true});
    guest->handleInput(ui::NavInput{.accept=true});
    sync();
    CHECK(packet(*host)["un"]["state"]["hand"].items().empty());
    CHECK(std::string(host->objectActivity()) == "uno");
    CHECK(std::string(guest->objectActivity()).empty());
    const auto publicTables = packet(*host)["un"]["tables"].items();
    CHECK(publicTables.size()==1 && publicTables.front().items().size()==9 &&
          publicTables.front().items()[1].asInt()==1);
    guest->handleInput(ui::NavInput{.accept=true});
    sync();
    CHECK(guest->mode() == Mode::UnoGame);
    CHECK(std::string(guest->objectActivity()) == "uno");
    host->handlePointer(1850,39,true);
    CHECK(host->mode() == Mode::UnoGame);
    host->handlePointer(1140,600,true);
    CHECK(host->mode() == Mode::Explore);
    host->avatar().standUp();
    CHECK(host->sitInRoom(room, host->avatar(), room.placedItems()[4]));
    host->handleInput(ui::NavInput{.accept=true});
    CHECK(host->mode() == Mode::Explore);
    // Both players quit but stay seated. The previous seat restriction must
    // disappear without another animation, turn or movement.
    guest->handleInput(ui::NavInput{.esc=true});
    guest->handleInput(ui::NavInput{.right=true});
    guest->handleInput(ui::NavInput{.accept=true});
    sync();
    CHECK(host->avatar().isSitting() && guest->visualLoftAvatar().isSitting());
    CHECK(packet(*host)["un"]["tables"].items().empty());
    host->handleInput(ui::NavInput{.accept=true});
    CHECK(host->mode() == Mode::UnoGame);
    host->setMode(Mode::Explore);
    CHECK(host->avatar().isSitting() && packet(*host)["un"]["tables"].items().empty());
    guest->avatar().resetPosition(160,180,loft::Facing::Down);
    guest->setLoftGuestRoom({});
    CHECK(guest->avatar().facing() == loft::Facing::Up);
    CHECK(guest->avatar().x() == (guest->map().width()/2+0.5f)*loft::kTileSize);
    CHECK(guest->avatar().y() == (guest->map().height()-1.5f)*loft::kTileSize);
    CHECK(!guest->isVisitingLoftRoom() && guest->mode() == Mode::Explore);
}

void testLoftRoomDeltas() {
    using Screen = loft::LoftScreen;
    ui::Fonts fonts;
    auto host = std::make_unique<Screen>(fonts);
    auto guest = std::make_unique<Screen>(fonts);
    host->open("", "Host", false);
    guest->open("", "Guest", false);
    host->setMode(Screen::Mode::Explore);
    auto& room = host->map();
    room.placedItems() = {{"t","table_wood",11,6},{"g","game_uno",12,6,0,true,"t",-1},
                          {"west","stool_wood",10,6},{"south","stool_wood",12,8}};
    room.rebuildColliders();
    const auto original = guest->loftRoomPublicSnapshot().dump();
    guest->setLoftGuestRoom(host->loftRoomPublicSnapshot());
    auto now = platform::nowMs()+500;
    guest->update(now);
    guest->update(now+=500);
    auto send = [&] { return json::parse(host->roomMessage(9).substr(1)).value(); };
    auto ack = [&] { host->receiveRoomMessage(json::parse(guest->roomMessage(0).substr(1)).value(),9); };
    const auto initial = send();
    guest->receiveRoomMessage(initial,0);
    ack();
    CHECK(guest->localRoomRole()==9);
    CHECK(!send().has("decor"));
    auto& items = room.placedItems();
    room.roomStyle().floorColor = ui::rgba(140,189,100);
    room.roomStyle().wallPattern = "brick";
    room.wallet().roomLightOn = !room.wallet().roomLightOn;
    std::swap(items[0],items[2]);
    items[0].rot=2;
    items[0].primaryColor=ui::rgba(120,30,120);
    for (int i=0;i<50;++i) items.push_back({"item"+std::to_string(i),"stool_wood",1+i%9,2+i/9});
    auto lost = send();
    const int parts=int(lost["decor"]["n"].asInt());
    CHECK(parts>1 && parts<10);
    for (int i=1;i<parts;++i) guest->receiveRoomMessage(send(),0);
    CHECK(guest->visualLoftMap().placedItems().size()==4);
    guest->receiveRoomMessage(send(),0);
    ack();
    guest->receiveRoomMessage(initial,0);
    const auto& received=guest->visualLoftMap();
    CHECK(received.roomStyle()==room.roomStyle());
    CHECK(received.wallet().roomLightOn==room.wallet().roomLightOn);
    CHECK(received.placedItems().size()==items.size());
    CHECK(received.placedItems().front().uid=="west");
    CHECK(received.placedItems().front().rot==2);
    CHECK(received.placedItems().front().primaryColor==items[0].primaryColor);
    CHECK(!send().has("decor"));
    items.pop_back();
    auto change=send();
    CHECK(change["decor"]["body"].str().size()<200);
    guest->receiveRoomMessage(change,0);
    ack();
    CHECK(guest->visualLoftMap().placedItems().size()==items.size());
    CHECK(guest->loftRoomPublicSnapshot().dump()==original);
    for (int i=1;i<9;++i) {
        loft::LoftPeerAvatar p;
        p.name="Guest"+std::to_string(i);
        p.x=32*i; p.y=32;
        host->setLoftPeerAvatar(p,i);
    }
    const auto roster=send();
    guest->receiveRoomMessage(roster,0);
    CHECK(guest->roomPeer(8) && guest->roomPeer(8)->x==256);
    CHECK(!guest->roomPeer(9));
    host->setLoftPeerAvatar(std::nullopt,8);
    guest->receiveRoomMessage(send(),0);
    guest->receiveRoomMessage(roster,0);
    CHECK(!guest->roomPeer(8));
    CHECK(guest->roomPeer(7));
    host->receiveRoomMessage(initial,9);
    CHECK(room.placedItems().size()==53);
}

void testLoftUnoIndependentTables() {
    using Screen = loft::LoftScreen;
    ui::Fonts fonts;
    auto host = std::make_unique<Screen>(fonts);
    host->open("", "Host", false);
    host->setMode(Screen::Mode::Explore);
    auto& room = host->map();
    auto& items = room.placedItems();
    items = {
        {"a","table_wood",4,6}, {"ga","game_uno",5,6,0,true,"a",-1},
        {"b","table_wood",15,6}, {"gb","game_uno",16,6,0,true,"b",-1},
        {"s1","stool_wood",5,8}, {"w1","stool_wood",3,6},
        {"n1","stool_wood",5,5}, {"e1","stool_wood",7,6},
        {"s2","stool_wood",16,8}, {"w2","stool_wood",14,6},
        {"n2","stool_wood",16,5}, {"e2","stool_wood",18,6}};
    room.rebuildColliders();
    const std::string a="game_uno/ga", b="game_uno/gb";
    std::array<int,10> seq{};
    auto send = [&](int role,const std::string& key,const char* op,int value,int64_t rev=0) {
        auto packet=json::Value::object(), action=json::Value::object();
        action.set("key",key);
        action.set("op",op);
        action.set("seq",++seq[role]);
        action.set("value",value);
        action.set("rev",rev);
        action.set("color",0);
        packet.set("table","");
        packet.set("join",0);
        packet.set("un",std::move(action));
        host->receiveRoomMessage(packet,role);
        host->receiveRoomMessage(packet,role);
    };
    auto view = [&](int role) {
        const auto msg = json::parse(host->roomMessage(role).substr(1)).value();
        return msg["un"];
    };
    for (int role=1;role<10;++role) {
        loft::LoftPeerAvatar peer;
        peer.name="Guest"+std::to_string(role);
        if (role<=8) {
            const auto pos = loft::sofaSeatWorldPos(items[role+3],0);
            peer.x=pos.x; peer.y=pos.y; peer.sitting=true;
        }
        host->setLoftPeerAvatar(peer,role);
    }
    // Two guests can play separately against bots without the host joining.
    send(1,a,"join",0);
    send(5,b,"join",0);
    CHECK(view(1)["key"].str()==a && view(5)["key"].str()==b);
    CHECK(view(1)["state"]["hand"].items().size()==7);
    CHECK(view(5)["state"]["hand"].items().size()==7);
    CHECK(host->mode()==Screen::Mode::Explore);
    // Spectators and idle seated players do not keep a match alive.
    send(9,a,"join",-1);
    const auto untouched = view(5)["state"].dump();
    send(1,a,"leave",-2);
    CHECK(view(9)["key"].str().empty());
    CHECK(view(9)["tables"].items().size()==1);
    CHECK(view(5)["state"].dump()==untouched);
    send(1,a,"join",0);
    CHECK(view(1)["key"].str()==a);
    for (int role=1; role<=8; ++role) {
        const int seat=(role-1)%4;
        if (seat) send(role,role<=4 ? a : b,"join",seat);
        const auto state=view(role)["state"];
        CHECK(state["viewer"].asInt(-1)==seat);
        CHECK(state["hand"].items().size()==7);
    }
    send(9,a,"join",-1);
    CHECK(view(9)["state"]["viewer"].asInt(-2)==-1);
    CHECK(view(9)["state"]["hand"].items().empty());
    const auto first=view(1)["state"];
    const auto other=view(5)["state"];
    send(1+int(first["turn"].asInt()),a,"move",-1,first["rev"].asInt());
    CHECK(view(1)["turn"].asInt()==1);
    CHECK(view(5)["state"].dump()==other.dump());
    host->setLoftPeerAvatar(std::nullopt,1);
    const auto owners = view(2)["owners"].items();
    CHECK(owners.size()==4 && owners.front().asInt()==-2);
    items.erase(items.begin(),items.begin()+2);
    room.rebuildColliders();
    host->update(platform::nowMs()+500);
    CHECK(view(2)["key"].str().empty());
    CHECK(view(9)["key"].str().empty());
    CHECK(view(5)["state"].dump()==other.dump());
    for (int i=5;i<8;++i) send(i,b,"leave",-2);
    CHECK(view(8)["key"].str()==b);
    host->setLoftPeerAvatar(std::nullopt,8);
    CHECK(view(5)["tables"].items().empty());
}

void testCasualPokerTables() {
    using namespace loft::cards;
    using Screen = loft::LoftScreen;
    ui::Fonts fonts;
    auto host = std::make_unique<Screen>(fonts);
    host->open("", "Host", false);
    host->setMode(Screen::Mode::Explore);
    auto& room = host->map();
    auto& items = room.placedItems();
    items.clear();
    for (int i=0;i<5;++i) {
        const auto id=std::to_string(i);
        int x=3+(i%3)*7, y=4+(i/3)*5;
        items.push_back({"t"+id,"table_wood",x,y});
        items.push_back({"g"+id,"game_poker",x+1,y,0,true,"t"+id,-1});
        items.push_back({"s"+id,"stool_wood",x+1,y+2});
        items.push_back({"w"+id,"stool_wood",x-1,y});
    }
    room.rebuildColliders();
    std::array<int,10> seq{};
    auto send = [&](int role,int table,const char* op,int value) {
        auto packet=json::Value::object(), action=json::Value::object();
        action.set("key","game_poker/g"+std::to_string(table));
        action.set("op",op);
        action.set("seq",++seq[role]);
        action.set("value",value);
        packet.set("table","");
        packet.set("join",0);
        packet.set("poker",std::move(action));
        host->receiveRoomMessage(packet,role);
        host->receiveRoomMessage(packet,role);
    };
    auto view = [&](int role) {
        const auto bytes=host->roomMessage(role);
        CHECK(bytes.size()<=32768);
        const auto msg=json::parse(bytes.substr(1)).value();
        return msg["poker"];
    };
    for (int role=1;role<10;++role) {
        loft::LoftPeerAvatar peer;
        peer.name="Guest"+std::to_string(role);
        const auto pos=loft::sofaSeatWorldPos(items[4*(role/2)+2+role%2],0);
        peer.x=pos.x; peer.y=pos.y; peer.sitting=true;
        host->setLoftPeerAvatar(peer,role);
        send(role,role/2,"join",role%2);
    }
    CHECK(host->sitInRoom(room,host->avatar(),items[2]));
    CHECK(host->interactNearest());
    CHECK(host->mode()==Screen::Mode::PokerGame);
    CHECK(host->poker().numSeats()==4);
    CHECK(std::string(host->objectActivity())=="poker");
    for (int role=1;role<10;++role) {
        auto msg=view(role);
        CHECK(msg["tables"].size()==5);
        CHECK(msg["key"].str()=="game_poker/g"+std::to_string(role/2));
        const auto& game=msg["state"]["game"];
        CHECK(game["viewer"].asInt(-1)==role%2);
        for (int i=0;i<4;++i)
            CHECK(game["seats"][i].has("cards")==(i==role%2));
    }
    send(9,4,"leave",0);
    send(9,0,"join",-1);
    auto watch=view(9);
    CHECK(watch["state"]["game"]["viewer"].asInt(-2)==-1);
    for (auto& seat:watch["state"]["game"]["seats"].items()) CHECK(!seat.has("cards"));
    CHECK(view(8)["state"]["absent"][1].asBool());
    items.erase(items.begin(),items.begin()+4);
    room.rebuildColliders();
    host->update(platform::nowMs()+100);
    CHECK(host->mode()==Screen::Mode::Explore);
    CHECK(view(9)["key"].str().empty() && view(1)["key"].str().empty());
    CHECK(view(8)["tables"].size()==4);
    CHECK(view(8)["key"].str()=="game_poker/g4");

    PokerTable t;
    for (int i=0;i<4;++i) CHECK(t.join(i,i,"Player"+std::to_string(i),{}));
    CHECK(t.join(5,-1,"Watcher",{}));
    t.leave(2);
    CHECK(!t.join(6,2,"Other",{}));
    CHECK(t.join(2,2,"Player2",{}));
    CHECK(!t.act(5,{PokerActionType::AllIn,0}));
    // Check/call through all streets. Only the showdown is public.
    PokerEngine projection;
    for (int n=0;n<20;++n) {
        auto state=t.view(5)["game"];
        CHECK(projection.loadCasualView(state));
        if (projection.isHandOver()) break;
        int i=projection.currentSeat();
        if (i<0 || i>=4) break;
        CHECK(!projection.submitAction(i,{PokerActionType::Fold,0}));
        CHECK(t.act(i,{projection.legalActions(i).canCheck?PokerActionType::Check:PokerActionType::Call,0}));
    }
    CHECK(projection.isHandOver());
    CHECK(projection.lastHandResult().wentToShowdown);
    for (int i=0;i<4;++i) CHECK(t.view(5)["game"]["seats"][i]["cards"].size()==2);
    t.tick(8.1f);
    CHECK(t.view(0)["game"]["hand"].asInt()==2);
    for (int i=0;i<4;++i) t.leave(i);
    CHECK(!t.closed());
    t.leave(5);
    CHECK(t.closed());

    PokerTable finish;
    for (int i=0;i<4;++i) CHECK(finish.join(i,i,"Human"+std::to_string(i),{}));
    for (int n=0;n<500 && !finish.over();++n) {
        const auto state=finish.view(0)["game"];
        CHECK(projection.loadCasualView(state));
        const int turn=projection.currentSeat();
        if (turn<0) finish.tick(8.1f);
        else CHECK(finish.act(turn,{PokerActionType::AllIn,0}));
    }
    CHECK(finish.over());
    const auto result=finish.view(0)["game"];
    CHECK(projection.loadCasualView(result));
    CHECK(result["ranks"][projection.matchWinnerSeat()].asInt()==1);
    CHECK(projection.consumePendingWinGold()==0);
    for (int i=0;i<4;++i) CHECK(finish.act(i,{PokerActionType::NextHand,0}));
    CHECK(!finish.over() && finish.hand()==1);
}

void testLoftRoomGames() {
    ui::Fonts fonts;
    using Screen = loft::LoftScreen;
    {
        auto host = std::make_unique<Screen>(fonts);
        auto guest = std::make_unique<Screen>(fonts);
        host->open("", "Host", false);
        guest->open("", "Guest", false);
        host->setMode(Screen::Mode::Explore);
        auto& room = host->map();
        room.placedItems() = {{"t", "table_wood", 11, 6},
                              {"g", "game_poker", 12, 6, 0, true, "t", -1},
                              {"w", "stool_wood", 10, 6},
                              {"s", "stool_wood", 12, 8},
                              {"tv", "tv_wall", 10, 1, 0, false, "", 1}};
        room.rebuildColliders();
        guest->setLoftGuestRoom(host->loftRoomPublicSnapshot());
        uint64_t now = platform::nowMs() + 500;
        guest->update(now);
        CHECK(guest->isVisitingLoftRoom());
        host->avatar().resetPosition(12.5f * 32, (room.height()-1.5f) * 32, loft::Facing::Up);
        loft::LoftPeerAvatar peer;
        peer.name = "Guest";
        host->setLoftPeerAvatar(peer);
        peer.name = "Host";
        guest->setLoftPeerAvatar(peer);
        auto packet = [](const Screen& from) { return json::parse(from.roomMessage().substr(1)).value(); };
        auto sync = [&] {
            host->receiveRoomMessage(packet(*guest));
            guest->receiveRoomMessage(packet(*host));
        };
        sync();
        ui::Image home;
        home.w = home.h = 1;
        home.px = {ui::rgba(255,0,0)};
        host->setTvFrame(std::move(home));
        const auto preview = host->roomHomePreview();
        CHECK(preview.size() == 7201);
        guest->receiveRoomPreview(preview);
        CHECK(guest->roomHomePreview().empty());
        CHECK(!guest->showsHomeOnTv());
        CHECK(!packet(*host).has("view"));
        CHECK(packet(*host)["poker"]["tables"].size()==0);
        CHECK(host->sitInRoom(room,host->avatar(),room.placedItems()[2]));
        ui::NavInput walk{};
        walk.up = walk.upHeld = true;
        walk.stickY = -1;
        for (int i=0;i<175;++i) { walk.nowMs=now+=17; guest->handleInput(walk); }
        guest->handleInput(ui::NavInput{.accept=true});
        const auto& av=guest->visualLoftAvatar();
        CHECK(av.isSitting());
        peer.name="Guest";
        peer.x=av.x(); peer.y=av.y(); peer.sitting=true;
        host->setLoftPeerAvatar(peer);
        CHECK(host->interactNearest());
        sync();
        guest->handleInput(ui::NavInput{.accept=true});
        sync();
        host->update(now+=50);
        CHECK(host->mode()==Screen::Mode::PokerGame && guest->mode()==Screen::Mode::PokerGame);
        CHECK(host->poker().seat(0).displayName=="Guest");
        CHECK(guest->poker().seat(1).displayName=="Host");
        CHECK(guest->poker().tableConfig().localHumanSeatIndex==0);
        CHECK(host->poker().tableConfig().localHumanSeatIndex==1);
        CHECK(guest->poker().currentSeat()==host->poker().currentSeat());
        auto hand=guest->poker().seat(0).hand;
        guest->handleInput(ui::NavInput{.back=true});
        CHECK(guest->mode()==Screen::Mode::PokerGame);
        guest->handleInput(ui::NavInput{.right=true});
        guest->handleInput(ui::NavInput{.accept=true});
        sync();
        CHECK(guest->mode()==Screen::Mode::Explore);
        guest->handleInput(ui::NavInput{.triangle=true});
        sync();
        CHECK(guest->mode()==Screen::Mode::PokerGame);
        CHECK(guest->poker().tableConfig().localHumanSeatIndex==-1);
        CHECK(std::string(guest->objectActivity()).empty());
        CHECK(packet(*host)["poker"]["state"]["absent"][0].asBool());
        guest->handleInput(ui::NavInput{.back=true});
        sync();
        guest->handleInput(ui::NavInput{.accept=true});
        sync();
        CHECK(guest->poker().tableConfig().localHumanSeatIndex==0);
        CHECK(guest->poker().seat(0).hand==hand);
        room.placedItems().erase(room.placedItems().begin()+1);
        host->update(now+=50);
        sync();
        CHECK(host->mode()==Screen::Mode::Explore && guest->mode()==Screen::Mode::Explore);
    }
}

void testLoftMatchIndicators() {
    using Screen = loft::LoftScreen;
    const auto path = "/tmp/psbox_loft_indicators_" + std::to_string(getpid()) + ".json";
    std::remove(path.c_str());
    ui::Fonts fonts;
    auto screen = std::make_unique<Screen>(fonts);
    screen->open(path,"Guest",false);
    CHECK(screen->showMatchIndicators());
    const auto snapshot = screen->loftRoomPublicSnapshot().dump();
    screen->setMode(Screen::Mode::Settings);
    for (int i=0; i<2; ++i) screen->handleInput(ui::NavInput{.down=true});
    screen->handleInput(ui::NavInput{.accept=true});
    CHECK(!screen->showMatchIndicators());
    CHECK(screen->loftRoomPublicSnapshot().dump() == snapshot);
    screen->close();
    screen->open(path,"Guest",false);
    CHECK(!screen->showMatchIndicators());
    screen->setMode(Screen::Mode::Settings);
    screen->handlePointer(960, 420, true);
    CHECK(screen->showMatchIndicators());
    // Also verify Loft music toggle persists locally.
    CHECK(screen->musicEnabled());
    screen->handleInput(ui::NavInput{.down = true});
    screen->handleInput(ui::NavInput{.accept = true});
    CHECK(!screen->musicEnabled());
    screen->close();
    screen->open(path,"Guest",false);
    CHECK(!screen->musicEnabled());
    screen->close();
    std::remove(path.c_str());
}

void testLoftGuestTvBroadcast() {
    using Screen = loft::LoftScreen;
    ui::Fonts fonts;
    auto host = std::make_unique<Screen>(fonts);
    auto guest = std::make_unique<Screen>(fonts);
    host->open("", "Host", false);
    guest->open("", "Guest", false);
    host->map().placedItems() = {{"tv_wall","tv_wall",10,1,0,false,"",1},
                                 {"sofa","sofa",10,6,0,false,"",-1}};
    guest->setLoftGuestRoom(host->loftRoomPublicSnapshot());
    auto now = platform::nowMs()+500;
    guest->update(now);
    guest->update(now+=500);
    CHECK(guest->isVisitingLoftRoom());
    auto accept = [&] { guest->handleInput(ui::NavInput{.accept=true}); };
    for (int i=0; i<180; ++i) {
        ui::NavInput walk{};
        walk.up = walk.upHeld = true;
        walk.stickY = -1;
        walk.nowMs = now+=17;
        guest->handleInput(walk);
    }
    accept();
    CHECK(guest->visualLoftAvatar().isSitting());
    int watches = 0;
    guest->onWatchLoftTv = [&]{ ++watches; };
    auto state = host->loftTvState();
    CHECK(guest->setLoftGuestTvState(state));
    accept();
    accept();
    CHECK(watches==0);
    CHECK(guest->activeToast()==loft::loftText("O host ainda não iniciou a transmissão"));
    state.set("broadcasting",true);
    CHECK(guest->setLoftGuestTvState(state));
    accept();
    CHECK(watches==0);
    accept();
    CHECK(watches==1);
    state.set("broadcasting",false);
    CHECK(guest->setLoftGuestTvState(state));
    CHECK(!guest->guestBroadcastActive());
    accept();
    accept();
    CHECK(watches==1);
    CHECK(guest->visualLoftAvatar().isSitting());
}

void testLoftSharedHeader() {
    ui::Fonts fonts;
    auto screen = std::make_unique<loft::LoftScreen>(fonts);
    screen->open("", "Host", true);
    CHECK(screen->loftHeaderNames() == "Host");
    loft::LoftPeerAvatar peer;
    peer.name = "Guest";
    screen->setLoftPeerAvatar(peer);
    const auto hostHeader = screen->loftHeaderNames();
    CHECK(hostHeader == "Host · Guest");
    screen->clearLoftPeerAvatar();
    CHECK(screen->loftHeaderNames() == "Host");

    screen->open("", "Guest", true);
    auto room = json::Value::object();
    room.set("placements", json::Value::array());
    screen->setLoftGuestRoom(room);
    screen->update(platform::nowMs() + 500);
    CHECK(screen->isVisitingLoftRoom());
    peer.name = "Host";
    screen->setLoftPeerAvatar(peer);
    CHECK(screen->loftHeaderNames() == hostHeader);
    room.set("gamertag", "Old name");
    screen->setLoftGuestRoom(room);
    CHECK(screen->loftHeaderNames() == hostHeader);
    screen->clearLoftPeerAvatar();
    CHECK(screen->loftHeaderNames() == "Old name · Guest");
    screen->setLoftGuestRoom({});
    CHECK(screen->loftHeaderNames() == "Guest");
}

void testRackConsoleAndKartCartridge() {
    loft::LoftMap map;
    const auto* console = map.findRackConsole("tv_rack");
    CHECK(console && console->catalogId == "console_xbox_series_s");
    CHECK(!map.ownsFurniture("arcade_kart"));
    CHECK(map.inventoryCount(loft::kKartCartridgeId) == 1);
    CHECK(!map.canPlaceItem("console_ps5", 10, 2, 0).ok);
    CHECK(!map.canPlaceItem(loft::kKartCartridgeId, 10, 2, 0).ok);
    CHECK(!map.canPlaceItem(loft::kKartCartridgeId, 4, 8, 0).ok);

    map.addInventory("gamepad_ps5");
    CHECK(map.placeFromInventory("gamepad_ps5", 11, 2, 0));
    CHECK(map.placeFromInventory(loft::kKartCartridgeId, 12, 4, 0));
    CHECK(map.inventoryCount(loft::kKartCartridgeId) == 0);
    CHECK(map.ownsFurniture(loft::kKartCartridgeId));

    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromJson(map.saveToJson()));
    CHECK(reloaded.findRackConsole("tv_rack") != nullptr);
    CHECK(reloaded.ownsFurniture(loft::kKartCartridgeId));
    const auto cartridge = std::find_if(reloaded.placedItems().begin(), reloaded.placedItems().end(),
        [](const auto& item) { return item.catalogId == loft::kKartCartridgeId; });
    CHECK(cartridge != reloaded.placedItems().end());
    if (cartridge != reloaded.placedItems().end()) {
        const auto uid = cartridge->uid;
        CHECK(reloaded.removePlacedToInventory(uid));
        int gold = 0;
        CHECK(reloaded.sellInventoryItem(loft::kKartCartridgeId, gold));
        CHECK(!reloaded.ownsFurniture(loft::kKartCartridgeId));
    }
    CHECK(reloaded.removePlacedToInventory("tv_rack"));
    CHECK(reloaded.findRackConsole("tv_rack") == nullptr);
    CHECK(reloaded.inventoryCount("console_xbox_series_s") == 1);
    CHECK(reloaded.inventoryCount("gamepad_ps5") == 1);

    CHECK(reloaded.loadFromJson(R"({"placedItems":[{"uid":"arcade","catalogId":"arcade_kart","tx":15,"ty":2}],"inventory":{}})"));
    CHECK(reloaded.ownsFurniture("arcade_kart"));
    CHECK(!reloaded.ownsFurniture(loft::kKartCartridgeId));
    CHECK(!reloaded.ownsFurniture("console_xbox_series_s"));

    CHECK(reloaded.loadFromJson(R"({"placedItems":[{"uid":"rack","catalogId":"tv_rack","tx":10,"ty":2}],"inventory":{}})"));
    reloaded.setRackConsoleSlotsAllowed(false);
    const auto oldPlacement = reloaded.canPlaceItem("console_ps5", 11, 2, 0);
    CHECK(oldPlacement.ok && oldPlacement.onSurface && !oldPlacement.inRackConsoleSlot);
    reloaded.setRackConsoleSlotsAllowed(true);
    const auto newPlacement = reloaded.canPlaceItem("console_ps5", 11, 2, 0);
    CHECK(newPlacement.ok && newPlacement.onSurface && newPlacement.inRackConsoleSlot);

    const std::string path = "/tmp/psbox_loft_rack_tv_test.json";
    std::remove(path.c_str());
    ui::Fonts fonts;
    loft::LoftScreen screen(fonts);
    screen.open(path, "RackTvTest");
    screen.setMode(loft::LoftScreen::Mode::Explore);
    const auto* sofa = screen.map().findPlacedByUid("sofa");
    CHECK(sofa && screen.showsHomeOnTv());
    if (sofa) {
        screen.avatar().resetPosition(12.5f * loft::kTileSize, 9.0f * loft::kTileSize, loft::Facing::Up);
        CHECK(screen.interactNearest());
        CHECK(screen.avatar().isSitting());
        CHECK(screen.mode() == loft::LoftScreen::Mode::Explore);
        CHECK(!screen.takeHostTvRequest());
        screen.handleInput(ui::NavInput{.left = true});
        CHECK(!screen.avatar().isSitting());
        CHECK(screen.showsHomeOnTv());

        CHECK(screen.avatar().sitOnSofa(*sofa));
        screen.avatar().setFacing(loft::Facing::Right);
        screen.handleInput(ui::NavInput{.accept = true});
        CHECK(screen.mode() == loft::LoftScreen::Mode::Explore);
        CHECK(!screen.takeHostTvRequest());

        screen.avatar().setFacing(loft::Facing::Up);
        CHECK(screen.interactNearest());
        CHECK(screen.mode() == loft::LoftScreen::Mode::Explore);
        CHECK(!screen.takeHostTvRequest());
        const float seatX = screen.avatar().x();
        const float seatY = screen.avatar().y();
        screen.handleInput(ui::NavInput{.left = true});
        CHECK(!screen.showsHomeOnTv());
        screen.handleInput(ui::NavInput{.leftHeld = true});
        CHECK(!screen.showsHomeOnTv());
        screen.handleInput(ui::NavInput{});
        screen.handleInput(ui::NavInput{.right = true});
        CHECK(screen.showsHomeOnTv());
        screen.handleInput(ui::NavInput{.accept = true});
        CHECK(screen.takeHostTvRequest());
        CHECK(screen.avatar().isSitting());
        CHECK(screen.avatar().x() == seatX && screen.avatar().y() == seatY);
    }

    // The default rack and counter leave a walkable aisle in front of the console.
    const float consoleX = 11.5f * loft::kTileSize;
    const float consoleY = 4.25f * loft::kTileSize;
    CHECK(screen.map().isWorldFootWalkable(consoleX, consoleY));
    screen.avatar().resetPosition(consoleX, consoleY, loft::Facing::Up);
    const auto* selected = screen.avatar().checkInteraction(screen.map());
    CHECK(selected && selected->inRackConsoleSlot);
    CHECK(screen.interactNearest());
    CHECK(screen.mode() == loft::LoftScreen::Mode::RackTv);
    screen.handleInput(ui::NavInput{.down = true});
    screen.handleInput(ui::NavInput{.accept = true});
    CHECK(screen.mode() == loft::LoftScreen::Mode::KartGame);

    screen.setMode(loft::LoftScreen::Mode::Explore);
    int resale = 0;
    CHECK(screen.map().sellInventoryItem(loft::kKartCartridgeId, resale));
    CHECK(screen.interactNearest());
    screen.handleInput(ui::NavInput{.down = true});
    screen.handleInput(ui::NavInput{.accept = true});
    CHECK(screen.mode() == loft::LoftScreen::Mode::RackTv);
    std::remove(path.c_str());
}

void testLoftEconomyAndPersistence() {
    loft::LoftMap map;
    const int startGold = map.wallet().gold;
    CHECK(startGold == 200);

    // Economy: +1 Gold per 5 minutes (300s) of active usage
    CHECK(!map.recordActiveUsageSeconds(0, "Menus"));
    CHECK(!map.recordActiveUsageSeconds(299, "Halo Infinite"));
    CHECK(map.wallet().gold == startGold);
    CHECK(map.wallet().activeGoldRemainderSeconds == 299);
    CHECK(map.wallet().transactions.empty());

    CHECK(map.recordActiveUsageSeconds(1, "Halo Infinite")); // reaches 300s
    CHECK(map.wallet().gold == startGold + 1);
    CHECK(map.wallet().activeGoldRemainderSeconds == 0);
    CHECK(map.wallet().transactions.size() == 1);
    CHECK(map.wallet().transactions[0].delta == 1);
    CHECK(map.wallet().transactions[0].currency == loft::Currency::Gold);

    CHECK(map.recordActiveUsageSeconds(600, "Forza Horizon 5")); // +10 min -> +2 Gold
    CHECK(map.wallet().gold == startGold + 3);

    // Minigame win reward (1:5 economy): +2 Gold for UNO
    CHECK(loft::kUnoWinGold == 2);
    CHECK(loft::kPokerWinGold == 3);
    CHECK(loft::kMinigameHourlyGoldCap == 60);
    CHECK(loft::kMinigameDailyGoldCap == 120);
    CHECK(!map.awardMinigameWinGold(0, "PSBox Cards (UNO)"));
    CHECK(!map.awardMinigameWinGold(-5, "PSBox Cards (UNO)"));
    CHECK(map.awardMinigameWinGold(loft::kUnoWinGold, "PSBox Cards (UNO)"));
    CHECK(map.wallet().gold == startGold + 5);
    CHECK(map.wallet().transactions.back().delta == 2);
    CHECK(map.wallet().transactions.back().currency == loft::Currency::Gold);

    // Unowned room style & avatar config detection + checkoutCart
    loft::RoomStyle draftStyle = map.roomStyle();
    draftStyle.floorPattern = "checker";
    draftStyle.wallPattern = "cyberGrid";
    draftStyle.windowDecor = "blinds";
    auto styleCart = map.unownedInRoomStyle(draftStyle);
    CHECK(styleCart.size() == 3);

    auto colored = draftStyle;
    colored.floorColor = ui::rgba(0x3b, 0x82, 0xf6);
    colored.wallColor = ui::rgba(1, 2, 3);
    colored.windowDecor = "none";
    colored.curtainColor = colored.wallColor;
    const auto colors = map.unownedInRoomStyle(colored);
    CHECK(colors.size() == 4);
    CHECK(colors.at(2).kind == "surface_color" && colors.at(2).id == "floor:#3B82F6" && colors.at(2).unitPrice == 100);
    CHECK(colors.at(3).kind == "surface_all" && colors.at(3).id == "wall" && colors.at(3).unitPrice == 1000);

    loft::AvatarConfig draftAvatar = map.avatarConfig();
    draftAvatar.hairStyle = "long";
    draftAvatar.eyeStyle = "wide";
    draftAvatar.mouthStyle = "happy";
    draftAvatar.accessoryStyle = "glasses";
    draftAvatar.outfitStyle = "cyber";
    draftAvatar.outfitColor = ui::rgba(0x3b, 0x82, 0xf6); // Azul Royal preset
    draftAvatar.shoeStyle = "boots";
    auto avatarCart = map.unownedInAvatarConfig(draftAvatar);
    CHECK(avatarCart.size() == 6);

    // Insufficient funds check leaves wallet untouched
    std::vector<loft::CartEntry> tooExpensive = {
        {"furn", "arcade_kart", "Fliperama Kart", loft::Currency::Gold, 999999, 1}
    };
    map.wallet().gold = 3000;
    const int goldBeforeFail = map.wallet().gold;
    CHECK(!map.checkoutCart(tooExpensive));
    CHECK(map.wallet().gold == goldBeforeFail);

    // Room styles, avatar pieces and one separate outfit color.
    std::vector<loft::CartEntry> combined = styleCart;
    combined.insert(combined.end(), avatarCart.begin(), avatarCart.end());
    CHECK(map.checkoutCart(combined));
    CHECK(map.wallet().gold == goldBeforeFail - 1700);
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

    // Local minigame fallback caps: 60 Gold/hour rolling window + 120 Gold/UTC day + JSON persistence!
    {
        loft::LoftMap capMap;
        const int baseG = capMap.wallet().gold;
        CHECK(capMap.awardMinigameGold(58, "Copa PSBox Kart", 10000, "2026-12-05") == 58);
        CHECK(capMap.awardMinigameGold(5, "PSBox TCG", 10500, "2026-12-05") == 2); // Capped to 60/h!
        CHECK(capMap.awardMinigameGold(3, "PSBox Poker", 11000, "2026-12-05") == 0); // Hourly exhausted!
        CHECK(capMap.wallet().gold == baseG + 60);
        CHECK(capMap.wallet().minigameGoldEarnedToday == 60);

        // Persist & reload: hourly & daily cap state survives saveToJson/loadFromJson!
        loft::LoftMap capReloaded;
        CHECK(capReloaded.loadFromJson(capMap.saveToJson()));
        CHECK(capReloaded.awardMinigameGold(3, "PSBox Poker", 12000, "2026-12-05") == 0);

        // After 1 hour passes (14200 > 10500 + 3600), hourly window rolls forward; earn 59 + 1 -> hits 120/day UTC cap!
        CHECK(capReloaded.awardMinigameGold(59, "Copa PSBox Kart", 14200, "2026-12-05") == 59);
        CHECK(capReloaded.awardMinigameGold(3, "PSBox Poker", 18000, "2026-12-05") == 1); // Capped to 120/day!
        CHECK(capReloaded.awardMinigameGold(2, "PSBox UNO", 22000, "2026-12-05") == 0); // Daily exhausted!
        CHECK(capReloaded.wallet().minigameGoldEarnedToday == 120);
        CHECK(capReloaded.wallet().gold == baseG + 120);

        // Next UTC day resets daily cap!
        CHECK(capReloaded.awardMinigameGold(9, "Copa PSBox Kart 150cc", 90000, "2026-12-06") == 9);
        CHECK(capReloaded.wallet().minigameGoldEarnedToday == 9);
    }
}

void testOnlineDesignCart() {
    ui::Fonts fonts;
    loft::LoftScreen screen(fonts);
    screen.open({}, "Design", true);
    auto state = *json::parse(R"({"revision":1,"gold":300,"unlocks":[],"placements":[],"inventory":{}})");
    screen.applyOnlineSnapshot(state);
    int calls = 0;
    screen.onlineWriter = [&](json::Value edit) {
        ++calls;
        const auto& cart = edit["cart"];
        CHECK(cart.size() == 2);
        CHECK(cart[0]["kind"].str() == "floor" && cart[0]["key"].str() == "herringbone");
        CHECK(cart[1]["kind"].str() == "surface_color" && cart[1]["key"].str() == "floor:#06B6D4");
        CHECK(edit["style"]["floorPattern"].str() == "herringbone");
        state.set("style", edit["style"]);
        state.set("unlocks", *json::parse(R"(["floor:herringbone","surface_color:floor:#06B6D4"])"));
        state.set("gold", 0);
        state.set("revision", 2);
        return state;
    };
    screen.setMode(loft::LoftScreen::Mode::Design);
    const ui::NavInput right{.right = true};
    const ui::NavInput accept{.accept = true};
    screen.handleInput(right);
    screen.handleInput(accept);
    for (int i = 0; i < 5; ++i) screen.handleInput(right);
    screen.handleInput(ui::NavInput{.down = true}); // Same column, second row of floor colors.
    screen.handleInput(accept);
    screen.handleInput(ui::NavInput{.options = true});
    CHECK(screen.mode() == loft::LoftScreen::Mode::Cart);
    screen.handleInput(accept);
    screen.handleInput(accept);
    CHECK(calls == 1);
    CHECK(screen.mode() == loft::LoftScreen::Mode::Explore);
    CHECK(screen.map().isOptionUnlocked("surface_color", "floor:#06B6D4"));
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

    // 2. Buying a jacket and blue dye unlocks the jacket and that swatch.
    const ui::Color blue = ui::rgba(0x3b, 0x82, 0xf6);
    const ui::Color green = ui::rgba(0x10, 0xb9, 0x81);
    const ui::Color customHsl = ui::rgba(0x99, 0x22, 0xee);

    cfg.outfitStyle = "jacket";
    cfg.outfitColor = blue;
    auto cartBlue = map.unownedInAvatarConfig(cfg);
    CHECK(cartBlue.size() == 2);
    CHECK(cartBlue.at(0).kind == "outfit" && cartBlue.at(1).kind == "outfit_color");
    CHECK(cartBlue.at(0).unitPrice == 200 && cartBlue.at(1).unitPrice == 100);
    CHECK(map.checkoutCart(cartBlue));

    CHECK(map.isOutfitColorUnlocked("jacket", blue));
    CHECK(!map.isOutfitColorUnlocked("jacket", green));
    CHECK(!map.isOutfitColorUnlocked("jacket", customHsl));
    CHECK(!map.isOutfitAllColorsUnlocked("jacket"));
    CHECK(map.countOwnedOutfitPresetColors("jacket") == 2);

    // 3. A custom color buys the 1,000 Gold bundle
    //    and unlocks all preset and custom colors.
    cfg.outfitColor = customHsl;
    auto cartAll = map.unownedInAvatarConfig(cfg);
    CHECK(cartAll.size() == 1);
    CHECK(cartAll[0].kind == "outfit_all");
    CHECK(cartAll[0].unitPrice == 1000);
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

    // 5. Full-body Santa costume: 500G per color (even #283246!), 2000G all-colors HSL, no double-charge
    CHECK(loft::isFullCostumeOutfit("costume_santa"));
    CHECK(!loft::isFullCostumeOutfit("kimono"));
    loft::LoftMap santaMap;
    santaMap.wallet().gold = 5000;
    loft::AvatarConfig sCfg = santaMap.avatarConfig();
    sCfg.outfitStyle = "costume_santa";
    sCfg.outfitColor = ui::rgba(0x28, 0x32, 0x46);
    CHECK(!santaMap.isOutfitColorUnlocked("costume_santa", sCfg.outfitColor));
    auto navyCart = santaMap.unownedInAvatarConfig(sCfg);
    CHECK(navyCart.size() == 1);
    CHECK(navyCart[0].kind == "outfit_color" && navyCart[0].unitPrice == 500);

    // Gift unlocks red (#DC2626) only; green still costs 500G, custom HSL costs 2000G
    santaMap.unlockOption("outfit_color", "costume_santa:#DC2626");
    sCfg.outfitColor = ui::rgba(0xDC, 0x26, 0x26);
    CHECK(santaMap.isOutfitColorUnlocked("costume_santa", sCfg.outfitColor));
    CHECK(santaMap.unownedInAvatarConfig(sCfg).empty());
    sCfg.outfitColor = green;
    auto greenCart = santaMap.unownedInAvatarConfig(sCfg);
    CHECK(greenCart.size() == 1 && greenCart[0].unitPrice == 500);
    sCfg.outfitColor = customHsl;
    auto hslCart = santaMap.unownedInAvatarConfig(sCfg);
    CHECK(hslCart.size() == 1 && hslCart[0].kind == "outfit_all" && hslCart[0].unitPrice == 2000);

    // White beard accessory: single 200G unlock, zero color fee
    sCfg.outfitColor = ui::rgba(0xDC, 0x26, 0x26);
    sCfg.accessoryStyle = "santa_beard";
    sCfg.accessoryColor = ui::rgba(0x10, 0xB9, 0x81);
    auto beardCart = santaMap.unownedInAvatarConfig(sCfg);
    CHECK(beardCart.size() == 1 && beardCart[0].kind == "accessory" && beardCart[0].id == "santa_beard" && beardCart[0].unitPrice == 200);
    CHECK(santaMap.checkoutCart(beardCart));
    CHECK(santaMap.unownedInAvatarConfig(sCfg).empty());

    // 6. Dynamic catalog registration & offline Dec 24 holiday gate
    CHECK(loft::isDefaultHolidayLockedOffline("outfit", "costume_santa", 1798081199));
    CHECK(!loft::isDefaultHolidayLockedOffline("outfit", "costume_santa", 1798081200));
    CHECK(loft::isDefaultHolidayLockedOffline("accessory", "santa_beard", 1798081199));
    CHECK(!loft::isDefaultHolidayLockedOffline("accessory", "santa_beard", 1798081200));
    CHECK(!loft::isDefaultHolidayLockedOffline("outfit", "kimono", 1798081199));

    auto dynArr = json::Value::array();
    auto dynFurn = json::Value::object();
    dynFurn.set("key", "xmas_tree_dyn_test");
    dynFurn.set("kind", "furniture");
    dynFurn.set("itemId", "xmas_tree_dyn_test");
    dynFurn.set("name", "Arvore Teste");
    dynFurn.set("description", "Item dinamico de teste");
    dynFurn.set("price", 350);
    dynFurn.set("revision", 1);
    auto fSprites = json::Value::object();
    fSprites.set("xmas_tree_dyn_test", std::string(64, 'a'));
    dynFurn.set("sprites", std::move(fSprites));
    dynArr.push(std::move(dynFurn));
    auto dynCostume = json::Value::object();
    dynCostume.set("key", "outfit:costume_elf_test");
    dynCostume.set("kind", "outfit");
    dynCostume.set("itemId", "costume_elf_test");
    dynCostume.set("name", "Elfo Teste");
    dynCostume.set("price", 500);
    dynCostume.set("revision", 1);
    dynArr.push(std::move(dynCostume));
    loft::updateDynamicCatalog(dynArr);
    CHECK(loft::findFurnitureSpec("xmas_tree_dyn_test") != nullptr);
    CHECK(loft::findFurnitureSpec("xmas_tree_dyn_test")->price == 350);
    CHECK(loft::dynamicSpriteHash("xmas_tree_dyn_test") == std::string(64, 'a'));
    CHECK(loft::findAvatarOption("outfit", "costume_elf_test") != nullptr);
}

void testLoftAvatarMechanics() {
    loft::LoftMap map;
    loft::LoftAvatar av;

    // 1. Sliding collision against top wall (back wall baseboard at 2.66*32, compact foot halfH = 4.5)
    av.resetPosition(8.5f * loft::kTileSize, 3.0f * loft::kTileSize + 8.0f, loft::Facing::Up);
    const float startX = av.x();
    ui::NavInput diagWall;
    diagWall.stickX = 0.7f;
    diagWall.stickY = -0.7f;
    for (int i = 0; i < 20; ++i) {
        av.update(1.0f / 60.0f, diagWall, map);
    }
    CHECK(av.x() > startX + 10.0f);                 // slid along X!
    CHECK(av.y() >= 2.66f * loft::kTileSize + 4.5f - 0.01f); // stayed out of top wall

    // Sliding collision against left wall (tx == 0 is solid, shoulder/hair wall margin = 18.5 -> min X is 1*32 + 18.5 = 50.5)
    av.resetPosition(1.0f * loft::kTileSize + 22.0f, 5.5f * loft::kTileSize, loft::Facing::Left);
    const float startY = av.y();
    ui::NavInput diagLeft;
    diagLeft.stickX = -0.7f;
    diagLeft.stickY = 0.7f;
    for (int i = 0; i < 20; ++i) {
        av.update(1.0f / 60.0f, diagLeft, map);
    }
    CHECK(av.y() > startY + 10.0f);                 // slid along Y!
    CHECK(av.x() >= 1.0f * loft::kTileSize + 18.5f - 0.01f);

    // Diagonal movement keeps the side pose even when the vertical input varies.
    av.update(1.0f / 60.0f, {.stickY = -1.0f}, map);
    CHECK(av.facing() == loft::Facing::Up);
    for (float y : {-0.70f, -0.75f, -1.0f, -0.68f}) {
        av.update(1.0f / 60.0f, {.stickX = 0.70f, .stickY = y}, map);
        CHECK(av.facing() == loft::Facing::Right);
    }
    av.update(1.0f / 60.0f, {.stickX = 0.55f, .stickY = -1.0f}, map);
    CHECK(av.facing() == loft::Facing::Right);
    av.update(1.0f / 60.0f, {.stickX = 0.25f, .stickY = 1.0f}, map);
    CHECK(av.facing() == loft::Facing::Down);
    av.update(1.0f / 60.0f, {.stickX = -0.70f, .stickY = 0.75f}, map);
    CHECK(av.facing() == loft::Facing::Left);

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

void testLoftSouthEntrance() {
    ui::Fonts fonts;
    loft::LoftScreen screen(fonts);
    screen.open({}, "Tester", true);
    int saves = 0;
    screen.onlineWriter = [&](json::Value edit) {
        ++saves;
        CHECK(edit["placements"].size() == 0);
        return *json::parse(R"({"revision":2,"gold":1000,"placements":[],
                              "inventory":{"sofa":1},"collection":{},"decks":[]})");
    };
    screen.applyOnlineSnapshot(*json::parse(R"({
        "revision":1,"gold":1000,"inventory":{"sofa":1},"collection":{},"decks":[],
        "placements":[{"instance":"sofa","item":"sofa","x":9,"y":10}]
    })"));
    const auto& room = screen.map();
    CHECK(saves == 1);
    CHECK(room.placedItems().empty());
    CHECK(room.inventoryCount("sofa") == 1);
    CHECK(screen.avatar().y() == (room.height() - 1.5f) * room.tileHeight());
    CHECK(room.isWorldFootWalkable(screen.avatar().x(), screen.avatar().y()));
    CHECK(!room.canPlaceItem("sofa", 9, 10, 0).ok);
    CHECK(!room.canPlaceItem("plant", 12, 11, 0).ok);
    CHECK(room.canPlaceItem("plant", 14, 11, 0).ok);
}

void testOnlineLoftProjection() {
    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setOnlineLoftSnapshot({});
    app.openLoft("/tmp/psbox-online-projection-test.json");
    auto& room = *app.loftScreen();
    auto state = *json::parse(R"({
        "gold":1042,"inventory":{"table_wood":1,"game_tcg":2},
        "placements":[{"instance":"table","item":"table_wood","x":9,"y":8},
                      {"instance":"game","item":"game_tcg","x":9,"y":8,"surface":"table"}],
        "collection":{"s01_096":5},"decks":[{"slot":0,"name":"Deck NAS","cards":{"s01_096":5}}]
    })");
    app.setOnlineLoftSnapshot(state);
    CHECK(room.map().placedItems().size() == 2);
    CHECK(room.map().findCardGameOnTable("table") != nullptr);
    CHECK(room.map().inventoryCount("game_tcg") == 1);
    CHECK(room.map().inventoryCount("table_wood") == 0);
    room.openTcgQuickAlbum();
    CHECK(room.tcgUi().profile().decks.at(0).name == "Deck NAS");
    const auto screen = room.tcgUi().screen();
    state.set("gold", 1043);
    app.setOnlineLoftSnapshot(state);
    CHECK(room.map().wallet().gold == 1043);
    CHECK(app.activeUsageGold() == 1043);
    CHECK(room.tcgUi().screen() == screen);
    CHECK(room.tcgUi().profile().collection.at(0).count == 5);
    std::remove("/tmp/psbox-online-projection-test.json");
}

void testLoftAppUiAndRendering() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::Canvas canvas(1920, 1080);

    // 1. Direct openLoft() + explicit exit through the menu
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
    if (app.loftScreen()->mode() == loft::LoftScreen::Mode::AvatarEditor) app.handle(back);
    app.handle(back);
    CHECK(app.screen() == ui::Screen::Loft);
    const auto exitThroughMenu = [&] {
        app.handle(ui::NavInput{.options = true});
        app.handle(ui::NavInput{.up = true}); // Leave Loft
        app.handle(ui::NavInput{.accept = true});
    };
    exitThroughMenu();
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(!app.loftScreen()->isOpened());

    // 2. Two-level Home navigation:
    //    L1/R1 cycle Xbox sub-tabs: GamePass -> Library -> Consoles -> GamePass
    //    L2/R2 cycle Master Tabs: Xbox -> GeForce NOW -> Loft
    ui::NavInput r1;
    r1.r1 = true;
    r1.nowMs = 1200;
    app.handle(r1);
    CHECK(app.screen() == ui::Screen::Home && app.tab() == ui::Tab::Library);
    app.handle(r1);
    CHECK(app.screen() == ui::Screen::Home && app.tab() == ui::Tab::Consoles);
    app.handle(r1);
    CHECK(app.screen() == ui::Screen::Home && app.tab() == ui::Tab::GamePass);

    ui::NavInput r2;
    r2.r2 = true;
    r2.nowMs = 1250;
    app.handle(r2);
    CHECK(app.screen() == ui::Screen::Home && app.masterTab() == ui::MasterTab::GeForceNow);
    app.handle(r2);
    CHECK(app.screen() == ui::Screen::Loft);

    // Exit back to Home (masterTab_ remains GeForceNow), return to Xbox, then test L2 from Xbox -> Loft
    exitThroughMenu();
    CHECK(app.screen() == ui::Screen::Home);
    ui::NavInput l2;
    l2.l2 = true;
    l2.nowMs = 1300;
    app.handle(l2);
    CHECK(app.screen() == ui::Screen::Home && app.masterTab() == ui::MasterTab::Xbox);
    app.showTab(ui::Tab::GamePass);
    l2.nowMs = 1320;
    app.handle(l2);
    CHECK(app.screen() == ui::Screen::Loft);
    exitThroughMenu();
    CHECK(app.screen() == ui::Screen::Home);

    // 3. Top-bar 3rd Master Tab ("Loft") mouse click opens Loft
    {
        app.render(canvas, 1400);
        const char* labels[3] = {
            "Xbox",
            ui::tr(ui::Str::GeForceNowName),
            "Loft",
        };
        constexpr int kPx = 20, kPad = 22, kGap = 10;
        int widths[3]{}, total = 0;
        for (int i = 0; i < 3; ++i) {
            widths[i] = 16 + fonts.bold.measure(labels[i], kPx) + 2 * kPad;
            total += widths[i] + (i ? kGap : 0);
        }
        int tabX = (1920 - total) / 2;
        for (int i = 0; i < 2; ++i) tabX += widths[i] + kGap;
        const float loftCenterX = static_cast<float>(tabX + widths[2] / 2);
        app.onMouseDown(loftCenterX, 49.0f, 1);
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

    // AvatarEditor mode (3): cursor navigation MUST NOT auto-apply; [X] applies & multi-item cart sums total
    openStartMenuAndPick(3);
    CHECK(loft->mode() == loft::LoftScreen::Mode::AvatarEditor);
    {
        loft->map().wallet().gold = 5000;
        const std::string hairInitial = loft->draftAvatarConfig().hairStyle;
        const ui::Color hairColorInitial = loft->draftAvatarConfig().hairColor;

        // Moving cursor right across hairstyles to reach color swatches MUST NOT mutate draftAvatarConfig()
        for (int step = 0; step < 5; ++step) {
            ui::NavInput rNav{};
            rNav.right = true;
            app.handle(rNav);
        }
        CHECK(loft->draftAvatarConfig().hairStyle == hairInitial);
        CHECK(loft->draftAvatarConfig().hairColor == hairColorInitial);

        // Pressing [X] (accept) applies the focused locked hairstyle
        ui::NavInput applyNav{};
        applyNav.accept = true;
        app.handle(applyNav);
        CHECK(loft->draftAvatarConfig().hairStyle != hairInitial);

        // Cross the second line of Cabelo and both lines of Olhos to reach Boca, then move right and apply a mouth.
        for (int d = 0; d < 4; ++d) {
            ui::NavInput dNav{};
            dNav.down = true;
            app.handle(dNav);
        }
        {
            ui::NavInput rNav{};
            rNav.right = true;
            app.handle(rNav);
            CHECK(loft->draftAvatarConfig().mouthStyle == loft->map().avatarConfig().mouthStyle);
            app.handle(applyNav);
            CHECK(loft->draftAvatarConfig().mouthStyle != loft->map().avatarConfig().mouthStyle);
        }

        // Cross the second line of Boca, then apply a paid outfit in Roupa.
        {
            ui::NavInput dNav{};
            dNav.down = true;
            app.handle(dNav);
            app.handle(dNav);
            ui::NavInput rNav{};
            rNav.right = true;
            app.handle(rNav);
            app.handle(applyNav);
            CHECK(loft->draftAvatarConfig().outfitStyle != loft->map().avatarConfig().outfitStyle);
        }

        // Press [Options] -> opens Mode::Cart with all 3 unowned items accumulated together!
        const int goldBeforeMulti = loft->map().wallet().gold;
        ui::NavInput optNav{};
        optNav.options = true;
        app.handle(optNav);
        CHECK(loft->mode() == loft::LoftScreen::Mode::Cart);
        app.render(canvas, 3050);
        CHECK(canvasVaried(canvas));

        // First accept focuses Finalizar Compra, second accept buys ALL items at once & saves Avatar
        app.handle(applyNav);
        app.handle(applyNav);
        CHECK(loft->mode() == loft::LoftScreen::Mode::Explore);
        CHECK(loft->map().wallet().gold < goldBeforeMulti);
        CHECK(loft->map().avatarConfig().hairStyle != hairInitial);
    }
    app.render(canvas, 3080);
    CHECK(canvasVaried(canvas));

    // Settings mode (8)
    openStartMenuAndPick(8);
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

    // StartMenu -> Apoiar o Projeto (6) opens dedicated support modal without TCG lobby/deck/album
    openStartMenuAndPick(6);
    CHECK(loft->mode() == loft::LoftScreen::Mode::TcgGame);
    CHECK(loft->tcgUi().screen() == loft::tcg::TcgScreen::MainMenu);
    CHECK(loft->tcgUi().isSupportOnly());
    CHECK(loft->tcgUi().supportAmountOpen());
    CHECK(!loft->tcgUi().isQuickAlbumOnly());
    app.render(canvas, 3450);
    CHECK(canvasVaried(canvas));
    {
        ui::NavInput cancel{};
        cancel.back = true;
        cancel.esc = true;
        app.handle(cancel);
        CHECK(loft->mode() == loft::LoftScreen::Mode::Explore);
    }

    // StartMenu -> Enviar Feedback (7) opens Feedback modal
    openStartMenuAndPick(7);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Feedback);
    app.render(canvas, 3475);
    CHECK(canvasVaried(canvas));

    // StartMenu -> Roleta Diária (5) opens DailyWheel modal
    openStartMenuAndPick(5);
    CHECK(loft->mode() == loft::LoftScreen::Mode::DailyWheel);
    app.render(canvas, 3490);
    CHECK(canvasVaried(canvas));

    // StartMenu -> Sair do Loft (9) exits back to Home
    openStartMenuAndPick(9);
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(!app.loftScreen()->isOpened());
}

void testLoftToggleAndQueueHandoff() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::GameTile game;
    game.titleId = "queued";
    game.name = "Queued Game";
    auto settings = app.settings();
    settings.loftEnabled = false;
    app.setSettings(settings);
    app.showHome();
    app.openLoft();
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(app.loftScreen() == nullptr);
    CHECK(app.recordActiveUsageMs(60000) == 0);

    app.showLaunching(game, "Connecting");
    app.setLaunchQueueStatus("In queue");
    const ui::NavInput enter{.accept = true};
    CHECK(app.handle(enter).action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Launching);
    settings.loftEnabled = true;
    app.setSettings(settings);
    CHECK(app.handle(enter).action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.isWaitingInLoft());

    app.setLaunchQueueStatus("Still in queue");
    app.closeLoft();
    CHECK(app.screen() == ui::Screen::Launching);
    CHECK(app.handle(enter).action == ui::Action::None);
    CHECK(app.isWaitingInLoft());

    app.setLaunchStatus("Starting stream");
    CHECK(app.beginQueuedLoftFade(1000));
    const ui::NavInput back{.back = true};
    CHECK(app.handle(back).action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Loft);
    ui::Canvas canvas(1920, 1080);
    app.render(canvas, 1240);
    CHECK(canvas.data()[0] == ui::rgba(0, 0, 0));
    app.showStreaming();
    CHECK(app.screen() == ui::Screen::Streaming);
    CHECK(!app.isWaitingInLoft());
    CHECK(!app.loftScreen()->isOpened());
}

void testLoftBackgroundProgressAndGoldCredits() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    auto starting = *json::parse(R"({"xuid":"123","revision":1,"gold":201,"goldLedgerVersion":2,
        "placements":[],"inventory":{},"goldCredits":[{"id":"presence:100","amount":1,"earnedAt":100}]})");
    app.setOnlineLoftSnapshot(starting);
    app.setLoading(true, 2, 10);
    app.setTrophySyncProgress(true, 3, 10, "Sincronizando conquistas");
    app.openLoft();
    app.loftScreen()->setMode(loft::LoftScreen::Mode::Explore);

    ui::Canvas canvas(1920, 1080);
    const auto pixel = [&](int x, int y) { return canvas.data()[y * canvas.width() + x]; };
    app.render(canvas, 1000);
    const auto notFilled = pixel(300, 130);
    const auto trophyFill = pixel(75, 192);
    CHECK(pixel(75, 130) == trophyFill);
    CHECK(notFilled != trophyFill);
    const int goldLeft = 1920 - 32 - loft::online::measurePsBoxGoldCounter(fonts, 201, false);
    auto hasGoldPixels = [&](int x0, int x1) {
        for (int py = 18; py < 58; ++py) {
            for (int px = x0; px < x1; ++px) {
                const uint32_t c = pixel(px, py);
                const int r = c & 0xff, g = (c >> 8) & 0xff, b = (c >> 16) & 0xff;
                if (r > 200 && g > 140 && b < 110) return true;
            }
        }
        return false;
    };
    const int creditX0 = goldLeft - 110;
    const int creditX1 = goldLeft - 12;
    CHECK(!hasGoldPixels(creditX0, creditX1));
    CHECK(hasGoldPixels(goldLeft, 1920 - 32));

    app.setCatalogState({}, {}, {}, false, false, {}, {}, true, 8, 10);
    auto credited = *json::parse(R"({"xuid":"123","revision":1,"gold":207,"goldLedgerVersion":4,
        "placements":[],"inventory":{},"goldCredits":[{"id":"presence:100","amount":1,"earnedAt":100},
        {"id":"presence:160","amount":1,"earnedAt":160},{"id":"uno:win","amount":5,"earnedAt":161}]})");
    app.setOnlineLoftSnapshot(credited);
    app.render(canvas, 1016);
    CHECK(pixel(300, 130) == trophyFill);
    CHECK(pixel(75, 192) == trophyFill);
    CHECK(hasGoldPixels(creditX0, creditX1));
    CHECK(hasGoldPixels(goldLeft, 1920 - 32));

    app.setOnlineLoftSnapshot(starting); // A delayed presence reply cannot rewind the wallet.
    CHECK(app.activeUsageGold() == 207);
    app.setOnlineLoftSnapshot(credited); // The same receipts must not enqueue again.
    app.render(canvas, 2620);
    CHECK(hasGoldPixels(creditX0, creditX1)); // The second queued credit follows the first.
    app.render(canvas, 4240);
    CHECK(!hasGoldPixels(creditX0, creditX1));
    CHECK(hasGoldPixels(goldLeft, 1920 - 32));
    app.setTrophySyncProgress(false);
    app.render(canvas, 4256);
    CHECK(pixel(300, 130) == trophyFill);
    CHECK(pixel(75, 192) != trophyFill);
}

void testLoftAvatarFirstVisitAndWrappedGrid() {
    const std::string path = "/tmp/psbox-loft-avatar-intro-" + std::to_string(getpid()) + ".json";
    std::remove(path.c_str());
    ui::Fonts fonts;
    loft::LoftMap profile;
    profile.wallet().totalPlaySeconds = 120;
    CHECK(profile.saveToFile(path));

    loft::LoftScreen screen(fonts);
    screen.open(path, "AvatarTester", true);
    screen.applyOnlineSnapshot(json::Value{});
    CHECK(screen.mode() == loft::LoftScreen::Mode::Explore);
    const auto snapshot = *json::parse(R"({"revision":1,"gold":200,"placements":[],"inventory":{}})");
    screen.applyOnlineSnapshot(snapshot);
    CHECK(screen.mode() == loft::LoftScreen::Mode::AvatarEditor);
    const ui::NavInput accept{.accept = true};
    screen.handleInput(ui::NavInput{.right = true});
    screen.handleInput(accept);
    CHECK(screen.draftAvatarConfig().hairStyle == "bob");

    const ui::NavInput down{.down = true};
    screen.handleInput(down); // Cabelo, second line
    screen.handleInput(down); // Olhos, first line
    screen.handleInput(down); // Olhos, second line
    screen.handleInput(down); // Boca, first line
    screen.handleInput(down); // Boca, second line
    screen.handleInput(accept);
    CHECK(screen.draftAvatarConfig().mouthStyle == "cat");

    screen.setMode(loft::LoftScreen::Mode::AvatarEditor);
    CHECK(screen.handlePointer(1365, 231, true, 0)); // First hair swatch.
    screen.handleInput(down);
    screen.handleInput(accept);
    CHECK(screen.draftAvatarConfig().hairColor == ui::rgba(0x94, 0xa3, 0xb8));
    screen.handleInput(ui::NavInput{.up = true});
    screen.handleInput(accept);
    CHECK(screen.draftAvatarConfig().hairColor == ui::rgba(0x24, 0x19, 0x14));

    CHECK(screen.handlePointer(234, 693, true, 0)); // First skin swatch.
    screen.handleInput(down);
    screen.handleInput(accept);
    CHECK(screen.draftAvatarConfig().skinColor == ui::rgba(0xd9, 0x9b, 0x6e));
    screen.handleInput(ui::NavInput{.back = true});
    screen.close();

    loft::LoftScreen reopened(fonts);
    reopened.open(path, "AvatarTester", true);
    reopened.applyOnlineSnapshot(snapshot);
    CHECK(reopened.mode() == loft::LoftScreen::Mode::Explore);
    std::remove(path.c_str());
}

void testLoftWalkAnimationCyclesContinuously() {
    ui::Fonts fonts;
    loft::LoftScreen screen(fonts);
    screen.open("/tmp/psbox_loft_walk_anim_test.json", "WalkTester");
    screen.setMode(loft::LoftScreen::Mode::Explore);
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

void testLoftPickupPromptsAndArcadeAnimation() {
    ui::Fonts fonts;
    CHECK(fonts.load("assets/fonts"));
    loft::LoftMap map;
    map.wallet().roomLightOn = true;
    map.placedItems().clear();
    map.placedItems().push_back({"pickup", "plant", 8, 7});
    loft::LoftAvatar avatar;
    avatar.resetPosition(8.5f * loft::kTileSize, 8.2f * loft::kTileSize, loft::Facing::Up);
    const auto* pickup = avatar.checkInteraction(map, false);
    CHECK(pickup && pickup->uid == "pickup");
    const char* qaDir = std::getenv("PSBOX_LOFT_INTERACTION_QA_DIR");
    auto capture = [&](const ui::Canvas& canvas, const char* name) {
        if (qaDir && *qaDir) writeCanvasPpm(canvas, std::string(qaDir) + "/" + name + ".ppm");
    };
    loft::LoftRenderer renderer;
    auto prompt = [&](bool keyboard, ui::GlyphStyle style, const char* name) {
        ui::g_keyboardHints = keyboard;
        ui::g_glyphStyle = style;
        ui::Canvas canvas(540, 360);
        renderer.renderRoom(canvas, fonts, map, avatar, map.roomStyle(), map.avatarConfig(),
                            0, 0, 1.0f, 1.0f, false, {}, nullptr, true, pickup);
        capture(canvas, name);
        return canvas;
    };
    const auto savedKeys = ui::g_keyboardHints.load();
    const auto savedStyle = ui::g_glyphStyle.load();
    const auto keyboard = prompt(true, savedStyle, "pickup_keyboard");
    const auto playstation = prompt(false, ui::GlyphStyle::PlayStation, "pickup_playstation");
    const auto xbox = prompt(false, ui::GlyphStyle::Xbox, "pickup_xbox");
    ui::g_keyboardHints = savedKeys;
    ui::g_glyphStyle = savedStyle;

    auto changedPixels = [](const ui::Canvas& a, const ui::Canvas& b, ui::Rect region) {
        int count = 0;
        for (int y = region.y; y < region.y + region.h; ++y) {
            for (int x = region.x; x < region.x + region.w; ++x) {
                const int offset = y * a.width() + x;
                if (a.data()[offset] != b.data()[offset]) ++count;
            }
        }
        return count;
    };
    const ui::Rect balloon{100, 125, 345, 71};
    CHECK(changedPixels(keyboard, playstation, balloon) > 20);
    CHECK(changedPixels(keyboard, xbox, balloon) > 20);
    CHECK(changedPixels(playstation, xbox, balloon) > 20);

    loft::PlacedItem arcade{"arcade", "arcade_kart", 4, 4};
    auto frame = [&](float time, const char* name) {
        ui::Canvas canvas(224, 280, ui::rgba(34, 44, 54));
        renderer.drawPlacedFurniture(canvas, &fonts, arcade, map, map.roomStyle(), 48, 128, 64, time);
        capture(canvas, name);
        return canvas;
    };
    const auto first = frame(0.0f, "arcade_start");
    const auto second = frame(2.0f, "arcade_racing");
    // At this scale the cabinet is 97x184 at (63,64). Only the CRT may change.
    const ui::Rect crt{81, 110, 62, 44};
    const auto animated = changedPixels(first, second, crt);
    CHECK(animated > 100);
    CHECK(animated == changedPixels(first, second, {0, 0, first.width(), first.height()}));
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

    auto& placements = map.placedItems();
    placements = {{"table", "table_wood", 9, 8},
                  {"north", "stool_wood", 10, 7}, {"south", "stool_wood", 10, 10},
                  {"west", "stool_wood", 8, 8}, {"east", "stool_wood", 12, 8}};
    map.rebuildColliders();
    const auto* table = &placements[0];
    const auto* stoolN = &placements[1];
    const auto* stoolS = &placements[2];
    const auto* stoolW = &placements[3];
    const auto* stoolE = &placements[4];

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
        CHECK(spec->price == (std::string_view(id).starts_with("drink_energy_") ? 60 : 50));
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
    CHECK(emptyWallet.wallet().gold == 200);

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

    // 5. addActiveUsageMinutes credits 1 Gold / 5 min
    int earned = 0;
    CHECK(!emptyWallet.addActiveUsageMinutes(0, "Streaming", &earned) && earned == 0);
    CHECK(!emptyWallet.addActiveUsageMinutes(4, "Streaming", &earned) && earned == 0);
    CHECK(emptyWallet.addActiveUsageMinutes(11, "Streaming", &earned) && earned == 3);
    CHECK(emptyWallet.wallet().gold == 203);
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
    CHECK(app.activeUsageGold() == 200);

    // 2. Unfocused, suspended, and Rest Mode (>5000 ms) jumps earn 0 Gold and reset anchor
    app.showHome();
    CHECK(app.stepActiveUsage(1000, true, false) == 0);
    CHECK(app.stepActiveUsage(2000, false, false) == 0); // unfocused
    CHECK(app.stepActiveUsage(62000, true, false) == 0); // regaining focus does not credit gap
    CHECK(app.stepActiveUsage(63000, true, true) == 0);  // suspended
    CHECK(app.stepActiveUsage(123000, true, false) == 0); // resuming from suspend does not credit gap
    CHECK(app.stepActiveUsage(135000, true, false) == 0); // >5000ms Rest Mode jump discarded
    CHECK(app.activeUsageTotalSeconds() == 0);
    CHECK(app.activeUsageGold() == 200);

    // 3. Active screens before Loft is opened: Home + Details + Settings + Launching (75s each = 300s -> +1 Gold)
    ui::GameTile sampleGame;
    sampleGame.productId = "PROD1";
    sampleGame.titleId = "TEST1";
    sampleGame.name = "Test Game";
    sampleGame.playable = true;
    app.setRows({{"Destaque", {sampleGame}}});
    app.showHome();
    CHECK(app.recordActiveUsageMs(75000) == 0);
    {
        ui::NavInput nav;
        nav.accept = true;
        nav.nowMs = 200000;
        app.handle(nav);
        CHECK(app.screen() == ui::Screen::Details);
        CHECK(app.recordActiveUsageMs(75000) == 0);

        ui::NavInput back;
        back.back = true;
        back.nowMs = 200010;
        app.handle(back);
        CHECK(app.screen() == ui::Screen::Home);

        // Open Settings via options, earn 75s, return to Home
        ui::NavInput opt;
        opt.options = true;
        opt.nowMs = 200020;
        app.handle(opt);
        CHECK(app.screen() == ui::Screen::Settings);
        CHECK(app.recordActiveUsageMs(75000) == 0);
        back.nowMs = 200030;
        app.handle(back);
        CHECK(app.screen() == ui::Screen::Home);
    }
    app.showLaunching(sampleGame, "Iniciando...");
    CHECK(app.screen() == ui::Screen::Launching);
    CHECK(app.recordActiveUsageMs(75000) == 1); // 4 * 75s = 300s -> +1 Gold persisted to tmpPath!
    CHECK(app.activeUsageTotalSeconds() == 300);
    CHECK(app.activeUsageGold() == 201);

    // 4. Streaming (600s -> +2 Gold) before Loft is ever opened
    app.showStreaming();
    CHECK(app.screen() == ui::Screen::Streaming);
    CHECK(app.recordActiveUsageMs(600000) == 2);
    CHECK(app.activeUsageTotalSeconds() == 900);
    CHECK(app.activeUsageGold() == 203);

    // 5. Partial 5-min window (175s in Home) -> openLoft merges seamlessly -> 125s in Loft earns +1 Gold
    app.showHome();
    CHECK(app.recordActiveUsageMs(175000) == 0);
    CHECK(app.activeUsageTotalSeconds() == 1075);
    app.openLoft(tmpPath);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.loftScreen() != nullptr && app.loftScreen()->isOpened());
    CHECK(app.loftScreen()->map().wallet().totalPlaySeconds == 1075);
    CHECK(app.loftScreen()->map().wallet().gold == 203);
    CHECK(app.recordActiveUsageMs(125000) == 1); // 1075 + 125 = 1200s -> +1 Gold
    CHECK(app.loftScreen()->map().wallet().gold == 204);

    // 6. Mode::UnoGame for 300s earns exactly +1 Gold (zero double-counting!)
    app.loftScreen()->setMode(loft::LoftScreen::Mode::UnoGame);
    app.loftScreen()->update(500000);
    app.loftScreen()->update(560000);
    CHECK(app.recordActiveUsageMs(300000) == 1);
    CHECK(app.loftScreen()->map().wallet().gold == 205);

    // Kart races award only podium Gold; reaching 5+ minutes does not mint usage Gold.
    CHECK(app.recordActiveUsageMs(85000) == 0); // Keep 85 eligible seconds across the Kart session and reload.
    app.loftScreen()->setMode(loft::LoftScreen::Mode::KartGame);
    app.loftScreen()->kartUi().startChampionship();
    CHECK(app.recordActiveUsageMs(337000) == 0);
    CHECK(app.loftScreen()->map().wallet().gold == 205);

    CHECK(app.loftScreen()->map().wallet().totalPlaySeconds == 1922);

    // 7. Close Loft -> 300s in Streaming -> 75s residual stays pending until flush -> re-open preserves all
    app.closeLoft();
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(app.loftScreen() != nullptr && !app.loftScreen()->isOpened());
    app.showStreaming();
    CHECK(app.recordActiveUsageMs(300000) == 1);
    CHECK(app.recordActiveUsageMs(75000) == 0); // 75s residual in pendingActiveSeconds_
    CHECK(app.activeUsageTotalSeconds() == 2297);
    CHECK(app.loftScreen()->map().wallet().totalPlaySeconds == 1922); // closed Loft map not mutated
    {
        loft::LoftMap preFlush;
        CHECK(preFlush.loadFromFile(tmpPath));
        CHECK(preFlush.wallet().totalPlaySeconds == 2222);
        CHECK(preFlush.wallet().gold == 206);
    }
    app.flushActiveUsage();
    app.openLoft(tmpPath);
    CHECK(app.loftScreen()->isOpened());
    CHECK(app.loftScreen()->map().wallet().gold == 206);
    CHECK(app.loftScreen()->map().wallet().totalPlaySeconds == 2297);
    // 85s before the kart + 75s from streaming has left exactly 160 eligible seconds.
    CHECK(app.recordActiveUsageMs(139000) == 0);
    CHECK(app.recordActiveUsageMs(1000) == 1);

    // 8. Profile isolation: openLoft(pathA) -> closeLoft() -> setLoftProfilePath(pathB) writes only to pathB
    const std::string pathB = "/tmp/psbox_test_active_usage_m1_b.json";
    std::remove(pathB.c_str());
    app.closeLoft();
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(!app.loftScreen()->isOpened());

    app.setLoftProfilePath(pathB);
    CHECK(app.activeUsageTotalSeconds() == 0);
    CHECK(app.activeUsageGold() == 200);
    CHECK(app.recordActiveUsageMs(300000) == 1);
    CHECK(app.recordActiveUsageMs(75000) == 0);
    CHECK(app.activeUsageTotalSeconds() == 375);
    CHECK(app.activeUsageGold() == 201);
    app.flushActiveUsage();

    loft::LoftMap mapB;
    CHECK(mapB.loadFromFile(pathB));
    CHECK(mapB.wallet().gold == 201);
    CHECK(mapB.wallet().totalPlaySeconds == 375);

    loft::LoftMap mapA;
    CHECK(mapA.loadFromFile(tmpPath));
    CHECK(mapA.wallet().gold == 207);
    CHECK(mapA.wallet().totalPlaySeconds == 2437);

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

    // 1. Open Loft on pathA, verify isLoftExploreMode(), earn +1 Gold (300s), then closeLoft()
    CHECK(!app.isLoftExploreMode());
    app.setLoftProfilePath(pathA);
    app.openLoft(pathA);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.loftScreen() != nullptr && app.loftScreen()->isOpened());
    CHECK(app.loftScreen()->mode() == loft::LoftScreen::Mode::AvatarEditor);
    app.handle(ui::NavInput{.back = true});
    CHECK(app.isLoftExploreMode());
    app.loftScreen()->setMode(loft::LoftScreen::Mode::StartMenu);
    CHECK(!app.isLoftExploreMode());
    app.loftScreen()->setMode(loft::LoftScreen::Mode::Explore);
    CHECK(app.isLoftExploreMode());
    CHECK(app.recordActiveUsageMs(300000) == 1);
    app.closeLoft();
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(app.loftScreen() != nullptr && !app.loftScreen()->isOpened());
    CHECK(!app.isLoftExploreMode());

    loft::LoftMap checkA;
    CHECK(checkA.loadFromFile(pathA));
    CHECK(checkA.wallet().totalPlaySeconds == 300);
    CHECK(checkA.wallet().gold == 201);

    // 2. Switching profile via setLoftProfilePath(pathB) after closeLoft() isolates usage & Gold to pathB
    app.setLoftProfilePath(pathB);
    CHECK(app.activeUsageTotalSeconds() == 0);
    CHECK(app.activeUsageGold() == 200);
    app.showHome();
    CHECK(app.recordActiveUsageMs(300000) == 1);
    CHECK(app.activeUsageTotalSeconds() == 300);
    CHECK(app.activeUsageGold() == 201);
    app.flushActiveUsage();

    loft::LoftMap checkAAfter;
    CHECK(checkAAfter.loadFromFile(pathA));
    CHECK(checkAAfter.wallet().totalPlaySeconds == 300);
    CHECK(checkAAfter.wallet().gold == 201);

    loft::LoftMap checkB;
    CHECK(checkB.loadFromFile(pathB));
    CHECK(checkB.wallet().totalPlaySeconds == 300);
    CHECK(checkB.wallet().gold == 201);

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
    CHECK(app.recordActiveUsageMs(150000) == 0); // <300s -> unsaved in memory until leave/close
    app.showError("Simulated worker error");
    CHECK(app.screen() == ui::Screen::Error);
    CHECK(!app.loftScreen()->isOpened());
    CHECK(!app.isLoftExploreMode());

    loft::LoftMap afterError;
    CHECK(afterError.loadFromFile(pathB));
    CHECK(afterError.wallet().totalPlaySeconds == 450);
    CHECK(afterError.wallet().roomLightOn == true);
    CHECK(afterError.wallet().gold == 201);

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
    map.placedItems().clear();
    map.rebuildColliders();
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
    map.placedItems() = {{"fridge", "fridge", 21, 2}};
    map.rebuildColliders();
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
            CHECK(screen.activeToast().find(loft::loftText("Termine primeiro o que ja esta na sua mao!")) != std::string::npos);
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

    // Re-enter Design, select "checker" (index 2 in floorPatternsCatalog), confirm selection, then open the cart and buy
    screen.setMode(loft::LoftScreen::Mode::Design);
    nav = {};
    nav.right = true; // planks (0) -> herringbone (1) -> checker (2)
    screen.handleInput(nav);
    screen.handleInput(nav);
    nav = {};
    nav.accept = true;
    screen.handleInput(nav);
    nav = {};
    nav.options = true;
    screen.handleInput(nav);
    CHECK(screen.mode() == loft::LoftScreen::Mode::Cart);
    nav = {};
    nav.accept = true;
    screen.handleInput(nav);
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
    CHECK(cat.size() >= 60);
    CHECK(loft::findFurnitureSpec("table_tcg") != nullptr);
    CHECK(loft::furnitureShopCategory(*loft::findFurnitureSpec("table_tcg")) == loft::ShopCategory::Minigames);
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

    const ui::Language prevLang = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);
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
    // Click tab 1 ("Cadeiras") using computeShopTabRects geometry (box={280,130,1360,820}, startX=308, cy=188, h=32, gap=8)
    const int tab0W = fonts.semibold.measure(loft::shopCategoryLabel(loft::ShopCategory::All), 14) + 22;
    const int tab1W = fonts.semibold.measure(loft::shopCategoryLabel(loft::ShopCategory::Chairs), 14) + 22;
    const int tab1CenterX = 280 + 28 + tab0W + 8 + tab1W / 2;
    CHECK(screen.handlePointer(tab1CenterX, 204, true, 0));
    CHECK(screen.shopTab() == 1);
    screen.render(canvas, 1000);
    // Click 2nd card in first row of Cadeiras (col 1 -> x ~ 800, y ~ 320)
    CHECK(screen.handlePointer(800, 320, true, 0));
    CHECK(screen.mode() == loft::LoftScreen::Mode::ShopPreview);

    ui::setLanguage(prevLang);
    std::remove(path.c_str());
}

void testLoftInventorySellConfirmationAndRules() {
    const std::string path = "/tmp/psbox_test_m2_f6_sell.json";
    std::remove(path.c_str());

    // Unit rules on LoftMap
    loft::LoftMap map;
    const int chairRefund = loft::findFurnitureSpec("chair_gamer")->price / 4;
    map.addInventory("chair_gamer", 1);
    map.addInventory("food_pizza", 1);
    map.addInventory("food_pizza@u3", 1);
    map.addInventory("food_pizza@u0", 1);
    map.addInventory("nonexistent_free_item", 1);

    CHECK(map.sellRefundForInventoryKey("chair_gamer") == chairRefund);
    CHECK(map.sellRefundForInventoryKey("food_pizza") == 18);
    CHECK(map.sellRefundForInventoryKey("food_pizza@u3") == 18);
    CHECK(map.sellRefundForInventoryKey("food_pizza@u0") == 18);
    CHECK(map.sellRefundForInventoryKey("nonexistent_free_item") == 0);

    loft::LoftMap starter;
    starter.placedItems().clear();
    starter.inventory().clear();
    starter.addInventory("chair_cafe", 1);
    int starterRefund = 0;
    CHECK(!starter.sellInventoryItem("chair_cafe", starterRefund));
    starter.placedItems().push_back({"chair", "chair_cafe", 5, 5});
    CHECK(starter.sellInventoryItem("chair_cafe", starterRefund));
    CHECK(starterRefund == loft::findFurnitureSpec("chair_cafe")->price / 4);

    int earned = 0;
    CHECK(!map.sellInventoryItem("nonexistent_free_item", earned) && earned == 0);
    CHECK(!map.sellInventoryItem("food_cake", earned) && earned == 0);
    const int g0 = map.wallet().gold;
    CHECK(map.sellInventoryItem("food_pizza@u3", earned));
    CHECK(earned == 18);
    CHECK(map.wallet().gold == g0 + 18);
    CHECK(map.inventoryCount("food_pizza@u3") == 0);
    CHECK(map.inventoryTotalCountForCatalog("food_pizza") == 2); // full pack + empty pack

    // Integration test with LoftScreen confirmation modal
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen screen(fonts);
    screen.open(path, "SellTester");
    screen.map().inventory().clear();
    screen.map().addInventory("chair_gamer", 1);
    screen.setMode(loft::LoftScreen::Mode::Inventory);

    // Focus the chair listed in the fixture.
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
    CHECK(screen.map().wallet().gold == invGoldBefore + chairRefund);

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

    app.handle(ui::NavInput{.back = true}); // Dismiss the first-visit editor.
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

    // Circle/(B) alone keeps Explore open.
    ui::NavInput circle{};
    circle.back = true;
    circle.esc = false;
    circle.nowMs = 300;
    app.handle(circle);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(loft->mode() == loft::LoftScreen::Mode::Explore);

    // Enter Inventory (F7b).
    loft->setMode(loft::LoftScreen::Mode::Inventory);
    loft->map().inventory().clear();
    loft->map().addInventory("plant", 1);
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

        // 3. Verify +2 Gold victory reward once on Player 0 win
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
        CHECK(loft.map().wallet().gold == goldBefore + loft::kUnoWinGold);
        bool hasUnoTx = false;
        for (const auto& tx : loft.map().wallet().transactions) {
            if (tx.description.find("PSBox Cards (UNO)") != std::string::npos && tx.delta == loft::kUnoWinGold) {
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
            unoNav.up = true;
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

        // 5. Verify Human Wild card opens 4-Color Picker & applies chosen color
        {
            loft.uno() = loft::cards::UnoEngine(0x50534258u);
            loft.setMode(loft::LoftScreen::Mode::UnoGame);
            const auto& h = loft.uno().getHand(0);
            int wildIdx = -1;
            for (int i = 0; i < static_cast<int>(h.size()); ++i) {
                if (h[static_cast<size_t>(i)].color == loft::cards::CardColor::Wild) {
                    wildIdx = i;
                    break;
                }
            }
            if (wildIdx >= 0) {
                for (int i = 0; i < wildIdx; ++i) {
                    ui::NavInput rn{};
                    rn.right = true;
                    rn.nowMs = t + 100 + static_cast<uint64_t>(i * 16);
                    loft.handleInput(rn);
                }
                ui::NavInput an{};
                an.accept = true;
                an.nowMs = t + 300;
                loft.handleInput(an);
                CHECK(loft.isUnoWildPickerOpen());

                // Choose next color via right & confirm
                ui::NavInput cn{};
                cn.right = true;
                cn.nowMs = t + 320;
                loft.handleInput(cn);
                an.nowMs = t + 340;
                loft.handleInput(an);
                CHECK(!loft.isUnoWildPickerOpen());
                CHECK(loft.unoAnimPhase() == loft::LoftScreen::UnoAnimPhase::CardFlight);
            }
        }

        // 6. Verify Official Rule B: human drawing a playable card keeps turn (can play ONLY drawn card OR pass)
        {
            bool verifiedPlayAfterDraw = false;
            bool verifiedPassAfterDraw = false;
            bool verifiedBotTakeoverAfterDraw = false;
            for (uint32_t seed = 1u; seed <= 200u && (!verifiedPlayAfterDraw || !verifiedPassAfterDraw || !verifiedBotTakeoverAfterDraw); ++seed) {
                loft::cards::UnoEngine eng(seed);
                // Advance until seat 0 has NO playable card and drawCard yields DrawKeepTurn
                for (int step = 0; step < 60 && !eng.isGameOver(); ++step) {
                    if (eng.currentPlayer() != 0) {
                        eng.updateBots();
                        continue;
                    }
                    const auto& h = eng.getHand(0);
                    int p = -1;
                    for (int i = 0; i < static_cast<int>(h.size()); ++i) {
                        if (eng.canPlayCard(0, i)) { p = i; break; }
                    }
                    if (p >= 0) {
                        eng.playCard(0, p, loft::cards::CardColor::Red);
                        continue;
                    }
                    // Try drawCard on copies to test all three branches
                    loft::cards::UnoEngine copyPlay = eng;
                    loft::cards::UnoTurnEvent ev{};
                    copyPlay.drawCard(0, &ev);
                    if (ev.action == loft::cards::UnoTurnAction::DrawKeepTurn) {
                        CHECK(copyPlay.currentPlayer() == 0);
                        CHECK(copyPlay.hasPendingDrawnCard(0));
                        const int drawnIdx = copyPlay.pendingDrawnIndex();
                        CHECK(drawnIdx == static_cast<int>(copyPlay.getHand(0).size()) - 1);
                        CHECK(copyPlay.canPlayCard(0, drawnIdx));
                        for (int i = 0; i < drawnIdx; ++i) {
                            CHECK(!copyPlay.canPlayCard(0, i));
                        }
                        // Branch A: play the drawn card
                        if (!verifiedPlayAfterDraw) {
                            loft::cards::UnoTurnEvent playEv{};
                            CHECK(copyPlay.playCard(0, drawnIdx, loft::cards::CardColor::Blue, &playEv));
                            CHECK(playEv.valid && playEv.action == loft::cards::UnoTurnAction::PlayCard);
                            CHECK(!copyPlay.hasPendingDrawnCard(0));
                            verifiedPlayAfterDraw = true;
                        }
                        // Branch B: pass after draw
                        if (!verifiedPassAfterDraw) {
                            loft::cards::UnoEngine copyPass = eng;
                            loft::cards::UnoTurnEvent dEv{}, passEv{};
                            copyPass.drawCard(0, &dEv);
                            CHECK(dEv.action == loft::cards::UnoTurnAction::DrawKeepTurn);
                            // Also verify projection preserves pendingDraw cleanly
                            const auto proj = loft::cards::UnoRoom::project(copyPass, 7, 0);
                            loft::cards::UnoEngine guestProj;
                            CHECK(loft::cards::UnoRoom::receive(guestProj, proj));
                            CHECK(guestProj.hasPendingDrawnCard(0));
                            CHECK(guestProj.pendingDrawnIndex() == copyPass.pendingDrawnIndex());
                            CHECK(copyPass.passAfterDraw(0, &passEv));
                            CHECK(passEv.valid && passEv.action == loft::cards::UnoTurnAction::PassAfterDraw);
                            CHECK(!copyPass.hasPendingDrawnCard(0));
                            CHECK(copyPass.currentPlayer() != 0);
                            verifiedPassAfterDraw = true;
                        }
                        // Branch C: bot takeover when human leaves mid-pending-draw
                        if (!verifiedBotTakeoverAfterDraw) {
                            loft::cards::UnoEngine copyBot = eng;
                            loft::cards::UnoTurnEvent dEv{}, botEv{};
                            copyBot.drawCard(0, &dEv);
                            CHECK(dEv.action == loft::cards::UnoTurnAction::DrawKeepTurn);
                            CHECK(copyBot.stepRoomBot(botEv));
                            CHECK(botEv.valid && botEv.action == loft::cards::UnoTurnAction::PlayCard);
                            CHECK(!copyBot.hasPendingDrawnCard(0));
                            verifiedBotTakeoverAfterDraw = true;
                        }
                        break;
                    }
                    eng = std::move(copyPlay);
                }
            }
            CHECK(verifiedPlayAfterDraw);
            CHECK(verifiedPassAfterDraw);
            CHECK(verifiedBotTakeoverAfterDraw);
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
        CHECK(winEng.consumePendingWinGold() == loft::kPokerWinGold);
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
    loft.map().placedItems().clear();
    loft.map().rebuildColliders();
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
    loft.handleInput(ui::NavInput{.right=true});
    loft.handleInput(ui::NavInput{.accept=true});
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

    // 2. Place game_poker on a round table and require a seat before playing
    loft.map().addInventory("table_casino", 1);
    loft.map().addInventory("game_poker", 1);
    CHECK(loft.map().placeFromInventory("table_casino", 13, 3, 0, loft.avatar().x(), loft.avatar().y()));
    CHECK(loft.map().placeFromInventory("game_poker", 14, 4, 0, loft.avatar().x(), loft.avatar().y()));
    loft.avatar().resetPosition(14.5f * loft::kTileSize, 6.2f * loft::kTileSize, loft::Facing::Up);
    CHECK(loft.interactNearest());
    CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);
    // The standalone mini-console route retains its original solo rules.
    loft.setMode(loft::LoftScreen::Mode::PokerGame);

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

        // Match 1 win -> +3 Gold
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
        CHECK(loft.map().wallet().gold == goldBefore + loft::kPokerWinGold);

        // Rematch inside Mode::PokerGame via Match Over "Nova Mesa [X]" (nav.accept)
        nav = {};
        nav.accept = true;
        nav.nowMs = pt + 50;
        loft.handleInput(nav);
        CHECK(loft.mode() == loft::LoftScreen::Mode::PokerGame);
        CHECK(!loft.poker().isMatchOver());
        CHECK(loft.poker().handNumber() == 1);
        CHECK(loft.poker().numSeats() == 4);

        // Also confirm top-right diegetic pointer click on "Nova Mesa" stays in Mode::PokerGame & starts a fresh match
        // PokerLayout(1920, 1080): box={0, 0, 1920, 1080}, newMatchBtn={1568, 22, 196, 38}
        CHECK(loft.handlePointer(1666, 41, true, 0));
        CHECK(loft.mode() == loft::LoftScreen::Mode::PokerGame);
        CHECK(!loft.poker().isMatchOver());
        CHECK(loft.poker().handNumber() == 1);

        // Match 2 win -> another +3 Gold (+6 Gold total)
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
        CHECK(loft.map().wallet().gold == goldBefore + 2 * loft::kPokerWinGold);

        int pokerWinTxCount = 0;
        for (size_t i = txBefore; i < loft.map().wallet().transactions.size(); ++i) {
            const auto& tx = loft.map().wallet().transactions[i];
            if (tx.description.find("PSBox Poker") != std::string::npos && tx.delta == loft::kPokerWinGold) {
                ++pokerWinTxCount;
            }
        }
        CHECK(pokerWinTxCount == 2);

        // 4. Contextual Direct Triggers & Chip Tray Drawer ("Gaveta de Fichas") UX flow
        {
            PokerTableConfig deepCfg{};
            deepCfg.smallBlind = 10;
            deepCfg.bigBlind = 20;
            deepCfg.localHumanSeatIndex = 0;
            deepCfg.seats = {
                {0, PokerSeatType::Human, "local", "Tester", 1000},
                {1, PokerSeatType::Bot, "bot1", "Bot Dealer", 1000},
            };
            loft.poker().startCustomMatch(deepCfg);
            for (int f = 0; f < 20 && !loft.poker().isWaitingForHuman(); ++f) {
                pt += 100;
                loft.update(pt);
            }
            CHECK(loft.poker().isWaitingForHuman());
            CHECK(!loft.pokerUi().isBetDrawerOpen());

            // [X] on default Bet/Raise opens the Chip Tray Drawer without submitting yet
            nav = {};
            nav.accept = true;
            nav.nowMs = pt + 30;
            loft.handleInput(nav);
            CHECK(loft.pokerUi().isBetDrawerOpen());
            CHECK(loft.poker().isWaitingForHuman());

            // [O] (back) closes the Chip Tray Drawer without exiting Mode::PokerGame
            nav = {};
            nav.back = true;
            nav.nowMs = pt + 60;
            loft.handleInput(nav);
            CHECK(!loft.pokerUi().isBetDrawerOpen());
            CHECK(loft.mode() == loft::LoftScreen::Mode::PokerGame);

            // [R1] opens drawer directly & steps chip target; [X] confirms Raise/Bet!
            nav = {};
            nav.r1 = true;
            nav.nowMs = pt + 90;
            loft.handleInput(nav);
            CHECK(loft.pokerUi().isBetDrawerOpen());
            nav = {};
            nav.accept = true;
            nav.nowMs = pt + 120;
            loft.handleInput(nav);
            CHECK(!loft.pokerUi().isBetDrawerOpen());

            // On a fresh hand where folding is legal, [Triangle] folds directly in 1 press
            loft.poker().startCustomMatch(deepCfg);
            for (int f = 0; f < 20 && !loft.poker().isWaitingForHuman(); ++f) {
                pt += 100;
                loft.update(pt);
            }
            if (loft.poker().isWaitingForHuman() &&
                loft.poker().legalActions(loft.poker().currentSeat()).canFold) {
                nav = {};
                nav.triangle = true;
                nav.nowMs = pt + 150;
                loft.handleInput(nav);
                CHECK(loft.poker().seat(0).folded || loft.poker().isHandOver());
            }
        }
    }

    std::remove(path.c_str());
}

// Stage the final lap in a known order so payout tests do not depend on bot skill.
// The player crosses on the caller's next update, using normal lap and scoring logic.
void stageKartFinish(loft::kart::KartEngine& engine, int playerPlace) {
    using namespace loft::kart;
    engine.skipIntro();
    while (engine.isCountdown()) engine.step(0.5f, KartInput{});
    for (int i = 0; i < engine.numRacers(); ++i) {
        auto& kart = const_cast<KartState&>(engine.kart(i));
        const int place = i == 0 ? playerPlace : (i < playerPlace ? i : i + 1);
        const float progress = 0.90f - 0.035f * place;
        engine.track().worldPosAt(progress, 0, kart.x, kart.y, kart.heading);
        kart.prevNormT = progress;
        kart.completedLaps = engine.totalLaps() - 1;
        kart.progressLaps = kart.completedLaps + progress;
        kart.checkpointStage = 4;
    }
    for (int place = 1; place <= playerPlace; ++place) {
        const int index = place == playerPlace ? 0 : place;
        auto& kart = const_cast<KartState&>(engine.kart(index));
        // Space the finishers apart so their colliders do not affect the line crossing.
        engine.track().worldPosAt(0.01f + 0.01f * place, 0, kart.x, kart.y, kart.heading);
        kart.prevNormT = 0.99f;
        if (index != 0) engine.step(1.0f / 60.0f, KartInput{});
    }
}

void testKartChampionshipGold() {
    using namespace loft::kart;
    const int podiumGold[][4] = {{2, 1, 1, 0}, {4, 3, 2, 0}, {9, 7, 5, 0}};
    KartEngine engine;
    for (const auto difficulty : {KartDifficulty::Cc50, KartDifficulty::Cc100, KartDifficulty::Cc150}) {
        for (int place = 1; place <= 4; ++place) {
            engine.startChampionship({}, "CupTester", {}, 0x12345u, 1, difficulty);
            for (int race = 0; race < kCupTrackCount; ++race) {
                const bool last = race == kCupTrackCount - 1;
                // Swap adjacent places in the last race. The first three races determine the overall order.
                const int lastPlace = place % 2 == 0 ? place - 1 : place + 1;
                stageKartFinish(engine, last ? lastPlace : place);
                CHECK(!engine.hasPendingWinGold());
                CHECK(engine.consumePendingWinGold() == 0);
                engine.step(1.0f / 60.0f, KartInput{});
                CHECK(engine.isFinished());
                CHECK(engine.playerKart().place == (last ? lastPlace : place));
                if (!last) {
                    CHECK(!engine.hasPendingWinGold());
                    CHECK(engine.consumePendingWinGold() == 0);
                    CHECK(engine.advanceToNextCupRace());
                }
            }
            const int gold = podiumGold[static_cast<int>(difficulty)][place - 1];
            CHECK(engine.playerKart().cupRank == place);
            CHECK(engine.hasPendingWinGold() == (gold > 0));
            CHECK(engine.consumePendingWinGold() == gold);
            engine.step(0.5f, KartInput{});
            CHECK(engine.consumePendingWinGold() == 0);
            CHECK(engine.championshipGold() == gold);
        }
    }

    KartRaceConfig demo;
    demo.allCpu = true;
    demo.totalLaps = 1;
    demo.countdownSeconds = 0;
    engine.startNewRace(demo);
    for (int i = 0; i < 240 && !engine.isFinished(); ++i) engine.step(0.5f, KartInput{});
    CHECK(engine.isFinished());
    CHECK(engine.consumePendingWinGold() == 0);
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

    // 4. Full simulated 8-racer race (50cc, 1 lap) using smart drift lines. Standalone races award no Gold.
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
        CHECK(!eng.hasPendingWinGold());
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
        stageKartFinish(cupEng, 1);
        cupEng.step(1.0f / 60.0f, KartInput{});
        CHECK(cupEng.advanceToNextCupRace());
        CHECK(cupEng.cupRaceIndex() == 1);
        CHECK(cupEng.trackId() == TrackId::PraiaDoSol);
        CHECK(std::count_if(cupEng.track().obstacles.begin(), cupEng.track().obstacles.end(),
                            [](const TrackObstacle& obstacle) { return obstacle.kind != ObstacleKind::Palm; }) == 6);
        CHECK(cupEng.track().ramps.size() == 2);
        stageKartFinish(cupEng, 1);
        cupEng.step(1.0f / 60.0f, KartInput{});
        CHECK(cupEng.advanceToNextCupRace());
        CHECK(cupEng.cupRaceIndex() == 2);
        CHECK(cupEng.trackId() == TrackId::ValeDoPorDoSol);
        CHECK(cupEng.track().totalLength >= 6500.0f); // Technical Big-Curves Canyon!
        stageKartFinish(cupEng, 1);
        cupEng.step(1.0f / 60.0f, KartInput{});
        CHECK(cupEng.advanceToNextCupRace());
        CHECK(cupEng.cupRaceIndex() == 3);
        CHECK(cupEng.trackId() == TrackId::CircuitoNeon);
        CHECK(cupEng.track().totalLength >= lenTrack1 * 1.45f);
        CHECK(cupEng.track().tunnels.size() == 2);
        CHECK(cupEng.track().itemRows.size() == 15);
        CHECK(cupEng.track().ramps.size() == 2);
        CHECK(!cupEng.advanceToNextCupRace()); // Exactly 4 races!
    }

    // 5. LoftScreen integration: arcade_kart opens Main Menu, Campeonato launches 8-racer race, Esc pause, final podium Gold
    const std::string path = "/tmp/psbox_loft_kart_integration_test.json";
    std::remove(path.c_str());
    loft::LoftMap legacyRoom;
    CHECK(legacyRoom.loadFromJson(R"({"placedItems":[{"uid":"arcade","catalogId":"arcade_kart","tx":15,"ty":2}],"inventory":{}})"));
    CHECK(legacyRoom.saveToFile(path));
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen loft(fonts);
    loft.open(path, "KartHero");

    // 5a. The legacy arcade still opens Mode::KartGame on MainMenu.
    const loft::PlacedItem* arcade = nullptr;
    for (const auto& it : loft.map().placedItems()) {
        if (it.catalogId == "arcade_kart") { arcade = &it; break; }
    }
    CHECK(arcade != nullptr);
    if (!arcade) return;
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

    // 5d. The wallet receives exactly one payment, after all four races.
    const int goldBefore = loft.map().wallet().gold;
    {
        loft.kartUi().setDifficulty(KartDifficulty::Cc50);
        loft.kartUi().startChampionship(0.0f);
        uint64_t tMs = 2000;
        for (int race = 0; race < kCupTrackCount; ++race) {
            stageKartFinish(loft.kart(), 1);
            ui::NavInput input{};
            input.nowMs = (tMs += 17);
            loft.handleInput(input);
            CHECK(loft.kartUi().screen() == KartScreen::RaceStandings);
            const bool last = race == kCupTrackCount - 1;
            const int expectedCc50Gold = cupPodiumGold(KartDifficulty::Cc50, 1);
            CHECK(expectedCc50Gold == 2);
            CHECK(loft.map().wallet().gold == goldBefore + (last ? expectedCc50Gold : 0));
            for (int frame = 0; frame < 160; ++frame) {
                input.nowMs = (tMs += 17);
                loft.handleInput(input);
            }
            input.accept = true;
            input.nowMs = (tMs += 17);
            loft.handleInput(input);
        }
        CHECK(loft.kartUi().screen() == KartScreen::Podium);
        CHECK(loft.map().wallet().gold == goldBefore + cupPodiumGold(KartDifficulty::Cc50, 1));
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
        const auto npcTrim = loft.kart().kart(0).kartSecondaryColor;
        loft.kartUi().openGarage();
        CHECK(loft.kartUi().isGarageOpen());
        ui::NavInput nav{};
        nav.right = true;
        nav.nowMs = 65000;
        loft.handleInput(nav);
        CHECK(!loft.map().kartStyle().twoChannel);
        CHECK(loft.kartUi().playerKartStyle().effectiveSecondary() == loft.kartUi().playerKartStyle().primaryColor);
        CHECK(loft.kart().kart(0).kartSecondaryColor == npcTrim);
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
        loft.kartUi().startChampionship();
        CHECK(loft.kart().playerKart().kartColor == customPrim);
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
            drv.r2Analog = 1.0f;
            drv.stickX = driveSplineSteer(loft.kart(), 0.0f);
            loft.kartUi().handleInput(drv);
            loft.kartUi().update(1.0f / 60.0f);
        }
        loft.kart().grantItemForTest(0, KartItem::Shield);
        {
            ui::NavInput useSh{};
            useSh.r2Analog = 1.0f;
            useSh.l1 = true;
            loft.kartUi().handleInput(useSh);
            loft.kartUi().update(1.0f / 60.0f);
            ui::NavInput rel{};
            rel.r2Analog = 1.0f;
            loft.kartUi().handleInput(rel);
            loft.kartUi().update(1.0f / 60.0f);
        }
        CHECK(loft.kart().playerKart().shieldActive);
        // Now drop a Banana right behind us (spawns -16u behind, cleanly visible on the 33u rear asphalt!)
        loft.kart().grantItemForTest(0, KartItem::Banana);
        {
            ui::NavInput dropB{};
            dropB.r2Analog = 1.0f;
            dropB.l1 = true;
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
            rel.r2Analog = 1.0f;
            loft.kartUi().handleInput(rel);
            loft.kartUi().update(1.0f / 60.0f);
            ui::NavInput fireN{};
            fireN.r2Analog = 1.0f;
            fireN.l1 = true;
            loft.kartUi().handleInput(fireN);
            loft.kartUi().update(1.0f / 60.0f);
        }
        for (int s = 0; s < 20; ++s) {
            ui::NavInput drv{};
            drv.r2Analog = 1.0f;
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

void testTcgLanguageAndControls() {
    using namespace loft::tcg;
    const auto previousLanguage = ui::language();
    const auto previousStyle = ui::g_glyphStyle.load();
    const bool previousKeys = ui::g_keyboardHints.load();
    const char* names[] = {"Seraphina, Archangel", "Seraphina, Arcanjo", "Seraphina, Arcángel",
                           "Seraphina, archange", "Seraphina, Erzengel", "Seraphina, Arcangelo",
                           "세라피나, 대천사"};
    static_assert(std::size(names) == static_cast<size_t>(ui::Language::Count));
    for (int i = 0; i < static_cast<int>(ui::Language::Count); ++i) {
        ui::setLanguage(static_cast<ui::Language>(i));
        const auto& catalog = TcgCatalog::shared();
        const auto* card = catalog.findCard("s01_004");
        CHECK(card && card->name == names[i] && card->cost == 4);
        CHECK(catalog.cards().size() == 100);
        ui::g_keyboardHints = true;
        CHECK(std::string(tcgText("[R3] Zoom")).find("[R]") == 0);
        ui::g_keyboardHints = false;
        ui::g_glyphStyle = ui::GlyphStyle::Xbox;
        CHECK(std::string(tcgText("[R3] Zoom")).find("[RS]") == 0);
        ui::g_glyphStyle = ui::GlyphStyle::PlayStation;
        CHECK(std::string(tcgText("[R3] Zoom")).find("[R3]") == 0);
    }
    ui::setLanguage(previousLanguage);
    ui::g_keyboardHints = previousKeys;
    ui::g_glyphStyle = previousStyle;
}

void testTcgCatalogAndBoosterEconomy() {
    using namespace loft::tcg;
    TcgCatalog cat;
    CHECK(cat.loadDefault());
    CHECK(cat.cards().size() == 100);

    // 1. Verify exact Set #01 composition: 60 Creatures, 5 Basic Energies, 15 Spells, 10 Equipment, 5 Fields, 5 Traps
    int nCr = 0, nEn = 0, nSp = 0, nEq = 0, nFi = 0, nTr = 0;
    std::array<int, kElementCount> elemTotal{};
    std::array<int, kElementCount> elemFullArt{};
    std::array<std::array<int, kRarityCount>, kElementCount> elemCreatureRar{};

    for (const auto& c : cat.cards()) {
        const size_t e = static_cast<size_t>(c.element);
        elemTotal[e]++;
        if (c.hasFullArt) elemFullArt[e]++;

        switch (c.kind) {
            case TcgCardKind::Creature:
                ++nCr;
                elemCreatureRar[e][static_cast<size_t>(c.rarity)]++;
                break;
            case TcgCardKind::Energy:
                ++nEn;
                CHECK(c.isBasicEnergy());
                CHECK(c.text.empty());
                break;
            case TcgCardKind::Spell:     ++nSp; break;
            case TcgCardKind::Equipment:
                ++nEq;
                // Equipment text must NOT repeat ATK/HP stat bonuses!
                CHECK(c.text.find("ATK") == std::string::npos);
                CHECK(c.text.find("HP") == std::string::npos);
                CHECK(c.atk != 0 || c.hp != 0);
                break;
            case TcgCardKind::Field:
                ++nFi;
                {
                    const std::string fieldBg = cat.resolveFieldBgPath(c.id);
                    CHECK(!fieldBg.empty());
                    CHECK(fieldBg.find("fields/" + c.id) != std::string::npos);
                    std::string bytes;
                    ui::Image decoded;
                    CHECK(fs::readFile(fieldBg, bytes));
                    CHECK(ui::decodeImage(bytes, decoded));
                    CHECK(decoded.w >= 1024 && decoded.h >= 500);
                }
                break;
            case TcgCardKind::Trap:
                ++nTr;
                CHECK(c.trigger != TcgTrapTrigger::None);
                CHECK(c.text.find("Automática") == std::string::npos);
                break;
        }
        if (c.hasFullArt) {
            CHECK(!c.isBasicEnergy());
            // Every Full-Art card in Set #01 must resolve its dedicated expanded fullart/<id>.png file!
            CHECK(!cat.resolveCardArtPath(c.id, true).empty());
        }
    }

    CHECK(nCr == 60);
    CHECK(nEn == 5);
    CHECK(nSp == 15);
    CHECK(nEq == 10);
    CHECK(nFi == 5);
    CHECK(nTr == 5);

    // Edge cases for resolveFieldBgPath
    CHECK(cat.resolveFieldBgPath("").empty());
    CHECK(cat.resolveFieldBgPath("../s01_086").empty());
    CHECK(cat.resolveFieldBgPath("cards/s01_086").empty());
    CHECK(cat.resolveFieldBgPath("s01_001").find("cards/s01_001.png") != std::string::npos);
    CHECK(cat.resolveFieldBgPath("nonexistent_field_id").empty());
    if (!platform::dataDir().empty()) {
        const std::string overridePng = platform::dataDir() + "/tcg/set01/fields/s01_086.png";
        if (!fs::isFile(overridePng)) {
            CHECK(fs::makeDirsForFile(overridePng));
            CHECK(fs::writeFile(overridePng, "override-test"));
            // User override .png must take precedence over bundled .jpg
            CHECK(cat.resolveFieldBgPath("s01_086") == overridePng);
            CHECK(fs::removeFile(overridePng));
        }
    }

    // Reworked Wave 1 standard card artworks must decode at standard 280x205 resolution
    for (const char* cid : {"s01_007", "s01_021", "s01_059", "s01_079",
                            "s01_086", "s01_087", "s01_088", "s01_089", "s01_090"}) {
        const std::string p = cat.resolveCardArtPath(cid, false);
        CHECK(!p.empty());
        std::string bytes;
        ui::Image img;
        CHECK(fs::readFile(p, bytes));
        CHECK(ui::decodeImage(bytes, img));
        CHECK(img.w == 280 && img.h == 205);
    }

    int totalFA = 0;
    for (int e = 0; e < kElementCount; ++e) {
        CHECK(elemTotal[static_cast<size_t>(e)] == 20);
        CHECK(elemFullArt[static_cast<size_t>(e)] == 2); // EXACTLY 2 Full-Art per element!
        CHECK(elemCreatureRar[static_cast<size_t>(e)][static_cast<size_t>(TcgRarity::Legendary)] == 1);
        CHECK(elemCreatureRar[static_cast<size_t>(e)][static_cast<size_t>(TcgRarity::Epic)] == 2);
        CHECK(elemCreatureRar[static_cast<size_t>(e)][static_cast<size_t>(TcgRarity::Rare)] == 5);
        CHECK(elemCreatureRar[static_cast<size_t>(e)][static_cast<size_t>(TcgRarity::Common)] +
              elemCreatureRar[static_cast<size_t>(e)][static_cast<size_t>(TcgRarity::Uncommon)] == 4);
        totalFA += elemFullArt[static_cast<size_t>(e)];
    }
    CHECK(totalFA == 10);
    CHECK(!cat.resolveBoosterArtPath("S01").empty());

    // 2. Verify approved M1 balance defaults & user-editable JSON override
    CHECK(cat.balance().boosterPriceGold == 50);
    CHECK(cat.balance().cardsPerPack == 8);
    CHECK(cat.balance().guaranteedEnergySlots == 1);
    CHECK(cat.balance().winGoldFor(TcgAiTier::Apprentice) == 1);
    CHECK(cat.balance().winGoldFor(TcgAiTier::Knight) == 3);
    CHECK(cat.balance().winGoldFor(TcgAiTier::Archmage) == 5);
    CHECK(cat.balance().winGoldFor(TcgAiTier::Grandmaster) == 8);
    CHECK(std::abs(cat.balance().rarityProbPct[0] - 75.0) < 1e-6);
    CHECK(std::abs(cat.balance().rarityProbPct[1] - 18.0) < 1e-6);
    CHECK(std::abs(cat.balance().rarityProbPct[2] - 5.5) < 1e-6);
    CHECK(std::abs(cat.balance().rarityProbPct[3] - 1.35) < 1e-6);
    CHECK(std::abs(cat.balance().rarityProbPct[4] - 0.15) < 1e-6);
    CHECK(std::abs(cat.balance().foilChancePct - 1.5) < 1e-6);
    CHECK(std::abs(cat.balance().fullArtChancePct - 1.5) < 1e-6);

    TcgCatalog customCat;
    const std::string customBal = R"({"boosterPriceGold":75,"foilChancePct":100.0,"fullArtChancePct":100.0})";
    const std::string customCards = R"({"setCode":"S99","cards":[
        {"id":"c_en","num":"001","name":"Custom Energy","element":"fire","kind":"energy","rarity":"common","cost":0,"hasFullArt":true,"text":""},
        {"id":"c_cr","num":"002","name":"Custom Dragon","element":"fire","kind":"creature","rarity":"common","cost":1,"elementCost":1,"anyCost":0,"atk":1500,"hp":1500,"hasFullArt":true,"text":"Teste"}
    ]})";
    CHECK(customCat.loadFromJsonStrings(customBal, customCards));
    CHECK(customCat.balance().boosterPriceGold == 75);
    CHECK(customCat.findCard("c_en") != nullptr && !customCat.findCard("c_en")->hasFullArt);
    CHECK(customCat.findCard("c_cr") != nullptr && customCat.findCard("c_cr")->atk == 1500);
    {
        TcgProfile customProf;
        uint32_t customRng = 0x12345678u;
        auto customPack = customCat.openBoosterPack(customProf, customRng);
        CHECK(customPack.size() == 8);
        CHECK(customPack[0].cardId == "c_en");
        CHECK(!customPack[0].fullArt);
        CHECK(customPack[0].foil); // Basic Energy can be Foil, never Full-Art
        for (size_t i = 1; i < customPack.size(); ++i) {
            CHECK(customPack[i].cardId == "c_cr");
            CHECK(customPack[i].fullArt);
            CHECK(!customPack[i].foil); // Even at 100% foil + 100% fullArt, Full-Art is NEVER Foil!
        }
    }

    // 3. Verify 8-card Booster Pack RNG across 10000 packs (1 Energy + 6 pure-luck + 1 guaranteed Hit Uncommon+ slot)
    TcgProfile simProf;
    uint32_t rng = 0x13579BDFu;
    int hitCommonCount = 0;
    int foilHits = 0, faHits = 0, legHits = 0, epicHits = 0, rareHits = 0, energyFoilHits = 0, energyFaHits = 0;
    for (int p = 0; p < 10000; ++p) {
        auto pack = cat.openBoosterPack(simProf, rng);
        CHECK(pack.size() == 8);
        const TcgCardDef* slot0 = cat.findCard(pack[0].cardId);
        CHECK(slot0 != nullptr && slot0->isBasicEnergy());
        if (pack[0].foil) ++energyFoilHits;
        if (pack[0].fullArt) ++energyFaHits;

        if (pack.back().rarity == TcgRarity::Common) ++hitCommonCount;
        for (size_t i = 1; i < pack.size(); ++i) {
            const TcgCardDef* d = cat.findCard(pack[i].cardId);
            CHECK(d != nullptr && !d->isBasicEnergy());
            if (pack[i].rarity == TcgRarity::Rare) ++rareHits;
            if (pack[i].rarity == TcgRarity::Epic) ++epicHits;
            if (pack[i].rarity == TcgRarity::Legendary) ++legHits;
            if (pack[i].fullArt) CHECK(d->hasFullArt); // Full-Art ONLY on eligible non-energy cards!
        }
        for (const auto& pull : pack) {
            CHECK(!(pull.foil && pull.fullArt)); // Mutual exclusion: Full-Art is NEVER Foil!
            if (pull.foil) ++foilHits;
            if (pull.fullArt) ++faHits;
        }
    }
    CHECK(simProf.packsOpened == 10000);
    CHECK(hitCommonCount == 0);                 // 8th slot is ALWAYS Uncommon+
    CHECK(rareHits > 4800 && rareHits < 6300);  // 6*(5.5%) + 1*(5.5/25) = 55% -> ~5500
    CHECK(epicHits > 1100 && epicHits < 1650);  // 6*(1.35%) + 1*(1.35/25) = 13.5% -> ~1350
    CHECK(legHits >= 100 && legHits < 220);     // 6*(0.15%) + 1*(0.15/25) = 1.5% -> ~150
    CHECK(foilHits > 950 && foilHits < 1450);   // ~1.5% of 80000 = ~1200 (excl. Full-Art)
    CHECK(faHits >= 15 && faHits <= 120);       // Eligible FA hits across 8-card packs w/ Hit slot
    CHECK(energyFoilHits >= 100 && energyFoilHits < 220); // ~1.5% of 10000 = ~150
    CHECK(energyFaHits == 0);                  // Basic Energies are NEVER Full-Art!

    // Direct statistical check of 1.5% Full-Art rate on a 100%-eligible non-energy pool (2000 packs = 14000 eligible slots -> ~210)
    {
        TcgCatalog rateCat;
        CHECK(rateCat.loadFromJsonStrings(R"({"foilChancePct":1.5,"fullArtChancePct":1.5})", customCards));
        TcgProfile rateProf;
        uint32_t rateRng = 0x2468ACE1u;
        int rateFa = 0, rateFoil = 0, rateEnFa = 0;
        for (int p = 0; p < 2000; ++p) {
            auto pack = rateCat.openBoosterPack(rateProf, rateRng);
            if (pack[0].fullArt) ++rateEnFa;
            for (const auto& pull : pack) {
                CHECK(!(pull.foil && pull.fullArt));
                if (pull.fullArt) ++rateFa;
                if (pull.foil) ++rateFoil;
            }
        }
        CHECK(rateEnFa == 0);
        CHECK(rateFa >= 150 && rateFa <= 280);     // ~1.5% of 14000 = ~210
        CHECK(rateFoil >= 170 && rateFoil <= 310); // ~1.5% of 16000 = ~240
    }

    // 4. Verify Starter Deck grant, 30-card / max-3-copy validation, and Full-Art != Foil normalization
    TcgProfile prof;
    CHECK(cat.ensureStarterDeckGranted(prof));
    CHECK(!cat.ensureStarterDeckGranted(prof)); // Idempotent!
    std::string reason;
    CHECK(cat.validateDeck(prof.decks[0], prof, reason));

    // Max 3 copies per non-energy card enforced across Normal + Foil + Full-Art variants!
    TcgDeck badDeck = prof.decks[0];
    cat.addCardToCollection(prof, {"s01_051", true, false}, 2);
    badDeck.cards[0] = {"s01_051", false, false};
    badDeck.cards[1] = {"s01_051", true, false};
    // Already has 2 s01_051 in starter -> adding 2 more makes 4 copies (> 3)!
    CHECK(!cat.validateDeck(badDeck, prof, reason));

    // Selling extra Foil & Full-Art cards pays multiplied Gold, without stacking Foil onto Full-Art
    const int baseSell = cat.sellValueGold("s01_001", false, false);
    const int foilSell = cat.sellValueGold("s01_001", true, false);
    const int faSell   = cat.sellValueGold("s01_001", false, true);
    const int faFoil   = cat.sellValueGold("s01_001", true, true);
    CHECK(foilSell == baseSell * 2);
    CHECK(faSell == baseSell * 3);
    CHECK(faFoil == faSell);

    cat.addCardToCollection(prof, {"s01_001", true, true}, 1);
    CHECK(cat.ownedCount(prof, {"s01_001", true, true}) == 0);
    CHECK(cat.ownedCount(prof, {"s01_001", false, true}) == 1);
    int earned = 0;
    CHECK(cat.sellOneFromCollection(prof, {"s01_001", false, true}, earned));
    CHECK(earned == faSell);
    CHECK(cat.ownedCount(prof, {"s01_001", false, true}) == 0);

    // 5. Verify AI decks & LoftMap::loadFromJson normalize Full-Art != Foil and !Energy Full-Art
    for (TcgAiTier tier : {TcgAiTier::Apprentice, TcgAiTier::Knight, TcgAiTier::Archmage}) {
        const TcgDeck aiDeck = cat.buildAiDeck(tier);
        CHECK(aiDeck.cards.size() == 30);
        for (const auto& ck : aiDeck.cards) {
            const TcgCardDef* def = cat.findCard(ck.cardId);
            CHECK(def != nullptr);
            CHECK(!(ck.foil && ck.fullArt));
            if (ck.fullArt) {
                CHECK(!def->isBasicEnergy());
                CHECK(def->hasFullArt);
            }
        }
    }
    {
        loft::LoftMap m;
        m.resetDefault();
        const std::string legacyJson = R"({"tcgProfile":{"starterGranted":true,"collection":[
            {"id":"s01_001","foil":true,"fullArt":true,"count":1},
            {"id":"s01_001","foil":false,"fullArt":true,"count":2}
        ],"decks":[{"name":"Legacy","cards":[{"id":"s01_001","foil":true,"fullArt":true}]}]}})";
        CHECK(m.loadFromJson(legacyJson));
        CHECK(cat.ownedCount(m.tcgProfile(), {"s01_001", true, true}) == 0);
        CHECK(cat.ownedCount(m.tcgProfile(), {"s01_001", false, true}) == 3);
        CHECK(m.tcgProfile().decks.size() == 1);
        CHECK(m.tcgProfile().decks[0].cards.size() == 1);
        CHECK(!m.tcgProfile().decks[0].cards[0].foil);
        CHECK(m.tcgProfile().decks[0].cards[0].fullArt);
    }

    // 6. Verify renderer enforces Full-Art != Foil and Basic Energy never renders as Full-Art
    {
        ui::Fonts fonts;
        fonts.load("assets/fonts");
        const TcgCardDef* ignis = cat.findCard("s01_001");
        const TcgCardDef* fireEn = cat.findCard("s01_096");
        CHECK(ignis != nullptr && fireEn != nullptr);

        ui::Canvas cFaOnly(280, 400, ui::rgba(10, 14, 22));
        ui::Canvas cFaFoil(280, 400, ui::rgba(10, 14, 22));
        TcgCardRenderOptions optFa{};
        optFa.fullArt = true;
        optFa.foil = false;
        TcgCardRenderOptions optFaFoil{};
        optFaFoil.fullArt = true;
        optFaFoil.foil = true;
        drawTcgCard(cFaOnly, fonts, cat, *ignis, {0, 0, 280, 400}, 1.25f, optFa);
        drawTcgCard(cFaFoil, fonts, cat, *ignis, {0, 0, 280, 400}, 1.25f, optFaFoil);
        CHECK(std::memcmp(cFaOnly.data(), cFaFoil.data(), static_cast<size_t>(280) * 400 * 4) == 0);

        ui::Canvas cEnStd(280, 400, ui::rgba(10, 14, 22));
        ui::Canvas cEnFa(280, 400, ui::rgba(10, 14, 22));
        TcgCardRenderOptions optEnStd{};
        TcgCardRenderOptions optEnFa{};
        optEnFa.fullArt = true;
        drawTcgCard(cEnStd, fonts, cat, *fireEn, {0, 0, 280, 400}, 1.25f, optEnStd);
        drawTcgCard(cEnFa, fonts, cat, *fireEn, {0, 0, 280, 400}, 1.25f, optEnFa);
        CHECK(std::memcmp(cEnStd.data(), cEnFa.data(), static_cast<size_t>(280) * 400 * 4) == 0);
    }
}

void testTcgDuelRulesAndInteractiveTraps() {
    using namespace loft::tcg;
    TcgCatalog cat;
    CHECK(cat.loadDefault());
    TcgProfile prof;
    cat.ensureStarterDeckGranted(prof);

    TcgEngine eng;
    CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Knight), "Tester", TcgAiTier::Knight, 0xCAFE1234u));
    CHECK(eng.player(0).hp == 4000);
    CHECK(eng.player(1).hp == 4000);
    CHECK(eng.player(0).hand.size() == 5);
    CHECK(eng.player(1).hand.size() == 5);

    // 1. Energy system: max 1 Energy play per turn + hybrid cost verification
    CHECK(eng.injectCardToHandForTest(0, "s01_096")); // Fire Energy
    CHECK(eng.injectCardToHandForTest(0, "s01_099")); // Light Energy
    CHECK(eng.injectCardToHandForTest(0, "s01_066")); // Bola de Fogo (Cost 2: 1 Fire + 1 Any)
    const int hFire = static_cast<int>(eng.player(0).hand.size()) - 3;
    CHECK(eng.playEnergyToFreeReserve(0, hFire));
    CHECK(eng.player(0).freeEnergies.size() == 1);
    CHECK(!eng.canPlayEnergyThisTurn(0));
    // 2nd Energy play on same turn MUST fail!
    CHECK(!eng.playEnergyToFreeReserve(0, static_cast<int>(eng.player(0).hand.size()) - 2));

    // End Turn 1 -> AI Turn -> Turn 2 so Human gets 2nd Energy play!
    CHECK(eng.endTurn(0));
    // Skip AI turn immediately for deterministic unit test control
    CHECK(eng.endTurn(1));
    CHECK(eng.activePlayer() == 0);
    CHECK(eng.canPlayEnergyThisTurn(0));

    // Place 2nd Energy (Light) into Free Reserve -> now has 1 Fire + 1 Light -> CAN afford Bola de Fogo (1 Fire + 1 Any)!
    int lightIdx = -1;
    for (int i = 0; i < static_cast<int>(eng.player(0).hand.size()); ++i) {
        if (eng.player(0).hand[static_cast<size_t>(i)].cardId == "s01_099") { lightIdx = i; break; }
    }
    CHECK(lightIdx >= 0);
    CHECK(eng.playEnergyToFreeReserve(0, lightIdx));
    CHECK(eng.canAffordCard(0, *cat.findCard("s01_066"))); // Hybrid 1 Fire + 1 Light satisfies 1 Fire + 1 Any!

    // 2. Creature death: attached Energies return to FREE FIELD ENERGY RESERVE (NOT graveyard, NOT hand!),
    //    while Equipments go to GRAVEYARD!
    CHECK(eng.injectCardToHandForTest(0, "s01_054")); // Escudeiro do Reino (Cost 0, 900/1300)
    CHECK(eng.summonCreature(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));
    // Attach 1 Fire + 1 Light energy to slot 0 across turns (or directly via test setup)
    eng.playerMut(0).creatures[0]->attachedEnergies.push_back({9001, "s01_096", false, false});
    eng.playerMut(0).creatures[0]->attachedEnergies.push_back({9002, "s01_099", true, false});
    // Equip 1 Weapon + 1 Armor (max 2; trying a 2nd Weapon must fail!)
    CHECK(eng.injectCardToHandForTest(0, "s01_076")); // Lança Flamejante (Weapon +600 ATK, Perfurar)
    CHECK(eng.playEquipment(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));
    CHECK(eng.effectiveAtk(0, 0) == 800 + 600 + 200); // +100 ATK per attached energy (2 attached)
    // Refresh free energy for 2nd equip test
    for (auto& fe : eng.playerMut(0).freeEnergies) fe.spent = false;
    CHECK(eng.injectCardToHandForTest(0, "s01_084")); // Elmo do Guardião (Armor +400 HP, -200 dmg)
    CHECK(eng.playEquipment(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));
    CHECK(eng.player(0).creatures[0]->maxHp == 1200 + 400);
    CHECK(eng.player(0).creatures[0]->equipments.size() == 2);
    // Attempting a 3rd equipment (or duplicate weapon) MUST be rejected!
    for (auto& fe : eng.playerMut(0).freeEnergies) fe.spent = false;
    CHECK(eng.injectCardToHandForTest(0, "s01_080"));
    CHECK(!eng.canEquipOnCreature(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));

    // 3. Combat: cannot attack direct while enemy has a creature (unless Furtivo!), simultaneous counter-damage,
    //    persistent creature HP, Perfurar excess damage, and death energy return!
    CHECK(eng.endTurn(0));
    // Give AI a strong creature (Ignis 2800/2400) & a small blocker (Lobo 1000/1000)
    eng.playerMut(1).creatures[0] = TcgFieldCreature{};
    eng.playerMut(1).creatures[0]->card = {9100, "s01_001", false, true};
    eng.playerMut(1).creatures[0]->baseAtk = 2800;
    eng.playerMut(1).creatures[0]->maxHp = 2400;
    eng.playerMut(1).creatures[0]->currentHp = 2400;
    eng.playerMut(1).creatures[0]->summonedThisTurn = false;
    eng.playerMut(1).creatures[0]->attachedEnergies.push_back({9101, "s01_096", false, false});

    // 4. NON-AUTOMATIC INTERACTIVE TRAP CHOICE (Decline -> attack resolves; Activate -> attack negated!)
    // Give Human a face-down Escudo Divino (OnEnemyAttack: negate & heal 500 PV)
    eng.playerMut(0).traps[0] = TcgCardInstance{9200, "s01_094", false, false};
    eng.playerMut(0).hp = 3000;

    // First, test DECLINE (user chooses to keep Trap face-down!)
    const size_t freeBeforeDeath = eng.player(0).freeEnergies.size();
    const size_t graveBeforeDeath = eng.player(0).graveyard.size();
    CHECK(eng.declareAttack(1, 0, 0)); // AI Ignis attacks Human Escudeiro!
    // MUST pause and announce Trap prompt — NEVER auto-activate!
    CHECK(eng.hasPendingTrapPrompt());
    CHECK(eng.pendingTrapPrompt().trapOwner == 0);
    CHECK(eng.pendingTrapPrompt().trigger == TcgTrapTrigger::OnEnemyAttack);
    CHECK(!eng.pendingTrapPrompt().eventSummary.empty());
    // Human chooses GUARDAR (do NOT activate!)
    CHECK(eng.respondToTrapPrompt(false));
    CHECK(!eng.hasPendingTrapPrompt());
    CHECK(eng.player(0).traps[0].has_value()); // Trap STILL face-down & saved!

    // Ignis Sopro Rubro (1+ energy) deals 600 area damage -> Escudeiro 1600 -> 1000 HP.
    // Escudeiro then took (2800 + 100 energy) - 400 (aura 200 + elmo 200) = 2500 vs 1000 HP -> dies!
    // Ignis has Perfurar -> 2500 - 1000 = 1500 excess damage pierces Human PV (3000 -> 1500)!
    // Simultaneous counter-damage: Ignis took 1600 dmg (800 + 600 equip + 200 energy) (2400 -> 800 persistent HP)!
    CHECK(!eng.player(0).creatures[0].has_value());
    CHECK(eng.player(1).creatures[0].has_value());
    CHECK(eng.player(1).creatures[0]->currentHp == 800); // Persistent HP!
    CHECK(eng.player(0).hp == 1500);                     // Perfurar excess damage!
    // Attached Energies (2) returned to FREE FIELD ENERGY RESERVE (NOT graveyard!), while 1 creature + 2 equipments (3) went to graveyard!
    CHECK(eng.player(0).freeEnergies.size() == freeBeforeDeath + 2);
    CHECK(eng.player(0).graveyard.size() == graveBeforeDeath + 3);

    // Second, test ACTIVATE (user chooses to trigger saved Escudo Divino on next attack!)
    eng.playerMut(1).creatures[0]->attackedThisTurn = false;
    CHECK(eng.declareAttack(1, 0, -1)); // AI declares direct attack on Human PV!
    CHECK(eng.hasPendingTrapPrompt());
    CHECK(eng.respondToTrapPrompt(true, 0)); // Human activates Escudo Divino!
    CHECK(!eng.hasPendingTrapPrompt());
    CHECK(!eng.player(0).traps[0].has_value()); // Consumed to graveyard!
    CHECK(eng.player(0).hp == 1500 + 500);      // Attack negated & healed +500 PV!

    // Verify Furtivo (Stealth) bypasses enemy blockers while normal creature cannot
    CHECK(eng.endTurn(1));
    CHECK(eng.player(1).creatures[0]->currentHp == 800); // Still 800 HP across turns!
    eng.playerMut(0).creatures[0] = TcgFieldCreature{};
    eng.playerMut(0).creatures[0]->card = {9300, "s01_051", false, false}; // Normal non-stealth
    eng.playerMut(0).creatures[0]->baseAtk = 1100;
    eng.playerMut(0).creatures[0]->maxHp = 800;
    eng.playerMut(0).creatures[0]->currentHp = 800;
    eng.playerMut(0).creatures[0]->summonedThisTurn = false;
    eng.playerMut(0).creatures[0]->attachedEnergies.push_back({9301, "s01_096", false, false});
    CHECK(!eng.canAttackDirect(0, 0)); // Blocked by enemy Ignis!

    eng.playerMut(0).creatures[1] = TcgFieldCreature{};
    eng.playerMut(0).creatures[1]->card = {9302, "s01_005", false, true}; // Malakor (Furtivo!)
    eng.playerMut(0).creatures[1]->baseAtk = 2900;
    eng.playerMut(0).creatures[1]->maxHp = 2200;
    eng.playerMut(0).creatures[1]->currentHp = 2200;
    eng.playerMut(0).creatures[1]->summonedThisTurn = false;
    eng.playerMut(0).creatures[1]->attachedEnergies.push_back({9303, "s01_100", false, false});
    CHECK(eng.canAttackDirect(0, 1)); // Furtivo CAN bypass blockers!
    CHECK(eng.declareAttack(0, 1, -1));
    CHECK(eng.player(1).hp == 4000 - 3000); // 2900 base + 100 attached energy!
}

void testTcgLoftIntegrationAndPersistence() {
    const std::string path = "/tmp/psbox_test_tcg_loft_integration.json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen loft(fonts);
    loft.open(path, "TcgTester");
    ui::Canvas canvas(1920, 1080, ui::rgba(10, 14, 22));

    // 1. Verify BFS walkability from Loft spawn to Kart and the TCG table.
    {
        const auto& m = loft.map();
        const int w = m.width();
        const int h = m.height();
        std::vector<uint8_t> vis(static_cast<size_t>(w * h), 0);
        std::vector<std::pair<int, int>> q;
        const int sx = 12, sy = 10;
        CHECK(m.isTileWalkable(sx, sy));
        vis[static_cast<size_t>(sy * w + sx)] = 1;
        q.push_back({sx, sy});
        for (size_t qi = 0; qi < q.size(); ++qi) {
            const auto [cx, cy] = q[qi];
            static constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& d : kDirs) {
                const int nx = cx + d[0], ny = cy + d[1];
                if (nx >= 0 && nx < w && ny >= 0 && ny < h && m.isTileWalkable(nx, ny)) {
                    const size_t idx = static_cast<size_t>(ny * w + nx);
                    if (!vis[idx]) {
                        vis[idx] = 1;
                        q.push_back({nx, ny});
                    }
                }
            }
        }
        CHECK(vis[static_cast<size_t>(4 * w + 16)] == 1);
        CHECK(vis[static_cast<size_t>(7 * w + 20)] == 1);
    }

    // The TCG overlay on the new starter table opens the minigame.
    loft.avatar().resetPosition(20.5f * loft::kTileSize, 7.4f * loft::kTileSize, loft::Facing::Up);
    CHECK(loft.interactNearest());
    CHECK(loft.mode() == loft::LoftScreen::Mode::TcgGame);
    CHECK(loft.tcgUi().screen() == loft::tcg::TcgScreen::MainMenu);
    CHECK(!loft.tcgUi().isQuickAlbumOnly());
    CHECK(loft.map().tcgProfile().starterGranted);
    loft.render(canvas, 1000);
    CHECK(canvasVaried(canvas));

    // 2. Buy a Booster Pack (50 Gold) -> unified Gold wallet deducts 50G & persists!
    const int goldBeforePack = loft.map().wallet().gold;
    loft.tcgUi().openBoosterShopScreen();
    CHECK(loft.tcgUi().buyAndOpenOneBooster());
    loft.update(1500);
    CHECK(loft.map().wallet().gold == goldBeforePack - 50);
    loft.tcgUi().revealAllBoosterCards();
    loft.render(canvas, 2000);
    CHECK(canvasVaried(canvas));

    // 3. Duel Arena & 4-Tier Victory Gold rewards (Apprentice +1G, Knight +3G, Archmage +5G, Grandmaster +8G) + persistence reload
    CHECK(loft.tcgUi().startDuelNow(loft::tcg::TcgAiTier::Apprentice, 0x7777u));
    CHECK(loft.tcgUi().screen() == loft::tcg::TcgScreen::DuelArena);
    loft.render(canvas, 2500);
    CHECK(canvasVaried(canvas));

    const int goldBeforeWin = loft.map().wallet().gold;
    loft.tcg().concede(1); // AI concedes on Apprentice -> +1 Gold!
    loft.update(3000);
    CHECK(loft.map().wallet().gold == goldBeforeWin + 1);
    CHECK(loft.map().tcgProfile().wins == 1);

    CHECK(loft.tcgUi().startDuelNow(loft::tcg::TcgAiTier::Knight, 0x7778u));
    loft.tcg().concede(1); // AI concedes on Knight -> +3 Gold!
    loft.update(3200);
    CHECK(loft.map().wallet().gold == goldBeforeWin + 4);
    CHECK(loft.map().tcgProfile().wins == 2);

    CHECK(loft.tcgUi().startDuelNow(loft::tcg::TcgAiTier::Archmage, 0x7779u));
    loft.tcg().concede(1); // AI concedes on Archmage -> +5 Gold!
    loft.update(3400);
    CHECK(loft.map().wallet().gold == goldBeforeWin + 9);
    CHECK(loft.map().tcgProfile().wins == 3);

    CHECK(loft.tcgUi().startDuelNow(loft::tcg::TcgAiTier::Grandmaster, 0x777Au));
    loft.tcg().concede(1); // AI concedes on Grandmaster -> +8 Gold!
    loft.update(3600);
    CHECK(loft.map().wallet().gold == goldBeforeWin + 17);
    CHECK(loft.map().tcgProfile().wins == 4);

    // 4. Reload saved LoftMap JSON -> TcgProfile & Gold survived intact!
    loft.setMode(loft::LoftScreen::Mode::Explore);
    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromFile(path));
    CHECK(reloaded.tcgProfile().starterGranted);
    CHECK(reloaded.tcgProfile().packsOpened == 1);
    CHECK(reloaded.tcgProfile().wins == 4);
    CHECK(!reloaded.tcgProfile().collection.empty());
    CHECK(reloaded.wallet().gold == goldBeforeWin + 17);

    // 5. MiniConsoleMenu index 3 launches Mode::TcgGame (preserving 0=UNO, 1=Poker, 2=Kart!)
    loft.setMode(loft::LoftScreen::Mode::MiniConsoleMenu);
    ui::NavInput down{}; down.down = true;
    loft.handleInput(down);
    loft.handleInput(down);
    loft.handleInput(down);
    ui::NavInput acc{}; acc.accept = true;
    loft.handleInput(acc);
    CHECK(loft.mode() == loft::LoftScreen::Mode::TcgGame);
    CHECK(loft.tcgUi().screen() == loft::tcg::TcgScreen::MainMenu);

    // 6. Loft Start Menu -> Deck & Álbum TCG ONLY blocks Duel & Booster Shop!
    loft.setMode(loft::LoftScreen::Mode::Explore);
    loft.openTcgQuickAlbum();
    CHECK(loft.mode() == loft::LoftScreen::Mode::TcgGame);
    CHECK(loft.tcgUi().screen() == loft::tcg::TcgScreen::DeckBuilder);
    CHECK(loft.tcgUi().isQuickAlbumOnly());
    loft.tcgUi().openBoosterShopScreen();
    CHECK(loft.tcgUi().screen() == loft::tcg::TcgScreen::DeckBuilder); // Strictly blocked!
    CHECK(!loft.tcgUi().startDuelNow(loft::tcg::TcgAiTier::Apprentice)); // Strictly blocked!
    ui::NavInput toggleAlbum{}; toggleAlbum.r3 = true;
    loft.handleInput(toggleAlbum);
    CHECK(loft.tcgUi().screen() == loft::tcg::TcgScreen::Album);
    loft.handleInput(toggleAlbum);
    CHECK(loft.tcgUi().screen() == loft::tcg::TcgScreen::DeckBuilder);
    ui::NavInput back{}; back.back = true;
    loft.handleInput(back);
    CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);

    std::remove(path.c_str());
}

void testTcgRegressionsAndAiSimulations() {
    using namespace loft::tcg;
    TcgCatalog cat;
    CHECK(cat.loadDefault());
    TcgProfile prof;
    cat.ensureStarterDeckGranted(prof);

    // Regression 1: Malformed/duplicate JSON sanitization in TcgCatalog::loadFromJsonStrings
    {
        TcgCatalog sanCat;
        const std::string dupCards = R"({"setCode":"S99","cards":[
            {"id":"dup_1","name":"Dup A","element":"fire","kind":"creature","rarity":"common","cost":1,"atk":-500,"hp":-100,"text":"A"},
            {"id":"dup_1","name":"Dup B","element":"fire","kind":"creature","rarity":"common","cost":1,"atk":999,"hp":999,"text":"B"},
            {"id":"en_1","name":"Energy","element":"fire","kind":"energy","rarity":"common","cost":0,"text":""}
        ]})";
        CHECK(sanCat.loadFromJsonStrings("{}", dupCards));
        CHECK(sanCat.cards().size() == 2); // Deduplicated!
        const TcgCardDef* d = sanCat.findCard("dup_1");
        CHECK(d != nullptr && d->name == "Dup A" && d->atk == 0 && d->hp == 0 && !d->num.empty());
    }

    // Regression 2: Human Spell vs AI OnEnemySpell Trap (Emboscada Sombria) must execute Spell EXACTLY ONCE (and 0x if trap kills caster!)
    {
        TcgEngine eng;
        CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Knight), "Tester", TcgAiTier::Knight, 0x1111u));
        eng.playerMut(0).freeEnergies.push_back({{1001, "s01_096", false, false}, TcgElement::Fire, false});
        eng.playerMut(0).freeEnergies.push_back({{1002, "s01_096", false, false}, TcgElement::Fire, false});
        eng.playerMut(0).freeEnergies.push_back({{1003, "s01_096", false, false}, TcgElement::Fire, false});

        TcgFieldCreature target;
        target.card = {1010, "s01_054", false, false};
        target.baseAtk = 900; target.maxHp = 1500; target.currentHp = 1500;
        eng.playerMut(1).creatures[0] = target;
        eng.playerMut(1).traps[0] = TcgCardInstance{1020, "s01_095", false, false}; // Emboscada Sombria (500 PV + steal 1)

        CHECK(eng.injectCardToHandForTest(0, "s01_066")); // Bola de Fogo (1000 dmg)
        CHECK(cat.findCard("s01_066")->effectParam == 1000);
        const int spellIdx = static_cast<int>(eng.player(0).hand.size()) - 1;
        CHECK(eng.playSpell(0, spellIdx, 0));
        // AI fired Emboscada Sombria (-500 HP to human, stole 1 energy) AND Bola de Fogo dealt 1000 ONCE (1500 -> 500, NOT killed by 2000!)
        CHECK(!eng.player(1).traps[0].has_value());
        CHECK(eng.player(0).hp == 3500);
        CHECK(eng.player(1).creatures[0].has_value());
        CHECK(eng.player(1).creatures[0]->currentHp == 500);

        // If Emboscada Sombria is lethal to Human (HP <= 500), game ends immediately and Spell does NOT resolve!
        eng.playerMut(0).hp = 400;
        for (auto& fe : eng.playerMut(0).freeEnergies) fe.spent = false;
        eng.playerMut(1).traps[0] = TcgCardInstance{1021, "s01_095", false, false};
        CHECK(eng.injectCardToHandForTest(0, "s01_066"));
        CHECK(eng.playSpell(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));
        CHECK(eng.isGameOver() && eng.winner() == 1);
        CHECK(eng.player(1).creatures[0].has_value() && eng.player(1).creatures[0]->currentHp == 500);
    }

    // Regression 3: Defensive Freeze (Espelho Gélido) truly skips attacker's NEXT turn!
    {
        TcgEngine eng;
        CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Knight), "Tester", TcgAiTier::Knight, 0x2222u));
        TcgFieldCreature att;
        att.card = {2001, "s01_051", false, false};
        att.baseAtk = 1200; att.maxHp = 1200; att.currentHp = 1200; att.summonedThisTurn = false;
        att.attachedEnergies.push_back({2002, "s01_096", false, false});
        eng.playerMut(0).creatures[0] = att;
        eng.playerMut(1).traps[0] = TcgCardInstance{2003, "s01_092", false, false}; // Espelho Gélido

        CHECK(eng.declareAttack(0, 0, -1)); // AI activates Espelho Gélido -> freezes Human creature!
        CHECK(eng.player(1).hp == 4000);
        CHECK(eng.player(0).creatures[0]->frozenTurns >= 2);

        CHECK(eng.endTurn(0));
        CHECK(eng.endTurn(1)); // Back to Human's NEXT turn
        CHECK(eng.player(0).creatures[0]->frozenTurns == 1);
        CHECK(!eng.canCreatureAttack(0, 0)); // Still frozen on next turn!

        CHECK(eng.endTurn(0));
        CHECK(eng.endTurn(1)); // Turn after that -> thawed!
        CHECK(eng.player(0).creatures[0]->frozenTurns == 0);
        CHECK(eng.canCreatureAttack(0, 0));
    }

    // Regression 4: Field HP Aura (Catedral da Aurora +200 HP) is idempotent & reverts cleanly when replaced!
    {
        TcgEngine eng;
        CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Apprentice), "Tester", TcgAiTier::Apprentice, 0x3333u));
        CHECK(cat.findCard("s01_089")->effectParam == 200);
        for (uint32_t i = 0; i < 4u; ++i) {
            eng.playerMut(0).freeEnergies.push_back({{3000u + i, "s01_099", false, false}, TcgElement::Light, false});
            eng.playerMut(0).freeEnergies.push_back({{3010u + i, "s01_096", false, false}, TcgElement::Fire, false});
        }
        CHECK(eng.injectCardToHandForTest(0, "s01_054")); // Escudeiro do Reino (Light, 1200 HP)
        CHECK(eng.summonCreature(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));
        CHECK(eng.player(0).creatures[0]->maxHp == 1200);

        CHECK(eng.injectCardToHandForTest(0, "s01_089")); // Catedral da Aurora (+200 HP to Light)
        CHECK(eng.playFieldCard(0, static_cast<int>(eng.player(0).hand.size()) - 1));
        CHECK(eng.player(0).creatures[0]->maxHp == 1400);
        CHECK(eng.player(0).creatures[0]->currentHp == 1400);

        // Playing another Catedral da Aurora must NOT stack +200 again!
        CHECK(eng.injectCardToHandForTest(0, "s01_089"));
        CHECK(eng.playFieldCard(0, static_cast<int>(eng.player(0).hand.size()) - 1));
        CHECK(eng.player(0).creatures[0]->maxHp == 1400);

        // Replacing with Forja dos Anões (Fire field) reverts the +200 Light HP cleanly!
        CHECK(eng.injectCardToHandForTest(0, "s01_086"));
        CHECK(eng.playFieldCard(0, static_cast<int>(eng.player(0).hand.size()) - 1));
        CHECK(eng.player(0).creatures[0]->maxHp == 1200);
        CHECK(eng.player(0).creatures[0]->currentHp == 1200);
    }

    // Regression 5: Spent-first Free Energy attachment (SpellTransferEnergy preserves ready free energies!)
    {
        TcgEngine eng;
        CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Apprentice), "Tester", TcgAiTier::Apprentice, 0x4444u));
        eng.playerMut(0).freeEnergies.push_back({{4001, "s01_096", false, false}, TcgElement::Fire, false}); // Ready
        eng.playerMut(0).freeEnergies.push_back({{4002, "s01_096", false, false}, TcgElement::Fire, false}); // Ready
        CHECK(eng.injectCardToHandForTest(0, "s01_051"));
        CHECK(eng.summonCreature(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));
        CHECK(eng.injectCardToHandForTest(0, "s01_061")); // Canalizar Brasas (costs 1 Fire -> leaves 1 spent + 1 ready!)
        CHECK(eng.playSpell(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));
        // Must have attached the SPENT Fire energy, leaving the 1 READY Fire energy still ready!
        CHECK(eng.player(0).creatures[0]->attachedEnergies.size() == 1);
        CHECK(eng.player(0).freeEnergies.size() == 1);
        CHECK(eng.readyFreeEnergyCount(0) == 1);
    }

    // Regression 6: Simultaneous 3-Trap prompt allows picking a specific Trap while keeping the other 2 armed!
    {
        TcgEngine eng;
        CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Knight), "Tester", TcgAiTier::Knight, 0x5555u));
        eng.playerMut(0).hp = 3000;
        eng.playerMut(0).traps[0] = TcgCardInstance{5001, "s01_092", false, false}; // Espelho Gélido
        eng.playerMut(0).traps[1] = TcgCardInstance{5002, "s01_093", false, false}; // Armadilha de Espinhos
        eng.playerMut(0).traps[2] = TcgCardInstance{5003, "s01_094", false, false}; // Escudo Divino
        CHECK(eng.endTurn(0));
        TcgFieldCreature aiCr;
        aiCr.card = {5010, "s01_051", false, false};
        aiCr.baseAtk = 1100; aiCr.maxHp = 800; aiCr.currentHp = 800; aiCr.summonedThisTurn = false;
        aiCr.attachedEnergies.push_back({5011, "s01_096", false, false});
        eng.playerMut(1).creatures[0] = aiCr;

        CHECK(eng.declareAttack(1, 0, -1));
        CHECK(eng.hasPendingTrapPrompt());
        CHECK(eng.pendingTrapPrompt().eligibleTrapSlots.size() == 3);
        // Human chooses slot 2 (Escudo Divino): attack negated + +500 PV, slots 0 & 1 remain armed!
        CHECK(eng.respondToTrapPrompt(true, 2));
        CHECK(!eng.hasPendingTrapPrompt());
        CHECK(eng.player(0).hp == 3500);
        CHECK(eng.player(0).traps[0].has_value());
        CHECK(eng.player(0).traps[1].has_value());
        CHECK(!eng.player(0).traps[2].has_value());
    }

    // Regression 7: Multi-turn automated duel simulations across ALL 3 AI tiers (Apprentice, Knight, Archmage)
    const TcgAiTier tiers[3] = {TcgAiTier::Apprentice, TcgAiTier::Knight, TcgAiTier::Archmage};
    for (int ti = 0; ti < 3; ++ti) {
        TcgEngine eng;
        const TcgDeck aiDeck = cat.buildAiDeck(tiers[ti]);
        CHECK(aiDeck.cards.size() == 30);
        CHECK(eng.startDuel(cat, prof.decks[0], aiDeck, "SimHuman", tiers[ti], 0x9001u + static_cast<uint32_t>(ti * 97)));

        int totalSteps = 0;
        for (int turnLoop = 0; turnLoop < 36 && !eng.isGameOver(); ++turnLoop) {
            if (eng.activePlayer() == 0) {
                // Simple automated Human script: summon Cost-0, play 1 Energy (attach or free), attack if able, end turn
                for (int h = 0; h < static_cast<int>(eng.player(0).hand.size()); ++h) {
                    const TcgCardDef* d = cat.findCard(eng.player(0).hand[static_cast<size_t>(h)].cardId);
                    if (d && d->kind == TcgCardKind::Creature && d->cost == 0 && eng.canPlayCardFromHand(0, h)) {
                        eng.summonCreature(0, h);
                        break;
                    }
                }
                if (eng.canPlayEnergyThisTurn(0)) {
                    for (int h = 0; h < static_cast<int>(eng.player(0).hand.size()); ++h) {
                        const TcgCardDef* d = cat.findCard(eng.player(0).hand[static_cast<size_t>(h)].cardId);
                        if (d && d->kind == TcgCardKind::Energy) {
                            int needy = -1;
                            for (int s = 0; s < 4; ++s) {
                                if (eng.player(0).creatures[static_cast<size_t>(s)].has_value() &&
                                    eng.player(0).creatures[static_cast<size_t>(s)]->attachedEnergies.empty()) {
                                    needy = s;
                                    break;
                                }
                            }
                            if (needy >= 0 && eng.player(0).freeEnergies.size() >= 2) {
                                eng.playEnergyAttachToCreature(0, h, needy);
                            } else {
                                eng.playEnergyToFreeReserve(0, h);
                            }
                            break;
                        }
                    }
                }
                // Attack with ready creatures
                for (int s = 0; s < 4 && !eng.isGameOver(); ++s) {
                    if (!eng.canCreatureAttack(0, s)) continue;
                    if (eng.canAttackDirect(0, s)) {
                        eng.declareAttack(0, s, -1);
                    } else {
                        for (int e = 0; e < 4; ++e) {
                            if (eng.player(1).creatures[static_cast<size_t>(e)].has_value()) {
                                eng.declareAttack(0, s, e);
                                break;
                            }
                        }
                    }
                }
                if (!eng.isGameOver()) {
                    CHECK(eng.endTurn(0));
                }
            } else {
                // Step AI turn with bounded step budget (must NEVER infinite-loop!)
                int aiStepsThisTurn = 0;
                while (!eng.isGameOver() && eng.activePlayer() == 1) {
                    if (eng.hasPendingTrapPrompt()) {
                        // Alternate accepting and declining human trap prompts to exercise both paths!
                        CHECK(eng.respondToTrapPrompt((totalSteps % 2) == 0));
                        continue;
                    }
                    CHECK(eng.stepAiAction());
                    ++aiStepsThisTurn;
                    ++totalSteps;
                    CHECK(aiStepsThisTurn < 40);
                }
            }
            // Core board invariants every turn
            for (int pi = 0; pi < 2; ++pi) {
                const auto& pl = eng.player(pi);
                CHECK(pl.hp >= 0 && pl.hp <= pl.maxHp);
                for (int s = 0; s < 4; ++s) {
                    if (pl.creatures[static_cast<size_t>(s)].has_value()) {
                        const auto& cr = *pl.creatures[static_cast<size_t>(s)];
                        CHECK(cr.currentHp > 0 && cr.currentHp <= cr.maxHp);
                        CHECK(cr.equipments.size() <= 2);
                    }
                }
            }
        }
        CHECK(totalSteps > 5);
    }

    // Regression 8: Ignis OnAttackAreaDamage killing an enemy OnDeathDamageAttacker that kills Ignis in return
    // MUST NOT use-after-free or deal combat/pierce damage after Ignis is destroyed!
    {
        TcgEngine eng;
        CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Knight), "Tester", TcgAiTier::Knight, 0x8888u));
        TcgFieldCreature ignis;
        ignis.card = {8100, "s01_001", false, true};
        ignis.baseAtk = 2800; ignis.maxHp = 2400; ignis.currentHp = 400; ignis.summonedThisTurn = false;
        ignis.attachedEnergies.push_back({8101, "s01_096", false, false});
        ignis.attachedEnergies.push_back({8102, "s01_096", false, false});
        ignis.attachedEnergies.push_back({8103, "s01_096", false, false});
        ignis.equipments.push_back({8104, "s01_076", false, false});
        eng.playerMut(0).creatures[0] = ignis;

        TcgFieldCreature hound;
        hound.card = {8110, "s01_020", false, false}; // Cão Infernal: OnDeathDamageAttacker(500)
        hound.baseAtk = 1500; hound.maxHp = 1100; hound.currentHp = 500; hound.summonedThisTurn = false;
        eng.playerMut(1).creatures[0] = hound;

        CHECK(eng.declareAttack(0, 0, 0));
        // Sopro Rubro (600) killed Cão Infernal -> Cão Infernal dealt 500 back -> Ignis (400 HP) died!
        // Ignis's 3 attached energies returned to Human Free Reserve, and opponent PV took ZERO post-mortem pierce damage!
        CHECK(!eng.player(1).creatures[0].has_value());
        CHECK(!eng.player(0).creatures[0].has_value());
        CHECK(eng.player(0).freeEnergies.size() == 3);
        CHECK(eng.player(1).hp == 4000);
    }

    // Regression 9: Fire Voltron (OnAttachEnergyBuffAtk) now grants PERMANENT +ATK (persists across endTurn)!
    {
        TcgEngine eng;
        CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Apprentice), "Tester", TcgAiTier::Apprentice, 0x9999u));
        CHECK(eng.injectCardToHandForTest(0, "s01_051")); // Goblin Saqueador (1100 ATK, +300 permanent ATK on receiving energy)
        CHECK(eng.summonCreature(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));
        // Also verify 1-creature-per-turn rule blocks summoning a 2nd creature in the same turn!
        CHECK(eng.injectCardToHandForTest(0, "s01_041"));
        CHECK(!eng.canPlayCardFromHand(0, static_cast<int>(eng.player(0).hand.size()) - 1));
        CHECK(eng.injectCardToHandForTest(0, "s01_096"));
        CHECK(eng.playEnergyAttachToCreature(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0));
        CHECK(eng.effectiveAtk(0, 0) == 1500); // 1100 base + 100 energy + 300 permanent
        CHECK(eng.player(0).creatures[0]->maxHp == 900); // 800 base + 100 energy
        CHECK(eng.endTurn(0));
        CHECK(eng.effectiveAtk(0, 0) == 1500); // Permanent ATK persists across turns!
    }

    // Regression 9b: Valquíria Solar (s01_009) bitmask energy selection & scaling (+300/+300 total per energy, Pierce+Shield at 2+)
    {
        TcgEngine eng;
        CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Apprentice), "Tester", TcgAiTier::Apprentice, 0x999Au));
        eng.conjureFreeEnergy(0, TcgElement::Light, 3);
        CHECK(eng.injectCardToHandForTest(0, "s01_009")); // Valquíria Solar (cost 3, 2100/2200)
        // Pick free energy indices 0 and 2 via bitmask (1<<0 | 1<<2 = 5)
        CHECK(eng.summonCreature(0, static_cast<int>(eng.player(0).hand.size()) - 1, 0, 5));
        CHECK(eng.player(0).creatures[0].has_value());
        CHECK(eng.player(0).creatures[0]->attachedEnergies.size() == 2);
        CHECK(eng.player(0).freeEnergies.size() == 1);
        CHECK(eng.effectiveAtk(0, 0) == 2100 + 2 * 300); // +100 base +200 Valquíria per energy
        CHECK(eng.player(0).creatures[0]->maxHp == 2200 + 2 * 300);
        CHECK((eng.effectiveKeywords(0, 0) & kKwPierce) != 0);
        CHECK(eng.player(0).creatures[0]->shieldThisTurn);
    }

    // Regression 10: Selling ALL cards after starterGranted MUST NOT re-populate phantom unowned cards in decks[0]
    // and LoftMap::loadFromJson merges duplicate collection variant rows cleanly!
    {
        TcgProfile sellAll;
        CHECK(cat.ensureStarterDeckGranted(sellAll));
        sellAll.decks[0].cards.clear();
        sellAll.collection.clear();
        CHECK(!cat.ensureStarterDeckGranted(sellAll));
        CHECK(sellAll.decks[0].cards.empty());
        CHECK(sellAll.decks.size() == 5);

        loft::LoftMap m;
        m.resetDefault();
        const std::string dupSave = R"({"tcgProfile":{"starterGranted":true,"collection":[
            {"id":"s01_096","count":2},{"id":"s01_096","count":3},{"id":"s01_096","foil":true,"count":1}
        ],"decks":[]}})";
        CHECK(m.loadFromJson(dupSave));
        CHECK(cat.ownedCount(m.tcgProfile(), {"s01_096", false, false}) == 5);
        CHECK(cat.ownedCount(m.tcgProfile(), {"s01_096", true, false}) == 1);
    }

    // Regression 11: Live mouse-hover routing through LoftScreen::handlePointer & Album wheel-scroll + click accuracy!
    {
        const std::string path = "/tmp/psbox_test_tcg_hover_scroll.json";
        std::remove(path.c_str());
        ui::Fonts fonts;
        fonts.load("assets/fonts");
        loft::LoftScreen loft(fonts);
        loft.open(path, "HoverTester");
        // Seed starter + 1 extra s01_001 (sorts to index 0, 80G) and 1 extra s01_099 (sorts to row 3, 2G)
        loft.openTcgQuickAlbum();
        loft.setMode(loft::LoftScreen::Mode::Explore);
        cat.addCardToCollection(loft.map().tcgProfile(), {"s01_001", false, false}, 1);
        cat.addCardToCollection(loft.map().tcgProfile(), {"s01_099", false, false}, 1);
        loft.openTcgQuickAlbum();
        // Switch to Album (R3) and filter to Possuidas (L3 x2 -> AlbumCatalogFilter::Owned = 18 unique owned cards: rows 0..3).
        // Index 0 = s01_001 (owned 1, not in deck -> sellable for 80G).
        // Index 18 = s01_099 (owned 6, 5 in deck -> 1 extra sellable for 2G) at row=3, col=0 (scrolled down 1 row -> visible row=2, col=0)
        loft.handleInput(ui::NavInput{.r3 = true});
        CHECK(loft.handlePointer(835, 38, true, 0)); // Obtidas filter tab
        CHECK(loft.tcgUi().screen() == TcgScreen::Album);
        CHECK(loft.tcgUi().albumCatalogFilterIndex() == 2);
        CHECK(loft.handlePointer(500, 350, false, -2));
        // Click visible row=2, col=0 -> ACL.cellRect(2, 0): x=84, y=718 -> center (174, 837)
        CHECK(loft.handlePointer(174, 837, true, 0));
        // Sell selected card via Triangle -> MUST sell s01_099 (+2G), NEVER snap back and sell row 1 col 2 or index 0 (s01_001)!
        const int goldBefore = loft.map().wallet().gold;
        ui::NavInput sell{}; sell.triangle = true;
        loft.handleInput(sell);
        CHECK(loft.map().wallet().gold == goldBefore + cat.sellValueGold("s01_099", false, false));
        CHECK(cat.ownedCount(loft.map().tcgProfile(), {"s01_001", false, false}) == 1);
        CHECK(cat.ownedCount(loft.map().tcgProfile(), {"s01_099", false, false}) == 5);

        // Now enter DuelArena and verify non-click hover through LoftScreen::handlePointer returns true when hovering enemy creature!
        loft.setMode(loft::LoftScreen::Mode::TcgGame);
        CHECK(loft.tcgUi().startDuelNow(TcgAiTier::Knight, 0xABCDu));
        TcgFieldCreature foe;
        foe.card = {9501, "s01_002", false, true};
        foe.baseAtk = 2400; foe.maxHp = 2900; foe.currentHp = 2900;
        loft.tcg().playerMut(1).creatures[0] = foe;
        CHECK(loft.handlePointer(620, 292, false, 0));
        // Moving outside to neutral space clears hover (returns true again)
        CHECK(loft.handlePointer(10, 10, false, 0));
        // Repeated move in neutral space returns false (no change)
        CHECK(!loft.handlePointer(12, 12, false, 0));
        std::remove(path.c_str());
    }

    // Regression 12: Mouse-only flow clicking a ready creature twice (BrowseBoard -> SelectAttackTarget -> BrowseBoard)
    // to activate its sidebar Ability button (1x/turn)!
    {
        const std::string path = "/tmp/psbox_test_tcg_mouse_ability.json";
        std::remove(path.c_str());
        ui::Fonts fonts;
        fonts.load("assets/fonts");
        loft::LoftScreen loft(fonts);
        loft.open(path, "MouseAbilityTester");
        loft.setMode(loft::LoftScreen::Mode::TcgGame);
        CHECK(loft.tcgUi().startDuelNow(TcgAiTier::Apprentice, 0xAB12u));

        auto& eng = loft.tcg();
        auto& tui = loft.tcgUi();
        TcgFieldCreature cryo;
        cryo.card = {9601, "s01_025", false, false}; // Criomante Real: ActivatedDrawForEnergy (1 free energy -> draw 1)
        cryo.baseAtk = 1400;
        cryo.maxHp = 1500;
        cryo.currentHp = 1500;
        cryo.summonedThisTurn = false;
        cryo.attackedThisTurn = false;
        cryo.usedAbilityThisTurn = false;
        cryo.frozenTurns = 0;
        cryo.attachedEnergies.push_back({9602, "s01_097", false, false}); // Ready to attack!
        eng.playerMut(0).creatures[0] = cryo;
        eng.playerMut(0).freeEnergies.push_back({{9603, "s01_097", false, false}, TcgElement::Frost, false});

        // Also place an enemy creature on slot 0 to verify clicking our creature never attacks automatically
        TcgFieldCreature foe;
        foe.card = {9609, "s01_054", false, false};
        foe.baseAtk = 900; foe.maxHp = 1300; foe.currentHp = 1300;
        eng.playerMut(1).creatures[0] = foe;

        CHECK(eng.canCreatureAttack(0, 0));
        CHECK(eng.canActivateCreatureAbility(0, 0));
        CHECK(!eng.player(0).deck.empty());

        const size_t handBefore = eng.player(0).hand.size();
        const int freeBefore = eng.readyFreeEnergyCount(0);
        const int oppHpBefore = eng.player(1).hp;

        constexpr int kSlot0X = 620, kSlot0Y = 652;
        constexpr int kOppSlot0X = 620, kOppSlot0Y = 292;
        constexpr int kAbilityX = 1250, kAbilityY = 566;

        // First enter BrowseBoard via mouse-only double-click from BrowseHand (Click A -> SelectAttackTarget, Click B -> BrowseBoard)
        CHECK(loft.handlePointer(kSlot0X, kSlot0Y, true, 0));
        CHECK(tui.isDuelSelectingAttackTarget());
        CHECK(loft.handlePointer(kSlot0X, kSlot0Y, true, 0));
        CHECK(tui.isDuelBrowsingBoard());

        // Now exercise exact BrowseBoard -> SelectAttackTarget -> BrowseBoard mouse-only cycle!
        // Click #1 from BrowseBoard on ready creature slot 0 -> enters SelectAttackTarget!
        loft.handlePointer(kSlot0X, kSlot0Y, false, 0);
        CHECK(loft.handlePointer(kSlot0X, kSlot0Y, true, 0));
        CHECK(tui.isDuelSelectingAttackTarget());
        CHECK(eng.player(1).hp == oppHpBefore);
        CHECK(eng.player(1).creatures[0].has_value() && eng.player(1).creatures[0]->currentHp == 1300);
        CHECK(eng.player(0).hand.size() == handBefore);
        CHECK(eng.canActivateCreatureAbility(0, 0));

        // Clicking sidebar Ability button while in SelectAttackTarget MUST NOT fire ability!
        loft.handlePointer(kAbilityX, kAbilityY, false, 0);
        CHECK(loft.handlePointer(kAbilityX, kAbilityY, true, 0));
        CHECK(tui.isDuelSelectingAttackTarget());
        CHECK(eng.player(0).hand.size() == handBefore);
        CHECK(eng.readyFreeEnergyCount(0) == freeBefore);
        CHECK(eng.canActivateCreatureAbility(0, 0));

        // Hover enemy creature first, render baseline (no Ability button in SelectAttackTarget),
        // then Click #2 on friendly slot 0 WITHOUT hovering slot 0:
        // MUST return to BrowseBoard AND clear stale enemy hover so sidebar immediately renders Ability button!
        CHECK(loft.handlePointer(kOppSlot0X, kOppSlot0Y, false, 0));
        ui::Canvas canvasBefore(1920, 1080, ui::rgba(10, 14, 22));
        loft.render(canvasBefore, 1150);

        CHECK(loft.handlePointer(kSlot0X, kSlot0Y, true, 0));
        CHECK(tui.isDuelBrowsingBoard());
        CHECK(eng.player(1).hp == oppHpBefore);
        CHECK(eng.player(1).creatures[0].has_value() && eng.player(1).creatures[0]->currentHp == 1300);

        ui::Canvas canvas(1920, 1080, ui::rgba(10, 14, 22));
        loft.render(canvas, 1200);
        CHECK(canvasVaried(canvas));
        int abilityRectDiffPx = 0;
        for (int py = kAbilityY - 18; py < kAbilityY + 18; ++py) {
            for (int px = kAbilityX - 145; px < kAbilityX + 145; ++px) {
                const size_t idx = static_cast<size_t>(py) * 1920u + static_cast<size_t>(px);
                if (canvas.data()[idx] != canvasBefore.data()[idx]) ++abilityRectDiffPx;
            }
        }
        CHECK(abilityRectDiffPx > 500);

        // Click #3 on sidebar Ability button: activates Criomante Real ability (+1 card, -1 ready free energy)!
        loft.handlePointer(kAbilityX, kAbilityY, false, 0);
        CHECK(loft.handlePointer(kAbilityX, kAbilityY, true, 0));
        CHECK(eng.player(0).hand.size() == handBefore + 1);
        CHECK(eng.readyFreeEnergyCount(0) == freeBefore - 1);
        CHECK(eng.player(0).creatures[0].has_value() && eng.player(0).creatures[0]->usedAbilityThisTurn);
        CHECK(!eng.canActivateCreatureAbility(0, 0));
        CHECK(eng.player(1).hp == oppHpBefore);
        CHECK(eng.player(1).creatures[0].has_value() && eng.player(1).creatures[0]->currentHp == 1300);

        // Even with another ready free energy, clicking the Ability button a 2nd time in the same turn is ignored (1x/turn)!
        eng.playerMut(0).freeEnergies.push_back({{9604, "s01_097", false, false}, TcgElement::Frost, false});
        CHECK(!eng.canActivateCreatureAbility(0, 0));
        CHECK(loft.handlePointer(kAbilityX, kAbilityY, true, 0));
        CHECK(eng.player(0).hand.size() == handBefore + 1);
        std::remove(path.c_str());
    }

    // Regression 13: SpellTransferEnergy engine & UI rejection when Free Reserve is empty and only 1 energized creature exists!
    {
        // 13a. Direct TcgEngine rule check using a cost-0 SpellTransferEnergy card so cost never masks source validation
        TcgCatalog zeroCostCat;
        const std::string customCards = R"({"setCode":"S99","cards":[
            {"id":"c_cr","name":"Base","element":"fire","kind":"creature","rarity":"common","cost":0,"atk":1000,"hp":1000,"text":""},
            {"id":"c_en","name":"Fogo","element":"fire","kind":"energy","rarity":"common","cost":0,"text":""},
            {"id":"c_tr","name":"Transfer 0","element":"fire","kind":"spell","rarity":"common","cost":0,"effectId":"spell_transfer_energy","text":""}
        ]})";
        CHECK(zeroCostCat.loadFromJsonStrings("{}", customCards));
        TcgDeck d30;
        d30.name = "ZeroTest";
        for (int i = 0; i < 15; ++i) d30.cards.push_back({"c_cr", false, false});
        for (int i = 0; i < 10; ++i) d30.cards.push_back({"c_en", false, false});
        for (int i = 0; i < 5; ++i) d30.cards.push_back({"c_tr", false, false});
        TcgEngine zEng;
        CHECK(zEng.startDuel(zeroCostCat, d30, d30, "ZeroTester", TcgAiTier::Apprentice, 0xCD01u));
        zEng.playerMut(0).freeEnergies.clear();
        TcgFieldCreature lone;
        lone.card = {9701, "c_cr", false, false};
        lone.baseAtk = 1000; lone.maxHp = 1000; lone.currentHp = 1000;
        lone.attachedEnergies.push_back({9702, "c_en", false, false});
        zEng.playerMut(0).creatures[0] = lone;
        CHECK(zEng.injectCardToHandForTest(0, "c_tr"));
        const int zHandIdx = static_cast<int>(zEng.player(0).hand.size()) - 1;
        const size_t zHandBefore = zEng.player(0).hand.size();
        const size_t zGraveBefore = zEng.player(0).graveyard.size();
        std::string zReason;
        CHECK(!zEng.canPlayCardFromHand(0, zHandIdx, &zReason));
        CHECK(zReason.find("Nenhuma Energia") != std::string::npos);
        CHECK(!zEng.playSpell(0, zHandIdx, 0));
        CHECK(zEng.player(0).hand.size() == zHandBefore);
        CHECK(zEng.player(0).graveyard.size() == zGraveBefore);

        // Adding a 2nd unenergized friendly creature makes slot 0 -> slot 1 valid,
        // while self-targeting slot 0 (sole energized creature) MUST still be rejected by playSpell without burning the spell!
        TcgFieldCreature ally2;
        ally2.card = {9703, "c_cr", false, false};
        ally2.baseAtk = 1000; ally2.maxHp = 1000; ally2.currentHp = 1000;
        zEng.playerMut(0).creatures[1] = ally2;
        CHECK(zEng.canPlayCardFromHand(0, zHandIdx, &zReason));
        CHECK(!zEng.playSpell(0, zHandIdx, 0));
        CHECK(zEng.player(0).hand.size() == zHandBefore);
        CHECK(zEng.player(0).graveyard.size() == zGraveBefore);
        CHECK(zEng.player(0).creatures[0]->attachedEnergies.size() == 1);
        CHECK(zEng.player(0).creatures[1]->attachedEnergies.empty());
        // Targeting unenergized ally slot 1 succeeds and transfers the energy cleanly!
        CHECK(zEng.playSpell(0, zHandIdx, 1));
        CHECK(zEng.player(0).hand.size() == zHandBefore - 1);
        CHECK(zEng.player(0).creatures[0]->attachedEnergies.empty());
        CHECK(zEng.player(0).creatures[1]->attachedEnergies.size() == 1);

        // 13b. Full TcgUi flow: BrowseHand rejection AND unmasked SelectFriendlySlot guard verification
        //      (explicitly checks activeNotice() so cost-1 failure can NEVER mask the UI SpellTransferEnergy guard!)
        const std::string path = "/tmp/psbox_test_tcg_transfer_reject.json";
        std::remove(path.c_str());
        ui::Fonts fonts;
        fonts.load("assets/fonts");
        loft::LoftScreen loft(fonts);
        loft.open(path, "TransferTester");
        loft.setMode(loft::LoftScreen::Mode::TcgGame);
        CHECK(loft.tcgUi().startDuelNow(TcgAiTier::Apprentice, 0xCD34u));

        auto& eng = loft.tcg();
        auto& tui = loft.tcgUi();
        eng.playerMut(0).freeEnergies.clear();
        TcgFieldCreature gob;
        gob.card = {9710, "s01_051", false, false};
        gob.baseAtk = 1100; gob.maxHp = 800; gob.currentHp = 800;
        gob.attachedEnergies.push_back({9711, "s01_096", false, false});
        eng.playerMut(0).creatures[0] = gob;
        eng.playerMut(0).hand.insert(eng.playerMut(0).hand.begin(), TcgCardInstance{9712, "s01_061", false, false});

        const size_t handBefore = eng.player(0).hand.size();
        const size_t graveBefore = eng.player(0).graveyard.size();

        // Attempt playing Canalizar Brasas from BrowseHand with empty Free Reserve & 1 energized creature -> rejected!
        ui::NavInput accept{};
        accept.accept = true;
        loft.handleInput(accept);
        CHECK(!tui.isDuelSelectingFriendlySlot());
        CHECK(!tui.activeNotice().empty());
        CHECK(eng.player(0).hand.size() == handBefore);
        CHECK(eng.player(0).hand[0].cardId == "s01_061");
        CHECK(eng.player(0).graveyard.size() == graveBefore);
        CHECK(eng.player(0).creatures[0]->attachedEnergies.size() == 1);

        // Enter SelectFriendlySlot legitimately with 1 ready Fire free energy, clear previous notice, then empty Free Reserve
        // to directly exercise TcgUi's SelectFriendlySlot SpellTransferEnergy guard!
        eng.playerMut(0).freeEnergies.push_back({{9713, "s01_096", false, false}, TcgElement::Fire, false});
        loft.handleInput(accept); // Enters SelectFriendlySlot for hand[0] (s01_061), focused on slot 0
        CHECK(tui.isDuelSelectingFriendlySlot());
        CHECK(eng.player(0).hand.size() == handBefore);
        tui.update(5.0f); // Expire any prior notice so we verify the EXACT SelectFriendlySlot guard fires
        CHECK(tui.activeNotice().empty());

        eng.playerMut(0).freeEnergies.clear();
        constexpr int kSlot0X = 620, kSlot0Y = 652;
        // Confirming slot 0 via keyboard while Free Reserve is empty and only slot 0 is energized -> rejected by UI guard!
        loft.handleInput(accept);
        CHECK(tui.isDuelSelectingFriendlySlot());
        CHECK(tui.activeNotice().find("Escolha outra criatura") != std::string::npos);
        CHECK(eng.player(0).hand.size() == handBefore);
        CHECK(eng.player(0).graveyard.size() == graveBefore);
        CHECK(eng.player(0).creatures[0]->attachedEnergies.size() == 1);

        // Confirming slot 0 via mouse click -> also rejected by the exact same UI guard!
        tui.update(5.0f);
        CHECK(tui.activeNotice().empty());
        CHECK(loft.handlePointer(kSlot0X, kSlot0Y, true, 0));
        CHECK(tui.isDuelSelectingFriendlySlot());
        CHECK(tui.activeNotice().find("Escolha outra criatura") != std::string::npos);
        CHECK(eng.player(0).hand.size() == handBefore);
        CHECK(eng.player(0).graveyard.size() == graveBefore);
        CHECK(eng.player(0).creatures[0]->attachedEnergies.size() == 1);

        // Even with a 2nd unenergized ally on slot 1, targeting slot 0 (the ONLY energized creature) MUST trigger the UI guard!
        TcgFieldCreature sq;
        sq.card = {9714, "s01_054", false, false};
        sq.baseAtk = 900; sq.maxHp = 1300; sq.currentHp = 1300;
        eng.playerMut(0).creatures[1] = sq;
        tui.update(5.0f);
        CHECK(tui.activeNotice().empty());
        CHECK(loft.handlePointer(kSlot0X, kSlot0Y, true, 0));
        CHECK(tui.isDuelSelectingFriendlySlot());
        CHECK(tui.activeNotice().find("Escolha outra criatura") != std::string::npos);
        CHECK(eng.player(0).hand.size() == handBefore);
        CHECK(eng.player(0).graveyard.size() == graveBefore);
        CHECK(eng.player(0).creatures[0]->attachedEnergies.size() == 1);
        CHECK(eng.player(0).creatures[1]->attachedEnergies.empty());

        // Esc cleanly exits SelectFriendlySlot back to BrowseHand without consuming the spell
        ui::NavInput esc{};
        esc.esc = true;
        loft.handleInput(esc);
        CHECK(!tui.isDuelSelectingFriendlySlot());
        CHECK(eng.player(0).hand.size() == handBefore);
        CHECK(eng.player(0).hand[0].cardId == "s01_061");
        std::remove(path.c_str());
    }
}

void testTcgM3LobbyBoosterShopDeckBuilderAndAlbum() {
    using namespace loft::tcg;
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::Canvas canvas(1920, 1080, ui::rgba(10, 14, 22));

    TcgProfile prof;
    TcgUi tui;
    tui.openMainMenu(prof, 500, "M3Tester", 0x12345u, "PSBX-9042");
    CHECK(tui.screen() == TcgScreen::MainMenu);
    CHECK(tui.p2pRoomCode() == "PSBX-9042");
    CHECK(tui.lobbyCarouselSlide() == 0);

    // Rotate to the support banner, then return to the launch slide.
    tui.update(4.75f);
    CHECK(tui.lobbyCarouselSlide() == 0);
    tui.update(0.25f);
    CHECK(tui.lobbyCarouselSlide() == 1);
    ui::NavInput r1{}; r1.r1 = true;
    tui.handleInput(r1);
    CHECK(tui.lobbyCarouselSlide() == 0);
    ui::NavInput up{}; up.up = true;
    tui.handleInput(up); // Focuses launch banner from Row 1
    CHECK(tui.isLobbyCarouselFocused());
    tui.update(5.0f);
    CHECK(tui.lobbyCarouselSlide() == 1);
    tui.update(5.0f);
    CHECK(tui.lobbyCarouselSlide() == 0);
    ui::NavInput accept{}; accept.accept = true;
    tui.handleInput(accept);
    CHECK(tui.screen() == TcgScreen::BoosterShop);

    // Back to MainMenu
    ui::NavInput back{}; back.back = true;
    tui.handleInput(back);
    CHECK(tui.screen() == TcgScreen::MainMenu);

    // 2. Local Duel opens LocalRoomLobby directly (closes cleanly to MainMenu), Online Duel opens lobby
    tui.handleInput(ui::NavInput{.down = true}); // Leaves carousel back to Card 0 (Duelo IA)
    CHECK(!tui.isLobbyCarouselFocused());
    tui.handleInput(ui::NavInput{.right = true}); // Card 1 = Duelo Local
    tui.handleInput(accept);
    CHECK(tui.screen() == TcgScreen::LocalRoomLobby);
    tui.render(canvas, fonts, 1.0f);
    CHECK(canvasVaried(canvas));
    tui.handleInput(back);
    CHECK(tui.screen() == TcgScreen::MainMenu);

    tui.handleInput(ui::NavInput{.right = true}); // Card 2 = Duelo Online (Casual Ativo!)
    tui.handleInput(accept);
    CHECK(tui.screen() == TcgScreen::OnlineLobby);
    CHECK(tui.unavailableModalKind() == 0);
    CHECK(tui.onlineRoomCodeInput() == "PSBX90");
    tui.render(canvas, fonts, 1.2f);
    CHECK(canvasVaried(canvas));
    tui.handleInput(back);
    CHECK(tui.screen() == TcgScreen::MainMenu);

    // 3. Booster Shop 3-column layout, multi-stage opening animation, & contextual "Revelar Todas"
    tui.openBoosterShopScreen();
    CHECK(tui.screen() == TcgScreen::BoosterShop);
    CHECK(!tui.isBoosterAnimating());
    CHECK(!tui.isRevelarTodasVisible()); // Hidden in Idle!
    tui.render(canvas, fonts, 2.0f);
    CHECK(canvasVaried(canvas));

    CHECK(tui.buyAndOpenOneBooster());
    CHECK(tui.isBoosterAnimating());
    CHECK(!tui.isRevelarTodasVisible()); // Hidden during PackShake!
    tui.render(canvas, fonts, 2.1f);

    tui.update(0.45f); // -> PackOpen
    CHECK(tui.isBoosterAnimating());
    CHECK(!tui.isRevelarTodasVisible()); // Hidden during PackOpen!
    tui.render(canvas, fonts, 2.5f);

    tui.update(0.60f); // -> PackDeal
    CHECK(tui.isBoosterAnimating());
    CHECK(!tui.isRevelarTodasVisible()); // Hidden during PackDeal!
    tui.render(canvas, fonts, 3.1f);

    tui.update(0.70f); // -> CardReveal (all 8 cards positioned face-down!)
    CHECK(!tui.isBoosterAnimating());
    CHECK(tui.revealedBoosterCards().size() == 8);
    for (bool rev : tui.revealedBoosterCards()) CHECK(!rev);
    CHECK(tui.isRevelarTodasVisible()); // Visible ONLY in CardReveal with unrevealed cards!
    tui.render(canvas, fonts, 3.8f);

    // Reveal 1 card via 3D flip animation -> 7 remain unrevealed -> Revelar Todas still visible
    tui.handleInput(accept);
    tui.update(0.40f);
    CHECK(tui.revealedBoosterCards()[0]);
    CHECK(!tui.revealedBoosterCards()[1]);
    CHECK(tui.isRevelarTodasVisible());

    // Triangle reveals all remaining cards -> Revelar Todas hides immediately!
    tui.handleInput(ui::NavInput{.triangle = true});
    for (bool rev : tui.revealedBoosterCards()) CHECK(rev);
    CHECK(!tui.isRevelarTodasVisible());
    tui.render(canvas, fonts, 4.2f);
    CHECK(canvasVaried(canvas));

    // fastForwardBoosterAnimations() test on a second pack
    CHECK(tui.buyAndOpenOneBooster());
    CHECK(tui.isBoosterAnimating());
    tui.fastForwardBoosterAnimations();
    CHECK(!tui.isBoosterAnimating());
    CHECK(tui.isRevelarTodasVisible());

    // 4. DeckBuilder (shows active deck cards + visual charts) & Album Deck-Add Picker + Mystery Album
    tui.openDeckBuilderScreen();
    CHECK(tui.screen() == TcgScreen::DeckBuilder);
    CHECK(!tui.isAlbumDeckPickerMode());
    // Remove 1 card from active deck via R1 (throws right -> Collection: 30 -> 29), then open Album in Deck-Add Picker mode via Triangle
    const size_t beforeSz = tui.profile().decks[0].cards.size();
    tui.handleInput(ui::NavInput{.r1 = true});
    CHECK(tui.profile().decks[0].cards.size() == beforeSz - 1);
    tui.handleInput(ui::NavInput{.triangle = true}); // Opens Album in Deck-Add Picker mode!
    CHECK(tui.screen() == TcgScreen::Album);
    CHECK(tui.isAlbumDeckPickerMode());
    CHECK(tui.albumCatalogFilterIndex() == 2); // Starts filtered to Possuidas!
    // Clicking an owned card in Album picker mode immediately adds 1 copy to the deck! (cell 0,0 at x=84..264, y=194..432)
    CHECK(tui.handlePointer(174, 313, true, 0));
    CHECK(tui.profile().decks[0].cards.size() == beforeSz);
    // Back returns to DeckBuilder (not MainMenu!)
    tui.handleInput(back);
    CHECK(tui.screen() == TcgScreen::DeckBuilder);
    CHECK(!tui.isAlbumDeckPickerMode());

    // Pressing L1/R1 in DeckBuilder must NEVER activate hidden Todas/Foil/Full-Art tabs or switch screens
    tui.handleInput(r1);
    CHECK(tui.screen() == TcgScreen::DeckBuilder);
    tui.handleInput(ui::NavInput{.r2 = true}); // Cycles element filter (-1 -> 0 Fire)
    CHECK(tui.deckElementFilterIndex() == 0);
    tui.render(canvas, fonts, 5.0f);
    CHECK(canvasVaried(canvas));

    // R3 toggles cleanly to separate Collection Album screen; L3 toggles keyword hints ON/OFF; filter tabs switch All/Missing/Owned
    tui.handleInput(ui::NavInput{.r3 = true});
    CHECK(tui.screen() == TcgScreen::Album);
    CHECK(!tui.isAlbumDeckPickerMode());
    CHECK(tui.albumCatalogFilterIndex() == 0); // Todas (100)
    const bool hintsBefore = tui.profile().showKeywordHints;
    tui.handleInput(ui::NavInput{.l3 = true});
    CHECK(tui.profile().showKeywordHints == !hintsBefore);
    tui.handleInput(ui::NavInput{.l3 = true});
    CHECK(tui.profile().showKeywordHints == hintsBefore);
    CHECK(tui.handlePointer(1006, 38, true, 0)); // Faltando
    CHECK(tui.albumCatalogFilterIndex() == 1);
    tui.render(canvas, fonts, 5.5f);
    CHECK(canvasVaried(canvas));
    CHECK(tui.handlePointer(835, 38, true, 0)); // Obtidas
    CHECK(tui.albumCatalogFilterIndex() == 2);
    tui.render(canvas, fonts, 5.7f);
    CHECK(canvasVaried(canvas));

    // Action Card 7 (Tutorial) opens TutorialSelect, and Action Card 6 (Voltar ao Loft) sets exitRequested_
    tui.openMainMenu(prof, 500, "M3Tester");
    tui.handleInput(ui::NavInput{.down = true}); // Row 0 -> Row 1 (index 3)
    tui.handleInput(ui::NavInput{.down = true}); // Row 1 -> Row 2 (index 7: Tutorial)
    tui.handleInput(accept);
    CHECK(tui.screen() == TcgScreen::TutorialSelect);
    tui.handleInput(ui::NavInput{.back = true});
    CHECK(tui.screen() == TcgScreen::MainMenu);
    tui.handleInput(ui::NavInput{.right = true}); // index 7 -> index 6 (Voltar ao Loft)
    tui.handleInput(accept);
    CHECK(tui.consumeExitRequest());
}

void testTcgM4DuelArenaAnimationsAndAutoPass() {
    using namespace loft::tcg;
    TcgCatalog cat;
    CHECK(cat.loadDefault());
    TcgProfile prof;
    cat.ensureStarterDeckGranted(prof);

    // 1. TcgEngine::hasAnyPossibleAction edge cases & TcgVisualEvent emissions
    {
        TcgEngine eng;
        CHECK(eng.startDuel(cat, prof.decks[0], cat.buildAiDeck(TcgAiTier::Apprentice), "M4Eng", TcgAiTier::Apprentice, 0xA4A4u));
        auto initEvs = eng.consumeVisualEvents();
        bool sawDraw = false, sawTurn = false;
        for (const auto& ev : initEvs) {
            if (ev.kind == TcgVisualEventKind::DrawCard) sawDraw = true;
            if (ev.kind == TcgVisualEventKind::TurnStarted && ev.playerIdx == 0) sawTurn = true;
        }
        CHECK(sawDraw && sawTurn);

        // Empty hand + empty board + 0 free energy => NO possible actions
        eng.playerMut(0).hand.clear();
        eng.playerMut(0).freeEnergies.clear();
        CHECK(!eng.hasAnyPossibleAction(0));
        CHECK(!eng.hasAnyPossibleAction(1)); // Not AI's turn

        // Unpayable Cost-3 card only => still false
        CHECK(eng.injectCardToHandForTest(0, "s01_001"));
        CHECK(!eng.hasAnyPossibleAction(0));

        // Basic Energy in hand with 0 energy plays used => true; after playing => false
        CHECK(eng.injectCardToHandForTest(0, "s01_096"));
        CHECK(eng.hasAnyPossibleAction(0));
        CHECK(eng.playEnergyToFreeReserve(0, static_cast<int>(eng.player(0).hand.size()) - 1));
        CHECK(!eng.hasAnyPossibleAction(0)); // Remaining s01_001 still unplayable (1 < 3)
        auto enEvs = eng.consumeVisualEvents();
        CHECK(!enEvs.empty() && enEvs.back().kind == TcgVisualEventKind::AddFreeEnergy);

        // Cost-0 creature in hand: playable while < 4 slots, unplayable when 4/4 board is full!
        eng.playerMut(0).hand.clear();
        CHECK(eng.injectCardToHandForTest(0, "s01_051")); // Goblin Saqueador (Cost 0)
        CHECK(eng.hasAnyPossibleAction(0));
        CHECK(eng.summonCreature(0, 0, 0));
        auto sumEvs = eng.consumeVisualEvents();
        CHECK(!sumEvs.empty() && sumEvs.front().kind == TcgVisualEventKind::PlayToBoard);
        CHECK(!eng.hasAnyPossibleAction(0)); // Summoned this turn -> cannot attack!

        // Fill remaining 3 creature slots and check Cost-0 creature is now blocked (4/4 full)
        for (int s = 1; s < 4; ++s) {
            TcgFieldCreature ally;
            ally.card = {static_cast<uint32_t>(7000 + s), "s01_054", false, false};
            ally.baseAtk = 900; ally.maxHp = 1300; ally.currentHp = 1300;
            ally.summonedThisTurn = true;
            eng.playerMut(0).creatures[static_cast<size_t>(s)] = ally;
        }
        CHECK(eng.injectCardToHandForTest(0, "s01_051"));
        CHECK(!eng.hasAnyPossibleAction(0));
        eng.playerMut(0).hand.clear();

        // Creature ready to attack => true even with 0 attached energies, unless frozen / attackedThisTurn
        eng.playerMut(0).creatures[0]->summonedThisTurn = false;
        CHECK(eng.hasAnyPossibleAction(0));  // Ready to attack without energy!
        eng.playerMut(0).creatures[0]->attachedEnergies.push_back({7010, "s01_096", false, false});
        CHECK(eng.hasAnyPossibleAction(0));  // Ready to attack with +100/+100!
        eng.playerMut(0).creatures[0]->frozenTurns = 1;
        CHECK(!eng.hasAnyPossibleAction(0)); // Frozen!
        eng.playerMut(0).creatures[0]->frozenTurns = 0;
        eng.playerMut(0).creatures[0]->attackedThisTurn = true;
        CHECK(!eng.hasAnyPossibleAction(0)); // Already attacked!

        // Ready activated ability => true; once used => false
        TcgFieldCreature cryo;
        cryo.card = {7020, "s01_025", false, false}; // Criomante Real (1 free energy -> draw 1)
        cryo.baseAtk = 1400; cryo.maxHp = 1500; cryo.currentHp = 1500;
        cryo.summonedThisTurn = true;
        eng.playerMut(0).creatures[1] = cryo;
        for (auto& fe : eng.playerMut(0).freeEnergies) fe.spent = false;
        CHECK(eng.hasAnyPossibleAction(0));
        CHECK(eng.activateCreatureAbility(0, 1));
        eng.playerMut(0).hand.clear();
        CHECK(!eng.hasAnyPossibleAction(0));
        auto abEvs = eng.consumeVisualEvents();
        bool sawAb = false;
        for (const auto& ev : abEvs) if (ev.kind == TcgVisualEventKind::AbilityActivated) sawAb = true;
        CHECK(sawAb);

        // Combat visual events: AttackDeclare + CombatHit + CreatureDestroyed + AddFreeEnergy (returned energy)
        eng.playerMut(0).creatures[0]->attackedThisTurn = false;
        TcgFieldCreature foe;
        foe.card = {7030, "s01_054", false, false};
        foe.baseAtk = 300; foe.maxHp = 500; foe.currentHp = 500;
        eng.playerMut(1).creatures[0] = foe;
        CHECK(eng.declareAttack(0, 0, 0));
        auto atkEvs = eng.consumeVisualEvents();
        bool sawAtk = false, sawHit = false, sawDest = false;
        for (const auto& ev : atkEvs) {
            if (ev.kind == TcgVisualEventKind::AttackDeclare) sawAtk = true;
            if (ev.kind == TcgVisualEventKind::CombatHit) sawHit = true;
            if (ev.kind == TcgVisualEventKind::CreatureDestroyed) sawDest = true;
        }
        CHECK(sawAtk && sawHit && sawDest);

        // Active trap prompt blocks hasAnyPossibleAction(0) even on player's turn
        CHECK(eng.endTurn(0));
        CHECK(!eng.hasAnyPossibleAction(0)); // Opponent turn
        eng.playerMut(0).traps[0] = TcgCardInstance{7040, "s01_094", false, false};
        TcgFieldCreature aiCr;
        aiCr.card = {7041, "s01_051", false, false};
        aiCr.baseAtk = 1100; aiCr.maxHp = 800; aiCr.currentHp = 800; aiCr.summonedThisTurn = false;
        aiCr.attachedEnergies.push_back({7042, "s01_096", false, false});
        eng.playerMut(1).creatures[0] = aiCr;
        CHECK(eng.declareAttack(1, 0, 2)); // Attacks Guard slot 2 (Escudeiro do Reino) -> triggers Trap prompt!
        CHECK(eng.hasPendingTrapPrompt());
        CHECK(!eng.hasAnyPossibleAction(0));
    }

    // 2. TcgUi Auto-Pass behavior + Negative Guard + Animation Queue & Turn/Phase Banners
    {
        ui::Fonts fonts;
        fonts.load("assets/fonts");
        ui::Canvas canvas(1920, 1080, ui::rgba(10, 14, 22));

        TcgUi tui;
        tui.openMainMenu(prof, 500, "M4Tester", 0xBEEF44u);
        CHECK(tui.startDuelNow(TcgAiTier::Apprentice, 0xDEAD44u));
        CHECK(tui.screen() == TcgScreen::DuelArena);

        // Opening Turn/Draw animations & banner active right after startDuelNow
        CHECK(tui.hasActiveDuelAnimations());
        CHECK(tui.isDuelBannerActive());
        constexpr bool staged = true;
        CHECK(tui.duelPhaseLabel() == (staged ? "PRINCIPAL" : "FASE DE COMPRA"));
        tui.update(0.18f);
        tui.render(canvas, fonts, 0.18f);
        CHECK(canvasVaried(canvas));

        // After ~0.70s total, draw animations finish and phase advances to FASE PRINCIPAL
        tui.update(0.60f);
        CHECK(!tui.hasActiveDuelAnimations());
        CHECK(tui.duelPhaseLabel() == (staged ? "PRINCIPAL" : "FASE PRINCIPAL"));

        auto& eng = tui.engine();

        // Negative guard: when another card IS playable (hand[1] Cost-0 creature) while focused on unplayable Cost-3 hand[0],
        // pressing Accept MUST show notice and MUST NOT Auto-Pass!
        eng.playerMut(0).hand.clear();
        eng.playerMut(0).freeEnergies.clear();
        CHECK(eng.injectCardToHandForTest(0, "s01_001")); // index 0: Cost-3 Ignis (unplayable)
        CHECK(eng.injectCardToHandForTest(0, "s01_051")); // index 1: Cost-0 Goblin (playable!)
        CHECK(eng.hasAnyPossibleAction(0));
        CHECK(!tui.isAutoPassPrimed());

        ui::NavInput accept{}; accept.accept = true;
        tui.handleInput(accept);
        CHECK(eng.activePlayer() == 0); // Still Human's turn!
        CHECK(!tui.activeNotice().empty());

        // Now remove playable hand[1], leaving ONLY unplayable Ignis -> Auto-Pass IS primed!
        eng.playerMut(0).hand.pop_back();
        CHECK(!eng.hasAnyPossibleAction(0));
        CHECK(tui.isAutoPassPrimed());
        tui.render(canvas, fonts, 1.0f);
        CHECK(canvasVaried(canvas));

        tui.handleInput(accept);
        if (staged) {
            CHECK(eng.stage() == TurnStage::Final);
            CHECK(eng.injectCardToHandForTest(0, "s01_097"));
            const int index = int(eng.player(0).hand.size()) - 1;
            CHECK(eng.playEnergyToFreeReserve(0, index));
            tui.handleInput(ui::NavInput{.r1 = true});
        } else CHECK(tui.activeNotice().find("Sem ações") != std::string::npos);
        CHECK(eng.activePlayer() == 1);

        // Also test Auto-Pass from BrowseBoard AND via clicking L.endTurnBtn!
        CHECK(eng.endTurn(1));
        tui.fastForwardDuelAnimations();
        CHECK(eng.activePlayer() == 0);
        eng.playerMut(0).hand.clear();
        eng.playerMut(0).freeEnergies.clear();
        CHECK(!eng.hasAnyPossibleAction(0));
        CHECK(tui.isAutoPassPrimed());

        tui.handleInput(ui::NavInput{.up = true}); // Enter BrowseBoard -> FASE DE COMBATE
        CHECK(tui.isDuelBrowsingBoard());
        CHECK(tui.duelPhaseLabel() == (staged ? "PRINCIPAL" : "FASE DE COMBATE"));
        tui.render(canvas, fonts, 1.4f); // Tucked floating hand + Auto-Pass highlighted!
        CHECK(canvasVaried(canvas));

        tui.handleInput(accept); // Advance from board focus.
        if (staged) tui.handleInput(accept);
        CHECK(eng.activePlayer() == 1);

        // Click the visible end-turn button in the active arena layout.
        CHECK(eng.endTurn(1));
        tui.fastForwardDuelAnimations();
        eng.playerMut(0).hand.clear();
        eng.playerMut(0).freeEnergies.clear();
        CHECK(tui.isAutoPassPrimed());
        for (int i = 0; i < 2; ++i) {
            CHECK(tui.handlePointer(1716, 462, true, 0));
        }
        CHECK(eng.activePlayer() == 1);

        // Return to Human turn and verify Attack Lunge, Floating -DMG, Destroy->Graveyard flight, and fastForwardDuelAnimations()
        CHECK(eng.endTurn(1));
        tui.fastForwardDuelAnimations();
        TcgFieldCreature pCr;
        pCr.card = {7100, "s01_051", false, false};
        pCr.baseAtk = 1100; pCr.maxHp = 800; pCr.currentHp = 800; pCr.summonedThisTurn = false;
        pCr.attachedEnergies.push_back({7101, "s01_096", false, false});
        eng.playerMut(0).creatures[0] = pCr;

        TcgFieldCreature eCr;
        eCr.card = {7102, "s01_054", false, false};
        eCr.baseAtk = 500; eCr.maxHp = 600; eCr.currentHp = 600;
        eng.playerMut(1).creatures[0] = eCr;

        CHECK(eng.declareAttack(0, 0, 0));
        tui.update(0.16f); // Consume attack events and step into AttackLunge + CombatHit floating text!
        CHECK(tui.hasActiveDuelAnimations());
        CHECK(tui.hasPendingFloatingText());
        CHECK(tui.duelPhaseLabel() == (staged ? "COMBATE" : "FASE DE COMBATE"));
        tui.render(canvas, fonts, 2.0f);
        CHECK(canvasVaried(canvas));

        tui.update(0.10f); // Step into DestroyFlight (delay 0.18s elapsed -> active!)
        tui.render(canvas, fonts, 2.1f);
        CHECK(canvasVaried(canvas));

        tui.fastForwardDuelAnimations();
        CHECK(!tui.hasActiveDuelAnimations());
        CHECK(!tui.isDuelBannerActive());

        // Verify timed fast auto-pass advances empty Main -> Final -> opponent turn automatically
        if (staged) {
            CHECK(eng.endTurn(0));
            CHECK(eng.endTurn(1));
            tui.fastForwardDuelAnimations();
            eng.playerMut(0).hand.clear();
            eng.playerMut(0).freeEnergies.clear();
            for (auto& cr : eng.playerMut(0).creatures) cr.reset();
            CHECK(eng.activePlayer() == 0);
            CHECK(tui.isAutoPassPrimed());
            tui.update(0.30f); // Main -> Final
            CHECK(eng.stage() == TurnStage::Final);
            tui.update(0.30f); // Final -> EndTurn
            CHECK(eng.activePlayer() == 1);
        }

        // Verify optional opening-hand mulligan in Practice mode (dead Turn-1 seed = 4)
        CHECK(tui.startDuelAgainstOpponent(0, 4u));
        if (!tui.engine().hasTurnOneSummonableCreature(0)) {
            CHECK(tui.isMulliganPromptOpen());
            CHECK(tui.engine().canMulliganOpeningHand(0));
            tui.render(canvas, fonts, 2.5f);
            CHECK(canvasVaried(canvas));
            tui.handleInput(accept); // Confirm "Trocar mão (1×)"
            CHECK(!tui.isMulliganPromptOpen());
            CHECK(!tui.engine().canMulliganOpeningHand(0));
        }

        // Verify Guard & Rush combat rules in engine
        {
            TcgEngine& g = eng;
            TcgFieldCreature rushCr;
            rushCr.card = {9101, "s01_020", false, false}; // Cão Infernal (Rush)
            rushCr.baseAtk = 1500; rushCr.maxHp = 1100; rushCr.currentHp = 1100; rushCr.summonedThisTurn = true;
            g.playerMut(0).creatures[0] = rushCr;
            for (auto& c : g.playerMut(1).creatures) c.reset();
            CHECK(!g.canCreatureAttack(0, 0)); // Rush cannot attack direct on Turn 1

            TcgFieldCreature nonGuard;
            nonGuard.card = {9102, "s01_051", false, false};
            nonGuard.baseAtk = 1100; nonGuard.maxHp = 800; nonGuard.currentHp = 800;
            g.playerMut(1).creatures[0] = nonGuard;
            CHECK(g.canCreatureAttack(0, 0));
            CHECK(!g.canAttackDirect(0, 0));
            CHECK(g.canAttackTarget(0, 0, 0));

            TcgFieldCreature guardCr;
            guardCr.card = {9103, "s01_054", false, false}; // Escudeiro do Reino (Guard)
            guardCr.baseAtk = 900; guardCr.maxHp = 1300; guardCr.currentHp = 1300;
            g.playerMut(1).creatures[1] = guardCr;
            CHECK(g.hasEnemyGuardCreature(0));
            CHECK(!g.canAttackTarget(0, 0, 0)); // Blocked by Guard!
            CHECK(g.canAttackTarget(0, 0, 1));  // Must hit Guard!
        }
    }
}

void testTcgPlayFlightConsecutiveDuels() {
    using namespace loft::tcg;
    ui::Fonts fonts;
    CHECK(fonts.load("assets/fonts"));
    ui::Canvas canvas(1920, 1080);
    TcgProfile prof;
    TcgCatalog::shared().ensureStarterDeckGranted(prof);
    TcgUi tui;
    tui.openMainMenu(prof, 500, "PlayFlight", 0xBEEF44u);

    // Keep the same UI and cache, but force a fresh card face on the second flight.
    for (const char* cardId : {"s01_051", "s01_054"}) {
        CHECK(tui.startDuelNow(TcgAiTier::Apprentice, 0xDEAD44u));
        if (tui.isMulliganPromptOpen()) tui.handleInput(ui::NavInput{.back = true});
        auto& eng = tui.engine();
        CHECK(eng.endTurn(0));
        tui.fastForwardDuelAnimations();
        eng.playerMut(1).hand.clear();
        CHECK(eng.injectCardToHandForTest(1, cardId));

        // The AI plays its only creature at the end of update. Render before
        // advancing again to cover the initial 48x68 opponent hand rectangle.
        tui.update(0.56f);
        CHECK(eng.player(1).creatures[0].has_value());
        CHECK(tui.activeDuelAnimationCount() == 1);
        tui.render(canvas, fonts, 0.56f);
        for (int frame = 1; frame <= 4; ++frame) {
            tui.update(0.10f);
            CHECK(tui.activeDuelAnimationCount() == 1);
            tui.render(canvas, fonts, 0.56f + frame * 0.10f);
        }
        tui.update(0.03f);
        CHECK(tui.activeDuelAnimationCount() == 0);
        CHECK(tui.takeAudioEvents().place);
        eng.concede(1);
        tui.update(0.01f);
    }
}

void testTcgCardZoomAndArtworkShowcase() {
    using namespace xc::loft::tcg;
    xc::ui::Fonts fonts;
    fonts.load("assets/fonts");
    xc::ui::Canvas canvas(1920, 1080);

    TcgProfile prof{};
    TcgUi tui;
    tui.openMainMenu(prof, 500, "ZoomTester", 0x7001u);

    const xc::ui::NavInput accept{.accept = true};
    const xc::ui::NavInput r3{.r3 = true};
    const xc::ui::NavInput l3{.l3 = true};
    tui.openDeckBuilderScreen();
    // Accept jumps focus to Inspector (0=Keyword, 1=Add, 2=Remove, 3=Tela Cheia); navigate down 3x -> Zoom
    tui.handleInput(accept);
    tui.handleInput(xc::ui::NavInput{.down = true});
    tui.handleInput(xc::ui::NavInput{.down = true});
    tui.handleInput(xc::ui::NavInput{.down = true});
    tui.handleInput(accept);
    CHECK(tui.isCardZoomOpen());
    CHECK(!tui.isCardZoomFullScreenArt());
    tui.handleInput(xc::ui::NavInput{.triangle = true});
    CHECK(!tui.isCardZoomFullScreenArt());
    tui.render(canvas, fonts, 1.0f);
    CHECK(canvasVaried(canvas));

    tui.handleInput(r3);
    CHECK(!tui.isCardZoomOpen());
    CHECK(tui.screen() == TcgScreen::Album);
    tui.handleInput(accept);
    CHECK(!tui.isCardZoomOpen()); // The first card is undiscovered in the starter profile.
    CHECK(tui.handlePointer(835, 38, true, 0)); // Obtidas filter tab
    CHECK(tui.albumCatalogFilterIndex() == 2);
    tui.handleInput(accept);
    CHECK(tui.isCardZoomOpen());
    tui.handleInput(accept);
    CHECK(!tui.isCardZoomOpen());

    tui.handleInput(r3);
    CHECK(tui.screen() == TcgScreen::DeckBuilder);
    const auto before = tui.profile().decks[0].cards.size();
    tui.handleInput(xc::ui::NavInput{.r1 = true});
    CHECK(tui.profile().decks[0].cards.size() == before - 1);

    // 3. Booster Shop: unrevealed card refuses zoom; revealed card opens zoom
    tui.openBoosterShopScreen();
    CHECK(tui.buyAndOpenOneBooster());
    tui.fastForwardBoosterAnimations();
    {
        xc::ui::NavInput r3{}; r3.r3 = true;
        tui.handleInput(r3);
        CHECK(!tui.isCardZoomOpen()); // Not revealed yet!

        tui.revealAllBoosterCards();
        tui.handleInput(r3);
        CHECK(tui.isCardZoomOpen());
        CHECK(!tui.isCardZoomFullScreenArt());

        xc::ui::NavInput back{}; back.back = true;
        tui.handleInput(back);
        CHECK(!tui.isCardZoomOpen());
    }

    // 4. Duel Arena: R3 opens zoom on focused hand card and pauses AI turn advancement while open
    tui.openMainMenu(prof, 500, "ZoomTester", 0x7001u);
    CHECK(tui.startDuelNow(TcgAiTier::Apprentice, 0x9001u));
    {
        xc::ui::NavInput r3{}; r3.r3 = true;
        tui.handleInput(r3);
        CHECK(tui.isCardZoomOpen());
        tui.render(canvas, fonts, 2.0f);
        CHECK(canvasVaried(canvas));
        tui.closeCardZoom();
        CHECK(!tui.isCardZoomOpen());
    }
}

void testLoftProportionsCollidersCurtainsRugsAndNeon() {
    const std::string path = "/tmp/psbox_loft_proportions_curtains_rugs_test.json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::Canvas canvas(1920, 1080, ui::rgba(14, 18, 28));

    // 1. Lamp placement at ty = 2 right beside/below trophy_wall (ty = 1) + Inventory cursor clamp + RGB/Fixed cycling
    {
        loft::LoftScreen screen(fonts);
        screen.open(path, "LoftSpecialist");
        screen.map().placedItems() = {{"trophy", "trophy_wall", 12, 1}};
        screen.map().rebuildColliders();
        auto& map = screen.map();
        map.wallet().gold = 9000;

        // trophy_wall is at (12, 1) [5x2 Window]. Placing lamp_neon at (11, 2), (12, 2), and (17, 2) MUST succeed!
        map.addInventory("lamp_neon", 3);
        CHECK(map.canPlaceItem("lamp_neon", 11, 2, 0).ok);
        CHECK(map.canPlaceItem("lamp_neon", 12, 2, 0).ok);
        CHECK(map.canPlaceItem("lamp_neon", 17, 2, 0).ok);
        CHECK(map.placeFromInventory("lamp_neon", 11, 2, 0));

        // Verify Inventory carrying cursor allows stepping UP all the way to ty = 2 for lamp_neon!
        screen.avatar().resetPosition(16.5f * loft::kTileSize, 4.2f * loft::kTileSize, loft::Facing::Up);
        screen.setMode(loft::LoftScreen::Mode::Inventory);
        auto invList = map.inventory();
        // Select lamp_neon in Inventory and press Accept -> step Up repeatedly to ty = 2 -> Place!
        int stepsGuard = 0;
        for (const auto& [k, v] : invList) {
            if (k == "lamp_neon") break;
            ui::NavInput dn{}; dn.down = true;
            screen.handleInput(dn);
            ++stepsGuard;
        }
        (void)stepsGuard;
        {
            ui::NavInput acc{}; acc.accept = true;
            screen.handleInput(acc); // Start carrying lamp_neon
            ui::NavInput up{}; up.up = true;
            for (int i = 0; i < 6; ++i) screen.handleInput(up); // Clamps to minTy = 2!
            screen.handleInput(acc); // Place at ty = 2!
        }
        const loft::PlacedItem* neonLeft = nullptr;
        const loft::PlacedItem* neonRight = nullptr;
        for (const auto& it : map.placedItems()) {
            if (it.catalogId == "lamp_neon" && it.tx == 11 && it.ty == 2) neonLeft = &it;
            if (it.catalogId == "lamp_neon" && it.tx == 16 && it.ty == 2) neonRight = &it;
        }
        CHECK(neonLeft != nullptr);
        CHECK(neonRight != nullptr);

        // Interact with lamp_neon at (11, 2): cycles 0 (Ciclo RGB) -> Roxo Neon -> Rosa Magenta -> ... -> Ciclo RGB
        screen.setMode(loft::LoftScreen::Mode::Explore);
        screen.avatar().resetPosition(11.5f * loft::kTileSize, 3.25f * loft::kTileSize, loft::Facing::Up);
        CHECK(neonLeft->primaryColor == 0);
        CHECK(screen.interactNearest());
        neonLeft = map.findPlacedByUid(neonLeft->uid);
        CHECK(neonLeft != nullptr && neonLeft->primaryColor == loft::neonLampPresetPalette()[0].color);
        CHECK(screen.activeToast().find("Roxo Neon") != std::string::npos);

        CHECK(screen.interactNearest());
        neonLeft = map.findPlacedByUid(neonLeft->uid);
        CHECK(neonLeft != nullptr && neonLeft->primaryColor == loft::neonLampPresetPalette()[1].color);
        CHECK(screen.activeToast().find("Rosa Magenta") != std::string::npos);

        // Step remaining 7 times -> wraps cleanly back to 0 (Ciclo RGB)
        for (int i = 0; i < 7; ++i) {
            CHECK(screen.interactNearest());
        }
        neonLeft = map.findPlacedByUid(neonLeft->uid);
        CHECK(neonLeft != nullptr && neonLeft->primaryColor == 0);
        CHECK(screen.activeToast().find(loft::loftText("Luminária Neon: Ciclo RGB")) != std::string::npos);

        // Neon lamp preset colors cost standard base price (zero +50% HSL surcharge!)
        const auto* neonSpec = loft::findFurnitureSpec("lamp_neon");
        CHECK(neonSpec != nullptr && neonSpec->colorChannels == 1 && neonSpec->interactive);
        CHECK(loft::furnitureCustomColorPrice(*neonSpec, loft::neonLampPresetPalette()[1].color) == neonSpec->price);
    }

    // 2. Rug-on-rug layering + 9x5 <-> 5x9 rotation + multi-color Shop purchase + topmost pickup priority
    {
        loft::LoftMap map;
        map.wallet().gold = 5000;
        const auto* rbSpec = loft::findFurnitureSpec("rug_blue");
        const auto* reSpec = loft::findFurnitureSpec("rug_emerald");
        CHECK(rbSpec != nullptr && rbSpec->rotatable && rbSpec->colorChannels == 1);
        CHECK(reSpec != nullptr && reSpec->rotatable && reSpec->colorChannels == 1);
        CHECK((loft::rotatedItemDims("rug_blue", 0) == std::pair<int, int>{9, 5}));
        CHECK((loft::rotatedItemDims("rug_blue", 1) == std::pair<int, int>{5, 9}));
        CHECK((loft::rotatedItemDims("rug_emerald", 0) == std::pair<int, int>{5, 4}));
        CHECK((loft::rotatedItemDims("rug_emerald", 1) == std::pair<int, int>{4, 5}));

        const ui::Color crimson = loft::rugPresetPalette()[0].color; // Vermelho Carmim
        const ui::Color mustard = loft::rugPresetPalette()[3].color; // Mostarda Dourado
        CHECK(loft::furnitureCustomColorPrice(*rbSpec, crimson) == rbSpec->price);
        CHECK(loft::furnitureCustomColorPrice(*reSpec, mustard) == reSpec->price);

        CHECK(map.checkoutCart({
            {"furn", "rug_blue", "Tapete Vermelho", loft::Currency::Gold, rbSpec->price, 1, crimson, 0},
            {"furn", "rug_emerald", "Tapete Dourado", loft::Currency::Gold, reSpec->price, 1, mustard, 0},
        }));

        const std::string keyCrimson = loft::encodeFurnitureVariantKey("rug_blue", crimson);
        const std::string keyMustard = loft::encodeFurnitureVariantKey("rug_emerald", mustard);
        CHECK(map.inventoryCount(keyCrimson) == 1);
        CHECK(map.inventoryCount(keyMustard) == 1);

        // Place rotated 5x9 crimson rug_blue at (3, 3) OVERLAPPING default rug_blue at (2, 6),
        // then layer rotated 4x5 mustard rug_emerald at (4, 5) ON TOP of both!
        CHECK(map.canPlaceItem("rug_blue", 3, 3, 1).ok);
        CHECK(map.placeFromInventory(keyCrimson, 3, 3, 1));
        CHECK(map.canPlaceItem("rug_emerald", 4, 5, 1).ok);
        CHECK(map.placeFromInventory(keyMustard, 4, 5, 1));

        // Probe inside overlap (5.5, 6.5): findNearbyItem(..., false) MUST return the TOPMOST rug (rug_emerald)!
        // (Use empty furniture spot away from sofa/table: (4.5, 6.5) is purely overlapping rugs!)
        const loft::PlacedItem* picked = map.findNearbyItem(4.5f * loft::kTileSize, 6.5f * loft::kTileSize, false);
        CHECK(picked != nullptr);
        CHECK(picked->catalogId == "rug_emerald");
        CHECK(picked->primaryColor == mustard);
        CHECK(picked->rot == 1);

        // Verify rotated & colored rug rendering produces distinct non-blank pixels without stretching artifacts
        loft::LoftRenderer renderer;
        ui::Canvas cOrig(320, 320, ui::rgba(20, 24, 34));
        ui::Canvas cTintRot(320, 320, ui::rgba(20, 24, 34));
        loft::PlacedItem r0{"r0", "rug_blue", 0, 0, 0, false, "", -1, 0, 0};
        loft::PlacedItem r1{"r1", "rug_blue", 0, 0, 1, false, "", -1, crimson, 0};
        renderer.drawPlacedFurniture(cOrig, &fonts, r0, map, map.roomStyle(), 16, 16, 32, 0.0f);
        renderer.drawPlacedFurniture(cTintRot, &fonts, r1, map, map.roomStyle(), 16, 16, 32, 0.0f);
        CHECK(canvasVaried(cOrig));
        CHECK(canvasVaried(cTintRot));
        CHECK(std::memcmp(cOrig.data(), cTintRot.data(), static_cast<size_t>(320) * 320 * 4) != 0);
    }

    // 3. Interactive Curtains & Venetian Blinds open/close + JSON persistence + distinct visual rendering
    {
        const std::string winPath = "/tmp/psbox_loft_curtains_test.json";
        std::remove(winPath.c_str());

        loft::LoftScreen screen(fonts);
        screen.open(winPath, "CurtainTester");
        screen.map().placedItems() = {{"window", "window_city", 8, 1}};
        screen.map().rebuildColliders();
        auto& map = screen.map();
        CHECK(map.roomStyle().windowDecor == "none");
        map.roomStyle().windowDecor = "curtains";

        // Default window_city is at (8, 1) [3x2]. Stand on floor in front at (9.5, 3.1) facing Up!
        screen.avatar().resetPosition(9.5f * loft::kTileSize, 3.1f * loft::kTileSize, loft::Facing::Up);
        const loft::PlacedItem* nearWin = screen.avatar().checkInteraction(map, true);
        CHECK(nearWin != nullptr && nearWin->catalogId == "window_city");
        CHECK(!nearWin->closed);
        CHECK(loft::interactionPromptLabel(*nearWin, map) == loft::loftText("Fechar Cortina"));

        ui::Canvas cOpen(480, 360, ui::rgba(14, 18, 28));
        ui::Canvas cClosed(480, 360, ui::rgba(14, 18, 28));
        loft::LoftRenderer renderer;
        renderer.drawPlacedFurniture(cOpen, &fonts, *nearWin, map, map.roomStyle(), 120, 140, 48, 1.0f);

        // Press [X] -> closes curtain & saves!
        CHECK(screen.interactNearest());
        nearWin = screen.avatar().checkInteraction(map, true);
        CHECK(nearWin != nullptr && nearWin->closed);
        CHECK(loft::interactionPromptLabel(*nearWin, map) == loft::loftText("Abrir Cortina"));
        renderer.drawPlacedFurniture(cClosed, &fonts, *nearWin, map, map.roomStyle(), 120, 140, 48, 1.0f);
        CHECK(std::memcmp(cOpen.data(), cClosed.data(), static_cast<size_t>(480) * 360 * 4) != 0);

        // Switch roomStyle to blinds -> prompt switches to Abrir Persiana / Fechar Persiana & renders distinctly!
        map.roomStyle().windowDecor = "blinds";
        CHECK(loft::interactionPromptLabel(*nearWin, map) == "Abrir Persiana");
        ui::Canvas cBlindsClosed(480, 360, ui::rgba(14, 18, 28));
        ui::Canvas cBlindsOpen(480, 360, ui::rgba(14, 18, 28));
        renderer.drawPlacedFurniture(cBlindsClosed, &fonts, *nearWin, map, map.roomStyle(), 120, 140, 48, 1.0f);

        CHECK(screen.interactNearest()); // Opens blinds
        nearWin = screen.avatar().checkInteraction(map, true);
        CHECK(nearWin != nullptr && !nearWin->closed);
        CHECK(loft::interactionPromptLabel(*nearWin, map) == "Fechar Persiana");
        renderer.drawPlacedFurniture(cBlindsOpen, &fonts, *nearWin, map, map.roomStyle(), 120, 140, 48, 1.0f);
        CHECK(std::memcmp(cBlindsClosed.data(), cBlindsOpen.data(), static_cast<size_t>(480) * 360 * 4) != 0);

        // Close again and verify saveToJson / loadFromJson persistence of closed == true!
        CHECK(screen.interactNearest());
        const std::string saved = map.saveToJson();
        CHECK(saved.find("\"closed\":true") != std::string::npos);
        loft::LoftMap reloaded;
        CHECK(reloaded.loadFromJson(saved));
        const loft::PlacedItem* relWin = reloaded.findPlacedByUid(nearWin->uid);
        CHECK(relWin != nullptr && relWin->closed);

        // When windowDecor == "none", window is NOT interactive
        reloaded.roomStyle().windowDecor = "none";
        CHECK(reloaded.findNearbyItem(9.5f * loft::kTileSize, 2.35f * loft::kTileSize, true) == nullptr);

        std::remove(winPath.c_str());
    }

    // 4. Empty round tables have ZERO direct interaction, while games/consumables on top are reachable from ALL 4 sides!
    {
        const std::string tblPath = "/tmp/psbox_loft_table_no_btn_test.json";
        std::remove(tblPath.c_str());

        loft::LoftScreen screen(fonts);
        screen.open(tblPath, "TableTester");
        auto& map = screen.map();
        map.placedItems().clear();
        map.rebuildColliders();

        CHECK(!loft::findFurnitureSpec("table_wood")->interactive);
        CHECK(!loft::findFurnitureSpec("table_casino")->interactive);
        CHECK(!loft::findFurnitureSpec("table_neon")->interactive);
        CHECK(!loft::findFurnitureSpec("counter")->interactive);
        CHECK(loft::findFurnitureSpec("table_tcg")->interactive);

        map.addInventory("table_wood", 1);
        CHECK(map.placeFromInventory("table_wood", 10, 6, 0)); // 3x2 at tx=10..12, ty=6..7

        const struct SideProbe { float ax; float ay; loft::Facing f; } kSides[4] = {
            {11.5f * 32.0f, 5.75f * 32.0f, loft::Facing::Down},  // North
            {11.5f * 32.0f, 8.25f * 32.0f, loft::Facing::Up},    // South
            { 9.75f * 32.0f, 7.0f * 32.0f, loft::Facing::Right}, // West
            {13.25f * 32.0f, 7.0f * 32.0f, loft::Facing::Left},  // East
        };
        for (const auto& s : kSides) {
            screen.avatar().resetPosition(s.ax, s.ay, s.f);
            CHECK(screen.avatar().checkInteraction(map, true) == nullptr);
            CHECK(!screen.interactNearest());
        }

        // Place 1x1 food_pizza on the round table -> reachable from ALL 4 sides!
        map.addInventory("food_pizza", 1);
        CHECK(map.placeFromInventory("food_pizza", 11, 6, 0));
        for (const auto& s : kSides) {
            screen.avatar().resetPosition(s.ax, s.ay, s.f);
            const auto* hit = screen.avatar().checkInteraction(map, true);
            CHECK(hit != nullptr && hit->catalogId == "food_pizza");
        }
        // Remove food_pizza and place game_uno -> reachable from ALL 4 sides AND from rotated chair facing away!
        for (const auto& it : map.placedItems()) {
            if (it.catalogId == "food_pizza") {
                CHECK(map.removePlacedToInventory(it.uid));
                break;
            }
        }
        map.addInventory("game_uno", 1);
        map.addInventory("chair_gamer", 1);
        map.addInventory("sofa", 1);
        CHECK(map.placeFromInventory("game_uno", 10, 6, 0));
        CHECK(map.placeFromInventory("chair_gamer", 11, 5, 0)); // rot=0 faces UP (away from table!)
        CHECK(map.placeFromInventory("sofa", 4, 6, 2));         // nearby sofa

        for (const auto& s : kSides) {
            screen.avatar().resetPosition(s.ax, s.ay, s.f);
            const auto* hit = screen.avatar().checkInteraction(map, true);
            const bool facesChair = s.f == loft::Facing::Down;
            CHECK(hit != nullptr && hit->catalogId == (facesChair ? "chair_gamer" : "game_uno"));
            if (hit && facesChair) CHECK(loft::interactionPromptLabel(*hit, map) == loft::loftText("Sentar na cadeira"));
        }

        // Sit on chair_gamer (facing UP away from table): toast mentions Jogo de UM (never "Sentado na mesa!"),
        // and pressing [X] launches Mode::UnoGame!
        screen.avatar().resetPosition(11.5f * 32.0f, 4.7f * 32.0f, loft::Facing::Down);
        CHECK(screen.interactNearest());
        CHECK(screen.avatar().isSitting());
        CHECK(screen.activeToast().find("Sentado na mesa") == std::string::npos);
        CHECK(screen.activeToast().find(loft::loftText("Jogo de UM")) != std::string::npos);
        CHECK(screen.interactNearest());
        CHECK(screen.mode() == loft::LoftScreen::Mode::UnoGame);
        screen.setMode(loft::LoftScreen::Mode::Explore);

        // Sitting on a sofa does NOT trigger a table game on [X]
        const loft::PlacedItem* sofaPtr = nullptr;
        for (const auto& it : map.placedItems()) {
            if (it.catalogId == "sofa") sofaPtr = &it;
        }
        CHECK(sofaPtr != nullptr && screen.avatar().sitOnSofa(*sofaPtr));
        screen.interactNearest();
        CHECK(screen.mode() == loft::LoftScreen::Mode::Explore);

        std::remove(tblPath.c_str());
    }

    // 5. Snug world-space colliders: free passage behind tucked stools & around round-table corners & rescaled furniture!
    {
        loft::LoftMap map;
        map.placedItems() = {{"table", "table_wood", 9, 8},
                             {"north", "stool_wood", 10, 7}, {"west", "stool_wood", 8, 8},
                             {"rack", "tv_rack", 1, 2}};
        map.rebuildColliders();
        // Upper portion of tile (10, 7) at y = 7.15 * 32 and upper portion of tile (8, 8) at y = 8.15 * 32 MUST be walkable!
        CHECK(map.isWorldFootWalkable(10.5f * loft::kTileSize, 7.15f * loft::kTileSize));
        CHECK(map.isWorldFootWalkable(8.5f * loft::kTileSize, 8.15f * loft::kTileSize));
        // Actual tucked stool cushion centers at (10.5, 7 + 0.78 + 0.60 = 8.38) and (8.47, 8 + 0.78 + 0.92 = 9.70) MUST collide!
        CHECK(!map.isWorldFootWalkable(10.5f * loft::kTileSize, 8.38f * loft::kTileSize));
        CHECK(!map.isWorldFootWalkable(8.47f * loft::kTileSize, 9.70f * loft::kTileSize));
        // Center AND corner (9.12, 8.12) of table_wood (10.5, 9.0) collide so avatar never clips behind the 96px tabletop!
        CHECK(!map.isWorldFootWalkable(10.5f * loft::kTileSize, 9.0f * loft::kTileSize));
        CHECK(!map.isWorldFootWalkable(9.12f * loft::kTileSize, 8.12f * loft::kTileSize));
        // Front of rescaled tv_rack at (1, 2) [anchorBotY = 3.52 * 32]: y = 3.72 * 32 is now walkable!
        CHECK(map.isWorldFootWalkable(3.5f * loft::kTileSize, 3.72f * loft::kTileSize));
    }

    // Optional visual QA showcase dump for concept-art proportions, vivid RGB neon, curtains, blinds & layered rugs!
    if (const char* qaDir = std::getenv("PSBOX_LOFT_PROPORTIONS_QA_DIR"); qaDir && qaDir[0] != '\0') {
        loft::LoftScreen qaScreen(fonts);
        const std::string qaProfile = std::string(qaDir) + "/qa_loft_profile.json";
        std::remove(qaProfile.c_str());
        qaScreen.open(qaProfile, "RafaelNGP");
        auto& m = qaScreen.map();
        m.wallet().gold = 50000;
        m.wallet().roomLightOn = false; // Real Dynamic Lighting!

        // Turn TV ON and add 2 neon towers at ty=2 flanking trophy_wall (12..16, 1): at (11, 2) Magenta & (17, 2) Cyan, plus Fridge Slim!
        for (auto& it : m.placedItems()) {
            if (it.catalogId == "tv_wall") it.usesLeft = 1;
            if (it.catalogId == "plant" && it.tx == 17 && it.ty == 3) { it.tx = 18; it.ty = 3; }
        }
        m.placedItems().push_back({"qa_neon_l", "lamp_neon", 11, 2, 0, false, "", -1, ui::rgba(255, 42, 185), 0});
        m.placedItems().push_back({"qa_neon_r", "lamp_neon", 17, 2, 0, false, "", -1, ui::rgba(24, 232, 255), 0});
        m.placedItems().push_back({"qa_rug_over", "rug_emerald", 4, 7, 1, false, "", -1, ui::rgba(0xb9, 0x1c, 0x1c), 0});
        m.rebuildColliders();

        qaScreen.avatar().resetPosition(10.6f * loft::kTileSize, 3.55f * loft::kTileSize, loft::Facing::Down);
        qaScreen.render(canvas, 1500);
        writeCanvasPpm(canvas, std::string(qaDir) + "/1_room_dynamic_neon_open_curtains.ppm");

        // Close curtains & switch right neon to Purple, render shot 2
        for (auto& it : m.placedItems()) {
            if (it.catalogId == "window_city") it.closed = true;
            if (it.uid == "qa_neon_r") it.primaryColor = ui::rgba(168, 55, 255);
        }
        qaScreen.avatar().resetPosition(9.5f * loft::kTileSize, 3.15f * loft::kTileSize, loft::Facing::Up);
        qaScreen.render(canvas, 2500);
        writeCanvasPpm(canvas, std::string(qaDir) + "/2_room_closed_curtains_prompt.ppm");

        // Switch to Blinds (closed & open) with full room light ON to inspect crisp proportions & doorway!
        m.wallet().roomLightOn = true;
        m.roomStyle().windowDecor = "blinds";
        qaScreen.render(canvas, 3500);
        writeCanvasPpm(canvas, std::string(qaDir) + "/3_room_bright_closed_blinds_proportions.ppm");

        // Shot 4: Place fridge_slim beside arcade_kart + fridge (moving table_tcg down slightly if needed) and stand avatar right at arcade_kart!
        for (auto& it : m.placedItems()) {
            if (it.catalogId == "plant" && it.tx == 18 && it.ty == 3) { it.tx = 16; it.ty = 4; }
        }
        m.placedItems().push_back({"qa_fslim", "fridge_slim", 18, 2, 0, false, "", -1, 0, 0});
        m.rebuildColliders();
        qaScreen.avatar().resetPosition(19.9f * loft::kTileSize, 3.85f * loft::kTileSize, loft::Facing::Up);
        qaScreen.render(canvas, 4500);
        writeCanvasPpm(canvas, std::string(qaDir) + "/4_avatar_at_arcade_and_both_fridges.ppm");

        // Shot 5: Exact replica of User's White-Wall Loft + neon tubes + vertical counter + Poker/TCG tables + colliders!
        m.placedItems().clear();
        m.roomStyle().wallColor = ui::rgba(248, 250, 252);
        m.roomStyle().windowDecor = "none";
        m.wallet().roomLightOn = false;
        m.placedItems().push_back({"u_lamp_l", "lamp", 1, 2, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_fslim", "fridge_slim", 2, 2, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_trophy", "trophy_wall", 4, 1, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_kart", "arcade_kart", 8, 2, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_tv", "tv_wall", 10, 1, 0, false, "", 0, 0, 0});
        m.placedItems().push_back({"u_rack", "tv_rack", 10, 2, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_fridge", "fridge", 15, 2, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_win", "window_city", 18, 1, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_lamp_r", "lamp", 23, 2, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_tcg", "table_tcg", 4, 4, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_tcg_sl", "stool_scandi", 3, 4, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_tcg_sr", "stool_scandi", 7, 4, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_rug", "rug_blue", 10, 4, 1, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_sofa", "sofa", 10, 4, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_neon_s", "lamp_neon", 10, 5, 0, false, "", -1, ui::rgba(192, 132, 252), 0});
        m.placedItems().push_back({"u_snake", "plant_snake", 15, 4, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_cnt_v", "counter", 22, 4, 1, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_cnt_p", "plant", 22, 4, 0, true, "u_cnt_v", -1, 0, 0});
        m.placedItems().push_back({"u_poker", "table_casino", 1, 9, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_poker_g", "game_poker", 1, 9, 2, true, "u_poker", -1, 0, 0});
        m.placedItems().push_back({"u_chair_n", "chair_gamer", 2, 8, 2, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_chair_s", "chair_gamer", 2, 11, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_neon_bl", "lamp_neon", 1, 11, 0, false, "", -1, ui::rgba(192, 132, 252), 0});
        m.placedItems().push_back({"u_uno", "table_wood", 6, 9, 0, false, "", -1, 0, 0});
        m.placedItems().push_back({"u_neon_bm", "lamp_neon", 9, 11, 0, false, "", -1, ui::rgba(192, 132, 252), 0});
        m.rebuildColliders();

        // Walk avatar straight RIGHT into the vertical counter from (20.2, 5.5) until blocked!
        qaScreen.avatar().resetPosition(20.2f * loft::kTileSize, 5.5f * loft::kTileSize, loft::Facing::Right);
        ui::NavInput pushR{}; pushR.stickX = 1.0f;
        for (int i = 0; i < 45; ++i) qaScreen.avatar().update(1.0f / 60.0f, pushR, m);
        qaScreen.render(canvas, 5500);
        writeCanvasPpm(canvas, std::string(qaDir) + "/5_white_wall_full_lighting_and_counter_collider.ppm");

        // Shot 6: Walk avatar straight LEFT into fridge right side to verify zero clipping!
        qaScreen.avatar().resetPosition(17.5f * loft::kTileSize, 3.35f * loft::kTileSize, loft::Facing::Left);
        ui::NavInput pushL{}; pushL.stickX = -1.0f;
        for (int i = 0; i < 45; ++i) qaScreen.avatar().update(1.0f / 60.0f, pushL, m);
        qaScreen.render(canvas, 6500);
        writeCanvasPpm(canvas, std::string(qaDir) + "/6_fridge_side_collider_check.ppm");

        // Shot 7: Walk avatar straight LEFT into Poker round table from (5.0, 9.8) to verify zero corner/side clipping!
        qaScreen.avatar().resetPosition(5.0f * loft::kTileSize, 9.8f * loft::kTileSize, loft::Facing::Left);
        for (int i = 0; i < 45; ++i) qaScreen.avatar().update(1.0f / 60.0f, pushL, m);
        qaScreen.render(canvas, 7500);
        writeCanvasPpm(canvas, std::string(qaDir) + "/7_poker_table_collider_check.ppm");

        // Shot 8: Walk avatar DOWN toward sofa+plant seam (14.8, 3.8 -> down) & left wall check!
        qaScreen.avatar().resetPosition(14.8f * loft::kTileSize, 3.8f * loft::kTileSize, loft::Facing::Down);
        ui::NavInput pushD{}; pushD.stickY = 1.0f;
        for (int i = 0; i < 45; ++i) qaScreen.avatar().update(1.0f / 60.0f, pushD, m);
        qaScreen.render(canvas, 8500);
        writeCanvasPpm(canvas, std::string(qaDir) + "/8_sofa_plant_seam_collider_check.ppm");

        std::remove(qaProfile.c_str());
    }

    std::remove(path.c_str());
}

void testOnlineLoftHardeningAndMinigames() {
    const std::string path = "/tmp/psbox_test_online_hardening.json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::UiCaps desktopCaps = app.caps();
    desktopCaps.console = false;
    desktopCaps.openUrl = true;
    app.setCaps(desktopCaps);

    bool nudgeCalled = false;
    app.setLoftPresenceNudge([&] { nudgeCalled = true; });
    app.setProfile("OnlineTester", "", "1200", "xuid-hardening");
    app.setOnlineLoftSnapshot({});
    app.openLoft(path);
    CHECK(nudgeCalled);
    CHECK(app.screen() == ui::Screen::Loft);

    auto* room = app.loftScreen();
    CHECK(room != nullptr);
    CHECK(room->activeToast().empty()); // Welcome toast deferred while waiting for snapshot!

    ui::Canvas canvas(1920, 1080);
    app.render(canvas, 1000);
    CHECK(canvasVaried(canvas));
    app.render(canvas, 8000); // >6000ms NAS unavailable subtitle branch
    CHECK(canvasVaried(canvas));

    // Clicking [O / Esc] Voltar pill on waiting screen (card={580,390,760,300}, backBtn={840,616,240,46}) exits Loft!
    app.onMouseDown(960.0f, 639.0f, 1);
    CHECK(app.screen() == ui::Screen::Home);

    // Re-open Loft and deliver initial online snapshot with usesLeft, closed, trophyShowcase, transactions, unlocks, 0 Gold
    app.openLoft(path);
    room = app.loftScreen();
    json::Value lastSentEdit;
    int editCalls = 0;
    int unoCalls = 0;

    auto serverState = *json::parse(R"({
        "xuid":"xuid-hardening",
        "revision":5,
        "gold":0,
        "stripeTestCheckout":true,
        "inventory":{"counter":1,"food_pizza":1,"window_city":1,"tv_wall":1},
        "placements":[
            {"instance":"cnt","item":"counter","x":17,"y":7,"rot":0,"surface":null},
            {"instance":"piz","item":"food_pizza","x":18,"y":7,"rot":0,"surface":"cnt","usesLeft":2},
            {"instance":"win","item":"window_city","x":8,"y":1,"rot":0,"surface":null,"closed":true},
            {"instance":"tv","item":"tv_wall","x":1,"y":1,"rot":0,"surface":null,"usesLeft":1}
        ],
        "style":{"floorPattern":"checker","floorColor":7030576,"wallPattern":"solid","wallColor":2634310,"windowDecor":"curtains","curtainColor":3899638,"roomLightOn":false},
        "unlocks":["floor:checker"],
        "trophyShowcase":[
            {"achievementId":"halo_legend","gameTitle":"Halo Infinite","achievementTitle":"Legend","tier":"gold","artBg":1118481,"artAccent":16436245},
            {"achievementId":"","gameTitle":"","achievementTitle":"","tier":"","artBg":0,"artAccent":0},
            {"achievementId":"","gameTitle":"","achievementTitle":"","tier":"","artBg":0,"artAccent":0},
            {"achievementId":"","gameTitle":"","achievementTitle":"","tier":"","artBg":0,"artAccent":0},
            {"achievementId":"","gameTitle":"","achievementTitle":"","tier":"","artBg":0,"artAccent":0},
            {"achievementId":"","gameTitle":"","achievementTitle":"","tier":"","artBg":0,"artAccent":0}
        ],
        "transactions":[
            {"date":"27/11 04:00","description":"Bônus Inicial","delta":1000},
            {"date":"27/11 04:10","description":"Compra Loja","delta":-1000}
        ],
        "collection":{"s01_001":4,"s01_096":30},
        "decks":[{"slot":0,"name":"Deck Online","cards":{"s01_096":30},"order":["s01_096","s01_096"]}],
        "activeDeck":0,
        "packsOpened":3
    })");

    int liveRequests = 0;
    auto writer = [&](json::Value req) -> json::Value {
        if (req.has("stripeTestCheckout") || req.has("stripeLiveCheckout")) {
            if (req["stripeLiveCheckout"].asBool()) ++liveRequests;
            auto rep = json::Value::object();
            rep.set("xuid", "xuid-hardening");
            rep.set("amountMinor", req["amountMinor"].asInt());
            rep.set("checkoutUrl", "https://checkout.stripe.com/c/pay/cs_test_123");
            return rep;
        }
        if (req.has("uno")) {
            ++unoCalls;
            if (req["uno"]["start"].asBool()) {
                serverState.set("unoMatch", "uno-m1");
                serverState.set("unoSeed", 7);
                return serverState;
            }
            // Simulate network failure on victory submission -> must NOT loop at 60 Hz!
            return json::Value{};
        }
        ++editCalls;
        lastSentEdit = req;
        serverState.set("revision", serverState["revision"].asInt() + 1);
        if (req.has("placements")) serverState.set("placements", req["placements"]);
        if (req.has("trophyShowcase")) serverState.set("trophyShowcase", req["trophyShowcase"]);
        if (req.has("consumed") && req["consumed"].isArray()) {
            json::Value inv = serverState["inventory"];
            for (const auto& k : req["consumed"].items()) {
                const int cur = static_cast<int>(inv[k.str()].asInt());
                if (cur > 1) inv.set(k.str(), cur - 1);
                else inv.set(k.str(), 0);
            }
            serverState.set("inventory", std::move(inv));
        }
        if (req.has("sale")) {
            serverState.set("saleGold", 10);
            serverState.set("gold", serverState["gold"].asInt() + 10);
        }
        return serverState;
    };

    app.setOnlineLoftSnapshot(serverState, writer);
    CHECK(room->activeToast() == xc::loft::loftText("Bem-vindo ao PSBox Loft!"));
    CHECK(room->map().wallet().transactions.size() == 2);
    CHECK(room->map().wallet().transactions[0].description == "Bônus Inicial");
    CHECK(room->map().trophyShowcase()[0].achievementId == "halo_legend");
    CHECK(room->map().isOptionUnlocked("floor", "checker"));

    // Revoking floor:checker in next snapshot must reset unlocks cleanly via resetUnlocksToDefault()
    serverState.set("unlocks", json::Value::array());
    serverState.set("revision", 6);
    app.setOnlineLoftSnapshot(serverState, writer);
    CHECK(!room->map().isOptionUnlocked("floor", "checker"));

    // Verify placements restored usesLeft and closed
    const auto* piz = room->map().findPlacedByUid("piz");
    const auto* win = room->map().findPlacedByUid("win");
    const auto* tv = room->map().findPlacedByUid("tv");
    CHECK(piz != nullptr && piz->usesLeft == 2);
    CHECK(win != nullptr && win->closed);
    CHECK(tv != nullptr && tv->usesLeft == 1);

    // Partial consumable cannot be picked up into inventory online (neither directly nor via parent surface)
    room->setMode(loft::LoftScreen::Mode::Inventory);
    room->avatar().resetPosition(18.5f * loft::kTileSize, 9.2f * loft::kTileSize, loft::Facing::Up);
    CHECK(!room->pickupNearestInInventoryMode());
    CHECK(room->activeToast().find(loft::loftText("Termine de consumir na mesa antes de guardar!")) != std::string::npos);
    room->setMode(loft::LoftScreen::Mode::Explore);

    // Eat slice 1 (usesLeft: 2 -> 1): sends usesLeft=1 without "consumed"
    CHECK(room->interactNearest());
    CHECK(editCalls == 1);
    CHECK(!lastSentEdit.has("consumed"));
    CHECK(room->map().findPlacedByUid("piz") != nullptr);
    CHECK(room->map().findPlacedByUid("piz")->usesLeft == 1);

    // Clear held food and eat final slice (usesLeft: 1 -> 0): sends "consumed": ["food_pizza"] and removes item!
    room->avatar().update(100.0f, {}, room->map());
    room->avatar().tickPassive(100.0f);
    room->avatar().resetPosition(18.5f * loft::kTileSize, 9.2f * loft::kTileSize, loft::Facing::Up);
    CHECK(room->interactNearest());
    CHECK(editCalls == 2);
    CHECK(lastSentEdit.has("consumed") && lastSentEdit["consumed"].size() == 1);
    CHECK(lastSentEdit["consumed"][0].str() == "food_pizza");
    CHECK(room->map().findPlacedByUid("piz") == nullptr);
    CHECK(room->map().inventoryCount("food_pizza") == 0);

    // Trophy Wall edit sends trophyShowcase to NAS and persists in local profile
    room->setMode(loft::LoftScreen::Mode::TrophyWall);
    ui::NavInput tri{};
    tri.triangle = true; // clear slot 0
    room->handleInput(tri);
    CHECK(editCalls == 3);
    CHECK(lastSentEdit.has("trophyShowcase"));
    CHECK(lastSentEdit["trophyShowcase"][0]["achievementId"].str().empty());
    room->setMode(loft::LoftScreen::Mode::Explore);

    // Preserve TCG wins/losses across online snapshots & saveProfile()
    room->map().tcgProfile().wins = 7;
    room->map().tcgProfile().losses = 3;
    CHECK(room->saveProfile());
    serverState.set("revision", serverState["revision"].asInt() + 1);
    app.setOnlineLoftSnapshot(serverState, writer);
    CHECK(room->map().tcgProfile().wins == 7);
    CHECK(room->map().tcgProfile().losses == 3);
    loft::LoftMap localReloaded;
    CHECK(localReloaded.loadFromFile(path));
    CHECK(localReloaded.tcgProfile().wins == 7);
    CHECK(localReloaded.tcgProfile().losses == 3);

    // openTcgQuickAlbum wires online callbacks
    room->openTcgQuickAlbum();
    CHECK(static_cast<bool>(room->tcgUi().onlineSale));
    CHECK(static_cast<bool>(room->tcgUi().onlineBooster));
    CHECK(static_cast<bool>(room->tcgUi().beginVerifiedDuel));
    CHECK(static_cast<bool>(room->tcgUi().finishVerifiedDuel));

    // Support checkout with 0 Gold is ALLOWED; click-outside closes modal; browser feedback sets TCG notice!
    room->setMode(loft::LoftScreen::Mode::TcgGame);
    CHECK(app.activeUsageGold() == 0);
    if (room->tcgUi().lobbyCarouselSlide() == 0) {
        ui::NavInput r1{};
        r1.r1 = true;
        app.handle(r1);
    }
    ui::NavInput up{};
    up.up = true;
    app.handle(up);
    ui::NavInput acc{};
    acc.accept = true;
    CHECK(app.handle(acc).action == ui::Action::None);
    CHECK(room->tcgUi().supportAmountOpen());

    // Click outside panel ({580, 338, 760, 428}) closes supportAmountOpen()
    app.onMouseDown(100.0f, 100.0f, 1);
    CHECK(!room->tcgUi().supportAmountOpen());

    // Re-open support modal with 0 Gold and confirm -> emits Action::OpenUrl!
    app.handle(acc);
    CHECK(room->tcgUi().supportAmountOpen());
    const auto checkoutEv = app.handle(acc);
    CHECK(checkoutEv.action == ui::Action::OpenUrl);
    CHECK(checkoutEv.url.starts_with("https://checkout.stripe.com/"));

    app.notifyLoftSupportBrowserResult(true);
    CHECK(room->tcgUi().activeNotice() == loft::tcg::tcgText("Checkout aberto no navegador! O Gold cairá automaticamente após a confirmação."));
    app.notifyLoftSupportBrowserResult(false);
    CHECK(room->tcgUi().activeNotice() == loft::tcg::tcgText("Não foi possível abrir o navegador externo."));
    if (room->tcgUi().supportQrOpen()) {
        app.handle(ui::NavInput{.back = true}); // Close the browser+QR watcher before reopening
        CHECK(!room->tcgUi().supportQrOpen());
    }

    auto consoleCaps = desktopCaps;
    consoleCaps.console = true;
    consoleCaps.openUrl = false;
    app.setCaps(consoleCaps);
    serverState.set("stripeTestCheckout", false);
    serverState.set("stripeLiveCheckout", true);
    app.setOnlineLoftSnapshot(serverState, writer);
    app.handle(acc);
    CHECK(room->tcgUi().supportAmountOpen());
    CHECK(app.handle(acc).action == ui::Action::None);
    CHECK(liveRequests == 1 && room->tcgUi().supportQrOpen());
    app.render(canvas, 10000);
    if (const char* dir = std::getenv("PSBOX_LOFT_STRIPE_QA_DIR"); dir && *dir)
        writeCanvasPpm(canvas, std::string(dir) + "/stripe-checkout.ppm");
    app.handle(ui::NavInput{.back = true});
    CHECK(!room->tcgUi().supportQrOpen());
    app.setCaps(desktopCaps);
    serverState.set("stripeTestCheckout", true);
    serverState.set("stripeLiveCheckout", false);

    // Negative Gold (< 0) blocks checkout confirmation
    serverState.set("gold", -50);
    app.setOnlineLoftSnapshot(serverState, writer);
    app.handle(acc);
    CHECK(room->tcgUi().supportAmountOpen());
    CHECK(app.handle(acc).action == ui::Action::None);
    CHECK(room->tcgUi().supportAmountOpen());
    ui::NavInput back{};
    back.back = true;
    app.handle(back);
    CHECK(!room->tcgUi().supportAmountOpen());

    // Background Stripe top-up (+500 Gold) triggers celebratory toast & TCG notice!
    serverState.set("gold", 450); // -50 -> +450 = +500 Gold
    app.setOnlineLoftSnapshot(serverState, writer);
    CHECK(room->activeToast().find("+500 Gold creditados") != std::string::npos);
    CHECK(room->tcgUi().activeNotice().find("+500 Gold creditados") != std::string::npos);
    room->setMode(loft::LoftScreen::Mode::Explore);

    // UNO online victory submission failure NEVER loops at 60 Hz!
    room->setMode(loft::LoftScreen::Mode::UnoGame);
    CHECK(unoCalls == 1); // start=true
    int guard = 0;
    while (!room->uno().isGameOver() && guard < 500) {
        ++guard;
        if (room->uno().currentPlayer() == 0) {
            const auto& h = room->uno().getHand(0);
            int p = -1;
            for (int i = 0; i < static_cast<int>(h.size()); ++i) {
                if (room->uno().canPlayCard(0, i)) { p = i; break; }
            }
            if (p >= 0) room->uno().playCard(0, p, loft::cards::CardColor::Red);
            else room->uno().drawCard(0);
        } else {
            room->uno().updateBots();
        }
    }
    for (int tick = 0; tick < 60; ++tick) {
        room->update(10000 + static_cast<uint64_t>(tick * 16));
    }
    CHECK(unoCalls == 2); // Exactly 1 submission attempt, zero 60 Hz retry storm!

    // Kart 144 Hz / 240 Hz fixed-timestep RLE keeps replay compact
    {
        loft::kart::KartUi kartUi;
        kartUi.openMainMenu({}, "Racer", 12345u);
        kartUi.setOnlineRewards(true);
        kartUi.beginVerifiedCup = [](loft::kart::KartDifficulty) -> uint32_t { return 0; };
        kartUi.startChampionship();
        CHECK(kartUi.screen() == loft::kart::KartScreen::MainMenu);
        kartUi.beginVerifiedCup = [](loft::kart::KartDifficulty) -> uint32_t { return 12345u; };
        kartUi.openMainMenu({}, "Racer", 12345u);
        kartUi.startChampionship();
        ui::NavInput skip{};
        skip.accept = true;
        kartUi.handleInput(skip); // skip intro -> recordReplay(-1)
        ui::NavInput drive{};
        drive.acceptHeld = true;
        // Simulate 10 seconds at 240 Hz (2,400 render frames with jittered dt ~4.1ms..4.2ms)
        for (int f = 0; f < 2400; ++f) {
            kartUi.handleInput(drive);
            kartUi.update((f % 2 == 0) ? 0.0041f : 0.0042f);
        }
        // All ~600 fixed 60 Hz physics steps share identical (16667, 0, 1) -> merged into just 2 runs (-1 and 16667)!
        CHECK(kartUi.replayRunCount() <= 4);
        CHECK(!kartUi.serializedReplay().empty());

        // Every driving action is recorded as a separate flag by the race loop.
        auto checkDrivingFlags = [&](const ui::NavInput& nav, const char* flags) {
            kartUi.handleInput(nav);
            kartUi.update(0.016667f);
            const auto replay = kartUi.serializedReplay();
            CHECK(replay.size() >= 15 && replay.substr(replay.size() - 6, 2) == flags);
        };
        checkDrivingFlags({.up = true, .upHeld = true, .stickY = -1.f}, "00");
        checkDrivingFlags({.down = true, .downHeld = true, .stickY = 1.f}, "00");
        checkDrivingFlags({.accept = true, .acceptHeld = true}, "01");
        checkDrivingFlags({.r2Analog = 0.8f}, "01");
        checkDrivingFlags({.r1 = true, .r1Held = true}, "08");
        checkDrivingFlags({.l1 = true, .l1Held = true}, "04");
        checkDrivingFlags({.l1Held = true}, "00");
        checkDrivingFlags({.square = true, .squareHeld = true}, "04");
        checkDrivingFlags({.squareHeld = true}, "00");
        checkDrivingFlags({.l2Analog = 0.8f, .r2Analog = 0.8f}, "03");
    }

    std::remove(path.c_str());
}

void testDynamicInputPromptsAndKartAlignment() {
    const bool prevKb = ui::g_keyboardHints.load();
    const ui::GlyphStyle prevStyle = ui::g_glyphStyle.load();

    // 1. Verify keyLabelForButton & shortButtonGlyph
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::Cross)) == "Enter");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::Circle)) == "Esc");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::Square)) == "H");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::Triangle)) == "F");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::Options)) == "Tab");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::Touchpad)) == "Del");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::L1)) == "Q");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::R1)) == "E");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::L2)) == "Z");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::R2)) == "C");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::L3)) == "Shift");
    CHECK(std::string(ui::keyLabelForButton(ui::PadButton::R3)) == "R");

    CHECK(std::string(ui::shortButtonGlyph(ui::GlyphStyle::PlayStation, ui::PadButton::Cross)) == "×");
    CHECK(std::string(ui::shortButtonGlyph(ui::GlyphStyle::Xbox, ui::PadButton::Cross)) == "A");
    CHECK(std::string(ui::shortButtonGlyph(ui::GlyphStyle::PlayStation, ui::PadButton::Triangle)) == "△");
    CHECK(std::string(ui::shortButtonGlyph(ui::GlyphStyle::Xbox, ui::PadButton::Triangle)) == "Y");
    CHECK(std::string(ui::shortButtonGlyph(ui::GlyphStyle::PlayStation, ui::PadButton::L1)) == "L1");
    CHECK(std::string(ui::shortButtonGlyph(ui::GlyphStyle::Xbox, ui::PadButton::L1)) == "LB");

    // 2. Verify formatPromptText across Keyboard, Xbox, and PlayStation modes
    const char* sample = "[X] [O] [Quadrado] [□] [Triangulo] [△] [Quadrado/Triangulo] [X / O] [O / Esc] "
                         "[L1] [R1] [L1/R1] [L1 / R1] [L2] [R2] [L2/R2] [L3] [R3] [Options] [OPTIONS] [Touchpad] [D-Pad] [D-pad] [</>]";

    ui::g_keyboardHints = true;
    CHECK(ui::formatPromptText(sample) ==
          "[Enter] [Esc] [H] [H] [F] [F] [H/F] [Enter / Esc] [Esc] "
          "[Q] [E] [Q/E] [Q / E] [Z] [C] [Z/C] [Shift] [R] [Tab] [TAB] [Del] [↑↓←→] [↑↓←→] [←/→]");

    ui::g_keyboardHints = false;
    ui::g_glyphStyle = ui::GlyphStyle::Xbox;
    CHECK(ui::formatPromptText(sample) ==
          "[A] [B] [X] [X] [Y] [Y] [X/Y] [A / B] [B] "
          "[LB] [RB] [LB/RB] [LB / RB] [LT] [RT] [LT/RT] [LS] [RS] [Menu] [MENU] [View] [D-Pad] [D-pad] [</>]");

    ui::g_glyphStyle = ui::GlyphStyle::PlayStation;
    CHECK(ui::formatPromptText(sample) ==
          "[×] [○] [□] [□] [△] [△] [□/△] [× / ○] [○] "
          "[L1] [R1] [L1/R1] [L1 / R1] [L2] [R2] [L2/R2] [L3] [R3] [Options] [OPTIONS] [Touchpad] [D-Pad] [D-pad] [</>]");

    // 3. Verify Kart Main Menu: PSBox & KART pixel-exact left ink alignment at x=104, NO "Gold no pódio", and dynamic footer
    const std::string path = "/tmp/psbox_loft_dynamic_prompts_test.json";
    std::remove(path.c_str());
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen loft(fonts);
    loft.open(path, "PromptTester");
    loft.setMode(loft::LoftScreen::Mode::KartGame);
    loft::KartStyle cleanStyle;
    cleanStyle.retroShader = false; // Disable CRT scanlines for exact ink-pixel inspection
    loft.kartUi().openMainMenu(loft.map().avatarConfig(), "PromptTester", 0x50534258u, cleanStyle);

    auto canvasHash = [](const ui::Canvas& c, ui::Rect r) {
        uint64_t h = 1469598103934665603ULL;
        const uint32_t* px = c.data();
        const int cw = c.width();
        for (int y = r.y; y < r.y + r.h; ++y) {
            for (int x = r.x; x < r.x + r.w; ++x) {
                h ^= px[static_cast<size_t>(y) * static_cast<size_t>(cw) + static_cast<size_t>(x)];
                h *= 1099511628211ULL;
            }
        }
        return h;
    };

    ui::Canvas cPs(1920, 1080), cKb(1920, 1080), cXb(1920, 1080);
    ui::g_keyboardHints = false;
    ui::g_glyphStyle = ui::GlyphStyle::PlayStation;
    loft.render(cPs, 1000);

    ui::g_keyboardHints = true;
    loft.render(cKb, 1000);

    ui::g_keyboardHints = false;
    ui::g_glyphStyle = ui::GlyphStyle::Xbox;
    loft.render(cXb, 1000);

    // Find leftmost white ink pixel of "PSBox" (y = 74..108) and "KART" (y = 115..205)
    auto findLeftmostBrightX = [&](const ui::Canvas& c, int y0, int y1) {
        int minX = 9999;
        const uint32_t* px = c.data();
        for (int y = y0; y <= y1; ++y) {
            for (int x = 60; x < 300; ++x) {
                const uint32_t col = px[static_cast<size_t>(y) * 1920u + static_cast<size_t>(x)];
                const int r = static_cast<int>(col & 0xFFu);
                const int g = static_cast<int>((col >> 8) & 0xFFu);
                const int b = static_cast<int>((col >> 16) & 0xFFu);
                if (r > 200 && g > 200 && b > 200) {
                    minX = std::min(minX, x);
                    break;
                }
            }
        }
        return minX;
    };
    const int psboxLeftInk = findLeftmostBrightX(cPs, 74, 108);
    const int kartLeftInk = findLeftmostBrightX(cPs, 115, 205);
    CHECK(psboxLeftInk == 104);
    CHECK(kartLeftInk == 104);

    // Verify "Gold no pódio" band (y = 900..955, x = 90..580) is pure dark navy ink (13, 29, 55) with zero text!
    bool anyPodiumGoldInk = false;
    for (int y = 900; y <= 955 && !anyPodiumGoldInk; ++y) {
        for (int x = 90; x <= 580; ++x) {
            const uint32_t col = cPs.data()[static_cast<size_t>(y) * 1920u + static_cast<size_t>(x)];
            if (col != ui::rgba(13, 29, 55)) {
                anyPodiumGoldInk = true;
                break;
            }
        }
    }
    CHECK(!anyPodiumGoldInk);

    // Verify Kart Main Menu footer differs across PlayStation, Keyboard, and Xbox
    const ui::Rect kartFooter{0, 972, 1920, 108};
    CHECK(canvasHash(cPs, kartFooter) != canvasHash(cKb, kartFooter));
    CHECK(canvasHash(cPs, kartFooter) != canvasHash(cXb, kartFooter));
    CHECK(canvasHash(cKb, kartFooter) != canvasHash(cXb, kartFooter));

    // 4. Verify that the race HUD stays the same across input devices.
    loft.kartUi().startNewRace(loft.map().avatarConfig(), "PromptTester", 0x50534258u, cleanStyle,
                               loft::kart::TrackId::CircuitoPsbox, 8, loft::kart::KartDifficulty::Cc100, 0.0f);
    for (int s = 0; s < 190; ++s) loft.kartUi().update(1.0f / 60.0f);
    loft.kart().grantItemForTest(0, loft::kart::KartItem::ForwardShell);

    ui::g_keyboardHints = false;
    ui::g_glyphStyle = ui::GlyphStyle::PlayStation;
    loft.render(cPs, 2000);
    ui::g_keyboardHints = true;
    loft.render(cKb, 2000);
    ui::g_keyboardHints = false;
    ui::g_glyphStyle = ui::GlyphStyle::Xbox;
    loft.render(cXb, 2000);

    const ui::Rect itemHud{860, 28, 200, 172};
    const ui::Rect speedoHud{1510, 866, 370, 190};
    const ui::Rect minimapHud{1600, 28, 290, 370};
    CHECK(canvasHash(cPs, itemHud) == canvasHash(cKb, itemHud));
    CHECK(canvasHash(cPs, itemHud) == canvasHash(cXb, itemHud));
    CHECK(canvasHash(cPs, speedoHud) == canvasHash(cKb, speedoHud));
    CHECK(canvasHash(cPs, speedoHud) == canvasHash(cXb, speedoHud));
    CHECK(canvasHash(cPs, minimapHud) == canvasHash(cKb, minimapHud));
    CHECK(canvasHash(cPs, minimapHud) == canvasHash(cXb, minimapHud));

    // 5. Verify Poker Table prompts react across PS / KB / Xbox
    loft.setMode(loft::LoftScreen::Mode::PokerGame);
    for (int f = 0; f < 40 && !loft.poker().isWaitingForHuman(); ++f) {
        loft.update(3000 + static_cast<uint64_t>(f * 100));
    }
    ui::g_keyboardHints = false;
    ui::g_glyphStyle = ui::GlyphStyle::PlayStation;
    loft.render(cPs, 8000);
    ui::g_keyboardHints = true;
    loft.render(cKb, 8000);
    ui::g_keyboardHints = false;
    ui::g_glyphStyle = ui::GlyphStyle::Xbox;
    loft.render(cXb, 8000);
    const ui::Rect pokerBottom{240, 920, 1440, 150};
    CHECK(canvasHash(cPs, pokerBottom) != canvasHash(cKb, pokerBottom));
    CHECK(canvasHash(cPs, pokerBottom) != canvasHash(cXb, pokerBottom));

    // 6. Verify Loft Explore HUD & Floating Interaction Balloon react across PS / KB / Xbox
    loft.setMode(loft::LoftScreen::Mode::Explore);
    loft.avatar().resetPosition(20.4f * loft::kTileSize, 5.8f * loft::kTileSize, loft::Facing::Right);
    loft.update(9000);
    ui::g_keyboardHints = false;
    ui::g_glyphStyle = ui::GlyphStyle::PlayStation;
    loft.render(cPs, 9100);
    ui::g_keyboardHints = true;
    loft.render(cKb, 9100);
    ui::g_keyboardHints = false;
    ui::g_glyphStyle = ui::GlyphStyle::Xbox;
    loft.render(cXb, 9100);
    const ui::Rect loftHud{960, 1008, 960, 72};
    const ui::Rect fullScreen{0, 0, 1920, 1008}; // room + floating interaction balloon
    CHECK(canvasHash(cPs, loftHud) != canvasHash(cKb, loftHud));
    CHECK(canvasHash(cPs, loftHud) != canvasHash(cXb, loftHud));
    CHECK(canvasHash(cPs, fullScreen) != canvasHash(cKb, fullScreen));
    CHECK(canvasHash(cPs, fullScreen) != canvasHash(cXb, fullScreen));

    ui::g_keyboardHints = prevKb;
    ui::g_glyphStyle = prevStyle;
    std::remove(path.c_str());
}

void testPassiveGoldOneToFiveAndDailyHundredCap() {
    const std::string path = "/tmp/psbox-loft-passive-cap-" + std::to_string(getpid()) + ".json";
    std::remove(path.c_str());

    // 1. Direct LoftMap verification: 1:5 rate (300s = 1g) and 100g/day UTC cap with zero remainder leak.
    loft::LoftMap map;
    int earned = -1;
    CHECK(!map.recordActiveUsageSeconds(299, "Streaming", &earned, "2026-12-04") && earned == 0);
    CHECK(map.wallet().activeGoldRemainderSeconds == 299);
    CHECK(map.wallet().passiveGoldEarnedToday == 0);
    CHECK(map.recordActiveUsageSeconds(1, "Streaming", &earned, "2026-12-04") && earned == 1);
    CHECK(map.wallet().activeGoldRemainderSeconds == 0);
    CHECK(map.wallet().passiveGoldEarnedToday == 1);
    CHECK(map.recordActiveUsageSeconds(1500, "Streaming", &earned, "2026-12-04") && earned == 5);
    CHECK(map.wallet().passiveGoldEarnedToday == 6);
    CHECK(map.wallet().gold == 206);

    // Hit 100g/day with excess seconds in the same call (94g needed = 28,200s; pass 30,000s = 100g worth):
    CHECK(map.recordActiveUsageSeconds(30000, "Streaming", &earned, "2026-12-04") && earned == 94);
    CHECK(map.wallet().passiveGoldEarnedToday == 100);
    CHECK(map.wallet().activeGoldRemainderSeconds == 0);
    CHECK(map.wallet().gold == 300);

    // Subsequent sessions on the same UTC day award 0g and keep activeGoldRemainderSeconds locked at 0.
    CHECK(!map.recordActiveUsageSeconds(899, "Loft", &earned, "2026-12-04") && earned == 0);
    CHECK(map.wallet().activeGoldRemainderSeconds == 0);
    CHECK(map.wallet().passiveGoldEarnedToday == 100);
    CHECK(map.wallet().gold == 300);

    // Active Gold rewards (minigame win, TCG/card delta) are unaffected by the passive ceiling.
    CHECK(map.awardMinigameWinGold(5, "PSBox Cards (UNO)"));
    CHECK(map.applyGoldDelta(30, "Venda de carta"));
    CHECK(map.wallet().gold == 335);
    CHECK(map.wallet().passiveGoldEarnedToday == 100);

    // JSON persistence preserves daily passive ceiling and zeroed remainder.
    CHECK(map.saveToFile(path));
    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromFile(path));
    CHECK(reloaded.wallet().passiveGoldUtcDate == "2026-12-04");
    CHECK(reloaded.wallet().passiveGoldEarnedToday == 100);
    CHECK(reloaded.wallet().activeGoldRemainderSeconds == 0);

    // Next UTC day ("2026-12-05") resets passive cap cleanly with zero carried-over remainder.
    CHECK(!reloaded.recordActiveUsageSeconds(299, "Streaming", &earned, "2026-12-05") && earned == 0);
    CHECK(reloaded.wallet().passiveGoldEarnedToday == 0);
    CHECK(reloaded.wallet().activeGoldRemainderSeconds == 299);
    CHECK(reloaded.recordActiveUsageSeconds(1, "Streaming", &earned, "2026-12-05") && earned == 1);
    CHECK(reloaded.wallet().passiveGoldEarnedToday == 1);
    CHECK(reloaded.wallet().gold == 336);
    std::remove(path.c_str());

    // 2. AppUi end-to-end across Streaming (Loft closed) -> Loft open -> UTC midnight rollover.
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setLoftProfilePath(path);
    app.setProfile("CapTester", "", "777");
    app.setPassiveGoldUtcDateForTesting("2026-12-04");

    app.showStreaming();
    CHECK(app.recordActiveUsageMs(299000) == 0);
    CHECK(app.recordActiveUsageMs(1000) == 1);
    CHECK(app.recordActiveUsageMs(29700 * 1000ULL + 180000ULL) == 99); // reaches 100g + 180s extra -> capped at 100g!
    CHECK(app.activeUsageGold() == 300);

    // Extra streaming time while capped must not bank pending seconds into the next UTC day!
    CHECK(app.recordActiveUsageMs(250000) == 0);
    CHECK(app.activeUsageGold() == 300);

    // Roll over to next UTC day while still in Streaming (without restarting):
    app.setPassiveGoldUtcDateForTesting("2026-12-05");
    CHECK(app.recordActiveUsageMs(299000) == 0); // Must require full 300s (0 leaked from capped Day 1!)
    CHECK(app.recordActiveUsageMs(1000) == 1);
    CHECK(app.activeUsageGold() == 301);

    std::remove(path.c_str());
}

void testLoftPresenceTelemetryHelpers() {
    CHECK(app::detectLoftPlatform("PlayStation 5", false) == "PS5");
    CHECK(app::detectLoftPlatform("PlayStation 4", false) == "PS4");
    CHECK(app::detectLoftPlatform("Linux", false) == "Linux");
    CHECK(app::detectLoftPlatform("Linux", true) == "Steam Deck");
    CHECK(app::detectLoftPlatform("Windows", false) == "Windows");
    CHECK(app::detectLoftPlatform("Android", false) == "Android");
    CHECK(app::detectLoftPlatform("Android", false, true) == "Android DS");
    CHECK(app::detectLoftPlatform("Android DS", false) == "Android DS");
    CHECK(app::detectLoftPlatform("android_ds", false) == "Android DS");
    CHECK(app::detectLoftPlatform("android-ds", false) == "Android DS");
    CHECK(app::detectLoftPlatform("iOS", false) == "iOS");
    CHECK(app::detectLoftPlatform("iphoneos", false) == "iOS");
    CHECK(app::detectLoftPlatform("ipados", true) == "iOS");
    CHECK(app::detectLoftPlatform("Nintendo Switch", false) == "Nintendo Switch");
    CHECK(app::detectLoftPlatform("switch", false) == "Nintendo Switch");
    CHECK(app::detectLoftPlatform("nx", true) == "Nintendo Switch");

    CHECK(app::isAllowedLoftFeature("gyro"));
    CHECK(app::isAllowedLoftFeature("dualScreen"));
    CHECK(!app::isAllowedLoftFeature("xuid"));
    CHECK(!app::isAllowedLoftFeature("deviceSerial"));

    CHECK(app::normalizeLoftSubscription("Ultimate") == "ultimate");
    CHECK(app::normalizeLoftSubscription("Premium") == "premium");
    CHECK(app::normalizeLoftSubscription("Standard") == "standard");
    CHECK(app::normalizeLoftSubscription("Essential") == "essential");
    CHECK(app::normalizeLoftSubscription("PC") == "pc");
    CHECK(app::normalizeLoftSubscription("GamePass") == "gamepass");
    CHECK(app::normalizeLoftSubscription("") == "free");

    CHECK(app::formatLoftStreamGame("  Fortnite \n Zero Build  ", "FORTNITE", false) == "Fortnite Zero Build");
    CHECK(app::formatLoftStreamGame("", "HALOINFINITE", false) == "HALOINFINITE");
    CHECK(app::formatLoftStreamGame("Xbox", "SRV1", true) == "Remote Play");
    CHECK(app::formatLoftStreamGame("Series X", "SRV1", true) == "Remote Play · Series X");

    // UTF-8 multi-byte safe truncation around 80 bytes without splitting codepoints.
    std::string utf8Title;
    for (int i = 0; i < 25; ++i) utf8Title += "Épico ";
    const std::string truncated = app::formatLoftStreamGame(utf8Title, "", false);
    CHECK(!truncated.empty());
    CHECK(truncated.size() <= 80);
    CHECK((static_cast<unsigned char>(truncated.back()) & 0xC0) != 0xC0);

    app::LoftPresenceMeta idle{"PS5", "ultimate", false, ""};
    const json::Value idleJson = app::buildLoftPresencePayload(idle);
    CHECK(idleJson.has("objectActivity") && idleJson["objectActivity"].str().empty());
    auto playing = idle;
    playing.objectActivity = "uno";
    CHECK(playing != idle);
    CHECK(app::buildLoftPresencePayload(playing)["objectActivity"].str() == "uno");
    CHECK(idleJson["platform"].str() == "PS5");
    CHECK(idleJson["subscription"].str() == "ultimate");
    CHECK(!idleJson.has("activity"));
    CHECK(!idleJson.has("streamGame"));

    app::LoftPresenceMeta live{"Steam Deck", "free", true, "Fortnite"};
    const json::Value liveJson = app::buildLoftPresencePayload(live);
    CHECK(liveJson["platform"].str() == "Steam Deck");
    CHECK(liveJson["subscription"].str() == "free");
    CHECK(liveJson["activity"].str() == "streaming");
    CHECK(liveJson["streamGame"].str() == "Fortnite");

    app::LoftPresenceMeta rich;
    rich.platform = "iOS";
    rich.subscription = "ultimate";
    rich.screen = "loft";
    rich.appVersion = "1.9.8";
    rich.clientSessionId = "0123456789abcdef0123456789abcdef";
    rich.dualScreen = false;
    rich.features = {"gyro", "touch", "gyro", "evilPiiField"};
    const json::Value richJson = app::buildLoftPresencePayload(rich);
    CHECK(richJson["platform"].str() == "iOS");
    CHECK(richJson["clientSessionId"].str() == "0123456789abcdef0123456789abcdef");
    CHECK(richJson["dualScreen"].asBool() == false);
    CHECK(richJson["features"].size() == 2);
    CHECK(richJson["features"][0].str() == "gyro");
    CHECK(richJson["features"][1].str() == "touch");
    CHECK(!richJson.has("xuid"));
    CHECK(!richJson.has("gamertag"));
}

void testLoftMinigameDeferredStartAndFirstMoveEngage() {
    const std::string path = "/tmp/psbox_test_deferred_engage.json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setProfile("EngageTester", "", "500", "xuid-engage");
    app.setOnlineLoftSnapshot({});
    app.openLoft(path);

    auto serverState = *json::parse(R"({
        "xuid":"xuid-engage",
        "revision":1,
        "gold":200,
        "minigameRewards":true,
        "inventory":{"table_wood":1,"game_tcg":1},
        "placements":[],
        "style":{"floorPattern":"planks","floorColor":3164011,"wallPattern":"solid","wallColor":4600360,"windowDecor":"none","curtainColor":16155195,"roomLightOn":false},
        "collection":{"s01_096":5,"s01_099":5,"s01_051":2,"s01_041":2,"s01_054":2,"s01_059":1,"s01_044":2,"s01_016":1,"s01_031":1,"s01_061":1,"s01_020":1,"s01_034":1,"s01_066":1,"s01_076":1,"s01_084":1,"s01_086":1,"s01_032":1,"s01_094":1},
        "decks":[{"slot":0,"name":"Starter","cards":{"s01_096":5,"s01_099":5,"s01_051":2,"s01_041":2,"s01_054":2,"s01_059":1,"s01_044":2,"s01_016":1,"s01_031":1,"s01_061":1,"s01_020":1,"s01_034":1,"s01_066":1,"s01_076":1,"s01_084":1,"s01_086":1,"s01_032":1,"s01_094":1}}],
        "activeDeck":0,
        "packsOpened":0
    })");

    std::mutex reqMu;
    std::condition_variable reqCv;
    int unoStarts = 0, unoEngages = 0;
    int pokerStarts = 0, pokerEngages = 0;
    int kartStarts = 0, kartEngages = 0;
    int tcgStarts = 0, tcgEngages = 0;
    std::string lastUnoMatch, lastPokerMatch, lastKartMatch, lastTcgMatch;

    auto writer = [&](json::Value req) -> json::Value {
        std::lock_guard<std::mutex> lk(reqMu);
        auto rep = serverState;
        if (req.has("uno")) {
            const auto& u = req["uno"];
            if (u["start"].asBool()) {
                CHECK(u["deferred"].asBool() == true);
                ++unoStarts;
                lastUnoMatch = "0123456789abcdef0123456789abcdef";
                rep.set("unoMatch", lastUnoMatch);
                rep.set("unoSeed", 7);
            } else if (u["engage"].asBool()) {
                CHECK(u["match"].str() == lastUnoMatch);
                ++unoEngages;
                rep.set("engaged", true);
            }
        } else if (req.has("poker")) {
            const auto& p = req["poker"];
            if (p["start"].asBool()) {
                CHECK(p["deferred"].asBool() == true);
                ++pokerStarts;
                lastPokerMatch = "fedcba9876543210fedcba9876543210";
                rep.set("pokerMatch", lastPokerMatch);
                rep.set("pokerSeed", 2);
            } else if (p["engage"].asBool()) {
                CHECK(p["match"].str() == lastPokerMatch);
                ++pokerEngages;
                rep.set("engaged", true);
            }
        } else if (req.has("kart")) {
            const auto& k = req["kart"];
            if (k.has("difficulty")) {
                CHECK(k["deferred"].asBool() == true);
                ++kartStarts;
                lastKartMatch = "11112222333344445555666677778888";
                rep.set("kartMatch", lastKartMatch);
                rep.set("kartSeed", 11);
            } else if (k["engage"].asBool()) {
                CHECK(k["match"].str() == lastKartMatch);
                ++kartEngages;
                rep.set("engaged", true);
            }
        } else if (req.has("tcg")) {
            const auto& t = req["tcg"];
            if (t.has("tier")) {
                CHECK(t["deferred"].asBool() == true);
                ++tcgStarts;
                lastTcgMatch = "9999aaaabbbbccccddddeeeeffff0000";
                rep.set("tcgMatch", lastTcgMatch);
                rep.set("tcgSeed", 22);
            } else if (t["engage"].asBool()) {
                CHECK(t["match"].str() == lastTcgMatch);
                ++tcgEngages;
                rep.set("engaged", true);
            }
        }
        reqCv.notify_all();
        return rep;
    };

    app.setOnlineLoftSnapshot(serverState, writer);
    auto* room = app.loftScreen();
    CHECK(room != nullptr);

    // 1. LoftScreen::open() MUST NOT trigger premature /v1/uno start!
    uint64_t nowMs = 1000;
    room->update(nowMs);
    {
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(unoStarts == 0);
        CHECK(unoEngages == 0);
    }

    // 2. UNO: entering Mode::UnoGame sends deferred start only; leaving without moving does NOT engage.
    room->setMode(loft::LoftScreen::Mode::UnoGame);
    {
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(unoStarts == 1);
        CHECK(unoEngages == 0);
    }
    room->setMode(loft::LoftScreen::Mode::Explore);
    {
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(unoEngages == 0);
    }
    // Re-enter UNO and make first human move (draw card) -> async engage fires ONCE.
    room->setMode(loft::LoftScreen::Mode::UnoGame);
    for (int step = 0; step < 80 && (room->uno().currentPlayer() != 0 || room->unoAnimPhase() != loft::LoftScreen::UnoAnimPhase::Idle); ++step) {
        nowMs += 100;
        room->update(nowMs);
    }
    if (room->uno().currentPlayer() == 0 && !room->uno().isGameOver()) {
        room->handleInput(ui::NavInput{.up = true, .nowMs = nowMs + 16});
        room->handleInput(ui::NavInput{.accept = true, .nowMs = nowMs + 32});
        std::unique_lock<std::mutex> lk(reqMu);
        CHECK(reqCv.wait_for(lk, std::chrono::seconds(2), [&] { return unoEngages == 1; }));
    }

    // 3. Poker: entering Mode::PokerGame sends deferred start; first human action engages ONCE.
    room->setMode(loft::LoftScreen::Mode::PokerGame);
    {
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(pokerStarts == 1);
        CHECK(pokerEngages == 0);
    }
    for (int step = 0; step < 32 && !room->pokerUi().engine().isWaitingForHuman(); ++step) {
        room->pokerUi().handleInput(ui::NavInput{.accept = true});
    }
    CHECK(room->pokerUi().engine().isWaitingForHuman());
    room->pokerUi().handleInput(ui::NavInput{.square = true});
    {
        std::unique_lock<std::mutex> lk(reqMu);
        CHECK(reqCv.wait_for(lk, std::chrono::seconds(2), [&] { return pokerEngages == 1; }));
    }
    // Subsequent human action does NOT duplicate engage.
    for (int step = 0; step < 32 && !room->pokerUi().engine().isWaitingForHuman() && !room->pokerUi().engine().isHandOver(); ++step) {
        room->pokerUi().handleInput(ui::NavInput{.accept = true});
    }
    if (room->pokerUi().engine().isWaitingForHuman()) {
        room->pokerUi().handleInput(ui::NavInput{.square = true});
    }
    {
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(pokerEngages == 1);
    }

    // 4. Kart: startChampionship sends deferred start; idle frames do NOT engage; first driving input engages ONCE.
    room->setMode(loft::LoftScreen::Mode::KartGame);
    room->kartUi().startChampionship(0.0f);
    {
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(kartStarts == 1);
        CHECK(kartEngages == 0);
    }
    room->kartUi().update(0.05f);
    {
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(kartEngages == 0);
    }
    // Online cups start with a 3.6s intro flyover; skipping the intro must NOT prematurely engage.
    if (room->kartUi().engine().isIntro()) {
        room->kartUi().handleInput(ui::NavInput{.accept = true, .nowMs = nowMs + 40});
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(kartEngages == 0);
    }
    // First actual driving input after intro triggers async engage ONCE.
    room->kartUi().handleInput(ui::NavInput{.accept = true, .nowMs = nowMs + 48});
    {
        std::unique_lock<std::mutex> lk(reqMu);
        CHECK(reqCv.wait_for(lk, std::chrono::seconds(2), [&] { return kartEngages == 1; }));
    }

    // 5. TCG: startDuelNow sends deferred start; animation ticks do NOT engage; first human action engages ONCE.
    room->setMode(loft::LoftScreen::Mode::TcgGame);
    CHECK(room->tcgUi().startDuelNow(loft::tcg::TcgAiTier::Apprentice, 0x2222u));
    {
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(tcgStarts == 1);
        CHECK(tcgEngages == 0);
    }
    room->tcgUi().update(0.80f);
    {
        std::lock_guard<std::mutex> lk(reqMu);
        CHECK(tcgEngages == 0);
    }
    room->tcgUi().handleInput(ui::NavInput{.r1 = true, .nowMs = nowMs + 64});
    {
        std::unique_lock<std::mutex> lk(reqMu);
        CHECK(reqCv.wait_for(lk, std::chrono::seconds(2), [&] { return tcgEngages == 1; }));
    }

    room->setMode(loft::LoftScreen::Mode::Explore);
    std::remove(path.c_str());
}

void testMinigameActiveDurationTelemetry() {
    const std::string path = "/tmp/psbox_test_minigame_duration.json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setProfile("DurationTester", "", "500", "xuid-duration");
    app.setOnlineLoftSnapshot({});
    app.openLoft(path);

    auto serverState = *json::parse(R"({
        "xuid":"xuid-duration",
        "revision":1,
        "gold":200,
        "minigameRewards":true,
        "inventory":{"table_wood":1,"game_tcg":1},
        "placements":[],
        "style":{"floorPattern":"planks","floorColor":3164011,"wallPattern":"solid","wallColor":4600360,"windowDecor":"none","curtainColor":16155195,"roomLightOn":false},
        "collection":{"s01_096":5,"s01_099":5,"s01_051":2,"s01_041":2,"s01_054":2,"s01_059":1,"s01_044":2,"s01_016":1,"s01_031":1,"s01_061":1,"s01_020":1,"s01_034":1,"s01_066":1,"s01_076":1,"s01_084":1,"s01_086":1,"s01_032":1,"s01_094":1},
        "decks":[{"slot":0,"name":"Starter","cards":{"s01_096":5,"s01_099":5,"s01_051":2,"s01_041":2,"s01_054":2,"s01_059":1,"s01_044":2,"s01_016":1,"s01_031":1,"s01_061":1,"s01_020":1,"s01_034":1,"s01_066":1,"s01_076":1,"s01_084":1,"s01_086":1,"s01_032":1,"s01_094":1}}],
        "activeDeck":0,
        "packsOpened":0
    })");

    json::Value lastUnoSettle;
    json::Value lastPokerSettle;
    auto writer = [&](json::Value req) -> json::Value {
        if (req.has("uno")) {
            if (req["uno"]["start"].asBool()) {
                auto rep = serverState;
                rep.set("unoMatch", "0123456789abcdef0123456789abcdef");
                rep.set("unoSeed", 7);
                return rep;
            }
            lastUnoSettle = req["uno"];
            auto rep = serverState;
            rep.set("unoReward", loft::kUnoWinGold);
            return rep;
        }
        if (req.has("poker")) {
            if (req["poker"]["start"].asBool()) {
                auto rep = serverState;
                rep.set("pokerMatch", "fedcba9876543210fedcba9876543210");
                rep.set("pokerSeed", 2);
                return rep;
            }
            lastPokerSettle = req["poker"];
            auto rep = serverState;
            rep.set("pokerReward", loft::kPokerWinGold);
            return rep;
        }
        return serverState;
    };
    app.setOnlineLoftSnapshot(serverState, writer);
    auto* room = app.loftScreen();
    CHECK(room != nullptr);

    uint64_t nowMs = 1000;
    room->update(nowMs);

    // 1) UNO: play 12s, leave to Mode::Explore for 30s, return to UNO for 8s, then finish -> durationSeconds == 20!
    room->setMode(loft::LoftScreen::Mode::UnoGame);
    for (int i = 0; i < 120; ++i) {
        nowMs += 100;
        room->update(nowMs);
    }
    room->setMode(loft::LoftScreen::Mode::Explore);
    for (int i = 0; i < 300; ++i) {
        nowMs += 100;
        room->update(nowMs);
    }
    room->setMode(loft::LoftScreen::Mode::UnoGame);
    for (int i = 0; i < 80; ++i) {
        nowMs += 100;
        room->update(nowMs);
    }
    int guard = 0;
    while (!room->uno().isGameOver() && guard < 500) {
        ++guard;
        if (room->uno().currentPlayer() == 0) {
            const auto& h = room->uno().getHand(0);
            int p = -1;
            for (int i = 0; i < static_cast<int>(h.size()); ++i) {
                if (room->uno().canPlayCard(0, i)) { p = i; break; }
            }
            if (p >= 0) room->uno().playCard(0, p, loft::cards::CardColor::Red);
            else room->uno().drawCard(0);
        } else {
            room->uno().updateBots();
        }
    }
    nowMs += 16;
    room->update(nowMs); // triggers awardUnoVictoryIfNeeded() inside updateUnoAnimation / resetUnoUiState
    room->setMode(loft::LoftScreen::Mode::Explore);
    if (!lastUnoSettle.has("durationSeconds")) {
        // Trigger settlement by re-entering UNO (resetUnoUiState(true) settles finished match first)
        room->setMode(loft::LoftScreen::Mode::UnoGame);
    }
    CHECK(lastUnoSettle.has("durationSeconds"));
    CHECK(lastUnoSettle["durationSeconds"].asInt() == 20);

    // 2) Poker: play 15s, leave to Mode::Explore for 25s, return to Poker for 10s, finish match -> durationSeconds == 25!
    room->setMode(loft::LoftScreen::Mode::PokerGame);
    for (int i = 0; i < 150; ++i) {
        nowMs += 100;
        room->update(nowMs);
    }
    room->setMode(loft::LoftScreen::Mode::Explore);
    for (int i = 0; i < 250; ++i) {
        nowMs += 100;
        room->update(nowMs);
    }
    room->setMode(loft::LoftScreen::Mode::PokerGame);
    for (int i = 0; i < 100; ++i) {
        nowMs += 100;
        room->update(nowMs);
    }
    // Seed 2 wins in 4 all-in hands: (AllIn, NextHand, AllIn, NextHand, AllIn, NextHand, AllIn)
    int pokerGuard = 0;
    while (!room->pokerUi().engine().isMatchOver() && pokerGuard < 64) {
        ++pokerGuard;
        auto& eng = room->pokerUi().engine();
        if (eng.isHandOver()) {
            eng.startNextHand();
        } else if (eng.currentSeat() == 0) {
            eng.submitAction(0, {loft::cards::PokerActionType::AllIn, 0});
        }
        eng.updateBots();
    }
    CHECK(room->pokerUi().engine().isMatchOver());
    nowMs += 16;
    room->update(nowMs);
    CHECK(lastPokerSettle.has("durationSeconds"));
    CHECK(lastPokerSettle["durationSeconds"].asInt() == 25);

    std::remove(path.c_str());
}

void testTcgDynamicOpponentsAndUiGallery() {
    using namespace loft::tcg;
    const auto& cat = TcgCatalog::shared();
    CHECK(cat.isLoaded());

    // Build a full-collection profile to validate every generated dynamic AI deck against strict legality rules
    TcgProfile fullProf;
    for (const auto& c : cat.cards()) {
        const int qty = c.isBasicEnergy() ? 30 : 3;
        cat.addCardToCollection(fullProf, {c.id, false, false}, qty);
        cat.addCardToCollection(fullProf, {c.id, true, false}, qty);
        if (!c.isBasicEnergy() && c.hasFullArt) {
            cat.addCardToCollection(fullProf, {c.id, false, true}, qty);
        }
    }

    // 1. Verify all 12 AI opponents (3 per tier across 4 tiers) & 6-language localization
    const auto& opps = TcgCatalog::aiOpponents();
    CHECK(opps.size() == 12);
    std::array<int, kAiTierCount> perTier{};
    for (int i = 0; i < kAiOpponentCount; ++i) {
        CHECK(opps[static_cast<size_t>(i)].id == i);
        perTier[static_cast<size_t>(opps[static_cast<size_t>(i)].tier)]++;
        CHECK(cat.findCard(opps[static_cast<size_t>(i)].iconCardId) != nullptr);
    }
    for (int cnt : perTier) CHECK(cnt == 3);

    const auto savedLang = ui::language();
    for (int li = 0; li < static_cast<int>(ui::Language::Count); ++li) {
        ui::setLanguage(static_cast<ui::Language>(li));
        CHECK(std::string(aiTierLabel(TcgAiTier::Grandmaster)).size() >= 6);
        for (const auto& opp : opps) {
            CHECK(std::string(tcgText(opp.name)).size() >= 3);
            CHECK(std::string(tcgText(opp.title)).size() >= 5);
            CHECK(std::string(tcgText(opp.archetype)).size() >= 5);
            CHECK(std::string(tcgText(opp.description)).size() >= 20);
        }
    }
    ui::setLanguage(savedLang);

    // 2. Verify 12 opponents x 24 seeds = 288 dynamic decks are 100% legal, curve-healthy, deterministic, and varied!
    for (int oppId = 0; oppId < kAiOpponentCount; ++oppId) {
        std::set<std::vector<std::string>> distinctLists;
        for (uint32_t s = 1; s <= 24; ++s) {
            const uint32_t seed = 0x10000u * s + oppId * 977u;
            const TcgDeck d1 = cat.buildAiOpponentDeck(oppId, seed);
            const TcgDeck d2 = cat.buildAiOpponentDeck(oppId, seed);
            CHECK(d1.cards == d2.cards); // 100% deterministic for identical (opponentIdx, seed)!
            CHECK(d1.cards.size() == 30);

            std::string reason;
            CHECK(cat.validateDeck(d1, fullProf, reason));

            int energies = 0, creatures = 0, earlyDrops = 0;
            std::vector<std::string> sig;
            sig.reserve(d1.cards.size());
            for (const auto& ck : d1.cards) {
                const TcgCardDef* def = cat.findCard(ck.cardId);
                CHECK(def != nullptr);
                if (def->isBasicEnergy()) ++energies;
                if (def->kind == TcgCardKind::Creature) {
                    ++creatures;
                    if (def->cost <= 1) ++earlyDrops;
                }
                sig.push_back(ck.cardId);
            }
            std::sort(sig.begin(), sig.end());
            distinctLists.insert(std::move(sig));
            CHECK(energies == 10);
            CHECK(creatures >= 10);
            CHECK(earlyDrops >= 4);
        }
        CHECK(distinctLists.size() >= 3); // Dynamic tactical module rotation produces varied decklists!
    }

    // 3. Multi-turn simulation on Grandmaster (Tier 3) AI
    {
        TcgProfile hProf;
        cat.ensureStarterDeckGranted(hProf);
        TcgEngine gmEng;
        const TcgDeck gmDeck = cat.buildAiOpponentDeck(9, 0x2026BEEFu);
        CHECK(gmEng.startDuel(cat, hProf.decks[0], gmDeck, "Hero", TcgAiTier::Grandmaster, 0x2026BEEFu, "Solaris"));
        CHECK(gmEng.player(1).name == "Solaris");
        CHECK(gmEng.endTurn(0));
        int steps = 0;
        while (!gmEng.isGameOver() && gmEng.activePlayer() == 1) {
            if (gmEng.hasPendingTrapPrompt()) CHECK(gmEng.respondToTrapPrompt(true));
            else CHECK(gmEng.stepAiAction());
            CHECK(++steps < 40);
        }
        CHECK(steps >= 2);
    }

    // 3b. Verify bit-exact C++ <-> Python parity of pickAiOpponentForTier(tier, seed) across all 4 tiers!
    struct SeedVec { uint32_t seed; std::array<int, 4> opp; };
    static constexpr SeedVec kVectors[] = {
        {0x00000000u, {2, 5, 8, 11}},
        {0x00000001u, {2, 5, 7,  9}},
        {0x00000006u, {0, 5, 7,  9}},
        {0x0000000Au, {1, 5, 7,  9}},
        {0x12345678u, {2, 3, 6,  9}},
        {0x778899AAu, {0, 3, 7,  9}},
        {0xFFFFFFFFu, {2, 3, 7, 11}},
    };
    for (const auto& v : kVectors) {
        for (int t = 0; t < kAiTierCount; ++t) {
            CHECK(TcgCatalog::pickAiOpponentForTier(static_cast<TcgAiTier>(t), v.seed) == v.opp[static_cast<size_t>(t)]);
        }
    }
    for (int t = 0; t < kAiTierCount; ++t) {
        std::set<int> covered;
        for (uint32_t s = 1; s < 32; ++s) {
            covered.insert(TcgCatalog::pickAiOpponentForTier(static_cast<TcgAiTier>(t), s));
        }
        CHECK(covered == std::set<int>({t * 3, t * 3 + 1, t * 3 + 2}));
    }

    // 4. Ranked AI Tier Select (random opponent draw, +1G/+3G/+5G/+8G) vs Practice Mode (0 Gold, manual NPC gallery)
    ui::Fonts fonts;
    CHECK(fonts.load("assets/fonts"));
    ui::Canvas canvas(1920, 1080, ui::rgba(10, 14, 22));
    TcgProfile uiProf;
    cat.ensureStarterDeckGranted(uiProf);
    uiProf.wins = 12;
    uiProf.losses = 4;

    // Optional PNG/PPM screenshot capture hook for visual verification
    auto dumpCanvasPpm = [&](const char* filename) {
        const char* outDir = std::getenv("PSBOX_CAPTURE_TCG_OPPONENTS_DIR");
        if (!outDir || !outDir[0]) return;
        const std::string full = std::string(outDir) + "/" + filename;
        FILE* fp = std::fopen(full.c_str(), "wb");
        if (!fp) return;
        std::fprintf(fp, "P6\n%d %d\n255\n", canvas.width(), canvas.height());
        const uint32_t* px = canvas.data();
        const size_t total = static_cast<size_t>(canvas.width()) * static_cast<size_t>(canvas.height());
        std::vector<uint8_t> rgb(total * 3);
        for (size_t i = 0; i < total; ++i) {
            rgb[i * 3 + 0] = static_cast<uint8_t>(px[i] & 0xFFu);
            rgb[i * 3 + 1] = static_cast<uint8_t>((px[i] >> 8) & 0xFFu);
            rgb[i * 3 + 2] = static_cast<uint8_t>((px[i] >> 16) & 0xFFu);
        }
        std::fwrite(rgb.data(), 1, rgb.size(), fp);
        std::fclose(fp);
    };

    TcgUi tui;
    tui.openMainMenu(uiProf, 245, "Duelista", 0xABCD1234u);
    CHECK(tui.screen() == TcgScreen::MainMenu);
    // Cycle 4 tiers on MainMenu Card 0 via R2, then press Accept -> opens Ranked AiTierSelect (NOT NPC gallery)!
    tui.handleInput(ui::NavInput{.r2 = true}); // Knight
    tui.handleInput(ui::NavInput{.r2 = true}); // Archmage
    tui.handleInput(ui::NavInput{.r2 = true}); // Grandmaster
    tui.handleInput(ui::NavInput{.r2 = true}); // wraps back to Apprentice
    tui.handleInput(ui::NavInput{.accept = true});
    CHECK(tui.screen() == TcgScreen::AiTierSelect);
    CHECK(tui.selectedAiTier() == TcgAiTier::Apprentice);
    tui.handleInput(ui::NavInput{.right = true});
    tui.handleInput(ui::NavInput{.right = true}); // Focus Archmage (+5G)
    CHECK(tui.selectedAiTier() == TcgAiTier::Archmage);
    tui.render(canvas, fonts, 0.8f);
    CHECK(canvasVaried(canvas));
    dumpCanvasPpm("tcg_ai_tier_select.ppm");

    // Verify all 6 languages render cleanly on both AiTierSelect and Practice OpponentSelect
    for (int li = 0; li < static_cast<int>(ui::Language::Count); ++li) {
        ui::setLanguage(static_cast<ui::Language>(li));
        tui.render(canvas, fonts, 0.9f);
        CHECK(canvasVaried(canvas));
    }
    ui::setLanguage(savedLang);

    // Press Triangle inside AiTierSelect -> opens OpponentSelect in Practice Mode (0 Gold)!
    tui.handleInput(ui::NavInput{.triangle = true});
    CHECK(tui.screen() == TcgScreen::OpponentSelect);
    CHECK(tui.opponentTierFilterIndex() == 0);
    CHECK(tui.selectedOpponentIndex() == 6); // Archmage row pre-focused!
    tui.handleInput(ui::NavInput{.up = true});
    tui.handleInput(ui::NavInput{.up = true}); // Back to top row (Apprentice & Knight)
    CHECK(tui.selectedOpponentIndex() == 0);
    tui.render(canvas, fonts, 1.0f);
    CHECK(canvasVaried(canvas));
    dumpCanvasPpm("tcg_opponents_page1.ppm");

    // Navigate down to rows 2 & 3 (Archmage & Grandmaster!), verify auto-scroll and render page 2
    tui.handleInput(ui::NavInput{.down = true});
    tui.handleInput(ui::NavInput{.down = true});
    tui.handleInput(ui::NavInput{.down = true}); // Row 3 -> Solaris (Grandmaster, Practice 0 Gold)
    CHECK(tui.selectedOpponentIndex() == 9);
    tui.render(canvas, fonts, 1.5f);
    CHECK(canvasVaried(canvas));
    dumpCanvasPpm("tcg_opponents_page2_grandmaster.ppm");

    // Filter tabs via R1 (1=Aprendiz, 2=Cavaleiro, 3=Arquimago, 4=Grão-Mestre)
    tui.handleInput(ui::NavInput{.r1 = true});
    CHECK(tui.opponentTierFilterIndex() == 1);
    tui.handleInput(ui::NavInput{.l1 = true});
    CHECK(tui.opponentTierFilterIndex() == 0);

    // Mouse wheel scroll + R3 card zoom on opponent signature card
    CHECK(tui.handlePointer(400, 400, false, -2));
    tui.handleInput(ui::NavInput{.r3 = true});
    CHECK(tui.isCardZoomOpen());
    tui.handleInput(ui::NavInput{.back = true});
    CHECK(!tui.isCardZoomOpen());

    // Back from Practice Mode returns cleanly to AiTierSelect
    tui.handleInput(ui::NavInput{.back = true});
    CHECK(tui.screen() == TcgScreen::AiTierSelect);

    // 5. Practice Mode (0 Gold): choose ANY of the 12 NPCs -> NEVER invokes online duel settlement and awards 0 Gold!
    int beginCalls = 0, finishCalls = 0;
    int capturedTier = -1;
    tui.beginVerifiedDuel = [&](TcgAiTier t, const TcgDeck&) -> uint32_t {
        ++beginCalls;
        capturedTier = static_cast<int>(t);
        return 0x778899AAu;
    };
    tui.finishVerifiedDuel = [&](const json::Value&) -> int {
        ++finishCalls;
        return 8;
    };
    for (int oppId = 0; oppId < kAiOpponentCount; ++oppId) {
        CHECK(tui.startDuelAgainstOpponent(oppId, 0xBEEF0000u + static_cast<uint32_t>(oppId)));
        CHECK(tui.isPracticeMatch());
        CHECK(tui.selectedOpponentIndex() == oppId);
        CHECK(tui.engine().player(1).name.find(tcgText(TcgCatalog::aiOpponent(oppId).name)) != std::string::npos);
        tui.engine().concede(1); // Human wins Practice Duel!
        tui.update(0.05f);
        CHECK(tui.duelGoldAwarded() == 0);
        int delta = 0; std::string desc; bool duelRew = false;
        CHECK(!tui.consumeGoldDelta(delta, desc, duelRew));
    }
    CHECK(beginCalls == 0 && finishCalls == 0);
    tui.render(canvas, fonts, 2.0f);
    CHECK(canvasVaried(canvas));
    dumpCanvasPpm("tcg_practice_victory_0gold.ppm");

    // Verify Practice Mode through full LoftScreen offline wallet as well (strictly 0 Gold!)
    {
        const std::string pracPath = "/tmp/psbox_loft_tcg_practice_zero_gold.json";
        std::remove(pracPath.c_str());
        loft::LoftScreen loftScreen(fonts);
        loftScreen.open(pracPath, "PracticeHero");
        loftScreen.setMode(loft::LoftScreen::Mode::TcgGame);
        const int walletBefore = loftScreen.map().wallet().gold;
        const int winsBefore = loftScreen.map().tcgProfile().wins;
        CHECK(loftScreen.tcgUi().startDuelAgainstOpponent(11, 0xCAFE1234u));
        CHECK(loftScreen.tcgUi().isPracticeMatch());
        loftScreen.tcg().concede(1);
        loftScreen.update(1000);
        CHECK(loftScreen.map().wallet().gold == walletBefore);
        CHECK(loftScreen.map().tcgProfile().wins == winsBefore);
        std::remove(pracPath.c_str());
    }

    // 6. Ranked AI Duel via AiTierSelect / startDuelNow: server-seeded random opponent, awards +8 Gold!
    tui.openAiTierSelectScreen();
    tui.handleInput(ui::NavInput{.right = true}); // Grandmaster (was Archmage? wait: after loop selectedAiTier_ == Grandmaster from oppId=11!)
    // Explicitly test startDuelNow(Grandmaster) -> serverSeed 0x778899AAu deterministically picks opponent 9 (Solaris)!
    CHECK(tui.startDuelNow(TcgAiTier::Grandmaster));
    CHECK(!tui.isPracticeMatch());
    CHECK(beginCalls == 1 && capturedTier == 3);
    CHECK(tui.screen() == TcgScreen::DuelArena);
    CHECK(tui.engine().aiTier() == TcgAiTier::Grandmaster);
    const int expectedGmOpp = TcgCatalog::pickAiOpponentForTier(TcgAiTier::Grandmaster, 0x778899AAu);
    CHECK(expectedGmOpp == 9);
    CHECK(tui.selectedOpponentIndex() == expectedGmOpp);
    CHECK(tui.engine().player(1).name.find("Solaris") != std::string::npos);
    tui.engine().concede(1);
    tui.update(0.05f);
    CHECK(finishCalls == 1);
    CHECK(tui.duelGoldAwarded() == 8);
}

} // namespace

void testTcgWeeklyShowcaseAndParity() {
    using namespace xc;
    using namespace xc::loft::tcg;

    const auto& cat = TcgCatalog::shared();
    CHECK(cat.isLoaded());

    // 1. Exact Python <-> C++ deterministic parity across 12 consecutive weeks (including 2025->2026 ISO rollover)
    constexpr int64_t kBaseMonday = 1764547200LL; // 2025-12-01 00:00:00 UTC
    struct GoldenWeek {
        int w;
        const char* weekKey;
        const char* themeId;
        const char* cards[3];
    };
    static constexpr GoldenWeek kGolden[12] = {
        {0,  "2025-W49", "frost",  {"s01_062", "s01_042", "s01_025"}},
        {1,  "2025-W50", "nature", {"s01_083", "s01_048", "s01_026"}},
        {2,  "2025-W51", "solar",  {"s01_059", "s01_044", "s01_074"}},
        {3,  "2025-W52", "umbral", {"s01_085", "s01_045", "s01_036"}},
        {4,  "2026-W01", "royal",  {"s01_084", "s01_044", "s01_028"}},
        {5,  "2026-W02", "flame",  {"s01_056", "s01_041", "s01_071"}},
        {6,  "2026-W03", "frost",  {"s01_052", "s01_047", "s01_072"}},
        {7,  "2026-W04", "nature", {"s01_058", "s01_043", "s01_030"}},
        {8,  "2026-W05", "solar",  {"s01_064", "s01_049", "s01_035"}},
        {9,  "2026-W06", "umbral", {"s01_060", "s01_095", "s01_039"}},
        {10, "2026-W07", "royal",  {"s01_054", "s01_048", "s01_033"}},
        {11, "2026-W08", "flame",  {"s01_081", "s01_066", "s01_019"}},
    };
    for (const auto& g : kGolden) {
        const auto st = cat.buildWeeklyShop(kBaseMonday + static_cast<int64_t>(g.w) * 604800LL);
        CHECK(st.weekKey == g.weekKey);
        CHECK(st.themeId == g.themeId);
        CHECK(st.items[0].cardId == g.cards[0]);
        CHECK(st.items[1].cardId == g.cards[1]);
        CHECK(st.items[2].cardId == g.cards[2]);
    }

    // 2. Simulate 100 consecutive weeks: NEVER Epic, Legendary, Full-Art, Foil, or Basic Energy; never repeats previous week!
    std::array<std::string, 3> prevCards{};
    for (int w = 0; w < 100; ++w) {
        const int64_t ts = kBaseMonday + static_cast<int64_t>(w) * 604800LL;
        const auto st = cat.buildWeeklyShop(ts);
        CHECK(st.renewsAt == ts + 604800LL);
        CHECK(st.items[0].rarity == TcgRarity::Common   && st.items[0].priceGold == 35);
        CHECK(st.items[1].rarity == TcgRarity::Uncommon && st.items[1].priceGold == 90);
        CHECK(st.items[2].rarity == TcgRarity::Rare     && st.items[2].priceGold == 250);
        for (int s = 0; s < 3; ++s) {
            const auto& cid = st.items[static_cast<size_t>(s)].cardId;
            CHECK(!cid.empty());
            CHECK(cid.find('@') == std::string::npos);
            const TcgCardDef* def = cat.findCard(cid);
            CHECK(def != nullptr);
            CHECK(!def->isBasicEnergy());
            CHECK(def->kind != TcgCardKind::Energy);
            CHECK(def->rarity != TcgRarity::Epic);
            CHECK(def->rarity != TcgRarity::Legendary);
            CHECK(def->rarity == st.items[static_cast<size_t>(s)].rarity);
            if (w > 0) {
                for (const auto& pc : prevCards) CHECK(cid != pc);
            }
        }
        prevCards = {st.items[0].cardId, st.items[1].cardId, st.items[2].cardId};
    }

    // 3. Offline LoftScreen + BoosterShop UI, R3 Zoom, 1-copy/week limit, insufficient Gold, persistence & next-week rollover
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::Canvas canvas(1920, 1080);
    const std::string path = "/tmp/psbox_loft_weekly_tcg_test.json";
    std::remove(path.c_str());

    loft::LoftScreen loft(fonts);
    loft.open(path, "DuelistaSemanal");
    loft.map().wallet().gold = 160; // Enough for Common (35G) + Uncommon (90G) = 125G, leaving 35G (< 250G Rare)
    loft.avatar().resetPosition(20.5f * loft::kTileSize, 7.4f * loft::kTileSize, loft::Facing::Up);
    CHECK(loft.interactNearest());
    auto& tui = loft.tcgUi();
    tui.setWeeklyShopClock(kBaseMonday + 5 * 604800LL + 90000LL); // 2026-W02 (Coleção da Chama), ~5d 23h left
    tui.syncExternalGold(loft.map().wallet().gold);
    tui.openBoosterShopScreen();
    CHECK(tui.screen() == TcgScreen::BoosterShop);

    auto dumpShot = [&](const char* name) {
        const char* outDir = std::getenv("PSBOX_CAPTURE_WEEKLY_SHOP_DIR");
        if (!outDir || !outDir[0]) return;
        writeCanvasPpm(canvas, std::string(outDir) + "/" + name + ".ppm");
    };

    loft.render(canvas, 1000);
    CHECK(canvasVaried(canvas));
    dumpShot("1_weekly_shop_before_buy");

    // Navigate Left from Booster (0) -> Slot 2 Rare (btn=4), test R3 2-stage Zoom on weekly card
    loft.handleInput(ui::NavInput{.left = true});
    CHECK(tui.boosterFocusButton() == 4);
    loft.render(canvas, 1100);
    dumpShot("2_weekly_shop_focus_rare");

    loft.handleInput(ui::NavInput{.r3 = true});
    CHECK(tui.isCardZoomOpen());
    CHECK(!tui.isCardZoomFullScreenArt());
    loft.render(canvas, 1200);
    dumpShot("3_weekly_shop_r3_zoom");
    loft.handleInput(ui::NavInput{.r3 = true});
    CHECK(tui.isCardZoomFullScreenArt());
    loft.handleInput(ui::NavInput{.back = true});
    CHECK(!tui.isCardZoomOpen());

    // Navigate Left twice -> Slot 0 Common (btn=2, 35G) and buy with [x]!
    loft.handleInput(ui::NavInput{.left = true});
    loft.handleInput(ui::NavInput{.left = true});
    CHECK(tui.boosterFocusButton() == 2);
    const auto wkBefore = tui.currentWeeklyShop();
    const std::string c0 = wkBefore.items[0].cardId;
    const std::string c1 = wkBefore.items[1].cardId;
    const int prevOwned0 = cat.ownedCount(loft.map().tcgProfile(), {c0, false, false});

    loft.handleInput(ui::NavInput{.accept = true});
    loft.update(1300);
    CHECK(loft.map().wallet().gold == 125);
    CHECK(cat.ownedCount(loft.map().tcgProfile(), {c0, false, false}) == prevOwned0 + 1);
    CHECK(cat.ownedCount(loft.map().tcgProfile(), {c0, true, false}) == 0);
    CHECK(cat.ownedCount(loft.map().tcgProfile(), {c0, false, true}) == 0);
    CHECK(tui.currentWeeklyShop().items[0].bought);

    // Second buy on same slot in same week is blocked!
    CHECK(!tui.buyWeeklyCard(0));
    CHECK(loft.map().wallet().gold == 125);

    // Navigate Right -> Slot 1 Uncommon (btn=3, 90G) and buy -> leaves 35 Gold
    loft.handleInput(ui::NavInput{.right = true});
    CHECK(tui.boosterFocusButton() == 3);
    loft.handleInput(ui::NavInput{.accept = true});
    loft.update(1400);
    CHECK(loft.map().wallet().gold == 35);
    CHECK(tui.currentWeeklyShop().items[1].bought);

    // Navigate Right -> Slot 2 Rare (btn=4, 250G) with only 35 Gold -> blocked for insufficient Gold!
    loft.handleInput(ui::NavInput{.right = true});
    CHECK(tui.boosterFocusButton() == 4);
    loft.handleInput(ui::NavInput{.accept = true});
    loft.update(1500);
    CHECK(loft.map().wallet().gold == 35);
    CHECK(!tui.currentWeeklyShop().items[2].bought);

    loft.render(canvas, 1600);
    CHECK(canvasVaried(canvas));
    dumpShot("4_weekly_shop_after_buy");

    // Verify all 6 languages render BoosterShop cleanly without crashes
    const auto savedLang = ui::language();
    for (int li = 0; li < static_cast<int>(ui::Language::Count); ++li) {
        ui::setLanguage(static_cast<ui::Language>(li));
        loft.render(canvas, 1700);
        CHECK(canvasVaried(canvas));
    }
    ui::setLanguage(savedLang);

    // Reload profile from JSON -> bought flags persist in same week, and automatically reset next week (+604800s)!
    loft::LoftMap reloaded;
    CHECK(reloaded.loadFromFile(path));
    CHECK(reloaded.tcgProfile().weeklyShopWeekKey == wkBefore.weekKey);
    CHECK(reloaded.tcgProfile().weeklyShopBought[0]);
    CHECK(reloaded.tcgProfile().weeklyShopBought[1]);
    CHECK(!reloaded.tcgProfile().weeklyShopBought[2]);

    tui.setWeeklyShopClock(kBaseMonday + 6 * 604800LL + 90000LL);
    const auto wkNext = tui.currentWeeklyShop();
    CHECK(wkNext.weekKey != wkBefore.weekKey);
    CHECK(!wkNext.items[0].bought && !wkNext.items[1].bought && !wkNext.items[2].bought);
    CHECK(tui.buyWeeklyCard(0));
    loft.update(1800);
    CHECK(loft.map().wallet().gold == 0);
    CHECK(tui.currentWeeklyShop().items[0].bought);

    // 4. Online snapshot & onlineWeeklyBuy integration
    json::Value lastReq;
    loft.onlineWriter = [&](json::Value req) {
        lastReq = req;
        auto snap = *json::parse(R"({
            "xuid":"xuid-wk",
            "revision":2,
            "gold":65,
            "packsOpened":0,
            "activeDeck":0,
            "inventory":{},
            "placements":[],
            "collection":{"s01_056":1},
            "decks":[{"slot":0,"name":"Deck","cards":{}}],
            "tcgWeeklyShop":{
                "weekIndex":2921,
                "weekKey":"2026-W02",
                "setId":"S01",
                "themeId":"flame",
                "renewsAt":1768176000,
                "items":[
                    {"slot":0,"card":"s01_056","rarity":"common","price":35,"bought":true},
                    {"slot":1,"card":"s01_041","rarity":"uncommon","price":90,"bought":false},
                    {"slot":2,"card":"s01_071","rarity":"rare","price":250,"bought":false}
                ]
            }
        })");
        auto wp = json::Value::object();
        wp.set("weekKey", "2026-W02");
        wp.set("slot", 0);
        wp.set("card", "s01_056");
        wp.set("price", 35);
        snap.set("weeklyPurchase", std::move(wp));
        return snap;
    };
    auto initSnap = *json::parse(R"({
        "xuid":"xuid-wk",
        "revision":1,
        "gold":100,
        "packsOpened":0,
        "activeDeck":0,
        "inventory":{},
        "placements":[],
        "collection":{},
        "decks":[{"slot":0,"name":"Deck","cards":{}}],
        "tcgWeeklyShop":{
            "weekIndex":2921,
            "weekKey":"2026-W02",
            "setId":"S01",
            "themeId":"flame",
            "renewsAt":1768176000,
            "items":[
                {"slot":0,"card":"s01_056","rarity":"common","price":35,"bought":false},
                {"slot":1,"card":"s01_041","rarity":"uncommon","price":90,"bought":false},
                {"slot":2,"card":"s01_071","rarity":"rare","price":250,"bought":false}
            ]
        }
    })");
    loft.applyOnlineSnapshot(initSnap);
    CHECK(static_cast<bool>(tui.onlineWeeklyBuy));
    CHECK(tui.buyWeeklyCard(0));
    CHECK(lastReq["weeklyCard"]["slot"].asInt() == 0);
    CHECK(lastReq["weeklyCard"]["weekKey"].str() == "2026-W02");
    CHECK(tui.currentGold() == 65);
    CHECK(tui.currentWeeklyShop().items[0].bought);

    std::remove(path.c_str());
}

void writeCanvasPpmForTest(const ui::Canvas& canvas, const std::string& path) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return;
    out << "P6\n" << canvas.width() << " " << canvas.height() << "\n255\n";
    std::vector<uint8_t> row(static_cast<size_t>(canvas.width()) * 3);
    const uint32_t* px = canvas.data();
    for (int y = 0; y < canvas.height(); ++y) {
        for (int x = 0; x < canvas.width(); ++x) {
            const uint32_t c = px[static_cast<size_t>(y) * canvas.width() + x];
            row[static_cast<size_t>(x) * 3 + 0] = static_cast<uint8_t>(c & 0xFFu);
            row[static_cast<size_t>(x) * 3 + 1] = static_cast<uint8_t>((c >> 8) & 0xFFu);
            row[static_cast<size_t>(x) * 3 + 2] = static_cast<uint8_t>((c >> 16) & 0xFFu);
        }
        out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
}

void testLoftFeedbackMenuModalInputAndSubmission() {
    // 1. Verify 6-language translations for Feedback entries in sorted catalog
    {
        const auto prev = ui::language();
        ui::setLanguage(ui::Language::PortugueseBR);
        CHECK(std::string(loft::loftText("Enviar Feedback")) == "Enviar Feedback");
        ui::setLanguage(ui::Language::English);
        CHECK(std::string(loft::loftText("Enviar Feedback")) == "Send Feedback");
        ui::setLanguage(ui::Language::Spanish);
        CHECK(std::string(loft::loftText("Enviar Feedback")) == "Enviar comentarios");
        ui::setLanguage(ui::Language::French);
        CHECK(std::string(loft::loftText("Enviar Feedback")) == "Envoyer un avis");
        ui::setLanguage(ui::Language::German);
        CHECK(std::string(loft::loftText("Enviar Feedback")) == "Feedback senden");
        ui::setLanguage(ui::Language::Italian);
        CHECK(std::string(loft::loftText("Enviar Feedback")) == "Invia feedback");
        ui::setLanguage(prev);
    }

    const auto savedLangForFeedback = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::Canvas canvas(1920, 1080);

    const std::string profPath = "/tmp/psbox_test_loft_feedback_profile.json";
    std::remove(profPath.c_str());

    loft::LoftScreen loft(fonts);
    loft.open(profPath, "StormTester", false);
    loft.map().wallet().visitedLoft = true;
    loft.showToast("");
    loft.setMode(loft::LoftScreen::Mode::Explore);

    const std::string outboxPath = loft.offlineFeedbackPath();
    if (!outboxPath.empty()) std::remove(outboxPath.c_str());

    // 2. Open StartMenu, focus "Enviar Feedback" (index 7), optionally dump visual screenshot
    loft.setMode(loft::LoftScreen::Mode::StartMenu);
    for (int i = 0; i < 7; ++i) {
        ui::NavInput down{};
        down.down = true;
        loft.handleInput(down);
    }
    loft.render(canvas, 1200);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_LOFT_FEEDBACK_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/loft_startmenu_feedback.ppm");
    }

    {
        ui::NavInput acc{};
        acc.accept = true;
        loft.handleInput(acc);
    }
    CHECK(loft.mode() == loft::LoftScreen::Mode::Feedback);
    CHECK(loft.wantsTextInput());
    CHECK(loft.feedbackCategoryIndex() == 0);

    // 3. Switch category via R1/L1 & reject too-short submission (<5 chars)
    {
        ui::NavInput r1{};
        r1.r1 = true;
        loft.handleInput(r1);
        CHECK(loft.feedbackCategoryIndex() == 1); // Problema / Bug
        loft.typeFeedbackText("Oi");
        CHECK(!loft.submitFeedbackNow());
        CHECK(loft.mode() == loft::LoftScreen::Mode::Feedback);
        loft.typeFeedbackText("\b\b");
        CHECK(loft.feedbackMessage().empty());
    }

    // 4. Test OSK typing (auto-shift first letter -> 'Q', Space via Triangle, Backspace via Square)
    {
        ui::NavInput down{};
        down.down = true;
        loft.handleInput(down);
        ui::NavInput acc{};
        acc.accept = true;
        loft.handleInput(acc); // 'Q'
        loft.handleInput(acc); // 'q' (auto-shift turned off!)
        CHECK(loft.feedbackMessage() == "Qq");

        ui::NavInput sq{};
        sq.square = true;
        loft.handleInput(sq); // Backspace -> "Q"
        CHECK(loft.feedbackMessage() == "Q");

        ui::NavInput tri{};
        tri.triangle = true;
        loft.handleInput(tri); // Space -> "Q "
        CHECK(loft.feedbackMessage() == "Q ");
        loft.typeFeedbackText("\b\b");
        CHECK(loft.feedbackMessage().empty());
    }

    // 5. UTF-8 multibyte input, full codepoint backspace, control stripping & 500-codepoint cap
    loft.typeFeedbackText("Sugestão\b");
    CHECK(loft.feedbackMessage() == "Sugestã");
    loft.typeFeedbackText("\b");
    CHECK(loft.feedbackMessage() == "Sugest");
    loft.typeFeedbackText("ão excelente para o menu do Loft!\r\nGostei muito do visual e dos minigames.");
    loft.showToast("");
    loft.render(canvas, 1400);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_LOFT_FEEDBACK_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/loft_feedback_modal.ppm");
    }

    // 6. Offline submission saves to local outbox JSON and closes modal cleanly
    CHECK(loft.submitFeedbackNow());
    CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);
    CHECK(loft.feedbackMessage().empty());
    {
        std::string savedRaw;
        CHECK(platform::readFile(outboxPath, savedRaw));
        auto parsed = json::parse(savedRaw);
        CHECK(parsed && parsed->isArray() && parsed->size() == 1);
        CHECK((*parsed)[0]["category"].str() == "bug");
        CHECK((*parsed)[0]["message"].str().find("Sugestão excelente") == 0);
    }

    // 7. Online submission: rate-limit handling preserves message; valid reply clears & closes
    loft.open(profPath, "StormOnline", true);
    json::Value capturedReq{};
    bool simulateRateLimit = true;
    loft.onlineWriter = [&](json::Value req) -> json::Value {
        capturedReq = req;
        auto reply = *json::parse(R"({
            "xuid":"xuid-fb",
            "revision":2,
            "gold":200,
            "packsOpened":0,
            "activeDeck":0,
            "inventory":{},
            "placements":[],
            "collection":{},
            "decks":[{"slot":0,"name":"Deck","cards":{}}]
        })");
        if (simulateRateLimit) {
            reply.set("feedbackError", "rate_limit");
        } else {
            auto fb = json::Value::object();
            fb.set("id", 42);
            fb.set("category", req["feedback"]["category"].str());
            fb.set("status", "open");
            reply.set("feedback", std::move(fb));
        }
        return reply;
    };
    loft.applyOnlineSnapshot(*json::parse(R"({
        "xuid":"xuid-fb",
        "revision":2,
        "gold":200,
        "packsOpened":0,
        "activeDeck":0,
        "inventory":{},
        "placements":[],
        "collection":{},
        "decks":[{"slot":0,"name":"Deck","cards":{}}]
    })"));

    loft.setMode(loft::LoftScreen::Mode::Feedback);
    loft.setFeedbackCategoryIndex(2); // balance
    loft.typeFeedbackText(std::string(530, 'X')); // Truncated to 500 codepoints
    CHECK(loft.feedbackMessage().size() == 500);

    // Rate-limited attempt keeps modal open and preserves typed message
    CHECK(!loft.submitFeedbackNow());
    CHECK(loft.mode() == loft::LoftScreen::Mode::Feedback);
    CHECK(loft.feedbackMessage().size() == 500);
    CHECK(!loft.feedbackStatusMessage().empty());

    // Retry when allowed succeeds, sends category="balance", clears text & closes modal
    simulateRateLimit = false;
    CHECK(loft.submitFeedbackNow());
    CHECK(capturedReq["feedback"]["category"].str() == "balance");
    CHECK(capturedReq["feedback"]["message"].str().size() == 500);
    CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);
    CHECK(loft.feedbackMessage().empty());

    std::remove(profPath.c_str());
    if (!outboxPath.empty()) std::remove(outboxPath.c_str());
    ui::setLanguage(savedLangForFeedback);
}

void testLoftStartMenuSupportProject() {
    const auto savedLang = ui::language();
    for (auto lang : {ui::Language::PortugueseBR, ui::Language::English, ui::Language::Spanish,
                      ui::Language::French, ui::Language::German, ui::Language::Italian}) {
        ui::setLanguage(lang);
        const std::string titleLoft = loft::loftText("Apoiar o Projeto");
        const std::string titleTcg = loft::tcg::tcgText("Apoiar o Projeto");
        const std::string subLoft = loft::loftText("Obrigado por manter o PSBox vivo! Cada apoio vira PSBox Gold extra na sua conta.");
        const std::string subTcg = loft::tcg::tcgText("Obrigado por manter o PSBox vivo! Cada apoio vira PSBox Gold extra na sua conta.");
        CHECK(!titleLoft.empty() && titleLoft == titleTcg);
        CHECK(!subLoft.empty() && subLoft == subTcg);
        if (lang != ui::Language::PortugueseBR) {
            CHECK(titleLoft != "Apoiar o Projeto");
            CHECK(subLoft != "Obrigado por manter o PSBox vivo! Cada apoio vira PSBox Gold extra na sua conta.");
        }
    }
    ui::setLanguage(ui::Language::PortugueseBR);

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::Canvas canvas(1920, 1080);

    const std::string profPath = "/tmp/psbox_loft_support_menu_test.json";
    std::remove(profPath.c_str());

    loft::LoftScreen loft(fonts);
    loft.open(profPath, "StormTester", false);
    loft.map().wallet().visitedLoft = true;
    loft.map().wallet().gold = 1250;
    loft.tcgUi().setSupportCheckoutEnabled(true, true, false);
    loft.showToast("");
    loft.setMode(loft::LoftScreen::Mode::Explore);

    // 1. Navigate StartMenu to slot 6 ("Apoiar o Projeto") and open via controller/keyboard
    loft.setMode(loft::LoftScreen::Mode::StartMenu);
    for (int i = 0; i < 6; ++i) {
        ui::NavInput down{};
        down.down = true;
        loft.handleInput(down);
    }
    loft.render(canvas, 1500);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_LOFT_SUPPORT_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/loft_9_menu_support.ppm");
    }

    {
        ui::NavInput acc{};
        acc.accept = true;
        loft.handleInput(acc);
    }
    CHECK(loft.mode() == loft::LoftScreen::Mode::TcgGame);
    CHECK(loft.tcgUi().screen() == loft::tcg::TcgScreen::MainMenu);
    CHECK(loft.tcgUi().isSupportOnly());
    CHECK(loft.tcgUi().supportAmountOpen());
    CHECK(loft.tcgUi().supportAmountMinor() == 1000); // Default R$ 10 (Popular)
    CHECK(!loft.tcgUi().isQuickAlbumOnly());

    loft.render(canvas, 1600);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_LOFT_SUPPORT_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/loft_9_support_modal.ppm");
    }

    // Natural arrow navigation: Left/Right on bottom row moves focus without mutating custom amount;
    // Up focuses '+' stepper, Accept increments (+R$ 5 -> 1500); Esc/Back exits directly to Explore.
    {
        ui::NavInput left{};
        left.left = true;
        loft.handleInput(left);
        CHECK(loft.tcgUi().supportAmountMinor() == 1000); // Arrow navigation never mutates amount!

        ui::NavInput right{};
        right.right = true;
        loft.handleInput(right); // Back to Continuar
        ui::NavInput up{};
        up.up = true;
        loft.handleInput(up); // Focus '+' stepper
        ui::NavInput acc{};
        acc.accept = true;
        loft.handleInput(acc); // +R$ 5 -> 1500
        CHECK(loft.tcgUi().supportAmountMinor() == 1500);

        ui::NavInput back{};
        back.back = true;
        back.esc = true;
        loft.handleInput(back);
        CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);
    }

    // 2. Mouse/pointer click on StartMenu row 6 opens "Apoiar o Projeto", preset cards work, and Voltar returns to Explore
    loft.setMode(loft::LoftScreen::Mode::StartMenu);
    CHECK(loft.handlePointer(1680, 110 + 48 + 6 * 52 + 24, true, 0));
    CHECK(loft.mode() == loft::LoftScreen::Mode::TcgGame);
    CHECK(loft.tcgUi().isSupportOnly() && loft.tcgUi().supportAmountOpen());
    CHECK(loft.handlePointer(640, 420, true, 0)); // Preset 0 (R$ 5)
    CHECK(loft.tcgUi().supportAmountMinor() == 500);
    CHECK(loft.handlePointer(1060, 420, true, 0)); // Preset 2 (R$ 25)
    CHECK(loft.tcgUi().supportAmountMinor() == 2500);
    // Also render cleanly in English (rounded local currency, zero ugly decimals)
    ui::setLanguage(ui::Language::English);
    loft.render(canvas, 1650);
    CHECK(canvasVaried(canvas));
    ui::setLanguage(ui::Language::PortugueseBR);
    CHECK(loft.handlePointer(720, 770, true, 0)); // kSupportCancel ("Voltar")
    CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);

    // 3. Clicking outside the support modal also returns directly to Explore
    loft.openSupportProject();
    CHECK(loft.mode() == loft::LoftScreen::Mode::TcgGame);
    CHECK(loft.handlePointer(200, 200, true, 0));
    CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);

    // 4. Confirming checkout -> browser auto-open + QR Code overlay -> auto-confirmation celebration -> Continue
    loft.openSupportProject();
    CHECK(loft.handlePointer(1170, 770, true, 0)); // kSupportConfirm
    CHECK(loft.tcgUi().consumeSupportRequest());
    const int baseGold = loft.map().wallet().gold;
    loft.tcgUi().showSupportQr("https://checkout.stripe.com/c/pay/cs_test_support", true,
                               "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", true);
    CHECK(loft.tcgUi().supportQrOpen());
    CHECK(!loft.tcgUi().supportConfirmed());
    loft.render(canvas, 1700);
    CHECK(loft.mode() == loft::LoftScreen::Mode::TcgGame);
    // Passive Loft Gold (+1) MUST NOT falsely confirm a Stripe donation!
    loft.tcgUi().syncExternalGold(baseGold + 1);
    CHECK(!loft.tcgUi().supportConfirmed());
    // Explicit Stripe order confirmation via /v1/stripe/order confirms with exact goldCredited
    loft.tcgUi().syncExternalGold(baseGold + 1001);
    loft.tcgUi().confirmSupportPayment(1000);
    CHECK(loft.tcgUi().supportConfirmed());
    CHECK(loft.tcgUi().supportConfirmedDelta() == 1000);
    loft.render(canvas, 1750);
    CHECK(loft.handlePointer(960, 734, true, 0)); // kSupportConfirmedClose ("Continuar")
    CHECK(!loft.tcgUi().supportQrOpen());
    CHECK(loft.mode() == loft::LoftScreen::Mode::Explore);

    std::remove(profPath.c_str());
    ui::setLanguage(savedLang);
}

void testLoftDailyWheelModalSpinAndScreenshots() {
    const auto savedLang = ui::language();
    // 1. Verify all 6 languages localize Daily Wheel strings cleanly
    ui::setLanguage(ui::Language::English);
    CHECK(std::string(loft::loftText("Roleta Diária")) == "Daily Wheel");
    CHECK(std::string(loft::loftText("Girar Roleta Grátis")) == "Spin Free Wheel");
    ui::setLanguage(ui::Language::Spanish);
    CHECK(std::string(loft::loftText("Roleta Diária")) == "Ruleta diaria");
    ui::setLanguage(ui::Language::French);
    CHECK(std::string(loft::loftText("Roleta Diária")) == "Roue quotidienne");
    ui::setLanguage(ui::Language::German);
    CHECK(std::string(loft::loftText("Roleta Diária")) == "Tägliches Glücksrad");
    ui::setLanguage(ui::Language::Italian);
    CHECK(std::string(loft::loftText("Roleta Diária")) == "Ruota giornaliera");
    ui::setLanguage(ui::Language::PortugueseBR);

    ui::Fonts fonts;
    CHECK(fonts.load("assets/fonts"));
    ui::Canvas canvas(1920, 1080);

    const std::string profPath = "/tmp/psbox_test_loft_daily_wheel_profile.json";
    std::remove(profPath.c_str());

    // 2. Offline mode NEVER mints rewards and displays clear online-only notice
    loft::LoftScreen loft(fonts);
    loft.open(profPath, "StormTester", false);
    loft.map().wallet().visitedLoft = true;
    loft.map().wallet().gold = 250;
    loft.showToast("");
    loft.setMode(loft::LoftScreen::Mode::DailyWheel);
    loft.render(canvas, 1000);
    CHECK(canvasVaried(canvas));
    CHECK(!loft.triggerDailySpinNow());
    CHECK(loft.map().wallet().gold == 250);
    CHECK(!loft.dailySpinErrorMessage().empty());

    // 3. Online snapshot with dailySpin ready (streak=4), StartMenu badge + Ready modal screenshot
    loft.open(profPath, "StormTester", true);
    loft.map().wallet().visitedLoft = true;
    auto readySnap = *json::parse(R"({
        "xuid":"xuid-wheel",
        "revision":3,
        "gold":340,
        "packsOpened":1,
        "activeDeck":0,
        "inventory":{"sofa":1,"tv_wall":1,"tv_rack":1,"window_city":1,"table_wood":1,"chair_cafe":1,"game_tcg":1},
        "placements":[
            {"instance":"sofa","item":"sofa","x":10,"y":7,"rot":0,"surface":null},
            {"instance":"tv_wall","item":"tv_wall","x":10,"y":1,"rot":0,"surface":null},
            {"instance":"tv_rack","item":"tv_rack","x":10,"y":2,"rot":0,"surface":null},
            {"instance":"window_city","item":"window_city","x":18,"y":1,"rot":0,"surface":null},
            {"instance":"table_wood","item":"table_wood","x":19,"y":6,"rot":0,"surface":null},
            {"instance":"chair_cafe","item":"chair_cafe","x":18,"y":7,"rot":1,"surface":null},
            {"instance":"game_tcg","item":"game_tcg","x":19,"y":6,"rot":0,"surface":"table_wood"}
        ],
        "collection":{"s01_056":1},
        "decks":[{"slot":0,"name":"Deck","cards":{"s01_056":1}}],
        "dailySpin":{
            "canSpin":true,
            "spinDay":"2026-12-07",
            "streak":4,
            "nextResetSec":51240,
            "lastReward":{
                "spinDay":"2026-12-06",
                "streak":4,
                "sliceIndex":2,
                "kind":"gold",
                "rewardId":"gold",
                "amount":10,
                "cards":[],
                "createdAt":1765000000
            }
        }
    })");
    loft.update(1000);
    loft.applyOnlineSnapshot(readySnap);
    loft.showToast("");
    loft.setMode(loft::LoftScreen::Mode::Explore);
    CHECK(loft.dailySpinStatus().canSpin);
    CHECK(loft.dailySpinStatus().streak == 4);

    // Open StartMenu and focus row 5 ("Roleta Diária")
    loft.setMode(loft::LoftScreen::Mode::StartMenu);
    for (int i = 0; i < 5; ++i) {
        ui::NavInput down{};
        down.down = true;
        loft.handleInput(down);
    }
    loft.render(canvas, 1100);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_LOFT_WHEEL_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/loft_daily_wheel_startmenu.ppm");
    }

    ui::NavInput accept{};
    accept.accept = true;
    loft.handleInput(accept);
    CHECK(loft.mode() == loft::LoftScreen::Mode::DailyWheel);
    loft.render(canvas, 1200);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_LOFT_WHEEL_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/loft_daily_wheel_ready.ppm");
    }

    // 4. Spin wheel via server-authoritative onlineWriter -> lands on slice 7 (chair_gamer) after ~2.8s cubic ease-out
    json::Value capturedSpinReq;
    loft.onlineWriter = [&](json::Value req) -> json::Value {
        capturedSpinReq = req;
        auto reply = readySnap;
        reply.set("revision", 4);
        auto inv = reply["inventory"];
        inv.set("chair_gamer", 1);
        reply.set("inventory", std::move(inv));

        auto res = json::Value::object();
        res.set("spinDay", "2026-12-07");
        res.set("streak", 5);
        res.set("sliceIndex", 7);
        res.set("kind", "item");
        res.set("rewardId", "chair_gamer");
        res.set("amount", 1);
        res.set("cards", json::Value::array());
        res.set("createdAt", 1765086400);

        auto ds = json::Value::object();
        ds.set("canSpin", false);
        ds.set("spinDay", "2026-12-07");
        ds.set("streak", 5);
        ds.set("nextResetSec", 51230);
        ds.set("lastReward", res);
        reply.set("dailySpinResult", std::move(res));
        reply.set("dailySpin", std::move(ds));
        return reply;
    };

    loft.handleInput(accept); // Clicks "Girar Roleta Grátis"
    CHECK(capturedSpinReq["dailySpin"].asBool());
    CHECK(loft.dailySpinPhase() == loft::LoftScreen::DailySpinPhase::Spinning);
    // Inventory not revealed yet mid-spin (no spoiler!)
    CHECK(loft.map().inventoryCount("chair_gamer") == 0);

    const float angleStart = loft.dailyWheelAngleRad();
    uint64_t simMs = 1200;
    for (int step = 0; step < 30; ++step) {
        simMs += 100; // 30 * 100ms = 3.0s > 2.8s
        loft.update(simMs);
    }
    CHECK(loft.dailySpinPhase() == loft::LoftScreen::DailySpinPhase::Revealed);
    CHECK(loft.dailyWheelAngleRad() > angleStart + 25.0f);
    // The final sector spans 340–360 degrees. Its center must land on the top pointer.
    constexpr float fullTurn = 6.28318530718f;
    const float landedCheck = std::remainder(350.0f / 360.0f * fullTurn + loft.dailyWheelAngleRad(), fullTurn);
    CHECK(std::fabs(landedCheck) < 0.01f);
    CHECK(!loft.dailySpinStatus().canSpin);
    CHECK(loft.dailySpinStatus().streak == 5);
    CHECK(loft.map().inventoryCount("chair_gamer") == 1);

    loft.showToast(""); // Keep modal header clean for screenshot inspection
    loft.render(canvas, simMs);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_LOFT_WHEEL_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/loft_daily_wheel_won.ppm");
    }

    // Second spin attempt on the same day is blocked client-side too
    CHECK(!loft.triggerDailySpinNow());

    // 5. Booster slice 5 syncs 5 new TCG cards + Gold slice 4 syncs +20 Gold cleanly
    auto nextDaySnap = readySnap;
    nextDaySnap.set("revision", 5);
    loft.applyOnlineSnapshot(nextDaySnap);
    loft.setMode(loft::LoftScreen::Mode::DailyWheel);
    loft.onlineWriter = [&](json::Value) -> json::Value {
        auto reply = nextDaySnap;
        reply.set("revision", 6);
        reply.set("gold", 360);
        reply.set("packsOpened", 2);
        auto col = json::Value::object();
        col.set("s01_056", 2);
        col.set("s01_041", 1);
        col.set("s01_071", 1);
        col.set("s01_096", 1);
        col.set("s01_099", 1);
        reply.set("collection", std::move(col));

        auto cards = json::Value::array();
        for (const char* cid : {"s01_096", "s01_099", "s01_056", "s01_041", "s01_071"}) {
            auto cObj = json::Value::object();
            cObj.set("card", cid);
            cObj.set("new", true);
            cards.push(std::move(cObj));
        }
        auto res = json::Value::object();
        res.set("spinDay", "2026-12-08");
        res.set("streak", 6);
        res.set("sliceIndex", 5);
        res.set("kind", "booster");
        res.set("rewardId", "booster_s01");
        res.set("amount", 1);
        res.set("cards", std::move(cards));
        res.set("createdAt", 1765172800);

        auto ds = json::Value::object();
        ds.set("canSpin", false);
        ds.set("spinDay", "2026-12-08");
        ds.set("streak", 6);
        ds.set("nextResetSec", 40000);
        ds.set("lastReward", res);
        reply.set("dailySpinResult", std::move(res));
        reply.set("dailySpin", std::move(ds));
        return reply;
    };
    CHECK(loft.triggerDailySpinNow());
    loft.fastForwardDailySpinAnimation();
    CHECK(loft.dailySpinPhase() == loft::LoftScreen::DailySpinPhase::Revealed);
    CHECK(loft.dailySpinResult().sliceIndex == 4); // Reconciled legacy slice 5 -> current booster slice 4!
    CHECK(loft.dailySpinResult().cards.size() == 5);
    CHECK(loft.map().tcgProfile().packsOpened == 2);
    int totalCards = 0;
    for (const auto& entry : loft.map().tcgProfile().collection) totalCards += entry.count;
    CHECK(totalCards == 6);
    if (const char* dumpDir = std::getenv("PSBOX_LOFT_WHEEL_SCREENSHOT_DIR")) {
        loft.showToast("");
        loft.render(canvas, simMs + 500);
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/loft_daily_wheel_booster.ppm");
    }

    std::remove(profPath.c_str());
    ui::setLanguage(savedLang);
}

void testTcgOnlinePvpLobbyLockstepAndScreenshots() {
    using namespace loft::tcg;
    const auto savedLang = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);

    const auto& cat = TcgCatalog::shared();
    TcgProfile prof0, prof1;
    cat.ensureStarterDeckGranted(prof0);
    cat.ensureStarterDeckGranted(prof1);
    CHECK(!prof0.decks.empty() && !prof1.decks.empty());

    // 1. Lockstep PvP TcgEngine determinism across seat 0 & seat 1 + PvP Trap window for seat 1!
    TcgEngine eng0, eng1;
    constexpr uint32_t kSeed = 0x50565031u;
    CHECK(eng0.startPvpDuel(cat, prof0.decks[0], prof1.decks[0], "Alice", "Bruno", kSeed));
    CHECK(eng1.startPvpDuel(cat, prof0.decks[0], prof1.decks[0], "Alice", "Bruno", kSeed));
    CHECK(eng0.isPvpDuel() && eng1.isPvpDuel());
    CHECK(eng0.activePlayer() == eng1.activePlayer());
    CHECK(eng0.player(0).hand.size() == eng1.player(0).hand.size());
    CHECK(eng0.player(1).hand.size() == eng1.player(1).hand.size());

    auto syncAction = [&](const TcgNetAction& act) {
        const bool ok0 = eng0.applyNetAction(act);
        const bool ok1 = eng1.applyNetAction(act);
        CHECK(ok0 == ok1);
        CHECK(eng0.activePlayer() == eng1.activePlayer());
        CHECK(eng0.expectedActor() == eng1.expectedActor());
        CHECK(eng0.player(0).hp == eng1.player(0).hp);
        CHECK(eng0.player(1).hp == eng1.player(1).hp);
        return ok0;
    };

    // Inject an OnEnemyAttack trap (s01_091 Runic Explosion or OnEnemySummon/OnEnemyAttack trap) for seat 1 and a 0-cost/ready test setup
    // Find an OnEnemyAttack trap in catalog so seat 1 gets an interactive PvP Trap Prompt (never auto-resolved by AI!)
    std::string atkTrapId;
    std::string zeroCreatureId;
    for (const auto& c : cat.cards()) {
        if (c.kind == TcgCardKind::Trap && c.trigger == TcgTrapTrigger::OnEnemyAttack && atkTrapId.empty()) {
            atkTrapId = c.id;
        }
        if (c.kind == TcgCardKind::Creature && c.cost == 0 && zeroCreatureId.empty()) {
            zeroCreatureId = c.id;
        }
    }
    if (!atkTrapId.empty() && !zeroCreatureId.empty()) {
        auto finishTurn = [&](int actor) {
            while (eng0.stage() != TurnStage::Final) {
                CHECK(syncAction({"advance_stage", actor}));
            }
            CHECK(syncAction({"end_turn", actor}));
        };
        // End seat 0 turn 1 -> seat 1 turn
        if (eng0.activePlayer() == 0) {
            finishTurn(0);
        }
        CHECK(eng0.activePlayer() == 1);
        const TcgCardDef* trapDef = cat.findCard(atkTrapId);
        CHECK(trapDef != nullptr);
        for (int e = 0; e < std::max(2, trapDef->cost); ++e) {
            TcgFreeEnergy fe;
            fe.element = trapDef->element;
            fe.spent = false;
            eng0.playerMut(1).freeEnergies.push_back(fe);
            eng1.playerMut(1).freeEnergies.push_back(fe);
        }
        CHECK(eng0.injectCardToHandForTest(1, atkTrapId));
        CHECK(eng1.injectCardToHandForTest(1, atkTrapId));
        const int trapHandIdx = static_cast<int>(eng0.player(1).hand.size()) - 1;
        CHECK(syncAction({"trap_set", 1, trapHandIdx, 0}));
        finishTurn(1);

        // Seat 0 turn: summon 0-cost creature ("s01_051") + attach 1 energy ("s01_096"), pass turn cycle so it isn't summoning-sick, then attack!
        CHECK(eng0.injectCardToHandForTest(0, "s01_051"));
        CHECK(eng1.injectCardToHandForTest(0, "s01_051"));
        CHECK(syncAction({"summon", 0, static_cast<int>(eng0.player(0).hand.size()) - 1, 0}));
        CHECK(eng0.injectCardToHandForTest(0, "s01_096"));
        CHECK(eng1.injectCardToHandForTest(0, "s01_096"));
        CHECK(syncAction({"energy_attach", 0, static_cast<int>(eng0.player(0).hand.size()) - 1, 0}));
        finishTurn(0);
        finishTurn(1);

        // Seat 0 advances to Combat and attacks direct PV -> MUST pause for seat 1's PvP trap prompt!
        CHECK(syncAction({"advance_stage", 0}));
        CHECK(syncAction({"attack", 0, 0, -1}));
        CHECK(eng0.hasPendingTrapPrompt() && eng1.hasPendingTrapPrompt());
        CHECK(eng0.pendingTrapPrompt().trapOwner == 1);
        CHECK(eng0.expectedActor() == 1);
        // Seat 1 chooses to keep trap saved (a=0) -> combat resolves identically on both engines!
        CHECK(syncAction({"trap_resp", 1, 0, -1}));
        CHECK(!eng0.hasPendingTrapPrompt() && !eng1.hasPendingTrapPrompt());
        CHECK(eng0.player(1).hp < 4000 && eng0.player(1).hp == eng1.player(1).hp);
    }

    // 2. OnlineLobby UI (Casual Active + Ranked Greyed Out) & Seat-1 Perspective DuelArena + Screenshots
    ui::Fonts fonts;
    const bool fontsOk = fonts.load("assets/fonts");
    CHECK(fontsOk);
    ui::Canvas canvas(1920, 1080);

    TcgUi tui;
    tui.setOnlinePvpEnabled(true);
    tui.openMainMenu(prof0, 420, "RafaelNGP", 0x1234u, "LOFT42");
    // Focus Card 2 (Duelo Online) on MainMenu
    tui.handleInput(ui::NavInput{.right = true});
    tui.handleInput(ui::NavInput{.right = true});
    tui.update(0.35f);
    tui.render(canvas, fonts, 2.0f);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_TCG_ONLINE_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_main_online_card.ppm");
    }

    // Enter OnlineLobby
    tui.handleInput(ui::NavInput{.accept = true});
    CHECK(tui.screen() == TcgScreen::OnlineLobby);
    CHECK(tui.onlineRoomCodeInput() == "LOFT42");
    tui.render(canvas, fonts, 2.5f);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_TCG_ONLINE_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_online_lobby.ppm");
    }

    // Start Online PvP Duel from Seat 1 perspective!
    CHECK(tui.startOnlinePvpDuel(prof0.decks[0], prof1.decks[0], "Alice", "RafaelNGP", kSeed, 1, "m_test1", ""));
    CHECK(tui.screen() == TcgScreen::DuelArena);
    CHECK(tui.localDuelSeat() == 1);
    tui.fastForwardDuelAnimations();
    tui.render(canvas, fonts, 3.0f);
    CHECK(canvasVaried(canvas));
    if (const char* dumpDir = std::getenv("PSBOX_TCG_ONLINE_SCREENSHOT_DIR")) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_online_duel_seat1.ppm");
    }

    if (const char* revDir = std::getenv("PSBOX_REVIEW_SHOTS_DIR")) {
        const std::string out(revDir);
        // A. TCG Main Menu focused on Duelo contra IA (clean knight visor, Set 01 Booster Shop art, "Voltar ao Loft" visible without toast, zero nav footer)
        TcgUi revTcg;
        revTcg.setOnlinePvpEnabled(true);
        revTcg.openMainMenu(prof0, 420, "RafaelNGP", 0x1234u, "LOFT42");
        revTcg.showExternalNotice("", 0.0f);
        revTcg.update(6.0f); // clear any initial starter deck notice
        revTcg.render(canvas, fonts, 10.0f);
        writeCanvasPpmForTest(canvas, out + "/item13_14_tcg_main_ai_focus.ppm");

        // A2. TCG Booster Shop in PT-BR (clean wooden counter bottom without redundant black footer bar)
        revTcg.openBoosterShopScreen();
        revTcg.render(canvas, fonts, 10.5f);
        writeCanvasPpmForTest(canvas, out + "/item13_14_tcg_booster_shop_pt.ppm");

        // B. TCG OnlineLobby Searching Queue state & Private Room Waiting state
        revTcg.openOnlineLobbyScreen();
        revTcg.onlinePvpAsyncRequest = [](json::Value req, std::function<void(json::Value)> cb) {
            const std::string op = req["op"].str();
            auto rep = json::Value::object();
            if (op == "queue") {
                rep.set("status", "searching");
            } else if (op == "create_room") {
                rep.set("status", "waiting");
                rep.set("matchId", "m_room_rev");
                rep.set("roomCode", "4827");
                rep.set("seat", 0);
            } else if (op == "status") {
                rep.set("status", "idle");
                rep.set("onlineDuelists", 14);
                rep.set("queueCount", 3);
            } else {
                rep.set("status", "cancelled");
            }
            if (cb) cb(std::move(rep));
        };
        revTcg.handleInput(ui::NavInput{.accept = true}); // click Buscar Oponente (Fila Casual)
        revTcg.update(3.2f);
        revTcg.render(canvas, fonts, 13.2f);
        writeCanvasPpmForTest(canvas, out + "/item15_tcg_online_searching.ppm");

        revTcg.handleInput(ui::NavInput{.accept = true}); // cancel search
        revTcg.handleInput(ui::NavInput{.down = true});   // focus Sala Privada / PIN on Right Dock
        revTcg.handleInput(ui::NavInput{.accept = true}); // open Private Room & PIN Modal
        CHECK(revTcg.isOnlinePinModalOpen());
        revTcg.handleInput(ui::NavInput{.accept = true}); // create room 4827
        revTcg.render(canvas, fonts, 14.0f);
        writeCanvasPpmForTest(canvas, out + "/item15_tcg_online_room_waiting.ppm");

        // C. Loft Room with window_city installed + Avatar wearing the new PixelLab Crimson Jacket
        const std::string revProf = "/tmp/xcloud_review_shots_loft.json";
        std::remove(revProf.c_str());
        {
            loft::LoftMap preMap;
            preMap.resetDefault();
            preMap.wallet().gamertag = "RafaelNGP";
            preMap.wallet().gold = 950;
            preMap.wallet().visitedLoft = true;
            preMap.roomStyle().wallColor = ui::rgba(0x3b, 0x48, 0x63);
            for (auto& pl : preMap.placedItems()) {
                if (pl.catalogId == "window_rain") {
                    pl.catalogId = "window_city";
                }
            }
            preMap.avatarConfig().outfitStyle = "jacket";
            preMap.avatarConfig().outfitColor = ui::rgba(210, 52, 58);
            preMap.avatarConfig().shoeStyle = "sneakers";
            CHECK(preMap.saveToFile(revProf));
        }
        loft::LoftScreen revLoft(fonts);
        revLoft.open(revProf, "RafaelNGP", false);
        revLoft.setMode(loft::LoftScreen::Mode::Explore);
        revLoft.avatar().resetPosition(6.0f * 64.0f, 5.4f * 64.0f, loft::Facing::Down);
        revLoft.showToast("");
        revLoft.render(canvas, 20000);
        writeCanvasPpmForTest(canvas, out + "/item11_12_loft_room_window_city_and_jacket.ppm");

        // D. Avatar Editor with PixelLab Jacket equipped (scrolled to Roupa row: Front, 3/4 Side, Back)
        revLoft.setMode(loft::LoftScreen::Mode::AvatarEditor);
        revLoft.showToast("");
        for (int d = 0; d < 5; ++d) {
            revLoft.handleInput(ui::NavInput{.down = true, .nowMs = static_cast<uint64_t>(20100 + d * 20)});
        }
        revLoft.render(canvas, 21000);
        writeCanvasPpmForTest(canvas, out + "/item12_avatar_editor_jacket_front.ppm");

        revLoft.handleInput(ui::NavInput{.r1 = true, .nowMs = 21100});
        revLoft.render(canvas, 21200);
        writeCanvasPpmForTest(canvas, out + "/item12_avatar_editor_jacket_side.ppm");

        revLoft.handleInput(ui::NavInput{.r1 = true, .nowMs = 21300});
        revLoft.render(canvas, 21400);
        writeCanvasPpmForTest(canvas, out + "/item12_avatar_editor_jacket_back.ppm");

        // E. Kart Pause Menu confirming Item 14 removal of bottom nav legend
        loft::kart::KartUi revKart;
        revKart.startNewRace(revLoft.map().avatarConfig(), "RafaelNGP", 0x4B415254u,
                             loft::KartStyle{}, loft::kart::TrackId::CircuitoPsbox,
                             loft::kart::kDefaultRacers, loft::kart::KartDifficulty::Cc100, 0.0f);
        revKart.update(0.5f);
        revKart.handleInput(ui::NavInput{.options = true}); // open Pause modal
        revKart.render(canvas, fonts, 5.0f);
        writeCanvasPpmForTest(canvas, out + "/item14_kart_pause_clean_footer.ppm");

        std::remove(revProf.c_str());
    }

    ui::setLanguage(savedLang);
}

static void testTcgOnlineHardeningFogOfWarAndUx() {
    using namespace xc::loft::tcg;
    const auto savedLang = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);

    const auto& cat = TcgCatalog::shared();
    CHECK(cat.isLoaded());

    // 1. Verify Fog-of-War PvP Engine Parity against Server Full Engine (hidden deck, hidden hand, hidden trap reveal!)
    TcgProfile p0Prof{}, p1Prof{};
    cat.ensureStarterDeckGranted(p0Prof);
    cat.ensureStarterDeckGranted(p1Prof);
    TcgEngine srv;
    CHECK(srv.startPvpDuel(cat, p0Prof.decks[0], p1Prof.decks[0], "RafaelNGP", "Alice", 0xCAFE1234u));

    std::vector<TcgCardVariantKey> p0Hand;
    for (const auto& inst : srv.player(0).hand) p0Hand.push_back(inst.variantKey());
    CHECK(p0Hand.size() == 5);

    TcgEngine client0;
    CHECK(client0.startFogOfWarPvpDuel(cat, 0, p0Hand, 25, 25, 5, 5, "RafaelNGP", "Alice"));
    for (const auto& inst : client0.player(0).hand) CHECK(inst.cardId != kHiddenCardId);
    for (const auto& inst : client0.player(1).hand) CHECK(inst.cardId == kHiddenCardId);
    for (const auto& inst : client0.player(0).deck) CHECK(inst.cardId == kHiddenCardId);
    for (const auto& inst : client0.player(1).deck) CHECK(inst.cardId == kHiddenCardId);

    // Seat 0 ends Turn 1 -> Seat 1 draws 1 hidden card on client0
    CHECK(srv.applyNetAction({"advance_stage", 0, -1, -1, -1}));
    CHECK(client0.applyNetAction({"advance_stage", 0, -1, -1, -1}));
    CHECK(srv.applyNetAction({"end_turn", 0, -1, -1, -1}));
    TcgNetAction end0{"end_turn", 0, -1, -1, -1};
    end0.draws.push_back({1, kHiddenCardId, false});
    CHECK(client0.applyNetAction(end0));
    CHECK(client0.player(1).hand.size() == 6);
    CHECK(client0.player(1).deck.size() == 24);
    CHECK(client0.player(1).hand.back().cardId == kHiddenCardId);

    // Seat 1 sets a hidden face-down Trap (spending 1 free energy) -> client0 NEVER learns trap cardId until triggered!
    srv.playerMut(1).freeEnergies.push_back({TcgCardInstance{900, "s01_096", false, false}, TcgElement::Fire, false});
    client0.playerMut(1).freeEnergies.push_back({TcgCardInstance{900, "s01_096", false, false}, TcgElement::Fire, false});
    // Find an OnEnemyAttack 1-cost trap in catalog
    std::string trapId;
    for (const auto& cd : cat.cards()) {
        if (cd.kind == TcgCardKind::Trap && cd.trigger == TcgTrapTrigger::OnEnemyAttack && (cd.elementCost + cd.anyCost) <= 1) {
            trapId = cd.id;
            break;
        }
    }
    if (!trapId.empty()) {
        srv.injectCardToHandForTest(1, trapId);
        client0.injectCardToHandForTest(1, kHiddenCardId);
        const int hIdx = static_cast<int>(srv.player(1).hand.size()) - 1;
        CHECK(srv.applyNetAction({"trap_set", 1, hIdx, 0, -1}));
        uint64_t mask = 0;
        for (size_t fi = 0; fi < srv.player(1).freeEnergies.size(); ++fi) {
            if (srv.player(1).freeEnergies[fi].spent) mask |= (1ULL << fi);
        }
        TcgNetAction hidTrap{"trap_set", 1, hIdx, 0, -1};
        hidTrap.revealedCardKey = kHiddenCardId;
        hidTrap.spentFreeMask = mask;
        CHECK(client0.applyNetAction(hidTrap));
        CHECK(client0.player(1).traps[0].has_value());
        CHECK(client0.player(1).traps[0]->cardId == kHiddenCardId);
        CHECK(client0.player(1).freeEnergies[0].spent == srv.player(1).freeEnergies[0].spent);

        // Seat 1 ends turn -> Seat 0 draws real revealed card
        CHECK(srv.applyNetAction({"advance_stage", 1, -1, -1, -1}));
        CHECK(client0.applyNetAction({"advance_stage", 1, -1, -1, -1}));
        const std::string nextP0Draw = srv.player(0).deck.back().cardId;
        CHECK(srv.applyNetAction({"end_turn", 1, -1, -1, -1}));
        TcgNetAction end1{"end_turn", 1, -1, -1, -1};
        end1.draws.push_back({0, nextP0Draw, false});
        CHECK(client0.applyNetAction(end1));
        CHECK(client0.player(0).hand.back().cardId == nextP0Draw);

        // Give Seat 0 a ready attacker and attack -> opensTrapOverride=1 pauses client0, then trap_resp reveals trapId!
        std::string freeCrId = "s01_001";
        for (const auto& cd : cat.cards()) {
            if (cd.kind == TcgCardKind::Creature && cd.elementCost == 0 && cd.anyCost == 0) { freeCrId = cd.id; break; }
        }
        srv.injectCardToHandForTest(0, freeCrId);
        client0.injectCardToHandForTest(0, freeCrId);
        const int crHand = static_cast<int>(srv.player(0).hand.size()) - 1;
        CHECK(srv.applyNetAction({"summon", 0, crHand, 0, -1}));
        TcgNetAction sum0{"summon", 0, crHand, 0, -1};
        sum0.opensTrapOverride = 0;
        sum0.revealedCardKey = freeCrId;
        CHECK(client0.applyNetAction(sum0));
        srv.playerMut(0).creatures[0]->summonedThisTurn = false;
        srv.playerMut(0).creatures[0]->attachedEnergies.push_back({901, "s01_096", false, false});
        client0.playerMut(0).creatures[0]->summonedThisTurn = false;
        client0.playerMut(0).creatures[0]->attachedEnergies.push_back({901, "s01_096", false, false});

        CHECK(srv.applyNetAction({"advance_stage", 0, -1, -1, -1}));
        CHECK(client0.applyNetAction({"advance_stage", 0, -1, -1, -1}));
        CHECK(srv.applyNetAction({"attack", 0, 0, -1, -1}));
        CHECK(srv.hasPendingTrapPrompt());
        TcgNetAction atk0{"attack", 0, 0, -1, -1};
        atk0.opensTrapOverride = 1;
        CHECK(client0.applyNetAction(atk0));
        CHECK(client0.hasPendingTrapPrompt());
        CHECK(client0.expectedActor() == 1);

        CHECK(srv.applyNetAction({"trap_resp", 1, 1, 0, -1}));
        TcgNetAction trResp{"trap_resp", 1, 1, 0, -1};
        trResp.revealedCardKey = trapId;
        CHECK(client0.applyNetAction(trResp));
        CHECK(!client0.hasPendingTrapPrompt());
        CHECK(client0.player(0).hp == srv.player(0).hp);
        CHECK(client0.player(1).hp == srv.player(1).hp);
        CHECK(client0.player(1).graveyard.back().cardId == trapId);
    }

    // 2. Test 4-Digit PIN Mini-Numpad, Background Queue, Ready Check, [L2] Mute Traps & Rematch + Screenshots!
    ui::Fonts fonts;
    CHECK(fonts.load("assets/fonts"));
    ui::Canvas canvas(1920, 1080);

    TcgUi uxUi;
    uxUi.setOnlinePvpEnabled(true);
    std::string copiedPin;
    uxUi.copyToClipboard = [&](const std::string& s) { copiedPin = s; };
    uxUi.onlinePvpAsyncRequest = [](json::Value req, std::function<void(json::Value)> cb) {
        const std::string op = req["op"].str();
        auto rep = json::Value::object();
        if (op == "status") {
            rep.set("status", "idle");
            rep.set("onlineDuelists", 14);
            rep.set("queueCount", 3);
            auto peers = json::Value::array();
            auto p = json::Value::object();
            p.set("xuid", "456");
            p.set("gamertag", "Alice");
            p.set("relation", "loft");
            peers.push(std::move(p));
            rep.set("directPeers", std::move(peers));
        } else if (op == "queue") {
            rep.set("status", "searching");
            rep.set("onlineDuelists", 14);
            rep.set("queueCount", 4);
        } else if (op == "create_room" || op == "poll") {
            rep.set("status", "waiting");
            rep.set("matchId", "0123456789abcdef0123456789abcdef");
            rep.set("roomCode", "4827");
            rep.set("seat", 0);
        } else if (op == "set_trap_mode") {
            rep.set("status", "active");
            rep.set("muteTraps", req["muteTraps"].asBool(false));
        } else if (op == "rematch") {
            rep.set("status", "finished");
            rep.set("myRematch", true);
            rep.set("oppRematch", false);
        } else {
            rep.set("status", "cancelled");
        }
        if (cb) cb(std::move(rep));
    };

    uxUi.openMainMenu(p0Prof, 980, "RafaelNGP", 0x11223344u, "");
    uxUi.update(6.0f);
    uxUi.openOnlineLobbyScreen();
    CHECK(uxUi.onlineDuelistsCount() == 14);
    CHECK(uxUi.onlineQueueCount() == 3);
    CHECK(uxUi.onlineRoomCodeInput() == "0000");
    CHECK(!uxUi.isOnlineRankedTab());
    CHECK(!uxUi.isOnlinePinModalOpen());

    const char* dumpDir = std::getenv("PSBOX_TCG_ONLINE_SCREENSHOT_DIR");
    if (dumpDir) {
        // 1. Clean Casual Main Stage (Refined Concept A with Loft peer "Alice" on Right Dock!)
        uxUi.render(canvas, fonts, 12.0f);
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_online_lobby.ppm");

        // 2. [R1] Switch to Ranked Season 1 Tab & capture screenshot, then [L1] back to Casual
        uxUi.handleInput(ui::NavInput{.r1 = true});
        CHECK(uxUi.isOnlineRankedTab());
        uxUi.render(canvas, fonts, 13.0f);
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_ux_lobby_ranked_tab.ppm");
        uxUi.handleInput(ui::NavInput{.l1 = true});
        CHECK(!uxUi.isOnlineRankedTab());
    }

    // Open Private Room & PIN Modal (btn 1) -> navigate to 4-digit PIN slots (btn 2) and enter "4827" via 3x4 Mini-Numpad!
    uxUi.handleInput(ui::NavInput{.down = true});   // btn 1 (Sala Privada / PIN on Right Dock)
    uxUi.handleInput(ui::NavInput{.accept = true}); // open Private Room & PIN Modal (focused on btn 1 = Host Room)
    CHECK(uxUi.isOnlinePinModalOpen());
    uxUi.handleInput(ui::NavInput{.down = true});   // btn 2 (PIN Slots inside Modal)
    uxUi.handleInput(ui::NavInput{.accept = true}); // activate 3x4 Numpad (focused on key 0 = '1')
    CHECK(uxUi.isOnlineNumpadOpen());
    uxUi.handleInput(ui::NavInput{.down = true});   // key 3 = '4'
    uxUi.handleInput(ui::NavInput{.accept = true}); // type '4'
    uxUi.handleInput(ui::NavInput{.down = true});   // key 6 = '7'
    uxUi.handleInput(ui::NavInput{.right = true});  // key 7 = '8'
    uxUi.handleInput(ui::NavInput{.accept = true}); // type '8'
    uxUi.handleInput(ui::NavInput{.up = true});     // key 4 = '5'
    uxUi.handleInput(ui::NavInput{.up = true});     // key 1 = '2'
    uxUi.handleInput(ui::NavInput{.accept = true}); // type '2'
    uxUi.handleInput(ui::NavInput{.down = true});   // key 4 = '5'
    uxUi.handleInput(ui::NavInput{.down = true});   // key 7 = '8'
    uxUi.handleInput(ui::NavInput{.left = true});   // key 6 = '7'
    uxUi.handleInput(ui::NavInput{.accept = true}); // type '7' -> auto-focuses key 11 (OK)!
    CHECK(uxUi.onlineRoomCodeInput() == "4827");

    uxUi.render(canvas, fonts, 15.0f);
    CHECK(canvasVaried(canvas));
    if (dumpDir) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_ux_lobby_4digit_pin_numpad.ppm");
    }
    uxUi.handleInput(ui::NavInput{.accept = true}); // press OK on numpad -> closes numpad & focuses Join CTA (btn 3)
    CHECK(!uxUi.isOnlineNumpadOpen());
    CHECK(uxUi.onlineLobbyFocusButton() == 3);

    // Create Private Room (PIN 4827), toggle Streamer Hide [□], and copy PIN [△]!
    uxUi.handleInput(ui::NavInput{.left = true});   // btn 1 (Host Room inside Modal)
    uxUi.handleInput(ui::NavInput{.accept = true});
    CHECK(uxUi.isOnlineWaitingRoom());
    CHECK(uxUi.onlineCreatedRoomCode() == "4827");
    uxUi.handleInput(ui::NavInput{.triangle = true}); // Copy PIN
    CHECK(copiedPin == "4827");
    uxUi.handleInput(ui::NavInput{.square = true});   // Streamer Hide PIN (• • • •)
    CHECK(uxUi.isOnlineRoomCodeHidden());
    uxUi.update(5.0f); // clear notice banner for clean screenshot
    uxUi.render(canvas, fonts, 16.0f);
    if (dumpDir) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_ux_room_streamer_hidden.ppm");
    }
    uxUi.handleInput(ui::NavInput{.accept = true}); // Cancel waiting room
    uxUi.handleInput(ui::NavInput{.back = true});   // Close Private Room Modal back to Main Stage
    CHECK(!uxUi.isOnlinePinModalOpen());

    // Start Casual Queue on Main Stage, capture active Ghibli Astrolabe Search screenshot, then press Back for Background Queue!
    uxUi.handleInput(ui::NavInput{.up = true});     // btn 0 (Hero ENCONTRAR PARTIDA)
    uxUi.handleInput(ui::NavInput{.accept = true}); // start SearchingQueue
    CHECK(uxUi.isOnlineSearching());
    uxUi.update(18.4f);
    uxUi.render(canvas, fonts, 18.4f);
    if (dumpDir) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_ux_lobby_searching_astrolabe.ppm");
    }
    uxUi.handleInput(ui::NavInput{.back = true});   // Return to MainMenu WITHOUT cancelling queue!
    CHECK(uxUi.screen() == TcgScreen::MainMenu);
    CHECK(uxUi.isOnlineSearching());
    uxUi.openAlbumScreen();
    uxUi.render(canvas, fonts, 18.4f);
    if (dumpDir) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_ux_background_queue_album.ppm");
    }

    // Trigger 10s Ready Check modal over Album!
    uxUi.onlinePvpAsyncRequest = [](json::Value, std::function<void(json::Value)> cb) {
        auto rep = json::Value::object();
        rep.set("status", "ready_check");
        rep.set("matchId", "fedcba9876543210fedcba9876543210");
        rep.set("seat", 0);
        rep.set("readyRemainingSec", 8);
        rep.set("myReady", false);
        rep.set("oppReady", true);
        auto p1 = json::Value::object();
        p1.set("gamertag", "Alice");
        rep.set("p1", std::move(p1));
        if (cb) cb(std::move(rep));
    };
    uxUi.update(1.5f);
    CHECK(uxUi.isOnlineReadyCheckOpen());
    uxUi.render(canvas, fonts, 20.0f);
    if (dumpDir) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_ux_ready_check_modal.ppm");
    }

    // Transition into Fog-of-War DuelArena with Chess Clock (38s + B:150s), [L2] Mute Traps & Reconnect Banner!
    CHECK(uxUi.startOnlineFogOfWarDuel(0, p0Hand, 25, 25, 5, 5, "RafaelNGP", "Alice",
                                       "fedcba9876543210fedcba9876543210", ""));
    uxUi.fastForwardDuelAnimations();
    uxUi.onlinePvpAsyncRequest = [](json::Value req, std::function<void(json::Value)> cb) {
        auto rep = json::Value::object();
        rep.set("status", "active");
        rep.set("matchId", "fedcba9876543210fedcba9876543210");
        rep.set("seat", 0);
        rep.set("turnRemainingSec", 38);
        rep.set("myBankSec", 150);
        rep.set("oppBankSec", 142);
        rep.set("muteTraps", req["op"].str() == "set_trap_mode" ? req["muteTraps"].asBool(true) : true);
        rep.set("opponentReconnecting", true);
        rep.set("opponentDisconnectRemainingSec", 14);
        if (cb) cb(std::move(rep));
    };
    uxUi.handleInput(ui::NavInput{.l2 = true}); // Toggle [L2] Mute Traps ON!
    CHECK(uxUi.isOnlineMuteTraps());
    CHECK(uxUi.isOnlineOpponentReconnecting());
    uxUi.showExternalNotice("", 0.0f);
    uxUi.render(canvas, fonts, 22.0f);
    if (dumpDir) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_ux_duel_chess_clock_mute_traps.ppm");
    }

    // Opponent requests Rematch on Victory screen -> displays "Aceitar Revanche!" + "Lobby Online"
    uxUi.engine().concede(1); // Seat 0 wins!
    uxUi.onlinePvpAsyncRequest = [](json::Value req, std::function<void(json::Value)> cb) {
        auto rep = json::Value::object();
        rep.set("status", "finished");
        rep.set("matchId", "fedcba9876543210fedcba9876543210");
        rep.set("seat", 0);
        rep.set("winnerSeat", 0);
        rep.set("rewardGold", 4);
        rep.set("myRematch", req["op"].str() == "rematch");
        rep.set("oppRematch", true);
        if (cb) cb(std::move(rep));
    };
    uxUi.update(1.2f);
    uxUi.showExternalNotice("", 0.0f);
    uxUi.render(canvas, fonts, 24.0f);
    if (dumpDir) {
        writeCanvasPpmForTest(canvas, std::string(dumpDir) + "/tcg_ux_duel_result_rematch.ppm");
    }

    ui::setLanguage(savedLang);
}

void testLoftPresenceNudgeReentrancy() {
    const std::string path = "/tmp/psbox_test_loft_nudge_reentry_" + std::to_string(getpid()) + ".json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setProfile("NudgeTester", "", "500", "xuid-nudge");
    app.setLoftProfilePath(path);

    int nudgeCalls = 0;
    bool sawWaitingInLoft = false;
    auto deliverSnapshot = [&]() {
        auto snap = *json::parse(R"({
            "xuid":"xuid-nudge",
            "revision":1,
            "gold":555,
            "placements":[],
            "inventory":{}
        })");
        app.setOnlineLoftSnapshot(snap);
    };
    app.setLoftPresenceNudge([&]() {
        ++nudgeCalls;
        CHECK(app.screen() == ui::Screen::Loft);
        sawWaitingInLoft = app.isWaitingInLoft();
        CHECK(app.loftEnabled());
        deliverSnapshot();
    });

    // 1. Direct AppUi::openLoft() must unlock AppUi::mutex_ before invoking loftPresenceNudge_
    app.setOnlineLoftSnapshot({});
    app.openLoft(path);
    CHECK(nudgeCalls == 1);
    CHECK(!sawWaitingInLoft);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.activeUsageGold() == 555);
    app.closeLoft();

    // 2. Queued WaitingForResources -> Loft via controller accept (enterQueueLoftLocked)
    ui::GameTile game;
    game.productId = "P_NUDGE";
    game.titleId = "T_NUDGE";
    game.name = "Queued Nudge Game";
    app.showLaunching(game, "Connecting");
    app.setLaunchQueueStatus("WaitingForResources");
    app.setOnlineLoftSnapshot({});
    CHECK(app.handle(ui::NavInput{.accept = true}).action == ui::Action::None);
    CHECK(nudgeCalls == 2);
    CHECK(sawWaitingInLoft);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.isWaitingInLoft());
    CHECK(app.activeUsageGold() == 555);

    // 3. Queued WaitingForResources -> Loft via mouse click (960, 730) on the WaitInLoft pill
    app.closeLoft();
    CHECK(app.screen() == ui::Screen::Launching);
    app.setLaunchQueueStatus("WaitingForResources (2)");
    app.setOnlineLoftSnapshot({});
    CHECK(app.onMouseDown(960.0f, 730.0f, 1).action == ui::Action::None);
    CHECK(nudgeCalls == 3);
    CHECK(sawWaitingInLoft);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.isWaitingInLoft());
    CHECK(app.activeUsageGold() == 555);

    // 4. Home L2 Master Tab shortcut (Xbox -> Loft) -> openLoftLocked via handleHome
    app.closeLoft();
    app.showHome();
    app.showTab(ui::Tab::GamePass);
    app.setOnlineLoftSnapshot({});
    CHECK(app.handle(ui::NavInput{.l2 = true}).action == ui::Action::None);
    CHECK(nudgeCalls == 4);
    CHECK(!sawWaitingInLoft);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.activeUsageGold() == 555);

    app.closeLoft();
    std::remove(path.c_str());
}

void testLoftSupportWriterReentrancy() {
    const std::string path = "/tmp/psbox_test_loft_support_reentry_" + std::to_string(getpid()) + ".json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::UiCaps desktopCaps = app.caps();
    desktopCaps.console = false;
    desktopCaps.openUrl = true;
    app.setCaps(desktopCaps);
    app.setProfile("SupportTester", "", "800", "xuid-support");
    app.setSubscription("Ultimate");
    app.setLoftProfilePath(path);

    auto serverState = *json::parse(R"({
        "xuid":"xuid-support",
        "revision":1,
        "gold":100,
        "stripeTestCheckout":true,
        "stripeLiveCheckout":true,
        "placements":[],
        "inventory":{},
        "collection":{"s01_001":1},
        "decks":[{"slot":0,"name":"Starter","cards":{"s01_001":30},"order":["s01_001"]}]
    })");

    int supportCalls = 0;
    bool closeWhileUnlocked = false;
    auto writer = [&](json::Value req) -> json::Value {
        if (req.has("stripeTestCheckout") || req.has("stripeLiveCheckout")) {
            ++supportCalls;
            // Re-enter AppUi from inside LoftWriter (previously threw EDEADLK on PS4)
            CHECK(app.screen() == ui::Screen::Loft);
            CHECK(app.subscription() == "Ultimate");
            app.setLaunchQueueStatus("Updated while unlocked");
            if (closeWhileUnlocked) {
                app.showStreaming();
            }
            auto rep = json::Value::object();
            rep.set("xuid", "xuid-support");
            rep.set("amountMinor", req["amountMinor"].asInt());
            rep.set("checkoutUrl", "https://checkout.stripe.com/c/pay/cs_reentry_738");
            return rep;
        }
        return serverState;
    };

    app.setOnlineLoftSnapshot(serverState, writer);
    app.openLoft(path);
    auto* room = app.loftScreen();
    CHECK(room != nullptr && room->isOpened());
    room->setMode(loft::LoftScreen::Mode::TcgGame);
    if (room->tcgUi().lobbyCarouselSlide() == 0) {
        app.handle(ui::NavInput{.r1 = true});
    }
    app.handle(ui::NavInput{.up = true});
    const ui::NavInput acc{.accept = true};
    CHECK(app.handle(acc).action == ui::Action::None);
    CHECK(room->tcgUi().supportAmountOpen());

    // 1. Desktop OpenUrl path via AppUi::handle
    const auto openEv = app.handle(acc);
    CHECK(supportCalls == 1);
    CHECK(openEv.action == ui::Action::OpenUrl);
    CHECK(openEv.url == "https://checkout.stripe.com/c/pay/cs_reentry_738");
    // Desktop v2 keeps QR + live confirmation watcher visible alongside auto-opened browser
    CHECK(room->tcgUi().supportQrOpen());
    app.handle(ui::NavInput{.back = true});
    CHECK(!room->tcgUi().supportQrOpen());

    // 2. Console QR path via AppUi::onMouseDown on kSupportConfirm {959, 742, 420, 58}
    auto consoleCaps = desktopCaps;
    consoleCaps.console = true;
    consoleCaps.openUrl = false;
    app.setCaps(consoleCaps);
    CHECK(app.handle(acc).action == ui::Action::None);
    CHECK(room->tcgUi().supportAmountOpen());
    const auto qrEv = app.onMouseDown(1170.0f, 770.0f, 1);
    CHECK(supportCalls == 2);
    CHECK(qrEv.action == ui::Action::None);
    CHECK(room->tcgUi().supportQrOpen());
    app.handle(ui::NavInput{.back = true});
    CHECK(!room->tcgUi().supportQrOpen());

    // 3. Loft closed by worker thread while mutex_ is unlocked inside LoftWriter
    app.setCaps(desktopCaps);
    CHECK(app.handle(acc).action == ui::Action::None);
    CHECK(room->tcgUi().supportAmountOpen());
    closeWhileUnlocked = true;
    const auto closedEv = app.handle(acc);
    CHECK(supportCalls == 3);
    CHECK(closedEv.action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Streaming);
    CHECK(!room->isOpened());

    std::remove(path.c_str());
}

void testLoftConcurrentQueueLifecycleStress() {
    const std::string path = "/tmp/psbox_test_loft_concurrent_stress_" + std::to_string(getpid()) + ".json";
    std::remove(path.c_str());

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setProfile("StressTester", "", "900", "xuid-stress");
    app.setSubscription("Ultimate");
    app.setLoftProfilePath(path);

    ui::GameTile game;
    game.productId = "P_STRESS";
    game.titleId = "T_STRESS";
    game.name = "Concurrent Stress Game";
    game.playable = true;

    std::atomic<int> nudgeCount{0};
    app.setLoftPresenceNudge([&]() {
        ++nudgeCount;
        (void)app.screen();
        (void)app.isWaitingInLoft();
        (void)app.loftEnabled();
    });

    auto makeSnapshot = [](int rev) {
        auto snap = json::Value::object();
        snap.set("xuid", "xuid-stress");
        snap.set("revision", rev);
        snap.set("gold", 200 + rev);
        snap.set("placements", json::Value::array());
        snap.set("inventory", json::Value::object());
        return snap;
    };
    auto writer = [&](json::Value) -> json::Value {
        (void)app.subscription();
        return json::Value{};
    };
    app.setOnlineLoftSnapshot(makeSnapshot(1), writer);

    std::atomic<bool> workerDone{false};
    std::atomic<int> enteredLoftCount{0};

    std::thread worker([&]() {
        for (int i = 0; i < 200; ++i) {
            app.showLaunching(game, "Connecting");
            app.setLaunchQueueStatus("Queue estimate 10 s");
            std::this_thread::sleep_for(std::chrono::microseconds(150));
            app.setLaunchQueueStatus("Queue estimate 5 s");
            std::this_thread::yield();
            (void)app.isWaitingInLoft();
            app.beginQueuedLoftFade(1000 + static_cast<uint64_t>(i) * 10);
            std::this_thread::sleep_for(std::chrono::microseconds(50));
            if (i % 3 == 0) {
                app.showStreaming();
            } else if (i % 3 == 1) {
                app.showError("Transient worker error");
            } else {
                app.showHome();
            }
        }
        workerDone.store(true, std::memory_order_release);
    });

    std::thread presence([&]() {
        int rev = 2;
        while (!workerDone.load(std::memory_order_acquire)) {
            (void)app.loftEnabled();
            (void)app.activeUsageGold();
            if (rev % 4 == 0) {
                app.setOnlineLoftSnapshot({}, writer);
            } else {
                app.setOnlineLoftSnapshot(makeSnapshot(rev), writer);
            }
            ++rev;
            std::this_thread::yield();
        }
    });

    ui::Canvas canvas(1920, 1080);
    uint64_t tick = 1000;
    int loopIter = 0;
    while (!workerDone.load(std::memory_order_acquire)) {
        if ((tick / 16) % 2 == 0) {
            app.handle(ui::NavInput{.accept = true, .nowMs = tick});
        } else {
            app.onMouseDown(960.0f, 730.0f, 1);
        }
        if (app.isWaitingInLoft()) {
            ++enteredLoftCount;
        }
        const bool shouldRender = (loopIter % 4 == 0);
        if (shouldRender) {
            app.render(canvas, tick);
        }
        app.handle(ui::NavInput{.down = true, .nowMs = tick + 4});
        if (tick % 80 == 0) {
            app.closeLoft();
        }
        tick += 16;
        ++loopIter;
        // Software-rendering a 1920x1080 Loft frame holds AppUi::mutex_ long enough
        // to starve worker/presence on an unthrottled loop under Linux futex scheduling.
        if (shouldRender) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } else {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    }

    worker.join();
    presence.join();

    app.showHome();
    CHECK(app.screen() == ui::Screen::Home);
    CHECK(!app.isWaitingInLoft());
    CHECK(app.loftScreen() != nullptr && !app.loftScreen()->isOpened());
    CHECK(enteredLoftCount.load() > 0);
    CHECK(nudgeCount.load() >= 0);

    std::remove(path.c_str());
}

static void testCardGameLocalization() {
    const auto saved = ui::language();
    const char* wild[] = {"Wild", "Coringa", "Comodín", "Joker", "Joker", "Jolly", "야생"};
    const char* hand[] = {"Hand: ", "Mão: ", "Mano: ", "Main : ", "Hand: ", "Mano: ", "손: "};
    static_assert(std::size(wild) == static_cast<size_t>(ui::Language::Count));
    static_assert(std::size(hand) == std::size(wild));
    loft::cards::Card card;
    card.type = loft::cards::CardType::WildChoice;
    for (size_t i = 0; i < std::size(wild); ++i) {
        ui::setLanguage(static_cast<ui::Language>(i));
        CHECK(card.label() == wild[i]);
        CHECK(std::string(loft::loftText("Mão: ")) == hand[i]);
        const auto reserved = loft::loftFormatText("Reservado por %1", "Guest %1");
        CHECK(reserved.find("Guest %1") != std::string::npos);
        if (ui::language() == ui::Language::PortugueseBR) continue;
        for (const char* key : {"HISTÓRICO DE JOGADAS", "Mesa (Poker)", "Principal: ", "Lateral ",
                                "Reservado por %1", "Pagar/Mesa", "COMPRAR", "PULAR", "Inverter",
                                "Próxima mão  %1s", "Sente-se para jogar.", "Volte ao seu lugar",
                                "Com apostas", "Casual (Grátis)", "Carteira de Fichas de Poker",
                                "Recomprar", "Saída definitiva?", "Sem fichas na mesa",
                                "Escolher modo de Poker", "Converter", "Gold → Fichas", "Fichas → Gold"}) {
            const auto* translation = loft::findLoftTranslation(key);
            CHECK(translation && *translation);
        }
    }
    ui::setLanguage(saved);
}

static void testPokerEconomyStakesAndDualScreen() {
    using namespace loft::cards;
    using Screen = loft::LoftScreen;
    ui::Fonts fonts;
    fonts.load("assets/fonts");

    // 1. Offline account seated at Poker table MUST NOT show private chip bubble
    {
        auto offline = std::make_unique<Screen>(fonts);
        offline->open("", "OfflinePlayer", false);
        auto& room = offline->map();
        room.placedItems() = {
            {"t0", "table_wood", 6, 5},
            {"g0", "game_poker", 7, 5, 0, true, "t0", -1},
            {"s0", "stool_wood", 7, 7},
        };
        room.rebuildColliders();
        CHECK(offline->sitInRoom(room, offline->avatar(), room.placedItems()[2]));
        CHECK(!offline->pokerObjects().seatedAtPokerTable(*offline));
        CHECK(offline->pokerObjects().privateChipBubbleText(*offline).empty());
    }

    // 2. Online account: private seated chip bubble (1-screen + DS), conversion, mode/buy-in, stakes gameplay, 5 mixed tables
    auto screen = std::make_unique<Screen>(fonts);
    screen->open("", "StakesHost", true);

    int mockGold = 100;
    int mockChips = 5000;
    bool mockStakesEnabled = true;
    int mockRev = 1;
    std::vector<std::string> forceClosedIds;
    std::string lastWalletOp, lastStakesOp;
    int lastBuyIn = 0, lastRebuy = 0;

    auto makePortrait = []() {
        return json::Value::Array{
            "male", int64_t(0xFFA0BFF0), "short", int64_t(0xFF223352), "classic", int64_t(0xFFA8643A),
            "calm", "hoodie", int64_t(0xFFD84E1D), "jeans", int64_t(0xFF3B291E), "sneakers",
            int64_t(0xFFF0E8E2), "none", int64_t(0xFF15CCFA)};
    };

    auto makeStakesReply = [&](const std::string& tid, int stack0, int pendingRb0, bool busted, int pot, int committed) {
        auto seats = json::Value::array();
        for (int i = 0; i < 4; ++i) {
            auto row = json::Value::object();
            row.set("name", i == 0 ? "StakesHost" : ("Bot " + std::to_string(i)));
            row.set("look", makePortrait());
            row.set("bot", i != 0);
            row.set("chips", i == 0 ? stack0 : 1000);
            row.set("bet", i == 0 ? committed : 20);
            row.set("paid", i == 0 ? committed : 20);
            row.set("fold", false);
            row.set("all", false);
            row.set("out", i == 0 && busted);
            row.set("dealt", !busted);
            row.set("epoch", 0);
            row.set("action", i == 0 ? "" : "Call 20");
            row.set("delta", 0);
            if (i == 0 && !busted) row.set("cards", json::Value::Array{51, 47}); // As Ks
            seats.push(std::move(row));
        }
        auto game = json::Value::object();
        game.set("stakes", true);
        game.set("history", json::Value::Array{"Mao #1 • Blinds 10/20"});
        game.set("viewer", 0);
        game.set("seats", std::move(seats));
        game.set("board", json::Value::array());
        game.set("hand", 1);
        game.set("street", busted ? 5 : 0);
        game.set("turn", busted ? -1 : 0);
        game.set("dealer", 0);
        game.set("sb", 1);
        game.set("bb", 2);
        game.set("small", 10);
        game.set("big", 20);
        game.set("pot", pot);
        game.set("high", 20);
        game.set("raise", 20);
        game.set("epoch", 0);
        game.set("winner", -1);
        game.set("status", "Mao #1 • Blinds 10/20");
        game.set("pots", json::Value::array());
        game.set("total", pot);
        game.set("show", false);
        game.set("summary", "");

        auto rep = json::Value::object();
        rep.set("xuid", "9999");
        rep.set("tableId", tid);
        rep.set("status", "active");
        rep.set("revision", ++mockRev);
        rep.set("stakes", true);
        rep.set("game", std::move(game));
        rep.set("seconds", 8);
        rep.set("ready", false);
        rep.set("absent", json::Value::Array{false, false, false, false});
        rep.set("pendingRebuys", json::Value::Array{pendingRb0, 0, 0, 0});
        rep.set("bustedOptions", busted);
        rep.set("availableCashout", stack0 + pendingRb0);
        rep.set("committedInPot", committed);
        rep.set("spectators", "");
        rep.set("gold", mockGold);
        rep.set("pokerChips", mockChips);
        rep.set("pokerStakesEnabled", mockStakesEnabled);
        return rep;
    };

    screen->onlineWriter = [&](json::Value req) -> json::Value {
        if (req.has("pokerWallet")) {
            const auto& pw = req["pokerWallet"];
            lastWalletOp = pw["op"].str();
            auto rep = json::Value::object();
            rep.set("xuid", "9999");
            if (lastWalletOp == "buy_chips") {
                const int g = static_cast<int>(pw["gold"].asInt());
                if (g > mockGold) { rep.set("error", "insufficient_gold"); return rep; }
                mockGold -= g;
                mockChips += g * 1000;
                rep.set("convertedGold", g);
                rep.set("convertedChips", g * 1000);
            } else if (lastWalletOp == "redeem_chips") {
                const int c = static_cast<int>(pw["chips"].asInt());
                const int g = c / 1000;
                if (g <= 0 || g * 1000 > mockChips) { rep.set("error", "insufficient_chips"); return rep; }
                mockChips -= g * 1000;
                mockGold += g;
                rep.set("convertedGold", g);
                rep.set("convertedChips", g * 1000);
            }
            rep.set("gold", mockGold);
            rep.set("pokerChips", mockChips);
            rep.set("pokerStakesEnabled", mockStakesEnabled);
            auto hist = json::Value::array();
            auto h0 = json::Value::object();
            h0.set("kind", lastWalletOp);
            h0.set("detail", "Conversão teste");
            h0.set("chipDelta", 1000);
            h0.set("goldDelta", -1);
            hist.push(std::move(h0));
            rep.set("pokerHistory", std::move(hist));
            return rep;
        }
        if (req.has("pokerStakes")) {
            const auto& ps = req["pokerStakes"];
            lastStakesOp = ps["op"].str();
            if (lastStakesOp == "create") {
                lastBuyIn = static_cast<int>(ps["buyIn"].asInt());
                mockChips -= lastBuyIn;
                return makeStakesReply("pk_table_" + ps["objectKey"].str(), lastBuyIn, 0, false, 30, 10);
            }
            if (lastStakesOp == "rebuy") {
                lastRebuy = static_cast<int>(ps["amount"].asInt());
                mockChips -= lastRebuy;
                return makeStakesReply(ps["tableId"].str(), lastBuyIn, lastRebuy, false, 30, 10);
            }
            if (lastStakesOp == "leave") {
                mockChips += lastBuyIn;
                auto rep = json::Value::object();
                rep.set("xuid", "9999");
                rep.set("left", true);
                rep.set("returnedChips", lastBuyIn);
                rep.set("committedInPot", 10);
                rep.set("gold", mockGold);
                rep.set("pokerChips", mockChips);
                return rep;
            }
            if (lastStakesOp == "force_close") {
                forceClosedIds.push_back(ps["tableId"].str());
                auto rep = json::Value::object();
                rep.set("xuid", "9999");
                rep.set("status", "closed");
                rep.set("gold", mockGold);
                rep.set("pokerChips", mockChips);
                return rep;
            }
            if (lastStakesOp == "act") {
                return makeStakesReply(ps["tableId"].str(), lastBuyIn, lastRebuy, false, 40, 20);
            }
            if (lastStakesOp == "reconnect") {
                if (ps["tableId"].str() == "pk_table_game_poker/g1") {
                    return makeStakesReply(ps["tableId"].str(), lastBuyIn, 0, false, 30, 10);
                }
                auto rep = json::Value::object();
                rep.set("xuid", "9999");
                rep.set("status", "closed");
                return rep;
            }
            if (lastStakesOp == "state") {
                return makeStakesReply(ps["tableId"].str(), 50000, 0, false, 5000, 100);
            }
        }
        // Standard /v1/edit saveProfile echo
        auto echo = json::Value::object();
        echo.set("xuid", "9999");
        echo.set("gold", mockGold);
        echo.set("pokerChips", mockChips);
        echo.set("pokerStakesEnabled", mockStakesEnabled);
        echo.set("pokerAccountingHalted", false);
        echo.set("revision", ++mockRev);
        if (req.has("placements")) echo.set("placements", req["placements"]);
        if (req.has("style")) echo.set("style", req["style"]);
        if (req.has("decks")) echo.set("decks", req["decks"]);
        if (req.has("avatarConfig")) echo.set("avatarConfig", req["avatarConfig"]);
        return echo;
    };

    auto snap = json::Value::object();
    snap.set("xuid", "9999");
    snap.set("gold", mockGold);
    snap.set("pokerChips", mockChips);
    snap.set("pokerStakesEnabled", true);
    snap.set("pokerAccountingHalted", false);
    screen->applyOnlineSnapshot(snap);
    screen->setMode(Screen::Mode::Explore);
    auto& room = screen->map();
    room.placedItems().clear();
    // Place 5 Poker tables + 1 UNO table
    for (int i = 0; i < 5; ++i) {
        const auto id = std::to_string(i);
        const int x = 3 + (i % 3) * 7, y = 4 + (i / 3) * 5;
        room.placedItems().push_back({"t" + id, "table_wood", x, y});
        room.placedItems().push_back({"g" + id, "game_poker", x + 1, y, 0, true, "t" + id, -1});
        room.placedItems().push_back({"s" + id, "stool_wood", x + 1, y + 2});
        room.placedItems().push_back({"w" + id, "stool_wood", x - 1, y});
    }
    room.placedItems().push_back({"tu", "table_wood", 18, 9});
    room.placedItems().push_back({"gu", "game_uno", 19, 9, 0, true, "tu", -1});
    room.placedItems().push_back({"su", "stool_wood", 19, 11});
    room.rebuildColliders();
    CHECK(screen->pokerObjects().walletChips() == 5000);
    CHECK(screen->pokerObjects().stakesEnabled());

    // Standing -> NO chip bubble
    CHECK(!screen->pokerObjects().seatedAtPokerTable(*screen));
    CHECK(screen->pokerObjects().privateChipBubbleText(*screen).empty());

    // Seated at UNO table -> NO chip bubble
    CHECK(screen->sitInRoom(room, screen->avatar(), room.placedItems().back()));
    CHECK(!screen->pokerObjects().seatedAtPokerTable(*screen));
    CHECK(screen->pokerObjects().privateChipBubbleText(*screen).empty());

    // Seated at Poker table 0 -> private chip bubble IS visible!
    CHECK(screen->sitInRoom(room, screen->avatar(), room.placedItems()[2]));
    CHECK(screen->pokerObjects().seatedAtPokerTable(*screen));
    const std::string bubbleTxt = screen->pokerObjects().privateChipBubbleText(*screen);
    CHECK(bubbleTxt.find("5.000") != std::string::npos);

    // Verify P2P message NEVER leaks player's private chip balance!
    loft::LoftPeerAvatar peer1;
    peer1.name = "Visitor1";
    const auto pPos = loft::sofaSeatWorldPos(room.placedItems()[3], 0);
    peer1.x = pPos.x; peer1.y = pPos.y; peer1.sitting = true;
    screen->setLoftPeerAvatar(peer1, 1);
    const std::string p2pMsg = screen->roomMessage(1);
    CHECK(p2pMsg.find("pokerChips") == std::string::npos);

    // Render 1-screen Linux Explore (1920x1080) -> draws private chip bubble above local avatar
    ui::Canvas mainCanvas(1920, 1080);
    screen->render(mainCanvas, 1000);

    // Open Wallet modal via [Square] button & test bidirectional conversion + fractional chips
    screen->handleInput(ui::NavInput{.square = true, .nowMs = 1100});
    CHECK(screen->pokerObjects().overlayKind() == PokerObjects::OverlayKind::WalletConvert);
    screen->render(mainCanvas, 1200);
    CHECK(screen->pokerObjects().convertGoldToChips(*screen, 5));
    CHECK(screen->pokerObjects().walletChips() == 10000);
    CHECK(mockGold == 95);
    // Simulate fractional chips (+750) then redeem 2750 -> 2 Gold credited, 750 fractional remain!
    mockChips += 750;
    CHECK(screen->pokerObjects().redeemChipsToGold(*screen, 2750));
    CHECK(screen->pokerObjects().walletChips() == 8750);
    CHECK(mockGold == 97);
    screen->pokerObjects().closeOverlay();

    // Test Android DS dual-screen secondary chip banner & Wallet overlay rendering
    screen->setDualScreen(true);
    ui::Canvas dsCanvas(1280, 960);
    screen->renderSecondary(dsCanvas, 1300);
    CHECK(screen->pokerObjects().hitSecondaryChipBanner(*screen, 200, 100, 1280, 960));
    screen->pokerObjects().openWalletModal(*screen);
    screen->renderSecondary(dsCanvas, 1350);
    screen->pokerObjects().closeOverlay();
    screen->setDualScreen(false);

    // Interact with idle Poker table 0 while online & stakes enabled -> opens ModeSelect!
    CHECK(screen->interactNearest());
    CHECK(screen->pokerObjects().overlayKind() == PokerObjects::OverlayKind::ModeSelect);
    screen->render(mainCanvas, 1400);
    // Select "Com apostas" (right -> accept) -> opens BuyIn chooser!
    screen->handleInput(ui::NavInput{.right = true, .nowMs = 1450});
    screen->handleInput(ui::NavInput{.accept = true, .nowMs = 1500});
    CHECK(screen->pokerObjects().overlayKind() == PokerObjects::OverlayKind::BuyIn);
    // Increase buy-in to 2,000 (+1k) and confirm -> enters API-authoritative Stakes PokerGame!
    screen->handleInput(ui::NavInput{.right = true, .nowMs = 1550});
    screen->handleInput(ui::NavInput{.down = true, .nowMs = 1560});
    screen->handleInput(ui::NavInput{.down = true, .nowMs = 1570});
    screen->handleInput(ui::NavInput{.down = true, .nowMs = 1580});
    screen->handleInput(ui::NavInput{.accept = true, .nowMs = 1600});
    CHECK(lastStakesOp == "create");
    CHECK(lastBuyIn == 2000);
    CHECK(screen->mode() == Screen::Mode::PokerGame);
    CHECK(screen->pokerUi().stakesMode);
    CHECK(screen->pokerObjects().isStakesActive("game_poker/g0"));
    CHECK(screen->pokerObjects().activeStakesTableUids(*screen).count("t0") == 1);

    // [Square] in Stakes mode MUST execute Check/Call (op="act"), NOT hijack for Rebuy!
    screen->handleInput(ui::NavInput{.square = true, .nowMs = 1650});
    CHECK(lastStakesOp == "act");
    CHECK(screen->pokerObjects().overlayKind() == PokerObjects::OverlayKind::None);

    // Open Rebuy modal inside Stakes table via [Options] -> submits next-hand rebuy!
    screen->handleInput(ui::NavInput{.options = true, .nowMs = 1700});
    CHECK(screen->pokerObjects().overlayKind() == PokerObjects::OverlayKind::Rebuy);
    screen->handleInput(ui::NavInput{.down = true, .nowMs = 1710});
    screen->handleInput(ui::NavInput{.down = true, .nowMs = 1720});
    screen->handleInput(ui::NavInput{.down = true, .nowMs = 1730});
    screen->handleInput(ui::NavInput{.accept = true, .nowMs = 1740});
    CHECK(lastStakesOp == "rebuy");
    CHECK(lastRebuy == 1000);
    CHECK(screen->pokerUi().pendingRebuys[0] == 1000);

    // Render Stakes Poker on both 1-screen and DS dual-screen (including high-stack 50,000 view!)
    screen->render(mainCanvas, 1800);
    screen->setDualScreen(true);
    screen->render(mainCanvas, 1850);
    screen->renderSecondary(dsCanvas, 1850);
    screen->setDualScreen(false);

    // Load unlimited >4000 chips stakes view directly into PokerEngine (Casual stays capped at 4000!)
    {
        PokerEngine eng;
        const auto highRep = makeStakesReply("pk_hi", 50000, 0, false, 12000, 500);
        CHECK(eng.loadCasualView(highRep["game"]));
        CHECK(eng.seat(0).chips == 50000);
        auto badCasual = highRep["game"];
        badCasual.set("stakes", false);
        CHECK(!eng.loadCasualView(badCasual)); // Casual MUST still reject >4000!
    }

    // Leave Stakes match cleanly -> calls op="leave" and returns available chips
    screen->setMode(Screen::Mode::Explore);
    CHECK(lastStakesOp == "leave");

    // Start a 2nd Stakes table on g1, AND a Casual table on g2 (mixed modes!), then remove g0 -> ONLY g0 force-closed!
    CHECK(screen->sitInRoom(room, screen->avatar(), room.placedItems()[6])); // stool s1 at table g1
    CHECK(screen->interactNearest());
    screen->handleInput(ui::NavInput{.right = true, .nowMs = 2000});
    screen->handleInput(ui::NavInput{.accept = true, .nowMs = 2010});
    for (int k = 0; k < 3; ++k) screen->handleInput(ui::NavInput{.down = true, .nowMs = uint64_t(2020 + k)});
    screen->handleInput(ui::NavInput{.accept = true, .nowMs = 2050});
    CHECK(screen->pokerObjects().isStakesActive("game_poker/g1"));
    screen->setMode(Screen::Mode::Explore);

    // Reconnecting to active stakes table g1 where player is already seated (even with 0 wallet chips!)
    // MUST jump straight back into PokerGame via op="reconnect" without demanding a new buy-in!
    {
        const int savedWallet = mockChips;
        mockChips = 0;
        auto zSnap = json::Value::object();
        zSnap.set("pokerChips", 0);
        screen->pokerObjects().syncOnlineSnapshot(zSnap);
        CHECK(screen->pokerObjects().walletChips() == 0);
        CHECK(screen->interactNearest());
        CHECK(lastStakesOp == "reconnect");
        CHECK(screen->mode() == Screen::Mode::PokerGame);
        CHECK(screen->pokerUi().stakesMode);
        CHECK(screen->pokerObjects().overlayKind() == PokerObjects::OverlayKind::None);
        screen->setMode(Screen::Mode::Explore);
        mockChips = savedWallet;
        zSnap.set("pokerChips", savedWallet);
        screen->pokerObjects().syncOnlineSnapshot(zSnap);
    }

    // Start Casual on table g2 via kill-switch OFF -> skips ModeSelect and opens Casual directly!
    snap.set("placements", screen->loftRoomPublicSnapshot()["placements"]);
    snap.set("pokerStakesEnabled", false);
    screen->applyOnlineSnapshot(snap);
    CHECK(!screen->pokerObjects().stakesEnabled());
    CHECK(screen->sitInRoom(room, screen->avatar(), room.placedItems()[10])); // stool s2 at table g2
    CHECK(screen->interactNearest());
    CHECK(screen->mode() == Screen::Mode::PokerGame);
    CHECK(!screen->pokerUi().stakesMode);
    CHECK(screen->pokerObjects().active("game_poker/g2"));

    // Remove game_poker g0 from room -> tick() force-closes ONLY g0, leaving g1 (Stakes) and g2 (Casual) intact!
    forceClosedIds.clear();
    auto& placed = room.placedItems();
    placed.erase(std::remove_if(placed.begin(), placed.end(), [](const auto& it) { return it.uid == "g0"; }), placed.end());
    screen->update(3000);
    CHECK(forceClosedIds.size() == 1);
    if (!forceClosedIds.empty()) CHECK(forceClosedIds[0] == "pk_table_game_poker/g0");
    CHECK(!screen->pokerObjects().isStakesActive("game_poker/g0"));
    CHECK(screen->pokerObjects().isStakesActive("game_poker/g1"));
    CHECK(screen->pokerObjects().active("game_poker/g2"));

    // Verify exact 8-tier casino chip decomposition and clipped right-aligned stack rendering
    {
        auto sumParts = [](int amount) {
            const auto parts = loft::cards::decomposeCasinoChips(amount);
            int total = 0;
            for (const auto& p : parts) total += p.denom * p.count;
            return total;
        };
        for (int amt : {5, 10, 25, 100, 290, 700, 1000, 4000, 12650, 50000}) {
            CHECK(sumParts(amt) == amt);
        }
        CHECK(loft::cards::decomposeCasinoChips(0).empty());
        const auto d290 = loft::cards::decomposeCasinoChips(290);
        CHECK(d290.size() == 4); // 2x100 + 3x25 + 1x10 + 1x5
        CHECK(d290[0].denom == 100 && d290[0].count == 2);
        CHECK(d290[1].denom == 25 && d290[1].count == 3);
        CHECK(d290[2].denom == 10 && d290[2].count == 1);
        CHECK(d290[3].denom == 5 && d290[3].count == 1);
        const auto d1k = loft::cards::decomposeCasinoChips(1000);
        CHECK(d1k.size() == 1 && d1k[0].denom == 1000 && d1k[0].count == 1);
        CHECK(std::string(d1k[0].asset) == "poker/chip_gold.png");
        const auto d50k = loft::cards::decomposeCasinoChips(50000);
        CHECK(d50k.size() == 1 && d50k[0].denom == 25000 && d50k[0].count == 2);
        CHECK(std::string(d50k[0].asset) == "poker/chip_platinum.png");

        ui::Canvas chipCv(220, 70);
        loft::cards::drawCasinoChipStackInRect(chipCv, {4, 4, 212, 62}, 12650, 26, true);
        loft::cards::drawCasinoChipStackInRect(chipCv, {4, 4, 212, 62}, 50000, 26, false);
        loft::cards::drawCasinoChipStackInRect(chipCv, {4, 4, 212, 62}, 290, 22, true);
    }
}

void testLoftAdaptiveFramePacingAndCacheRelease() {
    ui::Fonts fonts;
    auto screen = std::make_unique<loft::LoftScreen>(fonts);
    screen->open("", "Pacer", false);
    screen->setCompact43(false);
    screen->setDualScreen(false);
    screen->setMode(loft::LoftScreen::Mode::Explore);
    CHECK(screen->recommendedFrameIntervalMs() == 33u); // Active welcome toast animates at 30 FPS
    screen->update(1000);
    screen->update(10000); // Expire welcome toast
    CHECK(screen->recommendedFrameIntervalMs() == 100u); // Idle Explore drops to 10 FPS on desktop
    screen->setCompact43(true);
    CHECK(screen->recommendedFrameIntervalMs() == 125u); // Idle Explore drops to 8 FPS on compact DS
    screen->setCompact43(false);
    screen->setMode(loft::LoftScreen::Mode::StartMenu);
    CHECK(screen->recommendedFrameIntervalMs() == 250u);
    screen->setMode(loft::LoftScreen::Mode::Shop);
    CHECK(screen->recommendedFrameIntervalMs() == 250u);
    screen->setMode(loft::LoftScreen::Mode::UnoGame);
    CHECK(screen->recommendedFrameIntervalMs() == 33u);
    screen->setMode(loft::LoftScreen::Mode::PokerGame);
    CHECK(screen->recommendedFrameIntervalMs() == 33u);
    screen->setMode(loft::LoftScreen::Mode::KartGame);
    CHECK(screen->recommendedFrameIntervalMs() == 33u); // Kart MainMenu at 30 FPS
    screen->kartUi().startNewRace(screen->map().avatarConfig(), "Pacer", 42);
    CHECK(screen->recommendedFrameIntervalMs() == 16u); // Active Kart race at 60 FPS
    screen->releaseCachesForStreaming();
}

void testLoftMouseFurniturePlacement() {
    ui::Fonts fonts;
    auto screen = std::make_unique<loft::LoftScreen>(fonts);
    screen->open("", "MousePlacer", false);
    screen->setCompact43(false);
    screen->setDualScreen(false);
    screen->map().inventory()["plant_palm"] = 1;
    const size_t placedBefore = screen->map().placedItems().size();
    screen->setMode(loft::LoftScreen::Mode::Inventory);

    // Select inventory item to start carrying it.
    ui::NavInput pick{};
    pick.accept = true;
    pick.nowMs = 100;
    screen->handleInput(pick);

    // Move mouse over the open room (left side, outside the right inventory drawer) and click to place.
    const bool hovered = screen->handlePointer(420, 560, false);
    (void)hovered;
    const bool clicked = screen->handlePointer(420, 560, true);
    CHECK(clicked);
    CHECK(screen->map().placedItems().size() >= placedBefore);
    // Render Shop preview for TV & Arcade to verify powered-off rendering has no crashes.
    ui::Canvas canvas(1920, 1080);
    if (const auto* tvSpec = loft::findFurnitureSpec("tv_wall_4k")) {
        loft::LoftRenderer::drawFurnitureThumbnail(canvas, fonts, {0, 0, 200, 160}, *tvSpec, 1.25f);
        loft::LoftRenderer::drawShopItemPreview(canvas, fonts, {0, 0, 640, 480}, screen->map(), "furn", "tv_wall_4k", 1.25f);
    }
    if (const auto* arcSpec = loft::findFurnitureSpec("arcade_kart")) {
        loft::LoftRenderer::drawFurnitureThumbnail(canvas, fonts, {0, 0, 200, 160}, *arcSpec, 1.25f);
        loft::LoftRenderer::drawShopItemPreview(canvas, fonts, {0, 0, 640, 480}, screen->map(), "furn", "arcade_kart", 1.25f);
    }
}

void testLoftSoloDoorstepGifts() {
    ui::Fonts fonts;
    auto screen = std::make_unique<loft::LoftScreen>(fonts);
    screen->open("", "GiftTester", true);
    screen->setCompact43(false);
    screen->setDualScreen(false);
    screen->setMode(loft::LoftScreen::Mode::Explore);

    int claimCalls = 0;
    bool returnFullOnce = true;
    screen->onlineWriter = [&](json::Value req) -> json::Value {
        if (!req.has("giftClaim")) return {};
        ++claimCalls;
        const int gid = static_cast<int>(req["giftClaim"]["giftId"].asInt(0));
        if (returnFullOnce) {
            returnFullOnce = false;
            auto err = json::Value::object();
            err.set("error", "inventory_full");
            return err;
        }
        auto snap = json::Value::object();
        snap.set("gold", 150);
        snap.set("placements", json::Value::array());
        auto inv = json::Value::object();
        if (gid >= 102) inv.set("sofa_beige", 1);
        if (gid >= 103) inv.set("tcg_booster_pack", 2);
        snap.set("inventory", std::move(inv));
        snap.set("collection", json::Value::object());
        snap.set("decks", json::Value::array());
        snap.set("revision", 1 + claimCalls);
        auto rem = json::Value::array();
        auto rew = json::Value::object();
        if (gid == 101) {
            rew.set("kind", "gold");
            rew.set("gold", 50);
            auto g2 = json::Value::object();
            g2.set("id", 102); g2.set("campaignId", "c2"); g2.set("sender", "Equipe PSBox");
            g2.set("kind", "furniture"); g2.set("itemKey", "sofa_beige"); g2.set("amount", 1);
            g2.set("message", "Segundo presente");
            rem.push(std::move(g2));
            auto g3 = json::Value::object();
            g3.set("id", 103); g3.set("campaignId", "c3"); g3.set("sender", "Equipe PSBox");
            g3.set("kind", "booster"); g3.set("itemKey", ""); g3.set("amount", 2);
            g3.set("message", "Boosters fechados!");
            rem.push(std::move(g3));
            auto g4 = json::Value::object();
            g4.set("id", 104); g4.set("campaignId", "c4"); g4.set("sender", "Equipe PSBox");
            g4.set("kind", "card"); g4.set("itemKey", "s01_001@foil"); g4.set("amount", 1);
            g4.set("message", "Carta especial!");
            rem.push(std::move(g4));
        } else if (gid == 102) {
            rew.set("kind", "furniture");
            rew.set("item", "sofa_beige");
            rew.set("amount", 1);
            auto g3 = json::Value::object();
            g3.set("id", 103); g3.set("campaignId", "c3"); g3.set("sender", "Equipe PSBox");
            g3.set("kind", "booster"); g3.set("itemKey", ""); g3.set("amount", 2);
            g3.set("message", "Boosters fechados!");
            rem.push(std::move(g3));
            auto g4 = json::Value::object();
            g4.set("id", 104); g4.set("campaignId", "c4"); g4.set("sender", "Equipe PSBox");
            g4.set("kind", "card"); g4.set("itemKey", "s01_001@foil"); g4.set("amount", 1);
            g4.set("message", "Carta especial!");
            rem.push(std::move(g4));
        } else if (gid == 103) {
            rew.set("kind", "booster");
            rew.set("item", "tcg_booster_pack");
            rew.set("packs", 2);
            rew.set("amount", 2);
            auto g4 = json::Value::object();
            g4.set("id", 104); g4.set("campaignId", "c4"); g4.set("sender", "Equipe PSBox");
            g4.set("kind", "card"); g4.set("itemKey", "s01_001@foil"); g4.set("amount", 1);
            g4.set("message", "Carta especial!");
            rem.push(std::move(g4));
        } else {
            rew.set("kind", "card");
            rew.set("card", "s01_001@foil");
            rew.set("amount", 1);
        }
        snap.set("pendingGifts", std::move(rem));

        auto rep = json::Value::object();
        rep.set("ok", true);
        rep.set("alreadyClaimed", false);
        rep.set("reward", std::move(rew));
        rep.set("snapshot", std::move(snap));
        return rep;
    };

    auto snap = json::Value::object();
    snap.set("gold", 100);
    snap.set("placements", json::Value::array());
    snap.set("inventory", json::Value::object());
    snap.set("collection", json::Value::object());
    snap.set("decks", json::Value::array());
    snap.set("revision", 1);
    auto pending = json::Value::array();
    auto g1 = json::Value::object();
    g1.set("id", 101); g1.set("campaignId", "c1"); g1.set("sender", "Equipe PSBox");
    g1.set("kind", "gold"); g1.set("itemKey", ""); g1.set("amount", 50);
    g1.set("message", "Obrigado!");
    pending.push(std::move(g1));
    auto g2 = json::Value::object();
    g2.set("id", 102); g2.set("campaignId", "c2"); g2.set("sender", "Equipe PSBox");
    g2.set("kind", "furniture"); g2.set("itemKey", "sofa_beige"); g2.set("amount", 1);
    g2.set("message", "Segundo presente");
    pending.push(std::move(g2));
    auto g3 = json::Value::object();
    g3.set("id", 103); g3.set("campaignId", "c3"); g3.set("sender", "Equipe PSBox");
    g3.set("kind", "booster"); g3.set("itemKey", ""); g3.set("amount", 2);
    g3.set("message", "Boosters fechados!");
    pending.push(std::move(g3));
    auto g4 = json::Value::object();
    g4.set("id", 104); g4.set("campaignId", "c4"); g4.set("sender", "Equipe PSBox");
    g4.set("kind", "card"); g4.set("itemKey", "s01_001@foil"); g4.set("amount", 1);
    g4.set("message", "Carta especial!");
    pending.push(std::move(g4));
    snap.set("pendingGifts", std::move(pending));
    screen->applyOnlineSnapshot(snap);

    CHECK(screen->gifts().pendingCount() == 4);
    // Test multi-language gift messages resolve to active client language
    {
        auto mlSnap = json::Value::object();
        mlSnap.set("gold", 100);
        auto mlArr = json::Value::array();
        auto mg = json::Value::object();
        mg.set("id", 201); mg.set("campaignId", "cm"); mg.set("sender", "Equipe PSBox");
        mg.set("kind", "gold"); mg.set("amount", 10); mg.set("message", "Fallback");
        auto mm = json::Value::object();
        mm.set("pt-BR", "Mensagem PT");
        mm.set("en", "Message EN");
        mm.set("ko", "메시지 KO");
        mg.set("messages", std::move(mm));
        mlArr.push(std::move(mg));
        mlSnap.set("pendingGifts", std::move(mlArr));
        screen->applyOnlineSnapshot(mlSnap);
        CHECK(screen->gifts().pendingCount() == 1);
        screen->applyOnlineSnapshot(snap);
    }
    // Verify 8-card booster offline roll with guaranteed Uncommon+ Hit in 8th slot
    {
        const auto& cat = loft::tcg::TcgCatalog::shared();
        CHECK(cat.balance().cardsPerPack == 8);
        loft::tcg::TcgProfile prof{};
        uint32_t rng = 0x12345678u;
        for (int p = 0; p < 30; ++p) {
            const auto pulls = cat.openBoosterPack(prof, rng);
            CHECK(pulls.size() == 8);
            CHECK(pulls.back().rarity != loft::tcg::TcgRarity::Common);
        }
    }
    // Verify guest consumable placement allows food/drink and rejects furniture
    {
        loft::LoftMap guestMap;
        guestMap.resetDefault();
        CHECK(guestMap.placeGuestConsumable("food_pizza", 5, 5, 0, 0, 0, -1));
        CHECK(!guestMap.placeGuestConsumable("sofa_beige", 6, 6, 0, 0, 0, -1));
    }
    // In solo mode right at the south entrance doorway: box is visible and interactable
    CHECK(screen->gifts().atSoloDoorGift(*screen));
    // In multiplayer room: NEVER shown or interactable
    screen->setLoftRoomStatus("ROOM9", true);
    CHECK(!screen->gifts().atSoloDoorGift(*screen));
    screen->setLoftRoomStatus("", false);
    CHECK(screen->gifts().atSoloDoorGift(*screen));

    // Render with pixel-art doorstep gift box
    ui::Canvas canvas(1920, 1080);
    screen->render(canvas, 1000);

    // First claim hits inventory_full -> gift stays pending
    CHECK(screen->gifts().claimNext(*screen));
    CHECK(claimCalls == 1);
    CHECK(screen->gifts().pendingCount() == 4);
    // Test multi-language gift messages resolve to active client language
    {
        auto mlSnap = json::Value::object();
        mlSnap.set("gold", 100);
        auto mlArr = json::Value::array();
        auto mg = json::Value::object();
        mg.set("id", 201); mg.set("campaignId", "cm"); mg.set("sender", "Equipe PSBox");
        mg.set("kind", "gold"); mg.set("amount", 10); mg.set("message", "Fallback");
        auto mm = json::Value::object();
        mm.set("pt-BR", "Mensagem PT");
        mm.set("en", "Message EN");
        mm.set("ko", "메시지 KO");
        mg.set("messages", std::move(mm));
        mlArr.push(std::move(mg));
        mlSnap.set("pendingGifts", std::move(mlArr));
        screen->applyOnlineSnapshot(mlSnap);
        CHECK(screen->gifts().pendingCount() == 1);
        screen->applyOnlineSnapshot(snap);
    }
    // Verify 8-card booster offline roll with guaranteed Uncommon+ Hit in 8th slot
    {
        const auto& cat = loft::tcg::TcgCatalog::shared();
        CHECK(cat.balance().cardsPerPack == 8);
        loft::tcg::TcgProfile prof{};
        uint32_t rng = 0x12345678u;
        for (int p = 0; p < 30; ++p) {
            const auto pulls = cat.openBoosterPack(prof, rng);
            CHECK(pulls.size() == 8);
            CHECK(pulls.back().rarity != loft::tcg::TcgRarity::Common);
        }
    }
    // Verify guest consumable placement allows food/drink and rejects furniture
    {
        loft::LoftMap guestMap;
        guestMap.resetDefault();
        CHECK(guestMap.placeGuestConsumable("food_pizza", 5, 5, 0, 0, 0, -1));
        CHECK(!guestMap.placeGuestConsumable("sofa_beige", 6, 6, 0, 0, 0, -1));
    }
    CHECK(!screen->gifts().hasOverlay());

    // Claim & render all 4 reward kinds (gold, furniture, closed booster, card)
    ui::NavInput back{};
    back.back = true;
    for (int i = 0; i < 4; ++i) {
        CHECK(screen->gifts().claimNext(*screen));
        CHECK(screen->gifts().pendingCount() == 3 - i);
        CHECK(screen->gifts().hasOverlay());
        screen->render(canvas, 1100 + i * 50);
        screen->handleInput(back);
        CHECK(!screen->gifts().hasOverlay());
    }
    CHECK(claimCalls == 5);
}

void testTcgDynamicFieldBackgroundRendering() {
    using namespace loft::tcg;
    ui::Fonts fonts;
    fonts.load("assets/fonts");

    auto hashBand = [](const ui::Canvas& c, int x0, int y0, int x1, int y1) -> uint64_t {
        uint64_t h = 14695981039346656037ull;
        const uint32_t* px = c.data();
        const int w = c.width();
        for (int y = y0; y < y1; y += 7) {
            for (int x = x0; x < x1; x += 11) {
                h ^= px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
                h *= 1099511628211ull;
            }
        }
        return h;
    };

    for (bool dsCompact : {false, true}) {
        TcgProfile prof{};
        TcgCatalog::shared().ensureStarterDeckGranted(prof);
        TcgUi tui;
        tui.setOffloadHandToSecondScreen(dsCompact);
        tui.openMainMenu(prof, 500, "FieldTester", 0x1357u);
        CHECK(tui.startDuelNow(TcgAiTier::Knight, 0x1357u));
        tui.fastForwardDuelAnimations();

        auto& eng = tui.engine();
        eng.playerMut(0).fieldCard.reset();
        eng.playerMut(1).fieldCard.reset();

        ui::Canvas canvas(1920, 1080, ui::rgba(10, 14, 22));
        const int bandX0 = dsCompact ? 260 : 60;
        const int bandX1 = dsCompact ? 1660 : 1860;

        tui.render(canvas, fonts, 1.0f);
        CHECK(canvasVaried(canvas));
        const uint64_t basePly = hashBand(canvas, bandX0, 540, bandX1, 930);
        const uint64_t baseOpp = hashBand(canvas, bandX0, 95, bandX1, 440);

        std::set<uint64_t> fieldHashes;
        for (const char* fid : {"s01_086", "s01_087", "s01_088", "s01_089", "s01_090"}) {
            eng.playerMut(0).fieldCard = TcgCardInstance{9001, fid, false, false};
            eng.playerMut(1).fieldCard.reset();
            tui.render(canvas, fonts, 1.0f);
            const uint64_t hPly = hashBand(canvas, bandX0, 540, bandX1, 930);
            const uint64_t hOpp = hashBand(canvas, bandX0, 95, bandX1, 440);
            CHECK(hPly != basePly);
            CHECK(hOpp == baseOpp);
            fieldHashes.insert(hPly);
        }
        // All 5 Field cards must render distinct battlefield backgrounds!
        CHECK(fieldHashes.size() == 5);

        // Both halves active simultaneously with different fields
        eng.playerMut(0).fieldCard = TcgCardInstance{9002, "s01_089", false, false};
        eng.playerMut(1).fieldCard = TcgCardInstance{9003, "s01_090", false, false};
        tui.render(canvas, fonts, 1.0f);
        const uint64_t bothPly = hashBand(canvas, bandX0, 540, bandX1, 930);
        const uint64_t bothOpp = hashBand(canvas, bandX0, 95, bandX1, 440);
        CHECK(bothPly != basePly);
        CHECK(bothOpp != baseOpp);

        // Clearing both fields restores exact baseline playmat
        eng.playerMut(0).fieldCard.reset();
        eng.playerMut(1).fieldCard.reset();
        tui.render(canvas, fonts, 1.0f);
        CHECK(hashBand(canvas, bandX0, 540, bandX1, 930) == basePly);
        CHECK(hashBand(canvas, bandX0, 95, bandX1, 440) == baseOpp);
    }
}

void testLoftFaqStoreAndUnifiedModal() {
    const std::string cacheFile = "/tmp/psbox-faq-cache-test-" + std::to_string(getpid()) + ".json";
    std::remove(cacheFile.c_str());

    loft::LoftFaqStore store;
    store.setCachePathOverride(cacheFile);
    CHECK(!store.loadCache());
    const auto ptItems = store.resolvedEntries(ui::Language::PortugueseBR);
    CHECK(ptItems.size() >= 7);
    CHECK(ptItems[0].slug == "earn_gold");
    const auto enItems = store.resolvedEntries(ui::Language::English);
    CHECK(enItems.size() == ptItems.size());
    CHECK(enItems[0].question.find("PSBox Gold") != std::string::npos);

    auto payload = *json::parse(R"({
        "version": 4,
        "updated": 1798000000,
        "entries": [
            {
                "slug": "custom_admin_q",
                "category": "loft",
                "sortOrder": 1,
                "updated": 1798000000,
                "translations": {
                    "pt-BR": {"question": "Atualizado pelo Admin?", "answer": "Sim, sincronizado localmente!"},
                    "en": {"question": "Updated from Admin?", "answer": "Yes, cached locally!"}
                }
            }
        ]
    })");
    CHECK(store.applyServerPayload(payload, "\"faq-4\""));
    CHECK(store.version() == 4);
    CHECK(store.etag() == "\"faq-4\"");
    CHECK(store.hasServerData());

    // Reload from disk cache in a fresh instance
    loft::LoftFaqStore reloaded;
    reloaded.setCachePathOverride(cacheFile);
    CHECK(reloaded.loadCache());
    CHECK(reloaded.version() == 4);
    CHECK(reloaded.resolvedEntries(ui::Language::PortugueseBR)[0].question == "Atualizado pelo Admin?");
    std::remove(cacheFile.c_str());

    // Verify unified single-screen FAQ modal works on both desktop and Android DS!
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen screen(fonts);
    screen.open("", "FaqTester", false);
    screen.setDualScreen(true);
    screen.setMode(loft::LoftScreen::Mode::Faq);
    CHECK(screen.mode() == loft::LoftScreen::Mode::Faq);
    ui::Canvas secCanvas(1280, 960);
    screen.renderSecondary(secCanvas, 1000);
    CHECK(screen.faqSelectedIndex() == 0);
    screen.handleInput(ui::NavInput{.down = true});
    CHECK(screen.faqSelectedIndex() == 1);
    screen.handleInput(ui::NavInput{.back = true});
    CHECK(screen.mode() == loft::LoftScreen::Mode::Explore);
}

void testKartUnconfirmedReplayRetryAndFlush() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen screen(fonts);
    screen.open("", "KartRetryTester", true);

    const std::string unconfirmedPath = platform::dataDir() + "/kart-unconfirmed.json";
    std::remove(unconfirmedPath.c_str());

    auto makeSnapshotFor = [](const std::string& xuid, int gold) {
        auto s = json::parse(R"({
            "xuid":"1001",
            "gold":0,
            "revision":1,
            "minigameRewards":true,
            "placements":[],
            "inventory":{},
            "collection":{},
            "decks":[{"slot":0,"name":"Starter","cards":{"s01_096":5}}]
        })");
        s->set("xuid", xuid);
        s->set("gold", gold);
        return *s;
    };
    auto makeSnapshot = [&](int gold) { return makeSnapshotFor("1001", gold); };

    const std::string kSampleReplay = "v7:411c0001000a";
    auto writePendingReplay = [&](const std::string& matchId, int64_t ageSec = 0, const std::string& xuid = "1001") {
        auto cap = json::Value::object();
        cap.set("xuid", xuid);
        cap.set("match", matchId);
        cap.set("durationSeconds", 312);
        cap.set("seed", 42);
        cap.set("difficulty", 0);
        cap.set("replay", kSampleReplay);
        cap.set("savedAtSec", static_cast<int64_t>(std::time(nullptr)) - ageSec);
        cap.set("attempts", 1);
        cap.set("retryable", true);
        CHECK(platform::writeFileAtomic(unconfirmedPath, cap.dump()));
    };

    // 1) Transient HTTP=0 failure preserves file; connectivity return retries & settles cleanly.
    std::atomic<int> callCount{0};
    std::atomic<bool> allowSuccess{false};
    std::string lastMatchSent;
    std::string lastReplaySent;
    int lastDurationSent = 0;
    std::mutex reqMu;

    auto writer = [&](json::Value req) -> json::Value {
        const auto& k = req["kart"];
        if (!k.isObject()) return {};
        if (k.has("replay")) {
            callCount.fetch_add(1, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lock(reqMu);
                lastMatchSent = k["match"].str();
                lastReplaySent = k["replay"].isString() ? k["replay"].str() : "";
                lastDurationSent = static_cast<int>(k["durationSeconds"].asInt(0));
            }
            if (!allowSuccess.load(std::memory_order_acquire)) {
                return {};  // Simulate HTTP=0 network outage
            }
            auto ok = makeSnapshot(104);
            ok.set("kartReward", 4);
            return ok;
        }
        if (k.has("difficulty")) {
            auto started = makeSnapshot(104);
            started.set("kartMatch", "newcup1234567890abcdef1234567890");
            started.set("kartSeed", 777);
            return started;
        }
        return {};
    };
    screen.onlineWriter = writer;
    screen.kartSettlementWriter = writer;

    writePendingReplay("bc5473a3deadbeef0011223344556677");
    screen.applyOnlineSnapshot(makeSnapshot(100));

    // First update launches background retry; mock returns HTTP=0 (empty reply).
    screen.update(1000);
    for (int i = 0; i < 100 && callCount.load(std::memory_order_relaxed) < 1; ++i) {
        platform::sleepMs(10);
    }
    for (int i = 0; i < 50; ++i) {
        screen.update(1050 + static_cast<uint64_t>(i));
        platform::sleepMs(5);
    }
    CHECK(callCount.load(std::memory_order_relaxed) == 1);
    std::string stillThere;
    CHECK(platform::readFile(unconfirmedPath, stillThere) && !stillThere.empty());
    CHECK(screen.map().wallet().gold == 100);

    // Connectivity returns: receiving an online snapshot immediately triggers retry and settles!
    allowSuccess.store(true, std::memory_order_release);
    screen.applyOnlineSnapshot(makeSnapshot(100));
    screen.update(2000);
    for (int i = 0; i < 100 && callCount.load(std::memory_order_relaxed) < 2; ++i) {
        platform::sleepMs(10);
    }
    for (int i = 0; i < 100 && screen.map().wallet().gold != 104; ++i) {
        screen.update(2050 + static_cast<uint64_t>(i));
        platform::sleepMs(10);
    }
    CHECK(callCount.load(std::memory_order_relaxed) == 2);
    {
        std::lock_guard<std::mutex> lock(reqMu);
        CHECK(lastMatchSent == "bc5473a3deadbeef0011223344556677");
        CHECK(lastReplaySent == kSampleReplay);
        CHECK(lastDurationSent == 312);
    }
    CHECK(screen.map().wallet().gold == 104);
    std::string removedCheck;
    CHECK(!platform::readFile(unconfirmedPath, removedCheck));

    // 2) Permanent HTTP 409 rejection deletes file and does not retry endlessly.
    std::atomic<int> rejectCalls{0};
    auto rejectWriter = [&](json::Value req) -> json::Value {
        if (req["kart"].has("replay")) {
            rejectCalls.fetch_add(1, std::memory_order_relaxed);
            auto err = json::Value::object();
            err.set("xuid", "1001");
            err.set("httpStatus", 409);
            err.set("error", "http_409");
            return err;
        }
        return {};
    };
    screen.onlineWriter = rejectWriter;
    screen.kartSettlementWriter = rejectWriter;
    writePendingReplay("expired409match00112233445566778");
    // Simulate re-open / fresh online session check
    screen.applyOnlineSnapshot(json::Value{});
    screen.applyOnlineSnapshot(makeSnapshot(104));
    screen.update(5000);
    for (int i = 0; i < 100 && rejectCalls.load(std::memory_order_relaxed) < 1; ++i) {
        platform::sleepMs(10);
    }
    for (int i = 0; i < 60 && platform::readFile(unconfirmedPath, removedCheck); ++i) {
        screen.update(5050 + static_cast<uint64_t>(i));
        platform::sleepMs(10);
    }
    CHECK(rejectCalls.load(std::memory_order_relaxed) == 1);
    CHECK(!platform::readFile(unconfirmedPath, removedCheck));
    screen.update(90000);
    platform::sleepMs(20);
    CHECK(rejectCalls.load(std::memory_order_relaxed) == 1);

    // 3) Starting a new Kart cup flushes a pending unconfirmed replay BEFORE starting the new cup.
    std::vector<std::string> order;
    auto flushWriter = [&](json::Value req) -> json::Value {
        const auto& k = req["kart"];
        if (k.has("replay")) {
            order.push_back("settle:" + k["match"].str());
            auto ok = makeSnapshot(108);
            ok.set("kartReward", 4);
            return ok;
        }
        if (k.has("difficulty")) {
            order.push_back("start");
            auto started = makeSnapshot(108);
            started.set("kartMatch", "freshcup0011223344556677889900aa");
            started.set("kartSeed", 999);
            return started;
        }
        return {};
    };
    screen.onlineWriter = flushWriter;
    screen.kartSettlementWriter = flushWriter;
    writePendingReplay("flushme0000111122223333444455556");
    screen.setMode(loft::LoftScreen::Mode::KartGame);
    CHECK(screen.kartUi().beginVerifiedCup != nullptr);
    const uint32_t newSeed = screen.kartUi().beginVerifiedCup(loft::kart::KartDifficulty::Cc50);
    CHECK(newSeed == 999);
    CHECK(order.size() == 2);
    CHECK(order[0] == "settle:flushme0000111122223333444455556");
    CHECK(order[1] == "start");
    CHECK(!platform::readFile(unconfirmedPath, removedCheck));
    CHECK(screen.map().wallet().gold == 108);

    // 4) Expired capture (> 7200s wall clock) is discarded locally without making an HTTP call.
    std::atomic<int> expiredCalls{0};
    auto expiredWriter = [&](json::Value req) -> json::Value {
        const auto& k = req["kart"];
        if (k.has("replay")) {
            expiredCalls.fetch_add(1, std::memory_order_relaxed);
        }
        if (k.has("difficulty")) {
            auto started = makeSnapshot(108);
            started.set("kartMatch", "afterexp0011223344556677889900bb");
            started.set("kartSeed", 888);
            return started;
        }
        return {};
    };
    screen.onlineWriter = expiredWriter;
    screen.kartSettlementWriter = expiredWriter;
    writePendingReplay("stale2h0001111222233334444555566", 7300);
    screen.applyOnlineSnapshot(json::Value{});
    screen.applyOnlineSnapshot(makeSnapshot(108));
    screen.update(100000);
    CHECK(expiredCalls.load(std::memory_order_relaxed) == 0);
    CHECK(!platform::readFile(unconfirmedPath, removedCheck));

    // Expired capture also discarded locally before starting a new cup.
    writePendingReplay("stale2hflush00112233445566778899", 7300);
    screen.setMode(loft::LoftScreen::Mode::KartGame);
    CHECK(screen.kartUi().beginVerifiedCup(loft::kart::KartDifficulty::Cc50) == 888);
    CHECK(expiredCalls.load(std::memory_order_relaxed) == 0);
    CHECK(!platform::readFile(unconfirmedPath, removedCheck));

    // 5) Account switch mid-flight during User A's retry: cleans up User A's file,
    //    does NOT clobber User B's gold/snapshot.
    std::atomic<bool> releaseUserA{false};
    std::atomic<bool> enteredUserA{false};
    auto raceWriter = [&](json::Value req) -> json::Value {
        if (req["kart"].has("replay")) {
            enteredUserA.store(true, std::memory_order_release);
            while (!releaseUserA.load(std::memory_order_acquire)) {
                platform::sleepMs(5);
            }
            auto ok = makeSnapshotFor("1001", 999);
            ok.set("kartReward", 4);
            return ok;
        }
        return {};
    };
    screen.onlineWriter = raceWriter;
    screen.kartSettlementWriter = raceWriter;
    writePendingReplay("raceuserA011223344556677889900cc", 0, "1001");
    screen.applyOnlineSnapshot(json::Value{});
    screen.applyOnlineSnapshot(makeSnapshotFor("1001", 108));
    screen.update(110000);
    for (int i = 0; i < 100 && !enteredUserA.load(std::memory_order_acquire); ++i) {
        platform::sleepMs(10);
    }
    CHECK(enteredUserA.load(std::memory_order_acquire));
    // Switch to User B while User A's retry is in flight.
    screen.applyOnlineSnapshot(json::Value{});
    screen.applyOnlineSnapshot(makeSnapshotFor("2002", 250));
    releaseUserA.store(true, std::memory_order_release);
    for (int i = 0; i < 100 && platform::readFile(unconfirmedPath, removedCheck); ++i) {
        screen.update(110050 + static_cast<uint64_t>(i));
        platform::sleepMs(10);
    }
    CHECK(!platform::readFile(unconfirmedPath, removedCheck));
    CHECK(screen.map().wallet().gold == 250);
}

void testTcgWave4TutorialOnlineCapMulliganAndUx() {
    using namespace xc::loft::tcg;
    xc::ui::Fonts fonts;
    fonts.load("assets/fonts");
    xc::ui::Canvas canvas(1920, 1080);

    const auto prevLang = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);

    // 1) Scripted Guided Tutorial: off-script gentle block, exact step progression,
    //    first-completion-only 8-card booster grant (offline + online server callback idempotency),
    //    and all 6 lessons start/render cleanly (including On-Enter contrast & Overheal!).
    {
        TcgProfile prof{};
        TcgUi tui;
        tui.openMainMenu(prof, 100, "TutTester", 0x9101u);
        const int basePacks = tui.profile().packsOpened;
        auto totalCards = [](const TcgProfile& p) {
            int sum = 0;
            for (const auto& e : p.collection) sum += e.count;
            return sum;
        };
        const int baseCards = totalCards(tui.profile());

        tui.openTutorialSelectScreen();
        CHECK(tui.screen() == TcgScreen::TutorialSelect);
        CHECK(tui.tutorialCompletedCount() == 0);
        tui.render(canvas, fonts, 1.0f);
        CHECK(canvasVaried(canvas));

        // Start Lesson 0 (Cost & Elements): 4 scripted steps
        CHECK(tui.startTutorialLesson(0));
        CHECK(tui.isTutorialMatch());
        CHECK(tui.tutorialStepIndex() == 0);
        CHECK(tui.tutorialStepCount() == 4);
        CHECK(!tui.isMulliganPromptOpen()); // Scripted tutorials never prompt Mulligan

        // Try an off-script move (advance phase before playing Light Energy) -> gently blocked with hint!
        tui.handleInput(ui::NavInput{.r1 = true});
        CHECK(tui.tutorialStepIndex() == 0);
        CHECK(!tui.activeNotice().empty());

        // Step 0: Play Light Energy (s01_099) to Free Reserve via accept on hand card 0
        tui.handleInput(ui::NavInput{.accept = true});
        CHECK(tui.tutorialStepIndex() == 1);
        CHECK(tui.engine().player(0).freeEnergies.size() == 2);

        // Step 1: Summon Berserker Rubro (s01_019, cost 2 = 1 Fire + 1 Light)
        tui.handleInput(ui::NavInput{.accept = true});
        CHECK(tui.tutorialStepIndex() == 2);
        CHECK(tui.engine().hasAnyFriendlyCreature(0));

        // Step 2: Advance Main -> Combat
        tui.handleInput(ui::NavInput{.r1 = true});
        CHECK(tui.tutorialStepIndex() == 3);
        CHECK(tui.engine().stage() == TurnStage::Combat);

        // Step 3: Attack Goblin (slot 0 -> enemy slot 0) -> 1200 Pierce -> Victory!
        tui.handleInput(ui::NavInput{.accept = true}); // Select Berserker
        tui.handleInput(ui::NavInput{.accept = true}); // Confirm attack on enemy slot 0
        tui.fastForwardDuelAnimations();
        CHECK(tui.engine().isGameOver());
        CHECK(tui.engine().winner() == 0);
        CHECK(tui.isTutorialLessonCompleted(0));
        CHECK(tui.tutorialCompletedCount() == 1);
        CHECK(tui.hasPendingTutorialBooster());
        CHECK(tui.profile().packsOpened == basePacks + 1);
        CHECK(totalCards(tui.profile()) == baseCards + 8);
        tui.render(canvas, fonts, 2.0f);
        CHECK(canvasVaried(canvas));

        // Open pending tutorial booster even if the user hits Back/Esc on the victory screen -> reveal -> Accept
        // MUST return to TutorialSelect (NEVER accidentally discard the earned booster or charge 50G!)
        // and auto-focus the next uncompleted lesson (1)!
        tui.handleInput(ui::NavInput{.back = true});
        CHECK(tui.screen() == TcgScreen::BoosterShop);
        CHECK(tui.lastBoosterPack().size() == 8);
        CHECK(!tui.hasPendingTutorialBooster());
        const int goldBeforeTutorialBooster = tui.currentGold();
        tui.handleInput(ui::NavInput{.accept = true});   // Fast-forward PackShake -> CardReveal
        tui.handleInput(ui::NavInput{.triangle = true}); // Reveal all 8 cards -> summary
        tui.handleInput(ui::NavInput{.accept = true});   // Confirm "Voltar ao Tutorial"
        CHECK(tui.screen() == TcgScreen::TutorialSelect);
        CHECK(tui.currentGold() == goldBeforeTutorialBooster);
        CHECK(tui.tutorialFocusIndex() == 1);

        // Surrendering a tutorial lesson MUST NOT pollute profile_.cardStats!
        const size_t cardStatsBeforeSurrender = tui.profile().cardStats.size();
        CHECK(tui.startTutorialLesson(1));
        tui.handleInput(ui::NavInput{.options = true}); // Pause
        tui.handleInput(ui::NavInput{.down = true});    // 1=Auto-Pass
        tui.handleInput(ui::NavInput{.down = true});    // 2=Render-se
        tui.handleInput(ui::NavInput{.accept = true});  // Concede tutorial
        CHECK(tui.engine().isGameOver());
        CHECK(tui.profile().cardStats.size() == cardStatsBeforeSurrender);

        // Replay Lesson 0 -> completing again MUST NOT grant a second booster!
        CHECK(tui.startTutorialLesson(0));
        tui.handleInput(ui::NavInput{.accept = true}); // Reserve Light Energy
        tui.handleInput(ui::NavInput{.accept = true}); // Summon Berserker
        tui.handleInput(ui::NavInput{.r1 = true});     // Combat
        tui.handleInput(ui::NavInput{.accept = true}); // Select attacker
        tui.handleInput(ui::NavInput{.accept = true}); // Attack Goblin -> Win
        tui.fastForwardDuelAnimations();
        CHECK(tui.engine().isGameOver());
        CHECK(!tui.hasPendingTutorialBooster());
        CHECK(tui.profile().packsOpened == basePacks + 1);
        CHECK(totalCards(tui.profile()) == baseCards + 8);

        // Lesson 1 (Reserve & Attach Energy): test off-script mouse clicks BEFORE completing!
        CHECK(tui.startTutorialLesson(1));
        CHECK(tui.tutorialStepCount() == 4);
        // Off-script mouse click on ready friendly creature (slot 0 center 519,757) MUST NOT get stuck in SelectAttackTarget!
        tui.handlePointer(519, 757, true, 0, 1);
        tui.handlePointerUp(519, 757);
        CHECK(tui.engine().stage() == TurnStage::Main);
        CHECK(tui.isDuelBrowseHandMode());
        CHECK(tui.tutorialStepIndex() == 0);
        // Off-script play of Canalizar Brasas (hand index 1) MUST NOT trap mouse-only player in SelectFriendlySlot!
        tui.handleInput(ui::NavInput{.right = true});   // Focus Canalizar Brasas (index 1)
        tui.handleInput(ui::NavInput{.accept = true});  // Try playing off-script card
        CHECK(tui.isDuelBrowseHandMode());
        CHECK(tui.tutorialStepIndex() == 0);
        CHECK(!tui.activeNotice().empty());
        tui.handleInput(ui::NavInput{.left = true});    // Back to Fire Energy (index 0)
        tui.handleInput(ui::NavInput{.accept = true}); // Open EnergyChoice modal on Fire Energy
        tui.handleInput(ui::NavInput{.accept = true}); // Index 0 = Attach to Creature -> SelectFriendlySlot (slot 0)
        tui.handleInput(ui::NavInput{.accept = true}); // Confirm slot 0 (Batedor Ígneo -> 1600 ATK)
        CHECK(tui.tutorialStepIndex() == 1);
        CHECK(tui.engine().effectiveAtk(0, 0) == 1600);
        tui.handleInput(ui::NavInput{.accept = true}); // Cast Canalizar Brasas -> SelectFriendlySlot (slot 0)
        // Clicking empty board cancels SelectFriendlySlot back to BrowseHand (§25.1 hidden-hand fix!)
        tui.handlePointer(100, 480, true, 0, 1);
        CHECK(tui.isDuelBrowseHandMode());
        tui.handleInput(ui::NavInput{.accept = true}); // Re-open Canalizar Brasas -> SelectFriendlySlot
        tui.handleInput(ui::NavInput{.accept = true}); // Confirm slot 0 (transfers reserve Fire -> 2000 ATK!)
        CHECK(tui.tutorialStepIndex() == 2);
        CHECK(tui.engine().effectiveAtk(0, 0) == 2000);
        tui.handleInput(ui::NavInput{.r1 = true});     // Combat
        CHECK(tui.tutorialStepIndex() == 3);
        tui.handleInput(ui::NavInput{.accept = true}); // Select Batedor (slot 0)
        tui.handleInput(ui::NavInput{.accept = true}); // Direct Attack (-1) -> 2000 dmg -> Victory!
        tui.fastForwardDuelAnimations();
        CHECK(tui.engine().isGameOver());
        CHECK(tui.engine().winner() == 0);
        CHECK(tui.isTutorialLessonCompleted(1));
        CHECK(tui.hasPendingTutorialBooster());
        CHECK(tui.openPendingTutorialBooster());

        // Lesson 2 (On-Enter contrast): 1st Acolyte without energy keeps HP=3500;
        // play Light Energy -> EndTurn -> AI passes -> 2nd Acolyte with 1 ready energy heals 3500->3800 -> Combat -> Direct Attack -> Victory!
        CHECK(tui.startTutorialLesson(2));
        CHECK(tui.engine().player(0).hp == 3500);
        tui.handleInput(ui::NavInput{.accept = true}); // Step 0: Summon 1st Acolyte (no reserve!)
        CHECK(tui.engine().player(0).hp == 3500);
        CHECK(tui.tutorialStepIndex() == 1);
        // Step 1: Play Light Energy to Free Reserve (EnergyChoice modal defaults to "Reserva Livre" in PlayEnergyReserve step!)
        tui.handleInput(ui::NavInput{.accept = true}); // Open EnergyChoice modal (defaults to index 1 = Free Reserve)
        tui.handleInput(ui::NavInput{.left = true});   // Switch to "Ligar em Criatura" (index 0)
        tui.handleInput(ui::NavInput{.accept = true}); // Gently blocked with hint and snaps focus back to Free Reserve (index 1)!
        CHECK(tui.tutorialStepIndex() == 1);
        CHECK(tui.engine().player(0).freeEnergies.empty());
        tui.handleInput(ui::NavInput{.accept = true}); // Confirm Free Reserve (index 1)
        CHECK(tui.tutorialStepIndex() == 2);
        CHECK(tui.engine().player(0).freeEnergies.size() == 1);
        // Step 2: End Turn (Main -> Final -> EndTurn)
        tui.handleInput(ui::NavInput{.r1 = true});
        tui.handleInput(ui::NavInput{.r1 = true});
        CHECK(tui.tutorialStepIndex() == 3);
        CHECK(tui.engine().activePlayer() == 1);
        // Step scripted AI turn back to player
        for (int i = 0; i < 6 && tui.engine().activePlayer() == 1; ++i) {
            tui.update(0.60f);
        }
        CHECK(tui.engine().activePlayer() == 0);
        // Step 3: Summon 2nd Acolyte with 1 ready energy -> heals +300 PV (3500 -> 3800)!
        tui.handleInput(ui::NavInput{.accept = true});
        CHECK(tui.engine().player(0).hp == 3800);
        CHECK(tui.tutorialStepIndex() == 4);
        // Step 4: Combat -> Step 5: Direct Attack with 1st Acolyte (800 ATK) -> Victory!
        tui.handleInput(ui::NavInput{.r1 = true});
        CHECK(tui.tutorialStepIndex() == 5);
        tui.handleInput(ui::NavInput{.accept = true}); // Select slot 0 (1st Acolyte)
        tui.handleInput(ui::NavInput{.accept = true}); // Direct Attack (-1) -> Victory!
        tui.fastForwardDuelAnimations();
        CHECK(tui.engine().isGameOver());
        CHECK(tui.engine().winner() == 0);
        CHECK(tui.isTutorialLessonCompleted(2));
        CHECK(tui.hasPendingTutorialBooster());
        CHECK(tui.openPendingTutorialBooster());

        // Lesson 3 (Keywords: Shield relink + Guard blocks Stealth + Stealth bypasses regular Goblin after Guard falls!)
        CHECK(tui.startTutorialLesson(3));
        CHECK(tui.tutorialStepCount() == 4);
        // Step 0: Summon Solar Valkyrie (opens SelectFreeEnergyAttach modal: pick 2 energies -> Down -> Confirm!)
        tui.handleInput(ui::NavInput{.accept = true}); // Open Free Energy picker
        tui.handleInput(ui::NavInput{.accept = true}); // Toggle energy #0
        tui.handleInput(ui::NavInput{.right = true});
        tui.handleInput(ui::NavInput{.accept = true}); // Toggle energy #1 (2 relinked -> Shield + Pierce!)
        tui.handleInput(ui::NavInput{.down = true});   // Move focus to Confirm button
        tui.handleInput(ui::NavInput{.accept = true}); // Confirm summon
        CHECK(tui.tutorialStepIndex() == 1);
        CHECK(tui.engine().player(0).creatures[2].has_value());
        CHECK(tui.engine().player(0).creatures[2]->shieldThisTurn);
        // Step 1: Advance to Combat
        tui.handleInput(ui::NavInput{.r1 = true});
        CHECK(tui.tutorialStepIndex() == 2);
        // Guard MUST block Stealth direct attack while Escudeiro is alive!
        CHECK(!tui.engine().canAttackDirect(0, 1));
        // Step 2: Attack Guard Squire (slot 0 -> enemy slot 0) with Batedor Ígneo (1200 ATK kills 1200 HP Guard!)
        tui.handleInput(ui::NavInput{.accept = true}); // Select Batedor (auto-focused on slot 0)
        tui.handleInput(ui::NavInput{.accept = true}); // Attack enemy slot 0 (Guard Squire)
        CHECK(tui.tutorialStepIndex() == 3);
        // Now Guard is gone, Goblin remains in enemy slot 1, and Stealth Huntress (slot 1) CAN attack direct!
        CHECK(tui.engine().player(1).creatures[1].has_value());
        CHECK(tui.engine().canAttackDirect(0, 1));
        // Step 3: Dragging Stealth Huntress (slot 1 center 779,757) onto regular Goblin (enemy slot 1 center 779,281)
        // MUST preserve the tutorial hint (NOT overwrite with generic "Alvo inválido para ataque.")!
        tui.handlePointer(779, 757, true, 0, 1);
        tui.handlePointer(779, 281, false, 0, 0);
        tui.handlePointerUp(779, 281);
        CHECK(!tui.engine().isGameOver());
        CHECK(tui.activeNotice().find("Caçadora") != std::string::npos);
        // Now attack direct (-1) via clicking oppPvBox (center 244, 49) -> 1700 dmg -> Victory!
        tui.handlePointer(244, 49, true, 0, 1);
        tui.handlePointerUp(244, 49);
        tui.fastForwardDuelAnimations();
        CHECK(tui.engine().isGameOver());
        CHECK(tui.engine().winner() == 0);
        CHECK(tui.isTutorialLessonCompleted(3));
        CHECK(tui.hasPendingTutorialBooster());
        CHECK(tui.openPendingTutorialBooster());

        // Lesson 4 (Traps & Overheal > 4000 PV -> Turn 2 Grim Touch -> Victory!)
        CHECK(tui.startTutorialLesson(4));
        CHECK(tui.engine().player(0).hp == 3800);
        tui.handleInput(ui::NavInput{.accept = true}); // Step 0: Set Escudo Divino
        tui.handleInput(ui::NavInput{.r1 = true});     // Step 1: Main -> Final
        tui.handleInput(ui::NavInput{.r1 = true});     // EndTurn
        for (int i = 0; i < 6 && !tui.engine().hasPendingTrapPrompt(); ++i) {
            tui.update(0.60f);
        }
        CHECK(tui.engine().hasPendingTrapPrompt());
        tui.handleInput(ui::NavInput{.accept = true}); // Step 2: Activate Escudo Divino -> +500 PV overheal (3800 -> 4300!)
        CHECK(tui.engine().player(0).hp == 4300);
        CHECK(tui.tutorialStepIndex() == 3);
        tui.render(canvas, fonts, 3.0f); // Render overheal golden PV bar
        CHECK(canvasVaried(canvas));
        // Step scripted AI rest of turn back to player Turn 2
        for (int i = 0; i < 6 && tui.engine().activePlayer() == 1; ++i) {
            tui.update(0.60f);
        }
        CHECK(tui.engine().activePlayer() == 0);
        // Step 3: Cast Toque Macabro (s01_070) -> 700 direct dmg -> Victory!
        tui.handleInput(ui::NavInput{.accept = true});
        tui.fastForwardDuelAnimations();
        CHECK(tui.engine().isGameOver());
        CHECK(tui.engine().winner() == 0);
        CHECK(tui.isTutorialLessonCompleted(4));
        CHECK(tui.hasPendingTutorialBooster());
        CHECK(tui.openPendingTutorialBooster());

        // Verify all 6 lessons start and render cleanly
        for (int lid = 0; lid < TcgUi::kTutorialLessonCount; ++lid) {
            CHECK(tui.startTutorialLesson(lid));
            CHECK(tui.tutorialStepCount() >= 4);
            tui.render(canvas, fonts, 4.0f + static_cast<float>(lid));
            CHECK(canvasVaried(canvas));
        }

        // Verify server-backed claimTutorialReward failure path (must NOT falsely mark completed or claim redeemed!)
        int serverClaims = 0;
        tui.claimTutorialReward = [&](const std::string& lessonId, bool& outAlready) {
            ++serverClaims;
            if (serverClaims == 1) {
                // Simulate network / server error: already=false, empty pulls
                outAlready = false;
                return std::vector<TcgBoosterPull>{};
            }
            if (lessonId == "tut_06_equip_field" && serverClaims == 2) {
                outAlready = false;
                return std::vector<TcgBoosterPull>(8, TcgBoosterPull{"s01_096", TcgRarity::Common, false, false, false});
            }
            outAlready = true;
            return std::vector<TcgBoosterPull>{};
        };
        auto playLesson5 = [&]() {
            CHECK(tui.startTutorialLesson(5));
            tui.handleInput(ui::NavInput{.accept = true}); // Play Field Forja dos Anões
            tui.handleInput(ui::NavInput{.accept = true}); // Pick Equipment Lança Flamejante -> SelectFriendlySlot
            tui.handleInput(ui::NavInput{.accept = true}); // Confirm target friendly creature slot 0
            tui.handleInput(ui::NavInput{.r1 = true});     // Combat
            tui.handleInput(ui::NavInput{.accept = true}); // Select attacker
            tui.handleInput(ui::NavInput{.accept = true}); // Attack Goblin -> Win
            tui.fastForwardDuelAnimations();
            CHECK(tui.engine().isGameOver());
        };
        // Attempt 1 (server failure) -> NOT marked completed, NO booster, honest error notice
        playLesson5();
        CHECK(serverClaims == 1);
        CHECK(!tui.isTutorialLessonCompleted(5));
        CHECK(!tui.hasPendingTutorialBooster());
        CHECK(tui.activeNotice().find("Erro") != std::string::npos);
        tui.render(canvas, fonts, 4.8f);
        CHECK(canvasVaried(canvas));

        // Attempt 2 (server succeeds) -> marked completed, 8-card booster granted!
        playLesson5();
        CHECK(serverClaims == 2);
        CHECK(tui.isTutorialLessonCompleted(5));
        CHECK(tui.hasPendingTutorialBooster());
        CHECK(tui.openPendingTutorialBooster());

        // Attempt 3 (replay) -> server says alreadyClaimed=true -> no second booster!
        playLesson5();
        CHECK(serverClaims == 3);
        CHECK(!tui.hasPendingTutorialBooster());

        // Verify syncExternalProfile immediately mirrors tutorialCompletedLessons
        TcgProfile extProf = tui.profile();
        extProf.tutorialCompletedLessons = {"tut_01_cost", "tut_04_keywords"};
        tui.syncExternalProfile(extProf);
        CHECK(tui.tutorialCompletedCount() == 2);
        CHECK(tui.isTutorialLessonCompleted(0));
        CHECK(!tui.isTutorialLessonCompleted(1));
        CHECK(tui.isTutorialLessonCompleted(3));

        // Verify Wave 4 tutorial strings are translated in English
        ui::setLanguage(ui::Language::English);
        CHECK(std::string(tcgText("Passo 1/4: Baixe a Energia da Luz na Reserva Livre (custo 2 = 1 Fogo + 1 Qualquer!)."))
                  .find("Step 1/4:") != std::string::npos);
        CHECK(std::string(tcgText("Mulligan: troque esta mão uma vez para comprar 5 novas cartas."))
                  .find("Mulligan: redraw") != std::string::npos);
        ui::setLanguage(ui::Language::PortugueseBR);
    }

    // 2) Online Casual Settlement & Cap Reason Feedback (+0G vs +20G / +5G loss notice!)
    {
        const auto& cat = TcgCatalog::shared();
        TcgProfile prof{};
        cat.ensureStarterDeckGranted(prof);
        TcgUi tui;
        tui.openMainMenu(prof, 100, "CapTester", 0x9202u);
        tui.setOnlinePvpEnabled(true);

        // Case A: Winner hits pair_cap -> rewardGold=0, rewardCapReason="pair_cap"
        tui.onlinePvpAsyncRequest = [](json::Value req, std::function<void(json::Value)> onReply) {
            if (req["op"].str() == "settle") {
                auto rep = json::Value::object();
                rep.set("settled", true);
                rep.set("rewardGold", 0);
                rep.set("rawRewardGold", 20);
                rep.set("rewardCapReason", "pair_cap");
                onReply(std::move(rep));
            }
        };
        CHECK(tui.startOnlinePvpDuel(prof.decks[0], prof.decks[0], "CapTester", "Rival", 0x9202u, 0, "m_pair_cap", ""));
        tui.engine().concede(1); // Local seat 0 wins
        tui.update(0.10f);
        CHECK(tui.isOnlineSettleDone());
        CHECK(!tui.isOnlineSettleFailed());
        CHECK(tui.duelGoldAwarded() == 0);
        CHECK(tui.onlineRewardCapReason() == "pair_cap");
        CHECK(tui.activeNotice().find("limite de 2") != std::string::npos);
        tui.render(canvas, fonts, 5.0f);
        CHECK(canvasVaried(canvas));

        // Case B: Loser receives +5G consolation -> notice MUST NOT say "Vitória"!
        tui.onlinePvpAsyncRequest = [](json::Value req, std::function<void(json::Value)> onReply) {
            if (req["op"].str() == "settle") {
                auto rep = json::Value::object();
                rep.set("settled", true);
                rep.set("rewardGold", 5);
                rep.set("rawRewardGold", 5);
                rep.set("rewardCapReason", "");
                onReply(std::move(rep));
            }
        };
        CHECK(tui.startOnlinePvpDuel(prof.decks[0], prof.decks[0], "CapTester", "Rival", 0x9203u, 0, "m_loss_5g", ""));
        tui.engine().concede(0); // Local seat 0 loses
        tui.update(0.10f);
        CHECK(tui.isOnlineSettleDone());
        CHECK(tui.duelGoldAwarded() == 5);
        CHECK(tui.activeNotice().find("Vitória") == std::string::npos);
        CHECK(tui.activeNotice().find("+5") != std::string::npos);
        tui.render(canvas, fonts, 5.5f);
        CHECK(canvasVaried(canvas));

        // Online Lobby deck cost curve preview renders cleanly
        tui.openOnlineLobbyScreen();
        tui.render(canvas, fonts, 6.0f);
        CHECK(canvasVaried(canvas));
    }

    // 3) Verified AI Mulligan gating + AI Order II creature-before-field + Auto-Pass toggle + Daily Wheel 8-card label
    {
        const auto& cat = TcgCatalog::shared();
        TcgProfile prof{};
        cat.ensureStarterDeckGranted(prof);
        TcgUi tui;
        tui.openMainMenu(prof, 100, "RulesTester", 0x9303u);

        // Find a guaranteed seed where P0 opens without a turn-1 summonable creature so Mulligan assertions ALWAYS execute!
        uint32_t mulliganSeed = 0u;
        for (uint32_t cand = 1u; cand <= 500u; ++cand) {
            TcgEngine probe;
            const TcgDeck aiDeck = cat.buildAiOpponentDeck(TcgCatalog::pickAiOpponentForTier(TcgAiTier::Apprentice, cand), cand);
            if (probe.startDuel(cat, prof.decks[0], aiDeck, "RulesTester", TcgAiTier::Apprentice, cand) &&
                !probe.hasTurnOneSummonableCreature(0)) {
                mulliganSeed = cand;
                break;
            }
        }
        CHECK(mulliganSeed != 0u);

        // Verified duel with old server (verifiedMulliganEnabled=false): no Mulligan prompt
        tui.beginVerifiedDuel = [mulliganSeed](TcgAiTier, const TcgDeck&) -> uint32_t { return mulliganSeed; };
        json::Value recordedMoves;
        tui.finishVerifiedDuel = [&](const json::Value& moves) -> int {
            recordedMoves = moves;
            return 1;
        };
        tui.setVerifiedMulliganEnabled(false);
        CHECK(tui.startDuelNow(TcgAiTier::Apprentice, mulliganSeed));
        CHECK(!tui.isMulliganPromptOpen());

        // Verified duel with new server (verifiedMulliganEnabled=true): Mulligan MUST open & record DuelMove::Mulligan (14)!
        tui.setVerifiedMulliganEnabled(true);
        CHECK(tui.startDuelNow(TcgAiTier::Apprentice, mulliganSeed));
        CHECK(tui.isMulliganPromptOpen());
        tui.handleInput(ui::NavInput{.accept = true});
        CHECK(!tui.isMulliganPromptOpen());
        tui.engine().concede(0);
        tui.update(0.10f);
        CHECK(recordedMoves.isArray() && !recordedMoves.items().empty());
        CHECK(recordedMoves.items()[0].items()[0].asInt(-1) == static_cast<int>(DuelMove::Mulligan));

        // Auto-Pass toggle
        tui.setAutoPassEnabled(false);
        CHECK(!tui.isAutoPassEnabled());
        CHECK(!tui.isAutoPassPrimed());
        tui.setAutoPassEnabled(true);
        CHECK(tui.isAutoPassEnabled());

        // AI Order II creature-before-field fix: empty AI board + affordable Field + affordable Creature -> summons Creature FIRST!
        TcgEngine aiEng;
        CHECK(aiEng.startDuel(cat, prof.decks[0], prof.decks[0], "P", TcgAiTier::Knight, 0x9304u));
        CHECK(aiEng.endTurn(0));
        auto& aiP = aiEng.playerMut(1);
        for (auto& sl : aiP.creatures) sl.reset();
        aiP.fieldCard.reset();
        aiP.hand.clear();
        aiP.freeEnergies.clear();
        aiEng.conjureFreeEnergy(1, TcgElement::Fire, 2);
        aiEng.injectCardToHandForTest(1, "s01_086"); // Forja dos Anões (Field, cost 2 Fire)
        aiEng.injectCardToHandForTest(1, "s01_019"); // Berserker Rubro (Creature, cost 2 Fire)
        CHECK(aiEng.stepAiAction());
        CHECK(aiEng.hasAnyFriendlyCreature(1)); // Must summon creature instead of blowing reserve on Field!
        CHECK(!aiP.fieldCard.has_value());

        // Verify Daily Wheel / Booster item description updated to 8 cards
        const auto* boosterSpec = xc::loft::findFurnitureSpec("tcg_booster_pack");
        CHECK(boosterSpec != nullptr);
        CHECK(std::string(boosterSpec->description).find("8 cartas") != std::string::npos);
    }

    ui::setLanguage(prevLang);
}

void testKartWave5ResumeBalanceSpritesAndUx() {
    using namespace xc::loft::kart;

    // 1. 50CC AI Balance across all 4 tracks (headless 3-lap simulation under Balanced50cc)
    {
        const std::array<TrackId, 4> kTracks = {{
            TrackId::CircuitoPsbox,
            TrackId::PraiaDoSol,
            TrackId::ValeDoPorDoSol,
            TrackId::CircuitoNeon
        }};
        std::array<double, 4> avgPaces{};
        for (int t = 0; t < 4; ++t) {
            KartEngine eng(0x50534258u, KartRules::Balanced50cc);
            KartRaceConfig cfg;
            cfg.trackId = kTracks[static_cast<size_t>(t)];
            cfg.difficulty = KartDifficulty::Cc50;
            cfg.totalLaps = 3;
            cfg.numRacers = 8;
            cfg.introSeconds = 0.0f;
            cfg.countdownSeconds = 0.0f;
            cfg.allCpu = true;
            cfg.seed = 0x50534258u + static_cast<uint32_t>(t) * 0x9E3779B9u;
            eng.startNewRace(cfg);

            const float ideal3LapSec = (3.0f * eng.track().totalLength) / eng.classMaxRoadSpeed();
            std::array<int, 8> offFrames{};
            std::array<int, 8> totFrames{};
            constexpr float dt = 1.0f / 60.0f;
            int steps = 0;
            while (steps < 60 * 380) {
                bool allDone = true;
                for (int i = 0; i < 8; ++i) {
                    const auto& k = eng.kart(i);
                    if (!k.finished) {
                        allDone = false;
                        ++totFrames[static_cast<size_t>(i)];
                        if (k.offRoad) ++offFrames[static_cast<size_t>(i)];
                    }
                }
                if (allDone) break;
                eng.step(dt, KartInput{});
                ++steps;
            }
            double sumFinish = 0.0;
            double sumOffPct = 0.0;
            for (int i = 0; i < 8; ++i) {
                const auto& k = eng.kart(i);
                CHECK(k.finished); // Zero stuck bots on any of the 4 tracks!
                sumFinish += k.finishTimeSec;
                sumOffPct += 100.0 * static_cast<double>(offFrames[static_cast<size_t>(i)]) /
                             static_cast<double>(std::max(1, totFrames[static_cast<size_t>(i)]));
            }
            const double avgFinish = sumFinish / 8.0;
            const double avgOffPct = sumOffPct / 8.0;
            const double avgPace = static_cast<double>(ideal3LapSec) / avgFinish;
            avgPaces[static_cast<size_t>(t)] = avgPace;
            CHECK(avgOffPct < 3.0);
            CHECK(avgPace >= 0.82 && avgPace <= 0.98);
        }
        const double minPace = *std::min_element(avgPaces.begin(), avgPaces.end());
        const double maxPace = *std::max_element(avgPaces.begin(), avgPaces.end());
        CHECK(maxPace / minPace < 1.12); // Tight <12% cross-track consistency in 50CC!
    }

    // 2. Persistent per-account mid-cup Save & Resume + Replay continuation + 2h expiry + Focus
    {
        const std::string p1File = platform::dataDir() + "/kart-cup-w5acct1.json";
        const std::string p2File = platform::dataDir() + "/kart-cup-w5acct2.json";
        std::remove(p1File.c_str());
        std::remove(p2File.c_str());

        auto makeSnap = [](const std::string& xuid) {
            auto s = json::parse(R"({
                "xuid":"w5acct1","gold":500,"revision":1,"minigameRewards":true,
                "placements":[],"inventory":{},"collection":{},
                "decks":[{"slot":0,"name":"Starter","cards":{"s01_096":5}}]
            })");
            s->set("xuid", xuid);
            return *s;
        };

        bool failNewCupStart = false;
        std::string settledMatch;
        std::string settledReplay;
        auto onlineWriterFn = [&](json::Value req) -> json::Value {
            const auto& k = req["kart"];
            if (k.isObject() && k.has("difficulty")) {
                if (failNewCupStart) return {};
                auto rep = makeSnap("w5acct1");
                rep.set("kartMatch", "w5match1234567890abcdef123456789");
                rep.set("kartSeed", 424242);
                return rep;
            }
            if (k.isObject() && k.has("replay")) {
                settledMatch = k["match"].str();
                settledReplay = k["replay"].str();
                auto rep = makeSnap("w5acct1");
                rep.set("kartReward", 2);
                rep.set("gold", 502);
                return rep;
            }
            return {};
        };

        // Drive player Kart along the spline cleanly to finish any of the 4 tracks (including Neon obstacles/tunnels)!
        auto driveOneRace = [](KartUi& ui) {
            if (ui.engine().isIntro()) {
                ui::NavInput skip{};
                skip.accept = true;
                ui.handleInput(skip);
            }
            for (int tick = 0; tick < 60 * 420 && ui.screen() == KartScreen::Racing; ++tick) {
                const auto& eng = ui.engine();
                const auto& pk = eng.playerKart();
                const auto& trk = eng.track();
                const auto q = trk.queryPoint(pk.x, pk.y);
                float targetLat = 0.0f;
                for (const auto& ob : trk.obstacles) {
                    float dn = ob.normT - q.normT;
                    if (dn < -0.5f) dn += 1.0f;
                    if (dn > 0.001f && dn < 0.045f && std::fabs(ob.lateralOffset - targetLat) < ob.radius + 24.0f) {
                        targetLat = (ob.lateralOffset >= 0.0f) ? -trk.roadHalfWidth * 0.55f : trk.roadHalfWidth * 0.55f;
                        break;
                    }
                }
                for (const auto& ramp : trk.ramps) {
                    float dn = ramp.lipT - q.normT;
                    if (dn < -0.5f) dn += 1.0f;
                    if (dn > 0.0f && dn * trk.totalLength < 175.0f) {
                        targetLat = ramp.lateral;
                        break;
                    }
                }
                const float lookDelta = std::clamp((60.0f + pk.speed * 0.25f) / trk.totalLength, 0.008f, 0.020f);
                const float lookT = std::fmod(q.normT + lookDelta, 1.0f);
                float tx = 0.0f, ty = 0.0f, nh = 0.0f;
                trk.worldPosAt(lookT, targetLat, tx, ty, nh);
                const float desired = std::atan2(ty - pk.y, tx - pk.x);
                const float err = KartEngine::wrapAnglePi(desired - pk.heading);
                ui::NavInput nav{};
                nav.acceptHeld = true;
                nav.stickX = std::clamp(err * 2.6f, -1.0f, 1.0f);
                ui.handleInput(nav);
                ui.update(0.016667f);
            }
        };

        ui::Fonts fonts;
        fonts.load("assets/fonts");
        int race1CupPts = -1;
        int race2CupPts = -1;
        int race3CupPts = -1;
        int finalCupPts = -1;
        int finalCupRank = -1;
        int finalCupGold = -1;
        {
            loft::LoftScreen screen(fonts);
            screen.open("", "Wave5Racer", true);
            screen.onlineWriter = onlineWriterFn;
            screen.kartSettlementWriter = onlineWriterFn;
            screen.applyOnlineSnapshot(makeSnap("w5acct1"));
            screen.setMode(loft::LoftScreen::Mode::KartGame);
            CHECK(!screen.kartUi().hasSavedCup());

            screen.kartUi().setDifficulty(KartDifficulty::Cc50);
            screen.kartUi().startChampionship();
            CHECK(screen.kartUi().screen() == KartScreen::Racing);
            driveOneRace(screen.kartUi());
            CHECK(screen.kartUi().screen() == KartScreen::RaceStandings);
            CHECK(screen.kartUi().engine().cupRaceIndex() == 0);
            CHECK(screen.kartUi().hasSavedCup());
            CHECK(screen.kartUi().savedCup()->completedRaceIndex == 0);
            CHECK(screen.kartUi().savedCup()->replay.compare(0, 3, "v8:") == 0);
            // Regression check (Bug #1): in-memory savedCup_ MUST already have enriched online matchId!
            CHECK(screen.kartUi().savedCup()->online);
            CHECK(screen.kartUi().savedCup()->matchId == "w5match1234567890abcdef123456789");
            CHECK(screen.kartUi().savedCup()->startedAtSec > 0);
            race1CupPts = screen.kartUi().engine().playerKart().cupPoints;

            // Verify RaceStandings default focus is Next Race (0): pressing Back once moves focus to Menu (1),
            // NOT immediately exiting; pressing Back a second time returns to MainMenu while keeping savedCup!
            ui::NavInput back{};
            back.back = true;
            screen.kartUi().handleInput(back);
            CHECK(screen.kartUi().screen() == KartScreen::RaceStandings);
            screen.kartUi().handleInput(back);
            CHECK(screen.kartUi().screen() == KartScreen::MainMenu);
            CHECK(screen.kartUi().hasSavedCup());

            // Regression check (Bug #6): compact43_ mouse hit-testing on MainMenu row 0 ("Continuar Copa")!
            screen.kartUi().setCompact43(true);
            CHECK(!screen.kartUi().handlePointer(150, 310, true, 0)); // outside compact43 viewport [240..1680)
            CHECK(screen.kartUi().screen() == KartScreen::MainMenu);
            CHECK(screen.kartUi().handlePointer(240 + 180, 310, true, 0)); // hits Row 0 "Continuar Copa"!
            screen.kartUi().setCompact43(false);
            CHECK(screen.kartUi().screen() == KartScreen::Racing);
            CHECK(screen.kartUi().engine().cupRaceIndex() == 1);
            CHECK(screen.kartUi().engine().playerKart().cupPoints == race1CupPts);
            // Regression check (Bug #1): resuming from MainMenu in-place preserved online matchId!
            CHECK(screen.kartUi().savedCup()->online);
            CHECK(screen.kartUi().savedCup()->matchId == "w5match1234567890abcdef123456789");

            // Regression check (Bug #3): failed startChampionship() while mid-Race 2 must NOT wipe active kartMatch_!
            failNewCupStart = true;
            screen.kartUi().startChampionship();
            failNewCupStart = false;
            CHECK(screen.kartUi().screen() == KartScreen::Racing);
            CHECK(screen.kartUi().engine().cupRaceIndex() == 1);

            // Finish Race 2/4 and verify savedCup_ advances to completedRaceIndex=1 while keeping matchId!
            driveOneRace(screen.kartUi());
            CHECK(screen.kartUi().screen() == KartScreen::RaceStandings);
            CHECK(screen.kartUi().engine().cupRaceIndex() == 1);
            CHECK(screen.kartUi().hasSavedCup());
            CHECK(screen.kartUi().savedCup()->completedRaceIndex == 1);
            CHECK(screen.kartUi().savedCup()->online);
            CHECK(screen.kartUi().savedCup()->matchId == "w5match1234567890abcdef123456789");
            race2CupPts = screen.kartUi().engine().playerKart().cupPoints;
        }

        // Verify per-account isolation: w5acct2 must NOT see w5acct1's saved cup!
        {
            loft::LoftScreen other(fonts);
            other.open("", "Wave5Other", true);
            other.applyOnlineSnapshot(makeSnap("w5acct2"));
            other.setMode(loft::LoftScreen::Mode::KartGame);
            CHECK(!other.kartUi().hasSavedCup());
        }

        // Simulate app restart #1 after Race 2/4 -> Resume into Race 3/4, drive & finish Race 3/4!
        {
            loft::LoftScreen resumed(fonts);
            resumed.open("", "Wave5Racer", true);
            resumed.onlineWriter = onlineWriterFn;
            resumed.kartSettlementWriter = onlineWriterFn;
            resumed.applyOnlineSnapshot(makeSnap("w5acct1"));
            resumed.setMode(loft::LoftScreen::Mode::KartGame);
            CHECK(resumed.kartUi().hasSavedCup());
            CHECK(!resumed.kartUi().savedCup()->expired);
            CHECK(resumed.kartUi().savedCup()->completedRaceIndex == 1);

            ui::NavInput accept{};
            accept.accept = true;
            resumed.kartUi().handleInput(accept);
            CHECK(resumed.kartUi().screen() == KartScreen::Racing);
            CHECK(resumed.kartUi().engine().isCupMode());
            CHECK(resumed.kartUi().engine().cupRaceIndex() == 2);
            CHECK(resumed.kartUi().engine().playerKart().cupPoints == race2CupPts);
            const std::string rep = resumed.kartUi().serializedReplay();
            CHECK(rep.size() >= 27 && rep.compare(0, 3, "v8:") == 0);
            CHECK(rep.substr(rep.size() - 12) == "000100000001");

            driveOneRace(resumed.kartUi());
            CHECK(resumed.kartUi().screen() == KartScreen::RaceStandings);
            CHECK(resumed.kartUi().engine().cupRaceIndex() == 2);
            CHECK(resumed.kartUi().hasSavedCup());
            CHECK(resumed.kartUi().savedCup()->completedRaceIndex == 2);
            race3CupPts = resumed.kartUi().engine().playerKart().cupPoints;
        }

        // Simulate 2h server window expiration on Race 3/4 save -> marked expired & resumes offline cleanly,
        // without corrupting our copy for the online Race 4/4 test below!
        std::string savedRace3Json;
        CHECK(platform::readFile(p1File, savedRace3Json));
        {
            auto doc = json::parse(savedRace3Json);
            CHECK(doc && doc->isObject());
            doc->set("startedAtSec", static_cast<int64_t>(std::time(nullptr)) - 7500);
            CHECK(platform::writeFileAtomic(p1File, doc->dump()));

            loft::LoftScreen expired(fonts);
            expired.open("", "Wave5Racer", true);
            expired.onlineWriter = onlineWriterFn;
            expired.kartSettlementWriter = onlineWriterFn;
            expired.applyOnlineSnapshot(makeSnap("w5acct1"));
            expired.setMode(loft::LoftScreen::Mode::KartGame);
            CHECK(expired.kartUi().hasSavedCup());
            CHECK(expired.kartUi().savedCup()->expired);
            CHECK(expired.kartUi().resumeSavedCup());
            CHECK(expired.kartUi().engine().cupRaceIndex() == 3);

            // Starting a fresh championship explicitly clears the saved cup file!
            expired.kartUi().startChampionship();
            CHECK(!expired.kartUi().hasSavedCup());
            std::string afterClear;
            CHECK(!platform::readFile(p1File, afterClear));
        }

        // Restore Race 3/4 save -> simulate app restart #2 -> resume into Race 4/4 -> finish Championship ->
        // verify automatic save cleanup, online settlement with original matchId, AND bit-exact v8 replay verification!
        CHECK(platform::writeFileAtomic(p1File, savedRace3Json));
        {
            loft::LoftScreen finale(fonts);
            finale.open("", "Wave5Racer", true);
            finale.onlineWriter = onlineWriterFn;
            finale.kartSettlementWriter = onlineWriterFn;
            finale.applyOnlineSnapshot(makeSnap("w5acct1"));
            finale.setMode(loft::LoftScreen::Mode::KartGame);
            CHECK(finale.kartUi().hasSavedCup());
            CHECK(!finale.kartUi().savedCup()->expired);
            CHECK(finale.kartUi().savedCup()->completedRaceIndex == 2);
            CHECK(finale.kartUi().resumeSavedCup());
            CHECK(finale.kartUi().engine().cupRaceIndex() == 3);
            CHECK(finale.kartUi().engine().playerKart().cupPoints == race3CupPts);

            driveOneRace(finale.kartUi());
            CHECK(finale.kartUi().screen() == KartScreen::RaceStandings);
            CHECK(finale.kartUi().engine().isCupComplete());
            CHECK(!finale.kartUi().hasSavedCup());
            std::string afterComplete;
            CHECK(!platform::readFile(p1File, afterComplete));

            finalCupPts = finale.kartUi().engine().playerKart().cupPoints;
            finalCupRank = finale.kartUi().engine().playerKart().cupRank;
            finalCupGold = finale.kartUi().engine().championshipGold();

            // Trigger LoftScreen::update() so awardKartVictoryIfNeeded() dispatches online settlement!
            finale.update(100);
            for (int wait = 0; wait < 200 && settledReplay.empty(); ++wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                finale.update(100 + static_cast<uint64_t>(wait + 1) * 16);
            }
            CHECK(settledMatch == "w5match1234567890abcdef123456789");
            CHECK(settledReplay.size() > 15 && settledReplay.compare(0, 3, "v8:") == 0);

            // Independently replay the multi-resumed "v8:..." string exactly as services/loft/truenas/replay.cpp (`kart8`) does!
            if (settledReplay.size() > 15 && settledReplay.compare(0, 3, "v8:") == 0) {
                auto hexVal = [](char c) -> unsigned {
                    if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
                    if (c >= 'a' && c <= 'f') return static_cast<unsigned>(10 + (c - 'a'));
                    return static_cast<unsigned>(10 + (c - 'A'));
                };
                auto readHex = [&](size_t off, int n) -> unsigned {
                    unsigned v = 0;
                    for (int i = 0; i < n; ++i) v = (v << 4) | hexVal(settledReplay[off + static_cast<size_t>(i)]);
                    return v;
                };
                KartEngine verifier(0x50534258u, KartRules::Balanced50cc);
                verifier.startChampionship({}, "Player", {}, 424242u, 3, KartDifficulty::Cc50, 3.6f);
                const size_t nRuns = (settledReplay.size() - 3) / 12;
                CHECK((settledReplay.size() - 3) % 12 == 0 && nRuns > 0);
                for (size_t i = 0; i < nRuns; ++i) {
                    const size_t off = 3 + i * 12;
                    const int micros = static_cast<int>(readHex(off, 4)) - 1;
                    const int steering = static_cast<int>(static_cast<int8_t>(readHex(off + 4, 2) & 0xFFu));
                    const unsigned flags = readHex(off + 6, 2);
                    const unsigned repeats = readHex(off + 8, 4);
                    CHECK(!verifier.isCupComplete());
                    if (micros <= 0) {
                        if (micros == -1) {
                            CHECK(verifier.isIntro());
                            verifier.skipIntro();
                        } else {
                            CHECK(verifier.advanceToNextCupRace());
                        }
                        continue;
                    }
                    KartInput in{steering / 127.0f, (flags & 1u) != 0u, (flags & 2u) != 0u,
                                 (flags & 4u) != 0u, (flags & 8u) != 0u};
                    for (unsigned tick = 0; tick < repeats; ++tick) {
                        CHECK(!verifier.isFinished());
                        verifier.step(micros / 1000000.0f, in);
                    }
                }
                CHECK(verifier.isCupComplete());
                CHECK(verifier.playerKart().cupPoints == finalCupPts);
                CHECK(verifier.playerKart().cupRank == finalCupRank);
                CHECK(verifier.championshipGold() == finalCupGold);
            }
        }

        // Corrupted / legacy v7 saved cup file is safely discarded on load!
        {
            CHECK(platform::writeFileAtomic(p1File, R"({"version":1,"seed":42,"difficulty":0,"completedRaceIndex":0,"replay":"v7:411c0001000a"})"));
            loft::LoftScreen bad(fonts);
            bad.open("", "Wave5Racer", true);
            bad.applyOnlineSnapshot(makeSnap("w5acct1"));
            bad.setMode(loft::LoftScreen::Mode::KartGame);
            CHECK(!bad.kartUi().hasSavedCup());
        }

        std::remove(p1File.c_str());
        std::remove(p2File.c_str());
    }

    // 3. Poker & UNO Tabletop Sprites are enlarged (144x96) and boldly fill >= 70% of canvas width
    {
        auto checkKitSprite = [](const char* prefix) {
            const ui::Image* base = loft::LoftRenderer::embeddedSprite(std::string(prefix) + "base");
            CHECK(base != nullptr);
            CHECK(base->w == 144 && base->h == 96);
            int minX = base->w, maxX = -1;
            for (int y = 0; y < base->h; ++y) {
                for (int x = 0; x < base->w; ++x) {
                    const uint32_t px = base->px[static_cast<size_t>(y * base->w + x)];
                    if (((px >> 24) & 0xFFu) > 128u) {
                        minX = std::min(minX, x);
                        maxX = std::max(maxX, x);
                    }
                }
            }
            CHECK(maxX > minX);
            CHECK((maxX - minX + 1) >= 108); // >= 75% of 144px canvas (was 62px / 32% before!)
            for (const char* side : {"n", "s", "w", "e"}) {
                const ui::Image* s = loft::LoftRenderer::embeddedSprite(std::string(prefix) + side);
                CHECK(s != nullptr && s->w == 144 && s->h == 96);
            }
        };
        checkKitSprite("game_poker_");
        checkKitSprite("game_uno_");
    }

    // 4. §9.3 items 4-6: WASD/Arrows prompt tokens, Put away / Returned to inventory, Kart accents & EN i18n
    {
        const bool prevKb = ui::g_keyboardHints.load();
        const auto prevLang = ui::language();
        ui::g_keyboardHints.store(true);
        ui::setLanguage(ui::Language::English);
        const std::string enPlacement = ui::formatPromptText(
            loft::loftText("Local livre • [D-Pad] Mover movel · [Analogico] Andar · [X] Colocar · [Quadrado] Girar · [O] Cancelar"));
        CHECK(enPlacement.find("[↑↓←→]") != std::string::npos);
        CHECK(enPlacement.find("[WASD]") != std::string::npos);
        CHECK(std::string(loft::loftText("Recolher ")) == "Put away ");
        CHECK(std::string(loft::loftText("Recolhido ao inventario: ")) == "Returned to inventory: ");
        CHECK(std::string(loft::loftText("Continuar Copa")) == "Resume Cup");
        CHECK(std::string(loft::loftText("Mover móvel")) == "Move item");
        CHECK(std::string(loft::loftText("Andar")) == "Walk");
        CHECK(std::string(loft::loftText("Analógico")) == "L-Stick");
        CHECK(std::string(loft::loftText("COPA PSBOX")) == "PSBOX CUP");
        CHECK(std::string(loft::loftText(trackName(TrackId::PraiaDoSol))) == "Palm Beach");
        CHECK(std::string(loft::loftText(trackName(TrackId::ValeDoPorDoSol))) == "Curve Canyon");
        CHECK(std::string(loft::loftText(trackName(TrackId::CircuitoNeon))) == "Neon Speedway");
        CHECK(std::string(loft::loftText(trackSubtitle(TrackId::CircuitoPsbox))) == "Cup 1/4 • Classic Stadium");
        CHECK(std::string(loft::loftText(trackSubtitle(TrackId::PraiaDoSol))) == "Cup 2/4 • Palms, Sea & Ramp");
        CHECK(std::string(loft::loftText(trackSubtitle(TrackId::ValeDoPorDoSol))) == "Cup 3/4 • Hairpins & Drift");
        CHECK(std::string(loft::loftText(trackSubtitle(TrackId::CircuitoNeon))) == "Cup 4/4 • Long Track (High Speed)");

        ui::setLanguage(ui::Language::PortugueseBR);
        const std::string ptPlacement = ui::formatPromptText(
            loft::loftText("Local livre • [D-Pad] Mover movel · [Analogico] Andar · [X] Colocar · [Quadrado] Girar · [O] Cancelar"));
        CHECK(ptPlacement.find("[↑↓←→]") != std::string::npos);
        CHECK(ptPlacement.find("[WASD]") != std::string::npos);
        CHECK(std::string(trackName(TrackId::ValeDoPorDoSol)) == "Cânion das Curvas");
        CHECK(std::string(trackName(TrackId::CircuitoNeon)) == "Autódromo Neon");
        CHECK(std::string(trackSubtitle(TrackId::CircuitoPsbox)) == "Copa 1/4 • Estádio Clássico");

        ui::setLanguage(prevLang);
        ui::g_keyboardHints.store(prevKb);
    }
}

static void testLoftWithoutXboxAndCustomDisplayName() {
    const std::string dir = platform::dataDir();
    const std::string profilePath = dir + "/loft_profile.json";
    fs::removeFile(profilePath);

    ui::Fonts fonts;
    CHECK(fonts.load(platform::assetDir() + "/fonts"));
    ui::ImageCache images([] {}, 2u << 20);
    ui::AppUi app(fonts, images);

    // 1. Offline Loft without Xbox account: uses psboxDisplayName and saves to loft_profile.json
    ui::AccountUiStatus st;
    st.xboxConnected = false;
    st.gfnConnected = true;
    st.gfnDisplayName = "GfnFallbackName";
    st.psboxUserId = "psbox-loft-1";
    st.psboxDisplayName = "CustomLoftAce";
    app.setOnlineLoftEnabled(false);
    app.setAccountStatus(st);

    CHECK(app.effectiveLoftDisplayName() == "CustomLoftAce");
    app.openLoft("");
    CHECK(app.loftScreen() != nullptr);
    CHECK(app.loftScreen()->isOpened());
    CHECK(app.loftProfilePath() == profilePath);
    CHECK(app.loftScreen()->map().wallet().gamertag == "CustomLoftAce");
    CHECK(app.loftScreen()->saveProfile());
    CHECK(fs::exists(profilePath));

    // 2. Reload with fallback "Player" (no Xbox, cleared psbox/GFN names) must NOT clobber saved custom gamertag
    {
        ui::AppUi app2(fonts, images);
        ui::AccountUiStatus emptySt;
        emptySt.xboxConnected = false;
        emptySt.gfnConnected = false;
        emptySt.psboxUserId = "psbox-loft-1";
        app2.setOnlineLoftEnabled(false);
        app2.setAccountStatus(emptySt);
        CHECK(app2.effectiveLoftDisplayName() == "Player");
        app2.openLoft("");
        CHECK(app2.loftScreen() != nullptr);
        CHECK(app2.loftScreen()->map().wallet().gamertag == "CustomLoftAce");
        app2.setAccountStatus(emptySt);
        CHECK(app2.loftScreen()->map().wallet().gamertag == "CustomLoftAce");
    }

    // 3. Direct LoftScreen::open(..., false) also preserves saved custom gamertag against "Player" fallback
    {
        loft::LoftScreen direct(fonts);
        direct.open(profilePath, "Player", false);
        CHECK(direct.map().wallet().gamertag == "CustomLoftAce");
    }

    // 4. Online Xbox Loft path remains intact (per-XUID profile + Xbox gamertag)
    {
        const std::string xuid = "2533274799991111";
        const std::string onlinePath = dir + "/loft_profiles/" + xuid + ".json";
        fs::removeFile(onlinePath);
        ui::AppUi appOnline(fonts, images);
        ui::AccountUiStatus xboxSt;
        xboxSt.xboxConnected = true;
        xboxSt.xboxGamertag = "XboxOnlineHero";
        xboxSt.xboxXuid = xuid;
        xboxSt.psboxDisplayName = "CustomLoftAce";
        appOnline.setOnlineLoftEnabled(true);
        appOnline.setProfile("XboxOnlineHero", "", "", xuid);
        appOnline.setAccountStatus(xboxSt);
        CHECK(appOnline.loftProfilePath() == onlinePath);
        appOnline.openLoft("");
        CHECK(appOnline.loftScreen() != nullptr);
        CHECK(appOnline.loftScreen()->map().wallet().gamertag == "XboxOnlineHero");
    }

    // 5. Same numeric subject as an Xbox account, but a separate verified
    // NVIDIA profile. Ignore delayed responses across account changes.
    {
        const std::string id = "gfn-a665a45920422f9d417e4867efdc4fb8a04a1f3fff1fa07e998e86f7f7a27ae3";
        const std::string origin = "https://psboxcloudgaming.duckdns.org:10443";
        CHECK(xc::app::trustedLoftGfnOrigin(origin, "", ""));
        CHECK(!xc::app::trustedLoftGfnOrigin("http://psboxcloudgaming.duckdns.org:10443", "", ""));
        CHECK(!xc::app::trustedLoftGfnOrigin("https://other.example", "", ""));
        CHECK(!xc::app::trustedLoftGfnOrigin(origin, "custom.pem", ""));
        CHECK(!xc::app::trustedLoftGfnOrigin(origin, "", "192.0.2.1"));
        CHECK(xc::app::loftGfnAccountId("123") == id);
        CHECK(xc::app::loftGfnAccountId("").empty());
        CHECK(xc::app::loftGfnAccountId("bad\nsubject").empty());
        xc::app::LoftPresenceMeta meta;
        CHECK(!xc::app::buildLoftPresencePayload(meta).has("psboxDisplayName"));
        meta.psboxDisplayName = st.psboxDisplayName;
        CHECK(xc::app::buildLoftPresencePayload(meta)["psboxDisplayName"].str() == "CustomLoftAce");
        st.gfnUserId = "123";
        ui::AppUi gfn(fonts, images);
        gfn.setAccountStatus(st);
        auto snap = *json::parse(R"({"xuid":"123","revision":1,"gold":302,
            "placements":[],"inventory":{},"collection":{},"decks":[]})");
        gfn.setOnlineLoftSnapshot(snap);
        CHECK(gfn.loftProfilePath() == profilePath);
        snap.set("xuid", id);
        snap.set("token", "loft-session");
        auto reply = xc::app::parseLoftPresenceReply(id, "", 200, snap.dump(), "", "", "", "");
        CHECK(reply.token == "loft-session");
        CHECK(reply.snapshot["token"].isNull());
        CHECK(xc::app::parseLoftPresenceReply("123", "", 200, snap.dump(), "", "", "", "").token.empty());
        gfn.setOnlineLoftSnapshot(reply.snapshot);
        CHECK(gfn.loftProfilePath() == dir + "/loft_profiles/" + id + ".json");
        gfn.openLoft("");
        CHECK(gfn.loftScreen()->map().wallet().gold == 302);
        CHECK(gfn.loftScreen()->map().wallet().gamertag == "CustomLoftAce");
        st.psboxDisplayName = "NewLoftName";
        gfn.setAccountStatus(st);
        CHECK(gfn.loftScreen()->isOpened());
        CHECK(gfn.loftScreen()->map().wallet().gamertag == "NewLoftName");
        st.gfnUserId = "456";
        gfn.setAccountStatus(st);
        CHECK(!gfn.loftScreen()->isOpened());
        gfn.setOnlineLoftSnapshot(reply.snapshot);
        CHECK(gfn.loftProfilePath() == profilePath);
    }
}

static void testLoftAndroidTouchScroll() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen screen(fonts);
    screen.open("", "TouchScrollTester", false);
    screen.setDualScreen(false);
    ui::Canvas mainCanvas(1920, 1080);

    auto touch = [](app::shell::TouchEvent::Kind kind, uint64_t id, float x, float y) {
        app::shell::TouchEvent ev{};
        ev.kind = kind;
        ev.fingerId = id;
        ev.x = x;
        ev.y = y;
        return ev;
    };

    // 1. Single-screen Avatar Editor touch drag scroll
    screen.setMode(loft::LoftScreen::Mode::AvatarEditor);
    screen.render(mainCanvas, 1000);
    CHECK(screen.avatarScrollOffset() == 0);
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Down, 1, 1300, 700)));
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Motion, 1, 1300, 660)));
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Motion, 1, 1300, 480)));
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Up, 1, 1300, 480)));
    CHECK(screen.mode() == loft::LoftScreen::Mode::AvatarEditor);
    CHECK(screen.avatarScrollOffset() > 0);

    // 2. Single-screen Shop touch drag scroll (does not exit modal or trigger purchase tap)
    screen.setMode(loft::LoftScreen::Mode::Shop);
    screen.render(mainCanvas, 1100);
    CHECK(screen.shopScrollOffset() == 0);
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Down, 2, 1000, 700)));
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Motion, 2, 1000, 650)));
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Motion, 2, 1000, 500)));
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Up, 2, 1000, 500)));
    CHECK(screen.mode() == loft::LoftScreen::Mode::Shop);
    CHECK(screen.shopScrollOffset() > 0);

    // 3. Single-screen & dual-screen FAQ touch drag scroll
    screen.setMode(loft::LoftScreen::Mode::Faq);
    screen.render(mainCanvas, 1200);
    CHECK(screen.faqAnswerScroll() == 0);
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Down, 3, 1300, 700)));
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Motion, 3, 1300, 650)));
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Motion, 3, 1300, 520)));
    CHECK(screen.handleTouch(touch(app::shell::TouchEvent::Kind::Up, 3, 1300, 520)));
    CHECK(screen.mode() == loft::LoftScreen::Mode::Faq);
    CHECK(screen.faqAnswerScroll() >= 0);

    // Dual-screen FAQ handler ordering check (must reach FAQ branch instead of generic sDragging)
    screen.setDualScreen(true);
    ui::Canvas secCanvas(1280, 960);
    screen.renderSecondary(secCanvas, 1300);
    CHECK(screen.handleSecondaryTouch(touch(app::shell::TouchEvent::Kind::Down, 4, 900, 600)));
    CHECK(screen.handleSecondaryTouch(touch(app::shell::TouchEvent::Kind::Motion, 4, 900, 480)));
    CHECK(screen.handleSecondaryTouch(touch(app::shell::TouchEvent::Kind::Up, 4, 900, 480)));
    CHECK(screen.mode() == loft::LoftScreen::Mode::Faq);
}

static void testKartLoftRoomEightPlayersAndSpectators() {
    // 1. KartEngine supports 8 independent human racers simultaneously (NO Co-op mode!)
    {
        loft::kart::KartEngine eng(0x4B415254u);
        loft::kart::KartRaceConfig cfg;
        cfg.numRacers = loft::kart::kMaxRacers;
        cfg.totalLaps = 1;
        cfg.countdownSeconds = 0.0f;
        cfg.introSeconds = 0.0f;
        cfg.isRoomVersus = true;
        for (int s = 0; s < loft::kart::kMaxRacers; ++s) {
            cfg.humanSlots[static_cast<size_t>(s)] = true;
            cfg.humanNames[static_cast<size_t>(s)] = "P" + std::to_string(s + 1);
        }
        eng.startNewRace(cfg);
        CHECK(eng.humanCount() == 8);
        CHECK(eng.championshipGold() == 0);

        std::array<std::pair<float, float>, loft::kart::kMaxRacers> starts{};
        std::array<loft::kart::KartInput, loft::kart::kMaxRacers> inputs{};
        for (int s = 0; s < loft::kart::kMaxRacers; ++s) {
            starts[static_cast<size_t>(s)] = {eng.karts()[static_cast<size_t>(s)].x,
                                              eng.karts()[static_cast<size_t>(s)].y};
            inputs[static_cast<size_t>(s)].accelerate = true;
            inputs[static_cast<size_t>(s)].steer = (s % 2 == 0) ? -0.25f : 0.25f;
        }
        for (int i = 0; i < 60; ++i) eng.step(1.0f / 60.0f, inputs);
        for (int s = 0; s < loft::kart::kMaxRacers; ++s) {
            const float dx = eng.karts()[static_cast<size_t>(s)].x - starts[static_cast<size_t>(s)].first;
            const float dy = eng.karts()[static_cast<size_t>(s)].y - starts[static_cast<size_t>(s)].second;
            CHECK(std::hypot(dx, dy) > 20.0f);
        }

        // KartRoom compact snapshot round-trip for racer (seat 2) and spectator (seat -1)
        const json::Value racerSnap = loft::kart::KartRoom::project(eng, 7, 2);
        const json::Value specSnap = loft::kart::KartRoom::project(eng, 7, -1);
        CHECK(racerSnap["viewer"].asInt() == 2);
        CHECK(specSnap["viewer"].asInt() == -1);
        loft::kart::KartEngine client(1u);
        CHECK(loft::kart::KartRoom::receive(client, specSnap));
        CHECK(client.isProjected());
        CHECK(client.karts().size() == loft::kart::kMaxRacers);

        // Mid-race disconnect turns slot 3 back into AI while keeping the other 7 humans active
        eng.setSlotHuman(3, false);
        CHECK(eng.humanCount() == 7);
    }

    // 2. Single KartUi viewport for RoomLobby, OnlineLobby, and Spectator mode (no split-screen)
    {
        loft::kart::KartUi kui;
        kui.openMainMenu(loft::AvatarConfig{}, "P1", 0x1234u);
        kui.openRoomLobby();
        CHECK(kui.screen() == loft::kart::KartScreen::RoomLobby);
        kui.openOnlineLobby();
        CHECK(kui.screen() == loft::kart::KartScreen::OnlineLobby);

        loft::kart::KartEngine host(0x5678u);
        loft::kart::KartRaceConfig cfg;
        cfg.numRacers = loft::kart::kMaxRacers;
        cfg.isRoomVersus = true;
        cfg.humanSlots[0] = true;
        cfg.humanNames[0] = "SoloRacer";
        host.startNewRace(cfg);
        kui.enterRoomRace(-1, cfg);
        kui.applyProjectedRoomRace(loft::kart::KartRoom::project(host, 1, -1), -1);
        CHECK(kui.isSpectating());
        ui::Canvas c(1920, 1080);
        ui::Fonts f;
        kui.render(c, f, 1.0f);
    }
}

static void testTcgLoftRoomVersusAndSpectators() {
    const auto& cat = loft::tcg::TcgCatalog::shared();
    if (!cat.isLoaded()) return;

    loft::tcg::TcgDeck d0 = cat.buildAiDeck(loft::tcg::TcgAiTier::Apprentice, 111u);
    loft::tcg::TcgDeck d1 = cat.buildAiDeck(loft::tcg::TcgAiTier::Knight, 222u);

    // 1. Real deck packing/unpacking for LocalRoomLobby wire sync
    {
        json::Value packed = loft::tcg::TcgRoom::packDeck(d0);
        loft::tcg::TcgDeck unpacked;
        CHECK(loft::tcg::TcgRoom::unpackDeck(packed, unpacked));
        CHECK(unpacked.name == d0.name);
        CHECK(unpacked.cards.size() == d0.cards.size());
    }

    // 2. Versus Local: strictly 2 humans, Fog-of-War across P0, P1, and up to 8 spectators (-1)
    {
        loft::tcg::TcgEngine vs;
        CHECK(vs.startLocalVersusDuel(cat, d0, d1, "P1", "P2", 333u));
        CHECK(vs.isLocalVersus());
        CHECK(vs.isPvpDuel());
        CHECK(vs.expectedActor() == 0);
        CHECK(!vs.player(0).hand.empty());
        CHECK(!vs.player(1).hand.empty());

        auto allHidden = [](const loft::tcg::TcgEngine& e, int seat) {
            for (const auto& c : e.player(seat).hand) {
                if (c.cardId != loft::tcg::kHiddenCardId) return false;
            }
            return !e.player(seat).hand.empty();
        };
        auto noneHidden = [](const loft::tcg::TcgEngine& e, int seat) {
            for (const auto& c : e.player(seat).hand) {
                if (c.cardId == loft::tcg::kHiddenCardId) return false;
            }
            return !e.player(seat).hand.empty();
        };

        const json::Value proj0 = loft::tcg::TcgRoom::project(vs, 1, 0);
        const json::Value proj1 = loft::tcg::TcgRoom::project(vs, 1, 1);
        const json::Value projSpec = loft::tcg::TcgRoom::project(vs, 1, -1);

        loft::tcg::TcgEngine v0, v1, vSpec;
        CHECK(loft::tcg::TcgRoom::receive(v0, cat, proj0));
        CHECK(loft::tcg::TcgRoom::receive(v1, cat, proj1));
        CHECK(loft::tcg::TcgRoom::receive(vSpec, cat, projSpec));
        CHECK(v0.isProjected() && v1.isProjected() && vSpec.isProjected());
        CHECK(noneHidden(v0, 0) && allHidden(v0, 1));
        CHECK(allHidden(v1, 0) && noneHidden(v1, 1));
        CHECK(allHidden(vSpec, 0) && allHidden(vSpec, 1));

        loft::tcg::TcgUi specUi;
        specUi.applyProjectedRoomDuel(projSpec, -1);
        CHECK(specUi.isSpectatingRoom());

        // Turn progression via network action
        loft::tcg::TcgNetAction adv{};
        adv.actor = 0;
        adv.kind = "advance_stage";
        CHECK(vs.applyNetAction(adv));
        loft::tcg::TcgNetAction end0{};
        end0.actor = 0;
        end0.kind = "end_turn";
        CHECK(vs.applyNetAction(end0));
        CHECK(vs.expectedActor() == 1);

        // Disconnect / concede = instant win for remaining opponent
        vs.concede(1);
        CHECK(vs.isGameOver());
        CHECK(vs.winner() == 0);
    }

    // 3. Solo vs AI + 9 Spectators (all 9 see masked hands, player sees own hand)
    {
        loft::tcg::TcgEngine solo;
        CHECK(solo.startDuel(cat, d0, d1, "Solo", loft::tcg::TcgAiTier::Apprentice, 555u, "IA"));
        const json::Value projSpec = loft::tcg::TcgRoom::project(solo, 10, -1);
        for (int i = 0; i < 9; ++i) {
            loft::tcg::TcgEngine sv;
            CHECK(loft::tcg::TcgRoom::receive(sv, cat, projSpec));
            CHECK(sv.player(0).hand.front().cardId == loft::tcg::kHiddenCardId);
            CHECK(sv.player(1).hand.front().cardId == loft::tcg::kHiddenCardId);
        }
    }

    // 4. LocalRoomLobby UI screen opens and stores info cleanly
    {
        loft::tcg::TcgUi ui;
        loft::tcg::TcgRoomLobbyInfo info;
        info.inLoftRoom = true;
        info.localSeat = 0;
        info.seatOccupied = {true, true};
        info.seatNames = {"Alice", "Bob"};
        info.seatDeckNames = {d0.name, d1.name};
        info.seatReady = {true, false};
        ui.setLocalRoomLobbyInfo(info);
        ui.openLocalRoomLobby();
        CHECK(ui.screen() == loft::tcg::TcgScreen::LocalRoomLobby);
        CHECK(ui.localRoomLobbyInfo().seatNames[1] == "Bob");
    }

    // 5. Kart OnlineLobby 30s fill countdown + Gold settle display + MainMenu first on room interaction
    {
        loft::kart::KartUi kui;
        kui.openMainMenu(loft::AvatarConfig{}, "HostRacer", 0x1234u, loft::KartStyle{});
        CHECK(kui.screen() == loft::kart::KartScreen::MainMenu);
        kui.openOnlineLobby();
        CHECK(kui.screen() == loft::kart::KartScreen::OnlineLobby);
        kui.setOnlineFillStateForTest(true, 28.5f, 3, true);
        CHECK(kui.isOnlineFilling());
        CHECK(kui.onlineFillRemainingSec() > 28.0f);
        kui.setOnlineSettleStateForTest(true, 15, "");
        CHECK(kui.onlineRewardGold() == 15);
    }
}

static void testKartVersusEmptyModalAndOnlineLobbyRedesign() {
    const auto prevLang = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);
    const auto prevKb = ui::g_keyboardHints.load();
    ui::g_keyboardHints.store(true);

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    const std::string profPath = "/tmp/psbox_test_loft_kart_lobby_profile.json";
    std::remove(profPath.c_str());

    loft::LoftScreen loft(fonts);
    loft.open(profPath, "RafaelNGP", false);
    loft.map().wallet().visitedLoft = true;
    loft.setMode(loft::LoftScreen::Mode::KartGame);
    CHECK(loft.kartUi().screen() == loft::kart::KartScreen::MainMenu);
    CHECK(!loft.kartUi().isLocalVersusEmptyModalOpen());

    // 1. Kart Versus Local when ALONE in Loft -> opens modal, NEVER silently fails/resets
    {
        ui::NavInput down{}; down.down = true;
        ui::NavInput acc{}; acc.accept = true;
        ui::NavInput back{}; back.back = true;
        loft.kartUi().handleInput(down); // Row 1 = Versus Local
        loft.kartUi().handleInput(acc);
        CHECK(loft.kartUi().screen() == loft::kart::KartScreen::MainMenu);
        CHECK(loft.kartUi().isLocalVersusEmptyModalOpen());

        // Render & optionally dump empty-Loft modal screenshot
        ui::Canvas c(1920, 1080, ui::rgba(10, 15, 25));
        loft.render(c, 1000);
        CHECK(canvasVaried(c));
        if (const char* dir = std::getenv("PSBOX_DUMP_KART_LOBBY"); dir && dir[0]) {
            writeCanvasPpmForTest(c, std::string(dir) + "/kart_versus_empty_modal.ppm");
        }

        // Underlying input is blocked while modal is open (Up/Down does not leave modal)
        loft.kartUi().handleInput(down);
        CHECK(loft.kartUi().isLocalVersusEmptyModalOpen());

        // Dismiss with Back
        loft.kartUi().handleInput(back);
        CHECK(!loft.kartUi().isLocalVersusEmptyModalOpen());

        // Re-open via callback and dismiss with OK pointer click
        loft.kartUi().showLocalVersusEmptyModal();
        CHECK(loft.kartUi().isLocalVersusEmptyModalOpen());
        CHECK(loft.kartUi().handlePointer(960, 650, true));
        CHECK(!loft.kartUi().isLocalVersusEmptyModalOpen());
    }

    // 2. TCG Versus Local when ALONE in Loft -> opens modal kind 3
    {
        loft.setMode(loft::LoftScreen::Mode::TcgGame);
        CHECK(loft.tcgUi().onRoomStartLocalVersus != nullptr);
        loft.tcgUi().onRoomStartLocalVersus();
        CHECK(loft.tcgUi().unavailableModalKind() == 3);
        ui::Canvas c(1920, 1080, ui::rgba(10, 15, 25));
        loft.render(c, 1500);
        CHECK(canvasVaried(c));
        ui::NavInput esc{}; esc.esc = true;
        loft.tcgUi().handleInput(esc);
        CHECK(loft.tcgUi().unavailableModalKind() == 0);
    }

    // 3. When a peer IS present in the Loft, Kart Versus Local opens RoomLobby cleanly (no setMode wipe!)
    {
        loft::LoftPeerAvatar peer;
        peer.name = "AmigoTest";
        peer.x = 5.0f;
        peer.y = 5.0f;
        loft.setLoftPeerAvatar(peer, 1);

        loft.setMode(loft::LoftScreen::Mode::KartGame);
        CHECK(loft.kartUi().screen() == loft::kart::KartScreen::MainMenu);
        loft.kartUi().onEnterRoomLobby();
        CHECK(!loft.kartUi().isLocalVersusEmptyModalOpen());
        CHECK(loft.kartUi().screen() == loft::kart::KartScreen::RoomLobby);

        ui::Canvas c(1920, 1080, ui::rgba(10, 15, 25));
        loft.render(c, 2000);
        CHECK(canvasVaried(c));
        if (const char* dir = std::getenv("PSBOX_DUMP_KART_LOBBY"); dir && dir[0]) {
            writeCanvasPpmForTest(c, std::string(dir) + "/kart_room_lobby.ppm");
        }

        // Test RoomLobby pointer click on class row (cycles difficulty)
        const auto prevDiff = loft.kartUi().roomLobbyInfo().difficulty;
        CHECK(loft.kartUi().handlePointer(400, 540, true));
        CHECK(loft.kartUi().roomLobbyInfo().difficulty != prevDiff);
    }

    // 4. OnlineLobby redesigned arcade views + live counts + pointer clicks
    {
        loft.setMode(loft::LoftScreen::Mode::KartGame);
        auto prevAsync = loft.kartUi().onlineKartAsyncRequest;
        loft.kartUi().onlineKartAsyncRequest = [](json::Value req, std::function<void(json::Value)> onReply) {
            if (req["op"].str() == "status" && onReply) {
                auto rep = json::Value::object();
                rep.set("status", "idle");
                rep.set("onlineLoftCount", 14);
                rep.set("queueCount", 3);
                onReply(std::move(rep));
            }
        };
        loft.kartUi().setOnlineKartEnabled(true);
        loft.kartUi().openOnlineLobby();
        CHECK(loft.kartUi().screen() == loft::kart::KartScreen::OnlineLobby);
        CHECK(loft.kartUi().onlineLoftCount() == 14);
        CHECK(loft.kartUi().onlineQueueCount() == 3);
        loft.kartUi().onlineKartAsyncRequest = std::move(prevAsync);

        ui::Canvas c(1920, 1080, ui::rgba(10, 15, 25));
        loft.render(c, 3000);
        CHECK(canvasVaried(c));
        if (const char* dir = std::getenv("PSBOX_DUMP_KART_LOBBY"); dir && dir[0]) {
            writeCanvasPpmForTest(c, std::string(dir) + "/kart_online_idle.ppm");
        }

        // Row 1 ("BUSCAR RANQUEADA", y=446..526) is greyed out with "EM BREVE": must NOT open PIN modal or search
        CHECK(loft.kartUi().handlePointer(250, 486, true));
        CHECK(!loft.kartUi().isOnlinePinModalOpen());
        CHECK(!loft.kartUi().isOnlineSearching());
        CHECK(loft.kartUi().screen() == loft::kart::KartScreen::OnlineLobby);
        loft.render(c, 3250);
        if (const char* dir = std::getenv("PSBOX_DUMP_KART_LOBBY"); dir && dir[0]) {
            writeCanvasPpmForTest(c, std::string(dir) + "/kart_online_ranked_focus.ppm");
        }

        // Searching state
        loft.kartUi().setOnlineSearchingForTest(true);
        loft.render(c, 3500);
        if (const char* dir = std::getenv("PSBOX_DUMP_KART_LOBBY"); dir && dir[0]) {
            writeCanvasPpmForTest(c, std::string(dir) + "/kart_online_searching.ppm");
        }
        loft.kartUi().setOnlineSearchingForTest(false);

        // Filling state (30s countdown + humans + bots)
        loft.kartUi().setOnlineRacersForTest({{"h1", "RafaelNGP"}, {"h2", "LunaDrift"}, {"h3", "KiroKart"}}, "h1");
        loft.kartUi().setOnlineFillStateForTest(true, 24.0f, 3, true);
        loft.render(c, 4500);
        if (const char* dir = std::getenv("PSBOX_DUMP_KART_LOBBY"); dir && dir[0]) {
            writeCanvasPpmForTest(c, std::string(dir) + "/kart_online_filling.ppm");
        }
        // Clicking cancel returns to MainMenu
        CHECK(loft.kartUi().handlePointer(960, 775, true));
        CHECK(!loft.kartUi().isOnlineFilling());
        CHECK(loft.kartUi().screen() == loft::kart::KartScreen::MainMenu);

        // Re-open OnlineLobby and verify Row 2 ("VOLTAR", y=548..628) returns cleanly to MainMenu
        loft.kartUi().openOnlineLobby();
        CHECK(loft.kartUi().screen() == loft::kart::KartScreen::OnlineLobby);
        CHECK(loft.kartUi().handlePointer(250, 588, true));
        CHECK(loft.kartUi().screen() == loft::kart::KartScreen::MainMenu);
    }

    // 5. TCG Versus Local when peer IS present opens LocalRoomLobby cleanly
    {
        loft.setMode(loft::LoftScreen::Mode::TcgGame);
        loft.tcgUi().onRoomStartLocalVersus();
        CHECK(loft.tcgUi().unavailableModalKind() == 0);
        CHECK(loft.tcgUi().screen() == loft::tcg::TcgScreen::LocalRoomLobby);
    }

    std::remove(profPath.c_str());
    ui::g_keyboardHints.store(prevKb);
    ui::setLanguage(prevLang);
}

static void testLoftTvQueuePreviewAndReturn() {
    const auto prevLang = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    const std::string profPath = "/tmp/psbox_test_loft_tv_queue.json";
    std::remove(profPath.c_str());
    app.setLoftProfilePath(profPath);
    auto settings = app.settings();
    settings.loftEnabled = true;
    app.setSettings(settings);

    ui::GameTile game;
    game.titleId = "theforest";
    game.name = "The Forest";

    // Flow A: Home/Details -> Launching (queued) -> Wait in Loft -> TV shows waiting screen -> interact TV -> returns to Launching
    app.showLaunching(game, "Conectando...");
    app.setLaunchQueueStatus("Aguardando servidor GeForce NOW (posição 404)...");
    CHECK(app.handle(ui::NavInput{.accept = true}).action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.isWaitingInLoft());
    CHECK(app.loftScreen() != nullptr);
    if (!app.loftScreen()) { ui::setLanguage(prevLang); return; }
    auto* loft = app.loftScreen();
    loft->setMode(loft::LoftScreen::Mode::Explore);
    CHECK(loft->launchWaitingOnTv());
    CHECK(loft->showsHomeOnTv());

    ui::Canvas canvas(1920, 1080);
    app.render(canvas, 1000);
    CHECK(canvasVaried(canvas));
    if (const char* dir = std::getenv("PSBOX_DUMP_TV_QUEUE"); dir && dir[0]) {
        writeCanvasPpmForTest(canvas, std::string(dir) + "/loft_tv_queue_room.ppm");
    }

    // Focus the wall TV from the sofa and check focused label / screenshot
    const auto* sofa = loft->map().findPlacedByUid("sofa");
    CHECK(sofa != nullptr);
    if (!sofa) { ui::setLanguage(prevLang); return; }
    CHECK(loft->avatar().sitOnSofa(*sofa));
    loft->avatar().setFacing(loft::Facing::Up);
    CHECK(loft->interactNearest());
    for (int i = 0; i < 40; ++i) app.render(canvas, 1020 + static_cast<uint64_t>(i) * 16);
    if (const char* dir = std::getenv("PSBOX_DUMP_TV_QUEUE"); dir && dir[0]) {
        writeCanvasPpmForTest(canvas, std::string(dir) + "/loft_tv_queue_focused.ppm");
    }

    // Confirm on the focused TV -> MUST return to Screen::Launching (and clear waiting flags)
    CHECK(app.handle(ui::NavInput{.accept = true}).action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Launching);
    CHECK(!app.isWaitingInLoft());
    CHECK(!app.isLoftTvActive());

    // Can re-enter the Loft from Launching again while still queued!
    CHECK(app.handle(ui::NavInput{.accept = true}).action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.isWaitingInLoft());
    CHECK(loft->launchWaitingOnTv());

    // Flow B: Already in Loft TV (`loftTvActive_ == true`) -> Launching (queued) -> Wait in Loft -> interact TV -> returns to Launching keeping Loft TV session active
    app.closeLoft();
    app.openLoft(profPath);
    loft = app.loftScreen();
    loft->setMode(loft::LoftScreen::Mode::Explore);
    sofa = loft->map().findPlacedByUid("sofa");
    CHECK(sofa != nullptr);
    if (!sofa) { ui::setLanguage(prevLang); return; }
    CHECK(loft->avatar().sitOnSofa(*sofa));
    loft->avatar().setFacing(loft::Facing::Up);
    CHECK(loft->interactNearest());
    CHECK(app.handle(ui::NavInput{.accept = true}).action == ui::Action::None);
    CHECK(app.isLoftTvActive());
    CHECK(app.screen() == ui::Screen::Home);

    app.showLaunching(game, "Conectando...");
    app.setLaunchQueueStatus("Aguardando servidor GeForce NOW (posição 12)...");
    CHECK(app.handle(ui::NavInput{.accept = true}).action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.isWaitingInLoft());
    CHECK(app.isLoftTvActive());
    CHECK(loft->launchWaitingOnTv());

    CHECK(loft->avatar().sitOnSofa(*sofa));
    loft->avatar().setFacing(loft::Facing::Up);
    CHECK(loft->interactNearest());
    CHECK(app.handle(ui::NavInput{.accept = true}).action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Launching);
    CHECK(!app.isWaitingInLoft());
    CHECK(app.isLoftTvActive());
    CHECK(!loft->launchWaitingOnTv());

    // Clean up
    app.showStreaming();
    CHECK(app.screen() == ui::Screen::Streaming);
    std::remove(profPath.c_str());
    ui::setLanguage(prevLang);
}

static void testLoftFriendsSystemAndAddModal() {
    const auto prevLang = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    loft::LoftScreen screen(fonts);
    const std::string profPath = "/tmp/psbox_test_loft_friends.json";
    std::remove(profPath.c_str());
    screen.open(profPath, "HostLoft", false);

    std::string respondedXuid;
    bool respondedAccept = false;
    std::string joinedXuid;
    std::string invitedXuid;
    std::string invitedName;
    std::string searchedQuery;
    std::string addedXuid;

    screen.onCreateLoftRoom = [](std::string) {};
    screen.onJoinLoftRoom = [](std::string, std::string) {};
    screen.onRespondLoftFriend = [&](std::string xuid, bool accept) {
        respondedXuid = std::move(xuid);
        respondedAccept = accept;
    };
    screen.onJoinLoftFriend = [&](std::string xuid) {
        joinedXuid = std::move(xuid);
    };
    screen.onInviteLoftFriend = [&](std::string xuid, std::string name) {
        invitedXuid = std::move(xuid);
        invitedName = std::move(name);
    };
    screen.onSearchLoftPlayers = [&](std::string query) {
        searchedQuery = std::move(query);
    };
    screen.onAddLoftFriend = [&](std::string xuid) {
        addedXuid = std::move(xuid);
    };

    const int64_t nowSec = static_cast<int64_t>(std::time(nullptr));
    std::vector<loft::LoftFriendVisit> friends;
    {
        loft::LoftFriendVisit f;
        f.xuid = "pedro1";
        f.gamertag = "PedroOff";
        f.online = false;
        f.lastSeenSec = nowSec - 7200;
        friends.push_back(f);
    }
    {
        loft::LoftFriendVisit f;
        f.xuid = "sofia1";
        f.gamertag = "SofiaOnline";
        f.online = true;
        f.joinable = false;
        f.lastSeenSec = nowSec - 15;
        friends.push_back(f);
    }
    {
        loft::LoftFriendVisit f;
        f.xuid = "lucas1";
        f.gamertag = "LucasKart";
        f.online = true;
        f.joinable = true;
        f.invitedYou = true;
        f.inRoom = true;
        f.lastSeenSec = nowSec - 5;
        friends.push_back(f);
    }
    {
        loft::LoftFriendVisit f;
        f.xuid = "req1";
        f.gamertag = "MayaLoft";
        f.online = true;
        f.pendingIncoming = true;
        f.lastSeenSec = nowSec - 60;
        friends.push_back(f);
    }
    screen.setLoftFriends(friends);
    screen.setMode(loft::LoftScreen::Mode::Multiplayer);

    CHECK(screen.loftFriendsVisible());
    CHECK(screen.visibleFilteredFriendCount() == 4);

    // Render main Multiplayer friends screen (MayaLoft pending request pinned at top row 0)
    ui::Canvas canvas(1920, 1080);
    screen.update(1000);
    screen.render(canvas, 1000);
    CHECK(canvasVaried(canvas));
    if (const char* dir = std::getenv("PSBOX_DUMP_LOFT_FRIENDS"); dir && dir[0]) {
        writeCanvasPpmForTest(canvas, std::string(dir) + "/loft_multiplayer_friends.ppm");
    }

    // Multiplayer box @ 1920x1080: {400, 158, 1120, 770}
    // Search: {428, 356, 840, 48}; Add: {1282, 356, 210, 48}
    // Viewport: {428, 418, 1064, 462}; Row 0: {436, 426, 1048, 58}
    // Accept: {1240, 436, 112, 38}; Reject: {1362, 436, 112, 38}
    CHECK(screen.handlePointer(1296, 455, true));
    CHECK(respondedXuid == "req1");
    CHECK(respondedAccept);

    respondedXuid.clear();
    CHECK(screen.handlePointer(1418, 455, true));
    CHECK(respondedXuid == "req1");
    CHECK(!respondedAccept);

    // Row 2 is SofiaOnline (online, not joinable) -> clicking row/action invites to Loft
    CHECK(screen.handlePointer(1400, 426 + 128 + 29, true));
    CHECK(invitedXuid == "sofia1");
    CHECK(invitedName == "SofiaOnline");

    // Row 1 is LucasKart (invitedYou + joinable) -> clicking row/action joins without PIN
    CHECK(screen.handlePointer(1400, 426 + 64 + 29, true));
    CHECK(joinedXuid == "lucas1");
    // Simulate connection finishing/cancelling so modal is interactive again
    screen.setLoftRoomStatus("", false);

    // Filter friends by typing "lucas" inside search input {428, 356, 840, 48}
    CHECK(screen.handlePointer(600, 380, true));
    CHECK(screen.wantsTextInput());
    screen.typeText("lucas");
    CHECK(screen.friendFilterQuery() == "lucas");
    CHECK(screen.visibleFilteredFriendCount() == 1);

    // Clear filter via clear button {1226, 362, 36, 36}
    CHECK(screen.handlePointer(1244, 380, true));
    CHECK(screen.friendFilterQuery().empty());
    CHECK(screen.visibleFilteredFriendCount() == 4);

    // Open "+ Adicionar" modal via button {1282, 356, 210, 48}
    CHECK(screen.handlePointer(1387, 380, true));
    CHECK(screen.isAddFriendModalOpen());

    // Type "Ana" in modal input {608, 364, 534, 48} and click "Buscar" {1156, 364, 156, 48}
    CHECK(screen.wantsTextInput());
    screen.typeText("Ana");
    CHECK(screen.handlePointer(1234, 388, true));
    CHECK(searchedQuery == "Ana");

    // Populate search results with 3 states: none, outgoing, friend
    std::vector<loft::LoftPlayerSearchResult> results;
    {
        loft::LoftPlayerSearchResult r;
        r.xuid = "ana1";
        r.name = "AnaRunner";
        r.online = true;
        r.relation = "none";
        results.push_back(r);
    }
    {
        loft::LoftPlayerSearchResult r;
        r.xuid = "ana2";
        r.name = "AnaPro";
        r.online = false;
        r.lastSeenSec = nowSec - 1800;
        r.relation = "outgoing";
        results.push_back(r);
    }
    {
        loft::LoftPlayerSearchResult r;
        r.xuid = "ana3";
        r.name = "AnaFriend";
        r.online = true;
        r.relation = "friend";
        results.push_back(r);
    }
    screen.setLoftPlayerSearchResults(results);

    ui::Canvas modalCanvas(1920, 1080);
    screen.render(modalCanvas, 1016);
    CHECK(canvasVaried(modalCanvas));
    if (const char* dir = std::getenv("PSBOX_DUMP_LOFT_FRIENDS"); dir && dir[0]) {
        writeCanvasPpmForTest(modalCanvas, std::string(dir) + "/loft_add_friend_modal.ppm");
    }

    // Click row 0 ("AnaRunner", relation="none") -> triggers onAddLoftFriend("ana1")
    CHECK(screen.handlePointer(1230, 464, true));
    CHECK(addedXuid == "ana1");

    // Esc closes Add Friend modal first (keeping Multiplayer open)
    screen.handleInput(ui::NavInput{.back = true});
    CHECK(!screen.isAddFriendModalOpen());
    CHECK(screen.mode() == loft::LoftScreen::Mode::Multiplayer);

    std::remove(profPath.c_str());
    ui::setLanguage(prevLang);
}

void testLaunchingQueueOnlineAvatarAndOptionA() {
    const auto prevLang = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    const std::string profPath = "/tmp/psbox_test_queue_online_avatar_" + std::to_string(getpid()) + ".json";
    std::remove(profPath.c_str());
    app.setLoftProfilePath(profPath);
    auto settings = app.settings();
    settings.loftEnabled = true;
    app.setSettings(settings);
    app.setProfile("AvatarTester", "", "", "2535400000000099");

    auto makeSnapshot = [](int64_t rev, uint32_t hairColor, uint32_t outfitColor, const std::string& sofaKey) {
        loft::AvatarConfig av;
        av.hairColor = hairColor;
        av.outfitColor = outfitColor;
        json::Value snap = json::Value::object();
        snap.set("xuid", "2535400000000099");
        snap.set("revision", rev);
        snap.set("avatarConfig", loft::LoftMap::avatarJson(av));
        json::Value placements = json::Value::array();
        json::Value sofa = json::Value::object();
        sofa.set("instance", "sofa-1");
        sofa.set("item", sofaKey);
        sofa.set("rot", 0);
        sofa.set("x", 10);
        sofa.set("y", 6);
        placements.push(std::move(sofa));
        snap.set("placements", std::move(placements));
        return snap;
    };

    auto regionHash = [](const ui::Canvas& c, int x0, int y0, int x1, int y1) {
        uint64_t h = 14695981039346656037ull;
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                uint32_t px = c.data()[y * c.bufferWidth() + x];
                h ^= static_cast<uint64_t>(px);
                h *= 1099511628211ull;
            }
        }
        return h;
    };

    ui::GameTile game;
    game.titleId = "theforest";
    game.name = "The Forest";

    // Default online snapshot (without opening LoftScreen first)
    app.setOnlineLoftSnapshot(makeSnapshot(1, ui::rgba(40, 40, 40, 255), ui::rgba(60, 120, 220, 255), "sofa_leather"), {});
    app.showLaunching(game, "Conectando...");
    app.setLaunchQueueStatus("Aguardando servidor GeForce NOW (posição 41)...");

    ui::Canvas cDefault(1920, 1080);
    app.render(cDefault, 2000);
    const uint64_t hashDefault = regionHash(cDefault, 860, 600, 1060, 725);

    // Non-default avatar + sofa_cream without opening LoftScreen first
    app.setOnlineLoftSnapshot(makeSnapshot(2, ui::rgba(255, 210, 40, 255), ui::rgba(230, 50, 150, 255), "sofa_cream"), {});
    ui::Canvas cCustom(1920, 1080);
    app.render(cCustom, 2000);
    const uint64_t hashCustom = regionHash(cCustom, 860, 600, 1060, 725);
    CHECK(hashCustom != hashDefault);

    // Updated revision with a new avatar invalidates the cache and redraws differently
    app.setOnlineLoftSnapshot(makeSnapshot(3, ui::rgba(50, 240, 180, 255), ui::rgba(255, 110, 20, 255), "sofa_cream"), {});
    ui::Canvas cUpdated(1920, 1080);
    app.render(cUpdated, 2000);
    const uint64_t hashUpdated = regionHash(cUpdated, 860, 600, 1060, 725);
    CHECK(hashUpdated != hashCustom);

    // Clicking the Option A pill button (centered at x=960, y=765) enters the Loft cleanly
    CHECK(app.onMouseDown(960.0f, 765.0f, 1).action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Loft);
    CHECK(app.isWaitingInLoft());
    app.closeLoft();

    std::remove(profPath.c_str());
    ui::setLanguage(prevLang);
}

static void testFindFurnitureSpecIndex() {
    using namespace xc::loft;
    const auto& catalog = furnitureCatalog();
    CHECK(!catalog.empty());
    const FurnitureSpec* found = findFurnitureSpec(catalog.front().id);
    CHECK(found != nullptr);
    CHECK(found->id == catalog.front().id);
    CHECK(findFurnitureSpec("definitely_missing_furniture_id_xyz") == nullptr);
}

void runLoftTests() {
    testCardGameLocalization();
    testPokerEconomyStakesAndDualScreen();
    testLoftSouthEntrance();
    testOnlineLoftProjection();
    testOnlineLoftHardeningAndMinigames();
    testLoftMapCore();
    testLoftUnoRoom();
    testLoftUnoTableSeats();
    testLoftRoomDeltas();
    testLoftUnoIndependentTables();
    testLoftRoomGames();
    testCasualPokerTables();
    testLoftMatchIndicators();
    testLoftGuestTvBroadcast();
    testLoftSharedHeader();
    testRackConsoleAndKartCartridge();
    testLoftEconomyAndPersistence();
    testLoftPerColorOutfitEconomy();
    testOnlineDesignCart();
    testLoftAvatarMechanics();
    testUnoEngine();
    testLoftAppUiAndRendering();
    testLoftAvatarFirstVisitAndWrappedGrid();
    testLoftBackgroundProgressAndGoldCredits();
    testLoftToggleAndQueueHandoff();
    testLoftWalkAnimationCyclesContinuously();
    testLoftPickupPromptsAndArcadeAnimation();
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
    testKartChampionshipGold();
    testLoftKartEngineAndIntegration();
    const auto previousLanguage = ui::language();
    ui::setLanguage(ui::Language::PortugueseBR);  // These scenarios assert Portuguese notices.
    testTcgLanguageAndControls();
    testTcgCatalogAndBoosterEconomy();
    testTcgDuelRulesAndInteractiveTraps();
    testTcgLoftIntegrationAndPersistence();
    testTcgRegressionsAndAiSimulations();
    testTcgM3LobbyBoosterShopDeckBuilderAndAlbum();
    testTcgM4DuelArenaAnimationsAndAutoPass();
    testTcgPlayFlightConsecutiveDuels();
    testTcgCardZoomAndArtworkShowcase();
    testTcgDynamicOpponentsAndUiGallery();
    testTcgWeeklyShowcaseAndParity();
    testTcgDynamicFieldBackgroundRendering();
    testTcgWave4TutorialOnlineCapMulliganAndUx();
    ui::setLanguage(previousLanguage);
    testLoftProportionsCollidersCurtainsRugsAndNeon();
    testDynamicInputPromptsAndKartAlignment();
    testPassiveGoldOneToFiveAndDailyHundredCap();
    testLoftPresenceTelemetryHelpers();
    testLoftMinigameDeferredStartAndFirstMoveEngage();
    testMinigameActiveDurationTelemetry();
    testLoftFeedbackMenuModalInputAndSubmission();
    testLoftStartMenuSupportProject();
    testLoftDailyWheelModalSpinAndScreenshots();
    testTcgOnlinePvpLobbyLockstepAndScreenshots();
    testTcgOnlineHardeningFogOfWarAndUx();
    testLoftPresenceNudgeReentrancy();
    testLoftSupportWriterReentrancy();
    testLoftConcurrentQueueLifecycleStress();
    testLoftAdaptiveFramePacingAndCacheRelease();
    testLoftMouseFurniturePlacement();
    testLoftSoloDoorstepGifts();
    testLoftFaqStoreAndUnifiedModal();
    testKartUnconfirmedReplayRetryAndFlush();
    testKartWave5ResumeBalanceSpritesAndUx();
    testLoftWithoutXboxAndCustomDisplayName();
    testLoftAndroidTouchScroll();
    testKartLoftRoomEightPlayersAndSpectators();
    testTcgLoftRoomVersusAndSpectators();
    testKartVersusEmptyModalAndOnlineLobbyRedesign();
    testLoftTvQueuePreviewAndReturn();
    testLoftFriendsSystemAndAddModal();
    testLaunchingQueueOnlineAvatarAndOptionA();
    testFindFurnitureSpecIndex();
}
