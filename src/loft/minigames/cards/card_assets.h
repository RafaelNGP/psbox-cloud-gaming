// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "loft/minigames/cards/uno_engine.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "ui/pad_glyphs.h"

namespace xc::loft::cards {

// Loads a raw RGBA image from assets/loft/cards/<relPath> (cached across frames).
std::shared_ptr<const ui::Image> getCardAsset(const std::string& relPath);

// Loads & cover-resizes an asset from assets/loft/cards/<relPath> to w x h (cached across frames).
std::shared_ptr<const ui::Image> getCardAssetScaled(const std::string& relPath, int w, int h);

// Releases all cached raw & scaled card/table images (called before entering cloud streaming).
void releaseCardAssetCaches();

// Blits an RGBA sprite from assets/loft/cards/<relPath> scaled cleanly into dstRect with alpha.
bool drawCardSpriteFit(ui::Canvas& canvas,
                       const std::string& relPath,
                       ui::Rect dstRect,
                       uint8_t opacity = 255);

struct ChipDenomCount {
    int tierIndex = 0; // 0=25k platinum, 1=5k teal, 2=1k gold, 3=500 purple, 4=100 black, 5=25 green, 6=10 blue, 7=5 red
    int denom = 5;
    int count = 0;
    const char* asset = "";
    ui::Color fallbackCol{};
};

// Returns exact greedy chip breakdown across the 8 canonical casino denominations.
// For any multiple of 5, sum(denom * count) == amount is exact.
// Residuals 1..4 add 1 red chip so non-zero amounts are never visually empty.
std::vector<ChipDenomCount> decomposeCasinoChips(int amount);

// Returns the asset path ("poker/chip_*.png") for a tier index 0..7.
const char* casinoChipAssetForTier(int tierIndex);

// Draws neat stacked columns of casino poker chips representing exact denominations of `amount`.
void drawCasinoChipStack(ui::Canvas& canvas,
                         int centerX,
                         int baseBottomY,
                         int amount,
                         int chipDiameter = 26);

// Draws exact denomination stacks strictly clipped inside `bounds`, optionally flush-right aligned.
void drawCasinoChipStackInRect(ui::Canvas& canvas,
                               ui::Rect bounds,
                               int amount,
                               int preferredDiameter = 26,
                               bool alignRight = false);

// Draws the ivory & gold Dealer button puck ("D").
void drawDealerPuck(ui::Canvas& canvas,
                    const ui::Fonts& fonts,
                    int centerX,
                    int centerY,
                    int diameter = 28);

// Draws a stylized PSBox UM (UNO) card face with tilted inner oval, action emblems, and corner indices.
void drawStylizedUnoCardFace(ui::Canvas& canvas,
                             const ui::Fonts& fonts,
                             ui::Rect box,
                             const Card& card,
                             bool playable,
                             bool focused,
                             bool dimUnplayable,
                             bool drawContent = true);

// Draws a stylized PSBox UM card back (using um/card_back.png with optional 3D deck stack thickness).
void drawStylizedUnoCardBack(ui::Canvas& canvas,
                             const ui::Fonts& fonts,
                             ui::Rect box,
                             int stackLayers = 0,
                             bool drawContent = true);

// Draws an animated circular turn-direction ring around (cx, cy) showing clockwise/counter-clockwise flow.
void drawUnoDirectionRing(ui::Canvas& canvas,
                          int cx,
                          int cy,
                          int rx,
                          int ry,
                          int direction,
                          ui::Color activeColor,
                          float nowSec);

// Draws a frameless/smoked-velvet RDR2 / Prominence-style diegetic floating prompt trigger
// with dynamic PlayStation / Xbox / Keyboard glyph badge and optional trailing gold value or chip icon.
void drawDiegeticPromptTrigger(ui::Canvas& canvas,
                               const ui::Fonts& fonts,
                               ui::Rect r,
                               ui::PadButton padBtn,
                               bool isFaceButton,
                               const std::string& label,
                               const std::string& goldSuffix,
                               bool enabled,
                               bool focused,
                               ui::Color accentColor,
                               const char* trailingChipAsset = nullptr);

ui::Rect cardResultButton(int width, int height, bool exit);
void drawCardMatchResult(ui::Canvas& canvas, const ui::Fonts& fonts, bool poker, bool won,
                         const std::string& winner, int gold, bool exitFocused);

// Draws a tactile casino-chip preset medallion inside Poker's chip drawer (Min / 1/2 Pot / Pot / All-In).
void drawCasinoChipMedallion(ui::Canvas& canvas,
                             const ui::Fonts& fonts,
                             ui::Rect r,
                             const char* chipAsset,
                             const std::string& label,
                             bool enabled,
                             bool focused,
                             ui::Color accentColor);

} // namespace xc::loft::cards
