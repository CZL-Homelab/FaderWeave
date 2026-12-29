// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "interview.hpp"
#include "short_ir.hpp"
#include <memory>

namespace fw::audition {
// A local Interview draft. Only the first three sources are voices.
// Pre retains the reference send before the listener's B adjustment.
struct Room {
    std::array<int,3> sends{-15,-15,-15};
    unsigned delayMs = 20, decay = 50;
    bool pre = false;
    bool valid() const noexcept;
};

struct Echo {
    std::array<int,3> sends{-12,-12,-12};
    unsigned sameMs = 120, crossMs = 210, sameFeedback = 30, crossFeedback = 15;
    bool pre = false;
    bool valid() const noexcept;
};

struct EarlyRoom {
    std::array<int,3> sends{-15,-15,-15};
    bool pre = false;
};

struct WetReading {
    unsigned mask = 0;
    float peak = 0; // Linear sample peak on the wet return before the bus.
    bool truncated = false;
};

template<class Settings>
struct WetResult : WetReading { Settings settings; };

// Each private B return owns its sends, scratch and history. Room and echo
// use effect racks. Early reflections have a dedicated, opt-in FIR state.
class Ambience {
public:
    bool prepare(const Matrix& reference, Matrix& trial, unsigned listener, const Room& settings) noexcept;
    bool prepareEcho(const Matrix& reference, Matrix& trial, unsigned listener, const Echo& settings) noexcept;
    bool prepareEarly(const Matrix& reference, Matrix& trial, unsigned listener, const EarlyRoom& settings) noexcept;
    void invalidateResponse() noexcept;
    const WetReading& reading() const noexcept { return proof; }
    void beginMeasurement() noexcept { proof.peak = 0; }

private:
    friend class fw::Mixer;
    bool attach(const Matrix& reference, Matrix& trial, unsigned listener, const std::array<int,3>& sends,
                bool before, unsigned row, const fx::Draft* chain) noexcept;
    bool begin(const Matrix& mix, unsigned output, std::size_t count, fx::Engine& engine) noexcept;
    void resetSource(unsigned i, fx::Engine& engine) noexcept;
    void tap(unsigned i, std::span<const Frame> source) noexcept;
    bool finish(fx::Engine& engine, std::span<Frame> output) noexcept;

    std::array<Frame,period> sum{};
    std::array<Frame,3> expected{}, scales{};
    std::array<fx::Node,2> nodes{};
    unsigned destination = 0, size = 0, contributing = 0, rackRow = fx::bus, delayFrames = 0;
    bool pre = false;
    const fx::Engine* owner = nullptr; // Identity only, never dereferenced.
    std::unique_ptr<ShortConvolution> convolution;
    WetReading proof{};
    fx::Rack rack() const noexcept { return std::span(nodes).first(size); }
};
} // namespace fw::audition
