// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/tcg/tcg_text.h"
#include "loft/minigames/bot_names.h"
#include "loft/minigames/tcg/tcg_replay.h"

#include <algorithm>
#include <cmath>

namespace xc::loft::tcg {

uint32_t TcgEngine::nextRng() {
    if (rngState_ == 0u) rngState_ = 0x54434744u;
    uint32_t x = rngState_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rngState_ = x;
    return x;
}

void TcgEngine::shuffleDeck(std::vector<TcgCardInstance>& deck) {
    for (size_t i = deck.size(); i > 1; --i) {
        const size_t j = nextRng() % i;
        std::swap(deck[i - 1], deck[j]);
    }
}

void TcgEngine::pushLog(const std::string& msg, int actor, bool important) {
    log_.push_back(TcgDuelEvent{msg, actor, important});
    if (log_.size() > 40) {
        log_.erase(log_.begin());
    }
}

void TcgEngine::pushVisualEvent(const TcgVisualEvent& ev) {
    if (visualEvents_.size() >= 4096) {
        visualEvents_.erase(visualEvents_.begin());
    }
    visualEvents_.push_back(ev);
}

std::vector<TcgVisualEvent> TcgEngine::consumeVisualEvents() {
    std::vector<TcgVisualEvent> out;
    out.swap(visualEvents_);
    return out;
}

bool TcgEngine::startDuel(const TcgCatalog& catalog,
                          const TcgDeck& humanDeck,
                          const TcgDeck& aiDeck,
                          const std::string& humanName,
                          TcgAiTier aiTier,
                          uint32_t seed,
                          const std::string& aiNameOverride) {
    if (!catalog.isLoaded()) return false;
    catalog_ = &catalog;
    bal_ = catalog.balance();
    aiTier_ = aiTier;
    rngState_ = (seed != 0u) ? seed : 0x54434744u;
    nextInstanceId_ = 1;
    log_.clear();
    visualEvents_.clear();
    stats_ = TcgDuelStats{};
    trapPrompt_ = TcgPendingTrapPrompt{};
    hasPendingSpell_ = false;
    pvpMode_ = false;
    gameOver_ = false;
    winner_ = -1;
    mulliganUsed_ = {false, false};
    stagedTurns_ = false;
    stage_ = TurnStage::Main;
    activePlayer_ = 0;
    turnNumber_ = 1;

    auto initPlayer = [&](int idx, const TcgDeck& srcDeck, const std::string& pname) {
        TcgPlayerState& p = players_[static_cast<size_t>(idx)];
        p = TcgPlayerState{};
        p.name = pname.empty() ? tcgText("Jogador") : pname;
        p.hp = bal_.startingPlayerHp;
        p.maxHp = bal_.maxPlayerHp;
        p.deck.reserve(srcDeck.cards.size());
        for (const auto& ck : srcDeck.cards) {
            if (!catalog_->findCard(ck.cardId)) continue;
            p.deck.push_back(TcgCardInstance{nextInstanceId_++, ck.cardId, ck.foil, ck.fullArt});
        }
        shuffleDeck(p.deck);
        for (int i = 0; i < bal_.startingHandSize; ++i) {
            drawCard(idx, false);
        }
    };

    initPlayer(0, humanDeck, humanName);
    if (!aiNameOverride.empty()) {
        initPlayer(1, aiDeck, aiNameOverride);
    } else {
        const auto botNames = shuffledBotNames(seed);
        initPlayer(1, aiDeck, players_[0].name == botNames[0] ? botNames[1] : botNames[0]);
    }

    active_ = true;
    pushLog(tcgText("Duelo iniciado contra ") + players_[1].name + tcgText("! Sua vez (Turno 1)."), 0, true);
    TcgVisualEvent turnEv;
    turnEv.kind = TcgVisualEventKind::TurnStarted;
    turnEv.playerIdx = activePlayer_;
    turnEv.dstPlayerIdx = activePlayer_;
    turnEv.amount = turnNumber_;
    pushVisualEvent(turnEv);
    return true;
}

bool TcgEngine::startPvpDuel(const TcgCatalog& catalog,
                             const TcgDeck& p0Deck,
                             const TcgDeck& p1Deck,
                             const std::string& p0Name,
                             const std::string& p1Name,
                             uint32_t seed) {
    if (!catalog.isLoaded()) return false;
    catalog_ = &catalog;
    bal_ = catalog.balance();
    aiTier_ = TcgAiTier::Apprentice;
    rngState_ = (seed != 0u) ? seed : 0x54434744u;
    nextInstanceId_ = 1;
    log_.clear();
    visualEvents_.clear();
    stats_ = TcgDuelStats{};
    trapPrompt_ = TcgPendingTrapPrompt{};
    hasPendingSpell_ = false;
    pvpMode_ = true;
    gameOver_ = false;
    winner_ = -1;
    mulliganUsed_ = {false, false};
    stagedTurns_ = true;
    stage_ = TurnStage::Main;
    activePlayer_ = 0;
    turnNumber_ = 1;

    auto initPlayer = [&](int idx, const TcgDeck& srcDeck, const std::string& pname) {
        TcgPlayerState& p = players_[static_cast<size_t>(idx)];
        p = TcgPlayerState{};
        p.name = pname.empty() ? (std::string(tcgText("Duelista ")) + std::to_string(idx + 1)) : pname;
        p.hp = bal_.startingPlayerHp;
        p.maxHp = bal_.maxPlayerHp;
        p.deck.reserve(srcDeck.cards.size());
        for (const auto& ck : srcDeck.cards) {
            if (!catalog_->findCard(ck.cardId)) continue;
            p.deck.push_back(TcgCardInstance{nextInstanceId_++, ck.cardId, ck.foil, ck.fullArt});
        }
        shuffleDeck(p.deck);
        for (int i = 0; i < bal_.startingHandSize; ++i) {
            drawCard(idx, false);
        }
    };

    initPlayer(0, p0Deck, p0Name);
    initPlayer(1, p1Deck, p1Name);
    if (players_[0].deck.empty() && players_[0].hand.empty()) return false;
    if (players_[1].deck.empty() && players_[1].hand.empty()) return false;

    active_ = true;
    pushLog(tcgText("Duelo Online iniciado: ") + players_[0].name + " vs " + players_[1].name + "!", 0, true);
    TcgVisualEvent turnEv;
    turnEv.kind = TcgVisualEventKind::TurnStarted;
    turnEv.playerIdx = activePlayer_;
    turnEv.dstPlayerIdx = activePlayer_;
    turnEv.amount = turnNumber_;
    pushVisualEvent(turnEv);
    return true;
}

bool TcgEngine::startFogOfWarPvpDuel(const TcgCatalog& catalog,
                                     int localSeat,
                                     const std::vector<TcgCardVariantKey>& localInitialHand,
                                     int p0DeckCount,
                                     int p1DeckCount,
                                     int p0HandCount,
                                     int p1HandCount,
                                     const std::string& p0Name,
                                     const std::string& p1Name) {
    if (!catalog.isLoaded() || (localSeat != 0 && localSeat != 1)) return false;
    catalog_ = &catalog;
    bal_ = catalog.balance();
    aiTier_ = TcgAiTier::Apprentice;
    rngState_ = 0x54434744u;
    nextInstanceId_ = 1;
    log_.clear();
    visualEvents_.clear();
    stats_ = TcgDuelStats{};
    trapPrompt_ = TcgPendingTrapPrompt{};
    hasPendingSpell_ = false;
    pendingOpensTrapOverride_ = -1;
    pvpMode_ = true;
    gameOver_ = false;
    winner_ = -1;
    mulliganUsed_ = {false, false};
    stagedTurns_ = true;
    stage_ = TurnStage::Main;
    activePlayer_ = 0;
    turnNumber_ = 1;

    auto initFogPlayer = [&](int idx, int deckCnt, int handCnt, const std::string& pname) {
        TcgPlayerState& p = players_[static_cast<size_t>(idx)];
        p = TcgPlayerState{};
        p.name = pname.empty() ? (std::string(tcgText("Duelista ")) + std::to_string(idx + 1)) : pname;
        p.hp = bal_.startingPlayerHp;
        p.maxHp = bal_.maxPlayerHp;
        const int clampedDeck = std::clamp(deckCnt, 0, 60);
        p.deck.reserve(static_cast<size_t>(clampedDeck));
        for (int i = 0; i < clampedDeck; ++i) {
            p.deck.push_back(TcgCardInstance{nextInstanceId_++, kHiddenCardId, false, false});
        }
        if (idx == localSeat) {
            p.hand.reserve(localInitialHand.size());
            for (const auto& ck : localInitialHand) {
                p.hand.push_back(TcgCardInstance{nextInstanceId_++, ck.cardId, ck.foil, ck.fullArt});
                TcgVisualEvent ev;
                ev.kind = TcgVisualEventKind::DrawCard;
                ev.playerIdx = idx;
                ev.dstPlayerIdx = idx;
                ev.dstSlot = static_cast<int>(p.hand.size()) - 1;
                ev.cardId = ck.cardId;
                ev.foil = ck.foil;
                ev.fullArt = ck.fullArt;
                if (const TcgCardDef* def = catalog_->findCard(ck.cardId)) {
                    ev.cardKind = def->kind;
                    ev.element = def->element;
                }
                pushVisualEvent(ev);
            }
        } else {
            const int clampedHand = std::clamp(handCnt, 0, 20);
            p.hand.reserve(static_cast<size_t>(clampedHand));
            for (int i = 0; i < clampedHand; ++i) {
                p.hand.push_back(TcgCardInstance{nextInstanceId_++, kHiddenCardId, false, false});
                TcgVisualEvent ev;
                ev.kind = TcgVisualEventKind::DrawCard;
                ev.playerIdx = idx;
                ev.dstPlayerIdx = idx;
                ev.dstSlot = i;
                ev.cardId = kHiddenCardId;
                pushVisualEvent(ev);
            }
        }
    };

    initFogPlayer(0, p0DeckCount, p0HandCount, p0Name);
    initFogPlayer(1, p1DeckCount, p1HandCount, p1Name);
    if (players_[0].deck.empty() && players_[0].hand.empty()) return false;
    if (players_[1].deck.empty() && players_[1].hand.empty()) return false;

    active_ = true;
    pushLog(tcgText("Duelo Online iniciado: ") + players_[0].name + " vs " + players_[1].name + "!", 0, true);
    TcgVisualEvent turnEv;
    turnEv.kind = TcgVisualEventKind::TurnStarted;
    turnEv.playerIdx = activePlayer_;
    turnEv.dstPlayerIdx = activePlayer_;
    turnEv.amount = turnNumber_;
    pushVisualEvent(turnEv);
    return true;
}

bool TcgEngine::drawCard(int playerIdx, bool allowDeckOut) {
    TcgPlayerState& p = players_[static_cast<size_t>(playerIdx)];
    if (p.deck.empty()) {
        if (allowDeckOut && !gameOver_) {
            const int prevHp = p.hp;
            p.hp = 0;
            if (prevHp > 0) {
                TcgVisualEvent dmgEv;
                dmgEv.kind = TcgVisualEventKind::PlayerDamaged;
                dmgEv.playerIdx = 1 - playerIdx;
                dmgEv.dstPlayerIdx = playerIdx;
                dmgEv.dstSlot = -1;
                dmgEv.amount = prevHp;
                pushVisualEvent(dmgEv);
            }
            pushLog(p.name + tcgText(" ficou sem cartas no deck!"), playerIdx, true);
            checkGameOver();
        }
        return false;
    }
    if (static_cast<int>(p.hand.size()) >= bal_.maxHandSize) {
        // Hand full: discard drawn card to graveyard
        p.graveyard.push_back(p.deck.back());
        p.deck.pop_back();
        return false;
    }
    TcgCardInstance drawn = p.deck.back();
    p.hand.push_back(drawn);
    p.deck.pop_back();
    const TcgCardDef* def = catalog_ ? catalog_->findCard(drawn.cardId) : nullptr;
    TcgVisualEvent ev;
    ev.kind = TcgVisualEventKind::DrawCard;
    ev.playerIdx = playerIdx;
    ev.dstPlayerIdx = playerIdx;
    ev.dstSlot = static_cast<int>(p.hand.size()) - 1;
    ev.cardId = drawn.cardId;
    ev.foil = drawn.foil;
    ev.fullArt = drawn.fullArt;
    if (def) {
        ev.cardKind = def->kind;
        ev.element = def->element;
    }
    pushVisualEvent(ev);
    return true;
}

int TcgEngine::effectiveCost(int playerIdx, const TcgCardDef& def, int* outElemCost, int* outAnyCost) const {
    int ec = def.elementCost;
    int ac = def.anyCost;
    // Forja dos Anões: owner's Equipment costs 1 less
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    if (def.kind == TcgCardKind::Equipment && p.fieldCard.has_value()) {
        const TcgCardDef* fdef = catalog_->findCard(p.fieldCard->cardId);
        if (fdef && fdef->effectId == TcgEffectId::FieldFireForge) {
            int discount = std::max(0, fdef->effectParam2);
            while (discount > 0 && ac > 0) { --ac; --discount; }
            while (discount > 0 && ec > 0) { --ec; --discount; }
        }
    }
    if (outElemCost) *outElemCost = ec;
    if (outAnyCost)  *outAnyCost = ac;
    return ec + ac;
}

int TcgEngine::readyFreeEnergyCount(int playerIdx) const {
    int n = 0;
    for (const auto& fe : players_[static_cast<size_t>(playerIdx)].freeEnergies) {
        if (!fe.spent) ++n;
    }
    return n;
}

int TcgEngine::readyFreeEnergyOfElement(int playerIdx, TcgElement elem) const {
    int n = 0;
    for (const auto& fe : players_[static_cast<size_t>(playerIdx)].freeEnergies) {
        if (!fe.spent && fe.element == elem) ++n;
    }
    return n;
}

bool TcgEngine::canAffordCard(int playerIdx, const TcgCardDef& def) const {
    if (def.kind == TcgCardKind::Energy) return canPlayEnergyThisTurn(playerIdx);
    int ec = 0, ac = 0;
    const int total = effectiveCost(playerIdx, def, &ec, &ac);
    if (total <= 0) return true;
    return readyFreeEnergyOfElement(playerIdx, def.element) >= ec &&
           readyFreeEnergyCount(playerIdx) >= total;
}

void TcgEngine::advanceStage() {
    if (!stagedTurns_) return;
    if (stage_ == TurnStage::Main) {
        stage_ = hasReadyAttacker() ? TurnStage::Combat : TurnStage::Final;
    }
    else if (stage_ == TurnStage::Combat) stage_ = TurnStage::Final;
}

bool TcgEngine::canPlayEnergyThisTurn(int playerIdx) const {
    return (!stagedTurns_ || stage_ != TurnStage::Combat) && players_[static_cast<size_t>(playerIdx)].energyPlaysUsedThisTurn < bal_.energyPlaysPerTurn;
}

bool TcgEngine::payFreeEnergy(int playerIdx, const TcgCardDef& def) {
    int ec = 0, ac = 0;
    const int total = effectiveCost(playerIdx, def, &ec, &ac);
    if (total <= 0) return true;
    if (readyFreeEnergyOfElement(playerIdx, def.element) < ec || readyFreeEnergyCount(playerIdx) < total) {
        return false;
    }
    auto& frees = players_[static_cast<size_t>(playerIdx)].freeEnergies;
    // 1. Spend specific element energies first
    for (auto& fe : frees) {
        if (ec <= 0) break;
        if (!fe.spent && fe.element == def.element) {
            fe.spent = true;
            --ec;
        }
    }
    // 2. Spend any-cost from non-matching elements first to preserve primary element
    for (auto& fe : frees) {
        if (ac <= 0) break;
        if (!fe.spent && fe.element != def.element) {
            fe.spent = true;
            --ac;
        }
    }
    for (auto& fe : frees) {
        if (ac <= 0) break;
        if (!fe.spent) {
            fe.spent = true;
            --ac;
        }
    }
    return true;
}

void TcgEngine::conjureFreeEnergy(int playerIdx, TcgElement elem, int count) {
    if (count <= 0) return;
    static constexpr const char* kBasicEnergyIds[kElementCount] = {
        "s01_096", "s01_097", "s01_098", "s01_099", "s01_100"
    };
    const size_t eIdx = static_cast<size_t>(elem);
    const char* cid = kBasicEnergyIds[eIdx < kElementCount ? eIdx : 0u];
    auto& frees = players_[static_cast<size_t>(playerIdx)].freeEnergies;
    for (int i = 0; i < count; ++i) {
        frees.push_back(TcgFreeEnergy{TcgCardInstance{nextInstanceId_++, cid, false, false}, elem, false});
    }
    TcgVisualEvent ev;
    ev.kind = TcgVisualEventKind::AddFreeEnergy;
    ev.playerIdx = playerIdx;
    ev.dstPlayerIdx = playerIdx;
    ev.amount = count;
    ev.cardKind = TcgCardKind::Energy;
    ev.element = elem;
    ev.cardId = cid;
    pushVisualEvent(ev);
}

bool TcgEngine::takeFreeEnergyForAttach(int playerIdx, TcgElement preferredElem, TcgCardInstance& outInst, bool readyOnly) {
    auto& frees = players_[static_cast<size_t>(playerIdx)].freeEnergies;
    if (frees.empty()) return false;
    auto findMatch = [&](bool wantSpent, bool wantElem) -> int {
        for (size_t i = 0; i < frees.size(); ++i) {
            if (frees[i].spent != wantSpent) continue;
            if (wantElem && frees[i].element != preferredElem) continue;
            return static_cast<int>(i);
        }
        return -1;
    };
    int pick = -1;
    if (readyOnly) {
        pick = findMatch(false, true);
        if (pick < 0) pick = findMatch(false, false);
        if (pick < 0) return false;
    } else {
        // Prefer spent matching element -> any spent -> ready matching element -> any ready,
        // so attaching free energies preserves ready reserve energies for additional plays this turn.
        pick = findMatch(true, true);
        if (pick < 0) pick = findMatch(true, false);
        if (pick < 0) pick = findMatch(false, true);
        if (pick < 0) pick = 0;
    }
    outInst = std::move(frees[static_cast<size_t>(pick)].card);
    frees.erase(frees.begin() + pick);
    return true;
}

void TcgEngine::syncFieldHpBonuses(int playerIdx) {
    auto& p = players_[static_cast<size_t>(playerIdx)];
    int fieldBonus = 0;
    TcgElement bonusElem = TcgElement::Fire;
    bool hasBonus = false;
    if (p.fieldCard.has_value()) {
        if (const TcgCardDef* fdef = catalog_->findCard(p.fieldCard->cardId)) {
            if (fdef->effectId == TcgEffectId::FieldFrostCitadel ||
                fdef->effectId == TcgEffectId::FieldNatureGrove ||
                fdef->effectId == TcgEffectId::FieldLightCathedral) {
                fieldBonus = std::max(0, fdef->effectParam);
                bonusElem = fdef->element;
                hasBonus = (fieldBonus > 0);
            }
        }
    }
    for (auto& opt : p.creatures) {
        if (!opt.has_value()) continue;
        const TcgCardDef* cd = catalog_->findCard(opt->card.cardId);
        const int desiredField = (hasBonus && cd && cd->element == bonusElem) ? fieldBonus : 0;
        const int fieldDelta = desiredField - opt->fieldHpBonus;
        if (fieldDelta > 0) {
            opt->maxHp += fieldDelta;
            opt->currentHp += fieldDelta;
        } else if (fieldDelta < 0) {
            opt->maxHp = std::max(1, opt->maxHp + fieldDelta);
            opt->currentHp = std::min(opt->currentHp, opt->maxHp);
        }
        opt->fieldHpBonus = desiredField;

        // Every attached energy grants +100 maxHP / +100 currentHP (and +100 ATK in effectiveAtk)
        // Plus card-specific energy HP scaling:
        // - Valquíria Solar (s01_009): +200 extra HP per attached energy (total +300/+300 per energy)
        // - Sylvanus (DoubleElementEnergy): +200 extra HP per matching-element attached energy
        int desiredEnergyHp = static_cast<int>(opt->attachedEnergies.size()) * 100;
        if (cd) {
            if (cd->id == "s01_009") {
                desiredEnergyHp += static_cast<int>(opt->attachedEnergies.size()) * 200;
            } else if (cd->effectId == TcgEffectId::DoubleElementEnergy) {
                int matchCount = 0;
                for (const auto& en : opt->attachedEnergies) {
                    const TcgCardDef* endef = catalog_->findCard(en.cardId);
                    if (endef && endef->element == cd->element) ++matchCount;
                }
                desiredEnergyHp += matchCount * 200;
            }
        }
        const int energyDelta = desiredEnergyHp - opt->energyHpBonus;
        if (energyDelta > 0) {
            opt->maxHp += energyDelta;
            opt->currentHp += energyDelta;
        } else if (energyDelta < 0) {
            opt->maxHp = std::max(1, opt->maxHp + energyDelta);
            opt->currentHp = std::min(opt->currentHp, opt->maxHp);
        }
        opt->energyHpBonus = desiredEnergyHp;
    }
}

void TcgEngine::applyFreeze(int ownerIdx, int slot, int turns) {
    if (slot < 0 || slot >= 4) return;
    auto& p = players_[static_cast<size_t>(ownerIdx)];
    if (!p.creatures[static_cast<size_t>(slot)].has_value()) return;
    const int baseTurns = std::max(1, turns);
    // endTurn(activePlayer_) decrements frozenTurns at the end of the active player's current turn,
    // so freezing an active player's creature must add +1 to skip their NEXT full turn.
    const int needed = baseTurns + (ownerIdx == activePlayer_ ? 1 : 0);
    auto& cr = *p.creatures[static_cast<size_t>(slot)];
    cr.frozenTurns = std::max(cr.frozenTurns, needed);
}

int TcgEngine::effectiveAtk(int playerIdx, int slot) const {
    if (slot < 0 || slot >= 4) return 0;
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    if (!p.creatures[static_cast<size_t>(slot)].has_value()) return 0;
    const auto& cr = *p.creatures[static_cast<size_t>(slot)];
    const TcgCardDef* def = catalog_->findCard(cr.card.cardId);
    if (!def) return cr.baseAtk;

    int atk = cr.baseAtk + cr.permAtkBonus + cr.tempAtkBonus + static_cast<int>(cr.attachedEnergies.size()) * 100;

    // Equipment bonuses
    for (const auto& eq : cr.equipments) {
        if (const TcgCardDef* edef = catalog_->findCard(eq.cardId)) {
            atk += edef->atk;
        }
    }

    // Creature self-auras
    if (def->id == "s01_009") {
        // Valquíria Solar: +200 extra ATK per attached energy (total +300/+300 per energy)
        atk += static_cast<int>(cr.attachedEnergies.size()) * 200;
    } else if (def->id == "s01_031" && !cr.attachedEnergies.empty()) {
        // Cavaleiro Templário: +300 ATK while empowered with 1+ attached energy
        atk += 300;
    }
    if (def->effectId == TcgEffectId::AuraPerAllyAtk) {
        int allies = 0;
        for (int i = 0; i < 4; ++i) {
            if (i != slot && p.creatures[static_cast<size_t>(i)].has_value()) ++allies;
        }
        atk += allies * def->effectParam;
    } else if (def->effectId == TcgEffectId::AuraPerFreeEnergyAtk) {
        atk += static_cast<int>(p.freeEnergies.size()) * def->effectParam;
    } else if (def->effectId == TcgEffectId::DoubleElementEnergy) {
        int matchCount = 0;
        for (const auto& en : cr.attachedEnergies) {
            const TcgCardDef* endef = catalog_->findCard(en.cardId);
            if (endef && endef->element == def->element) ++matchCount;
        }
        atk += matchCount * def->effectParam;
    }

    // Active Field buffs
    if (p.fieldCard.has_value()) {
        if (const TcgCardDef* fdef = catalog_->findCard(p.fieldCard->cardId)) {
            if (fdef->effectId == TcgEffectId::FieldFireForge && def->element == TcgElement::Fire) {
                atk += fdef->effectParam;
            } else if (fdef->effectId == TcgEffectId::FieldNatureGrove && def->element == TcgElement::Nature) {
                atk += fdef->effectParam;
            } else if (fdef->effectId == TcgEffectId::FieldShadowCrypt && def->element == TcgElement::Shadow) {
                atk += fdef->effectParam;
            }
        }
    }

    return std::max(0, atk);
}

uint32_t TcgEngine::effectiveKeywords(int playerIdx, int slot) const {
    if (slot < 0 || slot >= 4) return 0;
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    if (!p.creatures[static_cast<size_t>(slot)].has_value()) return 0;
    const auto& cr = *p.creatures[static_cast<size_t>(slot)];
    const TcgCardDef* def = catalog_->findCard(cr.card.cardId);
    if (!def) return 0;

    uint32_t kw = def->keywords;
    if (def->id == "s01_009" && static_cast<int>(cr.attachedEnergies.size()) >= 2) {
        kw |= kKwPierce;
    }
    if (def->effectId == TcgEffectId::StealthIfAttached &&
        static_cast<int>(cr.attachedEnergies.size()) >= def->effectParam) {
        kw |= kKwStealth;
    }
    for (const auto& eq : cr.equipments) {
        if (const TcgCardDef* edef = catalog_->findCard(eq.cardId)) {
            kw |= edef->keywords;
            if (edef->effectId == TcgEffectId::EquipGrantPierce) kw |= kKwPierce;
            if (edef->effectId == TcgEffectId::EquipGrantStealth || edef->effectId == TcgEffectId::EquipVorpal) {
                kw |= kKwStealth;
            }
        }
    }
    return kw;
}

int TcgEngine::effectiveDamageReduction(int playerIdx, int slot) const {
    if (slot < 0 || slot >= 4) return 0;
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    if (!p.creatures[static_cast<size_t>(slot)].has_value()) return 0;
    const auto& cr = *p.creatures[static_cast<size_t>(slot)];
    const TcgCardDef* def = catalog_->findCard(cr.card.cardId);
    int red = 0;
    if (def && def->id == "s01_031" && !cr.attachedEnergies.empty()) {
        red += 200;
    }
    if (def && def->effectId == TcgEffectId::AuraDamageReduction &&
        static_cast<int>(cr.attachedEnergies.size()) >= std::max(1, def->effectParam2)) {
        red += def->effectParam;
    }
    for (const auto& eq : cr.equipments) {
        if (const TcgCardDef* edef = catalog_->findCard(eq.cardId)) {
            if (edef->effectId == TcgEffectId::EquipDamageReduction) {
                red += edef->effectParam;
            }
        }
    }
    return red;
}

int TcgEngine::findFirstEmptyCreatureSlot(int playerIdx) const {
    const auto& cs = players_[static_cast<size_t>(playerIdx)].creatures;
    for (int i = 0; i < bal_.maxCreatureSlots && i < 4; ++i) {
        if (!cs[static_cast<size_t>(i)].has_value()) return i;
    }
    return -1;
}

int TcgEngine::findFirstEmptyTrapSlot(int playerIdx) const {
    const auto& ts = players_[static_cast<size_t>(playerIdx)].traps;
    for (int i = 0; i < bal_.maxTrapSlots && i < 3; ++i) {
        if (!ts[static_cast<size_t>(i)].has_value()) return i;
    }
    return -1;
}

bool TcgEngine::hasAnyFriendlyCreature(int playerIdx) const {
    for (const auto& c : players_[static_cast<size_t>(playerIdx)].creatures) {
        if (c.has_value()) return true;
    }
    return false;
}

bool TcgEngine::hasAnyEnemyCreature(int playerIdx) const {
    return hasAnyFriendlyCreature(1 - playerIdx);
}

bool TcgEngine::hasAnyPossibleAction(int playerIdx) const {
    if (!active_ || gameOver_ || trapPrompt_.active || playerIdx < 0 || playerIdx >= 2 || activePlayer_ != playerIdx) {
        return false;
    }
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    for (int h = 0; h < static_cast<int>(p.hand.size()); ++h) {
        if (canPlayCardFromHand(playerIdx, h)) return true;
    }
    for (int s = 0; s < 4; ++s) {
        if (canCreatureAttack(playerIdx, s)) return true;
        if (canActivateCreatureAbility(playerIdx, s)) return true;
    }
    return false;
}

bool TcgEngine::hasTurnOneSummonableCreature(int playerIdx) const {
    if (!catalog_ || playerIdx < 0 || playerIdx >= 2) return false;
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    if (findFirstEmptyCreatureSlot(playerIdx) < 0) return false;
    const bool canAddEnergy = canPlayEnergyThisTurn(playerIdx);
    const int baseFree = readyFreeEnergyCount(playerIdx);
    for (const auto& inst : p.hand) {
        const TcgCardDef* def = catalog_->findCard(inst.cardId);
        if (!def || def->kind != TcgCardKind::Creature) continue;
        if (canAffordCard(playerIdx, *def)) return true;
        if (!canAddEnergy) continue;
        int el = 0, any = 0;
        effectiveCost(playerIdx, *def, &el, &any);
        if (baseFree + 1 < el + any) continue;
        const int baseElem = readyFreeEnergyOfElement(playerIdx, def->element);
        for (const auto& other : p.hand) {
            const TcgCardDef* edef = catalog_->findCard(other.cardId);
            if (!edef || edef->kind != TcgCardKind::Energy) continue;
            if (baseElem + (edef->element == def->element ? 1 : 0) >= el) {
                return true;
            }
        }
    }
    return false;
}

bool TcgEngine::canMulliganOpeningHand(int playerIdx) const {
    if (!active_ || gameOver_ || pvpMode_ || trapPrompt_.active) return false;
    if (playerIdx != 0 || activePlayer_ != 0 || turnNumber_ != 1) return false;
    if (mulliganUsed_[0]) return false;
    const auto& p = players_[0];
    if (p.creatureSummonsThisTurn > 0 || p.energyPlaysUsedThisTurn > 0) return false;
    if (!p.graveyard.empty() || !p.freeEnergies.empty() || hasAnyFriendlyCreature(0)) return false;
    for (const auto& tr : p.traps) {
        if (tr.has_value()) return false;
    }
    if (p.hand.empty() || p.deck.empty()) return false;
    return !hasTurnOneSummonableCreature(0);
}

bool TcgEngine::mulliganOpeningHand(int playerIdx) {
    if (!canMulliganOpeningHand(playerIdx)) return false;
    mulliganUsed_[static_cast<size_t>(playerIdx)] = true;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    const int handCount = static_cast<int>(p.hand.size());
    for (auto& c : p.hand) {
        p.deck.push_back(std::move(c));
    }
    p.hand.clear();
    shuffleDeck(p.deck);
    for (int i = 0; i < handCount; ++i) {
        drawCard(playerIdx, true);
    }
    pushLog(p.name + tcgText(" trocou a mão inicial."), playerIdx, true);
    return true;
}

bool TcgEngine::canEquipOnCreature(int playerIdx, int handIdx, int creatureSlot, std::string* outReason) const {
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    if (handIdx < 0 || handIdx >= static_cast<int>(p.hand.size())) return false;
    if (creatureSlot < 0 || creatureSlot >= 4 || !p.creatures[static_cast<size_t>(creatureSlot)].has_value()) {
        if (outReason) *outReason = tcgText("Selecione uma criatura aliada.");
        return false;
    }
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def || def->kind != TcgCardKind::Equipment) return false;
    const auto& cr = *p.creatures[static_cast<size_t>(creatureSlot)];
    if (static_cast<int>(cr.equipments.size()) >= bal_.maxEquipPerCreature) {
        if (outReason) *outReason = tcgText("Esta criatura já possui 2 Equipamentos.");
        return false;
    }
    if (def->equipSlot != TcgEquipSlot::None) {
        for (const auto& eq : cr.equipments) {
            const TcgCardDef* edef = catalog_->findCard(eq.cardId);
            if (edef && edef->equipSlot == def->equipSlot) {
                if (outReason) {
                    *outReason = (def->equipSlot == TcgEquipSlot::Weapon)
                                     ? tcgText("Esta criatura já empunha uma Arma.")
                                     : tcgText("Esta criatura já usa uma Armadura/Acessório.");
                }
                return false;
            }
        }
    }
    return canAffordCard(playerIdx, *def);
}

