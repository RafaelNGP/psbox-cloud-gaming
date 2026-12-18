// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "xcloud/achievements.h"

#include "net/http.h"
#include "platform/platform.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace xc::xcloud {

namespace {

bool parseJsonDouble(const json::Value& v, double& out) {
    if (v.isNumber()) {
        double d = v.asNumber();
        if (std::isfinite(d)) {
            out = d;
            return true;
        }
        return false;
    }
    if (v.isString()) {
        const std::string& s = v.asString();
        if (s.empty()) return false;
        char* end = nullptr;
        double d = std::strtod(s.c_str(), &end);
        if (end && end != s.c_str() && std::isfinite(d)) {
            out = d;
            return true;
        }
    }
    return false;
}

std::string normalizeHttpsImageUrl(std::string url) {
    if (url.empty()) return url;
    if (url.rfind("http://images-eds.xboxlive.com/", 0) == 0) {
        url = "https://images-eds-ssl.xboxlive.com/" + url.substr(std::strlen("http://images-eds.xboxlive.com/"));
    } else if (url.rfind("http://", 0) == 0) {
        url = "https://" + url.substr(7);
    } else if (url.rfind("//", 0) == 0) {
        url = "https:" + url;
    }
    return url;
}

}  // namespace

bool fetchTitleAchievements(const std::string& xblAuth, const std::string& xuid,
                            const std::string& xboxTitleId, TitleAchievements& out,
                            std::string& err, const std::string& language) {
    if (xblAuth.empty()) {
        err = "xblAuth empty";
        return false;
    }
    if (xboxTitleId.empty()) {
        err = "xboxTitleId empty";
        return false;
    }

    out = TitleAchievements{};
    std::string continuationToken;
    int page = 0;
    constexpr int kMaxPages = 30; // Up to 3000 achievements

    while (page < kMaxPages) {
        net::Request req;
        req.method = "GET";
        std::string baseUrl = !xuid.empty() ?
            "https://achievements.xboxlive.com/users/xuid(" + xuid + ")/achievements?titleId=" + xboxTitleId + "&maxItems=100" :
            "https://achievements.xboxlive.com/users/me/achievements?titleId=" + xboxTitleId + "&maxItems=100";
        if (!continuationToken.empty()) {
            baseUrl += "&continuationToken=" + continuationToken;
        }
        req.url = baseUrl;
        req.headers = {
            {"Authorization", xblAuth},
            {"x-xbl-contract-version", "2"},
            {"Accept-Language", language.empty() ? "en-US" : language}
        };

        auto r = net::perform(req);
        auto j = json::parse(r.body);
        if (!r.ok() || !j) {
            if (page == 0) {
                err = "achievements: " + (r.status ? "HTTP " + std::to_string(r.status) : r.error);
                XC_LOGW("%s", err.c_str());
                return false;
            }
            break;
        }

        const auto& achArr = (*j)["achievements"];
        if (!achArr.isArray() || achArr.items().empty()) {
            break;
        }

        for (const auto& a : achArr.items()) {
            Achievement ach;
            ach.id = a["id"].str();
            ach.name = a["name"].str();
            ach.description = a["description"].str();
            ach.lockedDescription = a["lockedDescription"].str();
            ach.isSecret = a["isSecret"].asBool();

            std::string progressState = a["progressState"].str();
            ach.unlocked = (progressState == "Achieved");

            auto prog = a["progression"];
            if (prog.isObject()) {
                ach.timeUnlocked = prog["timeUnlocked"].str();
                const auto& reqs = prog["requirements"];
                if (reqs.isArray()) {
                    for (const auto& req : reqs.items()) {
                        double cur = 0.0;
                        double tgt = 0.0;
                        if (parseJsonDouble(req["target"], tgt) && tgt > 0.0) {
                            if (!parseJsonDouble(req["current"], cur) || cur < 0.0) cur = 0.0;
                            ach.progressCurrent = cur;
                            ach.progressTarget = tgt;
                            ach.progressPercent = std::clamp(static_cast<int>(std::lround(100.0 * cur / tgt)), 0, 100);
                            ach.hasProgress = true;
                            break;
                        }
                    }
                }
            }
            if (ach.unlocked) {
                ach.progressPercent = 100;
                if (ach.hasProgress && ach.progressTarget > 0.0 && ach.progressCurrent < ach.progressTarget) {
                    ach.progressCurrent = ach.progressTarget;
                }
            } else if (!ach.hasProgress) {
                ach.progressPercent = 0;
            }

            for (const auto& ma : a["mediaAssets"].items()) {
                std::string type = ma["type"].str();
                std::string name = ma["name"].str();
                if (type == "Icon" || name == "Icon" || ach.iconUrl.empty()) {
                    ach.iconUrl = normalizeHttpsImageUrl(ma["url"].str());
                    if (type == "Icon" || name == "Icon") break;
                }
            }
            if (ach.iconUrl.empty() && a["imageUnlocked"].isString()) {
                ach.iconUrl = normalizeHttpsImageUrl(a["imageUnlocked"].str());
            }

            for (const auto& rw : a["rewards"].items()) {
                std::string type = rw["type"].str();
                std::string name = rw["name"].str();
                if (type == "Gamerscore" || name == "Gamerscore") {
                    if (rw["value"].isNumber()) {
                        ach.gamerscore = rw["value"].asInt();
                    } else if (rw["value"].isString()) {
                        try {
                            ach.gamerscore = std::stoi(rw["value"].str());
                        } catch (...) {
                            ach.gamerscore = 0;
                        }
                    }
                }
            }

            out.totalCount++;
            out.totalGamerscore += ach.gamerscore;
            if (ach.unlocked) {
                out.unlockedCount++;
                out.unlockedGamerscore += ach.gamerscore;
            }
            out.items.push_back(std::move(ach));
        }

        const auto& paging = (*j)["pagingInfo"];
        if (paging.isObject() && paging["continuationToken"].isString()) {
            std::string nextTok = paging["continuationToken"].str();
            if (nextTok.empty() || nextTok == continuationToken) {
                break;
            }
            continuationToken = nextTok;
        } else {
            break;
        }
        page++;
    }

    return true;
}

