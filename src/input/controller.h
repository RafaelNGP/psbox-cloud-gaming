// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#pragma once

#include <vector>
#include "input/input_ext.h"

#include <cstdint>
#include <string>

namespace xc::input {

struct ControllerState {
    bool connected = false;

    // Digital Buttons
    bool dpadUp = false;
    bool dpadDown = false;
    bool dpadLeft = false;
    bool dpadRight = false;

    bool btnA = false; // Cross on DualSense
    bool btnB = false; // Circle on DualSense
    bool btnX = false; // Square on DualSense
    bool btnY = false; // Triangle on DualSense

    bool btnL1 = false;
    bool btnR1 = false;
    bool btnL3 = false; // Left stick click
    bool btnR3 = false; // Right stick click

    bool btnOptions = false; // Menu
    bool btnTouchpad = false; // View / Select
    bool btnNexus = false;    // the Xbox button (from the game menu; the PS button stays the system's)

    // Analog axes [-1.0 .. 1.0], after the dead zone
    float leftStickX = 0.0f;
    float leftStickY = 0.0f;
    float rightStickX = 0.0f;
    float rightStickY = 0.0f;
    // The same before it (the Settings stick tester)
    float rawLeftX = 0.0f, rawLeftY = 0.0f, rawRightX = 0.0f, rawRightY = 0.0f;

    // Triggers [0.0 .. 1.0]
    float triggerL2 = 0.0f;
    float triggerR2 = 0.0f;

    // A finger on the touchpad, at (touchX, touchY) in [0, 1] from the top left;
    // `touchSecond` when a second finger is down too.
    bool touching = false, touchSecond = false;
    float touchX = 0.0f, touchY = 0.0f;
};

// Up to four DualSense: pad 0 belongs to the user who started the app, the
// others to the other signed-in users (each PS5 controller is tied to a
// user), in the order they appear. On the desktop each gamepad plugged in
// takes the first free slot.
constexpr int kMaxPads = 4;

bool init();
void shutdown();
// Pad 0 (the menus); on the desktop the lowest slot with a pad, so the
// menus still answer when the first pad was unplugged.
bool poll(ControllerState& out);
// Any pad; false (and `out` cleared) when there is none at `index`.
bool pollPad(int index, ControllerState& out);
// Looks for users who signed in or out since (about once a second).
void refreshPads();
// Whether the pad at `index` answered its last poll, and its user's name
// (empty when the slot is free).
bool padConnected(int index);
// True if any pad slot has a physical gamepad or USB controller connected.
bool hasGamepad();
// When pad `index` was last used (a button or a stick pushed), ms; 0 never.
uint64_t padActiveAt(int index);
// A button pressed or a stick / trigger pushed past halfway.
bool inUse(const ControllerState& s);
std::string padUserName(int index);
int32_t padUserId(int index = 0);
// The pad's own name ("DualSense Wireless Controller"...) where the system
// gives one (desktop); empty on the PS5, where a pad goes by its user.
std::string padDeviceName(int index);
// Rumble, 0..255 per motor (large = low frequency, small = high frequency),
// for `durationMs` (0 = until changed). Any thread; polling applies it.
void setRumble(uint8_t large, uint8_t small, uint32_t durationMs, int pad = 0);
void setVibrationEnabled(bool on);
bool vibrationEnabled();
// Sub-bass audio-to-haptics pulse (when no active game rumble is running)
void setAudioHaptics(uint8_t kick, uint32_t durationMs = 60, int pad = 0);
void setAudioHapticsEnabled(bool on);
bool audioHapticsEnabled();
// Vibration in the triggers (Xbox impulse triggers), 0..255 each; the
// DualSense's adaptive triggers vibrate along their whole travel.
void setTriggerRumble(uint8_t left, uint8_t right, uint32_t durationMs, int pad = 0);
// Stick dead zone, 0..0.5 of the travel.
// Each stick's own dead zone (0..1 of the travel): a drifting stick can
// have a bigger one.
void setDeadzone(float left, float right);
// A pad read some other way (USB, pad_usb.h) as the DualSense's are: the
// dead zones above on its sticks (rawLeftX... kept) and the Circle / Cross
// swap below.
void applyPadSettings(ControllerState& s);
// Circle reported as Cross (Xbox A) and Cross as Circle, everywhere.
void setCircleConfirms(bool on);
bool circleConfirms();
// How the triggers feel (input/tuning.h): vibration strength 0 (off:
// setTriggerRumble() is ignored) to kTriggerStrengths - 1, the frequency
// choice (index), the resistance (weight) and the style (pulses of the
// resistance instead of the motor vibrating). Profile: 0 Standard, 1 Shooter, 2 Racing.
void setTriggerFeel(int strength, int hzIndex, int resistance, bool pulses, int profile = 0);
void setTriggerProfile(int profile);
int triggerProfile();
// Logs each time a trigger starts or stops vibrating (the Settings tester).
void setTriggerLogging(bool on);
// The resistance (setTriggerFeel) only weighs the triggers while this is on:
// in a game and in the Settings tester, not while browsing the menus.
void setTriggerResistanceActive(bool on);
// The light bar eases (~0.4 s) to this colour; reset gives it back to the
// system (the player's colour). Any thread; polling applies it.
void setLightBar(uint8_t r, uint8_t g, uint8_t b, int pad = 0);
void resetLightBar(int pad = 0);
// Gyro aiming (input/gyro.h): the mode (off, always, while L2 is held)
// and the intensity 1..kGyroLevels; it only moves the right stick while
// active (in a game with its menu closed).
void setGyro(int mode, int level);
void setGyroActive(bool on);
// Enables/disables hardware IMU sensors (gyro/accel) so the device doesn't poll
// sensors while idle in menus or the Loft.
void setSensorsActive(bool on);
void setGyroCalibration(const float bias[3], float yawScale, float pitchScale);
// Measurements only (autoplay "bench", gyro.req): pad 0's motion sensors and
// what gyro aiming made of them, each poll, for `seconds`; then
// gyroRecordingTake() gives the samples once (empty until it is over).
struct GyroSample {
    uint64_t us;         // platform::nowUs()
    float gyro[3];       // rad/s, as read
    float accel[3];      // g
    float quat[4];       // the pad's fused orientation (x, y, z, w)
    float thumbX, thumbY;  // the right stick, after its dead zone, before the gyro's push
    float l2;
    float outX, outY;    // gyro aiming's push (0 while it is off)
    float dt;            // the step given to gyroToStick (0 while it is off)
    uint32_t flags;      // 1 accel read, 2 orientation read, 4 gyro aiming on
};
void startGyroRecording(int seconds);
bool gyroRecordingTake(std::vector<GyroSample>& out);
// DualSense: suppresses vibration and trigger effect bleed while embedded mic is active
void setEmbeddedMicActive(bool active, int pad = 0);

enum class HapticType {
    Click = 0,
    Tick = 1,
    HeavyClick = 2,
};

#if defined(__ANDROID__)
void androidTriggerHaptic(int type);
inline void triggerHaptic(HapticType type = HapticType::Click) {
    if (!vibrationEnabled()) return;
    androidTriggerHaptic(static_cast<int>(type));
}
#else
inline void androidTriggerHaptic(int type) { (void)type; }
inline void triggerHaptic(HapticType type = HapticType::Click) {
    (void)type;
}
#endif

} // namespace xc::input
