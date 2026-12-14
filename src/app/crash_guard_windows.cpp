// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "app/crash_guard.h"

#include "platform/platform.h"
#include "util/log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <thread>

namespace xc::app::crash {

using detail::appendStr;

namespace {

char g_marker[512] = {};
char g_stage[96] = "starting";
std::atomic<uint64_t> g_beat{0};
LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter = nullptr;

bool equalsIgnoreCase(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        unsigned char ca = static_cast<unsigned char>(*a++);
        unsigned char cb = static_cast<unsigned char>(*b++);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + ('a' - 'A'));
        if (ca != cb) return false;
    }
    return *a == 0 && *b == 0;
}

void writeMarker(const char* kind, const char* crashLine = nullptr) {
    if (!g_marker[0]) return;
    HANDLE hFile = CreateFileA(g_marker, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;
    auto put = [hFile](const char* s) {
        if (!s) return;
        DWORD written = 0;
        WriteFile(hFile, s, static_cast<DWORD>(std::strlen(s)), &written, nullptr);
    };
    put(kind);
    put("\n");
    put(g_stage);
    put("\n");
    if (crashLine && crashLine[0]) {
        put(crashLine);
        put("\n");
    }
    CloseHandle(hFile);
}

const char* exceptionName(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "EXCEPTION_ACCESS_VIOLATION";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case EXCEPTION_STACK_OVERFLOW: return "EXCEPTION_STACK_OVERFLOW";
    default: return "EXCEPTION";
    }
}

LONG WINAPI topLevelFilter(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;

    // Ignore non-fatal / debug exceptions
    if (code == 0xE06D7363 /* C++ exception */ || code == DBG_PRINTEXCEPTION_C) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    char kind[64];
    size_t klen = 0;
    kind[0] = 0;
    appendStr(kind, sizeof kind, klen, "signal 11 (");
    appendStr(kind, sizeof kind, klen, exceptionName(code));
    appendStr(kind, sizeof kind, klen, ")");

    uintptr_t pc = 0;
    uintptr_t faultAddr = 0;
    if (ep->ContextRecord) {
#if defined(_M_X64) || defined(__x86_64__)
        pc = ep->ContextRecord->Rip;
#elif defined(_M_IX86) || defined(__i386__)
        pc = ep->ContextRecord->Eip;
#endif
    }
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        faultAddr = ep->ExceptionRecord->ExceptionInformation[1];
    }

    char modName[128] = {};
    uintptr_t modBase = 0;
    const bool modOk = resolveModuleForPc(pc, modName, sizeof(modName), modBase);

    char crashLine[512];
    size_t clen = formatWinCrashLine(
        crashLine, sizeof(crashLine), exceptionName(code), pc,
        modOk ? modName : nullptr, modBase, faultAddr);

    void* btFrames[6] = {};
    USHORT btCount = RtlCaptureStackBackTrace(1, 6, btFrames, nullptr);
    bool hasBt = false;
    for (USHORT i = 0; i < btCount; ++i) {
        uintptr_t ret = reinterpret_cast<uintptr_t>(btFrames[i]);
        if (ret == 0) break;
        uintptr_t btPc = ret - 1;
        char btMod[128] = {};
        uintptr_t btBase = 0;
        const bool btOk = resolveModuleForPc(btPc, btMod, sizeof(btMod), btBase);
        if (!appendBacktraceFrame(crashLine, sizeof(crashLine), clen, hasBt, btPc,
                                  btOk ? btMod : nullptr, btBase)) {
            break;
        }
    }

    writeMarker(kind, crashLine);

    if (g_prevFilter) return g_prevFilter(ep);
    return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

bool resolveModuleForPc(uintptr_t pc, char* modName, size_t modCap, uintptr_t& modBase) {
    modBase = 0;
    if (modName && modCap > 0) modName[0] = 0;
    if (pc == 0 || !modName || modCap == 0) return false;

    HMODULE hMod = nullptr;
    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(pc), &hMod) ||
        !hMod) {
        return false;
    }

    uintptr_t base = reinterpret_cast<uintptr_t>(hMod);
    if (pc < base) return false;

    char path[MAX_PATH * 2] = {};
    DWORD n = GetModuleFileNameA(hMod, path, static_cast<DWORD>(sizeof(path)));
    if (n == 0 || n >= sizeof(path)) {
        if (hMod == GetModuleHandleA(nullptr)) {
            size_t len = 0;
            appendStr(modName, modCap, len, "psbox");
            if (modName[0] == 0) return false;
            modBase = base;
            return true;
        }
        return false;
    }
    path[n] = 0;

    const char* baseName = moduleBasename(path);
    if (!baseName || !baseName[0]) return false;

    const char* outName = baseName;
    if (hMod == GetModuleHandleA(nullptr) && equalsIgnoreCase(baseName, "psbox.exe")) {
        outName = "psbox";
    }

    size_t len = 0;
    appendStr(modName, modCap, len, outName);
    if (modName[0] == 0) return false;
    modBase = base;
    return true;
}