bool TcgEngine::canPlayCardFromHand(int playerIdx, int handIdx, std::string* outReason) const {
    if (stagedTurns_ && stage_ == TurnStage::Combat) {
        if (outReason) *outReason = tcgText("Não é possível baixar cartas durante o combate.");
        return false;
    }
    if (!active_ || gameOver_ || trapPrompt_.active || activePlayer_ != playerIdx) return false;
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    if (handIdx < 0 || handIdx >= static_cast<int>(p.hand.size())) return false;
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def) return false;

    if (def->kind == TcgCardKind::Energy) {
        if (!canPlayEnergyThisTurn(playerIdx)) {
            if (outReason) *outReason = tcgText("Limite de 1 Energia por turno atingido.");
            return false;
        }
        return true;
    }
    if (!canAffordCard(playerIdx, *def)) {
        if (outReason) *outReason = tcgText("Energia livre insuficiente (cheque elemento + custo).");
        return false;
    }
    switch (def->kind) {
        case TcgCardKind::Creature:
            if (p.creatureSummonsThisTurn >= 1) {
                if (outReason) *outReason = tcgText("Limite de 1 criatura invocada por turno atingido.");
                return false;
            }
            if (findFirstEmptyCreatureSlot(playerIdx) < 0) {
                if (outReason) *outReason = tcgText("Campo de criaturas cheio (4/4).");
                return false;
            }
            return true;
        case TcgCardKind::Trap:
            if (findFirstEmptyTrapSlot(playerIdx) < 0) {
                if (outReason) *outReason = tcgText("Espaços de armadilhas cheios (3/3).");
                return false;
            }
            return true;
        case TcgCardKind::Equipment: {
            for (int s = 0; s < 4; ++s) {
                if (canEquipOnCreature(playerIdx, handIdx, s)) return true;
            }
            if (outReason) *outReason = tcgText("Nenhuma criatura aliada disponível para equipar.");
            return false;
        }
        case TcgCardKind::Field:
            return true;
        case TcgCardKind::Spell: {
            switch (def->effectId) {
                case TcgEffectId::SpellDamageCreature:
                case TcgEffectId::SpellFreezeEnemy:
                case TcgEffectId::SpellDamageAllEnemies:
                    if (!hasAnyEnemyCreature(playerIdx)) {
                        if (outReason) *outReason = tcgText("Não há criaturas inimigas em campo.");
                        return false;
                    }
                    return true;
                case TcgEffectId::SpellDestroyWeakCreature: {
                    const auto& opp = players_[static_cast<size_t>(1 - playerIdx)];
                    for (const auto& c : opp.creatures) {
                        if (c.has_value() && c->currentHp <= def->effectParam) return true;
                    }
                    if (outReason) *outReason = tcgText("Nenhuma criatura inimiga com HP baixo o suficiente.");
                    return false;
                }
                case TcgEffectId::SpellHealCreature:
                case TcgEffectId::SpellBuffCreature:
                    if (!hasAnyFriendlyCreature(playerIdx)) {
                        if (outReason) *outReason = tcgText("Nenhuma criatura aliada em campo.");
                        return false;
                    }
                    return true;
                case TcgEffectId::SpellTransferEnergy: {
                    int friendlyCount = 0;
                    int energizedCount = 0;
                    for (const auto& c : p.creatures) {
                        if (c.has_value()) {
                            ++friendlyCount;
                            if (!c->attachedEnergies.empty()) ++energizedCount;
                        }
                    }
                    if (friendlyCount == 0) {
                        if (outReason) *outReason = tcgText("Precisa de uma criatura aliada para receber Energia.");
                        return false;
                    }
                    const bool hasSource = !p.freeEnergies.empty() || (friendlyCount >= 2 && energizedCount > 0);
                    if (!hasSource) {
                        if (outReason) *outReason = tcgText("Nenhuma Energia disponível no campo para mover.");
                        return false;
                    }
                    return true;
                }
                case TcgEffectId::SpellReviveCreature: {
                    if (findFirstEmptyCreatureSlot(playerIdx) < 0) {
                        if (outReason) *outReason = tcgText("Campo de criaturas cheio.");
                        return false;
                    }
                    for (const auto& g : p.graveyard) {
                        const TcgCardDef* gd = catalog_->findCard(g.cardId);
                        if (gd && gd->kind == TcgCardKind::Creature && gd->cost <= def->effectParam) return true;
                    }
                    if (outReason) *outReason = tcgText("Nenhuma criatura elegível no cemitério.");
                    return false;
                }
                default:
                    return true;
            }
        }
        case TcgCardKind::Energy:
            return true;
    }
    return false;
}

bool TcgEngine::canCreatureAttack(int playerIdx, int slot, std::string* outReason) const {
    if (stagedTurns_ && stage_ == TurnStage::Final) {
        if (outReason) *outReason = tcgText("O combate já terminou.");
        return false;
    }
    if (!active_ || gameOver_ || trapPrompt_.active || activePlayer_ != playerIdx) return false;
    if (slot < 0 || slot >= 4) return false;
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    if (!p.creatures[static_cast<size_t>(slot)].has_value()) return false;
    const auto& cr = *p.creatures[static_cast<size_t>(slot)];
    if (cr.summonedThisTurn) {
        const bool hasRush = (effectiveKeywords(playerIdx, slot) & kKwRush) != 0;
        if (!hasRush || !hasAnyEnemyCreature(playerIdx)) {
            if (outReason) {
                *outReason = hasRush
                    ? tcgText("Ímpeto só pode atacar criaturas inimigas no turno em que entra.")
                    : tcgText("Recém-invocada (aguarde o próximo turno).");
            }
            return false;
        }
    }
    if (cr.attackedThisTurn) {
        if (outReason) *outReason = tcgText("Já atacou neste turno.");
        return false;
    }
    if (cr.frozenTurns > 0) {
        if (outReason) *outReason = tcgText("Congelada neste turno.");
        return false;
    }
    return true;
}

bool TcgEngine::isOnEnterEffect(TcgEffectId effectId) {
    switch (effectId) {
        case TcgEffectId::OnEnterHealAndShield:
        case TcgEffectId::OnEnterHealPlayer:
        case TcgEffectId::OnEnterDraw:
        case TcgEffectId::OnEnterGainFreeEnergy:
        case TcgEffectId::OnEnterBuffAllies:
        case TcgEffectId::OnEnterAttachFreeEnergy:
        case TcgEffectId::OnEnterFreezeEnemy:
        case TcgEffectId::OnEnterFreezeAndDrawAbility:
        case TcgEffectId::OnEnterDamageEnemy:
        case TcgEffectId::OnEnterReviveBase:
            return true;
        default:
            return false;
    }
}

bool TcgEngine::canActivateEtbOnSummon(int playerIdx, int handIdx) const {
    if (!canPlayCardFromHand(playerIdx, handIdx)) return false;
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def || def->kind != TcgCardKind::Creature || !isOnEnterEffect(def->effectId)) return false;
    if (def->effectId == TcgEffectId::OnEnterAttachFreeEnergy) {
        return !p.freeEnergies.empty();
    }
    int elCost = 0, anyCost = 0;
    effectiveCost(playerIdx, *def, &elCost, &anyCost);
    return readyFreeEnergyCount(playerIdx) >= (elCost + anyCost + 1);
}