bool fetchAchievementHistoryTitles(const std::string& xblAuth, const std::string& xuid,
                                   std::vector<AchievementTitleHistoryItem>& outTitles,
                                   std::string& err, const std::string& language) {
    outTitles.clear();
    if (xblAuth.empty()) {
        err = "xblAuth empty";
        return false;
    }

    std::string continuationToken;
    int page = 0;
    constexpr int kMaxPages = 30; // Up to 3000 titles

    while (page < kMaxPages) {
        net::Request req;
        req.method = "GET";
        std::string baseUrl = xuid.empty() ?
            "https://achievements.xboxlive.com/users/me/history/titles?maxItems=100" :
            "https://achievements.xboxlive.com/users/xuid(" + xuid + ")/history/titles?maxItems=100";
        if (!continuationToken.empty()) {
            baseUrl += "&continuationToken=" + continuationToken;
        }
        req.url = baseUrl;
        req.headers = {
            {"Authorization", xblAuth},
            {"x-xbl-contract-version", "2"},
            {"Accept-Language", language.empty() ? "en-US" : language}
        };

        auto r = net::perform(req);
        auto j = json::parse(r.body);
        if (!r.ok() || !j) {
            err = "history/titles: " + (r.status ? "HTTP " + std::to_string(r.status) : r.error);
            XC_LOGW("%s", err.c_str());
            return false;
        }

        const auto& titlesArr = (*j)["titles"];
        if (!titlesArr.isArray() || titlesArr.items().empty()) {
            break;
        }

        for (const auto& item : titlesArr.items()) {
            AchievementTitleHistoryItem h;
            if (item["titleId"].isNumber()) {
                h.titleId = std::to_string(item["titleId"].asInt());
            } else if (item["titleId"].isString()) {
                h.titleId = item["titleId"].str();
            }
            if (h.titleId.empty() || h.titleId == "0") continue;

            h.name = item["name"].str();
            h.titleType = item["titleType"].str();
            h.platform = item["platform"].str();
            h.displayImage = normalizeHttpsImageUrl(item["displayImage"].str());
            h.earnedAchievements = item["earnedAchievements"].isNumber() ? static_cast<int>(item["earnedAchievements"].asInt()) : 0;
            h.currentGamerscore = item["currentGamerscore"].isNumber() ? static_cast<int>(item["currentGamerscore"].asInt()) : 0;
            h.maxGamerscore = item["maxGamerscore"].isNumber() ? static_cast<int>(item["maxGamerscore"].asInt()) : 0;
            h.lastUnlock = item["lastUnlock"].str();

            // Filter out non-games / apps like YouTube, Twitch, Netflix, TrueAchievements
            if (h.titleType == "LiveApp" || h.titleType == "App") {
                continue;
            }

            outTitles.push_back(std::move(h));
        }

        const auto& paging = (*j)["pagingInfo"];
        if (paging.isObject() && paging["continuationToken"].isString()) {
            std::string nextTok = paging["continuationToken"].str();
            if (nextTok.empty() || nextTok == continuationToken) {
                break;
            }
            continuationToken = nextTok;
        } else {
            break;
        }
        page++;
    }

    return true;
}

