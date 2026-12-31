// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/loft_music.h"

#include "media/audio_out.h"
#include "media/audio_queue.h"
#include "platform/platform.h"
#include "util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

namespace xc::media {
namespace {

constexpr size_t kBlockBytes = 1024;
constexpr uint32_t kBlockFrames = 1017;
constexpr size_t kQueueTarget = AudioQueue::kRate * 85 / 1000;
constexpr size_t kQueueLow = AudioQueue::kRate * 45 / 1000;
constexpr float kMusicGain = 0.32f;
// Gain per Loft/minigame cue, calibrated to ~-30 dBFS across all 12 .ima tracks
// (fixes Poker +7.85 dB over Loft and the ~10 dB loudness spread).
float sceneMusicGain(LoftTrack track, const KartAudioState& kart) {
    float gain;
    switch (track) {
        case LoftTrack::Apartment: return 0.32f;
        case LoftTrack::Uno: return 0.26f;
        case LoftTrack::Poker: return 0.125f;
        case LoftTrack::Tcg: return 0.18f;
        case LoftTrack::KartMenu: return 0.145f;
        case LoftTrack::KartPodium: return 0.165f;
        case LoftTrack::TcgVictory: return 0.17f;
        case LoftTrack::TcgDefeat: return 0.19f;
        case LoftTrack::KartPsbox: gain = 0.112f; break;
        case LoftTrack::KartPalmeiras: gain = 0.138f; break;
        case LoftTrack::KartCanion: gain = 0.305f; break;
        case LoftTrack::KartNeon: gain = 0.235f; break;
        default: return kMusicGain;
    }
    return kart.active && kart.throttle ? gain * 0.78f : gain;
}
constexpr std::array kNames{"", "loft", "uno", "poker", "kart-menu", "kart-psbox",
                            "kart-palmeiras", "kart-canion", "kart-neon", "tcg", "kart-podio", "tcg-vitoria", "tcg-derrota"};

constexpr std::array kSteps{
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,
    73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,
    449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,
    2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,
    7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,
    24623,27086,29794,32767,
};
constexpr std::array kIndexDelta{-1,-1,-1,-1,2,4,6,8};

uint32_t little32(const uint8_t* b) {
    return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
}

struct CloseFile {
    void operator()(std::FILE* file) const { std::fclose(file); }
};

class MusicFile {
public:
    bool open(LoftTrack track) {
        auto path = platform::assetDir() + "/loft/music/" + kNames[static_cast<size_t>(track)] + ".ima";
        file_.reset(std::fopen(path.c_str(), "rb"));
        std::array<uint8_t, 12> header{};
        if (!file_ || std::fread(header.data(), 1, header.size(), file_.get()) != header.size() ||
            std::memcmp(header.data(), "LFT1", 4) != 0) return false;
        looping_ = track != LoftTrack::TcgVictory && track != LoftTrack::TcgDefeat;
        frames_ = little32(header.data() + 4);
        loop_ = little32(header.data() + 8);
        return frames_ <= 24000u * 600 && frames_ > loop_;
    }

    void close() {
        file_.reset();
        cursor_ = 0;
        loadedBlock_ = UINT32_MAX;
    }

    bool finished() const { return file_ && !looping_ && cursor_ >= frames_; }

