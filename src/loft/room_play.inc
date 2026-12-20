// SPDX-License-Identifier: GPL-3.0-or-later
// Included in loft_screen.cpp. All state changes happen on the UI thread.
static std::string roomObjectKey(const PlacedItem& item) {
    if (item.catalogId == "game_uno" && !item.uid.empty()) return "game_uno/" + item.uid;
    return item.catalogId + "/" + std::to_string(item.tx) + "/" + std::to_string(item.ty);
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
    return mode_ == Mode::Explore && !roomPlay_.remoteGame.empty() &&
        roomPlay_.remoteGame == nearGameKey() && !roomPlay_.watch && roomPlay_.table.empty();
}

void LoftScreen::resetRoomPlay() {
    resetUnoSession();
    roomPeers_ = {};
    loftPeerAvatar_.reset();
    offers_ = {};
    guestRole_ = 1;
    decorOut_ = {};
    decorIn_ = {};
    publicDecor_.clear();
    decorReaders_ = 0;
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
    if (role > 1) {
        msg.set("table", "");
        msg.set("join", 0);
        return "J" + msg.dump();
    }
    msg.set("table", p.table);
    msg.set("join", p.join);
    msg.set("game", p.liveGame);
    msg.set("sharing", p.allow && p.requested);
    msg.set("watch", p.watch ? p.remoteGame : "");
    if (!p.table.empty() && !loftGuestMap_ && p.engine) {
        msg.set("view", p.engine->view(1));
        msg.set("for", p.peerJoin);
    } else if (loftGuestMap_ && p.command >= 0) {
        msg.set("rev", p.view["rev"].asInt());
        msg.set("move", p.command);
        msg.set("for", p.peerJoin);
    }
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
    if (p.table.empty()) return;
    if (msg["table"].str() != p.table || (p.peerJoin && msg["join"].asInt() != p.peerJoin)) {
        if (p.peerJoin) {
            p.table.clear(); p.engine.reset(); p.view = {}; p.command = -1;
            showToast("O outro jogador saiu da mesa.");
        }
        return;
    }
    p.peerJoin = msg["join"].asInt();
    if (!loftGuestMap_) {
        if (!p.engine) {
            p.engine.emplace();
            p.engine->start(uint32_t(platform::nowMs() ^ p.join));
        }
        if (msg["for"].asInt() == p.join && msg["move"].isNumber())
            p.engine->act(1, msg["rev"].asInt(), msg["move"].asInt());
        p.view = p.engine->view(0);
    } else if (msg["for"].asInt() == p.join && msg["view"].isObject()) {
        const auto& view = msg["view"];
        if (view["rev"].asInt() <= p.view["rev"].asInt() || !view["actions"].isArray() ||
            view["actions"].items().size() > 160 || view["hand"].items().size() > 108) return;
        p.view = view;
        p.command = -1;
    }
    if (p.lastRevision != p.view["rev"].asInt()) {
        p.lastRevision = p.view["rev"].asInt();
        p.cursor = 0;
    }
}

