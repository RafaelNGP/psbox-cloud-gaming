// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "ui/font.h"

#include <cstdio>

#include "platform/platform.h"
#include "util/log.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

#include <cstddef>

// The three fonts as built into the binary (CMakeLists.txt, cmake/embed_file.cmake).
extern const unsigned char xc_builtin_font_Regular[];
extern const std::size_t xc_builtin_font_Regular_size;
extern const unsigned char xc_builtin_font_SemiBold[];
extern const std::size_t xc_builtin_font_SemiBold_size;
extern const unsigned char xc_builtin_font_Bold[];
extern const std::size_t xc_builtin_font_Bold_size;

#include <atomic>
#include <cmath>

namespace xc::ui {

struct Font::Impl {
    stbtt_fontinfo info{};
    int ascent = 0, descent = 0, lineGap = 0;
    int capY1 = 0;
    bool hasCapBox = false;
};

Font::Font() : impl_(std::make_unique<Impl>()) {}
Font::~Font() = default;

bool Font::load(const std::string& path) {
    loaded_ = false;
    std::string bytes;
    if (!platform::readFile(path, bytes)) {
        XC_LOGW("font %s: cannot read", path.c_str());
        return false;
    }
    return loadMemory(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), path.c_str());
}

bool Font::loadMemory(const unsigned char* bytes, size_t size, const char* what) {
    loaded_ = false;
    // A file cut short would send the parser past its end: the table directory must fit.
    if (!bytes || size < 12) {
        XC_LOGW("font %s: too short (%zu bytes)", what, size);
        return false;
    }
    // Every table must lie inside the bytes: the parser trusts the offsets it reads, and a file
    // cut short by a transfer has tables that point past its end. Support both single SFNT fonts
    // (.ttf/.otf) and TrueType Collections (.ttc, "ttcf") at font index 0.
    auto be16 = [&](size_t at) { return static_cast<uint32_t>(bytes[at] << 8 | bytes[at + 1]); };
    auto be32 = [&](size_t at) { return static_cast<uint64_t>(be16(at)) << 16 | be16(at + 2); };
    uint64_t dirOffset = 0;
    if (bytes[0] == 't' && bytes[1] == 't' && bytes[2] == 'c' && bytes[3] == 'f') {
        if (size < 16 || be32(8) == 0) {
            XC_LOGW("font %s: incomplete collection (%zu bytes)", what, size);
            return false;
        }
        dirOffset = be32(12);
        if (dirOffset > size || size - dirOffset < 12) {
            XC_LOGW("font %s: incomplete collection offset (%zu bytes)", what, size);
            return false;
        }
    }
    const size_t dir = static_cast<size_t>(dirOffset);
    const size_t tables = be16(dir + 4);
    bool whole = tables > 0 && dir + 12 + 16 * tables <= size;
    for (size_t t = 0; whole && t < tables; ++t) {
        uint64_t at = be32(dir + 12 + 16 * t + 8), len = be32(dir + 12 + 16 * t + 12);
        whole = at <= size && len <= size - at;
    }
    if (!whole) {
        XC_LOGW("font %s: incomplete (%zu bytes)", what, size);
        return false;
    }
    data_.assign(bytes, bytes + size);
    int offset = stbtt_GetFontOffsetForIndex(data_.data(), 0);
    if (offset < 0 || !stbtt_InitFont(&impl_->info, data_.data(), offset)) {
        XC_LOGW("font %s: not a TrueType font", what);
        return false;
    }
    stbtt_GetFontVMetrics(&impl_->info, &impl_->ascent, &impl_->descent, &impl_->lineGap);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    impl_->hasCapBox = stbtt_GetCodepointBox(&impl_->info, 'H', &x0, &y0, &x1, &y1) != 0;
    impl_->capY1 = y1;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cache_.clear();
        pages_.clear();
    }
    loaded_ = true;
    return true;
}

bool Font::usable() const {
    if (loaded_) return true;
    static std::atomic<bool> told{false};
    if (!told.load(std::memory_order_relaxed) && !told.exchange(true)) XC_LOGE("a font is missing: its text isn't drawn");
    return false;
}

int Font::scaledPx(int px) const {
    if (uiScale_ == 1.0f) return px;
    int s = static_cast<int>(std::lround(static_cast<float>(px) * uiScale_));
    return s > 1 ? s : 1;
}

int Font::centeredY(int boxY, int boxH, int px) const {
    if (!usable()) return boxY;
    const int effPx = scaledPx(px);
    float s = scale(effPx);
    float capH = impl_->hasCapBox ? impl_->capY1 * s : 0.7f * effPx;
    float ascent = impl_->ascent * s;  // line top to baseline
    // Cap top = y + ascent - capH; centre it: (boxH - capH) / 2 below boxY.
    return static_cast<int>(std::lround(boxY + (boxH - capH) / 2.0f - (ascent - capH)));
}

