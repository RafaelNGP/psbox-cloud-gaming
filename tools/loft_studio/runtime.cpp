// SPDX-License-Identifier: GPL-3.0-or-later
// Browser-only adapter. Each WASM instance owns a disposable room.
#include "loft/loft_renderer.h"
#include "loft/minigames/arcade/arcade_game.h"
#include "loft/minigames/arcade/arcade_media.h"
#include "ui/strings.h"
#include <algorithm>
#include <cmath>

using namespace xc;
using namespace xc::loft;
#define EXPORT(name) extern "C" __attribute__((export_name(#name)))

namespace {
constexpr char cabinetId[] = "cab_0000000000000000";
constexpr int cameraY = -80;
LoftMap room;
LoftAvatar avatar;
LoftRenderer renderer;
ui::Canvas frame(800, 512);
ui::Image cabinet, sprites;
char config[24576];
std::optional<arcade::Game> game;
int selected = 0;
int revision = 0;
float elapsed = 0;
bool testing = false;

void spawn() {
    avatar.resetPosition(12.5f * kTileSize, 11.5f * kTileSize);
}

PlacedItem& current() { return room.placedItems()[selected]; }

int action() {
    if (avatar.isSitting()) {
        const auto* seat = room.findPlacedByUid(avatar.sittingOnUid());
        const auto* table = room.findPlacedByUid("table");
        if (seat && table && seat->catalogId == "chair_cafe" &&
            (seat->tx == table->tx-1 || seat->tx == table->tx+3) &&
            seat->ty >= table->ty && seat->ty < table->ty+2) return 8;
        return 3;
    }
    const auto* nearby = avatar.checkInteraction(room, false);
    if (nearby && (nearby->catalogId == "tv_rack" || nearby->inRackConsoleSlot)) return 7;
    if (nearby && nearby->catalogId == "table_wood") return 8;
    const auto* target = avatar.checkInteraction(room, true);
    if (!target) return 0;
    if (target->catalogId == "tv_wall" || target->inRackConsoleSlot) return 7;
    if (target->catalogId == cabinetId) return 1;
    const auto* spec = findFurnitureSpec(target->catalogId);
    return spec && spec->seatCount > 0 ? 2 : 0;
}
}

ui::Language xc::ui::language() { return ui::Language::PortugueseBR; }
const ui::Image* xc::loft::arcade::requestImage(const std::string&, bool) { return &cabinet; }

EXPORT(configBuffer) char* configBuffer() { return config; }
EXPORT(cabinetPixels) unsigned* cabinetPixels() { return cabinet.px.data(); }
EXPORT(spritePixels) unsigned* spritePixels() { return sprites.px.data(); }

EXPORT(configure) bool configure(int size) {
    if (size <= 0 || size > int(sizeof(config))) return false;
    auto data = json::parse(std::string_view(config, size));
    if (!data || !arcade::Definition::parse(*data)) return false;
    data->set("cabinet", std::string(64, '0'));
    data->set("sprites", std::string(64, '1'));
    data->set("revision", ++revision);
    auto catalog = json::Value::object();
    catalog.set(cabinetId, *data);
    updateArcadeCatalog(catalog);
    return arcadeRecord(cabinetId)["revision"].asInt() == revision;
}

EXPORT(resetRoom) void resetRoom() {
    cabinet = {64, 96, false, std::vector<uint32_t>(64*96)};
    sprites = {64, 32, false, std::vector<uint32_t>(64*32)};
    room.resetDefault();
    room.wallet().roomLightOn = true;
    room.placedItems() = {
        {"studio", cabinetId, 12, 5},
        {"chair", "chair_cafe", 20, 8, 3},
        {"couch", "sofa", 4, 6},
        {"light", "lamp", 2, 3},
        {"window", "window_rain", 4, 1},
        {"plant", "plant", 21, 3},
        {"carpet", "rug_blue", 3, 4},
        {"rack", "tv_rack", 16, 2},
        {"table", "table_wood", 17, 7},
        {"chair2", "chair_cafe", 16, 8, 1},
        {"tv", "tv_wall", 16, 1, 0, false, "", 1},
        {"console", "console_snes", 17, 2, 0, true, "rack"}
    };
    room.placedItems().back().inRackConsoleSlot = true;
    selected = 0;
    spawn();
    room.rebuildColliders();
}

