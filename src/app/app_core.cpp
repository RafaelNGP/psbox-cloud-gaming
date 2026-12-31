// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The app every platform runs (app_core.h): coreStartup() sets things up,
// then each coreFrame() reads the pad, drives the UI (ui::AppUi) and draws
// it, on the main thread. The rest lives beside it: worker.cpp (all the
// network work, on its own thread), stream_screen.cpp (the game's menu,
// gestures and controllers while streaming), price_loop.cpp (store prices)
// and autoplay.cpp (the unattended tests). What only some platforms do is
// behind app/shell.h.
#include "app/loft_rtc.h"
#include <cstdint>
#include <cstring>
#include "app/app_core.h"
#include "build_id.h"  // generated: XC_BUILD_ID (cmake/build_id.cmake)

#include "app/app_state.h"
#ifdef PSBOX_LOFT_ECONOMY_ORIGIN
#include "app/loft_presence.h"
#endif
#include "app/autoplay.h"
#include "app/catalog_composer.h"
#include "app/crash_guard.h"
#include "app/library.h"
#include "app/report.h"
#include "app/settings.h"
#include "app/settings_manager.h"
#include "app/shell.h"
#include "app/stream_player.h"
#include "app/stream_screen.h"
#include "app/web_server.h"
#include "app/worker_internal.h"
#include "auth/gfn_auth.h"
#include "gfn/gfn_client.h"
#include "gfn/store_sync.h"
#include "display/display.h"
#include "input/controller.h"
#include "input/input_ext.h"
#include "input/kbm.h"
#include "input/keyboard_nav.h"
#include "input/pad_map.h"
#include "input/pad_usb.h"
#include "input/usb_xray.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "input/tuning.h"
#include "media/h264_loop_player.h"
#include "net/http.h"
#include "media/audio_out.h"
#include "media/audio_queue.h"
#include "media/loft_music.h"
#include "platform/platform.h"
#include "platform/secondary_display.h"
#include "ui/app_ui.h"
#include "ui/display_layout.h"
#include "ui/strings.h"
#include "util/fs.h"
#include "util/log.h"
#include "trophy/trophy_sync.h"
#include "trophy/trophy_registry.h"
#include "trophy/trophy_rules.h"
#if defined(__SWITCH__)
#include "loft/loft_screen.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include "util/fs.h"
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#if defined(XC_TARGET_WEBOS)
#include <malloc.h>
#endif

#ifdef __APPLE__
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#include "media/frame_interp.h"
#define XC_FRAME_INTERP_BUILT 1
#endif
#endif

namespace xc::app {

namespace {

// Onboarding completes only after a successful sign-in or an explicit skip.
void beginProviderSignIn(provider::ProviderKind provider) {
    if (g_ui) {
        g_ui->setPendingAuthProvider(provider);
        g_ui->showSplash(ui::tr(ui::Str::SigningIn));
    }
    g_cancel = true;
    g_command.store(provider == provider::ProviderKind::GeForceNow ? kSignInGfn : kSignInXbox);
}

void beginGfnProviderSwitch(std::string prevProvider, std::string prevRegion) {
    const AccountStatusSnapshot snap = accountStatusSnapshot();
    if (!snap.gfnConnected && !snap.gfnNeedsReauth) return;
    std::vector<std::string> prevRegions;
    if (g_ui) {
        for (const auto& z : g_ui->gfnRegions()) {
            if (!z.empty()) prevRegions.push_back(z);
        }
        g_ui->setPendingAuthProvider(provider::ProviderKind::GeForceNow);
        g_ui->setGfnRegions({});
        g_ui->showSplash(ui::tr(ui::Str::SigningIn));
    }
    {
        std::lock_guard<std::mutex> lock(g_argMutex);
        g_gfnProviderRollback.valid = true;
        g_gfnProviderRollback.provider = std::move(prevProvider);
        g_gfnProviderRollback.region = std::move(prevRegion);
        g_gfnProviderRollback.regions = std::move(prevRegions);
    }
    g_cancel = true;
    g_command.store(kSwitchGfnProvider);
}

void pushAccountStatusToUi() {
    if (!g_ui) return;
    const AccountStatusSnapshot snap = accountStatusSnapshot();
    ui::AccountUiStatus st;
    st.xboxConnected = snap.xboxConnected;
    st.xboxNeedsReauth = snap.xboxNeedsReauth;
    st.xboxGamertag = snap.xboxGamertag;
    st.xboxXuid = snap.xboxXuid;
    st.xboxSubscription = snap.xboxSubscription;
    st.gfnConnected = snap.gfnConnected;
    st.gfnConnecting = snap.gfnConnecting;
    st.gfnNeedsReauth = snap.gfnNeedsReauth;
    st.gfnDisplayName = snap.gfnDisplayName;
    st.gfnUserId = snap.gfnUserId;
    st.gfnTier = snap.gfnTier;
    st.gfnMaxSessionSeconds = snap.gfnMaxSessionSeconds;
    st.gfnProviderName = snap.gfnProviderName;
    st.gfnLinkedStores = snap.gfnLinkedStores;
    st.gfnLinkedStoreDetails = snap.gfnLinkedStoreDetails;
    st.gfnSyncedGamesTotal = snap.gfnSyncedGamesTotal;
    st.gfnLinkableStoreCount = snap.gfnLinkableStoreCount;
    st.gfnStoreLink = snap.gfnStoreLink;
    st.psboxDisplayName = snap.psboxDisplayName;
    st.psboxUserId = snap.psboxUserId;
    g_ui->setAccountStatus(st);
}

bool handleAccountAction(const std::string& action, const json::Value& body, std::string& err) {
    // Direct cancellation MUST bypass both the worker command queue and busy guards
    // so an in-flight loopback or device-code poll unblocks immediately without deadlock.
    if (action == "gfn_store_cancel") {
        g_gfnLinkCancel.store(true);
        updateAccountStatus([](AccountStatusSnapshot& s) {
            if (s.gfnStoreLink.active) {
                s.gfnStoreLink.cancelling = true;
                s.gfnStoreLink.statusText = ui::tr(ui::Str::GfnStoreCancelling);
            }
        });
        pushAccountStatusToUi();
        return true;
    }

    // Remote account changes share the worker with streaming. Never
    // let a browser click cancel a session or replace its launch.
    if (action != "psbox_profile") {
        const auto screen = g_ui ? g_ui->screen() : ui::Screen::Splash;
        std::lock_guard<std::mutex> lock(g_playerMutex);
        if (screen == ui::Screen::Launching || screen == ui::Screen::Streaming ||
            screen == ui::Screen::Updating || screen == ui::Screen::Splash ||
            screen == ui::Screen::SignIn || g_playPending.load() || (g_player && g_player->running())) {
            err = "busy";
            return false;
        }
    }

    const bool isStoreOrAccountWorkerAction =
        action == "gfn_store_link" || action == "gfn_store_sync" || action == "gfn_store_unlink" ||
        action == "gfn_signin" || action == "gfn_signout" ||
        action == "xbox_signin" || action == "xbox_signout" || action == "gfn_refresh";
    if (isStoreOrAccountWorkerAction) {
        const AccountStatusSnapshot snap = accountStatusSnapshot();
        const int cmd = g_command.load();
        if (snap.gfnStoreLink.active || snap.gfnStoreLink.busy ||
            cmd == kLinkGfnStore || cmd == kSyncGfnStore || cmd == kUnlinkGfnStore ||
            cmd == kReloadGfnLibrary || cmd == kSignInGfn || cmd == kSignOutGfn ||
            cmd == kSwitchGfnProvider || cmd == kSignInXbox || cmd == kSignOutXbox) {
            err = "busy";
            return false;
        }
    }

    if (action == "xbox_signin") {
        beginProviderSignIn(provider::ProviderKind::XboxCloud);
        return true;
    }
    if (action == "xbox_signout") {
        g_command.store(kSignOutXbox);
        return true;
    }
    if (action == "gfn_signin") {
        beginProviderSignIn(provider::ProviderKind::GeForceNow);
        return true;
    }
    if (action == "gfn_signout") {
        g_command.store(kSignOutGfn);
        return true;
    }
    if (action == "gfn_refresh") {
        if (g_ui) g_ui->setLoading(true, 0, 0);
        g_command.store(kReloadGfnLibrary);
        return true;
    }
    if (action == "gfn_store_link") {
        const std::string store = normalizeGfnStore(body["store"].str());
        if (store.empty() || !gfn::isStoreLinkingSupported(store)) {
            err = "invalid store";
            return false;
        }
        g_gfnLinkCancel.store(false);
        {
            std::lock_guard<std::mutex> lock(g_argMutex);
            g_gfnStoreArg = store;
        }
        updateAccountStatus([&](AccountStatusSnapshot& s) {
            s.gfnStoreLink = provider::GfnStoreLinkStatus{};
            s.gfnStoreLink.active = true;
            s.gfnStoreLink.busy = true;
            s.gfnStoreLink.store = store;
            s.gfnStoreLink.statusText = ui::tr(ui::Str::GfnStoreLinkingWait);
        });
        pushAccountStatusToUi();
        g_command.store(kLinkGfnStore);
        return true;
    }
    if (action == "gfn_store_sync") {
        const std::string rawStore = body["store"].str();
        const std::string store = normalizeGfnStore(rawStore);
        if (!rawStore.empty() && (store.empty() || !gfn::isStoreLinkingSupported(store))) {
            err = "invalid store";
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(g_argMutex);
            g_gfnStoreArg = store;
        }
        updateAccountStatus([&](AccountStatusSnapshot& s) {
            s.gfnStoreLink.busy = true;
            s.gfnStoreLink.store = store;
            s.gfnStoreLink.error.clear();
        });
        pushAccountStatusToUi();
        g_command.store(kSyncGfnStore);
        return true;
    }
    if (action == "gfn_store_unlink") {
        const std::string store = normalizeGfnStore(body["store"].str());
        if (store.empty() || !gfn::isStoreLinkingSupported(store)) {
            err = "invalid store";
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(g_argMutex);
            g_gfnStoreArg = store;
        }
        updateAccountStatus([&](AccountStatusSnapshot& s) {
            s.gfnStoreLink.busy = true;
            s.gfnStoreLink.store = store;
            s.gfnStoreLink.error.clear();
        });
        pushAccountStatusToUi();
        g_command.store(kUnlinkGfnStore);
        return true;
    }
    if (action == "gfn_settings") {
        std::string reg, store, prov, prevProv, prevReg;
        bool storeChanged = false;
        bool providerChanged = false;
        bool willSwitchProvider = false;
        if (body.has("provider") && body["provider"].isString()) {
            const std::string wantProv = normalizeGfnProvider(body["provider"].str());
            std::string curProv;
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                curProv = g_settings.gfnProvider;
            }
            if (wantProv != curProv) {
                const AccountStatusSnapshot snap = accountStatusSnapshot();
                willSwitchProvider = snap.gfnConnected || snap.gfnNeedsReauth;
                if (willSwitchProvider) {
                    const int cmd = g_command.load();
                    if (snap.gfnStoreLink.active || snap.gfnStoreLink.busy ||
                        cmd == kLinkGfnStore || cmd == kSyncGfnStore || cmd == kUnlinkGfnStore ||
                        cmd == kReloadGfnLibrary || cmd == kSignInGfn || cmd == kSignOutGfn ||
                        cmd == kSwitchGfnProvider || cmd == kSignInXbox || cmd == kSignOutXbox) {
                        err = "busy";
                        return false;
                    }
                }
            }
        }
        auto isExplicitAutoOrEmpty = [](const std::string& raw, const char* extraWord = nullptr) {
            size_t s = 0, e = raw.size();
            while (s < e && std::isspace(static_cast<unsigned char>(raw[s]))) ++s;
            while (e > s && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
            if (s == e) return true;
            std::string low = raw.substr(s, e - s);
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (low == "auto") return true;
            if (extraWord && low == extraWord) return true;
            return false;
        };
        std::string nextRegion;
        bool hasRegion = false;
        if (body.has("region") && body["region"].isString()) {
            const std::string rawReg = body["region"].str();
            nextRegion = normalizeGfnRegion(rawReg);
            if (nextRegion.empty() && !isExplicitAutoOrEmpty(rawReg)) {
                err = "invalid region";
                return false;
            }
            hasRegion = true;
        }
        std::string nextProv;
        bool hasProv = false;
        if (body.has("provider") && body["provider"].isString()) {
            const std::string rawProv = body["provider"].str();
            nextProv = normalizeGfnProvider(rawProv);
            if (nextProv.empty() && !isExplicitAutoOrEmpty(rawProv)) {
                err = "invalid provider";
                return false;
            }
            hasProv = true;
        }
        std::string nextStore;
        bool hasStore = false;
        if (body.has("preferredStore") && body["preferredStore"].isString()) {
            const std::string rawStore = body["preferredStore"].str();
            nextStore = normalizeGfnStore(rawStore);
            if (nextStore.empty() && !isExplicitAutoOrEmpty(rawStore, "all")) {
                err = "invalid store";
                return false;
            }
            hasStore = true;
        }
        Settings snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            prevProv = g_settings.gfnProvider;
            prevReg = g_settings.gfnRegion;
            if (hasRegion) {
                g_settings.gfnRegion = nextRegion;
            }
            if (hasProv) {
                if (nextProv != g_settings.gfnProvider) {
                    g_settings.gfnProvider = nextProv;
                    g_settings.gfnRegion.clear();
                    providerChanged = true;
                }
            }
            if (hasStore) {
                if (nextStore != g_settings.gfnPreferredStore) {
                    g_settings.gfnPreferredStore = nextStore;
                    storeChanged = true;
                }
            }
            g_settingsVersion.fetch_add(1);
            reg = g_settings.gfnRegion;
            store = g_settings.gfnPreferredStore;
            prov = g_settings.gfnProvider;
            snapshot = g_settings;
        }
        snapshot.save(settingsPath());
        if (storeChanged) updateGfnStoreFilter(store);
        if (providerChanged) {
            beginGfnProviderSwitch(prevProv, prevReg);
            if (g_ui) g_ui->setGfnSettings(reg, store, prov);
        } else if (g_ui) {
            g_ui->setGfnSettings(reg, store, prov);
        }
        return true;
    }
    if (action == "psbox_profile") {
        if (g_ui && !g_ui->gamertag().empty()) {
            err = "Xbox gamertag is active";
            return false;
        }
        std::string name = body["displayName"].str();
        if (name.size() > 64 || name.find_first_of("\r\n") != std::string::npos) {
            err = "invalid display name";
            return false;
        }
        std::string uid;
        Settings snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            g_settings.psboxDisplayName = name;
            g_settings.ensurePsboxUserId();
            uid = g_settings.psboxUserId;
            snapshot = g_settings;
        }
        snapshot.save(settingsPath());
        updateAccountStatus([&](AccountStatusSnapshot& s) {
            s.psboxDisplayName = name;
            s.psboxUserId = uid;
        });
        if (g_ui) g_ui->setPsboxDisplayName(name);
        return true;
    }
    err = "unknown action";
    return false;
}

std::unique_ptr<ui::ImageCache> g_images;
crash::Previous g_lastCrash;
bool automaticReportsEnabled() {
    std::lock_guard<std::mutex> lock(g_settingsMutex);
    return g_settings.automaticReports;
}

std::string crashMarkerPath() { return platform::dataDir() + "/crash.marker"; }

std::vector<std::string> collectPrivateWords() {
    std::vector<std::string> words;
    auto add = [&](std::string w) {
        if (w.size() >= 3 && std::find(words.begin(), words.end(), w) == words.end()) {
            words.push_back(std::move(w));
        }
    };
    if (g_ui) {
        add(g_ui->gamertag());
        for (auto& name : g_ui->consoleNames()) add(std::move(name));
    }
    for (int i = 0; i < input::kMaxPads; ++i) add(input::padUserName(i));
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        add(g_settings.psboxDisplayName);
        add(g_settings.psboxUserId);
    }
    add(webServerToken());
    add(webServerPairingCode());
    return words;
}

// "Report a problem": the bug form's link, filled in, as a QR code. `what`
// is the error shown (empty from Settings); `previousSession` takes the log
// of the session that went down instead of this one.
void openReport(const std::string& what, bool previousSession, const std::string& heading, const std::string& crash = {}) {
    std::string logText;
    bool loadedPrev = false;
    if (previousSession) {
        loadedPrev = platform::readFile(platform::dataDir() + "/xcloud.prev.log", logText);
    }
    if (logText.empty()) {
        platform::readFile(platform::dataDir() + "/xcloud.log", logText);
    }
    if (logText.empty()) {
        logText = log::recentLogs();
    }
    std::vector<std::string> privateWords = collectPrivateWords();
    report::Info info;
    std::string whatText = what.empty() ? "Reported from Settings" : what;
    if (!platform::dataDirWritable() || !platform::dataDirNote().empty()) {
        whatText += " [storage=" + platform::dataDir() + " writable=" + (platform::dataDirWritable() ? "yes" : "no");
        if (!platform::dataDirNote().empty()) whatText += " note=" + platform::dataDirNote();
        whatText += "]";
    }
    info.what = report::sanitize(whatText, privateWords);
    info.title = what.empty() ? "Problem report" : report::shorten(info.what, 70);
    info.release = XC_APP_VERSION;
    info.firmware = platform::firmwareVersion();
    info.platform = platform::reportPlatformName();
    std::string platHeader = "[Platform: " + info.platform + "]\n";
    info.log = platHeader + report::sanitize(report::logExcerpt(logText, previousSession && !loadedPrev), privateWords);
    info.crash = report::sanitize(crash, privateWords);
    std::string url = report::issueUrl(info);
    std::string detail = info.crash;
    if (!detail.empty() && !info.release.empty()) detail += " (v" + info.release + ")";
    XC_LOGI("report: QR code shown (%zu characters)%s%s", url.size(), detail.empty() ? "" : " — ", detail.c_str());
    g_ui->showReport(url, heading, detail);
}

// The system cursor is the game's arrow, redrawn when the window or the text size changes.
void syncSystemCursor() {
    float points = 0.f, density = 1.f;
    if (!g_ui || !shell::cursorMetrics(points, density)) return;
    static float s_points = 0.f, s_density = 0.f;
    static int s_textSize = -1;
    const int textSize = g_ui->textSizeChoice();
    if (points == s_points && density == s_density && textSize == s_textSize) return;
    s_points = points;
    s_density = density;
    s_textSize = textSize;
    const ui::CursorImage lo = g_ui->cursorImage(points);
    const ui::CursorImage hi = density > 1.f ? g_ui->cursorImage(points * density) : ui::CursorImage{};
    shell::setCursorImage(lo.px.data(), lo.w, lo.h, lo.hot, hi.px.empty() ? nullptr : hi.px.data(), hi.w, hi.h);
}

// Dead zone, trigger vibration and confirm button from g_settings.
void applyControllerSettings() {
    std::lock_guard<std::mutex> lock(g_settingsMutex);
    input::setVibrationEnabled(g_settings.vibrationEnabled);
    input::setDeadzone(g_settings.deadzoneLeft / 100.0f, g_settings.deadzoneRight / 100.0f);
    input::setTriggerFeel(g_settings.triggerStrength, g_settings.triggerHz, g_settings.triggerResistance, g_settings.triggerPulses, g_settings.triggerProfile);
    input::setGyro(g_settings.gyroMode, g_settings.gyroLevel);
    input::setGyroCalibration(g_settings.gyroBias, g_settings.gyroYawScale / 100.0f, g_settings.gyroPitchScale / 100.0f);
    input::setCircleConfirms(g_settings.circleConfirms);
    media::setAudioHapticsLevel(g_settings.audioHaptics);
    input::setUsbPadsEnabled(g_settings.usbControllers);
    input::setGuitarStrum(g_settings.guitarStrum);
    input::setGuitarTilt(g_settings.guitarTilt, g_settings.guitarRaiseBy);
    for (bool strum : {false, true}) {
        input::GuitarBinding b = strum ? input::kStrumLanes : input::kFretLanes;
        const std::string& text = strum ? g_settings.guitarStrumLanes : g_settings.guitarLanes;
        if (!text.empty() && !input::guitarBindingFromText(text, b))
            XC_LOGW("settings: guitar buttons \"%s\" not understood, defaults kept", text.c_str());
        input::setGuitarBinding(strum, b);
    }
    if (g_ui) g_ui->setCircleConfirms(g_settings.circleConfirms);
}

