// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Offline unit test runner for the portable core (no network).
#include "test_harness.h"
#include "platform/platform.h"

#include <cstring>

int g_failures = 0;

#ifdef _WIN32
int runCrashGuardSehChild(const char* markerPath);
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
    if (argc >= 3 && std::strcmp(argv[1], "--seh-crash-child") == 0) {
        return runCrashGuardSehChild(argv[2]);
    }
#else
    (void)argc;
    (void)argv;
#endif
    if (!xc::platform::init()) return 1;
    runCoreTests();
    runAuthTests();
    runXcloudTests();
    runStreamTests();
    runMediaTests();
    runInputTests();
    runUiTests();
    runWebUiTests();
    runAppTests();
    runLoftTests();
    runArcadeTests();
    if (g_failures) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("all tests passed\n");
    return 0;
}
