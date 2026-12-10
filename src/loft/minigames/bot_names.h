// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <random>

namespace xc::loft {

// Shuffle a separate pool so names never consume gameplay RNG or affect replays.
inline auto shuffledBotNames(uint32_t seed) {
    std::array names{
        "Amora", "Astra", "Bento", "Brisa", "Caju", "Cora", "Duna", "Eco",
        "Faísca", "Fênix", "Goma", "Íris", "Jade", "Jambo", "Kiwi", "Lince",
        "Luma", "Mimo", "Nina", "Nox", "Órbita", "Pipa", "Pixel", "Pingo",
        "Rubi", "Sabiá", "Sol", "Tuca", "Tupi", "Vega", "Yuki", "Zeca",
    };
    std::mt19937 rng(seed);
    std::shuffle(names.begin(), names.end(), rng);
    return names;
}

} // namespace xc::loft
