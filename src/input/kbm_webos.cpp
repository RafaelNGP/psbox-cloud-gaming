// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS keyboard and mouse backend driven by SDL2 events from shell_webos.cpp.
// Keys come out as Windows virtual-key codes (reusing scancodeToVk / sdlMouseButtons).
#include <SDL2/SDL.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "input/hid_mouse.h"
#include "input/input_ext.h"
#include "input/kbm.h"
#include "input/sdl_mapping.h"
#include "platform/platform.h"
#include "util/log.h"

namespace xc::input {

void webosResetRemoteKeys();

namespace {

std::mutex g_mutex;
bool g_captureWanted = false;
bool g_focused = true;
bool g_captured = false;
bool g_seenKeyboard = false;
bool g_seenMouse = false;
uint64_t g_lastMouseActivityMs = 0;
constexpr uint64_t kMouseIdleResetMs = 30000;
bool g_down[SDL_NUM_SCANCODES] = {};
std::vector<int> g_pressed;
std::vector<uint8_t> g_tapped;
int32_t g_dx = 0;
int32_t g_dy = 0;
bool g_hasLastPos = false;
int32_t g_lastX = 0;
int32_t g_lastY = 0;
uint64_t g_lastMotionMs = 0;
int32_t g_wheel = 0;
uint32_t g_sdlButtons = 0;
uint32_t g_sdlClicked = 0;
std::vector<uint8_t> g_held;
uint8_t g_buttons = 0;

struct EvdevMouse {
    int fd = -1;
    std::string path;
    uint8_t buttons = 0;
};

struct HidrawMouse {
    int fd = -1;
    std::string path;
    HidMouseLayout layout{};
    uint8_t buttons = 0;
};

std::vector<EvdevMouse> g_evMice;
std::vector<HidrawMouse> g_hidMice;
uint8_t g_rawButtons = 0;
uint8_t g_rawClicked = 0;

bool rawMouseActiveLocked() {
    return !g_evMice.empty() || !g_hidMice.empty();
}

bool hasEvBit(const uint8_t* bits, uint32_t bit) {
    return (bits[bit / 8u] & static_cast<uint8_t>(1u << (bit % 8u))) != 0;
}

void closeRawMiceLocked() {
    for (auto& m : g_evMice) {
        if (m.fd >= 0) ::close(m.fd);
    }
    g_evMice.clear();
    for (auto& m : g_hidMice) {
        if (m.fd >= 0) ::close(m.fd);
    }
    g_hidMice.clear();
    g_rawButtons = 0;
    g_rawClicked = 0;
}

void openRawMiceLocked() {
    closeRawMiceLocked();
    bool evdevEacces = false;

    // Tier 1: /dev/input/event* (matches moonlight-tv; works on jailbroken TVs or compositor group)
    if (DIR* dir = ::opendir("/dev/input")) {
        while (struct dirent* ent = ::readdir(dir)) {
            if (std::strncmp(ent->d_name, "event", 5) != 0) continue;
            const std::string path = std::string("/dev/input/") + ent->d_name;
            const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
            if (fd < 0) {
                if (errno == EACCES || errno == EPERM) evdevEacces = true;
                continue;
            }
            uint8_t keyCaps[(KEY_MAX / 8) + 1] = {};
            uint8_t relCaps[(REL_MAX / 8) + 1] = {};
            const bool ok = (::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyCaps)), keyCaps) >= 0) &&
                            (::ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relCaps)), relCaps) >= 0) &&
                            hasEvBit(keyCaps, BTN_MOUSE) &&
                            hasEvBit(relCaps, REL_X) &&
                            hasEvBit(relCaps, REL_Y);
            if (!ok) {
                ::close(fd);
                continue;
            }
            char name[128] = "mouse";
            ::ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
            name[sizeof(name) - 1] = '\0';
            g_evMice.push_back({fd, path, 0});
            XC_LOGI("webos kbm: evdev mouse opened %s ('%s')", path.c_str(), name);
        }
        ::closedir(dir);
    }

    // Tier 2: /dev/hidraw* (readable in Dev Mode gid=5000 on LG webOS)
    if (g_evMice.empty()) {
        if (DIR* dir = ::opendir("/dev")) {
            while (struct dirent* ent = ::readdir(dir)) {
                if (std::strncmp(ent->d_name, "hidraw", 6) != 0) continue;
                const std::string path = std::string("/dev/") + ent->d_name;
                const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
                if (fd < 0) continue;
                int descSize = 0;
                if (::ioctl(fd, HIDIOCGRDESCSIZE, &descSize) < 0 || descSize <= 0 ||
                    descSize > HID_MAX_DESCRIPTOR_SIZE) {
                    ::close(fd);
                    continue;
                }
                struct hidraw_report_descriptor rdesc{};
                rdesc.size = static_cast<unsigned int>(descSize);
                if (::ioctl(fd, HIDIOCGRDESC, &rdesc) < 0) {
                    ::close(fd);
                    continue;
                }
                HidMouseLayout layout{};
                if (!parseHidMouseDescriptor(rdesc.value, rdesc.size, layout)) {
                    ::close(fd);
                    continue;
                }
                char name[128] = "hidraw mouse";
                ::ioctl(fd, HIDIOCGRAWNAME(sizeof(name) - 1), name);
                name[sizeof(name) - 1] = '\0';
                g_hidMice.push_back({fd, path, layout, 0});
                XC_LOGI("webos kbm: hidraw mouse opened %s ('%s', repId=%u/%d, x=%u@%ub, y=%u@%ub)",
                        path.c_str(), name, layout.reportId, layout.usesReportId ? 1 : 0,
                        layout.xBitOffset, layout.xBitSize, layout.yBitOffset, layout.yBitSize);
            }
            ::closedir(dir);
        }
    }

    if (!rawMouseActiveLocked()) {
        XC_LOGI("webos kbm: no raw evdev/hidraw mouse available (evdevEacces=%d), using SDL absolute-delta fallback",
                evdevEacces ? 1 : 0);
    }
}

