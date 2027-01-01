// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS hardware H.264 video decoder:
//   Primary (Gold Standard, matching duffpl/gfn-webos):
//     StarfishMediaAPIs (libplayerAPIs.so / libpf-1.0.so) +
//       - VP_ACB (libAcbAPI.so.1) for webOS 2.2.3 - 4.10.0 (e.g. LG UM7100PSA / C9)
//       - VP_EXPORTED (SDL_webOSCreateExportedWindow) for webOS 5.3.1+
//     BUFFERSTREAM + WEBRTC + lowDelayMode + seperatedPTS + needAudio=false,
//     arrival-time PTS, safe callback-gate teardown/quarantine, and 500 ms
//     reopen recovery without CPU software fallback.
//   Secondary Fallback (when Starfish is unavailable or PSBOX_WEBOS_PLAYER=ndl):
//     Hardened libNDL_directmedia.so.1 (v1/v2), video-only (audio 100% on SDL2),
//     shared_mutex lock-free hot path with contention telemetry, proportional
//     fit-to-1080p video area, and NDL_DirectVideoPlayWithCallback on v1.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "media/hw_decoder.h"
#include "util/log.h"

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>

#if defined(XC_TARGET_WEBOS)
#if defined(__GNUC__) && !defined(__clang__)
#define XC_SF_INTERPOSER_ATTR __attribute__((visibility("default"), externally_visible, used))
#else
#define XC_SF_INTERPOSER_ATTR __attribute__((visibility("default"), used))
#endif

extern "C" XC_SF_INTERPOSER_ATTR
void xc_sf_callback_hook_interposer(void* self, int type, long long num, const char* str)
    __asm__("_ZN17StarfishMediaAPIs20callbackFunctionHookEixPKc");
#endif

namespace xc::media {

namespace {

int64_t monoUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t monoMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t monoNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int normalizeHeight(int h) {
    if (h == 1088) return 1080;
    return h > 0 ? h : 1080;
}

const char* webosAppId() {
    const char* appId = std::getenv("APPID");
    return (appId && *appId) ? appId : "org.psbox.cloudgaming";
}

bool hasSpsOrIdr(const uint8_t* data, size_t len) {
    if (!data || len < 5) return false;
    size_t i = 0;
    while (i + 4 <= len) {
        if (data[i] == 0 && data[i + 1] == 0) {
            size_t hdr = 0;
            if (data[i + 2] == 1) {
                hdr = i + 3;
            } else if (i + 5 <= len && data[i + 2] == 0 && data[i + 3] == 1) {
                hdr = i + 4;
            }
            if (hdr > 0 && hdr < len) {
                const uint8_t nal = data[hdr] & 0x1Fu;
                if (nal == 5 || nal == 7) return true;
                i = hdr + 1;
                continue;
            }
        }
        ++i;
    }
    return false;
}

void fitFullHd(int srcW, int srcH, int& outX, int& outY, int& outW, int& outH) {
    if (srcW <= 0 || srcH <= 0) {
        outX = 0; outY = 0; outW = 1920; outH = 1080;
        return;
    }
    const int64_t lhs = static_cast<int64_t>(srcW) * 1080;
    const int64_t rhs = static_cast<int64_t>(srcH) * 1920;
    if (lhs >= rhs) {
        outW = 1920;
        outH = std::max(1, static_cast<int>((static_cast<int64_t>(srcH) * 1920 + srcW / 2) / srcW));
        outX = 0;
        outY = (1080 - outH) / 2;
    } else {
        outH = 1080;
        outW = std::max(1, static_cast<int>((static_cast<int64_t>(srcW) * 1080 + srcH / 2) / srcH));
        outX = (1920 - outW) / 2;
        outY = 0;
    }
}

void logWebosHardwareTelemetryOnce() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::string machine = "(unavailable)";
        if (std::ifstream f("/etc/machine-name"); f.is_open()) {
            std::string line;
            if (std::getline(f, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
                    line.pop_back();
                }
                if (!line.empty()) machine = line;
            }
        }
        int mrcW = 0, mrcH = 0;
        bool hasMrc = false;
        using FnMrcMaxRes = int (*)(int*, int*);
        void* mrcLib = dlopen("libmrc.so", RTLD_LAZY | RTLD_LOCAL);
        if (!mrcLib) mrcLib = dlopen("libmrc.so.1", RTLD_LAZY | RTLD_LOCAL);
        FnMrcMaxRes fnMrc = reinterpret_cast<FnMrcMaxRes>(
            dlsym(mrcLib ? mrcLib : RTLD_DEFAULT, "MRCGetMaxVideoResolution"));
        if (fnMrc && fnMrc(&mrcW, &mrcH) == 0 && mrcW > 0 && mrcH > 0) {
            hasMrc = true;
        }
        if (mrcLib) dlclose(mrcLib);
        const char* envPlayer = std::getenv("PSBOX_WEBOS_PLAYER");
        XC_LOGI("webos hwdec telemetry: machine=%s maxRes=%s (%dx%d) envPlayer=%s",
                machine.c_str(), hasMrc ? "MRC" : "unknown", mrcW, mrcH,
                (envPlayer && *envPlayer) ? envPlayer : "auto(starfish)");
    });
}

// ============================================================================
// Backend 1: StarfishMediaAPIs + Video Plane (VP_ACB webOS 4.x / VP_EXPORTED 5+)
// ============================================================================

enum class VideoPlaneMode { None = 0, Acb = 1, Exported = 2 };

struct SdlRectAbi {
    int x, y, w, h;
};

using FnAcbCreate = long (*)();
using FnAcbDestroy = void (*)(long);
using FnAcbCallback = void (*)(long acbId, long taskId, long eventType, long appState, long playState,
                               const char* reply);
using FnAcbInitialize = int (*)(long acbId, int playerType, const char* appId, FnAcbCallback cb);
using FnAcbFinalize = int (*)(long acbId);
using FnAcbSetSinkType = int (*)(long acbId, int sinkType);
using FnAcbSetMediaId = int (*)(long acbId, const char* mediaId);
using FnAcbSetMediaVideoData = int (*)(long acbId, const char* videoData, long* taskId);
using FnAcbSetState = int (*)(long acbId, int appState, int playState, long* taskId);
using FnAcbSetDisplayWindow = int (*)(long acbId, long x, long y, long w, long h, int fullScreen, long* taskId);

using FnSdlCreateExported = const char* (*)(int type);
using FnSdlSetExported = int (*)(const char* windowId, SdlRectAbi* src, SdlRectAbi* dst);
using FnSdlDestroyExported = void (*)(const char* windowId);

using FnSfCallback = void (*)(int type, long long numValue, const char* strValue, void* ctx);
using FnSfCallbackHook = void (*)(void* self, int type, long long num, const char* str);
using FnSfCtor = void (*)(void* self, const char* uid);
using FnSfDtor = void (*)(void* self);
using FnSfLoadWithCtx = int (*)(void* self, const char* payload, FnSfCallback cb, void* ctx);
using FnSfBoolMethod = int (*)(void* self);
using FnSfVoidMethod = void (*)(void* self);
using FnSfFeedSret = void (*)(void* sret, void* self, const char* payload);
using FnStrDtor = void (*)(void* strObj);

struct StarfishSymbols {
    bool attempted = false;
    bool ok = false;
    VideoPlaneMode plane = VideoPlaneMode::None;

    // ACB (webOS 2.2.3 - 4.10.0)
    void* acbLib = nullptr;
    FnAcbCreate acbCreate = nullptr;
    FnAcbDestroy acbDestroy = nullptr;
    FnAcbInitialize acbInit = nullptr;
    FnAcbFinalize acbFinalize = nullptr;
    FnAcbSetSinkType acbSetSinkType = nullptr;
    FnAcbSetMediaId acbSetMediaId = nullptr;
    FnAcbSetMediaVideoData acbSetMediaVideoData = nullptr;
    FnAcbSetState acbSetState = nullptr;
    FnAcbSetDisplayWindow acbSetDisplayWindow = nullptr;

    // Exported window (webOS 5.3.1+)
    FnSdlCreateExported sdlCreateExported = nullptr;
    FnSdlSetExported sdlSetExported = nullptr;
    FnSdlDestroyExported sdlDestroyExported = nullptr;

    // StarfishMediaAPIs
    void* pfLib = nullptr;
    void* playerLib = nullptr;
    FnSfCtor ctor = nullptr;
    FnSfDtor dtor = nullptr;
    FnSfLoadWithCtx loadWithCtx = nullptr;
    FnSfBoolMethod play = nullptr;
    FnSfBoolMethod unload = nullptr;
    FnSfVoidMethod notifyForeground = nullptr;
    FnSfBoolMethod isLoadCompleted = nullptr;
    FnSfVoidMethod flush = nullptr;
    FnSfFeedSret feed = nullptr;
    FnStrDtor feedStrDtor = nullptr;
    bool feedCowAbi = false;
};

StarfishSymbols g_sf;
std::mutex g_sfProbeMutex;
std::atomic<bool> g_sfQuarantined{false};
std::atomic<bool> g_appForeground{true};

