// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "loft/minigames/cards/uno_engine.h"
#include "util/json.h"

namespace xc::loft::cards {

// Absolute seats are identical on both clients. Only the host has a playable
// engine. A spectator receives counts, the public discard and no private hand.
struct UnoRoom {
    static int pack(Card c) { return int(c.color) * 100 + int(c.type) * 10 + c.value; }

    static bool unpack(const json::Value& raw, Card& card) {
        const auto n = raw.asInt(-1);
        if (n < 0 || n > 450 || n != raw.asNumber() || n / 10 % 10 > 5) return false;
        card = {CardColor(n / 100), CardType(n / 10 % 10), int(n % 10)};
        return (card.color == CardColor::Wild) == (card.type >= CardType::WildChoice) &&
               (card.type == CardType::Number0_9 || card.value == 0);
    }

    static json::Value project(const UnoEngine& game, int64_t revision, int viewer) {
        if (game.projected_ || game.numPlayers() != 4) return {};
        if (viewer < 0 || viewer >= 4) viewer = -1;
        auto v = json::Value::object(), hand = json::Value::array();
        auto counts = json::Value::array(), names = json::Value::array();
        for (int seat = 0; seat < 4; ++seat) {
            counts.push(int(game.getHand(seat).size()));
            names.push(game.playerLabel(seat));
        }
        if (viewer >= 0) {
            for (const auto& card : game.getHand(viewer)) hand.push(pack(card));
        }
        v.set("viewer", viewer);
        v.set("counts", std::move(counts));
        v.set("names", std::move(names));
        v.set("hand", std::move(hand));
        v.set("top", pack(game.topCard()));
        v.set("color", int(game.activeColor()));
        v.set("turn", game.currentPlayer());
        v.set("winner", game.winner());
        v.set("dir", game.direction());
        v.set("rev", revision);
        if (game.hasPendingDrawnCard(game.currentPlayer())) {
            v.set("pendingDraw", game.pendingDrawnIndex());
        }
        const auto& e = game.lastEvent();
        if (e.valid) {
            // e.card may be a private draw. A played card already appears in top.
            v.set("actor", e.actingPlayer);
            v.set("action", int(e.action));
            v.set("affected", e.affectedPlayer);
            v.set("penalty", e.drawPenaltyCount);
            v.set("skip", e.skipped);
            v.set("reverse", e.reversed);
        }
        return v;
    }

    static bool receive(UnoEngine& game, const json::Value& v) {
        const auto viewer = v["viewer"].asInt(-2), turn = v["turn"].asInt(-1);
        const auto color = v["color"].asInt(-1), winner = v["winner"].asInt(-2);
        const auto dir = v["dir"].asInt();
        const auto& hand = v["hand"].items();
        const auto& counts = v["counts"].items();
        const auto& names = v["names"].items();
        Card top;
        if (!v["hand"].isArray() || counts.size() != 4 || names.size() != 4 ||
            viewer < -1 || viewer >= 4 || v["rev"].asInt(-1) < 0 ||
            turn < 0 || turn >= 4 || winner < -1 || winner >= 4 || color < 0 || color > 3 ||
            (dir != -1 && dir != 1) || !unpack(v["top"], top) ||
            (top.color != CardColor::Wild && int(top.color) != color)) return false;
        std::vector<std::vector<Card>> hands(4);
        int64_t remaining = 107; // 108 cards minus the visible discard
        for (int seat = 0; seat < 4; ++seat) {
            const auto n = counts[seat].asInt(-1);
            if (n < 0 || n > remaining || (seat == winner) != (n == 0) ||
                !names[seat].isString() || names[seat].asString().size() > 128) return false;
            remaining -= n;
            hands[seat].resize(size_t(n)); // hidden cards are backs, never faces
        }
        if (hand.size() != (viewer < 0 ? 0 : hands[viewer].size())) return false;
        for (size_t i = 0; i < hand.size(); ++i)
            if (!unpack(hand[i], hands[viewer][i])) return false;

        const auto pendingDraw = v.has("pendingDraw") ? v["pendingDraw"].asInt(-2) : int64_t(-1);
        if (pendingDraw < -1 || (pendingDraw >= 0 && (winner >= 0 || pendingDraw >= int64_t(hands[turn].size()))))
            return false;

        UnoTurnEvent e;
        if (v.has("actor")) {
            const auto actor = v["actor"].asInt(-1), action = v["action"].asInt();
            const auto victim = v["affected"].asInt(-2), draw = v["penalty"].asInt(-1);
            if (actor < 0 || actor >= 4 || action < 1 || action > 6 ||
                victim < -1 || victim >= 4 || draw < 0 || draw > 4 ||
                !v["skip"].isBool() || !v["reverse"].isBool()) return false;
            e.valid = true;
            e.actingPlayer = int(actor);
            e.action = UnoTurnAction(action);
            if (e.action == UnoTurnAction::PlayCard || e.action == UnoTurnAction::DrawAndPlay)
                e.card = top;
            else if ((e.action == UnoTurnAction::DrawAndPass || e.action == UnoTurnAction::DrawKeepTurn) &&
                     actor == viewer && !hands[actor].empty())
                e.card = hands[actor].back();
            e.activeColorAfter = CardColor(color);
            if (e.action == UnoTurnAction::PlayCard || e.action == UnoTurnAction::DrawAndPlay)
                e.chosenWildColor = e.activeColorAfter;
            e.winner = int(winner);
            e.gameOver = winner >= 0;
            e.nextPlayer = e.gameOver ? -1 : int(turn);
            e.affectedPlayer = int(victim);
            e.drawPenaltyCount = int(draw);
            e.skipped = v["skip"].asBool();
            e.reversed = v["reverse"].asBool();
        }

        game.numPlayers_ = 4;
        game.roomGame_ = game.projected_ = true;
        game.viewer_ = int(viewer);
        game.hands_ = std::move(hands);
        for (int seat = 0; seat < 4; ++seat) game.setSeatName(seat, names[seat].asString());
        game.deck_.clear();
        game.discardPile_.clear();
        game.statusMessage_.clear();
        game.topCard_ = top;
        game.activeColor_ = CardColor(color);
        game.direction_ = int(dir);
        game.currentPlayer_ = int(turn);
        game.winner_ = int(winner);
        game.pendingDrawnSeat_ = (pendingDraw >= 0 && winner < 0) ? int(turn) : -1;
        game.pendingDrawnIndex_ = (pendingDraw >= 0 && winner < 0) ? int(pendingDraw) : -1;
        game.lastEvent_ = e;
        return true;
    }
};
} // namespace xc::loft::cards
