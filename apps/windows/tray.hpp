// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <windows.h>
#include <shellapi.h>

namespace fw::desktop {

// All calls, including destruction, belong to the top-level window's UI thread.
class Tray {
public:
    enum class Command { none, restore, stop, exit, toggle, stopRecording, panel, secondPanel };
    static constexpr UINT callback = WM_APP + 70;

    using Notify = decltype(&Shell_NotifyIconW);
    explicit Tray(Notify shell = Shell_NotifyIconW) noexcept : notify(shell) {}
    ~Tray() { hide(); }
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    bool show(HWND hwnd) noexcept;
    void hide() noexcept;
    bool visible() const noexcept { return owner != nullptr; }
    bool restart(HWND hwnd) noexcept;
    void dpiChanged() noexcept;
    // mute describes a single Studio input, or -1 if there is no unique target.
    void update(bool running, bool probe, bool zh, unsigned registered, unsigned conflicts, int mute,
                bool recording, bool failed) noexcept;
    Command event(WPARAM, LPARAM) noexcept;

private:
    struct State {
        bool running = false, probe = false, zh = true;
        unsigned registered = 0, conflicts = 0;
        int mute = -1;
        bool recording = false, failed = false;
        bool operator==(const State&) const = default;
    } state;
    const Notify notify;
    HWND owner{}, menuHost{}, window{};
    HICON smallIcon{}, largeIcon{};
    unsigned current{};
    void synchronize(bool force = false) noexcept;
    bool tracking = false;
    bool publish(HWND hwnd, DWORD operation) const noexcept;
};

} // namespace fw::desktop
