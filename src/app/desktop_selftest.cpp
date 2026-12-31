// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// 'psbox --selftest <dir>' (desktop_selftest.h): the desktop app's own
// parts, each through the same calls the app makes, checked and saved as
// screenshots read back from the renderer. No account, no network: the data
// folder is <dir> unless XCLOUD_DATA_DIR says otherwise.
#include <cstdint>
#include "ui/strings.h"
#include "app/desktop_selftest.h"

#include "app/app_core.h"
#include "app/app_state.h"
#include "app/shell.h"
#include "app/stream_player.h"
#include "app/stream_screen.h"
#include "stream/gfn_input.h"
#include "xcloud/gssv.h"
#include "display/display.h"
#include "display/display_sdl.h"
#include "input/controller.h"
#include "input/input_ext.h"
#include "input/pad_map.h"
#include "loft/loft_screen.h"
#include "media/audio_in.h"
#include "media/audio_out.h"
#include "media/h264_loop_player.h"
#include "platform/platform.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "ui/image_cache.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "ui/stream_keyboard.h"
#include "ui/stream_menu.h"
#include "util/log.h"

#include <SDL3/SDL.h>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <filesystem>
#include <vector>

namespace xc::app {

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("selftest: %-52s %s\n", what, ok ? "ok" : "FAILED");
    std::fflush(stdout);
    if (!ok) {
        ++g_failures;
        XC_LOGE("self-test failed: %s", what);
    }
}

struct Shot {
    std::vector<uint8_t> rgb;
    int w = 0, h = 0;
    const uint8_t* at(int x, int y) const { return &rgb[(static_cast<size_t>(y) * w + x) * 3]; }
};

// What the window shows now, read back and saved as <dir>/<name>.
bool screenshot(const std::string& dir, const char* name, Shot& shot) {
    display::pump();
    if (!display::readBackRgb(shot.rgb, shot.w, shot.h)) return false;
    std::string path = dir + "/" + name;
    return stbi_write_png(path.c_str(), shot.w, shot.h, 3, shot.rgb.data(), shot.w * 3) != 0;
}

// Not one flat colour (a blank or failed read back).
bool varied(const Shot& s) {
    if (s.rgb.empty()) return false;
    const uint8_t* first = s.rgb.data();
    size_t differing = 0;
    for (size_t i = 0; i + 2 < s.rgb.size(); i += 3 * 97)
        if (std::abs(s.rgb[i] - first[0]) + std::abs(s.rgb[i + 1] - first[1]) + std::abs(s.rgb[i + 2] - first[2]) > 24)
            ++differing;
    return differing > 100;
}

void drawCanvas(const ui::Canvas& c) {
    std::lock_guard<std::recursive_mutex> lock(display::frameMutex());
    display::drawRgba(c.data());
    display::present();
}

// SMPTE-like bars: white, yellow, cyan, green, magenta, red, blue, black.
constexpr uint8_t kBars[8][3] = {{235, 235, 235}, {235, 235, 16}, {16, 235, 235}, {16, 235, 16},
                                 {235, 16, 235},  {235, 16, 16},  {16, 16, 235},  {16, 16, 16}};

struct Yuv {
    int w = static_cast<int>(display::kWidth), h = static_cast<int>(display::kHeight);
    std::vector<uint8_t> y, u, v;
};

// The bars as a BT.709 limited-range 4:2:0 frame (what the decoder hands over).
Yuv colourBars() {
    Yuv f;
    f.y.resize(static_cast<size_t>(f.w) * f.h);
    f.u.resize(static_cast<size_t>(f.w / 2) * (f.h / 2));
    f.v.resize(f.u.size());
    uint8_t ys[8], us[8], vs[8];
    for (int b = 0; b < 8; ++b) {
        // The limited-range RGB above back to 0..1, then BT.709.
        double r = (kBars[b][0] - 16) / 219.0, g = (kBars[b][1] - 16) / 219.0, bl = (kBars[b][2] - 16) / 219.0;
        double yf = 0.2126 * r + 0.7152 * g + 0.0722 * bl;
        ys[b] = static_cast<uint8_t>(16 + 219 * yf + 0.5);
        us[b] = static_cast<uint8_t>(128 + 224 * (bl - yf) / 1.8556 + 0.5);
        vs[b] = static_cast<uint8_t>(128 + 224 * (r - yf) / 1.5748 + 0.5);
    }
    for (int yy = 0; yy < f.h; ++yy)
        for (int x = 0; x < f.w; ++x) f.y[static_cast<size_t>(yy) * f.w + x] = ys[x * 8 / f.w];
    for (int yy = 0; yy < f.h / 2; ++yy)
        for (int x = 0; x < f.w / 2; ++x) {
            f.u[static_cast<size_t>(yy) * (f.w / 2) + x] = us[x * 16 / f.w];
            f.v[static_cast<size_t>(yy) * (f.w / 2) + x] = vs[x * 16 / f.w];
        }
    return f;
}

void drawVideo(const Yuv& f) {
    std::lock_guard<std::recursive_mutex> lock(display::frameMutex());
    display::drawYuv420(f.y.data(), f.u.data(), f.v.data(), f.w, f.w / 2, f.w / 2, f.w, f.h, false);
    display::present();
}

// The bar's colour, full range (what the screen shows of the limited-range bars).
bool barMatches(const Shot& s, int bar, int y, int minLogicalX = 0) {
    const int left = std::max(bar * s.w / 8, minLogicalX * s.w / static_cast<int>(display::kWidth));
    const int right = (bar + 1) * s.w / 8;
    if (left >= right) return false;
    const int x = left + (right - left) / 2;
    const uint8_t* p = s.at(x, y * s.h / static_cast<int>(display::kHeight));
    for (int c = 0; c < 3; ++c) {
        int want = std::clamp((kBars[bar][c] - 16) * 255 / 219, 0, 255);
        if (std::abs(p[c] - want) > 24) return false;
    }
    return true;
}

}  // namespace

