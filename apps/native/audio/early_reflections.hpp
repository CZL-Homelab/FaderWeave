// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "effects.hpp"
#include <algorithm>

namespace fw::fx {
// Each stereo input has independent paths to the two output channels.
// The live graph accepts just this synthetic response, never a file or tap list.
struct Reflection {
    unsigned delay;
    Frame fromLeft, fromRight;
};
static_assert(rate == 48000);
inline constexpr unsigned earlyFrames = 4096;
inline constexpr auto earlyTaps = [] {
    std::array<Reflection,64> taps{};
    // Align the first four arrival times with the existing room at zero
    // pre-delay. The rest form a deterministic, finite synthetic tail.
    taps[0]={1423,{0.32f,0},{}};
    taps[1]={1601,{},{0,0.30f}};
    taps[2]={1867,{0,0.18f},{}};
    taps[3]={2111,{},{0.16f,0}};
    float gain=0.008f;
    for (unsigned i=0;i<60;++i) {
        const auto at=2160+32*i+(i*i+17*i)%23;
        const float a=i%3 ? gain : -gain, b=i%5<2 ? -gain : gain;
        taps[i+4]={i==59 ? 4095u : at,{a,b*0.5f},{a*-0.5f,b}};
        gain*=0.965f;
    }
    return taps;
}();

// No dry term, duplicate time or unbounded return. Use the same constraints
// for the built-in room and responses exercised by the private test rig.
constexpr bool validReflections(unsigned frames, std::span<const Reflection> taps) noexcept {
    if (frames < 2 || frames > earlyFrames || taps.empty() || taps.size() > earlyTaps.size()) return false;
    unsigned previous = 0;
    double left = 0, right = 0;
    const auto magnitude = [](double x) { return x < 0 ? -x : x; };
    for (const auto& tap : taps) {
        if (tap.delay <= previous || tap.delay >= frames) return false;
        previous = tap.delay;
        const auto a = tap.fromLeft, b = tap.fromRight;
        const double l = magnitude(a.l) + magnitude(b.l);
        const double r = magnitude(a.r) + magnitude(b.r);
        left += l;
        right += r;
        if (!(l + r > 0 && left <= 1 && right <= 1)) return false;
    }
    return true;
}
static_assert(validReflections(earlyFrames, earlyTaps));

// Add contiguous segments in tap order. In the live graph the earliest
// reflection predates the entire output slice, even at a block boundary.
// The private comparison can also stage the current block before calling.
inline void convolve(std::span<Frame> out, std::span<const Frame> history,
                     unsigned head, unsigned valid, std::span<const Reflection> taps) noexcept {
    std::fill(out.begin(), out.end(), Frame{});
    for (const auto& tap : taps) {
        // Never read across the last hard mute or port reset.
        const unsigned skip = tap.delay > valid ? tap.delay - valid : 0;
        if (skip >= out.size()) continue;
        auto tail = out.subspan(skip);
        const auto at = (head + history.size() - tap.delay + skip) % history.size();
        const auto first = std::min(tail.size(), history.size() - at);
        const auto add = [&](Frame* dst, const Frame* src, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) {
                dst[i].l += src[i].l * tap.fromLeft.l + src[i].r * tap.fromRight.l;
                dst[i].r += src[i].l * tap.fromLeft.r + src[i].r * tap.fromRight.r;
            }
        };
        add(tail.data(), history.data() + at, first);
        if (first < tail.size()) add(tail.data() + first, history.data(), tail.size() - first);
    }
}
} // namespace fw::fx
