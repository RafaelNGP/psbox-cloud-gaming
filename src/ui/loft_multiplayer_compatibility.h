// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string_view>

namespace xc::ui {

enum class LoftMultiplayerStatus {
    Unlisted,
    Pending,
    ProfilePrompt,
    Confirmed
};

// Use the Xbox Store product ID to keep results tied to a specific edition.
// Confirm only after P2 joins the same Cloud Gaming session without another Xbox profile.
constexpr LoftMultiplayerStatus loftMultiplayerCompatibility(std::string_view productId) {
    struct Result {
        std::string_view productId;
        LoftMultiplayerStatus status;
    };
    constexpr Result results[] = {
        {"BP4S3XLJG78M", LoftMultiplayerStatus::Confirmed},     // Killer Instinct, local fighter select with P2
        {"BZJH18QJVDVW", LoftMultiplayerStatus::Confirmed},     // #IDARB, Local Play with 2 players, 2026-12-17
        {"BVJLKDG2TX8H", LoftMultiplayerStatus::ProfilePrompt}, // Overcooked! 2, tested 2026-12-17
        {"9NXVC0482QS5", LoftMultiplayerStatus::Pending},       // It Takes Two — Digital Version
    };

    for (const auto& result : results) {
        if (productId.size() != result.productId.size()) continue;
        std::size_t index = 0;
        for (; index < productId.size(); ++index) {
            char ch = productId[index];
            if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
            if (ch != result.productId[index]) break;
        }
        if (index == productId.size()) return result.status;
    }
    return LoftMultiplayerStatus::Unlisted;
}

} // namespace xc::ui
