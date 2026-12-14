// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Notices when the app went down. On the PS5 the app never ends normally:
// closed from the system's menu, its process is killed like a crash would.
// So a crash leaves a marker itself: a fatal signal (or an uncaught C++
// exception) writes what it was and the app's stage at the time, and a main
// loop stuck for long writes one too. The next start reads it and offers a
// report; being closed by the user leaves none.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace xc::app::crash {

// Handlers for the fatal signals and std::terminate, writing to `markerPath`.
void install(const std::string& markerPath);
// What the app is doing (copied; up to 95 bytes): "home", "streaming ...".
void setStage(const char* stage);
// Fine-grained main-loop step (must be a static string literal, lock-free),
// logged by the stall watchdog alongside stage so future stalls pinpoint the blocked call.
void setStep(const char* step);
const char* currentStep();
// The main loop is alive. startWatchdog(): a thread that writes a "stalled"
// marker after `stallMs` without a heartbeat, and removes it if the loop
// comes back (a long hang, not a crash).
void heartbeat();
// Pause stall detection while the app is legitimately suspended in the background
// (e.g. Android Activity paused with SDL_HINT_ANDROID_BLOCK_ON_PAUSE=1).
void setSuspended(bool suspended);
bool isSuspended();
void startWatchdog(uint32_t stallMs);

struct Previous {
    bool found = false;
    std::string kind;   // "signal 11 (SIGSEGV)", "uncaught exception", "stalled"
    std::string stage;  // setStage()'s at the time
    std::string crash;  // "crash: SIGSEGV pc=eboot+0x1a2b3c addr=0x0 ..."
};
// The last session's marker, if it left one (then removed).
Previous takePrevious(const std::string& markerPath);

namespace detail {

inline void appendStr(char* buf, size_t cap, size_t& len, const char* s) {
    if (!buf || cap == 0) return;
    if (len >= cap) {
        buf[cap - 1] = 0;
        len = cap - 1;
        return;
    }
    if (!s) {
        buf[len] = 0;
        return;
    }
    while (*s && len + 1 < cap) buf[len++] = *s++;
    buf[len] = 0;
}

inline void appendHex(char* buf, size_t cap, size_t& len, uintptr_t val) {
    if (!buf || cap == 0) return;
    appendStr(buf, cap, len, "0x");
    char tmp[20];
    int n = 0;
    do {
        unsigned int d = static_cast<unsigned int>(val & 0xf);
        tmp[n++] = static_cast<char>(d < 10 ? ('0' + d) : ('a' + d - 10));
        val >>= 4;
    } while (val && n < static_cast<int>(sizeof(tmp)));
    while (n > 0 && len + 1 < cap) buf[len++] = tmp[--n];
    buf[len < cap ? len : cap - 1] = 0;
}

}  // namespace detail

// Allocation-free formatting helpers (safe inside signal/SEH handlers).
inline const char* moduleBasename(const char* path) {
    if (!path) return "";
    const char* base = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return base;
}

inline void formatCodeAddr(char* buf, size_t cap, size_t& len, uintptr_t pc,
                           const char* moduleName, uintptr_t moduleBase) {
    if (!buf || cap == 0) return;
    if (moduleName && moduleName[0] && moduleBase != 0 && pc >= moduleBase) {
        detail::appendStr(buf, cap, len, moduleName);
        detail::appendStr(buf, cap, len, "+");
        detail::appendHex(buf, cap, len, pc - moduleBase);
    } else {
        detail::appendHex(buf, cap, len, pc);
    }
}

inline size_t formatWinCrashLine(char* buf, size_t cap, const char* excName, uintptr_t pc,
                                 const char* moduleName, uintptr_t moduleBase, uintptr_t faultAddr) {
    if (!buf || cap == 0) return 0;
    size_t len = 0;
    buf[0] = 0;
    detail::appendStr(buf, cap, len, "crash: ");
    detail::appendStr(buf, cap, len, (excName && excName[0]) ? excName : "EXCEPTION");
    detail::appendStr(buf, cap, len, " pc=");
    formatCodeAddr(buf, cap, len, pc, moduleName, moduleBase);
    detail::appendStr(buf, cap, len, " addr=");
    detail::appendHex(buf, cap, len, faultAddr);
    return len;
}

inline bool appendBacktraceFrame(char* buf, size_t cap, size_t& len, bool& hasFrames,
                                 uintptr_t pc, const char* moduleName, uintptr_t moduleBase) {
    if (!buf || cap == 0 || len >= cap) return false;
    char frame[160];
    size_t flen = 0;
    frame[0] = 0;
    detail::appendStr(frame, sizeof(frame), flen, hasFrames ? "," : " bt=");
    formatCodeAddr(frame, sizeof(frame), flen, pc, moduleName, moduleBase);
    if (len + flen >= cap) return false;
    detail::appendStr(buf, cap, len, frame);
    hasFrames = true;
    return true;
}

#ifdef _WIN32
// Resolves `pc` to its owning loaded EXE/DLL module basename and base address.
// Returns "psbox" for the main "psbox.exe" image, or the DLL/EXE basename otherwise.
// Returns false on pc == 0, lookup failure, or pc < modBase.
bool resolveModuleForPc(uintptr_t pc, char* modName, size_t modCap, uintptr_t& modBase);

// Unwinds up to `maxFrames` instruction pointers from a Win32 CONTEXT* (passed as const void*).
// `skipFrames = 1` omits the faulting frame (already recorded in `pc=`) and emits caller
// call-site PCs (`ret - 1`) for subsequent frames; `skipFrames = 0` emits frame 0's exact PC first.
size_t captureContextBacktrace(const void* winContext,
                               uintptr_t* outPcs,
                               size_t maxFrames,
                               size_t skipFrames = 1);
#endif

}  // namespace xc::app::crash
