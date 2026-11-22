// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "loft/loft_avatar.h"
#include "loft/loft_map.h"
#include "loft/loft_renderer.h"
#include "loft/loft_types.h"
#include "loft/minigames/cards/uno_engine.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"

namespace xc::loft {

class LoftScreen {
public:
    enum class Mode {
        Explore = 0,
        StartMenu,
        Inventory,
        Design,
        Shop,
        ShopPreview,
        AvatarEditor,
        Cart,
        TrophyWall,
        UnoGame,
        Multiplayer,
        Settings
    };

    explicit LoftScreen(const ui::Fonts& fonts);

    void open(const std::string& profilePath = "", const std::string& gamertag = "Player");
    void saveProfile() const;

    // Returns true when the user exits the Loft back to the PSBox Home screen
    bool handleInput(const ui::NavInput& nav);
    bool handlePointer(int x, int y, bool clicked, int wheelDelta = 0);
    void update(uint64_t nowMs);
    void render(ui::Canvas& canvas, uint64_t nowMs);

    bool wantsClose() const { return wantsClose_; }
    void clearCloseRequest() { wantsClose_ = false; }

    Mode mode() const { return mode_; }
    void setMode(Mode m);

    LoftMap& map() { return map_; }
    const LoftMap& map() const { return map_; }

    LoftAvatar& avatar() { return avatar_; }
    const LoftAvatar& avatar() const { return avatar_; }

    cards::UnoEngine& uno() { return uno_; }
    const cards::UnoEngine& uno() const { return uno_; }

    const std::string& activeToast() const { return toastText_; }
    void showToast(const std::string& msg, uint64_t durationMs = 3500);

    // Direct helpers for unit/selftest verification
    bool interactNearest();
    bool pickupNearestInInventoryMode();
    int shopTab() const { return shopTab_; }
    void setShopTab(int tab);
    const std::vector<CartEntry>& cart() const { return cart_; }

private:
    void renderTopBar(ui::Canvas& canvas);
    void renderBottomHud(ui::Canvas& canvas);
    void renderToast(ui::Canvas& canvas);
    void renderStartMenu(ui::Canvas& canvas);
    void renderInventoryDrawer(ui::Canvas& canvas);
    void renderDesignDrawer(ui::Canvas& canvas);
    void renderShopModal(ui::Canvas& canvas, float nowSec);
    void renderShopPreviewModal(ui::Canvas& canvas, float nowSec);
    void renderAvatarEditorModal(ui::Canvas& canvas);
    void renderCartModal(ui::Canvas& canvas);
    void renderTrophyWallModal(ui::Canvas& canvas);
    void renderUnoModal(ui::Canvas& canvas);
    void renderMultiplayerModal(ui::Canvas& canvas);
    void renderSettingsModal(ui::Canvas& canvas);

    void openDesignMode();
    void cancelDesignMode();
    void commitDesignOrOpenCart();

    void openAvatarEditorMode();
    void cancelAvatarEditorMode();
    void commitAvatarOrOpenCart();

    const ui::Fonts& fonts_;
    LoftMap map_;
    LoftAvatar avatar_;
    LoftRenderer renderer_;
    cards::UnoEngine uno_;

    std::string profilePath_;
    Mode mode_ = Mode::Explore;
    bool wantsClose_ = false;

    uint64_t lastUpdateMs_ = 0;
    uint64_t lastMoveMs_ = 0;
    uint64_t unoSessionStartMs_ = 0;

    // Camera state
    float cameraX_ = 0.0f;
    float cameraY_ = 0.0f;
    float cameraZoom_ = 3.0f;

    // Toast notification
    std::string toastText_;
    uint64_t toastUntilMs_ = 0;

    // Start Menu (Pokémon FireRed style)
    int startMenuIdx_ = 0;

    // Inventory & Placement state
    int invFocusIdx_ = 0;
    bool carryingActive_ = false;
    std::string carryingCatalogId_;
    int carryingTx_ = 12;
    int carryingTy_ = 10;
    int carryingRot_ = 0;

    // Design mode (live draft + zoom out)
    RoomStyle savedRoomStyle_;
    RoomStyle draftRoomStyle_;
    int designSectionIdx_ = 0; // 0=Floor Pattern, 1=Floor Color, 2=Wall Pattern, 3=Wall Color, 4=Window Decor, 5=Curtain Color, 6=Save/Buy

    // Shop mode (3 tabs: 0=Móveis, 1=Comidas, 2=Minigames)
    int shopTab_ = 0;
    int shopItemIdx_ = 0;
    int shopScrollOffset_ = 0;
    std::string previewKind_;
    std::string previewItemId_;
    bool previewFromDesign_ = false;

    // Avatar Editor mode (fixed left 360 preview + all-at-once right thumbnail/swatch gallery + inline HSL color picker)
    AvatarConfig savedAvatarCfg_;
    AvatarConfig draftAvatarCfg_;
    Facing previewFacing_ = Facing::Down;
    int avatarSectionIdx_ = 0; // 0..13 visual rows (Skin, Eyes, EyeColor, Mouth, Acc, AccColor, Hair, HairColor, Outfit, OutfitColor, Pants, PantsColor, Shoes, ShoeColor) + 14=Save
    int avatarColIdx_ = 0;     // Focused thumbnail card or color swatch within current row
    int avatarScrollOffset_ = 0; // Smooth vertical pixel scroll inside the right gallery
    bool colorPickerOpen_ = false;
    int colorPickerRow_ = 0;       // 0=Hue, 1=Saturation, 2=Lightness, 3=Confirm
    int colorPickerTargetSec_ = 0; // Color slot: 0=Skin, 1=Eye, 2=Accessory, 3=Hair, 4=Outfit, 5=Pants, 6=Shoe
    float colorPickerH_ = 24.0f;   // 0..360
    float colorPickerS_ = 72.0f;   // 0..100
    float colorPickerL_ = 72.0f;   // 12..96
    ui::Color colorPickerBackup_ = ui::rgba(0xf0, 0xbf, 0xa0);

    // Cart state
    Mode cartReturnMode_ = Mode::Design;
    std::vector<CartEntry> cart_;
    int cartFocusIdx_ = 0;

    // Trophy Wall state
    int trophySlotIdx_ = 0;
    int trophyPoolIdx_ = 0;

    // UNO UI state
    int unoHandIdx_ = 0;

    // Settings state
    int settingsFocusIdx_ = 0;
};

} // namespace xc::loft
