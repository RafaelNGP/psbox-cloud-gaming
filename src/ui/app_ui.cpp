// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include "ui/app_ui_internal.h"
#include "app/loft_presence.h"
#include "ui/components/gyro_wheel_dialog.h"
#include "loft/loft_map.h"
#include "loft/loft_screen.h"
#include "util/fs.h"

namespace xc::ui {

std::string loginCountryName(const std::string& country) {
    static const std::pair<const char*, Str> kNames[] = {
        {"br", Str::CountryBR}, {"jp", Str::CountryJP}, {"kr", Str::CountryKR}, {"pl", Str::CountryPL}, {"us", Str::CountryUS}};
    for (const auto& [code, name] : kNames)
        if (country == code) return tr(name);
    return {};
}

std::vector<SettingsRowPos> visibleSettingsRows(const UiCaps& caps, bool xboxConnected) {
    auto rows = filterRows(kSettingsOrder, kSettingsGroupStart, [&](int row) {
#if defined(__ANDROID__)
        if (row == 20) return false; // Hardware video decoder
        if (row == 5) return false;  // Confirm button (Cross/Circle swap)
        if (row == 4) return false;  // Trigger rumble
        if (row == 21) return false; // Audio haptics
#endif
        if (!xboxConnected && (row == 24 || row == 25)) {
            return false;
        }
        switch (row) {
        case 4: return caps.triggerRumble || caps.adaptiveTriggers;  // trigger vibration and its tester
        case 21: return caps.triggerRumble || caps.adaptiveTriggers; // audio-to-haptics
        case 6: return caps.lightBar;
        case 9: return caps.highRefresh;
        case 13: return caps.desktopWindow;
        case 15: return caps.gyro;
        case 24: return caps.trophies;
        case 25: return caps.trophies;
        case 30: return caps.frameInterpolation;
        case kSwitchRendererSetting:
#if defined(__SWITCH__)
            return true;
#else
            return false;
#endif
        default: return true;
        }
    });
    return rows;
}

int settingsRowPosition(const UiCaps& caps, int row, bool xboxConnected) {
    auto rows = visibleSettingsRows(caps, xboxConnected);
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i].row == row) return static_cast<int>(i);
    return -1;
}

std::vector<SettingsRowPos> visibleGameSettingsRows(const UiCaps& caps, bool custom, bool mouseSupported) {
    return filterRows(kGameRowOrder, kGameGroupStart, [&](int row) {
#if defined(__ANDROID__)
        if (row == 15) return false; // Video decoder in game settings
        if (row == 7) return false;  // Confirm button in game settings
        if (row == 6) return false;  // Trigger rumble in game settings
        if (row == 16) return false; // Audio haptics in game settings
#endif
        switch (row) {
        case 1: return caps.upscalers;
        case 2: return caps.sharpen;
        case 3: return caps.deband;
        case 6: return caps.triggerRumble || caps.adaptiveTriggers;
        case 16: return caps.triggerRumble || caps.adaptiveTriggers; // audio-to-haptics
        case 8: return caps.highRefresh;
        case 10: return custom;
        case 12: return caps.gyro;
        case 13: return caps.touchpad && mouseSupported;
        case 18: return caps.trophies;
        default: return true;
        }
    });
}

std::string prettyRegion(const std::string& name) {
    // Longer words first where one starts another (SOUTHEAST before SOUTH).
    static const char* kWords[] = {"SOUTHEAST", "NORTHEAST", "SWITZERLAND", "CENTRAL", "AUSTRALIA", "GERMANY",
                                   "EUROPE",    "BRAZIL",    "CANADA",      "FRANCE",  "MEXICO",    "SWEDEN",
                                   "NORWAY",    "POLAND",    "ITALY",       "SPAIN",   "CHILE",     "JAPAN",
                                   "KOREA",     "INDIA",     "QATAR",       "ISRAEL",  "AFRICA",    "NORTH",
                                   "SOUTH",     "EAST",      "WEST",        "ASIA",    "UAE",       "UK",
                                   "US"};
    std::string out;
    size_t i = 0;
    while (i < name.size()) {
        bool matched = false;
        for (const char* w : kWords) {
            size_t n = std::char_traits<char>::length(w);
            if (name.compare(i, n, w) == 0) {
                bool acronym = n <= 3;  // UK, US, UAE
                std::string word = acronym ? std::string(w) : std::string(1, w[0]);
                if (!acronym)
                    for (size_t k = 1; k < n; ++k) word += static_cast<char>(w[k] - 'A' + 'a');
                out += (out.empty() ? "" : " ") + word;
                i += n;
                matched = true;
                break;
            }
        }
        if (!matched) {
            if (std::isdigit(static_cast<unsigned char>(name[i])) && !out.empty() && !std::isdigit(static_cast<unsigned char>(out.back())))
                out += ' ';
            out += name[i++];
        }
    }
    return out;
}

std::string formatPlaytime(uint64_t seconds) {
    if (seconds < 60) return "< 1 min";
    uint64_t minutes = (seconds + 30) / 60;
    if (minutes < 60) return std::to_string(minutes) + " min";
    uint64_t hours = minutes / 60;
    uint64_t remMinutes = minutes % 60;
    if (remMinutes == 0) return std::to_string(hours) + " h";
    return std::to_string(hours) + " h " + std::to_string(remMinutes) + " min";
}

bool AppUi::Anim::step(float dt) {
    float d = target - value;
    if (std::fabs(d) < 0.5f) {
        value = target;
        return false;
    }
    value += d * std::min(1.0f, dt * 14.0f);
    return true;
}

AppUi::AppUi(const Fonts& fonts, ImageCache& images) : fonts_(fonts), images_(images) {}
AppUi::~AppUi() { onboardingBg_.release(); }

void AppUi::releaseOnboardingResourcesLocked() {
    if (onboardingBg_.isLoaded()) {
        onboardingBg_.release();
    }
}

size_t AppUi::onboardingMemoryBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return onboardingBg_.estimatedBytes();
}

// --- Model ---------------------------------------------------------------------

void AppUi::showSplash(const std::string& status) {
    std::lock_guard<std::mutex> lock(mutex_);
    leaveLoftIfOpenLocked();
    releaseOnboardingResourcesLocked();
    screen_ = Screen::Splash;
    status_ = status;
    activeLastTickMs_ = 0;
    dirty_ = true;
}

void AppUi::showSignIn(const std::string& code, const std::string& url) {
    showSignInProvider(provider::ProviderKind::XboxCloud, code, url);
}

void AppUi::showSignInProvider(provider::ProviderKind provider, const std::string& code, const std::string& url) {
    std::lock_guard<std::mutex> lock(mutex_);
    leaveLoftIfOpenLocked();
    releaseOnboardingResourcesLocked();
    screen_ = Screen::SignIn;
    signInProvider_ = provider;
    pendingSignInSplash_ = false;
    code_ = code;
    codeUrl_ = url;
    oskMode_ = OskMode::None;
    oskBuffer_.clear();
    activeLastTickMs_ = 0;
    dirty_ = true;
}

void AppUi::showOnboarding() {
    std::lock_guard<std::mutex> lock(mutex_);
    leaveLoftIfOpenLocked();
    screen_ = Screen::Onboarding;
    pendingSignInSplash_ = false;
    onboardingFocus_ = 0;
    onboardingAnimT_ = 0.0f;
    onboardingAnimLastMs_ = 0;
    oskMode_ = OskMode::None;
    oskBuffer_.clear();
    activeLastTickMs_ = 0;
    dirty_ = true;
}

void AppUi::showAccountCenter() {
    std::lock_guard<std::mutex> lock(mutex_);
    leaveLoftIfOpenLocked();
    releaseOnboardingResourcesLocked();
    accountCenterReturnScreen_ = Screen::Home;
    signInCheckFromAccountCenter_ = false;
    screen_ = Screen::AccountCenter;
    pendingSignInSplash_ = false;
    accountCenterFocus_ = 0;
    accountCenterScrollY_ = 0.0f;
    oskMode_ = OskMode::None;
    oskBuffer_.clear();
    dirty_ = true;
}

void AppUi::setAccountStatus(const AccountUiStatus& status) {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool prevUiXbox = xboxConnectedForUiLocked();
    const bool changedProviders = accountStatus_.gfnConnected != status.gfnConnected ||
                                  accountStatus_.xboxConnected != status.xboxConnected;
    accountStatusInitialized_ = true;
    const bool prevLinkActive = accountStatus_.gfnStoreLink.active;
    accountStatus_ = status;
    if (!gfnStoresUnlinkConfirmStore_.empty() &&
        !isGfnStoreLinkedStatus(accountStatus_, gfnStoresUnlinkConfirmStore_)) {
        gfnStoresUnlinkConfirmStore_.clear();
    }
    if (prevLinkActive != accountStatus_.gfnStoreLink.active) {
        gfnStoresChallengeFocus_ = 0;
    }
    const bool xboxChanged = (prevUiXbox != xboxConnectedForUiLocked());
    // Keep a verified GFN session across catalog refreshes, but drop the
    // previous wallet immediately on sign-out or a change of account.
    const bool gfnOwner = loftXuid_.rfind("gfn-", 0) == 0;
    const bool sameOwner = gfnOwner
        ? !status.xboxConnected && status.gfnConnected && !status.gfnNeedsReauth &&
              loftXuid_ == xc::app::loftGfnAccountId(status.gfnUserId)
        : status.xboxConnected;
    if (!sameOwner && (onlineLoft_ || !loftXuid_.empty())) {
        if (loft_ && loft_->isOpened()) closeLoftLocked();
        onlineLoft_ = false;
        loftXuid_.clear();
        loftSnapshot_ = {};
        loftWriter_ = {};
        resetLoftUsageLocked();
    }
    if (!status.xboxConnected) {
        gamertag_.clear();
        gamerpicUrl_.clear();
        gamerscore_.clear();
        subscription_.clear();
    } else {
        if (gamertag_.empty() && !status.xboxGamertag.empty()) gamertag_ = status.xboxGamertag;
        if (subscription_.empty() && !status.xboxSubscription.empty()) subscription_ = status.xboxSubscription;
    }
    if (changedProviders && screen_ == Screen::AccountCenter) {
        accountCenterFocus_ = 0;
        accountCenterScrollY_ = 0.0f;
        accountCenterRects_.clear();
        if (!gamertag_.empty()) oskMode_ = OskMode::None;
    }
    if (xboxChanged) {
        const auto rows = visibleSettingsRows(caps_, xboxConnectedForUiLocked());
        auto shown = [&](int row) {
            return std::any_of(rows.begin(), rows.end(), [&](const SettingsRowPos& r) { return r.row == row; });
        };
        if (!shown(settingsRow_)) settingsRow_ = rows.empty() ? 0 : rows.front().row;
    }
    const MasterTab prevMaster = masterTab_;
    if (!masterTabUserPicked_) {
        if (!status.xboxConnected && status.gfnConnected) {
            masterTab_ = MasterTab::GeForceNow;
            if (tab_ == Tab::Consoles) tab_ = Tab::GamePass;
        } else if (status.xboxConnected && !status.gfnConnected) {
            masterTab_ = MasterTab::Xbox;
        }
    }
    if (changedProviders || prevMaster != masterTab_) {
        rebuild(false, prevMaster != masterTab_);
    }
    if (loft_ && loft_->isOpened() &&
        (!gamertag_.empty() || !status.psboxDisplayName.empty() || !status.gfnDisplayName.empty())) {
        const std::string tag = effectiveLoftDisplayNameLocked();
        if (!tag.empty()) loft_->map().wallet().gamertag = tag;
    }
    dirty_ = true;
}

void AppUi::closeGfnStoresModalLocked(UiEvent& ev) {
    gfnStoresModalOpen_ = false;
    gfnStoresUnlinkConfirmStore_.clear();
    gfnStoresChallengeFocus_ = 0;
    if (accountStatus_.gfnStoreLink.active) {
        ev.action = Action::CancelGfnStoreLink;
    }
    dirty_ = true;
}

void AppUi::setGfnSettings(const std::string& region, const std::string& preferredStore,
                           const std::string& provider) {
    std::lock_guard<std::mutex> lock(mutex_);
    gfnRegion_ = region;
    gfnPreferredStore_ = preferredStore;
    // Persisted store keys are lowercase, while the account selector uses
    // the uppercase variant names supplied by GeForce NOW.
    for (char& c : gfnPreferredStore_) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (gfnPreferredStore_ == "ALL") gfnPreferredStore_.clear();
    gfnProvider_ = provider;
    for (char& c : gfnProvider_) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (gfnProvider_ == "AUTO") gfnProvider_.clear();
    else if (gfnProvider_ == "ABY") gfnProvider_ = "ABYA";
    dirty_ = true;
}

std::vector<std::string> AppUi::gfnRegions() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return gfnZones_;
}

void AppUi::setGfnRegions(const std::vector<std::string>& regions) {
    std::lock_guard<std::mutex> lock(mutex_);
    gfnZones_.assign(1, "");
    gfnZones_.insert(gfnZones_.end(), regions.begin(), regions.end());
    if (std::find(gfnZones_.begin(), gfnZones_.end(), gfnRegion_) == gfnZones_.end())
        gfnRegion_.clear();
    dirty_ = true;
}

void AppUi::setPendingAuthProvider(provider::ProviderKind provider) {
    std::lock_guard<std::mutex> lock(mutex_);
    signInProvider_ = provider;
    pendingSignInSplash_ = true;
    dirty_ = true;
}

provider::ProviderKind AppUi::pendingAuthProvider() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return signInProvider_;
}

bool AppUi::canCancelSignInSplash() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return screen_ == Screen::Splash && pendingSignInSplash_;
}

void AppUi::setOnlineLoftEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!enabled) {
        if (onlineLoft_ || !loftXuid_.empty() || !loftSnapshot_.isNull() || loftWriter_) {
            if (loft_ && loft_->isOpened()) closeLoftLocked();
            onlineLoft_ = false;
            loftXuid_.clear();
            loftSnapshot_ = {};
            loftWriter_ = {};
            resetLoftUsageLocked();
            dirty_ = true;
        }
        return;
    }
    if (!onlineLoft_) {
        onlineLoft_ = true;
        dirty_ = true;
    }
}

std::string AppUi::effectiveLoftDisplayNameLocked() const {
    if (!gamertag_.empty()) return gamertag_;
    if (!accountStatus_.psboxDisplayName.empty()) return accountStatus_.psboxDisplayName;
    if (accountStatus_.gfnConnected && !accountStatus_.gfnDisplayName.empty()) return accountStatus_.gfnDisplayName;
    return "Player";
}

std::string AppUi::effectiveLoftDisplayName() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return effectiveLoftDisplayNameLocked();
}

void AppUi::setPsboxDisplayName(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    accountStatus_.psboxDisplayName = name;
    if (loft_ && loft_->isOpened()) {
        loft_->map().wallet().gamertag = effectiveLoftDisplayNameLocked();
    }
    dirty_ = true;
}

std::string AppUi::providerStatusPillLocked() const {
    const bool xb = accountStatus_.xboxConnected || !gamertag_.empty();
    const bool gfn = accountStatus_.gfnConnected;
    if (xb && gfn) return "Xbox + GeForce NOW";
    if (xb) return "Xbox";
    if (gfn) {
        if (!accountStatus_.gfnTier.empty()) return "GeForce NOW (" + accountStatus_.gfnTier + ")";
        return "GeForce NOW";
    }
    return tr(Str::AccountDisconnected);
}

std::vector<int> AppUi::accountCenterLeftRowsLocked() const {
    // Xbox Cloud Gaming column:
    //   0: Connect Account (when disconnected)
    //  10: Server Region (cycleable, reuses setting row 2)
    //  11: Login Country (cycleable, reuses setting row 8)
    //  12: Store Country (cycleable, reuses setting row 27)
    //  13: Check Sign-In (when connected)
    //   1: Disconnect Xbox (when connected)
    std::vector<int> rows;
    if (!accountStatus_.xboxConnected) rows.push_back(0);
    rows.push_back(10);
    rows.push_back(11);
    rows.push_back(12);
    if (accountStatus_.xboxConnected) {
        rows.push_back(13);
        rows.push_back(1);
    }
    return rows;
}

std::vector<int> AppUi::accountCenterRightRowsLocked() const {
    // GeForce NOW column:
    //   2: Connect / Reconnect Account
    //   5: Login Provider (cycleable after confirm: Auto / NVIDIA / ABYA / partners)
    //   3: Server Region (cycleable after confirm)
    //   4: GFN Stores (opens multi-store toggle + account link modal)
    //   6: Disconnect GeForce NOW (when connected)
    std::vector<int> rows;
    rows.push_back(2);
    rows.push_back(5);
    rows.push_back(3);
    rows.push_back(4);
    if (accountStatus_.gfnConnected) {
        rows.push_back(6);
    }
    return rows;
}

std::vector<int> AppUi::visibleAccountCenterRowsLocked() const {
    std::vector<int> rows = accountCenterLeftRowsLocked();
    const auto right = accountCenterRightRowsLocked();
    rows.insert(rows.end(), right.begin(), right.end());
    return rows;
}

std::string AppUi::gamertag() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return gamertag_;
}

std::vector<std::string> AppUi::consoleNames() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    for (const auto& c : consoles_)
        if (!c.name.empty()) out.push_back(c.name);
    return out;
}

void AppUi::showReport(const std::string& url, const std::string& heading, const std::string& detail) {
    std::lock_guard<std::mutex> lock(mutex_);
    reportOpen_ = true;
    reportUrl_ = url;
    reportHeading_ = heading;
    reportDetail_ = detail;
    dirty_ = true;
}

bool AppUi::reportOpen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return reportOpen_;
}

void AppUi::setProfile(const std::string& gamertag, const std::string& gamerpicUrl, const std::string& gamerscore,
                       const std::string& xuid) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (loftXuid_ != xuid) {
        if (loft_ && loft_->isOpened()) closeLoftLocked();
        loftXuid_ = xuid;
        loftSnapshot_ = {};
        loftWriter_ = {};
        resetLoftUsageLocked();
    }
    gamertag_ = gamertag;
    gamerpicUrl_ = gamerpicUrl;
    gamerscore_ = gamerscore;
    accountStatus_.xboxGamertag = gamertag;
    accountStatus_.xboxXuid = xuid;
    accountStatus_.xboxConnected = !gamertag.empty() || !xuid.empty();
    if (loft_ && loft_->isOpened()) {
        const std::string tag = effectiveLoftDisplayNameLocked();
        if (!tag.empty()) loft_->map().wallet().gamertag = tag;
    }
    dirty_ = true;
}

void AppUi::setSubscription(const std::string& plan) {
    std::lock_guard<std::mutex> lock(mutex_);
    subscription_ = plan;
    if (searching_) runSearch(true);
    dirty_ = true;
}

