// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS native app entry point (org.psbox.cloudgaming).
#include "app/app_core.h"
#include "util/fs.h"

#include <SDL2/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

namespace {

std::string resolveAppDir(const char* argv0) {
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    std::string path;
    if (n > 0) {
        buf[n] = '\0';
        path = buf;
    } else if (argv0 && *argv0) {
        path = argv0;
    }
    // Executable lives at <appDir>/bin/psbox -> parent of bin/ is <appDir>.
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos) return ".";
    std::string binDir = path.substr(0, slash);
    const size_t parent = binDir.rfind('/');
    if (parent != std::string::npos && binDir.substr(parent + 1) == "bin") {
        return parent == 0 ? "/" : binDir.substr(0, parent);
    }
    return binDir;
}

bool isWritableDir(const std::string& dir) {
    xc::fs::makeDirs(dir);
    const std::string probe = dir + "/.write_test";
    FILE* f = std::fopen(probe.c_str(), "wb");
    if (!f) return false;
    std::fclose(f);
    std::remove(probe.c_str());
    return true;
}

std::string pickDataDir(const std::string& appDir) {
    const std::string candidates[] = {
        appDir + "/data",
        "/media/developer/psbox-data",
        "/tmp/psbox-data",
    };
    for (const auto& dir : candidates) {
        if (isWritableDir(dir)) return dir;
    }
    return appDir + "/data";
}

}  // namespace

int main(int argc, char* argv[]) {
    const std::string appDir = resolveAppDir(argc > 0 ? argv[0] : nullptr);
    const std::string dataDir = pickDataDir(appDir);
    const std::string assetsDir = appDir + "/assets";

    setenv("XCLOUD_DATA_DIR", dataDir.c_str(), 1);
    setenv("XCLOUD_ASSETS", assetsDir.c_str(), 1);
    setenv("XCLOUD_CA_BUNDLE", (assetsDir + "/cacert.pem").c_str(), 1);
    setenv("HOME", dataDir.c_str(), 1);

    const std::string bootLog = dataDir + "/psbox-webos.log";
    if (FILE* f = std::freopen(bootLog.c_str(), "a", stderr)) {
        (void)f;
        std::setvbuf(stderr, nullptr, _IOLBF, 0);
    }
    std::fprintf(stderr, "=== PSBox webOS starting (appDir=%s dataDir=%s) ===\n",
                 appDir.c_str(), dataDir.c_str());

    const int code = xc::app::runApp();
    std::fprintf(stderr, "=== PSBox webOS exiting (code=%d) ===\n", code);
    std::fflush(nullptr);
    std::_Exit(code);
}
