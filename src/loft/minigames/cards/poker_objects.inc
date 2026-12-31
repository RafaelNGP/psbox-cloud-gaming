// SPDX-License-Identifier: GPL-3.0-or-later
// Loft adapter for the original Poker engine, Casual P2P tables, persistent Poker chip wallet,
// private seated bubble, conversion overlay, and API-authoritative Stakes ("Com apostas") tables.
// Included in loft_screen.cpp inside namespace xc::loft.

namespace {
json::Value pokerAvatarLook(const AvatarConfig& a) {
    return json::Value::Array{
        a.bodyType, int64_t(a.skinColor), a.hairStyle, int64_t(a.hairColor),
        a.eyeStyle, int64_t(a.eyeColor), a.mouthStyle, a.outfitStyle, int64_t(a.outfitColor),
        a.pantsStyle, int64_t(a.pantsColor), a.shoeStyle, int64_t(a.shoeColor),
        a.accessoryStyle, int64_t(a.accessoryColor)};
}

std::string pokerFormat2(const char* source, std::string_view v1, std::string_view v2) {
    std::string out = loftText(source);
    if (const auto p = out.find("%1"); p != std::string::npos) out.replace(p, 2, v1);
    if (const auto p = out.find("%2"); p != std::string::npos) out.replace(p, 2, v2);
    return out;
}

std::string pokerApiErrorToast(const std::string& code) {
    if (code == "insufficient_gold") return loftText("PSBox Gold insuficiente.");
    if (code == "insufficient_chips") return loftText("Fichas insuficientes na carteira.");
    if (code == "stakes_disabled") return loftText("Modo Com apostas temporariamente indisponível.");
    if (code == "accounting_halted") return loftText("Movimentação de fichas temporariamente pausada.");
    if (code == "seat_occupied" || code == "seat_pending_entry") return loftText("Lugar indisponível. Volte ao seu lugar.");
    if (code == "table_closed") return loftText("Mesa encerrada.");
    return loftText("Não foi possível completar a operação no servidor.");
}
} // namespace

std::string cards::PokerObjects::formatNumberDots(int value) {
    const bool neg = value < 0;
    uint64_t v = static_cast<uint64_t>(neg ? -static_cast<int64_t>(value) : static_cast<int64_t>(value));
    std::string raw = std::to_string(v);
    std::string out;
    int cnt = 0;
    for (int i = static_cast<int>(raw.size()) - 1; i >= 0; --i) {
        if (cnt > 0 && (cnt % 3) == 0) out.push_back('.');
        out.push_back(raw[static_cast<std::size_t>(i)]);
        ++cnt;
    }
    std::reverse(out.begin(), out.end());
    return neg ? ("-" + out) : out;
}

void cards::PokerObjects::syncOnlineSnapshot(const json::Value& snapshot) {
    if (!snapshot.isObject()) return;
    if (snapshot.has("pokerChips")) walletChips_ = std::max(0, static_cast<int>(snapshot["pokerChips"].asInt()));
    if (snapshot.has("pokerStakesEnabled")) stakesEnabled_ = snapshot["pokerStakesEnabled"].asBool(true);
    if (snapshot.has("pokerAccountingHalted")) accountingHalted_ = snapshot["pokerAccountingHalted"].asBool(false);
    if (snapshot["pokerHistory"].isArray()) {
        history_.clear();
        for (const auto& item : snapshot["pokerHistory"].items()) {
            if (!item.isObject()) continue;
            ChipHistoryEntry e;
            e.kind = item["kind"].str();
            e.detail = item["detail"].str();
            e.chipDelta = static_cast<int>(item["chipDelta"].asInt());
            e.goldDelta = static_cast<int>(item["goldDelta"].asInt());
            history_.push_back(std::move(e));
        }
    }
}

void cards::PokerObjects::syncWalletFields(LoftScreen& s, const json::Value& reply) {
    if (!reply.isObject()) return;
    if (reply.has("gold")) {
        s.onlineGold_ = static_cast<int>(reply["gold"].asInt());
        s.map_.wallet().gold = s.onlineGold_;
    }
    syncOnlineSnapshot(reply);
    s.secondaryDirty_ = true;
}

bool cards::PokerObjects::active(const std::string& key) const {
    if (stakesTables_.count(key)) return true;
    auto it = tables.find(key);
    return remote.count(key) || (it != tables.end() && !it->second.over() && !it->second.closed());
}

bool cards::PokerObjects::isStakesActive(const std::string& key) const {
    return stakesTables_.count(key) > 0;
}

std::string cards::PokerObjects::stakesTableId(const std::string& key) const {
    auto it = stakesTables_.find(key);
    return it != stakesTables_.end() ? it->second.tableId : std::string{};
}

std::set<std::string> cards::PokerObjects::activeStakesTableUids(const LoftScreen& s) const {
    std::set<std::string> out;
    if (stakesTables_.empty()) return out;
    const auto& room = s.visualLoftMap();
    for (const auto& item : room.placedItems()) {
        if (item.catalogId == "game_poker" && isStakesActive(roomObjectKey(item)) && !item.parentUid.empty()) {
            out.insert(item.parentUid);
        }
    }
    return out;
}

std::string cards::PokerObjects::roomKeyFor(const LoftScreen& s) const {
    if (!s.loftRoomCode_.empty()) return "room:" + s.loftRoomCode_;
    const std::string xuid = s.lastSnapshot_["xuid"].str();
    return xuid.empty() ? "room:local" : ("xuid:" + xuid);
}

bool cards::PokerObjects::seatedAtPokerTable(const LoftScreen& s) const {
    if (s.mode() != LoftScreen::Mode::Explore || !s.onlineAccount_) return false;
    const auto& av = s.visualLoftAvatar();
    if (!av.isSitting()) return false;
    const auto& room = s.visualLoftMap();
    const auto* seat = room.findPlacedByUid(av.sittingOnUid());
    if (!seat || !isSingleSeatId(seat->catalogId)) return false;
    const auto* game = room.gameItemAtSeat(*seat);
    return game && game->catalogId == "game_poker";
}

std::string cards::PokerObjects::privateChipBubbleText(const LoftScreen& s) const {
    if (!seatedAtPokerTable(s)) return {};
    return loftFormatText("%1 fichas · Converter", formatNumberDots(walletChips_));
}

bool cards::PokerObjects::hitChipBubble(int x, int y) const {
    return chipBubbleRect_.w > 0 && chipBubbleRect_.h > 0 && pointInRect(x, y, chipBubbleRect_);
}

void cards::PokerObjects::renderSecondaryChipBanner(const LoftScreen& s, ui::Canvas& canvas, const ui::Fonts& fonts) const {
    if (!seatedAtPokerTable(s)) return;
    const int cw = canvas.width();
    const ui::Rect bar{24, 82, cw - 48, 62};
    canvas.fillRect(bar, ui::rgba(36, 26, 12, 240), 16);
    canvas.strokeRect(bar, ui::rgba(250, 204, 21, 210), 2, 16);
    // Real Poker chip sprite
    const int chipD = 36;
    if (!cards::drawCardSpriteFit(canvas, "poker/chip_gold.png", {bar.x + 16, bar.y + (bar.h - chipD) / 2, chipD, chipD})) {
        canvas.fillCircle(static_cast<float>(bar.x + 34), static_cast<float>(bar.y + bar.h / 2), 18.0f, ui::rgba(190, 32, 40));
    }
    const std::string lbl = loftFormatText("Carteira de Poker: %1 fichas", formatNumberDots(walletChips_));
    fonts.bold.drawTruncated(canvas, lbl, bar.x + 64, fonts.bold.centeredY(bar.y, bar.h, 24), 24, bar.w - 270, ui::rgba(254, 243, 199));
    const ui::Rect btn{bar.x + bar.w - 196, bar.y + 10, 180, 42};
    canvas.fillRect(btn, ui::rgba(250, 204, 21, 230), 12);
    const std::string btnLbl = loftText("Converter");
    const int bw = fonts.bold.measure(btnLbl, 20);
    fonts.bold.draw(canvas, btnLbl, btn.x + (btn.w - bw) / 2, fonts.bold.centeredY(btn.y, btn.h, 20), 20, ui::rgba(20, 14, 8));
}

bool cards::PokerObjects::hitSecondaryChipBanner(const LoftScreen& s, int x, int y, int cw, int /*ch*/) const {
    if (!seatedAtPokerTable(s)) return false;
    const ui::Rect bar{24, 82, cw - 48, 62};
    return pointInRect(x, y, bar);
}

std::string cards::PokerObjects::reservation(const std::string& key, int seat, int role) const {
    if (seat < 0 || seat >= 4) return {};
    if (auto it = tables.find(key); it != tables.end() && !it->second.over()) {
        if (it->second.eliminated(seat)) return loftText("Eliminado");
        if (it->second.reserved(seat, role)) return loftFormatText("Reservado por %1", it->second.label(seat));
    }
    if (auto it = remote.find(key); it != remote.end()) {
        if (it->second.eliminated[seat]) return loftText("Eliminado");
        int owner = it->second.owner[seat];
        if (owner != -1 && owner != role) return loftFormatText("Reservado por %1", it->second.names[seat]);
    }
    return {};
}

std::string cards::PokerObjects::prompt(const LoftScreen& s, bool& informational) const {
    if (s.mode() != LoftScreen::Mode::Explore || (remote.empty() && tables.empty() && stakesTables_.empty())) return {};
    const auto& av = s.visualLoftAvatar();
    const auto& room = s.visualLoftMap();
    const auto* item = av.isSitting() ? room.findPlacedByUid(av.sittingOnUid()) : av.checkInteraction(room, true);
    if (!item) return {};
    if (active(roomObjectKey(*item))) return loftText("Assistir");
    auto* game = room.gameItemAtSeat(*item);
    if (!game || !active(roomObjectKey(*game))) return {};
    auto key = roomObjectKey(*game);
    if (isStakesActive(key)) return loftText("Jogar Com apostas");
    auto text = reservation(key, tableChair(room, item, key), s.localRoomRole());
    informational = !text.empty();
    if (!text.empty() || !av.isSitting()) return text;
    const int role = s.localRoomRole();
    for (int i = 0; i < 4; ++i) {
        if (i == s.tablePosition(role, key)) continue;
        if (auto it = tables.find(key); it != tables.end() && it->second.owner(i) == role)
            { informational = true; return loftText("Volte ao seu lugar"); }
        if (auto it = remote.find(key); it != remote.end() && it->second.owner[i] == role)
            { informational = true; return loftText("Volte ao seu lugar"); }
    }
    return loftText("Jogar");
}

void cards::PokerObjects::request(const std::string& key, const char* op, int value, int amount) {
    pending = json::Value::object();
    pending.set("seq", ++sent);
    pending.set("key", key);
    pending.set("op", op);
    pending.set("value", value);
    pending.set("amount", amount);
    pending.set("rev", revision);
}

void cards::PokerObjects::startCasualAt(LoftScreen& s, const std::string& key, int seat) {
    const int role = s.localRoomRole();
    if (role) request(key, "join", seat);
    else if (!join(s, key, 0, seat)) s.showToast(loftText("Lugar indisponível. Volte ao seu lugar."));
}