std::string AppUi::subscription() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return subscription_;
}

void AppUi::setFreeTierSession(int seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (freeTierSessionSeconds_ == seconds) return;
    freeTierSessionSeconds_ = seconds;
    dirty_ = true;
}

void AppUi::setMembership(bool member) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!subscription_.empty() && subscription_ != "GamePass") return;  // the plan is known
    subscription_ = member ? "GamePass" : "";
    dirty_ = true;
}

bool AppUi::isFreeAccountLocked() const {
    return subscription_.empty() || (subscription_ != "GamePass" && xcloud::planTier(subscription_) == 0);
}

bool AppUi::isFreeAccount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return isFreeAccountLocked();
}

bool AppUi::isGfnUnownedLocked(const GameTile& t) const {
    if (t.provider != provider::ProviderKind::GeForceNow) return false;
    if (!t.purchasable) return false;
    if (t.freeToPlay) return false;
    if (!t.productId.empty() && gfnOwned_.count(t.productId) > 0) return false;
    return true;
}

bool AppUi::isEffectivePlayableLocked(const GameTile& t) const {
    if (!t.playable) return false;
    if (t.provider == provider::ProviderKind::GeForceNow) return true;
    if (!isFreeAccountLocked() || t.titleId == "CALLOFDUTYHQ" ||
        t.titleId == "CALLOFDUTYBLACKOPS6" || t.titleId == "CALLOFDUTYMODERNWARFAREIII") return true;
    return isFreeGameLocked(t) || isAcquired(t);
}

bool AppUi::isEffectivePlayable(const GameTile& t) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return isEffectivePlayableLocked(t);
}

void AppUi::setRows(std::vector<GameRow> rows) {
    std::lock_guard<std::mutex> lock(mutex_);
    allRows_ = std::move(rows);
    rebuild(true);
}

AppUi::CursorSnapshot AppUi::captureCursorSnapshotLocked() const {
    // Caller holds mutex_. Capture lightweight cursor/scroll state before freeing derived vectors.
    CursorSnapshot snap;
    if (const GameTile* was = libraryTile(gridFocus_)) {
        snap.focusedLibProductId = was->productId;
    }
    if (!owned_.empty() || !purchasable_.empty() || !hiddenTiles_.empty()) {
        int oldStarts[3] = {0, static_cast<int>(owned_.size()),
                            static_cast<int>(owned_.size() + purchasable_.size())};
        snap.oldSection = gridFocus_ >= oldStarts[2] ? 2 : gridFocus_ >= oldStarts[1] ? 1 : 0;
        snap.oldOffset = std::max(0, gridFocus_ - oldStarts[snap.oldSection]);
    }
    snap.hadRows = !rows_.empty();
    const std::string freeWeekTitle = tr(Str::GfnShelfFreeThisWeek);
    snap.oldFocusRow = focusRow_;
    for (size_t r = 0; r < rows_.size(); ++r) {
        if (rows_[r].title == freeWeekTitle) snap.hadFreeThisWeek = true;
        const auto& tiles = rows_[r].tiles;
        int col = r < focusCol_.size() ? focusCol_[r] : 0;
        std::string pid = (col >= 0 && col < static_cast<int>(tiles.size()))
                              ? tiles[static_cast<size_t>(col)].productId
                              : "";
        Anim scroll = r < rowScroll_.size() ? rowScroll_[r] : Anim{};
        snap.keptRows[rows_[r].title] = {std::move(pid), scroll};
    }
    if (focusRow_ >= 0 && focusRow_ < static_cast<int>(rows_.size())) {
        snap.oldRowTitle = rows_[static_cast<size_t>(focusRow_)].title;
        snap.oldCol = (focusRow_ < static_cast<int>(focusCol_.size()) &&
                       focusCol_[static_cast<size_t>(focusRow_)] >= 0)
                          ? focusCol_[static_cast<size_t>(focusRow_)]
                          : 0;
    }
    if (searching_ && resultFocus_ >= 0 && resultFocus_ < static_cast<int>(results_.size())) {
        snap.searchProductId = results_[static_cast<size_t>(resultFocus_)].productId;
        snap.searchTitleId = results_[static_cast<size_t>(resultFocus_)].titleId;
    }
    return snap;
}

void AppUi::setRowsLocked(std::vector<GameRow> rows, const CursorSnapshot* snap) {
    // Caller holds mutex_. Remember, per row title, which game had the focus
    // and the scroll.
    libLayoutValid_ = false;
    std::map<std::string, KeptRow> localKept;
    std::string localFocusedRowTitle;
    bool first = false;
    if (snap) {
        first = !snap->hadRows;
    } else {
        first = rows_.empty();
        for (size_t r = 0; r < rows_.size(); ++r) {
            const auto& tiles = rows_[r].tiles;
            int col = r < focusCol_.size() ? focusCol_[r] : 0;
            std::string pid = (col >= 0 && col < static_cast<int>(tiles.size()))
                                  ? tiles[static_cast<size_t>(col)].productId
                                  : "";
            Anim scroll = r < rowScroll_.size() ? rowScroll_[r] : Anim{};
            localKept[rows_[r].title] = {std::move(pid), scroll};
            if (static_cast<int>(r) == focusRow_) localFocusedRowTitle = rows_[r].title;
        }
    }
    const auto& kept = snap ? snap->keptRows : localKept;
    const std::string& focusedRowTitle = snap ? snap->oldRowTitle : localFocusedRowTitle;

    rows_ = std::move(rows);
    rows_.erase(std::remove_if(rows_.begin(), rows_.end(), [](const GameRow& r) { return r.tiles.empty(); }),
                rows_.end());
    focusCol_.assign(rows_.size(), 0);
    rowScroll_.assign(rows_.size(), Anim{});
    focusRow_ = 0;
    for (size_t r = 0; r < rows_.size(); ++r) {
        auto it = kept.find(rows_[r].title);
        if (it == kept.end()) continue;
        rowScroll_[r] = it->second.scroll;
        if (!it->second.productId.empty()) {
            for (size_t c = 0; c < rows_[r].tiles.size(); ++c)
                if (rows_[r].tiles[c].productId == it->second.productId) focusCol_[r] = static_cast<int>(c);
        }
        if (rows_[r].title == focusedRowTitle) focusRow_ = static_cast<int>(r);
    }
    retarget();
    if (first) {
        for (auto& a : rowScroll_) a.value = a.target;
        rowY_.value = rowY_.target;
    }
    refreshDetail();
    dirty_ = true;
}

void AppUi::setOwned(std::vector<GameTile> owned, std::vector<GameTile> purchasable, bool known) {
    std::lock_guard<std::mutex> lock(mutex_);
    allOwned_ = std::move(owned);
    allPurchasable_ = std::move(purchasable);
    ownedKnown_ = known;
    rebuildOwnedIndexLocked();
    rebuild(true);
}

std::vector<GameTile> AppUi::catalogForTrophySync() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<GameTile> games;
    std::unordered_set<std::string> seen;
    auto append = [&](const std::vector<GameTile>& tiles) {
        for (const auto& tile : tiles) {
            if (tile.provider != provider::ProviderKind::XboxCloud) continue;
            const auto& key = !tile.productId.empty() ? tile.productId
                              : !tile.xboxTitleId.empty() ? tile.xboxTitleId : tile.name;
            if (!key.empty() && seen.insert(key).second) games.push_back(tile);
        }
    };
    append(allOwned_);
    append(gamePassPool_);
    append(libraryPool_);
    for (const auto& row : allRows_) append(row.tiles);
    return games;
}

void AppUi::setCatalogState(std::vector<GameRow> rows, std::vector<GameTile> owned, std::vector<GameTile> purchasable,
                            bool ownedKnown, bool member, std::vector<GameTile> gpPool, std::vector<GameTile> libPool,
                            bool loadingActive, size_t loadingDone, size_t loadingTotal) {
    // Avoid keeping a duplicate 6,500+ tile copy of the GFN search pool in both
    // gamePassPool_ and libraryPool_ (done outside mutex_ to avoid stalling the UI thread).
    const bool gpHasGfn = std::any_of(gpPool.begin(), gpPool.end(), [](const GameTile& t) {
        return t.provider == provider::ProviderKind::GeForceNow;
    });
    if (gpHasGfn) {
        std::erase_if(libPool, [](const GameTile& t) {
            return t.provider == provider::ProviderKind::GeForceNow;
        });
        libPool.shrink_to_fit();
    }

    // Hold previous vectors outside mutex_ so freeing thousands of GameTile strings
    // never blocks AppUi callers (e.g. main-loop watchdog during Settings, #942).
    std::vector<GameRow> oldAllRows, oldRows;
    std::vector<GameTile> oldAllOwned, oldAllPurch, oldGpPool, oldLibPool;
    std::vector<GameTile> oldOwned, oldPurch, oldHidden, oldResults;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        CursorSnapshot snap = captureCursorSnapshotLocked();
        oldOwned.swap(owned_);
        oldPurch.swap(purchasable_);
        oldHidden.swap(hiddenTiles_);
        oldRows.swap(rows_);
        oldResults.swap(results_);
        oldAllRows.swap(allRows_);
        oldAllOwned.swap(allOwned_);
        oldAllPurch.swap(allPurchasable_);
        oldGpPool.swap(gamePassPool_);
        oldLibPool.swap(libraryPool_);
        allRows_ = std::move(rows);
        allOwned_ = std::move(owned);
        allPurchasable_ = std::move(purchasable);
        ownedKnown_ = ownedKnown;
        rebuildOwnedIndexLocked();
        if (subscription_.empty() || subscription_ == "GamePass") {
            subscription_ = member ? "GamePass" : "";
        }
        gfnSearchSharedInGamePassPool_ = gpHasGfn;
        gfnDetailHydratedId_.clear();
        gamePassPool_ = std::move(gpPool);
        libraryPool_ = std::move(libPool);
        loading_ = loadingActive;
        loadingDone_ = loadingDone;
        loadingTotal_ = loadingTotal;
        rebuildLocked(true, std::move(snap));
    }
}

bool AppUi::storeUnavailableLocked(const GameTile& t) const {
    return pricesNone_.count(t.productId) && !t.playable && !isAcquired(t);
}

void AppUi::rebuild(bool keepPosition, bool resetRowFocus) {
    // Caller holds mutex_.
    CursorSnapshot snap = captureCursorSnapshotLocked();
    if (resetRowFocus) {
        snap.hadRows = false;
        snap.keptRows.clear();
        snap.oldRowTitle.clear();
        snap.oldFocusRow = 0;
        snap.oldCol = 0;
        snap.hadFreeThisWeek = false;
    }
    rebuildLocked(keepPosition, std::move(snap));
}

bool AppUi::matchesMasterTabLocked(const GameTile& t) const {
    if (!accountStatusInitialized_) return true;
    if (masterTab_ == MasterTab::GeForceNow) return t.provider == provider::ProviderKind::GeForceNow;
    return t.provider == provider::ProviderKind::XboxCloud;
}

bool AppUi::isActiveMasterDisconnectedLocked() const {
    if (!accountStatusInitialized_) return false;
    if (masterTab_ == MasterTab::GeForceNow) return !accountStatus_.gfnConnected;
    return !accountStatus_.xboxConnected;
}

bool AppUi::isActiveMasterConnectingLocked() const {
    if (!accountStatusInitialized_) return false;
    return masterTab_ == MasterTab::GeForceNow && !accountStatus_.gfnConnected && accountStatus_.gfnConnecting;
}

void AppUi::cycleDetailStoreVariantLocked(int delta) {
    const int n = static_cast<int>(detail_.storeVariants.size());
    if (n <= 1) return;
    int idx = 0;
    for (int i = 0; i < n; ++i) {
        const auto& v = detail_.storeVariants[static_cast<size_t>(i)];
        if (v.appId == detail_.titleId || (!v.store.empty() && v.store == detail_.storePlatform)) {
            idx = i;
            break;
        }
    }
    idx = (idx + delta + n) % n;
    const auto& chosen = detail_.storeVariants[static_cast<size_t>(idx)];
    detail_.titleId = chosen.appId;
    detail_.storePlatform = chosen.store;
    detail_.freeToPlay = chosen.freeToPlay;
    detail_.freeInStore = chosen.freeToPlay;
    detail_.purchasable = !chosen.freeToPlay && !chosen.owned;
    gfnUnownedConfirmOpen_ = false;
    gfnUnownedConfirmFocus_ = 1;
    dirty_ = true;
}

void AppUi::rebuildLocked(bool keepPosition, CursorSnapshot snap) {
    // Caller holds mutex_.
    libLayoutValid_ = false;
    ++heroLookupEpoch_;
    heroLookupMissKey_.clear();
    // Release previous filtered copies before allocating the new ones so peak RAM does not double.
    std::vector<GameTile>().swap(owned_);
    std::vector<GameTile>().swap(purchasable_);
    std::vector<GameTile>().swap(hiddenTiles_);
    std::vector<GameRow>().swap(rows_);
    auto isVisibleTile = [&](const GameTile& t) {
        if (t.isShowAllTile) return matchesMasterTabLocked(t);
        return !hidden_.count(t.productId) && !storeUnavailableLocked(t) && matchesMasterTabLocked(t);
    };
    auto visible = [&](const std::vector<GameTile>& in) {
        size_t matchCount = 0;
        for (const auto& t : in) {
            if (isVisibleTile(t)) ++matchCount;
        }
        std::vector<GameTile> out;
        out.reserve(matchCount);
        for (const auto& t : in) {
            if (isVisibleTile(t)) out.push_back(t);
        }
        return out;
    };
    auto sortByName = [](std::vector<GameTile>& v) {
        if (v.size() <= 1) return;
        struct Keyed {
            std::string key;
            size_t idx;
        };
        std::vector<Keyed> keys(v.size());
        for (size_t i = 0; i < v.size(); ++i) keys[i] = {fold(v[i].name), i};
        std::stable_sort(keys.begin(), keys.end(), [](const Keyed& a, const Keyed& b) { return a.key < b.key; });
        std::vector<GameTile> out;
        out.reserve(v.size());
        for (const auto& k : keys) out.push_back(std::move(v[k.idx]));
        v = std::move(out);
    };
    // "Recent" keeps the order received: recently played first for the
    // account's games, most popular first for the games to buy.
    auto sortTiles = [&](std::vector<GameTile>& v) {
        if (librarySort_ == LibrarySort::AZ) {
            sortByName(v);
        } else if (librarySort_ == LibrarySort::Console && v.size() > 1) {
            struct Keyed {
                int rank;
                std::string key;
                size_t idx;
            };
            std::vector<Keyed> keys(v.size());
            for (size_t i = 0; i < v.size(); ++i) keys[i] = {consoleRank(v[i].platform), fold(v[i].name), i};
            std::stable_sort(keys.begin(), keys.end(), [](const Keyed& a, const Keyed& b) {
                return a.rank != b.rank ? a.rank < b.rank : a.key < b.key;
            });
            std::vector<GameTile> out;
            out.reserve(v.size());
            for (const auto& k : keys) out.push_back(std::move(v[k.idx]));
            v = std::move(out);
        }
    };
    if (!wishlist_.empty()) {
        std::unordered_set<std::string> ownedPids, ownedTids;
        ownedPids.reserve(allOwned_.size());
        ownedTids.reserve(allOwned_.size());
        for (const auto& o : allOwned_) {
            if (!o.productId.empty()) ownedPids.insert(o.productId);
            if (!o.titleId.empty()) ownedTids.insert(o.titleId);
        }
        std::unordered_map<std::string, std::string> purchTid;
        purchTid.reserve(allPurchasable_.size());
        for (const auto& p : allPurchasable_) {
            if (!p.productId.empty() && !p.titleId.empty()) purchTid.emplace(p.productId, p.titleId);
        }
        for (auto it = wishlist_.begin(); it != wishlist_.end(); ) {
            bool acq = ownedPids.count(*it) > 0;
            if (!acq) {
                auto pit = purchTid.find(*it);
                if (pit != purchTid.end() && ownedTids.count(pit->second) > 0) acq = true;
            }
            if (acq) it = wishlist_.erase(it);
            else ++it;
        }
    }
    owned_ = visible(allOwned_);
    std::set<std::string> ownedGfnPids;
    for (const auto& t : owned_) {
        if (t.provider == provider::ProviderKind::GeForceNow && !t.productId.empty()) {
            ownedGfnPids.insert(t.productId);
        }
    }
    purchasable_.clear();
    {
        size_t purchCount = 0;
        for (const auto& t : allPurchasable_) {
            if (!isVisibleTile(t)) continue;
            const bool promotedOwned = (t.provider == provider::ProviderKind::GeForceNow &&
                                        !t.productId.empty() && gfnOwned_.count(t.productId) > 0);
            if (!promotedOwned) ++purchCount;
        }
        purchasable_.reserve(purchCount);
        for (const auto& src : allPurchasable_) {
            if (!isVisibleTile(src)) continue;
            if (src.provider == provider::ProviderKind::GeForceNow &&
                !src.productId.empty() && gfnOwned_.count(src.productId) > 0) {
                if (ownedGfnPids.insert(src.productId).second) {
                    GameTile t = src;
                    t.purchasable = false;
                    owned_.push_back(std::move(t));
                }
            } else {
                purchasable_.push_back(src);
            }
        }
    }
    sortTiles(owned_);
    sortTiles(purchasable_);
    std::stable_partition(purchasable_.begin(), purchasable_.end(), [&](const GameTile& t) {
        return wishlist_.count(t.productId) > 0;
    });
    // Hidden games stay in their tab, at its end: the account's games and
    // games to buy in "Your games", Game Pass games in a last Game Pass row
    // (a few rows away, not past ~2000 games to buy). Once each, A-Z.
    std::set<std::string> seen;
    auto collect = [&](std::vector<GameTile>& into, const GameTile& t) {
        if (!storeUnavailableLocked(t) && matchesMasterTabLocked(t) && hidden_.count(t.productId) && seen.insert(t.productId).second) into.push_back(t);
    };
    hiddenTiles_.clear();
    for (const auto* list : {&allOwned_, &allPurchasable_})
        for (const auto& t : *list) collect(hiddenTiles_, t);
    sortByName(hiddenTiles_);
    GameRow hiddenRow;
    hiddenRow.title = tr(Str::HiddenSection);
    hiddenRow.gamePassBadges = true;
    for (const auto& row : allRows_)
        for (const auto& t : row.tiles) collect(hiddenRow.tiles, t);
    for (const auto& t : gamePassPool_) collect(hiddenRow.tiles, t);
    sortByName(hiddenRow.tiles);

    std::vector<GameRow> rows;
    rows.reserve(allRows_.size() + (hiddenRow.tiles.empty() ? 0 : 1));
    const std::string freeWeekTitle = tr(Str::GfnShelfFreeThisWeek);
    for (const auto& row : allRows_) {
        GameRow r;
        r.title = row.title;
        r.gamePassBadges = row.gamePassBadges;
        r.isGrid = row.isGrid;
        r.tiles = visible(row.tiles);
        if (!gfnOwned_.empty()) {
            if (r.title == freeWeekTitle) {
                std::erase_if(r.tiles, [&](const GameTile& t) {
                    return t.provider == provider::ProviderKind::GeForceNow &&
                           !t.productId.empty() && gfnOwned_.count(t.productId) > 0;
                });
            } else {
                for (auto& t : r.tiles) {
                    if (t.provider == provider::ProviderKind::GeForceNow &&
                        !t.productId.empty() && gfnOwned_.count(t.productId) > 0) {
                        t.purchasable = false;
                    }
                }
            }
        }
        if (!r.tiles.empty() || (!accountStatusInitialized_ && r.title != freeWeekTitle)) rows.push_back(std::move(r));
    }
    if (masterTab_ == MasterTab::GeForceNow) {
        auto it = std::find_if(rows.begin(), rows.end(), [&](const GameRow& r) { return r.title == freeWeekTitle; });
        if (it != rows.end() && it != rows.begin()) {
            std::rotate(rows.begin(), it, it + 1);
        }
    }
    const bool freeWeekJustAppearedAtTop =
        (masterTab_ == MasterTab::GeForceNow) &&
        !snap.hadFreeThisWeek &&
        snap.oldFocusRow == 0 &&
        !rows.empty() &&
        rows[0].title == freeWeekTitle;
    if (freeWeekJustAppearedAtTop) {
        snap.oldRowTitle = freeWeekTitle;
        snap.oldCol = 0;
    }
    if (!hiddenRow.tiles.empty()) rows.push_back(std::move(hiddenRow));
    setRowsLocked(std::move(rows), &snap);

    if (keepPosition) {
        // The same place in the same section (the next game slides into a
        // hidden one's place); if that section is now empty, the nearest.
        const std::vector<GameTile>* lists[3] = {&owned_, &purchasable_, &hiddenTiles_};
        int starts[3] = {0, static_cast<int>(owned_.size()), static_cast<int>(owned_.size() + purchasable_.size())};
        int section = snap.oldSection;
        while (section > 0 && lists[section]->empty()) --section;
        while (section < 2 && lists[section]->empty()) ++section;
        int size = static_cast<int>(lists[section]->size());
        gridFocus_ = size ? starts[section] + std::min(snap.oldOffset, size - 1) : 0;
        for (size_t r = 0; r < rows_.size(); ++r)
            if (rows_[r].title == snap.oldRowTitle) {
                focusRow_ = static_cast<int>(r);
                focusCol_[r] = std::min(snap.oldCol, static_cast<int>(rows_[r].tiles.size()) - 1);
            }
        retarget();
    } else {
        gridFocus_ = 0;
        if (!snap.focusedLibProductId.empty()) {
            for (int i = 0; libraryTile(i); ++i)
                if (libraryTile(i)->productId == snap.focusedLibProductId) gridFocus_ = i;
        }
    }
    if (searching_) runSearch(true, &snap.searchProductId, &snap.searchTitleId);
    refreshDetail();
    dirty_ = true;
}

