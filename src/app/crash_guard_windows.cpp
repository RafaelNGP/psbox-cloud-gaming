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

bool isReadableStackMemory(uintptr_t addr, size_t size) {
    if (addr == 0 || size == 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) != sizeof(mbi)) {
        return false;
    }
    if (mbi.State != MEM_COMMIT) return false;
    constexpr DWORD kReadableProtect =
        PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
        PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0 ||
        (mbi.Protect & kReadableProtect) == 0) {
        return false;
    }
    const uintptr_t regionStart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    if (addr < regionStart) return false;
    const size_t offset = static_cast<size_t>(addr - regionStart);
    return offset <= mbi.RegionSize && size <= (mbi.RegionSize - offset);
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

    // Persist the base pc=/addr= crash line before unwinding the stack so a
    // secondary failure during unwind cannot lose primary crash attribution.
    writeMarker(kind, crashLine);

    uintptr_t btFrames[6] = {};
    size_t btCount = 0;
#if defined(_M_X64) || defined(__x86_64__)
    if (ep->ContextRecord) {
        btCount = captureContextBacktrace(ep->ContextRecord, btFrames, 6, 1);
    } else
#endif
    {
        void* rawFrames[6] = {};
        const USHORT rawCount = RtlCaptureStackBackTrace(1, 6, rawFrames, nullptr);
        for (USHORT i = 0; i < rawCount && btCount < 6; ++i) {
            const uintptr_t ret = reinterpret_cast<uintptr_t>(rawFrames[i]);
            if (ret == 0) break;
            btFrames[btCount++] = ret - 1;
        }
    }

    bool hasBt = false;
    for (size_t i = 0; i < btCount; ++i) {
        char btMod[128] = {};
        uintptr_t btBase = 0;
        const bool btOk = resolveModuleForPc(btFrames[i], btMod, sizeof(btMod), btBase);
        if (!appendBacktraceFrame(crashLine, sizeof(crashLine), clen, hasBt, btFrames[i],
                                  btOk ? btMod : nullptr, btBase)) {
            break;
        }
    }

    if (hasBt) {
        writeMarker(kind, crashLine);
    }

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

size_t captureContextBacktrace(const void* winContext,
                               uintptr_t* outPcs,
                               size_t maxFrames,
                               size_t skipFrames) {
    if (!winContext || !outPcs || maxFrames == 0) return 0;
#if defined(_M_X64) || defined(__x86_64__)
    CONTEXT ctx = *static_cast<const CONTEXT*>(winContext);
    UNWIND_HISTORY_TABLE history{};
    size_t count = 0;
    for (size_t step = 0; count < maxFrames; ++step) {
        if (step > 64 && count == 0) break;
        if (step == 0) {
            if (!isReadableStackMemory(static_cast<uintptr_t>(ctx.Rsp), sizeof(DWORD64))) break;
            if (step >= skipFrames && ctx.Rip != 0) {
                outPcs[count++] = static_cast<uintptr_t>(ctx.Rip);
                if (count >= maxFrames) break;
            }
        } else {
            if (ctx.Rip <= 1) break;
            if (step >= skipFrames) {
                outPcs[count++] = static_cast<uintptr_t>(ctx.Rip - 1);
                if (count >= maxFrames) break;
            }
            if (!isReadableStackMemory(static_cast<uintptr_t>(ctx.Rsp), sizeof(DWORD64))) break;
        }

        const DWORD64 controlPc = (step == 0) ? ctx.Rip : (ctx.Rip - 1);
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION fn = (controlPc != 0)
            ? RtlLookupFunctionEntry(controlPc, &imageBase, &history)
            : nullptr;
        const DWORD64 prevRsp = ctx.Rsp;
        if (fn) {
            PVOID handlerData = nullptr;
            DWORD64 establisherFrame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, controlPc, fn,
                             &ctx, &handlerData, &establisherFrame, nullptr);
        } else {
            DWORD64 retAddr = 0;
            std::memcpy(&retAddr,
                        reinterpret_cast<const void*>(static_cast<uintptr_t>(ctx.Rsp)),
                        sizeof(retAddr));
            ctx.Rip = retAddr;
            ctx.Rsp += sizeof(DWORD64);
        }

        if (ctx.Rip == 0 || ctx.Rsp <= prevRsp) break;
    }
    return count;
#else
    (void)skipFrames;
    return 0;
#endif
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
static std::atomic<const char*> g_step{"init"};

void setStep(const char* step) {
    g_step.store(step ? step : "unknown", std::memory_order_release);
}

const char* currentStep() {
    const char* s = g_step.load(std::memory_order_acquire);
    return s ? s : "unknown";
}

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
                XC_LOGW("crash guard: the main loop has not run for %llu ms (%s; step=%s)",
                        static_cast<unsigned long long>(idle), g_stage, currentStep());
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
