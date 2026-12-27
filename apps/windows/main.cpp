// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"
#include "assets.hpp"
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <winrt/base.h>
#include <wrl.h>
#include <WebView2.h>
#include <string_view>

// A named implementation namespace keeps callback type names stable across
// checkout locations in MSVC's generated runtime type information.
namespace fw::desktop {
using namespace Microsoft::WRL;
using fw::require;
constexpr wchar_t title[] = L"FaderWeave  ·  织声台";
constexpr wchar_t className[] = L"FaderWeave.Studio.Window";
constexpr wchar_t origin[] = L"https://studio.faderweave.invalid";
constexpr wchar_t home[] = L"https://studio.faderweave.invalid/";
constexpr wchar_t source[] = L"https://github.com/CZL-Homelab/FaderWeave";
constexpr wchar_t policy[] =
    L"\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer"
    L"\r\nPermissions-Policy: camera=(), microphone=(), geolocation=(), display-capture=()"
    L"\r\nContent-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self';"
    L" connect-src 'self'; frame-ancestors 'none'; object-src 'none'; base-uri 'none'; form-action 'none'\r\n";

struct Text {
    LPWSTR value{};
    ~Text() { CoTaskMemFree(value); }
    std::wstring_view view() const { return value ? value : L""; }
};

// Reserve plain F8 for stop. Leave modified chords to Studio's shortcuts.
bool isStopKey(WPARAM key) noexcept {
    return key == VK_F8 && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_SHIFT) >= 0 &&
        GetKeyState(VK_MENU) >= 0 && GetKeyState(VK_LWIN) >= 0 && GetKeyState(VK_RWIN) >= 0;
}

std::wstring storage(bool test) {
    if (test) {
        wchar_t tmp[MAX_PATH + 1]{};
        const auto count = GetTempPathW(MAX_PATH, tmp);
        if (count == 0 || count >= MAX_PATH) throw E_FAIL;
        return std::wstring(tmp) + L"FaderWeave-tests-" + std::to_wstring(GetCurrentProcessId());
    }
    Text path;
    require(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &path.value));
    return std::wstring(path.view()) + L"\\FaderWeave\\WebView2";
}

// This is injected only into the hidden, device-disabled self-test. It uses the
// shipping UI and the real audio thread with isolated sources and null outputs.
constexpr wchar_t smoke[] = LR"JS(
(async () => {
  const find = selector => document.querySelector(selector);
  const click = action => find('[data-action="' + action + '"]').click();
  const wait = async test => {
    for (let n=0; n<120; ++n) {
      if (test()) return;
      await new Promise(resolve => setTimeout(resolve,50));
    }
    throw Error();
  };
  let step=1;
  try {
    await wait(() => find('[data-action="probe"]'));
    step=2;
    click('probe');
    await wait(() => find('[data-action="stop-engine"]') && find('[data-peak]')?.textContent.includes('dB'));
    step=3;
    find('.strip[data-id="in1"] .mute').click();
    click('graph');
    await wait(() => find('[data-node="in1"] .node-flag') && find('.wire.gated'));
    step=4;
    click('stop-engine');
    await wait(() => find('[data-action="probe"]'));
    step=5;
    click('import-vm');
    // Feed the file control entirely in memory. Route only input 8 to B3.
    const rows = Array.from({length:8}, (_, i) => {
      const attrs = 'index="' + (i+1) + '" dblevel="-6" mute="0"';
      return '<Strip ' + attrs + ' busb3="' + Number(i===7) + '"/><Bus ' + attrs + '/>';
    }).join('');
    const xml = '<VBAudioVoicemeeterSettings><VoiceMeeterParameters>' + rows +
      '</VoiceMeeterParameters></VBAudioVoicemeeterSettings>';
    const files = new DataTransfer();
    files.items.add(new File([xml], 'probe.xml', {type:'application/xml'}));
    const input = find('#vm-mix');
    input.files = files.files;
    input.dispatchEvent(new Event('change', {bubbles:true}));
    await wait(() => document.querySelectorAll('.vm-lane').length === 16);
    step=6;
    click('apply-import');
    await wait(() => document.querySelectorAll('.strip').length === 16);
    step=7;
    click('probe');
    const extent = id => parseFloat(find('[data-meter="' + id + '"] i')?.style.getPropertyValue('--extent'));
    await wait(() => find('[data-action="stop-engine"]') && document.querySelectorAll('.strip').length === 16 &&
      extent('in8') > 0 && extent('bus.B3') > 0 && extent('bus.A1') === 0);
    step=8;
    click('stop-engine');
    await wait(() => find('[data-action="probe"]') && document.querySelectorAll('.strip').length === 16);
    window.chrome.webview.postMessage('self-test-0');
  } catch {
    window.chrome.webview.postMessage('self-test-' + step);
  }
})();
)JS";

