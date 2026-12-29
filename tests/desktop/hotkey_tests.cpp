// SPDX-License-Identifier: AGPL-3.0-only
#include "hotkeys.hpp"
#include "studio_bridge.hpp"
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

// No backend or system calls. Exercise the same registration and release
// checks that the Windows owner runs while the main view is hidden.
struct SimHold final : fw::StudioBridge {
    fw::Hotkeys keys{fakeInstall,fakeRelease,true};
    bool pressed = false, closed = false;
    SimHold() : StudioBridge([this](const wchar_t* data) {
        const auto event = fw::json::Value::parse(data);
        if (event[L"type"].string()==L"hold") closed=event[L"closed"].boolean();
    },{}) {}
    bool bindHold(const std::vector<std::wstring>& labels) override {
        keys.replace(nullptr,labels);
        return keys.count()==labels.size();
    }
    void releaseHold() noexcept override { keys.clear(); }
    bool stillPressed(std::wstring_view) const noexcept override { return pressed; }
    void press() { holdKey(keys.lookup(*installed.begin(),MAKELPARAM(MOD_CONTROL,VK_F7)),true); }
};

bool releaseTest() {
    SimHold app;
    app.request(LR"({"action":"start","run":1,"probe":true,"inputs":["a"],"outputs":["x"],
        "plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})");
    for (int i=0; i<300 && !app.probing(); ++i) { Sleep(5); app.poll(true); }
    app.request(LR"({"action":"hold","run":1,"epoch":1,"op":"arm","slot":1,"talk":"Ctrl+F7","cough":"","global":true})");
    if (!app.closed || installed.size()!=1) return false;
    app.pressed=true;
    app.press();
    if (app.closed || app.timer(true)!=35) return false;
    app.pressed=false;
    app.poll(true);
    if (!app.closed || app.timer(true)!=250) return false;
    app.press(); // queued notification after physical release
    if (!app.closed) return false;
    app.stop();
    return installed.empty();
}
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
    {
        fw::Hotkeys holds(fakeInstall,fakeRelease,true);
        holds.replace(nullptr,{L"Ctrl+F7",L"Ctrl+F6"});
        if (holds.count()!=1 || *installed.begin()<0x8000 ||
            holds.lookup(*installed.begin(),MAKELPARAM(MOD_CONTROL,VK_F7))!=L"Ctrl+F7") return 9;
    }
    return installed.empty() && releaseTest() ? 0 : 8;
}