void cards::PokerObjects::open(LoftScreen& s, const PlacedItem& item) {
    auto key = roomObjectKey(item);
    int role = s.localRoomRole(), seat = s.tablePosition(role, key);
    if (seat < 0 && !active(key)) {
        s.showToast(loftText("Sente-se para jogar."));
        return;
    }
    if (seat < 0) { watch(s, key); return; }

    // If an active Com apostas table exists here, verify live state first (supports 30s reconnect & stale cleanup!)
    if (isStakesActive(key)) {
        if (!s.onlineAccount_ || !s.onlineWriter) {
            s.showToast(loftText("Modo Com apostas exige conexão online."));
            return;
        }
        const std::string existingTid = stakesTableId(key);
        bool stillActive = true;
        if (!existingTid.empty()) {
            auto probe = json::Value::object();
            probe.set("op", "reconnect");
            probe.set("tableId", existingTid);
            auto req = json::Value::object();
            req.set("pokerStakes", std::move(probe));
            const auto rep = s.onlineWriter(std::move(req));
            if (rep.isObject()) {
                const std::string err = rep["error"].str();
                const std::string st = rep["status"].str();
                if (err == "table_not_found" || err == "table_closed" || st == "closed" || st == "halted") {
                    rememberClosedStakesId(existingTid);
                    stakesTables_.erase(key);
                    stillActive = false;
                } else if (st == "active" && rep["game"].isObject() && rep["game"]["viewer"].asInt(-1) == seat) {
                    // Already seated (e.g. reconnecting within 30s grace period): rejoin directly without new buy-in!
                    applyStakesReply(s, key, rep);
                    return;
                }
            }
        }
        if (stillActive) {
            setupKey_ = key;
            setupSeat_ = seat;
            setupJoiningExisting_ = true;
            buyInChips_ = std::max(1000, std::min(walletChips_, 1000));
            overlay_ = OverlayKind::BuyIn;
            overlayFocus_ = 0;
            s.secondaryDirty_ = true;
            return;
        }
    }

    // If Casual table already active here, join Casual directly
    if (active(key)) {
        startCasualAt(s, key, seat);
        return;
    }

    // First participant to start an idle table: if online and stakes enabled, let them choose Casual vs Com apostas!
    if (s.onlineAccount_ && s.onlineWriter && stakesEnabled_ && !accountingHalted_) {
        setupKey_ = key;
        setupSeat_ = seat;
        setupJoiningExisting_ = false;
        buyInChips_ = std::max(1000, std::min(walletChips_, 1000));
        overlay_ = OverlayKind::ModeSelect;
        overlayFocus_ = 0;
        s.secondaryDirty_ = true;
        return;
    }

    // Offline or stakes disabled by kill-switch -> Casual only
    startCasualAt(s, key, seat);
}

void cards::PokerObjects::watch(LoftScreen& s, const std::string& key) {
    if (!active(key)) return;
    if (auto it = stakesTables_.find(key); it != stakesTables_.end()) {
        if (!s.onlineAccount_ || !s.onlineWriter) return;
        auto body = json::Value::object();
        body.set("op", "join");
        body.set("tableId", it->second.tableId);
        body.set("seat", -1);
        body.set("gamertag", s.map_.wallet().gamertag);
        auto req = json::Value::object();
        req.set("pokerStakes", std::move(body));
        const auto reply = s.onlineWriter(std::move(req));
        applyStakesReply(s, key, reply);
        return;
    }
    if (s.localRoomRole()) request(key, "join", -1);
    else join(s, key, 0, -1);
}

bool cards::PokerObjects::join(LoftScreen& s, const std::string& key, int role, int seat) {
    if (seat < 0 && !active(key)) return false;
    const auto* peer = role ? s.roomPeer(role) : nullptr;
    if (role && !peer) return false;
    auto name = role ? peer->name : s.map_.wallet().gamertag;
    if (auto old = tables.find(key); old != tables.end() && old->second.closed()) tables.erase(old);
    auto [it, created] = tables.try_emplace(key);
    auto& t = it->second;
    if (!t.join(role, seat, name.empty() ? loftText(role ? "Visitante" : "Anfitrião") : name,
                role ? peer->config : s.map_.avatarConfig())) {
        if (created) tables.erase(it);
        return false;
    }
    for (auto& [id, other] : tables)
        if (id != key && other.seat(role) != -2) other.leave(role);
    if (!role) display(s, key, t.revision, t.view(0));
    return true;
}

void cards::PokerObjects::applyStakesReply(LoftScreen& s, std::string key, const json::Value& reply) {
    if (!reply.isObject() || reply.has("error") || !reply["game"].isObject()) {
        if (reply.isObject() && reply["error"].isString()) {
            const std::string errCode = reply["error"].str();
            // Benign rapid double-tap races: silently skip toast and refresh state on next poll.
            if (errCode == "not_your_turn" || errCode == "hand_not_waiting" || errCode == "stale_action") {
                stakesPollErrorStreak_ = 0;
                stakesPollInterval_ = util::jitteredSec(0.85f);
                stakesPollTimer_ = stakesPollInterval_;
                return;
            }
            if (errCode == "table_not_found" || errCode == "table_closed" || errCode == "halted") {
                if (auto it = stakesTables_.find(key); it != stakesTables_.end()) {
                    rememberClosedStakesId(it->second.tableId);
                    stakesTables_.erase(it);
                }
                if (key == focus) {
                    focusedStakesId_.clear();
                    focus.clear();
                    playing = false;
                    stakesPollErrorStreak_ = 0;
                    stakesPollInterval_ = util::jitteredSec(0.85f);
                    tableUi.clearCasualView();
                    if (s.mode() == LoftScreen::Mode::PokerGame) s.setMode(LoftScreen::Mode::Explore);
                }
                s.secondaryDirty_ = true;
            }
            s.showToast(pokerApiErrorToast(errCode));
        } else {
            s.showToast(loftText("Não foi possível completar a operação no servidor."));
        }
        return;
    }
    syncWalletFields(s, reply);
    const std::string tid = reply["tableId"].str();
    const std::string status = reply["status"].str();
    if (!tid.empty() && !key.empty()) {
        if (status == "active") {
            auto& meta = stakesTables_[key];
            meta.tableId = tid;
        } else if (status == "closed" || status == "halted") {
            rememberClosedStakesId(tid);
            stakesTables_.erase(key);
        }
    }
    focusedStakesId_ = tid;
    stakesPollTimer_ = 0.0f;
    stakesPollErrorStreak_ = 0;
    stakesPollInterval_ = util::jitteredSec(0.85f);

    auto& ui = tableUi;
    ui.stakesMode = true;
    ui.availableCashout = static_cast<int>(reply["availableCashout"].asInt());
    ui.committedInPot = static_cast<int>(reply["committedInPot"].asInt());
    ui.bustedOptions = reply["bustedOptions"].asBool();
    for (int i = 0; i < 4; ++i) {
        ui.absent[i] = reply["absent"][i].asBool();
        ui.pendingRebuys[static_cast<std::size_t>(i)] = static_cast<int>(reply["pendingRebuys"][i].asInt());
    }
    ui.onRequestRebuy = [this, &s]() {
        buyInChips_ = std::max(1000, std::min(walletChips_, 1000));
        overlay_ = OverlayKind::Rebuy;
        overlayFocus_ = 0;
        s.secondaryDirty_ = true;
    };
    ui.onBustedChoice = [this, &s, key](const char* choice) {
        if (!choice) return;
        if (std::string_view(choice) == "rebuy") {
            buyInChips_ = std::max(1000, std::min(walletChips_, 1000));
            overlay_ = OverlayKind::Rebuy;
            overlayFocus_ = 0;
            s.secondaryDirty_ = true;
            return;
        }
        if (!s.onlineWriter || focusedStakesId_.empty() || stakesRequestBusy_) return;
        stakesRequestBusy_ = true;
        struct BusyReset { bool& b; ~BusyReset() { b = false; } } guard{stakesRequestBusy_};
        auto body = json::Value::object();
        body.set("op", "busted_choice");
        body.set("tableId", focusedStakesId_);
        body.set("choice", choice);
        auto req = json::Value::object();
        req.set("pokerStakes", std::move(body));
        const auto rep = s.onlineWriter(std::move(req));
        if (std::string_view(choice) == "leave") {
            s.setMode(LoftScreen::Mode::Explore);
            syncWalletFields(s, rep);
        } else {
            applyStakesReply(s, key, rep);
        }
    };

    const int64_t rev = reply["revision"].asInt(1);
    if (!ui.setCasualView(reply["game"], [this, &s, key](PokerAction a) {
        if (focusedStakesId_.empty() || !s.onlineWriter || stakesRequestBusy_) return;
        const uint64_t nowMs = platform::nowMs();
        if (lastStakesActMs_ != 0 && nowMs >= lastStakesActMs_ && (nowMs - lastStakesActMs_) < 180u) return;
        if (!tableUi.engine().isWaitingForHuman()) return;
        lastStakesActMs_ = nowMs;
        stakesRequestBusy_ = true;
        struct BusyReset { bool& b; ~BusyReset() { b = false; } } guard{stakesRequestBusy_};
        auto body = json::Value::object();
        body.set("op", "act");
        body.set("tableId", focusedStakesId_);
        body.set("action", static_cast<int>(a.type));
        body.set("amount", a.amount);
        auto req = json::Value::object();
        req.set("pokerStakes", std::move(body));
        const auto rep = s.onlineWriter(std::move(req));
        applyStakesReply(s, key, rep);
    })) return;

    revision = rev;
    focus = key;
    ui.ready = reply["ready"].asBool();
    ui.nextHandSeconds = static_cast<int>(reply["seconds"].asInt());
    ui.spectators = reply["spectators"].str();
    playing = ui.engine().tableConfig().localHumanSeatIndex >= 0 && !ui.engine().isMatchOver();
    if (s.mode() != LoftScreen::Mode::PokerGame) s.setMode(LoftScreen::Mode::PokerGame);
    if (reply["queuedForNextHand"].asBool()) {
        s.showToast(loftText("Entrada confirmada! Você entra na próxima mão."));
    }
    s.secondaryDirty_ = true;
}

void cards::PokerObjects::display(LoftScreen& s, const std::string& key, int64_t rev, const json::Value& v) {
    if (focus == key && revision == rev) return;
    focusedStakesId_.clear();
    auto& ui = tableUi;
    ui.stakesMode = false;
    ui.bustedOptions = false;
    ui.availableCashout = 0;
    ui.committedInPot = 0;
    ui.pendingRebuys.fill(0);
    ui.onRequestRebuy = {};
    ui.onBustedChoice = {};
    for (int i = 0; i < 4; ++i) ui.absent[i] = v["absent"][i].asBool();
    if (!ui.setCasualView(v["game"], [this, &s](PokerAction a) {
        if (focus.empty()) return;
        if (s.localRoomRole()) {
            if (!pending.isObject()) {
                request(focus, "move", int(a.type), a.amount);
                pending.set("hand", tableUi.engine().handNumber());
            }
        } else if (auto it = tables.find(focus); it != tables.end() && it->second.revision == revision)
            it->second.act(0, a);
    })) return;
    revision = rev;
    focus = key;
    ui.ready = v["ready"].asBool();
    ui.nextHandSeconds = int(v["seconds"].asInt());
    ui.spectators = v["spectators"].str();
    playing = ui.engine().tableConfig().localHumanSeatIndex >= 0 && !ui.engine().isMatchOver();
    if (s.mode() != LoftScreen::Mode::PokerGame) s.setMode(LoftScreen::Mode::PokerGame);
    s.secondaryDirty_ = true;
}