    bool read(float& left, float& right) {
        if (finished()) {
            left = right = 0.0f;
            return true;
        }
        if (cursor_ >= frames_) cursor_ = loop_;
        const auto block = cursor_ / kBlockFrames;
        if (block != loadedBlock_ && !decodeBlock(block)) return false;
        const auto index = (cursor_++ % kBlockFrames) * 2;
        left = decoded_[index] / 32768.0f;
        right = decoded_[index + 1] / 32768.0f;
        return true;
    }

private:
    bool decodeBlock(uint32_t block) {
        std::array<uint8_t, kBlockBytes> data{};
        const auto offset = 12L + static_cast<long>(block) * static_cast<long>(kBlockBytes);
        // Sequential blocks use stdio's read buffer. Seek on the loop or initial block.
        if (block != loadedBlock_ + 1 && std::fseek(file_.get(), offset, SEEK_SET) != 0) return false;
        if (std::fread(data.data(), 1, data.size(), file_.get()) != data.size()) return false;
        for (size_t channel = 0; channel < 2; ++channel) {
            const auto* header = data.data() + 4 * channel;
            int predictor = static_cast<int16_t>(header[0] | unsigned(header[1]) << 8);
            int stepIndex = std::min<int>(88, header[2]);
            size_t frame = 0;
            decoded_[2 * frame++ + channel] = static_cast<int16_t>(predictor);
            for (size_t group = 8; group < data.size(); group += 8) {
                for (size_t i = 0; i < 4; ++i) {
                    const auto pair = data[group + channel * 4 + i];
                    for (unsigned shift : {0u, 4u}) {
                        const unsigned code = (pair >> shift) & 15;
                        const int step = kSteps[stepIndex];
                        int delta = step >> 3;
                        if (code & 1) delta += step >> 2;
                        if (code & 2) delta += step >> 1;
                        if (code & 4) delta += step;
                        predictor = std::clamp(predictor + ((code & 8) ? -delta : delta), -32768, 32767);
                        stepIndex = std::clamp(stepIndex + kIndexDelta[code & 7], 0, 88);
                        decoded_[2 * frame++ + channel] = static_cast<int16_t>(predictor);
                    }
                }
            }
        }
        loadedBlock_ = block;
        return true;
    }

    std::unique_ptr<std::FILE, CloseFile> file_;
    std::array<int16_t, kBlockFrames * 2> decoded_{};
    bool looping_ = true;
    uint32_t frames_ = 0, loop_ = 0, cursor_ = 0, loadedBlock_ = UINT32_MAX;
};

// Three short mono effects mixed into the existing Loft audio queue.
class CardSfx {
public:
    void update(const CardAudioEvents& events) {
        if (!events.active) {
            if (loaded_[0] || loaded_[1] || loaded_[2]) release();
            return;
        }
        if (events.draw) play(0, "draw");
        if (events.place) play(1, "place");
        if (events.attack) play(2, "attack");
    }

    void mix(float* stereo, size_t frames) {
        constexpr std::array gains{0.55f, 0.25f, 0.36f};
        std::array<size_t, gains.size()> counts{};
        size_t end = 0;
        for (size_t i = 0; i < clips_.size(); ++i) {
            counts[i] = std::min(frames, (clips_[i].size() - offsets_[i]) / 2);
            end = std::max(end, counts[i]);
        }
        for (size_t f = 0; f < end; ++f) {
            float fx = 0.0f;
            for (size_t i = 0; i < clips_.size(); ++i) {
                if (f >= counts[i]) continue;
                const auto& bytes = clips_[i];
                auto& offset = offsets_[i];
                const auto lo = static_cast<uint8_t>(bytes[offset++]);
                const auto hi = static_cast<uint8_t>(bytes[offset++]);
                const auto sample = static_cast<int16_t>(lo | unsigned(hi) << 8);
                fx += static_cast<float>(sample) * (gains[i] / 32768.0f);
            }
            stereo[f * 2] = std::clamp(stereo[f * 2] + fx, -1.0f, 1.0f);
            stereo[f * 2 + 1] = std::clamp(stereo[f * 2 + 1] + fx, -1.0f, 1.0f);
        }
    }

    void release() { *this = {}; }

private:
    void play(size_t index, const char* name) {
        if (!loaded_[index]) {
            auto& clip = clips_[index];
            const auto path = platform::assetDir() + "/loft/sfx/tcg/" + name + ".pcm";
            if (!platform::readFile(path, clip) || clip.empty() || clip.size() % 2 != 0 ||
                clip.size() > AudioQueue::kRate * 2 * 3) {
                clip.clear();
                XC_LOGW("Card SFX asset unavailable: %s", name);
            }
            loaded_[index] = true;
        }
        offsets_[index] = 0;
    }

