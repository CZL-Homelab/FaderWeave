// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"
#include "tray.hpp"
#include "pad.hpp"
#include "remote.hpp"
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
constexpr wchar_t padHome[] = L"https://studio.faderweave.invalid/apps/studio/deck.html";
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
    // Load a real parallel program through the desktop bridge. Operate only
    // the disposable, muted probe and wait for the bus to re-prime.
    click('workflow');
    await wait(() => find('#wf-preset'));
    for (const id of ['podcast','sixband','stage','echo','room']) {
      find('#wf-preset').value=id;
      find('[data-wf="preset"]').click();
      await new Promise(resolve => setTimeout(resolve,60));
      if (!find('#workflow[open]') || !find('[data-wf-node="n2"]')) throw Error();
    }
    find('#wf-preset').value='parallel';
    find('[data-wf="preset"]').click();
    await wait(() => find('[data-wf-node="n3"]'));
    // An isolated host denies the recorder before showing a save dialog.
    find('#wf-scope').value='bus.A1';
    find('#wf-scope').dispatchEvent(new Event('change',{bubbles:true}));
    find('[data-wf=recorder]').click();
    find('[data-wf=rec-start]').click();
    await wait(() => find('.take-status[data-phase=failed]'));
    find('.wf-foot .take-status button').click();
    find('[data-wf="close"]').click();
    await new Promise(resolve => setTimeout(resolve,300));
    await wait(() => find('[data-action="stop-engine"]') &&
      parseFloat(find('[data-meter="bus.A2"] i')?.style.getPropertyValue('--extent'))>0);
    step=3;
    find('.strip[data-id="in1"] .mute').click();
    click('graph');
    await wait(() => find('[data-node="in1"] .node-flag') && find('.wire.gated'));
    step=4;
    click('stop-engine');
    await wait(() => find('[data-action="probe"]'));
    // Drive a second hidden WebView through its real, restricted transport.
    click('rehearse');
    await wait(() => document.querySelectorAll('.node').length === 9 && find('#graph-link'));
    click('deck');
    await wait(() => find('[data-node="in2"] .node-flag'));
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
    const buttons = new DataTransfer();
    const defs = '<VBAudioVoicemeeterMacroButtonMap><MacroButtonConfiguration>' +
      '<MacroButton type="1" key="59" ctrl="1"><MB_OnRequest>Strip[7].Mute=1;</MB_OnRequest>' +
      '<MB_OffRequest>Strip[7].Mute=0;</MB_OffRequest></MacroButton></MacroButtonConfiguration></VBAudioVoicemeeterMacroButtonMap>';
    buttons.items.add(new File([defs], 'test.xml', {type:'application/xml'}));
    const picker = find('#vm-buttons');
    picker.files = buttons.files;
    picker.dispatchEvent(new Event('change',{bubbles:true}));
    await wait(() => find('[data-global-key]'));
    find('[data-global-key]').click();
    step=6;
    click('apply-import');
    await wait(() => document.querySelectorAll('.strip').length === 16);
    step=7;
    click('probe');
    const extent = id => parseFloat(find('[data-meter="' + id + '"] i')?.style.getPropertyValue('--extent'));
    await wait(() => find('[data-action="stop-engine"]') && document.querySelectorAll('.strip').length === 16 &&
      extent('in8') > 0 && extent('bus.B3') > 0 && extent('bus.A1') === 0);
    step=8;
    // Simulate the tray command while the WebView is hidden. No system
    // shortcut, notification icon or real audio endpoint exists in this test.
    await wait(() => find('#alerts .warning[data-action="macros"]'));
    window.chrome.webview.postMessage('test-tray-toggle');
    await wait(() => find('.strip[data-id="in8"] .mute[aria-pressed="true"]') &&
      extent('in8') > 0 && extent('bus.B3') === 0);
    step=9;
    click('stop-engine');
    await wait(() => find('[data-action="probe"]') && document.querySelectorAll('.strip').length === 16);
    window.chrome.webview.postMessage('self-test-0');
  } catch {
    window.chrome.webview.postMessage('self-test-' + step);
  }
})();
)JS";

