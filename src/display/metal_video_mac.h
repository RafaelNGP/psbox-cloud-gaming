// SPDX-License-Identifier: GPL-3.0-or-later
// A Metal layer over SDL's view that shows the stream's pixel buffers from its
// own thread, one per refresh, so the main thread never waits for the screen.
#pragma once

#include <cstdint>

struct SDL_Window;

namespace xc::display::metalvideo {

// Main thread, every pass of the main loop: creates, shows or hides the layer.
// `sdlHasScreen`: SDL just drew a menu, which the layer must not cover.
void mainTick(SDL_Window* window, bool sdlHasScreen);
// True while the layer covers the window.
bool covering();
// The overlay in the 1920x1080 logical space, RGBA bytes; null removes it.
void setOverlay(const uint32_t* pixels, int x, int y, int w, int h, uint8_t opacity);
// Makes this the interpolator's sink.
void install();
// Stops the display link thread and releases Metal resources before window destruction.
void shutdown();

}  // namespace xc::display::metalvideo
