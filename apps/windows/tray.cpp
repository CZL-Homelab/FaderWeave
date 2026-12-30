// SPDX-License-Identifier: AGPL-3.0-only
#include "tray.hpp"
#include "assets.hpp"
#include <shellapi.h>
#include <cwchar>
#include <iterator>

namespace fw::desktop {
namespace {
constexpr UINT iconId = 1;

NOTIFYICONDATAW identity(HWND hwnd) noexcept {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = hwnd;
    data.uID = iconId;
    return data;
}

// Only an unambiguous, acknowledged Studio input can show a mute badge.
constexpr unsigned artwork(bool running, int mute, bool recording, bool failed) noexcept {
    if (failed) return recording ? TrayIcons::failedRec : TrayIcons::failed;
    if (!running) return recording ? TrayIcons::stoppedRec : TrayIcons::stopped;
    if (mute == 1) return recording ? TrayIcons::mutedRec : TrayIcons::muted;
    return recording ? TrayIcons::plainRec : TrayIcons::plain;
}

struct Labels {
    wchar_t status[64]{}, keys[64]{};
    Labels(bool running, bool probe, bool zh, unsigned registered, unsigned conflicts, int mute) noexcept {
        const auto mode = !running ? (zh ? L"已停止" : L"Stopped") :
            probe ? (zh ? L"静音试运行" : L"Silent test") : (zh ? L"混音中" : L"Mixing");
        const auto input = !running || mute < 0 ? L"" : mute ?
            (zh ? L" · 输入已静音" : L" · Input muted") : (zh ? L" · 输入未静音" : L" · Input unmuted");
        std::swprintf(status, std::size(status), L"%ls · %ls%ls", zh ? L"织声台" : L"FaderWeave", mode, input);
        std::swprintf(keys, std::size(keys), zh ? L"全局快捷键 %u · 冲突 %u" : L"Global shortcuts %u · Conflicts %u",
            registered, conflicts);
    }
};
} // namespace

// The shell copies the notification icon. WM_SETICON borrows both icons until
// replaced, so keep exactly one private pair alive for the Studio window.
void Tray::synchronize(bool force) noexcept {
    if (!window) return;
    const auto id = artwork(state.running, state.mute, state.recording, state.failed);
    if (!force && current == id) return;
    const auto dpi = GetDpiForWindow(window);
    const auto load = [dpi,id](int x, int y) noexcept {
        return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(id), IMAGE_ICON,
            GetSystemMetricsForDpi(x,dpi), GetSystemMetricsForDpi(y,dpi), LR_DEFAULTCOLOR));
    };
    const auto nextSmall = load(SM_CXSMICON,SM_CYSMICON);
    const auto nextLarge = load(SM_CXICON,SM_CYICON);
    if (!nextSmall || !nextLarge) {
        if (nextSmall) DestroyIcon(nextSmall);
        if (nextLarge) DestroyIcon(nextLarge);
        return;
    }
    SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(nextSmall));
    SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(nextLarge));
    if (smallIcon) DestroyIcon(smallIcon);
    if (largeIcon) DestroyIcon(largeIcon);
    smallIcon = nextSmall;
    largeIcon = nextLarge;
    current = id;
}

void Tray::dpiChanged() noexcept {
    synchronize(true);
    if (visible()) publish(owner, NIM_MODIFY);
}

bool Tray::publish(HWND hwnd, DWORD operation) const noexcept {
    auto data = identity(hwnd);
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = callback;
    const Labels labels(state.running, state.probe, state.zh, state.registered, state.conflicts, state.mute);
    std::swprintf(data.szTip, std::size(data.szTip), L"%ls%ls\n%ls", state.recording ? L"REC | " : L"", labels.status, labels.keys);
    data.hIcon = smallIcon;
    return data.hIcon && notify(operation, &data);
}

bool Tray::show(HWND hwnd) noexcept {
    if (visible()) return hwnd == owner;
    if (!hwnd || (window && hwnd != window)) return false;
    window = hwnd;
    synchronize();
    if (!publish(hwnd, NIM_ADD)) return false;
    auto data = identity(hwnd);
    data.uVersion = NOTIFYICON_VERSION_4;
    if (!notify(NIM_SETVERSION, &data)) {
        notify(NIM_DELETE, &data);
        return false;
    }
    owner = hwnd;
    return true;
}

