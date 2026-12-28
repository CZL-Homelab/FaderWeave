// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "line.hpp"
#include <chrono>

namespace fw {

// Everything the backend needs from macOS. Tests replace it with simulated
// devices, because Core Audio has no private server to test against.
struct Endpoint {
    std::wstring uid, name;
    bool input = false, output = false;
};
struct Program {
    std::uint32_t pid = 0;
    std::uint64_t birth = 0; // Start time. Tells a reused process ID apart.
    std::wstring name;
};

// One direction of one open device. After destruction, no callback touches the
// mix. A late one can only reach a line that the worker has already dropped.
class Port {
public:
    virtual ~Port() = default;
    virtual Layout layout() const = 0;
    virtual void start() = 0;
};

// Both only move forward. The second stops while the computer sleeps, so waking
// up does not look like a stalled device.
struct Moment { std::chrono::milliseconds elapsed{0}, awake{0}; };

class Hal {
public:
    virtual ~Hal() = default;
    virtual Moment now() const noexcept;
    virtual std::vector<Endpoint> endpoints() = 0;
    virtual std::vector<Program> programs() = 0; // Programs that are playing now.
    // Open exactly this device or throw. Never start it, change its settings or
    // ask for permission here.
    virtual std::unique_ptr<Port> open(const Device& device, std::shared_ptr<Line> line) = 0;
};
Hal& systemHal();
} // namespace fw
