// SPDX-License-Identifier: GPL-3.0-or-later
// Included in loft_screen.cpp. All state changes happen on the UI thread.
static std::string roomObjectKey(const PlacedItem& item) {
    if ((item.catalogId == "game_uno" || item.catalogId == "game_poker") && !item.uid.empty()) return item.catalogId + "/" + item.uid;
    return item.catalogId + "/" + std::to_string(item.tx) + "/" + std::to_string(item.ty);
}

static int tableChair(const LoftMap& room, const PlacedItem* chair, const std::string& key) {
    const auto* game = chair ? room.gameItemAtSeat(*chair) : nullptr;
    if (!game || (game->catalogId != "game_uno" && game->catalogId != "game_poker") || roomObjectKey(*game) != key) return -1;
    const auto* table = room.findPlacedByUid(game->parentUid);
    if (!table) return -1;
    const auto [w,h] = rotatedItemDims(table->catalogId, table->rot);
    if (chair->tx < table->tx) return 1;
    if (chair->tx >= table->tx+w) return 3;
    if (chair->ty < table->ty) return 2;
    return chair->ty >= table->ty+h ? 0 : -1;
}

int LoftScreen::tablePosition(int role, const std::string& key) const {
    const auto& room = loftGuestMap_ ? *loftGuestMap_ : map_;
    if (role == localRoomRole()) {
        const auto& av = visualLoftAvatar();
        return av.isSitting() ? tableChair(room, room.findPlacedByUid(av.sittingOnUid()), key) : -1;
    }
    if (const auto* peer = roomPeer(role); peer && peer->sitting) {
        for (const auto& item : room.placedItems()) {
            if (!isSingleSeatId(item.catalogId)) continue;
            const auto pos = sofaSeatWorldPos(item, 0);
            if (std::abs(pos.x-peer->x)<1.1f && std::abs(pos.y-peer->y)<1.1f)
                return tableChair(room,&item,key);
        }
    }
    return -1;
}

std::string LoftScreen::nearGameKey() const {
    const auto& room = loftGuestMap_ ? *loftGuestMap_ : map_;
    const auto& avatar = visualLoftAvatar();
    const auto* item = avatar.isSitting() ? room.findPlacedByUid(avatar.sittingOnUid())
                                        : avatar.checkInteraction(room, true);
    if (item && isSingleSeatId(item->catalogId)) item = room.gameItemAtSeat(*item);
    return item && roomGameMode(item->catalogId) ? roomObjectKey(*item) : "";
}

bool LoftScreen::watchAvailable() const {
    if (mode_ != Mode::Explore || roomPlay_.watch) return false;
    const auto key = nearGameKey();
    return !key.empty() && (pokerObjects_.active(key) || roomPlay_.remoteGame == key);
}

void LoftScreen::resetRoomPlay() {
    resetUnoSession();
    if (pokerObjects_.focused()) setMode(Mode::Explore);
    pokerObjects_.resetRoom();
    roomPeers_ = {};
    loftPeerAvatar_.reset();
    offers_ = {};
    guestRole_ = 1;
    decorOut_ = {};
    decorIn_ = {};
    publicDecor_.clear();
    decorReaders_ = 0;
    pendingGuestPlace_ = {};
    guestPlaceSeq_ = 0;
    guestPlaceAck_.fill(0);
    pendingGuestConsume_ = {};
    guestConsumeSeq_ = 0;
    guestConsumeAck_.fill(0);
    roomPlay_ = {};
    hostHomeFrame_ = {};
    loftGuestTvFrame_ = {};
}

#include "room_sync.inc"

std::string LoftScreen::roomMessage(int role) const {
    if (role == -1) role = loftGuestMap_ ? 0 : 1;
    if (role < 0 || role >= 10 || (role == 0) != bool(loftGuestMap_)) return {};
    const auto& p = roomPlay_;
    auto msg = json::Value::object();
    appendRoomState(msg,role);
    msg.set("un", unoRoomMessage(role));
    msg.set("poker",pokerObjects_.message(role));
    if (role == 0 && !pendingGuestPlace_.isNull()) {
        msg.set("guestPlace", pendingGuestPlace_);
    } else if (role > 0 && guestPlaceAck_[role] > 0) {
        msg.set("guestPlaceAck", guestPlaceAck_[role]);
    }
    if (role == 0 && !pendingGuestConsume_.isNull()) {
        msg.set("guestConsume", pendingGuestConsume_);
    } else if (role > 0 && guestConsumeAck_[role] > 0) {
        msg.set("guestConsumeAck", guestConsumeAck_[role]);
    }
    // Older clients require these envelope fields for room updates.
    msg.set("table", "");
    msg.set("join", 0);
    if (role > 1) return "J" + msg.dump();
    msg.set("game", p.liveGame);
    msg.set("sharing", p.allow && p.requested);
    msg.set("watch", p.watch ? p.remoteGame : "");
    return "J" + msg.dump();
}

