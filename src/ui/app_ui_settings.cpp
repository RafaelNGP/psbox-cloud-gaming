// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include "ui/app_ui_internal.h"
#include "app/web_server.h"
#include "ui/session_choices.h"
#include "ui/stream_menu.h"
#include "input/gyro.h"
#include "input/controller_backend.h"

namespace xc::ui {

namespace {
int s_gyroYawScale = 100;
int s_gyroPitchScale = 80;
float s_gyroBias[3] = {0, 0, 0};
bool s_gyroCalModalOpen = false;
input::GyroCalibrator s_gyroCalibrator;
uint64_t s_gyroCalDoneTime = 0;

static void renderGyroCalibrationModal(Canvas& c, const Fonts& fonts,
                                       const std::function<Rect(Canvas&, int, int, const std::string&)>& drawModalFn,
                                       const std::function<void(Canvas&, const std::vector<std::pair<int, const char*>>&)>& drawHintsFn,
                                       SettingsChoice& settings, app::GameProfile& activeGameProfile, bool gameSettingsOpen,
                                       bool& activeGameHasCustom, uint64_t lastRender, bool& dirty, bool& animating) {
    if (s_gyroCalibrator.state == input::GyroCalibrator::State::Calibrating) {
        float rawGyro[3]{0};
        input::pollPadRawGyro(0, rawGyro);
        bool done = s_gyroCalibrator.feed(rawGyro);
        dirty = true;
        animating = true;
        if (done) {
            s_gyroBias[0] = s_gyroCalibrator.resultBias[0];
            s_gyroBias[1] = s_gyroCalibrator.resultBias[1];
            s_gyroBias[2] = s_gyroCalibrator.resultBias[2];
            settings.gyroBias[0] = s_gyroBias[0];
            settings.gyroBias[1] = s_gyroBias[1];
            settings.gyroBias[2] = s_gyroBias[2];
            input::setGyroCalibration(s_gyroBias, s_gyroYawScale / 100.0f, s_gyroPitchScale / 100.0f);
            if (gameSettingsOpen) {
                activeGameProfile.gyroBias[0] = s_gyroBias[0];
                activeGameProfile.gyroBias[1] = s_gyroBias[1];
                activeGameProfile.gyroBias[2] = s_gyroBias[2];
                activeGameHasCustom = true;
            }
            s_gyroCalDoneTime = lastRender;
        } else if (s_gyroCalibrator.state == input::GyroCalibrator::State::Failed) {
            s_gyroCalDoneTime = lastRender;
        }
    }

    Rect panel = drawModalFn(c, 1080, 520, tr(Str::GyroCalibrationTitle));

    int textX = panel.x + 56;
    int textY = panel.y + 110;
    fonts.regular.draw(c, tr(Str::GyroCalibratingPrompt),
                       textX, textY, 24, rgba(230, 230, 230));
    textY += 45;

    // Progress bar
    float prog = s_gyroCalibrator.progress();
    int barW = panel.w - 112;
    int barH = 26;
    c.fillRect({textX, textY, barW, barH}, rgba(255, 255, 255, 25), 8);
    c.strokeRect({textX, textY, barW, barH}, rgba(255, 255, 255, 50), 2, 8);
    int fillW = static_cast<int>(barW * prog);
    if (fillW > 0) {
        Color barColor = s_gyroCalibrator.state == input::GyroCalibrator::State::Failed
            ? rgba(239, 68, 68)
            : s_gyroCalibrator.state == input::GyroCalibrator::State::Succeeded
                ? rgba(34, 197, 94)
                : rgba(59, 130, 246);
        c.fillRect({textX, textY, fillW, barH}, barColor, 8);
    }
    textY += 48;

    if (s_gyroCalibrator.state == input::GyroCalibrator::State::Calibrating) {
        std::string status = trf(Str::GyroCalibratingProgress, std::to_string(s_gyroCalibrator.sampleCount) +
                                 "/" + std::to_string(s_gyroCalibrator.targetSamples));
        fonts.semibold.draw(c, status, textX, textY, 22, kWhite);
        textY += 32;
        fonts.regular.draw(c, tr(Str::GyroCalibratingDesc), textX, textY, 20, kGray);
    } else if (s_gyroCalibrator.state == input::GyroCalibrator::State::Succeeded) {
        fonts.bold.draw(c, tr(Str::GyroCalibratedSuccess), textX, textY, 26, rgba(74, 222, 128));
        textY += 38;
        fonts.regular.draw(c, tr(Str::GyroCalibratedSuccessDesc), textX, textY, 22, rgba(200, 230, 200));
        textY += 32;
        fonts.regular.draw(c, tr(Str::GyroCalibratedSaved), textX, textY, 20, kGray);
    } else if (s_gyroCalibrator.state == input::GyroCalibrator::State::Failed) {
        fonts.bold.draw(c, tr(Str::GyroCalibratedFailed), textX, textY, 26, rgba(248, 113, 113));
        textY += 38;
        fonts.regular.draw(c, tr(Str::GyroCalibratedFailedDesc), textX, textY, 22, rgba(254, 202, 202));
        textY += 32;
        fonts.regular.draw(c, tr(Str::GyroCalibratedRetry), textX, textY, 20, kGray);
    }

    c.fillRect({0, kH - 80, kW, 80}, kBg);
    drawHintsFn(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
}
}  // namespace


bool AppUi::settingsLightBar(int& mode, Color& colour) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ != Screen::Settings) return false;
    mode = pickerOpen_ ? 1 : settings_.lightBarMode;
    colour = pickerOpen_ ? pickerColour() : settings_.lightBarColour;
    return true;
}

bool AppUi::settingsTriggerFeel(int& strength, int& hzIndex, int& resistance, bool& pulses, int& profile) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ != Screen::Settings && !gameSettingsOpen_) return false;
    strength = settings_.triggerStrength;
    hzIndex = settings_.triggerHz;
    resistance = settings_.triggerResistance;
    pulses = settings_.triggerPulses;
    profile = settings_.triggerProfile;
    return true;
}

bool AppUi::triggerTest(float& l2, float& r2) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if ((screen_ != Screen::Settings && !gameSettingsOpen_) || tester_ != Tester::Triggers) return false;
    l2 = testL2_;
    r2 = testR2_;
    return true;
}

void AppUi::openTester(Tester t) {
    // Caller holds mutex_. Circle puts back what was there.
    tester_ = t;
    testerRow_ = 0;
    testerStick_ = 0;
    testerBackup_ = settings_;
    keysRow_ = keysCol_ = 0;
    captureSince_ = 0;
    keyRefused_ = 0;
    if (t == Tester::Gyro) {
        if (!gyroDialog_) gyroDialog_ = std::make_unique<GyroWheelDialog>();
        if (gameSettingsOpen_) {
            // The game's profile lives in this screen until it is saved: the dialog edits a copy.
            const auto& p = activeGameProfile_;
            gyroDialog_->setGameName(detail_.name);
            gyroDialog_->openDetached(0, p.gyroLevel, p.gyroYawScale, p.gyroPitchScale, p.gyroBias, p.gyroCurveStart,
                                      p.gyroCurveExp, p.gyroInvertX, p.gyroInvertY);
        } else {
            gyroDialog_->setGameName("");
            gyroDialog_->open(0, "");
        }
    } else if (t == Tester::NetworkTest) {
        networkTest_.running = true;
        networkTest_.natStatus = "Probing UDP STUN...";
        networkTest_.regions.clear();
        if (!regions_.empty()) {
            for (const auto& r : regions_) {
                networkTest_.regions.push_back({r, -1, -1});
            }
        } else {
            networkTest_.regions = {
                {"BrazilSouth", -1, -1},
                {"EastUS", -1, -1},
                {"EastUS2", -1, -1},
                {"SouthCentralUS", -1, -1},
                {"WestUS2", -1, -1},
                {"WestEurope", -1, -1},
            };
        }
    }
    dirty_ = true;
}

bool AppUi::capturingKey() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return tester_ == Tester::Keys && captureSince_ && (screen_ == Screen::Settings || gameSettingsOpen_);
}

void AppUi::captureKey(uint8_t code) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (tester_ != Tester::Keys || !captureSince_ || keysRow_ >= kKeysPerColumn) return;
    dirty_ = true;
    if (input::isReservedKey(code)) {  // still waiting: another key
        keyRefused_ = code;
        return;
    }
    auto action = static_cast<input::KeyAction>((keysCol_ / 2) * kKeysPerColumn + keysRow_);
    input::assignKey(settings_.keyMap, action, keysCol_ % 2, code);
    captureSince_ = 0;
    keyRefused_ = 0;
}

void AppUi::handleKeysTester(const NavInput& in) {
    // Caller holds mutex_. Each change applies at once; Circle goes back
    // with them (as Settings itself), "Reset to default" puts the first back.
    auto& map = settings_.keyMap;
    if (captureSince_) {
        // Waiting for a key (captureKey): Circle or 10 s give up.
        if (in.back || (in.nowMs > captureSince_ && in.nowMs - captureSince_ > 10000))
            captureSince_ = 0, keyRefused_ = 0, dirty_ = true;
        return;
    }
    constexpr int kRows = kKeysPerColumn + 1;
    if (in.up) keysRow_ = (keysRow_ + kRows - 1) % kRows, dirty_ = true;
    if (in.down) keysRow_ = (keysRow_ + 1) % kRows, dirty_ = true;
    if (keysRow_ < kKeysPerColumn) {
        if (in.left && keysCol_ > 0) --keysCol_, dirty_ = true;
        if (in.right && keysCol_ < 3) ++keysCol_, dirty_ = true;
    }
    size_t action = static_cast<size_t>((keysCol_ / 2) * kKeysPerColumn + keysRow_);
    if (in.accept) {
        if (keysRow_ == kKeysPerColumn)
            map = input::defaultKeyMap();
        else
            captureSince_ = in.nowMs ? in.nowMs : 1;
        keyRefused_ = 0;
        dirty_ = true;
    }
    if (in.square && keysRow_ < kKeysPerColumn) map[action][static_cast<size_t>(keysCol_ % 2)] = 0, dirty_ = true;
    if (in.back) {
        if (gameSettingsOpen_) {
            if (map != activeGameProfile_.keyMap) activeGameProfile_.keyMap = map, activeGameHasCustom_ = true;
            settings_ = testerBackup_;
        }
        tester_ = Tester::None;
        dirty_ = true;
    }
}

void AppUi::openPadTester() {
    // Caller holds mutex_. A copy of the map and touchpad shortcuts in force
    // (Settings', or the game's with its settings open) is what the screen edits.
    tester_ = Tester::Pad;
    padWork_ = gameSettingsOpen_ ? activeGameProfile_.padMap : settings_.padMap;
    if (!input::padMapValid(padWork_)) padWork_ = input::defaultPadMap();
    touchpadWork_ = gameSettingsOpen_ ? activeGameProfile_.touchpadShortcuts : settings_.touchpadShortcuts;
    padRow_ = padCol_ = 0;
    padCaptureSince_ = 0;
    padTesterTab_ = 0;
    touchpadRow_ = 0;
    touchpadDropdownOpen_ = false;
    touchpadDropdownIndex_ = 0;
    touchpadDropdownTop_ = 0;
    dirty_ = true;
}

void AppUi::handlePadTester(const NavInput& in) {
    if (touchpadDropdownOpen_) {
        constexpr int kMaxVisible = 8;
        constexpr int n = input::kTouchpadActions;
        if (in.up) {
            touchpadDropdownIndex_ = (touchpadDropdownIndex_ + n - 1) % n;
            if (touchpadDropdownIndex_ < touchpadDropdownTop_) touchpadDropdownTop_ = touchpadDropdownIndex_;
            else if (touchpadDropdownIndex_ >= touchpadDropdownTop_ + kMaxVisible)
                touchpadDropdownTop_ = touchpadDropdownIndex_ - kMaxVisible + 1;
            dirty_ = true;
        }
        if (in.down) {
            touchpadDropdownIndex_ = (touchpadDropdownIndex_ + 1) % n;
            if (touchpadDropdownIndex_ < touchpadDropdownTop_) touchpadDropdownTop_ = touchpadDropdownIndex_;
            else if (touchpadDropdownIndex_ >= touchpadDropdownTop_ + kMaxVisible)
                touchpadDropdownTop_ = touchpadDropdownIndex_ - kMaxVisible + 1;
            dirty_ = true;
        }
        if (in.accept) {
            touchpadWork_.set(touchpadRow_, static_cast<input::TouchpadAction>(touchpadDropdownIndex_));
            touchpadDropdownOpen_ = false;
            dirty_ = true;
        }
        if (in.back) {
            touchpadDropdownOpen_ = false;
            dirty_ = true;
        }
        return;
    }

    if (caps_.touchpad && (in.l1 || in.r1)) {
        padTesterTab_ = 1 - padTesterTab_;
        dirty_ = true;
        return;
    }

    if (padTesterTab_ == 1) {
        constexpr int kRows = input::kTouchpadTriggers + 1;  // 0..5 triggers, 6 Reset to default
        if (in.up) touchpadRow_ = (touchpadRow_ + kRows - 1) % kRows, dirty_ = true;
        if (in.down) touchpadRow_ = (touchpadRow_ + 1) % kRows, dirty_ = true;
        if (touchpadRow_ < input::kTouchpadTriggers) {
            if (in.accept) {
                touchpadDropdownOpen_ = true;
                touchpadDropdownIndex_ = static_cast<int>(touchpadWork_.get(touchpadRow_));
                constexpr int kMaxVisible = 8;
                touchpadDropdownTop_ = std::clamp(touchpadDropdownIndex_ - 3, 0, std::max(0, input::kTouchpadActions - kMaxVisible));
                dirty_ = true;
            }
            if (in.square) {
                touchpadWork_.set(touchpadRow_, input::defaultTouchpadShortcuts().get(touchpadRow_));
                dirty_ = true;
            }
        } else if (in.accept) {
            touchpadWork_ = input::defaultTouchpadShortcuts();
            dirty_ = true;
        }
        if (in.back) {
            dirty_ = true;
            if (!input::padMapValid(padWork_)) {
                padTesterTab_ = 0;
                return;
            }
            if (gameSettingsOpen_) {
                if (padWork_ != activeGameProfile_.padMap) activeGameProfile_.padMap = padWork_, activeGameHasCustom_ = true;
                if (touchpadWork_ != activeGameProfile_.touchpadShortcuts) activeGameProfile_.touchpadShortcuts = touchpadWork_, activeGameHasCustom_ = true;
            } else {
                settings_.padMap = padWork_;
                settings_.touchpadShortcuts = touchpadWork_;
            }
            tester_ = Tester::None;
        }
        return;
    }

    const bool mapSwap = gameSettingsOpen_ ? activeGameProfile_.circleConfirms : settings_.circleConfirms;
    constexpr int kPerColumn = input::kPadFns / 2, kButtonsRow = kPerColumn;
    const auto fn = static_cast<input::PadFn>(padCol_ * kPerColumn + std::min(padRow_, kPerColumn - 1));
    if (padCaptureSince_) {
        if (in.padPressed) {
            uint8_t slot = 0;
            while (!(in.padPressed & (1u << slot))) ++slot;
            const uint8_t onPad = input::physicalSource(slot, circleConfirms_);
            input::assignPadSource(padWork_, fn, input::physicalSource(onPad, mapSwap));
            padCaptureSince_ = 0;
            dirty_ = true;
        } else if (in.nowMs > padCaptureSince_ && in.nowMs - padCaptureSince_ > 5000) {
            padCaptureSince_ = 0;
            dirty_ = true;
        }
        return;
    }
    if (in.up) padRow_ = (padRow_ + kButtonsRow) % (kButtonsRow + 1), dirty_ = true;
    if (in.down) padRow_ = (padRow_ + 1) % (kButtonsRow + 1), dirty_ = true;
    if (padRow_ < kButtonsRow && (in.left || in.right)) padCol_ = 1 - padCol_, dirty_ = true;
    if (in.accept) {
        dirty_ = true;
        if (padRow_ < kButtonsRow) {
            padCaptureSince_ = in.nowMs ? in.nowMs : 1;
        } else {
            padWork_ = input::defaultPadMap();  // Unified Reset to default
        }
    }
    if (in.square && padRow_ < kButtonsRow) input::assignPadSource(padWork_, fn, input::kPadNone), dirty_ = true;
    if (in.back) {
        dirty_ = true;
        if (!input::padMapValid(padWork_)) return;  // incomplete: the warning says what's missing
        if (gameSettingsOpen_) {
            if (padWork_ != activeGameProfile_.padMap) activeGameProfile_.padMap = padWork_, activeGameHasCustom_ = true;
            if (touchpadWork_ != activeGameProfile_.touchpadShortcuts) activeGameProfile_.touchpadShortcuts = touchpadWork_, activeGameHasCustom_ = true;
        } else {
            settings_.padMap = padWork_;
            settings_.touchpadShortcuts = touchpadWork_;
        }
        tester_ = Tester::None;
    }
}

void AppUi::openTouchpadTester() {
    openPadTester();
    padTesterTab_ = 1;
}

void AppUi::handleTouchpadTester(const NavInput& in) {
    handlePadTester(in);
}

