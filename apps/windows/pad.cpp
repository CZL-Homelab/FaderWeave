// SPDX-License-Identifier: AGPL-3.0-only
#include "pad.hpp"
#include <dwmapi.h>
#include <algorithm>

namespace fw::desktop {
using namespace Microsoft::WRL;

void Pad::open(ICoreWebView2Environment* environment, bool isolated, Ready ready, State changed) {
    if (handle) {
        if (!test) {
            if (minimized) ShowWindow(handle,SW_RESTORE);
            SetForegroundWindow(handle);
        }
        return;
    }
    test = isolated;
    state = std::move(changed);
    const auto current = ++serial;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = window;
    wc.lpszClassName = L"FaderWeave.Studio.ControlPad";
    wc.hCursor = LoadCursor(nullptr,IDC_ARROW);
    wc.hIcon = LoadIconW(wc.hInstance,MAKEINTRESOURCEW(1));
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { state(false); return; }
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    const int dpi = GetDpiForSystem();
    const int width = std::min<int>(work.right-work.left,MulDiv(424,dpi,96));
    const int height = std::min<int>(work.bottom-work.top,MulDiv(912,dpi,96));
    minimized = false;
    const auto target = CreateWindowExW(0,wc.lpszClassName,L"FaderWeave  ·  Control pad  /  副屏控制",
        WS_OVERLAPPEDWINDOW,work.right-width,work.top,width,height,
        nullptr,nullptr,wc.hInstance,this);
    if (!target) { handle = nullptr; state(false); return; }
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(handle,20,&dark,sizeof(dark));
    if (!test) ShowWindow(handle,SW_SHOWNORMAL);
    const auto request = environment->CreateCoreWebView2Controller(target,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [this,current,ready](HRESULT hr,ICoreWebView2Controller* c) -> HRESULT {
                if (!handle || serial != current) { if (c) c->Close(); return S_OK; }
                if (FAILED(hr) || !c) { dismiss(); return S_OK; }
                controller = c;
                if (FAILED(c->get_CoreWebView2(&page))) { dismiss(); return S_OK; }
                resize();
                c->put_IsVisible(!minimized);
                try { ready(c,page.Get()); } catch (...) { dismiss(); }
                if (!test && !minimized && GetFocus() == handle)
                    c->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
                return S_OK;
            }).Get());
    if (FAILED(request)) dismiss();
}

void Pad::dismiss() {
    if (handle) PostMessageW(handle,WM_CLOSE,0,0);
}
void Pad::send(const wchar_t* data) {
    if (visible() && FAILED(page->PostWebMessageAsString(data))) dismiss();
}
void Pad::close() {
    ++serial;
    if (controller) controller->Close();
    page.Reset();
    controller.Reset();
    if (handle) DestroyWindow(handle);
    handle = nullptr;
    if (state) state(false);
}
void Pad::resize() {
    if (controller && handle && !minimized) {
        RECT area{};
        GetClientRect(handle,&area);
        controller->put_Bounds(area);
    }
}
LRESULT CALLBACK Pad::window(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    auto* self = reinterpret_cast<Pad*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<Pad*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->handle = hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd,msg,w,l);
    switch (msg) {
    case WM_CLOSE: self->close(); return 0;
    case WM_SIZE: {
        const bool changed = self->minimized != (w == SIZE_MINIMIZED);
        self->minimized = w == SIZE_MINIMIZED;
        if (self->controller) {
            self->controller->put_IsVisible(!self->minimized);
            if (changed) self->state(self->visible());
        }
        self->resize();
        return 0;
    }
    case WM_SETFOCUS:
        if (!self->test && self->controller)
            self->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return 0;
    case WM_DPICHANGED: {
        const auto* r = reinterpret_cast<RECT*>(l);
        SetWindowPos(hwnd,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        const auto dpi = GetDpiForWindow(hwnd);
        auto* size = reinterpret_cast<MINMAXINFO*>(l);
        size->ptMinTrackSize = { MulDiv(342,dpi,96), MulDiv(405,dpi,96) };
        return 0;
    }
    }
    return DefWindowProcW(hwnd,msg,w,l);
}
} // namespace fw::desktop
