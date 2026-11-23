// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "loft/loft_types.h"

namespace xc::loft {

struct PlacementResult {
    bool ok = false;
    bool onSurface = false;
    std::string parentUid;
};

struct SeatWorldPos {
    float x = 0.0f;
    float y = 0.0f;
    Facing facing = Facing::Up;
};

// Static catalog lookup & helpers
const std::vector<FurnitureSpec>& furnitureCatalog();
const FurnitureSpec* findFurnitureSpec(const std::string& id);
std::pair<int, int> rotatedItemDims(const std::string& catalogId, int rot);
SeatWorldPos sofaSeatWorldPos(const PlacedItem& sofaItem, int slotIdx);

const std::vector<SurfaceOptionSpec>& floorPatternsCatalog();
const std::vector<SurfaceOptionSpec>& wallPatternsCatalog();
const std::vector<SurfaceOptionSpec>& windowDecorsCatalog();
const SurfaceOptionSpec* findSurfaceOption(const std::string& kind, const std::string& id);

struct OutfitPresetColor {
    const char* name;
    ui::Color color;
};

const std::array<OutfitPresetColor, 16>& outfitPresetPalette();
std::string formatRgbHexKey(ui::Color c);
ui::Color parseRgbHexColor(const std::string& hex);

// Color & consumable-uses variant furniture inventory key helpers:
//   - Original (0, 0, full/perm) -> "<catalogId>"
//   - Partial consumable (0, 0)  -> "<catalogId>@u<N>"
//   - Primary only               -> "<catalogId>@#RRGGBB" (or ":u<N>")
//   - Two channels               -> "<catalogId>@#RRGGBB:#RRGGBB" (uses "-" for unchanged channel, optional ":u<N>")
std::string encodeFurnitureVariantKey(const std::string& catalogId, ui::Color primaryColor,
                                      ui::Color secondaryColor = 0, int usesLeft = -1);
bool decodeFurnitureVariantKey(const std::string& key, std::string& outCatalogId,
                               ui::Color& outPrimaryColor, ui::Color& outSecondaryColor,
                               int* outUsesLeft = nullptr);
int furnitureCustomColorPrice(const FurnitureSpec& spec, ui::Color primaryColor, ui::Color secondaryColor = 0);

const std::vector<AvatarOptionSpec>& avatarOptionsCatalog();
const AvatarOptionSpec* findAvatarOption(const std::string& category, const std::string& id);

const std::vector<TrophyShowcaseSlot>& defaultEarnedTrophiesPool();

class LoftMap {
public:
    LoftMap();

    void resetDefault();

    bool loadFromJson(const std::string& jsonString);
    std::string saveToJson() const;
    bool loadFromFile(const std::string& filePath);
    bool saveToFile(const std::string& filePath) const;

    int width() const { return width_; }
    int height() const { return height_; }
    int tileWidth() const { return tileWidth_; }
    int tileHeight() const { return tileHeight_; }

    // Tile & World walkability (20x12 foot hitbox)
    bool isTileWalkable(int tx, int ty) const;
    bool isWorldFootWalkable(float worldX, float worldY) const;
    void rebuildColliders();

    // Furniture placement, rotation & physical removal to inventory (never permanent deletion!)
    PlacementResult canPlaceItem(const std::string& catalogId, int tx, int ty, int rot,
                                 float avatarWorldX = -1000.0f, float avatarWorldY = -1000.0f) const;
    bool placeFromInventory(const std::string& catalogId, int tx, int ty, int rot,
                            float avatarWorldX = -1000.0f, float avatarWorldY = -1000.0f);
    bool removePlacedToInventory(const std::string& uid);
    const PlacedItem* findNearbyItem(float probeWorldX, float probeWorldY, bool onlyInteractive) const;
    PlacedItem* findPlacedByUid(const std::string& uid);
    const PlacedItem* findPlacedByUid(const std::string& uid) const;