void cards::PokerObjects::leave(LoftScreen& s) {
    if (!focused()) return;
    pendingStakesPoll_.reset();
    hostStaleProbe_.reset();
    hostStaleProbeTimer_ = 0.0f;
    tableUi.releaseCaches();
    if (!focusedStakesId_.empty()) {
        const std::string tid = focusedStakesId_;
        const std::string key = focus;
        if (s.onlineWriter) {
            auto body = json::Value::object();
            body.set("op", "leave");
            body.set("tableId", tid);
            auto req = json::Value::object();
            req.set("pokerStakes", std::move(body));
            const auto rep = s.onlineWriter(std::move(req));
            syncWalletFields(s, rep);
            const std::string tStatus = rep["tableStatus"].str().empty() ? rep["status"].str() : rep["tableStatus"].str();
            const std::string errCode = rep["error"].str();
            const int humansLeft = rep["game"].isObject() ? static_cast<int>(rep["game"]["humanCount"].asInt(-1)) : -1;
            if (tStatus == "closed" || tStatus == "halted" || errCode == "table_closed" ||
                errCode == "table_not_found" || humansLeft == 0) {
                rememberClosedStakesId(tid);
                stakesTables_.erase(key);
            }
            const int ret = static_cast<int>(rep["returnedChips"].asInt());
            if (ret > 0) {
                s.showToast(loftFormatText("%1 fichas devolvidas à carteira.", formatNumberDots(ret)));
            }
        }
        focusedStakesId_.clear();
    } else if (s.localRoomRole()) {
        request(focus, "leave", 0);
    } else if (auto it = tables.find(focus); it != tables.end()) {
        it->second.leave(0);
    }
    focus.clear();
    playing = false;
    revision = -1;
    overlay_ = OverlayKind::None;
    tableUi.clearCasualView();
}

void cards::PokerObjects::rememberClosedStakesId(const std::string& tableId) {
    if (tableId.empty()) return;
    if (closedStakesIds_.size() > 64) closedStakesIds_.clear();
    closedStakesIds_.insert(tableId);
}

void cards::PokerObjects::forceCloseSingleStakes(LoftScreen& s, const std::string& tableId, const char* reason) {
    if (tableId.empty() || !s.onlineWriter) return;
    rememberClosedStakesId(tableId);
    auto body = json::Value::object();
    body.set("op", "force_close");
    body.set("tableId", tableId);
    body.set("reason", reason ? reason : "forced_close");
    auto req = json::Value::object();
    req.set("pokerStakes", std::move(body));
    const auto rep = s.onlineWriter(std::move(req));
    syncWalletFields(s, rep);
}

void cards::PokerObjects::notifyRoomExit(LoftScreen& s) {
    pendingStakesPoll_.reset();
    hostStaleProbe_.reset();
    hostStaleProbeTimer_ = 0.0f;
    if (!focusedStakesId_.empty() && s.onlineWriter) {
        auto body = json::Value::object();
        body.set("op", "disconnect");
        body.set("tableId", focusedStakesId_);
        auto req = json::Value::object();
        req.set("pokerStakes", std::move(body));
        const auto rep = s.onlineWriter(std::move(req));
        syncWalletFields(s, rep);
    }
    focusedStakesId_.clear();
    focus.clear();
    playing = false;
    overlay_ = OverlayKind::None;
    tableUi.clearCasualView();
}

void cards::PokerObjects::forceCloseAllStakes(LoftScreen& s, const char* reason) {
    pendingStakesPoll_.reset();
    hostStaleProbe_.reset();
    hostStaleProbeTimer_ = 0.0f;
    if (!s.localRoomRole()) {
        for (const auto& [key, meta] : stakesTables_) {
            forceCloseSingleStakes(s, meta.tableId, reason);
        }
    } else if (!focusedStakesId_.empty() && s.onlineWriter) {
        auto body = json::Value::object();
        body.set("op", "disconnect");
        body.set("tableId", focusedStakesId_);
        auto req = json::Value::object();
        req.set("pokerStakes", std::move(body));
        const auto rep = s.onlineWriter(std::move(req));
        syncWalletFields(s, rep);
    }
    stakesTables_.clear();
    focusedStakesId_.clear();
}

void cards::PokerObjects::drainPendingStakesPoll(LoftScreen& s) {
    if (!pendingStakesPoll_ || !pendingStakesPoll_->done.load(std::memory_order_acquire)) return;
    auto st = std::move(pendingStakesPoll_);
    if (st->tableId != focusedStakesId_ || st->key != focus) return;
    if (st->reply.isObject() && st->reply["game"].isObject()) {
        stakesPollErrorStreak_ = 0;
        stakesPollInterval_ = util::jitteredSec(0.85f);
        applyStakesReply(s, focus, st->reply);
    } else if (st->reply.isNull() || st->reply.has("error")) {
        stakesPollErrorStreak_ = std::min(stakesPollErrorStreak_ + 1, 5);
        const int http = static_cast<int>(st->reply["httpStatus"].asInt(0));
        const int retryAfter = static_cast<int>(st->reply["retryAfterSec"].asInt(0));
        const uint64_t backoffMs = util::errorBackoffMs(
            stakesPollErrorStreak_, 1500ULL, 20000ULL, http, retryAfter);
        stakesPollInterval_ = static_cast<float>(util::jitteredMs(backoffMs)) * 0.001f;
    }
}

void cards::PokerObjects::pollFocusedStakes(LoftScreen& s) {
    if (focusedStakesId_.empty() || focus.empty()) return;
    if (pendingStakesPoll_) return; // At most one async poll in flight
    auto body = json::Value::object();
    body.set("op", "state");
    body.set("tableId", focusedStakesId_);
    auto req = json::Value::object();
    req.set("pokerStakes", std::move(body));
    if (s.kartSettlementWriter) {
        auto st = std::make_shared<StakesPollState>();
        st->key = focus;
        st->tableId = focusedStakesId_;
        pendingStakesPoll_ = st;
        try {
            std::thread([st, writer = s.kartSettlementWriter, r = std::move(req)]() mutable {
                try {
                    st->reply = writer(std::move(r));
                } catch (...) {
                }
                st->done.store(true, std::memory_order_release);
            }).detach();
            return;
        } catch (const std::system_error&) {
            pendingStakesPoll_.reset();
    hostStaleProbe_.reset();
    hostStaleProbeTimer_ = 0.0f;
        }
    }
    if (!s.onlineWriter) return;
    const auto rep = s.onlineWriter(std::move(req));
    if (rep.isObject() && rep["game"].isObject()) {
        applyStakesReply(s, focus, rep);
    }
}

void cards::PokerObjects::disconnect(int role) {
    ack[role] = 0;
    for (auto& [key, t] : tables) t.disconnect(role);
}

void cards::PokerObjects::tick(LoftScreen& s, float dt) {
    drainPendingStakesPoll(s);
    if (hostStaleProbe_ && hostStaleProbe_->done.load(std::memory_order_acquire)) {
        auto st = std::move(hostStaleProbe_);
        const auto& rep = st->reply;
        if (rep.isObject()) {
            const std::string err = rep["error"].str();
            const std::string status = rep["status"].str();
            if (err == "table_not_found" || err == "table_closed" || status == "closed" || status == "halted") {
                hostStaleErrorStreak_ = 0;
                hostStaleProbeInterval_ = util::jitteredSec(3.5f);
                rememberClosedStakesId(st->tableId);
                if (auto it = stakesTables_.find(st->key); it != stakesTables_.end() && it->second.tableId == st->tableId) {
                    stakesTables_.erase(it);
                }
                s.secondaryDirty_ = true;
            } else if (!err.empty()) {
                hostStaleErrorStreak_ = std::min(hostStaleErrorStreak_ + 1, 5);
                const int http = static_cast<int>(rep["httpStatus"].asInt(0));
                const int retryAfter = static_cast<int>(rep["retryAfterSec"].asInt(0));
                const uint64_t backoffMs = util::errorBackoffMs(
                    hostStaleErrorStreak_, 3500ULL, 60000ULL, http, retryAfter);
                hostStaleProbeInterval_ = static_cast<float>(util::jitteredMs(backoffMs)) * 0.001f;
            } else {
                hostStaleErrorStreak_ = 0;
                hostStaleProbeInterval_ = util::jitteredSec(3.5f);
            }
        } else {
            hostStaleErrorStreak_ = std::min(hostStaleErrorStreak_ + 1, 5);
            const uint64_t backoffMs = util::errorBackoffMs(hostStaleErrorStreak_, 3500ULL, 60000ULL, 0, 0);
            hostStaleProbeInterval_ = static_cast<float>(util::jitteredMs(backoffMs)) * 0.001f;
        }
    }
    if (!focusedStakesId_.empty() && dt > 0.0f) {
        stakesPollTimer_ += dt;
        if (stakesPollTimer_ >= stakesPollInterval_) {
            stakesPollTimer_ = 0.0f;
            if (stakesPollErrorStreak_ == 0) stakesPollInterval_ = util::jitteredSec(0.85f);
            pollFocusedStakes(s);
        }
    } else if (!stakesTables_.empty() && !hostStaleProbe_ && dt > 0.0f && s.onlineAccount_ && s.kartSettlementWriter) {
        hostStaleProbeTimer_ += dt;
        if (hostStaleProbeTimer_ >= hostStaleProbeInterval_) {
            hostStaleProbeTimer_ = 0.0f;
            if (hostStaleErrorStreak_ == 0) hostStaleProbeInterval_ = util::jitteredSec(3.5f);
            const auto& first = *stakesTables_.begin();
            if (!first.second.tableId.empty()) {
                auto st = std::make_shared<StakesPollState>();
                st->key = first.first;
                st->tableId = first.second.tableId;
                hostStaleProbe_ = st;
                auto body = json::Value::object();
                body.set("op", "state");
                body.set("tableId", first.second.tableId);
                auto req = json::Value::object();
                req.set("pokerStakes", std::move(body));
                try {
                    std::thread([st, writer = s.kartSettlementWriter, r = std::move(req)]() mutable {
                        try {
                            st->reply = writer(std::move(r));
                        } catch (...) {
                        }
                        st->done.store(true, std::memory_order_release);
                    }).detach();
                } catch (const std::system_error&) {
                    hostStaleProbe_.reset();
                }
            }
        }
    }
    if (s.localRoomRole()) {
        if (pending["op"].str() == "join" && pending["value"].asInt() >= 0 &&
            (s.mode() != LoftScreen::Mode::Explore ||
             s.tablePosition(s.localRoomRole(), pending["key"].str()) != pending["value"].asInt()))
            request(pending["key"].str(), "leave", 0);
        return;
    }
    // Check if any placed game_poker table with an active Stakes match was removed by host
    const auto& items = s.map_.placedItems();
    for (auto it = stakesTables_.begin(); it != stakesTables_.end();) {
        const std::string key = it->first;
        const bool removed = !key.empty() && std::none_of(items.begin(), items.end(), [&](const auto& item) {
            return item.catalogId == "game_poker" && roomObjectKey(item) == key;
        });
        if (removed) {
            const std::string tid = it->second.tableId;
            it = stakesTables_.erase(it);
            if (key == focus) {
                focusedStakesId_.clear();
                focus.clear();
                playing = false;
                tableUi.clearCasualView();
                s.setMode(LoftScreen::Mode::Explore);
            }
            forceCloseSingleStakes(s, tid, "table_removed");
        } else {
            ++it;
        }
    }
    for (auto it = tables.begin(); it != tables.end();) {
        const std::string key = it->first;
        auto& t = it->second;
        const bool removed = std::none_of(items.begin(), items.end(), [&](const auto& item) {
            return item.catalogId == "game_poker" && roomObjectKey(item) == key;
        });
        if (!removed) {
            for (int r = 0; r < 10; ++r)
                if (t.seat(r) >= 0 && s.tablePosition(r, key) != t.seat(r)) t.leave(r);
            t.tick(dt);
        }
        if (key == focus && focusedStakesId_.empty()) {
            if (removed || t.closed() || t.seat(0) == -2) s.setMode(LoftScreen::Mode::Explore);
            else if (revision != t.revision) display(s, key, t.revision, t.view(0));
        }
        if (removed || t.closed()) it = tables.erase(it);
        else ++it;
    }
}