int desktopSelftest(const std::string& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (!std::getenv("XCLOUD_DATA_DIR")) SDL_setenv_unsafe("XCLOUD_DATA_DIR", dir.c_str(), 1);
    platform::init();
    log::setFile((dir + "/selftest.log").c_str());
    XC_LOGI("=== psbox self-test ===");

    // SDL and the window, as the app brings them up.
    shell::beforeSettings();
    Settings windowed;
    windowed.desktopFullscreen = false;  // a window of a known size (unless --fullscreen)
    shell::beforeDisplay(windowed);
    bool display = display::init(true);
    check(display, "window and renderer");
    if (!display) return 1;
    std::printf("selftest: SDL video driver %s, renderer %s\n", SDL_GetCurrentVideoDriver(), display::sdlRendererName());

    // Input: the window's hooks, the pads plugged in (none on a test machine).
    check(shell::afterDisplay(true), "input hooks on the window");
    input::init();
    shell::pumpEvents();
    int pads = 0;
    SDL_free(SDL_GetGamepads(&pads));
    input::PadCaps pc = input::padCaps(0);
    std::printf("selftest: %d gamepad(s); slot 0 kind %d\n", pads, static_cast<int>(pc.kind));
    check(pads > 0 || pc.kind == input::PadKind::None, "no gamepad -> slot 0 empty");
    input::kbmSetCaptured(true);
    input::kbmSetCaptured(false);

    // The screens, with this machine's capabilities.
    ui::Fonts fonts;
    check(fonts.load(platform::assetDir() + "/fonts"), "fonts (assets beside the executable)");
    ui::ImageCache images([] {}, 16u << 20);
    media::registerOnboardingH264VideoFactory();
    ui::AppUi ui(fonts, images);
    ui.setLoftProfilePath(dir + "/loft_profile.json");
    const ui::UiCaps caps = uiCaps();
    ui.setCaps(caps);
    ui::SettingsChoice settings;
    if (const char* code = std::getenv("PSBOX_SELFTEST_LANGUAGE")) {
        const auto language = ui::languageFromCode(code);
        settings.language = static_cast<int>(language);
        ui::setLanguage(language);
    }
    ui.setSettings(settings);
    ui.setUpdateState(XC_APP_VERSION, {}, false);
    const display::DisplayCaps dc = display::caps();
    check(!caps.console && caps.openUrl && caps.selfUpdate == shell::canSelfUpdate() && !caps.highRefresh &&
              caps.upscalers == dc.upscalers && caps.sharpen == dc.sharpen && caps.deband == dc.deband,
          "desktop capabilities");
    ui::Canvas canvas(static_cast<int>(display::kWidth), static_cast<int>(display::kHeight));

    Shot shot;
    // A focused, offline smoke test for the multi-provider flow. No account
    // files are read, and the sample activation code cannot sign anyone in.
    if (std::getenv("PSBOX_SELFTEST_ACCOUNTS")) {
        auto capture = [&](const char* name) {
            ui.render(canvas, platform::nowMs());
            drawCanvas(canvas);
            check(screenshot(dir, name, shot) && varied(shot), name);
        };
        ui.showOnboarding();
        capture("accounts-start-xbox.png");
        {
            ui::NavInput right;
            right.right = true;
            right.nowMs = platform::nowMs();
            ui.handle(right);
            // Step transition to settled GFN state for crisp screenshot
            for (int k = 0; k < 20; ++k) ui.render(canvas, platform::nowMs() + k * 40);
            capture("accounts-start-gfn.png");
        }
        ui.showSignInProvider(provider::ProviderKind::XboxCloud, "PSBX-9876",
                              "https://www.microsoft.com/link");
        capture("accounts-xbox-login.png");
        ui.showSignInProvider(provider::ProviderKind::GeForceNow, "TEST-1234",
                              "https://www.nvidia.com/link?user_code=TEST-1234");
        capture("accounts-gfn-login.png");
        ui::AccountUiStatus status;
        status.psboxDisplayName = "Jogador PSBox";
        status.psboxUserId = "psbox-0123456789ab";
        for (int mask = 1; mask <= 3; ++mask) {
            status.xboxConnected = (mask & 1) != 0;
            status.gfnConnected = (mask & 2) != 0;
            status.xboxGamertag = status.xboxConnected ? "PlayerXbox" : "";
            status.xboxSubscription = status.xboxConnected ? "Ultimate" : "";
            status.gfnDisplayName = status.gfnConnected ? "PlayerGFN" : "";
            status.gfnTier = status.gfnConnected ? "Free" : "";
            status.gfnMaxSessionSeconds = 3600;
            if (status.gfnConnected) {
                status.gfnLinkableStoreCount = 7;
                status.gfnSyncedGamesTotal = 304;
                status.gfnLinkedStores = {"steam", "epic", "ubisoft", "xbox", "gog"};
                status.gfnLinkedStoreDetails = {
                    {"steam", "STEAM", "Steam", true, true, "PlayerSteam", "7656119", "SYNC_SUCCESS", 210, "", 0, true},
                    {"epic", "EPIC", "Epic Games", true, true, "PlayerEpic", "epic1", "", 0, "", 0, false},
                    {"ubisoft", "UPLAY", "Ubisoft", true, true, "PlayerUbi", "ubi1", "SYNC_SUCCESS", 22, "", 0, true},
                    {"xbox", "XBOX", "Xbox", true, true, "PlayerXbox", "xuid1", "SYNC_SUCCESS", 18, "", 0, true},
                    {"ea", "EA_APP", "EA", false, false, "", "", "", 0, "", 0, false},
                    {"gog", "GOG", "GOG", true, true, "PlayerGOG", "gog1", "SYNC_SUCCESS", 0, "", 0, true},
                    {"battlenet", "BATTLENET", "Battle.net", false, true, "", "", "", 0, "", 0, true},
                    {"gaijin", "GAIJIN", "Gaijin", false, true, "", "", "", 0, "", 0, true},
                };
            }
            ui.setAccountStatus(status);
            ui.showAccountCenter();
            capture(mask == 1 ? "accounts-xbox.png" : mask == 2 ? "accounts-gfn.png" : "accounts-both.png");
        }
        {
            ui::NavInput r1, down, accept;
            r1.r1 = true; down.down = true; accept.accept = true;
            r1.nowMs = platform::nowMs(); ui.handle(r1);
            for (int k = 0; k < 3; ++k) { down.nowMs = platform::nowMs(); ui.handle(down); }
            accept.nowMs = platform::nowMs(); ui.handle(accept);
            capture("accounts-gfn-stores.png");
            ui::NavInput back;
            back.back = true;
            back.nowMs = platform::nowMs();
            ui.handle(back);
        }
        {
            ui.showHome();
            ui::NavInput opts;
            opts.options = true;
            opts.nowMs = platform::nowMs();
            ui.handle(opts);
            capture("accounts-settings.png");
        }
        // Wave 2 screenshots: 2-level Home (Xbox / GFN / disconnected), contextual GFN Search, GFN Details with multi-store selector
        {
            ui::GameTile xbTile;
            xbTile.provider = provider::ProviderKind::XboxCloud;
            xbTile.productId = "9NBLGGH4TEST";
            xbTile.titleId = "HALOINFINITE";
            xbTile.name = "Halo Infinite";
            xbTile.publisher = "Xbox Game Studios";
            xbTile.description = "The legendary Halo series returns with the most expansive Master Chief campaign yet.";
            xbTile.categories = {"Shooter", "Action"};
            xbTile.playable = true;
            xbTile.plan = 3;  // Ultimate

            ui::GameTile gfnTile;
            gfnTile.provider = provider::ProviderKind::GeForceNow;
            gfnTile.productId = "gfn:100013311";
            gfnTile.providerGameId = "100013311";
            gfnTile.titleId = "100013311";
            gfnTile.name = "The Forest";
            gfnTile.publisher = "Endnight Games";
            gfnTile.description = "As the lone survivor of a passenger jet crash, you find yourself in a mysterious forest.";
            gfnTile.categories = {"Survival", "Horror"};
            gfnTile.storePlatform = "STEAM";
            gfnTile.playable = true;
            gfnTile.purchasable = false;
            gfnTile.mouseKeyboard = true;
            gfnTile.storeVariants = {
                {"100013311", "STEAM", true, false},
                {"100013312", "EPIC", false, false},
                {"100013313", "GOG", false, false},
            };

            ui::GameTile gfnF2p;
            gfnF2p.provider = provider::ProviderKind::GeForceNow;
            gfnF2p.productId = "gfn:100010001";
            gfnF2p.titleId = "100010001";
            gfnF2p.name = "Fortnite";
            gfnF2p.publisher = "Epic Games";
            gfnF2p.categories = {"Shooter", "Battle Royale"};
            gfnF2p.storePlatform = "EPIC";
            gfnF2p.freeToPlay = true;
            gfnF2p.freeInStore = true;
            gfnF2p.playable = true;
            gfnF2p.purchasable = false;

            ui.setPlaytime(36000, 54000, false);
            ui.setRows({{"Destaques Xbox", {xbTile}, true, false}, {"GeForce NOW", {gfnTile, gfnF2p}, false, false}});
            ui.setSearchPools({xbTile, gfnTile, gfnF2p}, {xbTile, gfnTile, gfnF2p});

            status.xboxConnected = true;
            status.gfnConnected = true;
            status.xboxGamertag = "PlayerXbox";
            status.xboxSubscription = "Ultimate";
            status.gfnDisplayName = "PlayerGFN";
            status.gfnTier = "Free";
            status.gfnMaxSessionSeconds = 3600;
            ui.setAccountStatus(status);
            ui.setMasterTab(ui::MasterTab::Xbox);
            ui.showTab(ui::Tab::GamePass);
            ui.showHome();
            capture("accounts-home-xbox.png");

            ui.setMasterTab(ui::MasterTab::GeForceNow);
            ui.showHome();
            capture("accounts-home-gfn.png");

            // Contextual GFN Search
            {
                ui::NavInput tri;
                tri.triangle = true;
                tri.nowMs = platform::nowMs();
                ui.handle(tri);
                capture("accounts-search-gfn.png");
                ui::NavInput back;
                back.back = true;
                back.nowMs = platform::nowMs();
                ui.handle(back);
            }

            // GFN Details with multi-store variant selector (< STEAM >)
            {
                ui::NavInput accept;
                accept.accept = true;
                accept.nowMs = platform::nowMs();
                ui.handle(accept);
                capture("accounts-details-gfn.png");
                ui.showHome();
            }

            // Disconnected Master Tab prompt (switch to GFN while GFN is disconnected)
            status.gfnConnected = false;
            ui.setAccountStatus(status);
            ui.setMasterTab(ui::MasterTab::GeForceNow);
            ui.showHome();
            capture("accounts-home-disconnected.png");
        }
        ui::GameTile game;
        game.provider = provider::ProviderKind::GeForceNow;
        game.name = "The Forest";
        ui.showLaunching(game, ui::tr(ui::Str::GettingReady));
        ui.setLaunchQueueStatus(ui::trf(ui::Str::GfnQueueWaiting, std::string("141")));
        capture("accounts-gfn-queue.png");
        input::shutdown();
        display::shutdown();
        log::setFile(nullptr);
        return g_failures ? 1 : 0;
    }
    ui.showSignIn("PSBX-TEST", "https://www.microsoft.com/link");
    ui.render(canvas, platform::nowMs());
    drawCanvas(canvas);
    check(screenshot(dir, "1-signin.png", shot) && varied(shot), "sign-in screen (1-signin.png)");

    ui.showHome();
    ui::NavInput nav;
    nav.options = true;
    nav.nowMs = platform::nowMs();
    ui.handle(nav);
    check(ui.screen() == ui::Screen::Settings, "Settings opens from the home screen");
    auto rows = ui::visibleSettingsRows(caps);
    bool hidden = std::none_of(rows.begin(), rows.end(), [&](const ui::SettingsRowPos& r) {
        return (r.row == 6 && !caps.lightBar) || (r.row == 9 && !caps.highRefresh) ||
               (r.row == 4 && !caps.triggerRumble && !caps.adaptiveTriggers) ||
               (r.row == 15 && !caps.gyro);
    });
    std::printf("selftest: Settings shows %zu of %d rows\n", rows.size(), ui::kSettingRows);
    check(hidden && rows.size() < static_cast<size_t>(ui::kSettingRows), "Settings hides light bar / 120 Hz rows");
    check(std::any_of(rows.begin(), rows.end(), [](const ui::SettingsRowPos& r) { return r.row == ui::kAccountCenterSetting; }),
          "Settings has the Account Center row");
    {
        auto noXboxRows = ui::visibleSettingsRows(caps, false);
        bool xboxHidden = std::none_of(noXboxRows.begin(), noXboxRows.end(), [](const ui::SettingsRowPos& r) {
            return r.row == 2 || r.row == 8 || r.row == 17 || r.row == 24 || r.row == 25 || r.row == 27;
        });
        bool centerKept = std::any_of(noXboxRows.begin(), noXboxRows.end(), [](const ui::SettingsRowPos& r) {
            return r.row == ui::kAccountCenterSetting;
        });
        check(xboxHidden && centerKept, "Settings hides Xbox-only rows when Xbox disconnected");
    }
    check(caps.desktopWindow && std::any_of(rows.begin(), rows.end(), [](const ui::SettingsRowPos& r) { return r.row == 13; }),
          "Settings has the Display mode row");
    ui.render(canvas, platform::nowMs());
    drawCanvas(canvas);
    check(screenshot(dir, "2-settings.png", shot) && varied(shot), "Settings screen (2-settings.png)");
    {
        auto lastLanguage = settings;
        lastLanguage.language = static_cast<int>(ui::Language::Count) - 1;
        ui.setSettings(lastLanguage);
        XC_LOGI("selftest: mouse opens Language with the last option selected");
        ui.onMouseDown(300, 200, 1);
        ui.render(canvas, platform::nowMs());
        drawCanvas(canvas);
        check(screenshot(dir, "2f-settings-language.png", shot) && varied(shot),
              "mouse-opened Language list renders with the last option selected");
        ui::NavInput confirm;
        confirm.accept = true;
        const auto choice = ui.handle(confirm);
        check(choice.action == ui::Action::None &&
                  ui.screen() == ui::Screen::Settings && ui.settings().language == lastLanguage.language,
              "confirming the last Language option preserves the selection");
        ui.setSettings(settings);
        ui::setLanguage(static_cast<ui::Language>(settings.language));
    }
    // The PS5's Settings, every row shown (the console's own capabilities).
    ui.setCaps(ui::UiCaps{});
    ui.render(canvas, platform::nowMs());
    drawCanvas(canvas);
    check(screenshot(dir, "2e-settings-all-rows.png", shot) && varied(shot), "Settings with every row (2e-settings-all-rows.png)");
    {
        const std::vector<uint8_t> normalRgb = shot.rgb;
        ui::SettingsChoice sc = ui.settings();
        sc.uiScale = 1;  // Large (115%)
        ui.setSettings(sc);
        ui.render(canvas, platform::nowMs());
        drawCanvas(canvas);
        check(screenshot(dir, "2f-settings-scale-large.png", shot) && varied(shot) && shot.rgb != normalRgb,
              "Settings at Large scale 115% (2f-settings-scale-large.png)");
        const std::vector<uint8_t> largeRgb = shot.rgb;
        sc.uiScale = 2;  // Extra Large (130%)
        ui.setSettings(sc);
        ui.render(canvas, platform::nowMs());
        drawCanvas(canvas);
        check(screenshot(dir, "2g-settings-scale-xl.png", shot) && varied(shot) && shot.rgb != largeRgb,
              "Settings at Extra Large scale 130% (2g-settings-scale-xl.png)");
        sc.uiScale = 0;  // Restore Normal (100%)
        ui.setSettings(sc);
    }
    ui.setCaps(caps);
    // The same with an Xbox pad's glyphs (A / B, Menu, View...).
    {
        const std::vector<uint8_t> ps = shot.rgb;
        ui::g_glyphStyle = ui::glyphStyleFor(input::PadKind::Xbox);
        ui.invalidate();
        ui.render(canvas, platform::nowMs());
        drawCanvas(canvas);
        check(screenshot(dir, "2b-settings-xbox.png", shot) && varied(shot) && shot.rgb != ps,
              "Settings with Xbox glyphs (2b-settings-xbox.png)");
        ui::NavInput back;
        back.back = true;
        back.nowMs = platform::nowMs();
        ui.handle(back);  // the home screen: LB / RB, Y, Menu, View
        ui.render(canvas, platform::nowMs());
        drawCanvas(canvas);
        check(ui.screen() == ui::Screen::Home && screenshot(dir, "2c-home-xbox.png", shot) && varied(shot),
              "home screen with Xbox glyphs (2c-home-xbox.png)");
        ui::g_glyphStyle = ui::GlyphStyle::PlayStation;
        ui.invalidate();
    }
    // Settings > Controller buttons: the map as it is, a row cleared (Circle
    // then stays, naming it), a press captured, and a complete map kept on
    // the way out (A and B swapped).
    {
        auto step = [&](auto set) {
            ui::NavInput in;
            set(in);
            in.nowMs = platform::nowMs();
            ui.handle(in);
            ui.render(canvas, platform::nowMs());
            drawCanvas(canvas);
        };
        auto bit = [](input::PadFn f) { return 1u << static_cast<int>(f); };
        step([](ui::NavInput& in) { in.options = true; });
        const int downs = [&] {
            auto shown = ui::visibleSettingsRows(caps);
            for (size_t i = 0; i < shown.size(); ++i)
                if (shown[i].row == 14) return static_cast<int>(i);
            return -1;
        }();
        check(downs > 0, "Settings has the Controller buttons row");
        for (int i = 0; i < downs; ++i) step([](ui::NavInput& in) { in.down = true; });
        step([](ui::NavInput& in) { in.accept = true; });
        check(screenshot(dir, "5-padmap.png", shot) && varied(shot), "Controller buttons screen (5-padmap.png)");
        step([](ui::NavInput& in) { in.square = true; });  // A cleared
        step([](ui::NavInput& in) { in.back = true; });    // refused: A has no button
        check(ui.screen() == ui::Screen::Settings && ui.settings().padMap == input::defaultPadMap() &&
                  screenshot(dir, "5b-padmap-incomplete.png", shot) && varied(shot),
              "an incomplete map stays on its screen, unsaved (5b-padmap-incomplete.png)");
        step([](ui::NavInput& in) { in.accept = true; });  // A: waiting for a press
        check(screenshot(dir, "5c-padmap-capture.png", shot) && varied(shot), "waiting for a press (5c-padmap-capture.png)");
        step([&](ui::NavInput& in) { in.padPressed = bit(input::PadFn::B); });  // Circle -> A (B now has none)
        step([](ui::NavInput& in) { in.down = true; });
        step([](ui::NavInput& in) { in.accept = true; });
        step([&](ui::NavInput& in) { in.padPressed = bit(input::PadFn::A); });  // Cross -> B
        check(screenshot(dir, "5d-padmap-swapped.png", shot) && varied(shot), "A and B swapped (5d-padmap-swapped.png)");
        step([](ui::NavInput& in) { in.back = true; });  // complete: kept
        input::PadMap swapped = input::defaultPadMap();
        input::assignPadSource(swapped, input::PadFn::A, static_cast<uint8_t>(input::PadFn::B));
        check(ui.settings().padMap == swapped, "a complete map is kept on the way out");
        // Back to the default for the rest (Reset to default, then out).
        step([](ui::NavInput& in) { in.accept = true; });
        for (int i = 0; i < 8; ++i) step([](ui::NavInput& in) { in.down = true; });
        step([](ui::NavInput& in) { in.accept = true; });
        step([](ui::NavInput& in) { in.back = true; });
        check(ui.settings().padMap == input::defaultPadMap(), "Reset to default");
        step([](ui::NavInput& in) { in.back = true; });  // the home screen
        // A game's settings with every row (the PS5's), its Controller
        // buttons row opening the screen on the game's map; Discard leaves.
        ui.setCaps(ui::UiCaps{});
        ui::GameTile game;
        game.productId = "SELFTEST";
        game.titleId = "selftest";
        game.name = "Self-test game";
        ui.showDetails(game);
        step([](ui::NavInput& in) { in.options = true; });
        check(screenshot(dir, "5e-game-settings.png", shot) && varied(shot), "a game's settings (5e-game-settings.png)");
        const auto gameRows = ui::visibleGameSettingsRows(ui::UiCaps{}, false);
        for (size_t i = 0; i < gameRows.size() && gameRows[i].row != 11; ++i) step([](ui::NavInput& in) { in.down = true; });
        step([](ui::NavInput& in) { in.accept = true; });
        step([](ui::NavInput& in) { in.square = true; });
        check(screenshot(dir, "5f-game-padmap.png", shot) && varied(shot), "the game's controller buttons (5f-game-padmap.png)");
        step([](ui::NavInput& in) { in.up = true; });     // Reset / Discard
        step([](ui::NavInput& in) { in.right = true; });  // Discard changes
        step([](ui::NavInput& in) { in.accept = true; });
        check(screenshot(dir, "5g-game-settings-after.png", shot) && varied(shot), "discarded: still Default (5g-game-settings-after.png)");
        step([](ui::NavInput& in) { in.back = true; });
        step([](ui::NavInput& in) { in.back = true; });
        ui.setCaps(caps);
        ui.showHome();
    }
    // The search typed on the keyboard: the shell's text input, the text
    // through AppUi::typeText().
    {
        std::vector<ui::GameTile> pool(3);
        pool[0].productId = "1", pool[0].name = "Halo Infinite";
        pool[1].productId = "2", pool[1].name = "Forza Horizon 5";
        pool[2].productId = "3", pool[2].name = "Halo: The Master Chief Collection";
        ui.setSearchPools(pool, {});
        ui::NavInput tri;
        tri.triangle = true;
        tri.nowMs = platform::nowMs();
        ui.handle(tri);
        bool wants = ui.wantsTextInput();
        bool on = shell::setTextInput(wants);
        ui.typeText("halox\b");  // a typo, then Backspace
        ui.render(canvas, platform::nowMs());
        drawCanvas(canvas);
        auto hits = ui.searchResults(8);
        check(wants && on && hits.size() == 2 && screenshot(dir, "2d-search-typed.png", shot) && varied(shot),
              "search typed with the keyboard (2d-search-typed.png)");
        ui.typeText("\n");  // Enter: on to the results
        check(!ui.wantsTextInput(), "Enter moves to the results");
        shell::setTextInput(false);
        ui::NavInput back;
        back.back = true;
        back.nowMs = platform::nowMs();
        ui.handle(back);
        ui.handle(back);
    }

    // PSBox Loft: enter via the R2 master tabs, inspect Explore, StartMenu,
    // Design (zoomed out), Shop, and Avatar Editor.
    {
        ui.setProfile("SelfTester", "", "12500");
        ui.showHome();
        ui.showTab(ui::Tab::GamePass);
        uint64_t loftT = platform::nowMs() + 1000;
        auto sendNav = [&](auto set) {
            ui::NavInput n;
            set(n);
            n.nowMs = loftT;
            ui.handle(n);
            loftT += 16;
        };
        sendNav([](ui::NavInput& n) { n.r2 = true; });
        sendNav([](ui::NavInput& n) { n.r2 = true; });
        check(ui.screen() == ui::Screen::Loft && ui.loftScreen() != nullptr, "Loft opens via R2 past GeForce NOW");
        if (ui.loftScreen() && ui.loftScreen()->mode() == loft::LoftScreen::Mode::AvatarEditor) {
            sendNav([](ui::NavInput& n) { n.back = true; });
        }

        for (int f = 0; f < 10; ++f) {
            loftT += 33;
            ui.render(canvas, loftT);
        }
        drawCanvas(canvas);
        check(screenshot(dir, "8a-loft-explore.png", shot) && varied(shot), "Loft explore mode (8a-loft-explore.png)");

        sendNav([](ui::NavInput& n) { n.back = true; n.esc = true; });
        check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::StartMenu, "Loft StartMenu opens with Esc");
        loftT += 33;
        ui.render(canvas, loftT);
        drawCanvas(canvas);
        check(screenshot(dir, "8b-loft-startmenu.png", shot) && varied(shot), "Loft start menu (8b-loft-startmenu.png)");

        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.accept = true; });
        check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::Design, "Loft Design mode opens");
        for (int f = 0; f < 45; ++f) {
            loftT += 33;
            ui.render(canvas, loftT);
        }
        drawCanvas(canvas);
        check(screenshot(dir, "8c-loft-design-zoomout.png", shot) && varied(shot),
              "Loft Design zoom-out (8c-loft-design-zoomout.png)");

        sendNav([](ui::NavInput& n) { n.back = true; });
        sendNav([](ui::NavInput& n) { n.options = true; });
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.accept = true; });
        check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::Shop, "Loft Shop mode opens");
        loftT += 33;
        ui.render(canvas, loftT);
        drawCanvas(canvas);
        check(screenshot(dir, "8d-loft-shop.png", shot) && varied(shot), "Loft shop modal (8d-loft-shop.png)");

        sendNav([](ui::NavInput& n) { n.back = true; });
        sendNav([](ui::NavInput& n) { n.options = true; });
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.accept = true; });
        check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::AvatarEditor, "Loft Avatar Editor opens");
        {
            const std::string eqHair0 = ui.loftScreen()->draftAvatarConfig().hairStyle;
            sendNav([](ui::NavInput& n) { n.right = true; }); // Chanel
            sendNav([](ui::NavInput& n) { n.right = true; }); // Espetado (100G)
            check(ui.loftScreen()->draftAvatarConfig().hairStyle == eqHair0,
                  "AvatarEditor cursor moves without auto-applying item");
            sendNav([](ui::NavInput& n) { n.accept = true; }); // Apply Espetado
            sendNav([](ui::NavInput& n) { n.right = true; });  // Careca
            check(ui.loftScreen()->draftAvatarConfig().hairStyle == "spiky",
                  "AvatarEditor keeps applied item when cursor continues moving");
            sendNav([](ui::NavInput& n) { n.down = true; });   // Olhos
            sendNav([](ui::NavInput& n) { n.right = true; });  // Focus Aberto (100G)
            sendNav([](ui::NavInput& n) { n.accept = true; }); // Apply Aberto (100G)
            sendNav([](ui::NavInput& n) { n.down = true; });   // Olhos, second line
            sendNav([](ui::NavInput& n) { n.down = true; });   // Boca, first line
            sendNav([](ui::NavInput& n) { n.down = true; });   // Boca, second line
            sendNav([](ui::NavInput& n) { n.down = true; });   // Roupa
            sendNav([](ui::NavInput& n) { n.right = true; });  // Focus Camiseta (200G)
            sendNav([](ui::NavInput& n) { n.accept = true; }); // Apply Camiseta (200G) -> 3 items = 400G in cart!
            sendNav([](ui::NavInput& n) { n.right = true; });  // Move cursor to Jaqueta without overwriting Camiseta!
        }
        loftT += 33;
        ui.render(canvas, loftT);
        drawCanvas(canvas);
        check(screenshot(dir, "8e-loft-avatar-editor.png", shot) && varied(shot),
              "Loft avatar editor (8e-loft-avatar-editor.png)");

        // Inventory movement (F7b) + Sell confirmation dialog (F6)
        sendNav([](ui::NavInput& n) { n.back = true; });
        if (ui.loftScreen()->map().inventoryCount("chair_gamer") <= 0) {
            ui.loftScreen()->map().addInventory("chair_gamer", 1);
        }
        sendNav([](ui::NavInput& n) { n.options = true; });
        sendNav([](ui::NavInput& n) { n.accept = true; });
        check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::Inventory, "Loft Inventory mode opens");
        const float invStartX = ui.loftScreen()->avatar().x();
        for (int f = 0; f < 18; ++f) {
            sendNav([](ui::NavInput& n) { n.stickX = 1.0f; });
            loftT += 33;
            ui.render(canvas, loftT);
        }
        check(ui.loftScreen()->avatar().x() > invStartX + 10.0f &&
                  ui.loftScreen()->mode() == loft::LoftScreen::Mode::Inventory,
              "Loft avatar walks while Inventory is open");
        drawCanvas(canvas);
        check(screenshot(dir, "8f-loft-inventory-move.png", shot) && varied(shot),
              "Loft inventory movement (8f-loft-inventory-move.png)");

        // Advance inventory focus to "chair_gamer" (items are sorted alphabetically by key;
        // starter inventory includes "cartridge_kart" ahead of "chair_gamer").
        for (const auto& [invKey, invQty] : ui.loftScreen()->map().inventory()) {
            if (invQty <= 0) continue;
            if (invKey == "chair_gamer") break;
            sendNav([](ui::NavInput& n) { n.down = true; });
        }
        const int sellQtyBefore = ui.loftScreen()->map().inventoryCount("chair_gamer");
        const int sellGoldBefore = ui.loftScreen()->map().wallet().gold;
        sendNav([](ui::NavInput& n) { n.square = true; });
        loftT += 33;
        ui.render(canvas, loftT);
        drawCanvas(canvas);
        check(screenshot(dir, "8g-loft-inventory-sell-confirm.png", shot) && varied(shot),
              "Loft inventory sell confirm modal (8g-loft-inventory-sell-confirm.png)");
        sendNav([](ui::NavInput& n) { n.back = true; });
        check(ui.loftScreen()->map().inventoryCount("chair_gamer") == sellQtyBefore &&
                  ui.loftScreen()->map().wallet().gold == sellGoldBefore,
              "Loft sell cancel preserves item and Gold");
        sendNav([](ui::NavInput& n) { n.square = true; });
        sendNav([](ui::NavInput& n) { n.right = true; });
        sendNav([](ui::NavInput& n) { n.accept = true; });
        check(ui.loftScreen()->map().inventoryCount("chair_gamer") == sellQtyBefore - 1 &&
                  ui.loftScreen()->map().wallet().gold > sellGoldBefore,
              "Loft sell confirm removes item and credits Gold");

        // UNO dynamic bot animation & turn banner (8h, 8i)
        sendNav([](ui::NavInput& n) { n.back = true; });
        ui.loftScreen()->setMode(loft::LoftScreen::Mode::UnoGame);
        {
            const auto& hand = ui.loftScreen()->uno().getHand(0);
            int pick = static_cast<int>(hand.size());
            for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
                if (ui.loftScreen()->uno().canPlayCard(0, i)) {
                    pick = i;
                }
            }
            for (int i = 0; i < pick; ++i) {
                sendNav([](ui::NavInput& n) { n.right = true; });
            }
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8g2-loft-uno-player-turn.png", shot) && varied(shot),
                  "Loft UNO fullscreen player turn (8g2-loft-uno-player-turn.png)");
            sendNav([](ui::NavInput& n) { n.accept = true; });

            bool capturedFlight = false;
            bool capturedBanner = false;
            for (int f = 0; f < 160 && (!capturedFlight || !capturedBanner); ++f) {
                loftT += 33;
                ui.render(canvas, loftT);
                const auto phase = ui.loftScreen()->unoAnimPhase();
                if (!capturedFlight &&
                    phase == loft::LoftScreen::UnoAnimPhase::CardFlight &&
                    ui.loftScreen()->unoLastAnimEvent().actingPlayer > 0) {
                    const auto& ev = ui.loftScreen()->unoLastAnimEvent();
                    if (ev.action == loft::cards::UnoTurnAction::PlayCard ||
                        ev.action == loft::cards::UnoTurnAction::DrawAndPlay) {
                        const auto dispTop = ui.loftScreen()->unoDisplayTopCard();
                        const auto realTop = ui.loftScreen()->uno().topCard();
                        check(dispTop.color != realTop.color || dispTop.value != realTop.value ||
                                  dispTop.type != realTop.type ||
                                  ui.loftScreen()->unoDisplayActiveColor() != ui.loftScreen()->uno().activeColor(),
                              "UNO bot flight keeps pre-landing discard snapshot distinct from flying card");
                    }
                    // Advance ~180ms into flight so bot card is mid-air & face-revealed
                    for (int k = 0; k < 5; ++k) {
                        loftT += 33;
                        ui.render(canvas, loftT);
                    }
                    drawCanvas(canvas);
                    check(screenshot(dir, "8h-loft-uno-bot-flight.png", shot) && varied(shot),
                          "Loft UNO bot card mid-flight (8h-loft-uno-bot-flight.png)");
                    capturedFlight = true;
                } else if (capturedFlight && !capturedBanner &&
                           phase == loft::LoftScreen::UnoAnimPhase::TurnBanner &&
                           ui.loftScreen()->unoLastAnimEvent().actingPlayer > 0) {
                    drawCanvas(canvas);
                    check(screenshot(dir, "8i-loft-uno-turn-banner.png", shot) && varied(shot),
                          "Loft UNO turn banner (8i-loft-uno-turn-banner.png)");
                    capturedBanner = true;
                }
            }
            check(capturedFlight && capturedBanner, "UNO bot flight and turn banner captured");
        }
        sendNav([](ui::NavInput& n) { n.back = true; });

        // Poker Texas Hold'em via MiniConsoleMenu (8j)
        ui.loftScreen()->setMode(loft::LoftScreen::Mode::MiniConsoleMenu);
        check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::MiniConsoleMenu, "Loft MiniConsoleMenu opens");
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.accept = true; });
        check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::PokerGame, "Loft PokerGame opens from MiniConsoleMenu");
        {
            // Advance into Flop with human action bar active if possible
            for (int f = 0; f < 60 && !ui.loftScreen()->poker().isWaitingForHuman(); ++f) {
                loftT += 100;
                ui.render(canvas, loftT);
            }
            if (ui.loftScreen()->poker().isWaitingForHuman()) {
                sendNav([](ui::NavInput& n) { n.square = true; }); // Call/Check preflop
                for (int f = 0; f < 80; ++f) {
                    loftT += 100;
                    ui.render(canvas, loftT);
                    if (ui.loftScreen()->poker().communityCards().size() >= 3 &&
                        ui.loftScreen()->poker().isWaitingForHuman()) {
                        break;
                    }
                }
            }
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8j-loft-poker-table.png", shot) && varied(shot),
                  "Loft Poker Hold'em table (8j-loft-poker-table.png)");

            const bool prevKb = ui::g_keyboardHints.load();
            const ui::GlyphStyle prevStyle = ui::g_glyphStyle.load();
            ui::g_keyboardHints = true;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8j2-loft-poker-kb.png", shot) && varied(shot),
                  "Loft Poker Hold'em table Keyboard prompts (8j2-loft-poker-kb.png)");
            ui::g_keyboardHints = false;
            ui::g_glyphStyle = ui::GlyphStyle::Xbox;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8j3-loft-poker-xbox.png", shot) && varied(shot),
                  "Loft Poker Hold'em table Xbox prompts (8j3-loft-poker-xbox.png)");
            ui::g_keyboardHints = prevKb;
            ui::g_glyphStyle = prevStyle;

            if (ui.loftScreen()->poker().isWaitingForHuman()) {
                const auto la = ui.loftScreen()->poker().legalActions(ui.loftScreen()->poker().currentSeat());
                if (la.canBet || la.canRaise) {
                    sendNav([](ui::NavInput& n) { n.r1 = true; }); // Open Chip Tray Drawer & step +1 BB
                    check(ui.loftScreen()->pokerUi().isBetDrawerOpen(), "Loft Poker chip tray drawer opens via R1");
                    ui.render(canvas, loftT);
                    drawCanvas(canvas);
                    check(screenshot(dir, "8j4-loft-poker-drawer.png", shot) && varied(shot),
                          "Loft Poker Hold'em chip tray drawer (8j4-loft-poker-drawer.png)");
                    sendNav([](ui::NavInput& n) { n.back = true; }); // Close drawer without leaving PokerGame
                    check(!ui.loftScreen()->pokerUi().isBetDrawerOpen(), "Loft Poker chip tray drawer closes via Circle");
                    check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::PokerGame, "Loft Poker stays in match when closing drawer");
                }
            }
        }
        sendNav([](ui::NavInput& n) { n.back = true; });

        // PSBox Kart (SNES Mode-7) via MiniConsoleMenu index 2 (8k menu + 8l race)
        ui.loftScreen()->setMode(loft::LoftScreen::Mode::MiniConsoleMenu);
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.accept = true; });
        check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::KartGame, "Loft KartGame opens from MiniConsoleMenu");
        check(ui.loftScreen()->kartUi().screen() == loft::kart::KartScreen::MainMenu, "Loft Kart opens on MainMenu");
        {
            const bool prevKb = ui::g_keyboardHints.load();
            const ui::GlyphStyle prevStyle = ui::g_glyphStyle.load();
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8k-loft-kart-menu.png", shot) && varied(shot),
                  "Loft PSBox Kart Main Menu (8k-loft-kart-menu.png)");

            ui::g_keyboardHints = true;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8k2-loft-kart-menu-kb.png", shot) && varied(shot),
                  "Loft PSBox Kart Main Menu Keyboard prompts (8k2-loft-kart-menu-kb.png)");

            ui::g_keyboardHints = false;
            ui::g_glyphStyle = ui::GlyphStyle::Xbox;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8k3-loft-kart-menu-xbox.png", shot) && varied(shot),
                  "Loft PSBox Kart Main Menu Xbox prompts (8k3-loft-kart-menu-xbox.png)");
            ui::g_keyboardHints = prevKb;
            ui::g_glyphStyle = prevStyle;

            // Press Accept on Campeonato (index 0) -> starts 8-racer Championship Race 1/4!
            sendNav([](ui::NavInput& n) { n.accept = true; });
            check(ui.loftScreen()->kartUi().screen() == loft::kart::KartScreen::Racing,
                  "Loft Kart Campeonato starts Racing");
            // Advance past 3s countdown and accelerate forward so Mode-7 road + 7 rival avatars are in full view
            for (int f = 0; f < 95; ++f) {
                loftT += 40;
                ui::NavInput n{};
                n.nowMs = loftT;
                n.r2Analog = 1.0f;
                ui.handle(n);
                ui.render(canvas, loftT);
            }
            ui.loftScreen()->kart().grantItemForTest(0, loft::kart::KartItem::ForwardShell);
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8l-loft-kart-race.png", shot) && varied(shot),
                  "Loft PSBox Kart SNES Mode-7 race (8l-loft-kart-race.png)");

            ui::g_keyboardHints = true;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8l2-loft-kart-race-kb.png", shot) && varied(shot),
                  "Loft PSBox Kart race Keyboard prompts (8l2-loft-kart-race-kb.png)");

            ui::g_keyboardHints = false;
            ui::g_glyphStyle = ui::GlyphStyle::Xbox;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8l3-loft-kart-race-xbox.png", shot) && varied(shot),
                  "Loft PSBox Kart race Xbox prompts (8l3-loft-kart-race-xbox.png)");
            ui::g_keyboardHints = prevKb;
            ui::g_glyphStyle = prevStyle;
        }
        ui.loftScreen()->setMode(loft::LoftScreen::Mode::Explore);

        // PSBox TCG (Set #01: Crônicas do Reino) via MiniConsoleMenu index 3 (8m..8q)
        ui.loftScreen()->setMode(loft::LoftScreen::Mode::MiniConsoleMenu);
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.down = true; });
        sendNav([](ui::NavInput& n) { n.accept = true; });
        check(ui.loftScreen()->mode() == loft::LoftScreen::Mode::TcgGame, "Loft TcgGame opens from MiniConsoleMenu");
        check(ui.loftScreen()->tcgUi().screen() == loft::tcg::TcgScreen::MainMenu, "Loft TCG opens on MainMenu");
        {
            loftT += 50;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8m-loft-tcg-menu.png", shot) && varied(shot),
                  "Loft PSBox TCG Home Lobby & Carousel (8m-loft-tcg-menu.png)");

            if (ui.loftScreen()->tcgUi().lobbyCarouselSlide() == 0)
                sendNav([](ui::NavInput& n) { n.r1 = true; });
            ui.loftScreen()->tcgUi().update(0.5f);
            ui.render(canvas, loftT += 50);
            drawCanvas(canvas);
            check(screenshot(dir, "8m-support.png", shot), "Loft Ko-fi support banner");
            sendNav([](ui::NavInput& n) { n.up = true; });
            ui::NavInput chooseSupport{};
            chooseSupport.accept = true;
            const auto supportEvent = ui.handle(chooseSupport);
            check(supportEvent.action == ui::Action::None &&
                      ui.loftScreen()->tcgUi().supportAmountMinor() == 1000,
                  "Support banner opens the amount selector at R$ 10 without a checkout");
            auto consoleCaps = caps;
            consoleCaps.console = true;
            consoleCaps.openUrl = false;
            ui.setCaps(consoleCaps);
            check(ui.handle(chooseSupport).action != ui::Action::OpenUrl, "Console support stays in Loft");
            ui.render(canvas, loftT += 50);
            drawCanvas(canvas);
            check(screenshot(dir, "8m-support-selector.png", shot), "Support amount selector preview");
            sendNav([](ui::NavInput& n) { n.back = true; });
            ui.setCaps(caps);
            // Booster Shop Idle (3 columns) -> buy 1 pack (50 Gold) -> PackOpen anim -> Unrevealed CardReveal -> Revealed
            ui.loftScreen()->tcgUi().openBoosterShopScreen();
            check(!ui.loftScreen()->tcgUi().isRevelarTodasVisible(),
                  "Revelar Todas hidden in BoosterShop Idle");
            loftT += 100;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8m2-loft-tcg-booster-idle.png", shot) && varied(shot),
                  "Loft PSBox TCG Booster Shop 3-Col Idle (8m2-loft-tcg-booster-idle.png)");

            check(ui.loftScreen()->tcgUi().buyAndOpenOneBooster(), "Loft TCG buys 50G booster pack");
            check(!ui.loftScreen()->tcgUi().isRevelarTodasVisible(),
                  "Revelar Todas hidden during pack opening animation");
            for (int st = 0; st < 3; ++st) { // 3 x 200ms = 0.60s -> PackOpen
                loftT += 200;
                ui.render(canvas, loftT);
            }
            drawCanvas(canvas);
            check(screenshot(dir, "8n0-loft-tcg-booster-open.png", shot) && varied(shot),
                  "Loft PSBox TCG Booster Pack Opening Animation (8n0-loft-tcg-booster-open.png)");

            for (int st = 0; st < 3; ++st) { // +0.60s -> PackOpen tear-open
                loftT += 200;
                ui.render(canvas, loftT);
            }
            drawCanvas(canvas);
            check(screenshot(dir, "8n0b-loft-tcg-booster-deal.png", shot) && varied(shot),
                  "Loft PSBox TCG Booster Pack Tear-Open (8n0b-loft-tcg-booster-deal.png)");

            for (int st = 0; st < 2; ++st) { // +0.40s -> PackDeal (5 cards emerging from pack!)
                loftT += 200;
                ui.render(canvas, loftT);
            }
            drawCanvas(canvas);
            check(screenshot(dir, "8n0c-loft-tcg-booster-cards-deal.png", shot) && varied(shot),
                  "Loft PSBox TCG Booster 5-Card Deal Mid-Flight (8n0c-loft-tcg-booster-cards-deal.png)");

            ui.loftScreen()->tcgUi().fastForwardBoosterAnimations();
            check(ui.loftScreen()->tcgUi().isRevelarTodasVisible(),
                  "Revelar Todas visible during active unrevealed CardReveal");
            loftT += 100;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8n1-loft-tcg-booster-unrevealed.png", shot) && varied(shot),
                  "Loft PSBox TCG Booster Unrevealed 5 Cards (8n1-loft-tcg-booster-unrevealed.png)");

            ui.loftScreen()->tcgUi().revealAllBoosterCards();
            check(!ui.loftScreen()->tcgUi().isRevelarTodasVisible(),
                  "Revelar Todas hidden once all cards are revealed");
            loftT += 200;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8n-loft-tcg-booster.png", shot) && varied(shot),
                  "Loft PSBox TCG Booster Revealed (8n-loft-tcg-booster.png)");

            // Start Menu quick access -> Decoupled DeckBuilder (starts on Possuidas, no Todas/Foil/Full-Art tabs!)
            ui.loftScreen()->setMode(loft::LoftScreen::Mode::Explore);
            ui.loftScreen()->openTcgQuickAlbum();
            check(ui.loftScreen()->tcgUi().screen() == loft::tcg::TcgScreen::DeckBuilder &&
                      ui.loftScreen()->tcgUi().isQuickAlbumOnly(),
                  "Loft StartMenu quick access opens decoupled TCG DeckBuilder ONLY");
            loftT += 100;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8o-loft-tcg-deckbuilder.png", shot) && varied(shot),
                  "Loft PSBox TCG Deck Builder (8o-loft-tcg-deckbuilder.png)");

            // Open Album in Deck-Add Picker mode via Triangle, capture screenshot, then return to DeckBuilder
            sendNav([](ui::NavInput& n) { n.triangle = true; });
            check(ui.loftScreen()->tcgUi().screen() == loft::tcg::TcgScreen::Album &&
                      ui.loftScreen()->tcgUi().isAlbumDeckPickerMode(),
                  "DeckBuilder Triangle opens Album in Deck-Add Picker mode");
            loftT += 100;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8o3-loft-tcg-album-picker.png", shot) && varied(shot),
                  "Loft PSBox TCG Album Deck-Add Picker Mode (8o3-loft-tcg-album-picker.png)");
            sendNav([](ui::NavInput& n) { n.back = true; });
            check(ui.loftScreen()->tcgUi().screen() == loft::tcg::TcgScreen::DeckBuilder &&
                      !ui.loftScreen()->tcgUi().isAlbumDeckPickerMode(),
                  "Back from Album Deck-Add Picker returns cleanly to DeckBuilder");

            sendNav([](ui::NavInput& n) { n.accept = true; });
            // Confirm on DeckGrid focuses Inspector split buttons; clicking Inspect Fullscreen opens Card Zoom
            ui.loftScreen()->handlePointer(230, 964, true, 0);
            check(ui.loftScreen()->tcgUi().isCardZoomOpen() &&
                      !ui.loftScreen()->tcgUi().isCardZoomFullScreenArt(),
                  "Deck Builder inspect opens the card zoom");
            loftT += 50;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8o4-loft-tcg-zoom-card80.png", shot) && varied(shot),
                  "Loft PSBox TCG card inspection (8o4-loft-tcg-zoom-card80.png)");

            sendNav([](ui::NavInput& n) { n.triangle = true; });
            check(!ui.loftScreen()->tcgUi().isCardZoomFullScreenArt(),
                  "Deck Builder inspection stays on the full card");
            sendNav([](ui::NavInput& n) { n.r3 = true; });
            check(!ui.loftScreen()->tcgUi().isCardZoomOpen() &&
                      ui.loftScreen()->tcgUi().screen() == loft::tcg::TcgScreen::Album &&
                      ui.loftScreen()->tcgUi().isQuickAlbumOnly(),
                  "Quick access R3 closes inspection and switches to Album");
            // Capture Album default state (NO card selected -> Collection Statistics panel!)
            loftT += 100;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8o2-loft-tcg-album.png", shot) && varied(shot),
                  "Loft PSBox TCG Album Collection Statistics Screen (8o2-loft-tcg-album.png)");
            // Filter to Vendáveis (tab 3) and click first sellable card to capture 70%/30% Inspect/Sell split button!
            ui.loftScreen()->handlePointer(1180, 38, true, 0);
            ui.loftScreen()->handlePointer(150, 320, true, 0);
            loftT += 50;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8o2b-loft-tcg-album-sell.png", shot) && varied(shot),
                  "Loft PSBox TCG Album Selected Card 70/30 Split Button (8o2b-loft-tcg-album-sell.png)");

            // Live Duel Arena: populate creatures, free energy reserve, and equipment for rich visual audit!
            ui.loftScreen()->setMode(loft::LoftScreen::Mode::TcgGame);
            check(ui.loftScreen()->tcgUi().startDuelNow(loft::tcg::TcgAiTier::Knight, 0x2026u),
                  "Loft TCG starts Duel Arena vs Cavaleiro IA");
            {
                auto& eng = ui.loftScreen()->tcg();
                // Put realistic Turn 3 board state: player Paladino FA + Goblin + 2 set traps, AI Glacius FA
                eng.playerMut(0).freeEnergies.push_back({{8001, "s01_096", false, false}, loft::tcg::TcgElement::Fire, false});
                eng.playerMut(0).freeEnergies.push_back({{8002, "s01_099", false, false}, loft::tcg::TcgElement::Light, false});
                eng.playerMut(0).freeEnergies.push_back({{8003, "s01_096", true, false}, loft::tcg::TcgElement::Fire, true});
                eng.playerMut(0).fieldCard = loft::tcg::TcgCardInstance{8004, "s01_086", false, false};

                loft::tcg::TcgFieldCreature p0;
                p0.card = {8010, "s01_044", false, true}; // Paladino da Aurora Full-Art (never Foil!)
                p0.baseAtk = 1200; p0.maxHp = 1600; p0.currentHp = 1600; p0.summonedThisTurn = false;
                p0.attachedEnergies.push_back({8011, "s01_099", false, false});
                p0.equipments.push_back({8012, "s01_076", false, false});
                eng.playerMut(0).creatures[0] = p0;

                loft::tcg::TcgFieldCreature p1;
                p1.card = {8013, "s01_051", false, false}; // Goblin Saqueador
                p1.baseAtk = 1100; p1.maxHp = 800; p1.currentHp = 500; p1.summonedThisTurn = false;
                p1.attachedEnergies.push_back({8014, "s01_096", false, false});
                eng.playerMut(0).creatures[1] = p1;

                eng.playerMut(0).traps[0] = loft::tcg::TcgCardInstance{8020, "s01_094", false, false}; // Escudo Divino
                eng.playerMut(0).traps[1] = loft::tcg::TcgCardInstance{8021, "s01_093", true, false};  // Armadilha de Espinhos Foil

                loft::tcg::TcgFieldCreature e0;
                e0.card = {8030, "s01_002", false, true}; // Glacius Full-Art (never Foil!)
                e0.baseAtk = 2400; e0.maxHp = 2900; e0.currentHp = 2300; e0.summonedThisTurn = false;
                e0.attachedEnergies.push_back({8031, "s01_097", false, false});
                eng.playerMut(1).creatures[0] = e0;
                eng.playerMut(1).traps[0] = loft::tcg::TcgCardInstance{8032, "s01_091", false, false};

                // Settle opening draw animations so 8p shows the full stylized playmat, portrait slots, physical piles & floating hand
                ui.loftScreen()->tcgUi().fastForwardDuelAnimations();
                loftT += 100;
                ui.render(canvas, loftT);
                drawCanvas(canvas);
                check(screenshot(dir, "8p-loft-tcg-duel.png", shot) && varied(shot),
                      "Loft PSBox TCG Duel Arena (8p-loft-tcg-duel.png)");

                sendNav([](ui::NavInput& n) { n.up = true; });
                ui.loftScreen()->tcgUi().fastForwardDuelAnimations();
                ui.render(canvas, loftT += 50);
                drawCanvas(canvas);
                check(ui.loftScreen()->tcgUi().isDuelBrowsingBoard() &&
                          screenshot(dir, "8p-board-focus.png", shot),
                      "Expanded TCG board in combat focus");
                sendNav([](ui::NavInput& n) { n.square = true; });
                ui.render(canvas, loftT += 50);
                drawCanvas(canvas);
                check(screenshot(dir, "8p-history.png", shot), "Duel history over opponent deck");
                sendNav([](ui::NavInput& n) { n.square = true; });
                sendNav([](ui::NavInput& n) { n.viewPressed = true; });
                // Verify live AppUi::onMouseMove -> LoftScreen -> TcgUi hover inspection over enemy Glacius!
                ui.onMouseMove(620.0f, 292.0f);
                loftT += 50;
                ui.render(canvas, loftT);
                drawCanvas(canvas);
                check(screenshot(dir, "8p3-loft-tcg-hover.png", shot) && varied(shot),
                      "Loft PSBox TCG Live Hover Inspector over Enemy Creature (8p3-loft-tcg-hover.png)");

                // Verify Duel Arena Zoom on hovered Full-Art Glacius (80% Full-Art + 100% Uncut Portrait Art!)
                sendNav([](ui::NavInput& n) { n.r3 = true; });
                check(ui.loftScreen()->tcgUi().isCardZoomOpen() &&
                          !ui.loftScreen()->tcgUi().isCardZoomFullScreenArt(),
                      "Duel Arena R3 opens 80% zoom on hovered Full-Art creature");
                ui.render(canvas, loftT += 50);
                drawCanvas(canvas);
                check(screenshot(dir, "8p-inspector.png", shot), "Duel card inspector");
                sendNav([](ui::NavInput& n) { n.accept = true; });
                sendNav([](ui::NavInput& n) { n.triangle = true; });
                check(ui.loftScreen()->tcgUi().isCardZoomOpen() && !ui.loftScreen()->tcgUi().isCardZoomFullScreenArt(),
                      "Duel inspection keeps the complete card visible");
                sendNav([](ui::NavInput& n) { n.r3 = true; });
                check(!ui.loftScreen()->tcgUi().isCardZoomOpen(), "R3 closes duel inspection");
                ui.onMouseMove(10.0f, 10.0f);

                // M4 Duel Animation Capture 1: Turn/Phase Banner + DrawCard flight from Deck -> Floating Hand
                check(eng.endTurn(0), "Pass to AI turn to test Turn/Draw banner");
                check(eng.endTurn(1), "Return to Human turn triggering TurnStarted + DrawCard events");
                for (int step = 0; step < 3; ++step) { // ~0.225s: mid DrawFlight (face-up) + animated Turn/Phase Banner!
                    loftT += 75;
                    ui.render(canvas, loftT);
                }
                check(ui.loftScreen()->tcgUi().isDuelBannerActive(),
                      "Turn/Phase animated banner active on turn start");
                drawCanvas(canvas);
                check(screenshot(dir, "8p4-loft-tcg-anim-banner.png", shot) && varied(shot),
                      "Loft PSBox TCG Animated Turn/Phase Banner & Draw Flight (8p4-loft-tcg-anim-banner.png)");
                ui.loftScreen()->tcgUi().fastForwardDuelAnimations();

                // M4 Duel Animation Capture 2: Attack Lunge + Floating -DMG + Impact Ring + Spell Ripple
                eng.playerMut(0).creatures[0]->attackedThisTurn = false;
                eng.playerMut(0).creatures[0]->summonedThisTurn = false;
                check(eng.declareAttack(0, 0, 0), "Human Paladino attacks AI Glacius");
                for (int step = 0; step < 3; ++step) { // ~0.21s: AttackLunge + CombatHit floating -1200 + ImpactRing!
                    loftT += 70;
                    ui.render(canvas, loftT);
                }
                check(ui.loftScreen()->tcgUi().hasPendingFloatingText(),
                      "Floating combat damage text active after attack");
                drawCanvas(canvas);
                check(screenshot(dir, "8p5-loft-tcg-anim-attack.png", shot) && varied(shot),
                      "Loft PSBox TCG Attack Lunge & Floating Damage (8p5-loft-tcg-anim-attack.png)");
                ui.loftScreen()->tcgUi().fastForwardDuelAnimations();

                // M4 Duel Animation Capture 3: Destroy -> Graveyard Flight + Tucked Floating Hand + Auto-Pass Highlight!
                eng.playerMut(0).hand.clear();
                for (auto& fe : eng.playerMut(0).freeEnergies) fe.spent = true;
                for (int cs = 0; cs < 4; ++cs) {
                    if (eng.playerMut(0).creatures[static_cast<size_t>(cs)].has_value()) {
                        eng.playerMut(0).creatures[static_cast<size_t>(cs)]->attackedThisTurn = true;
                        eng.playerMut(0).creatures[static_cast<size_t>(cs)]->usedAbilityThisTurn = true;
                    }
                }
                // Put AI creature low HP and trigger direct lethal spell/hit or combat kill while Human has 1 ready attacker,
                // then exhaust it so Auto-Pass highlights!
                if (eng.playerMut(1).creatures[0].has_value()) {
                    eng.playerMut(1).creatures[0]->currentHp = 400;
                }
                if (eng.playerMut(0).creatures[1].has_value()) {
                    eng.playerMut(0).creatures[1]->attackedThisTurn = false;
                    eng.playerMut(0).creatures[1]->summonedThisTurn = false;
                    check(eng.declareAttack(0, 1, 0), "Goblin destroys low-HP Glacius to trigger DestroyFlight");
                }
                // Exhaust slot 0 as well so Auto-Pass button primes while DestroyFlight travels to Graveyard
                eng.playerMut(0).creatures[0]->attackedThisTurn = true;
                check(!eng.hasAnyPossibleAction(0), "Human has zero remaining actions -> Auto-Pass primed");
                check(ui.loftScreen()->tcgUi().isAutoPassPrimed(), "TcgUi Auto-Pass button highlighted");
                // Re-seed 2 cards in hand visually tucked by entering BrowseBoard (still unplayable Cost-3 with 0 ready energy)
                check(eng.injectCardToHandForTest(0, "s01_001"), "Inject unplayable Cost-3 card for tucked hand visual");
                check(eng.injectCardToHandForTest(0, "s01_002"), "Inject unplayable Cost-3 card 2 for tucked hand visual");
                check(!eng.hasAnyPossibleAction(0), "Auto-Pass remains primed with only unplayable cards");
                sendNav([](ui::NavInput& n) { n.up = true; }); // BrowseBoard -> tucks floating hand down!
                for (int step = 0; step < 3; ++step) { // ~0.24s: DestroyFlight mid-flight to Graveyard!
                    loftT += 80;
                    ui.render(canvas, loftT);
                }
                drawCanvas(canvas);
                check(screenshot(dir, "8p6-loft-tcg-anim-grave-autopass.png", shot) && varied(shot),
                      "Loft PSBox TCG Destroy->Graveyard, Tucked Hand & Auto-Pass (8p6-loft-tcg-anim-grave-autopass.png)");
                ui.loftScreen()->tcgUi().fastForwardDuelAnimations();
                sendNav([](ui::NavInput& n) { n.down = true; }); // Back to BrowseHand

                ui.loftScreen()->tcgUi().update(0.01f);
                check(eng.stage() == loft::tcg::TurnStage::Final, "Exhausted attackers automatically advance to final phase");
                // Capture Energy Choice Modal with AI-painted Energia Sombria (Attach to Creature vs Free Field Reserve)
                eng.playerMut(0).energyPlaysUsedThisTurn = 0;
                eng.playerMut(0).hand.insert(eng.playerMut(0).hand.begin(),
                                             loft::tcg::TcgCardInstance{8040, "s01_100", false, false});
                sendNav([](ui::NavInput& n) { n.accept = true; });
                loftT += 100;
                ui.render(canvas, loftT);
                drawCanvas(canvas);
                check(screenshot(dir, "8p2-loft-tcg-energy-choice.png", shot) && varied(shot),
                      "Loft PSBox TCG Energy Choice Modal (8p2-loft-tcg-energy-choice.png)");
                // Cancel modal cleanly with Esc!
                sendNav([](ui::NavInput& n) { n.esc = true; });

                // Restore board combatants consumed by 8p6 before triggering 8q/8q3 Trap prompt captures
                eng.playerMut(0).creatures[0] = p0;
                eng.playerMut(0).creatures[1] = p1;
                eng.playerMut(1).creatures[0] = e0;
                if (eng.playerMut(1).creatures[0].has_value()) {
                    eng.playerMut(1).creatures[0]->attackedThisTurn = false;
                    eng.playerMut(1).creatures[0]->summonedThisTurn = false;
                }

                // Trigger non-automatic Multi-Trap Activation prompt (2 simultaneous eligible traps!)
                check(eng.endTurn(0), "Loft TCG ends player turn");
                const auto secondTrap = eng.player(0).traps[1];
                eng.playerMut(0).traps[1].reset();
                check(eng.declareAttack(1, 0, 0) && eng.pendingTrapPrompt().eligibleTrapSlots.size() == 1,
                      "Single eligible trap opens the activation window");
                ui.render(canvas, loftT += 100);
                drawCanvas(canvas);
                check(screenshot(dir, "8q-single-trap.png", shot) && varied(shot), "Single trap with effect and choices");
                check(eng.respondToTrapPrompt(false), "Keep the single trap");
                eng.playerMut(0).creatures[0] = p0;
                eng.playerMut(1).creatures[0] = e0;
                eng.playerMut(0).traps[1] = secondTrap;
                check(eng.declareAttack(1, 0, 0), "AI declares attack triggering Human Multi-Trap prompt");
                check(eng.hasPendingTrapPrompt() && eng.pendingTrapPrompt().eligibleTrapSlots.size() == 2,
                      "Interactive Optional Multi-Trap prompt is active with 2 choices");
                loftT += 100;
                ui.render(canvas, loftT);
                drawCanvas(canvas);
                check(screenshot(dir, "8q-loft-tcg-trap-prompt.png", shot) && varied(shot),
                      "Loft PSBox TCG Optional Multi-Trap Prompt (8q-loft-tcg-trap-prompt.png)");

                // Also verify 3-simultaneous-trap modal layout visually!
                check(eng.respondToTrapPrompt(false), "Human keeps traps saved to test 3-trap prompt");
                eng.playerMut(0).traps[2] = loft::tcg::TcgCardInstance{8022, "s01_092", false, false}; // Espelho Gélido
                if (eng.playerMut(1).creatures[0].has_value()) {
                    eng.playerMut(1).creatures[0]->attackedThisTurn = false;
                }
                check(eng.declareAttack(1, 0, 1), "AI declares 2nd attack triggering 3-Trap prompt");
                check(eng.hasPendingTrapPrompt() && eng.pendingTrapPrompt().eligibleTrapSlots.size() == 3,
                      "Interactive Optional 3-Trap prompt is active with 3 choices");
                sendNav([](ui::NavInput& n) { n.down = true; });
                loftT += 100;
                ui.render(canvas, loftT);
                drawCanvas(canvas);
                check(screenshot(dir, "8q3-loft-tcg-3traps.png", shot) && varied(shot),
                      "Loft PSBox TCG Optional 3-Trap Prompt (8q3-loft-tcg-3traps.png)");

                // Resolve trap & trigger Duel Victory Result overlay (+5 Gold)
                check(eng.respondToTrapPrompt(true, 0), "Human activates Escudo Divino");
                eng.concede(1);
                loftT += 100;
                ui.render(canvas, loftT);
                drawCanvas(canvas);
                check(screenshot(dir, "8q2-loft-tcg-result.png", shot) && varied(shot),
                      "Loft PSBox TCG Victory Result Overlay (8q2-loft-tcg-result.png)");
                if (ui.loftScreen()->tcgUi().startDuelNow(loft::tcg::TcgAiTier::Knight, 0xC014u)) {
                    eng.concede(0);
                    ui.render(canvas, loftT += 100);
                    drawCanvas(canvas);
                    check(eng.winner() == 1 && screenshot(dir, "8q4-loft-tcg-defeat.png", shot), "Loft TCG defeat dialog");
                } else check(false, "Start duel for defeat dialog");

                // v25: Optional 4-Lesson Guided Tutorial Menu + Lesson 4 (Valquíria Solar Interactive Relink) + Dramatic Combat Banner!
                ui.loftScreen()->tcgUi().openTutorialSelectScreen();
                loftT += 50;
                ui.render(canvas, loftT);
                drawCanvas(canvas);
                check(screenshot(dir, "8q5-loft-tcg-tutorial-select.png", shot) && varied(shot),
                      "Loft TCG Optional Tutorial Select (8q5-loft-tcg-tutorial-select.png)");

                check(ui.loftScreen()->tcgUi().startTutorialLesson(3), "Start Tutorial Lesson 4 (Strategy & Valquíria)");
                ui.loftScreen()->tcgUi().fastForwardDuelAnimations();
                loftT += 50;
                ui.render(canvas, loftT);
                drawCanvas(canvas);
                check(screenshot(dir, "8q6-loft-tcg-tutorial-lesson4.png", shot) && varied(shot),
                      "Loft TCG Tutorial Lesson 4 + Option B 8-Segment PV Bars (8q6-loft-tcg-tutorial-lesson4.png)");

                // Hover Berserker Rubro / Caçadora in Lesson 2 + trigger Combat Banner for visual audit!
                check(ui.loftScreen()->tcgUi().startTutorialLesson(1), "Start Tutorial Lesson 2 (Combat & Keywords)");
                ui.loftScreen()->tcgUi().fastForwardDuelAnimations();
                {
                    auto& eng2 = ui.loftScreen()->tcg();
                    // Place ready attacker (Berserker Rubro with Perfurar) and enter Combat!
                    loft::tcg::TcgFieldCreature att{};
                    att.card = {9101, "s01_019", false, false};
                    att.baseAtk = 2000; att.maxHp = 1300; att.currentHp = 1300; att.summonedThisTurn = false;
                    eng2.playerMut(0).creatures[0] = att;
                    loft::tcg::TcgFieldCreature defC{};
                    defC.card = {9102, "s01_028", false, false};
                    defC.baseAtk = 1700; defC.maxHp = 1500; defC.currentHp = 1500; defC.summonedThisTurn = false;
                    eng2.playerMut(1).creatures[1] = defC;
                    // Click "Entrar em combate" to fire dramatic Combat banner, then hover slot 0 for proximity keyword tooltip!
                    ui.loftScreen()->tcgUi().handlePointer(1700, 484, true);
                    ui.loftScreen()->tcgUi().handlePointer(519, 757, false);
                    ui.loftScreen()->tcgUi().update(0.32f);
                    loftT += 50;
                    ui.render(canvas, loftT);
                    drawCanvas(canvas);
                    check(screenshot(dir, "8q7-loft-tcg-combat-banner.png", shot) && varied(shot),
                          "Loft TCG Dramatic Combat Banner + Proximity Tooltip (8q7-loft-tcg-combat-banner.png)");
                }
            }
        }
        // Capture Proportional Daily Wheel cleanly after TCG suite!
        ui.loftScreen()->setMode(loft::LoftScreen::Mode::DailyWheel);
        loftT += 50;
        ui.render(canvas, loftT);
        drawCanvas(canvas);
        check(screenshot(dir, "8l-loft-daily-wheel.png", shot) && varied(shot),
              "Loft Proportional Daily Wheel (8l-loft-daily-wheel.png)");

        // Return to Loft Explore standing right beside relocated Mesa de TCG (21,5) for room layout check!
        ui.loftScreen()->setMode(loft::LoftScreen::Mode::Explore);
        ui.loftScreen()->avatar().resetPosition(20.4f * loft::kTileSize, 5.8f * loft::kTileSize, loft::Facing::Right);
        for (int f = 0; f < 20; ++f) {
            loftT += 33;
            ui.render(canvas, loftT);
        }
        drawCanvas(canvas);
        check(screenshot(dir, "8r-loft-tcg-table.png", shot) && varied(shot),
              "Loft Room with relocated Mesa de TCG, Fridge & Kart Arcade (8r-loft-tcg-table.png)");
        {
            const bool prevKb = ui::g_keyboardHints.load();
            const ui::GlyphStyle prevStyle = ui::g_glyphStyle.load();
            ui::g_keyboardHints = true;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8r2-loft-explore-kb.png", shot) && varied(shot),
                  "Loft Explore Keyboard balloon & HUD prompts (8r2-loft-explore-kb.png)");
            ui::g_keyboardHints = false;
            ui::g_glyphStyle = ui::GlyphStyle::Xbox;
            ui.render(canvas, loftT);
            drawCanvas(canvas);
            check(screenshot(dir, "8r3-loft-explore-xbox.png", shot) && varied(shot),
                  "Loft Explore Xbox balloon & HUD prompts (8r3-loft-explore-xbox.png)");
            ui::g_keyboardHints = prevKb;
            ui::g_glyphStyle = prevStyle;
        }

        ui.closeLoft();
        check(ui.screen() == ui::Screen::Home, "Loft closes back to Home");
        ui.showHome();
    }

    // A video frame through the mailbox, then under the game menu.
    Yuv bars = colourBars();
    drawVideo(bars);
    bool barsOk = screenshot(dir, "3-video.png", shot);
    for (int b = 0; b < 8 && barsOk; ++b) barsOk = barMatches(shot, b, 540);
    check(barsOk, "colour bars through drawYuv420 + pump (3-video.png)");

    // An NV12 video frame (hardware decoder format) through drawNv12.
    std::vector<uint8_t> nv12Uv(static_cast<size_t>(bars.w) * (bars.h / 2));
    for (size_t i = 0; i < bars.u.size(); ++i) {
        nv12Uv[i * 2] = bars.u[i];
        nv12Uv[i * 2 + 1] = bars.v[i];
    }
    {
        std::lock_guard<std::recursive_mutex> lock(display::frameMutex());
        display::drawNv12(bars.y.data(), nv12Uv.data(), bars.w, bars.w, bars.w, bars.h, false);
        display::present();
    }
    bool nv12Ok = screenshot(dir, "3-video-nv12.png", shot);
    for (int b = 0; b < 8 && nv12Ok; ++b) nv12Ok = barMatches(shot, b, 540);
    check(nv12Ok, "colour bars through drawNv12 + pump (3-video-nv12.png)");
    check(display::lastPresentId() > 0, "present ids counted");
    if (dc.upscalers) {
        display::setSharpness(176);
        display::setDeband(2);
        display::setUpscaler(1);
        display::setRestore(true);
        drawVideo(bars);
        bool gpuOk = screenshot(dir, "3c-video-upscaled.png", shot);
        for (int b = 0; b < 8 && gpuOk; ++b) gpuOk = barMatches(shot, b, 540);
        check(gpuOk, "GPU filters: Anime4K + Restore + RCAS + deband (3c-video-upscaled.png)");
        display::setSharpness(0);
        display::setDeband(1);
        display::setUpscaler(0);
        display::setRestore(false);
    }
    // A read back asked from another thread (the video thread's
    // screenshots), done by the main loop's pump().
    {
        Shot t;
        std::atomic<bool> finished{false};
        bool ok = false;
        std::thread reader([&] {
            ok = display::readBackRgb(t.rgb, t.w, t.h);
            finished = true;
        });
        for (int i = 0; i < 200 && !finished; ++i) {
            display::idleWait(5);
            display::pump();
        }
        reader.join();
        for (int b = 0; b < 8 && ok; ++b) ok = barMatches(t, b, 540);
        std::string path = dir + "/3b-readback-thread.png";
        ok = ok && stbi_write_png(path.c_str(), t.w, t.h, 3, t.rgb.data(), t.w * 3) != 0;
        check(ok, "read back off the main thread (3b-readback-thread.png)");
    }

    ui::StreamMenu menu(fonts);
    menu.setCapabilities(caps);
    menu.open(0, false);
    ui::StreamInfo info;
    info.region = "selftest";
    info.width = bars.w, info.height = bars.h;
    ui::Canvas mc = menu.renderMenu(info);
    display::setOverlay(mc.data(), ui::StreamMenu::kMenuX, ui::StreamMenu::kMenuY, mc.width(), mc.height(), 235);
    drawVideo(bars);
    bool overlayOk = screenshot(dir, "4-overlay.png", shot);
    // Beside the menu the bars are untouched; under it they are covered.
    // Sample the uncovered part of the rightmost bars. The wider Android
    // menu covers the center of bar 5.
    const int menuRight = ui::StreamMenu::kMenuX + mc.width();
    for (int b = 5; b < 8 && overlayOk; ++b) overlayOk = barMatches(shot, b, 540, menuRight);
    overlayOk = overlayOk && !barMatches(shot, 1, 540);
    check(overlayOk, "game menu over the video (4-overlay.png)");

    // GFN stream menu shortcut legend + controller-only StreamKeyboard (bottom + top/masked)
    {
        const ui::GlyphStyle prevStyle = ui::g_glyphStyle.load();
        ui::g_glyphStyle.store(ui::GlyphStyle::PlayStation);
        ui::StreamMenu gfnMenu(fonts);
        gfnMenu.setCapabilities(caps);
        gfnMenu.setGfnStream(true);
        gfnMenu.setShowQr(false);
        gfnMenu.open(0, false);
        ui::Canvas gmc = gfnMenu.renderMenu(info);
        display::setOverlay(gmc.data(), ui::StreamMenu::kMenuX, ui::StreamMenu::kMenuY, gmc.width(), gmc.height(), 235);
        drawVideo(bars);
        check(screenshot(dir, "4b-gfn-menu-shortcuts.png", shot) && varied(shot),
              "GFN game menu shortcut legend (4b-gfn-menu-shortcuts.png)");

        ui::StreamKeyboard skb(fonts);
        skb.open();
        skb.enqueueText("player@battle.net", false);
        ui::Canvas kbc = skb.render();
        display::setOverlay(kbc.data(), ui::StreamKeyboard::kX, skb.posY(), kbc.width(), kbc.height(), 245);
        drawVideo(bars);
        check(screenshot(dir, "4c-stream-keyboard-bottom.png", shot) && varied(shot),
              "StreamKeyboard bottom + live echo (4c-stream-keyboard-bottom.png)");

        ui::g_glyphStyle.store(ui::GlyphStyle::Xbox);
        ui::NavInput navKb;
        navKb.r1 = true;  // dock top
        navKb.l1 = true;  // shift active
        navKb.l3 = true;  // privacy mask
        bool kbClosed = false;
        skb.handle(navKb, kbClosed);
        kbc = skb.render();
        display::setOverlay(kbc.data(), ui::StreamKeyboard::kX, skb.posY(), kbc.width(), kbc.height(), 245);
        drawVideo(bars);
        check(screenshot(dir, "4d-stream-keyboard-top-masked.png", shot) && varied(shot),
              "StreamKeyboard top + masked + Xbox (4d-stream-keyboard-top-masked.png)");
        ui::g_glyphStyle.store(prevStyle);
    }
    display::setOverlay(nullptr, 0, 0, 0, 0, 0);

    // End-to-end StreamScreen::update() -> StreamKeyboard -> StreamPlayer::sendKbm -> GfnInputEncoder (#951)
    {
        xcloud::GssvClient gssv;
        StreamPlayer player(gssv);
        std::vector<input::KeyEvent> sentKeys;
        stream::GfnInputEncoder gfnEnc;
        std::vector<std::vector<uint8_t>> nvstPkts;
        player.setKbmTestHook([&](const input::KbmInput& kbm) {
            std::vector<stream::KeyFrame> frames;
            for (const auto& k : kbm.keys) {
                sentKeys.push_back(k);
                frames.push_back({k.vk, k.pressed});
            }
            if (!frames.empty()) {
                auto pkts = gfnEnc.encodeKeys(frames, 123456);
                for (auto& p : pkts) nvstPkts.push_back(std::move(p));
            }
        });

        ui::GameTile prevTile;
        StreamPlayer* prevPlayer = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_argMutex);
            prevTile = g_playTile;
            g_playTile = {};
            g_playTile.provider = provider::ProviderKind::GeForceNow;
            g_playTile.name = "GFN Launcher";
            g_playTile.productId = "gfn:951-selftest";
            g_playTile.titleId = "951";
            g_playTile.mouseKeyboard = true;
        }
        {
            std::lock_guard<std::mutex> lock(g_playerMutex);
            prevPlayer = g_player;
            g_player = &player;
        }

        StreamScreen screen(fonts);
        input::ControllerState pad{};
        ui::NavInput nav{};
        screen.update(pad, nav, false);  // attach GFN stream

        // VirtualMouse on via Options+R3
        pad.btnOptions = true;
        pad.btnR3 = true;
        screen.update(pad, nav, false);
        bool vmOn = screen.virtualMouseActive();
        pad = {};
        screen.update(pad, nav, false);

        // Options+Y opens OSK without firing Space/Enter on open frame
        pad.btnOptions = true;
        pad.btnY = true;
        nav.options = true;
        nav.triangle = true;
        sentKeys.clear();
        nvstPkts.clear();
        screen.update(pad, nav, false);
        bool openNoCollision = screen.streamKeyboard().isOpen() && sentKeys.empty();
        pad = {};
        nav = {};
        screen.update(pad, nav, false);

        // Accept 'q' while OSK stays open -> live pump KeyDown + KeyUp + NVST packet
        nav.accept = true;
        screen.update(pad, nav, false);
        bool liveDown = screen.streamKeyboard().isOpen() && sentKeys.size() == 1 &&
                        sentKeys[0].vk == 'Q' && sentKeys[0].pressed &&
                        nvstPkts.size() == 1 && nvstPkts[0].size() == stream::kNvstKeyPacketSize &&
                        nvstPkts[0][0] == 3 && nvstPkts[0][5] == 'Q' && nvstPkts[0][9] == 0x10;
        nav = {};
        platform::sleepMs(40);
        screen.update(pad, nav, false);
        bool liveUp = screen.streamKeyboard().isOpen() && sentKeys.size() == 2 &&
                      sentKeys[1].vk == 'Q' && !sentKeys[1].pressed;

        // Close OSK via Back -> VirtualMouse preserved
        nav.back = true;
        screen.update(pad, nav, false);
        bool closedVmKept = !screen.streamKeyboard().isOpen() && screen.virtualMouseActive();

        // Open OSK via StreamMenu Accept -> frame-0 Accept must NOT type 'q'
        nav = {};
        screen.update(pad, nav, true);   // open StreamMenu
        nav.down = true;                 // VirtualKeyboardItem
        screen.update(pad, nav, false);
        sentKeys.clear();
        nav = {};
        nav.accept = true;
        screen.update(pad, nav, false);
        bool menuOpenNoGhostQ = !screen.streamMenu().isOpen() && screen.streamKeyboard().isOpen() &&
                                sentKeys.empty() && screen.streamKeyboard().echoText().empty();

        // Staggered Options held 1 frame before Y -> closes OSK with ZERO phantom Enter (0x0D)
        sentKeys.clear();
        pad = {};
        nav = {};
        pad.btnOptions = true;
        nav.options = true;
        screen.update(pad, nav, false);  // frame 1: Options held alone
        bool staggeredHoldNoEnter = screen.streamKeyboard().isOpen() && sentKeys.empty();
        pad.btnY = true;
        nav = {};
        nav.triangle = true;
        screen.update(pad, nav, false);  // frame 2: Y pressed while Options held -> closes OSK
        bool staggeredCloseNoEnter = !screen.streamKeyboard().isOpen() && sentKeys.empty();
        pad = {};
        nav = {};
        screen.update(pad, nav, false);  // release Options & Y -> still no Enter
        staggeredCloseNoEnter = staggeredCloseNoEnter && sentKeys.empty();

        // Re-open via Options+Y, release Y first then release Options -> still no phantom Enter
        pad.btnOptions = true;
        pad.btnY = true;
        nav.options = true;
        nav.triangle = true;
        screen.update(pad, nav, false);
        pad.btnY = false;
        nav = {};
        screen.update(pad, nav, false);
        pad.btnOptions = false;
        screen.update(pad, nav, false);
        bool releaseOrderNoEnter = screen.streamKeyboard().isOpen() && sentKeys.empty();

        // Tap & release Options alone while OSK is open -> fires Enter (0x0D) cleanly on release
        pad.btnOptions = true;
        nav.options = true;
        screen.update(pad, nav, false);
        bool tapOptDownWait = sentKeys.empty();
        pad.btnOptions = false;
        nav = {};
        screen.update(pad, nav, false);
        bool tapOptReleaseEnter = tapOptDownWait && sentKeys.size() == 1 &&
                                  sentKeys[0].vk == 0x0D && sentKeys[0].pressed;

        {
            std::lock_guard<std::mutex> lock(g_playerMutex);
            g_player = prevPlayer;
        }
        {
            std::lock_guard<std::mutex> lock(g_argMutex);
            g_playTile = prevTile;
        }
        screen.idle();
        player.setKbmTestHook(nullptr);
        display::setOverlay(nullptr, 0, 0, 0, 0, 0);

        check(vmOn && openNoCollision && liveDown && liveUp && closedVmKept && menuOpenNoGhostQ &&
                  staggeredHoldNoEnter && staggeredCloseNoEnter && releaseOrderNoEnter && tapOptReleaseEnter,
              "StreamScreen OSK live pump + GFN encoding (#951)");
    }

    // Sound out: 200 ms of a tone into the device, then closed.
    bool out = media::audioStart();
    if (out) {
        std::vector<float> tone(480 * 2);
        for (int chunk = 0, t = 0; chunk < 20; ++chunk) {
            for (size_t i = 0; i < 480; ++i, ++t) tone[i * 2] = tone[i * 2 + 1] = 0.1f * ((t / 55) % 2 ? 1.0f : -1.0f);
            media::audioPush(tone.data(), 480);
            platform::sleepMs(10);
        }
        media::audioStop();
    }
    check(out, "sound out: start, 200 ms, stop");
    // Sound in: the microphone opened and closed.
    {
        media::AudioIn mic;
        std::atomic<int> frames{0};
        bool in = mic.open([&](const int16_t*, size_t) { ++frames; });
        if (in) {
            platform::sleepMs(200);
            mic.close();
        }
        std::printf("selftest: microphone frames in 200 ms: %d\n", frames.load());
        check(in, "sound in: open, close");
    }

    shell::beforeShutdown();
    input::shutdown();
    display::shutdown();
    if (dc.upscalers) {
        bool fb = display::init(false);
        bool fbOk = fb && !display::caps().upscalers;
        if (fbOk) {
            drawVideo(bars);
            fbOk = screenshot(dir, "3d-video-fallback.png", shot);
            for (int b = 0; b < 8 && fbOk; ++b) fbOk = barMatches(shot, b, 540);
        }
        display::shutdown();
        check(fbOk, "SDL_Renderer fallback (3d-video-fallback.png)");
    }
    std::printf("selftest: %s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    XC_LOGI("self-test: %d failed", g_failures);
    log::setFile(nullptr);
    return g_failures ? 1 : 0;
}

}  // namespace xc::app
