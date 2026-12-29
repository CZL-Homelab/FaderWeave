// SPDX-License-Identifier: AGPL-3.0-only
#include "pad.hpp"
#include <dwmapi.h>
#include <algorithm>
#include <cwchar>
#include <iterator>

namespace fw::desktop {
using namespace Microsoft::WRL;
namespace {
bool workArea(HMONITOR monitor, RECT& work) noexcept {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor,&info) || IsRectEmpty(&info.rcWork)) return false;
    work = info.rcWork;
    return true;
}

bool place(HWND hwnd, const RECT& r) noexcept {
    return SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
}

// CSS pixels describe the usable panel. Leave room for the native resize
// border and caption at the DPI of the window's own monitor.
bool frameInsets(UINT dpi, RECT& insets) noexcept {
    RECT r{};
    if (!AdjustWindowRectExForDpi(&r,WS_OVERLAPPEDWINDOW,FALSE,0,dpi)) return false;
    insets = {-r.left,-r.top,r.right,r.bottom};
    return true;
}

SIZE frame(UINT dpi, int width, int height) noexcept {
    RECT edges{};
    frameInsets(dpi,edges);
    return {MulDiv(width,dpi,96)+edges.left+edges.right, MulDiv(height,dpi,96)+edges.top+edges.bottom};
}
} // namespace

