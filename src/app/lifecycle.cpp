// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "app/lifecycle.h"

#include <utility>

namespace xc::app {

SystemLifecycleTracker::SystemLifecycleTracker(LifecycleCallbacks callbacks)
    : callbacks_(std::move(callbacks)) {}

void SystemLifecycleTracker::setCallbacks(LifecycleCallbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void SystemLifecycleTracker::step(bool statusOk, bool systemUiOverlaid, bool inBackground, bool sawOnResumeEvent) {
    if (statusOk) {
        systemUiOverlaid_ = systemUiOverlaid;
        if (!inBackground_ && inBackground) {
            inBackground_ = true;
            if (callbacks_.setCrashSuspended) callbacks_.setCrashSuspended(true);
            if (callbacks_.pauseAudio) callbacks_.pauseAudio();
            if (callbacks_.enterBackground) callbacks_.enterBackground();
            return;
        }
        if (inBackground_ && !inBackground) {
            inBackground_ = false;
            if (callbacks_.setCrashSuspended) callbacks_.setCrashSuspended(false);
            if (callbacks_.resumeAudio) callbacks_.resumeAudio();
            if (callbacks_.enterForeground) callbacks_.enterForeground();
            return;
        }
        if (!inBackground_ && !inBackground && sawOnResumeEvent) {
            if (callbacks_.pauseAudio) callbacks_.pauseAudio();
            if (callbacks_.resumeAudio) callbacks_.resumeAudio();
            if (callbacks_.setCrashSuspended) callbacks_.setCrashSuspended(false);
            if (callbacks_.enterForeground) callbacks_.enterForeground();
            return;
        }
        return;
    }

    if (sawOnResumeEvent) {
        if (inBackground_) {
            inBackground_ = false;
            if (callbacks_.setCrashSuspended) callbacks_.setCrashSuspended(false);
            if (callbacks_.resumeAudio) callbacks_.resumeAudio();
            if (callbacks_.enterForeground) callbacks_.enterForeground();
        } else {
            if (callbacks_.pauseAudio) callbacks_.pauseAudio();
            if (callbacks_.resumeAudio) callbacks_.resumeAudio();
            if (callbacks_.setCrashSuspended) callbacks_.setCrashSuspended(false);
            if (callbacks_.enterForeground) callbacks_.enterForeground();
        }
    }
}

}  // namespace xc::app