void AppUi::setAllow1440(bool on) {
    std::lock_guard<std::mutex> lock(mutex_);
    allow1440_ = on;
    dirty_ = true;
}

void AppUi::setConsoles(std::vector<ConsoleTile> consoles, bool known) {
    std::lock_guard<std::mutex> lock(mutex_);
    consoles_ = std::move(consoles);
    consolesKnown_ = known;
    consoleFocus_ = std::min(consoleFocus_, std::max(0, static_cast<int>(consoles_.size()) - 1));
    dirty_ = true;
}

void AppUi::setLoading(bool active, size_t done, size_t total) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (active == loading_ && done == loadingDone_ && total == loadingTotal_) return;
    loading_ = active;
    loadingDone_ = done;
    loadingTotal_ = total;
    dirty_ = true;
}

bool AppUi::loading() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return loading_;
}

std::string AppUi::libraryProgressLabel() const {
    std::string label = tr(Str::UpdatingList);
    if (loadingTotal_ > 0) {
        label += "  " + std::to_string(std::min(loadingDone_, loadingTotal_) * 100 / loadingTotal_) + "%";
    }
    return label;
}

void AppUi::drawLoadingBar(Canvas& c, int x, int y, int w, uint64_t nowMs) {
    if (trophySyncing_) {
        drawProgressBar(c, x, y, w, nowMs, trophySyncLabel_, trophySyncDone_, trophySyncTotal_);
    } else if (loading_) {
        drawProgressBar(c, x, y, w, nowMs, libraryProgressLabel(), loadingDone_, loadingTotal_);
    }
}

void AppUi::drawProgressBar(Canvas& c, int x, int y, int w, uint64_t nowMs,
                            const std::string& label, size_t done, size_t total) {
    fonts_.semibold.drawTruncated(c, label, x, y, 20, w, kGray);
    Rect track{x, y + 32, w, 6};
    c.fillRect(track, rgba(255, 255, 255, 40), 3);
    if (total > 0) {
        const int fill = static_cast<int>(static_cast<double>(w) * std::min(done, total) / total);
        if (fill > 0) c.fillRect({x, track.y, fill, track.h}, kGreen, 3);
    } else {
        const int seg = w / 4;
        const int pos = static_cast<int>((nowMs % 1400) * static_cast<uint64_t>(w + seg) / 1400) - seg;
        const int a = std::max(x, x + pos), b = std::min(x + w, x + pos + seg);
        if (b > a) c.fillRect({a, track.y, b - a, track.h}, kGreen, 3);
    }
    animating_ = true;
}

void AppUi::setPrefs(const std::vector<std::string>& hidden, LibrarySort sort, const std::vector<std::string>& favorites,
                     const std::vector<std::string>& wishlist, const std::vector<std::string>& gfnOwned) {
    std::lock_guard<std::mutex> lock(mutex_);
    hidden_ = std::set<std::string>(hidden.begin(), hidden.end());
    favorites_ = std::set<std::string>(favorites.begin(), favorites.end());
    wishlist_ = std::set<std::string>(wishlist.begin(), wishlist.end());
    gfnOwned_ = std::set<std::string>(gfnOwned.begin(), gfnOwned.end());
    librarySort_ = sort;
    rebuild(true);
}

void AppUi::setPlaytime(int64_t remainingSeconds, int64_t maxSeconds, bool unlimited) {
    std::lock_guard<std::mutex> lock(mutex_);
    playtimeRemaining_ = unlimited ? -1 : remainingSeconds;
    playtimeMax_ = unlimited ? -1 : maxSeconds;
    playtimeUnlimited_ = unlimited;
    dirty_ = true;
}

void AppUi::setTrophySyncProgress(bool active, size_t done, size_t total, const std::string& label) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (active == trophySyncing_ && done == trophySyncDone_ && total == trophySyncTotal_ &&
        label == trophySyncLabel_) return;
    trophySyncing_ = active;
    trophySyncDone_ = done;
    trophySyncTotal_ = total;
    trophySyncLabel_ = label;
    dirty_ = true;
}

bool AppUi::trophySyncing() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return trophySyncing_;
}

void AppUi::prefsEvent(UiEvent& ev) const {
    // Caller holds mutex_.
    ev.action = Action::PrefsChanged;
    ev.hidden.assign(hidden_.begin(), hidden_.end());
    ev.favorites.assign(favorites_.begin(), favorites_.end());
    ev.wishlist.assign(wishlist_.begin(), wishlist_.end());
    ev.gfnOwned.assign(gfnOwned_.begin(), gfnOwned_.end());
    ev.librarySort = librarySort_;
}

void AppUi::toggleGfnOwned(const GameTile& tile, UiEvent& ev) {
    // Caller holds mutex_.
    if (tile.isShowAllTile || tile.productId.empty() || tile.provider != provider::ProviderKind::GeForceNow) return;
    const bool markOwned = !gfnOwned_.count(tile.productId);
    if (markOwned) {
        gfnOwned_.insert(tile.productId);
        wishlist_.erase(tile.productId);
    } else {
        gfnOwned_.erase(tile.productId);
    }
    if (detail_.productId == tile.productId) {
        detail_.purchasable = !markOwned && !isFreeGameLocked(detail_);
    }
    gfnUnownedConfirmOpen_ = false;
    gfnUnownedConfirmFocus_ = 1;
    rebuild(true);
    prefsEvent(ev);
    dirty_ = true;
}

void AppUi::toggleHidden(const GameTile& tile, UiEvent& ev) {
    // Caller holds mutex_.
    if (tile.isShowAllTile || tile.productId.empty()) return;
    bool hide = !hidden_.count(tile.productId);
    if (hide) {
        hidden_.insert(tile.productId);
        lastHiddenProductId_ = tile.productId;
        lastHiddenUntilMs_ = platform::nowMs() + 6000;
        toast_ = tr(Str::HiddenUndoToast);
        toastUntil_ = 0;
    } else {
        hidden_.erase(tile.productId);
        if (lastHiddenProductId_ == tile.productId) {
            lastHiddenProductId_.clear();
            lastHiddenUntilMs_ = 0;
        }
        if (!caps_.console) {
            toast_ = tr(Str::UnhiddenToast);
            toastUntil_ = 0;
        }
    }
    rebuild(true);  // the cursor stays put; the next game takes the place
    prefsEvent(ev);
}

void AppUi::toggleFavorite(const GameTile& tile, UiEvent& ev) {
    // Caller holds mutex_.
    if (tile.isShowAllTile || tile.productId.empty()) return;
    bool fav = !favorites_.count(tile.productId);
    if (fav) favorites_.insert(tile.productId);
    else favorites_.erase(tile.productId);
    if (!caps_.console) {
        toast_ = tr(fav ? Str::AddedToFavorites : Str::RemovedFromFavorites);
        toastUntil_ = 0;
    }
    prefsEvent(ev);
    dirty_ = true;
}

namespace {
std::string ownedProviderKey(provider::ProviderKind p, std::string_view id) {
    std::string key;
    key.reserve(id.size() + 4);
    key += std::to_string(static_cast<int>(p));
    key.push_back(':');
    key.append(id.data(), id.size());
    return key;
}
}  // namespace

void AppUi::rebuildOwnedIndexLocked() {
    ownedProductKeys_.clear();
    ownedTitleKeys_.clear();
    ownedProductKeys_.reserve(allOwned_.size());
    ownedTitleKeys_.reserve(allOwned_.size());
    for (const auto& o : allOwned_) {
        const std::string oPid = xcloud::normalizeProductId(o.productId);
        if (!oPid.empty()) ownedProductKeys_.insert(ownedProviderKey(o.provider, oPid));
        if (!o.titleId.empty() && o.titleId != "CALLOFDUTYHQ") {
            ownedTitleKeys_.insert(ownedProviderKey(o.provider, o.titleId));
        }
    }
}

bool AppUi::isAcquired(const GameTile& t) const {
    if (t.isShowAllTile) return false;
    if (t.provider == provider::ProviderKind::GeForceNow && !t.productId.empty() && gfnOwned_.count(t.productId) > 0) {
        return true;
    }
    const std::string tPid = xcloud::normalizeProductId(t.productId);
    if (!tPid.empty() && ownedProductKeys_.count(ownedProviderKey(t.provider, tPid)) > 0) return true;
    if (!t.titleId.empty() && t.titleId != "CALLOFDUTYHQ" &&
        ownedTitleKeys_.count(ownedProviderKey(t.provider, t.titleId)) > 0) {
        return true;
    }
    return false;
}

bool AppUi::isFreeGame(const GameTile& t) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return isFreeGameLocked(t);
}

bool AppUi::isFreeGameLocked(const GameTile& t) const {
    if (t.titleId == "CALLOFDUTYMODERNWARFAREIII") return false;
    if (unclaimable_.count(t.productId)) return false;
    if (t.freeInStore) return true;
    auto price = prices_.find(t.productId);
    if (price != prices_.end()) {
        if (price->second.list < 0.005 && price->second.msrp < 0.005) {
            return true;
        }
    }
    return false;
}

void AppUi::toggleWishlist(const GameTile& tile, UiEvent& ev) {
    // Caller holds mutex_.
    if (tile.isShowAllTile || tile.productId.empty()) return;
    if (isAcquired(tile)) return;  // Only unacquired games can be added to the wishlist
    bool wish = !wishlist_.count(tile.productId);
    if (wish) wishlist_.insert(tile.productId);
    else wishlist_.erase(tile.productId);
    if (!caps_.console) {
        toast_ = tr(wish ? Str::AddedToWishlist : Str::RemovedFromWishlist);
        toastUntil_ = 0;
    }
    rebuild();
    prefsEvent(ev);
    dirty_ = true;
}

void AppUi::setSearchPools(std::vector<GameTile> gamePass, std::vector<GameTile> library) {
    std::lock_guard<std::mutex> lock(mutex_);
    gfnSearchSharedInGamePassPool_ = false;
    gamePassPool_ = std::move(gamePass);
    libraryPool_ = std::move(library);
    rebuild(true);  // hidden games may be in the pools only; keep position in search and library
}

void AppUi::setRegionLatency(std::map<std::string, int> ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    regionMs_ = std::move(ms);
    dirty_ = true;
}

void AppUi::setPrices(const std::map<std::string, PriceInfo>& prices) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool restored = false;
    for (const auto& [id, p] : prices) {
        prices_[id] = p;
        restored |= pricesNone_.erase(id) > 0;
    }
    if (restored) rebuild(true);
    // A list ordered or filtered by price fills in as prices arrive (not
    // while the user moves through it).
    if (searching_ && tab_ == Tab::Library && (filterCheapest_ || filterFree_ || filterWishlist_))
        runSearch(true);
    dirty_ = true;
}

void AppUi::resetStorePrices() {
    std::lock_guard<std::mutex> lock(mutex_);
    prices_.clear();
    pricesAsked_.clear();
    pricesNone_.clear();
    unclaimable_.clear();
    rebuild(true);
}

void AppUi::pricesNone(const std::vector<std::string>& productIds) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (productIds.empty()) return;
    std::unordered_set<std::string> newlyNone;
    for (const auto& id : productIds) {
        bool inserted = pricesNone_.insert(id).second;
        bool erased = prices_.erase(id) > 0;
        if (inserted || erased) newlyNone.insert(id);
    }
    if (newlyNone.empty()) return;
    auto shouldDrop = [&](const GameTile& t) {
        return newlyNone.count(t.productId) > 0 && !t.playable && !isAcquired(t);
    };
    bool changed = false;
    auto eraseFrom = [&](std::vector<GameTile>& vec) {
        size_t before = vec.size();
        vec.erase(std::remove_if(vec.begin(), vec.end(), shouldDrop), vec.end());
        if (vec.size() != before) changed = true;
    };
    eraseFrom(owned_);
    eraseFrom(purchasable_);
    eraseFrom(hiddenTiles_);
    size_t writeRow = 0;
    for (size_t r = 0; r < rows_.size(); ++r) {
        eraseFrom(rows_[r].tiles);
        if (!rows_[r].tiles.empty()) {
            if (writeRow != r) {
                rows_[writeRow] = std::move(rows_[r]);
                focusCol_[writeRow] = focusCol_[r];
                rowScroll_[writeRow] = rowScroll_[r];
            }
            if (focusRow_ == static_cast<int>(r)) focusRow_ = static_cast<int>(writeRow);
            int maxCol = static_cast<int>(rows_[writeRow].tiles.size()) - 1;
            focusCol_[writeRow] = std::clamp(focusCol_[writeRow], 0, std::max(0, maxCol));
            ++writeRow;
        }
    }
    if (writeRow != rows_.size()) {
        rows_.resize(writeRow);
        focusCol_.resize(writeRow);
        rowScroll_.resize(writeRow);
        focusRow_ = rows_.empty() ? 0 : std::clamp(focusRow_, 0, static_cast<int>(rows_.size()) - 1);
    }
    if (changed) {
        libLayoutValid_ = false;
        const int totalLib = static_cast<int>(owned_.size() + purchasable_.size() + hiddenTiles_.size());
        gridFocus_ = totalLib > 0 ? std::clamp(gridFocus_, 0, totalLib - 1) : 0;
        retarget();
        if (searching_) runSearch(true);
        refreshDetail();
        dirty_ = true;
    } else if (searching_) {
        bool affectsSearch = false;
        for (const auto& t : results_) {
            if (shouldDrop(t)) { affectsSearch = true; break; }
        }
        if (affectsSearch) {
            runSearch(true);
            dirty_ = true;
        }
    }
}

void AppUi::pricesFailed(const std::vector<std::string>& productIds) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& id : productIds) pricesAsked_.erase(id);
}

std::vector<std::string> AppUi::pricesWanted(size_t max, bool background) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    auto want = [&](const GameTile& t) {
        if (t.provider != provider::ProviderKind::XboxCloud || t.productId.rfind("gfn:", 0) == 0) return;
        if (out.size() < max && t.purchasable && !prices_.count(t.productId) && pricesAsked_.insert(t.productId).second)
            out.push_back(t.productId);
    };
    if (screen_ == Screen::Details) want(detail_);
    if (screen_ == Screen::Streaming || screen_ == Screen::Launching) return out;
    if (screen_ != Screen::Home && screen_ != Screen::Details) return out;
    if (searching_) {
        for (const auto& t : results_) want(t);
    } else if (tab_ == Tab::Library && !purchasable_.empty()) {
        // The rows on screen and the two below.
        const LibraryLayout& L = libraryLayout();
        float top = gridScroll_.target - kGridPitchY, bottom = gridScroll_.target + kH + 2 * kGridPitchY;
        for (size_t i = owned_.size(); i < L.rowOf.size(); ++i) {
            int y = L.rowY[static_cast<size_t>(L.rowOf[i])];
            if (y >= top && y <= bottom && i - owned_.size() < purchasable_.size())
                want(purchasable_[i - owned_.size()]);
        }
    }
    // The rest, for the price filters and orders. Avoid eagerly background-scanning
    // thousands of purchasables while the user is browsing the Game Pass tab on Home.
    const bool allowBackgroundAll =
        searching_ || tab_ == Tab::Library || (!platform::isPS4() && allPurchasable_.size() <= 500);
    if (background && out.empty() && allowBackgroundAll)
        for (const auto& t : allPurchasable_) want(t);
    return out;
}

