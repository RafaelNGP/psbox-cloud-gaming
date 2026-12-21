// SPDX-License-Identifier: GPL-3.0-or-later
// Loft adapter for the original Poker engine and UI. Included in namespace xc::loft.
bool cards::PokerObjects::active(const std::string& key) const {
    auto it=tables.find(key);
    return remote.count(key) || (it!=tables.end() && !it->second.over() && !it->second.closed());
}

std::string cards::PokerObjects::reservation(const std::string& key,int seat,int role) const {
    if (seat<0 || seat>=4) return {};
    if (auto it=tables.find(key); it!=tables.end() && !it->second.over()) {
        if (it->second.eliminated(seat)) return loftText("Eliminado");
        if (it->second.reserved(seat,role)) return loftFormatText("Reservado por %1", it->second.label(seat));
    }
    if (auto it=remote.find(key); it!=remote.end()) {
        if (it->second.eliminated[seat]) return loftText("Eliminado");
        int owner=it->second.owner[seat];
        if (owner!=-1 && owner!=role) return loftFormatText("Reservado por %1", it->second.names[seat]);
    }
    return {};
}

std::string cards::PokerObjects::prompt(const LoftScreen& s, bool& informational) const {
    if (s.mode()!=LoftScreen::Mode::Explore || (remote.empty() && tables.empty())) return {};
    const auto& av=s.visualLoftAvatar();
    const auto& room=s.visualLoftMap();
    const auto* item=av.isSitting()?room.findPlacedByUid(av.sittingOnUid()):av.checkInteraction(room,true);
    if (!item) return {};
    if (active(roomObjectKey(*item))) return loftText("Assistir");
    auto* game=room.gameItemAtSeat(*item);
    if (!game || !active(roomObjectKey(*game))) return {};
    auto key=roomObjectKey(*game);
    auto text=reservation(key,tableChair(room,item,key),s.localRoomRole());
    informational = !text.empty();
    if (!text.empty() || !av.isSitting()) return text;
    const int role = s.localRoomRole();
    for (int i=0;i<4;++i) {
        if (i==s.tablePosition(role,key)) continue;
        if (auto it=tables.find(key); it!=tables.end() && it->second.owner(i)==role)
            { informational = true; return loftText("Volte ao seu lugar"); }
        if (auto it=remote.find(key); it!=remote.end() && it->second.owner[i]==role)
            { informational = true; return loftText("Volte ao seu lugar"); }
    }
    return loftText("Jogar");
}

void cards::PokerObjects::request(const std::string& key,const char* op,int value,int amount) {
    pending=json::Value::object();
    pending.set("seq",++sent);
    pending.set("key",key);
    pending.set("op",op);
    pending.set("value",value);
    pending.set("amount",amount);
    pending.set("rev",revision);
}

void cards::PokerObjects::open(LoftScreen& s,const PlacedItem& item) {
    auto key=roomObjectKey(item);
    int role=s.localRoomRole(), seat=s.tablePosition(role,key);
    if (seat<0 && !active(key)) {
        s.showToast(loftText("Sente-se para jogar."));
        return;
    }
    if (seat<0) { watch(s,key); return; }
    if (role) request(key,"join",seat);
    else if (!join(s,key,0,seat)) s.showToast(loftText("Lugar indisponível. Volte ao seu lugar."));
}

void cards::PokerObjects::watch(LoftScreen& s,const std::string& key) {
    if (!active(key)) return;
    if (s.localRoomRole()) request(key,"join",-1);
    else join(s,key,0,-1);
}

bool cards::PokerObjects::join(LoftScreen& s,const std::string& key,int role,int seat) {
    if (seat<0 && !active(key)) return false;
    const auto* peer=role?s.roomPeer(role):nullptr;
    if (role && !peer) return false;
    auto name=role?peer->name:s.map_.wallet().gamertag;
    if (auto old=tables.find(key); old!=tables.end() && old->second.closed()) tables.erase(old);
    auto [it,created]=tables.try_emplace(key);
    auto& t=it->second;
    if (!t.join(role,seat,name.empty()?loftText(role ? "Visitante" : "Anfitrião"):name,role?peer->config:s.map_.avatarConfig())) {
        if (created) tables.erase(it);
        return false;
    }
    for (auto& [id,other]:tables)
        if (id!=key && other.seat(role)!=-2) other.leave(role);
    if (!role) display(s,key,t.revision,t.view(0));
    return true;
}

