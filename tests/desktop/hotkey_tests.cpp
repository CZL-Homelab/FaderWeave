// SPDX-License-Identifier: AGPL-3.0-only
#include "hotkeys.hpp"
#include <iostream>
#include <set>

namespace {
std::set<int> installed;
UINT lastMods = 0;
BOOL WINAPI fakeInstall(HWND, int id, UINT mods, UINT key) {
    lastMods = mods;
    if (key == VK_F6) return FALSE;
    return installed.insert(id).second;
}
BOOL WINAPI fakeRelease(HWND, int id) { return installed.erase(id) == 1; }
}

int wmain(int argc, wchar_t** argv) {
    // Explicit local diagnostic only, never part of CTest. A thread hotkey is
    // released immediately. No keyboard input is generated or dispatched.
    if (argc == 3 && std::wstring_view(argv[1]) == L"--check-registration") {
        const auto chord = fw::Chord::parse(argv[2]);
        if (!chord.key) return 10;
        if (!RegisterHotKey(nullptr,1,chord.modifiers | MOD_NOREPEAT,chord.key)) {
            const auto code = GetLastError();
            std::cout << "Unavailable, Windows error " << code << '\n';
            return code == ERROR_HOTKEY_ALREADY_REGISTERED ? 0 : 11;
        }
        if (!UnregisterHotKey(nullptr,1)) return 12;
        std::cout << "Registered and released\n";
        return 0;
    }
    if (argc != 1) return 13;
    for (const auto key : {L"F8",L"Ctrl+F4",L"Ctrl+F5",L"Ctrl+F12",L"Ctrl+S",L"Ctrl+Shift+Z",
                           L"Alt+F6",L"Ctrl+Shift+Y",L"Ctrl+F8x",L"",L"Num2"})
        if (fw::Chord::parse(key).key) return 1;
    if (!fw::Chord::parse(L"Ctrl+Shift+7").matches(MAKELPARAM(MOD_CONTROL|MOD_SHIFT,'7')) ||
        !fw::Chord::parse(L"Ctrl+F11").matches(MAKELPARAM(MOD_CONTROL,VK_F11))) return 2;
    {
        fw::Hotkeys keys(fakeInstall,fakeRelease);
        const auto pressed = MAKELPARAM(MOD_CONTROL,VK_F8);
        keys.replace(nullptr,{L"Ctrl+F8", L"Ctrl+F6"});
        if (keys.count() != 1 || !keys.owns(L"Ctrl+F8") || keys.owns(L"Ctrl+F6") ||
            lastMods != (MOD_CONTROL|MOD_NOREPEAT)) return 3;
        const int first = *installed.begin();
        if (keys.lookup(first,pressed) != L"Ctrl+F8" ||
            !keys.lookup(first,MAKELPARAM(0,VK_F8)).empty() ||
            !keys.lookup(first,MAKELPARAM(MOD_CONTROL,VK_F2)).empty()) return 4;
        keys.replace(nullptr,{L"Ctrl+F8"});
        if (installed.size() != 1 || !keys.lookup(first,pressed).empty()) return 5;
        try { keys.replace(nullptr,{L"Ctrl+F3",L"Ctrl+F3"}); return 6; }
        catch (const std::invalid_argument&) {}
        if (!keys.owns(L"Ctrl+F8")) return 7;
    }
    return installed.empty() ? 0 : 8;
}