void LoftScreen::receiveRoomMessage(const json::Value& msg, int role) {
    if (role == -1) role = loftGuestMap_ ? 0 : 1;
    if (role < 0 || role >= 10 || (role == 0) != bool(loftGuestMap_)) return;
    if (!msg.isObject() || !msg["table"].isString() || !msg["join"].isNumber()) return;
    auto& p = roomPlay_;
    p.compatible = true;
    readRoomState(msg,role);
    receiveUnoRoomMessage(msg["un"],role);
    pokerObjects_.receive(*this,msg["poker"],role,msg["seq"].asInt());
    if (role > 0 && msg["guestPlace"].isObject()) {
        const auto& gp = msg["guestPlace"];
        const int64_t gseq = gp["seq"].asInt(0);
        const std::string cat = gp["cat"].str();
        if (gseq > guestPlaceAck_[role] && !cat.empty()) {
            const FurnitureSpec* spec = findFurnitureSpec(cat);
            if (spec && spec->consumable.enabled) {
                const int tx = static_cast<int>(gp["tx"].asInt(-1));
                const int ty = static_cast<int>(gp["ty"].asInt(-1));
                const int rot = static_cast<int>(gp["rot"].asInt(0));
                const ui::Color pCol = static_cast<ui::Color>(gp["p"].asInt(0));
                const ui::Color sCol = static_cast<ui::Color>(gp["s"].asInt(0));
                const int uses = static_cast<int>(gp["uses"].asInt(-1));
                if (map_.placeGuestConsumable(cat, tx, ty, rot, pCol, sCol, uses)) {
                    if (onlineAccount_) queueAsyncLayoutSave();
                    else saveProfile();
                    const std::string peerName = roomPeer(role) ? roomPeer(role)->name : std::string(loftText("Visitante"));
                    showToast(peerName + " " + loftText("colocou") + " " + loftText(spec->name) + ".");
                }
            }
            guestPlaceAck_[role] = gseq;
        }
    } else if (role == 0 && !pendingGuestPlace_.isNull() &&
               msg["guestPlaceAck"].asInt(0) >= pendingGuestPlace_["seq"].asInt(1)) {
        pendingGuestPlace_ = {};
    }
    if (role > 0 && msg["guestConsume"].isObject()) {
        const auto& gc = msg["guestConsume"];
        const int64_t cseq = gc["seq"].asInt(0);
        const std::string targetUid = gc["uid"].str();
        const std::string targetCat = gc["cat"].str();
        const int targetTx = static_cast<int>(gc["tx"].asInt(-1));
        const int targetTy = static_cast<int>(gc["ty"].asInt(-1));
        if (cseq > guestConsumeAck_[role]) {
            PlacedItem* mut = !targetUid.empty() ? map_.findPlacedByUid(targetUid) : nullptr;
            if (!mut && !targetCat.empty() && targetTx >= 0 && targetTy >= 0) {
                for (auto& p : map_.placedItems()) {
                    if (p.catalogId == targetCat && p.tx == targetTx && p.ty == targetTy) {
                        mut = &p;
                        break;
                    }
                }
            }
            if (mut) {
                const FurnitureSpec* spec = findFurnitureSpec(mut->catalogId);
                if (spec && spec->consumable.enabled) {
                    if (mut->usesLeft > 0) {
                        mut->usesLeft -= 1;
                    } else if (mut->usesLeft < 0 && spec->consumable.maxUses > 0) {
                        mut->usesLeft = spec->consumable.maxUses - 1;
                    }
                    if (mut->usesLeft <= 0) {
                        if (onlineAccount_) {
                            pendingConsumedKeys_.push_back(
                                encodeFurnitureVariantKey(mut->catalogId, mut->primaryColor, mut->secondaryColor));
                        }
                        const std::string eraseUid = mut->uid;
                        auto& items = map_.placedItems();
                        items.erase(std::remove_if(items.begin(), items.end(),
                                                   [&](const PlacedItem& p) { return p.uid == eraseUid; }),
                                    items.end());
                        map_.rebuildColliders();
                    }
                    if (onlineAccount_) queueAsyncLayoutSave();
                    else saveProfile();
                }
            }
            guestConsumeAck_[role] = cseq;
        }
    } else if (role == 0 && !pendingGuestConsume_.isNull() &&
               msg["guestConsumeAck"].asInt(0) >= pendingGuestConsume_["seq"].asInt(1)) {
        pendingGuestConsume_ = {};
    }
    if (role > 1) return;
    const auto remote = msg["game"].str();
    if (remote != p.remoteGame) {
        p.watch = false;
        p.received = {};
        p.remoteGame = remote.size() <= 96 ? remote : "";
    }
    if (!msg["sharing"].asBool()) p.received = {};
    p.requested = !p.liveGame.empty() && msg["watch"].str() == p.liveGame;
    if (!p.requested) { p.allow = false; p.outgoing.clear(); }

}

