// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_harness.h"
#include "loft/minigames/arcade/arcade_game.h"
#include "util/json.h"

void runArcadeTests() {
    using namespace xc::loft::arcade;
    const auto document = xc::json::parse(R"json({
        "version": 1,
        "lives": 1,
        "waves": [
            {"columns":1,"rows":1,"moveEveryTicks":120,"fireEveryTicks":600,"pointsPerEnemy":50},
            {"columns":1,"rows":1,"moveEveryTicks":120,"fireEveryTicks":15,"pointsPerEnemy":75}
        ]
    })json");
    CHECK(document.has_value());
    if (!document) return;
    const auto definition = Definition::parse(*document);
    CHECK(definition.has_value());
    if (!definition) return;

    auto invalid = *document;
    invalid.set("version", 2);
    CHECK(!Definition::parse(invalid));
    invalid = *document;
    invalid.set("lives", 1.5);
    CHECK(!Definition::parse(invalid));
    invalid = *document;
    invalid.set("waves", xc::json::Value::array());
    CHECK(!Definition::parse(invalid));

    Game victory(*definition);
    for (int tick = 0; tick < 180 && victory.result() == Result::Playing; ++tick)
        victory.step({.fire = true});
    CHECK(victory.result() == Result::Won);
    CHECK(victory.score() == 125);
    CHECK(victory.lives() == 1);
    victory.step({.left = true, .fire = true});
    CHECK(victory.score() == 125);
    CHECK(victory.player().x == kWidth / 2);

    Game defeat(*definition);
    for (int tick = 0; tick < 700 && defeat.result() == Result::Playing; ++tick)
        defeat.step({.left = true});
    CHECK(defeat.player().x == 8);
    for (int tick = 0; tick < 20000 && defeat.result() == Result::Playing; ++tick)
        defeat.step({});
    CHECK(defeat.result() == Result::Lost);
    CHECK(defeat.score() == 0);
}
