// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "loft/minigames/cards/poker_table.h"
#include "loft/minigames/cards/poker_ui.h"
#include "util/poll_policy.h"
#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace xc::loft {
class LoftScreen;
struct PlacedItem;
namespace cards {
// One authoritative Casual table per furniture UID (P2P) OR one API-authoritative
// Stakes ("Com apostas") table per furniture UID. All Poker client state, wallet
// bubble, conversion modal, mode/buy-in chooser, and stakes sync stay self-contained here.
class PokerObjects {
public:
    enum class OverlayKind { None = 0, WalletConvert, ModeSelect, BuyIn, Rebuy };

    struct ChipHistoryEntry {
        std::string kind;
        std::string detail;
        int chipDelta = 0;
        int goldDelta = 0;
    };

    PokerUi& ui() { return focused() ? tableUi : consoleUi; }
    const PokerUi& ui() const { return focused() ? tableUi : consoleUi; }

    void resetRoom();
    void enter(LoftScreen&);
    void updateView(LoftScreen&, float);
    void settle(LoftScreen&);
    void open(LoftScreen&, const PlacedItem&);
    void watch(LoftScreen&, const std::string&);
    void leave(LoftScreen&);
    void tick(LoftScreen&, float);
    void disconnect(int);
    bool active(const std::string&) const;
    bool isStakesActive(const std::string&) const;
    bool isStakesFocused() const { return !focusedStakesId_.empty(); }
    std::string stakesTableId(const std::string& key) const;
    std::set<std::string> activeStakesTableUids(const LoftScreen&) const;
    std::string prompt(const LoftScreen&, bool& informational) const;
    std::string reservation(const std::string&, int, int) const;
    json::Value message(int) const;
    void receive(LoftScreen&, const json::Value&, int, int64_t);
    bool focused() const { return !focus.empty(); }
    const char* activity() const { return playing ? "poker" : ""; }

    // Etapa 4–6: Persistent Poker chip wallet, private seated bubble, conversion & stakes overlays
    void syncOnlineSnapshot(const json::Value& snapshot);
    int walletChips() const { return walletChips_; }
    bool stakesEnabled() const { return stakesEnabled_; }
    bool accountingHalted() const { return accountingHalted_; }
    const std::vector<ChipHistoryEntry>& chipHistory() const { return history_; }

    bool seatedAtPokerTable(const LoftScreen&) const;
    std::string privateChipBubbleText(const LoftScreen&) const;
    void setChipBubbleRect(ui::Rect r) const { chipBubbleRect_ = r; }
    bool hitChipBubble(int x, int y) const;
    void renderSecondaryChipBanner(const LoftScreen&, ui::Canvas&, const ui::Fonts&) const;
    bool hitSecondaryChipBanner(const LoftScreen&, int x, int y, int cw, int ch) const;

    bool hasOverlay() const { return overlay_ != OverlayKind::None; }
    OverlayKind overlayKind() const { return overlay_; }
    void openWalletModal(LoftScreen&, OverlayKind returnTo = OverlayKind::None);
    void closeOverlay();
    void handleOverlayInput(LoftScreen&, const ui::NavInput&);
    bool handleOverlayPointer(LoftScreen&, int x, int y, bool clicked, int cw, int ch);
    void renderOverlay(const LoftScreen&, ui::Canvas&, const ui::Fonts&) const;

    // Direct API actions (also usable by unit tests)
    bool convertGoldToChips(LoftScreen&, int goldAmount);
    bool redeemChipsToGold(LoftScreen&, int chipsAmount);
    void forceCloseAllStakes(LoftScreen&, const char* reason);
    void notifyRoomExit(LoftScreen&);

private:
    // A paused mini-console match must survive opening a placed table.
    PokerUi consoleUi, tableUi;
    std::string pokerMatch_;
    bool pokerEngaged_ = false, pokerSettled_ = false;
    float pokerMatchElapsedSec_ = 0;

    struct Occupancy {
        std::array<bool, 4> eliminated{};
        std::array<int, 4> owner{};
        std::array<std::string, 4> names{};
    };
    struct StakesMeta {
        std::string tableId;
        bool ownedLocally = false;
    };
    struct StakesPollState {
        std::atomic<bool> done{false};
        std::string key;
        std::string tableId;
        json::Value reply;
    };

    std::map<std::string, PokerTable> tables;
    std::map<std::string, Occupancy> remote;
    std::map<std::string, StakesMeta> stakesTables_;
    std::set<std::string> closedStakesIds_;
    std::shared_ptr<StakesPollState> pendingStakesPoll_;
    std::shared_ptr<StakesPollState> hostStaleProbe_;
    float hostStaleProbeTimer_ = 0.0f;
    float hostStaleProbeInterval_ = 3.5f;
    int hostStaleErrorStreak_ = 0;
    std::array<int64_t, 10> ack{};
    int64_t sent = 0, received = 0, revision = -1;
    std::string focus;
    std::string focusedStakesId_;
    bool playing = false;
    json::Value pending;

    // Wallet & overlay state
    int walletChips_ = 0;
    bool stakesEnabled_ = true;
    bool accountingHalted_ = false;
    std::vector<ChipHistoryEntry> history_;
    mutable ui::Rect chipBubbleRect_{};

    OverlayKind overlay_ = OverlayKind::None;
    OverlayKind walletReturnOverlay_ = OverlayKind::None;
    bool convertToGold_ = false; // false = Gold->Chips, true = Chips->Gold
    int convertGoldUnits_ = 1;
    int overlayFocus_ = 0;
    std::string setupKey_;
    int setupSeat_ = 0;
    bool setupJoiningExisting_ = false;
    int buyInChips_ = 1000;
    float stakesPollTimer_ = 0.0f;
    float stakesPollInterval_ = 0.85f;
    int stakesPollErrorStreak_ = 0;
    float discoverTimer_ = 0.0f;
    bool stakesRequestBusy_ = false;
    uint64_t lastStakesActMs_ = 0;

    void request(const std::string&, const char*, int, int = 0);
    bool join(LoftScreen&, const std::string&, int, int);
    void display(LoftScreen&, const std::string&, int64_t, const json::Value&);
    std::string roomKeyFor(const LoftScreen&) const;
    void applyStakesReply(LoftScreen&, std::string key, const json::Value& reply);
    void syncWalletFields(LoftScreen&, const json::Value& reply);
    void startCasualAt(LoftScreen&, const std::string& key, int seat);
    bool submitCreateOrJoinStakes(LoftScreen&);
    bool submitRebuyStakes(LoftScreen&);
    void pollFocusedStakes(LoftScreen&);
    void drainPendingStakesPoll(LoftScreen&);
    void rememberClosedStakesId(const std::string& tableId);
    void forceCloseSingleStakes(LoftScreen&, const std::string& tableId, const char* reason);
    static std::string formatNumberDots(int value);
};
}
}
