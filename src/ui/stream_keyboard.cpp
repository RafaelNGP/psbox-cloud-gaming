// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "ui/stream_keyboard.h"
#include "ui/pad_glyphs.h"
#include "ui/strings.h"
#include "util/log.h"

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
    Space,
    DockToggle,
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
    {"@", "@", '2', 1.1f, KeyActionKind::MacroAt},
    {".com", ".com", 0, 1.5f, KeyActionKind::MacroDotCom},
    {"Space", "Space", 0x20, 3.2f, KeyActionKind::Space},
    {"Move", "Move", 0, 1.2f, KeyActionKind::DockToggle},
    {"Left", "Left", 0x25, 1.0f},
    {"Down", "Down", 0x28, 1.0f},
    {"Right", "Right", 0x27, 1.0f},
    {"OK", "OK", 0, 1.8f, KeyActionKind::Done},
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
constexpr int kHeaderH = 54;
constexpr int kFooterH = 34;
constexpr int kPadBottom = 6;
constexpr int kGap = 8;
constexpr size_t kMaxEchoChars = 64;

bool isLetterVk(uint8_t vk) { return vk >= 'A' && vk <= 'Z'; }

bool asciiToUsVk(char ch, uint8_t& outVk, bool& outShift) {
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

// Translates an ASCII character into the physical US VK/scancode + modifier chord
// that produces that character on the remote GFN Windows VM's keyboardLayout.
bool asciiToLayoutStroke(char ch, StreamKeyboard::TargetLayout layout,
                         uint8_t& outVk, bool& outShift, bool& outCtrl, bool& outAlt,
                         bool& outDeadKey) {
    outCtrl = false;
    outAlt = false;
    outDeadKey = false;
    if (!asciiToUsVk(ch, outVk, outShift)) return false;
    if (layout == StreamKeyboard::TargetLayout::UsQwerty) return true;

    switch (layout) {
        case StreamKeyboard::TargetLayout::PtBr:
            switch (ch) {
                case ';':  outVk = 0xBF; outShift = false; return true;
                case ':':  outVk = 0xBF; outShift = true;  return true;
                case '\'': outVk = 0xC0; outShift = false; return true;
                case '"':  outVk = 0xC0; outShift = true;  return true;
                case '/':  outVk = 0xC1; outShift = false; return true;
                case '?':  outVk = 0xC1; outShift = true;  return true;
                case '\\': outVk = 0xE2; outShift = false; return true;
                case '|':  outVk = 0xE2; outShift = true;  return true;
                case '[':  outVk = 0xDD; outShift = false; return true;
                case '{':  outVk = 0xDD; outShift = true;  return true;
                case ']':  outVk = 0xDC; outShift = false; return true;
                case '}':  outVk = 0xDC; outShift = true;  return true;
                case '`':  outVk = 0xDB; outShift = true;  outDeadKey = true; return true;
                case '~':  outVk = 0xDE; outShift = false; outDeadKey = true; return true;
                case '^':  outVk = 0xDE; outShift = true;  outDeadKey = true; return true;
                default:   return true;
            }
        case StreamKeyboard::TargetLayout::DeDe:
            switch (ch) {
                case 'y':  outVk = 'Z';  outShift = false; return true;
                case 'Y':  outVk = 'Z';  outShift = true;  return true;
                case 'z':  outVk = 'Y';  outShift = false; return true;
                case 'Z':  outVk = 'Y';  outShift = true;  return true;
                case '@':  outVk = 'Q';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '-':  outVk = 0xBF; outShift = false; return true;
                case '_':  outVk = 0xBF; outShift = true;  return true;
                case '/':  outVk = '7';  outShift = true;  return true;
                case '?':  outVk = 0xBD; outShift = true;  return true;
                case '+':  outVk = 0xDD; outShift = false; return true;
                case '*':  outVk = 0xDD; outShift = true;  return true;
                case '=':  outVk = '0';  outShift = true;  return true;
                case '"':  outVk = '2';  outShift = true;  return true;
                case ';':  outVk = 0xBC; outShift = true;  return true;
                case ':':  outVk = 0xBE; outShift = true;  return true;
                case '(':  outVk = '8';  outShift = true;  return true;
                case ')':  outVk = '9';  outShift = true;  return true;
                case '&':  outVk = '6';  outShift = true;  return true;
                case '#':  outVk = 0xDC; outShift = false; return true;
                case '\'': outVk = 0xDC; outShift = true;  return true;
                case '<':  outVk = 0xE2; outShift = false; return true;
                case '>':  outVk = 0xE2; outShift = true;  return true;
                case '|':  outVk = 0xE2; outShift = false; outCtrl = true; outAlt = true; return true;
                case '\\': outVk = 0xBD; outShift = false; outCtrl = true; outAlt = true; return true;
                case '[':  outVk = '8';  outShift = false; outCtrl = true; outAlt = true; return true;
                case ']':  outVk = '9';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '{':  outVk = '7';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '}':  outVk = '0';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '~':  outVk = 0xDD; outShift = false; outCtrl = true; outAlt = true; return true;
                case '^':  outVk = 0xC0; outShift = false; outDeadKey = true; return true;
                case '`':  outVk = 0xBB; outShift = true;  outDeadKey = true; return true;
                default:   return true;
            }
        case StreamKeyboard::TargetLayout::FrFr:
            if (ch >= '0' && ch <= '9') {
                outVk = static_cast<uint8_t>(ch);
                outShift = true;  // AZERTY top row requires Shift for digits
                return true;
            }
            switch (ch) {
                case 'a':  outVk = 'Q';  outShift = false; return true;
                case 'A':  outVk = 'Q';  outShift = true;  return true;
                case 'q':  outVk = 'A';  outShift = false; return true;
                case 'Q':  outVk = 'A';  outShift = true;  return true;
                case 'z':  outVk = 'W';  outShift = false; return true;
                case 'Z':  outVk = 'W';  outShift = true;  return true;
                case 'w':  outVk = 'Z';  outShift = false; return true;
                case 'W':  outVk = 'Z';  outShift = true;  return true;
                case 'm':  outVk = 0xBA; outShift = false; return true;
                case 'M':  outVk = 0xBA; outShift = true;  return true;
                case '@':  outVk = '0';  outShift = false; outCtrl = true; outAlt = true; return true;
                case ',':  outVk = 'M';  outShift = false; return true;
                case '?':  outVk = 'M';  outShift = true;  return true;
                case ';':  outVk = 0xBC; outShift = false; return true;
                case '.':  outVk = 0xBC; outShift = true;  return true;
                case ':':  outVk = 0xBE; outShift = false; return true;
                case '/':  outVk = 0xBE; outShift = true;  return true;
                case '!':  outVk = 0xBF; outShift = false; return true;
                case '-':  outVk = '6';  outShift = false; return true;
                case '_':  outVk = '8';  outShift = false; return true;
                case '=':  outVk = 0xBB; outShift = false; return true;
                case '+':  outVk = 0xBB; outShift = true;  return true;
                case '&':  outVk = '1';  outShift = false; return true;
                case '"':  outVk = '3';  outShift = false; return true;
                case '\'': outVk = '4';  outShift = false; return true;
                case '(':  outVk = '5';  outShift = false; return true;
                case ')':  outVk = 0xBD; outShift = false; return true;
                case '$':  outVk = 0xDD; outShift = false; return true;
                case '*':  outVk = 0xDC; outShift = false; return true;
                case '%':  outVk = 0xDE; outShift = true;  return true;
                case '#':  outVk = '3';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '{':  outVk = '4';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '[':  outVk = '5';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '|':  outVk = '6';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '\\': outVk = '8';  outShift = false; outCtrl = true; outAlt = true; return true;
                case ']':  outVk = 0xBD; outShift = false; outCtrl = true; outAlt = true; return true;
                case '}':  outVk = 0xBB; outShift = false; outCtrl = true; outAlt = true; return true;
                case '<':  outVk = 0xE2; outShift = false; return true;
                case '>':  outVk = 0xE2; outShift = true;  return true;
                case '^':  outVk = 0xDB; outShift = false; outDeadKey = true; return true;
                case '~':  outVk = '2';  outShift = false; outCtrl = true; outAlt = true; outDeadKey = true; return true;
                case '`':  outVk = '7';  outShift = false; outCtrl = true; outAlt = true; outDeadKey = true; return true;
                default:   return true;
            }
        case StreamKeyboard::TargetLayout::EsEs:
            switch (ch) {
                case '@':  outVk = '2';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '#':  outVk = '3';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '-':  outVk = 0xBF; outShift = false; return true;
                case '_':  outVk = 0xBF; outShift = true;  return true;
                case ';':  outVk = 0xBC; outShift = true;  return true;
                case ':':  outVk = 0xBE; outShift = true;  return true;
                case '/':  outVk = '7';  outShift = true;  return true;
                case '?':  outVk = 0xBD; outShift = true;  return true;
                case '\'': outVk = 0xBD; outShift = false; return true;
                case '"':  outVk = '2';  outShift = true;  return true;
                case '+':  outVk = 0xDD; outShift = false; return true;
                case '*':  outVk = 0xDD; outShift = true;  return true;
                case '=':  outVk = '0';  outShift = true;  return true;
                case '(':  outVk = '8';  outShift = true;  return true;
                case ')':  outVk = '9';  outShift = true;  return true;
                case '&':  outVk = '6';  outShift = true;  return true;
                case '<':  outVk = 0xE2; outShift = false; return true;
                case '>':  outVk = 0xE2; outShift = true;  return true;
                case '\\': outVk = 0xC0; outShift = false; outCtrl = true; outAlt = true; return true;
                case '|':  outVk = '1';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '~':  outVk = '4';  outShift = false; outCtrl = true; outAlt = true; return true;
                case '[':  outVk = 0xDB; outShift = false; outCtrl = true; outAlt = true; return true;
                case ']':  outVk = 0xDD; outShift = false; outCtrl = true; outAlt = true; return true;
                case '{':  outVk = 0xDE; outShift = false; outCtrl = true; outAlt = true; return true;
                case '}':  outVk = 0xDC; outShift = false; outCtrl = true; outAlt = true; return true;
                case '`':  outVk = 0xDB; outShift = false; outDeadKey = true; return true;
                case '^':  outVk = 0xDB; outShift = true;  outDeadKey = true; return true;
                default:   return true;
            }
        case StreamKeyboard::TargetLayout::ItIt:
            switch (ch) {
                case '@':  outVk = 0xBA; outShift = false; outCtrl = true; outAlt = true; return true;
                case '#':  outVk = 0xDE; outShift = false; outCtrl = true; outAlt = true; return true;
                case '-':  outVk = 0xBF; outShift = false; return true;
                case '_':  outVk = 0xBF; outShift = true;  return true;
                case ';':  outVk = 0xBC; outShift = true;  return true;
                case ':':  outVk = 0xBE; outShift = true;  return true;
                case '/':  outVk = '7';  outShift = true;  return true;
                case '?':  outVk = 0xBD; outShift = true;  return true;
                case '\'': outVk = 0xBD; outShift = false; return true;
                case '"':  outVk = '2';  outShift = true;  return true;
                case '+':  outVk = 0xDD; outShift = false; return true;
                case '*':  outVk = 0xDD; outShift = true;  return true;
                case '=':  outVk = '0';  outShift = true;  return true;
                case '(':  outVk = '8';  outShift = true;  return true;
                case ')':  outVk = '9';  outShift = true;  return true;
                case '&':  outVk = '6';  outShift = true;  return true;
                case '<':  outVk = 0xE2; outShift = false; return true;
                case '>':  outVk = 0xE2; outShift = true;  return true;
                case '\\': outVk = 0xC0; outShift = false; return true;
                case '|':  outVk = 0xC0; outShift = true;  return true;
                case '[':  outVk = 0xDB; outShift = false; outCtrl = true; outAlt = true; return true;
                case ']':  outVk = 0xDD; outShift = false; outCtrl = true; outAlt = true; return true;
                case '{':  outVk = 0xDB; outShift = true;  outCtrl = true; outAlt = true; return true;
                case '}':  outVk = 0xDD; outShift = true;  outCtrl = true; outAlt = true; return true;
                case '^':  outVk = 0xBB; outShift = true;  return true;  // non-dead in Windows KBDIT
                default:   return true;
            }
        case StreamKeyboard::TargetLayout::UsQwerty:
            return true;
    }
    return true;
}

// Decodes one UTF-8 codepoint starting at `i` and advances `i`.
uint32_t decodeUtf8(const std::string& s, size_t& i) {
    const unsigned char c0 = static_cast<unsigned char>(s[i]);
    if (c0 < 0x80) {
        ++i;
        return c0;
    }
    if ((c0 & 0xE0) == 0xC0 && i + 1 < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        if ((c1 & 0xC0) == 0x80) {
            i += 2;
            return ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
        }
    } else if ((c0 & 0xF0) == 0xE0 && i + 2 < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80) {
            i += 3;
            return ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
        }
    } else if ((c0 & 0xF8) == 0xF0 && i + 3 < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
        const unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80) {
            i += 4;
            return ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
        }
    }
    ++i;
    return 0xFFFDu;
}

