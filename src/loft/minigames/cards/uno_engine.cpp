// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/cards/uno_engine.h"
#include "loft/minigames/bot_names.h"
#include "loft/loft_text.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>

namespace xc::loft::cards {
namespace {

constexpr uint32_t kDefaultSeed = 0x50534258u;
constexpr std::array<CardColor, 4> kRegularColors = {
    CardColor::Red,
    CardColor::Blue,
    CardColor::Green,
    CardColor::Yellow,
};

bool isRegularColor(CardColor color) {
    return color == CardColor::Red || color == CardColor::Blue ||
           color == CardColor::Green || color == CardColor::Yellow;
}

bool isWildCard(const Card& card) {
    return card.color == CardColor::Wild ||
           card.type == CardType::WildChoice ||
           card.type == CardType::WildDrawFour;
}

uint32_t nextXorshift32(uint32_t& state) {
    if (state == 0u) {
        state = kDefaultSeed;
    }
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

void shuffleCards(std::vector<Card>& cards, uint32_t& rngState) {
    for (std::size_t i = cards.size(); i > 1; --i) {
        const std::size_t j = static_cast<std::size_t>(nextXorshift32(rngState) % i);
        std::swap(cards[i - 1], cards[j]);
    }
}

int wrappedPlayerIndex(int idx, int numPlayers) {
    if (numPlayers <= 0) {
        return 0;
    }
    int r = idx % numPlayers;
    if (r < 0) {
        r += numPlayers;
    }
    return r;
}

const char* colorName(CardColor color) {
    switch (color) {
        case CardColor::Red:    return loftText("Vermelho");
        case CardColor::Blue:   return loftText("Azul");
        case CardColor::Green:  return loftText("Verde");
        case CardColor::Yellow: return loftText("Amarelo");
        case CardColor::Wild:   return loftText("Coringa");
    }
    return "?";
}

} // namespace

std::string Card::label() const {
    switch (type) {
        case CardType::Number0_9:    return std::to_string(value);
        case CardType::Skip:         return loftText("Pular");
        case CardType::Reverse:      return loftText("Inverter");
        case CardType::DrawTwo:      return "+2";
        case CardType::WildChoice:   return loftText("Coringa");
        case CardType::WildDrawFour: return "+4";
    }
    return "?";
}

UnoEngine::UnoEngine(uint32_t seed)
    : rngState_(seed != 0u ? seed : kDefaultSeed) {
    startNewGame(4);
}

void UnoEngine::startRoomGame(uint32_t seed, int first) {
    rngState_ = seed ? seed : kDefaultSeed;
    startNewGame(4);
    roomGame_ = true;
    currentPlayer_ = std::clamp(first, 0, numPlayers_ - 1);
}

void UnoEngine::setSeatName(int seat, const std::string& name) {
    if (seat >= 0 && seat < numPlayers_) seatNames_[seat] = name;
}

void UnoEngine::startNewGame(int numPlayers) {
    seatNames_ = {};
    roomGame_ = projected_ = false;
    viewer_ = -1;
    numPlayers_ = std::clamp(numPlayers, 2, 4);
    const auto botNames = shuffledBotNames(rngState_);
    std::copy_n(botNames.begin(), numPlayers_ - 1, botNames_.begin() + 1);
    botNames_[0] = botNames[3];
    currentPlayer_ = 0;
    direction_ = 1;
    winner_ = -1;
    pendingDrawnSeat_ = -1;
    pendingDrawnIndex_ = -1;

    discardPile_.clear();
    hands_.assign(static_cast<std::size_t>(numPlayers_), {});
    for (auto& hand : hands_) {
        hand.reserve(7);
    }

    buildAndShuffleDeck();

    for (int round = 0; round < 7; ++round) {
        for (int p = 0; p < numPlayers_; ++p) {
            hands_[static_cast<std::size_t>(p)].push_back(drawFromDeck());
        }
    }

    // Guarantee the starting discard card is a colored Number0_9 card.
    int startIdx = -1;
    for (int i = static_cast<int>(deck_.size()) - 1; i >= 0; --i) {
        if (deck_[static_cast<std::size_t>(i)].type == CardType::Number0_9) {
            startIdx = i;
            break;
        }
    }

    if (startIdx >= 0) {
        topCard_ = deck_[static_cast<std::size_t>(startIdx)];
        deck_.erase(deck_.begin() + startIdx);
    } else {
        topCard_ = Card{CardColor::Red, CardType::Number0_9, 0};
    }

    discardPile_.push_back(topCard_);
    activeColor_ = isRegularColor(topCard_.color) ? topCard_.color : CardColor::Red;
    statusMessage_ = loftFormatText("Nova partida de UM para %1 jogadores! Carta inicial: ", std::to_string(numPlayers_)) +
                     colorName(activeColor_) + " " + topCard_.label() + ".";
    lastEvent_ = UnoTurnEvent{};
}

std::string UnoEngine::playerLabel(int playerIndex) const {
    if (playerIndex >= 0 && playerIndex < numPlayers_) {
        if (!seatNames_[playerIndex].empty()) return seatNames_[playerIndex];
        if (playerIndex > 0 || roomGame_) return botNames_[playerIndex];
    }
    return loftText("Você");
}

bool UnoEngine::cardMatchesTop(const Card& card) const {
    if (isWildCard(card)) {
        return true;
    }
    if (card.color == activeColor_) {
        return true;
    }
    if (card.type == CardType::Number0_9 &&
        topCard_.type == CardType::Number0_9 &&
        card.value == topCard_.value) {
        return true;
    }
    if (card.type != CardType::Number0_9 && card.type == topCard_.type) {
        return true;
    }
    return false;
}

bool UnoEngine::canPlayCard(int playerIndex, int cardHandIndex) const {
    if (projected_ && playerIndex != viewer_) return false;
    if (playerIndex < 0 || playerIndex >= static_cast<int>(hands_.size())) {
        return false;
    }
    if (pendingDrawnSeat_ == playerIndex && cardHandIndex != pendingDrawnIndex_) {
        return false;
    }
    const auto& hand = hands_[static_cast<std::size_t>(playerIndex)];
    if (cardHandIndex < 0 || cardHandIndex >= static_cast<int>(hand.size())) {
        return false;
    }

    return cardMatchesTop(hand[static_cast<std::size_t>(cardHandIndex)]);
}

bool UnoEngine::playCard(int playerIndex, int cardHandIndex, CardColor chosenWildColor) {
    return playCardInternal(playerIndex, cardHandIndex, chosenWildColor, false, nullptr);
}

bool UnoEngine::playCard(int playerIndex, int cardHandIndex, CardColor chosenWildColor, UnoTurnEvent* outEvent) {
    return playCardInternal(playerIndex, cardHandIndex, chosenWildColor, false, outEvent);
}

bool UnoEngine::playCardInternal(int playerIndex, int cardHandIndex, CardColor chosenWildColor,
                                 bool drewBeforePlay, UnoTurnEvent* outEvent) {
    if (projected_ || isGameOver() || playerIndex != currentPlayer_ || !canPlayCard(playerIndex, cardHandIndex)) {
        if (outEvent) {
            *outEvent = UnoTurnEvent{};
        }
        return false;
    }

    auto& hand = hands_[static_cast<std::size_t>(playerIndex)];
    const Card played = hand[static_cast<std::size_t>(cardHandIndex)];
    hand.erase(hand.begin() + cardHandIndex);
    if (pendingDrawnSeat_ == playerIndex) {
        pendingDrawnSeat_ = -1;
        pendingDrawnIndex_ = -1;
    }

    discardPile_.push_back(played);
    topCard_ = played;

    const bool wild = isWildCard(played);
    if (wild) {
        activeColor_ = isRegularColor(chosenWildColor) ? chosenWildColor : CardColor::Red;
    } else {
        activeColor_ = played.color;
    }

    UnoTurnEvent ev{};
    ev.valid = true;
    ev.actingPlayer = playerIndex;
    ev.action = drewBeforePlay ? UnoTurnAction::DrawAndPlay : UnoTurnAction::PlayCard;
    ev.card = played;
    ev.chosenWildColor = activeColor_;
    ev.activeColorAfter = activeColor_;

    if (hand.empty()) {
        winner_ = playerIndex;
        statusMessage_ = playerLabel(playerIndex) + loftText(" jogou ") + colorName(activeColor_) + " " +
                         played.label() + loftText(" e venceu a partida!");
        ev.gameOver = true;
        ev.winner = playerIndex;
        ev.nextPlayer = -1;
        lastEvent_ = ev;
        if (outEvent) {
            *outEvent = ev;
        }
        return true;
    }

    switch (played.type) {
        case CardType::Reverse:
            direction_ *= -1;
            ev.reversed = true;
            if (numPlayers_ == 2) {
                const int skipped = wrappedPlayerIndex(currentPlayer_ + direction_, numPlayers_);
                ev.skipped = true;
                ev.affectedPlayer = skipped;
                statusMessage_ = playerLabel(playerIndex) + loftText(" jogou ") + colorName(activeColor_) +
                                 loftText(" Inverter (equivale a Pular).");
                advanceTurn(2);
            } else {
                statusMessage_ = playerLabel(playerIndex) + loftText(" jogou ") + colorName(activeColor_) +
                                 loftText(" Inverter.");
                advanceTurn(1);
            }
            break;

        case CardType::Skip: {
            const int skipped = wrappedPlayerIndex(currentPlayer_ + direction_, numPlayers_);
            ev.skipped = true;
            ev.affectedPlayer = skipped;
            statusMessage_ = playerLabel(playerIndex) + loftText(" jogou ") + colorName(activeColor_) +
                             loftText(" Pular (") + playerLabel(skipped) + loftText(" pulado).");
            advanceTurn(2);
            break;
        }

        case CardType::DrawTwo:
        case CardType::WildDrawFour: {
            const int victim = wrappedPlayerIndex(currentPlayer_ + direction_, numPlayers_);
            const int drawCount = (played.type == CardType::DrawTwo) ? 2 : 4;
            int drawnCount = 0;
            for (int i = 0; i < drawCount; ++i) {
                if (deck_.empty() && discardPile_.size() <= 1) {
                    break;
                }
                hands_[static_cast<std::size_t>(victim)].push_back(drawFromDeck());
                ++drawnCount;
            }
            ev.skipped = true;
            ev.affectedPlayer = victim;
            ev.drawPenaltyCount = drawnCount;
            statusMessage_ = playerLabel(playerIndex) + loftText(" jogou ") +
                             (wild ? (std::string(loftText("Coringa ")) + played.label() + " -> " + colorName(activeColor_))
                                   : (std::string(colorName(activeColor_)) + " " + played.label())) +
                             " (" + playerLabel(victim) + " +" + std::to_string(drawnCount) + ").";
            advanceTurn(2);
            break;
        }

        case CardType::Number0_9:
        case CardType::WildChoice:
            statusMessage_ = playerLabel(playerIndex) + loftText(" jogou ") +
                             (wild ? (std::string(loftText("Coringa -> ")) + colorName(activeColor_))
                                   : (std::string(colorName(activeColor_)) + " " + played.label())) +
                             ".";
            advanceTurn(1);
            break;
    }

    ev.nextPlayer = currentPlayer_;
    lastEvent_ = ev;
    if (outEvent) {
        *outEvent = ev;
    }
    return true;
}

void UnoEngine::drawCard(int playerIndex) {
    drawCard(playerIndex, nullptr);
}

void UnoEngine::drawCard(int playerIndex, UnoTurnEvent* outEvent) {
    if (projected_ || isGameOver() || playerIndex < 0 || playerIndex >= static_cast<int>(hands_.size()) ||
        hasPendingDrawnCard(playerIndex)) {
        if (outEvent) {
            *outEvent = UnoTurnEvent{};
        }
        return;
    }

    UnoTurnEvent ev{};
    ev.valid = true;
    ev.actingPlayer = playerIndex;
    ev.activeColorAfter = activeColor_;

    if (!deck_.empty() || discardPile_.size() > 1) {
        const Card drawn = drawFromDeck();
        auto& hand = hands_[static_cast<std::size_t>(playerIndex)];
        hand.push_back(drawn);
        const int drawnIdx = static_cast<int>(hand.size()) - 1;
        ev.card = drawn;
        if (playerIndex == currentPlayer_ && cardMatchesTop(drawn)) {
            pendingDrawnSeat_ = playerIndex;
            pendingDrawnIndex_ = drawnIdx;
            ev.action = UnoTurnAction::DrawKeepTurn;
            ev.nextPlayer = currentPlayer_;
            statusMessage_ = playerLabel(playerIndex) + loftText(" comprou 1 carta jogável.");
            lastEvent_ = ev;
            if (outEvent) {
                *outEvent = ev;
            }
            return;
        }
        ev.action = UnoTurnAction::DrawAndPass;
        statusMessage_ = playerLabel(playerIndex) + loftText(" comprou uma carta.");
    } else {
        ev.action = UnoTurnAction::PassNoCards;
        statusMessage_ = loftText("Não há cartas no monte.");
    }

    if (playerIndex == currentPlayer_) {
        advanceTurn(1);
    }
    ev.nextPlayer = currentPlayer_;
    lastEvent_ = ev;
    if (outEvent) {
        *outEvent = ev;
    }
}

bool UnoEngine::passAfterDraw(int playerIndex, UnoTurnEvent* outEvent) {
    if (projected_ || isGameOver() || !hasPendingDrawnCard(playerIndex)) {
        if (outEvent) {
            *outEvent = UnoTurnEvent{};
        }
        return false;
    }

    pendingDrawnSeat_ = -1;
    pendingDrawnIndex_ = -1;
    advanceTurn(1);

    UnoTurnEvent ev{};
    ev.valid = true;
    ev.actingPlayer = playerIndex;
    ev.action = UnoTurnAction::PassAfterDraw;
    ev.activeColorAfter = activeColor_;
    ev.nextPlayer = currentPlayer_;
    statusMessage_ = playerLabel(playerIndex) + loftText(" passou a vez.");
    lastEvent_ = ev;
    if (outEvent) {
        *outEvent = ev;
    }
    return true;
}

const std::vector<Card>& UnoEngine::getHand(int playerIndex) const {
    static const std::vector<Card> kEmptyHand;
    if (playerIndex < 0 || playerIndex >= static_cast<int>(hands_.size())) {
        return kEmptyHand;
    }
    return hands_[static_cast<std::size_t>(playerIndex)];
}

bool UnoEngine::stepBotTurn() {
    UnoTurnEvent ev{};
    return stepBotTurn(ev);
}

bool UnoEngine::stepBotTurn(UnoTurnEvent& outEvent) {
    outEvent = UnoTurnEvent{};
    if (currentPlayer_ == 0) return false;
    return stepRoomBot(outEvent);
}

bool UnoEngine::stepRoomBot(UnoTurnEvent& outEvent) {
    outEvent = UnoTurnEvent{};
    if (projected_ || isGameOver() || currentPlayer_ < 0 || currentPlayer_ >= numPlayers_) {
        return false;
    }

    const int bot = currentPlayer_;
    const auto& hand = hands_[static_cast<std::size_t>(bot)];

    int firstColorIdx = -1;
    int firstWildIdx = -1;
    for (int i = 0; i < static_cast<int>(hand.size()); ++i) {
        if (!canPlayCard(bot, i)) {
            continue;
        }
        if (!isWildCard(hand[static_cast<std::size_t>(i)])) {
            firstColorIdx = i;
            break;
        }
        if (firstWildIdx < 0) {
            firstWildIdx = i;
        }
    }

    const int chosenIdx = (firstColorIdx >= 0) ? firstColorIdx : firstWildIdx;
    if (chosenIdx >= 0) {
        const CardColor wildColor = pickBestBotWildColor(bot);
        return playCardInternal(bot, chosenIdx, wildColor, false, &outEvent);
    }
    if (hasPendingDrawnCard(bot)) {
        return passAfterDraw(bot, &outEvent);
    }

    outEvent.valid = true;
    outEvent.actingPlayer = bot;
    outEvent.activeColorAfter = activeColor_;

    if (!deck_.empty() || discardPile_.size() > 1) {
        const Card drawn = drawFromDeck();
        hands_[static_cast<std::size_t>(bot)].push_back(drawn);
        const int drawnIdx = static_cast<int>(hands_[static_cast<std::size_t>(bot)].size()) - 1;
        if (canPlayCard(bot, drawnIdx)) {
            const CardColor wildColor = pickBestBotWildColor(bot);
            return playCardInternal(bot, drawnIdx, wildColor, true, &outEvent);
        }
        outEvent.action = UnoTurnAction::DrawAndPass;
        outEvent.card = drawn;
        statusMessage_ = playerLabel(bot) + loftText(" comprou 1 carta e passou");
    } else {
        outEvent.action = UnoTurnAction::PassNoCards;
        statusMessage_ = playerLabel(bot) + loftText(" passou (monte vazio)");
    }

    advanceTurn(1);
    outEvent.nextPlayer = currentPlayer_;
    lastEvent_ = outEvent;
    return true;
}

void UnoEngine::updateBots() {
    constexpr int kMaxBotSteps = 4096;
    int steps = 0;
    while (!isGameOver() && currentPlayer_ > 0 && steps < kMaxBotSteps) {
        if (!stepBotTurn()) {
            break;
        }
        ++steps;
    }
}

void UnoEngine::buildAndShuffleDeck() {
    deck_.clear();
    deck_.reserve(108);

    for (CardColor c : kRegularColors) {
        deck_.push_back(Card{c, CardType::Number0_9, 0});
        for (int copy = 0; copy < 2; ++copy) {
            for (int v = 1; v <= 9; ++v) {
                deck_.push_back(Card{c, CardType::Number0_9, v});
            }
            deck_.push_back(Card{c, CardType::Skip, 0});
            deck_.push_back(Card{c, CardType::Reverse, 0});
            deck_.push_back(Card{c, CardType::DrawTwo, 0});
        }
    }

    for (int i = 0; i < 4; ++i) {
        deck_.push_back(Card{CardColor::Wild, CardType::WildChoice, 0});
        deck_.push_back(Card{CardColor::Wild, CardType::WildDrawFour, 0});
    }

    shuffleCards(deck_, rngState_);
}

Card UnoEngine::drawFromDeck() {
    if (deck_.empty() && discardPile_.size() > 1) {
        const Card preservedTop = discardPile_.back();
        deck_.insert(deck_.end(), discardPile_.begin(), discardPile_.end() - 1);
        discardPile_.clear();
        discardPile_.push_back(preservedTop);
        topCard_ = preservedTop;
        shuffleCards(deck_, rngState_);
    }

    if (deck_.empty()) {
        return Card{};
    }

    const Card drawn = deck_.back();
    deck_.pop_back();
    return drawn;
}

void UnoEngine::advanceTurn(int steps) {
    currentPlayer_ = wrappedPlayerIndex(currentPlayer_ + direction_ * steps, numPlayers_);
}

CardColor UnoEngine::pickBestBotWildColor(int playerIndex) const {
    if (playerIndex < 0 || playerIndex >= static_cast<int>(hands_.size())) {
        return CardColor::Red;
    }

    std::array<int, 4> counts{0, 0, 0, 0};
    for (const Card& c : hands_[static_cast<std::size_t>(playerIndex)]) {
        switch (c.color) {
            case CardColor::Red:    ++counts[0]; break;
            case CardColor::Blue:   ++counts[1]; break;
            case CardColor::Green:  ++counts[2]; break;
            case CardColor::Yellow: ++counts[3]; break;
            case CardColor::Wild:   break;
        }
    }

    std::size_t bestIdx = 0;
    for (std::size_t i = 1; i < counts.size(); ++i) {
        if (counts[i] > counts[bestIdx]) {
            bestIdx = i;
        }
    }
    return kRegularColors[bestIdx];
}

} // namespace xc::loft::cards
