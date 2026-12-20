// SPDX-License-Identifier: GPL-3.0-or-later
// Included in loft_screen.cpp. The original UnoEngine owns all rules.
// A chair identifies an absolute seat. A reservation outlives control of a hand.
static int unoChair(const LoftMap& room, const PlacedItem* chair, const std::string& key) {
    const auto* game = chair ? room.gameItemAtSeat(*chair) : nullptr;
    if (!game || game->catalogId != "game_uno" || roomObjectKey(*game) != key) return -1;
    const auto* table = room.findPlacedByUid(game->parentUid);
    if (!table) return -1;
    const auto [w,h] = rotatedItemDims(table->catalogId, table->rot);
    if (chair->tx < table->tx) return 1;
    if (chair->tx >= table->tx+w) return 3;
    if (chair->ty < table->ty) return 2;
    return chair->ty >= table->ty+h ? 0 : -1;
}

const LoftScreen::UnoTableState* LoftScreen::unoTable(const std::string& key) const {
    const auto it = unoTables_.find(key);
    return it == unoTables_.end() ? nullptr : &it->second;
}

bool LoftScreen::activeUnoGame(const PlacedItem& item) const {
    if (item.catalogId != "game_uno") return false;
    const auto* table = unoTable(roomObjectKey(item));
    return table && !table->game.isGameOver();
}

int LoftScreen::unoPosition(int role, const std::string& key) const {
    const auto& room = loftGuestMap_ ? *loftGuestMap_ : map_;
    if (role == localRoomRole()) {
        const auto& av = visualLoftAvatar();
        return av.isSitting() ? unoChair(room, room.findPlacedByUid(av.sittingOnUid()), key) : -1;
    }
    if (const auto* peer = roomPeer(role); peer && peer->sitting) {
        for (const auto& item : room.placedItems()) {
            if (!isSingleSeatId(item.catalogId)) continue;
            const auto pos = sofaSeatWorldPos(item, 0);
            if (std::abs(pos.x-peer->x)<1.1f && std::abs(pos.y-peer->y)<1.1f)
                return unoChair(room,&item,key);
        }
    }
    return -1;
}

const AvatarConfig* LoftScreen::unoSeatAvatar(int seat) const {
    if (seat < 0 || seat >= 4) return nullptr;
    if (!unoFocus_) return seat == 0 ? &map_.avatarConfig() : nullptr;
    const int role = unoFocus_->owner[seat];
    if (role == localRoomRole()) return &map_.avatarConfig();
    if (role >= 0) {
        if (const auto* peer = roomPeer(role)) return &peer->config;
    }
    const auto& saved = unoFocus_->portraits[seat];
    return saved ? &*saved : nullptr;
}

std::string LoftScreen::unoPrompt() const {
    if (mode_ != Mode::Explore || unoTables_.empty()) return {};
    const auto& room = loftGuestMap_ ? *loftGuestMap_ : map_;
    const auto& av = visualLoftAvatar();
    const auto* item = av.isSitting() ? room.findPlacedByUid(av.sittingOnUid()) : av.checkInteraction(room,true);
    if (!item) return {};
    if (activeUnoGame(*item)) return loftText("Assistir");
    const auto* game = room.gameItemAtSeat(*item);
    if (!game || !activeUnoGame(*game)) return {};
    const auto& table = *unoTable(roomObjectKey(*game));
    const int seat = unoChair(room,item,table.key);
    if (seat < 0) return {};
    const int role = localRoomRole();
    if (table.reserved(seat,role)) return "Reservado por " + table.game.playerLabel(seat);
    if (av.isSitting()) {
        for (int i=0;i<4;++i)
            if (table.owner[i] == role && i != seat) return loftText("Volte ao seu lugar");
        return loftText("Jogar");
    }
    return {};
}

void LoftScreen::openUnoTable(const PlacedItem& item) {
    const auto key = roomObjectKey(item);
    const int role = localRoomRole();
    const int seat = unoPosition(role,key);
    if (seat < 0 && !activeUnoGame(item)) {
        showToast(loftText("Sente-se para jogar."));
        return;
    }
    if (role) requestUnoAction("join",key,seat);
    else if (!joinUnoTable(key,0,seat)) showToast(loftText("Lugar indisponível. Volte ao seu lugar."));
}

