// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cmath>

namespace xc::loft::kart {

// Round the double result once. Platform atan2f implementations differ enough
// for steering to drift over the course of a recorded championship.
inline float kartHeading(float y, float x) {
    return static_cast<float>(std::atan2(static_cast<double>(y), static_cast<double>(x)));
}

} // namespace xc::loft::kart
