// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <memory>
#include <map>
#include <utility>
#include <optional>

#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <vector>

#include "loft/loft_avatar.h"
#include "loft/loft_faq.h"
#include "loft/loft_gifts.h"
#include "loft/minigames/cards/poker_objects.h"
#include "loft/loft_map.h"
#include "loft/loft_renderer.h"
#include "loft/loft_types.h"
#include "loft/minigames/cards/poker_ui.h"
#include "loft/minigames/arcade/arcade_game.h"
#include "loft/minigames/cards/uno_engine.h"
#include "loft/minigames/kart/kart_ui.h"
#include "loft/minigames/tcg/tcg_ui.h"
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
        Settings,
        MiniConsoleMenu,
        PokerGame,
        KartGame,
        TcgGame,
        Feedback,
        DailyWheel,
        RackTv,
        ArcadeGame,
        Faq
    };

    enum class DailySpinPhase {
        Idle = 0,
        Requesting,
        Spinning,
        Revealed
    };

    struct DailySpinReward {
        bool valid = false;
        std::string spinDay;
        int streak = 0;
        int sliceIndex = 0;
        std::string kind;
        std::string rewardId;
        int amount = 0;
        std::vector<std::string> cards;
    };

    struct DailySpinStatus {
        bool canSpin = false;
        std::string spinDay;
        int streak = 0;
        int nextResetSec = 0;
        uint64_t syncedAtMs = 0;
        DailySpinReward lastReward{};
    };

    enum class UnoAnimPhase {
        Idle = 0,       // Waiting for Player 0 input (or Game Over)
        TurnLeadIn,     // Highlighting acting bot + announcing "Vez de Bot X" before bot acts
        CardFlight,     // Card interpolating from seat/deck -> center discard pile (or deck -> seat on DrawAndPass)
        TurnBanner      // Card landed; impact ring + special badge + next player announcement
    };

    struct UnoAnimState {
        UnoAnimPhase phase = UnoAnimPhase::Idle;
        float elapsedSec = 0.0f;
        float durationSec = 0.0f;
        cards::UnoTurnEvent event{};

        // Visual snapshot so discard pile, active color & hand counts wait until card lands
        cards::Card displayTopCard{};
        cards::CardColor displayActiveColor = cards::CardColor::Red;
        int highlightedSeat = 0;
        std::array<int, 4> preTurnCounts{7, 7, 7, 7};
        bool hasPreTurnCounts = false;

        // Exact Player 0 hand card start rect when Player 0 plays
        bool hasCustomStartRect = false;
        ui::Rect customStartRect{};

        std::string bannerTitle;
        std::string bannerSubtitle;
    };

    explicit LoftScreen(const ui::Fonts& fonts);
    ~LoftScreen();

    void open(const std::string& profilePath = "", const std::string& gamertag = "Player", bool online = false);
    void setCompact43(bool on) {
        compact43_ = on;
        tcgUi_.setOffloadHandToSecondScreen(on);
        pokerObjects_.ui().setCompact43(on);
        kartUi_.setCompact43(on);
    }
    void setDualScreen(bool on) {
        if (dualScreen_ == on) return;
        dualScreen_ = on;
        wantsSmartGlassWebView_ = false;
        secondaryDirty_ = true;
        pokerObjects_.ui().setDualScreen(on);
        kartUi_.setDualScreen(on);
        tcgUi_.setDualScreen(on);
    }
    bool isDualScreen() const { return dualScreen_; }
    bool wantsSecondaryScreen() const;
    bool needsSecondaryRedraw(uint64_t nowMs) const;
    uint32_t recommendedFrameIntervalMs() const;
    void renderSecondary(ui::Canvas& canvas, uint64_t nowMs);
    bool handleSecondaryTouch(const app::shell::TouchEvent& ev);
    bool isFullFrameMinigame() const {
        if (compact43_) return false; // All 4 minigames render natively in 4:3 on compact DS displays!
        if (mode_ == Mode::TcgGame) return !tcgUi_.isSupportOnly() && tcgUi_.needsFullFrame169();
        return mode_ == Mode::ArcadeGame || mode_ == Mode::KartGame || mode_ == Mode::UnoGame ||
               mode_ == Mode::PokerGame;
    }
    void fillMinigameJson(json::Value& out) const;
    bool handleMinigameAction(const json::Value& body);
    bool renderTcgCardPng(const std::string& cardId, bool foil, bool fullArt,
                          int atk, int hp, int maxHp, std::string& outPng) const;
    void applyOnlineSnapshot(const json::Value& snapshot);
    void close();
    bool saveProfile();
    ui::AppUi::LoftWriter onlineWriter;
    std::function<void()> onUnoReward;
    ui::AppUi::LoftWriter kartSettlementWriter;
    std::function<bool(const json::Value&)> acceptKartSettlementSnapshot;
    std::function<void(std::string)> onCreateLoftRoom;
    std::function<void(std::string, std::string)> onJoinLoftRoom;
    std::function<void()> onLeaveLoftRoom;
    std::function<void()> onWatchLoftTv;
    std::function<void()> onRefreshLoftFriends;
    std::function<void(std::string)> onJoinLoftFriend;
    std::function<void(bool)> onAllowLoftFriendsChanged;
    void setLoftFriends(std::vector<LoftFriendVisit> friends);
    void setAllowLoftFriends(bool allowed);
    bool showMatchIndicators() const { return map_.wallet().showMatchIndicators; }
    bool allowsLoftFriends() const { return allowLoftFriends_; }
    bool loftFriendsVisible() const {
        return mode_ == Mode::Multiplayer && loftRoomForm_ == LoftRoomForm::None && loftRoomCode_.empty();
    }
    enum class RoomNotice { Joining, Joined, Failed, Left, Interrupted };
    void notifyLoftRoom(RoomNotice notice, const std::string& name);
    void setLoftRoomConnecting(const std::string& hostName);
    void setLoftRoomStatus(std::string code, bool hosting, std::string error = {}, bool privateRoomActive = false);
    void setLoftGuestRoom(const json::Value& room);
    void setLoftGuestTvFrame(ui::Image frame) { loftGuestTvFrame_ = std::move(frame); }
    bool isVisitingLoftRoom() const { return loftGuestMap_.has_value(); }
    const LoftMap& visualLoftMap() const { return loftGuestMap_ ? *loftGuestMap_ : map_; }
    const LoftAvatar& visualLoftAvatar() const { return loftGuestMap_ ? loftGuestAvatar_ : avatar_; }
    void setLoftPeerAvatar(LoftPeerAvatar peer);
    void setLoftPeerAvatar(std::optional<LoftPeerAvatar> peer, int role, bool syncHeld = false);
    void setLocalRoomRole(int role) { if (role > 0 && role < 10) guestRole_ = role; }
    int localRoomRole() const { return loftGuestMap_ || pendingGuestRoom_ ? guestRole_ : 0; }
    const LoftPeerAvatar* roomPeer(int role) const;
    void setRoomOfferId(int role, int id) { if (role > 0 && role < 10) offers_[role] = id; }
    int roomOfferId(int role) const { return role > 0 && role < 10 ? offers_[role] : 0; }
    std::string roomMessage(int role = -1) const;
    void receiveRoomMessage(const json::Value&, int role = -1);
    std::string roomHomePreview() const;
    void receiveRoomPreview(const std::string&);
    std::string takeMatchPreview() { return std::exchange(roomPlay_.outgoing, {}); }
    void clearLoftPeerAvatar() {
        resetRoomPlay();
        secondaryDirty_ = true;
    }
    std::string loftHeaderNames() const;
    json::Value loftRoomPublicSnapshot() const;

    // Returns true when the user exits the Loft back to the PSBox Home screen
    bool handleInput(const ui::NavInput& nav);
    bool handleTouch(const app::shell::TouchEvent& ev);
    bool handlePointer(int x, int y, bool clicked, int wheelDelta = 0, int mouseButton = 1);
    void handlePointerUp(int x = -1, int y = -1);
    void typeText(std::string_view utf8);
    void releaseCachesForStreaming();
    const char* debugModeName() const;
    void update(uint64_t nowMs);
    void render(ui::Canvas& canvas, uint64_t nowMs);

    bool showsHomeOnTv() const;
    json::Value loftTvState() const;
    bool guestBroadcastActive() const { return guestBroadcastActive_; }
    void endGuestBroadcast();
    bool setLoftGuestTvState(const json::Value& state);
    void setTvFrame(ui::Image frame) { tvFrame_ = std::move(frame); }
    bool isOpened() const { return isOpened_; }
    const std::string& profilePath() const { return profilePath_; }

    bool wantsClose() const { return wantsClose_; }
    bool takeHostTvRequest() {
        const bool requested = wantsHostTv_;
        wantsHostTv_ = false;
        return requested;
    }
    void clearCloseRequest() { wantsClose_ = false; }

    Mode mode() const { return mode_; }
    void setMode(Mode m);
    bool isInventoryWalkActive() const { return mode_ == Mode::Inventory && !confirmSellOpen_; }

    LoftMap& map() { return map_; }
    const LoftMap& map() const { return map_; }

    LoftAvatar& avatar() { return avatar_; }
    const LoftAvatar& avatar() const { return avatar_; }

    const char* objectActivity() const {
        if (mode_ == Mode::PokerGame) return pokerObjects_.activity();
        return mode_ == Mode::UnoGame ? uno().objectActivity(unoLocalSeat()) : "";
    }
    cards::UnoEngine& uno() { return unoFocus_ ? unoFocus_->game : uno_; }
    const cards::UnoEngine& uno() const { return unoFocus_ ? unoFocus_->game : uno_; }

    cards::PokerUi& pokerUi() { return pokerObjects_.ui(); }
    const cards::PokerUi& pokerUi() const { return pokerObjects_.ui(); }
    cards::PokerEngine& poker() { return pokerObjects_.ui().engine(); }
    const cards::PokerEngine& poker() const { return pokerObjects_.ui().engine(); }
    cards::PokerObjects& pokerObjects() { return pokerObjects_; }
    const cards::PokerObjects& pokerObjects() const { return pokerObjects_; }
    LoftGifts& gifts() { return gifts_; }
    const LoftGifts& gifts() const { return gifts_; }

    kart::KartUi& kartUi() { return kartUi_; }
    const kart::KartUi& kartUi() const { return kartUi_; }
    kart::KartEngine& kart() { return kartUi_.engine(); }
    const kart::KartEngine& kart() const { return kartUi_.engine(); }

    tcg::TcgUi& tcgUi() { return tcgUi_; }
    const tcg::TcgUi& tcgUi() const { return tcgUi_; }
    tcg::TcgEngine& tcg() { return tcgUi_.engine(); }
    const tcg::TcgEngine& tcg() const { return tcgUi_.engine(); }
    void openTcgQuickAlbum();
    void openSupportProject();

    media::CardAudioEvents takeUnoAudioEvents();
    UnoAnimPhase unoAnimPhase() const { return unoAnim_.phase; }
    const cards::UnoTurnEvent& unoLastAnimEvent() const { return unoAnim_.event; }
    cards::Card unoDisplayTopCard() const { return unoAnim_.displayTopCard; }
    cards::CardColor unoDisplayActiveColor() const { return unoAnim_.displayActiveColor; }
    int unoHighlightedSeat() const { return unoAnim_.highlightedSeat; }
    const std::string& unoBannerTitle() const { return unoAnim_.bannerTitle; }
    const std::string& unoBannerSubtitle() const { return unoAnim_.bannerSubtitle; }
    bool isUnoWildPickerOpen() const { return unoWildPickerOpen_; }
    const AvatarConfig& draftAvatarConfig() const { return draftAvatarCfg_; }
    void fastForwardUnoAnimation();

    const std::string& activeToast() const { return toastText_; }
    void showToast(const std::string& msg, uint64_t durationMs = 3500);

    // Direct helpers for unit/selftest verification
    bool atMultiplayerDoor(const LoftMap& room, const LoftAvatar& avatar) const;
    bool sitInRoom(const LoftMap&, LoftAvatar&, const PlacedItem&);
    struct RoomPlay {
        std::string localGame, remoteGame, liveGame, outgoing;
        bool watch = false, requested = false, allow = false, compatible = false;
        uint64_t nextCapture = 0;
        ui::Image received;
    } roomPlay_;
    ui::Image hostHomeFrame_;
    void resetRoomPlay();
    bool watchAvailable() const;
    bool roomInput(const ui::NavInput&);
    void renderRoomPlay(ui::Canvas&);
    void captureRoomGame(ui::Canvas&, uint64_t);
    std::string nearGameKey() const;
    bool openRoomGame(const PlacedItem* item);
    bool interactNearest();
    const PlacedItem* rackConsoleForTv(const PlacedItem& tv) const;
    bool openRackTv(const PlacedItem& tv);
    void activateRackTvOption(int option);
    const PlacedItem* nearestPickupItem() const;
    bool pickupBlocked(const PlacedItem& item) const;
    bool pickupNearestInInventoryMode();
    int shopTab() const { return shopTab_; }
    void setShopTab(int tab);
    const std::vector<CartEntry>& cart() const { return cart_; }

    // Direct Feedback & TCG Deck Rename text input
    bool wantsTextInput() const;
    void typeFeedbackText(std::string_view utf8);
    const std::string& feedbackMessage() const { return feedbackMessage_; }
    int feedbackCategoryIndex() const { return feedbackCategoryIdx_; }
    void setFeedbackCategoryIndex(int idx);
    bool isFeedbackSubmitting() const { return pendingFeedback_ != nullptr; }
    const std::string& feedbackStatusMessage() const { return feedbackStatusMsg_; }
    std::string offlineFeedbackPath() const;
    bool submitFeedbackNow();
    LoftFaqStore& faqStore() { return faqStore_; }
    const LoftFaqStore& faqStore() const { return faqStore_; }
    int faqSelectedIndex() const { return faqSelectedIdx_; }
    int faqAnswerScroll() const { return faqAnswerScrollPx_; }

    // Daily Wheel helpers
    const DailySpinStatus& dailySpinStatus() const { return dailySpinState_; }
    DailySpinPhase dailySpinPhase() const { return dailySpinPhase_; }
    const DailySpinReward& dailySpinResult() const { return dailySpinResult_; }
    float dailyWheelAngleRad() const { return dailyWheelAngleRad_; }
    const std::string& dailySpinErrorMessage() const { return dailySpinErrorMsg_; }
    bool triggerDailySpinNow();
    bool openDailySpinRewardBooster();
    bool useInventoryBoosterPack();
    void fastForwardDailySpinAnimation();

