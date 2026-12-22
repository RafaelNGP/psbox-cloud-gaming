// SPDX-License-Identifier: GPL-3.0-or-later
// Included by room_play.inc. Each direct link owns its acknowledgement state.
// A dropped fragment is retried on the next pass, without blocking game updates.
static constexpr size_t kDecorChunk = 3072;
static constexpr size_t kDecorLimit = 512 * 1024;

const LoftPeerAvatar* LoftScreen::roomPeer(int role) const {
    return role >= 0 && role < 10 && roomPeers_[role] ? &*roomPeers_[role] : nullptr;
}

std::vector<const LoftPeerAvatar*> LoftScreen::visiblePeers() const {
    std::vector<const LoftPeerAvatar*> peers;
    for (int i=0; i<10; ++i)
        if (i != localRoomRole() && roomPeer(i)) peers.push_back(roomPeer(i));
    return peers;
}

void LoftScreen::setLoftPeerAvatar(LoftPeerAvatar peer) {
    setLoftPeerAvatar(std::move(peer),localRoomRole() ? 0 : 1);
}

static json::Value heldConsumableToJson(const HeldConsumable& h) {
    if (!h.active()) return {};
    auto obj = json::Value::object();
    obj.set("id", h.catalogId);
    obj.set("k", h.kind);
    obj.set("c", static_cast<int64_t>(h.color));
    obj.set("s", h.sipping);
    return obj;
}

static HeldConsumable heldConsumableFromJson(const json::Value& v) {
    HeldConsumable h;
    if (!v.isObject()) return h;
    const std::string id = v["id"].str();
    if (id.empty() || id.size() > 64) return h;
    const FurnitureSpec* spec = findFurnitureSpec(id);
    h.catalogId = id;
    h.kind = v["k"].str();
    if (h.kind.empty() && spec) h.kind = spec->consumable.kind;
    h.color = static_cast<ui::Color>(v["c"].asInt(spec ? static_cast<int64_t>(spec->consumable.color) : 0));
    h.sipping = v["s"].asBool();
    h.remainSec = 10.0f;
    return h;
}

void LoftScreen::setLoftPeerAvatar(std::optional<LoftPeerAvatar> peer, int role, bool syncHeld) {
    if (role < 0 || role >= 10) return;
    if (peer) {
        const auto& room = loftGuestMap_ ? *loftGuestMap_ : map_;
        if (!std::isfinite(peer->x) || !std::isfinite(peer->y) || peer->x < 0 || peer->y < 0 ||
            peer->x >= room.width()*room.tileWidth() || peer->y >= room.height()*room.tileHeight()) return;
        if (!syncHeld && roomPeers_[role]) {
            peer->held = roomPeers_[role]->held;
        }
    } else {
        if (!localRoomRole() && role > 0) { disconnectUnoRole(role); pokerObjects_.disconnect(role); }
        offers_[role] = 0;
        decorOut_[role] = {};
    }
    auto& slot = roomPeers_[role];
    if (!peer || !slot || slot->name != peer->name) secondaryDirty_ = true;
    slot = std::move(peer);
    if (role == (localRoomRole() ? 0 : 1)) loftPeerAvatar_ = slot;
}

void LoftScreen::appendRoomState(json::Value& msg, int role) const {
    if (!role) {
        msg.set("decorAck",decorIn_.ack);
        msg.set("held", heldConsumableToJson(loftGuestAvatar_.heldConsumable()));
        return;
    }
    msg.set("role",role);
    msg.set("held", heldConsumableToJson(avatar_.heldConsumable()));
    auto& out = decorOut_[role];
    const auto seq = ++out.packet;
    msg.set("seq",seq);
    auto peers = json::Value::array();
    for (int i=1;i<10;++i) {
        const auto* p = roomPeer(i);
        if (!p || i == role) continue;
        auto row = json::Value::object();
        row.set("r",i);
        row.set("name",p->name);
        row.set("x",int(p->x));
        row.set("y",int(p->y));
        row.set("f",int(p->facing));
        row.set("a",double(p->animPhase));
        row.set("m",p->moving);
        row.set("s",p->sitting);
        if (p->held.active()) row.set("h", heldConsumableToJson(p->held));
        // Periodic refresh repairs a lost appearance without resending every pose.
        if (!out.look[i] || *out.look[i] != p->config || seq % 12 == i) {
            row.set("look",LoftMap::avatarJson(p->config));
            out.look[i] = p->config;
        }
        peers.push(std::move(row));
    }
    msg.set("peers",std::move(peers));

    if (out.pieces.empty()) {
        // Serialize once for all recipients of the current UI frame.
        if (!decorReaders_ || (decorReaders_ & (1u << role))) {
            publicDecor_ = loftRoomPublicSnapshot().dump();
            decorReaders_ = 0;
        }
        decorReaders_ |= 1u << role;
        if (out.baseline == publicDecor_ || publicDecor_.size() > kDecorLimit) return;
        out.pending = publicDecor_;
        out.sent = ++decorSequence_;
        // A single splice preserves the exact placement order, including reparenting.
        const auto& old = out.baseline;
        const auto& now = out.pending;
        const size_t shared = std::min(old.size(),now.size());
        size_t head=0, tail=0;
        while (head<shared && old[head]==now[head]) ++head;
        while (head && head<now.size() && (now[head]&0xc0)==0x80) --head;
        while (tail<shared-head && old[old.size()-1-tail]==now[now.size()-1-tail]) ++tail;
        while (tail && (now[now.size()-tail]&0xc0)==0x80) --tail;
        out.head = int(head);
        out.tail = int(tail);
        const size_t stop = now.size()-tail;
        do {
            size_t next = std::min(stop,head+kDecorChunk);
            while (next<stop && (now[next]&0xc0)==0x80) --next;
            out.pieces.push_back(now.substr(head,next-head));
            head=next;
        } while (head<stop);
    }
    auto delta = json::Value::object();
    delta.set("rev",out.sent);
    delta.set("base",out.ack);
    delta.set("head",out.head);
    delta.set("tail",out.tail);
    delta.set("n",int(out.pieces.size()));
    delta.set("i",int(out.next));
    delta.set("body",out.pieces[out.next]);
    out.next = (out.next+1)%out.pieces.size();
    msg.set("decor",std::move(delta));
}