// ASCII fallback for common Latin-1 / Latin-Extended diacritics & smart punctuation.
const char* transliterateLatin(uint32_t cp) {
    switch (cp) {
        case 0x00A0: return " ";
        case 0x00C0: case 0x00C1: case 0x00C2: case 0x00C3: case 0x00C4: case 0x00C5: return "A";
        case 0x00E0: case 0x00E1: case 0x00E2: case 0x00E3: case 0x00E4: case 0x00E5: return "a";
        case 0x00C7: return "C";
        case 0x00E7: return "c";
        case 0x00C8: case 0x00C9: case 0x00CA: case 0x00CB: return "E";
        case 0x00E8: case 0x00E9: case 0x00EA: case 0x00EB: return "e";
        case 0x00CC: case 0x00CD: case 0x00CE: case 0x00CF: return "I";
        case 0x00EC: case 0x00ED: case 0x00EE: case 0x00EF: return "i";
        case 0x00D1: return "N";
        case 0x00F1: return "n";
        case 0x00D2: case 0x00D3: case 0x00D4: case 0x00D5: case 0x00D6: case 0x00D8: return "O";
        case 0x00F2: case 0x00F3: case 0x00F4: case 0x00F5: case 0x00F6: case 0x00F8: return "o";
        case 0x00D9: case 0x00DA: case 0x00DB: case 0x00DC: return "U";
        case 0x00F9: case 0x00FA: case 0x00FB: case 0x00FC: return "u";
        case 0x00DD: return "Y";
        case 0x00FD: case 0x00FF: return "y";
        case 0x00DF: return "ss";
        case 0x2018: case 0x2019: return "'";
        case 0x201C: case 0x201D: return "\"";
        case 0x2013: case 0x2014: return "-";
        default:     return nullptr;
    }
}

