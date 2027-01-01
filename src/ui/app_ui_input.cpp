// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstddef>
#include <ctime>
#include "ui/app_ui_internal.h"
#include "app/shell.h"
#include "loft/loft_screen.h"

namespace xc::ui {

UiEvent AppUi::takeLoftSupportEvent(std::unique_lock<std::mutex>& lock) {
    UiEvent event;
    if (!loft_ || !loft_->isOpened()) return event;
    std::string copiedPin;
    if (loft_->tcgUi().consumeClipboardRequest(copiedPin)) {
        event.action = Action::CopyClipboard;
        event.clipboardText = std::move(copiedPin);
        return event;
    }
    if (!loft_->tcgUi().consumeSupportRequest()) return event;
    const bool liveCheckout = loftSnapshot_["stripeLiveCheckout"].asBool();
    const int64_t amountMinor = loft_->tcgUi().supportAmountMinor();
    LoftWriter writer = loftWriter_;
    const bool consoleCheckout = caps_.console || !caps_.openUrl;
    if ((liveCheckout || loftSnapshot_["stripeTestCheckout"].asBool()) && writer) {
        auto request = json::Value::object();
        request.set(liveCheckout ? "stripeLiveCheckout" : "stripeTestCheckout", true);
        request.set("amountMinor", amountMinor);
        lock.unlock();
        json::Value reply;
        try {
            reply = writer(std::move(request));
        } catch (...) {
            lock.lock();
            throw;
        }
        lock.lock();
        if (!loft_ || !loft_->isOpened() || screen_ != Screen::Loft) {
            return event;
        }
        const auto url = reply["checkoutUrl"].str();
        const auto ref = reply["reference"].str();
        const bool isLive = reply["live"].asBool(liveCheckout);
        if (reply["amountMinor"].asInt() == amountMinor &&
            url.starts_with("https://checkout.stripe.com/") && url.find_first_of("\r\n") == std::string::npos &&
            url.find('\0') == std::string::npos) {
            if (consoleCheckout) {
                loft_->tcgUi().showSupportQr(url, false, ref, isLive);
                dirty_ = true;
            } else {
                loft_->tcgUi().showSupportQr(url, true, ref, isLive);
                dirty_ = true;
                event.action = Action::OpenUrl;
                event.url = url;
            }
            return event;
        }
    }
    if (loft_ && loft_->isOpened() && screen_ == Screen::Loft) {
        loft_->tcgUi().showCheckoutUnavailable();
        dirty_ = true;
    }
    return event;
}

void AppUi::moveHomeRowLocked(int nextRow) {
    // Caller holds mutex_.
    if (rows_.empty() || nextRow < 0 || nextRow >= static_cast<int>(rows_.size()) || nextRow == focusRow_) return;
    constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
    constexpr int kGridLeft = (kW - kGridW) / 2;

    const size_t srcIdx = static_cast<size_t>(focusRow_);
    float srcX = 0.0f;
    if (rows_[srcIdx].isGrid) {
        srcX = static_cast<float>(kGridLeft + (focusCol_[srcIdx] % kLibraryCols) * kCardPitch);
    } else {
        const float srcScroll = (srcIdx < rowScroll_.size()) ? rowScroll_[srcIdx].target : 0.0f;
        srcX = static_cast<float>(kMargin + focusCol_[srcIdx] * kCardPitch) - srcScroll;
    }

    const bool movingDown = nextRow > focusRow_;
    focusRow_ = nextRow;
    const size_t dstIdx = static_cast<size_t>(focusRow_);
    const GameRow& dstRow = rows_[dstIdx];
    if (dstRow.tiles.empty()) {
        focusCol_[dstIdx] = 0;
        return;
    }
    const int dstCount = static_cast<int>(dstRow.tiles.size());
    if (dstRow.isGrid) {
        int gridCol = static_cast<int>(std::lround((srcX - static_cast<float>(kGridLeft)) / static_cast<float>(kCardPitch)));
        gridCol = std::clamp(gridCol, 0, kLibraryCols - 1);
        const int target = movingDown
            ? std::min(gridCol, dstCount - 1)
            : std::min(((dstCount - 1) / kLibraryCols) * kLibraryCols + gridCol, dstCount - 1);
        focusCol_[dstIdx] = std::max(0, target);
    } else {
        const float dstScroll = (dstIdx < rowScroll_.size()) ? rowScroll_[dstIdx].target : 0.0f;
        const int dstCol = static_cast<int>(std::lround((srcX - static_cast<float>(kMargin) + dstScroll) / static_cast<float>(kCardPitch)));
        focusCol_[dstIdx] = std::clamp(dstCol, 0, dstCount - 1);
    }
}

void AppUi::handleHome(const NavInput& in, UiEvent& ev, std::function<void()>& outNudge) {
    // Caller holds mutex_.
    if ((in.scrollRows || in.scrollCards) && !(searching_ && searchOnKeys_)) {
        // Smooth scrolling: the rows and cards it moved by since the last
        // pass, one step at a time (the view glides after the focus).
        auto steps = [&](int n, bool vertical) {
            NavInput step;
            step.nowMs = in.nowMs;
            (vertical ? (n > 0 ? step.down : step.up) : (n > 0 ? step.right : step.left)) = true;
            for (int k = 0; k < std::abs(n); ++k) {
                // In the search's results, sideways stops at the row's edge
                // (left of it is the keyboard).
                const int resultCols = compact43_ ? 2 : kResultCols;
                if (searching_ && !vertical && (n < 0 ? resultFocus_ % resultCols == 0
                                                      : (resultFocus_ + 1) % resultCols == 0))
                    break;
                handleHome(step, ev, outNudge);
            }
        };
        if (in.scrollRows) steps(in.scrollRows, true);
        if (in.scrollCards) steps(in.scrollCards, false);
        return;
    }
    // Master Tab switching (L2 / R2): Xbox <-> GeForce NOW <-> Loft (when enabled)
    // Preserve legacy Tab::Library L2/R2 section-jump only when accountStatus_ is uninitialized.
    const bool legacyLibSectionJump = !accountStatusInitialized_ && tab_ == Tab::Library && !searching_;
    if ((in.l2 || in.r2) && !searching_ && !legacyLibSectionJump) {
        const int masterCount = settings_.loftEnabled ? 3 : 2;
        int cur = static_cast<int>(masterTab_);
        int next = (cur + (in.r2 ? 1 : masterCount - 1)) % masterCount;
        if (next == 2) {
            openLoftLocked("", outNudge);
            return;
        }
        masterTab_ = static_cast<MasterTab>(next);
        masterTabUserPicked_ = true;
        if (masterTab_ == MasterTab::GeForceNow && tab_ == Tab::Consoles) tab_ = Tab::GamePass;
        searching_ = false;
        browseCategoryKey_.clear();
        browseCategoryTitle_.clear();
        rebuild(false, true);
        dirty_ = true;
        if (masterTab_ == MasterTab::GeForceNow && accountStatus_.gfnConnected &&
            (gfnLastAutoRefreshMs_ == 0 || (in.nowMs >= gfnLastAutoRefreshMs_ && in.nowMs - gfnLastAutoRefreshMs_ >= 300000))) {
            gfnLastAutoRefreshMs_ = in.nowMs ? in.nowMs : 1;
            ev.action = Action::RefreshGfnLibrary;
        }
        return;
    }
    if (in.l1 || in.r1) {
        // Sub-tabs within active Master Tab:
        //   Xbox: Cloud Gaming (0) <-> Own Games (1) <-> My Consoles (2)
        //   GeForce NOW: Catalog (0) <-> My Library (1)
        const int subCount = (masterTab_ == MasterTab::GeForceNow) ? 2 : 3;
        int cur = static_cast<int>(tab_) % subCount;
        int next = (cur + (in.r1 ? 1 : subCount - 1)) % subCount;
        tab_ = static_cast<Tab>(next);
        searching_ = false;
        browseCategoryKey_.clear();
        browseCategoryTitle_.clear();
        dirty_ = true;
        if (tab_ == Tab::Consoles) ev.action = Action::ConsolesShown;
        return;
    }
    if (in.l3 && !searching_) {
        ev.action = Action::RefreshLibrary;
        return;
    }
    if (in.r3 && !searching_ && !lastHiddenProductId_.empty()) {
        const uint64_t nowMs = in.nowMs ? in.nowMs : platform::nowMs();
        if (nowMs <= lastHiddenUntilMs_) {
            hidden_.erase(lastHiddenProductId_);
            lastHiddenProductId_.clear();
            lastHiddenUntilMs_ = 0;
            toast_ = tr(Str::UnhiddenToast);
            toastUntil_ = 0;
            rebuild(true);
            prefsEvent(ev);
            dirty_ = true;
            return;
        }
    }
    if (in.options) {
        screen_ = Screen::Settings;
        settingsRow_ = 0;
        settingsFromError_ = false;
        settingsCountry_ = settings_.loginCountry;
        dropdownOpen_ = false;
        filterList_ = -1;
        settingsScrollY_ = 0.0f;
        dirty_ = true;
        return;
    }
    if (in.triangle && !searching_ && tab_ != Tab::Consoles) {  // search this tab
        searching_ = true;
        searchOnKeys_ = true;
        query_.clear();
        runSearch();
        dirty_ = true;
        return;
    }
    if (searching_) {
        if (searchOnKeys_) {
            if ((in.back || in.triangle) && filterList_ < 0) {  // close the search (Circle closes an open list first)
                searching_ = false;
                browseCategoryKey_.clear();
                browseCategoryTitle_.clear();
                dirty_ = true;
                return;
            }
            handleSearchKeys(in);
            return;
        }
        const int resultCols = compact43_ ? 2 : kResultCols;
        if (in.back || in.triangle || (in.left && resultFocus_ % resultCols == 0)) {  // back to the keys
            searchOnKeys_ = true;
            dirty_ = true;
            return;
        }
        if (in.square && !query_.empty()) {  // delete without going back to the keys
            utf8PopBack(query_);
            runSearch();
            searchOnKeys_ = results_.empty();
            dirty_ = true;
            return;
        }
        if (moveInGrid(resultFocus_, static_cast<int>(results_.size()), resultCols, in)) {
            resultScroll_.target = gridTarget(resultFocus_, resultCols);
            dirty_ = true;
        }
        if (in.accept && resultFocus_ < static_cast<int>(results_.size()))
            openDetails(results_[static_cast<size_t>(resultFocus_)]);
        return;
    }
    if (!searching_ && isActiveMasterDisconnectedLocked()) {
        if (isActiveMasterConnectingLocked()) return;
        if (in.accept) {
            ev.action = (masterTab_ == MasterTab::GeForceNow) ? Action::SignInGfn : Action::SignInXbox;
        }
        return;
    }
    switch (tab_) {
        case Tab::Consoles: {
            if (consoles_.empty() && !xboxConnectedForUiLocked()) {
                if (in.accept) {
                    accountCenterReturnScreen_ = Screen::Home;
                    screen_ = Screen::AccountCenter;
                    accountCenterFocus_ = 0;
                    accountCenterScrollY_ = 0.0f;
                    dirty_ = true;
                }
                break;
            }
            int n = static_cast<int>(consoles_.size());
            // Search again: Cross with none listed, Triangle otherwise.
            if (consolesKnown_ && ((n == 0 && in.accept) || in.triangle)) {
                if (n == 0) consolesKnown_ = false;  // the spinner while it looks
                ev.action = Action::ConsolesShown;
                dirty_ = true;
                break;
            }
            if (n == 0) break;
            int before = consoleFocus_;
            if (in.right && consoleFocus_ + 1 < n) ++consoleFocus_;
            if (in.left && consoleFocus_ > 0) --consoleFocus_;
            if (consoleFocus_ != before) dirty_ = true;
            if (in.accept) {
                const ConsoleTile& con = consoles_[static_cast<size_t>(consoleFocus_)];
                ev.action = Action::Play;
                ev.game.titleId = con.serverId;
                ev.game.name = con.name.empty() ? "Xbox" : con.name;
                ev.game.homeConsole = true;
            }
            break;
        }
        case Tab::GamePass: {
            if (rows_.empty()) {
                if (!accountStatus_.xboxConnected && !accountStatus_.gfnConnected && !loading_) {
                    if (in.left || in.right) {
                        emptyHomeFocus_ = settings_.loftEnabled ? (1 - emptyHomeFocus_) : 0;
                        dirty_ = true;
                    }
                    if (in.accept) {
                        if (emptyHomeFocus_ == 0 || !settings_.loftEnabled) {
                            accountCenterReturnScreen_ = Screen::Home;
                            screen_ = Screen::AccountCenter;
                            accountCenterFocus_ = 0;
                            accountCenterScrollY_ = 0.0f;
                            dirty_ = true;
                        } else {
                            openLoftLocked("", outNudge);
                        }
                    }
                }
                break;
            }
            int rows = static_cast<int>(rows_.size());
            const GameRow& curRow = rows_[static_cast<size_t>(focusRow_)];
            int& col = focusCol_[static_cast<size_t>(focusRow_)];
            int count = static_cast<int>(curRow.tiles.size());

            if (curRow.isGrid) {
                if (in.up && col < kLibraryCols) {
                    if (focusRow_ > 0) moveHomeRowLocked(focusRow_ - 1);
                } else if (in.down && col + kLibraryCols >= count && col / kLibraryCols == (count - 1) / kLibraryCols) {
                    if (focusRow_ + 1 < rows) moveHomeRowLocked(focusRow_ + 1);
                } else {
                    moveInGrid(col, count, kLibraryCols, in);
                }
            } else {
                if (in.down && focusRow_ + 1 < rows) moveHomeRowLocked(focusRow_ + 1);
                else if (in.up && focusRow_ > 0) moveHomeRowLocked(focusRow_ - 1);
                int& curCol = focusCol_[static_cast<size_t>(focusRow_)];
                const int curCount = static_cast<int>(rows_[static_cast<size_t>(focusRow_)].tiles.size());
                if (in.right && curCol + 1 < curCount) ++curCol;
                if (in.left && curCol > 0) --curCol;
            }
            if (in.up || in.down || in.left || in.right) {
                retarget();
                dirty_ = true;
            }
            if (in.accept && focusedTile()) openDetails(*focusedTile());
            if (in.square && focusedTile() && !focusedTile()->isShowAllTile) toggleHidden(*focusedTile(), ev);
            break;
        }
        case Tab::Library: {
            if (!libraryTile(0)) break;
            const LibraryLayout& L = libraryLayout();
            int count = static_cast<int>(L.rowOf.size());
            int f = std::min(gridFocus_, count - 1), before = f;
            int row = L.rowOf[static_cast<size_t>(f)], col = L.colOf[static_cast<size_t>(f)];
            int rows = static_cast<int>(L.rowY.size());
            auto rowLen = [&](int r) {
                int next = r + 1 < rows ? L.rowFirst[static_cast<size_t>(r + 1)] : count;
                return next - L.rowFirst[static_cast<size_t>(r)];
            };
            if (in.right && f + 1 < count && L.rowOf[static_cast<size_t>(f + 1)] == row) ++f;
            if (in.left && col > 0) --f;
            if (in.down && row + 1 < rows) f = L.rowFirst[static_cast<size_t>(row + 1)] + std::min(col, rowLen(row + 1) - 1);
            if (in.up && row > 0) f = L.rowFirst[static_cast<size_t>(row - 1)] + std::min(col, rowLen(row - 1) - 1);
            if (f != before) {
                gridFocus_ = f;
                int y = L.rowY[static_cast<size_t>(L.rowOf[static_cast<size_t>(f)])];
                gridScroll_.target = static_cast<float>(std::max(0, y - kGridPitchY - 40));
                dirty_ = true;
            }
            if (in.accept && libraryTile(f)) openDetails(*libraryTile(f));
            if (in.square && libraryTile(f)) {
                GameTile t = *libraryTile(f);
                toggleHidden(t, ev);
            }
            if (in.l2 || in.r2) {
                // Jump between sections: the account's games, games to buy,
                // hidden games. L2 goes to the start of this section first.
                int starts[3] = {0, static_cast<int>(owned_.size()),
                                 static_cast<int>(owned_.size() + purchasable_.size())};
                int total = starts[2] + static_cast<int>(hiddenTiles_.size());
                int section = f >= starts[2] ? 2 : f >= starts[1] ? 1 : 0;
                int target = f;
                if (in.r2) {
                    for (int k = section + 1; k < 3; ++k)
                        if (starts[k] < total && (k == 2 ? !hiddenTiles_.empty() : starts[k] < starts[k + 1])) {
                            target = starts[k];
                            break;
                        }
                } else if (f != starts[section]) {
                    target = starts[section];
                } else {
                    for (int k = section - 1; k >= 0; --k)
                        if (starts[k] < starts[k + 1]) {
                            target = starts[k];
                            break;
                        }
                }
                if (target != f) {
                    gridFocus_ = target;
                    int section2 = target >= starts[2] ? 2 : target >= starts[1] ? 1 : 0;
                    gridScroll_.target = static_cast<float>(L.headerY[section2]);  // its heading at the top
                    dirty_ = true;
                }
            }
            if (in.r3) {  // next sort order
                librarySort_ = static_cast<LibrarySort>((static_cast<int>(librarySort_) + 1) %
                                                         static_cast<int>(LibrarySort::Count));
                rebuild(true);  // same place on screen, not back to the top
                prefsEvent(ev);
            }
            break;
        }
    }
}

void AppUi::setMouseCursor(float x, float y, bool visible) {
    std::lock_guard<std::mutex> lock(mutex_);
    mouseCursorX_ = std::clamp(x, 0.0f, 1919.0f);
    mouseCursorY_ = std::clamp(y, 0.0f, 1079.0f);
    mouseCursorVisible_ = visible;
    if (visible) {
        mouseCursorVisibleUntil_ = platform::nowMs() + 3000;
    }
    dirty_ = true;
}

UiEvent AppUi::onMouseMove(float x, float y) {
    std::lock_guard<std::mutex> lock(mutex_);
    UiEvent ev;
    mouseCursorX_ = std::clamp(x, 0.0f, 1919.0f);
    mouseCursorY_ = std::clamp(y, 0.0f, 1079.0f);
    mouseCursorVisible_ = true;
    mouseCursorVisibleUntil_ = platform::nowMs() + 3000;
    if (!hardwareCursor_) {
        dirty_ = true;
    }
    if (screen_ == Screen::Streaming || screen_ == Screen::Splash) {
        return ev;
    }
    if (screen_ == Screen::Loft && !reportOpen_) {
        if (loft_) {
            if (loft_->handlePointer(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)), false, 0)) {
                dirty_ = true;
            }
        }
        return ev;
    }
    if (oskMode_ != OskMode::None) {
        auto hit = [&](const Rect& r) {
            return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
        };
        for (int r = 0; r < kOskCharRows; ++r) {
            for (int col = 0; col < kOskCharCols; ++col) {
                if (hit(oskCharRect(r, col))) {
                    if (oskKeyRow_ != r || oskKeyCol_ != col) {
                        oskKeyRow_ = r;
                        oskKeyCol_ = col;
                        dirty_ = true;
                    }
                    return ev;
                }
            }
        }
        for (int col = 0; col < kOskActionCols; ++col) {
            if (hit(oskActionRect(col))) {
                if (oskKeyRow_ != kOskCharRows || oskKeyCol_ != col) {
                    oskKeyRow_ = kOskCharRows;
                    oskKeyCol_ = col;
                    dirty_ = true;
                }
                return ev;
            }
        }
        return ev;
    }
    if (screen_ == Screen::Onboarding) {
        const float tY = std::clamp(y / static_cast<float>(kH - 1), 0.0f, 1.0f);
        const float splitX = onboardingSplitTopX_ + (onboardingSplitBotX_ - onboardingSplitTopX_) * tY;
        const int targetFocus = (x < splitX) ? 0 : 1;
        if (targetFocus != onboardingFocus_) {
            onboardingFocus_ = targetFocus;
            dirty_ = true;
        }
        return ev;
    }
    if (screen_ == Screen::Home && quitPrompt_) {
        constexpr int kButtonW = 300, kButtonH = 72, kPanelW = 2 * kButtonW + 24 + 112, kPanelH = 250;
        Rect panel{(kW - kPanelW) / 2, (kH - kPanelH) / 2 - 30, kPanelW, kPanelH};
        Rect b0{panel.x + 56, panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        Rect b1{panel.x + 56 + (kButtonW + 24), panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        auto inRect = [&](const Rect& r) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
        if (inRect(b0) && promptFocus_ != 0) {
            promptFocus_ = 0;
            dirty_ = true;
        } else if (inRect(b1) && promptFocus_ != 1) {
            promptFocus_ = 1;
            dirty_ = true;
        }
        return ev;
    }
    if (screen_ == Screen::Home && searching_ && !reportOpen_ && !updatePrompt_ && !quitPrompt_) {
        const int searchMargin = compact43_ ? 264 : kMargin;
        const int kbW = kKeyCols * (kKeyW + kKeyGap) - kKeyGap;
        const int resultsX = compact43_ ? (searchMargin + kbW + 32) : kResultsX;
        const int resultCols = compact43_ ? 2 : kResultCols;
        if (filterList_ >= 0) {
            Filter f = static_cast<Filter>(filterList_);
            int openRow = -1, openCol = -1;
            for (int r = 0; r < 3; ++r) {
                auto chips = filterRow(r);
                for (size_t c = 0; c < chips.size(); ++c) {
                    if (static_cast<int>(chips[c]) == filterList_) {
                        openRow = r;
                        openCol = static_cast<int>(c);
                        break;
                    }
                }
                if (openRow >= 0) break;
            }
            if (openRow >= 0) {
                const int gap = kChipGap, fh = 48;
                const int fy0 = kKeysY + (kKeyRows + 1) * (kKeyH + kKeyGap) + 8;
                const int cols = std::max(3, static_cast<int>(filterRow(openRow).size()));
                const int chipW = (kKeysW - gap * (cols - 1)) / cols;
                int openChipX = searchMargin + openCol * (chipW + gap);
                int openChipY = fy0 + openRow * (fh + 8);
                auto options = filterOptions(f);
                constexpr int kItemH = 54, kVisible = 9;
                int n = static_cast<int>(options.size()), visible = std::min(n, kVisible);
                int listW = std::max(chipW, 460);
                Rect panel{openChipX, std::max(120, openChipY - 10 - (visible * kItemH + 16)), listW, visible * kItemH + 16};
                if (x >= panel.x && x < panel.x + panel.w && y >= panel.y && y < panel.y + panel.h) {
                    for (int k = 0; k < visible; ++k) {
                        Rect item{panel.x + 8, panel.y + 8 + k * kItemH, panel.w - 16, kItemH};
                        if (x >= item.x && x < item.x + item.w && y >= item.y && y < item.y + item.h) {
                            int i = filterListTop_ + k;
                            if (i >= 0 && i < n && filterListIndex_ != i) {
                                filterListIndex_ = i;
                                dirty_ = true;
                            }
                            break;
                        }
                    }
                }
            }
            return ev;
        }

        // Results grid hover: moving the mouse over games exits text-input focus
        // so keyboard shortcuts stop being captured as typed characters.
        if (x >= resultsX && y >= kGridTop - 20 && y < kH - 80) {
            int offset = static_cast<int>(std::lround(resultScroll_.value));
            int firstRow = std::max(0, (kGridTop - 20 - kGridTop + offset - kCard - 40) / kGridPitchY);
            size_t startIdx = static_cast<size_t>(firstRow) * static_cast<size_t>(resultCols);
            for (size_t i = startIdx; i < results_.size(); ++i) {
                int col = static_cast<int>(i) % resultCols;
                int row = static_cast<int>(i) / resultCols;
                int cx = resultsX + col * kCardPitch;
                int cy = kGridTop + row * kGridPitchY - offset;
                if (cy + kCard + 40 < kGridTop - 20) continue;
                if (cy > kH - 80) break;
                if (x >= cx && x < cx + kCard && y >= cy && y < cy + kCard) {
                    if (searchOnKeys_ || resultFocus_ != static_cast<int>(i)) {
                        searchOnKeys_ = false;
                        resultFocus_ = static_cast<int>(i);
                        dirty_ = true;
                    }
                    return ev;
                }
            }
            return ev;
        }

        // Filter chips hover (keyRow_ > kKeyRows, so wantsTextInput() remains false).
        const int gap = kChipGap, fh = 48;
        const int fy0 = kKeysY + (kKeyRows + 1) * (kKeyH + kKeyGap) + 8;
        for (int row = 0; row < 3; ++row) {
            auto chips = filterRow(row);
            if (chips.empty()) continue;
            const int cols = std::max(3, static_cast<int>(chips.size()));
            const int chipW = (kKeysW - gap * (cols - 1)) / cols;
            int fy = fy0 + row * (fh + 8);
            for (size_t k = 0; k < chips.size(); ++k) {
                Rect chip{searchMargin + static_cast<int>(k) * (chipW + gap), fy, chipW, fh};
                if (x >= chip.x && x < chip.x + chip.w && y >= chip.y && y < chip.y + chip.h) {
                    int targetRow = kKeyRows + 1 + row;
                    if (!searchOnKeys_ || keyRow_ != targetRow || keyCol_ != static_cast<int>(k)) {
                        searchOnKeys_ = true;
                        keyRow_ = targetRow;
                        keyCol_ = static_cast<int>(k);
                        dirty_ = true;
                    }
                    return ev;
                }
            }
        }

        // Virtual keyboard hover: only highlight when already focused on keys so
        // moving the pointer across the left panel never hijacks typing mode.
        if (searchOnKeys_) {
            for (int r = 0; r <= kKeyRows; ++r) {
                int n = r == kKeyRows ? 3 : kKeyCols;
                for (int k = 0; k < n; ++k) {
                    int col = r == kKeyRows ? kWideCols[k] : k;
                    int span = r == kKeyRows ? kWideSpan[k] : 1;
                    Rect key{searchMargin + col * (kKeyW + kKeyGap), kKeysY + r * (kKeyH + kKeyGap),
                             span * kKeyW + (span - 1) * kKeyGap, kKeyH};
                    if (x >= key.x && x < key.x + key.w && y >= key.y && y < key.y + key.h) {
                        if (keyRow_ != r || keyCol_ != k) {
                            keyRow_ = r;
                            keyCol_ = k;
                            dirty_ = true;
                        }
                        return ev;
                    }
                }
            }
        }
        return ev;
    }
    if (screen_ == Screen::Home && !searching_ && !reportOpen_ && !updatePrompt_ && !quitPrompt_) {
        if (tab_ == Tab::GamePass && y >= 140 && y < kH - 80) {
            constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
            const int gridLeft = (kW - kGridW) / 2;
            int afterGridOffset = 0;
            for (size_t r = 0; r < rows_.size(); ++r) {
                float rel = static_cast<float>(r) - rowY_.value;
                int rowBaseY = kRowTop + static_cast<int>(std::lround(rel * kRowPitch)) + afterGridOffset;
                const GameRow& row = rows_[r];
                if (row.isGrid) {
                    int offset = static_cast<int>(std::lround(rowScroll_[r].value));
                    int cardY = rowBaseY - offset + 48;
                    for (size_t i = 0; i < row.tiles.size(); ++i) {
                        int c_col = static_cast<int>(i) % kLibraryCols;
                        int c_row = static_cast<int>(i) / kLibraryCols;
                        int cy = cardY + c_row * kGridPitchY;
                        int cx = gridLeft + c_col * kCardPitch;
                        if (x >= cx && x < cx + kCard && y >= cy && y < cy + kCard) {
                            if (focusRow_ != static_cast<int>(r) || focusCol_[r] != static_cast<int>(i)) {
                                focusRow_ = static_cast<int>(r);
                                focusCol_[r] = static_cast<int>(i);
                                retarget();
                                dirty_ = true;
                            }
                            return ev;
                        }
                    }
                    int gridHeight = 48 + ((static_cast<int>(row.tiles.size()) + kLibraryCols - 1) / kLibraryCols) * kGridPitchY;
                    afterGridOffset += gridHeight - offset - kRowPitch;
                } else {
                    int cardY = rowBaseY + 48;
                    int scroll = static_cast<int>(std::lround(rowScroll_[r].value));
                    int firstCol = std::max(0, scroll / kCardPitch - 1);
                    for (size_t col = static_cast<size_t>(firstCol); col < row.tiles.size(); ++col) {
                        int cx = kMargin + static_cast<int>(col) * kCardPitch - scroll;
                        if (cx > kW) break;
                        if (x >= cx && x < cx + kCard && y >= cardY && y < cardY + kCard) {
                            if (focusRow_ != static_cast<int>(r) || focusCol_[r] != static_cast<int>(col)) {
                                focusRow_ = static_cast<int>(r);
                                focusCol_[r] = static_cast<int>(col);
                                retarget();
                                dirty_ = true;
                            }
                            return ev;
                        }
                    }
                }
            }
        } else if (tab_ == Tab::Library && y >= 150 && y < kH - 80) {
            constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
            const int left = (kW - kGridW) / 2;
            const LibraryLayout& L = libraryLayout();
            int offset = static_cast<int>(std::lround(gridScroll_.value));
            for (size_t i = 0; i < L.rowOf.size(); ++i) {
                int cy = kLibraryTop + L.rowY[static_cast<size_t>(L.rowOf[i])] - offset;
                int cx = left + L.colOf[i] * kCardPitch;
                if (x >= cx && x < cx + kCard && y >= cy && y < cy + kCard) {
                    if (gridFocus_ != static_cast<int>(i)) {
                        gridFocus_ = static_cast<int>(i);
                        dirty_ = true;
                    }
                    return ev;
                }
            }
        }
    } else if (screen_ == Screen::Settings) {
        if (dropdownOpen_ || tester_ != Tester::None || pickerOpen_ || countryPickerOpen_ || reportOpen_) {
            return ev;
        }
        const int rowH = settingsRowH(settings_.uiScale);
        const int gap = settingsGap(settings_.uiScale);
        const int groupGap = settingsGroupGap(settings_.uiScale);
        const int clipBottom = settingsClipBottom(settings_.uiScale);
        int curY = kSettingsListTop - static_cast<int>(std::lround(settingsScrollY_));
        for (const auto& [i, groupStart] : visibleSettingsRows(caps_, xboxConnectedForUiLocked())) {
            if (groupStart) curY += groupGap;
            if (x >= kMargin && x < kMargin + kSettingsRowW && y >= curY && y < curY + rowH &&
                y >= kSettingsClipTop && y < clipBottom) {
                if (settingsRow_ != i) {
                    settingsRow_ = i;
                    dirty_ = true;
                }
                return ev;
            }
            curY += rowH + gap;
        }
    } else if (screen_ == Screen::Details) {
        if (gfnUnownedConfirmOpen_) {
            auto inRect = [&](const Rect& r) { return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
            for (int i = 0; i < 2; ++i) {
                if (inRect(gfnUnownedConfirmBtnRects_[i]) && gfnUnownedConfirmFocus_ != i) {
                    gfnUnownedConfirmFocus_ = i;
                    dirty_ = true;
                }
            }
            return ev;
        }
        if (achievementsOpen_ || reportOpen_) {
            return ev;
        }
        if (gameSettingsOpen_) {
            constexpr int kModalW = 1140, kModalH = 960;
            const int kRowH = gameSettingsRowH(settings_.uiScale);
            constexpr int kGap = 4, kGroupGap = 7;
            const auto rows = visibleGameSettingsRows(caps_, activeGameHasCustom_, activeGameMouseSupported_);
            const auto most = visibleGameSettingsRows(caps_, true, activeGameMouseSupported_), all = visibleGameSettingsRows(UiCaps{}, true, true);
            auto groups = [](const std::vector<SettingsRowPos>& v) {
                return static_cast<int>(std::count_if(v.begin(), v.end(), [](const SettingsRowPos& r) { return r.groupStart; }));
            };
            const int modalH = settings_.uiScale > 0
                ? std::min(970, 112 + static_cast<int>(most.size()) * (kRowH + kGap) + groups(most) * kGroupGap)
                : (kModalH - static_cast<int>(all.size() - most.size()) * (kRowH + kGap) - (groups(all) - groups(most)) * kGroupGap);
            Rect panel{(kW - kModalW) / 2, (kH - modalH) / 2, kModalW, modalH};
            int curY = panel.y + 92;
            for (int pos = 0; pos < static_cast<int>(rows.size()); ++pos) {
                if (rows[static_cast<size_t>(pos)].groupStart) curY += kGroupGap;
                Rect r{panel.x + 50, curY, panel.w - 100, kRowH};
                if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                    if (gameSettingsRow_ != pos) {
                        gameSettingsRow_ = pos;
                        dirty_ = true;
                    }
                    return ev;
                }
                curY += kRowH + kGap;
            }
            return ev;
        }
        auto inRect = [&](const Rect& r) {
            return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
        };
        Rect play = playRect_.w > 0 ? playRect_ : Rect{kMargin, 620, 300, 76};
        const bool isGfnDetail = (detail_.provider == provider::ProviderKind::GeForceNow);
        const bool hasAchievements = !isGfnDetail && !detail_.xboxTitleId.empty();
        const bool hasMultiStore = isGfnDetail && detail_.storeVariants.size() > 1;
        const int favFocusIdx = (hasAchievements || hasMultiStore) ? 2 : 1;
        const int setFocusIdx = favFocusIdx + 1;
        if (inRect(play) || inRect(claimRect_)) {
            if (detailButtonFocus_ != 0) { detailButtonFocus_ = 0; dirty_ = true; }
        } else if (hasMultiStore && inRect(detailStoreRect_)) {
            if (detailButtonFocus_ != 1) { detailButtonFocus_ = 1; dirty_ = true; }
        } else if (hasAchievements && inRect(achRect_)) {
            if (detailButtonFocus_ != 1) { detailButtonFocus_ = 1; dirty_ = true; }
        } else if (inRect(detailFavRect_)) {
            if (detailButtonFocus_ != favFocusIdx) { detailButtonFocus_ = favFocusIdx; dirty_ = true; }
        } else if (inRect(detailSettingsRect_)) {
            if (detailButtonFocus_ != setFocusIdx) { detailButtonFocus_ = setFocusIdx; dirty_ = true; }
        }
    }
    return ev;
}

UiEvent AppUi::onMouseDown(float x, float y, int button) {
    return handlePointerDown(x, y, button, true);
}

UiEvent AppUi::onMouseUp(float x, float y, int button) {
    std::lock_guard<std::mutex> lock(mutex_);
    UiEvent ev;
    mouseCursorX_ = std::clamp(x, 0.0f, 1919.0f);
    mouseCursorY_ = std::clamp(y, 0.0f, 1079.0f);
    if (screen_ == Screen::Loft && !reportOpen_ && button == 1 && loft_) {
        loft_->handlePointerUp(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)));
        dirty_ = true;
    }
    return ev;
}