bool LoftScreen::joinUnoTable(const std::string& key,int role,int seat) {
    if (seat < -1 || seat >= 4 || key.empty()) return false;
    const auto* existing = unoTable(key);
    const bool starting = !existing || existing->game.isGameOver();
    if (seat < 0 && starting) return false;
    if (!starting && seat >= 0) {
        if (existing->reserved(seat,role)) return false;
        for (int i=0;i<4;++i) if (existing->owner[i] == role && i != seat) return false;
    }
    // A newer join can supersede a lost leave. Never control two hands at once.
    for (auto& [other,state] : unoTables_) {
        if (other != key && state.view[role] != -2) {
            state.view[role] = -2;
            state.revision = ++unRevision_;
        }
    }
    auto& table = unoTables_[key];
    if (starting) {
        const auto previous = table.view;
        table = UnoTableState{};
        table.key = key;
        for (int i=0;i<kUnoRoles;++i) {
            if (previous[i] == -1 || (previous[i]>=0 && unoPosition(i,key)==previous[i]))
                table.view[i] = previous[i];
        }
        uint32_t seed = uint32_t(platform::nowMs() ^ ++unRevision_);
        platform::randomBytes(reinterpret_cast<unsigned char*>(&seed),sizeof(seed));
        int first = int(seed%4);
        if (onlineAccount_ && onlineWriter) {
            auto start = json::Value::object(), req = json::Value::object();
            start.set("start",true);
            start.set("table",true);
            start.set("tableKey",key);
            start.set("deferred",true);
            req.set("uno",std::move(start));
            auto reply = onlineWriter(std::move(req));
            if (reply["unoTable"].asBool() && !reply["unoMatch"].str().empty()) {
                table.match = reply["unoMatch"].str();
                seed = uint32_t(reply["unoSeed"].asInt());
                first = int(reply["unoFirst"].asInt());
                applyOnlineSnapshot(reply);
            }
        }
        table.game.startRoomGame(seed,first);
        if (unoFocus_ == &table) resetUnoUiState(false);
    }
    table.view[role] = seat;
    for (int i=0;i<kUnoRoles;++i) {
        const int s = table.view[i];
        if (s < 0) continue;
        table.owner[s] = i;
        const auto* peer = i ? roomPeer(i) : nullptr;
        if (peer) table.portraits[s] = peer->config;
        else if (!i) table.portraits[s] = map_.avatarConfig();
        const auto name = peer ? peer->name : map_.wallet().gamertag;
        table.game.setSeatName(s,name.empty() ? (i ? "Visitante" : "Player") : name);
    }
    table.revision = ++unRevision_;
    if (!role) {
        unoFocus_ = &table;
        setMode(Mode::UnoGame);
    }
    if (starting && onlineAccount_ && table.match.empty())
        showToast(loftText("Partida de UNO sem recompensa online."));
    return true;
}

void LoftScreen::restartUnoTable() {
    if (!unoFocus_ || !uno().isGameOver() || unoLocalSeat()<0) return;
    const auto key = unoFocus_->key;
    if (loftGuestMap_) requestUnoAction("join",key,unoLocalSeat());
    else joinUnoTable(key,0,unoLocalSeat());
}

void LoftScreen::leaveUnoTable() {
    if (!unoFocus_) return;
    if (loftGuestMap_) requestUnoAction("leave",unoFocus_->key,-2);
    unoFocus_->view[localRoomRole()] = -2;
    if (!loftGuestMap_) unoFocus_->revision = ++unRevision_;
    unoFocus_ = nullptr;
    if (!loftGuestMap_) reconcileUnoTables();
}

void LoftScreen::closeUnoTable(UnoTableState& table) {
    if (unoFocus_ == &table) {
        unoFocus_ = nullptr;
        setMode(Mode::Explore);
        showToast(loftText("Mesa encerrada."));
    }
    if (!loftGuestMap_) ++unRevision_;
}

void LoftScreen::resetUnoSession() {
    if (unoFocus_) closeUnoTable(*unoFocus_);
    unoTables_.clear();
    unRequest_ = unAck_ = unRevision_ = 0;
    unoPeerAck_.fill(0);
    unPending_ = {};
}

