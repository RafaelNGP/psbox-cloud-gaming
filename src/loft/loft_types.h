// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include "loft/object_behavior.h"
#include <memory>
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ui/canvas.h"

namespace xc::loft {

constexpr int kTileSize = 32;
constexpr int kMapWidth = 25;
constexpr int kMapHeight = 13;
constexpr int kPassiveGoldIntervalSeconds = 300;
constexpr int kPassiveGoldIntervalMinutes = 5;
constexpr int kPassiveDailyGoldCap = 100;
constexpr int kUnoWinGold = 2;
constexpr int kPokerWinGold = 3;
constexpr int kMinigameWinGold = kUnoWinGold;
constexpr int kMinigameHourlyGoldCap = 60;
constexpr int kMinigameDailyGoldCap = 120;
constexpr float kConsumableHoldSeconds = 90.0f;

bool isWallTvId(const std::string& id);

inline bool isSofaId(const std::string& id) {
    return id == "sofa" || id == "sofa_navy" || id == "sofa_leather" || id == "sofa_cream";
}

inline bool isWindowId(const std::string& id) {
    return id == "window_city" || id == "window_rain";
}

inline bool isRugId(const std::string& id) {
    return id == "rug_blue" || id == "rug_emerald";
}

inline bool isPlantId(const std::string& id) {
    return id == "plant" || id == "plant_snake" || id == "plant_bonsai";
}

inline bool isRoundTableId(const std::string& id) {
    return id == "table_wood" || id == "table_casino" || id == "table_neon";
}

inline bool isStoolId(const std::string& id) {
    return id == "stool_wood" || id == "stool_casino" || id == "stool_leather" ||
           id == "stool_classic" || id == "stool_scandi" ||
           id == "stool_neon" || id == "stool_cyber";
}

inline bool isChairId(const std::string& id) {
    return id == "chair_cafe" || id == "chair_lounge" || id == "chair_gamer";
}

inline bool isSingleSeatId(const std::string& id) {
    return isStoolId(id) || isChairId(id);
}

inline bool isCardGameId(const std::string& id) {
    return id == "game_uno" || id == "game_poker" || id == "game_tcg";
}

inline bool isDepletableFoodId(const std::string& id) {
    return id == "food_bread" || id == "food_choco" || id == "food_cake" || id == "food_pizza";
}

inline int starterFurnitureGrantCount(const std::string& id) {
    if (id == "lamp") return 2;
    if (id == "window_rain" || id == "tv_wall" || id == "tv_rack" || id == "arcade_kart" ||
        id == "rug_blue" || id == "counter" || id == "food_bread" || id == "sofa" ||
        id == "table_wood" || id == "game_tcg" || id == "chair_cafe") {
        return 1;
    }
    return 0;
}

inline bool isFridgeId(const std::string& id) {
    return id == "fridge" || id == "fridge_slim";
}

inline bool isConsolePropId(const std::string& id) {
    return id.rfind("console_", 0) == 0;
}

inline constexpr char kRackConsoleSlot[] = "rack_console";
inline constexpr char kKartCartridgeId[] = "cartridge_kart";

inline bool isGamepadPropId(const std::string& id) {
    return id.rfind("gamepad_", 0) == 0;
}

inline bool isDrinkSixPackId(const std::string& id) {
    return id == "drink_soda_cola" || id == "drink_soda_orange" ||
           id == "drink_soda_lime" || id == "drink_soda_blue" ||
           id == "drink_juice_orange" || id == "drink_juice_grape" ||
           id == "drink_juice_strawberry" || id == "drink_juice_tropical" ||
           id == "drink_energy_neon" || id == "drink_energy_silver" ||
           id == "drink_energy_volt" || id == "drink_energy_blaze";
}

inline bool isRetiredCatalogId(const std::string& id) {
    return id == "uno_table" || id == "uno_table_casino" || id == "uno_table_neon";
}

inline int itemRotationStates(const std::string& id) {
    if (id == "game_tcg") return 6;
    if (id == "game_uno" || id == "game_poker") return 5;
    return 4;
}

inline const char* cardGameModeLabel(const std::string& id, int rot) {
    const int n = itemRotationStates(id);
    const int r = ((rot % n) + n) % n;
    if (id == "game_tcg") {
        static constexpr const char* kTcg[6] = {
            "Dinamico (N/S)", "1 Jogador (N/S)", "2 Jogadores (N/S)",
            "Dinamico (L/O)", "1 Jogador (L/O)", "2 Jogadores (L/O)"
        };
        return kTcg[r];
    }
    static constexpr const char* kFour[5] = {
        "Dinamico", "1 Jogador", "2 Jogadores", "3 Jogadores", "4 Jogadores"
    };
    return kFour[r];
}

// Active side bitmask for modular round tables (bit 0=N, 1=E, 2=S, 3=W)
constexpr uint8_t kTableSideNorth = 1u << 0;
constexpr uint8_t kTableSideEast  = 1u << 1;
constexpr uint8_t kTableSideSouth = 1u << 2;
constexpr uint8_t kTableSideWest  = 1u << 3;

inline bool isLampId(const std::string& id) {
    return id == "lamp" || id == "lamp_tripod" || id == "lamp_neon";
}

enum class ShopCategory {
    All = 0,
    Chairs = 1,
    Tables = 2,
    TvsAndRacks = 3,
    Sofas = 4,
    Fridges = 5,
    Lighting = 6,
    Decor = 7,
    FoodAndDrink = 8,
    Minigames = 9
};

constexpr int kShopTabCount = 10;

inline const char* shopCategoryLabel(ShopCategory c) {
    switch (c) {
        case ShopCategory::All:          return "Todos";
        case ShopCategory::Chairs:       return "Cadeiras";
        case ShopCategory::Tables:       return "Mesas";
        case ShopCategory::TvsAndRacks:  return "TVs & Rack";
        case ShopCategory::Sofas:        return "Sofás";
        case ShopCategory::Fridges:      return "Frigobares";
        case ShopCategory::Lighting:     return "Iluminação";
        case ShopCategory::Decor:        return "Decoração";
        case ShopCategory::FoodAndDrink: return "Comidas & Bebidas";
        case ShopCategory::Minigames:    return "Minigames";
    }
    return "Todos";
}

inline const char* shopCategoryShortTag(ShopCategory c) {
    switch (c) {
        case ShopCategory::Chairs:       return "Cadeira";
        case ShopCategory::Tables:       return "Mesa";
        case ShopCategory::TvsAndRacks:  return "TV & Rack";
        case ShopCategory::Sofas:        return "Sofá";
        case ShopCategory::Fridges:      return "Frigobar";
        case ShopCategory::Lighting:     return "Luz";
        case ShopCategory::Decor:        return "Decoração";
        case ShopCategory::FoodAndDrink: return "Consumível";
        case ShopCategory::Minigames:    return "Minigame";
        case ShopCategory::All:          return "Item";
    }
    return "Item";
}

enum class Currency {
    Gold = 1 // Unified Loft & PSBox currency (1 Gold / 5 min active usage up to 100/day, rebalanced 1:5 minigame rewards)
};

enum class Facing {
    Up = 0,
    Right = 1,
    Down = 2,
    Left = 3
};

enum class PlacementType {
    Floor = 0,  // Regular floor furniture (ty >= 3)
    Tall = 1,   // Tall furniture that can rest partly on back wall (ty >= 2) or floor
    Rug = 2,    // Carpet layer below furniture & avatars (ty >= 3, non-colliding)
    Window = 3  // Back-wall mounted windows & neon signs (ty == 1, non-colliding)
};

struct TransactionRecord {
    std::string date;
    std::string description;
    int delta = 0;
    Currency currency = Currency::Gold;
};

struct LoftWallet {
    std::string gamertag = "Player";
    int gold = 200;
    int totalPlaySeconds = 0;
    int activeGoldRemainderSeconds = 0;
    std::string passiveGoldUtcDate;
    int passiveGoldEarnedToday = 0;
    std::string minigameGoldUtcDate;
    int minigameGoldEarnedToday = 0;
    std::vector<std::pair<int64_t, int>> minigameHourlyAwards;
    bool roomLightOn = false; // false = Real Dynamic Lighting; true = Full Bright General Light
    bool showMatchIndicators = true; // Personal preference, never a room property.
    std::string p2pRoomCode;
    std::vector<TransactionRecord> transactions;
    bool visitedLoft = false;
};

struct RoomStyle {
    std::string floorPattern = "planks";
    ui::Color floorColor = ui::rgba(0x6b, 0x47, 0x30);
    std::string wallPattern = "solid";
    ui::Color wallColor = ui::rgba(0x28, 0x32, 0x46);
    std::string windowDecor = "none";
    ui::Color curtainColor = ui::rgba(0x3b, 0x82, 0xf6);

