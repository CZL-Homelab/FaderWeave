// SPDX-License-Identifier: AGPL-3.0-only
#include "devices.hpp"
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <bcrypt.h>
#include <memory>
#include <map>
#include <set>

namespace fw {
ComPtr<IMMDeviceEnumerator> enumerator() {
    ComPtr<IMMDeviceEnumerator> result;
    require(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&result)));
    return result;
}

namespace {
std::wstring fingerprint(const std::wstring& id) {
    // Correlate selections across launches without placing device paths in WebView storage.
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) throw E_FAIL;
    BYTE digest[32]{};
    const auto status = BCryptHash(algorithm, nullptr, 0,
        reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(id.data())),
        static_cast<ULONG>(id.size() * sizeof(wchar_t)), digest, sizeof(digest));
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status < 0) throw E_FAIL;
    std::wstring text;
    constexpr wchar_t hex[] = L"0123456789abcdef";
    for (const auto byte : digest) { text += hex[byte >> 4]; text += hex[byte & 15]; }
    return text;
}

std::uint64_t creation(HANDLE process) {
    FILETIME start{}, finish{}, kernel{}, user{};
    if (!GetProcessTimes(process, &start, &finish, &kernel, &user)) return 0;
    return (std::uint64_t(start.dwHighDateTime) << 32) | start.dwLowDateTime;
}

Handle applicationHandle(DWORD pid) {
    return Handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
}

void applicationStreams(IMMDevice* endpoint, Catalog& list, std::set<DWORD>& seen) {
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> sessions;
    int count = 0;
    if (FAILED(endpoint->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager)) ||
        FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&count))) return;
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> session;
        ComPtr<IAudioSessionControl2> details;
        AudioSessionState state{};
        DWORD pid{};
        if (FAILED(sessions->GetSession(i, &session)) || FAILED(session->GetState(&state)) ||
            state == AudioSessionStateExpired || FAILED(session.As(&details)) ||
            details->IsSystemSoundsSession() == S_OK || details->GetProcessId(&pid) != S_OK ||
            !pid || pid == GetCurrentProcessId() || seen.contains(pid)) continue;
        const auto process = applicationHandle(pid);
        if (!process.get()) continue;
        const auto birth = creation(process.get());
        wchar_t path[1024]{};
        DWORD length = static_cast<DWORD>(std::size(path));
        if (!birth || !QueryFullProcessImageNameW(process.get(), 0, path, &length)) continue;
        const std::wstring file(path, length);
        const std::wstring app = file.substr(file.find_last_of(L"\\/") + 1);
        if (_wcsicmp(app.c_str(), L"FaderWeave.exe") == 0) continue;
        seen.insert(pid);
        list.push_back({ Kind::app, L"a:" + std::to_wstring(pid) + L":" + std::to_wstring(birth),
            app + L"  ·  PID " + std::to_wstring(pid), {}, pid, birth });
    }
}

void addEndpoint(IMMDevice* device, EDataFlow flow, Catalog& list, std::set<DWORD>& seen) {
    LPWSTR raw = nullptr;
    require(device->GetId(&raw));
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> cleanup(raw, CoTaskMemFree);
    const std::wstring id(raw);
    auto key = fingerprint(id);
    ComPtr<IPropertyStore> properties;
    require(device->OpenPropertyStore(STGM_READ, &properties));
    PROPVARIANT name{};
    require(properties->GetValue(PKEY_Device_FriendlyName, &name));
    std::wstring title = name.vt == VT_LPWSTR && name.pwszVal ? name.pwszVal : L"";
    PropVariantClear(&name);
    if (title.empty()) return;
    if (flow == eCapture) {
        list.push_back({Kind::input, L"i:" + key, title, id});
    } else {
        list.push_back({Kind::output, L"o:" + key, title, id});
        list.push_back({Kind::loopback, L"l:" + key, title, id});
        applicationStreams(device, list, seen);
    }
}
} // namespace

Catalog enumerateDevices() {
    auto devices = enumerator();
    Catalog list;
    std::set<DWORD> seen;
    for (const auto flow : { eCapture, eRender }) {
        ComPtr<IMMDeviceCollection> endpoints;
        require(devices->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &endpoints));
        UINT count = 0;
        require(endpoints->GetCount(&count));
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> device;
            if (SUCCEEDED(endpoints->Item(i, &device))) {
                try { addEndpoint(device.Get(), flow, list, seen); }
                catch (HRESULT) { /* Endpoint disappeared during enumeration. */ }
            }
        }
    }
    std::map<std::pair<Kind,std::wstring>, unsigned> duplicates;
    for (const auto& item : list) ++duplicates[{item.kind, item.title}];
    for (auto& item : list) {
        if (item.kind == Kind::app) continue;
        // Keep identical friendly names distinguishable without showing an endpoint path.
        if (duplicates[{item.kind, item.title}] > 1) item.title += L"  ·  " + item.key.substr(2, 6);
    }
    return list;
}

Handle openApplication(const Device& app) {
    auto process = applicationHandle(app.pid);
    if (!process.get() || !app.birth || app.pid == GetCurrentProcessId() ||
        creation(process.get()) != app.birth || WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT) {
        throw Fault::process;
    }
    return process;
}
} // namespace fw