void LoftScreen::disconnectUnoRole(int role) {
    if (role<1 || role>=kUnoRoles || loftGuestMap_) return;
    unoPeerAck_[role] = 0;
    for (auto& [key,table] : unoTables_) {
        if (table.view[role] == -2 && std::find(table.owner.begin(),table.owner.end(),role) == table.owner.end())
            continue;
        table.view[role] = -2;
        table.gold[role] = 0;
        // A replacement connection may reuse this transport slot but not the hand.
        for (auto& owner : table.owner) if (owner == role) owner = -2;
        table.revision = ++unRevision_;
    }
    reconcileUnoTables();
}

void LoftScreen::reconcileUnoTables() {
    const auto& room = loftGuestMap_ ? *loftGuestMap_ : map_;
    for (auto it=unoTables_.begin(); it!=unoTables_.end();) {
        bool found = false;
        for (const auto& item : room.placedItems()) {
            if (item.catalogId=="game_uno" && roomObjectKey(item)==it->first &&
                room.findPlacedByUid(item.parentUid)) { found = true; break; }
        }
        // Only the host has the full roster. A reservation, a seated avatar
        // or an observer cannot keep an abandoned game running on bots.
        const auto& table = it->second;
        const bool active = loftGuestMap_ || std::any_of(table.view.begin(),table.view.end(),
            [&](int seat) { return seat >= 0 || (seat == -1 && table.game.isGameOver()); });
        if (found && active) { ++it; continue; }
        closeUnoTable(it->second);
        it = unoTables_.erase(it);
    }
}

void LoftScreen::tickUnoTable(float dt) {
    if (loftGuestMap_) {
        if (unPending_["op"].str() == "join") {
            const auto key = unPending_["key"].str();
            if ((mode_ != Mode::Explore && mode_ != Mode::UnoGame) ||
                unPending_["value"].asInt() != unoPosition(localRoomRole(),key))
                requestUnoAction("leave",key,-2);
        }
        return;
    }
    if (unoTables_.empty()) return;
    for (auto& [key,table] : unoTables_) {
        for (int role=0; role<kUnoRoles; ++role) {
            if (table.view[role] < 0 || unoPosition(role,key) == table.view[role]) continue;
            table.view[role] = -2;
            table.revision = ++unRevision_;
            if (role == 0 && unoFocus_ == &table) {
                // Defer removal until after this traversal.
                unoFocus_ = nullptr;
                setMode(Mode::Explore);
            }
        }
    }
    reconcileUnoTables();
    for (auto& [key,table] : unoTables_) {
        if (table.game.isGameOver()) continue;
        table.elapsed += dt;
        const int seat = table.game.currentPlayer();
        const int owner = table.owner[seat];
        if (owner >= 0 && table.view[owner] == seat) continue;
        if ((table.delay += dt) >= 1.35f) playUnoTurn(table,-1,-1,0);
    }
}

void LoftScreen::submitUnoTurn(int index,int color) {
    if (!unoFocus_ || unoLocalSeat() < 0 || unoLocalSeat() != uno().currentPlayer() || uno().isGameOver()) return;
    if (loftGuestMap_) {
        if (unRequest_ == unAck_) requestUnoAction("move",unoFocus_->key,index,color);
    } else playUnoTurn(*unoFocus_,0,index,color);
}