void AppUi::handleTester(const NavInput& in) {
    // Caller holds mutex_. Changes apply as they are made (the pad follows);
    // Cross keeps them, Circle puts the old ones back.
    if (tester_ == Tester::GyroCal) {
        if (in.back) {
            s_gyroCalibrator.reset();
            s_gyroCalModalOpen = false;
            tester_ = Tester::None;
            dirty_ = true;
            return;
        }
        if (in.accept && s_gyroCalibrator.isDone()) {
            s_gyroCalModalOpen = false;
            tester_ = Tester::None;
            dirty_ = true;
            return;
        }
        return;
    }
    if (tester_ == Tester::Keys) return handleKeysTester(in);
    if (tester_ == Tester::Pad) return handlePadTester(in);
    if (tester_ == Tester::Touchpad) return handleTouchpadTester(in);
    if (tester_ == Tester::Gyro) {
        if (gyroDialog_) {
            gyroDialog_->handleInput(in);
            dirty_ = true;
            if (!gyroDialog_->isOpen()) {
                const float* b = gyroDialog_->bias();
                if (gameSettingsOpen_) {
                    activeGameProfile_.gyroLevel = gyroDialog_->level();
                    activeGameProfile_.gyroYawScale = gyroDialog_->yawScale();
                    activeGameProfile_.gyroPitchScale = gyroDialog_->pitchScale();
                    for (int i = 0; b && i < 3; ++i) activeGameProfile_.gyroBias[i] = b[i];
                    activeGameProfile_.gyroCurveStart = gyroDialog_->curveStart();
                    activeGameProfile_.gyroCurveExp = gyroDialog_->curveExp();
                    activeGameProfile_.gyroInvertX = gyroDialog_->invertX();
                    activeGameProfile_.gyroInvertY = gyroDialog_->invertY();
                    activeGameHasCustom_ = true;
                } else {
                    settings_.gyroLevel = gyroDialog_->level();
                    settings_.gyroYawScale = gyroDialog_->yawScale();
                    settings_.gyroPitchScale = gyroDialog_->pitchScale();
                    for (int i = 0; b && i < 3; ++i) settings_.gyroBias[i] = b[i];
                }
                tester_ = Tester::None;
                dirty_ = true;
            }
        } else {
            tester_ = Tester::None;
            dirty_ = true;
        }
        return;
    }
    if (tester_ == Tester::Sticks) {
        // L1 / R1 pick the stick, the D-pad (only: the sticks are what is
        // being tried) changes its dead zone.
        if (in.l1 || in.r1) testerStick_ = in.r1 ? 1 : 0, dirty_ = true;
        int& zone = settings_.deadzone[testerStick_];
        int dz = std::clamp(zone + (in.dpadRight ? 1 : 0) - (in.dpadLeft ? 1 : 0), 0, kMaxDeadzone);
        if (dz != zone) zone = dz, dirty_ = true;
        const float now[4] = {in.rawLX, in.rawLY, in.rawRX, in.rawRY};
        for (int i = 0; i < 4; ++i)
            if (now[i] != testSticks_[i]) testSticks_[i] = now[i], dirty_ = true;
    } else {
        if (in.up && testerRow_ > 0) --testerRow_, dirty_ = true;
        if (in.down && testerRow_ < triggerTesterRows() - 1) ++testerRow_, dirty_ = true;
        int delta = (in.right ? 1 : 0) - (in.left ? 1 : 0);
        if (delta && testerRow_ == 0)
            settings_.triggerStrength = std::clamp(settings_.triggerStrength + delta, 0, input::kTriggerStrengths - 1);
        if (delta && testerRow_ == 1) settings_.triggerHz = std::clamp(settings_.triggerHz + delta, 0, 2);
        if (delta && testerRow_ == 2)
            settings_.triggerResistance = std::clamp(settings_.triggerResistance + delta, 0, input::kTriggerResistances - 1);
        if (delta && testerRow_ == 3) settings_.triggerPulses = !settings_.triggerPulses;
        if (delta && testerRow_ == 4) settings_.triggerProfile = std::clamp(settings_.triggerProfile + delta, 0, input::kTriggerProfiles - 1);
        if (delta) dirty_ = true;
        if (in.l2Analog != testL2_ || in.r2Analog != testR2_) testL2_ = in.l2Analog, testR2_ = in.r2Analog, dirty_ = true;
    }
    if (in.accept || in.back) {
        if (gameSettingsOpen_) {
            bool changed = settings_.deadzone[0] != activeGameProfile_.deadzoneLeft ||
                           settings_.deadzone[1] != activeGameProfile_.deadzoneRight ||
                           settings_.triggerStrength != activeGameProfile_.triggerStrength ||
                           settings_.triggerHz != activeGameProfile_.triggerHz ||
                           settings_.triggerResistance != activeGameProfile_.triggerResistance ||
                           settings_.triggerPulses != activeGameProfile_.triggerPulses ||
                           settings_.triggerProfile != activeGameProfile_.triggerProfile;
            if (changed || in.accept) {
                activeGameProfile_.deadzoneLeft = settings_.deadzone[0];
                activeGameProfile_.deadzoneRight = settings_.deadzone[1];
                activeGameProfile_.triggerStrength = settings_.triggerStrength;
                activeGameProfile_.triggerHz = settings_.triggerHz;
                activeGameProfile_.triggerResistance = settings_.triggerResistance;
                activeGameProfile_.triggerPulses = settings_.triggerPulses;
                activeGameProfile_.triggerProfile = settings_.triggerProfile;
                activeGameHasCustom_ = true;
            }
            settings_ = testerBackup_;
        }
        tester_ = Tester::None;
        testL2_ = testR2_ = 0;
        dirty_ = true;
    }
}

void AppUi::openColourPicker(int previousMode) {
    // Caller holds mutex_. Starts on the colour saved.
    float h, s, v;
    colourHsv(settings_.lightBarColour, h, s, v);
    pickU_ = s * std::cos(h * 6.2832f);
    pickV_ = s * std::sin(h * 6.2832f);
    pickValue_ = std::max(kMinValue, v);
    pickerPrevMode_ = previousMode;
    pickerLastMs_ = 0;
    pickerOpen_ = true;
    dirty_ = true;
}

Color AppUi::pickerColour() const {
    float h = std::atan2(pickV_, pickU_) / 6.2832f;
    return hsvColour(h < 0 ? h + 1 : h, std::min(1.0f, std::hypot(pickU_, pickV_)), pickValue_);
}

void AppUi::handleColourPicker(const NavInput& in) {
    // Caller holds mutex_. The stick moves the cursor smoothly, the D-pad a
    // step at a time; L2 / R2 change the brightness.
    float dt = pickerLastMs_ && in.nowMs > pickerLastMs_ ? std::min(0.1f, (in.nowMs - pickerLastMs_) / 1000.0f) : 0;
    pickerLastMs_ = in.nowMs;
    float u = pickU_, v = pickV_;
    auto axis = [](float a) { return std::abs(a) < 0.2f ? 0.0f : a; };
    u += axis(in.stickX) * 1.1f * dt;
    v += axis(in.stickY) * 1.1f * dt;
    constexpr float kStep = 0.05f;
    if (in.left) u -= kStep;
    if (in.right) u += kStep;
    if (in.up) v -= kStep;
    if (in.down) v += kStep;
    if (float d = std::hypot(u, v); d > 1) u /= d, v /= d;
    if (u != pickU_ || v != pickV_) pickU_ = u, pickV_ = v, dirty_ = true;
    if (in.l2) pickValue_ = std::max(kMinValue, pickValue_ - 0.1f), dirty_ = true;
    if (in.r2) pickValue_ = std::min(1.0f, pickValue_ + 0.1f), dirty_ = true;
    if (in.accept) {
        settings_.lightBarColour = pickerColour();
        settings_.lightBarMode = 1;
        pickerOpen_ = false;
        dirty_ = true;
    } else if (in.back) {
        settings_.lightBarMode = pickerPrevMode_;
        pickerOpen_ = false;
        dirty_ = true;
    }
}

void AppUi::setGyroDefaults(int mode, int level) {
    std::lock_guard<std::mutex> lock(mutex_);
    gyroMode_ = mode;
    gyroLevel_ = level;
    settings_.gyroMode = mode;
    settings_.gyroLevel = level;
    float y = 1.0f, p = 0.8f;
    input::getGlobalGyroCalibration(s_gyroBias, y, p);
    s_gyroYawScale = static_cast<int>(std::round(y * 100.0f));
    s_gyroPitchScale = static_cast<int>(std::round(p * 100.0f));
    settings_.gyroYawScale = s_gyroYawScale;
    settings_.gyroPitchScale = s_gyroPitchScale;
    settings_.gyroBias[0] = s_gyroBias[0];
    settings_.gyroBias[1] = s_gyroBias[1];
    settings_.gyroBias[2] = s_gyroBias[2];
    dirty_ = true;
}

void AppUi::setPerGameSettings(const std::map<std::string, app::GameProfile>& perGame) {
    std::lock_guard<std::mutex> lock(mutex_);
    perGameSettings_ = perGame;
    dirty_ = true;
}

void AppUi::openGameSettings() {
    gameSettingsOpen_ = true;
    gameSettingsRow_ = 0;
    activeGameMouseSupported_ = detail_.mouseKeyboard;
    std::string key = app::gameProfileKey(detail_.productId, detail_.titleId);
    auto it = perGameSettings_.find(key);
    if (it != perGameSettings_.end()) {
        activeGameHasCustom_ = true;
        activeGameProfile_ = it->second;
        if (!activeGameProfile_.syncTrophiesChosen) activeGameProfile_.syncTrophies = settings_.syncTrophies;  // follows the general setting
    } else {
        activeGameHasCustom_ = false;
        activeGameProfile_.sharpness = settings_.sharpness;
        activeGameProfile_.deband = settings_.deband;
        activeGameProfile_.upscaler = settings_.upscaler;
        activeGameProfile_.videoDecoder = settings_.videoDecoder;
        activeGameProfile_.resolution = settings_.resolution;
        activeGameProfile_.deadzoneLeft = settings_.deadzone[0];
        activeGameProfile_.deadzoneRight = settings_.deadzone[1];
        activeGameProfile_.triggerStrength = settings_.triggerStrength;
        activeGameProfile_.triggerHz = settings_.triggerHz;
        activeGameProfile_.triggerResistance = settings_.triggerResistance;
        activeGameProfile_.triggerPulses = settings_.triggerPulses;
        activeGameProfile_.triggerProfile = settings_.triggerProfile;
        activeGameProfile_.audioHaptics = settings_.audioHaptics;
        activeGameProfile_.circleConfirms = settings_.circleConfirms;
        activeGameProfile_.highRefresh = settings_.highRefresh;
        activeGameProfile_.keyMap = settings_.keyMap;
        activeGameProfile_.padMap = settings_.padMap;
        activeGameProfile_.gyroMode = gyroMode_;
        activeGameProfile_.gyroLevel = gyroLevel_;
        activeGameProfile_.gyroYawScale = s_gyroYawScale;
        activeGameProfile_.gyroPitchScale = s_gyroPitchScale;
        activeGameProfile_.gyroBias[0] = s_gyroBias[0];
        activeGameProfile_.gyroBias[1] = s_gyroBias[1];
        activeGameProfile_.gyroBias[2] = s_gyroBias[2];
        activeGameProfile_.touchpadMouse = settings_.touchpadMouse;
        activeGameProfile_.touchpadShortcuts = settings_.touchpadShortcuts;
        activeGameProfile_.locale.clear();
        activeGameProfile_.syncTrophies = settings_.syncTrophies;  // as the general setting until changed here
        activeGameProfile_.syncTrophiesChosen = false;
    }
    if (!detail_.xboxTitleId.empty()) activeGameProfile_.xboxTitleId = detail_.xboxTitleId;
    if (!detail_.name.empty()) activeGameProfile_.gameName = detail_.name;
}

void AppUi::closeGameSettings() {
    gameSettingsOpen_ = false;
    tester_ = Tester::None;
}

void AppUi::setRegions(std::vector<std::string> regions, const std::string& defaultRegion) {
    std::lock_guard<std::mutex> lock(mutex_);
    regions_ = std::move(regions);
    defaultRegion_ = defaultRegion;
    dirty_ = true;
}

std::vector<std::string> AppUi::settingOptions(int row) const {
    // Caller holds mutex_.
    std::vector<std::string> out;
    auto withMs = [&](std::string label, const std::string& region) {
        auto ms = regionMs_.find(region);
        if (ms != regionMs_.end()) label += "  \xE2\x80\xA2  " + std::to_string(ms->second) + " ms";
        return label;
    };
    if (row == 0) {
        for (int i = 0; i < static_cast<int>(Language::Count); ++i) out.push_back(languageName(static_cast<Language>(i)));
    } else if (row == 1) {
        out = {tr(Str::Res720), tr(Str::Res1080), tr(Str::Res1080HQ), tr(Str::ResBest)};  // kResolutionOrder
    } else if (row == 3) {
        // Left and right stick (the tester changes them).
        out = {std::to_string(settings_.deadzone[0]) + " %  \xC2\xB7  " + std::to_string(settings_.deadzone[1]) + " %"};
    } else if (row == 4) {
        out = {tr(Str::Deactivated), tr(Str::TriggerLight), tr(Str::TriggerMedium), tr(Str::TriggerStrong),
               tr(Str::TriggerMax)};
    } else if (row == 5) {
        out = {"", ""};  // Cross, Circle: drawn as the buttons
    } else if (row == 6) {
        out = {tr(Str::LightBarGame), tr(Str::LightBarCustom), tr(Str::Deactivated)};
    } else if (row == 7) {
        // Updates: Cross acts, no list.
    } else if (row == 9) {
        out = {tr(Str::Deactivated), tr(Str::HighRefreshOn)};
    } else if (row == 13) {
        out = {tr(Str::DisplayWindow), tr(Str::DisplayFullscreen)};
    } else if (row == 10) {
        out.reserve(kBitrateOptionCount);
        for (int mbps = kBitrateMinMbps; mbps <= kBitrateMaxMbps; ++mbps) {
            out.push_back(StreamMenu::formatBitrateLabel(mbps));
        }
        out.push_back(StreamMenu::formatBitrateLabel(0));
    } else if (row == 26) {
        out = {tr(Str::FpsUnlimited), "30 FPS", "60 FPS", "120 FPS"};
    } else if (row == 11) {
        for (int v : kVolumes) out.push_back(std::to_string(v) + " %");
    } else if (row == 16) {
        out = {tr(Str::Deactivated), tr(Str::Activated)};
    } else if (row == 12) {
        // The keys' own screen changes them.
        out = {tr(settings_.keyMap == input::defaultKeyMap() ? Str::ProfileDefault : Str::ProfileCustom)};
    } else if (row == 14) {
        // So do the controller buttons'.
        out = {tr(settings_.padMap == input::defaultPadMap() ? Str::ProfileDefault : Str::ProfileCustom)};
    } else if (row == 29 || row == 30 || row == kVibrationSetting || row == kReduceMotionSetting) {
        out = {tr(Str::Deactivated), tr(Str::Activated)};
    } else if (row == kLoftMusicVolumeSetting || row == kVoiceVolumeSetting) {
        out = {tr(Str::Mute), "25 %", "50 %", "75 %", "100 %"};
    } else if (row == kAutoReconnectSetting) {
        for (int i = 0; i < app::sessionChoiceCounts[app::Reconnect]; ++i) out.push_back(sessionChoiceLabel(app::Reconnect, i));
    } else if (row == kAccountCenterSetting) {
        out = {providerStatusPillLocked()};
    } else if (row == 15) {
        out = {
            tr(Str::Off),
            tr(Str::GyroAlways),
            tr(Str::GyroAiming),
            tr(Str::GyroSteering),
            tr(Str::GyroSteeringDrive),
            tr(Str::GyroCalibrateAction),
            trf(Str::GyroYawSens, std::to_string(s_gyroYawScale)),
            trf(Str::GyroPitchSens, std::to_string(s_gyroPitchScale))
        };
    } else if (row == 17) {
        out = {tr(Str::RunCheck)};
    } else if (row == 18) {
        out = {tr(Str::RunTest)};
    } else if (row == 19) {
        out = {tr(Str::SupportKoFi)};
    } else if (row == 20) {
        out = {tr(Str::VideoDecoderHw), tr(Str::VideoDecoderSw)};
    } else if (row == kSwitchRendererSetting) {
        out = {tr(Str::SwitchRendererFramebuffer), tr(Str::SwitchRendererDeko3d)};
    } else if (row == 21) {
        out = {tr(Str::Off), tr(Str::SharpLow), tr(Str::SharpMedium), tr(Str::SharpHigh)};
    } else if (row == 23) {
        out = {tr(Str::ResetSettings)};
    } else if (row == 22 || row == 24) {
        out = {tr(Str::Deactivated), tr(Str::Activated)};
    } else if (row == 25) {
        out = {tr(Str::RemoveTrophiesConfirm)};
    } else if (row == 8 || row == 27) {
        out.push_back(row == 27 ? tr(Str::StoreCountryAuto) : loginCountryOffText());
        for (const char* country : kLoginCountries) out.push_back(loginCountryName(country));
    } else if (row == 28) {
        out = {tr(Str::UiScaleNormal), tr(Str::UiScaleLarge), tr(Str::UiScaleExtraLarge)};
    } else {
        // Automatic first, then the regions in the login's order.
        out.push_back(withMs(trf(Str::RegionAuto, defaultRegion_.empty() ? "-" : prettyRegion(defaultRegion_)),
                             defaultRegion_));
        for (const auto& r : regions_) out.push_back(withMs(prettyRegion(r), r));
    }
    return out;
}

int AppUi::settingSelected(int row) const {
    // Caller holds mutex_.
    if (row == 0) return settings_.language;
    if (row == 22) return settings_.automaticReports ? 1 : 0;
    if (row == 28) return std::clamp(settings_.uiScale, 0, 2);
    if (row == 1) {
        const int curRes = settings_.resolution == 3 ? 0 : settings_.resolution;
        for (int i = 0; i < 4; ++i)
            if (kResolutionOrder[i] == curRes) return i;
    }
    if (row == 3 || row == 12 || row == 14 || row == 17 || row == 18 || row == 19 || row == 23 || row == 25) return 0;
    if (row == 4) return settings_.triggerStrength;
    if (row == 5) return settings_.circleConfirms ? 1 : 0;
    if (row == 6) return settings_.lightBarMode;
    if (row == 7) return 0;
    if (row == 9) return settings_.highRefresh ? 1 : 0;
    if (row == 13) return settings_.fullscreen ? 1 : 0;
    if (row == 15) return std::clamp(settings_.gyroMode, 0, 4);
    if (row == 16) return settings_.queueReadyAlert ? 1 : 0;
    if (row == 20) return std::clamp(settings_.videoDecoder, 0, 1);
    if (row == 21) return std::clamp(settings_.audioHaptics, 0, 3);
    if (row == 29) return settings_.loftEnabled ? 1 : 0;
    if (row == 30) return settings_.frameInterpolation ? 1 : 0;
    if (row == kVibrationSetting) return settings_.vibrationEnabled ? 1 : 0;
    if (row == kReduceMotionSetting) return settings_.reduceMotion ? 1 : 0;
    if (row == kLoftMusicVolumeSetting) return std::clamp((settings_.loftMusicVolume + 12) / 25, 0, 4);
    if (row == kVoiceVolumeSetting) return std::clamp((settings_.voiceVolume + 12) / 25, 0, 4);
    if (row == kAutoReconnectSetting) return settings_.sessionPrefs.general[app::Reconnect];
    if (row == kAccountCenterSetting) return 0;
    if (row == kSwitchRendererSetting) return settings_.switchDeko3d ? 1 : 0;
    if (row == 24) return settings_.syncTrophies ? 1 : 0;
    if (row == 26) {
        if (settings_.fpsLimit == 30) return 1;
        if (settings_.fpsLimit == 60) return 2;
        if (settings_.fpsLimit == 120) return 3;
        return 0;
    }
    if (row == 10) {
        if (settings_.maxBitrateMbps <= 0 || settings_.maxBitrateMbps >= 100)
            return kBitrateAutoIndex;
        return std::clamp(settings_.maxBitrateMbps, kBitrateMinMbps, kBitrateMaxMbps) - kBitrateMinMbps;
    }
    if (row == 11) {
        for (size_t i = 0; i < std::size(kVolumes); ++i)
            if (kVolumes[i] == settings_.gameVolume) return static_cast<int>(i);
        return 3;  // 100 %
    }
    if (row == 8 || row == 27) {
        const auto& country = row == 27 ? settings_.storeCountry : settings_.loginCountry;
        for (size_t i = 0; i < std::size(kLoginCountries); ++i)
            if (country == kLoginCountries[i]) return static_cast<int>(i) + 1;
        return 0;
    }
    for (size_t i = 0; i < regions_.size(); ++i)
        if (regions_[i] == settings_.region) return static_cast<int>(i) + 1;
    return 0;
}