void computeRowRects(int r, std::vector<Rect>& out) {
    out.clear();
    const auto& row = kRows[static_cast<size_t>(r)];
    float totalWeight = 0.0f;
    for (int c = 0; c < row.count; ++c) totalWeight += row.keys[c].weight;
    const int availW = StreamKeyboard::kW - 2 * kPadX - kGap * (row.count - 1);
    const int gridH = StreamKeyboard::kH - kHeaderH - kFooterH - kPadBottom;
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

Rect computeEchoBoxRect() {
    // Centered between the left title/mod area and right Close hint.
    return Rect{340, 10, 680, 34};
}

}  // namespace

StreamKeyboard::TargetLayout StreamKeyboard::targetLayoutForLanguage(Language lang) {
    switch (lang) {
        case Language::PortugueseBR: return TargetLayout::PtBr;
        case Language::Spanish:      return TargetLayout::EsEs;
        case Language::French:       return TargetLayout::FrFr;
        case Language::German:       return TargetLayout::DeDe;
        case Language::Italian:      return TargetLayout::ItIt;
        case Language::English:
        case Language::Korean:
        default:                     return TargetLayout::UsQwerty;
    }
}

void StreamKeyboard::open() {
    open_ = true;
    row_ = 1;
    col_ = 1;
    shift_ = false;
    caps_ = false;
    ctrl_ = false;
    alt_ = false;
    echo_.clear();
}

