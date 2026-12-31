// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "app/shell.h"
#include "loft/loft_types.h"
#include "loft/minigames/kart/kart_engine.h"
#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"

namespace xc::loft::kart {

enum class KartScreen : uint8_t {
    MainMenu = 0,      // Campeonato (+ 50cc/100cc/150cc), Versus Local, Online, Garagem, Sair
    Racing = 1,        // Active Mode-7 race (+ Pause modal)
    RaceStandings = 2, // Between-race GP Points Tally (animated count-up! NO podium!)
    Podium = 3,        // Championship Finale Visual Podium Ceremony ONLY (after Race 4/4!)
    RoomLobby = 4,     // Loft P2P Versus Local Lobby (up to 8 human racers + unlimited spectators!)
    OnlineLobby = 5    // Online Matchmaking Queue + Private 4-Digit PIN Room (shared online kit!)
};

struct KartRoomLobbyInfo {
    bool inLoftRoom = false;
    bool isHost = true;
    bool raceActive = false;
    int localRole = 0;        // 0..9
    int localSeat = 0;        // -2 none, -1 spectator, 0..7 racer
    int racerCount = 1;       // 0..8
    int spectatorCount = 0;   // 0..9 (unlimited within Loft capacity!)
    TrackId trackId = TrackId::CircuitoPsbox;
    KartDifficulty difficulty = KartDifficulty::Cc100;
    std::array<std::string, kMaxRacers> racerNames{};
    std::array<bool, kMaxRacers> racerOccupied{};
};

struct KartSavedCup {
    uint32_t seed = 0;
    KartDifficulty difficulty = KartDifficulty::Cc100;
    int completedRaceIndex = -1; // 0, 1, or 2 (next race is completedRaceIndex + 2 of 4)
    int playerCupPoints = 0;
    int playerCupRank = 1;
    float introSeconds = 3.6f;
    std::string replay;          // "v8:..." exact RLE input stream through end of completedRaceIndex
    std::string matchId;         // Online server kartMatch id (empty if offline)
    int64_t startedAtSec = 0;    // Wall-clock epoch seconds when match started
    float elapsedSec = 0.0f;     // Accumulated elapsed seconds
    bool engaged = false;        // Whether server engage was already sent
    bool online = false;         // Started with online verified rewards
    bool expired = false;        // True if 2h online server window expired (resumes offline-only)
};

class KartUi {
public:
    KartUi() = default;

    // Default Loft entry: opens PSBox Kart Title / Main Menu with a live CPU race
    void openMainMenu(const AvatarConfig& playerAvatar,
                      const std::string& playerName,
                      uint32_t seed = 0x4B415254u,
                      const KartStyle& playerKartStyle = KartStyle{});

    // Direct race launch (used by tests / selftest / Campeonato track start)
    void startNewRace(const AvatarConfig& playerAvatar,
                      const std::string& playerName,
                      uint32_t seed = 0x4B415254u,
                      const KartStyle& playerKartStyle = KartStyle{},
                      TrackId trackId = TrackId::CircuitoPsbox,
                      int numRacers = kDefaultRacers,
                      KartDifficulty difficulty = KartDifficulty::Cc100,
                      float introSeconds = 3.6f);

