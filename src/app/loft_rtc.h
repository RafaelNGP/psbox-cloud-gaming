// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include "input/controller.h"

namespace xc::ui { struct Fonts; }

namespace xc::app {

void tickLoftRtc();
bool drawLoftRtcGuest(const ui::Fonts& fonts);
bool isLoftRtcGuestWatching();
bool requestLoftRtcGuestBack();
void noteLoftHostInput(const input::ControllerState& pad);
bool loftRemoteP2Active();
input::ControllerState loftRemoteP2State();
#ifdef XC_NO_LOFT_RTC
inline void shareLoftVideo(const uint8_t*, std::size_t, uint32_t) {}
inline void shareLoftAudio(const uint8_t*, std::size_t, uint32_t) {}
inline void endLoftHostStream() {}
#else
void shareLoftVideo(const uint8_t* data, std::size_t size, uint32_t timestamp);
void shareLoftAudio(const uint8_t* data, std::size_t size, uint32_t timestamp);
void endLoftHostStream();
#endif

} // namespace xc::app