    struct AdjacentTableSide {
        std::string tableUid;
        std::string gameUid;
        std::string gameCatalogId;
        uint8_t sideBit = 0;          // kTableSideNorth / East / South / West
        Facing faceTable = Facing::Down;
    };
    const PlacedItem* findCardGameOnTable(const std::string& tableUid) const;
    AdjacentTableSide findAdjacentRoundTableSide(float worldX, float worldY) const;

    // Economy & Unlocks
    bool isOptionUnlocked(const std::string& kindOrCategory, const std::string& id) const;
    void unlockOption(const std::string& kindOrCategory, const std::string& id);
    // Per-color outfit economy: Hoodie ("hoodie") is 100% free in all colors; every other outfit
    // is purchased per individual preset color, OR unlocked across ALL colors (including custom HSL)
    // via a discounted Master All-Colors Bundle (8x single-color price = 50% off 16 colors).
    static bool isStandardOutfitPresetColor(ui::Color color, std::string* outName = nullptr);
    bool isOutfitAllColorsUnlocked(const std::string& outfitId) const;
    bool isOutfitColorUnlocked(const std::string& outfitId, ui::Color color) const;
    int countOwnedOutfitPresetColors(const std::string& outfitId) const;
    int outfitAllColorsBundlePrice(const std::string& outfitId) const;
    void unlockOutfitColor(const std::string& outfitId, ui::Color color);
    void unlockOutfitAllColors(const std::string& outfitId);
    bool awardMinigameWinGold(int amount, const std::string& gameName = "Minigame");
    bool recordActiveUsageSeconds(int seconds, const std::string& activityName = "PSBox", int* outGoldEarned = nullptr);
    bool addActiveUsageMinutes(int minutes, const std::string& activityName = "PSBox", int* outGoldEarned = nullptr);

    // Draft cart computation for Design & Avatar editors
    std::vector<CartEntry> unownedInRoomStyle(const RoomStyle& draft) const;
    std::vector<CartEntry> unownedInAvatarConfig(const AvatarConfig& draft) const;
    bool checkoutCart(const std::vector<CartEntry>& cart);

    // Accessors
    LoftWallet& wallet() { return wallet_; }
    const LoftWallet& wallet() const { return wallet_; }

    RoomStyle& roomStyle() { return roomStyle_; }
    const RoomStyle& roomStyle() const { return roomStyle_; }

    AvatarConfig& avatarConfig() { return avatarConfig_; }
    const AvatarConfig& avatarConfig() const { return avatarConfig_; }

    KartStyle& kartStyle() { return kartStyle_; }
    const KartStyle& kartStyle() const { return kartStyle_; }

    std::vector<PlacedItem>& placedItems() { return placedItems_; }
    const std::vector<PlacedItem>& placedItems() const { return placedItems_; }

    std::map<std::string, int>& inventory() { return inventory_; }
    const std::map<std::string, int>& inventory() const { return inventory_; }
    int inventoryCount(const std::string& catalogId) const;
    void addInventory(const std::string& catalogId, int delta = 1);
    int inventoryTotalCountForCatalog(const std::string& catalogId) const;
    int sellRefundForInventoryKey(const std::string& key) const;
    bool sellInventoryItem(const std::string& key, int& outGoldEarned);

    std::array<TrophyShowcaseSlot, 6>& trophyShowcase() { return trophyShowcase_; }
    const std::array<TrophyShowcaseSlot, 6>& trophyShowcase() const { return trophyShowcase_; }

private:
    int width_ = kMapWidth;
    int height_ = kMapHeight;
    int tileWidth_ = kTileSize;
    int tileHeight_ = kTileSize;
    int nextUidCounter_ = 100;

    LoftWallet wallet_;
    RoomStyle roomStyle_;
    AvatarConfig avatarConfig_;
    KartStyle kartStyle_;
    std::vector<PlacedItem> placedItems_;
    std::map<std::string, int> inventory_;
    std::set<std::string> unlockedKeys_; // format: "<kind>:<id>"
    std::array<TrophyShowcaseSlot, 6> trophyShowcase_;
    std::vector<uint8_t> colliders_;
};

} // namespace xc::loft
