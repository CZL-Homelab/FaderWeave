// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/session.hpp"
#include <windows.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <utility>

namespace fw {

using Microsoft::WRL::ComPtr;

class Handle {
    HANDLE value = nullptr;
public:
    Handle() = default;
    explicit Handle(HANDLE raw) : value(raw) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    Handle& operator=(Handle&& other) noexcept { std::swap(value, other.value); return *this; }
    HANDLE get() const noexcept { return value; }
    ~Handle() { if (value) CloseHandle(value); }
};

inline void require(HRESULT hr) { if (FAILED(hr)) throw hr; }
ComPtr<IMMDeviceEnumerator> enumerator();
Handle openApplication(const Device& app);
Catalog enumerateDevices();
std::unique_ptr<Backend> createWasapi();
} // namespace fw
