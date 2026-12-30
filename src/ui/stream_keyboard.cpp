// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "ui/stream_keyboard.h"
#include "ui/strings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace xc::ui {

namespace {

enum class KeyActionKind : uint8_t {
    Normal,
    ShiftToggle,
    CapsToggle,
    CtrlToggle,
    AltToggle,
    MacroAt,
    MacroDotCom,
    Done,
};

struct KeyDef {
    const char* label;
    const char* shifted;
    uint8_t vk;
    float weight;
    KeyActionKind kind = KeyActionKind::Normal;
};

constexpr KeyDef kRow0[] = {
    {"`", "~", 0xC0, 1.0f},  {"1", "!", '1', 1.0f},   {"2", "@", '2', 1.0f},
    {"3", "#", '3', 1.0f},   {"4", "$", '4', 1.0f},   {"5", "%", '5', 1.0f},
    {"6", "^", '6', 1.0f},   {"7", "&", '7', 1.0f},   {"8", "*", '8', 1.0f},
    {"9", "(", '9', 1.0f},   {"0", ")", '0', 1.0f},   {"-", "_", 0xBD, 1.0f},
    {"=", "+", 0xBB, 1.0f},  {"Bksp", "Bksp", 0x08, 1.8f},
};

constexpr KeyDef kRow1[] = {
    {"Tab", "Tab", 0x09, 1.5f}, {"q", "Q", 'Q', 1.0f}, {"w", "W", 'W', 1.0f},
    {"e", "E", 'E', 1.0f},      {"r", "R", 'R', 1.0f}, {"t", "T", 'T', 1.0f},
    {"y", "Y", 'Y', 1.0f},      {"u", "U", 'U', 1.0f}, {"i", "I", 'I', 1.0f},
    {"o", "O", 'O', 1.0f},      {"p", "P", 'P', 1.0f}, {"[", "{", 0xDB, 1.0f},
    {"]", "}", 0xDD, 1.0f},     {"\\", "|", 0xDC, 1.3f},
};

constexpr KeyDef kRow2[] = {
    {"Caps", "CAPS", 0x14, 1.7f, KeyActionKind::CapsToggle},
    {"a", "A", 'A', 1.0f}, {"s", "S", 'S', 1.0f}, {"d", "D", 'D', 1.0f},
    {"f", "F", 'F', 1.0f}, {"g", "G", 'G', 1.0f}, {"h", "H", 'H', 1.0f},
    {"j", "J", 'J', 1.0f}, {"k", "K", 'K', 1.0f}, {"l", "L", 'L', 1.0f},
    {";", ":", 0xBA, 1.0f}, {"'", "\"", 0xDE, 1.0f},
    {"Enter", "Enter", 0x0D, 2.1f},
};

constexpr KeyDef kRow3[] = {
    {"Shift", "SHIFT", 0x10, 2.0f, KeyActionKind::ShiftToggle},
    {"z", "Z", 'Z', 1.0f}, {"x", "X", 'X', 1.0f}, {"c", "C", 'C', 1.0f},
    {"v", "V", 'V', 1.0f}, {"b", "B", 'B', 1.0f}, {"n", "N", 'N', 1.0f},
    {"m", "M", 'M', 1.0f}, {",", "<", 0xBC, 1.0f}, {".", ">", 0xBE, 1.0f},
    {"/", "?", 0xBF, 1.0f}, {"Up", "Up", 0x26, 1.0f},
    {"Esc", "Esc", 0x1B, 1.8f},
};

constexpr KeyDef kRow4[] = {
    {"Ctrl", "CTRL", 0x11, 1.4f, KeyActionKind::CtrlToggle},
    {"Alt", "ALT", 0x12, 1.4f, KeyActionKind::AltToggle},
    {"@", "@", '2', 1.2f, KeyActionKind::MacroAt},
    {".com", ".com", 0, 1.6f, KeyActionKind::MacroDotCom},
    {"Space", "Space", 0x20, 4.4f},
    {"Left", "Left", 0x25, 1.0f},
    {"Down", "Down", 0x28, 1.0f},
    {"Right", "Right", 0x27, 1.0f},
    {"Done", "Done", 0, 1.8f, KeyActionKind::Done},
};

struct RowView {
    const KeyDef* keys;
    int count;
};

constexpr std::array<RowView, 5> kRows = {{
    {kRow0, static_cast<int>(std::size(kRow0))},
    {kRow1, static_cast<int>(std::size(kRow1))},
    {kRow2, static_cast<int>(std::size(kRow2))},
    {kRow3, static_cast<int>(std::size(kRow3))},
    {kRow4, static_cast<int>(std::size(kRow4))},
}};

constexpr int kPadX = 20;
constexpr int kHeaderH = 44;
constexpr int kPadBottom = 16;
constexpr int kGap = 8;

bool isLetterVk(uint8_t vk) { return vk >= 'A' && vk <= 'Z'; }

bool asciiToVk(char ch, uint8_t& outVk, bool& outShift) {
    outShift = false;
    if (ch >= 'a' && ch <= 'z') {
        outVk = static_cast<uint8_t>(ch - 'a' + 'A');
        return true;
    }
    if (ch >= 'A' && ch <= 'Z') {
        outVk = static_cast<uint8_t>(ch);
        outShift = true;
        return true;
    }
    if (ch >= '0' && ch <= '9') {
        outVk = static_cast<uint8_t>(ch);
        return true;
    }
    switch (ch) {
        case ' ':  outVk = 0x20; return true;
        case '\t': outVk = 0x09; return true;
        case '\n':
        case '\r': outVk = 0x0D; return true;
        case '\b': outVk = 0x08; return true;
        case '-':  outVk = 0xBD; return true;
        case '_':  outVk = 0xBD; outShift = true; return true;
        case '=':  outVk = 0xBB; return true;
        case '+':  outVk = 0xBB; outShift = true; return true;
        case '[':  outVk = 0xDB; return true;
        case '{':  outVk = 0xDB; outShift = true; return true;
        case ']':  outVk = 0xDD; return true;
        case '}':  outVk = 0xDD; outShift = true; return true;
        case '\\': outVk = 0xDC; return true;
        case '|':  outVk = 0xDC; outShift = true; return true;
        case ';':  outVk = 0xBA; return true;
        case ':':  outVk = 0xBA; outShift = true; return true;
        case '\'': outVk = 0xDE; return true;
        case '"':  outVk = 0xDE; outShift = true; return true;
        case '`':  outVk = 0xC0; return true;
        case '~':  outVk = 0xC0; outShift = true; return true;
        case ',':  outVk = 0xBC; return true;
        case '<':  outVk = 0xBC; outShift = true; return true;
        case '.':  outVk = 0xBE; return true;
        case '>':  outVk = 0xBE; outShift = true; return true;
        case '/':  outVk = 0xBF; return true;
        case '?':  outVk = 0xBF; outShift = true; return true;
        case '!':  outVk = '1';  outShift = true; return true;
        case '@':  outVk = '2';  outShift = true; return true;
        case '#':  outVk = '3';  outShift = true; return true;
        case '$':  outVk = '4';  outShift = true; return true;
        case '%':  outVk = '5';  outShift = true; return true;
        case '^':  outVk = '6';  outShift = true; return true;
        case '&':  outVk = '7';  outShift = true; return true;
        case '*':  outVk = '8';  outShift = true; return true;
        case '(':  outVk = '9';  outShift = true; return true;
        case ')':  outVk = '0';  outShift = true; return true;
        default:   return false;
    }
}

void computeRowRects(int r, std::vector<Rect>& out) {
    out.clear();
    const auto& row = kRows[static_cast<size_t>(r)];
    float totalWeight = 0.0f;
    for (int c = 0; c < row.count; ++c) totalWeight += row.keys[c].weight;
    const int availW = StreamKeyboard::kW - 2 * kPadX - kGap * (row.count - 1);
    const int gridH = StreamKeyboard::kH - kHeaderH - kPadBottom;
    const int rowH = (gridH - kGap * 4) / 5;
    const int y = kHeaderH + r * (rowH + kGap);
    float x = static_cast<float>(kPadX);
    for (int c = 0; c < row.count; ++c) {
        const float w = (row.keys[c].weight / totalWeight) * static_cast<float>(availW);
        const int ix = static_cast<int>(std::lround(x));
        const int iw = (c + 1 == row.count) ? (StreamKeyboard::kW - kPadX - ix) : static_cast<int>(std::lround(w));
        out.push_back(Rect{ix, y, std::max(1, iw), rowH});
        x += w + static_cast<float>(kGap);
    }
}

}  // namespace

