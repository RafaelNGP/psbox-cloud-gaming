// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#pragma once

#include "loft/minigames/cards/poker_engine.h"
#include "platform/platform.h"
#include "util/json.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

namespace xc::loft::cards {

// One host-owned casual tournament. Roles identify room connections, seats
// identify positions at this table. A reservation outlives active control.
class PokerTable {
public:
    PokerTable() {
        seats_.fill(kAway);
        owners_.fill(kFree);
        uint32_t seed = uint32_t(platform::nowUs());
        platform::randomBytes(&seed, sizeof(seed));
        game_.reseed(seed);
        game_.startCasualMatch();
    }

    int64_t revision = 1;
    bool closed() const { return closed_; }
    int hand() const { return game_.handNumber(); }
    bool over() const { return game_.isMatchOver(); }
    int seat(int role) const { return validRole(role) ? seats_[role] : kAway; }
    int owner(int index) const { return validSeat(index) ? owners_[index] : kFree; }
    bool reserved(int index, int role) const {
        return owner(index) != kFree && owner(index) != role;
    }
    bool eliminated(int index) const { return validSeat(index) && game_.seat(index).eliminated; }
    std::string label(int index) const { return game_.seat(index).displayName; }

    bool join(int role, int index, const std::string& name, const AvatarConfig& avatar) {
        if (closed_ || over() || !validRole(role) || (index != kWatcher && !validSeat(index)))
            return false;
        if (seats_[role] == index) return true;
        if (seats_[role] >= 0) return false;
        if (index == kWatcher) {
            if (!started_) return false;
        } else {
            if (eliminated(index) || reserved(index, role)) return false;
            for (int i = 0; i < 4; ++i)
                if (i != index && owners_[i] == role) return false;
            if (!game_.setController(index, PokerSeatType::Human, name, &avatar)) return false;
            owners_[index] = role;
            started_ = true;
        }
        names_[role] = name;
        seats_[role] = index;
        ready_[role] = false;
        ++revision;
        return true;
    }

    void leave(int role) {
        const int index = seat(role);
        if (index == kAway) return;
        if (index >= 0 && !over()) game_.setController(index, PokerSeatType::Bot);
        seats_[role] = kAway;
        ready_[role] = false;
        ++revision;
        for (int pos : seats_) if (pos != kAway) return;
        if (!over()) game_.finishCasualMatch();
        closed_ = true;
    }

    void disconnect(int role) {
        if (!validRole(role)) return;
        leave(role);
        // A recycled transport slot must never inherit the previous hand.
        for (int& id : owners_) {
            if (id == role) {
                id = kDisconnected;
                ++revision;
            }
        }
    }

    bool act(int role, PokerAction action) {
        const int index = seat(role);
        if (closed_ || index < 0 || owner(index) != role) return false;
        if (action.type == PokerActionType::NextHand) {
            if (!game_.isHandOver() || ready_[role]) return false;
            ready_[role] = true;
            ++revision;
            if (allReady()) advance();
            return true;
        }
        if (game_.isHandOver() || !game_.submitAction(index, action)) return false;
        changed();
        return true;
    }

    void tick(float dt) {
        if (!started_ || closed_) return;
        if (game_.isHandOver()) {
            if (allReady()) { advance(); return; }
            if (over() || !(dt > 0)) return;
            const int before = seconds();
            remaining_ -= dt;
            if (remaining_ <= 0) advance();
            else if (seconds() != before) ++revision;
            return;
        }
        if (!game_.isWaitingForBot() || !(dt > 0)) return;
        botDelay_ += dt;
        if (botDelay_ >= 0.55f && game_.stepBotTurn()) changed();
    }

    json::Value view(int role) const {
        auto out = json::Value::object();
        if (seat(role) == kAway || closed_) return out;
        auto game = game_.casualView(seat(role));
        if (over()) {
            // Players eliminated together share their finishing position.
            auto ranks = json::Value::array();
            for (int i=0; i<4; ++i) {
                int rank = 1;
                if (eliminatedOn_[i]) {
                    for (int hand : eliminatedOn_)
                        if (!hand || hand > eliminatedOn_[i]) ++rank;
                }
                ranks.push(rank);
            }
            game.set("ranks", std::move(ranks));
        }
        out.set("game", std::move(game));
        out.set("seconds", seconds());
        out.set("ready", ready_[role]);
        auto absent = json::Value::array();
        for (int i = 0; i < 4; ++i)
            absent.push(owners_[i] != kFree && seat(owners_[i]) != i && !eliminated(i));
        out.set("absent", std::move(absent));
        std::string spectators;
        for (int id = 0; id < kRoles; ++id) {
            if (seats_[id] != kWatcher) continue;
            if (!spectators.empty()) spectators += ", ";
            spectators += names_[id];
        }
        out.set("spectators", std::move(spectators));
        return out;
    }

private:
    static constexpr int kRoles = 10;
    static constexpr int kWatcher = -1, kAway = -2;
    static constexpr int kFree = -1, kDisconnected = -2;
    static bool validRole(int id) { return id >= 0 && id < kRoles; }
    static bool validSeat(int index) { return index >= 0 && index < 4; }
    int seconds() const { return int(std::ceil(remaining_)); }

    bool allReady() const {
        bool any = false;
        for (int role = 0; role < kRoles; ++role) {
            if (seats_[role] < 0) continue;
            if (!ready_[role]) return false;
            any = true;
        }
        return any;
    }

    void advance() {
        if (over()) {
            const auto previous = game_.seats();
            game_.startCasualMatch();
            owners_.fill(kFree);
            eliminatedOn_.fill(0);
            for (int role = 0; role < kRoles; ++role) {
                const int index = seats_[role];
                if (index < 0) continue;
                owners_[index] = role;
                game_.setController(index, PokerSeatType::Human, names_[role],
                                    &previous[index].avatarConfig);
            }
        } else {
            game_.startNextHand();
        }
        changed();
    }

    void changed() {
        ++revision;
        botDelay_ = 0;
        ready_.fill(false);
        remaining_ = game_.isHandOver() && !over() ? 8.0f : 0.0f;
        if (!game_.isHandOver()) return;
        for (int i = 0; i < 4; ++i) {
            if (eliminated(i) && !eliminatedOn_[i]) eliminatedOn_[i] = game_.handNumber();
            const int role = owners_[i];
            if (!validRole(role) || seats_[role] == kAway || !eliminated(i)) continue;
            // Busted players can watch the rest and opt into the rematch.
            seats_[role] = over() ? i : kWatcher;
        }
    }

    PokerEngine game_;
    std::array<int,4> eliminatedOn_{};
    std::array<int, 4> owners_;
    std::array<int, kRoles> seats_;
    std::array<bool, kRoles> ready_{};
    std::array<std::string, kRoles> names_;
    bool started_ = false;
    bool closed_ = false;
    float remaining_ = 0;
    float botDelay_ = 0;
};

} // namespace xc::loft::cards