std::vector<AppUi::GfnPriceRequest> AppUi::gfnPricesWanted(size_t max) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<GfnPriceRequest> out;
    if (max == 0 || screen_ == Screen::Streaming || screen_ == Screen::Launching) return out;
    if (screen_ != Screen::Home && screen_ != Screen::Details) return out;

    auto want = [&](const GameTile& t) {
        if (out.size() >= max) return;
        if (t.provider != provider::ProviderKind::GeForceNow) return;
        if (t.productId.empty() || t.name.empty()) return;
        if (!t.purchasable || isFreeGameLocked(t) || gfnOwned_.count(t.productId) > 0) return;
        if (prices_.count(t.productId) || pricesNone_.count(t.productId)) return;
        if (pricesAsked_.insert(t.productId).second) {
            std::string vUrl;
            for (const auto& sv : t.storeVariants) {
                if (sv.store == t.storePlatform && !sv.storeUrl.empty()) {
                    vUrl = sv.storeUrl;
                    break;
                }
            }
            out.push_back({t.productId, t.name, t.storePlatform, std::move(vUrl)});
        }
    };

    if (screen_ == Screen::Details) want(detail_);
    if (searching_) {
        for (const auto& t : results_) want(t);
    } else if (tab_ == Tab::Library && !purchasable_.empty()) {
        const LibraryLayout& L = libraryLayout();
        float top = gridScroll_.target - kGridPitchY, bottom = gridScroll_.target + kH + 2 * kGridPitchY;
        for (size_t i = owned_.size(); i < L.rowOf.size(); ++i) {
            int y = L.rowY[static_cast<size_t>(L.rowOf[i])];
            if (y >= top && y <= bottom && i - owned_.size() < purchasable_.size())
                want(purchasable_[i - owned_.size()]);
        }
    } else if (screen_ == Screen::Home && tab_ == Tab::GamePass) {
        if (const GameTile* focus = focusedTile()) want(*focus);
        if (focusRow_ >= 0 && focusRow_ < static_cast<int>(rows_.size())) {
            const auto& tiles = rows_[static_cast<size_t>(focusRow_)].tiles;
            const int curCol = focusCol_[static_cast<size_t>(focusRow_)];
            for (int d = 0; d <= 5 && out.size() < max; ++d) {
                if (curCol + d < static_cast<int>(tiles.size())) want(tiles[static_cast<size_t>(curCol + d)]);
            }
        }
    }
    return out;
}

void AppUi::setGfnStoreUrl(const std::string& productId, const std::string& storePlatform, const std::string& url) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!productId.empty() && !url.empty()) {
        const std::string tok = gfnStoreTokenLower(storePlatform);
        const std::string key = tok.empty() ? productId : (productId + "|" + tok);
        gfnStoreUrls_[key] = url;
        if (screen_ == Screen::Details && detail_.productId == productId) dirty_ = true;
    }
}

std::string AppUi::gfnStoreUrl(const std::string& productId, const std::string& storePlatform) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string tok = gfnStoreTokenLower(storePlatform);
    if (!tok.empty()) {
        auto it = gfnStoreUrls_.find(productId + "|" + tok);
        if (it != gfnStoreUrls_.end()) return it->second;
    }
    auto it = gfnStoreUrls_.find(productId);
    return it != gfnStoreUrls_.end() ? it->second : std::string{};
}

std::string AppUi::gfnDetailWanted() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ != Screen::Details) return {};
    if (detail_.provider != provider::ProviderKind::GeForceNow || detail_.productId.empty()) return {};
    if (!detail_.description.empty()) return {};
    if (gfnDetailHydratedId_ == detail_.productId) return {};
    gfnDetailHydratedId_ = detail_.productId;
    return detail_.productId;
}

std::string AppUi::detailWanted(uint64_t nowMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ != Screen::Details) return {};
    if (detail_.provider != provider::ProviderKind::XboxCloud || detail_.productId.rfind("gfn:", 0) == 0) return {};
    std::string pid = xcloud::normalizeProductId(detail_.productId);
    if (!pid.empty() && pid != detail_.productId) detail_.productId = pid;
    if (pid.empty() && !detail_.titleId.empty()) {
        for (const auto* list : {&gamePassPool_, &libraryPool_, &allOwned_, &allPurchasable_}) {
            for (const auto& t : *list) {
                if (!t.productId.empty() && t.titleId == detail_.titleId) {
                    pid = t.productId;
                    break;
                }
            }
            if (!pid.empty()) break;
        }
        if (pid.empty()) {
            for (const auto& row : allRows_) {
                for (const auto& t : row.tiles) {
                    if (!t.productId.empty() && t.titleId == detail_.titleId) {
                        pid = t.productId;
                        break;
                    }
                }
                if (!pid.empty()) break;
            }
        }
        if (!pid.empty()) detail_.productId = pid;
    }
    if (pid.empty()) return {};
    if (detailInfo_.find(pid) != detailInfo_.end()) return {};
    if (detail_.description.size() >= 80 && !detail_.heroUrl.empty() && !detail_.ratingAge.empty()) return {};
    if (pid == detailAskedFor_ && nowMs - detailAskedAt_ < 5000) return {};
    detailAskedFor_ = pid;
    detailAskedAt_ = nowMs;
    return pid;
}

std::string AppUi::heroWanted(uint64_t nowMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ != Screen::Home || searching_ || tab_ != Tab::GamePass) return {};
    const GameTile* focus = focusedTile();
    if (!focus || !focus->heroUrl.empty()) return {};
    if (focus->provider != provider::ProviderKind::XboxCloud || focus->productId.rfind("gfn:", 0) == 0) return {};

    std::string pid = xcloud::normalizeProductId(focus->productId);
    if (pid.empty() && !focus->titleId.empty()) {
        for (const auto* list : {&gamePassPool_, &libraryPool_, &allOwned_, &allPurchasable_}) {
            for (const auto& t : *list) {
                if (!t.productId.empty() && t.titleId == focus->titleId) {
                    pid = t.productId;
                    break;
                }
            }
            if (!pid.empty()) break;
        }
        if (pid.empty()) {
            for (const auto& row : allRows_) {
                for (const auto& t : row.tiles) {
                    if (!t.productId.empty() && t.titleId == focus->titleId) {
                        pid = t.productId;
                        break;
                    }
                }
                if (!pid.empty()) break;
            }
        }
        if (!pid.empty()) {
            if (focusRow_ >= 0 && focusRow_ < static_cast<int>(rows_.size())) {
                int col = focusCol_[static_cast<size_t>(focusRow_)];
                if (col >= 0 && col < static_cast<int>(rows_[static_cast<size_t>(focusRow_)].tiles.size())) {
                    rows_[static_cast<size_t>(focusRow_)].tiles[static_cast<size_t>(col)].productId = pid;
                }
            }
            if (focusRow_ >= 0 && focusRow_ < static_cast<int>(allRows_.size())) {
                int col = focusCol_[static_cast<size_t>(focusRow_)];
                if (col >= 0 && col < static_cast<int>(allRows_[static_cast<size_t>(focusRow_)].tiles.size())) {
                    allRows_[static_cast<size_t>(focusRow_)].tiles[static_cast<size_t>(col)].productId = pid;
                }
            }
        }
    }
    if (pid.empty()) return {};

    auto it = detailInfo_.find(pid);
    if (it != detailInfo_.end() && !it->second.heroUrl.empty()) return {};
    if (pid == heroAskedFor_ && nowMs - heroAskedAt_ < 5000) return {};
    heroAskedFor_ = pid;
    heroAskedAt_ = nowMs;
    return pid;
}

std::string AppUi::queueWanted(uint64_t nowMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ != Screen::Details || !detail_.playable || detail_.purchasable || detail_.titleId.empty()) return {};
    if (detail_.provider != provider::ProviderKind::XboxCloud || detail_.productId.rfind("gfn:", 0) == 0) return {};
    if (detail_.titleId == queueAskedFor_ && nowMs - queueAskedAt_ < 60000) return {};
    queueAskedFor_ = detail_.titleId;
    queueAskedAt_ = nowMs;
    return detail_.titleId;
}

void AppUi::setQueueTime(const std::string& titleId, int seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    queueTitle_ = titleId;
    queueSeconds_ = seconds;
    if (detail_.titleId == titleId) dirty_ = true;
}

std::string AppUi::resolveActiveXboxTitleIdLocked() {
    if (screen_ == Screen::Details) {
        if (detail_.provider != provider::ProviderKind::XboxCloud || detail_.productId.rfind("gfn:", 0) == 0) return {};
        return detail_.xboxTitleId;
    }
    if (screen_ != Screen::Launching && screen_ != Screen::Streaming) return {};
    if (launching_.homeConsole) return {};
    if (launching_.provider != provider::ProviderKind::XboxCloud || launching_.productId.rfind("gfn:", 0) == 0) return {};
    if (!launching_.xboxTitleId.empty()) return launching_.xboxTitleId;
    const std::string normPid = xcloud::normalizeProductId(launching_.productId);
    auto matchTile = [&](const GameTile& t) -> bool {
        if (t.xboxTitleId.empty()) return false;
        const std::string tPid = xcloud::normalizeProductId(t.productId);
        if (!normPid.empty() && !tPid.empty() && tPid == normPid) return true;
        if (!launching_.titleId.empty() && !t.titleId.empty() && t.titleId == launching_.titleId) return true;
        return false;
    };
    for (const auto* list : {&allOwned_, &owned_, &gamePassPool_, &libraryPool_, &allPurchasable_}) {
        for (const auto& t : *list) {
            if (matchTile(t)) {
                launching_.xboxTitleId = t.xboxTitleId;
                return launching_.xboxTitleId;
            }
        }
    }
    for (const auto& row : allRows_) {
        for (const auto& t : row.tiles) {
            if (matchTile(t)) {
                launching_.xboxTitleId = t.xboxTitleId;
                return launching_.xboxTitleId;
            }
        }
    }
    return {};
}

std::string AppUi::achievementsWanted(uint64_t nowMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string wantedId = resolveActiveXboxTitleIdLocked();
    if (wantedId.empty()) return {};
    const bool force = achRefreshRequested_;
    if (!force && wantedId == achievementsAskedFor_ && nowMs - achievementsAskedAt_ < 60000) return {};
    achRefreshRequested_ = false;
    achievementsAskedFor_ = wantedId;
    achievementsAskedAt_ = nowMs;
    return wantedId;
}

bool AppUi::hasTitleAchievements(const std::string& xboxTitleId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return achievements_.find(xboxTitleId) != achievements_.end();
}

std::string AppUi::achievementIconRemoteUrl(const std::string& xboxTitleId, const std::string& achId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = achievements_.find(xboxTitleId);
    if (it == achievements_.end()) return {};
    for (const auto& a : it->second.items) {
        if (a.id == achId) return a.iconUrl;
    }
    return {};
}

void AppUi::setTitleAchievements(const std::string& xboxTitleId, const xcloud::TitleAchievements& ach) {
    std::lock_guard<std::mutex> lock(mutex_);
    achievements_[xboxTitleId] = ach;
    achievementErrors_.erase(xboxTitleId);
    if (detail_.xboxTitleId == xboxTitleId || launching_.xboxTitleId == xboxTitleId) dirty_ = true;
}

void AppUi::setTitleAchievementsError(const std::string& xboxTitleId, const std::string& err) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (xboxTitleId.empty()) return;
    achievementErrors_[xboxTitleId] = err.empty() ? "fetch failed" : err;
    if (detail_.xboxTitleId == xboxTitleId || launching_.xboxTitleId == xboxTitleId) dirty_ = true;
}

void AppUi::fillAchievementsJson(json::Value& out, bool forceRefresh) {
    std::lock_guard<std::mutex> lock(mutex_);
    out = json::Value::object();
    out.set("ok", true);
    const bool streaming = (screen_ == Screen::Streaming || screen_ == Screen::Launching);
    out.set("streaming", streaming);
    if (!streaming) {
        out.set("available", false);
        out.set("loading", false);
        out.set("error", "");
        out.set("unlockedCount", 0);
        out.set("totalCount", 0);
        out.set("unlockedGamerscore", 0);
        out.set("totalGamerscore", 0);
        out.set("items", json::Value::array());
        return;
    }

    std::string xtid = resolveActiveXboxTitleIdLocked();
    json::Value game = json::Value::object();
    game.set("name", launching_.name);
    game.set("xboxTitleId", xtid);
    game.set("productId", xcloud::normalizeProductId(launching_.productId));
    game.set("titleId", launching_.titleId);
    out.set("game", std::move(game));

    if (launching_.homeConsole || xtid.empty()) {
        out.set("available", false);
        out.set("loading", false);
        out.set("error", "");
        out.set("unlockedCount", 0);
        out.set("totalCount", 0);
        out.set("unlockedGamerscore", 0);
        out.set("totalGamerscore", 0);
        out.set("items", json::Value::array());
        return;
    }

    out.set("available", true);
    if (forceRefresh) {
        achRefreshRequested_ = true;
        achievementsAskedAt_ = 0;
        achievementErrors_.erase(xtid);
    }

    auto it = achievements_.find(xtid);
    auto errIt = achievementErrors_.find(xtid);
    const bool hasCache = (it != achievements_.end());
    const bool hasError = (errIt != achievementErrors_.end());

    if (hasCache) {
        const auto& ach = it->second;
        out.set("loading", forceRefresh);
        out.set("error", hasError ? errIt->second : std::string());
        out.set("unlockedCount", ach.unlockedCount);
        out.set("totalCount", ach.totalCount);
        out.set("unlockedGamerscore", ach.unlockedGamerscore);
        out.set("totalGamerscore", ach.totalGamerscore);
        json::Value items = json::Value::array();
        for (const auto& a : ach.items) {
            json::Value o = json::Value::object();
            o.set("id", a.id);
            o.set("name", a.name);
            o.set("description", a.description);
            o.set("lockedDescription", a.lockedDescription);
            if (!a.iconUrl.empty() && xcloud::isSafeAchievementCacheToken(xtid) &&
                xcloud::isSafeAchievementCacheToken(a.id)) {
                o.set("iconUrl", "/api/achievements/icon?title=" + xtid + "&id=" + a.id);
            } else {
                o.set("iconUrl", a.iconUrl);
            }
            o.set("gamerscore", a.gamerscore);
            o.set("unlocked", a.unlocked);
            o.set("isSecret", a.isSecret);
            o.set("timeUnlocked", a.timeUnlocked);
            o.set("progressCurrent", a.progressCurrent);
            o.set("progressTarget", a.progressTarget);
            o.set("progressPercent", a.progressPercent);
            o.set("hasProgress", a.hasProgress);
            items.push(std::move(o));
        }
        out.set("items", std::move(items));
    } else {
        out.set("loading", !hasError);
        out.set("error", hasError ? errIt->second : std::string());
        out.set("unlockedCount", 0);
        out.set("totalCount", 0);
        out.set("unlockedGamerscore", 0);
        out.set("totalGamerscore", 0);
        out.set("items", json::Value::array());
    }
}

void AppUi::openAchievements() {
    // Caller holds mutex_.
    achievementsOpen_ = true;
    achScroll_ = 0;
    dirty_ = true;
}

std::string AppUi::tileName(const std::string& productId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& row : rows_) {
        for (const auto& t : row.tiles) {
            if (t.productId == productId) return t.name;
        }
    }
    for (const auto* list : {&owned_, &purchasable_, &gamePassPool_, &libraryPool_}) {
        for (const auto& t : *list) {
            if (t.productId == productId) return t.name;
        }
    }
    return {};
}

void AppUi::syncHeroToRowsLocked(const std::string& rawProductId, const std::string& titleId, const std::string& heroUrl,
                                 const std::string& description, const std::string& publisher,
                                 const std::vector<std::string>& categories) {
    // Caller holds mutex_.
    if (!heroUrl.empty()) {
        ++heroLookupEpoch_;
        heroLookupMissKey_.clear();
    }
    const std::string productId = xcloud::normalizeProductId(rawProductId);
    if (productId.empty() && titleId.empty()) return;
    auto updateTile = [&](GameTile& t) {
        const std::string tPid = xcloud::normalizeProductId(t.productId);
        bool match = (!productId.empty() && tPid == productId) ||
                     (!titleId.empty() && t.titleId == titleId && (tPid.empty() || productId.empty()));
        if (match) {
            if (t.productId.empty() && !productId.empty()) t.productId = productId;
            if (t.titleId.empty() && !titleId.empty()) t.titleId = titleId;
            if (!heroUrl.empty()) t.heroUrl = heroUrl;
            if (!description.empty() && (t.description.empty() || description.size() > t.description.size()))
                t.description = description;
            if (!publisher.empty() && t.publisher.empty()) t.publisher = publisher;
            if (!categories.empty() && t.categories.empty()) t.categories = categories;
        }
    };
    for (auto& row : rows_) {
        for (auto& t : row.tiles) updateTile(t);
    }
    for (auto& row : allRows_) {
        for (auto& t : row.tiles) updateTile(t);
    }
    for (auto* list : {&owned_, &purchasable_, &allOwned_, &allPurchasable_, &gamePassPool_, &libraryPool_, &results_}) {
        for (auto& t : *list) updateTile(t);
    }
}

void AppUi::setDetailInfo(const std::string& rawProductId, const std::string& description, const std::string& publisher,
                          const std::vector<std::string>& categories, const std::string& heroUrl,
                          const std::string& ratingAge, const std::string& ratingSystem,
                          const std::vector<std::string>& ratingDescriptors) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string productId = xcloud::normalizeProductId(rawProductId);
    detailInfo_[productId] = {description, publisher, heroUrl, categories, ratingAge, ratingSystem, ratingDescriptors};
    if (!heroUrl.empty()) {
        ++heroLookupEpoch_;
        heroLookupMissKey_.clear();
    }
    std::string matchingTitleId;
    const std::string detailPid = xcloud::normalizeProductId(detail_.productId);
    if (detailPid == productId || (!detail_.titleId.empty() && !productId.empty() && detailPid.empty())) {
        if (detail_.productId.empty() || detail_.productId != productId) detail_.productId = productId;
        if (!description.empty()) detail_.description = description;
        if (!publisher.empty()) detail_.publisher = publisher;
        if (!categories.empty()) detail_.categories = categories;
        if (!heroUrl.empty()) detail_.heroUrl = heroUrl;
        if (!ratingAge.empty()) detail_.ratingAge = ratingAge;
        if (!ratingSystem.empty()) detail_.ratingSystem = ratingSystem;
        if (!ratingDescriptors.empty()) detail_.ratingDescriptors = ratingDescriptors;
        matchingTitleId = detail_.titleId;
    }
    syncHeroToRowsLocked(productId, matchingTitleId, heroUrl, description, publisher, categories);
    if (!ratingAge.empty() || !ratingSystem.empty() || !ratingDescriptors.empty()) {
        auto updateRating = [&](GameTile& t) {
            const std::string tPid = xcloud::normalizeProductId(t.productId);
            if (tPid == productId || (!matchingTitleId.empty() && t.titleId == matchingTitleId && tPid.empty())) {
                if (!ratingAge.empty() && t.ratingAge.empty()) t.ratingAge = ratingAge;
                if (!ratingSystem.empty() && t.ratingSystem.empty()) t.ratingSystem = ratingSystem;
                if (!ratingDescriptors.empty() && t.ratingDescriptors.empty()) t.ratingDescriptors = ratingDescriptors;
            }
        };
        for (auto& row : rows_) for (auto& t : row.tiles) updateRating(t);
        for (auto& row : allRows_) for (auto& t : row.tiles) updateRating(t);
        for (auto* list : {&owned_, &purchasable_, &allOwned_, &allPurchasable_, &gamePassPool_, &libraryPool_, &results_}) {
            for (auto& t : *list) updateRating(t);
        }
    }
    if (searching_ && (filterMode_ || filterLanguage_)) runSearch(true);
    dirty_ = true;
}

