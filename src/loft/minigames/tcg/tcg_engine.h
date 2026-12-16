// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "loft/minigames/tcg/tcg_catalog.h"
#include "loft/minigames/tcg/tcg_types.h"

namespace xc::loft::tcg {

struct TcgCardInstance {
    uint32_t instanceId = 0;
    std::string cardId;
    bool foil = false;
    bool fullArt = false;

    TcgCardVariantKey variantKey() const { return {cardId, foil, fullArt}; }
};

struct TcgFreeEnergy {
    TcgCardInstance card;
    TcgElement element = TcgElement::Fire;
    bool spent = false;
};

struct TcgFieldCreature {
    TcgCardInstance card;
    int currentHp = 0;
    int maxHp = 0;
    int baseAtk = 0;
    int permAtkBonus = 0;
    int permHpBonus = 0;
    int fieldHpBonus = 0;
    int energyHpBonus = 0;
    int tempAtkBonus = 0;
    std::vector<TcgCardInstance> attachedEnergies;
    std::vector<TcgCardInstance> equipments; // Max 2 (e.g. 1 Weapon + 1 Armor)
    bool summonedThisTurn = true;
    bool attackedThisTurn = false;
    bool usedAbilityThisTurn = false;
    int frozenTurns = 0;
    bool shieldThisTurn = false;
};

struct TcgPlayerState {
    std::string name = "Player";
    int hp = 4000;
    int maxHp = 6000;
    std::vector<TcgCardInstance> deck;
    std::vector<TcgCardInstance> hand;
    std::array<std::optional<TcgFieldCreature>, 4> creatures;
    std::vector<TcgFreeEnergy> freeEnergies;
    std::optional<TcgCardInstance> fieldCard;
    std::array<std::optional<TcgCardInstance>, 3> traps;
    std::vector<TcgCardInstance> graveyard;
    int energyPlaysUsedThisTurn = 0;
    int creatureSummonsThisTurn = 0;
};

// Pending non-automatic Trap activation choice!
// Whenever a face-down Trap's condition occurs for a player, the engine pauses resolution
// and announces eligible Traps so the player can explicitly choose to ACTIVATE or KEEP saved.
struct TcgPendingTrapPrompt {
    bool active = false;
    int trapOwner = 0;                 // Player who owns the eligible Trap(s)
    TcgTrapTrigger trigger = TcgTrapTrigger::None;
    std::vector<int> eligibleTrapSlots;
    int sourcePlayer = 1;              // Acting opponent who triggered the window
    int attackerSlot = -1;             // For OnEnemyAttack
    int defenderSlot = -1;             // -1 = direct PV attack, 0..3 = creature slot
    int summonedSlot = -1;             // For OnEnemySummon
    int pendingSpellHandIdx = -1;      // Reserved for OnEnemySpell context
    std::string eventSummary;
};

struct TcgDuelEvent {
    std::string message;
    int actorPlayer = 0;
    bool important = false;
};

struct TcgDuelStats {
    int turnsPlayed = 1;
    int damageDealtByHuman = 0;
    int creaturesDestroyedByHuman = 0;
    int trapsActivatedByHuman = 0;
    std::array<int, 2> damageDealtByPlayer{0, 0};
    std::array<int, 2> creaturesDestroyedByPlayer{0, 0};
    std::array<int, 2> trapsActivatedByPlayer{0, 0};
};

inline constexpr const char* kHiddenCardId = "__hidden__";

struct TcgNetDraw {
    int playerIdx = 0;
    std::string cardKey;
    bool milled = false;
};

struct TcgNetAction {
    std::string kind;
    int actor = 0;
    int a = -1;
    int b = -1;
    int c = -1;
    int opensTrapOverride = -1; // -1 = compute locally, 0 = force skip trap window, 1 = force open trap window
    uint64_t spentFreeMask = 0; // Bitmask of actor freeEnergies[i].spent after hidden opponent trap_set
    std::string revealedCardKey;
    std::vector<TcgNetDraw> draws;
};

enum class TcgVisualEventKind {
    DrawCard,
    PlayToBoard,
    AttachEnergy,
    AddFreeEnergy,
    SpellCast,
    TrapTriggered,
    AbilityActivated,
    AttackDeclare,
    CombatHit,
    CreatureDestroyed,
    TurnStarted,
    PlayerHealed,
    PlayerDamaged
};

struct TcgVisualEvent {
    bool energyFromHand = false;
    TcgVisualEventKind kind = TcgVisualEventKind::DrawCard;
    int playerIdx = 0;       // 0 = human/bottom, 1 = opponent/top
    int srcSlot = -1;        // hand index or board slot
    int dstPlayerIdx = 0;    // target player
    int dstSlot = -1;        // target board slot (-1 = direct/player)
    int amount = 0;          // damage / heal / energy count
    TcgCardKind cardKind = TcgCardKind::Creature;
    TcgElement element = TcgElement::Fire;
    std::string cardId;
    bool foil = false;
    bool fullArt = false;
};

enum class TurnStage { Main, Combat, Final };

class TcgEngine {
public:
    TcgEngine() = default;

