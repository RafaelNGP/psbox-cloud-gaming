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
#include "loft/loft_text.h"
#include "loft/minigames/tcg/tcg_text.h"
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
#include "ui/stream_keyboard.h"
#include "ui/cloud_time.h"
#include "ui/display_layout.h"
#include "xcloud/catalog.h"
#include "ui/image_cache.h"
#include "ui/input_mode.h"
#include "ui/loop_video_source.h"
#include "ui/onboarding_animator.h"
#include "ui/pad_glyphs.h"
#include "ui/stream_menu.h"
#include "ui/strings.h"
#include "ui/toast_view.h"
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

static void testStrings() {
    using namespace ui;
    auto placeholders = [](const std::string& t) {
        int n = 0;
        for (size_t at = t.find("%s"); at != std::string::npos; at = t.find("%s", at + 2)) ++n;
        return n;
    };
    for (int l = 0; l < static_cast<int>(Language::Count); ++l) {
        setLanguage(Language::English);
        std::vector<std::string> english;
        for (int i = 0; i < static_cast<int>(Str::Count); ++i) english.push_back(tr(static_cast<Str>(i)));
        setLanguage(static_cast<Language>(l));
        CHECK(languageFromCode(languageCode(static_cast<Language>(l))) == static_cast<Language>(l));
        for (int i = 0; i < static_cast<int>(Str::Count); ++i) {
            std::string t = tr(static_cast<Str>(i));
            CHECK(!t.empty());
            CHECK(placeholders(t) == placeholders(english[static_cast<size_t>(i)]));
        }
    }
    setLanguage(Language::English);
    CHECK(languageFromCode("xx") == Language::English);
    CHECK(prettyRegion("SOUTHCENTRALUS") == "South Central US");
    CHECK(prettyRegion("EASTUS2") == "East US 2");
    CHECK(prettyRegion("BRAZILSOUTH") == "Brazil South");
    CHECK(prettyRegion("CHILECENTRAL") == "Chile Central");
    CHECK(prettyRegion("MEXICOCENTRAL") == "Mexico Central");
    CHECK(prettyRegion("SWEDENCENTRAL") == "Sweden Central");
    CHECK(prettyRegion("UAENORTH") == "UAE North");

    // Verify no column shift across UI i18n tables and verify ordered binary-search catalogs
    {
        setLanguage(Language::English);
        CHECK(std::string(tr(Str::Settings)) == "Settings");
        setLanguage(Language::PortugueseBR);
        CHECK(std::string(tr(Str::Settings)) != "Settings");
        setLanguage(Language::Spanish);
        CHECK(std::string(tr(Str::Settings)) != "Settings");
        setLanguage(Language::French);
        CHECK(std::string(tr(Str::Settings)) != "Settings");
        setLanguage(Language::German);
        CHECK(std::string(tr(Str::Settings)) != "Settings");
        setLanguage(Language::Italian);
        CHECK(std::string(tr(Str::Settings)) != "Settings");
        setLanguage(Language::Korean);
        CHECK(std::string(tr(Str::Settings)) != "Settings");
        CHECK(std::string(languageCode(Language::Korean)) == "ko");
        CHECK(localizeGenre("FIRST_PERSON_SHOOTER") == "1인칭 슈팅");
        {
            ui::Fonts koFonts;
            if (koFonts.load("assets/fonts")) {
                CHECK(koFonts.cjkFallback.loaded());
                CHECK(koFonts.regular.measure("한국어", 24) > 0);
            }
        }
        setLanguage(Language::English);

        // Verify sorted unique ordering and non-empty translations of Loft & TCG catalogs
        struct CatalogRow {
            std::string_view source;
            std::array<const char*, 6> translations;
        };
        static constexpr CatalogRow kLoftRows[] = {
#include "loft/loft_catalog_messages.inc"
        };
        static constexpr CatalogRow kTcgRows[] = {
#include "loft/minigames/tcg/tcg_messages.inc"
        };
        auto checkOrderedCatalog = [](const CatalogRow* rows, size_t count) {
            CHECK(count > 0);
            for (size_t i = 0; i < count; ++i) {
                CHECK(!rows[i].source.empty());
                if (i > 0) CHECK(rows[i - 1].source < rows[i].source);
                for (size_t l = 0; l < 6; ++l) {
                    CHECK(rows[i].translations[l] != nullptr && rows[i].translations[l][0] != '\0');
                }
            }
        };
        checkOrderedCatalog(kLoftRows, std::size(kLoftRows));
        checkOrderedCatalog(kTcgRows, std::size(kTcgRows));

        // Verify runtime binary search resolves boundary entries in English
        setLanguage(Language::English);
        CHECK(loft::findLoftTranslation(kLoftRows[0].source) != nullptr);
        CHECK(loft::findLoftTranslation(kLoftRows[std::size(kLoftRows) - 1].source) != nullptr);
        CHECK(loft::findLoftTranslation("__nonexistent_catalog_key__") == nullptr);
        CHECK(std::string(loft::tcg::tcgText(kTcgRows[0].source.data())) == kTcgRows[0].translations[0]);
    }
}

static void testAccentColor() {
    using namespace xc::ui;
    Image img;
    img.w = img.h = 64;
    img.px.assign(64 * 64, rgba(60, 60, 60));                            // grey background
    for (int i = 0; i < 64 * 24; ++i) img.px[i] = rgba(200, 40, 30);    // a red third
    for (int i = 64 * 60; i < 64 * 64; ++i) img.px[i] = rgba(30, 60, 200);  // a little blue
    Color c = 0;
    CHECK(dominantColor(img, c));
    CHECK((c & 0xFF) == 255 && ((c >> 8) & 0xFF) < 90 && ((c >> 16) & 0xFF) < 90);  // red, at full
    Image grey;
    grey.w = grey.h = 16;
    grey.px.assign(16 * 16, rgba(128, 128, 128));
    CHECK(!dominantColor(grey, c));
}

static void testCloudTimeClock() {
    using xc::ui::CloudTimeClock;
    using xc::ui::formatCloudTime;
    // Whole minutes, rounded down.
    CHECK(formatCloudTime(15000) == "4 h 10 min");
    CHECK(formatCloudTime(54000) == "15 h");
    CHECK(formatCloudTime(2879) == "47 min");
    CHECK(formatCloudTime(59) == "< 1 min");
    CHECK(formatCloudTime(0) == "0 min");
    // After a session: an answer the service has not counted yet keeps the
    // count; one over the earlier answer is new hours; none keeps the count.
    CHECK((CloudTimeClock::reconcile(3000, 6600, 6600) == 3000));
    CHECK((CloudTimeClock::reconcile(3000, 2000, 6600) == 2000));
    CHECK((CloudTimeClock::reconcile(3000, 54000, 6600) == 54000));
    CHECK((CloudTimeClock::reconcile(3000, -1, 6600) == 3000));
    CHECK((CloudTimeClock::reconcile(-1, 900, -1) == 900));

    CloudTimeClock c;
    c.start(-1, 0);
    CHECK(!c.limited());
    CHECK(c.left(60000) == -1);
    CHECK(c.noticeDue(60000) == -1);

    c.start(16 * 60, 0);  // 16 min left
    CHECK(c.left(0) == 16 * 60);
    CHECK(c.noticeDue(0) == -1);
    CHECK(c.left(30500) == 16 * 60 - 30);
    CHECK(c.noticeDue(60000) == 15 * 60);  // 15 min: the first notice, once
    CHECK(c.noticeDue(61000) == -1);
    c.answer(16 * 60, 120000);  // stale: the service had not counted the stream
    CHECK(c.left(120000) == 14 * 60);
    c.answer(10 * 60, 120000);  // lower: taken
    CHECK(c.left(120000) == 10 * 60);
    CHECK(c.noticeDue(420000) == 5 * 60);  // 5 min
    CHECK(c.noticeDue(500000) == -1);
    CHECK(c.left(10000000) == 0);
    c.answer(15 * 3600, 10000000);  // hours bought: over the start's answer
    CHECK(c.left(10000000) == 15 * 3600);

    c.start(10 * 60, 0);  // a stream that starts under 15 minutes: one notice now
    CHECK(c.noticeDue(0) == 10 * 60);
    CHECK(c.noticeDue(1000) == -1);
    CHECK(c.noticeDue(300000) == 5 * 60);
    c.start(4 * 60, 0);  // under 5: just the one
    CHECK(c.noticeDue(0) == 4 * 60);
    CHECK(c.noticeDue(60000) == -1);
    c.start(5 * 60 + 10, 0);  // "5 min" already shown: not said twice
    CHECK(c.noticeDue(0) == 5 * 60 + 10);
    CHECK(c.noticeDue(10000) == -1);
    c.start(16 * 60 + 30, 0);  // the notice when "15 min" first shows
    CHECK(c.noticeDue(30000) == -1);
    CHECK(c.noticeDue(31000) == 15 * 60 + 59);
}

static void testFontsFallBackToBuiltin() {
    ui::Fonts missing;
    CHECK(missing.load("/nonexistent/psbox/fonts"));
    CHECK(missing.usedBuiltin);
    CHECK(missing.regular.loaded() && missing.semibold.loaded() && missing.bold.loaded());
    CHECK(missing.regular.lineHeight(24) > 0);

    std::string dir = "/tmp/xcloud-test-fonts-" + std::to_string(::getpid());
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);
    std::string whole;
    CHECK(platform::readFile("assets/fonts/Inter-Regular.ttf", whole) || platform::readFile("../assets/fonts/Inter-Regular.ttf", whole));
    CHECK(platform::writeFileAtomic(dir + "/Inter-Regular.ttf", whole.substr(0, whole.size() / 2)));  // cut short
    CHECK(platform::writeFileAtomic(dir + "/Inter-SemiBold.ttf", std::string(4096, 'x')));  // not a font
    CHECK(platform::writeFileAtomic(dir + "/Inter-Bold.ttf", whole));  // whole: the file is used
    ui::Fonts damaged;
    CHECK(damaged.load(dir));
    CHECK(damaged.usedBuiltin && damaged.regular.loaded() && damaged.semibold.loaded() && damaged.bold.loaded());

    ui::Fonts whole3;
    std::string assets = platform::readFile("assets/fonts/Inter-Bold.ttf", whole) ? "assets/fonts" : "../assets/fonts";
    CHECK(whole3.load(assets) && !whole3.usedBuiltin);
    xc::fs::removeTree(dir);
}

static void testSplashInputBlocking() {
    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    CHECK(app.screen() == ui::Screen::Splash);

    ui::NavInput in;
    in.accept = true;
    in.down = true;
    in.options = true;
    in.triangle = true;
    in.r1 = true;
    ui::UiEvent ev = app.handle(in);
    CHECK(ev.action == ui::Action::None);
    CHECK(app.screen() == ui::Screen::Splash);

    app.showSplash("Signing in...");
    CHECK(app.screen() == ui::Screen::Splash);
    ev = app.handle(in);
    CHECK(ev.action == ui::Action::None);

    app.showHome();
    CHECK(app.screen() == ui::Screen::Home);
}

static void testStreamMenu() {
    using xc::ui::MenuAction;
    xc::ui::Fonts fonts;  // not loaded: handle() never draws
    xc::ui::StreamMenu menu(fonts);
    auto press = [&](void (*set)(xc::ui::NavInput&)) {
        xc::ui::NavInput n;
        set(n);
        return menu.handle(n);
    };
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::None);  // closed
    menu.open(0, false);
    CHECK(menu.isOpen());
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::XboxButton);  // first; it closes
    CHECK(!menu.isOpen());
    menu.open(0, false);
    press([](xc::ui::NavInput& n) { n.down = true; }); // Stats (Profile was removed)
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::Stats);
    CHECK(menu.statsOn());
    press([](xc::ui::NavInput& n) { n.down = true; });
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::Upscaler);  // FSR -> FSR + clean-up
    CHECK(menu.upscaler() == 2);
    press([](xc::ui::NavInput& n) { n.right = true; });  // -> AI
    CHECK(menu.upscaler() == 1);
    press([](xc::ui::NavInput& n) { n.right = true; });  // -> AI + clean-up
    CHECK(menu.upscaler() == 3);
    press([](xc::ui::NavInput& n) { n.right = true; });  // wraps to FSR
    CHECK(menu.upscaler() == 0);
    press([](xc::ui::NavInput& n) { n.down = true; });
    CHECK(press([](xc::ui::NavInput& n) { n.left = true; }) == MenuAction::Sharpness);  // off -> high
    CHECK(menu.sharpness() == 3);
    press([](xc::ui::NavInput& n) { n.down = true; });
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::Deband);  // low -> high
    CHECK(menu.deband() == 2);
    press([](xc::ui::NavInput& n) { n.right = true; });  // -> auto
    CHECK(menu.deband() == 3);
    press([](xc::ui::NavInput& n) { n.down = true; });
    CHECK(press([](xc::ui::NavInput& n) { n.left = true; }) == MenuAction::Resolution);  // 1080p (0) -> 720p (1)
    CHECK(menu.resolution() == 1);
    CHECK(press([](xc::ui::NavInput& n) { n.left = true; }) == MenuAction::Resolution);  // wraps to Best (2)
    CHECK(menu.resolution() == 2);
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::Resolution);
    press([](xc::ui::NavInput& n) { n.down = true; }); // VideoDecoderItem
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::VideoDecoder);
    CHECK(menu.videoDecoder() == 1);
    press([](xc::ui::NavInput& n) { n.down = true; }); // FpsLimiterItem
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::FpsLimiter);
    CHECK(menu.fpsLimit() == 30);
    press([](xc::ui::NavInput& n) { n.down = true; }); // BitrateLimiterItem (starts at Auto -> wraps right to 5 Mbps, left back to Auto, left to 75 Mbps)
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::BitrateLimiter);
    CHECK(menu.maxBitrateMbps() == 5);
    CHECK(press([](xc::ui::NavInput& n) { n.left = true; }) == MenuAction::BitrateLimiter);
    CHECK(menu.maxBitrateMbps() == 0);
    CHECK(press([](xc::ui::NavInput& n) { n.left = true; }) == MenuAction::BitrateLimiter);
    CHECK(menu.maxBitrateMbps() == 75);
    press([](xc::ui::NavInput& n) { n.down = true; }); // VrrItem
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::VrrToggle);
    CHECK(menu.highRefresh());
    press([](xc::ui::NavInput& n) { n.down = true; });  // Automatic reconnection
    press([](xc::ui::NavInput& n) { n.down = true; });  // Reload Stream
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::ReloadStream);
    CHECK(!menu.isOpen());

    // Test Controls Tab (reordered: Confirm -> Triggers -> Deadzone -> TouchpadShortcuts -> Gyro -> AudioHaptics -> PadSpeakerVolume)
    menu.open(0, false);
    press([](xc::ui::NavInput& n) { n.r1 = true; }); // Switch to Controls Tab
    CHECK(menu.tab() == xc::ui::MenuTab::Controls);
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::ConfirmButton);
    CHECK(menu.circleConfirms());
    press([](xc::ui::NavInput& n) { n.down = true; }); // Triggers
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::Triggers);
    press([](xc::ui::NavInput& n) { n.down = true; }); // Deadzone
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::Deadzone);
    press([](xc::ui::NavInput& n) { n.down = true; }); // TouchpadShortcuts
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::TouchpadShortcuts);
    CHECK(press([](xc::ui::NavInput& n) { n.back = true; }) == MenuAction::TouchpadShortcuts);
    press([](xc::ui::NavInput& n) { n.down = true; }); // GyroItem (ATIVADO / DESATIVADO toggle)
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::Gyro && menu.gyroMode() == 1);
    CHECK(press([](xc::ui::NavInput& n) { n.left = true; }) == MenuAction::Gyro && menu.gyroMode() == 0);
    // Confirm on GyroItem opens single-wheel modal
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::None);
    CHECK(menu.isGyroDialogOpen());
    menu.setGyroYawScale(110);
    CHECK(menu.gyroYawScale() == 110);
    menu.setGyroPitchScale(70);
    CHECK(menu.gyroPitchScale() == 70);
    menu.startGyroCalibration(60);
    CHECK(menu.isGyroCalibrating());
    menu.closeGyroDialog();
    CHECK(!menu.isGyroDialogOpen());
    press([](xc::ui::NavInput& n) { n.down = true; }); // AudioHapticsItem
    CHECK(press([](xc::ui::NavInput& n) { n.right = true; }) == MenuAction::AudioHaptics && menu.audioHaptics() == 1);
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::AudioHaptics && menu.audioHaptics() == 2);
    press([](xc::ui::NavInput& n) { n.down = true; }); // PadSpeakerVolume
    CHECK(press([](xc::ui::NavInput& n) { n.left = true; }) == MenuAction::PadSpeakerVolume && menu.padSpeakerVolume() == 95);

    menu.open(0, false);
    press([](xc::ui::NavInput& n) { n.up = true; });  // "Leave game", last (wraps from top)
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::Leave);
    CHECK(!menu.isOpen());
    menu.open(1, true);
    CHECK(press([](xc::ui::NavInput& n) { n.back = true; }) == MenuAction::Close);
    // Best (Auto) offered as resolution 2; cycling is 720p (1) -> 1080p (0) -> 1080p-hq (4) -> Best (2).
    menu.open(2, false, 0, 1, 0, false, false);
    CHECK(menu.resolution() == 2);
    for (int i = 0; i < 5; ++i) press([](xc::ui::NavInput& n) { n.down = true; });  // to the resolution (Xbox -> Stats -> Upscaler -> Sharpness -> Deband -> Resolution)
    press([](xc::ui::NavInput& n) { n.right = true; });
    CHECK(menu.resolution() == 1);  // Best (2) -> wraps to 720p (1)
    press([](xc::ui::NavInput& n) { n.right = true; });
    CHECK(menu.resolution() == 0);  // 720p -> 1080p
    press([](xc::ui::NavInput& n) { n.right = true; });
    CHECK(menu.resolution() == 4);  // 1080p -> 1080p-hq
    press([](xc::ui::NavInput& n) { n.right = true; });
    CHECK(menu.resolution() == 2);  // 1080p-hq -> Best (2)

    // Test stats indicator customization
    menu.open(0, true);
    press([](xc::ui::NavInput& n) { n.down = true; });  // -> Stats
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::Stats);
    CHECK(menu.isCustomizingStats());
    // Indicator 0 (StatsFps) is on by default in StatsDefaultMask; toggle it off:
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::Stats);
    CHECK((menu.statsMask() & xc::ui::StatsFps) == 0);
    // Toggle it back on:
    CHECK(press([](xc::ui::NavInput& n) { n.accept = true; }) == MenuAction::Stats);
    CHECK((menu.statsMask() & xc::ui::StatsFps) != 0);
    // Back returns to main menu:
    press([](xc::ui::NavInput& n) { n.back = true; });
    CHECK(!menu.isCustomizingStats());
    CHECK(menu.isOpen());
}

static void testSmartGlassInGameMenuInvariants() {
    using xc::ui::MenuAction;
    xc::ui::Fonts fonts;
    fonts.load("assets/fonts");
    xc::ui::StreamMenu menu(fonts);

    // =========================================================================
    // 1. Permanent QR card geometry and dynamic layout collapse invariants
    // =========================================================================
    CHECK(!menu.isOpen());

    menu.open(0, false);
    CHECK(menu.isOpen());

    xc::ui::StreamInfo sinfo;
    xc::ui::Canvas cOpen = menu.renderMenu(sinfo);
    CHECK(cOpen.width() == xc::ui::StreamMenu::kCombinedW); // 1200
    CHECK(cOpen.height() == xc::ui::StreamMenu::kMenuH); // 1064
    CHECK(xc::ui::StreamMenu::kCombinedW == xc::ui::StreamMenu::kMenuW + xc::ui::StreamMenu::kCardGap + xc::ui::StreamMenu::kCardW);
    CHECK(xc::ui::StreamMenu::kMenuW == 620);
    CHECK(xc::ui::StreamMenu::kCardGap == 40);
    CHECK(xc::ui::StreamMenu::kCardW == 540);
    CHECK(xc::ui::StreamMenu::kCombinedW == 1200);

    // Navigation in General tab: wrap around XboxButton -> Leave -> ReloadStreamItem -> VrrItem
    xc::ui::NavInput navUp, navDown, navLeft, navRight, navAccept, navBack, navR1, navL1;
    navUp.up = true;
    navDown.down = true;
    navLeft.left = true;
    navRight.right = true;
    navAccept.accept = true;
    navBack.back = true;
    navR1.r1 = true;
    navL1.l1 = true;

    menu.handle(navUp); // Up from XboxButton wraps to Leave
    menu.handle(navUp); // Up from Leave moves to ReloadStreamItem
    menu.handle(navUp); // Up from ReloadStreamItem moves to the session item
    menu.handle(navUp); // Up from the session item moves to VrrItem
    CHECK(menu.handle(navRight) == MenuAction::VrrToggle);

    // Customization collapse invariants: stats customization collapses width to 620
    menu.open(0, true);
    CHECK(menu.renderMenu(sinfo).width() == xc::ui::StreamMenu::kCombinedW);
    menu.handle(navDown); // Stats (Profile was removed from General tab)
    CHECK(menu.handle(navAccept) == MenuAction::Stats);
    CHECK(menu.isCustomizingStats());
    CHECK(menu.renderMenu(sinfo).width() == xc::ui::StreamMenu::kMenuW); // 620
    menu.handle(navBack); // Back returns to main menu
    CHECK(!menu.isCustomizingStats());
    CHECK(menu.renderMenu(sinfo).width() == xc::ui::StreamMenu::kCombinedW); // 1200

    // Touchpad shortcuts customization collapses width to 620
    menu.open(0, false);
    menu.handle(navR1); // Switch to Controls tab
    for (int i = 0; i < 3; ++i) menu.handle(navDown); // ConfirmItem -> Triggers -> DeadzoneItem -> TouchpadShortcutsItem
    CHECK(menu.handle(navAccept) == MenuAction::TouchpadShortcuts);
    CHECK(menu.isCustomizingTouchpad());
    CHECK(menu.renderMenu(sinfo).width() == xc::ui::StreamMenu::kMenuW); // 620
    menu.handle(navBack); // Back returns to main menu
    CHECK(!menu.isCustomizingTouchpad());
    CHECK(menu.renderMenu(sinfo).width() == xc::ui::StreamMenu::kCombinedW); // 1200

    // =========================================================================
    // 2. Submenus (StickTesterDialog, TriggerTesterDialog, AudioHaptics, Jitter)
    // =========================================================================
    // StickTesterDialog integration and deadzone sync
    menu.open(0, false);
    menu.handle(navR1); // Controls tab
    menu.setDeadzone(15);
    CHECK(!menu.isStickDialogOpen());
    // Navigate to DeadzoneItem: ConfirmItem -> Triggers -> DeadzoneItem
    menu.handle(navDown); // Triggers
    menu.handle(navDown); // DeadzoneItem
    CHECK(menu.handle(navRight) == MenuAction::Deadzone && menu.deadzone() == 20);
    CHECK(menu.handle(navAccept) == MenuAction::None);
    CHECK(menu.isStickDialogOpen());
    // Draw stick dialog into a test canvas
    xc::ui::Canvas stickCanvas(1920, 1080);
    menu.drawStickDialog(stickCanvas);
    CHECK(stickCanvas.data()[540 * 1920 + 960] != 0); // dialog rendered non-empty
    // Input forwarding while stick dialog is open
    xc::ui::NavInput stickIn;
    stickIn.dpadLeft = true;
    menu.handle(stickIn); // adjusts deadzone inside dialog
    stickIn = {};
    stickIn.back = true;
    CHECK(menu.handle(stickIn) == MenuAction::Deadzone);
    CHECK(!menu.isStickDialogOpen());

    // TriggerTesterDialog integration and trigger feel sync
    menu.open(0, false);
    menu.handle(navR1); // Controls tab
    menu.setTriggerStrength(2);
    CHECK(!menu.isTriggerDialogOpen());
    menu.handle(navDown); // -> Triggers
    CHECK(menu.handle(navRight) == MenuAction::Triggers && menu.triggerStrength() == 3);
    CHECK(menu.handle(navAccept) == MenuAction::None);
    CHECK(menu.isTriggerDialogOpen());
    // Draw trigger dialog into a test canvas
    xc::ui::Canvas trigCanvas(1920, 1080);
    menu.drawTriggerDialog(trigCanvas);
    CHECK(trigCanvas.data()[540 * 1920 + 960] != 0); // dialog rendered non-empty
    // Input forwarding while trigger dialog is open
    xc::ui::NavInput trigIn;
    trigIn.down = true;
    menu.handle(trigIn); // navigates rows
    trigIn = {};
    trigIn.back = true;
    CHECK(menu.handle(trigIn) == MenuAction::Triggers);
    CHECK(!menu.isTriggerDialogOpen());

    // Audio to Haptics in Controls Tab (0..3 cycling and actions)
    menu.open(0, false);
    menu.handle(navR1); // Controls tab
    menu.setAudioHaptics(0);
    CHECK(menu.audioHaptics() == 0);
    for (int i = 0; i < 5; ++i) menu.handle(navDown); // ConfirmItem -> Triggers -> DeadzoneItem -> TouchpadShortcutsItem -> GyroItem -> AudioHapticsItem
    CHECK(menu.handle(navRight) == MenuAction::AudioHaptics && menu.audioHaptics() == 1);
    CHECK(menu.handle(navRight) == MenuAction::AudioHaptics && menu.audioHaptics() == 2);
    CHECK(menu.handle(navRight) == MenuAction::AudioHaptics && menu.audioHaptics() == 3);
    CHECK(menu.handle(navRight) == MenuAction::AudioHaptics && menu.audioHaptics() == 0);
    CHECK(menu.handle(navLeft) == MenuAction::AudioHaptics && menu.audioHaptics() == 3);
    CHECK(menu.handle(navAccept) == MenuAction::AudioHaptics && menu.audioHaptics() == 0);
    menu.setAudioHaptics(2);
    CHECK(menu.audioHaptics() == 2);

    // TelemetryOverlay real-time jitter sparkline integration
    std::vector<float> jitterValues = {3.5f, 10.2f, 16.0f, 22.4f, 31.8f, 38.0f, 12.0f};
    menu.setFrametimes(jitterValues);
    xc::ui::TelemetryOverlay telemetry;
    telemetry.setFrametimes(jitterValues);
    xc::ui::Canvas sparkCanvas(400, 100);
    sparkCanvas.clear(xc::ui::rgba(0, 0, 0, 0));
    telemetry.drawSparkline(sparkCanvas, 10, 10, 200, 40);
    bool sparklineDrawn = false;
    for (int y = 10; y < 50; ++y) {
        for (int x = 10; x < 210; ++x) {
            if (sparkCanvas.data()[y * 400 + x] != 0) {
                sparklineDrawn = true;
                break;
            }
        }
        if (sparklineDrawn) break;
    }
    CHECK(sparklineDrawn);

    // Dynamic sub-5ms scaling: small jitter fluctuations visibly vary bar heights
    std::vector<float> lowJitter = {0.4f, 0.8f, 1.5f, 3.0f, 0.5f};
    telemetry.setFrametimes(lowJitter);
    xc::ui::Canvas lowCanvas(220, 60);
    lowCanvas.clear(0);
    telemetry.drawSparkline(lowCanvas, 10, 10, 172, 22);
    int minBarH = 100, maxBarH = 0;
    const uint32_t barGreen = xc::ui::rgba(40, 210, 80);
    for (int col = 10; col < 182; ++col) {
        int colH = 0;
        for (int row = 10; row < 32; ++row) {
            if (lowCanvas.data()[row * 220 + col] == barGreen) ++colH;
        }
        if (colH > 0) {
            minBarH = std::min(minBarH, colH);
            maxBarH = std::max(maxBarH, colH);
        }
    }
    CHECK(maxBarH - minBarH >= 8);

    // StickTesterDialog: sticks never alter deadzone; D-pad L/R adjusts per-stick
    xc::ui::StickTesterDialog stickDlg;
    stickDlg.open(15, 15, "testgame");
    xc::ui::NavInput stickTestIn;
    stickTestIn.left = true;
    stickTestIn.rawLX = -1.0f;
    stickDlg.handleInput(stickTestIn);
    CHECK(stickDlg.deadzoneLeft() == 15);
    stickTestIn = {};
    stickTestIn.dpadRight = true;
    stickDlg.handleInput(stickTestIn);
    CHECK(stickDlg.deadzoneLeft() == 16);
    stickTestIn = {};
    stickTestIn.r1 = true;
    stickDlg.handleInput(stickTestIn);
    CHECK(stickDlg.activeStick() == 1);
    stickTestIn = {};
    stickTestIn.dpadLeft = true;
    stickDlg.handleInput(stickTestIn);
    CHECK(stickDlg.deadzoneRight() == 14);
    stickDlg.close();

    // Asymmetric deadzones & full trigger configuration preservation across open() + dialogs
    menu.open(0, false);
    menu.setDeadzones(10, 22);
    menu.setTriggerConfig(3, 2, 1, true, 1);
    menu.handle(navR1); // Controls tab
    menu.handle(navDown); // Triggers
    CHECK(menu.handle(navAccept) == MenuAction::None);
    CHECK(menu.isTriggerDialogOpen());
    CHECK(menu.triggerDialog().strength() == 3);
    CHECK(menu.triggerDialog().hz() == 2);
    CHECK(menu.triggerDialog().resistance() == 1);
    CHECK(menu.triggerDialog().pulses());
    CHECK(menu.triggerDialog().profile() == 1);
    menu.handle(navBack);
    CHECK(!menu.isTriggerDialogOpen());
    menu.handle(navDown); // DeadzoneItem (immediately below Triggers in new order)
    CHECK(menu.handle(navAccept) == MenuAction::None);
    CHECK(menu.isStickDialogOpen());
    CHECK(menu.stickDialog().deadzoneLeft() == 10);
    CHECK(menu.stickDialog().deadzoneRight() == 22);
    menu.handle(navBack);
    CHECK(!menu.isStickDialogOpen());
    CHECK(menu.deadzoneLeft() == 10);
    CHECK(menu.deadzoneRight() == 22);

    // Submenu pill accent border renders cleanly on focused submenu items
    xc::ui::Canvas cCtrl = menu.renderMenu(sinfo);
    bool pillGreenFound = false;
    const uint32_t pillGreen = xc::ui::rgba(22, 163, 74);
    for (int py = 100; py < 450 && !pillGreenFound; ++py) {
        for (int pxCol = 530; pxCol < 605; ++pxCol) {
            if (cCtrl.data()[py * cCtrl.width() + pxCol] == pillGreen) {
                pillGreenFound = true;
                break;
            }
        }
    }
    CHECK(pillGreenFound);


    // =========================================================================
    // 3. Transparency invariants across the gap [620, 660) and surrounding regions
    // =========================================================================
    const uint32_t* px = cOpen.data();
    const int w = cOpen.width();
    const int h = cOpen.height();

    // Verify 100% of gap pixels (x in [620, 660)) have alpha == 0 and p == 0u
    size_t gapViolationCount = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = xc::ui::StreamMenu::kMenuW; x < xc::ui::StreamMenu::kMenuW + xc::ui::StreamMenu::kCardGap; ++x) {
            uint32_t p = px[y * w + x];
            if (xc::ui::alphaOf(p) != 0 || p != 0u) {
                gapViolationCount++;
            }
        }
    }
    CHECK(gapViolationCount == 0);

    // Verify above-card region in right quadrant (x in [660, 1200), y in [0, 204)) is transparent
    size_t topQuadrantViolations = 0;
    for (int y = 0; y < 204; ++y) {
        for (int x = xc::ui::StreamMenu::kMenuW + xc::ui::StreamMenu::kCardGap; x < w; ++x) {
            uint32_t p = px[y * w + x];
            if (xc::ui::alphaOf(p) != 0 || p != 0u) {
                topQuadrantViolations++;
            }
        }
    }
    CHECK(topQuadrantViolations == 0);

    // Verify below-card region in right quadrant (x in [660, 1200), y in [844, 1064)) is transparent
    size_t bottomQuadrantViolations = 0;
    for (int y = 844; y < h; ++y) {
        for (int x = xc::ui::StreamMenu::kMenuW + xc::ui::StreamMenu::kCardGap; x < w; ++x) {
            uint32_t p = px[y * w + x];
            if (xc::ui::alphaOf(p) != 0 || p != 0u) {
                bottomQuadrantViolations++;
            }
        }
    }
    CHECK(bottomQuadrantViolations == 0);

    // Verify left panel is actually rendered (not blank)
    CHECK(xc::ui::alphaOf(px[500 * w + 300]) == 255);

    // Verify side card is actually rendered (not blank)
    int cardCenterX = 660 + 270;
    int cardCenterY = 204 + 320;
    CHECK(xc::ui::alphaOf(px[cardCenterY * w + cardCenterX]) > 0);

    // =========================================================================
    // 4. QR code generation, readability & module validation
    // =========================================================================
    std::vector<std::string> testUrls = {
        "http://192.168.15.17:8080/gamepad",
        "http://127.0.0.1:8080/gamepad",
        "http://10.0.0.1:8080/gamepad",
        "http://172.16.42.1:8080/gamepad",
        "http://" + xc::platform::localIPv4() + ":8080/gamepad",
        "http://psbox.local:8080/gamepad",
        "http://192.168.100.254:8080/gamepad?player=1&layout=custom_studio_v1"
    };

    xc::ui::Canvas testCanvas(1200, 800);
    for (const auto& url : testUrls) {
        testCanvas.clear(0);
        xc::ui::Rect box = xc::ui::drawQr(testCanvas, url, 1000, 50, 300, qrcodegen_Ecc_LOW);
        CHECK(box.w > 0 && box.h > 0);
        CHECK(box.w == box.h);
        CHECK(box.x + box.w == 1000);

        // Verify independent QR encoder output matches canvas
        uint8_t qrBuf[qrcodegen_BUFFER_LEN_MAX], tmpBuf[qrcodegen_BUFFER_LEN_MAX];
        bool ok = qrcodegen_encodeText(url.c_str(), tmpBuf, qrBuf, qrcodegen_Ecc_LOW,
                                       qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                       qrcodegen_Mask_AUTO, true);
        CHECK(ok);
        int n = qrcodegen_getSize(qrBuf);
        CHECK(n >= 21);
        int mod = 300 / (n + 2);
        CHECK(mod > 0);

        // Check top-left finder pattern corner module at (0, 0)
        CHECK(qrcodegen_getModule(qrBuf, 0, 0));
        int ox = box.x + 20 + mod;
        int oy = box.y + 20 + mod;
        uint32_t modulePixel = testCanvas.data()[(oy + mod / 2) * testCanvas.width() + (ox + mod / 2)];
        CHECK(xc::ui::alphaOf(modulePixel) == 255);
        // Finder pattern module is drawn with kBg = rgba(14, 14, 14)
        CHECK(modulePixel == xc::ui::rgba(14, 14, 14));

        // Check quiet zone around the QR code (at ox - mod/2, oy - mod/2) is white
        uint32_t quietPixel = testCanvas.data()[(oy - mod / 2) * testCanvas.width() + (ox - mod / 2)];
        CHECK(quietPixel == xc::ui::rgba(255, 255, 255));
    }
}

