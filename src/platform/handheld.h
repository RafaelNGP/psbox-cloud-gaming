// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Whether the machine is a handheld PC (platform::isHandheld()): Steam Deck
// and Windows/Linux PC handhelds by their DMI / SMBIOS strings. Pure, so the
// tests can check it.
#pragma once

#include <cctype>
#include <string>
#include <string_view>

namespace xc::platform {

namespace detail {

inline std::string_view trimDmi(std::string_view s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t' || s.back() == '\0'))
        s.remove_suffix(1);
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    return s;
}

inline std::string lowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

inline bool containsCi(std::string_view haystackLower, std::string_view needleLower) {
    return !needleLower.empty() && haystackLower.find(needleLower) != std::string_view::npos;
}

}  // namespace detail

// /sys/class/dmi/id/sys_vendor and product_name, as read (with their newline):
// Valve's "Jupiter" (the LCD Deck) or "Galileo" (the OLED one).
inline bool steamDeckDmi(std::string_view vendor, std::string_view product) {
    vendor = detail::trimDmi(vendor);
    product = detail::trimDmi(product);
    return vendor == "Valve" && (product == "Jupiter" || product == "Galileo");
}

// General PC handheld detector (Linux DMI & Windows BIOS registry):
// Steam Deck (Valve Jupiter/Galileo), ASUS ROG Ally / Ally X (RC71L/RC72L),
// Lenovo Legion Go / Go S (83E1/83L3), MSI Claw (A1M/A2VM), AYANEO, GPD WIN.
inline bool handheldDmi(std::string_view vendor, std::string_view product) {
    if (steamDeckDmi(vendor, product)) return true;
    const std::string v = detail::lowerAscii(detail::trimDmi(vendor));
    const std::string p = detail::lowerAscii(detail::trimDmi(product));
    if (v.empty() && p.empty()) return false;

    // Valve Steam Deck (case-insensitive, e.g. Windows BIOS reporting "VALVE")
    if (detail::containsCi(v, "valve") && (detail::containsCi(p, "jupiter") || detail::containsCi(p, "galileo") || detail::containsCi(p, "steam deck")))
        return true;

    // ASUS ROG Ally / ROG Ally X
    if (detail::containsCi(v, "asus") &&
        (detail::containsCi(p, "rog ally") || detail::containsCi(p, "rc71l") || detail::containsCi(p, "rc72l")))
        return true;

    // Lenovo Legion Go / Legion Go S
    if (detail::containsCi(v, "lenovo") &&
        (detail::containsCi(p, "legion go") || detail::containsCi(p, "83e1") || detail::containsCi(p, "83l3")))
        return true;

    // MSI Claw (A1M / 7 AI+ / 8 AI+ A2VM)
    if ((detail::containsCi(v, "micro-star") || detail::containsCi(v, "msi")) &&
        (detail::containsCi(p, "claw") || detail::containsCi(p, "ms-1t41") || detail::containsCi(p, "ms-1t52")))
        return true;

    // AYANEO handhelds
    if (detail::containsCi(v, "ayaneo") || detail::containsCi(p, "ayaneo"))
        return true;

    // GPD WIN handhelds (WIN 3 / 4 / Mini / Max)
    if (detail::containsCi(v, "gpd") &&
        (detail::containsCi(p, "win") || detail::containsCi(p, "g1618") || detail::containsCi(p, "g1619") ||
         detail::containsCi(p, "g1621") || detail::containsCi(p, "g1628")))
        return true;

    return false;
}

}  // namespace xc::platform
