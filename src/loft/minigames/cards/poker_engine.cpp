// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/cards/poker_engine.h"
#include "loft/minigames/bot_names.h"
#include "loft/loft_text.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>

namespace xc::loft::cards {
namespace {

constexpr uint32_t kDefaultPokerSeed = 0x50534258u;
constexpr int kMaxBotRaisesPerStreet = 3;

uint32_t nextXorshift32(uint32_t& state) {
    if (state == 0u) {
        state = kDefaultPokerSeed;
    }
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

void shufflePokerDeck(std::vector<PokerCard>& cards, uint32_t& rngState) {
    for (std::size_t i = cards.size(); i > 1; --i) {
        const std::size_t j = static_cast<std::size_t>(nextXorshift32(rngState) % i);
        std::swap(cards[i - 1], cards[j]);
    }
}

AvatarConfig makePresetBotAvatar(int botIndex, uint32_t seed) {
    AvatarConfig cfg{};
    static constexpr std::array<uint32_t, 5> kSkin = {
        ui::rgba(0xf0, 0xbf, 0xa0),
        ui::rgba(0xd9, 0x9b, 0x72),
        ui::rgba(0xa5, 0x6b, 0x46),
        ui::rgba(0xf5, 0xcf, 0xb8),
        ui::rgba(0x7d, 0x4e, 0x33),
    };
    static constexpr std::array<uint32_t, 5> kHair = {
        ui::rgba(0x1f, 0x29, 0x37),
        ui::rgba(0x92, 0x40, 0x0e),
        ui::rgba(0xd9, 0x77, 0x06),
        ui::rgba(0x99, 0x1b, 0x1b),
        ui::rgba(0x1e, 0x40, 0xaf),
    };
    static constexpr std::array<uint32_t, 5> kOutfit = {
        ui::rgba(0x1d, 0x4e, 0xd8),
        ui::rgba(0xb9, 0x1c, 0x1c),
        ui::rgba(0x04, 0x78, 0x57),
        ui::rgba(0x6d, 0x28, 0xd9),
        ui::rgba(0xb4, 0x53, 0x09),
    };
    static constexpr std::array<const char*, 5> kHairStyles = {
        "short_spiky", "long_wavy", "ponytail", "bob", "short_curly"
    };
    static constexpr std::array<const char*, 4> kEyeStyles = {
        "classic", "determined", "relaxed", "happy"
    };
    static constexpr std::array<const char*, 4> kAccStyles = {
        "glasses", "none", "cap", "headset"
    };

    const std::size_t s0 = static_cast<std::size_t>(botIndex) + static_cast<std::size_t>(seed % 5u);
    cfg.skinColor = kSkin[s0 % kSkin.size()];
    cfg.hairStyle = kHairStyles[(static_cast<std::size_t>(botIndex) * 2u + 1u) % kHairStyles.size()];
    cfg.hairColor = kHair[(static_cast<std::size_t>(botIndex) + 1u) % kHair.size()];
    cfg.eyeStyle = kEyeStyles[static_cast<std::size_t>(botIndex) % kEyeStyles.size()];
    cfg.mouthStyle = (botIndex % 2 == 0) ? "smile" : "smirk";
    cfg.outfitStyle = (botIndex % 2 == 0) ? "hoodie" : "jacket";
    cfg.outfitColor = kOutfit[(static_cast<std::size_t>(botIndex) * 2u + 1u) % kOutfit.size()];
    cfg.pantsStyle = "jeans";
    cfg.pantsColor = ui::rgba(30, 41, 59);
    cfg.shoeStyle = "sneakers";
    cfg.shoeColor = ui::rgba(226, 232, 240);
    cfg.accessoryStyle = kAccStyles[static_cast<std::size_t>(botIndex) % kAccStyles.size()];
    cfg.accessoryColor = ui::rgba(250, 204, 21);
    return cfg;
}

uint32_t packScore(HandCategory cat,
                   uint32_t t0, uint32_t t1 = 0, uint32_t t2 = 0, uint32_t t3 = 0, uint32_t t4 = 0) {
    return (static_cast<uint32_t>(cat) << 20) |
           ((t0 & 0xFu) << 16) |
           ((t1 & 0xFu) << 12) |
           ((t2 & 0xFu) << 8) |
           ((t3 & 0xFu) << 4) |
           (t4 & 0xFu);
}

int cardValue(const PokerCard& c) {
    return static_cast<int>(c.rank);
}

} // namespace

std::string PokerCard::rankStr() const {
    switch (rank) {
        case PokerRank::Two:   return "2";
        case PokerRank::Three: return "3";
        case PokerRank::Four:  return "4";
        case PokerRank::Five:  return "5";
        case PokerRank::Six:   return "6";
        case PokerRank::Seven: return "7";
        case PokerRank::Eight: return "8";
        case PokerRank::Nine:  return "9";
        case PokerRank::Ten:   return "10";
        case PokerRank::Jack:  return "J";
        case PokerRank::Queen: return "Q";
        case PokerRank::King:  return "K";
        case PokerRank::Ace:   return "A";
    }
    return "?";
}

std::string PokerCard::suitAscii() const {
    switch (suit) {
        case PokerSuit::Clubs:    return "C";
        case PokerSuit::Diamonds: return "D";
        case PokerSuit::Hearts:   return "H";
        case PokerSuit::Spades:   return "S";
    }
    return "?";
}

std::string PokerCard::shortCode() const {
    return rankStr() + suitAscii();
}

std::string EvaluatedHand::categoryNamePt() const {
    return PokerEngine::handCategoryNamePt(category);
}

std::string EvaluatedHand::categoryNameEn() const {
    return PokerEngine::handCategoryNameEn(category);
}

const char* PokerEngine::handCategoryNamePt(HandCategory cat) {
    switch (cat) {
        case HandCategory::HighCard:      return "Carta Alta";
        case HandCategory::OnePair:       return "Um Par";
        case HandCategory::TwoPair:       return "Dois Pares";
        case HandCategory::ThreeOfAKind:  return "Trinca";
        case HandCategory::Straight:      return "Sequencia";
        case HandCategory::Flush:         return "Flush";
        case HandCategory::FullHouse:     return "Full House";
        case HandCategory::FourOfAKind:   return "Quadra";
        case HandCategory::StraightFlush: return "Straight Flush";
        case HandCategory::RoyalFlush:    return "Royal Flush";
    }
    return "Carta Alta";
}

const char* PokerEngine::handCategoryNameEn(HandCategory cat) {
    switch (cat) {
        case HandCategory::HighCard:      return "High Card";
        case HandCategory::OnePair:       return "One Pair";
        case HandCategory::TwoPair:       return "Two Pair";
        case HandCategory::ThreeOfAKind:  return "Three of a Kind";
        case HandCategory::Straight:      return "Straight";
        case HandCategory::Flush:         return "Flush";
        case HandCategory::FullHouse:     return "Full House";
        case HandCategory::FourOfAKind:   return "Four of a Kind";
        case HandCategory::StraightFlush: return "Straight Flush";
        case HandCategory::RoyalFlush:    return "Royal Flush";
    }
    return "High Card";
}

PokerEngine::PokerEngine(uint32_t seed)
    : rngState_(seed != 0u ? seed : kDefaultPokerSeed) {
    startNewMatch(4, 1000, 10, 20, loftText("Jogador"), nullptr);
}

void PokerEngine::reseed(uint32_t seed) {
    rngState_ = (seed != 0u) ? seed : kDefaultPokerSeed;
}

void PokerEngine::startNewMatch(int numSeats,
                                int startingChips,
                                int smallBlind,
                                int bigBlind,
                                const std::string& humanName,
                                const xc::loft::AvatarConfig* humanAvatar) {
    const int n = std::clamp(numSeats, 2, 6);
    const int chips = std::max(40, startingChips);
    const int sb = std::max(1, smallBlind);
    const int bb = std::max(sb * 2, bigBlind);

    PokerTableConfig cfg;
    cfg.smallBlind = sb;
    cfg.bigBlind = bb;
    cfg.defaultStartingChips = chips;
    cfg.blindIncreaseIntervalHands = 6;
    cfg.targetWinGold = xc::loft::kPokerWinGold;
    cfg.localHumanSeatIndex = 0;
    cfg.stopOnHumanBust = true;

    for (int i = 0; i < n; ++i) {
        PokerSeatConfig sc;
        sc.seatId = i;
        sc.startingChips = chips;
        if (i == 0) {
            sc.type = PokerSeatType::Human;
            sc.playerId = "local_0";
            sc.displayName = humanName.empty() ? loftText("Jogador") : humanName;
            if (humanAvatar) {
                sc.hasAvatarConfig = true;
                sc.avatarConfig = *humanAvatar;
            }
        } else {
            sc.type = PokerSeatType::Bot;
            sc.playerId = "bot_" + std::to_string(i);
            sc.avatarSeed = static_cast<uint32_t>(i * 97u + 13u);
            sc.hasAvatarConfig = true;
            sc.avatarConfig = makePresetBotAvatar(i, sc.avatarSeed);
        }
        cfg.seats.push_back(std::move(sc));
    }

    startCustomMatch(cfg);
}

void PokerEngine::startCustomMatch(const PokerTableConfig& config) {
    initializeMatch(config, false);
}

void PokerEngine::startCasualMatch() {
    PokerTableConfig config;
    config.localHumanSeatIndex = -1;
    config.stopOnHumanBust = false;
    config.targetWinGold = 0;
    for (int i = 0; i < 4; ++i) {
        PokerSeatConfig s;
        s.seatId = i;
        s.avatarSeed = static_cast<uint32_t>(i * 97 + 13);
        s.hasAvatarConfig = true;
        s.avatarConfig = makePresetBotAvatar(i, s.avatarSeed);
        config.seats.push_back(std::move(s));
    }
    initializeMatch(config, true);
}

bool PokerEngine::setController(int index, PokerSeatType type, const std::string& name,
                                const AvatarConfig* avatar) {
    if (!casual_ || viewOnly_ || index < 0 || index >= numSeats()) return false;
    auto& s = seats_[index];
    if (s.eliminated && type == PokerSeatType::Human) return false;
    auto& config = tableConfig_.seats[index];
    s.type = config.type = type;
    if (!name.empty()) s.displayName = config.displayName = name;
    if (avatar) {
        s.avatarConfig = config.avatarConfig = *avatar;
        s.hasAvatarConfig = config.hasAvatarConfig = true;
    }
    return true;
}

void PokerEngine::finishCasualMatch() {
    if (!casual_ || viewOnly_ || isMatchOver()) return;
    const auto leader = std::max_element(seats_.begin(), seats_.end(),
        [](const PokerSeat& a, const PokerSeat& b) { return a.chips < b.chips; });
    matchWinnerSeat_ = leader->seatIndex;
    currentSeat_ = -1;
    street_ = PokerStreet::MatchOver;
    statusMessage_ = leader->displayName + " venceu o torneio!";
}

namespace {
// json::Value looks up object fields by binary search.
json::Value pokerFields(json::Value::Object fields) {
    std::sort(fields.begin(), fields.end(), [](const auto& a, const auto& b){ return a.first < b.first; });
    return fields;
}

int cardId(PokerCard card) {
    return (static_cast<int>(card.rank) - 2) * 4 + static_cast<int>(card.suit);
}

bool readCard(const json::Value& value, PokerCard& card) {
    const int64_t id = value.asInt(-1);
    if (id < 0 || id >= 52) return false;
    card = {static_cast<PokerRank>(id / 4 + 2), static_cast<PokerSuit>(id % 4)};
    return true;
}

// Compact portrait for the wire. Keep the headless engine independent of LoftMap.
json::Value portrait(const AvatarConfig& a) {
    return json::Value::Array{
        a.bodyType, int64_t(a.skinColor), a.hairStyle, int64_t(a.hairColor),
        a.eyeStyle, int64_t(a.eyeColor), a.mouthStyle, a.outfitStyle, int64_t(a.outfitColor),
        a.pantsStyle, int64_t(a.pantsColor), a.shoeStyle, int64_t(a.shoeColor),
        a.accessoryStyle, int64_t(a.accessoryColor)};
}

bool readPortrait(const json::Value& data, AvatarConfig& a) {
    if (!data.isArray() || data.size() != 15) return false;
    for (const auto& item : data.items()) {
        if (item.isString() && item.asString().size() > 64) return false;
    }
    auto color = [&](int i) { return static_cast<ui::Color>(data[i].asInt()); };
    a = {data[0].str(), color(1), data[2].str(), color(3), data[4].str(), color(5),
         data[6].str(), data[7].str(), color(8), data[9].str(), color(10), data[11].str(),
         color(12), data[13].str(), color(14)};
    return true;
}
} // namespace

json::Value PokerEngine::casualView(int viewerSeat) const {
    if (!casual_ || viewOnly_) return {};
    if (viewerSeat < 0 || viewerSeat >= numSeats() || seat(viewerSeat).type != PokerSeatType::Human)
        viewerSeat = -1;
    json::Value history = json::Value::array();
    for (const auto& action : recentActions_) history.push(action);
    json::Value board = json::Value::array();
    for (const auto card : communityCards_) board.push(cardId(card));
    json::Value players = json::Value::array();
    for (const auto& s : seats_) {
        json::Value row = pokerFields({
            {"name", s.displayName}, {"look", portrait(s.avatarConfig)},
            {"bot", s.type == PokerSeatType::Bot}, {"chips", s.chips},
            {"bet", s.currentBet}, {"paid", s.totalCommittedThisHand},
            {"fold", s.folded}, {"all", s.allIn}, {"out", s.eliminated},
            {"dealt", s.hasCards}, {"epoch", s.lastActedFullRaiseEpoch},
            {"action", s.lastActionLabel}, {"delta", s.lastHandNetDelta}});
        const bool publicHand = lastHandResult_.wentToShowdown && !s.folded;
        if (s.hasCards && (s.seatIndex == viewerSeat || publicHand))
            row.set("cards", json::Value::Array{cardId(s.hand[0]), cardId(s.hand[1])});
        players.push(std::move(row));
    }
    json::Value pots = json::Value::array();
    for (const auto& p : lastHandResult_.pots) {
        json::Value eligible = json::Value::array(), winners = json::Value::array();
        for (int i : p.eligibleSeats) eligible.push(i);
        for (int i : p.winnerSeats) winners.push(i);
        pots.push(json::Value::Object{{"amount", p.amount}, {"eligible", eligible}, {"winners", winners}});
    }
    return pokerFields({
        {"history", history}, {"viewer", viewerSeat}, {"seats", players}, {"board", board},
        {"hand", handNumber_}, {"street", static_cast<int>(street_)}, {"turn", currentSeat_},
        {"dealer", dealerSeat_}, {"sb", sbSeat_}, {"bb", bbSeat_},
        {"small", currentSmallBlind_}, {"big", currentBigBlind_}, {"pot", potTotal_},
        {"high", currentHighestBet_}, {"raise", minRaiseDelta_}, {"epoch", fullRaiseEpoch_},
        {"winner", matchWinnerSeat_}, {"status", statusMessage_}, {"pots", pots},
        {"total", lastHandResult_.totalPot}, {"show", lastHandResult_.wentToShowdown},
        {"summary", lastHandResult_.summaryMessage}});
}

bool PokerEngine::loadCasualView(const json::Value& view) {
    // Decode into a fresh instance so a role change cannot retain a private hand
    // and a malformed packet cannot partially overwrite the previous frame.
    const auto& players = view["seats"];
    const auto& board = view["board"];
    if (!players.isArray() || players.size() != 4 || !board.isArray() || board.size() > 5 ||
        !view["pots"].isArray() || view["pots"].size() > 4) return false;
    bool valid = true;
    auto integer = [&](const json::Value& value, int min, int max) -> int {
        const auto n = value.asInt(int64_t(min) - 1);
        if (n < min || n > max) { valid = false; return 0; }
        return static_cast<int>(n);
    };

    PokerEngine next(EmptyView{});
    next.casual_ = next.viewOnly_ = true;
    const auto& history = view["history"];
    if (!history.isNull() && !history.isArray()) return false;
    if (history.isArray()) {
        if (history.size() > 5) return false;
        for (const auto& action : history.items()) {
            if (!action.isString() || action.asString().size() > 384) return false;
            next.recentActions_.push_back(action.str());
        }
    }
    const int local = integer(view["viewer"], -1, 3);
    next.tableConfig_.localHumanSeatIndex = local;
    next.tableConfig_.stopOnHumanBust = false;
    next.tableConfig_.targetWinGold = 0;
    next.street_ = static_cast<PokerStreet>(integer(view["street"], 0, 6));
    next.handNumber_ = integer(view["hand"], 1, 1000000);
    next.currentSeat_ = integer(view["turn"], -1, 3);
    next.dealerSeat_ = integer(view["dealer"], 0, 3);
    next.sbSeat_ = integer(view["sb"], 0, 3);
    next.bbSeat_ = integer(view["bb"], 0, 3);
    const bool isStakes = view["stakes"].asBool();
    const int chipCap = isStakes ? 1000000000 : 4000;
    const int betCap = isStakes ? 1000000000 : 200000;
    next.currentSmallBlind_ = integer(view["small"], 1, 100000);
    next.currentBigBlind_ = integer(view["big"], 1, 200000);
    next.potTotal_ = integer(view["pot"], 0, chipCap);
    next.currentHighestBet_ = integer(view["high"], 0, betCap);
    next.minRaiseDelta_ = integer(view["raise"], 0, betCap);
    next.fullRaiseEpoch_ = integer(view["epoch"], 0, 4000);
    next.matchWinnerSeat_ = integer(view["winner"], -1, 3);
    next.statusMessage_ = view["status"].str();
    if (!valid || next.statusMessage_.size() > 1024 ||
        next.isHandOver() != (next.currentSeat_ < 0) ||
        next.isMatchOver() != (next.matchWinnerSeat_ >= 0)) return false;
    for (const auto& item : board.items()) {
        PokerCard card;
        if (!readCard(item, card)) return false;
        next.communityCards_.push_back(card);
    }
    auto& result = next.lastHandResult_;
    result.handNumber = next.isHandOver() ? next.handNumber_ : 0;
    result.totalPot = integer(view["total"], 0, chipCap);
    result.wentToShowdown = view["show"].asBool();
    result.summaryMessage = view["summary"].str();
    if (result.summaryMessage.size() > 1024 ||
        (result.wentToShowdown && (!next.isHandOver() || board.size() != 5))) return false;
    for (const auto& pot : view["pots"].items()) {
        PokerSidePot p;
        p.amount = integer(pot["amount"], 0, chipCap);
        if (pot["eligible"].size() > 4 || pot["winners"].size() > 4) return false;
        for (const auto& i : pot["eligible"].items()) p.eligibleSeats.push_back(integer(i, 0, 3));
        for (const auto& i : pot["winners"].items()) p.winnerSeats.push_back(integer(i, 0, 3));
        result.pots.push_back(std::move(p));
    }
    for (int i = 0; i < 4; ++i) {
        const auto& row = players[i];
        PokerSeat s;
        s.seatIndex = s.seatId = i;
        s.type = row["bot"].asBool() ? PokerSeatType::Bot : PokerSeatType::Human;
        s.displayName = row["name"].str();
        s.lastActionLabel = row["action"].str();
        if (s.displayName.size() > 256 || s.lastActionLabel.size() > 128 ||
            !readPortrait(row["look"], s.avatarConfig)) return false;
        s.hasAvatarConfig = true;
        s.chips = integer(row["chips"], 0, chipCap);
        s.currentBet = integer(row["bet"], 0, chipCap);
        s.totalCommittedThisHand = integer(row["paid"], 0, chipCap);
        s.lastActedFullRaiseEpoch = integer(row["epoch"], -1, 4000);
        s.lastHandNetDelta = integer(row["delta"], -chipCap, chipCap);
        s.folded = row["fold"].asBool();
        s.allIn = row["all"].asBool();
        s.eliminated = row["out"].asBool();
        s.hasCards = row["dealt"].asBool();
        if (i == local && s.type != PokerSeatType::Human) return false;
        const auto& cards = row["cards"];
        if (s.hasCards && (i == local || (result.wentToShowdown && !s.folded))) {
            if (!cards.isArray() || cards.size() != 2 ||
                !readCard(cards[0], s.hand[0]) || !readCard(cards[1], s.hand[1])) return false;
        } else if (!cards.isNull()) return false;
        PokerSeatConfig config;
        config.seatId = i;
        config.type = s.type;
        config.displayName = s.displayName;
        config.hasAvatarConfig = true;
        config.avatarConfig = s.avatarConfig;
        next.tableConfig_.seats.push_back(std::move(config));
        next.seats_.push_back(std::move(s));
    }
    if (!valid) return false;
    *this = std::move(next);
    return true;
}

void PokerEngine::initializeMatch(const PokerTableConfig& config, bool casual) {
    casual_ = casual;
    viewOnly_ = false;
    tableConfig_ = config;
    if (tableConfig_.smallBlind < 1) tableConfig_.smallBlind = 1;
    if (tableConfig_.bigBlind < tableConfig_.smallBlind) tableConfig_.bigBlind = tableConfig_.smallBlind * 2;
    if (tableConfig_.defaultStartingChips < 1) tableConfig_.defaultStartingChips = 1000;

    if (tableConfig_.seats.size() < 2) {
        tableConfig_.seats.resize(2);
        tableConfig_.seats[0].type = PokerSeatType::Human;
        tableConfig_.seats[0].displayName = loftText("Jogador");
        tableConfig_.seats[0].startingChips = tableConfig_.defaultStartingChips;
        tableConfig_.seats[1].type = PokerSeatType::Bot;
        tableConfig_.seats[1].startingChips = tableConfig_.defaultStartingChips;
    } else if (tableConfig_.seats.size() > 6) {
        tableConfig_.seats.resize(6);
    }

    const auto botNames = shuffledBotNames(rngState_);
    auto nextName = botNames.begin();
    for (auto& seat : tableConfig_.seats) {
        if (seat.type != PokerSeatType::Bot || !seat.displayName.empty()) continue;
        while (std::any_of(tableConfig_.seats.begin(), tableConfig_.seats.end(),
                           [&](const auto& other) { return other.displayName == *nextName; })) {
            ++nextName;
        }
        seat.displayName = *nextName++;
    }

    seats_.clear();
    seats_.reserve(tableConfig_.seats.size());
    for (int i = 0; i < static_cast<int>(tableConfig_.seats.size()); ++i) {
        const auto& sc = tableConfig_.seats[static_cast<std::size_t>(i)];
        PokerSeat s;
        s.seatIndex = i;
        s.seatId = (sc.seatId >= 0) ? sc.seatId : i;
        s.type = sc.type;
        s.playerId = sc.playerId.empty() ? ("seat_" + std::to_string(i)) : sc.playerId;
        s.displayName = sc.displayName.empty()
                            ? loftFormatText("Jogador %1", std::to_string(i))
                            : sc.displayName;
        s.avatarSeed = sc.avatarSeed;
        s.hasAvatarConfig = sc.hasAvatarConfig;
        s.avatarConfig = sc.hasAvatarConfig ? sc.avatarConfig : makePresetBotAvatar(i, sc.avatarSeed);
        s.chips = std::max(0, sc.startingChips > 0 ? sc.startingChips : tableConfig_.defaultStartingChips);
        s.eliminated = (s.chips <= 0);
        seats_.push_back(std::move(s));
    }

    recentActions_.clear();
    handNumber_ = 0;
    currentSmallBlind_ = tableConfig_.smallBlind;
    currentBigBlind_ = tableConfig_.bigBlind;
    matchWinnerSeat_ = -1;
    pendingWinGold_ = 0;
    winGoldAwarded_ = false;
    lastHandResult_ = PokerHandResult{};
    cachedSidePots_.clear();

    dealerSeat_ = -1;
    for (int i = 0; i < numSeats(); ++i) {
        if (!seats_[static_cast<std::size_t>(i)].eliminated) {
            dealerSeat_ = i;
            break;
        }
    }
    if (dealerSeat_ < 0 || countActiveNonEliminatedSeats() < 2) {
        street_ = PokerStreet::MatchOver;
        matchWinnerSeat_ = dealerSeat_;
        currentSeat_ = -1;
        statusMessage_ = "Mesa encerrada.";
        return;
    }

    if (casual_) dealerSeat_ = static_cast<int>(nextXorshift32(rngState_) % numSeats());
    handNumber_ = 1;
    dealCurrentHand();
}

bool PokerEngine::startNextHand() {
    if (viewOnly_) return false;
    if (street_ != PokerStreet::Showdown && street_ != PokerStreet::HandOver) {
        return false;
    }
    if (countActiveNonEliminatedSeats() < 2) {
        street_ = PokerStreet::MatchOver;
        return false;
    }

    ++handNumber_;
    if (tableConfig_.blindIncreaseIntervalHands > 0 &&
        handNumber_ > 1 &&
        ((handNumber_ - 1) % tableConfig_.blindIncreaseIntervalHands) == 0) {
        currentSmallBlind_ = std::min(100000, currentSmallBlind_ * 2);
        currentBigBlind_ = std::min(200000, currentBigBlind_ * 2);
    }

    const int nextDealer = nextMatchingSeat(dealerSeat_, false, false, true);
    if (nextDealer >= 0) {
        dealerSeat_ = nextDealer;
    }

    dealCurrentHand();
    return true;
}

const PokerSeat& PokerEngine::seat(int seatIndex) const {
    static const PokerSeat kEmptySeat{};
    if (seatIndex < 0 || seatIndex >= numSeats()) {
        return kEmptySeat;
    }
    return seats_[static_cast<std::size_t>(seatIndex)];
}

bool PokerEngine::isWaitingForHuman() const {
    if (isHandOver() || currentSeat_ < 0 || currentSeat_ >= numSeats()) {
        return false;
    }
    return seats_[static_cast<std::size_t>(currentSeat_)].type == PokerSeatType::Human;
}

bool PokerEngine::isWaitingForBot() const {
    if (isHandOver() || currentSeat_ < 0 || currentSeat_ >= numSeats()) {
        return false;
    }
    return seats_[static_cast<std::size_t>(currentSeat_)].type == PokerSeatType::Bot;
}

void PokerEngine::setForcedDeckForNextHand(std::vector<PokerCard> drawOrderBackToTop) {
    forcedDeck_ = std::move(drawOrderBackToTop);
}

void PokerEngine::buildAndShuffleDeck() {
    deck_.clear();
    deck_.reserve(52);
    for (int s = 0; s < 4; ++s) {
        for (int r = 2; r <= 14; ++r) {
            deck_.push_back(PokerCard{static_cast<PokerRank>(r), static_cast<PokerSuit>(s)});
        }
    }
    shufflePokerDeck(deck_, rngState_);
}

PokerCard PokerEngine::drawCard() {
    if (deck_.empty()) {
        buildAndShuffleDeck();
    }
    const PokerCard c = deck_.back();
    deck_.pop_back();
    return c;
}

int PokerEngine::countActiveNonEliminatedSeats() const {
    int count = 0;
    for (const auto& s : seats_) {
        if (!s.eliminated && s.chips > 0) {
            ++count;
        }
    }
    return count;
}

int PokerEngine::nextMatchingSeat(int fromSeat,
                                  bool requireNotFolded,
                                  bool requireNotAllIn,
                                  bool requireChips) const {
    const int n = numSeats();
    if (n <= 0) return -1;
    const int start = (fromSeat < 0 || fromSeat >= n) ? 0 : fromSeat;
    for (int offset = 1; offset <= n; ++offset) {
        const int idx = (start + offset) % n;
        const auto& s = seats_[static_cast<std::size_t>(idx)];
        if (s.eliminated) continue;
        if (requireNotFolded && s.folded) continue;
        if (requireNotAllIn && s.allIn) continue;
        if (requireChips && s.chips <= 0) continue;
        return idx;
    }
    return -1;
}

void PokerEngine::dealCurrentHand() {
    communityCards_.clear();
    cachedSidePots_.clear();
    lastHandResult_ = PokerHandResult{};
    potTotal_ = 0;
    currentHighestBet_ = 0;
    minRaiseDelta_ = currentBigBlind_;
    fullRaiseEpoch_ = 0;
    streetRaiseCount_ = 0;

    if (!forcedDeck_.empty()) {
        deck_ = std::move(forcedDeck_);
        forcedDeck_.clear();
    } else {
        buildAndShuffleDeck();
    }

    handStartChips_.assign(static_cast<std::size_t>(numSeats()), 0);
    for (int i = 0; i < numSeats(); ++i) {
        auto& s = seats_[static_cast<std::size_t>(i)];
        handStartChips_[static_cast<std::size_t>(i)] = s.chips;
        s.currentBet = 0;
        s.totalCommittedThisHand = 0;
        s.folded = s.eliminated || (s.chips <= 0);
        s.allIn = false;
        s.actedThisStreet = false;
        s.lastActedFullRaiseEpoch = -1;
        s.lastActionLabel.clear();
        s.lastHandNetDelta = 0;
        s.hasCards = false;
        s.hand = {};
    }

    // Deal 2 hole cards clockwise starting left of dealer
    const int n = numSeats();
    for (int round = 0; round < 2; ++round) {
        for (int offset = 1; offset <= n; ++offset) {
            const int idx = (dealerSeat_ + offset) % n;
            auto& s = seats_[static_cast<std::size_t>(idx)];
            if (s.eliminated || s.chips <= 0) continue;
            s.hand[static_cast<std::size_t>(round)] = drawCard();
            s.hasCards = true;
        }
    }

    street_ = PokerStreet::Preflop;
    postBlinds();

    // Check if blinds put everyone (or all but 1 with no call needed) all-in immediately
    int canAct = 0;
    int needToCall = 0;
    for (const auto& s : seats_) {
        if (!s.eliminated && !s.folded && !s.allIn) {
            ++canAct;
            if (s.currentBet < currentHighestBet_) {
                ++needToCall;
            }
        }
    }
    if (canAct == 0 || (canAct == 1 && needToCall == 0)) {
        runOutRemainingBoard();
        resolveShowdown();
    }
}

void PokerEngine::postBlinds() {
    const int active = countActiveNonEliminatedSeats();
    if (active == 2) {
        sbSeat_ = dealerSeat_;
        bbSeat_ = nextMatchingSeat(dealerSeat_, false, false, true);
    } else {
        sbSeat_ = nextMatchingSeat(dealerSeat_, false, false, true);
        bbSeat_ = nextMatchingSeat(sbSeat_, false, false, true);
    }

    auto postForSeat = [&](int idx, int amount, const char* tag) {
        if (idx < 0 || idx >= numSeats()) return 0;
        auto& s = seats_[static_cast<std::size_t>(idx)];
        const int posted = std::min(s.chips, amount);
        s.chips -= posted;
        s.currentBet += posted;
        s.totalCommittedThisHand += posted;
        potTotal_ += posted;
        if (s.chips == 0) {
            s.allIn = true;
            s.lastActionLabel = std::string(tag) + " All-In " + std::to_string(posted);
        } else {
            s.lastActionLabel = std::string(tag) + " " + std::to_string(posted);
        }
        s.actedThisStreet = false;
        s.lastActedFullRaiseEpoch = -1;
        return posted;
    };

    const int sbPosted = postForSeat(sbSeat_, currentSmallBlind_, "SB");
    const int bbPosted = postForSeat(bbSeat_, currentBigBlind_, "BB");

    int nonAllInActive = 0;
    bool someoneCoversBigBlind = false;
    for (const auto& s : seats_) {
        if (!s.eliminated && !s.folded && !s.allIn) {
            ++nonAllInActive;
            if ((s.chips + s.currentBet) >= currentBigBlind_) {
                someoneCoversBigBlind = true;
            }
        }
    }
    currentHighestBet_ = (nonAllInActive >= 2 && someoneCoversBigBlind)
                             ? currentBigBlind_
                             : std::max(sbPosted, bbPosted);
    minRaiseDelta_ = currentBigBlind_;
    fullRaiseEpoch_ = 0;

    if (active == 2) {
        if (!seats_[static_cast<std::size_t>(sbSeat_)].allIn) {
            currentSeat_ = sbSeat_;
        } else {
            currentSeat_ = nextMatchingSeat(sbSeat_, true, true, false);
        }
    } else {
        currentSeat_ = nextMatchingSeat(bbSeat_, true, true, false);
    }

    statusMessage_ = "Mao #" + std::to_string(handNumber_) + " • Blinds " +
                     std::to_string(currentSmallBlind_) + "/" + std::to_string(currentBigBlind_);
}

void PokerEngine::resetStreetBettingState() {
    currentHighestBet_ = 0;
    minRaiseDelta_ = currentBigBlind_;
    fullRaiseEpoch_ = 0;
    streetRaiseCount_ = 0;
    for (auto& s : seats_) {
        s.currentBet = 0;
        s.actedThisStreet = false;
        s.lastActedFullRaiseEpoch = -1;
        if (!s.folded && !s.eliminated && !s.allIn) {
            s.lastActionLabel.clear();
        }
    }
}

LegalPokerActions PokerEngine::legalActions(int seatIndex) const {
    LegalPokerActions la{};
    if (isHandOver() || seatIndex != currentSeat_ || seatIndex < 0 || seatIndex >= numSeats()) {
        return la;
    }
    const auto& s = seats_[static_cast<std::size_t>(seatIndex)];
    if (s.eliminated || s.folded || s.allIn || s.chips <= 0) {
        return la;
    }

    const int toCall = std::max(0, currentHighestBet_ - s.currentBet);
    const int maxTotal = s.currentBet + s.chips;

    la.canFold = (toCall > 0);
    la.canCheck = (toCall == 0);
    la.canCall = (toCall > 0);
    la.callAmount = std::min(s.chips, toCall);

    if (currentHighestBet_ == 0) {
        la.canBet = (s.chips > 0);
        la.canRaise = false;
        la.minBetOrRaiseTo = std::min(maxTotal, currentBigBlind_);
        la.maxBetOrRaiseTo = maxTotal;
    } else {
        la.canBet = false;
        const bool canReopen = (s.lastActedFullRaiseEpoch < fullRaiseEpoch_);
        la.canRaise = canReopen && (s.chips > toCall);
        la.minBetOrRaiseTo = std::min(maxTotal, currentHighestBet_ + minRaiseDelta_);
        la.maxBetOrRaiseTo = maxTotal;
    }

    la.canAllIn = (s.chips > 0) && (s.chips <= toCall || la.canBet || la.canRaise);
    return la;
}

bool PokerEngine::submitAction(int seatIndex, const PokerAction& action) {
    if (viewOnly_) return false;
    if (seatIndex < 0 || seatIndex >= numSeats() || seatIndex != currentSeat_) {
        return false;
    }
    if (seats_[static_cast<std::size_t>(seatIndex)].type != PokerSeatType::Human) {
        return false;
    }
    return applyActionInternal(seatIndex, action);
}

bool PokerEngine::stepBotTurn() {
    if (viewOnly_) return false;
    if (isHandOver() || currentSeat_ < 0 || currentSeat_ >= numSeats()) {
        return false;
    }
    if (seats_[static_cast<std::size_t>(currentSeat_)].type != PokerSeatType::Bot) {
        return false;
    }
    const PokerAction act = chooseBotAction(currentSeat_);
    return applyActionInternal(currentSeat_, act);
}

void PokerEngine::updateBots(int maxSteps) {
    int steps = 0;
    while (!isHandOver() && isWaitingForBot() && steps < maxSteps) {
        if (!stepBotTurn()) {
            break;
        }
        ++steps;
    }
}

bool PokerEngine::applyActionInternal(int seatIndex, const PokerAction& action) {
    const LegalPokerActions la = legalActions(seatIndex);
    if (!la.canFold && !la.canCheck && !la.canCall && !la.canBet && !la.canRaise && !la.canAllIn) {
        return false;
    }

    auto& s = seats_[static_cast<std::size_t>(seatIndex)];
    cachedSidePots_.clear();

    switch (action.type) {
        case PokerActionType::NextHand:
            return false;
        case PokerActionType::Fold:
            if (!la.canFold) return false;
            s.folded = true;
            s.actedThisStreet = true;
            s.lastActionLabel = "Fold";
            statusMessage_ = s.displayName + " deu Fold.";
            break;

        case PokerActionType::Check:
            if (!la.canCheck) return false;
            s.actedThisStreet = true;
            s.lastActedFullRaiseEpoch = fullRaiseEpoch_;
            s.lastActionLabel = "Check";
            statusMessage_ = s.displayName + " deu Check.";
            break;

        case PokerActionType::Call: {
            if (!la.canCall) return false;
            const int pay = la.callAmount;
            s.chips -= pay;
            s.currentBet += pay;
            s.totalCommittedThisHand += pay;
            potTotal_ += pay;
            s.actedThisStreet = true;
            s.lastActedFullRaiseEpoch = fullRaiseEpoch_;
            if (s.chips == 0) {
                s.allIn = true;
                s.lastActionLabel = "All-In " + std::to_string(s.currentBet);
                statusMessage_ = s.displayName + " foi All-In (" + std::to_string(s.currentBet) + ").";
            } else {
                s.lastActionLabel = "Call " + std::to_string(pay);
                statusMessage_ = s.displayName + " pagou " + std::to_string(pay) + ".";
            }
            break;
        }

        case PokerActionType::Bet:
        case PokerActionType::Raise:
        case PokerActionType::AllIn: {
            int targetTotal = 0;
            if (action.type == PokerActionType::AllIn) {
                if (!la.canAllIn) return false;
                targetTotal = s.currentBet + s.chips;
            } else if (action.type == PokerActionType::Bet) {
                if (!la.canBet) return false;
                if (action.amount < la.minBetOrRaiseTo || action.amount > la.maxBetOrRaiseTo) {
                    return false;
                }
                targetTotal = action.amount;
            } else {
                if (!la.canRaise) return false;
                if (action.amount < la.minBetOrRaiseTo || action.amount > la.maxBetOrRaiseTo) {
                    return false;
                }
                targetTotal = action.amount;
            }

            const int added = targetTotal - s.currentBet;
            if (added <= 0 || added > s.chips) {
                return false;
            }
            const int prevHighest = currentHighestBet_;
            s.chips -= added;
            s.currentBet += added;
            s.totalCommittedThisHand += added;
            potTotal_ += added;
            s.actedThisStreet = true;
            if (s.chips == 0) {
                s.allIn = true;
            }

            if (targetTotal > prevHighest) {
                const int inc = targetTotal - prevHighest;
                currentHighestBet_ = targetTotal;
                const bool fullRaise = (inc >= minRaiseDelta_);
                if (fullRaise) {
                    minRaiseDelta_ = inc;
                    ++fullRaiseEpoch_;
                    ++streetRaiseCount_;
                    s.lastActedFullRaiseEpoch = fullRaiseEpoch_;
                    for (int i = 0; i < numSeats(); ++i) {
                        if (i == seatIndex) continue;
                        auto& other = seats_[static_cast<std::size_t>(i)];
                        if (!other.eliminated && !other.folded && !other.allIn) {
                            other.actedThisStreet = false;
                        }
                    }
                } else {
                    // Incomplete short all-in: does NOT re-open raising for players who already acted in this epoch
                    for (int i = 0; i < numSeats(); ++i) {
                        if (i == seatIndex) continue;
                        auto& other = seats_[static_cast<std::size_t>(i)];
                        if (!other.eliminated && !other.folded && !other.allIn && other.currentBet < targetTotal) {
                            other.actedThisStreet = false;
                        }
                    }
                }

                if (s.allIn) {
                    s.lastActionLabel = "All-In " + std::to_string(s.currentBet);
                    statusMessage_ = s.displayName + " foi All-In para " + std::to_string(s.currentBet) + "!";
                } else if (prevHighest == 0) {
                    s.lastActionLabel = "Bet " + std::to_string(s.currentBet);
                    statusMessage_ = s.displayName + " apostou " + std::to_string(s.currentBet) + ".";
                } else {
                    s.lastActionLabel = "Raise " + std::to_string(s.currentBet);
                    statusMessage_ = s.displayName + " aumentou para " + std::to_string(s.currentBet) + ".";
                }
            } else {
                s.lastActedFullRaiseEpoch = fullRaiseEpoch_;
                if (s.allIn) {
                    s.lastActionLabel = "All-In " + std::to_string(s.currentBet);
                    statusMessage_ = s.displayName + " pagou All-In (" + std::to_string(s.currentBet) + ").";
                } else {
                    s.lastActionLabel = "Call " + std::to_string(added);
                    statusMessage_ = s.displayName + " pagou " + std::to_string(added) + ".";
                }
            }
            break;
        }
    }

    // Keep public actions before advancing the street can replace the status.
    if (recentActions_.size() == 5) recentActions_.erase(recentActions_.begin());
    recentActions_.push_back(statusMessage_);
    advanceAfterAction(seatIndex);
    return true;
}

void PokerEngine::advanceAfterAction(int actingSeat) {
    int nonFolded = 0;
    int canActCount = 0;
    int needToCall = 0;
    bool allSettled = true;

    for (const auto& s : seats_) {
        if (s.eliminated || s.folded) continue;
        ++nonFolded;
        if (!s.allIn) {
            ++canActCount;
            if (s.currentBet < currentHighestBet_) {
                ++needToCall;
            }
            if (!s.actedThisStreet || s.currentBet != currentHighestBet_) {
                allSettled = false;
            }
        }
    }

    if (nonFolded <= 1) {
        resolveUncontestedHand();
        return;
    }

    if (allSettled || (canActCount <= 1 && needToCall == 0)) {
        if (canActCount <= 1) {
            runOutRemainingBoard();
            resolveShowdown();
        } else {
            dealNextStreetOrShowdown();
        }
        return;
    }

    const int n = numSeats();
    for (int offset = 1; offset <= n; ++offset) {
        const int idx = (actingSeat + offset) % n;
        const auto& candidate = seats_[static_cast<std::size_t>(idx)];
        if (candidate.eliminated || candidate.folded || candidate.allIn) continue;
        if (!candidate.actedThisStreet || candidate.currentBet < currentHighestBet_) {
            currentSeat_ = idx;
            return;
        }
    }

    dealNextStreetOrShowdown();
}

void PokerEngine::dealNextStreetOrShowdown() {
    switch (street_) {
        case PokerStreet::Preflop:
            resetStreetBettingState();
            if (deck_.size() >= 8) {
                (void)drawCard(); // Burn
            }
            for (int i = 0; i < 3; ++i) {
                communityCards_.push_back(drawCard());
            }
            street_ = PokerStreet::Flop;
            break;

        case PokerStreet::Flop:
            resetStreetBettingState();
            if (deck_.size() >= 4) {
                (void)drawCard(); // Burn
            }
            communityCards_.push_back(drawCard());
            street_ = PokerStreet::Turn;
            break;

        case PokerStreet::Turn:
            resetStreetBettingState();
            if (deck_.size() >= 2) {
                (void)drawCard(); // Burn
            }
            communityCards_.push_back(drawCard());
            street_ = PokerStreet::River;
            break;

        case PokerStreet::River:
            resolveShowdown();
            return;

        case PokerStreet::Showdown:
        case PokerStreet::HandOver:
        case PokerStreet::MatchOver:
            return;
    }

    currentSeat_ = nextMatchingSeat(dealerSeat_, true, true, false);

    if (currentSeat_ < 0) {
        runOutRemainingBoard();
        resolveShowdown();
    }
}

void PokerEngine::runOutRemainingBoard() {
    while (communityCards_.size() < 5) {
        if (communityCards_.empty()) {
            if (deck_.size() >= 8) (void)drawCard();
            for (int i = 0; i < 3; ++i) communityCards_.push_back(drawCard());
        } else if (communityCards_.size() == 3) {
            if (deck_.size() >= 4) (void)drawCard();
            communityCards_.push_back(drawCard());
        } else {
            if (deck_.size() >= 2) (void)drawCard();
            communityCards_.push_back(drawCard());
        }
    }
}

std::vector<PokerSidePot> PokerEngine::computeSidePots(int* outRefundSeat, int* outRefundAmount) const {
    if (outRefundSeat) *outRefundSeat = -1;
    if (outRefundAmount) *outRefundAmount = 0;

    std::vector<int> levels;
    levels.reserve(seats_.size());
    for (const auto& s : seats_) {
        if (s.totalCommittedThisHand > 0) {
            levels.push_back(s.totalCommittedThisHand);
        }
    }
    std::sort(levels.begin(), levels.end());
    levels.erase(std::unique(levels.begin(), levels.end()), levels.end());

    std::vector<PokerSidePot> pots;
    int prevLevel = 0;
    for (int level : levels) {
        const int sliceWidth = level - prevLevel;
        if (sliceWidth <= 0) continue;

        int sliceAmount = 0;
        std::vector<int> eligible;
        for (int i = 0; i < numSeats(); ++i) {
            const auto& s = seats_[static_cast<std::size_t>(i)];
            const int contrib = std::max(0, std::min(sliceWidth, s.totalCommittedThisHand - prevLevel));
            sliceAmount += contrib;
            if (!s.eliminated && !s.folded && s.totalCommittedThisHand >= level) {
                eligible.push_back(i);
            }
        }
        prevLevel = level;
        if (sliceAmount <= 0) continue;

        if (eligible.size() == 1) {
            if (outRefundSeat && outRefundAmount) {
                *outRefundSeat = eligible[0];
                *outRefundAmount += sliceAmount;
            }
            continue;
        }

        if (eligible.empty()) {
            // Fallback: dead money without active contender merges into last contested pot if any
            if (!pots.empty()) {
                pots.back().amount += sliceAmount;
            }
            continue;
        }

        if (!pots.empty() && pots.back().eligibleSeats == eligible) {
            pots.back().amount += sliceAmount;
        } else {
            PokerSidePot sp;
            sp.amount = sliceAmount;
            sp.eligibleSeats = std::move(eligible);
            pots.push_back(std::move(sp));
        }
    }

    return pots;
}

const std::vector<PokerSidePot>& PokerEngine::liveSidePots() const {
    cachedSidePots_ = computeSidePots(nullptr, nullptr);
    return cachedSidePots_;
}

void PokerEngine::resolveUncontestedHand() {
    int winner = -1;
    for (int i = 0; i < numSeats(); ++i) {
        const auto& s = seats_[static_cast<std::size_t>(i)];
        if (!s.eliminated && !s.folded) {
            winner = i;
            break;
        }
    }

    PokerHandResult res;
    res.handNumber = handNumber_;
    res.wentToShowdown = false;
    res.totalPot = potTotal_;

    if (winner >= 0) {
        seats_[static_cast<std::size_t>(winner)].chips += potTotal_;
        PokerSidePot mainPot;
        mainPot.amount = potTotal_;
        mainPot.eligibleSeats = {winner};
        mainPot.winnerSeats = {winner};
        res.pots.push_back(std::move(mainPot));
        res.summaryMessage = seats_[static_cast<std::size_t>(winner)].displayName +
                             " venceu +" + std::to_string(potTotal_) + " (todos desistiram).";
    }

    street_ = PokerStreet::HandOver;
    currentSeat_ = -1;
    lastHandResult_ = std::move(res);
    finalizeHandAndCheckMatchOver(handStartChips_);
}

void PokerEngine::resolveShowdown() {
    int refundSeat = -1;
    int refundAmount = 0;
    std::vector<PokerSidePot> pots = computeSidePots(&refundSeat, &refundAmount);

    if (refundSeat >= 0 && refundAmount > 0) {
        seats_[static_cast<std::size_t>(refundSeat)].chips += refundAmount;
    }

    std::vector<EvaluatedHand> evals(static_cast<std::size_t>(numSeats()));
    std::vector<bool> hasEval(static_cast<std::size_t>(numSeats()), false);

    for (int i = 0; i < numSeats(); ++i) {
        const auto& s = seats_[static_cast<std::size_t>(i)];
        if (s.eliminated || s.folded || !s.hasCards) continue;
        std::vector<PokerCard> seven;
        seven.reserve(7);
        seven.push_back(s.hand[0]);
        seven.push_back(s.hand[1]);
        for (const auto& cc : communityCards_) {
            seven.push_back(cc);
        }
        evals[static_cast<std::size_t>(i)] = evaluateBest(seven);
        hasEval[static_cast<std::size_t>(i)] = true;
    }

    const int n = numSeats();
    std::vector<int> wonPerSeat(static_cast<std::size_t>(n), 0);
    int totalAwarded = 0;

    for (auto& pot : pots) {
        uint32_t bestScore = 0;
        for (int idx : pot.eligibleSeats) {
            if (hasEval[static_cast<std::size_t>(idx)]) {
                bestScore = std::max(bestScore, evals[static_cast<std::size_t>(idx)].score);
            }
        }
        for (int idx : pot.eligibleSeats) {
            if (hasEval[static_cast<std::size_t>(idx)] &&
                evals[static_cast<std::size_t>(idx)].score == bestScore) {
                pot.winnerSeats.push_back(idx);
            }
        }
        if (pot.winnerSeats.empty() && !pot.eligibleSeats.empty()) {
            pot.winnerSeats.push_back(pot.eligibleSeats[0]);
        }

        // Sort winners clockwise starting immediately left of dealer for odd-chip remainder
        std::sort(pot.winnerSeats.begin(), pot.winnerSeats.end(), [&](int a, int b) {
            const int da = (a - dealerSeat_ - 1 + n) % n;
            const int db = (b - dealerSeat_ - 1 + n) % n;
            return da < db;
        });

        const int wCount = static_cast<int>(pot.winnerSeats.size());
        if (wCount > 0) {
            const int share = pot.amount / wCount;
            const int rem = pot.amount % wCount;
            for (int w = 0; w < wCount; ++w) {
                const int seatIdx = pot.winnerSeats[static_cast<std::size_t>(w)];
                const int gain = share + (w < rem ? 1 : 0);
                seats_[static_cast<std::size_t>(seatIdx)].chips += gain;
                wonPerSeat[static_cast<std::size_t>(seatIdx)] += gain;
                totalAwarded += gain;
            }
        }
    }

    PokerHandResult res;
    res.handNumber = handNumber_;
    res.wentToShowdown = true;
    res.totalPot = totalAwarded;
    res.uncalledRefundSeat = refundSeat;
    res.uncalledRefundAmount = refundAmount;
    res.pots = std::move(pots);

    for (int i = 0; i < n; ++i) {
        PokerSeatHandSummary sum;
        sum.seatIndex = i;
        sum.folded = seats_[static_cast<std::size_t>(i)].folded;
        sum.reachedShowdown = hasEval[static_cast<std::size_t>(i)];
        if (sum.reachedShowdown) {
            sum.evaluated = evals[static_cast<std::size_t>(i)];
        }
        sum.wonAmount = wonPerSeat[static_cast<std::size_t>(i)];
        res.seatSummaries.push_back(std::move(sum));
    }

    if (!res.pots.empty() && !res.pots[0].winnerSeats.empty()) {
        const int mainW = res.pots[0].winnerSeats[0];
        const std::string catName = hasEval[static_cast<std::size_t>(mainW)]
                                        ? evals[static_cast<std::size_t>(mainW)].categoryNamePt()
                                        : "";
        if (res.pots[0].winnerSeats.size() > 1) {
            res.summaryMessage = "Empate no Pote Principal (" + catName + ")";
        } else {
            res.summaryMessage = seats_[static_cast<std::size_t>(mainW)].displayName +
                                 " venceu com " + catName + " (+" + std::to_string(wonPerSeat[static_cast<std::size_t>(mainW)]) + ")";
        }
    } else if (refundSeat >= 0) {
        res.summaryMessage = seats_[static_cast<std::size_t>(refundSeat)].displayName + " recebeu aposta nao paga.";
    }

    street_ = PokerStreet::Showdown;
    currentSeat_ = -1;
    lastHandResult_ = std::move(res);
    finalizeHandAndCheckMatchOver(handStartChips_);
}

void PokerEngine::finalizeHandAndCheckMatchOver(const std::vector<int>& initialChips) {
    int aliveCount = 0;
    int lastAlive = -1;
    int topChipSeat = -1;
    int topChips = -1;
    int totalHumanCount = 0;
    int aliveHumanCount = 0;

    for (int i = 0; i < numSeats(); ++i) {
        auto& s = seats_[static_cast<std::size_t>(i)];
        if (i < static_cast<int>(initialChips.size())) {
            s.lastHandNetDelta = s.chips - initialChips[static_cast<std::size_t>(i)];
        }
        if (s.chips <= 0) {
            s.chips = 0;
            s.eliminated = true;
        }
        if (s.type == PokerSeatType::Human) {
            ++totalHumanCount;
            if (!s.eliminated) ++aliveHumanCount;
        }
        if (!s.eliminated) {
            ++aliveCount;
            lastAlive = i;
            if (s.chips > topChips) {
                topChips = s.chips;
                topChipSeat = i;
            }
        }
    }

    if (lastHandResult_.seatSummaries.empty()) {
        for (int i = 0; i < numSeats(); ++i) {
            PokerSeatHandSummary sum;
            sum.seatIndex = i;
            sum.folded = seats_[static_cast<std::size_t>(i)].folded;
            sum.netDelta = seats_[static_cast<std::size_t>(i)].lastHandNetDelta;
            if (!sum.folded && !seats_[static_cast<std::size_t>(i)].eliminated) {
                sum.wonAmount = potTotal_;
            }
            lastHandResult_.seatSummaries.push_back(std::move(sum));
        }
    } else {
        for (int i = 0; i < numSeats() && i < static_cast<int>(lastHandResult_.seatSummaries.size()); ++i) {
            lastHandResult_.seatSummaries[static_cast<std::size_t>(i)].netDelta =
                seats_[static_cast<std::size_t>(i)].lastHandNetDelta;
        }
    }

    const int localIdx = tableConfig_.localHumanSeatIndex;
    const bool soleLocalHumanBusted = tableConfig_.stopOnHumanBust &&
                                      totalHumanCount == 1 &&
                                      localIdx >= 0 && localIdx < numSeats() &&
                                      seats_[static_cast<std::size_t>(localIdx)].eliminated;

    if (aliveCount <= 1 || soleLocalHumanBusted) {
        street_ = PokerStreet::MatchOver;
        matchWinnerSeat_ = (aliveCount == 1) ? lastAlive : topChipSeat;
        currentSeat_ = -1;
        if (matchWinnerSeat_ == localIdx && localIdx >= 0 && !winGoldAwarded_) {
            pendingWinGold_ = tableConfig_.targetWinGold;
            statusMessage_ = "Voce venceu a mesa de Poker! (+" + std::to_string(pendingWinGold_) + " Gold)";
        } else if (matchWinnerSeat_ >= 0 && matchWinnerSeat_ < numSeats()) {
            statusMessage_ = seats_[static_cast<std::size_t>(matchWinnerSeat_)].displayName + " venceu o torneio!";
        }
    } else {
        statusMessage_ = lastHandResult_.summaryMessage;
    }
}

int PokerEngine::consumePendingWinGold() {
    if (pendingWinGold_ <= 0 || winGoldAwarded_) {
        return 0;
    }
    const int amt = pendingWinGold_;
    pendingWinGold_ = 0;
    winGoldAwarded_ = true;
    return amt;
}

EvaluatedHand PokerEngine::evaluateFive(const std::array<PokerCard, 5>& cards) {
    std::array<PokerCard, 5> sorted = cards;
    std::sort(sorted.begin(), sorted.end(), [](const PokerCard& a, const PokerCard& b) {
        return cardValue(a) > cardValue(b);
    });

    std::array<int, 5> r{};
    for (int i = 0; i < 5; ++i) {
        r[static_cast<std::size_t>(i)] = cardValue(sorted[static_cast<std::size_t>(i)]);
    }

    bool isFlush = true;
    for (int i = 1; i < 5; ++i) {
        if (sorted[static_cast<std::size_t>(i)].suit != sorted[0].suit) {
            isFlush = false;
            break;
        }
    }

    // Count rank occurrences (sorted by count desc, then rank desc)
    struct RankGroup {
        int rank = 0;
        int count = 0;
    };
    std::array<RankGroup, 5> groups{};
    int groupCount = 0;
    for (int i = 0; i < 5; ++i) {
        bool found = false;
        for (int g = 0; g < groupCount; ++g) {
            if (groups[static_cast<std::size_t>(g)].rank == r[static_cast<std::size_t>(i)]) {
                ++groups[static_cast<std::size_t>(g)].count;
                found = true;
                break;
            }
        }
        if (!found) {
            groups[static_cast<std::size_t>(groupCount++)] = RankGroup{r[static_cast<std::size_t>(i)], 1};
        }
    }
    std::sort(groups.begin(), groups.begin() + groupCount, [](const RankGroup& a, const RankGroup& b) {
        if (a.count != b.count) return a.count > b.count;
        return a.rank > b.rank;
    });

    bool isStraight = false;
    int straightHigh = 0;
    if (groupCount == 5) {
        if (r[0] - r[4] == 4) {
            isStraight = true;
            straightHigh = r[0];
        } else if (r[0] == 14 && r[1] == 5 && r[2] == 4 && r[3] == 3 && r[4] == 2) {
            isStraight = true;
            straightHigh = 5;
            // Reorder wheel as 5-4-3-2-A
            const PokerCard ace = sorted[0];
            for (int i = 0; i < 4; ++i) sorted[static_cast<std::size_t>(i)] = sorted[static_cast<std::size_t>(i + 1)];
            sorted[4] = ace;
        }
    }

    EvaluatedHand res;
    res.bestFive = sorted;

    if (isFlush && isStraight) {
        res.category = (straightHigh == 14) ? HandCategory::RoyalFlush : HandCategory::StraightFlush;
        res.score = packScore(res.category, static_cast<uint32_t>(straightHigh));
    } else if (groups[0].count == 4) {
        res.category = HandCategory::FourOfAKind;
        res.score = packScore(res.category,
                              static_cast<uint32_t>(groups[0].rank),
                              static_cast<uint32_t>(groups[1].rank));
    } else if (groups[0].count == 3 && groupCount >= 2 && groups[1].count == 2) {
        res.category = HandCategory::FullHouse;
        res.score = packScore(res.category,
                              static_cast<uint32_t>(groups[0].rank),
                              static_cast<uint32_t>(groups[1].rank));
    } else if (isFlush) {
        res.category = HandCategory::Flush;
        res.score = packScore(res.category,
                              static_cast<uint32_t>(r[0]),
                              static_cast<uint32_t>(r[1]),
                              static_cast<uint32_t>(r[2]),
                              static_cast<uint32_t>(r[3]),
                              static_cast<uint32_t>(r[4]));
    } else if (isStraight) {
        res.category = HandCategory::Straight;
        res.score = packScore(res.category, static_cast<uint32_t>(straightHigh));
    } else if (groups[0].count == 3) {
        res.category = HandCategory::ThreeOfAKind;
        res.score = packScore(res.category,
                              static_cast<uint32_t>(groups[0].rank),
                              static_cast<uint32_t>(groups[1].rank),
                              static_cast<uint32_t>(groups[2].rank));
    } else if (groups[0].count == 2 && groupCount >= 2 && groups[1].count == 2) {
        res.category = HandCategory::TwoPair;
        res.score = packScore(res.category,
                              static_cast<uint32_t>(groups[0].rank),
                              static_cast<uint32_t>(groups[1].rank),
                              static_cast<uint32_t>(groups[2].rank));
    } else if (groups[0].count == 2) {
        res.category = HandCategory::OnePair;
        res.score = packScore(res.category,
                              static_cast<uint32_t>(groups[0].rank),
                              static_cast<uint32_t>(groups[1].rank),
                              static_cast<uint32_t>(groups[2].rank),
                              static_cast<uint32_t>(groups[3].rank));
    } else {
        res.category = HandCategory::HighCard;
        res.score = packScore(res.category,
                              static_cast<uint32_t>(r[0]),
                              static_cast<uint32_t>(r[1]),
                              static_cast<uint32_t>(r[2]),
                              static_cast<uint32_t>(r[3]),
                              static_cast<uint32_t>(r[4]));
    }

    return res;
}

EvaluatedHand PokerEngine::evaluateBest(const std::vector<PokerCard>& cards) {
    EvaluatedHand best{};
    const int n = static_cast<int>(cards.size());
    if (n < 5) {
        return best;
    }
    if (n == 5) {
        std::array<PokerCard, 5> five{cards[0], cards[1], cards[2], cards[3], cards[4]};
        return evaluateFive(five);
    }

    bool first = true;
    for (int a = 0; a < n - 4; ++a) {
        for (int b = a + 1; b < n - 3; ++b) {
            for (int c = b + 1; c < n - 2; ++c) {
                for (int d = c + 1; d < n - 1; ++d) {
                    for (int e = d + 1; e < n; ++e) {
                        std::array<PokerCard, 5> five{
                            cards[static_cast<std::size_t>(a)],
                            cards[static_cast<std::size_t>(b)],
                            cards[static_cast<std::size_t>(c)],
                            cards[static_cast<std::size_t>(d)],
                            cards[static_cast<std::size_t>(e)],
                        };
                        const EvaluatedHand ev = evaluateFive(five);
                        if (first || ev.score > best.score) {
                            best = ev;
                            first = false;
                        }
                    }
                }
            }
        }
    }
    return best;
}

float PokerEngine::estimateHandStrength(int seatIndex) const {
    const auto& s = seats_[static_cast<std::size_t>(seatIndex)];
    const int r1 = std::max(cardValue(s.hand[0]), cardValue(s.hand[1]));
    const int r2 = std::min(cardValue(s.hand[0]), cardValue(s.hand[1]));
    const bool suited = (s.hand[0].suit == s.hand[1].suit);
    const int gap = r1 - r2;

    if (communityCards_.empty()) {
        float strength = 0.20f;
        if (r1 == r2) {
            strength = 0.56f + static_cast<float>(r1 - 2) * 0.032f;
        } else {
            strength = 0.16f + static_cast<float>(r1 - 2) * 0.024f + static_cast<float>(r2 - 2) * 0.015f;
            if (suited) strength += 0.06f;
            if (gap <= 2) strength += 0.04f;
        }
        return std::clamp(strength, 0.05f, 0.98f);
    }

    std::vector<PokerCard> all;
    all.reserve(7);
    all.push_back(s.hand[0]);
    all.push_back(s.hand[1]);
    for (const auto& cc : communityCards_) all.push_back(cc);
    const EvaluatedHand ev = evaluateBest(all);

    float strength = 0.22f;
    switch (ev.category) {
        case HandCategory::HighCard:      strength = 0.22f + static_cast<float>(r1) * 0.008f; break;
        case HandCategory::OnePair:       strength = 0.48f + static_cast<float>(r1) * 0.006f; break;
        case HandCategory::TwoPair:       strength = 0.68f; break;
        case HandCategory::ThreeOfAKind:  strength = 0.78f; break;
        case HandCategory::Straight:      strength = 0.84f; break;
        case HandCategory::Flush:         strength = 0.89f; break;
        case HandCategory::FullHouse:     strength = 0.94f; break;
        case HandCategory::FourOfAKind:   strength = 0.97f; break;
        case HandCategory::StraightFlush: strength = 0.99f; break;
        case HandCategory::RoyalFlush:    strength = 1.00f; break;
    }

    // Flush draw bonus on Flop/Turn
    if (communityCards_.size() < 5 && ev.category < HandCategory::Flush) {
        std::array<int, 4> suitCounts{0, 0, 0, 0};
        for (const auto& c : all) ++suitCounts[static_cast<std::size_t>(c.suit)];
        for (int sc : suitCounts) {
            if (sc == 4) {
                strength += 0.10f;
                break;
            }
        }
    }

    return std::clamp(strength, 0.05f, 1.0f);
}

PokerAction PokerEngine::chooseBotAction(int seatIndex) const {
    const LegalPokerActions la = legalActions(seatIndex);
    const auto& s = seats_[static_cast<std::size_t>(seatIndex)];
    const float strength = estimateHandStrength(seatIndex);
    const uint32_t roll = nextXorshift32(const_cast<uint32_t&>(rngState_)) % 100u;

    const float toCall = static_cast<float>(la.callAmount);
    const float potOdds = (toCall > 0.0f) ? (toCall / std::max(1.0f, static_cast<float>(potTotal_) + toCall)) : 0.0f;

    if (la.canCheck) {
        const bool canAggro = (la.canBet || la.canRaise) && streetRaiseCount_ < kMaxBotRaisesPerStreet;
        if (canAggro && (strength > 0.64f || (strength > 0.45f && roll < 22u))) {
            const int desired = std::max(la.minBetOrRaiseTo,
                                         s.currentBet + std::max(currentBigBlind_, potTotal_ / 2));
            const int target = std::clamp(desired, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
            return PokerAction{la.canBet ? PokerActionType::Bet : PokerActionType::Raise, target};
        }
        return PokerAction{PokerActionType::Check, 0};
    }

    // Facing a bet
    const float effStrength = strength + (roll < 12u ? 0.08f : 0.0f);
    const bool canRaiseNow = la.canRaise && streetRaiseCount_ < kMaxBotRaisesPerStreet;
    if (canRaiseNow && effStrength > 0.78f && roll < 55u) {
        const int desired = std::max(la.minBetOrRaiseTo,
                                     currentHighestBet_ + std::max(minRaiseDelta_, potTotal_ / 2));
        const int target = std::clamp(desired, la.minBetOrRaiseTo, la.maxBetOrRaiseTo);
        return PokerAction{PokerActionType::Raise, target};
    }

    if (la.canCall) {
        // Call if hand beats pot odds (or cheap call <= 2BB with decent equity)
        if (effStrength >= potOdds + 0.08f || (la.callAmount <= currentBigBlind_ && effStrength >= 0.30f)) {
            return PokerAction{PokerActionType::Call, 0};
        }
    }

    if (la.canFold) {
        return PokerAction{PokerActionType::Fold, 0};
    }
    if (la.canCall) {
        return PokerAction{PokerActionType::Call, 0};
    }
    return PokerAction{PokerActionType::Check, 0};
}

} // namespace xc::loft::cards