void AppUi::clampSettingsDropdown(int optionCount) {
    if (optionCount == 0) {
        dropdownOpen_ = false;
        return;
    }
    const int visible = std::min(optionCount, kSettingsDropdownVisible);
    if (dropdownIndex_ < 0 || dropdownIndex_ >= optionCount) {
        dropdownIndex_ = std::clamp(settingSelected(settingsRow_), 0, optionCount - 1);
    }
    const int firstVisible = std::max(0, dropdownIndex_ - visible + 1);
    const int lastVisible = std::min(dropdownIndex_, optionCount - visible);
    dropdownTop_ = std::clamp(dropdownTop_, firstVisible, lastVisible);
}

void AppUi::applySetting(int row, int index) {
    // Caller holds mutex_.
    if (row == 0) {
        settings_.language = index;
        setLanguage(static_cast<Language>(index));  // the UI switches right away
    } else if (row == 1) {
        settings_.resolution = kResolutionOrder[index];
    } else if (row == 3 || row == 12 || row == 14 || row == 17 || row == 18 || row == 23 || row == 25) {
        (void)index;  // the tester sets each stick's, the keys' and buttons' screens theirs
    } else if (row == 24) {
        if (index == 1 && !settings_.syncTrophies) {
            trophyDisclaimerOpen_ = true;
            trophyDisclaimerFocus_ = 0;
        } else if (index == 0) {
            settings_.syncTrophies = false;
        }
    } else if (row == 4) {
        settings_.triggerStrength = index;
    } else if (row == 5) {
        settings_.circleConfirms = index == 1;
        circleConfirms_ = settings_.circleConfirms;  // in force at once: the next press already uses it
    } else if (row == 6) {
        settings_.lightBarMode = index;
    } else if (row == 7) {
    } else if (row == 9) {
        settings_.highRefresh = index == 1;
    } else if (row == 13) {
        // In force at once (handle() sends the settings): the window follows.
        if (settings_.fullscreen != (index == 1)) displayModeChanged_ = true;
        settings_.fullscreen = index == 1;
    } else if (row == 15) {
        if (index <= 4) {
            settings_.gyroMode = index;
            gyroMode_ = index;
        } else if (index == 5) {
            s_gyroCalModalOpen = true;
            s_gyroCalibrator.start(240);
            s_gyroCalDoneTime = 0;
            tester_ = Tester::GyroCal;
        } else if (index == 6) {
            static constexpr int kScales[] = {20, 50, 80, 100, 120, 150, 180, 200};
            int cur = s_gyroYawScale;
            int next = 100;
            for (size_t k = 0; k < std::size(kScales); ++k) {
                if (cur <= kScales[k]) {
                    next = kScales[(k + 1) % std::size(kScales)];
                    break;
                }
            }
            s_gyroYawScale = next;
            settings_.gyroYawScale = s_gyroYawScale;
            input::setGyroCalibration(s_gyroBias, s_gyroYawScale / 100.0f, s_gyroPitchScale / 100.0f);
        } else if (index == 7) {
            static constexpr int kScales[] = {20, 40, 60, 80, 100, 120, 150, 200};
            int cur = s_gyroPitchScale;
            int next = 80;
            for (size_t k = 0; k < std::size(kScales); ++k) {
                if (cur <= kScales[k]) {
                    next = kScales[(k + 1) % std::size(kScales)];
                    break;
                }
            }
            s_gyroPitchScale = next;
            settings_.gyroPitchScale = s_gyroPitchScale;
            input::setGyroCalibration(s_gyroBias, s_gyroYawScale / 100.0f, s_gyroPitchScale / 100.0f);
        }
    } else if (row == 10) {
        if (index < 0 || index >= kBitrateAutoIndex) {
            settings_.maxBitrateMbps = 0;
        } else {
            settings_.maxBitrateMbps = kBitrateMinMbps + index;
        }
    } else if (row == 26) {
        static constexpr int kFpsLimits[] = {0, 30, 60, 120};
        settings_.fpsLimit = kFpsLimits[std::clamp(index, 0, 3)];
    } else if (row == 11) {
        settings_.gameVolume = kVolumes[index];
    } else if (row == 16) {
        settings_.queueReadyAlert = (index == 1);
    } else if (row == 20) {
        settings_.videoDecoder = index;
    } else if (row == kSwitchRendererSetting) {
        settings_.switchDeko3d = (index == 1);
    } else if (row == 22) {
        settings_.automaticReports = (index == 1);
    } else if (row == 21) {
        settings_.audioHaptics = std::clamp(index, 0, 3);
    } else if (row == 30) {
        settings_.frameInterpolation = index == 1;
    } else if (row == kVibrationSetting) {
        settings_.vibrationEnabled = (index == 1);
    } else if (row == kReduceMotionSetting) {
        settings_.reduceMotion = (index == 1);
        ui::setReduceMotion(settings_.reduceMotion);
    } else if (row == kLoftMusicVolumeSetting) {
        settings_.loftMusicVolume = std::clamp(index, 0, 4) * 25;
    } else if (row == kVoiceVolumeSetting) {
        settings_.voiceVolume = std::clamp(index, 0, 4) * 25;
    } else if (row == 29) {
        setLoftEnabledLocked(index == 1);
    } else if (row == kAutoReconnectSetting) {
        settings_.sessionPrefs.general[app::Reconnect] = index;
    } else if (row == 27) {
        settings_.storeCountry = index == 0 ? std::string() : kLoginCountries[index - 1];
    } else if (row == 28) {
        settings_.uiScale = std::clamp(index, 0, 2);
        fonts_.setScale(app::uiScaleFactor(settings_.uiScale));
        settingsScrollY_ = std::clamp(settingsScrollY_, 0.0f, settingsMaxScroll(caps_, settings_.uiScale, xboxConnectedForUiLocked()));
    } else if (row == 8) {
        settings_.loginCountry = index == 0 ? std::string() : kLoginCountries[index - 1];
    } else {
        settings_.region = index == 0 ? std::string() : regions_[static_cast<size_t>(index - 1)];
    }
    dirty_ = true;
}

bool AppUi::changeSetting(int delta) {
    // Caller holds mutex_. Left / right: the previous / next choice.
    // Returns true only when the selected value actually changed.
    int n = static_cast<int>(settingOptions(settingsRow_).size());
    if (n <= 0) return false;
    if (settingsRow_ == 15) {
        int cur = std::clamp(settings_.gyroMode, 0, 4);
        int next = (cur + delta + 5) % 5;
        if (next == cur) return false;
        applySetting(15, next);
        return true;
    }
    if (settingsRow_ == 10) {
        // Bitrate slider: clamp between 0 (5 Mbps) and kBitrateAutoIndex (Auto after 75 Mbps)
        int cur = settingSelected(10);
        int next = std::clamp(cur + delta, 0, kBitrateAutoIndex);
        if (next == cur) return false;
        applySetting(10, next);
        return true;
    }
    int cur = settingSelected(settingsRow_);
    int next = (cur + delta + n) % n;
    if (next == cur) return false;
    applySetting(settingsRow_, next);
    return true;
}

bool AppUi::selectGameSettingsRow(int rowId) {
    const auto rows = visibleGameSettingsRows(caps_, activeGameHasCustom_, activeGameMouseSupported_);
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i].row == rowId) {
            gameSettingsRow_ = static_cast<int>(i);
            dirty_ = true;
            return true;
        }
    return false;
}

void AppUi::handleGameSettings(const NavInput& in, UiEvent& ev) {
    if (tester_ != Tester::None) {
        handleTester(in);
        if (tester_ == Tester::None) {
            std::string key = app::gameProfileKey(detail_.productId, detail_.titleId);
            if (activeGameHasCustom_) perGameSettings_[key] = activeGameProfile_;
            else perGameSettings_.erase(key);
            ev.action = Action::GameSettingsChanged;
            ev.game = detail_;
            ev.hasGameProfile = activeGameHasCustom_;
            ev.gameProfile = activeGameProfile_;
        }
        return;
    }
    // The rows on screen (gameSettingsRow_ is a position among them).
    const auto rows = visibleGameSettingsRows(caps_, activeGameHasCustom_, activeGameMouseSupported_);
    const int rowCount = static_cast<int>(rows.size());
    if (in.up) {
        gameSettingsRow_ = (gameSettingsRow_ + rowCount - 1) % rowCount;
        dirty_ = true;
    }
    if (in.down) {
        gameSettingsRow_ = (gameSettingsRow_ + 1) % rowCount;
        dirty_ = true;
    }
    const int rowId = rows[static_cast<size_t>(std::clamp(gameSettingsRow_, 0, rowCount - 1))].row;
    if (in.left || in.right) {
        int dir = in.right ? 1 : -1;
        switch (rowId) {
        case 0:
            activeGameHasCustom_ = !activeGameHasCustom_;
            dirty_ = true;
            break;
        case 1: { // Upscaler (0 FSR, 2 FSR+clean, 1 AI, 3 AI+clean)
            static constexpr int kOrder[4] = {0, 2, 1, 3};
            int pos = 0;
            for (int i = 0; i < 4; ++i) if (kOrder[i] == activeGameProfile_.upscaler) pos = i;
            activeGameProfile_.upscaler = kOrder[(pos + 4 + dir) % 4];
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        }
        case 2: // Sharpness (0..3)
            activeGameProfile_.sharpness = std::clamp(activeGameProfile_.sharpness + dir, 0, 3);
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 3: // Deband (0..3)
            activeGameProfile_.deband = std::clamp(activeGameProfile_.deband + dir, 0, 3);
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 4: { // Resolution (1=720p, 0=1080p, 4=1080p-hq, 2=Best)
            int pos = 0;
            const int curRes = activeGameProfile_.resolution == 3 ? 0 : activeGameProfile_.resolution;
            for (int i = 0; i < 4; ++i) if (kResolutionOrder[i] == curRes) pos = i;
            activeGameProfile_.resolution = kResolutionOrder[(pos + 4 + dir) % 4];
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        }
        case 5: // Deadzone (0..30)
            activeGameProfile_.deadzoneLeft = std::clamp(activeGameProfile_.deadzoneLeft + dir * 5, 0, 30);
            activeGameProfile_.deadzoneRight = activeGameProfile_.deadzoneLeft;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 6: // Triggers (0..4)
            activeGameProfile_.triggerStrength = std::clamp(activeGameProfile_.triggerStrength + dir, 0, 4);
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 16: // Audio-to-Haptics (0..3)
            activeGameProfile_.audioHaptics = std::clamp(activeGameProfile_.audioHaptics + dir, 0, 3);
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 7: // Confirm button
            activeGameProfile_.circleConfirms = !activeGameProfile_.circleConfirms;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 8: // 120 Hz output (VRR)
            activeGameProfile_.highRefresh = !activeGameProfile_.highRefresh;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 12: // Gyro (0 off, 1 always aim, 2 while aiming L2, 3 steering, 4 steering R2)
            activeGameProfile_.gyroMode = (activeGameProfile_.gyroMode + 5 + dir) % 5;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 13: // Touchpad as mouse (in games with mouse support)
            activeGameProfile_.touchpadMouse = !activeGameProfile_.touchpadMouse;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 14: { // Game Language
            static const std::pair<const char*, const char*> kLocales[] = {
                {"", ""}, {"en-US", "English (US)"}, {"pt-BR", "Português (Brasil)"},
                {"es-ES", "Español"}, {"fr-FR", "Français"}, {"de-DE", "Deutsch"},
                {"it-IT", "Italiano"}, {"ja-JP", "日本語"}
            };
            int pos = 0;
            for (int k = 0; k < 8; ++k) if (kLocales[k].first == activeGameProfile_.locale) pos = k;
            activeGameProfile_.locale = kLocales[(pos + 8 + dir) % 8].first;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        }
        case 15: // Video decoder (0 Hardware, 1 Software)
            activeGameProfile_.videoDecoder = (activeGameProfile_.videoDecoder == 0 ? 1 : 0);
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 18: // Per-game Trophy Synchronization
            activeGameProfile_.syncTrophies = !activeGameProfile_.syncTrophies;
            activeGameProfile_.syncTrophiesChosen = true;  // the player's own choice for this game
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        default: break;
        }
    }
    if (in.accept) {
        switch (rowId) {
        case 0:
            activeGameHasCustom_ = !activeGameHasCustom_;
            dirty_ = true;
            break;
        case 1: {
            static constexpr int kOrder[4] = {0, 2, 1, 3};
            int pos = 0;
            for (int i = 0; i < 4; ++i) if (kOrder[i] == activeGameProfile_.upscaler) pos = i;
            activeGameProfile_.upscaler = kOrder[(pos + 1) % 4];
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        }
        case 2:
            activeGameProfile_.sharpness = (activeGameProfile_.sharpness + 1) % 4;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 3:
            activeGameProfile_.deband = (activeGameProfile_.deband + 1) % 4;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 4: {
            int pos = 0;
            const int curRes = activeGameProfile_.resolution == 3 ? 0 : activeGameProfile_.resolution;
            for (int i = 0; i < 4; ++i) if (kResolutionOrder[i] == curRes) pos = i;
            activeGameProfile_.resolution = kResolutionOrder[(pos + 1) % 4];
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        }
        case 5: { // Open stick tester
            tester_ = Tester::Sticks;
            testerBackup_ = settings_;
            settings_.deadzone[0] = activeGameProfile_.deadzoneLeft;
            settings_.deadzone[1] = activeGameProfile_.deadzoneRight;
            testerStick_ = 0;
            dirty_ = true;
            break;
        }
        case 6: { // Open trigger tester
            tester_ = Tester::Triggers;
            testerBackup_ = settings_;
            settings_.triggerStrength = activeGameProfile_.triggerStrength;
            settings_.triggerHz = activeGameProfile_.triggerHz;
            settings_.triggerResistance = activeGameProfile_.triggerResistance;
            settings_.triggerPulses = activeGameProfile_.triggerPulses;
            settings_.triggerProfile = activeGameProfile_.triggerProfile;
            testerRow_ = 0;
            dirty_ = true;
            break;
        }
        case 16:
            activeGameProfile_.audioHaptics = (activeGameProfile_.audioHaptics + 1) % 4;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 7:
            activeGameProfile_.circleConfirms = !activeGameProfile_.circleConfirms;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 8:
            activeGameProfile_.highRefresh = !activeGameProfile_.highRefresh;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 12:  // Gyro aiming's own dialog, on this game's values (left / right pick the mode)
            openTester(Tester::Gyro);
            dirty_ = true;
            break;
        case 13:
            activeGameProfile_.touchpadMouse = !activeGameProfile_.touchpadMouse;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 14: {
            static const std::pair<const char*, const char*> kLocales[] = {
                {"", ""}, {"en-US", "English (US)"}, {"pt-BR", "Português (Brasil)"},
                {"es-ES", "Español"}, {"fr-FR", "Français"}, {"de-DE", "Deutsch"},
                {"it-IT", "Italiano"}, {"ja-JP", "日本語"}
            };
            int pos = 0;
            for (int k = 0; k < 8; ++k) if (kLocales[k].first == activeGameProfile_.locale) pos = k;
            activeGameProfile_.locale = kLocales[(pos + 1) % 8].first;
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        }
        case 15:
            activeGameProfile_.videoDecoder = (activeGameProfile_.videoDecoder == 0 ? 1 : 0);
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 18:
            activeGameProfile_.syncTrophies = !activeGameProfile_.syncTrophies;
            activeGameProfile_.syncTrophiesChosen = true;  // the player's own choice for this game
            activeGameHasCustom_ = true;
            dirty_ = true;
            break;
        case 9: // Keyboard keys: their own screen, on this game's
            openTester(Tester::Keys);
            settings_.keyMap = activeGameProfile_.keyMap;
            break;
        case 11: // Controller buttons: their own screen, on this game's
            openPadTester();
            break;
        case 17: // Touchpad shortcuts: their own screen, on this game's
            openTouchpadTester();
            break;
        case 10: // Reset to default
            activeGameHasCustom_ = false;
            activeGameProfile_.locale.clear();
            activeGameProfile_.syncTrophies = settings_.syncTrophies;
            activeGameProfile_.syncTrophiesChosen = false;
            activeGameProfile_.keyMap = settings_.keyMap;
            activeGameProfile_.padMap = settings_.padMap;
            activeGameProfile_.touchpadShortcuts = settings_.touchpadShortcuts;
            activeGameProfile_.sharpness = settings_.sharpness;
            activeGameProfile_.deband = settings_.deband;
            activeGameProfile_.upscaler = settings_.upscaler;
            activeGameProfile_.videoDecoder = settings_.videoDecoder;
            activeGameProfile_.resolution = settings_.resolution;
            activeGameProfile_.deadzoneLeft = settings_.deadzone[0];
            activeGameProfile_.deadzoneRight = settings_.deadzone[1];
            activeGameProfile_.triggerStrength = settings_.triggerStrength;
            activeGameProfile_.triggerHz = settings_.triggerHz;
            activeGameProfile_.triggerResistance = settings_.triggerResistance;
            activeGameProfile_.triggerPulses = settings_.triggerPulses;
            activeGameProfile_.triggerProfile = settings_.triggerProfile;
            activeGameProfile_.audioHaptics = settings_.audioHaptics;
            activeGameProfile_.circleConfirms = settings_.circleConfirms;
            activeGameProfile_.highRefresh = settings_.highRefresh;
            activeGameProfile_.gyroMode = gyroMode_;
            activeGameProfile_.gyroLevel = gyroLevel_;
            activeGameProfile_.gyroYawScale = s_gyroYawScale;
            activeGameProfile_.gyroPitchScale = s_gyroPitchScale;
            activeGameProfile_.gyroBias[0] = s_gyroBias[0];
            activeGameProfile_.gyroBias[1] = s_gyroBias[1];
            activeGameProfile_.gyroBias[2] = s_gyroBias[2];
            activeGameProfile_.touchpadMouse = settings_.touchpadMouse;
            gameSettingsRow_ = 0;
            dirty_ = true;
            break;
        default: break;
        }
    }
    if (in.square && rowId == 12) {
        s_gyroCalModalOpen = true;
        s_gyroCalibrator.start(240);
        s_gyroCalDoneTime = 0;
        tester_ = Tester::GyroCal;
        dirty_ = true;
    }
    if (in.triangle && rowId == 12) {
        if (activeGameProfile_.gyroYawScale == 100 && activeGameProfile_.gyroPitchScale == 80) {
            activeGameProfile_.gyroYawScale = 140;
            activeGameProfile_.gyroPitchScale = 110;
        } else if (activeGameProfile_.gyroYawScale == 140) {
            activeGameProfile_.gyroYawScale = 180;
            activeGameProfile_.gyroPitchScale = 140;
        } else if (activeGameProfile_.gyroYawScale == 180) {
            activeGameProfile_.gyroYawScale = 60;
            activeGameProfile_.gyroPitchScale = 50;
        } else {
            activeGameProfile_.gyroYawScale = 100;
            activeGameProfile_.gyroPitchScale = 80;
        }
        activeGameHasCustom_ = true;
        input::setGyroCalibration(activeGameProfile_.gyroBias, activeGameProfile_.gyroYawScale / 100.0f, activeGameProfile_.gyroPitchScale / 100.0f);
        dirty_ = true;
    }
    if ((in.left || in.right || in.accept || in.square || in.triangle) && tester_ == Tester::None) {
        std::string key = app::gameProfileKey(detail_.productId, detail_.titleId);
        if (activeGameHasCustom_) {
            perGameSettings_[key] = activeGameProfile_;
        } else {
            perGameSettings_.erase(key);
        }
        ev.action = Action::GameSettingsChanged;
        ev.game = detail_;
        ev.hasGameProfile = activeGameHasCustom_;
        ev.gameProfile = activeGameProfile_;
    }
    if (in.back || in.options) {
        gameSettingsOpen_ = false;
        std::string key = app::gameProfileKey(detail_.productId, detail_.titleId);
        if (activeGameHasCustom_) {
            perGameSettings_[key] = activeGameProfile_;
        } else {
            perGameSettings_.erase(key);
        }
        ev.action = Action::GameSettingsChanged;
        ev.game = detail_;
        ev.hasGameProfile = activeGameHasCustom_;
        ev.gameProfile = activeGameProfile_;
        dirty_ = true;
    }
}

