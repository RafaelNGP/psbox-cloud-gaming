// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "ui/stream_menu.h"
#include "ui/session_choices.h"
#include "ui/image_cache.h"
#include "input/pad_usb.h"
#include "app/shell.h"

#include "ui/cloud_time.h"
#include "ui/strings.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "ui/app_ui_internal.h"
#include "platform/platform.h"

#include <algorithm>
#include <cstdio>

namespace xc::ui {

namespace {

constexpr Color kDark = rgba(20, 20, 20);
constexpr Color kWarnColor = rgba(255, 176, 32);  // the connection warning

const char* resolutionName(int r) {
    return r == 1 ? "720p"
         : r == 4 ? "1080p HQ"
         : r == 2 ? tr(Str::ResBest)
                  : "1080p";
}

std::string fmt(const char* f, double v) {
    char b[32];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

struct StreamMenuPolicy {
    bool unifiedMenu;          // single unified list (kAndroidOrder), no General/Controls split
    bool showTouchItems;       // touch overlay / vibration / mic rows shown
    bool showTabBar;           // tab header, L1/R1 switching, Q/E & L1/R1 footer hints, tab tap
    bool pixelScroll;          // scrollPixelOffset_-driven viewport + snap on drag/d-pad
    bool pinLeaveRowToBottom;  // push Leave row down toward stats separator on non-Controls tabs
    int rowHeight;
    int listTop;
    int fontPx;
    int maxVisible;
};

constexpr StreamMenuPolicy streamMenuPolicy() {
#if defined(XC_PLATFORM_MOBILE)
    return {
        .unifiedMenu = true,
        .showTouchItems = true,
        .showTabBar = false,
        .pixelScroll = true,
        .pinLeaveRowToBottom = false,
        .rowHeight = 50,
        .listTop = 110,
        .fontPx = 23,
        .maxVisible = 10,
    };
#else
    return {
        .unifiedMenu = false,
        .showTouchItems = false,
        .showTabBar = true,
        .pixelScroll = false,
        .pinLeaveRowToBottom = true,
        .rowHeight = 38,
        .listTop = 128,
        .fontPx = 18,
        .maxVisible = 14,
    };
#endif
}

constexpr StreamMenuPolicy kPolicy = streamMenuPolicy();

int effectiveRowHeight(const Fonts& fonts) {
    return fonts.scale() == 1.0f ? kPolicy.rowHeight : fonts.scaleMetric(kPolicy.rowHeight);
}

int effectiveMaxVisible(const Fonts& fonts) {
    if (fonts.scale() == 1.0f) return kPolicy.maxVisible;
    const int rowH = effectiveRowHeight(fonts);
    const int availH = 704 - 18 - kPolicy.listTop;
    return std::max(6, availH / rowH);
}

int computeStartIndex(int totalShown, int selIdx, float scrollPixelOffset, const Fonts& fonts) {
    const int maxVis = effectiveMaxVisible(fonts);
    const int rowH = effectiveRowHeight(fonts);
    if (totalShown <= maxVis) return 0;
    const int maxStart = totalShown - maxVis;
    if (kPolicy.pixelScroll) {
        return std::clamp(static_cast<int>(scrollPixelOffset / rowH), 0, maxStart);
    }
    return std::clamp(selIdx - maxVis / 2, 0, maxStart);
}

}  // namespace

bool StreamMenu::itemInTab(int item, MenuTab tab) const {
    if (loftGuest_) return item == Leave;
    if (tab == MenuTab::Guitar)
        return item == XboxButton || item == PlayerItem || item == StrumItem || item == TiltItem || item == Leave ||
               (item >= GuitarLane0 && item <= GuitarReset);
    if (item >= GuitarLane0 && item <= GuitarReset) return false;
    if (kPolicy.unifiedMenu) {
        (void)tab;
        for (int it : kAndroidOrder) {
            if (it == item) return true;
        }
        return false;
    }
    if (tab == MenuTab::General) {
        return item == XboxButton || item == VirtualMouseItem || item == VirtualKeyboardItem || item == TouchOverlayItem || item == TouchInvertSticksItem ||
               item == TouchLayoutStudioItem || item == MicMuteItem ||
               item == Stats || item == Upscaler || item == Sharpness || item == Deband ||
               item == Resolution || item == VideoDecoderItem || item == FpsLimiterItem ||
               item == BitrateLimiterItem || item == VrrItem ||
               item == SessionItem || item == ReloadStreamItem || item == Leave;
    }
    // Controls
    return item == PlayerItem || item == ConfirmItem || item == Triggers ||
           item == DeadzoneItem || item == TouchpadShortcutsItem || item == GyroItem ||
           item == AudioHapticsItem || item == PadSpeakerVolumeItem;
}

bool StreamMenu::itemShown(int item) const {
    if (item == SessionItem && homeConsole_) return false;
    if (item == XboxButton && gfnStream_) return false;
    if (item == Profile) return false;
    if (item >= GuitarLane0 && item <= GuitarReset) return activeTab_ == MenuTab::Guitar;
    if (!itemInTab(item, activeTab_)) return false;
    switch (item) {
    case TouchOverlayItem:
    case TouchOpacityItem:
    case TouchInvertSticksItem:
    case TouchLayoutStudioItem:
    case VibrationItem:
    case MicMuteItem:
        return kPolicy.showTouchItems;
    case VirtualMouseItem:
    case VirtualKeyboardItem: return mouseKeyboard_ || gfnStream_;
    case VideoDecoderItem: return true;
    case FpsLimiterItem: return true;
    case BitrateLimiterItem: return true;
    case VrrItem: return caps_.highRefresh;
    case Upscaler: return caps_.upscalers;
    case Sharpness: return caps_.sharpen;
    case Deband: return caps_.deband;
    case Triggers: return caps_.triggerRumble || caps_.adaptiveTriggers;
    case AudioHapticsItem: return caps_.triggerRumble || caps_.adaptiveTriggers;
    case GyroItem: return caps_.gyro;
    case PadSpeakerVolumeItem: return caps_.triggerRumble || caps_.adaptiveTriggers;
    case TouchpadShortcutsItem: return caps_.touchpad;
    case PlayerItem: return usbOwnerPlayer_ >= 0;
    case StrumItem: return usbOwnerPlayer_ >= 0 && usbOwnerGuitar_;
    case TiltItem: return usbOwnerPlayer_ >= 0 && usbOwnerGuitar_;
    default: return true;
    }
}

void StreamMenu::selectFirstItem() {
    scrollPixelOffset_ = 0.0f;
    int shownList[ItemCount];
    int selIdx = 0;
    if (collectShownItems(shownList, selIdx) > 0) {
        selected_ = shownList[0];
    }
}

int StreamMenu::collectShownItems(int* out, int& selIdx) const {
    int totalShown = 0;
    selIdx = 0;
    if (kPolicy.unifiedMenu) {
        for (int i : kAndroidOrder) {
            if (!itemShown(i)) continue;
            if (i == selected_) selIdx = totalShown;
            out[totalShown++] = i;
        }
    } else {
        for (int i = 0; i < ItemCount; ++i) {
            if (!itemShown(i)) continue;
            if (i == selected_) selIdx = totalShown;
            out[totalShown++] = i;
        }
    }
    return totalShown;
}

void StreamMenu::setCapabilities(const UiCaps& caps) {
    caps_ = caps;
    if (onSessionTab()) return;
    while (!itemShown(selected_)) selectFirstItem();
}

void StreamMenu::setProfileValues(int resolution, int sharpness, int deband, int upscaler,
                                  int triggerStrength, int deadzone, bool circleConfirms,
                                  bool hasCustomProfile) {
    resolution_ = applied_ = resolution;
    sharpness_ = sharpness;
    deband_ = deband;
    upscaler_ = upscaler;
    triggerStrength_ = triggerStrength;
    deadzone_ = deadzoneRight_ = deadzone;
    circleConfirms_ = circleConfirms;
    hasCustomProfile_ = hasCustomProfile;
}

void StreamMenu::open(int resolution, bool stats, int sharpness, int deband, int upscaler, bool homeConsole,
                      bool allow1440, bool hasCustomProfile, int triggerStrength, int deadzone,
                      bool circleConfirms, float micLevel, bool micMuted, int padSpeakerVolume) {
    open_ = true;
    homeConsole_ = homeConsole;
    allow1440_ = allow1440;
    stats_ = stats;
    sharpness_ = sharpness;
    deband_ = deband;
    upscaler_ = upscaler;
    hasCustomProfile_ = hasCustomProfile;
    triggerStrength_ = triggerStrength;
    deadzone_ = deadzoneRight_ = deadzone;
    circleConfirms_ = circleConfirms;
    micLevel_ = micLevel;
    micMuted_ = micMuted;
    padSpeakerVolume_ = std::clamp(padSpeakerVolume, 0, 100);
    activeTab_ = usbOwnerGuitar_ && usbOwnerPlayer_ >= 0 ? MenuTab::Guitar : MenuTab::General;
    if (gfnStream_ || loftGuest_) selectFirstItem();
    else selected_ = XboxButton;
    scrollPixelOffset_ = 0.0f;
    resolution_ = applied_ = resolution;
    resolutionAsked_ = false;
    statsCustomizing_ = false;
    statsCustomIndex_ = 0;
    touchpadCustomizing_ = false;
    touchpadCustomIndex_ = 0;
    gyroDialog_.close();
    stickDialog_.close();
    triggerDialog_.close();
}

void StreamMenu::update(uint64_t nowMs) {
    if (!open_) return;
    if (gyroDialog_.isOpen()) {
        gyroDialog_.update(nowMs);
    }
    if (stickDialog_.isOpen()) {
        stickDialog_.update(nowMs);
    }
    if (triggerDialog_.isOpen()) {
        triggerDialog_.update(nowMs);
    }
}

MenuAction StreamMenu::handle(const NavInput& navIn) {
    NavInput in = navIn;
    if (!open_) return MenuAction::None;
    if (onSessionTab()) {
        if (in.back || in.options) {
            if (onAppearance()) {
                setTab(MenuTab::Session);
                sessionRow_ = 3;
            } else {
                setTab(MenuTab::General);
                selected_ = SessionItem;
            }
            return MenuAction::None;
        }
        const int rows = sessionRows();
        if (in.up || in.down) sessionRow_ = (sessionRow_ + (in.up ? -1 : 1) + rows) % rows;
        if (in.left || in.right || in.accept) {
            const int option = sessionOption(sessionRow_);
            if (option == kAppearanceRow) {
                if (in.accept) setTab(MenuTab::SessionAppearance);
                return MenuAction::None;
            }
            if (option == kSkipReconnectRow) {
                skipOnce = !skipOnce;
                return MenuAction::SkipOnce;
            }
            cycleOverride(sessionOverrides, option, in.left ? -1 : 1);
            return MenuAction::SessionOptions;
        }
        return MenuAction::None;
    }

    if (gyroDialog_.isOpen()) {
        gyroDialog_.handleInput(in);
        if (gyroDialog_.takeCalibrationRequest()) return MenuAction::GyroCalibrate;
        if (!gyroDialog_.isOpen()) {
            gyroLevel_ = gyroDialog_.level();
            gyroYawScale_ = gyroDialog_.yawScale();
            gyroPitchScale_ = gyroDialog_.pitchScale();
            const float* b = gyroDialog_.bias();
            if (b) {
                gyroBias_[0] = b[0]; gyroBias_[1] = b[1]; gyroBias_[2] = b[2];
            }
            return MenuAction::Gyro;
        }
        return MenuAction::None;
    }

    if (stickDialog_.isOpen()) {
        stickDialog_.handleInput(in);
        deadzone_ = stickDialog_.deadzoneLeft();
        deadzoneRight_ = stickDialog_.deadzoneRight();
        if (!stickDialog_.isOpen()) {
            return MenuAction::Deadzone;
        }
        return MenuAction::None;
    }

    if (triggerDialog_.isOpen()) {
        triggerDialog_.handleInput(in);
        triggerStrength_ = triggerDialog_.strength();
        triggerHz_ = triggerDialog_.hz();
        triggerResistance_ = triggerDialog_.resistance();
        triggerPulses_ = triggerDialog_.pulses();
        triggerProfile_ = triggerDialog_.profile();
        if (!triggerDialog_.isOpen()) {
            return MenuAction::Triggers;
        }
        return MenuAction::None;
    }

    if (statsCustomizing_) {
        if (in.back) {
            statsCustomizing_ = false;
            return MenuAction::Stats;
        }
        if (in.options) {
            statsCustomizing_ = false;
            open_ = false;
            return MenuAction::Close;
        }
        constexpr int kCount = 8;
        if (in.up) statsCustomIndex_ = (statsCustomIndex_ + kCount - 1) % kCount;
        if (in.down) statsCustomIndex_ = (statsCustomIndex_ + 1) % kCount;
        if (in.accept || in.left || in.right) {
            static constexpr uint32_t kMasks[kCount] = {
                StatsFps, StatsBitrate, StatsLatency, StatsLoss,
                StatsGraph, StatsDelay, StatsQp, StatsMic
            };
            statsMask_ ^= kMasks[statsCustomIndex_];
            return MenuAction::Stats;
        }
        return MenuAction::None;
    }

    if (touchpadCustomizing_) {
        if (in.back) {
            touchpadCustomizing_ = false;
            return MenuAction::TouchpadShortcuts;
        }
        if (in.options) {
            touchpadCustomizing_ = false;
            open_ = false;
            return MenuAction::Close;
        }
        constexpr int kRows = 7;  // 6 triggers + Reset to default
        if (in.up) touchpadCustomIndex_ = (touchpadCustomIndex_ + kRows - 1) % kRows;
        if (in.down) touchpadCustomIndex_ = (touchpadCustomIndex_ + 1) % kRows;
        input::TouchpadAction* fields[6] = {
            &touchpadShortcuts_.swipeUp,    &touchpadShortcuts_.swipeDown,
            &touchpadShortcuts_.swipeLeft,  &touchpadShortcuts_.swipeRight,
            &touchpadShortcuts_.clickLeft,  &touchpadShortcuts_.clickRight,
        };
        if (touchpadCustomIndex_ < 6) {
            if (in.left || in.right || in.accept) {
                int dir = in.left ? -1 : 1;
                int cur = static_cast<int>(*fields[touchpadCustomIndex_]);
                int next = (cur + input::kTouchpadActions + dir) % input::kTouchpadActions;
                *fields[touchpadCustomIndex_] = static_cast<input::TouchpadAction>(next);
                return MenuAction::TouchpadShortcuts;
            }
            if (in.square) {
                *fields[touchpadCustomIndex_] = input::TouchpadAction::None;
                return MenuAction::TouchpadShortcuts;
            }
        } else if (in.accept) {
            touchpadShortcuts_ = input::defaultTouchpadShortcuts();
            return MenuAction::TouchpadShortcuts;
        }
        return MenuAction::None;
    }

    // The list of buttons for a lane: the cursor up and down (the strum bar), accept takes it,
    // back leaves the lane as it was; nothing else meanwhile.
    if (pickOpen_) {
        constexpr int n = static_cast<int>(input::GuitarOut::Count);
        if (!(selected_ >= GuitarLane0 && selected_ <= GuitarOverdrive) || activeTab_ != MenuTab::Guitar) {
            pickOpen_ = false;
        } else if (in.up || in.down) {
            pickIndex_ = (pickIndex_ + (in.up ? n - 1 : 1)) % n;
            return MenuAction::None;
        } else if (in.accept) {
            input::GuitarBinding& b = guitarBind_[guitarStrum_ ? 1 : 0];
            (selected_ == GuitarOverdrive ? b.starPower : b.lanes[selected_ - GuitarLane0]) =
                static_cast<input::GuitarOut>(pickIndex_);
            pickOpen_ = false;
            return MenuAction::GuitarBinding;
        } else if (in.back) {
            pickOpen_ = false;
            return MenuAction::None;
        } else {
            return MenuAction::None;
        }
    }

    if (in.back || in.options) {
        open_ = false;
        return MenuAction::Close;
    }

    if (in.triangle) {
        showQr_ = !showQr_;
        return MenuAction::None;
    }

    // Shoulder tabs switching (L1 / R1); a guitar's menu has one tab (its orange fret is LB).
    if (!kPolicy.showTabBar || activeTab_ == MenuTab::Guitar) in.l1 = in.r1 = false;
    if (in.l1 || in.r1) {
        stepTab(in.l1 ? -1 : 1);
        return MenuAction::None;
    }

    // Up / down within active tab; the guitar's rows in the order they are drawn.
    if (activeTab_ == MenuTab::Guitar && (in.up || in.down)) {
        constexpr int n = static_cast<int>(std::size(kGuitarOrder));
        int pos = 0;
        for (int k = 0; k < n; ++k)
            if (kGuitarOrder[k] == selected_) pos = k;
        do pos = (pos + (in.up ? n - 1 : 1)) % n; while (!itemShown(kGuitarOrder[pos]));
        selected_ = kGuitarOrder[pos];
        in.up = in.down = false;
    }
    if (kPolicy.unifiedMenu) {
        if (in.up || in.down) {
            constexpr int n = static_cast<int>(std::size(kAndroidOrder));
            int pos = 0;
            for (int k = 0; k < n; ++k)
                if (kAndroidOrder[k] == selected_) pos = k;
            do pos = (pos + (in.up ? n - 1 : 1)) % n; while (!itemShown(kAndroidOrder[pos]));
            selected_ = kAndroidOrder[pos];
            in.up = in.down = false;

            // Keep the selected item visible inside the scrollable Android menu viewport
            // (supports both step-by-step navigation and top/bottom wrap-around).
            if (kPolicy.pixelScroll) {
                const int maxVis = effectiveMaxVisible(fonts_);
                const int rowH = effectiveRowHeight(fonts_);
                int totalShown = 0;
                int selIdx = 0;
                for (int i : kAndroidOrder) {
                    if (!itemShown(i)) continue;
                    if (i == selected_) selIdx = totalShown;
                    ++totalShown;
                }
                if (totalShown <= maxVis) {
                    scrollPixelOffset_ = 0.0f;
                } else {
                    int startIdx = computeStartIndex(totalShown, selIdx, scrollPixelOffset_, fonts_);
                    if (selIdx < startIdx) {
                        scrollPixelOffset_ = static_cast<float>(selIdx * rowH);
                    } else if (selIdx >= startIdx + maxVis) {
                        scrollPixelOffset_ = static_cast<float>((selIdx - maxVis + 1) * rowH);
                    }
                }
            }
        }
    } else {
        if (in.up) do selected_ = (selected_ + ItemCount - 1) % ItemCount; while (!itemShown(selected_));
        if (in.down) do selected_ = (selected_ + 1) % ItemCount; while (!itemShown(selected_));
    }

    if (selected_ == PlayerItem && (in.left || in.right || in.accept)) {
        usbOwnerPlayer_ = (usbOwnerPlayer_ + (in.left ? 3 : 1)) % 4;
        return MenuAction::Player;
    }
    if (selected_ == StrumItem && (in.left || in.right || in.accept)) {
        guitarStrum_ = !guitarStrum_;
        return MenuAction::GuitarStrum;
    }
    if (selected_ == TiltItem && (in.left || in.right || in.accept)) {
        // Off, less sensitive, normal, very sensitive: forward, or back with left.
        int at = guitarTilt_ ? guitarTiltLevel_ : 0;
        at = (at + (in.left ? 3 : 1)) % 4;
        guitarTilt_ = at > 0;
        if (at > 0) guitarTiltLevel_ = at;
        return MenuAction::GuitarTilt;
    }
    // A lane's (or star power's) button: accept opens the list of them; left and right go to
    // the one before and the next.
    if (selected_ >= GuitarLane0 && selected_ <= GuitarOverdrive && in.accept) {
        const input::GuitarBinding& b = guitarBind_[guitarStrum_ ? 1 : 0];
        pickIndex_ = static_cast<int>(selected_ == GuitarOverdrive ? b.starPower : b.lanes[selected_ - GuitarLane0]);
        pickOpen_ = true;
        return MenuAction::None;
    }
    if (selected_ >= GuitarLane0 && selected_ <= GuitarOverdrive && (in.left || in.right)) {
        input::GuitarBinding& b = guitarBind_[guitarStrum_ ? 1 : 0];
        input::GuitarOut& o = selected_ == GuitarOverdrive ? b.starPower : b.lanes[selected_ - GuitarLane0];
        constexpr int n = static_cast<int>(input::GuitarOut::Count);
        o = static_cast<input::GuitarOut>((static_cast<int>(o) + (in.left ? n - 1 : 1)) % n);
        return MenuAction::GuitarBinding;
    }
    if (selected_ == GuitarReset && in.accept) {
        guitarBind_[guitarStrum_ ? 1 : 0] = guitarStrum_ ? input::kStrumLanes : input::kFretLanes;
        return MenuAction::GuitarBinding;
    }
    if (selected_ == Profile && (in.left || in.right || in.accept)) {
        hasCustomProfile_ = !hasCustomProfile_;
        return MenuAction::ProfileToggle;
    }
    if (selected_ == VirtualMouseItem && (in.left || in.right || in.accept)) {
        virtualMouse_ = !virtualMouse_;
        return MenuAction::VirtualMouseToggle;
    }
    if (selected_ == VirtualKeyboardItem && in.accept) {
        return MenuAction::VirtualKeyboard;
    }
    if (selected_ == TouchOverlayItem && (in.left || in.right || in.accept)) {
        touchOverlayEnabled_ = !touchOverlayEnabled_;
        return MenuAction::TouchOverlayToggle;
    }
    if (selected_ == TouchOpacityItem && (in.left || in.right || in.accept)) {
        static constexpr int kOpacities[] = {20, 40, 60, 80, 100};
        int idx = 3;
        for (int k = 0; k < 5; ++k) {
            if (kOpacities[k] == touchOpacity_) idx = k;
        }
        idx = in.left ? (idx + 4) % 5 : (idx + 1) % 5;
        touchOpacity_ = kOpacities[idx];
        return MenuAction::TouchOpacity;
    }
    if (selected_ == TouchInvertSticksItem && (in.left || in.right || in.accept)) {
        touchInvertSticks_ = !touchInvertSticks_;
        return MenuAction::TouchInvertSticksToggle;
    }
    if (selected_ == TouchLayoutStudioItem && in.accept) {
        return MenuAction::TouchLayoutStudio;
    }
    if (selected_ == VibrationItem && (in.left || in.right || in.accept)) {
        vibrationEnabled_ = !vibrationEnabled_;
        return MenuAction::VibrationToggle;
    }
    if (selected_ == MicMuteItem && (in.left || in.right || in.accept)) {
        micMuted_ = !micMuted_;
        return MenuAction::MicToggle;
    }
    if (selected_ == Resolution && (in.left || in.right)) {
        int pos = 0;
        int n = 4;  // 720p, 1080p, 1080p-hq, Best (Auto)
        const int curRes = resolution_ == 3 ? 0 : resolution_;
        for (int i = 0; i < n; ++i)
            if (kResolutionOrder[i] == curRes) pos = i;
        pos = in.left ? (pos + n - 1) % n : (pos + 1) % n;
        resolution_ = kResolutionOrder[pos];
        applied_ = resolution_;
        resolutionAsked_ = true;
        return MenuAction::Resolution;
    }
    if (selected_ == VideoDecoderItem && (in.left || in.right || in.accept)) {
        videoDecoder_ = (videoDecoder_ == 0) ? 1 : 0;
        return MenuAction::VideoDecoder;
    }
    if (selected_ == FpsLimiterItem && (in.left || in.right)) {
        static constexpr int kFpsLimits[4] = {0, 30, 60, 120};
        int pos = 0;
        for (int i = 0; i < 4; ++i) {
            if (kFpsLimits[i] == fpsLimit_) pos = i;
        }
        pos = in.left ? (pos + 3) % 4 : (pos + 1) % 4;
        fpsLimit_ = kFpsLimits[pos];
        return MenuAction::FpsLimiter;
    }
    if (selected_ == BitrateLimiterItem && (in.left || in.right)) {
        int pos = (maxBitrateMbps_ <= 0 || maxBitrateMbps_ >= 100)
                      ? kBitrateAutoIndex
                      : (std::clamp(maxBitrateMbps_, kBitrateMinMbps, kBitrateMaxMbps) - kBitrateMinMbps);
        int nextPos = in.left ? (pos + kBitrateOptionCount - 1) % kBitrateOptionCount
                              : (pos + 1) % kBitrateOptionCount;
        maxBitrateMbps_ = (nextPos >= kBitrateAutoIndex) ? 0 : (kBitrateMinMbps + nextPos);
        return MenuAction::BitrateLimiter;
    }
    if (selected_ == VrrItem && (in.left || in.right || in.accept)) {
        highRefresh_ = !highRefresh_;
        return MenuAction::VrrToggle;
    }
    if ((selected_ == Sharpness && (in.left || in.right)) || (selected_ == Sharpness && in.accept)) {
        sharpness_ = in.left ? (sharpness_ + 3) % 4 : (sharpness_ + 1) % 4;
        return MenuAction::Sharpness;
    }
    if (selected_ == Upscaler && (in.left || in.right || in.accept)) {
        static constexpr int kOrder[4] = {0, 2, 1, 3};
        int pos = 0;
        for (int i = 0; i < 4; ++i)
            if (kOrder[i] == upscaler_) pos = i;
        upscaler_ = kOrder[in.left ? (pos + 3) % 4 : (pos + 1) % 4];
        return MenuAction::Upscaler;
    }
    if (selected_ == Deband && (in.left || in.right || in.accept)) {
        deband_ = in.left ? (deband_ + 3) % 4 : (deband_ + 1) % 4;
        return MenuAction::Deband;
    }
    if (selected_ == Triggers && (in.left || in.right)) {
        triggerStrength_ = in.left ? (triggerStrength_ + 4) % 5 : (triggerStrength_ + 1) % 5;
        return MenuAction::Triggers;
    }
    if (selected_ == Triggers && in.accept) {
        triggerDialog_.open(triggerStrength_, triggerHz_, triggerResistance_, triggerPulses_,
                            triggerProfile_, caps_.adaptiveTriggers, gameKey_);
        return MenuAction::None;
    }
    if (selected_ == AudioHapticsItem && (in.left || in.right || in.accept)) {
        audioHaptics_ = in.left ? (audioHaptics_ + 3) % 4 : (audioHaptics_ + 1) % 4;
        return MenuAction::AudioHaptics;
    }
    if (selected_ == DeadzoneItem && (in.left || in.right)) {
        if (in.left && deadzone_ > 0) deadzone_ = std::max(0, deadzone_ - 5);
        else if (in.right && deadzone_ < 30) deadzone_ = std::min(30, deadzone_ + 5);
        deadzoneRight_ = deadzone_;
        return MenuAction::Deadzone;
    }
    if (selected_ == DeadzoneItem && in.accept) {
        stickDialog_.open(deadzone_, deadzoneRight_, gameKey_);
        return MenuAction::None;
    }
    if (selected_ == ConfirmItem && (in.left || in.right || in.accept)) {
        circleConfirms_ = !circleConfirms_;
        return MenuAction::ConfirmButton;
    }
    if (selected_ == GyroItem && (in.left || in.right)) {
        gyroMode_ = in.right ? (gyroMode_ + 1) % 5 : (gyroMode_ + 4) % 5;
        return MenuAction::Gyro;
    }
    if (selected_ == GyroItem && in.accept) {
        gyroDialog_.setInGame(true);
        gyroDialog_.open(0, gameKey_);
        return MenuAction::None;
    }
    if (selected_ == PadSpeakerVolumeItem && (in.left || in.right)) {
        int newVol = std::clamp(padSpeakerVolume_ + (in.right ? 5 : -5), 0, 100);
        if (newVol == padSpeakerVolume_) return MenuAction::None;
        padSpeakerVolume_ = newVol;
        return MenuAction::PadSpeakerVolume;
    }
    if (selected_ == TouchpadShortcutsItem && (in.accept || in.left || in.right)) {
        touchpadCustomizing_ = true;
        touchpadCustomIndex_ = 0;
        return MenuAction::TouchpadShortcuts;
    }
    if (selected_ == SessionItem && in.accept) { setTab(MenuTab::Session); return MenuAction::None; }
    if (selected_ == Stats && (in.left || in.right)) {
        stats_ = !stats_;
        return MenuAction::Stats;
    }
    if (selected_ == Stats && (in.square || in.accept)) {
        statsCustomizing_ = true;
        stats_ = true;
        return MenuAction::Stats;
    }

    if (!in.accept) return MenuAction::None;
    switch (selected_) {
    case XboxButton: open_ = false; return MenuAction::XboxButton;
    case Resolution:
        applied_ = resolution_;
        resolutionAsked_ = true;
        return MenuAction::Resolution;
    case ReloadStreamItem: open_ = false; return MenuAction::ReloadStream;
    case Leave: open_ = false; return MenuAction::Leave;
    default: return MenuAction::None;
    }
}

std::string StreamMenu::formatBitrateLabel(int mbps) {
    if (mbps <= 0 || mbps >= 100) return tr(Str::BitrateAuto);
    return std::to_string(std::clamp(mbps, kBitrateMinMbps, kBitrateMaxMbps)) + " Mbps";
}

// The guitar's tab: its settings, then what to bind in Fortnite Festival, one lane per row in the
// frets' colours (each button the player's choice), star power, back to the defaults, and Leave
// at the foot as in the other tabs.
void StreamMenu::drawGuitarTab(Canvas& c) const {
    constexpr int kPad = 40;  // as renderMenu
    constexpr int kTop = 128, kRowH = 38, kPx = 18, kBindH = 34, kBindPx = 17;
    const Color frets[5] = {rgba(40, 180, 70), rgba(220, 50, 50), rgba(235, 200, 40), rgba(40, 110, 230),
                            rgba(240, 130, 30)};
    auto rowRect = [](int y, int h) { return Rect{kPad - 16, y, kMenuW - 2 * (kPad - 16), h}; };
    auto drawValue = [&](const Rect& row, std::string value, bool sel) {
        if (sel) value = "< " + value + " >";
        const int w = fonts_.semibold.measure(value, kPx);
        fonts_.semibold.draw(c, value, row.x + row.w - 16 - w, fonts_.semibold.centeredY(row.y, row.h, kPx), kPx,
                             sel ? kDark : kGray);
    };
    int y = kTop;
    for (int i : {static_cast<int>(XboxButton), static_cast<int>(PlayerItem), static_cast<int>(StrumItem),
                  static_cast<int>(TiltItem)}) {
        if (!itemShown(i)) continue;
        const Rect row = rowRect(y, kRowH - 4);
        const bool sel = i == selected_;
        if (sel) c.fillRect(row, kWhite, 8);
        const char* label = i == XboxButton   ? tr(Str::MenuXboxButton)
                            : i == PlayerItem ? tr(Str::MenuPlayer)
                            : i == StrumItem  ? tr(Str::MenuStrum)
                                              : tr(Str::MenuTilt);
        fonts_.semibold.draw(c, label, row.x + 16, fonts_.semibold.centeredY(row.y, row.h, kPx), kPx, sel ? kDark : kWhite);
        if (i == PlayerItem) drawValue(row, std::to_string(usbOwnerPlayer_ + 1), sel);
        if (i == StrumItem) drawValue(row, tr(guitarStrum_ ? Str::On : Str::Off), sel);
        if (i == TiltItem)
            drawValue(row, tr(!guitarTilt_ ? Str::Off : guitarTiltLevel_ == 1 ? Str::TiltLess : guitarTiltLevel_ == 3 ? Str::TiltMore : Str::TiltNormal), sel);
        y += kRowH;
    }

    y += 6;
    c.fillRect({kPad, y, kMenuW - 2 * kPad, 1}, rgba(60, 60, 60));
    y += 12;
    for (const auto& l : fonts_.semibold.wrap(tr(Str::GuitarBindTitle), 16, kMenuW - 2 * kPad, 2)) {
        fonts_.semibold.draw(c, l, kPad, y, 16, kGray);
        y += 22;
    }
    y += 6;
    const input::GuitarBinding& b = guitarBind_[guitarStrum_ ? 1 : 0];
    int pickRowY = -1;
    for (int item = GuitarLane0; item <= GuitarReset; ++item) {
        const Rect row = rowRect(y, kBindH - 4);
        const bool sel = item == selected_;
        if (sel) c.fillRect(row, kWhite, 8);
        const int ty = fonts_.semibold.centeredY(row.y, row.h, kBindPx);
        if (item == GuitarReset) {
            fonts_.semibold.draw(c, tr(Str::GuitarBindReset), row.x + 16, ty, kBindPx, sel ? kDark : kWhite);
        } else {
            const int k = item - GuitarLane0;
            const bool lane = k < 5;
            c.fillCircle(static_cast<float>(row.x + 25), static_cast<float>(row.y + row.h / 2), 8.0f,
                         lane ? frets[k] : rgba(80, 200, 230));
            const std::string label =
                lane ? std::string(tr(Str::GuitarBindLane)) + " " + std::to_string(k + 1) : tr(Str::GuitarBindOverdrive);
            fonts_.semibold.draw(c, label, row.x + 44, ty, kBindPx, sel ? kDark : kWhite);
            const std::string name = input::guitarOutName(lane ? b.lanes[k] : b.starPower);
            const std::string shown = sel ? "< " + name + " >" : name;
            const int bw = fonts_.bold.measure(shown, 15) + 18, bx = row.x + row.w - 12 - bw;
            c.fillRect({bx, row.y + 3, bw, row.h - 6}, sel ? rgba(0, 0, 0, 30) : rgba(255, 255, 255, 30), 5);
            fonts_.bold.draw(c, shown, bx + 9, fonts_.bold.centeredY(row.y, row.h, 15), 15, sel ? kDark : kWhite);
        }
        if (pickOpen_ && item == selected_) pickRowY = row.y;
        y += kBindH;
    }
    y += 6;
    for (const auto& l : fonts_.regular.wrap(tr(guitarStrum_ ? Str::GuitarBindStrumOn : Str::GuitarBindStrumOff), 15,
                                             kMenuW - 2 * kPad, 2)) {
        fonts_.regular.draw(c, l, kPad, y, 15, kGray);
        y += 20;
    }

    const Rect leave = rowRect(704 - 18 - (kRowH - 4), kRowH - 4);  // where the other tabs put it
    const bool sel = selected_ == Leave;
    if (sel) c.fillRect(leave, kWhite, 8);
    fonts_.semibold.draw(c, homeConsole_ ? tr(Str::MenuEndStream) : tr(Str::MenuLeave), leave.x + 16,
                         fonts_.semibold.centeredY(leave.y, leave.h, kPx), kPx, sel ? kDark : kWhite);
    if (pickRowY >= 0) drawGuitarPicker(c, pickRowY);
}

// The list of buttons for the lane being chosen, over the right of its row: each button, the
// lane (or Overdrive) that has it already, the one under the cursor lit.
void StreamMenu::drawGuitarPicker(Canvas& c, int rowY) const {
    constexpr int kPad = 40, kItemH = 28, kW = 250, kPx = 16;
    constexpr int n = static_cast<int>(input::GuitarOut::Count);
    const int h = n * kItemH + 12;
    const int x = kMenuW - kPad - kW + 8;
    const int y = std::clamp(rowY - 6, 120, 700 - h);
    c.fillRect({x - 2, y - 2, kW + 4, h + 4}, rgba(0, 0, 0, 120), 10);  // a shadow's edge
    c.fillRect({x, y, kW, h}, rgba(34, 34, 38), 9);
    c.strokeRect({x, y, kW, h}, rgba(255, 255, 255, 50), 1, 9);
    const input::GuitarBinding& b = guitarBind_[guitarStrum_ ? 1 : 0];
    const int self = selected_ == GuitarOverdrive ? 5 : selected_ - GuitarLane0;
    for (int i = 0; i < n; ++i) {
        const auto out = static_cast<input::GuitarOut>(i);
        const Rect r{x + 6, y + 6 + i * kItemH, kW - 12, kItemH - 2};
        const bool lit = i == pickIndex_;
        if (lit) c.fillRect(r, kWhite, 6);
        if ((self < 5 ? b.lanes[self] : b.starPower) == out)  // what it has now
            c.fillCircle(static_cast<float>(r.x + 8), static_cast<float>(r.y + r.h / 2), 3.5f, kGreen);
        fonts_.bold.draw(c, input::guitarOutName(out), r.x + 18, fonts_.bold.centeredY(r.y, r.h, kPx), kPx, lit ? kDark : kWhite);
        // Who has it already (another lane, Overdrive): shown, not forbidden.
        std::string owner;
        for (int k = 0; k < 6; ++k) {
            if (k == self || (k < 5 ? b.lanes[k] : b.starPower) != out) continue;
            owner = k < 5 ? std::string(tr(Str::GuitarBindLane)) + " " + std::to_string(k + 1) : tr(Str::GuitarBindOverdrive);
            break;
        }
        if (!owner.empty()) {
            const int w = fonts_.regular.measure(owner, 13);
            fonts_.regular.draw(c, owner, r.x + r.w - 10 - w, fonts_.regular.centeredY(r.y, r.h, 13), 13,
                                lit ? rgba(70, 70, 70) : kGray);
        }
    }
}

const char* StreamMenu::itemDescription(int item) const {
    switch (item) {
        case XboxButton: return tr(Str::MenuDescXboxButton);
        case VirtualMouseItem: return tr(Str::SettingDescVirtualMouse);
        case VirtualKeyboardItem: return tr(Str::SettingDescVirtualKeyboard);
        case TouchOverlayItem: return tr(Str::SettingDescTouchOverlay);
        case TouchOpacityItem: return tr(Str::SettingDescTouchOpacity);
        case TouchInvertSticksItem: return tr(Str::SettingDescTouchInvertSticks);
        case TouchLayoutStudioItem: return tr(Str::SettingDescTouchLayoutStudio);
        case VibrationItem: return tr(Str::SettingDescVibration);
        case MicMuteItem: return tr(Str::MenuDescMicrophone);
        case Stats: return tr(Str::MenuDescStats);
        case Upscaler: return tr(Str::MenuDescUpscaler);
        case Sharpness: return tr(Str::MenuDescSharpness);
        case Deband: return tr(Str::MenuDescDeband);
        case Resolution: return tr(gfnStream_ ? Str::MenuDescGfnResolution : Str::SettingDescResolution);
        case VideoDecoderItem: return tr(Str::SettingDescVideoDecoder);
        case FpsLimiterItem: return tr(Str::SettingDescFpsLimit);
        case BitrateLimiterItem: return tr(Str::SettingDescBitrateCap);
        case VrrItem: return tr(Str::SettingDescHighRefresh);
        case ReloadStreamItem: return tr(Str::MenuDescReloadStream);
        case Leave: return tr(homeConsole_ ? Str::MenuDescEndStream : Str::MenuDescLeave);

        case PlayerItem: return tr(Str::MenuDescPlayer);
        case StrumItem: return tr(Str::MenuDescStrum);
        case TiltItem: return tr(Str::MenuDescTilt);
        case GuitarLane0: case GuitarLane1: case GuitarLane2: case GuitarLane3: case GuitarLane4:
        case GuitarOverdrive: return tr(Str::MenuDescGuitarBind);
        case GuitarReset: return tr(Str::MenuDescGuitarReset);
        case ConfirmItem: return tr(Str::SettingDescConfirmButton);
        case Triggers: return tr(Str::SettingDescTriggerRumble);
        case DeadzoneItem: return tr(Str::SettingDescDeadzone);
        case TouchpadShortcutsItem: return tr(Str::SettingDescTouchpadShortcuts);
        case GyroItem: return tr(Str::SettingDescGyro);
        case AudioHapticsItem: return tr(Str::SettingDescAudioHaptics);
        case PadSpeakerVolumeItem: return tr(Str::MenuDescPadSpeakerVolume);
        default: return "";
    }
}

static std::string clockText(int64_t seconds) {
    if (seconds < 0) return tr(Str::UnknownTime);
    return std::to_string(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + std::to_string(seconds % 60);
}

static Color digitColor(int index) {
    constexpr Color colors[] = {rgba(255,255,255), rgba(255,226,79), rgba(117,240,126), rgba(87,231,242),
                                rgba(119,177,255), rgba(255,177,88), rgba(255,150,209), rgba(255,116,113)};
    static_assert(sizeof(colors)/sizeof(colors[0]) == app::sessionChoiceCounts[app::ClockColor]);
    return colors[index];
}

void StreamMenu::renderTimer(Canvas& c, const app::SessionChoices& style, int64_t seconds, bool elapsed) const {
    const int px = 22 + 6 * style[app::ClockSize];
    const auto text = (elapsed ? "+" : "") + clockText(seconds);
    const int textWidth = fonts_.semibold.measure(text, px);
    const int height = std::max(px + 16, fonts_.semibold.scaledPx(px) + 12);
    const int skin = style[app::ClockSkin];
    const int width = skin ? std::max(textWidth + 30, height * 3) : textWidth + 24;
    c.reset(width, height);
    bool hasArt = false;
    if (skin > 0) {
        constexpr const char* names[] = {"crystal.png","scoreboard.png","minimal.png","aurora.png","radar.png",
                                         "ember.png","ocean.png","orbit.png","sakura.png"};
        static_assert(std::size(names) == app::sessionChoiceCounts[app::ClockSkin]-1);
        auto& art = timerArt_[skin-1];
        if (!art.loaded) {
            std::string data;
            if (platform::readFile(platform::assetDir()+"/timers/"+names[skin-1], data))
                decodeImage(data,art.original);
            art.loaded = true;
        }
        if (!art.original.px.empty()) {
            if (art.scaled.w != width || art.scaled.h != height)
                art.scaled = coverResize(art.original,width,height);
            if (!art.scaled.px.empty()) {
                c.drawImage(art.scaled,0,0);
                hasArt = true;
            }
        }
    }
    if (!hasArt) {
        constexpr Color fills[] = {rgba(10,14,18), rgba(14,32,56), rgba(48,23,58), rgba(17,49,39), rgba(60,22,35)};
        c.fillRect({0,0,width,height},withAlpha(fills[style[app::BasicFill]],style[app::BasicAlpha]*255/4),8);
    }
    fonts_.semibold.draw(c,text,(width-textWidth)/2,fonts_.semibold.centeredY(0,height,px),px,digitColor(style[app::ClockColor]));
}

Canvas StreamMenu::renderTimer(const app::SessionChoices& style, int64_t seconds, bool elapsed) const {
    Canvas c(0, 0);
    renderTimer(c, style, seconds, elapsed);
    return c;
}

std::vector<StreamMenu::TabEntry> StreamMenu::visibleTabs() const {
    return {{MenuTab::General, Str::MenuTabGeneral}, {MenuTab::Controls, Str::Controllers}};
}

void StreamMenu::stepTab(int direction) {
    const auto tabs = visibleTabs();
    auto current = std::find_if(tabs.begin(), tabs.end(), [&](const TabEntry& entry) { return entry.tab == activeTab_; });
    const int count = static_cast<int>(tabs.size());
    setTab(tabs[(int(current-tabs.begin()) + direction + count) % count].tab);
}

void StreamMenu::drawTabs(Canvas& c) const {
    constexpr int kPad = 40;
    if (kPolicy.showTabBar) {
        int tabY = 66, tabH = 34;
        if (activeTab_ == MenuTab::Guitar) {
            const char* tabGuitar = tr(Str::MenuTabGuitar);
            const int gw = fonts_.semibold.measure(tabGuitar, 18) + 24;
            const Rect r{kPad, tabY, gw, tabH};
            c.fillRect(r, rgba(255, 255, 255, 24), 6);
            c.fillRect({r.x + 6, r.y + r.h - 3, r.w - 12, 3}, kGreen, 2);
            fonts_.semibold.draw(c, tabGuitar, r.x + 12, fonts_.semibold.centeredY(r.y, r.h, 18), 18, kWhite);
        } else {
            int bx = kPad;
            constexpr int badgeW = 36, badgeH = 24;
            const int badgeY = tabY + (tabH - badgeH) / 2;

            auto drawBadge = [&](const char* text, int x) {
                Rect r{x, badgeY, badgeW, badgeH};
                c.fillRect(r, rgba(255, 255, 255, 30), 4);
                int tw = fonts_.bold.measure(text, 14);
                int tx = r.x + (r.w - tw) / 2;
                int ty = fonts_.bold.centeredY(r.y, r.h, 14);
                fonts_.bold.draw(c, text, tx, ty, 14, kWhite);
            };

            // L1 badge
            drawBadge("L1", bx);
            bx += badgeW + 8;

            const auto tabs = visibleTabs();
            int idealWidth = 0;
            for (auto entry : tabs) idealWidth += fonts_.semibold.measure(tr(entry.label),16)+12;
            const int available = std::max(1, kMenuW - bx - kPad - badgeW - 15*int(tabs.size()) + 10);
            for (size_t i = 0; i < tabs.size(); ++i) {
                if (i) {
                    fonts_.regular.draw(c, "|", bx, fonts_.regular.centeredY(tabY, tabH, 16), 16, kDim);
                    bx += 10;
                }
                const char* label = tr(tabs[i].label);
                const int ideal = fonts_.semibold.measure(label,16)+12;
                const int width = idealWidth <= available ? ideal : ideal*available/idealWidth;
                Rect r{bx, tabY, width, tabH};
                tabRects_[static_cast<size_t>(tabs[i].tab)] = r;
                const bool active = activeTab_ == tabs[i].tab;
                if (active) {
                    c.fillRect(r, rgba(255,255,255,24), 6);
                    c.fillRect({r.x+6,r.y+r.h-3,r.w-12,3},kGreen,2);
                }
                fonts_.semibold.drawTruncated(c,label,r.x+6,fonts_.semibold.centeredY(r.y,r.h,16),16,
                                               std::max(1,r.w-12),active?kWhite:kDim);
                bx += r.w+5;
            }

            // R1 badge
            drawBadge("R1", bx);
        }
    }

}

void StreamMenu::renderSessionPanel(Canvas& c, const StreamInfo& info) const {
    const int panelW = kSessionPanelW;
    c.reset(panelW, sessionPanelHeight());
    c.fillRect({0, 0, panelW, c.height()}, kPanel);
    c.fillRect({0,0,panelW,6}, kGreen);
    const Rect back{28, 22, 120, 42};
    c.fillRect(back, rgba(255, 255, 255, 24), 6);
    fonts_.semibold.drawTruncated(c, tr(Str::Back), back.x + 14, back.y + 9, 19, back.w - 28, kWhite);
    fonts_.bold.draw(c, tr(onAppearance() ? Str::SessionAppearance : Str::AutoReconnect), 170, 28, 28, kWhite);
    if (!onAppearance()) {
        fonts_.bold.draw(c,std::string(tr(Str::SessionPlayed))+"   "+clockText(info.sessionElapsed),32,110,23,kWhite);
        fonts_.bold.draw(c,std::string(tr(Str::SessionLeft))+"   "+clockText(info.sessionLeft),32,150,23,kWhite);
    }
    auto style = sessionGeneral;
    for (size_t i = 0; i < style.size(); ++i)
        if (sessionOverrides[i] >= 0) style[i] = sessionOverrides[i];
    for (int row=0; row<sessionRows(); ++row) {
        const int i = sessionOption(row);
        const bool once = i == kSkipReconnectRow;
        const bool appearance = i == kAppearanceRow;
        const int y = sessionTop() + 43*row;
        auto value = appearance ? std::string("›")
            : once ? std::string(tr(skipOnce ? Str::Activated : Str::Deactivated))
            : i != app::Reconnect && sessionOverrides[i] < 0 ? std::string(tr(Str::ProfileDefault))
            : sessionChoiceLabel(i, sessionOverrides[i]);
        if ((i == app::Reconnect || i == app::ShowClock || i == app::ClockSkin) && sessionOverrides[i] < 0)
            value += " (" + sessionChoiceLabel(i, style[i]) + ")";
        const bool selected = sessionRow_ == row;
        c.fillRect({20,y,panelW-40,41},selected ? kWhite : rgba(39,40,42),6);
        const int textY = fonts_.semibold.centeredY(y,44,19);
        fonts_.semibold.drawTruncated(c,tr(appearance ? Str::SessionAppearance : once ? Str::SkipRestart : sessionLabels[i]),36,textY,19,
                                      panelW/2+30,selected?kDark:kWhite);
        const int valueX = appearance ? panelW - 52 : panelW / 2 + 84;
        fonts_.regular.drawTruncated(c, value, valueX, textY, 19, panelW - valueX - 30, selected ? kDark : kDim);
    }
    if (!onAppearance()) return;
    fonts_.regular.draw(c,tr(Str::SessionPreview),32,490,21,kDim);
    Rect screen{32,528,544,306};
    c.fillRect(screen,rgba(50,59,68),6);
    renderTimer(previewCanvas_, style, 299);
    const int w = previewCanvas_.width(), h = previewCanvas_.height(), pos = style[app::ClockPosition];
    const int x = pos % 3 == 0 ? 10 : pos % 3 == 1 ? (screen.w - w) / 2 : screen.w - w - 10;
    const int y = pos < 3 ? 10 : screen.h - h - 10;
    c.drawCanvas(previewCanvas_, screen.x + x, screen.y + y, static_cast<uint8_t>((style[app::ClockOpacity] + 1) * 255 / 4));
}

Canvas StreamMenu::renderSessionPanel(const StreamInfo& info) const {
    Canvas c(0, 0);
    renderSessionPanel(c, info);
    return c;
}

void StreamMenu::renderMenu(Canvas& c, const StreamInfo& info) const {
    if (onSessionTab()) {
        renderSessionPanel(c, info);
        return;
    }
    const int canvasW = (!statsCustomizing_ && !touchpadCustomizing_) ? kCombinedW : kMenuW;
    c.reset(canvasW, kMenuH);
    c.fillRect({0, 0, kMenuW, kMenuH}, kPanel, 0);
    c.fillRect({0, 0, kMenuW, 6}, kGreen);
    constexpr int kPad = 40;

    auto icon = [&](bool cross, int x, int hy) {
        const GlyphStyle st = g_glyphStyle;
        if (st == GlyphStyle::Xbox || st == GlyphStyle::Switch) {  // A / B
            drawFaceButton(c, fonts_.bold, st, cross ? PadButton::Cross : PadButton::Circle, x + 13.0f,
                           hy + 12.0f, 13);
            return;
        }
        c.fillCircle(x + 13, hy + 12, 13, rgba(255, 255, 255, 40));
        if (cross) {
            c.line(x + 7, hy + 6, x + 19, hy + 18, 2.5f, rgba(124, 178, 232));
            c.line(x + 19, hy + 6, x + 7, hy + 18, 2.5f, rgba(124, 178, 232));
        } else {
            c.strokeArc(x + 13, hy + 12, 6.0f, 2.5f, 0, 6.2832f, rgba(255, 102, 102));
        }
    };

    if (statsCustomizing_) {
        fonts_.bold.draw(c, tr(Str::StatsCustomize), kPad, 38, 28, kWhite);
        fonts_.regular.draw(c, tr(Str::MenuStats), kPad, 74, 16, kDim);

        struct IndicatorDef {
            uint32_t mask;
            Str label;
        };
        static constexpr IndicatorDef kIndicators[8] = {
            {StatsFps, Str::StatsIndicatorFps},
            {StatsBitrate, Str::StatsIndicatorBitrate},
            {StatsLatency, Str::StatsIndicatorLatency},
            {StatsLoss, Str::StatsIndicatorLoss},
            {StatsGraph, Str::StatsIndicatorGraph},
            {StatsDelay, Str::StatsIndicatorDelay},
            {StatsQp, Str::StatsIndicatorQp},
            {StatsMic, Str::StatsIndicatorMic},
        };

        constexpr int kRowH = 46, kTop = 108, kPx = 20;
        for (int i = 0; i < 8; ++i) {
            Rect row{kPad - 16, kTop + i * kRowH, kMenuW - 2 * (kPad - 16), kRowH - 4};
            bool sel = i == statsCustomIndex_;
            if (sel) c.fillRect(row, kWhite, 8);
            Color fg = sel ? kDark : kWhite;
            bool on = (statsMask_ & kIndicators[i].mask) != 0;

            int boxX = row.x + 16;
            int boxY = row.y + (row.h - 22) / 2;
            if (on) {
                c.fillRect({boxX, boxY, 22, 22}, sel ? rgba(16, 124, 16) : rgba(30, 215, 96), 5);
                c.line(boxX + 5, boxY + 11, boxX + 9, boxY + 16, 2.5f, kWhite);
                c.line(boxX + 9, boxY + 16, boxX + 17, boxY + 7, 2.5f, kWhite);
            } else {
                c.strokeRect({boxX, boxY, 22, 22}, sel ? kDark : kDim, 2, 5);
            }

            int ty = fonts_.semibold.centeredY(row.y, row.h, kPx);
            const char* st = tr(on ? Str::On : Str::Off);
            int sw = fonts_.semibold.measure(st, 18);
            int rightEdge = row.x + row.w - 16 - sw;
            fonts_.semibold.drawTruncated(c, tr(kIndicators[i].label), boxX + 34, ty, kPx,
                                          std::max(60, rightEdge - (boxX + 34) - 12), fg);
            fonts_.semibold.draw(c, st, rightEdge, ty, 18, sel ? kDark : kGray);
        }

        int hy = kMenuH - 50, x = kPad;
        if (g_keyboardHints) {
            auto cap = [&](const char* key) {
                int kw = fonts_.bold.measure(key, 15) + 18;
                c.fillRect({x, hy, kw, 26}, rgba(255, 255, 255, 30), 6);
                c.strokeRect({x, hy, kw, 26}, kGray, 2, 6);
                fonts_.bold.draw(c, key, x + 9, fonts_.bold.centeredY(hy, 26, 15), 15, kWhite);
                return kw;
            };
            int kw = cap("Enter");
            x = fonts_.semibold.draw(c, tr(Str::Select), x + kw + 8, hy, 20, kGray) + 32;
            kw = cap("Esc");
            fonts_.semibold.draw(c, tr(Str::Back), x + kw + 8, hy, 20, kGray);
        } else {
            icon(!circleConfirms_, x, hy);
            x = fonts_.semibold.draw(c, tr(Str::Select), x + 34, hy, 20, kGray) + 32;
            icon(circleConfirms_, x, hy);
            fonts_.semibold.draw(c, tr(Str::Back), x + 34, hy, 20, kGray);
        }
        return;
    }

    if (touchpadCustomizing_) {
        fonts_.bold.draw(c, tr(Str::TouchpadShortcuts), kPad, 38, 28, kWhite);
        auto descLines = fonts_.regular.wrap(tr(Str::SettingDescTouchpadShortcuts), 16, kMenuW - 2 * kPad, 2);
        int dy = 74;
        const int descStep = fonts_.scaleMetric(20);
        for (const auto& l : descLines) {
            fonts_.regular.draw(c, l, kPad, dy, 16, kDim);
            dy += descStep;
        }

        const input::TouchpadAction vals[6] = {
            touchpadShortcuts_.swipeUp,    touchpadShortcuts_.swipeDown,
            touchpadShortcuts_.swipeLeft,  touchpadShortcuts_.swipeRight,
            touchpadShortcuts_.clickLeft,  touchpadShortcuts_.clickRight,
        };
        constexpr int kRowH = 48, kTop = 126, kPx = 19;
        for (int i = 0; i < 6; ++i) {
            Rect row{kPad - 16, kTop + i * kRowH, kMenuW - 2 * (kPad - 16), kRowH - 4};
            bool sel = i == touchpadCustomIndex_;
            if (sel) c.fillRect(row, kWhite, 8);
            Color fg = sel ? kDark : kWhite;
            int ty = fonts_.semibold.centeredY(row.y, row.h, kPx);
            const char* trigLbl = touchpadTriggerLabel(i);
            std::string val = touchpadActionLabel(static_cast<int>(vals[i]));
            if (sel) val = "< " + val + " >";
            int rightEdge = row.x + row.w - 16;
            int totalAvail = rightEdge - (row.x + 16) - 14;
            int lblW = fonts_.semibold.measure(trigLbl, kPx);
            int sw = fonts_.semibold.measure(val, 18);
            int lblBudget = (lblW + sw <= totalAvail) ? lblW : std::max(totalAvail / 2, totalAvail - sw);
            int lblEnd = fonts_.semibold.drawTruncated(c, trigLbl, row.x + 16, ty, kPx, lblBudget, fg);
            int valBudget = std::max(60, rightEdge - lblEnd - 12);
            if (sw > valBudget) {
                val = fonts_.semibold.fit(val, 18, valBudget);
                sw = fonts_.semibold.measure(val, 18);
            }
            fonts_.semibold.draw(c, val, rightEdge - sw, ty, 18, sel ? kDark : kGray);
        }
        Rect resetRow{kPad - 16, kTop + 6 * kRowH + 8, kMenuW - 2 * (kPad - 16), kRowH - 4};
        bool resetSel = (touchpadCustomIndex_ == 6);
        if (resetSel) c.fillRect(resetRow, kWhite, 8);
        const char* resetLabel = tr(Str::ResetToDefault);
        int rw = fonts_.semibold.measure(resetLabel, kPx);
        int rty = fonts_.semibold.centeredY(resetRow.y, resetRow.h, kPx);
        fonts_.semibold.draw(c, resetLabel, resetRow.x + (resetRow.w - rw) / 2, rty, kPx,
                             resetSel ? kDark : rgba(240, 100, 100));

        int hy = kMenuH - 50, x = kPad;
        if (g_keyboardHints) {
            auto cap = [&](const char* key) {
                int kw = fonts_.bold.measure(key, 15) + 18;
                c.fillRect({x, hy, kw, 26}, rgba(255, 255, 255, 30), 6);
                c.strokeRect({x, hy, kw, 26}, kGray, 2, 6);
                fonts_.bold.draw(c, key, x + 9, fonts_.bold.centeredY(hy, 26, 15), 15, kWhite);
                return kw;
            };
            int kw = cap("Enter");
            x = fonts_.semibold.draw(c, tr(Str::Change), x + kw + 8, hy, 20, kGray) + 32;
            kw = cap("Esc");
            fonts_.semibold.draw(c, tr(Str::Back), x + kw + 8, hy, 20, kGray);
        } else {
            icon(!circleConfirms_, x, hy);
            x = fonts_.semibold.draw(c, tr(Str::Change), x + 34, hy, 20, kGray) + 32;
            icon(circleConfirms_, x, hy);
            fonts_.semibold.draw(c, tr(Str::Back), x + 34, hy, 20, kGray);
        }
        return;
    }

    // Header: Title and Cloud Time
    const int titleEnd = fonts_.bold.draw(c, tr(Str::MenuTitle), kPad, 30, 28, kWhite);
    if (info.cloudTimeSeconds >= 0) {
        const std::string left = trf(Str::CloudTimeLeft, formatCloudTime(info.cloudTimeSeconds));
        const int w = fonts_.semibold.measure(left, 16);
        const int x = kMenuW - kPad - w;
        if (x - 24 > titleEnd + 16) {
            const Color col = info.cloudTimeSeconds <= 0        ? rgba(240, 100, 100)
                              : info.cloudTimeSeconds < 16 * 60 ? rgba(255, 160, 40)
                                                                 : kGray;
            drawClockIcon(c, x - 14.0f, 30 + 13.0f, 7.5f, col);
            fonts_.semibold.draw(c, left, x, fonts_.semibold.centeredY(30, 28, 16), 16, col);
        }
    }

    if (!loftGuest_) drawTabs(c);

    // The Items List
    const int kRowH = effectiveRowHeight(fonts_);
    const int kTop = kPolicy.listTop;
    const int kPx = kPolicy.fontPx;
    const int kMaxVisible = effectiveMaxVisible(fonts_);
    int shownList[ItemCount];
    int selIdx = 0;
    int totalShown = collectShownItems(shownList, selIdx);
    int startIdx = computeStartIndex(totalShown, selIdx, scrollPixelOffset_, fonts_);
    int visibleCount = std::min(totalShown, kMaxVisible);

    for (int v = 0; v < visibleCount && activeTab_ != MenuTab::Guitar; ++v) {  // the guitar's: drawGuitarTab
        int i = shownList[startIdx + v];
        constexpr int kStatsSepY = 704;
        constexpr int kLeaveMarginBottom = 18;
        const int kLeaveTargetY = kStatsSepY - kLeaveMarginBottom - (kRowH - 4); // 704 - 18 - 34 = 652
        int rowY = (kPolicy.pinLeaveRowToBottom && activeTab_ != MenuTab::Controls && i == Leave)
            ? std::max(kTop + v * kRowH + 16, kLeaveTargetY)
            : (kTop + v * kRowH);
        Rect row{kPad - 16, rowY, kMenuW - 2 * (kPad - 16), kRowH - 4};
        bool sel = i == selected_;
        if (sel) c.fillRect(row, kWhite, 8);
        Color fg = sel ? kDark : kWhite;
        int ty = fonts_.semibold.centeredY(row.y, row.h, kPx);

        const char* label = i == XboxButton            ? tr(Str::MenuXboxButton)
                            : i == VirtualMouseItem      ? tr(Str::MenuVirtualMouse)
                            : i == VirtualKeyboardItem   ? tr(Str::MenuVirtualKeyboard)
                            : i == SessionItem           ? tr(Str::AutoReconnect)
                            : i == TouchOverlayItem      ? tr(Str::TouchOverlay)
                            : i == TouchOpacityItem      ? tr(Str::TouchOpacity)
                            : i == TouchInvertSticksItem ? tr(Str::TouchInvertSticks)
                            : i == TouchLayoutStudioItem ? tr(Str::TouchLayoutStudio)
                            : i == VibrationItem         ? tr(Str::Vibration)
                            : i == MicMuteItem         ? tr(Str::MenuMicrophone)
                            : i == PlayerItem          ? tr(Str::MenuPlayer)
                            : i == StrumItem           ? tr(Str::MenuStrum)
                            : i == TiltItem            ? tr(Str::MenuTilt)
                            : i == Profile             ? tr(Str::Profile)
                            : i == Stats               ? tr(Str::MenuStats)
                            : i == Resolution          ? tr(Str::MenuResolution)
                            : i == VideoDecoderItem    ? tr(Str::VideoDecoder)
                            : i == FpsLimiterItem      ? tr(Str::FpsLimit)
                            : i == BitrateLimiterItem  ? tr(Str::BitrateCap)
                            : i == VrrItem             ? tr(Str::HighRefresh)
                            : i == Sharpness           ? tr(Str::MenuSharpness)
                            : i == Deband              ? tr(Str::MenuDeband)
                            : i == Upscaler            ? tr(Str::MenuUpscaler)
                            : i == ConfirmItem         ? tr(Str::ConfirmButton)
                            : i == Triggers            ? tr(Str::TriggerRumble)
                            : i == AudioHapticsItem    ? tr(Str::AudioHaptics)
                            : i == DeadzoneItem        ? tr(Str::Deadzone)
                            : i == PadSpeakerVolumeItem ? tr(Str::PadSpeakerVolume)
                            : i == TouchpadShortcutsItem ? tr(Str::TouchpadShortcuts)
                            : i == GyroItem            ? tr(Str::Gyro)
                            : i == ReloadStreamItem    ? tr(Str::ReloadStream)
                            : homeConsole_             ? tr(Str::MenuEndStream)
                                                       : tr(Str::MenuLeave);
        std::string value;

        if (i == PlayerItem) {
            value = std::to_string(usbOwnerPlayer_ + 1);
            if (sel) value = "< " + value + " >";
        }
        if (i == StrumItem || i == TiltItem) {
            value = tr((i == StrumItem ? guitarStrum_ : guitarTilt_) ? Str::On : Str::Off);
            if (sel) value = "< " + value + " >";
        }
        if (i == VirtualMouseItem) {
            value = tr(virtualMouse_ ? Str::On : Str::Off);
            if (sel) value = "< " + value + " >";
        }
        if (i == TouchOverlayItem) {
            value = tr(touchOverlayEnabled_ ? Str::On : Str::Off);
            if (sel) value = "< " + value + " >";
        }
        if (i == TouchInvertSticksItem) {
            value = tr(touchInvertSticks_ ? Str::On : Str::Off);
            if (sel) value = "< " + value + " >";
        }
        if (i == MicMuteItem) {
            value = tr(micMuted_ ? Str::Off : Str::On);
            if (sel) value = "< " + value + " >";
        }
        if (i == Profile) {
            value = tr(hasCustomProfile_ ? Str::ProfileCustom : Str::ProfileDefault);
            if (sel) value = "< " + value + " >";
        }
        if (i == Stats) {
            value = tr(stats_ ? Str::On : Str::Off);
            if (sel) value = "< " + value + " >";
        }
        if (i == Resolution) {
            value = resolutionName(resolution_);
            if (sel) value = "< " + value + " >";
        }
        if (i == VideoDecoderItem) {
            value = (videoDecoder_ == 1) ? tr(Str::VideoDecoderSw) : tr(Str::VideoDecoderHw);
            if (sel) value = "< " + value + " >";
        }
        if (i == FpsLimiterItem) {
            value = (fpsLimit_ == 0) ? tr(Str::FpsUnlimited) : (std::to_string(fpsLimit_) + " fps");
            if (sel) value = "< " + value + " >";
        }
        if (i == BitrateLimiterItem) {
            value = formatBitrateLabel(maxBitrateMbps_);
            if (sel) value = "< " + value + " >";
        }
        if (i == VrrItem) {
            value = highRefresh_ ? "120 Hz (VRR)" : "60 Hz";
            if (sel) value = "< " + value + " >";
        }
        if (i == Sharpness) {
            static constexpr Str kLevels[] = {Str::SharpOff, Str::SharpLow, Str::SharpMedium, Str::SharpHigh};
            value = tr(kLevels[sharpness_]);
            if (sel) value = "< " + value + " >";
        }
        if (i == Deband) {
            static constexpr Str kLevels[] = {Str::SharpOff, Str::SharpLow, Str::SharpHigh};
            value = deband_ == 3 ? trf(Str::DebandAuto, tr(kLevels[std::clamp(debandInUse_, 0, 2)]))
                                 : tr(kLevels[std::clamp(deband_, 0, 2)]);
            if (sel) value = "< " + value + " >";
        }
        if (i == Upscaler) {
            value = upscaler_ == 3   ? tr(Str::UpscalerAiClean)
                    : upscaler_ == 2 ? tr(Str::UpscalerFsrClean)
                    : upscaler_ == 1 ? tr(Str::UpscalerAi)
                                     : "FSR";
            if (sel) value = "< " + value + " >";
        }
        if (i == TouchOpacityItem) {
            value = std::to_string(touchOpacity_) + "%";
            if (sel) value = "< " + value + " >";
        }
        if (i == VibrationItem) {
            value = vibrationEnabled_ ? tr(Str::On) : tr(Str::Off);
            if (sel) value = "< " + value + " >";
        }
        if (i == ConfirmItem) {
            value = shortButtonGlyph(g_glyphStyle.load(), circleConfirms_ ? PadButton::Circle : PadButton::Cross);
            if (sel) value = "< " + value + " >";
        }
        if (i == Triggers) {
            static constexpr Str kStrengths[] = {Str::Deactivated, Str::TriggerLight, Str::TriggerMedium,
                                                 Str::TriggerStrong, Str::TriggerMax};
            value = tr(kStrengths[std::clamp(triggerStrength_, 0, 4)]);
            if (sel) value = "< " + value + " >";
        }
        if (i == AudioHapticsItem) {
            static constexpr Str kHapticsLevels[] = {Str::Off, Str::SharpLow, Str::SharpMedium, Str::SharpHigh};
            value = tr(kHapticsLevels[std::clamp(audioHaptics_, 0, 3)]);
            if (sel) value = "< " + value + " >";
        }
        if (i == DeadzoneItem) {
            value = (deadzone_ == deadzoneRight_)
                  ? (std::to_string(deadzone_) + " %")
                  : (std::to_string(deadzone_) + "% / " + std::to_string(deadzoneRight_) + "%");
            if (sel) value = "< " + value + " >";
        }
        if (i == PadSpeakerVolumeItem) {
            value = padSpeakerVolume_ == 0 ? tr(Str::Mute) : std::to_string(padSpeakerVolume_) + " %";
            if (sel) value = "< " + value + " >";
        }
        if (i == TouchpadShortcutsItem) {
            value = tr(touchpadShortcuts_ == input::defaultTouchpadShortcuts() ? Str::ProfileDefault : Str::ProfileCustom);
        }
        if (i == GyroItem) {
            value = tr(gyroMode_ == 1 ? Str::GyroAlways
                     : gyroMode_ == 2 ? Str::GyroAiming
                     : gyroMode_ == 3 ? Str::GyroSteering
                     : gyroMode_ == 4 ? Str::GyroSteeringDrive
                                      : Str::Off);
            if (sel) value = "< " + value + " >";
        }

        const bool hasSubmenu = (i == Stats || i == Triggers || i == DeadzoneItem ||
                                 i == TouchpadShortcutsItem || i == GyroItem || i == TouchLayoutStudioItem);
        int pillLeft = row.x + row.w - 14;
        if (hasSubmenu) {
            const int pillW = sel ? 46 : 26;
            const int pillH = 22;
            const int pillX = row.x + row.w - 12 - pillW;
            const int pillY = row.y + (row.h - pillH) / 2;
            pillLeft = pillX;

            c.fillRect({pillX, pillY, pillW, pillH},
                       sel ? rgba(24, 28, 32) : rgba(255, 255, 255, 22), 6);
            c.strokeRect({pillX, pillY, pillW, pillH},
                         sel ? rgba(22, 163, 74) : rgba(255, 255, 255, 55), 1, 6);

            if (sel) {
                if (g_keyboardHints) {
                    fonts_.bold.draw(c, "OK", pillX + 5, fonts_.bold.centeredY(pillY, pillH, 11), 11, rgba(74, 222, 128));
                } else {
                    drawFaceButton(c, fonts_.bold, g_glyphStyle,
                                   circleConfirms_ ? PadButton::Circle : PadButton::Cross,
                                   static_cast<float>(pillX + 14), static_cast<float>(pillY + pillH / 2), 8.0f);
                }
            }

            const float cx = static_cast<float>(pillX + pillW - 12);
            const float cy = static_cast<float>(pillY + pillH / 2);
            const Color arrowCol = sel ? rgba(74, 222, 128) : rgba(215, 215, 215);
            c.line(cx - 2.0f, cy - 4.0f, cx + 2.5f, cy, 2.0f, arrowCol);
            c.line(cx + 2.5f, cy, cx - 2.0f, cy + 4.0f, 2.0f, arrowCol);
        }

        const int rightEdge = hasSubmenu ? (pillLeft - 10) : (row.x + row.w - 16);
        if (value.empty()) {
            fonts_.semibold.drawTruncated(c, label, row.x + 16, ty, kPx, rightEdge - (row.x + 16), fg);
        } else {
            int lblW = fonts_.semibold.measure(label, kPx);
            int valW = fonts_.semibold.measure(value, kPx);
            int totalAvail = rightEdge - (row.x + 16) - 14;
            int lblBudget = (lblW + valW <= totalAvail) ? lblW : std::max(totalAvail * 52 / 100, totalAvail - valW);
            int lblEnd = fonts_.semibold.drawTruncated(c, label, row.x + 16, ty, kPx, lblBudget, fg);
            int valBudget = std::max(50, rightEdge - lblEnd - 12);
            if (valW > valBudget) {
                value = fonts_.semibold.fit(value, kPx, valBudget);
                valW = fonts_.semibold.measure(value, kPx);
            }
            fonts_.semibold.draw(c, value, rightEdge - valW, ty, kPx, sel ? kDark : kGray);
        }
    }

    if (totalShown > kMaxVisible) {
        int trackH = visibleCount * kRowH - 8;
        int trackX = kMenuW - 14;
        int trackY = kTop + 2;
        c.fillRect({trackX, trackY, 4, trackH}, rgba(60, 60, 60), 2);
        int thumbH = std::max(24, trackH * kMaxVisible / totalShown);
        int thumbY = trackY + (trackH - thumbH) * startIdx / (totalShown - kMaxVisible);
        c.fillRect({trackX, thumbY, 4, thumbH}, kGray, 2);
    }

    if (activeTab_ == MenuTab::Guitar) drawGuitarTab(c);

    // LOWER SECTION (Utilizing lower empty third):
    // 1. Connection Statistics: 2 Columns at y = 716
    c.fillRect({kPad, 704, kMenuW - 2 * kPad, 2}, rgba(60, 60, 60));
    telemetry_.drawTwoColumnStats(c, fonts_, kPad, 716, kMenuW - 2 * kPad, 85, info);
    // Packets held by the Wi-Fi, again and again: what helps, on one line under the statistics.
    if (info.wifiHolds >= 3) {
        const std::string tip = trf(Str::WifiHoldTip, std::to_string(info.wifiHolds));
        const auto lines = fonts_.regular.wrap(tip, 14, kMenuW - 2 * kPad, 1);
        if (!lines.empty()) fonts_.regular.draw(c, lines[0], kPad, 795, 14, kWarnColor);
    }

    // 2. Controllers Header & Microphone VU Meter at y = 824
    c.fillRect({kPad, 812, kMenuW - 2 * kPad, 1}, rgba(50, 50, 50));
    fonts_.regular.draw(c, tr(Str::Controllers), kPad, 824, 18, kGray);

    {
        int barW = 140, barH = 12;
        int barX = kMenuW - kPad - barW;
        int barY = 826;
        std::string micLabel = tr(Str::MenuMicrophone);
        int mw = fonts_.regular.measure(micLabel, 15);
        fonts_.regular.draw(c, micLabel, barX - mw - 10, 824, 15, micMuted_ ? kDim : kGray);

        c.fillRect({barX, barY, barW, barH}, rgba(40, 40, 40), 6);
        c.strokeRect({barX, barY, barW, barH}, rgba(70, 70, 70), 1, 6);

        if (micMuted_) {
            int tw = fonts_.semibold.measure(tr(Str::MicMuted), 12);
            fonts_.semibold.draw(c, tr(Str::MicMuted), barX + (barW - tw) / 2, barY - 1, 12, rgba(230, 120, 50));
        } else {
            float lvl = std::clamp(micLevel_, 0.0f, 1.0f);
            int fillW = static_cast<int>(lvl * (barW - 4));
            if (fillW > 0) {
                c.fillRect({barX + 2, barY + 2, fillW, barH - 4}, rgba(30, 215, 96), 4);
                if (lvl > 0.85f) {
                    int peakW = static_cast<int>((lvl - 0.85f) / 0.15f * (barW - 4));
                    c.fillRect({barX + barW - 2 - peakW, barY + 2, peakW, barH - 4}, rgba(255, 204, 0), 4);
                }
            } else {
                c.fillCircle(barX + 7, barY + barH / 2, 2.5f, rgba(30, 215, 96, 160));
            }
        }
    }

    // 3. Controller Slots at y = 852
    const int slotW = (kMenuW - 2 * kPad) / static_cast<int>(pads_.size());
    for (int i = 0; i < static_cast<int>(pads_.size()); ++i) {
        int sx = kPad + i * slotW;
        constexpr int kIconW = 56;
        drawSlotIcon(c, fonts_.bold, sx + (slotW - kIconW) / 2, 852, kIconW, i, pads_[i], kPanel,
                     fonts_.hasIcons ? &fonts_.icons : nullptr);
        if (!pads_[i].connected || pads_[i].name.empty()) continue;
        auto name = fonts_.regular.wrap(pads_[i].name, 15, slotW - 8, 1);
        if (!name.empty())
            fonts_.regular.draw(c, name[0], sx + (slotW - fonts_.regular.measure(name[0], 15)) / 2,
                                852 + padIconHeight(kIconW) + 2, 15, kGray);
        if (i == 0) {
            if (micMuted_) {
                c.fillCircle(sx + (slotW + kIconW) / 2 - 2, 852 + 8, 3.5f, rgba(230, 120, 50));
            } else {
                c.fillCircle(sx + (slotW + kIconW) / 2 - 2, 852 + 8, 3.5f, rgba(30, 215, 96));
            }
        }
    }

    // 4. Dynamic Description of Selected Option & Button Hints at bottom
    const int hy = kMenuH - 46;
    c.fillRect({kPad, 930, kMenuW - 2 * kPad, 1}, rgba(50, 50, 50));
    if (resProgress_.active) {
        const float clamped = std::clamp(resProgress_.progress, 0.0f, 1.0f);
        const int pct = resProgress_.completed ? 100 : static_cast<int>(clamped * 100.0f + 0.5f);
        const std::string pctText = std::to_string(pct) + "%";
        const Rect box{kPad, 938, kMenuW - 2 * kPad, 72};
        c.fillRect(box, rgba(32, 36, 40), 8);
        c.strokeRect(box, resProgress_.completed ? rgba(34, 197, 94, 140) : rgba(255, 255, 255, 36), 1, 8);
        c.fillRect({box.x, box.y + 8, 4, box.h - 16}, resProgress_.completed ? rgba(34, 197, 94) : rgba(16, 124, 16), 2);

        const int ix = box.x + 14;
        const int iw = box.w - 26;
        const int titlePx = 16;
        const int subPx = 13;
        const int pctW = fonts_.bold.measure(pctText, titlePx);
        fonts_.semibold.drawTruncated(c, resProgress_.title, ix, box.y + 8, titlePx, std::max(80, iw - pctW - 10), kWhite);
        fonts_.bold.draw(c, pctText, ix + iw - pctW, box.y + 8, titlePx, resProgress_.completed ? rgba(74, 222, 128) : kWhite);

        const int barY = box.y + 34;
        const int barH = 10;
        c.fillRect({ix, barY, iw, barH}, rgba(255, 255, 255, 28), 5);
        const int fillW = resProgress_.completed ? iw : std::max(barH, static_cast<int>(iw * clamped));
        if (clamped > 0.0f || resProgress_.completed) {
            c.fillRect({ix, barY, std::min(fillW, iw), barH}, rgba(34, 197, 94), 5);
            if (!resProgress_.completed && fillW > barH + 8) {
                const int hiW = std::min(16, fillW - 4);
                c.fillRect({ix + fillW - hiW - 2, barY + 1, hiW, barH - 2}, rgba(134, 239, 172, 180), 4);
            }
        }
        if (!resProgress_.subtitle.empty()) {
            fonts_.regular.drawTruncated(c, resProgress_.subtitle, ix, box.y + 49, subPx, iw, kGray);
        }
    } else {
        const bool showKbmLegend = (mouseKeyboard_ || gfnStream_) && !g_keyboardHints;
        const int boxTop = 930;
        const int descBottom = showKbmLegend ? (hy - 32) : hy; // 986 or 1018
        const char* desc = itemDescription(selected_);
        if (desc && desc[0] != '\0') {
            const int descPx = showKbmLegend ? 14 : 15;
            const int kLineH = fonts_.scaleMetric(showKbmLegend ? 18 : 20);
            auto lines = fonts_.regular.wrap(desc, descPx, kMenuW - 2 * kPad, 2);
            if (!lines.empty()) {
                const int nLines = static_cast<int>(lines.size());
                const int textH = (nLines - 1) * kLineH + fonts_.regular.scaledPx(descPx);
                int gy = boxTop + std::max(2, (descBottom - boxTop - textH) / 2);
                for (const auto& l : lines) {
                    fonts_.regular.draw(c, l, kPad, gy, descPx, kDim);
                    gy += kLineH;
                }
            }
        }
        if (showKbmLegend) {
            const GlyphStyle st = g_glyphStyle.load();
            const std::string mouseChord = std::string(shortButtonGlyph(st, PadButton::Options)) + " + " +
                                           shortButtonGlyph(st, PadButton::R3);
            const std::string kbChord = std::string(shortButtonGlyph(st, PadButton::Options)) + " + " +
                                        shortButtonGlyph(st, PadButton::Triangle);
            const std::string legend = trf(Str::StreamMenuGfnShortcuts, mouseChord, kbChord);
            const Rect pill{kPad, hy - 30, kMenuW - 2 * kPad, 24};
            c.fillRect(pill, rgba(255, 255, 255, 16), 6);
            c.strokeRect(pill, rgba(255, 255, 255, 32), 1, 6);
            int legPx = 13;
            while (legPx > 10 && fonts_.semibold.measure(legend, legPx) > pill.w - 16) --legPx;
            const int lw = fonts_.semibold.measure(legend, legPx);
            fonts_.semibold.drawTruncated(c, legend, pill.x + std::max(8, (pill.w - lw) / 2),
                                          fonts_.semibold.centeredY(pill.y, pill.h, legPx), legPx, pill.w - 16, kGray);
        }
    }

    // Side Card: SmartGlass Web Gamepad QR Card (shows offline state inside card when web server is stopped)
    if (showQr_ && !statsCustomizing_ && !touchpadCustomizing_) {
        const int cardX = kMenuW + kCardGap;
        const int cardY = 204;
        WebControlCard::drawCard(c, fonts_, cardX, cardY, kCardW, 640, "", "");
    }

    const bool subItem = (selected_ == Stats || selected_ == Triggers || selected_ == DeadzoneItem ||
                          selected_ == TouchpadShortcutsItem || selected_ == GyroItem || selected_ == TouchLayoutStudioItem);
    const char* confirmLabel = (selected_ == Stats) ? tr(Str::StatsCustomize)
                             : subItem              ? tr(Str::Adjust)
                                                    : tr(Str::Select);

    const GlyphStyle tabStyle = g_glyphStyle.load();
    const char* tabBadge = g_keyboardHints ? "Q / E"
                         : tabStyle == GlyphStyle::Switch ? "L / R"
                         : tabStyle == GlyphStyle::Xbox ? "LB / RB"
                         : "L1 / R1";
    int x = kPad;
    int hintPx = 18;
    int hintGap = 20;
    int iconAdv = 34;
    if (fonts_.scale() > 1.0f) {
        hintGap = 12;
        iconAdv = 30;
        auto calcFooterW = [&](int px) {
            int w = iconAdv + fonts_.semibold.measure(confirmLabel, px) + hintGap +
                    iconAdv + fonts_.semibold.measure("QR Code", px) + hintGap +
                    iconAdv + fonts_.semibold.measure(tr(Str::Back), px);
            if (kPolicy.showTabBar && activeTab_ != MenuTab::Guitar) {
                w += hintGap + fonts_.bold.measure(tabBadge, 13) + 28 + fonts_.semibold.measure(tr(Str::MenuTabsLabel), px);
            }
            return w;
        };
        const int maxFooterW = kMenuW - kPad - 16;
        while (hintPx > 13 && calcFooterW(hintPx) > maxFooterW) --hintPx;
    }

    // Action Hints
    if (g_keyboardHints) {
        auto cap = [&](const char* key) {
            int kw = fonts_.bold.measure(key, 15) + 18;
            c.fillRect({x, hy, kw, 26}, rgba(255, 255, 255, 30), 6);
            c.strokeRect({x, hy, kw, 26}, kGray, 2, 6);
            fonts_.bold.draw(c, key, x + 9, fonts_.bold.centeredY(hy, 26, 15), 15, kWhite);
            return kw;
        };
        int kw = cap("Enter");
        x = fonts_.semibold.draw(c, confirmLabel, x + kw + 8, fonts_.semibold.centeredY(hy, 26, hintPx), hintPx, kGray) + hintGap;
        kw = cap("F");
        x = fonts_.semibold.draw(c, "QR Code", x + kw + 8, fonts_.semibold.centeredY(hy, 26, hintPx), hintPx, kGray) + hintGap;
        kw = cap("Esc");
        x = fonts_.semibold.draw(c, tr(Str::Back), x + kw + 8, fonts_.semibold.centeredY(hy, 26, hintPx), hintPx, kGray) + hintGap;
        if (kPolicy.showTabBar && activeTab_ != MenuTab::Guitar) {
            kw = cap("Q/E");
            fonts_.semibold.draw(c, tr(Str::MenuTabLabel), x + kw + 8, fonts_.semibold.centeredY(hy, 26, hintPx), hintPx, kGray);
        }
        return;
    }

    icon(!circleConfirms_, x, hy);
    x = fonts_.semibold.draw(c, confirmLabel, x + iconAdv, fonts_.semibold.centeredY(hy, 24, hintPx), hintPx, kGray) + hintGap;
    ui::drawFaceButton(c, fonts_.bold, g_glyphStyle, PadButton::Triangle, static_cast<float>(x + 13), static_cast<float>(hy + 12), 13.0f);
    x = fonts_.semibold.draw(c, "QR Code", x + iconAdv, fonts_.semibold.centeredY(hy, 24, hintPx), hintPx, kGray) + hintGap;
    icon(circleConfirms_, x, hy);
    x = fonts_.semibold.draw(c, tr(Str::Back), x + iconAdv, fonts_.semibold.centeredY(hy, 24, hintPx), hintPx, kGray) + hintGap;

    // L1 / R1 (or LB / RB) Tab Switch Hint; a guitar's menu has one tab.
    if (kPolicy.showTabBar && activeTab_ != MenuTab::Guitar) {
        int bw = fonts_.bold.measure(tabBadge, 13) + 20;
        c.fillRect({x, hy + 1, bw, 22}, rgba(255, 255, 255, 30), 4);
        fonts_.bold.draw(c, tabBadge, x + 10, fonts_.bold.centeredY(hy + 1, 22, 13), 13, kWhite);
        fonts_.semibold.draw(c, tr(Str::MenuTabsLabel), x + bw + (fonts_.scale() > 1.0f ? 6 : 10),
                             fonts_.semibold.centeredY(hy, 24, hintPx), hintPx, kGray);
    }
}

Canvas StreamMenu::renderMenu(const StreamInfo& info) const {
    Canvas c(0, 0);
    renderMenu(c, info);
    return c;
}

void StreamMenu::recordFrametime(float ms) const {
    if (ms <= 0.0f || ms > 250.0f) return;
    frametimes_.push_back(ms);
    if (frametimes_.size() > 60) frametimes_.erase(frametimes_.begin());
    telemetry_.recordFrametime(ms);
}

bool StreamMenu::hasVisibleStats(const StreamInfo& info) const {
    if (info.degraded) return true;
    if (statsMask_ & (StatsFps | StatsBitrate | StatsLatency | StatsLoss | StatsGraph)) return true;
    if ((statsMask_ & StatsQp) && info.qp >= 0) return true;
    if ((statsMask_ & StatsDelay) && (info.onScreenMs > 0 || info.decodeMs > 0)) return true;
    if ((statsMask_ & StatsMic) && !micMuted_) return true;
    return false;
}

void StreamMenu::renderStats(Canvas& c, const StreamInfo& info) const {
    std::string text;
    if (statsMask_ & StatsFps) {
        if (info.height > 0) text += std::to_string(info.height) + "p  ";
        text += fpsText(info);
    }
    if (statsMask_ & StatsBitrate) {
        if (!text.empty()) text += "  ";
        text += fmt("%.1f Mbps", info.mbps);
    }
    if (statsMask_ & StatsLatency) {
        if (!text.empty()) text += "  ";
        text += info.rttMs > 0 ? std::to_string(info.rttMs) + " ms" : "- ms";
    }
    if (statsMask_ & StatsLoss) {
        if (!text.empty()) text += "  ";
        text += fmt("%.1f%%", info.lossPct);
    }
    if ((statsMask_ & StatsQp) && info.qp >= 0) {
        if (!text.empty()) text += "  ";
        text += "QP " + fmt("%.0f", info.qp);
    }
    if (statsMask_ & StatsDelay) {
        if (info.onScreenMs > 0) {
            if (!text.empty()) text += "  ";
            text += "Screen " + fmt("%.1f ms", info.onScreenMs);
        }
        if (info.decodeMs > 0) {
            if (!text.empty()) text += "  ";
            text += "Dec " + fmt("%.1f ms", info.decodeMs) + (info.isHwDecode ? " HW" : " SW");
        }
    }
    if ((statsMask_ & StatsMic) && !micMuted_) {
        if (!text.empty()) text += "  ";
        text += "MIC";
    }
    constexpr int kPx = 18;
    std::string warn = info.degraded ? std::string("  ") + tr(Str::ConnectionUnstable) : std::string();
    bool showGraph = (statsMask_ & StatsGraph) != 0;
    if (text.empty() && warn.empty() && !showGraph) {
        c.reset(0, 0);
        return;
    }
    int tw = fonts_.semibold.measure(text, kPx);
    int w = tw + fonts_.semibold.measure(warn, kPx) + 28;
    w = std::max(w, 200);

    const int kH = showGraph ? fonts_.scaleMetric(62) : fonts_.scaleMetric(36);
    c.reset(w, kH, kPanel);
    if (!text.empty()) fonts_.semibold.draw(c, text, 14, 8, kPx, kWhite);
    if (!warn.empty()) fonts_.semibold.draw(c, warn, 14 + tw, 8, kPx, kWarnColor);

    if (showGraph) {
        const int graphY = fonts_.scaleMetric(32);
        telemetry_.drawSparkline(c, 14, graphY, w - 28, std::max(14, kH - graphY - 8));
    }
}

Canvas StreamMenu::renderStats(const StreamInfo& info) const {
    Canvas c(0, 0);
    renderStats(c, info);
    return c;
}

void StreamMenu::renderWarning(Canvas& c, bool wifi) const {
    const char* text = tr(wifi ? Str::WifiHoldPill : Str::ConnectionUnstable);
    constexpr int kPx = 20, kDot = 6;
    const int kH = fonts_.scaleMetric(36);
    int w = fonts_.semibold.measure(text, kPx) + 28 + 2 * kDot + 10;
    c.reset(w, kH, kPanel);
    c.fillCircle(14.0f + kDot, kH / 2.0f, static_cast<float>(kDot), kWarnColor);
    fonts_.semibold.draw(c, text, 14 + 2 * kDot + 10, fonts_.semibold.centeredY(0, kH, kPx), kPx, kWhite);
}

Canvas StreamMenu::renderWarning(bool wifi) const {
    Canvas c(0, 0);
    renderWarning(c, wifi);
    return c;
}

void StreamMenu::startGyroCalibration(int samples) {
    calibrator_.start(samples);
    calibrating_ = true;
    calSucceeded_ = false;
    calFailed_ = false;
    calProgress_ = 0.0f;
}

bool StreamMenu::feedGyroCalibration(const float rawW[3]) {
    if (!calibrating_) return false;
    bool done = calibrator_.feed(rawW);
    calProgress_ = calibrator_.progress();
    if (calibrator_.state == input::GyroCalibrator::State::Succeeded) {
        calibrating_ = false;
        calSucceeded_ = true;
        calFailed_ = false;
        gyroBias_[0] = calibrator_.resultBias[0];
        gyroBias_[1] = calibrator_.resultBias[1];
        gyroBias_[2] = calibrator_.resultBias[2];
        input::setGlobalGyroCalibration(gyroBias_, gyroYawScale_ / 100.0f, gyroPitchScale_ / 100.0f);
        return true;
    } else if (calibrator_.state == input::GyroCalibrator::State::Failed) {
        calibrating_ = false;
        calSucceeded_ = false;
        calFailed_ = true;
        return false;
    }
    return done;
}

bool StreamMenu::onTouch(const app::shell::TouchEvent& ev, NavInput& outNav) {
    if (!open_) return false;

    // Check sub-dialogs first
    if (stickDialog_.isOpen() || triggerDialog_.isOpen() || gyroDialog_.isOpen()) {
        if (ev.kind == app::shell::TouchEvent::Kind::Up) outNav.back = true;
        return true;
    }
    if (pickOpen_) {
        if (ev.kind == app::shell::TouchEvent::Kind::Up) pickOpen_ = false;
        return true;
    }

    float mx = ev.x - kMenuX;
    float my = ev.y - kMenuY;

    if (ev.kind == app::shell::TouchEvent::Kind::Down) {
        touchActive_ = true;
        touchFingerId_ = ev.fingerId;
        touchStartX_ = ev.x;
        touchStartY_ = ev.y;
        touchLastY_ = ev.y;
        touchDragging_ = false;
        return true;
    }

    if (!touchActive_ || touchFingerId_ != ev.fingerId) return false;

    if (ev.kind == app::shell::TouchEvent::Kind::Motion) {
        float totalDy = ev.y - touchStartY_;
        if (!touchDragging_ && std::abs(totalDy) >= 15.0f) {
            touchDragging_ = true;
        }
        if (touchDragging_) {
            if (onSessionTab()) return true;
            float dy = ev.y - touchLastY_;
            touchLastY_ = ev.y;
            int totalShown = 0;
            for (int i = 0; i < ItemCount; ++i) if (itemShown(i)) totalShown++;
            const int maxVis = effectiveMaxVisible(fonts_);
            const int rowH = effectiveRowHeight(fonts_);
            int maxScroll = std::max(0, (totalShown - maxVis) * rowH);
            scrollPixelOffset_ = std::clamp(scrollPixelOffset_ - dy, 0.0f, static_cast<float>(maxScroll));
            return true;
        }
        return false;
    }

    if (ev.kind == app::shell::TouchEvent::Kind::Up) {
        touchActive_ = false;
        if (touchDragging_) {
            touchDragging_ = false;
            if (kPolicy.pixelScroll) {
                const int maxVis = effectiveMaxVisible(fonts_);
                int shownList[ItemCount];
                int selIdx = 0;
                int totalShown = collectShownItems(shownList, selIdx);
                if (totalShown > maxVis) {
                    int startIdx = computeStartIndex(totalShown, selIdx, scrollPixelOffset_, fonts_);
                    if (selIdx < startIdx) {
                        selected_ = shownList[startIdx];
                    } else if (selIdx >= startIdx + maxVis) {
                        selected_ = shownList[startIdx + maxVis - 1];
                    }
                }
            }
            return true;
        }

        // Tap detected!
        // Tapping outside closes the menu
        if (mx < 0 || mx > (onSessionTab() ? kSessionPanelW : kMenuW) || my < 0 || my > (onSessionTab() ? sessionPanelHeight() : kMenuH)) {
            outNav.back = true;
            return true;
        }

        if (statsCustomizing_) {
            constexpr int kTop = 108, kRowH = 46;
            if (my >= kTop && my < kTop + 8 * kRowH) {
                int i = static_cast<int>((my - kTop) / kRowH);
                statsCustomIndex_ = std::clamp(i, 0, 7);
                outNav.accept = true;
                return true;
            }
            return false;
        }

        if (touchpadCustomizing_) {
            constexpr int kTop = 126, kRowH = 48;
            if (my >= kTop && my < kTop + 7 * kRowH) {
                int i = static_cast<int>((my - kTop) / kRowH);
                touchpadCustomIndex_ = std::clamp(i, 0, 6);
                outNav.accept = true;
                return true;
            }
            return false;
        }

        if (kPolicy.showTabBar && !onSessionTab() && activeTab_ != MenuTab::Guitar) {
            for (auto entry : visibleTabs()) {
                const Rect& r = tabRects_[static_cast<size_t>(entry.tab)];
                if (mx >= r.x && mx < r.x+r.w && my >= r.y && my < r.y+r.h) {
                    setTab(entry.tab);
                    return true;
                }
            }
        }
        if (onSessionTab()) {
            if (mx >= 28 && mx < 148 && my >= 22 && my < 64) {
                outNav.back = true;
                return true;
            }
            if (my >= sessionTop() && my < sessionTop() + 43*sessionRows()) {
                sessionRow_ = static_cast<int>((my-sessionTop())/43);
                outNav.accept = true;
            }
            return true;
        }

        // Items List tap
        const int kRowH = effectiveRowHeight(fonts_);
        const int kTop = kPolicy.listTop;
        const int kMaxVisible = effectiveMaxVisible(fonts_);
        int shownList[ItemCount];
        int selIdx = 0;
        int totalShown = collectShownItems(shownList, selIdx);
        int startIdx = computeStartIndex(totalShown, selIdx, scrollPixelOffset_, fonts_);
        int visibleCount = std::min(totalShown, kMaxVisible);

        for (int v = 0; v < visibleCount && activeTab_ != MenuTab::Guitar; ++v) {
            int i = shownList[startIdx + v];
            int rowY = kTop + v * kRowH;
            if (kPolicy.pinLeaveRowToBottom && activeTab_ != MenuTab::Controls && i == Leave)
                rowY = std::max(rowY + 16, 704 - 18 - (kRowH - 4));
            if (my >= rowY && my < rowY + kRowH && mx >= 16 && mx <= kMenuW - 16) {
                selected_ = i;
                // Value cycling items advance with right
                if (i == Resolution || i == Sharpness || i == Deband || i == Upscaler ||
                    i == FpsLimiterItem || i == BitrateLimiterItem || i == TouchOpacityItem ||
                    i == VibrationItem) {
                    outNav.right = true;
                } else {
                    outNav.accept = true;
                }
                return true;
            }
        }
        return false;
    }

    if (ev.kind == app::shell::TouchEvent::Kind::Cancel) {
        touchActive_ = false;
        touchDragging_ = false;
        return true;
    }
    return false;
}

bool StreamMenu::onTouch(float screenX, float screenY, NavInput& outNav) {
    app::shell::TouchEvent ev{app::shell::TouchEvent::Kind::Up, 0, screenX, screenY};
    return onTouch(ev, outNav);
}

}  // namespace xc::ui
