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
// 2 * (48000 + 1) * sizeof(float) = 384008 bytes per instance, i.e. one
// instance per compensation edge, regardless of the configured delay;
// unused ring slots stay zero. A full 128-edge graph would therefore
// cost up to ~47 MiB if every edge got its own instance, so a full-graph
// allocation strategy is deliberately not implemented here yet.
class LatencyCompensator {
public:
    static constexpr unsigned maxDelayFrames = LatencyAlignment::maxProcessingLatency;
    static constexpr std::size_t subChannels = 2; // Frame::l, Frame::r
    static constexpr std::size_t ringCapacity = maxDelayFrames + 1;
    static constexpr std::size_t storageBytes = subChannels * ringCapacity * sizeof(float);
    static_assert(storageBytes == 384008);

    // Build (or rebuild) the delay from a compute()-produced plan for one
    // legal edge. The edge must appear in the plan's validated edge
    // registry: a legal edge with no compensation entry means zero
    // delay, while a non-existent edge is rejected (never silently zero).
    // Any duplicate or non-legal compensation entry anywhere in the plan
    // is inconsistent and rejects the whole configuration. Returns false
    // and preserves the previous configuration and history on rejection.
    bool configure(const LatencyAlignment::Plan& plan, unsigned from, unsigned to) noexcept {
        if (!plan.ok() || !plan.hasLegalEdge(from, to)) return false;
        unsigned frames = 0;
        for (std::size_t i = 0; i < plan.compensations.size(); ++i) {
            const auto& c = plan.compensations[i];
            if (!plan.hasLegalEdge(c.from, c.to)) return false;
            for (std::size_t j = i + 1; j < plan.compensations.size(); ++j)
                if (plan.compensations[j].from == c.from && plan.compensations[j].to == c.to)
                    return false; // Duplicate entry: never pick one arbitrarily.
            if (c.from == from && c.to == to) frames = c.frames;
        }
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

    // Delay one block. No allocation, no I/O. Returns true only when
    // the output was fully published; callers must not publish on false.
    // Unconfigured state, size mismatch and partially overlapping spans
    // return false and leave the output untouched. A fully identical
    // in-place span is safe: each input frame is read into locals before
    // its output slot is written.
    bool process(std::span<const Frame> input, std::span<Frame> output) noexcept {
        if (!configured_ || input.size() != output.size()) return false;
        if (!input.empty() && input.data() != output.data()) {
            const auto inEnd = input.data() + input.size();
            const auto outEnd = output.data() + output.size();
            if (input.data() < outEnd && output.data() < inEnd) return false;
        }
        if (delay_ == 0) { // Transparent: never touch the rings.
            for (std::size_t i = 0; i < input.size(); ++i) output[i] = input[i];
            return true;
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
        return true;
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