void AppUi::drawSettings(Canvas& c) {
    drawBackground(c);
    drawTopBar(c);

    // Back button next to Settings title for touch navigation (single-screen Android touchscreen only)
    const int margin = compact43_ ? 264 : kMargin;
    const bool hasTouch = platform::hasTouchscreen() && !compact43_;
    if (hasTouch) {
        Rect backBtn{margin, 94, 52, 52};
        c.fillRect(backBtn, rgba(255, 255, 255, 22), 16);
        c.strokeRect(backBtn, rgba(255, 255, 255, 50), 1, 16);
        float bx = backBtn.x + backBtn.w / 2.0f, by = backBtn.y + backBtn.h / 2.0f;
        c.line(bx + 4.0f, by - 9.0f, bx - 4.0f, by, 3.0f, kWhite);
        c.line(bx - 4.0f, by, bx + 4.0f, by + 9.0f, 3.0f, kWhite);
    }

    fonts_.bold.draw(c, tr(Str::Settings), hasTouch ? (margin + 72) : margin, 116, 46, kWhite);
    if (loading_ || trophySyncing_) {
        drawLoadingBar(c, (compact43_ ? 1656 : (kW - kMargin)) - 480, 100, 480, lastRender_);
    }
    const char* labels[kSettingRows] = {tr(Str::Language),      tr(Str::Resolution),    tr(Str::Region),
                                        tr(Str::Deadzone),      tr(Str::TriggerRumble), tr(Str::ConfirmButton),
                                        tr(Str::LightBar),      tr(Str::Updates),       tr(Str::LoginCountry),
                                        tr(Str::HighRefresh),   tr(Str::BitrateCap),    tr(Str::GameVolume),
                                        tr(Str::KeyboardKeys),  tr(Str::DisplayMode),   tr(Str::ControllerButtons),
                                        tr(Str::Gyro),          tr(Str::QueueReadyNotification),
                                        tr(Str::CheckSignIn),   tr(Str::NetworkTest),   tr(Str::SupportProject),
                                        tr(Str::VideoDecoder),  tr(Str::AudioHaptics),  tr(Str::AutomaticReports),
                                        tr(Str::ResetSettings), tr(Str::SyncTrophies),  tr(Str::RemoveTrophies),
                                        tr(Str::FpsLimit),      tr(Str::StoreCountry),  tr(Str::UiScale), "PSBox Loft",
                                        tr(Str::SmoothMotion)};
    const int kRowW = compact43_ ? 1392 : kSettingsRowW;
    constexpr int kRowPx = kSettingsRowPx;
    const int kRowH = settingsRowH(settings_.uiScale);
    const int kGap = settingsGap(settings_.uiScale);
    const int kGroupGap = settingsGroupGap(settings_.uiScale);
    constexpr int kListTop = kSettingsListTop, kClipTop = kSettingsClipTop;
    const int clipBottom = settingsClipBottom(settings_.uiScale);
    Rect rows[kLastSettingRow + 1];  // by row id
    int y = kListTop - static_cast<int>(std::lround(settingsScrollY_));
    c.setClip({margin - 8, kClipTop, kRowW + 16, clipBottom - kClipTop});
    for (const auto& [i, groupStart] : visibleSettingsRows(caps_, xboxConnectedForUiLocked())) {  // what caps_ rules out is hidden
        if (groupStart) y += kGroupGap;
        Rect r{margin, y, kRowW, kRowH};
        rows[i] = r;
        bool focused = i == settingsRow_;
        int ty = fonts_.semibold.centeredY(r.y, r.h, kRowPx);

        if (i == 23) {
            // Restore factory defaults button: red background
            Color redBg = focused ? rgba(220, 38, 38, 255) : rgba(185, 28, 28, 220);
            c.fillRect(r, redBg, 12);
            if (focused && !dropdownOpen_) c.strokeRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, kWhite, 3, 16);

            // Progress fill animation when holding Cross/accept
            if (focused && resetSettingsHoldStart_ > 0) {
                uint64_t elapsed = (lastRender_ > resetSettingsHoldStart_) ? (lastRender_ - resetSettingsHoldStart_) : 0;
                float progress = std::min(1.0f, static_cast<float>(elapsed) / 5000.0f);
                int fillW = static_cast<int>(r.w * progress);
                if (fillW > 0) {
                    c.fillRect({r.x, r.y, fillW, r.h}, rgba(255, 255, 255, 70), 12);
                }
            }
            std::string resetLbl = fonts_.bold.fit(labels[i], kRowPx, r.w - 48);
            int textW = fonts_.bold.measure(resetLbl, kRowPx);
            int textX = r.x + (r.w - textW) / 2;
            fonts_.bold.draw(c, resetLbl, textX, ty, kRowPx, kWhite);
        } else {
            c.fillRect(r, focused ? rgba(255, 255, 255, 36) : rgba(255, 255, 255, 14), 12);
            if (focused && !dropdownOpen_) c.strokeRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, kWhite, 3, 16);
            const char* rowLabel = (i == kAccountCenterSetting) ? tr(Str::AccountCenter)
                                 : (i == kAutoReconnectSetting) ? tr(Str::AutoReconnect)
                                 : (i == kSwitchRendererSetting) ? tr(Str::SwitchRenderer)
                                 : (i == kVibrationSetting) ? tr(Str::Vibration)
                                 : (i == kReduceMotionSetting) ? tr(Str::ReduceMotion)
                                 : (i == kLoftMusicVolumeSetting) ? tr(Str::LoftMusicVolume)
                                 : (i == kVoiceVolumeSetting) ? tr(Str::VoiceVolume)
                                                                 : labels[i];
            int labelEnd = fonts_.semibold.drawTruncated(c, rowLabel, r.x + 32, ty, kRowPx, r.w / 2 + 100, kWhite);
            float cx = static_cast<float>(r.x + r.w - 40), cy = static_cast<float>(r.y + r.h / 2);
            const bool isSubmenuRow = (i == 3 || i == 4 || i == 12 || i == 14 || i == 15 || i == kAccountCenterSetting);
            if (isSubmenuRow) {
                const bool showPrompt = focused && (g_keyboardHints || input::hasGamepad());
                const int pillW = showPrompt ? 42 : 24;
                const int pillH = 22;
                const int pillX = r.x + r.w - 16 - pillW;
                const int pillY = r.y + (r.h - pillH) / 2;
                c.fillRect({pillX, pillY, pillW, pillH},
                           focused ? rgba(24, 28, 32) : rgba(255, 255, 255, 22), 6);
                c.strokeRect({pillX, pillY, pillW, pillH},
                             focused ? rgba(22, 163, 74) : rgba(255, 255, 255, 55), 1, 6);
                if (showPrompt) {
                    if (g_keyboardHints) {
                        fonts_.bold.draw(c, "OK", pillX + 4, fonts_.bold.centeredY(pillY, pillH, 10), 10, rgba(74, 222, 128));
                    } else {
                        drawFaceButton(c, fonts_.bold, circleConfirms_ ? kIconCircle : kIconCross,
                                       static_cast<float>(pillX + 12), static_cast<float>(pillY + pillH / 2), 7.5f);
                    }
                }
                const float acx = static_cast<float>(pillX + pillW - 11);
                const float acy = static_cast<float>(pillY + pillH / 2);
                const Color arrowCol = focused ? rgba(74, 222, 128) : rgba(215, 215, 215);
                c.line(acx - 2.0f, acy - 4.0f, acx + 2.5f, acy, 2.0f, arrowCol);
                c.line(acx + 2.5f, acy, acx - 2.0f, acy + 4.0f, 2.0f, arrowCol);
            } else if (i != 7 && i != 10 && i != 17 && i != 18 && i != 19 && i != 25) {
                c.line(cx - 8, cy - 3, cx, cy + 4, 2.5f, focused ? kWhite : kGray);
                c.line(cx, cy + 4, cx + 8, cy - 3, 2.5f, focused ? kWhite : kGray);
            }
            int vx = r.x + r.w - 68;
            int maxValW = std::max(80, vx - labelEnd - 24);

            if (i == 10) {
                // Inline progress-bar slider: 5..75 Mbps (1 Mbps step) + Auto at the far right
                const int sel = settingSelected(10);
                const bool isAuto = (sel >= kBitrateAutoIndex);
                const float frac = static_cast<float>(std::clamp(sel, 0, kBitrateAutoIndex)) /
                                   static_cast<float>(kBitrateAutoIndex);
                const int valRight = r.x + r.w - 28;
                const int valAreaW = fonts_.scaleMetric(165);
                const int barRight = valRight - valAreaW - 24;
                const int barW = std::clamp(barRight - (labelEnd + 44), 120, 360);
                const int barLeft = barRight - barW;
                const int barH = 12;
                const int barY = r.y + (r.h - barH) / 2;

                c.fillRect({barLeft, barY, barW, barH}, rgba(255, 255, 255, 34), 6);
                c.strokeRect({barLeft, barY, barW, barH}, rgba(255, 255, 255, focused ? 85 : 45), 1, 6);

                const Color fillColor = isAuto
                    ? (focused ? rgba(59, 130, 246) : rgba(59, 130, 246, 195))
                    : (focused ? rgba(34, 197, 94) : rgba(34, 197, 94, 195));
                const int fillW = isAuto
                    ? barW
                    : std::clamp(static_cast<int>(std::lround(barW * frac)), barH, barW);
                if (fillW > 0) {
                    c.fillRect({barLeft, barY, fillW, barH}, fillColor, 6);
                }

                const float thumbX = std::clamp(
                    static_cast<float>(barLeft) + frac * static_cast<float>(barW),
                    static_cast<float>(barLeft + 6),
                    static_cast<float>(barRight - 6));
                const float thumbR = focused ? 10.0f : 8.0f;
                c.fillCircle(thumbX, cy, thumbR, focused ? kWhite : rgba(220, 220, 220));
                if (focused) {
                    c.strokeArc(thumbX, cy, thumbR, 2.0f, 0.0f, 6.2832f, fillColor);
                    const Color leftCol = sel > 0 ? kWhite : rgba(255, 255, 255, 55);
                    const Color rightCol = sel < kBitrateAutoIndex ? kWhite : rgba(255, 255, 255, 55);
                    const float lx = static_cast<float>(barLeft - 14);
                    const float rx = static_cast<float>(barRight + 14);
                    c.line(lx + 4.0f, cy - 6.0f, lx - 2.0f, cy, 2.2f, leftCol);
                    c.line(lx - 2.0f, cy, lx + 4.0f, cy + 6.0f, 2.2f, leftCol);
                    c.line(rx - 4.0f, cy - 6.0f, rx + 2.0f, cy, 2.2f, rightCol);
                    c.line(rx + 2.0f, cy, rx - 4.0f, cy + 6.0f, 2.2f, rightCol);
                }

                std::string value = StreamMenu::formatBitrateLabel(settings_.maxBitrateMbps);
                if (fonts_.semibold.measure(value, kRowPx) > valAreaW) {
                    value = fonts_.semibold.fit(value, kRowPx, valAreaW);
                }
                const int vw = fonts_.semibold.measure(value, kRowPx);
                const Color valCol = isAuto
                    ? (focused ? rgba(147, 197, 253) : rgba(147, 197, 253, 195))
                    : (focused ? kWhite : kGray);
                fonts_.semibold.draw(c, value, valRight - vw, fonts_.semibold.centeredY(r.y, r.h, kRowPx), kRowPx, valCol);
            } else if (i == 7) {
                // Updates: the state; Cross updates when there is a newer version.
                std::string value = updateChecking_ ? tr(Str::UpdateChecking)
                                    : !updateAvailable_.empty()
                                        ? trf(caps_.selfUpdate ? Str::UpdateReady : Str::UpdateReadyPc, updateAvailable_)
                                        : trf(Str::UpToDate, "v" + updateCurrent_);
                if (fonts_.regular.measure(value, kRowPx) > maxValW) value = fonts_.regular.fit(value, kRowPx, maxValW);
                Color color = !updateAvailable_.empty() && !updateChecking_ ? rgba(120, 220, 120) : focused ? kWhite : kGray;
                int w = fonts_.regular.measure(value, kRowPx);
                fonts_.regular.draw(c, value, vx - w, fonts_.regular.centeredY(r.y, r.h, kRowPx), kRowPx, color);
            } else if (i == 17 || i == 18 || i == 19 || i == 25) {
                // Action items (Check sign-in, Network test, Support, Remove Trophies)
                std::string label = (i == 17) ? tr(Str::RunCheck) : (i == 18) ? tr(Str::RunTest) : (i == 25) ? tr(Str::RemoveTrophiesConfirm) : tr(Str::SupportKoFi);
                if (fonts_.regular.measure(label, kRowPx) > maxValW) label = fonts_.regular.fit(label, kRowPx, maxValW);
                int w = fonts_.regular.measure(label, kRowPx);
                fonts_.regular.draw(c, label, vx - w, fonts_.regular.centeredY(r.y, r.h, kRowPx), kRowPx,
                                    focused ? kWhite : kGray);
            } else if (i == 5) {
                // The confirm button, as the button itself.
                drawFaceButton(c, fonts_.bold, settings_.circleConfirms ? kIconCircle : kIconCross, vx - 16.0f, cy, 16);
            } else if (i == 24 && (trophySyncing_)) {
                std::string value = tr(Str::SyncingTrophies);
                if (trophySyncTotal_ > 0) {
                    value += " " + std::to_string(trophySyncDone_) + "/" + std::to_string(trophySyncTotal_);
                }
                if (fonts_.regular.measure(value, kRowPx) > maxValW - 28) value = fonts_.regular.fit(value, kRowPx, maxValW - 28);
                int w = fonts_.regular.measure(value, kRowPx);
                fonts_.regular.draw(c, value, vx - w, fonts_.regular.centeredY(r.y, r.h, kRowPx), kRowPx, rgba(120, 220, 120));
                drawSpinner(c, vx - w - 20.0f, cy, 8, lastRender_);
                animating_ = true;
            } else {
                auto options = settingOptions(i);
                int sel = settingSelected(i);
                std::string value = sel < static_cast<int>(options.size()) ? options[static_cast<size_t>(sel)] : "";
                int valueRight = isSubmenuRow ? (r.x + r.w - (focused ? 68 : 50)) : vx;
                int maxValW2 = std::max(80, valueRight - labelEnd - 24);
                int valBudget = (i == 6 && settings_.lightBarMode == 1) ? (maxValW2 - 36) : maxValW2;
                if (fonts_.regular.measure(value, kRowPx) > valBudget) value = fonts_.regular.fit(value, kRowPx, valBudget);
                int w = fonts_.regular.measure(value, kRowPx);
                fonts_.regular.draw(c, value, valueRight - w, fonts_.regular.centeredY(r.y, r.h, kRowPx), kRowPx, focused ? kWhite : kGray);
                if (i == 6 && settings_.lightBarMode == 1) {  // the colour chosen
                    c.fillCircle(vx - w - 26.0f, cy, 11, settings_.lightBarColour);
                    c.strokeArc(vx - w - 26.0f, cy, 11, 2, 0, 6.2832f, rgba(255, 255, 255, 120));
                }
            }
        }
        y += kRowH + kGap;
    }
    c.resetClip();
    static constexpr Str kSettingDescs[kSettingRows] = {
        Str::SettingDescLanguage,
        Str::SettingDescResolution,
        Str::SettingDescRegion,
        Str::SettingDescDeadzone,
        Str::SettingDescTriggerRumble,
        Str::SettingDescConfirmButton,
        Str::SettingDescLightBar,
        Str::SettingDescUpdates,
        Str::SettingDescLoginCountry,
        Str::SettingDescHighRefresh,
        Str::SettingDescBitrateCap,
        Str::SettingDescGameVolume,
        Str::SettingDescKeyboardKeys,
        Str::SettingDescDisplayMode,
        Str::SettingDescControllerButtons,
        Str::SettingDescGyro,
        Str::SettingDescQueueReady,
        Str::SettingDescCheckSignIn,
        Str::SettingDescNetworkTest,
        Str::SettingDescSupportProject,
        Str::SettingDescVideoDecoder,
        Str::SettingDescAudioHaptics,
        Str::SettingDescAutomaticReports,
        Str::SettingDescResetSettings,
        Str::SettingDescSyncTrophies,
        Str::SettingDescRemoveTrophies,
        Str::SettingDescFpsLimit,
        Str::SettingDescStoreCountry,
        Str::SettingDescUiScale,
        Str::LoftSettingDescription,
        Str::SettingDescSmoothMotion,
    };
    if (settingsRow_ >= 0 && settingsRow_ <= kLastSettingRow) {
        const char* desc = settingsRow_ < kSettingRows ? tr(kSettingDescs[settingsRow_])
            : (settingsRow_ == kAccountCenterSetting ? tr(Str::SettingDescAccountCenter)
            : (settingsRow_ == kSwitchRendererSetting ? tr(Str::SettingDescSwitchRenderer)
            : (settingsRow_ == kVibrationSetting ? tr(Str::SettingDescVibration)
            : (settingsRow_ == kReduceMotionSetting ? tr(Str::SettingDescReduceMotion)
            : (settingsRow_ == kLoftMusicVolumeSetting ? tr(Str::SettingDescLoftMusicVolume)
            : (settingsRow_ == kVoiceVolumeSetting ? tr(Str::SettingDescVoiceVolume)
               : tr(Str::SettingDescAutoReconnect)))))));
        const int descMaxW = settings_.uiScale > 0 ? (kRowW - 20) : (kRowW - 40);
        auto lines = fonts_.regular.wrap(desc, 22, descMaxW, 2);
        const int hintBaseline = kH - 64;
        const int descStep = fonts_.scaleMetric(26);
        int dy = (lines.size() > 1) ? (hintBaseline - descStep) : hintBaseline;
        for (const auto& line : lines) {
            fonts_.regular.draw(c, line, margin, dy, 22, kDim);
            dy += descStep;
        }
    }

    // Web UI / Remote QR panel on the right side (x = 1310..1850; omitted on compact 4:3 dual-screen or when server is offline)
    if (tester_ == Tester::None && !pickerOpen_ && !compact43_ && !webUrl_.empty()) {
        std::string displayUrl = webUrl_;
        std::string qrUrl = app::appendWebServerToken(displayUrl);
        std::string pairCode = app::webServerPairingCode();
        Rect panel{1310, 184, 540, 724};
        c.fillRect(panel, rgba(255, 255, 255, 14), 16);
        c.strokeRect(panel, rgba(255, 255, 255, 30), 1, 16);

        int py = panel.y + 30;
        std::string webTitle = fonts_.bold.fit(tr(Str::WebControlTitle), 28, panel.w - 32);
        int titleW = fonts_.bold.measure(webTitle, 28);
        fonts_.bold.draw(c, webTitle, panel.x + (panel.w - titleW) / 2, py, 28, kWhite);
        py += fonts_.scaleMetric(40);

        auto descLines = fonts_.regular.wrap(tr(Str::WebControlDesc), 17, panel.w - 56, 5);
        const int descLineStep = fonts_.scaleMetric(22);
        for (const auto& l : descLines) {
            int lw = fonts_.regular.measure(l, 17);
            fonts_.regular.draw(c, l, panel.x + (panel.w - lw) / 2, py, 17, kGray);
            py += descLineStep;
        }

        uint8_t qrBuf[qrcodegen_BUFFER_LEN_MAX], tmpBuf[qrcodegen_BUFFER_LEN_MAX];
        int qrTarget = 260;
        int qrCardW = 300;
        if (qrcodegen_encodeText(qrUrl.c_str(), tmpBuf, qrBuf, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true)) {
            int n = qrcodegen_getSize(qrBuf);
            int mod = qrTarget / (n + 2);
            qrCardW = mod * (n + 2) + 40;
        }
        int qrRight = panel.x + (panel.w + qrCardW) / 2;

        const int codeH = pairCode.empty() ? 0 : 26;
        const int codeY = panel.y + panel.h - 14 - codeH;
        const int pillY = (codeH > 0 ? codeY - 6 : panel.y + panel.h - 18) - 42;
        Rect pill{panel.x + 36, pillY, panel.w - 72, 42};

        // Center QR vertically in available space between py and pill.y
        int availH = pill.y - py;
        int qrTop = py + std::max(0, (availH - qrCardW) / 2);
        drawQr(c, qrUrl, qrRight, qrTop, qrTarget, qrcodegen_Ecc_LOW);

        c.fillRect(pill, rgba(0, 0, 0, 70), 12);
        c.strokeRect(pill, rgba(255, 255, 255, 30), 1, 12);

        std::string urlDisp = fonts_.semibold.fit(displayUrl, 20, pill.w - 24);
        int urlW = fonts_.semibold.measure(urlDisp, 20);
        fonts_.semibold.draw(c, urlDisp, pill.x + (pill.w - urlW) / 2, fonts_.semibold.centeredY(pill.y, pill.h, 20), 20, rgba(140, 230, 160));

        if (!pairCode.empty()) {
            std::string codeLabel = fonts_.semibold.fit("PIN: " + pairCode, 16, panel.w - 48);
            int codeW = fonts_.semibold.measure(codeLabel, 16);
            fonts_.semibold.draw(c, codeLabel, panel.x + (panel.w - codeW) / 2,
                                 fonts_.semibold.centeredY(codeY, codeH, 16), 16, rgba(226, 232, 240));
        }
    }

    if (s_gyroCalModalOpen) {
        if (tester_ == Tester::None && (s_gyroCalDoneTime == 0 || lastRender_ - s_gyroCalDoneTime > 400)) {
            s_gyroCalModalOpen = false;
            s_gyroCalibrator.reset();
        } else {
            renderGyroCalibrationModal(c, fonts_,
                [this](Canvas& cv, int w, int h, const std::string& t) { return drawModal(cv, w, h, t); },
                [this](Canvas& cv, const std::vector<std::pair<int, const char*>>& h) { drawHints(cv, h); },
                settings_, activeGameProfile_, gameSettingsOpen_, activeGameHasCustom_, lastRender_, dirty_, animating_);
            return;
        }
    }

    if (trophyDisclaimerOpen_) return drawTrophyDisclaimerModal(c);
    if (removeTrophiesConfirmOpen_) return drawRemoveTrophiesConfirmModal(c);
    if (pickerOpen_) {
        drawColourPicker(c);
        return;
    }
    if (tester_ == Tester::Sticks) return drawStickTester(c);
    if (tester_ == Tester::Triggers) return drawTriggerTester(c);
    if (tester_ == Tester::Gyro) {
        if (gyroDialog_) {
            gyroDialog_->update(lastRender_);
            gyroDialog_->draw(c, fonts_, 0, 0, kW, kH);
            animating_ = true;
        }
        return;
    }
    if (tester_ == Tester::Keys) return drawKeysTester(c);
    if (tester_ == Tester::Pad) return drawPadTester(c);
    if (tester_ == Tester::Touchpad) return drawTouchpadTester(c);
    if (tester_ == Tester::SignInCheck) return drawSignInCheck(c, lastRender_);
    if (tester_ == Tester::NetworkTest) return drawNetworkTest(c, lastRender_);
    if (tester_ == Tester::Donation) return drawDonationModal(c);
    if (dropdownOpen_) {
        // The list under (or, near the bottom, over) the row, right-aligned
        // with it; scrolls past kVisible choices.
        auto options = settingOptions(settingsRow_);
        int sel = settingSelected(settingsRow_);
        constexpr int kItemH = 62, kListW = 640;
        int n = static_cast<int>(options.size());
        clampSettingsDropdown(n);
        if (!dropdownOpen_) return;
        int visible = std::min(n, kSettingsDropdownVisible);
        const Rect& row = rows[settingsRow_];
        Rect panel{row.x + row.w - kListW, row.y + row.h + 8, kListW, visible * kItemH + 16};
        if (panel.y + panel.h > kH - 100) panel.y = std::max(120, kH - 100 - panel.h);
        c.fillRect({panel.x + 6, panel.y + 10, panel.w, panel.h}, rgba(0, 0, 0, 120), 18);  // shadow
        c.fillRect(panel, rgba(38, 38, 38), 18);
        c.strokeRect(panel, rgba(255, 255, 255, 50), 2, 18);
        for (int k = 0; k < visible; ++k) {
            int i = dropdownTop_ + k;
            Rect item{panel.x + 8, panel.y + 8 + k * kItemH, panel.w - 16, kItemH};
            bool on = i == dropdownIndex_;
            if (on) c.fillRect(item, kWhite, 12);
            Color text = on ? kBg : (i == sel ? kWhite : kGray);
            if (settingsRow_ == 5)
                drawFaceButton(c, fonts_.bold, i == 1 ? kIconCircle : kIconCross, item.x + 44.0f, item.y + item.h / 2.0f, 20);
            else {
                int maxOptW = item.w - (settingsRow_ == 6 && i == 1 ? 120 : 72);
                fonts_.semibold.drawTruncated(c, options[static_cast<size_t>(i)], item.x + 24,
                                              fonts_.semibold.centeredY(item.y, item.h, 26), 26, maxOptW, text);
            }
            if (settingsRow_ == 6 && i == 1)
                c.fillCircle(item.x + item.w - 84.0f, item.y + item.h / 2.0f, 12, settings_.lightBarColour);
            if (i == sel) {  // a check mark on the current choice
                float cx = static_cast<float>(item.x + item.w - 36), cy = static_cast<float>(item.y + item.h / 2);
                c.line(cx - 10, cy, cx - 3, cy + 7, 3, on ? kBg : kGreen);
                c.line(cx - 3, cy + 7, cx + 10, cy - 7, 3, on ? kBg : kGreen);
            }
        }
        // Scroll hints: more choices above / below.
        if (dropdownTop_ > 0) {
            float cx = static_cast<float>(panel.x + panel.w / 2), cy = static_cast<float>(panel.y - 14);
            c.line(cx - 10, cy + 4, cx, cy - 4, 3, kGray);
            c.line(cx, cy - 4, cx + 10, cy + 4, 3, kGray);
        }
        if (dropdownTop_ + visible < n) {
            float cx = static_cast<float>(panel.x + panel.w / 2), cy = static_cast<float>(panel.y + panel.h + 14);
            c.line(cx - 10, cy - 4, cx, cy + 4, 3, kGray);
            c.line(cx, cy + 4, cx + 10, cy - 4, 3, kGray);
        }
        drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
    } else {
        if (settingsRow_ == 23) {
            drawHints(c, {{kIconCross, tr(Str::HoldToReset)}, {kIconTriangle, tr(Str::ReportProblem)}, {kIconCircle, tr(Str::Back)}});
        } else if (settingsRow_ == 16) {
            drawHints(c, {{kIconCross, tr(Str::Change)}, {kIconSquare, tr(Str::TestSound)}, {kIconTriangle, tr(Str::ReportProblem)}, {kIconCircle, tr(Str::Back)}});
        } else if (settingsRow_ == 24) {
            if (trophySyncing_) {
                drawHints(c, {{kIconCircle, tr(Str::Back)}});
            } else if (settings_.syncTrophies) {
                drawHints(c, {{kIconCross, tr(Str::Change)}, {kIconSquare, tr(Str::RunSyncTrophies)}, {kIconTriangle, tr(Str::ReportProblem)}, {kIconCircle, tr(Str::Back)}});
            } else {
                drawHints(c, {{kIconCross, tr(Str::Change)}, {kIconTriangle, tr(Str::ReportProblem)}, {kIconCircle, tr(Str::Back)}});
            }
        } else if (settingsRow_ == 10) {
            drawHints(c, {{kIconDpadLR, tr(Str::Adjust)}, {kIconTriangle, tr(Str::ReportProblem)}, {kIconCircle, tr(Str::Back)}});
        } else {
            drawHints(c, {{kIconCross, tr(Str::Change)}, {kIconTriangle, tr(Str::ReportProblem)}, {kIconCircle, tr(Str::Back)}});
        }
    }
    drawToast(c, lastRender_);
}

