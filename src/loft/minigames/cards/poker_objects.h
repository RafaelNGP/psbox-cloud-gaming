// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "loft/minigames/cards/poker_table.h"
#include "loft/minigames/cards/poker_ui.h"
#include <map>

namespace xc::loft {
class LoftScreen;
struct PlacedItem;
namespace cards {
// One authoritative table per furniture UID. Clients only keep public
// occupancy and the private projection of the table they have opened.
class PokerObjects {
public:
    PokerUi& ui() { return focused() ? tableUi : consoleUi; }
    const PokerUi& ui() const { return focused() ? tableUi : consoleUi; }
    void resetRoom();
    void enter(LoftScreen&);
    void updateView(LoftScreen&,float);
    void settle(LoftScreen&);
    void open(LoftScreen&,const PlacedItem&);
    void watch(LoftScreen&,const std::string&);
    void leave(LoftScreen&);
    void tick(LoftScreen&,float);
    void disconnect(int);
    bool active(const std::string&) const;
    std::string prompt(const LoftScreen&, bool& informational) const;
    std::string reservation(const std::string&,int,int) const;
    json::Value message(int) const;
    void receive(LoftScreen&,const json::Value&,int,int64_t);
    bool focused() const { return !focus.empty(); }
    const char* activity() const { return playing ? "poker" : ""; }
private:
    // A paused mini-console match must survive opening a placed table.
    PokerUi consoleUi, tableUi;
    std::string pokerMatch_;
    bool pokerEngaged_ = false, pokerSettled_ = false;
    float pokerMatchElapsedSec_ = 0;
    struct Occupancy {
        std::array<bool,4> eliminated{};
        std::array<int,4> owner{};
        std::array<std::string,4> names{};
    };
    std::map<std::string,PokerTable> tables;
    std::map<std::string,Occupancy> remote;
    std::array<int64_t,10> ack{};
    int64_t sent=0, received=0, revision=-1;
    std::string focus;
    bool playing=false;
    json::Value pending;
    void request(const std::string&,const char*,int,int=0);
    bool join(LoftScreen&,const std::string&,int,int);
    void display(LoftScreen&,const std::string&,int64_t,const json::Value&);
};
}
}