bool TcgEngine::hasReadyAttacker(int playerIdx) const {
    if (playerIdx < 0 || playerIdx >= 2) return false;
    for (int slot = 0; slot < 4; ++slot)
        if (canCreatureAttack(playerIdx, slot)) return true;
    return false;
}

bool TcgEngine::hasReadyAttacker() const {
    return hasReadyAttacker(activePlayer_);
}

bool TcgEngine::hasEnemyGuardCreature(int playerIdx) const {
    const int oppIdx = 1 - playerIdx;
    if (oppIdx < 0 || oppIdx >= 2) return false;
    const auto& opp = players_[static_cast<size_t>(oppIdx)];
    for (int s = 0; s < 4; ++s) {
        if (opp.creatures[static_cast<size_t>(s)].has_value() &&
            (effectiveKeywords(oppIdx, s) & kKwGuard) != 0) {
            return true;
        }
    }
    return false;
}

bool TcgEngine::canAttackDirect(int playerIdx, int attackerSlot) const {
    if (!canCreatureAttack(playerIdx, attackerSlot)) return false;
    const auto& cr = *players_[static_cast<size_t>(playerIdx)].creatures[static_cast<size_t>(attackerSlot)];
    if (cr.summonedThisTurn) return false;
    if (hasEnemyGuardCreature(playerIdx)) return false;
    if (!hasAnyEnemyCreature(playerIdx)) return true;
    return (effectiveKeywords(playerIdx, attackerSlot) & kKwStealth) != 0;
}

bool TcgEngine::canAttackTarget(int playerIdx, int attackerSlot, int defenderSlot) const {
    if (defenderSlot < 0) return canAttackDirect(playerIdx, attackerSlot);
    if (!canCreatureAttack(playerIdx, attackerSlot)) return false;
    const int oppIdx = 1 - playerIdx;
    const auto& opp = players_[static_cast<size_t>(oppIdx)];
    if (defenderSlot >= 4 || !opp.creatures[static_cast<size_t>(defenderSlot)].has_value()) return false;
    if (hasEnemyGuardCreature(playerIdx) && (effectiveKeywords(oppIdx, defenderSlot) & kKwGuard) == 0) {
        return false;
    }
    return true;
}

bool TcgEngine::canActivateCreatureAbility(int playerIdx, int slot) const {
    if (!active_ || gameOver_ || trapPrompt_.active || activePlayer_ != playerIdx) return false;
    if (slot < 0 || slot >= 4) return false;
    const auto& p = players_[static_cast<size_t>(playerIdx)];
    if (!p.creatures[static_cast<size_t>(slot)].has_value()) return false;
    const auto& cr = *p.creatures[static_cast<size_t>(slot)];
    if (cr.usedAbilityThisTurn || cr.frozenTurns > 0) return false;
    const TcgCardDef* def = catalog_->findCard(cr.card.cardId);
    if (!def) return false;
    if (def->effectId == TcgEffectId::ActivatedDrawForEnergy) {
        return readyFreeEnergyCount(playerIdx) >= std::max(1, def->effectParam);
    }
    if (def->effectId == TcgEffectId::OnEnterFreezeAndDrawAbility) {
        return readyFreeEnergyCount(playerIdx) >= std::max(1, def->effectParam2);
    }
    return false;
}

bool TcgEngine::playEnergyToFreeReserve(int playerIdx, int handIdx) {
    if (!active_ || gameOver_ || trapPrompt_.active || activePlayer_ != playerIdx) return false;
    if (!canPlayEnergyThisTurn(playerIdx)) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    if (handIdx < 0 || handIdx >= static_cast<int>(p.hand.size())) return false;
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def || def->kind != TcgCardKind::Energy) return false;

    TcgCardInstance inst = p.hand[static_cast<size_t>(handIdx)];
    p.hand.erase(p.hand.begin() + handIdx);
    p.freeEnergies.push_back(TcgFreeEnergy{inst, def->element, false});
    p.energyPlaysUsedThisTurn += 1;

    TcgVisualEvent ev;
    ev.kind = TcgVisualEventKind::AddFreeEnergy;
    ev.energyFromHand = true;
    ev.playerIdx = playerIdx;
    ev.srcSlot = handIdx;
    ev.dstPlayerIdx = playerIdx;
    ev.dstSlot = static_cast<int>(p.freeEnergies.size()) - 1;
    ev.amount = 1;
    ev.cardKind = def->kind;
    ev.element = def->element;
    ev.cardId = inst.cardId;
    ev.foil = inst.foil;
    ev.fullArt = inst.fullArt;
    pushVisualEvent(ev);

    pushLog(p.name + tcgText(" colocou ") + def->name + tcgText(" na Reserva Livre."), playerIdx);
    return true;
}

bool TcgEngine::playEnergyAttachToCreature(int playerIdx, int handIdx, int creatureSlot) {
    if (!active_ || gameOver_ || trapPrompt_.active || activePlayer_ != playerIdx) return false;
    if (!canPlayEnergyThisTurn(playerIdx)) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    if (handIdx < 0 || handIdx >= static_cast<int>(p.hand.size())) return false;
    if (creatureSlot < 0 || creatureSlot >= 4 || !p.creatures[static_cast<size_t>(creatureSlot)].has_value()) return false;
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def || def->kind != TcgCardKind::Energy) return false;

    TcgCardInstance inst = p.hand[static_cast<size_t>(handIdx)];
    p.hand.erase(p.hand.begin() + handIdx);
    auto& cr = *p.creatures[static_cast<size_t>(creatureSlot)];
    cr.attachedEnergies.push_back(inst);
    syncFieldHpBonuses(playerIdx);
    p.energyPlaysUsedThisTurn += 1;

    const TcgCardDef* cdef = catalog_->findCard(cr.card.cardId);
    if (cdef && cdef->effectId == TcgEffectId::OnAttachEnergyBuffAtk) {
        cr.permAtkBonus += cdef->effectParam;
    }

    TcgVisualEvent ev;
    ev.kind = TcgVisualEventKind::AttachEnergy;
    ev.energyFromHand = true;
    ev.playerIdx = playerIdx;
    ev.srcSlot = handIdx;
    ev.dstPlayerIdx = playerIdx;
    ev.dstSlot = creatureSlot;
    ev.amount = 1;
    ev.cardKind = def->kind;
    ev.element = def->element;
    ev.cardId = inst.cardId;
    ev.foil = inst.foil;
    ev.fullArt = inst.fullArt;
    pushVisualEvent(ev);

    pushLog(p.name + tcgText(" ligou ") + def->name + tcgText(" em ") + (cdef ? cdef->name : cr.card.cardId) + ".", playerIdx);
    return true;
}

void TcgEngine::applyEnterEffects(int playerIdx, int slot, int etbTarget) {
    auto& p = players_[static_cast<size_t>(playerIdx)];
    auto& opp = players_[static_cast<size_t>(1 - playerIdx)];
    if (slot < 0 || slot >= 4 || !p.creatures[static_cast<size_t>(slot)].has_value()) return;
    auto& cr = *p.creatures[static_cast<size_t>(slot)];
    const TcgCardDef* def = catalog_->findCard(cr.card.cardId);
    if (!def) return;

    // Opponent's Cidadela Glacial deals entry damage to newly summoned creature
    if (opp.fieldCard.has_value()) {
        if (const TcgCardDef* fdef = catalog_->findCard(opp.fieldCard->cardId)) {
            if (fdef->effectId == TcgEffectId::FieldFrostCitadel) {
                cr.currentHp -= fdef->effectParam2;
                TcgVisualEvent hitEv;
                hitEv.kind = TcgVisualEventKind::CombatHit;
                hitEv.playerIdx = 1 - playerIdx;
                hitEv.srcSlot = -1;
                hitEv.dstPlayerIdx = playerIdx;
                hitEv.dstSlot = slot;
                hitEv.amount = fdef->effectParam2;
                hitEv.cardKind = fdef->kind;
                hitEv.element = fdef->element;
                hitEv.cardId = opp.fieldCard->cardId;
                hitEv.foil = opp.fieldCard->foil;
                hitEv.fullArt = opp.fieldCard->fullArt;
                pushVisualEvent(hitEv);
                pushLog(tcgText("Cidadela Glacial causou ") + std::to_string(fdef->effectParam2) + tcgText(" de dano em ") + def->name + "!", 1 - playerIdx);
                if (cr.currentHp <= 0) {
                    destroyCreature(playerIdx, slot, 1 - playerIdx, -1);
                    return;
                }
            }
        }
    }

    if (!isOnEnterEffect(def->effectId)) return;
    if (etbTarget == -3) return; // Explicitly declined ETB activation

    // Interactive free-energy relink creatures (Valquíria Solar s01_009, Cavaleiro Templário s01_031):
    // Player explicitly chooses 0..effectParam free energies from field reserve (bitmask when etbTarget > 0,
    // 0 = none, -1/-2 = auto/AI). Does NOT burn an extra ready energy on top of the relink itself!
    if (def->effectId == TcgEffectId::OnEnterAttachFreeEnergy) {
        int moved = 0;
        TcgCardInstance lastMoved;
        const int maxAttach = std::max(1, def->effectParam);
        if (etbTarget == 0) {
            // Player explicitly chose 0 energies to relink
        } else if (etbTarget > 0) {
            std::vector<int> chosenIndices;
            const int freeCount = static_cast<int>(p.freeEnergies.size());
            for (int i = 0; i < freeCount && i < 10; ++i) {
                if ((etbTarget & (1 << i)) != 0) {
                    chosenIndices.push_back(i);
                    if (static_cast<int>(chosenIndices.size()) >= maxAttach) break;
                }
            }
            for (auto it = chosenIndices.rbegin(); it != chosenIndices.rend(); ++it) {
                TcgCardInstance taken = std::move(p.freeEnergies[static_cast<size_t>(*it)].card);
                p.freeEnergies.erase(p.freeEnergies.begin() + *it);
                lastMoved = taken;
                cr.attachedEnergies.push_back(std::move(taken));
                ++moved;
            }
        } else {
            TcgCardInstance taken;
            while (moved < maxAttach && takeFreeEnergyForAttach(playerIdx, def->element, taken)) {
                lastMoved = taken;
                cr.attachedEnergies.push_back(std::move(taken));
                ++moved;
            }
        }
        if (moved > 0) {
            syncFieldHpBonuses(playerIdx);
            if (def->id == "s01_009" && static_cast<int>(cr.attachedEnergies.size()) >= 2) {
                cr.shieldThisTurn = true;
            }
            TcgVisualEvent attEv;
            attEv.kind = TcgVisualEventKind::AttachEnergy;
            attEv.playerIdx = playerIdx;
            attEv.srcSlot = -1;
            attEv.dstPlayerIdx = playerIdx;
            attEv.dstSlot = slot;
            attEv.amount = moved;
            attEv.cardKind = TcgCardKind::Energy;
            attEv.element = def->element;
            attEv.cardId = lastMoved.cardId;
            pushVisualEvent(attEv);
            pushLog(def->name + tcgText(" religou ") + std::to_string(moved) + tcgText(" Energia(s) livre(s)!"), playerIdx);
        }
        return;
    }

    // On-Enter abilities require linking 1 READY Free Energy from Reserve onto this creature.
    // If no ready Reserve Energy is available, the creature enters play cleanly without triggering ETB!
    TcgCardInstance linkedEn;
    if (!takeFreeEnergyForAttach(playerIdx, def->element, linkedEn, /*readyOnly=*/true)) {
        pushLog(def->name + tcgText(": sem Energia disponível na reserva para ativar efeito ao entrar."), playerIdx);
        return;
    }
    const TcgCardDef* linkedDef = catalog_->findCard(linkedEn.cardId);
    cr.attachedEnergies.push_back(linkedEn);
    syncFieldHpBonuses(playerIdx);
    {
        TcgVisualEvent attEv;
        attEv.kind = TcgVisualEventKind::AttachEnergy;
        attEv.playerIdx = playerIdx;
        attEv.srcSlot = -1;
        attEv.dstPlayerIdx = playerIdx;
        attEv.dstSlot = slot;
        attEv.amount = 1;
        attEv.cardKind = TcgCardKind::Energy;
        attEv.element = linkedDef ? linkedDef->element : def->element;
        attEv.cardId = linkedEn.cardId;
        attEv.foil = linkedEn.foil;
        attEv.fullArt = linkedEn.fullArt;
        pushVisualEvent(attEv);
    }

    switch (def->effectId) {
        case TcgEffectId::OnEnterHealAndShield: {
            const int prevHp = p.hp;
            p.hp = std::min(p.maxHp, p.hp + def->effectParam);
            const int healed = p.hp - prevHp;
            if (healed > 0) {
                TcgVisualEvent healEv;
                healEv.kind = TcgVisualEventKind::PlayerHealed;
                healEv.playerIdx = playerIdx;
                healEv.srcSlot = slot;
                healEv.dstPlayerIdx = playerIdx;
                healEv.dstSlot = -1;
                healEv.amount = healed;
                healEv.cardKind = def->kind;
                healEv.element = def->element;
                healEv.cardId = cr.card.cardId;
                healEv.foil = cr.card.foil;
                healEv.fullArt = cr.card.fullArt;
                pushVisualEvent(healEv);
            }
            for (auto& ally : p.creatures) {
                if (ally.has_value()) ally->shieldThisTurn = true;
            }
            pushLog(def->name + ": +" + std::to_string(def->effectParam) + tcgText(" PV e Escudo para aliados!"), playerIdx, true);
            break;
        }
        case TcgEffectId::OnEnterHealPlayer: {
            const int prevHp = p.hp;
            p.hp = std::min(p.maxHp, p.hp + def->effectParam);
            const int healed = p.hp - prevHp;
            if (healed > 0) {
                TcgVisualEvent healEv;
                healEv.kind = TcgVisualEventKind::PlayerHealed;
                healEv.playerIdx = playerIdx;
                healEv.srcSlot = slot;
                healEv.dstPlayerIdx = playerIdx;
                healEv.dstSlot = -1;
                healEv.amount = healed;
                healEv.cardKind = def->kind;
                healEv.element = def->element;
                healEv.cardId = cr.card.cardId;
                healEv.foil = cr.card.foil;
                healEv.fullArt = cr.card.fullArt;
                pushVisualEvent(healEv);
            }
            pushLog(def->name + tcgText(" restaurou ") + std::to_string(def->effectParam) + tcgText(" PV."), playerIdx);
            break;
        }
        case TcgEffectId::OnEnterDraw: {
            for (int i = 0; i < def->effectParam; ++i) drawCard(playerIdx, false);
            pushLog(def->name + tcgText(": comprou ") + std::to_string(def->effectParam) + tcgText(" carta(s)."), playerIdx);
            break;
        }
        case TcgEffectId::OnEnterGainFreeEnergy: {
            const int cnt = std::max(1, def->effectParam);
            conjureFreeEnergy(playerIdx, def->element, cnt);
            drawCard(playerIdx, false);
            pushLog(def->name + ": +" + std::to_string(cnt) + tcgText(" Energia(s) Livre(s) e comprou 1 carta!"), playerIdx);
            break;
        }
        case TcgEffectId::OnEnterBuffAllies: {
            for (int i = 0; i < 4; ++i) {
                if (i != slot && p.creatures[static_cast<size_t>(i)].has_value()) {
                    p.creatures[static_cast<size_t>(i)]->permAtkBonus += def->effectParam;
                }
            }
            pushLog(def->name + tcgText(" fortaleceu aliados (+") + std::to_string(def->effectParam) + tcgText(" ATK)."), playerIdx);
            break;
        }
        case TcgEffectId::OnEnterAttachFreeEnergy: {
            int moved = 0;
            TcgCardInstance taken;
            TcgCardInstance lastMoved;
            while (moved < def->effectParam && takeFreeEnergyForAttach(playerIdx, def->element, taken)) {
                lastMoved = taken;
                cr.attachedEnergies.push_back(std::move(taken));
                ++moved;
            }
            if (moved > 0) {
                syncFieldHpBonuses(playerIdx);
                TcgVisualEvent attEv;
                attEv.kind = TcgVisualEventKind::AttachEnergy;
                attEv.playerIdx = playerIdx;
                attEv.srcSlot = -1;
                attEv.dstPlayerIdx = playerIdx;
                attEv.dstSlot = slot;
                attEv.amount = moved;
                attEv.cardKind = TcgCardKind::Energy;
                attEv.element = def->element;
                attEv.cardId = lastMoved.cardId;
                pushVisualEvent(attEv);
                pushLog(def->name + tcgText(" religou ") + std::to_string(moved) + tcgText(" Energia(s) livre(s)!"), playerIdx);
            }
            break;
        }
        case TcgEffectId::OnEnterFreezeEnemy:
        case TcgEffectId::OnEnterFreezeAndDrawAbility: {
            int bestSlot = -1;
            if (etbTarget >= 0 && etbTarget < 4 && opp.creatures[static_cast<size_t>(etbTarget)].has_value()) {
                bestSlot = etbTarget;
            } else {
                int bestAtk = -1;
                for (int i = 0; i < 4; ++i) {
                    if (opp.creatures[static_cast<size_t>(i)].has_value() && opp.creatures[static_cast<size_t>(i)]->frozenTurns == 0) {
                        const int ea = effectiveAtk(1 - playerIdx, i);
                        if (ea > bestAtk) { bestAtk = ea; bestSlot = i; }
                    }
                }
            }
            if (bestSlot >= 0) {
                applyFreeze(1 - playerIdx, bestSlot, def->effectParam);
                const TcgCardDef* td = catalog_->findCard(opp.creatures[static_cast<size_t>(bestSlot)]->card.cardId);
                pushLog(def->name + tcgText(" congelou ") + (td ? td->name : std::string(tcgText("inimigo"))) + "!", playerIdx, true);
            }
            break;
        }
        case TcgEffectId::OnEnterDamageEnemy: {
            int target = -1;
            if (etbTarget == -1) {
                target = -1; // Explicitly target Opponent Hero PV
            } else if (etbTarget >= 0 && etbTarget < 4 && opp.creatures[static_cast<size_t>(etbTarget)].has_value()) {
                target = etbTarget;
            } else {
                // Auto-pick (AI / legacy): highest ATK or killable enemy creature, else Opponent PV
                int bestScore = -1;
                for (int i = 0; i < 4; ++i) {
                    if (!opp.creatures[static_cast<size_t>(i)].has_value()) continue;
                    const auto& oc = *opp.creatures[static_cast<size_t>(i)];
                    int sc = (oc.currentHp <= def->effectParam ? 10000 : 0) + effectiveAtk(1 - playerIdx, i);
                    if (sc > bestScore) { bestScore = sc; target = i; }
                }
            }
            if (target >= 0) {
                auto& oc = *opp.creatures[static_cast<size_t>(target)];
                const TcgCardDef* td = catalog_->findCard(oc.card.cardId);
                oc.currentHp -= def->effectParam;
                TcgVisualEvent hitEv;
                hitEv.kind = TcgVisualEventKind::CombatHit;
                hitEv.playerIdx = playerIdx;
                hitEv.srcSlot = slot;
                hitEv.dstPlayerIdx = 1 - playerIdx;
                hitEv.dstSlot = target;
                hitEv.amount = def->effectParam;
                hitEv.cardKind = def->kind;
                hitEv.element = def->element;
                hitEv.cardId = cr.card.cardId;
                hitEv.foil = cr.card.foil;
                hitEv.fullArt = cr.card.fullArt;
                pushVisualEvent(hitEv);
                pushLog(def->name + tcgText(" causou ") + std::to_string(def->effectParam) + tcgText(" de dano em ") +
                        (td ? td->name : std::string(tcgText("inimigo"))) + "!", playerIdx);
                if (oc.currentHp <= 0 && !oc.shieldThisTurn) {
                    destroyCreature(1 - playerIdx, target, playerIdx, slot);
                } else if (oc.currentHp <= 0 && oc.shieldThisTurn) {
                    oc.currentHp = 100;
                }
            } else {
                opp.hp -= def->effectParam;
                recordDamageStat(playerIdx, def->effectParam);
                TcgVisualEvent dmgEv;
                dmgEv.kind = TcgVisualEventKind::PlayerDamaged;
                dmgEv.playerIdx = playerIdx;
                dmgEv.srcSlot = slot;
                dmgEv.dstPlayerIdx = 1 - playerIdx;
                dmgEv.dstSlot = -1;
                dmgEv.amount = def->effectParam;
                dmgEv.cardKind = def->kind;
                dmgEv.element = def->element;
                dmgEv.cardId = cr.card.cardId;
                dmgEv.foil = cr.card.foil;
                dmgEv.fullArt = cr.card.fullArt;
                pushVisualEvent(dmgEv);
                pushLog(def->name + tcgText(" causou ") + std::to_string(def->effectParam) + tcgText(" de dano nos PV de ") + opp.name + "!", playerIdx);
                checkGameOver();
            }
            break;
        }
        case TcgEffectId::OnEnterReviveBase: {
            const int freeSlot = findFirstEmptyCreatureSlot(playerIdx);
            if (freeSlot >= 0) {
                int chosenGi = -1;
                if (etbTarget >= 0 && etbTarget < static_cast<int>(p.graveyard.size())) {
                    const TcgCardDef* gd = catalog_->findCard(p.graveyard[static_cast<size_t>(etbTarget)].cardId);
                    if (gd && gd->kind == TcgCardKind::Creature && gd->cost <= 1) {
                        chosenGi = etbTarget;
                    }
                }
                if (chosenGi < 0) {
                    for (int gi = static_cast<int>(p.graveyard.size()) - 1; gi >= 0; --gi) {
                        const TcgCardDef* gd = catalog_->findCard(p.graveyard[static_cast<size_t>(gi)].cardId);
                        if (gd && gd->kind == TcgCardKind::Creature && gd->cost <= 1) {
                            chosenGi = gi;
                            break;
                        }
                    }
                }
                if (chosenGi >= 0) {
                    const TcgCardDef* gd = catalog_->findCard(p.graveyard[static_cast<size_t>(chosenGi)].cardId);
                    TcgCardInstance rev = p.graveyard[static_cast<size_t>(chosenGi)];
                    p.graveyard.erase(p.graveyard.begin() + chosenGi);
                    TcgFieldCreature fc;
                    fc.card = rev;
                    fc.baseAtk = gd->atk;
                    fc.maxHp = gd->hp;
                    fc.currentHp = gd->hp;
                    fc.summonedThisTurn = true;
                    p.creatures[static_cast<size_t>(freeSlot)] = std::move(fc);
                    syncFieldHpBonuses(playerIdx);
                    TcgVisualEvent revEv;
                    revEv.kind = TcgVisualEventKind::PlayToBoard;
                    revEv.playerIdx = playerIdx;
                    revEv.srcSlot = -1;
                    revEv.dstPlayerIdx = playerIdx;
                    revEv.dstSlot = freeSlot;
                    revEv.cardKind = gd->kind;
                    revEv.element = gd->element;
                    revEv.cardId = rev.cardId;
                    revEv.foil = rev.foil;
                    revEv.fullArt = rev.fullArt;
                    pushVisualEvent(revEv);
                    pushLog(def->name + tcgText(" reviveu ") + gd->name + tcgText(" do cemitério!"), playerIdx, true);
                }
            }
            break;
        }
        default:
            break;
    }
}

