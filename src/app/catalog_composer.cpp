// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "app/catalog_composer.h"

#include "ui/strings.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <set>
#include <utility>

namespace xc::app {

namespace {

std::string normalizeProviderFilter(std::string filter) {
    for (char& c : filter) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (filter.empty() || filter == "all") return "all";
    if (filter == "xcloud" || filter == "xbox") return "xcloud";
    if (filter == "gfn" || filter == "geforcenow" || filter == "geforce_now") return "gfn";
    return "all";
}

using TileIdentity = std::pair<uint8_t, std::string>;

TileIdentity tileIdentity(const ui::GameTile& t) {
    return {static_cast<uint8_t>(t.provider),
            !t.productId.empty() ? t.productId : t.titleId};
}

void appendDedupedTiles(std::vector<ui::GameTile>& dst, std::vector<ui::GameTile>&& src) {
    if (src.empty()) return;
    if (dst.empty()) {
        std::set<TileIdentity> seen;
        size_t write = 0;
        for (size_t i = 0; i < src.size(); ++i) {
            if (seen.insert(tileIdentity(src[i])).second) {
                if (write != i) src[write] = std::move(src[i]);
                ++write;
            }
        }
        src.resize(write);
        dst = std::move(src);
        return;
    }
    std::set<TileIdentity> seen;
    for (const auto& t : dst) {
        seen.insert(tileIdentity(t));
    }
    size_t uniqueCount = 0;
    for (const auto& t : src) {
        if (!seen.count(tileIdentity(t))) ++uniqueCount;
    }
    if (uniqueCount == 0) return;
    dst.reserve(dst.size() + uniqueCount);
    for (auto& t : src) {
        if (seen.insert(tileIdentity(t)).second) {
            dst.push_back(std::move(t));
        }
    }
}

void appendDedupedTiles(std::vector<ui::GameTile>& dst, const std::vector<ui::GameTile>& src) {
    if (src.empty()) return;
    std::set<TileIdentity> seen;
    for (const auto& t : dst) {
        seen.insert(tileIdentity(t));
    }
    size_t uniqueCount = 0;
    for (const auto& t : src) {
        if (!seen.count(tileIdentity(t))) ++uniqueCount;
    }
    if (uniqueCount == 0) return;
    dst.reserve(dst.size() + uniqueCount);
    for (const auto& t : src) {
        if (seen.insert(tileIdentity(t)).second) {
            dst.push_back(t);
        }
    }
}

bool isFavoritesRowTitle(const std::string& title) {
    return title == "Favorites" || title == "Favourites" || title == ui::tr(ui::Str::Favorites);
}

bool isRecentlyPlayedRowTitle(const std::string& title) {
    return title == "Recently Played" || title == "Jump back in" ||
           title == ui::tr(ui::Str::RecentlyPlayed) ||
           title == ui::tr(ui::Str::JumpBackIn);
}

bool isFreeThisWeekRowTitle(const std::string& title) {
    return title == "GeForce NOW • Free This Week" || title == ui::tr(ui::Str::GfnShelfFreeThisWeek);
}

void localizeGfnRowTitle(std::string& title) {
    if (title == "Favorites") {
        title = ui::tr(ui::Str::Favorites);
    } else if (title == "Recently Played") {
        title = ui::tr(ui::Str::RecentlyPlayed);
    } else if (title == "GeForce NOW • Free This Week") {
        title = ui::tr(ui::Str::GfnShelfFreeThisWeek);
    } else if (title == "GeForce NOW • Free to Play") {
        title = ui::tr(ui::Str::GfnShelfFreeToPlay);
    } else if (title == "GeForce NOW • Popular") {
        title = ui::tr(ui::Str::GfnShelfPopular);
    } else if (!title.empty()) {
        std::string loc = ui::localizeGenre(title);
        if (!loc.empty()) title = std::move(loc);
    }
}

std::vector<ui::GameRow> localizedGfnRows(const gfn::GfnCatalog& gfn) {
    std::vector<ui::GameRow> raw = gfn.rows();
    std::vector<ui::GameRow> out;
    out.reserve(raw.size());
    for (auto& r : raw) {
        localizeGfnRowTitle(r.title);
        auto it = std::find_if(out.begin(), out.end(), [&](const ui::GameRow& existing) {
            return existing.title == r.title;
        });
        if (it != out.end()) {
            appendDedupedTiles(it->tiles, std::move(r.tiles));
        } else {
            out.push_back(std::move(r));
        }
    }
    return out;
}

std::string foldTitleForCrossMatch(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool lastSpace = true;
    for (size_t i = 0; i < raw.size();) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == 0xC2 && i + 1 < raw.size() &&
            (static_cast<unsigned char>(raw[i + 1]) == 0xAE || static_cast<unsigned char>(raw[i + 1]) == 0xA9)) {
            i += 2;
            continue;
        }
        if (c == 0xE2 && i + 2 < raw.size() &&
            static_cast<unsigned char>(raw[i + 1]) == 0x84 &&
            static_cast<unsigned char>(raw[i + 2]) == 0xA2) {
            i += 3;
            continue;
        }
        ++i;
        if (c < 0x80 && std::isalnum(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
            lastSpace = false;
        } else if (!lastSpace) {
            out.push_back(' ');
            lastSpace = true;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool isXboxStoreName(const std::string& s) {
    std::string u;
    u.reserve(s.size());
    for (unsigned char ch : s) u.push_back(static_cast<char>(std::toupper(ch)));
    return u == "XBOX" || u == "MS_STORE" || u == "MICROSOFT" || u == "MICROSOFT_STORE" || u == "GAME_PASS";
}

bool gameHasXboxStoreVariant(const gfn::GfnGame& g) {
    if (isXboxStoreName(g.storePlatform)) return true;
    for (const auto& v : g.variants) {
        if (isXboxStoreName(v.appStore)) return true;
    }
    return false;
}

bool tileHasXboxStoreVariant(const ui::GameTile& t) {
    if (isXboxStoreName(t.storePlatform)) return true;
    for (const auto& v : t.storeVariants) {
        if (isXboxStoreName(v.store)) return true;
    }
    return false;
}

std::set<std::string> collectXboxOwnedTitles(const Library& xbox) {
    std::set<std::string> out;
    for (const auto& xt : xbox.owned()) {
        std::string norm = foldTitleForCrossMatch(xt.name);
        if (!norm.empty()) out.insert(std::move(norm));
    }
    return out;
}

void promoteXboxCrossOwnedTile(ui::GameTile& gt, const std::set<std::string>& xboxOwnedTitles) {
    if (xboxOwnedTitles.empty() || gt.provider != provider::ProviderKind::GeForceNow) return;
    if (!gt.purchasable || !tileHasXboxStoreVariant(gt)) return;
    if (xboxOwnedTitles.count(foldTitleForCrossMatch(gt.name)) == 0) return;
    gt.purchasable = false;
    for (auto& v : gt.storeVariants) {
        if (isXboxStoreName(v.store)) {
            v.owned = true;
            gt.titleId = v.appId;
            gt.storePlatform = v.store;
            break;
        }
    }
}

}  // namespace

CatalogComposer::CatalogComposer(const Library* xbox,
                                 const gfn::GfnCatalog* gfn,
                                 bool xboxConnected,
                                 bool gfnConnected,
                                 std::string providerFilter)
    : xbox_(xbox),
      gfn_(gfn),
      xboxConnected_(xboxConnected),
      gfnConnected_(gfnConnected),
      providerFilter_(normalizeProviderFilter(std::move(providerFilter))) {}

CatalogComposer CatalogComposer::restoreCached(Library& xbox, gfn::GfnCatalog& gfn,
                                                bool hasXboxAccount, bool hasGfnAccount) {
    const bool xboxLoaded = hasXboxAccount && xbox.loadCache(true);
    const bool gfnLoaded = hasGfnAccount && gfn.loadCache();
    return CatalogComposer(&xbox, &gfn, xboxLoaded, gfnLoaded);
}

void CatalogComposer::setSources(const Library* xbox,
                                 const gfn::GfnCatalog* gfn,
                                 bool xboxConnected,
                                 bool gfnConnected) {
    xbox_ = xbox;
    gfn_ = gfn;
    xboxConnected_ = xboxConnected;
    gfnConnected_ = gfnConnected;
}

void CatalogComposer::setProviderFilter(std::string filter) {
    providerFilter_ = normalizeProviderFilter(std::move(filter));
}

bool CatalogComposer::allowXbox() const {
    return providerFilter_ == "all" || providerFilter_ == "xcloud";
}

bool CatalogComposer::allowGfn() const {
    return providerFilter_ == "all" || providerFilter_ == "gfn";
}

bool CatalogComposer::hasXbox() const {
    return xbox_ != nullptr && xboxConnected_ && allowXbox();
}

bool CatalogComposer::hasGfn() const {
    return gfn_ != nullptr && gfnConnected_ && allowGfn();
}

std::vector<ui::GameRow> CatalogComposer::rows() const {
    const bool useXbox = hasXbox();
    const bool useGfn = hasGfn();
    if (!useXbox && !useGfn) return {};
    if (useXbox && !useGfn) return xbox_->rows();
    if (!useXbox && useGfn) return localizedGfnRows(*gfn_);

    std::vector<ui::GameRow> out = xbox_->rows();
    std::vector<ui::GameRow> gfnRows = localizedGfnRows(*gfn_);
    const std::set<std::string> xboxOwnedTitles = collectXboxOwnedTitles(*xbox_);
    if (!xboxOwnedTitles.empty()) {
        for (auto& gRow : gfnRows) {
            for (auto& gt : gRow.tiles) {
                promoteXboxCrossOwnedTile(gt, xboxOwnedTitles);
            }
        }
    }

    for (auto& gRow : gfnRows) {
        if (isFreeThisWeekRowTitle(gRow.title)) {
            out.push_back(std::move(gRow));
            continue;
        }
        if (isFavoritesRowTitle(gRow.title)) {
            auto it = std::find_if(out.begin(), out.end(), [](const ui::GameRow& r) {
                return isFavoritesRowTitle(r.title);
            });
            if (it != out.end()) {
                appendDedupedTiles(it->tiles, std::move(gRow.tiles));
            } else {
                out.insert(out.begin(), std::move(gRow));
            }
            continue;
        }
        if (isRecentlyPlayedRowTitle(gRow.title)) {
            // Keep GeForce NOW Recently Played strictly separate from Xbox "Jump back in".
            size_t insertPos = 0;
            while (insertPos < out.size() &&
                   (isFavoritesRowTitle(out[insertPos].title) ||
                    isRecentlyPlayedRowTitle(out[insertPos].title))) {
                ++insertPos;
            }
            out.insert(out.begin() + static_cast<std::ptrdiff_t>(insertPos), std::move(gRow));
            continue;
        }
        auto it = std::find_if(out.begin(), out.end(), [&](const ui::GameRow& r) {
            return r.title == gRow.title;
        });
        if (it != out.end()) {
            appendDedupedTiles(it->tiles, std::move(gRow.tiles));
        } else {
            out.push_back(std::move(gRow));
        }
    }
    return out;
}

std::vector<ui::GameTile> CatalogComposer::owned() const {
    const bool useXbox = hasXbox();
    const bool useGfn = hasGfn();
    if (!useXbox && !useGfn) return {};
    if (useXbox && !useGfn) return xbox_->owned();
    if (!useXbox && useGfn) return gfn_->owned();

    std::vector<ui::GameTile> out = xbox_->owned();
    const std::set<std::string> xboxOwnedTitles = collectXboxOwnedTitles(*xbox_);
    appendDedupedTiles(out, gfn_->owned());
    // Cross-promote Xbox-owned games that also have an Xbox storefront variant in GeForce NOW.
    // Scan GfnGame metadata directly before constructing GameTiles to avoid materializing 6,500+
    // temporary tiles on PS4 just to filter for the few dozen cross-owned matches.
    if (!xboxOwnedTitles.empty()) {
        const bool stripCold = gfn_->isPs4();
        std::vector<ui::GameTile> crossOwned;
        for (const auto& g : gfn_->games()) {
            if (!gfn::matchesStoreFilter(g, gfn_->storeFilter())) continue;
            if (!gameHasXboxStoreVariant(g)) continue;
            if (xboxOwnedTitles.count(foldTitleForCrossMatch(g.title)) == 0) continue;
            ui::GameTile gt = gfn::toGameTile(g, gfn_->tierPolicy(), gfn_->storeFilter(), stripCold);
            if (!gt.purchasable || !tileHasXboxStoreVariant(gt)) continue;
            gt.purchasable = false;
            for (auto& v : gt.storeVariants) {
                std::string u;
                for (unsigned char ch : v.store) u.push_back(static_cast<char>(std::toupper(ch)));
                if (u == "XBOX" || u == "MS_STORE" || u == "MICROSOFT" || u == "MICROSOFT_STORE") {
                    v.owned = true;
                    gt.titleId = v.appId;
                    gt.storePlatform = v.store;
                }
            }
            crossOwned.push_back(std::move(gt));
        }
        appendDedupedTiles(out, std::move(crossOwned));
    }
    return out;
}

std::vector<ui::GameTile> CatalogComposer::purchasable() const {
    const bool useXbox = hasXbox();
    const bool useGfn = hasGfn();
    if (!useXbox && !useGfn) return {};
    if (useXbox && !useGfn) return xbox_->purchasable();
    if (!useXbox && useGfn) return gfn_->purchasable();

    std::vector<ui::GameTile> out = xbox_->purchasable();
    const std::set<std::string> xboxOwnedTitles = collectXboxOwnedTitles(*xbox_);
    std::vector<ui::GameTile> gfnPurch = gfn_->purchasable();
    if (!xboxOwnedTitles.empty()) {
        std::erase_if(gfnPurch, [&](const ui::GameTile& gt) {
            return tileHasXboxStoreVariant(gt) &&
                   xboxOwnedTitles.count(foldTitleForCrossMatch(gt.name)) > 0;
        });
    }
    appendDedupedTiles(out, std::move(gfnPurch));
    return out;
}

std::vector<ui::GameTile> CatalogComposer::gamePassSearchPool() const {
    const bool useXbox = hasXbox();
    const bool useGfn = hasGfn();
    if (!useXbox && !useGfn) return {};
    if (useXbox && !useGfn) return xbox_->gamePassSearchPool();
    if (!useXbox && useGfn) return gfn_->searchPool();

    std::vector<ui::GameTile> out = xbox_->gamePassSearchPool();
    std::vector<ui::GameTile> gfnPool = gfn_->searchPool();
    const std::set<std::string> xboxOwnedTitles = collectXboxOwnedTitles(*xbox_);
    if (!xboxOwnedTitles.empty()) {
        for (auto& gt : gfnPool) promoteXboxCrossOwnedTile(gt, xboxOwnedTitles);
    }
    appendDedupedTiles(out, std::move(gfnPool));
    return out;
}

std::vector<ui::GameTile> CatalogComposer::librarySearchPool(bool includeGfn) const {
    const bool useXbox = hasXbox();
    const bool useGfn = includeGfn && hasGfn();
    if (!useXbox && !useGfn) return {};
    if (useXbox && !useGfn) return xbox_->librarySearchPool();
    if (!useXbox && useGfn) return gfn_->searchPool();

    std::vector<ui::GameTile> out = xbox_->librarySearchPool();
    std::vector<ui::GameTile> gfnPool = gfn_->searchPool();
    const std::set<std::string> xboxOwnedTitles = collectXboxOwnedTitles(*xbox_);
    if (!xboxOwnedTitles.empty()) {
        for (auto& gt : gfnPool) promoteXboxCrossOwnedTile(gt, xboxOwnedTitles);
    }
    appendDedupedTiles(out, std::move(gfnPool));
    return out;
}

ui::GameTile CatalogComposer::tile(const std::string& productId, const std::string& titleId) const {
    const bool useXbox = hasXbox();
    const bool useGfn = hasGfn();

    if (gfn::isGfnProductId(productId)) {
        if (useGfn) {
            ui::GameTile gt = gfn_->tile(productId, titleId);
            if (useXbox) promoteXboxCrossOwnedTile(gt, collectXboxOwnedTitles(*xbox_));
            return gt;
        }
        ui::GameTile t;
        t.provider = provider::ProviderKind::GeForceNow;
        t.productId = productId;
        t.providerGameId = gfn::stripProductIdPrefix(productId);
        t.titleId = titleId;
        t.playable = false;
        t.purchasable = false;
        return t;
    }

    if (useXbox && !useGfn) {
        return xbox_->tile(productId, titleId);
    }
    if (!useXbox && useGfn) {
        return gfn_->tile(productId, titleId);
    }
    if (useXbox && useGfn) {
        if (productId.empty() && !titleId.empty() && gfn_->findGame({}, titleId) != nullptr) {
            ui::GameTile xt = xbox_->tile(productId, titleId);
            if (xt.name.empty() || xt.name == titleId) {
                ui::GameTile gt = gfn_->tile(productId, titleId);
                promoteXboxCrossOwnedTile(gt, collectXboxOwnedTitles(*xbox_));
                return gt;
            }
            return xt;
        }
        ui::GameTile xt = xbox_->tile(productId, titleId);
        if (xt.name.empty() && gfn_->findGame(productId, titleId) != nullptr) {
            ui::GameTile gt = gfn_->tile(productId, titleId);
            promoteXboxCrossOwnedTile(gt, collectXboxOwnedTitles(*xbox_));
            return gt;
        }
        return xt;
    }

    ui::GameTile t;
    t.productId = productId;
    t.titleId = titleId;
    t.playable = false;
    t.purchasable = false;
    return t;
}

ui::GameTile CatalogComposer::gfnAutoplayTile(const std::string& target) const {
    // Explicit GFN tests must never fall through to an Xbox title with the same name.
    auto matches = [&](const std::string& value) {
        return value.size() == target.size() &&
               std::equal(value.begin(), value.end(), target.begin(), [](unsigned char a, unsigned char b) {
                   return std::tolower(a) == std::tolower(b);
               });
    };
    if (hasGfn() && !target.empty()) {
        for (const auto& t : gfn_->searchPool()) {
            if (matches(t.productId) || matches(t.titleId) || matches(t.providerGameId) || matches(t.name))
                return t;
        }
    }
    ui::GameTile unavailable;
    unavailable.provider = provider::ProviderKind::GeForceNow;
    unavailable.playable = false;
    return unavailable;
}

bool CatalogComposer::ownedKnown() const {
    const bool useXbox = hasXbox();
    const bool useGfn = hasGfn();
    if (useXbox && useGfn) return xbox_->ownedKnown() || gfn_->loaded();
    if (useXbox) return xbox_->ownedKnown();
    if (useGfn) return gfn_->loaded();
    return false;
}

bool CatalogComposer::gamePassMember() const {
    return hasXbox() ? xbox_->gamePassMember() : false;
}

bool CatalogComposer::incomplete() const {
    return hasXbox() ? xbox_->incomplete() : false;
}

}  // namespace xc::app
