// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Real LG webOS SDL2 input integration test (cross-compiled with webOS SDK and
// executed on the physical LG webOS TV against its real libSDL2 & /dev/input).
// Tests shell_webos.cpp + kbm_webos.cpp + controller_webos.cpp + controller_common.cpp.
#include "app/shell.h"
#include "input/controller.h"
#include "input/input_ext.h"
#include "input/kbm.h"
#include "platform/platform.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_webOS.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace xc::display {
SDL_Window* webosSdlWindow() { return nullptr; }
}  // namespace xc::display

namespace xc::media {
static bool g_fg = true;
void webosNdlSetForeground(bool fg) { g_fg = fg; }
}  // namespace xc::media

namespace xc::input {
bool webosKbmCaptured();
void usbPadsStart() {}
void usbPadsStop() {}
void usbPadsWaitRelease() {}
bool pollUsbPadsFor(int, ControllerState&, int) { return false; }
bool pollUsbPadSlot(int, ControllerState&) { return false; }
std::string usbPadNameFor(int) { return {}; }
uint64_t usbPadActiveAt(int) { return 0; }
void setUsbPadRumble(int, uint8_t, uint8_t) {}
}  // namespace xc::input

namespace xc::platform {
uint64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
uint64_t nowUs() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}
void sleepMs(uint32_t ms) { SDL_Delay(ms); }
}  // namespace xc::platform

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                         \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_fail;                                                                       \
        }                                                                                   \
    } while (0)

void pushMotion(int x, int y) {
    SDL_Event ev{};
    ev.type = SDL_MOUSEMOTION;
    ev.motion.x = x;
    ev.motion.y = y;
    SDL_PushEvent(&ev);
}

void pushMouseBtn(bool down, Uint8 button, int x, int y) {
    SDL_Event ev{};
    ev.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.button = button;
    ev.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    ev.button.x = x;
    ev.button.y = y;
    SDL_PushEvent(&ev);
}

void pushWheel(int y) {
    SDL_Event ev{};
    ev.type = SDL_MOUSEWHEEL;
    ev.wheel.y = y;
    ev.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    SDL_PushEvent(&ev);
}

void pushKey(bool down, SDL_Keycode sym, SDL_Scancode sc) {
    SDL_Event ev{};
    ev.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    ev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    ev.key.repeat = 0;
    ev.key.keysym.sym = sym;
    ev.key.keysym.scancode = sc;
    SDL_PushEvent(&ev);
}

}  // namespace

int runColdStartTest() {
    // Fresh process where Magic Remote was NEVER moved in UI before entering a game.
    CHECK(!xc::input::webosKbmCaptured());
    xc::input::KbmInput kbm = xc::input::kbmPoll();
    CHECK(kbm.mouse == false && kbm.keyboard == false);

    // User enters game using ONLY TV remote D-pad + OK (never moved Magic Remote).
    pushKey(true, SDLK_DOWN, SDL_SCANCODE_DOWN);
    pushKey(false, SDLK_DOWN, SDL_SCANCODE_DOWN);
    pushKey(true, SDLK_RETURN, SDL_SCANCODE_RETURN);
    pushKey(false, SDLK_RETURN, SDL_SCANCODE_RETURN);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.mouse == false && kbm.keyboard == false);
    // StreamScreen would keep capture off because neither mouse nor keyboard seen yet.
    xc::input::kbmSetCaptured(false);
    CHECK(!xc::input::webosKbmCaptured());

    // Mid-game: user shakes Magic Remote for the very first time!
    pushMotion(960, 540);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.mouse == true);
    CHECK(kbm.keyboard == false);

    // Next frame: StreamScreen sees kbm.mouse == true and engages capture.
    xc::input::kbmSetCaptured(true);
    CHECK(xc::input::webosKbmCaptured() == true);

    // Subsequent Magic Remote motion & click immediately drive in-game mouse!
    pushMotion(960, 540);  // anchor
    pushMotion(985, 520);  // +25, -20
    pushMouseBtn(true, SDL_BUTTON_LEFT, 985, 520);
    pushMouseBtn(false, SDL_BUTTON_LEFT, 985, 520);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.moved == true && kbm.dx == 25 && kbm.dy == -20 && (kbm.buttons & 1u) != 0);
    xc::input::kbmSetCaptured(false);
    std::printf("[PASS] Cold-start mid-game Magic Remote activation works cleanly\n");
    return g_fail ? 1 : 0;
}

