// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// What every controller backend shares (controller.h): the effects asked
// for (rumble with its timeout, the triggers in the user's feel, the light
// bar easing to its colour) and each pad's state worked out from what the
// backend read (the confirm button swap, the dead zones, gyro aiming, when
// it was last used). The backend (controller_ps5.cpp, controller_sdl.cpp,
// controller_null.cpp) opens the pads and talks to them through
// controller_backend.h.
#include <cstddef>
#include <cstdint>
#include "input/controller.h"
#include "input/controller_backend.h"
#include "input/gyro.h"
#include "input/pad_usb.h"
#include "input/tuning.h"
#include "platform/platform.h"
#include "util/log.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

namespace xc::input {

namespace {

// A rumble request: packed as a << 8 | b, and when it ends (0 = never).
struct Rumble {
    std::atomic<uint32_t> wanted{0};
    std::atomic<uint64_t> untilMs{0};
    uint32_t applied = 0;

    void set(uint8_t a, uint8_t b, uint32_t durationMs) {
        untilMs = durationMs ? platform::nowMs() + durationMs : 0;
        wanted = (uint32_t(a) << 8) | b;
    }
    // The value wanted now (0 once its time is up).
    uint32_t current() {
        uint32_t want = wanted;
        uint64_t until = untilMs;
        if (want && until && platform::nowMs() >= until) {
            wanted.compare_exchange_strong(want, 0);
            want = 0;
        }
        return want;
    }
    // The value to apply now, or false when it hasn't changed.
    bool due(uint32_t& out) {
        uint32_t want = wanted;
        uint64_t until = untilMs;
        if (want && until && platform::nowMs() >= until) {
            wanted.compare_exchange_strong(want, 0);
            want = 0;
        }
        if (want == applied) return false;
        applied = out = want;
        return true;
    }
    // What is left of it, ms (0: until changed).
    uint32_t remainingMs() const {
        uint64_t until = untilMs, now = platform::nowMs();
        return until ? static_cast<uint32_t>(until > now ? std::min<uint64_t>(until - now, 0xFFFFFFFFu) : 1) : 0;
    }
};

struct Pad {
    std::atomic<bool> connected{false};  // the last poll's answer
    Rumble motors, triggers;
    TriggerCommand triggerSent[2];  // L2, R2 as last told
    bool triggerFresh = false;      // triggerSent is what the pad has
    bool triggerVibrating[2] = {false, false};
    uint32_t triggerMotorsSent = 0;  // TriggerStyle::Motors: L2 << 8 | R2 as last told
    // Light bar: wanted colour (r << 16 | g << 8 | b, bit 24 = set) and the
    // one shown, easing towards it.
    std::atomic<uint32_t> lightWanted{0};
    uint32_t lightApplied = 0;
    float light[3] = {0, 0, 0};
    bool lightStarted = false;
    std::atomic<uint64_t> activeAt{0};  // the last poll with a button or stick in use (ms)
    GyroState gyro;  // gyro aiming's eased push
    uint64_t lastGyroUs = 0;  // timestamp of last active gyro sample (us)
};
Pad g_pads[kMaxPads];
std::atomic<float> g_deadzone[2] = {0.15f, 0.15f};
std::atomic<bool> g_circleConfirms{false};
std::atomic<int> g_triggerStrength{kTriggerMedium}, g_triggerHz{1}, g_triggerResistance{0};
std::atomic<bool> g_triggerPulses{false}, g_triggerLogging{false}, g_resistanceActive{false};
std::atomic<int> g_triggerProfile{kTriggerProfileStandard};
std::atomic<int> g_gyroMode{kGyroOff}, g_gyroLevel{5};
std::atomic<bool> g_gyroActive{false};
int g_gyroLogged = 0, g_gyroLoggedX = 0;  // the first turns up / down and sideways, to check the axes
// Measurements (startGyroRecording): filled by the polling thread, taken by another once full.
std::mutex g_gyroRecMutex;
std::vector<GyroSample> g_gyroRec;
uint64_t g_gyroRecUntilUs = 0;
std::atomic<int> g_gyroRecState{0};  // 0 idle, 1 recording, 2 done (to be taken)

void applyLightBar(int index, Pad& pad) {
    uint32_t want = pad.lightWanted;
    if (!(want & (1u << 24))) {
        if (pad.lightApplied) {  // reset: the system's colour again
            backend::resetLight(index);
            pad.lightApplied = 0;
            pad.lightStarted = false;
        }
        return;
    }
    const float target[3] = {static_cast<float>((want >> 16) & 0xFF), static_cast<float>((want >> 8) & 0xFF),
                             static_cast<float>(want & 0xFF)};
    if (!pad.lightStarted) {
        std::copy(target, target + 3, pad.light);
        pad.lightStarted = true;
    }
    // ~120 polls a second: 4 % of the way each, most of it in ~0.4 s.
    for (int i = 0; i < 3; ++i) pad.light[i] += (target[i] - pad.light[i]) * 0.04f;
    const uint8_t r = static_cast<uint8_t>(std::lround(pad.light[0])), g = static_cast<uint8_t>(std::lround(pad.light[1])),
                  b = static_cast<uint8_t>(std::lround(pad.light[2]));
    uint32_t shown = (1u << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;
    if (shown == pad.lightApplied) return;
    backend::setLight(index, r, g, b);
    pad.lightApplied = shown;
}

// Trigger motors (an Xbox pad's): the game's levels in the user's strength,
// sent when they change.
void applyTriggerMotors(int index, Pad& pad) {
    uint32_t v = pad.triggers.current();
    int strength = g_triggerStrength;
    const uint8_t level[2] = {static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)};
    const uint8_t out[2] = {triggerMotorLevel(level[0], strength), triggerMotorLevel(level[1], strength)};
    uint32_t packed = (uint32_t(out[0]) << 8) | out[1];
    if (packed == pad.triggerMotorsSent) return;
    if (g_triggerLogging)
        for (int t = 0; t < 2; ++t)
            if (bool is = out[t] != 0; is != (((pad.triggerMotorsSent >> (t ? 0 : 8)) & 0xFF) != 0))
                XC_LOGI("trigger %s: %s (motor %u)", t ? "R2" : "L2", is ? "vibrating" : "still", out[t]);
    backend::setTriggerMotors(index, out[0], out[1], packed ? pad.triggers.remainingMs() : 0);
    pad.triggerMotorsSent = packed;
}

void applyRumble(int index, Pad& pad) {
    uint32_t v;
    if (pad.motors.due(v)) {
        uint8_t large = static_cast<uint8_t>(v >> 8);
        uint8_t small = static_cast<uint8_t>(v);
#if defined(__ANDROID__)
        if (index == 0) {
            backend::setMotors(index, large, small, v ? pad.motors.remainingMs() : 0);
        } else if (backend::padOpen(index)) {
            backend::setMotors(index, large, small, v ? pad.motors.remainingMs() : 0);
        }
#else
        if (backend::padOpen(index))
            backend::setMotors(index, large, small, v ? pad.motors.remainingMs() : 0);
#endif
        setUsbPadRumble(index, large, small);
    }
    TriggerStyle style = backend::triggerStyle(index);
    if (style == TriggerStyle::Motors) return applyTriggerMotors(index, pad);
    if (style != TriggerStyle::Adaptive) return;
    // The triggers, worked out on every poll (the pulses change on their
    // own) and sent when either changes.
    v = pad.triggers.current();
    const uint8_t level[2] = {static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)};
    int strength = g_triggerStrength, hz = g_triggerHz, resistance = g_resistanceActive ? g_triggerResistance.load() : 0;
    bool pulses = g_triggerPulses;
    int profile = g_resistanceActive ? g_triggerProfile.load() : kTriggerProfileStandard;
    uint64_t now = platform::nowMs();
    TriggerCommand want[2];
    for (int t = 0; t < 2; ++t) want[t] = triggerCommand(t, level[t], strength, hz, resistance, pulses, profile, now);
    if (pad.triggerFresh && want[0] == pad.triggerSent[0] && want[1] == pad.triggerSent[1]) return;
    int rc = backend::setTriggerEffects(index, want);
    static int failures = 0;  // a refused effect is sent again each poll: logged a few times
    for (int t = 0; t < 2; ++t) {
        // Vibrating: the motor, or pulses (a feedback while there is a request).
        bool was = pad.triggerFresh && pad.triggerVibrating[t];
        bool is = level[t] && triggerAmplitude(level[t], strength);
        if ((g_triggerLogging && was != is) || (rc != 0 && failures < 6))
            XC_LOGI("trigger %s: %s (mode %d, %u %u %u %u): 0x%08x", t ? "R2" : "L2", is ? "vibrating" : "still", want[t].mode,
                    want[t].data[0], want[t].data[1], want[t].data[2], want[t].data[3], static_cast<unsigned>(rc));
    }
    for (int t = 0; t < 2; ++t) pad.triggerVibrating[t] = level[t] && triggerAmplitude(level[t], strength);
    pad.triggerSent[0] = want[0];
    pad.triggerSent[1] = want[1];
    pad.triggerFresh = rc == 0;
    if (rc != 0) ++failures;
}

}  // namespace

