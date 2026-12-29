// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "true_peak.hpp"
#include <optional>

namespace fw {

// One aggregate every 100 ms of rendered stereo. Peaks hold until reset.
// Empty fields mean silence, a closed loudness gate or a window still filling.
struct ProgrammeReading {
    unsigned epoch = 0;
    std::uint64_t ticks = 0;
    bool incomplete = false;
    std::optional<double> sample, truePeak, momentary, shortTerm, integrated;
};

// Owned by the interview probe only. No sample storage beyond the FIR history.
// Replace the instance to reset all filter, gate, peak and continuity state.
class ProgrammeMeter {
    struct Filter {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        double weight(double sample) noexcept;
    } left, right;
    struct Energy {
        double sum = 0;
        std::uint64_t count = 0;
        void add(double value) noexcept { sum += value; ++count; }
    } accepted;
    // A 0.01 LU index for the relative gate. Store real energies in each bin.
    std::array<Energy, 8001> bins{};
    std::array<double, 30> powers{};
    TruePeakDetector detector;
    unsigned filled = 0;
    double power = 0;
    float sample = 0, interpolated = 0;
    std::optional<std::uint64_t> expected;
    ProgrammeReading result;
    void peaks(Frame frame) noexcept;
    void publish() noexcept;
public:
    static constexpr unsigned bus = 1; // Interview A2, after the sample limiter.
    explicit ProgrammeMeter(unsigned epoch) noexcept;
    void consume(std::span<const Frame> frames, std::uint64_t offset) noexcept;
    void gap() noexcept;
    // Offline clips only. Drain the interpolator without extending loudness windows.
    std::optional<double> finishPeak() noexcept;
    const ProgrammeReading& reading() const noexcept { return result; }
};

} // namespace fw
