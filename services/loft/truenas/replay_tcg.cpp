// SPDX-License-Identifier: GPL-3.0-or-later
#include "loft/minigames/tcg/tcg_replay.h"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>

#include "replay_tcg_assets.h"

namespace xc::loft::tcg {
const char* tcgText(const char* text) { return text; }
}

int replayTcg(uint32_t seed, unsigned count, bool hasOpponent) {
    using namespace xc::loft::tcg;
    int tier = 0;
    int opponent = -1;
    auto catalog = TcgCatalog{};
    if (count == 0 || count > 4096 || !(std::cin >> tier) || tier < 0 || tier >= kAiTierCount) return 1;
    const auto aiTier = static_cast<TcgAiTier>(tier);
    const int seededOpponent = TcgCatalog::pickAiOpponentForTier(aiTier, seed);
    if (hasOpponent) {
        if (!(std::cin >> opponent) || opponent != seededOpponent) return 1;
    } else if (tier >= 3) {
        return 1;
    }
    if (!catalog.loadFromJsonStrings(kReplayBalance, kReplayCards)) return 1;
    TcgDeck deck;
    TcgProfile available;
    for (int i = 0; i < catalog.balance().maxDeckSize; ++i) {
        std::string key;
        if (!(std::cin >> key)) return 1;
        const size_t separator = key.find('@');
        const std::string id = key.substr(0, separator);
        const std::string variant = separator == std::string::npos ? "" : key.substr(separator + 1);
        if (!catalog.findCard(id) || (variant != "" && variant != "foil" && variant != "fullart")) return 1;
        const TcgCardVariantKey card{id, variant == "foil", variant == "fullart"};
        deck.cards.push_back(card);
        catalog.addCardToCollection(available, card, 1);
    }

    std::string reason;
    if (!catalog.validateDeck(deck, available, reason)) return 1;
    TcgEngine engine;
    const TcgDeck aiDeck = hasOpponent
        ? catalog.buildAiOpponentDeck(opponent, seed)
        : catalog.buildAiDeck(aiTier, 0u);
    if (!engine.startDuel(catalog, deck, aiDeck, "Player", aiTier, seed)) return 1;
    engine.enableTurnStages();
    for (unsigned i = 0; i < count; ++i) {
        int move = 0, first = 0, second = 0;
        if (!(std::cin >> move >> first >> second) || move < 0 || move > static_cast<int>(DuelMove::Concede) ||
            first < -1 || first > 30 || second < -1 || second > 30 ||
            !executeDuelMove(engine, static_cast<DuelMove>(move), first, second)) return 1;
    }
    std::string extra;
    if (std::cin >> extra || !engine.isGameOver()) return 1;
    std::cout << (engine.winner() == 0 ? catalog.balance().winGoldFor(aiTier) : 0) << '\n';
    return 0;
}