Rect AppUi::drawModal(Canvas& c, int w, int h, const std::string& title, int yOffset) {
    c.fillRect({0, 0, kW, kH}, rgba(0, 0, 0, 160));
    const ViewportBounds vp = uiViewportBounds(compact43_, 40, 40);
    w = std::min(w, vp.contentW());
    h = std::min(h, kH - 120);
    const int py = std::clamp((kH - h) / 2 + yOffset, 24, std::max(24, kH - 96 - h));
    Rect panel{vp.centerX() - w / 2, py, w, h};
    c.fillRect({panel.x + 8, panel.y + 12, panel.w, panel.h}, rgba(0, 0, 0, 120), 26);  // shadow
    c.fillRect(panel, kPanel, 24);
    c.strokeRect(panel, rgba(255, 255, 255, 50), 2, 24);
    if (!title.empty()) {
        const int titlePx = (w <= 1000) ? 28 : 40;
        const int titleY = (w <= 1000) ? panel.y + 24 : panel.y + 44;
        const int titleX = (w <= 1000) ? panel.x + 36 : panel.x + 56;
        fonts_.bold.drawTruncated(c, title, titleX, titleY, titlePx, w - 2 * (titleX - panel.x), kWhite);
    }
    c.fillRect({0, kH - 80, kW, 80}, kBg);  // Settings' hints, under the panel's
    drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
    return panel;
}

void AppUi::drawStickTester(Canvas& c) {
    Rect panel = drawModal(c, 1240, 740, tr(Str::Deadzone));
    constexpr int R = 180;
    const Color raw = rgba(170, 170, 170), game = rgba(90, 220, 110);
    for (int s = 0; s < 2; ++s) {
        const float dz = settings_.deadzone[s] / 100.0f;
        const bool chosen = s == testerStick_;
        const float cx = panel.x + (s ? 930.0f : 310.0f), cy = panel.y + 170.0f + R;
        // Its dead zone above it, in white on the stick being adjusted.
        std::string value = std::to_string(settings_.deadzone[s]) + " %";
        fonts_.bold.draw(c, value, static_cast<int>(cx) - fonts_.bold.measure(value, 34) / 2, static_cast<int>(cy) - R - 56, 34,
                         chosen ? kWhite : kDim);
        c.fillCircle(cx, cy, R, rgba(255, 255, 255, chosen ? 22 : 10));
        c.line(cx - R, cy, cx + R, cy, 1, rgba(255, 255, 255, 30));
        c.line(cx, cy - R, cx, cy + R, 1, rgba(255, 255, 255, 30));
        c.strokeArc(cx, cy, R, chosen ? 4.0f : 2.0f, 0, 6.2832f, chosen ? kWhite : rgba(255, 255, 255, 70));
        // The dead zone: nothing reaches the game in there.
        if (dz > 0) {
            c.fillCircle(cx, cy, dz * R, rgba(230, 70, 70, 60));
            c.strokeArc(cx, cy, dz * R, 2, 0, 6.2832f, rgba(230, 90, 90, 180));
        }
        float x = testSticks_[2 * s], y = testSticks_[2 * s + 1], gx = x, gy = y;
        input::radialDeadzone(gx, gy, dz);
        c.fillCircle(cx + x * R, cy + y * R, 9, raw);
        c.fillCircle(cx + gx * R, cy + gy * R, 12, game);
        const char* name = tr(s ? Str::StickRight : Str::StickLeft);
        fonts_.semibold.draw(c, name, static_cast<int>(cx) - fonts_.semibold.measure(name, 26) / 2, static_cast<int>(cy) + R + 22,
                             26, kWhite);
        // How far each one is, in percent of the travel.
        auto pct = [](float a, float b) { return std::to_string(static_cast<int>(std::lround(std::min(1.0f, std::hypot(a, b)) * 100))) + " %"; };
        std::string line = pct(x, y) + "  \xE2\x86\x92  " + pct(gx, gy);
        int tw = fonts_.regular.measure(line, 24);
        fonts_.regular.draw(c, line, static_cast<int>(cx) - tw / 2, static_cast<int>(cy) + R + 58, 24, kGray);
    }
    // The legend, then the help.
    int ly = panel.y + panel.h - 92, lx = panel.x + 56;
    c.fillCircle(lx + 9.0f, ly + 13.0f, 9, raw);
    fonts_.regular.draw(c, tr(Str::StickPosition), lx + 28, ly, 24, kGray);
    lx += 28 + fonts_.regular.measure(tr(Str::StickPosition), 24) + 48;
    c.fillCircle(lx + 12.0f, ly + 13.0f, 12, game);
    fonts_.regular.draw(c, tr(Str::StickGameGets), lx + 32, ly, 24, kGray);
    fonts_.regular.draw(c, tr(Str::StickTestHelp), panel.x + 56, ly + 44, 22, kDim);
}

void AppUi::drawTriggerTester(Canvas& c) {
    // Without adaptive triggers, no resistance, style or profile rows: the panel shorter by them.
    const int rows = triggerTesterRows(), lessY = (5 - rows) * 84;
    Rect panel = drawModal(c, 1100, 890 - lessY, tr(Str::TriggerRumble));
    // The choices, as Settings' rows: up / down picks one, left / right changes it.
    const char* strengths[] = {tr(Str::Deactivated), tr(Str::TriggerLight), tr(Str::TriggerMedium), tr(Str::TriggerStrong),
                               tr(Str::TriggerMax)};
    const char* freqs[] = {tr(Str::FrequencyLow), tr(Str::TriggerMedium), tr(Str::FrequencyHigh)};
    static constexpr Str kProfileStrs[] = {Str::TriggerProfileStd, Str::TriggerProfileShooter, Str::TriggerProfileRacing};
    const char* labels[] = {tr(Str::TriggerIntensity), tr(Str::TriggerFrequency), tr(Str::TriggerResistance),
                            tr(Str::TriggerStyle), tr(Str::TriggerProfile)};
    // Pulses go at their own, slower rates.
    int hz = settings_.triggerPulses ? input::kTriggerPulseHz[settings_.triggerHz] : input::kTriggerHz[settings_.triggerHz];
    int prof = std::clamp(settings_.triggerProfile, 0, 2);
    const std::string values[] = {strengths[settings_.triggerStrength],
                                  std::string(freqs[settings_.triggerHz]) + "  (" + std::to_string(hz) + " Hz)",
                                  strengths[settings_.triggerResistance],  // off, light, medium, strong
                                  tr(settings_.triggerPulses ? Str::StylePulses : Str::StyleVibration),
                                  tr(kProfileStrs[prof])};
    for (int i = 0; i < rows; ++i) {
        Rect r{panel.x + 56, panel.y + 120 + i * 84, panel.w - 112, 70};
        bool on = i == testerRow_;
        c.fillRect(r, on ? rgba(255, 255, 255, 36) : rgba(255, 255, 255, 14), 16);
        if (on) c.strokeRect({r.x - 5, r.y - 5, r.w + 10, r.h + 10}, kWhite, 3, 20);
        int lblEnd = fonts_.semibold.drawTruncated(c, labels[i], r.x + 36, fonts_.semibold.centeredY(r.y, r.h, 30), 30, r.w / 2 + 60, kWhite);
        std::string v = "\xE2\x80\xB9  " + values[i] + "  \xE2\x80\xBA";  // ‹ value ›
        int maxValW = std::max(80, r.x + r.w - 36 - lblEnd - 20);
        if (fonts_.regular.measure(v, 30) > maxValW) v = fonts_.regular.fit(v, 30, maxValW);
        int w = fonts_.regular.measure(v, 30);
        fonts_.regular.draw(c, v, r.x + r.w - 36 - w, fonts_.regular.centeredY(r.y, r.h, 30), 30, on ? kWhite : kGray);
    }
    // L2 and R2: how far each is pressed, and the level it sends to the trigger.
    const float pressed[2] = {testL2_, testR2_};
    for (int t = 0; t < 2; ++t) {
        constexpr int kBarW = 90, kBarH = 150;
        int bx = panel.x + panel.w / 2 + (t ? 80 : -80 - kBarW), by = panel.y + 560 - lessY;
        c.fillRect({bx, by, kBarW, kBarH}, rgba(255, 255, 255, 20), 16);
        int fill = static_cast<int>(kBarH * std::clamp(pressed[t], 0.0f, 1.0f));
        int level = input::triggerAmplitude(static_cast<uint8_t>(std::lround(pressed[t] * 255)), settings_.triggerStrength);
        if (fill > 0) c.fillRect({bx, by + kBarH - fill, kBarW, fill}, level ? rgba(90, 220, 110) : rgba(120, 120, 120), 16);
        std::string name = buttonName(g_glyphStyle, t ? PadButton::R2 : PadButton::L2);
        fonts_.bold.draw(c, name, bx + (kBarW - fonts_.bold.measure(name, 26)) / 2, by + kBarH + 14, 26, kWhite);
        std::string lv = trf(Str::TriggerLevel, std::to_string(level) + " / 8");
        fonts_.regular.draw(c, lv, bx + (kBarW - fonts_.regular.measure(lv, 22)) / 2, by + kBarH + 48, 22, kGray);
    }
    auto help = fonts_.regular.wrap(tr(Str::TriggerTestHelp), 22, panel.w - 112, 2);
    for (size_t i = 0; i < help.size(); ++i)
        fonts_.regular.draw(c, help[i], panel.x + 56, panel.y + panel.h - 70 + static_cast<int>(i) * 30, 22, kDim);
}