static void testMissingFont() {
    ui::Font font;
    CHECK(!font.load("/nonexistent/Inter-Regular.ttf") && !font.loaded());
    ui::Canvas c(64, 32);
    c.clear(ui::rgba(1, 2, 3));
    CHECK(font.measure("Hello", 24) == 0);
    CHECK(font.draw(c, "Hello", 5, 4, 24, ui::rgba(255, 255, 255)) == 5);
    CHECK(c.data()[5 * 64 + 10] == ui::rgba(1, 2, 3));
    CHECK(font.centeredY(10, 40, 24) == 10 && font.lineHeight(24) == 24);
    CHECK(font.fit("Hello", 24, 100) == "Hello");
    CHECK(font.wrap("Hello world", 24, 100, 2).size() == 1);
}

// Settings' rows with the capabilities: all of them, in the same order and
// groups as ever, on the PS5; the desktop's hide what can't work there.

static void testVisibleSettingsRows() {
    using ui::SettingsRowPos;
    auto ids = [](const std::vector<SettingsRowPos>& v) {
        std::vector<int> out;
        for (const auto& r : v) out.push_back(r.row);
        return out;
    };
    auto groups = [](const std::vector<SettingsRowPos>& v) {
        std::vector<bool> out;
        for (const auto& r : v) out.push_back(r.groupStart);
        return out;
    };
    const ui::UiCaps ps5;
    auto all = ui::visibleSettingsRows(ps5);
    CHECK((ids(all) == std::vector<int>{0, 28, ui::kReduceMotionSetting, ui::kAccountCenterSetting, 18, 29, ui::kLoftMusicVolumeSetting, ui::kVoiceVolumeSetting, 24, 25, ui::kAutoReconnectSetting, 22, 1, 20, 9, 26, 10, 14, 12, 3, 15, ui::kVibrationSetting, 4, 21, 5, 6, 16, 19, 7, 23}));
    CHECK((groups(all) == std::vector<bool>{false, false, false, false, false, false, false, false, false, false, false, false, true, false, false, false, false, true, false, false, false, false, false, false, false, false, false, true, false, true}));
    ui::UiCaps pc;
    pc.lightBar = pc.triggerRumble = pc.adaptiveTriggers = pc.gyro = pc.touchpad = false;
    pc.upscalers = pc.sharpen = pc.deband = pc.highRefresh = pc.console = pc.selfUpdate = pc.trophies = false;
    pc.openUrl = true;
    auto desk = ui::visibleSettingsRows(pc);
    CHECK((ids(desk) == std::vector<int>{0, 28, ui::kReduceMotionSetting, ui::kAccountCenterSetting, 18, 29, ui::kLoftMusicVolumeSetting, ui::kVoiceVolumeSetting, ui::kAutoReconnectSetting, 22, 1, 20, 26, 10, 14, 12, 3, ui::kVibrationSetting, 5, 16, 19, 7, 23}));
    CHECK((groups(desk) == std::vector<bool>{false, false, false, false, false, false, false, false, false, false, true, false, false, false, true, false, false, false, false, false, true, false, true}));
    // The desktop app's window: Display mode after the resolution, in the stream's group.
    ui::UiCaps win = pc;
    win.desktopWindow = true;
    auto w = ui::visibleSettingsRows(win);
    CHECK((ids(w) == std::vector<int>{0, 28, ui::kReduceMotionSetting, ui::kAccountCenterSetting, 18, 29, ui::kLoftMusicVolumeSetting, ui::kVoiceVolumeSetting, ui::kAutoReconnectSetting, 22, 1, 20, 13, 26, 10, 14, 12, 3, ui::kVibrationSetting, 5, 16, 19, 7, 23}));
    CHECK((groups(w) == std::vector<bool>{false, false, false, false, false, false, false, false, false, false, true, false, false, false, false, true, false, false, false, false, false, true, false, true}));
    // Xbox-only rows {2, 8, 17, 27} now live inside Account Center; when Xbox is disconnected, trophy rows {24, 25} are hidden while kAccountCenterSetting stays visible.
    {
        auto noXbox = ids(ui::visibleSettingsRows(ps5, false));
        for (int hiddenRow : {2, 8, 17, 24, 25, 27}) {
            CHECK(std::find(noXbox.begin(), noXbox.end(), hiddenRow) == noXbox.end());
        }
        CHECK(std::find(noXbox.begin(), noXbox.end(), ui::kAccountCenterSetting) != noXbox.end());
    }
    auto deskIds = ids(desk);
    CHECK(std::find(deskIds.begin(), deskIds.end(), 24) == deskIds.end());
    CHECK(std::find(deskIds.begin(), deskIds.end(), 25) == deskIds.end());
    auto allIds = ids(all);
    CHECK(std::find(allIds.begin(), allIds.end(), 24) != allIds.end());
    CHECK(std::find(allIds.begin(), allIds.end(), 25) != allIds.end());
    CHECK(ui::settingsRowPosition(pc, 24) == -1);
    CHECK(ui::settingsRowPosition(pc, 25) == -1);
    ui::UiCaps xbox = pc;  // an Xbox pad: impulse triggers, no light bar
    xbox.triggerRumble = true;
    auto x = ids(ui::visibleSettingsRows(xbox));
    CHECK(std::find(x.begin(), x.end(), 4) != x.end() && std::find(x.begin(), x.end(), 6) == x.end());
    // PS4 console UI caps: DualShock 4 (touchpad/gyro/lightbar, no adaptive triggers) and no PS5 display features (120Hz, FSR1, deband).
    ui::UiCaps ps4;
    ps4.console = true;
    ps4.openUrl = false;
    ps4.selfUpdate = false;
    ps4.desktopWindow = false;
    ps4.lightBar = true;
    ps4.gyro = true;
    ps4.touchpad = true;
    ps4.triggerRumble = false;
    ps4.adaptiveTriggers = false;
    ps4.upscalers = false;
    ps4.sharpen = false;
    ps4.deband = false;
    ps4.highRefresh = false;
    auto ps4Rows = ids(ui::visibleSettingsRows(ps4));
    CHECK(std::find(ps4Rows.begin(), ps4Rows.end(), 24) != ps4Rows.end());
    CHECK(std::find(ps4Rows.begin(), ps4Rows.end(), 25) != ps4Rows.end());
    CHECK(std::find(ps4Rows.begin(), ps4Rows.end(), 9) == ps4Rows.end());
    CHECK(std::find(ps4Rows.begin(), ps4Rows.end(), 4) == ps4Rows.end());
    CHECK(std::find(ps4Rows.begin(), ps4Rows.end(), 21) == ps4Rows.end());
    CHECK(std::find(ps4Rows.begin(), ps4Rows.end(), 6) != ps4Rows.end());
    CHECK(std::find(ps4Rows.begin(), ps4Rows.end(), 15) != ps4Rows.end());
    auto ps4Game = ids(ui::visibleGameSettingsRows(ps4, true, true));
    CHECK(std::find(ps4Game.begin(), ps4Game.end(), 1) == ps4Game.end());
    CHECK(std::find(ps4Game.begin(), ps4Game.end(), 2) == ps4Game.end());
    CHECK(std::find(ps4Game.begin(), ps4Game.end(), 3) == ps4Game.end());
    CHECK(std::find(ps4Game.begin(), ps4Game.end(), 6) == ps4Game.end());
    CHECK(std::find(ps4Game.begin(), ps4Game.end(), 8) == ps4Game.end());
    CHECK(std::find(ps4Game.begin(), ps4Game.end(), 13) != ps4Game.end());
    // A game's settings.
    CHECK((ids(ui::visibleGameSettingsRows(ps5, true, false)) == std::vector<int>{0, 4, 8, 15, 14, 18, 1, 2, 3, 5, 6, 16, 7, 12, 11, 9, 10}));
    CHECK((ids(ui::visibleGameSettingsRows(ps5, true, true)) == std::vector<int>{0, 4, 8, 15, 14, 18, 1, 2, 3, 5, 6, 16, 7, 12, 11, 13, 9, 10}));
    CHECK((groups(ui::visibleGameSettingsRows(ps5, true, true)) ==
           std::vector<bool>{false, true, false, false, false, false, true, false, false, true, false, false, false, false, false, false, false, true}));
    CHECK((ids(ui::visibleGameSettingsRows(ps5, false)) == std::vector<int>{0, 4, 8, 15, 14, 18, 1, 2, 3, 5, 6, 16, 7, 12, 11, 9}));
    ui::UiCaps noTouch = ps5;
    noTouch.touchpad = false;
    CHECK((ids(ui::visibleGameSettingsRows(noTouch, true, true)) == std::vector<int>{0, 4, 8, 15, 14, 18, 1, 2, 3, 5, 6, 16, 7, 12, 11, 9, 10}));
    auto game = ui::visibleGameSettingsRows(pc, false);
    CHECK((ids(game) == std::vector<int>{0, 4, 15, 14, 5, 7, 11, 9}));
    CHECK((groups(game) == std::vector<bool>{false, true, false, false, true, false, false, false}));
    // How far down the autoplay tests walk to each row (autoplay.cpp's downsTo).
    CHECK(ui::settingsRowPosition(ps5, 28) == 1);
    CHECK(ui::settingsRowPosition(ps5, ui::kAccountCenterSetting) == 3);
    CHECK(ui::settingsRowPosition(ps5, 24) == 8);
    CHECK(ui::settingsRowPosition(ps5, 25) == 9);
    CHECK(ui::settingsRowPosition(ps5, 27) == -1 && ui::settingsRowPosition(ps5, 1) == 12 && ui::settingsRowPosition(ps5, 3) == 19);
    CHECK(ui::settingsRowPosition(ps5, 16) == 26);
    CHECK(ui::settingsRowPosition(ps5, 5) == 24 && ui::settingsRowPosition(ps5, 6) == 25);
    CHECK(ui::settingsRowPosition(ps5, 12) == 18 && ui::settingsRowPosition(ps5, 14) == 17);
    CHECK(ui::settingsRowPosition(ps5, 22) == 11);
    CHECK(ui::settingsRowPosition(ps5, 7) == 28 && ui::settingsRowPosition(ps5, 19) == 27 && ui::settingsRowPosition(ps5, 2) == -1);
    CHECK(ui::settingsRowPosition(ps5, 21) == 23);
    CHECK(ui::settingsRowPosition(pc, 5) == 18 && ui::settingsRowPosition(pc, 6) == -1 && ui::settingsRowPosition(pc, 4) == -1);
    // macOS 26+ Smooth Motion row stays hidden everywhere else and sits between FPS Limit (26) and Bitrate Cap (10) when supported.
    CHECK(ui::settingsRowPosition(ps5, 30) == -1);
    CHECK(ui::settingsRowPosition(pc, 30) == -1);
    CHECK(ui::settingsRowPosition(win, 30) == -1);
    CHECK(ui::settingsRowPosition(ps4, 30) == -1);
    ui::UiCaps mac26 = win;
    mac26.frameInterpolation = true;
    auto macRows = ui::visibleSettingsRows(mac26);
    CHECK((ids(macRows) == std::vector<int>{0, 28, ui::kReduceMotionSetting, ui::kAccountCenterSetting, 18, 29, ui::kLoftMusicVolumeSetting, ui::kVoiceVolumeSetting, ui::kAutoReconnectSetting, 22, 1, 20, 13, 26, 30, 10, 14, 12, 3, ui::kVibrationSetting, 5, 16, 19, 7, 23}));
    CHECK((groups(macRows) == std::vector<bool>{false, false, false, false, false, false, false, false, false, false, true, false, false, false, false, false, true, false, false, false, false, false, true, false, true}));
}

// The controller's glyphs by pad kind (ui/pad_glyphs.h).

static void testPadGlyphs() {
    using input::PadKind;
    using ui::GlyphStyle;
    using ui::PadButton;
    CHECK(ui::glyphStyleFor(PadKind::DualSense) == GlyphStyle::PlayStation);
    CHECK(ui::glyphStyleFor(PadKind::DualShock4) == GlyphStyle::PlayStation);
    CHECK(ui::glyphStyleFor(PadKind::None) == GlyphStyle::PlayStation);
    CHECK(ui::glyphStyleFor(PadKind::Xbox) == GlyphStyle::Xbox);
    CHECK(ui::glyphStyleFor(PadKind::Switch) == GlyphStyle::Switch);
    CHECK(ui::glyphStyleFor(PadKind::Generic) == GlyphStyle::Xbox);
    // The PS5's pads, whatever the desktop shows.
    CHECK(ui::glyphStyleFor(input::anyPadCaps().kind) == GlyphStyle::PlayStation);  // null backend: no pad
    const PadButton all[] = {PadButton::Cross, PadButton::Circle, PadButton::Square, PadButton::Triangle,
                             PadButton::Options, PadButton::Touchpad, PadButton::L1, PadButton::R1,
                             PadButton::L2, PadButton::R2, PadButton::L3, PadButton::R3};
    std::string ps, xb;
    for (PadButton b : all) {
        ps += std::string(ui::buttonName(GlyphStyle::PlayStation, b)) + ",";
        xb += std::string(ui::buttonName(GlyphStyle::Xbox, b)) + ",";
    }
    CHECK(ps == "Cross,Circle,Square,Triangle,Options,Touchpad,L1,R1,L2,R2,L3,R3,");
    CHECK(xb == "A,B,X,Y,Menu,View,LB,RB,LT,RT,LS,RS,");
    // Xbox letters: A green, B red, X blue, Y yellow; no colour off the face.
    ui::Color a = ui::faceColor(GlyphStyle::Xbox, PadButton::Cross), b = ui::faceColor(GlyphStyle::Xbox, PadButton::Circle);
    CHECK(a != b && a != 0 && b != 0);
    CHECK(ui::faceColor(GlyphStyle::Xbox, PadButton::L1) == 0);
    CHECK(ui::faceColor(GlyphStyle::PlayStation, PadButton::Cross) == ui::rgba(124, 178, 232));
    CHECK(ui::faceColor(GlyphStyle::Xbox, PadButton::Cross) == ui::rgba(84, 178, 58));
    CHECK(ui::faceColor(GlyphStyle::Xbox, PadButton::Triangle) == ui::rgba(236, 184, 30));
}

// The desktop app's in-app notices (platform/toasts.h).

static void testDesktopSearchAndTextInput() {
    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);

    // Desktop Search & text input
    app.showHome();
    ui::NavInput tri;
    tri.triangle = true;
    app.handle(tri); // opens search
    CHECK(app.wantsTextInput());

    app.typeText("Fortnite");
    CHECK(app.searchQuery() == "Fortnite");

    // Test backspace / delete
    app.typeText("\b");
    CHECK(app.searchQuery() == "Fortnit");

    // Close search
    ui::NavInput back;
    back.back = true;
    app.handle(back);
    CHECK(!app.wantsTextInput());
}

static void testM3PlatformAndBitrateUi() {
    // 1. Platform detection helpers on host (Linux)
    CHECK(!platform::isPS4());
    CHECK(!platform::isPS5());
    CHECK(!platform::platformName().empty());

    // 2. WebServer /api/settings exposes platform flags even without custom hooks
    {
        app::WebServer srv;
        auto res = srv.handleRequest("GET", "/api/settings?token=" + srv.sessionToken(), "");
        CHECK(res.status == 200);
        auto j = json::parse(res.body);
        CHECK(j && j->isObject());
        CHECK((*j).has("platform") && !(*j)["platform"].str().empty());
        CHECK((*j).has("isPS4") && (*j)["isPS4"].asBool() == platform::isPS4());
        CHECK((*j).has("isPS5") && (*j)["isPS5"].asBool() == platform::isPS5());

        // HTML hides OneFamily toggle unless PS4, rounds FPS/QP, and marks > 15 Mbps experimental
        auto htmlRes = srv.handleRequest("GET", "/", "");
        CHECK(htmlRes.status == 200);
        CHECK(htmlRes.body.find("id=\"rowUsbControllers\" style=\"display:none;\"") != std::string::npos);
        CHECK(htmlRes.body.find("rowUsb.style.display = s.isPS4 ? 'flex' : 'none'") != std::string::npos);
        CHECK(htmlRes.body.find("Math.round(fps)") != std::string::npos);
        CHECK(htmlRes.body.find("Math.round(qp)") != std::string::npos);
        // The controller's settings and the gyro live under Mapeamento; the current game's tab only reads.
        CHECK(htmlRes.body.find("id=\"subRemapGyro\"") != std::string::npos);
        CHECK(htmlRes.body.find("onclick=\"saveControllerSettings()\"") != std::string::npos);
        CHECK(htmlRes.body.find("sendStreamParam('") == std::string::npos);
        CHECK(htmlRes.body.find("max=\"76\" step=\"1\"") != std::string::npos);
        CHECK(htmlRes.body.find("Automático:") != std::string::npos);
        CHECK(htmlRes.body.find("5–75 Mbps:") != std::string::npos);
    }

    // 3. Bitrate labels & description cover 5..75 Mbps (1 Mbps steps) + Auto (no Unlimited)
    {
        ui::setLanguage(ui::Language::PortugueseBR);
        CHECK(ui::StreamMenu::formatBitrateLabel(0) == "Automático");
        CHECK(ui::StreamMenu::formatBitrateLabel(-1) == "Automático");
        CHECK(ui::StreamMenu::formatBitrateLabel(5) == "5 Mbps");
        CHECK(ui::StreamMenu::formatBitrateLabel(22) == "22 Mbps");
        CHECK(ui::StreamMenu::formatBitrateLabel(75) == "75 Mbps");
        std::string descPt = ui::tr(ui::Str::SettingDescBitrateCap);
        CHECK(descPt.find("Automático") != std::string::npos);
        CHECK(descPt.find("75 Mbps") != std::string::npos);
        ui::setLanguage(ui::Language::English);
        CHECK(ui::StreamMenu::formatBitrateLabel(0) == "Automatic");
        CHECK(ui::StreamMenu::formatBitrateLabel(-1) == "Automatic");
        CHECK(ui::StreamMenu::formatBitrateLabel(25) == "25 Mbps");
        CHECK(ui::StreamMenu::formatBitrateLabel(75) == "75 Mbps");
    }
}

static void testM4DebugNoticesExterminationAndToasts() {
    // 1. Verify localized strings for M4 exist and have content across all 6 languages
    for (int l = 0; l < static_cast<int>(ui::Language::Count); ++l) {
        ui::setLanguage(static_cast<ui::Language>(l));
        CHECK(std::strlen(ui::tr(ui::Str::SettingsSavedToast)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GameSettingsSavedToast)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::SecureConnUnavailableToast)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::TelemetryOnToast)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::TelemetryOffToast)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::MicMutedToast)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::MicUnmutedToast)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroCalibrationTitle)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroCalibratingPrompt)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroCalibratedSuccess)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroCalibratedFailed)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroCalibrateAction)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroSensorPos)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroGameOutput)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroSensitivityIntensity)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroYawSensitivity)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroPitchSensitivity)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroCalibration)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroDemoMode)) > 0);
        CHECK(std::strlen(ui::tr(ui::Str::GyroTestHelp)) > 0);
    }

    // 2. Gyro options and labels must not contain engineering/debug jargon (e.g. "Pad 0", "120 Hz")
    {
        ui::setLanguage(ui::Language::PortugueseBR);
        std::string cal = ui::tr(ui::Str::GyroCalibrateAction);
        std::string yaw = ui::trf(ui::Str::GyroYawSens, "100");
        std::string pitch = ui::trf(ui::Str::GyroPitchSens, "100");
        std::string prog = ui::trf(ui::Str::GyroCalibratingProgress, "10/100");
        std::vector<std::string> opts = {cal, yaw, pitch, prog};
        for (const auto& opt : opts) {
            CHECK(opt.find("Pad 0") == std::string::npos);
            CHECK(opt.find("pad 0") == std::string::npos);
            CHECK(opt.find("120 Hz") == std::string::npos);
            CHECK(opt.find("rotational variance") == std::string::npos);
        }
        CHECK(cal == "Calibrar Giroscópio");
    }

    // 3. Toasts queue integration with platform::notify
    {
        platform::enableToasts(true);
        platform::toasts().clear();
        platform::notify("Test In-App Toast");
        auto vis = platform::toasts().visible(platform::nowMs());
        CHECK(!vis.empty());
        CHECK(vis.back() == "Test In-App Toast");
    }
}

static void testAndroidM5QualityAndUxRefinements() {
    // 1. Settings default touchOverlayMode invariant: must be 0 (Auto)
    {
        xc::app::Settings s;
        CHECK(s.touchOverlayMode == 0);
    }

    // 2. Controller inUse threshold and Nexus button responsiveness (R1)
    {
        xc::input::ControllerState s{};
        CHECK(!xc::input::inUse(s));

        // Nexus / Xbox guide button must trigger inUse
        s.btnNexus = true;
        CHECK(xc::input::inUse(s));
        s.btnNexus = false;

        // Stick deflection: 0.10f is within deadzone noise, 0.16f triggers inUse
        s.leftStickX = 0.10f;
        CHECK(!xc::input::inUse(s));
        s.leftStickX = 0.16f;
        CHECK(xc::input::inUse(s));
        s.leftStickX = 0.0f;

        s.rightStickY = -0.16f;
        CHECK(xc::input::inUse(s));
        s.rightStickY = 0.0f;

        // Triggers deflection: 0.10f is noise, 0.16f triggers inUse
        s.triggerL2 = 0.10f;
        CHECK(!xc::input::inUse(s));
        s.triggerL2 = 0.16f;
        CHECK(xc::input::inUse(s));
        s.triggerL2 = 0.0f;
    }

    // 3. TouchLayout serialization and TouchLayoutStudio (R4)
    {
        xc::ui::TouchLayout def = xc::ui::defaultTouchLayout();
        CHECK(def.leftStick.x == 250.0f);
        CHECK(def.leftStick.y == 545.0f);
        CHECK(def.rightStick.x == 1355.0f);
        CHECK(def.rightStick.y == 825.0f);
        CHECK(def.dpad.x == 520.0f);
        CHECK(def.dpad.y == 830.0f);
        CHECK(def.btnA.x == 1655.0f);
        CHECK(def.btnA.y == 685.0f);
        CHECK(def.btnB.x == 1765.0f);
        CHECK(def.btnB.y == 575.0f);
        CHECK(def.btnX.x == 1545.0f);
        CHECK(def.btnX.y == 575.0f);
        CHECK(def.btnY.x == 1655.0f);
        CHECK(def.btnY.y == 465.0f);

        // Test JSON round-trip of custom layout
        xc::ui::TouchLayout custom = def;
        custom.leftStick.x = 300.0f;
        custom.leftStick.y = 600.0f;
        custom.btnA.x = 1700.0f;
        custom.btnA.y = 720.0f;

        std::string testPath = "/tmp/test_touch_layout.json";
        CHECK(xc::ui::saveTouchLayout(testPath, custom));

        xc::ui::TouchLayout loaded;
        CHECK(xc::ui::loadTouchLayout(testPath, loaded));
        CHECK(loaded.leftStick.x == 300.0f);
        CHECK(loaded.leftStick.y == 600.0f);
        CHECK(loaded.btnA.x == 1700.0f);
        CHECK(loaded.btnA.y == 720.0f);
        CHECK(loaded.dpad.x == 520.0f); // Unmodified retains original
        std::remove(testPath.c_str());
    }

    // 4. TouchPadOverlay Studio state machine and reset
    {
        xc::ui::Fonts dummyFonts;
        xc::ui::TouchPadOverlay overlay(dummyFonts);
        CHECK(!overlay.isLayoutStudioActive());

        overlay.openLayoutStudio();
        CHECK(overlay.isLayoutStudioActive());
        CHECK(overlay.isVisible());

        // Modify layout
        xc::ui::TouchLayout mod = overlay.layout();
        mod.dpad.x = 400.0f;
        mod.dpad.y = 700.0f;
        overlay.setLayout(mod);
        CHECK(overlay.layout().dpad.x == 400.0f);

        // Reset to default
        overlay.resetToDefaultLayout();
        CHECK(overlay.layout().dpad.x == 520.0f);

        overlay.closeLayoutStudio();
        CHECK(!overlay.isLayoutStudioActive());
    }

    // 5. StreamMenu touch toggle, studio action, and tab consolidation (R2 & R3)
    {
        xc::ui::Fonts dummyFonts;
        xc::ui::StreamMenu menu(dummyFonts);

        // Touch overlay enabled by default
        CHECK(menu.touchOverlayEnabled());
        menu.setTouchOverlayEnabled(false);
        CHECK(!menu.touchOverlayEnabled());
        menu.setTouchOverlayEnabled(true);

        // Leave item is at the end of Item enum
        CHECK(xc::ui::StreamMenu::Leave == xc::ui::StreamMenu::ItemCount - 1);

        // Tab placement checks
#if defined(__ANDROID__)
        CHECK(menu.itemInTab(xc::ui::StreamMenu::TouchOverlayItem, xc::ui::MenuTab::General));
        CHECK(menu.itemInTab(xc::ui::StreamMenu::TouchInvertSticksItem, xc::ui::MenuTab::General));
        CHECK(menu.itemInTab(xc::ui::StreamMenu::TouchLayoutStudioItem, xc::ui::MenuTab::General));
        CHECK(menu.itemInTab(xc::ui::StreamMenu::MicMuteItem, xc::ui::MenuTab::General));
        CHECK(menu.itemInTab(xc::ui::StreamMenu::Leave, xc::ui::MenuTab::General));
        // Guitar lane items must NEVER show outside MenuTab::Guitar (preventing duplicate 'Sair do jogo')
        for (int it = xc::ui::StreamMenu::GuitarLane0; it <= xc::ui::StreamMenu::GuitarReset; ++it) {
            CHECK(!menu.itemInTab(it, xc::ui::MenuTab::General));
            CHECK(!menu.itemShown(it));
        }
#else
        CHECK(menu.itemInTab(xc::ui::StreamMenu::TouchOverlayItem, xc::ui::MenuTab::General));
        CHECK(menu.itemInTab(xc::ui::StreamMenu::TouchInvertSticksItem, xc::ui::MenuTab::General));
        CHECK(menu.itemInTab(xc::ui::StreamMenu::TouchLayoutStudioItem, xc::ui::MenuTab::General));
        CHECK(menu.itemInTab(xc::ui::StreamMenu::MicMuteItem, xc::ui::MenuTab::General));
        CHECK(menu.itemInTab(xc::ui::StreamMenu::Leave, xc::ui::MenuTab::General));
        // On non-Android, itemShown returns false for touch items
        CHECK(!menu.itemShown(xc::ui::StreamMenu::TouchOverlayItem));
        CHECK(!menu.itemShown(xc::ui::StreamMenu::TouchInvertSticksItem));
        CHECK(!menu.itemShown(xc::ui::StreamMenu::TouchLayoutStudioItem));
        CHECK(!menu.itemShown(xc::ui::StreamMenu::MicMuteItem));
#endif
    }

    // 6. TouchPadOverlay Stick Inversion and Always Off (Bug 3 & 4)
    {
        xc::ui::Fonts dummyFonts;
        xc::ui::TouchPadOverlay overlay(dummyFonts);
        xc::app::Settings s;
        s.touchOverlayMode = 0; // Auto-hide
        s.touchInvertSticks = false;
        overlay.setSettings(s);

        // Touch left stick: Down anchors the stick, Motion deflects downward (dy > 0)
        app::shell::TouchEvent evDown{app::shell::TouchEvent::Kind::Down, 1, 250.0f, 545.0f};
        CHECK(overlay.onTouch(evDown));
        app::shell::TouchEvent evMotionDown{app::shell::TouchEvent::Kind::Motion, 1, 250.0f, 600.0f};
        CHECK(overlay.onTouch(evMotionDown));
        // Default (invertSticks = false): dy > 0 -> leftStickY > 0 (+down)
        CHECK(overlay.state().leftStickY > 0.3f);

        // Toggle stick inversion
        overlay.setInvertSticks(true);
        CHECK(overlay.onTouch(evMotionDown));
        // Inverted: dy > 0 -> leftStickY < 0
        CHECK(overlay.state().leftStickY < -0.3f);

        // Release finger
        app::shell::TouchEvent evUp{app::shell::TouchEvent::Kind::Up, 1, 250.0f, 600.0f};
        CHECK(overlay.onTouch(evUp));

        // Disable touch overlay (Mode 2 = Always Off)
        s.touchOverlayMode = 2;
        overlay.setSettings(s);
        CHECK(!overlay.isVisible());
        // Touches on game buttons must be ignored when overlay is disabled
        app::shell::TouchEvent evBtnA{app::shell::TouchEvent::Kind::Down, 2, 1655.0f, 685.0f};
        CHECK(!overlay.onTouch(evBtnA));
        CHECK(!overlay.state().btnA);
        CHECK(!overlay.state().connected);
    }
}