class Desktop {
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
    fw::Bridge bridge;
    bool navigated = false, loaded = false, closing = false;
    ULONGLONG started = GetTickCount64();
    std::wstring profile;

    HRESULT resource(ICoreWebView2WebResourceRequestedEventArgs* args) {
        ComPtr<ICoreWebView2WebResourceRequest> request;
        require(args->get_Request(&request));
        Text url, method;
        require(request->get_Uri(&url.value));
        require(request->get_Method(&method.value));
        ComPtr<IStream> stream;
        std::wstring headers = L"Content-Type: ";
        if (method.view() == L"GET" && url.view().starts_with(origin)) {
            const auto path = url.view().substr(std::size(origin) - 1);
            for (const auto& entry : bundle) {
                if (path != entry.path) continue;
                const auto resource = FindResourceW(nullptr, MAKEINTRESOURCEW(entry.id), RT_RCDATA);
                const auto data = resource ? LoadResource(nullptr, resource) : nullptr;
                if (!data) throw E_FAIL;
                stream.Attach(SHCreateMemStream(static_cast<const BYTE*>(LockResource(data)),
                    SizeofResource(nullptr, resource)));
                if (!stream) throw E_OUTOFMEMORY;
                headers += entry.mime;
                break;
            }
        }
        if (!stream) headers += L"text/plain";
        headers += L"; charset=utf-8";
        headers += policy;
        ComPtr<ICoreWebView2WebResourceResponse> response;
        require(environment->CreateWebResourceResponse(stream.Get(), stream ? 200 : 404,
            stream ? L"OK" : L"Not found", headers.c_str(), &response));
        return args->put_Response(response.Get());
    }

