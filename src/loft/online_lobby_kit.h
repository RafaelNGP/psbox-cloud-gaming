// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "ui/app_ui.h"
#include "ui/canvas.h"
#include "ui/font.h"

namespace xc::loft::online {

enum class PinPadAction : uint8_t {
    None = 0,
    Consumed = 1,
    Confirmed = 2,
    Closed = 3
};

enum class ReadyCheckAction : uint8_t {
    None = 0,
    Consumed = 1,
    Accepted = 2,
    Declined = 3
};

enum class AstrolabeStageMode : uint8_t {
    Idle = 0,
    Searching = 1,
    Ranked = 2
};

enum class OnlineArtId : uint8_t {
    BgAstrolabeCloth = 0,
    DuelistBanner,
    PanelSideDock,
    PanelModalReady,
    PanelModalPin,
    PlaqueHeroIdle,
    PlaqueHeroCancel,
    PlaqueHeroLocked,
    PlaqueTabIdle,
    PlaqueTabSec,
    PlaqueTabLocked,
    PlaqueDockSec,
    PlaqueModalIdle,
    PlaqueModalCancel,
    PlaqueBackSec,
    InsigniaCasual168,
    InsigniaCasual96,
    InsigniaRanked168,
    IconRoomKey48,
    IconRoomKey32,
    IconLoftLantern24,
    IconGoldCoin22,
    IconGoldCoin18,
    IconSeasonLock20,
    Count
};

// Lazy 1:1 exact-pixel asset loader for the shared Loft/TCG Online Ghibli-Astrolabe UI Kit.
const ui::Image* loadOnlineUiArt(OnlineArtId id);
// Drops cached scaled plaque images when entering xCloud streaming to reclaim RAM on low-memory devices.
void releaseOnlineUiArtCaches();

// Renders the 60fps celestial astrolabe ring, degree ticks, sweeping comet arcs, and floating starlight motes.
void renderAstrolabeStage(ui::Canvas& canvas,
                          float nowSec,
                          int cx,
                          int cy,
                          AstrolabeStageMode mode);

// Draws an ornate sculpted brass & enamel plaque button (with focus glow, optional shimmer, and leading icon).
void drawOnlinePlaqueButton(ui::Canvas& canvas,
                            const ui::Fonts& fonts,
                            const ui::Rect& rect,
                            OnlineArtId plaqueArt,
                            const std::string& label,
                            bool focused,
                            ui::Color fallbackAccent,
                            bool disabled = false,
                            int fontSize = 18,
                            float nowSec = 0.0f,
                            bool shimmer = false,
                            const ui::Image* leadingIcon = nullptr);

// Standardized capsule-free PSBox Gold header counter shared across all Loft & TCG headers.
// Right-aligned to rightX and vertically centered within barH. Returns left X edge drawn.
int measurePsBoxGoldCounter(const ui::Fonts& fonts, int goldAmount, bool compact = false);
int drawPsBoxGoldCounter(ui::Canvas& canvas,
                         const ui::Fonts& fonts,
                         int rightX,
                         int barH,
                         int goldAmount,
                         bool compact = false);

struct PrivateRoomModalLabels {
    const char* eyebrow = "DUELO ENTRE AMIGOS";
    const char* title = "SALA PRIVADA & CÓDIGO PIN";
    const char* closeBtn = "FECHAR";
    const char* hostTitle = "1. HOSPEDAR SALA";
    const char* hostDesc = "Gere um PIN de 4 dígitos para seu amigo. Use Modo Streamer para ocultar na tela.";
    const char* hostPinHeader = "PIN DA SUA SALA";
    const char* hostCreateBtn = "Criar Sala (PIN)";
    const char* hostCancelBtn = "Cancelar Sala";
    const char* streamerBtn = "Streamer";
    const char* copyBtn = "Copiar PIN";
    const char* joinTitle = "2. ENTRAR COM PIN";
    const char* joinDesc = "Digite os 4 números no teclado ao lado:";
    const char* joinBtn = "ENTRAR";
};

// Reusable 4-digit numeric PIN (+ 6-char Loft room code compatibility) & 3x4 controller Mini-Numpad.
// Shared across TCG (Casual & Ranked) and future online Loft minigames (UNO, Poker, Kart, etc.).
struct RoomPinPad {
    std::string code = "0000";
    int cursor = 0;
    int numpadFocus = 0; // 0..11 keys on 3x4 grid: 1..9, Backspace(9), 0(10), OK(11)
    bool editing = false;
    bool hiddenForStream = false;
    std::string pendingClipboard;

    void setCode(std::string_view raw);
    void openNumpad(int initialSlot = 0);
    bool toggleStreamHidden() {
        hiddenForStream = !hiddenForStream;
        return hiddenForStream;
    }
    void requestCopy(const std::string& pin, const std::function<void(const std::string&)>& cb = {});
    bool consumePendingClipboard(std::string& out);

    static ui::Rect codeSlotRect(int baseX, int baseY, int slot, int totalSlots = 4);
    static ui::Rect numpadKeyRect(const ui::Rect& panel, int keyIdx);

