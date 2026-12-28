// SPDX-License-Identifier: AGPL-3.0-only
#include "json.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace fw::json {
namespace {
[[noreturn]] void fail() { throw std::invalid_argument("JSON"); }

void append(std::wstring& out, std::uint32_t code) {
    if constexpr (sizeof(wchar_t) == 2) {
        if (code > 0xffff) {
            code -= 0x10000;
            out += static_cast<wchar_t>(0xd800 + (code >> 10));
            out += static_cast<wchar_t>(0xdc00 + (code & 0x3ff));
            return;
        }
    }
    out += static_cast<wchar_t>(code);
}

class Parser {
    static constexpr unsigned maxDepth = 32;
    std::wstring_view text;
    std::size_t at = 0;
    unsigned depth = 0;

    wchar_t peek() const { return at < text.size() ? text[at] : L'\0'; }
    wchar_t next() {
        if (at >= text.size()) fail();
        return text[at++];
    }
    void space() {
        while (at < text.size() && (text[at] == L' ' || text[at] == L'\t' || text[at] == L'\n' || text[at] == L'\r')) ++at;
    }
    bool take(wchar_t c) {
        space();
        if (peek() != c || at >= text.size()) return false;
        ++at;
        return true;
    }
    void word(std::wstring_view expected) {
        if (text.substr(at, expected.size()) != expected) fail();
        at += expected.size();
    }
    std::uint32_t hex() {
        std::uint32_t code = 0;
        for (int i = 0; i < 4; ++i) {
            const auto c = next();
            code <<= 4;
            if (c >= L'0' && c <= L'9') code += c - L'0';
            else if (c >= L'a' && c <= L'f') code += c - L'a' + 10;
            else if (c >= L'A' && c <= L'F') code += c - L'A' + 10;
            else fail();
        }
        return code;
    }
    std::wstring string() {
        std::wstring out;
        for (;;) {
            const auto c = next();
            if (c == L'"') return out;
            if (static_cast<std::uint32_t>(c) < 0x20) fail();
            if (c != L'\\') { out += c; continue; }
            switch (next()) {
            case L'"': out += L'"'; break;
            case L'\\': out += L'\\'; break;
            case L'/': out += L'/'; break;
            case L'b': out += L'\b'; break;
            case L'f': out += L'\f'; break;
            case L'n': out += L'\n'; break;
            case L'r': out += L'\r'; break;
            case L't': out += L'\t'; break;
            case L'u': {
                auto code = hex();
                if (code >= 0xdc00 && code <= 0xdfff) fail();
                if (code >= 0xd800 && code <= 0xdbff) {
                    word(L"\\u");
                    const auto low = hex();
                    if (low < 0xdc00 || low > 0xdfff) fail();
                    code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
                }
                append(out, code);
                break;
            }
            default: fail();
            }
        }
    }
    double number() {
        std::string raw;
        const auto digits = [&] {
            const auto first = raw.size();
            while (peek() >= L'0' && peek() <= L'9') raw += static_cast<char>(text[at++]);
            if (raw.size() == first) fail();
        };
        if (peek() == L'-') { raw += '-'; ++at; }
        if (peek() == L'0') { raw += '0'; ++at; }
        else digits();
        if (peek() == L'.') { raw += '.'; ++at; digits(); }
        if (peek() == L'e' || peek() == L'E') {
            raw += 'e';
            ++at;
            if (peek() == L'+' || peek() == L'-') raw += static_cast<char>(text[at++]);
            digits();
        }
        // Never use the process locale, which a desktop toolkit can set to one
        // with a decimal comma.
        std::istringstream stream(raw);
        stream.imbue(std::locale::classic());
        double result = 0;
        if (!(stream >> result) || !stream.eof() || !std::isfinite(result)) fail();
        return result;
    }
    Value value() {
        space();
        const auto c = next();
        if (c == L'"') return string();
        if (c == L'[' || c == L'{') {
            if (++depth > maxDepth) fail();
            auto result = c == L'[' ? array() : object();
            --depth;
            return result;
        }
        --at;
        if (c == L't') { word(L"true"); return true; }
        if (c == L'f') { word(L"false"); return false; }
        if (c == L'n') { word(L"null"); return {}; }
        return number();
    }
    Value array() {
        Value::Array items;
        if (take(L']')) return items;
        do items.push_back(value()); while (take(L','));
        if (!take(L']')) fail();
        return items;
    }
    Value object() {
        Value::Object items;
        if (take(L'}')) return items;
        do {
            if (!take(L'"')) fail();
            auto key = string();
            // An ambiguous request must not depend on which duplicate wins.
            if (std::any_of(items.begin(), items.end(), [&](const auto& item) { return item.first == key; })) fail();
            if (!take(L':')) fail();
            items.emplace_back(std::move(key), value());
        } while (take(L','));
        if (!take(L'}')) fail();
        return items;
    }
public:
    explicit Parser(std::wstring_view source) : text(source) {}
    Value document() {
        auto result = value();
        space();
        if (at != text.size()) fail();
        return result;
    }
};

void quote(std::wstring& out, std::wstring_view text) {
    constexpr wchar_t digits[] = L"0123456789abcdef";
    out += L'"';
    for (const auto c : text) {
        if (c == L'"' || c == L'\\') { out += L'\\'; out += c; }
        else if (static_cast<std::uint32_t>(c) < 0x20) {
            out += L"\\u00";
            out += digits[(c >> 4) & 15];
            out += digits[c & 15];
        } else out += c;
    }
    out += L'"';
}

template<class T, class V>
const T& require(const V& data) {
    const auto* value = std::get_if<T>(&data);
    if (!value) fail();
    return *value;
}
} // namespace

