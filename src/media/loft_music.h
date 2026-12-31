// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/kart_sfx.h"

#include <cstdint>

namespace xc::media {

enum class LoftTrack : uint8_t {
    None, Apartment, Uno, Poker, KartMenu, KartPsbox, KartPalmeiras, KartCanion, KartNeon, Tcg, KartPodium, TcgVictory, TcgDefeat
};

struct CardAudioEvents {
    bool active = false;
    bool draw = false;
    bool place = false;
    bool attack = false;
};

struct LoftAudioScene {
    LoftTrack track = LoftTrack::None;
    KartAudioState kart{};
    CardAudioEvents cards{};
    bool musicEnabled = true;

    bool wantsMusic() const { return musicEnabled && track != LoftTrack::None; }
    bool wantsSfx() const { return kart.inRace || cards.active; }
    bool wantsAudio() const { return wantsMusic() || wantsSfx(); }
};

// Calibrated linear gain per track so Poker, Loft, Uno, TCG, and Kart cues stay balanced.
float loftMusicSceneGain(LoftTrack track, const KartAudioState& kart);

// The app frame publishes the scene. A worker keeps the active track buffered.
void setLoftMusicVolume(int percent);
int loftMusicVolume();
void updateLoftMusic(const LoftAudioScene& scene);
void stopLoftMusic();
void setLoftMusicBackgrounded(bool backgrounded);

// Hold across a stream player's lifetime, including start and teardown.
class LoftMusicStreamGuard {
public:
    LoftMusicStreamGuard();
    ~LoftMusicStreamGuard();
    LoftMusicStreamGuard(const LoftMusicStreamGuard&) = delete;
    LoftMusicStreamGuard& operator=(const LoftMusicStreamGuard&) = delete;
};

} // namespace xc::media