float Font::scale(int px) const { return stbtt_ScaleForPixelHeight(&impl_->info, static_cast<float>(px)); }

int Font::lineHeight(int px) const {
    const int effPx = scaledPx(px);
    if (!usable()) return effPx;
    return static_cast<int>(std::ceil((impl_->ascent - impl_->descent) * scale(effPx)));
}

uint32_t nextCodepoint(std::string_view s, size_t& i) {
    auto c = static_cast<unsigned char>(s[i++]);
    if (c < 0x80) return c;
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
    if (extra < 0) return 0xFFFD;
    uint32_t cp = c & (0x3F >> extra);
    for (int k = 0; k < extra; ++k) {
        if (i >= s.size() || (static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
    }
    return cp;
}

Font::Latin1Page* Font::glyphPageLocked(int px) const {
    for (const auto& entry : pages_) {
        if (entry.first == px) return entry.second.get();
    }
    auto page = std::make_unique<Latin1Page>();
    page->fill(nullptr);
    Latin1Page* raw = page.get();
    pages_.emplace_back(px, std::move(page));
    return raw;
}

void Font::setFallback(const Font* fallback) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (fallback_ == fallback) return;
    fallback_ = fallback;
    cache_.clear();
    pages_.clear();
}

bool Font::rasterizeCodepoint(uint32_t cp, int px, Glyph& out, int depth) const {
    if (!loaded_ || cp == ' ' || depth > 4) return false;
    if (stbtt_FindGlyphIndex(&impl_->info, static_cast<int>(cp)) == 0) {
        if (fallback_ && fallback_ != this) {
            return fallback_->rasterizeCodepoint(cp, px, out, depth + 1);
        }
        return false;
    }
    float s = scale(px);
    int advance = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(&impl_->info, static_cast<int>(cp), &advance, &lsb);
    out.advance = static_cast<int>(std::lround(advance * s));
    unsigned char* bmp =
        stbtt_GetCodepointBitmap(&impl_->info, 0, s, static_cast<int>(cp), &out.w, &out.h, &out.xoff, &out.yoff);
    if (bmp) {
        out.bitmap.assign(bmp, bmp + static_cast<size_t>(out.w) * out.h);
        stbtt_FreeBitmap(bmp, nullptr);
    }
    return true;
}

const Font::Glyph& Font::glyphLocked(uint32_t cp, int px, Latin1Page* page) const {
    if (cp < 256u && page) {
        if (const Glyph* cached = (*page)[cp]) return *cached;
    }
    uint64_t key = (static_cast<uint64_t>(cp) << 32) | static_cast<uint32_t>(px);
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        if (cp < 256u && page) (*page)[cp] = &it->second;
        return it->second;
    }
    Glyph g;
    // Characters the font lacks try the fallback font (e.g. Korean Hangul) before skipping.
    if (cp != ' ' && stbtt_FindGlyphIndex(&impl_->info, static_cast<int>(cp)) == 0) {
        if (fallback_) fallback_->rasterizeCodepoint(cp, px, g);
        const Glyph& ref = cache_.emplace(key, std::move(g)).first->second;
        if (cp < 256u && page) (*page)[cp] = &ref;
        return ref;
    }
    float s = scale(px);
    int advance, lsb;
    stbtt_GetCodepointHMetrics(&impl_->info, static_cast<int>(cp), &advance, &lsb);
    g.advance = static_cast<int>(std::lround(advance * s));
    unsigned char* bmp =
        stbtt_GetCodepointBitmap(&impl_->info, 0, s, static_cast<int>(cp), &g.w, &g.h, &g.xoff, &g.yoff);
    if (bmp) {
        g.bitmap.assign(bmp, bmp + static_cast<size_t>(g.w) * g.h);
        stbtt_FreeBitmap(bmp, nullptr);
    }
    const Glyph& ref = cache_.emplace(key, std::move(g)).first->second;
    if (cp < 256u && page) (*page)[cp] = &ref;
    return ref;
}

const Font::Glyph& Font::glyph(uint32_t cp, int px) const {
    static const Glyph kNone;
    if (!usable()) return kNone;
    std::lock_guard<std::mutex> lock(mutex_);
    return glyphLocked(cp, px, glyphPageLocked(px));
}

int Font::measure(std::string_view text, int px) const {
    if (text.empty() || !usable()) return 0;
    const int effPx = scaledPx(px);
    std::lock_guard<std::mutex> lock(mutex_);
    Latin1Page* page = glyphPageLocked(effPx);
    int w = 0;
    for (size_t i = 0; i < text.size();) w += glyphLocked(nextCodepoint(text, i), effPx, page).advance;
    return w;
}

