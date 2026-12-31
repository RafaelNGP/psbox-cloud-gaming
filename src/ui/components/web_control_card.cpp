// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "ui/components/web_control_card.h"
#include "app/web_server.h"
#include "platform/platform.h"
#include "ui/app_ui_internal.h"

#include <algorithm>

namespace xc::ui {

std::string WebControlCard::resolveUrl(const std::string& customUrl, const std::string& path) {
    if (!customUrl.empty()) return customUrl;
    if (!app::isWebServerRunning()) return {};
    std::string base = app::webServerUrl();
    if (base.empty()) return {};
    return base + path;
}

std::string WebControlCard::resolveQrUrl(const std::string& customUrl, const std::string& path) {
    return app::appendWebServerToken(resolveUrl(customUrl, path));
}

void WebControlCard::draw(Canvas& c, const Fonts& fonts) const {
    draw(c, fonts, opts_);
}

void WebControlCard::draw(Canvas& c, const Fonts& fonts, const Options& opts) const {
    const Rect card{opts.x, opts.y, opts.w, opts.h};
    c.fillRect(card, opts.bgColor, opts.cornerRadius);
    if (opts.showBorder) {
        c.strokeRect(card, opts.borderColor, 2, opts.cornerRadius);
    }

    int cy = card.y + 30;

    // Canonical Title (tr(Str::WebControlTitle))
    int titlePx = (card.w < 440) ? 24 : 26;
    std::string title = fonts.bold.fit(tr(Str::WebControlTitle), titlePx, card.w - 32);
    int tw = fonts.bold.measure(title, titlePx);
    fonts.bold.draw(c, title, card.x + (card.w - tw) / 2, cy, titlePx, kWhite);
    cy += fonts.bold.scaledPx(titlePx) + 12;

    // Canonical Description (tr(Str::WebControlDesc)) with proper lateral padding
    int descPx = (card.w < 440) ? 15 : 16;
    auto lines = fonts.regular.wrap(tr(Str::WebControlDesc), descPx, card.w - 48, 4);
    const int descStep = fonts.regular.scaledPx(descPx) + 6;
    for (const auto& l : lines) {
        int lw = fonts.regular.measure(l, descPx);
        fonts.regular.draw(c, l, card.x + (card.w - lw) / 2, cy, descPx, kGray);
        cy += descStep;
    }
    cy += 12;

    std::string displayUrl = resolveUrl(opts.url, opts.path);
    if (displayUrl.empty()) {
        int offPx = (card.w < 440) ? 18 : 20;
        std::string offLbl = fonts.semibold.fit(tr(Str::AccountDisconnected), offPx, card.w - 48);
        int ow = fonts.semibold.measure(offLbl, offPx);
        int midY = cy + std::max(0, (card.y + card.h - 24 - cy) / 2);
        fonts.semibold.draw(c, offLbl, card.x + (card.w - ow) / 2, midY, offPx, kDim);
        return;
    }
    std::string qrTargetUrl = resolveQrUrl(opts.url, opts.path);
    std::string pairCode = app::webServerPairingCode();

    // Compute available space for QR code, bottom URL pill, and optional manual pairing code
    int pillH = opts.showPill ? 40 : 0;
    int codeH = (opts.showPill && !pairCode.empty()) ? 24 : 0;
    int bottomPad = 18;
    int codeY = card.y + card.h - bottomPad - codeH;
    int pillY = (codeH > 0 ? codeY - 6 : card.y + card.h - bottomPad) - pillH;

    int availH = (opts.showPill ? pillY : (card.y + card.h - bottomPad)) - cy;
    int targetQr = std::clamp(std::min(card.w - 80, availH - 18), 180, 320);

    // Encode to determine exact card width
    uint8_t qrBuf[qrcodegen_BUFFER_LEN_MAX], tmpBuf[qrcodegen_BUFFER_LEN_MAX];
    int qrCardW = targetQr + 40;
    if (qrcodegen_encodeText(qrTargetUrl.c_str(), tmpBuf, qrBuf, qrcodegen_Ecc_LOW,
                             qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true)) {
        int n = qrcodegen_getSize(qrBuf);
        int mod = targetQr / (n + 2);
        qrCardW = mod * (n + 2) + 40;
    }

    int qrTop = cy + std::max(0, (availH - qrCardW) / 2);
    int qrRight = card.x + (card.w + qrCardW) / 2;
    drawQr(c, qrTargetUrl, qrRight, qrTop, targetQr, qrcodegen_Ecc_LOW);

    // Bottom URL pill + manual pairing code
    if (opts.showPill) {
        Rect pill{card.x + 32, pillY, card.w - 64, pillH};
        c.fillRect(pill, rgba(0, 0, 0, 140), 12);
        c.strokeRect(pill, rgba(255, 255, 255, 40), 1, 12);

        int urlPx = (card.w < 440) ? 16 : 19;
        std::string urlDisp = fonts.semibold.fit(displayUrl, urlPx, pill.w - 20);
        int uw = fonts.semibold.measure(urlDisp, urlPx);
        fonts.semibold.draw(c, urlDisp, pill.x + (pill.w - uw) / 2,
                            fonts.semibold.centeredY(pill.y, pill.h, urlPx), urlPx, rgba(74, 222, 128));

        if (!pairCode.empty()) {
            int codePx = (card.w < 440) ? 13 : 15;
            std::string codeLabel = fonts.semibold.fit("PIN: " + pairCode, codePx, card.w - 48);
            int cw = fonts.semibold.measure(codeLabel, codePx);
            fonts.semibold.draw(c, codeLabel, card.x + (card.w - cw) / 2,
                                fonts.semibold.centeredY(codeY, codeH, codePx), codePx, rgba(226, 232, 240));
        }
    }
}

void WebControlCard::drawCard(Canvas& c, const Fonts& fonts, int x, int y, int w, int h,
                             const std::string& customUrl, const std::string& path) {
    Options opts;
    opts.x = x;
    opts.y = y;
    opts.w = w;
    opts.h = h;
    opts.url = customUrl;
    opts.path = path;
    WebControlCard card(opts);
    card.draw(c, fonts);
}

}  // namespace xc::ui