    std::array<std::string, 3> clips_{};
    std::array<size_t, 3> offsets_{};
    std::array<bool, 3> loaded_{};
};

std::mutex mutex;
std::mutex sceneMutex;
std::condition_variable sceneChanged;
platform::Thread musicWorker;
LoftAudioScene nextScene;
bool scenePending = false;
bool stopping = false;
MusicFile music;
KartSfx kartSfx;
CardSfx cardSfx;
LoftTrack requested = LoftTrack::None;
LoftTrack musicTrack = LoftTrack::None;
LoftTrack failedMusicTrack = LoftTrack::None;
bool ownsAudio = false;
bool backgrounded = false;
bool streaming = false;
float lastLeft = 0.0f, lastRight = 0.0f;
size_t fadeFrames = 0;
float currentMusicGain = 0.0f;
std::atomic<int> g_loftMusicVolume{100};

void closeMusicLocked() {
    music.close();
    musicTrack = LoftTrack::None;
    lastLeft = lastRight = 0.0f;
    fadeFrames = 0;
}

void stopLocked() {
    if (ownsAudio) {
        audioStop();
        ownsAudio = false;
    }
    closeMusicLocked();
    failedMusicTrack = LoftTrack::None;
    kartSfx.release();
    cardSfx.release();
    requested = LoftTrack::None;
}

void fillLoftMusic(const LoftAudioScene& scene) {
    const auto track = scene.track;
    const bool wantMusic = scene.wantsMusic();
    const bool wantSfx = scene.wantsSfx();
    const bool wantAudio = scene.wantsAudio();
    std::lock_guard<std::mutex> lock(mutex);
    if (streaming || backgrounded || !wantAudio) {
        if (ownsAudio || requested != LoftTrack::None || musicTrack != LoftTrack::None) stopLocked();
        return;
    }
    if (track != requested) {
        requested = track;
        failedMusicTrack = LoftTrack::None;
    }
    if (!wantMusic) {
        if (musicTrack != LoftTrack::None) closeMusicLocked();
        failedMusicTrack = LoftTrack::None;
    } else if (track != musicTrack && track != failedMusicTrack) {
        closeMusicLocked();
        if (!music.open(track)) {
            failedMusicTrack = track;
            XC_LOGW("Loft music asset unavailable: %s (keeping SFX active)", kNames[static_cast<size_t>(track)]);
        } else {
            musicTrack = track;
            lastLeft = lastRight = 0.0f;
            fadeFrames = 2400;
            currentMusicGain = sceneMusicGain(track, scene.kart);
        }
    }

    const bool musicPlayable = wantMusic && musicTrack == track && !music.finished();
    if (!musicPlayable && !wantSfx) {
        // Music asset unavailable or one-shot fanfare finished and no SFX active.
        if (ownsAudio && musicTrack == LoftTrack::None) {
            stopLocked();
            requested = track;
            if (wantMusic) failedMusicTrack = track;
        }
        return;
    }

    if (!ownsAudio) {
        // Another subsystem can own the device during noninteractive diagnostics.
        if (audioQueue().isOpen() || !audioStart()) {
            closeMusicLocked();
            return;
        }
        ownsAudio = true;
        audioQueue().setRefill(0);
    }

    kartSfx.update(scene.kart);
    cardSfx.update(scene.cards);
    const auto queued = audioQueue().queuedFrames();
    if (queued >= kQueueLow) return;
    std::array<float, kQueueTarget * 2> samples{};
    const size_t frames = (kQueueTarget - queued) & ~size_t{1};
    if (frames == 0) return;

    if (musicPlayable) {
        const float userVol = std::clamp(g_loftMusicVolume.load(std::memory_order_relaxed), 0, 100) / 100.0f;
        if (userVol <= 0.0f) {
            currentMusicGain = 0.0f;
        } else {
            const float targetMusicGain = sceneMusicGain(track, scene.kart) * userVol;
            for (size_t i = 0; i < frames; i += 2) {
                float left = 0.0f, right = 0.0f;
                if (!music.read(left, right)) {
                    closeMusicLocked();
                    failedMusicTrack = track;  // Retry only when the scene changes or music re-enables.
                    XC_LOGW("Loft music read failed: %s (falling back to silence for music, keeping SFX)",
                            kNames[static_cast<size_t>(track)]);
                    std::fill(samples.begin() + static_cast<ptrdiff_t>(i * 2),
                              samples.begin() + static_cast<ptrdiff_t>(frames * 2), 0.0f);
                    break;
                }
                currentMusicGain += (targetMusicGain - currentMusicGain) * 0.0009f;
                const float gain = currentMusicGain * (1.0f - static_cast<float>(fadeFrames) / 2400.0f);
                if (fadeFrames) fadeFrames -= 2;
                left *= gain;
                right *= gain;
                samples[i * 2] = (lastLeft + left) * 0.5f;
                samples[i * 2 + 1] = (lastRight + right) * 0.5f;
                samples[i * 2 + 2] = lastLeft = left;
                samples[i * 2 + 3] = lastRight = right;
            }
        }
    }
    kartSfx.mix(samples.data(), frames);
    cardSfx.mix(samples.data(), frames);
    audioPush(samples.data(), frames);
}

void runLoftMusic() {
    LoftAudioScene scene;
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(sceneMutex);
            const auto changed = [] { return scenePending || stopping; };
            if (!scene.wantsAudio()) sceneChanged.wait(lock, changed);
            else sceneChanged.wait_for(lock, std::chrono::milliseconds(5), changed);
            if (stopping) break;
            scene = nextScene;
            nextScene.cards.draw = nextScene.cards.place = nextScene.cards.attack = false;
            scenePending = false;
        }
        fillLoftMusic(scene);
    }
    std::lock_guard<std::mutex> lock(mutex);
    stopLocked();
}

} // namespace

