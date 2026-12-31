// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Sound out on the PS5 (audio_out.h): libSceAudioOut's main port, fed by a
// thread of its own in 256-frame grains from the shared queue
// (audio_queue.h). audio_out_sdl.cpp and audio_out_null.cpp stand in
// elsewhere.
#include <cstddef>
#include <cstdint>
#include "media/audio_out.h"
#include "media/audio_out_common.h"

#include "input/controller.h"
#include "media/audio_queue.h"
#include "platform/platform.h"
#include "util/log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

extern "C" {
int sceAudioOutInit(void);
int sceAudioOutOpen(int userId, int type, int index, unsigned len, unsigned freq, unsigned param);
int sceAudioOutOutput(int handle, const void* ptr);
int sceAudioOutClose(int handle);
int sceAudioOutSetMixLevelPadSpk(int handle, int mixLevel);
int sceAudioOutSetPadSpkVolume(int handle, int volume);
}

namespace xc::media {

namespace {

constexpr int kRate = AudioQueue::kRate;
constexpr unsigned kGrain = 256;

std::mutex g_initMutex;
bool g_audioInitialised = false;
AudioOutputPortController g_controller;
std::mutex g_padSpkMutex;

bool isFatalPs5AudioOutError(int rc) {
    const uint32_t err = static_cast<uint32_t>(rc);
    return err == 0x80260001u ||  // SCE_AUDIO_OUT_ERROR_NOT_OPENED
           err == 0x80260003u ||  // SCE_AUDIO_OUT_ERROR_INVALID_PORT
           err == 0x80260012u;    // SCE_AUDIO_OUT_ERROR_TRANS_EVENT
}

bool ensureAudioOutInit() {
    std::lock_guard<std::mutex> lock(g_initMutex);
    if (g_audioInitialised) return true;
    int rc = sceAudioOutInit();
    if (rc < 0 && rc != static_cast<int>(0x8026000C) && rc != static_cast<int>(0x8026000E)) {
        XC_LOGE("sceAudioOutInit: 0x%08x", static_cast<unsigned>(rc));
        return false;
    }
    g_audioInitialised = true;
    return true;
}

std::atomic<int> g_padSpeakerVolume{100};

}  // namespace

void setPadSpeakerVolume(int percent) {
    g_padSpeakerVolume = std::clamp(percent, 0, 100);
}

int padSpeakerVolume() {
    return g_padSpeakerVolume.load();
}

bool audioStart() {
    if (g_controller.isRunning()) return true;
    if (!ensureAudioOutInit()) return false;

    AudioPortOps ops;
    ops.openPort = []() -> int {
        // Port 0 (MAIN): primary system output. PS5 OS automatically routes
        // to HDMI/TV or connected headphones (DualSense 3.5mm / USB / Bluetooth).
        return sceAudioOutOpen(0xFF, 0, 0, kGrain, kRate, 4);
    };
    ops.writePort = [](int handle, const float* interleavedStereo) -> int {
        if (interleavedStereo) {
            // Audio-to-Haptics on DualSense: 2nd-order IIR biquad lowpass filter & envelope kick
            int hapticsLvl = media::audioHapticsLevel();
            if (hapticsLvl > 0) {
                media::audioToHaptics().process(interleavedStereo, kGrain, hapticsLvl);
            }
        }
        return sceAudioOutOutput(handle, interleavedStereo);
    };
    ops.closePort = [](int handle) {
        sceAudioOutClose(handle);
    };
    ops.isFatalPortError = isFatalPs5AudioOutError;
    ops.nowMs = platform::nowMs;
    ops.onThreadStart = []() {
        platform::setThreadAffinity(platform::ThreadRole::Audio, "ps5_audio_out");
        platform::setThreadRealtimePriority();
    };

    AudioPortRecoveryConfig config;
    config.grainFrames = kGrain;
    config.failureThreshold = 5;

    if (!g_controller.start(audioQueue(), std::move(ops), config, 512u << 10)) {
        return false;
    }
    XC_LOGI("audio output open (PS5 48 kHz float stereo, auto-reopen enabled)");
    return true;
}

void audioStop() {
    g_controller.stop();
}

void audioPause() {
    if (g_controller.pause()) {
        XC_LOGI("audio output paused");
    }
}

void audioResume() {
    if (g_controller.resume()) {
        XC_LOGI("audio output resumed");
    }
}

bool audioIsPaused() {
    return g_controller.isPaused();
}

void audioHandleDeviceChange(bool) {}

bool playPadSpeakerAudio(const float* interleavedStereo, size_t frames) {
    if (!interleavedStereo || frames == 0) return false;
    int volPercent = g_padSpeakerVolume.load();
    if (volPercent <= 0) return true;  // 0% volume: silenced

    try {
        std::thread([pcm = std::vector<float>(interleavedStereo, interleavedStereo + frames * 2), volPercent]() {
        platform::setThreadAffinity(platform::ThreadRole::Audio, "ps5_pad_audio");
        std::lock_guard<std::mutex> padLock(g_padSpkMutex);

        // Ensure main audio port (TV / headset) is also running so the alert chime
        // is always audible even if PS5 OS controller speaker volume is muted or a
        // headset is connected. (audioStart also ensures sceAudioOutInit once under g_audioMutex.)
        audioStart();
        float gain = volPercent / 100.0f;

        int32_t userId = input::padUserId(0);
        if (userId < 0) userId = 0xFF;

        int padHandle = -1;
        int activeFormat = -1;
        // Formats: 3 = FloatMono (native DualSense pad speaker), 4 = FloatStereo, 0 = S16Mono, 1 = S16Stereo
        const int formatsToTry[] = {3, 4, 0, 1};
        for (int fmt : formatsToTry) {
            padHandle = sceAudioOutOpen(userId, 4 /* PADSPK */, 0, kGrain, kRate, fmt);
            if (padHandle >= 0) {
                activeFormat = fmt;
                XC_LOGI("pad speaker: opened port handle 0x%08x for user 0x%08x (fmt %d)", padHandle, userId, fmt);
                break;
            } else {
                XC_LOGW("pad speaker: sceAudioOutOpen(user 0x%08x, fmt %d) returned 0x%08x", userId, fmt, static_cast<unsigned>(padHandle));
            }
        }

        if (padHandle < 0) {
            XC_LOGW("pad speaker: failed to open controller speaker port, fallback to main audio");
            constexpr size_t kChunk = (kRate * 20) / 1000;
            std::vector<float> scaledPcm(pcm.size());
            for (size_t i = 0; i < pcm.size(); ++i) scaledPcm[i] = pcm[i] * gain;
            size_t total = scaledPcm.size() / 2;
            size_t off = 0;
            while (off < total) {
                size_t n = std::min(kChunk, total - off);
                audioPush(scaledPcm.data() + off * 2, n);
                off += n;
                if (off < total) platform::sleepMs(18);
            }
            return;
        }

        int rawVol = (volPercent * 127 + 50) / 100;
        sceAudioOutSetMixLevelPadSpk(padHandle, 32768);
        sceAudioOutSetPadSpkVolume(padHandle, rawVol);

        size_t totalFrames = pcm.size() / 2;
        size_t offset = 0;
        std::vector<float> mainChunk(kGrain * 2, 0.0f);

        if (activeFormat == 4) {
            std::vector<float> chunk(kGrain * 2, 0.0f);
            while (offset < totalFrames) {
                size_t n = std::min(static_cast<size_t>(kGrain), totalFrames - offset);
                std::fill(chunk.begin(), chunk.end(), 0.0f);
                for (size_t i = 0; i < n * 2; ++i) {
                    float s = pcm[offset * 2 + i] * gain;
                    chunk[i] = s;
                    mainChunk[i] = s;
                }
                audioPush(mainChunk.data(), n);
                sceAudioOutOutput(padHandle, chunk.data());
                offset += n;
            }
        } else if (activeFormat == 3) {
            std::vector<float> chunk(kGrain, 0.0f);
            while (offset < totalFrames) {
                size_t n = std::min(static_cast<size_t>(kGrain), totalFrames - offset);
                std::fill(chunk.begin(), chunk.end(), 0.0f);
                for (size_t i = 0; i < n; ++i) {
                    float l = pcm[(offset + i) * 2] * gain;
                    float r = pcm[(offset + i) * 2 + 1] * gain;
                    mainChunk[i * 2] = l;
                    mainChunk[i * 2 + 1] = r;
                    chunk[i] = 0.5f * (l + r);
                }
                audioPush(mainChunk.data(), n);
                sceAudioOutOutput(padHandle, chunk.data());
                offset += n;
            }
        } else if (activeFormat == 0) {
            std::vector<int16_t> chunk(kGrain, 0);
            while (offset < totalFrames) {
                size_t n = std::min(static_cast<size_t>(kGrain), totalFrames - offset);
                std::fill(chunk.begin(), chunk.end(), 0);
                for (size_t i = 0; i < n; ++i) {
                    float l = pcm[(offset + i) * 2] * gain;
                    float r = pcm[(offset + i) * 2 + 1] * gain;
                    mainChunk[i * 2] = l;
                    mainChunk[i * 2 + 1] = r;
                    float m = 0.5f * (l + r);
                    chunk[i] = static_cast<int16_t>(std::clamp(m * 32767.0f, -32768.0f, 32767.0f));
                }
                audioPush(mainChunk.data(), n);
                sceAudioOutOutput(padHandle, chunk.data());
                offset += n;
            }
        } else if (activeFormat == 1) {
            std::vector<int16_t> chunk(kGrain * 2, 0);
            while (offset < totalFrames) {
                size_t n = std::min(static_cast<size_t>(kGrain), totalFrames - offset);
                std::fill(chunk.begin(), chunk.end(), 0);
                for (size_t i = 0; i < n * 2; ++i) {
                    float s = pcm[offset * 2 + i] * gain;
                    mainChunk[i] = s;
                    chunk[i] = static_cast<int16_t>(std::clamp(s * 32767.0f, -32768.0f, 32767.0f));
                }
                audioPush(mainChunk.data(), n);
                sceAudioOutOutput(padHandle, chunk.data());
                offset += n;
            }
        }

        // Drain hardware buffer before closing PADSPK port
        sceAudioOutOutput(padHandle, nullptr);
        sceAudioOutClose(padHandle);
        XC_LOGI("pad speaker: alert chime playback completed successfully on DualSense + main audio");
    }).detach();
    } catch (const std::exception& e) {
        XC_LOGW("pad speaker: failed to spawn thread (%s)", e.what());
        return false;
    }

    return true;
}

bool hasPadSpeaker() {
    int32_t userId = input::padUserId(0);
    if (userId < 0) return false;
    static std::atomic<uint64_t> lastCheckMs{0};
    static std::atomic<bool> lastResult{false};
    uint64_t now = platform::nowMs();
    if (now - lastCheckMs.load() < 2000) {
        return lastResult.load();
    }
    std::unique_lock<std::mutex> lock(g_padSpkMutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        // Currently playing audio on PADSPK port
        lastCheckMs.store(now);
        lastResult.store(true);
        return true;
    }
    lastCheckMs.store(now);
    int padHandle = sceAudioOutOpen(userId, 4 /* PADSPK */, 0, kGrain, kRate, 3);
    if (padHandle >= 0) {
        sceAudioOutClose(padHandle);
        lastResult.store(true);
        return true;
    }
    lastResult.store(false);
    return false;
}

}  // namespace xc::media
