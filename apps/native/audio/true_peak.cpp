// SPDX-License-Identifier: AGPL-3.0-only
#include "true_peak.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#if defined(_M_X64) || defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace fw {
TruePeakDetector::TruePeakDetector() noexcept {
    // Prepare once on construction, outside the sample loop. The fourth lane
    // is padding. Each tap carries all three normalized fractional delays.
    static_assert(rate==48000);
    static const Kernels table = [] {
        Kernels values{};
        constexpr double pi = std::numbers::pi;
        for (unsigned phase = 0; phase < 3; ++phase) {
            double sum = 0;
            for (unsigned i = 0; i < taps; ++i) {
                const double x = i - (15.0 + (phase + 1) * 0.25);
                const double w = pi * x / 16;
                const double weight = (0.42 + 0.5 * std::cos(w) + 0.08 * std::cos(2 * w)) *
                    std::sin(pi * x) / (pi * x);
                sum += weight;
                values[i][phase] = static_cast<float>(weight);
            }
            for (auto& row : values) row[phase] = static_cast<float>(row[phase] / sum);
        }
        return values;
    }();
    kernels = &table;
}

float TruePeakDetector::push(Frame frame) noexcept {
    // Mirror the delay line to avoid wrapping inside the dot products.
    delay[head] = delay[head + taps] = frame;
    head = (head+1) % taps;
    const Frame* window = delay.data()+head;
    float left[4]{}, right[4]{};
#if defined(_M_X64) || defined(__SSE__)
    // Vectorize across phases so each sum retains the scalar tap order.
    auto l = _mm_setzero_ps(), r = _mm_setzero_ps();
    for (unsigned i = 0; i < taps; ++i) {
        const auto weights = _mm_loadu_ps((*kernels)[i].data());
        l = _mm_add_ps(l,_mm_mul_ps(_mm_set1_ps(window[i].l),weights));
        r = _mm_add_ps(r,_mm_mul_ps(_mm_set1_ps(window[i].r),weights));
    }
    _mm_storeu_ps(left,l);
    _mm_storeu_ps(right,r);
#else
    for (unsigned i = 0; i < taps; ++i)
        for (unsigned phase = 0; phase < 3; ++phase) {
            left[phase] += window[i].l * (*kernels)[i][phase];
            right[phase] += window[i].r * (*kernels)[i][phase];
        }
#endif
    float peak = std::max(std::abs(frame.l),std::abs(frame.r));
    for (unsigned phase = 0; phase < 3; ++phase)
        peak = std::max(peak,std::max(std::abs(left[phase]),std::abs(right[phase])));
    return peak;
}

void ProgrammeLimiter::reset() noexcept {
    detector.reset();
    history = {};
    maxima = {};
    cursor = group = used = 0;
    gain = minimum = 1;
    peak = 0;
}

void ProgrammeLimiter::enable(bool next) noexcept {
    if (next == enabled) return;
    enabled = next;
    reset();
}

void ProgrammeLimiter::process(std::span<Frame> frames, bool audible) noexcept {
    if (!audible) {
        reset(); // Do not let queued samples survive a hard mute.
        std::fill(frames.begin(),frames.end(),Frame{});
        return;
    }
    if (!enabled) return;

    constexpr float target = 0.86099375f; // -1.30 dBTP, allowing for gain changes inside the FIR.
    constexpr unsigned attack = rate / 250; // 4 ms to traverse the entire gain range.
    constexpr float recovery = 1.f / (rate / 10); // 100 ms for full recovery.
    static_assert(attack + TruePeakDetector::taps <= latency);
    static_assert((std::tuple_size_v<decltype(maxima)>-1)*bucket >= latency);
    for (auto& frame : frames) {
        if (!std::isfinite(frame.l) || !std::isfinite(frame.r)) {
            reset();
            frame = {};
            continue;
        }
        const float level = detector.push(frame);
        peak = std::max(peak,level);
        maxima[group] = std::max(maxima[group],level);
        const float ahead = *std::max_element(maxima.begin(),maxima.end());
        const float wanted = ahead > target ? target/ahead : 1.f;
        // Each gain step is bounded even at a bucket boundary. Never raise
        // either channel independently or boost a quiet signal.
        gain = std::clamp(wanted,gain - 1.f/attack,gain + recovery);
        minimum = std::min(minimum,gain);
        const Frame out = history[cursor];
        history[cursor] = frame;
        frame = {out.l*gain,out.r*gain};
        if (++cursor == latency) cursor = 0;
        if (++used == bucket) {
            used = 0;
            if (++group == maxima.size()) group = 0;
            maxima[group] = 0;
        }
    }
}
} // namespace fw
