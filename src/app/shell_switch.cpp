// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Nintendo Switch application shell (pure libnx appletMainLoop + HID touchscreen).
#include "app/app_core.h"
#include "app/shell.h"
#include "display/display.h"
#include "media/audio_out.h"
#include "util/log.h"

#include <switch.h>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace xc::app::shell {

namespace {

std::function<void(const MouseEvent&)> g_mouseHandler;
std::function<void(const TouchEvent&)> g_touchHandler;
std::mutex g_textMutex;
std::string g_typed;
bool g_textInput = false;
bool g_hasFocus = true;
bool g_appletHooked = false;
AppletHookCookie g_appletHookCookie{};
bool g_touchInited = false;
bool g_prevTouchDown = false;
float g_prevTouchX = 0.0f;
float g_prevTouchY = 0.0f;

void onSwitchAppletHook(AppletHookType hook, void*) {
    if (hook == AppletHookType_OnFocusState) {
        const AppletFocusState state = appletGetFocusState();
        const bool inFocus = (state == AppletFocusState_InFocus);
        if (inFocus != g_hasFocus) {
            g_hasFocus = inFocus;
            if (!inFocus) {
                media::audioPause();
                app::onEnteredBackground();
            } else {
                media::audioResume();
                app::onEnteredForeground();
            }
        }
    } else if (hook == AppletHookType_OnExitRequest) {
        app::onSystemPressure(true);
    }
}

void emitTouchAndMouse(TouchEvent::Kind kind, uint64_t fingerId, float lx, float ly, float dx, float dy) {
    if (g_touchHandler) {
        TouchEvent te{};
        te.kind = kind;
        te.fingerId = fingerId;
        te.x = lx;
        te.y = ly;
        te.dx = dx;
        te.dy = dy;
        te.pressure = 1.0f;
        g_touchHandler(te);
    }
    if (g_mouseHandler) {
        MouseEvent me{};
        me.x = lx;
        me.y = ly;
        if (kind == TouchEvent::Kind::Down) {
            me.kind = MouseEvent::Kind::ButtonDown;
            me.button = 1;
        } else if (kind == TouchEvent::Kind::Up || kind == TouchEvent::Kind::Cancel) {
            me.kind = MouseEvent::Kind::ButtonUp;
            me.button = 1;
        } else {
            me.kind = MouseEvent::Kind::Move;
        }
        g_mouseHandler(me);
    }
}

void pollHidTouch() {
    if (!g_touchInited) {
        hidInitializeTouchScreen();
        g_touchInited = true;
    }
    HidTouchScreenState state{};
    if (hidGetTouchScreenStates(&state, 1) > 0 && state.count > 0) {
        // libnx touch coordinates are 1280x720 handheld space -> scale to 1920x1080 logical.
        const float lx = std::clamp(static_cast<float>(state.touches[0].x) * static_cast<float>(display::kWidth) / 1280.0f,
                                    0.0f, static_cast<float>(display::kWidth));
        const float ly = std::clamp(static_cast<float>(state.touches[0].y) * static_cast<float>(display::kHeight) / 720.0f,
                                    0.0f, static_cast<float>(display::kHeight));
        if (!g_prevTouchDown) {
            g_prevTouchDown = true;
            g_prevTouchX = lx;
            g_prevTouchY = ly;
            emitTouchAndMouse(TouchEvent::Kind::Down, 0, lx, ly, 0.0f, 0.0f);
        } else if (lx != g_prevTouchX || ly != g_prevTouchY) {
            const float dx = lx - g_prevTouchX;
            const float dy = ly - g_prevTouchY;
            g_prevTouchX = lx;
            g_prevTouchY = ly;
            emitTouchAndMouse(TouchEvent::Kind::Motion, 0, lx, ly, dx, dy);
        }
    } else if (g_prevTouchDown) {
        g_prevTouchDown = false;
        emitTouchAndMouse(TouchEvent::Kind::Up, 0, g_prevTouchX, g_prevTouchY, 0.0f, 0.0f);
    }
}

}  // namespace

void beforeSettings() {}
void beforeDisplay(const Settings&) {}

bool afterDisplay(bool haveDisplay) {
    if (!haveDisplay) {
        XC_LOGE("switch shell: display init failed, cannot continue");
        return false;
    }
    if (!g_appletHooked) {
        appletHook(&g_appletHookCookie, onSwitchAppletHook, nullptr);
        g_appletHooked = true;
    }
    return true;
}

std::vector<std::string> iconFontPaths() { return {}; }

bool pumpEvents() {
    if (!appletMainLoop()) return false;
    pollHidTouch();
    return true;
}

bool hasFocus() { return g_hasFocus; }
bool canSelfUpdate() { return false; }
bool isInstalledCopy(const std::string&) { return false; }
[[noreturn]] void restartOrExit() { std::_Exit(0); }
void beforeShutdown() {
    if (g_appletHooked) {
        appletUnhook(&g_appletHookCookie);
        g_appletHooked = false;
    }
}

Caps caps() {
    Caps c{};
    c.console = true;
    return c;
}
void setFullscreen(bool) {}
bool fullscreenSwitched(bool&) { return false; }
bool openUrl(const std::string&) { return false; }
bool setClipboardText(const std::string&) { return false; }

bool setTextInput(bool on) {
    g_textInput = on;
    return on;
}

std::string takeTextInput() {
    std::lock_guard<std::mutex> lock(g_textMutex);
    std::string out;
    out.swap(g_typed);
    return out;
}

void setMouseHandler(std::function<void(const MouseEvent&)> handler) { g_mouseHandler = std::move(handler); }
void setTouchHandler(std::function<void(const TouchEvent&)> handler) { g_touchHandler = std::move(handler); }
void setTextInputArea(int, int, int, int) {}
bool cursorMetrics(float&, float&) { return false; }
void setCursorImage(const uint32_t*, int, int, int, const uint32_t*, int, int) {}
void setCursorVisible(bool) {}

}  // namespace xc::app::shell