static void testUiTouchDragVsTap() {
    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);

    // 1. Tap: finger down, small delta (< 16px), finger up -> activates without error
    app::shell::TouchEvent tapDown{app::shell::TouchEvent::Kind::Down, 1, 500.0f, 300.0f};
    app::shell::TouchEvent tapMove{app::shell::TouchEvent::Kind::Motion, 1, 504.0f, 302.0f}; // 4.5px < 16px
    app::shell::TouchEvent tapUp{app::shell::TouchEvent::Kind::Up, 1, 504.0f, 302.0f};

    app.onTouch(tapDown);
    app.onTouch(tapMove);
    app.onTouch(tapUp);

    // 2. Drag: finger down, delta > 16px -> engages scrolling
    app::shell::TouchEvent dragDown{app::shell::TouchEvent::Kind::Down, 2, 500.0f, 500.0f};
    app::shell::TouchEvent dragMove{app::shell::TouchEvent::Kind::Motion, 2, 500.0f, 400.0f}; // 100px drag
    app::shell::TouchEvent dragUp{app::shell::TouchEvent::Kind::Up, 2, 500.0f, 400.0f};

    app.onTouch(dragDown);
    app.onTouch(dragMove);
    app.onTouch(dragUp);
}

static void testSafeAreaBoxCalculation() {
    // Applying safe area insets: Left=120, Top=60, Right=80, Bottom=40
    display::gpu::setSafeAreaInsets(120, 60, 80, 40);
    display::gpu::setPresentationMode(display::gpu::DisplayPresentationMode::Standard);

    // TopScreenOnly mode (split vertical orientation / clamshell top screen)
    display::gpu::setPresentationMode(display::gpu::DisplayPresentationMode::TopScreenOnly);

    // Reset back to standard with 0 insets
    display::gpu::setSafeAreaInsets(0, 0, 0, 0);
    display::gpu::setPresentationMode(display::gpu::DisplayPresentationMode::Standard);
}

static void testMilestone1TouchOverlayCanvasAndHaptics() {
    // 1. Canvas alpha transparency & constructor default
    {
        ui::Canvas cDefault(32, 32);
        CHECK(cDefault.width() == 32 && cDefault.height() == 32);
        // Default constructor must initialize transparent (alpha == 0)
        for (int i = 0; i < 32 * 32; ++i) {
            CHECK(cDefault.data()[i] == 0u);
        }

        ui::Canvas cCustom(16, 16, ui::rgba(10, 20, 30, 80));
        CHECK(cCustom.data()[0] == ui::rgba(10, 20, 30, 80));

        cCustom.clearTransparent();
        CHECK(cCustom.data()[0] == 0u);

        cCustom.clearRgba(ui::rgba(100, 150, 200, 128));
        CHECK(cCustom.data()[0] == ui::rgba(100, 150, 200, 128));

        cCustom.clear(ui::rgba(0, 0, 0, 0));
        CHECK(cCustom.data()[0] == 0u); // clear() must preserve transparent alpha without forcing 0xFF

        // Source-over alpha blend onto transparent destination
        ui::Canvas cBlend(10, 10);
        cBlend.fillRect(ui::Rect{0, 0, 10, 10}, ui::rgba(255, 0, 0, 128));
        uint32_t px = cBlend.data()[0];
        CHECK((px >> 24) == 128);
        CHECK((px & 0xFF) == 255);
    }

    // 2. Ergonomic 8-Way Radial D-Pad hit-test and enlarged controls
    {
        ui::Fonts fonts;
        ui::TouchPadOverlay overlay(fonts);
        overlay.reset();

        constexpr float dpadCx = 520.0f, dpadCy = 830.0f;

        // 8 radial sectors around (520, 830) at radius = 80px (within [40..145])
        CHECK(overlay.hitTest(dpadCx + 80.0f, dpadCy) == ui::TouchControl::DpadRight);
        CHECK(overlay.hitTest(dpadCx + 60.0f, dpadCy + 60.0f) == ui::TouchControl::DpadDownRight);
        CHECK(overlay.hitTest(dpadCx, dpadCy + 80.0f) == ui::TouchControl::DpadDown);
        CHECK(overlay.hitTest(dpadCx - 60.0f, dpadCy + 60.0f) == ui::TouchControl::DpadDownLeft);
        CHECK(overlay.hitTest(dpadCx - 80.0f, dpadCy) == ui::TouchControl::DpadLeft);
        CHECK(overlay.hitTest(dpadCx - 60.0f, dpadCy - 60.0f) == ui::TouchControl::DpadUpLeft);
        CHECK(overlay.hitTest(dpadCx, dpadCy - 80.0f) == ui::TouchControl::DpadUp);
        CHECK(overlay.hitTest(dpadCx + 60.0f, dpadCy - 60.0f) == ui::TouchControl::DpadUpRight);

        // Deadzones
        CHECK(overlay.hitTest(dpadCx, dpadCy) == ui::TouchControl::None); // Center deadzone < 40px
        CHECK(overlay.hitTest(dpadCx + 25.0f, dpadCy) == ui::TouchControl::None); // Inner radius < 40px
        CHECK(overlay.hitTest(dpadCx, 1060.0f) == ui::TouchControl::None); // Outer radius > 145px

        // Enlarged ABXY diamond (r=78px hitbox)
        CHECK(overlay.hitTest(1655.0f, 685.0f) == ui::TouchControl::ButtonA);
        CHECK(overlay.hitTest(1765.0f, 575.0f) == ui::TouchControl::ButtonB);
        CHECK(overlay.hitTest(1545.0f, 575.0f) == ui::TouchControl::ButtonX);
        CHECK(overlay.hitTest(1655.0f, 465.0f) == ui::TouchControl::ButtonY);

        // Generous thumb reach coverage (±70px within 78px radius hitbox)
        CHECK(overlay.hitTest(1655.0f, 685.0f + 70.0f) == ui::TouchControl::ButtonA);
        CHECK(overlay.hitTest(1765.0f + 70.0f, 575.0f) == ui::TouchControl::ButtonB);
        CHECK(overlay.hitTest(1545.0f - 70.0f, 575.0f) == ui::TouchControl::ButtonX);
        CHECK(overlay.hitTest(1655.0f, 465.0f - 70.0f) == ui::TouchControl::ButtonY);

        // Enlarged Triggers (230x90) and Bumpers (230x84)
        CHECK(overlay.hitTest(100.0f, 150.0f) == ui::TouchControl::TriggerLT);
        CHECK(overlay.hitTest(100.0f, 250.0f) == ui::TouchControl::BumperLB);
        CHECK(overlay.hitTest(1700.0f, 150.0f) == ui::TouchControl::TriggerRT);
        CHECK(overlay.hitTest(1700.0f, 250.0f) == ui::TouchControl::BumperRB);

        // Pull tab zone
        CHECK(overlay.hitTest(50.0f, 50.0f) == ui::TouchControl::OverlayToggle);
    }

    // 3. Touch overlay settings wiring & persistence
    {
        app::Settings settings;
        settings.touchOverlayMode = 1; // Always On
        std::string tempPath = "/tmp/test_settings_m1.json";
        CHECK(settings.save(tempPath));

        app::Settings loaded;
        CHECK(loaded.load(tempPath));
        CHECK(loaded.touchOverlayMode == 1);
        std::remove(tempPath.c_str());

        ui::Fonts fonts;
        ui::TouchPadOverlay overlay(fonts);

        // Apply Always On mode (1)
        overlay.setSettings(settings);
        CHECK(overlay.overlayMode() == 1);
        CHECK(overlay.isVisible());
        CHECK(overlay.opacity() == 0.80f);

        // In Always On mode, even if physical controller is attached and active, overlay remains visible
        uint64_t t = 1000;
        for (int i = 0; i < 30; ++i) {
            overlay.update(t, true, true);
            t += 16;
        }
        CHECK(overlay.isVisible());
        CHECK(overlay.opacity() == 0.80f);

        // Apply Always Off mode (2)
        settings.touchOverlayMode = 2;
        overlay.setSettings(settings);
        CHECK(overlay.overlayMode() == 2);
        CHECK(!overlay.isVisible());
        CHECK(overlay.opacity() == 0.0f);

        // In Always Off mode, touch events are ignored
        app::shell::TouchEvent ev{app::shell::TouchEvent::Kind::Down, 1, 1655.0f, 685.0f};
        CHECK(!overlay.onTouch(ev));

        // Apply Auto mode (0)
        settings.touchOverlayMode = 0;
        overlay.setSettings(settings);
        CHECK(overlay.overlayMode() == 0);
    }

    // 4. Multi-touch 3-finger zero-pad input rollback & haptics contract
    {
        ui::Fonts fonts;
        ui::TouchPadOverlay overlay(fonts);
        overlay.reset();

        // Simulate finger 1 touching A and finger 2 touching B
        app::shell::TouchEvent f1{app::shell::TouchEvent::Kind::Down, 1, 1655.0f, 685.0f};
        app::shell::TouchEvent f2{app::shell::TouchEvent::Kind::Down, 2, 1765.0f, 575.0f};
        CHECK(overlay.onTouch(f1));
        CHECK(overlay.onTouch(f2));

        input::ControllerState sActive{};
        bool conn = false;
        app::virtualGamepadState(0, sActive, conn);
        CHECK(sActive.btnA);
        CHECK(sActive.btnB);

        // 3-finger cancellation: overlay.reset() + force-inject zero ControllerState
        overlay.reset();
        app::setVirtualGamepad(0, input::ControllerState{});

        input::ControllerState sReset{};
        app::virtualGamepadState(0, sReset, conn);
        CHECK(!sReset.btnA);
        CHECK(!sReset.btnB);
        CHECK(!sReset.btnX);
        CHECK(!sReset.btnY);
        CHECK(sReset.leftStickX == 0.0f && sReset.leftStickY == 0.0f);
        CHECK(sReset.rightStickX == 0.0f && sReset.rightStickY == 0.0f);

        // Verify HapticType enum and non-throwing triggerHaptic contract
        input::triggerHaptic(input::HapticType::Click);
        input::triggerHaptic(input::HapticType::Tick);
        input::triggerHaptic(input::HapticType::HeavyClick);
    }
}

static void testUiScalePersistenceAndMetrics() {
    // 1. Settings save / load roundtrip for uiScale (0 = Normal, 1 = Large, 2 = ExtraLarge)
    const std::string dir = "/tmp/xcloud-test-uiscale-" + std::to_string(::getpid());
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);
    const std::string path = dir + "/settings.json";

    for (int level : {0, 1, 2}) {
        app::Settings saved;
        saved.uiScale = level;
        CHECK(saved.save(path));

        app::Settings loaded;
        loaded.uiScale = (level == 0) ? 2 : 0;  // ensure load overwrites
        CHECK(loaded.load(path));
        CHECK(loaded.uiScale == level);

        ui::SettingsChoice choice = ui::choiceFromSettings(loaded);
        CHECK(choice.uiScale == level);
        app::Settings applied;
        ui::applyChoice(choice, applied);
        CHECK(applied.uiScale == level);
    }

    // Flexible parsing (int, float factor, string) and clamping
    CHECK(app::parseUiScale(json::Value(0), 2) == 0);
    CHECK(app::parseUiScale(json::Value(1), 0) == 1);
    CHECK(app::parseUiScale(json::Value(2), 0) == 2);
    CHECK(app::parseUiScale(json::Value(99), 0) == 2);
    CHECK(app::parseUiScale(json::Value(-5), 1) == 0);
    CHECK(app::parseUiScale(json::Value(1.15), 0) == 1);
    CHECK(app::parseUiScale(json::Value(1.30), 0) == 2);
    CHECK(app::parseUiScale(json::Value("normal"), 2) == 0);
    CHECK(app::parseUiScale(json::Value("large"), 0) == 1);
    CHECK(app::parseUiScale(json::Value("extra_large"), 0) == 2);
    CHECK(app::uiScaleFactor(0) == 1.0f);
    CHECK(app::uiScaleFactor(1) == 1.15f);
    CHECK(app::uiScaleFactor(2) == 1.30f);

    // 2. SettingsManager JSON sync and WebUI HTML exposure
    {
        auto& mgr = app::SettingsManager::instance();
        json::Value patch = json::Value::object();
        patch.set("uiScale", "extra_large");
        mgr.updateFromJson(patch, true);
        CHECK(mgr.get().uiScale == 2);
        patch.set("uiScale", 0);
        mgr.updateFromJson(patch, true);
        CHECK(mgr.get().uiScale == 0);
        const char* html = app::webServerIndexHtml();
        CHECK(html != nullptr && std::strstr(html, "selectUiScale") != nullptr);
    }

    // 3. FontSet::measure() and metrics across Normal (1.0f), Large (1.15f), ExtraLarge (1.30f)
    ui::FontSet baseline;
    CHECK(baseline.load("/nonexistent/psbox/fonts"));
    ui::FontSet scaled;
    CHECK(scaled.load("/nonexistent/psbox/fonts"));

    const std::string_view sample = "Settings Interface Scale 123";
    const int basePx = 24;
    const int baseW = baseline.regular.measure(sample, basePx);
    const int baseH = baseline.regular.lineHeight(basePx);
    CHECK(baseW > 0 && baseH > 0);

    // Normal (1.0f): exact parity with unscaled baseline
    scaled.setScale(app::uiScaleFactor(0));
    CHECK(scaled.scale() == 1.0f);
    CHECK(scaled.regular.scaledPx(basePx) == basePx);
    CHECK(scaled.scaleMetric(40) == 40);
    CHECK(scaled.regular.measure(sample, basePx) == baseW);
    CHECK(scaled.regular.lineHeight(basePx) == baseH);

    // Large (1.15f): strictly larger than Normal
    scaled.setScale(app::uiScaleFactor(1));
    CHECK(scaled.scale() == 1.15f);
    const int largeW = scaled.regular.measure(sample, basePx);
    const int largeH = scaled.regular.lineHeight(basePx);
    CHECK(scaled.regular.scaledPx(basePx) == 28);  // round(24 * 1.15) = 28
    CHECK(scaled.scaleMetric(40) == 46);           // round(40 * 1.15) = 46
    CHECK(largeW > baseW);
    CHECK(largeH > baseH);

    // ExtraLarge (1.30f): strictly larger than Large
    scaled.setScale(app::uiScaleFactor(2));
    CHECK(scaled.scale() == 1.30f);
    const int xlW = scaled.regular.measure(sample, basePx);
    const int xlH = scaled.regular.lineHeight(basePx);
    CHECK(scaled.regular.scaledPx(basePx) == 31);  // round(24 * 1.30) = 31
    CHECK(scaled.scaleMetric(40) == 52);           // round(40 * 1.30) = 52
    CHECK(xlW > largeW);
    CHECK(xlH > largeH);

    xc::fs::removeTree(dir);
}

static void testSettingsWrapAroundAndTouchButtons() {
    ui::Fonts fonts;
    CHECK(fonts.load("/nonexistent/psbox/fonts"));
    ui::ImageCache images([] {}, 1u << 20);

    // Verify wrap-around (top <-> bottom) on both PS5 caps and Desktop caps
    ui::UiCaps desktopCaps;
    desktopCaps.lightBar = desktopCaps.triggerRumble = desktopCaps.adaptiveTriggers = desktopCaps.gyro = desktopCaps.touchpad = false;
    desktopCaps.upscalers = desktopCaps.sharpen = desktopCaps.deband = desktopCaps.highRefresh = desktopCaps.console = desktopCaps.selfUpdate = desktopCaps.trophies = false;
    desktopCaps.openUrl = desktopCaps.desktopWindow = true;

    for (const ui::UiCaps& caps : {ui::UiCaps{}, desktopCaps}) {
        ui::AppUi app(fonts, images);
        app.setCaps(caps);
        app.setSettings(ui::SettingsChoice{});
        app.showHome();

        // Open Settings via Options button
        ui::NavInput openNav;
        openNav.options = true;
        openNav.nowMs = 100;
        app.handle(openNav);
        CHECK(app.screen() == ui::Screen::Settings);

        const auto rows = ui::visibleSettingsRows(caps);
        CHECK(!rows.empty());
        const int firstRow = rows.front().row;
        const int lastRow = rows.back().row;
        CHECK(app.settingsFocus() == firstRow);

        // Up on first item wraps to last item
        ui::NavInput upNav;
        upNav.up = true;
        upNav.nowMs = 200;
        app.handle(upNav);
        CHECK(app.settingsFocus() == lastRow);

        // Down on last item wraps back to first item
        ui::NavInput downNav;
        downNav.down = true;
        downNav.nowMs = 300;
        app.handle(downNav);
        CHECK(app.settingsFocus() == firstRow);

        // Walk down through every item and wrap back to first
        for (size_t i = 0; i < rows.size(); ++i) {
            ui::NavInput step;
            step.down = true;
            step.nowMs = 400 + static_cast<uint64_t>(i) * 50;
            app.handle(step);
        }
        CHECK(app.settingsFocus() == firstRow);
    }

    // On non-touchscreen platforms (Linux/PS5/Desktop), touch-only Settings gear and Back buttons are disabled
    if (!platform::hasTouchscreen()) {
        ui::AppUi app(fonts, images);
        app.setCaps(ui::UiCaps{});
        app.showHome();
        // Tap where the Android touch Settings gear button lives (top-right corner)
        app.onTouch(app::shell::TouchEvent{app::shell::TouchEvent::Kind::Down, 1, 1860.0f, 72.0f});
        app.onTouch(app::shell::TouchEvent{app::shell::TouchEvent::Kind::Up, 1, 1860.0f, 72.0f});
        CHECK(app.screen() == ui::Screen::Home);

        // Open Settings via Options, then tap where the Android touch Back button lives (kMargin=96, y=94..146)
        ui::NavInput openNav;
        openNav.options = true;
        openNav.nowMs = 200;
        app.handle(openNav);
        CHECK(app.screen() == ui::Screen::Settings);

        app.onTouch(app::shell::TouchEvent{app::shell::TouchEvent::Kind::Down, 1, 122.0f, 120.0f});
        app.onTouch(app::shell::TouchEvent{app::shell::TouchEvent::Kind::Up, 1, 122.0f, 120.0f});
        CHECK(app.screen() == ui::Screen::Settings);
    }
}

static void testXboxServicePlayErrorFormatting() {
    ui::Language prev = ui::language();
    ui::setLanguage(ui::Language::English);
    {
        std::string msg = ui::formatXboxServicePlayError(
            "the session failed: ContentOffline Type: ServiceError : Details Server allocation failed");
        CHECK(msg.find("Xbox Cloud Gaming") != std::string::npos);
        CHECK(msg.find("not PSBox") != std::string::npos);
    }
    {
        std::string msg = ui::formatXboxServicePlayError(
            "the session failed: Unknown Type: ServerError : InternalCode :-2147186503 : AddAndSignInUserV2Command failed");
        CHECK(msg.find("server-side error") != std::string::npos);
        CHECK(msg.find("xbox.com/play") != std::string::npos);
    }
    {
        std::string msg = ui::formatXboxServicePlayError("the game closed on the server (0x00000000)");
        CHECK(msg.find("0x00000000") != std::string::npos);
        CHECK(msg.find("Xbox server") != std::string::npos);
    }
    CHECK(ui::formatXboxServicePlayError("timed out connecting the stream").empty());
    CHECK(std::string(ui::tr(ui::Str::WakeFailed)).find("60 s") != std::string::npos);

    ui::setLanguage(ui::Language::PortugueseBR);
    {
        std::string msg = ui::formatXboxServicePlayError("ContentOffline");
        CHECK(msg.find("Xbox") != std::string::npos);
        CHECK(msg.find("PSBox") != std::string::npos);
    }
    ui::setLanguage(prev);
}

static void testWave6DisplayLayoutSafeAreaHandheldAndTouchTargets() {
    // 1. Display layout classification across desktop, ultrawide, and handheld resolutions
    {
        auto m = ui::classifyDisplayLayout(1920, 1080);
        CHECK(m.uiScaleDiv == 1);
        CHECK(!m.compact43);
        CHECK(!m.ultrawide);
        CHECK(!m.mobileLandscape);

        m = ui::classifyDisplayLayout(1280, 720);
        CHECK(m.uiScaleDiv == 1);
        CHECK(!m.compact43);
        CHECK(!m.ultrawide);
        CHECK(!m.mobileLandscape);

        m = ui::classifyDisplayLayout(1280, 800);
        CHECK(m.uiScaleDiv == 1);
        CHECK(!m.compact43);
        CHECK(!m.ultrawide);
        CHECK(!m.mobileLandscape);

        m = ui::classifyDisplayLayout(1024, 768);
        CHECK(m.uiScaleDiv == 1);
        CHECK(!m.compact43);
        CHECK(!m.ultrawide);
        CHECK(!m.mobileLandscape);

        m = ui::classifyDisplayLayout(640, 480);
        CHECK(m.uiScaleDiv == 2);
        CHECK(m.compact43);
        CHECK(!m.ultrawide);
        CHECK(!m.mobileLandscape);

        m = ui::classifyDisplayLayout(3440, 1440);
        CHECK(m.uiScaleDiv == 1);
        CHECK(!m.compact43);
        CHECK(m.ultrawide);
        CHECK(!m.mobileLandscape);

        m = ui::classifyDisplayLayout(960, 540);
        CHECK(m.uiScaleDiv == 2);
        CHECK(!m.compact43);
        CHECK(!m.ultrawide);
        CHECK(m.mobileLandscape);

        m = ui::classifyDisplayLayout(640, 360);
        CHECK(m.uiScaleDiv == 3);
        CHECK(!m.compact43);
        CHECK(!m.ultrawide);
        CHECK(m.mobileLandscape);

        m = ui::classifyDisplayLayout(0, 0);
        CHECK(m.uiScaleDiv == 1);
        CHECK(!m.compact43);
        CHECK(!m.ultrawide);
        CHECK(!m.mobileLandscape);
    }

    // 2. TV safe-area insets + parseSafeArea + Settings/SettingsManager round-trip
    {
        auto s0 = ui::computeSafeAreaInsets(1920, 1080, 0);
        CHECK(s0.left == 0);
        CHECK(s0.top == 0);
        CHECK(s0.right == 0);
        CHECK(s0.bottom == 0);

        auto s1 = ui::computeSafeAreaInsets(1920, 1080, 1);
        CHECK(s1.left == 48);
        CHECK(s1.top == 27);
        CHECK(s1.right == 48);
        CHECK(s1.bottom == 27);

        auto s2 = ui::computeSafeAreaInsets(1920, 1080, 2);
        CHECK(s2.left == 96);
        CHECK(s2.top == 54);
        CHECK(s2.right == 96);
        CHECK(s2.bottom == 54);

        auto sClampedLow = ui::computeSafeAreaInsets(1920, 1080, -3);
        CHECK(sClampedLow.left == 0);
        auto sClampedHigh = ui::computeSafeAreaInsets(1920, 1080, 9);
        CHECK(sClampedHigh.left == 96);
        auto sZero = ui::computeSafeAreaInsets(0, 1080, 2);
        CHECK(sZero.left == 0);

        CHECK(app::parseSafeArea(json::Value(int64_t{0})) == 0);
        CHECK(app::parseSafeArea(json::Value(int64_t{1})) == 1);
        CHECK(app::parseSafeArea(json::Value(int64_t{2})) == 2);
        CHECK(app::parseSafeArea(json::Value(2.5)) == 1);
        CHECK(app::parseSafeArea(json::Value(5.0)) == 2);
        CHECK(app::parseSafeArea(json::Value(0.025)) == 1);
        CHECK(app::parseSafeArea(json::Value(0.05)) == 2);
        CHECK(app::parseSafeArea(json::Value("0%")) == 0);
        CHECK(app::parseSafeArea(json::Value("2.5%")) == 1);
        CHECK(app::parseSafeArea(json::Value("5%")) == 2);
        CHECK(app::parseSafeArea(json::Value("large")) == 2);
        CHECK(app::parseSafeArea(json::Value("invalid"), 1) == 1);

        const std::string tmpPath = platform::dataDir() + "/test_wave6_safe_area.json";
        app::Settings saved;
        saved.safeArea = 2;
        CHECK(saved.save(tmpPath));
        app::Settings loaded;
        CHECK(loaded.load(tmpPath));
        CHECK(loaded.safeArea == 2);
        std::remove(tmpPath.c_str());

        ui::SettingsChoice c = ui::choiceFromSettings(loaded);
        CHECK(c.safeArea == 2);
        c.safeArea = 1;
        ui::applyChoice(c, loaded);
        CHECK(loaded.safeArea == 1);

        app::SettingsManager::instance().syncFrom(loaded);
        json::Value patch = json::Value::object();
        patch.set("safe_area", "5%");
        CHECK(app::SettingsManager::instance().updateFromJson(patch, true));
        CHECK(app::SettingsManager::instance().get().safeArea == 2);
        patch.set("safeArea", int64_t{0});
        CHECK(app::SettingsManager::instance().updateFromJson(patch, true));
        CHECK(app::SettingsManager::instance().get().safeArea == 0);
    }

    // 3. Cross-platform handheld DMI detection (Linux + Windows models)
    {
        CHECK(platform::handheldDmi("Valve", "Jupiter"));
        CHECK(platform::handheldDmi("VALVE", "Galileo"));
        CHECK(platform::handheldDmi("ASUSTeK COMPUTER INC.", "ROG Ally RC71L_RC71L"));
        CHECK(platform::handheldDmi("ASUSTeK COMPUTER INC.", "RC72L"));
        CHECK(platform::handheldDmi("LENOVO", "83E1"));
        CHECK(platform::handheldDmi("Lenovo", "Legion Go S"));
        CHECK(platform::handheldDmi("Micro-Star International Co., Ltd.", "Claw A1M"));
        CHECK(platform::handheldDmi("MSI", "MS-1T52"));
        CHECK(platform::handheldDmi("AYANEO", "AYANEO 2"));
        CHECK(platform::handheldDmi("GPD", "G1618-04"));
        CHECK(platform::handheldDmi("GPD", "WIN Mini"));

        CHECK(!platform::handheldDmi("ASUSTeK COMPUTER INC.", "PRIME B650-PLUS"));
        CHECK(!platform::handheldDmi("Dell Inc.", "OptiPlex 7090"));
        CHECK(!platform::handheldDmi("", ""));
    }

    // 4. TouchPadOverlay minimum >= 88 px logical hit target height for LB/RB/L3/R3
    {
        ui::Fonts fonts;
        ui::TouchPadOverlay overlay(fonts);
        overlay.setVisible(true);
        const ui::TouchLayout& lay = overlay.layout();

        // Bumpers LB/RB: 88 px tall starting at y
        CHECK(overlay.hitTest(lay.bumperLb.x + 115.0f, lay.bumperLb.y + 1.0f) == ui::TouchControl::BumperLB);
        CHECK(overlay.hitTest(lay.bumperLb.x + 115.0f, lay.bumperLb.y + 87.0f) == ui::TouchControl::BumperLB);
        CHECK(overlay.hitTest(lay.bumperRb.x + 115.0f, lay.bumperRb.y + 1.0f) == ui::TouchControl::BumperRB);
        CHECK(overlay.hitTest(lay.bumperRb.x + 115.0f, lay.bumperRb.y + 87.0f) == ui::TouchControl::BumperRB);

        // L3/R3: 88 px tall centered around 66 px visual button (y - 11 .. y + 77)
        CHECK(overlay.hitTest(lay.btnL3.x + 68.0f, lay.btnL3.y - 10.0f) == ui::TouchControl::ButtonL3);
        CHECK(overlay.hitTest(lay.btnL3.x + 68.0f, lay.btnL3.y + 76.0f) == ui::TouchControl::ButtonL3);
        CHECK(overlay.hitTest(lay.btnR3.x + 68.0f, lay.btnR3.y - 10.0f) == ui::TouchControl::ButtonR3);
        CHECK(overlay.hitTest(lay.btnR3.x + 68.0f, lay.btnR3.y + 76.0f) == ui::TouchControl::ButtonR3);
    }
}

