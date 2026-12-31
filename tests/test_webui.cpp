// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "test_harness.h"

#include "app/auto_deband.h"
#include "app/crash_guard.h"
#include "app/gyro_calibration.h"
#include "app/library.h"
#include "app/report.h"
#include "app/settings.h"
#include "app/settings_manager.h"
#include "app/shell.h"
#include "app/stream_player.h"
#include "app/update_check.h"
#include "app/updater.h"
#include "app/web_server.h"
#include "auth/account_seal.h"
#include "auth/auth_manager.h"
#include "auth/msa.h"
#include "auth/xbox_live.h"
#include "display/display.h"
#include "display/gpu.h"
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
#include "ui/components/web_control_card.h"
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

using namespace xc;

void testWebStreamingAndGamepad() {
    xc::app::WebServer srv;
    bool streamingFlag = false;
    std::string currentQuery = "";
    std::string currentTab = "gamepass";
    json::Value currentFilters = json::Value::object();

    xc::app::WebServerHooks hooks;
    hooks.isStreaming = [&]() { return streamingFlag; };
    hooks.getSearchParams = [&](std::string& q, std::string& tab, json::Value& f) {
        q = currentQuery;
        tab = currentTab;
        f = currentFilters;
    };
    hooks.setSearchParams = [&](const std::string* q, const std::string* tab, const json::Value* f) {
        if (q) currentQuery = *q;
        if (tab) currentTab = *tab;
        if (f) currentFilters = *f;
    };
    xc::app::setWebServerHooks(hooks);
    const std::string authQ = "?token=" + srv.sessionToken();

    // 1. GET /api/status when not streaming
    {
        auto res = srv.handleRequest("GET", "/api/status" + authQ, "");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j && j->isObject());
        CHECK((*j)["ok"].asBool(false) == true);
        CHECK((*j)["streaming"].asBool(true) == false);
    }

    // 2. POST /api/search when not streaming should succeed
    {
        auto res = srv.handleRequest("POST", "/api/search" + authQ, "{\"query\":\"halo\",\"tab\":\"gamepass\"}");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j && (*j)["ok"].asBool(false) == true);
        CHECK(currentQuery == "halo");
    }

    // 3. GET /api/status when streaming is active
    streamingFlag = true;
    {
        auto res = srv.handleRequest("GET", "/api/status" + authQ, "");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j && (*j)["streaming"].asBool(false) == true);
    }

    // 4. POST /api/search when streaming must be blocked with 409 Conflict
    {
        auto res = srv.handleRequest("POST", "/api/search" + authQ, "{\"query\":\"gears\",\"tab\":\"gamepass\"}");
        CHECK(res.status == 409);
        auto j = json::parse(res.body);
        CHECK(j && (*j)["ok"].asBool(true) == false);
        CHECK((*j)["error"].asString() == "streaming_active");
        CHECK(currentQuery == "halo"); // Search state was preserved and not changed
    }

    // 5. Virtual gamepad: Player 1 (main controller)
    {
        xc::app::resetVirtualGamepads();
        input::ControllerState s0;
        bool conn0 = false;
        xc::app::virtualGamepadState(0, s0, conn0);
        CHECK(!conn0);

        auto res = srv.handleRequest("POST", "/api/gamepad" + authQ,
            "{\"player\":1,\"btnA\":true,\"leftStickX\":0.75,\"leftStickY\":-0.5,\"btnNexus\":true}");
        CHECK(res.status == 200);
        bool ok = xc::app::virtualGamepadState(0, s0, conn0);
        CHECK(ok);
        CHECK(conn0);
        CHECK(s0.btnA == true);
        CHECK(s0.btnB == false);
        CHECK(s0.btnNexus == true);
        CHECK(std::abs(s0.leftStickX - 0.75f) < 0.01f);
        CHECK(std::abs(s0.leftStickY - (-0.5f)) < 0.01f);
    }

    // 6. Virtual gamepad: Player 2 (co-op controller)
    {
        input::ControllerState s1;
        bool conn1 = false;
        xc::app::virtualGamepadState(1, s1, conn1);
        CHECK(!conn1);

        auto res = srv.handleRequest("POST", "/api/gamepad" + authQ,
            "{\"player\":2,\"btnB\":true,\"triggerR2\":0.9,\"btnView\":true,\"dpadUp\":true}");
        CHECK(res.status == 200);
        bool ok = xc::app::virtualGamepadState(1, s1, conn1);
        CHECK(ok);
        CHECK(conn1);
        CHECK(s1.btnB == true);
        CHECK(s1.btnA == false);
        CHECK(s1.btnTouchpad == true); // btnView maps to btnTouchpad
        CHECK(s1.dpadUp == true);
        CHECK(std::abs(s1.triggerR2 - 0.9f) < 0.01f);
        // Test L3 and R3 buttons on Virtual Gamepad
        input::ControllerState s0;
        bool conn0 = false;
        auto resL3R3 = srv.handleRequest("POST", "/api/gamepad" + authQ,
            "{\"player\":1,\"btnL3\":true,\"btnR3\":true}");
        CHECK(resL3R3.status == 200);
        bool okL3R3 = xc::app::virtualGamepadState(0, s0, conn0);
        CHECK(okL3R3);
        CHECK(s0.btnL3 == true);
        CHECK(s0.btnR3 == true);
    }

    // 7. Reset virtual gamepads
    {
        xc::app::resetVirtualGamepads();
        input::ControllerState s0, s1;
        bool conn0 = false, conn1 = false;
        xc::app::virtualGamepadState(0, s0, conn0);
        xc::app::virtualGamepadState(1, s1, conn1);
        CHECK(!conn0);
        CHECK(!conn1);
    }

    // 8. Test AppUi::detailWanted prevents infinite re-fetching when detailInfo_ exists
    {
        ui::Fonts dummyFonts{};
        ui::ImageCache images([] {});
        ui::AppUi uiApp(dummyFonts, images);
        ui::GameTile tile;
        tile.productId = "PROD_UNRATED";
        tile.name = "Unrated Game";
        tile.description = "Short desc";
        tile.heroUrl = "http://example.com/hero.jpg";
        tile.ratingAge = ""; // Empty age rating

        uiApp.showDetails(tile);
        // First wanted call should ask for details
        std::string asked = uiApp.detailWanted(1000);
        CHECK(asked == "PROD_UNRATED");

        // Simulate priceLoop fetching details and storing in detailInfo_
        uiApp.setDetailInfo("PROD_UNRATED", "Longer desc", "Publisher X", {"Indie"}, "http://example.com/hero.jpg",
                            "", "", {});

        // Subsequent detailWanted calls (even after 5000ms) must NOT ask again
        std::string askedAfter = uiApp.detailWanted(10000);
        CHECK(askedAfter.empty());
    }

    xc::app::setWebServerHooks({});
}

static void testWebSettingsAndStreamMenu() {
    xc::app::WebServer srv;
    bool streamMenuUpdated = false;
    std::string lastStreamAction;
    json::Value lastStreamUpdate;
    json::Value currentSettings = json::Value::object();
    currentSettings.set("bitrateMbps", 25);
    currentSettings.set("resolution", "1080p");
    currentSettings.set("voiceRouting", 1);

    xc::app::WebServerHooks hooks;
    hooks.isStreaming = []() { return true; };
    hooks.getSettings = [&](json::Value& out) {
        out = currentSettings;
    };
    hooks.updateSettings = [&](const json::Value& root) {
        if (root.has("bitrateMbps")) currentSettings.set("bitrateMbps", root["bitrateMbps"].asInt());
        if (root.has("voiceRouting")) currentSettings.set("voiceRouting", root["voiceRouting"].asInt());
        return true;
    };
    hooks.getTelemetry = [](json::Value& stats) {
        stats = json::Value::object();
        stats.set("fps", 60.0);
        stats.set("decodeMs", 3.2);
        stats.set("rtt", 14.5);
        stats.set("packetLoss", 0.0);
        stats.set("bitrateKbps", 15200);
    };
    hooks.getStreamMenuState = [](json::Value& state) {
        state = json::Value::object();
        state.set("volume", 80);
        state.set("micMuted", false);
        state.set("sharpness", 2);
        state.set("casSharpness", 3);
        state.set("deband", true);
        state.set("stats", true);
        state.set("statsMode", 1);
        state.set("touchPadMouse", false);
        state.set("virtualGamepad", true);
    };
    hooks.updateStreamMenu = [&](const json::Value& update) {
        streamMenuUpdated = true;
        lastStreamUpdate = update;
        return true;
    };
    hooks.streamAction = [&](const std::string& action) {
        lastStreamAction = action;
    };
    xc::app::setWebServerHooks(hooks);
    const std::string authQ = "?token=" + srv.sessionToken();

    // 1. GET /api/settings
    {
        auto res = srv.handleRequest("GET", "/api/settings" + authQ, "");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j && j->isObject());
        CHECK((*j)["bitrateMbps"].asInt() == 25);
        CHECK((*j)["resolution"].str() == "1080p");
        CHECK((*j)["voiceRouting"].asInt() == 1);
    }

    // 2. POST /api/settings
    {
        auto res = srv.handleRequest("POST", "/api/settings" + authQ, R"({"bitrateMbps":40,"voiceRouting":2})");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j && (*j)["ok"].asBool() == true);
        CHECK(currentSettings["bitrateMbps"].asInt() == 40);
        CHECK(currentSettings["voiceRouting"].asInt() == 2);
    }

    // 3. GET /api/stats
    {
        auto res = srv.handleRequest("GET", "/api/stats" + authQ, "");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j && j->isObject());
        CHECK((*j)["fps"].asNumber() == 60.0);
        CHECK((*j)["decodeMs"].asNumber() == 3.2);
        CHECK((*j)["rtt"].asNumber() == 14.5);
    }

    // 4. GET /api/stream
    {
        auto res = srv.handleRequest("GET", "/api/stream" + authQ, "");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j && j->isObject());
        CHECK((*j)["volume"].asInt() == 80);
        CHECK((*j)["micMuted"].asBool() == false);
        CHECK((*j)["sharpness"].asInt() == 2);
        CHECK((*j)["casSharpness"].asInt() == 3);
        CHECK((*j)["virtualGamepad"].asBool() == true);
    }

    // 5. POST /api/stream with action
    {
        lastStreamAction.clear();
        auto res = srv.handleRequest("POST", "/api/stream" + authQ, R"({"action":"disconnect"})");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j && (*j)["ok"].asBool() == true);
        CHECK(lastStreamAction == "disconnect");
    }

    // 6. POST /api/stream with stream menu update
    {
        streamMenuUpdated = false;
        auto res = srv.handleRequest("POST", "/api/stream" + authQ, R"({"volume":65,"sharpness":1})");
        CHECK(res.status == 200);
        CHECK(streamMenuUpdated == true);
        CHECK(lastStreamUpdate["volume"].asInt() == 65);
        CHECK(lastStreamUpdate["sharpness"].asInt() == 1);
    }

    // 7. Error handling: invalid JSON
    {
        auto res = srv.handleRequest("POST", "/api/stream" + authQ, "invalid{json");
        CHECK(res.status == 400);
    }

    xc::app::setWebServerHooks({});
}