void cards::PokerObjects::display(LoftScreen& s,const std::string& key,int64_t rev,const json::Value& v) {
    if (focus==key && revision==rev) return;
    auto& ui=tableUi;
    for (int i=0;i<4;++i) ui.absent[i]=v["absent"][i].asBool();
    if (!ui.setCasualView(v["game"],[this,&s](PokerAction a){
        if (focus.empty()) return;
        if (s.localRoomRole()) {
            if (!pending.isObject()) {
                request(focus,"move",int(a.type),a.amount);
                pending.set("hand",tableUi.engine().handNumber());
            }
        } else if (auto it=tables.find(focus);it!=tables.end() && it->second.revision==revision)
            it->second.act(0,a);
    })) return;
    revision=rev;
    focus=key;
    ui.ready=v["ready"].asBool();
    ui.nextHandSeconds=int(v["seconds"].asInt());
    ui.spectators=v["spectators"].str();
    playing=ui.engine().tableConfig().localHumanSeatIndex>=0 && !ui.engine().isMatchOver();
    if (s.mode()!=LoftScreen::Mode::PokerGame) s.setMode(LoftScreen::Mode::PokerGame);
    s.secondaryDirty_=true;
}

void cards::PokerObjects::leave(LoftScreen& s) {
    if (!focused()) return;
    tableUi.releaseCaches();
    if (s.localRoomRole()) request(focus,"leave",0);
    else if (auto it=tables.find(focus); it!=tables.end()) it->second.leave(0);
    focus.clear();
    playing=false;
    revision=-1;
    tableUi.clearCasualView();
}

void cards::PokerObjects::disconnect(int role) {
    ack[role]=0;
    for (auto& [key,t]:tables) t.disconnect(role);
}

void cards::PokerObjects::tick(LoftScreen& s,float dt) {
    if (s.localRoomRole()) {
        if (pending["op"].str()=="join" && pending["value"].asInt()>=0 &&
            (s.mode()!=LoftScreen::Mode::Explore ||
             s.tablePosition(s.localRoomRole(),pending["key"].str())!=pending["value"].asInt()))
            request(pending["key"].str(),"leave",0);
        return;
    }
    for (auto it=tables.begin();it!=tables.end();) {
        auto& [key,t]=*it;
        const auto& items=s.map_.placedItems();
        const bool removed=std::none_of(items.begin(),items.end(),[&](const auto& item){
            return item.catalogId=="game_poker" && roomObjectKey(item)==key;
        });
        if (!removed) {
            for (int r=0;r<10;++r)
                if (t.seat(r)>=0 && s.tablePosition(r,key)!=t.seat(r)) t.leave(r);
            t.tick(dt);
        }
        if (key==focus) {
            if (removed || t.closed() || t.seat(0)==-2) s.setMode(LoftScreen::Mode::Explore);
            else if (revision!=t.revision) display(s,key,t.revision,t.view(0));
        }
        if (removed || t.closed()) it=tables.erase(it);
        else ++it;
    }
}

json::Value cards::PokerObjects::message(int role) const {
    if (!role) return pending;
    auto msg=json::Value::object(), list=json::Value::array();
    msg.set("ack",ack[role]);
    for (const auto& [key,t]:tables) {
        if (t.closed()) continue;
        if (!t.over()) {
            auto row=json::Value::array();
            row.push(key);
            for (int i=0;i<4;++i) {
                row.push(t.owner(i));
                row.push(t.owner(i)==-1?std::string{}:t.label(i));
                row.push(t.eliminated(i));
            }
            list.push(std::move(row));
        }
        if (t.seat(role)!=-2) {
            msg.set("key",key);
            msg.set("rev",t.revision);
            msg.set("state",t.view(role));
        }
    }
    msg.set("tables",std::move(list));
    return msg;
}

void cards::PokerObjects::receive(LoftScreen& s,const json::Value& msg,int role,int64_t packet) {
    if (!msg.isObject()) return;
    const auto key=msg["key"].str();
    if (key.size()>256) return;
    if (role) {
        auto seq=msg["seq"].asInt();
        if (seq<=ack[role] || !s.roomPeer(role)) return;
        auto op=msg["op"].str();
        auto value=msg["value"].asInt(-2);
        if (op=="join" && value>=-1 && value<4) {
            if (value>=0 && s.tablePosition(role,key)!=value) return;
            const auto& items=s.map_.placedItems();
            if (std::any_of(items.begin(),items.end(),[&](const auto& item){
                return item.catalogId=="game_poker" && roomObjectKey(item)==key;
            })) join(s,key,role,int(value));
        } else if (auto it=tables.find(key);it!=tables.end()) {
            auto& t=it->second;
            if (op=="leave") t.leave(role);
            auto amount=msg["amount"].asInt();
            if (op=="move" && t.seat(role)>=0 && t.seat(role)==s.tablePosition(role,key) &&
                (msg["rev"].asInt()==t.revision || (value==int(PokerActionType::NextHand) &&
                 msg["hand"].asInt()==t.hand())) && value>=0 && value<=int(PokerActionType::NextHand) &&
                amount>=0 && amount<=4000) t.act(role,{PokerActionType(value),int(amount)});
        }
        ack[role]=seq;
        return;
    }
    if (packet<=received || !msg["tables"].isArray() || msg["tables"].items().size()>10) return;
    received=packet;
    remote.clear();
    for (const auto& row:msg["tables"].items()) {
        if (row.items().size()!=13 || row[0].str().size()>256) continue;
        auto& info=remote[row[0].str()];
        for (int i=0;i<4;++i) {
            info.owner[i]=int(row[1+i*3].asInt(-1));
            info.names[i]=row[2+i*3].str();
            info.eliminated[i]=row[3+i*3].asBool();
        }
    }
    if (msg["ack"].asInt()<sent) return;
    bool joining=pending["op"].str()=="join";
    pending={};
    if (key.empty()) {
        if (focused()) s.setMode(LoftScreen::Mode::Explore);
        if (joining) s.showToast(loftText("Lugar indisponível. Volte ao seu lugar."));
    } else if (key==focus || (joining && s.mode()==LoftScreen::Mode::Explore)) {
        display(s,key,msg["rev"].asInt(),msg["state"]);
    } else request(key,"leave",0);
}