static void testCanvasAndFontWebosPerfEquivalence() {
    auto pxAt = [](const ui::Canvas& c, int x, int y) -> uint32_t {
        return c.data()[static_cast<size_t>(y) * static_cast<size_t>(c.bufferWidth()) + static_cast<size_t>(x)];
    };

    // 1. Large-radius fillRect (Poker table scale: radius = 220) opaque and translucent
    {
        const ui::Color bg = ui::rgba(10, 20, 30, 255);
        ui::Canvas c(640, 520, bg);
        const ui::Rect r{40, 30, 560, 460};
        const ui::Color fillOpaque = ui::rgba(20, 120, 70, 255);
        c.fillRect(r, fillOpaque, 220);
        // Outer corner must remain untouched background
        CHECK(pxAt(c, r.x, r.y) == bg);
        CHECK(pxAt(c, r.x + r.w - 1, r.y + r.h - 1) == bg);
        // Center and middle-span edge pixels must match opaque fill
        CHECK(pxAt(c, r.x + r.w / 2, r.y + r.h / 2) == fillOpaque);
        CHECK(pxAt(c, r.x + r.w / 2, r.y + 10) == fillOpaque);
        CHECK(pxAt(c, r.x + 10, r.y + r.h / 2) == fillOpaque);

        // Translucent overlay (alpha < 255) over opaque background
        ui::Canvas ct(640, 520, bg);
        ct.fillRect(r, ui::rgba(210, 110, 10, 128), 220);
        CHECK(pxAt(ct, r.x, r.y) == bg);
        const uint32_t blended = pxAt(ct, r.x + r.w / 2, r.y + r.h / 2);
        const int br = static_cast<int>(blended & 0xFFu);
        const int bgc = static_cast<int>((blended >> 8) & 0xFFu);
        const int bb = static_cast<int>((blended >> 16) & 0xFFu);
        CHECK(std::abs(br - 110) <= 2);
        CHECK(std::abs(bgc - 65) <= 2);
        CHECK(std::abs(bb - 20) <= 2);
        CHECK((blended >> 24) == 255u);
    }

    // 2. strokeRect (radius = 0 and radius > 0)
    {
        const ui::Color bg = ui::rgba(0, 0, 0, 255);
        const ui::Color stroke = ui::rgba(240, 180, 60, 255);
        ui::Canvas c(200, 140, bg);
        c.strokeRect({20, 20, 100, 60}, stroke, 4, 0);
        CHECK(pxAt(c, 50, 21) == stroke);
        CHECK(pxAt(c, 50, 78) == stroke);
        CHECK(pxAt(c, 21, 50) == stroke);
        CHECK(pxAt(c, 118, 50) == stroke);
        CHECK(pxAt(c, 70, 50) == bg);

        ui::Canvas cr(200, 140, bg);
        cr.strokeRect({20, 20, 120, 80}, stroke, 4, 24);
        CHECK(pxAt(cr, 20, 20) == bg);        // rounded outside corner
        CHECK(pxAt(cr, 80, 21) == stroke);    // top straight span
        CHECK(pxAt(cr, 80, 98) == stroke);    // bottom straight span
        CHECK(pxAt(cr, 80, 60) == bg);        // hollow interior

        // Clipped unrounded strokeRect regression (TCG offscreen bottom/top/side overflow & sub-clip)
        {
            ui::Canvas cClip(48, 68, bg);
            cClip.strokeRect({7, 65, 34, 17}, stroke, 1, 0);
            CHECK(pxAt(cClip, 20, 65) == stroke);
            CHECK(pxAt(cClip, 7, 67) == stroke);
            CHECK(pxAt(cClip, 40, 67) == stroke);
            CHECK(pxAt(cClip, 20, 67) == bg);
            CHECK(pxAt(cClip, 6, 65) == bg);

            ui::Canvas cTop(48, 68, bg);
            cTop.strokeRect({7, -10, 34, 17}, stroke, 2, 0);
            CHECK(pxAt(cTop, 20, 5) == stroke);
            CHECK(pxAt(cTop, 20, 6) == stroke);
            CHECK(pxAt(cTop, 7, 0) == stroke);
            CHECK(pxAt(cTop, 40, 0) == stroke);
            CHECK(pxAt(cTop, 20, 0) == bg);

            ui::Canvas cSub(48, 68, bg);
            cSub.setClip({10, 10, 20, 20});
            cSub.strokeRect({4, 4, 32, 32}, stroke, 3, 0);
            cSub.strokeRect({12, 12, 16, 25}, stroke, 2, 0);
            for (int y = 0; y < 68; ++y) {
                for (int x = 0; x < 48; ++x) {
                    if (x < 10 || x >= 30 || y < 10 || y >= 30) {
                        CHECK(pxAt(cSub, x, y) == bg);
                    }
                }
            }
            CHECK(pxAt(cSub, 12, 12) == stroke);
            CHECK(pxAt(cSub, 19, 13) == stroke);
            CHECK(pxAt(cSub, 27, 25) == stroke);
            CHECK(pxAt(cSub, 19, 25) == bg);
        }
    }

    // 3. fillCircle (solid interior + AA edge), strokeCircle, and line
    {
        const ui::Color bg = ui::rgba(8, 12, 20, 255);
        const ui::Color col = ui::rgba(60, 200, 120, 255);
        ui::Canvas c(200, 200, bg);
        c.fillCircle(100.0f, 100.0f, 40.0f, col);
        CHECK(pxAt(c, 100, 100) == col);
        CHECK(pxAt(c, 130, 100) == col);
        CHECK(pxAt(c, 100, 130) == col);
        CHECK(pxAt(c, 100, 150) == bg);
        CHECK(pxAt(c, 50, 50) == bg);

        ui::Canvas sc(200, 200, bg);
        sc.strokeCircle(100.0f, 100.0f, 40.0f, 6.0f, col);
        CHECK(pxAt(sc, 100, 100) == bg);
        CHECK(pxAt(sc, 140, 100) == col);
        CHECK(pxAt(sc, 100, 60) == col);

        ui::Canvas lc(200, 200, bg);
        lc.line(20.0f, 20.0f, 180.0f, 180.0f, 6.0f, col);
        CHECK(pxAt(lc, 100, 100) == col);
        CHECK(pxAt(lc, 20, 180) == bg);
    }

    // 4. drawImage (opaque=true without and with rounded corners)
    {
        const ui::Color bg = ui::rgba(5, 5, 10, 255);
        const ui::Color imgCol = ui::rgba(180, 90, 220, 255);
        ui::Image img;
        img.w = 64;
        img.h = 48;
        img.opaque = true;
        img.px.assign(static_cast<size_t>(img.w) * static_cast<size_t>(img.h), imgCol);

        ui::Canvas c(120, 100, bg);
        c.drawImage(img, 20, 20, 255, 0);
        CHECK(pxAt(c, 20, 20) == imgCol);
        CHECK(pxAt(c, 83, 67) == imgCol);
        CHECK(pxAt(c, 19, 20) == bg);

        ui::Canvas cr(120, 100, bg);
        cr.drawImage(img, 20, 20, 255, 12);
        CHECK(pxAt(cr, 20, 20) == bg);      // rounded corner clipped
        CHECK(pxAt(cr, 52, 44) == imgCol);  // middle span copied verbatim
        CHECK(pxAt(cr, 52, 22) == imgCol);  // top middle span
    }

    // 5. Font::wrap() O(N) path: multi-word wrapping, long single-word truncation, maxLines
    {
        ui::Fonts fonts;
        CHECK(fonts.load(platform::assetDir() + "/fonts"));
        const ui::Font& font = fonts.regular;
        const auto wrapped = font.wrap("one two three four five six seven eight", 20, 120, 4);
        CHECK(wrapped.size() >= 2);
        CHECK(wrapped.size() <= 4);
        for (const auto& ln : wrapped) {
            CHECK(font.measure(ln, 20) <= 120);
        }

        const auto capped = font.wrap("alpha beta gamma delta epsilon zeta eta theta", 20, 100, 2);
        CHECK(capped.size() == 2);

        const auto longWord = font.wrap("Supercalifragilisticexpialidocious", 20, 100, 2);
        CHECK(longWord.size() == 1);
        CHECK(!longWord[0].empty());
        CHECK(font.measure(longWord[0], 20) <= 100);
    }
}

static void testMultiProviderM4Ui() {
    const ui::Language prevLang = ui::language();
    // 1. Tab labels renamed in EN and non-empty across all languages
    ui::setLanguage(ui::Language::English);
    CHECK(std::string(ui::tr(ui::Str::TabGamePass)) == "Cloud Gaming");
    CHECK(std::string(ui::tr(ui::Str::YourGames)) == "Own Games");

    ui::Fonts fonts;
    CHECK(fonts.load(platform::assetDir() + "/fonts"));
    ui::ImageCache images([] {}, 4u << 20);
    ui::AppUi app(fonts, images);
    ui::Canvas canvas(1920, 1080);

    // 2. Onboarding screen: 2 diagonal split choices ONLY (Xbox left, GFN right — no skip/offline)
    {
        app.showOnboarding();
        CHECK(app.screen() == ui::Screen::Onboarding);
        app.render(canvas, 100);

        ui::NavInput accept;
        accept.accept = true;
        accept.nowMs = 110;
        CHECK(app.handle(accept).action == ui::Action::SignInXbox);

        ui::NavInput right;
        right.right = true;
        right.nowMs = 120;
        app.handle(right);
        accept.nowMs = 130;
        CHECK(app.handle(accept).action == ui::Action::SignInGfn);

        // Pressing right again stays clamped on GFN (no 3rd offline option)
        right.nowMs = 140;
        app.handle(right);
        accept.nowMs = 150;
        CHECK(app.handle(accept).action == ui::Action::SignInGfn);

        // Pressing left returns to Xbox
        ui::NavInput left;
        left.left = true;
        left.nowMs = 160;
        app.handle(left);
        accept.nowMs = 170;
        CHECK(app.handle(accept).action == ui::Action::SignInXbox);
    }

    // 3. Settings -> kAccountCenterSetting opens Account Center, setAccountStatus & actions
    {
        ui::AccountUiStatus st;
        st.xboxConnected = true;
        st.xboxNeedsReauth = true;
        st.xboxGamertag = "XboxHero";
        st.xboxSubscription = "Ultimate";
        st.gfnConnected = true;
        st.gfnNeedsReauth = false;
        st.gfnDisplayName = "GfnUser";
        st.gfnTier = "Free";
        st.gfnMaxSessionSeconds = 3600;
        st.psboxUserId = "psbox-abc";
        app.setAccountStatus(st);
        app.setGfnSettings("AUTO", "ALL");
        app.setGfnRegions({"LATAM South"});

        app.showHome();
        ui::NavInput opts;
        opts.options = true;
        opts.nowMs = 200;
        app.handle(opts);
        CHECK(app.screen() == ui::Screen::Settings);

        const auto rows = ui::visibleSettingsRows(ui::UiCaps{}, true);
        int steps = -1;
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].row == ui::kAccountCenterSetting) {
                steps = static_cast<int>(i);
                break;
            }
        }
        CHECK(steps >= 0);
        for (int i = 0; i < steps; ++i) {
            ui::NavInput down;
            down.down = true;
            down.nowMs = 210 + static_cast<uint64_t>(i);
            app.handle(down);
        }
        CHECK(app.settingsFocus() == ui::kAccountCenterSetting);

        ui::NavInput accept;
        accept.accept = true;
        accept.nowMs = 300;
        app.handle(accept);
        CHECK(app.screen() == ui::Screen::AccountCenter);
        app.render(canvas, 310);

        // The Xbox gamertag is authoritative. A local edit would be ignored.
        app.openOskDisplayName();
        CHECK(!app.wantsModalTextInput());
        CHECK(app.effectiveLoftDisplayName() == "XboxHero");
        // Symmetric 2-column Account Center when both connected:
        // Left column (Xbox): 10 (Region), 11 (LoginCountry), 12 (StoreCountry), 13 (CheckSignIn), 1 (SignOutXbox)
        // Right column (GFN): 2 (Reconnect), 5 (Login Provider), 3 (Server region), 4 (GFN Stores), 6 (SignOutGfn)
        ui::NavInput down, r1, l1, right, left;
        down.down = true;
        r1.r1 = true;
        l1.l1 = true;
        right.right = true;
        left.left = true;

        // Left/Right on a cycleable row (10) MUST switch columns freely instead of changing the value!
        right.nowMs = 315;
        CHECK(app.handle(right).action == ui::Action::None);
        accept.nowMs = 316;
        CHECK(app.handle(accept).action == ui::Action::SignInGfn);  // jumped to row 2 (GFN Reconnect)
        left.nowMs = 317;
        app.handle(left);  // back to row 10 (Xbox Region)

        // Walk down left column to row 1 (SignOutXbox): 4 downs from row 10
        for (int i = 0; i < 4; ++i) {
            down.nowMs = 320 + static_cast<uint64_t>(i);
            app.handle(down);
        }
        accept.nowMs = 330;
        CHECK(app.handle(accept).action == ui::Action::None);  // first press asks confirmation
        down.nowMs = 331;
        app.handle(down);  // moving away cancels confirmation
        app.handle(ui::NavInput{.up = true, .nowMs = 332});
        accept.nowMs = 333;
        CHECK(app.handle(accept).action == ui::Action::None);
        accept.nowMs = 334;
        CHECK(app.handle(accept).action == ui::Action::SignOutXbox);

        // Jump right via R1 to row 6 (SignOutGfn, last row in right column)
        r1.nowMs = 335;
        app.handle(r1);
        accept.nowMs = 340;
        CHECK(app.handle(accept).action == ui::Action::None);  // first press asks confirmation
        accept.nowMs = 341;
        CHECK(app.handle(accept).action == ui::Action::SignOutGfn);

        // Wrap down to row 2 (SignInGfn)
        down.nowMs = 345;
        app.handle(down);
        accept.nowMs = 350;
        CHECK(app.handle(accept).action == ui::Action::SignInGfn);

        // Down to row 5 (GFN login provider): Left/Right switches column until Accept enters edit mode
        down.nowMs = 352;
        app.handle(down);
        accept.nowMs = 354;
        CHECK(app.handle(accept).action == ui::Action::None);  // enters edit mode
        right.nowMs = 356;
        const auto provEv = app.handle(right);
        CHECK(provEv.action == ui::Action::SaveGfnSettings);
        CHECK(provEv.gfnProvider == "NVIDIA");
        CHECK(!provEv.gfnProviderConfirmed);  // still editing; confirmed on Accept
        accept.nowMs = 358;
        const auto confirmProvEv = app.handle(accept);  // exits edit mode and confirms provider switch
        CHECK(confirmProvEv.action == ui::Action::SaveGfnSettings);
        CHECK(confirmProvEv.gfnProvider == "NVIDIA");
        CHECK(confirmProvEv.gfnProviderConfirmed);
        CHECK(confirmProvEv.gfnRegion.empty());

        // Re-entering and exiting row 5 without changing provider must NOT re-trigger confirmation
        accept.nowMs = 358;
        CHECK(app.handle(accept).action == ui::Action::None);
        accept.nowMs = 359;
        CHECK(app.handle(accept).action == ui::Action::None);

        // Pressing Back while editing row 5 CANCELS the edit and reverts to previous provider without switching
        accept.nowMs = 359;
        CHECK(app.handle(accept).action == ui::Action::None);  // enter edit mode (currently NVIDIA)
        right.nowMs = 359;
        const auto editPreviewEv = app.handle(right);
        CHECK(editPreviewEv.action == ui::Action::SaveGfnSettings);
        CHECK(editPreviewEv.gfnProvider == "ABYA");
        CHECK(!editPreviewEv.gfnProviderConfirmed);
        ui::NavInput cancelEdit;
        cancelEdit.back = true;
        cancelEdit.nowMs = 359;
        const auto cancelEditEv = app.handle(cancelEdit);
        CHECK(cancelEditEv.action == ui::Action::SaveGfnSettings);
        CHECK(cancelEditEv.gfnProvider == "NVIDIA");
        CHECK(!cancelEditEv.gfnProviderConfirmed);
        CHECK(app.screen() == ui::Screen::AccountCenter);

        // Down to row 3 (GFN server region): Left/Right switches column until Accept enters edit mode
        down.nowMs = 360;
        app.handle(down);
        accept.nowMs = 365;
        CHECK(app.handle(accept).action == ui::Action::None);  // enters edit mode
        right.nowMs = 370;
        const auto zoneEv = app.handle(right);
        CHECK(zoneEv.action == ui::Action::SaveGfnSettings);
        CHECK(zoneEv.gfnRegion == "LATAM South");
        CHECK(zoneEv.gfnProvider == "NVIDIA");
        accept.nowMs = 372;
        app.handle(accept);  // exits edit mode

        // Down to row 4 (GFN stores modal): Accept opens modal, Accept toggles first store (STEAM)
        down.nowMs = 380;
        app.handle(down);
        accept.nowMs = 385;
        CHECK(app.handle(accept).action == ui::Action::None);  // opens GFN stores modal
        accept.nowMs = 390;
        const auto storeEv = app.handle(accept);
        CHECK(storeEv.action == ui::Action::SaveGfnSettings);
        CHECK(!storeEv.gfnPreferredStore.empty() && storeEv.gfnPreferredStore.find("steam") == std::string::npos);
        CHECK(storeEv.gfnProvider == "NVIDIA");
        ui::NavInput modalBack;
        modalBack.back = true;
        modalBack.nowMs = 395;
        app.handle(modalBack);  // closes modal

        // Mouse clicks on Account Center row 5 (Provedor GFN) cycle smoothly (NVIDIA -> ABYA -> DIG)
        // without kicking the user out to QR on every click; exiting Account Center confirms the switch.
        app.render(canvas, 398);
        const auto clickProvEv = app.onMouseDown(1402.0f, 369.0f, 1);
        CHECK(clickProvEv.action == ui::Action::SaveGfnSettings);
        CHECK(clickProvEv.gfnProvider == "ABYA");
        CHECK(!clickProvEv.gfnProviderConfirmed);
        const auto clickProvEv2 = app.onMouseDown(1402.0f, 369.0f, 1);
        CHECK(clickProvEv2.action == ui::Action::SaveGfnSettings);
        CHECK(clickProvEv2.gfnProvider == "DIG");
        CHECK(!clickProvEv2.gfnProviderConfirmed);

        // Back returns cleanly to Settings and emits the confirmed provider switch once
        ui::NavInput back;
        back.back = true;
        back.nowMs = 420;
        const auto backEv = app.handle(back);
        CHECK(app.screen() == ui::Screen::Settings);
        CHECK(backEv.action == ui::Action::SaveGfnSettings);
        CHECK(backEv.gfnProvider == "DIG");
        CHECK(backEv.gfnPreviousProvider == "NVIDIA");
        CHECK(backEv.gfnProviderConfirmed);
        CHECK(backEv.gfnRegion.empty());

        // Regression: deduplicated GFN search pool in setCatalogState still supports Library-tab GFN search,
        // gfnDetailWanted() requests cold description once when stripped, and Canvas::takePixels() moves without copy.
        {
            ui::Canvas scratch(16, 8, ui::rgba(10, 20, 30, 255));
            const uint32_t* origPtr = scratch.data();
            auto movedPx = scratch.takePixels();
            CHECK(movedPx.size() == 128);
            CHECK(movedPx.data() == origPtr);
            CHECK(scratch.bufferWidth() == 0 && scratch.bufferHeight() == 0);

            ui::AppUi gfnSearchApp(fonts, images);
            ui::AccountUiStatus st;
            st.xboxConnected = true;
            st.gfnConnected = true;
            gfnSearchApp.setAccountStatus(st);
            ui::GameTile gfnTile;
            gfnTile.provider = provider::ProviderKind::GeForceNow;
            gfnTile.productId = "gfn:9991";
            gfnTile.titleId = "999100";
            gfnTile.name = "Cyberpunk Cloud Test";
            gfnTile.categories = {"ROLE_PLAYING"};
            gfnTile.playable = true;
            gfnTile.purchasable = true;
            ui::GameTile xbTile;
            xbTile.provider = provider::ProviderKind::XboxCloud;
            xbTile.productId = "9NBLGGH4XBOX";
            xbTile.titleId = "XBOX1";
            xbTile.name = "Halo Test";
            xbTile.categories = {"Shooter"};
            xbTile.playable = true;
            gfnSearchApp.setCatalogState({}, {}, {gfnTile}, true, true, {xbTile, gfnTile}, {xbTile, gfnTile});
            gfnSearchApp.showHome();
            // Switch to GeForce NOW master tab + Library sub-tab and search
            ui::NavInput r2;
            r2.r2 = true;
            r2.nowMs = 500;
            gfnSearchApp.handle(r2);
            gfnSearchApp.setSearchTab(ui::Tab::Library);
            gfnSearchApp.setSearchQuery("Cyberpunk");
            const auto gfnHits = gfnSearchApp.searchResults(10);
            CHECK(gfnHits.size() == 1 && gfnHits[0].first == "Cyberpunk Cloud Test");

            // Opening a GFN Details page with stripped cold description triggers gfnDetailWanted() once
            gfnSearchApp.showDetails(gfnTile);
            CHECK(gfnSearchApp.gfnDetailWanted() == "gfn:9991");
            CHECK(gfnSearchApp.gfnDetailWanted().empty());
            // Reopening the same GFN title after a catalog refresh still re-hydrates when description is missing
            gfnSearchApp.setCatalogState({}, {}, {gfnTile}, true, true, {xbTile, gfnTile}, {xbTile});
            gfnSearchApp.showDetails(gfnTile);
            CHECK(gfnSearchApp.gfnDetailWanted() == "gfn:9991");
            gfnSearchApp.setDetailInfo("gfn:9991", "Hydrated GFN description", "CDPR", {"RPG"}, "", "", "", {});
            CHECK(gfnSearchApp.gfnDetailWanted().empty());
        }
    }

    // 3a2. Regression: GFN Sign-In "Open in browser" mouse click must not self-deadlock on mutex_
    // and GFN Stores modal link fallback with openUrl=false must not deadlock either.
    {
        ui::AppUi signInApp(fonts, images);
        ui::UiCaps deskCaps;
        deskCaps.openUrl = true;
        signInApp.setCaps(deskCaps);
        const std::string gfnPinUrl = "https://static-login.nvidia.com/service/gfn/pin?code=69373111";
        signInApp.showSignInProvider(provider::ProviderKind::GeForceNow, "69373111", gfnPinUrl);
        signInApp.render(canvas, 500);
        const auto openEv = signInApp.onMouseDown(1490.0f, 800.0f, 1);
        CHECK(openEv.action == ui::Action::OpenUrl);
        CHECK(openEv.url == gfnPinUrl);

        ui::AppUi consoleApp(fonts, images);
        ui::UiCaps conCaps;
        conCaps.openUrl = false;
        conCaps.console = true;
        consoleApp.setCaps(conCaps);
        consoleApp.showAccountCenter();
        consoleApp.render(canvas, 510);
        // Right column row 4 (GFN Stores) is index 3 when disconnected: rows {2, 5, 3, 4}
        ui::NavInput r1, down, accept, tri;
        r1.r1 = true; down.down = true; accept.accept = true; tri.triangle = true;
        r1.nowMs = 511; consoleApp.handle(r1);
        down.nowMs = 512; consoleApp.handle(down);
        down.nowMs = 513; consoleApp.handle(down);
        down.nowMs = 514; consoleApp.handle(down);
        accept.nowMs = 515; consoleApp.handle(accept);  // opens GFN stores modal
        tri.nowMs = 516;
        const auto linkEv = consoleApp.handle(tri);     // triggers ALS device-code store link on consoles
        CHECK(linkEv.action == ui::Action::LinkGfnStore);
        CHECK(linkEv.gfnStoreTarget == "steam");
    }

    // 3b. Wave 2: Two-level Home tabs (L2/R2 + L1/R1), contextual GFN Search, Details store selector
    {
        ui::GameTile xb;
        xb.provider = provider::ProviderKind::XboxCloud;
        xb.productId = "XB1";
        xb.titleId = "TXB1";
        xb.name = "Halo";
        xb.playable = true;
        ui::GameTile gfn;
        gfn.provider = provider::ProviderKind::GeForceNow;
        gfn.productId = "gfn:100";
        gfn.titleId = "100";
        gfn.name = "The Forest";
        gfn.playable = true;
        gfn.storePlatform = "STEAM";
        gfn.storeVariants = {{"100", "STEAM", true, false}, {"101", "EPIC", false, false}};
        app.setRows({{"Mix", {xb, gfn}, false, false}});
        app.setSearchPools({xb, gfn}, {xb, gfn});
        app.setMasterTab(ui::MasterTab::Xbox);
        app.showTab(ui::Tab::GamePass);
        app.showHome();
        CHECK(app.masterTab() == ui::MasterTab::Xbox);
        app.handle(ui::NavInput{.r1 = true});
        CHECK(app.tab() == ui::Tab::Library);
        app.handle(ui::NavInput{.r1 = true});
        CHECK(app.tab() == ui::Tab::Consoles);
        app.handle(ui::NavInput{.r1 = true});
        CHECK(app.tab() == ui::Tab::GamePass);
        app.handle(ui::NavInput{.r2 = true});
        CHECK(app.masterTab() == ui::MasterTab::GeForceNow);
        app.handle(ui::NavInput{.r1 = true});
        CHECK(app.tab() == ui::Tab::Library);
        app.handle(ui::NavInput{.r1 = true});
        CHECK(app.tab() == ui::Tab::GamePass);
        auto r0 = app.filterRow(0);
        CHECK((r0 == std::vector<ui::AppUi::Filter>{ui::AppUi::Filter::GfnStore, ui::AppUi::Filter::Free, ui::AppUi::Filter::GfnOwned}));
        auto r2 = app.filterRow(2);
        CHECK((r2 == std::vector<ui::AppUi::Filter>{ui::AppUi::Filter::Provider}));
        app.handle(ui::NavInput{.accept = true});
        CHECK(app.screen() == ui::Screen::Details);
        CHECK(app.detailTile().storePlatform == "STEAM");
        app.handle(ui::NavInput{.right = true});
        app.handle(ui::NavInput{.accept = true});
        CHECK(app.detailTile().storePlatform == "EPIC");
        CHECK(app.detailTile().titleId == "101");
        app.showHome();
    }

    // 4. effectiveLoftDisplayName priority + drawTopBar without Xbox + OSK DisplayName
    {
        ui::AccountUiStatus gfnOnly;
        gfnOnly.xboxConnected = false;
        gfnOnly.gfnConnected = true;
        gfnOnly.gfnDisplayName = "NadiaGFN";
        gfnOnly.psboxUserId = "psbox-xyz";
        app.setAccountStatus(gfnOnly);
        app.showHome();
        CHECK(app.effectiveLoftDisplayName() == "NadiaGFN");
        app.render(canvas, 500);  // must render top bar cleanly with no Xbox gamertag

        app.setPsboxDisplayName("LoftCaptain");
        CHECK(app.effectiveLoftDisplayName() == "LoftCaptain");
        app.render(canvas, 510);

        gfnOnly.gfnDisplayName.clear();
        gfnOnly.psboxDisplayName.clear();
        app.setAccountStatus(gfnOnly);
        app.setPsboxDisplayName("");
        CHECK(app.effectiveLoftDisplayName() == "Player");

        // OSK DisplayName input via wantsTextInput()/typeText() + typeModalText("\n")
        app.showAccountCenter();
        app.openOskDisplayName();
        CHECK(app.wantsTextInput());
        CHECK(app.wantsModalTextInput());
        for (int i = 0; i < 6; ++i) {
            ui::NavInput bs;
            bs.square = true;
            bs.nowMs = 520 + static_cast<uint64_t>(i);
            app.handle(bs);
        }
        app.typeText("PSBoxAce");
        CHECK(app.wantsTextInput());
        const auto ev = app.typeModalText("\n");
        CHECK(ev.action == ui::Action::SavePsboxDisplayName);
        CHECK(ev.textInput == "PSBoxAce");
        CHECK(app.effectiveLoftDisplayName() == "PSBoxAce");
        CHECK(!app.wantsTextInput());

        // typeText("Name\r") commits immediately and closes OSK
        app.openOskDisplayName();
        for (int i = 0; i < 16; ++i) {
            ui::NavInput bs;
            bs.square = true;
            bs.nowMs = 530 + static_cast<uint64_t>(i);
            app.handle(bs);
        }
        app.typeText("NameTwo\r");
        CHECK(!app.wantsTextInput());
        CHECK(app.effectiveLoftDisplayName() == "NameTwo");

        // Controller OSK navigation on Screen::AccountCenter: pressing accept routes to handleOskModal (not handleAccountCenter)
        app.openOskDisplayName();
        for (int i = 0; i < 16; ++i) {
            ui::NavInput bs;
            bs.square = true;
            bs.nowMs = 550 + static_cast<uint64_t>(i);
            app.handle(bs);
        }
        app.typeText("PadAce");
        for (int i = 0; i < 3; ++i) {
            ui::NavInput d;
            d.down = true;
            d.nowMs = 570 + static_cast<uint64_t>(i);
            app.handle(d);  // row 1 -> 2 -> 3 -> 4 (action row)
        }
        for (int i = 0; i < 3; ++i) {
            ui::NavInput r;
            r.right = true;
            r.nowMs = 580 + static_cast<uint64_t>(i);
            app.handle(r);  // col 0 -> 1 -> 2 -> 3 (Save)
        }
        ui::NavInput padSave;
        padSave.accept = true;
        padSave.nowMs = 590;
        const auto padEv = app.handle(padSave);
        CHECK(padEv.action == ui::Action::SavePsboxDisplayName);
        CHECK(padEv.textInput == "PadAce");
        CHECK(!app.wantsTextInput());
        CHECK(app.effectiveLoftDisplayName() == "PadAce");

        // P1: Touch/mouse hit-testing across OSK character keys, Shift (uppercase), Space, Delete, Clear, Save, Cancel
        app.openOskDisplayName();
        app.render(canvas, 595);
        auto clickChar = [&](int r, int col) {
            return app.onMouseDown(446 + col * 104 + 46, 366 + r * 84 + 36, 1);
        };
        auto clickAction = [&](int col) {
            return app.onMouseDown(446 + col * 173 + 80, 714 + 33, 1);
        };
        clickAction(2);          // Clear
        clickAction(5);          // Shift ON -> uppercase
        clickChar(1, 9);         // 'P'
        clickAction(5);          // Shift OFF -> lowercase
        clickChar(2, 1);         // 's'
        clickChar(2, 0);         // 'a' (will delete)
        clickAction(1);          // Delete -> removes 'a'
        clickAction(0);          // Space
        clickChar(0, 4);         // '5'
        const auto mouseSave = clickAction(3);  // Save
        CHECK(mouseSave.action == ui::Action::SavePsboxDisplayName);
        CHECK(mouseSave.textInput == "Ps 5");
        CHECK(!app.wantsTextInput());
        CHECK(app.effectiveLoftDisplayName() == "Ps 5");

        // Touch/mouse Cancel closes without saving + controller Triangle toggles Shift
        app.openOskDisplayName();
        app.render(canvas, 598);
        clickAction(2);  // Clear
        ui::NavInput tri;
        tri.triangle = true;
        tri.nowMs = 599;
        app.handle(tri);  // Shift ON
        ui::NavInput pressQ;
        pressQ.accept = true;
        pressQ.nowMs = 600;
        app.handle(pressQ);  // row 1, col 0 -> 'Q'
        clickAction(4);      // Cancel
        CHECK(!app.wantsTextInput());
        CHECK(app.effectiveLoftDisplayName() == "Ps 5");

        // OSK touch/mouse works BEFORE first render, hover tracks keys, and right-click cancels cleanly
        ui::AppUi freshOsk(fonts, images);
        ui::AccountUiStatus oskSt;
        oskSt.psboxUserId = "psbox-abcdef012345";
        freshOsk.setAccountStatus(oskSt);
        freshOsk.showAccountCenter();
        freshOsk.openOskDisplayName();  // Note: NO render() call before tapping!
        auto tapChar = [&](int r, int col) {
            return freshOsk.onMouseDown(446 + col * 104 + 46, 366 + r * 84 + 36, 1);
        };
        auto tapAction = [&](int col) {
            return freshOsk.onMouseDown(446 + col * 173 + 80, 714 + 33, 1);
        };
        freshOsk.onMouseMove(446 + 0 * 104 + 46, 366 + 1 * 84 + 36);
        tapAction(2);  // Clear
        tapAction(5);  // Shift ON
        tapChar(1, 0); // 'Q'
        tapAction(5);  // Shift OFF
        tapChar(2, 0); // 'a'
        const auto preRenderSave = tapAction(3);  // Save
        CHECK(preRenderSave.action == ui::Action::SavePsboxDisplayName && preRenderSave.textInput == "Qa");
        CHECK(!freshOsk.wantsTextInput());

        // Right-click cancels OSK modal; a second right-click exits AccountCenter back to Home
        freshOsk.openOskDisplayName();
        CHECK(freshOsk.wantsTextInput());
        freshOsk.onMouseDown(200, 200, 3);
        CHECK(!freshOsk.wantsTextInput());
        CHECK(freshOsk.screen() == ui::Screen::AccountCenter);
        freshOsk.onMouseDown(200, 200, 3);
        CHECK(freshOsk.screen() == ui::Screen::Home);
    }

    // 4b. Gate 2: Back on Screen::SignIn (GFN & Xbox) emits Action::CancelSignIn
    {
        ui::AccountUiStatus st;
        st.xboxConnected = false;
        st.gfnConnected = true;
        app.setAccountStatus(st);

        ui::UiCaps desktop;
        desktop.openUrl = true;
        app.setCaps(desktop);
        const std::string verification = "https://login.nvidia.com/activate?user_code=GFN-1234";
        app.showSignInProvider(provider::ProviderKind::GeForceNow, "GFN-1234", verification);
        app.render(canvas, 590);
        ui::NavInput openBrowser;
        openBrowser.accept = true;
        const auto opened = app.handle(openBrowser);
        CHECK(opened.action == ui::Action::OpenUrl && opened.url == verification);
        CHECK(!app.wantsModalTextInput());
        app.setCaps({});
        CHECK(app.handle(openBrowser).action == ui::Action::None);
        CHECK(!app.wantsModalTextInput());
        CHECK(app.screen() == ui::Screen::SignIn);
        ui::NavInput back;
        back.back = true;
        back.nowMs = 600;
        CHECK(app.handle(back).action == ui::Action::CancelSignIn);
        CHECK(app.screen() == ui::Screen::AccountCenter);

        st.gfnConnected = false;
        app.setAccountStatus(st);
        app.showSignIn("XBOX-5678", "https://www.microsoft.com/link");
        CHECK(app.screen() == ui::Screen::SignIn);
        back.nowMs = 610;
        CHECK(app.handle(back).action == ui::Action::CancelSignIn);
        CHECK(app.screen() == ui::Screen::Onboarding);
    }

    // 4c. Gate 2: Settings mouse-wheel & hit-testing when xboxConnected == false never selects hidden Xbox rows
    {
        ui::UiCaps caps;
        app.setCaps(caps);
        ui::AccountUiStatus noXbox;
        noXbox.xboxConnected = false;
        noXbox.gfnConnected = true;
        app.setAccountStatus(noXbox);

        app.showHome();
        ui::NavInput opts;
        opts.options = true;
        opts.nowMs = 620;
        app.handle(opts);
        CHECK(app.screen() == ui::Screen::Settings);
        app.render(canvas, 625);

        const auto visNoXbox = ui::visibleSettingsRows(caps, false);
        const auto visWithXbox = ui::visibleSettingsRows(caps, true);
        CHECK(visNoXbox.size() < visWithXbox.size());

        // Scroll down hard with wheel, then click/tap down the visible column; focus must never hit hidden Xbox rows
        for (int s = 0; s < 12; ++s) {
            app.onMouseWheel(0.0f, -5.0f);
            app.render(canvas, 630 + static_cast<uint64_t>(s));
            for (int y = 220; y <= 920; y += 60) {
                app.onMouseDown(240, y, 1);
                const int focused = app.settingsFocus();
                CHECK(focused != 2 && focused != 8 && focused != 17 && focused != 24 && focused != 25 && focused != 27);
            }
        }
        // Reset back to Home cleanly
        ui::NavInput back;
        back.back = true;
        back.nowMs = 660;
        app.handle(back);
    }

    // 5. GFN playability (no Xbox subscription needed) & Xbox enrichment skip for "gfn:..."
    {
        ui::AccountUiStatus gfnOnly;
        gfnOnly.gfnConnected = true;
        gfnOnly.gfnDisplayName = "PlayerGFN";
        app.setAccountStatus(gfnOnly);
        app.setSubscription("");
        app.setMembership(false);

        ui::GameTile gfnTile;
        gfnTile.productId = "gfn:2001";
        gfnTile.titleId = "gfn:2001";
        gfnTile.providerGameId = "2001";
        gfnTile.name = "Fortnite";
        gfnTile.playable = true;
        gfnTile.freeToPlay = true;
        gfnTile.provider = provider::ProviderKind::GeForceNow;

        ui::GameTile gfnLocked;
        gfnLocked.productId = "gfn:2003";
        gfnLocked.name = "Starfield GFN";
        gfnLocked.playable = false;
        gfnLocked.purchasable = true;
        gfnLocked.provider = provider::ProviderKind::GeForceNow;

        CHECK(app.isEffectivePlayable(gfnTile));
        CHECK(!app.isEffectivePlayable(gfnLocked));

        ui::GameRow row;
        row.title = "GeForce NOW";
        row.tiles = {gfnTile, gfnLocked};
        app.setCatalogState({row}, {}, {gfnLocked}, true, false, {gfnTile, gfnLocked}, {gfnTile, gfnLocked});
        app.showHome();

        CHECK(app.catalogForTrophySync().empty());
        CHECK(app.pricesWanted(10, false).empty());
        CHECK(app.detailWanted(1000).empty());
        CHECK(app.heroWanted(1000).empty());
        CHECK(app.queueWanted(1000).empty());

        ui::NavInput accept;
        accept.accept = true;
        accept.nowMs = 1010;
        app.handle(accept);
        CHECK(app.screen() == ui::Screen::Details);

        accept.nowMs = 1020;
        const auto ev = app.handle(accept);
        CHECK(ev.action == ui::Action::Play);
        CHECK(ev.game.productId == "gfn:2001");

        // P1: Non-F2P PC-store GFN game (playable=true, purchasable=true) shows padlock + dimming on card,
        // requires confirmation modal before launch (safe Cancel default), and allows 1-click launch once marked owned.
        ui::GameTile gfnPcStore;
        gfnPcStore.productId = "gfn:2004";
        gfnPcStore.titleId = "7001";
        gfnPcStore.providerGameId = "2004";
        gfnPcStore.name = "Alan Wake 2";
        gfnPcStore.storePlatform = "EPIC";
        gfnPcStore.playable = true;
        gfnPcStore.purchasable = true;
        gfnPcStore.provider = provider::ProviderKind::GeForceNow;
        CHECK(app.isEffectivePlayable(gfnPcStore));

        // Card visual check: unowned GFN card draws bright padlock pixels top-right & dims cover more than owned GFN card.
        {
            ui::GameTile gfnOwnedCard = gfnPcStore;
            gfnOwnedCard.productId = "gfn:2005";
            gfnOwnedCard.purchasable = false;
            ui::GameRow row;
            row.title = "GeForce NOW";
            row.tiles = {gfnPcStore, gfnOwnedCard};
            app.setRows({row});
            app.showHome();
            ui::Canvas cHome(1920, 1080);
            app.render(cHome, 1025);
            // Measure bright white padlock pixels in top-right corner of card 0 (unowned) vs card 1 (owned).
            // Focused row renders cards starting at x=kMargin(96), pitch=264, card=240.
            auto countBright = [&](int x0, int y0, int w, int h) {
                int n = 0;
                for (int yy = y0; yy < y0 + h; ++yy) {
                    for (int xx = x0; xx < x0 + w; ++xx) {
                        uint32_t px = cHome.data()[static_cast<size_t>(yy) * 1920 + static_cast<size_t>(xx)];
                        int r = (px >> 16) & 0xff, g = (px >> 8) & 0xff, b = px & 0xff;
                        if (r > 200 && g > 200 && b > 200) ++n;
                    }
                }
                return n;
            };
            // Check across the row card top band to be resilient to row vertical animation/focus offset
            int lockBrightUnowned = 0, lockBrightOwned = 0;
            for (int ry = 460; ry < 640; ++ry) {
                int n0 = countBright(96 + 240 - 50, ry, 34, 1);
                int n1 = countBright(96 + 264 + 240 - 50, ry, 34, 1);
                lockBrightUnowned += n0;
                lockBrightOwned += n1;
            }
            CHECK(lockBrightUnowned > lockBrightOwned + 150);
        }

        app.showDetails(gfnPcStore);
        app.render(canvas, 1030);

        // First accept opens the confirmation modal (does NOT launch immediately)
        accept.nowMs = 1040;
        const auto openModalEv = app.handle(accept);
        CHECK(openModalEv.action == ui::Action::None);

        // Render modal in 16:9 and compact 4:3
        app.render(canvas, 1045);
        app.setCompact43(true);
        app.render(canvas, 1046);
        app.setCompact43(false);

        // Immediate second accept hits the safe Cancel default
        accept.nowMs = 1050;
        const auto cancelEv = app.handle(accept);
        CHECK(cancelEv.action == ui::Action::None);

        // Open modal again, move left to "Launch anyway", accept -> emits Play
        accept.nowMs = 1060;
        CHECK(app.handle(accept).action == ui::Action::None);
        ui::NavInput left{};
        left.left = true;
        left.nowMs = 1065;
        app.handle(left);
        accept.nowMs = 1070;
        const auto pcPlay = app.handle(accept);
        CHECK(pcPlay.action == ui::Action::Play && pcPlay.game.productId == "gfn:2004");

        // Mark owned via the "+ My games" toggle button (ownFocusIdx=1 when single store) -> 1-click launch without modal
        ui::NavInput right{};
        right.right = true;
        right.nowMs = 1075;
        app.handle(right);
        accept.nowMs = 1080;
        const auto markOwnedEv = app.handle(accept);
        CHECK(markOwnedEv.action == ui::Action::PrefsChanged);
        left.nowMs = 1085;
        app.handle(left);
        accept.nowMs = 1090;
        const auto ownedPlay = app.handle(accept);
        CHECK(ownedPlay.action == ui::Action::Play && ownedPlay.game.productId == "gfn:2004");

        // Unclaimed "Free This Week" GFN giveaway (freeInStore=true, freeToPlay=false, purchasable=true)
        // MUST show padlock and require confirmation modal (not 1-click green Play).
        ui::GameTile gfnGiveaway;
        gfnGiveaway.productId = "gfn:2099";
        gfnGiveaway.titleId = "7099";
        gfnGiveaway.providerGameId = "2099";
        gfnGiveaway.name = "Weekly Giveaway Test";
        gfnGiveaway.storePlatform = "EPIC";
        gfnGiveaway.playable = true;
        gfnGiveaway.purchasable = true;
        gfnGiveaway.freeToPlay = false;
        gfnGiveaway.freeInStore = true;
        gfnGiveaway.provider = provider::ProviderKind::GeForceNow;
        app.showDetails(gfnGiveaway);
        app.render(canvas, 1100);
        accept.nowMs = 1105;
        CHECK(app.handle(accept).action == ui::Action::None);  // opens confirmation modal

        // compact43 drawHome43() MUST draw bright padlock pixels on unowned GFN card vs owned card.
        {
            ui::GameTile gfnOwned43 = gfnPcStore;
            gfnOwned43.productId = "gfn:2009";
            gfnOwned43.purchasable = false;
            ui::GameTile gfnUnowned43 = gfnPcStore;
            gfnUnowned43.productId = "gfn:2008";
            gfnUnowned43.purchasable = true;
            ui::GameRow r43;
            r43.title = "GeForce NOW";
            r43.tiles = {gfnUnowned43, gfnOwned43};
            app.setRows({r43});
            app.setCompact43(true);
            app.showHome();
            ui::Canvas c43(1920, 1080);
            app.render(c43, 1120);
            app.setCompact43(false);
            // Card 0 x=286, w=316, y=520; Card 1 x=630, w=316, y=520; lock at (x+316-34, 520+30).
            auto brightIn = [&](int x0, int y0, int w, int h) {
                int cnt = 0;
                for (int yy = y0; yy < y0 + h; ++yy) {
                    for (int xx = x0; xx < x0 + w; ++xx) {
                        uint32_t px = c43.data()[static_cast<size_t>(yy) * 1920 + static_cast<size_t>(xx)];
                        if ((px & 0xff) > 200 && ((px >> 8) & 0xff) > 200 && ((px >> 16) & 0xff) > 200) ++cnt;
                    }
                }
                return cnt;
            };
            const int bUnowned = brightIn(286 + 316 - 50, 520 + 14, 34, 40);
            const int bOwned = brightIn(630 + 316 - 50, 520 + 14, 34, 40);
            CHECK(bUnowned > bOwned + 150);
        }

        // Multi-store GFN game: owned on UPLAY, unowned on STEAM. Switching to STEAM and triggering
        // setRows() / refreshDetail() must keep STEAM locked (requiring confirmation modal).
        {
            ui::GameTile multiOwned;
            multiOwned.productId = "gfn:3010";
            multiOwned.titleId = "30101";
            multiOwned.providerGameId = "3010";
            multiOwned.name = "Multi Store Test";
            multiOwned.storePlatform = "UPLAY";
            multiOwned.playable = true;
            multiOwned.purchasable = false;
            multiOwned.provider = provider::ProviderKind::GeForceNow;
            multiOwned.storeVariants = {
                {"30101", "UPLAY", true, false, ""},
                {"30102", "STEAM", false, false, ""},
            };
            ui::GameRow mr;
            mr.title = "GeForce NOW";
            mr.tiles = {multiOwned};
            app.setCatalogState({mr}, {multiOwned}, {}, true, false, {multiOwned}, {});
            app.showDetails(multiOwned);
            app.render(canvas, 1140);
            // Focus store variant selector (idx 1) and cycle UPLAY -> STEAM
            right.nowMs = 1145;
            app.handle(right);
            accept.nowMs = 1150;
            app.handle(accept);
            CHECK(app.detailTile().storePlatform == "STEAM");
            CHECK(app.detailTile().purchasable);
            // Trigger background catalog refresh (calls refreshDetail())
            app.setRows({mr});
            CHECK(app.detailTile().storePlatform == "STEAM");
            CHECK(app.detailTile().purchasable);
            // Return to primary button (idx 0) and confirm modal opens instead of instant Play
            left.nowMs = 1155;
            app.handle(left);
            accept.nowMs = 1160;
            CHECK(app.handle(accept).action == ui::Action::None);
        }
    }
    ui::setLanguage(prevLang);
}