// Saves what Settings edits (and applies the controller's part); true when
// the language changed.
bool saveSettings(const ui::SettingsChoice& choice) {
    bool languageChanged, fullscreenChanged;
    bool storeChanged = false;
    bool queueAlertToggledOn = false;
    Settings snapshot;
    std::string path;
    bool unchanged = false;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        std::string language = g_settings.language;
        std::string storeCountry = g_settings.storeCountry;
        bool fullscreen = g_settings.desktopFullscreen;
        bool prevQueue = g_settings.queueReadyAlert;
        path = settingsPath();
        const std::string beforeJson = g_settings.toJsonString();
        ui::applyChoice(choice, g_settings);
        const std::string afterJson = g_settings.toJsonString();
        if (afterJson == beforeJson && fs::exists(path)) {
            unchanged = true;
        } else {
            queueAlertToggledOn = !prevQueue && g_settings.queueReadyAlert;
            languageChanged = g_settings.language != language;
            storeChanged = g_settings.storeCountry != storeCountry;
            fullscreenChanged = g_settings.desktopFullscreen != fullscreen;
            snapshot = g_settings;
        }
    }
    if (unchanged) {
        return false;
    }
    // Persist settings outside g_settingsMutex so disk/SSD flush never blocks other threads (#942).
    snapshot.save(path);  // warns itself
    crash::heartbeat();
    XC_LOGI("settings saved: language %s, %s, region %s", snapshot.language.c_str(), snapshot.resolution.c_str(),
            snapshot.region.empty() ? "auto" : snapshot.region.c_str());
    SettingsManager::instance().syncFrom(snapshot);
    if (!snapshot.automaticReports) report::clearAutomatic();
    applyControllerSettings();
    ui::setReduceMotion(snapshot.reduceMotion);
    media::setLoftMusicVolume(snapshot.loftMusicVolume);
    media::setVoiceVolume(snapshot.voiceVolume);
    if (queueAlertToggledOn) {
        XC_LOGI("settings: queue-ready alert toggled on; playing test chime and rumble");
        playQueueReadyAlert();
    }
    if (g_ui) g_ui->setGyroDefaults(choice.gyroMode, choice.gyroLevel);
    if (fullscreenChanged) shell::setFullscreen(choice.fullscreen);  // a desktop's window (main thread)
    return languageChanged || storeChanged;
}


// --- Input ---------------------------------------------------------------------

// D-pad / left stick with key repeat: first press, then every 110 ms after
// 350 ms held.
class Repeater {
public:
    bool update(bool held, uint64_t now) {
        if (!held) {
            since_ = 0;
            return false;
        }
        if (!since_) {
            since_ = next_ = now;
            next_ += 350;
            return true;
        }
        if (now >= next_) {
            next_ = now + 110;
            return true;
        }
        return false;
    }

private:
    uint64_t since_ = 0, next_ = 0;
};

// What main() kept on its stack when it ran the loop itself: made by
// coreStartup(), carried from one pass to the next.
struct Core {
    bool quitAsked_ = false;  // desktop: "Close PSBox?" confirmed on the home screen
    std::unique_ptr<ui::Canvas> secondaryCanvas;
    bool secondaryFrameActive = false;
    bool compact43 = false;
    int lastPhysW = 0;
    int lastPhysH = 0;
    int lastSafeArea = -1;
    int lastUiScaleDiv = 0;
    void applyDisplayLayout(int physW, int physH, int safeAreaLevel, bool forceRebuild = false) {
        const int clampedSafe = std::clamp(safeAreaLevel, 0, 2);
        const bool sizeValid = (physW > 0 && physH > 0);
        const int effW = sizeValid ? physW : lastPhysW;
        const int effH = sizeValid ? physH : lastPhysH;
        ui::DisplayLayoutMetrics layout = ui::classifyDisplayLayout(effW, effH);
#if defined(__SWITCH__)
        auto switchWantsHalfResUi = []() -> bool {
            if (!g_ui || g_ui->screen() != ui::Screen::Loft) return false;
            auto* loft = g_ui->loftScreen();
            return loft && loft->mode() == xc::loft::LoftScreen::Mode::KartGame;
        };
        if (switchWantsHalfResUi()) {
            layout.uiScaleDiv = std::max(layout.uiScaleDiv, 2);
        }
#endif
        const bool rebuildCanvas = forceRebuild || !canvas.has_value() || (layout.uiScaleDiv != lastUiScaleDiv);
        const bool layoutChanged = forceRebuild || (layout.compact43 != compact43) || rebuildCanvas;
        compact43 = layout.compact43;
        if (g_ui && (forceRebuild || layoutChanged)) {
            g_ui->setCompact43(compact43);
            g_ui->invalidate();
        }
        if (rebuildCanvas) {
            if (layout.uiScaleDiv > 1 || forceRebuild) {
                XC_LOGI("display: UI canvas %ux%u (scaleDiv=%d, compact43=%d, ultrawide=%d, safeArea=%d for %dx%d screen)",
                        display::kWidth / static_cast<unsigned>(layout.uiScaleDiv),
                        display::kHeight / static_cast<unsigned>(layout.uiScaleDiv),
                        layout.uiScaleDiv, compact43 ? 1 : 0, layout.ultrawide ? 1 : 0,
                        clampedSafe, effW, effH);
            }
            canvas.emplace(display::kWidth, display::kHeight, ui::rgba(0, 0, 0, 0), layout.uiScaleDiv);
            lastUiScaleDiv = layout.uiScaleDiv;
            uiCropBuf.clear();
        }
        if (haveDisplay && (forceRebuild || sizeValid || clampedSafe != lastSafeArea)) {
            const ui::SafeAreaPixels si = ui::computeSafeAreaInsets(effW, effH, clampedSafe);
            display::setSafeAreaInsets(si.left, si.top, si.right, si.bottom);
        }
        if (sizeValid) {
            lastPhysW = physW;
            lastPhysH = physH;
        }
        lastSafeArea = clampedSafe;
    }
    std::vector<uint32_t> uiCropBuf;
    explicit Core(bool withDisplay) : haveDisplay(withDisplay) {}
    bool frame();
    void dispatchUiAction(const ui::UiEvent& ev);

    // The slot showing the keyboard (-1 none): the keyboard's player, while
    // the keyboard was used after that player's own controller (or it has none).
    int keyboardIconSlot() const {
        if (!kbmConnected) return -1;
        int player;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            player = g_settings.keyboardPlayer;
        }
        if (player < 0 || player >= input::kMaxPads) return -1;
        uint64_t padT = input::padConnected(player) ? input::padActiveAt(player) : 0;
        uint64_t phoneT = virtualGamepadActiveAt(player);
        bool keyboardLast = (keyboardActiveAt > padT && keyboardActiveAt > phoneT) ||
                            (!input::padConnected(player) && phoneT == 0);
        return keyboardLast ? player : -1;
    }
    static uint64_t now0() { return platform::nowMs(); }

    const bool haveDisplay;
    ui::Fonts fonts;                            // the UI keeps a reference: lives as long as the app
    std::optional<ui::Canvas> canvas;           // made once the UI has its settings
    std::optional<StreamScreen> streamScreen;   // the game's menu and what is laid over it; made once the worker runs
    input::ControllerState prev{}, pad{};
    bool spaceHeldBefore = false, spaceControlsHand = false;
    bool appMenuKeyBefore = false, homeKeyBefore = false, backKeyBefore = false, escKeyBefore = false;  // F12 / Home / Back / Esc held at the last pass
    uint8_t mouseButtonsBefore = 0;      // the mouse buttons at the last pass (a press chooses a key)
    std::vector<uint8_t> swallowedKeys;  // keys pressed to be chosen, kept from the screens until let go
    bool kbmConnected = false;                              // a USB keyboard or mouse in use
    uint64_t keyboardActiveAt = 0;                          // when a key or the mouse was last used (ms)
    int keyboardIconShown = -2;  // as last drawn in the players' row
    std::array<uint64_t, input::kMaxPads> padActiveBefore_{};
    std::array<uint64_t, input::kMaxPads> vpadActiveBefore_{};
    uint64_t kbActiveBefore_ = 0;
    Repeater up, down, left, right, dpadLeft, dpadRight;
    // Smooth scrolling: rows / cards still to move (fractions carry over),
    // the touchpad's last point, and its speed for the glide after release.
    struct {
        float rows = 0, cards = 0;
        bool touching = false;
        float x = 0, y = 0;
        float vRows = 0, vCards = 0;  // per second
        uint64_t lastMs = 0;
    } scroll;
    uint64_t padsCheckedAt = 0;
    unsigned padChecks = 0;
    uint64_t lightBarAt = 0;
    bool lightBarSet = false;  // false from the menu/keyboard until the buttons are let go
    ui::Screen stageScreen = ui::Screen::Splash;
    bool postStreamFramePending = false;
};
std::unique_ptr<Core> g_core;

}  // namespace

bool saveSettingsChoice(const ui::SettingsChoice& choice) { return saveSettings(choice); }

// What the screens offer (ui::UiCaps): the pads' features (input_ext.h),
// the display's and the platform's. The PS5 offers every option as it
// always has: its pads are DualSense, and what its display can't honour at
// the moment does nothing there, as before (an upscaler on the CPU
// fallback; 120 Hz then decided at start-up).
ui::UiCaps uiCaps() {
    const shell::Caps sc = shell::caps();
    const display::DisplayCaps dc = display::caps();
    const input::PadCaps pc = input::anyPadCaps();
    ui::UiCaps c;
    c.lightBar = pc.lightBar;
#ifdef XC_FRAME_INTERP_BUILT
    c.frameInterpolation = media::FrameInterpolator::supported();
#endif
    c.triggerRumble = pc.triggerRumble;
    c.adaptiveTriggers = pc.adaptiveTriggers;
    c.gyro = pc.gyro;
    c.touchpad = pc.touchpad;
    c.upscalers = dc.upscalers;
    c.sharpen = dc.sharpen;
    c.deband = dc.deband;
    c.highRefresh = dc.highRefreshSwitch;
    c.console = sc.console;
    c.openUrl = sc.openUrl;
    c.selfUpdate = sc.selfUpdate;
    c.desktopWindow = sc.window;
    c.trophies = sc.trophies;
    return c;
}