bool AppUi::findTile(const std::string& titleId, GameTile& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<const GameTile*> all;
    for (const auto& row : rows_)
        for (const auto& t : row.tiles) all.push_back(&t);
    for (const auto& row : allRows_)
        for (const auto& t : row.tiles) all.push_back(&t);
    for (const auto* list : {&owned_, &purchasable_, &allOwned_, &allPurchasable_, &gamePassPool_, &libraryPool_})
        for (const auto& t : *list) all.push_back(&t);
    for (const GameTile* t : all) {
        if (t->titleId == titleId || t->productId == titleId || t->name == titleId) {
            out = *t;
            return true;
        }
    }
    return false;
}

bool AppUi::purchasableAt(size_t index, GameTile& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (index >= purchasable_.size()) return false;
    out = purchasable_[index];
    return true;
}

bool AppUi::firstTile(GameTile& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& row : rows_) {
        if (!row.tiles.empty()) {
            out = row.tiles.front();
            return true;
        }
    }
    if (!owned_.empty()) {
        out = owned_.front();
        return true;
    }
    if (!purchasable_.empty()) {
        out = purchasable_.front();
        return true;
    }
    return false;
}

void AppUi::showDetails(const GameTile& tile) {
    std::lock_guard<std::mutex> lock(mutex_);
    openDetails(tile);
}

const GameTile* AppUi::libraryTile(int index) const {
    if (index < 0) return nullptr;
    size_t i = static_cast<size_t>(index);
    if (i < owned_.size()) return &owned_[i];
    i -= owned_.size();
    if (i < purchasable_.size()) return &purchasable_[i];
    i -= purchasable_.size();
    return i < hiddenTiles_.size() ? &hiddenTiles_[i] : nullptr;
}

void AppUi::showFilteredSearch(Tab tab, bool cheapest, int mode, const std::string& genre, int language, int openList) {
    std::lock_guard<std::mutex> lock(mutex_);
    leaveLoftIfOpenLocked();
    releaseOnboardingResourcesLocked();
    screen_ = Screen::Home;
    tab_ = tab;
    searching_ = true;
    searchOnKeys_ = true;
    query_.clear();
    filterFree_ = false;
    filterWishlist_ = false;
    filterMouseKeyboard_ = false;
    filterCheapest_ = cheapest;
    filterPlan_ = 0;
    filterConsole_ = 0;
    applyFilterLocked(Filter::Mode, mode);
    filterGenre_ = genre;
    filterLanguage_ = language;
    filterPublisher_ = 0;
    filterProvider_ = 0;
    runSearch();
    keyRow_ = kKeyRows + 2;  // row 1 of filters
    keyCol_ = std::max(0, openList);
    if (openList >= 0) {
        Filter targets[] = {Filter::Mode, Filter::Genre, Filter::Publisher, Filter::Language};
        if (static_cast<size_t>(openList) < sizeof(targets) / sizeof(targets[0])) {
            Filter want = targets[openList];
            bool found = false;
            for (int r = 0; r < 3 && !found; ++r) {
                auto chips = filterRow(r);
                for (size_t c = 0; c < chips.size(); ++c) {
                    if (chips[c] == want) {
                        keyRow_ = kKeyRows + 1 + r;
                        keyCol_ = static_cast<int>(c);
                        pressFilter(want);
                        found = true;
                        break;
                    }
                }
            }
        }
    }
    dirty_ = true;
}

std::vector<std::pair<std::string, PriceInfo>> AppUi::searchResults(size_t max) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::pair<std::string, PriceInfo>> out;
    for (size_t i = 0; i < results_.size() && i < max; ++i) {
        auto p = prices_.find(results_[i].productId);
        out.push_back({results_[i].name, p == prices_.end() ? PriceInfo{} : p->second});
    }
    return out;
}

std::string AppUi::focusDescription() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (tab_ == Tab::GamePass)
        return "Game Pass row " + std::to_string(focusRow_) + " card " +
               std::to_string(focusCol_.empty() ? 0 : focusCol_[static_cast<size_t>(focusRow_)]);
    if (tab_ == Tab::Library) {
        const LibraryLayout& L = libraryLayout();
        int f = gridFocus_;
        if (f >= 0 && f < static_cast<int>(L.rowOf.size()))
            return "My games tile " + std::to_string(f) + " (row " + std::to_string(L.rowOf[static_cast<size_t>(f)]) + ")";
        return "My games tile " + std::to_string(f);
    }
    return "consoles";
}

void AppUi::showTab(Tab t) {
    std::lock_guard<std::mutex> lock(mutex_);
    tab_ = t;
    searching_ = false;
    dirty_ = true;
}

Tab AppUi::tab() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return tab_;
}

MasterTab AppUi::masterTab() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return masterTab_;
}

void AppUi::setMasterTab(MasterTab mt) {
    std::lock_guard<std::mutex> lock(mutex_);
    masterTab_ = mt;
    masterTabUserPicked_ = true;
    if (mt == MasterTab::GeForceNow && tab_ == Tab::Consoles) tab_ = Tab::GamePass;
    searching_ = false;
    rebuild(false, true);
    dirty_ = true;
}

void AppUi::openLoft(const std::string& profilePath) {
    std::function<void()> nudge;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        openLoftLocked(profilePath, nudge);
    }
    if (nudge) nudge();
}

std::string AppUi::resolvedLoftProfilePathLocked() const {
    if (!loftProfilePathOverride_.empty()) return loftProfilePathOverride_;
    if (platform::dataDir().empty()) return "";
    if (onlineLoft_ && !loftXuid_.empty())
        return platform::dataDir() + "/loft_profiles/" + loftXuid_ + ".json";
    return platform::dataDir() + "/loft_profile.json";
}

std::string AppUi::activeUsageLabelLocked() const {
    switch (screen_) {
    case Screen::Streaming: return "Streaming";
    case Screen::Loft:
        if (loft_ && loft_->mode() == xc::loft::LoftScreen::Mode::UnoGame) return "Loft (UNO)";
        if (loft_ && loft_->mode() == xc::loft::LoftScreen::Mode::PokerGame) return "Loft (Poker)";
        if (loft_ && loft_->mode() == xc::loft::LoftScreen::Mode::KartGame) return "Loft (Kart)";
        if (loft_ && loft_->mode() == xc::loft::LoftScreen::Mode::MiniConsoleMenu) return "Loft (Minigames)";
        return "Loft";
    case Screen::Home:
    case Screen::Details:
    case Screen::Settings:
    case Screen::Launching:
        return "Menus";
    default:
        return "PSBox";
    }
}

bool AppUi::isActiveUsageScreen(Screen s) {
    switch (s) {
    case Screen::Home:
    case Screen::Details:
    case Screen::Settings:
    case Screen::Launching:
    case Screen::Streaming:
    case Screen::Loft:
    case Screen::AccountCenter:
        return true;
    case Screen::Splash:
    case Screen::SignIn:
    case Screen::Onboarding:
    case Screen::Error:
    case Screen::Updating:
        return false;
    }
    return false;
}

void AppUi::syncActiveBaseFromWalletLocked(const xc::loft::LoftWallet& wallet) {
    activeBasePlaySeconds_ = wallet.totalPlaySeconds;
    activeBaseGoldRemainder_ = wallet.activeGoldRemainderSeconds;
    activeBasePassiveDate_ = wallet.passiveGoldUtcDate;
    activeBasePassiveToday_ = wallet.passiveGoldEarnedToday;
    activeProfileBaseLoaded_ = true;
}

int AppUi::recordActiveUsageMsLocked(uint64_t elapsedMs) {
    if (!settings_.loftEnabled) return 0;
    const bool inKart = screen_ == Screen::Loft && loft_ && loft_->mode() == xc::loft::LoftScreen::Mode::KartGame;
    // Keep fractional seconds separate so switching modes cannot turn kart time into Gold.
    auto accumulateSeconds = [](uint64_t& remainderMs, uint64_t deltaMs) {
        remainderMs += deltaMs % 1000;
        const uint64_t seconds = deltaMs / 1000 + remainderMs / 1000;
        remainderMs %= 1000;
        return static_cast<int>(std::min<uint64_t>(seconds, std::numeric_limits<int>::max()));
    };
    const int wholeSec = accumulateSeconds(activeAccumMs_, elapsedMs);
    const std::string todayUtc = passiveUtcDateOverride_.empty()
        ? xc::loft::LoftMap::currentUtcDateString()
        : passiveUtcDateOverride_;
    const std::string label = activeUsageLabelLocked();

    if (loft_ && loft_->isOpened()) {
        const auto& w = loft_->map().wallet();
        const bool cappedNow = !onlineLoft_ && w.passiveGoldUtcDate == todayUtc &&
                               w.passiveGoldEarnedToday >= xc::loft::kPassiveDailyGoldCap;
        if (cappedNow) goldEligibleAccumMs_ = 0;
        const int eligibleSec = (onlineLoft_ || inKart || cappedNow)
            ? 0
            : accumulateSeconds(goldEligibleAccumMs_, elapsedMs);
        if (wholeSec == 0 && eligibleSec == 0) return 0;

        int earnedGold = 0;
        loft_->map().recordActiveUsageSeconds(wholeSec, eligibleSec, label, &earnedGold, todayUtc);
        if (loft_->map().wallet().passiveGoldEarnedToday >= xc::loft::kPassiveDailyGoldCap) {
            goldEligibleAccumMs_ = 0;
        }
        syncActiveBaseFromWalletLocked(loft_->map().wallet());
        if (earnedGold > 0) {
            loft_->saveProfile();
            dirty_ = true;
        }
        return earnedGold;
    }

    const std::string path = resolvedLoftProfilePathLocked();
    if (!activeProfileBaseLoaded_ && !path.empty()) {
        xc::loft::LoftMap probe;
        probe.loadFromFile(path);
        syncActiveBaseFromWalletLocked(probe.wallet());
    }
    if (activeProfileBaseLoaded_ && activeBasePassiveDate_ != todayUtc) {
        if (activeBasePassiveToday_ >= xc::loft::kPassiveDailyGoldCap) {
            activeBaseGoldRemainder_ = 0;
        }
        activeBasePassiveDate_ = todayUtc;
        activeBasePassiveToday_ = 0;
    }
    const bool cappedOutsideLoft = !onlineLoft_ && activeProfileBaseLoaded_ &&
                                   activeBasePassiveDate_ == todayUtc &&
                                   activeBasePassiveToday_ >= xc::loft::kPassiveDailyGoldCap;
    if (cappedOutsideLoft) {
        goldEligibleAccumMs_ = 0;
        pendingGoldEligibleSeconds_ = 0;
        activeBaseGoldRemainder_ = 0;
    }
    const int eligibleSec = (onlineLoft_ || inKart || cappedOutsideLoft)
        ? 0
        : accumulateSeconds(goldEligibleAccumMs_, elapsedMs);
    if (wholeSec == 0 && eligibleSec == 0) return 0;

    pendingActiveSeconds_ += std::min(wholeSec, std::numeric_limits<int>::max() - pendingActiveSeconds_);
    pendingGoldEligibleSeconds_ += std::min(eligibleSec, std::numeric_limits<int>::max() - pendingGoldEligibleSeconds_);
    pendingActivityLabel_ = label;
    if (path.empty()) return 0;

    if (!cappedOutsideLoft &&
        pendingGoldEligibleSeconds_ >= xc::loft::kPassiveGoldIntervalSeconds - activeBaseGoldRemainder_) {
        xc::loft::LoftMap diskMap;
        if (!diskMap.loadFromFile(path)) {
            diskMap.resetDefault();
            if (!gamertag_.empty()) diskMap.wallet().gamertag = gamertag_;
        }
        int earnedGold = 0;
        diskMap.recordActiveUsageSeconds(pendingActiveSeconds_, pendingGoldEligibleSeconds_, label, &earnedGold, todayUtc);
        diskMap.saveToFile(path);
        syncActiveBaseFromWalletLocked(diskMap.wallet());
        if (activeBasePassiveToday_ >= xc::loft::kPassiveDailyGoldCap) {
            goldEligibleAccumMs_ = 0;
        }
        pendingActiveSeconds_ = 0;
        pendingGoldEligibleSeconds_ = 0;
        pendingActivityLabel_.clear();
        if (earnedGold > 0) dirty_ = true;
        return earnedGold;
    }
    return 0;
}

void AppUi::flushActiveUsageLocked() {
    activeLastTickMs_ = 0;
    if (loft_ && loft_->isOpened()) {
        loft_->saveProfile();
        syncActiveBaseFromWalletLocked(loft_->map().wallet());
        return;
    }
    if (pendingActiveSeconds_ == 0 && pendingGoldEligibleSeconds_ == 0) return;
    const std::string path = resolvedLoftProfilePathLocked();
    if (path.empty()) return;

    const std::string todayUtc = passiveUtcDateOverride_.empty()
        ? xc::loft::LoftMap::currentUtcDateString()
        : passiveUtcDateOverride_;
    xc::loft::LoftMap diskMap;
    if (!diskMap.loadFromFile(path)) {
        diskMap.resetDefault();
        if (!gamertag_.empty()) diskMap.wallet().gamertag = gamertag_;
    }
    diskMap.recordActiveUsageSeconds(
        pendingActiveSeconds_, pendingGoldEligibleSeconds_,
        pendingActivityLabel_.empty() ? std::string("Menus") : pendingActivityLabel_,
        nullptr, todayUtc);
    diskMap.saveToFile(path);
    syncActiveBaseFromWalletLocked(diskMap.wallet());
    pendingActiveSeconds_ = 0;
    pendingGoldEligibleSeconds_ = 0;
    pendingActivityLabel_.clear();
}

int AppUi::stepActiveUsage(uint64_t nowMs, bool hasFocus, bool suspended, uint64_t restThresholdMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasFocus || suspended || !isActiveUsageScreen(screen_) || nowMs == 0) {
        activeLastTickMs_ = 0;
        return 0;
    }
    if (activeLastTickMs_ == 0 || nowMs <= activeLastTickMs_) {
        activeLastTickMs_ = nowMs;
        return 0;
    }
    uint64_t deltaMs = nowMs - activeLastTickMs_;
    activeLastTickMs_ = nowMs;
    if (restThresholdMs > 0 && deltaMs > restThresholdMs) {
        return 0;
    }
    if (deltaMs > 1000) {
        deltaMs = 1000;
    }
    return recordActiveUsageMsLocked(deltaMs);
}

int AppUi::recordActiveUsageMs(uint64_t elapsedMs, bool hasFocus, bool suspended) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasFocus || suspended || !isActiveUsageScreen(screen_) || elapsedMs == 0) {
        activeLastTickMs_ = 0;
        return 0;
    }
    return recordActiveUsageMsLocked(elapsedMs);
}

void AppUi::resetActiveUsageAnchor() {
    std::lock_guard<std::mutex> lock(mutex_);
    activeLastTickMs_ = 0;
}

void AppUi::flushActiveUsage() {
    std::lock_guard<std::mutex> lock(mutex_);
    flushActiveUsageLocked();
}

void AppUi::setLoftProfilePath(const std::string& profilePath) {
    std::lock_guard<std::mutex> lock(mutex_);
    loftProfilePathOverride_ = profilePath;
    resetLoftUsageLocked();
}

void AppUi::setPassiveGoldUtcDateForTesting(std::string utcDate) {
    std::lock_guard<std::mutex> lock(mutex_);
    passiveUtcDateOverride_ = std::move(utcDate);
}

void AppUi::resetLoftUsageLocked() {
    launchingAvatarReady_ = false;
    activeBasePlaySeconds_ = 0;
    activeBaseGoldRemainder_ = 0;
    activeBasePassiveDate_.clear();
    activeBasePassiveToday_ = 0;
    activeProfileBaseLoaded_ = false;
    pendingActiveSeconds_ = 0;
    pendingGoldEligibleSeconds_ = 0;
    pendingActivityLabel_.clear();
    activeAccumMs_ = 0;
    goldEligibleAccumMs_ = 0;
    activeLastTickMs_ = 0;
}

std::string AppUi::loftProfilePath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return resolvedLoftProfilePathLocked();
}

int AppUi::activeUsageSecondsCachedLocked() const {
    if (loft_ && loft_->isOpened()) {
        return loft_->map().wallet().totalPlaySeconds;
    }
    const int baseSec = activeProfileBaseLoaded_ ? activeBasePlaySeconds_ : 0;
    return baseSec + std::min(pendingActiveSeconds_, std::numeric_limits<int>::max() - baseSec);
}

int AppUi::activeUsageTotalSeconds() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (loft_ && loft_->isOpened()) {
        return loft_->map().wallet().totalPlaySeconds;
    }
    int baseSec = activeBasePlaySeconds_;
    if (!activeProfileBaseLoaded_) {
        const std::string path = resolvedLoftProfilePathLocked();
        if (!path.empty()) {
            xc::loft::LoftMap probe;
            if (probe.loadFromFile(path)) baseSec = probe.wallet().totalPlaySeconds;
        }
    }
    return baseSec + std::min(pendingActiveSeconds_, std::numeric_limits<int>::max() - baseSec);
}

