// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Sound out on the desktop (audio_out.h): SDL3's default playback device,
// 48 kHz float stereo, pulling from the shared queue (audio_queue.h) as the
// device asks for more (silence on underrun). It asks for 256-frame device
// buffers, as the PS5's grain; the system may give others (logged).
// Both routes play on the default device (the system picks the speakers or
// a headset).
#include <cstddef>
#include "media/audio_out.h"

#include "media/audio_queue.h"
#include "util/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>
#include <thread>

namespace xc::media {

namespace {

std::mutex g_mutex;  // start / stop
SDL_AudioStream* g_stream = nullptr;
bool g_wantedOpen = false;
bool g_initedAudio = false;  // SDL's audio subsystem started here (not by the shell)
std::atomic<bool> g_audioPaused{false};
std::vector<float> g_buffer;  // the device thread's

// SDL's device thread: `needed` more bytes wanted.
void SDLCALL feed(void*, SDL_AudioStream* stream, int needed, int) {
    if (needed <= 0) return;
    size_t frames = (static_cast<size_t>(needed) + 2 * sizeof(float) - 1) / (2 * sizeof(float));
    if (g_buffer.size() < frames * 2) g_buffer.resize(frames * 2);
    audioQueue().pull(g_buffer.data(), frames);
    int hapticsLvl = audioHapticsLevel();
    if (hapticsLvl > 0) {
        audioToHaptics().process(g_buffer.data(), frames, hapticsLvl);
    }
    SDL_PutAudioStreamData(stream, g_buffer.data(), static_cast<int>(frames * 2 * sizeof(float)));
}

bool openStreamLocked() {
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            XC_LOGE("SDL audio: %s", SDL_GetError());
            return false;
        }
        g_initedAudio = true;
    }
#if defined(__ANDROID__)
    // Match 10.0 ms @ 48 kHz (480 frames = 1 GFN Opus frame, half of an xCloud 20 ms frame).
    // Avoids the non-integer 5.3 ms (256-frame) Rockchip AudioFlinger throttling while
    // cutting AAudio pull granularity in half vs 960 frames (20 ms) to reduce underruns & lag.
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "480");
#else
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "256");
#endif
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, AudioQueue::kRate};
    g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, nullptr);
    if (!g_stream) {
        XC_LOGE("SDL_OpenAudioDeviceStream (playback): %s", SDL_GetError());
        return false;
    }
    SDL_AudioSpec device{};
    int frames = 0;
    SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(g_stream), &device, &frames);
    audioQueue().open();
    if (!g_audioPaused.load()) {
        SDL_ResumeAudioStreamDevice(g_stream);
    }
    const char* driver = SDL_GetCurrentAudioDriver();
    XC_LOGI("audio output open (48 kHz float stereo; SDL %s device: %d Hz, %d channels, %d-frame buffer, %.1f ms)",
            driver ? driver : "?", device.freq, device.channels, frames,
            device.freq > 0 ? frames * 1000.0 / device.freq : 0.0);
    return true;
}

}  // namespace

bool audioStart() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_stream) {
        if (SDL_GetAudioStreamDevice(g_stream) != 0) return true;
        XC_LOGW("SDL audio output device lost; reopening default playback device");
        SDL_DestroyAudioStream(g_stream);
        g_stream = nullptr;
    }
    if (!openStreamLocked()) {
        if (g_initedAudio) SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_initedAudio = false;
        return false;
    }
    g_wantedOpen = true;
    return true;
}

void audioStop() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_wantedOpen = false;
    if (!g_stream) {
        audioQueue().close();
        audioQueue().clear();
        g_audioPaused = false;
        if (g_initedAudio) SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_initedAudio = false;
        return;
    }
    audioQueue().close();
    SDL_DestroyAudioStream(g_stream);  // the device with it; no more feeding once it returns
    g_stream = nullptr;
    audioQueue().clear();
    g_audioPaused = false;
    if (g_initedAudio) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    g_initedAudio = false;
    XC_LOGI("audio output closed");
}

void audioPause() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_wantedOpen || g_audioPaused) return;
    if (g_stream) SDL_PauseAudioStreamDevice(g_stream);
    g_audioPaused = true;
    XC_LOGI("audio output paused");
}

void audioResume() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_wantedOpen || !g_audioPaused) return;
    g_audioPaused = false;
    if (!g_stream || SDL_GetAudioStreamDevice(g_stream) == 0) {
        if (g_stream) {
            SDL_DestroyAudioStream(g_stream);
            g_stream = nullptr;
        }
        openStreamLocked();
    } else {
        SDL_ResumeAudioStreamDevice(g_stream);
    }
    XC_LOGI("audio output resumed");
}

bool audioIsPaused() {
    return g_audioPaused.load();
}

void audioHandleDeviceChange(bool removed) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_wantedOpen) return;
    const bool dead = !g_stream || SDL_GetAudioStreamDevice(g_stream) == 0;
    if (!removed && !dead) return;
    if (g_stream) {
        SDL_DestroyAudioStream(g_stream);
        g_stream = nullptr;
    }
    XC_LOGI("SDL audio device %s; reopening default playback device", removed ? "removed" : "added");
    openStreamLocked();
}

static std::atomic<int> g_padSpeakerVolume{100};

void setPadSpeakerVolume(int percent) {
    g_padSpeakerVolume = std::clamp(percent, 0, 100);
}

int padSpeakerVolume() {
    return g_padSpeakerVolume.load();
}

bool playPadSpeakerAudio(const float* interleavedStereo, size_t frames) {
    if (!interleavedStereo || frames == 0) return false;
    int vol = g_padSpeakerVolume.load();
    if (vol <= 0) return true;
    audioStart();
    float gain = vol / 100.0f;
    std::vector<float> pcm(frames * 2);
    for (size_t i = 0; i < frames * 2; ++i) pcm[i] = interleavedStereo[i] * gain;
    std::thread([pcm = std::move(pcm)]() {
        constexpr size_t kRate = AudioQueue::kRate;
        constexpr size_t kChunk = (kRate * 20) / 1000;
        size_t total = pcm.size() / 2;
        size_t off = 0;
        while (off < total) {
            size_t n = std::min(kChunk, total - off);
            audioPush(pcm.data() + off * 2, n);
            off += n;
            if (off < total) SDL_Delay(18);
        }
    }).detach();
    return true;
}

bool hasPadSpeaker() {
    return false;
}

}  // namespace xc::media
