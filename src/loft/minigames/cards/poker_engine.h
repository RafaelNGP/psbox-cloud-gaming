// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "loft/loft_types.h"
#include "util/json.h"

namespace xc::loft::cards {

enum class PokerSuit : uint8_t {
    Clubs = 0,
    Diamonds = 1,
    Hearts = 2,
    Spades = 3
};

enum class PokerRank : uint8_t {
    Two = 2,
    Three = 3,
    Four = 4,
    Five = 5,
    Six = 6,
    Seven = 7,
    Eight = 8,
    Nine = 9,
    Ten = 10,
    Jack = 11,
    Queen = 12,
    King = 13,
    Ace = 14
};

struct PokerCard {
    PokerRank rank = PokerRank::Two;
    PokerSuit suit = PokerSuit::Spades;

    bool operator==(const PokerCard& o) const = default;
    std::string rankStr() const;    // "2".."10", "J", "Q", "K", "A"
    std::string suitAscii() const;  // "C", "D", "H", "S"
    std::string shortCode() const;  // e.g. "AS", "10H", "KD", "2C"
};

enum class PokerSeatType : uint8_t {
    Human = 0,
    Bot = 1
};

struct PokerSeatConfig {
    int seatId = 0; // Stable external/P2P seat id (-1 -> auto-assign seatIndex)
    PokerSeatType type = PokerSeatType::Bot;
    std::string playerId;
    std::string displayName;
    int startingChips = 1000;
    uint32_t avatarSeed = 0;
    bool hasAvatarConfig = false;
    xc::loft::AvatarConfig avatarConfig{};
};

struct PokerTableConfig {
    int smallBlind = 10;
    int bigBlind = 20;
    int defaultStartingChips = 1000;
    int blindIncreaseIntervalHands = 6; // 0 = fixed blinds; >0 doubles SB/BB every N hands
    int targetWinGold = xc::loft::kPokerWinGold; // 3 Gold
    int localHumanSeatIndex = 0;        // Seat credited with Gold on match win (-1 = none)
    bool stopOnHumanBust = true;        // Ends SP match immediately if sole local human busts
    std::vector<PokerSeatConfig> seats; // If empty, startNewMatch(numSeats) builds 1 Human + (N-1) Bots
};

struct PokerSeat {
    int seatIndex = 0;
    int seatId = 0;
    PokerSeatType type = PokerSeatType::Bot;
    std::string playerId;
    std::string displayName;
    uint32_t avatarSeed = 0;
    bool hasAvatarConfig = false;
    xc::loft::AvatarConfig avatarConfig{};

    int chips = 0;
    std::array<PokerCard, 2> hand{};
    bool hasCards = false;

    int currentBet = 0;             // Bet committed in current street
    int totalCommittedThisHand = 0; // Cumulative bet across all streets in current hand
    bool folded = false;
    bool allIn = false;
    bool eliminated = false;
    bool actedThisStreet = false;
    int lastActedFullRaiseEpoch = -1;