bool fetchTitleHubBatchImages(const std::string& xblAuth,
                              const std::vector<std::string>& titleIds,
                              std::unordered_map<std::string, std::string>& outImages,
                              std::string& err, const std::string& language) {
    (void)err;
    if (xblAuth.empty() || titleIds.empty()) return true;

    auto runBatch = [&](size_t startIdx, size_t endIdx) -> bool {
        json::Value body = json::Value::object();
        body.set("pfns", json::Value::array());
        body.set("windowsPhoneProductIds", json::Value::array());
        json::Value arr = json::Value::array();
        for (size_t k = startIdx; k < endIdx; ++k) {
            arr.push(titleIds[k]);
        }
        body.set("titleIds", std::move(arr));

        net::Request req;
        req.method = "POST";
        req.url = "https://titlehub.xboxlive.com/titles/batch/decoration/detail,image";
        req.headers = {
            {"Authorization", xblAuth},
            {"x-xbl-contract-version", "2"},
            {"Content-Type", "application/json"},
            {"Accept-Language", language.empty() ? "en-US" : language}
        };
        req.body = body.dump();

        auto r = net::perform(req);
        auto j = json::parse(r.body);
        if (!r.ok() || !j || !(*j)["titles"].isArray()) {
            return false;
        }
        for (const auto& item : (*j)["titles"].items()) {
            std::string tid;
            if (item["titleId"].isNumber()) {
                tid = std::to_string(item["titleId"].asInt());
            } else if (item["titleId"].isString()) {
                tid = item["titleId"].str();
            }
            std::string modernTid;
            if (item["modernTitleId"].isNumber()) {
                modernTid = std::to_string(item["modernTitleId"].asInt());
            } else if (item["modernTitleId"].isString()) {
                modernTid = item["modernTitleId"].str();
            }
            std::string displayImage = normalizeHttpsImageUrl(item["displayImage"].str());
            if (displayImage.empty()) {
                for (const auto& img : item["images"].items()) {
                    std::string t = img["type"].str();
                    if (t == "BoxArt" || t == "Poster" || t == "Tile" || t == "Logo" || t == "Hero") {
                        displayImage = normalizeHttpsImageUrl(img["url"].str());
                        if (!displayImage.empty()) break;
                    }
                }
            }
            if (!displayImage.empty()) {
                if (!tid.empty()) outImages[tid] = displayImage;
                if (!modernTid.empty() && modernTid != "0") outImages[modernTid] = displayImage;
            }
        }
        return true;
    };

    // Process in batches of 80; if a batch fails, split into sub-batches of 16
    constexpr size_t kBatchSize = 80;
    for (size_t i = 0; i < titleIds.size(); i += kBatchSize) {
        size_t end = std::min(i + kBatchSize, titleIds.size());
        if (!runBatch(i, end) && (end - i) > 16) {
            for (size_t sub = i; sub < end; sub += 16) {
                runBatch(sub, std::min(sub + 16, end));
            }
        }
    }
    return true;
}