void AppUi::bindLoftWriterLocked() {
    if (!loft_) return;
    // The copied transport has no UI capture and is safe to run away from the frame loop.
    loft_->kartSettlementWriter = loftWriter_;
    // Lock invariant: acceptKartSettlementSnapshot and onlineWriter execute on the UI thread
    // while AppUi::mutex_ is held across the LoftScreen frame/input/close call. Do NOT unlock
    // mutex_ mid-LoftScreen frame (that would race with worker_stream.cpp calling
    // leaveLoftIfOpenLocked()); loftWriter_ (sendEdit) must remain AppUi-free instead.
    loft_->acceptKartSettlementSnapshot = [this](const json::Value& snapshot) {
        if (snapshot["xuid"].str() != loftSnapshot_["xuid"].str() ||
            snapshot["revision"].asInt() < loftSnapshot_["revision"].asInt() ||
            (snapshot["goldLedgerVersion"].isNumber() && loftSnapshot_["goldLedgerVersion"].isNumber() &&
             snapshot["goldLedgerVersion"].asInt() < loftSnapshot_["goldLedgerVersion"].asInt())) return false;
        loftSnapshot_ = snapshot;
        launchingAvatarReady_ = false;
        dirty_ = true;
        return true;
    };
    loft_->onUnoReward = [this] { if (loftPresenceNudge_) loftPresenceNudge_(); };
    loft_->onlineWriter = [this](json::Value edit) {
        if (!loftWriter_) return json::Value{};
        auto reply = loftWriter_(std::move(edit));
        if (reply.has("revision")) {
            loftSnapshot_ = reply;
            launchingAvatarReady_ = false;
            dirty_ = true;
        }
        return reply;
    };
}

void AppUi::setOnlineLoftSnapshot(json::Value snapshot, LoftWriter writer) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!settings_.loftEnabled) return;
    const std::string incoming = snapshot["xuid"].str();
    if (incoming.rfind("gfn-", 0) == 0) {
        if (accountStatus_.xboxConnected || !accountStatus_.gfnConnected || accountStatus_.gfnNeedsReauth ||
            incoming != xc::app::loftGfnAccountId(accountStatus_.gfnUserId)) return;
        if (loftXuid_.empty()) {
            if (loft_ && loft_->isOpened()) closeLoftLocked();
            resetLoftUsageLocked();
            loftXuid_ = incoming;
        }
    } else if (!snapshot.isNull() && accountStatus_.gfnConnected && !accountStatus_.xboxConnected) {
        return;
    }
    if (!snapshot.isNull() && !loftXuid_.empty() && snapshot["xuid"].str() != loftXuid_) return;
    if (!snapshot.isNull() && snapshot["xuid"].str() == loftSnapshot_["xuid"].str()) {
        if (snapshot["revision"].asInt() < loftSnapshot_["revision"].asInt()) return;
        if (snapshot["goldLedgerVersion"].isNumber() && loftSnapshot_["goldLedgerVersion"].isNumber() &&
            snapshot["goldLedgerVersion"].asInt() < loftSnapshot_["goldLedgerVersion"].asInt()) return;
    }
    loftWriter_ = std::move(writer);
    bindLoftWriterLocked();
    onlineLoft_ = true;
    loftSnapshot_ = std::move(snapshot);
    launchingAvatarReady_ = false;
    if (loft_ && loft_->isOpened()) {
        const bool liveCheckout = loftSnapshot_["stripeLiveCheckout"].asBool();
        loft_->tcgUi().setSupportCheckoutEnabled(
            loftWriter_ && (liveCheckout || loftSnapshot_["stripeTestCheckout"].asBool()),
            liveCheckout, liveCheckout && loftSnapshot_["stripeLivePilot"].asBool());
        {
            std::unordered_map<std::string, double> rates;
            const auto& fx = loftSnapshot_["supportFx"]["rates"];
            if (fx.isObject()) {
                for (const auto& [k, v] : fx.members()) {
                    const double r = v.asNumber(0.0);
                    if (r > 0.0001) rates[k] = r;
                }
            }
            loft_->tcgUi().setSupportFxRates(rates, settings_.loginCountry);
        }
        loft_->applyOnlineSnapshot(loftSnapshot_);
    }
    dirty_ = true;
}

int AppUi::activeUsageGold() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (onlineLoft_) return static_cast<int>(loftSnapshot_["gold"].asInt());
    if (loft_ && loft_->isOpened()) {
        return loft_->map().wallet().gold;
    }
    const std::string path = resolvedLoftProfilePathLocked();
    if (!path.empty()) {
        xc::loft::LoftMap probe;
        if (probe.loadFromFile(path)) return probe.wallet().gold;
    }
    return xc::loft::LoftWallet{}.gold;
}

void AppUi::setLoftPresenceNudge(std::function<void()> nudge) {
    std::lock_guard<std::mutex> lock(mutex_);
    loftPresenceNudge_ = std::move(nudge);
}

void AppUi::notifyLoftSupportBrowserResult(bool opened) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (loft_ && loft_->isOpened()) {
        loft_->tcgUi().notifySupportBrowserResult(opened);
        dirty_ = true;
    }
}

bool AppUi::loftEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_.loftEnabled;
}

void AppUi::setLoftEnabledLocked(bool enabled) {
    if (settings_.loftEnabled == enabled) return;
    settings_.loftEnabled = enabled;
    if (!enabled) {
        flushActiveUsageLocked();
        if (loft_ && loft_->isOpened()) closeLoftLocked();
        loft_.reset();
        loftSnapshot_ = {};
        loftWriter_ = {};
        onlineLoft_ = false;
        resetLoftUsageLocked();
    }
    dirty_ = true;
}

bool AppUi::canEnterQueueLoft() const {
    return screen_ == Screen::Launching && launchQueued_ && settings_.loftEnabled;
}

void AppUi::enterQueueLoftLocked(std::function<void()>& outNudge) {
    if (!canEnterQueueLoft()) return;
    if (loftTvActive_) {
        screen_ = Screen::Loft;
        dirty_ = true;
    } else {
        openLoftLocked("", outNudge);
    }
    loftDuringLaunch_ = true;
    lastLoftTvFrame_ = 0;
    if (loft_) loft_->setLaunchWaitingOnTv(true);
}

void AppUi::openLoftLocked(const std::string& profilePath, std::function<void()>& outNudge) {
    if (!settings_.loftEnabled) return;
    if (returnFromLoftTvLocked()) return;
    leaveLoftIfOpenLocked();
    if (!loft_) {
        loft_ = std::make_unique<xc::loft::LoftScreen>(fonts_);
        loft_->setCompact43(compact43_);
        loft_->setDualScreen(dualScreen_);
    }
    const std::string path = !profilePath.empty() ? profilePath : resolvedLoftProfilePathLocked();
    if (onlineLoft_ && profilePath.empty() && !loftXuid_.empty() && !path.empty() &&
        !platform::dataDir().empty() && !fs::exists(path)) {
        const std::string legacyPath = platform::dataDir() + "/loft_profile.json";
        if (fs::exists(legacyPath)) {
            xc::loft::LoftMap legacy;
            if (legacy.loadFromFile(legacyPath)) {
                xc::loft::LoftMap seeded;
                seeded.kartStyle() = legacy.kartStyle();
                seeded.trophyShowcase() = legacy.trophyShowcase();
                seeded.wallet().totalPlaySeconds = legacy.wallet().totalPlaySeconds;
                seeded.wallet().p2pRoomCode = legacy.wallet().p2pRoomCode;
                seeded.tcgProfile().wins = legacy.tcgProfile().wins;
                seeded.tcgProfile().losses = legacy.tcgProfile().losses;
                seeded.saveToFile(path);
            }
        }
    }
    const std::string initialTag = effectiveLoftDisplayNameLocked();
    loft_->open(path, initialTag, onlineLoft_);
    if (onlineLoft_) {
        if (loftSnapshot_.isNull() && loftPresenceNudge_) {
            outNudge = loftPresenceNudge_;
        }
        bindLoftWriterLocked();
        const bool liveCheckout = loftSnapshot_["stripeLiveCheckout"].asBool();
        loft_->tcgUi().setSupportCheckoutEnabled(
            loftWriter_ && (liveCheckout || loftSnapshot_["stripeTestCheckout"].asBool()),
            liveCheckout, liveCheckout && loftSnapshot_["stripeLivePilot"].asBool());
        {
            std::unordered_map<std::string, double> rates;
            const auto& fx = loftSnapshot_["supportFx"]["rates"];
            if (fx.isObject()) {
                for (const auto& [k, v] : fx.members()) {
                    const double r = v.asNumber(0.0);
                    if (r > 0.0001) rates[k] = r;
                }
            }
            loft_->tcgUi().setSupportFxRates(rates, settings_.loginCountry);
        }
        loft_->applyOnlineSnapshot(loftSnapshot_);
    }
    if (pendingActiveSeconds_ > 0 || pendingGoldEligibleSeconds_ > 0) {
        const std::string todayUtc = passiveUtcDateOverride_.empty()
            ? xc::loft::LoftMap::currentUtcDateString()
            : passiveUtcDateOverride_;
        int earned = 0;
        loft_->map().recordActiveUsageSeconds(
            pendingActiveSeconds_, pendingGoldEligibleSeconds_,
            pendingActivityLabel_.empty() ? std::string("Menus") : pendingActivityLabel_,
            &earned, todayUtc);
        pendingActiveSeconds_ = 0;
        pendingGoldEligibleSeconds_ = 0;
        pendingActivityLabel_.clear();
        if (earned > 0) {
            loft_->saveProfile();
        }
    }
    syncActiveBaseFromWalletLocked(loft_->map().wallet());
    searching_ = false;
    searchOnKeys_ = false;
    filterList_ = -1;
    releaseOnboardingResourcesLocked();
    screen_ = Screen::Loft;
    dirty_ = true;
}

void AppUi::leaveLoftIfOpenLocked() {
    loftTvActive_ = false;
    loftDuringLaunch_ = false;
    queuedLoftFadeStart_ = 0;
    lastLoftTvFrame_ = 0;
    if (loft_) loft_->setLaunchWaitingOnTv(false);
    if (loft_ && loft_->isOpened()) {
        loft_->saveProfile();
        loft_->close();
        launchingAvatarReady_ = false;
        syncActiveBaseFromWalletLocked(loft_->map().wallet());
        pendingActiveSeconds_ = 0;
        pendingGoldEligibleSeconds_ = 0;
        pendingActivityLabel_.clear();
    }
}

void AppUi::closeLoft() {
    std::lock_guard<std::mutex> lock(mutex_);
    closeLoftLocked();
}

bool AppUi::returnFromLoftTvLocked() {
    if (!loftTvActive_) return false;
    loftTvActive_ = false;
    loftDuringLaunch_ = false;
    queuedLoftFadeStart_ = 0;
    lastLoftTvFrame_ = 0;
    if (loft_) loft_->setLaunchWaitingOnTv(false);
    launchQueued_ = false;
    searching_ = false;
    searchOnKeys_ = false;
    filterList_ = -1;
    releaseOnboardingResourcesLocked();
    screen_ = Screen::Loft;
    dirty_ = true;
    return true;
}

void AppUi::finishLoftInputLocked() {
    if (loft_->takeHostTvRequest()) {
        if (loftDuringLaunch_) {
            if (loftTvActive_) {
                loftDuringLaunch_ = false;
                queuedLoftFadeStart_ = 0;
                lastLoftTvFrame_ = 0;
                loft_->setLaunchWaitingOnTv(false);
                screen_ = Screen::Launching;
                dirty_ = true;
            } else {
                closeLoftLocked();
            }
        } else {
            loftTvActive_ = true;
            screen_ = Screen::Home;
            dirty_ = true;
        }
    } else if (loft_->wantsClose()) {
        closeLoftLocked();
    }
}

void AppUi::closeLoftLocked() {
    const bool resumeLaunch = loftDuringLaunch_;
    leaveLoftIfOpenLocked();
    screen_ = resumeLaunch ? Screen::Launching : Screen::Home;
    dirty_ = true;
}

void AppUi::releaseLoftCachesForStreaming() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (loft_) loft_->releaseCachesForStreaming();
}

const char* AppUi::loftDebugModeName() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return loft_ ? loft_->debugModeName() : "none";
}

xc::loft::LoftScreen* AppUi::loftScreen() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!settings_.loftEnabled) return nullptr;
    if (!loft_) {
        loft_ = std::make_unique<xc::loft::LoftScreen>(fonts_);
        loft_->setCompact43(compact43_);
        loft_->setDualScreen(dualScreen_);
    }
    return loft_.get();
}

std::string AppUi::loftObjectActivity() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return screen_ == Screen::Loft && loft_ && loft_->isOpened() ? loft_->objectActivity() : "";
}

bool AppUi::isLoftExploreMode() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return screen_ == Screen::Loft && loft_ && loft_->isOpened() &&
           loft_->mode() == xc::loft::LoftScreen::Mode::Explore;
}

bool AppUi::isLoftInventoryMode() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return screen_ == Screen::Loft && loft_ && loft_->isOpened() &&
           loft_->isInventoryWalkActive();
}

bool AppUi::isLoftTcgMode(bool duelOnly) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return screen_ == Screen::Loft && loft_ && loft_->mode() == xc::loft::LoftScreen::Mode::TcgGame &&
           (!duelOnly || loft_->tcgUi().screen() == xc::loft::tcg::TcgScreen::DuelArena);
}

bool AppUi::isLoftKartMode(bool drivingOnly) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ != Screen::Loft || !loft_ || !loft_->isOpened() ||
        loft_->mode() != loft::LoftScreen::Mode::KartGame) return false;
    const auto& kart = loft_->kartUi();
    return !drivingOnly || (kart.screen() == loft::kart::KartScreen::Racing && !kart.isPaused() &&
                            !kart.engine().isIntro() && !kart.engine().isFinished());
}

media::LoftAudioScene AppUi::loftAudioScene() {
    using media::LoftTrack;
    using Mode = loft::LoftScreen::Mode;
    using loft::kart::KartScreen;
    using loft::kart::TrackId;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!settings_.loftEnabled || screen_ != Screen::Loft || !loft_ || !loft_->isOpened()) return {LoftTrack::None};
    const bool musicOn = loft_->musicEnabled();
    auto maybeMute = [&](media::LoftAudioScene scene) {
        scene.musicEnabled = musicOn;
        return scene;
    };
    switch (loft_->mode()) {
        case Mode::UnoGame: return maybeMute({LoftTrack::Uno, {}, loft_->takeUnoAudioEvents()});
        case Mode::PokerGame: return maybeMute({LoftTrack::Poker, {}, loft_->pokerUi().takeAudioEvents()});
        case Mode::TcgGame: {
            auto& tcg = loft_->tcgUi();
            media::LoftAudioScene scene{LoftTrack::Tcg};
            scene.cards = tcg.takeAudioEvents();
            if (scene.cards.active && tcg.engine().isGameOver())
                scene.track = tcg.engine().winner() == 0 ? LoftTrack::TcgVictory : LoftTrack::TcgDefeat;
            return maybeMute(scene);
        }
        case Mode::KartGame: {
            const auto& kart = loft_->kartUi();
            if (kart.screen() == KartScreen::Podium) return maybeMute({LoftTrack::KartPodium});
            if (kart.screen() == KartScreen::MainMenu || kart.isGarageOpen())
                return maybeMute({LoftTrack::KartMenu});
            media::LoftAudioScene scene{LoftTrack::KartMenu};
            const auto& engine = kart.engine();
            switch (engine.trackId()) {
                case TrackId::CircuitoPsbox: scene.track = LoftTrack::KartPsbox; break;
                case TrackId::PraiaDoSol: scene.track = LoftTrack::KartPalmeiras; break;
                case TrackId::ValeDoPorDoSol: scene.track = LoftTrack::KartCanion; break;
                case TrackId::CircuitoNeon: scene.track = LoftTrack::KartNeon; break;
            }
            if (kart.screen() == KartScreen::Racing && engine.numRacers() > 0) {
                const auto& player = engine.playerKart();
                scene.kart = {
                    .inRace = true,
                    .active = !kart.isPaused() && (engine.isCountdown() || engine.isRacing()) &&
                              player.gapRecoverySec <= 0.0f,
                    .throttle = player.accelerating,
                    .drifting = player.drifting,
                    .boosting = player.boostTimer > 0.0f || player.nitroTimer > 0.0f,
                    .inWater = player.inWater && player.hopOffset < 4.0f,
                    .speed = std::fabs(player.speed) / engine.classMaxRoadSpeed(),
                    .impacts = player.impactSounds,
                    .jumps = player.jumpSounds,
                };
            }
            return maybeMute(scene);
        }
        default: return maybeMute({LoftTrack::Apartment});
    }
}

void AppUi::openShowAllCategoryLocked(const GameTile& tile) {
    // Caller holds mutex_. Opens the virtualized search grid pre-filtered to
    // the full GFN category while leaving Home's focusRow_/focusCol_/rowScroll_/rowY_
    // untouched so Back returns to the exact shelf and card.
    query_.clear();
    filterFree_ = false;
    filterCheapest_ = false;
    filterMouseKeyboard_ = false;
    filterWishlist_ = false;
    filterGfnOwned_ = false;
    filterPlan_ = 0;
    filterConsole_ = 0;
    filterMode_ = 0;
    filterGenre_.clear();
    filterLanguage_ = 0;
    filterPublisher_ = 0;
    filterProvider_ = 2;  // GeForce NOW
    filterGfnStore_ = 0;
    filterList_ = -1;
    browseCategoryKey_ = tile.showAllCategoryKey;
    if (tile.showAllCategoryKey == "__GFN_F2P__" || tile.showAllCategoryKey == "__GFN_POPULAR__") {
        browseCategoryTitle_ = tile.name;
    } else {
        browseCategoryTitle_ = localizeGenre(tile.showAllCategoryKey);
    }
    if (tile.showAllCategoryKey == "__GFN_F2P__") {
        filterFree_ = true;
    } else if (tile.showAllCategoryKey != "__GFN_POPULAR__") {
        filterGenre_ = tile.showAllCategoryKey;
    }
    searching_ = true;
    searchOnKeys_ = false;
    runSearch();
    dirty_ = true;
}

void AppUi::openDetails(const GameTile& tile) {
    // Caller holds mutex_.
    if (tile.isShowAllTile) {
        openShowAllCategoryLocked(tile);
        return;
    }
    if (!loftTvActive_) leaveLoftIfOpenLocked();
    detail_ = tile;
    gfnDetailHydratedId_.clear();
    detail_.productId = xcloud::normalizeProductId(detail_.productId);
    if (detail_.productId.empty() && !detail_.titleId.empty()) {
        for (const auto* list : {&gamePassPool_, &libraryPool_, &allOwned_, &allPurchasable_}) {
            for (const auto& t : *list) {
                if (!t.productId.empty() && t.titleId == detail_.titleId) {
                    detail_.productId = t.productId;
                    break;
                }
            }
            if (!detail_.productId.empty()) break;
        }
        if (detail_.productId.empty()) {
            for (const auto& row : allRows_) {
                for (const auto& t : row.tiles) {
                    if (!t.productId.empty() && t.titleId == detail_.titleId) {
                        detail_.productId = t.productId;
                        break;
                    }
                }
                if (!detail_.productId.empty()) break;
            }
        }
    }
    gameSettingsOpen_ = false;
    gfnUnownedConfirmOpen_ = false;
    gfnUnownedConfirmFocus_ = 1;
    tester_ = Tester::None;
    detailButtonFocus_ = 0;
    playRect_ = {};
    achRect_ = {};
    claimRect_ = {};
    releaseOnboardingResourcesLocked();
    screen_ = Screen::Details;
    refreshDetail();
    dirty_ = true;
}

