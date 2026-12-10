// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xc::media {

struct KartAudioState {
    bool inRace = false;
    bool active = false;
    bool throttle = false;
    bool drifting = false;
    bool boosting = false;
    bool inWater = false;
    float speed = 0.0f; // fraction of the kart class's usual road speed
    uint32_t impacts = 0;
    uint32_t jumps = 0;
};

// Mixes the player's kart into the existing Loft stereo output. No device or thread of its own.
class KartSfx {
public:
    void update(const KartAudioState& state);
    void mix(float* stereo, size_t frames);
    void release();

private:
    enum Clip : size_t { Engine, Skid, BoostStart, BoostLoop, BoostEnd, Impact, Jump, Splash, ClipCount };
    struct Voice {
        float cursor = 0.0f;
        float gain = 0.0f;
        float pitch = 1.0f;
    };

    void load();
    void play(Clip clip, float gain, float pitch = 1.0f);
    float sample(Clip clip, bool loop);
    float loopSample(Clip clip, float target);
    void silence();

    std::array<std::vector<int16_t>, ClipCount> clips_;
    std::array<Voice, ClipCount> voices_{};
    KartAudioState state_{};
    bool loaded_ = false;
    size_t splashWait_ = 0;
    size_t impactWait_ = 0;
    float enginePitch_ = 0.7f;
};

} // namespace xc::media
