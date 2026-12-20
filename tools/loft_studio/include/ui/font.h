// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ui/canvas.h"
#include <string_view>

// Studio draws accessible text in the DOM outside the room framebuffer.
namespace xc::ui {
class Font {
public:
    bool loaded() const { return false; }
    int measure(std::string_view, int) const { return 0; }
    int centeredY(int y, int, int) const { return y; }
    int draw(Canvas&, std::string_view, int, int, int, Color) const { return 0; }
    int drawTruncated(Canvas&, std::string_view, int, int, int, int, Color) const { return 0; }
};
struct Fonts { Font regular, bold, semibold; };
}
