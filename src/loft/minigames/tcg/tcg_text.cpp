// SPDX-License-Identifier: GPL-3.0-or-later
#include "loft/minigames/tcg/tcg_text.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <string_view>
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "ui/strings.h"

namespace xc::loft::tcg {
namespace {
struct Message {
    std::string_view source;
    std::array<const char*, 6> translations; // English, Spanish, French, German, Italian, Korean
};
constexpr Message messages[] = {
#include "loft/minigames/tcg/tcg_messages.inc"
};
constexpr bool messagesSorted() {
    for (size_t i = 1; i < std::size(messages); ++i) {
        if (!(messages[i - 1].source < messages[i].source)) return false;
    }
    return true;
}
static_assert(messagesSorted(), "tcg_messages.inc must remain strictly UTF-8 byte-sorted for std::lower_bound");

struct Shortcut {
    std::string_view token;
    const char* keyboard;
    const char* xbox;
    const char* playStation;
    const char* nintendo;
};
constexpr Shortcut shortcuts[] = {
    {"X", "Enter", "A", "×", "A"}, {"×", "Enter", "A", "×", "A"},
    {"O", "Esc", "B", "○", "B"}, {"○", "Esc", "B", "○", "B"}, {"O / Esc", "Esc", "B", "○", "B"},
    {"□", "H", "X", "□", "Y"}, {"△", "F", "Y", "△", "X"}, {"Options", "Tab", "Menu", "Options", "+"},
    {"L1", "Q", "LB", "L1", "L"}, {"R1", "E", "RB", "R1", "R"}, {"L1/R1", "Q/E", "LB/RB", "L1/R1", "L/R"},
    {"L2", "Z", "LT", "L2", "ZL"}, {"R2", "C", "RT", "R2", "ZR"},
    {"L2/R2", "Z/C", "LT/RT", "L2/R2", "ZL/ZR"}, {"L3", "Shift", "LS", "L3", "LS"}, {"R3", "R", "RS", "R3", "RS"},
    {"Setas", "↑↓←→", "D-pad", "D-pad", "D-Pad"}, {"Esq/Dir", "← →", "← →", "← →", "← →"},
    {"Cima/Baixo", "↑ ↓", "↑ ↓", "↑ ↓", "↑ ↓"}, {"Setas / Roda", "↑↓←→", "D-pad", "D-pad", "D-Pad"},
    {"Cima/Baixo ou Clique", "↑ ↓", "↑ ↓", "↑ ↓", "↑ ↓"}, {"R3 / Clique", "R", "RS", "R3", "RS"},
    {"X / Clique", "Enter", "A", "×", "A"}, {"△ / X", "F / Enter", "Y / A", "△ / ×", "X / A"},
    {"X / O", "Enter / Esc", "A / B", "× / ○", "A / B"}, {"R3 / X", "R / Enter", "RS / A", "R3 / ×", "RS / A"},
    {"R3 / ×", "R / Enter", "RS / A", "R3 / ×", "RS / A"}, {"X/R1", "Enter/E", "A/RB", "×/R1", "A/R"},
    {"X / R1", "Enter / E", "A / RB", "× / R1", "A / R"}, {"R3 / X / O", "R / Enter / Esc", "RS / A / B", "R3 / × / ○", "RS / A / B"},
    {"Touchpad", "Space", "View", "Touchpad", "-"}, {"D-pad", "↑↓←→", "D-pad", "D-pad", "D-Pad"},
};
int device() {
    if (ui::g_keyboardHints.load()) return 0;
    const auto st = ui::g_glyphStyle.load();
    if (st == ui::GlyphStyle::Switch) return 3;
    return st == ui::GlyphStyle::Xbox ? 1 : 2;
}
std::string formatShortcuts(std::string label, int input) {
    for (size_t start = 0; (start = label.find('[', start)) != std::string::npos;) {
        const size_t end = label.find(']', ++start);
        if (end == std::string::npos) break;
        const std::string_view token(label.data() + start, end - start);
        const auto* item = std::find_if(std::begin(shortcuts), std::end(shortcuts),
                                       [&](const Shortcut& s) { return s.token == token; });
        if (item == std::end(shortcuts)) { start = end + 1; continue; }
        const std::string_view key = input == 0 ? item->keyboard
                                   : input == 1 ? item->xbox
                                   : input == 3 ? item->nintendo
                                                : item->playStation;
        label.replace(start, end - start, key);
        start += key.size() + 1;
    }
    return label;
}
} // namespace

const char* tcgText(const char* source) {
    std::string_view key(source);
    const auto language = ui::language();
    const char* result = source;
    if (language != ui::Language::PortugueseBR) {
        const auto* row = std::lower_bound(std::begin(messages), std::end(messages), key,
                                          [](const Message& m, std::string_view s) { return m.source < s; });
        if (row != std::end(messages) && row->source == key) {
            const size_t index = language == ui::Language::English ? 0 : static_cast<size_t>(language) - 1;
            result = row->translations[index];
        }
    }
    if (key.find('[') == std::string_view::npos) return result;
    thread_local std::array<std::map<std::string, std::string>, 4> cache;
    const int input = device();
    auto& entries = cache[input];
    auto [it, added] = entries.try_emplace(result);
    if (added) it->second = formatShortcuts(result, input);
    return it->second.c_str();
}
} // namespace xc::loft::tcg