void AppUi::refreshDetail() {
    // Caller holds mutex_. Hero art, descriptions, and ownership/catalog flags arrive after the page opened.
    if (screen_ != Screen::Details || (detail_.productId.empty() && detail_.titleId.empty())) return;
    bool changed = false;
    if (!detail_.productId.empty()) {
        std::string norm = xcloud::normalizeProductId(detail_.productId);
        if (norm != detail_.productId) {
            detail_.productId = std::move(norm);
            changed = true;
        }
        auto info = detailInfo_.find(detail_.productId);
        if (info != detailInfo_.end()) {
            if ((detail_.description.empty() || info->second.description.size() > detail_.description.size()) &&
                !info->second.description.empty()) {
                detail_.description = info->second.description;
                changed = true;
            }
            if (detail_.heroUrl.empty() && !info->second.heroUrl.empty()) {
                detail_.heroUrl = info->second.heroUrl;
                changed = true;
            }
            if (detail_.publisher.empty() && !info->second.publisher.empty()) {
                detail_.publisher = info->second.publisher;
                changed = true;
            }
            if (detail_.categories.empty() && !info->second.categories.empty()) {
                detail_.categories = info->second.categories;
                changed = true;
            }
            if (detail_.ratingAge.empty() && !info->second.ratingAge.empty()) {
                detail_.ratingAge = info->second.ratingAge;
                detail_.ratingSystem = info->second.ratingSystem;
                detail_.ratingDescriptors = info->second.ratingDescriptors;
                changed = true;
            }
        }
    }
    bool matchedOwned = false;
    bool matchedAny = false;
    bool firstPlayable = false;
    bool firstPurchasable = false;
    bool anyFreeInStore = false;
    uint8_t resolvedPlan = 0;
    auto take = [&](const GameTile& t, bool isOwnedSource) {
        const std::string& detailPid = detail_.productId;
        const std::string tPid = xcloud::normalizeProductId(t.productId);
        bool match = (!detailPid.empty() && tPid == detailPid) ||
                     (!detail_.titleId.empty() && t.titleId == detail_.titleId && (detailPid.empty() || tPid.empty()));
        if (match) {
            if (detail_.productId.empty() && !tPid.empty()) {
                detail_.productId = tPid;
                changed = true;
            }
            if (detail_.xboxTitleId.empty() && !t.xboxTitleId.empty()) {
                detail_.xboxTitleId = t.xboxTitleId;
                changed = true;
            }
            if (detail_.description.empty() && !t.description.empty()) {
                detail_.description = t.description;
                changed = true;
            } else if (!t.description.empty() && t.description.size() > detail_.description.size()) {
                detail_.description = t.description;
                changed = true;
            }
            if (detail_.heroUrl.empty() && !t.heroUrl.empty()) {
                detail_.heroUrl = t.heroUrl;
                changed = true;
            }
            if (detail_.publisher.empty() && !t.publisher.empty()) {
                detail_.publisher = t.publisher;
                changed = true;
            }
            if (detail_.categories.empty() && !t.categories.empty()) {
                detail_.categories = t.categories;
                changed = true;
            }
            if (detail_.ratingAge.empty() && !t.ratingAge.empty()) {
                detail_.ratingAge = t.ratingAge;
                detail_.ratingSystem = t.ratingSystem;
                detail_.ratingDescriptors = t.ratingDescriptors;
                changed = true;
            }
            if (isOwnedSource) {
                if (detail_.provider == provider::ProviderKind::GeForceNow) {
                    const bool sameStore = t.storePlatform.empty() || detail_.storePlatform.empty() ||
                                           t.storePlatform == detail_.storePlatform ||
                                           (!detail_.titleId.empty() && t.titleId == detail_.titleId);
                    if (sameStore) matchedOwned = true;
                } else {
                    matchedOwned = true;
                }
            }
            if (!matchedAny) {
                matchedAny = true;
                firstPlayable = t.playable;
                firstPurchasable = t.purchasable;
            }
            if (t.freeInStore) anyFreeInStore = true;
            if (resolvedPlan == 0 && t.plan != 0) resolvedPlan = t.plan;
        }
    };
    for (const auto* list : {&allOwned_, &owned_})
        for (const auto& t : *list) take(t, true);
    for (const auto& row : allRows_)
        for (const auto& t : row.tiles) take(t, false);
    for (const auto& row : rows_)
        for (const auto& t : row.tiles) take(t, false);
    for (const auto* list : {&gamePassPool_, &allPurchasable_, &purchasable_, &libraryPool_})
        for (const auto& t : *list) take(t, false);
    if (matchedAny) {
        bool targetPlayable = matchedOwned ? true : firstPlayable;
        bool targetPurchasable = matchedOwned ? false : firstPurchasable;
        if (detail_.provider == provider::ProviderKind::GeForceNow && detail_.storeVariants.size() > 1) {
            for (const auto& sv : detail_.storeVariants) {
                const bool matchVar = (!detail_.titleId.empty() && sv.appId == detail_.titleId) ||
                                      (!detail_.storePlatform.empty() && sv.store == detail_.storePlatform);
                if (matchVar) {
                    const bool manualOwned = !detail_.productId.empty() && gfnOwned_.count(detail_.productId) > 0;
                    targetPurchasable = !sv.freeToPlay && !sv.owned && !manualOwned;
                    break;
                }
            }
        }
        const bool targetFree = anyFreeInStore && !unclaimable_.count(detail_.productId);
        if (detail_.playable != targetPlayable) {
            detail_.playable = targetPlayable;
            changed = true;
        }
        if (detail_.purchasable != targetPurchasable) {
            detail_.purchasable = targetPurchasable;
            changed = true;
        }
        if (detail_.freeInStore != targetFree) {
            detail_.freeInStore = targetFree;
            changed = true;
        }
        if (detail_.plan != resolvedPlan) {
            detail_.plan = resolvedPlan;
            changed = true;
        }
    }
    if (changed) dirty_ = true;
}

void AppUi::showHome(const std::string& toast) {
    std::lock_guard<std::mutex> lock(mutex_);
    pendingSignInSplash_ = false;
    releaseOnboardingResourcesLocked();
    if (!returnFromLoftTvLocked()) {
        leaveLoftIfOpenLocked();
        if (screen_ == Screen::Details) {
            syncHeroToRowsLocked(detail_.productId, detail_.titleId, detail_.heroUrl, detail_.description, detail_.publisher, detail_.categories);
        }
        screen_ = Screen::Home;
    }
    if (!caps_.console && !toast.empty()) {
        toast_ = toast;
        toastUntil_ = 0;  // set on first render
    }
    dirty_ = true;
}

void AppUi::showToastLocked(const std::string& toast) {
    if (!toast.empty()) {
        toast_ = toast;
        toastUntil_ = 0;
        dirty_ = true;
    }
}

void AppUi::showToast(const std::string& toast) {
    std::lock_guard<std::mutex> lock(mutex_);
    showToastLocked(toast);
}

void AppUi::markTileOwned(const std::string& rawProductId, const std::string& titleId) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string productId = xcloud::normalizeProductId(rawProductId);
    if (xcloud::normalizeProductId(detail_.productId) == productId || (!titleId.empty() && detail_.titleId == titleId)) {
        detail_.productId = productId.empty() ? detail_.productId : productId;
        detail_.playable = true;
        detail_.purchasable = false;
        dirty_ = true;
    }
    auto updateTileFlags = [&](GameTile& t) {
        if ((!productId.empty() && t.productId == productId) || (!titleId.empty() && t.titleId == titleId)) {
            t.playable = true;
            t.purchasable = false;
        }
    };
    for (auto& row : rows_) {
        for (auto& t : row.tiles) updateTileFlags(t);
    }
    for (auto& row : allRows_) {
        for (auto& t : row.tiles) updateTileFlags(t);
    }
    for (auto* list : {&gamePassPool_, &libraryPool_, &results_}) {
        for (auto& t : *list) updateTileFlags(t);
    }

    GameTile acquiredTile;
    if ((!productId.empty() && detail_.productId == productId) || (!titleId.empty() && detail_.titleId == titleId)) {
        acquiredTile = detail_;
    }
    for (auto it = allPurchasable_.begin(); it != allPurchasable_.end(); ) {
        if ((!productId.empty() && it->productId == productId) || (!titleId.empty() && it->titleId == titleId)) {
            if (acquiredTile.productId.empty()) acquiredTile = *it;
            it = allPurchasable_.erase(it);
        } else {
            ++it;
        }
    }
    if (acquiredTile.productId.empty()) {
        for (const auto* list : {&results_, &libraryPool_, &gamePassPool_}) {
            for (const auto& t : *list) {
                if ((!productId.empty() && t.productId == productId) || (!titleId.empty() && t.titleId == titleId)) {
                    acquiredTile = t;
                    break;
                }
            }
            if (!acquiredTile.productId.empty()) break;
        }
    }
    if (!acquiredTile.productId.empty()) {
        acquiredTile.playable = true;
        acquiredTile.purchasable = false;
        for (auto it = allOwned_.begin(); it != allOwned_.end(); ++it) {
            if (it->productId == acquiredTile.productId || (!acquiredTile.titleId.empty() && it->titleId == acquiredTile.titleId)) {
                if (acquiredTile.name.empty()) acquiredTile.name = it->name;
                if (acquiredTile.heroUrl.empty()) acquiredTile.heroUrl = it->heroUrl;
                if (acquiredTile.tileUrl.empty()) acquiredTile.tileUrl = it->tileUrl;
                allOwned_.erase(it);
                break;
            }
        }
        allOwned_.insert(allOwned_.begin(), acquiredTile);
        rebuildOwnedIndexLocked();
    }
    if (!productId.empty()) wishlist_.erase(productId);
    rebuild(true);
    dirty_ = true;
}

void AppUi::markUnclaimable(const std::string& rawProductId) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string productId = xcloud::normalizeProductId(rawProductId);
    unclaimable_.insert(productId);
    if (xcloud::normalizeProductId(detail_.productId) == productId) {
        detail_.freeInStore = false;
    }
    auto clearFree = [&](GameTile& t) {
        if (!productId.empty() && t.productId == productId) {
            t.freeInStore = false;
        }
    };
    for (auto& row : rows_) for (auto& t : row.tiles) clearFree(t);
    for (auto& row : allRows_) for (auto& t : row.tiles) clearFree(t);
    for (auto* list : {&owned_, &purchasable_, &allOwned_, &allPurchasable_, &gamePassPool_, &libraryPool_, &results_}) {
        for (auto& t : *list) clearFree(t);
    }
    dirty_ = true;
}

void AppUi::showLaunching(const GameTile& game, const std::string& status) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (loftDuringLaunch_) {
        launching_ = game;
        status_ = status;
        lastLoftTvFrame_ = 0;
        dirty_ = true;
        return;
    }
    if (screen_ != Screen::Launching) launchQueued_ = false;
    if (!loftTvActive_) leaveLoftIfOpenLocked();
    releaseOnboardingResourcesLocked();
    if (screen_ != Screen::Launching) {
        launchingStartMs_ = 0;
        launchingSeed_ = 0;
        launchingAvatarReady_ = false;
    }
    screen_ = Screen::Launching;
    launching_ = game;
    status_ = status;
    dirty_ = true;
}

void AppUi::setLaunchStatus(const std::string& status) {
    std::lock_guard<std::mutex> lock(mutex_);
    launchQueued_ = false;
    status_ = status;
    if (loftDuringLaunch_) lastLoftTvFrame_ = 0;
    dirty_ = true;
}

void AppUi::setLaunchQueueStatus(const std::string& status) {
    std::lock_guard<std::mutex> lock(mutex_);
    launchQueued_ = true;
    status_ = status;
    if (loftDuringLaunch_) lastLoftTvFrame_ = 0;
    dirty_ = true;
}

bool AppUi::isWaitingInLoft() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return loftDuringLaunch_;
}

bool AppUi::beginQueuedLoftFade(uint64_t nowMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    launchQueued_ = false;
    if (!loftDuringLaunch_) return false;
    queuedLoftFadeStart_ = std::max<uint64_t>(1, nowMs);
    dirty_ = true;
    return true;
}

void AppUi::showStreaming() {
    std::lock_guard<std::mutex> lock(mutex_);
    releaseOnboardingResourcesLocked();
    lastLoftTvFrame_ = 0;
    if (loft_) loft_->setLaunchWaitingOnTv(false);
    if (loftTvActive_) {
        loftDuringLaunch_ = false;
        queuedLoftFadeStart_ = 0;
    } else {
        leaveLoftIfOpenLocked();
    }
    screen_ = Screen::Streaming;
}

bool AppUi::isLoftTvActive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return loftTvActive_;
}

void AppUi::showError(const std::string& message, const std::string& url) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!loftTvActive_) leaveLoftIfOpenLocked();
    releaseOnboardingResourcesLocked();
    screen_ = Screen::Error;
    error_ = message;
    errorUrl_ = url;
    errorGame_ = {};
    loading_ = false;
    regionRefused_ = countryPickerOpen_ = false;
    activeLastTickMs_ = 0;
    dirty_ = true;
}

std::string AppUi::errorMessage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

void AppUi::showRegionRefused(const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!loftTvActive_) leaveLoftIfOpenLocked();
    releaseOnboardingResourcesLocked();
    screen_ = Screen::Error;
    error_ = message;
    errorUrl_.clear();
    errorGame_ = {};
    loading_ = false;
    regionRefused_ = true;
    countryPickerOpen_ = false;
    activeLastTickMs_ = 0;
    dirty_ = true;
}

void AppUi::showPlayError(const std::string& message, const GameTile& game, const std::string& url) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!loftTvActive_) leaveLoftIfOpenLocked();
    releaseOnboardingResourcesLocked();
    screen_ = Screen::Error;
    error_ = message;
    errorUrl_ = url;
    errorGame_ = game;
    loading_ = false;
    regionRefused_ = countryPickerOpen_ = false;
    activeLastTickMs_ = 0;
    dirty_ = true;
}

void AppUi::setUpdateState(const std::string& current, const std::string& available, bool checking, const std::string& notes) {
    std::lock_guard<std::mutex> lock(mutex_);
    updateCurrent_ = current;
    updateAvailable_ = available;
    updateChecking_ = checking;
    if (!notes.empty()) {
        updateNotes_ = notes;
        formatUpdateNotes();
    }
    dirty_ = true;
}

void AppUi::setUpdateNotes(const std::string& notes) {
    std::lock_guard<std::mutex> lock(mutex_);
    updateNotes_ = notes;
    formatUpdateNotes();
    dirty_ = true;
}

void AppUi::setSignInCheckState(const SignInCheckState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    signInCheck_ = state;
    dirty_ = true;
}

SignInCheckState AppUi::signInCheckState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return signInCheck_;
}

void AppUi::setNetworkTestState(const NetworkTestState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    networkTest_ = state;
    dirty_ = true;
}

NetworkTestState AppUi::networkTestState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return networkTest_;
}

void AppUi::offerUpdate(const std::string& notes) {
    std::lock_guard<std::mutex> lock(mutex_);
    updatePrompt_ = true;
    showingUpdateNotes_ = false;
    updateNotesScroll_ = 0;
    promptFocus_ = 0;
    if (!notes.empty()) updateNotes_ = notes;
    formatUpdateNotes();
    dirty_ = true;
}

bool AppUi::updateOffered() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return updatePrompt_ && screen_ == Screen::Home;
}

bool AppUi::showingUpdateNotes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return updatePrompt_ && showingUpdateNotes_;
}

void AppUi::showUpdateNotes(bool show) {
    std::lock_guard<std::mutex> lock(mutex_);
    showingUpdateNotes_ = show;
    updateNotesScroll_ = 0;
    if (show) formatUpdateNotes();
    dirty_ = true;
}

void AppUi::showUpdating(const std::string& version) {
    std::lock_guard<std::mutex> lock(mutex_);
    leaveLoftIfOpenLocked();
    releaseOnboardingResourcesLocked();
    screen_ = Screen::Updating;
    updatePrompt_ = false;
    updatingTo_ = version;
    updateStatus_.clear();
    updateFraction_ = -1;
    activeLastTickMs_ = 0;
    dirty_ = true;
}

void AppUi::setUpdateStatus(const std::string& status, float fraction) {
    std::lock_guard<std::mutex> lock(mutex_);
    updateStatus_ = status;
    updateFraction_ = fraction;
    dirty_ = true;
}

void AppUi::setSettings(const SettingsChoice& choice) {
    std::lock_guard<std::mutex> lock(mutex_);
    setLoftEnabledLocked(choice.loftEnabled);
    settings_ = choice;
    fonts_.setScale(app::uiScaleFactor(choice.uiScale));
    gyroMode_ = choice.gyroMode;
    gyroLevel_ = choice.gyroLevel;
    dirty_ = true;
}

void AppUi::setFullscreen(bool on) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (settings_.fullscreen == on) return;
    settings_.fullscreen = on;
    dirty_ = true;
}

SettingsChoice AppUi::settings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_;
}

int AppUi::settingsFocus() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settingsRow_;
}

void AppUi::setWebUrl(const std::string& url) {
    std::lock_guard<std::mutex> lock(mutex_);
    webUrl_ = url;
    dirty_ = true;
}

std::string AppUi::webUrl() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return webUrl_;
}

void AppUi::setCircleConfirms(bool on) {
    std::lock_guard<std::mutex> lock(mutex_);
    circleConfirms_ = on;
    dirty_ = true;
}

bool AppUi::circleConfirms() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return circleConfirms_;
}

void AppUi::setPads(const PadSlots& pads) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool changed = false;
    for (size_t i = 0; i < pads.size(); ++i)
        changed |= pads[i].connected != pads_[i].connected || pads[i].name != pads_[i].name ||
                   pads[i].keyboard != pads_[i].keyboard || pads[i].device != pads_[i].device;
    if (!changed) return;
    pads_ = pads;
    dirty_ = true;
}

bool AppUi::accentColor(Color& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    const GameTile* t = nullptr;
    switch (screen_) {
    case Screen::Details: t = &detail_; break;
    case Screen::Launching:
    case Screen::Streaming: t = &launching_; break;
    case Screen::Home:
        if (searching_) {
            if (!searchOnKeys_ && resultFocus_ >= 0 && resultFocus_ < static_cast<int>(results_.size()))
                t = &results_[static_cast<size_t>(resultFocus_)];
        } else {
            t = tab_ == Tab::Library ? libraryTile(gridFocus_) : tab_ == Tab::GamePass ? focusedTile() : nullptr;
        }
        break;
    default: break;
    }
    if (!t || t->tileUrl.empty()) return false;
    auto it = accents_.find(t->tileUrl);
    if (it == accents_.end()) {
        auto img = images_.get(t->tileUrl, kCard, kCard);  // the card's own, already loaded
        if (!img) return false;
        Color c;
        // No colour in the art (black and white): the Xbox green.
        if (!dominantColor(*img, c)) c = rgba(40, 210, 40);
        it = accents_.emplace(t->tileUrl, c).first;
    }
    out = it->second;
    return true;
}