extern const unsigned char xc_icon_kbm_png[];
extern const std::size_t xc_icon_kbm_png_size;

static void testKbmEmbeddedIcon() {
    CHECK(::xc_icon_kbm_png_size > 16);
    std::string bytes(reinterpret_cast<const char*>(::xc_icon_kbm_png), ::xc_icon_kbm_png_size - 1);
    ui::Image img;
    CHECK(ui::decodeImage(bytes, img));
    CHECK(img.w > 0 && img.h > 0 && img.w > img.h);
    size_t opaque = 0, transparent = 0;
    for (uint32_t px : img.px) {
        const uint8_t a = static_cast<uint8_t>(px >> 24);
        if (a > 200) ++opaque;
        else if (a == 0) ++transparent;
    }
    CHECK(opaque > 100 && transparent > 100);

    // Ensure card & details render cleanly with mouseKeyboard=true
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::GameTile kbmTile;
    kbmTile.titleId = "100028911";
    kbmTile.productId = "gfn:100028911";
    kbmTile.name = "The Forest";
    kbmTile.playable = true;
    kbmTile.mouseKeyboard = true;
    kbmTile.provider = provider::ProviderKind::GeForceNow;
    app.showDetails(kbmTile);
    ui::Canvas c(1920, 1080);
    app.render(c, 1000);
    bool anyWhite = false;
    for (int y = 0; y < 1080 && !anyWhite; ++y)
        for (int x = 0; x < 1920; ++x)
            if ((c.data()[static_cast<size_t>(y) * 1920 + x] & 0x00FFFFFFu) > 0x00C0C0C0u) {
                anyWhite = true;
                break;
            }
    CHECK(anyWhite);
}

extern const unsigned char xc_icon_gear_png[];
extern const std::size_t xc_icon_gear_png_size;
extern const unsigned char xc_icon_store_steam_png[];
extern const std::size_t xc_icon_store_steam_png_size;
extern const unsigned char xc_icon_store_epic_png[];
extern const std::size_t xc_icon_store_epic_png_size;
extern const unsigned char xc_icon_store_xbox_png[];
extern const std::size_t xc_icon_store_xbox_png_size;
extern const unsigned char xc_icon_store_ea_png[];
extern const std::size_t xc_icon_store_ea_png_size;
extern const unsigned char xc_icon_store_ubisoft_png[];
extern const std::size_t xc_icon_store_ubisoft_png_size;
extern const unsigned char xc_icon_store_gog_png[];
extern const std::size_t xc_icon_store_gog_png_size;
extern const unsigned char xc_icon_store_battlenet_png[];
extern const std::size_t xc_icon_store_battlenet_png_size;
extern const unsigned char xc_icon_store_gaijin_png[];
extern const std::size_t xc_icon_store_gaijin_png_size;

static void testGearAndStoreIconsTransparencyAndGfnLibraryUx() {
    // 1. Gear icon MUST have genuine alpha transparency on corners AND center hole (no baked checkerboard).
    {
        CHECK(::xc_icon_gear_png_size > 16);
        std::string bytes(reinterpret_cast<const char*>(::xc_icon_gear_png), ::xc_icon_gear_png_size - 1);
        ui::Image gear;
        CHECK(ui::decodeImage(bytes, gear));
        CHECK(gear.w >= 64 && gear.h >= 64);
        const uint8_t cornerA = static_cast<uint8_t>(gear.px[0] >> 24);
        const uint8_t centerA = static_cast<uint8_t>(gear.px[static_cast<size_t>(gear.h / 2) * gear.w + gear.w / 2] >> 24);
        CHECK(cornerA == 0);
        CHECK(centerA == 0);
    }
    // 2. All 8 store icons must decode cleanly with transparent corners.
    const std::pair<const unsigned char*, std::size_t> storeIcons[] = {
        {::xc_icon_store_steam_png, ::xc_icon_store_steam_png_size},
        {::xc_icon_store_epic_png, ::xc_icon_store_epic_png_size},
        {::xc_icon_store_xbox_png, ::xc_icon_store_xbox_png_size},
        {::xc_icon_store_ea_png, ::xc_icon_store_ea_png_size},
        {::xc_icon_store_ubisoft_png, ::xc_icon_store_ubisoft_png_size},
        {::xc_icon_store_gog_png, ::xc_icon_store_gog_png_size},
        {::xc_icon_store_battlenet_png, ::xc_icon_store_battlenet_png_size},
        {::xc_icon_store_gaijin_png, ::xc_icon_store_gaijin_png_size},
    };
    for (const auto& [ptr, sz] : storeIcons) {
        CHECK(sz > 16);
        std::string bytes(reinterpret_cast<const char*>(ptr), sz - 1);
        ui::Image img;
        CHECK(ui::decodeImage(bytes, img));
        CHECK(img.w >= 64 && img.h >= 64);
        CHECK(static_cast<uint8_t>(img.px[0] >> 24) == 0);
    }

    // 3. GFN library UX: gfnPricesWanted, manual owned toggle, and rendering with price + empty owned area.
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::AccountUiStatus st;
    st.gfnConnected = true;
    st.xboxConnected = false;
    app.setAccountStatus(st);

    ui::GameTile buyTile;
    buyTile.productId = "gfn:9001";
    buyTile.titleId = "1091500";
    buyTile.providerGameId = "9001";
    buyTile.name = "Cyberpunk 2077";
    buyTile.storePlatform = "STEAM";
    buyTile.playable = true;
    buyTile.purchasable = true;
    buyTile.provider = provider::ProviderKind::GeForceNow;

    ui::GameRow rawGenreRow;
    rawGenreRow.title = "ROLE_PLAYING";
    rawGenreRow.tiles = {buyTile};

    app.setCatalogState({rawGenreRow}, {}, {buyTile}, true, false, {buyTile}, {buyTile});
    app.showHome();

    // Open Details: gfnPricesWanted must request price for purchasable GFN tile
    app.showDetails(buyTile);
    auto wanted = app.gfnPricesWanted(4);
    CHECK(wanted.size() == 1 && wanted[0].productId == "gfn:9001" && wanted[0].name == "Cyberpunk 2077");

    // Apply price + store-scoped URL and verify Steam URL never leaks onto Epic variant
    app.setPrices({{"gfn:9001", {"R$ 59,97", "R$ 199,90", 59.97, 199.90}}});
    app.setGfnStoreUrl("gfn:9001", "STEAM", "https://store.steampowered.com/app/1091500/");
    CHECK(app.gfnStoreUrl("gfn:9001", "STEAM") == "https://store.steampowered.com/app/1091500/");
    CHECK(app.gfnStoreUrl("gfn:9001", "EPIC").empty());
    ui::Canvas canvas(1920, 1080);
    app.render(canvas, 1000);

    // Move focus right to "+ My games" button (index 1, single store) and press Accept -> PrefsChanged with gfnOwned
    ui::NavInput navRight{};
    navRight.right = true;
    navRight.nowMs = 1010;
    app.handle(navRight);
    ui::NavInput navAcc{};
    navAcc.accept = true;
    navAcc.nowMs = 1020;
    const auto ownEv = app.handle(navAcc);
    CHECK(ownEv.action == ui::Action::PrefsChanged);
    CHECK(ownEv.gfnOwned.size() == 1 && ownEv.gfnOwned[0] == "gfn:9001");
    CHECK(!app.detailTile().purchasable);
    app.render(canvas, 1030);

    // Search Filter::GfnOwned must include manually marked gfnOwned games, and Filter::Genre must deduplicate localized synonyms.
    {
        ui::GameTile synTile = buyTile;
        synTile.productId = "gfn:9002";
        synTile.name = "Synonym RPG";
        synTile.categories = {"ROLE_PLAYING", "RPG"};
        app.setCatalogState({rawGenreRow}, {}, {buyTile, synTile}, true, false, {buyTile, synTile}, {buyTile, synTile});
        app.setSearchState(nullptr, nullptr, nullptr);
        const std::vector<std::pair<ui::AppUi::Filter, int>> filters = {{ui::AppUi::Filter::GfnOwned, 1}};
        app.setSearchState(nullptr, nullptr, &filters);
        CHECK(app.screen() == ui::Screen::Home);
        app.render(canvas, 1040);
    }

    // Quick tap of Touchpad / Del on Home (even same-ms release) must open Support (Settings/Donation).
    {
        ui::NavInput closeSearch{};
        closeSearch.back = true;
        closeSearch.nowMs = 1990;
        app.handle(closeSearch);
        app.showHome();
        ui::NavInput press{};
        press.touchpad = true;
        press.nowMs = 2000;
        app.handle(press);
        ui::NavInput release{};
        release.touchpad = false;
        release.nowMs = 2000;
        app.handle(release);
        CHECK(app.screen() == ui::Screen::Settings);
    }
}

static void testGfnStoresModalAndSearchFilterM3() {
    // 1. Canonical slug normalization & display names including Battle.net and Gaijin
    CHECK(ui::gfnStoreTokenLower("GAIJIN_ENTERTAINMENT") == "gaijin");
    CHECK(ui::gfnStoreTokenLower("gaijin.net") == "gaijin");
    CHECK(ui::gfnStoreTokenLower("BATTLE_NET") == "battlenet");
    CHECK(ui::gfnStoreTokenLower("blizzard") == "battlenet");
    CHECK(ui::gfnStoreTokenLower("UPLAY") == "ubisoft");
    CHECK(ui::gfnStoreTokenLower("EGS") == "epic");
    CHECK(std::string(ui::gfnStoreDisplayName("gaijin")) == "Gaijin");
    CHECK(std::string(ui::gfnStoreDisplayName("battlenet")) == "Battle.net");
    CHECK(std::size(ui::kGfnStoreChoices) == 8);
    CHECK(std::size(ui::kGfnStores) == 9);

    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::UiCaps caps;
    caps.openUrl = true;
    app.setCaps(caps);

    ui::AccountUiStatus st;
    st.gfnConnected = true;
    st.gfnDisplayName = "Tester";
    st.gfnTier = "Free";
    st.gfnLinkableStoreCount = 7;
    st.gfnSyncedGamesTotal = 304;
    st.gfnLinkedStores = {"steam", "epic", "ubisoft", "xbox", "gog"};
    st.gfnLinkedStoreDetails = {
        {"steam", "STEAM", "Steam", true, true, "SteamUser", "1", "SYNC_SUCCESS", 200, "", 0, true},
        {"epic", "EPIC", "Epic Games", true, true, "EpicUser", "2", "", 0, "", 0, false},
        {"ubisoft", "UPLAY", "Ubisoft", true, true, "UbiUser", "3", "SYNC_SUCCESS", 30, "", 0, true},
        {"xbox", "XBOX", "Xbox", true, true, "XboxUser", "4", "SYNC_SUCCESS", 24, "", 0, true},
        {"ea", "EA_APP", "EA", false, false, "", "", "", 0, "", 0, false},
        {"gog", "GOG", "GOG", true, true, "GogUser", "5", "SYNC_SUCCESS", 0, "", 0, true},
        {"battlenet", "BATTLENET", "Battle.net", false, true, "", "", "", 0, "", 0, true},
        {"gaijin", "GAIJIN", "Gaijin", false, true, "", "", "", 0, "", 0, true},
    };
    app.setAccountStatus(st);

    // 2. Search Filter::GfnStore range 0..8 including Battle.net (7) and Gaijin (8)
    ui::GameTile bnetTile;
    bnetTile.provider = provider::ProviderKind::GeForceNow;
    bnetTile.productId = "gfn:bnet1";
    bnetTile.titleId = "bnet1";
    bnetTile.name = "Diablo IV";
    bnetTile.storePlatform = "BATTLE.NET";
    bnetTile.playable = true;

    ui::GameTile gaijinTile;
    gaijinTile.provider = provider::ProviderKind::GeForceNow;
    gaijinTile.productId = "gfn:gj1";
    gaijinTile.titleId = "gj1";
    gaijinTile.name = "War Thunder";
    gaijinTile.storePlatform = "GAIJIN";
    gaijinTile.playable = true;
    gaijinTile.freeToPlay = true;

    ui::GameTile steamTile;
    steamTile.provider = provider::ProviderKind::GeForceNow;
    steamTile.productId = "gfn:st1";
    steamTile.titleId = "st1";
    steamTile.name = "The Forest";
    steamTile.storePlatform = "STEAM";
    steamTile.playable = true;

    app.setCatalogState({{"GFN", {bnetTile, gaijinTile, steamTile}, false, false}},
                        {bnetTile, gaijinTile, steamTile}, {}, true, false,
                        {bnetTile, gaijinTile, steamTile}, {bnetTile, gaijinTile, steamTile});
    app.showHome();

    {
        const std::vector<std::pair<ui::AppUi::Filter, int>> fBnet = {{ui::AppUi::Filter::GfnStore, 7}};
        app.setSearchState(nullptr, nullptr, &fBnet);
        CHECK(app.filterSelectedPublic(ui::AppUi::Filter::GfnStore) == 7);
        auto res = app.searchResults(10);
        CHECK(res.size() == 1 && res[0].first == "Diablo IV");

        const std::vector<std::pair<ui::AppUi::Filter, int>> fGaijin = {{ui::AppUi::Filter::GfnStore, 8}};
        app.setSearchState(nullptr, nullptr, &fGaijin);
        CHECK(app.filterSelectedPublic(ui::AppUi::Filter::GfnStore) == 8);
        res = app.searchResults(10);
        CHECK(res.size() == 1 && res[0].first == "War Thunder");

        const std::vector<std::pair<ui::AppUi::Filter, int>> fAll = {{ui::AppUi::Filter::GfnStore, 0}};
        app.setSearchState(nullptr, nullptr, &fAll);
    }

    // 3. GfnStoresModal navigation, Link/Sync/Unlink confirmation, RefreshGfnLibrary, and QR challenge overlay
    app.showAccountCenter();
    ui::Canvas canvas(1920, 1080);
    app.render(canvas, 1000);

    // Focus Account Center row 4 (GFN Stores) in right column: rows {2, 5, 3, 4, 6}
    app.handle(ui::NavInput{.r1 = true, .nowMs = 1001});
    app.handle(ui::NavInput{.down = true, .nowMs = 1002});
    app.handle(ui::NavInput{.down = true, .nowMs = 1003});
    app.handle(ui::NavInput{.down = true, .nowMs = 1004});
    app.handle(ui::NavInput{.accept = true, .nowMs = 1005});  // opens GfnStoresModal at row 0 (Steam, linked)
    app.render(canvas, 1010);

    // Row 0 (Steam): col 0 toggles catalog filter -> SaveGfnSettings
    {
        const auto ev = app.handle(ui::NavInput{.accept = true, .nowMs = 1011});
        CHECK(ev.action == ui::Action::SaveGfnSettings);
        // Toggle back so all stores are enabled
        const auto ev2 = app.handle(ui::NavInput{.accept = true, .nowMs = 1012});
        CHECK(ev2.action == ui::Action::SaveGfnSettings);
    }

    // Row 0 (Steam): col 1 triggers Resync -> SyncGfnStore("steam")
    {
        app.handle(ui::NavInput{.right = true, .nowMs = 1013});
        const auto ev = app.handle(ui::NavInput{.accept = true, .nowMs = 1014});
        CHECK(ev.action == ui::Action::SyncGfnStore);
        CHECK(ev.gfnStoreTarget == "steam");
    }

    // Row 0 (Steam): col 2 requires explicit confirmation before emitting UnlinkGfnStore("steam")
    {
        app.handle(ui::NavInput{.right = true, .nowMs = 1015});
        const auto evConfirm = app.handle(ui::NavInput{.accept = true, .nowMs = 1016});
        CHECK(evConfirm.action == ui::Action::None);
        app.render(canvas, 1017);
        const auto evUnlink = app.handle(ui::NavInput{.accept = true, .nowMs = 1018});
        CHECK(evUnlink.action == ui::Action::UnlinkGfnStore);
        CHECK(evUnlink.gfnStoreTarget == "steam");
    }

    // Row 1 (Epic, linked, syncSupported = false): Triangle must NOT emit SyncGfnStore,
    // and col 1 goes directly to Unlink confirmation -> UnlinkGfnStore("epic").
    {
        app.handle(ui::NavInput{.down = true, .nowMs = 1019});  // row 0 -> row 1 (Epic, clamped from col 2 to col 1)
        const auto triEv = app.handle(ui::NavInput{.triangle = true, .nowMs = 1019});
        CHECK(triEv.action == ui::Action::None);
        app.handle(ui::NavInput{.left = true, .nowMs = 1019});  // col 1 -> col 0
        app.handle(ui::NavInput{.right = true, .nowMs = 1019}); // col 0 -> col 1 (Unlink directly)
        const auto evConfirm = app.handle(ui::NavInput{.accept = true, .nowMs = 1019});
        CHECK(evConfirm.action == ui::Action::None);
        const auto evUnlink = app.handle(ui::NavInput{.accept = true, .nowMs = 1019});
        CHECK(evUnlink.action == ui::Action::UnlinkGfnStore);
        CHECK(evUnlink.gfnStoreTarget == "epic");
    }

    // Navigate to EA (index 4, catalog-only): Triangle must NOT emit LinkGfnStore
    for (int i = 0; i < 3; ++i) app.handle(ui::NavInput{.down = true, .nowMs = 1020 + static_cast<uint64_t>(i)});
    {
        const auto ev = app.handle(ui::NavInput{.triangle = true, .nowMs = 1025});
        CHECK(ev.action == ui::Action::None);
    }

    // Navigate to Gaijin (index 7, unlinked): Triangle emits LinkGfnStore("gaijin")
    for (int i = 0; i < 3; ++i) app.handle(ui::NavInput{.down = true, .nowMs = 1030 + static_cast<uint64_t>(i)});
    {
        const auto ev = app.handle(ui::NavInput{.triangle = true, .nowMs = 1035});
        CHECK(ev.action == ui::Action::LinkGfnStore);
        CHECK(ev.gfnStoreTarget == "gaijin");
    }

    // Global "Resync all & refresh library" row (index 8) emits RefreshGfnLibrary
    app.handle(ui::NavInput{.down = true, .nowMs = 1036});
    {
        const auto ev = app.handle(ui::NavInput{.accept = true, .nowMs = 1037});
        CHECK(ev.action == ui::Action::RefreshGfnLibrary);
    }

    // Active device_code QR challenge overlay: Open in browser + Cancel + Back closes & cancels
    st.gfnStoreLink.active = true;
    st.gfnStoreLink.store = "gaijin";
    st.gfnStoreLink.mode = "device_code";
    st.gfnStoreLink.userCode = "ABCD-1234";
    st.gfnStoreLink.verificationUri = "https://geforcenow.com/connect";
    st.gfnStoreLink.verificationUriComplete = "https://geforcenow.com/connect?user_code=ABCD-1234";
    st.gfnStoreLink.statusText = "Waiting for confirmation...";
    app.setAccountStatus(st);
    app.render(canvas, 1040);

    {
        const auto openEv = app.handle(ui::NavInput{.accept = true, .nowMs = 1041});
        CHECK(openEv.action == ui::Action::OpenUrl);
        CHECK(openEv.url == st.gfnStoreLink.verificationUriComplete);

        app.handle(ui::NavInput{.right = true, .nowMs = 1042});
        const auto cancelEv = app.handle(ui::NavInput{.accept = true, .nowMs = 1043});
        CHECK(cancelEv.action == ui::Action::CancelGfnStoreLink);
    }

    // Console (openUrl = false): Accept defaults to Cancel (never OpenUrl), and Back emits CancelGfnStoreLink
    {
        ui::UiCaps conCaps;
        conCaps.openUrl = false;
        conCaps.console = true;
        app.setCaps(conCaps);
        app.render(canvas, 1044);
        const auto cancelEv = app.handle(ui::NavInput{.accept = true, .nowMs = 1045});
        CHECK(cancelEv.action == ui::Action::CancelGfnStoreLink);
        const auto closeEv = app.handle(ui::NavInput{.back = true, .nowMs = 1046});
        CHECK(closeEv.action == ui::Action::CancelGfnStoreLink);
    }

    // Compact 4:3 render with modal open
    st.gfnStoreLink = {};
    app.setAccountStatus(st);
    app.setCompact43(true);
    app.handle(ui::NavInput{.accept = true, .nowMs = 1050});  // reopen modal
    app.render(canvas, 1051);
    app.handle(ui::NavInput{.options = true, .nowMs = 1052});

    // Verify Account Center no longer includes row 7 ("PSBox Display Name") when Xbox gamertag is empty.
    {
        ui::AppUi acct(fonts, images);
        ui::AccountUiStatus onlyGfn;
        onlyGfn.gfnConnected = true;
        onlyGfn.gfnDisplayName = "Tester";
        acct.setAccountStatus(onlyGfn);
        acct.showAccountCenter();
        acct.render(canvas, 1100);
        // Right column rows: {2, 5, 3, 4, 6}. Moving down 5 times must wrap to row 2 (NOT row 7).
        acct.handle(ui::NavInput{.r1 = true, .nowMs = 1101});
        for (int i = 0; i < 5; ++i) acct.handle(ui::NavInput{.down = true, .nowMs = 1102 + static_cast<uint64_t>(i)});
        CHECK(acct.handle(ui::NavInput{.accept = true, .nowMs = 1110}).action == ui::Action::SignInGfn);
        CHECK(!acct.wantsTextInput());
        // Moving up from top of right column wraps to row 6 (Disconnect GFN), never opening OSK row 7.
        acct.handle(ui::NavInput{.up = true, .nowMs = 1111});
        CHECK(acct.handle(ui::NavInput{.accept = true, .nowMs = 1112}).action == ui::Action::None);
        CHECK(acct.handle(ui::NavInput{.accept = true, .nowMs = 1113}).action == ui::Action::SignOutGfn);
        CHECK(!acct.wantsTextInput());
    }
}

