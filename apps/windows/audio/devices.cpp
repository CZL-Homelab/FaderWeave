// SPDX-License-Identifier: AGPL-3.0-only
#include <windows.h>
#include <initguid.h>
#include "devices.hpp"
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <bcrypt.h>
#include <memory>
#include <cstring>
#include <mmreg.h>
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

// The path stays on this stack. Pair its fingerprint with the file identity
// so a different executable at the same location cannot silently take over.
std::wstring imageIdentity(const std::wstring& path) {
    const auto raw = CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if (raw == INVALID_HANDLE_VALUE) return {};
    Handle file(raw);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.get(),&info) || !(info.nFileIndexHigh || info.nFileIndexLow)) return {};
    return fingerprint(path + L"|" + std::to_wstring(info.dwVolumeSerialNumber) + L"|" +
        std::to_wstring(info.nFileIndexHigh) + L"|" + std::to_wstring(info.nFileIndexLow) + L"|" +
        std::to_wstring(info.ftLastWriteTime.dwHighDateTime) + L"|" + std::to_wstring(info.ftLastWriteTime.dwLowDateTime));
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
            app + L"  ·  PID " + std::to_wstring(pid), imageIdentity(file), pid, birth });
    }
}

std::wstring defaultEndpoint(IMMDeviceEnumerator* devices, EDataFlow flow) {
    ComPtr<IMMDevice> device;
    LPWSTR raw = nullptr;
    if (FAILED(devices->GetDefaultAudioEndpoint(flow, eMultimedia, &device)) ||
        FAILED(device->GetId(&raw))) return {};
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> cleanup(raw, CoTaskMemFree);
    return raw;
}

void addEndpoint(IMMDevice* device, EDataFlow flow, Catalog& list, std::set<DWORD>& seen,
                 const std::wstring& preferred) {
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
    // Read shared-mode format metadata only. Never activate an audio client to browse.
    Device item{flow == eCapture ? Kind::input : Kind::output,
                (flow == eCapture ? L"i:" : L"o:") + key, title, id};
    item.preferred = id == preferred;
    PROPVARIANT format{};
    if (SUCCEEDED(properties->GetValue(PKEY_AudioEngine_DeviceFormat, &format)) &&
        format.vt == VT_BLOB && format.blob.pBlobData && format.blob.cbSize >= sizeof(WAVEFORMATEX)) {
        WAVEFORMATEX info{};
        std::memcpy(&info, format.blob.pBlobData, sizeof(info));
        if (info.nSamplesPerSec && info.nChannels) {
            item.hz = info.nSamplesPerSec;
            item.channels = info.nChannels;
        }
    }
    PropVariantClear(&format);
    list.push_back(item);
    if (flow == eRender) {
        item.kind = Kind::loopback;
        item.key[0] = L'l';
        list.push_back(item);
        applicationStreams(device, list, seen);
    }
}
} // namespace

Catalog enumerateDevices() {
    auto devices = enumerator();
    Catalog list;
    std::set<DWORD> seen;
    for (const auto flow : { eCapture, eRender }) {
        const auto preferred = defaultEndpoint(devices.Get(),flow);
        ComPtr<IMMDeviceCollection> endpoints;
        require(devices->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &endpoints));
        UINT count = 0;
        require(endpoints->GetCount(&count));
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> device;
            if (SUCCEEDED(endpoints->Item(i, &device))) {
                try { addEndpoint(device.Get(), flow, list, seen, preferred); }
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