bool TcgEngine::summonCreature(int playerIdx, int handIdx, int targetSlot, int etbTarget) {
    if (!canPlayCardFromHand(playerIdx, handIdx)) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def || def->kind != TcgCardKind::Creature) return false;

    int slot = (targetSlot >= 0 && targetSlot < 4 && !p.creatures[static_cast<size_t>(targetSlot)].has_value())
                   ? targetSlot
                   : findFirstEmptyCreatureSlot(playerIdx);
    if (slot < 0) return false;
    if (!payFreeEnergy(playerIdx, *def)) return false;

    TcgCardInstance inst = p.hand[static_cast<size_t>(handIdx)];
    p.hand.erase(p.hand.begin() + handIdx);

    TcgFieldCreature fc;
    fc.card = inst;
    fc.baseAtk = def->atk;
    fc.maxHp = def->hp;
    fc.currentHp = fc.maxHp;
    fc.summonedThisTurn = true;
    p.creatures[static_cast<size_t>(slot)] = std::move(fc);
    p.creatureSummonsThisTurn += 1;
    syncFieldHpBonuses(playerIdx);

    TcgVisualEvent playEv;
    playEv.kind = TcgVisualEventKind::PlayToBoard;
    playEv.playerIdx = playerIdx;
    playEv.srcSlot = handIdx;
    playEv.dstPlayerIdx = playerIdx;
    playEv.dstSlot = slot;
    playEv.cardKind = def->kind;
    playEv.element = def->element;
    playEv.cardId = inst.cardId;
    playEv.foil = inst.foil;
    playEv.fullArt = inst.fullArt;
    pushVisualEvent(playEv);

    pushLog(p.name + tcgText(" invocou ") + def->name + " (" + std::to_string(def->atk) + "/" + std::to_string(def->hp) + ")!", playerIdx, true);
    applyEnterEffects(playerIdx, slot, etbTarget);

    // Check defending player's OnEnemySummon Traps (optional prompt!)
    if (!gameOver_ && p.creatures[static_cast<size_t>(slot)].has_value()) {
        const std::string summary = p.name + tcgText(" invocou ") + def->name + " (" +
                                    std::to_string(effectiveAtk(playerIdx, slot)) + tcgText(" ATK / ") +
                                    std::to_string(p.creatures[static_cast<size_t>(slot)]->currentHp) + tcgText(" HP)!");
        openTrapWindowOrContinue(1 - playerIdx, TcgTrapTrigger::OnEnemySummon, playerIdx, -1, -1, slot, summary);
    }
    return true;
}

bool TcgEngine::playEquipment(int playerIdx, int handIdx, int creatureSlot) {
    if (!active_ || gameOver_ || trapPrompt_.active || activePlayer_ != playerIdx) return false;
    if (!canEquipOnCreature(playerIdx, handIdx, creatureSlot)) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def || def->kind != TcgCardKind::Equipment) return false;
    if (!payFreeEnergy(playerIdx, *def)) return false;

    TcgCardInstance inst = p.hand[static_cast<size_t>(handIdx)];
    p.hand.erase(p.hand.begin() + handIdx);

    auto& cr = *p.creatures[static_cast<size_t>(creatureSlot)];
    cr.equipments.push_back(inst);
    if (def->hp > 0) {
        cr.maxHp += def->hp;
        cr.currentHp += def->hp;
    }

    TcgVisualEvent playEv;
    playEv.kind = TcgVisualEventKind::PlayToBoard;
    playEv.playerIdx = playerIdx;
    playEv.srcSlot = handIdx;
    playEv.dstPlayerIdx = playerIdx;
    playEv.dstSlot = creatureSlot;
    playEv.cardKind = def->kind;
    playEv.element = def->element;
    playEv.cardId = inst.cardId;
    playEv.foil = inst.foil;
    playEv.fullArt = inst.fullArt;
    pushVisualEvent(playEv);

    const TcgCardDef* cdef = catalog_->findCard(cr.card.cardId);
    pushLog(p.name + tcgText(" equipou ") + def->name + tcgText(" em ") + (cdef ? cdef->name : cr.card.cardId) + "!", playerIdx);
    return true;
}

bool TcgEngine::playFieldCard(int playerIdx, int handIdx) {
    if (!canPlayCardFromHand(playerIdx, handIdx)) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def || def->kind != TcgCardKind::Field) return false;
    if (!payFreeEnergy(playerIdx, *def)) return false;

    if (p.fieldCard.has_value()) {
        p.graveyard.push_back(*p.fieldCard);
    }
    TcgCardInstance inst = p.hand[static_cast<size_t>(handIdx)];
    p.fieldCard = inst;
    p.hand.erase(p.hand.begin() + handIdx);

    // Synchronize Field HP auras idempotently (removes replaced field bonus, applies new field bonus)
    syncFieldHpBonuses(playerIdx);

    TcgVisualEvent playEv;
    playEv.kind = TcgVisualEventKind::PlayToBoard;
    playEv.playerIdx = playerIdx;
    playEv.srcSlot = handIdx;
    playEv.dstPlayerIdx = playerIdx;
    playEv.dstSlot = -1;
    playEv.cardKind = def->kind;
    playEv.element = def->element;
    playEv.cardId = inst.cardId;
    playEv.foil = inst.foil;
    playEv.fullArt = inst.fullArt;
    pushVisualEvent(playEv);

    pushLog(p.name + tcgText(" ativou o Campo: ") + def->name + "!", playerIdx, true);
    return true;
}

bool TcgEngine::setTrap(int playerIdx, int handIdx, int trapSlot) {
    if (!canPlayCardFromHand(playerIdx, handIdx)) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def || def->kind != TcgCardKind::Trap) return false;
    int slot = (trapSlot >= 0 && trapSlot < 3 && !p.traps[static_cast<size_t>(trapSlot)].has_value())
                   ? trapSlot
                   : findFirstEmptyTrapSlot(playerIdx);
    if (slot < 0) return false;
    if (!payFreeEnergy(playerIdx, *def)) return false;

    TcgCardInstance inst = p.hand[static_cast<size_t>(handIdx)];
    p.traps[static_cast<size_t>(slot)] = inst;
    p.hand.erase(p.hand.begin() + handIdx);

    TcgVisualEvent playEv;
    playEv.kind = TcgVisualEventKind::PlayToBoard;
    playEv.playerIdx = playerIdx;
    playEv.srcSlot = handIdx;
    playEv.dstPlayerIdx = playerIdx;
    playEv.dstSlot = slot;
    playEv.cardKind = def->kind;
    playEv.element = def->element;
    playEv.cardId = inst.cardId;
    playEv.foil = inst.foil;
    playEv.fullArt = inst.fullArt;
    pushVisualEvent(playEv);

    pushLog(p.name + tcgText(" preparou uma Armadilha virada para baixo."), playerIdx);
    return true;
}

bool TcgEngine::setHiddenOpponentTrap(int playerIdx, int handIdx, int trapSlot, uint64_t spentFreeMask) {
    if (!active_ || gameOver_ || trapPrompt_.active || activePlayer_ != playerIdx) return false;
    if (stagedTurns_ && stage_ != TurnStage::Main) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    if (handIdx < 0 || handIdx >= static_cast<int>(p.hand.size())) return false;
    const int slot = (trapSlot >= 0 && trapSlot < 3 && !p.traps[static_cast<size_t>(trapSlot)].has_value())
                         ? trapSlot
                         : findFirstEmptyTrapSlot(playerIdx);
    if (slot < 0) return false;

    for (size_t i = 0; i < p.freeEnergies.size() && i < 64; ++i) {
        if ((spentFreeMask >> i) & 1ULL) {
            p.freeEnergies[i].spent = true;
        }
    }

    TcgCardInstance inst = p.hand[static_cast<size_t>(handIdx)];
    inst.cardId = kHiddenCardId;
    inst.foil = false;
    inst.fullArt = false;
    p.traps[static_cast<size_t>(slot)] = inst;
    p.hand.erase(p.hand.begin() + handIdx);

    TcgVisualEvent playEv;
    playEv.kind = TcgVisualEventKind::PlayToBoard;
    playEv.playerIdx = playerIdx;
    playEv.srcSlot = handIdx;
    playEv.dstPlayerIdx = playerIdx;
    playEv.dstSlot = slot;
    playEv.cardKind = TcgCardKind::Trap;
    playEv.cardId = kHiddenCardId;
    pushVisualEvent(playEv);

    pushLog(p.name + tcgText(" preparou uma Armadilha virada para baixo."), playerIdx);
    return true;
}

bool TcgEngine::playSpell(int playerIdx, int handIdx, int targetSlot, int sourceEnergySlot) {
    if (!canPlayCardFromHand(playerIdx, handIdx)) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    const TcgCardDef* def = catalog_->findCard(p.hand[static_cast<size_t>(handIdx)].cardId);
    if (!def || def->kind != TcgCardKind::Spell) return false;

    if (def->effectId == TcgEffectId::SpellTransferEnergy) {
        int dst = -1;
        if (targetSlot >= 0) {
            if (targetSlot >= 4 || !p.creatures[static_cast<size_t>(targetSlot)].has_value()) return false;
            dst = targetSlot;
        } else {
            for (int i = 0; i < 4; ++i) {
                if (p.creatures[static_cast<size_t>(i)].has_value()) { dst = i; break; }
            }
        }
        if (dst < 0) return false;
        if (p.freeEnergies.empty()) {
            bool hasValidSource = false;
            if (sourceEnergySlot >= 0) {
                hasValidSource = (sourceEnergySlot < 4 && sourceEnergySlot != dst &&
                                  p.creatures[static_cast<size_t>(sourceEnergySlot)].has_value() &&
                                  !p.creatures[static_cast<size_t>(sourceEnergySlot)]->attachedEnergies.empty());
            } else {
                for (int i = 0; i < 4; ++i) {
                    if (i != dst && p.creatures[static_cast<size_t>(i)].has_value() &&
                        !p.creatures[static_cast<size_t>(i)]->attachedEnergies.empty()) {
                        hasValidSource = true;
                        break;
                    }
                }
            }
            if (!hasValidSource) return false;
        }
    }

    if (!payFreeEnergy(playerIdx, *def)) return false;

    TcgCardInstance inst = p.hand[static_cast<size_t>(handIdx)];
    p.hand.erase(p.hand.begin() + handIdx);
    p.graveyard.push_back(inst);

    const bool targetsEnemy = (def->effectId == TcgEffectId::SpellDamageCreature ||
                               def->effectId == TcgEffectId::SpellFreezeEnemy ||
                               def->effectId == TcgEffectId::SpellDestroyWeakCreature ||
                               def->effectId == TcgEffectId::SpellDamagePlayer ||
                               def->effectId == TcgEffectId::SpellDamageAllEnemies);
    TcgVisualEvent spellEv;
    spellEv.kind = TcgVisualEventKind::SpellCast;
    spellEv.playerIdx = playerIdx;
    spellEv.srcSlot = handIdx;
    spellEv.dstPlayerIdx = targetsEnemy ? (1 - playerIdx) : playerIdx;
    spellEv.dstSlot = targetSlot;
    spellEv.cardKind = def->kind;
    spellEv.element = def->element;
    spellEv.cardId = inst.cardId;
    spellEv.foil = inst.foil;
    spellEv.fullArt = inst.fullArt;
    pushVisualEvent(spellEv);

    pushLog(p.name + tcgText(" conjurou Magia: ") + def->name + "!", playerIdx, true);

    // Check defending player's OnEnemySpell traps before resolving!
    // Note: For AI defender, openTrapWindowOrContinue calls respondToTrapPrompt() synchronously,
    // which already invokes resolveSpellEffect() once (if game isn't over), so we ALWAYS return here.
    const auto eligible = findEligibleTraps(1 - playerIdx, TcgTrapTrigger::OnEnemySpell);
    if (!eligible.empty()) {
        hasPendingSpell_ = true;
        pendingSpellCaster_ = playerIdx;
        pendingSpellCardId_ = def->id;
        pendingSpellTargetSlot_ = targetSlot;
        pendingSpellSourceEnergySlot_ = sourceEnergySlot;
        const std::string summary = p.name + tcgText(" conjurou a Magia ") + def->name + "!";
        openTrapWindowOrContinue(1 - playerIdx, TcgTrapTrigger::OnEnemySpell,
                                 playerIdx, -1, -1, -1, summary);
        return true;
    }

    resolveSpellEffect(playerIdx, *def, targetSlot, sourceEnergySlot);
    return true;
}