static void testVirtualMouseMenu() {
    using xc::ui::MenuAction;
    using xc::ui::StreamMenu;
    xc::ui::Fonts fonts;
    StreamMenu menu(fonts);
    menu.open(0, false);
    CHECK(!menu.itemShown(StreamMenu::VirtualMouseItem));

    menu.setGfnStream(true);
    menu.open(0, false);
    CHECK(menu.itemShown(StreamMenu::VirtualMouseItem));
    xc::ui::NavInput accept;
    accept.accept = true;
    CHECK(menu.handle(accept) == MenuAction::VirtualMouseToggle);
    CHECK(menu.virtualMouse());
    CHECK(menu.handle(accept) == MenuAction::VirtualMouseToggle);
    CHECK(!menu.virtualMouse());

    menu.setGfnStream(false);
    menu.setMouseKeyboard(true);
    CHECK(menu.itemShown(StreamMenu::VirtualMouseItem));
    CHECK(menu.itemShown(StreamMenu::VirtualKeyboardItem));

    // Selecting VirtualKeyboardItem (right after VirtualMouseItem on GFN) returns VirtualKeyboard
    menu.setGfnStream(true);
    menu.open(0, false);
    xc::ui::NavInput down;
    down.down = true;
    CHECK(menu.handle(down) == MenuAction::None);
    CHECK(menu.handle(accept) == MenuAction::VirtualKeyboard);
}

static void testStreamKeyboardOsk() {
    using xc::ui::StreamKeyboard;
    xc::ui::Fonts fonts;
    fonts.load("assets/fonts");
    StreamKeyboard kb(fonts);
    CHECK(!kb.isOpen());

    kb.open();
    CHECK(kb.isOpen());
    CHECK(kb.cursorRow() == 1 && kb.cursorCol() == 1);  // 'q'

    // Press focused key 'q', verify 32 ms hold + 32 ms gap pacing
    bool closed = false;
    xc::ui::NavInput accept;
    accept.accept = true;
    CHECK(kb.handle(accept, closed) && !closed);
    CHECK(kb.hasPending());

    std::vector<xc::input::KeyEvent> evs;
    kb.pump(1000, evs);
    CHECK(evs.size() == 1 && evs[0].vk == 'Q' && evs[0].pressed);
    evs.clear();
    kb.pump(1020, evs);  // still within 32 ms hold
    CHECK(evs.empty());
    kb.pump(1032, evs);  // hold expired -> KeyUp
    CHECK(evs.size() == 1 && evs[0].vk == 'Q' && !evs[0].pressed);

    // Enqueue UTF-8 text with uppercase, '@', and trailing Enter
    kb.enqueueText("U@", true);
    evs.clear();
    kb.pump(1050, evs);  // still within 32 ms gap
    CHECK(evs.empty());
    kb.pump(1064, evs);  // gap expired -> Shift down + 'U' down
    CHECK(evs.size() == 2 && evs[0].vk == 0x10 && evs[0].pressed && evs[1].vk == 'U' && evs[1].pressed);
    evs.clear();
    kb.pump(1096, evs);  // 'U' up + Shift up
    CHECK(evs.size() == 2 && evs[0].vk == 'U' && !evs[0].pressed && evs[1].vk == 0x10 && !evs[1].pressed);
    evs.clear();
    kb.pump(1128, evs);  // Shift down + '2' down ('@')
    CHECK(evs.size() == 2 && evs[0].vk == 0x10 && evs[0].pressed && evs[1].vk == '2' && evs[1].pressed);

    // releaseHeld() releases held key+modifier cleanly and empties queue
    evs.clear();
    kb.releaseHeld(evs);
    CHECK(evs.size() == 2 && evs[0].vk == '2' && !evs[0].pressed && evs[1].vk == 0x10 && !evs[1].pressed);
    CHECK(!kb.hasPending());

    // Render smoke check
    xc::ui::Canvas c = kb.render();
    CHECK(c.width() == StreamKeyboard::kW && c.height() == StreamKeyboard::kH);

    // CapsLock resets cleanly on close()/open() so prior sessions never leak Caps state
    xc::ui::NavInput navMove;
    navMove.down = true;
    CHECK(kb.handle(navMove, closed));
    navMove = {}; navMove.left = true;
    CHECK(kb.handle(navMove, closed));  // row 2, col 0 = Caps
    CHECK(kb.handle(accept, closed));
    CHECK(kb.capsActive());
    kb.close();
    CHECK(!kb.capsActive());
    kb.open();
    CHECK(!kb.capsActive());

    // Touch tap outside bounds returns false; Back closes keyboard
    CHECK(!kb.onTouchTap(10.0f, 10.0f, closed));
    xc::ui::NavInput back;
    back.back = true;
    CHECK(kb.handle(back, closed) && closed && !kb.isOpen());
}

static void testStreamKeyboard951CrossPlatformFeatures() {
    using xc::ui::StreamKeyboard;
    using xc::ui::GlyphStyle;
    using xc::ui::Language;
    using xc::ui::NavInput;

    const Language prevLang = xc::ui::language();
    const GlyphStyle prevStyle = xc::ui::g_glyphStyle.load();

    xc::ui::Fonts fonts;
    fonts.load("assets/fonts");
    StreamKeyboard kb(fonts);

    // 1. Live pumping while OSK stays open + echo strip + L3 privacy mask
    kb.open();
    CHECK(kb.isOpen());
    CHECK(!kb.dockTop() && kb.posY() == StreamKeyboard::kYBottom);
    CHECK(kb.echoText().empty() && !kb.echoMasked());

    bool closed = false;
    NavInput accept;
    accept.accept = true;
    CHECK(kb.handle(accept, closed) && !closed);  // 'q'
    CHECK(kb.echoText() == "q");

    std::vector<xc::input::KeyEvent> evs;
    kb.pump(2000, evs);  // MUST pump while open!
    CHECK(kb.isOpen());
    CHECK(evs.size() == 1 && evs[0].vk == 'Q' && evs[0].pressed);
    evs.clear();
    kb.pump(2032, evs);
    CHECK(evs.size() == 1 && evs[0].vk == 'Q' && !evs[0].pressed);

    // 2. Controller-only shortcuts: Triangle=Space, Square=Backspace, L1=Shift, R1=Dock, L3=Mask, Options=Enter
    NavInput tri;
    tri.triangle = true;
    CHECK(kb.handle(tri, closed) && !closed);
    CHECK(kb.echoText() == "q ");
    evs.clear();
    kb.pump(2064, evs);
    CHECK(evs.size() == 1 && evs[0].vk == 0x20 && evs[0].pressed);
    evs.clear();
    kb.pump(2096, evs);
    CHECK(evs.size() == 1 && evs[0].vk == 0x20 && !evs[0].pressed);

    NavInput sq;
    sq.square = true;
    CHECK(kb.handle(sq, closed) && !closed);
    CHECK(kb.echoText() == "q");
    evs.clear();
    kb.pump(2128, evs);
    CHECK(evs.size() == 1 && evs[0].vk == 0x08 && evs[0].pressed);
    evs.clear();
    kb.pump(2160, evs);

    NavInput l1;
    l1.l1 = true;
    CHECK(kb.handle(l1, closed) && !closed && kb.shiftActive());
    CHECK(kb.handle(accept, closed) && !closed);  // 'Q' (shifted), resets shift
    CHECK(!kb.shiftActive());
    CHECK(kb.echoText() == "qQ");

    NavInput l3;
    l3.l3 = true;
    CHECK(kb.handle(l3, closed) && !closed && kb.echoMasked());
    CHECK(kb.displayedEcho() == "••");
    CHECK(kb.handle(l3, closed) && !closed && !kb.echoMasked());
    CHECK(kb.displayedEcho() == "qQ");

    NavInput r1;
    r1.r1 = true;
    CHECK(kb.handle(r1, closed) && !closed && kb.dockTop());
    CHECK(kb.posY() == StreamKeyboard::kYTop);
    // Touch tap adapts to top dock coordinate (kYTop = 36)
    CHECK(!kb.onTouchTap(StreamKeyboard::kX + 100.0f, StreamKeyboard::kYBottom + 100.0f, closed));
    CHECK(kb.onTouchTap(StreamKeyboard::kX + 350.0f, StreamKeyboard::kYTop + 20.0f, closed));
    CHECK(kb.handle(r1, closed) && !closed && !kb.dockTop());
    CHECK(kb.posY() == StreamKeyboard::kYBottom);

    NavInput opt;
    opt.options = true;
    CHECK(kb.handle(opt, closed) && !closed);
    CHECK(kb.echoText().empty());  // Enter clears echo strip

    // 3. close() preserves queued in-flight strokes (e.g. ".com") so pump() drains them cleanly
    kb.releaseHeld(evs);
    evs.clear();
    kb.enqueueText(".com", false);
    CHECK(kb.hasPending());
    kb.close();
    CHECK(!kb.isOpen());
    CHECK(kb.echoText().empty());
    CHECK(kb.hasPending());
    std::vector<uint8_t> drainedDowns;
    uint64_t t = 5000;
    for (int step = 0; step < 30 && kb.hasPending(); ++step) {
        evs.clear();
        kb.pump(t, evs);
        for (const auto& e : evs) {
            if (e.pressed && e.vk != 0x10 && e.vk != 0x11 && e.vk != 0x12) drainedDowns.push_back(e.vk);
        }
        t += 32;
    }
    CHECK(drainedDowns.size() == 4);
    CHECK(drainedDowns[0] == 0xBE && drainedDowns[1] == 'C' && drainedDowns[2] == 'O' && drainedDowns[3] == 'M');

    // 4. Non-US GFN layout mapping (de-DE, fr-FR, es-ES, it-IT, pt-BR)
    auto captureStroke = [&](StreamKeyboard::TargetLayout lay, const std::string& text) {
        StreamKeyboard lkb(fonts);
        lkb.setTargetLayout(lay);
        lkb.enqueueText(text, false);
        std::vector<xc::input::KeyEvent> out;
        lkb.pump(1000, out);
        return out;
    };
    {
        auto deAt = captureStroke(StreamKeyboard::TargetLayout::DeDe, "@");
        CHECK(deAt.size() == 3 && deAt[0].vk == 0x11 && deAt[1].vk == 0x12 && deAt[2].vk == 'Q');
        auto deY = captureStroke(StreamKeyboard::TargetLayout::DeDe, "y");
        CHECK(deY.size() == 1 && deY[0].vk == 'Z');
        auto deBracket = captureStroke(StreamKeyboard::TargetLayout::DeDe, "[");
        CHECK(deBracket.size() == 3 && deBracket[0].vk == 0x11 && deBracket[1].vk == 0x12 && deBracket[2].vk == '8');
        auto deTilde = captureStroke(StreamKeyboard::TargetLayout::DeDe, "~");
        CHECK(deTilde.size() == 3 && deTilde[0].vk == 0x11 && deTilde[1].vk == 0x12 && deTilde[2].vk == 0xDD);
        auto frAt = captureStroke(StreamKeyboard::TargetLayout::FrFr, "@");
        CHECK(frAt.size() == 3 && frAt[0].vk == 0x11 && frAt[1].vk == 0x12 && frAt[2].vk == '0');
        auto frA = captureStroke(StreamKeyboard::TargetLayout::FrFr, "a");
        CHECK(frA.size() == 1 && frA[0].vk == 'Q');
        auto fr1 = captureStroke(StreamKeyboard::TargetLayout::FrFr, "1");
        CHECK(fr1.size() == 2 && fr1[0].vk == 0x10 && fr1[1].vk == '1');
        auto frPct = captureStroke(StreamKeyboard::TargetLayout::FrFr, "%");
        CHECK(frPct.size() == 2 && frPct[0].vk == 0x10 && frPct[1].vk == 0xDE);
        auto frBracket = captureStroke(StreamKeyboard::TargetLayout::FrFr, "[");
        CHECK(frBracket.size() == 3 && frBracket[0].vk == 0x11 && frBracket[1].vk == 0x12 && frBracket[2].vk == '5');
        auto esAt = captureStroke(StreamKeyboard::TargetLayout::EsEs, "@");
        CHECK(esAt.size() == 3 && esAt[0].vk == 0x11 && esAt[1].vk == 0x12 && esAt[2].vk == '2');
        auto esBackslash = captureStroke(StreamKeyboard::TargetLayout::EsEs, "\\");
        CHECK(esBackslash.size() == 3 && esBackslash[0].vk == 0x11 && esBackslash[1].vk == 0x12 && esBackslash[2].vk == 0xC0);
        auto itAt = captureStroke(StreamKeyboard::TargetLayout::ItIt, "@");
        CHECK(itAt.size() == 3 && itAt[0].vk == 0x11 && itAt[1].vk == 0x12 && itAt[2].vk == 0xBA);
        auto itBackslash = captureStroke(StreamKeyboard::TargetLayout::ItIt, "\\");
        CHECK(itBackslash.size() == 1 && itBackslash[0].vk == 0xC0);
        auto itBrace = captureStroke(StreamKeyboard::TargetLayout::ItIt, "{");
        CHECK(itBrace.size() == 4 && itBrace[0].vk == 0x11 && itBrace[1].vk == 0x12 && itBrace[2].vk == 0x10 && itBrace[3].vk == 0xDB);
        auto ptSlash = captureStroke(StreamKeyboard::TargetLayout::PtBr, "/");
        CHECK(ptSlash.size() == 1 && ptSlash[0].vk == 0xC1);

        // 2-stroke dead keys (dead key + 0x20 Space commit) for non-US GFN layouts;
        // echo preview stays 1 char per symbol (no trailing space).
        auto captureAllBatches = [&](StreamKeyboard::TargetLayout lay, const std::string& text,
                                     std::string* outEcho = nullptr) {
            StreamKeyboard dkb(fonts);
            dkb.setTargetLayout(lay);
            dkb.open();
            dkb.enqueueText(text, false);
            if (outEcho) *outEcho = dkb.echoText();
            std::vector<std::vector<uint8_t>> batches;
            uint64_t now = 1000;
            for (int step = 0; step < 64 && dkb.hasPending(); ++step) {
                std::vector<xc::input::KeyEvent> ev;
                dkb.pump(now, ev);
                std::vector<uint8_t> downs;
                for (const auto& e : ev) {
                    if (e.pressed) downs.push_back(e.vk);
                }
                if (!downs.empty()) batches.push_back(std::move(downs));
                now += 32;
            }
            return batches;
        };
        auto checkVks = [](const std::vector<uint8_t>& got, std::initializer_list<uint8_t> expected) {
            if (got.size() != expected.size()) return false;
            size_t i = 0;
            for (uint8_t e : expected) {
                if (got[i++] != e) return false;
            }
            return true;
        };
        {
            std::string echo;
            auto b = captureAllBatches(StreamKeyboard::TargetLayout::PtBr, "~", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0xDE}) && checkVks(b[1], {0x20}) && echo == "~");
            b = captureAllBatches(StreamKeyboard::TargetLayout::PtBr, "^", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0x10, 0xDE}) && checkVks(b[1], {0x20}) && echo == "^");
            b = captureAllBatches(StreamKeyboard::TargetLayout::PtBr, "`", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0x10, 0xDB}) && checkVks(b[1], {0x20}) && echo == "`");
            b = captureAllBatches(StreamKeyboard::TargetLayout::PtBr, "a~b", &echo);
            CHECK(b.size() == 4 && checkVks(b[0], {'A'}) && checkVks(b[1], {0xDE}) &&
                  checkVks(b[2], {0x20}) && checkVks(b[3], {'B'}) && echo == "a~b");

            b = captureAllBatches(StreamKeyboard::TargetLayout::DeDe, "^", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0xC0}) && checkVks(b[1], {0x20}) && echo == "^");
            b = captureAllBatches(StreamKeyboard::TargetLayout::DeDe, "`", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0x10, 0xBB}) && checkVks(b[1], {0x20}) && echo == "`");

            b = captureAllBatches(StreamKeyboard::TargetLayout::FrFr, "^", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0xDB}) && checkVks(b[1], {0x20}) && echo == "^");
            b = captureAllBatches(StreamKeyboard::TargetLayout::FrFr, "~", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0x11, 0x12, '2'}) && checkVks(b[1], {0x20}) && echo == "~");
            b = captureAllBatches(StreamKeyboard::TargetLayout::FrFr, "`", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0x11, 0x12, '7'}) && checkVks(b[1], {0x20}) && echo == "`");

            b = captureAllBatches(StreamKeyboard::TargetLayout::EsEs, "`", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0xDB}) && checkVks(b[1], {0x20}) && echo == "`");
            b = captureAllBatches(StreamKeyboard::TargetLayout::EsEs, "^", &echo);
            CHECK(b.size() == 2 && checkVks(b[0], {0x10, 0xDB}) && checkVks(b[1], {0x20}) && echo == "^");

            // Italian KBDIT '^' is non-dead (single stroke); US QWERTY dead-key chars are single stroke.
            b = captureAllBatches(StreamKeyboard::TargetLayout::ItIt, "^", &echo);
            CHECK(b.size() == 1 && checkVks(b[0], {0x10, 0xBB}) && echo == "^");
            b = captureAllBatches(StreamKeyboard::TargetLayout::UsQwerty, "~^`", &echo);
            CHECK(b.size() == 3 && checkVks(b[0], {0x10, 0xC0}) && checkVks(b[1], {0x10, '6'}) &&
                  checkVks(b[2], {0xC0}) && echo == "~^`");

            // Queue-full guard: never enqueue an orphan dead key without its Space commit stroke.
            StreamKeyboard fkb(fonts);
            fkb.setTargetLayout(StreamKeyboard::TargetLayout::PtBr);
            fkb.open();
            for (int i = 0; i < 255; ++i) fkb.enqueueKey('A');
            fkb.enqueueText("~", false);
            CHECK(fkb.echoText().empty());
        }

        // Ctrl+letter shortcuts on AZERTY / QWERTZ must preserve physical letter remapping
        // (e.g. Ctrl+A on FrFr sends Ctrl+'Q', NOT Ctrl+'A' which would be Ctrl+Q!).
        auto captureCtrlKey = [&](StreamKeyboard::TargetLayout lay, int targetRow, int targetCol) {
            StreamKeyboard ckb(fonts);
            ckb.setTargetLayout(lay);
            ckb.open();
            bool cl = false;
            // Navigate from default (1,1) to Ctrl at (4,0) and toggle it on
            NavInput dn; dn.down = true;
            NavInput lt; lt.left = true;
            NavInput ac; ac.accept = true;
            ckb.handle(dn, cl); ckb.handle(dn, cl); ckb.handle(dn, cl);
            ckb.handle(lt, cl);
            ckb.handle(ac, cl);  // Ctrl toggled ON at (4,0)
            // Move up to targetRow, then right to targetCol
            NavInput up; up.up = true;
            NavInput rt; rt.right = true;
            for (int i = 0; i < 4 - targetRow; ++i) ckb.handle(up, cl);
            for (int i = 0; i < targetCol; ++i) ckb.handle(rt, cl);
            ckb.handle(ac, cl);
            std::vector<xc::input::KeyEvent> out;
            ckb.pump(1000, out);
            CHECK(ckb.echoText().empty());
            return out;
        };
        auto frCtrlA = captureCtrlKey(StreamKeyboard::TargetLayout::FrFr, 2, 1);  // 'a' at row 2, col 1
        CHECK(frCtrlA.size() == 2 && frCtrlA[0].vk == 0x11 && frCtrlA[1].vk == 'Q');
        auto deCtrlZ = captureCtrlKey(StreamKeyboard::TargetLayout::DeDe, 3, 1);  // 'z' at row 3, col 1
        CHECK(deCtrlZ.size() == 2 && deCtrlZ[0].vk == 0x11 && deCtrlZ[1].vk == 'Y');
    }

    // 5. UTF-8 Extended Latin transliteration + unsupported codepoint skip (no crash)
    {
        StreamKeyboard ukb(fonts);
        ukb.open();
        ukb.enqueueText("Caf\xC3\xA9 na\xC3\xAFve \xC3\x9F\xE2\x80\x94\xF0\x9F\x8E\x89", false);
        CHECK(ukb.echoText() == "Cafe naive ss-");
        CHECK(ukb.hasPending());
    }

    // 6. Localized OK / glyph styles (PS, Xbox, Switch) + circleConfirms + StreamMenu GFN legend
    const GlyphStyle styles[] = {GlyphStyle::PlayStation, GlyphStyle::Xbox, GlyphStyle::Switch};
    for (int l = 0; l < static_cast<int>(Language::Count); ++l) {
        xc::ui::setLanguage(static_cast<Language>(l));
        CHECK(std::strlen(xc::ui::tr(xc::ui::Str::StreamKbOk)) > 0);
        CHECK(std::strlen(xc::ui::tr(xc::ui::Str::StreamMenuGfnShortcuts)) > 0);
        auto containsDns = [](const char* s) {
            std::string lower(s ? s : "");
            for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            return lower.find("dns") != std::string::npos;
        };
        const char* genericNet = xc::ui::tr(xc::ui::Str::DnsLookupFailedGeneric);
        const char* noNet = xc::ui::tr(xc::ui::Str::NoInternetConnection);
        CHECK(genericNet && genericNet[0] != '\0' && !containsDns(genericNet));
        CHECK(noNet && noNet[0] != '\0' && !containsDns(noNet));
    }
    xc::ui::setLanguage(Language::PortugueseBR);
    kb.open();
    kb.enqueueText("user@mail.com", false);
    for (GlyphStyle st : styles) {
        xc::ui::g_glyphStyle.store(st);
        for (bool cc : {false, true}) {
            kb.setCircleConfirms(cc);
            kb.setDockTop(cc);
            kb.setEchoMasked(cc);
            xc::ui::Canvas kc = kb.render();
            CHECK(kc.width() == StreamKeyboard::kW && kc.height() == StreamKeyboard::kH);

            xc::ui::StreamMenu sm(fonts);
            sm.setGfnStream(true);
            sm.open(0, false, 0, 1, 0, false, true, false, 2, 15, cc, 0.0f, false, 100);
            xc::ui::StreamInfo info;
            xc::ui::Canvas mc = sm.renderMenu(info);
            CHECK(mc.width() == xc::ui::StreamMenu::kCombinedW && mc.height() == xc::ui::StreamMenu::kMenuH);
        }
    }

    xc::ui::g_glyphStyle.store(prevStyle);
    xc::ui::setLanguage(prevLang);
}

static void testMasterConnectButtonClick() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::Canvas canvas(1920, 1080);

    // GFN disconnected while Xbox connected: click "Conectar" on GamePass and Library tabs
    ui::AccountUiStatus st;
    st.xboxConnected = true;
    st.xboxGamertag = "Player";
    st.gfnConnected = false;
    app.setAccountStatus(st);
    app.showHome();
    app.setMasterTab(ui::MasterTab::GeForceNow);
    app.showTab(ui::Tab::GamePass);
    app.render(canvas, 1000);
    CHECK(app.onMouseDown(960.0f, 605.0f, 1).action == ui::Action::SignInGfn);
    CHECK(app.onMouseDown(200.0f, 605.0f, 1).action == ui::Action::None);

    app.showTab(ui::Tab::Library);
    app.render(canvas, 1016);
    CHECK(app.onMouseDown(960.0f, 605.0f, 1).action == ui::Action::SignInGfn);

    // Xbox disconnected while GFN connected: click "Conectar" on Xbox master tab
    st.xboxConnected = false;
    st.xboxGamertag.clear();
    st.gfnConnected = true;
    app.setAccountStatus(st);
    app.setMasterTab(ui::MasterTab::Xbox);
    app.showTab(ui::Tab::GamePass);
    app.render(canvas, 1032);
    CHECK(app.onMouseDown(960.0f, 605.0f, 1).action == ui::Action::SignInXbox);
    CHECK(app.onMouseDown(200.0f, 605.0f, 1).action == ui::Action::None);

    // GFN connecting in background during fast boot: block button & keep spinner animating
    st.xboxConnected = true;
    st.xboxGamertag = "Player";
    st.gfnConnected = false;
    st.gfnConnecting = true;
    app.setAccountStatus(st);
    app.setMasterTab(ui::MasterTab::GeForceNow);
    app.showTab(ui::Tab::GamePass);
    app.render(canvas, 2000);
    CHECK(app.handle(ui::NavInput{.accept = true, .nowMs = 2005}).action == ui::Action::None);
    CHECK(app.onMouseDown(960.0f, 605.0f, 1).action == ui::Action::None);
    CHECK(app.needsRedraw(2040));

    app.showTab(ui::Tab::Library);
    app.render(canvas, 2050);
    CHECK(app.handle(ui::NavInput{.accept = true, .nowMs = 2055}).action == ui::Action::None);
    CHECK(app.onMouseDown(960.0f, 605.0f, 1).action == ui::Action::None);

    // Account Center row 2 (SignInGfn) is also locked while gfnConnecting == true
    app.showAccountCenter();
    app.render(canvas, 2060);
    app.handle(ui::NavInput{.right = true, .nowMs = 2065});  // jump to right column row 2
    CHECK(app.handle(ui::NavInput{.accept = true, .nowMs = 2070}).action == ui::Action::None);
    st.gfnConnecting = false;
    app.setAccountStatus(st);
    app.render(canvas, 2080);
    CHECK(app.handle(ui::NavInput{.accept = true, .nowMs = 2085}).action == ui::Action::SignInGfn);

    // GFN Stores Modal ignores Sync/Link triggers while gfnStoreLink.busy is true (and active is false)
    st.gfnConnected = true;
    provider::GfnLinkedStoreInfo steamInfo;
    steamInfo.store = "STEAM";
    steamInfo.displayName = "Steam";
    steamInfo.linked = true;
    steamInfo.linkingSupported = true;
    steamInfo.syncSupported = true;
    st.gfnLinkedStores = {"STEAM"};
    st.gfnLinkedStoreDetails = {steamInfo};
    st.gfnStoreLink = provider::GfnStoreLinkStatus{};
    st.gfnStoreLink.busy = true;
    st.gfnStoreLink.active = false;
    st.gfnStoreLink.store = "steam";
    app.setAccountStatus(st);
    // Changing gfnConnected resets AccountCenter focus to 0 (left col), so jump right to row 2 first.
    app.handle(ui::NavInput{.right = true, .nowMs = 2088});
    // Right column rows when GFN connected: 2, 5, 3, 4, 6 -> 3x down from row 2 hits row 4 (GFN Stores)
    app.handle(ui::NavInput{.down = true, .nowMs = 2090});
    app.handle(ui::NavInput{.down = true, .nowMs = 2095});
    app.handle(ui::NavInput{.down = true, .nowMs = 2100});
    app.handle(ui::NavInput{.accept = true, .nowMs = 2105});  // open modal
    app.render(canvas, 2110);
    CHECK(app.needsRedraw(2150));
    app.handle(ui::NavInput{.right = true, .nowMs = 2155});  // col 1 (Sync) on Steam row 0
    CHECK(app.handle(ui::NavInput{.accept = true, .nowMs = 2160}).action == ui::Action::None);
    CHECK(app.handle(ui::NavInput{.triangle = true, .nowMs = 2165}).action == ui::Action::None);
    st.gfnStoreLink.busy = false;
    app.setAccountStatus(st);
    CHECK(app.handle(ui::NavInput{.accept = true, .nowMs = 2170}).action == ui::Action::SyncGfnStore);
}

