// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS controller backend using SDL2 GameController + LG Magic/TV remote fallback.
#include "input/controller.h"
#include "input/controller_backend.h"
#include "input/input_ext.h"
#include "util/log.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_webOS.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <string>

namespace xc::input {

namespace {

constexpr int kWebosMaxPads = 4;

struct PadSlot {
    SDL_GameController* gc = nullptr;
    SDL_JoystickID id = -1;
    std::string name;
};

std::mutex g_mutex;
std::array<PadSlot, kWebosMaxPads> g_slots{};
RawPad g_remoteState{};
bool g_remoteActive = false;

float axisToFloat(Sint16 v) {
    return std::clamp(static_cast<float>(v) / 32767.0f, -1.0f, 1.0f);
}

void openControllerLocked(int deviceIndex) {
    if (!SDL_IsGameController(deviceIndex)) return;
    SDL_GameController* gc = SDL_GameControllerOpen(deviceIndex);
    if (!gc) return;
    SDL_Joystick* joy = SDL_GameControllerGetJoystick(gc);
    const SDL_JoystickID jid = SDL_JoystickInstanceID(joy);
    for (int i = 0; i < kWebosMaxPads; ++i) {
        if (g_slots[i].gc && g_slots[i].id == jid) {
            SDL_GameControllerClose(gc);
            return;
        }
    }
    for (int i = 0; i < kWebosMaxPads; ++i) {
        if (!g_slots[i].gc) {
            const char* nm = SDL_GameControllerName(gc);
            g_slots[i].gc = gc;
            g_slots[i].id = jid;
            g_slots[i].name = nm ? nm : "Gamepad";
            slotOpened(i);
            XC_LOGI("webos input: opened pad slot %d: %s", i, g_slots[i].name.c_str());
            return;
        }
    }
    SDL_GameControllerClose(gc);
}

void closeControllerByIdLocked(SDL_JoystickID jid) {
    for (int i = 0; i < kWebosMaxPads; ++i) {
        if (g_slots[i].gc && g_slots[i].id == jid) {
            XC_LOGI("webos input: closed pad slot %d: %s", i, g_slots[i].name.c_str());
            SDL_GameControllerClose(g_slots[i].gc);
            g_slots[i] = {};
            slotClosed(i);
            return;
        }
    }
}

void mergeRemote(RawPad& out) {
    if (!g_remoteActive) return;
    out.dpadUp |= g_remoteState.dpadUp;
    out.dpadDown |= g_remoteState.dpadDown;
    out.dpadLeft |= g_remoteState.dpadLeft;
    out.dpadRight |= g_remoteState.dpadRight;
    out.btnA |= g_remoteState.btnA;
    out.btnB |= g_remoteState.btnB;
    out.btnX |= g_remoteState.btnX;
    out.btnY |= g_remoteState.btnY;
    out.btnOptions |= g_remoteState.btnOptions;
    out.btnTouchpad |= g_remoteState.btnTouchpad;
    out.btnL1 |= g_remoteState.btnL1;
    out.btnR1 |= g_remoteState.btnR1;
}

}  // namespace

void webosHandleControllerEvent(const SDL_Event& ev) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (ev.type == SDL_CONTROLLERDEVICEADDED) {
        openControllerLocked(ev.cdevice.which);
    } else if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
        closeControllerByIdLocked(ev.cdevice.which);
    }
}

void webosHandleRemoteKey(SDL_Keycode sym, SDL_Scancode scancode, bool down) {
    std::lock_guard<std::mutex> lock(g_mutex);
    bool matched = true;
    switch (static_cast<int>(scancode)) {
        case SDL_WEBOS_SCANCODE_BACK:
            g_remoteState.btnB = down;
            break;
        case SDL_WEBOS_SCANCODE_RED:
            g_remoteState.btnX = down;
            break;
        case SDL_WEBOS_SCANCODE_GREEN:
            g_remoteState.btnY = down;
            break;
        case SDL_WEBOS_SCANCODE_YELLOW:
            g_remoteState.btnOptions = down;
            break;
        case SDL_WEBOS_SCANCODE_BLUE:
            g_remoteState.btnTouchpad = down;
            break;
        case SDL_WEBOS_SCANCODE_CH_UP:
            g_remoteState.btnL1 = down;
            break;
        case SDL_WEBOS_SCANCODE_CH_DOWN:
            g_remoteState.btnR1 = down;
            break;
        default:
            matched = false;
            break;
    }
    if (!matched) {
        matched = true;
        switch (sym) {
            case SDLK_UP: g_remoteState.dpadUp = down; break;
            case SDLK_DOWN: g_remoteState.dpadDown = down; break;
            case SDLK_LEFT: g_remoteState.dpadLeft = down; break;
            case SDLK_RIGHT: g_remoteState.dpadRight = down; break;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            case SDLK_SELECT:
                g_remoteState.btnA = down;
                break;
            case SDLK_AC_BACK:
            case SDLK_ESCAPE:
            case SDLK_BACKSPACE:
            case 461:  // LG webOS Back key
                g_remoteState.btnB = down;
                break;
            case 403:  // LG Red
                g_remoteState.btnX = down;
                break;
            case 404:  // LG Green
                g_remoteState.btnY = down;
                break;
            case 405:  // LG Yellow
                g_remoteState.btnOptions = down;
                break;
            case 406:  // LG Blue
                g_remoteState.btnTouchpad = down;
                break;
            case SDLK_PAGEUP:
            case 427:  // LG Channel Up
                g_remoteState.btnL1 = down;
                break;
            case SDLK_PAGEDOWN:
            case 428:  // LG Channel Down
                g_remoteState.btnR1 = down;
                break;
            default:
                matched = false;
                break;
        }
    }
    if (matched) {
        g_remoteActive = true;
        if (down) notePadActivity(0);
    }
}