json::Value cards::PokerObjects::message(int role) const {
    if (!role) {
        if (!pending.isNull()) return pending;
        auto msg = json::Value::object();
        bool hasData = false;
        // Guest shares any locally-created stakes table key/id with host
        if (!stakesTables_.empty()) {
            auto st = json::Value::array();
            for (const auto& [k, m] : stakesTables_) {
                if (!m.ownedLocally) continue;
                auto row = json::Value::array();
                row.push(k);
                row.push(m.tableId);
                st.push(std::move(row));
            }
            if (!st.items().empty()) {
                msg.set("stakes", std::move(st));
                hasData = true;
            }
        }
        if (!closedStakesIds_.empty()) {
            auto closed = json::Value::array();
            for (const auto& tid : closedStakesIds_) closed.push(tid);
            msg.set("closedStakes", std::move(closed));
            hasData = true;
        }
        return hasData ? msg : pending;
    }
    auto msg = json::Value::object(), list = json::Value::array();
    msg.set("ack", ack[role]);
    for (const auto& [key, t] : tables) {
        if (t.closed()) continue;
        if (!t.over()) {
            auto row = json::Value::array();
            row.push(key);
            for (int i = 0; i < 4; ++i) {
                row.push(t.owner(i));
                row.push(t.owner(i) == -1 ? std::string{} : t.label(i));
                row.push(t.eliminated(i));
            }
            list.push(std::move(row));
        }
        if (t.seat(role) != -2) {
            msg.set("key", key);
            msg.set("rev", t.revision);
            msg.set("state", t.view(role));
        }
    }
    msg.set("tables", std::move(list));
    auto st = json::Value::array();
    for (const auto& [k, m] : stakesTables_) {
        auto row = json::Value::array();
        row.push(k);
        row.push(m.tableId);
        st.push(std::move(row));
    }
    msg.set("stakes", std::move(st));
    if (!closedStakesIds_.empty()) {
        auto closed = json::Value::array();
        for (const auto& tid : closedStakesIds_) closed.push(tid);
        msg.set("closedStakes", std::move(closed));
    }
    return msg;
}

void cards::PokerObjects::receive(LoftScreen& s, const json::Value& msg, int role, int64_t packet) {
    if (!msg.isObject()) return;
    const auto key = msg["key"].str();
    if (key.size() > 256) return;
    if (role) {
        if (msg["closedStakes"].isArray()) {
            for (const auto& c : msg["closedStakes"].items()) {
                const auto tid = c.str();
                if (tid.empty() || tid.size() > 64) continue;
                rememberClosedStakesId(tid);
                for (auto it = stakesTables_.begin(); it != stakesTables_.end();) {
                    if (it->second.tableId == tid) it = stakesTables_.erase(it);
                    else ++it;
                }
            }
        }
        // Accept stakes table announcements from visitors (ignore already-closed table IDs)
        if (msg["closedStakes"].isArray()) {
        for (const auto& c : msg["closedStakes"].items()) {
            const auto tid = c.str();
            if (tid.empty() || tid.size() > 64) continue;
            rememberClosedStakesId(tid);
        }
    }
    if (msg["stakes"].isArray()) {
            for (const auto& row : msg["stakes"].items()) {
                if (row.items().size() != 2) continue;
                const auto sk = row[0].str();
                const auto tid = row[1].str();
                if (!sk.empty() && sk.size() <= 128 && !tid.empty() && tid.size() <= 64 && !closedStakesIds_.count(tid)) {
                    stakesTables_[sk].tableId = tid;
                }
            }
        }
        auto seq = msg["seq"].asInt();
        if (seq <= ack[role] || !s.roomPeer(role)) return;
        auto op = msg["op"].str();
        auto value = msg["value"].asInt(-2);
        if (op == "join" && value >= -1 && value < 4) {
            if (value >= 0 && s.tablePosition(role, key) != value) return;
            const auto& items = s.map_.placedItems();
            if (std::any_of(items.begin(), items.end(), [&](const auto& item) {
                return item.catalogId == "game_poker" && roomObjectKey(item) == key;
            })) join(s, key, role, int(value));
        } else if (auto it = tables.find(key); it != tables.end()) {
            auto& t = it->second;
            if (op == "leave") t.leave(role);
            auto amount = msg["amount"].asInt();
            if (op == "move" && t.seat(role) >= 0 && t.seat(role) == s.tablePosition(role, key) &&
                (msg["rev"].asInt() == t.revision || (value == int(PokerActionType::NextHand) &&
                 msg["hand"].asInt() == t.hand())) && value >= 0 && value <= int(PokerActionType::NextHand) &&
                amount >= 0 && amount <= 4000) t.act(role, {PokerActionType(value), int(amount)});
        }
        ack[role] = seq;
        return;
    }
    if (packet <= received || !msg["tables"].isArray() || msg["tables"].items().size() > 10) return;
    received = packet;
    remote.clear();
    for (const auto& row : msg["tables"].items()) {
        if (row.items().size() != 13 || row[0].str().size() > 256) continue;
        auto& info = remote[row[0].str()];
        for (int i = 0; i < 4; ++i) {
            info.owner[i] = int(row[1 + i * 3].asInt(-1));
            info.names[i] = row[2 + i * 3].str();
            info.eliminated[i] = row[3 + i * 3].asBool();
        }
    }
    if (msg["closedStakes"].isArray()) {
        for (const auto& c : msg["closedStakes"].items()) {
            const auto tid = c.str();
            if (tid.empty() || tid.size() > 64) continue;
            rememberClosedStakesId(tid);
        }
    }
    if (msg["stakes"].isArray()) {
        std::map<std::string, StakesMeta> synced;
        for (const auto& row : msg["stakes"].items()) {
            if (row.items().size() != 2) continue;
            const auto sk = row[0].str();
            const auto tid = row[1].str();
            if (!sk.empty() && sk.size() <= 128 && !tid.empty() && tid.size() <= 64 && !closedStakesIds_.count(tid)) {
                synced[sk] = StakesMeta{tid, stakesTables_.count(sk) && stakesTables_[sk].ownedLocally};
            }
        }
        // Preserve locally owned stakes table until host echoes it back
        for (const auto& [sk, meta] : stakesTables_) {
            if (meta.ownedLocally && !synced.count(sk)) synced[sk] = meta;
        }
        stakesTables_ = std::move(synced);
    }
    if (!focusedStakesId_.empty()) return; // Stakes view is owned by API, not P2P
    if (msg["ack"].asInt() < sent) return;
    bool joining = pending["op"].str() == "join";
    pending = {};
    if (key.empty()) {
        if (focused()) s.setMode(LoftScreen::Mode::Explore);
        if (joining) s.showToast(loftText("Lugar indisponível. Volte ao seu lugar."));
    } else if (key == focus || (joining && s.mode() == LoftScreen::Mode::Explore)) {
        display(s, key, msg["rev"].asInt(), msg["state"]);
    } else request(key, "leave", 0);
}

void cards::PokerObjects::resetRoom() {
    tables.clear();
    remote.clear();
    stakesTables_.clear();
    closedStakesIds_.clear();
    pendingStakesPoll_.reset();
    hostStaleProbe_.reset();
    hostStaleProbeTimer_ = 0.0f;
    ack.fill(0);
    pending = {};
    sent = received = 0;
    focus.clear();
    focusedStakesId_.clear();
    playing = false;
    revision = -1;
    overlay_ = OverlayKind::None;
    tableUi.clearCasualView();
}

// ============================================================================
// Wallet Conversions & Stakes Overlays (Self-contained in PokerObjects)
// ============================================================================

void cards::PokerObjects::openWalletModal(LoftScreen& s, OverlayKind returnTo) {
    if (!s.onlineAccount_ || !s.onlineWriter) {
        s.showToast(loftText("Carteira de fichas disponível apenas online."));
        return;
    }
    walletReturnOverlay_ = returnTo;
    convertToGold_ = false;
    convertGoldUnits_ = 1;
    overlay_ = OverlayKind::WalletConvert;
    overlayFocus_ = 0;
    // Refresh latest balance & history from server
    auto body = json::Value::object();
    body.set("op", "status");
    auto req = json::Value::object();
    req.set("pokerWallet", std::move(body));
    const auto rep = s.onlineWriter(std::move(req));
    if (rep.isObject() && !rep.has("error")) syncWalletFields(s, rep);
    s.secondaryDirty_ = true;
}

void cards::PokerObjects::closeOverlay() {
    if (overlay_ == OverlayKind::WalletConvert && walletReturnOverlay_ != OverlayKind::None) {
        overlay_ = std::exchange(walletReturnOverlay_, OverlayKind::None);
        overlayFocus_ = 0;
        return;
    }
    overlay_ = OverlayKind::None;
    walletReturnOverlay_ = OverlayKind::None;
    overlayFocus_ = 0;
}

bool cards::PokerObjects::convertGoldToChips(LoftScreen& s, int goldAmount) {
    if (!s.onlineAccount_ || !s.onlineWriter || goldAmount <= 0 || stakesRequestBusy_) return false;
    stakesRequestBusy_ = true;
    struct BusyReset { bool& b; ~BusyReset() { b = false; } } guard{stakesRequestBusy_};
    auto body = json::Value::object();
    body.set("op", "buy_chips");
    body.set("gold", goldAmount);
    auto req = json::Value::object();
    req.set("pokerWallet", std::move(body));
    const auto rep = s.onlineWriter(std::move(req));
    if (!rep.isObject() || rep.has("error")) {
        s.showToast(pokerApiErrorToast(rep["error"].str()));
        return false;
    }
    syncWalletFields(s, rep);
    const int maxAfter = convertToGold_ ? (walletChips_ / 1000) : std::max(0, s.displayedGold());
    convertGoldUnits_ = std::clamp(convertGoldUnits_, 1, std::max(1, maxAfter));
    s.showToast(loftFormatText("Convertido: +%1 fichas de Poker!", formatNumberDots(goldAmount * 1000)));
    return true;
}