    void attach() {
        require(controller->get_CoreWebView2(&web));
        ComPtr<ICoreWebView2Settings> settings;
        require(web->get_Settings(&settings));
        require(settings->put_AreDevToolsEnabled(FALSE));
        require(settings->put_AreDefaultContextMenusEnabled(FALSE));
        require(settings->put_AreDefaultScriptDialogsEnabled(FALSE));
        require(settings->put_IsStatusBarEnabled(FALSE));
        require(settings->put_AreHostObjectsAllowed(FALSE));
        require(settings->put_IsWebMessageEnabled(TRUE));
        ComPtr<ICoreWebView2Settings3> shortcuts;
        if (SUCCEEDED(settings.As(&shortcuts))) shortcuts->put_AreBrowserAcceleratorKeysEnabled(FALSE);
        ComPtr<ICoreWebView2Settings4> privacy;
        if (SUCCEEDED(settings.As(&privacy))) {
            privacy->put_IsPasswordAutosaveEnabled(FALSE);
            privacy->put_IsGeneralAutofillEnabled(FALSE);
        }
        ComPtr<ICoreWebView2Controller2> dark;
        if (SUCCEEDED(controller.As(&dark))) dark->put_DefaultBackgroundColor({255,16,18,20});
        ComPtr<ICoreWebView2Controller4> safe;
        if (SUCCEEDED(controller.As(&safe))) safe->put_AllowExternalDrop(FALSE);
        EventRegistrationToken token{};
        require(web->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL));
        require(web->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                try { return resource(args); } catch (...) { fail(12); return E_FAIL; }
            }).Get(), &token));
        require(web->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                Text url;
                if (navigated || FAILED(args->get_Uri(&url.value)) || url.view() != home)
                    return args->put_Cancel(TRUE);
                navigated = true;
                return S_OK;
            }).Get(), &token));
        require(web->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                args->put_Handled(TRUE);
                Text url;
                BOOL user = FALSE;
                if (!test && SUCCEEDED(args->get_IsUserInitiated(&user)) && user &&
                    SUCCEEDED(args->get_Uri(&url.value)) && url.view() == source) {
                    ShellExecuteW(hwnd, L"open", source, nullptr, nullptr, SW_SHOWNORMAL);
                }
                return S_OK;
            }).Get(), &token));
        require(web->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>(
            [](auto*, auto* args) -> HRESULT { return args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY); }
            ).Get(), &token));
        require(web->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                Text url, data;
                if (closing || FAILED(args->get_Source(&url.value)) || url.view() != home) return S_OK;
                if (test && SUCCEEDED(args->TryGetWebMessageAsString(&data.value))) {
                    const auto tag = data.view();
                    if (tag.starts_with(L"self-test-") && tag.size() == 11) {
                        const int code = tag.back() - L'0';
                        finish(code == 0 ? 0 : 20 + code);
                    }
                    return S_OK;
                }
                Text json;
                if (SUCCEEDED(args->get_WebMessageAsJson(&json.value))) bridge.request(json.view());
                return S_OK;
            }).Get(), &token));
        require(web->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                if (loaded || closing) return S_OK;
                BOOL ok = FALSE;
                if (FAILED(args->get_IsSuccess(&ok)) || !ok) { fail(13); return S_OK; }
                loaded = true;
                if (test) return web->ExecuteScript(smoke, nullptr);
                return S_OK;
            }).Get(), &token));
        require(web->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
            [this](auto*, auto*) -> HRESULT { fail(14); return S_OK; }
            ).Get(), &token));
        require(controller->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                UINT key{};
                COREWEBVIEW2_KEY_EVENT_KIND kind{};
                args->get_VirtualKey(&key);
                args->get_KeyEventKind(&kind);
                if (kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && isStopKey(key) && bridge.active()) {
                    bridge.stop();
                    args->put_Handled(TRUE);
                }
                return S_OK;
            }).Get(), &token));
        resize();
        controller->put_IsVisible(TRUE);
        require(web->Navigate(home));
    }

