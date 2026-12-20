// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "loft/minigames/cards/poker_engine.h"
#include "util/json.h"

namespace xc::loft {
// The host owns both engines. A peer sees only its own hand, public board and
// legal choices. Commands name a revision so retransmission cannot play twice.
struct RoomTable {
    struct Choice {
        std::string text;
        cards::PokerAction poker{};
    };
    cards::PokerEngine poker;
    int64_t revision = 0;

    void start(uint32_t seed) {
        ++revision;
        cards::PokerTableConfig config;
        config.targetWinGold = 0;
        config.localHumanSeatIndex = -1;
        config.stopOnHumanBust = false;
        for (int i = 0; i < 2; ++i) {
            cards::PokerSeatConfig seat;
            seat.seatId = i;
            seat.type = cards::PokerSeatType::Human;
            seat.displayName = i ? "Visitante" : "Anfitrião";
            config.seats.push_back(seat);
        }
        poker.reseed(seed);
        poker.startCustomMatch(config);
    }
    bool over() const { return poker.isMatchOver(); }
    int turn() const { return poker.isHandOver() ? 0 : poker.currentSeat(); }
    std::vector<Choice> choices(int seat) const {
        std::vector<Choice> out;
        if (over() || turn() != seat) return out;
        {
            using A = cards::PokerActionType;
            auto add = [&](std::string label, A type, int value = 0) {
                out.push_back({std::move(label), {type, value}});
            };
            if (poker.isHandOver()) add("Próxima mão", A::NextHand);
            else {
                auto a = poker.legalActions(seat);
                if (a.canCheck) add("Passar", A::Check);
                if (a.canCall) add("Pagar " + std::to_string(a.callAmount), A::Call);
                if (a.canBet || a.canRaise) {
                    const int n = a.minBetOrRaiseTo;
                    add("Apostar até " + std::to_string(n), a.canBet ? A::Bet : A::Raise, n);
                }
                if (a.canAllIn) add("All-in", A::AllIn);
                if (a.canFold) add("Desistir da mão", A::Fold);
            }
        }
        return out;
    }
    bool act(int seat, int64_t expected, int64_t index) {
        if (expected != revision || index < 0) return false;
        auto moves = choices(seat);
        if (size_t(index) >= moves.size()) return false;
        const auto& move = moves[index];
        if (poker.isHandOver()) { if (!poker.startNextHand()) return false; }
        else if (!poker.submitAction(seat, move.poker)) return false;
        ++revision;
        return true;
    }
    json::Value view(int seat) const {
        auto v = json::Value::object(), actions = json::Value::array(), cardsInHand = json::Value::array();
        std::string board, tally;
        {
            board = "Pote " + std::to_string(poker.potTotal()) + "     ";
            for (auto c : poker.communityCards()) board += c.shortCode() + "   ";
            for (auto c : poker.seat(seat).hand) cardsInHand.push(c.shortCode());
            tally = "Fichas   " + std::to_string(poker.seat(seat).chips) + "   ·   Rival   " +
                    std::to_string(poker.seat(1-seat).chips);
            if (poker.isHandOver()) tally += "   ·   Saldo da mão   " + std::to_string(poker.seat(seat).lastHandNetDelta);
        }
        for (const auto& move : choices(seat)) actions.push(move.text);
        const int winner = poker.matchWinnerSeat();
        v.set("status", std::string(over() ? (winner == seat ? "Vitória!" : "Fim de jogo") :
              turn() == seat ? "Sua vez" : "Vez do rival"));
        v.set("board", board); v.set("tally", tally); v.set("hand", std::move(cardsInHand));
        v.set("actions", std::move(actions)); v.set("rev", revision);
        return v;
    }
};
} // namespace xc::loft
