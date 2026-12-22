// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS audio output backend using SDL2 (48 kHz float stereo, 20 ms period).
#include "media/audio_out.h"
#include "media/audio_queue.h"
#include "util/log.h"

#include <SDL2/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace xc::media {

bool webosNdlAudioActive();
bool webosNdlPlayAudio(const float* interleavedStereo, size_t frames);

namespace {

std::mutex g_mutex;
SDL_AudioDeviceID g_dev = 0;
bool g_initedAudio = false;
std::atomic<bool> g_paused{false};
std::atomic<int> g_padSpeakerVolume{100};

void SDLCALL audioCallback(void*, Uint8* stream, int len) {
    if (len <= 0) return;
    const size_t frames = static_cast<size_t>(len) / (2 * sizeof(float));
    float* out = reinterpret_cast<float*>(stream);
    audioQueue().pull(out, frames);
    const int hapticsLvl = audioHapticsLevel();
    if (hapticsLvl > 0) {
        audioToHaptics().process(out, frames, hapticsLvl);
    }
    if (webosNdlAudioActive()) {
        webosNdlPlayAudio(out, frames);
        std::memset(stream, 0, static_cast<size_t>(len));
    }
}

}  // namespace

bool audioStart() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_dev != 0) return true;
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            XC_LOGE("webos audio: SDL_InitSubSystem(AUDIO): %s", SDL_GetError());
            return false;
        }
        g_initedAudio = true;
    }
    SDL_AudioSpec want{}, have{};
    want.freq = AudioQueue::kRate;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 960;  // 20 ms matches PulseAudio/Opus frame period on LG TVs
    want.callback = audioCallback;
    g_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_dev == 0) {
        XC_LOGE("webos audio: SDL_OpenAudioDevice: %s", SDL_GetError());
        if (g_initedAudio) SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_initedAudio = false;
        return false;
    }
    audioQueue().open();
    SDL_PauseAudioDevice(g_dev, 0);
    XC_LOGI("webos audio: open (driver=%s freq=%d ch=%d samples=%d)",
            SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?",
            have.freq, have.channels, have.samples);
    return true;
}

void audioStop() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_dev == 0) return;
    audioQueue().close();
    SDL_CloseAudioDevice(g_dev);
    g_dev = 0;
    audioQueue().clear();
    g_paused = false;
    if (g_initedAudio) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    g_initedAudio = false;
}

void audioPause() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_dev == 0 || g_paused) return;
    SDL_PauseAudioDevice(g_dev, 1);
    g_paused = true;
}

void audioResume() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_dev == 0 || !g_paused) return;
    SDL_PauseAudioDevice(g_dev, 0);
    g_paused = false;
}

bool audioIsPaused() { return g_paused.load(); }

void setPadSpeakerVolume(int percent) { g_padSpeakerVolume = std::clamp(percent, 0, 100); }
int padSpeakerVolume() { return g_padSpeakerVolume.load(); }

bool playPadSpeakerAudio(const float* interleavedStereo, size_t frames) {
    if (!interleavedStereo || frames == 0) return false;
    const int vol = g_padSpeakerVolume.load();
    if (vol <= 0) return true;
    audioStart();
    const float gain = vol / 100.0f;
    std::vector<float> pcm(frames * 2);
    for (size_t i = 0; i < frames * 2; ++i) pcm[i] = interleavedStereo[i] * gain;
    std::thread([pcm = std::move(pcm)]() {
        constexpr size_t kChunk = (AudioQueue::kRate * 20) / 1000;
        const size_t total = pcm.size() / 2;
        size_t off = 0;
        while (off < total) {
            const size_t n = std::min(kChunk, total - off);
            audioPush(pcm.data() + off * 2, n);
            off += n;
            if (off < total) SDL_Delay(18);
        }
    }).detach();
    return true;
}

bool hasPadSpeaker() { return false; }

}  // namespace xc::media