bool coreStartup() {
    platform::init();
    const std::string dataDir = platform::dataDir();
    const std::string logPath = dataDir + "/xcloud.log";
    const std::string prevLogPath = dataDir + "/xcloud.prev.log";
    uint64_t logSz = 0;
    if (fs::fileSize(logPath, logSz) && logSz > 0) {
        fs::removeFile(prevLogPath);
        fs::renameReplace(logPath, prevLogPath);
    }
    bool logOk = log::setFile(logPath.c_str());
    if (!platform::dataDirNote().empty())
        XC_LOGI("data folder %s: %s", dataDir.c_str(), platform::dataDirNote().c_str());
    if (!logOk)
        XC_LOGW("could not open xcloud.log in %s: log kept in memory", dataDir.c_str());
    XC_LOGI("=== PSBox Cloud Gaming starting ===");
    XC_LOGI("firmware %s, PSBox %s (build %s, %s)", platform::firmwareVersion().c_str(), XC_APP_VERSION, XC_BUILD_ID,
            platform::reportPlatformName().c_str());
    if (std::string res = platform::diagnostics(); !res.empty()) XC_LOGI("resources at start: %s", res.c_str());
    // Did the last session go down? (A crash leaves a marker; being closed
    // from the system's menu doesn't.) Offered as a report once signed in.
    g_lastCrash = crash::takePrevious(crashMarkerPath());
    if (g_lastCrash.found)
        XC_LOGW("the last session went down: %s (%s)%s%s", g_lastCrash.kind.c_str(), g_lastCrash.stage.c_str(),
                g_lastCrash.crash.empty() ? "" : " — ", g_lastCrash.crash.c_str());
    crash::install(crashMarkerPath());
    loadAutoplay();
    shell::beforeSettings();  // the PS5: an update cut short rolled back, a store update's files brought back
    guardSettingsForAutoplay(settingsPath());  // the tests never leave the user's settings changed
    // The manager first: made now, it reads the old shared settings.json into g_settings;
    // made later (by the first dialog or WebUI request) it would do that over the user's own.
    SettingsManager& settingsManager = SettingsManager::instance();
    g_settings = Settings{};  // nothing of the shared file left under the user's own
    const bool hadSettingsFile = fs::exists(settingsPath());
    if (!g_settings.load(settingsPath()) && hadSettingsFile) {
        // Unreadable (cut short?): kept aside, not overwritten by the defaults.
        std::string bad = settingsPath() + ".bad";
        fs::renameReplace(settingsPath(), bad);
        XC_LOGW("settings: %s could not be read; defaults used, the file kept as %s", settingsPath().c_str(), bad.c_str());
    } else if (!hadSettingsFile) {
        if (g_settings.applySystemLanguageDefault(platform::systemLocale())) {
            XC_LOGI("settings: auto-detected first-boot language %s", g_settings.language.c_str());
        }
    }
    settingsManager.adoptUser(settingsPath(), g_settings);  // this console user's file and settings from here on
    g_settings.ensurePsboxUserId();
    const bool hasXboxAccount = fs::exists(accountPath());
    const bool hasGfnAccount = fs::exists(gfnAccountPath());
    g_settings.migrateOnboardingIfAccountExists(hasXboxAccount || hasGfnAccount);
    if (!hasXboxAccount && g_settings.listsAccount != g_settings.psboxUserId) {
        g_settings.useListsOf(g_settings.psboxUserId);
    }
    updateAccountStatus([&](AccountStatusSnapshot& s) {
        s.psboxDisplayName = g_settings.psboxDisplayName;
        s.psboxUserId = g_settings.psboxUserId;
    });
    // The handheld profile (the Steam Deck), once: 720p, which its 1280x800
    // screen shows nearly 1:1 (1080p is 2.25 times the pixels to decode, only
    // to be shrunk), and FSR without Anime4K Restore (its passes run at the
    // picture's size; only over the default upscaler). Both stay in Settings,
    // where the user can change them back, and are never changed again.
    if (platform::isHandheld() && !g_settings.handheldProfile) {
        g_settings.handheldProfile = true;
        // "1080p" and "best" (up to 1440p) both exceed what the screen shows.
        if (g_settings.resolution != "720p") g_settings.resolution = "720p";
        if (g_settings.upscaler == 2) g_settings.upscaler = 0;
        g_settings.save(settingsPath());
        XC_LOGI("settings: handheld profile applied (%s, upscaler %d)", g_settings.resolution.c_str(), g_settings.upscaler);
    }
    ui::setLanguage(ui::languageFromCode(g_settings.language));
    ui::setReduceMotion(g_settings.reduceMotion);
    media::setPadSpeakerVolume(g_settings.padSpeakerVolume);
    media::setLoftMusicVolume(g_settings.loftMusicVolume);
    media::setVoiceVolume(g_settings.voiceVolume);
    input::setVibrationEnabled(g_settings.vibrationEnabled);
    XC_LOGI("settings: language %s, %s, region %s", g_settings.language.c_str(), g_settings.resolution.c_str(),
            g_settings.region.empty() ? "auto" : g_settings.region.c_str());
    shell::beforeDisplay(g_settings);  // the PS5: the splash screen hidden, the video mode (120 Hz) settled

    if (g_autoplay.vkTest) {
        bool ok = display::bringUpTest(300);
        XC_LOGI("AUTOPLAY END: vktest %s", ok ? "ran" : "failed");
        while (shell::pumpEvents()) platform::sleepMs(1000);  // the PS5 stays here, as it never quits
        return false;
    }
#if defined(__SWITCH__)
    bool haveDisplay = display::init(!g_autoplay.cpuDisplay && g_settings.switchDeko3d);
#else
    bool haveDisplay = display::init(!g_autoplay.cpuDisplay);
#endif
    if (!shell::afterDisplay(haveDisplay)) return false;  // the desktop: its window to the input backend
    int physW = 0, physH = 0;
    if (haveDisplay) {
        display::setStreamAspect(g_settings.streamAspect);
        display::physicalSize(physW, physH);
        if (physW > 0 && physW <= 800) {
            if (g_settings.uiScale == 0) {
                g_settings.uiScale = 2;  // Extra Large for compact 4"-5" screens (e.g. 640x480 RG DS)
                XC_LOGI("ui: compact display %dx%d detected; defaulting uiScale to Extra Large", physW, physH);
            }
            // Compact low-end handhelds (e.g. 640x480 RG DS): cap stream to 720p and disable heavy Anime4K
            // so MediaCodec, Wi-Fi, and RAM stay cool and stutter-free.
            if (g_settings.resolution != "720p") {
                g_settings.resolution = "720p";
                XC_LOGI("display: compact %dx%d screen; capping stream resolution to 720p", physW, physH);
            }
            if (g_settings.upscaler == 2) g_settings.upscaler = 0;
        }
    }
    if (!input::init()) XC_LOGE("controller init failed");
    input::kbmInit(input::padUserId(0));  // USB keyboards and mice (logs what it found)

    g_core = std::make_unique<Core>(haveDisplay);
    ui::Fonts& fonts = g_core->fonts;
    if (!fonts.load(platform::assetDir() + "/fonts")) XC_LOGE("fonts missing in %s", platform::assetDir().c_str());
    if (fonts.usedBuiltin) g_installIncomplete = true;
    {
        // The console's icon font (keyboard and mouse...): read where the
        // system keeps it, not shipped with the app.
        bool ok = fonts.loadIcons(shell::iconFontPaths());
        XC_LOGI("system icon font: %s", ok ? "loaded" : "not found (drawn icons)");
    }
    size_t imageBudget = platform::imageCacheBudget();
    if (physW > 0 && physW <= 800) {
        imageBudget = std::min(imageBudget, static_cast<size_t>(48u << 20));  // 48 MB RAM cap on low-RAM DS handhelds
        XC_LOGI("image cache: compact display RAM budget capped to %zu MB", imageBudget >> 20);
    }
    g_images = std::make_unique<ui::ImageCache>(
        [] {
            if (g_ui) g_ui->invalidate();
        },
        imageBudget, platform::dataDir() + "/imgcache");
    media::registerOnboardingH264VideoFactory();
    g_ui = std::make_unique<ui::AppUi>(fonts, *g_images);
    const bool showOnboardingNow = !g_settings.onboardingCompleted && !hasXboxAccount &&
                                   !hasGfnAccount && g_autoplay.title.empty();
    if (showOnboardingNow) {
        g_ui->showOnboarding();
    } else {
        g_ui->showSplash(ui::tr(ui::Str::SigningIn));
    }
    startPriceLoop();
    // The trophies are the console user's who opened the app: their own records, their own home.
    trophy::setTrophyUserProvider([]() -> uint32_t {
        const int32_t consoleUser = input::padUserId(0);
        return consoleUser > 0 ? static_cast<uint32_t>(consoleUser) : 0u;
    });
    trophy::setTrophyContextProvider([](trophy::TrophySyncContext& ctx) -> bool {
        {
            std::lock_guard<std::mutex> lock(g_argMutex);
            ctx.xblAuth = g_xblAuth;
            ctx.xuid = g_xuid;
        }
        // Not signed in yet: nothing to sync. (A second sign-in manager made here was never signed
        // in, and reading the account file it could write it at the same time as the real one.)
        if (ctx.xblAuth.empty()) return false;

        if (g_ui) ctx.ownedGames = g_ui->catalogForTrophySync();

        std::unordered_set<std::string> disabledXboxIds;
        std::unordered_set<std::string> disabledNames;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            for (const auto& [key, prof] : g_settings.perGame) {
                if (prof.syncTrophiesChosen && !prof.syncTrophies) {  // turned off for this game by the player
                    if (!key.empty()) disabledXboxIds.insert(key);
                    if (!prof.xboxTitleId.empty()) disabledXboxIds.insert(prof.xboxTitleId);
                    if (!prof.gameName.empty()) disabledNames.insert(trophy::normalizeTrophyName(prof.gameName));
                    if (const auto* k = trophy::findKnownTitle(prof.xboxTitleId, key)) {
                        if (!k->xboxTitleId.empty()) disabledXboxIds.insert(k->xboxTitleId);
                        if (!k->titleName.empty()) disabledNames.insert(trophy::normalizeTrophyName(k->titleName));
                    }
                    for (const auto& og : ctx.ownedGames) {
                        if (og.productId == key || og.titleId == key || (!prof.xboxTitleId.empty() && og.xboxTitleId == prof.xboxTitleId)) {
                            if (!og.xboxTitleId.empty()) disabledXboxIds.insert(og.xboxTitleId);
                            if (!og.name.empty()) disabledNames.insert(trophy::normalizeTrophyName(og.name));
                        }
                    }
                }
            }
        }
        ctx.isTitleEnabled = [disabledXboxIds, disabledNames](const std::string& xid, const std::string& name) -> bool {
            if (!xid.empty() && disabledXboxIds.count(xid) > 0) return false;
            if (!name.empty()) {
                std::string norm = trophy::normalizeTrophyName(name);
                if (!norm.empty() && disabledNames.count(norm) > 0) return false;
            }
            return true;
        };

        ctx.isStreaming = []() -> bool {
            return g_ui && (g_ui->screen() == ui::Screen::Streaming || g_ui->screen() == ui::Screen::Launching);
        };

        ctx.progressCb = [](bool loading, int done, int total, const std::string& title) {
            if (g_ui) {
                if (g_ui->screen() == ui::Screen::Streaming || g_ui->screen() == ui::Screen::Launching) {
                    g_ui->setTrophySyncProgress(false);
                    return;
                }
                std::string label = ui::tr(ui::Str::SyncingTrophies);
                if (total > 0) label += " (" + std::to_string(done) + "/" + std::to_string(total) + ")";
                if (!title.empty()) label += " - " + title;
                g_ui->setTrophySyncProgress(loading, std::max(0, done), std::max(0, total), label);
            }
        };

        ctx.completeCb = [](int totalTitles, int totalTrophies, const std::string& err) {
            if (g_ui) {
                g_ui->setTrophySyncProgress(false);
                if (g_ui->screen() != ui::Screen::Streaming && g_ui->screen() != ui::Screen::Launching) {
                    if (!err.empty()) {
                        std::string failMsg = ui::trf(ui::Str::TrophySyncFailedToast, err);
                        platform::notify(failMsg);
                    } else {
                        std::string toast = ui::trf(ui::Str::TrophiesSyncedToast, std::to_string(totalTrophies), std::to_string(totalTitles));
                        platform::notify(toast);
                    }
                } else {
                    XC_LOGI("trophy sync complete in background during stream: %d titles, %d trophies",
                            totalTitles, totalTrophies);
                }
            }
        };

        return true;
    });
    trophy::startTrophyThread();
    setWebServerHooks({
        /*getSettings=*/[](json::Value& root) {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            root.set("platform", platform::reportPlatformName());
            root.set("isPS4", platform::isPS4());
            root.set("isPS5", platform::isPS5());
            root.set("settingsVersion", static_cast<int64_t>(g_settingsVersion.load()));
            root.set("language", g_settings.language);
            root.set("resolvedLanguage", ui::languageCode(ui::language()));
            root.set("uiScale", std::clamp(g_settings.uiScale, 0, 2));
            root.set("safeArea", std::clamp(g_settings.safeArea, 0, 2));
            root.set("streamAspect", std::clamp(g_settings.streamAspect, 0, 2));
            root.set("storeCountry", g_settings.storeCountry);
            root.set("resolution", g_settings.resolution);
            root.set("allow1440", allow1440Locked());
            root.set("maxBitrateMbps", g_settings.maxBitrateMbps);
            root.set("fpsLimit", g_settings.fpsLimit);
            root.set("highRefresh", g_settings.highRefresh);
            root.set("deadzoneLeft", g_settings.deadzoneLeft);
            root.set("deadzoneRight", g_settings.deadzoneRight);
            root.set("lightBarMode", g_settings.lightBarMode);
            char hex[8];
            std::snprintf(hex, sizeof hex, "#%02X%02X%02X", static_cast<unsigned>(g_settings.lightBarColour & 0xFF),
                          static_cast<unsigned>(g_settings.lightBarColour >> 8 & 0xFF), static_cast<unsigned>(g_settings.lightBarColour >> 16 & 0xFF));
            root.set("lightBarColour", std::string(hex));
            root.set("triggerStrength", g_settings.triggerStrength);
            root.set("audioHaptics", g_settings.audioHaptics);
            root.set("queueReadyAlert", g_settings.queueReadyAlert);
            root.set("previewFeatures", g_settings.previewFeatures);
            root.set("usbControllers", g_settings.usbControllers);
            root.set("guitarStrum", g_settings.guitarStrum);
            {
                bool guitar = false;  // the strum option is shown while a USB guitar is connected
                for (int p = 0; p < input::kMaxPads; ++p) guitar |= input::usbPadKindFor(p) == input::UsbPadKind::Guitar;
                root.set("guitarConnected", guitar);
                const auto caps = input::anyPadCaps();
                root.set("hasTouchpad", caps.touchpad);
                root.set("hasGyro", caps.gyro);
                root.set("hasLightBar", caps.lightBar);
                root.set("hasTriggerRumble", caps.triggerRumble);
                root.set("hasAdaptiveTriggers", caps.adaptiveTriggers);
                const char* padKindStr = "none";
                switch (caps.kind) {
                case input::PadKind::DualSense: padKindStr = "dualsense"; break;
                case input::PadKind::DualShock4: padKindStr = "dualshock4"; break;
                case input::PadKind::Xbox: padKindStr = "xbox"; break;
                case input::PadKind::Switch: padKindStr = "switch"; break;
                case input::PadKind::Generic: padKindStr = "generic"; break;
                case input::PadKind::None: default: padKindStr = "none"; break;
                }
                root.set("padKind", padKindStr);
                root.set("padDeviceName", input::padDeviceName(0));
                json::Value vpads = json::Value::array();
                for (int i = 0; i < 4; ++i) {
                    input::ControllerState vstate{};
                    bool vconn = false;
                    virtualGamepadState(i, vstate, vconn);
                    vpads.push(vconn);
                }
                root.set("virtualPadsConnected", std::move(vpads));
                root.set("lanUrl", webServerUrl());
                if (g_ui) {
                    json::Value comp = json::Value::object();
                    g_ui->fillCompanionJson(comp);
                    root.set("companion", std::move(comp));
                    uint64_t totalPlaySec = 0;
                    size_t playedCount = 0;
                    g_ui->deduplicatedPlaytimeStats(g_settings.titlePlaytime, totalPlaySec, playedCount);
                    root.set("totalPlaytimeSeconds", static_cast<int64_t>(totalPlaySec));
                    root.set("playedGamesCount", static_cast<int64_t>(playedCount));
                } else {
                    uint64_t totalPlaySec = 0;
                    size_t playedCount = 0;
                    for (const auto& [id, sec] : g_settings.titlePlaytime) {
                        if (sec > 0) {
                            totalPlaySec += sec;
                            ++playedCount;
                        }
                    }
                    root.set("totalPlaytimeSeconds", static_cast<int64_t>(totalPlaySec));
                    root.set("playedGamesCount", static_cast<int64_t>(playedCount));
                }
            }
            root.set("region", g_settings.region);
            root.set("gfnRegion", g_settings.gfnRegion);
            root.set("gfnProvider", g_settings.gfnProvider);
            root.set("gfnPreferredStore", g_settings.gfnPreferredStore);
            root.set("micEnabled", g_settings.micEnabled);
            root.set("streamStats", g_settings.streamStats);
            root.set("videoDecoder", g_settings.videoDecoder);
            root.set("voiceRouting", g_settings.voiceRouting);
            root.set("padSpeakerVolume", g_settings.padSpeakerVolume);
            root.set("loftMusicVolume", std::clamp(g_settings.loftMusicVolume, 0, 100));
            root.set("voiceVolume", std::clamp(g_settings.voiceVolume, 0, 100));
            root.set("vibrationEnabled", g_settings.vibrationEnabled);
            root.set("reduceMotion", g_settings.reduceMotion);
            root.set("sharpness", g_settings.sharpness);
            root.set("upscaler", g_settings.upscaler);
            root.set("deband", g_settings.deband);
            root.set("triggerProfile", g_settings.triggerProfile);
            root.set("gyroMode", g_settings.gyroMode);
            root.set("gyroLevel", g_settings.gyroLevel);
            root.set("gyroCurveStart", g_settings.gyroCurveStart);
            root.set("gyroCurveExp", g_settings.gyroCurveExp);
            root.set("gyroInvertX", g_settings.gyroInvertX);
            root.set("gyroInvertY", g_settings.gyroInvertY);
            root.set("touchpadMouse", g_settings.touchpadMouse);
            root.set("padMap", input::padMapJson(g_settings.padMap));
            root.set("keyMap", keyMapToJson(g_settings.keyMap));
            root.set("touchpadShortcuts", input::touchpadShortcutsJson(g_settings.touchpadShortcuts));
        },
        /*updateSettings=*/[](const json::Value& root) -> bool {
            bool changed = false;
            bool storeChanged = false;
            bool languageChanged = false;
            int padSpeakerVol = -1;
            Settings snapshot;
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                if (root.has("uiScale") || root.has("ui_scale")) {
                    const json::Value& rawScale = root.has("uiScale") ? root["uiScale"] : root["ui_scale"];
                    int val = parseUiScale(rawScale, g_settings.uiScale);
                    if (val != g_settings.uiScale) {
                        g_settings.uiScale = val;
                        changed = true;
                    }
                }
                if (root.has("safeArea") || root.has("safe_area")) {
                    const json::Value& rawSafe = root.has("safeArea") ? root["safeArea"] : root["safe_area"];
                    int val = parseSafeArea(rawSafe, g_settings.safeArea);
                    if (val != g_settings.safeArea) {
                        g_settings.safeArea = val;
                        changed = true;
                    }
                }
                if (root.has("streamAspect")) {
                    int val = std::clamp(static_cast<int>(root["streamAspect"].asInt(g_settings.streamAspect)), 0, 2);
                    if (val != g_settings.streamAspect) {
                        g_settings.streamAspect = val;
                        display::setStreamAspect(val);
                        changed = true;
                    }
                }
                if (root.has("storeCountry") && root["storeCountry"].isString()) {
                    const auto raw = root["storeCountry"].str();
                    const auto country = normalizeStoreCountry(raw);
                    if ((raw.empty() || !country.empty()) && country != g_settings.storeCountry) {
                        g_settings.storeCountry = country;
                        storeChanged = changed = true;
                    }
                }
                if (root.has("resolution") && root["resolution"].isString()) {
                    const std::string res = root["resolution"].str();
                    const bool known = res == "best" || res == "1080p" || res == "1080p-hq" || res == "720p" ||
                                       (res == "1440p" && allow1440Locked());
                    if (known && res != g_settings.resolution) {
                        g_settings.resolution = res;
                        changed = true;
                    }
                }
                if (root.has("voiceRouting")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["voiceRouting"].asInt(g_settings.voiceRouting), 0, 1));
                    if (val != g_settings.voiceRouting) {
                        g_settings.voiceRouting = val;
                        media::audioSetVoiceRouting(g_settings.voiceRouting);
                        changed = true;
                    }
                }
                if (root.has("gameVolume")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["gameVolume"].asInt(g_settings.gameVolume), 0, 200));
                    if (val != g_settings.gameVolume) {
                        g_settings.gameVolume = val;
                        changed = true;
                    }
                }
                if (root.has("loftMusicVolume")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["loftMusicVolume"].asInt(g_settings.loftMusicVolume), 0, 100));
                    if (val != g_settings.loftMusicVolume) {
                        g_settings.loftMusicVolume = val;
                        media::setLoftMusicVolume(val);
                        changed = true;
                    }
                }
                if (root.has("voiceVolume")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["voiceVolume"].asInt(g_settings.voiceVolume), 0, 100));
                    if (val != g_settings.voiceVolume) {
                        g_settings.voiceVolume = val;
                        media::setVoiceVolume(val);
                        changed = true;
                    }
                }
                if (root.has("vibrationEnabled")) {
                    bool val = root["vibrationEnabled"].asBool(g_settings.vibrationEnabled);
                    if (val != g_settings.vibrationEnabled) {
                        g_settings.vibrationEnabled = val;
                        input::setVibrationEnabled(val);
                        changed = true;
                    }
                }
                if (root.has("reduceMotion")) {
                    bool val = root["reduceMotion"].asBool(g_settings.reduceMotion);
                    if (val != g_settings.reduceMotion) {
                        g_settings.reduceMotion = val;
                        ui::setReduceMotion(val);
                        changed = true;
                    }
                }
                if (root.has("maxBitrateMbps")) {
                    int raw = static_cast<int>(root["maxBitrateMbps"].asInt(g_settings.maxBitrateMbps));
                    int val = (raw <= 0 || raw >= 100) ? 0 : static_cast<int>(std::clamp(raw, 5, 75));
                    if (val != g_settings.maxBitrateMbps) {
                        g_settings.maxBitrateMbps = val;
                        changed = true;
                    }
                }
                if (root.has("fpsLimit")) {
                    int val = static_cast<int>(root["fpsLimit"].asInt(g_settings.fpsLimit));
                    if ((val == 0 || val == 30 || val == 60 || val == 120) && val != g_settings.fpsLimit) {
                        g_settings.fpsLimit = val;
                        changed = true;
                    }
                }
                if (root.has("highRefresh")) {
                    bool val = root["highRefresh"].asBool(g_settings.highRefresh);
                    if (val != g_settings.highRefresh) {
                        g_settings.highRefresh = val;
                        changed = true;
                    }
                }
                if (root.has("deadzoneLeft")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["deadzoneLeft"].asInt(g_settings.deadzoneLeft), 0, 50));
                    if (val != g_settings.deadzoneLeft) {
                        g_settings.deadzoneLeft = val;
                        changed = true;
                    }
                }
                if (root.has("deadzoneRight")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["deadzoneRight"].asInt(g_settings.deadzoneRight), 0, 50));
                    if (val != g_settings.deadzoneRight) {
                        g_settings.deadzoneRight = val;
                        changed = true;
                    }
                }
                if (root.has("lightBarMode")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["lightBarMode"].asInt(g_settings.lightBarMode), 0, 2));
                    if (val != g_settings.lightBarMode) {
                        g_settings.lightBarMode = val;
                        changed = true;
                    }
                }
                if (root.has("lightBarColour") && root["lightBarColour"].isString()) {
                    std::string hexStr = root["lightBarColour"].str();
                    if (hexStr.size() == 7 && hexStr[0] == '#') {
                        uint32_t rgb = static_cast<uint32_t>(std::strtoul(hexStr.c_str() + 1, nullptr, 16));
                        uint32_t val = 0xFF000000u | (rgb >> 16 & 0xFF) | (rgb & 0xFF00) | (rgb & 0xFF) << 16;
                        if (val != g_settings.lightBarColour) {
                            g_settings.lightBarColour = val;
                            changed = true;
                        }
                    }
                }
                if (root.has("triggerStrength")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["triggerStrength"].asInt(g_settings.triggerStrength), 0, 4));
                    if (val != g_settings.triggerStrength) {
                        g_settings.triggerStrength = val;
                        changed = true;
                    }
                }
                if (root.has("triggerProfile")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["triggerProfile"].asInt(g_settings.triggerProfile), 0, 2));
                    if (val != g_settings.triggerProfile) {
                        g_settings.triggerProfile = val;
                        input::setTriggerProfile(g_settings.triggerProfile);
                        changed = true;
                    }
                }
                if (root.has("audioHaptics")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["audioHaptics"].asInt(g_settings.audioHaptics), 0, 3));
                    if (val != g_settings.audioHaptics) {
                        g_settings.audioHaptics = val;
                        media::setAudioHapticsLevel(g_settings.audioHaptics);
                        changed = true;
                    }
                }
                if (root.has("queueReadyAlert")) {
                    bool val = root["queueReadyAlert"].asBool(g_settings.queueReadyAlert);
                    if (val != g_settings.queueReadyAlert) {
                        g_settings.queueReadyAlert = val;
                        changed = true;
                    }
                }
                if (root.has("previewFeatures")) {
                    bool val = root["previewFeatures"].asBool(g_settings.previewFeatures);
                    if (val != g_settings.previewFeatures) {
                        g_settings.previewFeatures = val;
                        changed = true;
                    }
                }
                if (root.has("usbControllers") || root.has("usb_controllers") || root.has("enable_onefamily")) {
                    bool val = root.has("usbControllers") ? root["usbControllers"].asBool(g_settings.usbControllers)
                             : root.has("usb_controllers") ? root["usb_controllers"].asBool(g_settings.usbControllers)
                             : root["enable_onefamily"].asBool(g_settings.usbControllers);
                    if (val != g_settings.usbControllers) {
                        g_settings.usbControllers = val;
                        input::setUsbPadsEnabled(val);
                        changed = true;
                    }
                }
                if (root.has("guitarStrum")) {
                    const bool val = root["guitarStrum"].asBool(g_settings.guitarStrum);
                    if (val != g_settings.guitarStrum) {
                        g_settings.guitarStrum = val;
                        input::setGuitarStrum(val);
                        changed = true;
                    }
                }
                if (root.has("videoDecoder")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["videoDecoder"].asInt(g_settings.videoDecoder), 0, 1));
                    if (val != g_settings.videoDecoder) {
                        g_settings.videoDecoder = val;
                        changed = true;
                        {
                            std::lock_guard<std::mutex> pLock(g_playerMutex);
                            if (g_player && g_player->running()) {
                                g_player->switchDecoder(val == 0);
                            }
                        }
                    }
                }
                if (root.has("padMap")) {
                    input::PadMap newPad;
                    if (input::readPadMap(root["padMap"], newPad)) {
                        if (newPad != g_settings.padMap) {
                            g_settings.padMap = newPad;
                            changed = true;
                        }
                    }
                }
                if (root.has("keyMap")) {
                    auto newKeyMap = keyMapFromJson(root["keyMap"], g_settings.keyMap);
                    if (newKeyMap != g_settings.keyMap) {
                        g_settings.keyMap = newKeyMap;
                        changed = true;
                    }
                }
                if (root.has("touchpadShortcuts")) {
                    input::TouchpadShortcuts newTs;
                    if (input::readTouchpadShortcuts(root["touchpadShortcuts"], newTs)) {
                        if (newTs != g_settings.touchpadShortcuts) {
                            g_settings.touchpadShortcuts = newTs;
                            for (auto& [k, prof] : g_settings.perGame) {
                                prof.touchpadShortcuts = newTs;
                            }
                            changed = true;
                        }
                    }
                }
                if (root.has("padSpeakerVolume")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["padSpeakerVolume"].asInt(g_settings.padSpeakerVolume), 0, 100));
                    if (val != g_settings.padSpeakerVolume) {
                        g_settings.padSpeakerVolume = val;
                        padSpeakerVol = g_settings.padSpeakerVolume;
                        changed = true;
                    }
                }
                if (root.has("sharpness")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["sharpness"].asInt(g_settings.sharpness), 0, 3));
                    if (val != g_settings.sharpness) {
                        g_settings.sharpness = val;
                        changed = true;
                    }
                }
                if (root.has("upscaler")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["upscaler"].asInt(g_settings.upscaler), 0, 3));
                    if (val != g_settings.upscaler) {
                        g_settings.upscaler = val;
                        changed = true;
                    }
                }
                if (root.has("deband")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["deband"].asInt(g_settings.deband), 0, 3));
                    if (val != g_settings.deband) {
                        g_settings.deband = val;
                        changed = true;
                    }
                }
                if (root.has("gyroMode")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["gyroMode"].asInt(g_settings.gyroMode), 0, 4));
                    if (val != g_settings.gyroMode) {
                        g_settings.gyroMode = val;
                        changed = true;
                    }
                }
                if (root.has("gyroLevel")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["gyroLevel"].asInt(g_settings.gyroLevel), 1, 10));
                    if (val != g_settings.gyroLevel) {
                        g_settings.gyroLevel = val;
                        changed = true;
                    }
                }
                if (root.has("gyroCurveStart")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["gyroCurveStart"].asInt(g_settings.gyroCurveStart), 0, 40));
                    if (val != g_settings.gyroCurveStart) {
                        g_settings.gyroCurveStart = val;
                        changed = true;
                    }
                }
                if (root.has("gyroCurveExp")) {
                    int val = static_cast<int>(std::clamp<int64_t>(root["gyroCurveExp"].asInt(g_settings.gyroCurveExp), 10, 40));
                    if (val != g_settings.gyroCurveExp) {
                        g_settings.gyroCurveExp = val;
                        changed = true;
                    }
                }
                if (root.has("gyroInvertX")) {
                    bool val = root["gyroInvertX"].asBool(g_settings.gyroInvertX);
                    if (val != g_settings.gyroInvertX) {
                        g_settings.gyroInvertX = val;
                        changed = true;
                    }
                }
                if (root.has("gyroInvertY")) {
                    bool val = root["gyroInvertY"].asBool(g_settings.gyroInvertY);
                    if (val != g_settings.gyroInvertY) {
                        g_settings.gyroInvertY = val;
                        changed = true;
                    }
                }
                if (root.has("language")) {
                    std::string val = normalizeLanguageCode(root["language"].str());
                    if (!val.empty() && val != g_settings.language) {
                        g_settings.language = val;
                        ui::setLanguage(ui::languageFromCode(g_settings.language));
                        languageChanged = true;
                        changed = true;
                    }
                }
                if (root.has("touchpadMouse")) {
                    bool val = root["touchpadMouse"].asBool(g_settings.touchpadMouse);
                    if (val != g_settings.touchpadMouse) {
                        g_settings.touchpadMouse = val;
                        changed = true;
                    }
                }
                if (changed) {
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
            }
            if (changed) {
                snapshot.save(settingsPath());
                SettingsManager::instance().syncFrom(snapshot);
                if (languageChanged && g_ui) g_ui->invalidate();
                if (storeChanged || languageChanged) g_command = kReloadLibrary;
                applyControllerSettings();
                if (padSpeakerVol >= 0) {
                    media::setPadSpeakerVolume(padSpeakerVol);
                }
                if (g_core && g_core->streamScreen) {
                    g_core->streamScreen->syncFromSettings();
                }
                {
                    std::lock_guard<std::mutex> pLock(g_playerMutex);
                    if (g_player && g_player->running()) {
                        g_player->setFpsLimit(g_settings.fpsLimit);
                        g_player->setMaxBitrate(g_settings.maxBitrateMbps);
                        g_player->switchDecoder(g_settings.videoDecoder == 0);
                    }
                }
                std::string savedToast = ui::tr(ui::Str::SettingsSavedToast);
                platform::notify(savedToast);
                if (g_ui && !shell::caps().console) {
                    g_ui->showToast(savedToast);
                }
            }
            return true;
        },
        /*getSearchQuery=*/[]() -> std::string {
            return g_ui ? g_ui->searchQuery() : "";
        },
        /*setSearchQuery=*/[](const std::string& q) {
            if (g_ui) {
                g_ui->setSearchQuery(q);
            }
        },
        /*setSearchParams=*/[](const std::string* q, const std::string* tab, const json::Value* filters) {
            if (!g_ui) return;
            ui::Tab targetTab = g_ui->tab();
            const ui::Tab* tabPtr = nullptr;
            if (tab) {
                if (*tab == "gamepass" || *tab == "cloud" || *tab == "0") {
                    targetTab = ui::Tab::GamePass;
                    tabPtr = &targetTab;
                } else if (*tab == "library" || *tab == "own" || *tab == "meus_jogos" || *tab == "1") {
                    targetTab = ui::Tab::Library;
                    tabPtr = &targetTab;
                }
            }
            std::vector<std::pair<ui::AppUi::Filter, int>> filterList;
            if (filters && filters->isObject()) {
                auto checkField = [&](const char* f1, const char* f2, ui::AppUi::Filter filter) {
                    if (filters->has(f1)) {
                        const auto& val = (*filters)[f1];
                        filterList.push_back({filter, val.isBool() ? (val.asBool() ? 1 : 0) : val.asInt()});
                    } else if (f2 && filters->has(f2)) {
                        const auto& val = (*filters)[f2];
                        filterList.push_back({filter, val.isBool() ? (val.asBool() ? 1 : 0) : val.asInt()});
                    }
                };
                checkField("wishlist", "filterWishlist", ui::AppUi::Filter::Wishlist);
                checkField("free", "filterFree", ui::AppUi::Filter::Free);
                checkField("cheapest", "filterCheapest", ui::AppUi::Filter::Cheapest);
                checkField("mouseKeyboard", "filterMouseKeyboard", ui::AppUi::Filter::MouseKeyboard);
                checkField("plan", "filterPlan", ui::AppUi::Filter::Plan);
                checkField("console", "filterConsole", ui::AppUi::Filter::Console);
                checkField("mode", "filterMode", ui::AppUi::Filter::Mode);
                checkField("language", "filterLanguage", ui::AppUi::Filter::Language);
            }
            g_ui->setSearchState(q, tabPtr, (filters || !filterList.empty()) ? &filterList : nullptr);
        },
        /*getSearchParams=*/[](std::string& outQuery, std::string& outTab, json::Value& outFilters) {
            if (!g_ui) return;
            outQuery = g_ui->searchQuery();
            outTab = (g_ui->tab() == ui::Tab::Library) ? "library" : "gamepass";
            outFilters = json::Value::object();
            outFilters.set("wishlist", g_ui->filterSelectedPublic(ui::AppUi::Filter::Wishlist) != 0);
            outFilters.set("free", g_ui->filterSelectedPublic(ui::AppUi::Filter::Free) != 0);
            outFilters.set("cheapest", g_ui->filterSelectedPublic(ui::AppUi::Filter::Cheapest) != 0);
            outFilters.set("mouseKeyboard", g_ui->filterSelectedPublic(ui::AppUi::Filter::MouseKeyboard) != 0);
            outFilters.set("plan", g_ui->filterSelectedPublic(ui::AppUi::Filter::Plan));
            outFilters.set("console", g_ui->filterSelectedPublic(ui::AppUi::Filter::Console));
            outFilters.set("mode", g_ui->filterSelectedPublic(ui::AppUi::Filter::Mode));
            outFilters.set("language", g_ui->filterSelectedPublic(ui::AppUi::Filter::Language));
        },
        /*isStreaming=*/[]() -> bool {
            if (g_ui && (g_ui->screen() == ui::Screen::Streaming || g_ui->screen() == ui::Screen::Launching)) return true;
            std::lock_guard<std::mutex> pLock(g_playerMutex);
            return g_player && g_player->running();
        },
        /*injectGamepad=*/nullptr,
        /*getTelemetry=*/[](json::Value& stats) {
            std::lock_guard<std::mutex> lock(g_infoMutex);
            stats.set("fps", static_cast<int>(std::lround(g_streamInfo.fps)));
            stats.set("rttMs", g_streamInfo.rttMs);
            stats.set("mbps", std::round(g_streamInfo.mbps * 10.0) / 10.0);
            stats.set("lossPct", std::round(g_streamInfo.lossPct * 10.0) / 10.0);
            stats.set("qp", g_streamInfo.qp >= 0 ? static_cast<int>(std::lround(g_streamInfo.qp)) : -1);
            stats.set("decodeMs", std::round(g_streamInfo.decodeMs * 10.0) / 10.0);
            stats.set("isHwDecode", g_streamInfo.isHwDecode);
            stats.set("width", g_streamInfo.width);
            stats.set("height", g_streamInfo.height);
            // Read-only extras for the WebUI's telemetry tab.
            const StreamTelemetry& t = g_streamTelemetry;
            auto ms = [](double v) { return std::round(v * 10.0) / 10.0; };
            auto n = [](uint64_t v) { return static_cast<int64_t>(v); };
            stats.set("region", g_streamInfo.region);
            stats.set("degraded", g_streamInfo.degraded);
            stats.set("onScreenMs", ms(g_streamInfo.onScreenMs));
            stats.set("onScreenPeakMs", ms(t.onScreenPeakMs));
            stats.set("decodePeakMs", ms(t.decodePeakMs));
            stats.set("drawMs", ms(t.drawMs));
            stats.set("drawPeakMs", ms(t.drawPeakMs));
            stats.set("glassMs", ms(t.glassMs));
            stats.set("glassPeakMs", ms(t.glassPeakMs));
            stats.set("skippedNow", n(t.skippedNow));
            stats.set("skippedTotal", n(t.skippedTotal));
            stats.set("lateFrames", n(t.lateFrames));
            stats.set("decodeFailures", n(t.decodeFailures));
            stats.set("keyframeRequests", n(t.keyframeRequests));
            stats.set("rtpLost", n(t.rtpLost));
            stats.set("rtpRecovered", n(t.rtpRecovered));
            stats.set("rtpNacks", n(t.rtpNacks));
            stats.set("rtpDroppedFrames", n(t.rtpDroppedFrames));
            stats.set("gapMs", n(t.gapMs));
            stats.set("burst", n(t.burst));
            stats.set("frameLateMs", n(t.frameLateMs));
            stats.set("rembKbps", n(t.rembKbps));
            stats.set("bestRttMs", t.bestRttMs);
            stats.set("reconnects", t.reconnects);
            stats.set("sessionSeconds", n(t.seconds));
            stats.set("badSeconds", n(t.badSeconds));
            json::Value fpsArr = json::Value::array();
            for (int sample : t.fpsHistory) {
                fpsArr.push(static_cast<int64_t>(sample));
            }
            stats.set("fpsHistory", std::move(fpsArr));
            stats.set("fpsTarget", t.fpsTarget > 0 ? t.fpsTarget : 60);
        },
        /*getStreamMenuState=*/[](json::Value& menu) {
            ui::GameTile tile;
            {
                std::lock_guard<std::mutex> argLock(g_argMutex);
                tile = g_playTile;
            }
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            bool hasCustom = false;
            GameProfile prof = g_settings.profileForGame(tile.productId, tile.titleId, &hasCustom);
            menu.set("sharpness", prof.sharpness);
            menu.set("upscaler", prof.upscaler);
            menu.set("deband", prof.deband);
            menu.set("padSpeakerVolume", g_settings.padSpeakerVolume);
            menu.set("triggerProfile", prof.triggerProfile);
            menu.set("touchpadShortcuts", input::touchpadShortcutsJson(prof.touchpadShortcuts));
            menu.set("hasCustomProfile", hasCustom);
        },
        /*updateStreamMenu=*/[](const json::Value& update) -> bool {
            bool changed = false;
            int padSpeakerVol = -1;
            Settings snapshot;
            {
                ui::GameTile tile;
                {
                    std::lock_guard<std::mutex> argLock(g_argMutex);
                    tile = g_playTile;
                }
                std::string key = gameProfileKey(tile.productId, tile.titleId);

                std::lock_guard<std::mutex> lock(g_settingsMutex);
                bool hasCustom = !key.empty() && g_settings.perGame.count(key);

                if (update.has("sharpness")) {
                    int val = static_cast<int>(std::clamp<int64_t>(update["sharpness"].asInt(g_settings.sharpness), 0, 3));
                    int currentVal = hasCustom ? g_settings.perGame[key].sharpness : g_settings.sharpness;
                    if (val != currentVal) {
                        if (hasCustom) g_settings.perGame[key].sharpness = val;
                        else g_settings.sharpness = val;
                        changed = true;
                    }
                }
                if (update.has("upscaler")) {
                    int val = static_cast<int>(std::clamp<int64_t>(update["upscaler"].asInt(g_settings.upscaler), 0, 3));
                    int currentVal = hasCustom ? g_settings.perGame[key].upscaler : g_settings.upscaler;
                    if (val != currentVal) {
                        if (hasCustom) g_settings.perGame[key].upscaler = val;
                        else g_settings.upscaler = val;
                        changed = true;
                    }
                }
                if (update.has("deband")) {
                    int val = static_cast<int>(std::clamp<int64_t>(update["deband"].asInt(g_settings.deband), 0, 3));
                    int currentVal = hasCustom ? g_settings.perGame[key].deband : g_settings.deband;
                    if (val != currentVal) {
                        if (hasCustom) g_settings.perGame[key].deband = val;
                        else g_settings.deband = val;
                        changed = true;
                    }
                }
                if (update.has("padSpeakerVolume")) {
                    int val = static_cast<int>(std::clamp<int64_t>(update["padSpeakerVolume"].asInt(g_settings.padSpeakerVolume), 0, 100));
                    if (val != g_settings.padSpeakerVolume) {
                        g_settings.padSpeakerVolume = val;
                        padSpeakerVol = g_settings.padSpeakerVolume;
                        changed = true;
                    }
                }
                if (update.has("triggerProfile")) {
                    int val = static_cast<int>(std::clamp<int64_t>(update["triggerProfile"].asInt(g_settings.triggerProfile), 0, 2));
                    int currentVal = hasCustom ? g_settings.perGame[key].triggerProfile : g_settings.triggerProfile;
                    if (val != currentVal) {
                        if (hasCustom) g_settings.perGame[key].triggerProfile = val;
                        else g_settings.triggerProfile = val;
                        changed = true;
                    }
                }
                if (update.has("touchpadShortcuts")) {
                    input::TouchpadShortcuts newTs;
                    if (input::readTouchpadShortcuts(update["touchpadShortcuts"], newTs)) {
                        const auto& currTs = hasCustom ? g_settings.perGame[key].touchpadShortcuts : g_settings.touchpadShortcuts;
                        if (newTs != currTs) {
                            if (hasCustom) g_settings.perGame[key].touchpadShortcuts = newTs;
                            else g_settings.touchpadShortcuts = newTs;
                            changed = true;
                        }
                    }
                }
                if (changed) {
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
            }
            if (changed) {
                snapshot.save(settingsPath());
                if (padSpeakerVol >= 0) {
                    media::setPadSpeakerVolume(padSpeakerVol);
                }
                if (g_core && g_core->streamScreen) {
                    g_core->streamScreen->syncFromSettings();
                }
                platform::notify(ui::tr(ui::Str::GameSettingsSavedToast));
            }
            return true;
        },
        /*streamAction=*/[](const std::string& action) {
            if (action == "xbox_guide" || action == "guide") {
                g_xboxButtonUntil = platform::nowMs() + 300;
            } else if (action == "end_session" || action == "leave") {
                g_cancel = true;
            }
        },
        /*getMinigameState=*/[](json::Value& out) {
            if (g_ui) g_ui->fillMinigameJson(out);
        },
        /*minigameAction=*/[](const json::Value& body) -> bool {
            return g_ui ? g_ui->handleMinigameAction(body) : false;
        },
        /*renderTcgCardPng=*/[](const std::string& cardId, bool foil, bool fullArt,
                                int atk, int hp, int maxHp, std::string& outPng) -> bool {
            return g_ui ? g_ui->renderTcgCardPng(cardId, foil, fullArt, atk, hp, maxHp, outPng) : false;
        },
        /*companionAction=*/[](const std::string& action) -> int {
            int cmd = kNone;
            if (action == "refresh_library") cmd = kReloadLibrary;
            else if (action == "network_test") cmd = kNetworkTest;
            else if (action == "signin_check") cmd = kCheckSignIn;
            else if (action == "refresh_consoles") cmd = kConsoles;
            else return -1;

            if (!g_ui) return -1;
            const ui::Screen scr = g_ui->screen();
            bool streaming = (scr == ui::Screen::Streaming || scr == ui::Screen::Launching);
            if (!streaming) {
                std::lock_guard<std::mutex> pLock(g_playerMutex);
                streaming = g_player && g_player->running();
            }
            if (streaming || g_playPending.load()) {
                return 1;
            }
            if (action == "refresh_library" && g_ui->loading()) {
                return 1;
            }
            if (action == "network_test" && g_ui->networkTestState().running) {
                return 1;
            }
            if (action == "signin_check" && g_ui->signInCheckState().running) {
                return 1;
            }
            int idle = kNone;
            if (!g_command.compare_exchange_strong(idle, cmd)) {
                return 1;
            }
            if (action == "refresh_library") {
                g_ui->setLoading(true, 0, 0);
            } else if (action == "network_test") {
                ui::NetworkTestState st;
                st.running = true;
                st.natStatus = "Probing UDP STUN...";
                g_ui->setNetworkTestState(st);
            } else if (action == "signin_check") {
                ui::SignInCheckState st = g_ui->signInCheckState();
                st.running = true;
                g_ui->setSignInCheckState(st);
            }
            return 0;
        },
        /*getAchievements=*/[](json::Value& out, bool forceRefresh) {
            if (g_ui) g_ui->fillAchievementsJson(out, forceRefresh);
        },
        /*getAchievementIconUrl=*/[](const std::string& xboxTitleId, const std::string& achId) -> std::string {
            return g_ui ? g_ui->achievementIconRemoteUrl(xboxTitleId, achId) : std::string();
        },
        /*getAccounts=*/[](json::Value& out) {
            const AccountStatusSnapshot snap = accountStatusSnapshot();
            json::Value xb = json::Value::object();
            xb.set("connected", snap.xboxConnected);
            xb.set("needsReauth", snap.xboxNeedsReauth);
            xb.set("gamertag", snap.xboxGamertag);
            xb.set("xuid", snap.xboxXuid);
            xb.set("subscription", snap.xboxSubscription);
            out.set("xbox", std::move(xb));

            json::Value gfn = json::Value::object();
            gfn.set("connected", snap.gfnConnected);
            gfn.set("connecting", snap.gfnConnecting);
            gfn.set("needsReauth", snap.gfnNeedsReauth);
            gfn.set("displayName", snap.gfnDisplayName);
            gfn.set("userId", snap.gfnUserId);
            gfn.set("tier", snap.gfnTier);
            gfn.set("maxSessionSeconds", snap.gfnMaxSessionSeconds);
            gfn.set("providerName", snap.gfnProviderName);
            {
                json::Value linkedArr = json::Value::array();
                for (const auto& s : snap.gfnLinkedStores) {
                    linkedArr.push(json::Value(s));
                }
                gfn.set("linkedStores", std::move(linkedArr));

                json::Value detailsArr = json::Value::array();
                for (const auto& d : snap.gfnLinkedStoreDetails) {
                    json::Value obj = json::Value::object();
                    obj.set("store", d.store);
                    obj.set("alsPlatform", d.alsPlatform);
                    obj.set("displayName", d.displayName);
                    obj.set("linked", d.linked);
                    obj.set("linkingSupported", d.linkingSupported);
                    obj.set("syncSupported", d.syncSupported);
                    obj.set("syncState", d.syncState);
                    obj.set("syncedGames", d.syncedGames);
                    obj.set("userDisplayName", d.userDisplayName);
                    obj.set("expiresIn", d.expiresIn);
                    detailsArr.push(std::move(obj));
                }
                gfn.set("storeDetails", std::move(detailsArr));
                gfn.set("syncedGamesTotal", snap.gfnSyncedGamesTotal);
                gfn.set("linkableStoreCount", snap.gfnLinkableStoreCount);

                json::Value linkObj = json::Value::object();
                linkObj.set("active", snap.gfnStoreLink.active);
                linkObj.set("cancelling", snap.gfnStoreLink.cancelling);
                linkObj.set("store", snap.gfnStoreLink.store);
                linkObj.set("mode", snap.gfnStoreLink.mode);
                linkObj.set("userCode", snap.gfnStoreLink.userCode);
                linkObj.set("verificationUri", snap.gfnStoreLink.verificationUri);
                linkObj.set("verificationUriComplete", snap.gfnStoreLink.verificationUriComplete);
                linkObj.set("statusText", snap.gfnStoreLink.statusText);
                linkObj.set("error", snap.gfnStoreLink.error);
                linkObj.set("busy", snap.gfnStoreLink.busy);
                gfn.set("storeLink", std::move(linkObj));
            }
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                gfn.set("region", g_settings.gfnRegion);
                gfn.set("provider", g_settings.gfnProvider);
                gfn.set("preferredStore", g_settings.gfnPreferredStore);
            }
            {
                json::Value zones = json::Value::array();
                if (g_ui) {
                    for (const auto& z : g_ui->gfnRegions()) {
                        zones.push(json::Value(z));
                    }
                } else {
                    zones.push(json::Value(std::string("")));
                }
                gfn.set("zones", std::move(zones));
            }
            out.set("gfn", std::move(gfn));

            json::Value psbox = json::Value::object();
            psbox.set("displayName", g_ui ? g_ui->effectiveLoftDisplayName() : snap.psboxDisplayName);
            psbox.set("customDisplayName", snap.psboxDisplayName);
            psbox.set("userId", snap.psboxUserId);
            out.set("psbox", std::move(psbox));
        },
        /*accountAction=*/[](const std::string& action, const json::Value& body, std::string& err) -> bool {
            return handleAccountAction(action, body, err);
        },
        /*getPrivateWords=*/[]() -> std::vector<std::string> {
            return collectPrivateWords();
        }
    });
    bool webStarted = false;
    if (g_settings.webServerEnabled) {
        webStarted = startWebServer();
    }
    g_ui->setWebUrl(webStarted ? webServerUrl() : std::string());
    g_ui->setHardwareCursor(shell::caps().systemPointer);
    syncSystemCursor();
    {
        g_ui->setAllow1440(allow1440Locked());
        std::string displayVer = std::string(XC_APP_VERSION) + " (" + XC_BUILD_ID + ")";
        g_ui->setUpdateState(displayVer, {}, false);  // Settings shows this version before any check
        g_ui->setSettings(ui::choiceFromSettings(g_settings));
        g_ui->setPerGameSettings(g_settings.perGame);
        g_ui->setGyroDefaults(g_settings.gyroMode, g_settings.gyroLevel);
        applyControllerSettings();
        g_ui->setRegionLatency(g_settings.regionRtt);
        g_ui->setPrefs(g_settings.hidden, g_settings.librarySort == "az"        ? ui::LibrarySort::AZ
                                          : g_settings.librarySort == "console" ? ui::LibrarySort::Console
                                                                                : ui::LibrarySort::Recent,
                       g_settings.favorites, g_settings.wishlist, g_settings.gfnOwned);
        g_ui->setGfnSettings(g_settings.gfnRegion, g_settings.gfnPreferredStore, g_settings.gfnProvider);
        pushAccountStatusToUi();

        // Offline Cache / Instant-Resume: immediately load cached libraries before network
        std::string cacheFile = libraryCachePath();
        auto initialLib = std::make_shared<Library>();
        initialLib->setCachePath(cacheFile);
        initialLib->setPlaytime(g_settings.titlePlaytime);
        initialLib->setFavorites(g_settings.favorites);
        initialLib->setWishlist(g_settings.wishlist);

        auto initialGfn = std::make_shared<gfn::GfnCatalog>();
        initialGfn->setCachePath(gfnLibraryCachePath());
        initialGfn->setStoreFilter(g_settings.gfnPreferredStore);
        initialGfn->setFavorites(g_settings.favorites);
        initialGfn->setPlaytime(g_settings.titlePlaytime);
        if (hasGfnAccount) {
            gfn::ExternalOwnedCache extCache;
            if (gfn::loadExternalOwnedCache(gfnSyncedOwnedPath(), extCache) &&
                !extCache.cmsIdsByStore.empty()) {
                initialGfn->setExternalOwned(extCache.cmsIdsByStore);
            }
        }
        const auto comp = CatalogComposer::restoreCached(*initialLib, *initialGfn, hasXboxAccount, hasGfnAccount);
        const bool xboxCacheOk = comp.hasXbox();
        const bool gfnCacheOk = comp.hasGfn();

        if (xboxCacheOk || gfnCacheOk) {
            if (xboxCacheOk) {
                setInitialLibrary(initialLib);
                if (!initialLib->subscription().empty()) g_ui->setSubscription(initialLib->subscription());
                g_ui->setFreeTierSession(initialLib->freeTierSessionSeconds());
            }
            if (gfnCacheOk) {
                setInitialGfnCatalog(initialGfn);
            }
            auto rows = comp.rows();
            auto owned = comp.owned();
            const auto rowCount = rows.size();
            const auto ownedCount = owned.size();
            g_ui->setCatalogState(std::move(rows), std::move(owned), comp.purchasable(),
                                  comp.ownedKnown(), comp.gamePassMember(),
                                  comp.gamePassSearchPool(),
                                  comp.librarySearchPool(/*includeGfn=*/!comp.hasGfn()));
            XC_LOGI("instant-resume: loaded offline cache (%zu rows, %zu owned, gfn=%d)",
                    rowCount, ownedCount, gfnCacheOk ? 1 : 0);
        }
    }
    g_ui->setCaps(uiCaps());
    {
        int startPhysW = 0, startPhysH = 0;
        if (haveDisplay) display::physicalSize(startPhysW, startPhysH);
        int startSafeArea = 0;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            startSafeArea = g_settings.safeArea;
        }
        g_core->applyDisplayLayout(startPhysW, startPhysH, startSafeArea, /*forceRebuild=*/true);
    }
    if (shell::caps().window && input::anyPadCaps().kind == input::PadKind::None
#if defined(XC_PLATFORM_MOBILE)
        && !platform::hasTouchscreen()
#endif
    ) {
        ui::g_keyboardHints = true;
    }
    shell::setMouseHandler([](const shell::MouseEvent& mev) {
        if (!g_ui || g_ui->screen() == ui::Screen::Streaming || isLoftRtcGuestWatching()) return;
        static float s_lastMx = -1000.0f, s_lastMy = -1000.0f;
        bool activateKb = false;
        if (mev.kind == shell::MouseEvent::Kind::Move) {
            if (s_lastMx < -500.0f) {
                s_lastMx = mev.x;
                s_lastMy = mev.y;
            } else if (std::hypot(mev.x - s_lastMx, mev.y - s_lastMy) >= 4.0f) {
                s_lastMx = mev.x;
                s_lastMy = mev.y;
                activateKb = true;
            }
        } else if (mev.kind == shell::MouseEvent::Kind::ButtonDown ||
                   mev.kind == shell::MouseEvent::Kind::Wheel) {
            s_lastMx = mev.x;
            s_lastMy = mev.y;
            activateKb = true;
        }
        syncSystemCursor();
#if !defined(XC_TARGET_WEBOS)
        if (activateKb) {
            shell::setCursorVisible(true);
            if (g_core) g_core->keyboardActiveAt = Core::now0();
            if (!ui::g_keyboardHints.load()) {
                ui::g_keyboardHints = true;
                g_ui->invalidate();
                if (g_core && g_core->streamScreen) g_core->streamScreen->redrawMenu();
            }
        }
#else
        if (activateKb) {
            shell::setCursorVisible(true);
        }
#endif
        ui::UiEvent ev;
        if (mev.kind == shell::MouseEvent::Kind::Move) {
            ev = g_ui->onMouseMove(mev.x, mev.y);
        } else if (mev.kind == shell::MouseEvent::Kind::ButtonDown) {
            ev = g_ui->onMouseDown(mev.x, mev.y, mev.button);
        } else if (mev.kind == shell::MouseEvent::Kind::ButtonUp) {
            ev = g_ui->onMouseUp(mev.x, mev.y, mev.button);
        } else if (mev.kind == shell::MouseEvent::Kind::Wheel) {
            g_ui->setMouseCursor(mev.x, mev.y, true);
            ev = g_ui->onMouseWheel(mev.wheelX, mev.wheelY);
        }
        if (ev.action != ui::Action::None && g_core) {
            g_core->dispatchUiAction(ev);
        }
    });
    shell::setTouchHandler([](const shell::TouchEvent& tev) {
        if (!g_core || isLoftRtcGuestWatching()) return;
        if (g_ui && g_ui->screen() == ui::Screen::Streaming) {
            if (g_core->streamScreen) {
                g_core->streamScreen->onTouch(tev);
            }
            return;
        }
        if (g_ui) {
            if (ui::g_keyboardHints.load()) {
                ui::g_keyboardHints = false;
                if (g_ui->mouseCursorVisible()) {
                    g_ui->setMouseCursor(g_ui->mouseCursorX(), g_ui->mouseCursorY(), false);
                }
                g_ui->invalidate();
                if (g_core->streamScreen) g_core->streamScreen->redrawMenu();
            }
            ui::UiEvent ev = g_ui->onTouch(tev);
            if (ev.action != ui::Action::None) {
                g_core->dispatchUiAction(ev);
            }
        }
    });

    if (g_autoplay.title.empty()) {
        if (!automaticReportsEnabled()) {
            report::clearAutomatic();
        } else if (g_lastCrash.found) {
            std::string previous;
            platform::readFile(platform::dataDir() + "/xcloud.prev.log", previous);
            std::string ctx = report::logExcerpt(previous, false, 30);
            if (!g_lastCrash.crash.empty()) {
                if (!ctx.empty()) ctx += '\n';
                ctx += g_lastCrash.crash;
            }
            report::queueAutomatic(g_lastCrash.kind, g_lastCrash.stage, ctx, prevLogPath, collectPrivateWords());
        }
    }
    if (!net::initTls(g_autoplay.badCa ? platform::assetDir() + "/missing.pem" : platform::caBundlePath())) {
        // The step that failed, and where the log is: what a bug report needs.
        platform::notify(ui::tr(ui::Str::SecureConnUnavailableToast));
        g_ui->showError("Secure connections could not be set up: " + net::tlsInitError() + ". Log: " +
                        platform::dataDir() + "/xcloud.log");
        if (g_autoplay.badCa) XC_LOGI("AUTOPLAY END: TLS setup error shown");
    } else {
        if (g_autoplay.badCa) XC_LOGI("AUTOPLAY END: missing CA bundle, built-in copy %s", net::usingBuiltinCa() ? "used" : "NOT used");
        if (g_autoplay.testCa) net::addTrustedCa(platform::dataDir() + "/test-ca.pem");
        startWorker();
        if (g_autoplay.title.empty()) {
            static platform::Thread uploader;
            platform::startThread(uploader, [] {
                unsigned ticks = 29;
                while (!g_quit) {
                    if (++ticks >= 30) {
                        ticks = 0;
                        if (automaticReportsEnabled()) report::sendAutomatic();
                    }
                    platform::sleepMs(1000);
                }
            });
        }
    }
    g_core->streamScreen.emplace(fonts);
    g_core->streamScreen->setCaps(uiCaps());
    crash::startWatchdog(15000);  // a main loop stuck for 15 s leaves a marker
    platform::setThreadAffinity(platform::ThreadRole::Main, "xcloud_main");
    return true;
}

