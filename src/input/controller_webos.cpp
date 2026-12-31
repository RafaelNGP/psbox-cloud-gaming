// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS controller backend using SDL2 GameController + raw SDL_Joystick fallback
// (replicates moonlight-tv's gamecontrollerdb.txt + webOS 4.x compatibility) + LG Magic Remote.
#include "input/controller.h"
#include "input/controller_backend.h"
#include "input/input_ext.h"
#include "input/pad_usb.h"
#include "input/sdl_mapping.h"
#include "util/log.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_webOS.h>
#include <dlfcn.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace xc::input {

namespace {

constexpr int kWebosMaxPads = 4;

// Built-in fallback mappings for popular controllers on webOS (Xbox 360 / One / Series / DS4 / DualSense / 8BitDo).
const char* kBuiltinWebosMappings[] = {
    "03000000c82d00000531000011010000,8BitDo Receiver,a:b0,b:b1,back:b10,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b2,leftshoulder:b6,leftstick:b13,lefttrigger:a5,leftx:a0,lefty:a1,rightshoulder:b7,rightstick:b14,righttrigger:a4,rightx:a2,righty:a3,start:b11,x:b3,y:b4,platform:webOS,",
    "03000000790000000600000000000000,DragonRise Inc. PC TWIN SHOCK Gamepad,a:b2,b:b1,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,leftshoulder:b4,leftstick:b10,lefttrigger:b6,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,righttrigger:b7,rightx:a3,righty:a4,start:b9,x:b3,y:b0,platform:webOS,",
    "030000005e0400008e02000010010000,Xbox 360 Controller,a:b0,b:b1,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b8,leftshoulder:b4,leftstick:b9,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b10,righttrigger:a5,rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:webOS,",
    "030000005e040000d102000001010000,Xbox One Controller,a:b0,b:b1,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b8,leftshoulder:b4,leftstick:b9,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b10,righttrigger:a5,rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:webOS,",
    "030000005e040000ea02000008040000,Xbox One S Controller,a:b0,b:b1,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b8,leftshoulder:b4,leftstick:b9,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b10,righttrigger:a5,rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:webOS,",
    "050000005e040000e002000003090000,Xbox One Wireless Controller,a:b0,b:b1,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b8,leftshoulder:b4,leftstick:b9,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b10,righttrigger:a5,rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:webOS,",
    "050000005e040000fd02000003090000,Xbox One Wireless Controller,a:b0,b:b1,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b10,leftshoulder:b4,leftstick:b9,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b10,righttrigger:a5,rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:webOS,",
    "050000005e040000130b000009050000,Xbox Series X Controller,a:b0,b:b1,back:b10,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b12,leftshoulder:b6,leftstick:b13,lefttrigger:a5,leftx:a0,lefty:a1,rightshoulder:b7,rightstick:b14,righttrigger:a4,rightx:a2,righty:a3,start:b11,x:b3,y:b4,platform:webOS,",
    "030000005e040000120b000009050000,Xbox Series X Controller,a:b0,b:b1,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b8,leftshoulder:b4,leftstick:b9,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b10,righttrigger:a5,rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:webOS,",
};

struct PadSlot {
    SDL_GameController* gc = nullptr;
    SDL_Joystick* joy = nullptr;
    SDL_JoystickID id = -1;
    std::string name;
    bool rawJoystick = false;
    PadCaps caps{};
    bool hasAccel = false;
};

// Resolved dynamically so webOS 4.x (which ships SDL < 2.0.14) has no undefined PLT symbols,
// while bundled webosbrew/SDL-webOS 2.30.12 enables gyro/accel, touchpad, LED and type detection.
struct Sdl2ExtApi {
    bool resolved = false;
    SDL_bool (*hasSensor)(SDL_GameController*, SDL_SensorType) = nullptr;
    int (*setSensorEnabled)(SDL_GameController*, SDL_SensorType, SDL_bool) = nullptr;
    int (*getSensorData)(SDL_GameController*, SDL_SensorType, float*, int) = nullptr;
    int (*getNumTouchpads)(SDL_GameController*) = nullptr;
    int (*getTouchpadFinger)(SDL_GameController*, int, int, Uint8*, float*, float*, float*) = nullptr;
    SDL_bool (*hasLED)(SDL_GameController*) = nullptr;
    int (*setLED)(SDL_GameController*, Uint8, Uint8, Uint8) = nullptr;
    SDL_GameControllerType (*getType)(SDL_GameController*) = nullptr;
    int (*rumble)(SDL_GameController*, Uint16, Uint16, Uint32) = nullptr;
};

const Sdl2ExtApi& sdl2Ext() {
    static Sdl2ExtApi api;
    if (!api.resolved) {
        api.hasSensor = reinterpret_cast<decltype(api.hasSensor)>(dlsym(RTLD_DEFAULT, "SDL_GameControllerHasSensor"));
        api.setSensorEnabled = reinterpret_cast<decltype(api.setSensorEnabled)>(dlsym(RTLD_DEFAULT, "SDL_GameControllerSetSensorEnabled"));
        api.getSensorData = reinterpret_cast<decltype(api.getSensorData)>(dlsym(RTLD_DEFAULT, "SDL_GameControllerGetSensorData"));
        api.getNumTouchpads = reinterpret_cast<decltype(api.getNumTouchpads)>(dlsym(RTLD_DEFAULT, "SDL_GameControllerGetNumTouchpads"));
        api.getTouchpadFinger = reinterpret_cast<decltype(api.getTouchpadFinger)>(dlsym(RTLD_DEFAULT, "SDL_GameControllerGetTouchpadFinger"));
        api.hasLED = reinterpret_cast<decltype(api.hasLED)>(dlsym(RTLD_DEFAULT, "SDL_GameControllerHasLED"));
        api.setLED = reinterpret_cast<decltype(api.setLED)>(dlsym(RTLD_DEFAULT, "SDL_GameControllerSetLED"));
        api.getType = reinterpret_cast<decltype(api.getType)>(dlsym(RTLD_DEFAULT, "SDL_GameControllerGetType"));
        api.rumble = reinterpret_cast<decltype(api.rumble)>(dlsym(RTLD_DEFAULT, "SDL_GameControllerRumble"));
        api.resolved = true;
    }
    return api;
}

PadKind padKindFromSdl2Type(SDL_GameControllerType t) {
    switch (t) {
    case SDL_CONTROLLER_TYPE_PS5: return PadKind::DualSense;
    case SDL_CONTROLLER_TYPE_PS4: return PadKind::DualShock4;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return PadKind::Switch;
    case SDL_CONTROLLER_TYPE_XBOX360:
    case SDL_CONTROLLER_TYPE_XBOXONE:
        return PadKind::Xbox;
    default:
        return PadKind::Generic;
    }
}

std::mutex g_mutex;
std::array<PadSlot, kWebosMaxPads> g_slots{};
std::set<SDL_JoystickID> g_ignoredJoyIds;
RawPad g_remoteState{};
RawPad g_remoteLatched{};
bool g_remoteActive = false;

float axisToFloat(Sint16 v) {
    return std::clamp(static_cast<float>(v) / 32767.0f, -1.0f, 1.0f);
}

float triggerAxisToFloat(Sint16 v) {
    // Standard Linux evdev Xbox triggers rest at -32768 and reach +32767.
    return std::clamp((static_cast<float>(v) + 32768.0f) / 65535.0f, 0.0f, 1.0f);
}

std::string toLower(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool isIgnoredNonGamepad(const std::string& name, int numAxes, int numButtons) {
    if (numAxes < 2 || numButtons < 6) return true;
    const std::string low = toLower(name);
    for (const char* bad : {
             "remote", "ir receiver", "keyboard", "keypad", "mouse", "touch",
             "gyro", "accel", "lge ", "m-rcu", "rcu", "tone+",
             "simple premium", "check input", "bluetooth-audio"}) {
        if (low.find(bad) != std::string::npos) return true;
    }
    return false;
}

void loadControllerMappings() {
    int builtin = 0;
    for (const char* m : kBuiltinWebosMappings) {
        if (SDL_GameControllerAddMapping(m) >= 0) ++builtin;
    }
    XC_LOGI("webos input: loaded %d built-in controller mappings", builtin);

    auto loadFile = [](const std::string& path) {
        if (path.empty()) return;
        const int n = SDL_GameControllerAddMappingsFromFile(path.c_str());
        if (n >= 0) {
            XC_LOGI("webos input: loaded %d mappings from %s", n, path.c_str());
        }
    };
    if (const char* assets = std::getenv("XCLOUD_ASSETS"); assets && *assets) {
        loadFile(std::string(assets) + "/gamecontrollerdb.txt");
    }
    if (const char* data = std::getenv("XCLOUD_DATA_DIR"); data && *data) {
        loadFile(std::string(data) + "/gamecontrollerdb.txt");
    }
}

bool slotAlreadyOpenLocked(SDL_JoystickID jid) {
    for (int i = 0; i < kWebosMaxPads; ++i) {
        if ((g_slots[i].gc || g_slots[i].joy) && g_slots[i].id == jid) return true;
    }
    return false;
}

void openControllerLocked(int deviceIndex) {
    const char* rawName = SDL_JoystickNameForIndex(deviceIndex);
    const std::string devName = rawName ? rawName : "Gamepad";
    char guidStr[33] = {};
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(deviceIndex), guidStr, sizeof(guidStr));
    const bool isGc = SDL_IsGameController(deviceIndex) == SDL_TRUE;

    if (isGc) {
        SDL_GameController* gc = SDL_GameControllerOpen(deviceIndex);
        if (!gc) {
            XC_LOGW("webos input: SDL_GameControllerOpen(%d) failed: %s", deviceIndex, SDL_GetError());
            return;
        }
        SDL_Joystick* joy = SDL_GameControllerGetJoystick(gc);
        const SDL_JoystickID jid = SDL_JoystickInstanceID(joy);
        if (slotAlreadyOpenLocked(jid)) {
            SDL_GameControllerClose(gc);
            return;
        }
        XC_LOGI("webos input: device %d name='%s' guid=%s isGC=1",
                deviceIndex, devName.c_str(), guidStr);
        for (int i = 0; i < kWebosMaxPads; ++i) {
            if (!g_slots[i].gc && !g_slots[i].joy) {
                const char* nm = SDL_GameControllerName(gc);
                g_slots[i].gc = gc;
                g_slots[i].joy = nullptr;
                g_slots[i].id = jid;
                g_slots[i].name = nm ? nm : devName;
                g_slots[i].rawJoystick = false;
                PadSlot& slot = g_slots[i];
                slot.caps = {};
                slot.hasAccel = false;
                const auto& api = sdl2Ext();
                slot.caps.rumble = (api.rumble != nullptr);
                slot.caps.kind = api.getType ? padKindFromSdl2Type(api.getType(gc)) : PadKind::Generic;
                if (api.hasSensor && api.setSensorEnabled) {
                    if (api.hasSensor(gc, SDL_SENSOR_GYRO) == SDL_TRUE) {
                        slot.caps.gyro = (api.setSensorEnabled(gc, SDL_SENSOR_GYRO, SDL_TRUE) == 0);
                    }
                    if (api.hasSensor(gc, SDL_SENSOR_ACCEL) == SDL_TRUE) {
                        slot.hasAccel = (api.setSensorEnabled(gc, SDL_SENSOR_ACCEL, SDL_TRUE) == 0);
                    }
                }
                if (api.getNumTouchpads) {
                    slot.caps.touchpad = (api.getNumTouchpads(gc) > 0);
                }
                if (api.hasLED) {
                    slot.caps.lightBar = (api.hasLED(gc) == SDL_TRUE);
                }
                slotOpened(i);
                XC_LOGI("webos input: opened pad slot %d: %s (mapped, gyro=%d accel=%d touchpad=%d led=%d)",
                        i, g_slots[i].name.c_str(),
                        slot.caps.gyro ? 1 : 0, slot.hasAccel ? 1 : 0,
                        slot.caps.touchpad ? 1 : 0, slot.caps.lightBar ? 1 : 0);
                return;
            }
        }
        SDL_GameControllerClose(gc);
        return;
    }

    // Fallback: raw SDL_Joystick for controllers (e.g. Xbox One via external webOS drivers)
    // whose GUID is not yet present in gamecontrollerdb.txt.
    SDL_Joystick* joy = SDL_JoystickOpen(deviceIndex);
    if (!joy) {
        XC_LOGW("webos input: SDL_JoystickOpen(%d) failed: %s", deviceIndex, SDL_GetError());
        return;
    }
    const SDL_JoystickID jid = SDL_JoystickInstanceID(joy);
    if (slotAlreadyOpenLocked(jid)) {
        SDL_JoystickClose(joy);
        return;
    }
    const int numAxes = SDL_JoystickNumAxes(joy);
    const int numButtons = SDL_JoystickNumButtons(joy);
    const int numHats = SDL_JoystickNumHats(joy);
    if (isIgnoredNonGamepad(devName, numAxes, numButtons)) {
        if (g_ignoredJoyIds.insert(jid).second) {
            XC_LOGI("webos input: ignoring non-gamepad '%s' (axes=%d btns=%d hats=%d)",
                    devName.c_str(), numAxes, numButtons, numHats);
        }
        SDL_JoystickClose(joy);
        return;
    }
    XC_LOGI("webos input: device %d name='%s' guid=%s isGC=0",
            deviceIndex, devName.c_str(), guidStr);
    for (int i = 0; i < kWebosMaxPads; ++i) {
        if (!g_slots[i].gc && !g_slots[i].joy) {
            g_slots[i].gc = nullptr;
            g_slots[i].joy = joy;
            g_slots[i].id = jid;
            g_slots[i].name = devName;
            g_slots[i].rawJoystick = true;
            slotOpened(i);
            XC_LOGI("webos input: opened raw joystick slot %d: %s (axes=%d btns=%d hats=%d)",
                    i, g_slots[i].name.c_str(), numAxes, numButtons, numHats);
            return;
        }
    }
    SDL_JoystickClose(joy);
}

void closeControllerByIdLocked(SDL_JoystickID jid) {
    g_ignoredJoyIds.erase(jid);
    for (int i = 0; i < kWebosMaxPads; ++i) {
        if ((g_slots[i].gc || g_slots[i].joy) && g_slots[i].id == jid) {
            XC_LOGI("webos input: closed pad slot %d: %s", i, g_slots[i].name.c_str());
            if (g_slots[i].gc) SDL_GameControllerClose(g_slots[i].gc);
            else if (g_slots[i].joy) SDL_JoystickClose(g_slots[i].joy);
            g_slots[i] = {};
            slotClosed(i);
            return;
        }
    }
}

void readRawJoystick(SDL_Joystick* joy, RawPad& out) {
    const int numButtons = SDL_JoystickNumButtons(joy);
    const int numAxes = SDL_JoystickNumAxes(joy);
    const int numHats = SDL_JoystickNumHats(joy);
    auto btn = [&](int idx) { return idx < numButtons && SDL_JoystickGetButton(joy, idx) != 0; };

    out.btnA = btn(0);
    out.btnB = btn(1);
    out.btnX = btn(2);
    out.btnY = btn(3);
    out.btnL1 = btn(4);
    out.btnR1 = btn(5);
    out.btnTouchpad = btn(6);
    out.btnOptions = btn(7);
    out.btnNexus = btn(8);
    out.btnL3 = btn(9);
    out.btnR3 = btn(10);

    if (numAxes >= 2) {
        out.leftX = axisToFloat(SDL_JoystickGetAxis(joy, 0));
        out.leftY = axisToFloat(SDL_JoystickGetAxis(joy, 1));
    }
    if (numAxes >= 6) {
        // Standard Linux xpad / Xbox One layout: 0=LX, 1=LY, 2=LT, 3=RX, 4=RY, 5=RT.
        out.l2 = triggerAxisToFloat(SDL_JoystickGetAxis(joy, 2));
        out.rightX = axisToFloat(SDL_JoystickGetAxis(joy, 3));
        out.rightY = axisToFloat(SDL_JoystickGetAxis(joy, 4));
        out.r2 = triggerAxisToFloat(SDL_JoystickGetAxis(joy, 5));
    } else if (numAxes >= 4) {
        out.rightX = axisToFloat(SDL_JoystickGetAxis(joy, 2));
        out.rightY = axisToFloat(SDL_JoystickGetAxis(joy, 3));
    }
    if (numHats > 0) {
        const Uint8 hat = SDL_JoystickGetHat(joy, 0);
        out.dpadUp = (hat & SDL_HAT_UP) != 0;
        out.dpadDown = (hat & SDL_HAT_DOWN) != 0;
        out.dpadLeft = (hat & SDL_HAT_LEFT) != 0;
        out.dpadRight = (hat & SDL_HAT_RIGHT) != 0;
    }
}

void mergeRemote(RawPad& out) {
    if (!g_remoteActive) return;
    out.dpadUp |= g_remoteState.dpadUp || g_remoteLatched.dpadUp;
    out.dpadDown |= g_remoteState.dpadDown || g_remoteLatched.dpadDown;
    out.dpadLeft |= g_remoteState.dpadLeft || g_remoteLatched.dpadLeft;
    out.dpadRight |= g_remoteState.dpadRight || g_remoteLatched.dpadRight;
    out.btnA |= g_remoteState.btnA || g_remoteLatched.btnA;
    out.btnB |= g_remoteState.btnB || g_remoteLatched.btnB;
    out.btnX |= g_remoteState.btnX || g_remoteLatched.btnX;
    out.btnY |= g_remoteState.btnY || g_remoteLatched.btnY;
    out.btnOptions |= g_remoteState.btnOptions || g_remoteLatched.btnOptions;
    out.btnTouchpad |= g_remoteState.btnTouchpad || g_remoteLatched.btnTouchpad;
    out.btnL1 |= g_remoteState.btnL1 || g_remoteLatched.btnL1;
    out.btnR1 |= g_remoteState.btnR1 || g_remoteLatched.btnR1;
    out.l2 = std::max(out.l2, std::max(g_remoteState.l2, g_remoteLatched.l2));
    out.r2 = std::max(out.r2, std::max(g_remoteState.r2, g_remoteLatched.r2));
    g_remoteLatched = {};
}

}  // namespace