void StreamKeyboard::open() {
    open_ = true;
    row_ = 1;
    col_ = 1;
    shift_ = false;
    caps_ = false;
    ctrl_ = false;
    alt_ = false;
}

void StreamKeyboard::close() {
    open_ = false;
    shift_ = false;
    caps_ = false;
    ctrl_ = false;
    alt_ = false;
}

void StreamKeyboard::enqueueKey(uint8_t vk, bool withShift, bool withCtrl, bool withAlt) {
    if (vk == 0 || queue_.size() >= 256) return;
    queue_.push_back({vk, withShift, withCtrl, withAlt});
}

void StreamKeyboard::enqueueText(const std::string& text, bool appendEnter) {
    for (char ch : text) {
        uint8_t vk = 0;
        bool sh = false;
        if (asciiToVk(ch, vk, sh)) {
            enqueueKey(vk, sh, false, false);
        }
    }
    if (appendEnter) enqueueKey(0x0D, false, false, false);
}

void StreamKeyboard::activateKey(int r, int c, bool& closed) {
    if (r < 0 || r >= static_cast<int>(kRows.size())) return;
    const auto& row = kRows[static_cast<size_t>(r)];
    if (c < 0 || c >= row.count) return;
    const KeyDef& k = row.keys[c];
    switch (k.kind) {
        case KeyActionKind::ShiftToggle:
            shift_ = !shift_;
            break;
        case KeyActionKind::CapsToggle:
            caps_ = !caps_;
            break;
        case KeyActionKind::CtrlToggle:
            ctrl_ = !ctrl_;
            break;
        case KeyActionKind::AltToggle:
            alt_ = !alt_;
            break;
        case KeyActionKind::MacroAt:
            enqueueKey('2', true, ctrl_, alt_);
            shift_ = ctrl_ = alt_ = false;
            break;
        case KeyActionKind::MacroDotCom:
            enqueueText(".com", false);
            shift_ = ctrl_ = alt_ = false;
            break;
        case KeyActionKind::Done:
            close();
            closed = true;
            break;
        case KeyActionKind::Normal: {
            const bool upper = isLetterVk(k.vk) ? (shift_ != caps_) : shift_;
            enqueueKey(k.vk, upper, ctrl_, alt_);
            shift_ = false;
            ctrl_ = false;
            alt_ = false;
            break;
        }
    }
}

