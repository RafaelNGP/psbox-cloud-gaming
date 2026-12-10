// SPDX-License-Identifier: GPL-3.0-or-later
#include "loft/minigames/tcg/tcg_replay.h"
#include "util/json.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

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
    std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    for (unsigned i = 0; i < count; ++i) {
        std::string line;
        if (!std::getline(std::cin, line)) return 1;
        std::istringstream ls(line);
        int move = 0, first = 0, second = 0, third = -2;
        if (!(ls >> move >> first >> second)) return 1;
        if (ls >> third) {
            if (third < -3 || third > 1023) return 1;
        } else {
            third = -2;
        }
        std::string trailing;
        if (ls >> trailing) return 1;
        if (move < 0 || move > static_cast<int>(DuelMove::Concede) ||
            first < -1 || first > 30 || second < -1 || second > 30 ||
            !executeDuelMove(engine, static_cast<DuelMove>(move), first, second, third)) return 1;
    }
    std::string extra;
    if (std::cin >> extra || !engine.isGameOver()) return 1;
    std::cout << (engine.winner() == 0 ? catalog.balance().winGoldFor(aiTier) : 0) << '\n';
    return 0;
}

namespace {

std::string formatPvpVariantKey(const xc::loft::tcg::TcgCardInstance& inst) {
    if (inst.fullArt) return inst.cardId + "@fullart";
    if (inst.foil) return inst.cardId + "@foil";
    return inst.cardId;
}

bool readValidatedPvpDeck(const xc::loft::tcg::TcgCatalog& catalog, xc::loft::tcg::TcgDeck& outDeck) {
    using namespace xc::loft::tcg;
    outDeck = TcgDeck{};
    TcgProfile available;
    for (int i = 0; i < catalog.balance().maxDeckSize; ++i) {
        std::string key;
        if (!(std::cin >> key)) return false;
        const size_t separator = key.find('@');
        const std::string id = key.substr(0, separator);
        const std::string variant = separator == std::string::npos ? "" : key.substr(separator + 1);
        if (!catalog.findCard(id) || (variant != "" && variant != "foil" && variant != "fullart")) return false;
        const TcgCardVariantKey card{id, variant == "foil", variant == "fullart"};
        outDeck.cards.push_back(card);
        catalog.addCardToCollection(available, card, 1);
    }
    std::string reason;
    return catalog.validateDeck(outDeck, available, reason);
}

} // namespace

