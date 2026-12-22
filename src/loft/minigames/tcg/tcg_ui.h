// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <functional>

#include <cstdint>
#include <string>
#include <vector>

#include "loft/minigames/tcg/tcg_catalog.h"
#include "loft/minigames/tcg/tcg_replay.h"
#include "loft/online_lobby_kit.h"
#include "util/json.h"
#include "loft/minigames/tcg/tcg_types.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"

namespace xc::loft::tcg {

enum class TcgScreen : uint8_t {
    MainMenu = 0,
    BoosterShop = 1,
    DeckBuilder = 2,
    Album = 3,
    DuelArena = 4,
    OpponentSelect = 5,
    AiTierSelect = 6,
    OnlineLobby = 7,
    TutorialSelect = 8
};

class TcgUi {
public:
    TcgUi() = default;

    // Full TCG entry from Mesa de TCG, game_tcg playmat, or Mini Videogame
    void openMainMenu(const TcgProfile& profile,
                      int currentGold,
                      const std::string& playerName,
                      uint32_t seed = 0x54434755u,
                      const std::string& p2pRoomCode = "");

    // Quick access from Loft Start Menu (Esc): strictly Deck Builder & Album ONLY!
    void openQuickAlbumAndDeck(const TcgProfile& profile,
                               int currentGold,
                               const std::string& playerName);

    // Free Daily-Wheel / Inventory Booster Reveal Theater (0 Gold charged; reveals server-granted pulls)
    void openRewardBoosterReveal(const TcgProfile& profile,
                                 int currentGold,
                                 const std::string& playerName,
                                 uint32_t rngSeed,
                                 const std::string& p2pRoomCode,
                                 const std::vector<TcgBoosterPull>& pulls,
                                 bool returnToLoft = true);

    // "Apoiar o Projeto" from the Loft Start Menu: only the support amount / checkout flow,
    // no TCG lobby behind it. Closing the modal (or the QR panel) returns to the Loft.
    void openSupportOnly(int currentGold, const std::string& playerName);
    bool isSupportOnly() const { return supportOnly_; }

    void syncExternalProfile(const TcgProfile& profile) {
        profile_ = profile;
        syncTutorialCompletedFromProfile();
    }
    void syncExternalGold(int currentGold) {
        gold_ = currentGold;
    }
    int currentGold() const { return gold_; }
    void setP2pRoomCode(const std::string& code) { p2pRoomCode_ = code; }

