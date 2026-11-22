// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <string>
#include <unordered_map>

#include "loft/loft_avatar.h"
#include "loft/loft_map.h"
#include "loft/loft_types.h"
#include "ui/canvas.h"
#include "ui/font.h"

namespace xc::loft {

struct GhostPlacementPreview {
    bool active = false;
    std::string catalogId;
    int tx = 0;
    int ty = 0;
    int rot = 0;
    bool valid = false;
    bool onSurface = false;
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
                    const std::unordered_map<std::string, uint8_t>* activeTableSides = nullptr);

    // Shared building blocks (also used for large Shop Item Preview & Avatar Creator thumbnails!)
    static void drawFloorRegion(ui::Canvas& canvas, int x0, int y0, int cols, int rows,
                                int tilePx, const RoomStyle& style);
    static void drawWallRegion(ui::Canvas& canvas, int x0, int y0, int widthPx, int tilePx,
                               const RoomStyle& style);
    static void drawPlacedFurniture(ui::Canvas& canvas, const ui::Fonts* fonts,
                                    const PlacedItem& item, const LoftMap& map,
                                    const RoomStyle& style, int screenX, int screenY,
                                    int tilePx, float nowSeconds, uint8_t alpha = 255,
                                    uint8_t activeTableSides = 0);
    static void drawModularAvatar(ui::Canvas& canvas, const ui::Fonts* fonts,
                                  int centerX, int footY, float scale,
                                  const AvatarConfig& cfg, Facing facing,
                                  float animPhase, bool moving, bool sitting,
                                  const HeldConsumable* held = nullptr,
                                  const std::string& emoteId = "");

    // Visual miniature thumbnails for Avatar Creator (any modular category: eye, mouth, hair, outfit, pants, shoe, accessory)
    static void drawAvatarPartThumbnail(ui::Canvas& canvas, ui::Rect box,
                                        const AvatarConfig& baseCfg,
                                        const std::string& category,
                                        const std::string& optionId);
    static void drawHairThumbnail(ui::Canvas& canvas, ui::Rect box,
                                  const AvatarConfig& baseCfg, const std::string& hairStyle);
    static void drawEyeThumbnail(ui::Canvas& canvas, ui::Rect box,
                                 const AvatarConfig& baseCfg, const std::string& eyeStyle);

    // Large Shop Item Preview inside a rect using the user's exact floor, wall, window decor & real lighting!
    static void drawShopItemPreview(ui::Canvas& canvas, const ui::Fonts& fonts,
                                    ui::Rect box, const LoftMap& map,
                                    const std::string& kind, const std::string& itemId,
                                    float nowSeconds);
};

} // namespace xc::loft
