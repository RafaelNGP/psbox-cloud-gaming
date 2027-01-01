// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "gfn/gfn_client.h"

#include "net/http.h"
#include "net/socket.h"
#include "platform/platform.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <set>
#include <string_view>
#include <utility>

namespace xc::gfn {

namespace {

constexpr int kGfnCacheVersion = 4;
constexpr int kMaxCatalogPages = 50;
constexpr size_t kMaxRecentEntries = 50;
constexpr size_t kMaxGenreRows = 16;
constexpr size_t kPs4MaxGenreRows = 10;
constexpr uint16_t kAlsLoopbackPorts[] = {2259, 6460, 7119, 8870, 9096};

constexpr const char* kGfnCatalogGraphqlQuery =
    "query ($vpcId: String, $language: String, $after: String, $first: Int) { "
    "apps(vpcId: $vpcId, language: $language, after: $after, first: $first) { "
    "numberReturned "
    "pageInfo { hasNextPage endCursor } "
    "items { "
    "id title sortName shortDescription publisherName genres computedValues { paymentModels { __typename } } "
    "images { GAME_BOX_ART HERO_IMAGE KEY_ART TV_BANNER } "
    "variants { id appStore storeUrl osType supportedControls paymentModels { __typename } gfn { library { status selected playStatus } } } "
    "gfn { playType } "
    "} "
    "} "
    "}";

constexpr const char* kGfnMyLibraryQuery =
    "query ($vpcId: String!, $locale: String!, $fetchCount: Int!, $cursor: String!, $filters: AppFilterFields!) { "
    "apps(vpcId: $vpcId, language: $locale, first: $fetchCount, after: $cursor, filters: $filters) { "
    "numberReturned "
    "pageInfo { hasNextPage endCursor } "
    "items { "
    "id title sortName shortDescription publisherName genres computedValues { paymentModels { __typename } } "
    "images { GAME_BOX_ART HERO_IMAGE KEY_ART TV_BANNER } "
    "variants { id appStore storeUrl osType supportedControls paymentModels { __typename } gfn { library { status selected playStatus } } } "
    "gfn { playType } "
    "} "
    "} "
    "}";

constexpr const char* kGfnUserAccountQuery =
    "{ userAccount { subscriptions { id } storesData { store accountLinkingData { "
    "userDisplayName expiresIn userIdentifier accountSyncingData { totalNumberOfSyncedGfnGames syncState syncDate } "
    "} } } }";

constexpr const char* kGfnLibraryPanelsQuery =
    "query GetStorePanels($vpcId: String!, $locale: String!, $panelNames: [String]!) { "
    "panels(vpcId: $vpcId, language: $locale, names: $panelNames) { "
    "id name sections { id title items { __typename ... on GameItem { app { "
    "id title variants { id appStore gfn { library { status selected playStatus } } } "
    "} } } } } }";

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string toUpperAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string normalizeUrl(std::string url) {
    if (url.rfind("//", 0) == 0) {
        return "https:" + url;
    }
    return url;
}

std::string jsonIdString(const json::Value& v) {
    if (v.isString()) return v.str();
    if (v.isNumber()) {
        int64_t n = v.asInt(0);
        return std::to_string(n);
    }
    return {};
}

std::string extractImageUrl(const json::Value& v) {
    if (v.isString()) return normalizeUrl(v.str());
    if (v.isObject()) {
        std::string u = v["url"].str(v["URL"].str());
        return normalizeUrl(std::move(u));
    }
    return {};
}

bool controlIndicatesMkb(const std::string& ctrl) {
    const std::string u = toUpperAscii(ctrl);
    return u.find("KEYBOARD") != std::string::npos ||
           u.find("MOUSE") != std::string::npos ||
           u == "MKB";
}

std::string canonicalStoreToken(const std::string& raw) {
    const std::string l = toLowerAscii(raw);
    if (l.empty() || l == "all") return {};
    if (l == "steam" || l.find("steam") != std::string::npos) return "steam";
    if (l == "epic" || l == "egs" || l.find("epic") != std::string::npos) return "epic";
    if (l == "ubisoft" || l == "uplay" || l == "ubisoft_connect" || l.find("ubisoft") != std::string::npos) return "ubisoft";
    if (l == "xbox" || l == "ms_store" || l == "microsoft" || l == "microsoft_store" ||
        l == "game_pass" || l.find("xbox") != std::string::npos || l.find("microsoft") != std::string::npos) {
        return "xbox";
    }
    if (l == "ea" || l == "ea_app" || l == "origin" || l == "electronic_arts") return "ea";
    if (l == "gog" || l == "gog_com") return "gog";
    if (l == "battlenet" || l == "battle_net" || l == "battle.net" || l == "battlenet_app" || l == "blizzard") {
        return "battlenet";
    }
    if (l == "gaijin" || l == "gaijin_entertainment" || l == "gaijin_net" || l == "gaijin.net") {
        return "gaijin";
    }
    if (l == "nvidia" || l == "gfn" || l == "f2p" || l == "none") return "nvidia";
    return l;
}

struct CanonicalStoreMeta {
    const char* store;
    const char* alsPlatform;
    const char* displayName;
    bool linkingSupported;
    bool syncSupported;
};

constexpr CanonicalStoreMeta kLinkableStoreMetas[] = {
    {"steam",     "STEAM",     "Steam",      true, true},
    {"epic",      "EPIC",      "Epic Games", true, true},
    {"ubisoft",   "UPLAY",     "Ubisoft",    true, true},
    {"xbox",      "XBOX",      "Xbox",       true, true},
    {"gog",       "GOG",       "GOG",        true, true},
    {"battlenet", "BATTLENET", "Battle.net", true, true},
    {"gaijin",    "GAIJIN",    "Gaijin",     true, true},
};

const char* defaultStoreDisplayName(const std::string& tok) {
    for (const auto& m : kLinkableStoreMetas) {
        if (tok == m.store) return m.displayName;
    }
    if (tok == "ea") return "EA";
    if (tok == "nvidia") return "GeForce NOW";
    if (tok == "stove") return "STOVE";
    return tok.c_str();
}

std::string defaultAlsPlatformForStore(const std::string& tok) {
    for (const auto& m : kLinkableStoreMetas) {
        if (tok == m.store) return m.alsPlatform;
    }
    if (tok == "ea") return "EA_APP";
    if (tok == "nvidia") return "NVIDIA";
    return toUpperAscii(tok);
}

bool storeMatches(const std::string& appStore, const std::string& normalizedFilter) {
    if (normalizedFilter.empty()) return true;
    const std::string tok = canonicalStoreToken(appStore);
    if (!tok.empty() && tok == normalizedFilter) return true;
    return toLowerAscii(appStore).find(normalizedFilter) != std::string::npos;
}

std::vector<std::string> splitStoreFilters(const std::string& raw) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t comma = raw.find(',', pos);
        size_t end = (comma == std::string::npos) ? raw.size() : comma;
        std::string tok = canonicalStoreToken(raw.substr(pos, end - pos));
        if (!tok.empty() && std::find(out.begin(), out.end(), tok) == out.end()) {
            out.push_back(std::move(tok));
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

bool storeMatchesAny(const std::string& appStore, const std::vector<std::string>& filters) {
    if (filters.empty()) return true;
    for (const auto& f : filters) {
        if (storeMatches(appStore, f)) return true;
    }
    return false;
}

const GfnVariant* selectVariant(const GfnGame& game, const std::string& storeFilter) {
    const auto filters = splitStoreFilters(storeFilter);
    const GfnVariant* firstMatchingSelectedOwned = nullptr;
    const GfnVariant* firstMatchingOwned = nullptr;
    const GfnVariant* firstMatchingSelected = nullptr;
    const GfnVariant* firstMatching = nullptr;
    const GfnVariant* firstSelectedOwned = nullptr;
    const GfnVariant* firstOwned = nullptr;
    const GfnVariant* firstSelectedFree = nullptr;
    const GfnVariant* firstFree = nullptr;
    const GfnVariant* firstSelected = nullptr;
    const GfnVariant* firstWithId = nullptr;

    for (const auto& v : game.variants) {
        if (!filters.empty()) {
            if (storeMatchesAny(v.appStore, filters)) {
                if (v.selected && v.owned && !firstMatchingSelectedOwned) firstMatchingSelectedOwned = &v;
                if (v.owned && !firstMatchingOwned) firstMatchingOwned = &v;
                if (v.selected && !firstMatchingSelected) firstMatchingSelected = &v;
                if (!firstMatching) firstMatching = &v;
            }
        } else {
            if (v.selected && v.owned && !firstSelectedOwned) firstSelectedOwned = &v;
            if (v.owned && !firstOwned) firstOwned = &v;
            if (v.selected && v.freeToPlay && !firstSelectedFree) firstSelectedFree = &v;
            if (v.freeToPlay && !firstFree) firstFree = &v;
            if (v.selected && !firstSelected) firstSelected = &v;
            if (!v.appId.empty() && !firstWithId) firstWithId = &v;
        }
    }

    if (!filters.empty()) {
        if (firstMatchingSelectedOwned) return firstMatchingSelectedOwned;
        if (firstMatchingOwned) return firstMatchingOwned;
        if (firstMatchingSelected) return firstMatchingSelected;
        return firstMatching;
    }
    if (firstSelectedOwned) return firstSelectedOwned;
    if (firstOwned) return firstOwned;
    if (firstSelectedFree) return firstSelectedFree;
    if (firstFree) return firstFree;
    if (firstSelected) return firstSelected;
    if (firstWithId) return firstWithId;
    return game.variants.empty() ? nullptr : &game.variants.front();
}

// An entitlement in one store does not unlock another store's variant.
// Older caches may only have title-level ownership.
bool ownsVariant(const GfnGame& game, const GfnVariant* selected) {
    if (selected && selected->owned) return true;
    return game.owned && std::none_of(game.variants.begin(), game.variants.end(),
                                     [](const auto& v) { return v.owned; });
}

void parseLibraryBlock(const json::Value& libObj, bool& outOwned, bool& outSelected) {
    if (!libObj.isObject()) return;
    const std::string status = toUpperAscii(libObj["status"].str());
    const bool selected = libObj["selected"].asBool(false);
    if (selected) outSelected = true;
    if (status == "NOT_OWNED" || status == "NOT_IN_LIBRARY" || status == "UNOWNED") {
        outOwned = false;
        return;
    }
    const bool statusOwned =
        status == "PLATFORM_SYNC" || status == "MANUAL" ||
        status == "OWNED" || status == "IN_LIBRARY" || status == "SYNCED" ||
        status == "ADDED" || status == "USER_ADDED" || status == "PURCHASED" ||
        status == "ENTITLED";
    if (statusOwned || (selected && status.empty())) {
        outOwned = true;
    }
}

bool freePaymentModel(const json::Value& models) {
    for (const auto& model : models.items()) {
        if (model["__typename"].str() == "FreeToPlayPaymentModel") return true;
    }
    return false;
}

bool isFreeCatalogGame(const GfnGame& g) {
    if (g.freeToPlay) return true;
    const std::string st = toUpperAscii(g.storePlatform);
    if (st == "NV_BUNDLE" || st == "NVIDIA") return true;
    for (const auto& genre : g.genres) {
        const std::string u = toUpperAscii(genre);
        if (u == "FREE_TO_PLAY" || u == "DEMO" || u == "TECH_DEMO") return true;
    }
    return false;
}

GfnGame parseGameItem(const json::Value& item) {
    GfnGame g;
    g.cmsId = jsonIdString(item["id"]);
    if (g.cmsId.empty()) g.cmsId = jsonIdString(item["cmsId"]);
    g.title = item["title"].str();
    g.sortName = item["sortName"].str(g.title);
    if (g.sortName.empty()) g.sortName = g.title;
    g.publisherName = item["publisherName"].str(item["publisher"].str());
    g.description = item["shortDescription"].str(item["description"].str());

    for (const auto& genreVal : item["genres"].items()) {
        std::string genre = genreVal.isObject() ? genreVal["name"].str() : genreVal.str();
        if (!genre.empty() &&
            std::find(g.genres.begin(), g.genres.end(), genre) == g.genres.end()) {
            g.genres.push_back(std::move(genre));
        }
    }

    const auto& images = item["images"];
    if (images.isObject()) {
        g.boxArtUrl = extractImageUrl(images["GAME_BOX_ART"]);
        g.heroUrl = extractImageUrl(images["HERO_IMAGE"]);
        g.keyArtUrl = extractImageUrl(images["KEY_ART"]);
        g.tvBannerUrl = extractImageUrl(images["TV_BANNER"]);
    } else if (images.isArray()) {
        for (const auto& img : images.items()) {
            if (!img.isObject()) continue;
            const std::string kind = toUpperAscii(img["imageType"].str(img["type"].str()));
            const std::string url = extractImageUrl(img);
            if (url.empty()) continue;
            if (kind == "GAME_BOX_ART" && g.boxArtUrl.empty()) g.boxArtUrl = url;
            else if (kind == "HERO_IMAGE" && g.heroUrl.empty()) g.heroUrl = url;
            else if (kind == "KEY_ART" && g.keyArtUrl.empty()) g.keyArtUrl = url;
            else if (kind == "TV_BANNER" && g.tvBannerUrl.empty()) g.tvBannerUrl = url;
        }
    }
    if (g.boxArtUrl.empty()) {
        g.boxArtUrl = !g.keyArtUrl.empty() ? g.keyArtUrl : g.tvBannerUrl;
    }
    if (g.heroUrl.empty()) {
        g.heroUrl = !g.tvBannerUrl.empty() ? g.tvBannerUrl : g.keyArtUrl;
    }
    if (platform::isPS4()) {
        std::string().swap(g.keyArtUrl);
        std::string().swap(g.tvBannerUrl);
    }

    const auto& gfnObj = item["gfn"];
    g.playType = toUpperAscii(gfnObj["playType"].str(item["playType"].str()));
    g.catalogType = gfnObj["catalogType"].str(item["catalogType"].str());
    g.freeToPlay = (g.playType == "FREE_TO_PLAY") || gfnObj["freeToPlay"].asBool(false) ||
                   freePaymentModel(item["computedValues"]["paymentModels"]);

    if (gfnObj.has("library")) {
        parseLibraryBlock(gfnObj["library"], g.owned, g.selected);
    }
    if (item.has("library")) {
        parseLibraryBlock(item["library"], g.owned, g.selected);
    }

    for (const auto& varVal : item["variants"].items()) {
        if (!varVal.isObject()) continue;
        GfnVariant v;
        v.appId = jsonIdString(varVal["id"]);
        if (v.appId.empty()) v.appId = jsonIdString(varVal["appId"]);
        v.appStore = toUpperAscii(varVal["appStore"].str(varVal["store"].str(varVal["storeName"].str())));
        v.storeUrl = normalizeUrl(varVal["storeUrl"].str());
        v.osType = toUpperAscii(varVal["osType"].str());
        for (const auto& ctrl : varVal["supportedControls"].items()) {
            const std::string c = ctrl.str();
            if (!c.empty()) {
                if (controlIndicatesMkb(c)) g.mouseKeyboard = true;
                if (!platform::isPS4()) v.supportedControls.push_back(c);
            }
        }
        v.freeToPlay = freePaymentModel(varVal["paymentModels"]);
        if (v.freeToPlay) g.freeToPlay = true;
        if (varVal["gfn"].has("library")) {
            parseLibraryBlock(varVal["gfn"]["library"], v.owned, v.selected);
        }
        if (varVal.has("library")) {
            parseLibraryBlock(varVal["library"], v.owned, v.selected);
        }
        if (v.owned) g.owned = true;
        if (v.selected) g.selected = true;
        g.variants.push_back(std::move(v));
    }

    if (const GfnVariant* primary = selectVariant(g, {})) {
        g.appId = !primary->appId.empty() ? primary->appId : g.cmsId;
        g.storePlatform = primary->appStore;
    } else {
        g.appId = jsonIdString(item["appId"]);
        if (g.appId.empty()) g.appId = g.cmsId;
        g.storePlatform = toUpperAscii(item["storePlatform"].str());
    }
    g.freeToPlay = isFreeCatalogGame(g);
    if (g.storePlatform.empty() && g.freeToPlay) {
        g.storePlatform = "F2P";
    }
    return g;
}

void appendJsonStr(std::string& out, std::string_view s) {
    out.push_back('"');
    json::appendEscaped(out, s);
    out.push_back('"');
}

void appendJsonKey(std::string& out, bool& first, std::string_view key) {
    if (!first) out.push_back(',');
    first = false;
    appendJsonStr(out, key);
    out.push_back(':');
}

void skipJsonWs(std::string_view sv, size_t& pos) {
    while (pos < sv.size() && (sv[pos] == ' ' || sv[pos] == '\t' || sv[pos] == '\r' || sv[pos] == '\n')) ++pos;
}

bool skipJsonString(std::string_view sv, size_t& pos) {
    if (pos >= sv.size() || sv[pos] != '"') return false;
    ++pos;
    while (pos < sv.size()) {
        char c = sv[pos++];
        if (c == '\\') {
            if (pos >= sv.size()) return false;
            ++pos;
        } else if (c == '"') {
            return true;
        }
    }
    return false;
}

bool skipJsonValue(std::string_view sv, size_t& pos) {
    skipJsonWs(sv, pos);
    if (pos >= sv.size()) return false;
    char c = sv[pos];
    if (c == '"') return skipJsonString(sv, pos);
    if (c == '{' || c == '[') {
        int depth = 0;
        while (pos < sv.size()) {
            char cur = sv[pos];
            if (cur == '"') {
                if (!skipJsonString(sv, pos)) return false;
                continue;
            }
            if (cur == '{' || cur == '[') ++depth;
            else if (cur == '}' || cur == ']') {
                if (--depth == 0) {
                    ++pos;
                    return true;
                }
            }
            ++pos;
        }
        return false;
    }
    size_t start = pos;
    while (pos < sv.size()) {
        char cur = sv[pos];
        if (cur == ',' || cur == '}' || cur == ']' || cur == ' ' || cur == '\t' || cur == '\r' || cur == '\n') break;
        ++pos;
    }
    return pos > start;
}

GfnGame deserializeGame(const json::Value& obj, bool compactPs4 = false) {
    GfnGame g;
    g.cmsId = obj["cmsId"].str();
    g.appId = obj["appId"].str();
    g.title = obj["title"].str();
    g.sortName = obj["sortName"].str(g.title);
    g.publisherName = obj["publisherName"].str();
    g.description = obj["description"].str();
    for (const auto& genre : obj["genres"].items()) {
        if (!genre.str().empty()) g.genres.push_back(genre.str());
    }
    g.boxArtUrl = obj["boxArtUrl"].str();
    g.heroUrl = obj["heroUrl"].str();
    if (!compactPs4) {
        g.keyArtUrl = obj["keyArtUrl"].str();
        g.tvBannerUrl = obj["tvBannerUrl"].str();
    } else {
        if (g.boxArtUrl.empty()) {
            std::string ka = obj["keyArtUrl"].str();
            g.boxArtUrl = !ka.empty() ? std::move(ka) : obj["tvBannerUrl"].str();
        }
        if (g.heroUrl.empty()) {
            std::string tv = obj["tvBannerUrl"].str();
            g.heroUrl = !tv.empty() ? std::move(tv) : obj["keyArtUrl"].str();
        }
    }
    g.storePlatform = obj["storePlatform"].str();
    g.playType = obj["playType"].str();
    g.catalogType = obj["catalogType"].str();
    g.freeToPlay = obj["freeToPlay"].asBool(false);
    g.owned = obj["owned"].asBool(false);
    g.selected = obj["selected"].asBool(false);
    g.mouseKeyboard = obj["mouseKeyboard"].asBool(false);

    for (const auto& vo : obj["variants"].items()) {
        if (!vo.isObject()) continue;
        GfnVariant v;
        v.appId = vo["appId"].str();
        v.appStore = vo["appStore"].str();
        v.storeUrl = vo["storeUrl"].str();
        v.osType = vo["osType"].str();
        v.owned = vo["owned"].asBool(false);
        v.freeToPlay = vo["freeToPlay"].asBool(false);
        v.selected = vo["selected"].asBool(false);
        for (const auto& c : vo["supportedControls"].items()) {
            const std::string cs = c.str();
            if (!cs.empty()) {
                if (controlIndicatesMkb(cs)) g.mouseKeyboard = true;
                if (!compactPs4) v.supportedControls.push_back(cs);
            }
        }
        g.variants.push_back(std::move(v));
    }
    if (g.appId.empty()) g.appId = g.cmsId;
    return g;
}

// Scans top-level `"games": [ {...}, ... ]`, parsing one game object at a time so
// loading a 6,500+ game cache on PS4 never materializes an 80-120 MB json::Value DOM.
// Replaces the array interior with spaces so the subsequent small top-level json::parse
// only parses metadata (version, tier, storeFilter, recent).
bool extractGfnGamesIncrementally(std::string& text, std::vector<GfnGame>& out, bool compactPs4) {
    std::string_view sv(text);
    size_t pos = 0;
    skipJsonWs(sv, pos);
    if (pos >= sv.size() || sv[pos] != '{') return false;
    ++pos;
    for (;;) {
        skipJsonWs(sv, pos);
        if (pos >= sv.size() || sv[pos] == '}') return false;
        if (sv[pos] != '"') return false;
        const size_t kStart = pos;
        if (!skipJsonString(sv, pos)) return false;
        const size_t kEnd = pos;
        skipJsonWs(sv, pos);
        if (pos >= sv.size() || sv[pos] != ':') return false;
        ++pos;
        skipJsonWs(sv, pos);
        bool isGames = (kEnd - kStart == 7 && sv.compare(kStart, 7, "\"games\"") == 0);
        if (!isGames && sv.substr(kStart, kEnd - kStart).find('\\') != std::string_view::npos) {
            auto kv = json::parse(sv.substr(kStart, kEnd - kStart));
            isGames = kv && kv->isString() && kv->str() == "games";
        }
        if (!isGames) {
            if (!skipJsonValue(sv, pos)) return false;
            skipJsonWs(sv, pos);
            if (pos < sv.size() && sv[pos] == ',') {
                ++pos;
                continue;
            }
            return false;
        }
        if (pos >= sv.size() || sv[pos] != '[') return false;
        const size_t bodyStart = pos + 1;
        ++pos;
        std::set<std::string> seenCms;
        for (;;) {
            skipJsonWs(sv, pos);
            if (pos >= sv.size()) return false;
            if (sv[pos] == ']') {
                const size_t bodyEnd = pos;
                std::fill(text.begin() + static_cast<std::ptrdiff_t>(bodyStart),
                          text.begin() + static_cast<std::ptrdiff_t>(bodyEnd), ' ');
                return true;
            }
            const size_t vStart = pos;
            if (!skipJsonValue(sv, pos)) return false;
            const size_t vEnd = pos;
            if (auto item = json::parse(sv.substr(vStart, vEnd - vStart)); item && item->isObject()) {
                GfnGame g = deserializeGame(*item, compactPs4);
                if (!g.cmsId.empty() && !g.title.empty() && seenCms.insert(g.cmsId).second) {
                    out.push_back(std::move(g));
                }
            }
            skipJsonWs(sv, pos);
            if (pos >= sv.size()) return false;
            if (sv[pos] == ',') {
                ++pos;
                continue;
            }
            if (sv[pos] == ']') {
                const size_t bodyEnd = pos;
                std::fill(text.begin() + static_cast<std::ptrdiff_t>(bodyStart),
                          text.begin() + static_cast<std::ptrdiff_t>(bodyEnd), ' ');
                return true;
            }
            return false;
        }
    }
}

std::string sortKeyOf(const GfnGame& g) {
    return toLowerAscii(g.sortName.empty() ? g.title : g.sortName);
}

std::string describeHttpError(const net::Response& r) {
    if (r.status == 0) return r.error.empty() ? "network error" : r.error;
    return "HTTP " + std::to_string(r.status);
}

}  // namespace

std::string canonicalProductId(const std::string& cmsIdOrProductId) {
    if (cmsIdOrProductId.empty()) return {};
    if (isGfnProductId(cmsIdOrProductId)) return cmsIdOrProductId;
    return "gfn:" + cmsIdOrProductId;
}

std::string stripProductIdPrefix(const std::string& productId) {
    if (isGfnProductId(productId)) return productId.substr(4);
    return productId;
}

bool isGfnProductId(const std::string& productId) {
    return productId.rfind("gfn:", 0) == 0;
}

bool matchesStoreFilter(const GfnGame& game, const std::string& storeFilter) {
    const auto filters = splitStoreFilters(storeFilter);
    if (filters.empty()) return true;
    for (const auto& v : game.variants) {
        if (storeMatchesAny(v.appStore, filters)) return true;
    }
    if (!game.storePlatform.empty() && storeMatchesAny(game.storePlatform, filters)) {
        return true;
    }
    return false;
}

ui::GameTile toGameTile(const GfnGame& game, const provider::GfnTierPolicy& tierPolicy,
                        const std::string& storeFilter, bool stripColdDetails) {
    ui::GameTile t;
    t.productId = canonicalProductId(game.cmsId);
    t.provider = provider::ProviderKind::GeForceNow;
    t.providerGameId = game.cmsId;
    t.name = game.title;
    t.publisher = game.publisherName;
    if (!stripColdDetails) t.description = game.description;
    t.categories = game.genres;

    const GfnVariant* v = selectVariant(game, storeFilter);
    if (v) {
        t.titleId = !v->appId.empty() ? v->appId : (!game.appId.empty() ? game.appId : game.cmsId);
        t.storePlatform = !v->appStore.empty() ? v->appStore : game.storePlatform;
    } else {
        t.titleId = !game.appId.empty() ? game.appId : game.cmsId;
        t.storePlatform = game.storePlatform;
    }
    if (t.storePlatform.empty() && game.freeToPlay) {
        t.storePlatform = "F2P";
    }

    t.tileUrl = !game.boxArtUrl.empty()
                    ? game.boxArtUrl
                    : (!game.keyArtUrl.empty() ? game.keyArtUrl : game.tvBannerUrl);
    t.heroUrl = !game.heroUrl.empty()
                    ? game.heroUrl
                    : (!game.tvBannerUrl.empty() ? game.tvBannerUrl
                                                 : (!game.keyArtUrl.empty() ? game.keyArtUrl : game.boxArtUrl));

    bool variantMkb = false;
    if (v) {
        for (const auto& c : v->supportedControls) {
            if (controlIndicatesMkb(c)) {
                variantMkb = true;
                break;
            }
        }
    }
    t.mouseKeyboard = game.mouseKeyboard || variantMkb;

    const bool effectiveOwned = ownsVariant(game, v);
    const bool gameFree = isFreeCatalogGame(game);
    t.freeToPlay = gameFree && (!v || v->freeToPlay ||
        std::none_of(game.variants.begin(), game.variants.end(), [](const auto& x) { return x.freeToPlay; }));
    t.freeInStore = t.freeToPlay;
    // GeForce NOW lets players launch any catalog title with a valid appId
    // and sign into their PC store (Steam, Epic, EA, GOG, Ubisoft) in the VM;
    // keep `purchasable` true when neither F2P nor synced-owned in GFN.
    t.playable = !t.titleId.empty();
    t.purchasable = !t.freeToPlay && !effectiveOwned;
    t.detailed = !stripColdDetails && !t.description.empty();
    t.sessionLimitSeconds = tierPolicy.maxSessionSeconds;

    // Populate unique multi-store launch variants for Details store selector
    for (const auto& gv : game.variants) {
        if (gv.appId.empty() || gv.appStore.empty()) continue;
        const bool dup = std::any_of(t.storeVariants.begin(), t.storeVariants.end(), [&](const ui::GameTile::StoreVariant& sv) {
            return sv.appId == gv.appId || sv.store == gv.appStore;
        });
        if (!dup) {
            t.storeVariants.push_back({gv.appId, gv.appStore, ownsVariant(game, &gv), gv.freeToPlay, gv.storeUrl});
        }
    }
    if (t.storeVariants.empty() && !t.titleId.empty() && !t.storePlatform.empty()) {
        t.storeVariants.push_back({t.titleId, t.storePlatform, effectiveOwned, t.freeToPlay, v ? v->storeUrl : std::string{}});
    }
    return t;
}

std::string storeToAlsPlatform(const std::string& store) {
    const std::string tok = canonicalStoreToken(store);
    for (const auto& m : kLinkableStoreMetas) {
        if (tok == m.store) return m.alsPlatform;
    }
    return {};
}

std::string alsPlatformToStore(const std::string& alsPlatform) {
    return canonicalStoreToken(alsPlatform);
}

bool isStoreLinkingSupported(const std::string& storeOrPlatform) {
    const std::string tok = canonicalStoreToken(storeOrPlatform);
    for (const auto& m : kLinkableStoreMetas) {
        if (tok == m.store) return m.linkingSupported;
    }
    return false;
}

bool isStoreSyncSupported(const std::string& storeOrPlatform) {
    const std::string tok = canonicalStoreToken(storeOrPlatform);
    for (const auto& m : kLinkableStoreMetas) {
        if (tok == m.store) return m.syncSupported;
    }
    return false;
}

GfnClient::GfnClient(auth::GfnEndpoints endpoints)
    : endpoints_(std::move(endpoints)) {}

GfnClient::GfnClient(auth::GfnEndpoints endpoints, const auth::GfnProfile& profile)
    : endpoints_(std::move(endpoints)), deviceId_(profile.deviceId) {
    if (!profile.streamingBaseUrl.empty()) endpoints_.cloudMatchBase = profile.streamingBaseUrl;
}

bool GfnClient::shouldUseCatalogFallback() const {
    if (endpoints_.catalogGraphqlFallback.empty()) return false;
    const auth::GfnEndpoints defaults{};
    return endpoints_.catalogGraphql == defaults.catalogGraphql ||
           endpoints_.catalogGraphqlFallback != defaults.catalogGraphqlFallback;
}

bool GfnClient::parseCatalogPage(const std::string& responseBody,
                                 std::vector<GfnGame>& outGames,
                                 bool& outHasNextPage,
                                 std::string& outEndCursor,
                                 std::string& err) {
    outGames.clear();
    outHasNextPage = false;
    outEndCursor.clear();

    auto j = json::parse(responseBody);
    if (!j || !j->isObject()) {
        err = "GFN catalog response is not valid JSON";
        return false;
    }

    const auto& root = *j;
    const json::Value* container = nullptr;
    if (root["data"].isObject()) {
        const auto& data = root["data"];
        if (data["apps"].isObject()) container = &data["apps"];
        else if (data["games"].isObject()) container = &data["games"];
    } else if (root["apps"].isObject()) {
        container = &root["apps"];
    } else if (root.has("items") && root["items"].isArray()) {
        container = &root;
    }

    if (!container) {
        if (root["errors"].isArray() && root["errors"].size() > 0) {
            std::string msg = root["errors"][0]["message"].str();
            err = msg.empty() ? "GFN catalog GraphQL error" : ("GFN catalog GraphQL error: " + msg);
        } else {
            err = "GFN catalog response missing data.apps";
        }
        return false;
    }

    const auto& pageInfo = (*container)["pageInfo"];
    if (pageInfo.isObject()) {
        outHasNextPage = pageInfo["hasNextPage"].asBool(false);
        outEndCursor = pageInfo["endCursor"].str(pageInfo["cursor"].str());
    }

    if (!(*container)["items"].isArray()) {
        err = "GFN catalog response missing games";
        return false;
    }
    for (const auto& item : (*container)["items"].items()) {
        if (!item.isObject()) continue;
        GfnGame g = parseGameItem(item);
        if (g.cmsId.empty() || g.title.empty()) continue;
        outGames.push_back(std::move(g));
    }
    return true;
}

static void authorizeCatalogRequest(net::Request& req, const auth::GfnEndpoints& endpoints,
                                    const std::string& accessToken,
                                    const std::string& deviceId = {}) {
    if (accessToken.empty()) return;
    req.headers.emplace_back("Authorization", endpoints.authScheme + " " + accessToken);
    req.headers.emplace_back("nv-client-id", "ec7e38d4-03af-4b58-b131-cfb0495903ab");
    req.headers.emplace_back("nv-client-type", "NATIVE");
    req.headers.emplace_back("nv-client-streamer", "NVIDIA-CLASSIC");
    req.headers.emplace_back("nv-client-version", "2.0.87.131");
    if (!deviceId.empty()) req.headers.emplace_back("nv-device-id", deviceId);
#if defined(_WIN32)
    req.headers.emplace_back("nv-device-os", "WINDOWS");
#elif defined(__APPLE__)
    req.headers.emplace_back("nv-device-os", "MACOS");
#else
    req.headers.emplace_back("nv-device-os", "LINUX");
#endif
    req.headers.emplace_back("nv-device-type", "DESKTOP");
    req.headers.emplace_back("nv-device-make", "GENERIC");
    req.headers.emplace_back("nv-device-model", "PC");
    req.headers.emplace_back("User-Agent",
                             "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
                             "Chrome/128.0.0.0 Safari/537.36 GFN-PC/2.0.87.131");
}

static void authorizeAlsRequest(net::Request& req, const std::string& alsToken,
                                const std::string& deviceId = {}) {
    req.headers.emplace_back("Accept", "application/json");
    req.headers.emplace_back("Origin", "https://play.geforcenow.com");
    req.headers.emplace_back("Referer", "https://play.geforcenow.com/");
    req.headers.emplace_back("nv-client-id", "ec7e38d4-03af-4b58-b131-cfb0495903ab");
    req.headers.emplace_back("nv-browser-type", "CHROME");
    if (!deviceId.empty()) req.headers.emplace_back("nv-device-id", deviceId);
    if (!alsToken.empty()) req.headers.emplace_back("Authorization", "Bearer " + alsToken);
}

static std::string trimTrailingSlash(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

static std::string urlDecodeLocal(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out.push_back(' ');
        } else if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hex(s[i + 1]);
            const int lo = hex(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                out.push_back(s[i]);
            }
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

static std::string queryParamLocal(std::string_view target, std::string_view key) {
    const size_t qpos = target.find('?');
    if (qpos == std::string_view::npos) return {};
    std::string_view qs = target.substr(qpos + 1);
    while (!qs.empty()) {
        const size_t amp = qs.find('&');
        const std::string_view part = (amp == std::string_view::npos) ? qs : qs.substr(0, amp);
        const size_t eq = part.find('=');
        const std::string_view k = (eq == std::string_view::npos) ? part : part.substr(0, eq);
        if (k == key) {
            return eq == std::string_view::npos ? std::string() : urlDecodeLocal(part.substr(eq + 1));
        }
        if (amp == std::string_view::npos) break;
        qs.remove_prefix(amp + 1);
    }
    return {};
}

static void sendLoopbackHttpResponse(net::Socket client, int code, const char* statusText,
                                     const std::string& htmlBody) {
    if (!client.valid()) return;
    std::string resp = "HTTP/1.1 " + std::to_string(code) + " " + statusText +
                       "\r\nContent-Type: text/html; charset=utf-8"
                       "\r\nConnection: close"
                       "\r\nContent-Length: " +
                       std::to_string(htmlBody.size()) + "\r\n\r\n" + htmlBody;
    size_t sent = 0;
    while (sent < resp.size()) {
        ssize_t n = net::sendNoSignal(client, resp.data() + sent, resp.size() - sent);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

static std::vector<provider::GfnLinkedStoreInfo> seedLinkableStoreDetails() {
    std::vector<provider::GfnLinkedStoreInfo> out;
    out.reserve(sizeof(kLinkableStoreMetas) / sizeof(kLinkableStoreMetas[0]));
    for (const auto& m : kLinkableStoreMetas) {
        provider::GfnLinkedStoreInfo info;
        info.store = m.store;
        info.alsPlatform = m.alsPlatform;
        info.displayName = m.displayName;
        info.linked = false;
        info.linkingSupported = m.linkingSupported;
        info.syncSupported = m.syncSupported;
        out.push_back(std::move(info));
    }
    return out;
}

static provider::GfnLinkedStoreInfo* findStoreDetail(std::vector<provider::GfnLinkedStoreInfo>& details,
                                                     const std::string& storeSlug) {
    for (auto& d : details) {
        if (d.store == storeSlug) return &d;
    }
    return nullptr;
}

static bool parseAlsStoreObject(const json::Value& item, provider::GfnLinkedStoreInfo& out) {
    if (!item.isObject()) return false;
    const std::string rawPlat = item["platform"].str(
        item["store"].str(item["appStore"].str(item["name"].str())));
    const std::string tok = canonicalStoreToken(rawPlat);
    if (tok.empty()) return false;
    out = provider::GfnLinkedStoreInfo{};
    out.store = tok;
    out.alsPlatform = !rawPlat.empty() ? toUpperAscii(rawPlat) : defaultAlsPlatformForStore(tok);
    out.displayName = defaultStoreDisplayName(tok);
    out.linkingSupported = isStoreLinkingSupported(tok);
    out.syncSupported = isStoreSyncSupported(tok);
    out.userDisplayName = item["display_name"].str(
        item["displayName"].str(item["userDisplayName"].str(item["username"].str())));
    out.userIdentifier = item["user_id"].str(
        item["userId"].str(item["userIdentifier"].str(item["external_id"].str(item["id"].str()))));
    if (item.has("expires_in") && item["expires_in"].isNumber()) {
        out.expiresIn = item["expires_in"].asInt(0);
    } else if (item.has("expiresIn") && item["expiresIn"].isNumber()) {
        out.expiresIn = item["expiresIn"].asInt(0);
    } else {
        out.expiresIn = 0;
    }
    const auto& syncObj = item["accountSyncingData"];
    if (syncObj.isObject()) {
        out.syncState = syncObj["syncState"].str();
        out.syncDate = syncObj["syncDate"].str();
        out.syncedGames = static_cast<int>(std::max<int64_t>(0, syncObj["totalNumberOfSyncedGfnGames"].asInt(0)));
    } else {
        out.syncState = item["sync_state"].str(item["syncState"].str());
        out.syncDate = item["sync_date"].str(item["syncDate"].str());
        int64_t sg = 0;
        if (item.has("synced_games")) sg = item["synced_games"].asInt(0);
        else if (item.has("syncedGames")) sg = item["syncedGames"].asInt(0);
        else if (item.has("totalNumberOfSyncedGfnGames")) sg = item["totalNumberOfSyncedGfnGames"].asInt(0);
        out.syncedGames = static_cast<int>(std::max<int64_t>(0, sg));
    }
    const bool explicitUnlinked = item.has("linked") && item["linked"].isBool() && !item["linked"].asBool(true);
    out.linked = !explicitUnlinked && (out.expiresIn >= -1);
    return true;
}

bool GfnClient::parseAlsLinkedStores(const std::string& responseBody,
                                     std::vector<provider::GfnLinkedStoreInfo>& outDetails,
                                     std::string& err) {
    outDetails.clear();
    auto j = json::parse(responseBody);
    if (!j) {
        err = "GFN ALS response is not valid JSON";
        return false;
    }
    const json::Value* arr = nullptr;
    if (j->isArray()) {
        arr = &(*j);
    } else if (j->isObject()) {
        if ((*j)["links"].isArray()) arr = &(*j)["links"];
        else if ((*j)["items"].isArray()) arr = &(*j)["items"];
        else if ((*j)["data"].isArray()) arr = &(*j)["data"];
        else if ((*j)["stores"].isArray()) arr = &(*j)["stores"];
        else if ((*j).has("platform") || (*j).has("store")) {
            provider::GfnLinkedStoreInfo one;
            if (parseAlsStoreObject(*j, one)) outDetails.push_back(std::move(one));
            return true;
        }
    }
    if (!arr) {
        err = "GFN ALS response is not a JSON array";
        return false;
    }
    for (const auto& item : arr->items()) {
        provider::GfnLinkedStoreInfo info;
        if (parseAlsStoreObject(item, info)) {
            outDetails.push_back(std::move(info));
        }
    }
    return true;
}

bool GfnClient::parseUserAccountStores(const std::string& responseBody,
                                       std::vector<std::string>& outStores,
                                       std::string& err,
                                       int* outSyncedGames,
                                       std::vector<provider::GfnLinkedStoreInfo>* outDetails) {
    outStores.clear();
    if (outSyncedGames) *outSyncedGames = 0;
    if (outDetails) outDetails->clear();

    auto j = json::parse(responseBody);
    if (!j || !j->isObject()) {
        err = "GFN userAccount response is not valid JSON";
        return false;
    }
    const auto& data = (*j)["data"];
    const auto& acct = data["userAccount"];
    if (!acct.isObject()) {
        if ((*j)["errors"].isArray() && (*j)["errors"].size() > 0) {
            err = (*j)["errors"][0]["message"].str("GFN userAccount GraphQL error");
        } else {
            err = "GFN userAccount response missing data.userAccount";
        }
        return false;
    }

    // Optional appStoreDefinitions metadata (AccountLinkingSso.supported || AccountGamesSyncing.supported).
    // Never gate on accountLinkingMetadata.isSupported (which is false for STEAM in live GetStaticAppData).
    std::map<std::string, bool> defLinkable;
    std::map<std::string, bool> defSyncable;
    std::map<std::string, std::string> defDisplayNames;
    const json::Value* defs = nullptr;
    if (data["appStoreDefinitions"].isArray()) defs = &data["appStoreDefinitions"];
    else if (data["staticAppData"]["appStoreDefinitions"].isArray()) defs = &data["staticAppData"]["appStoreDefinitions"];
    else if (data["getStaticAppData"]["appStoreDefinitions"].isArray()) defs = &data["getStaticAppData"]["appStoreDefinitions"];
    else if (acct["appStoreDefinitions"].isArray()) defs = &acct["appStoreDefinitions"];
    if (defs) {
        for (const auto& def : defs->items()) {
            if (!def.isObject()) continue;
            const std::string tok = canonicalStoreToken(
                def["appStore"].str(def["store"].str(def["id"].str(def["name"].str()))));
            if (tok.empty()) continue;
            const auto& sso = def.has("AccountLinkingSso") ? def["AccountLinkingSso"] : def["accountLinkingSso"];
            const auto& sync = def.has("AccountGamesSyncing") ? def["AccountGamesSyncing"] : def["accountGamesSyncing"];
            const bool supported = sso["supported"].asBool(false) || sync["supported"].asBool(false);
            defLinkable[tok] = supported;
            if (sync.isObject() && sync.has("supported")) {
                defSyncable[tok] = sync["supported"].asBool(false);
            }
            const std::string dname = def["displayName"].str(def["name"].str());
            if (!dname.empty()) defDisplayNames[tok] = dname;
        }
    }

    std::vector<provider::GfnLinkedStoreInfo> details = seedLinkableStoreDetails();
    for (auto& d : details) {
        if (auto it = defLinkable.find(d.store); it != defLinkable.end()) d.linkingSupported = it->second;
        if (auto it = defSyncable.find(d.store); it != defSyncable.end()) d.syncSupported = it->second;
        if (auto it = defDisplayNames.find(d.store); it != defDisplayNames.end()) d.displayName = it->second;
    }

    for (const auto& entry : acct["storesData"].items()) {
        if (!entry.isObject()) continue;
        const std::string rawStore = entry["store"].str();
        const std::string tok = canonicalStoreToken(rawStore);
        if (tok.empty()) continue;

        int64_t expiresIn = 0;
        std::string userDisplayName;
        std::string userIdentifier;
        std::string syncState;
        std::string syncDate;
        int syncedGames = 0;

        const auto& link = entry["accountLinkingData"];
        if (link.isObject()) {
            if (link.has("expiresIn") && link["expiresIn"].isNumber()) {
                expiresIn = link["expiresIn"].asInt(0);
            } else if (link.has("expires_in") && link["expires_in"].isNumber()) {
                expiresIn = link["expires_in"].asInt(0);
            }
            userDisplayName = link["userDisplayName"].str();
            userIdentifier = link["userIdentifier"].str();
            const auto& sync = link["accountSyncingData"];
            if (sync.isObject()) {
                syncState = sync["syncState"].str();
                syncDate = sync["syncDate"].str();
                syncedGames = static_cast<int>(std::max<int64_t>(0, sync["totalNumberOfSyncedGfnGames"].asInt(0)));
            }
        }

        // Presence in storesData (even with accountLinkingData: null or {}) indicates linkage
        // unless explicitly expired (expiresIn < -1; 0 and -1 are valid non-expiring sentinels).
        const bool isLinked = (expiresIn >= -1);

        provider::GfnLinkedStoreInfo* existing = findStoreDetail(details, tok);
        if (!existing) {
            provider::GfnLinkedStoreInfo extra;
            extra.store = tok;
            extra.alsPlatform = !rawStore.empty() ? toUpperAscii(rawStore) : defaultAlsPlatformForStore(tok);
            extra.displayName = defDisplayNames.count(tok) ? defDisplayNames[tok] : defaultStoreDisplayName(tok);
            extra.linkingSupported = defLinkable.count(tok) ? defLinkable[tok] : isStoreLinkingSupported(tok);
            extra.syncSupported = defSyncable.count(tok) ? defSyncable[tok] : isStoreSyncSupported(tok);
            details.push_back(std::move(extra));
            existing = &details.back();
        }
        if (!rawStore.empty()) existing->alsPlatform = toUpperAscii(rawStore);
        existing->expiresIn = expiresIn;
        existing->linked = isLinked;
        if (!userDisplayName.empty()) existing->userDisplayName = userDisplayName;
        if (!userIdentifier.empty()) existing->userIdentifier = userIdentifier;
        if (!syncState.empty()) existing->syncState = syncState;
        if (!syncDate.empty()) existing->syncDate = syncDate;
        if (syncedGames > existing->syncedGames) existing->syncedGames = syncedGames;
    }

    int totalSynced = 0;
    for (const auto& d : details) {
        if (!d.linked) continue;
        if (std::find(outStores.begin(), outStores.end(), d.store) == outStores.end()) {
            outStores.push_back(d.store);
        }
        totalSynced += std::max(0, d.syncedGames);
    }
    if (outSyncedGames) *outSyncedGames = totalSynced;
    if (outDetails) *outDetails = std::move(details);
    return true;
}

bool GfnClient::fetchAlsLinkedStores(const std::string& alsToken,
                                     std::vector<provider::GfnLinkedStoreInfo>& outDetails,
                                     std::string& err) const {
    outDetails.clear();
    if (endpoints_.alsBase.empty() || alsToken.empty()) {
        err = "GFN ALS unavailable";
        return false;
    }
    net::Request req;
    req.method = "GET";
    req.url = trimTrailingSlash(endpoints_.alsBase) + "/v1/linking";
    authorizeAlsRequest(req, alsToken, deviceId_);
    req.timeoutMs = 8000;
    const net::Response resp = net::perform(req);
    if (!resp.ok()) {
        err = "GFN ALS linking request failed: " + describeHttpError(resp);
        return false;
    }
    return parseAlsLinkedStores(resp.body, outDetails, err);
}

bool GfnClient::fetchAlsLinkedStore(const std::string& alsToken,
                                    const std::string& storeOrPlatform,
                                    provider::GfnLinkedStoreInfo& outInfo,
                                    bool& outLinked,
                                    std::string& err) const {
    outInfo = provider::GfnLinkedStoreInfo{};
    outLinked = false;
    const std::string alsPlatform = storeToAlsPlatform(storeOrPlatform);
    if (endpoints_.alsBase.empty() || alsToken.empty() || alsPlatform.empty()) {
        err = "GFN ALS store lookup unavailable";
        return false;
    }
    net::Request req;
    req.method = "GET";
    req.url = trimTrailingSlash(endpoints_.alsBase) + "/v1/linking/" + net::urlEncode(alsPlatform);
    authorizeAlsRequest(req, alsToken, deviceId_);
    req.timeoutMs = 8000;
    const net::Response resp = net::perform(req);
    if (resp.status == 404) {
        outLinked = false;
        err.clear();
        return true;
    }
    if (!resp.ok()) {
        err = "GFN ALS store lookup failed: " + describeHttpError(resp);
        return false;
    }
    std::vector<provider::GfnLinkedStoreInfo> parsed;
    if (!parseAlsLinkedStores(resp.body, parsed, err)) return false;
    if (!parsed.empty()) {
        outInfo = parsed.front();
        outLinked = outInfo.linked;
    }
    return true;
}

bool GfnClient::fetchUserAccountStores(const std::string& accessToken,
                                       std::vector<std::string>& outStores,
                                       std::string& err,
                                       int* outSyncedGames,
                                       std::vector<provider::GfnLinkedStoreInfo>* outDetails) const {
    outStores.clear();
    if (outSyncedGames) *outSyncedGames = 0;
    if (outDetails) outDetails->clear();
    if (accessToken.empty()) {
        err = "GFN userAccount unavailable";
        return false;
    }

    bool gqlOk = false;
    std::string gqlErr;
    std::vector<std::string> gqlStores;
    std::vector<provider::GfnLinkedStoreInfo> gqlDetails;
    if (!endpoints_.catalogGraphql.empty()) {
        std::vector<std::string> gqlUrls = {endpoints_.catalogGraphql};
        if (shouldUseCatalogFallback() && endpoints_.catalogGraphqlFallback != endpoints_.catalogGraphql) {
            gqlUrls.push_back(endpoints_.catalogGraphqlFallback);
        }
        for (const auto& gqlUrl : gqlUrls) {
            json::Value body = json::Value::object();
            body.set("query", kGfnUserAccountQuery);
            net::Request req;
            req.method = "POST";
            req.url = gqlUrl;
            req.headers = {
                {"Content-Type", "application/json"},
                {"Accept", "application/json, text/plain, */*"},
                {"Accept-Encoding", "gzip"},
            };
            authorizeCatalogRequest(req, endpoints_, accessToken, deviceId_);
            req.headers.emplace_back("Origin", "https://play.geforcenow.com");
            req.headers.emplace_back("Referer", "https://play.geforcenow.com/");
            req.headers.emplace_back("nv-browser-type", "CHROME");
            req.timeoutMs = 8000;
            req.body = body.dump();
            const net::Response resp = net::perform(req);
            if (!resp.ok()) {
                gqlErr = "GFN userAccount request failed: " + describeHttpError(resp);
                continue;
            }
            int gqlSynced = 0;
            if (parseUserAccountStores(resp.body, gqlStores, gqlErr, &gqlSynced, &gqlDetails)) {
                gqlOk = true;
                gqlErr.clear();
                break;
            }
        }
    }

    bool alsOk = false;
    std::string alsErr;
    std::vector<provider::GfnLinkedStoreInfo> alsDetails;
    if (!endpoints_.alsBase.empty()) {
        alsOk = fetchAlsLinkedStores(accessToken, alsDetails, alsErr);
    }

    if (!gqlOk && !alsOk) {
        err = !gqlErr.empty() ? gqlErr : (!alsErr.empty() ? alsErr : "GFN userAccount unavailable");
        return false;
    }

    std::vector<provider::GfnLinkedStoreInfo> merged =
        gqlOk ? std::move(gqlDetails) : seedLinkableStoreDetails();

    if (alsOk) {
        for (const auto& a : alsDetails) {
            provider::GfnLinkedStoreInfo* dst = findStoreDetail(merged, a.store);
            if (!dst) {
                merged.push_back(a);
                continue;
            }
            if (a.linked) {
                dst->linked = true;
                if (dst->expiresIn < -1 || a.expiresIn != 0) dst->expiresIn = a.expiresIn;
            } else if (a.expiresIn < -1 && !gqlOk) {
                dst->linked = false;
                dst->expiresIn = a.expiresIn;
            }
            if (!a.alsPlatform.empty()) dst->alsPlatform = a.alsPlatform;
            if (!a.userDisplayName.empty()) dst->userDisplayName = a.userDisplayName;
            if (!a.userIdentifier.empty()) dst->userIdentifier = a.userIdentifier;
            if (!a.syncState.empty()) dst->syncState = a.syncState;
            if (!a.syncDate.empty()) dst->syncDate = a.syncDate;
            if (a.syncedGames > dst->syncedGames) dst->syncedGames = a.syncedGames;
            if (!gqlOk) dst->syncSupported = a.syncSupported;
        }
    }

    int totalSynced = 0;
    for (const auto& d : merged) {
        if (!d.linked) continue;
        if (std::find(outStores.begin(), outStores.end(), d.store) == outStores.end()) {
            outStores.push_back(d.store);
        }
        totalSynced += std::max(0, d.syncedGames);
    }
    if (outSyncedGames) *outSyncedGames = totalSynced;
    if (outDetails) *outDetails = std::move(merged);
    err.clear();
    return true;
}

bool GfnClient::syncStoreLibrary(const std::string& alsToken,
                                 const std::string& storeOrPlatform,
                                 std::string& err,
                                 const std::atomic<bool>* cancel,
                                 uint64_t pollTimeoutMs) const {
    err.clear();
    if (alsToken.empty() || endpoints_.alsBase.empty()) {
        err = "GFN ALS sync unavailable";
        return false;
    }
    const std::string alsPlatform = storeToAlsPlatform(storeOrPlatform);
    if (alsPlatform.empty()) {
        err = "Store sync is not supported for this storefront";
        return false;
    }
    if (!isStoreSyncSupported(storeOrPlatform) || alsPlatform == "EPIC") {
        err = "Library sync is not supported by GeForce NOW for this storefront (auto-login only)";
        return false;
    }
    if (cancel && cancel->load()) {
        err = "Store sync cancelled";
        return false;
    }

    net::Request req;
    req.method = "POST";
    req.url = trimTrailingSlash(endpoints_.alsBase) + "/v1/sync/" + net::urlEncode(alsPlatform);
    authorizeAlsRequest(req, alsToken, deviceId_);
    req.headers.emplace_back("Content-Type", "application/json");
    req.timeoutMs = 10000;
    const net::Response resp = net::perform(req);
    if (!resp.ok()) {
        err = "GFN ALS sync failed: " + describeHttpError(resp);
        return false;
    }

    const uint64_t deadline = platform::nowMs() + pollTimeoutMs;
    while (!cancel || !cancel->load()) {
        provider::GfnLinkedStoreInfo info;
        bool linked = false;
        std::string checkErr;
        if (!fetchAlsLinkedStore(alsToken, alsPlatform, info, linked, checkErr)) break;
        if (toUpperAscii(info.syncState) != "SYNC_IN_PROGRESS") break;
        if (platform::nowMs() >= deadline) break;
        const uint64_t sliceEnd = std::min<uint64_t>(deadline, platform::nowMs() + 500);
        while ((!cancel || !cancel->load()) && platform::nowMs() < sliceEnd) {
            platform::sleepMs(100);
        }
    }
    if (cancel && cancel->load()) {
        err = "Store sync cancelled";
        return false;
    }
    return true;
}

bool GfnClient::unlinkStore(const std::string& alsToken,
                            const std::string& storeOrPlatform,
                            std::string& err) const {
    err.clear();
    if (alsToken.empty() || endpoints_.alsBase.empty()) {
        err = "GFN ALS unlink unavailable";
        return false;
    }
    const std::string alsPlatform = storeToAlsPlatform(storeOrPlatform);
    if (alsPlatform.empty()) {
        err = "Store unlinking is not supported for this storefront";
        return false;
    }
    net::Request req;
    req.method = "DELETE";
    req.url = trimTrailingSlash(endpoints_.alsBase) + "/v1/linking/" + net::urlEncode(alsPlatform);
    authorizeAlsRequest(req, alsToken, deviceId_);
    req.timeoutMs = 10000;
    const net::Response resp = net::perform(req);
    if (!resp.ok()) {
        err = "GFN ALS unlink failed: " + describeHttpError(resp);
        return false;
    }
    return true;
}

bool GfnClient::linkStore(const std::string& alsToken,
                          const std::string& storeOrPlatform,
                          bool allowLoopback,
                          const std::function<void(const GfnAlsChallenge&)>& onChallenge,
                          const std::function<bool(const std::string& url)>& openUrl,
                          std::string& err,
                          const std::atomic<bool>* cancel,
                          uint64_t loopbackTimeoutMs) const {
    err.clear();
    auto cancelled = [&] { return cancel && cancel->load(); };
    if (cancelled()) {
        err = "Store linking cancelled";
        return false;
    }
    if (alsToken.empty() || endpoints_.alsBase.empty()) {
        err = "GFN ALS linking unavailable";
        return false;
    }
    const std::string alsPlatform = storeToAlsPlatform(storeOrPlatform);
    const std::string storeSlug = canonicalStoreToken(storeOrPlatform);
    if (alsPlatform.empty() || storeSlug.empty()) {
        err = "Store linking is not supported for this storefront";
        return false;
    }

    const std::string alsBase = trimTrailingSlash(endpoints_.alsBase);
    const std::string alsClientId = endpoints_.alsClientId.empty() ? "gfn-pc" : endpoints_.alsClientId;

    // 1. Desktop loopback flow across ALS whitelisted ports {2259, 6460, 7119, 8870, 9096}.
    if (allowLoopback) {
        net::socketsInit();
        net::Socket listenSock = net::kInvalidSocket;
        uint16_t boundPort = 0;
        for (uint16_t port : kAlsLoopbackPorts) {
            net::Socket sock = net::createTcpSocket();
            if (!sock.valid()) continue;
            net::setReuseOrExclusiveAddr(sock);
            net::setNonBlocking(sock, true);
            if (net::bindSocket(sock, "127.0.0.1", port) && net::listenSocket(sock, 4)) {
                listenSock = sock;
                boundPort = port;
                break;
            }
            net::closeSocket(sock);
        }

        if (listenSock.valid()) {
            const std::string redirectUri = "http://localhost:" + std::to_string(boundPort) + "/";
            net::Request req;
            req.method = "GET";
            req.url = alsBase + "/v1/login_url?platform=" + net::urlEncode(alsPlatform) +
                      "&redirect_uri=" + net::urlEncode(redirectUri) +
                      "&client_id=" + net::urlEncode(alsClientId);
            authorizeAlsRequest(req, alsToken, deviceId_);
            req.timeoutMs = 10000;
            const net::Response resp = net::perform(req);
            auto j = json::parse(resp.body);
            std::string loginUrl;
            if (resp.ok() && j && j->isObject()) {
                loginUrl = (*j)["login_url"].str(
                    (*j)["loginUrl"].str(
                        (*j)["url"].str(
                            (*j)["authorization_url"].str(
                                (*j)["verification_uri_complete"].str((*j)["verification_uri"].str())))));
            }

            if (loginUrl.rfind("http://", 0) == 0 || loginUrl.rfind("https://", 0) == 0) {
                GfnAlsChallenge ch;
                ch.alsPlatform = alsPlatform;
                ch.store = storeSlug;
                ch.mode = "loopback";
                ch.loginUrl = loginUrl;
                ch.loopbackPort = boundPort;
                if (onChallenge) onChallenge(ch);

                const bool opened = openUrl ? openUrl(loginUrl) : false;
                if (opened) {
                    const uint64_t deadline = platform::nowMs() + loopbackTimeoutMs;
                    while (platform::nowMs() < deadline) {
                        if (cancelled()) {
                            net::closeSocket(listenSock);
                            err = "Store linking cancelled";
                            return false;
                        }
                        net::Socket readArr[1] = {listenSock};
                        const int ready = net::pollSockets(readArr, 1, nullptr, 0, 100);
                        if (ready > 0) {
                            net::Socket client = net::acceptSocket(listenSock);
                            if (!client.valid()) continue;
                            net::setNonBlocking(client, false);
                            net::setRecvTimeout(client, 1000);
                            char buf[8192];
                            std::string reqData;
                            for (int chunk = 0; chunk < 4; ++chunk) {
                                const ssize_t n = net::recvSocket(client, buf, sizeof(buf));
                                if (n <= 0) break;
                                reqData.append(buf, static_cast<size_t>(n));
                                if (reqData.find("\r\n\r\n") != std::string::npos || reqData.size() >= sizeof(buf)) break;
                            }
                            const size_t sp1 = reqData.find(' ');
                            const size_t sp2 = (sp1 != std::string::npos) ? reqData.find(' ', sp1 + 1) : std::string::npos;
                            const std::string target =
                                (sp1 != std::string::npos && sp2 != std::string::npos && sp2 > sp1 + 1)
                                    ? reqData.substr(sp1 + 1, sp2 - sp1 - 1)
                                    : std::string();
                            const size_t qpos = target.find('?');
                            const std::string path = (qpos == std::string::npos) ? target : target.substr(0, qpos);
                            if (path == "/favicon.ico") {
                                sendLoopbackHttpResponse(client, 404, "Not Found", "Not Found");
                                net::closeSocket(client);
                                continue;
                            }

                            const std::string cbErr = queryParamLocal(target, "error");
                            const std::string cbDesc = queryParamLocal(target, "error_description");
                            const std::string cbPlat = queryParamLocal(target, "platform");
                            const std::string cbName = queryParamLocal(target, "display_name");
                            const std::string cbExp = queryParamLocal(target, "expires_in");

                            if (!cbErr.empty()) {
                                sendLoopbackHttpResponse(
                                    client, 200, "OK",
                                    "<html><body><h2>GeForce NOW store linking cancelled</h2>"
                                    "<p>You can close this window and return to PSBox.</p></body></html>");
                                net::closeSocket(client);
                                net::closeSocket(listenSock);
                                err = cbDesc.empty() ? ("Store linking declined: " + cbErr) : (cbErr + ": " + cbDesc);
                                return false;
                            }
                            if (!cbPlat.empty() || !cbName.empty() || !cbExp.empty()) {
                                sendLoopbackHttpResponse(
                                    client, 200, "OK",
                                    "<html><body><h2>GeForce NOW store linked</h2>"
                                    "<p>You can close this window and return to PSBox.</p></body></html>");
                                net::closeSocket(client);
                                net::closeSocket(listenSock);

                                provider::GfnLinkedStoreInfo verified;
                                bool linked = false;
                                std::string verifyErr;
                                if (!fetchAlsLinkedStore(alsToken, alsPlatform, verified, linked, verifyErr)) {
                                    err = verifyErr;
                                    return false;
                                }
                                if (!linked) {
                                    err = "Store link verification failed";
                                    return false;
                                }
                                if (isStoreSyncSupported(alsPlatform) && alsPlatform != "EPIC") {
                                    std::string syncErr;
                                    if (!syncStoreLibrary(alsToken, alsPlatform, syncErr, cancel)) {
                                        if (cancelled()) {
                                            err = "Store linking cancelled";
                                            return false;
                                        }
                                        XC_LOGW("gfn als: post-link sync warning for %s: %s",
                                                alsPlatform.c_str(), syncErr.c_str());
                                    }
                                }
                                err.clear();
                                return true;
                            }

                            sendLoopbackHttpResponse(
                                client, 404, "Not Found",
                                "<html><body><p>Waiting for GeForce NOW store callback.</p></body></html>");
                            net::closeSocket(client);
                        }
                    }
                    net::closeSocket(listenSock);
                    err = "GeForce NOW store linking timed out";
                    return false;
                }
                XC_LOGW("gfn als: loopback browser open failed; falling back to device-code flow");
            } else {
                XC_LOGW("gfn als: loopback login_url failed (%s); falling back to device-code flow",
                        resp.ok() ? "missing URL" : describeHttpError(resp).c_str());
            }
            net::closeSocket(listenSock);
        } else {
            XC_LOGW("gfn als: no whitelisted loopback port available; falling back to device-code flow");
        }
    }

    if (cancelled()) {
        err = "Store linking cancelled";
        return false;
    }

    // 2. Device-code / QR flow (consoles, TV, mobile, or desktop loopback fallback).
    json::Value dcBody = json::Value::object();
    dcBody.set("platform", alsPlatform);
    dcBody.set("client_id", alsClientId);

    net::Request dcReq;
    dcReq.method = "POST";
    dcReq.url = alsBase + "/v1/login_url";
    authorizeAlsRequest(dcReq, alsToken, deviceId_);
    dcReq.headers.emplace_back("Content-Type", "application/json");
    dcReq.timeoutMs = 10000;
    dcReq.reuseConnection = false;
    dcReq.body = dcBody.dump();

    const net::Response dcResp = net::perform(dcReq);
    auto dcJson = json::parse(dcResp.body);
    if (!dcResp.ok() || !dcJson || !dcJson->isObject()) {
        err = "GFN ALS device-code request failed: " + describeHttpError(dcResp);
        return false;
    }

    const std::string deviceCode = (*dcJson)["device_code"].str();
    const std::string userCode = (*dcJson)["user_code"].str();
    std::string verificationUri = (*dcJson)["verification_uri"].str();
    std::string verificationUriComplete = (*dcJson)["verification_uri_complete"].str();
    if (verificationUri.empty() && !verificationUriComplete.empty()) {
        verificationUri = "https://geforcenow.com/connect";
    }
    if (verificationUriComplete.empty()) verificationUriComplete = verificationUri;
    if (deviceCode.empty() || userCode.empty() ||
        (verificationUri.rfind("https://", 0) != 0 && verificationUriComplete.rfind("https://", 0) != 0)) {
        err = "Incomplete GeForce NOW ALS device authorization";
        return false;
    }

    const int expiresIn = static_cast<int>(std::clamp<int64_t>((*dcJson)["expires_in"].asInt(600), 1, 3600));
    int interval = static_cast<int>(std::clamp<int64_t>((*dcJson)["interval"].asInt(5), 1, 60));

    GfnAlsChallenge ch;
    ch.alsPlatform = alsPlatform;
    ch.store = storeSlug;
    ch.mode = "device_code";
    ch.deviceCode = deviceCode;
    ch.userCode = userCode;
    ch.verificationUri = verificationUri;
    ch.verificationUriComplete = verificationUriComplete;
    ch.expiresIn = expiresIn;
    ch.interval = interval;
    if (onChallenge) onChallenge(ch);

    const uint64_t deadline = platform::nowMs() + 1000ULL * static_cast<uint64_t>(expiresIn);
    while (!cancelled()) {
        const uint64_t nextPoll = std::min<uint64_t>(deadline, platform::nowMs() + 1000ULL * static_cast<uint64_t>(interval));
        while (!cancelled() && platform::nowMs() < nextPoll) {
            platform::sleepMs(100);
        }
        if (cancelled()) break;
        if (platform::nowMs() >= deadline) {
            err = "GeForce NOW store linking timed out";
            return false;
        }

        json::Value tokBody = json::Value::object();
        tokBody.set("client_id", alsClientId);
        tokBody.set("device_code", deviceCode);

        net::Request tokReq;
        tokReq.method = "POST";
        tokReq.url = alsBase + "/v1/token";
        authorizeAlsRequest(tokReq, alsToken, deviceId_);
        tokReq.headers.emplace_back("Content-Type", "application/json");
        tokReq.timeoutMs = 10000;
        tokReq.reuseConnection = false;
        tokReq.body = tokBody.dump();

        const net::Response tokResp = net::perform(tokReq);
        if (tokResp.ok()) {
            provider::GfnLinkedStoreInfo verified;
            bool linked = false;
            std::string verifyErr;
            if (!fetchAlsLinkedStore(alsToken, alsPlatform, verified, linked, verifyErr)) {
                err = verifyErr;
                return false;
            }
            if (!linked) {
                err = "Store link verification failed";
                return false;
            }
            if (isStoreSyncSupported(alsPlatform) && alsPlatform != "EPIC") {
                std::string syncErr;
                if (!syncStoreLibrary(alsToken, alsPlatform, syncErr, cancel)) {
                    if (cancelled()) {
                        err = "Store linking cancelled";
                        return false;
                    }
                    XC_LOGW("gfn als: post-link sync warning for %s: %s",
                            alsPlatform.c_str(), syncErr.c_str());
                }
            }
            err.clear();
            return true;
        }

        std::string oauthErr;
        if (auto tj = json::parse(tokResp.body); tj && tj->isObject()) {
            oauthErr = (*tj)["error"].str((*tj)["errorCode"].str());
        }
        if (oauthErr == "authorization_pending") {
            continue;
        }
        if (oauthErr == "slow_down") {
            interval = std::min(interval + 5, 60);
            continue;
        }
        err = "GFN ALS token poll failed: " + describeHttpError(tokResp);
        if (!oauthErr.empty()) err += " (" + oauthErr + ")";
        return false;
    }

    err = "Store linking cancelled";
    return false;
}

bool GfnClient::parseLibraryPanelIds(const std::string& responseBody,
                                     std::set<std::string>& outCmsIds,
                                     std::set<std::string>& outVariantIds) {
    outCmsIds.clear();
    outVariantIds.clear();
    auto j = json::parse(responseBody);
    if (!j || !j->isObject() || !(*j)["data"]["panels"].isArray()) return false;
    for (const auto& panel : (*j)["data"]["panels"].items()) {
        if (!panel.isObject()) continue;
        for (const auto& section : panel["sections"].items()) {
            if (!section.isObject()) continue;
            for (const auto& item : section["items"].items()) {
                if (!item.isObject()) continue;
                const auto& app = item["app"];
                if (!app.isObject()) continue;
                const std::string cmsId = jsonIdString(app["id"]);
                if (!cmsId.empty()) outCmsIds.insert(cmsId);
                for (const auto& v : app["variants"].items()) {
                    if (!v.isObject()) continue;
                    const std::string vid = jsonIdString(v["id"]);
                    if (!vid.empty()) outVariantIds.insert(vid);
                }
            }
        }
    }
    return true;
}

bool GfnClient::resolveRegion(const std::string& accessToken, std::string& region, std::string& err,
                              std::vector<std::string>* streamingRegions,
                              std::string* resolvedBaseUrl) const {
    if (streamingRegions) streamingRegions->clear();
    if (resolvedBaseUrl) resolvedBaseUrl->clear();
    if ((region.empty() || streamingRegions) && !accessToken.empty()) {
        const auto candidates = auth::gfnCloudMatchCandidates(endpoints_.cloudMatchBase);
        std::string firstError;
        for (size_t idx = 0; idx < candidates.size(); ++idx) {
            const std::string& cand = candidates[idx];
            net::Request info;
            info.url = cand + "/v2/serverInfo";
            info.headers.emplace_back("Accept", "application/json");
            info.headers.emplace_back("Accept-Encoding", "gzip");
            authorizeCatalogRequest(info, endpoints_, accessToken, deviceId_);
            const auto response = net::perform(info);
            auto data = json::parse(response.body);
            if (response.ok() && data && (*data)["requestStatus"]["statusCode"].asInt(1) == 1) {
                if (region.empty()) region = (*data)["requestStatus"]["serverId"].str();
                // The catalog uses a VPC ID. CloudMatch advertises separate,
                // human-readable allocation regions for the current partner.
                if (streamingRegions) {
                    std::string localRegion;
                    for (const auto& field : (*data)["metaData"].items()) {
                        const std::string key = field["key"].str();
                        if (key == "local-region" && localRegion.empty()) {
                            localRegion = field["value"].str();
                            continue;
                        }
                        if (key != "gfn-regions") continue;
                        const auto list = field["value"].str();
                        size_t start = 0;
                        while (start < list.size() && streamingRegions->size() < 128) {
                            const auto end = list.find(',', start);
                            auto name = list.substr(start, end - start);
                            const auto firstNonSpace = name.find_first_not_of(' ');
                            if (firstNonSpace == std::string::npos) {
                                name.clear();
                            } else {
                                name.erase(0, firstNonSpace);
                                name.erase(name.find_last_not_of(' ') + 1);
                            }
                            if (!name.empty() && name.size() <= 64 && name.find_first_of("\r\n") == std::string::npos)
                                streamingRegions->push_back(name);
                            if (end == std::string::npos) break;
                            start = end + 1;
                        }
                    }
                    if (streamingRegions->empty() && !localRegion.empty() && localRegion.size() <= 64 &&
                        localRegion.find_first_of("\r\n") == std::string::npos) {
                        streamingRegions->push_back(std::move(localRegion));
                    }
                }
                if (resolvedBaseUrl) *resolvedBaseUrl = cand;
                if (idx > 0) {
                    XC_LOGW("gfn: regional server %s failed (%s); recovered via %s",
                            candidates.front().c_str(), firstError.c_str(), cand.c_str());
                }
                break;
            }
            if (firstError.empty()) firstError = describeHttpError(response);
            // Retry alternate regional/global endpoints only on transport/DNS errors or 5xx.
            if (response.status != 0 && response.status < 500) break;
        }
        if (region.empty()) {
            err = "GFN regional server unavailable: " + firstError;
            return false;
        }
    }
    return true;
}

bool GfnClient::fetchCatalog(std::vector<GfnGame>& out, std::string& err,
                             const std::string& accessToken,
                             const std::string& vpcId,
                             const std::string& language,
                             const std::atomic<bool>* cancel,
                             int pageSize) const {
    return fetchCatalog(accessToken, vpcId, language, out, err, cancel, pageSize);
}

bool GfnClient::fetchCatalog(const std::string& accessToken,
                             const std::string& vpcId,
                             const std::string& language,
                             std::vector<GfnGame>& out,
                             std::string& err,
                             const std::atomic<bool>* cancel,
                             int pageSize) const {
    out.clear();
    if (endpoints_.catalogGraphql.empty()) {
        err = "GFN catalogGraphql endpoint is empty";
        return false;
    }
    if (pageSize <= 0) pageSize = 200;
    if (platform::isPS4() && pageSize > 100) pageSize = 100;
    // Scale page cap with pageSize so PS4's 100-item pages (and smaller test pages)
    // can load 6,500+ GFN titles without prematurely hitting the 50-page cap (50*100 = 5,000).
    const int maxPages = std::max(kMaxCatalogPages, std::min(250, (12000 + pageSize - 1) / pageSize));

    if (cancel && cancel->load()) { err = "GFN catalog fetch cancelled"; return false; }
    std::string region = vpcId;
    if (!resolveRegion(accessToken, region, err)) return false;
    std::string locale = language.empty() ? "en_US" : language;
    std::replace(locale.begin(), locale.end(), '-', '_');
    const std::string effectiveVpc = region.empty() ? "GFN-PC" : region;

    std::vector<std::string> gqlUrls = {endpoints_.catalogGraphql};
    if (shouldUseCatalogFallback() && endpoints_.catalogGraphqlFallback != endpoints_.catalogGraphql) {
        gqlUrls.push_back(endpoints_.catalogGraphqlFallback);
    }

    std::string activeGraphqlUrl;
    for (size_t urlIdx = 0; urlIdx < gqlUrls.size(); ++urlIdx) {
        out.clear();
        std::string cursor;
        std::set<std::string> seenCursors;
        std::set<std::string> seenCmsIds;
        bool endpointOk = false;

        for (int page = 0; page < maxPages; ++page) {
            if (cancel && cancel->load()) {
                err = "GFN catalog fetch cancelled";
                return false;
            }

            json::Value vars = json::Value::object();
            vars.set("vpcId", effectiveVpc);
            vars.set("language", locale);
            if (!cursor.empty()) vars.set("after", cursor);
            vars.set("first", pageSize);

            json::Value body = json::Value::object();
            body.set("query", kGfnCatalogGraphqlQuery);
            body.set("variables", std::move(vars));

            net::Request req;
            req.method = "POST";
            req.url = gqlUrls[urlIdx];
            req.headers = {
                {"Content-Type", "application/json"},
                {"Accept", "application/json"},
                {"Accept-Encoding", "gzip"},
            };
            authorizeCatalogRequest(req, endpoints_, accessToken, deviceId_);
            req.headers.emplace_back("Origin", "https://play.geforcenow.com");
            req.headers.emplace_back("Referer", "https://play.geforcenow.com/");
            req.headers.emplace_back("nv-browser-type", "CHROME");
            req.body = body.dump();

            const net::Response resp = net::perform(req);
            if (!resp.ok()) {
                err = "GFN catalog request failed: " + describeHttpError(resp);
                break;
            }

            std::vector<GfnGame> pageGames;
            bool hasNext = false;
            std::string nextCursor;
            if (!parseCatalogPage(resp.body, pageGames, hasNext, nextCursor, err)) {
                break;
            }

            for (auto& g : pageGames) {
                if (seenCmsIds.insert(g.cmsId).second) {
                    out.push_back(std::move(g));
                }
            }

            if (!hasNext) {
                endpointOk = true;
                activeGraphqlUrl = gqlUrls[urlIdx];
                break;
            }
            if (nextCursor.empty() || !seenCursors.insert(nextCursor).second) {
                err = "Invalid GFN catalog cursor";
                return false;
            }
            cursor = std::move(nextCursor);
        }

        if (endpointOk) break;
        if (urlIdx + 1 >= gqlUrls.size()) {
            if (err.empty()) err = "GFN catalog pagination limit reached";
            return false;
        }
        XC_LOGW("gfn catalog: primary endpoint failed (%s); trying fallback", err.c_str());
    }

    if (!accessToken.empty() && (!cancel || !cancel->load())) {
        std::string overlayErr;
        (void)fetchOwnedOverlayInternal(activeGraphqlUrl, /*allowFallback=*/false,
                                        accessToken, effectiveVpc, locale, out, overlayErr,
                                        cancel, pageSize, /*resetExistingOwnership=*/false);
    }
    return true;
}

bool GfnClient::fetchOwnedOverlay(const std::string& accessToken,
                                  const std::string& vpcId,
                                  const std::string& language,
                                  std::vector<GfnGame>& games,
                                  std::string& err,
                                  const std::atomic<bool>* cancel,
                                  int pageSize,
                                  bool resetExistingOwnership) const {
    return fetchOwnedOverlayInternal(endpoints_.catalogGraphql, shouldUseCatalogFallback(),
                                     accessToken, vpcId, language, games, err,
                                     cancel, pageSize, resetExistingOwnership);
}

bool GfnClient::fetchOwnedOverlayInternal(const std::string& preferredGraphqlUrl,
                                          bool allowFallback,
                                          const std::string& accessToken,
                                          const std::string& vpcId,
                                          const std::string& language,
                                          std::vector<GfnGame>& games,
                                          std::string& err,
                                          const std::atomic<bool>* cancel,
                                          int pageSize,
                                          bool resetExistingOwnership) const {
    err.clear();
    if (accessToken.empty()) {
        err = "GFN access token is empty";
        return false;
    }
    if (preferredGraphqlUrl.empty()) {
        err = "GFN catalogGraphql endpoint is empty";
        return false;
    }
    if (cancel && cancel->load()) {
        err = "GFN owned overlay fetch cancelled";
        return false;
    }
    if (pageSize <= 0) pageSize = 200;
    if (platform::isPS4() && pageSize > 100) pageSize = 100;
    const int maxPages = std::max(kMaxCatalogPages, std::min(250, (12000 + pageSize - 1) / pageSize));

    std::string locale = language.empty() ? "en_US" : language;
    std::replace(locale.begin(), locale.end(), '-', '_');
    const std::string effectiveVpc = vpcId.empty() ? "GFN-PC" : vpcId;

    std::vector<std::string> gqlUrls = {preferredGraphqlUrl};
    if (allowFallback && !endpoints_.catalogGraphqlFallback.empty() &&
        endpoints_.catalogGraphqlFallback != preferredGraphqlUrl) {
        gqlUrls.push_back(endpoints_.catalogGraphqlFallback);
    }

    // 1. Official my_library filtered query ($filters: AppFilterFields!).
    bool myOk = false;
    std::string activeGraphqlUrl = gqlUrls.front();
    std::string lastMyErr;
    std::vector<GfnGame> fetchedMyGames;
    for (size_t urlIdx = 0; urlIdx < gqlUrls.size(); ++urlIdx) {
        fetchedMyGames.clear();
        std::string myCursor;
        std::set<std::string> seenMyCursors;
        bool endpointOk = false;
        for (int page = 0; page < maxPages; ++page) {
            if (cancel && cancel->load()) {
                err = "GFN owned overlay fetch cancelled";
                return false;
            }

            json::Value statusFilter = json::Value::object();
            statusFilter.set("notEquals", "NOT_OWNED");
            json::Value libFilter = json::Value::object();
            libFilter.set("status", std::move(statusFilter));
            json::Value gfnFilter = json::Value::object();
            gfnFilter.set("library", std::move(libFilter));
            json::Value varFilter = json::Value::object();
            varFilter.set("gfn", std::move(gfnFilter));
            json::Value filters = json::Value::object();
            filters.set("variants", std::move(varFilter));

            json::Value mVars = json::Value::object();
            mVars.set("vpcId", effectiveVpc);
            mVars.set("locale", locale);
            mVars.set("fetchCount", pageSize);
            mVars.set("cursor", myCursor);
            mVars.set("filters", std::move(filters));

            json::Value mBody = json::Value::object();
            mBody.set("query", kGfnMyLibraryQuery);
            mBody.set("variables", std::move(mVars));

            net::Request mReq;
            mReq.method = "POST";
            mReq.url = gqlUrls[urlIdx];
            mReq.headers = {
                {"Content-Type", "application/json"},
                {"Accept", "application/json, text/plain, */*"},
                {"Accept-Encoding", "gzip"},
            };
            authorizeCatalogRequest(mReq, endpoints_, accessToken, deviceId_);
            mReq.headers.emplace_back("Origin", "https://play.geforcenow.com");
            mReq.headers.emplace_back("Referer", "https://play.geforcenow.com/");
            mReq.headers.emplace_back("nv-browser-type", "CHROME");
            mReq.timeoutMs = 10000;
            mReq.body = mBody.dump();

            const net::Response mResp = net::perform(mReq);
            if (!mResp.ok()) {
                lastMyErr = "GFN my_library request failed: " + describeHttpError(mResp);
                break;
            }

            std::vector<GfnGame> libGames;
            bool myHasNext = false;
            std::string myNextCursor;
            std::string myErr;
            if (!parseCatalogPage(mResp.body, libGames, myHasNext, myNextCursor, myErr)) {
                lastMyErr = myErr;
                break;
            }
            endpointOk = true;
            for (auto& lg : libGames) {
                fetchedMyGames.push_back(std::move(lg));
            }
            if (!myHasNext || myNextCursor.empty() || !seenMyCursors.insert(myNextCursor).second) break;
            myCursor = std::move(myNextCursor);
        }
        if (endpointOk) {
            myOk = true;
            activeGraphqlUrl = gqlUrls[urlIdx];
            break;
        }
    }

    // 2. Best-effort merge of NVIDIA's LIBRARY panel ("My Library" / "My Private Games").
    struct PanelApp {
        std::string cmsId;
        std::vector<GfnVariant> variants;
    };
    bool panelOk = false;
    std::vector<PanelApp> panelApps;
    if (!cancel || !cancel->load()) {
        json::Value pVars = json::Value::object();
        pVars.set("vpcId", effectiveVpc);
        pVars.set("locale", locale);
        json::Value pNames = json::Value::array();
        pNames.push("LIBRARY");
        pVars.set("panelNames", std::move(pNames));
        json::Value pBody = json::Value::object();
        pBody.set("query", kGfnLibraryPanelsQuery);
        pBody.set("variables", std::move(pVars));
        net::Request pReq;
        pReq.method = "POST";
        pReq.url = activeGraphqlUrl;
        pReq.headers = {
            {"Content-Type", "application/json"},
            {"Accept", "application/json, text/plain, */*"},
            {"Accept-Encoding", "gzip"},
        };
        authorizeCatalogRequest(pReq, endpoints_, accessToken, deviceId_);
        pReq.headers.emplace_back("Origin", "https://play.geforcenow.com");
        pReq.headers.emplace_back("Referer", "https://play.geforcenow.com/");
        pReq.headers.emplace_back("nv-browser-type", "CHROME");
        pReq.timeoutMs = 8000;
        pReq.body = pBody.dump();
        const net::Response pResp = net::perform(pReq);
        if (pResp.ok()) {
            if (auto pj = json::parse(pResp.body); pj && pj->isObject() && (*pj)["data"]["panels"].isArray()) {
                panelOk = true;
                for (const auto& panel : (*pj)["data"]["panels"].items()) {
                    if (!panel.isObject()) continue;
                    for (const auto& section : panel["sections"].items()) {
                        if (!section.isObject()) continue;
                        for (const auto& item : section["items"].items()) {
                            if (!item.isObject()) continue;
                            const auto& app = item["app"];
                            if (!app.isObject()) continue;
                            PanelApp pa;
                            pa.cmsId = jsonIdString(app["id"]);
                            if (pa.cmsId.empty()) continue;
                            const auto& pVarsArr = app["variants"];
                            if (pVarsArr.isArray()) {
                                for (const auto& pv : pVarsArr.items()) {
                                    if (!pv.isObject()) continue;
                                    GfnVariant lv;
                                    lv.appId = jsonIdString(pv["id"]);
                                    lv.appStore = toUpperAscii(pv["appStore"].str(pv["store"].str()));
                                    if (pv["gfn"].has("library")) {
                                        parseLibraryBlock(pv["gfn"]["library"], lv.owned, lv.selected);
                                    } else if (pv.has("library")) {
                                        parseLibraryBlock(pv["library"], lv.owned, lv.selected);
                                    } else {
                                        // Legacy/mock LIBRARY panel items omit per-variant library.status;
                                        // only the listed variant is marked owned, not sibling store variants.
                                        lv.owned = true;
                                    }
                                    if (lv.owned || lv.selected) {
                                        pa.variants.push_back(std::move(lv));
                                    }
                                }
                            }
                            panelApps.push_back(std::move(pa));
                        }
                    }
                }
            }
        }
    }

    if (cancel && cancel->load()) {
        err = "GFN owned overlay fetch cancelled";
        return false;
    }
    if (!myOk && !panelOk) {
        err = lastMyErr.empty() ? "GFN owned overlay unavailable" : lastMyErr;
        return false;
    }

    if (resetExistingOwnership) {
        for (auto& g : games) {
            g.owned = false;
            g.selected = false;
            for (auto& v : g.variants) {
                v.owned = false;
                v.selected = false;
            }
        }
    }

    std::map<std::string, size_t> cmsIndex;
    for (size_t i = 0; i < games.size(); ++i) {
        cmsIndex[games[i].cmsId] = i;
    }

    auto mergeVariantOwnership = [&](GfnGame& dst, const GfnVariant& lv) {
        bool matched = false;
        for (auto& dv : dst.variants) {
            const bool idMatch = !lv.appId.empty() && dv.appId == lv.appId;
            const bool storeMatch = !lv.appStore.empty() && !dv.appStore.empty() &&
                                    canonicalStoreToken(dv.appStore) == canonicalStoreToken(lv.appStore);
            if (!idMatch && !storeMatch) continue;
            matched = true;
            if (lv.owned) {
                dv.owned = true;
                dst.owned = true;
            }
            if (lv.selected) {
                dv.selected = true;
                dst.selected = true;
            }
            if (dv.storeUrl.empty() && !lv.storeUrl.empty()) dv.storeUrl = lv.storeUrl;
        }
        if (!matched && (lv.owned || lv.selected)) {
            dst.variants.push_back(lv);
            if (lv.owned) dst.owned = true;
            if (lv.selected) dst.selected = true;
        }
        if (const GfnVariant* primary = selectVariant(dst, {})) {
            if (!primary->appId.empty()) dst.appId = primary->appId;
            if (!primary->appStore.empty()) dst.storePlatform = primary->appStore;
        }
    };

    for (auto& lg : fetchedMyGames) {
        auto it = cmsIndex.find(lg.cmsId);
        if (it == cmsIndex.end()) {
            cmsIndex[lg.cmsId] = games.size();
            games.push_back(std::move(lg));
        } else {
            GfnGame& dst = games[it->second];
            for (const auto& lv : lg.variants) {
                mergeVariantOwnership(dst, lv);
            }
            if (lg.variants.empty() && lg.owned && dst.variants.empty()) {
                dst.owned = true;
            }
        }
    }

    for (const auto& pa : panelApps) {
        auto it = cmsIndex.find(pa.cmsId);
        if (it == cmsIndex.end()) continue;
        GfnGame& dst = games[it->second];
        if (pa.variants.empty()) {
            if (dst.variants.empty()) dst.owned = true;
            continue;
        }
        for (const auto& lv : pa.variants) {
            mergeVariantOwnership(dst, lv);
        }
    }
    return true;
}

void GfnCatalog::setTierPolicy(provider::GfnTierPolicy policy) {
    tierPolicy_ = policy;
    tierSetExplicitly_ = true;
}

void GfnCatalog::setTier(provider::GfnTier tier) {
    setTierPolicy(provider::policyForTier(tier));
}

void GfnCatalog::setStoreFilter(std::string storeFilter) {
    storeFilter_ = canonicalStoreToken(storeFilter);
    storeFilterSetExplicitly_ = true;
}

bool GfnCatalog::load(const GfnClient& client,
                      const std::string& accessToken,
                      const std::string& vpcId,
                      const std::string& language,
                      std::string& err,
                      const std::atomic<bool>* cancel,
                      bool saveCacheNow) {
    std::vector<GfnGame> fetched;
    if (!client.fetchCatalog(accessToken, vpcId, language, fetched, err, cancel)) {
        return false;
    }
    games_ = std::move(fetched);
    applyExternalOwnedLocked();
    loaded_ = true;
    const std::time_t nowSec = std::time(nullptr);
    cacheSavedAt_ = (nowSec > 0) ? static_cast<int64_t>(nowSec) : 0;
    cacheVpcId_ = vpcId;
    cacheLanguage_ = language.empty() ? "en_US" : language;
    std::replace(cacheLanguage_.begin(), cacheLanguage_.end(), '-', '_');
    if (saveCacheNow && !cachePath_.empty()) {
        saveCache();
    }
    size_t ownedCount = 0, f2pCount = 0;
    for (const auto& g : games_) {
        if (g.owned) ++ownedCount;
        if (g.freeToPlay) ++f2pCount;
    }
    XC_LOGI("gfn catalog: loaded %zu games (%zu owned, %zu f2p)", games_.size(), ownedCount, f2pCount);
    return true;
}

bool GfnCatalog::refreshOwned(const GfnClient& client,
                              const std::string& accessToken,
                              const std::string& vpcId,
                              const std::string& language,
                              std::string& err,
                              const std::atomic<bool>* cancel,
                              bool saveCacheNow) {
    if (!client.fetchOwnedOverlay(accessToken, vpcId, language, games_, err, cancel, 200,
                                  /*resetExistingOwnership=*/true)) {
        return false;
    }
    applyExternalOwnedLocked();
    loaded_ = true;
    if (saveCacheNow && !cachePath_.empty()) {
        saveCache();
    }
    size_t ownedCount = 0, f2pCount = 0;
    for (const auto& g : games_) {
        if (g.owned) ++ownedCount;
        if (g.freeToPlay) ++f2pCount;
    }
    XC_LOGI("gfn catalog: fast owned refresh for %zu games (%zu owned, %zu f2p)",
            games_.size(), ownedCount, f2pCount);
    return true;
}

void GfnCatalog::setGames(std::vector<GfnGame> games) {
    games_ = std::move(games);
    applyExternalOwnedLocked();
    loaded_ = true;
}

void GfnCatalog::setExternalOwned(std::map<std::string, std::set<std::string>> ownedByStore) {
    externalOwnedByStore_ = std::move(ownedByStore);
    applyExternalOwnedLocked();
}

void GfnCatalog::setFreeThisWeek(std::vector<GfnFreeThisWeekEntry> items) {
    freeThisWeek_ = std::move(items);
}

void GfnCatalog::applyExternalOwnedLocked() {
    if (games_.empty() || externalOwnedByStore_.empty()) return;
    std::unordered_map<std::string, size_t> cmsIdx;
    cmsIdx.reserve(games_.size());
    for (size_t i = 0; i < games_.size(); ++i) {
        if (!games_[i].cmsId.empty()) cmsIdx.emplace(games_[i].cmsId, i);
    }
    for (const auto& [rawStore, cmsIds] : externalOwnedByStore_) {
        const std::string storeTok = canonicalStoreToken(rawStore);
        if (storeTok.empty() || cmsIds.empty()) continue;
        for (const auto& cid : cmsIds) {
            auto it = cmsIdx.find(stripProductIdPrefix(cid));
            if (it == cmsIdx.end()) continue;
            GfnGame& g = games_[it->second];
            bool matchedVariant = false;
            for (auto& v : g.variants) {
                if (canonicalStoreToken(v.appStore) == storeTok) {
                    v.owned = true;
                    g.owned = true;
                    matchedVariant = true;
                }
            }
            if (!matchedVariant && g.variants.empty() &&
                (canonicalStoreToken(g.storePlatform) == storeTok || storeTok == "played")) {
                g.owned = true;
            }
        }
    }
}

void GfnCatalog::clear() {
    games_.clear();
    recent_.clear();
    externalOwnedByStore_.clear();
    freeThisWeek_.clear();
    loaded_ = false;
    cacheSavedAt_ = 0;
    cacheVpcId_.clear();
    cacheLanguage_.clear();
}

bool GfnCatalog::isPs4() const {
    return (ps4Override_ >= 0) ? (ps4Override_ != 0) : platform::isPS4();
}

void GfnCatalog::copyMetadataFrom(const GfnCatalog& other) {
    cachePath_ = other.cachePath_;
    tierPolicy_ = other.tierPolicy_;
    tierSetExplicitly_ = other.tierSetExplicitly_;
    storeFilter_ = other.storeFilter_;
    storeFilterSetExplicitly_ = other.storeFilterSetExplicitly_;
    recent_ = other.recent_;
    favorites_ = other.favorites_;
    playtime_ = other.playtime_;
    externalOwnedByStore_ = other.externalOwnedByStore_;
    freeThisWeek_ = other.freeThisWeek_;
    cacheSavedAt_ = other.cacheSavedAt_;
    cacheVpcId_ = other.cacheVpcId_;
    cacheLanguage_ = other.cacheLanguage_;
    ps4Override_ = other.ps4Override_;
}

bool GfnCatalog::loadCache() {
    if (cachePath_.empty()) return false;
    std::string text;
    if (!fs::readFile(cachePath_, text)) return false;

    const bool compactPs4 = isPs4();
    std::vector<GfnGame> loadedGames;
    const bool usedStreamed = extractGfnGamesIncrementally(text, loadedGames, compactPs4);

    auto j = json::parse(text);
    std::string().swap(text);
    if (!j || !j->isObject()) return false;
    if ((*j)["version"].asInt(0) != kGfnCacheVersion) return false;

    if (!tierSetExplicitly_ && j->has("tier")) {
        int rawTier = static_cast<int>((*j)["tier"].asInt(static_cast<int>(provider::GfnTier::Free)));
        if (rawTier >= static_cast<int>(provider::GfnTier::Unknown) &&
            rawTier <= static_cast<int>(provider::GfnTier::Ultimate)) {
            tierPolicy_ = provider::policyForTier(static_cast<provider::GfnTier>(rawTier));
        }
    }
    if (!storeFilterSetExplicitly_ && j->has("storeFilter")) {
        storeFilter_ = canonicalStoreToken((*j)["storeFilter"].str());
    }

    if (!usedStreamed) {
        std::set<std::string> seenCms;
        for (const auto& item : (*j)["games"].items()) {
            if (!item.isObject()) continue;
            GfnGame g = deserializeGame(item, compactPs4);
            if (!g.cmsId.empty() && !g.title.empty() && seenCms.insert(g.cmsId).second) {
                loadedGames.push_back(std::move(g));
            }
        }
    }

    std::vector<std::string> loadedRecent;
    for (const auto& r : (*j)["recent"].items()) {
        std::string pid = canonicalProductId(r.str());
        if (!pid.empty() && std::find(loadedRecent.begin(), loadedRecent.end(), pid) == loadedRecent.end()) {
            loadedRecent.push_back(std::move(pid));
        }
    }
    const int64_t savedAt = (*j)["savedAt"].asInt(0);
    std::string savedVpc = (*j)["vpcId"].str();
    std::string savedLang = (*j)["language"].str();
    j.reset();

    games_ = std::move(loadedGames);
    recent_ = std::move(loadedRecent);
    cacheSavedAt_ = (savedAt > 0) ? savedAt : 0;
    cacheVpcId_ = std::move(savedVpc);
    cacheLanguage_ = std::move(savedLang);
    applyExternalOwnedLocked();
    loaded_ = true;
    XC_LOGI("gfn catalog: loaded %zu cached games from %s", games_.size(), cachePath_.c_str());
    return true;
}

bool GfnCatalog::saveCache() const {
    if (cachePath_.empty()) return false;
    fs::makeDirsForFile(cachePath_);

    // Stream-serialize via a small chunked buffer directly to a temp file and
    // rename atomically so saving 6,500+ games never allocates a 100 MB DOM + string in RAM.
    const std::string tmp = cachePath_ + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        XC_LOGW("gfn catalog: failed to open temp cache %s", tmp.c_str());
        return false;
    }

    std::string out;
    out.reserve(32768);
    bool writeOk = true;
    auto flush = [&](bool force) {
        if (!force && out.size() < 16384) return;
        if (!out.empty()) {
            if (writeOk && std::fwrite(out.data(), 1, out.size(), f) != out.size()) writeOk = false;
            out.clear();
        }
    };
    auto emitStrArray = [&](const std::vector<std::string>& items) {
        out.push_back('[');
        for (size_t i = 0; i < items.size(); ++i) {
            if (i) out.push_back(',');
            appendJsonStr(out, items[i]);
            flush(false);
        }
        out.push_back(']');
    };

    out.push_back('{');
    bool first = true;
    appendJsonKey(out, first, "version");
    out += std::to_string(kGfnCacheVersion);
    appendJsonKey(out, first, "tier");
    out += std::to_string(static_cast<int>(tierPolicy_.tier));
    appendJsonKey(out, first, "maxSessionSeconds");
    out += std::to_string(tierPolicy_.maxSessionSeconds);
    appendJsonKey(out, first, "storeFilter");
    appendJsonStr(out, storeFilter_);
    if (cacheSavedAt_ > 0) {
        appendJsonKey(out, first, "savedAt");
        out += std::to_string(cacheSavedAt_);
    }
    if (!cacheVpcId_.empty()) {
        appendJsonKey(out, first, "vpcId");
        appendJsonStr(out, cacheVpcId_);
    }
    if (!cacheLanguage_.empty()) {
        appendJsonKey(out, first, "language");
        appendJsonStr(out, cacheLanguage_);
    }
    appendJsonKey(out, first, "recent");
    emitStrArray(recent_);

    appendJsonKey(out, first, "games");
    out.push_back('[');
    for (size_t gi = 0; gi < games_.size(); ++gi) {
        const auto& g = games_[gi];
        if (gi) out.push_back(',');
        out.push_back('{');
        bool gf = true;
        appendJsonKey(out, gf, "cmsId");          appendJsonStr(out, g.cmsId);
        appendJsonKey(out, gf, "appId");          appendJsonStr(out, g.appId);
        appendJsonKey(out, gf, "title");          appendJsonStr(out, g.title);
        appendJsonKey(out, gf, "sortName");       appendJsonStr(out, g.sortName);
        appendJsonKey(out, gf, "publisherName");  appendJsonStr(out, g.publisherName);
        appendJsonKey(out, gf, "description");    appendJsonStr(out, g.description);
        appendJsonKey(out, gf, "genres");         emitStrArray(g.genres);
        appendJsonKey(out, gf, "boxArtUrl");      appendJsonStr(out, g.boxArtUrl);
        appendJsonKey(out, gf, "heroUrl");        appendJsonStr(out, g.heroUrl);
        if (!g.keyArtUrl.empty()) {
            appendJsonKey(out, gf, "keyArtUrl");  appendJsonStr(out, g.keyArtUrl);
        }
        if (!g.tvBannerUrl.empty()) {
            appendJsonKey(out, gf, "tvBannerUrl"); appendJsonStr(out, g.tvBannerUrl);
        }
        appendJsonKey(out, gf, "storePlatform");  appendJsonStr(out, g.storePlatform);
        appendJsonKey(out, gf, "playType");       appendJsonStr(out, g.playType);
        appendJsonKey(out, gf, "catalogType");    appendJsonStr(out, g.catalogType);
        appendJsonKey(out, gf, "freeToPlay");     out += g.freeToPlay ? "true" : "false";
        appendJsonKey(out, gf, "owned");          out += g.owned ? "true" : "false";
        appendJsonKey(out, gf, "selected");       out += g.selected ? "true" : "false";
        appendJsonKey(out, gf, "mouseKeyboard");  out += g.mouseKeyboard ? "true" : "false";
        appendJsonKey(out, gf, "variants");
        out.push_back('[');
        for (size_t vi = 0; vi < g.variants.size(); ++vi) {
            const auto& v = g.variants[vi];
            if (vi) out.push_back(',');
            out.push_back('{');
            bool vf = true;
            appendJsonKey(out, vf, "appId");       appendJsonStr(out, v.appId);
            appendJsonKey(out, vf, "appStore");    appendJsonStr(out, v.appStore);
            if (!v.storeUrl.empty()) {
                appendJsonKey(out, vf, "storeUrl"); appendJsonStr(out, v.storeUrl);
            }
            if (!v.osType.empty()) {
                appendJsonKey(out, vf, "osType");  appendJsonStr(out, v.osType);
            }
            appendJsonKey(out, vf, "owned");       out += v.owned ? "true" : "false";
            appendJsonKey(out, vf, "freeToPlay");  out += v.freeToPlay ? "true" : "false";
            appendJsonKey(out, vf, "selected");    out += v.selected ? "true" : "false";
            if (!v.supportedControls.empty()) {
                appendJsonKey(out, vf, "supportedControls");
                emitStrArray(v.supportedControls);
            }
            out.push_back('}');
        }
        out.push_back(']');
        out.push_back('}');
        flush(false);
    }
    out.push_back(']');
    out.push_back('}');
    flush(true);

    if (std::fflush(f) != 0) writeOk = false;
    if (std::fclose(f) != 0) writeOk = false;
    if (!writeOk || !fs::renameReplace(tmp, cachePath_)) {
        fs::removeFile(tmp);
        XC_LOGW("gfn catalog: failed to write cache %s", cachePath_.c_str());
        return false;
    }
    return true;
}

const GfnGame* GfnCatalog::findGame(const std::string& productIdOrCmsId, const std::string& titleId) const {
    const std::string targetCms = stripProductIdPrefix(productIdOrCmsId);
    if (!targetCms.empty()) {
        for (const auto& g : games_) {
            if (g.cmsId == targetCms) return &g;
        }
    }
    const std::string lookupAppId = !titleId.empty() ? titleId : targetCms;
    if (!lookupAppId.empty()) {
        for (const auto& g : games_) {
            if (g.appId == lookupAppId) return &g;
            for (const auto& v : g.variants) {
                if (v.appId == lookupAppId) return &g;
            }
        }
    }
    return nullptr;
}

std::vector<ui::GameRow> GfnCatalog::rows() const {
    std::vector<ui::GameRow> out;
    if (games_.empty()) return out;

    const bool ps4 = isPs4();
    const size_t maxGenreRows = ps4 ? kPs4MaxGenreRows : kMaxGenreRows;
    constexpr size_t kGfnShelfPreviewItems = 30;
    const size_t maxRowItems = kGfnShelfPreviewItems;
    auto makeTile = [&](const GfnGame& g) { return toGameTile(g, tierPolicy_, storeFilter_, ps4); };
    auto makeShowAllTile = [](const std::string& title, const std::string& key, size_t total) {
        ui::GameTile t;
        t.isShowAllTile = true;
        t.showAllCategoryKey = key;
        t.showAllTotalCount = total;
        t.name = title;
        t.provider = provider::ProviderKind::GeForceNow;
        t.playable = true;
        t.purchasable = false;
        t.description.clear();
        return t;
    };

    // 0. Free This Week (Epic / Steam / GOG 100%-off giveaways present in GFN, auto-hidden once owned)
    if (!freeThisWeek_.empty()) {
        ui::GameRow freeRow;
        freeRow.title = "GeForce NOW • Free This Week";
        freeRow.gamePassBadges = false;
        freeRow.isGrid = false;
        std::set<std::string> seen;
        for (const auto& entry : freeThisWeek_) {
            const GfnGame* g = findGame(entry.cmsId);
            if (!g || !matchesStoreFilter(*g, storeFilter_)) continue;
            if (!seen.insert(g->cmsId).second) continue;
            const std::string storeTok = canonicalStoreToken(entry.store);
            const GfnVariant* mv = nullptr;
            for (const auto& v : g->variants) {
                if (canonicalStoreToken(v.appStore) == storeTok) {
                    mv = &v;
                    break;
                }
            }
            if (!mv) continue;
            if (ownsVariant(*g, mv)) continue; // Already acquired -> removed from Free This Week
            ui::GameTile t = toGameTile(*g, tierPolicy_, storeTok, ps4);
            t.freeInStore = true;
            t.purchasable = true;
            if (!entry.claimUrl.empty()) {
                for (auto& sv : t.storeVariants) {
                    if (canonicalStoreToken(sv.store) == storeTok && sv.storeUrl.empty()) {
                        sv.storeUrl = entry.claimUrl;
                    }
                }
            }
            freeRow.tiles.push_back(std::move(t));
        }
        if (!freeRow.tiles.empty()) out.push_back(std::move(freeRow));
    }

    // 1. Favorites
    if (!favorites_.empty()) {
        ui::GameRow favRow;
        favRow.title = "Favorites";
        favRow.gamePassBadges = false;
        favRow.isGrid = false;
        std::set<std::string> seen;
        for (const auto& favId : favorites_) {
            if (favId.empty()) continue;
            const GfnGame* g = findGame(favId);
            if (!g || !matchesStoreFilter(*g, storeFilter_)) continue;
            if (seen.insert(g->cmsId).second) {
                favRow.tiles.push_back(makeTile(*g));
            }
        }
        if (!favRow.tiles.empty()) out.push_back(std::move(favRow));
    }

    // 2. Recently Played
    if (!recent_.empty()) {
        ui::GameRow recentRow;
        recentRow.title = "Recently Played";
        recentRow.gamePassBadges = false;
        recentRow.isGrid = false;
        std::set<std::string> seen;
        for (const auto& pid : recent_) {
            const GfnGame* g = findGame(pid);
            if (!g || !matchesStoreFilter(*g, storeFilter_)) continue;
            if (seen.insert(g->cmsId).second) {
                recentRow.tiles.push_back(makeTile(*g));
            }
        }
        if (!recentRow.tiles.empty()) out.push_back(std::move(recentRow));
    }

    // Collect store-filtered games
    std::vector<const GfnGame*> filtered;
    filtered.reserve(games_.size());
    for (const auto& g : games_) {
        if (matchesStoreFilter(g, storeFilter_)) filtered.push_back(&g);
    }
    if (filtered.empty()) return out;

    // 3. GeForce NOW • Free to Play
    bool hasF2pShelf = false;
    {
        ui::GameRow f2pRow;
        f2pRow.title = "GeForce NOW • Free to Play";
        f2pRow.gamePassBadges = false;
        f2pRow.isGrid = false;
        struct KeyedGame {
            std::string key;
            const GfnGame* game;
        };
        std::vector<KeyedGame> f2pGames;
        for (const auto* g : filtered) {
            if (isFreeCatalogGame(*g) && makeTile(*g).freeToPlay) f2pGames.push_back({sortKeyOf(*g), g});
        }
        std::sort(f2pGames.begin(), f2pGames.end(), [](const KeyedGame& a, const KeyedGame& b) {
            return a.key < b.key;
        });
        const bool truncated = f2pGames.size() > maxRowItems;
        const size_t f2pLimit = std::min(f2pGames.size(), maxRowItems);
        f2pRow.tiles.reserve(f2pLimit + (truncated ? 1 : 0));
        for (size_t i = 0; i < f2pLimit; ++i) f2pRow.tiles.push_back(makeTile(*f2pGames[i].game));
        if (truncated) f2pRow.tiles.push_back(makeShowAllTile(f2pRow.title, "__GFN_F2P__", f2pGames.size()));
        if (!f2pRow.tiles.empty()) {
            hasF2pShelf = true;
            out.push_back(std::move(f2pRow));
        }
    }

    // 4. GeForce NOW • Popular
    {
        ui::GameRow popRow;
        popRow.title = "GeForce NOW • Popular";
        popRow.gamePassBadges = false;
        popRow.isGrid = false;
        const bool truncated = filtered.size() > maxRowItems;
        const size_t limit = std::min(filtered.size(), maxRowItems);
        popRow.tiles.reserve(limit + (truncated ? 1 : 0));
        for (size_t i = 0; i < limit; ++i) {
            popRow.tiles.push_back(makeTile(*filtered[i]));
        }
        if (truncated) popRow.tiles.push_back(makeShowAllTile(popRow.title, "__GFN_POPULAR__", filtered.size()));
        if (!popRow.tiles.empty()) out.push_back(std::move(popRow));
    }

    // 5. Genre rows
    std::map<std::string, std::vector<const GfnGame*>> byGenre;
    for (const auto* g : filtered) {
        for (const auto& genre : g->genres) {
            if (genre.empty()) continue;
            if (hasF2pShelf && toUpperAscii(genre) == "FREE_TO_PLAY") continue;
            byGenre[genre].push_back(g);
        }
    }
    std::vector<std::pair<std::string, std::vector<const GfnGame*>>> genreList;
    genreList.reserve(byGenre.size());
    for (auto& [genre, list] : byGenre) {
        genreList.emplace_back(genre, std::move(list));
    }
    std::sort(genreList.begin(), genreList.end(), [](const auto& a, const auto& b) {
        if (a.second.size() != b.second.size()) return a.second.size() > b.second.size();
        return a.first < b.first;
    });
    if (genreList.size() > maxGenreRows) genreList.resize(maxGenreRows);
    for (auto& [genre, list] : genreList) {
        struct KeyedGenreGame {
            bool priority;
            std::string key;
            const GfnGame* game;
        };
        std::vector<KeyedGenreGame> keyed;
        keyed.reserve(list.size());
        for (const auto* g : list) {
            keyed.push_back({isFreeCatalogGame(*g) || g->owned, sortKeyOf(*g), g});
        }
        std::sort(keyed.begin(), keyed.end(), [](const KeyedGenreGame& a, const KeyedGenreGame& b) {
            if (a.priority != b.priority) return a.priority > b.priority;
            return a.key < b.key;
        });
        ui::GameRow row;
        row.title = genre;
        row.gamePassBadges = false;
        row.isGrid = false;
        const bool truncated = keyed.size() > maxRowItems;
        const size_t limit = std::min(keyed.size(), maxRowItems);
        row.tiles.reserve(limit + (truncated ? 1 : 0));
        for (size_t i = 0; i < limit; ++i) row.tiles.push_back(makeTile(*keyed[i].game));
        if (truncated) row.tiles.push_back(makeShowAllTile(genre, genre, keyed.size()));
        if (!row.tiles.empty()) out.push_back(std::move(row));
    }

    return out;
}

std::vector<ui::GameTile> GfnCatalog::owned() const {
    const bool stripCold = isPs4();
    struct Entry {
        const GfnGame* game;
        ui::GameTile tile;
    };
    std::vector<Entry> entries;
    for (const auto& g : games_) {
        if (!matchesStoreFilter(g, storeFilter_)) continue;
        const GfnVariant* v = selectVariant(g, storeFilter_);
        const bool isOwned = ownsVariant(g, v);
        if (!isOwned) continue;
        entries.push_back({&g, toGameTile(g, tierPolicy_, storeFilter_, stripCold)});
    }

    auto rankRecent = [&](const ui::GameTile& t) -> size_t {
        auto it = std::find(recent_.begin(), recent_.end(), t.productId);
        if (it != recent_.end()) return static_cast<size_t>(it - recent_.begin());
        if (!t.titleId.empty()) {
            auto itT = std::find(recent_.begin(), recent_.end(), t.titleId);
            if (itT != recent_.end()) return static_cast<size_t>(itT - recent_.begin());
        }
        return static_cast<size_t>(1000000000);
    };
    auto lookupPlaytime = [&](const ui::GameTile& t) -> uint64_t {
        if (playtime_.empty()) return 0;
        if (auto it = playtime_.find(t.productId); it != playtime_.end() && it->second > 0) return it->second;
        if (!t.titleId.empty()) {
            if (auto it = playtime_.find(t.titleId); it != playtime_.end() && it->second > 0) return it->second;
        }
        return 0;
    };

    std::stable_sort(entries.begin(), entries.end(), [&](const Entry& a, const Entry& b) {
        const size_t ra = rankRecent(a.tile);
        const size_t rb = rankRecent(b.tile);
        if (ra != rb) return ra < rb;
        if (ra >= 1000000000 && rb >= 1000000000) {
            const uint64_t pa = lookupPlaytime(a.tile);
            const uint64_t pb = lookupPlaytime(b.tile);
            if (pa != pb) return pa > pb;
        }
        return sortKeyOf(*a.game) < sortKeyOf(*b.game);
    });

    std::vector<ui::GameTile> out;
    out.reserve(entries.size());
    for (auto& e : entries) out.push_back(std::move(e.tile));
    return out;
}

std::vector<ui::GameTile> GfnCatalog::purchasable() const {
    const bool stripCold = isPs4();
    std::vector<ui::GameTile> out;
    out.reserve(games_.size());
    for (const auto& g : games_) {
        if (!matchesStoreFilter(g, storeFilter_)) continue;
        ui::GameTile t = toGameTile(g, tierPolicy_, storeFilter_, stripCold);
        if (t.purchasable) {
            out.push_back(std::move(t));
        }
    }
    return out;
}

std::vector<ui::GameTile> GfnCatalog::searchPool() const {
    std::vector<ui::GameTile> out;
    out.reserve(games_.size());
    std::set<std::string> seen;
    for (const auto& g : games_) {
        if (!matchesStoreFilter(g, storeFilter_)) continue;
        if (!seen.insert(g.cmsId).second) continue;
        out.push_back(toGameTile(g, tierPolicy_, storeFilter_, /*stripColdDetails=*/true));
    }
    return out;
}

ui::GameTile GfnCatalog::tile(const std::string& productId, const std::string& titleId) const {
    if (const GfnGame* g = findGame(productId, titleId)) {
        return toGameTile(*g, tierPolicy_, storeFilter_);
    }
    ui::GameTile t;
    t.provider = provider::ProviderKind::GeForceNow;
    t.productId = productId.empty() ? std::string() : canonicalProductId(productId);
    t.providerGameId = stripProductIdPrefix(productId);
    t.titleId = titleId;
    t.playable = false;
    t.purchasable = false;
    t.sessionLimitSeconds = tierPolicy_.maxSessionSeconds;
    return t;
}

void GfnCatalog::recordRecent(const std::string& productIdOrTitleId) {
    if (productIdOrTitleId.empty()) return;
    std::string pid;
    if (const GfnGame* g = findGame(productIdOrTitleId, productIdOrTitleId)) {
        pid = canonicalProductId(g->cmsId);
    } else {
        pid = canonicalProductId(productIdOrTitleId);
    }
    if (pid.empty()) return;

    auto it = std::find(recent_.begin(), recent_.end(), pid);
    if (it != recent_.end()) recent_.erase(it);
    recent_.insert(recent_.begin(), std::move(pid));
    if (recent_.size() > kMaxRecentEntries) recent_.resize(kMaxRecentEntries);
    if (!cachePath_.empty()) {
        saveCache();
    }
}

namespace {

std::string stripTrademarkSymbols(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size();) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        // UTF-8 ® (C2 AE), © (C2 A9)
        if (c == 0xC2 && i + 1 < raw.size() &&
            (static_cast<unsigned char>(raw[i + 1]) == 0xAE || static_cast<unsigned char>(raw[i + 1]) == 0xA9)) {
            i += 2;
            continue;
        }
        // UTF-8 ™ (E2 84 A2)
        if (c == 0xE2 && i + 2 < raw.size() &&
            static_cast<unsigned char>(raw[i + 1]) == 0x84 &&
            static_cast<unsigned char>(raw[i + 2]) == 0xA2) {
            i += 3;
            continue;
        }
        out.push_back(static_cast<char>(c));
        ++i;
    }
    return out;
}

std::string normalizeTitleForMatch(std::string_view raw) {
    static const char kLatin1[] = "aaaaaaaceeeeiiiidnooooo ouuuuytsaaaaaaaceeeeiiiidnooooo ouuuuyty";
    const std::string clean = stripTrademarkSymbols(raw);
    std::string out;
    out.reserve(clean.size());
    bool lastSpace = true;
    for (size_t i = 0; i < clean.size();) {
        unsigned char c = static_cast<unsigned char>(clean[i]);
        uint32_t cp = ' ';
        size_t n = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < clean.size()) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(clean[i + 1]) & 0x3Fu);
            n = 2;
        } else if ((c & 0xF0) == 0xE0) {
            n = 3;
        } else if ((c & 0xF8) == 0xF0) {
            n = 4;
        }
        i += n;
        char ch = ' ';
        if (cp < 0x80 && std::isalnum(static_cast<int>(cp))) {
            ch = static_cast<char>(std::tolower(static_cast<int>(cp)));
        } else if (cp >= 0xC0 && cp <= 0xFF) {
            ch = kLatin1[cp - 0xC0];
        }
        if (ch == ' ') {
            if (!lastSpace) {
                out.push_back(' ');
                lastSpace = true;
            }
        } else {
            out.push_back(ch);
            lastSpace = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool containsWord(const std::string& hay, std::string_view word) {
    if (word.empty() || hay.size() < word.size()) return false;
    size_t pos = 0;
    while ((pos = hay.find(word, pos)) != std::string::npos) {
        const bool leftOk = (pos == 0 || hay[pos - 1] == ' ');
        const bool rightOk = (pos + word.size() == hay.size() || hay[pos + word.size()] == ' ');
        if (leftOk && rightOk) return true;
        pos += word.size();
    }
    return false;
}

int scoreTitleMatch(const std::string& queryNorm, const std::string& candNorm) {
    if (queryNorm.empty() || candNorm.empty()) return 0;
    if (queryNorm == candNorm) return 100;

    static constexpr const char* kAddonWords[] = {
        "soundtrack", "ost", "artbook", "dlc", "season pass", "upgrade",
        "expansion", "pack", "demo", "redkit", "modkit", "beta", "pts", "test server"
    };
    for (const char* w : kAddonWords) {
        if (containsWord(candNorm, w) && !containsWord(queryNorm, w)) return 0;
    }

    // Allow exact prefix match when store appends edition suffix (e.g. "Game: Definitive Edition")
    if (candNorm.size() > queryNorm.size() &&
        candNorm.compare(0, queryNorm.size(), queryNorm) == 0 &&
        candNorm[queryNorm.size()] == ' ') {
        return 80;
    }
    if (queryNorm.size() > candNorm.size() &&
        queryNorm.compare(0, candNorm.size(), candNorm) == 0 &&
        queryNorm[candNorm.size()] == ' ') {
        return 75;
    }
    return 0;
}

std::string gogCurrencyForMarket(const std::string& cc) {
    if (cc == "BR") return "BRL";
    if (cc == "GB" || cc == "UK") return "GBP";
    if (cc == "CA") return "CAD";
    if (cc == "PL") return "PLN";
    if (cc == "JP") return "JPY";
    if (cc == "KR") return "KRW";
    if (cc == "AU") return "AUD";
    if (cc == "DE" || cc == "FR" || cc == "ES" || cc == "IT" || cc == "PT" || cc == "NL" || cc == "BE") return "EUR";
    return "USD";
}

}  // namespace

std::string buildGfnStorePurchaseUrl(const std::string& title, const std::string& storePlatform,
                                     const std::string& storeCountry) {
    const std::string cleanTitle = stripTrademarkSymbols(title);
    const std::string q = net::urlEncode(cleanTitle);
    const std::string tok = canonicalStoreToken(storePlatform);
    if (tok == "steam") return "https://store.steampowered.com/search/?term=" + q;
    if (tok == "epic") return "https://store.epicgames.com/browse?q=" + q;
    if (tok == "gog") return "https://www.gog.com/en/games?query=" + q;
    if (tok == "ubisoft") return "https://store.ubisoft.com/search?q=" + q;
    if (tok == "ea") return "https://www.ea.com/games/library?search=" + q;
    if (tok == "battlenet") return "https://shop.battle.net/search?q=" + q;
    if (tok == "gaijin") return "https://store.gaijin.net/catalog.php?search=" + q;
    if (tok == "xbox") {
        std::string loc = "en-US";
        const std::string cc = toLowerAscii(storeCountry);
        if (cc == "br") loc = "pt-BR";
        else if (cc == "es" || cc == "mx") loc = "es-ES";
        else if (cc == "fr") loc = "fr-FR";
        else if (cc == "de") loc = "de-DE";
        else if (cc == "it") loc = "it-IT";
        else if (cc == "jp") loc = "ja-JP";
        else if (cc == "kr") loc = "ko-KR";
        return "https://www.xbox.com/" + loc + "/search?q=" + q;
    }
    return "https://store.steampowered.com/search/?term=" + q;
}

bool fetchGfnPrice(const std::string& title, const std::string& storePlatform,
                   const std::string& market, GfnPriceResult& out, bool& found, std::string& err,
                   const std::string& storeUrl) {
    out = GfnPriceResult{};
    found = false;
    err.clear();
    const std::string cleanTitle = stripTrademarkSymbols(title);
    const std::string queryNorm = normalizeTitleForMatch(cleanTitle);
    if (queryNorm.empty() && storeUrl.empty()) return true;

    std::string cc = toUpperAscii(market);
    if (cc.size() != 2) cc = "US";
    const std::string tok = canonicalStoreToken(storePlatform);

    auto trySteamAppId = [&]() -> bool {
        if (tok != "steam" && !tok.empty()) return true;
        const std::string marker = "store.steampowered.com/app/";
        const size_t pos = storeUrl.find(marker);
        if (pos == std::string::npos) return true;
        size_t i = pos + marker.size();
        std::string appId;
        while (i < storeUrl.size() && std::isdigit(static_cast<unsigned char>(storeUrl[i]))) {
            appId.push_back(storeUrl[i++]);
        }
        if (appId.empty()) return true;
        net::Request req;
        req.method = "GET";
        req.url = "https://store.steampowered.com/api/appdetails?appids=" + appId +
                  "&cc=" + cc + "&filters=price_overview";
        req.headers = {{"Accept", "application/json"}, {"User-Agent", "PSBox/2.0"}};
        req.timeoutMs = 6000;
        const net::Response resp = net::perform(req);
        if (!resp.ok()) return true;
        auto j = json::parse(resp.body);
        if (!j || !(*j)[appId]["success"].asBool(false)) return true;
        const auto& po = (*j)[appId]["data"]["price_overview"];
        if (!po.isObject()) return true;
        const double finalCents = po["final"].asNumber(0.0);
        const double initCents = po["initial"].asNumber(finalCents);
        const std::string cur = po["currency"].str();
        if (cur.empty() || finalCents <= 0.0) return true;
        out.list = finalCents / 100.0;
        out.msrp = std::max(initCents, finalCents) / 100.0;
        out.currency = cur;
        out.storeUrl = "https://store.steampowered.com/app/" + appId + "/";
        found = true;
        return true;
    };

    auto tryGog = [&]() -> bool {
        net::Request req;
        req.method = "GET";
        req.url = "https://catalog.gog.com/v1/catalog?query=like:" + net::urlEncode(cleanTitle) +
                  "&countryCode=" + cc + "&currencyCode=" + gogCurrencyForMarket(cc) + "&limit=5";
        req.headers = {{"Accept", "application/json"}, {"User-Agent", "PSBox/2.0"}};
        req.timeoutMs = 6000;
        const net::Response resp = net::perform(req);
        if (!resp.ok()) {
            err = "gog price: " + describeHttpError(resp);
            return false;
        }
        auto j = json::parse(resp.body);
        if (!j || !(*j)["products"].isArray()) return true;
        int bestScore = 0;
        for (const auto& prod : (*j)["products"].items()) {
            const int sc = scoreTitleMatch(queryNorm, normalizeTitleForMatch(prod["title"].str()));
            if (sc <= bestScore) continue;
            const auto& priceObj = prod["price"];
            if (!priceObj.isObject()) continue;
            const auto& fm = priceObj["finalMoney"];
            const auto& bm = priceObj["baseMoney"];
            std::string fStr = fm["amount"].str();
            std::string bStr = bm["amount"].str();
            std::string cur = fm["currency"].str(gogCurrencyForMarket(cc));
            if (fStr.empty()) continue;
            double list = std::strtod(fStr.c_str(), nullptr);
            double msrp = bStr.empty() ? list : std::strtod(bStr.c_str(), nullptr);
            if (list <= 0.005 && msrp <= 0.005) continue;
            bestScore = sc;
            out.list = list;
            out.msrp = std::max(msrp, list);
            out.currency = cur;
            std::string slug = prod["slug"].str();
            if (!slug.empty()) out.storeUrl = "https://www.gog.com/en/game/" + slug;
            found = true;
        }
        return true;
    };

    auto trySteam = [&]() -> bool {
        net::Request req;
        req.method = "GET";
        req.url = "https://store.steampowered.com/api/storesearch/?term=" + net::urlEncode(cleanTitle) +
                  "&l=english&cc=" + cc;
        req.headers = {{"Accept", "application/json"}, {"User-Agent", "PSBox/2.0"}};
        req.timeoutMs = 6000;
        const net::Response resp = net::perform(req);
        if (!resp.ok()) {
            err = "steam price: " + describeHttpError(resp);
            return false;
        }
        auto j = json::parse(resp.body);
        if (!j || !(*j)["items"].isArray()) return true;
        int bestScore = 0;
        for (const auto& item : (*j)["items"].items()) {
            const int sc = scoreTitleMatch(queryNorm, normalizeTitleForMatch(item["name"].str()));
            if (sc <= bestScore) continue;
            const auto& priceObj = item["price"];
            if (!priceObj.isObject()) continue;
            const double finalCents = priceObj["final"].asNumber(0.0);
            const double initCents = priceObj["initial"].asNumber(finalCents);
            const std::string cur = priceObj["currency"].str();
            if (cur.empty() || finalCents <= 0.0) continue;
            bestScore = sc;
            out.list = finalCents / 100.0;
            out.msrp = std::max(initCents, finalCents) / 100.0;
            out.currency = cur;
            const std::string appId = jsonIdString(item["id"]);
            if (!appId.empty() && (tok == "steam" || tok.empty())) {
                out.storeUrl = "https://store.steampowered.com/app/" + appId + "/";
            }
            found = true;
        }
        return true;
    };

    if (tok == "gog") {
        bool ok = tryGog();
        if (found) return true;
        if (!ok) return false;
    }
    trySteamAppId();
    if (found) return true;
    return trySteam();
}

}  // namespace xc::gfn
