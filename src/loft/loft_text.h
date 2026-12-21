// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

#include "ui/strings.h"

namespace xc::loft {

inline const char* findLoftTranslation(std::string_view source) {
    struct Message {
        std::string_view source;
        std::array<const char*, 5> translations;
    };
    static constexpr Message messages[] = {
#include "loft/loft_catalog_messages.inc"
    };
    static_assert([] {
        for (size_t i = 1; i < std::size(messages); ++i)
            if (!(messages[i-1].source < messages[i].source)) return false;
        return true;
    }(), "Loft catalog must be sorted and unique");
    const auto language = ui::language();
    if (language == ui::Language::PortugueseBR) return nullptr;
    const auto* row = std::lower_bound(std::begin(messages), std::end(messages), source,
                                       [](const Message& message, std::string_view key) { return message.source < key; });
    if (row == std::end(messages) || row->source != source) return nullptr;
    const size_t index = language == ui::Language::English ? 0 : static_cast<size_t>(language) - 1;
    return row->translations[index];
}

// A context key distinguishes homonyms such as a poker check and a furniture table.
inline const char* loftContextText(const char* key, const char* portuguese) {
    if (const auto* translated = findLoftTranslation(key)) return translated;
    return portuguese;
}

inline const char* loftText(const char* source) {
    if (const auto* translated = findLoftTranslation(source)) return translated;
    return source;
}

inline const std::string loftText(const std::string& source) {
    if (const auto* translated = findLoftTranslation(source)) return translated;
    return source;
}

inline std::string loftFormatText(const char* source, std::string_view value) {
    std::string text = loftText(source);
    if (const auto token = text.find("%1"); token != std::string::npos)
        text.replace(token, 2, value);
    return text;
}

inline std::string loftCountText(const char* singular, const char* plural, int count) {
    return loftFormatText(count == 1 ? singular : plural, std::to_string(count));
}

} // namespace xc::loft