    bool startDuel(const TcgCatalog& catalog,
                   const TcgDeck& humanDeck,
                   const TcgDeck& aiDeck,
                   const std::string& humanName,
                   TcgAiTier aiTier,
                   uint32_t seed = 0x54434744u,
                   const std::string& aiNameOverride = "");

    bool startPvpDuel(const TcgCatalog& catalog,
                      const TcgDeck& p0Deck,
                      const TcgDeck& p1Deck,
                      const std::string& p0Name,
                      const std::string& p1Name,
                      uint32_t seed);

    bool startFogOfWarPvpDuel(const TcgCatalog& catalog,
                              int localSeat,
                              const std::vector<TcgCardVariantKey>& localInitialHand,
                              int p0DeckCount,
                              int p1DeckCount,
                              int p0HandCount,
                              int p1HandCount,
                              const std::string& p0Name,
                              const std::string& p1Name);

    bool isPvpDuel() const { return pvpMode_; }
    bool isActive() const { return active_; }
    bool isGameOver() const { return gameOver_; }
    int winner() const { return winner_; } // -1 none, 0 p0/human, 1 p1/AI
    void enableTurnStages() { stagedTurns_ = true; }
    bool turnStagesEnabled() const { return stagedTurns_; }
    void advanceStage();
    TurnStage stage() const { return stage_; }
    int activePlayer() const { return activePlayer_; }
    int expectedActor() const {
        if (!active_ || gameOver_) return -1;
        return trapPrompt_.active ? trapPrompt_.trapOwner : activePlayer_;
    }
    int turnNumber() const { return turnNumber_; }
    TcgAiTier aiTier() const { return aiTier_; }

    const TcgCatalog* catalog() const { return catalog_; }
    const TcgPlayerState& player(int idx) const { return players_[idx == 0 ? 0 : 1]; }
    TcgPlayerState& playerMut(int idx) { return players_[idx == 0 ? 0 : 1]; }
    const TcgDuelStats& stats() const { return stats_; }

    const std::vector<TcgDuelEvent>& log() const { return log_; }
    std::string lastLogMessage() const { return log_.empty() ? std::string{} : log_.back().message; }

    // Effective combat stats (incorporating Equipment, Fields, Auras, Temp buffs)
    int effectiveAtk(int playerIdx, int slot) const;
    int effectiveCost(int playerIdx, const TcgCardDef& def, int* outElemCost = nullptr, int* outAnyCost = nullptr) const;
    uint32_t effectiveKeywords(int playerIdx, int slot) const;
    int effectiveDamageReduction(int playerIdx, int slot) const;
    int readyFreeEnergyCount(int playerIdx) const;
    int readyFreeEnergyOfElement(int playerIdx, TcgElement elem) const;
    bool canAffordCard(int playerIdx, const TcgCardDef& def) const;
    bool canPlayEnergyThisTurn(int playerIdx) const;

    // Playability / target queries for UI highlighting
    bool canPlayCardFromHand(int playerIdx, int handIdx, std::string* outReason = nullptr) const;
    bool canEquipOnCreature(int playerIdx, int handIdx, int creatureSlot, std::string* outReason = nullptr) const;
    bool canCreatureAttack(int playerIdx, int slot, std::string* outReason = nullptr) const;
    bool hasReadyAttacker(int playerIdx) const;
    bool hasReadyAttacker() const;
    bool hasEnemyGuardCreature(int playerIdx) const;
    bool canAttackDirect(int playerIdx, int attackerSlot) const;
    bool canAttackTarget(int playerIdx, int attackerSlot, int defenderSlot) const;
    bool canActivateCreatureAbility(int playerIdx, int slot) const;
    static bool isOnEnterEffect(TcgEffectId effectId);
    bool canActivateEtbOnSummon(int playerIdx, int handIdx) const;
    int findFirstEmptyCreatureSlot(int playerIdx) const;
    int findFirstEmptyTrapSlot(int playerIdx) const;
    bool hasAnyFriendlyCreature(int playerIdx) const;
    bool hasAnyEnemyCreature(int playerIdx) const;
    bool hasAnyPossibleAction(int playerIdx) const;
    bool hasTurnOneSummonableCreature(int playerIdx) const;
    bool canMulliganOpeningHand(int playerIdx) const;

    std::vector<TcgVisualEvent> consumeVisualEvents();