void Core::dispatchUiAction(const ui::UiEvent& ev) {
    switch (ev.action) {
        case ui::Action::Play: {
            if (accountStatusSnapshot().gfnStoreLink.active) {
                std::string ignoredErr;
                handleAccountAction("gfn_store_cancel", json::Value::object(), ignoredErr);
            }
            {
                std::lock_guard<std::mutex> lock(g_argMutex);
                g_playTile = ev.game;
                g_playPending = true;
                g_command = kPlay;
            }
            // The launch screen at once: the worker may take seconds to get to the command
            // (a library refresh after a game was got), and a button that does nothing gets
            // pressed again and again.
            g_ui->showLaunching(ev.game, ui::tr(ui::Str::Connecting));
            break;
        }
        case ui::Action::ClaimFreeGame: {
            std::lock_guard<std::mutex> lock(g_argMutex);
            g_playTile = ev.game;
            g_command = kClaimFree;
            break;
        }
        case ui::Action::SignOut:
            g_gfnLinkCancel.store(true);
            g_cancel = true;
            g_command = kSignOut;
            break;
        case ui::Action::Retry: g_command = kSignIn; break;
        case ui::Action::ConsolesShown: {
            int idle = kNone;
            g_command.compare_exchange_strong(idle, kConsoles);  // not over a pending command
            break;
        }
        case ui::Action::CancelLaunch: {
            // Not started yet: the command withdrawn, back to the game's page.
            int play = kPlay;
            if (g_playPending.exchange(false) && g_command.compare_exchange_strong(play, kNone)) {
                ui::GameTile tile;
                {
                    std::lock_guard<std::mutex> lock(g_argMutex);
                    tile = g_playTile;
                }
                g_ui->showDetails(tile);
                break;
            }
            g_cancel = true;
            break;
        }
        case ui::Action::PrefsChanged: {
            Settings snapshot;
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                g_settings.hidden = ev.hidden;
                g_settings.favorites = ev.favorites;
                g_settings.wishlist = ev.wishlist;
                g_settings.gfnOwned = ev.gfnOwned;
                g_settings.librarySort = ev.librarySort == ui::LibrarySort::AZ        ? "az"
                                         : ev.librarySort == ui::LibrarySort::Console ? "console"
                                                                                       : "recent";
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());  // warns itself
            crash::heartbeat();
            XC_LOGI("prefs saved: %zu hidden, %zu favorites, %zu wishlist, sort %s", snapshot.hidden.size(),
                    snapshot.favorites.size(), snapshot.wishlist.size(), snapshot.librarySort.c_str());
            updateLibraryFavorites(snapshot.favorites);
            updateLibraryWishlist(snapshot.wishlist);
            break;
        }
        case ui::Action::GameSettingsChanged: {
            Settings snapshot;
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                std::string key = app::gameProfileKey(ev.game.productId, ev.game.titleId);
                if (ev.hasGameProfile) {
                    g_settings.perGame[key] = ev.gameProfile;
                    XC_LOGI("per-game profile saved for %s (%s)", ev.game.name.c_str(), key.c_str());
                } else {
                    g_settings.perGame.erase(key);
                    XC_LOGI("per-game profile reset to default for %s (%s)", ev.game.name.c_str(), key.c_str());
                }
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());  // warns itself
            crash::heartbeat();
            break;
        }
        case ui::Action::SettingsChanged:
            // Row titles and game details come from the catalog in the
            // chosen language.
            if (saveSettings(ev.settings)) g_command = kReloadLibrary;
            break;
        case ui::Action::UpdateNow: {
            if (g_ui->screen() == ui::Screen::Settings) saveSettings(ev.settings);
            int idle = kNone;
            if (!g_command.compare_exchange_strong(idle, kUpdate)) XC_LOGW("update: the worker is busy");
            break;
        }
        case ui::Action::UpdateLater: skipOfferedUpdate(); break;
        case ui::Action::StoreCountry:
            saveSettings(ev.settings);
            g_command = kReloadLibrary;
            break;
        case ui::Action::LoginCountry:
            // A new sign-in, as the country chosen (or the console's own).
            saveSettings(ev.settings);
            XC_LOGI("sign-in country: %s", ev.settings.loginCountry.empty() ? "off" : ev.settings.loginCountry.c_str());
            g_command = kSignIn;
            break;
        case ui::Action::Report: openReport(ev.reportWhat, false, ui::tr(ui::Str::ReportProblem)); break;
        case ui::Action::Quit: quitAsked_ = true; break;  // desktop only (the PS5 never asks)
        case ui::Action::OpenUrl: {
            // A desktop: the sign-in page, the report form, the release page.
            bool ok = shell::openUrl(ev.url);
            XC_LOGI("browser: %s (a link of %zu characters)", ok ? "opened" : "could not be opened", ev.url.size());
            if (g_ui) {
                g_ui->showToast(ui::tr(ok ? ui::Str::OpeningBrowser : ui::Str::BrowserOpenFailed));
                if (ev.url.starts_with("https://checkout.stripe.com/")) {
                    g_ui->notifyLoftSupportBrowserResult(ok);
                }
            }
            break;
        }
        case ui::Action::CopyClipboard: {
            bool ok = shell::setClipboardText(ev.clipboardText);
            if (ok && g_ui) {
                g_ui->showToast(ui::tr(ui::Str::SignInCodeCopied));
                XC_LOGI("auth: pairing code copied to clipboard");
            }
            break;
        }
        case ui::Action::RefreshLibrary: {
            XC_LOGI("library: manual refresh requested");
            g_command = kReloadLibrary;
            if (g_ui) {
                g_ui->showToast(ui::tr(ui::Str::RefreshingLibrary));
                g_ui->setLoading(true, 0, 0);
            }
            platform::notify(ui::tr(ui::Str::RefreshingLibrary));
            break;
        }
        case ui::Action::CheckSignIn:
        case ui::Action::EnablePreview: {
            const int check = ev.action == ui::Action::EnablePreview ? kEnablePreview : kCheckSignIn;
            int idle = kNone;
            if (!g_command.compare_exchange_strong(idle, check)) {
                auto state = g_ui->signInCheckState();
                state.running = false;
                g_ui->setSignInCheckState(state);
            }
            break;
        }
        case ui::Action::RunNetworkTest: {
            XC_LOGI("network test: requested from Settings");
            bool sent = false;
            for (int i = 0; i < 20; ++i) {
                int idle = kNone;
                if (g_command.compare_exchange_strong(idle, kNetworkTest)) {
                    sent = true;
                    break;
                }
                platform::sleepMs(5);
            }
            if (!sent) {
                XC_LOGW("network test: worker was busy, overwriting command queue");
                g_command.store(kNetworkTest);
            }
            break;
        }
        case ui::Action::SyncTrophies: {
            saveSettings(ev.settings);
            XC_LOGI("trophy sync: requested from Settings (saved syncTrophies=%d)", g_settings.syncTrophies ? 1 : 0);
            trophy::requestTrophySync(true);
            break;
        }
        case ui::Action::RemoveTrophies: {
            saveSettings(ev.settings);
            XC_LOGI("trophy remove: requested from Settings (saved syncTrophies=%d)", g_settings.syncTrophies ? 1 : 0);
            trophy::requestRemoveTrophies();
            break;
        }
        case ui::Action::TestQueueAlert: {
            XC_LOGI("settings: manual queue-ready alert test requested");
            playQueueReadyAlert();
            break;
        }
        case ui::Action::ResetSettings: {
            XC_LOGI("settings: restoring factory default settings");
            bool langChanged = false;
            std::string resetPsboxId, resetPsboxName;
            Settings snapshot;
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                std::string prevLang = g_settings.language;
                std::string keptPsboxId = g_settings.psboxUserId;
                std::string keptPsboxName = g_settings.psboxDisplayName;
                bool keptOnboarded = g_settings.onboardingCompleted;
                std::string keptListsAcct = g_settings.listsAccount;
                auto keptAccountLists = std::move(g_settings.accountLists);
                g_settings = app::Settings{};
                g_settings.psboxUserId = std::move(keptPsboxId);
                g_settings.psboxDisplayName = std::move(keptPsboxName);
                g_settings.onboardingCompleted = keptOnboarded;
                g_settings.listsAccount = std::move(keptListsAcct);
                g_settings.accountLists = std::move(keptAccountLists);
                g_settings.ensurePsboxUserId();
                resetPsboxId = g_settings.psboxUserId;
                resetPsboxName = g_settings.psboxDisplayName;
                langChanged = g_settings.language != prevLang;
                refreshSettingsUiLocked();
                if (g_ui) {
                    g_ui->setPerGameSettings(g_settings.perGame);
                    g_ui->setGfnSettings(g_settings.gfnRegion, g_settings.gfnPreferredStore, g_settings.gfnProvider);
                    g_ui->setPsboxDisplayName(g_settings.psboxDisplayName);
                }
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());
            crash::heartbeat();
            updateAccountStatus([&](AccountStatusSnapshot& s) {
                s.psboxUserId = resetPsboxId;
                s.psboxDisplayName = resetPsboxName;
            });
            ui::setLanguage(ui::languageFromCode(snapshot.language));
            ui::setReduceMotion(snapshot.reduceMotion);
            applyControllerSettings();
            media::setPadSpeakerVolume(snapshot.padSpeakerVolume);
            media::setLoftMusicVolume(snapshot.loftMusicVolume);
            media::setVoiceVolume(snapshot.voiceVolume);
            if (g_core && g_core->streamScreen) {
                g_core->streamScreen->syncFromSettings();
            }
            updateLibraryFavorites(snapshot.favorites);
            updateLibraryWishlist(snapshot.wishlist);
            updateGfnStoreFilter(snapshot.gfnPreferredStore);
            platform::notify(ui::tr(ui::Str::SettingsResetNotice));
            if (langChanged) g_command = kReloadLibrary;
            break;
        }
        case ui::Action::SkipOnboarding: {
            Settings snapshot;
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                g_settings.onboardingCompleted = true;
                g_settings.ensurePsboxUserId();
                if (g_settings.listsAccount.empty()) g_settings.useListsOf(g_settings.psboxUserId);
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());
            crash::heartbeat();
            if (g_ui) g_ui->showHome();
            break;
        }
        case ui::Action::OpenAccountCenter: {
            if (g_ui) g_ui->showAccountCenter();
            break;
        }
        case ui::Action::SignInXbox: {
            beginProviderSignIn(provider::ProviderKind::XboxCloud);
            break;
        }
        case ui::Action::SignOutXbox: {
            g_command.store(kSignOutXbox);
            break;
        }
        case ui::Action::SignInGfn: {
            beginProviderSignIn(provider::ProviderKind::GeForceNow);
            break;
        }
        case ui::Action::SignOutGfn: {
            g_gfnLinkCancel.store(true);
            g_command.store(kSignOutGfn);
            break;
        }
        case ui::Action::SaveGfnSettings: {
            std::string reg, store, prov, prevProv, prevReg;
            bool storeChanged = false;
            Settings snapshot;
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                prevProv = normalizeGfnProvider(ev.gfnPreviousProvider);
                prevReg = g_settings.gfnRegion;
                const std::string normProv = normalizeGfnProvider(ev.gfnProvider);
                g_settings.gfnProvider = normProv;
                if (ev.gfnProviderConfirmed) {
                    g_settings.gfnRegion.clear();
                } else {
                    g_settings.gfnRegion = normalizeGfnRegion(ev.gfnRegion);
                }
                const std::string normStore = normalizeGfnStore(ev.gfnPreferredStore);
                if (normStore != g_settings.gfnPreferredStore) {
                    g_settings.gfnPreferredStore = normStore;
                    storeChanged = true;
                }
                reg = g_settings.gfnRegion;
                store = g_settings.gfnPreferredStore;
                prov = g_settings.gfnProvider;
                g_settingsVersion.fetch_add(1);
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());
            crash::heartbeat();
            if (storeChanged) updateGfnStoreFilter(store);
            if (ev.gfnProviderConfirmed) {
                beginGfnProviderSwitch(prevProv, prevReg);
                if (g_ui) g_ui->setGfnSettings(reg, store, prov);
            }
            break;
        }
        case ui::Action::SavePsboxDisplayName: {
            std::string uid;
            Settings snapshot;
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                g_settings.psboxDisplayName = ev.textInput;
                g_settings.ensurePsboxUserId();
                uid = g_settings.psboxUserId;
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());
            crash::heartbeat();
            updateAccountStatus([&](AccountStatusSnapshot& s) {
                s.psboxDisplayName = ev.textInput;
                s.psboxUserId = uid;
            });
            break;
        }
        case ui::Action::RefreshGfnLibrary: {
            std::string err;
            handleAccountAction("gfn_refresh", json::Value::object(), err);
            break;
        }
        case ui::Action::LinkGfnStore: {
            json::Value body = json::Value::object();
            body.set("store", ev.gfnStoreTarget);
            std::string err;
            if (!handleAccountAction("gfn_store_link", body, err) && !err.empty() && g_ui && !shell::caps().console) {
                g_ui->showToast(err == "busy" ? ui::tr(ui::Str::GfnStoreSyncing) : err);
            }
            break;
        }
        case ui::Action::CancelGfnStoreLink: {
            std::string ignoredErr;
            handleAccountAction("gfn_store_cancel", json::Value::object(), ignoredErr);
            break;
        }
        case ui::Action::SyncGfnStore: {
            json::Value body = json::Value::object();
            if (!ev.gfnStoreTarget.empty()) body.set("store", ev.gfnStoreTarget);
            std::string err;
            if (!handleAccountAction("gfn_store_sync", body, err) && !err.empty() && g_ui && !shell::caps().console) {
                g_ui->showToast(err == "busy" ? ui::tr(ui::Str::GfnStoreSyncing) : err);
            }
            break;
        }
        case ui::Action::UnlinkGfnStore: {
            json::Value body = json::Value::object();
            body.set("store", ev.gfnStoreTarget);
            std::string err;
            if (!handleAccountAction("gfn_store_unlink", body, err) && !err.empty() && g_ui && !shell::caps().console) {
                g_ui->showToast(err == "busy" ? ui::tr(ui::Str::GfnStoreSyncing) : err);
            }
            break;
        }
        case ui::Action::CancelSignIn: {
            XC_LOGI("auth: sign-in cancelled from UI");
            g_cancel = true;
            break;
        }
        case ui::Action::None: break;
    }
}