    bool operator==(const RoomStyle& o) const = default;
};

struct AvatarConfig {
    std::string bodyType = "male";        // "male" | "female"
    ui::Color skinColor = ui::rgba(0xf0, 0xbf, 0xa0);
    std::string hairStyle = "short";      // "short" | "spiky" | "bob" | "long" | "ponytail" | "bald"
    ui::Color hairColor = ui::rgba(0x52, 0x33, 0x22);
    std::string eyeStyle = "classic";     // "classic" | "wide" | "determined" | "relaxed" | "happy"
    ui::Color eyeColor = ui::rgba(0x3a, 0x64, 0xa8);
    std::string mouthStyle = "calm";      // "calm" | "smile" | "happy" | "smirk" | "surprised"
    std::string outfitStyle = "hoodie";   // "none" | "hoodie" | "tee" | "jacket" | "dress" | "cyber" | "kimono" | "costume_*"
    ui::Color outfitColor = ui::rgba(0x28, 0x32, 0x46);
    std::string pantsStyle = "jeans";     // "none" | "jeans" | "shorts" | "skirt" | "cargo"
    ui::Color pantsColor = ui::rgba(0x3a, 0x4b, 0x68);
    std::string shoeStyle = "none";       // "none" | "sneakers" | "highTops" | "boots"
    ui::Color shoeColor = ui::rgba(0xe2, 0xe8, 0xf0);
    std::string accessoryStyle = "none";  // "none" | "glasses" | "headset" | "cap" | "santa_beard"
    ui::Color accessoryColor = ui::rgba(0x24, 0x2b, 0x3b);