static void testHomeRowVerticalNavigation() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);

    auto makeGfnTile = [](const std::string& id, const std::string& name) {
        ui::GameTile t;
        t.productId = id;
        t.titleId = id;
        t.name = name;
        t.playable = true;
        t.provider = provider::ProviderKind::GeForceNow;
        return t;
    };
    auto makeShelf = [&](const std::string& title, int count, const std::string& prefix, bool isGrid = false) {
        ui::GameRow r;
        r.title = title;
        r.isGrid = isGrid;
        for (int i = 0; i < count; ++i) {
            r.tiles.push_back(makeGfnTile(prefix + "_" + std::to_string(i), prefix + " " + std::to_string(i)));
        }
        return r;
    };

    ui::AccountUiStatus st;
    st.gfnConnected = true;
    st.gfnDisplayName = "Tester";
    app.setAccountStatus(st);
    app.showHome();
    app.setMasterTab(ui::MasterTab::GeForceNow);
    app.showTab(ui::Tab::GamePass);

    // 1. Unscrolled carousel -> carousel (row 0 card 2 -> Down -> row 1 card 2).
    const auto row0 = makeShelf("RPG", 10, "RPG");
    const auto row1 = makeShelf("Action", 10, "ACT");
    const auto row2 = makeShelf("Indie", 2, "IND");
    app.setCatalogState({row0, row1, row2}, {}, {}, true, true, {}, {}, false, 0, 0);

    app.handle(ui::NavInput{.right = true});
    app.handle(ui::NavInput{.right = true});
    CHECK(app.focusDescription() == "Game Pass row 0 card 2");

    app.handle(ui::NavInput{.down = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 2");

    // 2. Move horizontally in row 1 to card 0, then Up -> lands on row 0 card 0 (not stale card 2).
    app.handle(ui::NavInput{.left = true});
    app.handle(ui::NavInput{.left = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 0");
    app.handle(ui::NavInput{.up = true});
    CHECK(app.focusDescription() == "Game Pass row 0 card 0");

    // 3. Short-row clamping: row 0 card 4 -> row 1 card 4 -> row 2 (2 tiles) card 1 -> Up -> row 1 card 1.
    for (int i = 0; i < 4; ++i) app.handle(ui::NavInput{.right = true});
    CHECK(app.focusDescription() == "Game Pass row 0 card 4");
    app.handle(ui::NavInput{.down = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 4");
    app.handle(ui::NavInput{.down = true});
    CHECK(app.focusDescription() == "Game Pass row 2 card 1");
    app.handle(ui::NavInput{.up = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 1");

    // 4. Horizontally scrolled carousel -> unscrolled carousel aligns visually and returns cleanly.
    app.handle(ui::NavInput{.up = true});
    CHECK(app.focusDescription() == "Game Pass row 0 card 1");
    for (int i = 0; i < 7; ++i) app.handle(ui::NavInput{.right = true});
    CHECK(app.focusDescription() == "Game Pass row 0 card 8");
    app.handle(ui::NavInput{.down = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 6");
    app.handle(ui::NavInput{.up = true});
    CHECK(app.focusDescription() == "Game Pass row 0 card 8");

    // 5. Carousel <-> Grid (isGrid = true) transitions.
    const auto gTop = makeShelf("Top Shelf", 6, "TOP", false);
    const auto gMid = makeShelf("All Games", 9, "GRD", true);
    const auto gBot = makeShelf("Bottom Shelf", 6, "BOT", false);
    app.setCatalogState({gTop, gMid, gBot}, {}, {}, true, true, {}, {}, false, 0, 0);

    app.handle(ui::NavInput{.right = true});
    app.handle(ui::NavInput{.right = true});
    CHECK(app.focusDescription() == "Game Pass row 0 card 2");

    app.handle(ui::NavInput{.down = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 2");

    app.handle(ui::NavInput{.left = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 1");
    app.handle(ui::NavInput{.up = true});
    CHECK(app.focusDescription() == "Game Pass row 0 card 1");

    // Enter grid top row col 1 -> move down to grid bottom row col 7 -> down to bottom shelf col 1 ->
    // move up from bottom shelf col 1 -> enters grid bottom row col 7.
    app.handle(ui::NavInput{.down = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 1");
    app.handle(ui::NavInput{.down = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 7");
    app.handle(ui::NavInput{.down = true});
    CHECK(app.focusDescription() == "Game Pass row 2 card 1");
    app.handle(ui::NavInput{.up = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 7");
}

static void testStreamMenuResolutionAutoApply() {
    using xc::ui::MenuAction;
    using xc::ui::StreamMenu;
    xc::ui::Fonts fonts;
    fonts.load("assets/fonts");
    StreamMenu menu(fonts);

    // Open menu at 1080p (resolution=0), navigate to Quality tab -> Resolution row.
    // StreamMenu::open(resolution, showStats, sharpness, deband, upscaler, ...)
    menu.open(0, false, 0, 0, 0, false, true);
    CHECK(menu.isOpen());
    CHECK(menu.resolution() == 0);

    // Navigate down in General tab to Resolution:
    // XboxButton -> Stats -> Upscaler -> Sharpness -> Deband -> Resolution (5 downs with default UiCaps).
    xc::ui::NavInput down{};
    down.down = true;
    for (int i = 0; i < 5; ++i) CHECK(menu.handle(down) == MenuAction::None);

    // Left from 1080p (0) moves directly to 720p (1) and auto-applies immediately (no Accept required).
    xc::ui::NavInput left{};
    left.left = true;
    CHECK(menu.handle(left) == MenuAction::Resolution);
    CHECK(menu.resolution() == 1);

    // Right steps back through 1080p (0) -> 1080p HQ (4) -> Best/1440p (2).
    xc::ui::NavInput right{};
    right.right = true;
    CHECK(menu.handle(right) == MenuAction::Resolution && menu.resolution() == 0);
    CHECK(menu.handle(right) == MenuAction::Resolution && menu.resolution() == 4);
    CHECK(menu.handle(right) == MenuAction::Resolution && menu.resolution() == 2);

    // Bitrate row in StreamMenu: verify 5..75 (1 Mbps step) + Auto at end, no Unlimited.
    CHECK(StreamMenu::formatBitrateLabel(0) == "Automatic");
    CHECK(StreamMenu::formatBitrateLabel(-1) == "Automatic");
    CHECK(StreamMenu::formatBitrateLabel(5) == "5 Mbps");
    CHECK(StreamMenu::formatBitrateLabel(37) == "37 Mbps");
    CHECK(StreamMenu::formatBitrateLabel(75) == "75 Mbps");
}

static void testResolutionProgressBarAndMenuWidget() {
    using namespace xc::ui;
    Fonts fonts;
    fonts.load("assets/fonts");
    setLanguage(Language::PortugueseBR);

    const std::string title = trf(Str::ResSwitchingTitle, "1080p HQ");
    const std::string subWait = tr(Str::ResSwitchWaitingServer);
    const std::string subHq = tr(Str::ResSwitchReconnectingHq);
    const std::string doneTitle = trf(Str::ResSwitchDoneTitle, "1080p HQ");
    const std::string doneSub = tr(Str::ResSwitchDoneSub);

    Canvas p0 = renderProgressPanel(fonts, title, subWait, 0.0f, false);
    Canvas p55 = renderProgressPanel(fonts, title, subHq, 0.55f, false);
    Canvas p100 = renderProgressPanel(fonts, doneTitle, doneSub, 1.0f, true);
    CHECK(p0.width() >= 480 && p0.height() >= 80);
    CHECK(p55.width() >= 480 && p55.height() >= 80);
    CHECK(p100.width() >= 480 && p100.height() >= 80);

    // Ensure progress fill actually draws green pixels at 55% and 100%.
    auto countGreen = [](const Canvas& c) {
        int n = 0;
        const uint32_t* px = c.data();
        const size_t total = static_cast<size_t>(c.width()) * c.height();
        for (size_t i = 0; i < total; ++i) {
            const uint8_t r = px[i] & 0xFFu;
            const uint8_t g = (px[i] >> 8) & 0xFFu;
            const uint8_t b = (px[i] >> 16) & 0xFFu;
            if (g >= 180 && r < 150 && b < 180) ++n;
        }
        return n;
    };
    const int g0 = countGreen(p0);
    const int g55 = countGreen(p55);
    const int g100 = countGreen(p100);
    CHECK(g55 > g0);
    CHECK(g100 > g55);

    StreamMenu menu(fonts);
    menu.open(4, false);
    StreamInfo info;
    Canvas base = menu.renderMenu(info);
    StreamMenu::ProgressBanner banner{true, false, 0.78f, title, subHq};
    menu.setResolutionProgress(banner);
    Canvas withBar = menu.renderMenu(info);
    CHECK(withBar.width() == base.width());
    CHECK(withBar.height() == base.height());
    menu.clearResolutionProgress();
    Canvas cleared = menu.renderMenu(info);
    CHECK(cleared.width() == base.width());
    CHECK(cleared.height() == base.height());

    setLanguage(Language::English);
}

static void testGfnServicePlayErrorAndLockFreeScreen() {
    const std::string entMsg =
        ui::formatGfnServicePlayError("GFN session start failed: HTTP 403: ENTITLEMENT_FAILURE_STATUS 8A910006");
    CHECK(!entMsg.empty());
    CHECK(entMsg == ui::tr(ui::Str::GfnEntitlementDenied));
    CHECK(entMsg.find("8A910006") != std::string::npos);

    const std::string limMsg =
        ui::formatGfnServicePlayError("GFN session start failed: HTTP 500: STREAMING_NOT_ALLOWED_IN_LIMITED_MODE 8A91000D");
    CHECK(!limMsg.empty());
    CHECK(limMsg == ui::tr(ui::Str::GfnLimitedModeDenied));
    CHECK(limMsg.find("8A91000D") != std::string::npos);

    const std::string limitExceededMsg =
        ui::formatGfnServicePlayError("GFN session start failed: HTTP 403: SESSION_LIMIT_EXCEEDED_STATUS 4AF1201A");
    CHECK(!limitExceededMsg.empty());
    CHECK(limitExceededMsg == ui::tr(ui::Str::GfnSessionLimitExceeded));
    CHECK(limitExceededMsg.find("4AF1201A") != std::string::npos);

    for (int i = 0; i < static_cast<int>(ui::Language::Count); ++i) {
        ui::setLanguage(static_cast<ui::Language>(i));
        CHECK(std::string(ui::tr(ui::Str::GfnResumingSession)).size() > 0);
        CHECK(std::string(ui::tr(ui::Str::GfnSessionLimitExceeded)).find("4AF1201A") != std::string::npos);
    }
    ui::setLanguage(ui::Language::English);

    CHECK(ui::formatGfnServicePlayError("unrelated error").empty());

    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi ui(fonts, images);
    CHECK(ui.screen() == ui::Screen::Splash);
    ui.showHome();
    CHECK(ui.screen() == ui::Screen::Home);
    ui.showAccountCenter();
    CHECK(ui.screen() == ui::Screen::AccountCenter);
    ui.showHome();
    CHECK(ui.screen() == ui::Screen::Home);
}

static void testTouchOverlayRedesignAndEmptyStatsSuppression() {
    ui::Fonts fonts;

    // 1. Fixed thumbsticks: touching off-center inside stick deflects immediately without re-anchoring;
    //    touching outside stick circle in old dynamic quadrant does NOT float LeftStick.
    {
        ui::TouchPadOverlay overlay(fonts);
        overlay.reset();

        CHECK(overlay.hitTest(520.0f, 440.0f) == ui::TouchControl::None);
        app::shell::TouchEvent down{app::shell::TouchEvent::Kind::Down, 1, 250.0f + 60.0f, 545.0f};
        CHECK(overlay.onTouch(down));
        CHECK(overlay.state().leftStickX > 0.35f);
        app::shell::TouchEvent up{app::shell::TouchEvent::Kind::Up, 1, 250.0f + 60.0f, 545.0f};
        CHECK(overlay.onTouch(up));
        CHECK(overlay.state().leftStickX == 0.0f);

        // Free-space trackpad tap while a physical gamepad suppresses the overlay
        // must NOT unexpectedly wake up the virtual gamepad in KBM/GFN mode.
        uint64_t t = platform::nowMs() + 100;
        for (int i = 0; i < 20; ++i) {
            overlay.update(t, true, true, t);
            t += 16;
        }
        CHECK(!overlay.isVisible());
        app::shell::TouchEvent freeTap{app::shell::TouchEvent::Kind::Down, 2, 960.0f, 540.0f};
        CHECK(!overlay.onTouch(freeTap));
        const uint64_t physAt = t;
        for (int i = 0; i < 10; ++i) {
            overlay.update(t, true, false, physAt);
            t += 16;
        }
        CHECK(!overlay.isVisible());

        // Touching a virtual button while physical-suppressed wakes overlay AND immediately
        // reports state().connected == true (even before fade-in ticks opacity > 0).
        app::shell::TouchEvent wakeA{app::shell::TouchEvent::Kind::Down, 3, 1655.0f, 685.0f};
        CHECK(overlay.onTouch(wakeA));
        CHECK(overlay.state().connected);
        CHECK(overlay.state().btnA);
        wakeA.kind = app::shell::TouchEvent::Kind::Up;
        CHECK(overlay.onTouch(wakeA));
    }

    // 2. Controller-only free-space right stick camera control (no visual right stick circle)
    {
        ui::TouchPadOverlay overlay(fonts);
        overlay.reset();
        overlay.setFreeSpaceRightStick(true);
        CHECK(overlay.freeSpaceRightStick());

        // Right stick fixed circle is hidden in hitTest (routed through free-space instead)
        CHECK(overlay.hitTest(1355.0f, 825.0f) == ui::TouchControl::None);

        // D-pad inner deadzone must NOT hijack camera
        app::shell::TouchEvent dpadCenter{app::shell::TouchEvent::Kind::Down, 9, 520.0f, 830.0f};
        CHECK(!overlay.onTouch(dpadCenter));

        // Touch in free center space starts at zero deflection (no jump), drags smoothly,
        // and does NOT mark the invisible right-stick overlay dirty (avoids 60 Hz full-screen redraws).
        overlay.clearDirty();
        app::shell::TouchEvent camDown{app::shell::TouchEvent::Kind::Down, 10, 960.0f, 540.0f};
        CHECK(overlay.onTouch(camDown));
        CHECK(!overlay.isDirty());
        CHECK(overlay.state().rightStickX == 0.0f && overlay.state().rightStickY == 0.0f);

        app::shell::TouchEvent camDrag{app::shell::TouchEvent::Kind::Motion, 10, 1045.0f, 540.0f};
        CHECK(overlay.onTouch(camDrag));
        CHECK(!overlay.isDirty());
        CHECK(overlay.state().rightStickX > 0.6f);
        CHECK(std::abs(overlay.state().rightStickY) < 0.05f);

        // Simultaneous button press + free-space camera control (button DOES mark overlay dirty)
        app::shell::TouchEvent btnA{app::shell::TouchEvent::Kind::Down, 11, 1655.0f, 685.0f};
        CHECK(overlay.onTouch(btnA));
        CHECK(overlay.isDirty());
        CHECK(overlay.state().btnA);
        CHECK(overlay.state().rightStickX > 0.6f);

        // Second free-space finger does not steal active right-stick gesture
        app::shell::TouchEvent strayFree{app::shell::TouchEvent::Kind::Down, 12, 850.0f, 400.0f};
        CHECK(!overlay.onTouch(strayFree));

        // Lifting camera finger resets right stick cleanly while A remains held (still not dirty)
        overlay.clearDirty();
        app::shell::TouchEvent camUp{app::shell::TouchEvent::Kind::Up, 10, 1045.0f, 540.0f};
        CHECK(overlay.onTouch(camUp));
        CHECK(!overlay.isDirty());
        CHECK(overlay.state().rightStickX == 0.0f && overlay.state().rightStickY == 0.0f);
        CHECK(overlay.state().btnA);

        btnA.kind = app::shell::TouchEvent::Kind::Up;
        CHECK(overlay.onTouch(btnA));
    }

    // 3. Vector keyboard icon has NO dark solid background rectangle (corners & gaps stay transparent)
    {
        ui::Canvas c(60, 52);
        c.clearTransparent();
        ui::TouchPadOverlay::drawKeyboardIcon(c, ui::Rect{0, 0, 60, 52}, 1.0f);
        const auto alphaAt = [&](int x, int y) -> uint8_t {
            return static_cast<uint8_t>((c.data()[static_cast<size_t>(y) * c.width() + x] >> 24) & 0xFFu);
        };
        CHECK(alphaAt(0, 0) == 0);
        CHECK(alphaAt(59, 0) == 0);
        CHECK(alphaAt(0, 51) == 0);
        CHECK(alphaAt(59, 51) == 0);
        int litPixels = 0;
        for (int i = 0; i < c.width() * c.height(); ++i) {
            if (((c.data()[i] >> 24) & 0xFFu) >= 180u) ++litPixels;
        }
        CHECK(litPixels > 100 && litPixels < (c.width() * c.height()) / 2);

        // Tiny bounds (< 32x28) must safely no-op without overflowing keycaps outside the frame.
        ui::Canvas tiny(24, 18);
        tiny.clearTransparent();
        ui::TouchPadOverlay::drawKeyboardIcon(tiny, ui::Rect{0, 0, 24, 18}, 1.0f);
        bool anyTinyLit = false;
        for (int i = 0; i < tiny.width() * tiny.height(); ++i) {
            if (((tiny.data()[i] >> 24) & 0xFFu) != 0u) { anyTinyLit = true; break; }
        }
        CHECK(!anyTinyLit);
    }

    // 4. Empty stats bar suppression when statsMask == 0 or selected metrics have no data
    {
        ui::StreamMenu menu(fonts);
        menu.setStatsMask(0);
        ui::StreamInfo info{};
        info.degraded = false;
        info.qp = -1.0f;
        CHECK(!menu.hasVisibleStats(info));
        ui::Canvas empty = menu.renderStats(info);
        CHECK(empty.width() == 0 && empty.height() == 0);

        // StatsMic while muted & StatsQp before first frame must also report !hasVisibleStats
        menu.setMicMuted(true);
        menu.setStatsMask(ui::StatsMic | ui::StatsQp | ui::StatsDelay);
        CHECK(!menu.hasVisibleStats(info));
        ui::Canvas emptyMetrics = menu.renderStats(info);
        CHECK(emptyMetrics.width() == 0 && emptyMetrics.height() == 0);

        menu.setMicMuted(false);
        CHECK(menu.hasVisibleStats(info));
        ui::Canvas micShown = menu.renderStats(info);
        CHECK(micShown.width() > 0 && micShown.height() > 0);

        menu.setStatsMask(0);
        info.degraded = true;
        CHECK(menu.hasVisibleStats(info));
        ui::Canvas warn = menu.renderStats(info);
        CHECK(warn.width() > 0 && warn.height() > 0);

        info.degraded = false;
        menu.setStatsMask(ui::StatsFps);
        CHECK(menu.hasVisibleStats(info));
        ui::Canvas fps = menu.renderStats(info);
        CHECK(fps.width() > 0 && fps.height() > 0);
    }
}

static void testTouchOnlyHintsAndSettingsNoOpGuard() {
    ui::Fonts fonts;
    CHECK(fonts.load("assets/fonts"));
    ui::ImageCache images([] {}, 1u << 20);
    const bool prevKb = ui::g_keyboardHints.load();

    // 1. Home shoulder/footer hint badges are hidden when !g_keyboardHints && !input::hasGamepad(),
    //    and appear once g_keyboardHints is enabled.
    if (!input::hasGamepad()) {
        ui::AppUi app(fonts, images);
        ui::UiCaps caps;
        caps.desktopWindow = true;
        caps.openUrl = true;
        app.setCaps(caps);
        app.setSettings(ui::SettingsChoice{});
        app.showHome();

        ui::Canvas cTouch(1920, 1080);
        ui::Canvas cKb(1920, 1080);
        ui::g_keyboardHints = false;
        app.render(cTouch, 100);
        ui::g_keyboardHints = true;
        app.render(cKb, 100);

        auto countDiff = [&](int x0, int y0, int x1, int y1) {
            int diff = 0;
            const int w = cTouch.width();
            const uint32_t* pTouch = cTouch.data();
            const uint32_t* pKb = cKb.data();
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    if (pTouch[y * w + x] != pKb[y * w + x]) ++diff;
                }
            }
            return diff;
        };
        // Bottom footer hints region & top tab shoulder badges region
        CHECK(countDiff(600, 1000, 1880, 1070) > 200);
        CHECK(countDiff(480, 24, 1440, 114) > 100);
    }
    ui::g_keyboardHints = prevKb;

    // 2. Issue #924: Left/Right on action-only rows, clamped bitrate slider bounds, and
    //    accepting an unchanged dropdown selection must NOT emit Action::SettingsChanged.
    {
        ui::AppUi app(fonts, images);
        ui::UiCaps caps;
        caps.desktopWindow = true;
        caps.openUrl = true;
        app.setCaps(caps);
        ui::SettingsChoice initial;
        initial.maxBitrateMbps = 0;  // Auto (max slider index)
        app.setSettings(initial);
        app.showHome();

        ui::NavInput openNav;
        openNav.options = true;
        openNav.nowMs = 100;
        app.handle(openNav);
        CHECK(app.screen() == ui::Screen::Settings);

        const auto rows = ui::visibleSettingsRows(caps);
        auto walkToRow = [&](int targetRow, uint64_t& t) {
            for (size_t i = 0; i < rows.size() + 2 && app.settingsFocus() != targetRow; ++i) {
                ui::NavInput d;
                d.down = true;
                d.nowMs = t += 50;
                app.handle(d);
            }
            CHECK(app.settingsFocus() == targetRow);
        };

        uint64_t t = 200;
        // Action-only row: Account Center
        walkToRow(ui::kAccountCenterSetting, t);
        CHECK(app.handle(ui::NavInput{.right = true, .nowMs = t += 50}).action == ui::Action::None);
        CHECK(app.handle(ui::NavInput{.left = true, .nowMs = t += 50}).action == ui::Action::None);

        // Bitrate slider clamped at Auto (right = no-op) and 5 Mbps (left = no-op)
        walkToRow(10, t);
        CHECK(app.handle(ui::NavInput{.right = true, .nowMs = t += 50}).action == ui::Action::None);
        auto downEv = app.handle(ui::NavInput{.left = true, .nowMs = t += 50});
        CHECK(downEv.action == ui::Action::SettingsChanged);
        CHECK(downEv.settings.maxBitrateMbps == 75);

        ui::SettingsChoice minBr = downEv.settings;
        minBr.maxBitrateMbps = 5;
        app.setSettings(minBr);
        CHECK(app.handle(ui::NavInput{.left = true, .nowMs = t += 50}).action == ui::Action::None);

        // Unchanged dropdown accept on Language row (row 0) emits Action::None
        walkToRow(0, t);
        CHECK(app.handle(ui::NavInput{.accept = true, .nowMs = t += 50}).action == ui::Action::None);
        CHECK(app.handle(ui::NavInput{.accept = true, .nowMs = t += 50}).action == ui::Action::None);
    }
}

static void testOnboardingHybridAnimation() {
    using namespace xc::ui;

    // Helper: create synthetic Xbox-like and GFN-like 960x540 images with orb/circuits.
    auto makeArt = [](bool gfn) {
        Image img;
        img.w = OnboardingAnimator::kProcW;
        img.h = OnboardingAnimator::kProcH;
        img.opaque = true;
        img.px.assign(static_cast<size_t>(img.w) * img.h, gfn ? rgba(14, 18, 16, 255) : rgba(6, 28, 14, 255));
        if (!gfn) {
            // Emerald volumetric clouds & bright central orb around (324, 272).
            for (int y = 0; y < img.h; ++y) {
                for (int x = 0; x < img.w; ++x) {
                    const float dx = static_cast<float>(x) - img.w * 0.338f;
                    const float dy = static_cast<float>(y) - img.h * 0.505f;
                    const float d = std::sqrt(dx * dx + dy * dy);
                    if (d < 55.0f) {
                        img.px[static_cast<size_t>(y) * img.w + x] = rgba(80, 235, 110, 255);
                    } else if (((x / 32 + y / 32) & 1) == 0) {
                        img.px[static_cast<size_t>(y) * img.w + x] = rgba(16, 90, 40, 255);
                    }
                }
            }
        } else {
            // Bright lime-green radial circuit traces around GFN core (616, 272).
            for (int x = 670; x < 880; ++x) {
                img.px[static_cast<size_t>(272) * img.w + x] = rgba(155, 255, 50, 255);
                img.px[static_cast<size_t>(273) * img.w + x] = rgba(155, 255, 50, 255);
            }
            for (int y = 120; y < 420; ++y) {
                img.px[static_cast<size_t>(y) * img.w + 760] = rgba(155, 255, 50, 255);
            }
        }
        return img;
    };

    // 1. Procedural animation: only focused side advances; pixels animate; orb center stays steady.
    {
        OnboardingAnimator anim;
        anim.initFromImagesForTest(makeArt(false), makeArt(true));
        CHECK(anim.isLoaded());
        CHECK(anim.isProceduralActive(0) && anim.isProceduralActive(1));
        CHECK(!anim.hasVideo(0) && !anim.hasVideo(1));
        CHECK(anim.estimatedBytes() > 0);

        CHECK(anim.step(0, 1000));
        CHECK(anim.frameStepCount(0) == 1 && anim.frameStepCount(1) == 0);
        const auto xboxAtStart = anim.leftColor().px;
        const size_t orbIdx = static_cast<size_t>(272) * OnboardingAnimator::kProcW + 324;
        const uint32_t orbPx0 = xboxAtStart[orbIdx];

        // Calling within base interval does not step.
        CHECK(!anim.step(0, 1010));
        CHECK(anim.frameStepCount(0) == 1);

        // Advancing focused Xbox by 1.2s animates clouds/rays while GFN remains paused.
        CHECK(anim.step(0, 1080));
        CHECK(anim.step(0, 1160));
        CHECK(anim.frameStepCount(0) == 3 && anim.frameStepCount(1) == 0);
        CHECK(anim.leftColor().px != xboxAtStart);
        const float xboxPhaseBeforeSwitch = anim.sidePhaseSeconds(0);
        CHECK(xboxPhaseBeforeSwitch > 0.0f);
        // Orb center shouldn't warp wildly (only gentle breathing <= +/- 20 per channel).
        const uint32_t orbPx1 = anim.leftColor().px[orbIdx];
        CHECK(std::abs(static_cast<int>(orbPx1 & 0xFFu) - static_cast<int>(orbPx0 & 0xFFu)) <= 24);

        // Switching focus to GFN steps ONLY GFN; bright circuit trace pixels pulse cleanly.
        const auto gfnBefore = anim.rightColor().px;
        CHECK(anim.step(1, 2250));
        CHECK(anim.frameStepCount(0) == 3 && anim.frameStepCount(1) == 1);
        const auto gfnFrame1 = anim.rightColor().px;
        CHECK(anim.step(1, 2340));
        CHECK(anim.step(1, 2430));
        CHECK(anim.frameStepCount(0) == 3 && anim.frameStepCount(1) == 3);
        CHECK(anim.rightColor().px != gfnFrame1 || anim.rightColor().px != gfnBefore);

        // Returning to Xbox even 60s later resumes Xbox seamlessly from its paused phase (no jump).
        CHECK(anim.step(0, 62430));
        CHECK(std::fabs(anim.sidePhaseSeconds(0) - xboxPhaseBeforeSwitch) < 1e-4f);

        // release() frees 100% of buffers.
        anim.release();
        CHECK(!anim.isLoaded());
        CHECK(anim.estimatedBytes() == 0);
    }

    // 2. Video preference, focus-switch onPause(), and seamless runtime fallback to procedural.
    {
        struct MockVideo final : public LoopVideoSource {
            int advanceCalls = 0;
            int pauseCalls = 0;
            int failAfter = 2;
            bool released = false;
            bool advance(uint64_t, Image& out) override {
                ++advanceCalls;
                if (advanceCalls > failAfter) return false;
                out.w = 64;
                out.h = 36;
                out.opaque = true;
                out.px.assign(64u * 36u, rgba(static_cast<uint8_t>(20 * advanceCalls), 200, 90, 255));
                return true;
            }
            void onPause() override { ++pauseCalls; }
            void release() override { released = true; }
            int width() const override { return 64; }
            int height() const override { return 36; }
            double fps() const override { return 24.0; }
            uint64_t decodedFrameCount() const override { return static_cast<uint64_t>(advanceCalls); }
            uint64_t loopCount() const override { return 0; }
        };

        auto mockPtr = std::make_unique<MockVideo>();
        MockVideo* rawMock = mockPtr.get();

        OnboardingAnimator anim;
        anim.initFromImagesForTest(makeArt(false), makeArt(true), std::move(mockPtr), nullptr);
        CHECK(anim.hasVideo(0) && !anim.isProceduralActive(0));
        CHECK(!anim.hasVideo(1) && anim.isProceduralActive(1));

        CHECK(anim.step(0, 1000));
        CHECK(rawMock->advanceCalls == 1);
        CHECK(anim.leftColor().w == 64 && anim.leftColor().h == 36);
        // Grayscale is computed live from the active video frame (no stale static JPG gray ghosting).
        CHECK(anim.leftGray().px.empty() && anim.rightGray().px.empty());
        {
            Canvas splitCanvas(128, 72);
            splitCanvas.drawDiagonalSplit(anim.leftColor(), anim.leftGray(),
                                          anim.rightColor(), anim.rightGray(),
                                          64.0f, 64.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0, 0,
                                          rgba(0, 0, 0, 0), rgba(0, 0, 0, 0));
            const uint32_t grayPx = splitCanvas.data()[static_cast<size_t>(36) * 128 + 16];
            const uint32_t expectedLuma = (54u * 20u + 183u * 200u + 19u * 90u) >> 8;
            CHECK(std::abs(static_cast<int>(grayPx & 0xFFu) - static_cast<int>(expectedLuma)) <= 2);
            CHECK((grayPx & 0xFFu) == ((grayPx >> 8) & 0xFFu));
        }

        // Focus switch to GFN pauses Xbox video.
        CHECK(anim.step(1, 1100));
        CHECK(rawMock->pauseCalls == 1);

        // Returning to Xbox advances video once more, then triggers runtime fallback on 3rd call.
        CHECK(anim.step(0, 1200));
        CHECK(rawMock->advanceCalls == 2);
        CHECK(anim.hasVideo(0));

        CHECK(anim.step(0, 1300));
        CHECK(!anim.hasVideo(0));
        CHECK(anim.isProceduralActive(0));
        CHECK(anim.leftColor().w == OnboardingAnimator::kProcW &&
              anim.leftColor().h == OnboardingAnimator::kProcH);

        anim.release();
        CHECK(anim.estimatedBytes() == 0);
    }

    // 3. AppUi Onboarding lifecycle: allocates on Onboarding render, frees immediately on exit.
    {
        Fonts fonts;
        ImageCache images([] {});
        AppUi app(fonts, images);
        app.showOnboarding();
        CHECK(app.screen() == Screen::Onboarding);

        Canvas c(1920, 1080);
        app.render(c, 1000);
        CHECK(app.onboardingMemoryBytes() > 0);
        CHECK(app.needsRedraw(1100));
        CHECK(app.targetFrameIntervalMs() >= OnboardingAnimator::kBaseIntervalMs);

        // Leaving Onboarding via any screen transition immediately releases all onboarding buffers.
        app.showSignInProvider(provider::ProviderKind::XboxCloud, "ABCD1234", "https://microsoft.com/link");
        CHECK(app.onboardingMemoryBytes() == 0);

        app.showOnboarding();
        app.render(c, 1200);
        CHECK(app.onboardingMemoryBytes() > 0);

        app.showHome();
        CHECK(app.onboardingMemoryBytes() == 0);

        app.showOnboarding();
        app.render(c, 1400);
        CHECK(app.onboardingMemoryBytes() > 0);

        app.showAccountCenter();
        CHECK(app.onboardingMemoryBytes() == 0);

        app.showOnboarding();
        app.render(c, 1600);
        CHECK(app.onboardingMemoryBytes() > 0);

        app.showStreaming();
        CHECK(app.onboardingMemoryBytes() == 0);

        app.showOnboarding();
        app.render(c, 1800);
        CHECK(app.onboardingMemoryBytes() > 0);

        app.showError("err", "detail");
        CHECK(app.onboardingMemoryBytes() == 0);
    }
}

static void testSearchIdleCaretAndToastRedraw() {
    using namespace xc::ui;
    Fonts fonts{};
    ImageCache images([] {});
    AppUi app(fonts, images);
    Canvas c(1920, 1080);

    // Populate Home and enter Search (searchOnKeys_ == true).
    app.showHome();
    NavInput openSearch{};
    openSearch.triangle = true;
    app.handle(openSearch);
    CHECK(app.wantsTextInput());
    CHECK(app.needsRedraw(100));

    // Render at t=100 (caret phase 0 -> ON). Subsequent frames within [100..529] MUST stay idle!
    app.render(c, 100);
    CHECK(!app.needsRedraw(116));
    CHECK(!app.needsRedraw(250));
    CHECK(!app.needsRedraw(529));

    // At t=530 (caret phase 1 -> OFF), needsRedraw flips true exactly on the blink edge.
    CHECK(app.needsRedraw(530));
    app.render(c, 530);
    CHECK(!app.needsRedraw(546));
    CHECK(!app.needsRedraw(1059));

    // At t=1060 (caret phase 2 -> ON), needsRedraw flips true again.
    CHECK(app.needsRedraw(1060));
    app.render(c, 1060);
    CHECK(!app.needsRedraw(1100));

    // Leave search back to Home, then trigger a toast and verify zero 60 FPS spin until expiry.
    NavInput closeSearch{};
    closeSearch.back = true;
    app.handle(closeSearch);
    app.render(c, 1200);
    CHECK(!app.needsRedraw(1216));

    app.showToast("Saved");
    CHECK(app.needsRedraw(2000));
    app.render(c, 2000);
    // Toast lasts 3500 ms (until t=5500): must NOT request redraws in between.
    CHECK(!app.needsRedraw(2016));
    CHECK(!app.needsRedraw(3500));
    CHECK(!app.needsRedraw(5499));
    // At expiry deadline (t=5500), requests one redraw to clear toast, then stays idle.
    CHECK(app.needsRedraw(5500));
    app.render(c, 5500);
    CHECK(!app.needsRedraw(5516));
    CHECK(!app.needsRedraw(7000));
}

static void testLote3KoreanI18nAndLayoutFixes() {
    using namespace xc::ui;

    // 1. fold() preserves Korean Hangul syllables and Jamo while keeping Latin-1 folding & symbol stripping.
    CHECK(fold("스타필드") == "스타필드");
    CHECK(fold("ㅎㄱ") == "ㅎㄱ");
    CHECK(fold("포트나이트 (Fortnite)") == "포트나이트  fortnite ");
    CHECK(fold("São Paulo") == "sao paulo");
    CHECK(fold("Halo™") == "halo ");

    // 2. kKeptLanguages includes Korean ("ko").
    bool hasKo = false;
    for (const char* lang : xc::xcloud::kKeptLanguages) {
        if (std::string(lang) == "ko") hasKo = true;
    }
    CHECK(hasKo);

    // 3. Korean LanguageNoun is "한국어" (not "영어") and newly added Loft/TCG keys translate cleanly.
    const Language prevLang = language();
    setLanguage(Language::Korean);
    CHECK(std::string(tr(Str::LanguageNoun)) == "한국어");
    CHECK(std::string(xc::loft::loftText("Música do Loft")) == "로프트 음악");
    CHECK(std::string(xc::loft::loftText("Booster PSBox TCG")) == "PSBox TCG 부스터");
    CHECK(std::string(xc::loft::loftText("Sala Online PIN: ")) == "온라인 방 PIN: ");
    CHECK(std::string(xc::loft::tcg::tcgText("Jogador 1")) == "플레이어 1");
    CHECK(std::string(xc::loft::tcg::tcgText("Pronto para Duelar")) == "듀얼 준비 완료");

    setLanguage(Language::English);
    CHECK(std::string(xc::loft::loftText("Música do Loft")) == "Loft Music");
    CHECK(std::string(xc::loft::loftText("Comer")) == "Eat");
    CHECK(std::string(xc::loft::loftText("Beber")) == "Drink");
    CHECK(std::string(xc::loft::tcg::tcgText("Assistir Partida")) == "Spectate Match");
    setLanguage(prevLang);

    // 4. UTF-8 safe popping never leaves split multi-byte sequences.
    std::string koName = "스타필드";
    utf8PopBack(koName);
    CHECK(koName == "스타필");
    utf8PopBack(koName);
    CHECK(koName == "스타");
    std::string latinName = "Café";
    utf8PopBack(latinName);
    CHECK(latinName == "Caf");

    // 5. Console screen scroll brings focused items beyond rightEdge into view.
    //    16:9: margin=96, rightEdge=1824, cardW=480, gap=40 -> 3 cards visible.
    CHECK(consoleScrollStart(0, 6, 96, 1824, 480, 40) == 0);
    CHECK(consoleScrollStart(2, 6, 96, 1824, 480, 40) == 0);
    CHECK(consoleScrollStart(3, 6, 96, 1824, 480, 40) == 1);
    CHECK(consoleScrollStart(5, 6, 96, 1824, 480, 40) == 3);
    //    4:3 compact: margin=264, rightEdge=1656, cardW=430, gap=32 -> 3 cards visible.
    CHECK(consoleScrollStart(4, 6, 264, 1656, 430, 32) == 2);

    // 6. streamAspect Zoom/Stretch must NOT leak to full-frame 16:9 minigames when !streaming.
    CHECK(!shouldFillFullDisplay(1920, 1080, false, true, 1));
    CHECK(!shouldFillFullDisplay(1920, 1080, false, true, 2));
    CHECK(!shouldFillFullDisplay(640, 480, false, true, 2));
    CHECK(shouldFillFullDisplay(640, 480, false, false, 0));   // compact 4:3 UI/Loft fills
    CHECK(shouldFillFullDisplay(640, 480, true, false, 2));    // streaming Zoom fills
    CHECK(shouldFillFullDisplay(1920, 1080, true, false, 1));  // streaming Stretch fills

    // 7. windowToLogicalCoords matches gpu.cpp 4:3 centered crop ([240..1680]) in compact UI mode.
    float lx = 0.0f, ly = 0.0f;
    CHECK(windowToLogicalCoords(0.0f, 0.0f, 640, 480, {}, 1920, 1080, false, false, lx, ly));
    CHECK(std::fabs(lx - 240.0f) < 1.0f && std::fabs(ly - 0.0f) < 1.0f);
    CHECK(windowToLogicalCoords(320.0f, 240.0f, 640, 480, {}, 1920, 1080, false, false, lx, ly));
    CHECK(std::fabs(lx - 960.0f) < 1.0f && std::fabs(ly - 540.0f) < 1.0f);
    CHECK(windowToLogicalCoords(640.0f, 480.0f, 640, 480, {}, 1920, 1080, false, false, lx, ly));
    CHECK(std::fabs(lx - 1680.0f) < 1.0f && std::fabs(ly - 1080.0f) < 1.0f);
    // In 16:9 full-frame minigame (uiFull=true) on 640x480, letterbox maps 0..640 -> 0..1920.
    CHECK(windowToLogicalCoords(0.0f, 240.0f, 640, 480, {}, 1920, 1080, false, true, lx, ly));
    CHECK(std::fabs(lx - 0.0f) < 1.0f && std::fabs(ly - 540.0f) < 1.0f);

    // 8. Chained font fallback (custom font -> Inter-Bold -> NanumGothic) measures Hangul > 0,
    //    and Font::loadMemory() supports valid "ttcf" TrueType Collection headers while rejecting truncated ones.
    Fonts fonts{};
    fonts.load("assets/fonts");
    if (fonts.cjkFallback.loaded()) {
        Font chained;
        // Reuse regular's font file as primary and chain via fonts.bold -> cjkFallback.
        CHECK(chained.load("assets/fonts/Inter-Regular.ttf") || chained.load("../assets/fonts/Inter-Regular.ttf"));
        chained.setFallback(&fonts.bold);
        CHECK(chained.measure("스타필드", 24) > 0);
    }
    {
        Font badTtc;
        const unsigned char truncTtc[] = {'t', 't', 'c', 'f', 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 99};
        CHECK(!badTtc.loadMemory(truncTtc, sizeof(truncTtc), "trunc.ttc"));

        // Wrap Inter-Regular.ttf inside a minimal valid 1-font TTC header at offset 16
        // (shifting SFNT table offsets by +16) and confirm loadMemory() accepts it.
        std::string ttfBytes;
        if ((xc::platform::readFile("assets/fonts/Inter-Regular.ttf", ttfBytes) ||
             xc::platform::readFile("../assets/fonts/Inter-Regular.ttf", ttfBytes)) &&
            ttfBytes.size() > 64) {
            std::vector<unsigned char> ttc(16 + ttfBytes.size(), 0);
            ttc[0] = 't'; ttc[1] = 't'; ttc[2] = 'c'; ttc[3] = 'f';
            ttc[5] = 1; // majorVersion = 1
            ttc[11] = 1; // numFonts = 1
            ttc[15] = 16; // offset[0] = 16
            std::memcpy(ttc.data() + 16, ttfBytes.data(), ttfBytes.size());
            const size_t nTables = (static_cast<size_t>(ttc[20]) << 8) | ttc[21];
            for (size_t t = 0; t < nTables && 16 + 12 + 16 * (t + 1) <= ttc.size(); ++t) {
                size_t p = 16 + 12 + 16 * t + 8;
                uint32_t off = (uint32_t(ttc[p]) << 24) | (uint32_t(ttc[p + 1]) << 16) |
                               (uint32_t(ttc[p + 2]) << 8) | uint32_t(ttc[p + 3]);
                off += 16;
                ttc[p] = static_cast<unsigned char>((off >> 24) & 0xFF);
                ttc[p + 1] = static_cast<unsigned char>((off >> 16) & 0xFF);
                ttc[p + 2] = static_cast<unsigned char>((off >> 8) & 0xFF);
                ttc[p + 3] = static_cast<unsigned char>(off & 0xFF);
            }
            Font okTtc;
            CHECK(okTtc.loadMemory(ttc.data(), ttc.size(), "wrapped.ttc"));
            CHECK(okTtc.measure("ABC", 24) > 0);
        }
    }

    // 9. Controller Square delete in Search removes one full Korean codepoint (never splits UTF-8).
    {
        ImageCache images([] {});
        AppUi app(fonts, images);
        GameTile g;
        g.productId = "9NKO1";
        g.titleId = "ko1";
        g.name = "스타필드";
        g.playable = true;
        app.setRows({{"Featured", {g}}});
        app.setSearchPools({g}, {g});
        app.showHome();
        NavInput openSearch{};
        openSearch.triangle = true;
        app.handle(openSearch);
        app.setSearchQuery("스타필드");
        NavInput sq{};
        sq.square = true;
        app.handle(sq);
        CHECK(app.searchQuery() == "스타필");
    }
}

static void testGfnShowAllBrowseAndOwnedIndex() {
    using namespace xc::ui;
    using xc::provider::ProviderKind;

    Fonts fonts;
    ImageCache images([] {}, 1u << 20);
    AppUi ui(fonts, images);
    AccountUiStatus st;
    st.xboxConnected = false;
    st.gfnConnected = true;
    ui.setAccountStatus(st);
    ui.setMasterTab(MasterTab::GeForceNow);
    ui.showHome();

    std::vector<GameTile> pool;
    pool.reserve(320);
    for (int i = 0; i < 320; ++i) {
        GameTile t;
        t.provider = ProviderKind::GeForceNow;
        t.productId = "gfn:cat_" + std::to_string(i);
        t.titleId = "app_" + std::to_string(i);
        t.name = (i == 319) ? "Zebra Action" : ("Action Hero " + std::to_string(i));
        t.categories = {"ACTION"};
        t.playable = true;
        pool.push_back(std::move(t));
    }

    GameRow row;
    row.title = "ACTION";
    row.gamePassBadges = false;
    for (int i = 0; i < 30; ++i) row.tiles.push_back(pool[static_cast<size_t>(i)]);
    GameTile showAll;
    showAll.isShowAllTile = true;
    showAll.showAllCategoryKey = "ACTION";
    showAll.showAllTotalCount = pool.size();
    showAll.name = "ACTION";
    showAll.provider = ProviderKind::GeForceNow;
    showAll.playable = true;
    row.tiles.push_back(showAll);

    // Owned index test: verify productId, titleId, and CALLOFDUTYHQ exclusion.
    GameTile ownedByPid;
    ownedByPid.provider = ProviderKind::XboxCloud;
    ownedByPid.productId = "9nblggh12345";
    ownedByPid.titleId = "T_PID";
    GameTile ownedCod;
    ownedCod.provider = ProviderKind::XboxCloud;
    ownedCod.productId = "9codhq000001";
    ownedCod.titleId = "CALLOFDUTYHQ";

    ui.setCatalogState({row}, {ownedByPid, ownedCod}, {}, true, false, pool, {}, false, 0, 0);
    GameTile probeUpper = ownedByPid;
    probeUpper.productId = "9NBLGGH12345";
    probeUpper.titleId = "DIFFERENT";
    CHECK(ui.isAcquired(probeUpper));
    GameTile probeTitle;
    probeTitle.provider = ProviderKind::XboxCloud;
    probeTitle.productId = "9other000001";
    probeTitle.titleId = "T_PID";
    CHECK(ui.isAcquired(probeTitle));
    GameTile probeCod;
    probeCod.provider = ProviderKind::XboxCloud;
    probeCod.productId = "9othercod002";
    probeCod.titleId = "CALLOFDUTYHQ";
    CHECK(!ui.isAcquired(probeCod));
    CHECK(!ui.isAcquired(showAll));

    // Move right 30 times to reach Show All tile, then press Accept.
    for (int i = 0; i < 30; ++i) ui.handle(NavInput{.right = true});
    const std::string beforeFocus = ui.focusDescription();
    CHECK(beforeFocus.find("card 30") != std::string::npos);

    auto ev = ui.handle(NavInput{.accept = true});
    CHECK(ev.action == Action::None);
    CHECK(ui.screen() == Screen::Home);
    CHECK(!ui.isSearchOnKeys());
    // Must exceed kMaxFilterResults (300) when browsing a full Show All category.
    CHECK(ui.searchResults(400).size() == 320);

    // Move back to search keys and type inside the category to narrow it live.
    ui.handle(NavInput{.back = true});
    CHECK(ui.isSearchOnKeys());
    ui.typeText("Zebra");
    auto filtered = ui.searchResults(50);
    CHECK(filtered.size() == 1);
    CHECK(filtered[0].first == "Zebra Action");

    // Back from keys closes search and restores exact Home focus.
    ui.handle(NavInput{.back = true});
    CHECK(ui.focusDescription() == beforeFocus);
}

static void testHideUndoWithR3() {
    using namespace xc::ui;
    Fonts fonts;
    ImageCache images([] {}, 1u << 20);
    AppUi ui(fonts, images);
    GameRow row;
    row.title = "Test Row";
    GameTile t1;
    t1.productId = "P_HIDE_1";
    t1.titleId = "T_HIDE_1";
    t1.name = "Hideable Game";
    t1.playable = true;
    row.tiles.push_back(t1);
    GameTile t2;
    t2.productId = "P_HIDE_2";
    t2.titleId = "T_HIDE_2";
    t2.name = "Neighbor Game";
    t2.playable = true;
    row.tiles.push_back(t2);
    ui.setCatalogState({row}, {t1, t2}, {}, true, false, {t1, t2}, {}, false, 0, 0);
    ui.showHome();

    const uint64_t now = xc::platform::nowMs();
    auto hideEv = ui.handle(NavInput{.square = true, .nowMs = now});
    CHECK(hideEv.action == Action::PrefsChanged);
    CHECK(std::find(hideEv.hidden.begin(), hideEv.hidden.end(), "P_HIDE_1") != hideEv.hidden.end());

    // Pressing R3 inside the 6s undo window restores the hidden game.
    auto undoEv = ui.handle(NavInput{.r3 = true, .nowMs = now + 500});
    CHECK(undoEv.action == Action::PrefsChanged);
    CHECK(std::find(undoEv.hidden.begin(), undoEv.hidden.end(), "P_HIDE_1") == undoEv.hidden.end());
}

static void testCompact43AndExtraLargeResponsiveBounds() {
    using namespace xc::ui;
    const Language prevLang = xc::ui::language();
    const bool prevKb = xc::ui::g_keyboardHints;
    xc::ui::g_keyboardHints = false;

    Fonts fonts;
    fonts.load("assets/fonts");
    ImageCache images([] {});
    AppUi app(fonts, images);
    app.setCompact43(true);
    UiCaps caps;
    caps.openUrl = true;
    app.setCaps(caps);
    SettingsChoice sc;
    sc.uiScale = 2;  // Extra Large (130%), matching compact 640x480 handheld default
    app.setSettings(sc);
    PadSlots pads{};
    pads[0].connected = true;
    app.setPads(pads);

    auto hasVariedPixels = [](const Canvas& c) {
        const uint32_t* p = c.data();
        const size_t n = static_cast<size_t>(c.bufferWidth()) * static_cast<size_t>(c.bufferHeight());
        if (n == 0) return false;
        const uint32_t first = p[0];
        for (size_t i = 1; i < n; ++i) {
            if (p[i] != first) return true;
        }
        return false;
    };

    const Color kSentinel = rgba(0xDE, 0xAD, 0xBE, 0xFF);
    auto countSideOverflowPixels = [&](const Canvas& c) {
        int bad = 0;
        const uint32_t* p = c.data();
        const int w = c.bufferWidth();
        // Outside compact 4:3 crop [240..1680]: AppUi::render clips strictly to {240, 0, 1440, 1080},
        // so sentinel pixels outside the crop must remain completely untouched.
        for (int y = 0; y < 1080; ++y) {
            for (int x = 0; x < 240; ++x) {
                if (p[static_cast<size_t>(y) * w + x] != kSentinel) ++bad;
            }
            for (int x = 1680; x < 1920; ++x) {
                if (p[static_cast<size_t>(y) * w + x] != kSentinel) ++bad;
            }
        }
        return bad;
    };

    const char* dumpDir = std::getenv("PSBOX_DUMP_COMPACT43");
    auto maybeDump = [&](const Canvas& c, const char* name) {
        if (!dumpDir || !*dumpDir) return;
        std::string path = std::string(dumpDir) + "/" + name + ".ppm";
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return;
        const uint32_t* px = c.data();
        const int w = c.bufferWidth();
        const int cropX = 240, cropW = 1440, cropH = 1080;
        std::fprintf(f, "P6\n%d %d\n255\n", cropW, cropH);
        std::vector<uint8_t> row(static_cast<size_t>(cropW) * 3);
        for (int y = 0; y < cropH; ++y) {
            for (int x = 0; x < cropW; ++x) {
                uint32_t p = px[static_cast<size_t>(y) * w + (cropX + x)];
                row[static_cast<size_t>(x) * 3 + 0] = static_cast<uint8_t>(p & 0xFF);
                row[static_cast<size_t>(x) * 3 + 1] = static_cast<uint8_t>((p >> 8) & 0xFF);
                row[static_cast<size_t>(x) * 3 + 2] = static_cast<uint8_t>((p >> 16) & 0xFF);
            }
            std::fwrite(row.data(), 1, row.size(), f);
        }
        std::fclose(f);
    };

    Canvas canvas(1920, 1080);
    for (int l = 0; l < static_cast<int>(Language::Count); ++l) {
        const auto lang = static_cast<Language>(l);
        xc::ui::setLanguage(lang);

        // 1. SignIn (Xbox)
        canvas.clear(kSentinel);
        app.showSignInProvider(xc::provider::ProviderKind::XboxCloud, "AB12CD34", "https://www.microsoft.com/link");
        app.render(canvas, 1000);
        CHECK(countSideOverflowPixels(canvas) == 0);
        if (lang == Language::PortugueseBR) maybeDump(canvas, "signin_xbox_ptbr_43");

        // 2. SignIn (GeForce NOW) with longer URL and code
        canvas.clear(kSentinel);
        app.showSignInProvider(xc::provider::ProviderKind::GeForceNow, "ABCD-EFGH-1234",
                               "https://login.nvidia.com/authorize?device=ABCDEF123456");
        app.render(canvas, 1000);
        CHECK(countSideOverflowPixels(canvas) == 0);
        if (lang == Language::PortugueseBR) maybeDump(canvas, "signin_gfn_ptbr_43");

        // 3. Splash with long status message
        canvas.clear(kSentinel);
        app.showSplash("Verifying your account and synchronizing your cloud gaming catalog...");
        app.render(canvas, 1000);
        CHECK(countSideOverflowPixels(canvas) == 0);
        if (lang == Language::PortugueseBR) maybeDump(canvas, "splash_ptbr_43");

        // 4. Error with QR URL
        canvas.clear(kSentinel);
        app.showError("Não foi possível conectar aos servidores. Verifique sua conexão com a internet e tente novamente.",
                      "https://github.com/RafaelNGP/psbox-cloud-gaming/issues");
        app.render(canvas, 1000);
        CHECK(countSideOverflowPixels(canvas) == 0);
        if (lang == Language::PortugueseBR) maybeDump(canvas, "error_ptbr_43");

        // 5. Onboarding
        canvas.clear(kSentinel);
        app.showOnboarding();
        app.render(canvas, 1000);
        CHECK(hasVariedPixels(canvas));
        if (lang == Language::PortugueseBR) maybeDump(canvas, "onboarding_ptbr_43");
    }

    // Also render scaleDiv=2 (960x540 backing canvas, same as real 640x480 RG DS) for pt-BR.
    xc::ui::setLanguage(Language::PortugueseBR);
    Canvas half(1920, 1080, rgba(0, 0, 0, 0), 2);
    app.showSignInProvider(xc::provider::ProviderKind::GeForceNow, "WXYZ-7890",
                           "https://login.nvidia.com/authorize?device=WXYZ7890");
    app.render(half, 1000);
    CHECK(hasVariedPixels(half));
    app.showOnboarding();
    app.render(half, 1000);
    CHECK(hasVariedPixels(half));

    xc::ui::g_keyboardHints = prevKb;
    xc::ui::setLanguage(prevLang);
}

static void testGfnFreeThisWeekTopFocus() {
    ui::Fonts fonts;
    fonts.load("assets/fonts");
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);

    auto makeTile = [](provider::ProviderKind prov, const std::string& id, const std::string& name) {
        ui::GameTile t;
        t.provider = prov;
        t.productId = id;
        t.titleId = id;
        t.name = name;
        t.playable = true;
        return t;
    };

    const std::string favTitle = ui::tr(ui::Str::Favorites);
    const std::string popTitle = ui::tr(ui::Str::GfnShelfPopular);
    const std::string freeWeekTitle = ui::tr(ui::Str::GfnShelfFreeThisWeek);

    const ui::GameRow xbFav{favTitle, {makeTile(provider::ProviderKind::XboxCloud, "XB_FAV", "Xbox Fav")}, false, false};
    const ui::GameRow gfnFav{favTitle, {makeTile(provider::ProviderKind::GeForceNow, "gfn:1", "GFN Fav")}, false, false};
    const ui::GameRow gfnPop{popTitle, {makeTile(provider::ProviderKind::GeForceNow, "gfn:2", "GFN Pop")}, false, false};
    const ui::GameRow gfnFree{freeWeekTitle, {makeTile(provider::ProviderKind::GeForceNow, "gfn:3", "Payday 3")}, false, false};

    ui::AccountUiStatus st;
    st.xboxConnected = true;
    st.xboxGamertag = "Tester";
    st.gfnConnected = true;
    st.gfnDisplayName = "Tester";
    app.setAccountStatus(st);
    app.showHome();
    app.setMasterTab(ui::MasterTab::GeForceNow);
    app.showTab(ui::Tab::GamePass);

    // 1. User sits at top (row 0 = Favorites) before background giveaway fetch completes.
    //    When Free This Week arrives at row 0, focus moves to row 0 (Free This Week),
    //    NOT pushed down to row 1 (Favorites).
    app.setRows({xbFav, gfnFav, gfnPop});
    CHECK(app.focusDescription() == "Game Pass row 0 card 0");
    app.setRows({xbFav, gfnFav, gfnPop, gfnFree});
    CHECK(app.focusDescription() == "Game Pass row 0 card 0");

    // 2. If user already scrolled down to Popular (row 1) before Free This Week arrives,
    //    focus stays on Popular (now row 2) instead of jumping back to top.
    app.setRows({xbFav, gfnFav, gfnPop});
    app.handle(ui::NavInput{.down = true});
    CHECK(app.focusDescription() == "Game Pass row 1 card 0");
    app.setRows({xbFav, gfnFav, gfnPop, gfnFree});
    CHECK(app.focusDescription() == "Game Pass row 2 card 0");

    // 3. Switching from Xbox (focused on Favorites, shared title with GFN) to GeForce NOW
    //    via setMasterTab() or R2 resets focus to row 0 (Free This Week), never row 1 (Favorites).
    app.setMasterTab(ui::MasterTab::Xbox);
    CHECK(app.focusDescription() == "Game Pass row 0 card 0");
    app.setMasterTab(ui::MasterTab::GeForceNow);
    CHECK(app.focusDescription() == "Game Pass row 0 card 0");

    app.setMasterTab(ui::MasterTab::Xbox);
    CHECK(app.focusDescription() == "Game Pass row 0 card 0");
    app.handle(ui::NavInput{.r2 = true});
    CHECK(app.masterTab() == ui::MasterTab::GeForceNow);
    CHECK(app.focusDescription() == "Game Pass row 0 card 0");
}

static void testSearchMouseHoverWheelAndFocus() {
    using namespace xc::ui;
    Fonts fonts{};
    ImageCache images([] {});
    AppUi app(fonts, images);
    UiCaps caps{};
    caps.desktopWindow = true;
    app.setCaps(caps);

    std::vector<GameTile> pool;
    pool.reserve(24);
    for (int i = 0; i < 24; ++i) {
        GameTile t;
        t.provider = provider::ProviderKind::XboxCloud;
        t.productId = "P_SRCH_" + (i < 10 ? std::string("0") : std::string("")) + std::to_string(i);
        t.titleId = "T_SRCH_" + std::to_string(i);
        t.name = "Search Game " + (i < 10 ? std::string("0") : std::string("")) + std::to_string(i);
        t.playable = true;
        pool.push_back(std::move(t));
    }
    GameRow row;
    row.title = "All";
    row.tiles = pool;
    app.setCatalogState({row}, {}, {}, true, false, pool, {}, false, 0, 0);
    app.showHome();
    app.setSearchQuery("Search");
    CHECK(app.isSearchOnKeys());
    CHECK(app.wantsTextInput());
    CHECK(app.searchResults(30).size() == 24);

    // 1. Hovering result card #1 (kResultsX + kCardPitch + 40, kGridTop + 40)
    //    moves focus out of typing mode and turns wantsTextInput() off.
    app.onMouseMove(760.0f + 264.0f + 40.0f, 236.0f + 40.0f);
    CHECK(!app.isSearchOnKeys());
    CHECK(!app.wantsTextInput());
    CHECK(app.searchResultFocus() == 1);

    // 2. Hovering virtual keyboard while NOT focused on keys must NOT hijack typing mode.
    app.onMouseMove(96.0f + 45.0f, 262.0f + 31.0f);
    CHECK(!app.isSearchOnKeys());
    CHECK(!app.wantsTextInput());
    CHECK(app.searchResultFocus() == 1);

    // 3. Clicking a filter chip keeps wantsTextInput() false (keyRow_ > kKeyRows),
    //    even after closing its dropdown; clicking the query box resets keyRow_ = 0
    //    and re-enables wantsTextInput().
    app.onMouseDown(96.0f + 40.0f, 774.0f + 24.0f, 1);
    CHECK(!app.wantsTextInput());
    app.handle(NavInput{.back = true});  // closes dropdown, stays on filter chip row
    CHECK(!app.wantsTextInput());
    app.onMouseDown(96.0f + 100.0f, 140.0f + 38.0f, 1);
    CHECK(app.isSearchOnKeys());
    CHECK(app.wantsTextInput());

    // 4. Mouse wheel scrolls Search results grid: after scrolling down by 2 notches (280 px)
    //    and stepping animations, clicking the top-left slot hits row 1 (card #4).
    Canvas c(1920, 1080);
    app.render(c, 100);
    app.onMouseWheel(0.0f, -2.0f);
    for (uint64_t t = 116; t <= 1200; t += 16) {
        app.render(c, t);
    }
    app.onMouseMove(760.0f + 40.0f, 236.0f + 40.0f);
    CHECK(!app.isSearchOnKeys());
    CHECK(app.searchResultFocus() == 4);
    app.onMouseDown(760.0f + 40.0f, 236.0f + 40.0f, 1);
    CHECK(app.detailWanted(1250) == "P_SRCH_04");
}

void runUiTests() {
    testStrings();
    testAccentColor();
    testCloudTimeClock();
    testFontsFallBackToBuiltin();
    testSplashInputBlocking();
    testStreamMenu();
    testStreamMenuResolutionAutoApply();
    testSmartGlassInGameMenuInvariants();
    testMissingFont();
    testVisibleSettingsRows();
    testPadGlyphs();
    testDesktopSearchAndTextInput();
    testSearchMouseHoverWheelAndFocus();
    testM3PlatformAndBitrateUi();
    testM4DebugNoticesExterminationAndToasts();
    testAndroidM5QualityAndUxRefinements();
    testUiTouchDragVsTap();
    testSafeAreaBoxCalculation();
    testMilestone1TouchOverlayCanvasAndHaptics();
    testTouchOverlayRedesignAndEmptyStatsSuppression();
    testUiScalePersistenceAndMetrics();
    testSettingsWrapAroundAndTouchButtons();
    testXboxServicePlayErrorFormatting();
    testWave6DisplayLayoutSafeAreaHandheldAndTouchTargets();
    testCanvasAndFontWebosPerfEquivalence();
    testMultiProviderM4Ui();
    testKbmEmbeddedIcon();
    testGearAndStoreIconsTransparencyAndGfnLibraryUx();
    testGfnStoresModalAndSearchFilterM3();
    testVirtualMouseMenu();
    testStreamKeyboardOsk();
    testStreamKeyboard951CrossPlatformFeatures();
    testMasterConnectButtonClick();
    testHomeRowVerticalNavigation();
    testResolutionProgressBarAndMenuWidget();
    testGfnServicePlayErrorAndLockFreeScreen();
    testTouchOnlyHintsAndSettingsNoOpGuard();
    testOnboardingHybridAnimation();
    testSearchIdleCaretAndToastRedraw();
    testLote3KoreanI18nAndLayoutFixes();
    testGfnShowAllBrowseAndOwnedIndex();
    testHideUndoWithR3();
    testCompact43AndExtraLargeResponsiveBounds();
    testGfnFreeThisWeekTopFocus();
}