private:
    void renderTopBar(ui::Canvas& canvas, uint64_t nowMs);
    enum class GoldHud { CreditsOnly, BoosterShop, Loft };
    int goldHudWidth(int canvasWidth) const;
    void renderGoldHud(ui::Canvas& canvas, uint64_t nowMs, GoldHud style);
    void trackGoldCredits(const json::Value& snapshot);
    void renderBottomHud(ui::Canvas& canvas);
    void renderToast(ui::Canvas& canvas);
    bool activateLoftMenuItem(int item);
    void renderStartMenu(ui::Canvas& canvas, uint64_t nowMs);
    void renderInventoryDrawer(ui::Canvas& canvas);
    void renderSellConfirmModal(ui::Canvas& canvas, float nowSec);
    void renderDesignDrawer(ui::Canvas& canvas, float nowSec);
    void renderShopModal(ui::Canvas& canvas, float nowSec);
    void renderShopPreviewModal(ui::Canvas& canvas, float nowSec);
    void renderAvatarEditorModal(ui::Canvas& canvas);
    void renderCartModal(ui::Canvas& canvas);
    void renderTrophyWallModal(ui::Canvas& canvas);
    void renderUnoModal(ui::Canvas& canvas, float nowSec);
    void renderSecondaryUno(ui::Canvas& canvas, float nowSec);
    int unoSecondaryCardAt(int x, int y, int cw, int ch, int localSeat, bool horizontalStrip = false) const;
    bool handleSecondaryUnoTouch(int x, int y, bool down, bool playSelected = true);
    void renderMiniConsoleModal(ui::Canvas& canvas);
    void renderRackTvModal(ui::Canvas& canvas);
    void renderMultiplayerModal(ui::Canvas& canvas);
    void renderSettingsModal(ui::Canvas& canvas);
    void renderFeedbackModal(ui::Canvas& canvas, float nowSec);
    void renderFaqModal(ui::Canvas& canvas, float nowSec);
    void renderDailyWheelModal(ui::Canvas& canvas, uint64_t nowMs, float nowSec, bool scrimAlreadyApplied = false);

    void resetUnoUiState(bool startNew);
    void selectUnoDraw(int count);
    bool unoDrawFocused() const;
    bool prepareUnoPointerTurn();
    void activateUnoDraw();
    void engageMatchAsync(const char* gameKey, const std::string& matchId);
    void beginUnoTurnLeadIn(int botPlayer);
    void updateUnoAnimation(float dt);
    void awardUnoVictoryIfNeeded();
    void awardKartVictoryIfNeeded();
    void pollKartSettlement();
    void pollFeedbackSubmission();
    void pollDailySpinSubmission();
    void pollTcgOnlineSubmissions();
    void pollSupportRefresh();
    void flushPendingDailySpinSnapshot();
    int liveDailySpinResetSec(uint64_t nowMs) const;
    bool saveOfflineFeedback(const std::string& category, const std::string& message);
    void bindOnlineTcgCallbacks();
    void syncTcgState();

    void openDesignMode();
    void cancelDesignMode();
    void commitDesignOrOpenCart();

    void openAvatarEditorMode();
    void openAvatarEditorOnFirstVisit();
    void cancelAvatarEditorMode();
    void commitAvatarOrOpenCart();

    const ui::Fonts& fonts_;
    json::Value lastSnapshot_;
    int64_t lastDynamicCatalogVersion_ = -1;
    json::Value savedEdit_;
    json::Value editableState() const;
    bool commitOnlineEdit(json::Value edit);
    void queueAsyncLayoutSave();
    void pollAsyncLayoutSave();
    void flushAsyncLayoutSave();
    void computeCarryBoundsFor(const std::string& catalogId, int rot, int& outMinTy, int& outMaxTy, int& outMaxTx) const;
    bool updateCarryTileFromScreen(int x, int y);
    struct AsyncLayoutSave;
    std::shared_ptr<AsyncLayoutSave> asyncLayoutSave_;
    bool asyncLayoutDirty_ = false;
    int sellOnlineItem(const char* kind, const std::string& key);
    bool checkout(const std::vector<CartEntry>& cart);
    int shopBasePrice(const FurnitureSpec& spec) const;
    int cartUnitPrice(const CartEntry& entry) const;
    int inventoryRefund(const std::string& key) const;
    bool repairingEntrance_ = false;
    bool committingOnlineEdit_ = false;
    bool onlineAccount_ = false;
    int onlineGold_ = 0;
    std::string goldCreditAccount_;
    int64_t goldCreditBaseline_ = -1;
    std::set<std::string> seenGoldCredits_;
    std::deque<int> pendingGoldCredits_;
    uint64_t goldCreditStartMs_ = 0;
    bool waitingForAccount_ = false;
    uint64_t waitingSinceMs_ = 0;
    bool welcomeToastPending_ = false;
    std::string onlineContents_;
    std::vector<std::string> pendingConsumedKeys_;
    int displayedGold() const { return onlineAccount_ ? onlineGold_ : map_.wallet().gold; }
    LoftMap map_;
    LoftAvatar avatar_;
    LoftRenderer renderer_;
    static constexpr int kUnoRoles = 10;
    struct UnoTableState {
        std::string key, match;
        cards::UnoEngine game{};
        json::Value moves = json::Value::array();
        // -1 unclaimed, -2 reserved for a disconnected participant.
        std::array<int,4> owner{-1,-1,-1,-1};
        std::array<std::optional<AvatarConfig>,4> portraits{};
        // -2 outside, -1 watching, 0..3 playing at an absolute seat.
        std::array<int,kUnoRoles> view{-2,-2,-2,-2,-2,-2,-2,-2,-2,-2};
        std::array<int,kUnoRoles> gold{};
        int64_t revision = 0, turn = 0;
        float delay = 0, elapsed = 0;
        bool reserved(int seat, int role) const {
            return !game.isGameOver() && owner[seat] != -1 && owner[seat] != role;
        }
    };
    // Node addresses stay stable while other objects start or finish matches.
    std::map<std::string,UnoTableState> unoTables_;
    UnoTableState* unoFocus_ = nullptr;
    std::array<int64_t,kUnoRoles> unoPeerAck_{};
    int64_t unRequest_ = 0, unAck_ = 0, unRevision_ = 0;
    json::Value unPending_;
    bool unoTableActive() const { return unoFocus_ != nullptr; }
    int unoLocalSeat() const { return unoFocus_ ? std::max(-1,unoFocus_->view[localRoomRole()]) : 0; }
    const UnoTableState* unoTable(const std::string&) const;
    bool activeUnoGame(const PlacedItem&) const;
    void reconcileUnoTables();
    void disconnectUnoRole(int);
    void resetUnoSession();
    void closeUnoTable(UnoTableState&);
    const AvatarConfig* unoSeatAvatar(int) const;
    int tablePosition(int role, const std::string& key) const;
    std::vector<const PlacedItem*> playingTables() const;
    std::vector<const LoftPeerAvatar*> visiblePeers() const;
    std::string unoPrompt(bool& informational) const;
    void openUnoTable(const PlacedItem&);
    bool joinUnoTable(const std::string&,int role,int seat);
    void leaveUnoTable();
    void restartUnoTable();
    void tickUnoTable(float);
    static std::array<int, 4> captureUnoCounts(const cards::UnoEngine& game);
    static int unoRecordedMoveIndex(const cards::UnoTurnEvent& ev, int requestedIndex);
    static void executeUnoEngineAction(cards::UnoEngine& game, int seat, int index,
                                       cards::CardColor color, bool isBot, cards::UnoTurnEvent& outEvent);
    void executeUnoLocalTurn(int index, cards::CardColor color);
    void submitUnoTurn(int,int);
    void playUnoTurn(UnoTableState&,int role,int index,int color);
    void animateRoomTurn(const cards::UnoTurnEvent&,cards::Card,cards::CardColor,const std::array<int,4>&);
    json::Value unoRoomMessage(int role) const;
    void receiveUnoRoomMessage(const json::Value&,int role);
    void requestUnoAction(const std::string&,const std::string&,int,int = 0);
    cards::UnoEngine uno_;
    friend class cards::PokerObjects;
    cards::PokerObjects pokerObjects_;
    friend class LoftGifts;
    LoftGifts gifts_;
    std::string kartMatch_;
    int64_t kartMatchStartedAtSec_ = 0;
    struct KartSettlement;
    std::shared_ptr<KartSettlement> pendingKartSettlement_;
    bool checkUnconfirmedKart_ = true;
    uint64_t nextKartRetryMs_ = 0;
    int kartRetryBackoffStep_ = 0;
    void retryUnconfirmedKartReplayIfNeeded(uint64_t nowMs);
    void flushUnconfirmedKartReplayBeforeNewCup();
    std::string kartResumeFilePath() const;
    std::optional<kart::KartSavedCup> loadSavedKartCup() const;
    void saveSavedKartCup(const kart::KartSavedCup& cup);
    void clearSavedKartCup();
    std::string tcgMatch_;
    bool unoEngaged_ = false;
    bool kartEngaged_ = false;
    bool tcgEngaged_ = false;
    bool kartSettled_ = false;
    float unoMatchElapsedSec_ = 0.0f;
    float kartMatchElapsedSec_ = 0.0f;
    float tcgMatchElapsedSec_ = 0.0f;
    kart::KartUi kartUi_;
    std::optional<arcade::Game> arcadeGame_;
    json::Value arcadeVersion_;
    arcade::Input arcadeInput_;
    std::optional<uint64_t> arcadeMoveFinger_, arcadeFireFinger_;
    int arcadeTouchDirection_ = 0;
    float arcadeTicks_ = 0;
    void renderArcade(ui::Canvas& canvas);
    void arcadeAccept();
    tcg::TcgUi tcgUi_;

    std::string profilePath_;
    bool visitedWithoutProfile_ = false;
    Mode mode_ = Mode::Explore;
    bool isOpened_ = false;
    bool wantsClose_ = false;
    bool wantsHostTv_ = false;

    uint64_t lastUpdateMs_ = 0;
    uint64_t lastMoveMs_ = 0;
    std::optional<uint64_t> touchMoveFinger_;
    float touchMoveX_ = 0.0f;
    float touchMoveY_ = 0.0f;
    void renderExploreTouchControls(ui::Canvas& canvas) const;
    uint32_t fridgeRngState_ = 0;

    // Camera state
    float cameraX_ = 0.0f;
    float cameraY_ = 0.0f;
    float cameraZoom_ = 3.0f;

    // Toast notification
    std::string toastText_;
    uint64_t toastUntilMs_ = 0;

    // Start Menu (Pokémon FireRed style)
    int startMenuIdx_ = 0;
    int miniConsoleIdx_ = 0;
    int rackTvOption_ = 0;
    std::string rackTvUid_;
    std::string focusedRoomTvUid_;
    float roomTvZoomProgress_ = 0.0f;
    bool roomTvFocused_ = false;
    bool guestBroadcastActive_ = false;
    bool requireGuestBroadcast();
    bool roomTvGameChannel_ = false;
    bool roomTvChannelInputHeld_ = false;
    ui::Image tvFrame_;
    std::string loftRoomCode_;
    bool privateLoftRoomActive_ = false;
    std::string loftRoomDraft_;
    std::string loftRoomError_;
    std::string loftConnecting_;
    ui::Color roomToastColor_ = 0;
    bool loftRoomHosting_ = false;
    bool loftRoomWaiting_ = false;
    enum class LoftRoomForm { None, Create, Join };
    LoftRoomForm loftRoomForm_ = LoftRoomForm::None;
    std::string loftRoomPin_;
    bool loftRoomEditingPin_ = false;
    int loftRoomKey_ = 0;
    std::vector<LoftFriendVisit> loftFriends_;
    std::vector<ui::Image> loftFriendPortraits_;
    int loftFriendsFirst_ = 0;
    bool allowLoftFriends_ = false;
    void submitLoftRoomForm();
    void activateLoftFriend(int index);
    void handleGuestRoomInput(const ui::NavInput& nav);
    void renderGuestRoom(ui::Canvas& canvas, float nowSec);
    void focusRoomTv(const PlacedItem& tv);
    const PlacedItem* roomTvCameraTarget() const;
    const PlacedItem* focusedRoomTv() const;
    bool handleRoomTvInput(const ui::NavInput& input);
    void resetRoomTvFocus();
    void confirmRoomTv();
    void applyRoomTvCamera(const ui::Canvas& canvas, const PlacedItem& tv,
                           float& x, float& y, float& zoom) const;
    void interactGuestRoom();
    void requestLeaveGuestRoom();
    std::optional<LoftMap> loftGuestMap_;
    LoftAvatar loftGuestAvatar_;
    ui::Image loftGuestTvFrame_;
    std::string loftGuestRoomTitle_;
    uint64_t guestExitFadeAt_ = 0;
    uint64_t guestEntryFadeAt_ = 0;
    std::optional<json::Value> pendingGuestRoom_;
    uint64_t loftGuestMoveMs_ = 0;
    std::optional<LoftPeerAvatar> loftPeerAvatar_; // first link for legacy two-player features
    std::array<std::optional<LoftPeerAvatar>,10> roomPeers_;
    std::array<int,10> offers_{};
    int guestRole_ = 1;
    struct DecorOut {
        int64_t packet = 0;
        int head = 0, tail = 0;
        std::array<std::optional<AvatarConfig>,10> look;
        int64_t ack = 0, sent = 0;
        std::string baseline, pending;
        std::vector<std::string> pieces;
        size_t next = 0;
    };
    struct DecorIn {
        int64_t packet = 0;
        int64_t ack = 0, receiving = 0;
        std::string baseline;
        std::vector<std::string> pieces;
    } decorIn_;
    mutable std::array<DecorOut,10> decorOut_;
    mutable int64_t decorSequence_ = 0;
    mutable std::string publicDecor_;
    mutable unsigned decorReaders_ = 0;
    json::Value pendingGuestPlace_;
    int64_t guestPlaceSeq_ = 0;
    std::array<int64_t, 10> guestPlaceAck_{};
    json::Value pendingGuestConsume_;
    int64_t guestConsumeSeq_ = 0;
    std::array<int64_t, 10> guestConsumeAck_{};
    void appendRoomState(json::Value& msg, int role) const;
    void readRoomState(const json::Value& msg, int role);

    // Inventory & Placement state
    int invFocusIdx_ = 0;
    bool carryingActive_ = false;
    std::string carryingInventoryKey_;
    std::string carryingCatalogId_;
    ui::Color carryingPrimaryColor_ = 0;
    ui::Color carryingSecondaryColor_ = 0;
    int carryingUsesLeft_ = -1;
    int carryingTx_ = 12;
    int carryingTy_ = 10;
    int carryingRot_ = 0;
    bool confirmSellOpen_ = false;
    std::string confirmSellKey_;
    int confirmSellFocusBtn_ = 0; // 0=Cancelar (safe default), 1=Confirmar Venda

    // Design mode (live draft + zoom out; unified Avatar-style rows + inline HSL)
    RoomStyle savedRoomStyle_;
    RoomStyle draftRoomStyle_;
    int designSectionIdx_ = 0; // 0=Floor, 1=Wall, 2=Window/Curtain, 3=Save/Buy
    int designColIdx_ = 0;

    // Shop mode (kShopTabCount tabs: 0=Todos + 9 categories; shopScrollOffset_ = top visible grid row)
    int shopTab_ = 0;
    int shopItemIdx_ = 0;
    int shopScrollOffset_ = 0;
    std::string previewKind_;
    std::string previewItemId_;
    bool previewFromDesign_ = false;
    ui::Color previewPrimaryColor_ = 0;
    ui::Color previewSecondaryColor_ = 0;
    int previewColorRow_ = 0;   // 0=Channel1, 1=Channel2 (if 2ch), colorChannels=Buy button
    int previewColorCol_ = 0;   // 0=Original, 1..16=kRichPalette[0..15], 17=HSL
    int previewRot_ = 0;        // 0..3 spin preview for rotatable chairs & sofas

    // Avatar Editor mode (fixed left 360 preview + all-at-once right thumbnail/swatch gallery + inline HSL color picker)
    AvatarConfig savedAvatarCfg_;
    AvatarConfig draftAvatarCfg_;
    std::string draftEmote_;
    std::vector<std::string> draftEmotes_;
    std::vector<CartEntry> pendingAvatarCart() const;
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
    int unoReturnCard_ = 0;
    bool unoExitOpen_ = false;
    bool unoExitSelected_ = false;
    bool unoPointer_ = false;
    void requestUnoExit();
    void renderUnoExit(ui::Canvas&);
    bool clickUnoExit(int x, int y, int w, int h);
    bool unoResultExitFocused_ = false;
    bool unoWildPickerOpen_ = false;
    int unoWildPendingCardIdx_ = -1;
    int unoWildColorFocus_ = 0;
    bool unoWinAwarded_ = false;
    int unoVerifiedGold_ = 0;
    std::string unoMatch_;
    json::Value unoMoves_;
    UnoAnimState unoAnim_{};
    media::CardAudioEvents unoAudio_{};

    // Settings state
    int settingsFocusIdx_ = 0;

    // Feedback modal state
    struct FeedbackSubmission;
    std::shared_ptr<FeedbackSubmission> pendingFeedback_;
    int feedbackCategoryIdx_ = 0; // 0=suggestion, 1=bug, 2=balance, 3=other
    int feedbackFocusZone_ = 1;   // 0=Categories, 1..4=OSK rows, 5=Utility bar, 6=Submit footer
    int feedbackFocusCol_ = 0;    // Column index within focused zone
    bool feedbackShift_ = true;
    bool feedbackAutoShift_ = true;
    bool feedbackAccents_ = false;
    bool feedbackSystemImeOpen_ = false;
    std::string feedbackMessage_;
    std::string feedbackStatusMsg_;
    bool feedbackStatusError_ = false;

    // Daily Wheel modal state
    struct DailySpinSubmission;
    std::shared_ptr<DailySpinSubmission> pendingDailySpin_;
    struct TcgOnlineSubmission;
    std::vector<std::shared_ptr<TcgOnlineSubmission>> pendingTcgOnline_;
    struct SupportRefreshSubmission;
    std::shared_ptr<SupportRefreshSubmission> pendingSupportRefresh_;
    mutable ui::Rect goldCounterRect_{};
    mutable ui::Rect faqHeaderBtnRect_{};
    mutable ui::Rect faqSecHeaderBtnRect_{};
    LoftFaqStore faqStore_;
    int64_t lastFaqServerVersion_ = 0;
    int faqSelectedIdx_ = 0;
    int faqListScrollPx_ = 0;
    int faqAnswerScrollPx_ = 0;
    int faqMaxListScrollPx_ = 0;
    int faqMaxAnswerScrollPx_ = 0;
    int faqTouchDragZone_ = 0; // 0=none, 1=list, 2=answer
    int faqTouchLastY_ = 0;
    bool faqTouchDragged_ = false;
    json::Value pendingDailySpinSnapshot_;
    DailySpinStatus dailySpinState_{};
    DailySpinPhase dailySpinPhase_ = DailySpinPhase::Idle;
    DailySpinReward dailySpinResult_{};
    float dailyWheelAngleRad_ = 0.0f;
    float dailyWheelStartAngleRad_ = 0.0f;
    float dailyWheelTargetAngleRad_ = 0.0f;
    float dailySpinElapsedSec_ = 0.0f;
    float dailySpinDurationSec_ = 2.8f;
    int dailySpinFocusBtn_ = 0; // 0=Spin CTA, 1=Close/Back
    std::string dailySpinErrorMsg_;
    int drawLoftHeaderIdentity(ui::Canvas& canvas, int x, int barH, int rightLimit) const;
    void renderSecondaryTopBar(ui::Canvas& canvas, uint64_t nowMs);
    void renderSecondaryHub(ui::Canvas& canvas, uint64_t nowMs);
    void renderConfirmExitModal(ui::Canvas& canvas);
    bool handlePointerInCanvas(int x, int y, bool clicked, int cw, int ch, int wheelDelta = 0, int mouseButton = 1);
    int modalCanvasW() const { return dualScreen_ ? 1280 : 1920; }
    int modalCanvasH() const { return dualScreen_ ? 960 : 1080; }
    bool isNonSupportMinigame() const {
        return mode_ == Mode::ArcadeGame || mode_ == Mode::UnoGame || mode_ == Mode::PokerGame || mode_ == Mode::KartGame ||
               (mode_ == Mode::TcgGame && !tcgUi_.isSupportOnly());
    }

    Mode tcgReturnMode_ = Mode::Explore;
    bool compact43_ = false;
    bool dualScreen_ = false;
    bool wantsSmartGlassWebView_ = false;
    bool confirmExitOpen_ = false;
    int confirmExitFocusBtn_ = 0;
    mutable bool secondaryDirty_ = true;
    mutable uint64_t lastSecondaryRenderMs_ = 0;
};

} // namespace xc::loft
