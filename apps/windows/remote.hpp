// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <windows.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace fw::desktop {
// Single-use inherited pipes. Workers never touch the WebView or audio bridge.
class Remote {
public:
    static constexpr UINT wake = WM_APP + 72;
    using Messages = std::deque<std::wstring>;
    ~Remote();
    bool prepare() noexcept;
    bool start(HWND target) noexcept;
    void send(std::wstring_view json) noexcept;
    bool take(Messages& batch) noexcept;
    void close() noexcept;
private:
    HANDLE input{}, output{};
    HWND owner{};
    std::thread reader, writer;
    std::mutex mutex;
    std::condition_variable ready;
    bool stopped = true;
    Messages incoming, outgoing;
    void work(bool reading) noexcept;
    void readPipe();
    void writePipe();
    void disconnect() noexcept;
};
} // namespace fw::desktop
