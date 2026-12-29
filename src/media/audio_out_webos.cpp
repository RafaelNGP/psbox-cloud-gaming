// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// LG webOS audio output backend using SDL2 (48 kHz S16LSB stereo, 10 ms period).
// Decoupled completely from Starfish (needAudio=false) and NDL DirectMedia so
// audio callbacks never contend with hardware video decoding.
#include "media/audio_out.h"
#include "media/audio_queue.h"
#include "util/log.h"

#include <SDL2/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace xc::media {

namespace {

std::mutex g_mutex;
SDL_AudioDeviceID g_dev = 0;
bool g_initedAudio = false;
std::atomic<bool> g_paused{false};
std::atomic<int> g_padSpeakerVolume{100};
std::vector<float> g_pullScratch;

void SDLCALL audioCallback(void*, Uint8* stream, int len) {
    if (len <= 0) return;
    const size_t samples = static_cast<size_t>(len) / sizeof(int16_t);
    const size_t frames = samples / 2;
    if (g_pullScratch.size() < samples) g_pullScratch.resize(samples);
    audioQueue().pull(g_pullScratch.data(), frames);
    const int hapticsLvl = audioHapticsLevel();
    if (hapticsLvl > 0) {
        audioToHaptics().process(g_pullScratch.data(), frames, hapticsLvl);
    }
    int16_t* out = reinterpret_cast<int16_t*>(stream);
    for (size_t i = 0; i < samples; ++i) {
        const float s = std::clamp(g_pullScratch[i], -1.0f, 1.0f);
        out[i] = static_cast<int16_t>(s * 32767.0f);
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
    want.format = AUDIO_S16LSB;
    want.channels = 2;
    want.samples = 480;  // 10 ms low-latency period (matches gfn-webos)
    want.callback = audioCallback;
    g_pullScratch.resize(static_cast<size_t>(want.samples) * 2);
    g_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_dev == 0) {
        XC_LOGE("webos audio: SDL_OpenAudioDevice: %s", SDL_GetError());
        if (g_initedAudio) SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_initedAudio = false;
        return false;
    }
    audioQueue().open();
    SDL_PauseAudioDevice(g_dev, 0);
    XC_LOGI("webos audio: open SDL2 independent (driver=%s freq=%d fmt=0x%x ch=%d samples=%d)",
            SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?",
            have.freq, static_cast<unsigned>(have.format), have.channels, have.samples);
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
    if (!audioStart()) return false;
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