static void testWebSocketRFC6455() {
    // 1. RFC 6455 Handshake Accept Key test vector
    // Standard test vector from RFC 6455 Section 4.2.2:
    // Key: "dGhlIHNhbXBsZSBub25jZQ==" -> Accept: "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="
    std::string accept = app::ws::computeAccept("dGhlIHNhbXBsZSBub25jZQ==");
    CHECK(accept == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    // 2. Unmasked Text Frame
    std::string textMsg = "{\"type\":\"ping\"}";
    std::vector<uint8_t> frameText = app::ws::makeTextFrame(textMsg);
    app::ws::Frame parsed;
    size_t consumed = 0;
    CHECK(app::ws::parseFrame(frameText.data(), frameText.size(), parsed, consumed));
    CHECK(consumed == frameText.size());
    CHECK(parsed.fin);
    CHECK(parsed.opcode == app::ws::Opcode::Text);
    CHECK(std::string(parsed.payload.begin(), parsed.payload.end()) == textMsg);

    // 3. Masked Text Frame (as sent from client / browser)
    uint8_t maskKey[4] = {0x37, 0xfa, 0x21, 0x3d};
    std::string rawPayload = "Hello WebSocket";
    std::vector<uint8_t> maskedFrame;
    maskedFrame.push_back(static_cast<uint8_t>(0x81)); // FIN + Text
    maskedFrame.push_back(static_cast<uint8_t>(0x80 | rawPayload.size())); // Masked + len
    for (int i = 0; i < 4; ++i) maskedFrame.push_back(maskKey[i]);
    for (size_t i = 0; i < rawPayload.size(); ++i) {
        maskedFrame.push_back(static_cast<uint8_t>(rawPayload[i] ^ maskKey[i % 4]));
    }
    CHECK(app::ws::parseFrame(maskedFrame.data(), maskedFrame.size(), parsed, consumed));
    CHECK(consumed == maskedFrame.size());
    CHECK(std::string(parsed.payload.begin(), parsed.payload.end()) == rawPayload);

    // 4. Binary Frame
    std::vector<uint8_t> binData = {0x00, 0x01, 0x02, 0x03, 0x04, 0xFF, 0xFE};
    std::vector<uint8_t> frameBin = app::ws::makeBinaryFrame(binData.data(), binData.size());
    CHECK(app::ws::parseFrame(frameBin.data(), frameBin.size(), parsed, consumed));
    CHECK(parsed.opcode == app::ws::Opcode::Binary);
    CHECK(parsed.payload == binData);

    // 5. Ping & Pong Frames
    std::string pingStr = "heartbeat";
    std::vector<uint8_t> pingPayload(pingStr.begin(), pingStr.end());
    std::vector<uint8_t> framePing = app::ws::makeFrame(app::ws::Opcode::Ping, pingPayload.data(), pingPayload.size(), true);
    CHECK(app::ws::parseFrame(framePing.data(), framePing.size(), parsed, consumed));
    CHECK(parsed.opcode == app::ws::Opcode::Ping);
    CHECK(parsed.payload == pingPayload);

    std::vector<uint8_t> framePong = app::ws::makePongFrame(pingPayload);
    CHECK(app::ws::parseFrame(framePong.data(), framePong.size(), parsed, consumed));
    CHECK(parsed.opcode == app::ws::Opcode::Pong);
    CHECK(parsed.payload == pingPayload);

    // 6. Close Frame
    std::vector<uint8_t> frameClose = app::ws::makeCloseFrame(1000);
    CHECK(app::ws::parseFrame(frameClose.data(), frameClose.size(), parsed, consumed));
    CHECK(parsed.opcode == app::ws::Opcode::Close);

    // 7. parseGamepadJson test
    std::string gpJson = R"({
        "buttons": {
            "a": true, "b": false, "x": true, "y": false,
            "lb": true, "rb": false, "view": true, "menu": false,
            "dpad_up": true, "dpad_down": false, "dpad_left": false, "dpad_right": true
        },
        "axes": {
            "lx": -0.5, "ly": 0.75, "rx": 0.25, "ry": -0.8,
            "lt": 0.6, "rt": 1.0
        }
    })";
    auto j = json::parse(gpJson);
    CHECK(j.has_value());
    int slot = -1;
    input::ControllerState cs{};
    CHECK(app::parseGamepadJson(*j, slot, cs));
    CHECK(slot == 0);
    CHECK(cs.btnA == true);
    CHECK(cs.btnB == false);
    CHECK(cs.btnX == true);
    CHECK(cs.btnY == false);
    CHECK(cs.btnL1 == true);
    CHECK(cs.btnR1 == false);
    CHECK(cs.btnTouchpad == true);
    CHECK(cs.btnOptions == false);
    CHECK(cs.dpadUp == true);
    CHECK(cs.dpadRight == true);
    CHECK(std::abs(cs.leftStickX - (-0.5f)) < 0.01f);
    CHECK(std::abs(cs.leftStickY - 0.75f) < 0.01f);
    CHECK(std::abs(cs.rightStickX - 0.25f) < 0.01f);
    CHECK(std::abs(cs.rightStickY - (-0.8f)) < 0.01f);
    CHECK(std::abs(cs.triggerL2 - 0.6f) < 0.01f);
    CHECK(std::abs(cs.triggerR2 - 1.0f) < 0.01f);

    // 8. W3C Gamepad API standard arrays
    std::string w3cJson = R"({
        "player": 2,
        "buttons": [
            {"pressed": true, "value": 1.0},
            {"pressed": false, "value": 0.0},
            {"pressed": true, "value": 1.0},
            {"pressed": false, "value": 0.0},
            {"pressed": true, "value": 1.0},
            {"pressed": false, "value": 0.0},
            {"pressed": true, "value": 0.85},
            {"pressed": true, "value": 0.95},
            {"pressed": true, "value": 1.0},
            {"pressed": false, "value": 0.0},
            {"pressed": false, "value": 0.0},
            {"pressed": true, "value": 1.0},
            {"pressed": true, "value": 1.0},
            {"pressed": false, "value": 0.0},
            {"pressed": false, "value": 0.0},
            {"pressed": true, "value": 1.0},
            {"pressed": true, "value": 1.0}
        ],
        "axes": [0.45, -0.65, -0.3, 0.8]
    })";
    auto jW3c = json::parse(w3cJson);
    CHECK(jW3c.has_value());
    int w3cSlot = -1;
    input::ControllerState csW3c{};
    CHECK(app::parseGamepadJson(*jW3c, w3cSlot, csW3c));
    CHECK(w3cSlot == 1); // player 2 -> slot 1
    CHECK(csW3c.btnA == true);
    CHECK(csW3c.btnB == false);
    CHECK(csW3c.btnX == true);
    CHECK(csW3c.btnY == false);
    CHECK(csW3c.btnL1 == true);
    CHECK(csW3c.btnR1 == false);
    CHECK(std::abs(csW3c.triggerL2 - 0.85f) < 0.01f);
    CHECK(std::abs(csW3c.triggerR2 - 0.95f) < 0.01f);
    CHECK(csW3c.btnTouchpad == true); // index 8 View
    CHECK(csW3c.btnOptions == false); // index 9 Menu
    CHECK(csW3c.btnL3 == false);       // index 10
    CHECK(csW3c.btnR3 == true);        // index 11
    CHECK(csW3c.dpadUp == true);       // index 12
    CHECK(csW3c.dpadDown == false);    // index 13
    CHECK(csW3c.dpadLeft == false);    // index 14
    CHECK(csW3c.dpadRight == true);    // index 15
    CHECK(csW3c.btnNexus == true);     // index 16 Guide
    CHECK(std::abs(csW3c.leftStickX - 0.45f) < 0.01f);
    CHECK(std::abs(csW3c.leftStickY - (-0.65f)) < 0.01f);
    CHECK(std::abs(csW3c.rightStickX - (-0.3f)) < 0.01f);
    CHECK(std::abs(csW3c.rightStickY - 0.8f) < 0.01f);
}

namespace xc::app {
void releaseVirtualGamepadSlot(int slot);
}

static void testPlayerSwitchAndUnresolvedTiles() {
    // 1. Virtual Gamepad Multi-Phone Concurrency & Slot Release
    {
        app::resetVirtualGamepads();
        app::WebServer srv;
        const std::string authQ = "?token=" + srv.sessionToken();

        // Player 1 connects and sends input
        auto resP1 = srv.handleRequest("POST", "/api/gamepad" + authQ, "{\"player\":1,\"btnA\":true}");
        CHECK(resP1.status == 200);
        input::ControllerState s0{};
        bool conn0 = false;
        CHECK(app::virtualGamepadState(0, s0, conn0) && conn0);
        CHECK(s0.btnA);
        CHECK(app::virtualGamepadActiveAt(0) > 0);

        // Player 2 connects concurrently and sends input
        auto resP2 = srv.handleRequest("POST", "/api/gamepad" + authQ, "{\"player\":2,\"btnB\":true}");
        CHECK(resP2.status == 200);
        input::ControllerState s1{};
        bool conn1 = false;
        CHECK(app::virtualGamepadState(1, s1, conn1) && conn1);
        CHECK(s1.btnB);
        CHECK(app::virtualGamepadActiveAt(1) > 0);

        // Concurrency verification: Player 1 (Slot 0) must STILL be connected and active!
        // No cross-slot wiping occurred when Player 2 connected and sent inputs.
        input::ControllerState s0Check{};
        bool conn0Check = false;
        CHECK(app::virtualGamepadState(0, s0Check, conn0Check) && conn0Check);
        CHECK(s0Check.btnA);
        CHECK(app::virtualGamepadActiveAt(0) > 0);

        // Active switch without prevPlayer: touches slot 2 without dropping slots 0 or 1
        auto resP3 = srv.handleRequest("POST", "/api/gamepad" + authQ, "{\"player\":3,\"activeSwitch\":true,\"btnX\":true}");
        CHECK(resP3.status == 200);
        input::ControllerState s2{};
        bool conn2 = false;
        CHECK(app::virtualGamepadState(2, s2, conn2) && conn2);
        CHECK(s2.btnX);
        CHECK(app::virtualGamepadState(0, s0Check, conn0Check) && conn0Check);
        CHECK(app::virtualGamepadState(1, s1, conn1) && conn1);

        // Migration with optional prevPlayer: Player 2 (slot 1) migrates to Player 1 (slot 0)
        auto resMigrate = srv.handleRequest("POST", "/api/gamepad" + authQ,
            "{\"player\":1,\"activeSwitch\":true,\"prevPlayer\":1,\"btnY\":true}");
        CHECK(resMigrate.status == 200);
        CHECK(app::virtualGamepadState(0, s0, conn0) && conn0);
        CHECK(s0.btnY);

        // Slot 1 was explicitly released via prevPlayer
        input::ControllerState s1After{};
        bool conn1After = false;
        app::virtualGamepadState(1, s1After, conn1After);
        CHECK(!conn1After);
        CHECK(app::virtualGamepadActiveAt(1) == 0);

        // Direct non-destructive switchVirtualGamepadSlot test:
        // switchVirtualGamepadSlot(3) activates slot 3 without clearing slot 0
        app::switchVirtualGamepadSlot(3);
        input::ControllerState s3{};
        bool conn3 = false;
        CHECK(app::virtualGamepadState(3, s3, conn3) && conn3);
        CHECK(app::virtualGamepadActiveAt(3) > 0);
        CHECK(app::virtualGamepadState(0, s0, conn0) && conn0);

        // Direct releaseVirtualGamepadSlot test:
        // explicitly release slot 0
        app::releaseVirtualGamepadSlot(0);
        input::ControllerState s0After{};
        bool conn0After = false;
        app::virtualGamepadState(0, s0After, conn0After);
        CHECK(!conn0After);
        CHECK(app::virtualGamepadActiveAt(0) == 0);

        // Direct releaseVirtualGamepadSlot test on slot 3
        app::releaseVirtualGamepadSlot(3);
        app::virtualGamepadState(3, s3, conn3);
        CHECK(!conn3);
        CHECK(app::virtualGamepadActiveAt(3) == 0);
    }

    // 2. Library Filtering of Unresolved Store BigIds (e.g. bsr9nlhvf1kl)
    {
        app::Library lib;
        lib.markAsOwned("bsr9nlhvf1kl", "T_UNRESOLVED");
        auto ownedTiles = lib.owned();
        bool foundRawId = false;
        for (const auto& t : ownedTiles) {
            if (t.productId == "bsr9nlhvf1kl" || t.name == "bsr9nlhvf1kl" || t.tileUrl.empty()) {
                foundRawId = true;
            }
        }
        CHECK(!foundRawId);
    }

    // 3. WebUI HTML contains responsive layout, safe-area rules, and Layout Studio
    {
        app::WebServer srv;
        auto res = srv.handleRequest("GET", "/", "");
        CHECK(res.status == 200);
        CHECK(res.body.find("safe-area-inset-top") != std::string::npos);
        CHECK(res.body.find("safe-area-inset-bottom") != std::string::npos);
        CHECK(res.body.find("gamepad-viewport-wrapper") != std::string::npos);
        CHECK(res.body.find("gamepad-container") != std::string::npos);

        // Layout Studio components & storage persistence
        CHECK(res.body.find("studioToolbar") != std::string::npos);
        CHECK(res.body.find("btnToggleStudio") != std::string::npos);
        CHECK(res.body.find("Layout Studio") != std::string::npos);
        CHECK(res.body.find("psbox_layout_studio_v1") != std::string::npos);
        CHECK(res.body.find("exportStudioLayout") != std::string::npos);
        CHECK(res.body.find("importStudioLayout") != std::string::npos);
        CHECK(res.body.find("resetStudioLayout") != std::string::npos);
        CHECK(res.body.find("mod_stick_left") != std::string::npos);
        CHECK(res.body.find("mod_player_bar") != std::string::npos);

        // Layout JSON payload parsing verification
        std::string sampleLayout = R"({
            "hapticMs": 24,
            "stickSensitivity": 1.4,
            "modules": {
                "mod_stick_left": {"x": 50, "y": 100, "scale": 1.25},
                "mod_abxy": {"x": 700, "y": 110, "scale": 1.35}
            }
        })";
        auto parsedLayout = json::parse(sampleLayout);
        CHECK(parsedLayout.has_value());
        CHECK((*parsedLayout)["hapticMs"].asInt(0) == 24);
        CHECK((*parsedLayout)["stickSensitivity"].asNumber(0.0) > 1.39);
        CHECK((*parsedLayout)["modules"]["mod_stick_left"]["x"].asInt(0) == 50);

        auto resBoost = srv.handleRequest("GET", "/boost", "");
        CHECK(resBoost.status == 200);
        CHECK(resBoost.body.find("switchTab('stream')") != std::string::npos);

        auto resGenUi = srv.handleRequest("GET", "/generative_ui", "");
        CHECK(resGenUi.status == 200);
        CHECK(resGenUi.body.find("PSBox - Interactive UI Layout Editor") != std::string::npos);

        auto resGenUiHtml = srv.handleRequest("GET", "/generative_ui.html", "");
        CHECK(resGenUiHtml.status == 200);
        CHECK(resGenUiHtml.body.find("PSBox - Interactive UI Layout Editor") != std::string::npos);

        // Verify USB / secondary controller deadzone with unpopulated raw sticks
        input::setDeadzone(0.15f, 0.15f);
        input::ControllerState testPad{};
        testPad.leftStickX = 0.10f; // Inside deadzone (10% < 15%)
        testPad.leftStickY = 0.05f;
        input::applyPadSettings(testPad);
        CHECK(testPad.leftStickX == 0.0f);
        CHECK(testPad.leftStickY == 0.0f);

        input::ControllerState testPad2{};
        testPad2.leftStickX = 0.60f; // Outside deadzone (60% > 15%)
        input::applyPadSettings(testPad2);
        CHECK(testPad2.leftStickX > 0.0f);

        // Verify Circle button solid 360-degree rendering
        ui::Canvas canvas(64, 64);
        ui::Fonts fonts;
        ui::drawFaceButton(canvas, fonts.bold, ui::GlyphStyle::PlayStation, ui::PadButton::Circle, 32.0f, 32.0f, 16.0f);
        auto getPx = [&](int x, int y) { return canvas.data()[y * canvas.width() + x]; };
        // Ensure non-zero pixels exist in all 4 quadrants (solid 360 circle stroke)
        CHECK(getPx(32, 17) != 0); // Top
        CHECK(getPx(32, 47) != 0); // Bottom
        CHECK(getPx(17, 32) != 0); // Left
        CHECK(getPx(47, 32) != 0); // Right
    }
}