void webosHandleControllerEvent(const SDL_Event& ev) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (ev.type == SDL_JOYDEVICEADDED) {
        openControllerLocked(ev.jdevice.which);
    } else if (ev.type == SDL_JOYDEVICEREMOVED) {
        closeControllerByIdLocked(ev.jdevice.which);
    } else if (ev.type == SDL_CONTROLLERDEVICEADDED) {
        openControllerLocked(ev.cdevice.which);
    } else if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
        closeControllerByIdLocked(ev.cdevice.which);
    } else if (ev.type == SDL_CONTROLLERDEVICEREMAPPED) {
        XC_LOGI("webos input: controller remapped (id=%d)", ev.cdevice.which);
    }
}

void webosResetRemoteKeys() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_remoteState = {};
    g_remoteLatched = {};
    setRemoteBackHeld(false);
}

bool webosHandleRemoteKey(SDL_Keycode sym, SDL_Scancode scancode, bool down) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto setBtn = [&](bool RawPad::*field) {
        g_remoteState.*field = down;
        if (down) g_remoteLatched.*field = true;
    };
    bool matched = true;
    switch (static_cast<int>(scancode)) {
        case SDL_WEBOS_SCANCODE_BACK:
        case SDL_SCANCODE_AC_BACK:
        case SDL_SCANCODE_ESCAPE:
        case SDL_SCANCODE_BACKSPACE:
            setRemoteBackHeld(down);
            if (down) notifyRemoteBackPressed();
            break;
        case SDL_WEBOS_SCANCODE_RED:
            setBtn(&RawPad::btnX);
            break;
        case SDL_WEBOS_SCANCODE_GREEN:
            setBtn(&RawPad::btnY);
            break;
        case SDL_WEBOS_SCANCODE_YELLOW:
        case SDL_SCANCODE_MENU:
        case SDL_SCANCODE_APPLICATION:
            setBtn(&RawPad::btnOptions);
            if (down) notifyRemoteMenuPressed();
            break;
        case SDL_WEBOS_SCANCODE_BLUE:
            setBtn(&RawPad::btnTouchpad);
            break;
        case SDL_WEBOS_SCANCODE_CH_UP:
        case SDL_SCANCODE_PAGEUP:
            setBtn(&RawPad::btnL1);
            break;
        case SDL_WEBOS_SCANCODE_CH_DOWN:
        case SDL_SCANCODE_PAGEDOWN:
            setBtn(&RawPad::btnR1);
            break;
        case SDL_SCANCODE_UP:
            setBtn(&RawPad::dpadUp);
            break;
        case SDL_SCANCODE_DOWN:
            setBtn(&RawPad::dpadDown);
            break;
        case SDL_SCANCODE_LEFT:
            setBtn(&RawPad::dpadLeft);
            break;
        case SDL_SCANCODE_RIGHT:
            setBtn(&RawPad::dpadRight);
            break;
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER:
        case SDL_SCANCODE_SELECT:
            setBtn(&RawPad::btnA);
            break;
        default:
            matched = false;
            break;
    }
    if (!matched) {
        matched = true;
        switch (sym) {
            case SDLK_UP: setBtn(&RawPad::dpadUp); break;
            case SDLK_DOWN: setBtn(&RawPad::dpadDown); break;
            case SDLK_LEFT: setBtn(&RawPad::dpadLeft); break;
            case SDLK_RIGHT: setBtn(&RawPad::dpadRight); break;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            case SDLK_SELECT:
                setBtn(&RawPad::btnA);
                break;
            case SDLK_AC_BACK:
            case SDLK_ESCAPE:
            case SDLK_BACKSPACE:
            case 461:  // LG webOS Back key
                setRemoteBackHeld(down);
                if (down) notifyRemoteBackPressed();
                break;
            case 403:  // LG Red
                setBtn(&RawPad::btnX);
                break;
            case 404:  // LG Green
                setBtn(&RawPad::btnY);
                break;
            case 405:  // LG Yellow
            case 457:  // LG Info / Settings
            case SDLK_MENU:
            case SDLK_APPLICATION:
                setBtn(&RawPad::btnOptions);
                if (down) notifyRemoteMenuPressed();
                break;
            case SDLK_m:
            case SDLK_0:
                setBtn(&RawPad::btnOptions);
                break;
            case 406:  // LG Blue
                setBtn(&RawPad::btnTouchpad);
                break;
            case SDLK_PAGEUP:
            case 427:  // LG Channel Up
                setBtn(&RawPad::btnL1);
                break;
            case SDLK_PAGEDOWN:
            case 428:  // LG Channel Down
                setBtn(&RawPad::btnR1);
                break;
            case 412:  // LG Rewind
            case SDLK_1:
                g_remoteState.l2 = down ? 1.0f : 0.0f;
                if (down) g_remoteLatched.l2 = 1.0f;
                break;
            case 417:  // LG Fast Forward
            case SDLK_2:
                g_remoteState.r2 = down ? 1.0f : 0.0f;
                if (down) g_remoteLatched.r2 = 1.0f;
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
    return matched;
}

namespace backend {

bool padOpen(int slot) {
    if (slot < 0 || slot >= kWebosMaxPads) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (slot == 0 && g_remoteActive) return true;
    return g_slots[slot].gc != nullptr || g_slots[slot].joy != nullptr;
}

bool readPad(int slot, RawPad& out) {
    out = {};
    if (slot < 0 || slot >= kWebosMaxPads) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    SDL_GameController* gc = g_slots[slot].gc;
    if (gc) {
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
        const auto& api = sdl2Ext();
        if (g_slots[slot].caps.gyro && api.getSensorData) {
            api.getSensorData(gc, SDL_SENSOR_GYRO, out.gyro, 3);
        }
        if (g_slots[slot].hasAccel && api.getSensorData) {
            float ms2[3] = {0.0f, 0.0f, 0.0f};
            if (api.getSensorData(gc, SDL_SENSOR_ACCEL, ms2, 3) == 0) {
                sdlAccelToG(ms2, out.accel);
                out.hasAccel = true;
            }
        }
        if (g_slots[slot].caps.touchpad && api.getTouchpadFinger) {
            Uint8 st0 = 0, st1 = 0;
            float x0 = 0.0f, y0 = 0.0f, p0 = 0.0f;
            float x1 = 0.0f, y1 = 0.0f, p1 = 0.0f;
            if (api.getTouchpadFinger(gc, 0, 0, &st0, &x0, &y0, &p0) == 0 && st0) {
                out.touching = true;
                out.touchSecond = (api.getTouchpadFinger(gc, 0, 1, &st1, &x1, &y1, &p1) == 0 && st1);
                out.touchX = std::clamp(x0, 0.0f, 1.0f);
                out.touchY = std::clamp(y0, 0.0f, 1.0f);
            }
        }
        if (slot == 0) mergeRemote(out);
        return true;
    }
    if (SDL_Joystick* joy = g_slots[slot].joy) {
        readRawJoystick(joy, out);
        if (slot == 0) mergeRemote(out);
        return true;
    }
    if (slot == 0 && g_remoteActive) {
        mergeRemote(out);
        return true;
    }
    return false;
}

void setMotors(int slot, uint8_t large, uint8_t small, uint32_t durationMs) {
    if (slot < 0 || slot >= kWebosMaxPads) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_slots[slot].gc) return;
    const auto& api = sdl2Ext();
    if (api.rumble) {
        api.rumble(g_slots[slot].gc,
                   static_cast<Uint16>(large) * 257,
                   static_cast<Uint16>(small) * 257,
                   durationMs ? durationMs : 250);
    }
}

TriggerStyle triggerStyle(int) { return TriggerStyle::None; }
int setTriggerEffects(int, const TriggerCommand*) { return -1; }
void setTriggerMotors(int, uint8_t, uint8_t, uint32_t) {}
void setLight(int slot, uint8_t r, uint8_t g, uint8_t b) {
    if (slot < 0 || slot >= kWebosMaxPads) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_slots[slot].gc || !g_slots[slot].caps.lightBar) return;
    const auto& api = sdl2Ext();
    if (api.setLED) api.setLED(g_slots[slot].gc, r, g, b);
}
void resetLight(int slot) {
    if (slot < 0 || slot >= kWebosMaxPads) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_slots[slot].gc || !g_slots[slot].caps.lightBar) return;
    const auto& api = sdl2Ext();
    if (api.setLED) api.setLED(g_slots[slot].gc, 0, 0, 255);
}
bool readDeviceMotion(RawPad&) { return false; }

}  // namespace backend

