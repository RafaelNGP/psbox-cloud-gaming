// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS hardware H.264 video decoder (and coordinated PCM audio handoff)
// via libNDL_directmedia.so.1 (NDL DirectMedia API v2, webOS 5+).
// Loaded dynamically via dlopen so builds remain portable and fall back cleanly
// to FFmpeg software decode if NDL fails to initialize.
#include "media/hw_decoder.h"
#include "util/log.h"

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace xc::media {

namespace {

// Exact ABI definitions from libndl-media/NDL_directmedia_types.h (API v2, webOS 5+).
// Defined directly here because the SDK header's _REPLACE_ENUM/_REPLACE_STRUCT
// deprecation macros conflict with typedef names under GCC 16 C++.
using ResourceReleased = void (*)(const char* type);
using NDLMediaLoadCallback = void (*)(int, long long, const char*);

enum NdlDirectMediaAppState : int {
    kAppStateForeground = 0,
    kAppStateBackground = 1,
};

enum NdlVideoType : int {
    kVideoTypeH264 = 1,
};

enum NdlAudioType : int {
    kAudioTypePcm = 1,
};

enum NdlPcmSampleRate : int {
    kPcmSampleRate48kHz = 1,
};

struct NdlDirectAudioPcmInfo {
    NdlAudioType type;
    int unknown1;
    const char* format;
    const char* layout;
    const char* channelMode;
    NdlPcmSampleRate sampleRate;
};

struct NdlDirectMediaDataInfo {
    struct {
        int width;
        int height;
        NdlVideoType type;
        int unknown1;
    } video;
    union {
        NdlAudioType type;
        NdlDirectAudioPcmInfo pcm;
        char padding[32];
    } audio;
};

static_assert(sizeof(NdlDirectMediaDataInfo::video) == 16, "NDL video info ABI mismatch");
static_assert(sizeof(NdlDirectMediaDataInfo::audio) == 32, "NDL audio info ABI mismatch");
static_assert(sizeof(NdlDirectMediaDataInfo) == 48, "NDL media info ABI mismatch");

using FnInit = int (*)(const char*, ResourceReleased);
using FnQuit = int (*)(void);
using FnLoad = int (*)(NdlDirectMediaDataInfo*, NDLMediaLoadCallback);
using FnUnload = int (*)(void);
using FnGetError = const char* (*)(void);
using FnSetAppState = int (*)(NdlDirectMediaAppState);
using FnVideoPlay = int (*)(void*, unsigned int, long long);
using FnVideoSetArea = int (*)(int, int, int, int);
using FnVideoFlush = int (*)(void);
using FnVideoGetBufLen = int (*)(int*);
using FnAudioPlay = int (*)(void*, unsigned int, long long);

struct NdlSymbols {
    void* lib = nullptr;
    FnInit init = nullptr;
    FnQuit quit = nullptr;
    FnLoad load = nullptr;
    FnUnload unload = nullptr;
    FnGetError getError = nullptr;
    FnSetAppState setAppState = nullptr;
    FnVideoPlay videoPlay = nullptr;
    FnVideoSetArea videoSetArea = nullptr;
    FnVideoFlush videoFlush = nullptr;
    FnVideoGetBufLen videoGetBufLen = nullptr;
    FnAudioPlay audioPlay = nullptr;
    bool attempted = false;
    bool ok = false;
};

NdlSymbols g_ndl;
std::mutex g_ndlMutex;
std::atomic<bool> g_ndlAudioActive{false};
std::atomic<bool> g_ndlSessionReady{false};
std::atomic<int64_t> g_ndlStartUs{0};
std::vector<int16_t> g_pcmScratch;

int64_t monoUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

const char* ndlErrLocked() {
    if (!g_ndl.getError) return "(no error string)";
    const char* e = g_ndl.getError();
    return (e && *e) ? e : "(empty)";
}

bool loadSymbolsLocked() {
    if (g_ndl.attempted) return g_ndl.ok;
    g_ndl.attempted = true;
    g_ndl.lib = dlopen("libNDL_directmedia.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!g_ndl.lib) {
        g_ndl.lib = dlopen("libNDL_directmedia.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!g_ndl.lib) {
        XC_LOGW("webos ndl: dlopen failed: %s", dlerror());
        return false;
    }
    auto sym = [](const char* name) { return dlsym(g_ndl.lib, name); };
    g_ndl.init = reinterpret_cast<FnInit>(sym("NDL_DirectMediaInit"));
    g_ndl.quit = reinterpret_cast<FnQuit>(sym("NDL_DirectMediaQuit"));
    g_ndl.load = reinterpret_cast<FnLoad>(sym("NDL_DirectMediaLoad"));
    g_ndl.unload = reinterpret_cast<FnUnload>(sym("NDL_DirectMediaUnload"));
    g_ndl.getError = reinterpret_cast<FnGetError>(sym("NDL_DirectMediaGetError"));
    g_ndl.setAppState = reinterpret_cast<FnSetAppState>(sym("NDL_DirectMediaSetAppState"));
    g_ndl.videoPlay = reinterpret_cast<FnVideoPlay>(sym("NDL_DirectVideoPlay"));
    g_ndl.videoSetArea = reinterpret_cast<FnVideoSetArea>(sym("NDL_DirectVideoSetArea"));
    g_ndl.videoFlush = reinterpret_cast<FnVideoFlush>(sym("NDL_DirectVideoFlushRenderBuffer"));
    g_ndl.videoGetBufLen = reinterpret_cast<FnVideoGetBufLen>(sym("NDL_DirectVideoGetRenderBufferLength"));
    g_ndl.audioPlay = reinterpret_cast<FnAudioPlay>(sym("NDL_DirectAudioPlay"));

    g_ndl.ok = (g_ndl.init && g_ndl.quit && g_ndl.load && g_ndl.unload && g_ndl.videoPlay);
    if (!g_ndl.ok) {
        XC_LOGW("webos ndl: required symbols missing in libNDL_directmedia");
    }
    return g_ndl.ok;
}

void onResourceReleased(const char* type) {
    XC_LOGW("webos ndl: resource released (%s)", type ? type : "?");
    g_ndlAudioActive.store(false, std::memory_order_release);
}

void onMediaLoad(int type, long long numValue, const char* strValue) {
    XC_LOGI("webos ndl: event type=%d val=%lld str=%s",
            type, numValue, strValue ? strValue : "");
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

struct NdlDecoderState {
    int width = 1920;
    int height = 1080;
    bool inited = false;
    bool loaded = false;
    bool awaitingKey = true;
    uint32_t errorLogs = 0;
    uint32_t submittedFrames = 0;
};

int normalizeHeight(int h) {
    if (h == 1088) return 1080;
    return h > 0 ? h : 1080;
}

bool loadMediaLocked(NdlDecoderState& st, int w, int h) {
    w = w > 0 ? w : 1920;
    h = normalizeHeight(h);
    NdlDirectMediaDataInfo info{};
    info.video.width = w;
    info.video.height = h;
    info.video.type = kVideoTypeH264;
    info.video.unknown1 = 0;
    info.audio.pcm.type = kAudioTypePcm;
    info.audio.pcm.unknown1 = 0;
    info.audio.pcm.format = "S16LE";
    info.audio.pcm.layout = "interleaved";
    info.audio.pcm.channelMode = "stereo";
    info.audio.pcm.sampleRate = kPcmSampleRate48kHz;

    const int rc = g_ndl.load(&info, onMediaLoad);
    if (rc != 0) {
        XC_LOGE("webos ndl: NDL_DirectMediaLoad(%dx%d, H264+PCM48k) failed rc=%d err=%s",
                w, h, rc, ndlErrLocked());
        return false;
    }
    if (g_ndl.videoSetArea) {
        const int arc = g_ndl.videoSetArea(0, 0, 1920, 1080);
        if (arc != 0) {
            XC_LOGW("webos ndl: NDL_DirectVideoSetArea(0,0,1920,1080) rc=%d err=%s",
                    arc, ndlErrLocked());
        }
    }
    st.width = w;
    st.height = h;
    st.loaded = true;
    st.awaitingKey = true;
    g_ndlStartUs.store(monoUs(), std::memory_order_release);
    if (g_ndl.audioPlay) {
        g_ndlAudioActive.store(true, std::memory_order_release);
    }
    XC_LOGI("webos ndl: loaded H264 %dx%d + PCM 48kHz stereo (audioPlay=%d)",
            w, h, g_ndl.audioPlay ? 1 : 0);
    return true;
}

}  // namespace

bool webosNdlAudioActive() {
    return g_ndlAudioActive.load(std::memory_order_acquire);
}

bool webosNdlPlayAudio(const float* interleavedStereo, size_t frames) {
    if (!interleavedStereo || frames == 0) return false;
    if (!g_ndlAudioActive.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lock(g_ndlMutex);
    if (!g_ndlAudioActive.load(std::memory_order_relaxed) || !g_ndl.audioPlay) return false;
    const size_t samples = frames * 2;
    if (g_pcmScratch.size() < samples) g_pcmScratch.resize(samples);
    for (size_t i = 0; i < samples; ++i) {
        const float s = std::clamp(interleavedStereo[i], -1.0f, 1.0f);
        g_pcmScratch[i] = static_cast<int16_t>(s * 32767.0f);
    }
    const int64_t ptsUs = std::max<int64_t>(0, monoUs() - g_ndlStartUs.load(std::memory_order_acquire));
    const unsigned int bytes = static_cast<unsigned int>(samples * sizeof(int16_t));
    const int rc = g_ndl.audioPlay(g_pcmScratch.data(), bytes, ptsUs);
    return rc == 0;
}

void webosNdlSetForeground(bool fg) {
    std::lock_guard<std::mutex> lock(g_ndlMutex);
    if (!g_ndlSessionReady.load(std::memory_order_acquire) || !g_ndl.setAppState) return;
    g_ndl.setAppState(fg ? kAppStateForeground : kAppStateBackground);
}

HwDecoder::~HwDecoder() {
    auto* st = static_cast<NdlDecoderState*>(decoder_);
    if (!st) return;
    g_ndlAudioActive.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_ndlMutex);
        if (st->loaded && g_ndl.unload) {
            if (g_ndl.videoFlush) g_ndl.videoFlush();
            g_ndl.unload();
            XC_LOGI("webos ndl: unloaded (%u frames submitted)", st->submittedFrames);
        }
        if (st->inited && g_ndl.quit) {
            g_ndl.quit();
            g_ndlSessionReady.store(false, std::memory_order_release);
            XC_LOGI("webos ndl: quit");
        }
    }
    delete st;
    decoder_ = nullptr;
}

bool HwDecoder::supportsQhd() { return true; }

bool HwDecoder::init(int maxWidth, int maxHeight) {
    if (decoder_) return true;
    std::lock_guard<std::mutex> lock(g_ndlMutex);
    if (!loadSymbolsLocked()) return false;
    const int rc = g_ndl.init("org.psbox.cloudgaming", onResourceReleased);
    if (rc != 0) {
        XC_LOGE("webos ndl: NDL_DirectMediaInit failed rc=%d err=%s", rc, ndlErrLocked());
        return false;
    }
    if (g_ndl.setAppState) {
        g_ndl.setAppState(kAppStateForeground);
    }
    auto* st = new NdlDecoderState();
    st->width = maxWidth > 0 ? maxWidth : 1920;
    st->height = normalizeHeight(maxHeight);
    st->inited = true;
    decoder_ = st;
    maxWidth_ = st->width;
    maxHeight_ = st->height;
    g_ndlSessionReady.store(true, std::memory_order_release);
    XC_LOGI("webos ndl: initialized (initial %dx%d)", st->width, st->height);
    return true;
}

bool HwDecoder::ensureConfig(int width, int height, uint32_t, uint32_t) {
    auto* st = static_cast<NdlDecoderState*>(decoder_);
    if (!st || !st->inited) return false;
    const int w = width > 0 ? width : st->width;
    const int h = normalizeHeight(height);
    std::lock_guard<std::mutex> lock(g_ndlMutex);
    if (st->loaded && st->width == w && st->height == h) return true;
    if (st->loaded) {
        g_ndlAudioActive.store(false, std::memory_order_release);
        if (g_ndl.videoFlush) g_ndl.videoFlush();
        g_ndl.unload();
        st->loaded = false;
        st->awaitingKey = true;
        XC_LOGI("webos ndl: reconfiguring %dx%d -> %dx%d", st->width, st->height, w, h);
    }
    return loadMediaLocked(*st, w, h);
}

bool HwDecoder::decode(const uint8_t* data, size_t len, uint64_t pts, Picture& out) {
    out = {};
    timing_ = {};
    auto* st = static_cast<NdlDecoderState*>(decoder_);
    if (!st || !st->inited || !data || len == 0) {
        out.error = true;
        return false;
    }

    const int64_t t0 = monoUs();
    {
        std::lock_guard<std::mutex> lock(g_ndlMutex);
        if (!st->loaded && !loadMediaLocked(*st, st->width, st->height)) {
            out.error = true;
            return false;
        }
        if (st->awaitingKey) {
            if (!hasSpsOrIdr(data, len)) {
                out.pending = true;
                return false;
            }
            st->awaitingKey = false;
        }
        const int64_t ptsUs = std::max<int64_t>(0, t0 - g_ndlStartUs.load(std::memory_order_acquire));
        const int rc = g_ndl.videoPlay(const_cast<uint8_t*>(data), static_cast<unsigned int>(len), ptsUs);
        if (rc != 0) {
            if (st->errorLogs++ < 15) {
                XC_LOGW("webos ndl: NDL_DirectVideoPlay(%zu B) failed rc=%d err=%s",
                        len, rc, ndlErrLocked());
            }
            out.error = true;
            return false;
        }
        ++st->submittedFrames;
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

}  // namespace xc::media
