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
#include <string_view>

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
    if (r.has("guaranteedHitLastSlot")) {
        balance_.guaranteedHitLastSlot = r["guaranteedHitLastSlot"].asBool(true);
    }
    if (r["winGoldRewardByTier"].isObject()) {
        const auto& wg = r["winGoldRewardByTier"];
        balance_.winGoldRewardByTier[0] = std::max(0, static_cast<int>(wg["apprentice"].asInt(balance_.winGoldRewardByTier[0])));
        balance_.winGoldRewardByTier[1] = std::max(0, static_cast<int>(wg["knight"].asInt(balance_.winGoldRewardByTier[1])));
        balance_.winGoldRewardByTier[2] = std::max(0, static_cast<int>(wg["archmage"].asInt(balance_.winGoldRewardByTier[2])));
        balance_.winGoldRewardByTier[3] = std::max(0, static_cast<int>(wg["grandmaster"].asInt(balance_.winGoldRewardByTier[3])));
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
                else if (k == "freeze")    c.keywords |= kKwFreeze;
                else if (k == "guard")     c.keywords |= kKwGuard;
                else if (k == "rush")      c.keywords |= kKwRush;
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
    int lockedInDecks = copiesUsedInActiveDeck(profile, key);
    for (const auto& dk : profile.decks) {
        int cnt = 0;
        for (const auto& ck : dk.cards) {
            if (ck == key) ++cnt;
        }
        lockedInDecks = std::max(lockedInDecks, cnt);
    }
    outAvailableToSell = std::max(0, owned - lockedInDecks);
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
    static constexpr const char* kDefaultDeckNames[5] = {
        "Chama da Aurora", "Deck Personalizado 2", "Deck Personalizado 3", "Deck Personalizado 4", "Deck Personalizado 5"
    };

    struct StarterSpec { const char* id; int qty; };
    static constexpr StarterSpec kLegacyStarterV1[] = {
        {"s01_096", 5}, {"s01_099", 5}, {"s01_051", 2}, {"s01_041", 2},
        {"s01_054", 2}, {"s01_059", 1}, {"s01_044", 2}, {"s01_016", 1},
        {"s01_031", 1}, {"s01_061", 2}, {"s01_064", 1}, {"s01_066", 1},
        {"s01_076", 1}, {"s01_084", 1}, {"s01_086", 1}, {"s01_091", 1},
        {"s01_094", 1},
    };

    if (profile.starterGranted) {
        // Safe automatic migration: ONLY upgrade decks whose 30-card list still matches the untouched v1 starter.
        bool migrated = false;
        std::map<std::string, int> v1Counts;
        for (const auto& s : kLegacyStarterV1) v1Counts[s.id] = s.qty;
        for (auto& deck : profile.decks) {
            if (deck.cards.size() != 30) continue;
            std::map<std::string, int> curCounts;
            for (const auto& c : deck.cards) ++curCounts[c.cardId];
            if (curCounts != v1Counts) continue;
            auto swapOne = [&](const char* outId, const char* inId) {
                if (!findCard(inId)) return;
                for (auto& c : deck.cards) {
                    if (c.cardId == outId) {
                        c = TcgCardVariantKey{inId, false, false};
                        if (ownedCount(profile, c) < 1) {
                            addCardToCollection(profile, c, 1);
                        }
                        break;
                    }
                }
            };
            swapOne("s01_061", "s01_020"); // -1 Canalizar Brasas -> +1 Cão Infernal
            swapOne("s01_064", "s01_034"); // -1 Bênção da Alvorada -> +1 Sentinela Alada
            swapOne("s01_091", "s01_032"); // -1 Explosão Rúnica -> +1 Grifo Real
            migrated = true;
        }
        // Starter was already granted once: only guarantee the 5 deck slots exist (1 per element);
        // NEVER re-populate phantom unowned cards if the user emptied their deck / sold cards.
        while (profile.decks.size() < 5) {
            TcgDeck d;
            d.name = kDefaultDeckNames[profile.decks.size()];
            profile.decks.push_back(std::move(d));
        }
        profile.activeDeckIdx = std::clamp(profile.activeDeckIdx, 0, static_cast<int>(profile.decks.size()) - 1);
        return migrated;
    }

    // Curated 30-card Free Starter Deck "Chama da Aurora" (Fire + Light dual-element synergy!)
    // Includes 10 Energies, 14 Creatures (Cost 0/1/2 curve + Rush/Guard/Draw), Spells, Equipment, Field, and Optional Trap.
    static constexpr StarterSpec kStarter[] = {
        {"s01_096", 5}, // Energia de Fogo
        {"s01_099", 5}, // Energia da Luz
        {"s01_051", 2}, // Goblin Saqueador (Cost 0 Fire Base)
        {"s01_041", 2}, // Batedor Ígneo (Cost 0 Fire Base)
        {"s01_054", 2}, // Escudeiro do Reino (Cost 0 Light Guard)
        {"s01_059", 1}, // Acólito da Luz (Cost 0 Light Base)
        {"s01_044", 2}, // Paladino da Aurora (Cost 0 Light Base)
        {"s01_020", 1}, // Cão Infernal (Cost 1 Fire Rush)
        {"s01_034", 1}, // Sentinela Alada (Cost 1 Light Rush)
        {"s01_016", 1}, // Cavaleiro das Cinzas (Cost 2 Fire Rare)
        {"s01_031", 1}, // Cavaleiro Templário (Cost 2 Light Guard)
        {"s01_032", 1}, // Grifo Real (Cost 2 Light Draw)
        {"s01_061", 1}, // Canalizar Brasas (Cost 1 Energy-transfer Spell)
        {"s01_066", 1}, // Bola de Fogo (Cost 2 Fire Damage Spell)
        {"s01_076", 1}, // Lança Flamejante (Cost 2 Fire Weapon +600 ATK)
        {"s01_084", 1}, // Elmo do Guardião (Cost 1 Light Armor +400 HP)
        {"s01_086", 1}, // Forja dos Anões (Cost 2 Fire Field)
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

    // Ensure 5 deck slots exist (1 per element) for easy customization
    while (profile.decks.size() < 5) {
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

void TcgCatalog::autoCompleteDeck(TcgDeck& deck, const TcgProfile& profile, uint8_t allowedElemMask) const {
    // Fill remaining deck slots cleanly with owned cards (respecting allowedElemMask when != 0),
    // prioritizing Basic Energies up to 10, then highest rarity & low cost, and ALWAYS grouping Basic Energies at the end!
    auto matchesMask = [&](const TcgCardDef* d) {
        if (!d) return false;
        if (allowedElemMask == 0) return true;
        return (allowedElemMask & (1u << static_cast<int>(d->element))) != 0;
    };

    std::vector<TcgCollectionEntry> sorted;
    sorted.reserve(profile.collection.size());
    for (const auto& e : profile.collection) {
        if (matchesMask(findCard(e.cardId))) sorted.push_back(e);
    }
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

    // Pass 1: bring Basic Energies up to ~10 (matching active element filters!)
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

    // Pass 2: fill non-energies (creatures, spells, equipment, fields, traps matching active element filters!)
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

    // Pass 3: top up with remaining matching energies if still under 30
    for (const auto& e : sorted) {
        if (static_cast<int>(deck.cards.size()) >= balance_.maxDeckSize) break;
        const TcgCardVariantKey key = e.key();
        while (static_cast<int>(deck.cards.size()) < balance_.maxDeckSize &&
               canAddToDeck(deck, profile, key)) {
            deck.cards.push_back(key);
        }
    }

    // Always place Basic Energies grouped cleanly at the END of the deck!
    std::stable_sort(deck.cards.begin(), deck.cards.end(), [&](const TcgCardVariantKey& a, const TcgCardVariantKey& b) {
        const TcgCardDef* da = findCard(a.cardId);
        const TcgCardDef* db = findCard(b.cardId);
        const bool ea = da && da->isBasicEnergy();
        const bool eb = db && db->isBasicEnergy();
        if (ea != eb) return !ea; // Non-energies first, Basic Energies always at the END!
        if (ea && eb && da->element != db->element) return static_cast<int>(da->element) < static_cast<int>(db->element);
        return false;
    });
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

    auto rollHitRarity = [&]() -> TcgRarity {
        double total = 0.0;
        for (size_t i = static_cast<size_t>(TcgRarity::Uncommon); i < kRarityCount; ++i) {
            total += std::max(0.0, balance_.rarityProbPct[i]);
        }
        if (total <= 0.0) return TcgRarity::Uncommon;
        double pick = nextUnitDouble(rngState) * total;
        double acc = 0.0;
        for (size_t i = static_cast<size_t>(TcgRarity::Uncommon); i < kRarityCount; ++i) {
            acc += std::max(0.0, balance_.rarityProbPct[i]);
            if (pick <= acc) return static_cast<TcgRarity>(i);
        }
        return TcgRarity::Uncommon;
    };

    // Remaining slots: standard RNG for middle slots, plus guaranteed Hit (Uncommon+) in final slot
    while (static_cast<int>(pack.size()) < balance_.cardsPerPack) {
        const bool isLastHitSlot = balance_.guaranteedHitLastSlot &&
                                   (static_cast<int>(pack.size()) == balance_.cardsPerPack - 1);
        TcgRarity rar = isLastHitSlot ? rollHitRarity() : rollRarityPureLuck(rngState);
        const auto& pool = nonEnergyRarityPools_[static_cast<size_t>(rar)];
        if (!pool.empty()) {
            const size_t pick = pool[nextRng(rngState) % pool.size()];
            pullFromCard(cards_[pick]);
        } else {
            // Search non-energy pools before falling back to cards_ (which includes Basic Energy).
            bool picked = false;
            if (isLastHitSlot) {
                for (size_t r = static_cast<size_t>(TcgRarity::Uncommon); r < kRarityCount; ++r) {
                    const auto& alt = nonEnergyRarityPools_[r];
                    if (!alt.empty()) {
                        pullFromCard(cards_[alt[nextRng(rngState) % alt.size()]]);
                        picked = true;
                        break;
                    }
                }
            }
            if (!picked) {
                for (size_t r = 0; r < kRarityCount; ++r) {
                    const auto& alt = nonEnergyRarityPools_[r];
                    if (!alt.empty()) {
                        pullFromCard(cards_[alt[nextRng(rngState) % alt.size()]]);
                        picked = true;
                        break;
                    }
                }
            }
            if (!picked) {
                const size_t pick = nextRng(rngState) % cards_.size();
                pullFromCard(cards_[pick]);
            }
        }
    }

    // Always sort the pack so Basic Energies come first and the rarest pull is always at the final slot.
    std::stable_sort(pack.begin(), pack.end(), [&](const TcgBoosterPull& a, const TcgBoosterPull& b) {
        const TcgCardDef* da = findCard(a.cardId);
        const TcgCardDef* db = findCard(b.cardId);
        const int aBasic = (da && da->isBasicEnergy()) ? 0 : 1;
        const int bBasic = (db && db->isBasicEnergy()) ? 0 : 1;
        if (aBasic != bBasic) return aBasic < bBasic;
        if (a.rarity != b.rarity) return static_cast<int>(a.rarity) < static_cast<int>(b.rarity);
        if (a.fullArt != b.fullArt) return !a.fullArt && b.fullArt;
        if (a.foil != b.foil) return !a.foil && b.foil;
        return false;
    });

    profile.packsOpened += 1;
    return pack;
}

namespace {

constexpr int64_t kWeeklyEpochOffsetUtc = 345600LL; // Monday 1970-01-05 00:00:00 UTC
constexpr int64_t kWeeklySeconds = 604800LL;

struct WeeklyThemeDef {
    const char* id;
    TcgElement element;
    bool allElements;
    const char* sourceTitle;
};

constexpr std::array<WeeklyThemeDef, kWeeklyThemeCount> kWeeklyThemes = {{
    {"flame",  TcgElement::Fire,   false, "Coleção da Chama"},
    {"frost",  TcgElement::Frost,  false, "Coleção Glacial"},
    {"nature", TcgElement::Nature, false, "Coleção Silvestre"},
    {"solar",  TcgElement::Light,  false, "Coleção Solar"},
    {"umbral", TcgElement::Shadow, false, "Coleção Umbral"},
    {"royal",  TcgElement::Light,  true,  "Coleção Real"},
}};

uint32_t weeklyMix32(uint32_t value) {
    uint32_t x = value + 0x9E3779B9u;
    x = (x ^ (x >> 16)) * 0x85EBCA6Bu;
    x = (x ^ (x >> 13)) * 0xC2B2AE35u;
    return x ^ (x >> 16);
}

std::string isoWeekKeyFromMonday(int64_t weekStart) {
    const int64_t thuDays = (weekStart + 3 * 86400LL) / 86400LL;
    const int64_t z = thuDays + 719468LL;
    const int64_t era = (z >= 0 ? z : z - 146096LL) / 146097LL;
    const int64_t doe = z - era * 146097LL;
    const int64_t yoe = (doe - doe / 1460LL + doe / 36524LL - doe / 146096LL) / 365LL;
    const int64_t y = yoe + era * 400LL;
    const int64_t doy = doe - (365LL * yoe + yoe / 4LL - yoe / 100LL);
    const int64_t mp = (5LL * doy + 2LL) / 153LL;
    const int64_t m = mp + (mp < 10LL ? 3LL : -9LL);
    const int64_t year = y + (m <= 2LL ? 1LL : 0LL);
    const int64_t y0 = year - 1LL;
    const int64_t leaps = y0 / 4LL - y0 / 100LL + y0 / 400LL - (1969LL / 4LL - 1969LL / 100LL + 1969LL / 400LL);
    const int64_t jan1Days = (year - 1970LL) * 365LL + leaps;
    const int64_t isoWeek = 1LL + (thuDays - jan1Days) / 7LL;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04lld-W%02lld",
                  static_cast<long long>(year), static_cast<long long>(isoWeek));
    return std::string(buf);
}

std::string extractCardSetCode(const std::string& cardId) {
    const size_t pos = cardId.find('_');
    if (pos == std::string::npos || pos == 0) return "S01";
    std::string out = cardId.substr(0, pos);
    for (char& ch : out) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    return out;
}

} // namespace

const char* TcgCatalog::weeklyThemeSourceTitle(const std::string& themeId,
                                               TcgElement* outElem,
                                               bool* outAllElements) {
    for (const auto& t : kWeeklyThemes) {
        if (themeId == t.id) {
            if (outElem) *outElem = t.element;
            if (outAllElements) *outAllElements = t.allElements;
            return t.sourceTitle;
        }
    }
    if (outElem) *outElem = kWeeklyThemes[0].element;
    if (outAllElements) *outAllElements = kWeeklyThemes[0].allElements;
    return kWeeklyThemes[0].sourceTitle;
}

TcgWeeklyShopState TcgCatalog::buildWeeklyShop(int64_t nowEpochSec, const TcgProfile* profile) const {
    const int64_t clamped = std::max<int64_t>(kWeeklyEpochOffsetUtc, nowEpochSec);
    const int64_t weekIndex = (clamped - kWeeklyEpochOffsetUtc) / kWeeklySeconds;
    const int64_t weekStart = kWeeklyEpochOffsetUtc + weekIndex * kWeeklySeconds;
    const int64_t renewsAt = weekStart + kWeeklySeconds;

    TcgWeeklyShopState out;
    out.weekIndex = weekIndex;
    out.weekKey = isoWeekKeyFromMonday(weekStart);
    out.renewsAt = renewsAt;

    constexpr std::array<TcgRarity, kWeeklyShopSlotCount> kSlotRarities = {
        TcgRarity::Common, TcgRarity::Uncommon, TcgRarity::Rare
    };
    constexpr std::array<int, kWeeklyShopSlotCount> kSlotPrices = {35, 90, 250};

    struct EligibleCard {
        std::string id;
        std::string setCode;
        TcgRarity rarity;
        TcgElement element;
    };
    std::vector<EligibleCard> sortedCards;
    sortedCards.reserve(cards_.size());
    for (const auto& c : cards_) {
        if (c.isBasicEnergy() || c.kind == TcgCardKind::Energy) continue;
        if (c.rarity != TcgRarity::Common && c.rarity != TcgRarity::Uncommon && c.rarity != TcgRarity::Rare) continue;
        if (c.id.empty() || c.id.find('@') != std::string::npos) continue;
        sortedCards.push_back({c.id, extractCardSetCode(c.id), c.rarity, c.element});
    }
    std::sort(sortedCards.begin(), sortedCards.end(),
              [](const EligibleCard& a, const EligibleCard& b) { return a.id < b.id; });

    std::vector<std::string> sets;
    std::array<std::vector<const EligibleCard*>, kWeeklyShopSlotCount> globalPools;
    std::map<std::pair<std::string, int>, std::vector<const EligibleCard*>> setPools;
    for (const auto& ec : sortedCards) {
        if (std::find(sets.begin(), sets.end(), ec.setCode) == sets.end()) {
            sets.push_back(ec.setCode);
        }
        const int slotIdx = (ec.rarity == TcgRarity::Common) ? 0 : (ec.rarity == TcgRarity::Uncommon ? 1 : 2);
        globalPools[static_cast<size_t>(slotIdx)].push_back(&ec);
        setPools[{ec.setCode, slotIdx}].push_back(&ec);
    }
    std::sort(sets.begin(), sets.end());
    if (sets.empty()) sets.push_back("S01");

    std::vector<std::string> prevCards;
    const int64_t startU = std::max<int64_t>(0, weekIndex - 6);
    for (int64_t u = startU; u <= weekIndex; ++u) {
        const size_t setIdx = static_cast<size_t>(u % static_cast<int64_t>(sets.size()));
        const std::string& setCode = sets[setIdx];
        const size_t themeIdx = static_cast<size_t>(((u / static_cast<int64_t>(sets.size())) + static_cast<int64_t>(setIdx))
                                                    % static_cast<int64_t>(kWeeklyThemes.size()));
        const auto& theme = kWeeklyThemes[themeIdx];

        std::vector<std::string> usedThisWeek;
        std::array<TcgWeeklyShopItem, kWeeklyShopSlotCount> weekPicks{};

        for (int slot = 0; slot < kWeeklyShopSlotCount; ++slot) {
            auto itSet = setPools.find({setCode, slot});
            const auto& basePool = (itSet != setPools.end() && !itSet->second.empty())
                                       ? itSet->second
                                       : globalPools[static_cast<size_t>(slot)];

            std::vector<std::string> themedPool;
            for (const EligibleCard* ec : basePool) {
                if (theme.allElements || ec->element == theme.element) {
                    themedPool.push_back(ec->id);
                }
            }
            if (themedPool.empty()) {
                for (const EligibleCard* ec : basePool) themedPool.push_back(ec->id);
            }

            auto notUsed = [&](const std::string& cid) {
                return std::find(prevCards.begin(), prevCards.end(), cid) == prevCards.end() &&
                       std::find(usedThisWeek.begin(), usedThisWeek.end(), cid) == usedThisWeek.end();
            };

            std::vector<std::string> candidates;
            for (const auto& cid : themedPool) {
                if (notUsed(cid)) candidates.push_back(cid);
            }
            if (candidates.empty()) {
                for (const EligibleCard* ec : basePool) {
                    if (notUsed(ec->id)) candidates.push_back(ec->id);
                }
            }
            if (candidates.empty()) {
                candidates = themedPool;
            }

            std::string picked;
            if (!candidates.empty()) {
                const uint32_t u32 = static_cast<uint32_t>(static_cast<uint64_t>(u) & 0xFFFFFFFFull);
                const uint32_t h = weeklyMix32(u32 * 0x045D9F3Bu + static_cast<uint32_t>(slot + 1) * 0x119DE1F3u);
                picked = candidates[h % candidates.size()];
                usedThisWeek.push_back(picked);
            }

            weekPicks[static_cast<size_t>(slot)] = TcgWeeklyShopItem{
                slot,
                picked,
                kSlotRarities[static_cast<size_t>(slot)],
                kSlotPrices[static_cast<size_t>(slot)],
                false
            };
        }

        prevCards = std::move(usedThisWeek);
        if (u == weekIndex) {
            out.setId = setCode;
            out.themeId = theme.id;
            out.themeTitle = tcgText(theme.sourceTitle);
            out.themeElement = theme.element;
            out.themeAllElements = theme.allElements;
            out.items = std::move(weekPicks);
        }
    }

    if (profile && profile->weeklyShopWeekKey == out.weekKey) {
        for (int s = 0; s < kWeeklyShopSlotCount; ++s) {
            out.items[static_cast<size_t>(s)].bought = profile->weeklyShopBought[static_cast<size_t>(s)];
        }
    }
    return out;
}

const std::array<TcgAiOpponentDef, kAiOpponentCount>& TcgCatalog::aiOpponents() {
    static constexpr std::array<TcgAiOpponentDef, kAiOpponentCount> kOpponents = {{
        {0,  TcgAiTier::Apprentice,  TcgElement::Nature, TcgElement::Frost,  "s01_053", false,
             "Bento",   "Escudeiro do Bosque",     "Patrulha da Mata",
             "Bando ágil da floresta e recrutas glaciais que ganham força lado a lado.",
             {"s01_053", "s01_043", "s01_088"}},
        {1,  TcgAiTier::Apprentice,  TcgElement::Light,  TcgElement::Fire,   "s01_044", false,
             "Íris",    "Noviça da Alvorada",      "Chama da Vigília",
             "Acólitos e ferreiros de guarda que combinam cura leve com golpes ígneos.",
             {"s01_044", "s01_046", "s01_089"}},
        {2,  TcgAiTier::Apprentice,  TcgElement::Shadow, TcgElement::Fire,   "s01_055", false,
             "Zeca",    "Vigia das Criptas",       "Beco das Brasas",
             "Ladinos furtivos e diabretes de taverna focados em dano rápido e sifão.",
             {"s01_055", "s01_050", "s01_090"}},

        {3,  TcgAiTier::Knight,      TcgElement::Fire,   TcgElement::Fire,   "s01_019", false,
             "Kael",    "Capitão da Forja",        "Forja Vulcânica",
             "Ofensiva pura de Fogo com armas descontadas na forja e dano perfurante.",
             {"s01_019", "s01_086", "s01_076"}},
        {4,  TcgAiTier::Knight,      TcgElement::Frost,  TcgElement::Light,  "s01_021", false,
             "Lyra",    "Sentinela do Fiorde",     "Muralha de Cristal",
             "Controle tático de Gelo e Luz que congela atacantes e sustenta o campo.",
             {"s01_021", "s01_031", "s01_092"}},
        {5,  TcgAiTier::Knight,      TcgElement::Nature, TcgElement::Shadow, "s01_028", false,
             "Thoran",  "Caçador Silvestre",       "Emboscada Furtiva",
             "Predadores furtivos e vampiros que punem alvos energizados e aceleram mana.",
             {"s01_028", "s01_036", "s01_080"}},

        {6,  TcgAiTier::Archmage,    TcgElement::Frost,  TcgElement::Frost,  "s01_007", true,
             "Vaelen",  "Arquimago Glacial",       "Zero Absoluto",
             "Domínio arcano de Gelo puro com congelamento contínuo e compra de cartas.",
             {"s01_007", "s01_012", "s01_002"}},
        {7,  TcgAiTier::Archmage,    TcgElement::Nature, TcgElement::Nature, "s01_008", true,
             "Maeve",   "Druidesa Ancestral",      "Despertar de Sylvanus",
             "Ramp acelerado de Natureza que invoca colossos regenerativos e Sylvanus.",
             {"s01_003", "s01_008", "s01_013"}},
        {8,  TcgAiTier::Archmage,    TcgElement::Shadow, TcgElement::Fire,   "s01_010", false,
             "Morgath", "Senhor Necromante",       "Pacto da Cripta Rubra",
             "Ressurreição implacável do cemitério combinada com queima direta aos PV.",
             {"s01_010", "s01_015", "s01_006"}},

        {9,  TcgAiTier::Grandmaster, TcgElement::Fire,   TcgElement::Light,  "s01_001", true,
             "Solaris", "Soberano da Coroa",       "Legião da Coroa Solar",
             "Armada mítica liderada por Ignis e Seraphina com impacto devastador em área.",
             {"s01_001", "s01_004", "s01_009"}},
        {10, TcgAiTier::Grandmaster, TcgElement::Light,  TcgElement::Nature, "s01_004", true,
             "Aurelia", "Matriarca Imortal",       "Santuário Eterno",
             "Fortaleza sagrada de Seraphina e Sylvanus com escudos divinos e cura massiva.",
             {"s01_004", "s01_003", "s01_014"}},
        {11, TcgAiTier::Grandmaster, TcgElement::Shadow, TcgElement::Frost,  "s01_005", true,
             "Malakor", "Imperador Umbral",        "Trono do Eclipse",
             "Controle letal de Malakor e Glacius que rouba energias e congela defesas.",
             {"s01_005", "s01_002", "s01_080"}},
    }};
    return kOpponents;
}

const TcgAiOpponentDef& TcgCatalog::aiOpponent(int opponentIdx) {
    const auto& all = aiOpponents();
    const int clamped = std::clamp(opponentIdx, 0, kAiOpponentCount - 1);
    return all[static_cast<size_t>(clamped)];
}

int TcgCatalog::pickAiOpponentForTier(TcgAiTier tier, uint32_t seed) {
    const int t = std::clamp(static_cast<int>(tier), 0, kAiTierCount - 1);
    uint32_t s = (seed != 0u ? seed : 0x5443474Fu) ^ (static_cast<uint32_t>(t + 1) * 0x9E3779B9u);
    nextRng(s);
    nextRng(s);
    return t * 3 + static_cast<int>(nextRng(s) % 3u);
}

TcgDeck TcgCatalog::buildAiOpponentDeck(int opponentIdx, uint32_t seed) const {
    const auto& opp = aiOpponent(opponentIdx);
    struct Spec { const char* id; int qty; bool foil; bool fullArt; };
    struct ThemePool {
        const char* primaryEnergy;
        const char* secondaryEnergy;
        bool foilEnergies;
        std::vector<Spec> core;
        std::array<std::vector<Spec>, 3> creatureMods;
        std::array<std::vector<Spec>, 3> supportMods;
        std::vector<Spec> flex;
    };

    ThemePool pool{};
    switch (opp.id) {
        case 0: // Bento — Nature + Frost (Apprentice)
            pool = {"s01_098", "s01_097", false,
                {{"s01_053", 2, false, false}, {"s01_052", 2, false, false}, {"s01_088", 1, false, false}},
                {{
                    {{"s01_048", 2, false, false}, {"s01_058", 2, false, false}},
                    {{"s01_042", 2, false, false}, {"s01_057", 2, false, false}},
                    {{"s01_043", 2, false, false}, {"s01_047", 2, false, false}},
                }},
                {{
                    {{"s01_063", 2, false, false}, {"s01_083", 1, false, false}},
                    {{"s01_062", 2, false, false}, {"s01_082", 1, false, false}},
                    {{"s01_068", 1, false, false}, {"s01_067", 1, false, false}, {"s01_093", 1, false, false}},
                }},
                {{"s01_030", 1, false, false}, {"s01_024", 1, false, false}, {"s01_053", 1, false, false},
                 {"s01_052", 1, false, false}, {"s01_083", 1, false, false}, {"s01_092", 1, false, false}}};
            break;
        case 1: // Íris — Light + Fire (Apprentice)
            pool = {"s01_099", "s01_096", false,
                {{"s01_059", 2, false, false}, {"s01_051", 2, false, false}, {"s01_089", 1, false, false}},
                {{
                    {{"s01_054", 2, false, false}, {"s01_044", 2, false, false}},
                    {{"s01_041", 2, false, false}, {"s01_056", 2, false, false}},
                    {{"s01_049", 2, false, false}, {"s01_046", 2, false, false}},
                }},
                {{
                    {{"s01_064", 2, false, false}, {"s01_084", 1, false, false}},
                    {{"s01_061", 2, false, false}, {"s01_081", 1, false, false}},
                    {{"s01_069", 1, false, false}, {"s01_066", 1, false, false}, {"s01_094", 1, false, false}},
                }},
                {{"s01_034", 1, false, false}, {"s01_017", 1, false, false}, {"s01_054", 1, false, false},
                 {"s01_059", 1, false, false}, {"s01_084", 1, false, false}, {"s01_091", 1, false, false}}};
            break;
        case 2: // Zeca — Shadow + Fire (Apprentice)
            pool = {"s01_100", "s01_096", false,
                {{"s01_055", 2, false, false}, {"s01_056", 2, false, false}, {"s01_090", 1, false, false}},
                {{
                    {{"s01_060", 2, false, false}, {"s01_045", 2, false, false}},
                    {{"s01_051", 2, false, false}, {"s01_041", 2, false, false}},
                    {{"s01_050", 2, false, false}, {"s01_020", 2, false, false}},
                }},
                {{
                    {{"s01_065", 2, false, false}, {"s01_085", 1, false, false}},
                    {{"s01_061", 2, false, false}, {"s01_070", 1, false, false}},
                    {{"s01_066", 1, false, false}, {"s01_095", 1, false, false}, {"s01_091", 1, false, false}},
                }},
                {{"s01_040", 1, false, false}, {"s01_046", 1, false, false}, {"s01_055", 1, false, false},
                 {"s01_060", 1, false, false}, {"s01_081", 1, false, false}, {"s01_070", 1, false, false}}};
            break;
        case 3: // Kael — Pure Fire (Knight)
            pool = {"s01_096", "s01_096", false,
                {{"s01_086", 2, false, false}, {"s01_019", 2, true, false}, {"s01_041", 2, false, false}},
                {{
                    {{"s01_051", 2, false, false}, {"s01_046", 2, false, false}},
                    {{"s01_020", 2, false, false}, {"s01_016", 2, false, false}},
                    {{"s01_056", 2, false, false}, {"s01_017", 1, false, false}, {"s01_018", 1, false, false}},
                }},
                {{
                    {{"s01_076", 2, false, false}, {"s01_081", 1, false, false}},
                    {{"s01_066", 2, false, false}, {"s01_061", 1, false, false}},
                    {{"s01_091", 2, false, false}, {"s01_071", 1, false, false}},
                }},
                {{"s01_011", 1, true, false}, {"s01_006", 1, false, false}, {"s01_016", 1, false, false},
                 {"s01_046", 1, false, false}, {"s01_061", 1, false, false}, {"s01_076", 1, false, false}}};
            break;
        case 4: // Lyra — Frost + Light (Knight)
            pool = {"s01_097", "s01_099", false,
                {{"s01_021", 2, true, false}, {"s01_044", 2, false, false}, {"s01_042", 2, false, false}},
                {{
                    {{"s01_022", 2, false, false}, {"s01_025", 2, false, false}},
                    {{"s01_031", 2, false, false}, {"s01_034", 2, false, false}},
                    {{"s01_023", 2, false, false}, {"s01_033", 1, false, false}, {"s01_049", 1, false, false}},
                }},
                {{
                    {{"s01_087", 1, false, false}, {"s01_067", 2, false, false}},
                    {{"s01_089", 1, false, false}, {"s01_069", 1, false, false}, {"s01_094", 1, false, false}},
                    {{"s01_092", 2, false, false}, {"s01_077", 1, false, false}},
                }},
                {{"s01_032", 1, false, false}, {"s01_072", 1, false, false}, {"s01_082", 1, false, false},
                 {"s01_084", 1, false, false}, {"s01_054", 1, false, false}, {"s01_047", 1, false, false}}};
            break;
        case 5: // Thoran — Nature + Shadow (Knight)
            pool = {"s01_098", "s01_100", false,
                {{"s01_028", 2, true, false}, {"s01_045", 2, false, false}, {"s01_048", 2, false, false}},
                {{
                    {{"s01_029", 2, false, false}, {"s01_026", 2, false, false}},
                    {{"s01_036", 2, false, false}, {"s01_037", 2, false, false}},
                    {{"s01_043", 2, false, false}, {"s01_055", 1, false, false}, {"s01_039", 1, false, false}},
                }},
                {{
                    {{"s01_088", 1, false, false}, {"s01_063", 2, false, false}},
                    {{"s01_080", 1, false, true},  {"s01_085", 1, false, false}, {"s01_070", 1, false, false}},
                    {{"s01_068", 1, false, false}, {"s01_093", 1, false, false}, {"s01_095", 1, false, false}},
                }},
                {{"s01_027", 1, false, false}, {"s01_078", 1, false, false}, {"s01_050", 1, false, false},
                 {"s01_065", 1, false, false}, {"s01_053", 1, false, false}, {"s01_060", 1, false, false}}};
            break;
        case 6: // Vaelen — Pure Frost (Archmage)
            pool = {"s01_097", "s01_097", true,
                {{"s01_007", 2, false, true}, {"s01_012", 2, true, false}, {"s01_002", 1, false, true}, {"s01_042", 2, false, false}},
                {{
                    {{"s01_025", 2, false, false}, {"s01_021", 2, false, false}},
                    {{"s01_052", 2, false, false}, {"s01_023", 2, false, false}},
                    {{"s01_047", 2, false, false}, {"s01_022", 1, false, false}, {"s01_024", 1, false, false}},
                }},
                {{
                    {{"s01_087", 2, false, false}, {"s01_072", 1, false, false}},
                    {{"s01_067", 2, false, false}, {"s01_092", 1, false, false}},
                    {{"s01_077", 2, false, false}, {"s01_062", 1, false, false}},
                }},
                {{"s01_072", 1, false, false}, {"s01_092", 1, false, false}, {"s01_082", 1, false, false},
                 {"s01_057", 1, false, false}, {"s01_021", 1, false, false}, {"s01_025", 1, false, false}}};
            break;
        case 7: // Maeve — Pure Nature (Archmage)
            pool = {"s01_098", "s01_098", true,
                {{"s01_003", 1, false, true}, {"s01_008", 2, false, true}, {"s01_013", 2, true, false}, {"s01_048", 2, false, false}},
                {{
                    {{"s01_053", 2, false, false}, {"s01_026", 2, false, false}},
                    {{"s01_029", 2, false, false}, {"s01_027", 2, false, false}},
                    {{"s01_058", 2, false, false}, {"s01_030", 1, false, false}, {"s01_028", 1, false, false}},
                }},
                {{
                    {{"s01_073", 2, false, false}, {"s01_088", 1, false, false}},
                    {{"s01_063", 2, false, false}, {"s01_078", 1, false, false}},
                    {{"s01_068", 2, false, false}, {"s01_093", 1, false, false}},
                }},
                {{"s01_003", 1, false, true}, {"s01_088", 1, false, false}, {"s01_043", 1, false, false},
                 {"s01_083", 1, false, false}, {"s01_093", 1, false, false}, {"s01_030", 1, false, false}}};
            break;
        case 8: // Morgath — Shadow + Fire (Archmage)
            pool = {"s01_100", "s01_096", true,
                {{"s01_010", 2, true, false}, {"s01_015", 1, true, false}, {"s01_006", 1, false, true},
                 {"s01_045", 2, false, false}, {"s01_041", 2, false, false}},
                {{
                    {{"s01_060", 2, false, false}, {"s01_038", 2, false, false}},
                    {{"s01_020", 2, false, false}, {"s01_018", 2, false, false}},
                    {{"s01_056", 2, false, false}, {"s01_036", 1, false, false}, {"s01_037", 1, false, false}},
                }},
                {{
                    {{"s01_075", 2, false, false}, {"s01_090", 1, false, false}},
                    {{"s01_070", 2, false, false}, {"s01_066", 1, false, false}},
                    {{"s01_080", 1, false, true},  {"s01_095", 1, false, false}, {"s01_091", 1, false, false}},
                }},
                {{"s01_005", 1, false, true}, {"s01_071", 1, false, false}, {"s01_050", 1, false, false},
                 {"s01_065", 1, false, false}, {"s01_055", 1, false, false}, {"s01_017", 1, false, false}}};
            break;
        case 9: // Solaris — Fire + Light (Grandmaster)
            pool = {"s01_096", "s01_099", true,
                {{"s01_001", 2, false, true}, {"s01_004", 1, false, true}, {"s01_009", 2, true, false},
                 {"s01_044", 2, false, true}, {"s01_041", 2, true, false}},
                {{
                    {{"s01_011", 1, true, false}, {"s01_006", 1, false, true}, {"s01_016", 1, true, false}},
                    {{"s01_031", 2, true, false}, {"s01_035", 1, true, false}},
                    {{"s01_032", 2, true, false}, {"s01_019", 1, true, false}},
                }},
                {{
                    {{"s01_086", 1, true, false}, {"s01_076", 1, true, false}, {"s01_079", 1, true, false}},
                    {{"s01_071", 1, true, false}, {"s01_074", 1, true, false}, {"s01_066", 1, true, false}},
                    {{"s01_094", 2, true, false}, {"s01_061", 1, true, false}},
                }},
                {{"s01_004", 1, false, true}, {"s01_046", 1, true, false}, {"s01_034", 1, true, false},
                 {"s01_089", 1, true, false}, {"s01_091", 1, true, false}, {"s01_069", 1, true, false}}};
            break;
        case 10: // Aurelia — Light + Nature (Grandmaster)
            pool = {"s01_099", "s01_098", true,
                {{"s01_004", 2, false, true}, {"s01_003", 1, false, true}, {"s01_014", 1, true, false},
                 {"s01_044", 2, false, true}, {"s01_048", 2, true, false}},
                {{
                    {{"s01_008", 2, false, true}, {"s01_013", 1, true, false}},
                    {{"s01_009", 2, true, false}, {"s01_031", 1, true, false}},
                    {{"s01_027", 1, true, false}, {"s01_033", 1, true, false}, {"s01_030", 1, true, false}},
                }},
                {{
                    {{"s01_089", 1, true, false}, {"s01_088", 1, true, false}, {"s01_063", 1, true, false}},
                    {{"s01_073", 1, true, false}, {"s01_069", 1, true, false}, {"s01_074", 1, true, false}},
                    {{"s01_079", 1, true, false}, {"s01_078", 1, true, false}, {"s01_094", 1, true, false}},
                }},
                {{"s01_003", 1, false, true}, {"s01_034", 1, true, false}, {"s01_029", 1, true, false},
                 {"s01_093", 1, true, false}, {"s01_068", 1, true, false}, {"s01_059", 1, true, false}}};
            break;
        case 11: // Malakor — Shadow + Frost (Grandmaster)
        default:
            pool = {"s01_100", "s01_097", true,
                {{"s01_005", 2, false, true}, {"s01_002", 1, false, true}, {"s01_007", 2, false, true},
                 {"s01_045", 2, true, false}, {"s01_042", 2, true, false}},
                {{
                    {{"s01_015", 2, true, false}, {"s01_036", 1, true, false}},
                    {{"s01_012", 2, true, false}, {"s01_021", 1, true, false}},
                    {{"s01_010", 1, true, false}, {"s01_038", 1, true, false}, {"s01_023", 1, true, false}},
                }},
                {{
                    {{"s01_080", 2, false, true}, {"s01_090", 1, true, false}},
                    {{"s01_072", 1, true, false}, {"s01_067", 1, true, false}, {"s01_075", 1, true, false}},
                    {{"s01_092", 2, true, false}, {"s01_095", 1, true, false}},
                }},
                {{"s01_002", 1, false, true}, {"s01_025", 1, true, false}, {"s01_040", 1, true, false},
                 {"s01_087", 1, true, false}, {"s01_070", 1, true, false}, {"s01_060", 1, true, false}}};
            break;
    }

    uint32_t rng = (seed != 0u ? seed : 0x54434744u) ^ (static_cast<uint32_t>(opp.id + 1) * 0x9E3779B9u);
    for (int i = 0; i < 4; ++i) nextRng(rng);

    TcgDeck deck;
    deck.name = tcgText(opp.archetype);
    const int targetSize = std::max(1, balance_.maxDeckSize);
    std::unordered_map<std::string, int> counts;

    auto appendSpec = [&](const Spec& sp) {
        const TcgCardDef* def = findCard(sp.id);
        if (!def) return;
        const bool fa = sp.fullArt && !def->isBasicEnergy() && def->hasFullArt;
        const bool foil = sp.foil && !fa;
        const bool exempt = def->isBasicEnergy() && balance_.basicEnergyExemptFromCopyLimit;
        for (int i = 0; i < sp.qty && static_cast<int>(deck.cards.size()) < targetSize; ++i) {
            int& used = counts[sp.id];
            if (!exempt && used >= balance_.maxCopiesPerCard) break;
            deck.cards.push_back(TcgCardVariantKey{sp.id, foil, fa});
            ++used;
        }
    };

    // 1. Dynamic Basic Energy base (10 energies total for standard 30-card decks; scaled proportionally for custom rules)
    const int energyTarget = std::clamp(targetSize / 3, 2, std::max(2, targetSize - 4));
    const bool mono = std::string_view(pool.primaryEnergy) == std::string_view(pool.secondaryEnergy);
    const int primaryQty = mono ? energyTarget : (energyTarget / 2 + static_cast<int>(nextRng(rng) % 2u));
    const int secondaryQty = energyTarget - primaryQty;
    appendSpec({pool.primaryEnergy, primaryQty, pool.foilEnergies, false});
    if (secondaryQty > 0) {
        appendSpec({pool.secondaryEnergy, secondaryQty, pool.foilEnergies, false});
    }

    // 2. Signature core cards
    for (const auto& sp : pool.core) appendSpec(sp);

    // 3. Pick 2 of 3 dynamic Creature modules in seed-shuffled order
    std::array<int, 3> cOrder = {0, 1, 2};
    for (int i = 2; i > 0; --i) std::swap(cOrder[static_cast<size_t>(i)], cOrder[nextRng(rng) % static_cast<size_t>(i + 1)]);
    for (int k = 0; k < 2; ++k) {
        for (const auto& sp : pool.creatureMods[static_cast<size_t>(cOrder[static_cast<size_t>(k)])]) appendSpec(sp);
    }

    // 4. Pick 2 of 3 dynamic Support/Tactical modules in seed-shuffled order
    std::array<int, 3> sOrder = {0, 1, 2};
    for (int i = 2; i > 0; --i) std::swap(sOrder[static_cast<size_t>(i)], sOrder[nextRng(rng) % static_cast<size_t>(i + 1)]);
    for (int k = 0; k < 2; ++k) {
        for (const auto& sp : pool.supportMods[static_cast<size_t>(sOrder[static_cast<size_t>(k)])]) appendSpec(sp);
    }

    // 5. Seed-shuffled Flex tech cards (plus 3rd module spillover if needed) to reach exact targetSize
    std::vector<Spec> flexPool = pool.flex;
    for (const auto& sp : pool.creatureMods[static_cast<size_t>(cOrder[2])]) flexPool.push_back(sp);
    for (const auto& sp : pool.supportMods[static_cast<size_t>(sOrder[2])]) flexPool.push_back(sp);
    for (size_t i = flexPool.size(); i > 1; --i) {
        std::swap(flexPool[i - 1], flexPool[nextRng(rng) % i]);
    }
    for (const auto& sp : flexPool) {
        if (static_cast<int>(deck.cards.size()) >= targetSize) break;
        appendSpec(sp);
    }

    // 6. Safety fallback for custom/minimal cards.json in tests
    if (static_cast<int>(deck.cards.size()) < targetSize && !cards_.empty()) {
        for (const auto& c : cards_) {
            if (static_cast<int>(deck.cards.size()) >= targetSize) break;
            appendSpec({c.id.c_str(), balance_.maxCopiesPerCard, false, false});
        }
        while (static_cast<int>(deck.cards.size()) < targetSize && !energyPool_.empty()) {
            const auto& en = cards_[energyPool_[nextRng(rng) % energyPool_.size()]];
            deck.cards.push_back(TcgCardVariantKey{en.id, false, false});
        }
    }
    return deck;
}

TcgDeck TcgCatalog::buildAiDeck(TcgAiTier tier, uint32_t seed) const {
    if (seed != 0u || tier == TcgAiTier::Grandmaster) {
        const uint32_t effSeed = seed != 0u ? seed : 0x54434744u;
        return buildAiOpponentDeck(pickAiOpponentForTier(tier, effSeed), effSeed);
    }

    // Legacy deterministic decks for unseeded v1 replay verification compatibility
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

std::string TcgCatalog::resolveFieldBgPath(const std::string& cardId) const {
    if (cardId.empty() || cardId.find('/') != std::string::npos ||
        cardId.find('\\') != std::string::npos || cardId.find("..") != std::string::npos) {
        return {};
    }
    const std::string dataDir = platform::dataDir();
    constexpr const char* kExts[] = {".jpg", ".png"};
    // 1. User override directory always wins across all supported extensions
    if (!dataDir.empty()) {
        for (const char* ext : kExts) {
            const std::string userPath = dataDir + "/tcg/set01/fields/" + cardId + ext;
            if (fs::isFile(userPath)) return userPath;
        }
    }
    // 2. Resolved catalog asset directory
    if (!assetBaseDir_.empty()) {
        for (const char* ext : kExts) {
            const std::string basePath = assetBaseDir_ + "/set01/fields/" + cardId + ext;
            if (fs::isFile(basePath)) return basePath;
        }
    }
    // 3. Fallback asset search candidates
    for (const char* ext : kExts) {
        const std::string found = findFirstExistingFile(std::string("set01/fields/") + cardId + ext);
        if (!found.empty()) return found;
    }
    return resolveCardArtPath(cardId, false);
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
