// SPDX-License-Identifier: GPL-3.0-or-later
// What joins the frame interpolator to the display and to the controller,
// header-only so that builds without them link.
#pragma once

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace xc::media {

// Set by the display when it can put pixel buffers on the screen itself.
struct VideoSink {
    void (*show)(void* cvPixelBuffer, bool real, double decodedAt) = nullptr;
    void (*stop)() = nullptr;
};
inline VideoSink g_videoSink;
// Stream pictures (decoded or in-between) that have reached the screen.
inline std::atomic<uint64_t> g_videoOnScreen{0};
// The setting (or XC_FRAME_INTERP=1); read at every picture.
inline std::atomic<bool> g_interpWanted{false};
// The display's layer stopped working: pictures go the ordinary way again.
inline std::atomic<bool> g_videoSinkBroken{false};

inline uint64_t interpNowMs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// Until then no in-between pictures are made: each real one is shown at once.
// That is when the player is looking for a reaction.
inline std::atomic<uint64_t> g_interpBypassUntil{0};
constexpr uint64_t kBypassMs = 300;

// Notices a control starting after a quiet spell, or a stick or the mouse
// turning back. Input thread (the main loop) only.
struct InputWatch {
    uint64_t lastActive = 0;
    struct Dir {
        float x = 0, y = 0;
        uint64_t at = 0;
    } left, right, mouse;

    bool turned(Dir& d, float x, float y, float floor, uint64_t now) {
        const float len = std::sqrt(x * x + y * y);
        if (len < floor) return false;
        x /= len, y /= len;
        const bool back = d.at && now - d.at < 400 && x * d.x + y * d.y < -0.3f;
        d = {x, y, now};
        return back;
    }
    void note(bool active, bool reversed, uint64_t now) {
        const bool onset = active && now - lastActive > 300;
        if (active) lastActive = now;
        if (onset || reversed) g_interpBypassUntil.store(now + kBypassMs, std::memory_order_relaxed);
    }
};

}  // namespace xc::media