static void testWebReportAndGamepadLayout() {
    app::WebServer srv;
    const std::string authQ = "?token=" + srv.sessionToken();

    // 1. GET /api/report-issue
    {
        auto res = srv.handleRequest("GET", "/api/report-issue" + authQ, "");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j.has_value() && (*j)["ok"].asBool());
        CHECK((*j).has("url") && (*j)["url"].str().find("github.com") != std::string::npos);
        CHECK((*j).has("platform") && !(*j)["platform"].str().empty());
        CHECK((*j).has("release") && (*j)["release"].str() == XC_APP_VERSION);
    }

    // 2. POST /api/report-issue with custom title and description
    {
        auto res = srv.handleRequest("POST", "/api/report-issue" + authQ,
                                     "{\"title\":\"Audio crackling on PS5\",\"what\":\"Sound started stuttering during stream\"}");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j.has_value() && (*j)["ok"].asBool());
        CHECK((*j)["title"].str() == "Audio crackling on PS5");
        CHECK((*j)["url"].str().find("Audio+crackling+on+PS5") != std::string::npos);
    }

    // 3. WebUI HTML checks (enlarged sticks/buttons, no L3/R3 tap-click, report UI, RT visibility layout)
    {
        auto res = srv.handleRequest("GET", "/", "");
        CHECK(res.status == 200);
        // Report form in tab-logs
        CHECK(res.body.find("openGitHubReport()") != std::string::npos);
        CHECK(res.body.find("copySanitizedReport()") != std::string::npos);
        CHECK(res.body.find("reportTitle") != std::string::npos);
        // Portrait 2-row layout classes
        CHECK(res.body.find("pad-bumper-left") != std::string::npos);
        CHECK(res.body.find("pad-bumper-right") != std::string::npos);
        // Enlarged fullscreen sizes
        CHECK(res.body.find("width: 152px !important") != std::string::npos);
        CHECK(res.body.find("width: 160px !important") != std::string::npos);
        // Tap-click removed from setupStick calls
        CHECK(res.body.find("setupStick('leftStickZone', 'leftStickHead', 'leftStickX', 'leftStickY')") != std::string::npos);
        CHECK(res.body.find("setupStick('leftStickZone', 'leftStickHead', 'leftStickX', 'leftStickY', 'btnL3')") == std::string::npos);
        // Stick heads have no static L3/R3 text
        CHECK(res.body.find("id=\"leftStickHead\"></div>") != std::string::npos);
        CHECK(res.body.find("id=\"rightStickHead\"></div>") != std::string::npos);
    }
}

static void testCompanionTelemetryAndActions() {
    // 1. anyPadCaps() / padCaps(0) consistency
    {
        const input::PadCaps any = input::anyPadCaps();
        const input::PadCaps p0 = input::padCaps(0);
        if (p0.gyro) {
            CHECK(any.gyro == true);
        }
    }

    // 2. AppUi::fillCompanionJson: focusedGame across Details/Launching/Streaming/Home,
    // canonical playtime deduplication, consoles, regionRtt, cloud time, and pure-memory activeUsageSeconds.
    {
        ui::Fonts dummyFonts{};
        ui::ImageCache images([] {});
        ui::AppUi app(dummyFonts, images);

        ui::GameTile g1;
        g1.productId = "PROD_HALO";
        g1.titleId = "HALOINFINITE";
        g1.name = "Halo Infinite";
        g1.publisher = "Xbox Game Studios";
        g1.categories = {"Shooter", "Sci-Fi"};
        g1.platform = "XS";
        g1.playable = true;
        g1.mouseKeyboard = true;
        g1.plan = 3;
        g1.modes = 5;
        g1.ratingAge = "16";
        g1.friends = {{"FriendA", ""}, {"FriendB", ""}};

        ui::GameTile g2;
        g2.productId = "PROD_FORZA";
        g2.titleId = "FORZAHORIZON5";
        g2.name = "Forza Horizon 5";
        g2.publisher = "Playground";
        g2.platform = "XS";
        g2.playable = true;

        ui::GameTile g3;
        g3.productId = "PROD_BUY";
        g3.titleId = "BUYME";
        g3.name = "Buyable Title";
        g3.purchasable = true;
        g3.playable = false;

        ui::GameRow row;
        row.title = "Popular";
        row.tiles = {g1, g2};
        app.setCatalogState({row}, {g1, g2}, {g3}, true, true, {g1, g2}, {g1, g2, g3}, true, 12, 40);
        app.setPrefs({}, ui::LibrarySort::Recent, {"PROD_HALO"}, {"PROD_BUY"});

        ui::SettingsChoice sc = app.settings();
        sc.loftEnabled = false;
        // Same game stored under both productId and titleId (as worker_stream.cpp does):
        // must deduplicate to max(3600, 3600) = 3600 and max(1200, 1300) = 1300.
        sc.titlePlaytime["PROD_HALO"] = 3600;
        sc.titlePlaytime["HALOINFINITE"] = 3600;
        sc.titlePlaytime["PROD_FORZA"] = 1200;
        sc.titlePlaytime["FORZAHORIZON5"] = 1300;
        sc.titlePlaytime["UNRESOLVED_ID"] = 600;
        sc.titlePlaytime["ZERO_ID"] = 0;
        app.setSettings(sc);

        app.setProfile("Spartan117", "", "1234", "XUID123");
        app.setSubscription("Ultimate");
        app.setPlaytime(54000, 72000, false);
        app.setFreeTierSession(3600);
        app.setQueueTime("HALOINFINITE", 42);
        app.setRegions({"BrazilSouth", "EastUS"}, "BrazilSouth");
        app.setRegionLatency({
            {"WestEurope", 180}, {"BrazilSouth", 14}, {"EastUS", 95}, {"SouthCentralUS", 110},
            {"EastUS2", 99}, {"WestUS2", 145}, {"JapanEast", 240}, {"AustraliaEast", 280},
            {"KoreaCentral", 260}, {"BadNegative", -1}
        });

        std::vector<ui::ConsoleTile> consoles;
        for (int i = 0; i < 8; ++i) {
            consoles.push_back({"SRV" + std::to_string(i), "Xbox-" + std::to_string(i), "XboxSeriesX", "On"});
        }
        app.setConsoles(consoles, true);
        app.setUpdateState("1.9.7", "1.9.8", true);

        ui::NetworkTestState nts;
        nts.running = true;
        nts.natStatus = "UDP Reachable (18 ms)";
        app.setNetworkTestState(nts);

        ui::SignInCheckState scs;
        scs.running = true;
        app.setSignInCheckState(scs);

        // Details screen focusedGame
        app.showDetails(g1);
        json::Value comp = json::Value::object();
        app.fillCompanionJson(comp);

        CHECK(comp["screen"].str() == "game page");
        CHECK(comp["purchasableCount"].asInt(-1) == 1);
        CHECK(comp["favoritesCount"].asInt(-1) == 1);
        CHECK(comp["wishlistCount"].asInt(-1) == 1);
        CHECK(comp["consolesCount"].asInt(-1) == 8);
        CHECK(comp["consolesKnown"].asBool(false) == true);
        CHECK(comp["consoles"].isArray());
        CHECK(comp["consoles"].size() == 6);
        CHECK(comp["consoles"][0]["name"].str() == "Xbox-0");
        CHECK(app.loading() == true);
        CHECK(comp["loading"].asBool(false) == true);
        CHECK(comp["loadingDone"].asInt(-1) == 12);
        CHECK(comp["loadingTotal"].asInt(-1) == 40);
        CHECK(comp["cloudTimeRemaining"].asInt(-1) == 54000);
        CHECK(comp["cloudTimeMax"].asInt(-1) == 72000);
        CHECK(comp["cloudTimeUnlimited"].asBool(true) == false);
        CHECK(comp["freeTierSessionSeconds"].asInt(-1) == 3600);
        CHECK(comp["defaultRegion"].str() == "BrazilSouth");
        CHECK(comp["networkNatStatus"].str() == "UDP Reachable (18 ms)");
        CHECK(comp["networkTestRunning"].asBool(false) == true);
        CHECK(comp["signInCheckRunning"].asBool(false) == true);
        CHECK(comp["updateCurrent"].str() == "1.9.7");
        CHECK(comp["updateAvailable"].str() == "1.9.8");
        CHECK(comp["updateChecking"].asBool(false) == true);
        CHECK(comp["loftEnabled"].asBool(true) == false);
        CHECK(comp["activeUsageSeconds"].asInt(-1) == 0);

        // Region RTT sorted lowest first, max 8, negative skipped
        CHECK(comp["regionRtt"].isObject());
        CHECK(comp["regionRtt"].members().size() == 8);
        CHECK(comp["regionRtt"].members()[0].first == "BrazilSouth");
        CHECK(comp["regionRtt"].members()[0].second.asInt(-1) == 14);
        CHECK(!comp["regionRtt"].has("BadNegative"));
        CHECK(!comp["regionRtt"].has("AustraliaEast"));

        // Deduplicated playtime stats: 3600 + 1300 + 600 = 5500, 3 games
        CHECK(comp["totalPlaytimeSeconds"].asInt(-1) == 5500);
        CHECK(comp["playedGamesCount"].asInt(-1) == 3);
        CHECK(comp["topPlayed"].isArray());
        CHECK(comp["topPlayed"].size() == 3);
        CHECK(comp["topPlayed"][0]["name"].str() == "Halo Infinite");
        CHECK(comp["topPlayed"][0]["seconds"].asInt(-1) == 3600);
        CHECK(comp["topPlayed"][1]["name"].str() == "Forza Horizon 5");
        CHECK(comp["topPlayed"][1]["seconds"].asInt(-1) == 1300);
        CHECK(comp["topPlayed"][2]["name"].str() == "UNRESOLVED_ID");
        CHECK(comp["topPlayed"][2]["seconds"].asInt(-1) == 600);

        uint64_t outTotal = 0;
        size_t outCount = 0;
        app.deduplicatedPlaytimeStats(sc.titlePlaytime, outTotal, outCount);
        CHECK(outTotal == 5500);
        CHECK(outCount == 3);

        // focusedGame details
        const auto& fg = comp["focusedGame"];
        CHECK(fg["name"].str() == "Halo Infinite");
        CHECK(fg["playedSeconds"].asInt(-1) == 3600); // not 7200!
        CHECK(fg["favorite"].asBool(false) == true);
        CHECK(fg["wishlist"].asBool(true) == false);
        CHECK(fg["purchasable"].asBool(true) == false);
        CHECK(fg["modes"].asInt(-1) == 5);
        CHECK(fg["ratingAge"].str() == "16");
        CHECK(fg["friendsCount"].asInt(-1) == 2);
        CHECK(fg["queueSeconds"].asInt(-1) == 42);

        // Launching & Streaming focusedGame resolution
        app.showLaunching(g2, "Connecting...");
        json::Value compLaunch = json::Value::object();
        app.fillCompanionJson(compLaunch);
        CHECK(compLaunch["screen"].str() == "launching");
        CHECK(compLaunch["focusedGame"]["name"].str() == "Forza Horizon 5");
        CHECK(compLaunch["focusedGame"]["playedSeconds"].asInt(-1) == 1200); // productId lookup first, never summed with titleId
        CHECK(compLaunch["focusedGame"]["queueSeconds"].asInt(0) == -1);

        // Fallback to titleId when productId is not in titlePlaytime
        ui::GameTile gTitleOnly = g2;
        gTitleOnly.productId = "PROD_UNLISTED";
        app.showDetails(gTitleOnly);
        json::Value compTitleFallback = json::Value::object();
        app.fillCompanionJson(compTitleFallback);
        CHECK(compTitleFallback["focusedGame"]["playedSeconds"].asInt(-1) == 1300);

        app.showLaunching(g2, "Connecting...");
        app.showStreaming();
        json::Value compStream = json::Value::object();
        app.fillCompanionJson(compStream);
        CHECK(compStream["screen"].str() == "streaming");
        CHECK(compStream["focusedGame"]["name"].str() == "Forza Horizon 5");

        // Home Library focusedGame wishlist check
        app.showHome();
        app.setSearchTab(ui::Tab::Library);
        json::Value compLib = json::Value::object();
        app.fillCompanionJson(compLib);
        CHECK(compLib["tab"].str() == "library");
        CHECK(compLib["focusedGame"]["name"].str() == "Halo Infinite");
    }

    // 3. POST /api/companion/action & HTTP 409 wire status mapping
    {
        app::WebServer srv;
        app::setWebServerHooks({});
        const std::string authQ = "?token=" + srv.sessionToken();

        // Unset hook -> 400
        auto noHookRes = srv.handleRequest("POST", "/api/companion/action" + authQ, "{\"action\":\"refresh_library\"}");
        CHECK(noHookRes.status == 400);

        bool busy = false;
        std::string lastAction;
        app::WebServerHooks hooks;
        hooks.isStreaming = [&]() { return busy; };
        hooks.companionAction = [&](const std::string& action) -> int {
            if (action != "refresh_library" && action != "network_test" &&
                action != "signin_check" && action != "refresh_consoles") {
                return -1;
            }
            if (busy) return 1;
            lastAction = action;
            return 0;
        };
        app::setWebServerHooks(hooks);

        CHECK(srv.handleRequest("POST", "/api/companion/action" + authQ, "bad{json").status == 400);
        CHECK(srv.handleRequest("POST", "/api/companion/action" + authQ, "{}").status == 400);
        CHECK(srv.handleRequest("POST", "/api/companion/action" + authQ, "{\"action\":\"\"}").status == 400);
        CHECK(srv.handleRequest("POST", "/api/companion/action" + authQ, "{\"action\":\"unknown\"}").status == 400);

        auto okRes = srv.handleRequest("POST", "/api/companion/action" + authQ, "{\"action\":\"network_test\"}");
        CHECK(okRes.status == 200);
        CHECK(lastAction == "network_test");
        auto okJson = json::parse(okRes.body);
        CHECK(okJson && (*okJson)["ok"].asBool(false) == true);

        busy = true;
        auto busyRes = srv.handleRequest("POST", "/api/companion/action" + authQ, "{\"action\":\"refresh_library\"}");
        CHECK(busyRes.status == 409);
        auto busyJson = json::parse(busyRes.body);
        CHECK(busyJson && (*busyJson)["ok"].asBool(true) == false);
        CHECK((*busyJson)["error"].str() == "busy");

        // Verify raw HTTP wire status line for 409 Conflict (POST /api/search & /api/companion/action)
        uint16_t boundPort = 0;
        for (uint16_t p = 18190; p <= 18199; ++p) {
            if (srv.start(p)) {
                boundPort = p;
                break;
            }
        }
        CHECK(boundPort != 0);
        if (boundPort != 0) {
            auto sendHttpPost = [&](const std::string& path, const std::string& body) -> std::string {
                std::string err;
                net::Socket sock = net::connectTcpSocket("127.0.0.1", boundPort, 2000, err);
                if (!sock.valid()) return {};
                std::string req = "POST " + path + " HTTP/1.1\r\n"
                                  "Host: 127.0.0.1:" + std::to_string(boundPort) + "\r\n"
                                  "X-PSBox-Token: " + srv.sessionToken() + "\r\n"
                                  "Content-Type: application/json\r\n"
                                  "Content-Length: " + std::to_string(body.size()) + "\r\n"
                                  "Connection: close\r\n\r\n" + body;
                net::sendNoSignal(sock, req.data(), req.size());
                std::string resp;
                char buf[1024];
                for (;;) {
                    ssize_t n = net::recvSocket(sock, buf, sizeof(buf), 0);
                    if (n <= 0) break;
                    resp.append(buf, static_cast<size_t>(n));
                }
                net::closeSocket(sock);
                return resp;
            };
            const std::string wireAction409 = sendHttpPost("/api/companion/action", "{\"action\":\"refresh_library\"}");
            CHECK(wireAction409.rfind("HTTP/1.1 409 Conflict\r\n", 0) == 0);
            const std::string wireSearch409 = sendHttpPost("/api/search", "{\"query\":\"halo\"}");
            CHECK(wireSearch409.rfind("HTTP/1.1 409 Conflict\r\n", 0) == 0);
            srv.stop();
        }
        app::setWebServerHooks({});
    }
}

