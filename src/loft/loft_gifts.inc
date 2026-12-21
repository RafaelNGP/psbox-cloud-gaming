// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Included inside src/loft/loft_screen.cpp within namespace xc::loft.

namespace {

std::string giftFormatDots(int v) {
    bool neg = v < 0;
    uint64_t n = static_cast<uint64_t>(neg ? -static_cast<int64_t>(v) : static_cast<int64_t>(v));
    std::string raw = std::to_string(n);
    std::string out;
    int cnt = 0;
    for (int i = static_cast<int>(raw.size()) - 1; i >= 0; --i) {
        if (cnt > 0 && (cnt % 3) == 0) out.push_back('.');
        out.push_back(raw[static_cast<size_t>(i)]);
        ++cnt;
    }
    std::reverse(out.begin(), out.end());
    return neg ? ("-" + out) : out;
}

std::string giftRarityLabel(tcg::TcgRarity r) {
    switch (r) {
    case tcg::TcgRarity::Common:    return loftText("Comum");
    case tcg::TcgRarity::Uncommon:  return loftText("Incomum");
    case tcg::TcgRarity::Rare:      return loftText("Rara");
    case tcg::TcgRarity::Epic:      return loftText("Épica");
    case tcg::TcgRarity::Legendary: return loftText("Lendária");
    }
    return loftText("Comum");
}

std::string giftFormatCardDisplay(const std::string& fullKey) {
    const auto pos = fullKey.find('@');
    const std::string baseId = pos == std::string::npos ? fullKey : fullKey.substr(0, pos);
    const std::string suffix = pos == std::string::npos ? "" : fullKey.substr(pos + 1);
    const auto* def = tcg::TcgCatalog::shared().findCard(baseId);
    std::string out = def ? def->name : baseId;
    if (def) out += " [" + giftRarityLabel(def->rarity) + "]";
    if (suffix == "foil") out += " · Foil";
    else if (suffix == "fullart") out += " · Full-Art";
    return out;
}

std::string giftFormatFurnitureDisplay(const std::string& fullKey) {
    const auto pos = fullKey.find('@');
    const std::string baseId = pos == std::string::npos ? fullKey : fullKey.substr(0, pos);
    if (const auto* spec = findFurnitureSpec(baseId)) {
        return loftText(spec->name);
    }
    return baseId;
}

std::vector<std::string> wrapGiftText(const ui::Font& font, const std::string& text, int fontSize, int maxW, int maxLines) {
    std::vector<std::string> lines;
    if (text.empty() || maxW <= 20 || maxLines <= 0) return lines;
    std::string cur;
    size_t i = 0;
    while (i < text.size() && static_cast<int>(lines.size()) < maxLines) {
        while (i < text.size() && text[i] == ' ') ++i;
        size_t j = i;
        while (j < text.size() && text[j] != ' ') ++j;
        if (j == i) break;
        std::string word = text.substr(i, j - i);
        i = j;
        std::string cand = cur.empty() ? word : (cur + " " + word);
        if (cur.empty() || font.measure(cand, fontSize) <= maxW) {
            cur = std::move(cand);
        } else {
            lines.push_back(std::move(cur));
            cur = std::move(word);
        }
    }
    if (!cur.empty() && static_cast<int>(lines.size()) < maxLines) {
        lines.push_back(std::move(cur));
    }
    return lines;
}

struct GiftOverlayLayout {
    bool compact = false;
    ui::Rect panel{};
    ui::Rect msgBox{};
    ui::Rect rewardBox{};
    ui::Rect primaryBtn{};
    ui::Rect closeBtn{};
    bool hasTwoButtons = false;
};

GiftOverlayLayout computeGiftOverlayLayout(int cw, int ch, bool hasMore) {
    GiftOverlayLayout L{};
    L.compact = (cw < 760 || ch < 540);
    L.hasTwoButtons = hasMore;
    const int pw = std::min(760, cw - 36);
    const int ph = std::min(520, ch - 44);
    L.panel = {(cw - pw) / 2, (ch - ph) / 2, pw, ph};
    const int pad = L.compact ? 18 : 28;
    const int cx = L.panel.x + pad;
    const int cwIn = pw - 2 * pad;
    const int btnH = L.compact ? 44 : 52;
    const int btnY = L.panel.y + ph - btnH - (L.compact ? 16 : 22);

    const int msgY = L.panel.y + (L.compact ? 72 : 92);
    const int msgH = L.compact ? 74 : 92;
    L.msgBox = {cx, msgY, cwIn, msgH};

    const int rewY = msgY + msgH + (L.compact ? 12 : 16);
    const int rewH = std::max(100, btnY - rewY - (L.compact ? 14 : 20));
    L.rewardBox = {cx, rewY, cwIn, rewH};

    if (hasMore) {
        const int gap = L.compact ? 12 : 16;
        const int bw = (cwIn - gap) / 2;
        L.primaryBtn = {cx, btnY, bw, btnH};
        L.closeBtn = {cx + bw + gap, btnY, bw, btnH};
    } else {
        const int bw = std::min(280, cwIn);
        L.primaryBtn = {L.panel.x + (pw - bw) / 2, btnY, bw, btnH};
        L.closeBtn = {};
    }
    return L;
}

bool giftPtIn(int x, int y, ui::Rect r) {
    return r.w > 0 && r.h > 0 && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

} // namespace

void LoftGifts::reset() {
    pending_.clear();
    revealOpen_ = false;
    claiming_ = false;
    focusBtn_ = 0;
    reveal_ = {};
}

void LoftGifts::syncOnlineSnapshot(const json::Value& snapshot) {
    if (snapshot.isNull()) {
        pending_.clear();
        return;
    }
    if (!snapshot["pendingGifts"].isArray()) return;
    pending_.clear();
    for (const auto& item : snapshot["pendingGifts"].items()) {
        if (!item.isObject()) continue;
        PendingGift g;
        g.id = static_cast<int>(item["id"].asInt(0));
        if (g.id <= 0) continue;
        g.campaignId = item["campaignId"].str();
        g.sender = item["sender"].str();
        g.kind = item["kind"].str();
        g.itemKey = item["itemKey"].str();
        g.amount = std::max(1, static_cast<int>(item["amount"].asInt(1)));
        g.message = item["message"].str();
        g.createdAt = item["createdAt"].asInt(0);
        pending_.push_back(std::move(g));
    }
}

bool LoftGifts::atSoloDoorGift(const LoftScreen& s) const {
    if (!s.loftRoomCode_.empty() || s.privateLoftRoomActive_ || s.loftGuestMap_) return false;
    if (pending_.empty() || s.avatar_.isSitting()) return false;
    const auto& room = s.map_;
    if (room.width() < 15) return false;
    const float tx = s.avatar_.x() / static_cast<float>(room.tileWidth());
    const float ty = s.avatar_.y() / static_cast<float>(room.tileHeight());
    return tx >= 10.2f && tx <= 14.8f && ty >= static_cast<float>(room.height()) - 2.9f;
}

std::string LoftGifts::prompt(const LoftScreen& s) const {
    if (!atSoloDoorGift(s)) return {};
    if (pending_.size() > 1) {
        return loftFormatText("Abrir presente (%1)", std::to_string(pending_.size()));
    }
    return loftText("Abrir presente");
}

bool LoftGifts::claimNext(LoftScreen& s) {
    if (claiming_ || pending_.empty()) return false;
    if (!s.onlineAccount_ || !s.onlineWriter) {
        s.showToast(loftText("Presente indisponível offline."));
        return true;
    }
    claiming_ = true;
    const PendingGift target = pending_.front();
    auto body = json::Value::object();
    body.set("giftId", target.id);
    auto req = json::Value::object();
    req.set("giftClaim", std::move(body));
    const json::Value reply = s.onlineWriter(std::move(req));
    claiming_ = false;

    if (reply.isNull()) {
        s.showToast(loftText("Não foi possível abrir o presente agora."));
        return true;
    }
    if (reply.has("error")) {
        const std::string err = reply["error"].str();
        if (err == "inventory_full") {
            s.showToast(loftText("Inventário cheio! Libere espaço para abrir este presente."));
        } else {
            s.showToast(loftText("Não foi possível abrir o presente agora."));
        }
        return true;
    }

    ClaimedGiftReveal rev{};
    rev.gift = target;
    rev.alreadyClaimed = reply["alreadyClaimed"].asBool(false);
    const auto& rew = reply["reward"];
    rev.rewardKind = rew["kind"].str().empty() ? target.kind : rew["kind"].str();
    rev.goldAmount = static_cast<int>(rew["gold"].asInt(target.kind == "gold" ? target.amount : 0));
    rev.itemKey = rew["item"].str().empty() ? rew["card"].str() : rew["item"].str();
    if (rev.itemKey.empty()) rev.itemKey = target.itemKey;
    rev.itemQty = static_cast<int>(rew["amount"].asInt(target.amount));
    if (rew["pulls"].isArray()) {
        for (const auto& p : rew["pulls"].items()) {
            if (!p.isObject()) continue;
            rev.pulls.push_back({p["card"].str(), p["new"].asBool(false)});
        }
    }

    if (reply["snapshot"].isObject()) {
        s.applyOnlineSnapshot(reply["snapshot"]);
    } else if (!pending_.empty() && pending_.front().id == target.id) {
        pending_.erase(pending_.begin());
    }

    reveal_ = std::move(rev);
    revealOpen_ = true;
    focusBtn_ = 0;
    s.secondaryDirty_ = true;
    return true;
}

void LoftGifts::handleOverlayInput(LoftScreen& s, const ui::NavInput& nav) {
    if (!revealOpen_) return;
    if (nav.back || nav.esc) {
        revealOpen_ = false;
        s.secondaryDirty_ = true;
        return;
    }
    const bool hasMore = !pending_.empty();
    if (hasMore && (nav.left || nav.right || nav.up || nav.down)) {
        focusBtn_ = 1 - focusBtn_;
        s.secondaryDirty_ = true;
        return;
    }
    if (nav.accept) {
        if (hasMore && focusBtn_ == 0) {
            revealOpen_ = false;
            claimNext(s);
        } else {
            revealOpen_ = false;
        }
        s.secondaryDirty_ = true;
    }
}

bool LoftGifts::handleOverlayPointer(LoftScreen& s, int x, int y, bool clicked, int cw, int ch) {
    if (!revealOpen_) return false;
    const bool hasMore = !pending_.empty();
    const GiftOverlayLayout L = computeGiftOverlayLayout(cw, ch, hasMore);
    if (!clicked) {
        int prev = focusBtn_;
        if (hasMore && giftPtIn(x, y, L.primaryBtn)) focusBtn_ = 0;
        else if (hasMore && giftPtIn(x, y, L.closeBtn)) focusBtn_ = 1;
        else if (!hasMore && giftPtIn(x, y, L.primaryBtn)) focusBtn_ = 0;
        if (prev != focusBtn_) s.secondaryDirty_ = true;
        return true;
    }
    if (!giftPtIn(x, y, L.panel)) {
        revealOpen_ = false;
        s.secondaryDirty_ = true;
        return true;
    }
    if (hasMore && giftPtIn(x, y, L.primaryBtn)) {
        revealOpen_ = false;
        claimNext(s);
    } else if ((hasMore && giftPtIn(x, y, L.closeBtn)) || (!hasMore && giftPtIn(x, y, L.primaryBtn))) {
        revealOpen_ = false;
    }
    s.secondaryDirty_ = true;
    return true;
}

void LoftGifts::renderOverlay(const LoftScreen& /*s*/, ui::Canvas& canvas, const ui::Fonts& fonts) const {
    if (!revealOpen_) return;
    const int cw = canvas.width(), ch = canvas.height();
    canvas.fillRect({0, 0, cw, ch}, ui::rgba(6, 8, 16, 192));

    const bool hasMore = !pending_.empty();
    const GiftOverlayLayout L = computeGiftOverlayLayout(cw, ch, hasMore);
    constexpr ui::Color kGold = ui::rgba(250, 204, 21);
    constexpr ui::Color kCrimson = ui::rgba(190, 38, 62);
    constexpr ui::Color kIvory = ui::rgba(255, 246, 228);
    constexpr ui::Color kMuted = ui::rgba(203, 213, 225);
    constexpr ui::Color kEmerald = ui::rgba(52, 211, 153);

    const int rad = L.compact ? 18 : 24;
    canvas.fillRect({L.panel.x, L.panel.y + 10, L.panel.w, L.panel.h}, ui::rgba(0, 0, 0, 180), rad);
    canvas.fillRect(L.panel, ui::rgba(20, 18, 34, 248), rad);
    canvas.strokeRect(L.panel, ui::withAlpha(kGold, 220), 2, rad);
    // Decorative top ribbon stripe
    canvas.fillRect({L.panel.x + 2, L.panel.y + 2, L.panel.w - 4, L.compact ? 8 : 10}, kCrimson, rad);

    // Header
    const std::string title = loftText("Presente da Equipe PSBox");
    const int tSz = L.compact ? 22 : 28;
    const int pad = L.compact ? 18 : 28;
    fonts.bold.drawTruncated(canvas, title, L.panel.x + pad, L.panel.y + (L.compact ? 20 : 28),
                             tSz, L.panel.w - 2 * pad - (hasMore ? 96 : 0), kGold);
    if (!reveal_.gift.sender.empty()) {
        fonts.semibold.drawTruncated(canvas, reveal_.gift.sender, L.panel.x + pad,
                                     L.panel.y + (L.compact ? 48 : 62), L.compact ? 13 : 15,
                                     L.panel.w - 2 * pad, kMuted);
    }
    if (hasMore) {
        const std::string badge = loftFormatText("+%1 na porta", std::to_string(pending_.size()));
        const int bfs = L.compact ? 12 : 14;
        const int bw = fonts.bold.measure(badge, bfs) + 20;
        const ui::Rect br{L.panel.x + L.panel.w - pad - bw, L.panel.y + (L.compact ? 22 : 30), bw, L.compact ? 26 : 30};
        canvas.fillRect(br, ui::rgba(190, 38, 62, 225), br.h / 2);
        canvas.strokeRect(br, kGold, 1, br.h / 2);
        fonts.bold.draw(canvas, badge, br.x + 10, fonts.bold.centeredY(br.y, br.h, bfs), bfs, kIvory);
    }

    // Custom message box
    canvas.fillRect(L.msgBox, ui::rgba(32, 28, 48, 225), 14);
    canvas.strokeRect(L.msgBox, ui::withAlpha(kGold, 110), 1, 14);
    const std::string msg = reveal_.gift.message.empty() ? std::string(loftText("Obrigado por fazer parte do PSBox!")) : reveal_.gift.message;
    const int mfs = L.compact ? 15 : 18;
    const auto lines = wrapGiftText(fonts.semibold, msg, mfs, L.msgBox.w - 32, 3);
    int ly = L.msgBox.y + (L.msgBox.h - static_cast<int>(lines.size()) * (mfs + 6)) / 2;
    for (const auto& ln : lines) {
        fonts.semibold.drawTruncated(canvas, ln, L.msgBox.x + 16, ly, mfs, L.msgBox.w - 32, kIvory);
        ly += mfs + 6;
    }

    // Reward showcase box
    canvas.fillRect(L.rewardBox, ui::rgba(12, 16, 28, 236), 16);
    canvas.strokeRect(L.rewardBox, ui::withAlpha(kGold, 165), 1, 16);
    const int rx = L.rewardBox.x + 22;
    const int rw = L.rewardBox.w - 44;

    if (reveal_.rewardKind == "gold") {
        if (const auto* coin = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin22)) {
            canvas.drawImage(*coin, rx, L.rewardBox.y + (L.rewardBox.h - 22) / 2);
        }
        const std::string headline = "+" + giftFormatDots(reveal_.goldAmount) + " PSBox Gold";
        fonts.bold.drawTruncated(canvas, headline, rx + 36, L.rewardBox.y + L.rewardBox.h / 2 - (L.compact ? 22 : 28),
                                 L.compact ? 24 : 32, rw - 36, kGold);
        fonts.semibold.drawTruncated(canvas, loftText("Creditado na sua conta"), rx + 36,
                                     L.rewardBox.y + L.rewardBox.h / 2 + (L.compact ? 10 : 12),
                                     L.compact ? 14 : 16, rw - 36, kEmerald);
    } else if (reveal_.rewardKind == "furniture") {
        const std::string name = giftFormatFurnitureDisplay(reveal_.itemKey) +
                                 (reveal_.itemQty > 1 ? (" ×" + std::to_string(reveal_.itemQty)) : "");
        fonts.bold.drawTruncated(canvas, name, rx, L.rewardBox.y + L.rewardBox.h / 2 - (L.compact ? 22 : 26),
                                 L.compact ? 22 : 28, rw, kIvory);
        fonts.semibold.drawTruncated(canvas, loftText("Adicionado ao inventário"), rx,
                                     L.rewardBox.y + L.rewardBox.h / 2 + (L.compact ? 10 : 12),
                                     L.compact ? 14 : 16, rw, kEmerald);
    } else if (reveal_.rewardKind == "card") {
        const std::string name = giftFormatCardDisplay(reveal_.itemKey) +
                                 (reveal_.itemQty > 1 ? (" ×" + std::to_string(reveal_.itemQty)) : "");
        fonts.bold.drawTruncated(canvas, name, rx, L.rewardBox.y + L.rewardBox.h / 2 - (L.compact ? 22 : 26),
                                 L.compact ? 19 : 24, rw, kGold);
        fonts.semibold.drawTruncated(canvas, loftText("Adicionada à coleção TCG"), rx,
                                     L.rewardBox.y + L.rewardBox.h / 2 + (L.compact ? 10 : 12),
                                     L.compact ? 14 : 16, rw, kEmerald);
    } else {
        const std::string head = loftFormatText("Booster PSBox TCG ×%1", std::to_string(std::max(1, reveal_.itemQty)));
        fonts.bold.drawTruncated(canvas, head, rx, L.rewardBox.y + (L.compact ? 12 : 16), L.compact ? 18 : 22, rw, kGold);
        int py = L.rewardBox.y + (L.compact ? 38 : 48);
        const int rowH = L.compact ? 20 : 24;
        const size_t maxRows = static_cast<size_t>(std::max(1, (L.rewardBox.y + L.rewardBox.h - py - 10) / rowH));
        for (size_t i = 0; i < std::min(maxRows, reveal_.pulls.size()); ++i) {
            std::string ln = giftFormatCardDisplay(reveal_.pulls[i].cardKey);
            if (reveal_.pulls[i].isNew) ln += std::string("  ★ ") + loftText("NOVO");
            fonts.semibold.drawTruncated(canvas, ln, rx, py, L.compact ? 13 : 15, rw,
                                         reveal_.pulls[i].isNew ? kEmerald : kIvory);
            py += rowH;
        }
    }

    auto drawBtn = [&](ui::Rect r, const std::string& label, bool focused, bool primary) {
        const int br = 12;
        ui::Color fill = primary
            ? (focused ? ui::rgba(190, 38, 62, 248) : ui::rgba(130, 26, 44, 232))
            : (focused ? ui::rgba(58, 48, 86, 245) : ui::rgba(28, 26, 44, 224));
        canvas.fillRect(r, fill, br);
        canvas.strokeRect(r, focused ? kGold : ui::withAlpha(kGold, 115), focused ? 2 : 1, br);
        const int bfs = L.compact ? 16 : 19;
        const int tw = fonts.bold.measure(label, bfs);
        fonts.bold.drawTruncated(canvas, label, r.x + std::max(8, (r.w - tw) / 2),
                                 fonts.bold.centeredY(r.y, r.h, bfs), bfs, r.w - 16, kIvory);
    };

    if (hasMore) {
        drawBtn(L.primaryBtn, loftText("Próximo presente"), focusBtn_ == 0, true);
        drawBtn(L.closeBtn, loftText("Fechar"), focusBtn_ == 1, false);
    } else {
        drawBtn(L.primaryBtn, loftText("Fechar"), true, true);
    }
}
