// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS application shell (SDL2 event pump, Magic Remote pointer/keys, text input).
#include "app/shell.h"
#include "display/display.h"
#include "media/audio_out.h"
#include "platform/toasts.h"
#include "util/log.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_webOS.h>
#include <dlfcn.h>

#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace xc::display {
SDL_Window* webosSdlWindow();
}

namespace xc::input {
void webosHandleControllerEvent(const SDL_Event& ev);
bool webosHandleRemoteKey(SDL_Keycode sym, SDL_Scancode scancode, bool down);
void webosHandleKbmEvent(const SDL_Event& ev);
bool webosKbmCaptured();
void webosResetRemoteKeys();
}

namespace xc::media {
void webosNdlSetForeground(bool fg);
}

namespace xc::app::shell {

namespace {

std::function<void(const MouseEvent&)> g_mouseHandler;
std::function<void(const TouchEvent&)> g_touchHandler;
std::mutex g_textMutex;
std::string g_typed;
bool g_textInput = false;
bool g_hasFocus = true;

bool isDedicatedWebosRemoteKey(SDL_Keycode sym, SDL_Scancode scancode) {
    switch (static_cast<int>(scancode)) {
        case SDL_WEBOS_SCANCODE_BACK:
        case SDL_SCANCODE_AC_BACK:
        case SDL_WEBOS_SCANCODE_RED:
        case SDL_WEBOS_SCANCODE_GREEN:
        case SDL_WEBOS_SCANCODE_YELLOW:
        case SDL_WEBOS_SCANCODE_BLUE:
        case SDL_WEBOS_SCANCODE_CH_UP:
        case SDL_WEBOS_SCANCODE_CH_DOWN:
        case SDL_SCANCODE_MENU:
        case SDL_SCANCODE_APPLICATION:
            return true;
        default:
            break;
    }
    switch (sym) {
        case SDLK_AC_BACK:
        case SDLK_SELECT:
        case SDLK_MENU:
        case SDLK_APPLICATION:
        case 403:
        case 404:
        case 405:
        case 406:
        case 412:
        case 417:
        case 427:
        case 428:
        case 457:
        case 461:
            return true;
        default:
            return false;
    }
}

void scaleToLogical(int rawX, int rawY, float& outX, float& outY) {
    int winW = 0, winH = 0;
    if (SDL_Window* w = display::webosSdlWindow()) {
        SDL_GetWindowSize(w, &winW, &winH);
    }
    if (winW > 0 && winH > 0) {
        outX = static_cast<float>(rawX) * static_cast<float>(display::kWidth) / static_cast<float>(winW);
        outY = static_cast<float>(rawY) * static_cast<float>(display::kHeight) / static_cast<float>(winH);
    } else {
        outX = static_cast<float>(rawX);
        outY = static_cast<float>(rawY);
    }
}

}  // namespace

void beforeSettings() {}
void beforeDisplay(const Settings&) {}

bool afterDisplay(bool haveDisplay) {
    if (!haveDisplay) {
        XC_LOGE("webos shell: display init failed, cannot continue");
        return false;
    }
    platform::enableToasts(true);
    return true;
}

std::vector<std::string> iconFontPaths() { return {}; }

bool pumpEvents() {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_QUIT:
            case SDL_APP_TERMINATING:
                return false;
            case SDL_APP_WILLENTERBACKGROUND:
            case SDL_APP_DIDENTERBACKGROUND:
                g_hasFocus = false;
                media::webosNdlSetForeground(false);
                input::webosHandleKbmEvent(ev);
                break;
            case SDL_APP_WILLENTERFOREGROUND:
            case SDL_APP_DIDENTERFOREGROUND:
                g_hasFocus = true;
                media::webosNdlSetForeground(true);
                input::webosHandleKbmEvent(ev);
                break;
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                    g_hasFocus = true;
                    media::webosNdlSetForeground(true);
                    input::webosHandleKbmEvent(ev);
                } else if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                    g_hasFocus = false;
                    media::webosNdlSetForeground(false);
                    input::webosHandleKbmEvent(ev);
                }
                break;
            case SDL_JOYDEVICEADDED:
            case SDL_JOYDEVICEREMOVED:
            case SDL_CONTROLLERDEVICEADDED:
            case SDL_CONTROLLERDEVICEREMOVED:
            case SDL_CONTROLLERDEVICEREMAPPED:
                input::webosHandleControllerEvent(ev);
                break;
            case SDL_AUDIODEVICEREMOVED:
                if (!ev.adevice.iscapture) media::audioHandleDeviceChange(true);
                break;
            case SDL_AUDIODEVICEADDED:
                if (!ev.adevice.iscapture) media::audioHandleDeviceChange(false);
                break;
            case SDL_KEYDOWN:
            case SDL_KEYUP: {
                const bool down = (ev.type == SDL_KEYDOWN);
                const bool isBack = (static_cast<int>(ev.key.keysym.scancode) == SDL_WEBOS_SCANCODE_BACK ||
                                     ev.key.keysym.scancode == SDL_SCANCODE_AC_BACK ||
                                     ev.key.keysym.sym == SDLK_AC_BACK ||
                                     ev.key.keysym.sym == SDLK_ESCAPE ||
                                     ev.key.keysym.sym == 461);
                if (g_textInput && down) {
                    std::lock_guard<std::mutex> lock(g_textMutex);
                    if (ev.key.keysym.sym == SDLK_BACKSPACE) g_typed.push_back('\b');
                    else if (ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER) g_typed.push_back('\n');
                }
                if (g_textInput && isBack && down) {
                    setTextInput(false);
                }
                const bool captured = input::webosKbmCaptured();
                bool consumedByRemote = false;
                if ((!g_textInput || isBack) &&
                    (!captured || isDedicatedWebosRemoteKey(ev.key.keysym.sym, ev.key.keysym.scancode))) {
                    consumedByRemote = input::webosHandleRemoteKey(ev.key.keysym.sym, ev.key.keysym.scancode, down);
                }
                static int s_keyLogs = 0;
                if (down && s_keyLogs < 40) {
                    ++s_keyLogs;
                    XC_LOGI("webos key: sym=%d sc=%d rep=%d cap=%d remote=%d text=%d",
                            static_cast<int>(ev.key.keysym.sym),
                            static_cast<int>(ev.key.keysym.scancode),
                            static_cast<int>(ev.key.repeat),
                            captured ? 1 : 0,
                            consumedByRemote ? 1 : 0,
                            g_textInput ? 1 : 0);
                }
                // Keep TV remote keys out of KBM state so UI button hints do not flicker
                // between keyboard/mouse and controller glyphs, and dedicated remote keys
                // (e.g. Back/AC_BACK) never double-fire into KBM while mouse is captured.
                // Always forward SDL_KEYUP so keys pressed while captured (or before text
                // input) never stick in KBM if capture/text state flips before release;
                // kbm_webos.cpp ignores unmatched KEYUPs without setting g_seenKeyboard.
                if (!down || (!g_textInput && !consumedByRemote)) {
                    input::webosHandleKbmEvent(ev);
                }
                break;
            }
            case SDL_TEXTINPUT:
                if (g_textInput) {
                    std::lock_guard<std::mutex> lock(g_textMutex);
                    g_typed.append(ev.text.text);
                }
                break;
            case SDL_MOUSEMOTION:
                input::webosHandleKbmEvent(ev);
                if (g_mouseHandler && !input::webosKbmCaptured()) {
                    MouseEvent me{};
                    me.kind = MouseEvent::Kind::Move;
                    scaleToLogical(ev.motion.x, ev.motion.y, me.x, me.y);
                    g_mouseHandler(me);
                }
                break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
                input::webosHandleKbmEvent(ev);
                if (g_mouseHandler && !input::webosKbmCaptured()) {
                    MouseEvent me{};
                    me.kind = (ev.type == SDL_MOUSEBUTTONDOWN) ? MouseEvent::Kind::ButtonDown : MouseEvent::Kind::ButtonUp;
                    me.button = ev.button.button;
                    scaleToLogical(ev.button.x, ev.button.y, me.x, me.y);
                    g_mouseHandler(me);
                }
                break;
            case SDL_MOUSEWHEEL:
                input::webosHandleKbmEvent(ev);
                if (g_mouseHandler && !input::webosKbmCaptured()) {
                    MouseEvent me{};
                    me.kind = MouseEvent::Kind::Wheel;
                    me.wheelX = static_cast<float>(ev.wheel.x);
                    me.wheelY = static_cast<float>(ev.wheel.y);
                    g_mouseHandler(me);
                }
                break;
            default:
                break;
        }
    }
    return true;
}

bool hasFocus() { return g_hasFocus; }
bool canSelfUpdate() { return false; }
bool isInstalledCopy(const std::string&) { return false; }
[[noreturn]] void restartOrExit() { std::_Exit(0); }
void beforeShutdown() {}

Caps caps() {
    Caps c{};
    c.systemPointer = true;
    return c;
}
void setFullscreen(bool) {}
bool fullscreenSwitched(bool&) { return false; }
bool openUrl(const std::string&) { return false; }
bool setClipboardText(const std::string&) { return false; }

bool setTextInput(bool on) {
    if (on == g_textInput) return on;
    g_textInput = on;
    if (on) SDL_StartTextInput();
    else SDL_StopTextInput();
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
void setCursorVisible(bool visible) {
    SDL_ShowCursor(visible ? SDL_ENABLE : SDL_DISABLE);
    using Fn = void (*)(int);
    static Fn webosCursor = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "SDL_webOSCursorVisibility"));
    if (webosCursor) webosCursor(visible ? 1 : 0);
}

}  // namespace xc::app::shell