void drainRawMiceLocked() {
    bool sawAny = false;
    for (auto it = g_evMice.begin(); it != g_evMice.end();) {
        bool dead = false;
        for (int nread = 0; nread < 256; ++nread) {
            struct input_event ev{};
            const ssize_t n = ::read(it->fd, &ev, sizeof(ev));
            if (n == static_cast<ssize_t>(sizeof(ev))) {
                sawAny = true;
                if (ev.type == EV_REL) {
                    if (ev.code == REL_X) g_dx += ev.value;
                    else if (ev.code == REL_Y) g_dy += ev.value;
                    else if (ev.code == REL_WHEEL) g_wheel += ev.value;
                } else if (ev.type == EV_KEY) {
                    uint8_t bit = 0;
                    switch (ev.code) {
                        case BTN_LEFT:   bit = 0x01u; break;
                        case BTN_RIGHT:  bit = 0x02u; break;
                        case BTN_MIDDLE: bit = 0x04u; break;
                        case BTN_SIDE:   bit = 0x08u; break;
                        case BTN_EXTRA:  bit = 0x10u; break;
                        default: break;
                    }
                    if (bit != 0) {
                        if (ev.value != 0) {
                            it->buttons = static_cast<uint8_t>(it->buttons | bit);
                            g_rawClicked = static_cast<uint8_t>(g_rawClicked | bit);
                        } else {
                            it->buttons = static_cast<uint8_t>(it->buttons & ~bit);
                        }
                    }
                }
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                break;
            } else {
                dead = true;
                break;
            }
        }
        if (dead) {
            XC_LOGI("webos kbm: evdev mouse disconnected %s", it->path.c_str());
            ::close(it->fd);
            it = g_evMice.erase(it);
        } else {
            ++it;
        }
    }

    for (auto it = g_hidMice.begin(); it != g_hidMice.end();) {
        bool dead = false;
        uint8_t buf[64];
        for (int nread = 0; nread < 128; ++nread) {
            const ssize_t n = ::read(it->fd, buf, sizeof(buf));
            if (n > 0) {
                HidMouseSample sample{};
                if (parseHidMouseReport(it->layout, buf, static_cast<size_t>(n), sample)) {
                    sawAny = true;
                    g_dx += sample.dx;
                    g_dy += sample.dy;
                    g_wheel += sample.wheel;
                    g_rawClicked = static_cast<uint8_t>(g_rawClicked | (sample.buttons & ~it->buttons));
                    it->buttons = sample.buttons;
                }
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                break;
            } else {
                dead = true;
                break;
            }
        }
        if (dead) {
            XC_LOGI("webos kbm: hidraw mouse disconnected %s", it->path.c_str());
            ::close(it->fd);
            it = g_hidMice.erase(it);
        } else {
            ++it;
        }
    }

    uint8_t merged = 0;
    for (const auto& m : g_evMice) merged = static_cast<uint8_t>(merged | m.buttons);
    for (const auto& m : g_hidMice) merged = static_cast<uint8_t>(merged | m.buttons);
    g_rawButtons = merged;
    if (sawAny) {
        g_seenMouse = true;
        g_lastMouseActivityMs = platform::nowMs();
    } else if (!rawMouseActiveLocked() && g_seenMouse &&
               platform::nowMs() - g_lastMouseActivityMs >= kMouseIdleResetMs) {
        g_seenMouse = false;
    }
}