float loftMusicSceneGain(LoftTrack track, const KartAudioState& kart) {
    return sceneMusicGain(track, kart);
}

void setLoftMusicVolume(int percent) {
    g_loftMusicVolume.store(std::clamp(percent, 0, 100), std::memory_order_relaxed);
}

int loftMusicVolume() {
    return g_loftMusicVolume.load(std::memory_order_relaxed);
}

void updateLoftMusic(const LoftAudioScene& scene) {
    std::lock_guard<std::mutex> lock(sceneMutex);
    if (!musicWorker.joinable()) {
        if (!scene.wantsAudio()) return;
        stopping = false;
        if (!platform::startThread(musicWorker, runLoftMusic, 512u << 10)) return;
    }
    const auto previous = nextScene;
    nextScene = scene;
    if (previous.track == scene.track && previous.cards.active && scene.cards.active) {
        nextScene.cards.draw |= previous.cards.draw;
        nextScene.cards.place |= previous.cards.place;
        nextScene.cards.attack |= previous.cards.attack;
    }
    scenePending = true;
    sceneChanged.notify_one();
}

void stopLoftMusic() {
    {
        std::lock_guard<std::mutex> lock(sceneMutex);
        stopping = true;
        sceneChanged.notify_one();
    }
    if (musicWorker.joinable()) musicWorker.join();
}

void setLoftMusicBackgrounded(bool value) {
    std::lock_guard<std::mutex> lock(mutex);
    backgrounded = value;
    if (backgrounded) stopLocked();
}

LoftMusicStreamGuard::LoftMusicStreamGuard() {
    std::lock_guard<std::mutex> lock(mutex);
    streaming = true;
    stopLocked();
}

LoftMusicStreamGuard::~LoftMusicStreamGuard() {
    std::lock_guard<std::mutex> lock(mutex);
    streaming = false;
}

} // namespace xc::media