bool inUse(const ControllerState& s) {
    return s.btnA || s.btnB || s.btnX || s.btnY || s.dpadUp || s.dpadDown || s.dpadLeft || s.dpadRight || s.btnL1 ||
           s.btnR1 || s.btnL3 || s.btnR3 || s.btnOptions || s.btnTouchpad || s.btnNexus ||
           s.triggerL2 > 0.15f || s.triggerR2 > 0.15f ||
           std::abs(s.leftStickX) > 0.15f || std::abs(s.leftStickY) > 0.15f ||
           std::abs(s.rightStickX) > 0.15f || std::abs(s.rightStickY) > 0.15f;
}

void slotOpened(int slot) {
    Pad& pad = g_pads[slot];
    pad.motors.applied = pad.triggers.applied = 0;
    pad.triggerFresh = false;
    pad.triggerMotorsSent = 0;
    float b[3];
    float ys = 1.0f, ps = 0.8f;
    getGlobalGyroCalibration(b, ys, ps);
    pad.gyro.bias[0] = b[0];
    pad.gyro.bias[1] = b[1];
    pad.gyro.bias[2] = b[2];
    pad.gyro.yawScale = ys;
    pad.gyro.pitchScale = ps;
}

bool slotLightSet(int slot) { return g_pads[slot].lightApplied != 0; }