    // Ornate Private Room & PIN Modal geometry (860x500 centered on 1920x1080)
    static ui::Rect modalRect(int screenW = 1920, int screenH = 1080);
    static ui::Rect modalCloseRect(int screenW = 1920, int screenH = 1080);
    static ui::Rect modalHostBtnRect(int screenW = 1920, int screenH = 1080);
    static ui::Rect modalStreamerBtnRect(int screenW = 1920, int screenH = 1080);
    static ui::Rect modalCopyBtnRect(int screenW = 1920, int screenH = 1080);
    static ui::Rect modalJoinBtnRect(int screenW = 1920, int screenH = 1080);
    static ui::Rect modalPinSlotRect(int slot, int totalSlots = 4, int screenW = 1920, int screenH = 1080);
    static ui::Rect modalNumpadPanelRect(int screenW = 1920, int screenH = 1080);
    static ui::Rect modalNumpadKeyRect(int keyIdx, int screenW = 1920, int screenH = 1080);

    PinPadAction handleNumpadInput(const ui::NavInput& nav);
    PinPadAction handleNumpadPointer(int x, int y, const ui::Rect& panel);
    PinPadAction handleModalNumpadClick(int x, int y, int screenW = 1920, int screenH = 1080);

    void renderPinSlots(ui::Canvas& canvas,
                        const ui::Fonts& fonts,
                        int baseX,
                        int baseY,
                        bool slotsFocused) const;

    void renderNumpadPopover(ui::Canvas& canvas,
                             const ui::Fonts& fonts,
                             const ui::Rect& panel,
                             const char* title) const;

    void renderWaitingPinBanner(ui::Canvas& canvas,
                                const ui::Fonts& fonts,
                                const ui::Rect& banner,
                                const std::string& activePin,
                                const char* titleText,
                                const char* hintVisible,
                                const char* hintHidden) const;

    // Renders the dedicated ornate Private Room & 4-Digit PIN Modal (progressive disclosure).
    void renderPrivateRoomModal(ui::Canvas& canvas,
                                const ui::Fonts& fonts,
                                float nowSec,
                                const PrivateRoomModalLabels& labels,
                                bool waitingRoom,
                                const std::string& activeRoomPin,
                                int modalFocusBtn, // 1=Host, 2=PIN Slots, 3=Join, 4=Close
                                int modalHoverBtn = -1,
                                int screenW = 1920,
                                int screenH = 1080) const;

private:
    PinPadAction pressKey(int keyIdx);
};

struct ReadyCheckLabels {
    const char* eyebrow = "FILA CASUAL · OPONENTE ENCONTRADO";
    const char* title = "DUELO PRONTO!";
    std::string challengerLine;
    const char* oppReadyBadge = "✓ Oponente Pronto";
    const char* oppWaitBadge = "• Oponente";
    const char* youReadyBadge = "✓ Você Pronto";
    const char* youWaitPrefix = "• Você (";
    const char* promptSubtitle = "Confirme presença para iniciar a partida";
    const char* waitingSubtitle = "Confirmado! Aguardando resposta do oponente...";
    const char* acceptBtn = "ACEITAR";
    const char* readyBtn = "PRONTO!";
    const char* declineBtn = "RECUSAR";
};

// Reusable 10s Ready Check modal & floating Background Queue indicator across any Loft screen.
struct ReadyCheckOverlay {
    bool active = false;
    std::string matchId;
    std::string opponentName;
    float remainingSec = 10.0f;
    float totalSec = 10.0f;
    bool myReady = false;
    bool oppReady = false;
    int focusBtn = 0; // 0=Accept, 1=Decline

    void reset() {
        active = false;
        matchId.clear();
        opponentName.clear();
        remainingSec = totalSec;
        myReady = false;
        oppReady = false;
        focusBtn = 0;
    }

    static ui::Rect modalRect(int screenW = 1920, int screenH = 1080);
    static ui::Rect buttonRect(int idx, int screenW = 1920, int screenH = 1080);

    ReadyCheckAction handleInput(const ui::NavInput& nav);
    ReadyCheckAction handlePointer(int x, int y, bool clicked, int screenW = 1920, int screenH = 1080);

    void renderModal(ui::Canvas& canvas,
                     const ui::Fonts& fonts,
                     float nowSec,
                     const ReadyCheckLabels& labels,
                     int screenW = 1920,
                     int screenH = 1080) const;
};

void renderBackgroundQueuePill(ui::Canvas& canvas,
                               const ui::Fonts& fonts,
                               float nowSec,
                               const std::string& label,
                               int screenW = 1920,
                               int topY = 20,
                               bool rightAligned = false);

// Reusable 4-layer Hybrid Turn + Chess Clock Reserve + 20s Reconnect HUD for turn-based Loft games.
struct TurnClockHudState {
    float turnRemainingSec = 45.0f;
    int myBankSec = 150;
    int oppBankSec = 150;
    int myTimeouts = 0;
    bool usingBank = false;
    bool inReactionWindow = false;
    bool opponentReconnecting = false;
    int opponentDisconnectRemSec = 20;

    void reset(float initialTurnSec = 45.0f, int initialBankSec = 150) {
        turnRemainingSec = initialTurnSec;
        myBankSec = initialBankSec;
        oppBankSec = initialBankSec;
        myTimeouts = 0;
        usingBank = false;
        inReactionWindow = false;
        opponentReconnecting = false;
        opponentDisconnectRemSec = 20;
    }

    // Draws the compact turn/bank/reaction timer pill and returns the pill width in pixels.
    int renderClockPill(ui::Canvas& canvas,
                        const ui::Fonts& fonts,
                        int x,
                        int y,
                        int h,
                        const char* reactionPrefix = "TRAP ",
                        const char* bankPrefix = "BANCO ") const;

    void renderReconnectBanner(ui::Canvas& canvas,
                               const ui::Fonts& fonts,
                               int centerX,
                               int y,
                               const char* prefix = "Reconectando oponente (") const;
};

} // namespace xc::loft::online
