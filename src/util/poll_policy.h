// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Pure polling, exponential backoff, HTTP 429 Retry-After, deadline, and
// +/-15% jitter helpers shared by Loft presence, RTC room polling, Kart
// online signaling/lobby, and Poker stakes polling.
#pragma once

#include "platform/platform.h"

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace xc::util {

// Fast, non-cryptographic jitter sample (seeded once from platform entropy / clock).
inline uint32_t nextJitterSample() {
    static std::atomic<uint64_t> state{0};
    uint64_t s = state.load(std::memory_order_relaxed);
    if (s == 0) {
        uint64_t seed = 0;
        unsigned char bytes[8]{};
        if (platform::randomBytes(bytes, sizeof(bytes))) {
            for (unsigned char b : bytes) seed = (seed << 8) | b;
        }
        if (seed == 0) seed = platform::nowUs() ^ 0x9E3779B97F4A7C15ULL;
        if (seed == 0) seed = 0xD1B54A32D192ED03ULL;
        state.compare_exchange_strong(s, seed, std::memory_order_relaxed);
        s = state.load(std::memory_order_relaxed);
    }
    uint64_t next = s + 0x9E3779B97F4A7C15ULL;
    while (!state.compare_exchange_weak(s, next, std::memory_order_relaxed)) {
        next = s + 0x9E3779B97F4A7C15ULL;
    }
    uint64_t z = next;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z = z ^ (z >> 31);
    return static_cast<uint32_t>(z);
}

// Applies +/-15% jitter around `baseMs` using `sample`, keeping result >= 100 ms (when baseMs > 0).
inline uint64_t applyJitterMs(uint64_t baseMs, uint32_t sample) {
    if (baseMs == 0) return 0;
    const uint64_t factor = 850ULL + static_cast<uint64_t>(sample % 301u);  // [850, 1150]
    const uint64_t out = (baseMs * factor + 500ULL) / 1000ULL;
    return std::max<uint64_t>(100ULL, out);
}

inline uint64_t jitteredMs(uint64_t baseMs) {
    return applyJitterMs(baseMs, nextJitterSample());
}

inline float applyJitterSec(float baseSec, uint32_t sample) {
    if (baseSec <= 0.0f) return 0.0f;
    const float factor = 0.85f + static_cast<float>(sample % 301u) * 0.001f;  // [0.85, 1.15]
    return std::max(0.1f, baseSec * factor);
}

inline float jitteredSec(float baseSec) {
    return applyJitterSec(baseSec, nextJitterSample());
}

// Exponential backoff with cap and optional HTTP 429 Retry-After floor (seconds).
inline uint64_t errorBackoffMs(int errorStreak, uint64_t baseMs, uint64_t maxMs,
                               int httpStatus, int retryAfterSec) {
    const int step = std::clamp(errorStreak, 1, 10);
    const uint64_t shift = static_cast<uint64_t>(std::min(step - 1, 6));
    uint64_t delay = std::min(maxMs, baseMs << shift);
    if (httpStatus == 429 || retryAfterSec > 0) {
        const int sec = std::clamp(retryAfterSec > 0 ? retryAfterSec : 5, 1, 120);
        delay = std::max<uint64_t>(delay, static_cast<uint64_t>(sec) * 1000ULL);
    }
    return delay;
}

// Adaptive poll interval (before jitter) for Loft host Room::tickVisitors:
// - Full room: 5000 ms
// - Active room (visitors connected / pending offer / pending drops): 1000 ms
// - Empty solo room: progressive 1s -> 3s -> 5s -> 12s (reduces ~60 req/min to ~5 req/min)
inline uint64_t roomPollBaseMs(int connectedVisitors, int maxVisitors, bool hasPendingWork, int emptyStreak) {
    if (connectedVisitors >= maxVisitors) return 5000ULL;
    if (connectedVisitors > 0 || hasPendingWork) return 1000ULL;
    if (emptyStreak < 3) return 1000ULL;
    if (emptyStreak < 6) return 3000ULL;
    if (emptyStreak < 9) return 5000ULL;
    return 12000ULL;
}

// Kart Online P2P signaling poll policy:
// - Enforces a hard handshake deadline (default 20 s) so unanswered peers stop polling.
// - Progressively backs off rtc_poll from 750 ms -> 1500 ms -> 3000 ms instead of 500 ms forever.
inline constexpr uint64_t kKartP2pSignalDeadlineMs = 20000ULL;

inline bool kartP2pSignalExpired(uint64_t startedAtMs, uint64_t nowMs,
                                 uint64_t deadlineMs = kKartP2pSignalDeadlineMs) {
    return startedAtMs > 0 && nowMs >= startedAtMs && (nowMs - startedAtMs) >= deadlineMs;
}

inline uint64_t kartP2pSignalIntervalMs(int pollCount) {
    if (pollCount < 4) return 750ULL;
    if (pollCount < 8) return 1500ULL;
    return 3000ULL;
}

}  // namespace xc::util