void cards::PokerObjects::resetRoom() {
    tables.clear();
    remote.clear();
    ack.fill(0);
    pending = {};
    sent = received = 0;
    focus.clear();
    playing = false;
    revision = -1;
    tableUi.clearCasualView();
}

void cards::PokerObjects::enter(LoftScreen& s) {
    ui().setCompact43(s.compact43_);
    ui().setDualScreen(s.dualScreen_);
    ui().setOnlineRewards(!focused() && s.onlineAccount_);
    if (!focused()) {
        ui().onFirstHumanAction = [this,&s]() {
            if (!pokerEngaged_ && !pokerMatch_.empty()) {
                pokerEngaged_ = true;
                s.engageMatchAsync("poker", pokerMatch_);
            }
        };
        ui().beginVerifiedMatch = [this,&s]() -> uint32_t {
            pokerMatch_.clear();
            pokerEngaged_ = false;
            pokerSettled_ = false;
            pokerMatchElapsedSec_ = 0.0f;
            if (!s.onlineAccount_) return 0;
            uint32_t seed = 0;
            if (s.onlineWriter && s.lastSnapshot_["minigameRewards"].asBool(s.lastSnapshot_["pokerPilot"].asBool())) {
                auto start = json::Value::object();
                start.set("start", true);
                start.set("deferred", true);
                auto request = json::Value::object();
                request.set("poker", std::move(start));
                auto reply = s.onlineWriter(std::move(request));
                if (!reply["pokerMatch"].str().empty()) {
                    pokerMatch_ = reply["pokerMatch"].str();
                    s.applyOnlineSnapshot(reply);
                    seed = static_cast<uint32_t>(reply["pokerSeed"].asInt());
                }
            }
            if (seed == 0) s.showToast(loftText("Partida sem recompensa online."));
            return seed;
        };
        if (!ui().hasActiveMatch() || ui().engine().isMatchOver()) {
            const std::string pName = s.map_.wallet().gamertag.empty() ? loftText("Jogador") : s.map_.wallet().gamertag;
            ui().startNewMatch(s.map_.avatarConfig(), pName);
        }
    }
}

void cards::PokerObjects::updateView(LoftScreen& s,float dt) {
    if (!focused() && dt > 0.0f && !pokerMatch_.empty() && ui().hasActiveMatch() && !ui().engine().isMatchOver())
        pokerMatchElapsedSec_ += dt;
    ui().update(dt);
    settle(s);
}

void cards::PokerObjects::settle(LoftScreen& s) {
    if (focused()) return;
    if (s.onlineAccount_) {
        if (!ui().engine().isMatchOver() || pokerSettled_ || pokerMatch_.empty() || !s.onlineWriter) return;
        pokerSettled_ = true;
        auto moves = json::Value::array();
        for (const auto& action : ui().replayMoves()) {
            auto row = json::Value::array();
            row.push(action.type == cards::PokerActionType::NextHand ? -1 : static_cast<int>(action.type));
            row.push(action.amount);
            moves.push(std::move(row));
        }
        auto submission = json::Value::object();
        submission.set("match", pokerMatch_);
        submission.set("moves", std::move(moves));
        submission.set("durationSeconds", std::max(1, static_cast<int>(std::lround(pokerMatchElapsedSec_))));
        auto request = json::Value::object();
        request.set("poker", std::move(submission));
        const auto reply = s.onlineWriter(std::move(request));
        if (!reply.has("pokerReward")) {
            s.showToast(loftText("Resultado do Poker não confirmado pelo servidor."));
            return;
        }
        s.applyOnlineSnapshot(reply);
        const int gold = static_cast<int>(reply["pokerReward"].asInt());
        ui().setVerifiedReward(gold);
        if (gold > 0) {
            if (!reply["goldCredits"].isArray()) s.pendingGoldCredits_.push_back(gold);
        }
        return;
    }
    int winGold = 0;
    if (ui().consumePendingWinGold(winGold)) {
        const int credited = s.map_.awardMinigameGold(winGold, "Vitoria em minigame: PSBox Poker (Texas Hold'em)");
        if (s.saveProfile() && credited > 0) {
            s.pendingGoldCredits_.push_back(credited);
        }
    }
}