void TcgEngine::resolveSpellEffect(int casterIdx, const TcgCardDef& def, int targetSlot, int sourceEnergySlot) {
    if (gameOver_) return;
    auto& p = players_[static_cast<size_t>(casterIdx)];
    auto& opp = players_[static_cast<size_t>(1 - casterIdx)];

    auto pickFriendly = [&](int preferred) -> int {
        if (preferred >= 0 && preferred < 4 && p.creatures[static_cast<size_t>(preferred)].has_value()) return preferred;
        for (int i = 0; i < 4; ++i) if (p.creatures[static_cast<size_t>(i)].has_value()) return i;
        return -1;
    };
    auto pickEnemy = [&](int preferred) -> int {
        if (preferred >= 0 && preferred < 4 && opp.creatures[static_cast<size_t>(preferred)].has_value()) return preferred;
        for (int i = 0; i < 4; ++i) if (opp.creatures[static_cast<size_t>(i)].has_value()) return i;
        return -1;
    };

    switch (def.effectId) {
        case TcgEffectId::SpellTransferEnergy: {
            const int dst = pickFriendly(targetSlot);
            if (dst < 0) break;
            const TcgCardDef* dstDef = catalog_->findCard(p.creatures[static_cast<size_t>(dst)]->card.cardId);
            const TcgElement dstElem = dstDef ? dstDef->element : def.element;
            bool moved = false;
            int movedFromSlot = -1;
            TcgCardInstance movedInst;
            TcgCardInstance taken;
            if (sourceEnergySlot >= 0 && sourceEnergySlot < 4 && sourceEnergySlot != dst &&
                p.creatures[static_cast<size_t>(sourceEnergySlot)].has_value() &&
                !p.creatures[static_cast<size_t>(sourceEnergySlot)]->attachedEnergies.empty()) {
                auto& srcCr = *p.creatures[static_cast<size_t>(sourceEnergySlot)];
                movedInst = srcCr.attachedEnergies.back();
                p.creatures[static_cast<size_t>(dst)]->attachedEnergies.push_back(movedInst);
                srcCr.attachedEnergies.pop_back();
                movedFromSlot = sourceEnergySlot;
                moved = true;
            } else if (takeFreeEnergyForAttach(casterIdx, dstElem, taken)) {
                // Move 1 energy from Free Field Reserve to target creature (spent energies prioritized!)
                movedInst = taken;
                p.creatures[static_cast<size_t>(dst)]->attachedEnergies.push_back(std::move(taken));
                movedFromSlot = -1;
                moved = true;
            } else {
                for (int i = 0; i < 4; ++i) {
                    if (i != dst && p.creatures[static_cast<size_t>(i)].has_value() &&
                        !p.creatures[static_cast<size_t>(i)]->attachedEnergies.empty()) {
                        auto& srcCr = *p.creatures[static_cast<size_t>(i)];
                        movedInst = srcCr.attachedEnergies.back();
                        p.creatures[static_cast<size_t>(dst)]->attachedEnergies.push_back(movedInst);
                        srcCr.attachedEnergies.pop_back();
                        movedFromSlot = i;
                        moved = true;
                        break;
                    }
                }
            }
            if (moved) {
                syncFieldHpBonuses(casterIdx);
                auto& dstCr = *p.creatures[static_cast<size_t>(dst)];
                const TcgCardDef* ddef = catalog_->findCard(dstCr.card.cardId);
                if (ddef && ddef->effectId == TcgEffectId::OnAttachEnergyBuffAtk) {
                    dstCr.permAtkBonus += ddef->effectParam;
                }
                const TcgCardDef* mdef = catalog_->findCard(movedInst.cardId);
                TcgVisualEvent attEv;
                attEv.kind = TcgVisualEventKind::AttachEnergy;
                attEv.playerIdx = casterIdx;
                attEv.srcSlot = movedFromSlot;
                attEv.dstPlayerIdx = casterIdx;
                attEv.dstSlot = dst;
                attEv.amount = 1;
                attEv.cardKind = TcgCardKind::Energy;
                attEv.element = mdef ? mdef->element : dstElem;
                attEv.cardId = movedInst.cardId;
                attEv.foil = movedInst.foil;
                attEv.fullArt = movedInst.fullArt;
                pushVisualEvent(attEv);
                pushLog(tcgText("Energia transferida para ") + (ddef ? ddef->name : dstCr.card.cardId) + "!", casterIdx);
            }
            break;
        }
        case TcgEffectId::SpellGainFreeEnergy: {
            conjureFreeEnergy(casterIdx, def.element, std::max(1, def.effectParam));
            pushLog(p.name + tcgText(" conjurou +") + std::to_string(def.effectParam) + tcgText(" Energia Livre!"), casterIdx);
            break;
        }
        case TcgEffectId::SpellHealCreature: {
            const int dst = pickFriendly(targetSlot);
            if (dst >= 0) {
                auto& cr = *p.creatures[static_cast<size_t>(dst)];
                cr.currentHp = std::min(cr.maxHp, cr.currentHp + def.effectParam);
                const TcgCardDef* ddef = catalog_->findCard(cr.card.cardId);
                pushLog((ddef ? ddef->name : cr.card.cardId) + tcgText(" recuperou +") + std::to_string(def.effectParam) + tcgText(" HP!"), casterIdx);
            }
            break;
        }
        case TcgEffectId::SpellDamageCreature: {
            const int dst = pickEnemy(targetSlot);
            if (dst >= 0) {
                auto& oc = *opp.creatures[static_cast<size_t>(dst)];
                const TcgCardDef* odef = catalog_->findCard(oc.card.cardId);
                oc.currentHp -= def.effectParam;
                TcgVisualEvent hitEv;
                hitEv.kind = TcgVisualEventKind::CombatHit;
                hitEv.playerIdx = casterIdx;
                hitEv.srcSlot = -1;
                hitEv.dstPlayerIdx = 1 - casterIdx;
                hitEv.dstSlot = dst;
                hitEv.amount = def.effectParam;
                hitEv.cardKind = def.kind;
                hitEv.element = def.element;
                hitEv.cardId = def.id;
                pushVisualEvent(hitEv);
                pushLog(def.name + tcgText(" causou ") + std::to_string(def.effectParam) + tcgText(" de dano em ") +
                        (odef ? odef->name : oc.card.cardId) + "!", casterIdx);
                if (oc.currentHp <= 0 && !oc.shieldThisTurn) {
                    destroyCreature(1 - casterIdx, dst, casterIdx, -1);
                } else if (oc.currentHp <= 0) {
                    oc.currentHp = 100;
                }
            }
            break;
        }
        case TcgEffectId::SpellFreezeEnemy: {
            const int dst = pickEnemy(targetSlot);
            if (dst >= 0) {
                auto& oc = *opp.creatures[static_cast<size_t>(dst)];
                const TcgCardDef* odef = catalog_->findCard(oc.card.cardId);
                const int dmg = def.effectParam + (oc.frozenTurns > 0 ? 400 : 0);
                oc.currentHp -= dmg;
                applyFreeze(1 - casterIdx, dst, def.effectParam2);
                TcgVisualEvent hitEv;
                hitEv.kind = TcgVisualEventKind::CombatHit;
                hitEv.playerIdx = casterIdx;
                hitEv.srcSlot = -1;
                hitEv.dstPlayerIdx = 1 - casterIdx;
                hitEv.dstSlot = dst;
                hitEv.amount = dmg;
                hitEv.cardKind = def.kind;
                hitEv.element = def.element;
                hitEv.cardId = def.id;
                pushVisualEvent(hitEv);
                pushLog((odef ? odef->name : oc.card.cardId) + tcgText(" sofreu ") + std::to_string(dmg) + tcgText(" e foi congelado!"), casterIdx);
                if (oc.currentHp <= 0 && !oc.shieldThisTurn) {
                    destroyCreature(1 - casterIdx, dst, casterIdx, -1);
                } else if (oc.currentHp <= 0) {
                    oc.currentHp = 100;
                }
            }
            break;
        }
        case TcgEffectId::SpellBuffCreature: {
            const int dst = pickFriendly(targetSlot);
            if (dst >= 0) {
                auto& cr = *p.creatures[static_cast<size_t>(dst)];
                cr.permAtkBonus += def.effectParam;
                cr.permHpBonus += def.effectParam2;
                cr.maxHp += def.effectParam2;
                cr.currentHp += def.effectParam2;
                const TcgCardDef* ddef = catalog_->findCard(cr.card.cardId);
                pushLog((ddef ? ddef->name : cr.card.cardId) + tcgText(" ganhou +") + std::to_string(def.effectParam) +
                        tcgText(" ATK / +") + std::to_string(def.effectParam2) + tcgText(" HP!"), casterIdx);
            }
            break;
        }
        case TcgEffectId::SpellHealPlayerAndDraw: {
            const int prevHp = p.hp;
            p.hp = std::min(p.maxHp, p.hp + def.effectParam);
            const int healed = p.hp - prevHp;
            if (healed > 0) {
                TcgVisualEvent healEv;
                healEv.kind = TcgVisualEventKind::PlayerHealed;
                healEv.playerIdx = casterIdx;
                healEv.srcSlot = -1;
                healEv.dstPlayerIdx = casterIdx;
                healEv.dstSlot = -1;
                healEv.amount = healed;
                healEv.cardKind = def.kind;
                healEv.element = def.element;
                healEv.cardId = def.id;
                pushVisualEvent(healEv);
            }
            for (int i = 0; i < def.effectParam2; ++i) drawCard(casterIdx, false);
            pushLog(p.name + tcgText(" restaurou +") + std::to_string(def.effectParam) + tcgText(" PV!"), casterIdx);
            break;
        }
        case TcgEffectId::SpellDamagePlayer: {
            opp.hp -= def.effectParam;
            recordDamageStat(casterIdx, def.effectParam);
            TcgVisualEvent dmgEv;
            dmgEv.kind = TcgVisualEventKind::PlayerDamaged;
            dmgEv.playerIdx = casterIdx;
            dmgEv.srcSlot = -1;
            dmgEv.dstPlayerIdx = 1 - casterIdx;
            dmgEv.dstSlot = -1;
            dmgEv.amount = def.effectParam;
            dmgEv.cardKind = def.kind;
            dmgEv.element = def.element;
            dmgEv.cardId = def.id;
            pushVisualEvent(dmgEv);
            pushLog(def.name + tcgText(" causou ") + std::to_string(def.effectParam) + tcgText(" de dano direto!"), casterIdx, true);
            checkGameOver();
            break;
        }
        case TcgEffectId::SpellDamageAllEnemies: {
            for (int i = 0; i < 4; ++i) {
                if (!opp.creatures[static_cast<size_t>(i)].has_value()) continue;
                auto& oc = *opp.creatures[static_cast<size_t>(i)];
                oc.currentHp -= def.effectParam;
                TcgVisualEvent hitEv;
                hitEv.kind = TcgVisualEventKind::CombatHit;
                hitEv.playerIdx = casterIdx;
                hitEv.srcSlot = -1;
                hitEv.dstPlayerIdx = 1 - casterIdx;
                hitEv.dstSlot = i;
                hitEv.amount = def.effectParam;
                hitEv.cardKind = def.kind;
                hitEv.element = def.element;
                hitEv.cardId = def.id;
                pushVisualEvent(hitEv);
                if (oc.currentHp <= 0 && !oc.shieldThisTurn) {
                    destroyCreature(1 - casterIdx, i, casterIdx, -1);
                } else if (oc.currentHp <= 0) {
                    oc.currentHp = 100;
                }
            }
            pushLog(def.name + tcgText(" atingiu todas as criaturas inimigas (") + std::to_string(def.effectParam) + tcgText(" dano)!"), casterIdx, true);
            break;
        }
        case TcgEffectId::SpellDrawCards: {
            for (int i = 0; i < def.effectParam; ++i) drawCard(casterIdx, false);
            pushLog(p.name + tcgText(" comprou ") + std::to_string(def.effectParam) + tcgText(" cartas!"), casterIdx);
            break;
        }
        case TcgEffectId::SpellDestroyWeakCreature: {
            int dst = -1;
            if (targetSlot >= 0 && targetSlot < 4 && opp.creatures[static_cast<size_t>(targetSlot)].has_value() &&
                opp.creatures[static_cast<size_t>(targetSlot)]->currentHp <= def.effectParam) {
                dst = targetSlot;
            } else {
                for (int i = 0; i < 4; ++i) {
                    if (opp.creatures[static_cast<size_t>(i)].has_value() &&
                        opp.creatures[static_cast<size_t>(i)]->currentHp <= def.effectParam) {
                        dst = i;
                        break;
                    }
                }
            }
            if (dst >= 0) {
                auto& oc = *opp.creatures[static_cast<size_t>(dst)];
                if (!oc.shieldThisTurn) {
                    destroyCreature(1 - casterIdx, dst, casterIdx, -1);
                }
            }
            break;
        }
        case TcgEffectId::SpellReviveCreature: {
            const int freeSlot = findFirstEmptyCreatureSlot(casterIdx);
            if (freeSlot >= 0) {
                for (int gi = static_cast<int>(p.graveyard.size()) - 1; gi >= 0; --gi) {
                    const TcgCardDef* gd = catalog_->findCard(p.graveyard[static_cast<size_t>(gi)].cardId);
                    if (gd && gd->kind == TcgCardKind::Creature && gd->cost <= def.effectParam) {
                        TcgCardInstance rev = p.graveyard[static_cast<size_t>(gi)];
                        p.graveyard.erase(p.graveyard.begin() + gi);
                        TcgFieldCreature fc;
                        fc.card = rev;
                        fc.baseAtk = gd->atk;
                        fc.maxHp = gd->hp;
                        fc.currentHp = gd->hp;
                        fc.summonedThisTurn = true;
                        p.creatures[static_cast<size_t>(freeSlot)] = std::move(fc);
                        syncFieldHpBonuses(casterIdx);
                        TcgVisualEvent revEv;
                        revEv.kind = TcgVisualEventKind::PlayToBoard;
                        revEv.playerIdx = casterIdx;
                        revEv.srcSlot = -1;
                        revEv.dstPlayerIdx = casterIdx;
                        revEv.dstSlot = freeSlot;
                        revEv.cardKind = gd->kind;
                        revEv.element = gd->element;
                        revEv.cardId = rev.cardId;
                        revEv.foil = rev.foil;
                        revEv.fullArt = rev.fullArt;
                        pushVisualEvent(revEv);
                        pushLog(p.name + tcgText(" reviveu ") + gd->name + "!", casterIdx, true);
                        break;
                    }
                }
            }
            break;
        }
        default:
            break;
    }
}

bool TcgEngine::activateCreatureAbility(int playerIdx, int creatureSlot) {
    if (!canActivateCreatureAbility(playerIdx, creatureSlot)) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    auto& cr = *p.creatures[static_cast<size_t>(creatureSlot)];
    const TcgCardDef* def = catalog_->findCard(cr.card.cardId);
    if (!def) return false;

    const int cost = (def->effectId == TcgEffectId::OnEnterFreezeAndDrawAbility)
                         ? std::max(1, def->effectParam2)
                         : std::max(1, def->effectParam);
    int rem = cost;
    for (auto& fe : p.freeEnergies) {
        if (rem <= 0) break;
        if (!fe.spent) { fe.spent = true; --rem; }
    }
    cr.usedAbilityThisTurn = true;

    TcgVisualEvent abEv;
    abEv.kind = TcgVisualEventKind::AbilityActivated;
    abEv.playerIdx = playerIdx;
    abEv.srcSlot = creatureSlot;
    abEv.dstPlayerIdx = playerIdx;
    abEv.dstSlot = creatureSlot;
    abEv.amount = cost;
    abEv.cardKind = def->kind;
    abEv.element = def->element;
    abEv.cardId = cr.card.cardId;
    abEv.foil = cr.card.foil;
    abEv.fullArt = cr.card.fullArt;
    pushVisualEvent(abEv);

    drawCard(playerIdx, false);
    pushLog(def->name + tcgText(": pagou ") + std::to_string(cost) + tcgText(" Energia livre e comprou 1 carta!"), playerIdx);
    return true;
}

void TcgEngine::destroyCreature(int ownerIdx, int slot, int killerPlayer, int killerSlot) {
    if (slot < 0 || slot >= 4) return;
    auto& owner = players_[static_cast<size_t>(ownerIdx)];
    if (!owner.creatures[static_cast<size_t>(slot)].has_value()) return;

    TcgFieldCreature dead = std::move(*owner.creatures[static_cast<size_t>(slot)]);
    owner.creatures[static_cast<size_t>(slot)].reset();

    const TcgCardDef* ddef = catalog_->findCard(dead.card.cardId);
    const std::string deadName = ddef ? ddef->name : dead.card.cardId;

    // 1. Creature card -> graveyard
    owner.graveyard.push_back(dead.card);

    // 2. Equipments -> graveyard (per rules!)
    for (auto& eq : dead.equipments) {
        owner.graveyard.push_back(std::move(eq));
    }

    // 3. Attached Energies -> Owner's FREE FIELD ENERGY RESERVE (NOT graveyard, NOT hand!)
    const int returnedCount = static_cast<int>(dead.attachedEnergies.size());
    for (auto& en : dead.attachedEnergies) {
        const TcgCardDef* endef = catalog_->findCard(en.cardId);
        TcgElement elem = endef ? endef->element : TcgElement::Fire;
        owner.freeEnergies.push_back(TcgFreeEnergy{std::move(en), elem, false});
    }

    recordKillStat(killerPlayer, ownerIdx);

    TcgVisualEvent destEv;
    destEv.kind = TcgVisualEventKind::CreatureDestroyed;
    destEv.playerIdx = ownerIdx;
    destEv.srcSlot = slot;
    destEv.dstPlayerIdx = ownerIdx;
    destEv.dstSlot = slot;
    destEv.amount = returnedCount;
    destEv.cardKind = TcgCardKind::Creature;
    destEv.element = ddef ? ddef->element : TcgElement::Fire;
    destEv.cardId = dead.card.cardId;
    destEv.foil = dead.card.foil;
    destEv.fullArt = dead.card.fullArt;
    pushVisualEvent(destEv);

    if (returnedCount > 0) {
        TcgVisualEvent retEv;
        retEv.kind = TcgVisualEventKind::AddFreeEnergy;
        retEv.playerIdx = ownerIdx;
        retEv.srcSlot = slot;
        retEv.dstPlayerIdx = ownerIdx;
        retEv.dstSlot = -1;
        retEv.amount = returnedCount;
        retEv.cardKind = TcgCardKind::Energy;
        retEv.element = ddef ? ddef->element : TcgElement::Fire;
        pushVisualEvent(retEv);
    }

    std::string msg = deadName + tcgText(" foi destruído!");
    if (returnedCount > 0) {
        msg += " (" + std::to_string(returnedCount) + tcgText(" Energia(s) retornaram à Reserva Livre)");
    }
    pushLog(msg, ownerIdx, true);

    // 4. OnDeath triggers on dead creature
    if (ddef) {
        if (ddef->effectId == TcgEffectId::OnDeathDraw) {
            for (int i = 0; i < ddef->effectParam; ++i) drawCard(ownerIdx, false);
            pushLog(deadName + tcgText(" (ao morrer): ") + owner.name + tcgText(" comprou ") + std::to_string(ddef->effectParam) + tcgText(" carta."), ownerIdx);
        } else if (ddef->effectId == TcgEffectId::OnDeathHealPlayer) {
            const int prevHp = owner.hp;
            owner.hp = std::min(owner.maxHp, owner.hp + ddef->effectParam);
            const int healed = owner.hp - prevHp;
            if (healed > 0) {
                TcgVisualEvent healEv;
                healEv.kind = TcgVisualEventKind::PlayerHealed;
                healEv.playerIdx = ownerIdx;
                healEv.srcSlot = slot;
                healEv.dstPlayerIdx = ownerIdx;
                healEv.dstSlot = -1;
                healEv.amount = healed;
                healEv.cardKind = ddef->kind;
                healEv.element = ddef->element;
                healEv.cardId = dead.card.cardId;
                healEv.foil = dead.card.foil;
                healEv.fullArt = dead.card.fullArt;
                pushVisualEvent(healEv);
            }
            pushLog(deadName + tcgText(" (ao morrer): +") + std::to_string(ddef->effectParam) + tcgText(" PV."), ownerIdx);
        } else if (ddef->effectId == TcgEffectId::OnDeathDamageAttacker &&
                   killerPlayer >= 0 && killerSlot >= 0 && killerSlot < 4) {
            auto& killerOwner = players_[static_cast<size_t>(killerPlayer)];
            if (killerOwner.creatures[static_cast<size_t>(killerSlot)].has_value()) {
                auto& kc = *killerOwner.creatures[static_cast<size_t>(killerSlot)];
                kc.currentHp -= ddef->effectParam;
                TcgVisualEvent hitEv;
                hitEv.kind = TcgVisualEventKind::CombatHit;
                hitEv.playerIdx = ownerIdx;
                hitEv.srcSlot = slot;
                hitEv.dstPlayerIdx = killerPlayer;
                hitEv.dstSlot = killerSlot;
                hitEv.amount = ddef->effectParam;
                hitEv.cardKind = ddef->kind;
                hitEv.element = ddef->element;
                hitEv.cardId = dead.card.cardId;
                hitEv.foil = dead.card.foil;
                hitEv.fullArt = dead.card.fullArt;
                pushVisualEvent(hitEv);
                pushLog(deadName + tcgText(" causou ") + std::to_string(ddef->effectParam) + tcgText(" de contra-dano ao morrer!"), ownerIdx);
                if (kc.currentHp <= 0 && !kc.shieldThisTurn) {
                    destroyCreature(killerPlayer, killerSlot, ownerIdx, -1);
                } else if (kc.currentHp <= 0) {
                    kc.currentHp = 100;
                }
            }
        }
    }

    // 5. OnKill triggers on surviving killer creature (Malakor, Espada Vorpal Runada)
    if (killerPlayer >= 0 && killerSlot >= 0 && killerSlot < 4 && killerPlayer != ownerIdx) {
        auto& killerOwner = players_[static_cast<size_t>(killerPlayer)];
        if (killerOwner.creatures[static_cast<size_t>(killerSlot)].has_value()) {
            auto& kc = *killerOwner.creatures[static_cast<size_t>(killerSlot)];
            const TcgCardDef* kdef = catalog_->findCard(kc.card.cardId);
            if (kdef && kdef->effectId == TcgEffectId::OnKillStealFreeEnergy) {
                const int want = std::max(1, kdef->effectParam);
                int stolenCnt = 0;
                TcgElement stolenElem = kdef->element;
                while (stolenCnt < want && !owner.freeEnergies.empty()) {
                    TcgFreeEnergy stolen = std::move(owner.freeEnergies.back());
                    owner.freeEnergies.pop_back();
                    stolen.spent = false;
                    stolenElem = stolen.element;
                    killerOwner.freeEnergies.push_back(std::move(stolen));
                    ++stolenCnt;
                }
                if (stolenCnt > 0) {
                    TcgVisualEvent stealEv;
                    stealEv.kind = TcgVisualEventKind::AddFreeEnergy;
                    stealEv.playerIdx = killerPlayer;
                    stealEv.srcSlot = -1;
                    stealEv.dstPlayerIdx = killerPlayer;
                    stealEv.dstSlot = -1;
                    stealEv.amount = stolenCnt;
                    stealEv.cardKind = TcgCardKind::Energy;
                    stealEv.element = stolenElem;
                    pushVisualEvent(stealEv);
                    pushLog(kdef->name + tcgText(" roubou ") + std::to_string(stolenCnt) + tcgText(" Energia(s) livre(s) de ") + owner.name + "!", killerPlayer, true);
                }
            }
            for (const auto& eq : kc.equipments) {
                const TcgCardDef* edef = catalog_->findCard(eq.cardId);
                if (edef && edef->effectId == TcgEffectId::EquipVorpal) {
                    const int want = std::max(1, edef->effectParam);
                    int moved = 0;
                    TcgCardInstance taken;
                    TcgCardInstance lastMoved;
                    const TcgElement pref = kdef ? kdef->element : edef->element;
                    while (moved < want && takeFreeEnergyForAttach(killerPlayer, pref, taken)) {
                        lastMoved = taken;
                        kc.attachedEnergies.push_back(std::move(taken));
                        ++moved;
                    }
                    if (moved > 0) {
                        syncFieldHpBonuses(killerPlayer);
                        if (kdef && kdef->effectId == TcgEffectId::OnAttachEnergyBuffAtk) {
                            kc.permAtkBonus += kdef->effectParam * moved;
                        }
                        TcgVisualEvent attEv;
                        attEv.kind = TcgVisualEventKind::AttachEnergy;
                        attEv.playerIdx = killerPlayer;
                        attEv.srcSlot = -1;
                        attEv.dstPlayerIdx = killerPlayer;
                        attEv.dstSlot = killerSlot;
                        attEv.amount = moved;
                        attEv.cardKind = TcgCardKind::Energy;
                        attEv.element = pref;
                        attEv.cardId = lastMoved.cardId;
                        pushVisualEvent(attEv);
                        pushLog(tcgText("Espada Vorpal ligou ") + std::to_string(moved) + tcgText(" Energia(s) livre(s) ao portador!"), killerPlayer);
                    }
                    break;
                }
            }
        }
    }
}