Value Value::parse(std::wstring_view text) { return Parser(text).document(); }

bool Value::boolean() const { return require<bool>(data); }
double Value::number() const { return require<double>(data); }
const std::wstring& Value::string() const { return require<std::wstring>(data); }
const Value::Array& Value::array() const { return require<Array>(data); }
const Value::Object& Value::object() const { return require<Object>(data); }

const Value* Value::find(std::wstring_view key) const {
    for (const auto& [name, value] : object()) if (name == key) return &value;
    return nullptr;
}
const Value& Value::operator[](std::wstring_view key) const {
    const auto* value = find(key);
    if (!value) fail();
    return *value;
}
const Value& Value::at(std::size_t index) const {
    const auto& items = array();
    if (index >= items.size()) fail();
    return items[index];
}
std::size_t Value::size() const {
    if (const auto* items = std::get_if<Array>(&data)) return items->size();
    return object().size();
}

Value& Value::set(std::wstring key, Value value) {
    if (std::holds_alternative<std::nullptr_t>(data)) data = Object{};
    auto* items = std::get_if<Object>(&data);
    if (!items) fail();
    items->emplace_back(std::move(key), std::move(value));
    return *this;
}
void Value::push(Value value) {
    if (std::holds_alternative<std::nullptr_t>(data)) data = Array{};
    auto* items = std::get_if<Array>(&data);
    if (!items) fail();
    items->push_back(std::move(value));
}

void Value::write(std::wstring& out) const {
    if (std::holds_alternative<std::nullptr_t>(data)) out += L"null";
    else if (const auto* flag = std::get_if<bool>(&data)) out += *flag ? L"true" : L"false";
    else if (const auto* n = std::get_if<double>(&data)) {
        if (!std::isfinite(*n)) fail();
        std::wostringstream stream;
        stream.imbue(std::locale::classic());
        stream.precision(15); // Exact for integers in use and for tenths of a decibel.
        stream << *n;
        out += stream.str();
    } else if (const auto* s = std::get_if<std::wstring>(&data)) quote(out, *s);
    else if (const auto* items = std::get_if<Array>(&data)) {
        out += L'[';
        for (std::size_t i = 0; i < items->size(); ++i) {
            if (i) out += L',';
            (*items)[i].write(out);
        }
        out += L']';
    } else {
        out += L'{';
        bool first = true;
        for (const auto& [key, value] : std::get<Object>(data)) {
            if (!first) out += L',';
            first = false;
            quote(out, key);
            out += L':';
            value.write(out);
        }
        out += L'}';
    }
}
std::wstring Value::text() const {
    std::wstring out;
    write(out);
    return out;
}
} // namespace fw::json
