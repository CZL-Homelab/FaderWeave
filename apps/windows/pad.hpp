// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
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
    using Ready = std::function<void(ICoreWebView2Controller*,ICoreWebView2*)>;
    using State = std::function<void(bool)>;
    void open(ICoreWebView2Environment* environment, bool isolated, Ready ready, State changed);
    void close();
    bool visible() const noexcept { return page && !minimized; }
    void send(const wchar_t* data);
    void dismiss();
private:
    static LRESULT CALLBACK window(HWND hwnd,UINT msg,WPARAM w,LPARAM l);
    void resize();
    HWND handle{};
    unsigned serial{};
    bool minimized{},test{};
    State state;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> page;
};

} // namespace fw::desktop
