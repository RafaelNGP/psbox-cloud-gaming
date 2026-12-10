// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string>

namespace xc::app {
enum SessionChoice { Reconnect, ShowClock, ClockSize, ClockPosition, ClockOpacity, ClockColor, ClockSkin, BasicFill, BasicAlpha, PeekGesture, SessionChoiceCount };
using SessionChoices = std::array<int, SessionChoiceCount>;
inline constexpr SessionChoices inheritedSession{-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
inline constexpr SessionChoices defaultSession{0,1,0,2,2,0,0,0,3,0};
enum ClockMode { ClockHidden = 0, ClockLastFive = 1, ClockWholeSession = 2 };
inline constexpr SessionChoices sessionChoiceCounts{2,3,3,6,4,8,10,5,5,2};

struct SessionPreferences {
    SessionChoices general = defaultSession;
    std::map<std::string, SessionChoices> games;
    SessionChoices overrides(const std::string& key) const {
        auto it = games.find(key);
        return it == games.end() ? inheritedSession : it->second;
    }
    SessionChoices effective(const std::string& key) const {
        auto values = overrides(key);
        for (size_t i = 0; i < values.size(); ++i)
            if (values[i] < 0) values[i] = general[i];
        return values;
    }
};

struct SessionClockRecord {
    std::string key;
    int64_t startUtc = 0;
    int limit = 0;
    bool skipReconnect = false;

    // Record a known start at provisioning for uncapped sessions, or when a
    // capped session first gives focus to the game after its preroll.
    int64_t open(const std::string& sessionKey, int reportedLimit, int64_t now, bool startKnown) {
        if (sessionKey.empty() || sessionKey != key) {
            key = sessionKey;
            startUtc = 0;
            limit = reportedLimit;
            skipReconnect = false;
        } else if (reportedLimit > 0) {
            limit = reportedLimit;
        }
        if (!key.empty() && startUtc == 0 && startKnown) startUtc = now;
        return startUtc > 0 && now >= startUtc ? now - startUtc : -1;
    }
};

inline int64_t estimatedSessionLeft(int64_t elapsed, int limit) {
    return elapsed < 0 || limit <= 0 ? -1 : std::max<int64_t>(0, limit - elapsed);
}
inline bool timerVisible(int64_t left, int mode) {
    return left >= 0 && (mode == ClockWholeSession || (mode == ClockLastFive && left <= 300));
}
inline constexpr int maxSessionRequeues = 2;

inline bool canRequeueSession(bool retryableEnd, bool reachedGame, int64_t accountTimeLeft) {
    return retryableEnd && reachedGame && accountTimeLeft != 0;
}

// The per-title cap is provided for free-tier titles. An exhausted account
// allowance takes precedence even if both clocks expire together.
inline bool endedFreeSession(bool expired, bool cloudGame, bool reachedGame, int sessionLimit,
                             bool freeAccount, bool accountTimeExhausted) {
    return expired && cloudGame && reachedGame && sessionLimit == 1800 && freeAccount && !accountTimeExhausted;
}

inline int64_t sessionRequeueDelayMs(int requeues) {
    return requeues >= 0 && requeues < maxSessionRequeues ? 2000LL << requeues : 0;
}
} // namespace xc::app
