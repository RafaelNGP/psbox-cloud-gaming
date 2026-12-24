// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "app/shell.h"

#include "app/app_core.h"
#include "app/autoplay.h"
#include "app/crash_guard.h"
#include "app/lifecycle.h"
#include "app/updater.h"
#include "display/display.h"
#include "media/audio_out.h"
#include "platform/platform.h"
#include "platform/ps4/exit_ps4.h"
#include "platform/toasts.h"
#include "ui/strings.h"
#include "util/log.h"

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

// <orbis/SystemService.h> declares sceSystemServiceGetStatus() and
// sceSystemServiceReceiveEvent() with zero arguments, which conflicts with
// their real SysV ABI signatures; declare them directly instead.
struct SceSystemServiceEvent {
    int32_t eventType;
    char param[8192];
};

struct SceSystemServiceStatus {
    int32_t eventNum;
    bool isSystemUiOverlaid;
    bool isInBackgroundExecution;
    bool isCpuMode7CpuNormal;
    bool isGameLiveStreamingOnAir;
    bool isOutOfVrPlayArea;
    uint8_t reserved[128];
};

static_assert(sizeof(bool) == 1, "PS4 SysV ABI expects 1-byte bool");

extern "C" {
int sceSystemServiceHideSplashScreen(void);
int32_t sceSystemServiceReceiveEvent(SceSystemServiceEvent* event);
int32_t sceSystemServiceGetStatus(SceSystemServiceStatus* status);
}

namespace {
constexpr int32_t kSceSystemServiceEventOnResume = 0x10000000;
constexpr int32_t kSceSystemServiceErrorNoEvent = static_cast<int32_t>(0x80A10004u);
constexpr int kMaxSystemServiceEventsPerPump = 16;

volatile std::sig_atomic_t g_shutdownSignal = 0;

void onSignal(int sig) {
    g_shutdownSignal = sig;
}

void installSignalHandlers() {
    struct sigaction sa {};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGHUP, &sa, nullptr);
    std::signal(SIGPIPE, SIG_IGN);
}

xc::app::SystemLifecycleTracker& lifecycleTracker() {
    static xc::app::SystemLifecycleTracker tracker({
        []() { xc::media::audioPause(); },
        []() { xc::media::audioResume(); },
        [](bool suspended) { xc::app::crash::setSuspended(suspended); },
        []() { xc::app::onEnteredBackground(); },
        []() { xc::app::onEnteredForeground(); },
    });
    return tracker;
}
}  // namespace

namespace xc::app::shell {

void beforeSettings() {
    installSignalHandlers();
    platform::enableToasts(true);
    if (recoverUpdate(platform::appDir())) platform::restartApp();
    importStoreLeftovers(platform::dataDir(), "/data/pkg/previous/PSBX00001");
}

void beforeDisplay(const Settings&) {
    sceSystemServiceHideSplashScreen();
}

bool afterDisplay(bool) { return true; }

std::vector<std::string> iconFontPaths() {
    return {"/system/common/font/PS4Icon.ttf",
            "/system/common/font2/PS4Icon.ttf",
            "/system_ex/common_ex/font2/PS4Icon.ttf"};
}

bool pumpEvents() {
    if (g_shutdownSignal != 0) {
        XC_LOGI("shell: received signal %d, initiating graceful shutdown", static_cast<int>(g_shutdownSignal));
        return false;
    }

    SceSystemServiceStatus status{};
    const int32_t statusRc = sceSystemServiceGetStatus(&status);
    const bool statusOk = (statusRc == 0);

    bool sawOnResume = false;
    for (int i = 0; i < kMaxSystemServiceEventsPerPump; ++i) {
        SceSystemServiceEvent ev{};
        const int32_t evRc = sceSystemServiceReceiveEvent(&ev);
        if (evRc == 0) {
            if (ev.eventType == kSceSystemServiceEventOnResume) {
                XC_LOGI("shell: sceSystemServiceReceiveEvent ON_RESUME");
                sawOnResume = true;
            }
            continue;
        }
        if (evRc == kSceSystemServiceErrorNoEvent || evRc < 0) {
            break;
        }
    }

    lifecycleTracker().step(statusOk, status.isSystemUiOverlaid, status.isInBackgroundExecution, sawOnResume);
    return true;
}
bool hasFocus() { return lifecycleTracker().hasFocus(); }
bool canSelfUpdate() { return true; }
void beforeShutdown() {}
Caps caps() {
    Caps c;
    c.console = true;
    c.openUrl = false;
    c.selfUpdate = true;
    c.window = false;
    return c;
}
void setFullscreen(bool) {}
bool fullscreenSwitched(bool&) { return false; }
bool openUrl(const std::string&) { return false; }
bool setClipboardText(const std::string&) { return false; }
bool setTextInput(bool) { return false; }
std::string takeTextInput() { return {}; }
void setMouseHandler(std::function<void(const MouseEvent&)>) {}
void setTouchHandler(std::function<void(const TouchEvent&)>) {}
void setTextInputArea(int, int, int, int) {}
bool cursorMetrics(float&, float&) { return false; }
void setCursorImage(const uint32_t*, int, int, int, const uint32_t*, int, int) {}
void setCursorVisible(bool) {}

bool isInstalledCopy(const std::string& dir) {
    struct stat here {}, running {};
    return ::stat((dir + "/eboot.bin").c_str(), &here) == 0 && ::stat("/app0/eboot.bin", &running) == 0 &&
           here.st_ino == running.st_ino;
}

void restartOrExit() {
    if (!g_autoplay.noRestart) platform::restartApp();
    platform::notify(ui::tr(ui::Str::UpdateReopen), "update installed, restart failed: closing");
    platform::sleepMs(2000);
    platform::ps4::exitTitle(0);
}

}  // namespace xc::app::shell