UiEvent AppUi::handlePointerDown(float x, float y, int button, bool showCursor) {
    std::unique_lock<std::mutex> lock(mutex_);
    UiEvent ev;
    mouseCursorX_ = std::clamp(x, 0.0f, 1919.0f);
    mouseCursorY_ = std::clamp(y, 0.0f, 1079.0f);
    if (showCursor) {
        mouseCursorVisible_ = true;
        mouseCursorVisibleUntil_ = platform::nowMs() + 3000;
    } else {
        mouseCursorVisible_ = false;
        mouseCursorVisibleUntil_ = 0;
    }
    dirty_ = true;
    if (screen_ == Screen::Streaming || screen_ == Screen::Splash) {
        return ev;
    }
    if (button == 1 && canEnterQueueLoft()) {
        const Rect hit = (launchingLoftRect_.w > 0 && launchingLoftRect_.h > 0)
            ? launchingLoftRect_
            : Rect{740, 608, 440, 188};
        if (x >= hit.x && x < hit.x + hit.w && y >= hit.y && y < hit.y + hit.h) {
            std::function<void()> nudge;
            enterQueueLoftLocked(nudge);
            lock.unlock();
            if (nudge) nudge();
            return ev;
        }
    }
    if (queuedLoftFadeStart_ != 0) return ev;
    if (screen_ == Screen::Loft && !reportOpen_) {
        if (button == 3) {
            if (loft_ && loft_->handlePointer(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)), true, 0, 3)) {
                finishLoftInputLocked();
                dirty_ = true;
                return ev;
            }
            NavInput backIn{};
            backIn.back = true;
            if (loft_) {
                loft_->handleInput(backIn);
                finishLoftInputLocked();
            }
            dirty_ = true;
            return ev;
        }
        if (button == 1) {
            if (loft_) {
                loft_->handlePointer(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)), true, 0, 1);
                finishLoftInputLocked();
                dirty_ = true;
                ev = takeLoftSupportEvent(lock);
            }
            return ev;
        }
        return ev;
    }
    if (button == 3) {
        // Right click: Back
        if (oskMode_ != OskMode::None) {
            oskMode_ = OskMode::None;
            dirty_ = true;
            return ev;
        }
        if (screen_ == Screen::AccountCenter) {
            if (gfnStoresModalOpen_) {
                closeGfnStoresModalLocked(ev);
                return ev;
            }
            screen_ = accountCenterReturnScreen_;
            dirty_ = true;
            return ev;
        }
        if (reportOpen_) {
            reportOpen_ = false;
            dirty_ = true;
            return ev;
        }
        if (screen_ == Screen::Home && updatePrompt_) {
            if (showingUpdateNotes_) {
                showingUpdateNotes_ = false;
            } else {
                ev.action = Action::UpdateLater;
                updatePrompt_ = false;
            }
            dirty_ = true;
            return ev;
        }
        if (countryPickerOpen_) {
            countryPickerOpen_ = false;
            dirty_ = true;
            return ev;
        }
        if (screen_ == Screen::Onboarding) {
        const float tY = std::clamp(y / static_cast<float>(kH - 1), 0.0f, 1.0f);
        const float splitX = onboardingSplitTopX_ + (onboardingSplitBotX_ - onboardingSplitTopX_) * tY;
        const int targetFocus = (x < splitX) ? 0 : 1;
        if (targetFocus != onboardingFocus_) {
            onboardingFocus_ = targetFocus;
            dirty_ = true;
        }
        return ev;
    }
    if (screen_ == Screen::Home && quitPrompt_) {
            quitPrompt_ = false;
            dirty_ = true;
            return ev;
        }
        if (screen_ == Screen::Settings) {
            if (pickerOpen_) {
                handleColourPicker(NavInput{.back = true});
                dirty_ = true;
                return ev;
            }
            if (tester_ == Tester::SignInCheck || tester_ == Tester::NetworkTest || tester_ == Tester::Donation) {
                tester_ = Tester::None;
                dirty_ = true;
                return ev;
            }
            if (tester_ != Tester::None) {
                handleTester(NavInput{.back = true});
                if (tester_ == Tester::None) {
                    ev.action = Action::SettingsChanged;
                    ev.settings = settings_;
                }
                dirty_ = true;
                return ev;
            }
        }
        if (dropdownOpen_) {
            dropdownOpen_ = false;
            dirty_ = true;
            return ev;
        }
        if (achievementsOpen_) {
            achievementsOpen_ = false;
            dirty_ = true;
            return ev;
        }
        if (gameSettingsOpen_) {
            handleGameSettings(NavInput{.back = true}, ev);
            return ev;
        }
        if (searching_) {
            searching_ = false;
            browseCategoryKey_.clear();
            browseCategoryTitle_.clear();
            dirty_ = true;
            return ev;
        }
        if (screen_ == Screen::Settings) {
            resetSettingsHoldStart_ = 0;
            screen_ = settingsFromError_ ? Screen::Error : Screen::Home;
            dirty_ = true;
            ev.action = settings_.loginCountry != settingsCountry_ ? Action::LoginCountry : Action::SettingsChanged;
            ev.settings = settings_;
            return ev;
        }
        if (screen_ == Screen::Details) {
            if (gfnUnownedConfirmOpen_) {
                gfnUnownedConfirmOpen_ = false;
                dirty_ = true;
                return ev;
            }
            syncHeroToRowsLocked(detail_.productId, detail_.titleId, detail_.heroUrl, detail_.description, detail_.publisher, detail_.categories);
            screen_ = Screen::Home;
            dirty_ = true;
            return ev;
        }
        if (screen_ == Screen::Home || screen_ == Screen::Error) returnFromLoftTvLocked();
        return ev;
    }
    if (button != 1) return ev;

    if (oskMode_ != OskMode::None) {
        auto hit = [&](const Rect& r) {
            return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
        };
        for (int r = 0; r < kOskCharRows; ++r) {
            for (int col = 0; col < kOskCharCols; ++col) {
                if (hit(oskCharRect(r, col))) {
                    oskKeyRow_ = r;
                    oskKeyCol_ = col;
                    NavInput sim;
                    sim.accept = true;
                    handleOskModal(sim, ev);
                    return ev;
                }
            }
        }
        for (int col = 0; col < kOskActionCols; ++col) {
            if (hit(oskActionRect(col))) {
                oskKeyRow_ = kOskCharRows;
                oskKeyCol_ = col;
                NavInput sim;
                sim.accept = true;
                handleOskModal(sim, ev);
                return ev;
            }
        }
        return ev;
    }

    // Check bottom-bar action hints across all screens
    if (y >= kH - 90) {
        for (const auto& [hintIcon, r] : hintRects_) {
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                if (hintIcon == kIconTouchpad && screen_ == Screen::Home &&
                    !updatePrompt_ && !quitPrompt_ && !reportOpen_ && !searching_) {
                    std::function<void()> nudge;
                    openSupportFromHomeLocked(nudge);
                    lock.unlock();
                    if (nudge) nudge();
                    return ev;
                }
                NavInput nav{};
                if (hintIcon == kIconCross) nav.accept = true;
                else if (hintIcon == kIconCircle) nav.back = true;
                else if (hintIcon == kIconTriangle) nav.triangle = true;
                else if (hintIcon == kIconSquare) nav.square = true;
                else if (hintIcon == kIconOptions) nav.options = true;
                else if (hintIcon == kIconL3) nav.l3 = true;
                else if (hintIcon == kIconR3) nav.r3 = true;
                else if (hintIcon == kIconTouchpad) nav.touchpad = true;
                std::function<void()> nudge;
                ev = handleLocked(nav, lock, nudge);
                if (lock.owns_lock()) lock.unlock();
                if (nudge) nudge();
                return ev;
            }
        }
    }

    if (screen_ == Screen::Onboarding) {
        const float tY = std::clamp(y / static_cast<float>(kH - 1), 0.0f, 1.0f);
        const float splitX = onboardingSplitTopX_ + (onboardingSplitBotX_ - onboardingSplitTopX_) * tY;
        const int picked = (x < splitX) ? 0 : 1;
        onboardingFocus_ = picked;
        ev.action = (picked == 0) ? Action::SignInXbox : Action::SignInGfn;
        dirty_ = true;
        return ev;
    }

    if (screen_ == Screen::AccountCenter) {
        if (gfnStoresModalOpen_) {
            auto hit = [&](const Rect& r) {
                return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
            };
            if (accountStatus_.gfnStoreLink.active) {
                const auto& link = accountStatus_.gfnStoreLink;
                const std::string qrTarget = !link.verificationUriComplete.empty()
                                                 ? link.verificationUriComplete
                                                 : link.verificationUri;
                if ((caps_.openUrl || platform::hasTouchscreen()) && !qrTarget.empty() && hit(gfnStoresChallengeOpenRect_)) {
                    gfnStoresChallengeFocus_ = 0;
                    ev.action = Action::OpenUrl;
                    ev.url = qrTarget;
                    showToastLocked(tr(Str::BrowserOpenedHint));
                    dirty_ = true;
                    return ev;
                }
                if (hit(gfnStoresChallengeCancelRect_)) {
                    gfnStoresChallengeFocus_ = 1;
                    ev.action = Action::CancelGfnStoreLink;
                    dirty_ = true;
                    return ev;
                }
                if (gfnStoresModalBoxRect_.w > 0 && !hit(gfnStoresModalBoxRect_)) {
                    closeGfnStoresModalLocked(ev);
                    return ev;
                }
                return ev;
            }
            const bool modalBusy = accountStatus_.gfnStoreLink.busy && !accountStatus_.gfnStoreLink.active;
            for (const auto& [idx, r] : gfnStoresLinkRects_) {
                if (hit(r)) {
                    if (modalBusy) return ev;
                    gfnStoresModalFocus_ = idx;
                    gfnStoresModalCol_ = 1;
                    gfnStoresUnlinkConfirmStore_.clear();
                    ev.action = Action::LinkGfnStore;
                    ev.gfnStoreTarget = gfnStoreTokenLower(kGfnStoreChoices[idx]);
                    dirty_ = true;
                    return ev;
                }
            }
            for (const auto& [idx, r] : gfnStoresSyncRects_) {
                if (hit(r)) {
                    if (modalBusy) return ev;
                    gfnStoresModalFocus_ = idx;
                    gfnStoresModalCol_ = 1;
                    gfnStoresUnlinkConfirmStore_.clear();
                    ev.action = Action::SyncGfnStore;
                    ev.gfnStoreTarget = gfnStoreTokenLower(kGfnStoreChoices[idx]);
                    dirty_ = true;
                    return ev;
                }
            }
            for (const auto& [idx, r] : gfnStoresUnlinkRects_) {
                if (hit(r)) {
                    if (modalBusy) return ev;
                    const std::string slug = gfnStoreTokenLower(kGfnStoreChoices[idx]);
                    const auto* detail = findGfnStoreDetail(accountStatus_, slug);
                    const bool syncable = detail ? (detail->linkingSupported && detail->syncSupported) : gfnStoreDefaultSyncable(slug);
                    gfnStoresModalFocus_ = idx;
                    gfnStoresModalCol_ = syncable ? 2 : 1;
                    if (gfnStoresUnlinkConfirmStore_ == slug) {
                        gfnStoresUnlinkConfirmStore_.clear();
                        ev.action = Action::UnlinkGfnStore;
                        ev.gfnStoreTarget = slug;
                    } else {
                        gfnStoresUnlinkConfirmStore_ = slug;
                    }
                    dirty_ = true;
                    return ev;
                }
            }
            if (hit(gfnStoresRefreshAllRect_)) {
                if (modalBusy) return ev;
                gfnStoresModalFocus_ = static_cast<int>(std::size(kGfnStoreChoices));
                gfnStoresModalCol_ = 0;
                gfnStoresUnlinkConfirmStore_.clear();
                ev.action = Action::RefreshGfnLibrary;
                dirty_ = true;
                return ev;
            }
            for (const auto& [idx, r] : gfnStoresModalRects_) {
                if (hit(r)) {
                    gfnStoresModalFocus_ = idx;
                    gfnStoresModalCol_ = 0;
                    gfnStoresUnlinkConfirmStore_.clear();
                    gfnPreferredStore_ = toggleGfnStoreInCsv(gfnPreferredStore_, kGfnStoreChoices[idx]);
                    ev.action = Action::SaveGfnSettings;
                    ev.gfnRegion = gfnRegion_;
                    ev.gfnPreferredStore = gfnPreferredStore_;
                    ev.gfnProvider = gfnProvider_;
                    dirty_ = true;
                    return ev;
                }
            }
            closeGfnStoresModalLocked(ev);
            return ev;
        }
        if (accountCenterBackBtn_.w > 0 &&
            x >= accountCenterBackBtn_.x && x < accountCenterBackBtn_.x + accountCenterBackBtn_.w &&
            y >= accountCenterBackBtn_.y && y < accountCenterBackBtn_.y + accountCenterBackBtn_.h) {
            accountCenterEditing_ = false;
            screen_ = accountCenterReturnScreen_;
            dirty_ = true;
            return ev;
        }
        const auto vis = visibleAccountCenterRowsLocked();
        for (const auto& [rowId, r] : accountCenterRects_) {
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                for (size_t idx = 0; idx < vis.size(); ++idx) {
                    if (vis[idx] == rowId) {
                        accountCenterFocus_ = static_cast<int>(idx);
                        break;
                    }
                }
                if (rowId == 4) {
                    gfnStoresModalOpen_ = true;
                    gfnStoresModalFocus_ = 0;
                    gfnStoresModalCol_ = 0;
                    gfnStoresChallengeFocus_ = 0;
                    gfnStoresUnlinkConfirmStore_.clear();
                    dirty_ = true;
                    return ev;
                }
                const bool isCycleable = (rowId == 10 || rowId == 11 || rowId == 12 || rowId == 5 || rowId == 3);
                if (isCycleable) {
                    if (rowId == 5 && !accountCenterProviderPendingConfirm_) {
                        accountCenterProviderBaseline_ = gfnProvider_;
                    }
                    accountCenterEditing_ = true;
                    if (rowId == 5) accountCenterProviderBeforeEdit_ = gfnProvider_;
                    NavInput sim;
                    sim.right = true;
                    handleAccountCenter(sim, ev);
                    accountCenterEditing_ = false;
                    if (rowId == 5 && ev.action == Action::SaveGfnSettings) {
                        // Do not kick the user out to QR sign-in on every mouse click while cycling
                        // through 12 providers; confirm when leaving Account Center or clicking Reconnect.
                        accountCenterProviderPendingConfirm_ = (gfnProvider_ != accountCenterProviderBaseline_);
                        accountCenterProviderBeforeEdit_ = gfnProvider_;
                    }
                    return ev;
                }
                if (rowId == 2) {
                    accountCenterProviderPendingConfirm_ = false;
                    accountCenterProviderBaseline_ = gfnProvider_;
                }
                NavInput sim;
                sim.accept = true;
                handleAccountCenter(sim, ev);
                return ev;
            }
        }
        return ev;
    }

    if (screen_ == Screen::Home && !searching_ &&
        ((tab_ == Tab::GamePass && rows_.empty() && !accountStatus_.xboxConnected && !accountStatus_.gfnConnected && !loading_) ||
         (tab_ == Tab::Consoles && consoles_.empty() && !xboxConnectedForUiLocked()))) {
        if (x >= emptyHomeCenterBtn_.x && x < emptyHomeCenterBtn_.x + emptyHomeCenterBtn_.w &&
            y >= emptyHomeCenterBtn_.y && y < emptyHomeCenterBtn_.y + emptyHomeCenterBtn_.h) {
            accountCenterReturnScreen_ = Screen::Home;
            screen_ = Screen::AccountCenter;
            accountCenterFocus_ = 0;
            accountCenterScrollY_ = 0.0f;
            dirty_ = true;
            return ev;
        }
        if (settings_.loftEnabled && tab_ == Tab::GamePass &&
            x >= emptyHomeLoftBtn_.x && x < emptyHomeLoftBtn_.x + emptyHomeLoftBtn_.w &&
            y >= emptyHomeLoftBtn_.y && y < emptyHomeLoftBtn_.y + emptyHomeLoftBtn_.h) {
            std::function<void()> nudge;
            openLoftLocked("", nudge);
            lock.unlock();
            if (nudge) nudge();
            return ev;
        }
    }

    if (screen_ == Screen::SignIn) {
        const bool isGfn = (signInProvider_ == provider::ProviderKind::GeForceNow);
        if ((caps_.openUrl || platform::hasTouchscreen()) &&
            signInBrowserBtn_.w > 0 && signInBrowserBtn_.h > 0 &&
            x >= signInBrowserBtn_.x && x < signInBrowserBtn_.x + signInBrowserBtn_.w &&
            y >= signInBrowserBtn_.y && y < signInBrowserBtn_.y + signInBrowserBtn_.h) {
            const uint64_t clickNow = platform::nowMs();
            if (clickNow < signInBrowserFeedbackUntilMs_ && clickNow + 1500 >= signInBrowserFeedbackUntilMs_) {
                return ev;
            }
            signInBrowserFeedbackUntilMs_ = clickNow + 3000;
            ev.action = Action::OpenUrl;
            if (isGfn) {
                ev.url = codeUrl_;
            } else {
                ev.url = codeUrl_.empty() ? "https://www.microsoft.com/link" : codeUrl_;
                if (!code_.empty() && ev.url.find("otc=") == std::string::npos) {
                    ev.url += (ev.url.find('?') == std::string::npos ? "?otc=" : "&otc=") + code_;
                }
            }
            showToastLocked(tr(Str::BrowserOpenedHint));
            return ev;
        }
        if (!code_.empty() && signInCodeRect_.w > 0 && signInCodeRect_.h > 0 &&
            x >= signInCodeRect_.x && x < signInCodeRect_.x + signInCodeRect_.w &&
            y >= signInCodeRect_.y && y < signInCodeRect_.y + signInCodeRect_.h) {
            ev.action = Action::CopyClipboard;
            ev.clipboardText = code_;
            return ev;
        }
        return ev;
    }

    if (reportOpen_) {
        constexpr int kPanelW = 1500, kPanelH = 720;
        Rect panel{(kW - kPanelW) / 2, (kH - kPanelH) / 2 - 30, kPanelW, kPanelH};
        if (platform::hasTouchscreen()) {
            Rect closeBtn{panel.x + panel.w - 64, panel.y + 16, 48, 48};
            Rect backBtn{panel.x + 56, panel.y + panel.h - 80, 220, 54};
            Rect urlBtn{backBtn.x + backBtn.w + 20, backBtn.y, 340, 54};

            if ((x >= closeBtn.x - 12 && x <= closeBtn.x + closeBtn.w + 12 && y >= closeBtn.y - 12 && y <= closeBtn.y + closeBtn.h + 12) ||
                (x >= backBtn.x && x <= backBtn.x + backBtn.w && y >= backBtn.y && y <= backBtn.y + backBtn.h)) {
                reportOpen_ = false;
                dirty_ = true;
                return ev;
            }
            if (!reportUrl_.empty() && x >= urlBtn.x && x <= urlBtn.x + urlBtn.w && y >= urlBtn.y && y <= urlBtn.y + urlBtn.h) {
                ev.action = Action::OpenUrl;
                ev.url = reportUrl_;
                return ev;
            }
        }
        // Clicking outside the panel also dismisses the crash modal
        if (x < panel.x || x > panel.x + panel.w || y < panel.y || y > panel.y + panel.h) {
            reportOpen_ = false;
            dirty_ = true;
            return ev;
        }
        return ev;
    }

    if (screen_ == Screen::Launching) {
        if (canEnterQueueLoft() && launchingLoftRect_.w > 0 && launchingLoftRect_.h > 0 &&
            x >= launchingLoftRect_.x && x < launchingLoftRect_.x + launchingLoftRect_.w &&
            y >= launchingLoftRect_.y && y < launchingLoftRect_.y + launchingLoftRect_.h) {
            std::function<void()> nudge;
            enterQueueLoftLocked(nudge);
            lock.unlock();
            if (nudge) nudge();
        }
        return ev;
    }

    if (screen_ == Screen::Home && quitPrompt_) {
        constexpr int kButtonW = 300, kButtonH = 72, kPanelW = 2 * kButtonW + 24 + 112, kPanelH = 250;
        Rect panel{(kW - kPanelW) / 2, (kH - kPanelH) / 2 - 30, kPanelW, kPanelH};
        Rect b0{panel.x + 56, panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        Rect b1{panel.x + 56 + (kButtonW + 24), panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        auto inRect = [&](const Rect& r) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
        if (inRect(b0)) {
            ev.action = Action::Quit;
            quitPrompt_ = false;
            dirty_ = true;
            return ev;
        } else if (inRect(b1) || !inRect(panel)) {
            quitPrompt_ = false;
            dirty_ = true;
            return ev;
        }
        return ev;
    }

    if (screen_ == Screen::Home && updatePrompt_) {
        constexpr int kPanelW = 960, kPanelH = 340, kButtonW = 260, kButtonH = 72;
        Rect panel{(kW - kPanelW) / 2, (kH - kPanelH) / 2 - 40, kPanelW, kPanelH};
        constexpr int kGap = (kPanelW - 112 - 3 * kButtonW) / 2;
        Rect b0{panel.x + 56, panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        Rect b1{panel.x + 56 + (kButtonW + kGap), panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        Rect b2{panel.x + 56 + 2 * (kButtonW + kGap), panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        auto inRect = [&](const Rect& r) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
        if (inRect(b0)) {
            ev.action = Action::UpdateNow;
            updatePrompt_ = false;
            dirty_ = true;
            return ev;
        } else if (inRect(b1)) {
            showingUpdateNotes_ = true;
            updateNotesScroll_ = 0;
            dirty_ = true;
            return ev;
        } else if (inRect(b2) || !inRect(panel)) {
            updatePrompt_ = false;
            dirty_ = true;
            return ev;
        }
        return ev;
    }

    if (countryPickerOpen_) {
        return ev;
    }

    if (screen_ == Screen::Launching) {
        if (canEnterQueueLoft() && launchingLoftRect_.w > 0 && launchingLoftRect_.h > 0 &&
            x >= launchingLoftRect_.x && x < launchingLoftRect_.x + launchingLoftRect_.w &&
            y >= launchingLoftRect_.y && y < launchingLoftRect_.y + launchingLoftRect_.h) {
            std::function<void()> nudge;
            enterQueueLoftLocked(nudge);
            lock.unlock();
            if (nudge) nudge();
        }
        return ev;
    }

    // Check avatar / settings button click to open settings
    if (screen_ == Screen::Home && !searching_) {
        bool openSettingsHit = false;
        if (settingsGearRect_.w > 0 && settingsGearRect_.h > 0) {
            openSettingsHit =
                (x >= settingsGearRect_.x - 12 && x <= settingsGearRect_.x + settingsGearRect_.w + 12 &&
                 y >= settingsGearRect_.y - 12 && y <= settingsGearRect_.y + settingsGearRect_.h + 12) ||
                (x >= settingsGearRect_.x - 90 && x <= kW && y >= 30 && y <= 120);
        } else {
            // Compact / fallback: avatar circle opens Settings
            const int avatarRight = compact43_ ? 1656 : (kW - kMargin);
            openSettingsHit = (x >= avatarRight - 52 && x <= avatarRight && y >= 46 && y <= 98);
        }
        if (openSettingsHit) {
            screen_ = Screen::Settings;
            settingsRow_ = 0;
            settingsFromError_ = false;
            settingsCountry_ = settings_.loginCountry;
            dropdownOpen_ = false;
            filterList_ = -1;
            settingsScrollY_ = 0.0f;
            dirty_ = true;
            return ev;
        }
    }

    // Touch exit from Settings back to Home (Android touchscreen only)
    if (platform::hasTouchscreen() && screen_ == Screen::Settings) {
        Rect backBtn{kMargin, 94, 52, 52};
        if ((x >= backBtn.x - 20 && x <= backBtn.x + backBtn.w + 20 && y >= backBtn.y - 20 && y <= backBtn.y + backBtn.h + 20) ||
            (x >= backBtn.x && x <= backBtn.x + 260 && y >= 70 && y <= 160)) {
            if (dropdownOpen_) {
                dropdownOpen_ = false;
                dirty_ = true;
                return ev;
            }
            if (trophyDisclaimerOpen_) {
                trophyDisclaimerOpen_ = false;
                dirty_ = true;
                return ev;
            }
            if (removeTrophiesConfirmOpen_) {
                removeTrophiesConfirmOpen_ = false;
                dirty_ = true;
                return ev;
            }
            if (tester_ != Tester::None) {
                tester_ = Tester::None;
                dirty_ = true;
                ev.action = Action::SettingsChanged;
                ev.settings = settings_;
                return ev;
            }
            resetSettingsHoldStart_ = 0;
            screen_ = settingsFromError_ ? Screen::Error : Screen::Home;
            dirty_ = true;
            ev.action = settings_.loginCountry != settingsCountry_ ? Action::LoginCountry : Action::SettingsChanged;
            ev.settings = settings_;
            return ev;
        }
    }

    // Check top bar tabs
    if (screen_ == Screen::Home && !updatePrompt_ && !quitPrompt_ && !reportOpen_ && y >= 34 && y <= 110) {
        const auto hitR = [&](const Rect& r) {
            return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
        };
        const int masterCount = settings_.loftEnabled ? 3 : 2;
        for (int i = 0; i < masterCount; ++i) {
            if (hitR(masterTabRects_[i])) {
                if (i == 2) {
                    std::function<void()> nudge;
                    openLoftLocked("", nudge);
                    lock.unlock();
                    if (nudge) nudge();
                    return ev;
                }
                masterTab_ = static_cast<MasterTab>(i);
                masterTabUserPicked_ = true;
                if (masterTab_ == MasterTab::GeForceNow && tab_ == Tab::Consoles) tab_ = Tab::GamePass;
                searching_ = false;
                browseCategoryKey_.clear();
                browseCategoryTitle_.clear();
                searchOnKeys_ = false;
                query_.clear();
                rebuild(false, true);
                dirty_ = true;
                const uint64_t nowMs = platform::nowMs();
                if (masterTab_ == MasterTab::GeForceNow && accountStatus_.gfnConnected &&
                    (gfnLastAutoRefreshMs_ == 0 || (nowMs >= gfnLastAutoRefreshMs_ && nowMs - gfnLastAutoRefreshMs_ >= 300000))) {
                    gfnLastAutoRefreshMs_ = nowMs ? nowMs : 1;
                    ev.action = Action::RefreshGfnLibrary;
                }
                return ev;
            }
        }
        const int subCount = (masterTab_ == MasterTab::GeForceNow) ? 2 : 3;
        for (int i = 0; i < subCount; ++i) {
            if (hitR(subTabRects_[i])) {
                tab_ = static_cast<Tab>(i);
                searching_ = false;
                browseCategoryKey_.clear();
                browseCategoryTitle_.clear();
                searchOnKeys_ = false;
                query_.clear();
                dirty_ = true;
                if (tab_ == Tab::Consoles) ev.action = Action::ConsolesShown;
                return ev;
            }
        }
    }

    if (screen_ == Screen::Home && !searching_ && !updatePrompt_ && !quitPrompt_ && !reportOpen_ &&
        isActiveMasterDisconnectedLocked()) {
        if (isActiveMasterConnectingLocked()) return ev;
        const Rect btn = (masterConnectBtn_.w > 0 && masterConnectBtn_.h > 0)
            ? masterConnectBtn_
            : Rect{(kW - 340) / 2, 574, 340, 62};
        if (x >= btn.x && x < btn.x + btn.w && y >= btn.y && y < btn.y + btn.h) {
            ev.action = (masterTab_ == MasterTab::GeForceNow) ? Action::SignInGfn : Action::SignInXbox;
        }
        return ev;
    }

    if (screen_ == Screen::Home && searching_) {
        if (filterList_ >= 0) {
            Filter f = static_cast<Filter>(filterList_);
            int openRow = -1, openCol = -1;
            for (int r = 0; r < 3; ++r) {
                auto chips = filterRow(r);
                for (size_t c = 0; c < chips.size(); ++c) {
                    if (static_cast<int>(chips[c]) == filterList_) {
                        openRow = r;
                        openCol = static_cast<int>(c);
                        break;
                    }
                }
                if (openRow >= 0) break;
            }
            if (openRow >= 0) {
                const int margin = compact43_ ? 264 : kMargin;
                const int gap = kChipGap, fh = 48;
                const int fy0 = kKeysY + (kKeyRows + 1) * (kKeyH + kKeyGap) + 8;
                const int cols = std::max(3, static_cast<int>(filterRow(openRow).size()));
                const int chipW = (kKeysW - gap * (cols - 1)) / cols;
                int openChipX = margin + openCol * (chipW + gap);
                int openChipY = fy0 + openRow * (fh + 8);
                auto options = filterOptions(f);
                constexpr int kItemH = 54, kVisible = 9;
                int n = static_cast<int>(options.size()), visible = std::min(n, kVisible);
                int listW = std::max(chipW, 460);
                Rect panel{openChipX, std::max(120, openChipY - 10 - (visible * kItemH + 16)), listW, visible * kItemH + 16};
                if (x >= panel.x && x < panel.x + panel.w && y >= panel.y && y < panel.y + panel.h) {
                    for (int k = 0; k < visible; ++k) {
                        Rect item{panel.x + 8, panel.y + 8 + k * kItemH, panel.w - 16, kItemH};
                        if (x >= item.x && x < item.x + item.w && y >= item.y && y < item.y + item.h) {
                            int i = filterListTop_ + k;
                            if (i >= 0 && i < n) {
                                chooseFilterLocked(f, i);
                                filterList_ = -1;
                                runSearch();
                                dirty_ = true;
                                return ev;
                            }
                        }
                    }
                } else {
                    filterList_ = -1;
                    dirty_ = true;
                    return ev;
                }
            }
            return ev;
        }

        // Virtual keyboard keys
        const int searchMargin = compact43_ ? 264 : kMargin;
        for (int r = 0; r <= kKeyRows; ++r) {
            int n = r == kKeyRows ? 3 : kKeyCols;
            for (int k = 0; k < n; ++k) {
                int col = r == kKeyRows ? kWideCols[k] : k;
                int span = r == kKeyRows ? kWideSpan[k] : 1;
                Rect key{searchMargin + col * (kKeyW + kKeyGap), kKeysY + r * (kKeyH + kKeyGap),
                         span * kKeyW + (span - 1) * kKeyGap, kKeyH};
                if (x >= key.x && x < key.x + key.w && y >= key.y && y < key.y + key.h) {
                    searchOnKeys_ = true;
                    keyRow_ = r;
                    keyCol_ = k;
                    if (r < kKeyRows) {
                        query_ += kKeys[r * kKeyCols + k];
                    } else if (k == 0) {
                        if (!query_.empty() && query_.back() != ' ') query_ += ' ';
                    } else if (k == 1) {
                        utf8PopBack(query_);
                    } else {
                        query_.clear();
                    }
                    runSearch();
                    dirty_ = true;
                    return ev;
                }
            }
        }

        // Filter chips
        const int gap = kChipGap, fh = 48;
        const int fy0 = kKeysY + (kKeyRows + 1) * (kKeyH + kKeyGap) + 8;
        for (int row = 0; row < 3; ++row) {
            auto chips = filterRow(row);
            if (chips.empty()) continue;
            const int cols = std::max(3, static_cast<int>(chips.size()));
            const int chipW = (kKeysW - gap * (cols - 1)) / cols;
            int fy = fy0 + row * (fh + 8);
            for (size_t k = 0; k < chips.size(); ++k) {
                Rect chip{searchMargin + static_cast<int>(k) * (chipW + gap), fy, chipW, fh};
                if (x >= chip.x && x < chip.x + chip.w && y >= chip.y && y < chip.y + chip.h) {
                    searchOnKeys_ = true;
                    keyRow_ = kKeyRows + 1 + row;
                    keyCol_ = static_cast<int>(k);
                    pressFilter(chips[k]);
                    dirty_ = true;
                    return ev;
                }
            }
        }

        // Tap on query box to focus keyboard
        const int kbW = kKeyCols * (kKeyW + kKeyGap) - kKeyGap;
        const int resultsX = compact43_ ? (searchMargin + kbW + 32) : kResultsX;
        const int resultCols = compact43_ ? 2 : kResultCols;
        Rect box{searchMargin, 140, kbW, 76};
        if (x >= box.x && x < box.x + box.w && y >= box.y && y < box.y + box.h) {
            searchOnKeys_ = true;
            if (keyRow_ > kKeyRows) keyRow_ = 0;
            dirty_ = true;
            return ev;
        }

        // Search results grid
        if (x >= resultsX && y >= kGridTop - 20 && y < kH - 80) {
            int offset = static_cast<int>(std::lround(resultScroll_.value));
            int firstRow = std::max(0, (kGridTop - 20 - kGridTop + offset - kCard - 40) / kGridPitchY);
            size_t startIdx = static_cast<size_t>(firstRow) * static_cast<size_t>(resultCols);
            for (size_t i = startIdx; i < results_.size(); ++i) {
                int col = static_cast<int>(i) % resultCols;
                int row = static_cast<int>(i) / resultCols;
                int cx = resultsX + col * kCardPitch;
                int cy = kGridTop + row * kGridPitchY - offset;
                if (cy + kCard + 40 < kGridTop - 20) continue;
                if (cy > kH - 80) break;
                if (x >= cx && x < cx + kCard && y >= cy && y < cy + kCard) {
                    searchOnKeys_ = false;
                    resultFocus_ = static_cast<int>(i);
                    openDetails(results_[i]);
                    return ev;
                }
            }
        }
    }

    if (screen_ == Screen::Home && !searching_) {
        if (tab_ == Tab::GamePass && y >= 140 && y < kH - 80) {
            constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
            const int gridLeft = (kW - kGridW) / 2;
            int afterGridOffset = 0;
            for (size_t r = 0; r < rows_.size(); ++r) {
                float rel = static_cast<float>(r) - rowY_.value;
                int rowBaseY = kRowTop + static_cast<int>(std::lround(rel * kRowPitch)) + afterGridOffset;
                const GameRow& row = rows_[r];
                if (row.isGrid) {
                    int offset = static_cast<int>(std::lround(rowScroll_[r].value));
                    int cardY = rowBaseY - offset + 48;
                    for (size_t i = 0; i < row.tiles.size(); ++i) {
                        int c_col = static_cast<int>(i) % kLibraryCols;
                        int c_row = static_cast<int>(i) / kLibraryCols;
                        int cy = cardY + c_row * kGridPitchY;
                        int cx = gridLeft + c_col * kCardPitch;
                        if (x >= cx && x < cx + kCard && y >= cy && y < cy + kCard) {
                            focusRow_ = static_cast<int>(r);
                            focusCol_[r] = static_cast<int>(i);
                            openDetails(row.tiles[i]);
                            return ev;
                        }
                    }
                    int gridHeight = 48 + ((static_cast<int>(row.tiles.size()) + kLibraryCols - 1) / kLibraryCols) * kGridPitchY;
                    afterGridOffset += gridHeight - offset - kRowPitch;
                } else {
                    int cardY = rowBaseY + 48;
                    int scroll = static_cast<int>(std::lround(rowScroll_[r].value));
                    int firstCol = std::max(0, scroll / kCardPitch - 1);
                    for (size_t col = static_cast<size_t>(firstCol); col < row.tiles.size(); ++col) {
                        int cx = kMargin + static_cast<int>(col) * kCardPitch - scroll;
                        if (cx > kW) break;
                        if (x >= cx && x < cx + kCard && y >= cardY && y < cardY + kCard) {
                            focusRow_ = static_cast<int>(r);
                            focusCol_[r] = static_cast<int>(col);
                            openDetails(row.tiles[col]);
                            return ev;
                        }
                    }
                }
            }
        } else if (tab_ == Tab::Library) {
            if (y >= 150 && y < kH - 80) {
                constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
                const int left = (kW - kGridW) / 2;
                const LibraryLayout& L = libraryLayout();
                int offset = static_cast<int>(std::lround(gridScroll_.value));
                for (size_t i = 0; i < L.rowOf.size(); ++i) {
                    int cy = kLibraryTop + L.rowY[static_cast<size_t>(L.rowOf[i])] - offset;
                    int cx = left + L.colOf[i] * kCardPitch;
                    if (x >= cx && x < cx + kCard && y >= cy && y < cy + kCard) {
                        gridFocus_ = static_cast<int>(i);
                        const GameTile* t = libraryTile(static_cast<int>(i));
                        if (t) openDetails(*t);
                        return ev;
                    }
                }
            }
            constexpr int kAvatar = 52;
            int right = kW - kMargin - kAvatar - 16;
            if (x >= right - 200 && x <= right && y >= 110 && y <= 145) {
                librarySort_ = static_cast<LibrarySort>((static_cast<int>(librarySort_) + 1) %
                                                       static_cast<int>(LibrarySort::Count));
                rebuild(true);
                prefsEvent(ev);
                dirty_ = true;
                return ev;
            }
        } else if (tab_ == Tab::Consoles && y >= 320 && y < 700) {
            const int margin = compact43_ ? 264 : kMargin;
            const int rightEdge = compact43_ ? 1656 : (kW - kMargin);
            const int kCardW = compact43_ ? 430 : 480;
            constexpr int kCardH = 380, kTop = 320;
            const int kGap = compact43_ ? 32 : 40;
            const int count = static_cast<int>(consoles_.size());
            const int startIdx = consoleScrollStart(consoleFocus_, count, margin, rightEdge, kCardW, kGap);
            const int visibleSlots = std::max(1, (std::max(kCardW, rightEdge - margin) + kGap) / (kCardW + kGap));
            const int endIdx = std::min(count, startIdx + visibleSlots);
            for (int idx = startIdx; idx < endIdx; ++idx) {
                int cx = margin + (idx - startIdx) * (kCardW + kGap);
                if (x >= cx && x < cx + kCardW && y >= kTop && y < kTop + kCardH) {
                    consoleFocus_ = idx;
                    const ConsoleTile& con = consoles_[static_cast<size_t>(idx)];
                    ev.action = Action::Play;
                    ev.game.titleId = con.serverId;
                    ev.game.name = con.name.empty() ? "Xbox" : con.name;
                    ev.game.homeConsole = true;
                    dirty_ = true;
                    return ev;
                }
            }
        }
    } else if (screen_ == Screen::Details) {
        if (gfnUnownedConfirmOpen_) {
            auto inRect = [&](const Rect& r) { return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
            if (inRect(gfnUnownedConfirmBtnRects_[0])) {
                gfnUnownedConfirmOpen_ = false;
                dirty_ = true;
                ev.action = Action::Play;
                ev.game = detail_;
            } else if (inRect(gfnUnownedConfirmBtnRects_[1]) || !inRect(gfnUnownedConfirmPanelRect_)) {
                gfnUnownedConfirmOpen_ = false;
                dirty_ = true;
            }
            return ev;
        }
        if (gameSettingsOpen_) {
            constexpr int kModalW = 1140, kModalH = 960;
            const int kRowH = gameSettingsRowH(settings_.uiScale);
            constexpr int kGap = 4, kGroupGap = 7;
            const auto rows = visibleGameSettingsRows(caps_, activeGameHasCustom_, activeGameMouseSupported_);
            const auto most = visibleGameSettingsRows(caps_, true, activeGameMouseSupported_), all = visibleGameSettingsRows(UiCaps{}, true, true);
            auto groups = [](const std::vector<SettingsRowPos>& v) {
                return static_cast<int>(std::count_if(v.begin(), v.end(), [](const SettingsRowPos& r) { return r.groupStart; }));
            };
            const int modalH = settings_.uiScale > 0
                ? std::min(970, 112 + static_cast<int>(most.size()) * (kRowH + kGap) + groups(most) * kGroupGap)
                : (kModalH - static_cast<int>(all.size() - most.size()) * (kRowH + kGap) - (groups(all) - groups(most)) * kGroupGap);
            Rect panel{(kW - kModalW) / 2, (kH - modalH) / 2, kModalW, modalH};
            int curY = panel.y + 92;
            for (int pos = 0; pos < static_cast<int>(rows.size()); ++pos) {
                if (rows[static_cast<size_t>(pos)].groupStart) curY += kGroupGap;
                Rect r{panel.x + 50, curY, panel.w - 100, kRowH};
                if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                    gameSettingsRow_ = pos;
                    handleGameSettings(NavInput{.accept = true}, ev);
                    dirty_ = true;
                    return ev;
                }
                curY += kRowH + kGap;
            }
            if (x < panel.x || x >= panel.x + panel.w || y < panel.y || y >= panel.y + panel.h) {
                handleGameSettings(NavInput{.back = true}, ev);
            }
            return ev;
        }
        if (achievementsOpen_) {
            return ev;
        }
        const GameTile* g = &detail_;
        if (g->productId.empty() && g->titleId.empty()) return ev;
        bool isF2P = isFreeGameLocked(*g);
        bool effectivePlayable = isEffectivePlayableLocked(*g);
        auto inRect = [&](const Rect& r) {
            return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
        };
        if (!effectivePlayable && isF2P && !g->playable) {
            Rect claim = claimRect_.w > 0 ? claimRect_ : Rect{kMargin, 620, 380, 68};
            if (inRect(claim)) {
                detailButtonFocus_ = 0;
                ev.action = Action::ClaimFreeGame;
                ev.game = detail_;
                ev.game.freeInStore = true;
                return ev;
            }
        } else if (effectivePlayable) {
            const bool isGfnDetail = (detail_.provider == provider::ProviderKind::GeForceNow);
            const bool gfnManuallyOwned = isGfnDetail && !detail_.productId.empty() && gfnOwned_.count(detail_.productId) > 0;
            const bool isGfnBuyable = isGfnUnownedLocked(detail_);
            const bool showGfnOwnToggle = isGfnDetail && (isGfnBuyable || gfnManuallyOwned);
            const bool hasAchievements = !isGfnDetail && !detail_.xboxTitleId.empty();
            const bool hasMultiStore = isGfnDetail && detail_.storeVariants.size() > 1;
            const int ownFocusIdx = (hasAchievements || hasMultiStore) ? 2 : 1;
            const int favFocusIdx = ownFocusIdx + (showGfnOwnToggle ? 1 : 0);
            const int setFocusIdx = favFocusIdx + 1;
            Rect play = playRect_.w > 0 ? playRect_ : Rect{kMargin, 620, 300, 76};
            if (inRect(play)) {
                detailButtonFocus_ = 0;
                if (isGfnBuyable) {
                    gfnUnownedConfirmOpen_ = true;
                    gfnUnownedConfirmFocus_ = 1;
                    dirty_ = true;
                } else {
                    ev.action = Action::Play;
                    ev.game = detail_;
                }
                return ev;
            }
            if (hasMultiStore && inRect(detailStoreRect_)) {
                detailButtonFocus_ = 1;
                cycleDetailStoreVariantLocked(1);
                return ev;
            }
            if (hasAchievements && inRect(achRect_)) {
                detailButtonFocus_ = 1;
                openAchievements();
                return ev;
            }
            if (showGfnOwnToggle && inRect(detailOwnRect_)) {
                detailButtonFocus_ = ownFocusIdx;
                toggleGfnOwned(detail_, ev);
                return ev;
            }
            if (inRect(detailFavRect_)) {
                detailButtonFocus_ = favFocusIdx;
                toggleFavorite(detail_, ev);
                return ev;
            }
            if (inRect(detailSettingsRect_)) {
                detailButtonFocus_ = setFocusIdx;
                openGameSettings();
                dirty_ = true;
                return ev;
            }
        }
    } else if (screen_ == Screen::Settings) {
        if (trophyDisclaimerOpen_) {
            Rect panel{(kW - 1100) / 2, (kH - 520) / 2 - 30, 1100, 520};
            constexpr int kBtnW = 260, kBtnH = 58, kBtnGap = 40;
            int totalBtnsW = 2 * kBtnW + kBtnGap;
            int btnStartX = panel.x + (panel.w - totalBtnsW) / 2;
            int btnY = panel.y + panel.h - 90;
            Rect btn0{btnStartX, btnY, kBtnW, kBtnH};
            Rect btn1{btnStartX + kBtnW + kBtnGap, btnY, kBtnW, kBtnH};
            auto inRect = [&](const Rect& r) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
            if (inRect(btn0)) {
                settings_.syncTrophies = true;
                trophyDisclaimerOpen_ = false;
                dirty_ = true;
                ev.action = Action::SyncTrophies;
                ev.settings = settings_;
            } else if (inRect(btn1) || !inRect(panel)) {
                trophyDisclaimerOpen_ = false;
                dirty_ = true;
            }
            return ev;
        }
        if (removeTrophiesConfirmOpen_) {
            Rect panel{(kW - 1100) / 2, (kH - 480) / 2 - 30, 1100, 480};
            constexpr int kBtnW = 260, kBtnH = 58, kBtnGap = 40;
            int totalBtnsW = 2 * kBtnW + kBtnGap;
            int btnStartX = panel.x + (panel.w - totalBtnsW) / 2;
            int btnY = panel.y + panel.h - 90;
            Rect btn0{btnStartX, btnY, kBtnW, kBtnH};
            Rect btn1{btnStartX + kBtnW + kBtnGap, btnY, kBtnW, kBtnH};
            auto inRect = [&](const Rect& r) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
            if (inRect(btn0)) {
                settings_.syncTrophies = false;
                removeTrophiesConfirmOpen_ = false;
                dirty_ = true;
                ev.action = Action::RemoveTrophies;
                ev.settings = settings_;
            } else if (inRect(btn1) || !inRect(panel)) {
                removeTrophiesConfirmOpen_ = false;
                dirty_ = true;
            }
            return ev;
        }
        if (tester_ == Tester::SignInCheck) {
            const auto& r = kSignInCheckAction;
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
                requestSignInCheck(ev, true);
            return ev;
        }
        if (tester_ != Tester::None || pickerOpen_) {
            return ev;
        }
        const int rowH = settingsRowH(settings_.uiScale);
        const int gap = settingsGap(settings_.uiScale);
        const int groupGap = settingsGroupGap(settings_.uiScale);
        const int clipBottom = settingsClipBottom(settings_.uiScale);
        if (dropdownOpen_) {
            auto options = settingOptions(settingsRow_);
            constexpr int kItemH = 62, kListW = 640;
            int n = static_cast<int>(options.size());
            clampSettingsDropdown(n);
            if (!dropdownOpen_) {
                dirty_ = true;
                return ev;
            }
            int visible = std::min(n, kSettingsDropdownVisible);
            Rect panel{kMargin + kSettingsRowW - kListW, 184, kListW, visible * kItemH + 16};
            int curY = kSettingsListTop - static_cast<int>(std::lround(settingsScrollY_));
            for (const auto& [i, groupStart] : visibleSettingsRows(caps_, xboxConnectedForUiLocked())) {
                if (groupStart) curY += groupGap;
                if (i == settingsRow_) {
                    panel.y = curY + rowH + 8;
                    break;
                }
                curY += rowH + gap;
            }
            if (panel.y + panel.h > kH - 100) panel.y = std::max(120, kH - 100 - panel.h);

            if (x >= panel.x && x < panel.x + panel.w && y >= panel.y && y < panel.y + panel.h) {
                for (int k = 0; k < visible; ++k) {
                    int i = dropdownTop_ + k;
                    Rect item{panel.x + 8, panel.y + 8 + k * kItemH, panel.w - 16, kItemH};
                    if (x >= item.x && x < item.x + item.w && y >= item.y && y < item.y + item.h) {
                        int before = settingSelected(settingsRow_);
                        applySetting(settingsRow_, i);
                        dropdownOpen_ = false;
                        dirty_ = true;
                        if (settingsRow_ == 6 && i == 1) {
                            openColourPicker(before);
                        } else if (settingsRow_ != 8 && i != before) {
                            ev.action = settingsRow_ == 27 ? Action::StoreCountry : Action::SettingsChanged;
                            ev.settings = settings_;
                        }
                        return ev;
                    }
                }
            } else {
                dropdownOpen_ = false;
                settingsScrollY_ = 0.0f;
                dirty_ = true;
                return ev;
            }
        }
        int curY = kSettingsListTop - static_cast<int>(std::lround(settingsScrollY_));
        for (const auto& [i, groupStart] : visibleSettingsRows(caps_, xboxConnectedForUiLocked())) {
            if (groupStart) curY += groupGap;
            if (x >= kMargin && x < kMargin + kSettingsRowW && y >= curY && y < curY + rowH &&
                y >= kSettingsClipTop && y < clipBottom) {
                settingsRow_ = i;
                if (i == 14) {
                    openPadTester();
                    return ev;
                } else if (i == 3 || i == 4 || i == 12) {
                    openTester(i == 3 ? Tester::Sticks : i == 4 ? Tester::Triggers : Tester::Keys);
                    return ev;
                } else if (i == 17) {
                    openTester(Tester::SignInCheck);
                    requestSignInCheck(ev, false);
                    return ev;
                } else if (i == 18) {
                    openTester(Tester::NetworkTest);
                    ev.action = Action::RunNetworkTest;
                    return ev;
                } else if (i == 24) {
                    if (!settings_.syncTrophies) {
                        trophyDisclaimerOpen_ = true;
                        trophyDisclaimerFocus_ = 0;
                    } else {
                        settings_.syncTrophies = false;
                        ev.action = Action::SettingsChanged;
                        ev.settings = settings_;
                    }
                    dirty_ = true;
                    return ev;
                } else if (i == 25) {
                    removeTrophiesConfirmOpen_ = true;
                    removeTrophiesFocus_ = 1;
                    dirty_ = true;
                    return ev;
                } else if (i == 19) {
                    openTester(Tester::Donation);
                    return ev;
                } else if (i == 7) {
                    if (!caps_.selfUpdate) {
                        if (caps_.openUrl) {
                            ev.action = Action::OpenUrl;
                            ev.url = kReleasesPage;
                        }
                    } else if (!updateAvailable_.empty() && !updateChecking_) {
                        ev.action = Action::UpdateNow;
                        ev.settings = settings_;
                    }
                    return ev;
                } else if (i == 10) {
                    const int rowX = compact43_ ? 264 : kMargin;
                    const int rowW = compact43_ ? 1392 : kSettingsRowW;
                    const int valRight = rowX + rowW - 28;
                    const int valAreaW = fonts_.scaleMetric(165);
                    const int barRight = valRight - valAreaW - 24;
                    const int barW = 360;
                    const int barLeft = barRight - barW;
                    const int before = settingSelected(10);
                    int next = before;
                    if (x >= barLeft - 12 && x <= barRight + 12) {
                        float t = std::clamp(static_cast<float>(x - barLeft) / static_cast<float>(barW), 0.0f, 1.0f);
                        next = std::clamp(static_cast<int>(std::lround(t * static_cast<float>(kBitrateAutoIndex))), 0, kBitrateAutoIndex);
                    } else {
                        int n = static_cast<int>(settingOptions(10).size());
                        if (n > 0) next = (before + 1) % n;
                    }
                    if (next != before) {
                        applySetting(10, next);
                        ev.action = Action::SettingsChanged;
                        ev.settings = settings_;
                        dirty_ = true;
                    }
                    return ev;
                } else if (i == kAccountCenterSetting) {
                    accountCenterReturnScreen_ = Screen::Settings;
                    screen_ = Screen::AccountCenter;
                    accountCenterFocus_ = 0;
                    accountCenterScrollY_ = 0.0f;
                    dirty_ = true;
                    return ev;
                } else if (i == 23) {
                    return ev;
                } else if (i == 5) {
                    settings_.circleConfirms = !settings_.circleConfirms;
                    ev.action = Action::SettingsChanged;
                    ev.settings = settings_;
                    dirty_ = true;
                    return ev;
                } else {
                    auto opts = settingOptions(i);
                    if (opts.size() > 2) {
                        dropdownOpen_ = true;
                        dropdownIndex_ = settingSelected(i);
                        dropdownTop_ = std::max(0, dropdownIndex_ - 4);
                        dirty_ = true;
                        return ev;
                    }
                    if (changeSetting(1) && i != 8) {
                        ev.action = Action::SettingsChanged;
                        ev.settings = settings_;
                    }
                    dirty_ = true;
                    return ev;
                }
            }
            curY += rowH + gap;
        }
    }
    return ev;
}

UiEvent AppUi::onMouseWheel(float dx, float dy) {
    std::lock_guard<std::mutex> lock(mutex_);
    UiEvent ev;
    mouseCursorVisible_ = true;
    mouseCursorVisibleUntil_ = platform::nowMs() + 3000;
    dirty_ = true;
    if (screen_ == Screen::Streaming || screen_ == Screen::Splash) {
        return ev;
    }
    if (screen_ == Screen::Loft && !reportOpen_) {
        if (loft_) {
            const uint64_t nowMs = platform::nowMs();
            if (nowMs > loftLastWheelMs_ + 260 || (loftWheelAccumY_ * dy < 0.0f)) {
                loftWheelAccumY_ = 0.0f;
            }
            loftLastWheelMs_ = nowMs;
            loftWheelAccumY_ += dy;
            int wheelDelta = 0;
            if (std::abs(loftWheelAccumY_) >= 1.0f) {
                if (nowMs >= loftLastWheelStepMs_ + 55) {
                    wheelDelta = (loftWheelAccumY_ > 0.0f) ? 1 : -1;
                    loftWheelAccumY_ = 0.0f;
                    loftLastWheelStepMs_ = nowMs;
                } else {
                    loftWheelAccumY_ = std::clamp(loftWheelAccumY_, -1.0f, 1.0f);
                }
            }
            if (wheelDelta != 0) {
                loft_->handlePointer(static_cast<int>(std::lround(mouseCursorX_)),
                                     static_cast<int>(std::lround(mouseCursorY_)),
                                     false, wheelDelta);
                finishLoftInputLocked();
            }
        }
        return ev;
    }
    if (screen_ == Screen::Home && updatePrompt_ && showingUpdateNotes_) {
        updateNotesScroll_ = std::clamp(updateNotesScroll_ - static_cast<int>(dy * 2), 0, updateNotesMaxScroll_);
        dirty_ = true;
        return ev;
    }
    if (screen_ == Screen::Home && searching_ && !updatePrompt_ && !quitPrompt_ && !reportOpen_) {
        if (filterList_ >= 0) {
            auto options = filterOptions(static_cast<Filter>(filterList_));
            const int n = static_cast<int>(options.size());
            constexpr int kVisible = 9;
            if (n > 0) {
                const int maxTop = std::max(0, n - kVisible);
                filterListTop_ = std::clamp(filterListTop_ - static_cast<int>(std::lround(dy)), 0, maxTop);
                const int lastVis = std::min(n - 1, filterListTop_ + kVisible - 1);
                filterListIndex_ = std::clamp(filterListIndex_, filterListTop_, lastVis);
                dirty_ = true;
            }
        } else if (!results_.empty()) {
            const int resultCols = compact43_ ? 2 : kResultCols;
            int totalRows = (static_cast<int>(results_.size()) + resultCols - 1) / resultCols;
            float maxScroll = std::max(0.0f, static_cast<float>(totalRows * kGridPitchY - (kH - kGridTop - 80)));
            resultScroll_.target = std::clamp(resultScroll_.target - dy * 140.0f, 0.0f, maxScroll);
            animating_ = true;
            dirty_ = true;
        }
        return ev;
    }
    if (screen_ == Screen::Home && !searching_ && !updatePrompt_ && !quitPrompt_ && !reportOpen_) {
        if (tab_ == Tab::Library) {
            const LibraryLayout& L = libraryLayout();
            float maxScroll = L.rowY.empty() ? 0.0f : static_cast<float>(std::max(0, L.rowY.back() + kGridPitchY - (kH - kLibraryTop)));
            gridScroll_.target = std::clamp(gridScroll_.target - dy * 140.0f, 0.0f, maxScroll);
            animating_ = true;
            dirty_ = true;
        } else if (tab_ == Tab::GamePass) {
            if (!rows_.empty()) {
                const GameRow& curRow = rows_[static_cast<size_t>(focusRow_)];
                if (curRow.isGrid) {
                    int totalRows = (static_cast<int>(curRow.tiles.size()) + kLibraryCols - 1) / kLibraryCols;
                    float maxScroll = std::max(0.0f, static_cast<float>(totalRows * kGridPitchY - (kH - kRowTop - 48)));
                    if (dy > 0 && rowScroll_[static_cast<size_t>(focusRow_)].target <= 0.0f) {
                        if (focusRow_ > 0) {
                            moveHomeRowLocked(focusRow_ - 1);
                            retarget();
                            animating_ = true;
                            dirty_ = true;
                        }
                    } else {
                        rowScroll_[static_cast<size_t>(focusRow_)].target =
                            std::clamp(rowScroll_[static_cast<size_t>(focusRow_)].target - dy * 140.0f, 0.0f, maxScroll);
                        animating_ = true;
                        dirty_ = true;
                    }
                } else {
                    if (std::abs(dy) > std::abs(dx)) {
                        int nextRow = std::clamp(static_cast<int>(rowY_.target - dy), 0, static_cast<int>(rows_.size()) - 1);
                        if (nextRow != focusRow_) {
                            moveHomeRowLocked(nextRow);
                            retarget();
                            animating_ = true;
                            dirty_ = true;
                        }
                    } else if (dx != 0.0f) {
                        float maxScroll = std::max(0.0f, static_cast<float>(static_cast<int>(curRow.tiles.size()) * kCardPitch - (kW - kMargin)));
                        rowScroll_[static_cast<size_t>(focusRow_)].target =
                            std::clamp(rowScroll_[static_cast<size_t>(focusRow_)].target - dx * 160.0f, 0.0f, maxScroll);
                        animating_ = true;
                        dirty_ = true;
                    }
                }
            }
        }
    } else if (screen_ == Screen::Details && achievementsOpen_) {
        achScroll_ = std::max(0, achScroll_ - static_cast<int>(dy * 3));
        dirty_ = true;
    } else if (screen_ == Screen::Settings && !dropdownOpen_ && tester_ == Tester::None && !pickerOpen_ && !trophyDisclaimerOpen_) {
        float maxScroll = settingsMaxScroll(caps_, settings_.uiScale, xboxConnectedForUiLocked());
        settingsScrollY_ = std::clamp(settingsScrollY_ - dy * 120.0f, 0.0f, maxScroll);
        dirty_ = true;
    } else if (screen_ == Screen::AccountCenter && oskMode_ == OskMode::None) {
        float maxScroll = accountCenterMaxScrollLocked();
        accountCenterScrollY_ = std::clamp(accountCenterScrollY_ - dy * 120.0f, 0.0f, maxScroll);
        dirty_ = true;
    }
    return ev;
}

UiEvent AppUi::onTouch(const app::shell::TouchEvent& ev) {
    std::unique_lock<std::mutex> lock(mutex_);
    UiEvent uiEv;
    if (screen_ == Screen::Streaming || screen_ == Screen::Splash) return uiEv;

    uint64_t now = platform::nowMs();
    if (screen_ == Screen::Loft && loft_ && loft_->handleTouch(ev)) {
        finishLoftInputLocked();
        if (touchTracker_.active && touchTracker_.fingerId == ev.fingerId) touchTracker_ = {};
        return uiEv;
    }
    constexpr float kTouchSlopSq = 256.0f; // 16px threshold

    if (ev.kind == app::shell::TouchEvent::Kind::Down) {
        if (!touchTracker_.active) {
            touchTracker_.active = true;
            touchTracker_.fingerId = ev.fingerId;
            touchTracker_.startX = touchTracker_.lastX = ev.x;
            touchTracker_.startY = touchTracker_.lastY = ev.y;
            touchTracker_.startTimeMs = touchTracker_.lastTimeMs = now;
            touchTracker_.isDragging = false;
            touchTracker_.velocityX = touchTracker_.velocityY = 0.0f;
        }
        return uiEv;
    }

    if (!touchTracker_.active || touchTracker_.fingerId != ev.fingerId) return uiEv;

    if (ev.kind == app::shell::TouchEvent::Kind::Motion) {
        float dx = ev.x - touchTracker_.lastX;
        float dy = ev.y - touchTracker_.lastY;
        float totalDistSq = (ev.x - touchTracker_.startX) * (ev.x - touchTracker_.startX) +
                            (ev.y - touchTracker_.startY) * (ev.y - touchTracker_.startY);

        if (!touchTracker_.isDragging && totalDistSq >= kTouchSlopSq) {
            touchTracker_.isDragging = true;
        }

        if (touchTracker_.isDragging) {
            float dt = std::max(1.0f, static_cast<float>(now - touchTracker_.lastTimeMs));
            touchTracker_.velocityY = 0.8f * touchTracker_.velocityY + 0.2f * (dy / dt);
            touchTracker_.velocityX = 0.8f * touchTracker_.velocityX + 0.2f * (dx / dt);

            const int searchMargin = compact43_ ? 264 : kMargin;
            const int kbW = kKeyCols * (kKeyW + kKeyGap) - kKeyGap;
            const int resultsX = compact43_ ? (searchMargin + kbW + 32) : kResultsX;
            const int resultCols = compact43_ ? 2 : kResultCols;
            if (screen_ == Screen::Home && searching_ && touchTracker_.startX >= resultsX) {
                int totalRows = (static_cast<int>(results_.size()) + resultCols - 1) / resultCols;
                float maxScroll = std::max(0.0f, static_cast<float>(totalRows * kGridPitchY - (kH - kGridTop - 80)));
                resultScroll_.target = std::clamp(resultScroll_.target - dy, 0.0f, maxScroll);
                resultScroll_.value = resultScroll_.target;
                animating_ = true;
                dirty_ = true;
            } else if (screen_ == Screen::Home && !searching_ && !updatePrompt_ && !quitPrompt_ && !reportOpen_) {
                if (tab_ == Tab::Library) {
                    const LibraryLayout& L = libraryLayout();
                    float maxScroll = L.rowY.empty() ? 0.0f : static_cast<float>(std::max(0, L.rowY.back() + kGridPitchY - (kH - kLibraryTop)));
                    gridScroll_.target = std::clamp(gridScroll_.target - dy, 0.0f, maxScroll);
                    gridScroll_.value = gridScroll_.target; // 1:1 finger tracking
                    animating_ = true;
                    dirty_ = true;
                } else if (tab_ == Tab::GamePass && !rows_.empty()) {
                    const GameRow& curRow = rows_[static_cast<size_t>(focusRow_)];
                    if (curRow.isGrid) {
                        int totalRows = (static_cast<int>(curRow.tiles.size()) + kLibraryCols - 1) / kLibraryCols;
                        float maxScroll = std::max(0.0f, static_cast<float>(totalRows * kGridPitchY - (kH - kRowTop - 48)));
                        if (dy > 0 && rowScroll_[static_cast<size_t>(focusRow_)].target <= 0.0f) {
                            // User is at top of grid and dragging down -> scroll back out to shelf above!
                            if (focusRow_ > 0) {
                                --focusRow_;
                                rowY_.target = std::clamp(static_cast<float>(focusRow_) - dy / static_cast<float>(kRowPitch),
                                                          0.0f, static_cast<float>(rows_.size() - 1));
                                rowY_.value = rowY_.target;
                                animating_ = true;
                                dirty_ = true;
                            }
                        } else {
                            float prevTarget = rowScroll_[static_cast<size_t>(focusRow_)].target;
                            float nextTarget = std::clamp(prevTarget - dy, 0.0f, maxScroll);
                            rowScroll_[static_cast<size_t>(focusRow_)].target = nextTarget;
                            rowScroll_[static_cast<size_t>(focusRow_)].value = nextTarget;
                            animating_ = true;
                            dirty_ = true;
                            if (dy > 0 && prevTarget > 0.0f && nextTarget == 0.0f && focusRow_ > 0) {
                                float overshoot = dy - prevTarget;
                                if (overshoot > 4.0f) {
                                    --focusRow_;
                                    rowY_.target = std::clamp(static_cast<float>(focusRow_) - overshoot / static_cast<float>(kRowPitch),
                                                              0.0f, static_cast<float>(rows_.size() - 1));
                                    rowY_.value = rowY_.target;
                                }
                            }
                        }
                    } else {
                        // Ribbon shelf: vertical drags move shelves, horizontal drags scroll cards
                        if (std::abs(dy) > std::abs(dx)) {
                            rowY_.target = std::clamp(rowY_.target - dy / static_cast<float>(kRowPitch),
                                                      0.0f, static_cast<float>(rows_.size() - 1));
                            rowY_.value = rowY_.target;
                            animating_ = true;
                            dirty_ = true;
                        } else {
                            float maxScroll = static_cast<float>(std::max(0, static_cast<int>(curRow.tiles.size()) * kCardPitch - kW));
                            rowScroll_[static_cast<size_t>(focusRow_)].target =
                                std::clamp(rowScroll_[static_cast<size_t>(focusRow_)].target - dx, 0.0f, maxScroll);
                            rowScroll_[static_cast<size_t>(focusRow_)].value = rowScroll_[static_cast<size_t>(focusRow_)].target;
                            animating_ = true;
                            dirty_ = true;
                        }
                    }
                }
            } else if (screen_ == Screen::Home && updatePrompt_ && showingUpdateNotes_) {
                updateNotesScroll_ = std::clamp(updateNotesScroll_ - static_cast<int>(dy), 0, updateNotesMaxScroll_);
                dirty_ = true;
            } else if (screen_ == Screen::Details && achievementsOpen_) {
                achScroll_ = std::max(0, achScroll_ - static_cast<int>(dy));
                dirty_ = true;
            } else if (screen_ == Screen::AccountCenter && oskMode_ == OskMode::None) {
                float maxScroll = accountCenterMaxScrollLocked();
                accountCenterScrollY_ = std::clamp(accountCenterScrollY_ - dy, 0.0f, maxScroll);
                dirty_ = true;
            } else if (screen_ == Screen::Settings && !dropdownOpen_ && tester_ == Tester::None && !pickerOpen_ && !trophyDisclaimerOpen_) {
                float maxScroll = settingsMaxScroll(caps_, settings_.uiScale, xboxConnectedForUiLocked());
                settingsScrollY_ = std::clamp(settingsScrollY_ - dy, 0.0f, maxScroll);
                dirty_ = true;

                // Finger drag moves highlight cursor with the finger/scroll
                const int rowH = settingsRowH(settings_.uiScale);
                const int gap = settingsGap(settings_.uiScale);
                const int groupGap = settingsGroupGap(settings_.uiScale);
                int curY = kSettingsListTop - static_cast<int>(std::lround(settingsScrollY_));
                auto rows = visibleSettingsRows(caps_, xboxConnectedForUiLocked());
                for (const auto& [i, groupStart] : rows) {
                    if (groupStart) curY += groupGap;
                    if (ev.y >= curY && ev.y < curY + rowH) {
                        if (settingsRow_ != i) {
                            settingsRow_ = i;
                            resetSettingsHoldStart_ = 0;
                        }
                        break;
                    }
                    curY += rowH + gap;
                }
            }
        }
        touchTracker_.lastX = ev.x;
        touchTracker_.lastY = ev.y;
        touchTracker_.lastTimeMs = now;
        return uiEv;
    }

    if (ev.kind == app::shell::TouchEvent::Kind::Up) {
        if (touchTracker_.isDragging) {
            // Apply inertial deceleration if released with velocity
            if (std::abs(touchTracker_.velocityY) > 0.3f) {
                float flingDelta = touchTracker_.velocityY * 220.0f;
                const int searchMargin = compact43_ ? 264 : kMargin;
                const int kbW = kKeyCols * (kKeyW + kKeyGap) - kKeyGap;
                const int resultsX = compact43_ ? (searchMargin + kbW + 32) : kResultsX;
                const int resultCols = compact43_ ? 2 : kResultCols;
                if (screen_ == Screen::Home && searching_ && touchTracker_.startX >= resultsX) {
                    int totalRows = (static_cast<int>(results_.size()) + resultCols - 1) / resultCols;
                    float maxScroll = std::max(0.0f, static_cast<float>(totalRows * kGridPitchY - (kH - kGridTop - 80)));
                    resultScroll_.target = std::clamp(resultScroll_.target - flingDelta, 0.0f, maxScroll);
                    animating_ = true;
                    dirty_ = true;
                } else if (tab_ == Tab::Library) {
                    const LibraryLayout& L = libraryLayout();
                    float maxScroll = L.rowY.empty() ? 0.0f : static_cast<float>(std::max(0, L.rowY.back() + kGridPitchY - (kH - kLibraryTop)));
                    gridScroll_.target = std::clamp(gridScroll_.target - flingDelta, 0.0f, maxScroll);
                    animating_ = true;
                    dirty_ = true;
                } else if (tab_ == Tab::GamePass && !rows_.empty()) {
                    const GameRow& curRow = rows_[static_cast<size_t>(focusRow_)];
                    if (curRow.isGrid) {
                        int totalRows = (static_cast<int>(curRow.tiles.size()) + kLibraryCols - 1) / kLibraryCols;
                        float maxScroll = std::max(0.0f, static_cast<float>(totalRows * kGridPitchY - (kH - kRowTop - 48)));
                        if (flingDelta < 0.0f && rowScroll_[static_cast<size_t>(focusRow_)].target - flingDelta < 0.0f && focusRow_ > 0) {
                            rowScroll_[static_cast<size_t>(focusRow_)].target = 0.0f;
                            --focusRow_;
                            rowY_.target = static_cast<float>(focusRow_);
                        } else {
                            rowScroll_[static_cast<size_t>(focusRow_)].target =
                                std::clamp(rowScroll_[static_cast<size_t>(focusRow_)].target - flingDelta, 0.0f, maxScroll);
                        }
                        animating_ = true;
                        dirty_ = true;
                    }
                } else if (screen_ == Screen::AccountCenter && oskMode_ == OskMode::None) {
                    float maxScroll = accountCenterMaxScrollLocked();
                    accountCenterScrollY_ = std::clamp(accountCenterScrollY_ - flingDelta, 0.0f, maxScroll);
                    dirty_ = true;
                } else if (screen_ == Screen::Settings && !dropdownOpen_ && tester_ == Tester::None && !pickerOpen_ && !trophyDisclaimerOpen_) {
                    float maxScroll = settingsMaxScroll(caps_, settings_.uiScale, xboxConnectedForUiLocked());
                    settingsScrollY_ = std::clamp(settingsScrollY_ - flingDelta, 0.0f, maxScroll);
                    dirty_ = true;
                }
            }
            // Reconcile cursors upon touch drag release without snapping back
            if (screen_ == Screen::Home && !searching_ && !updatePrompt_ && !quitPrompt_ && !reportOpen_) {
                if (tab_ == Tab::Library) {
                    int topRow = std::max(0, static_cast<int>((gridScroll_.target + 20) / kGridPitchY));
                    const LibraryLayout& L = libraryLayout();
                    if (topRow < static_cast<int>(L.rowFirst.size())) {
                        gridFocus_ = L.rowFirst[static_cast<size_t>(topRow)];
                    }
                } else if (tab_ == Tab::GamePass && !rows_.empty()) {
                    focusRow_ = std::clamp(static_cast<int>(std::lround(rowY_.target)), 0, static_cast<int>(rows_.size()) - 1);
                    if (rows_[static_cast<size_t>(focusRow_)].isGrid) {
                        retarget();
                    } else {
                        rowY_.target = static_cast<float>(focusRow_);
                    }
                    animating_ = true;
                    dirty_ = true;
                }
            } else if (screen_ == Screen::Settings && !dropdownOpen_ && tester_ == Tester::None && !pickerOpen_ && !trophyDisclaimerOpen_) {
                const int rowH = settingsRowH(settings_.uiScale);
                const int gap = settingsGap(settings_.uiScale);
                const int groupGap = settingsGroupGap(settings_.uiScale);
                const int clipBottom = settingsClipBottom(settings_.uiScale);
                auto rows = visibleSettingsRows(caps_, xboxConnectedForUiLocked());
                int curY = kSettingsListTop - static_cast<int>(std::lround(settingsScrollY_));
                int focusedY = -1;
                int firstVisibleRow = -1;
                int lastVisibleRow = -1;
                for (const auto& [i, groupStart] : rows) {
                    if (groupStart) curY += groupGap;
                    if (i == settingsRow_) focusedY = curY;
                    if (curY >= kSettingsClipTop && curY + rowH <= clipBottom) {
                        if (firstVisibleRow < 0) firstVisibleRow = i;
                        lastVisibleRow = i;
                    }
                    curY += rowH + gap;
                }
                if (focusedY < kSettingsClipTop && firstVisibleRow >= 0) {
                    settingsRow_ = firstVisibleRow;
                    dirty_ = true;
                } else if (focusedY + rowH > clipBottom && lastVisibleRow >= 0) {
                    settingsRow_ = lastVisibleRow;
                    dirty_ = true;
                }
            }
            touchTracker_.active = false;
        } else {
            // Tap detected! Route to handlePointerDown without showing mouse cursor
            float tapX = touchTracker_.startX;
            float tapY = touchTracker_.startY;
            touchTracker_.active = false;
            lock.unlock();
            uiEv = handlePointerDown(tapX, tapY, 1, false);
        }
        return uiEv;
    }

    if (ev.kind == app::shell::TouchEvent::Kind::Cancel) {
        touchTracker_.active = false;
        return uiEv;
    }

    return uiEv;
}

UiEvent AppUi::handle(const NavInput& in) {
    std::unique_lock<std::mutex> lock(mutex_);
    std::function<void()> nudge;
    UiEvent ev = handleLocked(in, lock, nudge);
    if (lock.owns_lock()) lock.unlock();
    if (nudge) nudge();
    return ev;
}

UiEvent AppUi::handleLocked(const NavInput& in, std::unique_lock<std::mutex>& lock, std::function<void()>& outNudge) {
    UiEvent ev;
    if (screen_ == Screen::Splash) {
        if (pendingSignInSplash_ && (in.back || in.esc)) {
            ev.action = Action::CancelSignIn;
            pendingSignInSplash_ = false;
            screen_ = (accountStatus_.xboxConnected || accountStatus_.gfnConnected)
                          ? Screen::AccountCenter
                          : Screen::Onboarding;
            dirty_ = true;
        }
        return ev;
    }
    if (reportOpen_) {  // the report's QR code: Circle (or Cross) closes it
        if (in.accept && caps_.openUrl) {
            // A desktop: Cross opens the form in the browser (the panel stays).
            ev.action = Action::OpenUrl;
            ev.url = reportUrl_;
        } else if (in.back || in.accept) {
            reportOpen_ = false, dirty_ = true;
        }
        return ev;
    }
    if (screen_ == Screen::Home && updatePrompt_) {
        if (showingUpdateNotes_) {
            if (in.up) {
                if (updateNotesScroll_ > 0) {
                    --updateNotesScroll_;
                    dirty_ = true;
                }
            } else if (in.down) {
                if (updateNotesScroll_ < updateNotesMaxScroll_) {
                    ++updateNotesScroll_;
                    dirty_ = true;
                }
            } else if (in.l1 || in.l2) {
                if (updateNotesScroll_ > 0) {
                    updateNotesScroll_ = std::max(0, updateNotesScroll_ - 5);
                    dirty_ = true;
                }
            } else if (in.r1 || in.r2) {
                if (updateNotesScroll_ < updateNotesMaxScroll_) {
                    updateNotesScroll_ = std::min(updateNotesMaxScroll_, updateNotesScroll_ + 5);
                    dirty_ = true;
                }
            } else if (in.scrollRows != 0) {
                int next = std::clamp(updateNotesScroll_ + in.scrollRows, 0, updateNotesMaxScroll_);
                if (next != updateNotesScroll_) {
                    updateNotesScroll_ = next;
                    dirty_ = true;
                }
            } else if (in.back || in.accept || in.square) {
                showingUpdateNotes_ = false;
                dirty_ = true;
            }
            return ev;
        }
        // 3 buttons: 0 Update now, 1 What's new, 2 Not now
        if (in.square) {
            showingUpdateNotes_ = true;
            updateNotesScroll_ = 0;
            formatUpdateNotes();
            dirty_ = true;
            return ev;
        }
        if (in.left) {
            promptFocus_ = (promptFocus_ + 2) % 3;
            dirty_ = true;
        } else if (in.right) {
            promptFocus_ = (promptFocus_ + 1) % 3;
            dirty_ = true;
        }
        if (in.accept) {
            if (promptFocus_ == 0) {
                ev.action = Action::UpdateNow;
                updatePrompt_ = false;
                dirty_ = true;
            } else if (promptFocus_ == 1) {
                showingUpdateNotes_ = true;
                updateNotesScroll_ = 0;
                formatUpdateNotes();
                dirty_ = true;
            } else {
                ev.action = Action::UpdateLater;
                updatePrompt_ = false;
                dirty_ = true;
            }
        } else if (in.back) {
            ev.action = Action::UpdateLater;
            updatePrompt_ = false;
            dirty_ = true;
        }
        return ev;
    }
    if (countryPickerOpen_) {
        // "Sign in as another country": up / down, Cross signs in as the
        // one chosen, Circle closes it unchanged.
        int n = 1 + static_cast<int>(std::size(kLoginCountries));
        if (in.down && countryIndex_ + 1 < n) ++countryIndex_, dirty_ = true;
        if (in.up && countryIndex_ > 0) --countryIndex_, dirty_ = true;
        if (in.accept) {
            settings_.loginCountry = countryIndex_ ? kLoginCountries[countryIndex_ - 1] : "";
            ev.action = Action::LoginCountry;
            ev.settings = settings_;
        }
        if (in.accept || in.back) countryPickerOpen_ = false, dirty_ = true;
        return ev;
    }
    if (oskMode_ != OskMode::None) {
        handleOskModal(in, ev);
        return ev;
    }
    switch (screen_) {
        case Screen::Home:
            if (quitPrompt_) {  // two buttons, Close / Cancel: left / right picks, Cross presses, Circle cancels
                if (in.left || in.right) promptFocus_ = in.left ? 0 : 1, dirty_ = true;
                if (in.accept && promptFocus_ == 0) ev.action = Action::Quit;
                if (in.accept || in.back) quitPrompt_ = false, dirty_ = true;
                break;
            }
            if (in.back && !searching_ && returnFromLoftTvLocked()) break;
            // A desktop window has no system menu to close it from (fullscreen,
            // a controller in hand): Circle / Esc at the top of the home screen
            // asks. On the PS5 the system closes the app; Circle does nothing here.
            if (caps_.desktopWindow && in.back && !searching_) {
                quitPrompt_ = true;
                promptFocus_ = 1;  // Cancel first: a second Circle / Esc never closes by accident
                dirty_ = true;
                break;
            }
            handleHome(in, ev, outNudge);
            break;
        case Screen::Onboarding:
            handleOnboarding(in, ev);
            break;
        case Screen::AccountCenter:
            if (oskMode_ != OskMode::None) {
                handleOskModal(in, ev);
                break;
            }
            handleAccountCenter(in, ev);
            break;
        case Screen::SignIn:
            if (oskMode_ != OskMode::None) {
                handleOskModal(in, ev);
                break;
            }
            if (signInProvider_ == provider::ProviderKind::GeForceNow) {
                if (in.accept && caps_.openUrl && !codeUrl_.empty()) {
                    if (in.nowMs >= signInBrowserFeedbackUntilMs_ || in.nowMs + 1500 < signInBrowserFeedbackUntilMs_) {
                        signInBrowserFeedbackUntilMs_ = in.nowMs + 3000;
                        ev.action = Action::OpenUrl;
                        ev.url = codeUrl_;
                        dirty_ = true;
                    }
                } else if (in.back || in.esc) {
                    ev.action = Action::CancelSignIn;
                    pendingSignInSplash_ = false;
                    screen_ = (accountStatus_.xboxConnected || accountStatus_.gfnConnected)
                                  ? Screen::AccountCenter
                                  : Screen::Onboarding;
                    dirty_ = true;
                }
                break;
            }
            // Desktop or touchscreen Android: Cross/A opens the sign-in page in the browser.
            if (in.accept && (caps_.openUrl || platform::hasTouchscreen())) {
                if (in.nowMs >= signInBrowserFeedbackUntilMs_ || in.nowMs + 1500 < signInBrowserFeedbackUntilMs_) {
                    signInBrowserFeedbackUntilMs_ = in.nowMs + 3000;
                    ev.action = Action::OpenUrl;
                    ev.url = codeUrl_.empty() ? "https://www.microsoft.com/link" : codeUrl_;
                    if (!code_.empty() && ev.url.find("otc=") == std::string::npos) {
                        ev.url += (ev.url.find('?') == std::string::npos ? "?otc=" : "&otc=") + code_;
                    }
                    dirty_ = true;
                }
            } else if (in.back || in.esc) {
                ev.action = Action::CancelSignIn;
                pendingSignInSplash_ = false;
                screen_ = (accountStatus_.xboxConnected || accountStatus_.gfnConnected)
                              ? Screen::AccountCenter
                              : Screen::Onboarding;
                dirty_ = true;
            }
            break;
        case Screen::Settings:
            if (trophyDisclaimerOpen_) {
                if (in.left || in.right) {
                    trophyDisclaimerFocus_ ^= 1;
                    dirty_ = true;
                } else if (in.back) {
                    trophyDisclaimerOpen_ = false;
                    dirty_ = true;
                } else if (in.accept) {
                    if (trophyDisclaimerFocus_ == 0) {
                        settings_.syncTrophies = true;
                        trophyDisclaimerOpen_ = false;
                        dirty_ = true;
                        ev.action = Action::SyncTrophies;
                        ev.settings = settings_;
                    } else {
                        trophyDisclaimerOpen_ = false;
                        dirty_ = true;
                    }
                }
                break;
            }
            if (removeTrophiesConfirmOpen_) {
                if (in.left || in.right) {
                    removeTrophiesFocus_ ^= 1;
                    dirty_ = true;
                } else if (in.back) {
                    removeTrophiesConfirmOpen_ = false;
                    dirty_ = true;
                } else if (in.accept) {
                    if (removeTrophiesFocus_ == 0) {
                        settings_.syncTrophies = false;
                        removeTrophiesConfirmOpen_ = false;
                        dirty_ = true;
                        ev.action = Action::RemoveTrophies;
                        ev.settings = settings_;
                    } else {
                        removeTrophiesConfirmOpen_ = false;
                        dirty_ = true;
                    }
                }
                break;
            }
            if (pickerOpen_) {
                handleColourPicker(in);
                if (!pickerOpen_ && in.accept) {
                    ev.action = Action::SettingsChanged;
                    ev.settings = settings_;
                }
                break;
            }
            if (tester_ == Tester::SignInCheck) {
                if (in.back) {
                    tester_ = Tester::None;
                    if (signInCheckFromAccountCenter_) {
                        signInCheckFromAccountCenter_ = false;
                        screen_ = Screen::AccountCenter;
                    }
                    dirty_ = true;
                } else if (in.accept) {
                    requestSignInCheck(ev, true);
                }
                break;
            }
            if (tester_ == Tester::NetworkTest) {
                if (in.back) {
                    tester_ = Tester::None;
                    dirty_ = true;
                } else if (in.accept && !networkTest_.running) {
                    networkTest_.running = true;
                    networkTest_.natStatus = "Probing UDP STUN...";
                    for (auto& reg : networkTest_.regions) {
                        reg.rttMs = -1;
                        reg.jitterMs = -1;
                    }
                    dirty_ = true;
                    ev.action = Action::RunNetworkTest;
                }
                break;
            }
            if (tester_ == Tester::Donation) {
                if (in.back || in.accept) {
                    tester_ = Tester::None;
                    dirty_ = true;
                }
                break;
            }
            if (tester_ != Tester::None) {
                handleTester(in);
                if (tester_ == Tester::None) {
                    ev.action = Action::SettingsChanged;
                    ev.settings = settings_;
                }
                break;
            }
            if (dropdownOpen_) {
                // The list: up / down, Cross picks, Circle closes it unchanged.
                int n = static_cast<int>(settingOptions(settingsRow_).size());
                clampSettingsDropdown(n);
                if (!dropdownOpen_) {
                    dirty_ = true;
                    break;
                }
                if (in.down && dropdownIndex_ + 1 < n) ++dropdownIndex_;
                if (in.up && dropdownIndex_ > 0) --dropdownIndex_;
                int before = settingSelected(settingsRow_);
                if (in.accept) applySetting(settingsRow_, dropdownIndex_);
                if (in.accept || in.back) dropdownOpen_ = false;
                if (in.accept && settingsRow_ == 6 && dropdownIndex_ == 1) {
                    openColourPicker(before);
                } else if (in.accept && settingsRow_ != 8 && dropdownIndex_ != before) {
                    ev.action = settingsRow_ == 27 ? Action::StoreCountry : Action::SettingsChanged;
                    ev.settings = settings_;
                }
                dirty_ = true;
                break;
            }
            if (auto rows = visibleSettingsRows(caps_, xboxConnectedForUiLocked()); !rows.empty()) {  // the rows on screen, in their order
                const int n = static_cast<int>(rows.size());
                int pos = posOf(rows, settingsRow_);
                if (pos < 0) pos = 0;
                if (in.down) {
                    const int next = (pos + 1) % n;
                    settingsRow_ = rows[static_cast<size_t>(next)].row;
                    resetSettingsHoldStart_ = 0;
                    dirty_ = true;
                } else if (in.up) {
                    const int prev = (pos + n - 1) % n;
                    settingsRow_ = rows[static_cast<size_t>(prev)].row;
                    resetSettingsHoldStart_ = 0;
                    dirty_ = true;
                }
                // Keep view scrolled so settingsRow_ is comfortably visible
                const int rowH = settingsRowH(settings_.uiScale);
                const int gap = settingsGap(settings_.uiScale);
                const int groupGap = settingsGroupGap(settings_.uiScale);
                const int clipBottom = settingsClipBottom(settings_.uiScale);
                int unscaledY = kSettingsListTop;
                int focusedY = -1;
                for (const auto& [i, groupStart] : rows) {
                    if (groupStart) unscaledY += groupGap;
                    if (i == settingsRow_) {
                        focusedY = unscaledY;
                        break;
                    }
                    unscaledY += rowH + gap;
                }
                if (focusedY >= 0) {
                    float maxScroll = settingsMaxScroll(caps_, settings_.uiScale, xboxConnectedForUiLocked());
                    float rowScreenY = static_cast<float>(focusedY) - settingsScrollY_;
                    if (rowScreenY < static_cast<float>(kSettingsClipTop + 10)) {
                        settingsScrollY_ = std::clamp(static_cast<float>(focusedY - (kSettingsClipTop + 10)), 0.0f, maxScroll);
                        dirty_ = true;
                    } else if (rowScreenY + rowH > static_cast<float>(clipBottom - 10)) {
                        settingsScrollY_ = std::clamp(static_cast<float>(focusedY + rowH - (clipBottom - 10)), 0.0f, maxScroll);
                        dirty_ = true;
                    }
                }
            }
            if (settingsRow_ == 23) {
                if (in.acceptHeld) {
                    if (!resetSettingsHoldStart_) resetSettingsHoldStart_ = in.nowMs ? in.nowMs : 1;
                    if (in.nowMs - resetSettingsHoldStart_ >= 5000) {
                        ev.action = Action::ResetSettings;
                        resetSettingsHoldStart_ = 0;
                    }
                    animating_ = true;
                    dirty_ = true;
                } else if (resetSettingsHoldStart_) {
                    resetSettingsHoldStart_ = 0;
                    dirty_ = true;
                }
            } else {
                resetSettingsHoldStart_ = 0;
            }
            if (in.right && settingsRow_ != 23 && settingsRow_ != 25) {
                if (changeSetting(+1) && settingsRow_ != 8) {
                    ev.action = settingsRow_ == 27 ? Action::StoreCountry : Action::SettingsChanged;
                    ev.settings = settings_;
                }
            }
            if (in.left && settingsRow_ != 23 && settingsRow_ != 25) {
                if (changeSetting(-1) && settingsRow_ != 8) {
                    ev.action = settingsRow_ == 27 ? Action::StoreCountry : Action::SettingsChanged;
                    ev.settings = settings_;
                }
            }
            if (in.square && settingsRow_ == 16) {
                ev.action = Action::TestQueueAlert;
            }
            if (in.square && settingsRow_ == 24) {
                if (trophySyncing_) {
                    // Sync already in progress; ignore repeated triggers
                } else if (settings_.syncTrophies) {
                    ev.action = Action::SyncTrophies;
                    ev.settings = settings_;
                } else {
                    trophyDisclaimerOpen_ = true;
                    trophyDisclaimerFocus_ = 0;
                    dirty_ = true;
                }
            }
            if (in.accept && settingsRow_ == 14) {
                openPadTester();  // controller buttons: their own screen
            } else if (in.accept && settingsRow_ == 15) {
                openTester(Tester::Gyro);
            } else if (in.accept && (settingsRow_ == 3 || settingsRow_ == 4 || settingsRow_ == 12)) {
                // Dead zone, trigger vibration, keyboard keys: their own screens instead of a list.
                openTester(settingsRow_ == 3 ? Tester::Sticks : settingsRow_ == 4 ? Tester::Triggers : Tester::Keys);
            } else if (in.accept && settingsRow_ == 17) {
                openTester(Tester::SignInCheck);
                requestSignInCheck(ev, false);
            } else if (in.accept && settingsRow_ == 18) {
                openTester(Tester::NetworkTest);
                ev.action = Action::RunNetworkTest;
            } else if (in.accept && settingsRow_ == 24) {
                if (!settings_.syncTrophies) {
                    trophyDisclaimerOpen_ = true;
                    trophyDisclaimerFocus_ = 0;
                    dirty_ = true;
                } else {
                    settings_.syncTrophies = false;
                    dirty_ = true;
                    ev.action = Action::SettingsChanged;
                    ev.settings = settings_;
                }
            } else if (in.accept && settingsRow_ == 25) {
                removeTrophiesConfirmOpen_ = true;
                removeTrophiesFocus_ = 1;
                dirty_ = true;
            } else if (in.accept && settingsRow_ == 19) {
                openTester(Tester::Donation);
            } else if (in.accept && settingsRow_ == 7) {
                // Updates: a newer version is installed (the settings saved
                // first). Where the app doesn't install it, the release's
                // page opens in the browser instead.
                if (!caps_.selfUpdate) {
                    if (caps_.openUrl) {
                        ev.action = Action::OpenUrl;
                        ev.url = kReleasesPage;
                    }
                } else if (!updateAvailable_.empty() && !updateChecking_) {
                    ev.action = Action::UpdateNow;
                    ev.settings = settings_;
                }
            } else if (in.accept && settingsRow_ == 10) {
                // Inline bitrate slider: cycles to next option, no dropdown modal
                int n = static_cast<int>(settingOptions(10).size());
                if (n > 0) {
                    applySetting(10, (settingSelected(10) + 1) % n);
                    ev.action = Action::SettingsChanged;
                    ev.settings = settings_;
                    dirty_ = true;
                }
            } else if (in.accept && settingsRow_ == kAccountCenterSetting) {
                accountCenterReturnScreen_ = Screen::Settings;
                screen_ = Screen::AccountCenter;
                accountCenterFocus_ = 0;
                accountCenterScrollY_ = 0.0f;
                dirty_ = true;
            } else if (in.accept && settingsRow_ == 23) {
                // Handled via hold
            } else if (in.accept) {
                dropdownOpen_ = true;
                dropdownIndex_ = settingSelected(settingsRow_);
                dropdownTop_ = 0;
                dirty_ = true;
            }
            if (in.back || in.options) {
                resetSettingsHoldStart_ = 0;
                // Back where Settings was opened. A new sign-in country
                // takes a new sign-in.
                screen_ = settingsFromError_ ? Screen::Error : Screen::Home;
                dirty_ = true;
                ev.action = settings_.loginCountry != settingsCountry_ ? Action::LoginCountry : Action::SettingsChanged;
                ev.settings = settings_;
            } else if (in.triangle) {
                ev.action = Action::Report;  // "Report a problem"
            }
            break;
        case Screen::Details:
            if (gfnUnownedConfirmOpen_) {
                if (in.left && gfnUnownedConfirmFocus_ > 0) {
                    gfnUnownedConfirmFocus_ = 0;
                    dirty_ = true;
                } else if (in.right && gfnUnownedConfirmFocus_ < 1) {
                    gfnUnownedConfirmFocus_ = 1;
                    dirty_ = true;
                } else if (in.back) {
                    gfnUnownedConfirmOpen_ = false;
                    dirty_ = true;
                } else if (in.accept) {
                    const bool launch = (gfnUnownedConfirmFocus_ == 0);
                    gfnUnownedConfirmOpen_ = false;
                    dirty_ = true;
                    if (launch) {
                        ev.action = Action::Play;
                        ev.game = detail_;
                    }
                }
                break;
            }
            if (achievementsOpen_) {
                if (in.up && achScroll_ > 0) {
                    achScroll_--;
                    dirty_ = true;
                }
                int maxScroll = 0;
                if (auto it = achievements_.find(detail_.xboxTitleId); it != achievements_.end()) {
                    maxScroll = std::max(0, static_cast<int>(it->second.items.size()) - 5);
                }
                if (in.down && achScroll_ < maxScroll) {
                    achScroll_++;
                    dirty_ = true;
                }
                if (in.back || in.l3) {
                    achievementsOpen_ = false;
                    dirty_ = true;
                }
                break;
            }
            if (gameSettingsOpen_) {
                handleGameSettings(in, ev);
                break;
            }
            if (in.options) {
                openGameSettings();
                dirty_ = true;
                break;
            }
            {
                const bool isF2P = isFreeGameLocked(detail_);
                const bool effectivePlayable = isEffectivePlayableLocked(detail_);
                const bool isGfnDetail = (detail_.provider == provider::ProviderKind::GeForceNow);
                const bool gfnManuallyOwned = isGfnDetail && !detail_.productId.empty() && gfnOwned_.count(detail_.productId) > 0;
                const bool isGfnBuyable = isGfnUnownedLocked(detail_);
                const bool showGfnOwnToggle = effectivePlayable && isGfnDetail && (isGfnBuyable || gfnManuallyOwned);
                const bool hasAchievements = effectivePlayable && !isGfnDetail && !detail_.xboxTitleId.empty();
                const bool hasMultiStore = effectivePlayable && isGfnDetail && detail_.storeVariants.size() > 1;
                const bool hasMiddle = hasAchievements || hasMultiStore;
                const int ownFocusIdx = hasMiddle ? 2 : 1;
                const int favFocusIdx = ownFocusIdx + (showGfnOwnToggle ? 1 : 0);
                const int setFocusIdx = favFocusIdx + 1;
                const int maxFocus = effectivePlayable ? setFocusIdx : 0;
                detailButtonFocus_ = std::clamp(detailButtonFocus_, 0, maxFocus);
                if (in.right && detailButtonFocus_ < maxFocus) {
                    ++detailButtonFocus_;
                    dirty_ = true;
                } else if (in.left && detailButtonFocus_ > 0) {
                    --detailButtonFocus_;
                    dirty_ = true;
                }
                if (in.accept) {
                    if (effectivePlayable && detailButtonFocus_ == 1 && hasMultiStore) {
                        cycleDetailStoreVariantLocked(1);
                    } else if (effectivePlayable && detailButtonFocus_ == 1 && hasAchievements) {
                        openAchievements();
                    } else if (showGfnOwnToggle && detailButtonFocus_ == ownFocusIdx) {
                        toggleGfnOwned(detail_, ev);
                    } else if (effectivePlayable && detailButtonFocus_ == favFocusIdx) {
                        toggleFavorite(detail_, ev);
                    } else if (effectivePlayable && detailButtonFocus_ == setFocusIdx) {
                        openGameSettings();
                        dirty_ = true;
                    } else if (!effectivePlayable && isF2P && !detail_.playable) {
                        ev.action = Action::ClaimFreeGame;
                        ev.game = detail_;
                        ev.game.freeInStore = true;
                    } else if (effectivePlayable) {
                        if (isGfnBuyable) {
                            gfnUnownedConfirmOpen_ = true;
                            gfnUnownedConfirmFocus_ = 1;
                            dirty_ = true;
                        } else {
                            ev.action = Action::Play;
                            ev.game = detail_;
                        }
                    }
                }
            }
            if (in.square) toggleHidden(detail_, ev);  // the page stays open
            if (in.triangle) toggleFavorite(detail_, ev);
            if (in.r3 && !isAcquired(detail_)) toggleWishlist(detail_, ev);
            if (in.l3 && !detail_.xboxTitleId.empty()) openAchievements();
            if (in.back) {
                gfnUnownedConfirmOpen_ = false;
                syncHeroToRowsLocked(detail_.productId, detail_.titleId, detail_.heroUrl, detail_.description, detail_.publisher, detail_.categories);
                screen_ = Screen::Home;
                dirty_ = true;
            }
            break;
        case Screen::Launching:
            if (in.back) ev.action = Action::CancelLaunch;
            else if (in.accept) enterQueueLoftLocked(outNudge);
            break;
        case Screen::Error:
            if (in.back && returnFromLoftTvLocked()) break;
            if (!errorGame_.titleId.empty() || !errorGame_.productId.empty()) {
                if (in.accept) {
                    if ((isFreeGameLocked(errorGame_) || errorGame_.freeInStore) && !errorGame_.playable) {
                        ev.action = Action::ClaimFreeGame;
                        ev.game = errorGame_;
                        ev.game.freeInStore = true;
                    } else if (errorGame_.playable && !errorGame_.titleId.empty()) {
                        ev.action = Action::Play;
                        ev.game = errorGame_;
                    } else {
                        openDetails(errorGame_);
                    }
                } else if (in.back && errorGame_.homeConsole) {
                    screen_ = Screen::Home;  // back to My consoles
                    tab_ = Tab::Consoles;
                    dirty_ = true;
                } else if (in.back) {
                    openDetails(errorGame_);
                }
            } else if (in.accept) {
                ev.action = Action::Retry;
            } else if ((in.square || in.back) && !regionRefused_ && (!rows_.empty() || !owned_.empty())) {
                screen_ = Screen::Home;
                loading_ = false;
                dirty_ = true;
            }
            if (regionRefused_ && in.square) {
                countryPickerOpen_ = true;
                countryIndex_ = settingSelected(8);
                dirty_ = true;
            } else if (regionRefused_ && in.options) {  // Settings, on the sign-in country
            screen_ = Screen::Settings;
                settingsRow_ = 8;
                settingsFromError_ = true;
                settingsCountry_ = settings_.loginCountry;
                dropdownOpen_ = false;
                settingsScrollY_ = 0.0f;
                dirty_ = true;
            }
            if (in.triangle) {  // "Report a problem", with the error shown
                ev.action = Action::Report;
                ev.reportWhat = error_;
            }
            break;
        case Screen::Loft: {
            if (queuedLoftFadeStart_ != 0) return ev;
            const bool hadLoftInput =
                in.up || in.down || in.left || in.right || in.accept || in.back ||
                in.square || in.triangle || in.l1 || in.r1 || in.l2 || in.r2 ||
                in.options || in.esc || in.touchpad ||
                std::abs(in.stickX) > 0.05f || std::abs(in.stickY) > 0.05f ||
                std::abs(in.rawLX) > 0.15f || std::abs(in.rawLY) > 0.15f;
            if (loft_) {
                loft_->handleInput(in);
                finishLoftInputLocked();
            }
            if (hadLoftInput) dirty_ = true;
            ev = takeLoftSupportEvent(lock);
            return ev;
        }
        default: break;
    }
    // Sign out: hold TOUCHPAD for 5 s on the home or error screen.
    // Quick tap (< 500 ms) on Home opens the Support modal / Loft Stripe checkout.
    bool canSignOut = screen_ == Screen::Home || screen_ == Screen::Error;
    if (canSignOut && in.touchpad && !signOutLatched_) {
        if (!signOutHoldStart_) signOutHoldStart_ = in.nowMs ? in.nowMs : 1;
        if (in.nowMs - signOutHoldStart_ >= kSignOutHoldMs) {
            ev.action = Action::SignOut;
            signOutHoldStart_ = 0;
            signOutLatched_ = true;
        }
        dirty_ = true;
    } else if (!in.touchpad || !canSignOut) {
        if (signOutHoldStart_) {
            const uint64_t heldMs = (in.nowMs >= signOutHoldStart_) ? (in.nowMs - signOutHoldStart_) : 0;
            if (!in.touchpad && !signOutLatched_ && screen_ == Screen::Home &&
                !updatePrompt_ && !quitPrompt_ && !reportOpen_ && !searching_ &&
                heldMs < 500) {
                openSupportFromHomeLocked(outNudge);
            }
            dirty_ = true;
        }
        signOutHoldStart_ = 0;
        if (!in.touchpad) signOutLatched_ = false;
    }
    if (displayModeChanged_) {
        // A desktop's display mode applies (and is saved) as it is picked,
        // not when Settings closes.
        displayModeChanged_ = false;
        if (ev.action == Action::None) {
            ev.action = Action::SettingsChanged;
            ev.settings = settings_;
        }
    }
    return ev;
}

void AppUi::openSupportFromHomeLocked(std::function<void()>& outNudge) {
    const bool stripeCheckout = settings_.loftEnabled && !loftSnapshot_.isNull() &&
                                (loftSnapshot_["stripeLiveCheckout"].asBool() ||
                                 loftSnapshot_["stripeTestCheckout"].asBool());
    if (stripeCheckout) {
        openLoftLocked("", outNudge);
        if (loft_) loft_->openSupportProject();
    } else {
        screen_ = Screen::Settings;
        openTester(Tester::Donation);
    }
    dirty_ = true;
}

bool AppUi::wantsModalTextInput() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return wantsOskTextInputLocked();
}

UiEvent AppUi::typeModalText(std::string_view utf8) {
    std::lock_guard<std::mutex> lock(mutex_);
    UiEvent ev;
    typeOskTextLocked(utf8, &ev);
    return ev;
}

void AppUi::openOskDisplayName() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!gamertag_.empty()) return;
    oskMode_ = OskMode::DisplayName;
    oskBuffer_ = accountStatus_.psboxDisplayName;
    if (oskBuffer_.empty()) oskBuffer_ = effectiveLoftDisplayNameLocked();
    oskKeyRow_ = 1;
    oskKeyCol_ = 0;
    oskShift_ = false;
    dirty_ = true;
}

bool AppUi::wantsOskTextInputLocked() const {
    return oskMode_ != OskMode::None;
}

void AppUi::commitOskModalLocked(UiEvent* outEv) {
    if (oskMode_ == OskMode::None) return;
    std::string trimmed = oskBuffer_;
    while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();
    if (oskMode_ == OskMode::DisplayName) {
        accountStatus_.psboxDisplayName = trimmed;
        if (loft_ && loft_->isOpened()) loft_->map().wallet().gamertag = effectiveLoftDisplayNameLocked();
        if (outEv) {
            outEv->action = Action::SavePsboxDisplayName;
            outEv->textInput = trimmed;
        }
    }
    oskMode_ = OskMode::None;
    dirty_ = true;
}

void AppUi::typeOskTextLocked(std::string_view utf8, UiEvent* outEv) {
    if (oskMode_ == OskMode::None) return;
    constexpr size_t maxLen = 64;
    for (char ch : utf8) {
        if (ch == '\b') {
            while (!oskBuffer_.empty() && (static_cast<unsigned char>(oskBuffer_.back()) & 0xC0) == 0x80) {
                oskBuffer_.pop_back();
            }
            if (!oskBuffer_.empty()) oskBuffer_.pop_back();
        } else if (ch == '\n' || ch == '\r') {
            commitOskModalLocked(outEv);
            return;
        } else if (static_cast<unsigned char>(ch) >= 0x20 && oskBuffer_.size() < maxLen) {
            oskBuffer_ += ch;
        }
    }
    dirty_ = true;
}

void AppUi::handleOnboarding(const NavInput& in, UiEvent& ev) {
    if (in.left) {
        if (onboardingFocus_ != 0) {
            onboardingFocus_ = 0;
            dirty_ = true;
        }
    } else if (in.right) {
        if (onboardingFocus_ != 1) {
            onboardingFocus_ = 1;
            dirty_ = true;
        }
    } else if (in.accept) {
        ev.action = (onboardingFocus_ == 0) ? Action::SignInXbox : Action::SignInGfn;
    }
}

void AppUi::handleAccountCenter(const NavInput& in, UiEvent& ev) {
    if (gfnStoresModalOpen_) {
        if (in.back || in.options) {
            closeGfnStoresModalLocked(ev);
            return;
        }
        if (accountStatus_.gfnStoreLink.active) {
            const auto& link = accountStatus_.gfnStoreLink;
            const std::string qrTarget = !link.verificationUriComplete.empty()
                                             ? link.verificationUriComplete
                                             : link.verificationUri;
            const bool canOpenBrowser = (caps_.openUrl || platform::hasTouchscreen()) && !qrTarget.empty();
            if (!canOpenBrowser) {
                gfnStoresChallengeFocus_ = 1;
            } else if (in.left || in.right || in.up || in.down) {
                gfnStoresChallengeFocus_ ^= 1;
                dirty_ = true;
            }
            if (in.accept) {
                if (canOpenBrowser && gfnStoresChallengeFocus_ == 0) {
                    ev.action = Action::OpenUrl;
                    ev.url = qrTarget;
                    showToastLocked(tr(Str::BrowserOpenedHint));
                } else {
                    ev.action = Action::CancelGfnStoreLink;
                }
                dirty_ = true;
            }
            return;
        }

        constexpr int kStoreCount = static_cast<int>(std::size(kGfnStoreChoices));
        constexpr int kTotalRows = kStoreCount + 1;
        auto maxColForRow = [&](int row) -> int {
            if (row < 0 || row >= kStoreCount) return 0;
            const std::string slug = gfnStoreTokenLower(kGfnStoreChoices[row]);
            const auto* detail = findGfnStoreDetail(accountStatus_, slug);
            const bool linkable = detail ? detail->linkingSupported : gfnStoreDefaultLinkable(slug);
            if (!linkable) return 0;
            const bool linked = detail ? detail->linked : isGfnStoreLinked(accountStatus_.gfnLinkedStores, slug);
            if (!linked) return 1;
            const bool syncable = detail ? (detail->linkingSupported && detail->syncSupported) : gfnStoreDefaultSyncable(slug);
            return syncable ? 2 : 1;
        };

        gfnStoresModalFocus_ = std::clamp(gfnStoresModalFocus_, 0, kTotalRows - 1);
        gfnStoresModalCol_ = std::clamp(gfnStoresModalCol_, 0, maxColForRow(gfnStoresModalFocus_));

        if (in.up) {
            gfnStoresModalFocus_ = (gfnStoresModalFocus_ + kTotalRows - 1) % kTotalRows;
            gfnStoresModalCol_ = std::clamp(gfnStoresModalCol_, 0, maxColForRow(gfnStoresModalFocus_));
            gfnStoresUnlinkConfirmStore_.clear();
            dirty_ = true;
            return;
        }
        if (in.down) {
            gfnStoresModalFocus_ = (gfnStoresModalFocus_ + 1) % kTotalRows;
            gfnStoresModalCol_ = std::clamp(gfnStoresModalCol_, 0, maxColForRow(gfnStoresModalFocus_));
            gfnStoresUnlinkConfirmStore_.clear();
            dirty_ = true;
            return;
        }
        if (in.left || in.right) {
            const int maxCol = maxColForRow(gfnStoresModalFocus_);
            if (maxCol > 0) {
                gfnStoresModalCol_ = (gfnStoresModalCol_ + (in.right ? 1 : maxCol)) % (maxCol + 1);
                const std::string slug = gfnStoreTokenLower(kGfnStoreChoices[gfnStoresModalFocus_]);
                const auto* detail = findGfnStoreDetail(accountStatus_, slug);
                const bool syncable = detail ? (detail->linkingSupported && detail->syncSupported) : gfnStoreDefaultSyncable(slug);
                const int unlinkCol = syncable ? 2 : 1;
                if (gfnStoresModalCol_ != unlinkCol) gfnStoresUnlinkConfirmStore_.clear();
                dirty_ = true;
            }
            return;
        }
        const bool modalBusy = accountStatus_.gfnStoreLink.busy && !accountStatus_.gfnStoreLink.active;
        if (in.accept) {
            if (gfnStoresModalFocus_ == kStoreCount) {
                if (modalBusy) return;
                gfnStoresUnlinkConfirmStore_.clear();
                ev.action = Action::RefreshGfnLibrary;
                dirty_ = true;
                return;
            }
            const char* tok = kGfnStoreChoices[gfnStoresModalFocus_];
            const std::string slug = gfnStoreTokenLower(tok);
            const auto* detail = findGfnStoreDetail(accountStatus_, slug);
            const bool linkable = detail ? detail->linkingSupported : gfnStoreDefaultLinkable(slug);
            const bool syncable = detail ? (detail->linkingSupported && detail->syncSupported) : gfnStoreDefaultSyncable(slug);
            const bool linked = detail ? detail->linked : isGfnStoreLinked(accountStatus_.gfnLinkedStores, slug);
            const int unlinkCol = syncable ? 2 : 1;
            if (gfnStoresModalCol_ == 0) {
                gfnStoresUnlinkConfirmStore_.clear();
                gfnPreferredStore_ = toggleGfnStoreInCsv(gfnPreferredStore_, tok);
                ev.action = Action::SaveGfnSettings;
                ev.gfnRegion = gfnRegion_;
                ev.gfnPreferredStore = gfnPreferredStore_;
                ev.gfnProvider = gfnProvider_;
                dirty_ = true;
                return;
            }
            if (modalBusy) return;
            if (linkable && !linked) {
                gfnStoresUnlinkConfirmStore_.clear();
                ev.action = Action::LinkGfnStore;
                ev.gfnStoreTarget = slug;
                dirty_ = true;
                return;
            }
            if (linkable && linked && syncable && gfnStoresModalCol_ == 1) {
                gfnStoresUnlinkConfirmStore_.clear();
                ev.action = Action::SyncGfnStore;
                ev.gfnStoreTarget = slug;
                dirty_ = true;
                return;
            }
            if (linkable && linked && gfnStoresModalCol_ == unlinkCol) {
                if (gfnStoresUnlinkConfirmStore_ == slug) {
                    gfnStoresUnlinkConfirmStore_.clear();
                    ev.action = Action::UnlinkGfnStore;
                    ev.gfnStoreTarget = slug;
                } else {
                    gfnStoresUnlinkConfirmStore_ = slug;
                }
                dirty_ = true;
                return;
            }
            return;
        }
        if (in.triangle) {
            if (modalBusy) return;
            gfnStoresUnlinkConfirmStore_.clear();
            if (gfnStoresModalFocus_ == kStoreCount) {
                ev.action = Action::RefreshGfnLibrary;
                dirty_ = true;
                return;
            }
            const std::string slug = gfnStoreTokenLower(kGfnStoreChoices[gfnStoresModalFocus_]);
            const auto* detail = findGfnStoreDetail(accountStatus_, slug);
            const bool linkable = detail ? detail->linkingSupported : gfnStoreDefaultLinkable(slug);
            const bool syncable = detail ? (detail->linkingSupported && detail->syncSupported) : gfnStoreDefaultSyncable(slug);
            const bool linked = detail ? detail->linked : isGfnStoreLinked(accountStatus_.gfnLinkedStores, slug);
            if (!linkable) {
                showToastLocked(tr(Str::GfnStoreCatalogOnly));
            } else if (!linked) {
                ev.action = Action::LinkGfnStore;
                ev.gfnStoreTarget = slug;
            } else if (!syncable) {
                showToastLocked(tr(Str::GfnStoreSyncUnsupported));
            } else {
                ev.action = Action::SyncGfnStore;
                ev.gfnStoreTarget = slug;
            }
            dirty_ = true;
            return;
        }
        if (in.square && gfnStoresModalFocus_ < kStoreCount) {
            if (modalBusy) return;
            const std::string slug = gfnStoreTokenLower(kGfnStoreChoices[gfnStoresModalFocus_]);
            const auto* detail = findGfnStoreDetail(accountStatus_, slug);
            const bool linkable = detail ? detail->linkingSupported : gfnStoreDefaultLinkable(slug);
            const bool syncable = detail ? (detail->linkingSupported && detail->syncSupported) : gfnStoreDefaultSyncable(slug);
            const bool linked = detail ? detail->linked : isGfnStoreLinked(accountStatus_.gfnLinkedStores, slug);
            if (linkable && linked) {
                const int unlinkCol = syncable ? 2 : 1;
                if (gfnStoresUnlinkConfirmStore_ == slug) {
                    gfnStoresUnlinkConfirmStore_.clear();
                    ev.action = Action::UnlinkGfnStore;
                    ev.gfnStoreTarget = slug;
                } else {
                    gfnStoresModalCol_ = unlinkCol;
                    gfnStoresUnlinkConfirmStore_ = slug;
                }
                dirty_ = true;
            }
            return;
        }
        return;
    }

    const auto leftRows = accountCenterLeftRowsLocked();
    const auto rightRows = accountCenterRightRowsLocked();
    const auto rows = visibleAccountCenterRowsLocked();
    if (rows.empty()) {
        if (in.back) {
            accountCenterEditing_ = false;
            screen_ = accountCenterReturnScreen_;
            dirty_ = true;
        }
        return;
    }
    accountCenterFocus_ = std::clamp(accountCenterFocus_, 0, static_cast<int>(rows.size()) - 1);
    const int rowId = rows[static_cast<size_t>(accountCenterFocus_)];

    auto indexIn = [&](const std::vector<int>& v, int id) -> int {
        for (size_t i = 0; i < v.size(); ++i)
            if (v[i] == id) return static_cast<int>(i);
        return -1;
    };
    auto setFocusRow = [&](int targetRowId) {
        const int idx = indexIn(rows, targetRowId);
        if (idx >= 0) {
            accountCenterFocus_ = idx;
            ensureAccountCenterFocusVisibleLocked();
            dirty_ = true;
        }
    };

    const int leftIdx = indexIn(leftRows, rowId);
    const int rightIdx = indexIn(rightRows, rowId);
    const bool onLeft = leftIdx >= 0;
    const bool onRight = rightIdx >= 0;

    auto confirmPendingProviderEdit = [&]() {
        if (accountCenterEditing_ && rowId == 5 && gfnProvider_ != accountCenterProviderBeforeEdit_) {
            const std::string prev = accountCenterProviderBeforeEdit_;
            accountCenterProviderBeforeEdit_ = gfnProvider_;
            accountCenterProviderBaseline_ = gfnProvider_;
            accountCenterProviderPendingConfirm_ = false;
            gfnRegion_.clear();
            ev.action = Action::SaveGfnSettings;
            ev.gfnRegion.clear();
            ev.gfnPreferredStore = gfnPreferredStore_;
            ev.gfnProvider = gfnProvider_;
            ev.gfnPreviousProvider = prev;
            ev.gfnProviderConfirmed = true;
            dirty_ = true;
        }
    };
    auto confirmMousePendingProviderOnExit = [&]() {
        if (accountCenterProviderPendingConfirm_) {
            accountCenterProviderPendingConfirm_ = false;
            if (gfnProvider_ != accountCenterProviderBaseline_) {
                const std::string prev = accountCenterProviderBaseline_;
                accountCenterProviderBaseline_ = gfnProvider_;
                accountCenterProviderBeforeEdit_ = gfnProvider_;
                gfnRegion_.clear();
                ev.action = Action::SaveGfnSettings;
                ev.gfnRegion.clear();
                ev.gfnPreferredStore = gfnPreferredStore_;
                ev.gfnProvider = gfnProvider_;
                ev.gfnPreviousProvider = prev;
                ev.gfnProviderConfirmed = true;
                dirty_ = true;
            }
        }
    };

    if (in.options) {
        confirmPendingProviderEdit();
        if (ev.action == Action::None) confirmMousePendingProviderOnExit();
        accountCenterEditing_ = false;
        accountCenterDisconnectConfirmRow_ = 0;
        screen_ = accountCenterReturnScreen_;
        dirty_ = true;
        return;
    }

    if (in.back) {
        if (accountCenterEditing_) {
            if (rowId == 5 && gfnProvider_ != accountCenterProviderBeforeEdit_) {
                gfnProvider_ = accountCenterProviderBeforeEdit_;
                ev.action = Action::SaveGfnSettings;
                ev.gfnRegion = gfnRegion_;
                ev.gfnPreferredStore = gfnPreferredStore_;
                ev.gfnProvider = gfnProvider_;
                ev.gfnProviderConfirmed = false;
            }
            accountCenterEditing_ = false;
            dirty_ = true;
            return;
        }
        accountCenterDisconnectConfirmRow_ = 0;
        confirmMousePendingProviderOnExit();
        screen_ = accountCenterReturnScreen_;
        dirty_ = true;
        return;
    }

    if (in.down) {
        confirmPendingProviderEdit();
        accountCenterEditing_ = false;
        accountCenterDisconnectConfirmRow_ = 0;
        if (onLeft) {
            if (leftIdx + 1 < static_cast<int>(leftRows.size())) setFocusRow(leftRows[static_cast<size_t>(leftIdx + 1)]);
            else if (!leftRows.empty()) setFocusRow(leftRows.front());
        } else if (onRight) {
            if (rightIdx + 1 < static_cast<int>(rightRows.size())) setFocusRow(rightRows[static_cast<size_t>(rightIdx + 1)]);
            else if (!rightRows.empty()) setFocusRow(rightRows.front());
        }
        return;
    }

    if (in.up) {
        confirmPendingProviderEdit();
        accountCenterEditing_ = false;
        accountCenterDisconnectConfirmRow_ = 0;
        if (onLeft) {
            if (leftIdx > 0) setFocusRow(leftRows[static_cast<size_t>(leftIdx - 1)]);
            else if (!leftRows.empty()) setFocusRow(leftRows.back());
        } else if (onRight) {
            if (rightIdx > 0) setFocusRow(rightRows[static_cast<size_t>(rightIdx - 1)]);
            else if (!rightRows.empty()) setFocusRow(rightRows.back());
        }
        return;
    }

    auto switchColumn = [&]() {
        confirmPendingProviderEdit();
        accountCenterEditing_ = false;
        accountCenterDisconnectConfirmRow_ = 0;
        if (onLeft && !rightRows.empty()) {
            const int targetIdx = std::min(leftIdx, static_cast<int>(rightRows.size()) - 1);
            setFocusRow(rightRows[static_cast<size_t>(targetIdx)]);
        } else if (onRight && !leftRows.empty()) {
            const int targetIdx = std::min(rightIdx, static_cast<int>(leftRows.size()) - 1);
            setFocusRow(leftRows[static_cast<size_t>(targetIdx)]);
        }
    };

    if (in.l1 || in.r1) {
        if (onLeft || onRight) switchColumn();
        return;
    }

    auto cycleXboxSetting = [&](int settingRow, int delta) {
        const auto opts = settingOptions(settingRow);
        const int n = static_cast<int>(opts.size());
        if (n <= 0) return;
        const int next = (settingSelected(settingRow) + delta + n) % n;
        applySetting(settingRow, next);
        ev.action = (settingRow == 8 && settings_.loginCountry != settingsCountry_)
                        ? Action::LoginCountry
                        : Action::SettingsChanged;
        ev.settings = settings_;
        dirty_ = true;
    };

    const bool isCycleable = (rowId == 10 || rowId == 11 || rowId == 12 || rowId == 5 || rowId == 3);
    if (accountCenterEditing_ && isCycleable) {
        if (in.left || in.right) {
            const int delta = in.left ? -1 : 1;
            if (rowId == 10) { cycleXboxSetting(2, delta); return; }
            if (rowId == 11) { cycleXboxSetting(8, delta); return; }
            if (rowId == 12) { cycleXboxSetting(27, delta); return; }
            if (rowId == 5) {
                constexpr int n = static_cast<int>(std::size(kGfnProviderChoices));
                int idx = 0;
                for (int i = 0; i < n; ++i) {
                    if (gfnProvider_ == kGfnProviderChoices[i].code) { idx = i; break; }
                }
                idx = (idx + delta + n) % n;
                gfnProvider_ = kGfnProviderChoices[idx].code;
                ev.action = Action::SaveGfnSettings;
                ev.gfnRegion = gfnRegion_;
                ev.gfnPreferredStore = gfnPreferredStore_;
                ev.gfnProvider = gfnProvider_;
                dirty_ = true;
                return;
            }
            if (rowId == 3) {
                const int n = static_cast<int>(gfnZones_.size());
                if (n <= 1 && gfnRegion_.empty()) return;
                int idx = 0;
                for (int i = 0; i < n; ++i) {
                    if (gfnRegion_ == gfnZones_[static_cast<size_t>(i)]) { idx = i; break; }
                }
                idx = (idx + delta + n) % n;
                gfnRegion_ = gfnZones_[static_cast<size_t>(idx)];
                ev.action = Action::SaveGfnSettings;
                ev.gfnRegion = gfnRegion_;
                ev.gfnPreferredStore = gfnPreferredStore_;
                ev.gfnProvider = gfnProvider_;
                dirty_ = true;
                return;
            }
        }
        if (in.accept) {
            confirmPendingProviderEdit();
            accountCenterEditing_ = false;
            dirty_ = true;
            return;
        }
        return;
    }

    // Outside edit mode, Left/Right ALWAYS moves freely between Xbox and GFN columns.
    if ((onLeft && in.right) || (onRight && in.left)) {
        switchColumn();
        return;
    }

    if (!in.accept) return;
    if (isCycleable) {
        accountCenterEditing_ = true;
        if (rowId == 5) accountCenterProviderBeforeEdit_ = gfnProvider_;
        dirty_ = true;
        return;
    }
    if (rowId == 4) {
        gfnStoresModalOpen_ = true;
        gfnStoresModalFocus_ = 0;
        gfnStoresModalCol_ = 0;
        gfnStoresChallengeFocus_ = 0;
        gfnStoresUnlinkConfirmStore_.clear();
        dirty_ = true;
        return;
    }
    switch (rowId) {
        case 0:
            accountCenterDisconnectConfirmRow_ = 0;
            ev.action = Action::SignInXbox;
            break;
        case 13:
            accountCenterDisconnectConfirmRow_ = 0;
            signInCheckFromAccountCenter_ = true;
            screen_ = Screen::Settings;
            openTester(Tester::SignInCheck);
            requestSignInCheck(ev, false);
            break;
        case 1:
            if (accountCenterDisconnectConfirmRow_ != 1) {
                accountCenterDisconnectConfirmRow_ = 1;
                dirty_ = true;
                break;
            }
            accountCenterDisconnectConfirmRow_ = 0;
            ev.action = Action::SignOutXbox;
            break;
        case 2:
            accountCenterDisconnectConfirmRow_ = 0;
            if (!accountStatus_.gfnConnected && accountStatus_.gfnConnecting) break;
            accountCenterProviderPendingConfirm_ = false;
            accountCenterProviderBaseline_ = gfnProvider_;
            ev.action = Action::SignInGfn;
            break;
        case 5:
            accountCenterDisconnectConfirmRow_ = 0;
            ev.action = Action::RefreshGfnLibrary;
            break;
        case 6:
            if (accountCenterDisconnectConfirmRow_ != 6) {
                accountCenterDisconnectConfirmRow_ = 6;
                dirty_ = true;
                break;
            }
            accountCenterDisconnectConfirmRow_ = 0;
            accountCenterProviderPendingConfirm_ = false;
            accountCenterProviderBaseline_ = gfnProvider_;
            ev.action = Action::SignOutGfn;
            break;
        default:
            accountCenterDisconnectConfirmRow_ = 0;
            break;
    }
}

void AppUi::handleOskModal(const NavInput& in, UiEvent& ev) {
    if (oskMode_ == OskMode::None) return;
    const int colsInRow = (oskKeyRow_ == kOskCharRows) ? kOskActionCols : kOskCharCols;
    if (in.up) {
        oskKeyRow_ = (oskKeyRow_ + kOskCharRows) % (kOskCharRows + 1);
        const int maxCol = (oskKeyRow_ == kOskCharRows) ? kOskActionCols : kOskCharCols;
        oskKeyCol_ = std::clamp(oskKeyCol_, 0, maxCol - 1);
        dirty_ = true;
        return;
    }
    if (in.down) {
        oskKeyRow_ = (oskKeyRow_ + 1) % (kOskCharRows + 1);
        const int maxCol = (oskKeyRow_ == kOskCharRows) ? kOskActionCols : kOskCharCols;
        oskKeyCol_ = std::clamp(oskKeyCol_, 0, maxCol - 1);
        dirty_ = true;
        return;
    }
    if (in.left) {
        oskKeyCol_ = (oskKeyCol_ + colsInRow - 1) % colsInRow;
        dirty_ = true;
        return;
    }
    if (in.right) {
        oskKeyCol_ = (oskKeyCol_ + 1) % colsInRow;
        dirty_ = true;
        return;
    }
    if (in.square) {
        typeOskTextLocked("\b");
        return;
    }
    if (in.triangle) {
        oskShift_ = !oskShift_;
        dirty_ = true;
        return;
    }
    if (in.back) {
        oskMode_ = OskMode::None;
        dirty_ = true;
        return;
    }
    if (!in.accept) return;

    if (oskKeyRow_ < kOskCharRows) {
        typeOskTextLocked(oskCharAt(oskKeyRow_, oskKeyCol_, oskShift_));
        return;
    }
    switch (oskKeyCol_) {
        case 0:  // Space
            if (oskMode_ != OskMode::DisplayName || !oskBuffer_.empty()) typeOskTextLocked(" ");
            break;
        case 1:  // Delete
            typeOskTextLocked("\b");
            break;
        case 2:  // Clear
            oskBuffer_.clear();
            dirty_ = true;
            break;
        case 3:  // Save
            commitOskModalLocked(&ev);
            break;
        case 4:  // Cancel
            oskMode_ = OskMode::None;
            dirty_ = true;
            break;
        case 5:  // Shift (ABC / abc)
            oskShift_ = !oskShift_;
            dirty_ = true;
            break;
        default:
            break;
    }
}

// --- Rendering -----------------------------------------------------------------

}  // namespace xc::ui