public:
    HWND hwnd{};
    const bool test;
    int exitCode = 0;
    explicit Desktop(bool isolated) : bridge([this](const wchar_t* message) {
        if (web && !closing && FAILED(web->PostWebMessageAsJson(message))) fail(15);
    }, isolated), test(isolated) {}

    void begin() {
        SetTimer(hwnd, 1, 35, nullptr);
        profile = storage(test);
        require(CreateCoreWebView2EnvironmentWithOptions(nullptr, profile.c_str(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT status, ICoreWebView2Environment* value) -> HRESULT {
                if (closing) return S_OK;
                if (FAILED(status) || !value) { fail(10); return S_OK; }
                environment = value;
                const auto result = environment->CreateCoreWebView2Controller(hwnd,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                    [this](HRESULT hr, ICoreWebView2Controller* view) -> HRESULT {
                        if (closing) return S_OK;
                        if (FAILED(hr) || !view) { fail(11); return S_OK; }
                        controller = view;
                        try { attach(); } catch (...) { fail(12); }
                        return S_OK;
                    }).Get());
                if (FAILED(result)) fail(11);
                return S_OK;
            }).Get()));
    }
    void resize() {
        if (!controller || !hwnd) return;
        RECT area{};
        GetClientRect(hwnd, &area);
        controller->put_Bounds(area);
    }
    void poll() {
        if (closing) return;
        if ((!loaded || test) && GetTickCount64() - started > 35000) { fail(16); return; }
        try { bridge.poll(); } catch (...) { fail(15); }
    }
    void stop() { bridge.stop(); }
    void focus() {
        if (!test && controller) controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
    void finish(int code) {
        if (closing) return;
        closing = true;
        exitCode = code;
        bridge.stop();
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    void fail(int code) { finish(code); }
    void destroy() {
        closing = true;
        KillTimer(hwnd, 1);
        bridge.stop();
        if (controller) controller->Close();
        web.Reset();
        controller.Reset();
        environment.Reset();
        if (!test && exitCode) MessageBoxW(hwnd,
            L"音频引擎已停止。请检查 Microsoft Edge WebView2 运行时并重启织声台。\n"
            L"Audio stopped. Check the Microsoft Edge WebView2 Runtime and restart FaderWeave.",
            title, MB_ICONERROR | MB_OK);
    }
};

LRESULT CALLBACK window(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    auto* app = reinterpret_cast<Desktop*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        app = static_cast<Desktop*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        app->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(hwnd, msg, w, l);
    switch (msg) {
    case WM_SIZE: app->resize(); return 0;
    case WM_SETFOCUS: app->focus(); return 0;
    case WM_KEYDOWN: if (isStopKey(w)) { app->stop(); return 0; } break;
    case WM_TIMER: app->poll(); return 0;
    case WM_DPICHANGED: {
        auto* r = reinterpret_cast<RECT*>(l);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right-r->left, r->bottom-r->top, SWP_NOACTIVATE | SWP_NOZORDER);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        const auto dpi = GetDpiForWindow(hwnd);
        auto* size = reinterpret_cast<MINMAXINFO*>(l);
        size->ptMinTrackSize = { MulDiv(800, dpi, 96), MulDiv(560, dpi, 96) };
        return 0;
    }
    case WM_POWERBROADCAST: if (w == PBT_APMSUSPEND) app->stop(); break;
    case WM_QUERYENDSESSION: app->stop(); return TRUE;
    case WM_CLOSE: app->destroy(); DestroyWindow(hwnd); return 0;
    case WM_DESTROY: PostQuitMessage(app->exitCode); return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

int run(HINSTANCE instance, bool test, int show) {
    fw::Handle unique;
    if (!test) {
        unique = fw::Handle(CreateMutexW(nullptr, FALSE, L"Local\\FaderWeave.Windows.Studio.1"));
        if (!unique.get()) return 3;
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (HWND other = FindWindowW(className, title)) {
                if (IsIconic(other)) ShowWindow(other, SW_RESTORE);
                SetForegroundWindow(other);
            }
            return 0;
        }
    }
    Desktop app(test);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = window;
    wc.lpszClassName = test ? L"FaderWeave.Tests" : className;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(16,18,20));
    if (!RegisterClassW(&wc)) return 4;
    RECT area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    const int scale = GetDpiForSystem();
    const int width = test ? 1440 : std::min<int>(area.right-area.left, MulDiv(1480, scale, 96));
    const int height = test ? 960 : std::min<int>(area.bottom-area.top, MulDiv(940, scale, 96));
    auto hwnd = CreateWindowExW(0, wc.lpszClassName, title, WS_OVERLAPPEDWINDOW,
        (area.left+area.right-width)/2, (area.top+area.bottom-height)/2,
        width, height, nullptr, nullptr, instance, &app);
    if (!hwnd) return 5;
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    if (!test) ShowWindow(hwnd, show);
    try { app.begin(); } catch (...) { app.fail(10); }
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return app.exitCode;
}
} // namespace fw::desktop

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR arguments, int show) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool test = std::wstring_view(arguments) == L"--self-test";
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        const auto result = fw::desktop::run(instance, test, show);
        winrt::uninit_apartment();
        return result;
    } catch (...) { return 1; }
}