void StreamKeyboard::close() {
    // Intentionally does NOT call releaseHeld() so queued/in-flight 32 ms strokes
    // and macros (e.g. ".com") finish draining via pump().
    open_ = false;
    shift_ = false;
    caps_ = false;
    ctrl_ = false;
    alt_ = false;
    echo_.clear();
}

std::string StreamKeyboard::displayedEcho() const {
    if (!maskEcho_) return echo_;
    std::string masked;
    masked.reserve(echo_.size() * 3);
    for (size_t i = 0; i < echo_.size(); ++i) masked += "•";
    return masked;
}

void StreamKeyboard::appendEchoChar(char ch) {
    if (ch < 0x20 || ch > 0x7E) return;
    echo_.push_back(ch);
    if (echo_.size() > kMaxEchoChars) {
        echo_.erase(0, echo_.size() - kMaxEchoChars);
    }
}

void StreamKeyboard::popEchoChar() {
    if (!echo_.empty()) echo_.pop_back();
}

Rect StreamKeyboard::echoMaskBadgeRect() const {
    const Rect box = computeEchoBoxRect();
    return Rect{box.x + box.w - 118, box.y + 4, 112, box.h - 8};
}

void StreamKeyboard::enqueueKey(uint8_t vk, bool withShift, bool withCtrl, bool withAlt) {
    if (vk == 0 || queue_.size() >= 256) return;
    queue_.push_back({vk, withShift, withCtrl, withAlt});
}

