// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "util/json.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace xc::json {

namespace {
const Value kNull;
const std::string kEmpty;
const Value::Array kEmptyArray;
const Value::Object kEmptyObject;

Value::Object::const_iterator findObjectEntry(const Value::Object& obj, std::string_view key) {
    auto it = std::lower_bound(obj.begin(), obj.end(), key,
                               [](const auto& entry, std::string_view k) { return entry.first < k; });
    if (it != obj.end() && it->first == key) return it;
    return obj.end();
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

class Parser {
public:
    explicit Parser(std::string_view t) : t_(t) {}

    std::optional<Value> run(std::string* error) {
        auto v = value(0);
        ws();
        if (v && pos_ != t_.size()) {
            fail("trailing characters");
            v.reset();
        }
        if (!v && error) *error = err_ + " at offset " + std::to_string(pos_);
        return v;
    }

private:
    void ws() {
        while (pos_ < t_.size() && (t_[pos_] == ' ' || t_[pos_] == '\t' || t_[pos_] == '\n' || t_[pos_] == '\r'))
            ++pos_;
    }
    bool fail(const char* m) {
        if (err_.empty()) err_ = m;
        return false;
    }
    bool lit(std::string_view w) {
        if (t_.substr(pos_, w.size()) != w) return fail("bad literal");
        pos_ += w.size();
        return true;
    }

    std::optional<Value> value(int depth) {
        if (depth > 128) { fail("nesting too deep"); return std::nullopt; }
        ws();
        if (pos_ >= t_.size()) { fail("unexpected end"); return std::nullopt; }
        char c = t_[pos_];
        if (c == '{') return object(depth);
        if (c == '[') return array(depth);
        if (c == '"') {
            std::string s;
            if (!string(s)) return std::nullopt;
            return Value(std::move(s));
        }
        if (c == 't') { if (!lit("true")) return std::nullopt; return Value(true); }
        if (c == 'f') { if (!lit("false")) return std::nullopt; return Value(false); }
        if (c == 'n') { if (!lit("null")) return std::nullopt; return Value(); }
        return number();
    }

    std::optional<Value> number() {
        size_t start = pos_;
        if (pos_ < t_.size() && (t_[pos_] == '-' || t_[pos_] == '+')) ++pos_;
        while (pos_ < t_.size()) {
            char c = t_[pos_];
            if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '-' || c == '+') ++pos_;
            else break;
        }
        if (start == pos_) { fail("unexpected character"); return std::nullopt; }
        std::string num(t_.substr(start, pos_ - start));
        char* end = nullptr;
        double d = std::strtod(num.c_str(), &end);
        if (!end || *end) { fail("bad number"); return std::nullopt; }
        return Value(d);
    }

    bool hex4(uint32_t& out) {
        if (pos_ + 4 > t_.size()) return fail("short \\u escape");
        out = 0;
        for (int i = 0; i < 4; ++i) {
            char c = t_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= c - '0';
            else if (c >= 'a' && c <= 'f') out |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') out |= c - 'A' + 10;
            else return fail("bad \\u escape");
        }
        return true;
    }

    bool string(std::string& out) {
        ++pos_;  // opening quote
        while (pos_ < t_.size()) {
            size_t runStart = pos_;
            while (pos_ < t_.size() && t_[pos_] != '"' && t_[pos_] != '\\') ++pos_;
            if (pos_ > runStart) out.append(t_.data() + runStart, pos_ - runStart);
            if (pos_ >= t_.size()) break;
            char c = t_[pos_++];
            if (c == '"') return true;
            if (pos_ >= t_.size()) break;
            char e = t_[pos_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && t_.substr(pos_, 2) == "\\u") {
                        pos_ += 2;
                        uint32_t lo;
                        if (!hex4(lo)) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }

    std::optional<Value> array(int depth) {
        ++pos_;
        Value::Array a;
        ws();
        if (pos_ < t_.size() && t_[pos_] == ']') { ++pos_; return Value(std::move(a)); }
        a.reserve(4);
        for (;;) {
            auto v = value(depth + 1);
            if (!v) return std::nullopt;
            a.push_back(std::move(*v));
            ws();
            if (pos_ >= t_.size()) { fail("unterminated array"); return std::nullopt; }
            char c = t_[pos_++];
            if (c == ']') return Value(std::move(a));
            if (c != ',') { fail("expected , or ]"); return std::nullopt; }
        }
    }

    std::optional<Value> object(int depth) {
        ++pos_;
        Value::Object o;
        ws();
        if (pos_ < t_.size() && t_[pos_] == '}') { ++pos_; return Value(std::move(o)); }
        o.reserve(4);
        bool sorted = true;
        for (;;) {
            ws();
            if (pos_ >= t_.size() || t_[pos_] != '"') { fail("expected key"); return std::nullopt; }
            std::string key;
            if (!string(key)) return std::nullopt;
            ws();
            if (pos_ >= t_.size() || t_[pos_++] != ':') { fail("expected :"); return std::nullopt; }
            auto v = value(depth + 1);
            if (!v) return std::nullopt;
            if (sorted && !o.empty() && !(o.back().first < key)) sorted = false;
            o.emplace_back(std::move(key), std::move(*v));
            ws();
            if (pos_ >= t_.size()) { fail("unterminated object"); return std::nullopt; }
            char c = t_[pos_++];
            if (c == '}') {
                if (!sorted && o.size() > 1) {
                    std::stable_sort(o.begin(), o.end(),
                                     [](const auto& a, const auto& b) { return a.first < b.first; });
                    size_t write = 0;
                    for (size_t read = 0; read < o.size(); ++read) {
                        if (read + 1 < o.size() && o[read].first == o[read + 1].first) continue;
                        if (write != read) o[write] = std::move(o[read]);
                        ++write;
                    }
                    o.resize(write);
                }
                return Value(std::move(o));
            }
            if (c != ',') { fail("expected , or }"); return std::nullopt; }
        }
    }

    std::string_view t_;
    size_t pos_ = 0;
    std::string err_;
};
}  // namespace

const std::string& Value::asString() const { return isString() ? std::get<std::string>(data_) : kEmpty; }

size_t Value::size() const {
    if (isArray()) return std::get<std::shared_ptr<Array>>(data_)->size();
    if (isObject()) return std::get<std::shared_ptr<Object>>(data_)->size();
    return 0;
}

const Value& Value::operator[](size_t i) const {
    if (!isArray()) return kNull;
    const auto& arr = *std::get<std::shared_ptr<Array>>(data_);
    return i >= arr.size() ? kNull : arr[i];
}

void Value::push(Value v) {
    if (!isArray()) { *this = array(); }
    auto& arr = std::get<std::shared_ptr<Array>>(data_);
    // Copy-on-write: values share storage after copies.
    if (arr.use_count() > 1) arr = std::make_shared<Array>(*arr);
    arr->push_back(std::move(v));
}

const Value::Array& Value::items() const {
    return isArray() ? *std::get<std::shared_ptr<Array>>(data_) : kEmptyArray;
}

const Value& Value::operator[](std::string_view key) const {
    if (!isObject()) return kNull;
    const auto& obj = *std::get<std::shared_ptr<Object>>(data_);
    auto it = findObjectEntry(obj, key);
    return it == obj.end() ? kNull : it->second;
}

Value& Value::set(const std::string& key, Value v) {
    if (!isObject()) { *this = object(); }
    auto& obj = std::get<std::shared_ptr<Object>>(data_);
    if (obj.use_count() > 1) obj = std::make_shared<Object>(*obj);
    auto it = std::lower_bound(obj->begin(), obj->end(), std::string_view(key),
                               [](const auto& entry, std::string_view k) { return entry.first < k; });
    if (it != obj->end() && it->first == key) {
        it->second = std::move(v);
    } else {
        obj->emplace(it, key, std::move(v));
    }
    return *this;
}

bool Value::has(std::string_view key) const {
    if (!isObject()) return false;
    const auto& obj = *std::get<std::shared_ptr<Object>>(data_);
    return findObjectEntry(obj, key) != obj.end();
}

const Value::Object& Value::members() const {
    return isObject() ? *std::get<std::shared_ptr<Object>>(data_) : kEmptyObject;
}

void appendEscaped(std::string& out, std::string_view s) {
    size_t runStart = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        const char* esc = nullptr;
        switch (c) {
            case '"': esc = "\\\""; break;
            case '\\': esc = "\\\\"; break;
            case '\n': esc = "\\n"; break;
            case '\r': esc = "\\r"; break;
            case '\t': esc = "\\t"; break;
            case '\b': esc = "\\b"; break;
            case '\f': esc = "\\f"; break;
            default:
                if (c >= 0x20) continue;
                break;
        }
        if (i > runStart) out.append(s.data() + runStart, i - runStart);
        if (esc) {
            out += esc;
        } else {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        }
        runStart = i + 1;
    }
    if (runStart < s.size()) out.append(s.data() + runStart, s.size() - runStart);
}

std::string escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    appendEscaped(out, s);
    return out;
}

