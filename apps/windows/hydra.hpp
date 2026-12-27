// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/devices.hpp"
#include <deque>

namespace fw {

// Typed one-way observer. The user interface cannot send raw frames, URLs or
// arbitrary commands. An access code is scoped to a single connection attempt.
struct Packet {
    enum class Type { text, binary, closed, changed, invalid };
    unsigned id;
    Type type;
    std::wstring text;
    std::vector<BYTE> bytes;
};

class Hydra {
    Handle cancel{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::thread worker;
    std::mutex mutex;
    std::deque<Packet> packets;
    std::size_t queued = 0;

    void observe(unsigned id, unsigned port, std::string code) noexcept;
    void push(Packet packet);

public:
    ~Hydra() { stop(); }
    void start(unsigned id, unsigned port, const std::wstring& code);
    void stop();
    std::deque<Packet> take();
};
} // namespace fw