void setWebosCursorVisible(bool visible) {
    SDL_ShowCursor(visible ? SDL_ENABLE : SDL_DISABLE);
    using Fn = void (*)(int);
    static Fn webosCursor = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "SDL_webOSCursorVisibility"));
    if (webosCursor) webosCursor(visible ? 1 : 0);
}

void applyCapture() {
    bool hold = false;
    bool turnedOn = false;
    const char* mode = "released";
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        hold = g_captureWanted && g_focused;
        if (hold == g_captured) return;
        g_captured = hold;
        turnedOn = hold;
        g_dx = g_dy = 0;
        g_wheel = 0;
        g_hasLastPos = false;
        g_sdlButtons = 0;
        g_sdlClicked = 0;
        if (hold) {
            openRawMiceLocked();
            if (!g_evMice.empty()) mode = "evdev";
            else if (!g_hidMice.empty()) mode = "hidraw";
            else mode = "absolute-delta";
        } else {
            closeRawMiceLocked();
        }
    }
    if (turnedOn) webosResetRemoteKeys();
    // webOS Wayland lacks relative pointer lock protocols, so SDL_SetRelativeMouseMode(SDL_TRUE)
    // falls back to relative_mode_warp which produces wild teleport deltas when the compositor
    // ignores warp requests. Keep relative mode off and use raw evdev/hidraw (or abs delta).
    SDL_SetRelativeMouseMode(SDL_FALSE);
    setWebosCursorVisible(!hold);
    XC_LOGI("webos kbm: mouse %s (%s mode)", hold ? "captured" : "released", mode);
}

}  // namespace

bool webosKbmCaptured() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_captured;
}

void webosHandleKbmEvent(const SDL_Event& e) {
    switch (e.type) {
    case SDL_KEYDOWN:
    case SDL_KEYUP: {
        if (e.key.repeat) break;
        const int sc = static_cast<int>(e.key.keysym.scancode);
        if (sc <= SDL_SCANCODE_UNKNOWN || sc >= SDL_NUM_SCANCODES) break;
        const uint8_t vk = scancodeToVk(sc);
        if (vk == 0) break;  // Ignore TV remote-only scancodes without VK mapping.
        std::lock_guard<std::mutex> lock(g_mutex);
        if (e.type == SDL_KEYDOWN) {
            g_seenKeyboard = true;
            if (!g_down[sc]) g_pressed.push_back(sc);
            g_down[sc] = true;
        } else {
            if (!g_down[sc]) break;  // Ignore orphan KEYUPs across capture/remote transitions.
            const bool quick = std::find(g_pressed.begin(), g_pressed.end(), sc) != g_pressed.end();
            if (quick) g_tapped.push_back(vk);
            g_down[sc] = false;
        }
        break;
    }
    case SDL_MOUSEMOTION: {
        const uint64_t nowMs = platform::nowMs();
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_captured && rawMouseActiveLocked()) break;
        g_seenMouse = true;
        g_lastMouseActivityMs = nowMs;
        if (g_captured) {
            if (!g_hasLastPos) {
                g_lastX = e.motion.x;
                g_lastY = e.motion.y;
                g_hasLastPos = true;
                g_lastMotionMs = nowMs;
            } else {
                const int32_t dx = e.motion.x - g_lastX;
                const int32_t dy = e.motion.y - g_lastY;
                const uint64_t dtMs = nowMs >= g_lastMotionMs ? (nowMs - g_lastMotionMs) : 0;
                g_lastX = e.motion.x;
                g_lastY = e.motion.y;
                g_lastMotionMs = nowMs;
                // Re-anchor without emitting a jump after Magic Remote wake-up or switching devices.
                const bool idleJump = (dtMs > 150u) && (std::abs(dx) > 120 || std::abs(dy) > 120);
                const bool deviceJump = (std::abs(dx) > 400 || std::abs(dy) > 400);
                if (!idleJump && !deviceJump) {
                    g_dx += dx;
                    g_dy += dy;
                }
            }
        } else {
            g_hasLastPos = false;
        }
        break;
    }
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP: {
        if (e.button.button < SDL_BUTTON_LEFT || e.button.button > SDL_BUTTON_X2) break;
        const uint32_t bit = SDL_BUTTON(e.button.button);
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_captured && rawMouseActiveLocked()) break;
        g_seenMouse = true;
        g_lastMouseActivityMs = platform::nowMs();
        if (g_captured) {
            if (e.type == SDL_MOUSEBUTTONDOWN) {
                g_sdlButtons |= bit;
                g_sdlClicked |= bit;
            } else {
                g_sdlButtons &= ~bit;
            }
        }
        break;
    }
    case SDL_MOUSEWHEEL: {
        int32_t notches = e.wheel.y;
        if (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) notches = -notches;
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_captured && rawMouseActiveLocked()) break;
        g_seenMouse = true;
        g_lastMouseActivityMs = platform::nowMs();
        if (g_captured) {
            g_wheel += notches;
        }
        break;
    }
    case SDL_APP_WILLENTERFOREGROUND:
    case SDL_APP_DIDENTERFOREGROUND: {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_focused = true;
        }
        applyCapture();
        break;
    }
    case SDL_APP_WILLENTERBACKGROUND:
    case SDL_APP_DIDENTERBACKGROUND: {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_focused = false;
            g_seenMouse = false;
            std::fill(std::begin(g_down), std::end(g_down), false);
            g_sdlButtons = 0;
            g_sdlClicked = 0;
        }
        applyCapture();
        break;
    }
    case SDL_WINDOWEVENT:
        if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_focused = true;
            }
            applyCapture();
        } else if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_focused = false;
                g_seenMouse = false;
                std::fill(std::begin(g_down), std::end(g_down), false);
                g_sdlButtons = 0;
                g_sdlClicked = 0;
            }
            applyCapture();
        }
        break;
    default:
        break;
    }
}

