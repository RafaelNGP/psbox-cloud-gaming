// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Portable bridge for an optional native secondary display (e.g. dual-screen
// Android handhelds hosting SmartGlassActivity on the bottom touchscreen).
#pragma once

#include <cstdint>
#include <string>

namespace xc::platform {

struct SecondaryTouchEvent {
    enum class Kind : int { Down = 0, Move = 1, Up = 2 };
    Kind kind = Kind::Down;
    float nx = 0.0f;  // normalized 0..1 across secondary view width
    float ny = 0.0f;  // normalized 0..1 across secondary view height
};

bool isSecondaryDisplayAttached();
bool hadSecondaryDisplay();
void setSecondaryDisplayAttached(bool attached);

void publishSecondaryFrame(const uint32_t* rgba, int w, int h);
void clearSecondaryFrame();

// Returns 0 when native secondary layer is inactive (show WebView), or a
// monotonically increasing generation counter when a native frame is active.
uint64_t secondaryFrameGeneration();
void secondaryFrameSize(int& outW, int& outH);
bool copySecondaryFrame(uint32_t* dstRgba, int dstW, int dstH);

void pushSecondaryTouch(SecondaryTouchEvent ev);
bool popSecondaryTouch(SecondaryTouchEvent& out);
void clearSecondaryTouches();

// Secondary-screen native system IME (e.g. Android keyboard on bottom touchscreen while top screen shows text)
void setSecondaryImeRequest(bool active, const std::string& initialText, int maxLen);
bool isSecondaryImeRequested();
std::string secondaryImeInitialText();
int secondaryImeMaxLen();
void pushSecondaryImeText(const std::string& text, bool submitted);
bool pollSecondaryImeText(std::string& outText, bool& outSubmitted);

}  // namespace xc::platform
