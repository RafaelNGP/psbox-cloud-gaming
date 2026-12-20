// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>
#include "util/json.h"

namespace xc::loft {
struct PlacedItem;
struct FurnitureSpec;
struct ObjectAppearance;
enum class TvModel { None, Oled, Cinema, Gallery, Combo };
enum class TvAction { None, Broadcast, Watch, Play };
struct TvContext {
    bool guest = false;
    bool gameChannel = false;
    bool console = false;
    bool cartridge = false;
};

// The base component owns permissions. Scripts can only return presentation data.
struct ObjectBehavior {
    TvModel model = TvModel::None;
    std::string source;
    std::string sprite;
    static json::Value snapshot(const std::vector<PlacedItem>& items, bool game);
    static bool synchronize(std::vector<PlacedItem>& items, bool& game, const json::Value& state);
    static const ObjectBehavior& of(const PlacedItem& item);
    bool television() const { return model != TvModel::None; }
    bool wall() const { return television() && model != TvModel::Combo; }
    bool powered(const PlacedItem& item) const;
    bool setPower(PlacedItem& item, bool on, bool guest) const;
    bool switchChannel(bool& game, bool guest) const;
    TvAction confirm(const PlacedItem& item, const TvContext& ctx) const;
    std::string dispatch(const FurnitureSpec&, PlacedItem&, const char* event, TvContext ctx = {}) const;
};
}