EXPORT(selectObject) void selectObject(int index) {
    if (!testing && index >= 0 && index < int(room.placedItems().size())) selected = index;
}
EXPORT(tileX) int tileX() { return current().tx; }
EXPORT(tileY) int tileY() { return current().ty; }
EXPORT(rotation) int rotation() { return current().rot; }
EXPORT(rotatable) bool rotatable() { return findFurnitureSpec(current().catalogId)->rotatable; }
EXPORT(place) bool place(int x, int y, int rotation) {
    if (testing || selected >= 10 || selected == 7 || x < 0 || y < 0 || x >= room.width() || y >= room.height()) return false;
    auto& items = room.placedItems();
    auto item = current();
    if (rotation != item.rot && !rotatable()) return false;
    items.erase(items.begin() + selected);
    const auto check = room.canPlaceItem(item.catalogId, x, y, rotation, avatar.x(), avatar.y());
    const bool valid = check.ok && !check.onSurface;
    if (valid) {
        item.tx = x;
        item.ty = y;
        item.rot = rotation;
    }
    items.insert(items.begin() + selected, item);
    room.rebuildColliders();
    return valid;
}

EXPORT(setTest) void setTest(bool enabled) {
    testing = enabled;
    game.reset();
    spawn();
}
// Place the tester at the selected station, facing its interaction point.
EXPORT(approach) void approach(int index) {
    if (!testing || game || (index != 0 && index != 7 && index != 8)) return;
    const auto& item = room.placedItems()[index];
    const auto [w,h] = rotatedItemDims(item.catalogId, item.rot);
    avatar.resetPosition((item.tx + w * .5f) * kTileSize, (item.ty + h + .55f) * kTileSize);
    if (index == 8) {
        const auto& chair = room.placedItems()[1];
        if (chair.tx == item.tx+3 && chair.ty == item.ty+1) avatar.sitOnSofa(chair);
    }
}
EXPORT(interact) void interact() {
    if (!testing) return;
    if (game && game->result() == arcade::Result::Playing) return;
    if (game || action() == 1) {
        if (auto def = arcade::Definition::parse(arcadeRecord(cabinetId))) game.emplace(*def);
    } else if (action() == 2) {
        avatar.sitOnSofa(*avatar.checkInteraction(room, true));
    } else if (avatar.isSitting()) avatar.standUp();
}
EXPORT(exitGame) void exitGame() { game.reset(); }
EXPORT(prompt) int prompt() { return game ? 4 + int(game->result()) : action(); }
EXPORT(score) int score() { return game ? game->score() : 0; }
EXPORT(lives) int lives() { return game ? game->lives() : 0; }
EXPORT(step) void step(int x, int y, bool fire) {
    if (!testing) return;
    if (game) {
        game->step({x < 0, x > 0, fire});
        return;
    }
    ui::NavInput input;
    input.stickX = float(x);
    input.stickY = float(y);
    avatar.update(1.f / 60, input, room);
}

EXPORT(render) const uint32_t* render(float seconds, bool grid, bool colliders, bool light) {
    if (game) {
        frame.clear(ui::rgba(14, 13, 40));
        auto draw = [](arcade::Point p, bool enemy) {
            LoftRenderer::drawScaledSubImage(frame, sprites, {enemy ? 32 : 0,0,32,32},
                                            {64 + p.x*2, p.y*2, 32,32});
        };
        for (auto p : game->enemies()) draw(p, true);
        draw(game->player(), false);
        for (auto shot : game->shots())
            frame.fillRect({78 + shot.position.x*2, 12 + shot.position.y*2, 4, 8},
                           shot.enemy ? ui::rgba(255,150,90) : ui::rgba(90,255,206));
        return frame.data();
    }
    room.wallet().roomLightOn = light;
    renderer.renderRoom(frame, {}, room, avatar, room.roomStyle(), room.avatarConfig(),
                        0, cameraY, 1, seconds, grid && !testing, {}, nullptr, false, nullptr, false);
    if (!testing) {
        const auto& item = current();
        const auto [w,h] = rotatedItemDims(item.catalogId, item.rot);
        frame.strokeRect({item.tx*32, item.ty*32-cameraY, w*32, h*32}, ui::rgba(111,255,207), 2);
    }
    if (colliders) {
        for (const auto& item : room.placedItems()) {
            const auto shape = computeItemWorldCollider(item, room);
            if (!shape.active) continue;
            if (shape.isEllipse) {
                for (int y = -int(shape.d); y <= int(shape.d); ++y) {
                    int dx = int(shape.c * std::sqrt(1.f - y*y/(shape.d*shape.d)));
                    frame.fillRect({int(shape.a)-dx, int(shape.b)+y-cameraY, 2*dx+1, 1}, ui::rgba(255,95,95,150));
                }
            } else {
                frame.fillRect({int(shape.a),int(shape.b)-cameraY,int(shape.c-shape.a),int(shape.d-shape.b)},
                               ui::rgba(255,95,95,150));
            }
        }
    }
    return frame.data();
}

#include "furniture.inc"