int Font::draw(Canvas& c, std::string_view text, int x, int y, int px, Color color) const {
    if (text.empty() || !usable()) return x;
    const int effPx = scaledPx(px);
    int baseline = y + static_cast<int>(std::lround(impl_->ascent * scale(effPx)));
    std::lock_guard<std::mutex> lock(mutex_);
    Latin1Page* page = glyphPageLocked(effPx);
    for (size_t i = 0; i < text.size();) {
        const Glyph& g = glyphLocked(nextCodepoint(text, i), effPx, page);
        if (!g.bitmap.empty()) c.drawMask(g.bitmap.data(), g.w, g.h, g.w, x + g.xoff, baseline + g.yoff, color);
        x += g.advance;
    }
    return x;
}

int Font::drawTruncated(Canvas& c, std::string_view text, int x, int y, int px, int maxWidth, Color color) const {
    if (text.empty() || maxWidth <= 0 || !usable()) return x;
    const int effPx = scaledPx(px);
    const int baseline = y + static_cast<int>(std::lround(impl_->ascent * scale(effPx)));
    std::lock_guard<std::mutex> lock(mutex_);
    Latin1Page* page = glyphPageLocked(effPx);
    const int dotsW = glyphLocked('.', effPx, page).advance * 3;
    const int budget = maxWidth - dotsW;
    int totalW = 0;
    size_t cutIdx = 0;
    bool cutSet = false;
    for (size_t i = 0; i < text.size();) {
        const size_t start = i;
        const int adv = glyphLocked(nextCodepoint(text, i), effPx, page).advance;
        if (!cutSet && totalW + adv > budget) {
            cutIdx = start;
            cutSet = true;
        }
        totalW += adv;
    }
    auto drawSpan = [&](std::string_view span) {
        for (size_t i = 0; i < span.size();) {
            const Glyph& g = glyphLocked(nextCodepoint(span, i), effPx, page);
            if (!g.bitmap.empty()) c.drawMask(g.bitmap.data(), g.w, g.h, g.w, x + g.xoff, baseline + g.yoff, color);
            x += g.advance;
        }
    };
    if (totalW <= maxWidth) {
        drawSpan(text);
        return x;
    }
    if (cutIdx > 0) drawSpan(text.substr(0, cutIdx));
    drawSpan("...");
    return x;
}

std::string Font::fit(std::string_view text, int px, int maxWidth) const {
    if (!usable()) return std::string(text);
    const int effPx = scaledPx(px);
    const char* dots = "...";
    std::lock_guard<std::mutex> lock(mutex_);
    Latin1Page* page = glyphPageLocked(effPx);
    int dotsW = glyphLocked('.', effPx, page).advance * 3;
    int budget = maxWidth - dotsW;
    int totalW = 0;
    size_t cutIdx = 0;
    bool cutSet = false;
    for (size_t i = 0; i < text.size();) {
        size_t start = i;
        int adv = glyphLocked(nextCodepoint(text, i), effPx, page).advance;
        if (!cutSet && totalW + adv > budget) {
            cutIdx = start;
            cutSet = true;
        }
        totalW += adv;
        if (totalW > maxWidth && cutSet) {
            std::string out(text.substr(0, cutIdx));
            while (!out.empty() && out.back() == ' ') out.pop_back();
            return out + dots;
        }
    }
    if (totalW <= maxWidth) return std::string(text);
    std::string out(text.substr(0, cutSet ? cutIdx : 0));
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out + dots;
}