int replayTcgPvp(uint32_t seed, unsigned count) {
    using namespace xc::loft::tcg;
    if (count > 4096) return 1;
    int p0MuteTraps = 0;
    int p1MuteTraps = 0;
    if (!(std::cin >> p0MuteTraps >> p1MuteTraps)) return 1;

    TcgCatalog catalog;
    if (!catalog.loadFromJsonStrings(kReplayBalance, kReplayCards)) return 1;

    TcgDeck p0Deck, p1Deck;
    if (!readValidatedPvpDeck(catalog, p0Deck) || !readValidatedPvpDeck(catalog, p1Deck)) return 1;

    TcgEngine engine;
    if (!engine.startPvpDuel(catalog, p0Deck, p1Deck, "P0", "P1", seed)) return 1;

    auto p0InitHand = xc::json::Value::array();
    for (const auto& inst : engine.player(0).hand) p0InitHand.push(formatPvpVariantKey(inst));
    auto p1InitHand = xc::json::Value::array();
    for (const auto& inst : engine.player(1).hand) p1InitHand.push(formatPvpVariantKey(inst));
    const int p0InitDeckCount = static_cast<int>(engine.player(0).deck.size());
    const int p1InitDeckCount = static_cast<int>(engine.player(1).deck.size());

    std::string lastCardKey;
    int lastOpensTrap = 0;
    uint64_t lastSpentFreeMask = 0;
    auto lastDraws = xc::json::Value::array();

    for (unsigned i = 0; i < count; ++i) {
        std::string kind;
        int actor = 0, a = -1, b = -1, c = -1, opensTrapHist = -1;
        if (!(std::cin >> kind >> actor >> a >> b >> c >> opensTrapHist)) return 1;
        if (actor < 0 || actor > 1 || a < -1 || a > 64 || b < -1 || b > 64 || c < -3 || c > 1023) return 1;

        const bool isLast = (i + 1 == count);
        std::vector<TcgCardInstance> deckBefore[2];
        if (isLast) {
            engine.consumeVisualEvents();
            deckBefore[0] = engine.player(0).deck;
            deckBefore[1] = engine.player(1).deck;
            if ((kind == "energy_free" || kind == "energy_attach" || kind == "summon" ||
                 kind == "equip" || kind == "field" || kind == "trap_set" || kind == "spell") &&
                a >= 0 && a < static_cast<int>(engine.player(actor).hand.size())) {
                lastCardKey = formatPvpVariantKey(engine.player(actor).hand[static_cast<size_t>(a)]);
            } else if (kind == "trap_resp" && a != 0 && engine.hasPendingTrapPrompt()) {
                const auto& tp = engine.pendingTrapPrompt();
                int slot = b;
                if (slot < 0 || std::find(tp.eligibleTrapSlots.begin(), tp.eligibleTrapSlots.end(), slot) == tp.eligibleTrapSlots.end()) {
                    if (!tp.eligibleTrapSlots.empty()) slot = tp.eligibleTrapSlots.front();
                }
                if (slot >= 0 && slot < 3 && engine.player(actor).traps[static_cast<size_t>(slot)].has_value()) {
                    lastCardKey = formatPvpVariantKey(*engine.player(actor).traps[static_cast<size_t>(slot)]);
                }
            }
        }

        TcgNetAction act;
        act.kind = kind;
        act.actor = actor;
        act.a = a;
        act.b = b;
        act.c = c;
        if (opensTrapHist == 0 || opensTrapHist == 1) {
            act.opensTrapOverride = opensTrapHist;
        } else {
            const int defSeat = 1 - actor;
            if ((defSeat == 0 ? p0MuteTraps : p1MuteTraps) != 0) {
                act.opensTrapOverride = 0;
            }
        }

        if (!engine.applyNetAction(act)) return 1;

        if (isLast) {
            lastOpensTrap = engine.hasPendingTrapPrompt() ? 1 : 0;
            const auto& frees = engine.player(actor).freeEnergies;
            for (size_t fi = 0; fi < frees.size() && fi < 64; ++fi) {
                if (frees[fi].spent) lastSpentFreeMask |= (1ULL << fi);
            }
            const auto evs = engine.consumeVisualEvents();
            int drawnToHand[2] = {0, 0};
            for (const auto& ev : evs) {
                if (ev.kind == TcgVisualEventKind::DrawCard && (ev.playerIdx == 0 || ev.playerIdx == 1)) {
                    ++drawnToHand[ev.playerIdx];
                }
            }
            for (int p = 0; p < 2; ++p) {
                const size_t beforeSz = deckBefore[p].size();
                const size_t afterSz = engine.player(p).deck.size();
                if (beforeSz > afterSz) {
                    const size_t popped = beforeSz - afterSz;
                    for (size_t k = 0; k < popped; ++k) {
                        const auto& inst = deckBefore[p][beforeSz - 1 - k];
                        auto dObj = xc::json::Value::object();
                        dObj.set("p", p);
                        dObj.set("card", formatPvpVariantKey(inst));
                        dObj.set("milled", static_cast<int>(k) >= drawnToHand[p]);
                        lastDraws.push(std::move(dObj));
                    }
                }
            }
        }
    }

    std::string extra;
    if (std::cin >> extra) return 1;

    auto out = xc::json::Value::object();
    out.set("p0InitialHand", std::move(p0InitHand));
    out.set("p1InitialHand", std::move(p1InitHand));
    out.set("p0InitialDeckCount", p0InitDeckCount);
    out.set("p1InitialDeckCount", p1InitDeckCount);
    out.set("expectedActor", engine.expectedActor());
    out.set("activePlayer", engine.activePlayer());
    out.set("inTrapPrompt", engine.hasPendingTrapPrompt());
    out.set("stage", static_cast<int>(engine.stage()));
    out.set("turnsPlayed", engine.turnNumber());
    out.set("gameOver", engine.isGameOver());
    out.set("winnerSeat", engine.winner());
    out.set("lastCard", lastCardKey);
    out.set("lastOpensTrap", lastOpensTrap);
    out.set("lastSpentFreeMask", static_cast<int64_t>(lastSpentFreeMask));
    out.set("lastDraws", std::move(lastDraws));
    std::cout << out.dump() << '\n';
    return 0;
}
