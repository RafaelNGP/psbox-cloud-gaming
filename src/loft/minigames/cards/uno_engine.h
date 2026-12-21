// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace xc::loft::cards {

enum class CardColor {
    Red = 0,
    Blue = 1,
    Green = 2,
    Yellow = 3,
    Wild = 4
};

enum class CardType {
    Number0_9 = 0,
    Skip = 1,
    Reverse = 2,
    DrawTwo = 3,
    WildChoice = 4,
    WildDrawFour = 5
};

struct Card {
    CardColor color = CardColor::Red;
    CardType type = CardType::Number0_9;
    int value = 0; // 0..9 for Number0_9

    std::string label() const;
};

enum class UnoTurnAction {
    None = 0,
    PlayCard,      // Played a card directly from hand
    DrawAndPlay,   // Drew 1 card from deck and immediately played it
    DrawAndPass,   // Drew 1 card from deck (unplayable) and passed turn
    PassNoCards,   // Deck & discard exhausted; passed turn
    DrawKeepTurn,  // Human drew 1 playable card and keeps turn to play it or pass
    PassAfterDraw  // Human chose to pass after drawing a playable card
};

struct UnoTurnEvent {
    bool valid = false;
    int actingPlayer = -1;       // 0..numPlayers-1
    UnoTurnAction action = UnoTurnAction::None;
    Card card{};                 // Played card (PlayCard/DrawAndPlay) or drawn card (DrawAndPass)
    CardColor chosenWildColor = CardColor::Red;
    CardColor activeColorAfter = CardColor::Red;
    int nextPlayer = 0;          // Next seat when !gameOver, else -1
    int affectedPlayer = -1;     // Victim of Skip, +2, +4, or 2-player Reverse
    int drawPenaltyCount = 0;    // Actual cards drawn by affectedPlayer (0, 2, or 4)
    bool reversed = false;       // True when Reverse card played
    bool skipped = false;        // True when Skip / +2 / +4 / 2p Reverse skipped affectedPlayer
    bool gameOver = false;
    int winner = -1;
};

class UnoEngine {
    friend struct UnoRoom;
public:
    explicit UnoEngine(uint32_t seed = 0x50534258u);

    void startRoomGame(uint32_t seed, int first);
    void setSeatName(int seat, const std::string& name);
    void startNewGame(int numPlayers = 4);
    bool canPlayCard(int playerIndex, int cardHandIndex) const;
    bool playCard(int playerIndex, int cardHandIndex, CardColor chosenWildColor = CardColor::Red);
    bool playCard(int playerIndex, int cardHandIndex, CardColor chosenWildColor, UnoTurnEvent* outEvent);
    void drawCard(int playerIndex);
    void drawCard(int playerIndex, UnoTurnEvent* outEvent);
    bool passAfterDraw(int playerIndex, UnoTurnEvent* outEvent = nullptr);
    bool hasPendingDrawnCard(int playerIndex) const {
        return !isGameOver() &&
               pendingDrawnSeat_ >= 0 &&
               pendingDrawnSeat_ == playerIndex &&
               pendingDrawnSeat_ == currentPlayer_ &&
               pendingDrawnIndex_ >= 0 &&
               pendingDrawnIndex_ < static_cast<int>(getHand(playerIndex).size());
    }
    int pendingDrawnIndex() const { return pendingDrawnIndex_; }

    std::string playerLabel(int playerIndex) const;
    int numPlayers() const { return numPlayers_; }
    // A reserved chair controlled by a bot is not a local participant.
    const char* objectActivity(int localSeat) const {
        return !isGameOver() && localSeat >= 0 && localSeat < numPlayers_ ? "uno" : "";
    }
    int currentPlayer() const { return currentPlayer_; }
    int direction() const { return direction_; }
    bool isGameOver() const { return winner_ >= 0; }
    int winner() const { return winner_; }

    const std::vector<Card>& getHand(int playerIndex) const;
    Card topCard() const { return topCard_; }
    CardColor activeColor() const { return activeColor_; }
    const std::string& statusMessage() const { return statusMessage_; }
    const UnoTurnEvent& lastEvent() const { return lastEvent_; }

    // Executes 1 bot turn if currentPlayer() > 0 and game is not over
    bool stepBotTurn();
    bool stepBotTurn(UnoTurnEvent& outEvent);
    // The room decides which seat is currently controlled by a bot, including seat 0.
    bool stepRoomBot(UnoTurnEvent& outEvent);
    // Advances all pending bot turns until it's Player 0's turn or game over
    void updateBots();

private:
    bool cardMatchesTop(const Card& card) const;
    bool playCardInternal(int playerIndex, int cardHandIndex, CardColor chosenWildColor,
                          bool drewBeforePlay, UnoTurnEvent* outEvent);
    void buildAndShuffleDeck();
    Card drawFromDeck();
    void advanceTurn(int steps = 1);
    CardColor pickBestBotWildColor(int playerIndex) const;

    uint32_t rngState_ = 0x50534258u;
    int numPlayers_ = 4;
    int currentPlayer_ = 0;
    int direction_ = 1; // +1 or -1
    int winner_ = -1;
    int pendingDrawnSeat_ = -1;
    int pendingDrawnIndex_ = -1;

    std::array<const char*, 4> botNames_{};
    std::array<std::string, 4> seatNames_{};
    bool roomGame_ = false;
    bool projected_ = false;
    int viewer_ = -1;
    std::vector<Card> deck_;
    std::vector<Card> discardPile_;
    std::vector<std::vector<Card>> hands_;
    Card topCard_;
    CardColor activeColor_ = CardColor::Red;
    std::string statusMessage_;
    UnoTurnEvent lastEvent_{};
};

} // namespace xc::loft::cards