// Only --self-test-remote-stdio runs these actions, in an isolated profile
// with the probe as the sole permitted audio source.
constexpr wchar_t remoteSmoke[] = LR"JS(
(async () => {
  const find = selector => document.querySelector(selector);
  const wait = async (condition, timeout = 8000) => {
    const end = performance.now() + timeout;
    while (!condition()) {
      if (performance.now() > end) throw Error();
      await new Promise(resolve => setTimeout(resolve,50));
    }
  };
  const action = name => find('[data-action="' + name + '"]:enabled');
  let step = 1;
  try {
    await wait(() => action('rehearse'));
    action('rehearse').click();
    step = 2;
    await wait(() => document.querySelectorAll('.node').length === 9 && find('#alerts .trial') && action('remote'));
    action('remote').click();
    step = 3;
    await wait(() => action('remote-start'));
    action('remote-start').click();
    step = 4;
    await wait(() => find('[data-grant="in2"]:enabled'));
    find('[data-grant="in2"]').click();
    step = 5;
    await wait(() => action('remote-approve'));
    action('remote-approve').click();
    step = 6;
    await wait(() => find('[data-node="in2"] .node-flag'),28000);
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
    Tray tray;
    Pad pad;
    Remote remote;
    const bool companion;
    bool listening = false, connected = false, watching = false;
    UINT interval = 0;
    bool hidden = false, reduced = false;
    bool testingPad = false;
    bool navigated = false, loaded = false, closing = false;
    std::wstring profile;

    void refresh() {
        if (closing) return;
        // Let the runtime trim an idle hidden view, never suspend active controls.
        const bool trim = hidden && !bridge.timer(false);
        if (web && trim != reduced) {
            ComPtr<ICoreWebView2_19> memory;
            if (SUCCEEDED(web.As(&memory))) memory->put_MemoryUsageTargetLevel(trim ?
                COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW : COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
            reduced = trim;
        }
        tray.update(bridge.running(),bridge.probing(),bridge.chinese(),bridge.registered(),
            bridge.conflicts(),bridge.muted(),bridge.recording());
        auto next = bridge.timer(hidden);
        if (next == 250 && (pad.visible() || watching)) next = 125;
        if (next == interval) return;
        if (interval) KillTimer(hwnd,1);
        interval = next;
        if (interval && !SetTimer(hwnd,1,interval,nullptr)) fail(16);
    }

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

    void prepare(ComPtr<ICoreWebView2Controller> view,ComPtr<ICoreWebView2> page,bool auxiliary) {
        ComPtr<ICoreWebView2Settings> settings;
        require(page->get_Settings(&settings));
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
        if (SUCCEEDED(view.As(&dark))) dark->put_DefaultBackgroundColor({255,16,18,20});
        ComPtr<ICoreWebView2Controller4> safe;
        if (SUCCEEDED(view.As(&safe))) safe->put_AllowExternalDrop(FALSE);
        EventRegistrationToken token{};
        require(page->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL));
        require(page->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
            [this,auxiliary](auto*, auto* args) -> HRESULT {
                try { return resource(args); } catch (...) { if (auxiliary) pad.dismiss(); else fail(12); return E_FAIL; }
            }).Get(), &token));
        require(page->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [this,auxiliary](auto*, auto* args) -> HRESULT {
                args->put_Handled(TRUE);
                Text url;
                BOOL user = FALSE;
                if (!auxiliary && !test && SUCCEEDED(args->get_IsUserInitiated(&user)) && user &&
                    SUCCEEDED(args->get_Uri(&url.value)) && url.view() == source) {
                    ShellExecuteW(hwnd, L"open", source, nullptr, nullptr, SW_SHOWNORMAL);
                }
                return S_OK;
            }).Get(), &token));
        require(page->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>(
            [](auto*, auto* args) -> HRESULT { return args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY); }
            ).Get(), &token));
        require(view->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                UINT key{};
                COREWEBVIEW2_KEY_EVENT_KIND kind{};
                args->get_VirtualKey(&key);
                args->get_KeyEventKind(&kind);
                COREWEBVIEW2_PHYSICAL_KEY_STATUS status{};
                args->get_PhysicalKeyStatus(&status);
                if (kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && !status.WasKeyDown &&
                    isStopKey(key) && bridge.active()) {
                    stop();
                    args->put_Handled(TRUE);
                }
                return S_OK;
            }).Get(), &token));
    }

    void forward(std::wstring_view content) {
        if (!web || closing) return;
        try {
            std::wstring message = L"control:";
            message += content;
            if (FAILED(web->PostWebMessageAsString(message.c_str()))) pad.dismiss();
        } catch (...) { pad.dismiss(); }
    }

    void showPad() {
        pad.open(environment.Get(),test,[this](auto* view,auto* page) {
            prepare(view,page,true);
            EventRegistrationToken token{};
            require(page->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
                [first = true](auto*, auto* args) mutable -> HRESULT {
                    Text url;
                    if (!first || FAILED(args->get_Uri(&url.value)) || url.view() != padHome)
                        return args->put_Cancel(TRUE);
                    first = false;
                    return S_OK;
                }).Get(),&token));
            // This page never calls Bridge::request. The owner validates
            // small, revision-bound control requests against the live mix.
            require(page->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                [this](auto*,auto* args) -> HRESULT {
                    Text url, data;
                    if (closing || !pad.visible() || FAILED(args->get_Source(&url.value)) ||
                        url.view() != padHome || FAILED(args->TryGetWebMessageAsString(&data.value))) return S_OK;
                    const auto text = data.view();
                    if (test && text == L"ready" && bridge.probing() && !hidden) {
                        testingPad = true;
                        background(true);
                    }
                    if (text == L"ready" || (bridge.running() && text.starts_with(L"{") && text.size() <= 256))
                        forward(text);
                    refresh();
                    return S_OK;
                }).Get(),&token));
            require(page->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
                [this](auto*, auto*) -> HRESULT { pad.dismiss(); return S_OK; }
                ).Get(),&token));
            require(page->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
                [this](auto* sender, auto* args) -> HRESULT {
                    BOOL ok = FALSE;
                    if (FAILED(args->get_IsSuccess(&ok)) || !ok) { pad.dismiss(); return S_OK; }
                    if (test) return sender->ExecuteScript(LR"JS(
                        const timer=setInterval(()=>{
                          const target=document.querySelector('[data-id="in2"] [data-cmd="mute"]');
                          if (target && document.body.dataset.mode==='probe') {
                            clearInterval(timer);
                            target.click();
                          }
                        },50);
                    )JS",nullptr);
                    return S_OK;
                }).Get(),&token));
            require(page->Navigate(padHome));
        },[this](bool active) {
            forward(active ? L"ready" : L"off");
            refresh();
        });
    }

    // Dynamic module loading and navigation completion can finish in either
    // order. Start once, after the main page has installed its listener.
    void connectRemote() {
        connected = remote.start(hwnd);
        if (!connected || FAILED(web->PostWebMessageAsString(L"remote:attached"))) {
            detach();
            if (test) fail(30);
            return;
        }
        if (test && FAILED(web->ExecuteScript(remoteSmoke,nullptr))) fail(31);
    }

    void attach() {
        require(controller->get_CoreWebView2(&web));
        prepare(controller,web,false);
        EventRegistrationToken token{};
        require(web->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                Text url;
                if (navigated || FAILED(args->get_Uri(&url.value)) || url.view() != home)
                    return args->put_Cancel(TRUE);
                navigated = true;
                return S_OK;
            }).Get(), &token));
        require(web->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                Text url, data;
                if (closing || FAILED(args->get_Source(&url.value)) || url.view() != home) return S_OK;
                if (SUCCEEDED(args->TryGetWebMessageAsString(&data.value))) {
                    const auto tag = data.view();
                    if (tag == L"remote-listening") {
                        if (companion && !listening) {
                            listening = true;
                            if (loaded) connectRemote();
                        }
                        return S_OK;
                    }
                    if (tag.starts_with(L"remote:")) {
                        if (connected) remote.send(tag.substr(7));
                        return S_OK;
                    }
                    if (tag == L"remote-watch:on" || tag == L"remote-watch:off") {
                        watching = connected && tag == L"remote-watch:on";
                        // Exercise background metering only in the isolated remote test.
                        if (test && companion && watching && bridge.probing()) background(true);
                        else refresh();
                        return S_OK;
                    }
                    if (tag == L"open-deck") {
                        try { showPad(); } catch (...) { pad.dismiss(); }
                        return S_OK;
                    }
                    if (tag.starts_with(L"deck:") && tag.size() <= 16384) {
                        pad.send(data.value+5);
                        return S_OK;
                    }
                    if (!test) return S_OK;
                    if (tag == L"test-tray-toggle" && bridge.probing() && bridge.muted() == 0) {
                        background(true);
                        try { bridge.trayToggle(); refresh(); } catch (...) { fail(28); }
                        return S_OK;
                    }
                    if (tag.starts_with(L"self-test-") && tag.size() == 11) {
                        const int code = tag.back() - L'0';
                        finish(code == 0 ? 0 : 20 + code);
                    }
                    return S_OK;
                }
                Text json;
                if (SUCCEEDED(args->get_WebMessageAsJson(&json.value))) {
                    bridge.request(json.view());
                    if (test && testingPad && json.view().find(LR"("action":"mix")") != std::wstring_view::npos) {
                        testingPad = false;
                        background(false);
                    }
                    if (test && hidden && bridge.muted() == 1) background(false);
                    refresh();
                }
                return S_OK;
            }).Get(), &token));
        require(web->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [this](auto*, auto* args) -> HRESULT {
                if (loaded || closing) return S_OK;
                BOOL ok = FALSE;
                if (FAILED(args->get_IsSuccess(&ok)) || !ok) { fail(13); return S_OK; }
                loaded = true;
                if (companion && listening) connectRemote();
                if (test) return companion ? S_OK : web->ExecuteScript(smoke, nullptr);
                KillTimer(hwnd,2);
                return S_OK;
            }).Get(), &token));
        require(web->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
            [this](auto*, auto*) -> HRESULT { fail(14); return S_OK; }
            ).Get(), &token));
        resize();
        controller->put_IsVisible(!hidden);
        require(web->Navigate(home));
    }