std::vector<int> TcgEngine::findEligibleTraps(int defenderIdx, TcgTrapTrigger trigger) const {
    std::vector<int> out;
    const auto& p = players_[static_cast<size_t>(defenderIdx)];
    for (int i = 0; i < 3; ++i) {
        if (!p.traps[static_cast<size_t>(i)].has_value()) continue;
        const TcgCardDef* def = catalog_->findCard(p.traps[static_cast<size_t>(i)]->cardId);
        if (def && def->kind == TcgCardKind::Trap && def->trigger == trigger) {
            out.push_back(i);
        }
    }
    return out;
}

bool TcgEngine::decideAiShouldActivateTrap(int trapSlot) const {
    const auto& ai = players_[1];
    if (trapSlot < 0 || trapSlot >= 3 || !ai.traps[static_cast<size_t>(trapSlot)].has_value()) return false;
    const TcgCardDef* def = catalog_->findCard(ai.traps[static_cast<size_t>(trapSlot)]->cardId);
    if (!def) return false;

    if (trapPrompt_.trigger == TcgTrapTrigger::OnEnemyAttack) {
        const int atk = effectiveAtk(trapPrompt_.sourcePlayer, trapPrompt_.attackerSlot);
        if (aiTier_ == TcgAiTier::Apprentice) return true;
        // Smarter AI saves negation barriers for meaningful attacks (>= 1100 ATK or lethal)
        if (def->effectId == TcgEffectId::TrapDivineBarrier || def->effectId == TcgEffectId::TrapNegateAndFreeze) {
            const int minAtk = (aiTier_ == TcgAiTier::Grandmaster) ? 1400 : 1100;
            return atk >= minAtk || (trapPrompt_.defenderSlot < 0 && atk >= ai.hp);
        }
        return atk >= 800;
    }
    return true;
}

bool TcgEngine::executeTrapEffect(int trapOwner, int trapSlot) {
    auto& owner = players_[static_cast<size_t>(trapOwner)];
    auto& foe = players_[static_cast<size_t>(1 - trapOwner)];
    if (trapSlot < 0 || trapSlot >= 3 || !owner.traps[static_cast<size_t>(trapSlot)].has_value()) return false;

    TcgCardInstance trapInst = std::move(*owner.traps[static_cast<size_t>(trapSlot)]);
    owner.traps[static_cast<size_t>(trapSlot)].reset();
    owner.graveyard.push_back(trapInst);

    const TcgCardDef* def = catalog_->findCard(trapInst.cardId);
    if (!def) return false;
    recordTrapStat(trapOwner);

    TcgVisualEvent trapEv;
    trapEv.kind = TcgVisualEventKind::TrapTriggered;
    trapEv.playerIdx = trapOwner;
    trapEv.srcSlot = trapSlot;
    trapEv.dstPlayerIdx = 1 - trapOwner;
    trapEv.dstSlot = (trapPrompt_.attackerSlot >= 0) ? trapPrompt_.attackerSlot : trapPrompt_.summonedSlot;
    trapEv.cardKind = def->kind;
    trapEv.element = def->element;
    trapEv.cardId = trapInst.cardId;
    trapEv.foil = trapInst.foil;
    trapEv.fullArt = trapInst.fullArt;
    pushVisualEvent(trapEv);

    pushLog(tcgText("ARMADILHA ATIVADA! ") + owner.name + tcgText(" revelou ") + def->name + "!", trapOwner, true);

    bool cancelsAttack = false;
    switch (def->effectId) {
        case TcgEffectId::TrapDamageAttacker: {
            if (trapPrompt_.attackerSlot >= 0 && trapPrompt_.attackerSlot < 4 &&
                foe.creatures[static_cast<size_t>(trapPrompt_.attackerSlot)].has_value()) {
                auto& att = *foe.creatures[static_cast<size_t>(trapPrompt_.attackerSlot)];
                att.currentHp -= def->effectParam;
                TcgVisualEvent hitEv;
                hitEv.kind = TcgVisualEventKind::CombatHit;
                hitEv.playerIdx = trapOwner;
                hitEv.srcSlot = trapSlot;
                hitEv.dstPlayerIdx = 1 - trapOwner;
                hitEv.dstSlot = trapPrompt_.attackerSlot;
                hitEv.amount = def->effectParam;
                hitEv.cardKind = def->kind;
                hitEv.element = def->element;
                hitEv.cardId = trapInst.cardId;
                hitEv.foil = trapInst.foil;
                hitEv.fullArt = trapInst.fullArt;
                pushVisualEvent(hitEv);
                pushLog(def->name + tcgText(" causou ") + std::to_string(def->effectParam) + tcgText(" de dano ao atacante!"), trapOwner, true);
                if (att.currentHp <= 0 && !att.shieldThisTurn) {
                    destroyCreature(1 - trapOwner, trapPrompt_.attackerSlot, trapOwner, -1);
                    cancelsAttack = true;
                } else if (att.currentHp <= 0) {
                    att.currentHp = 100;
                }
            }
            break;
        }
        case TcgEffectId::TrapNegateAndFreeze: {
            cancelsAttack = true;
            if (trapPrompt_.attackerSlot >= 0 && trapPrompt_.attackerSlot < 4 &&
                foe.creatures[static_cast<size_t>(trapPrompt_.attackerSlot)].has_value()) {
                auto& att = *foe.creatures[static_cast<size_t>(trapPrompt_.attackerSlot)];
                applyFreeze(1 - trapOwner, trapPrompt_.attackerSlot, def->effectParam);
                att.attackedThisTurn = true;
            }
            pushLog(def->name + tcgText(" anulou o ataque e congelou o atacante!"), trapOwner, true);
            break;
        }
        case TcgEffectId::TrapDivineBarrier: {
            cancelsAttack = true;
            const int prevHp = owner.hp;
            owner.hp = std::min(owner.maxHp, owner.hp + def->effectParam);
            const int healed = owner.hp - prevHp;
            if (healed > 0) {
                TcgVisualEvent healEv;
                healEv.kind = TcgVisualEventKind::PlayerHealed;
                healEv.playerIdx = trapOwner;
                healEv.srcSlot = trapSlot;
                healEv.dstPlayerIdx = trapOwner;
                healEv.dstSlot = -1;
                healEv.amount = healed;
                healEv.cardKind = def->kind;
                healEv.element = def->element;
                healEv.cardId = trapInst.cardId;
                healEv.foil = trapInst.foil;
                healEv.fullArt = trapInst.fullArt;
                pushVisualEvent(healEv);
            }
            if (trapPrompt_.attackerSlot >= 0 && trapPrompt_.attackerSlot < 4 &&
                foe.creatures[static_cast<size_t>(trapPrompt_.attackerSlot)].has_value()) {
                foe.creatures[static_cast<size_t>(trapPrompt_.attackerSlot)]->attackedThisTurn = true;
            }
            pushLog(def->name + tcgText(" anulou o ataque e restaurou +") + std::to_string(def->effectParam) + tcgText(" PV!"), trapOwner, true);
            break;
        }
        case TcgEffectId::TrapCounterBurn: {
            if (trapPrompt_.summonedSlot >= 0 && trapPrompt_.summonedSlot < 4 &&
                foe.creatures[static_cast<size_t>(trapPrompt_.summonedSlot)].has_value()) {
                auto& sc = *foe.creatures[static_cast<size_t>(trapPrompt_.summonedSlot)];
                sc.currentHp -= def->effectParam;
                TcgVisualEvent hitEv;
                hitEv.kind = TcgVisualEventKind::CombatHit;
                hitEv.playerIdx = trapOwner;
                hitEv.srcSlot = trapSlot;
                hitEv.dstPlayerIdx = 1 - trapOwner;
                hitEv.dstSlot = trapPrompt_.summonedSlot;
                hitEv.amount = def->effectParam;
                hitEv.cardKind = def->kind;
                hitEv.element = def->element;
                hitEv.cardId = trapInst.cardId;
                hitEv.foil = trapInst.foil;
                hitEv.fullArt = trapInst.fullArt;
                pushVisualEvent(hitEv);
                if (sc.currentHp <= 0 && !sc.shieldThisTurn) {
                    destroyCreature(1 - trapOwner, trapPrompt_.summonedSlot, trapOwner, -1);
                } else if (sc.currentHp <= 0) {
                    sc.currentHp = 100;
                }
            }
            foe.hp -= def->effectParam2;
            recordDamageStat(trapOwner, def->effectParam2);
            if (def->effectParam2 > 0) {
                TcgVisualEvent dmgEv;
                dmgEv.kind = TcgVisualEventKind::PlayerDamaged;
                dmgEv.playerIdx = trapOwner;
                dmgEv.srcSlot = trapSlot;
                dmgEv.dstPlayerIdx = 1 - trapOwner;
                dmgEv.dstSlot = -1;
                dmgEv.amount = def->effectParam2;
                dmgEv.cardKind = def->kind;
                dmgEv.element = def->element;
                dmgEv.cardId = trapInst.cardId;
                dmgEv.foil = trapInst.foil;
                dmgEv.fullArt = trapInst.fullArt;
                pushVisualEvent(dmgEv);
            }
            pushLog(def->name + ": " + std::to_string(def->effectParam) + tcgText(" dano na criatura e ") +
                    std::to_string(def->effectParam2) + tcgText(" nos PV!"), trapOwner, true);
            checkGameOver();
            break;
        }
        case TcgEffectId::TrapShadowAmbush: {
            const int wantSteal = std::max(1, def->effectParam2);
            int stolenCnt = 0;
            TcgElement stolenElem = def->element;
            while (stolenCnt < wantSteal && !foe.freeEnergies.empty()) {
                TcgFreeEnergy stolen = std::move(foe.freeEnergies.back());
                foe.freeEnergies.pop_back();
                stolen.spent = false;
                stolenElem = stolen.element;
                owner.freeEnergies.push_back(std::move(stolen));
                ++stolenCnt;
            }
            if (stolenCnt > 0) {
                TcgVisualEvent stealEv;
                stealEv.kind = TcgVisualEventKind::AddFreeEnergy;
                stealEv.playerIdx = trapOwner;
                stealEv.srcSlot = -1;
                stealEv.dstPlayerIdx = trapOwner;
                stealEv.dstSlot = -1;
                stealEv.amount = stolenCnt;
                stealEv.cardKind = TcgCardKind::Energy;
                stealEv.element = stolenElem;
                pushVisualEvent(stealEv);
            }
            foe.hp -= def->effectParam;
            recordDamageStat(trapOwner, def->effectParam);
            if (def->effectParam > 0) {
                TcgVisualEvent dmgEv;
                dmgEv.kind = TcgVisualEventKind::PlayerDamaged;
                dmgEv.playerIdx = trapOwner;
                dmgEv.srcSlot = trapSlot;
                dmgEv.dstPlayerIdx = 1 - trapOwner;
                dmgEv.dstSlot = -1;
                dmgEv.amount = def->effectParam;
                dmgEv.cardKind = def->kind;
                dmgEv.element = def->element;
                dmgEv.cardId = trapInst.cardId;
                dmgEv.foil = trapInst.foil;
                dmgEv.fullArt = trapInst.fullArt;
                pushVisualEvent(dmgEv);
            }
            pushLog(def->name + tcgText(": roubou ") + std::to_string(stolenCnt) + tcgText(" Energia(s) livre(s) e causou ") +
                    std::to_string(def->effectParam) + tcgText(" PV!"), trapOwner, true);
            checkGameOver();
            break;
        }
        default:
            break;
    }
    return cancelsAttack;
}

bool TcgEngine::openTrapWindowOrContinue(int defenderIdx, TcgTrapTrigger trigger, int sourcePlayer,
                                         int attackerSlot, int defenderSlot, int summonedSlot,
                                         const std::string& summary) {
    if (pendingOpensTrapOverride_ == 0) return false;
    auto eligible = findEligibleTraps(defenderIdx, trigger);
    if (eligible.empty() && pendingOpensTrapOverride_ == 1) {
        const auto& defP = players_[static_cast<size_t>(defenderIdx)];
        for (int i = 0; i < 3; ++i) {
            if (defP.traps[static_cast<size_t>(i)].has_value()) {
                eligible.push_back(i);
            }
        }
    }
    if (eligible.empty()) return false;

    trapPrompt_.active = true;
    trapPrompt_.trapOwner = defenderIdx;
    trapPrompt_.trigger = trigger;
    trapPrompt_.eligibleTrapSlots = eligible;
    trapPrompt_.sourcePlayer = sourcePlayer;
    trapPrompt_.attackerSlot = attackerSlot;
    trapPrompt_.defenderSlot = defenderSlot;
    trapPrompt_.summonedSlot = summonedSlot;
    trapPrompt_.eventSummary = summary;

    // For Human (player 0) or ANY player in PvP mode: ALWAYS pause and let the player explicitly choose Activate vs Keep!
    if (pvpMode_ || defenderIdx == 0) {
        pushLog(tcgText("⚡ Armadilha pronta para ativar! Escolha ativar ou guardar."), defenderIdx, true);
        return true;
    }

    // For AI (player 1): AI evaluates whether to activate one of its eligible traps or hold them
    int chosen = -1;
    for (int slot : eligible) {
        if (decideAiShouldActivateTrap(slot)) {
            chosen = slot;
            break;
        }
    }
    respondToTrapPrompt(chosen >= 0, chosen);
    return false;
}

bool TcgEngine::respondToTrapPrompt(bool activate, int chosenTrapSlot) {
    if (!trapPrompt_.active) return false;
    const TcgPendingTrapPrompt snap = trapPrompt_;
    bool attackNegated = false;

    if (activate) {
        int slot = chosenTrapSlot;
        if (slot < 0 || std::find(snap.eligibleTrapSlots.begin(), snap.eligibleTrapSlots.end(), slot) == snap.eligibleTrapSlots.end()) {
            slot = snap.eligibleTrapSlots.front();
        }
        attackNegated = executeTrapEffect(snap.trapOwner, slot);
    } else if (!pvpMode_ && snap.trapOwner == 0) {
        pushLog(tcgText("Você guardou sua Armadilha para outro momento."), 0);
    }

    trapPrompt_ = TcgPendingTrapPrompt{};

    const bool hadPendingSpell = (snap.trigger == TcgTrapTrigger::OnEnemySpell && hasPendingSpell_);
    if (hadPendingSpell) {
        hasPendingSpell_ = false;
    }

    // Resume the pending action if game isn't over
    if (!gameOver_) {
        if (snap.trigger == TcgTrapTrigger::OnEnemyAttack) {
            if (!attackNegated) {
                resolveCombatAfterTraps(snap.sourcePlayer, snap.attackerSlot, snap.defenderSlot);
            }
        } else if (hadPendingSpell) {
            if (const TcgCardDef* sdef = catalog_->findCard(pendingSpellCardId_)) {
                resolveSpellEffect(pendingSpellCaster_, *sdef, pendingSpellTargetSlot_, pendingSpellSourceEnergySlot_);
            }
        }
    }
    return true;
}

bool TcgEngine::declareAttack(int playerIdx, int attackerSlot, int defenderSlot) {
    if (!canAttackTarget(playerIdx, attackerSlot, defenderSlot)) return false;
    const int oppIdx = 1 - playerIdx;
    const auto& opp = players_[static_cast<size_t>(oppIdx)];

    if (stagedTurns_ && stage_ == TurnStage::Main) advanceStage();
    const auto& attCr = *players_[static_cast<size_t>(playerIdx)].creatures[static_cast<size_t>(attackerSlot)];
    const TcgCardDef* adef = catalog_->findCard(attCr.card.cardId);
    const int atkVal = effectiveAtk(playerIdx, attackerSlot);

    TcgVisualEvent atkEv;
    atkEv.kind = TcgVisualEventKind::AttackDeclare;
    atkEv.playerIdx = playerIdx;
    atkEv.srcSlot = attackerSlot;
    atkEv.dstPlayerIdx = oppIdx;
    atkEv.dstSlot = defenderSlot;
    atkEv.amount = atkVal;
    atkEv.cardKind = TcgCardKind::Creature;
    atkEv.element = adef ? adef->element : TcgElement::Fire;
    atkEv.cardId = attCr.card.cardId;
    atkEv.foil = attCr.card.foil;
    atkEv.fullArt = attCr.card.fullArt;
    pushVisualEvent(atkEv);

    std::string targetDesc = tcgText("seus PV diretamente");
    if (defenderSlot >= 0) {
        const TcgCardDef* ddef = catalog_->findCard(opp.creatures[static_cast<size_t>(defenderSlot)]->card.cardId);
        targetDesc = ddef ? ddef->name : std::string(tcgText("sua criatura"));
    }
    const std::string summary = (adef ? adef->name : std::string(tcgText("Criatura"))) +
                                " (" + std::to_string(atkVal) + tcgText(" ATK) declarou ataque contra ") + targetDesc + "!";

    const auto eligible = findEligibleTraps(oppIdx, TcgTrapTrigger::OnEnemyAttack);
    if (!eligible.empty()) {
        openTrapWindowOrContinue(oppIdx, TcgTrapTrigger::OnEnemyAttack, playerIdx, attackerSlot, defenderSlot, -1, summary);
        return true;
    }

    resolveCombatAfterTraps(playerIdx, attackerSlot, defenderSlot);
    return true;
}

