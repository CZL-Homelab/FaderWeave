// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"

namespace fw {
Catalog scanDevices() {
    require(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    struct ComScope { ~ComScope() { CoUninitialize(); } } scope;
    return enumerateDevices();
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
