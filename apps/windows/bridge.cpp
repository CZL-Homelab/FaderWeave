// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"
#include <endpointvolume.h>

namespace fw {
Catalog scanDevices() {
    require(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    struct ComScope { ~ComScope() { CoUninitialize(); } } scope;
    return enumerateDevices();
}

Playback readPlayback(const std::wstring& endpoint) {
    try {
        require(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        struct Scope { ~Scope() { CoUninitialize(); } } scope;
        ComPtr<IMMDevice> device;
        require(enumerator()->GetDevice(endpoint.c_str(), &device));
        DWORD state{};
        require(device->GetState(&state));
        if (state != DEVICE_STATE_ACTIVE) return Playback::inactive;
        ComPtr<IAudioEndpointVolume> volume;
        require(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &volume));
        BOOL muted{};
        require(volume->GetMute(&muted));
        return muted ? Playback::muted : Playback::unmuted;
    } catch (HRESULT hr) {
        if (hr == E_ACCESSDENIED) return Playback::denied;
        if (hr == E_NOINTERFACE || hr == E_NOTIMPL) return Playback::unsupported;
        return Playback::unknown;
    }
}

void Bridge::observe(unsigned id, unsigned port, const std::wstring& code) {
    observer.start(id, port, code);
    observed = id;
}
void Bridge::endObserve() noexcept {
    observer.stop();
    observed = 0;
}
void Bridge::pollObserver() {
    constexpr const wchar_t* types[] = {L"text", L"binary", L"closed", L"changed", L"invalid"};
    for (const auto& packet : observer.take()) {
        if (packet.id != observed) continue;
        json::Value event;
        event.set(L"type", L"wire");
        event.set(L"id", packet.id);
        event.set(L"kind", types[static_cast<unsigned>(packet.type)]);
        if (packet.type == Packet::Type::text) event.set(L"data", packet.text);
        if (packet.type == Packet::Type::binary) {
            json::Value::Array bytes;
            for (const auto byte : packet.bytes) bytes.push_back(static_cast<unsigned>(byte));
            event.set(L"data", std::move(bytes));
        }
        publish(event.text().c_str());
    }
}
} // namespace fw
