// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The streaming screen on the main thread; see stream_screen.h.
#include "app/loft_rtc.h"
#include <cstddef>
#include <cstdint>
#include "app/stream_screen.h"

#include "app/app_state.h"
#include "app/autoplay.h"
#include "app/settings_manager.h"
#include "app/shell.h"
#include "app/stream_player.h"
#include "app/web_server.h"
#include "display/display.h"
#include "input/gyro.h"
#include "input/input_ext.h"
#include "input/kbm.h"
#include "input/keyboard_nav.h"
#include "input/pad_usb.h"
#include "media/audio_out.h"
#include "media/audio_queue.h"
#include "platform/platform.h"
#include "platform/toasts.h"
#include "ui/strings.h"
#include "ui/toast_view.h"
#include "util/log.h"

#include <algorithm>
#include <cmath>

#ifdef __APPLE__
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#include "media/interp_hooks.h"
#include <cstdlib>
#define XC_FRAME_INTERP_BUILT 1
#endif
#endif

namespace xc::app {
std::string stageGameName();  // worker_stream.cpp: the game being played
namespace {

// How much CAS each sharpness level mixes in (display::setSharpness).
constexpr int kSharpAmount[] = {0, 96, 176, 256};

// The game menu's upscaling: 0 FSR, 1 Anime4K, 2 FSR + clean-up, 3 Anime4K +
// clean-up (Anime4K Restore before the upscale).
void applyUpscaler(int mode) {
    display::setUpscaler(mode & 1);
    display::setRestore(mode >= 2);
}

// The console keyboard answering a game's text field (main thread): the
// request it answers, and the stream that asked.
std::string g_keyboardFor;
const app::StreamPlayer* g_keyboardPlayer = nullptr;

platform::KeyboardKind keyboardKind(int inputScope) {
    switch (inputScope) {
    case 1: return platform::KeyboardKind::Url;
    case 5: return platform::KeyboardKind::Email;
    case 29:
    case 32: return platform::KeyboardKind::Number;
    case 31: return platform::KeyboardKind::Password;
    default: return platform::KeyboardKind::Text;
    }
}

// Opens the keyboard for the game's next text request and sends back what
// was typed. `player` null: the stream is gone, a keyboard still up is
// closed by the player and its text dropped.
void updateTextInput(app::StreamPlayer* player) {
    if (!g_keyboardFor.empty()) {
        std::string text;
        platform::KeyboardStatus st = platform::pollSystemKeyboard(text);
        if (st == platform::KeyboardStatus::Open) return;
        if (player && player == g_keyboardPlayer)
            player->answerTextInput(g_keyboardFor, st == platform::KeyboardStatus::Accepted, text);
        g_keyboardFor.clear();
        g_keyboardPlayer = nullptr;
        return;
    }
    stream::TextInputRequest req;
    if (!player || !player->takeTextInput(req)) return;
    std::string title = req.title.empty() ? req.description : req.title;
    size_t max = req.maxLength > 0 ? static_cast<size_t>(req.maxLength) : 256;
    if (platform::openSystemKeyboard(title, req.defaultText, max, keyboardKind(req.inputScope))) {
        g_keyboardFor = req.id;
        g_keyboardPlayer = player;
    } else {
        player->answerTextInput(req.id, false, std::string());
    }
}

}  // namespace

StreamScreen::StreamScreen(const ui::Fonts& fonts)
    : fonts_(fonts), menu_(fonts), streamKeyboard_(fonts), touchOverlay_(fonts),
      touchCanvas_(platform::hasTouchscreen() ? static_cast<int>(display::kWidth) : 0,
                   platform::hasTouchscreen() ? static_cast<int>(display::kHeight) : 0) {
    if (touchCanvas_.width() > 0 && touchCanvas_.height() > 0) {
        touchCanvas_.clearTransparent();
    }
    if (platform::hasTouchscreen()) {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        touchOverlay_.setSettings(g_settings);
    } else {
        touchOverlay_.setVisible(false);
    }
}

void StreamScreen::setPads(const ui::PadSlots& slots) {
    menu_.setPads(slots);
    if (menu_.isOpen()) overlaySeq_ = 0;
}

void StreamScreen::setCaps(const ui::UiCaps& caps) {
    if (caps == menu_.capabilities()) return;
    menu_.setCapabilities(caps);
    if (menu_.isOpen()) overlaySeq_ = 0;
}

void StreamScreen::setMouseCaptured_(bool captured) {
    if (captured == mouseCaptured_) return;
    mouseCaptured_ = captured;
    input::kbmSetCaptured(captured);
}

void StreamScreen::applyDeband_() { display::setDeband(deband_ == 3 ? autoDeband_.level() : deband_); }

void StreamScreen::syncFromSettings() {
    if (!wasStreaming_) return;
    ui::GameTile tile;
    {
        std::lock_guard<std::mutex> argLock(g_argMutex);
        tile = g_playTile;
    }
    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
    bool hasCustom = false;
    GameProfile prof = g_settings.profileForGame(tile.productId, tile.titleId, &hasCustom);
    hasCustomProfile_ = hasCustom;
    touchpadMouse_ = prof.touchpadMouse;

    streamResolution_ = prof.resolution;
    showStats_ = g_settings.streamStats && g_autoplay.abImageSec <= 0;  // abimage measures with nothing over the picture
    menu_.setStatsOn(showStats_);
    menu_.setStatsMask(g_settings.statsMask);
    sharpness_ = g_autoplay.sharpness >= 0 ? g_autoplay.sharpness : prof.sharpness;
    display::setSharpness(kSharpAmount[std::clamp(sharpness_, 0, 3)]);
    deband_ = g_autoplay.deband >= 0 ? g_autoplay.deband : prof.deband;
    applyDeband_();
    upscaler_ = g_autoplay.upscaler >= 0 ? g_autoplay.upscaler : prof.upscaler;
    if (g_autoplay.restore) upscaler_ = (upscaler_ & 1) | 2;
    applyUpscaler(upscaler_);

    triggerStrength_ = prof.triggerStrength;
    triggerHz_ = prof.triggerHz;
    triggerResistance_ = prof.triggerResistance;
    triggerPulses_ = prof.triggerPulses;
    triggerProfile_ = prof.triggerProfile;
    deadzone_ = prof.deadzoneLeft;
    deadzoneRight_ = prof.deadzoneRight;
    audioHaptics_ = prof.audioHaptics;
    circleConfirms_ = prof.circleConfirms;
    keyMap_ = prof.keyMap;
    padMap_ = prof.padMap;
    touchpadShortcuts_ = prof.touchpadShortcuts;
    gyroMode_ = prof.gyroMode;
    gyroLevel_ = prof.gyroLevel;
    input::setGyro(gyroMode_, gyroLevel_);
    input::setGyroCalibration(prof.gyroBias, prof.gyroYawScale / 100.0f, prof.gyroPitchScale / 100.0f);
    input::setGyroResponse({prof.gyroCurveStart / 100.0f, prof.gyroCurveExp / 10.0f, prof.gyroInvertX, prof.gyroInvertY});
    input::setDeadzone(deadzone_ / 100.0f, deadzoneRight_ / 100.0f);
    input::setTriggerFeel(triggerStrength_, triggerHz_, triggerResistance_, triggerPulses_, triggerProfile_);
    media::setAudioHapticsLevel(audioHaptics_);
    input::setCircleConfirms(prof.circleConfirms);
    streamKeyboard_.setCircleConfirms(prof.circleConfirms);
    streamKeyboard_.setTargetLayout(
        isGfnStream_ ? ui::StreamKeyboard::targetLayoutForLanguage(ui::language())
                     : ui::StreamKeyboard::TargetLayout::UsQwerty);
    input::setVibrationEnabled(prof.vibrationEnabled);
    touchOverlay_.setOpacity(prof.touchOpacity / 100.0f);
    if (g_ui) g_ui->setCircleConfirms(prof.circleConfirms);

    media::audioSetRoute(static_cast<media::AudioRoute>(g_settings.audioRoute));
    media::audioSetVoiceRouting(g_settings.voiceRouting);
    media::setPadSpeakerVolume(g_settings.padSpeakerVolume);
    media::setVoiceVolume(g_settings.voiceVolume);
    if (g_player) {
        media::audioSetVolume(g_settings.gameVolume / 100.0f);
        g_player->setMicGain(g_settings.micGainFactor());
        int fpsLim = hasCustom ? prof.fpsLimit : g_settings.fpsLimit;
        g_player->setFpsLimit(fpsLim);
        int cap = g_autoplay.bitrateMbps > 0 ? g_autoplay.bitrateMbps : g_settings.maxBitrateMbps;
        g_player->setMaxBitrate(cap);
#ifdef XC_FRAME_INTERP_BUILT
        media::g_interpWanted = g_settings.frameInterpolation || std::getenv("XC_FRAME_INTERP") != nullptr;
#endif
        bool want120 = (hasCustom ? prof.highRefresh : g_settings.highRefresh) && !g_autoplay.hz60;
        highRefresh_ = want120 && display::setHighRefresh(true);
        if (!highRefresh_) {
            display::setHighRefresh(false);
        }
        g_player->setHighRefreshOutput(highRefresh_);
    }

    menu_.setProfileValues(streamResolution_, sharpness_, deband_, upscaler_,
                           triggerStrength_, deadzone_, circleConfirms_, hasCustomProfile_);
    menu_.setGameKey(gameKey_);
    menu_.setDeadzones(deadzone_, deadzoneRight_);
    menu_.setTriggerConfig(triggerStrength_, triggerHz_, triggerResistance_, triggerPulses_, triggerProfile_);
    menu_.setAudioHaptics(audioHaptics_);
    menu_.setGyro(gyroMode_, gyroLevel_);
    menu_.setGyroYawScale(prof.gyroYawScale);
    menu_.setGyroPitchScale(prof.gyroPitchScale);
    menu_.setGyroBias(prof.gyroBias);
    menu_.setTouchpadShortcuts(touchpadShortcuts_);
    menu_.setPadSpeakerVolume(g_settings.padSpeakerVolume);
    menu_.setTouchOverlayEnabled(g_settings.touchOverlayMode != 2);
    menu_.setTouchInvertSticks(g_settings.touchInvertSticks);
    if (g_player) {
        g_player->setMicMuted(!g_settings.micEnabled);
        menu_.setMicMuted(!g_player->micEnabled() || !g_settings.micEnabled || g_player->isMicHardwareMuted());
    }
    if (platform::hasTouchscreen()) {
        touchOverlay_.setSettings(g_settings);
    } else {
        touchOverlay_.setVisible(false);
    }
    overlaySeq_ = 0;
}

void StreamScreen::executeTouchpadAction_(input::TouchpadAction act, const char* triggerName) {
    switch (act) {
    case input::TouchpadAction::None:
        break;
    case input::TouchpadAction::GameMenu:
        swipeMenu_ = true;
        XC_LOGI("touchpad %s: game menu", triggerName);
        break;
    case input::TouchpadAction::XboxButton:
        if (!menu_.isOpen()) {
            g_xboxButtonUntil = platform::nowMs() + 250;
            XC_LOGI("touchpad %s: Xbox button", triggerName);
        }
        break;
    case input::TouchpadAction::ToggleStats:
        showStats_ = !showStats_;
        menu_.setStatsOn(showStats_);
        {
            Settings snapshot;
            {
                std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                g_settings.streamStats = showStats_;
                refreshSettingsUiLocked();
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());
        }
        overlaySeq_ = 0;
        platform::notify(ui::tr(showStats_ ? ui::Str::TelemetryOnToast : ui::Str::TelemetryOffToast),
                         showStats_ ? "stats on" : "stats off");
        XC_LOGI("touchpad %s: toggle stats -> %d", triggerName, showStats_ ? 1 : 0);
        break;
    case input::TouchpadAction::ToggleMicMute:
        if (g_player) {
            bool muted = !g_player->micMuted();
            g_player->setMicMuted(muted);
            menu_.setMicMuted(muted || g_player->isMicHardwareMuted());
            overlaySeq_ = 0;
            platform::notify(ui::tr(muted ? ui::Str::MicMutedToast : ui::Str::MicUnmutedToast),
                             muted ? "mic muted" : "mic unmuted");
            XC_LOGI("touchpad %s: toggle mic mute -> %d", triggerName, muted ? 1 : 0);
        }
        break;
    case input::TouchpadAction::CycleGyro:
        gyroMode_ = (gyroMode_ + 1) % 5;
        input::setGyro(gyroMode_, gyroLevel_);
        menu_.setGyro(gyroMode_, gyroLevel_);
        {
            Settings snapshot;
            {
                std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                if (hasCustomProfile_) g_settings.perGame[gameKey_].gyroMode = gyroMode_;
                else g_settings.gyroMode = gyroMode_;
                refreshSettingsUiLocked();
                if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());
        }
        overlaySeq_ = 0;
        {
            const char* gyroName = gyroMode_ == 1 ? ui::tr(ui::Str::GyroAlways)
                                 : gyroMode_ == 2 ? ui::tr(ui::Str::GyroAiming)
                                 : gyroMode_ == 3 ? ui::tr(ui::Str::GyroSteering)
                                 : gyroMode_ == 4 ? ui::tr(ui::Str::GyroSteeringDrive)
                                                  : ui::tr(ui::Str::Off);
            platform::notify(std::string(ui::tr(ui::Str::Gyro)) + ": " + gyroName, "cycle gyro");
        }
        XC_LOGI("touchpad %s: cycle gyro -> %d", triggerName, gyroMode_);
        break;
    case input::TouchpadAction::CycleTriggerProfile:
        triggerProfile_ = (triggerProfile_ + 1) % 3;
        {
            Settings snapshot;
            {
                std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                input::setTriggerFeel(triggerStrength_, g_settings.triggerHz, g_settings.triggerResistance, g_settings.triggerPulses, triggerProfile_);
                if (hasCustomProfile_) g_settings.perGame[gameKey_].triggerProfile = triggerProfile_;
                else g_settings.triggerProfile = triggerProfile_;
                refreshSettingsUiLocked();
                if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                snapshot = g_settings;
            }
            snapshot.save(settingsPath());
        }
        overlaySeq_ = 0;
        {
            const char* profName = triggerProfile_ == 1 ? ui::tr(ui::Str::TriggerProfileShooter)
                                 : triggerProfile_ == 2 ? ui::tr(ui::Str::TriggerProfileRacing)
                                                        : ui::tr(ui::Str::TriggerProfileStd);
            platform::notify(std::string(ui::tr(ui::Str::TriggerProfile)) + ": " + profName, "cycle trigger profile");
        }
        XC_LOGI("touchpad %s: cycle trigger profile -> %d", triggerName, triggerProfile_);
        break;
    default:
        if (!menu_.isOpen() && input::isTouchpadButtonAction(act)) {
            shortcutPulseAction_ = act;
            shortcutPulseUntilMs_ = platform::nowMs() + 200;
            XC_LOGI("touchpad %s: button %s", triggerName, ui::touchpadActionLabel(static_cast<int>(act)).c_str());
        }
        break;
    }
}

void StreamScreen::update(const input::ControllerState& pad, ui::NavInput nav, bool menuCombo) {
    std::lock_guard<std::mutex> lock(g_playerMutex);
    if (g_player != overlayPlayer_ || (g_player && g_player->reconnects() != playerReconnects_)) {
        // A new stream, or a new session after a reconnection: the
        // other controllers are announced again.
        for (bool& a : padAttached_) a = false;
        for (bool& a : padUsbOnly_) a = false;
        menuUsbOwner_ = pendingUsbMenu_ = -1;
        playerReconnects_ = g_player ? g_player->reconnects() : 0;
    }
    if (g_player != overlayPlayer_) {  // a new stream
        peekUntilMs_ = 0;
        overlayPlayer_ = g_player;
        wasStreaming_ = true;
        menu_.close();
        ui::GameTile tile;
        {
            std::lock_guard<std::mutex> argLock(g_argMutex);
            tile = g_playTile;
        }
        gameKey_ = gameProfileKey(tile.productId, tile.titleId);
        isGfnStream_ = (tile.provider == provider::ProviderKind::GeForceNow);
        menu_.setGfnStream(isGfnStream_);
        mouseKeyboard_ = (tile.mouseKeyboard || isGfnStream_) && !tile.homeConsole;
        menu_.setMouseKeyboard(mouseKeyboard_);
        virtualMouse_ = false;
        ctrlMouse_ = {};
        {
            std::vector<input::KeyEvent> unusedKeys;
            streamKeyboard_.releaseHeld(unusedKeys);
        }
        streamKeyboard_.close();
        streamKeyboard_.setDockTop(false);
        streamKeyboard_.setEchoMasked(false);
        streamKeyboard_.setTargetLayout(
            isGfnStream_ ? ui::StreamKeyboard::targetLayoutForLanguage(ui::language())
                         : ui::StreamKeyboard::TargetLayout::UsQwerty);
        prevLauncherMouseChord_ = false;
        prevKeyboardChord_ = false;
        kbOptionsHeld_ = false;
        kbOptionsChorded_ = false;
        prevSpeedBtn_ = false;
        lastRemoteCursorVisible_ = false;
        gfnImeOpen_ = false;
        resetTouchPointer_();
        touchPtrClickQueue_.clear();
        touchPtrHeldBtn_ = 0;
        touchPtrHoldUntilMs_ = 0;
        touchPtrPendingDx_ = 0;
        touchPtrPendingDy_ = 0;
        touchPtrPendingWheel_ = 0;
        touchPtrPrevButtons_ = 0;
        pendingResApply_ = false;
        pendingResApplyAtMs_ = 0;
        menu_.setVirtualMouse(false);
        touchMouse_ = {};
        // Controller-only games hide the right stick circle and turn all free space into camera control;
        // KBM / GeForce NOW games turn free space into an invisible relative mouse trackpad.
        touchOverlay_.setFreeSpaceRightStick(!isGfnStream_ && !mouseKeyboard_);

        std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
        bool hasCustom = false;
        GameProfile prof = g_settings.profileForGame(tile.productId, tile.titleId, &hasCustom);
        hasCustomProfile_ = hasCustom;
        touchpadMouse_ = prof.touchpadMouse;

        streamResolution_ = prof.resolution;
        showStats_ = g_settings.streamStats;
        menu_.setStatsMask(g_settings.statsMask);
        sharpness_ = g_autoplay.sharpness >= 0 ? g_autoplay.sharpness : prof.sharpness;
        display::setSharpness(kSharpAmount[std::clamp(sharpness_, 0, 3)]);
        deband_ = g_autoplay.deband >= 0 ? g_autoplay.deband : prof.deband;
        autoDeband_.reset();
        applyDeband_();
        upscaler_ = g_autoplay.upscaler >= 0 ? g_autoplay.upscaler : prof.upscaler;
        if (g_autoplay.restore) upscaler_ = (upscaler_ & 1) | 2;
        applyUpscaler(upscaler_);

        // Apply controller profile settings
        triggerStrength_ = prof.triggerStrength;
        triggerHz_ = prof.triggerHz;
        triggerResistance_ = prof.triggerResistance;
        triggerPulses_ = prof.triggerPulses;
        triggerProfile_ = prof.triggerProfile;
        deadzone_ = prof.deadzoneLeft;
        deadzoneRight_ = prof.deadzoneRight;
        audioHaptics_ = prof.audioHaptics;
        media::setAudioHapticsLevel(audioHaptics_);
        circleConfirms_ = prof.circleConfirms;
        keyMap_ = prof.keyMap;
        padMap_ = prof.padMap;
        touchpadShortcuts_ = prof.touchpadShortcuts;
        menu_.setTouchpadShortcuts(touchpadShortcuts_);
        gyroMode_ = prof.gyroMode;
        gyroLevel_ = prof.gyroLevel;
        input::setGyro(gyroMode_, gyroLevel_);
        input::setGyroCalibration(prof.gyroBias, prof.gyroYawScale / 100.0f, prof.gyroPitchScale / 100.0f);
    input::setGyroResponse({prof.gyroCurveStart / 100.0f, prof.gyroCurveExp / 10.0f, prof.gyroInvertX, prof.gyroInvertY});
        input::setDeadzone(deadzone_ / 100.0f, deadzoneRight_ / 100.0f);
        input::setTriggerFeel(triggerStrength_, triggerHz_, triggerResistance_, triggerPulses_, triggerProfile_);
        input::setCircleConfirms(prof.circleConfirms);
        streamKeyboard_.setCircleConfirms(prof.circleConfirms);
        input::setVibrationEnabled(hasCustom ? prof.vibrationEnabled : g_settings.vibrationEnabled);
        touchOverlay_.setOpacity((hasCustom ? prof.touchOpacity : g_settings.touchOpacity) / 100.0f);
        if (g_ui) g_ui->setCircleConfirms(prof.circleConfirms);
        // 120 Hz (VRR) for this game's stream: active when enabled in settings/profile
#ifdef XC_FRAME_INTERP_BUILT
        media::g_interpWanted = g_settings.frameInterpolation || std::getenv("XC_FRAME_INTERP") != nullptr;
#endif
        bool want120 = (hasCustom ? prof.highRefresh : g_settings.highRefresh) && !g_autoplay.hz60;
        highRefresh_ = want120 && display::setHighRefresh(true);
        if (!highRefresh_) {
            display::setHighRefresh(false);
        }

        media::audioSetVolume(g_settings.gameVolume / 100.0f);
        media::audioSetRoute(static_cast<media::AudioRoute>(g_settings.audioRoute));
        media::audioSetVoiceRouting(g_settings.voiceRouting);
        media::setVoiceVolume(g_settings.voiceVolume);
        if (g_player) {
            g_player->setHighRefreshOutput(highRefresh_);
            g_player->setMicGain(g_settings.micGainFactor());
            g_player->setMicMuted(!g_settings.micEnabled);
        }
        menu_.setTouchOverlayEnabled(platform::hasTouchscreen() && g_settings.touchOverlayMode != 2);
        menu_.setTouchInvertSticks(g_settings.touchInvertSticks);
        if (platform::hasTouchscreen()) {
            touchOverlay_.setSettings(g_settings);
        } else {
            touchOverlay_.setVisible(false);
        }
        overlaySeq_ = 0;
    }
    if (g_player) {
        updateTextInput(g_player);
        if (gfnImeOpen_) {
            std::string typed;
            const platform::KeyboardStatus st = platform::pollSystemKeyboard(typed);
            if (st == platform::KeyboardStatus::Accepted) {
                gfnImeOpen_ = false;
                if (!typed.empty()) {
                    streamKeyboard_.enqueueText(typed, false);
                    XC_LOGI("gfn ime: enqueued %zu chars as paced VK strokes", typed.size());
                }
            } else if (st == platform::KeyboardStatus::Cancelled || st == platform::KeyboardStatus::Closed) {
                gfnImeOpen_ = false;
            }
        }
        if (isGfnStream_) {
            const bool curVis = g_player->remoteCursorVisible();
            if (curVis && !lastRemoteCursorVisible_) {
                XC_LOGI("gfn: remote cursor became visible");
            }
            lastRemoteCursorVisible_ = curVis;
        }
        // LauncherMouse (Options + R3) and in-stream Virtual Keyboard (Options + Triangle/Y)
        // shortcuts matching OpenNOW-PS5 for external PC launchers (Battle.net, EA, Steam).
        const bool kbMouseStream = mouseKeyboard_ || isGfnStream_;
        const bool launcherChordNow = kbMouseStream && pad.btnOptions && pad.btnR3 &&
                                      !menu_.isOpen() && !streamKeyboard_.isOpen() &&
                                      g_keyboardFor.empty() && !gfnImeOpen_;
        if (launcherChordNow && !prevLauncherMouseChord_) {
            virtualMouse_ = !virtualMouse_;
            menu_.setVirtualMouse(virtualMouse_);
            padReleased_ = false;
            platform::notify(ui::tr(virtualMouse_ ? ui::Str::VirtualMouseOnToast : ui::Str::VirtualMouseOffToast),
                             virtualMouse_ ? "launcher mouse chord on" : "launcher mouse chord off");
            XC_LOGI("launcher mouse toggled via Options+R3 -> %d", virtualMouse_ ? 1 : 0);
            overlaySeq_ = 0;
        }
        prevLauncherMouseChord_ = launcherChordNow;

        const bool kbChordNow = kbMouseStream && pad.btnOptions && pad.btnY &&
                                !menu_.isOpen() && g_keyboardFor.empty() && !gfnImeOpen_;
        bool kbToggledThisFrame = false;
        if (kbChordNow && !prevKeyboardChord_) {
            if (streamKeyboard_.isOpen()) {
                streamKeyboard_.close();
            } else {
                streamKeyboard_.setCircleConfirms(circleConfirms_);
                streamKeyboard_.setTargetLayout(
                    isGfnStream_ ? ui::StreamKeyboard::targetLayoutForLanguage(ui::language())
                                 : ui::StreamKeyboard::TargetLayout::UsQwerty);
                streamKeyboard_.open();
            }
            kbToggledThisFrame = true;
            padReleased_ = false;
            XC_LOGI("stream virtual keyboard toggled via Options+Y -> %d", streamKeyboard_.isOpen() ? 1 : 0);
            overlaySeq_ = 0;
        }
        prevKeyboardChord_ = kbChordNow;

        const bool speedBtnNow = virtualMouse_ && pad.btnL3 && !pad.btnOptions &&
                                 !menu_.isOpen() && !streamKeyboard_.isOpen() &&
                                 g_keyboardFor.empty() && !gfnImeOpen_;
        if (speedBtnNow && !prevSpeedBtn_) {
            const int lvl = input::cycleControllerMouseSpeed(ctrlMouse_);
            const char* name = (lvl == 0) ? "Slow" : (lvl == 2 ? "Fast" : "Normal");
            platform::notify(ui::trf(ui::Str::LauncherMouseSpeedToast, name),
                             std::string("controller mouse speed ") + name);
        }
        prevSpeedBtn_ = speedBtnNow;

        if (pad.touching) touchLastX_ = pad.touchX;

        // OPTIONS + TOUCHPAD opens the menu (and closes it again); so does a
        // USB controller's Xbox / Home button, for that controller.
        const int usbMenu = pendingUsbMenu_;
        pendingUsbMenu_ = -1;
        if (menu_.isOpen() && menuUsbOwner_ >= 0 && input::usbPadPlayer(menuUsbOwner_) < 0) {
            menu_.close();  // its controller went away
            overlaySeq_ = 0;
        }
        bool wasOpen = menu_.isOpen();
        if (!wasOpen && (menuCombo || swipeMenu_ || usbMenu >= 0) && g_keyboardFor.empty()) {
            streamKeyboard_.close();
            menuUsbOwner_ = menuCombo || swipeMenu_ ? -1 : usbMenu;
            menu_.setUsbOwner(menuUsbOwner_ >= 0 ? input::usbPadPlayer(menuUsbOwner_) : -1);
            menu_.setUsbOwnerGuitar(menuUsbOwner_ >= 0 && input::usbPadSlotKind(menuUsbOwner_) == input::UsbPadKind::Guitar,
                                    input::guitarStrum(), input::guitarTilt(), input::guitarBinding(false),
                                    input::guitarBinding(true));
            menu_.setGuitarRaiseBy(input::guitarRaiseBy());
            if (menuUsbOwner_ >= 0)
                XC_LOGI("menu_: opened by usb pad %d (player %d)", menuUsbOwner_, menu_.usbOwnerPlayer() + 1);
            swipeMenu_ = false;
            menu_.setCircleConfirms(circleConfirms_);
            bool allow1440;
            {
                std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                allow1440 = allow1440Locked();
            }
            float micLvl = g_player ? g_player->micLevel() : 0.0f;
            bool micMuted = g_player ? (!g_player->micEnabled() || g_player->micMuted() || g_player->isMicHardwareMuted()) : false;
            menu_.setDebandInUse(autoDeband_.level());
            menu_.setGyro(gyroMode_, gyroLevel_);
            {
                std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                if (hasCustomProfile_) {
                    auto it = g_settings.perGame.find(gameKey_);
                    if (it != g_settings.perGame.end()) {
                        menu_.setGyroYawScale(it->second.gyroYawScale);
                        menu_.setGyroPitchScale(it->second.gyroPitchScale);
                        menu_.setGyroBias(it->second.gyroBias);
                    }
                } else {
                    menu_.setGyroYawScale(g_settings.gyroYawScale);
                    menu_.setGyroPitchScale(g_settings.gyroPitchScale);
                    menu_.setGyroBias(g_settings.gyroBias);
                }
            }
            menu_.setTouchpadShortcuts(touchpadShortcuts_);
            menu_.setStatsMask(g_settings.statsMask);
            int padVol = 100;
            {
                std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                menu_.setVideoDecoder(hasCustomProfile_ ? g_settings.perGame[gameKey_].videoDecoder : g_settings.videoDecoder);
                menu_.setFpsLimit(hasCustomProfile_ ? g_settings.perGame[gameKey_].fpsLimit : g_settings.fpsLimit);
                menu_.setMaxBitrateMbps(g_settings.maxBitrateMbps);
                menu_.setHighRefresh(hasCustomProfile_ ? g_settings.perGame[gameKey_].highRefresh : g_settings.highRefresh);
                menu_.setAudioHaptics(hasCustomProfile_ ? g_settings.perGame[gameKey_].audioHaptics : g_settings.audioHaptics);
                menu_.setTouchOverlayEnabled(g_settings.touchOverlayMode != 2);
                menu_.setTouchInvertSticks(g_settings.touchInvertSticks);
                menu_.setTouchOpacity(g_settings.touchOpacity);
                menu_.setVibrationEnabled(hasCustomProfile_ ? g_settings.perGame[gameKey_].vibrationEnabled : g_settings.vibrationEnabled);
                padVol = g_settings.padSpeakerVolume;
            }
            touchOverlay_.reset();
            {
                std::lock_guard<std::mutex> lock(g_settingsMutex);
                menu_.sessionGeneral = g_settings.sessionPrefs.general;
                menu_.sessionOverrides = g_settings.sessionPrefs.overrides(gameKey_);
                menu_.skipOnce = g_settings.sessionClock.skipReconnect;
            }
            menu_.open(streamResolution_, showStats_, sharpness_, deband_, upscaler_, g_playingHome, allow1440,
                       hasCustomProfile_, triggerStrength_, deadzone_, circleConfirms_, micLvl, micMuted, padVol);
            menu_.setGameKey(gameKey_);
            menu_.setGameName(stageGameName());
            menu_.setDeadzones(deadzone_, deadzoneRight_);
            menu_.setTriggerConfig(triggerStrength_, triggerHz_, triggerResistance_, triggerPulses_, triggerProfile_);
            overlaySeq_ = 0;
        } else if (wasOpen && (menuCombo || swipeMenu_ || (usbMenu >= 0 && usbMenu == menuUsbOwner_))) {
            // The same gesture or key closes it again.
            swipeMenu_ = false;
            menu_.close();
            overlaySeq_ = 0;
            g_player->requestKeyframe();
        } else if (wasOpen) {
            if (menu_.isGyroCalibrating()) {
                float rawGyro[3]{0};
                if (input::pollPadRawGyro(0, rawGyro)) {
                    if (menu_.feedGyroCalibration(rawGyro)) {
                        int yawScale = menu_.gyroYawScale();
                        int pitchScale = menu_.gyroPitchScale();
                        const float* b = menu_.gyroBias();
                        input::setGyroCalibration(b, yawScale / 100.0f, pitchScale / 100.0f);
                        Settings snapshot;
                        {
                            std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                            if (hasCustomProfile_) {
                                g_settings.perGame[gameKey_].gyroYawScale = yawScale;
                                g_settings.perGame[gameKey_].gyroPitchScale = pitchScale;
                                if (b) {
                                    for (int i = 0; i < 3; ++i) g_settings.perGame[gameKey_].gyroBias[i] = b[i];
                                }
                            } else {
                                g_settings.gyroYawScale = yawScale;
                                g_settings.gyroPitchScale = pitchScale;
                                if (b) {
                                    for (int i = 0; i < 3; ++i) g_settings.gyroBias[i] = b[i];
                                }
                            }
                            refreshSettingsUiLocked();
                            if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                            snapshot = g_settings;
                        }
                        snapshot.save(settingsPath());
                    }
                }
            }
            const bool menuTouchInvoked = pendingTouchNav_.accept;
            (void)menuTouchInvoked;
            nav.accept |= pendingTouchNav_.accept;
            nav.right |= pendingTouchNav_.right;
            nav.left |= pendingTouchNav_.left;
            nav.back |= pendingTouchNav_.back;
            pendingTouchNav_ = {};
            const bool menuNavActive =
                nav.up || nav.down || nav.left || nav.right || nav.dpadLeft || nav.dpadRight ||
                nav.accept || nav.back || nav.esc ||
                nav.options || nav.l1 || nav.r1 || nav.l2 || nav.r2 || nav.square || nav.triangle ||
                nav.l3 || nav.r3 || nav.viewPressed || nav.scrollRows != 0 || nav.scrollCards != 0 ||
                nav.padPressed != 0;
            const ui::MenuAction menuAct = gyroCalRunning_ ? ui::MenuAction::None : menu_.handle(nav);
            switch (menuAct) {
            case ui::MenuAction::SessionOptions:
            case ui::MenuAction::SkipOnce: {
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    g_settings.sessionPrefs.games[gameKey_] = menu_.sessionOverrides;
                    g_settings.sessionClock.skipReconnect = menu_.skipOnce;
                    if (g_ui) g_ui->setSettings(ui::choiceFromSettings(g_settings));
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                overlaySeq_ = 0;
                break;
            }
            case ui::MenuAction::GyroCalibrate: startGyroCalibration_(); break;
            case ui::MenuAction::Leave: g_cancel = true; break;
            case ui::MenuAction::ReloadStream:
                if (isGfnStream_) {
                    XC_LOGI("menu: GFN stream keyframe refresh requested");
                    g_player->requestKeyframe();
                    platform::notify("Keyframe requested", "gfn keyframe refresh");
                } else {
                    XC_LOGI("menu: user requested stream reload / reconnect");
                    g_player->requestReconnect();
                }
                menu_.close();
                break;
            case ui::MenuAction::XboxButton: {
                // A short press, once the menu is gone: the Xbox guide opens,
                // for the player whose controller opened the menu.
                const int player = menuUsbOwner_ >= 0 ? std::max(input::usbPadPlayer(menuUsbOwner_), 0) : 0;
                if (player > 0) xboxUntil_[player] = platform::nowMs() + 250;
                else g_xboxButtonUntil = platform::nowMs() + 250;
                g_player->requestKeyframe();
                XC_LOGI("menu_: Xbox button (player %d)", player + 1);
                break;
            }
            case ui::MenuAction::Player:
                input::setUsbPadPlayer(menuUsbOwner_, menu_.usbOwnerPlayer());
                break;
            case ui::MenuAction::GuitarTilt: {
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    g_settings.guitarTilt = menu_.guitarTilt();
                    if (menu_.guitarTilt()) g_settings.guitarRaiseBy = menu_.guitarRaiseBy();
                    input::setGuitarTilt(g_settings.guitarTilt, g_settings.guitarRaiseBy);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());  // warns itself
                break;
            }
            case ui::MenuAction::GuitarBinding: {
                const bool strum = menu_.guitarStrum();
                const input::GuitarBinding& b = menu_.guitarBinding();
                input::setGuitarBinding(strum, b);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    // The defaults are kept as nothing, so they follow the app's.
                    const bool isDefault = b == (strum ? input::kStrumLanes : input::kFretLanes);
                    (strum ? g_settings.guitarStrumLanes : g_settings.guitarLanes) = isDefault ? "" : input::guitarBindingText(b);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());  // warns itself
                break;
            }
            case ui::MenuAction::GuitarStrum: {
                input::setGuitarStrum(menu_.guitarStrum());
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    g_settings.guitarStrum = menu_.guitarStrum();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());  // warns itself
                break;
            }
            case ui::MenuAction::PadSpeakerVolume: {
                int vol = menu_.padSpeakerVolume();
                media::setPadSpeakerVolume(vol);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    g_settings.padSpeakerVolume = vol;
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::Close: g_player->requestKeyframe(); break;  // a clean picture back in the game
            case ui::MenuAction::Resolution: {
                streamResolution_ = menu_.resolution();
                bool allow1440 = false;
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    allow1440 = allow1440Locked();
                    if (hasCustomProfile_) {
                        g_settings.perGame[gameKey_].resolution = normalizeResolutionInt(streamResolution_);
                    } else {
                        g_settings.resolution = resolutionIntToString(streamResolution_);
                    }
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                if (isGfnStream_) {
                    const char* resLbl = resolutionIntToGfnLabel(streamResolution_);
                    platform::notify(std::string("GeForce NOW: ") + resLbl + " (next session)", "gfn resolution saved");
                    break;
                }
                g_tierPicked = true;
                pendingResApply_ = true;
                pendingResAllow1440_ = allow1440;
                // Debounce rapid left/right cycling by 600 ms so scrolling across intermediate
                // tiers doesn't spam xCloud or reset its upshift timer;
                // pressing Accept or closing the menu applies immediately.
                pendingResApplyAtMs_ = nav.accept ? 0 : (platform::nowMs() + 600);
                break;
            }
            case ui::MenuAction::VideoDecoder: {
                int dec = menu_.videoDecoder();
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].videoDecoder = dec;
                    else g_settings.videoDecoder = dec;
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                if (g_player) g_player->switchDecoder(dec == 0);
                break;
            }
            case ui::MenuAction::FpsLimiter: {
                int lim = menu_.fpsLimit();
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].fpsLimit = lim;
                    else g_settings.fpsLimit = lim;
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                if (g_player) g_player->setFpsLimit(lim);
                break;
            }
            case ui::MenuAction::BitrateLimiter: {
                int mbps = menu_.maxBitrateMbps();
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    g_settings.maxBitrateMbps = mbps;
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                if (g_player) g_player->setMaxBitrate(mbps);
                break;
            }
            case ui::MenuAction::VrrToggle: {
                bool vrr = menu_.highRefresh();
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].highRefresh = vrr;
                    else g_settings.highRefresh = vrr;
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                highRefresh_ = vrr && !g_autoplay.hz60 && display::setHighRefresh(true);
                if (!highRefresh_) display::setHighRefresh(false);
                if (g_player) g_player->setHighRefreshOutput(highRefresh_);
                break;
            }
            case ui::MenuAction::ProfileToggle: {
                hasCustomProfile_ = menu_.hasCustomProfile();
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) {
                        GameProfile p;
                        p.sharpness = sharpness_;
                        p.deband = deband_;
                        p.upscaler = upscaler_;
                        p.resolution = streamResolution_;
                        p.deadzoneLeft = deadzone_;
                        p.deadzoneRight = deadzoneRight_;
                        p.triggerStrength = triggerStrength_;
                        p.triggerHz = triggerHz_;
                        p.triggerResistance = triggerResistance_;
                        p.triggerPulses = triggerPulses_;
                        p.triggerProfile = triggerProfile_;
                        p.audioHaptics = audioHaptics_;
                        p.vibrationEnabled = menu_.vibrationEnabled();
                        p.touchOpacity = menu_.touchOpacity();
                        p.circleConfirms = circleConfirms_;
                        auto had = g_settings.perGame.find(gameKey_);  // not set from this menu: kept
                        p.highRefresh = had != g_settings.perGame.end() ? had->second.highRefresh : g_settings.highRefresh;
                        p.keyMap = had != g_settings.perGame.end() ? had->second.keyMap : g_settings.keyMap;
                        p.padMap = had != g_settings.perGame.end() ? had->second.padMap : g_settings.padMap;
                        p.locale = had != g_settings.perGame.end() ? had->second.locale : std::string();
                        p.syncTrophiesChosen = had != g_settings.perGame.end() && had->second.syncTrophiesChosen;
                        p.syncTrophies = p.syncTrophiesChosen ? had->second.syncTrophies : g_settings.syncTrophies;
                        p.xboxTitleId = had != g_settings.perGame.end() ? had->second.xboxTitleId : std::string();
                        p.gameName = had != g_settings.perGame.end() ? had->second.gameName : std::string();
                        p.touchpadShortcuts = touchpadShortcuts_;
                        p.touchpadMouse = touchpadMouse_;
                        p.gyroMode = gyroMode_;
                        p.gyroLevel = gyroLevel_;
                        p.gyroYawScale = menu_.gyroYawScale();
                        p.gyroPitchScale = menu_.gyroPitchScale();
                        if (const float* b = menu_.gyroBias()) {
                            for (int i = 0; i < 3; ++i) p.gyroBias[i] = b[i];
                        }
                        g_settings.perGame[gameKey_] = p;
                    } else {
                        g_settings.perGame.erase(gameKey_);
                        auto def = g_settings.defaultProfile();
                        sharpness_ = def.sharpness;
                        deband_ = def.deband;
                        upscaler_ = def.upscaler;
                        streamResolution_ = def.resolution;
                        deadzone_ = def.deadzoneLeft;
                        deadzoneRight_ = def.deadzoneRight;
                        triggerStrength_ = def.triggerStrength;
                        triggerHz_ = def.triggerHz;
                        triggerResistance_ = def.triggerResistance;
                        triggerPulses_ = def.triggerPulses;
                        triggerProfile_ = def.triggerProfile;
                        audioHaptics_ = def.audioHaptics;
                        media::setAudioHapticsLevel(audioHaptics_);
                        menu_.setAudioHaptics(audioHaptics_);
                        input::setVibrationEnabled(def.vibrationEnabled);
                        menu_.setVibrationEnabled(def.vibrationEnabled);
                        menu_.setTouchOpacity(def.touchOpacity);
                        touchOverlay_.setOpacity(def.touchOpacity / 100.0f);
                        keyMap_ = def.keyMap;
                        padMap_ = def.padMap;
                        touchpadShortcuts_ = def.touchpadShortcuts;
                        touchpadMouse_ = def.touchpadMouse;
                        circleConfirms_ = def.circleConfirms;
                        gyroMode_ = def.gyroMode;
                        gyroLevel_ = def.gyroLevel;
                        input::setGyro(gyroMode_, gyroLevel_);
                        menu_.setGyro(gyroMode_, gyroLevel_);
                        menu_.setGyroYawScale(def.gyroYawScale);
                        menu_.setGyroPitchScale(def.gyroPitchScale);
                        menu_.setGyroBias(def.gyroBias);
                        input::setGyroCalibration(def.gyroBias, def.gyroYawScale / 100.0f, def.gyroPitchScale / 100.0f);
                        input::setGyroResponse({def.gyroCurveStart / 100.0f, def.gyroCurveExp / 10.0f, def.gyroInvertX, def.gyroInvertY});
                        menu_.setTouchpadShortcuts(touchpadShortcuts_);
                        display::setSharpness(kSharpAmount[sharpness_]);
                        applyDeband_();
                        applyUpscaler(upscaler_);
                        input::setDeadzone(deadzone_ / 100.0f, deadzoneRight_ / 100.0f);
                        input::setTriggerFeel(triggerStrength_, triggerHz_, triggerResistance_, triggerPulses_, triggerProfile_);
                        input::setCircleConfirms(circleConfirms_);
                        menu_.setProfileValues(streamResolution_, sharpness_, deband_, upscaler_,
                                               triggerStrength_, deadzone_, circleConfirms_, false);
                        menu_.setDeadzones(deadzone_, deadzoneRight_);
                        menu_.setTriggerConfig(triggerStrength_, triggerHz_, triggerResistance_, triggerPulses_, triggerProfile_);
                    }
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::Sharpness: {
                sharpness_ = menu_.sharpness();
                display::setSharpness(kSharpAmount[sharpness_]);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].sharpness = sharpness_;
                    else g_settings.sharpness = sharpness_;
                    refreshSettingsUiLocked();  // else leaving Settings later would put the old value back
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::Upscaler: {
                upscaler_ = menu_.upscaler();
                applyUpscaler(upscaler_);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].upscaler = upscaler_;
                    else g_settings.upscaler = upscaler_;
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::Deband: {
                deband_ = menu_.deband();
                applyDeband_();
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].deband = deband_;
                    else g_settings.deband = deband_;
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::Triggers: {
                triggerStrength_ = menu_.triggerStrength();
                triggerHz_ = menu_.triggerHz();
                triggerResistance_ = menu_.triggerResistance();
                triggerPulses_ = menu_.triggerPulses();
                triggerProfile_ = menu_.triggerProfile();
                input::setTriggerFeel(triggerStrength_, triggerHz_, triggerResistance_, triggerPulses_, triggerProfile_);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) {
                        auto& gp = g_settings.perGame[gameKey_];
                        gp.triggerStrength = triggerStrength_;
                        gp.triggerHz = triggerHz_;
                        gp.triggerResistance = triggerResistance_;
                        gp.triggerPulses = triggerPulses_;
                        gp.triggerProfile = triggerProfile_;
                    } else {
                        g_settings.triggerStrength = triggerStrength_;
                        g_settings.triggerHz = triggerHz_;
                        g_settings.triggerResistance = triggerResistance_;
                        g_settings.triggerPulses = triggerPulses_;
                        g_settings.triggerProfile = triggerProfile_;
                    }
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::Deadzone: {
                deadzone_ = menu_.deadzoneLeft();
                deadzoneRight_ = menu_.deadzoneRight();
                input::setDeadzone(deadzone_ / 100.0f, deadzoneRight_ / 100.0f);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) {
                        g_settings.perGame[gameKey_].deadzoneLeft = deadzone_;
                        g_settings.perGame[gameKey_].deadzoneRight = deadzoneRight_;
                    } else {
                        g_settings.deadzoneLeft = deadzone_;
                        g_settings.deadzoneRight = deadzoneRight_;
                    }
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::Gyro: {
                {
                    // A response of the player's own made this game a profile (the dialog saved it there).
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    const bool has = g_settings.perGame.count(gameKey_) > 0;
                    if (has && !hasCustomProfile_) {
                        hasCustomProfile_ = true;
                        menu_.setHasCustomProfile(true);
                    }
                }
                gyroMode_ = menu_.gyroMode();
                gyroLevel_ = menu_.gyroLevel();
                input::setGyro(gyroMode_, gyroLevel_);
                int yawScale = menu_.gyroYawScale();
                int pitchScale = menu_.gyroPitchScale();
                const float* b = menu_.gyroBias();
                input::setGyroCalibration(b, yawScale / 100.0f, pitchScale / 100.0f);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) {
                        g_settings.perGame[gameKey_].gyroMode = gyroMode_;
                        g_settings.perGame[gameKey_].gyroLevel = gyroLevel_;
                        g_settings.perGame[gameKey_].gyroYawScale = yawScale;
                        g_settings.perGame[gameKey_].gyroPitchScale = pitchScale;
                        if (b) {
                            for (int i = 0; i < 3; ++i) g_settings.perGame[gameKey_].gyroBias[i] = b[i];
                        }
                    } else {
                        g_settings.gyroMode = gyroMode_;
                        g_settings.gyroLevel = gyroLevel_;
                        g_settings.gyroYawScale = yawScale;
                        g_settings.gyroPitchScale = pitchScale;
                        if (b) {
                            for (int i = 0; i < 3; ++i) g_settings.gyroBias[i] = b[i];
                        }
                    }
                    refreshSettingsUiLocked();  // the gyro's defaults too
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::ConfirmButton: {
                circleConfirms_ = menu_.circleConfirms();
                input::setCircleConfirms(circleConfirms_);
                streamKeyboard_.setCircleConfirms(circleConfirms_);
                if (g_ui) g_ui->setCircleConfirms(circleConfirms_);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].circleConfirms = circleConfirms_;
                    else g_settings.circleConfirms = circleConfirms_;
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::Stats: {
                showStats_ = menu_.statsOn();
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    g_settings.streamStats = showStats_;
                    g_settings.statsMask = menu_.statsMask();
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::TouchpadShortcuts: {
                touchpadShortcuts_ = menu_.touchpadShortcuts();
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].touchpadShortcuts = touchpadShortcuts_;
                    else g_settings.touchpadShortcuts = touchpadShortcuts_;
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::AudioHaptics: {
                audioHaptics_ = menu_.audioHaptics();
                media::setAudioHapticsLevel(audioHaptics_);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].audioHaptics = audioHaptics_;
                    else g_settings.audioHaptics = audioHaptics_;
                    refreshSettingsUiLocked();
                    if (g_ui) g_ui->setPerGameSettings(g_settings.perGame);
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                break;
            }
            case ui::MenuAction::TouchOverlayToggle: {
                bool enabled = menu_.touchOverlayEnabled();
                touchOverlay_.setVisible(enabled);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    g_settings.touchOverlayMode = enabled ? 0 : 2;
                    touchOverlay_.setSettings(g_settings);
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                touchOverlay_.markDirty();
                overlaySeq_ = 0;
                break;
            }
            case ui::MenuAction::TouchInvertSticksToggle: {
                bool inv = menu_.touchInvertSticks();
                touchOverlay_.setInvertSticks(inv);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    g_settings.touchInvertSticks = inv;
                    touchOverlay_.setSettings(g_settings);
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                overlaySeq_ = 0;
                break;
            }
            case ui::MenuAction::MicToggle: {
                bool muted = menu_.micMuted();
                if (g_player) {
                    g_player->setMicMuted(muted);
                    menu_.setMicMuted(muted || g_player->isMicHardwareMuted());
                }
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    g_settings.micEnabled = !muted;
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                platform::notify(ui::tr(muted ? ui::Str::MicMutedToast : ui::Str::MicUnmutedToast),
                                 muted ? "mic muted" : "mic unmuted");
                overlaySeq_ = 0;
                break;
            }
            case ui::MenuAction::TouchLayoutStudio: {
                menu_.close();
                touchOverlay_.openLayoutStudio();
                touchOverlay_.setVisible(true);
                touchOverlay_.markDirty();
                overlaySeq_ = 0;
                break;
            }
            case ui::MenuAction::TouchOpacity: {
                int op = menu_.touchOpacity();
                touchOverlay_.setOpacity(op / 100.0f);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].touchOpacity = op;
                    else g_settings.touchOpacity = op;
                    touchOverlay_.setSettings(g_settings);
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                overlaySeq_ = 0;
                break;
            }
            case ui::MenuAction::VirtualMouseToggle:
                virtualMouse_ = menu_.virtualMouse();
                platform::notify(ui::tr(virtualMouse_ ? ui::Str::VirtualMouseOnToast : ui::Str::VirtualMouseOffToast),
                                 virtualMouse_ ? "controller mouse on" : "controller mouse off");
                if (virtualMouse_) {
                    menu_.close();
                    padReleased_ = false;
                    g_player->requestKeyframe();
                }
                overlaySeq_ = 0;
                break;
            case ui::MenuAction::VirtualKeyboard:
                menu_.close();
                padReleased_ = false;
                kbToggledThisFrame = true;
                streamKeyboard_.setCircleConfirms(circleConfirms_);
                streamKeyboard_.setTargetLayout(
                    isGfnStream_ ? ui::StreamKeyboard::targetLayoutForLanguage(ui::language())
                                 : ui::StreamKeyboard::TargetLayout::UsQwerty);
