// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include "loft/minigames/tcg/tcg_text.h"
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ui/canvas.h"

namespace xc::loft::tcg {

enum class TcgElement : uint8_t {
    Fire = 0,
    Frost = 1,
    Nature = 2,
    Light = 3,
    Shadow = 4
};

constexpr int kElementCount = 5;

enum class TcgCardKind : uint8_t {
    Creature = 0,
    Spell = 1,
    Equipment = 2,
    Field = 3,
    Trap = 4,
    Energy = 5
};

enum class TcgRarity : uint8_t {
    Common = 0,
    Uncommon = 1,
    Rare = 2,
    Epic = 3,
    Legendary = 4
};

constexpr int kRarityCount = 5;

enum class TcgEquipSlot : uint8_t {
    None = 0,
    Weapon = 1,
    Armor = 2
};

enum class TcgTrapTrigger : uint8_t {
    None = 0,
    OnEnemyAttack = 1,
    OnEnemySummon = 2,
    OnEnemySpell = 3
};

enum class TcgAiTier : uint8_t {
    Apprentice = 0,  // Aprendiz da Taverna
    Knight = 1,      // Cavaleiro Real
    Archmage = 2,    // Arquimago Lendário
    Grandmaster = 3  // Grão-Mestre Imortal
};

constexpr int kAiTierCount = 4;
constexpr int kAiOpponentCount = 12;

struct TcgAiOpponentDef {
    int id = 0;
    TcgAiTier tier = TcgAiTier::Apprentice;
    TcgElement primaryElement = TcgElement::Fire;
    TcgElement secondaryElement = TcgElement::Fire;
    const char* iconCardId = "s01_001";
    bool iconFullArt = false;
    const char* name = "";
    const char* title = "";
    const char* archetype = "";
    const char* description = "";
    std::array<const char*, 3> signatureCardIds{};
};

// Bitmask keywords on cards / creatures
constexpr uint32_t kKwPierce    = 1u << 0; // Perfurar: excess damage pierces into opponent PV
constexpr uint32_t kKwStealth   = 1u << 1; // Furtivo: can bypass enemy creatures and attack PV directly
constexpr uint32_t kKwLifesteal = 1u << 2; // Drenar: heals player PV when attacking
constexpr uint32_t kKwFreeze    = 1u << 3; // Congelar: freezes opposing creature for 1 turn in combat
constexpr uint32_t kKwGuard     = 1u << 4; // Guardião: enemies must attack Guard creatures first
constexpr uint32_t kKwRush      = 1u << 5; // Ímpeto: can attack enemy creatures on the turn it enters

enum class TcgEffectId : uint8_t {
    None = 0,
    OnAttackAreaDamage,           // Ignis: with >= param2 attached energies, deal param1 to all enemy creatures
    OnCombatFreeze,               // Glacius: freeze opposing creature for param1 turns
    DoubleElementEnergy,          // Sylvanus: +param1 ATK per attached matching element energy (doubled power)
    OnEnterHealAndShield,         // Seraphina: heal param1 PV + grant shieldThisTurn to all friendly creatures
    OnKillStealFreeEnergy,        // Malakor: on kill, steal param1 free energy from opponent
    OnEnterDamageEnemy,           // Deal param1 to target enemy creature (or opponent PV if none)
    OnEnterFreezeEnemy,           // Freeze 1 enemy creature for param1 turns
    OnEnterFreezeAndDrawAbility,  // Mago das Runas Gélidas: enter freeze + activated (param2 free energy -> draw 1)
    OnEnterAttachFreeEnergy,      // Attach up to param1 free energies to self on enter
    OnEnterReviveBase,            // Lich: revive 1 cost-0 creature from graveyard
    OnEnterBuffAllies,            // Other friendly creatures gain +param1 permanent ATK
    OnEnterGainFreeEnergy,        // Conjure param1 matching element energy into free reserve + draw 1
    OnEnterHealPlayer,            // Heal param1 player PV
    OnEnterDraw,                  // Draw param1 cards
    OnTurnEndHealAlly,            // With >= param2 attached energy, heal param1 HP of most injured ally
    OnTurnEndBurnOpponent,        // With >= param2 attached energy, deal param1 to opponent PV
    OnAttachEnergyBuffAtk,        // Gain +param1 temp ATK this turn when receiving energy
    AuraPerAllyAtk,               // +param1 ATK per other friendly creature
    AuraPerFreeEnergyAtk,         // +param1 ATK per free field energy
    AuraDamageReduction,          // With >= param2 attached energy, reduce incoming damage by param1
    StealthIfAttached,            // Grants Furtivo if >= param1 attached energies
    BonusVsEnergized,             // +param1 damage vs target creature with >= param2 attached energies
    OnDeathDraw,                  // Draw param1 cards on death
    OnDeathHealPlayer,            // Heal param1 PV on death
    OnDeathDamageAttacker,        // Deal param1 to killer on death
    ActivatedDrawForEnergy,       // Pay param1 free energy (1x/turn) -> draw 1 card
    SpellTransferEnergy,          // Move 1 free energy OR 1 energy from an ally creature onto target friendly creature
    SpellGainFreeEnergy,          // Conjure param1 matching element energy into free reserve
    SpellHealCreature,            // Heal param1 HP of target friendly creature
    SpellDamageCreature,          // Deal param1 damage to target enemy creature
    SpellFreezeEnemy,             // Deal param1 damage & freeze target enemy creature for param2 turns
    SpellBuffCreature,            // +param1 ATK and +param2 HP permanent to target friendly creature
    SpellHealPlayerAndDraw,       // Heal param1 PV and draw param2 cards
    SpellDamagePlayer,            // Deal param1 damage directly to opponent PV
    SpellDamageAllEnemies,        // Deal param1 damage to all enemy creatures
    SpellDrawCards,               // Draw param1 cards
    SpellDestroyWeakCreature,     // Destroy target enemy creature with currentHp <= param1
    SpellReviveCreature,          // Revive 1 creature from graveyard with cost <= param1
    EquipGrantPierce,             // Grants Perfurar
    EquipGrantFreezeOnHit,        // Freezes opposing creature in combat
    EquipGrantLifesteal,          // Heals param1 PV on attack
    EquipVorpal,                  // Grants Furtivo; on kill attaches 1 free energy to wielder
    EquipDamageReduction,         // Reduces incoming combat damage by param1
    EquipGrantStealth,            // Grants Furtivo
    FieldFireForge,               // Fire creatures +param1 ATK; Equipment costs param2 less
    FieldFrostCitadel,            // Frost creatures +param1 HP; enemy creatures entering take param2 dmg
    FieldNatureGrove,             // Nature creatures +param1 ATK/+param1 HP; heal allies param2 HP on turn start
    FieldLightCathedral,          // Light creatures +param1 HP; heal player param2 PV on turn start
    FieldShadowCrypt,             // Shadow creatures +param1 ATK; opponent loses param2 PV at start of their turn
    TrapCounterBurn,              // OnEnemySummon: deal param1 to summoned creature and param2 to opponent PV
    TrapNegateAndFreeze,          // OnEnemyAttack: negate attack & freeze attacker for param1 turns
    TrapDamageAttacker,           // OnEnemyAttack: deal param1 damage to attacker before combat
    TrapDivineBarrier,            // OnEnemyAttack: negate attack & heal param1 PV
    TrapShadowAmbush              // OnEnemySpell: steal param2 free energy & deal param1 to opponent PV
};

struct TcgCardDef {
    std::string id;
    std::string num;
    std::string setCode = "S01";
    std::string name;
    TcgElement element = TcgElement::Fire;
    TcgCardKind kind = TcgCardKind::Creature;
    std::string subtype;
    TcgRarity rarity = TcgRarity::Common;
    int cost = 0;
    int elementCost = 0;
    int anyCost = 0;
    int atk = 0;
    int hp = 0;
    TcgEquipSlot equipSlot = TcgEquipSlot::None;
    TcgTrapTrigger trigger = TcgTrapTrigger::None;
    uint32_t keywords = 0;
    TcgEffectId effectId = TcgEffectId::None;
    int effectParam = 0;
    int effectParam2 = 0;
    bool hasFullArt = false;
    std::string text;
    std::string flavor;

