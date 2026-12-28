// SPDX-License-Identifier: AGPL-3.0-only
#include "hotkeys.hpp"
#include <algorithm>
#include <stdexcept>

namespace fw {
Chord Chord::parse(std::wstring_view label) noexcept {
    constexpr std::wstring_view prefix = L"Ctrl+Shift+";
    if (label.size() == prefix.size()+1 && label.starts_with(prefix)) {
        const UINT c = label.back();
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'R') || (c >= 'T' && c <= 'X'))
            return {MOD_CONTROL | MOD_SHIFT, c};
    }
    if (label == L"Ctrl+F10" || label == L"Ctrl+F11")
        return {MOD_CONTROL, static_cast<UINT>(label.back() == L'0' ? VK_F10 : VK_F11)};
    if (label.starts_with(L"Ctrl+F") && label.size() == 7) {
        const UINT c = label.back();
        if (c == '2' || c == '3' || (c >= '6' && c <= '9'))
            return {MOD_CONTROL, VK_F1 + (c-'1')};
    }
    return {};
}

bool Chord::matches(LPARAM packed) const noexcept {
    return key && key == HIWORD(packed) && modifiers == (LOWORD(packed) & ~static_cast<UINT>(MOD_NOREPEAT));
}

void Hotkeys::clear() noexcept {
    for (const auto& b : bindings) remove(window,b.id);
    bindings.clear();
}

void Hotkeys::replace(HWND target, const std::vector<std::wstring>& labels) {
    if (labels.size() > 12) throw std::invalid_argument("Shortcut count");
    std::vector<Binding> fresh;
    fresh.reserve(labels.size());
    for (const auto& label : labels) {
        const auto chord = Chord::parse(label);
        if (!chord.key || std::any_of(fresh.begin(),fresh.end(),[&](const Binding& b){return b.label == label;}))
            throw std::invalid_argument("Invalid shortcut");
        // A late WM_HOTKEY can never address a later registration in this window.
        if (next <= 0xbfff) fresh.push_back({label,chord,next++});
    }
    clear();
    window = target;
    bindings.reserve(fresh.size());
    for (auto& b : fresh) {
        if (install(window,b.id,b.chord.modifiers | MOD_NOREPEAT,b.chord.key))
            bindings.push_back(std::move(b));
    }
}

std::wstring_view Hotkeys::lookup(WPARAM id, LPARAM packed) const noexcept {
    for (const auto& b : bindings)
        if (id == static_cast<WPARAM>(b.id) && b.chord.matches(packed)) return b.label;
    return {};
}
std::vector<std::wstring> Hotkeys::active() const {
    std::vector<std::wstring> result;
    for (const auto& b : bindings) result.push_back(b.label);
    return result;
}
bool Hotkeys::owns(std::wstring_view key) const noexcept {
    return std::any_of(bindings.begin(),bindings.end(),[&](const Binding& b){return b.label == key;});
}
} // namespace fw
