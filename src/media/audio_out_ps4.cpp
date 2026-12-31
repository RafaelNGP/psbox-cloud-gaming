// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstddef>
#include <cstdint>
#include "media/audio_out.h"
#include "media/audio_out_common.h"
#include "media/audio_queue.h"
#include "platform/platform.h"
#include "util/log.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <utility>

extern "C" {
int sceAudioOutInit(void);
int sceAudioOutOpen(int userId, int type, int index, unsigned len, unsigned freq, unsigned param);
int sceAudioOutOutput(int handle, const void* ptr);
int sceAudioOutClose(int handle);
int sceAudioOutSetMixLevelPadSpk(int handle, int mixLevel);
int sceAudioOutSetPadSpkVolume(int handle, int volume);
int sceSysmoduleLoadModuleInternal(uint32_t id);
}

namespace xc::media {

namespace {

constexpr int kRate = AudioQueue::kRate;
constexpr unsigned kGrain = 256;

std::mutex g_initMutex;
bool g_initialised = false;
AudioOutputPortController g_controller;
std::atomic<int> g_padSpeakerVolume{100};

bool isFatalAudioOutError(int rc) {
    const uint32_t err = static_cast<uint32_t>(rc);
    return err == 0x80260001u ||  // ORBIS_AUDIO_OUT_ERROR_NOT_OPENED
           err == 0x80260003u ||  // ORBIS_AUDIO_OUT_ERROR_INVALID_PORT
           err == 0x80260012u;    // ORBIS_AUDIO_OUT_ERROR_TRANS_EVENT
}

bool ensureAudioOutInitialized() {
    std::lock_guard<std::mutex> lock(g_initMutex);
    if (g_initialised) return true;
    sceSysmoduleLoadModuleInternal(0x80000001);  // AUDIOOUT
    const int rc = sceAudioOutInit();
    if (rc < 0 && rc != static_cast<int>(0x8026000C) && rc != static_cast<int>(0x8026000E)) {
        XC_LOGE("sceAudioOutInit: 0x%08x", static_cast<unsigned>(rc));
        return false;
    }
    g_initialised = true;
    return true;
}

}  // namespace

void setPadSpeakerVolume(int percent) {
    g_padSpeakerVolume = std::clamp(percent, 0, 100);
}

int padSpeakerVolume() {
    return g_padSpeakerVolume.load();
}

bool audioStart() {
    if (g_controller.isRunning()) return true;
    if (!ensureAudioOutInitialized()) return false;

    AudioPortOps ops;
    ops.openPort = []() -> int {
        // Type 0 = Main port, format 4 = Float stereo (SCE_AUDIO_OUT_PARAM_FORMAT_FLOAT_STEREO)
        return sceAudioOutOpen(0xFF, 0, 0, kGrain, kRate, 4);
    };
    ops.writePort = [](int handle, const float* interleavedStereo) -> int {
        return sceAudioOutOutput(handle, interleavedStereo);
    };
    ops.closePort = [](int handle) {
        sceAudioOutClose(handle);
    };
    ops.isFatalPortError = isFatalAudioOutError;
    ops.nowMs = platform::nowMs;
    ops.onThreadStart = []() {
        platform::setThreadAffinity(platform::ThreadRole::Audio, "ps4_audio_out");
        platform::setThreadRealtimePriority();
    };

    AudioPortRecoveryConfig config;
    config.grainFrames = kGrain;

    if (!g_controller.start(audioQueue(), std::move(ops), config, 512u << 10)) {
        return false;
    }
    XC_LOGI("audio output open (PS4 48 kHz float stereo)");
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

bool playPadSpeakerAudio(const float*, size_t) {
    return false;
}

bool hasPadSpeaker() {
    return false;
}

}  // namespace xc::media