#if defined(XC_TARGET_WEBOS)
constexpr const char* kSfCallbackHookSymbol = "_ZN17StarfishMediaAPIs20callbackFunctionHookEixPKc";
std::mutex g_sfHookResolveMutex;
std::atomic<FnSfCallbackHook> g_sfRealCallbackHook{nullptr};
std::atomic<bool> g_sfHookResolved{false};
#endif
std::atomic<bool> g_sfHookValid{false};

bool resolveStarfishCallbackHook(void* playerLib, void* loadWithCtxPtr) {
#if defined(XC_TARGET_WEBOS)
    if (g_sfHookResolved.load(std::memory_order_acquire)) {
        return g_sfHookValid.load(std::memory_order_acquire);
    }
    std::lock_guard<std::mutex> lk(g_sfHookResolveMutex);
    if (g_sfHookResolved.load(std::memory_order_acquire)) {
        return g_sfHookValid.load(std::memory_order_acquire);
    }

    dlerror();
    auto real = reinterpret_cast<FnSfCallbackHook>(dlsym(RTLD_NEXT, kSfCallbackHookSymbol));
    bool hookLookupOk = (dlerror() == nullptr);
    if (!real && playerLib) {
        dlerror();
        real = reinterpret_cast<FnSfCallbackHook>(dlsym(playerLib, kSfCallbackHookSymbol));
        hookLookupOk = (dlerror() == nullptr);
    }

    Dl_info owner{};
    Dl_info loadOwner{};
    const bool ownerOk =
        real != nullptr &&
        real != &xc_sf_callback_hook_interposer &&
        dladdr(reinterpret_cast<void*>(real), &owner) != 0 &&
        owner.dli_fname != nullptr &&
        std::strstr(owner.dli_fname, "libplayerAPIs.so") != nullptr;

    const bool loadOwnerOk =
        loadWithCtxPtr != nullptr &&
        dladdr(loadWithCtxPtr, &loadOwner) != 0 &&
        loadOwner.dli_fname != nullptr &&
        std::strstr(loadOwner.dli_fname, "libplayerAPIs.so") != nullptr;

    if (hookLookupOk && ownerOk) {
        g_sfRealCallbackHook.store(real, std::memory_order_release);
        g_sfHookValid.store(true, std::memory_order_release);
        g_sfHookResolved.store(true, std::memory_order_release);
        XC_LOGI("webos starfish: callback gate hook=%p owner=%s loadCtx=%p loadOwner=%s (loadOwnerOk=%d)",
                reinterpret_cast<void*>(real), owner.dli_fname,
                loadWithCtxPtr, loadOwner.dli_fname ? loadOwner.dli_fname : "(none)",
                loadOwnerOk ? 1 : 0);
        return true;
    }

    if (real && real != &xc_sf_callback_hook_interposer) {
        g_sfRealCallbackHook.store(real, std::memory_order_release);
    }
    g_sfHookValid.store(false, std::memory_order_release);
    g_sfHookResolved.store(true, std::memory_order_release);
    XC_LOGW("webos starfish: callback gate not interposed (symbol=%s real=%p owner=%s lookupOk=%d "
            "loadCtx=%p loadOwner=%s); allowing playback with context-callback gate",
            kSfCallbackHookSymbol, reinterpret_cast<void*>(real),
            owner.dli_fname ? owner.dli_fname : "(none)", hookLookupOk ? 1 : 0,
            loadWithCtxPtr, loadOwner.dli_fname ? loadOwner.dli_fname : "(none)");
    return false;
#else
    (void)playerLib;
    (void)loadWithCtxPtr;
    return false;
#endif
}