namespace backend {

bool padOpen(int slot) {
    if (slot < 0 || slot >= kWebosMaxPads) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (slot == 0 && g_remoteActive) return true;
    return g_slots[slot].gc != nullptr;
}

bool readPad(int slot, RawPad& out) {
    out = {};
    if (slot < 0 || slot >= kWebosMaxPads) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    SDL_GameController* gc = g_slots[slot].gc;
    if (!gc) {
        if (slot == 0 && g_remoteActive) {
            mergeRemote(out);
            return true;
        }
        return false;
    }
    out.dpadUp = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_UP);
    out.dpadDown = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    out.dpadLeft = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT);
    out.dpadRight = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    out.btnA = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A);
    out.btnB = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B);
    out.btnX = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X);
    out.btnY = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y);
    out.btnL1 = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    out.btnR1 = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    out.btnL3 = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSTICK);
    out.btnR3 = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSTICK);
    out.btnOptions = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START);
    out.btnTouchpad = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK);
    out.btnNexus = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_GUIDE);
    out.leftX = axisToFloat(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX));
    out.leftY = axisToFloat(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY));
    out.rightX = axisToFloat(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX));
    out.rightY = axisToFloat(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY));
    out.l2 = std::clamp(static_cast<float>(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT)) / 32767.0f, 0.0f, 1.0f);
    out.r2 = std::clamp(static_cast<float>(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) / 32767.0f, 0.0f, 1.0f);
    if (slot == 0) mergeRemote(out);
    return true;
}

void setMotors(int slot, uint8_t large, uint8_t small, uint32_t durationMs) {
    if (slot < 0 || slot >= kWebosMaxPads) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_slots[slot].gc) return;
    SDL_GameControllerRumble(g_slots[slot].gc,
                             static_cast<Uint16>(large) * 257,
                             static_cast<Uint16>(small) * 257,
                             durationMs ? durationMs : 250);
}

TriggerStyle triggerStyle(int) { return TriggerStyle::None; }
int setTriggerEffects(int, const TriggerCommand*) { return -1; }
void setTriggerMotors(int, uint8_t, uint8_t, uint32_t) {}
void setLight(int, uint8_t, uint8_t, uint8_t) {}
void resetLight(int) {}
bool readDeviceMotion(RawPad&) { return false; }

}  // namespace backend

bool init() {
    if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER)) {
        if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
            XC_LOGW("webos input: SDL gamecontroller init failed: %s", SDL_GetError());
            return true;
        }
    }
    refreshPads();
    return true;
}

void shutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (int i = 0; i < kWebosMaxPads; ++i) {
        if (g_slots[i].gc) {
            SDL_GameControllerClose(g_slots[i].gc);
            g_slots[i] = {};
            slotClosed(i);
        }
    }
}

void setSensorsActive(bool) {}

bool poll(ControllerState& out) { return pollPad(0, out); }

void refreshPads() {
    std::lock_guard<std::mutex> lock(g_mutex);
    const int n = SDL_NumJoysticks();
    for (int i = 0; i < n; ++i) openControllerLocked(i);
}

std::string padUserName(int) { return {}; }
std::string padDeviceName(int slot) {
    if (slot < 0 || slot >= kWebosMaxPads) return {};
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_slots[slot].gc && slot == 0 && g_remoteActive) return "LG Magic Remote";
    return g_slots[slot].name;
}
int32_t padUserId(int) { return -1; }
void setEmbeddedMicActive(bool, int) {}
PadCaps padCaps(int slot) {
    PadCaps c{};
    if (slot >= 0 && slot < kWebosMaxPads) {
        std::lock_guard<std::mutex> lock(g_mutex);
        c.rumble = (g_slots[slot].gc != nullptr);
    }
    return c;
}
PadCaps anyPadCaps() {
    PadCaps c{};
    for (int i = 0; i < kWebosMaxPads; ++i) {
        c.rumble |= padCaps(i).rumble;
    }
    return c;
}

}  // namespace xc::input