public:
    HWND hwnd{};
    const bool test;
    int exitCode = 0;
    Desktop(bool isolated, bool useRemote) : bridge([this](const wchar_t* message) {
        if (web && !closing && FAILED(web->PostWebMessageAsJson(message))) fail(15);
    }, isolated), companion(useRemote), test(isolated) {}

    bool prepareRemote() noexcept { return remote.prepare(); }
    void detach() {
        remote.close();
        connected = watching = false;
        if (web && !closing) web->PostWebMessageAsString(L"remote:detached");
        refresh();
    }
    void receiveRemote() {
        if (closing || !connected || !web) return;
        try {
            Remote::Messages batch;
            if (!remote.take(batch)) { detach(); return; }
            // Pipe messages go only to the fixed main page as strings.
            // They can never enter the native object request dispatcher.
            for (const auto& message : batch) {
                if (FAILED(web->PostWebMessageAsString(message.c_str()))) { detach(); return; }
            }
        } catch (...) { detach(); }
    }

    void begin() {
        bridge.attach(hwnd);
        if (!SetTimer(hwnd,2,test && companion ? 65000 : 35000,nullptr)) throw E_FAIL;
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
        try { bridge.poll(hidden && !pad.visible() && !watching); refresh(); } catch (...) { fail(15); }
    }
    void stop() { bridge.stop(); refresh(); }
    void background(bool value) {
        hidden = value;
        if (controller) controller->put_IsVisible(!value);
        refresh();
    }
    void size(WPARAM mode) {
        if (closing) return;
        if (!test && mode == SIZE_MINIMIZED) {
            // On shell failure leave the taskbar button available.
            background(true);
            if (tray.show(hwnd)) ShowWindow(hwnd,SW_HIDE);
        } else {
            if (hidden && !test) { tray.hide(); background(false); }
            resize();
        }
    }
    void restore(bool activate) {
        if (closing || test) return;
        tray.hide();
        background(false);
        ShowWindow(hwnd,activate ? SW_RESTORE : SW_SHOWNOACTIVATE);
        resize();
        if (activate) { SetForegroundWindow(hwnd); focus(); }
    }
    void shellRestart() {
        if (!closing && !test && !tray.restart()) restore(false);
    }
    void hotkey(WPARAM id, LPARAM packed) {
        if (closing || test) return;
        try { bridge.key(id,packed); refresh(); } catch (...) { fail(15); }
    }
    void trayEvent(WPARAM w, LPARAM l) {
        if (closing || test) return;
        switch (tray.event(w,l)) {
        case Tray::Command::restore: restore(true); break;
        case Tray::Command::stopRecording: bridge.stopRecording(); refresh(); break;
        case Tray::Command::stop: stop(); break;
        case Tray::Command::exit: finish(0); break;
        case Tray::Command::toggle:
            try { bridge.trayToggle(); refresh(); } catch (...) { fail(15); }
            break;
        case Tray::Command::none: break;
        }
    }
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
        bridge.stop();
        remote.close();
        KillTimer(hwnd, 1);
        KillTimer(hwnd, 2);
        tray.hide();
        pad.close();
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
    static const UINT restarted = RegisterWindowMessageW(L"TaskbarCreated");
    if (restarted && msg == restarted) { app->shellRestart(); return 0; }
    switch (msg) {
    case WM_SIZE: app->size(w); return 0;
    case WM_APP+71: app->restore(true); return 0;
    case Remote::wake: app->receiveRemote(); return 0;
    case Tray::callback: app->trayEvent(w,l); return 0;
    case WM_HOTKEY: app->hotkey(w,l); return 0;
    case WM_SETFOCUS: app->focus(); return 0;
    case WM_KEYDOWN: if (!(l & (1L << 30)) && isStopKey(w)) { app->stop(); return 0; } break;
    case WM_TIMER:
        if (w == 1) app->poll();
        else if (w == 2) app->fail(16);
        return 0;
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

int run(HINSTANCE instance, bool test, bool companion, int show) {
    fw::Handle unique;
    if (!test) {
        unique = fw::Handle(CreateMutexW(nullptr, FALSE, L"Local\\FaderWeave.Windows.Studio.1"));
        if (!unique.get()) return 3;
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (companion) return 6;
            if (HWND other = FindWindowW(className, title)) {
                DWORD process{};
                GetWindowThreadProcessId(other,&process);
                if (process) AllowSetForegroundWindow(process);
                PostMessageW(other,WM_APP+71,0,0);
            }
            return 0;
        }
    }
    Desktop app(test,companion);
    if (companion && !app.prepareRemote()) return 7;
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
    const std::wstring_view option(arguments);
    const bool remoteTest = option == L"--self-test-remote-stdio";
    const bool test = remoteTest || option == L"--self-test";
    const bool companion = remoteTest || option == L"--remote-stdio";
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        const auto result = fw::desktop::run(instance, test, companion, show);
        winrt::uninit_apartment();
        return result;
    } catch (...) { return 1; }
}