    std::string lastActionLabel;
    int lastHandNetDelta = 0;       // Final chips delta for last completed hand
};

enum class PokerStreet : uint8_t {
    Preflop = 0,
    Flop = 1,
    Turn = 2,
    River = 3,
    Showdown = 4,
    HandOver = 5,  // Uncontested fold win
    MatchOver = 6  // Tournament complete (<=1 player with chips, or sole human busted)
};

enum class PokerActionType : uint8_t {
    Fold = 0,
    Check = 1,
    Call = 2,
    Bet = 3,
    Raise = 4,
    AllIn = 5,
    NextHand = 6
};

struct PokerAction {
    PokerActionType type = PokerActionType::Fold;
    // Target TOTAL bet on the current street ("bet to" / "raise to") for Bet/Raise.
    // Ignored for Fold/Check/Call/AllIn.
    int amount = 0;
};

struct LegalPokerActions {
    bool canFold = false;
    bool canCheck = false;
    bool canCall = false;
    int callAmount = 0;      // Chips needed from seat.chips to match currentHighestBet
    bool canBet = false;     // CurrentHighestBet == 0
    bool canRaise = false;   // CurrentHighestBet > 0 and seat not blocked by incomplete all-in
    int minBetOrRaiseTo = 0; // Minimum total street bet ("to" amount)
    int maxBetOrRaiseTo = 0; // Maximum total street bet (= seat.currentBet + seat.chips)
    bool canAllIn = false;
};

enum class HandCategory : uint8_t {
    HighCard = 0,
    OnePair = 1,
    TwoPair = 2,
    ThreeOfAKind = 3,
    Straight = 4,
    Flush = 5,
    FullHouse = 6,
    FourOfAKind = 7,
    StraightFlush = 8,
    RoyalFlush = 9
};

struct EvaluatedHand {
    HandCategory category = HandCategory::HighCard;
    uint32_t score = 0; // Strictly ordered 24-bit comparable score
    std::array<PokerCard, 5> bestFive{};

    std::string categoryNamePt() const;
    std::string categoryNameEn() const;
};

struct PokerSidePot {
    int amount = 0;
    std::vector<int> eligibleSeats;
    std::vector<int> winnerSeats;
};

struct PokerSeatHandSummary {
    int seatIndex = 0;
    bool folded = false;
    bool reachedShowdown = false;
    EvaluatedHand evaluated{};
    int wonAmount = 0;
    int netDelta = 0;
};

struct PokerHandResult {
    int handNumber = 0;
    bool wentToShowdown = false;
    int totalPot = 0;
    int uncalledRefundSeat = -1;
    int uncalledRefundAmount = 0;
    std::vector<PokerSidePot> pots;
    std::vector<PokerSeatHandSummary> seatSummaries;
    std::string summaryMessage;
};

class PokerEngine {
public:
    explicit PokerEngine(uint32_t seed = 0x50534258u);

    // Match & Hand lifecycle
    void reseed(uint32_t seed);
    void startNewMatch(int numSeats = 4,
                       int startingChips = 1000,
                       int smallBlind = 10,
                       int bigBlind = 20,
                       const std::string& humanName = "Player",
                       const xc::loft::AvatarConfig* humanAvatar = nullptr);
    void startCustomMatch(const PokerTableConfig& config);
    // One authoritative engine per casual table. A client receives a read-only
    // projection containing public information and, at most, its own pocket.
    void startCasualMatch();
    bool setController(int index, PokerSeatType type, const std::string& name = {},
                       const AvatarConfig* avatar = nullptr);
    void finishCasualMatch();
    json::Value casualView(int viewerSeat) const;
    bool loadCasualView(const json::Value& view);

    bool startNextHand(); // Valid when street_ is Showdown or HandOver; returns false if MatchOver

    // Action submission (unified entry point for local & remote Human seats)
    LegalPokerActions legalActions(int seatIndex) const;
    bool submitAction(int seatIndex, const PokerAction& action);

    // Bot pacing (UI calls stepBotTurn() on timer; headless tests may use updateBots())
    bool stepBotTurn();
    void updateBots(int maxSteps = 256);

    // State inspection
    int numSeats() const { return static_cast<int>(seats_.size()); }
    const PokerSeat& seat(int seatIndex) const;
    const std::vector<PokerSeat>& seats() const { return seats_; }
    const PokerTableConfig& tableConfig() const { return tableConfig_; }

    PokerStreet street() const { return street_; }
    int handNumber() const { return handNumber_; }
    int currentSmallBlind() const { return currentSmallBlind_; }
    int currentBigBlind() const { return currentBigBlind_; }
    int dealerSeat() const { return dealerSeat_; }
    int smallBlindSeat() const { return sbSeat_; }
    int bigBlindSeat() const { return bbSeat_; }
    int currentSeat() const { return currentSeat_; }