bool Core::frame() {
    crash::setStep("frame.events");
    if (!shell::pumpEvents() || quitAsked_) return false;
    if (haveDisplay) {
        int curPhysW = 0, curPhysH = 0;
        display::physicalSize(curPhysW, curPhysH);
        int curSafeArea = 0;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            curSafeArea = std::clamp(g_settings.safeArea, 0, 2);
        }
        bool layoutDirty = (curPhysW > 0 && curPhysH > 0 && (curPhysW != lastPhysW || curPhysH != lastPhysH)) ||
                           curSafeArea != lastSafeArea;
#if defined(__SWITCH__)
        auto* loftPtr = (g_ui && g_ui->screen() == ui::Screen::Loft) ? g_ui->loftScreen() : nullptr;
        const int wantSwitchDiv = (loftPtr && loftPtr->mode() == xc::loft::LoftScreen::Mode::KartGame) ? 2 : 1;
        if (wantSwitchDiv != lastUiScaleDiv) layoutDirty = true;
#endif
        if (layoutDirty) {
            applyDisplayLayout(curPhysW, curPhysH, curSafeArea);
        }
    }
    if (bool on; shell::fullscreenSwitched(on)) {
        // F11 / Alt+Enter on a desktop: the Display mode setting follows.
        Settings snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            g_settings.desktopFullscreen = on;
            snapshot = g_settings;
        }
        snapshot.save(settingsPath());  // warns itself
        crash::heartbeat();
        g_ui->setFullscreen(on);
    }
    crash::heartbeat();
    crash::setStep("frame.start");
    if (ui::Screen sc = g_ui->screen(); sc != stageScreen) {
        // What the app is doing, for a crash marker (the worker names
        // the stream itself).
        const auto previousScreen = stageScreen;
        stageScreen = sc;
        static const char* const kNames[] = {"splash", "sign-in", "home", "game page", "launching",
                                             "streaming", "error", "settings", "updating", "loft",
                                             "onboarding", "account-center"};
        size_t i = static_cast<size_t>(sc);
        if (sc != ui::Screen::Streaming && sc != ui::Screen::Launching && i < std::size(kNames)) crash::setStage(kNames[i]);
        if (sc == ui::Screen::Error && g_autoplay.title.empty() && automaticReportsEnabled()) {
            auto names = collectPrivateWords();
            std::string uiErr = g_ui->errorMessage();
            for (char& ch : uiErr) {
                if (ch == '\r' || ch == '\n') ch = ' ';
            }
            std::string ctx;
            if (!uiErr.empty()) {
                ctx = "ui-error: " + uiErr + "\n";
            }
            ctx += log::recentLogs();
            report::queueAutomatic("ui-error", kNames[static_cast<size_t>(previousScreen)], ctx,
                                   platform::dataDir() + "/xcloud.log", names);
        }
        postStreamFramePending = previousScreen == ui::Screen::Streaming && sc == ui::Screen::Home;
        if (sc == ui::Screen::Streaming && g_ui) {
            g_ui->releaseLoftCachesForStreaming();
#if defined(XC_TARGET_WEBOS)
            malloc_trim(0);
#endif
        }
#ifdef PSBOX_LOFT_ECONOMY_ORIGIN
        if (sc == ui::Screen::Streaming || previousScreen == ui::Screen::Streaming) {
            nudgeLoftPresencePoll();
        }
#endif
        if (postStreamFramePending) {
            crash::setStage("return to catalog");
            XC_LOGI("post-stream: main loop returned to catalog");
        }
        // After a crash: its report, once the app is up again.
        if (g_lastCrash.found && !g_autoplay.crashTest && (sc == ui::Screen::Home || sc == ui::Screen::Error)) {
            g_lastCrash.found = false;
            openReport("Closed unexpectedly: " + g_lastCrash.kind + " while " + g_lastCrash.stage, true,
                       ui::tr(ui::Str::CrashedLastTime), g_lastCrash.crash);
        }
    }
    if (g_ui && g_autoplay.title.empty()) {
        g_ui->stepActiveUsage(platform::nowMs(), shell::hasFocus(), crash::isSuspended());
    }
    // A Microsoft service refused for the console's clock: said once, even
    // if signing in worked (only some content then fails to load). Only
    // for refusals while the app is in use: those of the sign-in (its
    // error already says it, and the date may be fixed before Retry) are
    // left behind; prices and images ask again on the home screen.
    static bool clockTold = false;
    static unsigned clockSeen = 0;
    if (!clockTold && net::clockRefusals() != clockSeen) {
        clockSeen = net::clockRefusals();
        ui::Screen now = g_ui->screen();
        if (now == ui::Screen::Home || now == ui::Screen::Details || now == ui::Screen::Settings) {
            clockTold = true;
            auto warning = ui::clockWarning(shell::caps().console, true, net::todayText());
#if defined(__ANDROID__)
            g_ui->showToast(warning);
#endif
            platform::notify(warning, "the system clock looks wrong (notification)");
        }
    }
    // After an update: the new version, started in place of this one.
    if (g_restartWanted) shell::restartOrExit();
    // Gyro aiming moves the aim in a game, not the app's menu.
    const ui::Screen curScr = g_ui->screen();
    static ui::Screen s_prevShrinkScreen = ui::Screen::Splash;
    if (curScr != s_prevShrinkScreen) {
#if defined(XC_TARGET_WEBOS) || defined(__SWITCH__) || defined(__ANDROID__)
        constexpr bool kShrinkOnEnter = true;
#else
        const bool kShrinkOnEnter = g_ui->isCompact43();
#endif
        if (g_images && kShrinkOnEnter &&
            (curScr == ui::Screen::Streaming || curScr == ui::Screen::Loft)) {
#if defined(__ANDROID__)
            // During active streaming, cover art is off-screen and cached on disk;
            // shrinking memory budget aggressively cuts Android PSS/Graphics RAM.
            if (curScr == ui::Screen::Streaming) g_images->shrink(16u << 20);
            else g_images->shrink();
#else
            g_images->shrink();
#endif
#if defined(XC_TARGET_WEBOS)
            malloc_trim(0);
#endif
        }
        s_prevShrinkScreen = curScr;
    }
    const bool gyroActive = curScr == ui::Screen::Streaming && (!streamScreen->menuOpen() || streamScreen->gyroLiveTest());
    input::setGyroActive(gyroActive);
    {
        bool needSensors = false;
        if (gyroActive) {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            needSensors = (g_settings.gyroMode != 0);
        }
        input::setSensorsActive(needSensors);
    }
    crash::setStep("frame.input");
    const bool tcgOpen = g_ui->screen() == ui::Screen::Loft && g_ui->isLoftTcgMode();
    int tcgPad = -1;
    if (tcgOpen) {
        for (int i = 0; i < input::kMaxPads; ++i) {
            if (input::padConnected(i) && (tcgPad < 0 || input::padActiveAt(i) > input::padActiveAt(tcgPad)))
                tcgPad = i;
        }
    }
    if (tcgPad < 0 || !input::pollPad(tcgPad, pad)) input::poll(pad);
    autoplayPad(pad);
    input::ControllerState vpad0;
    bool vconn0 = false;
    if (virtualGamepadState(0, vpad0, vconn0) && vconn0) {
        input::applyPadSettings(vpad0);
        input::mergePads(pad, vpad0);
    }
    // USB pads (pad_usb.h): every one drives the menus; in a game, those
    // playing as player 1 join pad 0 (the others: stream_screen.cpp), but
    // the one whose in-game menu is up.
    const bool streaming = g_ui->screen() == ui::Screen::Streaming;
    // Keep retrying an incomplete library while browsing or using the Loft.
    const auto currentScreen = g_ui->screen();
    if (uint64_t due = g_libraryRetryAt.load(); due && platform::nowMs() >= due &&
        (currentScreen == ui::Screen::Home || currentScreen == ui::Screen::Loft)) {
        int none = kNone;
        if (g_command.compare_exchange_strong(none, kReloadLibrary)) {
            g_libraryRetryAt = 0;
            XC_LOGI("library: trying the refresh again");
        }
    }
    const int usbMenuOwner = streaming ? streamScreen->menuUsbOwner() : -1;
    input::ControllerState player1 = pad;
    input::ControllerState usbPad;
    if (input::pollUsbPadsFor(0, usbPad, usbMenuOwner)) input::mergePads(player1, usbPad);
    if (input::pollUsbPad(usbPad)) input::mergePads(pad, usbPad);
    for (const std::string& name : input::takeUsbXrayNotices())
        platform::notify(ui::trf(ui::Str::UsbXrayNotice, name), "usb x-ray: recording " + name);
    for (const input::UsbPadEvent& e : input::takeUsbPadEvents()) {
        if (e.kind == input::UsbPadEvent::Kind::MenuButton) {
            if (streaming) streamScreen->usbMenuButton(e.slot);
            continue;
        }
        const std::string who = std::to_string(e.player + 1) + " (" + e.name + ")";
        const bool gone = e.kind == input::UsbPadEvent::Kind::Disconnected;
        platform::notify(ui::trf(gone ? ui::Str::PadDisconnected : ui::Str::PadConnected, who),
                         "usb controller " + std::to_string(e.player + 1) + (gone ? " disconnected" : " connected"));
        padsCheckedAt = 0;  // the players' row at once
    }
    // USB keyboard: the app's screens (and its menu in a game) as with the
    // controller; in a game otherwise, its keys and the mouse go to the game.
    input::KbmInput kbm = input::kbmPoll();
    bool inGame = g_ui->screen() == ui::Screen::Streaming;
    const bool remoteMenuPressed = input::takeRemoteMenuPressed();
    const bool remoteBackPressed = input::takeRemoteBackPressed();
    {
        // The hints follow the device last used: a key or the mouse
        // switches them to the keyboard's keys, the controller back.
        bool keyPressed = std::any_of(kbm.keys.begin(), kbm.keys.end(), [](const input::KeyEvent& k) { return k.pressed; });
        bool padUsed = pad.btnA || pad.btnB || pad.btnX || pad.btnY || pad.dpadUp || pad.dpadDown || pad.dpadLeft ||
                       pad.dpadRight || pad.btnR3 || pad.btnL3 || pad.triggerL2 > 0.25f || pad.triggerR2 > 0.25f || pad.btnL1 || pad.btnR1 || pad.btnOptions || pad.btnTouchpad ||
                       remoteBackPressed || remoteMenuPressed ||
                       std::abs(pad.leftStickX) > 0.25f || std::abs(pad.leftStickY) > 0.25f ||
                       std::abs(pad.rightStickX) > 0.25f || std::abs(pad.rightStickY) > 0.25f;
        bool keyboard = ui::g_keyboardHints;
#if defined(XC_TARGET_WEBOS)
        // On LG webOS, Magic Remote pointer activity (kbm.moved) acts as the in-game
        // mouse without flipping UI prompts between keyboard/mouse and controller glyphs.
        // Dedicated TV remote Back/Menu pulses also switch prompts back to controller.
        if (remoteBackPressed || remoteMenuPressed) {
            keyboard = false;
        } else if (keyPressed) {
            keyboard = true, keyboardActiveAt = now0();
        }
#else
        if (keyPressed || kbm.moved) keyboard = true, keyboardActiveAt = now0();
#endif
        else if (padUsed) {
            keyboard = false;
            if (g_ui->mouseCursorVisible()) {
                g_ui->setMouseCursor(g_ui->mouseCursorX(), g_ui->mouseCursorY(), false);
            }
        }
#if defined(__SWITCH__)
        if (!keyPressed) keyboard = false;
#endif
        if (keyboard != ui::g_keyboardHints) {
            ui::g_keyboardHints = keyboard;
            g_ui->invalidate();
            streamScreen->redrawMenu();
        }
        // The controller's glyphs: those of the pad driving the menus (the
        // first connected one, which input::poll() reads), kept while none
        // is connected. The PS5's pads are DualSense: always PlayStation.
#if defined(__SWITCH__)
        const ui::GlyphStyle style = ui::GlyphStyle::Switch;
        if (style != ui::g_glyphStyle) {
            ui::g_glyphStyle = style;
            g_ui->invalidate();
            streamScreen->redrawMenu();
        }
#else
        const input::PadKind kind = tcgPad >= 0 ? input::padCaps(tcgPad).kind : input::anyPadCaps().kind;
        const ui::GlyphStyle style = ui::glyphStyleFor(kind);
        if (kind != input::PadKind::None && style != ui::g_glyphStyle) {
            ui::g_glyphStyle = style;
            g_ui->invalidate();
            streamScreen->redrawMenu();
        }
#endif
    }
    // Keys 1-4 (off a game, or with the app's menu open in one): the
    // player the keyboard and mouse play as. 1 native with player 1;
    // 2-4 that player's controller (3 or 4 with two players: just its slot).
    // The keyboard keys' screen waiting for a key: the next key or mouse
    // button pressed is the one chosen (not a move through the screens);
    // keys pressed for it stay out of the screens until let go.
    bool capturing = g_ui->capturingKey();
    if (capturing) {
        for (const auto& k : kbm.keys)
            if (k.pressed) g_ui->captureKey(k.vk), swallowedKeys.push_back(k.vk);
        for (int b = 0; b < 5; ++b)
            if ((kbm.buttons & ~mouseButtonsBefore) & (1 << b)) g_ui->captureKey(static_cast<uint8_t>(input::kMouseLeft + b));
    } else if ((!inGame || streamScreen->menuOpen()) && !shell::caps().systemPointer) {
        static float s_mouseCursorX = 960.0f;
        static float s_mouseCursorY = 540.0f;
        if (kbm.dx != 0 || kbm.dy != 0) {
            s_mouseCursorX = std::clamp(s_mouseCursorX + static_cast<float>(kbm.dx), 0.0f, 1919.0f);
            s_mouseCursorY = std::clamp(s_mouseCursorY + static_cast<float>(kbm.dy), 0.0f, 1079.0f);
            ui::UiEvent mev = g_ui->onMouseMove(s_mouseCursorX, s_mouseCursorY);
            if (mev.action != ui::Action::None) dispatchUiAction(mev);
        }
        uint8_t pressedButtons = kbm.buttons & ~mouseButtonsBefore;
        if (pressedButtons & 1) { // Left click
            ui::UiEvent mev = g_ui->onMouseDown(s_mouseCursorX, s_mouseCursorY, 1);
            if (mev.action != ui::Action::None) dispatchUiAction(mev);
        }
        if (pressedButtons & 2) { // Right click
            ui::UiEvent mev = g_ui->onMouseDown(s_mouseCursorX, s_mouseCursorY, 3);
            if (mev.action != ui::Action::None) dispatchUiAction(mev);
        }
        if (pressedButtons & 4) { // Middle click
            ui::UiEvent mev = g_ui->onMouseDown(s_mouseCursorX, s_mouseCursorY, 2);
            if (mev.action != ui::Action::None) dispatchUiAction(mev);
        }
        uint8_t releasedButtons = ~kbm.buttons & mouseButtonsBefore;
        if (releasedButtons & 1) {
            ui::UiEvent mev = g_ui->onMouseUp(s_mouseCursorX, s_mouseCursorY, 1);
            if (mev.action != ui::Action::None) dispatchUiAction(mev);
        }
        if (kbm.wheel != 0) {
            ui::UiEvent mev = g_ui->onMouseWheel(0.0f, static_cast<float>(kbm.wheel));
            if (mev.action != ui::Action::None) dispatchUiAction(mev);
        }
    }
    mouseButtonsBefore = kbm.buttons;
    std::erase_if(swallowedKeys, [&](uint8_t vk) { return !std::binary_search(kbm.held.begin(), kbm.held.end(), vk); });
    // On a desktop the digits are typed for other things too: Ctrl + 1-4 there.
    static const bool playerKeysNeedCtrl = !shell::caps().console;
    bool ctrlHeld = std::binary_search(kbm.held.begin(), kbm.held.end(), uint8_t{0x11});
    if ((!inGame || streamScreen->menuOpen()) && !capturing && (!playerKeysNeedCtrl || ctrlHeld)) {
        for (const auto& k : kbm.keys) {
            if (!k.pressed || k.vk < '1' || k.vk > '4') continue;
            int player = k.vk - '1';
            Settings snapshot;
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                g_settings.keyboardPlayer = player;
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());
            crash::heartbeat();
            platform::notify(ui::trf(ui::Str::KeyboardPlayer, std::to_string(player + 1)),
                             "keyboard: player " + std::to_string(player + 1));
            padsCheckedAt = 0;  // the players' row at once
        }
    }
    // Home: the Xbox button in a game (as the touchpad swiped up).
    bool homeKey = std::binary_search(kbm.held.begin(), kbm.held.end(), uint8_t{0x24});
    if (inGame && homeKey && !homeKeyBefore && !streamScreen->menuOpen()) g_xboxButtonUntil = now0() + 250;
    homeKeyBefore = homeKey;
    bool appMenuKey = std::binary_search(kbm.held.begin(), kbm.held.end(), input::kVkAppMenu);
    bool appMenuPressed = (appMenuKey && !appMenuKeyBefore) || (inGame && remoteMenuPressed);
    appMenuKeyBefore = appMenuKey;

    bool backKey = std::binary_search(kbm.held.begin(), kbm.held.end(), input::kVkAndroidBack) ||
                   std::any_of(kbm.keys.begin(), kbm.keys.end(), [](const input::KeyEvent& k) {
                       return k.vk == input::kVkAndroidBack && k.pressed;
                   });
    bool backPressed = (backKey && !backKeyBefore) || remoteBackPressed;
    backKeyBefore = backKey;

    if (inGame) {
        if (backPressed) {
            if (!streamScreen->menuOpen()) {
                appMenuPressed = true;
            } else {
                pad.btnB = true;
            }
        }
    } else {
        if ((backPressed || backKey || input::isRemoteBackHeld()) &&
            !(g_ui->isLoftKartMode(true) && input::circleConfirms())) {
            pad.btnB = true;
        }
    }
    if (std::find(swallowedKeys.begin(), swallowedKeys.end(), input::kVkAndroidBack) == swallowedKeys.end()) {
        swallowedKeys.push_back(input::kVkAndroidBack);
    }
    kbm.held.erase(std::remove(kbm.held.begin(), kbm.held.end(), input::kVkAndroidBack), kbm.held.end());
    // The home search's keys focused: a desktop's keyboard types into the
    // query (the shell's text input); what it types (letters, Space, Enter,
    // Backspace...) then doesn't move through the screens, until let go.
    // Arrows, Esc, Tab and Page Up / Down still do. The PS5 has no text
    // input: its keyboard moves through the screens as before.
    const bool modalTyping = g_ui->wantsModalTextInput();
    const bool typing = shell::setTextInput(!inGame && !capturing && (modalTyping || g_ui->wantsTextInput()));
    if (typing) shell::setTextInputArea(100, 150, 800, 60);
    bool modalConfirmedByText = false;
    if (std::string typed = shell::takeTextInput(); !typed.empty()) {
        if (modalTyping) {
            ui::UiEvent modalEv = g_ui->typeModalText(typed);
            if (modalEv.action != ui::Action::None) {
                g_core->dispatchUiAction(modalEv);
            }
            modalConfirmedByText = !g_ui->wantsModalTextInput();
        } else {
            g_ui->typeText(typed);
        }
    }
    static bool modalEnterBefore = false;
    if (modalTyping && g_ui->wantsModalTextInput()) {
        const bool enterDown = std::find(kbm.held.begin(), kbm.held.end(), uint8_t{0x0D}) != kbm.held.end();
        if (enterDown && !modalEnterBefore) {
            ui::UiEvent modalEv = g_ui->typeModalText("\n");
            if (modalEv.action != ui::Action::None) {
                g_core->dispatchUiAction(modalEv);
            }
            modalConfirmedByText = true;
        }
        modalEnterBefore = enterDown;
    } else {
        modalEnterBefore = std::find(kbm.held.begin(), kbm.held.end(), uint8_t{0x0D}) != kbm.held.end();
    }
    if (modalConfirmedByText &&
        std::find(swallowedKeys.begin(), swallowedKeys.end(), uint8_t{0x0D}) == swallowedKeys.end()) {
        swallowedKeys.push_back(uint8_t{0x0D});
    }
    if (typing) {
        static constexpr uint8_t kStillNavigate[] = {0x09, 0x1B, 0x21, 0x22, 0x25, 0x26, 0x27, 0x28};
        for (uint8_t vk : kbm.held)
            if (std::find(std::begin(kStillNavigate), std::end(kStillNavigate), vk) == std::end(kStillNavigate) &&
                std::find(swallowedKeys.begin(), swallowedKeys.end(), vk) == swallowedKeys.end())
                swallowedKeys.push_back(vk);
    }
    bool escPressed = false;
    bool shiftHeld = false;
    const bool loftKart = g_ui->isLoftKartMode();
    // The race uses the physical Cross/A and Circle/B even if they swap in menus.
    const bool kartPhysicalButtons = loftKart && input::circleConfirms() && g_ui->isLoftKartMode(true);
    const bool kartCross = pad.btnB;
    const bool kartCircle = pad.btnA;
    bool kartKeyboardConfirm = false;
    bool kartKeyboardBack = false;
    float wasdStickX = 0.0f, wasdStickY = 0.0f;
    if ((!inGame || streamScreen->menuOpen()) && !capturing) {
        std::vector<uint8_t> navKeys;
        for (uint8_t vk : kbm.held)
            if (std::find(swallowedKeys.begin(), swallowedKeys.end(), vk) == swallowedKeys.end()) navKeys.push_back(vk);
        for (const auto& k : kbm.keys) {
            if (k.pressed &&
                std::find(swallowedKeys.begin(), swallowedKeys.end(), k.vk) == swallowedKeys.end() &&
                std::find(navKeys.begin(), navKeys.end(), k.vk) == navKeys.end()) {
                navKeys.push_back(k.vk);
            }
        }
        if (shell::caps().window && typing && g_ui->screen() != ui::Screen::Loft) {
            if (modalTyping && !modalConfirmedByText) {
                navKeys.erase(std::remove_if(navKeys.begin(), navKeys.end(),
                                             [](uint8_t vk) { return vk != uint8_t{0x1B}; }),
                              navKeys.end());
            } else {
                navKeys.clear();
            }
        } else if (shell::caps().window &&
                   (inGame || (g_ui->screen() != ui::Screen::Home && g_ui->screen() != ui::Screen::Error))) {
            navKeys.erase(std::remove(navKeys.begin(), navKeys.end(), uint8_t{0x2E}), navKeys.end());
        }
        if (g_ui->isLoftInventoryMode()) {
            input::extractWasdStick(navKeys, wasdStickX, wasdStickY);
        }
        const bool escKey = std::find(navKeys.begin(), navKeys.end(), uint8_t{0x1B}) != navKeys.end();
        escPressed = escKey && !escKeyBefore;
        escKeyBefore = escKey;
        shiftHeld = std::any_of(navKeys.begin(), navKeys.end(),
                                [](uint8_t vk) { return vk == 0x10 || vk == 0xA0 || vk == 0xA1; });
        auto space = std::find(navKeys.begin(), navKeys.end(), uint8_t{0x20});
        const bool spaceHeld = space != navKeys.end();
        if (spaceHeld && !spaceHeldBefore) spaceControlsHand = g_ui->isLoftTcgMode(true);
        spaceHeldBefore = spaceHeld;
        if (spaceHeld && spaceControlsHand) {
            navKeys.erase(space);
            pad.btnTouchpad = true;
        }
        input::keyboardToPad(navKeys, pad);
        if (loftKart) {
            const auto keyHeld = [&](uint8_t key) {
                return std::find(navKeys.begin(), navKeys.end(), key) != navKeys.end();
            };
            if (keyHeld('W') || keyHeld(0x26)) pad.triggerR2 = 1.0f;
            if (keyHeld('S') || keyHeld(0x28)) pad.triggerL2 = 1.0f;
            kartKeyboardConfirm = keyHeld(0x0D) || keyHeld(0x20);
            kartKeyboardBack = keyHeld(0x08);
        }
        if (tcgOpen && shiftHeld) pad.btnL3 = true;
    } else {
        escKeyBefore = false;
        spaceHeldBefore = false;
    }