    bool isBasicEnergy() const { return kind == TcgCardKind::Energy && text.empty(); }
    uint32_t effectiveKeywords() const {
        uint32_t kw = keywords;
        if (effectId == TcgEffectId::OnCombatFreeze || effectId == TcgEffectId::EquipGrantFreezeOnHit) {
            kw |= kKwFreeze;
        }
        return kw;
    }
};

struct TcgCardVariantKey {
    std::string cardId;
    bool foil = false;
    bool fullArt = false;

    bool operator==(const TcgCardVariantKey& o) const = default;
    bool operator<(const TcgCardVariantKey& o) const {
        if (cardId != o.cardId) return cardId < o.cardId;
        if (fullArt != o.fullArt) return fullArt < o.fullArt;
        return foil < o.foil;
    }
};

struct TcgCollectionEntry {
    std::string cardId;
    bool foil = false;
    bool fullArt = false;
    int count = 0;

    TcgCardVariantKey key() const { return {cardId, foil, fullArt}; }
};

struct TcgDeck {
    std::string name = "Chama da Aurora";
    std::vector<TcgCardVariantKey> cards;
};

constexpr int kWeeklyShopSlotCount = 3;
constexpr int kWeeklyThemeCount = 6;

struct TcgWeeklyShopItem {
    int slot = 0;
    std::string cardId;
    TcgRarity rarity = TcgRarity::Common;
    int priceGold = 35;
    bool bought = false;
};

struct TcgWeeklyShopState {
    int64_t weekIndex = 0;
    std::string weekKey;
    std::string setId = "S01";
    std::string themeId = "flame";
    std::string themeTitle = "Coleção da Chama";
    TcgElement themeElement = TcgElement::Fire;
    bool themeAllElements = false;
    int64_t renewsAt = 0;
    std::array<TcgWeeklyShopItem, kWeeklyShopSlotCount> items{};
};

struct TcgCardPerfStats {
    int kills = 0;
    int deaths = 0;
    int ties = 0;
    int matches = 0;
    int wins = 0;
};

struct TcgProfile {
    bool starterGranted = false;
    bool showKeywordHints = true;
    int activeDeckIdx = 0;
    int wins = 0;
    int losses = 0;
    int packsOpened = 0;
    std::string weeklyShopWeekKey;
    std::array<bool, kWeeklyShopSlotCount> weeklyShopBought{false, false, false};
    std::vector<TcgCollectionEntry> collection;
    std::map<std::string, TcgCardPerfStats> cardStats;
    std::vector<TcgDeck> decks;
    std::vector<std::string> tutorialCompletedLessons;
};

struct TcgBalanceConfig {
    std::string setName = tcgText("Crônicas do Reino");
    std::string setCode = "S01";
    int boosterPriceGold = 50;
    int cardsPerPack = 8;
    int guaranteedEnergySlots = 1;
    bool guaranteedHitLastSlot = true;
    // Gold per AI duel victory, indexed by TcgAiTier (Aprendiz, Cavaleiro, Arquimago, Grão-Mestre).
    std::array<int, kAiTierCount> winGoldRewardByTier = {1, 3, 5, 8};
    int winGoldFor(TcgAiTier tier) const {
        const int idx = static_cast<int>(tier);
        return (idx >= 0 && idx < kAiTierCount) ? winGoldRewardByTier[static_cast<size_t>(idx)] : winGoldRewardByTier[0];
    }
    std::array<double, kRarityCount> rarityProbPct = {75.0, 18.0, 5.5, 1.35, 0.15};
    double foilChancePct = 1.5;
    double fullArtChancePct = 1.5;
    std::array<int, kRarityCount> sellGoldByRarity = {2, 5, 12, 30, 80};
    double foilSellMultiplier = 2.0;
    double fullArtSellMultiplier = 3.0;

