// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace xc::ui {
struct NavInput {
    bool up = false, down = false, left = false, right = false;
    bool upHeld = false, downHeld = false, leftHeld = false, rightHeld = false;
    bool accept = false, acceptHeld = false, back = false, esc = false, options = false;
    bool l1 = false, l1Held = false, r1 = false, r1Held = false, driftHeld = false;
    bool square = false, squareHeld = false, triangle = false, r3 = false, l3 = false;
    bool l2 = false, r2 = false;  // pressed (triggers past halfway)
    bool viewPressed = false;
    bool touchpad = false;  // held right now (sign out needs a 5 s hold)
    float stickX = 0, stickY = 0;  // the left stick, -1..1 (the colour picker)
    // For the Settings testers: the D-pad alone (with repeat), the sticks
    // before the dead zone, and how far the triggers are pressed (0..1).
    bool dpadLeft = false, dpadRight = false;
    float rawLX = 0, rawLY = 0, rawRX = 0, rawRY = 0;
    float l2Analog = 0, r2Analog = 0;
    // The pad's buttons pressed since the last pass, a bit per input::PadFn
    // index (input::padButtons(), the menus' own reading of the pad): the
    // Controller buttons screen waiting for a press.
    uint32_t padPressed = 0;
    // Smooth scrolling (the right stick, or the touchpad with inertia):
    // rows down (+) / up (-) and cards right (+) / left (-) to move now.
    int scrollRows = 0, scrollCards = 0;
    uint64_t nowMs = 0;
};
} // namespace xc::ui
