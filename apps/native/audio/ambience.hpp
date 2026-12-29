// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "interview.hpp"

namespace fw::audition {
// A local Interview draft. Only the first three sources are voices.
// Pre retains the reference send before the listener's B adjustment.
struct Room {
    std::array<int,3> sends{-15,-15,-15};
    unsigned delayMs = 20, decay = 50;
    bool pre = false;
    bool valid() const noexcept;
};

struct RoomReading {
    Room settings{};
    unsigned mask = 0;
    float peak = 0; // Linear sample peak on the wet return before the bus.
    bool truncated = false;
};

// One private B pass. Reuse its engine and reserve one unaddressable rack
// per listener in the four unused columns of the fixed Interview layout.
class Ambience {
public:
    bool prepare(const Matrix& reference, Matrix& trial, unsigned listener, const Room& settings) noexcept;
    const RoomReading& reading() const noexcept { return proof; }
    void beginMeasurement() noexcept { proof.peak = 0; }

private:
    friend class fw::Mixer;
    bool begin(const Matrix& mix, unsigned output, std::size_t count, fx::Engine& engine) noexcept;
    void resetSource(unsigned i, fx::Engine& engine) noexcept;
    void tap(unsigned i, std::span<const Frame> source) noexcept;
    void finish(fx::Engine& engine, std::span<Frame> output) noexcept;

    std::array<Frame,period> sum{};
    std::array<Frame,3> expected{}, scales{};
    std::array<fx::Node,2> nodes{};
    unsigned destination = 0, size = 0, contributing = 0;
    const fx::Engine* owner = nullptr; // Identity only, never dereferenced.
    RoomReading proof{};
    fx::Rack rack() const noexcept { return std::span(nodes).first(size); }
};
} // namespace fw::audition
