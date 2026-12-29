// SPDX-License-Identifier: AGPL-3.0-only
#include "tray.hpp"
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

// A waveform and an X remain distinguishable without color. Each 32-bit icon
// resource holds a bottom-up color bitmap followed by its monochrome AND mask.
HICON inputIcon(bool muted, bool recording) noexcept {
    constexpr int n = 32;
    struct {
        BITMAPINFOHEADER header;
        DWORD pixels[n * n];
        DWORD mask[n];
    } image{};
    image.header.biSize = sizeof(image.header);
    image.header.biWidth = n;
    image.header.biHeight = n * 2;
    image.header.biPlanes = 1;
    image.header.biBitCount = 32;
    image.header.biSizeImage = sizeof(image.pixels);
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const int dx = x < 16 ? 15 - x : x - 16;
            const int dy = y < 16 ? 15 - y : y - 16;
            // Keep the mute glyph visible while marking an active take.
            if (recording && (x-25)*(x-25) + (y-25)*(y-25) <= 30) {
                image.pixels[y*n+x] = (x-25)*(x-25) + (y-25)*(y-25) <= 16 ? 0xffff4158 : 0xff15191f;
                continue;
            }
            if (dx + dy > 26) continue;
            const bool cross = dx < 10 && dy < 10 && dx - dy <= 2 && dy - dx <= 2;
            const bool wave = (dx < 2 && dy < 11) || (dx >= 6 && dx < 10 && dy < 6);
            image.pixels[y * n + x] = (muted ? cross : wave) ? 0xff141b20 :
                (muted ? 0xffff827e : 0xff63e1ba);
        }
    }
    return CreateIconFromResourceEx(reinterpret_cast<BYTE*>(&image), sizeof(image), TRUE,
        0x00030000, n, n, LR_DEFAULTCOLOR);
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

bool Tray::publish(HWND hwnd, DWORD operation) const noexcept {
    auto data = identity(hwnd);
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = callback;
    const Labels labels(state.running, state.probe, state.zh, state.registered, state.conflicts, state.mute);
    std::swprintf(data.szTip, std::size(data.szTip), L"%ls%ls\n%ls", state.recording ? L"REC | " : L"", labels.status, labels.keys);
    const auto icon = state.recording || (state.running && state.mute >= 0)
        ? inputIcon(state.mute == 1, state.recording) : nullptr;
    data.hIcon = icon ? icon : LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    const bool added = data.hIcon && Shell_NotifyIconW(operation, &data);
    if (icon) DestroyIcon(icon);
    return added;
}

bool Tray::show(HWND hwnd) noexcept {
    if (visible()) return hwnd == owner;
    if (!hwnd || !publish(hwnd, NIM_ADD)) return false;
    auto data = identity(hwnd);
    data.uVersion = NOTIFYICON_VERSION_4;
    if (!Shell_NotifyIconW(NIM_SETVERSION, &data)) {
        Shell_NotifyIconW(NIM_DELETE, &data);
        return false;
    }
    owner = hwnd;
    return true;
}

void Tray::hide() noexcept {
    if (visible()) {
        auto data = identity(owner);
        owner = nullptr;
        Shell_NotifyIconW(NIM_DELETE, &data);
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

void Tray::update(bool running, bool probe, bool zh, unsigned registered, unsigned conflicts, int mute, bool recording) noexcept {
    const State next{running, probe, zh, registered, conflicts, mute == 0 || mute == 1 ? mute : -1, recording};
    if (next == state) return;
    state = next;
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
        Shell_NotifyIconW(NIM_SETFOCUS, &data);
    }
    if (command == Command::toggle && (!state.running || state.mute < 0 || state != before)) return Command::none;
    if (command == Command::stopRecording && !state.recording) return Command::none;
    if (command == Command::stop && !state.running) return Command::none;
    return command;
}
} // namespace fw::desktop
