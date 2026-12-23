// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <set>
#include <string>
#include <unordered_map>

#include "loft/loft_avatar.h"
#include "loft/loft_map.h"
#include "loft/loft_types.h"
#include "ui/canvas.h"
#include "ui/font.h"

namespace xc::loft {

struct LoftPeerAvatar {
    std::string name;
    float x = 0.0f;
    float y = 0.0f;
    Facing facing = Facing::Up;
    AvatarConfig config;
    float animPhase = 0.0f;
    bool moving = false;
    bool sitting = false;
    HeldConsumable held;
};

struct GhostPlacementPreview {
    bool active = false;
    std::string catalogId;
    int tx = 0;
    int ty = 0;
    int rot = 0;
    bool valid = false;
    bool onSurface = false;
    ui::Color primaryColor = 0;
    ui::Color secondaryColor = 0;
    int usesLeft = -1;
};

class LoftRenderer {
public:
    LoftRenderer() = default;

    // Main room renderer with camera position, zoom (e.g. 3.0f normal on 1080p, 1.45f zoom-out in Design),
    // unified Y-sorting (tabletop items + rotated sofa seated avatars), and real dynamic lighting!
    void renderRoom(ui::Canvas& canvas,
                    const ui::Fonts& fonts,
                    const LoftMap& map,
                    const LoftAvatar& player,
                    const RoomStyle& activeStyle,
                    const AvatarConfig& activeAvatarCfg,
                    float cameraX,
                    float cameraY,
                    float zoom,
                    float nowSeconds,
                    bool showGrid,
                    const GhostPlacementPreview& ghost = {},
                    const std::unordered_map<std::string, uint8_t>* activeTableSides = nullptr,
                    bool inventoryOpen = false, const PlacedItem* pickup = nullptr,
                    bool showInteraction = true, const ui::Image* tvFrame = nullptr,
                    const LoftPeerAvatar* peer = nullptr,
                    const char* interactionLabel = nullptr,
                    const PlacedItem* focusedTv = nullptr,
                    const char* tvChannel = nullptr, bool canWatch = false,
                    const std::vector<const PlacedItem*>& playingTables = {},
                    const std::vector<const LoftPeerAvatar*>& peers = {}, bool informational = false,
                    const std::set<std::string>* stakesTableUids = nullptr,
                    const std::string* privatePokerChipBubble = nullptr,
                    ui::Rect* outChipBubbleRect = nullptr,
                    int pendingGiftCount = 0);

    // Shared building blocks (also used for large Shop Item Preview & Avatar Creator thumbnails!)
    static void drawFloorRegion(ui::Canvas& canvas, int x0, int y0, int cols, int rows,
                                int tilePx, const RoomStyle& style);
    static void drawWallRegion(ui::Canvas& canvas, int x0, int y0, int widthPx, int tilePx,
                               const RoomStyle& style);
    static void drawPlacedFurniture(ui::Canvas& canvas, const ui::Fonts* fonts,
                                    const PlacedItem& item, const LoftMap& map,
                                    const RoomStyle& style, int screenX, int screenY,
                                    int tilePx, float nowSeconds, uint8_t alpha = 255,
                                    uint8_t activeTableSides = 0, ui::Rect rugFootprint = {},
                                    const ui::Image* tvFrame = nullptr, const char* tvChannel = nullptr,
                                    bool allowScreenAnim = true);
    static void drawModularAvatar(ui::Canvas& canvas, const ui::Fonts* fonts,
                                  int centerX, int footY, float scale,
                                  const AvatarConfig& cfg, Facing facing,
                                  float animPhase, bool moving, bool sitting,
                                  const HeldConsumable* held = nullptr,
                                  const std::string& emoteId = "",
                                  bool sittingOnStool = false);
    static ui::Image renderAvatarSprite(const AvatarConfig& cfg, Facing facing = Facing::Down, int size = 64);
    static ui::Image renderKartDriverSprite(const AvatarConfig& cfg, Facing facing, bool holdWheel,
                                            ui::Color kartPrimary, ui::Color kartSecondary,
                                            bool matchKartSuit = true);
    static const ui::Image* embeddedSprite(const std::string& name);
    static void drawScaledSubImage(ui::Canvas& canvas, const ui::Image& img,
                                   ui::Rect src, ui::Rect dst, uint8_t alpha = 255);

    // Visual miniature thumbnails for Avatar Creator (any modular category: eye, mouth, hair, outfit, pants, shoe, accessory)
    static void drawAvatarPartThumbnail(ui::Canvas& canvas, ui::Rect box,
                                        const AvatarConfig& baseCfg,
                                        const std::string& category,
                                        const std::string& optionId);
    static void drawHairThumbnail(ui::Canvas& canvas, ui::Rect box,
                                  const AvatarConfig& baseCfg, const std::string& hairStyle);
    static void drawEyeThumbnail(ui::Canvas& canvas, ui::Rect box,
                                 const AvatarConfig& baseCfg, const std::string& eyeStyle);
    static void drawDesignOptionThumbnail(ui::Canvas& canvas, ui::Rect box,
                                          const std::string& kind, const std::string& optionId,
                                          const RoomStyle& baseStyle, float nowSeconds = 0.0f);

    // Large Shop Item Preview inside a rect using the user's exact floor, wall, window decor & real lighting!
    static void drawShopItemPreview(ui::Canvas& canvas, const ui::Fonts& fonts,
                                    ui::Rect box, const LoftMap& map,
                                    const std::string& kind, const std::string& itemId,
                                    float nowSeconds,
                                    ui::Color primaryColor = 0,
                                    ui::Color secondaryColor = 0,
                                    int previewRot = -1);

    // Crisp, fast studio thumbnail for Shop grid cards & Sell confirmation modal (no per-card dynamic lighting)
    static void drawFurnitureThumbnail(ui::Canvas& canvas, const ui::Fonts& fonts,
                                       ui::Rect box, const FurnitureSpec& spec,
                                       float nowSeconds,
                                       ui::Color primaryColor = 0,
                                       ui::Color secondaryColor = 0);

    // Pixel-art Gift Box sprite baked from assets/loft/sprites/furniture/gift_box.png
    static void drawGiftBoxSprite(ui::Canvas& canvas, ui::Rect dst);

    // Releases static sprite/atlas/tint/rug/room-shell caches before entering cloud streaming.
    static void releaseCaches();
};

} // namespace xc::loft