    // Player Actions (return true if executed / paused for Trap response)
    bool mulliganOpeningHand(int playerIdx);
    bool playEnergyToFreeReserve(int playerIdx, int handIdx);
    bool playEnergyAttachToCreature(int playerIdx, int handIdx, int creatureSlot);
    bool summonCreature(int playerIdx, int handIdx, int targetSlot = -1, int etbTarget = -2);
    bool playEquipment(int playerIdx, int handIdx, int creatureSlot);
    bool playFieldCard(int playerIdx, int handIdx);
    bool setTrap(int playerIdx, int handIdx, int trapSlot = -1);
    bool playSpell(int playerIdx, int handIdx, int targetSlot = -1, int sourceEnergySlot = -1);
    bool activateCreatureAbility(int playerIdx, int creatureSlot);
    bool declareAttack(int playerIdx, int attackerSlot, int defenderSlot); // defenderSlot == -1 for direct PV attack
    bool endTurn(int playerIdx);
    void concede(int playerIdx);
    bool applyNetAction(const TcgNetAction& act);

    // Interactive Optional Trap Choice System (NEVER auto-activates for Human!)
    bool hasPendingTrapPrompt() const { return trapPrompt_.active; }
    const TcgPendingTrapPrompt& pendingTrapPrompt() const { return trapPrompt_; }
    // activate == true -> activates trap at chosenTrapSlot (or first eligible if -1);
    // activate == false -> keeps trap face-down and resolves original action normally!
    bool respondToTrapPrompt(bool activate, int chosenTrapSlot = -1);

    // Single step of AI decision making (returns true if AI took an action or ended turn)
    bool stepAiAction();

    // Test, tutorial & selftest helpers: inject a specific card into hand or conjure free energy
    bool injectCardToHandForTest(int playerIdx, const std::string& cardId, bool foil = false, bool fullArt = false);
    void conjureFreeEnergy(int playerIdx, TcgElement elem, int count);

private:
    uint32_t nextRng();
    void shuffleDeck(std::vector<TcgCardInstance>& deck);
    void pushLog(const std::string& msg, int actor, bool important = false);
    void pushVisualEvent(const TcgVisualEvent& ev);
    bool drawCard(int playerIdx, bool allowDeckOut = true);
    void startTurn(int playerIdx);
    bool payFreeEnergy(int playerIdx, const TcgCardDef& def);
    bool takeFreeEnergyForAttach(int playerIdx, TcgElement preferredElem, TcgCardInstance& outInst, bool readyOnly = false);
    void syncFieldHpBonuses(int playerIdx);
    void applyFreeze(int ownerIdx, int slot, int turns);
    void applyEnterEffects(int playerIdx, int slot, int etbTarget = -2);
    void destroyCreature(int ownerIdx, int slot, int killerPlayer, int killerSlot);
    void resolveCombatAfterTraps(int attackerPlayer, int attackerSlot, int defenderSlot);
    void resolveSpellEffect(int casterIdx, const TcgCardDef& def, int targetSlot, int sourceEnergySlot);
    void recordDamageStat(int dealerIdx, int dmg);
    void recordKillStat(int killerIdx, int victimOwnerIdx);
    void recordTrapStat(int trapOwner);
    void checkGameOver();

    // Trap window helpers
    std::vector<int> findEligibleTraps(int defenderIdx, TcgTrapTrigger trigger) const;
    bool openTrapWindowOrContinue(int defenderIdx, TcgTrapTrigger trigger, int sourcePlayer,
                                  int attackerSlot, int defenderSlot, int summonedSlot,
                                  const std::string& summary);
    bool executeTrapEffect(int trapOwner, int trapSlot);
    bool decideAiShouldActivateTrap(int trapSlot) const;

    const TcgCatalog* catalog_ = nullptr;
    TcgBalanceConfig bal_{};
    std::array<TcgPlayerState, 2> players_{};
    TcgPendingTrapPrompt trapPrompt_{};
    std::vector<TcgDuelEvent> log_;
    std::vector<TcgVisualEvent> visualEvents_;
    TcgDuelStats stats_{};

    bool active_ = false;
    bool pvpMode_ = false;
    bool gameOver_ = false;
    int winner_ = -1;
    std::array<bool, 2> mulliganUsed_{false, false};
    bool stagedTurns_ = false;
    TurnStage stage_ = TurnStage::Main;
    int activePlayer_ = 0;
    int turnNumber_ = 1;
    TcgAiTier aiTier_ = TcgAiTier::Apprentice;
    uint32_t rngState_ = 0x54434744u;
    uint32_t nextInstanceId_ = 1;

    // Pending spell state when an enemy OnEnemySpell trap prompts the defending player
    bool hasPendingSpell_ = false;
    int pendingSpellCaster_ = 0;
    std::string pendingSpellCardId_;
    int pendingSpellTargetSlot_ = -1;
    int pendingSpellSourceEnergySlot_ = -1;
    int pendingOpensTrapOverride_ = -1;

    bool setHiddenOpponentTrap(int playerIdx, int handIdx, int trapSlot, uint64_t spentFreeMask);
};

} // namespace xc::loft::tcg
