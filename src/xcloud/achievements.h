// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Xbox Live Achievements service.
#pragma once

#include <atomic>
#include <string>
#include <unordered_map>
#include <vector>

namespace xc::xcloud {

struct Achievement {
    std::string id;
    std::string name;
    std::string description;
    std::string lockedDescription;
    std::string iconUrl;
    int gamerscore = 0;
    bool unlocked = false;
    bool isSecret = false;
    std::string timeUnlocked;
    double progressCurrent = 0.0;
    double progressTarget = 0.0;
    int progressPercent = 0;
    bool hasProgress = false;
};

struct TitleAchievements {
    int unlockedCount = 0;
    int totalCount = 0;
    int unlockedGamerscore = 0;
    int totalGamerscore = 0;
    std::vector<Achievement> items;
};

// Fetches achievements for a title from achievements.xboxlive.com.
// `xblAuth`: "XBL3.0 x=...;token" for http://xboxlive.com.
// `xuid`: user's XUID.
// `xboxTitleId`: decimal string Xbox Title ID.
// `language`: language tag (e.g. "pt-BR", "en-US").
bool fetchTitleAchievements(const std::string& xblAuth, const std::string& xuid,
                            const std::string& xboxTitleId, TitleAchievements& out,
                            std::string& err, const std::string& language = "en-US");

// Persistent disk cache helpers for achievement lists & icon artwork.
bool isSafeAchievementCacheToken(const std::string& token);
std::string achievementListCachePath(const std::string& cacheDir, const std::string& xboxTitleId,
                                     const std::string& language);
std::string achievementIconCachePath(const std::string& cacheDir, const std::string& xboxTitleId,
                                     const std::string& achId);
bool loadCachedTitleAchievements(const std::string& cacheDir, const std::string& xboxTitleId,
                                 const std::string& language, TitleAchievements& out);
bool saveCachedTitleAchievements(const std::string& cacheDir, const std::string& xboxTitleId,
                                 const std::string& language, const TitleAchievements& in);
bool fetchAndCacheAchievementIcon(const std::string& cacheDir, const std::string& xboxTitleId,
                                  const std::string& achId, const std::string& remoteUrl,
                                  std::string& outBytes);
size_t prefetchAchievementIcons(const std::string& cacheDir, const std::string& xboxTitleId,
                                const TitleAchievements& ach,
                                const std::atomic<bool>* stopFlag = nullptr);

struct AchievementTitleHistoryItem {
    std::string titleId;
    std::string name;
    std::string titleType;
    std::string platform;
    int earnedAchievements = 0;
    int currentGamerscore = 0;
    int maxGamerscore = 0;
    std::string lastUnlock;
    std::string displayImage;
};

// Fetches user's achievement title history across all pages from achievements.xboxlive.com.
bool fetchAchievementHistoryTitles(const std::string& xblAuth, const std::string& xuid,
                                   std::vector<AchievementTitleHistoryItem>& outTitles,
                                   std::string& err, const std::string& language = "en-US");

// Fetches display images for a list of title IDs via TitleHub batch decoration.
bool fetchTitleHubBatchImages(const std::string& xblAuth,
                              const std::vector<std::string>& titleIds,
                              std::unordered_map<std::string, std::string>& outImages,
                              std::string& err, const std::string& language = "en-US");

}  // namespace xc::xcloud
