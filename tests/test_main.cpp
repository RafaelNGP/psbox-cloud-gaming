// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Offline unit test runner for the portable core (no network).
#include "test_harness.h"
#include "platform/platform.h"

int g_failures = 0;

int main() {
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
    if (g_failures) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("all tests passed\n");
    return 0;
}