bool cards::PokerObjects::redeemChipsToGold(LoftScreen& s, int chipsAmount) {
    if (!s.onlineAccount_ || !s.onlineWriter || chipsAmount < 1000 || stakesRequestBusy_) return false;
    stakesRequestBusy_ = true;
    struct BusyReset { bool& b; ~BusyReset() { b = false; } } guard{stakesRequestBusy_};
    auto body = json::Value::object();
    body.set("op", "redeem_chips");
    body.set("chips", chipsAmount);
    auto req = json::Value::object();
    req.set("pokerWallet", std::move(body));
    const auto rep = s.onlineWriter(std::move(req));
    if (!rep.isObject() || rep.has("error")) {
        s.showToast(pokerApiErrorToast(rep["error"].str()));
        return false;
    }
    syncWalletFields(s, rep);
    const int maxAfter = convertToGold_ ? (walletChips_ / 1000) : std::max(0, s.displayedGold());
    convertGoldUnits_ = std::clamp(convertGoldUnits_, 1, std::max(1, maxAfter));
    const int goldGot = static_cast<int>(rep["convertedGold"].asInt(chipsAmount / 1000));
    s.showToast(loftFormatText("Resgatado: +%1 PSBox Gold!", formatNumberDots(goldGot)));
    return true;
}

bool cards::PokerObjects::submitCreateOrJoinStakes(LoftScreen& s) {
    if (!s.onlineAccount_ || !s.onlineWriter || setupKey_.empty() || stakesRequestBusy_) return false;
    stakesRequestBusy_ = true;
    struct BusyReset { bool& b; ~BusyReset() { b = false; } } guard{stakesRequestBusy_};
    if (buyInChips_ < 1000) {
        s.showToast(loftText("Buy-in mínimo: 1.000 fichas."));
        return false;
    }
    if (buyInChips_ > walletChips_) {
        s.showToast(loftText("Fichas insuficientes na carteira."));
        return false;
    }
    auto body = json::Value::object();
    body.set("op", setupJoiningExisting_ ? "join" : "create");
    if (setupJoiningExisting_) {
        body.set("tableId", stakesTableId(setupKey_));
    }
    body.set("roomKey", roomKeyFor(s));
    body.set("objectKey", setupKey_);
    body.set("seat", setupSeat_);
    body.set("buyIn", buyInChips_);
    body.set("gamertag", s.map_.wallet().gamertag.empty() ? loftText("Jogador") : s.map_.wallet().gamertag);
    body.set("look", pokerAvatarLook(s.map_.avatarConfig()));
    auto req = json::Value::object();
    req.set("pokerStakes", std::move(body));
    const auto rep = s.onlineWriter(std::move(req));
    if (!rep.isObject() || rep.has("error") || !rep["game"].isObject()) {
        const std::string err = rep.isObject() ? rep["error"].str() : std::string{};
        if (err == "table_closed" || err == "table_not_found") {
            rememberClosedStakesId(stakesTableId(setupKey_));
            stakesTables_.erase(setupKey_);
            overlay_ = OverlayKind::None;
        }
        s.showToast(pokerApiErrorToast(err));
        return false;
    }
    stakesTables_[setupKey_] = StakesMeta{rep["tableId"].str(), true};
    overlay_ = OverlayKind::None;
    applyStakesReply(s, setupKey_, rep);
    return true;
}

bool cards::PokerObjects::submitRebuyStakes(LoftScreen& s) {
    if (!s.onlineAccount_ || !s.onlineWriter || focusedStakesId_.empty() || stakesRequestBusy_) return false;
    stakesRequestBusy_ = true;
    struct BusyReset { bool& b; ~BusyReset() { b = false; } } guard{stakesRequestBusy_};
    if (buyInChips_ < 1000 || buyInChips_ > walletChips_) {
        s.showToast(loftText("Fichas insuficientes na carteira."));
        return false;
    }
    auto body = json::Value::object();
    body.set("op", "rebuy");
    body.set("tableId", focusedStakesId_);
    body.set("amount", buyInChips_);
    auto req = json::Value::object();
    req.set("pokerStakes", std::move(body));
    const auto rep = s.onlineWriter(std::move(req));
    if (!rep.isObject() || rep.has("error")) {
        s.showToast(pokerApiErrorToast(rep["error"].str()));
        return false;
    }
    overlay_ = OverlayKind::None;
    applyStakesReply(s, focus, rep);
    s.showToast(loftFormatText("Recompra de %1 fichas entrará na próxima mão.", formatNumberDots(buyInChips_)));
    return true;
}

void cards::PokerObjects::handleOverlayInput(LoftScreen& s, const ui::NavInput& nav) {
    if (overlay_ == OverlayKind::None) return;
    if (nav.back || nav.esc) {
        closeOverlay();
        s.secondaryDirty_ = true;
        return;
    }
    if (overlay_ == OverlayKind::ModeSelect) {
        // 0 = Casual, 1 = Com apostas, 2 = Cancelar
        if (nav.left || nav.up) overlayFocus_ = (overlayFocus_ + 2) % 3;
        else if (nav.right || nav.down) overlayFocus_ = (overlayFocus_ + 1) % 3;
        else if (nav.accept) {
            if (overlayFocus_ == 0) {
                const std::string key = setupKey_;
                const int seat = setupSeat_;
                overlay_ = OverlayKind::None;
                startCasualAt(s, key, seat);
            } else if (overlayFocus_ == 1) {
                buyInChips_ = std::max(1000, std::min(walletChips_, 1000));
                overlay_ = OverlayKind::BuyIn;
                overlayFocus_ = 0;
            } else {
                overlay_ = OverlayKind::None;
            }
        }
        s.secondaryDirty_ = true;
        return;
    }
    if (overlay_ == OverlayKind::WalletConvert) {
        // 0=Toggle direction, 1=Amount (-/+ via left/right), 2=Max, 3=Confirm, 4=Close
        const int maxGold = convertToGold_ ? (walletChips_ / 1000) : std::max(0, s.displayedGold());
        if (nav.up) overlayFocus_ = (overlayFocus_ + 4) % 5;
        else if (nav.down) overlayFocus_ = (overlayFocus_ + 1) % 5;
        else if (nav.left || nav.right) {
            if (overlayFocus_ == 0) {
                convertToGold_ = !convertToGold_;
                convertGoldUnits_ = 1;
            } else if (overlayFocus_ == 1) {
                const int step = (nav.l1 || nav.r1) ? 10 : 1;
                convertGoldUnits_ = std::clamp(convertGoldUnits_ + (nav.right ? step : -step), 1, std::max(1, maxGold));
            }
        } else if (nav.accept) {
            if (overlayFocus_ == 0) {
                convertToGold_ = !convertToGold_;
                convertGoldUnits_ = 1;
            } else if (overlayFocus_ == 2) {
                convertGoldUnits_ = std::max(1, maxGold);
            } else if (overlayFocus_ == 3) {
                if (maxGold > 0) {
                    if (convertToGold_) redeemChipsToGold(s, convertGoldUnits_ * 1000);
                    else convertGoldToChips(s, convertGoldUnits_);
                }
            } else if (overlayFocus_ == 4) {
                closeOverlay();
            }
        }
        s.secondaryDirty_ = true;
        return;
    }
    // OverlayKind::BuyIn or OverlayKind::Rebuy
    // 0=Amount (-/+ via left/right), 1=Tudo, 2=Converter Gold, 3=Confirmar, 4=Cancelar
    const int maxBuy = std::max(1000, walletChips_);
    if (nav.up) overlayFocus_ = (overlayFocus_ + 4) % 5;
    else if (nav.down) overlayFocus_ = (overlayFocus_ + 1) % 5;
    else if (nav.left || nav.right) {
        if (overlayFocus_ == 0) {
            const int step = (nav.l1 || nav.r1) ? 5000 : 1000;
            buyInChips_ = std::clamp(buyInChips_ + (nav.right ? step : -step), 1000, maxBuy);
        }
    } else if (nav.accept) {
        if (overlayFocus_ == 1) {
            buyInChips_ = maxBuy;
        } else if (overlayFocus_ == 2) {
            openWalletModal(s, overlay_);
        } else if (overlayFocus_ == 3) {
            if (overlay_ == OverlayKind::Rebuy) submitRebuyStakes(s);
            else submitCreateOrJoinStakes(s);
        } else if (overlayFocus_ == 4) {
            closeOverlay();
        }
    }
    s.secondaryDirty_ = true;
}

