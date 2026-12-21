// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <cstdint>
#include <string>

#include "loft/minigames/tcg/tcg_catalog.h"
#include "loft/minigames/tcg/tcg_types.h"
#include "ui/canvas.h"
#include "ui/font.h"

namespace xc::loft::tcg {

struct TcgCardRenderOptions {
    int handElementCost = -1, handAnyCost = 0;
    bool foil = false;
    bool fullArt = false;
    bool focused = false;
    bool dimmed = false;
    bool compact = false;       // Compact mode for hand/board/grid mini cards
    int overrideAtk = -1;       // >= 0 overrides printed ATK (live duel stats)
    int overrideHp = -1;        // >= 0 overrides printed HP (live duel current HP)
    int overrideMaxHp = -1;     // >= 0 shows damaged tint when overrideHp < overrideMaxHp
    uint32_t extraKeywords = 0; // Dynamic runtime keywords (attached energies, equipments, etc.)
    bool shielded = false;      // Protective barrier aura around card (e.g. shieldThisTurn)
    bool showGlow = true;
    int cornerRadius = 12;
};

// Draws a PSBox TCG card using the approved Hybrid (Arcano Moderno B + Cyber Arcade C) layout,
// Pokémon-style Basic Energy layout, genuinely expanded Full-Art layout, and independent Foil layer.
void drawTcgElementIcon(ui::Canvas& canvas, int cx, int cy, int radius, TcgElement element);

// Draws the physical circular PixelLab keyword token medallion (Perfurar / Furtivo / Drenar) placed on top of a card.
void drawTcgKeywordToken(ui::Canvas& canvas, int cx, int cy, int size, uint32_t keywords, bool focused = false);

// Draws a cached PixelLab UI icon from assets/loft/tcg/ui/<name>.png.
void drawTcgUiIcon(ui::Canvas& canvas, const char* name, int x, int y, int w, int h);

void drawTcgCard(ui::Canvas& canvas,
                 const ui::Fonts& fonts,
                 const TcgCatalog& catalog,
                 const TcgCardDef& def,
                 ui::Rect rect,
                 float nowSeconds,
                 const TcgCardRenderOptions& opt = {});

// Draws the ornate PSBox TCG card back (for draw deck, AI hand, and face-down Traps).
void drawTcgCardBack(ui::Canvas& canvas,
                     const ui::Fonts& fonts,
                     ui::Rect rect,
                     float nowSeconds,
                     bool highlighted = false,
                     ui::Color accent = ui::rgba(0x38, 0xbd, 0xf8));

// Draws a PSBox Cyber hexagonal element badge (used on cards, deck previews, and filters).
void drawElementHexBadge(ui::Canvas& canvas,
                         const ui::Fonts& fonts,
                         int cx, int cy, int radius,
                         TcgElement elem,
                         const std::string& label,
                         bool spent = false);

// Draws a pure circular field energy icon (no hexagon or frame). Spent icons are
// greyed out and crossed through with a diagonal slash.
void drawFieldEnergyIcon(ui::Canvas& canvas,
                         int cx, int cy, int diameter,
                         TcgElement elem,
                         bool spent = false);

// Draws high-contrast outlined text (used on edge-to-edge Full-Art cards and overlays).
void drawOutlinedText(ui::Canvas& canvas,
                      const ui::Font& font,
                      const std::string& text,
                      int x,
                      int y,
                      int px,
                      ui::Color fg,
                      ui::Color outline = ui::rgba(6, 10, 20, 235),
                      int thickness = 1);

void drawOutlinedTruncatedText(ui::Canvas& canvas,
                               const ui::Font& font,
                               const std::string& text,
                               int x,
                               int y,
                               int px,
                               int maxWidth,
                               ui::Color fg,
                               ui::Color outline = ui::rgba(6, 10, 20, 235),
                               int thickness = 1);

// Draws a 100% uncut, aspect-preserved fullscreen artwork showcase over an immersive elemental backdrop.
void drawTcgCardArtworkShowcase(ui::Canvas& canvas,
                                const ui::Fonts& fonts,
                                const TcgCatalog& catalog,
                                const TcgCardDef& def,
                                bool fullArt,
                                bool foil,
                                ui::Rect screenRect,
                                float nowSeconds);

// Clears decoded PNG artwork cache (optional, e.g., when reloading custom assets).
void clearTcgArtCache();

} // namespace xc::loft::tcg