    int startingPlayerHp = 4000;
    int maxPlayerHp = 6000;
    int maxDeckSize = 30;
    int maxCopiesPerCard = 3;
    bool basicEnergyExemptFromCopyLimit = true;
    int maxCreatureSlots = 4;
    int maxEquipPerCreature = 2;
    int maxTrapSlots = 3;
    int startingHandSize = 5;
    int maxHandSize = 9;
    int energyPlaysPerTurn = 1;
};

struct TcgBoosterPull {
    std::string cardId;
    TcgRarity rarity = TcgRarity::Common;
    bool foil = false;
    bool fullArt = false;
    bool isNew = false;
};

// Visual palette helpers matching the approved blueprint
struct TcgElementVisual {
    const char* id;
    const char* name;
    const char* shortCode;
    ui::Color color;
    ui::Color dark;
    ui::Color mid;
    ui::Color light;
};

struct TcgRarityVisual {
    const char* id;
    const char* name;
    ui::Color border;
    ui::Color tagBg;
    ui::Color tagFg;
    ui::Color glow;
};

inline TcgElementVisual elementVisual(TcgElement e) {
    static constexpr std::array<TcgElementVisual, kElementCount> kVis = {{
        {"fire",   "Fogo",     "F", ui::rgba(0xf9, 0x73, 0x16), ui::rgba(0x43, 0x14, 0x07), ui::rgba(0x9a, 0x34, 0x12), ui::rgba(0xfd, 0xba, 0x74)},
        {"frost",  "Gelo",     "G", ui::rgba(0x38, 0xbd, 0xf8), ui::rgba(0x08, 0x2f, 0x49), ui::rgba(0x03, 0x69, 0xa1), ui::rgba(0xba, 0xe6, 0xfd)},
        {"nature", "Natureza", "N", ui::rgba(0x22, 0xc5, 0x5e), ui::rgba(0x05, 0x2e, 0x16), ui::rgba(0x16, 0x65, 0x34), ui::rgba(0x86, 0xef, 0xac)},
        {"light",  "Luz",      "L", ui::rgba(0xea, 0xb3, 0x08), ui::rgba(0x42, 0x20, 0x06), ui::rgba(0x85, 0x4d, 0x0e), ui::rgba(0xfe, 0xf0, 0x8a)},
        {"shadow", "Sombra",   "S", ui::rgba(0xa8, 0x55, 0xf7), ui::rgba(0x1e, 0x1b, 0x4b), ui::rgba(0x58, 0x1c, 0x87), ui::rgba(0xe9, 0xd5, 0xff)},
    }};
    const size_t idx = static_cast<size_t>(e);
    auto visual = kVis[idx < kVis.size() ? idx : 0];
    visual.name = tcgText(visual.name);
    return visual;
}

inline TcgRarityVisual rarityVisual(TcgRarity r) {
    static constexpr std::array<TcgRarityVisual, kRarityCount> kVis = {{
        {"common",    "Comum",    ui::rgba(0x64, 0x74, 0x8b), ui::rgba(0x33, 0x41, 0x55), ui::rgba(0xe2, 0xe8, 0xf0), ui::rgba(0x64, 0x74, 0x8b, 0x48)},
        {"uncommon",  "Incomum",  ui::rgba(0x10, 0xb9, 0x81), ui::rgba(0x06, 0x5f, 0x46), ui::rgba(0xa7, 0xf3, 0xd0), ui::rgba(0x10, 0xb9, 0x81, 0x58)},
        {"rare",      "Rara",     ui::rgba(0x38, 0xbd, 0xf8), ui::rgba(0x07, 0x59, 0x85), ui::rgba(0xba, 0xe6, 0xfd), ui::rgba(0x38, 0xbd, 0xf8, 0x70)},
        {"epic",      "Épica",    ui::rgba(0xc0, 0x84, 0xfc), ui::rgba(0x58, 0x1c, 0x87), ui::rgba(0xf3, 0xe8, 0xff), ui::rgba(0xc0, 0x84, 0xfc, 0x85)},
        {"legendary", "Lendária", ui::rgba(0xfa, 0xcc, 0x15), ui::rgba(0x85, 0x4d, 0x0e), ui::rgba(0xfe, 0xf0, 0x8a), ui::rgba(0xfa, 0xcc, 0x15, 0x9e)},
    }};
    const size_t idx = static_cast<size_t>(r);
    auto visual = kVis[idx < kVis.size() ? idx : 0];
    visual.name = tcgText(visual.name);
    return visual;
}

inline const char* cardKindLabel(TcgCardKind k) {
    switch (k) {
        case TcgCardKind::Creature:  return tcgText("Criatura");
        case TcgCardKind::Spell:     return tcgText("Magia");
        case TcgCardKind::Equipment: return tcgText("Equipamento");
        case TcgCardKind::Field:     return tcgText("Campo");
        case TcgCardKind::Trap:      return tcgText("Armadilha");
        case TcgCardKind::Energy:    return tcgText("Energia");
    }
    return tcgText("Carta");
}

inline const char* aiTierLabel(TcgAiTier t) {
    switch (t) {
        case TcgAiTier::Apprentice:  return tcgText("Aprendiz");
        case TcgAiTier::Knight:      return tcgText("Cavaleiro");
        case TcgAiTier::Archmage:    return tcgText("Arquimago");
        case TcgAiTier::Grandmaster: return tcgText("Grão-Mestre");
    }
    return tcgText("Aprendiz");
}

inline const char* aiTierFullName(TcgAiTier t) {
    switch (t) {
        case TcgAiTier::Apprentice:  return tcgText("Aprendiz da Taverna");
        case TcgAiTier::Knight:      return tcgText("Cavaleiro Real");
        case TcgAiTier::Archmage:    return tcgText("Arquimago Lendário");
        case TcgAiTier::Grandmaster: return tcgText("Grão-Mestre Imortal");
    }
    return tcgText("Aprendiz da Taverna");
}

} // namespace xc::loft::tcg
