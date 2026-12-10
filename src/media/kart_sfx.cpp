// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/kart_sfx.h"

#include "media/audio_queue.h"
#include "platform/platform.h"
#include "util/log.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace xc::media {
namespace {
constexpr float kSourceToOutput = 24000.0f / AudioQueue::kRate;
constexpr std::array kFiles{"engine", "skid", "boost-start", "boost-loop", "boost-end", "impact", "jump", "splash"};
}

void KartSfx::load() {
    const auto base = platform::assetDir() + "/loft/sfx/kart/";
    for (size_t i = 0; i < clips_.size(); ++i) {
        std::string bytes;
        if (!platform::readFile(base + kFiles[i] + ".pcm", bytes) || bytes.size() % 2 != 0 ||
            bytes.size() < 4 || bytes.size() > 24000 * 2 * 5) {
            XC_LOGW("Kart SFX asset unavailable: %s", kFiles[i]);
            continue;
        }
        auto& clip = clips_[i];
        clip.resize(bytes.size() / 2);
        for (size_t n = 0; n < clip.size(); ++n) {
            const auto lo = static_cast<uint8_t>(bytes[n * 2]);
            const auto hi = static_cast<uint8_t>(bytes[n * 2 + 1]);
            clip[n] = static_cast<int16_t>(lo | static_cast<unsigned>(hi) << 8);
        }
    }
    loaded_ = true;
}

void KartSfx::silence() {
    voices_ = {};
    enginePitch_ = 0.7f;
    splashWait_ = impactWait_ = 0;
}

void KartSfx::release() {
    clips_ = {};
    loaded_ = false;
    state_ = {};
    silence();
}

void KartSfx::update(const KartAudioState& state) {
    if (!state.inRace) {
        if (loaded_) release();
        return;
    }
    if (!state.active) {
        if (state_.active) silence();
        state_ = state;
        return;
    }
    if (!loaded_) load();
    if (state_.active) {
        if (state.impacts != state_.impacts && impactWait_ == 0) {
            play(Impact, 0.50f);
            impactWait_ = AudioQueue::kRate / 6;
        }
        if (state.jumps != state_.jumps && voices_[Jump].gain == 0.0f) play(Jump, 0.28f);
        if (!state.boosting && state_.boosting) play(BoostEnd, 0.24f);
    }
    if (state.boosting && (!state_.active || !state_.boosting)) {
        voices_[BoostEnd] = {};
        play(BoostStart, 0.32f);
    }
    state_ = state;
}

void KartSfx::play(Clip clip, float gain, float pitch) {
    if (!clips_[clip].empty()) voices_[clip] = {0.0f, gain, pitch};
}

float KartSfx::sample(Clip clip, bool loop) {
    auto& voice = voices_[clip];
    const auto& pcm = clips_[clip];
    if (pcm.empty() || voice.gain <= 0.0f) return 0.0f;
    const auto size = pcm.size();
    const auto frame = static_cast<size_t>(voice.cursor);
    const auto next = frame + 1 < size ? frame + 1 : (loop ? 0 : frame);
    const float frac = voice.cursor - static_cast<float>(frame);
    const float value = (pcm[frame] + (pcm[next] - pcm[frame]) * frac) * (voice.gain / 32768.0f);
    voice.cursor += kSourceToOutput * voice.pitch;
    if (voice.cursor >= size) {
        if (loop) voice.cursor -= static_cast<float>(size);
        else voice.gain = 0.0f;
    }
    return value;
}

float KartSfx::loopSample(Clip clip, float target) {
    auto& voice = voices_[clip];
    voice.gain += (target - voice.gain) * 0.0020f;
    if (target == 0.0f && voice.gain < 0.0001f) {
        voice.gain = 0.0f;
        return 0.0f;
    }
    return sample(clip, true);
}

void KartSfx::mix(float* stereo, size_t frames) {
    if (!state_.active) return;

    const float speed = std::clamp(state_.speed, 0.0f, 1.4f);
    const float engineTarget = (state_.throttle ? 0.40f : 0.14f) + speed * 0.08f;
    const float pitchTarget = 0.70f + speed * 0.68f + (state_.throttle ? 0.16f : 0.0f);
    const float skidTarget = state_.drifting && !state_.inWater && speed > 0.18f ? 0.07f + 0.025f * speed : 0.0f;
    const bool splashing = state_.inWater && state_.throttle && speed > 0.10f;

    for (size_t i = 0; i < frames; ++i) {
        if (impactWait_ > 0) --impactWait_;
        if (splashWait_ > 0) --splashWait_;
        if (splashing && splashWait_ == 0) {
            play(Splash, 0.14f + speed * 0.12f, 0.9f + speed * 0.22f);
            splashWait_ = static_cast<size_t>(AudioQueue::kRate * (0.63f - std::min(speed, 1.0f) * 0.28f));
        }
        // Preserve the tail of the splash before starting a new one at a faster cadence.
        if (splashing && voices_[Splash].gain > 0.0f && splashWait_ < 2400)
            voices_[Splash].gain *= 0.997f;

        enginePitch_ += (pitchTarget - enginePitch_) * 0.0014f;
        voices_[Engine].pitch = enginePitch_;
        const float boostTarget = state_.boosting && voices_[BoostStart].gain == 0.0f ? 0.25f : 0.0f;
        const float fx = loopSample(Engine, engineTarget) + loopSample(Skid, skidTarget) +
                         loopSample(BoostLoop, boostTarget) + sample(BoostStart, false) + sample(BoostEnd, false) +
                         sample(Impact, false) + sample(Jump, false) + sample(Splash, false);
        stereo[i * 2] = std::clamp(stereo[i * 2] + fx, -1.0f, 1.0f);
        stereo[i * 2 + 1] = std::clamp(stereo[i * 2 + 1] + fx, -1.0f, 1.0f);
    }
}

} // namespace xc::media