std::vector<std::string> Font::wrap(std::string_view input, int px, int maxWidth, int maxLines) const {
    // Store descriptions use \r\n and the odd tab.
    std::string cleaned;
    cleaned.reserve(input.size());
    for (char ch : input) {
        if (ch == '\r') continue;
        cleaned += ch == '\t' ? ' ' : ch;
    }
    std::string_view text = cleaned;
    std::vector<std::string> lines;
    std::vector<int> lineWidths;
    if (maxLines <= 0) return lines;
    lines.reserve(static_cast<size_t>(std::min(maxLines, 16)));
    lineWidths.reserve(static_cast<size_t>(std::min(maxLines, 16)));

    const bool canMeasure = usable();
    const int effPx = scaledPx(px);
    int spaceW = 0;
    auto measureSpan = [&](std::string_view s) -> int {
        if (!canMeasure || s.empty()) return 0;
        std::lock_guard<std::mutex> lock(mutex_);
        Latin1Page* page = glyphPageLocked(effPx);
        int w = 0;
        for (size_t k = 0; k < s.size();) w += glyphLocked(nextCodepoint(s, k), effPx, page).advance;
        return w;
    };
    if (canMeasure) {
        std::lock_guard<std::mutex> lock(mutex_);
        Latin1Page* page = glyphPageLocked(effPx);
        spaceW = glyphLocked(' ', effPx, page).advance;
    }

    std::string current;
    int currentW = 0;
    size_t i = 0;
    auto flush = [&] {
        while (!current.empty() && current.back() == ' ') {
            current.pop_back();
            currentW -= spaceW;
        }
        lines.push_back(std::move(current));
        lineWidths.push_back(currentW);
        current.clear();
        currentW = 0;
    };
    while (i < text.size()) {
        if (text[i] == '\n') {
            ++i;
            if (!current.empty()) flush();
            if (static_cast<int>(lines.size()) >= maxLines) break;
            continue;
        }
        size_t end = text.find_first_of(" \n", i);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view word = text.substr(i, end - i);
        const int wordW = measureSpan(word);
        if (!current.empty() && currentW + spaceW + wordW > maxWidth) {
            flush();
            if (static_cast<int>(lines.size()) >= maxLines) break;
            current.assign(word.data(), word.size());
            currentW = wordW;
        } else {
            if (!current.empty()) {
                current.push_back(' ');
                currentW += spaceW;
            }
            current.append(word.data(), word.size());
            currentW += wordW;
        }
        i = end < text.size() && text[end] == ' ' ? end + 1 : end;
    }
    if (!current.empty() && static_cast<int>(lines.size()) < maxLines) flush();
    bool truncated = i < text.size();
    if (truncated && !lines.empty()) {
        lines.back() = fit(lines.back() + " ...", px, maxWidth);
        lineWidths.back() = maxWidth;
    }
    for (size_t idx = 0; idx < lines.size(); ++idx) {
        if (lineWidths[idx] > maxWidth) {
            lines[idx] = fit(lines[idx], px, maxWidth);
        }
    }
    return lines;
}

bool Fonts::load(const std::string& dir) {
    // The file when it is there and whole; otherwise the copy inside the binary, so that a folder
    // out of reach or a transfer that left the fonts out never leaves the screens without text.
    struct Face {
        Font& font;
        const char* file;
        const unsigned char* builtin;
        std::size_t builtinSize;
    } faces[] = {{regular, "Inter-Regular.ttf", xc_builtin_font_Regular, xc_builtin_font_Regular_size},
                 {semibold, "Inter-SemiBold.ttf", xc_builtin_font_SemiBold, xc_builtin_font_SemiBold_size},
                 {bold, "Inter-Bold.ttf", xc_builtin_font_Bold, xc_builtin_font_Bold_size}};
    bool all = true;
    usedBuiltin = false;
    for (auto& f : faces) {
        if (f.font.load(dir + "/" + f.file)) continue;
        // The embedding adds a closing zero byte: not part of the font.
        bool ok = f.font.loadMemory(f.builtin, f.builtinSize ? f.builtinSize - 1 : 0, "built-in");
        XC_LOGW("fonts: %s not usable in %s; the copy inside the app %s", f.file, dir.c_str(), ok ? "is used" : "failed too");
        usedBuiltin = true;
        all = all && ok;
    }
    const std::string cjkCandidates[] = {
        dir + "/NanumGothic-Regular.ttf",
        "assets/fonts/NanumGothic-Regular.ttf",
        "../assets/fonts/NanumGothic-Regular.ttf",
        "../../assets/fonts/NanumGothic-Regular.ttf",
        "/usr/share/fonts/truetype/nanum/NanumGothic.ttf",
        "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
        "/system/fonts/NotoSansKR-Regular.otf",
        "/system/fonts/NotoSansCJK-Regular.ttc",
    };
    bool cjkOk = false;
    for (const auto& p : cjkCandidates) {
        if (cjkFallback.load(p)) {
            cjkOk = true;
            break;
        }
    }
    if (cjkOk) {
        regular.setFallback(&cjkFallback);
        semibold.setFallback(&cjkFallback);
        bold.setFallback(&cjkFallback);
    } else {
        XC_LOGW("fonts: Korean/CJK fallback font (NanumGothic-Regular.ttf) not found in %s; Hangul glyphs will be unavailable",
                dir.c_str());
        regular.setFallback(nullptr);
        semibold.setFallback(nullptr);
        bold.setFallback(nullptr);
    }
    return all;
}

bool Fonts::loadIcons(const std::vector<std::string>& paths) {
    for (const auto& p : paths) {
        FILE* f = std::fopen(p.c_str(), "rb");  // a path the system doesn't have here: tried quietly
        if (!f) continue;
        std::fclose(f);
        if (icons.load(p)) return hasIcons = true;
    }
    return false;
}

void Fonts::setScale(float s) const {
    uiScale_ = (s > 0.1f) ? s : 1.0f;
    regular.setScale(uiScale_);
    semibold.setScale(uiScale_);
    bold.setScale(uiScale_);
}

int Fonts::scaleMetric(int v) const {
    if (uiScale_ == 1.0f) return v;
    return static_cast<int>(std::lround(static_cast<float>(v) * uiScale_));
}

}  // namespace xc::ui