void AppUi::drawPadTester(Canvas& c) {
    Rect panel = drawModal(c, 1500, 860, tr(Str::ControllerButtons));

    // Top tab selector: [ Botões ]  [ Touchpad ]
    if (caps_.touchpad) {
        int tabW = 260, tabH = 38, tabGap = 16;
        int totalTabsW = 2 * tabW + tabGap;
        int tabStartX = panel.x + panel.w - 102 - totalTabsW;
        int tabY = panel.y + 44;

        auto shoulder = [&](const char* name, int cx) {
            if (!input::hasGamepad() && !g_keyboardHints) return;
            Rect r{cx - 20, tabY + 5, 40, 28};
            c.fillRect(r, rgba(255, 255, 255, 40), 8);
            fonts_.bold.draw(c, name, cx - fonts_.bold.measure(name, 16) / 2, fonts_.bold.centeredY(r.y, r.h, 16), 16, kGray);
        };
        shoulder(g_keyboardHints ? "Q" : buttonName(g_glyphStyle, PadButton::L1), tabStartX - 26);

        for (int t = 0; t < 2; ++t) {
            Rect trRect{tabStartX + t * (tabW + tabGap), tabY, tabW, tabH};
            bool active = (padTesterTab_ == t);
            c.fillRect(trRect, active ? rgba(255, 255, 255, 40) : rgba(255, 255, 255, 14), 12);
            if (active) c.strokeRect(trRect, kWhite, 2, 12);
            const char* tabLabel = t == 0 ? tr(Str::ControllerButtons) : tr(Str::TouchpadShortcuts);
            std::string tabText = fonts_.semibold.fit(tabLabel, 20, trRect.w - 16);
            int tw = fonts_.semibold.measure(tabText, 20);
            fonts_.semibold.draw(c, tabText, trRect.x + (trRect.w - tw) / 2,
                                 fonts_.semibold.centeredY(trRect.y, trRect.h, 20), 20, active ? kWhite : kGray);
        }

        shoulder(g_keyboardHints ? "E" : buttonName(g_glyphStyle, PadButton::R1), tabStartX + totalTabsW + 26);
    }

    const int by = panel.y + 714;

    if (padTesterTab_ == 1) {
        constexpr int kTouchRowH = 64, kTouchGap = 18;
        const input::TouchpadAction vals[6] = {
            touchpadWork_.swipeUp,    touchpadWork_.swipeDown,
            touchpadWork_.swipeLeft,  touchpadWork_.swipeRight,
            touchpadWork_.clickLeft,  touchpadWork_.clickRight,
        };
        int y = panel.y + 160;
        for (int i = 0; i < 6; ++i) {
            Rect r{panel.x + 56, y, panel.w - 112, kTouchRowH};
            bool on = (touchpadRow_ == i);
            c.fillRect(r, on ? rgba(255, 255, 255, 36) : rgba(255, 255, 255, 14), 12);
            if (on && !touchpadDropdownOpen_) c.strokeRect({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, kWhite, 2, 15);
            int ty = fonts_.semibold.centeredY(r.y, r.h, 24);
            fonts_.semibold.draw(c, touchpadTriggerLabel(i), r.x + 32, ty, 24, kWhite);

            float cx = static_cast<float>(r.x + r.w - 44), cy = static_cast<float>(r.y + r.h / 2);
            c.line(cx - 7, cy - 3, cx, cy + 4, 2.5f, on ? kWhite : kGray);
            c.line(cx, cy + 4, cx + 7, cy - 3, 2.5f, on ? kWhite : kGray);

            std::string val = touchpadActionLabel(static_cast<int>(vals[i]));
            int vw = fonts_.regular.measure(val, 24);
            int vx = r.x + r.w - 76;
            fonts_.regular.draw(c, val, vx - vw, fonts_.regular.centeredY(r.y, r.h, 24), 24, on ? kWhite : kGray);

            y += kTouchRowH + kTouchGap;
        }

        // Unified full-width reset button (exact same Y and dimensions as pad buttons tab)
        Rect reset{panel.x + 56, by, panel.w - 112, 50};
        bool resetOn = (touchpadRow_ == 6);
        if (resetOn && !touchpadDropdownOpen_) {
            c.fillRect(reset, rgba(255, 255, 255, 30), 14);
            c.strokeRect({reset.x - 3, reset.y - 3, reset.w + 6, reset.h + 6}, kWhite, 2, 17);
        } else {
            c.fillRect(reset, rgba(255, 255, 255, 10), 14);
        }
        const char* resetLabel = tr(Str::ResetToDefault);
        int rtw = fonts_.semibold.measure(resetLabel, 22);
        fonts_.semibold.draw(c, resetLabel, reset.x + (reset.w - rtw) / 2,
                             fonts_.semibold.centeredY(reset.y, reset.h, 22), 22, resetOn ? kWhite : rgba(240, 100, 100));

        // Instructions anchored and centered at bottom
        auto help = fonts_.regular.wrap(tr(Str::SettingDescTouchpadShortcuts), 22, panel.w - 112, 2);
        const int textH = static_cast<int>(help.size()) * 26;
        const int helpY = reset.y + reset.h + (panel.y + panel.h - (reset.y + reset.h) - textH) / 2;
        for (size_t i = 0; i < help.size(); ++i) {
            int hw = fonts_.regular.measure(help[i], 22);
            fonts_.regular.draw(c, help[i], panel.x + (panel.w - hw) / 2, helpY + static_cast<int>(i) * 26, 22, kDim);
        }

        if (touchpadDropdownOpen_) {
            constexpr int kListW = 520, kItemH = 46, kMaxVisible = 8;
            constexpr int n = input::kTouchpadActions;
            int visible = std::min(n, kMaxVisible);
            int anchorY = panel.y + 160 + touchpadRow_ * (kTouchRowH + kTouchGap);
            Rect dropPanel{panel.x + panel.w - 56 - kListW, anchorY + kTouchRowH + 6, kListW, visible * kItemH + 16};
            if (dropPanel.y + dropPanel.h > kH - 100) dropPanel.y = std::max(100, anchorY - dropPanel.h - 6);
            c.fillRect({dropPanel.x + 6, dropPanel.y + 10, dropPanel.w, dropPanel.h}, rgba(0, 0, 0, 160), 16);
            c.fillRect(dropPanel, rgba(38, 38, 38), 16);
            c.strokeRect(dropPanel, rgba(255, 255, 255, 60), 2, 16);
            int curAction = static_cast<int>(touchpadWork_.get(touchpadRow_));
            for (int k = 0; k < visible; ++k) {
                int itemIdx = touchpadDropdownTop_ + k;
                if (itemIdx >= n) break;
                Rect item{dropPanel.x + 8, dropPanel.y + 8 + k * kItemH, dropPanel.w - 16, kItemH};
                bool isFocused = (itemIdx == touchpadDropdownIndex_);
                bool isSelected = (itemIdx == curAction);
                if (isFocused) c.fillRect(item, kWhite, 10);
                Color textCol = isFocused ? kBg : (isSelected ? kWhite : kGray);
                std::string itemText = touchpadActionLabel(itemIdx);
                fonts_.semibold.draw(c, itemText, item.x + 20, fonts_.semibold.centeredY(item.y, item.h, 22), 22, textCol);
                if (isSelected) {
                    float markX = static_cast<float>(item.x + item.w - 32), markY = static_cast<float>(item.y + item.h / 2);
                    c.line(markX - 8, markY, markX - 3, markY + 6, 2.5f, isFocused ? kBg : kGreen);
                    c.line(markX - 3, markY + 6, markX + 8, markY - 6, 2.5f, isFocused ? kBg : kGreen);
                }
            }
            if (touchpadDropdownTop_ > 0) {
                float scx = static_cast<float>(dropPanel.x + dropPanel.w / 2), scy = static_cast<float>(dropPanel.y - 12);
                c.line(scx - 8, scy + 3, scx, scy - 3, 2.5f, kGray);
                c.line(scx, scy - 3, scx + 8, scy + 3, 2.5f, kGray);
            }
            if (touchpadDropdownTop_ + visible < n) {
                float scx = static_cast<float>(dropPanel.x + dropPanel.w / 2), scy = static_cast<float>(dropPanel.y + dropPanel.h + 12);
                c.line(scx - 8, scy - 3, scx, scy + 3, 2.5f, kGray);
                c.line(scx, scy + 3, scx + 8, scy - 3, 2.5f, kGray);
            }
        }

        c.fillRect({0, kH - 80, kW, 80}, kBg);
        if (touchpadDropdownOpen_)
            drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
        else if (resetOn)
            drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconL1R1, tr(Str::Sections)}, {kIconCircle, tr(Str::Back)}});
        else
            drawHints(c, {{kIconCross, tr(Str::Change)}, {kIconSquare, tr(Str::ClearKey)}, {kIconL1R1, tr(Str::Sections)}, {kIconCircle, tr(Str::Back)}});
        return;
    }

    // Each Xbox button the game gets (as an Xbox pad shows it), then the
    // button on this pad that plays it (in the pad's own glyphs). Left
    // column the face buttons, shoulders and triggers; right the rest.
    constexpr int kPerColumn = input::kPadFns / 2;
    constexpr int kRowH = 54, kGap = 14, kChipW = 320, kColGap = 40;
    constexpr const char* kArrows[4] = {" \xE2\x86\x91", " \xE2\x86\x93", " \xE2\x86\x90", " \xE2\x86\x92"};
    static constexpr PadButton kButtons[12] = {PadButton::Cross, PadButton::Circle, PadButton::Square, PadButton::Triangle,
                                               PadButton::L1,    PadButton::R1,     PadButton::L2,     PadButton::R2,
                                               PadButton::L3,    PadButton::R3,     PadButton::Touchpad, PadButton::Options};
    const GlyphStyle style = g_glyphStyle;
    const bool mapSwap = gameSettingsOpen_ ? activeGameProfile_.circleConfirms : settings_.circleConfirms;
    const bool capturing = padCaptureSince_ != 0;
    const std::string dpad = tr(Str::DPad);
    // A button (a PadFn index) drawn at (x, cy), left-aligned, in `s`'s glyphs.
    auto drawButton = [&](int i, GlyphStyle s, int x, int cy, Color color) {
        const int ty = fonts_.semibold.centeredY(cy - kRowH / 2, kRowH, 22);
        if (i >= 12) {
            fonts_.semibold.draw(c, dpad + kArrows[i - 12], x, ty, 22, color);
        } else if (i < 4) {
            ui::drawFaceButton(c, fonts_.bold, s, kButtons[i], x + 16.0f, static_cast<float>(cy), 16);
            if (s == GlyphStyle::PlayStation)
                fonts_.semibold.draw(c, buttonName(s, kButtons[i]), x + 44, ty, 22, color);
        } else {
            fonts_.semibold.draw(c, buttonName(s, kButtons[i]), x, ty, 22, color);
        }
    };
    const int colW = (panel.w - 112 - kColGap) / 2;
    for (int f = 0; f < input::kPadFns; ++f) {
        const int col = f / kPerColumn, row = f % kPerColumn;
        Rect r{panel.x + 56 + col * (colW + kColGap), panel.y + 160 + row * (kRowH + kGap), colW, kRowH};
        const bool on = row == padRow_ && col == padCol_;
        const int cy = r.y + r.h / 2;
        c.fillRect(r, on ? rgba(255, 255, 255, 30) : rgba(255, 255, 255, 12), 12);
        if (on && !capturing) c.strokeRect({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, kWhite, 2, 15);
        drawButton(f, GlyphStyle::Xbox, r.x + 24, cy, kWhite);
        Rect chip{r.x + r.w - 10 - kChipW, r.y + 6, kChipW, r.h - 12};
        const uint8_t src = padWork_[static_cast<size_t>(f)];
        const bool none = src >= input::kPadFns, changed = src != f;
        c.fillRect(chip, none ? rgba(240, 100, 100, 40) : changed ? rgba(90, 170, 255, 60) : rgba(255, 255, 255, 26), 10);
        if (on && capturing) {
            c.strokeRect({chip.x - 3, chip.y - 3, chip.w + 6, chip.h + 6}, rgba(90, 220, 110), 3, 13);
            fonts_.semibold.draw(c, "...", chip.x + 24, fonts_.semibold.centeredY(chip.y, chip.h, 22), 22, kWhite);
        } else if (none) {
            fonts_.semibold.draw(c, "\xE2\x80\x94", chip.x + 24, fonts_.semibold.centeredY(chip.y, chip.h, 22), 22,
                                 rgba(240, 100, 100));
        } else {
            drawButton(input::physicalSource(src, mapSwap), style, chip.x + 24, cy, kWhite);
        }
    }
    // Unified Reset to default across the full width of elements
    Rect b{panel.x + 56, by, panel.w - 112, 50};
    const bool on = padRow_ == kPerColumn;
    if (on) {
        c.fillRect(b, rgba(255, 255, 255, 30), 14);
        c.strokeRect({b.x - 3, b.y - 3, b.w + 6, b.h + 6}, kWhite, 2, 17);
    } else {
        c.fillRect(b, rgba(255, 255, 255, 10), 14);
    }
    const char* label = tr(Str::ResetToDefault);
    int lw = fonts_.semibold.measure(label, 22);
    fonts_.semibold.draw(c, label, b.x + (b.w - lw) / 2,
                         fonts_.semibold.centeredY(b.y, b.h, 22), 22, on ? kWhite : rgba(240, 100, 100));

    // Help anchored and centered at the bottom of the modal.
    const uint32_t missing = input::padMapMissing(padWork_);
    if (capturing) {
        const auto fn = static_cast<input::PadFn>(padCol_ * kPerColumn + std::min(padRow_, kPerColumn - 1));
        std::string ask = trf(Str::PadPressButton, input::padFnName(fn));
        const int askY = b.y + b.h + (panel.y + panel.h - (b.y + b.h) - 26) / 2;
        fonts_.bold.draw(c, ask, panel.x + (panel.w - fonts_.bold.measure(ask, 26)) / 2, askY, 26, kWhite);
    } else if (missing || !input::padMapValid(padWork_)) {
        std::string names;
        for (int f = 0; f < input::kPadFns; ++f)
            if (missing & (1u << f)) names += (names.empty() ? "" : ", ") + std::string(input::padFnName(static_cast<input::PadFn>(f)));
        auto lines = fonts_.semibold.wrap(trf(Str::PadMissing, names), 22, panel.w - 112, 2);
        const int missingH = static_cast<int>(lines.size()) * 26;
        const int missingY = b.y + b.h + (panel.y + panel.h - (b.y + b.h) - missingH) / 2;
        for (size_t i = 0; i < lines.size(); ++i) {
            int lineW = fonts_.semibold.measure(lines[i], 22);
            fonts_.semibold.draw(c, lines[i], panel.x + (panel.w - lineW) / 2, missingY + static_cast<int>(i) * 26, 22, rgba(240, 100, 100));
        }
    } else {
        auto help = fonts_.regular.wrap(tr(Str::PadHelp), 22, panel.w - 112, 2);
        const int textH = static_cast<int>(help.size()) * 26;
        const int helpY = b.y + b.h + (panel.y + panel.h - (b.y + b.h) - textH) / 2;
        for (size_t i = 0; i < help.size(); ++i) {
            int lineW = fonts_.regular.measure(help[i], 22);
            fonts_.regular.draw(c, help[i], panel.x + (panel.w - lineW) / 2, helpY + static_cast<int>(i) * 26, 22, kDim);
        }
    }
    c.fillRect({0, kH - 80, kW, 80}, kBg);  // its own hints over drawModal's
    if (capturing)
        return;
    if (padRow_ == kPerColumn)
        drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconL1R1, tr(Str::Sections)}, {kIconCircle, tr(Str::Back)}});
    else
        drawHints(c, {{kIconCross, tr(Str::ChangeKey)}, {kIconSquare, tr(Str::ClearKey)}, {kIconL1R1, tr(Str::Sections)}, {kIconCircle, tr(Str::Back)}});
}

void AppUi::drawTouchpadTester(Canvas& c) {
    padTesterTab_ = 1;
    drawPadTester(c);
}

int SignInCheckState::previewRetrySeconds(int64_t now) const {
    if (now < 0 || previewRetryAt <= now) return 0;
    return static_cast<int>(std::min<int64_t>(previewRetryAt - now, kPreviewRetrySeconds));
}

void AppUi::requestSignInCheck(UiEvent& ev, bool fromDialog) {
    if (signInCheck_.running || signInCheck_.previewRetrySeconds(std::time(nullptr))) return;
    ev.action = fromDialog && signInCheck_.canEnablePreview ? Action::EnablePreview : Action::CheckSignIn;
    signInCheck_.running = true;
    dirty_ = true;
}

void AppUi::drawSignInCheck(Canvas& c, uint64_t nowMs) {
    Rect panel = drawModal(c, kSignInCheckW, kSignInCheckH, tr(Str::CheckSignIn));
    if (signInCheck_.running) {
        drawSpinner(c, static_cast<float>(panel.x + panel.w - 76), static_cast<float>(panel.y + 64), 14.0f, nowMs);
        animating_ = true;
    }
    int y = panel.y + 115;
    constexpr int kRowH = 62, kGap = 8;
    for (size_t i = 0; i < signInCheck_.stages.size() && i < 6; ++i) {
        const auto& st = signInCheck_.stages[i];
        Rect r{panel.x + 56, y, panel.w - 112, kRowH};
        c.fillRect(r, rgba(255, 255, 255, 14), 14);
        float cx = static_cast<float>(r.x + 36), cy = static_cast<float>(r.y + r.h / 2);
        if (st.pending) {
            drawSpinner(c, cx, cy, 12.0f, nowMs);
            animating_ = true;
        } else if (st.ok) {
            c.fillCircle(cx, cy, 14.0f, kGreen);
            c.line(cx - 6, cy, cx - 2, cy + 5, 2.5f, kWhite);
            c.line(cx - 2, cy + 5, cx + 7, cy - 5, 2.5f, kWhite);
        } else {
            c.fillCircle(cx, cy, 14.0f, rgba(220, 65, 65));
            c.line(cx - 5, cy - 5, cx + 5, cy + 5, 2.5f, kWhite);
            c.line(cx - 5, cy + 5, cx + 5, cy - 5, 2.5f, kWhite);
        }
        int ty = fonts_.semibold.centeredY(r.y, r.h, 24);
        int nameEnd = fonts_.semibold.drawTruncated(c, st.name, r.x + 70, ty, 24, r.w / 2 + 120, kWhite);
        if (!st.detail.empty()) {
            int maxW = std::max(80, r.x + r.w - 28 - nameEnd - 24);
            std::string det = fonts_.regular.fit(st.detail, 22, maxW);
            int dw = fonts_.regular.measure(det, 22);
            Color detCol = st.pending ? kDim : (st.ok ? kGray : rgba(255, 130, 130));
            fonts_.regular.draw(c, det, r.x + r.w - 28 - dw, fonts_.regular.centeredY(r.y, r.h, 22), 22, detCol);
        }
        y += kRowH + kGap;
    }
    c.fillRect({0, kH - 80, kW, 80}, kBg);
    const int remaining = signInCheck_.previewRetrySeconds(std::time(nullptr));
    if (signInCheck_.running) {
        drawHints(c, {{kIconCircle, tr(Str::Back)}});
    } else if (remaining > 0) {
        char timer[8];
        std::snprintf(timer, sizeof(timer), "%d:%02d", remaining / 60, remaining % 60);
        const auto& r = kSignInCheckAction;
        fonts_.semibold.draw(c, trf(Str::PreviewRetryIn, timer), r.x, fonts_.semibold.centeredY(r.y, r.h, 26), 26, kWhite);
        animating_ = true;
        drawHints(c, {{kIconCircle, tr(Str::Back)}});
    } else {
        const char* label = tr(signInCheck_.canEnablePreview ? Str::EnablePreview : Str::TryAgain);
        const auto& r = kSignInCheckAction;
        c.fillRect(r, kGreen, 14);
        fonts_.semibold.draw(c, label, r.x + 24, fonts_.semibold.centeredY(r.y, r.h, 26), 26, kWhite);
        drawHints(c, {{kIconCross, label}, {kIconCircle, tr(Str::Back)}});
    }
}