Screen AppUi::screen() const {
    return screen_.load(std::memory_order_acquire);
}

void AppUi::invalidate() {
    std::lock_guard<std::mutex> lock(mutex_);
    dirty_ = true;
}

void AppUi::setCompact43(bool on) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (compact43_ == on) return;
    compact43_ = on;
    libLayoutValid_ = false;
    if (loft_) loft_->setCompact43(on);
    dirty_ = true;
}

bool AppUi::isFullFrameMinigame() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return screen_ == Screen::Loft && loft_ && loft_->isFullFrameMinigame();
}

void AppUi::fillMinigameJson(json::Value& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ == Screen::Loft && loft_) {
        loft_->fillMinigameJson(out);
    } else {
        out.set("mode", "none");
    }
}

void AppUi::computePlaytimeSummaryLocked(const std::map<std::string, uint64_t>& titlePlaytime,
                                         uint64_t& outTotalSeconds, size_t& outPlayedGames,
                                         std::vector<PlaytimeEntry>* outTopPlayed) const {
    struct CanonTarget {
        std::string key;
        std::string name;
    };
    std::unordered_map<std::string, CanonTarget> lookup;
    lookup.reserve((allOwned_.size() + allPurchasable_.size() + gamePassPool_.size()) * 2);
    auto addTile = [&](const GameTile& tile) {
        const std::string& canon = !tile.productId.empty() ? tile.productId : tile.titleId;
        if (canon.empty()) return;
        auto insertKey = [&](const std::string& id) {
            if (id.empty()) return;
            auto it = lookup.find(id);
            if (it == lookup.end()) {
                lookup.emplace(id, CanonTarget{canon, tile.name});
            } else if (it->second.name.empty() && !tile.name.empty()) {
                it->second.name = tile.name;
            }
        };
        insertKey(tile.productId);
        insertKey(tile.titleId);
    };
    for (const auto& tile : allOwned_) addTile(tile);
    for (const auto& tile : allPurchasable_) addTile(tile);
    for (const auto& tile : gamePassPool_) addTile(tile);
    for (const auto& row : allRows_) {
        for (const auto& tile : row.tiles) addTile(tile);
    }

    std::unordered_map<std::string, PlaytimeEntry> dedup;
    dedup.reserve(titlePlaytime.size());
    for (const auto& [id, sec] : titlePlaytime) {
        if (sec == 0 || id.empty()) continue;
        std::string canonKey = id;
        std::string displayName = id;
        if (auto it = lookup.find(id); it != lookup.end()) {
            canonKey = it->second.key;
            displayName = it->second.name;
        }
        auto& entry = dedup[canonKey];
        if (entry.name.empty() && !displayName.empty()) entry.name = displayName;
        if (sec > entry.seconds) entry.seconds = sec;
    }

    outTotalSeconds = 0;
    outPlayedGames = dedup.size();
    for (const auto& [k, entry] : dedup) {
        (void)k;
        outTotalSeconds += entry.seconds;
    }
    if (outTopPlayed) {
        outTopPlayed->clear();
        outTopPlayed->reserve(dedup.size());
        for (const auto& [k, entry] : dedup) {
            (void)k;
            if (!entry.name.empty() && entry.seconds > 0) {
                outTopPlayed->push_back(entry);
            }
        }
        std::sort(outTopPlayed->begin(), outTopPlayed->end(), [](const PlaytimeEntry& a, const PlaytimeEntry& b) {
            if (a.seconds != b.seconds) return a.seconds > b.seconds;
            return a.name < b.name;
        });
        if (outTopPlayed->size() > 5) outTopPlayed->resize(5);
    }
}

void AppUi::deduplicatedPlaytimeStats(const std::map<std::string, uint64_t>& titlePlaytime,
                                      uint64_t& outTotalSeconds, size_t& outPlayedGames) const {
    std::lock_guard<std::mutex> lock(mutex_);
    computePlaytimeSummaryLocked(titlePlaytime, outTotalSeconds, outPlayedGames, nullptr);
}

void AppUi::fillCompanionJson(json::Value& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    static const char* const kScreens[] = {"splash", "sign-in", "home", "game page", "launching",
                                           "streaming", "error", "settings", "updating", "loft",
                                           "onboarding", "account-center"};
    size_t si = static_cast<size_t>(screen_.load(std::memory_order_relaxed));
    out.set("screen", si < std::size(kScreens) ? kScreens[si] : "home");
    const char* tabName = tab_ == Tab::Library ? "library"
                        : tab_ == Tab::Consoles ? "consoles"
                        : "gamepass";
    out.set("tab", tabName);
    out.set("gamertag", gamertag_);
    out.set("subscription", subscription_);
    out.set("psboxDisplayName", effectiveLoftDisplayNameLocked());
    out.set("xboxConnected", accountStatus_.xboxConnected);
    out.set("gfnConnected", accountStatus_.gfnConnected);
    out.set("gfnTier", accountStatus_.gfnTier);
    out.set("gamePassCount", static_cast<int64_t>(gamePassPool_.size()));
    out.set("ownedCount", static_cast<int64_t>(allOwned_.size()));
    out.set("resultsCount", static_cast<int64_t>(results_.size()));
    out.set("purchasableCount", static_cast<int64_t>(allPurchasable_.size()));
    out.set("favoritesCount", static_cast<int64_t>(favorites_.size()));
    out.set("wishlistCount", static_cast<int64_t>(wishlist_.size()));
    out.set("consolesCount", static_cast<int64_t>(consoles_.size()));
    out.set("consolesKnown", consolesKnown_);
    json::Value consolesArr = json::Value::array();
    for (size_t i = 0; i < consoles_.size() && i < 6; ++i) {
        json::Value co = json::Value::object();
        co.set("name", consoles_[i].name);
        co.set("type", consoles_[i].type);
        co.set("power", consoles_[i].power);
        consolesArr.push(std::move(co));
    }
    out.set("consoles", std::move(consolesArr));
    out.set("loading", loading_);
    out.set("loadingDone", static_cast<int64_t>(loadingDone_));
    out.set("loadingTotal", static_cast<int64_t>(loadingTotal_));
    out.set("cloudTimeRemaining", playtimeRemaining_);
    out.set("cloudTimeMax", playtimeMax_);
    out.set("cloudTimeUnlimited", playtimeUnlimited_);
    out.set("freeTierSessionSeconds", freeTierSessionSeconds_);
    out.set("defaultRegion", defaultRegion_);
    std::vector<std::pair<std::string, int>> rtts;
    rtts.reserve(regionMs_.size());
    for (const auto& [reg, ms] : regionMs_) {
        if (ms >= 0) rtts.emplace_back(reg, ms);
    }
    std::sort(rtts.begin(), rtts.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second < b.second : a.first < b.first;
    });
    json::Value rttObj = json::Value::object();
    for (size_t i = 0; i < rtts.size() && i < 8; ++i) {
        rttObj.set(rtts[i].first, rtts[i].second);
    }
    out.set("regionRtt", std::move(rttObj));
    out.set("networkNatStatus", networkTest_.natStatus);
    out.set("networkTestRunning", networkTest_.running);
    out.set("signInCheckRunning", signInCheck_.running);
    json::Value signInStagesArr = json::Value::array();
    for (const auto& st : signInCheck_.stages) {
        json::Value o = json::Value::object();
        o.set("name", st.name);
        o.set("ok", st.ok);
        o.set("pending", st.pending);
        o.set("detail", st.detail);
        signInStagesArr.push(std::move(o));
    }
    out.set("signInCheckStages", std::move(signInStagesArr));
    out.set("updateCurrent", updateCurrent_);
    out.set("updateAvailable", updateAvailable_);
    out.set("updateChecking", updateChecking_);
    out.set("loftEnabled", settings_.loftEnabled);
    out.set("activeUsageSeconds", activeUsageSecondsCachedLocked());

    uint64_t totalPlaytimeSec = 0;
    size_t playedGames = 0;
    std::vector<PlaytimeEntry> topPlayed;
    computePlaytimeSummaryLocked(settings_.titlePlaytime, totalPlaytimeSec, playedGames, &topPlayed);
    json::Value topPlayedArr = json::Value::array();
    for (const auto& entry : topPlayed) {
        json::Value item = json::Value::object();
        item.set("name", entry.name);
        item.set("seconds", static_cast<int64_t>(entry.seconds));
        topPlayedArr.push(std::move(item));
    }
    out.set("topPlayed", std::move(topPlayedArr));
    out.set("totalPlaytimeSeconds", static_cast<int64_t>(totalPlaytimeSec));
    out.set("playedGamesCount", static_cast<int64_t>(playedGames));

    const GameTile* t = nullptr;
    if (screen_ == Screen::Details) {
        t = &detail_;
    } else if (screen_ == Screen::Launching || screen_ == Screen::Streaming) {
        t = &launching_;
    } else if (screen_ == Screen::Home) {
        t = (tab_ == Tab::Library) ? libraryTile(gridFocus_) : (tab_ == Tab::GamePass ? focusedTile() : nullptr);
    }
    if (t && !t->name.empty()) {
        json::Value g = json::Value::object();
        g.set("name", t->name);
        g.set("productId", xcloud::normalizeProductId(t->productId));
        g.set("titleId", t->titleId);
        g.set("xboxTitleId", t->xboxTitleId);
        if (!t->xboxTitleId.empty()) {
            auto achIt = achievements_.find(t->xboxTitleId);
            if (achIt != achievements_.end()) {
                g.set("achUnlockedCount", achIt->second.unlockedCount);
                g.set("achTotalCount", achIt->second.totalCount);
                g.set("achUnlockedG", achIt->second.unlockedGamerscore);
                g.set("achTotalG", achIt->second.totalGamerscore);
            }
        }
        g.set("publisher", t->publisher);
        g.set("category", t->categories.empty() ? std::string() : t->categories.front());
        if (!t->description.empty()) {
            std::string desc = t->description;
            for (char& ch : desc) {
                if (ch == '\r' || ch == '\n') ch = ' ';
            }
            if (desc.size() > 180) {
                desc.resize(177);
                desc += "...";
            }
            g.set("description", std::move(desc));
        }
        g.set("platform", t->platform);
        g.set("playable", t->playable);
        g.set("freeInStore", t->freeInStore);
        g.set("mouseKeyboard", t->mouseKeyboard);
        g.set("plan", t->plan);
        uint64_t playedSec = 0;
        if (!t->productId.empty()) {
            auto it = settings_.titlePlaytime.find(t->productId);
            if (it != settings_.titlePlaytime.end()) playedSec = it->second;
        }
        if (playedSec == 0 && !t->titleId.empty()) {
            auto it = settings_.titlePlaytime.find(t->titleId);
            if (it != settings_.titlePlaytime.end()) playedSec = it->second;
        }
        g.set("playedSeconds", static_cast<int64_t>(playedSec));
        g.set("favorite", !t->productId.empty() && favorites_.count(t->productId) > 0);
        g.set("wishlist", !t->productId.empty() && wishlist_.count(t->productId) > 0);
        g.set("purchasable", t->purchasable);
        g.set("modes", static_cast<int64_t>(t->modes));
        g.set("ratingAge", t->ratingAge);
        g.set("friendsCount", static_cast<int64_t>(t->friends.size()));
        g.set("queueSeconds", static_cast<int64_t>((!t->titleId.empty() && queueTitle_ == t->titleId) ? queueSeconds_ : -1));
        out.set("focusedGame", std::move(g));
    }
}

bool AppUi::handleMinigameAction(const json::Value& body) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ == Screen::Loft && loft_) {
        bool ok = loft_->handleMinigameAction(body);
        if (ok) dirty_ = true;
        return ok;
    }
    return false;
}

bool AppUi::renderTcgCardPng(const std::string& cardId, bool foil, bool fullArt,
                             int atk, int hp, int maxHp, std::string& outPng) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (loft_) {
        return loft_->renderTcgCardPng(cardId, foil, fullArt, atk, hp, maxHp, outPng);
    }
    return false;
}

void AppUi::setDualScreen(bool on) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (dualScreen_ == on) return;
    dualScreen_ = on;
    if (loft_) loft_->setDualScreen(on);
    dirty_ = true;
}

bool AppUi::wantsSecondaryScreen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return dualScreen_ && screen_ == Screen::Loft && loft_ && loft_->isOpened() &&
           loft_->wantsSecondaryScreen();
}

bool AppUi::needsSecondaryRedraw(uint64_t nowMs) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return dualScreen_ && screen_ == Screen::Loft && loft_ && loft_->isOpened() &&
           loft_->needsSecondaryRedraw(nowMs);
}

void AppUi::renderSecondary(ui::Canvas& canvas, uint64_t nowMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ == Screen::Loft && loft_ && loft_->isOpened()) {
        loft_->renderSecondary(canvas, nowMs);
    }
}

UiEvent AppUi::onSecondaryTouch(const app::shell::TouchEvent& ev) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ == Screen::Loft && loft_ && loft_->isOpened()) {
        if (loft_->handleSecondaryTouch(ev)) {
            dirty_ = true;
            finishLoftInputLocked();
        }
    }
    return {};
}

void AppUi::setCaps(const UiCaps& caps) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (caps == caps_) return;
    caps_ = caps;
    dirty_ = true;
    // A pad without what a row is for came in (or the one with it left): the
    // focus goes to the row after it, and what the row had open closes.
    const auto rows = visibleSettingsRows(caps_, xboxConnectedForUiLocked());
    auto shown = [&](int row) {
        return std::any_of(rows.begin(), rows.end(), [&](const SettingsRowPos& r) { return r.row == row; });
    };
    if (!shown(settingsRow_)) {
        int pos = 0, next = -1;
        for (int i = 0; i < kSettingsCount; ++i)
            if (kSettingsOrder[i] == settingsRow_) pos = i;
        for (int i = pos; i < kSettingsCount && next < 0; ++i)
            if (shown(kSettingsOrder[i])) next = kSettingsOrder[i];
        for (int i = pos; i >= 0 && next < 0; --i)
            if (shown(kSettingsOrder[i])) next = kSettingsOrder[i];
        settingsRow_ = next < 0 ? 0 : next;  // the language row is always there
        dropdownOpen_ = pickerOpen_ = false;
        if (tester_ == Tester::Triggers && !gameSettingsOpen_) tester_ = Tester::None, settings_ = testerBackup_;
    }
    if (tester_ == Tester::Triggers && !caps_.triggerRumble && !caps_.adaptiveTriggers) {
        if (gameSettingsOpen_) settings_ = testerBackup_;
        tester_ = Tester::None;
    }
    testerRow_ = std::min(testerRow_, triggerTesterRows() - 1);
    int gameRows = static_cast<int>(visibleGameSettingsRows(caps_, activeGameHasCustom_, activeGameMouseSupported_).size());
    gameSettingsRow_ = std::min(gameSettingsRow_, gameRows - 1);
}

UiCaps AppUi::caps() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return caps_;
}

const char* AppUi::loginCountryOffText() const {
    return tr(caps_.console ? Str::LoginCountryOff : Str::LoginCountryOffPc);
}

const GameTile* AppUi::focusedTile() const {
    if (focusRow_ < 0 || focusRow_ >= static_cast<int>(rows_.size())) return nullptr;
    const auto& row = rows_[static_cast<size_t>(focusRow_)];
    int col = focusCol_[static_cast<size_t>(focusRow_)];
    if (col < 0 || col >= static_cast<int>(row.tiles.size())) return nullptr;
    return &row.tiles[static_cast<size_t>(col)];
}

void AppUi::retarget() {
    if (focusRow_ < 0 || focusRow_ >= static_cast<int>(rows_.size())) return;
    const GameRow& curRow = rows_[static_cast<size_t>(focusRow_)];

    if (curRow.isGrid) {
        constexpr float kGridShift = static_cast<float>(kRowTop - 170) / static_cast<float>(kRowPitch);
        rowY_.target = static_cast<float>(focusRow_) + kGridShift;

        int gridRow = focusCol_[static_cast<size_t>(focusRow_)] / kLibraryCols;
        rowScroll_[static_cast<size_t>(focusRow_)].target = static_cast<float>(std::max(0, gridRow - 1) * kGridPitchY);
    } else {
        rowY_.target = static_cast<float>(focusRow_);
        const float span = kW - 2 * kMargin - kCard;
        for (size_t r = 0; r < rows_.size(); ++r) {
            if (rows_[r].isGrid) continue;
            float left = static_cast<float>(focusCol_[r] * kCardPitch);
            Anim& a = rowScroll_[r];
            if (left - a.target > span) a.target = left - span;
            if (left < a.target) a.target = left;
        }
    }
}

const AppUi::LibraryLayout& AppUi::libraryLayout() const {
    // Caller holds mutex_. The account's games, then (after headers) the
    // games to buy and the hidden games, all kLibraryCols wide.
    if (libLayoutValid_) return cachedLibLayout_;
    LibraryLayout L;
    L.cols = compact43_ ? 4 : kLibraryCols;
    size_t totalTiles = owned_.size() + purchasable_.size() + hiddenTiles_.size();
    L.rowOf.reserve(totalTiles);
    L.colOf.reserve(totalTiles);
    int y = 0, row = 0, index = 0;
    for (int section = 0; section < 3; ++section) {
        const auto& list = section == 0 ? owned_ : section == 1 ? purchasable_ : hiddenTiles_;
        if (list.empty()) {
            if (section == 0 && masterTab_ == MasterTab::GeForceNow &&
                (!purchasable_.empty() || !hiddenTiles_.empty())) {
                L.headerY[0] = y;
                y += kSectionHeaderH + 12;
            }
            continue;
        }
        if (row > 0 || y > 0) y += 30;
        L.headerY[section] = y;
        y += kSectionHeaderH;
        for (size_t i = 0; i < list.size(); ++i, ++index) {
            int col = static_cast<int>(i) % L.cols;
            if (col == 0) {
                L.rowY.push_back(y + static_cast<int>(i) / L.cols * kGridPitchY);
                L.rowFirst.push_back(index);
                ++row;
            }
            L.rowOf.push_back(row - 1);
            L.colOf.push_back(col);
        }
        y = L.rowY.back() + kGridPitchY;
    }
    cachedLibLayout_ = std::move(L);
    libLayoutValid_ = true;
    return cachedLibLayout_;
}

}  // namespace xc::ui