bool LoftScreen::roomInput(const ui::NavInput& n) {
    auto& p = roomPlay_;
    if (p.watch) {
        if (n.back || n.esc || n.triangle) { p.watch = false; p.received = {}; }
        return true;
    }
    if (n.triangle && watchAvailable()) {
        const auto key = nearGameKey();
        if (pokerObjects_.active(key)) pokerObjects_.watch(*this,key);
        else p.watch = true;
        return true;
    }
    if (n.triangle && p.requested && !p.liveGame.empty()) {
        p.allow = !p.allow;
        if (!p.allow) p.outgoing.clear();
        return true;
    }
    return false;
}

void LoftScreen::renderRoomPlay(ui::Canvas& canvas) {
    const auto& p = roomPlay_;
    const int x = canvas.width()/2;
    const auto white = ui::rgba(243,248,255), mint = ui::rgba(109,244,186);
    auto line = [&](const std::string& text, int y, int size, ui::Color c) {
        const int w = std::min(1320, fonts_.bold.measure(text, size));
        fonts_.bold.drawTruncated(canvas, text, x - w/2, y, size, 1320, c);
    };
    canvas.clear(ui::rgba(11,22,36));
    if (p.watch) {
        if (!p.received.px.empty())
            LoftRenderer::drawScaledSubImage(canvas, p.received, {0,0,160,90}, {x-720,90,1440,810});
        else line(loftText("Aguardando o jogador autorizar a visualização…"), 495, 31, white);
        line(loftText("Assistindo   ·   Voltar para sair"), 950, 26, mint);
        return;
    }
}

// Bounded RGB565 previews. Only the TV's home surface is sent automatically.
// For a match, both the viewer request and the player's approval are required.
static std::string roomPreview(char type, const ui::Color* pixels, int width, int height) {
    const int w = type == 'V' ? 80 : 160, h = w*9/16;
    if (!pixels || width <= 0 || height <= 0) return {};
    std::string data(1, type);
    data.reserve(1+w*h*2);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const auto c = pixels[(y*height/h)*width + x*width/w];
        const unsigned v = ((c&255)>>3)<<11 | (((c>>8)&255)>>2)<<5 | (((c>>16)&255)>>3);
        data.push_back(char(v>>8)); data.push_back(char(v));
    }
    return data;
}

std::string LoftScreen::roomHomePreview() const {
    if (loftGuestMap_ || !roomPlay_.compatible || !showsHomeOnTv() || tvFrame_.px.empty()) return {};
    return roomPreview('V', tvFrame_.px.data(), tvFrame_.w, tvFrame_.h);
}

void LoftScreen::receiveRoomPreview(const std::string& bytes) {
    if (bytes.empty()) return;
    const bool home = bytes.front() == 'V';
    if (home ? !loftGuestMap_ : (bytes.front() != 'W' || !roomPlay_.watch)) return;
    const int w = home ? 80 : 160, h = w*9/16;
    if (bytes.size() != size_t(1+w*h*2)) return;
    auto& dst = home ? hostHomeFrame_ : roomPlay_.received;
    dst.w = w; dst.h = h; dst.opaque = true; dst.px.resize(w*h);
    for (int i = 0; i < w*h; ++i) {
        unsigned v = uint8_t(bytes[2*i+1])*256u + uint8_t(bytes[2*i+2]);
        dst.px[i] = ui::rgba((v>>11)*255/31, ((v>>5)&63)*255/63, (v&31)*255/31);
    }
}

void LoftScreen::captureRoomGame(ui::Canvas& canvas, uint64_t now) {
    auto& p = roomPlay_;
    if (p.localGame.empty() || !p.compatible) return;
    if ((mode_ == Mode::TcgGame && tcgUi_.screen() != tcg::TcgScreen::DuelArena) ||
        (mode_ == Mode::KartGame && kartUi_.screen() == kart::KartScreen::MainMenu)) {
        p.liveGame.clear(); p.outgoing.clear(); p.allow = false; return;
    }
    p.liveGame = p.localGame;
    if (!p.requested) return;
    if (p.allow && now >= p.nextCapture) {
        p.nextCapture = now + 200;
        p.outgoing = roomPreview('W', canvas.data(), canvas.bufferWidth(), canvas.bufferHeight());
    }
    const auto hint = ui::formatPromptText(p.allow ? loftText("[Triangulo] Parar de compartilhar") :
        loftText("[Triangulo] Permitir que o outro jogador veja sua tela e cartas"));
    canvas.fillRect({360,80,1200,52}, ui::rgba(12,18,28,235), 14);
    fonts_.bold.draw(canvas,hint,390,91,24,kTextPrimary);
}
