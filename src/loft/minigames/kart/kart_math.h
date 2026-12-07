// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cmath>

namespace xc::loft::kart {

// Round the double result once. Platform atan2f implementations differ enough
// for steering to drift over the course of a recorded championship.
inline float kartHeading(float y, float x) {
    return static_cast<float>(std::atan2(static_cast<double>(y), static_cast<double>(x)));
}

// The PS5 float math library drifts from the NAS over a full cup. On PS5
// round from binary64; retain the existing protocol-v7 math elsewhere.
// Track coordinates are bounded, so the sum of squares cannot overflow.
inline float kartLength(float x, float y) {
#if defined(XC_KART_WIDE_MATH)
    const double dx = x, dy = y;
    return static_cast<float>(std::sqrt(dx * dx + dy * dy));
#else
    return std::hypot(x, y);
#endif
}

inline float kartSin(float angle) {
#if defined(XC_KART_WIDE_MATH)
    return static_cast<float>(std::sin(static_cast<double>(angle)));
#else
    return std::sin(angle);
#endif
}

inline float kartCos(float angle) {
#if defined(XC_KART_WIDE_MATH)
    return static_cast<float>(std::cos(static_cast<double>(angle)));
#else
    return std::cos(angle);
#endif
}

} // namespace xc::loft::kart