#if defined(XC_PLATFORM_MOBILE)
                if (menuTouchInvoked && platform::hasTouchscreen() && platform::systemKeyboardAvailable() &&
                    platform::openSystemKeyboard(ui::tr(ui::Str::MenuVirtualKeyboard), "", 256,
                                                 platform::KeyboardKind::Text)) {
                    gfnImeOpen_ = true;
                    XC_LOGI("gfn: opened native mobile keyboard from stream menu (touch)");
                } else {
                    streamKeyboard_.open();
                }
#else
                streamKeyboard_.open();
#endif
                overlaySeq_ = 0;
                break;
            case ui::MenuAction::VibrationToggle: {
                bool vib = menu_.vibrationEnabled();
                input::setVibrationEnabled(vib);
                Settings snapshot;
                {
                    std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
                    if (hasCustomProfile_) g_settings.perGame[gameKey_].vibrationEnabled = vib;
                    else g_settings.vibrationEnabled = vib;
                    refreshSettingsUiLocked();
                    snapshot = g_settings;
                }
                snapshot.save(settingsPath());
                app::SettingsManager::instance().syncFrom(snapshot);
                overlaySeq_ = 0;
                break;
            }
            default: break;
            }
            if (menuNavActive || menuAct != ui::MenuAction::None) {
                overlaySeq_ = 0;
            }
        }
        // Closed: the USB controllers wait for their buttons to be let go
        // (the one that closed it would press them in the game).
        if (wasOpen && !menu_.isOpen()) {
            input::usbPadsWaitRelease();
            menuUsbOwner_ = -1;
            touchOverlay_.markDirty();
            overlaySeq_ = 0;
        }
        if (pendingResApply_ && (!menu_.isOpen() || platform::nowMs() >= pendingResApplyAtMs_)) {
            applyPendingResolution_();
        }
        // Defer physical controller Options -> Enter until release so holding Options
        // 1+ frames before Triangle/Y (Options+Y close) or Touchpad (StreamMenu combo)
        // never fires a phantom Enter into the remote launcher form.
        bool kbOptionsReleaseEnter = false;
        const bool anyOtherPadBtn = pad.btnY || pad.btnX || pad.btnA || pad.btnB ||
                                    pad.btnL1 || pad.btnR1 || pad.btnL3 || pad.btnR3 ||
                                    pad.btnTouchpad || pad.dpadUp || pad.dpadDown ||
                                    pad.dpadLeft || pad.dpadRight || menuCombo ||
                                    kbChordNow || launcherChordNow;
        if (pad.btnOptions) {
            if (!kbOptionsHeld_) {
                kbOptionsHeld_ = true;
                kbOptionsChorded_ = !streamKeyboard_.isOpen() || menu_.isOpen() || kbToggledThisFrame || anyOtherPadBtn;
            } else if (kbToggledThisFrame || menu_.isOpen() || anyOtherPadBtn) {
                kbOptionsChorded_ = true;
            }
        } else if (kbOptionsHeld_) {
            kbOptionsReleaseEnter = streamKeyboard_.isOpen() && !menu_.isOpen() &&
                                    !kbOptionsChorded_ && !kbToggledThisFrame;
            kbOptionsHeld_ = false;
            kbOptionsChorded_ = false;
        }
        if (streamKeyboard_.isOpen() && !menu_.isOpen()) {
            if (menuCombo) {
                streamKeyboard_.close();
                padReleased_ = false;
                overlaySeq_ = 0;
            } else if (!kbToggledThisFrame && !kbChordNow) {
                ui::NavInput kbNav = nav;
                if (pad.btnOptions) {
                    kbNav.options = false;
                } else if (kbOptionsReleaseEnter) {
                    kbNav.options = true;
                }
                bool kbClosed = false;
                if (kbNav.up || kbNav.down || kbNav.left || kbNav.right || kbNav.accept || kbNav.back ||
                    kbNav.square || kbNav.triangle || kbNav.l1 || kbNav.r1 || kbNav.l3 || kbNav.options) {
                    streamKeyboard_.handle(kbNav, kbClosed);
                    overlaySeq_ = 0;
                    if (kbClosed) {
                        padReleased_ = false;
                        g_player->requestKeyframe();
                    }
                }
            }
        }
        input::KbmInput touchKbm;
        bool touchDrag = false;
        if (mouseKeyboard_ && touchpadMouse_ && !menu_.isOpen() && !streamKeyboard_.isOpen() &&
            g_keyboardFor.empty() && !gfnImeOpen_ && !menuCombo) {
            touchDrag = input::touchpadAsMouse(pad, platform::nowMs(), touchMouse_, touchKbm);
        } else {
            if (touchMouse_.prevButtons != 0) touchKbm.moved = true;  // let go of any held touchpad mouse button
            touchMouse_ = {};
        }
        input::KbmInput ctrlKbm;
        const bool chordActive = prevLauncherMouseChord_ || prevKeyboardChord_;
        if (virtualMouse_ && !menu_.isOpen() && !streamKeyboard_.isOpen() &&
            g_keyboardFor.empty() && !gfnImeOpen_ && !menuCombo && !chordActive) {
            input::controllerAsMouse(pad, platform::nowMs(), ctrlMouse_, ctrlKbm);
        } else {
            input::releaseControllerMouse(ctrlMouse_, ctrlKbm);
        }
        // Pump paced OSK keystrokes (32 ms hold / 32 ms gap) even while the OSK is open
        // (live typing into remote text fields) and after it closes (draining in-flight
        // strokes/macros like ".com"). Only release held OSK keys when the stream menu is
        // open (or on stream leave).
        const uint64_t pumpNowMs = platform::nowMs();
        if (menu_.isOpen()) {
            streamKeyboard_.releaseHeld(ctrlKbm.keys);
        } else {
            streamKeyboard_.pump(pumpNowMs, ctrlKbm.keys);
        }
        if (menu_.isOpen() || streamKeyboard_.isOpen()) {
            resetTouchPointer_();
            touchPtrClickQueue_.clear();
            touchPtrHeldBtn_ = 0;
            touchPtrHoldUntilMs_ = 0;
            touchPtrPendingDx_ = 0;
            touchPtrPendingDy_ = 0;
            touchPtrPendingWheel_ = 0;
            if (touchPtrPrevButtons_ != 0) {
                ctrlKbm.moved = true;
                touchPtrPrevButtons_ = 0;
            }
        } else {
            if (touchPtrHeldBtn_ != 0) {
                if (pumpNowMs >= touchPtrHoldUntilMs_) {
                    // Explicit Up frame before any queued follow-up click (supports rapid double-clicks).
                    touchPtrHeldBtn_ = 0;
                }
            } else if (!touchPtrClickQueue_.empty()) {
                touchPtrHeldBtn_ = touchPtrClickQueue_.front();
                touchPtrClickQueue_.pop_front();
                touchPtrHoldUntilMs_ = pumpNowMs + 35;
            }
            const uint8_t ptrBtns = touchPtrHeldBtn_;
            if (touchPtrPendingDx_ != 0 || touchPtrPendingDy_ != 0) {
                ctrlKbm.dx += touchPtrPendingDx_;
                ctrlKbm.dy += touchPtrPendingDy_;
                ctrlKbm.moved = true;
                touchPtrPendingDx_ = 0;
                touchPtrPendingDy_ = 0;
            }
            if (ptrBtns != touchPtrPrevButtons_ || touchPtrPendingWheel_ != 0) {
                ctrlKbm.buttons |= ptrBtns;
                ctrlKbm.wheel += touchPtrPendingWheel_;
                ctrlKbm.moved = true;
                touchPtrPendingWheel_ = 0;
                touchPtrPrevButtons_ = ptrBtns;
            } else if (ptrBtns != 0) {
                ctrlKbm.buttons |= ptrBtns;
            }
        }
        // Touchpad click left / click right action resolution
        input::TouchpadAction clickAct = (touchLastX_ >= 0.5f) ? touchpadShortcuts_.clickRight : touchpadShortcuts_.clickLeft;
        const char* clickSide = (touchLastX_ >= 0.5f) ? "click right" : "click left";
        if (pad.btnTouchpad && !prevTouchpad_ && !menuCombo && !touchDrag && g_keyboardFor.empty()) {
            if (menu_.isOpen()) {
                if (clickAct == input::TouchpadAction::GameMenu) {
                    swipeMenu_ = true;
                    XC_LOGI("touchpad %s: game menu", clickSide);
                }
            } else if (!input::isTouchpadButtonAction(clickAct) && clickAct != input::TouchpadAction::None) {
                executeTouchpadAction_(clickAct, clickSide);
            }
        }
        prevTouchpad_ = pad.btnTouchpad;

        // The game gets the buttons through this game's map (Settings >
        // Controller buttons); everything above (the menu's combo, the
        // menu itself) read them as they are.
        input::ControllerState padIn = pad;
        if (touchDrag || clickAct != input::TouchpadAction::View) {
            padIn.btnTouchpad = false;  // held as a mouse button or mapped to a custom touchpad click action
        }
        input::ControllerState sent = input::applyPadMap(padIn, padMap_);
        if (g_syntheticA) sent.btnA = true;
        if (float x = g_syntheticRightX; x != 0.0f) sent.rightStickX = x;
        if (float y = g_syntheticLeftY; y != 0.0f) sent.leftStickY = y;
        if (float sx, sy; sweepStick(platform::nowUs(), sx, sy)) {  // measurements: nothing else on the right stick
            sent.rightStickX = sx;
            sent.rightStickY = sy;
            if (g_sweepL2) sent.triggerL2 = 1.0f;
        }
        // Keep touchInputEnabled=false even when the title loses focus (e.g.
        // Xbox virtual keyboard or Guide overlays). Toggling touch input on
        // mid-stream makes games with touch-mode support such as Genshin Impact
        // abort/restart their opening character-naming cutscene (#757).
        (void)touchEnabled_;
        // The menu and the keyboard have the pad while they are up,
        // and the buttons that closed them until they are let go.
        bool held = pad.dpadUp || pad.dpadDown || pad.dpadLeft || pad.dpadRight || pad.btnA || pad.btnB ||
                    pad.btnX || pad.btnY || pad.btnOptions || pad.btnTouchpad;
        // A menu a USB controller opened is that controller's: player 1 plays on.
        if ((menu_.isOpen() && menuUsbOwner_ < 0) || streamKeyboard_.isOpen() || !g_keyboardFor.empty() || gfnImeOpen_) {
            padReleased_ = false;
        } else if (!held) {
            padReleased_ = true;
        }
        if (!padReleased_ || menuCombo || virtualMouse_ || streamKeyboard_.isOpen() || chordActive) {
            sent = input::ControllerState{};
        }
        else if (!menu_.isOpen() && !touchDrag) {
            if (pad.btnTouchpad && input::isTouchpadButtonAction(clickAct) && clickAct != input::TouchpadAction::View) {
                input::applyTouchpadButtonAction(sent, clickAct);
            }
            if (platform::nowMs() < shortcutPulseUntilMs_) {
                input::applyTouchpadButtonAction(sent, shortcutPulseAction_);
            }
        }
        // The gyro dialog's live test: under the open menu the game keeps L2 and
        // the right stick's gyro push (nothing else), with the dialog's values
        // as they are changed.
        if (menu_.gyroLiveTest() && !gyroCalRunning_) {
            const ui::GyroWheelDialog& d = menu_.gyroDialog();
            if (d.level() != gyroLiveApplied_[0] || d.yawScale() != gyroLiveApplied_[1] || d.pitchScale() != gyroLiveApplied_[2]) {
                gyroLiveApplied_[0] = d.level(), gyroLiveApplied_[1] = d.yawScale(), gyroLiveApplied_[2] = d.pitchScale();
                input::setGyro(gyroMode_, d.level());
                input::setGyroCalibration(d.bias(), d.yawScale() / 100.0f, d.pitchScale() / 100.0f);
            }
            sent = input::ControllerState{};
            sent.triggerL2 = pad.triggerL2;
            sent.rightStickX = pad.rightStickX;
            sent.rightStickY = pad.rightStickY;
        } else {
            gyroLiveApplied_[0] = -1;
        }
        // The game's response being measured: the game gets the sweep's stick
        // and nothing else (L2 down when the gyro is used while aiming); the
        // first button, trigger or stick touched after letting go ends it.
        if (gyroCalRunning_) {
            const bool touched = held || pad.btnL1 || pad.btnR1 || pad.btnL3 || pad.btnR3 || pad.triggerL2 > 0.3f ||
                                 pad.triggerR2 > 0.3f || std::hypot(pad.rawLeftX, pad.rawLeftY) > 0.5f ||
                                 std::hypot(pad.rawRightX, pad.rawRightY) > 0.5f;
            if (!touched) gyroCalSawRelease_ = true;
            const uint64_t nowUs = platform::nowUs();
            float sx = 0, sy = 0;
            if (!menu_.isOpen() || !menu_.gyroCalibrationRunning() || (touched && gyroCalSawRelease_)) {
                finishGyroCalibration_(true);
            } else if (nowUs >= gyroCalStartUs_ && !gyrocal::sweepStickAt((nowUs - gyroCalStartUs_) / 1000, sx, sy)) {
                finishGyroCalibration_(false);
            } else {
                sent = input::ControllerState{};
                sent.rightStickX = sx;
                sent.rightStickY = sy;
                if (gyroMode_ == input::kGyroAiming) sent.triggerL2 = 1.0f;
                gyroCalStickX_ = sx;
                gyroCalStickY_ = sy;
                const int pct = nowUs < gyroCalStartUs_ ? 0 : static_cast<int>((nowUs - gyroCalStartUs_) / 10 / gyrocal::sweepDurationMs());
                if (pct != gyroCalPercent_) gyroCalPercent_ = pct, overlaySeq_ = 0;
            }
        }
        // Touchpad swipe gestures (once per swipe; the games never see the
        // touchpad's touches). In MKB games the touchpad moves the mouse while the menu is closed.
        bool swipeOn = (!mouseKeyboard_ || !touchpadMouse_) || menu_.isOpen();
        if (swipeOn && pad.touching && !pad.btnTouchpad && g_keyboardFor.empty()) {
            if (!swipe_.active) swipe_ = {true, false, pad.touchX, pad.touchY};
            float dx = pad.touchX - swipe_.x, dy = swipe_.y - pad.touchY;  // dy > 0: up
            bool right = dx > 0.30f && std::abs(dy) < 0.30f, up = dy > 0.40f && std::abs(dx) < 0.30f;
            bool left = dx < -0.30f && std::abs(dy) < 0.30f, down = dy < -0.40f && std::abs(dx) < 0.30f;
            if (!swipe_.fired && (up || down || left || right)) {
                input::TouchpadAction act = up ? touchpadShortcuts_.swipeUp
                                          : down ? touchpadShortcuts_.swipeDown
                                          : left ? touchpadShortcuts_.swipeLeft
                                                 : touchpadShortcuts_.swipeRight;
                const char* dirName = up ? "swipe up" : down ? "swipe down" : left ? "swipe left" : "swipe right";
                bool peek = false;
                if (right && !g_playingHome && !menu_.isOpen()) {
                    std::lock_guard<std::mutex> lock(g_settingsMutex);
                    peek = g_settings.sessionPrefs.effective(gameKey_)[PeekGesture] != 0;
                }
                if (peek) {
                    swipe_.fired = true;
                    peekUntilMs_ = platform::nowMs() + 5000;
                    overlaySeq_ = 0;
                }
                if (menu_.isOpen()) {
                    if (act == input::TouchpadAction::GameMenu) {
                        swipe_.fired = true;
                        swipeMenu_ = true;
                        XC_LOGI("touchpad %s: game menu", dirName);
                    }
                } else if (act != input::TouchpadAction::None) {
                    swipe_.fired = true;
                    executeTouchpadAction_(act, dirName);
                    if (platform::nowMs() < shortcutPulseUntilMs_ && padReleased_ && !menuCombo) {
                        input::applyTouchpadButtonAction(sent, shortcutPulseAction_);
                    }
                }
            }
        } else {
            swipe_.active = false;
            if (!pad.touching) swipe_.fired = false;
            else if (pad.btnTouchpad) swipe_.fired = true;
        }
        if (!menu_.isOpen() && !virtualMouse_ && !streamKeyboard_.isOpen()) {
            input::ControllerState vpad0;
            bool vconn0 = false;
            if (virtualGamepadState(0, vpad0, vconn0) && vconn0) {
                input::applyPadSettings(vpad0);
                input::mergePads(sent, vpad0);
                if (vpad0.btnNexus) {
                    sent.btnNexus = true;
                    g_xboxButtonUntil = platform::nowMs() + 250;
                }
            }
            if (g_settings.soloInputRedirect) {
                for (int slot = 1; slot < input::kMaxPads; ++slot) {
                    input::ControllerState auxPad;
                    if (input::pollPad(slot, auxPad)) input::mergePads(sent, auxPad);

                    input::ControllerState auxUsb;
                    if (input::pollUsbPadsFor(slot, auxUsb, menuUsbOwner())) input::mergePads(sent, auxUsb);

                    input::ControllerState auxVpad;
                    bool auxVconn = false;
                    if (virtualGamepadState(slot, auxVpad, auxVconn) && auxVconn) {
                        input::applyPadSettings(auxVpad);
                        input::mergePads(sent, auxVpad);
                    }

                    if (auxPad.btnNexus || auxUsb.btnNexus || auxVpad.btnNexus) {
                        sent.btnNexus = true;
                        g_xboxButtonUntil = platform::nowMs() + 250;
                    }
                }
            }
        }
        if (platform::nowMs() < g_xboxButtonUntil) sent.btnNexus = true;
        g_player->sendInput(sent);
        if (g_player->titleFocused()) noteLoftHostInput(sent);
        // The keyboard as another player's controller (Settings): its own
        // slot, announced like a pad; no native mouse and keyboard then.
        // Keys 2-4: that player's controller. With that player's own pad
        // connected the two add up (below); alone, the keyboard is announced
        // in the slot by itself.
        int kbSlot = keyboardPadSlot(kbm_.keyboard || kbm_.mouse);
        if (kbSlot == 1 && loftRemoteP2Active()) kbSlot = -1;
        kbPad_ = input::ControllerState{};
        if (kbSlot >= 0 && !menu_.isOpen()) input::keyboardAsGamepad(kbm_, mouseStick_, kbPad_, platform::nowMs(), keyMap_);
        int alone = kbSlot >= 0 && !input::padConnected(kbSlot) ? kbSlot : -1;
        if (alone != kbSlotAttached_) {
            if (kbSlotAttached_ >= 0 && !input::padConnected(kbSlotAttached_)) g_player->setPadConnected(kbSlotAttached_, false);
            if (alone >= 0) g_player->setPadConnected(alone, true);
            kbSlotAttached_ = alone;
        }
        if (alone >= 0) {
            g_player->sendInput(kbPad_, alone);  // all released while the app's menu is open
        } else if (kbSlot >= 0) {
            // Added to that player's pad in the loop below.
        }
        if (kbSlot >= 0 && !menu_.isOpen()) {
            input::KbmInput combined = touchKbm;
            combined.dx += ctrlKbm.dx;
            combined.dy += ctrlKbm.dy;
            combined.wheel += ctrlKbm.wheel;
            combined.buttons |= ctrlKbm.buttons;
            combined.moved |= ctrlKbm.moved;
            combined.keys = ctrlKbm.keys;
            for (const auto& k : combined.keys) {
                auto at = std::find(keysInGame_.begin(), keysInGame_.end(), k.vk);
                if (k.pressed && at == keysInGame_.end()) keysInGame_.push_back(k.vk);
                if (!k.pressed && at != keysInGame_.end()) keysInGame_.erase(at);
            }
            if (combined.moved || !combined.keys.empty()) g_player->sendKbm(combined);
        } else if (!menu_.isOpen()) {
        // USB keyboard and mouse (plus the touchpad / virtual controller mouse):
        // straight to the game while the app's menu is closed; F12 is the app's.
            input::KbmInput toGame = kbm_;
            toGame.keys.erase(std::remove_if(toGame.keys.begin(), toGame.keys.end(),
                                             [](const input::KeyEvent& k) { return k.vk == input::kVkAppMenu || k.vk == 0x24 || k.vk == input::kVkAndroidBack; }),
                              toGame.keys.end());
            for (const auto& k : ctrlKbm.keys) toGame.keys.push_back(k);
            for (const auto& k : toGame.keys) {
                auto at = std::find(keysInGame_.begin(), keysInGame_.end(), k.vk);
                if (k.pressed && at == keysInGame_.end()) keysInGame_.push_back(k.vk);
                if (!k.pressed && at != keysInGame_.end()) keysInGame_.erase(at);
            }
            toGame.dx += touchKbm.dx + ctrlKbm.dx;
            toGame.dy += touchKbm.dy + ctrlKbm.dy;
            toGame.wheel += touchKbm.wheel + ctrlKbm.wheel;
            toGame.buttons |= touchKbm.buttons | ctrlKbm.buttons;
            toGame.moved |= touchKbm.moved || ctrlKbm.moved;
            g_player->sendKbm(toGame);
        } else if (!keysInGame_.empty() || touchKbm.moved || ctrlKbm.moved || !ctrlKbm.keys.empty()) {
            // The menu opened with keys or a touchpad/controller mouse button down: let go of them.
            input::KbmInput release = touchKbm;
            release.dx += ctrlKbm.dx;
            release.dy += ctrlKbm.dy;
            release.wheel += ctrlKbm.wheel;
            release.buttons |= ctrlKbm.buttons;
            release.moved |= ctrlKbm.moved;
            release.keys = ctrlKbm.keys;
            for (uint8_t vk : keysInGame_) {
                const bool already = std::any_of(release.keys.begin(), release.keys.end(),
                                                 [vk](const input::KeyEvent& k) { return k.vk == vk && !k.pressed; });
                if (!already) release.keys.push_back({vk, false});
            }
            keysInGame_.clear();
            g_player->sendKbm(release);
        }
        // The other players' controllers, straight to the game.
        for (int i = 1; i < input::kMaxPads; ++i) {
            if (i == 1 && loftRemoteP2Active()) {
                if (!padAttached_[i]) {
                    g_player->setPadConnected(i, true);
                    padAttached_[i] = true;
                }
                padUsbOnly_[i] = false;
                g_player->sendInput(loftRemoteP2State(), i);
                continue;
            }
            input::ControllerState other;
            bool on = input::pollPad(i, other);
            const bool padOn = on;
            input::ControllerState vpad;
            bool vconn = false;
            if (virtualGamepadState(i, vpad, vconn) && vconn) {
                input::applyPadSettings(vpad);
                if (on) {
                    input::mergePads(other, vpad);
                } else {
                    other = vpad;
                    on = true;
                }
            }
            // USB pads playing as this player (pad_usb.h); theirs goes to the
            // app's menu while it is open.
            input::ControllerState usb;
            const bool usbOn = input::pollUsbPadsFor(i, usb, menuUsbOwner());
            if (usbOn && menu_.isOpen() && menuUsbOwner_ < 0) usb = input::ControllerState{};
            if (usbOn) {
                if (on) input::mergePads(other, usb);
                else other = usb;
                on = true;
            }
            // A USB pad alone: the app told of it as it came (app_core.cpp).
            const bool usbOnly = usbOn && !padOn && !vconn;
            if (on) other = input::applyPadMap(other, padMap_);  // the same map as player 1's (the keys keep theirs)
            if (on && i == kbSlot) input::mergePads(other, kbPad_);  // the keyboard plays with this player's pad
            if (!g_settings.soloInputRedirect) {
                if (on != padAttached_[i]) {
                    const bool quiet = on ? usbOnly : padUsbOnly_[i];
                    padAttached_[i] = on;
                    g_player->setPadConnected(i, on);
                    std::string who = std::to_string(i + 1);
                    std::string name = input::padUserName(i);
                    if (!name.empty()) who += " (" + name + ")";
                    else if (vconn && !input::padConnected(i)) who += " (Web Gamepad)";
                    // The PS5 user's name on the TV, not in the log.
                    if (!quiet)
                        platform::notify(ui::trf(on ? ui::Str::PadConnected : ui::Str::PadDisconnected, who),
                                         std::string("controller ") + std::to_string(i + 1) +
                                             (on ? " connected" : " disconnected"));
                }
                padUsbOnly_[i] = on && usbOnly;
                if (on && platform::nowMs() < xboxUntil_[i]) other.btnNexus = true;
                if (on) g_player->sendInput(other, i);
            } else {
                if (padAttached_[i]) {
                    padAttached_[i] = false;
                    g_player->setPadConnected(i, false);
                }
                padUsbOnly_[i] = on && usbOnly;
            }
        }
        // The window holds the mouse while the keyboard and mouse go to the
        // game (natively, or as a player's controller): not with the app's
        // menu (or a system keyboard) up, nor while another window has the
        // focus (the desktop shell lets go of it at once then). A no-op on
        // the PS5.
        setMouseCaptured_((kbm_.keyboard || kbm_.mouse) && !menu_.isOpen() && !streamKeyboard_.isOpen() &&
                          g_keyboardFor.empty() && !gfnImeOpen_ && shell::hasFocus());
    } else {
        setMouseCaptured_(false);
    }
    // The overlay: the menu, else the statistics line, redrawn when
    // the numbers or the menu change.
    uint32_t seq = g_infoSeq;
    if (deband_ == 3 && seq != debandSeq_) {
        // Auto block smoothing, fed once a second (auto_deband.h).
        debandSeq_ = seq;
        double mbps;
        {
            std::lock_guard<std::mutex> infoLock(g_infoMutex);
            mbps = g_streamInfo.mbps;
        }
        if (autoDeband_.update(mbps)) {
            int level = autoDeband_.level();
            applyDeband_();
            menu_.setDebandInUse(level);
            overlaySeq_ = 0;
            XC_LOGI("block smoothing auto: %s at %.1f Mbps", level == 2 ? "high" : level == 1 ? "low" : "off", mbps);
        }
    }
    uint64_t nowMs = platform::nowMs();
    if (menu_.isOpen() && menu_.isTriggerDialogOpen()) {
        const auto& td = menu_.triggerDialog();
        input::setTriggerFeel(td.strength(), td.hz(), td.resistance(), td.pulses(), td.profile());
        input::setTriggerLogging(true);
        input::setTriggerRumble(static_cast<uint8_t>(std::lround(nav.l2Analog * 255)),
                                static_cast<uint8_t>(std::lround(nav.r2Analog * 255)), 500);
        triggerTesting_ = true;
    } else if (triggerTesting_) {
        input::setTriggerLogging(false);
        input::setTriggerRumble(0, 0, 0);
        triggerTesting_ = false;
    }
    if (menu_.isOpen() && menu_.isStickDialogOpen()) {
        const auto& sd = menu_.stickDialog();
        input::setDeadzone(sd.deadzoneLeft() / 100.0f, sd.deadzoneRight() / 100.0f);
    }
    bool physicalPadConnected = false;
    uint64_t lastPhysicalMs = 0;
    for (int i = 0; i < input::kMaxPads; ++i) {
        if (input::padConnected(i) || !input::usbPadNameFor(i).empty()) physicalPadConnected = true;
        uint64_t a1 = input::padActiveAt(i);
        uint64_t a2 = input::usbPadActiveAt(i);
        if (a1 > lastPhysicalMs) lastPhysicalMs = a1;
        if (a2 > lastPhysicalMs) lastPhysicalMs = a2;
    }