bool init() {
    SDL_SetHint("SDL_JOYSTICK_HIDAPI", "1");
    SDL_SetHint("SDL_JOYSTICK_HIDAPI_PS4", "1");
    SDL_SetHint("SDL_JOYSTICK_HIDAPI_PS5", "1");
    SDL_SetHint("SDL_JOYSTICK_HIDAPI_PS4_RUMBLE", "1");
    SDL_SetHint("SDL_JOYSTICK_HIDAPI_PS5_RUMBLE", "1");
    SDL_version linked{};
    SDL_GetVersion(&linked);
    XC_LOGI("webos input: SDL runtime %d.%d.%d", linked.major, linked.minor, linked.patch);
    if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER)) {
        if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
            XC_LOGW("webos input: SDL gamecontroller init failed: %s", SDL_GetError());
            return true;
        }
    }
    loadControllerMappings();
    refreshPads();
    usbPadsStart();
    return true;
}

void shutdown() {
    usbPadsStop();
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ignoredJoyIds.clear();
    for (int i = 0; i < kWebosMaxPads; ++i) {
        if (g_slots[i].gc || g_slots[i].joy) {
            if (g_slots[i].gc) SDL_GameControllerClose(g_slots[i].gc);
            else if (g_slots[i].joy) SDL_JoystickClose(g_slots[i].joy);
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
    static int lastCount = -1;
    if (n != lastCount) {
        lastCount = n;
        XC_LOGI("webos input: refreshPads found %d joystick(s)", n);
    }
    for (int i = 0; i < n; ++i) openControllerLocked(i);
}

std::string padUserName(int) { return {}; }
std::string padDeviceName(int slot) {
    if (slot < 0 || slot >= kWebosMaxPads) return {};
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_slots[slot].gc && !g_slots[slot].joy && slot == 0 && g_remoteActive) return "LG Magic Remote";
    return g_slots[slot].name;
}
int32_t padUserId(int) { return -1; }
void setEmbeddedMicActive(bool, int) {}
PadCaps padCaps(int slot) {
    PadCaps c{};
    if (slot >= 0 && slot < kWebosMaxPads) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_slots[slot].gc || g_slots[slot].joy) {
            c = g_slots[slot].caps;
        }
    }
    return c;
}
PadCaps anyPadCaps() {
    PadCaps c{};
    for (int i = 0; i < kWebosMaxPads; ++i) {
        const PadCaps p = padCaps(i);
        if (p.kind != PadKind::None && c.kind == PadKind::None) c.kind = p.kind;
        c.rumble |= p.rumble;
        c.lightBar |= p.lightBar;
        c.gyro |= p.gyro;
        c.touchpad |= p.touchpad;
    }
    return c;
}

}  // namespace xc::input