bool kbmInit(int32_t) {
    XC_LOGI("webos kbm: SDL2 keyboard & mouse ready");
    return true;
}

KbmInput kbmPoll() {
    KbmInput out;
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool useRaw = g_captured && rawMouseActiveLocked();
    if (useRaw) {
        drainRawMiceLocked();
    } else if (g_seenMouse && !rawMouseActiveLocked() && g_sdlButtons == 0 &&
               platform::nowMs() - g_lastMouseActivityMs >= kMouseIdleResetMs) {
        g_seenMouse = false;
    }
    out.keyboard = g_seenKeyboard;
    out.mouse = g_seenMouse;

    std::vector<uint8_t> held;
    for (int sc = 0; sc < SDL_NUM_SCANCODES; ++sc) {
        if (!g_down[sc]) continue;
        if (uint8_t vk = scancodeToVk(sc)) held.push_back(vk);
    }
    std::sort(held.begin(), held.end());
    held.erase(std::unique(held.begin(), held.end()), held.end());
    for (uint8_t vk : g_held) {
        if (!std::binary_search(held.begin(), held.end(), vk)) out.keys.push_back({vk, false});
    }
    for (uint8_t vk : held) {
        if (!std::binary_search(g_held.begin(), g_held.end(), vk)) out.keys.push_back({vk, true});
    }
    for (uint8_t vk : g_tapped) {
        if (!std::binary_search(held.begin(), held.end(), vk) && !std::binary_search(g_held.begin(), g_held.end(), vk)) {
            out.keys.push_back({vk, true});
            out.keys.push_back({vk, false});
        }
    }
    g_tapped.clear();
    g_pressed.clear();
    g_held.swap(held);
    out.held = g_held;

    out.dx = g_dx;
    out.dy = g_dy;
    g_dx = g_dy = 0;
    out.wheel = g_wheel;
    g_wheel = 0;
    uint8_t buttons = 0;
    if (useRaw) {
        buttons = static_cast<uint8_t>(g_rawButtons | g_rawClicked);
        g_rawClicked = 0;
    } else {
        buttons = sdlMouseButtons(g_sdlButtons | g_sdlClicked);
        g_sdlClicked = 0;
    }
    out.buttons = buttons;
    out.moved = (out.dx != 0 || out.dy != 0 || out.wheel != 0 || buttons != g_buttons);
    g_buttons = buttons;
    return out;
}

void kbmSetCaptured(bool captured) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_captureWanted = captured;
    }
    applyCapture();
}

}  // namespace xc::input