#if defined(XC_PLATFORM_MOBILE)
    for (const auto& k : kbm_.keys) {
        if (k.pressed) {
            lastPhysicalMs = nowMs;
            physicalPadConnected = true;
            break;
        }
    }
#endif
#if defined(XC_PLATFORM_MOBILE)
    bool physicalPadActive = (lastPhysicalMs > 0 && nowMs >= lastPhysicalMs && (nowMs - lastPhysicalMs < 3000));
    touchOverlay_.update(nowMs, physicalPadConnected, physicalPadActive, lastPhysicalMs);
    bool touchOverlayVisible = touchOverlay_.isVisible() && !streamKeyboard_.isOpen();
    bool touchOverlayDirty = touchOverlay_.isDirty();
    bool touchVisibilityChanged = (touchOverlayVisible != lastTouchOverlayVisible_);
    bool touchRedraw = !menu_.isOpen() && !streamKeyboard_.isOpen() &&
                      (touchVisibilityChanged || (touchOverlayVisible && touchOverlayDirty && (nowMs - lastTouchOverlayRedrawMs_ >= 16)));
#else
    (void)physicalPadConnected;
    (void)lastPhysicalMs;
    bool touchOverlayVisible = false;
    bool touchRedraw = false;
#endif
    bool dialogOpen = menu_.isGyroDialogOpen() || menu_.isStickDialogOpen() || menu_.isTriggerDialogOpen();
    // Dirty-driven menu redraw: avoid 25-60 Hz full CPU menu re-rasterization and Vulkan
    // staging uploads while the in-game menu is idle (saves ~30 FPS on mobile/console).
    // Only poll periodically for interactive tester dialogs, gyro calibration, live gyro test,
    // or an active unmuted microphone meter.
    const bool micMeterActive = menu_.isOpen() && !dialogOpen && g_player && g_player->micEnabled() &&
                                !g_player->micMuted() && !g_player->isMicHardwareMuted();
