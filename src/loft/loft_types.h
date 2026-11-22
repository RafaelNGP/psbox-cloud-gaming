// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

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
constexpr int kPointsPerMinute = 10;
constexpr float kConsumableHoldSeconds = 90.0f;

inline bool isWallTvId(const std::string& id) {
    return id == "tv_wall" || id == "tv_cinema" || id == "tv_frame";
}

inline bool isSofaId(const std::string& id) {
    return id == "sofa" || id == "sofa_leather" || id == "sofa_cream";
}

inline bool isPlantId(const std::string& id) {
    return id == "plant" || id == "plant_snake" || id == "plant_bonsai";
}

inline bool isRoundTableId(const std::string& id) {
    return id == "table_wood" || id == "table_casino" || id == "table_neon";
}

inline bool isStoolId(const std::string& id) {
    return id == "stool_wood" || id == "stool_casino" || id == "stool_neon";
}

inline bool isCardGameId(const std::string& id) {
    return id == "game_uno" || id == "game_poker" || id == "game_tcg";
}

inline bool isFridgeId(const std::string& id) {
    return id == "fridge" || id == "fridge_slim";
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

enum class Currency {
    Points = 0, // Free currency earned strictly by equal playtime (+10/min)
    Gold = 1    // Premium currency (Server-Authoritative Ledger + Signed Entitlements)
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
    Currency currency = Currency::Points;
};

struct LoftWallet {
    std::string gamertag = "Player";
    int points = 1500;
    int gold = 600;
    int totalPlaySeconds = 0;
    bool roomLightOn = false; // false = Real Dynamic Lighting; true = Full Bright General Light
    std::string p2pRoomCode;
    std::vector<TransactionRecord> transactions;
};

struct RoomStyle {
    std::string floorPattern = "planks";
    ui::Color floorColor = ui::rgba(0x6b, 0x47, 0x30);
    std::string wallPattern = "solid";
    ui::Color wallColor = ui::rgba(0x28, 0x32, 0x46);
    std::string windowDecor = "curtains";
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
    std::string outfitStyle = "hoodie";   // "none" | "hoodie" | "tee" | "jacket" | "dress" | "cyber" | "kimono"
    ui::Color outfitColor = ui::rgba(0x28, 0x32, 0x46);
    std::string pantsStyle = "none";      // "none" | "jeans" | "shorts" | "skirt" | "cargo"
    ui::Color pantsColor = ui::rgba(0x3a, 0x4b, 0x68);
    std::string shoeStyle = "sneakers";   // "none" | "sneakers" | "highTops" | "boots"
    ui::Color shoeColor = ui::rgba(0xe2, 0xe8, 0xf0);
    std::string accessoryStyle = "none";  // "none" | "glasses" | "headset" | "cap"
    ui::Color accessoryColor = ui::rgba(0x24, 0x2b, 0x3b);

    bool operator==(const AvatarConfig& o) const = default;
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
    Currency currency = Currency::Points;
    int price = 0;
    LightEmitterSpec light;
    ConsumableSpec consumable;
};

struct SurfaceOptionSpec {
    std::string id;
    std::string kind; // "floor" | "wall" | "winDecor"
    std::string name;
    std::string description;
    Currency currency = Currency::Points;
    int price = 0;
    bool defaultUnlocked = false;
};

struct AvatarOptionSpec {
    std::string id;
    std::string category; // "hair" | "eye" | "outfit" | "shoe" | "emote"
    std::string name;
    std::string description;
    Currency currency = Currency::Points;
    int price = 0;
    bool defaultUnlocked = false;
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
    Currency currency = Currency::Points;
    int unitPrice = 0;
    int qty = 1;
};

} // namespace xc::loft
