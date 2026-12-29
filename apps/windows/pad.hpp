// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "pad_placement.hpp"
#include <windows.h>
#include <wrl.h>
#include <WebView2.h>
#include <functional>
#include <string_view>

namespace fw::desktop {

// A peer top-level window survives minimizing Studio. It owns no audio
// objects. The host creates a controller only while the pad is open.
class Pad {
public:
    explicit Pad(bool extra = false) : secondary(extra) {}
    bool second() const noexcept { return secondary; }
    using Ready = std::function<void(ICoreWebView2Controller*,ICoreWebView2*)>;
    using State = std::function<void(bool)>;
    void open(ICoreWebView2Environment* environment, bool isolated, bool activate, Ready ready, State changed);
    void close();
    bool visible() const noexcept { return page && !minimized; }
    bool owns(ICoreWebView2* sender) const noexcept { return page.Get() == sender; }
    bool testHiddenPair(const Pad& peer);
    void windowMessage(std::wstring_view message);
    void send(const wchar_t* data);
    void dismiss();
private:
    static LRESULT CALLBACK window(HWND hwnd,UINT msg,WPARAM w,LPARAM l);
    void resize();
    void remember();
    void rescue();
    bool switchSize(bool useCompact);
    bool pinned() const;
    void report(bool error = false);
    HWND handle{};
    const bool secondary;
    unsigned serial{};
    bool minimized{},test{},compact{};
    PadPlacement normal{}, compactBounds{};
    State state;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> page;
};

} // namespace fw::desktop