void LoftScreen::playUnoTurn(UnoTableState& table,int role,int index,int color) {
    auto& game = table.game;
    const int seat = game.currentPlayer();
    if (game.isGameOver() || index < -1 || color < 0 || color > 3 ||
        (role >= 0 && table.view[role] != seat)) return;
    const auto top = game.topCard();
    const auto active = game.activeColor();
    cards::UnoTurnEvent event;
    if (role < 0) game.stepRoomBot(event);
    else if (index == -1) game.drawCard(seat,&event);
    else game.playCard(seat,index,cards::CardColor(color),&event);
    if (!event.valid) return;
    table.delay = 0;
    table.revision = ++unRevision_;
    ++table.turn;
    if (unoFocus_ == &table) animateRoomTurn(event,top,active);
    // Never misattribute an unlinked guest move to actor zero (the host).
    if (role > 0 && roomOfferId(role) <= 0) table.match.clear();
    if (!table.match.empty()) {
        auto move = json::Value::array();
        move.push(role>0 ? roomOfferId(role) : role); move.push(index); move.push(color);
        table.moves.push(std::move(move));
    }
    if (!game.isGameOver()) return;
    if (onlineAccount_) {
        if (!onlineWriter || table.match.empty()) return;
        auto result = json::Value::object(), req = json::Value::object();
        result.set("match",table.match);
        result.set("moves",table.moves);
        result.set("durationSeconds",std::max(1,int(std::lround(table.elapsed))));
        req.set("uno",std::move(result));
        const auto reply = onlineWriter(std::move(req));
        if (!reply.has("unoReward")) {
            showToast(loftText("Resultado do UNO não confirmado pelo servidor."));
            return;
        }
        table.gold[0] = int(reply["unoReward"].asInt());
        if (role>0) table.gold[role] = int(reply["unoRewards"][std::to_string(roomOfferId(role))].asInt());
        applyOnlineSnapshot(reply);
        if (table.gold[0] > 0 && !reply["goldCredits"].isArray()) pendingGoldCredits_.push_back(table.gold[0]);
    } else if (role == 0) {
        table.gold[0] = map_.awardMinigameGold(kUnoWinGold,"Vitoria em minigame: PSBox Cards (UNO)");
        if (saveProfile() && table.gold[0] > 0) pendingGoldCredits_.push_back(table.gold[0]);
    }
}

void LoftScreen::requestUnoAction(const std::string& op,const std::string& key,int value,int color) {
    unPending_ = json::Value::object();
    unPending_.set("seq",++unRequest_);
    unPending_.set("op",op);
    unPending_.set("key",key);
    unPending_.set("value",value);
    unPending_.set("color",color);
    unPending_.set("rev",unoFocus_ ? unoFocus_->revision : int64_t(0));
}

json::Value LoftScreen::unoRoomMessage(int role) const {
    if (loftGuestMap_) return unPending_;
    auto msg = json::Value::object(), tables = json::Value::array();
    msg.set("ack",unoPeerAck_[role]);
    msg.set("serial",unRevision_);
    for (const auto& [key,table] : unoTables_) {
        // Only send the seated recipient's private hand, never another table's.
        if (table.view[role] == -2) {
            if (table.game.isGameOver()) continue;
            auto row = json::Value::array();
            row.push(key);
            for (int owner : table.owner) row.push(owner);
            for (int i=0;i<4;++i)
                row.push(table.owner[i]==-1 ? std::string{} : table.game.playerLabel(i));
            tables.push(std::move(row));
            continue;
        }
        msg.set("key",key);
        msg.set("state",cards::UnoRoom::project(table.game,table.revision,table.view[role]));
        msg.set("host",table.view[0]);
        msg.set("guest",table.view[role]);
        msg.set("turn",table.turn);
        msg.set("gold",table.gold[role]);
        auto owners = json::Value::array(), views = json::Value::array();
        for (int owner : table.owner) owners.push(owner);
        for (int view : table.view) views.push(view);
        msg.set("owners",std::move(owners));
        msg.set("views",std::move(views));
    }
    msg.set("tables",std::move(tables));
    return msg;
}

