// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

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

class UnoEngine {
public:
    explicit UnoEngine(uint32_t seed = 0x50534258u);

    void startNewGame(int numPlayers = 4);
    bool canPlayCard(int playerIndex, int cardHandIndex) const;
    bool playCard(int playerIndex, int cardHandIndex, CardColor chosenWildColor = CardColor::Red);
    void drawCard(int playerIndex);

    int numPlayers() const { return numPlayers_; }
    int currentPlayer() const { return currentPlayer_; }
    int direction() const { return direction_; }
    bool isGameOver() const { return winner_ >= 0; }
    int winner() const { return winner_; }

    const std::vector<Card>& getHand(int playerIndex) const;
    Card topCard() const { return topCard_; }
    CardColor activeColor() const { return activeColor_; }
    const std::string& statusMessage() const { return statusMessage_; }

    // Executes 1 bot turn if currentPlayer() > 0 and game is not over
    bool stepBotTurn();
    // Advances all pending bot turns until it's Player 0's turn or game over
    void updateBots();

private:
    void buildAndShuffleDeck();
    Card drawFromDeck();
    void advanceTurn(int steps = 1);
    CardColor pickBestBotWildColor(int playerIndex) const;

    uint32_t rngState_ = 0x50534258u;
    int numPlayers_ = 4;
    int currentPlayer_ = 0;
    int direction_ = 1; // +1 or -1
    int winner_ = -1;

    std::vector<Card> deck_;
    std::vector<Card> discardPile_;
    std::vector<std::vector<Card>> hands_;
    Card topCard_;
    CardColor activeColor_ = CardColor::Red;
    std::string statusMessage_;
};

} // namespace xc::loft::cards