void TcgEngine::resolveCombatAfterTraps(int attackerPlayer, int attackerSlot, int defenderSlot) {
    if (gameOver_) return;
    auto& attOwner = players_[static_cast<size_t>(attackerPlayer)];
    auto& defOwner = players_[static_cast<size_t>(1 - attackerPlayer)];
    if (attackerSlot < 0 || attackerSlot >= 4 || !attOwner.creatures[static_cast<size_t>(attackerSlot)].has_value()) {
        return;
    }

    const TcgCardDef* adef = nullptr;
    TcgCardInstance attInst;
    std::string attName;
    int areaDmg = 0;
    {
        auto& initAtt = *attOwner.creatures[static_cast<size_t>(attackerSlot)];
        initAtt.attackedThisTurn = true;
        attInst = initAtt.card;
        adef = catalog_->findCard(initAtt.card.cardId);
        attName = adef ? adef->name : initAtt.card.cardId;
        if (adef && adef->effectId == TcgEffectId::OnAttackAreaDamage &&
            static_cast<int>(initAtt.attachedEnergies.size()) >= adef->effectParam2) {
            areaDmg = adef->effectParam;
        }
    }

    // OnAttackAreaDamage (Ignis: 3+ attached energies -> 600 damage to all enemy creatures!)
    if (areaDmg > 0) {
        pushLog(attName + tcgText(" disparou Sopro Rubro (") + std::to_string(areaDmg) + tcgText(" dano em área)!"), attackerPlayer, true);
        for (int i = 0; i < 4; ++i) {
            if (!defOwner.creatures[static_cast<size_t>(i)].has_value()) continue;
            auto& ec = *defOwner.creatures[static_cast<size_t>(i)];
            ec.currentHp -= areaDmg;
            TcgVisualEvent hitEv;
            hitEv.kind = TcgVisualEventKind::CombatHit;
            hitEv.playerIdx = attackerPlayer;
            hitEv.srcSlot = attackerSlot;
            hitEv.dstPlayerIdx = 1 - attackerPlayer;
            hitEv.dstSlot = i;
            hitEv.amount = areaDmg;
            hitEv.cardKind = TcgCardKind::Creature;
            hitEv.element = adef ? adef->element : TcgElement::Fire;
            hitEv.cardId = attInst.cardId;
            hitEv.foil = attInst.foil;
            hitEv.fullArt = attInst.fullArt;
            pushVisualEvent(hitEv);
            if (ec.currentHp <= 0 && !ec.shieldThisTurn) {
                destroyCreature(1 - attackerPlayer, i, attackerPlayer, attackerSlot);
            } else if (ec.currentHp <= 0) {
                ec.currentHp = 100;
            }
        }
    }

    // Re-check attacker liveness after area-damage OnDeath triggers (e.g., OnDeathDamageAttacker killing Ignis!)
    if (gameOver_ || !attOwner.creatures[static_cast<size_t>(attackerSlot)].has_value()) {
        checkGameOver();
        return;
    }
    auto& attCr = *attOwner.creatures[static_cast<size_t>(attackerSlot)];

    // Lifesteal heal on attack (Vampiro Nobre, Morcego das Criptas, Martelo da Alvorada)
    int lifestealHeal = 0;
    if (adef && (adef->keywords & kKwLifesteal)) {
        lifestealHeal += std::max(200, adef->effectParam);
    }
    for (const auto& eq : attCr.equipments) {
        const TcgCardDef* edef = catalog_->findCard(eq.cardId);
        if (edef && edef->effectId == TcgEffectId::EquipGrantLifesteal) {
            lifestealHeal += edef->effectParam;
        }
    }
    if (lifestealHeal > 0) {
        const int prevHp = attOwner.hp;
        attOwner.hp = std::min(attOwner.maxHp, attOwner.hp + lifestealHeal);
        const int healed = attOwner.hp - prevHp;
        if (healed > 0) {
            TcgVisualEvent healEv;
            healEv.kind = TcgVisualEventKind::PlayerHealed;
            healEv.playerIdx = attackerPlayer;
            healEv.srcSlot = attackerSlot;
            healEv.dstPlayerIdx = attackerPlayer;
            healEv.dstSlot = -1;
            healEv.amount = healed;
            healEv.cardKind = TcgCardKind::Creature;
            healEv.element = adef ? adef->element : TcgElement::Fire;
            healEv.cardId = attInst.cardId;
            healEv.foil = attInst.foil;
            healEv.fullArt = attInst.fullArt;
            pushVisualEvent(healEv);
        }
    }

    int atkDmg = effectiveAtk(attackerPlayer, attackerSlot);
    const uint32_t attKw = effectiveKeywords(attackerPlayer, attackerSlot);

    // Direct PV attack (or defender died from Ignis area blast and Perfurar carries through)
    if (defenderSlot < 0 || !defOwner.creatures[static_cast<size_t>(defenderSlot)].has_value()) {
        if (defenderSlot >= 0 && !(attKw & kKwPierce)) {
            return; // Defender already wiped by area damage
        }
        defOwner.hp -= atkDmg;
        recordDamageStat(attackerPlayer, atkDmg);
        TcgVisualEvent dmgEv;
        dmgEv.kind = TcgVisualEventKind::PlayerDamaged;
        dmgEv.playerIdx = attackerPlayer;
        dmgEv.srcSlot = attackerSlot;
        dmgEv.dstPlayerIdx = 1 - attackerPlayer;
        dmgEv.dstSlot = -1;
        dmgEv.amount = atkDmg;
        dmgEv.cardKind = TcgCardKind::Creature;
        dmgEv.element = adef ? adef->element : TcgElement::Fire;
        dmgEv.cardId = attInst.cardId;
        dmgEv.foil = attInst.foil;
        dmgEv.fullArt = attInst.fullArt;
        pushVisualEvent(dmgEv);
        pushLog(attName + tcgText(" atacou diretamente ") + defOwner.name + tcgText(" por ") + std::to_string(atkDmg) + tcgText(" de dano!"), attackerPlayer, true);
        checkGameOver();
        return;
    }

    // Simultaneous Creature-vs-Creature Combat!
    auto& defCr = *defOwner.creatures[static_cast<size_t>(defenderSlot)];
    const TcgCardDef* ddef = catalog_->findCard(defCr.card.cardId);
    const std::string defName = ddef ? ddef->name : defCr.card.cardId;

    if (adef && adef->effectId == TcgEffectId::BonusVsEnergized &&
        static_cast<int>(defCr.attachedEnergies.size()) >= adef->effectParam2) {
        atkDmg += adef->effectParam;
    }
    if (adef && adef->effectId == TcgEffectId::OnCombatFreeze && defCr.frozenTurns > 0) {
        atkDmg += 400;
    }

    const int defRawAtk = effectiveAtk(1 - attackerPlayer, defenderSlot);
    const int atkToDef = std::max(0, atkDmg - effectiveDamageReduction(1 - attackerPlayer, defenderSlot));
    const int defToAtk = std::max(0, defRawAtk - effectiveDamageReduction(attackerPlayer, attackerSlot));

    // Perfurar excess damage calculation before clamping HP
    int pierceExcess = 0;
    if ((attKw & kKwPierce) && atkToDef > defCr.currentHp) {
        pierceExcess = atkToDef - defCr.currentHp;
    }

    defCr.currentHp -= atkToDef;
    attCr.currentHp -= defToAtk;

    if (defCr.currentHp <= 0 && defCr.shieldThisTurn) defCr.currentHp = 100;
    if (attCr.currentHp <= 0 && attCr.shieldThisTurn) attCr.currentHp = 100;

    {
        TcgVisualEvent hitEv;
        hitEv.kind = TcgVisualEventKind::CombatHit;
        hitEv.playerIdx = attackerPlayer;
        hitEv.srcSlot = attackerSlot;
        hitEv.dstPlayerIdx = 1 - attackerPlayer;
        hitEv.dstSlot = defenderSlot;
        hitEv.amount = atkToDef;
        hitEv.cardKind = TcgCardKind::Creature;
        hitEv.element = adef ? adef->element : TcgElement::Fire;
        hitEv.cardId = attInst.cardId;
        hitEv.foil = attInst.foil;
        hitEv.fullArt = attInst.fullArt;
        pushVisualEvent(hitEv);
    }
    if (defToAtk > 0) {
        TcgVisualEvent counterEv;
        counterEv.kind = TcgVisualEventKind::CombatHit;
        counterEv.playerIdx = 1 - attackerPlayer;
        counterEv.srcSlot = defenderSlot;
        counterEv.dstPlayerIdx = attackerPlayer;
        counterEv.dstSlot = attackerSlot;
        counterEv.amount = defToAtk;
        counterEv.cardKind = TcgCardKind::Creature;
        counterEv.element = ddef ? ddef->element : TcgElement::Fire;
        counterEv.cardId = defCr.card.cardId;
        counterEv.foil = defCr.card.foil;
        counterEv.fullArt = defCr.card.fullArt;
        pushVisualEvent(counterEv);
    }

    pushLog(attName + " (" + std::to_string(atkToDef) + tcgText(") bateu em ") + defName +
            tcgText(" (contra-dano ") + std::to_string(defToAtk) + ")!", attackerPlayer, true);

    if (pierceExcess > 0) {
        defOwner.hp -= pierceExcess;
        recordDamageStat(attackerPlayer, pierceExcess);
        TcgVisualEvent dmgEv;
        dmgEv.kind = TcgVisualEventKind::PlayerDamaged;
        dmgEv.playerIdx = attackerPlayer;
        dmgEv.srcSlot = attackerSlot;
        dmgEv.dstPlayerIdx = 1 - attackerPlayer;
        dmgEv.dstSlot = -1;
        dmgEv.amount = pierceExcess;
        dmgEv.cardKind = TcgCardKind::Creature;
        dmgEv.element = adef ? adef->element : TcgElement::Fire;
        dmgEv.cardId = attInst.cardId;
        dmgEv.foil = attInst.foil;
        dmgEv.fullArt = attInst.fullArt;
        pushVisualEvent(dmgEv);
        pushLog(tcgText("Perfurar! ") + std::to_string(pierceExcess) + tcgText(" de dano excedente nos PV de ") + defOwner.name + "!", attackerPlayer, true);
    }

    // Combat freeze triggers (Glacius, Alabarda de Cristal)
    auto freezeHitTurns = [&](const TcgFieldCreature& c, const TcgCardDef* cd) -> int {
        int turns = 0;
        if (cd && cd->effectId == TcgEffectId::OnCombatFreeze) {
            turns = std::max(turns, std::max(1, cd->effectParam));
        }
        for (const auto& eq : c.equipments) {
            const TcgCardDef* ed = catalog_->findCard(eq.cardId);
            if (ed && ed->effectId == TcgEffectId::EquipGrantFreezeOnHit) {
                turns = std::max(turns, std::max(1, ed->effectParam));
            }
        }
        return turns;
    };
    const int attFreezeTurns = freezeHitTurns(attCr, adef);
    const int defFreezeTurns = freezeHitTurns(defCr, ddef);
    const bool defDies = (defCr.currentHp <= 0);
    const bool attDies = (attCr.currentHp <= 0);

    if (attFreezeTurns > 0 && !defDies) applyFreeze(1 - attackerPlayer, defenderSlot, attFreezeTurns);
    if (defFreezeTurns > 0 && !attDies) applyFreeze(attackerPlayer, attackerSlot, defFreezeTurns);

    if (defDies) {
        destroyCreature(1 - attackerPlayer, defenderSlot, attackerPlayer, attDies ? -1 : attackerSlot);
    }
    if (attDies) {
        destroyCreature(attackerPlayer, attackerSlot, 1 - attackerPlayer, defDies ? -1 : defenderSlot);
    }

    checkGameOver();
}

void TcgEngine::startTurn(int playerIdx) {
    if (gameOver_) return;
    stage_ = TurnStage::Main;
    activePlayer_ = playerIdx;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    auto& opp = players_[static_cast<size_t>(1 - playerIdx)];

    TcgVisualEvent turnEv;
    turnEv.kind = TcgVisualEventKind::TurnStarted;
    turnEv.playerIdx = activePlayer_;
    turnEv.dstPlayerIdx = activePlayer_;
    turnEv.amount = turnNumber_;
    pushVisualEvent(turnEv);

    // Refresh free field energies & turn flags
    for (auto& fe : p.freeEnergies) fe.spent = false;
    p.energyPlaysUsedThisTurn = 0;
    p.creatureSummonsThisTurn = 0;

    for (auto& opt : p.creatures) {
        if (!opt.has_value()) continue;
        opt->summonedThisTurn = false;
        opt->attackedThisTurn = false;
        opt->usedAbilityThisTurn = false;
        opt->tempAtkBonus = 0;
        opt->shieldThisTurn = false;
    }

    // Active Field start-of-turn triggers
    if (p.fieldCard.has_value()) {
        if (const TcgCardDef* fdef = catalog_->findCard(p.fieldCard->cardId)) {
            if (fdef->effectId == TcgEffectId::FieldLightCathedral) {
                const int prevHp = p.hp;
                p.hp = std::min(p.maxHp, p.hp + fdef->effectParam2);
                const int healed = p.hp - prevHp;
                if (healed > 0) {
                    TcgVisualEvent healEv;
                    healEv.kind = TcgVisualEventKind::PlayerHealed;
                    healEv.playerIdx = playerIdx;
                    healEv.srcSlot = -1;
                    healEv.dstPlayerIdx = playerIdx;
                    healEv.dstSlot = -1;
                    healEv.amount = healed;
                    healEv.cardKind = fdef->kind;
                    healEv.element = fdef->element;
                    healEv.cardId = p.fieldCard->cardId;
                    healEv.foil = p.fieldCard->foil;
                    healEv.fullArt = p.fieldCard->fullArt;
                    pushVisualEvent(healEv);
                }
                pushLog(tcgText("Catedral da Aurora: +") + std::to_string(fdef->effectParam2) + tcgText(" PV!"), playerIdx);
            } else if (fdef->effectId == TcgEffectId::FieldNatureGrove) {
                for (auto& opt : p.creatures) {
                    if (opt.has_value()) {
                        opt->currentHp = std::min(opt->maxHp, opt->currentHp + fdef->effectParam2);
                    }
                }
            }
        }
    }
    if (opp.fieldCard.has_value()) {
        if (const TcgCardDef* fdef = catalog_->findCard(opp.fieldCard->cardId)) {
            if (fdef->effectId == TcgEffectId::FieldShadowCrypt) {
                p.hp -= fdef->effectParam2;
                recordDamageStat(1 - playerIdx, fdef->effectParam2);
                if (fdef->effectParam2 > 0) {
                    TcgVisualEvent dmgEv;
                    dmgEv.kind = TcgVisualEventKind::PlayerDamaged;
                    dmgEv.playerIdx = 1 - playerIdx;
                    dmgEv.srcSlot = -1;
                    dmgEv.dstPlayerIdx = playerIdx;
                    dmgEv.dstSlot = -1;
                    dmgEv.amount = fdef->effectParam2;
                    dmgEv.cardKind = fdef->kind;
                    dmgEv.element = fdef->element;
                    dmgEv.cardId = opp.fieldCard->cardId;
                    dmgEv.foil = opp.fieldCard->foil;
                    dmgEv.fullArt = opp.fieldCard->fullArt;
                    pushVisualEvent(dmgEv);
                }
                pushLog(tcgText("Cripta das Sombras drenou ") + std::to_string(fdef->effectParam2) + tcgText(" PV de ") + p.name + "!", 1 - playerIdx);
                checkGameOver();
                if (gameOver_) return;
            }
        }
    }

    // Draw 1 card at start of turn
    drawCard(playerIdx, true);
    if (!gameOver_) {
        pushLog(tcgText("Turno ") + std::to_string(turnNumber_) + tcgText(" — Vez de ") + p.name + ".", playerIdx);
    }
}

bool TcgEngine::endTurn(int playerIdx) {
    if (!active_ || gameOver_ || trapPrompt_.active || activePlayer_ != playerIdx) return false;
    auto& p = players_[static_cast<size_t>(playerIdx)];
    auto& opp = players_[static_cast<size_t>(1 - playerIdx)];

    // End-of-turn creature triggers & thaw frozen creatures
    for (int i = 0; i < 4; ++i) {
        if (!p.creatures[static_cast<size_t>(i)].has_value()) continue;
        auto& cr = *p.creatures[static_cast<size_t>(i)];
        const TcgCardDef* def = catalog_->findCard(cr.card.cardId);
        if (def && static_cast<int>(cr.attachedEnergies.size()) >= std::max(1, def->effectParam2)) {
            if (def->effectId == TcgEffectId::OnTurnEndHealAlly) {
                int injuredSlot = -1;
                int maxMissing = 0;
                for (int j = 0; j < 4; ++j) {
                    if (!p.creatures[static_cast<size_t>(j)].has_value()) continue;
                    const int miss = p.creatures[static_cast<size_t>(j)]->maxHp - p.creatures[static_cast<size_t>(j)]->currentHp;
                    if (miss > maxMissing) { maxMissing = miss; injuredSlot = j; }
                }
                if (injuredSlot >= 0) {
                    auto& ally = *p.creatures[static_cast<size_t>(injuredSlot)];
                    ally.currentHp = std::min(ally.maxHp, ally.currentHp + def->effectParam);
                    pushLog(def->name + tcgText(" curou +") + std::to_string(def->effectParam) + tcgText(" HP de um aliado."), playerIdx);
                }
            } else if (def->effectId == TcgEffectId::OnTurnEndBurnOpponent) {
                opp.hp -= def->effectParam;
                recordDamageStat(playerIdx, def->effectParam);
                if (def->effectParam > 0) {
                    TcgVisualEvent dmgEv;
                    dmgEv.kind = TcgVisualEventKind::PlayerDamaged;
                    dmgEv.playerIdx = playerIdx;
                    dmgEv.srcSlot = i;
                    dmgEv.dstPlayerIdx = 1 - playerIdx;
                    dmgEv.dstSlot = -1;
                    dmgEv.amount = def->effectParam;
                    dmgEv.cardKind = def->kind;
                    dmgEv.element = def->element;
                    dmgEv.cardId = cr.card.cardId;
                    dmgEv.foil = cr.card.foil;
                    dmgEv.fullArt = cr.card.fullArt;
                    pushVisualEvent(dmgEv);
                }
                pushLog(def->name + tcgText(" causou ") + std::to_string(def->effectParam) + tcgText(" PV de queimadura!"), playerIdx);
                checkGameOver();
                if (gameOver_) return true;
            }
        }
        if (cr.frozenTurns > 0) cr.frozenTurns -= 1;
        cr.tempAtkBonus = 0;
    }

    const int nextPlayer = 1 - playerIdx;
    if (nextPlayer == 0) {
        turnNumber_ += 1;
        stats_.turnsPlayed = turnNumber_;
    }
    startTurn(nextPlayer);
    return true;
}

void TcgEngine::concede(int playerIdx) {
    if (!active_ || gameOver_ || playerIdx < 0 || playerIdx > 1) return;
    gameOver_ = true;
    winner_ = 1 - playerIdx;
    trapPrompt_ = TcgPendingTrapPrompt{};
    hasPendingSpell_ = false;
    pushLog(players_[static_cast<size_t>(playerIdx)].name + tcgText(" rendeu-se."), playerIdx, true);
}