bool isSafeAchievementCacheToken(const std::string& token) {
    if (token.empty() || token.size() > 64) return false;
    for (unsigned char c : token) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

std::string achievementListCachePath(const std::string& cacheDir, const std::string& xboxTitleId,
                                     const std::string& language) {
    if (cacheDir.empty() || !isSafeAchievementCacheToken(xboxTitleId)) return {};
    std::string safeLang = language.empty() ? "en-US" : language;
    for (char& c : safeLang) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (!((uc >= '0' && uc <= '9') || (uc >= 'a' && uc <= 'z') || (uc >= 'A' && uc <= 'Z') ||
              c == '_' || c == '-')) {
            c = '_';
        }
    }
    return cacheDir + "/lists/" + xboxTitleId + "_" + safeLang + ".json";
}

std::string achievementIconCachePath(const std::string& cacheDir, const std::string& xboxTitleId,
                                     const std::string& achId) {
    if (cacheDir.empty() || !isSafeAchievementCacheToken(xboxTitleId) || !isSafeAchievementCacheToken(achId)) {
        return {};
    }
    return cacheDir + "/icons/" + xboxTitleId + "/" + achId + ".img";
}

bool loadCachedTitleAchievements(const std::string& cacheDir, const std::string& xboxTitleId,
                                 const std::string& language, TitleAchievements& out) {
    const std::string path = achievementListCachePath(cacheDir, xboxTitleId, language);
    if (path.empty() || !fs::isFile(path)) return false;
    std::string raw;
    if (!platform::readFile(path, raw) || raw.empty()) return false;
    auto parsed = json::parse(raw);
    if (!parsed || !parsed->isObject()) return false;
    const auto& items = (*parsed)["items"];
    if (!items.isArray()) return false;

    TitleAchievements loaded;
    for (const auto& o : items.items()) {
        if (!o.isObject()) continue;
        Achievement a;
        a.id = o["id"].str();
        a.name = o["name"].str();
        a.description = o["description"].str();
        a.lockedDescription = o["lockedDescription"].str();
        a.iconUrl = normalizeHttpsImageUrl(o["iconUrl"].str());
        a.gamerscore = static_cast<int>(o["gamerscore"].asInt(0));
        a.unlocked = o["unlocked"].asBool(false);
        a.isSecret = o["isSecret"].asBool(false);
        a.timeUnlocked = o["timeUnlocked"].str();
        a.progressCurrent = o["progressCurrent"].asNumber(0.0);
        a.progressTarget = o["progressTarget"].asNumber(0.0);
        a.progressPercent = static_cast<int>(o["progressPercent"].asInt(a.unlocked ? 100 : 0));
        a.hasProgress = o["hasProgress"].asBool(false);
        loaded.totalCount++;
        loaded.totalGamerscore += a.gamerscore;
        if (a.unlocked) {
            loaded.unlockedCount++;
            loaded.unlockedGamerscore += a.gamerscore;
        }
        loaded.items.push_back(std::move(a));
    }
    out = std::move(loaded);
    return true;
}

