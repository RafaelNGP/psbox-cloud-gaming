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
    std::array<const char*, 5> translations; // English, Spanish, French, German, Italian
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
};
constexpr Shortcut shortcuts[] = {
    {"X", "Enter", "A", "×"}, {"×", "Enter", "A", "×"},
    {"O", "Esc", "B", "○"}, {"○", "Esc", "B", "○"}, {"O / Esc", "Esc", "B", "○"},
    {"□", "H", "X", "□"}, {"△", "F", "Y", "△"}, {"Options", "Tab", "Menu", "Options"},
    {"L1", "Q", "LB", "L1"}, {"R1", "E", "RB", "R1"}, {"L1/R1", "Q/E", "LB/RB", "L1/R1"},
    {"L2", "Z", "LT", "L2"}, {"R2", "C", "RT", "R2"},
    {"L2/R2", "Z/C", "LT/RT", "L2/R2"}, {"L3", "Shift", "LS", "L3"}, {"R3", "R", "RS", "R3"},
    {"Setas", "↑↓←→", "D-pad", "D-pad"}, {"Esq/Dir", "← →", "← →", "← →"},
    {"Cima/Baixo", "↑ ↓", "↑ ↓", "↑ ↓"}, {"Setas / Roda", "↑↓←→", "D-pad", "D-pad"},
    {"Cima/Baixo ou Clique", "↑ ↓", "↑ ↓", "↑ ↓"}, {"R3 / Clique", "R", "RS", "R3"},
    {"X / Clique", "Enter", "A", "×"}, {"△ / X", "F / Enter", "Y / A", "△ / ×"},
    {"X / O", "Enter / Esc", "A / B", "× / ○"}, {"R3 / X", "R / Enter", "RS / A", "R3 / ×"},
    {"R3 / ×", "R / Enter", "RS / A", "R3 / ×"}, {"X/R1", "Enter/E", "A/RB", "×/R1"},
    {"X / R1", "Enter / E", "A / RB", "× / R1"}, {"R3 / X / O", "R / Enter / Esc", "RS / A / B", "R3 / × / ○"},
    {"Touchpad", "Space", "View", "Touchpad"}, {"D-pad", "↑↓←→", "D-pad", "D-pad"},
};
int device() {
    if (ui::g_keyboardHints.load()) return 0;
    return ui::g_glyphStyle.load() == ui::GlyphStyle::Xbox ? 1 : 2;
}
std::string formatShortcuts(std::string label, int input) {
    for (size_t start = 0; (start = label.find('[', start)) != std::string::npos;) {
        const size_t end = label.find(']', ++start);
        if (end == std::string::npos) break;
        const std::string_view token(label.data() + start, end - start);
        const auto* item = std::find_if(std::begin(shortcuts), std::end(shortcuts),
                                       [&](const Shortcut& s) { return s.token == token; });
        if (item == std::end(shortcuts)) { start = end + 1; continue; }
        const std::string_view key = input == 0 ? item->keyboard : input == 1 ? item->xbox : item->playStation;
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
    thread_local std::array<std::map<std::string, std::string>, 3> cache;
    const int input = device();
    auto& entries = cache[input];
    auto [it, added] = entries.try_emplace(result);
    if (added) it->second = formatShortcuts(result, input);
    return it->second.c_str();
}
} // namespace xc::loft::tcg
