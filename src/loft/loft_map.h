// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include "util/json.h"

#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "loft/loft_types.h"
#include "loft/minigames/tcg/tcg_types.h"

namespace xc::loft {

class LoftMap;

struct PlacementResult {
    bool ok = false;
    bool onSurface = false;
    std::string parentUid;
    bool inRackConsoleSlot = false;
};

struct SeatWorldPos {
    float x = 0.0f;
    float y = 0.0f;
    Facing facing = Facing::Up;
};

// Shared N/S/E/W visual tuck offsets (in tile units) for 1x1 stools & chairs adjacent to round tables.
struct StoolTuckTiles {
    float dx = 0.0f;
    float dy = 0.0f;
};

// Exact world-space floor footprint collider shape (AABB when !isEllipse; (cx, cy, rx, ry) when isEllipse).
struct WorldColliderShape {
    bool active = false;
    bool isEllipse = false;
    float a = 0.0f; // x0 or cx
    float b = 0.0f; // y0 or cy
    float c = 0.0f; // x1 or rx
    float d = 0.0f; // y1 or ry
};

// Static catalog lookup & helpers
const std::vector<FurnitureSpec>& furnitureCatalog();
const std::map<std::string, FurnitureSpec>& arcadeFurniture();
void updateArcadeCatalog(const json::Value& items);
const json::Value& arcadeRecord(const std::string& id);
const std::map<std::string, FurnitureSpec>& dynamicFurniture();
const std::vector<AvatarOptionSpec>& dynamicAvatarOptions();
std::string dynamicSpriteHash(const std::string& spriteName);
void updateDynamicCatalog(const json::Value& items);
bool isDefaultHolidayLockedOffline(const std::string& category, const std::string& id, int64_t nowEpochOverride = -1);
const FurnitureSpec* findFurnitureSpec(const std::string& id);
std::pair<int, int> rotatedItemDims(const std::string& catalogId, int rot);
SeatWorldPos sofaSeatWorldPos(const PlacedItem& sofaItem, int slotIdx);
StoolTuckTiles computeStoolTuckTiles(const PlacedItem& item, const LoftMap& map);
WorldColliderShape computeItemWorldCollider(const PlacedItem& item, const LoftMap& map);
std::string interactionPromptLabel(const PlacedItem& item, const LoftMap& map);

const std::vector<SurfaceOptionSpec>& floorPatternsCatalog();
const std::vector<SurfaceOptionSpec>& wallPatternsCatalog();
const std::vector<SurfaceOptionSpec>& windowDecorsCatalog();
const SurfaceOptionSpec* findSurfaceOption(const std::string& kind, const std::string& id);

struct OutfitPresetColor {
    const char* name;
    ui::Color color;
};

const std::array<OutfitPresetColor, 16>& outfitPresetPalette();
const std::array<OutfitPresetColor, 16>& neonLampPresetPalette();
const std::array<OutfitPresetColor, 16>& rugPresetPalette();
const std::array<OutfitPresetColor, 16>& furniturePresetPaletteForItem(const std::string& catalogId);
bool isStandardFurniturePresetColor(const std::string& catalogId, ui::Color color, std::string* outName = nullptr);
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
int furnitureCustomColorPrice(const FurnitureSpec& spec, ui::Color primaryColor, ui::Color secondaryColor = 0,
                              int basePrice = -1);

const std::vector<AvatarOptionSpec>& avatarOptionsCatalog();
const AvatarOptionSpec* findAvatarOption(const std::string& category, const std::string& id);

const std::vector<TrophyShowcaseSlot>& defaultEarnedTrophiesPool();

class LoftMap {
public:
    LoftMap();

    void resetDefault();
    void setRackConsoleSlotsAllowed(bool allowed) { rackConsoleSlotsAllowed_ = allowed; }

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
    bool placeGuestConsumable(const std::string& catalogId, int tx, int ty, int rot,
                              ui::Color primaryColor, ui::Color secondaryColor, int usesLeft,
                              float avatarWorldX = -1000.0f, float avatarWorldY = -1000.0f);
    bool clearSouthEntrance();
    bool overlapsSouthEntrance(int tx, int ty, int w, int h) const;
    bool removePlacedToInventory(const std::string& uid);
    const PlacedItem* findNearbyItem(float probeWorldX, float probeWorldY, bool onlyInteractive) const;
    PlacedItem* findPlacedByUid(const std::string& uid);
    const PlacedItem* findPlacedByUid(const std::string& uid) const;
    const PlacedItem* findRackConsole(const std::string& rackUid) const;

