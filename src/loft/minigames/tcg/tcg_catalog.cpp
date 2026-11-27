// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/tcg/tcg_text.h"
#include "ui/strings.h"
#include "loft/minigames/tcg/tcg_catalog.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>

#include "platform/platform.h"
#include "util/fs.h"
#include "util/json.h"

namespace xc::loft::tcg {
namespace {

TcgCardKind parseCardKind(const std::string& s) {
    if (s == "creature")  return TcgCardKind::Creature;
    if (s == "spell")     return TcgCardKind::Spell;
    if (s == "equipment") return TcgCardKind::Equipment;
    if (s == "field")     return TcgCardKind::Field;
    if (s == "trap")      return TcgCardKind::Trap;
    if (s == "energy")    return TcgCardKind::Energy;
    return TcgCardKind::Creature;
}

TcgEquipSlot parseEquipSlot(const std::string& s) {
    if (s == "weapon") return TcgEquipSlot::Weapon;
    if (s == "armor")  return TcgEquipSlot::Armor;
    return TcgEquipSlot::None;
}

TcgTrapTrigger parseTrapTrigger(const std::string& s) {
    if (s == "on_enemy_attack") return TcgTrapTrigger::OnEnemyAttack;
    if (s == "on_enemy_summon") return TcgTrapTrigger::OnEnemySummon;
    if (s == "on_enemy_spell")  return TcgTrapTrigger::OnEnemySpell;
    return TcgTrapTrigger::None;
}

TcgEffectId parseEffectId(const std::string& s) {
    static const std::unordered_map<std::string, TcgEffectId> kMap = {
        {"none",                            TcgEffectId::None},
        {"on_attack_area_damage",           TcgEffectId::OnAttackAreaDamage},
        {"on_combat_freeze",                TcgEffectId::OnCombatFreeze},
        {"double_element_energy",           TcgEffectId::DoubleElementEnergy},
        {"on_enter_heal_and_shield",        TcgEffectId::OnEnterHealAndShield},
        {"on_kill_steal_free_energy",       TcgEffectId::OnKillStealFreeEnergy},
        {"on_enter_damage_enemy",           TcgEffectId::OnEnterDamageEnemy},
        {"on_enter_freeze_enemy",           TcgEffectId::OnEnterFreezeEnemy},
        {"on_enter_freeze_and_draw_ability",TcgEffectId::OnEnterFreezeAndDrawAbility},
        {"on_enter_attach_free_energy",     TcgEffectId::OnEnterAttachFreeEnergy},
        {"on_enter_revive_base",            TcgEffectId::OnEnterReviveBase},
        {"on_enter_buff_allies",            TcgEffectId::OnEnterBuffAllies},
        {"on_enter_gain_free_energy",       TcgEffectId::OnEnterGainFreeEnergy},
        {"on_enter_heal_player",            TcgEffectId::OnEnterHealPlayer},
        {"on_enter_draw",                   TcgEffectId::OnEnterDraw},
        {"on_turn_end_heal_ally",           TcgEffectId::OnTurnEndHealAlly},
        {"on_turn_end_burn_opponent",       TcgEffectId::OnTurnEndBurnOpponent},
        {"on_attach_energy_buff_atk",       TcgEffectId::OnAttachEnergyBuffAtk},
        {"aura_per_ally_atk",               TcgEffectId::AuraPerAllyAtk},
        {"aura_per_free_energy_atk",        TcgEffectId::AuraPerFreeEnergyAtk},
        {"aura_damage_reduction",           TcgEffectId::AuraDamageReduction},
        {"stealth_if_attached",             TcgEffectId::StealthIfAttached},
        {"bonus_vs_energized",              TcgEffectId::BonusVsEnergized},
        {"on_death_draw",                   TcgEffectId::OnDeathDraw},
        {"on_death_heal_player",            TcgEffectId::OnDeathHealPlayer},
        {"on_death_damage_attacker",        TcgEffectId::OnDeathDamageAttacker},
        {"activated_draw_for_energy",       TcgEffectId::ActivatedDrawForEnergy},
        {"spell_transfer_energy",           TcgEffectId::SpellTransferEnergy},
        {"spell_gain_free_energy",          TcgEffectId::SpellGainFreeEnergy},
        {"spell_heal_creature",             TcgEffectId::SpellHealCreature},
        {"spell_damage_creature",           TcgEffectId::SpellDamageCreature},
        {"spell_freeze_enemy",              TcgEffectId::SpellFreezeEnemy},
        {"spell_buff_creature",             TcgEffectId::SpellBuffCreature},
        {"spell_heal_player_and_draw",      TcgEffectId::SpellHealPlayerAndDraw},
        {"spell_damage_player",             TcgEffectId::SpellDamagePlayer},
        {"spell_damage_all_enemies",        TcgEffectId::SpellDamageAllEnemies},
        {"spell_draw_cards",                TcgEffectId::SpellDrawCards},
        {"spell_destroy_weak_creature",     TcgEffectId::SpellDestroyWeakCreature},
        {"spell_revive_creature",           TcgEffectId::SpellReviveCreature},
        {"equip_grant_pierce",              TcgEffectId::EquipGrantPierce},
        {"equip_grant_freeze_on_hit",       TcgEffectId::EquipGrantFreezeOnHit},
        {"equip_grant_lifesteal",           TcgEffectId::EquipGrantLifesteal},
        {"equip_vorpal",                    TcgEffectId::EquipVorpal},
        {"equip_damage_reduction",          TcgEffectId::EquipDamageReduction},
        {"equip_grant_stealth",             TcgEffectId::EquipGrantStealth},
        {"field_fire_forge",                TcgEffectId::FieldFireForge},
        {"field_frost_citadel",             TcgEffectId::FieldFrostCitadel},
        {"field_nature_grove",              TcgEffectId::FieldNatureGrove},
        {"field_light_cathedral",           TcgEffectId::FieldLightCathedral},
        {"field_shadow_crypt",              TcgEffectId::FieldShadowCrypt},
        {"trap_counter_burn",               TcgEffectId::TrapCounterBurn},
        {"trap_negate_and_freeze",          TcgEffectId::TrapNegateAndFreeze},
        {"trap_damage_attacker",            TcgEffectId::TrapDamageAttacker},
        {"trap_divine_barrier",             TcgEffectId::TrapDivineBarrier},
        {"trap_shadow_ambush",              TcgEffectId::TrapShadowAmbush},
    };
    auto it = kMap.find(s);
    return it != kMap.end() ? it->second : TcgEffectId::None;
}

std::vector<std::string> candidateTcgBaseDirs() {
    std::vector<std::string> dirs;
    const std::string dataDir = platform::dataDir();
    if (!dataDir.empty()) {
        dirs.push_back(dataDir + "/tcg");
    }
    const std::string assetDir = platform::assetDir();
    if (!assetDir.empty()) {
        dirs.push_back(assetDir + "/loft/tcg");
    }
    dirs.push_back("assets/loft/tcg");
    dirs.push_back("../assets/loft/tcg");
    dirs.push_back("../../assets/loft/tcg");
    return dirs;
}

std::string findFirstExistingFile(const std::string& relPath, std::string* outBaseDir = nullptr) {
    for (const auto& base : candidateTcgBaseDirs()) {
        const std::string full = base + "/" + relPath;
        if (fs::isFile(full)) {
            if (outBaseDir) *outBaseDir = base;
            return full;
        }
    }
    return {};
}

} // namespace

std::string tcgElementToString(TcgElement e) {
    return elementVisual(e).id;
}

TcgElement parseTcgElement(const std::string& s) {
    if (s == "fire")   return TcgElement::Fire;
    if (s == "frost")  return TcgElement::Frost;
    if (s == "nature") return TcgElement::Nature;
    if (s == "light")  return TcgElement::Light;
    if (s == "shadow") return TcgElement::Shadow;
    return TcgElement::Fire;
}

std::string tcgRarityToString(TcgRarity r) {
    return rarityVisual(r).id;
}

TcgRarity parseTcgRarity(const std::string& s) {
    if (s == "common")    return TcgRarity::Common;
    if (s == "uncommon")  return TcgRarity::Uncommon;
    if (s == "rare")      return TcgRarity::Rare;
    if (s == "epic")      return TcgRarity::Epic;
    if (s == "legendary") return TcgRarity::Legendary;
    return TcgRarity::Common;
}

uint32_t TcgCatalog::nextRng(uint32_t& state) {
    if (state == 0u) state = 0x54434731u; // "TCG1"
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

double TcgCatalog::nextUnitDouble(uint32_t& state) {
    return static_cast<double>(nextRng(state)) / 4294967296.0;
}

bool TcgCatalog::loadDefault() {
    balance_ = TcgBalanceConfig{};
    cards_.clear();
    assetBaseDir_.clear();

    bool balanceLoaded = false;
    bool cardsLoaded = false;
    std::string balBase;
    std::string cardsBase;

    for (const auto& base : candidateTcgBaseDirs()) {
        if (!balanceLoaded) {
            const std::string p = base + "/tcg_balance.json";
            std::string txt;
            if (fs::isFile(p) && fs::readFile(p, txt) && parseBalanceJson(txt)) {
                balanceLoaded = true;
                balBase = base;
            }
        }
        if (!cardsLoaded) {
            const std::string p = base + "/set01/cards.json";
            std::string txt;
            if (fs::isFile(p) && fs::readFile(p, txt) && parseCardsJson(txt)) {
                cardsLoaded = true;
                cardsBase = base;
            }
        }
        if (balanceLoaded && cardsLoaded) break;
    }

    if (!cardsBase.empty()) {
        assetBaseDir_ = cardsBase;
    } else if (!balBase.empty()) {
        assetBaseDir_ = balBase;
    }
    rebuildIndices();
    return cardsLoaded && !cards_.empty();
}

bool TcgCatalog::loadFromPaths(const std::string& balanceJsonPath, const std::string& cardsJsonPath) {
    std::string balText;
    std::string cardsText;
    if (!balanceJsonPath.empty()) {
        fs::readFile(balanceJsonPath, balText);
    }
    if (!cardsJsonPath.empty()) {
        fs::readFile(cardsJsonPath, cardsText);
        if (assetBaseDir_.empty()) {
            const std::string setDir = fs::parentPath(cardsJsonPath);
            assetBaseDir_ = fs::parentPath(setDir);
        }
    }
    return loadFromJsonStrings(balText, cardsText);
}

bool TcgCatalog::loadFromJsonStrings(const std::string& balanceJson, const std::string& cardsJson) {
    balance_ = TcgBalanceConfig{};
    if (!balanceJson.empty()) {
        parseBalanceJson(balanceJson);
    }
    cards_.clear();
    bool ok = false;
    if (!cardsJson.empty()) {
        ok = parseCardsJson(cardsJson);
    }
    rebuildIndices();
    return ok && !cards_.empty();
}

bool TcgCatalog::parseBalanceJson(const std::string& text) {
    auto parsed = json::parse(text);
    if (!parsed || !parsed->isObject()) return false;
    const auto& r = *parsed;

    balance_.setName = tcgText(r["setName"].str(balance_.setName).c_str());
    balance_.setCode = r["setCode"].str(balance_.setCode);
    balance_.boosterPriceGold = std::max(1, static_cast<int>(r["boosterPriceGold"].asInt(balance_.boosterPriceGold)));
    balance_.cardsPerPack = std::clamp(static_cast<int>(r["cardsPerPack"].asInt(balance_.cardsPerPack)), 1, 15);
    balance_.guaranteedEnergySlots = std::clamp(static_cast<int>(r["guaranteedEnergySlots"].asInt(balance_.guaranteedEnergySlots)),
                                                0, balance_.cardsPerPack);
    if (r["winGoldRewardByTier"].isObject()) {
        const auto& wg = r["winGoldRewardByTier"];
        balance_.winGoldRewardByTier[0] = std::max(0, static_cast<int>(wg["apprentice"].asInt(balance_.winGoldRewardByTier[0])));
        balance_.winGoldRewardByTier[1] = std::max(0, static_cast<int>(wg["knight"].asInt(balance_.winGoldRewardByTier[1])));
        balance_.winGoldRewardByTier[2] = std::max(0, static_cast<int>(wg["archmage"].asInt(balance_.winGoldRewardByTier[2])));
    }

    if (r["rarityProbabilities"].isObject()) {
        const auto& rp = r["rarityProbabilities"];
        balance_.rarityProbPct[0] = std::max(0.0, rp["common"].asNumber(balance_.rarityProbPct[0]));
        balance_.rarityProbPct[1] = std::max(0.0, rp["uncommon"].asNumber(balance_.rarityProbPct[1]));
        balance_.rarityProbPct[2] = std::max(0.0, rp["rare"].asNumber(balance_.rarityProbPct[2]));
        balance_.rarityProbPct[3] = std::max(0.0, rp["epic"].asNumber(balance_.rarityProbPct[3]));
        balance_.rarityProbPct[4] = std::max(0.0, rp["legendary"].asNumber(balance_.rarityProbPct[4]));
    }
    balance_.foilChancePct = std::clamp(r["foilChancePct"].asNumber(balance_.foilChancePct), 0.0, 100.0);
    balance_.fullArtChancePct = std::clamp(r["fullArtChancePct"].asNumber(balance_.fullArtChancePct), 0.0, 100.0);

    if (r["sellGoldByRarity"].isObject()) {
        const auto& sg = r["sellGoldByRarity"];
        balance_.sellGoldByRarity[0] = std::max(1, static_cast<int>(sg["common"].asInt(balance_.sellGoldByRarity[0])));
        balance_.sellGoldByRarity[1] = std::max(1, static_cast<int>(sg["uncommon"].asInt(balance_.sellGoldByRarity[1])));
        balance_.sellGoldByRarity[2] = std::max(1, static_cast<int>(sg["rare"].asInt(balance_.sellGoldByRarity[2])));
        balance_.sellGoldByRarity[3] = std::max(1, static_cast<int>(sg["epic"].asInt(balance_.sellGoldByRarity[3])));
        balance_.sellGoldByRarity[4] = std::max(1, static_cast<int>(sg["legendary"].asInt(balance_.sellGoldByRarity[4])));
    }
    balance_.foilSellMultiplier = std::max(1.0, r["foilSellMultiplier"].asNumber(balance_.foilSellMultiplier));
    balance_.fullArtSellMultiplier = std::max(1.0, r["fullArtSellMultiplier"].asNumber(balance_.fullArtSellMultiplier));

    if (r["rules"].isObject()) {
        const auto& rl = r["rules"];
        balance_.startingPlayerHp = std::max(100, static_cast<int>(rl["startingPlayerHp"].asInt(balance_.startingPlayerHp)));
        balance_.maxPlayerHp = std::max(balance_.startingPlayerHp, static_cast<int>(rl["maxPlayerHp"].asInt(balance_.maxPlayerHp)));
        balance_.maxDeckSize = std::clamp(static_cast<int>(rl["maxDeckSize"].asInt(balance_.maxDeckSize)), 10, 60);
        balance_.maxCopiesPerCard = std::clamp(static_cast<int>(rl["maxCopiesPerCard"].asInt(balance_.maxCopiesPerCard)), 1, 10);
        balance_.basicEnergyExemptFromCopyLimit = rl["basicEnergyExemptFromCopyLimit"].asBool(balance_.basicEnergyExemptFromCopyLimit);
        balance_.maxCreatureSlots = std::clamp(static_cast<int>(rl["maxCreatureSlots"].asInt(balance_.maxCreatureSlots)), 1, 4);
        balance_.maxEquipPerCreature = std::clamp(static_cast<int>(rl["maxEquipPerCreature"].asInt(balance_.maxEquipPerCreature)), 1, 4);
        balance_.maxTrapSlots = std::clamp(static_cast<int>(rl["maxTrapSlots"].asInt(balance_.maxTrapSlots)), 1, 3);
        balance_.startingHandSize = std::clamp(static_cast<int>(rl["startingHandSize"].asInt(balance_.startingHandSize)), 1, 8);
        balance_.maxHandSize = std::clamp(static_cast<int>(rl["maxHandSize"].asInt(balance_.maxHandSize)), 5, 12);
        balance_.energyPlaysPerTurn = std::clamp(static_cast<int>(rl["energyPlaysPerTurn"].asInt(balance_.energyPlaysPerTurn)), 1, 5);
    }
    return true;
}

bool TcgCatalog::parseCardsJson(const std::string& text) {
    auto parsed = json::parse(text);
    if (!parsed || !parsed->isObject()) return false;
    const auto& root = *parsed;
    const std::string defaultSet = root["setCode"].str("S01");
    if (!root["cards"].isArray()) return false;

    std::vector<TcgCardDef> loaded;
    loaded.reserve(root["cards"].size());
    std::unordered_map<std::string, size_t> seenIds;
    for (const auto& obj : root["cards"].items()) {
        if (!obj.isObject()) continue;
        TcgCardDef c;
        c.id = obj["id"].str();
        if (c.id.empty() || seenIds.count(c.id)) continue;
        c.num = obj["num"].str();
        if (c.num.empty()) {
            char nb[16];
            std::snprintf(nb, sizeof(nb), "%03zu", loaded.size() + 1);
            c.num = nb;
        }
        c.setCode = obj["set"].str(defaultSet);
        c.name = tcgText(obj["name"].str(c.id).c_str());
        c.element = parseTcgElement(obj["element"].str("fire"));
        c.kind = parseCardKind(obj["kind"].str("creature"));
        c.subtype = tcgText(obj["subtype"].str(cardKindLabel(c.kind)).c_str());
        c.rarity = parseTcgRarity(obj["rarity"].str("common"));
        c.cost = std::max(0, static_cast<int>(obj["cost"].asInt(0)));
        c.elementCost = std::max(0, static_cast<int>(obj["elementCost"].asInt(0)));
        c.anyCost = std::max(0, static_cast<int>(obj["anyCost"].asInt(std::max(0, c.cost - c.elementCost))));
        if (c.elementCost + c.anyCost != c.cost) {
            c.cost = c.elementCost + c.anyCost;
        }
        c.atk = std::max(0, static_cast<int>(obj["atk"].asInt(0)));
        c.hp = std::max(0, static_cast<int>(obj["hp"].asInt(0)));
        c.equipSlot = parseEquipSlot(obj["equipSlot"].str());
        c.trigger = parseTrapTrigger(obj["trigger"].str());
        c.effectId = parseEffectId(obj["effectId"].str("none"));
        c.effectParam = static_cast<int>(obj["effectParam"].asInt(0));
        c.effectParam2 = static_cast<int>(obj["effectParam2"].asInt(0));
        c.hasFullArt = obj["hasFullArt"].asBool(false);
        c.text = tcgText(obj["text"].str().c_str());
        c.flavor = tcgText(obj["flavor"].str().c_str());
        if (c.isBasicEnergy()) c.hasFullArt = false;

        if (obj["keywords"].isArray()) {
            for (const auto& kw : obj["keywords"].items()) {
                const std::string k = kw.str();
                if (k == "pierce")    c.keywords |= kKwPierce;
                else if (k == "stealth")   c.keywords |= kKwStealth;
                else if (k == "lifesteal") c.keywords |= kKwLifesteal;
            }
        }
        seenIds[c.id] = loaded.size();
        loaded.push_back(std::move(c));
    }

    if (loaded.empty()) return false;
    cards_ = std::move(loaded);
    return true;
}

void TcgCatalog::rebuildIndices() {
    idIndex_.clear();
    energyPool_.clear();
    for (auto& pool : nonEnergyRarityPools_) pool.clear();

    for (size_t i = 0; i < cards_.size(); ++i) {
        const auto& c = cards_[i];
        idIndex_[c.id] = i;
        if (c.isBasicEnergy()) {
            energyPool_.push_back(i);
        } else {
            const size_t rIdx = static_cast<size_t>(c.rarity);
            if (rIdx < nonEnergyRarityPools_.size()) {
                nonEnergyRarityPools_[rIdx].push_back(i);
            }
        }
    }
}

const TcgCardDef* TcgCatalog::findCard(const std::string& id) const {
    auto it = idIndex_.find(id);
    if (it == idIndex_.end() || it->second >= cards_.size()) return nullptr;
    return &cards_[it->second];
}

int TcgCatalog::sellValueGold(const std::string& cardId, bool foil, bool fullArt) const {
    const TcgCardDef* def = findCard(cardId);
    const size_t rIdx = def ? static_cast<size_t>(def->rarity) : 0u;
    double val = static_cast<double>(balance_.sellGoldByRarity[rIdx < kRarityCount ? rIdx : 0u]);
    if (fullArt) {
        val *= balance_.fullArtSellMultiplier;
    } else if (foil) {
        val *= balance_.foilSellMultiplier;
    }
    return std::max(1, static_cast<int>(std::lround(val)));
}

int TcgCatalog::ownedCount(const TcgProfile& profile, const TcgCardVariantKey& key) const {
    for (const auto& e : profile.collection) {
        if (e.cardId == key.cardId && e.foil == key.foil && e.fullArt == key.fullArt) {
            return std::max(0, e.count);
        }
    }
    return 0;
}

int TcgCatalog::ownedTotalForCardId(const TcgProfile& profile, const std::string& cardId) const {
    int total = 0;
    for (const auto& e : profile.collection) {
        if (e.cardId == cardId && e.count > 0) total += e.count;
    }
    return total;
}

int TcgCatalog::maxCopiesUsedInDecks(const TcgProfile& profile, const TcgCardVariantKey& key) const {
    int maxUsed = 0;
    for (const auto& deck : profile.decks) {
        int used = 0;
        for (const auto& c : deck.cards) {
            if (c == key) ++used;
        }
        maxUsed = std::max(maxUsed, used);
    }
    return maxUsed;
}

int TcgCatalog::copiesUsedInActiveDeck(const TcgProfile& profile, const TcgCardVariantKey& key) const {
    if (profile.decks.empty()) return 0;
    const int idx = std::clamp(profile.activeDeckIdx, 0, static_cast<int>(profile.decks.size()) - 1);
    int used = 0;
    for (const auto& c : profile.decks[static_cast<size_t>(idx)].cards) {
        if (c == key) ++used;
    }
    return used;
}

bool TcgCatalog::canSellVariant(const TcgProfile& profile, const TcgCardVariantKey& key, int& outAvailableToSell) const {
    const int owned = ownedCount(profile, key);
    const int lockedInActive = copiesUsedInActiveDeck(profile, key);
    outAvailableToSell = std::max(0, owned - lockedInActive);
    return outAvailableToSell > 0;
}

void TcgCatalog::addCardToCollection(TcgProfile& profile, const TcgCardVariantKey& key, int delta) const {
    if (key.cardId.empty() || delta == 0) return;
    TcgCardVariantKey norm = key;
    if (norm.fullArt) norm.foil = false;
    for (auto it = profile.collection.begin(); it != profile.collection.end(); ++it) {
        if (it->cardId == norm.cardId && it->foil == norm.foil && it->fullArt == norm.fullArt) {
            it->count += delta;
            if (it->count <= 0) {
                profile.collection.erase(it);
            }
            return;
        }
    }
    if (delta > 0) {
        profile.collection.push_back(TcgCollectionEntry{norm.cardId, norm.foil, norm.fullArt, delta});
    }
}

bool TcgCatalog::sellOneFromCollection(TcgProfile& profile, const TcgCardVariantKey& key, int& outGoldEarned) const {
    outGoldEarned = 0;
    int avail = 0;
    if (!canSellVariant(profile, key, avail) || avail <= 0) return false;
    const int price = sellValueGold(key.cardId, key.foil, key.fullArt);
    addCardToCollection(profile, key, -1);

    // Keep any non-active decks consistent if their copy count exceeded the new owned total
    const int remainingOwned = ownedCount(profile, key);
    const int activeIdx = profile.decks.empty()
                              ? -1
                              : std::clamp(profile.activeDeckIdx, 0, static_cast<int>(profile.decks.size()) - 1);
    for (size_t di = 0; di < profile.decks.size(); ++di) {
        if (static_cast<int>(di) == activeIdx) continue;
        auto& cards = profile.decks[di].cards;
        int seen = 0;
        cards.erase(std::remove_if(cards.begin(), cards.end(), [&](const TcgCardVariantKey& ck) {
            if (ck == key) {
                ++seen;
                return seen > remainingOwned;
            }
            return false;
        }), cards.end());
    }

    outGoldEarned = price;
    return true;
}

bool TcgCatalog::ensureStarterDeckGranted(TcgProfile& profile) const {
    static constexpr const char* kDefaultDeckNames[4] = {
        "Chama da Aurora", "Deck Personalizado 2", "Deck Personalizado 3", "Deck Personalizado 4"
    };

    if (profile.starterGranted) {
        // Starter was already granted once: only guarantee the 4 deck slots exist;
        // NEVER re-populate phantom unowned cards if the user emptied their deck / sold cards.
        while (profile.decks.size() < 4) {
            TcgDeck d;
            d.name = kDefaultDeckNames[profile.decks.size()];
            profile.decks.push_back(std::move(d));
        }
        profile.activeDeckIdx = std::clamp(profile.activeDeckIdx, 0, static_cast<int>(profile.decks.size()) - 1);
        return false;
    }

    // Curated 30-card Free Starter Deck "Chama da Aurora" (Fire + Light dual-element synergy!)
    // Includes Cost-0 Base creatures, hybrid costs, Energy-transfer spell, Equipment (Weapon + Armor),
    // Field, and 2 Optional Traps so the player experiences EVERY mechanic immediately!
    struct StarterSpec { const char* id; int qty; };
    static constexpr StarterSpec kStarter[] = {
        {"s01_096", 5}, // Energia de Fogo
        {"s01_099", 5}, // Energia da Luz
        {"s01_051", 2}, // Goblin Saqueador (Cost 0 Fire Base)
        {"s01_041", 2}, // Batedor Ígneo (Cost 0 Fire Base)
        {"s01_054", 2}, // Escudeiro do Reino (Cost 0 Light Base)
        {"s01_059", 1}, // Acólito da Luz (Cost 0 Light Base)
        {"s01_044", 2}, // Paladino da Aurora (Cost 0 Light Base)
        {"s01_016", 1}, // Cavaleiro das Cinzas (Cost 2 Fire Rare)
        {"s01_031", 1}, // Cavaleiro Templário (Cost 2 Light Rare)
        {"s01_061", 2}, // Canalizar Brasas (Cost 1 Energy-transfer Spell)
        {"s01_064", 1}, // Bênção da Alvorada (Cost 1 Light Heal Spell)
        {"s01_066", 1}, // Bola de Fogo (Cost 2 Fire Damage Spell)
        {"s01_076", 1}, // Lança Flamejante (Cost 2 Fire Weapon +600 ATK)
        {"s01_084", 1}, // Elmo do Guardião (Cost 1 Light Armor +400 HP)
        {"s01_086", 1}, // Forja dos Anões (Cost 2 Fire Field)
        {"s01_091", 1}, // Explosão Rúnica (Cost 2 Fire Optional Trap)
        {"s01_094", 1}, // Escudo Divino (Cost 2 Light Optional Trap)
    };

    TcgDeck starter;
    starter.name = "Chama da Aurora";
    starter.cards.reserve(30);
    for (const auto& s : kStarter) {
        if (!findCard(s.id)) continue;
        TcgCardVariantKey key{s.id, false, false};
        addCardToCollection(profile, key, s.qty);
        for (int i = 0; i < s.qty; ++i) {
            starter.cards.push_back(key);
        }
    }

    if (profile.decks.empty()) {
        profile.decks.push_back(std::move(starter));
        profile.activeDeckIdx = 0;
    } else if (profile.decks[0].cards.empty()) {
        profile.decks[0] = std::move(starter);
    }

    // Ensure 4 deck slots exist for easy customization
    while (profile.decks.size() < 4) {
        TcgDeck d;
        d.name = kDefaultDeckNames[profile.decks.size()];
        profile.decks.push_back(std::move(d));
    }

    profile.starterGranted = true;
    return true;
}

bool TcgCatalog::validateDeck(const TcgDeck& deck, const TcgProfile& profile, std::string& outReason) const {
    if (static_cast<int>(deck.cards.size()) != balance_.maxDeckSize) {
        outReason = tcgText("O deck precisa ter exatamente ") + std::to_string(balance_.maxDeckSize) +
                    tcgText(" cartas (atual: ") + std::to_string(deck.cards.size()) + ").";
        return false;
    }

    std::map<std::string, int> perCardId;
    std::map<TcgCardVariantKey, int> perVariant;
    for (const auto& ck : deck.cards) {
        const TcgCardDef* def = findCard(ck.cardId);
        if (!def) {
            outReason = tcgText("Carta desconhecida no deck: ") + ck.cardId;
            return false;
        }
        perCardId[ck.cardId]++;
        perVariant[ck]++;
    }

    for (const auto& [cid, cnt] : perCardId) {
        const TcgCardDef* def = findCard(cid);
        const bool exempt = def && def->isBasicEnergy() && balance_.basicEnergyExemptFromCopyLimit;
        if (!exempt && cnt > balance_.maxCopiesPerCard) {
            outReason = tcgText("Máximo de ") + std::to_string(balance_.maxCopiesPerCard) +
                        tcgText(" cópias por carta: ") + (def ? def->name : cid);
            return false;
        }
    }

    for (const auto& [vk, cnt] : perVariant) {
        if (cnt > ownedCount(profile, vk)) {
            const TcgCardDef* def = findCard(vk.cardId);
            outReason = tcgText("Cópias insuficientes na coleção: ") + (def ? def->name : vk.cardId);
            return false;
        }
    }

    outReason.clear();
    return true;
}

bool TcgCatalog::canAddToDeck(const TcgDeck& deck, const TcgProfile& profile,
                              const TcgCardVariantKey& key, std::string* outReason) const {
    const TcgCardDef* def = findCard(key.cardId);
    if (!def) {
        if (outReason) *outReason = tcgText("Carta inválida.");
        return false;
    }
    if (static_cast<int>(deck.cards.size()) >= balance_.maxDeckSize) {
        if (outReason) *outReason = tcgText("Deck cheio (") + std::to_string(balance_.maxDeckSize) + tcgText(" cartas).");
        return false;
    }

    int variantInDeck = 0;
    int cardIdInDeck = 0;
    for (const auto& c : deck.cards) {
        if (c.cardId == key.cardId) ++cardIdInDeck;
        if (c == key) ++variantInDeck;
    }

    const int owned = ownedCount(profile, key);
    if (variantInDeck >= owned) {
        if (outReason) *outReason = tcgText("Você não possui mais cópias desta variante.");
        return false;
    }

    const bool exempt = def->isBasicEnergy() && balance_.basicEnergyExemptFromCopyLimit;
    if (!exempt && cardIdInDeck >= balance_.maxCopiesPerCard) {
        if (outReason) *outReason = tcgText("Limite de ") + std::to_string(balance_.maxCopiesPerCard) + tcgText(" cópias desta carta no deck.");
        return false;
    }

    return true;
}

void TcgCatalog::autoCompleteDeck(TcgDeck& deck, const TcgProfile& profile) const {
    // Fill remaining deck slots cleanly with owned cards (prioritizing Basic Energies up to 10, then Cost-0 creatures, then highest rarity)
    std::vector<TcgCollectionEntry> sorted = profile.collection;
    std::sort(sorted.begin(), sorted.end(), [&](const TcgCollectionEntry& a, const TcgCollectionEntry& b) {
        const TcgCardDef* da = findCard(a.cardId);
        const TcgCardDef* db = findCard(b.cardId);
        if (!da || !db) return a.cardId < b.cardId;
        if (da->isBasicEnergy() != db->isBasicEnergy()) return da->isBasicEnergy() > db->isBasicEnergy();
        if (a.fullArt != b.fullArt) return a.fullArt > b.fullArt;
        if (a.foil != b.foil) return a.foil > b.foil;
        if (da->rarity != db->rarity) return static_cast<int>(da->rarity) > static_cast<int>(db->rarity);
        return da->cost < db->cost;
    });

    int energyInDeck = 0;
    for (const auto& ck : deck.cards) {
        const TcgCardDef* d = findCard(ck.cardId);
        if (d && d->isBasicEnergy()) ++energyInDeck;
    }

    // Pass 1: bring Basic Energies up to ~10
    for (const auto& e : sorted) {
        if (static_cast<int>(deck.cards.size()) >= balance_.maxDeckSize || energyInDeck >= 10) break;
        const TcgCardDef* d = findCard(e.cardId);
        if (!d || !d->isBasicEnergy()) continue;
        const TcgCardVariantKey key = e.key();
        while (static_cast<int>(deck.cards.size()) < balance_.maxDeckSize && energyInDeck < 10 &&
               canAddToDeck(deck, profile, key)) {
            deck.cards.push_back(key);
            ++energyInDeck;
        }
    }

    // Pass 2: fill non-energies (preferring creatures & spells)
    for (const auto& e : sorted) {
        if (static_cast<int>(deck.cards.size()) >= balance_.maxDeckSize) break;
        const TcgCardDef* d = findCard(e.cardId);
        if (!d || d->isBasicEnergy()) continue;
        const TcgCardVariantKey key = e.key();
        while (static_cast<int>(deck.cards.size()) < balance_.maxDeckSize &&
               canAddToDeck(deck, profile, key)) {
            deck.cards.push_back(key);
        }
    }

    // Pass 3: top up with remaining energies if still under 30
    for (const auto& e : sorted) {
        if (static_cast<int>(deck.cards.size()) >= balance_.maxDeckSize) break;
        const TcgCardVariantKey key = e.key();
        while (static_cast<int>(deck.cards.size()) < balance_.maxDeckSize &&
               canAddToDeck(deck, profile, key)) {
            deck.cards.push_back(key);
        }
    }
}

TcgRarity TcgCatalog::rollRarityPureLuck(uint32_t& rngState) const {
    double total = 0.0;
    for (double p : balance_.rarityProbPct) total += std::max(0.0, p);
    if (total <= 0.0) return TcgRarity::Common;

    const double roll = nextUnitDouble(rngState) * total;
    // Check from Legendary downward (matches blueprint exact threshold structure)
    double acc = 0.0;
    for (int i = kRarityCount - 1; i >= 0; --i) {
        acc += std::max(0.0, balance_.rarityProbPct[static_cast<size_t>(i)]);
        if (roll < acc) {
            return static_cast<TcgRarity>(i);
        }
    }
    return TcgRarity::Common;
}

std::vector<TcgBoosterPull> TcgCatalog::openBoosterPack(TcgProfile& profile, uint32_t& rngState) const {
    std::vector<TcgBoosterPull> pack;
    if (cards_.empty()) return pack;
    pack.reserve(static_cast<size_t>(balance_.cardsPerPack));

    auto pullFromCard = [&](const TcgCardDef& card) {
        const bool isFullArt = !card.isBasicEnergy() && card.hasFullArt &&
                               ((nextUnitDouble(rngState) * 100.0) < balance_.fullArtChancePct);
        const bool isFoil = !isFullArt && ((nextUnitDouble(rngState) * 100.0) < balance_.foilChancePct);
        const TcgCardVariantKey key{card.id, isFoil, isFullArt};
        const bool isNew = (ownedCount(profile, key) == 0);
        addCardToCollection(profile, key, 1);
        pack.push_back(TcgBoosterPull{card.id, card.rarity, isFoil, isFullArt, isNew});
    };

    // Guaranteed Basic Energy slots (default 1) — Foil rolled independently (Basic Energies never Full-Art)
    for (int i = 0; i < balance_.guaranteedEnergySlots && static_cast<int>(pack.size()) < balance_.cardsPerPack; ++i) {
        if (!energyPool_.empty()) {
            const size_t pick = energyPool_[nextRng(rngState) % energyPool_.size()];
            pullFromCard(cards_[pick]);
        }
    }

    // Remaining slots (default 4): 100% PURE LUCK independent RNG — NO guaranteed rare, NO pity!
    while (static_cast<int>(pack.size()) < balance_.cardsPerPack) {
        TcgRarity rar = rollRarityPureLuck(rngState);
        const auto& pool = nonEnergyRarityPools_[static_cast<size_t>(rar)];
        if (!pool.empty()) {
            const size_t pick = pool[nextRng(rngState) % pool.size()];
            pullFromCard(cards_[pick]);
        } else {
            // Fallback only if user emptied a rarity pool in custom cards.json
            const size_t pick = nextRng(rngState) % cards_.size();
            pullFromCard(cards_[pick]);
        }
    }

    profile.packsOpened += 1;
    return pack;
}

TcgDeck TcgCatalog::buildAiDeck(TcgAiTier tier) const {
    struct Entry { const char* id; int qty; bool foil; bool fullArt; };
    std::vector<Entry> list;
    TcgDeck deck;

    if (tier == TcgAiTier::Apprentice) {
        deck.name = tcgText("Guardas da Floresta");
        list = {
            {"s01_098", 5, false, false}, {"s01_097", 5, false, false},
            {"s01_053", 3, false, false}, {"s01_052", 3, false, false},
            {"s01_058", 2, false, false}, {"s01_057", 2, false, false},
            {"s01_043", 2, false, false}, {"s01_047", 2, false, false},
            {"s01_062", 2, false, false}, {"s01_063", 1, false, false},
            {"s01_083", 1, false, false}, {"s01_088", 1, false, false},
            {"s01_093", 1, false, false},
        };
    } else if (tier == TcgAiTier::Knight) {
        deck.name = tcgText("Lâmina Rubra e Sombra");
        list = {
            {"s01_096", 5, false, false}, {"s01_100", 5, false, false},
            {"s01_041", 2, false, false}, {"s01_045", 2, false, false},
            {"s01_051", 2, false, false}, {"s01_055", 2, false, false},
            {"s01_016", 2, false, false}, {"s01_036", 2, false, false},
            {"s01_006", 1, true,  false}, {"s01_015", 1, false, false},
            {"s01_061", 1, false, false}, {"s01_066", 1, false, false},
            {"s01_070", 1, false, false}, {"s01_080", 1, false, true},
            {"s01_086", 1, false, false}, {"s01_091", 1, false, false},
        };
    } else {
        deck.name = tcgText("Conselho Lendário");
        list = {
            {"s01_096", 5, true,  false}, {"s01_099", 5, true,  false},
            {"s01_044", 3, false, true},  {"s01_041", 2, false, false},
            {"s01_016", 2, false, false}, {"s01_031", 2, false, false},
            {"s01_009", 2, true,  false}, {"s01_006", 1, true,  false},
            {"s01_001", 1, false, true},  {"s01_004", 1, false, true},
            {"s01_061", 1, false, false}, {"s01_066", 1, false, false},
            {"s01_071", 1, false, false}, {"s01_076", 1, false, false},
            {"s01_089", 1, false, false}, {"s01_094", 1, false, false},
        };
    }

    for (const auto& e : list) {
        const TcgCardDef* def = findCard(e.id);
        if (!def) continue;
        const bool fa = e.fullArt && !def->isBasicEnergy() && def->hasFullArt;
        const bool foil = e.foil && !fa;
        for (int i = 0; i < e.qty && static_cast<int>(deck.cards.size()) < balance_.maxDeckSize; ++i) {
            deck.cards.push_back(TcgCardVariantKey{e.id, foil, fa});
        }
    }
    return deck;
}

std::string TcgCatalog::resolveCardArtPath(const std::string& cardId, bool fullArt) const {
    if (cardId.empty()) return {};
    const std::string sub = std::string("set01/") + (fullArt ? "fullart/" : "cards/") + cardId + ".png";
    // Check user override directory first, then resolved asset base, then fallback candidates
    const std::string dataDir = platform::dataDir();
    if (!dataDir.empty()) {
        const std::string userPath = dataDir + "/tcg/" + sub;
        if (fs::isFile(userPath)) return userPath;
    }
    if (!assetBaseDir_.empty()) {
        const std::string basePath = assetBaseDir_ + "/" + sub;
        if (fs::isFile(basePath)) return basePath;
    }
    return findFirstExistingFile(sub);
}

std::string TcgCatalog::resolveBoosterArtPath(const std::string& setCode) const {
    std::string folder = "set01";
    if (!setCode.empty()) {
        std::string lower;
        lower.reserve(setCode.size());
        for (char ch : setCode) {
            lower.push_back((ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch);
        }
        if (lower != "s01") {
            if (lower.size() >= 2 && lower[0] == 's') {
                folder = "set" + lower.substr(1);
            } else {
                folder = lower;
            }
        }
    }
    const std::string sub = folder + "/booster_pack.png";
    const std::string dataDir = platform::dataDir();
    if (!dataDir.empty()) {
        const std::string userPath = dataDir + "/tcg/" + sub;
        if (fs::isFile(userPath)) return userPath;
    }
    if (!assetBaseDir_.empty()) {
        const std::string basePath = assetBaseDir_ + "/" + sub;
        if (fs::isFile(basePath)) return basePath;
    }
    return findFirstExistingFile(sub);
}

namespace {
std::mutex g_sharedCatalogMutex;
TcgCatalog g_sharedCatalog;
bool g_sharedLoaded = false;
ui::Language g_catalogLanguage = ui::Language::Count;
} // namespace

const TcgCatalog& TcgCatalog::shared() {
    std::lock_guard<std::mutex> lock(g_sharedCatalogMutex);
    if (!g_sharedLoaded || g_catalogLanguage != ui::language()) {
        g_catalogLanguage = ui::language();
        g_sharedCatalog.loadDefault();
        g_sharedLoaded = true;
    }
    return g_sharedCatalog;
}

bool TcgCatalog::reloadShared() {
    std::lock_guard<std::mutex> lock(g_sharedCatalogMutex);
    g_catalogLanguage = ui::language();
    const bool ok = g_sharedCatalog.loadDefault();
    g_sharedLoaded = true;
    return ok;
}

} // namespace xc::loft::tcg
