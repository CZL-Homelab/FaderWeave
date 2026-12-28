// SPDX-License-Identifier: AGPL-3.0-only
#include "json.hpp"
#include <clocale>
#include <iostream>
#include <locale>
#include <stdexcept>

namespace {
using fw::json::Value;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
template<class Action> bool throws(Action action) {
    try { action(); } catch (const std::invalid_argument&) { return true; }
    return false;
}
struct Comma final : std::numpunct<wchar_t> {
    wchar_t do_decimal_point() const override { return L','; }
    wchar_t do_thousands_sep() const override { return L'.'; }
    std::string do_grouping() const override { return "\3"; }
};
struct NarrowComma final : std::numpunct<char> {
    char do_decimal_point() const override { return ','; }
};

void values() {
    const auto v = Value::parse(LR"( {"a":[1,-0.5,2e3,0],"b":{"c":true,"d":null},"e":"x\"\\\/\n\u00e9\ud83c\udfa7"} )");
    check(v.size() == 3 && v[L"a"].size() == 4 && v[L"a"].at(1).number() == -0.5 && v[L"a"].at(2).number() == 2000, "Numbers");
    check(v[L"b"][L"c"].boolean() && v[L"b"].find(L"d") && !v[L"b"].find(L"x"), "Objects");
    check(v[L"e"].string() == L"x\"\\/\n\u00e9\U0001F3A7", "Escapes");
    check(Value::parse(v.text()).text() == v.text(), "Round trip");
    // No conversion, default or out-of-range access.
    check(throws([&] { v[L"a"].at(0).boolean(); }) && throws([&] { v[L"b"][L"c"].number(); }) &&
        throws([&] { v[L"b"][L"d"].size(); }) && throws([&] { v[L"missing"]; }) &&
        throws([&] { v[L"a"].at(4); }) && throws([&] { v[L"a"].find(L"a"); }), "Loose access");
}

void malformed() {
    for (const auto text : {L"", L" ", L"{", L"[1,]", L"[1 2]", L"{\"a\":1,}", L"{a:1}", L"{\"a\" 1}", L"[1]x", L"01", L"-", L"1.",
        L".5", L"+1", L"1e", L"1e999", L"NaN", L"Infinity", L"tru", L"True", L"'a'", L"\"a", L"\"\\x\"", L"\"\\u12g4\"",
        L"\"\\ud800\"", L"\"\\udc00\"", L"\"\\ud800\\u0041\"", L"\"\n\"", L"{\"a\":1,\"a\":2}", L"[1]//"})
        check(throws([&] { Value::parse(text); }), "Malformed input accepted");
    check(throws([] { Value::parse(std::wstring_view(L"1\0", 2)); }), "Embedded null accepted");
    check(!throws([] { Value::parse(std::wstring(32, L'[') + std::wstring(32, L']')); }) &&
        throws([] { Value::parse(std::wstring(33, L'[') + std::wstring(33, L']')); }), "Nesting limit");
}

void locale() {
    const auto previous = std::locale();
    std::locale::global(std::locale(std::locale(previous, new Comma), new NarrowComma));
    std::setlocale(LC_ALL, "de_DE.UTF-8"); // Ignored where this locale is not installed.
    const auto v = Value::parse(L"[-12.5,1766930000123]");
    const auto text = v.text();
    std::locale::global(previous);
    std::setlocale(LC_ALL, "C");
    check(v.at(0).number() == -12.5 && text == L"[-12.5,1766930000123]", "System locale changed a number");
}

void output() {
    Value v;
    v.set(L"n", 48000u).set(L"db", -14.9).set(L"max", 4294967295u).set(L"s", L"\x01\"").set(L"on", false);
    v.set(L"list", Value::Array{1, Value{}, L"z"});
    check(v.text() == L"{\"n\":48000,\"db\":-14.9,\"max\":4294967295,\"s\":\"\\u0001\\\"\",\"on\":false,\"list\":[1,null,\"z\"]}", "Output");
}
} // namespace

int main() try {
    values();
    malformed();
    locale();
    output();
    std::cout << "Strict JSON types, syntax, limits and locale independence passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