    void update(float dtSeconds);
    void handleInput(const ui::NavInput& nav);
    bool handlePointer(int x, int y, bool clicked, int wheelDelta = 0, int mouseButton = 1);
    void handlePointerUp(int x = -1, int y = -1);
    void handleTouchDown(int x, int y);
    bool wantsTextInput() const;
    void typeText(std::string_view utf8);
    void render(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const;
    // Global background-queue pill & Ready Check overlay when the player roams the Loft freely
    void renderGlobalOnlineOverlays(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const;
    bool handleGlobalOnlinePointer(int x, int y, bool clicked);

    media::CardAudioEvents takeAudioEvents();
    TcgScreen screen() const { return screen_; }
    void setOffloadHandToSecondScreen(bool on) { offloadHandToSecondScreen_ = on; }
    void setDualScreen(bool on) { dualScreen_ = on; }
    bool needsFullFrame169() const { return false; }
    void fillCompanionJson(json::Value& out) const;
    bool handleCompanionAction(const json::Value& body);
    bool renderCardPng(const ui::Fonts& fonts, const std::string& cardId, bool foil, bool fullArt,
                       int atk, int hp, int maxHp, std::string& outPng) const;
    bool isQuickAlbumOnly() const { return quickAlbumOnly_; }
    bool consumeExitRequest();
    bool consumeSupportRequest();
    bool supportAmountOpen() const { return supportAmountOpen_; }
    int supportAmountMinor() const { return supportAmountMinor_; }
    void setSupportCheckoutEnabled(bool enabled, bool live = false, bool pilot = false) {
        supportCheckoutEnabled_ = enabled;
        supportLiveCheckout_ = live;
        supportPilotCheckout_ = pilot;
        supportAmountMinor_ = pilot ? 100 : 1000;
    }
    void setSupportFxRates(const std::unordered_map<std::string, double>& rates, const std::string& countryCode = "") {
        if (!rates.empty()) supportFxRates_ = rates;
        if (!countryCode.empty()) supportCountryCode_ = countryCode;
    }
    bool supportQrOpen() const { return !supportCheckoutUrl_.empty(); }
    bool supportConfirmed() const { return supportConfirmed_; }
    int supportConfirmedDelta() const { return supportConfirmedDelta_; }
    const std::string& supportCheckoutRef() const { return supportCheckoutRef_; }
    bool supportCheckoutIsLive() const { return supportCheckoutLive_; }
    void showSupportQr(const std::string& url, bool openedInBrowser = false,
                       const std::string& orderRef = "", bool isLive = true) {
        supportCheckoutUrl_ = url;
        supportCheckoutRef_ = orderRef;
        supportCheckoutLive_ = isLive;
        supportOpenedInBrowser_ = openedInBrowser;
        supportConfirmed_ = false;
        supportConfirmedDelta_ = 0;
        supportPollAccumSec_ = 0.0f;
        supportPollElapsedSec_ = 0.0f;
    }
    void confirmSupportPayment(int goldCredited) {
        if (!supportQrOpen() || goldCredited <= 0) return;
        supportConfirmed_ = true;
        supportConfirmedDelta_ = goldCredited;
    }
    bool isBoosterEffectActive() const {
        return screen_ == TcgScreen::BoosterShop &&
               (isBoosterAnimating() || boosterFlipSec_ >= 0.0f || boosterFlingSec_ >= 0.0f ||
                boosterDragging_ || !boosterParticles_.empty());
    }
    std::function<void()> onRequestSupportRefresh;
    void showCheckoutUnavailable();
    void notifySupportBrowserResult(bool opened);
    void showExternalNotice(const std::string& msg, float durationSec = 4.0f);
    bool consumeProfileDirty(TcgProfile& outProfile);
    bool consumeGoldDelta(int& outDelta, std::string& outDescription, bool& outDuelReward);

    // Direct helpers for selftests & unit verification
    void openAiTierSelectScreen();
    void openOpponentSelectScreen();
    void openOnlineLobbyScreen();
    void openBoosterShopScreen();
    void openDeckBuilderScreen();
    void openAlbumScreen();
    void openAlbumForDeckPicker();
    void openTutorialSelectScreen();
    bool startTutorialLesson(int lessonIdx);
    bool isTutorialMatch() const { return tutorialLesson_ >= 0; }
    static constexpr int kTutorialLessonCount = 6;
    static const char* tutorialLessonId(int lessonIdx);
    bool isTutorialLessonCompleted(int lessonIdx) const;
    int tutorialCompletedCount() const;
    int tutorialStepIndex() const { return tutorialStepIdx_; }
    int tutorialStepCount() const { return static_cast<int>(tutorialSteps_.size()); }
    int tutorialFocusIndex() const { return tutorialFocusIdx_; }
    bool isDuelBrowseHandMode() const { return duelMode_ == DuelInputMode::BrowseHand; }
    bool hasPendingTutorialBooster() const { return !pendingTutorialBoosterPulls_.empty(); }
    bool openPendingTutorialBooster();
    void setVerifiedMulliganEnabled(bool enabled) { verifiedMulliganEnabled_ = enabled; }
    void setAutoPassEnabled(bool enabled) { autoPassEnabled_ = enabled; }
    bool isAutoPassEnabled() const { return autoPassEnabled_; }
    const std::string& onlineRewardCapReason() const { return onlineRewardCapReason_; }
    bool isOnlineSettleDone() const { return onlineSettleDone_; }
    bool isOnlineSettleFailed() const { return onlineSettleFailed_; }
    // Practice Mode (0 Gold): choose any of the 12 duelists freely without Gold settlement
    bool startDuelAgainstOpponent(int opponentIdx, uint32_t seed = 0);
    // Ranked AI Duel (Valendo Gold): opponent deterministically drawn from (tier, seed)
    bool startDuelNow(TcgAiTier tier, uint32_t seed = 0);
    // Online Casual / Private Room PvP Duel (perspective-aware for localSeat 0 or 1)
    bool startOnlinePvpDuel(const TcgDeck& p0Deck,
                            const TcgDeck& p1Deck,
                            const std::string& p0Name,
                            const std::string& p1Name,
                            uint32_t seed,
                            int localSeat,
                            const std::string& matchId = "",
                            const std::string& roomCode = "");
    bool startOnlineFogOfWarDuel(int localSeat,
                                 const std::vector<TcgCardVariantKey>& localInitialHand,
                                 int p0DeckCount,
                                 int p1DeckCount,
                                 int p0HandCount,
                                 int p1HandCount,
                                 const std::string& p0Name,
                                 const std::string& p1Name,
                                 const std::string& matchId = "",
                                 const std::string& roomCode = "");
    void setOnlinePvpEnabled(bool enabled) { onlinePvpEnabled_ = enabled; }
    bool isOnlinePvpEnabled() const { return onlinePvpEnabled_; }
    int localDuelSeat() const { return localSeat_; }
    int onlineLobbyFocusButton() const { return onlineFocusBtn_; }
    const std::string& onlineRoomCodeInput() const { return onlinePinPad_.code; }
    void setOnlineRoomCodeInput(const std::string& code);
    const std::string& onlineCreatedRoomCode() const { return onlineCreatedRoomCode_; }
    bool isOnlineSearching() const { return onlineState_ == OnlineLobbyState::SearchingQueue; }
    bool isOnlineWaitingRoom() const { return onlineState_ == OnlineLobbyState::WaitingRoom; }
    bool isOnlineReadyCheckOpen() const { return onlineState_ == OnlineLobbyState::ReadyCheck; }
    bool isOnlineNumpadOpen() const { return onlinePinPad_.editing; }
    bool isOnlinePinModalOpen() const { return onlinePinModalOpen_; }
    bool isOnlineRankedTab() const { return onlineRankedTab_; }
    void setOnlineRankedTab(bool ranked) { onlineRankedTab_ = ranked; }
    bool isOnlineRoomCodeHidden() const { return onlinePinPad_.hiddenForStream; }
    bool isOnlineMuteTraps() const { return onlineMuteTraps_; }
    int onlineMyBankSec() const { return onlineClockHud_.myBankSec; }
    bool isOnlineOpponentReconnecting() const { return onlineClockHud_.opponentReconnecting; }
    int onlineDuelistsCount() const { return onlineLiveDuelists_; }
    int onlineQueueCount() const { return onlineLiveQueueCount_; }
    bool consumeClipboardRequest(std::string& out) { return onlinePinPad_.consumePendingClipboard(out); }
    TcgAiTier selectedAiTier() const { return selectedAiTier_; }
    bool isPracticeMatch() const { return isPracticeMatch_; }
    int duelGoldAwarded() const { return duelGoldAwarded_; }
    int selectedOpponentIndex() const { return selectedOpponentIdx_; }
    int opponentTierFilterIndex() const { return opponentTierFilter_; }
    bool buyAndOpenOneBooster();
    bool buyWeeklyCard(int slot);
    TcgWeeklyShopState currentWeeklyShop() const;
    void setWeeklyShopClock(int64_t nowEpochSec) { weeklyClockOverrideSec_ = nowEpochSec; }
    void syncServerWeeklyShop(const TcgWeeklyShopState& state) {
        serverWeeklyShop_ = state;
        hasServerWeeklyShop_ = true;
    }
    void clearServerWeeklyShop() { hasServerWeeklyShop_ = false; }
    int boosterFocusButton() const { return boosterFocusBtn_; }
    void fastForwardBoosterAnimations();
    void revealAllBoosterCards();

    TcgEngine& engine() { return engine_; }
    const TcgEngine& engine() const { return engine_; }
    const TcgProfile& profile() const { return profile_; }
    std::function<std::vector<TcgBoosterPull>()> onlineBooster;
    std::function<bool(int slot, const std::string& weekKey)> onlineWeeklyBuy;
    std::function<int(const TcgCardVariantKey&)> onlineSale;
    std::function<uint32_t(TcgAiTier, const TcgDeck&)> beginVerifiedDuel;
    std::function<int(const json::Value&)> finishVerifiedDuel;
    std::function<void()> onFirstHumanDuelAction;
    std::function<std::vector<TcgBoosterPull>(const std::string& lessonId, bool& outAlreadyClaimed)> claimTutorialReward;
    std::function<void(json::Value payload, std::function<void(json::Value)> onReply)> onlinePvpAsyncRequest;
    std::function<void(const std::string&)> copyToClipboard;

    const std::vector<TcgBoosterPull>& lastBoosterPack() const { return lastPack_; }
    const std::vector<bool>& revealedBoosterCards() const { return revealedCards_; }
    bool isDuelPaused() const { return duelPaused_; }
    bool isDuelBrowsingBoard() const { return duelMode_ == DuelInputMode::BrowseBoard; }
    bool isDuelSelectingAttackTarget() const { return duelMode_ == DuelInputMode::SelectAttackTarget; }
    bool isDuelSelectingFriendlySlot() const { return duelMode_ == DuelInputMode::SelectFriendlySlot; }
    const std::string& activeNotice() const { return noticeText_; }

    // M3 inspection helpers
    int lobbyCarouselSlide() const { return lobbyCarouselIdx_; }
    bool isLobbyCarouselFocused() const { return menuCarouselFocused_; }
    int unavailableModalKind() const { return unavailableModalKind_; }
    const std::string& p2pRoomCode() const { return p2pRoomCode_; }
    bool isBoosterAnimating() const {
        return boosterPhase_ == BoosterPhase::PackShake ||
               boosterPhase_ == BoosterPhase::PackOpen ||
               boosterPhase_ == BoosterPhase::PackDeal;
    }
    bool isRevelarTodasVisible() const;
    int albumCatalogFilterIndex() const { return static_cast<int>(albumCatalogFilter_); }
    int albumElementFilterIndex() const { return albumElementFilter_; }
    int deckElementFilterIndex() const { return deckElementFilter_; }
    bool isAlbumDeckPickerMode() const { return albumDeckPickerMode_; }

    // M4 Duel Animation & Auto-Pass helpers
    void fastForwardDuelAnimations();
    bool hasActiveDuelAnimations() const;
    size_t activeDuelAnimationCount() const { return duelAnims_.size(); }
    bool isDuelBannerActive() const { return duelBanner_.active; }
    std::string duelPhaseLabel() const;
    bool isAutoPassPrimed() const;
    bool isMulliganPromptOpen() const { return duelMode_ == DuelInputMode::MulliganChoice; }
    bool hasPendingFloatingText() const { return !duelFloatingTexts_.empty(); }

    // Universal 2-Stage Card Zoom (80% Card -> 100% Uncut Fullscreen Art -> Off)
    bool isCardZoomOpen() const { return zoomMode_ != CardZoomMode::Off; }
    bool isCardZoomFullScreenArt() const { return zoomMode_ == CardZoomMode::FullScreenArt; }
    void closeCardZoom() { zoomMode_ = CardZoomMode::Off; }

    // Native Dual-Screen (RG DS bottom screen, 1280x960 logical @ scaleDiv=2)
    void renderSecondary(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    bool handleSecondaryTouch(int x, int y, bool down);
    bool handleSecondaryTouchEvent(int action, int x, int y);
    bool consumeSecondaryDirty() {
        const bool dirty = secDirtyPending_;
        secDirtyPending_ = false;
        return dirty;
    }
    void releaseCaches();

private:
    enum class OnlineLobbyState : uint8_t {
        Idle = 0,
        SearchingQueue = 1,
        WaitingRoom = 2,
        JoiningRoom = 3,
        ReadyCheck = 4
    };

    struct OnlineDirectPeer {
        std::string xuid;
        std::string gamertag;
        std::string relation; // "loft" or "recent"
    };

    struct OnlineIncomingInvite {
        bool active = false;
        std::string inviteId;
        std::string fromXuid;
        std::string fromGamertag;
        std::string matchId;
        std::string roomCode;
        int remainingSec = 0;
    };

    struct OnlinePendingNetAction {
        int seq = 0;
        TcgNetAction action{};
        int nextExpectedActor = 0;
        int turn = 1;
        int winnerSeat = -1;
    };

    int duelMyPlayerIdx() const { return engine_.isPvpDuel() ? localSeat_ : 0; }
    int duelOppPlayerIdx() const { return 1 - duelMyPlayerIdx(); }
    bool buildSerializedActiveDeck(json::Value& outDeckArray, std::string& outError) const;
    void cycleOnlineActiveDeck(int step);
    void requestOnlineLobbyStatus();
    void startCasualQueueSearch();
    void cancelOnlineLobbyWait(bool notifyServer = true);
    void createOnlinePrivateRoom(const std::string& targetXuid = "");
    void joinOnlinePrivateRoom(const std::string& codeOverride = "");
    void respondOnlineReadyCheck(bool accept);
    void toggleOnlineMuteTraps();
    void requestOnlineRematch();
    void handleOnlineMatchReply(const json::Value& reply);
    void pollOnlineLobbyOrDuel(float dtSeconds);
    void flushOnlinePvpOutbox();
    void sendOnlineSettleIfNeeded();
    void renderOnlineReadyCheckModal(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderOnlineBackgroundQueuePill(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;

    bool launchPreparedDuel(const TcgCatalog& cat,
                            const TcgDeck& playerDeck,
                            int opponentIdx,
                            uint32_t useSeed,
                            bool practiceMatch);
    bool performDuelMove(DuelMove move, int first = -1, int second = -1, int third = -2);
    json::Value duelReplay_;
    bool recordingDuel_ = false;
    bool humanActedInDuel_ = false;
    bool inAutoAdvance_ = false;
    bool isPracticeMatch_ = false;
    int duelGoldAwarded_ = 0;
    enum class CardZoomMode : uint8_t {
        Off = 0,
        Card80 = 1,
        FullScreenArt = 2
    };

    enum class BoosterPhase : uint8_t {
        Idle = 0,
        PackShake = 1,
        PackOpen = 2,
        PackDeal = 3,
        CardReveal = 4
    };

    enum class AlbumCatalogFilter : uint8_t {
        All = 0,
        Missing = 1,
        Owned = 2,
        Sellable = 3
    };

    enum class DuelInputMode : uint8_t {
        BrowseHand = 0,
        BrowseBoard = 1,
        EnergyChoice = 2,
        SelectFriendlySlot = 3,
        SelectEnemySlot = 4,
        SelectAttackTarget = 5,
        SelectGraveyardCard = 6,
        SelectFreeEnergyAttach = 7,
        BrowseEnemyBoard = 8,
        MulliganChoice = 9
    };

    enum class DuelPhase : uint8_t {
        Draw = 0,
        Main = 1,
        Combat = 2,
        End = 3
    };

    enum class DuelAnimKind : uint8_t {
        DrawFlight = 0,
        PlayFlight = 1,
        EnergyOrb = 2,
        SpellRipple = 3,
        TrapBurst = 4,
        AbilityBurst = 5,
        AttackLunge = 6,
        DestroyFlight = 7
    };

    struct DuelAnimItem {
        bool reserveDestination = false;
        bool energyFromHand = false;
        DuelAnimKind kind = DuelAnimKind::DrawFlight;
        int playerIdx = 0;
        int srcSlot = -1;
        int dstPlayerIdx = 0;
        int dstSlot = -1;
        int amount = 0;
        TcgCardKind cardKind = TcgCardKind::Creature;
        TcgElement element = TcgElement::Fire;
        std::string cardId;
        bool foil = false;
        bool fullArt = false;
        float delaySec = 0.0f;
        float elapsedSec = 0.0f;
        float durationSec = 0.44f;
    };

    struct DuelFloatingText {
        int playerIdx = 0;
        int slot = -1; // -1 = PV box, 0..3 = creature slot
        std::string text;
        ui::Color color = 0;
        float delaySec = 0.0f;
        float elapsedSec = 0.0f;
        float durationSec = 1.05f;
    };

    struct DuelImpactRing {
        int playerIdx = 0;
        int slot = -1;
        ui::Color color = 0;
        float delaySec = 0.0f;
        float elapsedSec = 0.0f;
        float durationSec = 0.46f;
    };

    struct DuelBannerAnim {
        std::string turnTitle;
        std::string phaseLabel;
        ui::Color accent = 0;
        float elapsedSec = 0.0f;
        float durationSec = 0.0f;
        bool active = false;
    };

    struct AlbumRowEntry {
        std::string cardId;
        bool foil = false;
        bool fullArt = false;
        int owned = 0;
        int inActiveDeck = 0;
    };

    struct AlbumCatalogEntry {
        std::string cardId;
        bool fullArtSlot = false;
        int bonusIndex = 0;
        int ownedNormal = 0;
        int ownedFoil = 0;
        int ownedFullArt = 0;
        int totalOwned() const { return fullArtSlot ? ownedFullArt : (ownedNormal + ownedFoil); }
    };

    struct PendingGoldOp {
        int delta = 0;
        std::string description;
        bool duelReward = false;
    };

    void showNotice(const std::string& msg, float seconds = 2.8f);
    void queueGoldDelta(int delta, const std::string& desc, bool duelReward = false);
    void markProfileDirty();
    void moveCarousel(int direction);
    void activateCarouselSlide(int slideIdx);
    void triggerMainMenuAction(int actionIdx);
    std::vector<int> buildFilteredOpponentIndices() const;
    void clampOpponentSelection(const std::vector<int>& oppIndices);
    std::vector<AlbumRowEntry> buildDeckOwnedEntries() const;
    std::vector<AlbumRowEntry> buildDeckCollectionEntries() const;
    bool resolveDeckInspectorCard(TcgCardVariantKey& outKey) const;
    void sortDeckEnergiesToEnd(TcgDeck& deck, bool applySortMode = false) const;
    void openDeckRenameFlow();
    std::vector<AlbumCatalogEntry> buildAlbumCatalogEntries() const;
    void clampDeckSelection(const std::vector<AlbumRowEntry>& entries);
    void clampAlbumSelection(const std::vector<AlbumCatalogEntry>& entries);
    void clampDuelSelection();
    void beginPlayingHandCard(int handIdx);
    void resolveCardInspector(const TcgCardDef*& outDef, bool& outFoil, bool& outFullArt,
                              int& outAtk, int& outHp, int& outMaxHp,
                              const TcgFieldCreature*& outBoardCreature) const;
    bool resolveZoomCard(const TcgCardDef*& outDef, bool& outFoil, bool& outFullArt,
                         int& outAtk, int& outHp, int& outMaxHp,
                         std::vector<std::pair<bool, bool>>* outAlbumVariants = nullptr) const;
    bool tryCycleOrOpenZoom();
    void handleZoomInput(const ui::NavInput& nav);
    bool handleZoomPointer(int x, int y, bool clicked, int wheelDelta);
    void checkAndAwardDuelResult();
    void resetDuelVisualState();
    void consumeEngineVisualEvents(bool openingDeal = false);
    void triggerDuelBanner(const std::string& turnTitle, const std::string& phaseLabel,
                           ui::Color accent, float durationSec = 1.25f);
    void advanceHumanPhase(bool showBanner = true);
    void setDuelPhase(DuelPhase phase, bool showBanner);
    bool tryAutoPassIfNoActions();

    // Renderers per screen
    void renderMainMenu(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderSupportOverlays(ui::Canvas& canvas, const ui::Fonts& fonts) const;
    void renderAiTierSelect(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderOpponentSelect(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderOnlineLobby(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderOnlineLobbyDualScreenHeader(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderOnlineLobbySecondary(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderUnavailableModal(ui::Canvas& canvas, const ui::Fonts& fonts) const;
    void renderBoosterShop(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderDeckBuilder(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderAlbum(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderDuelInspector(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderDuelArena(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderTrapPromptOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderMulliganChoiceOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderEnergyChoiceOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderDuelPauseOverlay(ui::Canvas& canvas, const ui::Fonts& fonts) const;
    void renderDuelResultOverlay(ui::Canvas& canvas, const ui::Fonts& fonts) const;
    void renderFreeEnergyPickerOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderTutorialSelect(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderTutorialGuideBanner(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderCardZoomOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    void renderNoticeBanner(ui::Canvas& canvas, const ui::Fonts& fonts) const;

    TcgEngine engine_;
    TcgProfile profile_{};
    std::string playerName_ = "Jogador";
    std::string p2pRoomCode_;
    int gold_ = 0;
    uint32_t rngState_ = 0x54434755u;

    TcgScreen screen_ = TcgScreen::MainMenu;
    bool quickAlbumOnly_ = false;
    bool supportOnly_ = false;
    bool previewAllMode_ = false;
    bool exitRequested_ = false;
    bool profileDirty_ = false;
    std::vector<PendingGoldOp> pendingGoldOps_;

    // Notice toast inside TCG full-screen UI
    std::string noticeText_;
    float noticeTimer_ = 0.0f;

    // Main Menu / Lobby state (Carousel + 7 action cards + unavailable notice modal)
    // 0=Duelo IA, 1=Duelo Local, 2=Duelo Online, 3=Loja Boosters, 4=Deck Builder, 5=Album, 6=Sair
    int menuFocusIdx_ = 0;
    std::array<float, 3> duelExpansion_{1, 0, 0};
    bool menuCarouselFocused_ = false;
    bool supportRequested_ = false;
    bool supportCheckoutEnabled_ = false;
    bool supportLiveCheckout_ = false;
    bool supportPilotCheckout_ = false;
    bool supportAmountOpen_ = false;
    std::string supportCheckoutUrl_;
    std::string supportCheckoutRef_;
    bool supportCheckoutLive_ = true;
    bool supportOpenedInBrowser_ = false;
    bool supportConfirmed_ = false;
    int supportConfirmedDelta_ = 0;
    float supportPollAccumSec_ = 0.0f;
    float supportPollElapsedSec_ = 0.0f;
    int supportAmountMinor_ = 1000;
    int supportStepIndex_ = 0;
    int supportFocusItem_ = 1; // 0..3=presets, 4=minus, 5=plus, 6=step, 7=cancel, 8=confirm
    int supportHoverBtn_ = -1; // -1=none, 0=minus, 1=plus, 2=step, 3=cancel, 4=confirm, 10..13=presets
    std::unordered_map<std::string, double> supportFxRates_;
    std::string supportCountryCode_;
    int lobbyCarouselIdx_ = 0;
    int carouselDirection_ = 1;
    float carouselSlideRemaining_ = 0.0f;
    float lobbyCarouselTimer_ = 0.0f;
    int unavailableModalKind_ = 0; // 0=None, 1=Local, 2=Online
    TcgAiTier selectedAiTier_ = TcgAiTier::Apprentice;
    TcgScreen practiceReturnScreen_ = TcgScreen::MainMenu;
    int aiTierHoverAction_ = -1;   // -1=None, 0..3=TierCard, 4=PracticeBtn, 5=BackBtn
    int selectedOpponentIdx_ = 0;
    int opponentTierFilter_ = 0;   // 0=All, 1..4=Tier+1
    int opponentFocusIdx_ = 0;
    int opponentScrollRow_ = 0;
    int opponentHoverAction_ = -1; // -1=None, 0=Start, 1=Random, 2=Back
    float menuAnimSec_ = 0.0f;

    // Booster Shop state
    struct BoosterParticle {
        float x = 0.0f;
        float y = 0.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float radius = 4.0f;
        float age = 0.0f;
        float maxAge = 1.0f;
        ui::Color color{};
        bool star = false;
    };
    BoosterPhase boosterPhase_ = BoosterPhase::Idle;
    bool boosterReturnToLoft_ = false;
    bool boosterReturnToTutorial_ = false;
    bool boosterSummaryShown_ = false;
    int boosterFocusBtn_ = 0; // 0=Abrir 1 Booster, 1=Voltar, 2..4=Vitrine Semanal (slots 0..2)
    int boosterRevealFocusIdx_ = 0;
    float boosterAnimSec_ = 0.0f;
    float boosterFlipSec_ = -1.0f;
    bool boosterFlipMidDone_ = false;
    bool boosterDragging_ = false;
    int boosterDragStartX_ = 0;
    float boosterDragDx_ = 0.0f;
    float boosterFlingSec_ = -1.0f;
    float boosterFlingStartX_ = 0.0f;
    int boosterFlingDir_ = 0;
    int boosterFlingCardIdx_ = -1;
    bool boosterPendingSummary_ = false;
    std::vector<BoosterParticle> boosterParticles_;
    std::vector<TcgBoosterPull> lastPack_;
    std::vector<bool> revealedCards_;
    void resetBoosterRevealEffects();
    void sortLastPackRarestLast();
    void startBoosterCardFlip();
    void finishBoosterCardFlipNow();
    void startBoosterCardFling(int dir);
    void spawnBoosterRarityParticles(const TcgBoosterPull& pull);
    int64_t weeklyClockOverrideSec_ = 0;
    bool hasServerWeeklyShop_ = false;
    TcgWeeklyShopState serverWeeklyShop_{};

    enum class DeckZone : uint8_t {
        TopBar = 0,
        DeckGrid = 1,
        ElemTabs = 2,
        CollectionGrid = 3,
        Popover = 4,
        DeckActions = 5,
        FilterBar = 6,
        Inspector = 7
    };
    enum class AlbumZone : uint8_t {
        TopBar = 0,
        ElemTabs = 1,
        CardGrid = 2,
        Inspector = 3
    };

    // 3-Column Strategist Desk Deck Builder state (v4)
    bool deckAvailableOnly_ = false;
    int deckElementFilter_ = -1;     // -1=All or multi, 0..4=single Element (synced with deckElementMask_)
    uint8_t deckElementMask_ = 0;    // Bitmask (bits 0..4 = Fire/Frost/Nature/Light/Shadow; 0 = All elements)
    int deckKindFilter_ = -1;        // -1=All or multi, 0..5=TcgCardKind (synced with deckKindMask_)
    uint8_t deckKindMask_ = 0;       // Bitmask (bits 0..4 = Creature/Spell/Equipment/Trap/Field; 0 = All types)
    int deckSortMode_ = 0;       // 0=Custo ↑, 1=ATK ↓, 2=Raridade ↓, 3=A-Z
    int deckFocusIdx_ = 0;
    int deckScrollRow_ = 0;
    int deckColFocusIdx_ = 0;
    int deckColScrollRow_ = 0;
    DeckZone deckZone_ = DeckZone::DeckGrid;
    DeckZone deckPopoverReturnZone_ = DeckZone::DeckGrid;
    int deckTopFocus_ = 0;       // 0=Voltar (header)
    int deckBannerFocus_ = 0;    // 0=Deck Name (Confirm=Rename OSK, L1/R1=Switch Deck), 1=Abrir Album
    int deckActionFocus_ = 0;    // 0=Auto-Completar, 1=Limpar Deck, 2=Ordenar, 3=Concluir
    int deckElemTabFocus_ = 0;   // 0=Todos, 1..5=Elements
    int deckFilterFocus_ = 0;    // 0=Tipo, 1=Ordem, 2=Disponiveis
    int deckInspFocus_ = 0;      // 0=Keyword hyperlink, 1=Adicionar (+1), 2=Remover (-1), 3=Tela Cheia
    bool deckKwHover_ = false;
    bool deckKwPinned_ = false;
    bool deckRenameKeyboardOpen_ = false;
    bool deckRenameModalOpen_ = false;
    std::string deckRenameBuffer_;
    int deckRenameFocus_ = 0;    // 0=Salvar, 1=Cancelar
    bool usingPointerInput_ = false;
    int activeScrollbarDrag_ = 0; // 0=none, 1=deckGrid, 2=deckCollection, 3=albumGrid
    int deckPopoverFocus_ = 0;   // legacy popover index
    TcgCardVariantKey deckPopoverCard_{};

    // Collector Binder + Sepia Encyclopedia Album state (v4)
    AlbumCatalogFilter albumCatalogFilter_ = AlbumCatalogFilter::All;
    int albumElementFilter_ = -1; // -1=All or multi, 0..4=Element (synced with albumElementMask_)
    uint8_t albumElementMask_ = 0; // Bitmask (bits 0..4 = Fire/Frost/Nature/Light/Shadow; 0 = All)
    int albumKindFilter_ = -1;    // -1=All or multi, 0..5=TcgCardKind (synced with albumKindMask_)
    uint8_t albumKindMask_ = 0;   // Bitmask (bits 0..4 = Creature/Spell/Equipment/Trap/Field; 0 = All)
    int albumSortMode_ = 0;       // 0=Set #01 ↑, 1=Raridade ↓, 2=ATK ↓, 3=Copias ↓
    int albumFocusIdx_ = 0;
    int albumScrollRow_ = 0;
    bool albumDeckPickerMode_ = false;
    AlbumZone albumZone_ = AlbumZone::CardGrid;
    int albumTopFocus_ = 0;       // 0=Voltar, 1=Todas, 2=Obtidas, 3=Faltando, 4=Vendaveis, 5=Deck Builder
    int albumElemFocus_ = 0;      // 0=Todos, 1..5=Elements, 6=Tipo, 7=Ordem
    int albumInspFocus_ = 0;      // 0=Keyword hyperlink, 1=Tela Cheia, 2=Vender Extra
    bool albumKwHover_ = false;
    bool albumKwPinned_ = false;
    bool albumCardSelected_ = false;
    bool albumSellPointerHeld_ = false;
    bool albumSellKeyHeld_ = false;
    float albumSellHoldSec_ = 0.0f;
    static constexpr float kAlbumSellHoldDuration = 3.0f;
    bool executeAlbumSellSelectedCard();
    int sellAllExtraCards();
    bool tryInspectCardAtPoint(int x, int y);
    void renderGraveyardPickerOverlay(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSec) const;
    CardZoomMode zoomMode_ = CardZoomMode::Off;
    int zoomVariantIdx_ = 0;
    bool hasExplicitZoomCard_ = false;
    TcgCardVariantKey explicitZoomCard_{};
    int explicitZoomAtk_ = -1;
    int explicitZoomHp_ = -1;
    int explicitZoomMaxHp_ = -1;

    enum class DuelHoverKind : uint8_t {
        None = 0,
        HandCard = 1,
        PlayerCreature = 2,
        EnemyCreature = 3,
        PlayerField = 4,
        EnemyField = 5,
        PlayerTrap = 6,
        PlayerGraveTop = 7,
        EnemyGraveTop = 8
    };

    // Duel Arena state
    DuelInputMode duelMode_ = DuelInputMode::BrowseHand;
    DuelPhase duelPhase_ = DuelPhase::Main;
    int duelHandIdx_ = 0;
    int duelBoardSlot_ = 0;
    bool offloadHandToSecondScreen_ = false;
    bool dualScreen_ = false;
    int duelTargetSlot_ = 0;       // -1 = direct opponent PV when in SelectAttackTarget
    int pendingHandCardIdx_ = -1;
    std::vector<int> pendingGraveyardChoices_;
    int graveyardPickerFocusIdx_ = 0;
    int dragPressHandIdx_ = -1;
    bool draggingHandCard_ = false;
    int dragAttackerSlot_ = -1;
    bool draggingAttacker_ = false;
    int dragStartX_ = 0;
    int dragStartY_ = 0;
    int dragCurX_ = 0;
    int dragCurY_ = 0;
    int dragHoverFriendlySlot_ = -1;
    uint32_t freeEnergyAttachMask_ = 0;
    int freeEnergyAttachMax_ = 2;
    int freeEnergyPickerFocus_ = 0;
    enum class TutorialExpectedAction : uint8_t {
        Any = 0,
        PlayEnergyReserve = 1,
        PlayEnergyAttach = 2,
        SummonCard = 3,
        PlaySpell = 4,
        PlayField = 5,
        EquipCard = 6,
        SetTrap = 7,
        RespondTrapActivate = 8,
        AttackTarget = 9,
        AdvanceToCombat = 10,
        EndTurn = 11
    };

    struct TutorialStep {
        TutorialExpectedAction action = TutorialExpectedAction::Any;
        std::string cardId;
        int slot = -1;
        int targetSlot = -2;
        const char* instruction = "";
        const char* wrongMoveHint = "";
    };

    bool checkTutorialMoveAllowed(DuelMove move, int first, int second, int third);
    bool checkTutorialHandCardAllowed(int handIdx);
    void advanceTutorialAfterMove(DuelMove move, int first, int second, int third);
    bool stepTutorialAiAction();
    void syncTutorialCompletedFromProfile();
    void markTutorialLessonCompletedLocal(int lessonIdx);
    int tutorialExpectedHandIndex() const;
    bool isTutorialExpectedAttacker(int slot) const;
    bool isTutorialExpectedAttackTarget(int targetSlot) const;
    bool isTutorialExpectedFriendlyTarget(int slot) const;
    bool isTutorialExpectedPhaseAction() const;

    int tutorialLesson_ = -1;      // -1 = normal duel, 0..5 = scripted guided tutorial lesson
    int tutorialFocusIdx_ = 0;     // 0..5 = lesson card, 6 = back
    int tutorialHoverIdx_ = -1;
    std::array<bool, 6> tutorialCompleted_{false, false, false, false, false, false};
    std::vector<TutorialStep> tutorialSteps_;
    int tutorialStepIdx_ = 0;
    int tutorialAiStepIdx_ = 0;
    bool tutorialBoosterGrantedThisDuel_ = false;
    bool tutorialBoosterAlreadyClaimed_ = false;
    bool tutorialClaimFailed_ = false;
    std::vector<TcgBoosterPull> pendingTutorialBoosterPulls_;
    bool verifiedMulliganEnabled_ = false;
    bool autoPassEnabled_ = true;
    bool touchHoldActive_ = false;
    bool touchHoldTriggered_ = false;
    float touchHoldSec_ = 0.0f;
    int touchHoldStartX_ = 0;
    int touchHoldStartY_ = 0;
    bool secTouchDown_ = false;
    bool secTouchHoldTriggered_ = false;
    float secTouchHoldSec_ = 0.0f;
    int secTouchStartX_ = 0;
    int secTouchStartY_ = 0;
    bool secDirtyPending_ = false;
    bool tryInspectSecondaryCardAtPoint(int x, int y);
    int energyChoiceIdx_ = 0;      // 0=Ligar em Criatura, 1=Reserva Livre
    int mulliganChoiceIdx_ = 0;    // 0=Trocar mão, 1=Manter mão
    int trapChoiceBtn_ = 0;        // 0=Ativar Armadilha, 1=Guardar (Não Ativar)
    int trapSelectedEligibleIdx_ = 0;
    DuelHoverKind duelHoverKind_ = DuelHoverKind::None;
    int duelHoverSlot_ = -1;
    bool showDuelHistory_ = false;
    bool duelPaused_ = false;
    int duelPauseIdx_ = 0;         // 0=Continuar, 1=Render-se, 2=Sair ao Menu TCG
    int duelResultIdx_ = 0;        // 0=Revanche, 1=Menu TCG
    bool duelResultRecorded_ = false;
    float aiThinkTimer_ = 0.55f;

    // Event-driven Duel Animation state
    std::vector<DuelAnimItem> duelAnims_;
    media::CardAudioEvents pendingAudio_{};
    std::vector<DuelFloatingText> duelFloatingTexts_;
    std::vector<DuelImpactRing> duelImpactRings_;
    DuelBannerAnim duelBanner_{};
    std::array<std::array<float, 4>, 2> slotShakeSec_{};
    std::array<float, 2> pvShakeSec_{};
    float duelDrawPhaseTimer_ = 0.0f;
    float duelAutoPassSec_ = 0.0f;

    // Online Casual / Room Lobby & PvP Duel state (powered by shared xc::loft::online kit)
    bool onlinePvpEnabled_ = false;
    uint64_t onlineSessionGen_ = 1;
    OnlineLobbyState onlineState_ = OnlineLobbyState::Idle;
    int onlineFocusBtn_ = 0;       // Stage: 0=Queue, 1=PrivateRoomBtn, 4=Back; Modal: 1=Host, 2=PIN, 3=Join, 4=Close
    int onlineHoverBtn_ = -1;
    bool onlineRankedTab_ = false;
    bool onlinePinModalOpen_ = false;
    online::RoomPinPad onlinePinPad_{};
    online::ReadyCheckOverlay onlineReadyOverlay_{};
    online::TurnClockHudState onlineClockHud_{};
    std::string onlineCreatedRoomCode_;
    std::string onlineStatusMsg_;
    float onlineWaitElapsedSec_ = 0.0f;
    float onlinePollTimer_ = 0.0f;
    float onlineLobbyStatusTimer_ = 0.0f;
    bool onlinePollInFlight_ = false;
    bool onlineActInFlight_ = false;
    bool onlineFogOfWar_ = false;
    int onlineLiveDuelists_ = 0;
    int onlineLiveQueueCount_ = 0;
    std::vector<OnlineDirectPeer> onlineDirectPeers_;
    OnlineIncomingInvite onlineIncomingInvite_{};
    int localSeat_ = 0;
    std::string onlineMatchId_;
    int onlineAppliedSeq_ = 0;
    bool onlineMuteTraps_ = false;
    bool onlineMyRematch_ = false;
    bool onlineOppRematch_ = false;
    float onlinePostMatchPollSec_ = 0.0f;
    std::vector<OnlinePendingNetAction> onlinePendingOutbox_;
    bool onlineSettleSent_ = false;
    bool onlineSettleDone_ = false;
    bool onlineSettleFailed_ = false;
    std::string onlineRewardCapReason_;
    int onlineSettleRetries_ = 0;
    float onlineSettleRetryTimer_ = 0.0f;
};

} // namespace xc::loft::tcg