bool TcgEngine::applyNetAction(const TcgNetAction& act) {
    if (!active_ || gameOver_ || act.actor < 0 || act.actor > 1) return false;

    auto parseVariantKey = [](const std::string& raw) -> TcgCardVariantKey {
        if (raw.empty() || raw == kHiddenCardId) return {kHiddenCardId, false, false};
        const size_t sep = raw.find('@');
        const std::string cid = raw.substr(0, sep);
        const std::string var = (sep == std::string::npos) ? std::string{} : raw.substr(sep + 1);
        return {cid, var == "foil", var == "fullart"};
    };

    if (!act.draws.empty()) {
        size_t popOffset[2] = {0, 0};
        for (const auto& dr : act.draws) {
            if (dr.playerIdx < 0 || dr.playerIdx > 1) continue;
            auto& dk = players_[static_cast<size_t>(dr.playerIdx)].deck;
            const size_t off = popOffset[dr.playerIdx]++;
            if (off < dk.size()) {
                const auto vk = parseVariantKey(dr.cardKey);
                auto& inst = dk[dk.size() - 1 - off];
                inst.cardId = vk.cardId;
                inst.foil = vk.foil;
                inst.fullArt = vk.fullArt;
            }
        }
    }

    const int prevOverride = pendingOpensTrapOverride_;
    pendingOpensTrapOverride_ = act.opensTrapOverride;
    struct RestoreOverride {
        int& ref;
        int prev;
        ~RestoreOverride() { ref = prev; }
    } restoreOverride{pendingOpensTrapOverride_, prevOverride};

    if (act.kind == "concede") {
        concede(act.actor);
        return true;
    }
    if (act.kind == "trap_resp") {
        if (!trapPrompt_.active || trapPrompt_.trapOwner != act.actor) return false;
        if (act.a != 0 && !act.revealedCardKey.empty() && act.b >= 0 && act.b < 3) {
            auto& tr = players_[static_cast<size_t>(act.actor)].traps[static_cast<size_t>(act.b)];
            if (tr.has_value()) {
                const auto vk = parseVariantKey(act.revealedCardKey);
                tr->cardId = vk.cardId;
                tr->foil = vk.foil;
                tr->fullArt = vk.fullArt;
                auto refreshed = findEligibleTraps(trapPrompt_.trapOwner, trapPrompt_.trigger);
                if (!refreshed.empty()) {
                    trapPrompt_.eligibleTrapSlots = std::move(refreshed);
                }
            }
        }
        return respondToTrapPrompt(act.a != 0, act.b);
    }
    if (trapPrompt_.active || activePlayer_ != act.actor) return false;

    if (!act.revealedCardKey.empty() && act.a >= 0) {
        auto& hand = players_[static_cast<size_t>(act.actor)].hand;
        if (act.a < static_cast<int>(hand.size()) &&
            (act.kind == "energy_free" || act.kind == "energy_attach" || act.kind == "summon" ||
             act.kind == "equip" || act.kind == "field" || act.kind == "trap_set" || act.kind == "spell")) {
            const auto vk = parseVariantKey(act.revealedCardKey);
            hand[static_cast<size_t>(act.a)].cardId = vk.cardId;
            hand[static_cast<size_t>(act.a)].foil = vk.foil;
            hand[static_cast<size_t>(act.a)].fullArt = vk.fullArt;
        }
    }

    if (act.kind == "trap_set" && act.a >= 0) {
        const auto& hand = players_[static_cast<size_t>(act.actor)].hand;
        if (act.a < static_cast<int>(hand.size()) && hand[static_cast<size_t>(act.a)].cardId == kHiddenCardId) {
            return setHiddenOpponentTrap(act.actor, act.a, act.b, act.spentFreeMask);
        }
    }

    if (act.kind == "energy_free")   return playEnergyToFreeReserve(act.actor, act.a);
    if (act.kind == "energy_attach") return playEnergyAttachToCreature(act.actor, act.a, act.b);
    if (act.kind == "summon")        return summonCreature(act.actor, act.a, act.b, act.c);
    if (act.kind == "equip")         return playEquipment(act.actor, act.a, act.b);
    if (act.kind == "field")         return playFieldCard(act.actor, act.a);
    if (act.kind == "trap_set")      return setTrap(act.actor, act.a, act.b);
    if (act.kind == "spell")         return playSpell(act.actor, act.a, act.b, act.c);
    if (act.kind == "ability")       return activateCreatureAbility(act.actor, act.a);
    if (act.kind == "attack")        return declareAttack(act.actor, act.a, act.b);
    if (act.kind == "advance_stage") {
        if (!stagedTurns_ || stage_ == TurnStage::Final) return false;
        advanceStage();
        return true;
    }
    if (act.kind == "end_turn") {
        if (stagedTurns_ && stage_ != TurnStage::Final) return false;
        return endTurn(act.actor);
    }
    return false;
}

void TcgEngine::recordDamageStat(int dealerIdx, int dmg) {
    if (dmg <= 0 || dealerIdx < 0 || dealerIdx > 1) return;
    stats_.damageDealtByPlayer[static_cast<size_t>(dealerIdx)] += dmg;
    if (dealerIdx == 0) stats_.damageDealtByHuman += dmg;
}

void TcgEngine::recordKillStat(int killerIdx, int victimOwnerIdx) {
    if (killerIdx < 0 || killerIdx > 1 || killerIdx == victimOwnerIdx) return;
    stats_.creaturesDestroyedByPlayer[static_cast<size_t>(killerIdx)] += 1;
    if (killerIdx == 0 && victimOwnerIdx == 1) stats_.creaturesDestroyedByHuman += 1;
}

void TcgEngine::recordTrapStat(int trapOwner) {
    if (trapOwner < 0 || trapOwner > 1) return;
    stats_.trapsActivatedByPlayer[static_cast<size_t>(trapOwner)] += 1;
    if (trapOwner == 0) stats_.trapsActivatedByHuman += 1;
}

void TcgEngine::checkGameOver() {
    if (gameOver_) return;
    if (players_[1].hp <= 0) {
        players_[1].hp = 0;
        gameOver_ = true;
        winner_ = 0;
        trapPrompt_ = TcgPendingTrapPrompt{};
        hasPendingSpell_ = false;
        if (pvpMode_) {
            pushLog(players_[0].name + tcgText(" venceu o duelo!"), 0, true);
        } else {
            pushLog(tcgText("VITÓRIA! Você derrotou ") + players_[1].name + "!", 0, true);
        }
    } else if (players_[0].hp <= 0) {
        players_[0].hp = 0;
        gameOver_ = true;
        winner_ = 1;
        trapPrompt_ = TcgPendingTrapPrompt{};
        hasPendingSpell_ = false;
        if (pvpMode_) {
            pushLog(players_[1].name + tcgText(" venceu o duelo!"), 1, true);
        } else {
            pushLog(tcgText("DERROTA! ") + players_[1].name + tcgText(" venceu o duelo."), 1, true);
        }
    }
}

bool TcgEngine::stepAiAction() {
    if (!active_ || gameOver_ || pvpMode_ || trapPrompt_.active || activePlayer_ != 1) return false;
    const auto& ai = players_[1];
    const auto& hum = players_[0];

    // 1. Summon a Cost-0 Base creature early ONLY when board is empty and we have no higher-cost creature
    //    playable this turn (even after playing an Energy to Free Reserve), so we don't waste our 1 summon/turn!
    if (findFirstEmptyCreatureSlot(1) >= 0 && !hasAnyFriendlyCreature(1) && ai.creatureSummonsThisTurn == 0) {
        const int maxFreeIfPlayEnergy = readyFreeEnergyCount(1) + (canPlayEnergyThisTurn(1) ? 1 : 0);
        bool hasBetterCreature = false;
        for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
            const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
            if (d && d->kind == TcgCardKind::Creature && d->cost >= 1 && d->cost <= maxFreeIfPlayEnergy) {
                hasBetterCreature = true;
                break;
            }
        }
        if (!hasBetterCreature) {
            int bestIdx = -1;
            int bestAtk = -1;
            for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
                const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
                if (d && d->kind == TcgCardKind::Creature && d->cost == 0 && canPlayCardFromHand(1, i)) {
                    if (d->atk > bestAtk) { bestAtk = d->atk; bestIdx = i; }
                }
            }
            if (bestIdx >= 0) {
                return summonCreature(1, bestIdx);
            }
        }
    }

    // 2. Play 1 Energy per turn: decide Attach to un-energized creature vs Free Field Reserve!
    if (canPlayEnergyThisTurn(1)) {
        int energyHandIdx = -1;
        for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
            const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
            if (d && d->kind == TcgCardKind::Energy) { energyHandIdx = i; break; }
        }
        if (energyHandIdx >= 0) {
            // Check if any creature on board has 0 attached energies (needs 1 to attack!)
            int needySlot = -1;
            int bestNeedyAtk = -1;
            for (int s = 0; s < 4; ++s) {
                if (ai.creatures[static_cast<size_t>(s)].has_value() &&
                    ai.creatures[static_cast<size_t>(s)]->attachedEnergies.empty()) {
                    const int a = effectiveAtk(1, s);
                    if (a > bestNeedyAtk) { bestNeedyAtk = a; needySlot = s; }
                }
            }
            // Check if AI has expensive cards in hand that need more Free Reserve
            bool needsMoreReserve = false;
            for (const auto& h : ai.hand) {
                const TcgCardDef* d = catalog_->findCard(h.cardId);
                if (d && d->kind != TcgCardKind::Energy && d->cost > static_cast<int>(ai.freeEnergies.size())) {
                    needsMoreReserve = true;
                    break;
                }
            }
            // Balance: energize a creature first if we have one without energy and either already have 2+ free energies or only 1 creature
            const bool attachNow = (needySlot >= 0) &&
                                   (!needsMoreReserve || static_cast<int>(ai.freeEnergies.size()) >= 2 || aiTier_ == TcgAiTier::Apprentice);
            if (attachNow) {
                return playEnergyAttachToCreature(1, energyHandIdx, needySlot);
            }
            if (aiTier_ == TcgAiTier::Grandmaster && !needsMoreReserve && static_cast<int>(ai.freeEnergies.size()) >= 3) {
                for (int s = 0; s < 4; ++s) {
                    if (!ai.creatures[static_cast<size_t>(s)].has_value()) continue;
                    const TcgCardDef* cd = catalog_->findCard(ai.creatures[static_cast<size_t>(s)]->card.cardId);
                    if (!cd) continue;
                    const int att = static_cast<int>(ai.creatures[static_cast<size_t>(s)]->attachedEnergies.size());
                    if ((cd->effectId == TcgEffectId::OnAttackAreaDamage && att < cd->effectParam2) ||
                        cd->effectId == TcgEffectId::DoubleElementEnergy ||
                        cd->effectId == TcgEffectId::OnAttachEnergyBuffAtk ||
                        (cd->effectId == TcgEffectId::StealthIfAttached && att < cd->effectParam)) {
                        return playEnergyAttachToCreature(1, energyHandIdx, s);
                    }
                }
            }
            return playEnergyToFreeReserve(1, energyHandIdx);
        }
    }

    // 3. Play Field card if affordable and none active yet — EXCEPT when the AI has an empty
    //    creature board and an affordable creature in hand (develop board first so Order II/IV
    //    duelists like Lyra/Aurelia don't pass multiple turns empty-boarded after playing a Field).
    bool deferFieldForCreature = false;
    if (!ai.fieldCard.has_value() && !hasAnyFriendlyCreature(1) && findFirstEmptyCreatureSlot(1) >= 0) {
        for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
            const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
            if (d && d->kind == TcgCardKind::Creature && canPlayCardFromHand(1, i)) {
                deferFieldForCreature = true;
                break;
            }
        }
    }
    if (!ai.fieldCard.has_value() && !deferFieldForCreature) {
        for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
            const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
            if (d && d->kind == TcgCardKind::Field && canPlayCardFromHand(1, i)) {
                return playFieldCard(1, i);
            }
        }
    }

    // 4. Summon highest-cost affordable creature
    if (findFirstEmptyCreatureSlot(1) >= 0) {
        int bestIdx = -1;
        int bestScore = -1;
        for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
            const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
            if (d && d->kind == TcgCardKind::Creature && canPlayCardFromHand(1, i)) {
                const int sc = d->atk + d->hp + d->cost * 300;
                if (sc > bestScore) { bestScore = sc; bestIdx = i; }
            }
        }
        if (bestIdx >= 0) {
            return summonCreature(1, bestIdx);
        }
    }

    // 4b. Play deferred Field card if still affordable after developing a creature
    if (!ai.fieldCard.has_value() && deferFieldForCreature) {
        for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
            const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
            if (d && d->kind == TcgCardKind::Field && canPlayCardFromHand(1, i)) {
                return playFieldCard(1, i);
            }
        }
    }

    // 5. Play Equipment on strongest eligible creature
    for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
        const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
        if (!d || d->kind != TcgCardKind::Equipment) continue;
        int bestSlot = -1;
        int bestAtk = -1;
        for (int s = 0; s < 4; ++s) {
            if (canEquipOnCreature(1, i, s)) {
                const int a = effectiveAtk(1, s);
                if (a > bestAtk) { bestAtk = a; bestSlot = s; }
            }
        }
        if (bestSlot >= 0) {
            return playEquipment(1, i, bestSlot);
        }
    }

    // 6. Cast affordable Spells
    for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
        const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
        if (!d || d->kind != TcgCardKind::Spell || !canPlayCardFromHand(1, i)) continue;
        int target = -1;
        if (d->effectId == TcgEffectId::SpellTransferEnergy) {
            // Transfer energy to a friendly creature with 0 energies (or strongest)
            for (int s = 0; s < 4; ++s) {
                if (ai.creatures[static_cast<size_t>(s)].has_value() &&
                    ai.creatures[static_cast<size_t>(s)]->attachedEnergies.empty()) {
                    target = s;
                    break;
                }
            }
            if (target < 0) continue; // Don't waste transfer spell if all creatures are already energized
        } else if (d->effectId == TcgEffectId::SpellDamageCreature || d->effectId == TcgEffectId::SpellFreezeEnemy) {
            int bestVal = -1;
            for (int s = 0; s < 4; ++s) {
                if (hum.creatures[static_cast<size_t>(s)].has_value()) {
                    const int v = effectiveAtk(0, s);
                    if (v > bestVal) { bestVal = v; target = s; }
                }
            }
        } else if (d->effectId == TcgEffectId::SpellHealCreature) {
            int bestMiss = 0;
            for (int s = 0; s < 4; ++s) {
                if (ai.creatures[static_cast<size_t>(s)].has_value()) {
                    const int m = ai.creatures[static_cast<size_t>(s)]->maxHp - ai.creatures[static_cast<size_t>(s)]->currentHp;
                    if (m > bestMiss) { bestMiss = m; target = s; }
                }
            }
            if (target < 0) continue;
        } else if (d->effectId == TcgEffectId::SpellBuffCreature) {
            for (int s = 0; s < 4; ++s) {
                if (ai.creatures[static_cast<size_t>(s)].has_value()) { target = s; break; }
            }
        } else if (d->effectId == TcgEffectId::SpellDestroyWeakCreature) {
            int bestVal = -1;
            for (int s = 0; s < 4; ++s) {
                if (hum.creatures[static_cast<size_t>(s)].has_value() &&
                    hum.creatures[static_cast<size_t>(s)]->currentHp <= d->effectParam) {
                    const int v = effectiveAtk(0, s);
                    if (v > bestVal) { bestVal = v; target = s; }
                }
            }
            if (target < 0) continue;
        } else if (aiTier_ == TcgAiTier::Grandmaster && d->effectId == TcgEffectId::SpellDamageAllEnemies) {
            if (!hasAnyEnemyCreature(1)) continue;
        } else if (aiTier_ == TcgAiTier::Grandmaster && d->effectId == TcgEffectId::SpellReviveCreature) {
            if (findFirstEmptyCreatureSlot(1) < 0) continue;
            bool hasRevivable = false;
            for (const auto& g : ai.graveyard) {
                const TcgCardDef* gd = catalog_->findCard(g.cardId);
                if (gd && gd->kind == TcgCardKind::Creature && gd->cost <= d->effectParam) { hasRevivable = true; break; }
            }
            if (!hasRevivable) continue;
        }
        return playSpell(1, i, target);
    }

    // 7. Set face-down Trap if affordable
    if (findFirstEmptyTrapSlot(1) >= 0) {
        for (int i = 0; i < static_cast<int>(ai.hand.size()); ++i) {
            const TcgCardDef* d = catalog_->findCard(ai.hand[static_cast<size_t>(i)].cardId);
            if (d && d->kind == TcgCardKind::Trap && canPlayCardFromHand(1, i)) {
                return setTrap(1, i);
            }
        }
    }

    // 8. Activate creature draw abilities
    for (int s = 0; s < 4; ++s) {
        if (canActivateCreatureAbility(1, s)) {
            return activateCreatureAbility(1, s);
        }
    }

    // 9. Declare Attacks with ready creatures!
    for (int s = 0; s < 4; ++s) {
        if (!canCreatureAttack(1, s)) continue;
        const int myAtk = effectiveAtk(1, s);
        const int myHp = ai.creatures[static_cast<size_t>(s)]->currentHp;

        if (canAttackDirect(1, s)) {
            return declareAttack(1, s, -1);
        }

        // Pick best human creature to attack
        int bestTarget = -1;
        int bestScore = -100000;
        for (int t = 0; t < 4; ++t) {
            if (!hum.creatures[static_cast<size_t>(t)].has_value()) continue;
            if (!canAttackTarget(1, s, t)) continue;
            const int hHp = hum.creatures[static_cast<size_t>(t)]->currentHp;
            const int hAtk = effectiveAtk(0, t);
            const bool kills = (myAtk >= hHp);
            const bool survives = (myHp > hAtk);
            int sc = 0;
            if (kills && survives) sc = 5000 + hAtk;
            else if (kills)        sc = 2500 + hAtk - myAtk;
            else if (survives)     sc = 1200 + myAtk;
            else                   sc = (aiTier_ == TcgAiTier::Apprentice) ? 200 : -500;
            if (sc > bestScore) { bestScore = sc; bestTarget = t; }
        }
        if (bestTarget >= 0 && bestScore > 0) {
            return declareAttack(1, s, bestTarget);
        }
    }

    if (stagedTurns_ && stage_ != TurnStage::Final) { advanceStage(); return true; }

    // 10. Nothing more to do -> End AI Turn!
    return endTurn(1);
}

bool TcgEngine::injectCardToHandForTest(int playerIdx, const std::string& cardId, bool foil, bool fullArt) {
    if (!catalog_ || !catalog_->findCard(cardId)) return false;
    auto& p = players_[static_cast<size_t>(playerIdx == 0 ? 0 : 1)];
    p.hand.push_back(TcgCardInstance{nextInstanceId_++, cardId, foil, fullArt});
    return true;
}

bool executeDuelMove(TcgEngine& engine, DuelMove move, int first, int second, int third) {
    if (!engine.isActive() || engine.isGameOver()) return false;
    if (move == DuelMove::AiStep) return engine.stepAiAction();
    if (move == DuelMove::Respond) {
        if (!engine.hasPendingTrapPrompt() || engine.pendingTrapPrompt().trapOwner != 0) return false;
        return engine.respondToTrapPrompt(first != 0, second);
    }
    if (move == DuelMove::Concede) {
        engine.concede(0);
        return true;
    }
    if (engine.activePlayer() != 0 || engine.hasPendingTrapPrompt()) return false;
    switch (move) {
        case DuelMove::Stage:
            if (engine.stage() == TurnStage::Final) return false;
            engine.advanceStage();
            return true;
        case DuelMove::EndTurn:
            return (!engine.turnStagesEnabled() || engine.stage() == TurnStage::Final) && engine.endTurn(0);
        case DuelMove::Field: return engine.playFieldCard(0, first);
        case DuelMove::Spell: return engine.playSpell(0, first, second);
        case DuelMove::Reserve: return engine.playEnergyToFreeReserve(0, first);
        case DuelMove::Attach: return engine.playEnergyAttachToCreature(0, first, second);
        case DuelMove::Equipment: return engine.playEquipment(0, first, second);
        case DuelMove::Summon: return engine.summonCreature(0, first, second, third);
        case DuelMove::Trap: return engine.setTrap(0, first, second);
        case DuelMove::Ability: return engine.activateCreatureAbility(0, first);
        case DuelMove::Attack: return engine.declareAttack(0, first, second);
        case DuelMove::Mulligan: return engine.mulliganOpeningHand(0);
        default: return false;
    }
}

} // namespace xc::loft::tcg