#if defined(XC_TARGET_WEBOS)
    // On webOS, Magic Remote pointer activity sets kbm.mouse so in-game mouse capture
    // works, but should not make the header player slot show a Keyboard icon.
    kbmConnected = kbm.keyboard || g_autoplay.kbHints;
#else
    kbmConnected = kbm.keyboard || kbm.mouse || g_autoplay.kbHints;
#endif
    if (int shown = keyboardIconSlot(); shown != keyboardIconShown) {
        keyboardIconShown = shown;
        padsCheckedAt = 0;  // the players' row at once, as the device in use changes
    }
    if (keyboardActiveAt != kbActiveBefore_) {
        kbActiveBefore_ = keyboardActiveAt;
        padsCheckedAt = 0;  // immediate update on keyboard input
    }
    for (int i = 0; i < input::kMaxPads; ++i) {
        uint64_t pAct = input::padActiveAt(i);
        if (pAct != padActiveBefore_[static_cast<size_t>(i)]) {
            padActiveBefore_[static_cast<size_t>(i)] = pAct;
            padsCheckedAt = 0;  // immediate update on pad input
        }
        uint64_t vAct = virtualGamepadActiveAt(i);
        if (vAct != vpadActiveBefore_[static_cast<size_t>(i)]) {
            vpadActiveBefore_[static_cast<size_t>(i)] = vAct;
            padsCheckedAt = 0;  // immediate update on phone input or player switch
        }
    }
    streamScreen->setKbm(std::move(kbm));
    {
        // The triggers' resistance: in a game and in its Settings tester only.
        float l2, r2;
        input::setTriggerResistanceActive(g_ui->screen() == ui::Screen::Streaming || g_ui->triggerTest(l2, r2));
    }
    uint64_t now = platform::nowMs();
    if (now - lightBarAt >= 50) {  // the light bar: the game in focus, the user's colour or off
        lightBarAt = now;
        int mode;
        ui::Color c;
        if (!g_ui->settingsLightBar(mode, c)) {  // Settings shows a choice at once, before it is saved
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            mode = g_settings.lightBarMode;
            c = g_settings.lightBarColour;
        }
        if (mode == 2) {
            if (lightBarSet) input::resetLightBar(0);
            lightBarSet = false;
        } else if (mode == 1 || g_ui->accentColor(c)) {
            static ui::Color logged = 0;
            if (!g_autoplay.title.empty() && c != logged) XC_LOGI("light bar: #%06X", c & 0xFFFFFF), logged = c;
            input::setLightBar(static_cast<uint8_t>(c), static_cast<uint8_t>(c >> 8), static_cast<uint8_t>(c >> 16));
            lightBarSet = true;
        }
    }
    if (now - padsCheckedAt >= 500) {  // other players signing in or out
        padsCheckedAt = now;
        if (++padChecks % 2 == 0) input::refreshPads();
        // Off the stream nobody reads pads 1..3: poll them for their state.
        if (g_ui->screen() != ui::Screen::Streaming) {
            input::ControllerState ignored;
            for (int i = 1; i < input::kMaxPads; ++i) input::pollPad(i, ignored);
        }
        int kbPlayer = -1;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            kbPlayer = g_settings.keyboardPlayer;
        }
        ui::PadSlots slots;
        for (int i = 0; i < input::kMaxPads; ++i) {
            bool padConn = input::padConnected(i);
            std::string padName = input::padUserName(i);
            // A USB pad playing as this player: connected too, by its name
            // when it is the only pad there.
            const std::string usbName = input::usbPadNameFor(i);
            if (!usbName.empty() && !padConn) padName = usbName;
            const bool usbConn = !usbName.empty();

            bool vpadConn = false;
            input::ControllerState vpadSt{};
            virtualGamepadState(i, vpadSt, vpadConn);

            uint64_t now = platform::nowMs();
            uint64_t padT = std::max(padConn ? input::padActiveAt(i) : 0, input::usbPadActiveAt(i));
            padConn = padConn || usbConn;
            uint64_t kbT = (kbmConnected && i == kbPlayer) ? keyboardActiveAt : 0;
            uint64_t vpadActive = virtualGamepadActiveAt(i);
            uint64_t phoneT = (vpadConn && (now >= vpadActive) && (now - vpadActive < 15000)) ? vpadActive : 0;

            bool vpadValid = vpadConn && (!shell::caps().window || phoneT > 0);
            bool connected = padConn || vpadValid || (kbmConnected && i == kbPlayer);

            ui::PadDevice dev = ui::PadDevice::Gamepad;
            if (phoneT > 0 && phoneT >= padT && phoneT >= kbT) {
                dev = ui::PadDevice::Phone;
            } else if (kbT > 0 && kbT >= padT && kbT >= phoneT) {
                dev = ui::PadDevice::Keyboard;
            } else if (padT > 0) {
                dev = ui::PadDevice::Gamepad;
                // A USB guitar or drum kit, the last used there: its own icon.
                const input::UsbPadKind usbKind = usbConn ? input::usbPadKindFor(i) : input::UsbPadKind::Gamepad;
                if (usbKind == input::UsbPadKind::Guitar || usbKind == input::UsbPadKind::Drums) {
                    if (input::usbPadActiveAt(i) >= (input::padConnected(i) ? input::padActiveAt(i) : 0))
                        dev = usbKind == input::UsbPadKind::Guitar ? ui::PadDevice::Guitar : ui::PadDevice::Drums;
                }
            } else {
                if (padConn) {
                    dev = ui::PadDevice::Gamepad;
                    const input::UsbPadKind usbKind = usbConn && !input::padConnected(i) ? input::usbPadKindFor(i)
                                                                                         : input::UsbPadKind::Gamepad;
                    if (usbKind == input::UsbPadKind::Guitar) dev = ui::PadDevice::Guitar;
                    if (usbKind == input::UsbPadKind::Drums) dev = ui::PadDevice::Drums;
                } else if (kbmConnected && i == kbPlayer) {
                    dev = ui::PadDevice::Keyboard;
                } else if (vpadValid) {
                    dev = ui::PadDevice::Phone;
                }
            }

            slots[static_cast<size_t>(i)].connected = connected;
            slots[static_cast<size_t>(i)].name = std::move(padName);
            slots[static_cast<size_t>(i)].device = dev;
            slots[static_cast<size_t>(i)].keyboard = (dev == ui::PadDevice::Keyboard);
        }
        g_ui->setPads(slots);
        streamScreen->setPads(slots);
        // The pads that came or went may change what the screens offer.
        ui::UiCaps caps = uiCaps();
        g_ui->setCaps(caps);
        streamScreen->setCaps(caps);
    }

    // The in-game menu a USB controller opened: that controller alone moves in it.
    if (usbMenuOwner >= 0) input::pollUsbPadSlot(usbMenuOwner, pad);
    ui::NavInput nav;
    const bool loftInv = g_ui->isLoftInventoryMode();
    nav.up = up.update(pad.dpadUp || (!loftInv && pad.leftStickY < -0.6f), now);
    nav.down = down.update(pad.dpadDown || (!loftInv && pad.leftStickY > 0.6f), now);
    nav.left = left.update(pad.dpadLeft || (!loftInv && pad.leftStickX < -0.6f), now);
    nav.right = right.update(pad.dpadRight || (!loftInv && pad.leftStickX > 0.6f), now);
    nav.upHeld = pad.dpadUp;
    nav.downHeld = pad.dpadDown;
    nav.leftHeld = pad.dpadLeft;
    nav.rightHeld = pad.dpadRight;
    nav.accept = pad.btnA && !prev.btnA;
    nav.acceptHeld = pad.btnA;
    nav.back = (pad.btnB && !prev.btnB) ||
               ((!inGame || streamScreen->menuOpen()) && backPressed) ||
               (!inGame && escPressed);
    if (kartPhysicalButtons) {
        nav.accept = kartCross && !prev.btnB;
        nav.acceptHeld = kartCross || kartKeyboardConfirm;
        nav.back = (kartCircle && !prev.btnA) || (kartKeyboardBack && !prev.btnB) || backPressed;
    }
    nav.esc = escPressed;
    nav.options = pad.btnOptions && !prev.btnOptions;
    nav.l1 = pad.btnL1 && !prev.btnL1;
    nav.l1Held = pad.btnL1;
    nav.r1 = pad.btnR1 && !prev.btnR1;
    nav.r1Held = pad.btnR1;
    nav.driftHeld = shiftHeld;
    nav.square = pad.btnX && !prev.btnX;    // Square (Xbox X)
    nav.squareHeld = pad.btnX;
    nav.triangle = pad.btnY && !prev.btnY;  // Triangle (Xbox Y)
    nav.r3 = pad.btnR3 && !prev.btnR3;
    nav.l3 = pad.btnL3 && !prev.btnL3;
    nav.l2 = pad.triggerL2 > 0.5f && prev.triggerL2 <= 0.5f;
    nav.r2 = pad.triggerR2 > 0.5f && prev.triggerR2 <= 0.5f;
    nav.viewPressed = pad.btnTouchpad && !prev.btnTouchpad;
    nav.touchpad = pad.btnTouchpad;
    nav.stickX = pad.leftStickX;
    nav.stickY = pad.leftStickY;
    if (loftInv) {
        if (std::abs(wasdStickX) > std::abs(nav.stickX)) nav.stickX = wasdStickX;
        if (std::abs(wasdStickY) > std::abs(nav.stickY)) nav.stickY = wasdStickY;
    }
    if (loftKart) {
        if (std::abs(nav.stickX) < 0.05f && (pad.dpadLeft || pad.dpadRight)) {
            nav.stickX = (pad.dpadRight ? 1.f : 0.f) - (pad.dpadLeft ? 1.f : 0.f);
        }
    } else if (std::abs(nav.stickX) < 0.05f && std::abs(nav.stickY) < 0.05f &&
               (pad.dpadLeft || pad.dpadRight || pad.dpadUp || pad.dpadDown) &&
               g_ui->isLoftExploreMode()) {
        nav.stickX = (pad.dpadRight ? 1.f : 0.f) - (pad.dpadLeft ? 1.f : 0.f);
        nav.stickY = (pad.dpadDown ? 1.f : 0.f) - (pad.dpadUp ? 1.f : 0.f);
    }
    nav.dpadLeft = dpadLeft.update(pad.dpadLeft, now);
    nav.dpadRight = dpadRight.update(pad.dpadRight, now);
    nav.rawLX = pad.rawLeftX, nav.rawLY = pad.rawLeftY, nav.rawRX = pad.rawRightX, nav.rawRY = pad.rawRightY;
    nav.l2Analog = pad.triggerL2, nav.r2Analog = pad.triggerR2;
    nav.padPressed = input::padButtons(pad) & ~input::padButtons(prev);  // the pad as it is: never through the game's map
    // Smooth scrolling. The right stick: a speed that follows how far it
    // is pushed (up to ~12 rows / 16 cards a second). The touchpad,
    // touched (not pressed): the list follows the finger (its height ~6
    // rows, its width ~8 cards; the finger up scrolls up), then glides on
    // and slows down after release, like two fingers on a laptop's.
    {
        float dt = scroll.lastMs ? std::min(0.1f, (now - scroll.lastMs) / 1000.0f) : 0.0f;
        scroll.lastMs = now;
        auto speed = [](float v, float top) {
            float m = (std::abs(v) - 0.15f) / 0.85f;
            return m <= 0 ? 0.0f : (v < 0 ? -1.0f : 1.0f) * top * m * m;
        };
        scroll.rows += speed(pad.rightStickY, 12) * dt;
        scroll.cards += speed(pad.rightStickX, 16) * dt;
        constexpr float kRowsPerPad = 6, kCardsPerPad = 8;
        bool touch = pad.touching && !pad.btnTouchpad && g_ui->screen() == ui::Screen::Home;
        if (touch && scroll.touching) {
            float dr = (pad.touchY - scroll.y) * kRowsPerPad, dc = (pad.touchX - scroll.x) * kCardsPerPad;
            scroll.rows += dr;
            scroll.cards += dc;
            if (dt > 0) {  // the finger's speed, smoothed
                scroll.vRows = 0.6f * scroll.vRows + 0.4f * dr / dt;
                scroll.vCards = 0.6f * scroll.vCards + 0.4f * dc / dt;
            }
        } else if (!touch && dt > 0) {  // the glide, slowing down
            scroll.rows += scroll.vRows * dt;
            scroll.cards += scroll.vCards * dt;
            float decay = std::exp(-4.0f * dt);
            scroll.vRows *= decay;
            scroll.vCards *= decay;
            if (std::abs(scroll.vRows) < 0.8f) scroll.vRows = 0;
            if (std::abs(scroll.vCards) < 0.8f) scroll.vCards = 0;
        }
        if (touch && !scroll.touching) scroll.vRows = scroll.vCards = 0;  // a new touch stops a glide
        scroll.touching = touch;
        scroll.x = pad.touchX, scroll.y = pad.touchY;
        if (g_ui->screen() != ui::Screen::Home) scroll.rows = scroll.cards = scroll.vRows = scroll.vCards = 0;
        nav.scrollRows = static_cast<int>(scroll.rows);
        nav.scrollCards = static_cast<int>(scroll.cards);
        scroll.rows -= static_cast<float>(nav.scrollRows);
        scroll.cards -= static_cast<float>(nav.scrollCards);
    }
    nav.nowMs = now;
    bool menuCombo = (pad.btnOptions && pad.btnTouchpad && !(prev.btnOptions && prev.btnTouchpad)) ||
                     (inGame && appMenuPressed);
    prev = pad;
    autoplayNav(nav, menuCombo, now);
    if (g_ui->screen() == ui::Screen::Streaming) {
        if (secondaryFrameActive) {
            platform::clearSecondaryFrame();
            secondaryFrameActive = false;
        }
        crash::setStep("stream.update");
        streamScreen->update(player1, nav, menuCombo);
        crash::setStep("stream.idleWait");
#if defined(__ANDROID__)
        // 250 Hz input polling cadence (matching PS5/Desktop): idleWait sleeps on g_mailboxCv
        // so video frames wake immediately while controller/touch inputs avoid up to 16 ms stall.
        display::idleWait(4);
#else
        display::idleWait(4);  // ~250 Hz input (the PS5 sleeps 4 ms; matching DualSense native 250 Hz rate)
#endif
        crash::setStep("stream.pump");
        display::pump();       // the desktop shows the newest video frame here
        crash::setStep("frame.done");
        return true;
    }
    streamScreen->idle();

    if (g_ui->screen() == ui::Screen::Splash) {
        // Discard controller navigation input while the loading/splash screen is active,
        // except Back/Esc during a cancellable sign-in splash.
        const bool allowCancel = g_ui->canCancelSignInSplash();
        const bool back = allowCancel && nav.back;
        const bool esc = allowCancel && nav.esc;
        nav = ui::NavInput{};
        nav.back = back;
        nav.esc = esc;
    }

    const bool dsAttached = platform::isSecondaryDisplayAttached();
    g_ui->setDualScreen(dsAttached);
    if (dsAttached) {
        platform::SecondaryTouchEvent stev{};
        while (platform::popSecondaryTouch(stev)) {
            shell::TouchEvent tev{};
            if (stev.kind == platform::SecondaryTouchEvent::Kind::Down) tev.kind = shell::TouchEvent::Kind::Down;
            else if (stev.kind == platform::SecondaryTouchEvent::Kind::Move) tev.kind = shell::TouchEvent::Kind::Motion;
            else tev.kind = shell::TouchEvent::Kind::Up;
            tev.fingerId = 1;
            tev.x = stev.nx * 1280.0f;
            tev.y = stev.ny * 960.0f;
            ui::UiEvent sev = g_ui->onSecondaryTouch(tev);
            if (sev.action != ui::Action::None) dispatchUiAction(sev);
        }
    }

    crash::setStep("frame.handle");
    ui::UiEvent ev = g_ui->handle(nav);
    int strength, hz, resistance, profile = 0;
    bool pulses;
    if (g_ui->settingsTriggerFeel(strength, hz, resistance, pulses, profile)) {
        // Settings: the triggers' feel as chosen there, at once; their
        // tester makes them vibrate as far as they are pressed.
        input::setTriggerFeel(strength, hz, resistance, pulses, profile);
        float l2, r2;
        static bool testing = false;
        input::setTriggerLogging(g_ui->triggerTest(l2, r2));
        if (g_ui->triggerTest(l2, r2)) {
            input::setTriggerRumble(static_cast<uint8_t>(std::lround(l2 * 255)), static_cast<uint8_t>(std::lround(r2 * 255)), 500);
            testing = true;
        } else if (testing) {
            input::setTriggerRumble(0, 0, 0);
            testing = false;
        }
    }
    if (bool circle = g_ui->circleConfirms(); circle != input::circleConfirms()) {
        // The confirm button just changed in Settings: the pad follows at
        // once, and a button still held from choosing it isn't a new press.
        input::setCircleConfirms(circle);
        std::swap(prev.btnA, prev.btnB);
        XC_LOGI("confirm button: %s", circle ? "circle" : "cross");
    }
    crash::setStep("frame.dispatch");
    dispatchUiAction(ev);
    autoplayScreens(*canvas, now);

    bool drawMenu = haveDisplay;
