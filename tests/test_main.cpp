// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Offline unit test runner for the portable core (no network).
#include "test_harness.h"
#include "platform/platform.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

int g_failures = 0;
void runGfnStoreSyncTests();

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
    // Isolate tests from the developer's real ~/.local/share/psbox profile & settings.
    std::filesystem::path isolatedDataDir;
    if (!std::getenv("XCLOUD_DATA_DIR") || !*std::getenv("XCLOUD_DATA_DIR")) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        isolatedDataDir = std::filesystem::temp_directory_path() /
                          ("psbox-unit-tests-" + std::to_string(stamp));
        std::error_code ec;
        std::filesystem::create_directories(isolatedDataDir, ec);
        const std::string dirStr = isolatedDataDir.string();
#ifdef _WIN32
        _putenv_s("XCLOUD_DATA_DIR", dirStr.c_str());
#else
        setenv("XCLOUD_DATA_DIR", dirStr.c_str(), 1);
#endif
    }
    auto cleanupIsolated = [&]() {
        if (!isolatedDataDir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(isolatedDataDir, ec);
        }
    };
    if (!xc::platform::init()) {
        cleanupIsolated();
        return 1;
    }
    std::string suiteFilter;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--suite") == 0) {
            suiteFilter = argv[i + 1];
            break;
        }
    }
    auto want = [&](const char* name) {
        return suiteFilter.empty() || suiteFilter == name;
    };
    if (want("core")) runCoreTests();
    if (want("auth")) runAuthTests();
    if (want("xcloud")) runXcloudTests();
    if (want("stream")) runStreamTests();
    if (want("media")) runMediaTests();
    if (want("input")) runInputTests();
    if (want("ui")) runUiTests();
    if (want("webui")) runWebUiTests();
    if (want("app")) runAppTests();
    if (want("loft")) runLoftTests();
    if (want("arcade")) runArcadeTests();
    if (want("gfn_sync")) runGfnStoreSyncTests();
    cleanupIsolated();
    if (g_failures) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("all tests passed\n");
    return 0;
}