bool LoftScreen::roomInput(const ui::NavInput& n) {
    auto& p = roomPlay_;
    if (p.watch) {
        if (n.back || n.esc || n.triangle) { p.watch = false; p.received = {}; }
        return true;
    }
    if (p.table.empty()) {
        if (n.triangle && watchAvailable()) { p.watch = true; return true; }
        if (n.triangle && p.requested && !p.liveGame.empty()) {
            p.allow = !p.allow;
            if (!p.allow) p.outgoing.clear();
            return true;
        }
        return false;
    }
    if (n.back || n.esc) {
        p.table.clear(); p.engine.reset(); p.view = {}; p.command = -1;
        return true;
    }
    if (!p.view.isObject()) {
        if (n.square && !p.peerJoin) {
            const auto mode = Mode::PokerGame;
            p.localGame = p.table;
            p.table.clear();
            setMode(mode);
        }
        return true;
    }
    const int count = int(p.view["actions"].items().size());
    if (count && p.command < 0) {
        if (n.left || n.up) p.cursor = (p.cursor + count - 1) % count;
        if (n.right || n.down) p.cursor = (p.cursor + 1) % count;
        if (n.accept) {
            if (loftGuestMap_) p.command = p.cursor;
            else if (p.engine && p.engine->act(0, p.view["rev"].asInt(), p.cursor)) {
                p.view = p.engine->view(0);
                p.cursor = 0;
            }
        }
    }
    return true;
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
        else line("Aguardando o jogador autorizar a visualização…", 495, 31, white);
        line("Assistindo   ·   Voltar para sair", 950, 26, mint);
        return;
    }
    line("Poker    /    Mesa compartilhada", 86, 40, mint);
    line(loftHeaderNames(), 153, 28, white);
    canvas.fillRect({x-660,230,1320,480}, ui::rgba(23,83,76), 100);
    canvas.strokeRect({x-660,230,1320,480}, ui::rgba(65,152,132), 4, 100);
    if (!p.view.isObject()) {
        line("Aguardando o outro jogador nesta mesa", 415, 36, white);
        line(ui::formatPromptText("[Quadrado] Jogar contra a CPU"), 540, 26, mint);
    } else {
        const auto& v = p.view;
        line(v["tally"].str(), 290, 27, white);
        line(v["board"].str(), 390, 48, white);
        line(p.command >= 0 ? "Confirmando…" : v["status"].str(), 512, 34, mint);
        const auto& hand = v["hand"].items();
        const int count = int(hand.size());
        const int gap = std::min(118, 1110 / std::max(1, count));
        const int left = x - ((count - 1) * gap + 96) / 2;
        for (int i = 0; i < count; ++i) {
            const auto name = hand[i].str();
            const auto sep = name.find(' ');
            const auto value = name.substr(sep == std::string::npos ? 0 : sep+1);
            const auto bg = name.starts_with("Vermelho") ? ui::rgba(193,45,70) :
                            name.starts_with("Azul") ? ui::rgba(29,94,178) :
                            name.starts_with("Amarelo") ? ui::rgba(161,99,9) :
                            name.starts_with("Verde") ? ui::rgba(15,116,81) :
                            name.starts_with("Coringa") ? ui::rgba(56,40,89) : white;
            const auto ink = bg != white ? white :
                (name.ends_with("H") || name.ends_with("D") ? ui::rgba(180,37,63) : ui::rgba(14,31,50));
            const int cx = left + gap*i;
            canvas.fillRect({cx+3,580,96,130}, ui::rgba(8,22,33,170), 10);
            canvas.fillRect({cx,574,96,130}, bg, 10);
            canvas.strokeRect({cx,574,96,130},white,3,10);
            fonts_.bold.drawTruncated(canvas,value,cx+9,584,18,80,ink);
            fonts_.bold.drawTruncated(canvas,value,cx+48-std::min(40,fonts_.bold.measure(value,30)/2),620,30,80,ink);
        }
        const auto& actions = v["actions"].items();
        if (p.cursor >= 0 && size_t(p.cursor) < actions.size()) {
            canvas.fillRect({x-410,770,820,92}, ui::rgba(30,57,85), 22);
            line("‹    " + actions[p.cursor].str() + "    ›", 793, 34, mint);
            line(std::to_string(p.cursor+1) + " / " + std::to_string(actions.size()) + "   ·   Direcional para escolher   ·   Confirmar para jogar", 888, 23, white);
        }
    }
    line("Partida amistosa sem Gold    ·    Voltar para sair", 984, 24, white);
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
    const auto hint = ui::formatPromptText(p.allow ? "[Triangulo] Parar de compartilhar" :
        "[Triangulo] Permitir que o outro jogador veja sua tela e cartas");
    canvas.fillRect({360,80,1200,52}, ui::rgba(12,18,28,235), 14);
    fonts_.bold.draw(canvas,hint,390,91,24,kTextPrimary);
}