#ifdef __APPLE__
    // The launch screen can outlive the first VideoToolbox frames. Let video own
    // the display during that transition, but draw the catalog immediately on exit.
    if (g_ui->screen() == ui::Screen::Launching) {
        const uint64_t lastVideoMs = app::g_lastVideoPresentMs.load(std::memory_order_relaxed);
        if (lastVideoMs && (now < lastVideoMs || now - lastVideoMs < 150)) drawMenu = false;
    }
#endif
    static uint64_t lastUiPresentUs = 0;
#if defined(__SWITCH__)
    const uint64_t kMinUiFrameUs = platform::isHandheld() ? 33333ull : 16667ull;  // 30 FPS handheld, 60 FPS docked
#else
    constexpr uint64_t kMinUiFrameUs = 16667ull;  // 60 FPS cap across all platforms
#endif
    if (drawMenu && g_ui->needsRedraw(now)) {
        const uint64_t nowUs = platform::nowUs();
        if (lastUiPresentUs != 0 && nowUs >= lastUiPresentUs && (nowUs - lastUiPresentUs) < kMinUiFrameUs) {
            const uint64_t remUs = kMinUiFrameUs - (nowUs - lastUiPresentUs);
            if (remUs > 2000ull) {
                platform::sleepMs(static_cast<uint32_t>((remUs - 1000ull) / 1000ull));
            } else {
                platform::sleepMs(1);
            }
            now = platform::nowMs();
        }
        lastUiPresentUs = platform::nowUs();
        uint64_t t0 = platform::nowMs();
#if defined(XC_TARGET_WEBOS) || defined(__SWITCH__)
        const uint64_t perfRenderStartUs = platform::nowUs();
#endif
        if (postStreamFramePending) crash::setStage("catalog render");
        crash::setStep("ui.render");
        g_ui->render(*canvas, now);
        uint64_t t1 = platform::nowMs();
#if defined(XC_TARGET_WEBOS) || defined(__SWITCH__)
        const uint64_t perfRenderEndUs = platform::nowUs();
        uint64_t perfUploadUs = 0;
#endif
        static int logged = 0;
        if (logged < 5 && g_ui->screen() == ui::Screen::Home) {
            ++logged;
            XC_LOGI("ui render %llu ms", static_cast<unsigned long long>(t1 - t0));
        }
        if (postStreamFramePending) crash::setStage("catalog present");
        crash::setStep("display.lock");
        std::lock_guard<std::recursive_mutex> lock(display::frameMutex());
        if (g_ui->screen() != ui::Screen::Streaming) {
            const bool fullFrame = g_ui->isFullFrameMinigame();
            display::setUiFullFrame(fullFrame);
            crash::setStep("display.drawRgba");
            const int bw = canvas->bufferWidth();
            const int bh = canvas->bufferHeight();
#if defined(XC_TARGET_WEBOS) || defined(__SWITCH__)
            const uint64_t perfUpStartUs = platform::nowUs();
#endif
            if (compact43 && !fullFrame && bw == 960 && bh == 540) {
                // Upload only the visible centered 4:3 slice (720x540) instead of 960x540 (-25% DMA/GPU work)
                constexpr int kCropW = 720;
                constexpr int kCropX = 120;
                if (uiCropBuf.size() != static_cast<size_t>(kCropW) * bh) {
                    uiCropBuf.resize(static_cast<size_t>(kCropW) * bh);
                }
                const uint32_t* src = canvas->data();
                uint32_t* dst = uiCropBuf.data();
                for (int y = 0; y < bh; ++y) {
                    std::memcpy(dst + static_cast<size_t>(y) * kCropW,
                                src + static_cast<size_t>(y) * bw + kCropX,
                                static_cast<size_t>(kCropW) * sizeof(uint32_t));
                }
                display::drawRgba(uiCropBuf.data(), kCropW, bh);
            } else {
                display::drawRgba(canvas->data(), bw, bh);
            }
            crash::setStep("display.present");
            display::present();  // paced by the next draw waiting for a free buffer
#if defined(XC_TARGET_WEBOS) || defined(__SWITCH__)
            perfUploadUs = platform::nowUs() - perfUpStartUs;
#endif
        }
#if defined(XC_TARGET_WEBOS) || defined(__SWITCH__)
        static uint64_t s_winStartMs = 0;
        static uint32_t s_frames = 0;
        static uint64_t s_sumRenderUs = 0;
        static uint64_t s_sumUploadUs = 0;
        static const char* s_lastMode = nullptr;
        auto logLoftPerf = [&](const char* modeName, uint64_t elapsedMs) {
            const double elapsedSec = std::max(0.1, static_cast<double>(elapsedMs) / 1000.0);
#if defined(__SWITCH__)
            XC_LOGI("switch loft perf: mode=%s canvas=%dx%d docked=%d fps=%.1f render=%.1fms upload=%.1fms (n=%u)",
                    modeName, canvas->bufferWidth(), canvas->bufferHeight(),
                    platform::isHandheld() ? 0 : 1,
                    static_cast<double>(s_frames) / elapsedSec,
                    (static_cast<double>(s_sumRenderUs) / static_cast<double>(s_frames)) / 1000.0,
                    (static_cast<double>(s_sumUploadUs) / static_cast<double>(s_frames)) / 1000.0,
                    s_frames);
#else
            XC_LOGI("webos loft perf: mode=%s canvas=%dx%d fps=%.1f render=%.1fms upload=%.1fms (n=%u)",
                    modeName, canvas->bufferWidth(), canvas->bufferHeight(),
                    static_cast<double>(s_frames) / elapsedSec,
                    (static_cast<double>(s_sumRenderUs) / static_cast<double>(s_frames)) / 1000.0,
                    (static_cast<double>(s_sumUploadUs) / static_cast<double>(s_frames)) / 1000.0,
                    s_frames);
#endif
        };
        if (g_ui->screen() == ui::Screen::Loft) {
            const char* curMode = g_ui->loftDebugModeName();
            if (s_lastMode && curMode && std::strcmp(s_lastMode, curMode) != 0) {
                if (s_frames > 0 && now > s_winStartMs) {
                    logLoftPerf(s_lastMode, now - s_winStartMs);
                }
                s_winStartMs = now;
                s_frames = 0;
                s_sumRenderUs = 0;
                s_sumUploadUs = 0;
            }
            s_lastMode = curMode;
            if (s_winStartMs == 0) s_winStartMs = now;
            ++s_frames;
            s_sumRenderUs += (perfRenderEndUs - perfRenderStartUs);
            s_sumUploadUs += perfUploadUs;
            if (now >= s_winStartMs + 5000ull && s_frames > 0) {
                logLoftPerf(curMode ? curMode : "?", now - s_winStartMs);
                s_winStartMs = now;
                s_frames = 0;
                s_sumRenderUs = 0;
                s_sumUploadUs = 0;
            }
        } else {
            s_winStartMs = 0;
            s_frames = 0;
            s_sumRenderUs = 0;
            s_sumUploadUs = 0;
            s_lastMode = nullptr;
        }
#endif
    } else {
        crash::setStep("idle.sleep");
        // Deadline-aware sleep: wake cleanly near the next frame boundary when a
        // frame budget is still in flight; when truly idle, sleep a full 16 ms
        // (50 ms unfocused) instead of spinning at 1 ms.
        uint32_t sleepMsVal = shell::hasFocus() ? 16u : 50u;
        const uint64_t targetIntervalUs = std::min<uint64_t>(
            kMinUiFrameUs, static_cast<uint64_t>(std::max<uint32_t>(1u, g_ui->targetFrameIntervalMs())) * 1000ull);
        if (lastUiPresentUs != 0) {
            const uint64_t nowUs = platform::nowUs();
            const uint64_t elapsedUs = (nowUs >= lastUiPresentUs) ? (nowUs - lastUiPresentUs) : 0ull;
            if (elapsedUs < targetIntervalUs) {
                if (elapsedUs + 2000ull < targetIntervalUs) {
                    const uint64_t remMs = (targetIntervalUs - elapsedUs - 1000ull) / 1000ull;
                    sleepMsVal = static_cast<uint32_t>(std::clamp<uint64_t>(remMs, 1ull, 16ull));
                } else {
                    sleepMsVal = 1u;
                }
            }
        }
        platform::sleepMs(sleepMsVal);
    }
    if (dsAttached && g_ui->wantsSecondaryScreen()) {
        if (g_ui->needsSecondaryRedraw(now)) {
            if (!secondaryCanvas) {
                secondaryCanvas = std::make_unique<ui::Canvas>(1280, 960, ui::rgba(11, 16, 27, 255), 2);
            }
            g_ui->renderSecondary(*secondaryCanvas, now);
            platform::publishSecondaryFrame(secondaryCanvas->data(), secondaryCanvas->bufferWidth(),
                                            secondaryCanvas->bufferHeight());
            secondaryFrameActive = true;
        }
    } else if (secondaryFrameActive) {
        platform::clearSecondaryFrame();
        secondaryFrameActive = false;
    }

    crash::setStep("display.pump");
    display::pump();  // the desktop shows the menu here (paced by its vsync); nothing on the PS5
    crash::setStep("frame.done");
    if (postStreamFramePending) {
        postStreamFramePending = false;
        XC_LOGI("post-stream: first catalog frame completed");
        crash::setStage("home");
    }
    return true;
}