void AppUi::drawNetworkTest(Canvas& c, uint64_t nowMs) {
    Rect panel = drawModal(c, 1180, 740, tr(Str::NetworkTest));
    if (networkTest_.running) {
        drawSpinner(c, static_cast<float>(panel.x + panel.w - 76), static_cast<float>(panel.y + 64), 14.0f, nowMs);
        animating_ = true;
    }
    Rect natBox{panel.x + 56, panel.y + 114, panel.w - 112, 56};
    c.fillRect(natBox, rgba(255, 255, 255, 18), 14);
    fonts_.semibold.draw(c, "UDP / STUN (NAT)", natBox.x + 28, fonts_.semibold.centeredY(natBox.y, natBox.h, 24), 24, kWhite);
    std::string natVal = networkTest_.natStatus.empty() ? "..." : networkTest_.natStatus;
    int nw = fonts_.regular.measure(natVal, 24);
    Color natCol = natVal.find("OK") != std::string::npos || natVal.find("Reachable") != std::string::npos
                       ? rgba(110, 225, 120)
                       : (networkTest_.running ? kDim : rgba(255, 180, 90));
    fonts_.regular.draw(c, natVal, natBox.x + natBox.w - 28 - nw, fonts_.regular.centeredY(natBox.y, natBox.h, 24), 24, natCol);

    int y = panel.y + 188;
    constexpr int kRowH = 54, kGap = 8;
    for (size_t i = 0; i < networkTest_.regions.size() && i < 8; ++i) {
        const auto& reg = networkTest_.regions[i];
        Rect r{panel.x + 56, y, panel.w - 112, kRowH};
        c.fillRect(r, i == 0 && reg.rttMs >= 0 ? rgba(16, 124, 16, 45) : rgba(255, 255, 255, 12), 12);
        std::string label = prettyRegion(reg.name);
        if (i == 0 && reg.rttMs >= 0) label += "  \xE2\x98\x85";
        fonts_.semibold.draw(c, label, r.x + 28, fonts_.semibold.centeredY(r.y, r.h, 24), 24, kWhite);
        std::string val;
        Color valCol = kDim;
        if (reg.rttMs >= 0) {
            val = "RTT " + std::to_string(reg.rttMs) + " ms   \xC2\xB7   Jitter " +
                  std::to_string(std::max(0, reg.jitterMs)) + " ms";
            valCol = reg.rttMs < 60 ? rgba(110, 225, 120) : (reg.rttMs < 120 ? rgba(255, 200, 80) : rgba(255, 120, 120));
        } else {
            val = networkTest_.running ? "..." : "--";
        }
        int vw = fonts_.regular.measure(val, 22);
        fonts_.regular.draw(c, val, r.x + r.w - 28 - vw, fonts_.regular.centeredY(r.y, r.h, 22), 22, valCol);
        y += kRowH + kGap;
    }
    c.fillRect({0, kH - 80, kW, 80}, kBg);
    if (networkTest_.running)
        drawHints(c, {{kIconCircle, tr(Str::Back)}});
    else
        drawHints(c, {{kIconCross, tr(Str::TryAgain)}, {kIconCircle, tr(Str::Back)}});
}

void AppUi::drawDonationModal(Canvas& c) {
    Rect panel = drawModal(c, 1260, 680, tr(Str::SupportTitle));

    // Calculate dimensions for QR code (larger target = 420px)
    constexpr int kQrTarget = 420;
    int qrTotalH = 460;
    int contentTop = panel.y + 90;
    int contentH = panel.h - 110;
    int centerY = contentTop + contentH / 2;

    int qrTop = centerY - qrTotalH / 2;
    Rect qrBox = drawQr(c, "https://ko-fi.com/RafaelNGP", panel.x + panel.w - 60, qrTop, kQrTarget, qrcodegen_Ecc_MEDIUM);
    if (qrBox.w > 0) {
        std::string scanText = tr(Str::ScanToDonate);
        int tw = fonts_.semibold.measure(scanText, 22);
        fonts_.semibold.draw(c, scanText, qrBox.x + (qrBox.w - tw) / 2, qrBox.y + qrBox.h + 16, 22, kWhite);
    }

    // Left column: message and link vertically centered aligned with QR code
    int textW = 600;
    int textX = panel.x + 60;
    const int maxSupportLines = settings_.uiScale >= 2 ? 7 : (settings_.uiScale == 1 ? 8 : 10);
    auto lines = fonts_.regular.wrap(tr(Str::SupportMessage), 26, textW, maxSupportLines);
    const int kLineH = fonts_.scaleMetric(38);
    int textContentH = static_cast<int>(lines.size()) * kLineH + 24 + 26;
    int textY = centerY - textContentH / 2;

    for (const auto& line : lines) {
        fonts_.regular.draw(c, line, textX, textY, 26, rgba(230, 230, 230));
        textY += kLineH;
    }

    textY += 24;
    fonts_.semibold.draw(c, "https://ko-fi.com/RafaelNGP", textX, textY, 24, rgba(255, 215, 80));

    c.fillRect({0, kH - 80, kW, 80}, kBg);
    drawHints(c, {{kIconCircle, tr(Str::Back)}});
}

void AppUi::drawTrophyDisclaimerModal(Canvas& c) {
    Rect panel = drawModal(c, 1100, 520, tr(Str::TrophiesDisclaimerTitle));

    int textW = panel.w - 112;
    int textX = panel.x + 56;
    int textY = panel.y + 110;
    const int maxLines = settings_.uiScale >= 2 ? 6 : (settings_.uiScale == 1 ? 7 : 8);
    auto lines = fonts_.regular.wrap(tr(Str::TrophiesDisclaimerBody), 24, textW, maxLines);
    const int kLineH = fonts_.scaleMetric(34);
    for (const auto& line : lines) {
        fonts_.regular.draw(c, line, textX, textY, 24, rgba(230, 230, 230));
        textY += kLineH;
    }

    constexpr int kBtnW = 300, kBtnH = 58, kBtnGap = 40;
    int totalBtnsW = 2 * kBtnW + kBtnGap;
    int btnStartX = panel.x + (panel.w - totalBtnsW) / 2;
    int btnY = panel.y + panel.h - 90;

    for (int b = 0; b < 2; ++b) {
        Rect btnRect{btnStartX + b * (kBtnW + kBtnGap), btnY, kBtnW, kBtnH};
        bool focused = (trophyDisclaimerFocus_ == b);

        Color btnBg = (b == 0)
            ? (focused ? rgba(34, 197, 94, 255) : rgba(22, 101, 52, 220))
            : (focused ? rgba(239, 68, 68, 255) : rgba(153, 27, 27, 220));

        c.fillRect(btnRect, btnBg, 14);
        if (focused) {
            c.strokeRect({btnRect.x - 3, btnRect.y - 3, btnRect.w + 6, btnRect.h + 6}, kWhite, 3, 16);
        }

        const char* label = (b == 0) ? tr(Str::TrophiesDisclaimerAware) : tr(Str::TrophiesDisclaimerCancel);
        std::string btnText = fonts_.bold.fit(label, 24, btnRect.w - 20);
        int tw = fonts_.bold.measure(btnText, 24);
        int tx = btnRect.x + (btnRect.w - tw) / 2;
        int ty = fonts_.bold.centeredY(btnRect.y, btnRect.h, 24);
        fonts_.bold.draw(c, btnText, tx, ty, 24, kWhite);
    }

    c.fillRect({0, kH - 80, kW, 80}, kBg);
    drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
}

void AppUi::drawRemoveTrophiesConfirmModal(Canvas& c) {
    Rect panel = drawModal(c, 1100, 480, tr(Str::RemoveTrophiesConfirmTitle));

    int textW = panel.w - 112;
    int textX = panel.x + 56;
    int textY = panel.y + 110;
    const int maxLines = settings_.uiScale >= 2 ? 5 : (settings_.uiScale == 1 ? 6 : 8);
    auto lines = fonts_.regular.wrap(tr(Str::RemoveTrophiesConfirmBody), 24, textW, maxLines);
    const int kLineH = fonts_.scaleMetric(34);
    for (const auto& line : lines) {
        fonts_.regular.draw(c, line, textX, textY, 24, rgba(230, 230, 230));
        textY += kLineH;
    }

    constexpr int kBtnW = 300, kBtnH = 58, kBtnGap = 40;
    int totalBtnsW = 2 * kBtnW + kBtnGap;
    int btnStartX = panel.x + (panel.w - totalBtnsW) / 2;
    int btnY = panel.y + panel.h - 90;

    for (int b = 0; b < 2; ++b) {
        Rect btnRect{btnStartX + b * (kBtnW + kBtnGap), btnY, kBtnW, kBtnH};
        bool focused = (removeTrophiesFocus_ == b);

        Color btnBg = (b == 0)
            ? (focused ? rgba(239, 68, 68, 255) : rgba(153, 27, 27, 220))
            : (focused ? rgba(255, 255, 255, 45) : rgba(255, 255, 255, 20));

        c.fillRect(btnRect, btnBg, 14);
        if (focused) {
            c.strokeRect({btnRect.x - 3, btnRect.y - 3, btnRect.w + 6, btnRect.h + 6}, kWhite, 3, 16);
        }

        const char* label = (b == 0) ? tr(Str::RemoveTrophiesConfirm) : tr(Str::TrophiesDisclaimerCancel);
        std::string btnText = fonts_.bold.fit(label, 24, btnRect.w - 20);
        int tw = fonts_.bold.measure(btnText, 24);
        int tx = btnRect.x + (btnRect.w - tw) / 2;
        int ty = fonts_.bold.centeredY(btnRect.y, btnRect.h, 24);
        fonts_.bold.draw(c, btnText, tx, ty, 24, kWhite);
    }

    c.fillRect({0, kH - 80, kW, 80}, kBg);
    drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
}

void AppUi::drawKeysTester(Canvas& c) {
    Rect panel = drawModal(c, 1500, 860, tr(Str::KeyboardKeys));
    // Each input: its name (the PlayStation button, the Xbox one beside),
    // then its two keys. Left column the sticks, D-pad, A and B; right the rest.
    constexpr const char* kUp = " \xE2\x86\x91", *kDown = " \xE2\x86\x93", *kLeft = " \xE2\x86\x90", *kRight = " \xE2\x86\x92";
    const std::string stick = tr(Str::StickLeft), dpad = tr(Str::DPad);
    const std::string names[input::kKeyActions] = {
        stick + kUp, stick + kDown, stick + kLeft, stick + kRight, dpad + kUp, dpad + kDown, dpad + kLeft, dpad + kRight,
        "A", "B", "X", "Y", "L1  (LB)", "R1  (RB)", "L2  (LT)", "R2  (RT)", "L3", "R3", "View", "Menu"};
    const int faceIcon[4] = {kIconCross, kIconCircle, kIconSquare, kIconTriangle};  // A B X Y
    // An Xbox pad: its own names alone.
    const GlyphStyle curStyle = g_glyphStyle;
    const bool xbox = curStyle == GlyphStyle::Xbox;
    const bool nintendo = curStyle == GlyphStyle::Switch;
    const bool altPad = xbox || nintendo;
    std::string altNames[input::kKeyActions];
    if (altPad) {
        static constexpr PadButton kShoulders[6] = {PadButton::L1, PadButton::R1, PadButton::L2,
                                                    PadButton::R2, PadButton::L3, PadButton::R3};
        for (int i = 0; i < 6; ++i)
            altNames[static_cast<int>(input::KeyAction::LB) + i] = buttonName(curStyle, kShoulders[i]);
    }
    constexpr int kRowH = 52, kGap = 8, kChipW = 185, kChipGap = 16, kColGap = 40;
    const int colW = (panel.w - 112 - kColGap) / 2;
    const bool capturing = captureSince_ != 0;
    for (int a = 0; a < input::kKeyActions; ++a) {
        const int col = a / kKeysPerColumn, row = a % kKeysPerColumn;
        Rect r{panel.x + 56 + col * (colW + kColGap), panel.y + 106 + row * (kRowH + kGap), colW, kRowH};
        const bool rowOn = row == keysRow_ && col == keysCol_ / 2;
        c.fillRect(r, rowOn ? rgba(255, 255, 255, 30) : rgba(255, 255, 255, 12), 14);
        int ty = fonts_.semibold.centeredY(r.y, r.h, 24);
        if (a >= static_cast<int>(input::KeyAction::A) && a <= static_cast<int>(input::KeyAction::Y)) {
            int k = a - static_cast<int>(input::KeyAction::A);
            drawFaceButton(c, fonts_.bold, faceIcon[k], r.x + 36.0f, r.y + r.h / 2.0f, 16);
            if (!altPad) fonts_.semibold.draw(c, "(" + names[a] + ")", r.x + 64, ty, 24, kGray);
        } else {
            fonts_.semibold.draw(c, altPad && !altNames[a].empty() ? altNames[a] : names[a], r.x + 20, ty, 24, kWhite);
        }
        for (int slot = 0; slot < 2; ++slot) {
            int chipX = (slot == 0) ? (r.x + 274) : (r.x + 274 + kChipW + kChipGap);
            Rect chip{chipX, r.y + 7, kChipW, r.h - 14};
            const bool on = rowOn && keysCol_ % 2 == slot;
            uint8_t code = settings_.keyMap[static_cast<size_t>(a)][static_cast<size_t>(slot)];
            std::string text = on && capturing ? "..." : code ? input::keyName(code) : "\xE2\x80\x94";  // an em dash: none
            c.fillRect(chip, on ? kWhite : rgba(255, 255, 255, code ? 26 : 10), 10);
            if (on && capturing) c.strokeRect({chip.x - 4, chip.y - 4, chip.w + 8, chip.h + 8}, rgba(90, 220, 110), 3, 13);
            std::string fitKey = fonts_.semibold.fit(text, 22, chip.w - 16);
            int tw = fonts_.semibold.measure(fitKey, 22);
            fonts_.semibold.draw(c, fitKey, chip.x + (chip.w - tw) / 2, fonts_.semibold.centeredY(chip.y, chip.h, 22), 22,
                                 on ? kBg : code ? kWhite : kDim);
        }
    }
    // Reset to default: full-width button matching the pad tester modal layout
    Rect reset{panel.x + 56, panel.y + 106 + kKeysPerColumn * (kRowH + kGap) + 14, panel.w - 112, kRowH};
    const bool resetOn = keysRow_ == kKeysPerColumn;
    if (resetOn) {
        c.fillRect(reset, rgba(255, 255, 255, 30), 14);
        c.strokeRect({reset.x - 4, reset.y - 4, reset.w + 8, reset.h + 8}, kWhite, 2, 18);
    } else {
        c.fillRect(reset, rgba(255, 255, 255, 10), 14);
    }
    const char* resetLabel = tr(Str::ResetToDefault);
    int rtw = fonts_.semibold.measure(resetLabel, 24);
    fonts_.semibold.draw(c, resetLabel, reset.x + (reset.w - rtw) / 2,
                         fonts_.semibold.centeredY(reset.y, reset.h, 24), 24, resetOn ? kWhite : rgba(240, 100, 100));
    // Waiting for a key: say so (and why a key was refused); else the help.
    int hy = panel.y + panel.h - 74;
    if (capturing) {
        std::string ask = tr(Str::PressKey);
        fonts_.bold.draw(c, ask, panel.x + (panel.w - fonts_.bold.measure(ask, 28)) / 2, hy - 4, 28, kWhite);
        if (keyRefused_) {
            std::string why = trf(Str::KeyReserved, input::keyName(keyRefused_));
            fonts_.regular.draw(c, why, panel.x + (panel.w - fonts_.regular.measure(why, 22)) / 2, hy + 34, 22,
                                rgba(240, 100, 100));
        }
    } else {
        auto help = fonts_.regular.wrap(tr(Str::KeysHelp), 22, panel.w - 112, 2);
        const int textH = static_cast<int>(help.size()) * 26;
        const int helpY = reset.y + reset.h + (panel.y + panel.h - (reset.y + reset.h) - textH) / 2;
        for (size_t i = 0; i < help.size(); ++i) {
            int lw = fonts_.regular.measure(help[i], 22);
            fonts_.regular.draw(c, help[i], panel.x + (panel.w - lw) / 2, helpY + static_cast<int>(i) * 26, 22, kDim);
        }
    }
    c.fillRect({0, kH - 80, kW, 80}, kBg);  // its own hints over drawModal's
    if (capturing)
        drawHints(c, {{kIconCircle, tr(Str::Cancel)}});
    else if (resetOn)
        drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
    else
        drawHints(c, {{kIconCross, tr(Str::ChangeKey)}, {kIconSquare, tr(Str::ClearKey)}, {kIconCircle, tr(Str::Back)}});
}