    struct AdjacentTableSide {
        std::string tableUid;
        std::string gameUid;
        std::string gameCatalogId;
        uint8_t sideBit = 0;          // kTableSideNorth / East / South / West
        Facing faceTable = Facing::Down;
    };
    const PlacedItem* gameItemAtSeat(const PlacedItem& seat) const;
    std::string gameAtSeat(const PlacedItem& seat) const;
    const PlacedItem* findCardGameOnTable(const std::string& tableUid) const;
    AdjacentTableSide findAdjacentRoundTableSide(float worldX, float worldY) const;

    // Economy & Unlocks
    void resetUnlocksToDefault();
    bool isOptionUnlocked(const std::string& kindOrCategory, const std::string& id) const;
    void unlockOption(const std::string& kindOrCategory, const std::string& id);
    // Paid outfit styles and their palette or HSL unlocks are purchased separately.
    static bool isStandardOutfitPresetColor(ui::Color color, std::string* outName = nullptr);
    bool isOutfitAllColorsUnlocked(const std::string& outfitId) const;
    bool isOutfitColorUnlocked(const std::string& outfitId, ui::Color color) const;
    int countOwnedOutfitPresetColors(const std::string& outfitId) const;
    int outfitAllColorsBundlePrice(const std::string& outfitId) const;
    void unlockOutfitColor(const std::string& outfitId, ui::Color color);
    void unlockOutfitAllColors(const std::string& outfitId);
    static std::string currentUtcDateString();
    int awardMinigameGold(int amount, const std::string& description,
                          int64_t nowEpochOverride = -1, std::string_view utcDateOverride = {});
    bool awardMinigameWinGold(int amount, const std::string& gameName = "Minigame");
    bool applyGoldDelta(int delta, const std::string& description);
    bool recordActiveUsageSeconds(int seconds, const std::string& activityName = "PSBox",
                                  int* outGoldEarned = nullptr, std::string_view utcDateOverride = {});
    bool recordActiveUsageSeconds(int seconds, int goldEligibleSeconds, const std::string& activityName,
                                  int* outGoldEarned, std::string_view utcDateOverride = {});
    bool addActiveUsageMinutes(int minutes, const std::string& activityName = "PSBox",
                               int* outGoldEarned = nullptr, std::string_view utcDateOverride = {});

    // Draft cart computation for Design & Avatar editors
    std::vector<CartEntry> unownedInRoomStyle(const RoomStyle& draft) const;
    std::optional<CartEntry> pendingAvatarColor(const std::string& category, const AvatarConfig& draft) const;
    std::vector<CartEntry> unownedInAvatarConfig(const AvatarConfig& draft) const;
    bool checkoutCart(const std::vector<CartEntry>& cart);

    // Accessors
    LoftWallet& wallet() { return wallet_; }
    const LoftWallet& wallet() const { return wallet_; }

    RoomStyle& roomStyle() { return roomStyle_; }
    const RoomStyle& roomStyle() const { return roomStyle_; }

    json::Value avatarJson() const { return avatarJson(avatarConfig_); }
    static json::Value avatarJson(const AvatarConfig& config);
    static AvatarConfig avatarFromJson(const json::Value& value, AvatarConfig config = {});
    void applyAvatarJson(const json::Value& value);
    AvatarConfig& avatarConfig() { return avatarConfig_; }
    const AvatarConfig& avatarConfig() const { return avatarConfig_; }

    KartStyle& kartStyle() { return kartStyle_; }
    const KartStyle& kartStyle() const { return kartStyle_; }

    tcg::TcgProfile& tcgProfile() { return tcgProfile_; }
    const tcg::TcgProfile& tcgProfile() const { return tcgProfile_; }

    std::vector<PlacedItem>& placedItems() { return placedItems_; }
    const std::vector<PlacedItem>& placedItems() const { return placedItems_; }

    std::map<std::string, int>& inventory() { return inventory_; }
    const std::map<std::string, int>& inventory() const { return inventory_; }
    int inventoryCount(const std::string& catalogId) const;
    void addInventory(const std::string& catalogId, int delta = 1);
    int inventoryTotalCountForCatalog(const std::string& catalogId) const;
    bool ownsFurniture(const std::string& catalogId) const;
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
    tcg::TcgProfile tcgProfile_;
    std::vector<PlacedItem> placedItems_;
    std::map<std::string, int> inventory_;
    std::set<std::string> unlockedKeys_; // format: "<kind>:<id>"
    std::array<TrophyShowcaseSlot, 6> trophyShowcase_;
    std::vector<uint8_t> colliders_;
    bool hasCustomColliderGrid_ = false;
    bool rackConsoleSlotsAllowed_ = true;
};

} // namespace xc::loft