bool coreFrame() {
    crash::setStep("loft.rtc");
    tickLoftRtc();
    crash::setStep("loft.guest");
    if (drawLoftRtcGuest(g_core->fonts)) { display::pump(); return true; }
#ifdef PSBOX_LOFT_ECONOMY_ORIGIN
    crash::setStep("loft.presence");
    pollLoftPresence();
#endif
    const bool keepRunning = g_core->frame();
    crash::setStep("loft.audioScene");
    const auto scene = keepRunning && g_ui ? g_ui->loftAudioScene() : media::LoftAudioScene{};
    crash::setStep("loft.music");
    media::updateLoftMusic(scene);
    return keepRunning;
}

void onEnteredBackground() {
    XC_LOGI("lifecycle: onEnteredBackground");
    input::setSensorsActive(false);
    media::setLoftMusicBackgrounded(true);
    if (g_ui) g_ui->flushActiveUsage();
#ifdef PSBOX_LOFT_ECONOMY_ORIGIN
    pauseLoftPresence();
#endif
    {
        Settings snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            snapshot = g_settings;
        }
        snapshot.save(settingsPath());
    }
    {
        std::lock_guard<std::mutex> pLock(g_playerMutex);
        if (g_player && g_player->running()) {
            g_player->setMicMuted(true);
        }
    }
}

void onEnteredForeground() {
    XC_LOGI("lifecycle: onEnteredForeground");
    media::setLoftMusicBackgrounded(false);
    if (g_ui) g_ui->resetActiveUsageAnchor();
    bool micEnabled = false;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        micEnabled = g_settings.micEnabled;
    }
    {
        std::lock_guard<std::mutex> pLock(g_playerMutex);
        if (g_player && g_player->running()) {
            g_player->setMicMuted(!micEnabled);
            g_player->requestKeyframe();
        }
    }
}

void onSystemPressure(bool terminating) {
    XC_LOGI("lifecycle: onSystemPressure (terminating=%d)", terminating);
    if (g_ui) g_ui->flushActiveUsage();
#ifdef PSBOX_LOFT_ECONOMY_ORIGIN
    if (terminating) stopLoftPresence();
    else pauseLoftPresence();
#endif
    {
        Settings snapshot;
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            snapshot = g_settings;
        }
        snapshot.save(settingsPath());
    }
    if (terminating) {
        g_cancel = true;
        g_gfnLinkCancel.store(true);
    } else if (g_images) {
        g_images->shrink();
    }
}

void coreShutdown() {
    // Not on the PS5, whose loop never ends. Before the backends close, the
    // threads that use them stop: the worker leaves its loop (a stream
    // stopped and its xCloud session closed, so the account's slot is free;
    // the library's loading ended), then the price loop. Each wait is
    // bounded (a request may hang on the network); the caller leaves with
    // _exit() afterwards, so no static destructor races a thread still
    // running.
    crash::setSuspended(true);
    XC_LOGI("=== PSBox Cloud Gaming closing ===");
    media::stopLoftMusic();
    if (g_ui) g_ui->flushActiveUsage();
#ifdef PSBOX_LOFT_ECONOMY_ORIGIN
    stopLoftPresence();
#endif
    stopWebServer();
    const uint64_t start = platform::nowMs();
    requestQuit();
    trophy::stopTrophyThread(3000);
    bool workerDone = waitForWorker(5000);
    uint64_t spent = platform::nowMs() - start;
    bool pricesDone = stopPriceLoop(spent < 5000 ? static_cast<uint32_t>(5000 - spent) : 200);
    if (!workerDone || !pricesDone)
        XC_LOGW("closing: %s%s%s still busy, left to the exit", workerDone ? "" : "the worker",
                !workerDone && !pricesDone ? " and " : "", pricesDone ? "" : "the price loop");
    g_ui.reset();
    if (g_images) {
        g_images->stop();
        g_images.reset();
    }
    shell::beforeShutdown();
    input::shutdown();
    display::shutdown();
    platform::shutdown();
    XC_LOGI("closed in %llu ms", static_cast<unsigned long long>(platform::nowMs() - start));
    log::setFile(nullptr);  // the log closed (every line was already flushed)
}

int runApp() {
    if (!coreStartup()) return 1;
    while (coreFrame()) {
    }
    coreShutdown();
    return 0;
}

}  // namespace xc::app
