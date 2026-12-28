// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace fw::json {

// Strict and bounded JSON for messages between the renderer and its host.
// Every typed accessor throws std::invalid_argument on a missing key, a wrong
// type or an index out of range. There are no conversions between types.
class Value {
public:
    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::wstring, Value>>;

    Value() = default;
    Value(bool value) : data(value) {}
    Value(double value) : data(value) {}
    Value(unsigned value) : data(static_cast<double>(value)) {}
    Value(int value) : data(static_cast<double>(value)) {}
    Value(std::wstring value) : data(std::move(value)) {}
    Value(std::wstring_view value) : data(std::wstring(value)) {}
    Value(const wchar_t* value) : data(std::wstring(value)) {}
    Value(Array value) : data(std::move(value)) {}
    Value(Object value) : data(std::move(value)) {}

    static Value parse(std::wstring_view text);
    std::wstring text() const;

    bool boolean() const;
    double number() const;
    const std::wstring& string() const;
    const Array& array() const;
    const Object& object() const;

    const Value* find(std::wstring_view key) const; // Null if this object lacks the key.
    const Value& operator[](std::wstring_view key) const;
    const Value& at(std::size_t index) const;
    std::size_t size() const; // Entries of an array or object.

    // Set a key on an object under construction. Keys are not checked for duplicates.
    Value& set(std::wstring key, Value value);
    void push(Value value);

private:
    std::variant<std::nullptr_t, bool, double, std::wstring, Array, Object> data{nullptr};
    void write(std::wstring& out) const;
};
} // namespace fw::json
