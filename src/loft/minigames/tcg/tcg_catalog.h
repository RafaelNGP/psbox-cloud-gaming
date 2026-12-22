// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "loft/minigames/tcg/tcg_types.h"

namespace xc::loft::tcg {

class TcgCatalog {
public:
    TcgCatalog() = default;

    // Loads balance & set01 cards from resolved asset/data directories (user-editable JSON).
    // Returns true if cards were loaded cleanly from JSON (falls back to embedded minimal defaults only on failure).
    bool loadDefault();
    bool loadFromPaths(const std::string& balanceJsonPath, const std::string& cardsJsonPath);
    bool loadFromJsonStrings(const std::string& balanceJson, const std::string& cardsJson);

    bool isLoaded() const { return !cards_.empty(); }
    const std::string& assetBaseDir() const { return assetBaseDir_; }

    const TcgBalanceConfig& balance() const { return balance_; }
    const std::vector<TcgCardDef>& cards() const { return cards_; }
    const TcgCardDef* findCard(const std::string& id) const;

    // Collection & economy helpers
    int sellValueGold(const std::string& cardId, bool foil, bool fullArt) const;
    int ownedCount(const TcgProfile& profile, const TcgCardVariantKey& key) const;
    int ownedTotalForCardId(const TcgProfile& profile, const std::string& cardId) const;
    int maxCopiesUsedInDecks(const TcgProfile& profile, const TcgCardVariantKey& key) const;
    int copiesUsedInActiveDeck(const TcgProfile& profile, const TcgCardVariantKey& key) const;
    bool canSellVariant(const TcgProfile& profile, const TcgCardVariantKey& key, int& outAvailableToSell) const;

    void addCardToCollection(TcgProfile& profile, const TcgCardVariantKey& key, int delta = 1) const;
    bool sellOneFromCollection(TcgProfile& profile, const TcgCardVariantKey& key, int& outGoldEarned) const;

    // Starter Deck grant (idempotent: granted once on first entry!)
    bool ensureStarterDeckGranted(TcgProfile& profile) const;

    // Deck validation & helpers
    bool validateDeck(const TcgDeck& deck, const TcgProfile& profile, std::string& outReason) const;
    bool canAddToDeck(const TcgDeck& deck, const TcgProfile& profile, const TcgCardVariantKey& key, std::string* outReason = nullptr) const;
    void autoCompleteDeck(TcgDeck& deck, const TcgProfile& profile, uint8_t allowedElemMask = 0) const;

    // Pure-luck Booster Pack opener (50 Gold: 1 guaranteed Basic Energy + 4 pure-luck independent RNG slots!)
    TcgRarity rollRarityPureLuck(uint32_t& rngState) const;
    std::vector<TcgBoosterPull> openBoosterPack(TcgProfile& profile, uint32_t& rngState) const;

    // Deterministic Weekly Showcase (3 non-energy cards: 1 Common 35G, 1 Uncommon 90G, 1 Rare 250G; never Epic/Legendary/FullArt/Foil)
    static const char* weeklyThemeSourceTitle(const std::string& themeId,
                                              TcgElement* outElem = nullptr,
                                              bool* outAllElements = nullptr);
    TcgWeeklyShopState buildWeeklyShop(int64_t nowEpochSec, const TcgProfile* profile = nullptr) const;

    // AI Opponent gallery & dynamic thematic decks for Duelar vs IA
    static const std::array<TcgAiOpponentDef, kAiOpponentCount>& aiOpponents();
    static const TcgAiOpponentDef& aiOpponent(int opponentIdx);
    static int pickAiOpponentForTier(TcgAiTier tier, uint32_t seed);
    TcgDeck buildAiOpponentDeck(int opponentIdx, uint32_t seed) const;
    TcgDeck buildAiDeck(TcgAiTier tier, uint32_t seed = 0) const;

    // Resolve standard or full-art PNG path (checks user override dir then bundled assets dir)
    std::string resolveCardArtPath(const std::string& cardId, bool fullArt) const;
    // Resolve high-resolution battlefield background for a Field card (falls back to standard card art)
    std::string resolveFieldBgPath(const std::string& cardId) const;
    std::string resolveBoosterArtPath(const std::string& setCode = "S01") const;

    // Shared singleton catalog (reloaded automatically if needed)
    static const TcgCatalog& shared();
    static bool reloadShared();

private:
    void rebuildIndices();
    bool parseBalanceJson(const std::string& text);
    bool parseCardsJson(const std::string& text);
    static uint32_t nextRng(uint32_t& state);
    static double nextUnitDouble(uint32_t& state);

    std::string assetBaseDir_;
    TcgBalanceConfig balance_{};
    std::vector<TcgCardDef> cards_;
    std::unordered_map<std::string, size_t> idIndex_;
    std::vector<size_t> energyPool_;
    std::array<std::vector<size_t>, kRarityCount> nonEnergyRarityPools_;
};

// JSON serialization helpers for TcgProfile inside LoftMap
std::string tcgElementToString(TcgElement e);
TcgElement parseTcgElement(const std::string& s);
std::string tcgRarityToString(TcgRarity r);
TcgRarity parseTcgRarity(const std::string& s);

} // namespace xc::loft::tcg