#if defined(XC_PLATFORM_MOBILE)
    constexpr uint64_t kDialogIntervalMs = 33;
#else
    constexpr uint64_t kDialogIntervalMs = 16;
#endif
    bool menuRedraw = false;
    if (menu_.isOpen() && !gyroCalRunning_) {
        if (menu_.gyroLiveTest()) {
            menuRedraw = (nowMs - lastMenuRedrawMs_ >= 100);
        } else if (dialogOpen) {
            menuRedraw = (nowMs - lastMenuRedrawMs_ >= kDialogIntervalMs);
        } else if (menu_.isGyroCalibrating()) {
            menuRedraw = (nowMs - lastMenuRedrawMs_ >= 50);
        } else if (micMeterActive) {
            menuRedraw = (nowMs - lastMenuRedrawMs_ >= 250);
        }
    }
    bool statsRedraw = showStats_ && !menu_.isOpen() && (menu_.statsMask() != 0) && (nowMs - lastStatsRedrawMs_ >= 200);
    // Build resolution switch progress banner (visible both inside StreamMenu and as a top-center overlay).
    ui::StreamMenu::ProgressBanner resBanner;
    const auto formatResLabel = [&](const std::string& alias) -> std::string {
        if (alias == "720") return "720p";
        if (alias == "1080HQ") return "1080p HQ";
        if (alias == "1440") return "1440p";
        return "1080p";
    };
    if (pendingResApply_ && !isGfnStream_) {
        const std::string targetLbl = streamResolution_ == 1 ? "720p"
                                    : streamResolution_ == 4 ? "1080p HQ"
                                    : streamResolution_ == 2 ? ((pendingResAllow1440_ || g_playingHome) ? "1440p" : "1080p HQ")
                                                             : "1080p";
        resBanner.active = true;
        resBanner.progress = 0.05f;
        resBanner.title = ui::trf(ui::Str::ResSwitchingTitle, targetLbl);
        resBanner.subtitle = ui::tr(ui::Str::ResSwitchAdjusting);
    } else if (g_player && !isGfnStream_) {
        const auto rs = g_player->resolutionSwitchStatus();
        if (rs.active) {
            resBanner.active = true;
            resBanner.completed = rs.completed;
            resBanner.progress = rs.progress;
            const std::string targetLbl = formatResLabel(rs.targetAlias);
            if (rs.completed) {
                resBanner.title = ui::trf(ui::Str::ResSwitchDoneTitle, targetLbl);
                resBanner.subtitle = ui::tr(ui::Str::ResSwitchDoneSub);
            } else {
                resBanner.title = ui::trf(ui::Str::ResSwitchingTitle, targetLbl);
                resBanner.subtitle = rs.reloading      ? ui::tr(ui::Str::ResSwitchReconnectingHq)
                                   : rs.waitingServer  ? ui::tr(ui::Str::ResSwitchWaitingServer)
                                                       : ui::tr(ui::Str::ResSwitchAdjusting);
            }
        }
    }
    menu_.setResolutionProgress(resBanner);
    bool resSwitchRedraw = (resBanner.active != lastResSwitchActive_) ||
                           (resBanner.active && (nowMs - lastResSwitchRedrawMs_ >= 50));

    // A desktop's toasts take the overlay while they last (the menu still
    // comes first); the PS5's notifications are the system's.
    uint64_t toasts = platform::toastsEnabled() ? platform::toasts().version(nowMs) : 0;
    if (peekUntilMs_ && nowMs >= peekUntilMs_) {
        peekUntilMs_ = 0;
        overlaySeq_ = 0;
    }
    if (overlaySeq_ != seq + 1 || menuRedraw || statsRedraw || touchRedraw || resSwitchRedraw || toasts != toastsShown_) {
        overlaySeq_ = seq + 1;
        toastsShown_ = toasts;
        lastResSwitchActive_ = resBanner.active;
        if (resSwitchRedraw) lastResSwitchRedrawMs_ = nowMs;
        if (!menu_.isOpen()) {
            lastTouchOverlayVisible_ = touchOverlayVisible;
        }
        if (menuRedraw) lastMenuRedrawMs_ = nowMs;
        if (statsRedraw) lastStatsRedrawMs_ = nowMs;
        if (touchRedraw) {
            lastTouchOverlayRedrawMs_ = nowMs;
            touchOverlay_.clearDirty();
        }
        ui::StreamInfo info;
        {
            std::lock_guard<std::mutex> infoLock(g_infoMutex);
            info = g_streamInfo;
        }
        std::vector<float> jitter;
        if (g_player) g_player->getRecentNetworkJitter(jitter);
        if (!jitter.empty()) {
            info.frametimes = jitter;
            menu_.setFrametimes(jitter);
        } else if (!info.frametimes.empty()) {
            menu_.setFrametimes(info.frametimes);
        }
        SessionChoices style = defaultSession;
        int64_t timerSeconds = -1;
        bool showSessionTimer = false;
        if (!menu_.isOpen() && !g_playingHome) {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            style = g_settings.sessionPrefs.effective(gameKey_);
            timerSeconds = info.sessionLeft >= 0 ? info.sessionLeft : info.sessionElapsed;
            showSessionTimer = timerSeconds >= 0 &&
                ((peekUntilMs_ && style[PeekGesture]) || style[ShowClock] == ClockWholeSession ||
                 timerVisible(info.sessionLeft, style[ShowClock]));
        }

        const auto timerPosition = [&](const ui::Canvas& timer) {
            const int pos = style[ClockPosition];
            const int w = timer.width(), h = timer.height();
            const int x = pos % 3 == 0 ? 32 : pos % 3 == 1 ? (int(display::kWidth) - w) / 2
                                                           : int(display::kWidth) - 32 - w;
            const int y = pos < 3 ? 28 : int(display::kHeight) - 28 - h;
            return ui::Rect{x, y, w, h};
        };
        const auto blit = [](ui::Canvas& dst, const ui::Canvas& src, int x, int y, int alpha) {
            dst.drawCanvas(src, x, y, static_cast<uint8_t>(std::clamp(alpha, 0, 255)));
        };
        const int timerOpacity = (style[ClockOpacity] + 1) * 255 / 4;
        const bool stats = showStats_ && seq && menu_.hasVisibleStats(info);
        const bool warning = info.degraded || info.wifiHoldNow;
        const auto renderOther = [&](ui::Canvas& dst) {
            if (stats) menu_.renderStats(dst, info);
            else menu_.renderWarning(dst, info.wifiHoldNow && !info.degraded);
        };
        const auto otherPosition = [&](const ui::Canvas& panel) {
            return ui::Rect{stats ? ui::StreamMenu::kStatsX : ui::StreamMenu::kWarnRight - panel.width(),
                            stats ? ui::StreamMenu::kStatsY : ui::StreamMenu::kWarnY, panel.width(), panel.height()};
        };
        const auto overlaps = [](ui::Rect a, ui::Rect b) {
            return a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0 && a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
        };
        if (menu_.isOpen()) {
            menu_.update(nowMs);
            float micLvl = g_player ? g_player->micLevel() : 0.0f;
            bool micMuted = g_player ? (!g_player->micEnabled() || g_player->micMuted() || g_player->isMicHardwareMuted()) : false;
            menu_.setMicLevel(micLvl);
            menu_.setMicMuted(micMuted);
            if (gyroCalRunning_) {
                // The picture must stay clear for the measurement: a line at the top only.
                ui::renderToastPanel(
                    overlayCanvas_, fonts_,
                    {ui::trf(ui::Str::GyroAutoCalRunning, std::to_string(std::clamp(gyroCalPercent_, 0, 100)))});
                display::setOverlay(overlayCanvas_.data(), (static_cast<int>(display::kWidth) - overlayCanvas_.width()) / 2,
                                    28, overlayCanvas_.width(), overlayCanvas_.height(), 235);
            } else if (menu_.gyroLiveTest()) {
                overlayCanvas_.reset(ui::GyroWheelDialog::kCompactW, ui::GyroWheelDialog::kCompactH);
                menu_.drawGyroCompact(overlayCanvas_);
                display::setOverlay(overlayCanvas_.data(), static_cast<int>(display::kWidth) - overlayCanvas_.width() - 40,
                                    150, overlayCanvas_.width(), overlayCanvas_.height(), 225);
            } else if (menu_.isGyroDialogOpen()) {
                overlayCanvas_.reset(display::kWidth, display::kHeight);
                menu_.drawGyroDialog(overlayCanvas_);
                display::setOverlay(overlayCanvas_.data(), 0, 0, overlayCanvas_.width(), overlayCanvas_.height(), 245);
            } else if (menu_.isStickDialogOpen()) {
                overlayCanvas_.reset(display::kWidth, display::kHeight);
                menu_.drawStickDialog(overlayCanvas_);
                display::setOverlay(overlayCanvas_.data(), 0, 0, overlayCanvas_.width(), overlayCanvas_.height(), 245);
            } else if (menu_.isTriggerDialogOpen()) {
                overlayCanvas_.reset(display::kWidth, display::kHeight);
                menu_.drawTriggerDialog(overlayCanvas_);
                display::setOverlay(overlayCanvas_.data(), 0, 0, overlayCanvas_.width(), overlayCanvas_.height(), 245);
            } else {
                menu_.renderMenu(overlayCanvas_, info);
                display::setOverlay(overlayCanvas_.data(), ui::StreamMenu::kMenuX, ui::StreamMenu::kMenuY,
                                    overlayCanvas_.width(), overlayCanvas_.height(), 235);
                // A capture of the game menu as drawn, asked for from outside (the file menu.req
                // appears in the data folder): menu_now.ppm, to check its layout on the console.
                static uint64_t menuReqCheckedAt = 0;
                if (diagFilePollingEnabled() && nowMs - menuReqCheckedAt >= 500) {
                    menuReqCheckedAt = nowMs;
                    const std::string req = platform::dataDir() + "/menu.req";
                    std::string unused;
                    if (platform::readFile(req, unused)) {
                        std::remove(req.c_str());
                        std::string ppm = "P6\n" + std::to_string(overlayCanvas_.width()) + " " +
                                          std::to_string(overlayCanvas_.height()) + "\n255\n";
                        const size_t n = static_cast<size_t>(overlayCanvas_.width()) * overlayCanvas_.height();
                        ppm.reserve(ppm.size() + n * 3);
                        for (size_t i = 0; i < n; ++i) {
                            const uint32_t px = overlayCanvas_.data()[i];
                            ppm += static_cast<char>(px & 0xFF), ppm += static_cast<char>((px >> 8) & 0xFF),
                                ppm += static_cast<char>((px >> 16) & 0xFF);
                        }
                        XC_LOGI("menu snapshot: %s",
                                platform::writeFileAtomic(platform::dataDir() + "/menu_now.ppm", ppm) ? "ok" : "failed");
                    }
                }
            }
        } else if (streamKeyboard_.isOpen()) {
            streamKeyboard_.render(overlayCanvas_);
            display::setOverlay(overlayCanvas_.data(), ui::StreamKeyboard::kX, streamKeyboard_.posY(),
                                overlayCanvas_.width(), overlayCanvas_.height(), 245);
#if defined(XC_PLATFORM_MOBILE)
        } else if (touchOverlayVisible) {
            if (touchCanvas_.width() != static_cast<int>(display::kWidth) ||
                touchCanvas_.height() != static_cast<int>(display::kHeight)) {
                touchCanvas_.reset(static_cast<int>(display::kWidth), static_cast<int>(display::kHeight));
            } else {
                touchCanvas_.clearTransparent();
            }
            touchOverlay_.render(touchCanvas_);
            touchOverlay_.clearDirty();
            if (isGfnStream_ || mouseKeyboard_) {
                // Clean translucent vector keyboard icon without a dark solid background
                const ui::Rect kbIconRect{80, 28, 60, 52};
                const float kbAlpha = std::max(0.75f, touchOverlay_.opacity());
                ui::TouchPadOverlay::drawKeyboardIcon(touchCanvas_, kbIconRect, kbAlpha);
            }
            const ui::Rect pullTab{0, 28, (isGfnStream_ || mouseKeyboard_) ? 144 : 68, 52};
            ui::Rect occupied{};
            if (resBanner.active) {
                ui::renderProgressPanel(auxCanvas1_, fonts_, resBanner.title, resBanner.subtitle,
                                        resBanner.progress, resBanner.completed);
                occupied = {(int(display::kWidth) - auxCanvas1_.width()) / 2, 28, auxCanvas1_.width(), auxCanvas1_.height()};
                if (overlaps(occupied, pullTab)) occupied.y = pullTab.y + pullTab.h + 8;
                blit(touchCanvas_, auxCanvas1_, occupied.x, occupied.y, 242);
                if (stats || warning) {
                    renderOther(auxCanvas2_);
                    if (auxCanvas2_.width() > 0 && auxCanvas2_.height() > 0) {
                        auto otherPos = otherPosition(auxCanvas2_);
                        if (overlaps(otherPos, pullTab)) otherPos.x = pullTab.x + pullTab.w + 12;
                        if (overlaps(otherPos, occupied)) otherPos.y = occupied.y + occupied.h + 8;
                        blit(touchCanvas_, auxCanvas2_, otherPos.x, otherPos.y, 200);
                    }
                }
            } else if (auto shown = toasts ? platform::toasts().visible(nowMs) : std::vector<std::string>(); !shown.empty()) {
                ui::renderToastPanel(auxCanvas1_, fonts_, shown);
                occupied = {(int(display::kWidth) - auxCanvas1_.width()) / 2, 28, auxCanvas1_.width(), auxCanvas1_.height()};
                blit(touchCanvas_, auxCanvas1_, occupied.x, occupied.y, 235);
            } else if (stats || warning) {
                renderOther(auxCanvas1_);
                if (auxCanvas1_.width() > 0 && auxCanvas1_.height() > 0) {
                    occupied = otherPosition(auxCanvas1_);
                    if (overlaps(occupied, pullTab)) occupied.x = pullTab.x + pullTab.w + 12;
                    blit(touchCanvas_, auxCanvas1_, occupied.x, occupied.y, 200);
                }
            }
            if (showSessionTimer) {
                menu_.renderTimer(auxCanvas3_, style, timerSeconds, info.sessionLeft < 0);
                auto pos = timerPosition(auxCanvas3_);
                if (overlaps(pos, pullTab)) pos.x = pullTab.x + pullTab.w + 6;
                if (overlaps(pos, occupied)) pos.y = occupied.y + occupied.h + 6;
                blit(touchCanvas_, auxCanvas3_, pos.x, pos.y, timerOpacity);
            }
            display::setOverlay(touchCanvas_.data(), 0, 0, touchCanvas_.width(), touchCanvas_.height(), 255);
        } else if (platform::hasTouchscreen()) {
            // Compact mobile HUD when the virtual gamepad is hidden (e.g., Bluetooth controller):
            // avoid clearing/uploading an 8.3 MB 1920x1080 canvas for a small top-left strip.
            const int stripW = (isGfnStream_ || mouseKeyboard_) ? 148 : 72;
            static ui::Canvas mobileStrip(148, 84);
            if (mobileStrip.width() != stripW || mobileStrip.height() != 84) {
                mobileStrip.reset(stripW, 84);
            } else {
                mobileStrip.clearTransparent();
            }
            touchOverlay_.drawPullTab(mobileStrip, 0.35f);
            if (isGfnStream_ || mouseKeyboard_) {
                const ui::Rect kbIconRect{80, 28, 60, 52};
                ui::TouchPadOverlay::drawKeyboardIcon(mobileStrip, kbIconRect, 0.65f);
            }
            const ui::Rect pullTab{0, 28, (isGfnStream_ || mouseKeyboard_) ? 144 : 68, 52};
            struct Layer { const ui::Canvas* canvas; ui::Rect rect; int alpha; };
            std::vector<Layer> layers;
            layers.reserve(4);
            layers.push_back({&mobileStrip, ui::Rect{0, 0, mobileStrip.width(), mobileStrip.height()}, 255});
            ui::Rect occupied{};
            if (resBanner.active) {
                ui::renderProgressPanel(auxCanvas1_, fonts_, resBanner.title, resBanner.subtitle,
                                        resBanner.progress, resBanner.completed);
                occupied = {(int(display::kWidth) - auxCanvas1_.width()) / 2, 28, auxCanvas1_.width(), auxCanvas1_.height()};
                if (overlaps(occupied, pullTab)) occupied.y = pullTab.y + pullTab.h + 8;
                layers.push_back({&auxCanvas1_, occupied, 242});
                if (stats || warning) {
                    renderOther(auxCanvas2_);
                    if (auxCanvas2_.width() > 0 && auxCanvas2_.height() > 0) {
                        auto otherPos = otherPosition(auxCanvas2_);
                        if (overlaps(otherPos, pullTab)) otherPos.x = pullTab.x + pullTab.w + 12;
                        if (overlaps(otherPos, occupied)) otherPos.y = occupied.y + occupied.h + 8;
                        layers.push_back({&auxCanvas2_, otherPos, 200});
                    }
                }
            } else if (auto shown = toasts ? platform::toasts().visible(nowMs) : std::vector<std::string>(); !shown.empty()) {
                ui::renderToastPanel(auxCanvas1_, fonts_, shown);
                occupied = {(int(display::kWidth) - auxCanvas1_.width()) / 2, 28, auxCanvas1_.width(), auxCanvas1_.height()};
                layers.push_back({&auxCanvas1_, occupied, 235});
            } else if (stats || warning) {
                renderOther(auxCanvas1_);
                if (auxCanvas1_.width() > 0 && auxCanvas1_.height() > 0) {
                    occupied = otherPosition(auxCanvas1_);
                    if (overlaps(occupied, pullTab)) occupied.x = pullTab.x + pullTab.w + 12;
                    layers.push_back({&auxCanvas1_, occupied, 200});
                }
            }
            if (showSessionTimer) {
                menu_.renderTimer(auxCanvas3_, style, timerSeconds, info.sessionLeft < 0);
                auto pos = timerPosition(auxCanvas3_);
                if (overlaps(pos, pullTab)) pos.x = pullTab.x + pullTab.w + 6;
                if (overlaps(pos, occupied)) pos.y = occupied.y + occupied.h + 6;
                layers.push_back({&auxCanvas3_, pos, timerOpacity});
            }
            if (layers.size() == 1) {
                display::setOverlay(mobileStrip.data(), 0, 0, mobileStrip.width(), mobileStrip.height(), 255);
            } else {
                int minX = layers[0].rect.x, minY = layers[0].rect.y;
                int maxX = layers[0].rect.x + layers[0].rect.w, maxY = layers[0].rect.y + layers[0].rect.h;
                for (size_t i = 1; i < layers.size(); ++i) {
                    minX = std::min(minX, layers[i].rect.x);
                    minY = std::min(minY, layers[i].rect.y);
                    maxX = std::max(maxX, layers[i].rect.x + layers[i].rect.w);
                    maxY = std::max(maxY, layers[i].rect.y + layers[i].rect.h);
                }
                overlayCanvas_.reset(maxX - minX, maxY - minY);
                for (const auto& l : layers) {
                    blit(overlayCanvas_, *l.canvas, l.rect.x - minX, l.rect.y - minY, l.alpha);
                }
                display::setOverlay(overlayCanvas_.data(), minX, minY, overlayCanvas_.width(), overlayCanvas_.height(), 255);
            }
#endif
        } else if (resBanner.active) {
            ui::renderProgressPanel(auxCanvas1_, fonts_, resBanner.title, resBanner.subtitle,
                                    resBanner.progress, resBanner.completed);
            ui::Rect progPos{(static_cast<int>(display::kWidth) - auxCanvas1_.width()) / 2, 28,
                             auxCanvas1_.width(), auxCanvas1_.height()};
            if (stats || warning || showSessionTimer) {
                struct Layer { const ui::Canvas* canvas; ui::Rect rect; int alpha; };
                std::vector<Layer> layers;
                layers.reserve(3);
                layers.push_back({&auxCanvas1_, progPos, 242});
                if (stats || warning) {
                    renderOther(auxCanvas2_);
                    if (auxCanvas2_.width() > 0 && auxCanvas2_.height() > 0) {
                        auto panel = otherPosition(auxCanvas2_);
                        if (overlaps(panel, progPos)) {
                            panel.y = progPos.y + progPos.h + 8;
                        }
                        layers.push_back({&auxCanvas2_, panel, 200});
                    }
                }
                if (showSessionTimer) {
                    menu_.renderTimer(auxCanvas3_, style, timerSeconds, info.sessionLeft < 0);
                    auto pos = timerPosition(auxCanvas3_);
                    for (const auto& l : layers) {
                        if (overlaps(pos, l.rect)) {
                            pos.y = l.rect.y + l.rect.h + 8;
                        }
                    }
                    layers.push_back({&auxCanvas3_, pos, timerOpacity});
                }
                int minX = layers[0].rect.x, minY = layers[0].rect.y;
                int maxX = layers[0].rect.x + layers[0].rect.w, maxY = layers[0].rect.y + layers[0].rect.h;
                for (size_t i = 1; i < layers.size(); ++i) {
                    minX = std::min(minX, layers[i].rect.x);
                    minY = std::min(minY, layers[i].rect.y);
                    maxX = std::max(maxX, layers[i].rect.x + layers[i].rect.w);
                    maxY = std::max(maxY, layers[i].rect.y + layers[i].rect.h);
                }
                overlayCanvas_.reset(maxX - minX, maxY - minY);
                for (const auto& l : layers) {
                    blit(overlayCanvas_, *l.canvas, l.rect.x - minX, l.rect.y - minY, l.alpha);
                }
                display::setOverlay(overlayCanvas_.data(), minX, minY, overlayCanvas_.width(), overlayCanvas_.height(), 255);
            } else {
                display::setOverlay(auxCanvas1_.data(), progPos.x, progPos.y, progPos.w, progPos.h, 242);
            }
        } else if (auto shown = toasts ? platform::toasts().visible(nowMs) : std::vector<std::string>(); !shown.empty()) {
            ui::renderToastPanel(overlayCanvas_, fonts_, shown);
            display::setOverlay(overlayCanvas_.data(), (static_cast<int>(display::kWidth) - overlayCanvas_.width()) / 2,
                                28, overlayCanvas_.width(), overlayCanvas_.height(), 235);
        } else if (showSessionTimer) {
            menu_.renderTimer(auxCanvas1_, style, timerSeconds, info.sessionLeft < 0);
            auto pos = timerPosition(auxCanvas1_);
            if (stats || warning) {
                renderOther(auxCanvas2_);
                if (auxCanvas2_.width() > 0 && auxCanvas2_.height() > 0) {
                    const auto panel = otherPosition(auxCanvas2_);
                    // Keep a compact upload while telemetry is visible, even if the timer is set to the opposite corner.
                    const int width = std::max(pos.x + pos.w, panel.x + panel.w) - std::min(pos.x, panel.x);
                    const int height = std::max(pos.y + pos.h, panel.y + panel.h) - std::min(pos.y, panel.y);
                    if (overlaps(pos, panel) || width * height > int(display::kWidth * display::kHeight / 4)) {
                        pos.x = stats ? panel.x : panel.x + panel.w - pos.w;
                        pos.y = panel.y + panel.h + 6;
                    }
                    const int x = std::min(pos.x, panel.x), y = std::min(pos.y, panel.y);
                    overlayCanvas_.reset(std::max(pos.x + pos.w, panel.x + panel.w) - x,
                                         std::max(pos.y + pos.h, panel.y + panel.h) - y);
                    blit(overlayCanvas_, auxCanvas2_, panel.x - x, panel.y - y, 200);
                    blit(overlayCanvas_, auxCanvas1_, pos.x - x, pos.y - y, timerOpacity);
                    display::setOverlay(overlayCanvas_.data(), x, y, overlayCanvas_.width(), overlayCanvas_.height(), 255);
                } else {
                    display::setOverlay(auxCanvas1_.data(), pos.x, pos.y, pos.w, pos.h, timerOpacity);
                }
            } else {
                display::setOverlay(auxCanvas1_.data(), pos.x, pos.y, pos.w, pos.h, timerOpacity);
            }
        } else if (stats || warning) {
            renderOther(overlayCanvas_);
            if (overlayCanvas_.width() > 0 && overlayCanvas_.height() > 0) {
                auto pos = otherPosition(overlayCanvas_);
                if (platform::hasTouchscreen()) {
                    const ui::Rect pullTab{0, 28, (isGfnStream_ || mouseKeyboard_) ? 144 : 68, 52};
                    if (overlaps(pos, pullTab)) pos.x = pullTab.x + pullTab.w + 12;
                }
                display::setOverlay(overlayCanvas_.data(), pos.x, pos.y, pos.w, pos.h, 200);
            } else {
                display::setOverlay(nullptr, 0, 0, 0, 0, 0);
            }
        } else if (platform::hasTouchscreen()) {
            static ui::Canvas pullTab(72, 84);
            pullTab.clearTransparent();
            touchOverlay_.drawPullTab(pullTab, 0.35f);
            display::setOverlay(pullTab.data(), 0, 0, pullTab.width(), pullTab.height(), 255);
        } else {
            display::setOverlay(nullptr, 0, 0, 0, 0, 0);
        }
        overlayShown_ = true;
    }
}