    void startChampionship(float introSeconds = 3.6f);
    void openRoomLobby();
    void openOnlineLobby();
    void showLocalVersusEmptyModal();
    bool isLocalVersusEmptyModalOpen() const { return localVersusEmptyModalOpen_; }
    void setRoomLobbyInfo(const KartRoomLobbyInfo& info);
    const KartRoomLobbyInfo& roomLobbyInfo() const { return roomLobby_; }
    void applyProjectedRoomRace(const json::Value& snap, int viewerSeat);
    void enterRoomRace(int viewerSeat, const KartRaceConfig& cfg);
    void setViewerSeat(int seat);
    int viewerSeat() const { return viewerSeat_; }
    bool isSpectating() const { return viewerSeat_ == -1 && (screen_ == KartScreen::Racing || screen_ == KartScreen::RaceStandings); }
    int spectateTarget() const { return spectateTarget_; }
    const KartInput& pendingLocalInput() const { return pendingInput_; }
    void setOnlineKartEnabled(bool on) { onlineKartEnabled_ = on; }
    bool isOnlineKartEnabled() const { return onlineKartEnabled_; }
    bool isOnlineSearching() const { return onlineSearching_; }
    bool isOnlineFilling() const { return onlineFilling_; }
    int onlineLoftCount() const { return onlineLoftCount_; }
    int onlineQueueCount() const { return onlineQueueCount_; }
    void setOnlineLiveCountsForTest(int loftOnline, int kartQueue) {
        onlineLoftCount_ = loftOnline;
        onlineQueueCount_ = kartQueue;
    }
    float onlineFillRemainingSec() const { return onlineFillRemSec_; }
    int onlineRewardGold() const { return onlineRewardGold_; }
    const std::string& onlineRewardCapReason() const { return onlineRewardCapReason_; }
    bool isOnlinePinModalOpen() const { return onlinePinModalOpen_; }
    void setOnlineSearchingForTest(bool searching) { onlineSearching_ = searching; }
    void setOnlinePinModalForTest(bool open, const std::string& pin = "4829", int racers = 2, int specs = 1) {
        onlinePinModalOpen_ = open;
        onlinePinCode_ = pin;
        onlineRacersCount_ = racers;
        onlineSpectatorsCount_ = specs;
    }
    void setOnlineRacersForTest(std::vector<std::pair<std::string, std::string>> racers, const std::string& hostXuid) {
        onlineRacers_ = std::move(racers);
        onlineHostXuid_ = hostXuid;
        onlineRacersCount_ = static_cast<int>(onlineRacers_.size());
    }
    void setOnlineFillStateForTest(bool filling, float remSec, int racers, bool isHost) {
        onlineFilling_ = filling;
        onlineFillRemSec_ = remSec;
        onlineRacersCount_ = racers;
        onlineIsHost_ = isHost;
    }
    void setOnlineSettleStateForTest(bool active, int rewardGold, const std::string& capReason) {
        onlineRaceActive_ = active;
        onlineSettleDone_ = true;
        onlineRewardGold_ = rewardGold;
        onlineRewardCapReason_ = capReason;
    }
    std::function<void(json::Value payload, std::function<void(json::Value)> onReply)> onlineKartAsyncRequest;
    std::function<void()> onEnterRoomLobby;
    std::function<void(const std::string& matchId, bool isHost, int mySeat,
                       const std::vector<std::pair<std::string, std::string>>& racers,
                       const KartRaceConfig& cfg)> onOnlineP2pStart;
    std::function<void(const KartInput&)> onOnlineP2pInput;
    std::function<void()> onOnlineP2pStop;
    std::function<void(int goldDelta)> onOnlineGoldAwarded;
    std::function<void()> onRoomStartRace;
    std::function<void()> onRoomTogglePlaySpectate;
    std::function<void(TrackId)> onRoomSelectTrack;
    std::function<void(KartDifficulty)> onRoomSelectDifficulty;
    std::function<void()> onRoomLeave;
    std::function<void(const KartInput&)> onRoomLocalInput;
    void setSavedCup(std::optional<KartSavedCup> saved);
    bool hasSavedCup() const { return savedCup_.has_value(); }
    const std::optional<KartSavedCup>& savedCup() const { return savedCup_; }
    bool resumeSavedCup();
    std::function<uint32_t(KartDifficulty)> beginVerifiedCup;
    std::function<bool()> canStartCup;
    std::function<void()> onFirstCupInput;
    std::function<void(KartSavedCup&)> onSaveCupProgress;
    std::function<void()> onClearCupProgress;
    std::function<bool(KartSavedCup&)> onResumeCup;
    void setOnlineRewards(bool enabled) { onlineRewards_ = enabled; }
    void setVerifiedReward(int reward) { verifiedReward_ = reward; rewardPending_ = false; }
    void setRewardPending(bool pending) { rewardPending_ = pending; }
    std::string serializedReplay() const;
    size_t replayRunCount() const { return replayRuns_.size(); }
    void setDifficulty(KartDifficulty d) { selectedDifficulty_ = d; }
    KartDifficulty difficulty() const { return selectedDifficulty_; }
    bool retroShaderEnabled() const { return playerKartStyle_.retroShader; }
    void setRetroShaderEnabled(bool on);
    void openChampionshipPodium();

    void setPlayerKartStyle(const KartStyle& style);
    const KartStyle& playerKartStyle() const { return playerKartStyle_; }
    bool consumeStyleChanged(KartStyle& outStyle);