bool StreamKeyboard::handle(const NavInput& in, bool& closed) {
    closed = false;
    if (!open_) return false;
    if (in.back) {
        close();
        closed = true;
        return true;
    }
    const int nRows = static_cast<int>(kRows.size());
    if (in.up) {
        const float ratio = static_cast<float>(col_) / static_cast<float>(std::max(1, kRows[static_cast<size_t>(row_)].count));
        row_ = (row_ + nRows - 1) % nRows;
        col_ = std::clamp(static_cast<int>(std::lround(ratio * static_cast<float>(kRows[static_cast<size_t>(row_)].count))),
                          0, kRows[static_cast<size_t>(row_)].count - 1);
    }
    if (in.down) {
        const float ratio = static_cast<float>(col_) / static_cast<float>(std::max(1, kRows[static_cast<size_t>(row_)].count));
        row_ = (row_ + 1) % nRows;
        col_ = std::clamp(static_cast<int>(std::lround(ratio * static_cast<float>(kRows[static_cast<size_t>(row_)].count))),
                          0, kRows[static_cast<size_t>(row_)].count - 1);
    }
    if (in.left) {
        const int cnt = kRows[static_cast<size_t>(row_)].count;
        col_ = (col_ + cnt - 1) % cnt;
    }
    if (in.right) {
        const int cnt = kRows[static_cast<size_t>(row_)].count;
        col_ = (col_ + 1) % cnt;
    }
    if (in.accept) {
        activateKey(row_, col_, closed);
    }
    return true;
}

bool StreamKeyboard::onTouchTap(float screenX, float screenY, bool& closed) {
    closed = false;
    if (!open_) return false;
    const float lx = screenX - static_cast<float>(kX);
    const float ly = screenY - static_cast<float>(kY);
    if (lx < 0.0f || ly < 0.0f || lx >= static_cast<float>(kW) || ly >= static_cast<float>(kH)) {
        return false;
    }
    std::vector<Rect> rects;
    for (int r = 0; r < static_cast<int>(kRows.size()); ++r) {
        computeRowRects(r, rects);
        for (int c = 0; c < static_cast<int>(rects.size()); ++c) {
            const Rect& rc = rects[static_cast<size_t>(c)];
            if (lx >= rc.x && lx < rc.x + rc.w && ly >= rc.y && ly < rc.y + rc.h) {
                row_ = r;
                col_ = c;
                activateKey(r, c, closed);
                return true;
            }
        }
    }
    return true;
}