void StreamScreen::startGyroCalibration_() {
    if (!g_player || gyroCalRunning_) return;
    gyroCalRecording_.clear();
    gyroCalRecording_.reserve(static_cast<size_t>(gyrocal::sweepDurationMs()) * 62 / 1000 + 64);
    gyroCalStickX_ = gyroCalStickY_ = 0.0f;
    gyroCalStartUs_ = platform::nowUs() + 400000;  // the button that started it let go first
    gyroCalSawRelease_ = false;
    gyroCalPercent_ = -1;
    gyroCalRunning_ = true;
    g_player->setFrameTap([this](const uint8_t* luma, int stride, int width, int height, uint64_t us) {
        if (us < gyroCalStartUs_) return;
        gyroCalRecording_.add(luma, stride, width, height, us, gyroCalStickX_.load(std::memory_order_relaxed),
                              gyroCalStickY_.load(std::memory_order_relaxed));
    });
    overlaySeq_ = 0;
    XC_LOGI("gyro calibration: sweep started (%u ms, L2 %s)", gyrocal::sweepDurationMs(),
            gyroMode_ == input::kGyroAiming ? "held" : "not held");
}

void StreamScreen::finishGyroCalibration_(bool cancelled) {
    if (!gyroCalRunning_) return;
    gyroCalRunning_ = false;
    if (g_player) g_player->setFrameTap(nullptr);  // returns once the video thread is out of it
    gyrocal::Result result;
    if (!cancelled) result = gyrocal::analyze(gyroCalRecording_);
    XC_LOGI("gyro calibration: %s; %zu pictures, start %d %%, exponent %d.%d, fit error %.3f, top %.0f px/s (full stick read %.0f), vertical %.2f",
            cancelled ? "cancelled" : result.ok() ? "ok" : "failed", gyroCalRecording_.size(), result.startPct,
            result.exponentTenths / 10, result.exponentTenths % 10, static_cast<double>(result.fitError),
            static_cast<double>(result.topSpeed), static_cast<double>(result.fullStickSpeed),
            static_cast<double>(result.verticalRatio));
    for (const gyrocal::Point& p : result.horizontal)
        XC_LOGD("gyro calibration: stick %.2f -> %.0f px/s", static_cast<double>(p.level), static_cast<double>(p.speed));
    gyroCalRecording_.clear();
    menu_.showGyroCalibrationResult(result, cancelled);
    overlaySeq_ = 0;
}