void slotClosed(int slot) {
    Pad& pad = g_pads[slot];
    pad.lightApplied = 0;
    pad.lightStarted = false;
    pad.connected = false;
}

void notePadActivity(int slot) {
    if (slot >= 0 && slot < kMaxPads) {
        g_pads[slot].connected = true;
        g_pads[slot].activeAt = platform::nowMs();
    }
}

static std::atomic<bool> g_vibrationEnabled{true};
static std::atomic<bool> g_remoteBackPressed{false};
static std::atomic<bool> g_remoteBackHeld{false};
static std::atomic<bool> g_remoteMenuPressed{false};

void notifyRemoteBackPressed() { g_remoteBackPressed.store(true, std::memory_order_release); }
void notifyRemoteMenuPressed() { g_remoteMenuPressed.store(true, std::memory_order_release); }
bool takeRemoteBackPressed() { return g_remoteBackPressed.exchange(false, std::memory_order_acq_rel); }
bool takeRemoteMenuPressed() { return g_remoteMenuPressed.exchange(false, std::memory_order_acq_rel); }
void setRemoteBackHeld(bool down) { g_remoteBackHeld.store(down, std::memory_order_release); }
bool isRemoteBackHeld() { return g_remoteBackHeld.load(std::memory_order_acquire); }

void setVibrationEnabled(bool on) {
    g_vibrationEnabled.store(on, std::memory_order_relaxed);
    if (!on) {
        for (int i = 0; i < kMaxPads; ++i) {
            g_pads[i].motors.set(0, 0, 0);
            g_pads[i].triggers.set(0, 0, 0);
        }
    }
}

bool vibrationEnabled() {
    return g_vibrationEnabled.load(std::memory_order_relaxed);
}

void setRumble(uint8_t large, uint8_t small, uint32_t durationMs, int pad) {
    if (!g_vibrationEnabled.load(std::memory_order_relaxed)) return;
    if (pad >= 0 && pad < kMaxPads) g_pads[pad].motors.set(large, small, durationMs);
}