void StreamKeyboard::enqueueAsciiChar(char ch, bool withCtrl, bool withAlt) {
    uint8_t vk = 0;
    bool sh = false;
    bool layCtrl = false;
    bool layAlt = false;
    bool isDeadKey = false;
    if (!withCtrl && !withAlt) {
        if (!asciiToLayoutStroke(ch, targetLayout_, vk, sh, layCtrl, layAlt, isDeadKey)) return;
        if (isDeadKey) {
            if (queue_.size() + 2 > 256) return;
            enqueueKey(vk, sh, layCtrl, layAlt);
            enqueueKey(0x20, false, false, false);  // Space commits standalone dead-key glyph
        } else {
            enqueueKey(vk, sh, layCtrl, layAlt);
        }
    } else if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
        // Keep letter remapping active for Ctrl/Alt shortcuts (e.g. Ctrl+A / Ctrl+Z on AZERTY/QWERTZ).
        bool ignoredDead = false;
        if (!asciiToLayoutStroke(ch, targetLayout_, vk, sh, layCtrl, layAlt, ignoredDead)) return;
        enqueueKey(vk, sh, withCtrl, withAlt);
    } else {
        if (!asciiToUsVk(ch, vk, sh)) return;
        enqueueKey(vk, sh, withCtrl, withAlt);
    }
    if (ch == '\b') {
        popEchoChar();
    } else if (ch == '\r' || ch == '\n' || ch == '\t') {
        echo_.clear();
    } else if (!withCtrl && !withAlt && ch >= 0x20 && ch <= 0x7E) {
        appendEchoChar(ch);
    }
}