bool StreamScreen::menuOpen() const { return menu_.isOpen() || streamKeyboard_.isOpen(); }
void StreamScreen::redrawMenu() { overlaySeq_ = 0; }

int keyboardPadSlot(bool keyboardConnected) {
    int player;
    {
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        player = g_settings.keyboardPlayer;
    }
    return keyboardConnected && player > 0 && player < input::kMaxPads ? player : -1;
}

void StreamScreen::applyPendingResolution_() {
    pendingResApply_ = false;
    pendingResApplyAtMs_ = 0;
    if (!g_player || isGfnStream_) return;
    // Map all 4 resolution profiles faithfully:
    // 1=720p -> "720" (switches live cleanly; "720HQ" is ignored in BR)
    // 0=1080p -> "1080", 4=1080p HQ -> "1080HQ",
    // 2=Best -> "1440" when allowed or Home console, else "1080HQ".
    const char* alias = streamResolution_ == 1 ? "720"
                      : streamResolution_ == 4 ? "1080HQ"
                      : streamResolution_ == 2 ? ((pendingResAllow1440_ || g_playingHome) ? "1440" : "1080HQ")
                                               : "1080";
    int userBitrateMbps = 0;
    {
        std::lock_guard<std::mutex> settingsLock(g_settingsMutex);
        userBitrateMbps = g_autoplay.bitrateMbps > 0 ? g_autoplay.bitrateMbps : g_settings.maxBitrateMbps;
    }
    const bool isAutoBitrate = (userBitrateMbps <= 0 || userBitrateMbps >= 100);
    if (isAutoBitrate) {
        g_player->setSdpVideoBitrateKbps(0u);
    }
    g_player->requestResolution(alias);
    if (isAutoBitrate) {
        g_player->setMaxBitrate(0);
    }
    overlaySeq_ = 0;
}