void LoftScreen::receiveUnoRoomMessage(const json::Value& msg,int role) {
    if (!msg.isObject()) return;
    const auto key = msg["key"].str();
    if (key.size()>256) return;
    if (!loftGuestMap_) {
        const auto seq = msg["seq"].asInt();
        if (seq <= unoPeerAck_[role] || !roomPeer(role) || key.empty()) return;
        const auto op = msg["op"].str();
        const auto value = msg["value"].asInt(-2);
        if (op == "join" && value >= -1 && value < 4) {
            // Pose and control messages arrive independently. Wait for the chair.
            if (value >= 0 && unoPosition(role,key) != value) return;
            joinUnoTable(key,role,int(value));
        } else if (auto it = unoTables_.find(key); it != unoTables_.end()) {
            auto& table = it->second;
            if (op == "leave" && table.view[role] != -2) {
                table.view[role] = -2;
                table.revision = ++unRevision_;
            }
            if (op == "move" && msg["rev"].asInt() == table.revision &&
                value >= -1 && value < 108 && table.view[role] == unoPosition(role,key))
                playUnoTurn(table,role,int(value),int(msg["color"].asInt()));
        }
        // A join can also replace a lost leave from another table.
        if (op == "leave" || op == "join") reconcileUnoTables();
        unoPeerAck_[role] = seq;
        ++unRevision_;
        return;
    }
    const auto serial = msg["serial"].asInt(-1);
    if (serial <= unRevision_ || msg["ack"].asInt() < unRequest_) return;
    const auto& rows = msg["tables"].items();
    if (rows.size()>kUnoRoles) return;
    std::set<std::string> live;
    if (!key.empty()) live.insert(key);
    for (const auto& row : rows) {
        const auto& cols = row.items();
        if (cols.size()!=9 || cols[0].str().empty() || cols[0].str().size()>256 ||
            !live.insert(cols[0].str()).second) return;
        for (int i=0;i<4;++i) {
            const auto owner = cols[i+1].asInt(-3);
            if (owner < -2 || owner >= kUnoRoles || cols[i+5].str().size()>128) return;
        }
    }
    const int local = localRoomRole();
    const bool join = unPending_["op"].str() == "join";
    const bool watching = unoFocus_ && unoFocus_->key == key;
    const bool wasOver = watching && unoFocus_->game.isGameOver();
    const bool moved = watching && msg["turn"].asInt() > unoFocus_->turn;
    const auto top = uno().topCard();
    const auto active = uno().activeColor();
    UnoTableState* selected = nullptr;
    if (!key.empty()) {
        const auto& state = msg["state"];
        const auto& owners = msg["owners"].items();
        const auto& views = msg["views"].items();
        if (owners.size()!=4 || views.size()!=kUnoRoles || views[local].asInt(-2)<-1 ||
            state["viewer"].asInt(-2) != views[local].asInt()) return;
        for (const auto& owner : owners)
            if (owner.asInt(-3)<-2 || owner.asInt()>=kUnoRoles) return;
        for (const auto& view : views)
            if (view.asInt(-3)<-2 || view.asInt()>=4) return;
        auto [it,inserted] = unoTables_.try_emplace(key);
        auto& table = it->second;
        if (!cards::UnoRoom::receive(table.game,state)) {
            if (inserted) unoTables_.erase(it);
            return;
        }
        table.key = key;
        table.revision = state["rev"].asInt();
        table.turn = msg["turn"].asInt();
        for (int i=0;i<kUnoRoles;++i) table.view[i] = int(views[i].asInt());
        for (int i=0;i<4;++i) {
            const int owner = table.owner[i] = int(owners[i].asInt());
            if (owner == -1) table.portraits[i].reset();
            if (owner == local) table.portraits[i] = map_.avatarConfig();
            else if (owner >= 0) {
                if (const auto* peer = roomPeer(owner)) table.portraits[i] = peer->config;
            }
        }
        table.gold[local] = int(msg["gold"].asInt());
        selected = &table;
    }
    if (unoFocus_ && !watching) closeUnoTable(*unoFocus_);
    for (auto it=unoTables_.begin(); it!=unoTables_.end();) {
        if (!live.count(it->first)) it = unoTables_.erase(it);
        else ++it;
    }
    for (const auto& row : rows) {
        const auto& cols = row.items();
        auto& table = unoTables_[cols[0].str()];
        // Drop stale projections, including any formerly controlled hand.
        if (table.revision) table = UnoTableState{};
        table.key = cols[0].str();
        for (int i=0;i<4;++i) {
            table.owner[i] = int(cols[i+1].asInt());
            table.game.setSeatName(i,cols[i+5].str());
        }
    }
    unRevision_ = serial;
    unAck_ = unRequest_;
    unPending_ = {};
    if (!selected) {
        if (join) showToast(loftText("Lugar indisponível. Volte ao seu lugar."));
        return;
    }
    if (!watching && !join) return;
    unoFocus_ = selected;
    if (!wasOver && uno().isGameOver() && selected->gold[local]>0 && onUnoReward) onUnoReward();
    if (join || (wasOver && !uno().isGameOver())) setMode(Mode::UnoGame);
    else if (moved && uno().lastEvent().valid) animateRoomTurn(uno().lastEvent(),top,active);
}