void StreamKeyboard::pump(uint64_t nowMs, std::vector<input::KeyEvent>& outKeys) {
    if (activeStroke_.holding) {
        if (nowMs < activeStroke_.untilMs) return;
        const Stroke& s = activeStroke_.stroke;
        outKeys.push_back({s.vk, false});
        if (s.shift) outKeys.push_back({0x10, false});
        if (s.ctrl)  outKeys.push_back({0x11, false});
        if (s.alt)   outKeys.push_back({0x12, false});
        activeStroke_.holding = false;
        activeStroke_.inGap = true;
        activeStroke_.untilMs = nowMs + kGapMs;
        return;
    }
    if (activeStroke_.inGap) {
        if (nowMs < activeStroke_.untilMs) return;
        activeStroke_.inGap = false;
    }
    if (queue_.empty()) return;
    const Stroke s = queue_.front();
    queue_.pop_front();
    if (s.ctrl)  outKeys.push_back({0x11, true});
    if (s.alt)   outKeys.push_back({0x12, true});
    if (s.shift) outKeys.push_back({0x10, true});
    outKeys.push_back({s.vk, true});
    activeStroke_.holding = true;
    activeStroke_.inGap = false;
    activeStroke_.stroke = s;
    activeStroke_.untilMs = nowMs + kHoldMs;
}

void StreamKeyboard::releaseHeld(std::vector<input::KeyEvent>& outKeys) {
    if (activeStroke_.holding) {
        const Stroke& s = activeStroke_.stroke;
        outKeys.push_back({s.vk, false});
        if (s.shift) outKeys.push_back({0x10, false});
        if (s.ctrl)  outKeys.push_back({0x11, false});
        if (s.alt)   outKeys.push_back({0x12, false});
    }
    activeStroke_ = {};
    queue_.clear();
}

void StreamKeyboard::render(Canvas& c) const {
    c.reset(kW, kH);
    c.fillRect({0, 0, kW, kH}, rgba(18, 20, 26, 238), 16);
    c.strokeRect({0, 0, kW, kH}, rgba(255, 255, 255, 42), 2, 16);

    const Color kText = rgba(242, 245, 250);
    const Color kMuted = rgba(168, 178, 196);
    const Color kKeyBg = rgba(42, 46, 56, 245);
    const Color kModActive = rgba(16, 124, 16, 250);
    const Color kFocusBg = rgba(244, 247, 252, 255);
    const Color kFocusFg = rgba(18, 20, 26, 255);

    const std::string header = tr(Str::MenuVirtualKeyboard);
    fonts_.semibold.draw(c, header, kPadX, 12, 22, kText);
    std::string hint = "Shift/Caps/Ctrl/Alt  •  ";
    if (shift_) hint += "[SHIFT] ";
    if (caps_)  hint += "[CAPS] ";
    if (ctrl_)  hint += "[CTRL] ";
    if (alt_)   hint += "[ALT] ";
    hint += "Done / B: Close";
    const int hw = fonts_.regular.measure(hint, 18);
    fonts_.regular.draw(c, hint, kW - kPadX - hw, 14, 18, kMuted);

    std::vector<Rect> rects;
    for (int r = 0; r < static_cast<int>(kRows.size()); ++r) {
        const auto& row = kRows[static_cast<size_t>(r)];
        computeRowRects(r, rects);
        for (int col = 0; col < row.count; ++col) {
            const Rect& rc = rects[static_cast<size_t>(col)];
            const KeyDef& k = row.keys[col];
            const bool focused = (r == row_ && col == col_);
            const bool modOn = (k.kind == KeyActionKind::ShiftToggle && shift_) ||
                               (k.kind == KeyActionKind::CapsToggle && caps_) ||
                               (k.kind == KeyActionKind::CtrlToggle && ctrl_) ||
                               (k.kind == KeyActionKind::AltToggle && alt_);
            const Color bg = focused ? kFocusBg : (modOn ? kModActive : kKeyBg);
            const Color fg = focused ? kFocusFg : kText;
            c.fillRect(rc, bg, 8);
            if (!focused) {
                c.strokeRect(rc, rgba(255, 255, 255, 28), 1, 8);
            }
            const bool showShifted = isLetterVk(k.vk) ? (shift_ != caps_) : shift_;
            const char* lbl = showShifted ? k.shifted : k.label;
            const int px = (std::strlen(lbl) > 2) ? 20 : 24;
            const int tw = fonts_.semibold.measure(lbl, px);
            const int tx = rc.x + (rc.w - tw) / 2;
            const int ty = fonts_.semibold.centeredY(rc.y, rc.h, px);
            fonts_.semibold.draw(c, lbl, tx, ty, px, fg);
        }
    }
}

Canvas StreamKeyboard::render() const {
    Canvas c(0, 0);
    render(c);
    return c;
}

}  // namespace xc::ui