void StreamScreen::resetTouchPointer_() {
    touchPtrActive_ = false;
    touchPtrPrimaryId_ = 0;
    touchPtrSecondaryId_ = 0;
    touchPtrHadSecond_ = false;
    touchPtrMoved_ = false;
    touchPtrDeltaRemX_ = 0.0f;
    touchPtrDeltaRemY_ = 0.0f;
    touchPtrWheelRem_ = 0.0f;
}

void StreamScreen::idle() {
    setMouseCaptured_(false);  // the stream ended: the mouse is the menus' again
    pendingResApply_ = false;
    pendingResApplyAtMs_ = 0;
    lastResSwitchActive_ = false;
    lastResSwitchRedrawMs_ = 0;
    menu_.clearResolutionProgress();
    keysInGame_.clear();
    kbSlotAttached_ = -1;
    mouseStick_ = {};
    if (triggerTesting_) {
        input::setTriggerLogging(false);
        input::setTriggerRumble(0, 0, 0);
        triggerTesting_ = false;
    }
    if (!g_keyboardFor.empty()) updateTextInput(nullptr);
    touchEnabled_ = false;  // each stream starts with touch off
    if (gyroCalRunning_) {  // the stream ended under a calibration
        gyroCalRunning_ = false;
        if (g_player) g_player->setFrameTap(nullptr);
        gyroCalRecording_.clear();
    }
    if (overlayShown_) {
        display::setOverlay(nullptr, 0, 0, 0, 0, 0);
        overlayShown_ = false;
        lastTouchOverlayVisible_ = false;
        menu_.close();
    }
    if (wasStreaming_) {
        overlayCanvas_.release();
        auxCanvas1_.release();
        auxCanvas2_.release();
        auxCanvas3_.release();
        wasStreaming_ = false;
        for (bool& a : padAttached_) a = false;
        for (bool& a : padUsbOnly_) a = false;
        menuUsbOwner_ = pendingUsbMenu_ = -1;
        overlayPlayer_ = nullptr;
        virtualMouse_ = false;
        ctrlMouse_ = {};
        {
            std::vector<input::KeyEvent> unusedKeys;
            streamKeyboard_.releaseHeld(unusedKeys);
        }
        streamKeyboard_.close();
        streamKeyboard_.setDockTop(false);
        streamKeyboard_.setEchoMasked(false);
        streamKeyboard_.setTargetLayout(
            isGfnStream_ ? ui::StreamKeyboard::targetLayoutForLanguage(ui::language())
                         : ui::StreamKeyboard::TargetLayout::UsQwerty);
        prevLauncherMouseChord_ = false;
        prevKeyboardChord_ = false;
        kbOptionsHeld_ = false;
        kbOptionsChorded_ = false;
        prevSpeedBtn_ = false;
        lastRemoteCursorVisible_ = false;
        gfnImeOpen_ = false;
        resetTouchPointer_();
        touchPtrClickQueue_.clear();
        touchPtrHeldBtn_ = 0;
        touchPtrHoldUntilMs_ = 0;
        touchPtrPendingDx_ = 0;
        touchPtrPendingDy_ = 0;
        touchPtrPendingWheel_ = 0;
        touchPtrPrevButtons_ = 0;
        pendingResApply_ = false;
        pendingResApplyAtMs_ = 0;
        menu_.setVirtualMouse(false);
        menu_.setMouseKeyboard(false);
        touchOverlay_.setFreeSpaceRightStick(false);
        keysInGame_.clear();
        std::lock_guard<std::mutex> lock(g_settingsMutex);
        input::setDeadzone(g_settings.deadzoneLeft / 100.0f, g_settings.deadzoneRight / 100.0f);
        input::setTriggerFeel(g_settings.triggerStrength, g_settings.triggerHz, g_settings.triggerResistance, g_settings.triggerPulses, g_settings.triggerProfile);
        input::setCircleConfirms(g_settings.circleConfirms);
        if (g_ui) g_ui->setCircleConfirms(g_settings.circleConfirms);
        input::setVibrationEnabled(g_settings.vibrationEnabled);
        display::setHighRefresh(false);
        highRefresh_ = false;
    }
    touchOverlay_.reset();
    activeTouchFingers_.clear();
    fingerDownTimeMs_.clear();
}