    bool operator==(const AvatarConfig& o) const = default;
};

inline bool isFullCostumeOutfit(std::string_view outfitId) {
    return outfitId.starts_with("costume_");
}
struct LoftFriendVisit {
    std::string xuid;
    std::string gamertag;
    AvatarConfig avatar;
    bool online = false;
    bool joinable = false;
};


struct KartStyle {
    ui::Color primaryColor = ui::rgba(230, 32, 32);
    ui::Color secondaryColor = ui::rgba(28, 168, 255);
    bool twoChannel = true;      // false = 1-channel solid livery, true = 2-channel primary + trim
    bool matchDriverSuit = true; // true = driver racing jacket matches kart colors
    bool retroShader = true;     // true = optional SNES CRT scanlines + phosphor vignette shader

    ui::Color effectiveSecondary() const { return twoChannel ? secondaryColor : primaryColor; }
    bool operator==(const KartStyle& o) const = default;
};

struct HeldConsumable {
    std::string catalogId;
    std::string kind; // "food" | "drink"
    ui::Color color = ui::rgba(0x38, 0xbd, 0xf8);
    float remainSec = 0.0f;
    float sipTimer = 0.0f;
    bool sipping = false;

    bool active() const { return !catalogId.empty() && remainSec > 0.0f; }
};

struct LightEmitterSpec {
    bool enabled = false;
    int radiusPx = 0;
    ui::Color tint = ui::rgba(255, 205, 120, 180);
};

struct ConsumableSpec {
    bool enabled = false;
    int maxUses = 0;
    std::string kind; // "food" | "drink"
    ui::Color color = ui::rgba(245, 158, 11);
    std::string verb; // e.g. "uma fatia de pizza"
};

// Independent layers of an active wall TV. The original artwork stays on
// the cabinet and the screen content is generated inside its bezel.
struct TvEffects {
    bool ambient = true;
    int radius = 155;
    int intensity = 185;
    ui::Color lightColor = ui::rgba(56,189,248);
    bool strip = true;
    int stripWidth = 86;
    int stripHeight = 100;
    int stripOffset = 0;
    int stripOpacity = 135;
    ui::Color stripColor = ui::rgba(34,211,153);
    bool led = true;
    ui::Color ledColor = ui::rgba(34,197,94);
    bool equalizer = true;
    bool clock = true;
    bool badge = true;
    int speed = 100;
    int bars = 10;
    int amplitude = 100;
    ui::Color top = ui::rgba(12,30,62);
    ui::Color bottom = ui::rgba(22,62,110);
    ui::Color bar1 = ui::rgba(56,189,248);
    ui::Color bar2 = ui::rgba(34,197,94);
    ui::Color bar3 = ui::rgba(129,140,248);
};

struct FurnitureSpec {
    std::string id;
    std::string name;
    std::string description;
    int w = 1;
    int h = 1;
    PlacementType placement = PlacementType::Floor;
    bool collides = true;
    bool interactive = false;
    bool rotatable = false;
    bool isSurface = false;  // Tables/counters that can hold tabletop items
    bool tabletop = false;   // Can be placed on top of isSurface furniture
    bool isMinigame = false; // Shown in Minigames shop tab instead of Furniture tab
    int seatCount = 0;       // >0 for multi-slot seating (e.g. 3-slot sofa)
    Currency currency = Currency::Gold;
    int price = 0;
    LightEmitterSpec light;
    ConsumableSpec consumable;
    int colorChannels = 0;         // 0=fixed, 1=primary tint (felt/cushion), 2=primary (material) + secondary (neon/accent)
    std::string colorLabel1;       // UI label for primary color channel
    std::string colorLabel2;       // UI label for secondary color channel
    ui::Color defaultColor1 = 0;   // Representative default swatch for channel 1
    ui::Color defaultColor2 = 0;   // Representative default swatch for channel 2
    TvEffects tv{};
    ObjectBehavior behavior{};
};

inline ShopCategory furnitureShopCategory(const FurnitureSpec& s) {
    if (s.isMinigame) return ShopCategory::Minigames;
    if (s.consumable.enabled) return ShopCategory::FoodAndDrink;
    if (isSingleSeatId(s.id)) return ShopCategory::Chairs;
    if (isSofaId(s.id)) return ShopCategory::Sofas;
    if (isRoundTableId(s.id) || s.id == "counter") return ShopCategory::Tables;
    if (s.behavior.television() || s.id == "tv_rack" || isConsolePropId(s.id) || isGamepadPropId(s.id)) return ShopCategory::TvsAndRacks;
    if (isFridgeId(s.id) || s.id == "bookshelf") return ShopCategory::Fridges;
    if (isLampId(s.id)) return ShopCategory::Lighting;
    return ShopCategory::Decor;
}

struct SurfaceOptionSpec {
    std::string id;
    std::string kind; // "floor" | "wall" | "winDecor"
    std::string name;
    std::string description;
    Currency currency = Currency::Gold;
    int price = 0;
    bool defaultUnlocked = false;
};

struct AvatarOptionSpec {
    std::string id;
    std::string category; // "hair" | "eye" | "outfit" | "shoe" | "emote"
    std::string name;
    std::string description;
    Currency currency = Currency::Gold;
    int price = 0;
    bool defaultUnlocked = false;
};

struct ObjectAppearance {
    TvEffects tv;
    LightEmitterSpec light;
    ui::Color primary, secondary;
};

struct PlacedItem {
    std::string uid;
    std::string catalogId;
    int tx = 0;
    int ty = 0;
    int rot = 0;            // 0=North/Up, 1=East/Right, 2=South/Down, 3=West/Left
    bool onSurface = false; // Placed on top of a table/counter
    std::string parentUid;  // UID of underlying surface furniture if onSurface
    int usesLeft = -1;      // Remaining uses for consumables (-1 = permanent)
    ui::Color primaryColor = 0;   // 0 = original sprite default; non-zero = custom primary tint
    ui::Color secondaryColor = 0; // 0 = original sprite default; non-zero = custom secondary/neon tint
    bool closed = false;    // True when window curtain/blinds are closed
    bool inRackConsoleSlot = false;
    // Local event result. Never included in inventory, saves or peer packets.
    std::shared_ptr<const ObjectAppearance> appearance{};
};

struct TrophyShowcaseSlot {
    std::string achievementId;
    std::string gameTitle;
    std::string achievementTitle;
    std::string tier; // "platinum" | "gold" | "silver" | "bronze"
    ui::Color artBg = ui::rgba(0x1d, 0x4e, 0xd8);
    ui::Color artAccent = ui::rgba(0xfd, 0xe0, 0x47);

    bool empty() const { return achievementId.empty(); }
};

struct CartEntry {
    std::string kind; // "floor" | "wall" | "winDecor" | "hair" | "eye" | "outfit" | "shoe" | "furn"
    std::string id;
    std::string name;
    Currency currency = Currency::Gold;
    int unitPrice = 0;
    int qty = 1;
    ui::Color primaryColor = 0;
    ui::Color secondaryColor = 0;
};

} // namespace xc::loft