    bool isHandOver() const {
        return street_ == PokerStreet::Showdown ||
               street_ == PokerStreet::HandOver ||
               street_ == PokerStreet::MatchOver;
    }
    bool isMatchOver() const { return street_ == PokerStreet::MatchOver; }
    int matchWinnerSeat() const { return matchWinnerSeat_; }

    bool isWaitingForHuman() const;
    bool isWaitingForBot() const;

    int potTotal() const { return potTotal_; }
    int currentHighestBet() const { return currentHighestBet_; }
    int minRaiseDelta() const { return minRaiseDelta_; }
    const std::vector<PokerCard>& communityCards() const { return communityCards_; }
    const std::vector<PokerSidePot>& liveSidePots() const;
    const PokerHandResult& lastHandResult() const { return lastHandResult_; }
    const std::vector<std::string>& recentActions() const { return recentActions_; }
    const std::string& statusMessage() const { return statusMessage_; }

    // Gold win reward query (returns kMinigameWinGold once when local human wins match)
    bool hasPendingWinGold() const { return pendingWinGold_ > 0 && !winGoldAwarded_; }
    int consumePendingWinGold();

    // Pure static 5..7 card hand evaluator
    static EvaluatedHand evaluateFive(const std::array<PokerCard, 5>& cards);
    static EvaluatedHand evaluateBest(const std::vector<PokerCard>& cards);
    static const char* handCategoryNamePt(HandCategory cat);
    static const char* handCategoryNameEn(HandCategory cat);

    // Deterministic test hook: overrides deck order (back = next card drawn) for the NEXT hand deal
    void setForcedDeckForNextHand(std::vector<PokerCard> drawOrderBackToTop);

private:
    struct EmptyView {};
    explicit PokerEngine(EmptyView) {}
    void initializeMatch(const PokerTableConfig& config, bool casual);
    bool applyActionInternal(int seatIndex, const PokerAction& action);
    void dealCurrentHand();
    void postBlinds();
    void resetStreetBettingState();
    void advanceAfterAction(int actingSeat);
    void dealNextStreetOrShowdown();
    void runOutRemainingBoard();
    void resolveUncontestedHand();
    void resolveShowdown();
    void finalizeHandAndCheckMatchOver(const std::vector<int>& initialChips);

    int countActiveNonEliminatedSeats() const;
    int nextMatchingSeat(int fromSeat, bool requireNotFolded, bool requireNotAllIn, bool requireChips) const;
    PokerAction chooseBotAction(int seatIndex) const;
    float estimateHandStrength(int seatIndex) const;
    void buildAndShuffleDeck();
    PokerCard drawCard();
    std::vector<PokerSidePot> computeSidePots(int* outRefundSeat, int* outRefundAmount) const;

    bool casual_ = false;
    bool viewOnly_ = false;
    uint32_t rngState_ = 0x50534258u;
    PokerTableConfig tableConfig_;
    std::vector<PokerSeat> seats_;
    std::vector<int> handStartChips_;

    PokerStreet street_ = PokerStreet::MatchOver;
    int handNumber_ = 0;
    int currentSmallBlind_ = 10;
    int currentBigBlind_ = 20;
    int dealerSeat_ = 0;
    int sbSeat_ = 0;
    int bbSeat_ = 1;
    int currentSeat_ = -1;
    int matchWinnerSeat_ = -1;

    int potTotal_ = 0;
    int currentHighestBet_ = 0;
    int minRaiseDelta_ = 20;
    int fullRaiseEpoch_ = 0;
    int streetRaiseCount_ = 0;

    std::vector<PokerCard> deck_;
    std::vector<PokerCard> forcedDeck_;
    std::vector<PokerCard> communityCards_;
    mutable std::vector<PokerSidePot> cachedSidePots_;
    PokerHandResult lastHandResult_;
    std::vector<std::string> recentActions_;
    std::string statusMessage_;

    int pendingWinGold_ = 0;
    bool winGoldAwarded_ = false;
};

} // namespace xc::loft::cards
