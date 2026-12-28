// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Composes unified Cloud Gaming rows, Own Games, purchasable games, and search
// pools from active Xbox Library and GeForce NOW GfnCatalog sources.
#pragma once

#include "app/library.h"
#include "gfn/gfn_client.h"
#include "ui/app_ui.h"

#include <string>
#include <vector>

namespace xc::app {

class CatalogComposer {
public:
    CatalogComposer() = default;
    CatalogComposer(const Library* xbox,
                    const gfn::GfnCatalog* gfn,
                    bool xboxConnected = true,
                    bool gfnConnected = true,
                    std::string providerFilter = "all");

    // Initial offline view. A leftover cache alone never enables a provider.
    static CatalogComposer restoreCached(Library& xbox, gfn::GfnCatalog& gfn,
                                         bool hasXboxAccount, bool hasGfnAccount);

    void setSources(const Library* xbox,
                    const gfn::GfnCatalog* gfn,
                    bool xboxConnected,
                    bool gfnConnected);
    void setXbox(const Library* xbox, bool connected) {
        xbox_ = xbox;
        xboxConnected_ = connected;
    }
    void setGfn(const gfn::GfnCatalog* gfn, bool connected) {
        gfn_ = gfn;
        gfnConnected_ = connected;
    }
    void setProviderFilter(std::string filter);
    const std::string& providerFilter() const { return providerFilter_; }

    bool hasXbox() const;
    bool hasGfn() const;

    std::vector<ui::GameRow> rows() const;
    std::vector<ui::GameTile> owned() const;
    std::vector<ui::GameTile> purchasable() const;
    std::vector<ui::GameTile> gamePassSearchPool() const;
    std::vector<ui::GameTile> librarySearchPool(bool includeGfn = true) const;
    ui::GameTile tile(const std::string& productId, const std::string& titleId = {}) const;
    ui::GameTile gfnAutoplayTile(const std::string& target) const;

    bool ownedKnown() const;
    bool gamePassMember() const;
    bool incomplete() const;

private:
    bool allowXbox() const;
    bool allowGfn() const;

    const Library* xbox_ = nullptr;
    const gfn::GfnCatalog* gfn_ = nullptr;
    bool xboxConnected_ = false;
    bool gfnConnected_ = false;
    std::string providerFilter_ = "all";
};

}  // namespace xc::app