void install(const std::string& markerPath) {
    std::strncpy(g_marker, markerPath.c_str(), sizeof g_marker - 1);
    g_marker[sizeof g_marker - 1] = 0;

    g_prevFilter = SetUnhandledExceptionFilter(topLevelFilter);

    std::set_terminate([] {
#if defined(_MSC_VER)
        uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
#else
        uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
#endif
        uintptr_t pc = caller ? caller - 1 : 0;
        char modName[128] = {};
        uintptr_t modBase = 0;
        const bool modOk = resolveModuleForPc(pc, modName, sizeof(modName), modBase);

        char crashLine[256];
        size_t clen = formatWinCrashLine(
            crashLine, sizeof(crashLine), "terminate", pc,
            modOk ? modName : nullptr, modBase, 0);
        if (auto ep = std::current_exception()) {
            try {
                std::rethrow_exception(ep);
            } catch (const std::exception& e) {
                appendStr(crashLine, sizeof crashLine, clen, " what=");
                appendStr(crashLine, sizeof crashLine, clen, e.what());
            } catch (...) {
                appendStr(crashLine, sizeof crashLine, clen, " what=<non-std>");
            }
        }
        writeMarker("uncaught exception", crashLine);
        std::abort();
    });
}

void setStage(const char* stage) {
    char tmp[sizeof g_stage];
    std::strncpy(tmp, stage, sizeof tmp - 1);
    tmp[sizeof tmp - 1] = 0;
    std::memcpy(g_stage, tmp, sizeof tmp);
}

static std::atomic<bool> g_suspended{false};

void heartbeat() { g_beat = platform::nowMs(); }

void setSuspended(bool suspended) {
    g_suspended.store(suspended, std::memory_order_relaxed);
    if (!suspended) heartbeat();
}

bool isSuspended() {
    return g_suspended.load(std::memory_order_relaxed);
}

void startWatchdog(uint32_t stallMs) {
    heartbeat();
    std::thread([stallMs] {
        bool stalled = false;
        uint64_t last = platform::nowMs();
        for (;;) {
            platform::sleepMs(1000);
            uint64_t now = platform::nowMs();
            if (now - last > 5000) {
                XC_LOGI("crash guard: the app was suspended for %llu ms (rest mode)",
                        static_cast<unsigned long long>(now - last));
                heartbeat();
                last = now;
                continue;
            }
            last = now;
            if (g_suspended.load(std::memory_order_relaxed)) {
                heartbeat();
                continue;
            }
            uint64_t beat = g_beat.load();
            uint64_t idle = now > beat ? now - beat : 0;
            if (!stalled && idle > stallMs) {
                stalled = true;
                XC_LOGW("crash guard: the main loop has not run for %llu ms (%s)", static_cast<unsigned long long>(idle), g_stage);
                writeMarker("stalled");
            } else if (stalled && idle < 1000) {
                stalled = false;
                XC_LOGI("crash guard: the main loop is back");
                DeleteFileA(g_marker);
            }
        }
    }).detach();
}

Previous takePrevious(const std::string& markerPath) {
    Previous p;
    std::string text;
    if (!platform::readFile(markerPath, text)) return p;
    DeleteFileA(markerPath.c_str());
    auto trimCr = [](std::string& s) {
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    };
    size_t nl1 = text.find('\n');
    p.found = true;
    p.kind = text.substr(0, nl1);
    trimCr(p.kind);
    if (nl1 != std::string::npos) {
        size_t nl2 = text.find('\n', nl1 + 1);
        p.stage = text.substr(nl1 + 1, nl2 == std::string::npos ? std::string::npos : nl2 - (nl1 + 1));
        trimCr(p.stage);
        if (nl2 != std::string::npos) {
            p.crash = text.substr(nl2 + 1);
            trimCr(p.crash);
        }
    }
    return p;
}

}  // namespace xc::app::crash