namespace {

struct PokerOverlayLayout {
    bool compact = false;
    ui::Rect panel{};
    ui::Rect inner{};
    int pad = 28;
    // ModeSelect
    ui::Rect casualCard{};
    ui::Rect stakesCard{};
    ui::Rect modeCancelBtn{};
    // WalletConvert
    ui::Rect tabBuy{};
    ui::Rect tabRed{};
    ui::Rect wMinus10{};
    ui::Rect wMinus1{};
    ui::Rect wQtyBox{};
    ui::Rect wPlus1{};
    ui::Rect wPlus10{};
    ui::Rect wMaxBtn{};
    ui::Rect wLedger{};
    // BuyIn / Rebuy
    ui::Rect bMinus5k{};
    ui::Rect bMinus1k{};
    ui::Rect bValBox{};
    ui::Rect bPlus1k{};
    ui::Rect bPlus5k{};
    ui::Rect bAllBtn{};
    ui::Rect bConvBtn{};
    // Shared bottom action pair
    ui::Rect confirmBtn{};
    ui::Rect cancelBtn{};
};

PokerOverlayLayout computePokerOverlayLayout(int cw, int ch, bool isModeSelect) {
    PokerOverlayLayout L{};
    L.compact = (cw < 760 || ch < 540);
    const int pw = isModeSelect ? std::min(900, cw - 36) : std::min(820, cw - 36);
    const int ph = isModeSelect ? std::min(580, ch - 44) : std::min(570, ch - 44);
    L.panel = {(cw - pw) / 2, (ch - ph) / 2, pw, ph};
    const int frameInset = L.compact ? 10 : 14;
    L.inner = {L.panel.x + frameInset, L.panel.y + frameInset, pw - 2 * frameInset, ph - 2 * frameInset};
    L.pad = L.compact ? 18 : 28;

    const int contentX = L.inner.x + L.pad;
    const int contentW = L.inner.w - 2 * L.pad;
    const int btnH = L.compact ? 44 : 52;
    const int footerY = L.inner.y + L.inner.h - btnH - (L.compact ? 14 : 22);
    const int halfGap = L.compact ? 12 : 16;
    const int halfW = (contentW - halfGap) / 2;

    // ModeSelect
    const int cardTop = L.inner.y + (L.compact ? 84 : 112);
    const int cardH = std::max(180, footerY - cardTop - (L.compact ? 16 : 24));
    const int cardGap = L.compact ? 14 : 22;
    const int cardW = (contentW - cardGap) / 2;
    L.casualCard = {contentX, cardTop, cardW, cardH};
    L.stakesCard = {contentX + cardW + cardGap, cardTop, cardW, cardH};
    const int cancelW = std::min(260, contentW);
    L.modeCancelBtn = {L.inner.x + (L.inner.w - cancelW) / 2, footerY, cancelW, btnH};

    // Shared footer pair
    L.confirmBtn = {contentX, footerY, halfW, btnH};
    L.cancelBtn = {contentX + halfW + halfGap, footerY, halfW, btnH};

    // WalletConvert responsive row
    const int tabY = L.inner.y + (L.compact ? 136 : 178);
    const int tabH = L.compact ? 40 : 46;
    L.tabBuy = {contentX, tabY, halfW, tabH};
    L.tabRed = {contentX + halfW + halfGap, tabY, halfW, tabH};

    const int wRowY = tabY + tabH + (L.compact ? 12 : 18);
    const int stepH = L.compact ? 42 : 48;
    const int sGap = L.compact ? 6 : 8;
    const int sWide = L.compact ? 54 : 68;
    const int sNarrow = L.compact ? 46 : 58;
    const int sMax = L.compact ? 64 : 80;
    const int wBoxW = std::max(100, contentW - (sWide * 2 + sNarrow * 2 + sMax + sGap * 5));
    int wx = contentX;
    L.wMinus10 = {wx, wRowY, sWide, stepH}; wx += sWide + sGap;
    L.wMinus1 = {wx, wRowY, sNarrow, stepH}; wx += sNarrow + sGap;
    L.wQtyBox = {wx, wRowY, wBoxW, stepH}; wx += wBoxW + sGap;
    L.wPlus1 = {wx, wRowY, sNarrow, stepH}; wx += sNarrow + sGap;
    L.wPlus10 = {wx, wRowY, sWide, stepH}; wx += sWide + sGap;
    L.wMaxBtn = {wx, wRowY, sMax, stepH};

    const int ledgerTop = wRowY + stepH + (L.compact ? 14 : 20);
    const int ledgerH = std::max(90, footerY - ledgerTop - (L.compact ? 14 : 18));
    L.wLedger = {contentX, ledgerTop, contentW, ledgerH};

    // BuyIn / Rebuy responsive row
    const int bRowY = L.inner.y + (L.compact ? 156 : 202);
    const int bBoxH = L.compact ? 70 : 88;
    const int bBtnW = L.compact ? 56 : 74;
    const int bAllW = L.compact ? 68 : 88;
    const int bGap = L.compact ? 6 : 8;
    const int bValW = std::max(120, contentW - (bBtnW * 4 + bAllW + bGap * 5));
    int bx = contentX;
    const int bBtnY = bRowY + (bBoxH - stepH) / 2;
    L.bMinus5k = {bx, bBtnY, bBtnW, stepH}; bx += bBtnW + bGap;
    L.bMinus1k = {bx, bBtnY, bBtnW, stepH}; bx += bBtnW + bGap;
    L.bValBox = {bx, bRowY, bValW, bBoxH}; bx += bValW + bGap;
    L.bPlus1k = {bx, bBtnY, bBtnW, stepH}; bx += bBtnW + bGap;
    L.bPlus5k = {bx, bBtnY, bBtnW, stepH}; bx += bBtnW + bGap;
    L.bAllBtn = {bx, bBtnY, bAllW, stepH};

    const int convY = bRowY + bBoxH + (L.compact ? 22 : 34);
    L.bConvBtn = {contentX, convY, contentW, L.compact ? 44 : 52};

    return L;
}

void drawPokerSalonFrame(ui::Canvas& canvas, const PokerOverlayLayout& L) {
    constexpr ui::Color kBrass = ui::rgba(225, 179, 91, 225);
    constexpr ui::Color kBrassSoft = ui::rgba(225, 179, 91, 130);
    const int rad = L.compact ? 18 : 24;
    const int innerRad = L.compact ? 12 : 16;
    canvas.fillRect({L.panel.x, L.panel.y + 10, L.panel.w, L.panel.h}, ui::rgba(0, 0, 0, 185), rad);
    if (auto wood = cards::getCardAssetScaled("poker/table_backdrop.png", L.panel.w, L.panel.h)) {
        canvas.drawImage(*wood, L.panel.x, L.panel.y, 255, rad);
    } else {
        canvas.fillRect(L.panel, ui::rgba(62, 34, 21), rad);
    }
    canvas.fillRect(L.panel, ui::rgba(14, 7, 4, 88), rad);
    canvas.strokeRect(L.panel, kBrass, 2, rad);

    if (auto felt = cards::getCardAssetScaled("poker/felt_mat.png", L.inner.w, L.inner.h)) {
        canvas.drawImage(*felt, L.inner.x, L.inner.y, 255, innerRad);
    } else {
        canvas.fillRect(L.inner, ui::rgba(17, 69, 48), innerRad);
    }
    canvas.fillRect(L.inner, ui::rgba(3, 14, 10, 128), innerRad);
    canvas.strokeRect(L.inner, kBrassSoft, 1, innerRad);
}

void drawPokerSalonBtn(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect r, const std::string& label,
                       bool focused, bool primary = false, int fontSize = 19) {
    constexpr ui::Color kBrightGold = ui::rgba(250, 212, 108);
    constexpr ui::Color kBrassSoft = ui::rgba(225, 179, 91, 115);
    const int rad = r.h >= 46 ? 12 : 10;
    ui::Color fill = primary
        ? (focused ? ui::rgba(18, 92, 60, 245) : ui::rgba(14, 62, 42, 232))
        : (focused ? ui::rgba(82, 52, 18, 245) : ui::rgba(16, 22, 20, 224));
    ui::Color border = focused ? kBrightGold : (primary ? ui::rgba(74, 202, 142, 170) : kBrassSoft);
    ui::Color textCol = focused ? ui::rgba(255, 244, 210) : ui::rgba(244, 236, 220);

    canvas.fillRect({r.x, r.y + 3, r.w, r.h}, ui::rgba(0, 0, 0, 110), rad);
    canvas.fillRect(r, fill, rad);
    if (focused) {
        canvas.fillRect({r.x + 2, r.y + 2, std::max(1, r.w - 4), std::max(2, r.h / 4)}, ui::rgba(255, 240, 195, 36), rad);
    }
    canvas.strokeRect(r, border, focused ? 2 : 1, rad);
    const int fs = std::min(fontSize, std::max(13, r.h - 22));
    const int lw = fonts.bold.measure(label, fs);
    fonts.bold.drawTruncated(canvas, label, r.x + std::max(6, (r.w - lw) / 2),
                             fonts.bold.centeredY(r.y, r.h, fs), fs, std::max(12, r.w - 12), textCol);
}

void drawBottomVignette(ui::Canvas& canvas, ui::Rect r, ui::Color tint, int rad) {
    const int gradTop = r.y + (r.h * 52) / 100;
    const int gradH = r.y + r.h - gradTop;
    constexpr int kSteps = 6;
    for (int i = 0; i < kSteps; ++i) {
        const int y0 = gradTop + (gradH * i) / kSteps;
        const int y1 = (i == kSteps - 1) ? (r.y + r.h) : (gradTop + (gradH * (i + 1)) / kSteps);
        const uint8_t alpha = static_cast<uint8_t>(42 + i * 37);
        canvas.fillRect({r.x, y0, r.w, std::max(1, y1 - y0)}, ui::withAlpha(tint, alpha), i == kSteps - 1 ? rad : 0);
    }
}

} // namespace

bool cards::PokerObjects::handleOverlayPointer(LoftScreen& s, int x, int y, bool clicked, int cw, int ch) {
    if (overlay_ == OverlayKind::None) return false;
    const PokerOverlayLayout L = computePokerOverlayLayout(cw, ch, overlay_ == OverlayKind::ModeSelect);
    if (!clicked) {
        int prev = overlayFocus_;
        if (overlay_ == OverlayKind::ModeSelect) {
            if (pointInRect(x, y, L.casualCard)) overlayFocus_ = 0;
            else if (pointInRect(x, y, L.stakesCard)) overlayFocus_ = 1;
            else if (pointInRect(x, y, L.modeCancelBtn)) overlayFocus_ = 2;
        } else if (overlay_ == OverlayKind::WalletConvert) {
            if (pointInRect(x, y, L.tabBuy) || pointInRect(x, y, L.tabRed)) overlayFocus_ = 0;
            else if (pointInRect(x, y, L.wMinus10) || pointInRect(x, y, L.wMinus1) || pointInRect(x, y, L.wQtyBox) ||
                     pointInRect(x, y, L.wPlus1) || pointInRect(x, y, L.wPlus10)) overlayFocus_ = 1;
            else if (pointInRect(x, y, L.wMaxBtn)) overlayFocus_ = 2;
            else if (pointInRect(x, y, L.confirmBtn)) overlayFocus_ = 3;
            else if (pointInRect(x, y, L.cancelBtn)) overlayFocus_ = 4;
        } else {
            if (pointInRect(x, y, L.bMinus5k) || pointInRect(x, y, L.bMinus1k) || pointInRect(x, y, L.bValBox) ||
                pointInRect(x, y, L.bPlus1k) || pointInRect(x, y, L.bPlus5k)) overlayFocus_ = 0;
            else if (pointInRect(x, y, L.bAllBtn)) overlayFocus_ = 1;
            else if (pointInRect(x, y, L.bConvBtn)) overlayFocus_ = 2;
            else if (pointInRect(x, y, L.confirmBtn)) overlayFocus_ = 3;
            else if (pointInRect(x, y, L.cancelBtn)) overlayFocus_ = 4;
        }
        if (overlayFocus_ != prev) s.secondaryDirty_ = true;
        return true;
    }
    if (!pointInRect(x, y, L.panel)) {
        closeOverlay();
        s.secondaryDirty_ = true;
        return true;
    }
    if (overlay_ == OverlayKind::ModeSelect) {
        if (pointInRect(x, y, L.casualCard)) {
            const std::string key = setupKey_;
            const int seat = setupSeat_;
            overlay_ = OverlayKind::None;
            startCasualAt(s, key, seat);
        } else if (pointInRect(x, y, L.stakesCard)) {
            buyInChips_ = std::max(1000, std::min(walletChips_, 1000));
            overlay_ = OverlayKind::BuyIn;
            overlayFocus_ = 0;
        } else if (pointInRect(x, y, L.modeCancelBtn)) {
            closeOverlay();
        }
        s.secondaryDirty_ = true;
        return true;
    }
    if (overlay_ == OverlayKind::WalletConvert) {
        const int maxGold = convertToGold_ ? (walletChips_ / 1000) : std::max(0, s.displayedGold());
        if (pointInRect(x, y, L.tabBuy)) { convertToGold_ = false; convertGoldUnits_ = 1; }
        else if (pointInRect(x, y, L.tabRed)) { convertToGold_ = true; convertGoldUnits_ = 1; }
        else if (pointInRect(x, y, L.wMinus10)) convertGoldUnits_ = std::max(1, convertGoldUnits_ - 10);
        else if (pointInRect(x, y, L.wMinus1)) convertGoldUnits_ = std::max(1, convertGoldUnits_ - 1);
        else if (pointInRect(x, y, L.wPlus1)) convertGoldUnits_ = std::min(std::max(1, maxGold), convertGoldUnits_ + 1);
        else if (pointInRect(x, y, L.wPlus10)) convertGoldUnits_ = std::min(std::max(1, maxGold), convertGoldUnits_ + 10);
        else if (pointInRect(x, y, L.wMaxBtn)) convertGoldUnits_ = std::max(1, maxGold);
        else if (pointInRect(x, y, L.confirmBtn)) {
            if (maxGold > 0) {
                if (convertToGold_) redeemChipsToGold(s, convertGoldUnits_ * 1000);
                else convertGoldToChips(s, convertGoldUnits_);
            }
        } else if (pointInRect(x, y, L.cancelBtn)) {
            closeOverlay();
        }
        s.secondaryDirty_ = true;
        return true;
    }
    // BuyIn / Rebuy
    const int maxBuy = std::max(1000, walletChips_);
    if (pointInRect(x, y, L.bMinus5k)) buyInChips_ = std::max(1000, buyInChips_ - 5000);
    else if (pointInRect(x, y, L.bMinus1k)) buyInChips_ = std::max(1000, buyInChips_ - 1000);
    else if (pointInRect(x, y, L.bPlus1k)) buyInChips_ = std::min(maxBuy, buyInChips_ + 1000);
    else if (pointInRect(x, y, L.bPlus5k)) buyInChips_ = std::min(maxBuy, buyInChips_ + 5000);
    else if (pointInRect(x, y, L.bAllBtn)) buyInChips_ = maxBuy;
    else if (pointInRect(x, y, L.bConvBtn)) openWalletModal(s, overlay_);
    else if (pointInRect(x, y, L.confirmBtn)) {
        if (overlay_ == OverlayKind::Rebuy) submitRebuyStakes(s);
        else submitCreateOrJoinStakes(s);
    } else if (pointInRect(x, y, L.cancelBtn)) {
        closeOverlay();
    }
    s.secondaryDirty_ = true;
    return true;
}