    void openGarage();
    bool isGarageOpen() const { return garageOpen_; }
    KartScreen screen() const { return screen_; }

    void update(float dtSeconds);
    void handleInput(const ui::NavInput& nav);
    bool handleTouch(const app::shell::TouchEvent& ev);
    bool handlePointer(int x, int y, bool clicked, int wheelDelta = 0);
    void render(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const;
    void renderSecondary(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const;
    bool handleSecondaryTouch(int x, int y, bool down);
    void setCompact43(bool on) { compact43_ = on; }
    void setDualScreen(bool on);
    void releaseCaches();

    bool hasActiveRace() const { return started_; }
    bool isPaused() const { return paused_; }
    bool consumeExitRequest();
    bool consumePendingWinGold(int& outGold);

    KartEngine& engine() { return engine_; }
    const KartEngine& engine() const { return engine_; }

private:
    struct ReplayRun {
        int micros;
        int steering;
        unsigned flags;
        unsigned repeats;
    };
    void recordReplay(int micros, int steering = 0, unsigned flags = 0);
    static bool parseReplayRuns(const std::string& data, std::vector<ReplayRun>& outRuns);
    void notifyCupInputIfNeeded(const KartInput& input);
    bool advanceCupRace();
    int menuItemCount() const { return savedCup_.has_value() ? 6 : 5; }
    void activateMainMenuRow(int rowIdx);
    bool recordingCup_ = false;
    bool cupEngaged_ = false;
    bool replayOverflow_ = false;
    bool onlineRewards_ = false;
    bool resumedCupOffline_ = false;
    float cupIntroSeconds_ = 3.6f;
    int verifiedReward_ = 0;
    bool rewardPending_ = false;
    std::vector<ReplayRun> replayRuns_;
    std::optional<KartSavedCup> savedCup_;

    void startMenuRace();
    void resetBackdropRaceIfFinished();
    void stopOnlineRaceSession(bool notifyLeave);
    void sendOnlineSettleIfNeeded();
    void applyOnlineLiveCounts(const json::Value& reply);
    void pollOnlineLobbyStatus();
    void updateSkidMarks(float dt);
    void rebuildMenuGaragePreview();
    void rebuildAllKartCaches();
    void rebuildKartCacheForRacer(int racerIndex);
    void applyDraftStyleChange();
    void triggerRematch();
    void renderMode7Background(ui::Canvas& canvas, ui::Rect box,
                               float camX, float camY, float camTheta,
                               float camHeight, float focalLen,
                               float nowSeconds) const;
    void renderRaceWorld(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds,
                         float camX, float camY, float camTheta, float camH, float focal) const;
    void renderMenuRace(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const;
    void renderMainMenu(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const;
    void renderRaceStandingsScene(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const;
    void renderPodiumScene(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const;
    void renderRoomLobby(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const;
    void renderOnlineLobby(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const;
    void renderLocalVersusEmptyModal(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box, float nowSeconds) const;
    void renderGarageModal(ui::Canvas& canvas, const ui::Fonts& fonts, ui::Rect box) const;

    KartEngine engine_;
    AvatarConfig playerAvatar_{};
    KartStyle playerKartStyle_{};
    std::string playerName_ = "Player";
    uint32_t baseSeed_ = 0x4B415254u;
    uint32_t rematchCounter_ = 0;

    KartScreen screen_ = KartScreen::MainMenu;
    bool started_ = false;
    bool paused_ = false;
    bool garageOpen_ = false;
    bool localVersusEmptyModalOpen_ = false;
    bool styleChanged_ = false;
    bool exitRequested_ = false;

    int menuFocusIdx_ = 0;       // 0=Campeonato, 1=Co-op, 2=Online Play, 3=Garagem, 4=Sair
    KartDifficulty selectedDifficulty_ = KartDifficulty::Cc100;
    KartRoomLobbyInfo roomLobby_{};
    int roomLobbyFocus_ = 0;
    int viewerSeat_ = 0;      // -1 spectator, 0..7 racer
    int spectateTarget_ = 0;
    bool onlineKartEnabled_ = false;
    bool onlineSearching_ = false;
    bool onlineFilling_ = false;
    bool onlinePinModalOpen_ = false;
    bool onlineWaitingRoom_ = false;
    bool onlineIsHost_ = false;
    bool onlineRaceActive_ = false;
    bool onlineSettleSent_ = false;
    bool onlineSettleDone_ = false;
    int onlineRewardGold_ = 0;
    std::string onlineRewardCapReason_;
    std::string onlineHostXuid_;
    std::vector<std::pair<std::string, std::string>> onlineRacers_;
    float onlineFillRemSec_ = 0.0f;
    int onlineFocusBtn_ = 0;
    std::string onlinePinCode_ = "0000";
    std::string onlineMatchId_;
    std::string onlineStatusMsg_;
    int onlineRacersCount_ = 0;
    int onlineSpectatorsCount_ = 0;
    int onlineLoftCount_ = -1;
    int onlineQueueCount_ = -1;
    float onlinePollTimer_ = 0.0f;
    float onlinePollNextInterval_ = 1.0f;
    int onlinePollErrorStreak_ = 0;
    bool onlinePollBusy_ = false;
    bool onlineReadyActive_ = false;
    bool onlineMyReady_ = false;
    float onlineReadyRemSec_ = 10.0f;
    uint64_t onlineSessionGen_ = 1;
    std::string menuNotice_;
    float menuNoticeTimer_ = 0.0f;
    uint32_t menuRaceSerial_ = 0;

    int pauseFocusBtn_ = 0;      // 0=Continuar, 1=Personalizar Kart, 2=Reiniciar, 3=Menu Inicial, 4=Sair ao Loft
    int standingsFocusBtn_ = 0;  // 0=Proxima Corrida/Cerimonia Podio, 1=Garagem, 2=Menu Inicial
    float standingsAnimSec_ = 0.0f;
    int podiumFocusBtn_ = 0;     // 0=Novo Campeonato, 1=Garagem, 2=Menu Inicial
    int garageFocusRow_ = 0;     // 0=Canais, 1=Cor 1, 2=Cor 2, 3=Uniforme, 4=Aplicar
    int garagePreviewDir_ = 3;
    float garagePreviewTimer_ = 0.0f;
    bool garageAutoRotate_ = true;

    float camHeading_ = 0.0f;    // Smooth spring-arm camera heading lagging behind turns/drifts
    bool camHeadingInit_ = false;
    float postFinishLockSec_ = 0.0f;
    float podiumTransSec_ = 0.0f; // 0..0.75s smooth transition curtain into visual podium!
    float podiumAnimSec_ = 0.0f;
    float goBannerTimer_ = 0.0f;
    float rouletteTimer_ = 0.0f;
    float physicsAccumSec_ = 0.0f;
    KartInput pendingInput_{};
    enum TouchControl { Left, Right, Brake, Item, Drift, Gas, Pause, TouchControlCount };
    static ui::Rect touchControlRect(TouchControl control, const ui::Rect& box);
    bool touchControlsActive() const;
    void resetTouchControls();
    std::array<std::optional<uint64_t>, TouchControlCount> touchFingers_{};
    bool touchItemPressed_ = false;
    bool touchDriftPressed_ = false;

    // 12 pre-composited 80x80 PixelLab Kart + Seated Driver sprites per racer (up to 8 racers):
    // 0..7 = N, NE, E, SE, S, SW, W, NW
    // 8 = N_L1 (-9 deg mild steer), 9 = N_R1 (+9 deg), 10 = NNW (-22 deg turn), 11 = NNE (+22 deg turn)
    std::array<std::array<ui::Image, 12>, kMaxRacers> cachedKartDirs_{};
    std::array<ui::Image, 12> menuGarageDirs_{};
    std::array<ui::Image, 12> cachedKartShadows_{};
    std::array<ui::Image, kMaxRacers> cachedStandingAvatars_{}; // Full standing chibi for visual Podium!
    std::array<ui::Image, kMaxRacers> cachedKartEmptySE_{};     // Empty parked kart for Podium stage!

    struct SkidMark {
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        float ageSec = 0.0f;
    };
    std::vector<SkidMark> skidMarks_;
    std::array<bool, kMaxRacers> prevSkidValid_{};
    std::array<std::array<float, 4>, kMaxRacers> prevSkidPts_{};
    float skidEmitAccum_ = 0.0f;

    mutable std::vector<uint32_t> mode7Fb_;
    bool compact43_ = false;
    bool dualScreen_ = false;
    int lastCompletedLaps_ = 0;
    float lapStartSec_ = 0.0f;
    float bestLapSec_ = 0.0f;
};

} // namespace xc::loft::kart
