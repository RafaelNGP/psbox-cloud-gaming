// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Settings' screen <-> settings.json (app_ui.h).
#include "ui/app_ui.h"
#include "ui/strings.h"

#include <algorithm>

namespace xc::ui {

SettingsChoice choiceFromSettings(const app::Settings& s) {
    SettingsChoice c;
    c.language = static_cast<int>(languageFromCode(s.language));
    c.uiScale = std::clamp(s.uiScale, 0, 2);
    c.safeArea = std::clamp(s.safeArea, 0, 2);
    c.resolution = app::resolutionStringToInt(s.resolution);
    c.region = s.region;
    c.loginCountry = s.loginCountry;
    c.storeCountry = s.storeCountry;
    c.deadzone[0] = std::clamp(s.deadzoneLeft, 0, kMaxDeadzone);
    c.deadzone[1] = std::clamp(s.deadzoneRight, 0, kMaxDeadzone);
    c.triggerStrength = s.triggerStrength;
    c.triggerHz = s.triggerHz;
    c.triggerResistance = s.triggerResistance;
    c.triggerPulses = s.triggerPulses;
    c.triggerProfile = s.triggerProfile;
    c.audioHaptics = s.audioHaptics;
    c.circleConfirms = s.circleConfirms;
    c.lightBarMode = s.lightBarMode;
    c.lightBarColour = s.lightBarColour;
    c.sharpness = s.sharpness;
    c.deband = s.deband;
    c.upscaler = s.upscaler;
    c.videoDecoder = s.videoDecoder;
    c.switchDeko3d = s.switchDeko3d;
    c.fpsLimit = s.fpsLimit;
    c.highRefresh = s.highRefresh;
    c.maxBitrateMbps = s.maxBitrateMbps;
    c.gameVolume = s.gameVolume;
    c.loftMusicVolume = std::clamp(s.loftMusicVolume, 0, 100);
    c.voiceVolume = std::clamp(s.voiceVolume, 0, 100);
    c.vibrationEnabled = s.vibrationEnabled;
    c.reduceMotion = s.reduceMotion;
    c.loftEnabled = s.loftEnabled;
    c.frameInterpolation = s.frameInterpolation;
    c.queueReadyAlert = s.queueReadyAlert;
    c.sessionPrefs = s.sessionPrefs;
    c.automaticReports = s.automaticReports;
    c.previewFeatures = s.previewFeatures;
    c.syncTrophies = s.syncTrophies;
    c.keyMap = s.keyMap;
    c.padMap = s.padMap;
    c.gyroMode = s.gyroMode;
    c.gyroLevel = s.gyroLevel;
    c.gyroYawScale = s.gyroYawScale;
    c.gyroPitchScale = s.gyroPitchScale;
    c.gyroBias[0] = s.gyroBias[0];
    c.gyroBias[1] = s.gyroBias[1];
    c.gyroBias[2] = s.gyroBias[2];
    c.fullscreen = s.desktopFullscreen;
    c.touchpadMouse = s.touchpadMouse;
    c.touchpadShortcuts = s.touchpadShortcuts;
    c.voiceRouting = s.voiceRouting;
    c.titlePlaytime = s.titlePlaytime;
    return c;
}

void applyChoice(const SettingsChoice& c, app::Settings& s) {
    s.language = languageCode(static_cast<Language>(c.language));
    s.uiScale = std::clamp(c.uiScale, 0, 2);
    s.safeArea = std::clamp(c.safeArea, 0, 2);
    s.resolution = app::resolutionIntToString(c.resolution);
    s.region = c.region;
    s.loginCountry = c.loginCountry;
    s.storeCountry = c.storeCountry;
    s.deadzoneLeft = c.deadzone[0];
    s.deadzoneRight = c.deadzone[1];
    s.triggerStrength = c.triggerStrength;
    s.triggerHz = c.triggerHz;
    s.triggerResistance = c.triggerResistance;
    s.triggerPulses = c.triggerPulses;
    s.triggerProfile = c.triggerProfile;
    s.audioHaptics = c.audioHaptics;
    s.circleConfirms = c.circleConfirms;
    s.lightBarMode = c.lightBarMode;
    s.lightBarColour = c.lightBarColour;
    s.sharpness = c.sharpness;
    s.deband = c.deband;
    s.upscaler = c.upscaler;
    s.videoDecoder = c.videoDecoder;
    s.switchDeko3d = c.switchDeko3d;
    s.fpsLimit = c.fpsLimit;
    s.highRefresh = c.highRefresh;
    s.maxBitrateMbps = c.maxBitrateMbps;
    s.gameVolume = c.gameVolume;
    s.loftMusicVolume = std::clamp(c.loftMusicVolume, 0, 100);
    s.voiceVolume = std::clamp(c.voiceVolume, 0, 100);
    s.vibrationEnabled = c.vibrationEnabled;
    s.reduceMotion = c.reduceMotion;
    s.loftEnabled = c.loftEnabled;
    s.frameInterpolation = c.frameInterpolation;
    s.queueReadyAlert = c.queueReadyAlert;
    s.sessionPrefs = c.sessionPrefs;
    s.automaticReports = c.automaticReports;
    s.previewFeatures = c.previewFeatures;
    s.syncTrophies = c.syncTrophies;
    s.keyMap = c.keyMap;
    if (input::padMapValid(c.padMap)) s.padMap = c.padMap;  // the screen only lets a complete one out
    s.gyroMode = c.gyroMode;
    s.gyroLevel = c.gyroLevel;
    s.gyroYawScale = c.gyroYawScale;
    s.gyroPitchScale = c.gyroPitchScale;
    s.gyroBias[0] = c.gyroBias[0];
    s.gyroBias[1] = c.gyroBias[1];
    s.gyroBias[2] = c.gyroBias[2];
    s.desktopFullscreen = c.fullscreen;
    s.touchpadMouse = c.touchpadMouse;
    s.touchpadShortcuts = c.touchpadShortcuts;
    s.voiceRouting = c.voiceRouting;
    s.titlePlaytime = c.titlePlaytime;
}

}  // namespace xc::ui