static void testAchievementsFpsChartAndSessionActions() {
    // 1. Achievement progression.requirements parsing (R1)
    {
        net::setTestTransport([](const net::Request& req) -> net::Response {
            net::Response res;
            if (req.url.find("achievements.xboxlive.com") != std::string::npos) {
                res.status = 200;
                res.body = R"({
                  "achievements": [
                    {
                      "id": "1",
                      "name": "First Blood",
                      "description": "Win a match",
                      "lockedDescription": "Win 1 match",
                      "isSecret": false,
                      "progressState": "Achieved",
                      "progression": { "timeUnlocked": "2026-01-01T00:00:00Z", "requirements": [{ "current": "1", "target": "1" }] },
                      "rewards": [{ "type": "Gamerscore", "value": "20" }],
                      "mediaAssets": [{ "type": "Icon", "url": "https://img/1.png" }]
                    },
                    {
                      "id": "2",
                      "name": "Sharp Shooter",
                      "description": "Get 10 headshots",
                      "lockedDescription": "Score 10 headshots",
                      "isSecret": false,
                      "progressState": "InProgress",
                      "progression": { "requirements": [{ "current": "4", "target": "10" }] },
                      "rewards": [{ "type": "Gamerscore", "value": "30" }]
                    }
                  ]
                })";
            }
            return res;
        });
        xcloud::TitleAchievements ta;
        std::string err;
        CHECK(xcloud::fetchTitleAchievements("XBL3.0 x=a;b", "xuid1", "12345", ta, err));
        CHECK(ta.items.size() == 2);
        CHECK(ta.unlockedCount == 1);
        CHECK(ta.totalCount == 2);
        CHECK(ta.items[0].unlocked);
        CHECK(ta.items[0].progressPercent == 100);
        CHECK(!ta.items[1].unlocked);
        CHECK(ta.items[1].hasProgress);
        CHECK(ta.items[1].progressCurrent == 4.0);
        CHECK(ta.items[1].progressTarget == 10.0);
        CHECK(ta.items[1].progressPercent == 40);
        net::setTestTransport({});
    }

    // 2. GET /api/achievements (normal, refresh, error, unavailable) & GET /api/achievements/ta-search (R1)
    {
        app::WebServer srv;
        bool lastForceRefresh = false;
        std::string mode = "normal";
        app::WebServerHooks hooks;
        hooks.isStreaming = []() { return true; };
        hooks.getAchievements = [&](json::Value& out, bool forceRefresh) {
            lastForceRefresh = forceRefresh;
            out.set("ok", true);
            out.set("streaming", true);
            if (mode == "unavailable") {
                out.set("available", false);
                out.set("loading", false);
                out.set("error", "");
                out.set("items", json::Value::array());
            } else if (mode == "error") {
                out.set("available", true);
                out.set("loading", false);
                out.set("error", "HTTP 503");
                out.set("items", json::Value::array());
            } else {
                out.set("available", true);
                out.set("loading", false);
                out.set("error", "");
                out.set("unlockedCount", static_cast<int64_t>(1));
                out.set("totalCount", static_cast<int64_t>(2));
                json::Value items = json::Value::array();
                json::Value it = json::Value::object();
                it.set("id", "2");
                it.set("name", "Sharp Shooter");
                it.set("progressPercent", static_cast<int64_t>(40));
                it.set("hasProgress", true);
                items.push(std::move(it));
                out.set("items", std::move(items));
            }
        };
        hooks.getTelemetry = [](json::Value& stats) {
            stats.set("fps", static_cast<int64_t>(60));
            json::Value hist = json::Value::array();
            hist.push(static_cast<int64_t>(59));
            hist.push(static_cast<int64_t>(60));
            stats.set("fpsHistory", std::move(hist));
            stats.set("fpsTarget", static_cast<int64_t>(60));
        };
        app::setWebServerHooks(hooks);
        const std::string authQ = "?token=" + srv.sessionToken();
        const std::string authAmp = "&token=" + srv.sessionToken();

        auto r1 = srv.handleRequest("GET", "/api/achievements" + authQ, "");
        CHECK(r1.status == 200);
        CHECK(!lastForceRefresh);
        auto j1 = json::parse(r1.body);
        CHECK(j1 && (*j1)["available"].asBool() && (*j1)["items"].size() == 1);

        auto rRefresh = srv.handleRequest("GET", "/api/achievements?refresh=1" + authAmp, "");
        CHECK(rRefresh.status == 200);
        CHECK(lastForceRefresh);

        mode = "unavailable";
        auto rUnavail = srv.handleRequest("GET", "/api/achievements" + authQ, "");
        auto jUnavail = json::parse(rUnavail.body);
        CHECK(jUnavail && !(*jUnavail)["available"].asBool() && !(*jUnavail)["loading"].asBool());

        mode = "error";
        auto rErr = srv.handleRequest("GET", "/api/achievements" + authQ, "");
        auto jErr = json::parse(rErr.body);
        CHECK(jErr && (*jErr)["error"].asString() == "HTTP 503");

        // R2: /api/stats returns fpsHistory array and fpsTarget
        auto rStats = srv.handleRequest("GET", "/api/stats" + authQ, "");
        CHECK(rStats.status == 200);
        auto jStats = json::parse(rStats.body);
        CHECK(jStats && (*jStats)["fpsHistory"].isArray() && (*jStats)["fpsHistory"].size() == 2);
        CHECK((*jStats)["fpsTarget"].asInt() == 60);

        // R1: /api/achievements/ta-search missing q -> 400
        auto rMissingQ = srv.handleRequest("GET", "/api/achievements/ta-search" + authQ, "");
        CHECK(rMissingQ.status == 400);

        // R1: /api/achievements/ta-search Cloudflare 403 -> blocked: true
        net::setTestTransport([](const net::Request& req) -> net::Response {
            CHECK(req.timeoutMs <= 3000);
            net::Response res;
            res.status = 403;
            res.headers["cf-mitigated"] = "challenge";
            res.body = "<html>Just a moment...</html>";
            return res;
        });
        auto rTaBlocked = srv.handleRequest("GET", "/api/achievements/ta-search?q=Fortnite%20Victory" + authAmp, "");
        CHECK(rTaBlocked.status == 200);
        auto jTaBlocked = json::parse(rTaBlocked.body);
        CHECK(jTaBlocked && (*jTaBlocked)["blocked"].asBool() && (*jTaBlocked)["results"].size() == 0);

        // R1: /api/achievements/ta-search HTTP 200 HTML parsing
        net::setTestTransport([](const net::Request&) -> net::Response {
            net::Response res;
            res.status = 200;
            res.body = R"(<div><a href="/a123456/victory-royale-achievement">Victory Royale</a></div>)";
            return res;
        });
        auto rTaOk = srv.handleRequest("GET", "/api/achievements/ta-search?q=Victory%20Royale" + authAmp, "");
        CHECK(rTaOk.status == 200);
        auto jTaOk = json::parse(rTaOk.body);
        CHECK(jTaOk && !(*jTaOk)["blocked"].asBool() && (*jTaOk)["results"].size() == 1);
        CHECK((*jTaOk)["results"][0]["title"].asString() == "Victory Royale");
        CHECK((*jTaOk)["results"][0]["url"].asString() == "https://www.trueachievements.com/a123456/victory-royale-achievement");
        net::setTestTransport({});
        app::setWebServerHooks({});
    }

    // 3. Persistent achievements & icon disk cache + /api/achievements/icon route
    {
        const std::string tmpCache = "/tmp/xcloud-ach-cache-test";
        fs::removeTree(tmpCache);
        xcloud::TitleAchievements sample;
        sample.unlockedCount = 1;
        sample.totalCount = 1;
        sample.unlockedGamerscore = 25;
        sample.totalGamerscore = 25;
        xcloud::Achievement a;
        a.id = "42";
        a.name = "Cached Trophy";
        a.iconUrl = "https://images-eds-ssl.xboxlive.com/image?url=mock";
        a.gamerscore = 25;
        a.unlocked = true;
        a.progressPercent = 100;
        a.hasProgress = true;
        sample.items.push_back(a);

        CHECK(xcloud::saveCachedTitleAchievements(tmpCache, "999888", "pt-BR", sample));
        xcloud::TitleAchievements reloaded;
        CHECK(xcloud::loadCachedTitleAchievements(tmpCache, "999888", "pt-BR", reloaded));
        CHECK(reloaded.items.size() == 1);
        CHECK(reloaded.items[0].name == "Cached Trophy");
        CHECK(reloaded.items[0].progressPercent == 100);

        int iconFetchCount = 0;
        net::setTestTransport([&](const net::Request&) -> net::Response {
            ++iconFetchCount;
            net::Response r;
            r.status = 200;
            r.body = std::string("\x89PNG\r\n\x1a\n0123456789abcdef", 24);
            return r;
        });
        CHECK(xcloud::prefetchAchievementIcons(tmpCache, "999888", reloaded) == 1);
        CHECK(iconFetchCount == 1);
        // Second prefetch MUST hit disk cache with zero network requests!
        CHECK(xcloud::prefetchAchievementIcons(tmpCache, "999888", reloaded) == 0);
        CHECK(iconFetchCount == 1);
        net::setTestTransport({});

        app::WebServer srv;
        auto rBad = srv.handleRequest("GET", "/api/achievements/icon?title=../etc&id=42&token=" + srv.sessionToken(), "");
        CHECK(rBad.status == 400);
        fs::removeTree(tmpCache);
    }

    // 4. R5 + R1 + R2 embedded HTML invariants
    {
        std::string html = app::webServerIndexHtml();
        CHECK(html.find("id=\"dsSettingsStreamRow\"") == std::string::npos);
        CHECK(html.find("id=\"dualQuickBar\"") == std::string::npos);
        CHECK(html.find("id=\"streamSessionActions\"") != std::string::npos);
        CHECK(html.find("id=\"sgAchievementsPanel\"") != std::string::npos);
        CHECK(html.find("id=\"fpsChartCanvas\"") != std::string::npos);
        CHECK(html.find("id=\"dsNavSearchLabel\"") != std::string::npos);
        CHECK(html.find("ds-nav-svg-trophy") != std::string::npos);
    }
}

