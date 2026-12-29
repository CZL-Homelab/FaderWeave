// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include <vector>

namespace fw {

struct Chord {
    UINT modifiers = 0, key = 0;
    static Chord parse(std::wstring_view label) noexcept;
    bool matches(LPARAM packed) const noexcept;
};

// Owned by the window thread. No keyboard stream, polling or injected keys.
class Hotkeys {
public:
    using Register = BOOL (WINAPI *)(HWND, int, UINT, UINT);
    using Release = BOOL (WINAPI *)(HWND, int);
    explicit Hotkeys(Register install = RegisterHotKey, Release remove = UnregisterHotKey, bool momentary = false)
        : install(install), remove(remove), next(momentary ? 0x8000 : 1), limit(momentary ? 0xbfff : 0x7fff) {}
    Hotkeys(const Hotkeys&) = delete;
    Hotkeys& operator=(const Hotkeys&) = delete;
    ~Hotkeys() { clear(); }

    void replace(HWND window, const std::vector<std::wstring>& labels);
    void clear() noexcept;
    std::wstring_view lookup(WPARAM id, LPARAM packed) const noexcept;
    std::vector<std::wstring> active() const;
    unsigned count() const noexcept { return static_cast<unsigned>(bindings.size()); }
    bool owns(std::wstring_view key) const noexcept;
private:
    friend struct Simulation;
    struct Binding { std::wstring label; Chord chord; int id; };
    Register install;
    Release remove;
    HWND window{};
    std::vector<Binding> bindings;
    int next, limit;
};

} // namespace fw
