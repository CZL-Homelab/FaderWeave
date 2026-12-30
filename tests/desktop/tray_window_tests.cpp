// SPDX-License-Identifier: AGPL-3.0-only
#include "tray.hpp"
#include "assets.hpp"
#include <cstdlib>
#include <vector>

using namespace fw::desktop;
namespace {
void check(bool ok) { if (!ok) std::abort(); }
HICON announced{};
unsigned changes = 0;
BOOL WINAPI simulate(DWORD op, PNOTIFYICONDATAW data) {
    if (op == NIM_ADD || op == NIM_MODIFY) {
        check(data->hIcon != nullptr);
        announced = data->hIcon;
        ++changes;
    }
    if (op == NIM_DELETE) announced = nullptr;
    return TRUE;
}
HICON icon(HWND win, WPARAM size) {
    return reinterpret_cast<HICON>(SendMessageW(win, WM_GETICON, size, 0));
}
std::vector<DWORD> pixels(HICON image, int side) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = side;
    info.bmiHeader.biHeight = -side;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    const auto dc = CreateCompatibleDC(nullptr);
    void* bytes{};
    const auto bitmap = CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bytes,nullptr,0);
    check(dc && bitmap && bytes);
    const auto prev = SelectObject(dc,bitmap);
    check(DrawIconEx(dc,0,0,image,side,side,0,nullptr,DI_NORMAL) != FALSE);
    GdiFlush();
    const auto first = static_cast<DWORD*>(bytes);
    std::vector<DWORD> result(first,first+side*side);
    SelectObject(dc,prev);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return result;
}
void verify(HWND win, unsigned id) {
    const auto smallIcon = icon(win,ICON_SMALL);
    check(announced && smallIcon == announced);
    for (auto size : {ICON_BIG,ICON_SMALL}) {
        const int side = GetSystemMetricsForDpi(size == ICON_SMALL ? SM_CXSMICON : SM_CXICON,GetDpiForWindow(win));
        auto reference = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(id),
            IMAGE_ICON,side,side,LR_DEFAULTCOLOR));
        check(reference && pixels(icon(win,size),side) == pixels(reference,side));
        DestroyIcon(reference);
    }
}
}

int main() {
    // A hidden, unowned test window. No notification area, WebView or devices.
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FaderWeave.StatusTest";
    check(RegisterClassW(&wc) != 0);
    auto win = CreateWindowExW(WS_EX_TOOLWINDOW,wc.lpszClassName,L"",WS_POPUP,
        0,0,40,40,nullptr,nullptr,wc.hInstance,nullptr);
    check(win && !IsWindowVisible(win));
    Tray tray(simulate);
    check(tray.show(win));
    verify(win,TrayIcons::stopped);
    tray.update(true,false,true,1,0,1,false,false);
    verify(win,TrayIcons::muted);
    const auto saved = announced;
    tray.update(true,false,true,1,0,1,false,false);
    check(announced == saved && changes == 2);
    tray.update(true,false,false,0,1,1,false,false);
    check(announced == saved);
    tray.update(true,false,true,1,0,1,true,false);
    verify(win,TrayIcons::mutedRec);
    tray.dpiChanged();
    check(tray.restart(win));
    verify(win,TrayIcons::mutedRec);
    tray.update(true,false,true,1,0,0,true,false);
    verify(win,TrayIcons::plainRec);
    tray.update(true,false,true,1,0,-1,false,false);
    verify(win,TrayIcons::plain);
    tray.update(false,false,true,0,0,1,false,true);
    verify(win,TrayIcons::failed);
    tray.hide();
    check(!announced && !icon(win,ICON_SMALL) && !icon(win,ICON_BIG));
    DestroyWindow(win);
    UnregisterClassW(wc.lpszClassName,wc.hInstance);
}
