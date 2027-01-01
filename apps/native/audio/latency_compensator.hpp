// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "effects.hpp"
#include "latency_alignment.hpp"
#include <array>
#include <cstddef>
#include <span>

namespace fw {

// Sample execution for one hard-compensation branch of a LatencyAlignment
// plan (sound-and-routing §四). This is the device-independent core only:
// it owns a bounded ring and applies exactly the plan's hard delay. It
// never sees devices, outputs, recording or files, and process() performs
// no allocation. Configuration happens off the audio path; a rejected
// configuration leaves the previous delay and history untouched.
//
// Only hard processing compensation is executed here. Creative delay
// (echo spacing, pre-delay) is never represented in a Plan compensation,
// so this kernel cannot turn it into alignment delay.
//
// Caps: stereo Frame (2 sub-channels, isolated rings), delay up to
// LatencyAlignment::maxProcessingLatency (48000 frames), ring capacity
// delay+1 per sub-channel. Total storage is fixed at
// 2 * (48000 + 1) * sizeof(float) = 384008 bytes, regardless of the
// configured delay; unused ring slots stay zero.
class LatencyCompensator {
public:
    static constexpr unsigned maxDelayFrames = LatencyAlignment::maxProcessingLatency;
    static constexpr std::size_t subChannels = 2; // Frame::l, Frame::r
    static constexpr std::size_t ringCapacity = maxDelayFrames + 1;
    static constexpr std::size_t storageBytes = subChannels * ringCapacity * sizeof(float);
    static_assert(storageBytes == 384008);

    // Build (or rebuild) the delay from a valid plan for one edge. A
    // branch with no compensation entry is valid and means zero delay.
    // Returns false and preserves the previous configuration and history
    // when the plan is invalid or the compensation exceeds the cap.
    bool configure(const LatencyAlignment::Plan& plan, unsigned from, unsigned to) noexcept {
        if (!plan.ok()) return false;
        unsigned frames = 0;
        for (const auto& c : plan.compensations)
            if (c.from == from && c.to == to) frames = c.frames;
        if (frames > maxDelayFrames) return false;
        delay_ = frames;
        configured_ = true;
        reset();
        return true;
    }

    // Clear history only; the configured delay is preserved.
    void reset() noexcept {
        for (auto& ring : rings_) ring.fill(0.0f);
        write_ = 0;
    }

    // Delay one block. No allocation, no I/O. A size mismatch is a
    // fail-safe no-op that leaves the output untouched.
    void process(std::span<const Frame> input, std::span<Frame> output) noexcept {
        if (input.size() != output.size()) return;
        if (delay_ == 0) { // Transparent: never touch the rings.
            for (std::size_t i = 0; i < input.size(); ++i) output[i] = input[i];
            return;
        }
        for (std::size_t i = 0; i < input.size(); ++i) {
            const float in[2] = {input[i].l, input[i].r};
            float out[2];
            for (std::size_t ch = 0; ch < subChannels; ++ch) {
                const auto read = (write_ + ringCapacity - delay_) % ringCapacity;
                out[ch] = rings_[ch][read];
                rings_[ch][write_] = in[ch];
            }
            output[i] = Frame{out[0], out[1]};
            if (++write_ == ringCapacity) write_ = 0;
        }
    }

    unsigned delayFrames() const noexcept { return delay_; }
    bool configured() const noexcept { return configured_; }
private:
    std::array<std::array<float, ringCapacity>, subChannels> rings_{};
    std::size_t write_ = 0;
    unsigned delay_ = 0;
    bool configured_ = false;
};

} // namespace fw