bool StreamScreen::onTouch(const app::shell::TouchEvent& ev) {
#if !defined(XC_PLATFORM_MOBILE)
    (void)ev;
    return false;
#else
    if (touchOverlay_.isLayoutStudioActive()) {
        bool handled = touchOverlay_.onTouch(ev);
        overlaySeq_ = 0;
        return handled;
    }

    // 1. Multi-touch 3-finger tap detection (instant menu toggle without sending pad inputs)
    uint64_t nowMs = platform::nowMs();
    if (ev.kind == app::shell::TouchEvent::Kind::Down) {
        // Prune stale fingers older than 120ms from grace buffer
        activeTouchFingers_.erase(
            std::remove_if(activeTouchFingers_.begin(), activeTouchFingers_.end(),
                           [&](uint64_t id) {
                               auto it = fingerDownTimeMs_.find(id);
                               return it == fingerDownTimeMs_.end() || (nowMs - it->second) > 120;
                           }),
            activeTouchFingers_.end());

        if (std::find(activeTouchFingers_.begin(), activeTouchFingers_.end(), ev.fingerId) == activeTouchFingers_.end()) {
            activeTouchFingers_.push_back(ev.fingerId);
            fingerDownTimeMs_[ev.fingerId] = nowMs;
        }
        if (activeTouchFingers_.size() >= 3) {
            activeTouchFingers_.clear();
            fingerDownTimeMs_.clear();
            touchOverlay_.reset();
            resetTouchPointer_();
            setVirtualGamepad(0, input::ControllerState{});
            input::triggerHaptic(input::HapticType::HeavyClick);
            if (menu_.isOpen()) {
                menu_.close();
            } else {
                swipeMenu_ = true;
            }
            return true;
        }
    } else if (ev.kind == app::shell::TouchEvent::Kind::Up || ev.kind == app::shell::TouchEvent::Kind::Cancel) {
        auto it = std::find(activeTouchFingers_.begin(), activeTouchFingers_.end(), ev.fingerId);
        if (it != activeTouchFingers_.end()) activeTouchFingers_.erase(it);
        fingerDownTimeMs_.erase(ev.fingerId);
    }

    // 2. Top-left edge pull-tab zone (x <= 72 && y <= 100 when KB icon is next to it, else x <= 140)
    const float pullTabMaxX = menu_.isOpen() ? static_cast<float>(ui::StreamMenu::kMenuX)
                                             : ((isGfnStream_ || mouseKeyboard_) ? 72.0f : 140.0f);
    if (ev.kind == app::shell::TouchEvent::Kind::Down && ev.x >= 0.0f && ev.x <= pullTabMaxX && ev.y >= 0.0f && ev.y <= 100.0f) {
        input::triggerHaptic(input::HapticType::Click);
        touchOverlay_.reset();
        resetTouchPointer_();
        if (menu_.isOpen()) {
            menu_.close();
            touchOverlay_.markDirty();
            overlaySeq_ = 0;
        } else {
            swipeMenu_ = true;
        }
        return true;
    }

    // 3. When stream keyboard overlay is open, route touch taps to keyboard keys;
    //    tapping outside the OSK dismisses it cleanly.
    if (streamKeyboard_.isOpen()) {
        if (ev.kind == app::shell::TouchEvent::Kind::Down) {
            bool closed = false;
            const bool inside = streamKeyboard_.onTouchTap(ev.x, ev.y, closed);
            if (!inside) {
                streamKeyboard_.close();
                closed = true;
            }
            input::triggerHaptic(input::HapticType::Click);
            if (closed) {
                padReleased_ = false;
                std::lock_guard<std::mutex> lock(g_playerMutex);
                if (g_player) g_player->requestKeyframe();
            }
            overlaySeq_ = 0;
        }
        return true;
    }

    // 4. When menu is open, handle touch navigation
    if (menu_.isOpen()) {
        if (ev.kind == app::shell::TouchEvent::Kind::Up || ev.kind == app::shell::TouchEvent::Kind::Cancel) {
            touchOverlay_.onTouch(ev);
        }
        if (menu_.onTouch(ev, pendingTouchNav_)) {
            overlaySeq_ = 0;
        }
        return true;
    }

    // 5. GFN / MKB translucent vector keyboard icon right beside the pull-tab (no [PTR] button)
    if ((isGfnStream_ || mouseKeyboard_) && ev.kind == app::shell::TouchEvent::Kind::Down &&
        ev.x >= 74.0f && ev.x <= 148.0f && ev.y >= 0.0f && ev.y <= 100.0f) {
        input::triggerHaptic(input::HapticType::Click);
        touchOverlay_.reset();
        resetTouchPointer_();
        if (platform::systemKeyboardAvailable() &&
            platform::openSystemKeyboard(ui::tr(ui::Str::MenuVirtualKeyboard), "", 256,
                                         platform::KeyboardKind::Text)) {
            gfnImeOpen_ = true;
        } else {
            streamKeyboard_.setCircleConfirms(circleConfirms_);
            streamKeyboard_.setTargetLayout(
                isGfnStream_ ? ui::StreamKeyboard::targetLayoutForLanguage(ui::language())
                             : ui::StreamKeyboard::TargetLayout::UsQwerty);
            streamKeyboard_.open();
        }
        overlaySeq_ = 0;
        return true;
    }

    // 6. Seamless simultaneous virtual gamepad + invisible free-space trackpad:
    //    - Active trackpad fingers continue routing Motion/Up/Cancel to the trackpad.
    //    - Otherwise try virtual gamepad buttons/sticks/dpad first.
    //    - Any touch landing in free space during KBM / GFN streams acts as a DualSense-style
    //      invisible trackpad (drag = relative mouse, short tap = left click, 2-finger tap /
    //      long press = right click, 2-finger drag = scroll).
    //    - In controller-only games, TouchPadOverlay itself consumes free space as invisible
    //      right-stick camera control.
    const bool isTrackedPtrFinger =
        touchPtrActive_ &&
        (ev.fingerId == touchPtrPrimaryId_ || (touchPtrSecondaryId_ != 0 && ev.fingerId == touchPtrSecondaryId_));

    if (!isTrackedPtrFinger) {
        bool handled = touchOverlay_.onTouch(ev);
        if (touchOverlay_.takeMenuToggleRequest()) {
            swipeMenu_ = true;
            return true;
        }
        if (handled) return true;
    }

    if (isGfnStream_ || mouseKeyboard_) {
        constexpr float kTrackpadGain = 1.35f;
        if (ev.kind == app::shell::TouchEvent::Kind::Down) {
            if (!touchPtrActive_) {
                touchPtrActive_ = true;
                touchPtrPrimaryId_ = ev.fingerId;
                touchPtrSecondaryId_ = 0;
                touchPtrHadSecond_ = false;
                touchPtrMoved_ = false;
                touchPtrStartX_ = ev.x;
                touchPtrStartY_ = ev.y;
                touchPtrLastX_ = ev.x;
                touchPtrLastY_ = ev.y;
                touchPtrDeltaRemX_ = 0.0f;
                touchPtrDeltaRemY_ = 0.0f;
                touchPtrDownMs_ = nowMs;
                touchPtrWheelRem_ = 0.0f;
            } else if (ev.fingerId != touchPtrPrimaryId_ && touchPtrSecondaryId_ == 0) {
                touchPtrSecondaryId_ = ev.fingerId;
                touchPtrHadSecond_ = true;
                touchPtrSecLastY_ = ev.y;
            }
            return true;
        }
        if (ev.kind == app::shell::TouchEvent::Kind::Motion && touchPtrActive_) {
            if (touchPtrSecondaryId_ != 0 && ev.fingerId == touchPtrSecondaryId_) {
                touchPtrWheelRem_ += (touchPtrSecLastY_ - ev.y) / 48.0f;
                const int32_t w = static_cast<int32_t>(touchPtrWheelRem_);
                if (w != 0) {
                    touchPtrWheelRem_ -= static_cast<float>(w);
                    touchPtrPendingWheel_ += w;
                    touchPtrMoved_ = true;
                }
                touchPtrSecLastY_ = ev.y;
            } else if (ev.fingerId == touchPtrPrimaryId_) {
                if (std::hypot(ev.x - touchPtrStartX_, ev.y - touchPtrStartY_) > 18.0f) {
                    touchPtrMoved_ = true;
                }
                if (touchPtrSecondaryId_ == 0) {
                    touchPtrDeltaRemX_ += (ev.x - touchPtrLastX_) * kTrackpadGain;
                    touchPtrDeltaRemY_ += (ev.y - touchPtrLastY_) * kTrackpadGain;
                    const int32_t dx = static_cast<int32_t>(touchPtrDeltaRemX_);
                    const int32_t dy = static_cast<int32_t>(touchPtrDeltaRemY_);
                    if (dx != 0) {
                        touchPtrDeltaRemX_ -= static_cast<float>(dx);
                        touchPtrPendingDx_ += dx;
                    }
                    if (dy != 0) {
                        touchPtrDeltaRemY_ -= static_cast<float>(dy);
                        touchPtrPendingDy_ += dy;
                    }
                }
                touchPtrLastX_ = ev.x;
                touchPtrLastY_ = ev.y;
            }
            return true;
        }
        if (ev.kind == app::shell::TouchEvent::Kind::Up || ev.kind == app::shell::TouchEvent::Kind::Cancel) {
            if (ev.fingerId == touchPtrSecondaryId_) {
                touchPtrSecondaryId_ = 0;
            } else if (ev.fingerId == touchPtrPrimaryId_) {
                if (ev.kind == app::shell::TouchEvent::Kind::Up && !touchPtrMoved_) {
                    const uint64_t heldMs = (nowMs >= touchPtrDownMs_) ? (nowMs - touchPtrDownMs_) : 0;
                    const uint8_t btn = (touchPtrHadSecond_ || heldMs >= 450) ? 2u : 1u;
                    if (touchPtrClickQueue_.size() < 4) touchPtrClickQueue_.push_back(btn);
                }
                touchPtrActive_ = false;
                touchPtrPrimaryId_ = 0;
                touchPtrSecondaryId_ = 0;
                touchPtrHadSecond_ = false;
            }
            return true;
        }
        return true;
    }

    return false;
#endif
}

}  // namespace xc::app
