#pragma once
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace indicator::json {
struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string str;
    std::vector<Value> arr;
    std::map<std::string, Value> obj;

    const Value* Find(const char* key) const {
        if (type != Type::Object) return nullptr;
        const auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
    double Number(const char* key, double fallback = 0.0) const {
        const auto* v = Find(key);
        return (v && v->type == Type::Number && std::isfinite(v->number)) ? v->number : fallback;
    }
    std::string String(const char* key, const char* fallback = "") const {
        const auto* v = Find(key);
        return (v && v->type == Type::String) ? v->str : std::string(fallback);
    }
};

class Parser {
public:
    explicit Parser(const std::string& input) : s_(input) {}
    bool Parse(Value& out) {
        SkipWs();
        if (!ParseValue(out, 0)) return false;
        SkipWs();
        return pos_ == s_.size();
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void SkipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n'))
            ++pos_;
    }

    bool ParseValue(Value& out, int depth) {
        if (depth > 32) return false;
        SkipWs();
        if (pos_ >= s_.size()) return false;
        const char ch = s_[pos_];
        if (ch == '{') return ParseObject(out, depth + 1);
        if (ch == '[') return ParseArray(out, depth + 1);
        if (ch == '"') { out = Value{}; out.type = Value::Type::String; return ParseString(out.str); }
        if (ch == 't' && s_.compare(pos_, 4, "true") == 0) { pos_ += 4; out = Value{}; out.type = Value::Type::Bool; out.boolean = true; return true; }
        if (ch == 'f' && s_.compare(pos_, 5, "false") == 0) { pos_ += 5; out = Value{}; out.type = Value::Type::Bool; out.boolean = false; return true; }
        if (ch == 'n' && s_.compare(pos_, 4, "null") == 0) { pos_ += 4; out = Value{}; out.type = Value::Type::Null; return true; }
        if (ch == '-' || (ch >= '0' && ch <= '9')) return ParseNumber(out);
        return false;
    }

    bool ParseString(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char ch = s_[pos_++];
            if (ch == '"') return true;
            if (static_cast<unsigned char>(ch) < 0x20) return false;
            if (ch != '\\') { out.push_back(ch); continue; }
            if (pos_ >= s_.size()) return false;
            const char esc = s_[pos_++];
            switch (esc) {
            case '"': case '\\': case '/': out.push_back(esc); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                if (pos_ + 4 > s_.size()) return false;
                unsigned cp = 0;
                for (int i = 0; i < 4; ++i) {
                    const char h = s_[pos_++];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                    else return false;
                }
                if (cp < 0x80) {
                    out.push_back(static_cast<char>(cp));
                } else if (cp < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool ParseNumber(Value& out) {
        const char* start = s_.c_str() + pos_;
        char* end = nullptr;
        const double val = std::strtod(start, &end);
        if (!end || end == start || !std::isfinite(val)) return false;
        pos_ = static_cast<size_t>(end - s_.c_str());
        out = Value{};
        out.type = Value::Type::Number;
        out.number = val;
        return true;
    }

    bool ParseArray(Value& out, int depth) {
        ++pos_; // '['
        out = Value{};
        out.type = Value::Type::Array;
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
        for (;;) {
            Value elem;
            if (!ParseValue(elem, depth)) return false;
            out.arr.push_back(std::move(elem));
            SkipWs();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == ']') { ++pos_; return true; }
            if (s_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool ParseObject(Value& out, int depth) {
        ++pos_; // '{'
        out = Value{};
        out.type = Value::Type::Object;
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
        for (;;) {
            SkipWs();
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            Value val;
            if (!ParseValue(val, depth)) return false;
            out.obj.emplace(std::move(key), std::move(val));
            SkipWs();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == '}') { ++pos_; return true; }
            if (s_[pos_] != ',') return false;
            ++pos_;
        }
    }
};

inline void AppendEscaped(std::string& out, const std::string& raw) {
    out.push_back('"');
    for (unsigned char c : raw) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\b') out += "\\b";
        else if (c == '\f') out += "\\f";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            char buf[8]{};
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    out.push_back('"');
}

inline std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

inline std::wstring FromUtf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
}