void Tray::hide() noexcept {
    if (visible()) {
        auto data = identity(owner);
        owner = nullptr;
        notify(NIM_DELETE, &data);
    }
    if (window) {
        SendMessageW(window, WM_SETICON, ICON_SMALL, 0);
        SendMessageW(window, WM_SETICON, ICON_BIG, 0);
        window = nullptr;
        if (smallIcon) DestroyIcon(smallIcon);
        if (largeIcon) DestroyIcon(largeIcon);
        smallIcon = largeIcon = nullptr;
        current = 0;
    }
    if (menuHost) {
        if (tracking) EndMenu();
        DestroyWindow(menuHost);
        menuHost = nullptr;
    }
}

bool Tray::restart(HWND hwnd) noexcept {
    hide();
    return show(hwnd);
}

void Tray::update(bool running, bool probe, bool zh, unsigned registered, unsigned conflicts, int mute,
                  bool recording, bool failed) noexcept {
    const State next{running, probe, zh, registered, conflicts, mute == 0 || mute == 1 ? mute : -1, recording, failed};
    if (next == state) return;
    state = next;
    synchronize();
    if (visible()) publish(owner, NIM_MODIFY);
}

Tray::Command Tray::event(WPARAM, LPARAM l) noexcept {
    if (!visible() || tracking || HIWORD(l) != iconId) return Command::none;
    const auto notification = LOWORD(l);
    if (notification == NIN_SELECT || notification == NIN_KEYSELECT) return Command::restore;
    if (notification != WM_CONTEXTMENU) return Command::none;

    // WM_CONTEXTMENU does not guarantee coordinates in wParam. Anchor keyboard
    // and mouse requests to the icon, including on negative-coordinate monitors.
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof(id);
    id.hWnd = owner;
    id.uID = iconId;
    RECT rect{};
    POINT anchor{};
    if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &rect))) anchor = {(rect.left + rect.right) / 2, rect.top};
    else if (!GetCursorPos(&anchor)) return Command::none;

    // Only an explicit menu gesture activates this hidden owner. Bringing Studio
    // forward would disrupt the user's current application for a one-click mute.
    if (!menuHost) menuHost = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", nullptr, WS_POPUP,
        0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!menuHost) return Command::none;
    const auto menu = CreatePopupMenu();
    if (!menu) return Command::none;
    const State before = state;
    const bool zh = before.zh;
    const Labels labels(before.running, before.probe, zh, before.registered, before.conflicts, before.mute);
    const auto add = [menu](Command cmd, const wchar_t* text, bool enabled = true) {
        AppendMenuW(menu, enabled ? MF_STRING : MF_STRING | MF_GRAYED, static_cast<UINT_PTR>(cmd), text);
    };
    add(Command::none, labels.status, false);
    add(Command::none, labels.keys, false);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(Command::restore, zh ? L"打开织声台(&O)" : L"&Open FaderWeave");
    SetMenuDefaultItem(menu, static_cast<UINT>(Command::restore), FALSE);
    add(Command::panel, zh ? L"找回副屏控制(&P)" : L"Show control &pad");
    add(Command::secondPanel, zh ? L"找回副屏 2(&2)" : L"Show control pad &2");
    add(Command::toggle, before.mute == 1 ? (zh ? L"取消输入静音(&M)" : L"Un&mute Studio input") :
        (zh ? L"静音输入(&M)" : L"&Mute Studio input"), before.running && before.mute >= 0);
    if (before.recording) add(Command::stopRecording, zh ? L"停止录音(&R)" : L"Stop &recording");
    add(Command::stop, before.probe ? (zh ? L"结束试运行(&S)" : L"&Stop test") :
        (zh ? L"停止混音(&S)" : L"&Stop mix"), before.running);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(Command::exit, zh ? L"退出织声台(&X)" : L"E&xit FaderWeave");

    tracking = true;
    const HWND host = menuHost;
    SetForegroundWindow(host);
    const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    const auto command = static_cast<Command>(TrackPopupMenu(menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | align,
        anchor.x, anchor.y, 0, host, nullptr));
    DestroyMenu(menu);
    tracking = false;
    // The nested menu loop can dispatch stop, unmute, restart or shutdown.
    if (!visible() || menuHost != host) return Command::none;
    PostMessageW(host, WM_NULL, 0, 0);
    if (command != Command::restore && command != Command::exit && GetForegroundWindow() == host) {
        auto data = identity(owner);
        notify(NIM_SETFOCUS, &data);
    }
    if (command == Command::toggle && (!state.running || state.mute < 0 || state != before)) return Command::none;
    if (command == Command::stopRecording && !state.recording) return Command::none;
    if (command == Command::stop && !state.running) return Command::none;
    return command;
}
} // namespace fw::desktop
