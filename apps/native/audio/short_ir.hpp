// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "mixer.hpp"
#include "early_reflections.hpp"

namespace fw::audition {
using fx::Reflection;
struct ResponseView {
    unsigned hz, inputs, outputs, frames;
    std::span<const Reflection> taps;
};

// Fixed synthetic early reflections. No file loader or external IR messages.
ResponseView earlyReflections() noexcept;

class ShortConvolution {
public:
    static constexpr unsigned maxFrames=fx::earlyFrames, maxTaps=static_cast<unsigned>(fx::earlyTaps.size());
    // Prepare on the private comparison worker. No caller-owned span survives.
    bool load(ResponseView response) noexcept;
    void invalidate() noexcept;
    void clearHistory() noexcept;
    bool ready() const noexcept { return count!=0; }
    // In place, wet only. An error clears the block and latches off until reload.
    bool process(std::span<Frame> frames) noexcept;
private:
    // Leave room to append the entire current period before reading the oldest tap.
    static constexpr unsigned capacity=maxFrames+period;
    std::array<Frame,capacity> history{};
    std::array<Reflection,maxTaps> taps{};
    unsigned count=0, head=0;
};
} // namespace fw::audition
