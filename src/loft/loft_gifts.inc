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
    revealAnimSec_ = 0.0f;
    claiming_ = false;
    focusBtn_ = 0;
    reveal_ = {};
}

void LoftGifts::update(float dt) {
    if (revealOpen_ && dt > 0.0f) {
        revealAnimSec_ = std::min(10.0f, revealAnimSec_ + dt);
    }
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
        if (item["messages"].isObject()) {
            for (const auto& [lk, lv] : item["messages"].members()) {
                if (lv.isString() && !lv.str().empty()) {
                    g.messages[lk] = lv.str();
                }
            }
        }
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
    if (rev.rewardKind == "booster") {
        rev.itemKey = rew["item"].str().empty() ? std::string("tcg_booster_pack") : rew["item"].str();
        rev.itemQty = std::max(1, static_cast<int>(rew["packs"].asInt(rew["amount"].asInt(target.amount))));
    } else {
        rev.itemKey = rew["item"].str().empty() ? rew["card"].str() : rew["item"].str();
        if (rev.itemKey.empty()) rev.itemKey = target.itemKey;
        rev.itemQty = std::max(1, static_cast<int>(rew["amount"].asInt(target.amount)));
    }

    if (reply["snapshot"].isObject()) {
        s.applyOnlineSnapshot(reply["snapshot"]);
    } else if (!pending_.empty() && pending_.front().id == target.id) {
        pending_.erase(pending_.begin());
    }

    reveal_ = std::move(rev);
    revealOpen_ = true;
    revealAnimSec_ = 0.0f;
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

void LoftGifts::renderOverlay(const LoftScreen& s, ui::Canvas& canvas, const ui::Fonts& fonts) const {
    if (!revealOpen_) return;
    const int cw = canvas.width(), ch = canvas.height();
    canvas.fillRect({0, 0, cw, ch}, ui::rgba(5, 8, 18, 208));

    const bool hasMore = !pending_.empty();
    const GiftOverlayLayout L = computeGiftOverlayLayout(cw, ch, hasMore);
    constexpr ui::Color kGold = ui::rgba(250, 204, 21);
    constexpr ui::Color kBrass = ui::rgba(225, 179, 91);
    constexpr ui::Color kCrimson = ui::rgba(190, 38, 62);
    constexpr ui::Color kCrimsonLight = ui::rgba(235, 72, 92);
    constexpr ui::Color kIvory = ui::rgba(255, 246, 228);
    constexpr ui::Color kMuted = ui::rgba(203, 213, 225);
    constexpr ui::Color kEmerald = ui::rgba(52, 211, 153);

    // Subtle unboxing progress (starts crisp even on static frame 0, animates smoothly live)
    const float t = (revealAnimSec_ <= 0.0001f) ? 1.0f : std::clamp(revealAnimSec_ / 0.85f, 0.0f, 1.0f);
    const float invT = 1.0f - t;
    const float easeOut = 1.0f - invT * invT * invT;
    const float pulse = 0.5f + 0.5f * std::sin(revealAnimSec_ * 3.8f);
    const int pcx = L.panel.x + L.panel.w / 2;
    const int pcy = L.panel.y + L.panel.h / 2;

    // Warm celebratory radial spotlight behind the royal gift showcase
    canvas.fillCircle(static_cast<float>(pcx), static_cast<float>(pcy - 20),
                      static_cast<float>(std::max(L.panel.w, L.panel.h)) * 0.58f,
                      ui::rgba(250, 204, 21, static_cast<uint8_t>(26 + 18 * easeOut)));
    canvas.fillCircle(static_cast<float>(pcx), static_cast<float>(L.rewardBox.y + L.rewardBox.h / 2),
                      static_cast<float>(L.rewardBox.w) * 0.42f * (0.6f + 0.4f * easeOut),
                      ui::rgba(255, 224, 130, static_cast<uint8_t>(38 * (1.0f - 0.35f * easeOut))));

    // Decorative orbiting starlight sparkles around the panel
    for (int sp = 0; sp < 14; ++sp) {
        const float ang = static_cast<float>(sp) * 0.4488f + revealAnimSec_ * 0.42f;
        const float rx = static_cast<float>(L.panel.w) * 0.54f + 16.0f * std::sin(revealAnimSec_ * 1.9f + sp);
        const float ry = static_cast<float>(L.panel.h) * 0.53f;
        const float sx = static_cast<float>(pcx) + std::cos(ang) * rx;
        const float sy = static_cast<float>(pcy) + std::sin(ang) * ry;
        const float sz = (sp % 3 == 0) ? 4.5f : 2.8f;
        canvas.fillCircle(sx, sy, sz, ui::withAlpha(sp % 2 == 0 ? kGold : kIvory, static_cast<uint8_t>(110 + 95 * pulse)));
    }

    // Ornate 9-sliced velvet & brass panel frame matching the Loft/TCG Astrolabe Kit
    const int rad = L.compact ? 18 : 22;
    canvas.fillRect({L.panel.x + 6, L.panel.y + 12, L.panel.w, L.panel.h}, ui::rgba(0, 0, 0, 190), rad);
    if (const auto* dockArt = online::loadOnlineUiArt(online::OnlineArtId::PanelSideDock)) {
        const int c = std::min({64, dockArt->w / 2, dockArt->h / 2, L.panel.w / 2, L.panel.h / 2});
        const int swMid = dockArt->w - 2 * c;
        const int shMid = dockArt->h - 2 * c;
        const int dwMid = L.panel.w - 2 * c;
        const int dhMid = L.panel.h - 2 * c;
        LoftRenderer::drawScaledSubImage(canvas, *dockArt, {0, 0, c, c}, {L.panel.x, L.panel.y, c, c});
        LoftRenderer::drawScaledSubImage(canvas, *dockArt, {dockArt->w - c, 0, c, c}, {L.panel.x + L.panel.w - c, L.panel.y, c, c});
        LoftRenderer::drawScaledSubImage(canvas, *dockArt, {0, dockArt->h - c, c, c}, {L.panel.x, L.panel.y + L.panel.h - c, c, c});
        LoftRenderer::drawScaledSubImage(canvas, *dockArt, {dockArt->w - c, dockArt->h - c, c, c}, {L.panel.x + L.panel.w - c, L.panel.y + L.panel.h - c, c, c});
        if (dwMid > 0) {
            LoftRenderer::drawScaledSubImage(canvas, *dockArt, {c, 0, swMid, c}, {L.panel.x + c, L.panel.y, dwMid, c});
            LoftRenderer::drawScaledSubImage(canvas, *dockArt, {c, dockArt->h - c, swMid, c}, {L.panel.x + c, L.panel.y + L.panel.h - c, dwMid, c});
        }
        if (dhMid > 0) {
            LoftRenderer::drawScaledSubImage(canvas, *dockArt, {0, c, c, shMid}, {L.panel.x, L.panel.y + c, c, dhMid});
            LoftRenderer::drawScaledSubImage(canvas, *dockArt, {dockArt->w - c, c, c, shMid}, {L.panel.x + L.panel.w - c, L.panel.y + c, c, dhMid});
        }
        if (dwMid > 0 && dhMid > 0) {
            LoftRenderer::drawScaledSubImage(canvas, *dockArt, {c, c, swMid, shMid}, {L.panel.x + c, L.panel.y + c, dwMid, dhMid});
        }
    } else {
        canvas.fillRect(L.panel, ui::rgba(14, 20, 38, 250), rad);
        canvas.strokeRect(L.panel, ui::withAlpha(kBrass, 225), 2, rad);
    }

    // Crimson & gold ceremonial ribbon bow crowning the top edge of the panel
    const int bowY = L.panel.y - 2;
    const int ribH = L.compact ? 6 : 8;
    canvas.fillRect({L.panel.x + 28, L.panel.y + 3, L.panel.w - 56, ribH}, kCrimson, ribH / 2);
    canvas.fillRect({L.panel.x + 28, L.panel.y + 3, L.panel.w - 56, 2}, ui::withAlpha(kGold, 200));
    canvas.fillCircle(static_cast<float>(pcx - 18), static_cast<float>(bowY + 4), 14.0f, kCrimson);
    canvas.fillCircle(static_cast<float>(pcx + 18), static_cast<float>(bowY + 4), 14.0f, kCrimson);
    canvas.strokeCircle(static_cast<float>(pcx - 18), static_cast<float>(bowY + 4), 14.0f, 1.8f, kGold);
    canvas.strokeCircle(static_cast<float>(pcx + 18), static_cast<float>(bowY + 4), 14.0f, 1.8f, kGold);
    canvas.fillCircle(static_cast<float>(pcx - 19), static_cast<float>(bowY + 1), 6.0f, kCrimsonLight);
    canvas.fillCircle(static_cast<float>(pcx + 17), static_cast<float>(bowY + 1), 6.0f, kCrimsonLight);
    canvas.fillCircle(static_cast<float>(pcx), static_cast<float>(bowY + 4), 9.0f, kGold);

    // Header with gently bouncing pixel-art gift box icon
    const int pad = L.compact ? 18 : 28;
    const int bounceDy = static_cast<int>(std::lround(-std::abs(std::sin(revealAnimSec_ * 5.2f)) * (1.0f - easeOut) * 14.0f));
    const int hIconSz = L.compact ? 42 : 52;
    const ui::Rect headerIcon{L.panel.x + pad, L.panel.y + (L.compact ? 18 : 24) + bounceDy, hIconSz, hIconSz};
    LoftRenderer::drawGiftBoxSprite(canvas, headerIcon);
    const int hTextX = headerIcon.x + headerIcon.w + (L.compact ? 12 : 16);
    const int hAvailW = L.panel.x + L.panel.w - pad - hTextX - (hasMore ? (L.compact ? 102 : 126) : 0);

    const std::string title = loftText("Presente da Equipe PSBox");
    const int tSz = L.compact ? 21 : 27;
    fonts.bold.drawTruncated(canvas, title, hTextX, L.panel.y + (L.compact ? 19 : 25),
                             tSz, std::max(40, hAvailW), kGold);
    if (!reveal_.gift.sender.empty()) {
        fonts.semibold.drawTruncated(canvas, reveal_.gift.sender, hTextX,
                                     L.panel.y + (L.compact ? 45 : 58), L.compact ? 13 : 15,
                                     std::max(40, hAvailW), kMuted);
    }
    if (hasMore) {
        const std::string badge = loftFormatText("+%1 na porta", std::to_string(pending_.size()));
        const int bfs = L.compact ? 12 : 14;
        const int bw = fonts.bold.measure(badge, bfs) + 22;
        const ui::Rect br{L.panel.x + L.panel.w - pad - bw, L.panel.y + (L.compact ? 24 : 32), bw, L.compact ? 26 : 32};
        canvas.fillRect(br, ui::rgba(190, 38, 62, 232), br.h / 2);
        canvas.strokeRect(br, kGold, 1, br.h / 2);
        fonts.bold.draw(canvas, badge, br.x + 11, fonts.bold.centeredY(br.y, br.h, bfs), bfs, kIvory);
    }

    // Custom message box (localized to current client language with clean fallback)
    auto toLowerAscii = [](std::string v) {
        for (char& ch : v) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            else if (ch == '_') ch = '-';
        }
        return v;
    };
    auto lookupGiftMsg = [&](const PendingGift& g) -> std::string {
        if (!g.messages.empty()) {
            const std::string curCode = toLowerAscii(ui::languageCode(ui::language()));
            const auto dash = curCode.find('-');
            const std::string curBase = (dash == std::string::npos) ? curCode : curCode.substr(0, dash);
            for (const auto& [lk, lv] : g.messages) {
                if (!lv.empty() && toLowerAscii(lk) == curCode) return lv;
            }
            for (const auto& [lk, lv] : g.messages) {
                const std::string low = toLowerAscii(lk);
                const auto ld = low.find('-');
                const std::string lb = (ld == std::string::npos) ? low : low.substr(0, ld);
                if (!lv.empty() && lb == curBase) return lv;
            }
            for (const char* fb : {"en", "pt-br", "pt"}) {
                for (const auto& [lk, lv] : g.messages) {
                    if (!lv.empty() && toLowerAscii(lk) == fb) return lv;
                }
            }
        }
        return g.message.empty() ? std::string(loftText("Obrigado por fazer parte do PSBox!")) : g.message;
    };
    canvas.fillRect(L.msgBox, ui::rgba(9, 16, 32, 232), 14);
    canvas.strokeRect(L.msgBox, ui::withAlpha(kBrass, 128), 1, 14);
    canvas.fillRect({L.msgBox.x + 14, L.msgBox.y + 1, L.msgBox.w - 28, 1}, ui::withAlpha(kGold, 80));
    const std::string msg = lookupGiftMsg(reveal_.gift);
    const int mfs = L.compact ? 15 : 18;
    const auto lines = wrapGiftText(fonts.semibold, msg, mfs, L.msgBox.w - 36, 3);
    int ly = L.msgBox.y + (L.msgBox.h - static_cast<int>(lines.size()) * (mfs + 6)) / 2;
    for (const auto& ln : lines) {
        fonts.semibold.drawTruncated(canvas, ln, L.msgBox.x + 18, ly, mfs, L.msgBox.w - 36, kIvory);
        ly += mfs + 6;
    }

    // Collector Reward Pedestal with radiant golden burst behind the item art
    canvas.fillRect(L.rewardBox, ui::rgba(8, 14, 28, 240), 16);
    canvas.strokeRect(L.rewardBox, ui::withAlpha(kGold, static_cast<uint8_t>(165 + 65 * pulse)), 2, 16);
    const int innerPad = L.compact ? 16 : 24;
    const int iconSz = std::clamp(L.rewardBox.h - innerPad * 2, 70, L.compact ? 90 : 122);
    const float popScale = (revealAnimSec_ <= 0.0001f) ? 1.0f : (0.78f + 0.22f * easeOut);
    const int scaledIconSz = std::max(48, static_cast<int>(std::lround(static_cast<float>(iconSz) * popScale)));
    const int iconCx = L.rewardBox.x + innerPad + iconSz / 2;
    const int iconCy = L.rewardBox.y + L.rewardBox.h / 2;
    // Soft radial aura behind the real graphic icon
    canvas.fillCircle(static_cast<float>(iconCx), static_cast<float>(iconCy),
                      static_cast<float>(iconSz) * 0.62f,
                      ui::rgba(250, 204, 21, static_cast<uint8_t>(28 + 26 * pulse)));
    canvas.fillCircle(static_cast<float>(iconCx), static_cast<float>(iconCy),
                      static_cast<float>(iconSz) * 0.42f,
                      ui::rgba(255, 248, 205, static_cast<uint8_t>(30 * easeOut)));

    const ui::Rect iconBox{
        iconCx - scaledIconSz / 2,
        iconCy - scaledIconSz / 2,
        scaledIconSz,
        scaledIconSz
    };
    const int tx = L.rewardBox.x + innerPad + iconSz + (L.compact ? 16 : 24);
    const int tw = std::max(40, L.rewardBox.x + L.rewardBox.w - innerPad - tx);
    const int midY = L.rewardBox.y + L.rewardBox.h / 2;
    const float animSec = revealAnimSec_;

    if (reveal_.rewardKind == "gold") {
        canvas.fillRect(iconBox, ui::rgba(42, 30, 12, 242), 18);
        canvas.strokeRect(iconBox, ui::withAlpha(kGold, 210), 2, 18);
        if (const auto* coin = online::loadOnlineUiArt(online::OnlineArtId::IconGoldCoin22)) {
            const int cSz = std::max(28, iconBox.w - 26);
            LoftRenderer::drawScaledSubImage(canvas, *coin, {0, 0, coin->w, coin->h},
                                             {iconBox.x + (iconBox.w - cSz) / 2, iconBox.y + (iconBox.h - cSz) / 2, cSz, cSz});
        } else {
            canvas.fillCircle(static_cast<float>(iconCx), static_cast<float>(iconCy),
                              static_cast<float>(iconBox.w) * 0.30f, kGold);
        }
        const std::string headline = "+" + giftFormatDots(reveal_.goldAmount) + " PSBox Gold";
        fonts.bold.drawTruncated(canvas, headline, tx, midY - (L.compact ? 22 : 28),
                                 L.compact ? 24 : 32, tw, kGold);
        fonts.semibold.drawTruncated(canvas, loftText("Creditado na sua conta"), tx,
                                     midY + (L.compact ? 10 : 12),
                                     L.compact ? 14 : 16, tw, kEmerald);
    } else if (reveal_.rewardKind == "furniture") {
        const auto pos = reveal_.itemKey.find('@');
        const std::string baseId = (pos == std::string::npos) ? reveal_.itemKey : reveal_.itemKey.substr(0, pos);
        if (const auto* spec = findFurnitureSpec(baseId)) {
            LoftRenderer::drawFurnitureThumbnail(canvas, fonts, iconBox, *spec, animSec);
        } else {
            canvas.fillRect(iconBox, ui::rgba(22, 28, 44, 240), 16);
            canvas.strokeRect(iconBox, ui::withAlpha(kGold, 150), 1, 16);
            LoftRenderer::drawGiftBoxSprite(canvas, {iconBox.x + 10, iconBox.y + 10, iconBox.w - 20, iconBox.h - 20});
        }
        const std::string name = giftFormatFurnitureDisplay(reveal_.itemKey) +
                                 (reveal_.itemQty > 1 ? (" ×" + std::to_string(reveal_.itemQty)) : "");
        fonts.bold.drawTruncated(canvas, name, tx, midY - (L.compact ? 22 : 26),
                                 L.compact ? 22 : 28, tw, kIvory);
        fonts.semibold.drawTruncated(canvas, loftText("Adicionado ao inventário"), tx,
                                     midY + (L.compact ? 10 : 12),
                                     L.compact ? 14 : 16, tw, kEmerald);
    } else if (reveal_.rewardKind == "card") {
        const auto pos = reveal_.itemKey.find('@');
        const std::string baseId = (pos == std::string::npos) ? reveal_.itemKey : reveal_.itemKey.substr(0, pos);
        const std::string suffix = (pos == std::string::npos) ? "" : reveal_.itemKey.substr(pos + 1);
        const int cardH = std::clamp(L.rewardBox.h - (L.compact ? 18 : 26), 72, L.compact ? 96 : 126);
        const int cardW = std::max(50, (cardH * 5) / 7);
        const ui::Rect cardRect{iconCx - cardW / 2, iconCy - cardH / 2, cardW, cardH};
        if (const auto* def = tcg::TcgCatalog::shared().findCard(baseId)) {
            tcg::TcgCardRenderOptions opt{};
            opt.compact = true;
            opt.foil = (suffix == "foil");
            opt.fullArt = (suffix == "fullart");
            opt.cornerRadius = 6;
            tcg::drawTcgCard(canvas, fonts, tcg::TcgCatalog::shared(), *def, cardRect, animSec, opt);
        } else {
            tcg::drawTcgCardBack(canvas, fonts, cardRect, animSec, true, kGold);
        }
        const std::string name = giftFormatCardDisplay(reveal_.itemKey) +
                                 (reveal_.itemQty > 1 ? (" ×" + std::to_string(reveal_.itemQty)) : "");
        fonts.bold.drawTruncated(canvas, name, tx, midY - (L.compact ? 22 : 26),
                                 L.compact ? 19 : 24, tw, kGold);
        fonts.semibold.drawTruncated(canvas, loftText("Adicionada à coleção TCG"), tx,
                                     midY + (L.compact ? 10 : 12),
                                     L.compact ? 14 : 16, tw, kEmerald);
    } else if (reveal_.rewardKind == "avatar") {
        auto hexVal = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            return -1;
        };
        auto parseHexColor = [&](const std::string& h, ui::Color& out) -> bool {
            if (h.size() != 7 || h[0] != '#') return false;
            int r1 = hexVal(h[1]), r2 = hexVal(h[2]);
            int g1 = hexVal(h[3]), g2 = hexVal(h[4]);
            int b1 = hexVal(h[5]), b2 = hexVal(h[6]);
            if (r1 < 0 || r2 < 0 || g1 < 0 || g2 < 0 || b1 < 0 || b2 < 0) return false;
            out = ui::rgba(static_cast<uint8_t>(r1 * 16 + r2),
                           static_cast<uint8_t>(g1 * 16 + g2),
                           static_cast<uint8_t>(b1 * 16 + b2));
            return true;
        };
        AvatarConfig previewCfg = s.map_.avatarConfig();
        std::string thumbCat = "outfit";
        std::string thumbId = reveal_.itemKey;
        std::string dispName = reveal_.itemKey;
        const auto c1 = reveal_.itemKey.find(':');
        if (c1 != std::string::npos) {
            const std::string kPrefix = reveal_.itemKey.substr(0, c1);
            const std::string kRest = reveal_.itemKey.substr(c1 + 1);
            if (kPrefix == "outfit_color") {
                const auto c2 = kRest.find(':');
                const std::string piece = (c2 == std::string::npos) ? kRest : kRest.substr(0, c2);
                const std::string hexStr = (c2 == std::string::npos) ? "" : kRest.substr(c2 + 1);
                previewCfg.outfitStyle = piece;
                ui::Color col = ui::rgba(220, 38, 38);
                if (parseHexColor(hexStr, col)) previewCfg.outfitColor = col;
                thumbCat = isFullCostumeOutfit(piece) ? "costume" : "outfit";
                thumbId = piece;
                const auto* spec = findAvatarOption("outfit", piece);
                dispName = spec ? std::string(loftText(spec->name)) : piece;
                std::string cName;
                if (LoftMap::isStandardOutfitPresetColor(previewCfg.outfitColor, &cName) && !cName.empty()) {
                    dispName += std::string(" (") + loftText(cName) + ")";
                } else if (!hexStr.empty()) {
                    dispName += " (" + hexStr + ")";
                }
            } else if (kPrefix == "outfit_all") {
                previewCfg.outfitStyle = kRest;
                thumbCat = isFullCostumeOutfit(kRest) ? "costume" : "outfit";
                thumbId = kRest;
                const auto* spec = findAvatarOption("outfit", kRest);
                dispName = (spec ? std::string(loftText(spec->name)) : kRest) + loftText(" (Todas as cores)");
            } else {
                thumbCat = (isFullCostumeOutfit(kRest) && kPrefix == "outfit") ? "costume" : kPrefix;
                thumbId = kRest;
                if (const auto* spec = findAvatarOption(kPrefix, kRest)) {
                    dispName = loftText(spec->name);
                } else {
                    dispName = kRest;
                }
            }
        }
        canvas.fillRect(iconBox, ui::rgba(22, 28, 44, 240), 16);
        canvas.strokeRect(iconBox, ui::withAlpha(kGold, 190), 2, 16);
        LoftRenderer::drawAvatarPartThumbnail(canvas, {iconBox.x + 4, iconBox.y + 4, iconBox.w - 8, iconBox.h - 8},
                                              previewCfg, thumbCat, thumbId);
        fonts.bold.drawTruncated(canvas, dispName, tx, midY - (L.compact ? 22 : 26),
                                 L.compact ? 21 : 26, tw, kGold);
        fonts.semibold.drawTruncated(canvas, loftText("Desbloqueado no Editor de Avatar"), tx,
                                     midY + (L.compact ? 10 : 12),
                                     L.compact ? 14 : 16, tw, kEmerald);
    } else {
        if (const auto* boosterSpec = findFurnitureSpec("tcg_booster_pack")) {
            LoftRenderer::drawFurnitureThumbnail(canvas, fonts, iconBox, *boosterSpec, animSec);
        } else {
            canvas.fillRect(iconBox, ui::rgba(24, 34, 72, 240), 16);
            canvas.strokeRect(iconBox, ui::withAlpha(kGold, 190), 2, 16);
            LoftRenderer::drawGiftBoxSprite(canvas, {iconBox.x + 12, iconBox.y + 12, iconBox.w - 24, iconBox.h - 24});
        }
        const int qty = std::max(1, reveal_.itemQty);
        const std::string head = (qty > 1)
            ? loftFormatText("Booster PSBox TCG ×%1", std::to_string(qty))
            : loftText("Booster PSBox TCG");
        fonts.bold.drawTruncated(canvas, head, tx, midY - (L.compact ? 22 : 26),
                                 L.compact ? 21 : 27, tw, kGold);
        fonts.semibold.drawTruncated(canvas, loftText("Adicionado ao inventário · Abra no Inventário do Loft"), tx,
                                     midY + (L.compact ? 10 : 12),
                                     L.compact ? 13 : 15, tw, kEmerald);
    }

    // Bespoke sculpted plaque action buttons matching the Loft/TCG visual kit
    if (hasMore) {
        online::drawOnlinePlaqueButton(canvas, fonts, L.primaryBtn, online::OnlineArtId::PlaqueHeroIdle,
                                       loftText("Próximo presente"), focusBtn_ == 0, kGold, false,
                                       L.compact ? 15 : 18, revealAnimSec_, focusBtn_ == 0);
        online::drawOnlinePlaqueButton(canvas, fonts, L.closeBtn, online::OnlineArtId::PlaqueModalCancel,
                                       loftText("Fechar"), focusBtn_ == 1, kBrass, false,
                                       L.compact ? 15 : 18, revealAnimSec_);
    } else {
        online::drawOnlinePlaqueButton(canvas, fonts, L.primaryBtn, online::OnlineArtId::PlaqueHeroIdle,
                                       loftText("Fechar"), true, kGold, false,
                                       L.compact ? 15 : 18, revealAnimSec_, true);
    }
}
