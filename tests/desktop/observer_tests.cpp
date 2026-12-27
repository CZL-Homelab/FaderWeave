// SPDX-License-Identifier: AGPL-3.0-only
#include "hydra.hpp"
#include <iostream>
#include <chrono>

int main() try {
    fw::Hydra client;
    unsigned port = 0;
    std::wstring code;
    if (!(std::wcin >> port >> code)) return 2;
    client.start(1, port, code);
    bool auth = false, state = false, meters = false;
    const auto timeout = GetTickCount64() + 9000;
    while (GetTickCount64() < timeout) {
        for (const auto& packet : client.take()) {
            if (packet.id != 1) return 3;
            if (packet.type == fw::Packet::Type::text) {
                if (packet.text.find(L"\"auth\"") != std::wstring::npos) auth = true;
                if (packet.text.find(L"\"state\"") != std::wstring::npos) state = true;
            } else if (packet.type == fw::Packet::Type::binary) {
                if (!packet.bytes.empty() && packet.bytes.front() == 1) meters = true;
            } else if (!(auth && state && meters)) {
                std::cerr << "Disconnected before snapshot & levels. Type " << static_cast<int>(packet.type) << '\n';
                return 4;
            }
        }
        if (auth && state && meters) {
            auto start = GetTickCount64();
            client.stop();
            if (GetTickCount64() - start > 1500) return 5;
            std::cout << "Desktop observer received auth, snapshot and meters. Cancelled pending read.\n";
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    return 6;
} catch (...) { return 7; }
