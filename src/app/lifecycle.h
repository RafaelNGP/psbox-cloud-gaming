// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Portable system lifecycle state tracker for console / OS background & SystemUI transitions.
#pragma once

#include <functional>

namespace xc::app {

struct LifecycleCallbacks {
    std::function<void()> pauseAudio;
    std::function<void()> resumeAudio;
    std::function<void(bool suspended)> setCrashSuspended;
    std::function<void()> enterBackground;
    std::function<void()> enterForeground;
};

class SystemLifecycleTracker {
public:
    SystemLifecycleTracker() = default;
    explicit SystemLifecycleTracker(LifecycleCallbacks callbacks);

    void setCallbacks(LifecycleCallbacks callbacks);

    void step(bool statusOk, bool systemUiOverlaid, bool inBackground, bool sawOnResumeEvent);

    bool hasFocus() const { return !inBackground_ && !systemUiOverlaid_; }
    bool inBackground() const { return inBackground_; }
    bool systemUiOverlaid() const { return systemUiOverlaid_; }

private:
    LifecycleCallbacks callbacks_;
    bool inBackground_ = false;
    bool systemUiOverlaid_ = false;
};

}  // namespace xc::app