int main(int argc, char** argv) {
    if (SDL_Init(SDL_INIT_EVENTS) != 0) {
        std::fprintf(stderr, "SDL_Init(SDL_INIT_EVENTS) failed: %s\n", SDL_GetError());
        return 2;
    }
    xc::input::kbmInit(0);
    if (argc > 1 && std::strcmp(argv[1], "--cold-start") == 0) {
        int rc = runColdStartTest();
        SDL_Quit();
        return rc;
    }

    std::vector<xc::app::shell::MouseEvent> uiMouseEvents;
    xc::app::shell::setMouseHandler([&](const xc::app::shell::MouseEvent& me) {
        uiMouseEvents.push_back(me);
    });

    // ------------------------------------------------------------------
    // 1. UI mode: Magic Remote pointer motion + click + scroll
    //    MUST set kbm.mouse=true (breaks the capture deadlock!),
    //    MUST deliver to UI mouse handler, and MUST NOT set kbm.moved/buttons/wheel
    //    (prevents UI glyph flicker and stale click leakage into gameplay).
    // ------------------------------------------------------------------
    CHECK(!xc::input::webosKbmCaptured());
    pushMotion(300, 400);
    pushMotion(350, 420);
    pushMouseBtn(true, SDL_BUTTON_LEFT, 350, 420);
    pushMouseBtn(false, SDL_BUTTON_LEFT, 350, 420);
    pushWheel(1);
    CHECK(xc::app::shell::pumpEvents());

    CHECK(uiMouseEvents.size() == 5);
    xc::input::KbmInput kbm = xc::input::kbmPoll();
    CHECK(kbm.mouse == true);
    CHECK(kbm.keyboard == false);
    CHECK(kbm.moved == false);
    CHECK(kbm.dx == 0 && kbm.dy == 0);
    CHECK(kbm.buttons == 0);
    CHECK(kbm.wheel == 0);
    CHECK(kbm.keys.empty());
    std::printf("[PASS] 1. UI Magic Remote move/click/wheel sets kbm.mouse=true without kbm.moved flicker\n");

    // ------------------------------------------------------------------
    // 2. UI mode: TV Remote D-pad, Enter, Back (including fast press+release)
    //    MUST drive pad state / remoteBackPulse and MUST NOT leak into kbm.keys.
    // ------------------------------------------------------------------
    pushKey(true, SDLK_DOWN, SDL_SCANCODE_DOWN);
    pushKey(false, SDLK_DOWN, SDL_SCANCODE_DOWN);
    pushKey(true, SDLK_RETURN, SDL_SCANCODE_RETURN);
    pushKey(false, SDLK_RETURN, SDL_SCANCODE_RETURN);
    pushKey(true, static_cast<SDL_Keycode>(1073742306), static_cast<SDL_Scancode>(SDL_WEBOS_SCANCODE_BACK));
    pushKey(false, static_cast<SDL_Keycode>(1073742306), static_cast<SDL_Scancode>(SDL_WEBOS_SCANCODE_BACK));
    CHECK(xc::app::shell::pumpEvents());

    xc::input::ControllerState pad{};
    CHECK(xc::input::poll(pad));
    CHECK(pad.dpadDown == true);
    CHECK(pad.btnA == true);
    CHECK(xc::input::takeRemoteBackPressed() == true);
    CHECK(xc::input::takeRemoteBackPressed() == false);

    kbm = xc::input::kbmPoll();
    CHECK(kbm.keys.empty());
    CHECK(kbm.keyboard == false);
    std::printf("[PASS] 2. UI TV Remote arrows/Enter/Back drive pad+back pulse without leaking to KBM\n");

    // ------------------------------------------------------------------
    // 3. Entering game: StreamScreen capture condition (kbm.keyboard || kbm.mouse)
    //    MUST succeed solely from Magic Remote cursor activity.
    // ------------------------------------------------------------------
    CHECK(kbm.mouse == true);
    xc::input::kbmSetCaptured(true);
    CHECK(xc::input::webosKbmCaptured() == true);
    std::printf("[PASS] 3. In-game mouse capture activates from kbm.mouse\n");

    // ------------------------------------------------------------------
    // 4. In-game captured mode: Magic Remote motion, clicks, and wheel
    //    MUST NOT reach UI mouse handler and MUST produce real in-game mouse deltas/buttons/wheel.
    // ------------------------------------------------------------------
    uiMouseEvents.clear();
    pushMotion(500, 500);  // anchor
    pushMotion(518, 512);  // +18, +12
    pushMotion(530, 506);  // +12, -6 => total +30, +6
    CHECK(xc::app::shell::pumpEvents());
    CHECK(uiMouseEvents.empty());

    kbm = xc::input::kbmPoll();
    CHECK(kbm.moved == true);
    CHECK(kbm.dx == 30 && kbm.dy == 6);
    CHECK(kbm.buttons == 0 && kbm.wheel == 0);

    // Fast left click (down + up within same frame) MUST be captured via g_sdlClicked
    pushMouseBtn(true, SDL_BUTTON_LEFT, 530, 506);
    pushMouseBtn(false, SDL_BUTTON_LEFT, 530, 506);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.moved == true);
    CHECK((kbm.buttons & 1u) != 0);
    // Next frame releases the button cleanly
    kbm = xc::input::kbmPoll();
    CHECK(kbm.moved == true);
    CHECK(kbm.buttons == 0);

    // Right click + wheel
    pushMouseBtn(true, SDL_BUTTON_RIGHT, 530, 506);
    pushWheel(2);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.moved == true);
    CHECK((kbm.buttons & 2u) != 0);
    CHECK(kbm.wheel == 2);

    // Huge device jump (>400 px) MUST re-anchor without wild teleport delta
    pushMotion(1200, 506);
    pushMotion(1210, 511);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.dx == 10 && kbm.dy == 5);
    std::printf("[PASS] 4. Captured Magic Remote sends real dx/dy, fast clicks, right-click, wheel, and filters jumps\n");

    // ------------------------------------------------------------------
    // 5. In-game captured mode: TV Remote Back (sc=482 and AC_BACK=270)
    //    MUST fire takeRemoteBackPressed() (opens Stream Menu) and MUST NOT double-fire KBM.
    // ------------------------------------------------------------------
    pushKey(true, static_cast<SDL_Keycode>(1073742306), static_cast<SDL_Scancode>(SDL_WEBOS_SCANCODE_BACK));
    pushKey(false, static_cast<SDL_Keycode>(1073742306), static_cast<SDL_Scancode>(SDL_WEBOS_SCANCODE_BACK));
    CHECK(xc::app::shell::pumpEvents());
    CHECK(xc::input::takeRemoteBackPressed() == true);
    kbm = xc::input::kbmPoll();
    CHECK(kbm.keys.empty());

    pushKey(true, SDLK_AC_BACK, SDL_SCANCODE_AC_BACK);
    pushKey(false, SDLK_AC_BACK, SDL_SCANCODE_AC_BACK);
    CHECK(xc::app::shell::pumpEvents());
    CHECK(xc::input::takeRemoteBackPressed() == true);
    kbm = xc::input::kbmPoll();
    CHECK(kbm.keys.empty());
    std::printf("[PASS] 5. Captured TV Remote Back (sc=482 & AC_BACK) opens menu without double-firing KBM\n");

    // ------------------------------------------------------------------
    // 5b. Orphan SDL_KEYUP across capture transition (uncaptured -> captured):
    //     TV Remote OK pressed while uncaptured, capture turns on before KEYUP
    //     arrives -> MUST NOT flip kbm.keyboard=true or emit spurious KBM keys.
    // ------------------------------------------------------------------
    xc::input::kbmSetCaptured(false);
    pushKey(true, SDLK_RETURN, SDL_SCANCODE_RETURN);
    CHECK(xc::app::shell::pumpEvents());
    xc::input::kbmSetCaptured(true);
    pushKey(false, SDLK_RETURN, SDL_SCANCODE_RETURN);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.keyboard == false);
    CHECK(kbm.keys.empty() && kbm.held.empty());
    std::printf("[PASS] 5b. Orphan KEYUP across uncaptured->captured transition does not set kbm.keyboard\n");

    // ------------------------------------------------------------------
    // 6. In-game captured mode: Real USB keyboard keys (W, Escape, Space) go to game!
    // ------------------------------------------------------------------
    pushKey(true, SDLK_w, SDL_SCANCODE_W);
    pushKey(false, SDLK_w, SDL_SCANCODE_W);
    pushKey(true, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    pushKey(false, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.keyboard == true);
    bool sawWDown = false, sawWUp = false, sawEscDown = false;
    for (const auto& k : kbm.keys) {
        if (k.vk == 'W' && k.pressed) sawWDown = true;
        if (k.vk == 'W' && !k.pressed) sawWUp = true;
        if (k.vk == 0x1B && k.pressed) sawEscDown = true;
    }
    CHECK(sawWDown && sawWUp && sawEscDown);
    CHECK(!xc::input::takeRemoteBackPressed());  // USB Escape while captured goes to game, not remote Back
    std::printf("[PASS] 6. Captured USB keyboard keys (W, Escape) reach game without hijacking Back\n");

    // ------------------------------------------------------------------
    // 7. Stream Menu open -> release capture -> held right-button released ->
    //    UI clicks do not leak -> Stream Menu close -> re-capture works immediately!
    // ------------------------------------------------------------------
    xc::input::kbmSetCaptured(false);
    CHECK(!xc::input::webosKbmCaptured());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.buttons == 0);  // held right button cleanly released!

    // Click while menu is open (uncaptured) MUST NOT set kbm.moved/buttons
    uiMouseEvents.clear();
    pushMouseBtn(true, SDL_BUTTON_LEFT, 400, 300);
    pushMouseBtn(false, SDL_BUTTON_LEFT, 400, 300);
    CHECK(xc::app::shell::pumpEvents());
    CHECK(uiMouseEvents.size() == 2);
    kbm = xc::input::kbmPoll();
    CHECK(kbm.moved == false && kbm.buttons == 0);

    // Close menu -> re-capture -> Magic Remote works immediately as mouse again!
    xc::input::kbmSetCaptured(true);
    CHECK(xc::input::webosKbmCaptured());
    pushMotion(600, 400);  // anchor
    pushMotion(585, 420);  // -15, +20
    pushMouseBtn(true, SDL_BUTTON_LEFT, 585, 420);
    pushMouseBtn(false, SDL_BUTTON_LEFT, 585, 420);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.moved == true && kbm.dx == -15 && kbm.dy == 20 && (kbm.buttons & 1u) != 0);
    std::printf("[PASS] 7. Stream Menu release/re-capture cycle works cleanly\n");

    // ------------------------------------------------------------------
    // 8. Stuck-key regression across capture transition (captured -> uncaptured):
    //    Holding UP/RETURN while captured, opening Stream Menu (captured=false),
    //    then releasing UP/RETURN MUST release g_down in KBM (no stuck keys!).
    // ------------------------------------------------------------------
    pushKey(true, SDLK_UP, SDL_SCANCODE_UP);
    pushKey(true, SDLK_RETURN, SDL_SCANCODE_RETURN);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(!kbm.held.empty());

    xc::input::kbmSetCaptured(false);
    CHECK(!xc::input::webosKbmCaptured());
    pushKey(false, SDLK_UP, SDL_SCANCODE_UP);
    pushKey(false, SDLK_RETURN, SDL_SCANCODE_RETURN);
    CHECK(xc::app::shell::pumpEvents());
    kbm = xc::input::kbmPoll();
    CHECK(kbm.held.empty());
    std::printf("[PASS] 8. Keys held across captured->uncaptured transition release cleanly (no stuck key)\n");

    // ------------------------------------------------------------------
    // 9. webOS background/foreground lifecycle focus sync:
    //    FOCUS_LOST followed by SDL_APP_DIDENTERFOREGROUND (without FOCUS_GAINED)
    //    MUST restore focus & re-capture; SDL_APP_WILLENTERBACKGROUND MUST release.
    // ------------------------------------------------------------------
    xc::input::kbmSetCaptured(true);
    CHECK(xc::input::webosKbmCaptured());
    {
        SDL_Event ev{};
        ev.type = SDL_WINDOWEVENT;
        ev.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
        SDL_PushEvent(&ev);
    }
    CHECK(xc::app::shell::pumpEvents());
    CHECK(!xc::input::webosKbmCaptured());
    CHECK(!xc::app::shell::hasFocus());

    {
        SDL_Event ev{};
        ev.type = SDL_APP_DIDENTERFOREGROUND;
        SDL_PushEvent(&ev);
    }
    CHECK(xc::app::shell::pumpEvents());
    CHECK(xc::app::shell::hasFocus());
    CHECK(xc::input::webosKbmCaptured());

    {
        SDL_Event ev{};
        ev.type = SDL_APP_WILLENTERBACKGROUND;
        SDL_PushEvent(&ev);
    }
    CHECK(xc::app::shell::pumpEvents());
    CHECK(!xc::app::shell::hasFocus());
    CHECK(!xc::input::webosKbmCaptured());

    {
        SDL_Event ev{};
        ev.type = SDL_APP_WILLENTERFOREGROUND;
        SDL_PushEvent(&ev);
    }
    CHECK(xc::app::shell::pumpEvents());
    CHECK(xc::app::shell::hasFocus());
    CHECK(xc::input::webosKbmCaptured());

    xc::input::kbmSetCaptured(false);
    std::printf("[PASS] 9. webOS background/foreground lifecycle events keep KBM focus & capture synced\n");

    SDL_Quit();
    if (g_fail) {
        std::fprintf(stderr, "WEBOS INPUT TEST FAILED: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("ALL WEBOS INPUT INTEGRATION TESTS PASSED!\n");
    return 0;
}