bool probeStarfishLocked() {
    if (g_sf.attempted) return g_sf.ok;
    g_sf.attempted = true;

    // 1. Video plane probe (exact order from gfn-webos native/starfish.c:77-118)
    g_sf.acbLib = dlopen("libAcbAPI.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (g_sf.acbLib) {
        auto acbSym = [](const char* n) { return dlsym(g_sf.acbLib, n); };
        g_sf.acbCreate = reinterpret_cast<FnAcbCreate>(acbSym("AcbAPI_create"));
        g_sf.acbDestroy = reinterpret_cast<FnAcbDestroy>(acbSym("AcbAPI_destroy"));
        g_sf.acbInit = reinterpret_cast<FnAcbInitialize>(acbSym("AcbAPI_initialize"));
        g_sf.acbFinalize = reinterpret_cast<FnAcbFinalize>(acbSym("AcbAPI_finalize"));
        g_sf.acbSetSinkType = reinterpret_cast<FnAcbSetSinkType>(acbSym("AcbAPI_setSinkType"));
        g_sf.acbSetMediaId = reinterpret_cast<FnAcbSetMediaId>(acbSym("AcbAPI_setMediaId"));
        g_sf.acbSetMediaVideoData = reinterpret_cast<FnAcbSetMediaVideoData>(acbSym("AcbAPI_setMediaVideoData"));
        g_sf.acbSetState = reinterpret_cast<FnAcbSetState>(acbSym("AcbAPI_setState"));
        g_sf.acbSetDisplayWindow = reinterpret_cast<FnAcbSetDisplayWindow>(acbSym("AcbAPI_setDisplayWindow"));
        if (g_sf.acbCreate && g_sf.acbInit && g_sf.acbSetSinkType && g_sf.acbSetMediaId &&
            g_sf.acbSetMediaVideoData && g_sf.acbSetState && g_sf.acbSetDisplayWindow) {
            g_sf.plane = VideoPlaneMode::Acb;
            XC_LOGI("webos starfish: video plane = VP_ACB (libAcbAPI.so.1, webOS 4.x)");
        }
    }
    if (g_sf.plane == VideoPlaneMode::None) {
        g_sf.sdlCreateExported = reinterpret_cast<FnSdlCreateExported>(
            dlsym(RTLD_DEFAULT, "SDL_webOSCreateExportedWindow"));
        g_sf.sdlSetExported = reinterpret_cast<FnSdlSetExported>(
            dlsym(RTLD_DEFAULT, "SDL_webOSSetExportedWindow"));
        g_sf.sdlDestroyExported = reinterpret_cast<FnSdlDestroyExported>(
            dlsym(RTLD_DEFAULT, "SDL_webOSDestroyExportedWindow"));
        if (g_sf.sdlCreateExported && g_sf.sdlSetExported && g_sf.sdlDestroyExported) {
            g_sf.plane = VideoPlaneMode::Exported;
            XC_LOGI("webos starfish: video plane = VP_EXPORTED (SDL_webOSCreateExportedWindow, webOS 5+)");
        }
    }
    if (g_sf.plane == VideoPlaneMode::None) {
        XC_LOGW("webos starfish: no video plane (neither libAcbAPI.so.1 nor SDL_webOSCreateExportedWindow)");
        return false;
    }

    // 2. Load StarfishMediaAPIs (real LG webOS firmware ships versioned .so.1 without unversioned .so)
    g_sf.pfLib = dlopen("libpf-1.0.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!g_sf.pfLib) g_sf.pfLib = dlopen("libpf-1.0.so", RTLD_NOW | RTLD_GLOBAL);
    g_sf.playerLib = dlopen("libplayerAPIs.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!g_sf.playerLib) g_sf.playerLib = dlopen("libplayerAPIs.so", RTLD_NOW | RTLD_GLOBAL);
    if (!g_sf.playerLib) {
        XC_LOGW("webos starfish: dlopen(libplayerAPIs.so.1/.so) failed: %s", dlerror());
        return false;
    }
    auto sfSym = [](const char* n) { return dlsym(g_sf.playerLib, n); };
    g_sf.ctor = reinterpret_cast<FnSfCtor>(sfSym("_ZN17StarfishMediaAPIsC1EPKc"));
    g_sf.dtor = reinterpret_cast<FnSfDtor>(sfSym("_ZN17StarfishMediaAPIsD1Ev"));
    g_sf.loadWithCtx = reinterpret_cast<FnSfLoadWithCtx>(sfSym("_ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_PvES2_"));
    g_sf.play = reinterpret_cast<FnSfBoolMethod>(sfSym("_ZN17StarfishMediaAPIs4PlayEv"));
    g_sf.unload = reinterpret_cast<FnSfBoolMethod>(sfSym("_ZN17StarfishMediaAPIs6UnloadEv"));
    g_sf.notifyForeground = reinterpret_cast<FnSfVoidMethod>(sfSym("_ZN17StarfishMediaAPIs16notifyForegroundEv"));
    g_sf.isLoadCompleted = reinterpret_cast<FnSfBoolMethod>(sfSym("_ZN17StarfishMediaAPIs15isLoadCompletedEv"));
    g_sf.flush = reinterpret_cast<FnSfVoidMethod>(sfSym("_ZN17StarfishMediaAPIs5flushEv"));

    // Probe C++11 ABI Feed first (webOS 4.4.2+), then pre-C++11 COW ABI (webOS 3.x / 4.0)
    g_sf.feed = reinterpret_cast<FnSfFeedSret>(sfSym("_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc"));
    if (g_sf.feed) {
        g_sf.feedCowAbi = false;
        g_sf.feedStrDtor = reinterpret_cast<FnStrDtor>(
            sfSym("_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEED1Ev"));
        if (!g_sf.feedStrDtor) {
            g_sf.feedStrDtor = reinterpret_cast<FnStrDtor>(
                dlsym(RTLD_DEFAULT, "_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEED1Ev"));
        }
    } else {
        g_sf.feed = reinterpret_cast<FnSfFeedSret>(sfSym("_ZN17StarfishMediaAPIs4FeedEPKc"));
        g_sf.feedCowAbi = true;
        g_sf.feedStrDtor = reinterpret_cast<FnStrDtor>(sfSym("_ZNSsD1Ev"));
        if (!g_sf.feedStrDtor) {
            g_sf.feedStrDtor = reinterpret_cast<FnStrDtor>(dlsym(RTLD_DEFAULT, "_ZNSsD1Ev"));
        }
    }

    if (!g_sf.ctor || !g_sf.dtor || !g_sf.loadWithCtx || !g_sf.play || !g_sf.unload || !g_sf.feed) {
        XC_LOGW("webos starfish: required StarfishMediaAPIs symbols missing (ctor=%d load=%d play=%d feed=%d)",
                g_sf.ctor != nullptr, g_sf.loadWithCtx != nullptr, g_sf.play != nullptr, g_sf.feed != nullptr);
        return false;
    }

    resolveStarfishCallbackHook(g_sf.playerLib, reinterpret_cast<void*>(g_sf.loadWithCtx));

    g_sf.ok = true;
    XC_LOGI("webos starfish: symbols loaded (plane=%d feedAbi=%s feedDtor=%p hookValid=%d)",
            static_cast<int>(g_sf.plane), g_sf.feedCowAbi ? "COW" : "C++11",
            reinterpret_cast<void*>(g_sf.feedStrDtor),
            g_sfHookValid.load(std::memory_order_acquire) ? 1 : 0);
    return true;
}

std::string extractJsonStringField(const std::string& json, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return {};
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return {};
    const size_t end = json.find('"', pos + 1);
    if (end == std::string::npos || end <= pos + 1) return {};
    return json.substr(pos + 1, end - pos - 1);
}

// 16-byte aligned 64 KiB StarfishMediaAPIs object slot.
// Retired slots (including the 64 KiB object address) are NEVER freed or reused:
// late libpf callback thunks carry only the raw `this` pointer with no generation
// token, so retired slots remain in `g_sfSlots` until process exit (gfn-webos
// native/starfish.c:276-279).
struct alignas(16) SfSlot {
    alignas(16) uint8_t object[65536]{};
    SfSlot* next = nullptr;

    // callbackFunctionHook interposer gate (never held across real hook dispatch).
    std::mutex gateMu;
    std::condition_variable gateCv;
    bool hookActive = false;
    bool evidenceArmed = false;
    bool gateRetired = false;
    unsigned int hookInflight = 0;
    std::atomic<unsigned int> intercepted{0};
    std::atomic<unsigned int> dropped{0};

    // Context-callback gate & state.
    std::atomic<bool> active{false};
    std::atomic<bool> loadReturned{false};
    std::atomic<int> inflight{0};
    std::atomic<bool> destroyed{false};
    std::mutex mu;
    std::condition_variable cv;
    bool loadCompleted = false;
    bool unloadCompleted = false;
    bool errorSeen = false;
    int framesReady = 0;
    std::string mediaId;
    std::string videoInfoJson;
    bool acbBound = false;
    bool acbPlaying = false;
    long acbId = 0;
    long acbTaskId = 0;
    std::string exportedWindowId;
    int64_t openedNs = 0;
    std::atomic<int64_t> firstFeedNs{0};
    std::atomic<int64_t> lastProgressCbMs{0};
    std::atomic<uint32_t> progressCbCount{0};
    std::atomic<uint32_t> framesSinceProgressCb{0};
    int64_t flushAttemptMs = 0;
    int loggedCallbacks = 0;
};
static_assert(alignof(SfSlot) >= 16, "SfSlot allocation must preserve 16-byte alignment");

std::mutex g_sfSlotsMutex;
SfSlot* g_sfSlots = nullptr;

void registerSfSlot(SfSlot* slot) {
    std::lock_guard<std::mutex> lk(g_sfSlotsMutex);
    slot->next = g_sfSlots;
    g_sfSlots = slot;
}

#if defined(XC_TARGET_WEBOS)
SfSlot* findSfSlot(void* object) {
    std::lock_guard<std::mutex> lk(g_sfSlotsMutex);
    for (SfSlot* s = g_sfSlots; s; s = s->next) {
        if (static_cast<void*>(s->object) == object) return s;
    }
    return nullptr;
}
#endif

struct GateDrainResult {
    bool hookGateClean = true;
    bool cbGateClean = true;
    unsigned int intercepted = 0;
    unsigned int dropped = 0;
};

GateDrainResult retireStarfishSlotGate(SfSlot& slot) {
    GateDrainResult res{};
    {
        std::unique_lock<std::mutex> lk(slot.gateMu);
        slot.hookActive = false;
        res.hookGateClean = slot.gateCv.wait_for(lk, std::chrono::seconds(5), [&] {
            return slot.hookInflight == 0;
        });
        slot.gateRetired = res.hookGateClean && (slot.hookInflight == 0);
        res.intercepted = slot.intercepted.load(std::memory_order_relaxed);
        res.dropped = slot.dropped.load(std::memory_order_relaxed);
    }
    slot.active.store(false, std::memory_order_release);
    {
        std::unique_lock<std::mutex> lk(slot.mu);
        res.cbGateClean = slot.cv.wait_for(lk, std::chrono::seconds(5), [&] {
            return slot.inflight.load(std::memory_order_acquire) == 0;
        });
    }
    return res;
}

void onAcbCallback(long, long, long, long, long, const char*) {}

void onStarfishCallback(int type, long long numValue, const char* strValue, void* ctx) {
    auto* slot = static_cast<SfSlot*>(ctx);
    if (!slot || !slot->active.load(std::memory_order_acquire)) return;
    slot->inflight.fetch_add(1, std::memory_order_acq_rel);
    if (!slot->active.load(std::memory_order_acquire)) {
        if (slot->inflight.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            std::lock_guard<std::mutex> lk(slot->mu);
            slot->cv.notify_all();
        }
        return;
    }

    const std::string s = strValue ? strValue : "";
    {
        std::lock_guard<std::mutex> lk(slot->mu);
        if (slot->loggedCallbacks < 6) {
            ++slot->loggedCallbacks;
            XC_LOGI("webos starfish: cb #%d type=%d num=%lld str=%s",
                    slot->loggedCallbacks, type, numValue, s.substr(0, 120).c_str());
        }
        if (slot->firstFeedNs.load(std::memory_order_relaxed) != 0 && type != 18 && type != 23) {
            slot->lastProgressCbMs.store(monoMs(), std::memory_order_release);
            slot->progressCbCount.fetch_add(1, std::memory_order_relaxed);
            slot->framesSinceProgressCb.store(0, std::memory_order_relaxed);
        }
        if (type == 0) {
            // CB_FRAME_READY
            ++slot->framesReady;
        } else if (type == 18) {
            // CB_ERROR
            slot->errorSeen = true;
            XC_LOGW("webos starfish: CB_ERROR num=%lld str=%s", numValue, s.substr(0, 160).c_str());
        } else if (type == 23) {
            // CB_UNLOAD_COMPLETED
            slot->unloadCompleted = true;
        }
        if (s.find("loadCompleted") != std::string::npos || s.find("\"loaded\"") != std::string::npos) {
            slot->loadCompleted = true;
        }
        if (slot->mediaId.empty()) {
            std::string mid = extractJsonStringField(s, "mediaId");
            if (mid.empty()) mid = extractJsonStringField(s, "context");
            if (!mid.empty()) slot->mediaId = std::move(mid);
        }
        if (slot->videoInfoJson.empty() &&
            s.find("\"video\"") != std::string::npos &&
            s.find("\"context\"") != std::string::npos) {
            slot->videoInfoJson = s;
        }
    }
    slot->cv.notify_all();

    if (slot->inflight.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        std::lock_guard<std::mutex> lk(slot->mu);
        slot->cv.notify_all();
    }
}

std::string buildStarfishLoadPayload(int maxW, int maxH, const std::string& exportedWinId) {
    char buf[2048];
    const char* appId = webosAppId();
    std::string optWindow;
    if (!exportedWinId.empty()) {
        optWindow = ",\"windowId\":\"" + exportedWinId + "\"";
    }
    std::snprintf(
        buf, sizeof(buf),
        "{\"args\":[{\"mediaTransportType\":\"BUFFERSTREAM\","
        "\"option\":{\"appId\":\"%s\"%s,"
        "\"externalStreamingInfo\":{"
        "\"contents\":{"
        "\"codec\":{\"video\":\"H264\"},"
        "\"esInfo\":{\"pauseAtDecodeTime\":false,\"ptsToDecode\":0,\"seperatedPTS\":true},"
        "\"format\":\"RAW\",\"provider\":\"psboxwebos\""
        "},"
        "\"streamQualityInfo\":true,\"streamQualityInfoNonFlushable\":true,"
        "\"audioSync\":false,\"restartStreaming\":false,"
        "\"bufferingCtrInfo\":{\"bufferMaxLevel\":0,\"bufferMinLevel\":0,\"preBufferByte\":0,"
        "\"qBufferLevelAudio\":0,\"qBufferLevelVideo\":0,"
        "\"srcBufferLevelAudio\":{\"minimum\":1,\"maximum\":32768},"
        "\"srcBufferLevelVideo\":{\"minimum\":1,\"maximum\":4194304}}"
        "},"
        "\"needAudio\":false,\"queryPosition\":false,\"lowDelayMode\":true,"
        "\"transmission\":{\"contentsType\":\"WEBRTC\"},"
        "\"adaptiveStreaming\":{\"audioOnly\":false,\"maxWidth\":%d,\"maxHeight\":%d,\"maxFrameRate\":60}"
        "}}]}",
        appId, optWindow.c_str(), maxW, maxH);
    return std::string(buf);
}

void advanceAcbBinding(SfSlot& slot, int videoW, int videoH) {
    if (g_sf.plane != VideoPlaneMode::Acb || slot.acbId == 0) return;
    std::string mediaId;
    std::string videoInfo;
    int framesReady = 0;
    bool bound = false;
    bool playing = false;
    {
        std::lock_guard<std::mutex> lk(slot.mu);
        mediaId = slot.mediaId;
        videoInfo = slot.videoInfoJson;
        framesReady = slot.framesReady;
        bound = slot.acbBound;
        playing = slot.acbPlaying;
    }
    if (!bound && !mediaId.empty()) {
        g_sf.acbSetSinkType(slot.acbId, 0);  // SINK_TYPE_MAIN
        g_sf.acbSetMediaId(slot.acbId, mediaId.c_str());
        g_sf.acbSetState(slot.acbId, 1, 1, &slot.acbTaskId);  // FOREGROUND, LOADED
        {
            std::lock_guard<std::mutex> lk(slot.mu);
            slot.acbBound = true;
        }
        bound = true;
        XC_LOGI("webos starfish: ACB bound mediaId=%s", mediaId.c_str());
    }
    if (bound && !playing && framesReady >= 2 && !videoInfo.empty()) {
        int dx = 0, dy = 0, dw = 1920, dh = 1080;
        fitFullHd(videoW, videoH, dx, dy, dw, dh);
        const int fullScreen = (dx == 0 && dy == 0 && dw == 1920 && dh == 1080) ? 1 : 0;
        g_sf.acbSetMediaVideoData(slot.acbId, videoInfo.c_str(), &slot.acbTaskId);
        g_sf.acbSetDisplayWindow(slot.acbId, dx, dy, dw, dh, fullScreen, &slot.acbTaskId);
        g_sf.acbSetState(slot.acbId, 1, 2, &slot.acbTaskId);  // FOREGROUND, PLAYING
        {
            std::lock_guard<std::mutex> lk(slot.mu);
            slot.acbPlaying = true;
        }
        XC_LOGI("webos starfish: ACB PLAYING window=(%d,%d %dx%d full=%d) frames=%d",
                dx, dy, dw, dh, fullScreen, framesReady);
    }
}

char starfishFeed(SfSlot& slot, const uint8_t* data, size_t len) {
    if (!slot.active.load(std::memory_order_acquire) || !slot.loadReturned.load(std::memory_order_acquire)) {
        return 'e';
    }
    int64_t baseNs = slot.firstFeedNs.load(std::memory_order_acquire);
    if (baseNs == 0) {
        const int64_t nowNs = monoNs();
        if (slot.firstFeedNs.compare_exchange_strong(baseNs, nowNs, std::memory_order_acq_rel)) {
            baseNs = nowNs;
        }
    }
    const int64_t ptsNs = std::max<int64_t>(0, monoNs() - baseNs);
    char payload[160];
    std::snprintf(payload, sizeof(payload),
                  "{\"bufferAddr\":\"%p\",\"bufferSize\":%u,\"pts\":%lld,\"esData\":1}",
                  static_cast<const void*>(data), static_cast<unsigned>(len),
                  static_cast<long long>(ptsNs));
    alignas(16) uint8_t sretBuf[64]{};
    g_sf.feed(sretBuf, slot.object, payload);
    const char* strPtr = *reinterpret_cast<const char* const*>(sretBuf);
    static std::atomic<int> loggedReplies{0};
    if (loggedReplies.load(std::memory_order_relaxed) < 3) {
        const int idx = loggedReplies.fetch_add(1, std::memory_order_relaxed);
        if (idx < 3) {
            XC_LOGI("webos starfish: feed reply=\"%s\"", strPtr ? strPtr : "(null)");
        }
    }
    const char code = !strPtr ? 'e'
                              : std::strstr(strPtr, "BufferFull") ? 'B'
                              : std::strstr(strPtr, "Ok") ? 'O'
                                                          : 'e';
    // Guard against null _M_p before calling the string destructor: pre-C++11 COW
    // std::string reads the rep header directly below _M_p and segfaults on null.
    if (strPtr && g_sf.feedStrDtor) {
        g_sf.feedStrDtor(sretBuf);
    }
    return code;
}

void releaseStarfishVideoPlane(SfSlot& slot) {
    if (g_sf.plane == VideoPlaneMode::Acb && slot.acbId != 0) {
        g_sf.acbSetState(slot.acbId, 1, 0 /* UNLOADED */, &slot.acbTaskId);
        if (g_sf.acbFinalize) g_sf.acbFinalize(slot.acbId);
        if (g_sf.acbDestroy) g_sf.acbDestroy(slot.acbId);
        slot.acbId = 0;
    } else if (g_sf.plane == VideoPlaneMode::Exported && !slot.exportedWindowId.empty()) {
        g_sf.sdlDestroyExported(slot.exportedWindowId.c_str());
        slot.exportedWindowId.clear();
    }
}

void closeStarfishSlot(SfSlot*& slot);

SfSlot* openStarfishSlot(int w, int h) {
    if (g_sfQuarantined.load(std::memory_order_acquire)) {
        XC_LOGW("webos starfish: lifecycle quarantined after prior unload failure");
        return nullptr;
    }
    w = w > 0 ? w : 1920;
    h = normalizeHeight(h);

    std::string exportedWinId;
    long acbId = 0;
    if (g_sf.plane == VideoPlaneMode::Exported) {
        const char* wid = g_sf.sdlCreateExported(0 /* VIDEO */);
        if (!wid || !*wid) {
            XC_LOGE("webos starfish: SDL_webOSCreateExportedWindow failed");
            return nullptr;
        }
        exportedWinId = wid;
    } else if (g_sf.plane == VideoPlaneMode::Acb) {
        acbId = g_sf.acbCreate();
        if (acbId == 0 || g_sf.acbInit(acbId, 10 /* PLAYER_TYPE_MSE */, webosAppId(), onAcbCallback) == 0) {
            XC_LOGE("webos starfish: AcbAPI_create/initialize failed");
            if (acbId && g_sf.acbDestroy) g_sf.acbDestroy(acbId);
            return nullptr;
        }
    }

    auto* slot = new SfSlot();
    slot->exportedWindowId = std::move(exportedWinId);
    slot->acbId = acbId;
    {
        std::lock_guard<std::mutex> lk(slot->gateMu);
        slot->hookActive = true;
        slot->evidenceArmed = false;
    }
    slot->loadReturned.store(false, std::memory_order_release);
    slot->active.store(true, std::memory_order_release);

    // Register slot permanently before ctor/Load so callbackFunctionHook can locate it.
    registerSfSlot(slot);

    g_sf.ctor(slot->object, nullptr);
    if (g_sf.notifyForeground) g_sf.notifyForeground(slot->object);
    {
        std::lock_guard<std::mutex> lk(slot->gateMu);
        slot->evidenceArmed = true;
    }

    const std::string loadJson = buildStarfishLoadPayload(w, h, slot->exportedWindowId);
    const int loaded = g_sf.loadWithCtx(slot->object, loadJson.c_str(), onStarfishCallback, slot);
    slot->loadReturned.store(true, std::memory_order_release);
    if (!loaded) {
        XC_LOGE("webos starfish: Load() returned 0 (%dx%d)", w, h);
        (void)retireStarfishSlotGate(*slot);
        // Release video plane (ACB / exported window) so NDL fallback can claim it cleanly.
        releaseStarfishVideoPlane(*slot);
        g_sfQuarantined.store(true, std::memory_order_release);
        return nullptr;
    }

    // Poll up to 20s for load completion (callback or SMP_isLoadCompleted for webOS 4.x)
    const int64_t deadline = monoMs() + 20000;
    bool ready = false;
    while (monoMs() < deadline) {
        {
            std::unique_lock<std::mutex> lk(slot->mu);
            if (slot->loadCompleted || slot->errorSeen) {
                ready = slot->loadCompleted && !slot->errorSeen;
                break;
            }
            slot->cv.wait_for(lk, std::chrono::milliseconds(20));
        }
        if (g_sf.isLoadCompleted && g_sf.isLoadCompleted(slot->object) != 0) {
            ready = true;
            break;
        }
    }
    if (!ready) {
        XC_LOGE("webos starfish: load completion timed out or errored (%dx%d)", w, h);
        closeStarfishSlot(slot);
        return nullptr;
    }

    if (g_sf.plane == VideoPlaneMode::Exported && !slot->exportedWindowId.empty()) {
        int dx = 0, dy = 0, dw = 1920, dh = 1080;
        fitFullHd(w, h, dx, dy, dw, dh);
        SdlRectAbi src{0, 0, w, h};
        SdlRectAbi dst{dx, dy, dw, dh};
        const int rv = g_sf.sdlSetExported(slot->exportedWindowId.c_str(), &src, &dst);
        XC_LOGI("webos starfish: VP_EXPORTED place %dx%d -> (%d,%d %dx%d) rv=%d",
                w, h, dx, dy, dw, dh, rv);
    }

    const int playRv = g_sf.play(slot->object);
    if (playRv == 0) {
        XC_LOGW("webos starfish: Play() returned 0 (%dx%d)", w, h);
    }
    slot->openedNs = monoNs();
    XC_LOGI("webos starfish: pipeline PLAYING %dx%d (plane=%s)",
            w, h, g_sf.plane == VideoPlaneMode::Acb ? "VP_ACB" : "VP_EXPORTED");
    return slot;
}

void closeStarfishSlot(SfSlot*& slot) {
    if (!slot) return;
    if (g_sf.unload) g_sf.unload(slot->object);

    // Wait for CB_UNLOAD_COMPLETED while callback gates are still active,
    // then retire both gates and drain inflight callbacks before calling ~StarfishMediaAPIs.
    bool unloadDone = false;
    int framesReady = 0;
    {
        std::unique_lock<std::mutex> lk(slot->mu);
        unloadDone = slot->cv.wait_for(lk, std::chrono::seconds(5), [&] {
            return slot->unloadCompleted;
        });
        framesReady = slot->framesReady;
    }

    const GateDrainResult drain = retireStarfishSlotGate(*slot);
    releaseStarfishVideoPlane(*slot);

    const bool hookValid = g_sfHookValid.load(std::memory_order_acquire);
    const bool hookProvenOrNotNeeded = !hookValid || (drain.intercepted > 0 || framesReady == 0);
    const bool safeToDestroy =
        drain.hookGateClean && drain.cbGateClean && unloadDone && hookProvenOrNotNeeded;

    XC_LOGI("webos starfish: close gate (unloadDone=%d hookGate=%d cbGate=%d hookValid=%d "
            "intercepted=%u dropped=%u safeDtor=%d)",
            unloadDone ? 1 : 0, drain.hookGateClean ? 1 : 0, drain.cbGateClean ? 1 : 0,
            hookValid ? 1 : 0, drain.intercepted, drain.dropped, safeToDestroy ? 1 : 0);

    if (safeToDestroy) {
        g_sf.dtor(slot->object);
        slot->destroyed.store(true, std::memory_order_release);
    } else {
        // Quarantine lifecycle so stale libpf callbacks cannot crash a new session.
        XC_LOGW("webos starfish: quarantining slot (unloadDone=%d hookGate=%d cbGate=%d "
                "hookValid=%d intercepted=%u frames=%d)",
                unloadDone ? 1 : 0, drain.hookGateClean ? 1 : 0, drain.cbGateClean ? 1 : 0,
                hookValid ? 1 : 0, drain.intercepted, framesReady);
        g_sfQuarantined.store(true, std::memory_order_release);
    }
    // Never delete or reuse retired SfSlot allocations: keep them registered until process exit.
    slot = nullptr;
}

// ============================================================================
// Backend 2: Hardened NDL DirectMedia v1/v2 Fallback (Video-Only, Zero Audio Lock)
// ============================================================================

using ResourceReleased = void (*)(const char* type);
using NDLMediaLoadCallback = void (*)(int, long long, const char*);
using NdlVideoCallbackV1 = void (*)(unsigned long long userdata);

enum NdlDirectMediaAppState : int {
    kAppStateForeground = 0,
    kAppStateBackground = 1,
};

enum NdlVideoType : int { kVideoTypeH264 = 1 };
enum NdlAudioType : int { kAudioTypeNone = 0 };

struct NdlDirectMediaDataInfo {
    struct {
        int width;
        int height;
        NdlVideoType type;
        int unknown1;
    } video;
    union {
        NdlAudioType type;
        char padding[32];
    } audio;
};
static_assert(sizeof(NdlDirectMediaDataInfo) == 48, "NDL media info ABI mismatch");

struct NdlDirectVideoDataInfoV1 {
    int width;
    int height;
    int source;  // 0 = NDL_DIRECTVIDEO_SRC_TYPE_NONE (matches gfn-webos ndl.rs & ss4s ndl-webos4)
};
static_assert(sizeof(NdlDirectVideoDataInfoV1) == 12, "NDL v1 video info ABI mismatch");

using FnNdlInit = int (*)(const char*, ResourceReleased);
using FnNdlQuit = int (*)(void);
using FnNdlLoad = int (*)(NdlDirectMediaDataInfo*, NDLMediaLoadCallback);
using FnNdlUnload = int (*)(void);
using FnNdlGetError = const char* (*)(void);
using FnNdlSetAppState = int (*)(NdlDirectMediaAppState);
using FnNdlVideoPlay = int (*)(void*, unsigned int, long long);
using FnNdlVideoSetArea = int (*)(int, int, int, int);
using FnNdlVideoFlush = int (*)(void);
using FnNdlVideoOpenV1 = int (*)(NdlDirectVideoDataInfoV1*);
using FnNdlVideoCloseV1 = int (*)(void);
using FnNdlVideoPlayV1 = int (*)(void*, unsigned int);
using FnNdlVideoSetCbV1 = int (*)(NdlVideoCallbackV1);
using FnNdlVideoPlayCbV1 = int (*)(void*, unsigned int, unsigned long long);

struct NdlSymbols {
    void* lib = nullptr;
    FnNdlInit init = nullptr;
    FnNdlQuit quit = nullptr;
    FnNdlLoad load = nullptr;
    FnNdlUnload unload = nullptr;
    FnNdlGetError getError = nullptr;
    FnNdlSetAppState setAppState = nullptr;
    FnNdlVideoPlay videoPlay = nullptr;
    FnNdlVideoSetArea videoSetArea = nullptr;
    FnNdlVideoFlush videoFlush = nullptr;
    FnNdlVideoOpenV1 videoOpenV1 = nullptr;
    FnNdlVideoCloseV1 videoCloseV1 = nullptr;
    FnNdlVideoPlayV1 videoPlayV1 = nullptr;
    FnNdlVideoSetCbV1 videoSetCbV1 = nullptr;
    FnNdlVideoPlayCbV1 videoPlayCbV1 = nullptr;
    int apiVersion = 0;
    bool attempted = false;
    bool ok = false;
};

NdlSymbols g_ndl;
std::shared_mutex g_ndlRwMutex;
std::atomic<bool> g_ndlSessionReady{false};
std::atomic<int64_t> g_ndlStartMs{0};
std::atomic<uint64_t> g_ndlLockWaitCount{0};
std::atomic<uint64_t> g_ndlLockWaitMaxUs{0};
std::atomic<uint64_t> g_ndlCallbacksCompleted{0};
std::atomic<int64_t> g_ndlLagSumUs{0};
std::atomic<int64_t> g_ndlLagCount{0};
std::atomic<int64_t> g_ndlLagMinUs{std::numeric_limits<int64_t>::max()};
std::atomic<int64_t> g_ndlLagMaxUs{0};

uint64_t ndlMicrosNow() {
    static const auto kEpoch = std::chrono::steady_clock::now();
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - kEpoch)
                        .count();
    return us > 0 ? static_cast<uint64_t>(us) : 0;
}

void onNdlFrameDoneV1(unsigned long long fedAtUs) {
    const uint64_t nowUs = ndlMicrosNow();
    const int64_t lagUs = (nowUs >= fedAtUs) ? static_cast<int64_t>(nowUs - fedAtUs) : 0;
    g_ndlCallbacksCompleted.fetch_add(1, std::memory_order_relaxed);
    g_ndlLagSumUs.fetch_add(lagUs, std::memory_order_relaxed);
    g_ndlLagCount.fetch_add(1, std::memory_order_relaxed);
    int64_t prevMin = g_ndlLagMinUs.load(std::memory_order_relaxed);
    while (lagUs < prevMin && !g_ndlLagMinUs.compare_exchange_weak(prevMin, lagUs, std::memory_order_relaxed)) {}
    int64_t prevMax = g_ndlLagMaxUs.load(std::memory_order_relaxed);
    while (lagUs > prevMax && !g_ndlLagMaxUs.compare_exchange_weak(prevMax, lagUs, std::memory_order_relaxed)) {}
}

void onNdlResourceReleased(const char* type) {
    XC_LOGW("webos ndl: resource released (%s)", type ? type : "?");
}

void onNdlMediaLoad(int type, long long numValue, const char* strValue) {
    XC_LOGI("webos ndl: event type=0x%02x val=%lld str=%s",
            type, numValue, strValue ? strValue : "");
}

const char* ndlErr() {
    if (!g_ndl.getError) return "(no error string)";
    const char* e = g_ndl.getError();
    return (e && *e) ? e : "(empty)";
}

bool loadNdlSymbolsLocked() {
    if (g_ndl.attempted) return g_ndl.ok;
    g_ndl.attempted = true;
    g_ndl.lib = dlopen("libNDL_directmedia.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!g_ndl.lib) g_ndl.lib = dlopen("libNDL_directmedia.so", RTLD_NOW | RTLD_LOCAL);
    if (!g_ndl.lib) {
        XC_LOGW("webos ndl: dlopen failed: %s", dlerror());
        return false;
    }
    auto sym = [](const char* n) { return dlsym(g_ndl.lib, n); };
    g_ndl.init = reinterpret_cast<FnNdlInit>(sym("NDL_DirectMediaInit"));
    g_ndl.quit = reinterpret_cast<FnNdlQuit>(sym("NDL_DirectMediaQuit"));
    g_ndl.load = reinterpret_cast<FnNdlLoad>(sym("NDL_DirectMediaLoad"));
    g_ndl.unload = reinterpret_cast<FnNdlUnload>(sym("NDL_DirectMediaUnload"));
    g_ndl.getError = reinterpret_cast<FnNdlGetError>(sym("NDL_DirectMediaGetError"));
    g_ndl.setAppState = reinterpret_cast<FnNdlSetAppState>(sym("NDL_DirectMediaSetAppState"));
    g_ndl.videoPlay = reinterpret_cast<FnNdlVideoPlay>(sym("NDL_DirectVideoPlay"));
    g_ndl.videoSetArea = reinterpret_cast<FnNdlVideoSetArea>(sym("NDL_DirectVideoSetArea"));
    g_ndl.videoFlush = reinterpret_cast<FnNdlVideoFlush>(sym("NDL_DirectVideoFlushRenderBuffer"));
    g_ndl.videoOpenV1 = reinterpret_cast<FnNdlVideoOpenV1>(sym("NDL_DirectVideoOpen"));
    g_ndl.videoCloseV1 = reinterpret_cast<FnNdlVideoCloseV1>(sym("NDL_DirectVideoClose"));
    g_ndl.videoPlayV1 = reinterpret_cast<FnNdlVideoPlayV1>(sym("NDL_DirectVideoPlay"));
    g_ndl.videoSetCbV1 = reinterpret_cast<FnNdlVideoSetCbV1>(sym("NDL_DirectVideoSetCallback"));
    g_ndl.videoPlayCbV1 = reinterpret_cast<FnNdlVideoPlayCbV1>(sym("NDL_DirectVideoPlayWithCallback"));

    if (g_ndl.init && g_ndl.load && g_ndl.unload && g_ndl.videoPlay) {
        g_ndl.apiVersion = 2;
        g_ndl.ok = true;
        XC_LOGI("webos ndl: loaded API v2 (video-only, SDL2 audio)");
    } else if (g_ndl.init && g_ndl.videoOpenV1 && g_ndl.videoCloseV1 && g_ndl.videoPlayV1) {
        g_ndl.apiVersion = 1;
        g_ndl.ok = true;
        XC_LOGI("webos ndl: loaded API v1 (video-only, SDL2 audio, withCallback=%d)",
                (g_ndl.videoSetCbV1 && g_ndl.videoPlayCbV1) ? 1 : 0);
    } else {
        g_ndl.apiVersion = 0;
        g_ndl.ok = false;
        XC_LOGW("webos ndl: required symbols missing");
    }
    return g_ndl.ok;
}

// Keep NDL_DirectMediaInit initialized once per process (matches gfn-webos
// ndl.rs:54-56 & ss4s); never call NDL_DirectMediaQuit() between streams.
bool ensureNdlInitializedLocked() {
    if (!loadNdlSymbolsLocked()) return false;
    if (g_ndlSessionReady.load(std::memory_order_acquire)) return true;
    const int rc = g_ndl.init(webosAppId(), onNdlResourceReleased);
    if (rc != 0) {
        XC_LOGE("webos ndl: NDL_DirectMediaInit failed rc=%d err=%s", rc, ndlErr());
        return false;
    }
    if (g_ndl.setAppState) {
        g_ndl.setAppState(g_appForeground.load(std::memory_order_acquire)
                              ? kAppStateForeground
                              : kAppStateBackground);
    }
    g_ndlSessionReady.store(true, std::memory_order_release);
    return true;
}

// ============================================================================
// Unified WebOS Hardware Decoder State
// ============================================================================

enum class ActiveBackend { None, Starfish, Ndl };

struct WebosHwState {
    ActiveBackend backend = ActiveBackend::None;
    int width = 1920;
    int height = 1080;
    bool loaded = false;
    bool awaitingKey = true;
    bool keyframeRequested = false;
    bool needsReopen = false;
    int64_t nextReopenMs = 0;
    int64_t reopenFailSinceMs = 0;
    uint32_t errorLogs = 0;
    uint32_t submittedFrames = 0;
    uint32_t bufferFullCount = 0;
    uint64_t ndlFed = 0;
    uint64_t ndlRejected = 0;
    uint64_t ndlDoneAtOpen = 0;
    int64_t ndlReportSinceMs = 0;
    SfSlot* sfSlot = nullptr;
};

void reportNdlTelemetry(WebosHwState& st) {
    const int64_t nowMs = monoMs();
    if (st.ndlReportSinceMs == 0) {
        st.ndlReportSinceMs = nowMs;
        return;
    }
    if (nowMs - st.ndlReportSinceMs < 5000) return;
    st.ndlReportSinceMs = nowMs;

    const int64_t sumUs = g_ndlLagSumUs.exchange(0, std::memory_order_relaxed);
    const int64_t count = g_ndlLagCount.exchange(0, std::memory_order_relaxed);
    const int64_t minUs = g_ndlLagMinUs.exchange(std::numeric_limits<int64_t>::max(), std::memory_order_relaxed);
    const int64_t maxUs = g_ndlLagMaxUs.exchange(0, std::memory_order_relaxed);
    const uint64_t done = g_ndlCallbacksCompleted.load(std::memory_order_relaxed) - st.ndlDoneAtOpen;
    const int64_t avgMs = count > 0 ? (sumUs / count / 1000) : 0;
    const int64_t minMs = (count > 0 && minUs != std::numeric_limits<int64_t>::max()) ? (minUs / 1000) : 0;
    const int64_t maxMs = count > 0 ? (maxUs / 1000) : 0;
    const uint64_t lockWaits = g_ndlLockWaitCount.load(std::memory_order_relaxed);
    const uint64_t lockMaxUs = g_ndlLockWaitMaxUs.load(std::memory_order_relaxed);

    XC_LOGI("webos ndl: fed=%llu done=%llu rejected=%llu callback-lag avg=%lldms min=%lldms max=%lldms "
            "lockWaits=%llu maxWaitUs=%llu",
            static_cast<unsigned long long>(st.ndlFed),
            static_cast<unsigned long long>(done),
            static_cast<unsigned long long>(st.ndlRejected),
            static_cast<long long>(avgMs),
            static_cast<long long>(minMs),
            static_cast<long long>(maxMs),
            static_cast<unsigned long long>(lockWaits),
            static_cast<unsigned long long>(lockMaxUs));
}

bool loadNdlMediaLocked(WebosHwState& st, int w, int h) {
    w = w > 0 ? w : 1920;
    h = normalizeHeight(h);
    if (g_ndl.apiVersion == 2) {
        NdlDirectMediaDataInfo info{};
        info.video.width = w;
        info.video.height = h;
        info.video.type = kVideoTypeH264;
        info.audio.type = kAudioTypeNone;
        const int rc = g_ndl.load(&info, onNdlMediaLoad);
        if (rc != 0) {
            XC_LOGE("webos ndl v2: NDL_DirectMediaLoad(%dx%d) failed rc=%d err=%s", w, h, rc, ndlErr());
            return false;
        }
    } else if (g_ndl.apiVersion == 1) {
        NdlDirectVideoDataInfoV1 vid{};
        vid.width = w;
        vid.height = h;
        vid.source = 0;  // NDL_DIRECTVIDEO_SRC_TYPE_NONE
        const int rc = g_ndl.videoOpenV1(&vid);
        if (rc != 0) {
            XC_LOGE("webos ndl v1: NDL_DirectVideoOpen(%dx%d) failed rc=%d err=%s", w, h, rc, ndlErr());
            return false;
        }
        if (g_ndl.videoSetCbV1) {
            g_ndl.videoSetCbV1(onNdlFrameDoneV1);
        }
    } else {
        return false;
    }

    if (g_ndl.videoSetArea) {
        int dx = 0, dy = 0, dw = 1920, dh = 1080;
        fitFullHd(w, h, dx, dy, dw, dh);
        const int arc = g_ndl.videoSetArea(dx, dy, dw, dh);
        if (arc != 0) {
            XC_LOGW("webos ndl: NDL_DirectVideoSetArea(%d,%d,%d,%d) rc=%d err=%s",
                    dx, dy, dw, dh, arc, ndlErr());
        }
    }
    st.width = w;
    st.height = h;
    st.loaded = true;
    st.awaitingKey = true;
    st.keyframeRequested = false;
    st.ndlFed = 0;
    st.ndlRejected = 0;
    st.ndlDoneAtOpen = g_ndlCallbacksCompleted.load(std::memory_order_relaxed);
    st.ndlReportSinceMs = monoMs();
    g_ndlLagSumUs.store(0, std::memory_order_relaxed);
    g_ndlLagCount.store(0, std::memory_order_relaxed);
    g_ndlLagMinUs.store(std::numeric_limits<int64_t>::max(), std::memory_order_relaxed);
    g_ndlLagMaxUs.store(0, std::memory_order_relaxed);
    g_ndlStartMs.store(monoMs(), std::memory_order_release);
    XC_LOGI("webos ndl v%d: loaded H264 %dx%d (audio=SDL2)", g_ndl.apiVersion, w, h);
    return true;
}

void unloadNdlMediaLocked(WebosHwState& st) {
    if (!st.loaded) return;
    if (g_ndl.apiVersion == 2) {
        if (g_ndl.videoFlush) g_ndl.videoFlush();
        if (g_ndl.unload) g_ndl.unload();
    } else if (g_ndl.apiVersion == 1) {
        if (g_ndl.videoCloseV1) g_ndl.videoCloseV1();
    }
    st.loaded = false;
    st.awaitingKey = true;
}

bool tryFallbackToNdl(WebosHwState& st, int w, int h) {
    std::unique_lock<std::shared_mutex> lock(g_ndlRwMutex);
    if (!ensureNdlInitializedLocked()) return false;
    st.backend = ActiveBackend::Ndl;
    st.loaded = false;
    st.needsReopen = false;
    st.reopenFailSinceMs = 0;
    if (!loadNdlMediaLocked(st, w, h)) return false;
    XC_LOGW("webos hwdec: Starfish failed on open; switched to NDL v%d fallback (%dx%d)",
            g_ndl.apiVersion, st.width, st.height);
    return true;
}

}  // namespace

// Retained as no-op shims for symbol compatibility; webOS audio is 100% SDL2.
bool webosNdlAudioActive() { return false; }
bool webosNdlPlayAudio(const float*, size_t) { return false; }

void webosNdlSetForeground(bool fg) {
    g_appForeground.store(fg, std::memory_order_release);
    std::unique_lock<std::shared_mutex> lock(g_ndlRwMutex);
    if (g_ndlSessionReady.load(std::memory_order_acquire) && g_ndl.setAppState) {
        g_ndl.setAppState(fg ? kAppStateForeground : kAppStateBackground);
    }
}

HwDecoder::~HwDecoder() {
    auto* st = static_cast<WebosHwState*>(decoder_);
    if (!st) return;
    if (st->backend == ActiveBackend::Starfish) {
        if (st->sfSlot) {
            closeStarfishSlot(st->sfSlot);
        }
        XC_LOGI("webos starfish: closed (submitted=%u bufferFull=%u)",
                st->submittedFrames, st->bufferFullCount);
    } else if (st->backend == ActiveBackend::Ndl) {
        std::unique_lock<std::shared_mutex> lock(g_ndlRwMutex);
        // Close only the video stream; keep NDL_DirectMediaInit initialized once per process.
        if (st->loaded) unloadNdlMediaLocked(*st);
        const uint64_t done = g_ndlCallbacksCompleted.load(std::memory_order_relaxed) - st->ndlDoneAtOpen;
        XC_LOGI("webos ndl: closed (fed=%llu submitted=%u done=%llu rejected=%llu lockWaits=%llu maxWaitUs=%llu)",
                static_cast<unsigned long long>(st->ndlFed),
                st->submittedFrames,
                static_cast<unsigned long long>(done),
                static_cast<unsigned long long>(st->ndlRejected),
                static_cast<unsigned long long>(g_ndlLockWaitCount.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_ndlLockWaitMaxUs.load(std::memory_order_relaxed)));
    }
    delete st;
    decoder_ = nullptr;
}

bool HwDecoder::supportsQhd() { return true; }

bool HwDecoder::init(int maxWidth, int maxHeight) {
    if (decoder_) return true;
    logWebosHardwareTelemetryOnce();

    const int initW = maxWidth > 0 ? maxWidth : 1920;
    const int initH = normalizeHeight(maxHeight);
    const char* envPlayer = std::getenv("PSBOX_WEBOS_PLAYER");
    const bool forceNdl = envPlayer && (std::strcmp(envPlayer, "ndl") == 0);

    // 1. Primary: StarfishMediaAPIs + AcbAPI (webOS 4.x) / ExportedWindow (webOS 5+)
    if (!forceNdl && !g_sfQuarantined.load(std::memory_order_acquire)) {
        bool sfAvail = false;
        {
            std::lock_guard<std::mutex> lk(g_sfProbeMutex);
            sfAvail = probeStarfishLocked();
        }
        if (sfAvail) {
            auto* st = new WebosHwState();
            st->backend = ActiveBackend::Starfish;
            st->width = initW;
            st->height = initH;
            bool prewarmed = false;
            if (g_appForeground.load(std::memory_order_acquire)) {
                st->sfSlot = openStarfishSlot(initW, initH);
                if (st->sfSlot) {
                    st->loaded = true;
                    prewarmed = true;
                } else {
                    XC_LOGW("webos hwdec: Starfish pre-warm failed for %dx%d, falling back to NDL", initW, initH);
                    delete st;
                    st = nullptr;
                }
            }
            if (st) {
                decoder_ = st;
                maxWidth_ = initW;
                maxHeight_ = initH;
                XC_LOGI("webos hwdec: initialized Starfish primary backend (%dx%d, plane=%s, prewarmed=%d)",
                        initW, initH, g_sf.plane == VideoPlaneMode::Acb ? "VP_ACB" : "VP_EXPORTED",
                        prewarmed ? 1 : 0);
                return true;
            }
        }
    }

    // 2. Secondary Fallback: Hardened video-only NDL DirectMedia
    std::unique_lock<std::shared_mutex> lock(g_ndlRwMutex);
    if (!ensureNdlInitializedLocked()) return false;
    auto* st = new WebosHwState();
    st->backend = ActiveBackend::Ndl;
    st->width = initW;
    st->height = initH;
    decoder_ = st;
    maxWidth_ = initW;
    maxHeight_ = initH;
    XC_LOGI("webos hwdec: initialized NDL fallback backend (v%d, %dx%d, video-only)",
            g_ndl.apiVersion, initW, initH);
    return true;
}

bool HwDecoder::ensureConfig(int width, int height, uint32_t, uint32_t) {
    auto* st = static_cast<WebosHwState*>(decoder_);
    if (!st) return false;
    const int w = width > 0 ? width : st->width;
    const int h = normalizeHeight(height);
    if (st->loaded && st->width == w && st->height == h) return true;

    if (st->backend == ActiveBackend::Starfish) {
        if (st->sfSlot) {
            XC_LOGI("webos starfish: reconfiguring %dx%d -> %dx%d", st->width, st->height, w, h);
            closeStarfishSlot(st->sfSlot);
            st->loaded = false;
        }
        st->width = w;
        st->height = h;
        st->sfSlot = openStarfishSlot(w, h);
        st->loaded = (st->sfSlot != nullptr);
        st->awaitingKey = true;
        st->keyframeRequested = false;
        if (!st->loaded && st->submittedFrames == 0) {
            return tryFallbackToNdl(*st, w, h);
        }
        return st->loaded;
    }

    if (st->backend == ActiveBackend::Ndl) {
        std::unique_lock<std::shared_mutex> lock(g_ndlRwMutex);
        if (st->loaded) {
            XC_LOGI("webos ndl: reconfiguring %dx%d -> %dx%d", st->width, st->height, w, h);
            unloadNdlMediaLocked(*st);
        }
        return loadNdlMediaLocked(*st, w, h);
    }
    return false;
}

bool HwDecoder::decode(const uint8_t* data, size_t len, uint64_t pts, Picture& out) {
    out = {};
    timing_ = {};
    auto* st = static_cast<WebosHwState*>(decoder_);
    if (!st || !data || len == 0) {
        out.error = true;
        return false;
    }

    // Backgrounding pause: unload Starfish cleanly and drop frames quietly until
    // foreground returns (matches gfn-webos crates/gfn-sink/src/video.rs:181-286).
    if (!g_appForeground.load(std::memory_order_acquire)) {
        if (st->backend == ActiveBackend::Starfish && st->sfSlot) {
            XC_LOGI("webos starfish: unloading pipeline on background");
            closeStarfishSlot(st->sfSlot);
            st->loaded = false;
            st->needsReopen = true;
            st->nextReopenMs = 0;
            st->awaitingKey = true;
            st->keyframeRequested = false;
        }
        out.pending = true;
        return false;
    }

    const int64_t t0 = monoUs();

    if (st->backend == ActiveBackend::Starfish) {
        if (st->needsReopen || !st->sfSlot) {
            const int64_t now = monoMs();
            if (st->nextReopenMs > now) {
                out.pending = true;
                return false;
            }
            if (st->sfSlot) closeStarfishSlot(st->sfSlot);
            st->sfSlot = openStarfishSlot(st->width, st->height);
            if (!st->sfSlot) {
                if (st->submittedFrames == 0 && tryFallbackToNdl(*st, st->width, st->height)) {
                    st->keyframeRequested = true;
                    out.pending = true;
                    out.requestKeyframe = true;
                    return false;
                }
                st->nextReopenMs = now + 500;
                if (st->reopenFailSinceMs == 0) st->reopenFailSinceMs = now;
                if (now - st->reopenFailSinceMs >= 10000) {
                    out.error = true;
                } else {
                    out.pending = true;
                }
                return false;
            }
            st->loaded = true;
            st->needsReopen = false;
            st->awaitingKey = true;
            st->keyframeRequested = false;
            st->reopenFailSinceMs = 0;
        }

        if (st->awaitingKey) {
            if (!hasSpsOrIdr(data, len)) {
                out.pending = true;
                if (!st->keyframeRequested) {
                    st->keyframeRequested = true;
                    out.requestKeyframe = true;
                }
                return false;
            }
            st->awaitingKey = false;
            st->keyframeRequested = false;
        }

        const char code = starfishFeed(*st->sfSlot, data, len);
        bool errSeen = false;
        {
            std::lock_guard<std::mutex> lk(st->sfSlot->mu);
            errSeen = st->sfSlot->errorSeen;
        }
        if (code == 'B') {
            ++st->bufferFullCount;
            if (st->bufferFullCount <= 5 || (st->bufferFullCount % 30 == 0)) {
                XC_LOGW("webos starfish: Feed BufferFull (#%u, %zu B), requesting keyframe",
                        st->bufferFullCount, len);
            }
            st->awaitingKey = true;
            st->keyframeRequested = true;
            out.pending = true;
            out.requestKeyframe = true;
            return false;
        }
        if (code != 'O' || errSeen) {
            if (st->errorLogs++ < 15) {
                XC_LOGW("webos starfish: Feed failed (code='%c' errSeen=%d %zu B), scheduling 500 ms reopen",
                        code, errSeen ? 1 : 0, len);
            }
            st->needsReopen = true;
            st->nextReopenMs = monoMs() + 500;
            st->awaitingKey = true;
            st->keyframeRequested = true;
            out.error = true;
            return false;
        }

        advanceAcbBinding(*st->sfSlot, st->width, st->height);
        ++st->submittedFrames;
        const uint32_t fedSinceCb = st->sfSlot->framesSinceProgressCb.fetch_add(1, std::memory_order_relaxed) + 1;
        if (fedSinceCb < 10) {
            st->sfSlot->flushAttemptMs = 0;
        } else {
            const uint32_t progCbs = st->sfSlot->progressCbCount.load(std::memory_order_relaxed);
            const int64_t lastCbMs = st->sfSlot->lastProgressCbMs.load(std::memory_order_acquire);
            const int64_t nowMs = monoMs();
            if (progCbs >= 5 && lastCbMs > 0 && fedSinceCb >= 60 && nowMs - lastCbMs >= 4000) {
                if (st->sfSlot->flushAttemptMs == 0) {
                    XC_LOGW("webos starfish: silent stall detected (%u frames, %lld ms since last cb); flushing",
                            fedSinceCb, static_cast<long long>(nowMs - lastCbMs));
                    st->sfSlot->flushAttemptMs = nowMs;
                    if (g_sf.flush) g_sf.flush(st->sfSlot->object);
                    st->awaitingKey = true;
                    st->keyframeRequested = true;
                    out.pending = true;
                    out.requestKeyframe = true;
                    return false;
                }
                if (nowMs - st->sfSlot->flushAttemptMs >= 2500) {
                    XC_LOGW("webos starfish: silent stall persisted after flush (%u frames); reopening pipeline",
                            fedSinceCb);
                    st->needsReopen = true;
                    st->nextReopenMs = nowMs;
                    st->awaitingKey = true;
                    st->keyframeRequested = true;
                    out.pending = true;
                    out.requestKeyframe = true;
                    return false;
                }
            }
        }
    } else if (st->backend == ActiveBackend::Ndl) {
        const int64_t lockT0 = monoUs();
        std::shared_lock<std::shared_mutex> slock(g_ndlRwMutex);
        const int64_t lockWaitUs = monoUs() - lockT0;
        if (lockWaitUs > 500) {
            g_ndlLockWaitCount.fetch_add(1, std::memory_order_relaxed);
            uint64_t prev = g_ndlLockWaitMaxUs.load(std::memory_order_relaxed);
            while (static_cast<uint64_t>(lockWaitUs) > prev &&
                   !g_ndlLockWaitMaxUs.compare_exchange_weak(prev, static_cast<uint64_t>(lockWaitUs))) {}
        }

        if (!st->loaded) {
            slock.unlock();
            std::unique_lock<std::shared_mutex> ulock(g_ndlRwMutex);
            if (!st->loaded && !loadNdlMediaLocked(*st, st->width, st->height)) {
                out.error = true;
                return false;
            }
            ulock.unlock();
            slock.lock();
        }
        if (st->awaitingKey) {
            if (!hasSpsOrIdr(data, len)) {
                out.pending = true;
                if (!st->keyframeRequested) {
                    st->keyframeRequested = true;
                    out.requestKeyframe = true;
                }
                return false;
            }
            st->awaitingKey = false;
            st->keyframeRequested = false;
        }
        const int64_t ptsMs = std::max<int64_t>(0, monoMs() - g_ndlStartMs.load(std::memory_order_acquire));
        int rc = -1;
        if (g_ndl.apiVersion == 2) {
            rc = g_ndl.videoPlay(const_cast<uint8_t*>(data), static_cast<unsigned int>(len), ptsMs);
        } else if (g_ndl.videoPlayCbV1) {
            rc = g_ndl.videoPlayCbV1(const_cast<uint8_t*>(data), static_cast<unsigned int>(len),
                                     static_cast<unsigned long long>(ndlMicrosNow()));
        } else {
            rc = g_ndl.videoPlayV1(const_cast<uint8_t*>(data), static_cast<unsigned int>(len));
        }
        ++st->ndlFed;
        reportNdlTelemetry(*st);
        if (rc != 0) {
            ++st->ndlRejected;
            if (st->errorLogs++ < 15 || (st->ndlRejected % 60 == 0)) {
                XC_LOGW("webos ndl: videoPlay(%zu B) rejected rc=%d err=%s (rejected=%llu), requesting keyframe",
                        len, rc, ndlErr(), static_cast<unsigned long long>(st->ndlRejected));
            }
            st->awaitingKey = true;
            st->keyframeRequested = true;
            out.pending = true;
            out.requestKeyframe = true;
            return false;
        }
        ++st->submittedFrames;
    } else {
        out.error = true;
        return false;
    }

    const int64_t t1 = monoUs();
    timing_.decodeUs = static_cast<uint64_t>(std::max<int64_t>(0, t1 - t0));
    out.directPresent = true;
    out.width = static_cast<uint32_t>(st->width);
    out.height = static_cast<uint32_t>(st->height);
    out.visibleHeight = st->height;
    out.pts = pts;
    return true;
}

#if defined(XC_TARGET_WEBOS)
namespace {

void dispatchStarfishCallbackHook(void* self, int type, long long num, const char* str) {
    FnSfCallbackHook real = g_sfRealCallbackHook.load(std::memory_order_acquire);
    if (!real) {
        resolveStarfishCallbackHook(g_sf.playerLib, reinterpret_cast<void*>(g_sf.loadWithCtx));
        real = g_sfRealCallbackHook.load(std::memory_order_acquire);
        if (!real) return;
    }

    SfSlot* slot = findSfSlot(self);
    if (!slot) {
        // Object owned by another in-process client: preserve libplayerAPIs behavior.
        real(self, type, num, str);
        return;
    }

    {
        std::lock_guard<std::mutex> lk(slot->gateMu);
        if (!slot->hookActive) {
            slot->dropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (slot->evidenceArmed) {
            slot->intercepted.fetch_add(1, std::memory_order_relaxed);
            if (slot->firstFeedNs.load(std::memory_order_relaxed) != 0) {
                slot->lastProgressCbMs.store(monoMs(), std::memory_order_release);
                slot->progressCbCount.fetch_add(1, std::memory_order_relaxed);
                slot->framesSinceProgressCb.store(0, std::memory_order_relaxed);
            }
        }
        ++slot->hookInflight;
    }

    real(self, type, num, str);

    {
        std::lock_guard<std::mutex> lk(slot->gateMu);
        if (slot->hookInflight > 0) {
            --slot->hookInflight;
            if (slot->hookInflight == 0) {
                slot->gateCv.notify_all();
            }
        }
    }
}

}  // namespace
#endif

void HwDecoder::releasePicture(const uint8_t*) {}

}  // namespace xc::media

#if defined(XC_TARGET_WEBOS)
extern "C" XC_SF_INTERPOSER_ATTR
void xc_sf_callback_hook_interposer(void* self, int type, long long num, const char* str) {
    xc::media::dispatchStarfishCallbackHook(self, type, num, str);
}
#endif
