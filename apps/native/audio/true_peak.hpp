// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "effects.hpp"

namespace fw {

// Four phases at 48 kHz. The original sample is one phase. The remaining
// three share the meter's 32-tap window, including its fractional delay.
class TruePeakDetector {
public:
    static constexpr unsigned taps = 32;
    TruePeakDetector() noexcept;
    float push(Frame sample) noexcept;
    void reset() noexcept { delay = {}; head = 0; }
private:
    using Kernels = std::array<std::array<float,4>,taps>;
    const Kernels* kernels;
    std::array<Frame,taps*2> delay{};
    unsigned head = 0;
};

// Optional, stereo-linked protection on an isolated, already sample-limited
// programme branch. All storage is fixed. No allocation or scan of prior blocks.
class ProgrammeLimiter {
public:
    static constexpr unsigned latency = rate / 200; // 5 ms including FIR detection.
    static constexpr double ceiling = -1.0; // dBTP estimate after remeasurement.
    void enable(bool next) noexcept;
    void reset() noexcept;
    void process(std::span<Frame> frames, bool audible = true) noexcept;
    unsigned delay() const noexcept { return enabled ? latency : 0; }
    float inputPeak() const noexcept { return peak; }
    float minimumGain() const noexcept { return minimum; }
private:
    static constexpr unsigned bucket = 32;
    TruePeakDetector detector;
    std::array<Frame,latency> history{};
    // Eight previous 32-frame groups plus the active one. A detected peak
    // remains visible until all contributing samples have left the delay.
    std::array<float,9> maxima{};
    unsigned cursor = 0, group = 0, used = 0;
    float gain = 1, minimum = 1, peak = 0;
    bool enabled = false;
};

} // namespace fw