void Pad::open(ICoreWebView2Environment* environment, bool isolated, bool activate, Ready ready, State changed) {
    if (handle) {
        if (!test) {
            if (minimized) ShowWindow(handle,SW_SHOWNOACTIVATE);
            rescue();
            if (activate) SetForegroundWindow(handle);
            else SetWindowPos(handle,pinned() ? HWND_TOPMOST : HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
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
    compact = false;
    const auto caption = secondary ? L"FaderWeave  ·  Control pad 2  /  副屏 2" : L"FaderWeave  ·  Control pad 1  /  副屏 1";
    RECT initial{secondary ? work.left : work.right-width,work.top,0,0};
    initial.right = initial.left+width;
    initial.bottom = initial.top+height;
    const auto normal = positions.normal;
    const auto screen = normal.dpi ? MonitorFromRect(&normal.bounds,MONITOR_DEFAULTTONULL) : nullptr;
    const bool detached = normal.dpi && !screen;
    if (normal.dpi && workArea(screen ? screen : MonitorFromRect(&normal.bounds,MONITOR_DEFAULTTONEAREST),work))
        initial = normal.fit(work,normal.dpi,{},detached);
    const auto target = CreateWindowExW(0,wc.lpszClassName,caption,
        WS_OVERLAPPEDWINDOW,initial.left,initial.top,initial.right-initial.left,initial.bottom-initial.top,
        nullptr,nullptr,wc.hInstance,this);
    if (!target) { handle = nullptr; state(false); return; }
    if (normal.dpi && workArea(MonitorFromWindow(handle,MONITOR_DEFAULTTONEAREST),work))
        place(handle,normal.fit(work,GetDpiForWindow(handle),{},detached,frameInsets));
    remember();
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(handle,20,&dark,sizeof(dark));
    if (!test) ShowWindow(handle,activate ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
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
bool Pad::pinned() const {
    return (GetWindowLongPtrW(handle,GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}
void Pad::report(bool error) {
    wchar_t data[96]{};
    std::swprintf(data,std::size(data),LR"({"type":"window","slot":%d,"pinned":%ls,"compact":%ls%ls})",secondary ? 2 : 1,
        pinned() ? L"true" : L"false",compact ? L"true" : L"false",error ? L",\"error\":true" : L"");
    send(data);
}
void Pad::windowMessage(std::wstring_view message) {
    if (!visible()) return;
    if (message == L"ready") report();
    else if (message == L"panel:pin" || message == L"panel:unpin") {
        const bool pin = message == L"panel:pin";
        if (!test && pinned() != pin)
            SetWindowPos(handle,pin ? HWND_TOPMOST : HWND_NOTOPMOST,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE);
        report(pinned() != pin);
    } else if (message == L"panel:compact" || message == L"panel:expand") {
        report(!switchSize(message == L"panel:compact"));
    }
}
void Pad::remember() {
    if (!handle || minimized || IsZoomed(handle)) return;
    PadPlacement current{};
    current.dpi = GetDpiForWindow(handle);
    if (current.dpi && GetWindowRect(handle,&current.bounds) && !IsRectEmpty(&current.bounds) &&
        workArea(MonitorFromWindow(handle,MONITOR_DEFAULTTONULL),current.work))
        positions.at(compact) = current;
}
// Run only in the device-disabled, hidden profile. Exercise the same native
// compact/expand path without changing stacking, focus or display settings.
bool Pad::testHiddenPair(const Pad& peer) {
    if (!test || !peer.test || !secondary || peer.secondary || !visible() || !peer.visible() ||
        handle == peer.handle || page.Get() == peer.page.Get() || compact ||
        IsWindowVisible(handle) || IsWindowVisible(peer.handle) || IsZoomed(handle)) return false;
    RECT other{}, before{}, reduced{}, after{}, check{};
    const auto unchanged = [&] { return GetWindowRect(peer.handle,&check) && EqualRect(&check,&other); };
    if (!GetWindowRect(peer.handle,&other) || !GetWindowRect(handle,&before)) return false;
    if (!switchSize(true) || !GetWindowRect(handle,&reduced) || EqualRect(&before,&reduced) || !unchanged())
        return false;
    return switchSize(false) && GetWindowRect(handle,&after) && EqualRect(&before,&after) && unchanged() &&
        !IsWindowVisible(handle) && !IsWindowVisible(peer.handle);
}
bool Pad::switchSize(bool useCompact) {
    if (useCompact == compact) return true;
    if (IsZoomed(handle)) ShowWindow(handle,SW_SHOWNOACTIVATE);
    const auto monitor = MonitorFromWindow(handle,MONITOR_DEFAULTTONEAREST);
    PadPlacement current{};
    current.dpi = GetDpiForWindow(handle);
    if (!current.dpi || !workArea(monitor,current.work) || !GetWindowRect(handle,&current.bounds)) return false;

    // Each pad keeps its own normal and compact bounds across a close and
    // reopen. A removed display must never make either size unreachable.
    positions.at(compact) = current;
    const auto otherSize = positions.at(useCompact);
    RECT work{};
    const auto otherMonitor = otherSize.dpi ? MonitorFromRect(&otherSize.bounds,MONITOR_DEFAULTTONULL) : nullptr;
    const bool moved = otherMonitor && otherMonitor != monitor && workArea(otherMonitor,work);
    if (!moved) work = current.work;
    const auto next = otherSize.dpi ? otherSize.fit(work,moved ? otherSize.dpi : current.dpi,{},!otherMonitor,frameInsets)
                                   : current.fit(work,current.dpi,frame(current.dpi,300,185));
    compact = useCompact; // WM_GETMINMAXINFO runs inside SetWindowPos.
    if (!place(handle,next)) { compact = !useCompact; return false; }
    // A cross-monitor move can synchronously change the window DPI. Refit
    // the saved logical size using the DPI Windows actually selected.
    if (moved && !place(handle,otherSize.fit(work,GetDpiForWindow(handle),{},false,frameInsets))) return false;
    remember();
    return true;
}
void Pad::rescue() {
    if (minimized || IsZoomed(handle)) return;
    PadPlacement current{};
    current.dpi = GetDpiForWindow(handle);
    if (!current.dpi || !workArea(MonitorFromWindow(handle,MONITOR_DEFAULTTONEAREST),current.work) ||
        !GetWindowRect(handle,&current.bounds)) return;
    const auto saved = positions.at(compact);
    const bool detached = saved.dpi && !MonitorFromRect(&saved.bounds,MONITOR_DEFAULTTONULL);
    const auto next = positions.rescue(compact,current,detached,frameInsets);
    if (!EqualRect(&next,&current.bounds) && !place(handle,next)) return;
    if (detached) {
        // SetWindowPos can deliver WM_DPICHANGED synchronously. Always
        // reproject the original snapshot, never the intermediate frame.
        const auto dpi = GetDpiForWindow(handle);
        if (!saved.canSaveRescue(dpi)) return;
        if (dpi != current.dpi && !place(handle,saved.fit(current.work,dpi,{},true,frameInsets))) return;
        remember();
    }
}
void Pad::close() {
    remember();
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
    case WM_ENTERSIZEMOVE: // A manual drag supersedes any pending display recovery.
    case WM_EXITSIZEMOVE: self->remember(); break;
    case WM_SIZE: {
        const bool changed = self->minimized != (w == SIZE_MINIMIZED);
        self->minimized = w == SIZE_MINIMIZED;
        if (changed && !self->minimized) self->rescue();
        if (self->controller) {
            self->controller->put_IsVisible(!self->minimized);
            if (changed) {
                if (!self->minimized) self->report();
                self->state(self->visible());
            }
        }
        self->resize();
        return 0;
    }
    case WM_SETFOCUS:
        if (!self->test && self->controller)
            self->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (msg == WM_DISPLAYCHANGE || w == SPI_SETWORKAREA) self->rescue();
        break;
    case WM_DPICHANGED: {
        if (self->minimized) return 0;
        PadPlacement target{*reinterpret_cast<const RECT*>(l),{},HIWORD(w)};
        const auto saved = self->positions.at(self->compact);
        // Reproject a detached snapshot even if the notification arrived
        // after SetWindowPos returned. Ordinary drags use Windows' hint.
        const bool detached = saved.dpi && !IsZoomed(hwnd) &&
            !MonitorFromRect(&saved.bounds,MONITOR_DEFAULTTONULL) &&
            workArea(MonitorFromRect(&target.bounds,MONITOR_DEFAULTTONEAREST),target.work);
        if (detached) target.bounds = self->positions.rescue(self->compact,target,true,frameInsets);
        if (place(hwnd,target.bounds) && detached && saved.canSaveRescue(GetDpiForWindow(hwnd)))
            self->remember();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        const auto dpi = GetDpiForWindow(hwnd);
        auto* size = reinterpret_cast<MINMAXINFO*>(l);
        if (self->compact) {
            const auto min = frame(dpi,230,144);
            size->ptMinTrackSize = {min.cx,min.cy};
        } else size->ptMinTrackSize = { MulDiv(342,dpi,96), MulDiv(405,dpi,96) };
        return 0;
    }
    }
    return DefWindowProcW(hwnd,msg,w,l);
}
} // namespace fw::desktop