void LoftScreen::readRoomState(const json::Value& msg, int role) {
    if (role) {
        if (role > 0 && role < 10 && msg.has("held") && roomPeers_[role]) {
            roomPeers_[role]->held = heldConsumableFromJson(msg["held"]);
            if (role == 1) loftPeerAvatar_ = roomPeers_[role];
        }
        auto& out = decorOut_[role];
        if (out.sent && !out.pieces.empty() && msg["decorAck"].asInt()==out.sent) {
            out.ack=out.sent;
            out.baseline=std::move(out.pending);
            out.pieces.clear();
            out.next=0;
        }
        return;
    }
    if (msg.has("held") && roomPeers_[0]) {
        roomPeers_[0]->held = heldConsumableFromJson(msg["held"]);
        loftPeerAvatar_ = roomPeers_[0];
    }
    const auto assigned=msg["role"].asInt();
    if (assigned<1 || assigned>9) return;
    setLocalRoomRole(int(assigned));
    if (msg["seq"].asInt()>decorIn_.packet && msg["peers"].isArray() && msg["peers"].items().size()<=8) {
        decorIn_.packet=msg["seq"].asInt();
        std::array<bool,10> seen{};
        for (const auto& row:msg["peers"].items()) {
            const auto i=row["r"].asInt();
            if (i<1 || i>9 || i==assigned || seen[i] || row["name"].asString().size()>128) continue;
            seen[i]=true;
            LoftPeerAvatar p;
            p.name=row["name"].str();
            p.x=float(row["x"].asNumber());
            p.y=float(row["y"].asNumber());
            p.facing=Facing(std::clamp<int64_t>(row["f"].asInt(),0,3));
            p.animPhase=float(std::clamp(row["a"].asNumber(),0.0,100.0));
            p.moving=row["m"].asBool();
            p.sitting=row["s"].asBool();
            if (row["h"].isObject()) p.held=heldConsumableFromJson(row["h"]);
            if (row["look"].isObject()) p.config=LoftMap::avatarFromJson(row["look"]);
            else if (roomPeer(i) && roomPeer(i)->name==p.name) p.config=roomPeer(i)->config;
            setLoftPeerAvatar(std::move(p),int(i),true);
        }
        for (int i=1;i<10;++i) if (!seen[i] && roomPeers_[i]) setLoftPeerAvatar(std::nullopt,i);
    }
    auto& in=decorIn_;
    const auto& d=msg["decor"];
    const auto rev=d["rev"].asInt(), n=d["n"].asInt(), i=d["i"].asInt();
    if (rev<=in.ack || d["base"].asInt()!=in.ack || n<1 || n>172 || i<0 || i>=n ||
        !d["body"].isString() || d["body"].asString().size()>kDecorChunk) return;
    if (rev!=in.receiving) {
        in.receiving=rev;
        in.pieces.assign(size_t(n),{});
    }
    if (in.pieces.size()!=size_t(n)) return;
    in.pieces[i]=d["body"].str();
    if (n>1 && std::any_of(in.pieces.begin(),in.pieces.end(),[](const auto& s){return s.empty();})) return;
    const size_t head=d["head"].asInt(-1), tail=d["tail"].asInt(-1);
    if (head>in.baseline.size() || tail>in.baseline.size()-head) return;
    auto next=in.baseline.substr(0,head);
    for (const auto& piece:in.pieces) next+=piece;
    next+=in.baseline.substr(in.baseline.size()-tail);
    if (next.size()>kDecorLimit) return;
    auto state=json::parse(next);
    if (!state || !(*state)["placements"].isArray() || !(*state)["style"].isObject()) return;
    setLoftGuestRoom(*state);
    in.baseline=std::move(next);
    in.ack=rev;
    in.pieces.clear();
}