void Value::dumpTo(std::string& out) const {
    switch (type()) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += std::get<bool>(data_) ? "true" : "false"; break;
        case Type::Number: {
            double num = std::get<double>(data_);
            char buf[32];
            if (std::isfinite(num) && num == std::floor(num) && std::fabs(num) < 9.007199254740992e15)
                std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(num));
            else
                std::snprintf(buf, sizeof buf, "%.17g", num);
            out += buf;
            break;
        }
        case Type::String:
            out += '"';
            appendEscaped(out, std::get<std::string>(data_));
            out += '"';
            break;
        case Type::Array: {
            out += '[';
            bool first = true;
            for (const auto& v : *std::get<std::shared_ptr<Array>>(data_)) {
                if (!first) out += ',';
                first = false;
                v.dumpTo(out);
            }
            out += ']';
            break;
        }
        case Type::Object: {
            out += '{';
            bool first = true;
            for (const auto& [k, v] : *std::get<std::shared_ptr<Object>>(data_)) {
                if (!first) out += ',';
                first = false;
                out += '"';
                appendEscaped(out, k);
                out += "\":";
                v.dumpTo(out);
            }
            out += '}';
            break;
        }
    }
}

std::string Value::dump() const {
    std::string out;
    dumpTo(out);
    return out;
}

std::optional<Value> parse(std::string_view text, std::string* error) {
    return Parser(text).run(error);
}

}  // namespace xc::json