void StreamKeyboard::enqueueText(const std::string& text, bool appendEnter) {
    size_t dropped = 0;
    for (size_t i = 0; i < text.size();) {
        const uint32_t cp = decodeUtf8(text, i);
        if (cp < 0x80u) {
            const char ch = static_cast<char>(cp);
            uint8_t vk = 0;
            bool sh = false;
            bool layCtrl = false;
            bool layAlt = false;
            bool isDeadKey = false;
            if (asciiToLayoutStroke(ch, targetLayout_, vk, sh, layCtrl, layAlt, isDeadKey)) {
                if (isDeadKey) {
                    if (queue_.size() + 2 > 256) continue;
                    enqueueKey(vk, sh, layCtrl, layAlt);
                    enqueueKey(0x20, false, false, false);
                } else {
                    enqueueKey(vk, sh, layCtrl, layAlt);
                }
                if (ch == '\b') popEchoChar();
                else if (ch == '\r' || ch == '\n' || ch == '\t') echo_.clear();
                else if (ch >= 0x20 && ch <= 0x7E) appendEchoChar(ch);
            } else if (cp >= 0x20u) {
                ++dropped;
            }
            continue;
        }
        if (const char* fallback = transliterateLatin(cp)) {
            for (const char* p = fallback; *p; ++p) {
                enqueueAsciiChar(*p, false, false);
            }
        } else {
            ++dropped;
        }
    }
    if (dropped > 0) {
        XC_LOGW("stream keyboard: skipped %zu unsupported non-ASCII character(s) in enqueueText", dropped);
    }
    if (appendEnter) {
        enqueueKey(0x0D, false, false, false);
        echo_.clear();
    }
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
            enqueueAsciiChar('@', ctrl_, alt_);
            shift_ = ctrl_ = alt_ = false;
            break;
        case KeyActionKind::MacroDotCom:
            enqueueText(".com", false);
            shift_ = ctrl_ = alt_ = false;
            break;
        case KeyActionKind::Space:
            enqueueKey(0x20, shift_, ctrl_, alt_);
            if (!ctrl_ && !alt_) appendEchoChar(' ');
            shift_ = ctrl_ = alt_ = false;
            break;
        case KeyActionKind::DockToggle:
            toggleDock();
            break;
        case KeyActionKind::Done:
            close();
            closed = true;
            break;
        case KeyActionKind::Normal: {
            const bool upper = isLetterVk(k.vk) ? (shift_ != caps_) : shift_;
            const char* lbl = upper ? k.shifted : k.label;
            const bool singlePrintable = (std::strlen(lbl) == 1 && lbl[0] >= 0x20 && lbl[0] <= 0x7E);
            if (singlePrintable) {
                enqueueAsciiChar(lbl[0], ctrl_, alt_);
            } else {
                enqueueKey(k.vk, upper, ctrl_, alt_);
                if (k.vk == 0x08) {
                    popEchoChar();
                } else if (k.vk == 0x0D || k.vk == 0x09 || k.vk == 0x1B) {
                    echo_.clear();
                }
            }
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
    if (in.r1) {
        toggleDock();
    }
    if (in.l1) {
        shift_ = !shift_;
    }
    if (in.l3) {
        toggleEchoMask();
    }
    if (in.square) {
        enqueueKey(0x08, false, false, false);
        popEchoChar();
    }
    if (in.triangle) {
        enqueueKey(0x20, false, false, false);
        appendEchoChar(' ');
    }
    if (in.options) {
        enqueueKey(0x0D, false, false, false);
        echo_.clear();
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
    const float ly = screenY - static_cast<float>(posY());
    if (lx < 0.0f || ly < 0.0f || lx >= static_cast<float>(kW) || ly >= static_cast<float>(kH)) {
        return false;
    }
    const Rect maskRc = echoMaskBadgeRect();
    if (lx >= maskRc.x && lx < maskRc.x + maskRc.w && ly >= maskRc.y && ly < maskRc.y + maskRc.h) {
        toggleEchoMask();
        return true;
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
    const Color kOkBg = rgba(16, 124, 16, 215);
    const Color kModActive = rgba(16, 124, 16, 250);
    const Color kFocusBg = rgba(244, 247, 252, 255);
    const Color kFocusFg = rgba(18, 20, 26, 255);

    const GlyphStyle style = g_glyphStyle.load();
    const char* confirmGlyph = shortButtonGlyph(style, circleConfirms_ ? PadButton::Circle : PadButton::Cross);
    const char* backGlyph = shortButtonGlyph(style, circleConfirms_ ? PadButton::Cross : PadButton::Circle);
    const char* sqGlyph = shortButtonGlyph(style, PadButton::Square);
    const char* triGlyph = shortButtonGlyph(style, PadButton::Triangle);
    const char* l1Glyph = shortButtonGlyph(style, PadButton::L1);
    const char* r1Glyph = shortButtonGlyph(style, PadButton::R1);
    const char* l3Glyph = shortButtonGlyph(style, PadButton::L3);
    const char* optGlyph = shortButtonGlyph(style, PadButton::Options);

    // Header left: title + compact active modifier badges
    const std::string header = tr(Str::MenuVirtualKeyboard);
    const int titleEnd = fonts_.semibold.drawTruncated(c, header, kPadX, 14, 20, 210, kText);
    int modX = titleEnd + 10;
    auto drawModPill = [&](const char* tag) {
        if (modX + 54 > 332) return;
        const int pw = fonts_.bold.measure(tag, 12) + 12;
        c.fillRect({modX, 16, pw, 22}, kModActive, 6);
        fonts_.bold.draw(c, tag, modX + 6, fonts_.bold.centeredY(16, 22, 12), 12, kText);
        modX += pw + 5;
    };
    if (shift_) drawModPill("SHF");
    if (caps_)  drawModPill("CAP");
    if (ctrl_)  drawModPill("CTL");
    if (alt_)   drawModPill("ALT");

    // Header center: live typed echo strip + L3 privacy mask badge
    const Rect echoBox = computeEchoBoxRect();
    const Rect maskRc = echoMaskBadgeRect();
    c.fillRect(echoBox, rgba(10, 12, 16, 240), 8);
    c.strokeRect(echoBox, echo_.empty() ? rgba(255, 255, 255, 38) : rgba(34, 197, 94, 140), 1, 8);

    const int echoTextX = echoBox.x + 12;
    const int echoAvailW = std::max(40, maskRc.x - echoTextX - 10);
    if (echo_.empty()) {
        fonts_.regular.drawTruncated(c, tr(Str::StreamKbTypeHint), echoTextX,
                                     fonts_.regular.centeredY(echoBox.y, echoBox.h, 16), 16, echoAvailW,
                                     rgba(130, 140, 158));
    } else {
        std::string shown = displayedEcho();
        // Keep the latest typed characters visible when longer than the preview box.
        while (!shown.empty() && fonts_.semibold.measure(shown, 18) > echoAvailW) {
            if (maskEcho_ && shown.size() >= 3) shown.erase(0, 3);
            else shown.erase(0, 1);
        }
        fonts_.semibold.draw(c, shown, echoTextX, fonts_.semibold.centeredY(echoBox.y, echoBox.h, 18), 18, kText);
    }

    c.fillRect(maskRc, maskEcho_ ? rgba(16, 124, 16, 190) : rgba(255, 255, 255, 22), 6);
    const std::string maskLabel = std::string(l3Glyph) + " " + tr(maskEcho_ ? Str::StreamKbShow : Str::StreamKbMask);
    const int mlw = fonts_.semibold.measure(maskLabel, 13);
    fonts_.semibold.drawTruncated(c, maskLabel, maskRc.x + std::max(4, (maskRc.w - mlw) / 2),
                                  fonts_.semibold.centeredY(maskRc.y, maskRc.h, 13), 13, maskRc.w - 8,
                                  maskEcho_ ? kText : kMuted);

    // Header right: localized OK / Close glyph hint (auto-shrunk to never collide with echoBox)
    const std::string rightHint = std::string(tr(Str::StreamKbOk)) + " / " + backGlyph + ": " + tr(Str::StreamKbClose);
    const int maxRightHintW = std::max(80, kW - kPadX - (echoBox.x + echoBox.w + 12));
    int rhPx = 17;
    while (rhPx > 13 && fonts_.regular.measure(rightHint, rhPx) > maxRightHintW) --rhPx;
    const int rhw = std::min(fonts_.regular.measure(rightHint, rhPx), maxRightHintW);
    fonts_.regular.drawTruncated(c, rightHint, kW - kPadX - rhw,
                                 fonts_.regular.centeredY(echoBox.y, echoBox.h, rhPx), rhPx, maxRightHintW, kMuted);

    // 5-row keyboard grid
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
            const Color bg = focused ? kFocusBg
                           : modOn   ? kModActive
                           : (k.kind == KeyActionKind::Done ? kOkBg : kKeyBg);
            const Color fg = focused ? kFocusFg : kText;
            c.fillRect(rc, bg, 8);
            if (!focused) {
                c.strokeRect(rc, rgba(255, 255, 255, 28), 1, 8);
            }
            const bool showShifted = isLetterVk(k.vk) ? (shift_ != caps_) : shift_;
            const char* lbl = (k.kind == KeyActionKind::Done)       ? tr(Str::StreamKbOk)
                            : (k.kind == KeyActionKind::Space)      ? tr(Str::StreamKbSpace)
                            : (k.kind == KeyActionKind::DockToggle) ? tr(Str::StreamKbMove)
                            : (showShifted ? k.shifted : k.label);
            const int px = (std::strlen(lbl) > 2) ? 19 : 23;
            if (k.kind == KeyActionKind::DockToggle) {
                // Draw localized Move label + crisp vector up/down chevron (no missing-glyph arrows).
                const int arrowW = 12;
                const int maxLblW = std::max(24, rc.w - arrowW - 14);
                int movePx = 17;
                while (movePx > 13 && fonts_.semibold.measure(lbl, movePx) > maxLblW) --movePx;
                const int tw = std::min(fonts_.semibold.measure(lbl, movePx), maxLblW);
                const int totalW = tw + 6 + arrowW;
                const int tx = rc.x + std::max(4, (rc.w - totalW) / 2);
                const int ty = fonts_.semibold.centeredY(rc.y, rc.h, movePx);
                fonts_.semibold.drawTruncated(c, lbl, tx, ty, movePx, maxLblW, fg);
                const float ax = static_cast<float>(tx + tw + 10);
                const float ay = static_cast<float>(rc.y + rc.h / 2);
                if (dockTop_) {
                    // Point down (dock to bottom)
                    c.line(ax - 5.0f, ay - 2.5f, ax, ay + 3.0f, 2.0f, fg);
                    c.line(ax, ay + 3.0f, ax + 5.0f, ay - 2.5f, 2.0f, fg);
                } else {
                    // Point up (dock to top)
                    c.line(ax - 5.0f, ay + 2.5f, ax, ay - 3.0f, 2.0f, fg);
                    c.line(ax, ay - 3.0f, ax + 5.0f, ay + 2.5f, 2.0f, fg);
                }
            } else {
                const int tw = fonts_.semibold.measure(lbl, px);
                const int tx = rc.x + std::max(4, (rc.w - tw) / 2);
                const int ty = fonts_.semibold.centeredY(rc.y, rc.h, px);
                fonts_.semibold.drawTruncated(c, lbl, tx, ty, px, rc.w - 8, fg);
            }
        }
    }

    // Bottom controller shortcut legend respecting g_glyphStyle and circleConfirms_
    const std::string legend =
        std::string(confirmGlyph) + ": " + tr(Str::Select) + "   •   " +
        sqGlyph + ": Bksp   •   " +
        triGlyph + ": " + tr(Str::StreamKbSpace) + "   •   " +
        l1Glyph + ": Shift   •   " +
        r1Glyph + ": " + tr(Str::StreamKbMove) + "   •   " +
        optGlyph + ": Enter   •   " +
        backGlyph + ": " + tr(Str::StreamKbClose);
    const int maxLegendW = kW - 2 * kPadX;
    int legPx = 15;
    while (legPx > 12 && fonts_.regular.measure(legend, legPx) > maxLegendW) --legPx;
    const int lw = fonts_.regular.measure(legend, legPx);
    const int legY = kH - kFooterH - kPadBottom + 4;
    fonts_.regular.drawTruncated(c, legend, kPadX + std::max(0, (maxLegendW - lw) / 2),
                                 fonts_.regular.centeredY(legY, kFooterH - 4, legPx), legPx, maxLegendW, kMuted);
}

Canvas StreamKeyboard::render() const {
    Canvas c(0, 0);
    render(c);
    return c;
}

}  // namespace xc::ui