std::atomic<bool> g_audioHapticsEnabled{false};

void setAudioHapticsEnabled(bool on) { g_audioHapticsEnabled.store(on, std::memory_order_relaxed); }
bool audioHapticsEnabled() { return g_audioHapticsEnabled.load(std::memory_order_relaxed); }

void setAudioHaptics(uint8_t kick, uint32_t durationMs, int pad) {
    if (!g_vibrationEnabled.load(std::memory_order_relaxed)) return;
    if (!g_audioHapticsEnabled.load(std::memory_order_relaxed)) return;
    if (pad >= 0 && pad < kMaxPads && kick > 0) {
        Pad& p = g_pads[pad];
        if (p.motors.current() == 0) {
            p.motors.set(kick, 0, durationMs);
        }
    }
}

void setTriggerRumble(uint8_t left, uint8_t right, uint32_t durationMs, int pad) {
    if (!g_vibrationEnabled.load(std::memory_order_relaxed) || g_triggerStrength <= 0) left = right = 0;
    if (pad >= 0 && pad < kMaxPads) g_pads[pad].triggers.set(left, right, durationMs);
}

void setCircleConfirms(bool on) { g_circleConfirms = on; }
bool circleConfirms() { return g_circleConfirms; }

void setLightBar(uint8_t r, uint8_t g, uint8_t b, int pad) {
    if (pad >= 0 && pad < kMaxPads) g_pads[pad].lightWanted = (1u << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;
}

void resetLightBar(int pad) {
    if (pad >= 0 && pad < kMaxPads) g_pads[pad].lightWanted = 0;
}

bool padConnected(int index) { return index >= 0 && index < kMaxPads && g_pads[index].connected; }

bool hasGamepad() {
    for (int i = 0; i < kMaxPads; ++i) {
        if (g_pads[i].connected || !usbPadNameFor(i).empty()) return true;
    }
    return false;
}

void setTriggerFeel(int strength, int hzIndex, int resistance, bool pulses, int profile) {
    g_triggerStrength = std::clamp(strength, 0, kTriggerStrengths - 1);
    g_triggerHz = std::clamp(hzIndex, 0, 2);
    g_triggerResistance = std::clamp(resistance, 0, kTriggerResistances - 1);
    g_triggerPulses = pulses;
    g_triggerProfile = std::clamp(profile, 0, kTriggerProfiles - 1);
    if (!g_triggerStrength)
        for (Pad& p : g_pads) p.triggers.set(0, 0, 0);
    // The next poll works the triggers out in the new feel.
}

void setTriggerProfile(int profile) {
    g_triggerProfile = std::clamp(profile, 0, kTriggerProfiles - 1);
}

int triggerProfile() {
    return g_triggerProfile.load();
}

void setTriggerLogging(bool on) { g_triggerLogging = on; }
void setTriggerResistanceActive(bool on) { g_resistanceActive = on; }

void setDeadzone(float left, float right) {
    g_deadzone[0] = std::clamp(left, 0.0f, 0.5f);
    g_deadzone[1] = std::clamp(right, 0.0f, 0.5f);
}

void applyPadSettings(ControllerState& s) {
    if (g_circleConfirms) std::swap(s.btnA, s.btnB);
    if (s.rawLeftX == 0.0f && s.leftStickX != 0.0f) s.rawLeftX = s.leftStickX;
    if (s.rawLeftY == 0.0f && s.leftStickY != 0.0f) s.rawLeftY = s.leftStickY;
    if (s.rawRightX == 0.0f && s.rightStickX != 0.0f) s.rawRightX = s.rightStickX;
    if (s.rawRightY == 0.0f && s.rightStickY != 0.0f) s.rawRightY = s.rightStickY;
    s.leftStickX = s.rawLeftX;
    s.leftStickY = s.rawLeftY;
    s.rightStickX = s.rawRightX;
    s.rightStickY = s.rawRightY;
    radialDeadzone(s.leftStickX, s.leftStickY, g_deadzone[0].load(std::memory_order_relaxed));
    radialDeadzone(s.rightStickX, s.rightStickY, g_deadzone[1].load(std::memory_order_relaxed));

    if (!g_pads[0].connected && g_gyroActive) {
        RawPad pad;
        if (backend::readDeviceMotion(pad)) {
            Pad& slot = g_pads[0];
            int gyroMode = g_gyroMode.load(std::memory_order_relaxed);
            bool gyroAimingTrigger = (gyroMode == kGyroAiming && s.triggerL2 > 0.3f);
            bool gyroAlwaysAiming = (gyroMode == kGyroAlways);
            bool gyroSteeringTrigger = (gyroMode == kGyroSteeringDrive && s.triggerR2 > 0.15f);
            bool gyroAlwaysSteering = (gyroMode == kGyroSteering);
            bool isSteeringMode = (gyroMode == kGyroSteering || gyroMode == kGyroSteeringDrive);
            bool gyroOn = (gyroAlwaysAiming || gyroAimingTrigger || gyroAlwaysSteering || gyroSteeringTrigger);
            if (gyroOn) {
                float dt = pad.gyroDt;
                if (dt <= 0.0f || !std::isfinite(dt)) {
                    uint64_t nowUs = platform::nowUs();
                    dt = (slot.lastGyroUs > 0 && nowUs > slot.lastGyroUs)
                             ? std::clamp(static_cast<float>(nowUs - slot.lastGyroUs) / 1e6f, 0.001f, 0.050f)
                             : 0.016667f;
                    slot.lastGyroUs = nowUs;
                }
                if (isSteeringMode) {
                    float steer = gyroToSteering(pad.gyro, pad.hasAccel ? pad.accel : nullptr,
                                                 g_gyroLevel.load(std::memory_order_relaxed),
                                                 slot.gyro,
                                                 pad.hasOrientation ? pad.orientation : nullptr, dt);
                    s.leftStickX = std::clamp(s.leftStickX + steer, -1.0f, 1.0f);
                } else {
                    if (!slot.gyro.aimingActive) {
                        anchorGyroPosture(slot.gyro, pad.hasOrientation ? pad.orientation : nullptr,
                                          pad.hasAccel ? pad.accel : nullptr);
                    } else if (std::hypot(s.rightStickX, s.rightStickY) > 0.10f) {
                        rebaseGyroPosture(slot.gyro, pad.hasOrientation ? pad.orientation : nullptr);
                    }
                    float gx, gy;
                    gyroToStick(pad.gyro, pad.hasAccel ? pad.accel : nullptr, g_gyroLevel.load(std::memory_order_relaxed),
                                slot.gyro, gx, gy, pad.hasOrientation ? pad.orientation : nullptr, dt);
                    float x = s.rightStickX + gx, y = s.rightStickY + gy, m = std::hypot(x, y);
                    if (m > 1.0f) x /= m, y /= m;
                    s.rightStickX = x;
                    s.rightStickY = y;
                }
            } else {
                slot.lastGyroUs = 0;
                resetGyroPosture(slot.gyro);
            }
        }
    }
}

bool pollPad(int index, ControllerState& out) {
    out = {};
    if (index < 0 || index >= kMaxPads) return false;
    Pad& slot = g_pads[index];
    applyRumble(index, slot);
    if (!backend::padOpen(index)) return false;
    applyLightBar(index, slot);
    RawPad pad;
    slot.connected = backend::readPad(index, pad);
    if (!slot.connected) return false;

    out.connected = true;
    out.dpadUp = pad.dpadUp;
    out.dpadRight = pad.dpadRight;
    out.dpadDown = pad.dpadDown;
    out.dpadLeft = pad.dpadLeft;

    out.btnA = pad.btnA;
    out.btnB = pad.btnB;
    out.btnX = pad.btnX;
    out.btnY = pad.btnY;
    if (g_circleConfirms) std::swap(out.btnA, out.btnB);

    out.btnL1 = pad.btnL1;
    out.btnR1 = pad.btnR1;
    out.btnL3 = pad.btnL3;
    out.btnR3 = pad.btnR3;

    out.btnOptions = pad.btnOptions;
    out.btnTouchpad = pad.btnTouchpad;
    out.btnNexus = pad.btnNexus;

    out.rawLeftX = out.leftStickX = pad.leftX;
    out.rawLeftY = out.leftStickY = pad.leftY;
    out.rawRightX = out.rightStickX = pad.rightX;
    out.rawRightY = out.rightStickY = pad.rightY;
    radialDeadzone(out.leftStickX, out.leftStickY, g_deadzone[0].load(std::memory_order_relaxed));
    radialDeadzone(out.rightStickX, out.rightStickY, g_deadzone[1].load(std::memory_order_relaxed));

    out.triggerL2 = pad.l2;
    out.triggerR2 = pad.r2;
    const bool physicalButtonsOrSticksUsed = inUse(out);

    // Gyro aiming & steering: in a game (menu closed), always or conditionally.
    int gyroMode = g_gyroMode.load(std::memory_order_relaxed);
    bool gyroAimingTrigger = (gyroMode == kGyroAiming && out.triggerL2 > 0.3f);
    bool gyroAlwaysAiming = (gyroMode == kGyroAlways);
    bool gyroSteeringTrigger = (gyroMode == kGyroSteeringDrive && out.triggerR2 > 0.15f);
    bool gyroAlwaysSteering = (gyroMode == kGyroSteering);

    bool isSteeringMode = (gyroMode == kGyroSteering || gyroMode == kGyroSteeringDrive);
    bool gyroOn = g_gyroActive && (gyroAlwaysAiming || gyroAimingTrigger || gyroAlwaysSteering || gyroSteeringTrigger);
    const float gyroRecThumbX = out.rightStickX, gyroRecThumbY = out.rightStickY;
    float gyroRecOutX = 0, gyroRecOutY = 0, gyroRecDt = 0;
    if (gyroOn) {
        float dt = pad.gyroDt;
        if (dt <= 0.0f || !std::isfinite(dt)) {
            uint64_t nowUs = platform::nowUs();
            dt = (slot.lastGyroUs > 0 && nowUs > slot.lastGyroUs)
                     ? std::clamp(static_cast<float>(nowUs - slot.lastGyroUs) / 1e6f, 0.001f, 0.050f)
                     : 0.016667f;
            slot.lastGyroUs = nowUs;
        }

        if (isSteeringMode) {
            float steer = gyroToSteering(pad.gyro, pad.hasAccel ? pad.accel : nullptr,
                                         g_gyroLevel.load(std::memory_order_relaxed),
                                         slot.gyro,
                                         pad.hasOrientation ? pad.orientation : nullptr, dt);
            float x = out.leftStickX + steer;
            out.leftStickX = std::clamp(x, -1.0f, 1.0f);
            if (std::abs(steer) > 0.5f && g_gyroLogged < 4) {
                XC_LOGI("gyro steering: roll %.2f rad/s, grav %.2f,%.2f,%.2f -> steer %.2f (dt %.4f)",
                        pad.gyro[2], pad.accel[0], pad.accel[1], pad.accel[2], steer, dt);
                ++g_gyroLogged;
            }
        } else {
            // Closed-loop posture tracking: anchor reference orientation when entering aiming
            // or when manually slewing with the right thumbstick (post-deadzone).
            if (!slot.gyro.aimingActive) {
                anchorGyroPosture(slot.gyro, pad.hasOrientation ? pad.orientation : nullptr,
                                  pad.hasAccel ? pad.accel : nullptr);
            } else if (std::hypot(out.rightStickX, out.rightStickY) > 0.10f) {
                rebaseGyroPosture(slot.gyro, pad.hasOrientation ? pad.orientation : nullptr);
            }
            float gx, gy;
            gyroToStick(pad.gyro, pad.hasAccel ? pad.accel : nullptr, g_gyroLevel.load(std::memory_order_relaxed),
                        slot.gyro, gx, gy, pad.hasOrientation ? pad.orientation : nullptr, dt);
            gyroRecOutX = gx, gyroRecOutY = gy, gyroRecDt = dt;
            float x = out.rightStickX + gx, y = out.rightStickY + gy, m = std::hypot(x, y);
            if (m > 1.0f) x /= m, y /= m;
            out.rightStickX = x;
            out.rightStickY = y;
            // The first few turns each way, to check the axes.
            bool sideways = std::abs(gx) > 0.5f && std::abs(gx) > std::abs(gy);
            int& logged = sideways ? g_gyroLoggedX : g_gyroLogged;
            if (logged < 4 && std::max(std::abs(gx), std::abs(gy)) > 0.5f)
                XC_LOGI("gyro: pitch %.2f yaw %.2f roll %.2f rad/s, gravity %.2f,%.2f,%.2f -> stick %.2f,%.2f (dt %.4f)", pad.gyro[0],
                        pad.gyro[1], pad.gyro[2], pad.accel[0], pad.accel[1], pad.accel[2], gx, gy, dt), ++logged;
        }
    } else {
        slot.lastGyroUs = 0;
        resetGyroPosture(slot.gyro);
    }

    if (index == 0 && g_gyroRecState.load(std::memory_order_relaxed) == 1) {
        std::lock_guard<std::mutex> lock(g_gyroRecMutex);
        const uint64_t nowUs = platform::nowUs();
        if (nowUs >= g_gyroRecUntilUs || g_gyroRec.size() >= g_gyroRec.capacity()) {
            g_gyroRecState = 2;
        } else {
            GyroSample smp{};
            smp.us = nowUs;
            for (int i = 0; i < 3; ++i) smp.gyro[i] = pad.gyro[i], smp.accel[i] = pad.accel[i];
            for (int i = 0; i < 4; ++i) smp.quat[i] = pad.orientation[i];
            smp.thumbX = gyroRecThumbX, smp.thumbY = gyroRecThumbY;
            smp.l2 = out.triggerL2;
            smp.outX = gyroRecOutX, smp.outY = gyroRecOutY;
            smp.dt = gyroRecDt;
            smp.flags = (pad.hasAccel ? 1u : 0u) | (pad.hasOrientation ? 2u : 0u) | (gyroOn ? 4u : 0u);
            g_gyroRec.push_back(smp);
        }
    }

    if (pad.touching) {
        out.touching = true;
        out.touchSecond = pad.touchSecond;
        out.touchX = pad.touchX;
        out.touchY = pad.touchY;
    }
    if (physicalButtonsOrSticksUsed) slot.activeAt = platform::nowMs();

    return true;
}

uint64_t padActiveAt(int index) { return index >= 0 && index < kMaxPads ? g_pads[index].activeAt.load() : 0; }
void setGyro(int mode, int level) {
    g_gyroMode = std::clamp(mode, 0, 4);
    g_gyroLevel = std::clamp(level, 1, kGyroLevels);
}

void setGyroActive(bool on) { g_gyroActive = on; }

void startGyroRecording(int seconds) {
    std::lock_guard<std::mutex> lock(g_gyroRecMutex);
    seconds = std::clamp(seconds, 1, 180);
    g_gyroRec.clear();
    g_gyroRec.reserve(static_cast<size_t>(seconds) * 1100);
    g_gyroRecUntilUs = platform::nowUs() + static_cast<uint64_t>(seconds) * 1000000u;
    g_gyroRecState = 1;
}

bool gyroRecordingTake(std::vector<GyroSample>& out) {
    if (g_gyroRecState.load(std::memory_order_relaxed) == 1) {
        std::lock_guard<std::mutex> lock(g_gyroRecMutex);
        if (platform::nowUs() >= g_gyroRecUntilUs) g_gyroRecState = 2;  // no poll came to end it
    }
    if (g_gyroRecState.load(std::memory_order_relaxed) != 2) return false;
    std::lock_guard<std::mutex> lock(g_gyroRecMutex);
    out.swap(g_gyroRec);
    g_gyroRec.clear();
    g_gyroRecState = 0;
    return true;
}

void setGyroCalibration(const float bias[3], float yawScale, float pitchScale) {
    setGlobalGyroCalibration(bias, yawScale, pitchScale);
    for (Pad& p : g_pads) {
        if (bias) {
            p.gyro.bias[0] = bias[0];
            p.gyro.bias[1] = bias[1];
            p.gyro.bias[2] = bias[2];
        } else {
            p.gyro.bias[0] = p.gyro.bias[1] = p.gyro.bias[2] = 0.0f;
        }
        p.gyro.yawScale = yawScale;
        p.gyro.pitchScale = pitchScale;
    }
}

}  // namespace xc::input