void cards::PokerObjects::renderOverlay(const LoftScreen& s, ui::Canvas& canvas, const ui::Fonts& fonts) const {
    if (overlay_ == OverlayKind::None) return;
    const int cw = canvas.width(), ch = canvas.height();
    canvas.fillRect({0, 0, cw, ch}, ui::rgba(6, 5, 8, 194));

    const bool isModeSelect = (overlay_ == OverlayKind::ModeSelect);
    const PokerOverlayLayout L = computePokerOverlayLayout(cw, ch, isModeSelect);
    drawPokerSalonFrame(canvas, L);

    constexpr ui::Color kBrass = ui::rgba(225, 179, 91);
    constexpr ui::Color kBrightGold = ui::rgba(252, 211, 77);
    constexpr ui::Color kIvory = ui::rgba(255, 245, 226);
    constexpr ui::Color kMutedCream = ui::rgba(218, 210, 194);
    constexpr ui::Color kEmeraldText = ui::rgba(110, 231, 183);

    const int contentX = L.inner.x + L.pad;
    const int contentW = L.inner.w - 2 * L.pad;

    if (overlay_ == OverlayKind::ModeSelect) {
        const std::string title = loftText("Escolher modo de Poker");
        const int tSize = L.compact ? 24 : 32;
        const int tw = fonts.bold.measure(title, tSize);
        const int tY = L.inner.y + (L.compact ? 18 : 26);
        const int tx = L.inner.x + (L.inner.w - tw) / 2;
        fonts.bold.draw(canvas, title, tx, tY, tSize, kBrightGold);
        const int ruleY = tY + tSize / 2 + 2;
        const int ruleGap = 18;
        const int ruleW = std::max(0, tx - contentX - ruleGap);
        if (ruleW > 24) {
            canvas.fillRect({contentX, ruleY, ruleW, 1}, ui::withAlpha(kBrass, 145));
            canvas.fillRect({tx + tw + ruleGap, ruleY, ruleW, 1}, ui::withAlpha(kBrass, 145));
            cards::drawCardSpriteFit(canvas, "poker/dealer_puck.png", {contentX + ruleW - 22, ruleY - 11, 22, 22}, 215);
            cards::drawCardSpriteFit(canvas, "poker/dealer_puck.png", {tx + tw + ruleGap, ruleY - 11, 22, 22}, 215);
        }
        const std::string sub = loftText("O primeiro participante define o modo desta mesa.");
        const int sSize = L.compact ? 15 : 18;
        const int sw = fonts.semibold.measure(sub, sSize);
        fonts.semibold.drawTruncated(canvas, sub, L.inner.x + std::max(L.pad, (L.inner.w - sw) / 2),
                                     tY + tSize + (L.compact ? 8 : 12), sSize, contentW, kMutedCream);

        auto drawModeCard = [&](ui::Rect r, const char* artPath, bool focused, bool stakes) {
            const int cRad = L.compact ? 14 : 18;
            if (focused) {
                canvas.fillRect({r.x - 4, r.y - 2, r.w + 8, r.h + 10}, ui::rgba(0, 0, 0, 175), cRad + 3);
                canvas.strokeRect({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, ui::withAlpha(kBrightGold, 90), 2, cRad + 3);
            } else {
                canvas.fillRect({r.x, r.y + 6, r.w, r.h}, ui::rgba(0, 0, 0, 125), cRad);
            }
            if (auto art = cards::getCardAssetScaled(artPath, r.w, r.h)) {
                canvas.drawImage(*art, r.x, r.y, 255, cRad);
            } else {
                canvas.fillRect(r, stakes ? ui::rgba(62, 24, 24) : ui::rgba(14, 62, 46), cRad);
            }
            drawBottomVignette(canvas, r, stakes ? ui::rgba(28, 10, 6) : ui::rgba(4, 22, 16), cRad);
            if (!focused) {
                canvas.fillRect(r, ui::rgba(4, 10, 8, 86), cRad);
            }
            canvas.strokeRect(r, focused ? kBrightGold : ui::withAlpha(kBrass, 120), focused ? 3 : 1, cRad);

            // Top-left decorative chip/coin balance badge
            const std::string pillTxt = stakes ? formatNumberDots(walletChips_) : std::string("1.000");
            const int pfs = L.compact ? 13 : 15;
            const int pillW = fonts.bold.measure(pillTxt, pfs) + 42;
            const ui::Rect pill{r.x + 14, r.y + 14, std::min(pillW, r.w - 28), L.compact ? 28 : 32};
            canvas.fillRect(pill, stakes ? ui::rgba(46, 22, 12, 228) : ui::rgba(8, 38, 28, 228), pill.h / 2);
            canvas.strokeRect(pill, ui::withAlpha(stakes ? kBrightGold : ui::rgba(110, 231, 183), 185), 1, pill.h / 2);
            cards::drawCardSpriteFit(canvas, stakes ? "poker/chip_red.png" : "poker/chip_green.png",
                                     {pill.x + 9, pill.y + (pill.h - 20) / 2, 20, 20});
            fonts.bold.drawTruncated(canvas, pillTxt, pill.x + 32, fonts.bold.centeredY(pill.y, pill.h, pfs),
                                     pfs, pill.w - 40, stakes ? kBrightGold : kEmeraldText);

            // Bottom title & subtitle
            const int titleSz = L.compact ? 21 : 28;
            const int subSz = L.compact ? 14 : 16;
            const std::string cTitle = loftText(stakes ? "Com apostas" : "Casual (Grátis)");
            const std::string cSub = loftText(stakes ? "Fichas permanentes · Mín. 1.000" : "1.000 fichas efêmeras");
            const int textX = r.x + (L.compact ? 16 : 22);
            const int subY = r.y + r.h - (L.compact ? 30 : 38);
            const int titleY = subY - titleSz - (L.compact ? 6 : 10);
            fonts.bold.drawTruncated(canvas, cTitle, textX, titleY, titleSz, r.w - 36,
                                     stakes ? kBrightGold : kIvory);
            fonts.semibold.drawTruncated(canvas, cSub, textX, subY, subSz, r.w - 36,
                                         stakes ? ui::rgba(254, 240, 199) : ui::rgba(209, 250, 229));
        };

        drawModeCard(L.casualCard, "poker/mode_casual.jpg", overlayFocus_ == 0, false);
        drawModeCard(L.stakesCard, "poker/mode_stakes.jpg", overlayFocus_ == 1, true);
        drawPokerSalonBtn(canvas, fonts, L.modeCancelBtn, loftText("Cancelar"), overlayFocus_ == 2, false, L.compact ? 16 : 19);
        return;
    }

    if (overlay_ == OverlayKind::WalletConvert) {
        const std::string title = loftText("Carteira de Fichas de Poker");
        const int tSize = L.compact ? 22 : 28;
        fonts.bold.drawTruncated(canvas, title, contentX, L.inner.y + (L.compact ? 16 : 22), tSize, contentW, kBrightGold);

        // Two side-by-side Balance Plaques
        const int plY = L.inner.y + (L.compact ? 52 : 66);
        const int plH = L.compact ? 56 : 70;
        const int plGap = L.compact ? 12 : 16;
        const int plW = (contentW - plGap) / 2;
        const ui::Rect goldPlaque{contentX, plY, plW, plH};
        const ui::Rect chipPlaque{contentX + plW + plGap, plY, plW, plH};
        for (const auto& pr : {goldPlaque, chipPlaque}) {
            canvas.fillRect(pr, ui::rgba(8, 18, 15, 228), 14);
            canvas.strokeRect(pr, ui::withAlpha(kBrass, 145), 1, 14);
        }
        if (const auto* coin22 = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin22)) {
            canvas.drawImage(*coin22, goldPlaque.x + 16, goldPlaque.y + (goldPlaque.h - 22) / 2);
        }
        fonts.semibold.draw(canvas, "PSBox Gold", goldPlaque.x + 48, goldPlaque.y + (L.compact ? 8 : 12), L.compact ? 12 : 14, kMutedCream);
        fonts.bold.drawTruncated(canvas, formatNumberDots(s.displayedGold()),
                                 goldPlaque.x + 48, goldPlaque.y + (L.compact ? 25 : 32), L.compact ? 20 : 25,
                                 goldPlaque.w - 60, kBrightGold);

        const int lblFs = L.compact ? 12 : 14;
        const int numFs = L.compact ? 20 : 25;
        const std::string chipLbl = loftText("Fichas");
        const std::string chipValStr = formatNumberDots(walletChips_);
        fonts.semibold.draw(canvas, chipLbl, chipPlaque.x + 16, chipPlaque.y + (L.compact ? 8 : 12), lblFs, kMutedCream);
        const int leftUsed = std::max(fonts.semibold.measure(chipLbl, lblFs),
                                      fonts.bold.measure(chipValStr, numFs)) + 26;
        const int maxTextW = std::max(40, chipPlaque.w - 32);
        fonts.bold.drawTruncated(canvas, chipValStr,
                                 chipPlaque.x + 16, chipPlaque.y + (L.compact ? 25 : 32), numFs,
                                 maxTextW, kEmeraldText);
        if (walletChips_ > 0) {
            const ui::Rect chipArea{chipPlaque.x + leftUsed, chipPlaque.y + 4,
                                    std::max(0, chipPlaque.w - leftUsed - 6), chipPlaque.h - 8};
            if (chipArea.w >= 20) {
                cards::drawCasinoChipStackInRect(canvas, chipArea, walletChips_, L.compact ? 22 : 26, true);
            }
        }

        const int maxGoldConv = convertToGold_ ? (walletChips_ / 1000) : std::max(0, s.displayedGold());
        const int effUnits = std::clamp(convertGoldUnits_, 1, std::max(1, maxGoldConv));
        const int afterGold = convertToGold_ ? (s.displayedGold() + (maxGoldConv > 0 ? effUnits : 0))
                                             : std::max(0, s.displayedGold() - (maxGoldConv > 0 ? effUnits : 0));
        const int afterChips = convertToGold_ ? std::max(0, walletChips_ - (maxGoldConv > 0 ? effUnits * 1000 : 0))
                                              : (walletChips_ + (maxGoldConv > 0 ? effUnits * 1000 : 0));
        const std::string rateLine = maxGoldConv > 0
            ? pokerFormat2("Após converter: %1 PSBox Gold  ·  %2 fichas", formatNumberDots(afterGold), formatNumberDots(afterChips))
            : loftText(convertToGold_ ? "Saldo insuficiente (mín. 1.000 fichas para resgatar)"
                                      : "Saldo insuficiente de PSBox Gold para converter");
        fonts.semibold.drawTruncated(canvas, rateLine, contentX, plY + plH + (L.compact ? 6 : 10),
                                     L.compact ? 13 : 15, contentW, maxGoldConv > 0 ? kEmeraldText : ui::rgba(252, 165, 165));

        drawPokerSalonBtn(canvas, fonts, L.tabBuy, loftText("Gold → Fichas"),
                          !convertToGold_ && overlayFocus_ == 0, !convertToGold_, L.compact ? 15 : 18);
        drawPokerSalonBtn(canvas, fonts, L.tabRed, loftText("Fichas → Gold"),
                          convertToGold_ && overlayFocus_ == 0, convertToGold_, L.compact ? 15 : 18);

        drawPokerSalonBtn(canvas, fonts, L.wMinus10, "-10", false, false, L.compact ? 14 : 17);
        drawPokerSalonBtn(canvas, fonts, L.wMinus1, "-1", false, false, L.compact ? 14 : 17);
        canvas.fillRect(L.wQtyBox, ui::rgba(6, 14, 12, 240), 10);
        canvas.strokeRect(L.wQtyBox, overlayFocus_ == 1 ? kBrightGold : ui::withAlpha(kBrass, 140), overlayFocus_ == 1 ? 2 : 1, 10);
        const std::string qty = convertToGold_
            ? pokerFormat2("%1  →  %2", formatNumberDots(effUnits * 1000), formatNumberDots(effUnits))
            : pokerFormat2("%1  →  %2", formatNumberDots(effUnits), formatNumberDots(effUnits * 1000));
        const int qfs = L.compact ? 16 : 20;
        const int qw = fonts.bold.measure(qty, qfs);
        const int iconSpan = 22;
        const int totalQtyW = iconSpan + 8 + qw + 8 + iconSpan;
        const int qStartX = L.wQtyBox.x + std::max(8, (L.wQtyBox.w - totalQtyW) / 2);
        const int qIconY = L.wQtyBox.y + (L.wQtyBox.h - iconSpan) / 2;
        const auto* coinIc = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin22);
        if (convertToGold_) {
            cards::drawCardSpriteFit(canvas, "poker/chip_gold.png", {qStartX, qIconY, iconSpan, iconSpan});
            fonts.bold.drawTruncated(canvas, qty, qStartX + iconSpan + 8,
                                     fonts.bold.centeredY(L.wQtyBox.y, L.wQtyBox.h, qfs), qfs, std::max(24, L.wQtyBox.w - 84), kBrightGold);
            if (coinIc) canvas.drawImage(*coinIc, std::min(L.wQtyBox.x + L.wQtyBox.w - iconSpan - 8, qStartX + iconSpan + 8 + qw + 8), qIconY);
        } else {
            if (coinIc) canvas.drawImage(*coinIc, qStartX, qIconY);
            fonts.bold.drawTruncated(canvas, qty, qStartX + iconSpan + 8,
                                     fonts.bold.centeredY(L.wQtyBox.y, L.wQtyBox.h, qfs), qfs, std::max(24, L.wQtyBox.w - 84), kBrightGold);
            cards::drawCardSpriteFit(canvas, "poker/chip_gold.png",
                                     {std::min(L.wQtyBox.x + L.wQtyBox.w - iconSpan - 8, qStartX + iconSpan + 8 + qw + 8), qIconY, iconSpan, iconSpan});
        }
        drawPokerSalonBtn(canvas, fonts, L.wPlus1, "+1", false, false, L.compact ? 14 : 17);
        drawPokerSalonBtn(canvas, fonts, L.wPlus10, "+10", false, false, L.compact ? 14 : 17);
        drawPokerSalonBtn(canvas, fonts, L.wMaxBtn, loftText("Máx"), overlayFocus_ == 2, false, L.compact ? 14 : 17);

        // Recessed Ledger Panel (strictly clipped to panel bounds so rows never overflow)
        canvas.fillRect(L.wLedger, ui::rgba(6, 15, 13, 224), 14);
        canvas.strokeRect(L.wLedger, ui::withAlpha(kBrass, 115), 1, 14);
        canvas.setClip(L.wLedger);
        fonts.bold.draw(canvas, loftText("Histórico recente"), L.wLedger.x + 18, L.wLedger.y + (L.compact ? 10 : 14), L.compact ? 14 : 17, kBrass);
        int hy = L.wLedger.y + (L.compact ? 34 : 44);
        const int rowH = L.compact ? 22 : 28;
        const int maxRows = std::max(0, (L.wLedger.y + L.wLedger.h - hy - 8) / rowH);
        const size_t showN = std::min<size_t>(static_cast<size_t>(maxRows), history_.size());
        if (history_.empty()) {
            fonts.semibold.drawTruncated(canvas, loftText("Nenhuma movimentação registrada."), L.wLedger.x + 18, hy,
                                         L.compact ? 13 : 16, L.wLedger.w - 36, kMutedCream);
        } else {
            for (size_t i = 0; i < showN; ++i) {
                if (i > 0) canvas.fillRect({L.wLedger.x + 18, hy - 4, L.wLedger.w - 36, 1}, ui::rgba(225, 179, 91, 36));
                const auto& h = history_[i];
                const std::string sign = h.chipDelta >= 0 ? "+" : "";
                const std::string line = sign + formatNumberDots(h.chipDelta) + " · " + (h.detail.empty() ? h.kind : h.detail);
                fonts.semibold.drawTruncated(canvas, line, L.wLedger.x + 18, hy, L.compact ? 13 : 15, L.wLedger.w - 36,
                                             h.chipDelta >= 0 ? kEmeraldText : ui::rgba(252, 165, 165));
                hy += rowH;
            }
        }
        canvas.resetClip();

        drawPokerSalonBtn(canvas, fonts, L.confirmBtn, loftText("Confirmar"), overlayFocus_ == 3 && maxGoldConv > 0, maxGoldConv > 0, L.compact ? 16 : 19);
        drawPokerSalonBtn(canvas, fonts, L.cancelBtn, loftText("Fechar"), overlayFocus_ == 4, false, L.compact ? 16 : 19);
        return;
    }

    // BuyIn or Rebuy
    const bool isRebuy = (overlay_ == OverlayKind::Rebuy);
    const std::string title = loftText(isRebuy ? "Recomprar fichas (próxima mão)" : "Definir Buy-in (Com apostas)");
    const int tSize = L.compact ? 21 : 28;
    fonts.bold.drawTruncated(canvas, title, contentX, L.inner.y + (L.compact ? 16 : 24), tSize, contentW, kBrightGold);

    const ui::Rect summary{contentX, L.inner.y + (L.compact ? 54 : 74), contentW, L.compact ? 68 : 88};
    canvas.fillRect(summary, ui::rgba(8, 18, 15, 224), 14);
    canvas.strokeRect(summary, ui::withAlpha(kBrass, 130), 1, 14);
    const std::string sub = loftFormatText("Carteira: %1 fichas  ·  Mínimo: 1.000  ·  Sem máximo", formatNumberDots(walletChips_));
    fonts.bold.drawTruncated(canvas, sub, summary.x + 18, summary.y + (L.compact ? 12 : 16), L.compact ? 15 : 19, summary.w - 36, kIvory);
    const std::string ruleTxt = loftText(isRebuy ? "Fichas recompradas entram apenas na próxima mão."
                                                 : "IAs entram sempre com 1.000 fichas. Sem prêmio fixo em Gold.");
    fonts.semibold.drawTruncated(canvas, ruleTxt, summary.x + 18, summary.y + (L.compact ? 38 : 48), L.compact ? 13 : 16, summary.w - 36,
                                 isRebuy ? kEmeraldText : kMutedCream);

    // Center Buy-In Showcase with Chip Stack
    drawPokerSalonBtn(canvas, fonts, L.bMinus5k, "-5k", false, false, L.compact ? 14 : 17);
    drawPokerSalonBtn(canvas, fonts, L.bMinus1k, "-1k", false, false, L.compact ? 14 : 17);
    canvas.fillRect(L.bValBox, ui::rgba(6, 14, 12, 240), 14);
    canvas.strokeRect(L.bValBox, overlayFocus_ == 0 ? kBrightGold : ui::withAlpha(kBrass, 155), overlayFocus_ == 0 ? 2 : 1, 14);
    const std::string vTxt = "$ " + formatNumberDots(buyInChips_);
    const int vfs = L.compact ? 22 : 28;
    const int valUsed = fonts.bold.measure(vTxt, vfs) + 24;
    const int maxValW = std::max(40, L.bValBox.w - 28);
    fonts.bold.drawTruncated(canvas, vTxt, L.bValBox.x + 14,
                             fonts.bold.centeredY(L.bValBox.y, L.bValBox.h, vfs), vfs, maxValW, kBrightGold);
    const ui::Rect buyChipArea{L.bValBox.x + valUsed, L.bValBox.y + 4,
                               std::max(0, L.bValBox.w - valUsed - 6), L.bValBox.h - 8};
    if (buyChipArea.w >= 20) {
        cards::drawCasinoChipStackInRect(canvas, buyChipArea, buyInChips_, L.compact ? 24 : 30, true);
    }
    drawPokerSalonBtn(canvas, fonts, L.bPlus1k, "+1k", false, false, L.compact ? 14 : 17);
    drawPokerSalonBtn(canvas, fonts, L.bPlus5k, "+5k", false, false, L.compact ? 14 : 17);
    drawPokerSalonBtn(canvas, fonts, L.bAllBtn, loftText("Tudo"), overlayFocus_ == 1, false, L.compact ? 14 : 17);

    // Prominent Convert Gold <-> Chips button decorated with coin & chip sprites
    drawPokerSalonBtn(canvas, fonts, L.bConvBtn, loftText("Converter PSBox Gold ↔ Fichas"), overlayFocus_ == 2, false, L.compact ? 15 : 18);
    if (const auto* coin18 = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin18)) {
        canvas.drawImage(*coin18, L.bConvBtn.x + 18, L.bConvBtn.y + (L.bConvBtn.h - 18) / 2);
    }
    cards::drawCardSpriteFit(canvas, "poker/chip_gold.png",
                             {L.bConvBtn.x + L.bConvBtn.w - 36, L.bConvBtn.y + (L.bConvBtn.h - 20) / 2, 20, 20});

    drawPokerSalonBtn(canvas, fonts, L.confirmBtn, loftText(isRebuy ? "Confirmar recompra" : "Entrar na mesa"), overlayFocus_ == 3, true, L.compact ? 16 : 19);
    drawPokerSalonBtn(canvas, fonts, L.cancelBtn, loftText("Cancelar"), overlayFocus_ == 4, false, L.compact ? 16 : 19);
}

void cards::PokerObjects::enter(LoftScreen& s) {
    ui().setCompact43(s.compact43_);
    ui().setDualScreen(s.dualScreen_);
    ui().setOnlineRewards(!focused() && s.onlineAccount_);
    if (!focused()) {
        ui().onFirstHumanAction = [this, &s]() {
            if (!pokerEngaged_ && !pokerMatch_.empty()) {
                pokerEngaged_ = true;
                s.engageMatchAsync("poker", pokerMatch_);
            }
        };
        ui().beginVerifiedMatch = [this, &s]() -> uint32_t {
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

void cards::PokerObjects::updateView(LoftScreen& s, float dt) {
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