void AppUi::drawColourPicker(Canvas& c) {
    c.fillRect({0, 0, kW, kH}, rgba(0, 0, 0, 160));
    constexpr int kPanelW = 1000, kPanelH = 540;
    Rect panel{(kW - kPanelW) / 2, (kH - kPanelH) / 2 - 20, kPanelW, kPanelH};
    c.fillRect({panel.x + 8, panel.y + 12, panel.w, panel.h}, rgba(0, 0, 0, 120), 26);  // shadow
    c.fillRect(panel, kPanel, 24);
    c.strokeRect(panel, rgba(255, 255, 255, 50), 2, 24);
    fonts_.bold.draw(c, tr(Str::LightBarColour), panel.x + 56, panel.y + 44, 40, kWhite);

    // The wheel: angle = hue, distance from the centre = saturation, at the
    // brightness chosen (its pixels kept until that changes).
    const int R = kWheelR, cx = panel.x + 56 + R, cy = panel.y + 120 + R;
    if (wheelValue_ != pickValue_ || wheel_.empty()) {
        wheel_.assign(static_cast<size_t>(4 * R * R), 0);
        for (int y = 0; y < 2 * R; ++y)
            for (int x = 0; x < 2 * R; ++x) {
                float u = (x + 0.5f - R) / R, v = (y + 0.5f - R) / R, d = std::hypot(u, v);
                if (d > 1.0f + 1.0f / R) continue;
                float h = std::atan2(v, u) / 6.2832f;
                Color col = hsvColour(h < 0 ? h + 1 : h, std::min(1.0f, d), pickValue_);
                // Edge coverage, for a smooth rim.
                uint32_t a = static_cast<uint32_t>(std::clamp((1.0f - d) * R + 0.5f, 0.0f, 1.0f) * 255);
                wheel_[static_cast<size_t>(y * 2 * R + x)] = (col & 0x00FFFFFF) | a << 24;
            }
        wheelValue_ = pickValue_;
    }
    Image wheelImg;
    wheelImg.w = 2 * R;
    wheelImg.h = 2 * R;
    wheelImg.opaque = false;
    wheelImg.px = wheel_;
    c.drawImage(wheelImg, cx - R, cy - R);
    float kx = cx + pickU_ * R, ky = cy + pickV_ * R;  // the cursor
    c.strokeArc(kx, ky, 15, 3, 0, 6.2832f, rgba(0, 0, 0, 160));
    c.strokeArc(kx, ky, 12, 3, 0, 6.2832f, kWhite);

    // The colour chosen, and the brightness under it.
    const int sx = panel.x + 56 + 2 * R + 80, sw = panel.x + panel.w - 56 - sx;
    Color chosen = pickerColour();
    c.fillRect({sx, cy - R + 10, sw, 170}, chosen, 20);
    c.strokeRect({sx, cy - R + 10, sw, 170}, rgba(255, 255, 255, 60), 2, 20);
    Rect bar{sx, cy + 30, sw, 18};
    float h = std::atan2(pickV_, pickU_) / 6.2832f, s = std::min(1.0f, std::hypot(pickU_, pickV_));
    c.gradientH(bar, hsvColour(h < 0 ? h + 1 : h, s, kMinValue), hsvColour(h < 0 ? h + 1 : h, s, 1));
    float mx = bar.x + (pickValue_ - kMinValue) / (1 - kMinValue) * bar.w;
    c.fillCircle(mx, bar.y + bar.h / 2.0f, 14, kWhite);
    c.fillCircle(mx, bar.y + bar.h / 2.0f, 9, chosen);
    // The help, a line per control (its parts are four spaces apart).
    std::string help = tr(Str::ColourPickerHelp);
    int hy = cy + 90;
    for (size_t start = 0; start < help.size();) {
        size_t gap = help.find("    ", start);
        std::string part = help.substr(start, gap == std::string::npos ? std::string::npos : gap - start);
        for (const auto& line : fonts_.regular.wrap(part, 22, sw, 2)) {
            fonts_.regular.draw(c, line, sx, hy, 22, kGray);
            hy += 32;
        }
        if (gap == std::string::npos) break;
        start = help.find_first_not_of(' ', gap);
        if (start == std::string::npos) break;
    }

    c.fillRect({0, kH - 80, kW, 80}, kBg);
    drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
}

void AppUi::drawUpdating(Canvas& c, uint64_t nowMs) {
    drawBackground(c);
    drawLogo(c, kW / 2.0f, 330, 56);
    drawCentered(c, fonts_.bold, trf(Str::UpdatingTo, updatingTo_), 440, 48, kWhite);
    drawCentered(c, fonts_.regular, updateStatus_, 520, 28, kGray);
    if (updateFraction_ >= 0) {
        constexpr int kBarW = 720;
        Rect bar{(kW - kBarW) / 2, 590, kBarW, 12};
        c.fillRect(bar, rgba(255, 255, 255, 40), 6);
        c.fillRect({bar.x, bar.y, static_cast<int>(kBarW * std::min(1.0f, updateFraction_)), bar.h}, kGreen, 6);
    } else {
        drawSpinner(c, kW / 2.0f, 610, 24, nowMs);
    }
}

void AppUi::drawSignOutHold(Canvas& c, uint64_t nowMs) {
    if (!signOutHoldStart_) return;
    float progress = std::min(1.0f, static_cast<float>(nowMs - signOutHoldStart_) / kSignOutHoldMs);
    int secondsLeft = static_cast<int>((kSignOutHoldMs - std::min<uint64_t>(kSignOutHoldMs, nowMs - signOutHoldStart_) + 999) / 1000);
    std::string text = trf(Str::SigningOutIn, std::to_string(secondsLeft));
    int tw = fonts_.semibold.measure(text, 28);
    Rect panel{(kW - (tw + 170)) / 2, kH - 250, tw + 170, 110};
    c.fillRect(panel, rgba(30, 30, 30, 240), 55);
    c.strokeRect(panel, rgba(255, 255, 255, 60), 2, 55);
    float cx = panel.x + 62, cy = panel.y + panel.h / 2.0f;
    c.strokeArc(cx, cy, 30, 6, 0, 6.2832f, rgba(255, 255, 255, 50));
    // Progress ring from 12 o'clock, clockwise, in red as it nears the end.
    Color ring = progress < 0.8f ? kWhite : rgba(255, 110, 110);
    if (progress > 0.01f) c.strokeArc(cx, cy, 30, 6, -1.5708f, 6.2832f * progress, ring);
    fonts_.bold.draw(c, std::to_string(secondsLeft), static_cast<int>(cx) - fonts_.bold.measure(std::to_string(secondsLeft), 26) / 2,
                     static_cast<int>(cy) - 16, 26, kWhite);
    fonts_.semibold.draw(c, text, panel.x + 120, panel.y + 38, 28, kWhite);
    animating_ = true;
}

void AppUi::drawGameSettings(Canvas& c) {
    if (s_gyroCalModalOpen) {
        if (tester_ == Tester::None && (s_gyroCalDoneTime == 0 || lastRender_ - s_gyroCalDoneTime > 400)) {
            s_gyroCalModalOpen = false;
            s_gyroCalibrator.reset();
        } else {
            renderGyroCalibrationModal(c, fonts_,
                [this](Canvas& cv, int w, int h, const std::string& t) { return drawModal(cv, w, h, t); },
                [this](Canvas& cv, const std::vector<std::pair<int, const char*>>& h) { drawHints(cv, h); },
                settings_, activeGameProfile_, gameSettingsOpen_, activeGameHasCustom_, lastRender_, dirty_, animating_);
            return;
        }
    }
    if (tester_ == Tester::Gyro) {
        if (gyroDialog_) {
            gyroDialog_->update(lastRender_);
            gyroDialog_->draw(c, fonts_, 0, 0, kW, kH);
            animating_ = true;
        }
        return;
    }
    if (tester_ == Tester::Sticks) {
        drawStickTester(c);
        return;
    }
    if (tester_ == Tester::Triggers) {
        drawTriggerTester(c);
        return;
    }
    if (tester_ == Tester::Keys) {
        drawKeysTester(c);
        return;
    }
    if (tester_ == Tester::Pad) {
        drawPadTester(c);
        return;
    }
    if (tester_ == Tester::Touchpad) {
        drawTouchpadTester(c);
        return;
    }
    std::string title = tr(Str::GameSettings);
    if (!detail_.name.empty()) {
        std::string full = title + "  \xE2\x80\xA2  " + detail_.name;
        if (fonts_.bold.measure(full, 40) <= 960) {
            title = full;
        } else {
            std::string cut = detail_.name;
            while (!cut.empty() && fonts_.bold.measure(title + "  \xE2\x80\xA2  " + cut + "...", 40) > 960) {
                utf8PopBack(cut);
            }
            title = title + "  \xE2\x80\xA2  " + cut + "...";
        }
    }
    constexpr int kModalW = 1140, kModalH = 960;
    const int kRowH = gameSettingsRowH(settings_.uiScale);
    constexpr int kGap = 4, kGroupGap = 7;
    // The rows caps_ allows; the panel loses the height of those it hides
    // (the same as ever with all of them, "Reset to default" or not).
    const auto rows = visibleGameSettingsRows(caps_, activeGameHasCustom_, activeGameMouseSupported_);
    const auto most = visibleGameSettingsRows(caps_, true, activeGameMouseSupported_), all = visibleGameSettingsRows(UiCaps{}, true, true);
    auto groups = [](const std::vector<SettingsRowPos>& v) {
        return static_cast<int>(std::count_if(v.begin(), v.end(), [](const SettingsRowPos& r) { return r.groupStart; }));
    };
    const int baseModalH = settings_.uiScale > 0
        ? std::min(970, 112 + static_cast<int>(most.size()) * (kRowH + kGap) + groups(most) * kGroupGap)
        : (kModalH - static_cast<int>(all.size() - most.size()) * (kRowH + kGap) - (groups(all) - groups(most)) * kGroupGap);
    Rect panel = drawModal(c, kModalW, baseModalH, title);
    int y = panel.y + 92;

    for (int pos = 0; pos < static_cast<int>(rows.size()); ++pos) {
        const int i = rows[static_cast<size_t>(pos)].row;
        if (rows[static_cast<size_t>(pos)].groupStart) y += kGroupGap;
        Rect r{panel.x + 50, y, panel.w - 100, kRowH};
        bool focused = (pos == gameSettingsRow_);
        c.fillRect(r, focused ? rgba(255, 255, 255, 36) : rgba(255, 255, 255, 14), 14);
        if (focused) c.strokeRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, kWhite, 2, 18);

        int ty = fonts_.semibold.centeredY(r.y, r.h, 26);

        if (i == 10) {
            const char* resetLabel = tr(Str::ResetToDefault);
            int tw = fonts_.semibold.measure(resetLabel, 26);
            fonts_.semibold.draw(c, resetLabel, r.x + (r.w - tw) / 2, ty, 26, focused ? kWhite : rgba(240, 100, 100));
            y += kRowH + kGap;
            continue;
        }

        const char* label = "";
        std::string value;

        switch (i) {
        case 0:
            label = tr(Str::Profile);
            value = tr(activeGameHasCustom_ ? Str::ProfileCustom : Str::ProfileDefault);
            break;
        case 1:
            label = tr(Str::MenuUpscaler);
            value = activeGameProfile_.upscaler == 3 ? tr(Str::UpscalerAiClean)
                  : activeGameProfile_.upscaler == 2 ? tr(Str::UpscalerFsrClean)
                  : activeGameProfile_.upscaler == 1 ? tr(Str::UpscalerAi)
                                                     : "FSR";
            break;
        case 2: {
            label = tr(Str::MenuSharpness);
            static constexpr Str kLevels[] = {Str::SharpOff, Str::SharpLow, Str::SharpMedium, Str::SharpHigh};
            value = tr(kLevels[std::clamp(activeGameProfile_.sharpness, 0, 3)]);
            break;
        }
        case 3: {
            label = tr(Str::MenuDeband);
            static constexpr Str kLevels[] = {Str::SharpOff, Str::SharpLow, Str::SharpHigh};
            value = activeGameProfile_.deband == 3 ? "Auto"
                                                   : tr(kLevels[std::clamp(activeGameProfile_.deband, 0, 2)]);
            break;
        }
        case 4:
            label = tr(Str::Resolution);
            value = activeGameProfile_.resolution == 1 ? "720p"
                  : activeGameProfile_.resolution == 4 ? "1080p HQ"
                  : activeGameProfile_.resolution == 2 ? tr(Str::ResBest)
                                                       : "1080p";
            break;
        case 5:
            label = tr(Str::Deadzone);
            value = (activeGameProfile_.deadzoneLeft == activeGameProfile_.deadzoneRight)
                  ? (std::to_string(activeGameProfile_.deadzoneLeft) + " %")
                  : (std::to_string(activeGameProfile_.deadzoneLeft) + "% / " + std::to_string(activeGameProfile_.deadzoneRight) + "%");
            break;
        case 6: {
            label = tr(Str::TriggerRumble);
            static constexpr Str kStrengths[] = {Str::Deactivated, Str::TriggerLight, Str::TriggerMedium,
                                                 Str::TriggerStrong, Str::TriggerMax};
            value = tr(kStrengths[std::clamp(activeGameProfile_.triggerStrength, 0, 4)]);
            break;
        }
        case 16: {
            label = tr(Str::AudioHaptics);
            static constexpr Str kHapticsLevels[] = {Str::Off, Str::SharpLow, Str::SharpMedium, Str::SharpHigh};
            value = tr(kHapticsLevels[std::clamp(activeGameProfile_.audioHaptics, 0, 3)]);
            break;
        }
        case 7:
            label = tr(Str::ConfirmButton);
            break;
        case 8:
            label = tr(Str::HighRefresh);
            value = tr(activeGameProfile_.highRefresh ? Str::HighRefreshOn : Str::Deactivated);
            break;
        case 9:
            label = tr(Str::KeyboardKeys);
            value = tr(activeGameProfile_.keyMap == input::defaultKeyMap() ? Str::ProfileDefault : Str::ProfileCustom);
            break;
        case 11:
            label = tr(Str::ControllerButtons);
            value = tr(activeGameProfile_.padMap == input::defaultPadMap() ? Str::ProfileDefault : Str::ProfileCustom);
            break;
        case 17:
            label = tr(Str::TouchpadShortcuts);
            value = tr(activeGameProfile_.touchpadShortcuts == input::defaultTouchpadShortcuts() ? Str::ProfileDefault : Str::ProfileCustom);
            break;
        case 12:
            label = tr(Str::Gyro);
            value = tr(activeGameProfile_.gyroMode == 1 ? Str::GyroAlways
                     : activeGameProfile_.gyroMode == 2 ? Str::GyroAiming
                     : activeGameProfile_.gyroMode == 3 ? Str::GyroSteering
                     : activeGameProfile_.gyroMode == 4 ? Str::GyroSteeringDrive
                     : Str::Off);
            if (activeGameProfile_.gyroMode != 0) {
                value += " (" + std::to_string(activeGameProfile_.gyroYawScale) + "% / " + std::to_string(activeGameProfile_.gyroPitchScale) + "%)";
            }
            break;
        case 13:
            label = tr(Str::TouchpadMouse);
            value = tr(activeGameProfile_.touchpadMouse ? Str::Activated : Str::Deactivated);
            break;
        case 14: {
            static const std::pair<const char*, const char*> kLocales[] = {
                {"", ""}, {"en-US", "English (US)"}, {"pt-BR", "Português (Brasil)"},
                {"es-ES", "Español"}, {"fr-FR", "Français"}, {"de-DE", "Deutsch"},
                {"it-IT", "Italiano"}, {"ja-JP", "日本語"}
            };
            label = tr(Str::GameLanguage);
            if (activeGameProfile_.locale.empty()) {
                value = tr(Str::ProfileDefault);
            } else {
                for (const auto& [code, name] : kLocales) {
                    if (activeGameProfile_.locale == code) {
                        value = name;
                        break;
                    }
                }
                if (value.empty()) value = activeGameProfile_.locale;
            }
            break;
        }
        case 15:
            label = tr(Str::VideoDecoder);
            value = activeGameProfile_.videoDecoder == 1 ? tr(Str::VideoDecoderSw) : tr(Str::VideoDecoderHw);
            break;
        case 18:
            label = tr(Str::SyncTrophies);
            value = tr(activeGameProfile_.syncTrophies ? Str::Activated : Str::Deactivated);
            break;
        default: break;
        }

        int labelEnd = fonts_.semibold.drawTruncated(c, label, r.x + 28, ty, 26, r.w / 2 + 80, kWhite);

        if (i == 7) {
            float cx = static_cast<float>(r.x + r.w - 50), cy = static_cast<float>(r.y + r.h / 2);
            if (focused) {
                fonts_.regular.draw(c, "\xE2\x80\xB9", static_cast<int>(cx) - 40, fonts_.regular.centeredY(r.y, r.h, 26), 26, kWhite);
                fonts_.regular.draw(c, "\xE2\x80\xBA", static_cast<int>(cx) + 28, fonts_.regular.centeredY(r.y, r.h, 26), 26, kWhite);
            }
            drawFaceButton(c, fonts_.bold, activeGameProfile_.circleConfirms ? kIconCircle : kIconCross, cx, cy, 16);
        } else {
            const bool hasSubmenu = (i == 5 || i == 6 || i == 9 || i == 11 || i == 17);
            const bool canCycle = (i != 9 && i != 11 && i != 17);
            int valueRight = r.x + r.w - 28;
            if (hasSubmenu) {
                const bool showPrompt = focused && (g_keyboardHints || input::hasGamepad());
                const int pillW = showPrompt ? 50 : 28;
                const int pillH = 24;
                const int pillX = r.x + r.w - 20 - pillW;
                const int pillY = r.y + (r.h - pillH) / 2;
                valueRight = pillX - 14;

                c.fillRect({pillX, pillY, pillW, pillH},
                           focused ? rgba(24, 28, 32) : rgba(255, 255, 255, 22), 6);
                c.strokeRect({pillX, pillY, pillW, pillH},
                             focused ? rgba(22, 163, 74) : rgba(255, 255, 255, 55), 1, 6);

                if (showPrompt) {
                    if (g_keyboardHints) {
                        fonts_.bold.draw(c, "OK", pillX + 6, fonts_.bold.centeredY(pillY, pillH, 11), 11, rgba(74, 222, 128));
                    } else {
                        drawFaceButton(c, fonts_.bold, circleConfirms_ ? kIconCircle : kIconCross,
                                       static_cast<float>(pillX + 14), static_cast<float>(pillY + pillH / 2), 8.0f);
                    }
                }
                const float acx = static_cast<float>(pillX + pillW - 12);
                const float acy = static_cast<float>(pillY + pillH / 2);
                const Color arrowCol = focused ? rgba(74, 222, 128) : rgba(215, 215, 215);
                c.line(acx - 2.0f, acy - 4.0f, acx + 2.5f, acy, 2.0f, arrowCol);
                c.line(acx + 2.5f, acy, acx - 2.0f, acy + 4.0f, 2.0f, arrowCol);
            }
            int maxValW = std::max(80, valueRight - labelEnd - 24);
            std::string disp = (focused && canCycle) ? ("\xE2\x80\xB9  " + value + "  \xE2\x80\xBA") : value;
            if (fonts_.regular.measure(disp, 26) > maxValW) disp = fonts_.regular.fit(disp, 26, maxValW);
            int vw = fonts_.regular.measure(disp, 26);
            fonts_.regular.draw(c, disp, valueRight - vw, fonts_.regular.centeredY(r.y, r.h, 26), 26,
                                focused ? kWhite : kGray);
        }

        y += kRowH + kGap;
    }
}

}  // namespace xc::ui