static void testWebServerSecurityAndHardening() {
    // 1. Cryptographic per-session token generation, formatting & QR URLs
    {
        app::WebServer s1;
        app::WebServer s2;
        CHECK(s1.sessionToken().size() == 16);
        CHECK(s2.sessionToken().size() == 16);
        CHECK(s1.sessionToken() != s2.sessionToken());
        CHECK(s1.pairingCode().size() == 19); // XXXX-XXXX-XXXX-XXXX
        CHECK(s1.pairingCode()[4] == '-' && s1.pairingCode()[9] == '-' && s1.pairingCode()[14] == '-');

        CHECK(s1.isValidToken(s1.sessionToken()));
        CHECK(s1.isValidToken(s1.pairingCode()));
        std::string lowerCode = s1.pairingCode();
        for (char& c : lowerCode) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        CHECK(s1.isValidToken(lowerCode));
        CHECK(!s1.isValidToken(""));
        CHECK(!s1.isValidToken("WRONG-TOKEN-1234"));
        CHECK(!s1.isValidToken(s2.sessionToken()));

        const std::string qrRoot = s1.qrUrl();
        CHECK(qrRoot.find("/?token=" + s1.sessionToken()) != std::string::npos);
        const std::string qrGp = s1.qrUrl("/?tab=gamepad");
        CHECK(qrGp.find("/?tab=gamepad&token=" + s1.sessionToken()) != std::string::npos);

        // WebControlCard::resolveUrl stays clean while resolveQrUrl appends active g_webServer token
        auto savedGlobal = std::move(app::g_webServer);
        app::g_webServer = std::make_unique<app::WebServer>();
        const std::string disp = ui::WebControlCard::resolveUrl("http://192.168.1.50:8080");
        const std::string qr = ui::WebControlCard::resolveQrUrl("http://192.168.1.50:8080");
        CHECK(disp == "http://192.168.1.50:8080");
        CHECK(qr == "http://192.168.1.50:8080/?token=" + app::g_webServer->sessionToken());
        CHECK(ui::WebControlCard::resolveQrUrl(qr) == qr); // idempotent
        app::g_webServer = std::move(savedGlobal);
    }

    // 2. Unauthenticated API mutations & sensitive reads rejected with 401; valid token accepted with 200
    {
        app::WebServer srv;
        bool settingsMutated = false;
        bool searchMutated = false;
        bool streamMutated = false;
        bool companionMutated = false;
        bool minigameMutated = false;
        bool gamepadMutated = false;

        app::WebServerHooks hooks;
        hooks.isStreaming = []() { return false; };
        hooks.updateSettings = [&](const json::Value&) { settingsMutated = true; return true; };
        hooks.setSearchParams = [&](const std::string*, const std::string*, const json::Value*) { searchMutated = true; };
        hooks.streamAction = [&](const std::string&) { streamMutated = true; };
        hooks.companionAction = [&](const std::string&) { companionMutated = true; return 0; };
        hooks.minigameAction = [&](const json::Value&) { minigameMutated = true; return true; };
        hooks.injectGamepad = [&](int, const input::ControllerState&) { gamepadMutated = true; };
        app::setWebServerHooks(hooks);

        // Unauthenticated mutations -> 401 and zero side effects
        CHECK(srv.handleRequest("POST", "/api/settings", R"({"resolution":"720p"})").status == 401);
        CHECK(srv.handleRequest("POST", "/api/search", R"({"query":"halo"})").status == 401);
        CHECK(srv.handleRequest("POST", "/api/stream", R"({"action":"end_session"})").status == 401);
        CHECK(srv.handleRequest("POST", "/api/companion/action", R"({"action":"refresh_library"})").status == 401);
        CHECK(srv.handleRequest("POST", "/api/minigame/action", R"({"action":"pass"})").status == 401);
        CHECK(srv.handleRequest("POST", "/api/gamepad", R"({"player":1,"btnA":true})").status == 401);
        CHECK(srv.handleRequest("POST", "/api/input", R"({"player":1,"btnA":true})").status == 401);
        CHECK(srv.handleRequest("POST", "/api/report-issue", R"({"title":"x"})").status == 401);
        CHECK(!settingsMutated && !searchMutated && !streamMutated && !companionMutated && !minigameMutated && !gamepadMutated);

        // Unauthenticated sensitive reads -> 401
        CHECK(srv.handleRequest("GET", "/api/log", "").status == 401);
        CHECK(srv.handleRequest("GET", "/api/log/prev", "").status == 401);
        CHECK(srv.handleRequest("GET", "/api/report-issue", "").status == 401);
        CHECK(srv.handleRequest("GET", "/api/qr/gamepad.svg", "").status == 401);
        CHECK(srv.handleRequest("GET", "/api/settings", "").status == 401);
        CHECK(srv.handleRequest("GET", "/api/status", "").status == 401);
        CHECK(srv.handleRequest("GET", "/api/achievements/ta-search?q=halo", "").status == 401);

        // Public UI shell & auth status still reachable without token
        auto rIndex = srv.handleRequest("GET", "/", "");
        CHECK(rIndex.status == 200);
        CHECK(rIndex.extraHeaders.find("Set-Cookie:") == std::string::npos);
        auto rAuthNoTok = srv.handleRequest("GET", "/api/auth/status", "");
        CHECK(rAuthNoTok.status == 200);
        auto jAuthNoTok = json::parse(rAuthNoTok.body);
        CHECK(jAuthNoTok && (*jAuthNoTok)["authenticated"].asBool(true) == false);

        // Wrong token rejected with 401 across header, Bearer, query, cookie, and /api/auth/pair
        app::WebServer::HttpRequest badHdr{"POST", "/api/settings", R"({"resolution":"720p"})",
                                           {{"X-PSBox-Token", "BADTOKEN12345678"}}, "192.168.1.20"};
        CHECK(srv.handleRequest(badHdr).status == 401);
        app::WebServer::HttpRequest badBearer{"POST", "/api/settings", R"({"resolution":"720p"})",
                                              {{"Authorization", "Bearer BADTOKEN12345678"}}, "192.168.1.20"};
        CHECK(srv.handleRequest(badBearer).status == 401);
        CHECK(srv.handleRequest("POST", "/api/settings?token=BADTOKEN12345678", R"({"resolution":"720p"})").status == 401);
        app::WebServer::HttpRequest badCookie{"POST", "/api/settings", R"({"resolution":"720p"})",
                                              {{"Cookie", "psbox_token=BADTOKEN12345678"}}, "192.168.1.20"};
        CHECK(srv.handleRequest(badCookie).status == 401);
        CHECK(srv.handleRequest("POST", "/api/auth/pair", R"({"token":"BADTOKEN12345678"})").status == 401);
        CHECK(!settingsMutated);

        // Valid token accepted via X-PSBox-Token, Bearer, Cookie, query, and /api/auth/pair
        app::WebServer::HttpRequest okHdr{"POST", "/api/settings", R"({"resolution":"720p"})",
                                          {{"X-PSBox-Token", srv.sessionToken()}}, "192.168.1.21"};
        CHECK(srv.handleRequest(okHdr).status == 200);
        CHECK(settingsMutated);

        app::WebServer::HttpRequest okBearer{"POST", "/api/search", R"({"query":"halo"})",
                                             {{"Authorization", "Bearer " + srv.pairingCode()}}, "192.168.1.21"};
        CHECK(srv.handleRequest(okBearer).status == 200);
        CHECK(searchMutated);

        app::WebServer::HttpRequest okCookie{"GET", "/api/qr/gamepad.svg", "",
                                             {{"Cookie", "other=1; psbox_token=" + srv.sessionToken()}}, "192.168.1.21"};
        auto rQrSvg = srv.handleRequest(okCookie);
        CHECK(rQrSvg.status == 200);
        CHECK(rQrSvg.body.find("<svg") != std::string::npos);

        // Initial QR page load sets HttpOnly SameSite=Strict cookie
        auto rQrPage = srv.handleRequest("GET", "/?token=" + srv.sessionToken(), "");
        CHECK(rQrPage.status == 200);
        CHECK(rQrPage.extraHeaders.find("Set-Cookie: psbox_token=" + srv.sessionToken()) != std::string::npos);
        CHECK(rQrPage.extraHeaders.find("SameSite=Strict") != std::string::npos);
        CHECK(rQrPage.extraHeaders.find("HttpOnly") != std::string::npos);

        // POST /api/auth/pair with formatted pairing code succeeds and sets cookie
        auto rPair = srv.handleRequest("POST", "/api/auth/pair", "{\"token\":\"" + srv.pairingCode() + "\"}");
        CHECK(rPair.status == 200);
        CHECK(rPair.extraHeaders.find("Set-Cookie: psbox_token=") != std::string::npos);

        // Regression test: stale HttpOnly cookie from an older PSBox session must NOT shadow a newly typed PIN in body
        app::WebServer::HttpRequest staleCookiePair{
            "POST", "/api/auth/pair", "{\"token\":\"" + srv.pairingCode() + "\"}",
            {{"Cookie", "psbox_token=OLDSTALETOKEN1234"}}, "192.168.1.25"};
        auto rStalePair = srv.handleRequest(staleCookiePair);
        CHECK(rStalePair.status == 200);
        CHECK(rStalePair.extraHeaders.find("Set-Cookie: psbox_token=" + srv.sessionToken()) != std::string::npos);

        // /generative_ui?token=<valid> also sets HttpOnly SameSite=Strict cookie
        auto rGenPage = srv.handleRequest("GET", "/generative_ui?token=" + srv.sessionToken(), "");
        CHECK(rGenPage.status == 200);
        CHECK(rGenPage.extraHeaders.find("Set-Cookie: psbox_token=" + srv.sessionToken()) != std::string::npos);

        // GET /api/auth/status:
        // - stale cookie with no explicit token returns authenticated=false and clears cookie without penalizing rate limit
        // - repeated cookie-less checks never trigger 429
        // - repeated explicit wrong token guesses DO trigger 429 rate limit
        {
            app::WebServer::HttpRequest staleStatus{
                "GET", "/api/auth/status", "",
                {{"Cookie", "psbox_token=OLDSTALETOKEN1234"}}, "10.88.0.1"};
            auto rStaleSt = srv.handleRequest(staleStatus);
            CHECK(rStaleSt.status == 200);
            CHECK(rStaleSt.body.find("\"authenticated\":false") != std::string::npos);
            CHECK(rStaleSt.extraHeaders.find("Max-Age=0") != std::string::npos);

            for (int i = 0; i < 25; ++i) {
                app::WebServer::HttpRequest anonStatus{"GET", "/api/auth/status", "", {}, "10.88.0.2"};
                CHECK(srv.handleRequest(anonStatus).status == 200);
            }
            for (int i = 0; i < 20; ++i) {
                app::WebServer::HttpRequest guessStatus{"GET", "/api/auth/status?token=WRONGTOKEN123456", "", {}, "10.88.0.3"};
                CHECK(srv.handleRequest(guessStatus).status == 200);
            }
            app::WebServer::HttpRequest blockedStatus{"GET", "/api/auth/status?token=" + srv.sessionToken(), "", {}, "10.88.0.3"};
            CHECK(srv.handleRequest(blockedStatus).status == 429);
        }

        // Duplicate Host -> 400; duplicate Origin -> 403
        {
            app::WebServer::HttpRequest dupHost{
                "GET", "/api/status", "",
                {{"Host", "127.0.0.1:8080"}, {"Host", "evil.example:8080"}, {"X-PSBox-Token", srv.sessionToken()}},
                "192.168.1.21"};
            CHECK(srv.handleRequest(dupHost).status == 400);

            app::WebServer::HttpRequest dupOrigin{
                "POST", "/api/settings", "{}",
                {{"Host", "127.0.0.1:8080"}, {"Origin", "http://127.0.0.1:8080"}, {"Origin", "https://evil.example"},
                 {"X-PSBox-Token", srv.sessionToken()}},
                "192.168.1.21"};
            CHECK(srv.handleRequest(dupOrigin).status == 403);
        }

        // ta-search per-IP rate limit (10/10s -> 11th returns 429; empty q returns 400 locally without network I/O)
        {
            for (int i = 0; i < 10; ++i) {
                app::WebServer::HttpRequest taReq{
                    "GET", "/api/achievements/ta-search?q=", "",
                    {{"X-PSBox-Token", srv.sessionToken()}}, "10.77.0.1"};
                CHECK(srv.handleRequest(taReq).status == 400);
            }
            app::WebServer::HttpRequest taBlocked{
                "GET", "/api/achievements/ta-search?q=halo", "",
                {{"X-PSBox-Token", srv.sessionToken()}}, "10.77.0.1"};
            CHECK(srv.handleRequest(taBlocked).status == 429);
        }

        // 3. Strict CORS / Origin / Host validation (anti-CSRF + anti-DNS-rebinding)
        app::WebServer::HttpRequest crossOriginPost{
            "POST", "/api/settings", R"({"resolution":"720p"})",
            {{"Host", "192.168.1.50:8080"}, {"Origin", "https://evil.example"}, {"X-PSBox-Token", srv.sessionToken()}},
            "192.168.1.21"};
        CHECK(srv.handleRequest(crossOriginPost).status == 403);

        app::WebServer::HttpRequest crossOriginOptions{
            "OPTIONS", "/api/settings", "",
            {{"Host", "192.168.1.50:8080"}, {"Origin", "https://evil.example"}},
            "192.168.1.21"};
        CHECK(srv.handleRequest(crossOriginOptions).status == 403);

        app::WebServer::HttpRequest crossPortOrigin{
            "POST", "/api/settings", R"({"resolution":"720p"})",
            {{"Host", "192.168.1.50:8080"}, {"Origin", "http://192.168.1.50:3000"}, {"X-PSBox-Token", srv.sessionToken()}},
            "192.168.1.21"};
        CHECK(srv.handleRequest(crossPortOrigin).status == 403);

        app::WebServer::HttpRequest nullOrigin{
            "POST", "/api/settings", R"({"resolution":"720p"})",
            {{"Host", "192.168.1.50:8080"}, {"Origin", "null"}, {"X-PSBox-Token", srv.sessionToken()}},
            "192.168.1.21"};
        CHECK(srv.handleRequest(nullOrigin).status == 403);

        app::WebServer::HttpRequest rebindHost{
            "GET", "/api/status?token=" + srv.sessionToken(), "",
            {{"Host", "attacker.evil.com:8080"}},
            "192.168.1.21"};
        CHECK(srv.handleRequest(rebindHost).status == 403);

        app::WebServer::HttpRequest sameOriginOk{
            "POST", "/api/settings", R"({"resolution":"1080p"})",
            {{"Host", "192.168.1.50:8080"}, {"Origin", "http://192.168.1.50:8080"}, {"X-PSBox-Token", srv.sessionToken()}},
            "192.168.1.21"};
        CHECK(srv.handleRequest(sameOriginOk).status == 200);

        // SettingsManager WebUI whitelist must accept "1080p-hq".
        {
            app::Settings prev = app::SettingsManager::instance().get();
            std::string prevPath = app::SettingsManager::instance().path();
            app::Settings base;
            base.resolution = "1080p";
            app::SettingsManager::instance().adoptUser("/tmp/psbox_test_sm_hq.json", base);
            auto patch = json::parse(R"({"resolution":"1080p-hq"})");
            CHECK(patch && app::SettingsManager::instance().updateFromJson(*patch, true));
            CHECK(app::SettingsManager::instance().get().resolution == "1080p-hq");
            app::SettingsManager::instance().adoptUser(prevPath, prev);
            std::remove("/tmp/psbox_test_sm_hq.json");
        }

        // 4. Oversized body rejected with 413 Payload Too Large
        std::string hugeBody(app::WebServer::kMaxBodyBytes + 128, 'A');
        app::WebServer::HttpRequest hugeReq{"POST", "/api/settings", hugeBody,
                                            {{"X-PSBox-Token", srv.sessionToken()}}, "192.168.1.21"};
        CHECK(srv.handleRequest(hugeReq).status == 413);

        // 5. Auth failure rate limiting -> 429 Too Many Requests for abusive IP, unaffected for other IP
        for (int i = 0; i < 20; ++i) {
            app::WebServer::HttpRequest brute{"POST", "/api/settings", "{}",
                                              {{"X-PSBox-Token", "WRONG00000000000"}}, "10.99.99.5"};
            CHECK(srv.handleRequest(brute).status == 401);
        }
        app::WebServer::HttpRequest rateLimited{"POST", "/api/settings", "{}",
                                                {{"X-PSBox-Token", srv.sessionToken()}}, "10.99.99.5"};
        CHECK(srv.handleRequest(rateLimited).status == 429);
        app::WebServer::HttpRequest otherIpOk{"POST", "/api/settings", "{}",
                                              {{"X-PSBox-Token", srv.sessionToken()}}, "10.99.99.6"};
        CHECK(srv.handleRequest(otherIpOk).status == 200);

        // 6. Wire-level TCP tests: no ACAO:*, 401 unauth, 200 auth, 403 cross-origin, 413 oversized, WS auth/origin
        uint16_t boundPort = 0;
        for (uint16_t p = 18210; p <= 18229; ++p) {
            if (srv.start(p)) {
                boundPort = p;
                break;
            }
        }
        CHECK(boundPort != 0);
        if (boundPort != 0) {
            auto sendRaw = [&](const std::string& rawReq) -> std::string {
                std::string err;
                net::Socket sock = net::connectTcpSocket("127.0.0.1", boundPort, 2000, err);
                if (!sock.valid()) return {};
                net::setRecvTimeout(sock, 2000);
                net::sendNoSignal(sock, rawReq.data(), rawReq.size());
                std::string resp;
                char buf[2048];
                for (;;) {
                    ssize_t n = net::recvSocket(sock, buf, sizeof(buf), 0);
                    if (n <= 0) break;
                    resp.append(buf, static_cast<size_t>(n));
                    if (resp.find("\r\n\r\n") != std::string::npos &&
                        resp.rfind("HTTP/1.1 101 ", 0) == 0) {
                        break; // WebSocket upgraded
                    }
                }
                net::closeSocket(sock);
                return resp;
            };

            const std::string hostLine = "Host: 127.0.0.1:" + std::to_string(boundPort) + "\r\n";

            // Unauthenticated wire POST -> 401 and NO Access-Control-Allow-Origin: *
            std::string rWireUnauth = sendRaw(
                "POST /api/settings HTTP/1.1\r\n" + hostLine +
                "Content-Type: application/json\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
            CHECK(rWireUnauth.rfind("HTTP/1.1 401 Unauthorized\r\n", 0) == 0);
            CHECK(rWireUnauth.find("Access-Control-Allow-Origin") == std::string::npos);
            CHECK(rWireUnauth.find("Referrer-Policy: no-referrer\r\n") != std::string::npos);
            CHECK(rWireUnauth.find("X-Frame-Options: DENY\r\n") != std::string::npos);

            // Valid token wire POST -> 200 and NO Access-Control-Allow-Origin: *
            std::string rWireOk = sendRaw(
                "POST /api/settings HTTP/1.1\r\n" + hostLine +
                "X-PSBox-Token: " + srv.sessionToken() + "\r\n"
                "Content-Type: application/json\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
            CHECK(rWireOk.rfind("HTTP/1.1 200 OK\r\n", 0) == 0);
            CHECK(rWireOk.find("Access-Control-Allow-Origin") == std::string::npos);

            // Cross-origin wire OPTIONS -> 403
            std::string rWireCors = sendRaw(
                "OPTIONS /api/settings HTTP/1.1\r\n" + hostLine +
                "Origin: https://evil.example\r\nConnection: close\r\n\r\n");
            CHECK(rWireCors.rfind("HTTP/1.1 403 Forbidden\r\n", 0) == 0);
            CHECK(rWireCors.find("Access-Control-Allow-Origin") == std::string::npos);

            // Oversized Content-Length wire POST -> 413 Payload Too Large immediately
            std::string rWire413 = sendRaw(
                "POST /api/settings HTTP/1.1\r\n" + hostLine +
                "X-PSBox-Token: " + srv.sessionToken() + "\r\n"
                "Content-Type: application/json\r\nContent-Length: 999999\r\nConnection: close\r\n\r\n{}");
            CHECK(rWire413.rfind("HTTP/1.1 413 Payload Too Large\r\n", 0) == 0);

            // Duplicate Content-Length -> 400 Bad Request
            std::string rWireDupCl = sendRaw(
                "POST /api/settings HTTP/1.1\r\n" + hostLine +
                "X-PSBox-Token: " + srv.sessionToken() + "\r\n"
                "Content-Length: 2\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
            CHECK(rWireDupCl.rfind("HTTP/1.1 400 Bad Request\r\n", 0) == 0);

            // Transfer-Encoding: chunked -> 400 Bad Request (no request smuggling / silent truncation)
            std::string rWireChunked = sendRaw(
                "POST /api/settings HTTP/1.1\r\n" + hostLine +
                "X-PSBox-Token: " + srv.sessionToken() + "\r\n"
                "Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n2\r\n{}\r\n0\r\n\r\n");
            CHECK(rWireChunked.rfind("HTTP/1.1 400 Bad Request\r\n", 0) == 0);

            // Unauthenticated WebSocket upgrade -> 401
            std::string rWsUnauth = sendRaw(
                "GET /ws HTTP/1.1\r\n" + hostLine +
                "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n");
            CHECK(rWsUnauth.rfind("HTTP/1.1 401 Unauthorized\r\n", 0) == 0);

            // Cross-origin WebSocket upgrade (even with valid token) -> 403
            std::string rWsCross = sendRaw(
                "GET /ws?token=" + srv.sessionToken() + " HTTP/1.1\r\n" + hostLine +
                "Origin: https://evil.example\r\n"
                "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n");
            CHECK(rWsCross.rfind("HTTP/1.1 403 Forbidden\r\n", 0) == 0);

            // Authenticated same-origin WebSocket upgrade -> 101 Switching Protocols
            std::string rWsOk = sendRaw(
                "GET /ws?token=" + srv.sessionToken() + " HTTP/1.1\r\n" + hostLine +
                "Origin: http://127.0.0.1:" + std::to_string(boundPort) + "\r\n"
                "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n");
            CHECK(rWsOk.rfind("HTTP/1.1 101 Switching Protocols\r\n", 0) == 0);

            // WebSocket client cap (> kMaxWsClients -> 503 Service Unavailable)
            {
                std::vector<net::Socket> heldWs;
                const std::string wsUpgradeReq =
                    "GET /ws?token=" + srv.sessionToken() + " HTTP/1.1\r\n" + hostLine +
                    "Origin: http://127.0.0.1:" + std::to_string(boundPort) + "\r\n"
                    "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
                for (int i = 0; i < app::WebServer::kMaxWsClients; ++i) {
                    std::string err;
                    net::Socket s = net::connectTcpSocket("127.0.0.1", boundPort, 2000, err);
                    CHECK(s.valid());
                    if (s.valid()) {
                        net::setRecvTimeout(s, 2000);
                        net::sendNoSignal(s, wsUpgradeReq.data(), wsUpgradeReq.size());
                        char b[512];
                        ssize_t n = net::recvSocket(s, b, sizeof(b), 0);
                        CHECK(n > 0 && std::string(b, static_cast<size_t>(n)).rfind("HTTP/1.1 101 ", 0) == 0);
                        heldWs.push_back(s);
                    }
                }
                std::string rWsOver = sendRaw(wsUpgradeReq);
                CHECK(rWsOver.rfind("HTTP/1.1 503 Service Unavailable\r\n", 0) == 0);
                for (auto& s : heldWs) net::closeSocket(s);
                platform::sleepMs(80);
            }

            // Slowloris partial headers timeout -> 408 Request Timeout (using short test timeout)
            {
                app::WebServer slowSrv;
                slowSrv.setRequestTimeoutMs(250);
                CHECK(slowSrv.start(0)); // also verifies ephemeral port 0 discovery via getsockname
                CHECK(slowSrv.port() != 0);
                std::string err;
                net::Socket s = net::connectTcpSocket("127.0.0.1", slowSrv.port(), 2000, err);
                CHECK(s.valid());
                if (s.valid()) {
                    net::setRecvTimeout(s, 2000);
                    const char* partial = "GET /api/auth/status HTTP/1.1\r\nHost: 127.0.0.1\r\n";
                    net::sendNoSignal(s, partial, std::strlen(partial));
                    std::string resp;
                    char b[512];
                    for (;;) {
                        ssize_t n = net::recvSocket(s, b, sizeof(b), 0);
                        if (n <= 0) break;
                        resp.append(b, static_cast<size_t>(n));
                    }
                    CHECK(resp.rfind("HTTP/1.1 408 Request Timeout\r\n", 0) == 0);
                    net::closeSocket(s);
                }
                slowSrv.stop();
            }

            // HTTP concurrency cap (> kMaxHttpClients -> 503 Service Unavailable)
            {
                app::WebServer capSrv;
                capSrv.setRequestTimeoutMs(1500);
                CHECK(capSrv.start(0));
                CHECK(capSrv.port() != 0);
                std::vector<net::Socket> stalled;
                const char* partial = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n";
                for (int i = 0; i < app::WebServer::kMaxHttpClients; ++i) {
                    std::string err;
                    net::Socket s = net::connectTcpSocket("127.0.0.1", capSrv.port(), 2000, err);
                    if (s.valid()) {
                        net::sendNoSignal(s, partial, std::strlen(partial));
                        stalled.push_back(s);
                    }
                }
                CHECK(static_cast<int>(stalled.size()) == app::WebServer::kMaxHttpClients);
                platform::sleepMs(80);
                std::string err;
                net::Socket extra = net::connectTcpSocket("127.0.0.1", capSrv.port(), 2000, err);
                CHECK(extra.valid());
                if (extra.valid()) {
                    net::setRecvTimeout(extra, 2000);
                    std::string resp;
                    char b[512];
                    for (;;) {
                        ssize_t n = net::recvSocket(extra, b, sizeof(b), 0);
                        if (n <= 0) break;
                        resp.append(b, static_cast<size_t>(n));
                    }
                    CHECK(resp.rfind("HTTP/1.1 503 Service Unavailable\r\n", 0) == 0);
                    net::closeSocket(extra);
                }
                for (auto& s : stalled) net::closeSocket(s);
                capSrv.stop();
            }

            srv.stop();
        }

        // 7. Embedded WebUI pairing client invariants
        std::string html = app::webServerIndexHtml();
        CHECK(html.find("id=\"pairingModal\"") != std::string::npos);
        CHECK(html.find("submitPairingToken") != std::string::npos);
        CHECK(html.find("bootstrapSmartGlassAuth") != std::string::npos);
        CHECK(html.find("onSmartGlassAuthenticated") != std::string::npos);
        CHECK(html.find("X-PSBox-Token") != std::string::npos);
        CHECK(html.find("/api/auth/pair") != std::string::npos);

        // 8. /api/log redacts session token & Settings::webServerEnabled defaults to true and persists
        {
            const std::string logPath = platform::dataDir() + "/xcloud.log";
            std::string prevLog;
            bool hadPrev = platform::readFile(logPath, prevLog);
            platform::writeFileAtomic(logPath, "line1 token=" + srv.sessionToken() + " pin=" + srv.pairingCode() + "\n");
            app::WebServer::HttpRequest logReq{"GET", "/api/log", "", {{"X-PSBox-Token", srv.sessionToken()}}, "127.0.0.1"};
            auto logRes = srv.handleRequest(logReq);
            CHECK(logRes.status == 200);
            CHECK(logRes.body.find(srv.sessionToken()) == std::string::npos);
            CHECK(logRes.body.find(srv.pairingCode()) == std::string::npos);
            if (hadPrev) platform::writeFileAtomic(logPath, prevLog);
            else std::remove(logPath.c_str());

            app::Settings stDefault;
            CHECK(stDefault.webServerEnabled == true);
            const std::string tmpSet = platform::dataDir() + "/test_webserver_settings.json";
            stDefault.webServerEnabled = false;
            CHECK(stDefault.save(tmpSet));
            app::Settings stLoaded;
            CHECK(stLoaded.load(tmpSet));
            CHECK(stLoaded.webServerEnabled == false);
            std::remove(tmpSet.c_str());
        }

        app::setWebServerHooks({});
    }

    // 9. GFN store linking, syncing, unlinking, cancel & refresh WebUI endpoints + busy guard + HTML controls
    {
        app::WebServer srv;
        const std::string authTok = srv.sessionToken();
        std::atomic<bool> linkActive{false};
        std::atomic<bool> directCancelFlag{false};
        std::string lastAction;
        json::Value lastBody;
        std::vector<std::string> linkedStores = {"steam", "epic"};
        int syncedGamesTotal = 42;

        app::WebServerHooks hooks;
        hooks.isStreaming = []() { return false; };
        hooks.getAccounts = [&](json::Value& out) {
            json::Value gfn = json::Value::object();
            gfn.set("connected", true);
            gfn.set("needsReauth", false);
            gfn.set("displayName", "TestGfnUser");
            gfn.set("userId", "gfn-u-1");
            gfn.set("tier", "Free");
            gfn.set("maxSessionSeconds", 3600);
            gfn.set("providerName", "ABYA");

            json::Value lsArr = json::Value::array();
            for (const auto& s : linkedStores) lsArr.push(json::Value(s));
            gfn.set("linkedStores", std::move(lsArr));

            json::Value sdArr = json::Value::array();
            auto pushDetail = [&](const char* store, const char* als, const char* name, bool linked, int synced) {
                json::Value d = json::Value::object();
                d.set("store", store);
                d.set("alsPlatform", als);
                d.set("displayName", name);
                d.set("linked", linked);
                d.set("linkingSupported", true);
                d.set("syncState", linked ? "SYNC_SUCCESS" : "");
                d.set("syncedGames", synced);
                d.set("userDisplayName", linked ? "StorePlayer" : "");
                d.set("expiresIn", 0);
                sdArr.push(std::move(d));
            };
            pushDetail("steam", "STEAM", "Steam", std::find(linkedStores.begin(), linkedStores.end(), "steam") != linkedStores.end(), 30);
            pushDetail("epic", "EPIC", "Epic Games", std::find(linkedStores.begin(), linkedStores.end(), "epic") != linkedStores.end(), 12);
            pushDetail("battlenet", "BATTLENET", "Battle.net", false, 0);
            pushDetail("gaijin", "GAIJIN", "Gaijin", std::find(linkedStores.begin(), linkedStores.end(), "gaijin") != linkedStores.end(), 0);
            gfn.set("storeDetails", std::move(sdArr));
            gfn.set("syncedGamesTotal", syncedGamesTotal);
            gfn.set("linkableStoreCount", 7);

            json::Value linkObj = json::Value::object();
            linkObj.set("active", linkActive.load());
            linkObj.set("cancelling", directCancelFlag.load());
            linkObj.set("store", linkActive.load() ? "gaijin" : "");
            linkObj.set("mode", linkActive.load() ? "device_code" : "");
            linkObj.set("userCode", linkActive.load() ? "WXYZ-9876" : "");
            linkObj.set("verificationUri", linkActive.load() ? "https://geforcenow.com/connect" : "");
            linkObj.set("verificationUriComplete", linkActive.load() ? "https://geforcenow.com/connect?code=WXYZ-9876" : "");
            linkObj.set("statusText", linkActive.load() ? "Waiting" : "");
            linkObj.set("error", "");
            linkObj.set("busy", linkActive.load());
            gfn.set("storeLink", std::move(linkObj));

            out.set("gfn", std::move(gfn));
        };
        hooks.accountAction = [&](const std::string& action, const json::Value& body, std::string& err) -> bool {
            lastAction = action;
            lastBody = body;
            if (action == "gfn_store_cancel") {
                directCancelFlag.store(true);
                linkActive.store(false);
                return true;
            }
            if (linkActive.load()) {
                err = "busy";
                return false;
            }
            if (action == "gfn_store_link") {
                directCancelFlag.store(false);
                linkActive.store(true);
                return true;
            }
            if (action == "gfn_store_sync") {
                syncedGamesTotal += 1;
                return true;
            }
            if (action == "gfn_store_unlink") {
                const std::string st = body["store"].str();
                linkedStores.erase(std::remove(linkedStores.begin(), linkedStores.end(), st), linkedStores.end());
                return true;
            }
            if (action == "gfn_refresh") {
                return true;
            }
            err = "unknown action";
            return false;
        };
        app::setWebServerHooks(hooks);

        // Unauthenticated requests rejected with 401
        CHECK(srv.handleRequest("POST", "/api/accounts/gfn/stores/link", R"({"store":"gaijin"})").status == 401);
        CHECK(srv.handleRequest("POST", "/api/accounts/gfn/stores/sync", "{}").status == 401);
        CHECK(srv.handleRequest("POST", "/api/accounts/gfn/stores/unlink", R"({"store":"steam"})").status == 401);
        CHECK(srv.handleRequest("POST", "/api/accounts/gfn/stores/cancel", "{}").status == 401);
        CHECK(srv.handleRequest("POST", "/api/accounts/gfn/refresh", "{}").status == 401);

        // Cross-origin POST rejected with 403
        {
            app::WebServer::HttpRequest crossReq{
                "POST", "/api/accounts/gfn/stores/link", R"({"store":"gaijin"})",
                {{"Host", "127.0.0.1:8080"}, {"Origin", "https://evil.example"}, {"X-PSBox-Token", authTok}},
                "127.0.0.1"};
            CHECK(srv.handleRequest(crossReq).status == 403);
        }

        auto postAuthed = [&](const std::string& path, const std::string& body) {
            app::WebServer::HttpRequest req{
                "POST", path, body,
                {{"Host", "127.0.0.1:8080"}, {"Origin", "http://127.0.0.1:8080"}, {"X-PSBox-Token", authTok}},
                "127.0.0.1"};
            return srv.handleRequest(req);
        };
        auto getAuthed = [&](const std::string& path) {
            app::WebServer::HttpRequest req{
                "GET", path, "",
                {{"Host", "127.0.0.1:8080"}, {"X-PSBox-Token", authTok}},
                "127.0.0.1"};
            return srv.handleRequest(req);
        };

        // Invalid JSON -> 400
        CHECK(postAuthed("/api/accounts/gfn/stores/link", "{bad").status == 400);

        // GET /api/accounts returns GFN storeDetails, counts & storeLink
        {
            auto r = getAuthed("/api/accounts");
            CHECK(r.status == 200);
            auto j = json::parse(r.body);
            CHECK(j && (*j)["ok"].asBool());
            const auto& gfn = (*j)["gfn"];
            CHECK(gfn["linkedStores"].size() == 2);
            CHECK(gfn["storeDetails"].size() == 4);
            CHECK(gfn["syncedGamesTotal"].asInt() == 42);
            CHECK(gfn["linkableStoreCount"].asInt() == 7);
            CHECK(gfn["storeLink"]["active"].asBool() == false);
        }

        // POST /api/accounts/gfn/stores/link -> starts active link; concurrent requests return 400 {"ok":false,"error":"busy"}
        {
            auto r = postAuthed("/api/accounts/gfn/stores/link", R"({"store":"gaijin"})");
            CHECK(r.status == 200);
            CHECK(lastAction == "gfn_store_link");
            CHECK(lastBody["store"].str() == "gaijin");
            auto j = json::parse(r.body);
            CHECK(j && (*j)["gfn"]["storeLink"]["active"].asBool() == true);
            CHECK((*j)["gfn"]["storeLink"]["userCode"].str() == "WXYZ-9876");

            for (const char* busyPath : {"/api/accounts/gfn/stores/link",
                                         "/api/accounts/gfn/stores/sync",
                                         "/api/accounts/gfn/stores/unlink",
                                         "/api/accounts/gfn/refresh",
                                         "/api/accounts/gfn/signin"}) {
                auto rb = postAuthed(busyPath, R"({"store":"steam"})");
                CHECK(rb.status == 400);
                auto jb = json::parse(rb.body);
                CHECK(jb && !(*jb)["ok"].asBool() && (*jb)["error"].str() == "busy");
            }
        }

        // POST /api/accounts/gfn/stores/cancel MUST succeed even while linkActive is true
        {
            auto rc = postAuthed("/api/accounts/gfn/stores/cancel", "");
            CHECK(rc.status == 200);
            CHECK(lastAction == "gfn_store_cancel");
            CHECK(directCancelFlag.load());
            CHECK(!linkActive.load());
        }

        // Sync (targeted & empty -> all), unlink, and refresh
        {
            auto rs1 = postAuthed("/api/accounts/gfn/stores/sync", R"({"store":"steam"})");
            CHECK(rs1.status == 200);
            CHECK(lastAction == "gfn_store_sync");
            CHECK(lastBody["store"].str() == "steam");

            auto rsAll = postAuthed("/api/accounts/gfn/stores/sync", "");
            CHECK(rsAll.status == 200);
            CHECK(lastAction == "gfn_store_sync");
            CHECK(lastBody["store"].str().empty());

            auto ru = postAuthed("/api/accounts/gfn/stores/unlink", R"({"store":"epic"})");
            CHECK(ru.status == 200);
            CHECK(lastAction == "gfn_store_unlink");
            auto ju = json::parse(ru.body);
            CHECK(ju && (*ju)["gfn"]["linkedStores"].size() == 1);

            auto rr = postAuthed("/api/accounts/gfn/refresh", "{}");
            CHECK(rr.status == 200);
            CHECK(lastAction == "gfn_refresh");
        }

        // Embedded WebUI HTML contains BATTLENET, GAIJIN, and dynamic GFN store controls
        {
            std::string html = app::webServerIndexHtml();
            CHECK(html.find("value=\"BATTLENET\"") != std::string::npos);
            CHECK(html.find("value=\"GAIJIN\"") != std::string::npos);
            CHECK(html.find("id=\"acctGfnStoresSection\"") != std::string::npos);
            CHECK(html.find("id=\"acctGfnStoresList\"") != std::string::npos);
            CHECK(html.find("id=\"acctGfnStoresCount\"") != std::string::npos);
            CHECK(html.find("id=\"acctGfnSyncedTotal\"") != std::string::npos);
            CHECK(html.find("id=\"acctGfnLinkBox\"") != std::string::npos);
            CHECK(html.find("id=\"acctGfnLinkCode\"") != std::string::npos);
            CHECK(html.find("id=\"acctGfnLinkCancelBtn\"") != std::string::npos);
            CHECK(html.find("id=\"acctGfnRefreshBtn\"") != std::string::npos);
            CHECK(html.find("/api/accounts/gfn/stores/link") != std::string::npos);
            CHECK(html.find("/api/accounts/gfn/stores/sync") != std::string::npos);
            CHECK(html.find("/api/accounts/gfn/stores/unlink") != std::string::npos);
            CHECK(html.find("/api/accounts/gfn/stores/cancel") != std::string::npos);
            CHECK(html.find("/api/accounts/gfn/refresh") != std::string::npos);
        }

        app::setWebServerHooks({});
    }
}

#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

static void testWebServerLote2SecurityCompressionAndWsContinuation() {
    using namespace xc::app;

    // 1. Token oracle on GET/HEAD /?token= is rate-limited per IP
    {
        WebServer srv;
        const std::string validTok = srv.sessionToken();
        CHECK(validTok.size() == 16);

        for (int i = 0; i < 20; ++i) {
            WebServer::HttpRequest req;
            req.method = "HEAD";
            req.path = "/?token=BADTOKEN00000000";
            req.remoteIp = "10.10.0.55";
            auto res = srv.handleRequest(req);
            CHECK(res.status == 200);
            CHECK(res.extraHeaders.find("Set-Cookie:") == std::string::npos);
        }
        // 21st attempt from the same IP is blocked with 429 even if the token is valid!
        {
            WebServer::HttpRequest req;
            req.method = "HEAD";
            req.path = "/?token=" + validTok;
            req.remoteIp = "10.10.0.55";
            auto res = srv.handleRequest(req);
            CHECK(res.status == 429);
            CHECK(res.extraHeaders.find("Set-Cookie:") == std::string::npos);
        }
        // A different IP with the valid token succeeds and gets Set-Cookie
        {
            WebServer::HttpRequest req;
            req.method = "GET";
            req.path = "/?token=" + validTok;
            req.remoteIp = "10.10.0.56";
            auto res = srv.handleRequest(req);
            CHECK(res.status == 200);
            CHECK(res.extraHeaders.find("Set-Cookie: psbox_token=") != std::string::npos);
        }
    }

    // 2. HTML gzip compression, ETag + 304 Not Modified, and CSP headers
    {
        WebServer srv;
        const std::string rawHtml = webServerIndexHtml();

        // Plain GET /
        WebServer::HttpRequest plainReq;
        plainReq.method = "GET";
        plainReq.path = "/";
        plainReq.remoteIp = "10.10.0.60";
        auto plainRes = srv.handleRequest(plainReq);
        CHECK(plainRes.status == 200);
        CHECK(plainRes.body == rawHtml);
        CHECK(plainRes.extraHeaders.find("Content-Security-Policy:") != std::string::npos);
        CHECK(plainRes.extraHeaders.find("Vary: Accept-Encoding") != std::string::npos);
        const size_t etagPos = plainRes.extraHeaders.find("ETag: ");
        CHECK(etagPos != std::string::npos);
        const size_t etagEnd = plainRes.extraHeaders.find("\r\n", etagPos);
        const std::string etag = plainRes.extraHeaders.substr(etagPos + 6, etagEnd - (etagPos + 6));
        CHECK(etag.size() >= 12 && etag.rfind("W/\"", 0) == 0 && etag.back() == '"');

        // Conditional GET / with matching If-None-Match -> 304 Not Modified
        WebServer::HttpRequest condReq = plainReq;
        condReq.headers.emplace_back("If-None-Match", etag);
        auto condRes = srv.handleRequest(condReq);
        CHECK(condRes.status == 304);
        CHECK(condRes.body.empty());

        // GET /?token=BAD with matching If-None-Match must NOT return 304 and must send Cache-Control: no-store
        WebServer::HttpRequest tokCondReq = condReq;
        tokCondReq.path = "/?token=BADTOKEN00000000";
        auto tokCondRes = srv.handleRequest(tokCondReq);
        CHECK(tokCondRes.status == 200);
        CHECK(tokCondRes.extraHeaders.find("Cache-Control: no-store") != std::string::npos);

        // GET / with Accept-Encoding: gzip;q=0.0 MUST NOT compress
        WebServer::HttpRequest noGzReq = plainReq;
        noGzReq.headers.emplace_back("Accept-Encoding", "gzip;q=0.0, identity");
        auto noGzRes = srv.handleRequest(noGzReq);
        CHECK(noGzRes.status == 200);
        CHECK(noGzRes.extraHeaders.find("Content-Encoding: gzip") == std::string::npos);
        CHECK(noGzRes.body == rawHtml);

        // GET / with Accept-Encoding: x-gzip;q=0.5 MUST compress
        WebServer::HttpRequest xGzReq = plainReq;
        xGzReq.headers.emplace_back("Accept-Encoding", "x-gzip; q=0.5");
        auto xGzRes = srv.handleRequest(xGzReq);
        CHECK(xGzRes.status == 200);
        CHECK(xGzRes.extraHeaders.find("Content-Encoding: gzip") != std::string::npos);

        // GET / with Accept-Encoding: gzip -> valid gzipped body decompressing byte-for-byte to rawHtml
        WebServer::HttpRequest gzReq = plainReq;
        gzReq.headers.emplace_back("Accept-Encoding", "gzip, deflate");
        auto gzRes = srv.handleRequest(gzReq);
        CHECK(gzRes.status == 200);
        CHECK(gzRes.extraHeaders.find("Content-Encoding: gzip") != std::string::npos);
        CHECK(gzRes.body.size() > 18 && gzRes.body.size() < rawHtml.size() / 2);
        CHECK(static_cast<unsigned char>(gzRes.body[0]) == 0x1fu);
        CHECK(static_cast<unsigned char>(gzRes.body[1]) == 0x8bu);
        CHECK(static_cast<unsigned char>(gzRes.body[2]) == 0x08u);
        std::string inflated(rawHtml.size(), '\0');
        const int dec = stbi_zlib_decode_noheader_buffer(
            inflated.data(), static_cast<int>(inflated.size()),
            gzRes.body.data() + 10, static_cast<int>(gzRes.body.size() - 18));
        CHECK(dec == static_cast<int>(rawHtml.size()));
        CHECK(inflated == rawHtml);
    }

    // 3. Expensive routes rate-limiting (/api/log, /api/qr/gamepad.svg, /api/report-issue) + title redaction
    {
        WebServer srv;
        WebServerHooks hooks;
        hooks.getPrivateWords = []() -> std::vector<std::string> { return {"SecretGamerTag99"}; };
        setWebServerHooks(hooks);
        const std::string authQ = "?token=" + srv.sessionToken();
        {
            WebServer::HttpRequest rep;
            rep.method = "POST";
            rep.path = "/api/report-issue" + authQ;
            rep.remoteIp = "10.10.0.69";
            rep.body = R"({"title":"Crash for SecretGamerTag99","what":"Happened to SecretGamerTag99"})";
            auto res = srv.handleRequest(rep);
            CHECK(res.status == 200);
            CHECK(res.body.find("SecretGamerTag99") == std::string::npos);
        }
        setWebServerHooks({});

        int log429 = 0;
        for (int i = 0; i < 12; ++i) {
            WebServer::HttpRequest req;
            req.method = "GET";
            req.path = "/api/log" + authQ;
            req.remoteIp = "10.10.0.70";
            if (srv.handleRequest(req).status == 429) ++log429;
        }
        CHECK(log429 >= 1);

        int qr429 = 0;
        for (int i = 0; i < 22; ++i) {
            WebServer::HttpRequest req;
            req.method = "GET";
            req.path = "/api/qr/gamepad.svg" + authQ;
            req.remoteIp = "10.10.0.71";
            if (srv.handleRequest(req).status == 429) ++qr429;
        }
        CHECK(qr429 >= 1);
    }

    // 4. Token rotation invalidates prior token + offline server never fabricates dead :8080 QR URL
    {
        WebServer srv;
        const std::string oldTok = srv.sessionToken();
        CHECK(srv.isValidToken(oldTok));
        CHECK(srv.rotateSessionToken());
        const std::string newTok = srv.sessionToken();
        CHECK(newTok.size() == 16 && newTok != oldTok);
        CHECK(!srv.isValidToken(oldTok));
        CHECK(srv.isValidToken(newTok));

        auto savedGlobal = std::move(g_webServer);
        g_webServer.reset();
        CHECK(!isWebServerRunning());
        CHECK(webServerUrl().empty());
        CHECK(webServerQrUrl().empty());
        CHECK(ui::WebControlCard::resolveUrl("", "").empty());
        CHECK(startWebServer(0));
        const std::string tok1 = webServerToken();
        CHECK(isWebServerRunning());
        CHECK(!webServerUrl().empty());
        CHECK(!ui::WebControlCard::resolveUrl("", "").empty());
        stopWebServer();
        CHECK(!isWebServerRunning());
        CHECK(webServerUrl().empty());
        CHECK(ui::WebControlCard::resolveUrl("", "").empty());
        CHECK(startWebServer(0));
        const std::string tok2 = webServerToken();
        CHECK(tok2.size() == 16 && tok2 != tok1);
        stopWebServer();
        g_webServer = std::move(savedGlobal);
    }

    // 5. Per-IP concurrent HTTP connection cap over real loopback socket
    {
        WebServer ipCapSrv;
        ipCapSrv.setRequestTimeoutMs(1500);
        ipCapSrv.setEnforcePerIpOnLoopback(true);
        CHECK(ipCapSrv.start(0));
        std::vector<net::Socket> held;
        const char* partial = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n";
        for (int i = 0; i < WebServer::kMaxHttpClientsPerIp; ++i) {
            std::string err;
            net::Socket s = net::connectTcpSocket("127.0.0.1", ipCapSrv.port(), 2000, err);
            CHECK(s.valid());
            if (s.valid()) {
                net::sendNoSignal(s, partial, std::strlen(partial));
                held.push_back(s);
            }
        }
        platform::sleepMs(80);
        std::string err;
        net::Socket over = net::connectTcpSocket("127.0.0.1", ipCapSrv.port(), 2000, err);
        CHECK(over.valid());
        if (over.valid()) {
            net::setRecvTimeout(over, 2000);
            std::string resp;
            char b[512];
            for (;;) {
                ssize_t n = net::recvSocket(over, b, sizeof(b), 0);
                if (n <= 0) break;
                resp.append(b, static_cast<size_t>(n));
            }
            CHECK(resp.rfind("HTTP/1.1 429 Too Many Requests\r\n", 0) == 0);
            net::closeSocket(over);
        }
        for (auto& s : held) net::closeSocket(s);
        ipCapSrv.stop();
    }

    // 6. WebSocket RFC 6455 FrameAssembler (fragmented Text/Binary + Continuation + interleaved Ping + errors)
    {
        ws::FrameAssembler asmblr;
        ws::Frame out;

        // Fragment 1 (fin=false, Text)
        ws::Frame f1{false, ws::Opcode::Text, {'h', 'e', 'l'}};
        CHECK(asmblr.push(std::move(f1), out) == ws::FrameAssembler::Result::NeedMore);

        // Interleaved Ping mid-message (must be emitted immediately without disturbing fragment buffer)
        ws::Frame ping{true, ws::Opcode::Ping, {'p', 'i', 'n', 'g'}};
        CHECK(asmblr.push(std::move(ping), out) == ws::FrameAssembler::Result::Ready);
        CHECK(out.opcode == ws::Opcode::Ping);
        CHECK(out.payload == std::vector<uint8_t>({'p', 'i', 'n', 'g'}));

        // Fragment 2 (fin=false, Continuation)
        ws::Frame f2{false, ws::Opcode::Continuation, {'l', 'o', ' '}};
        CHECK(asmblr.push(std::move(f2), out) == ws::FrameAssembler::Result::NeedMore);

        // Fragment 3 (fin=true, Continuation) -> complete Text message
        ws::Frame f3{true, ws::Opcode::Continuation, {'w', 'o', 'r', 'l', 'd'}};
        CHECK(asmblr.push(std::move(f3), out) == ws::FrameAssembler::Result::Ready);
        CHECK(out.fin);
        CHECK(out.opcode == ws::Opcode::Text);
        CHECK(std::string(out.payload.begin(), out.payload.end()) == "hello world");

        // Error cases: stray continuation, fragmented control frame, overlapping data frame, oversized message
        ws::Frame stray{true, ws::Opcode::Continuation, {'x'}};
        CHECK(asmblr.push(std::move(stray), out) == ws::FrameAssembler::Result::ProtocolError);

        ws::Frame badPing{false, ws::Opcode::Ping, {'x'}};
        CHECK(asmblr.push(std::move(badPing), out) == ws::FrameAssembler::Result::ProtocolError);

        ws::Frame startDup{false, ws::Opcode::Binary, {1, 2}};
        CHECK(asmblr.push(std::move(startDup), out) == ws::FrameAssembler::Result::NeedMore);
        ws::Frame overlap{true, ws::Opcode::Text, {'a'}};
        CHECK(asmblr.push(std::move(overlap), out) == ws::FrameAssembler::Result::ProtocolError);

        ws::Frame big1{false, ws::Opcode::Binary, std::vector<uint8_t>(40000, 0xAB)};
        CHECK(asmblr.push(std::move(big1), out) == ws::FrameAssembler::Result::NeedMore);
        ws::Frame big2{true, ws::Opcode::Continuation, std::vector<uint8_t>(40000, 0xCD)};
        CHECK(asmblr.push(std::move(big2), out) == ws::FrameAssembler::Result::MessageTooBig);
    }

    // 6b. End-to-end wire-level fragmented WebSocket delivery over real TCP loopback
    {
        std::atomic<bool> gotInject{false};
        std::atomic<bool> gotBtnA{false};
        std::atomic<int> gotSlot{-1};
        WebServerHooks hooks;
        hooks.injectGamepad = [&](int slot, const input::ControllerState& st) {
            gotSlot.store(slot);
            if (st.btnA && st.leftStickX > 0.4f) gotBtnA.store(true);
            gotInject.store(true);
        };
        setWebServerHooks(hooks);

        WebServer wsSrv;
        CHECK(wsSrv.start(0));
        std::string err;
        net::Socket sock = net::connectTcpSocket("127.0.0.1", wsSrv.port(), 2000, err);
        CHECK(sock.valid());
        if (sock.valid()) {
            net::setRecvTimeout(sock, 2000);
            const std::string req =
                "GET /ws?token=" + wsSrv.sessionToken() + " HTTP/1.1\r\n"
                "Host: 127.0.0.1:" + std::to_string(wsSrv.port()) + "\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                "Sec-WebSocket-Version: 13\r\n\r\n";
            CHECK(net::sendNoSignal(sock, req.data(), req.size()) == static_cast<ssize_t>(req.size()));

            std::string hs;
            char hb[512];
            while (hs.find("\r\n\r\n") == std::string::npos) {
                ssize_t n = net::recvSocket(sock, hb, sizeof(hb), 0);
                if (n <= 0) break;
                hs.append(hb, static_cast<size_t>(n));
            }
            CHECK(hs.rfind("HTTP/1.1 101 ", 0) == 0);

            auto makeMaskedClientFrame = [](bool fin, ws::Opcode op, std::string_view payload) {
                std::vector<uint8_t> f;
                f.push_back(static_cast<uint8_t>((fin ? 0x80u : 0x00u) | (static_cast<uint8_t>(op) & 0x0Fu)));
                f.push_back(static_cast<uint8_t>(0x80u | (payload.size() & 0x7Fu)));
                const uint8_t mask[4] = {0x37, 0xFA, 0x21, 0x3D};
                f.insert(f.end(), mask, mask + 4);
                for (size_t i = 0; i < payload.size(); ++i) {
                    f.push_back(static_cast<uint8_t>(payload[i]) ^ mask[i % 4]);
                }
                return f;
            };

            auto frag1 = makeMaskedClientFrame(false, ws::Opcode::Text, R"({"player":2,"btn)");
            auto pingF = makeMaskedClientFrame(true, ws::Opcode::Ping, "hi");
            auto frag2 = makeMaskedClientFrame(false, ws::Opcode::Continuation, R"(A":true,)");
            auto frag3 = makeMaskedClientFrame(true, ws::Opcode::Continuation, R"("lx":0.75})");

            std::vector<uint8_t> wire;
            wire.insert(wire.end(), frag1.begin(), frag1.end());
            wire.insert(wire.end(), pingF.begin(), pingF.end());
            wire.insert(wire.end(), frag2.begin(), frag2.end());
            wire.insert(wire.end(), frag3.begin(), frag3.end());
            CHECK(net::sendNoSignal(sock, wire.data(), wire.size()) == static_cast<ssize_t>(wire.size()));

            // Expect interleaved Pong("hi")
            uint8_t rbuf[64];
            ssize_t rn = net::recvSocket(sock, rbuf, sizeof(rbuf), 0);
            CHECK(rn > 0);
            ws::Frame pong;
            size_t cons = 0;
            CHECK(rn > 0 && ws::parseFrame(rbuf, static_cast<size_t>(rn), pong, cons));
            CHECK(pong.opcode == ws::Opcode::Pong);
            CHECK(std::string(pong.payload.begin(), pong.payload.end()) == "hi");

            for (int wait = 0; wait < 20 && !gotInject.load(); ++wait) platform::sleepMs(20);
            CHECK(gotInject.load());
            CHECK(gotSlot.load() == 1);
            CHECK(gotBtnA.load());

            // Now send an illegal stray Continuation frame -> server must reply with Close(1002)
            auto stray = makeMaskedClientFrame(true, ws::Opcode::Continuation, "bad");
            CHECK(net::sendNoSignal(sock, stray.data(), stray.size()) == static_cast<ssize_t>(stray.size()));
            rn = net::recvSocket(sock, rbuf, sizeof(rbuf), 0);
            ws::Frame closeF;
            cons = 0;
            CHECK(rn > 0 && ws::parseFrame(rbuf, static_cast<size_t>(rn), closeF, cons));
            CHECK(closeF.opcode == ws::Opcode::Close);
            CHECK(closeF.payload.size() >= 2 &&
                  ((static_cast<uint16_t>(closeF.payload[0]) << 8) | closeF.payload[1]) == 1002);

            net::closeSocket(sock);
        }
        wsSrv.stop();
        setWebServerHooks({});
    }

    // 7. Embedded SmartGlass WebUI security & i18n invariants
    {
        const std::string html = webServerIndexHtml();
        CHECK(html.find("value=\"pt-BR\"") != std::string::npos);
        CHECK(html.find("value=\"ko\"") != std::string::npos);
        CHECK(html.find("<option value=\"pt\">") == std::string::npos);
        CHECK(html.find("function safeExternalUrl(") != std::string::npos);
        CHECK(html.find("function normalizeUiLanguage(") != std::string::npos);
        CHECK(html.find("function confirmAccountSignOut(") != std::string::npos);
        CHECK(html.find("function onGfnProviderSelectChange(") != std::string::npos);
        CHECK(html.find("localStorage.setItem(PSBOX_TOKEN_KEY") == std::string::npos);
    }
}

void runWebUiTests() {
    testWebStreamingAndGamepad();
    testWebSettingsAndStreamMenu();
    testWebSocketRFC6455();
    testPlayerSwitchAndUnresolvedTiles();
    testWebReportAndGamepadLayout();
    testCompanionTelemetryAndActions();
    testAchievementsFpsChartAndSessionActions();
    testWebServerSecurityAndHardening();
    testWebServerLote2SecurityCompressionAndWsContinuation();
}
