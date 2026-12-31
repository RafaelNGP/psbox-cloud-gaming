// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// In-stream on-screen keyboard (OSK) for GeForce NOW / mouse-and-keyboard
// streams (e.g. Battle.net, Steam, EA App, Ubisoft Connect login dialogs).
// Modeled after OpenNOW-PS5's StreamKeyboard: 5-row QWERTY layout with
// modifiers, @/.com email helpers, Top/Bottom dock toggle, live typed echo
// strip with L3 privacy mask, controller-only shortcuts, touch-tap support,
// and paced 32 ms hold / 32 ms gap keystroke emission (plus UTF-8 text-to-
// keystroke pacing for Android/console system IME input).
#pragma once

#include "input/kbm.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "ui/strings.h"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace xc::ui {

class StreamKeyboard {
public:
    static constexpr int kW = 1360;
    static constexpr int kH = 420;
    static constexpr int kX = (1920 - kW) / 2;
    static constexpr int kYBottom = 1080 - kH - 36;
    static constexpr int kYTop = 36;
    static constexpr int kY = kYBottom;
    static constexpr uint64_t kHoldMs = 32;
    static constexpr uint64_t kGapMs = 32;

    // Remote guest keyboard layout for GFN sessions (matches GfnSessionClient::setLanguage).
    enum class TargetLayout : uint8_t {
        UsQwerty,
        PtBr,
        EsEs,
        FrFr,
        DeDe,
        ItIt,
    };

    static TargetLayout targetLayoutForLanguage(Language lang);

    explicit StreamKeyboard(const Fonts& fonts) : fonts_(fonts) {}

    void open();
    // Closes the visual overlay without dropping queued/in-flight strokes so
    // paced 32 ms keystrokes and macros (e.g. ".com") drain cleanly via pump().
    void close();
    bool isOpen() const { return open_; }

    // Top/Bottom dock placement (toggled via R1 or the Move key).
    bool dockTop() const { return dockTop_; }
    void setDockTop(bool top) { dockTop_ = top; }
    void toggleDock() { dockTop_ = !dockTop_; }
    int posY() const { return dockTop_ ? kYTop : kYBottom; }

    // Glyph confirmation swap (Circle confirms vs Cross confirms) for hints.
    bool circleConfirms() const { return circleConfirms_; }
    void setCircleConfirms(bool cc) { circleConfirms_ = cc; }

    // Remote keyboard layout used to map OSK characters/symbols accurately.
    TargetLayout targetLayout() const { return targetLayout_; }
    void setTargetLayout(TargetLayout layout) { targetLayout_ = layout; }

    // Live echo strip (recently typed characters, with L3 privacy mask).
    const std::string& echoText() const { return echo_; }
    std::string displayedEcho() const;
    bool echoMasked() const { return maskEcho_; }
    void setEchoMasked(bool masked) { maskEcho_ = masked; }
    void toggleEchoMask() { maskEcho_ = !maskEcho_; }
    void clearEcho() { echo_.clear(); }

    // Handles controller D-pad/stick navigation and controller-only shortcuts:
    // accept = press focused key, back = close, square/X = Backspace,
    // triangle/Y = Space, L1 = Shift toggle, R1 = Dock Top/Bottom,
    // L3 = Echo privacy mask, options = Enter.
    // Returns true while consumed; sets `closed` when user closes the keyboard.
    bool handle(const NavInput& in, bool& closed);

    // Touch tap in 1920x1080 logical coordinates. Returns true if inside keyboard bounds.
    bool onTouchTap(float screenX, float screenY, bool& closed);

    // Converts UTF-8 text (e.g. from Android/PS5 system IME) into paced VK strokes,
    // transliterating common Latin diacritics and logging any unsupported codepoints.
    void enqueueText(const std::string& text, bool appendEnter = false);

    // Enqueues a single virtual key press (optional Shift/Ctrl/Alt modifiers).
    void enqueueKey(uint8_t vk, bool withShift = false, bool withCtrl = false, bool withAlt = false);

    // Drains paced KeyDown/KeyUp events into `outKeys` based on monotonic `nowMs`.
    void pump(uint64_t nowMs, std::vector<input::KeyEvent>& outKeys);

    // Releases any currently held key/modifier and clears pending queue.
    void releaseHeld(std::vector<input::KeyEvent>& outKeys);

    bool hasPending() const { return !queue_.empty() || activeStroke_.holding; }

    Canvas render() const;
    void render(Canvas& out) const;

    // Inspection helpers for tests
    int cursorRow() const { return row_; }
    int cursorCol() const { return col_; }
    bool shiftActive() const { return shift_; }
    bool capsActive() const { return caps_; }
    bool ctrlActive() const { return ctrl_; }
    bool altActive() const { return alt_; }

private:
    struct Stroke {
        uint8_t vk = 0;
        bool shift = false;
        bool ctrl = false;
        bool alt = false;
    };

    struct ActiveStroke {
        bool holding = false;
        bool inGap = false;
        Stroke stroke{};
        uint64_t untilMs = 0;
    };

    void activateKey(int r, int c, bool& closed);
    void enqueueAsciiChar(char ch, bool withCtrl = false, bool withAlt = false);
    void appendEchoChar(char ch);
    void popEchoChar();
    Rect echoMaskBadgeRect() const;

    const Fonts& fonts_;
    bool open_ = false;
    bool dockTop_ = false;
    bool circleConfirms_ = false;
    bool maskEcho_ = false;
    TargetLayout targetLayout_ = TargetLayout::UsQwerty;
    int row_ = 1;
    int col_ = 1;
    bool shift_ = false;
    bool caps_ = false;
    bool ctrl_ = false;
    bool alt_ = false;
    std::string echo_;
    std::deque<Stroke> queue_;
    ActiveStroke activeStroke_{};
};

}  // namespace xc::ui