bool saveCachedTitleAchievements(const std::string& cacheDir, const std::string& xboxTitleId,
                                 const std::string& language, const TitleAchievements& in) {
    const std::string path = achievementListCachePath(cacheDir, xboxTitleId, language);
    if (path.empty()) return false;
    fs::makeDirsForFile(path);
    json::Value root = json::Value::object();
    root.set("xboxTitleId", xboxTitleId);
    root.set("language", language.empty() ? "en-US" : language);
    json::Value items = json::Value::array();
    for (const auto& a : in.items) {
        json::Value o = json::Value::object();
        o.set("id", a.id);
        o.set("name", a.name);
        o.set("description", a.description);
        o.set("lockedDescription", a.lockedDescription);
        o.set("iconUrl", a.iconUrl);
        o.set("gamerscore", static_cast<int64_t>(a.gamerscore));
        o.set("unlocked", a.unlocked);
        o.set("isSecret", a.isSecret);
        o.set("timeUnlocked", a.timeUnlocked);
        o.set("progressCurrent", a.progressCurrent);
        o.set("progressTarget", a.progressTarget);
        o.set("progressPercent", static_cast<int64_t>(a.progressPercent));
        o.set("hasProgress", a.hasProgress);
        items.push(std::move(o));
    }
    root.set("items", std::move(items));
    return fs::writeFile(path, root.dump());
}

bool fetchAndCacheAchievementIcon(const std::string& cacheDir, const std::string& xboxTitleId,
                                  const std::string& achId, const std::string& remoteUrl,
                                  std::string& outBytes) {
    const std::string path = achievementIconCachePath(cacheDir, xboxTitleId, achId);
    if (!path.empty() && fs::isFile(path)) {
        if (platform::readFile(path, outBytes) && !outBytes.empty()) {
            return true;
        }
    }
    if (remoteUrl.empty()) return false;
    std::string rawUrl = normalizeHttpsImageUrl(remoteUrl);
    if (rawUrl.rfind("https://", 0) != 0 && rawUrl.rfind("http://", 0) != 0) return false;

    std::vector<std::string> urls;
    std::string sized = rawUrl;
    if (sized.find("store-images.s-microsoft.com") != std::string::npos && sized.find("w=") == std::string::npos) {
        sized += (sized.find('?') == std::string::npos) ? "?" : "&";
        sized += "w=128&h=128&mode=scale&q=80&format=jpg";
        urls.push_back(sized);
    } else if (sized.find("images-eds-ssl.xboxlive.com") != std::string::npos && sized.find("w=") == std::string::npos) {
        sized += (sized.find('?') == std::string::npos) ? "?" : "&";
        sized += "w=128&h=128";
        if (sized.find("format=") == std::string::npos) sized += "&format=jpg";
        urls.push_back(sized);
    }
    urls.push_back(rawUrl);

    for (const auto& candidate : urls) {
        net::Request req;
        req.method = "GET";
        req.url = candidate;
        req.timeoutMs = 6000;
        req.followRedirects = true;
        req.trackTlsProblem = false;
        auto res = net::perform(req);
        if (res.ok() && res.body.size() >= 16 && res.body.size() <= (8u << 20)) {
            outBytes = std::move(res.body);
            if (!path.empty()) {
                fs::makeDirsForFile(path);
                fs::writeFile(path, outBytes);
            }
            return true;
        }
    }
    return false;
}

size_t prefetchAchievementIcons(const std::string& cacheDir, const std::string& xboxTitleId,
                                const TitleAchievements& ach,
                                const std::atomic<bool>* stopFlag) {
    if (cacheDir.empty() || !isSafeAchievementCacheToken(xboxTitleId)) return 0;
    size_t downloaded = 0;
    for (const auto& item : ach.items) {
        if (stopFlag && stopFlag->load(std::memory_order_relaxed)) break;
        if (item.iconUrl.empty() || !isSafeAchievementCacheToken(item.id)) continue;
        const std::string path = achievementIconCachePath(cacheDir, xboxTitleId, item.id);
        if (path.empty() || fs::isFile(path)) continue;  // Already cached on disk — skip!
        std::string bytes;
        if (fetchAndCacheAchievementIcon(cacheDir, xboxTitleId, item.id, item.iconUrl, bytes)) {
            ++downloaded;
        }
    }
    return downloaded;
}

}  // namespace xc::xcloud
